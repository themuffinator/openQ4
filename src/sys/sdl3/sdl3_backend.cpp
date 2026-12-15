/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 GPL Source Code ("Doom 3 Source Code").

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

===========================================================================
*/

#if defined(OPENQ4_SDL3_LINUX_HOST) || defined(OPENQ4_SDL3_DARWIN_HOST) || defined(OPENQ4_SDL3_ANDROID_HOST)
#define OPENQ4_SDL3_POSIX_HOST 1
#endif

#include "../../framework/NativeInputDispatch.h"
#include "SDL3WindowPolicy.h"
#if defined(OPENQ4_SDL3_POSIX_HOST)
#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <dispatch/dispatch.h>
#include <pthread.h>
#endif
#endif
#include "../posix/posix_public.h"
#else
#include "../win32/win_local.h"
#endif
#include "../../framework/NativeInputPublications.h"
#include "../sys_public.h"
#include "../WindowSettings.h"
#include "../DisplayModeRule.h"
#include "../ControllerRoster.h"
#include "../KeyEventMetadata.h"
#include "../MouseMotionRun.h"
#include "../EventQueueContinuity.h"
#include "InputDisposition.h"
#include <limits>
#include "../../framework/Common.h"
#include "../../framework/ControllerLook.h"
#include "../../framework/ControllerGyro.h"
#include "../../framework/Console.h"
#include "../../framework/FileSystem.h"
#include "../../framework/licensee.h"
#include "openq4_build_id_generated.h"
#include "../../framework/Session.h"
#include "../../ui/RetainedUI.h"
#include "../../ui/Rectangle.h"
#include "../../renderer/tr_local.h"
#include "../../renderer/RenderModuleAPI.h"
#include "../../renderer/RendererModule.h"
#include "../../sound/SoundMemoryTrim.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include "../FolderPolicy.h"

#if defined(__ANDROID__)
#include <jni.h>
#endif

#if defined(OPENQ4_SDL3_DARWIN_HOST)
#include "../macos/macos_common.h"
// SDL3_SetANGLEHintDefaults runs before SDL_Init, so it cannot use
// SDL_GetBasePath to find a staged ANGLE beside the executable.
#include <limits.h>
#include <mach-o/dyld.h>
#include <string.h>
#endif

#if defined(OPENQ4_SDL3_POSIX_HOST)
struct PosixSDL3Compat_t {
	void *hWnd;
	void *hDC;
	void *hGLRC;
	bool activeApp;
	bool mouseReleased;
	bool movingWindow;
	bool mouseGrabbed;
	int desktopBitsPixel;
	int desktopWidth;
	int desktopHeight;
	bool cdsFullscreen;
	void (*glimpRenderThread)(void);
	void *smpData;
	int wglErrors;
	idCVar in_mouse;
	idCVar win_xpos;
	idCVar win_ypos;

	PosixSDL3Compat_t()
		: hWnd(NULL)
		, hDC(NULL)
		, hGLRC(NULL)
		, activeApp(true)
		, mouseReleased(false)
		, movingWindow(false)
		, mouseGrabbed(false)
		, desktopBitsPixel(32)
		, desktopWidth(1920)
		, desktopHeight(1080)
		, cdsFullscreen(false)
		, glimpRenderThread(NULL)
		, smpData(NULL)
		, wglErrors(0)
		, in_mouse("in_mouse", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "enable mouse input")
		, win_xpos("win_xpos", "50", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "horizontal position of window")
		, win_ypos("win_ypos", "50", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "vertical position of window") {
	}
};

static PosixSDL3Compat_t win32;

static inline void Sys_QueEventCompat(int time, sysEventType_t type, int value, int value2, int ptrLength, void *ptr) {
	(void)time;
	Posix_QueEvent(type, value, value2, ptrLength, ptr);
}

#define Sys_QueEvent Sys_QueEventCompat

static inline bool Sys_HandlePrintScreenHotkey(bool pressed) {
	(void)pressed;
	return false;
}
#endif

#if !defined(OPENQ4_SDL3_POSIX_HOST)
// WGL_ARB_extensions_string
PFNWGLGETEXTENSIONSSTRINGARBPROC wglGetExtensionsStringARB;

// WGL_EXT_swap_interval
PFNWGLSWAPINTERVALEXTPROC wglSwapIntervalEXT;

// WGL_ARB_pixel_format
PFNWGLGETPIXELFORMATATTRIBIVARBPROC wglGetPixelFormatAttribivARB;
PFNWGLGETPIXELFORMATATTRIBFVARBPROC wglGetPixelFormatAttribfvARB;
PFNWGLCHOOSEPIXELFORMATARBPROC wglChoosePixelFormatARB;

// WGL_ARB_pbuffer
PFNWGLCREATEPBUFFERARBPROC wglCreatePbufferARB;
PFNWGLGETPBUFFERDCARBPROC wglGetPbufferDCARB;
PFNWGLRELEASEPBUFFERDCARBPROC wglReleasePbufferDCARB;
PFNWGLDESTROYPBUFFERARBPROC wglDestroyPbufferARB;
PFNWGLQUERYPBUFFERARBPROC wglQueryPbufferARB;

// WGL_ARB_render_texture
PFNWGLBINDTEXIMAGEARBPROC wglBindTexImageARB;
PFNWGLRELEASETEXIMAGEARBPROC wglReleaseTexImageARB;
PFNWGLSETPBUFFERATTRIBARBPROC wglSetPbufferAttribARB;
#endif

static SDL_Window *s_sdlWindow = NULL;
// True only while the game renderer holds its own SDL_INIT_VIDEO reference.
// Splash and system-console windows hold separate references in posix_syscon.
static bool s_sdlVideoReferenceHeld = false;
static bool s_sdlTextInputActive = false;
static bool s_sdlTextInputFailureLogged = false;
static bool s_sdlUnsupportedTextInputLogged = false;
static bool s_sdlFocusInputReleased = false;
static bool s_sdlGamepadSubsystemActive = false;
static bool s_sdlJoystickSubsystemActive = false;
static SDL_Gamepad *s_sdlGamepad = NULL;
static SDL_Joystick *s_sdlJoystick = NULL;
static SDL_JoystickID s_sdlGamepadId = 0;
static SDL_JoystickID s_sdlJoystickId = 0;
// openQ4 (PAD-01): every connected controller is open, and the roster decides
// which one is active. s_sdlGamepad or s_sdlJoystick above is that active
// device, so the buttons, axes, prompts, rumble, gyro, touchpad and battery all
// follow it. MP-25's seats build on this table, not on a second one.
struct sdlController_t {
	SDL_JoystickID	id;
	SDL_Gamepad *	pad;		// a mapped gamepad, or
	SDL_Joystick *	joystick;	// a plain joystick
};
static sdlController_t s_controllers[openq4::CONTROLLER_ROSTER_MAX];
static int s_controllerCount = 0;
static openq4::ControllerRoster s_controllerRoster;
static bool s_sdlDiagnosticCommandsRegistered = false;
static bool s_sdlDisplaySummaryLogged = false;
static bool s_sdlVideoDriverSummaryLogged = false;
static bool s_sdlGraphicsBridgeSummaryLogged = false;
static bool s_sdlAppMetadataAttempted = false;
static bool s_sdlLifecycleEventWatchRegistered = false;
static SDL_AtomicInt s_sdlLifecyclePending = { 0 };
static float s_sdlMouseWheelRemainderY = 0.0f;
static float s_sdlRelativeMouseRemainderX = 0.0f;
static float s_sdlRelativeMouseRemainderY = 0.0f;
// openQ4 (HF-09): SDL_PollEvent pumps the devices once per poll cycle, so
// every controller event of one cycle reads the same state from
// SDL_GetGamepadAxis. The pump counts its cycles; the active controller's
// axes are sampled once in each (SDL3_ControllerAxesCurrent).
static unsigned s_sdlPollCycle = 0;
static unsigned s_controllerAxesCycle = 0;
static SDL_JoystickID s_controllerAxesDevice = 0;
// Reports SDL3_JoinMouseMotionRun has folded into the one before (inputStats).
static std::uint64_t s_mouseMotionReports = 0;
static std::uint64_t s_mouseMotionReportsJoined = 0;
static std::uint64_t s_controllerAxisEvents = 0;
static std::uint64_t s_controllerAxisSamples = 0;

static idCVar in_joystick("in_joystick", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "enable joystick/gamepad input");
static idCVar in_grabKeyboard("in_grabKeyboard", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "grab the keyboard while gameplay is active so system shortcuts like Alt+Tab or Super do not interrupt play");
extern idCVar in_namePressed;
// The active controller's face layout (section 13.5), from the label SDL
// reports printed on its south button; menus confirm on the east button of
// a Nintendo layout. The prompts' glyphs come from Sys_SDL_GamepadGlyphFamily.
// CVAR_NOCHEAT: joining a server without cheats must not reset it to none
// while the controller stays open.
static idCVar in_gamepadFamily("in_gamepadFamily", "none", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT,
	"face layout of the active controller, which the automatic menu confirm follows: none, xbox, playstation, "
	"nintendo, steamdeck or generic");
int Sys_SDL_GamepadGlyphFamily(int faceLabels[4]);
static idCVar in_joystickDevice("in_joystickDevice", "", CVAR_SYSTEM | CVAR_ARCHIVE,
	"the controller to use: empty = automatic, the last one used; otherwise a device identity from listControllers, "
	"which keeps charge while that device is connected");
// The Controller page's device row: Automatic, or keep the controller in use
// now. It reads and writes in_joystickDevice, which holds the device.
static idCVar in_joystickDevicePin("in_joystickDevicePin", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT,
	"the menu's controller choice: 1 keeps the controller in use now as the one to use (it writes in_joystickDevice), 0 is automatic");
static idCVar in_joystickLowBatteryNotice("in_joystickLowBatteryNotice", "15", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER,
	"controller battery percent at which a notice is shown (0 = never)", 0, 100);
// What the active controller is, for the menus' and the HUD's notices and the
// Controller page. CVAR_NOCHEAT for the reason in_gamepadFamily has it.
static idCVar in_gamepadInstance("in_gamepadInstance", "0", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT | CVAR_INTEGER,
	"instance number of the active controller; 0 while there is none");
static idCVar in_gamepadName("in_gamepadName", "", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT, "name of the active controller");
static idCVar in_gamepadCount("in_gamepadCount", "0", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT | CVAR_INTEGER, "number of connected controllers");
static idCVar in_gamepadPower("in_gamepadPower", "unknown", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT,
	"power state of the active controller: unknown, battery, charging, charged or wired");
static idCVar in_gamepadBattery("in_gamepadBattery", "-1", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT | CVAR_INTEGER,
	"battery percent of the active controller; -1 when it reports none");
static idCVar in_joystickPowerProbe("in_joystickPowerProbe", "", CVAR_SYSTEM | CVAR_CHEAT,
	"development probe: the power state the active controller reports, as '<battery|charging|charged|wired> <percent>', "
	"for the battery notices, which a virtual test controller cannot raise; requires cheats");
static idCVar in_joystickDeadZone("in_joystickDeadZone", "0.18", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "joystick axis dead zone", 0.0f, 0.95f);
static idCVar in_joystickTriggerThreshold("in_joystickTriggerThreshold", "0.35", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "trigger button press threshold", 0.0f, 1.0f);
static idCVar in_joystickLookSensitivity("in_joystickLookSensitivity", "0.75", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller look sensitivity scale", 0.1f, 4.0f);
static idCVar in_joystickLookCurve("in_joystickLookCurve", "1.35", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller look response curve", 1.0f, 3.0f);
static idCVar in_joystickMoveCurve("in_joystickMoveCurve", "1.0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller movement response curve", 1.0f, 3.0f);
// openQ4 (PAD-02): each stick has its own inner and outer dead zone. The -1
// defaults and the 0 speeds are filled in once from in_joystickDeadZone and
// in_joystickLookSensitivity, the settings every release up to 0.15.0 had, so
// an existing profile keeps its feel; after that those two set both sticks
// and both speeds whenever they are changed.
static idCVar in_joystickLookDeadZone("in_joystickLookDeadZone", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "look stick dead zone at the centre (-1 = take it from in_joystickDeadZone)", -1.0f, 0.95f);
static idCVar in_joystickMoveDeadZone("in_joystickMoveDeadZone", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "movement stick dead zone at the centre (-1 = take it from in_joystickDeadZone)", -1.0f, 0.95f);
static idCVar in_joystickLookOuterDeadZone("in_joystickLookOuterDeadZone", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "share of the look stick's travel ignored at the rim, so a worn stick still reaches full speed", 0.0f, 0.5f);
static idCVar in_joystickMoveOuterDeadZone("in_joystickMoveOuterDeadZone", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "share of the movement stick's travel ignored at the rim, so a worn stick still reaches full speed", 0.0f, 0.5f);
static idCVar in_joystickMoveDeadZoneAxial("in_joystickMoveDeadZoneAxial", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "movement stick dead zone per axis instead of by distance from the centre: holds a straight line against a stick that wanders sideways");
static idCVar in_joystickYawSpeed("in_joystickYawSpeed", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller turn speed at full stick, in degrees per second (0 = take it from in_joystickLookSensitivity)", 0.0f, 720.0f);
static idCVar in_joystickPitchSpeed("in_joystickPitchSpeed", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller look up and down speed at full stick, in degrees per second (0 = take it from in_joystickLookSensitivity)", 0.0f, 720.0f);
static idCVar in_joystickTurnBoost("in_joystickTurnBoost", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "extra controller turn speed, in degrees per second, once the look stick is held near full sideways travel; 0 = off; never applied while zoomed", 0.0f, 720.0f);
static idCVar in_joystickTurnBoostRamp("in_joystickTurnBoostRamp", "0.3", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "seconds the turn boost takes to reach in_joystickTurnBoost", 0.0f, 2.0f);
static idCVar in_joystickResponse("in_joystickResponse", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "controller stick response preset, setting the look curve, the dead zones and the turn boost together: 1 classic, 2 precise, 3 dynamic; 0 = custom, shown after any of them is edited", 0, 3);
static idCVar in_joystickInvertLook("in_joystickInvertLook", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "invert controller look pitch");
static idCVar in_joystickSouthpaw("in_joystickSouthpaw", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "swap controller movement and look sticks");
static idCVar in_joystickUseDedicatedLookAxes("in_joystickUseDedicatedLookAxes", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick look axes mode (-1 = auto, 0 = off, 1 = on)", -1, 1);
static idCVar in_joystickMoveAxisX("in_joystickMoveAxisX", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick horizontal movement axis (-1 = auto)", -1, 31);
static idCVar in_joystickMoveAxisY("in_joystickMoveAxisY", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick vertical movement axis (-1 = auto)", -1, 31);
static idCVar in_joystickLookAxisX("in_joystickLookAxisX", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick horizontal look axis (-1 = auto)", -1, 31);
static idCVar in_joystickLookAxisY("in_joystickLookAxisY", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick vertical look axis (-1 = auto)", -1, 31);
static idCVar in_joystickUpAxis("in_joystickUpAxis", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick positive vertical/throttle axis (-1 = auto)", -1, 31);
static idCVar in_joystickUpAxisNegative("in_joystickUpAxisNegative", "-1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "raw joystick negative vertical/throttle axis (-1 = auto)", -1, 31);
static idCVar in_joystickRumble("in_joystickRumble", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "enable controller rumble/haptic feedback");
static idCVar in_joystickRumbleScale("in_joystickRumbleScale", "1.0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "controller rumble strength scale", 0.0f, 2.0f);
// openQ4 (PAD-08): haptics and lights beyond the two motors, each where the
// controller has it. The haptic ones answer to in_joystickRumble as well.
static idCVar in_joystickTriggerRumble("in_joystickTriggerRumble", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "the firing trigger's own motor pulses with each shot, on controllers with trigger motors");
static idCVar in_joystickAdaptiveTriggers("in_joystickAdaptiveTriggers", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "the trigger's resistance follows the held weapon, on a DualSense");
static idCVar in_joystickLight("in_joystickLight", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "the controller's light shows your team in multiplayer and your health in single-player");
static idCVar in_joystickPlayerLight("in_joystickPlayerLight", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "the controller's player lights show player 1 on the controller in use");
static idCVar in_joystickLowBatteryRumbleThreshold("in_joystickLowBatteryRumbleThreshold", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "controller battery percent where rumble output is capped (0 = disabled)", 0, 100);
static idCVar in_joystickLowBatteryRumbleScale("in_joystickLowBatteryRumbleScale", "0.75", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "maximum effective controller rumble scale below the low-battery threshold", 0.0f, 2.0f);
// openQ4 (PAD-04): gyro aims on its own terms. Motion becomes degrees of view
// by a ratio of its own and never passes through the mouse path, so no mouse
// setting changes it.
static idCVar in_gyro("in_gyro", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "aim with the controller's gyro");
static idCVar in_gyroSensitivity("in_gyroSensitivity", "1.0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "the gyro sensitivity of releases up to 0.15.0, relative to the mouse; it sets in_gyroYawRatio and in_gyroPitchRatio when changed", 0.0f, 8.0f);
static idCVar in_gyroYawRatio("in_gyroYawRatio", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "degrees the view turns for each degree the controller turns (0 = set once from the settings a profile already has)", 0.0f, 20.0f);
static idCVar in_gyroPitchRatio("in_gyroPitchRatio", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "degrees the view looks up or down for each degree the controller tips (0 = set once from the settings a profile already has)", 0.0f, 20.0f);
static idCVar in_gyroDeadZone("in_gyroDeadZone", "0.015", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "gyro tightening: motion slower than this, in radians per second, is scaled down in proportion, so a still hand does not drift and a slow turn still moves", 0.0f, 2.0f);
static idCVar in_gyroSmoothing("in_gyroSmoothing", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "gyro smoothing: motion slower than this, in radians per second, is averaged to hide sensor noise; faster motion stays direct; 0 = off", 0.0f, 0.5f);
static idCVar in_gyroSpace("in_gyroSpace", "2", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "which controller motion turns the view: 0 yaw (spinning it flat), 1 roll (steering it), 2 player space (turning it about the real vertical however it is held; needs an accelerometer, else yaw)", 0, 2);
static idCVar in_gyroActivation("in_gyroActivation", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "when the gyro aims: 0 always, 1 paused while the _gyro button is held, 2 only while the _gyro button is held, 3 only while zoomed", 0, 3);
static idCVar in_gyroMenuPointer("in_gyroMenuPointer", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "move the menu pointer with the controller's gyro");
static idCVar in_gyroInvertYaw("in_gyroInvertYaw", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "invert gyro turning");
static idCVar in_gyroInvertPitch("in_gyroInvertPitch", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "invert gyro looking up and down");
static idCVar in_gyroCalibration("in_gyroCalibration", "", CVAR_SYSTEM | CVAR_ARCHIVE, "measured gyro bias for each controller, written by calibrateGyro and by the correction made while a controller rests");
static idCVar in_gyroCalibrationState("in_gyroCalibrationState", "0", CVAR_SYSTEM | CVAR_ROM | CVAR_NOCHEAT | CVAR_INTEGER, "the active controller's gyro: 0 no gyro or off, 1 not calibrated, 2 calibrating (hold it still), 3 calibrated");
static idCVar in_touchpadMode("in_touchpadMode", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "SDL gamepad touchpad mode: 0=off, 1=menu cursor, 2=mouse-look, 3=button-only", 0, 3);
static idCVar in_touchpadSensitivity("in_touchpadSensitivity", "1.0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "SDL gamepad touchpad motion sensitivity", 0.0f, 8.0f);
static idCVar in_touchscreen("in_touchscreen", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "route SDL touchscreen events to menu and loading UI mouse input");
#if !defined(__ANDROID__) || defined(OPENQ4_SIGMATOUCH)
// The built-in touch controls' settings (src/sys/android/android_touch_controls.cpp)
// exist everywhere, so the retained CONTROLS page can read them; only Android's
// built-in controls act on them, and elsewhere the page hides their rows.
static idCVar in_touchControls("in_touchControls", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "show the built-in touch gameplay controls (Android only)");
static idCVar in_touchControlsScale("in_touchControlsScale", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "size of the touch gameplay controls (Android only)", 0.75f, 1.5f);
static idCVar in_touchLayoutPreset("in_touchLayoutPreset", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "touch layout: 0 default, 1 compact, 2 left-handed (Android only)", 0, 2);
static idCVar in_touchLookSensitivity("in_touchLookSensitivity", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_FLOAT, "touch drag-to-look speed (Android only)", 0.1f, 4.0f);
#endif
static idCVar com_steamDeckAutoFrameCap("com_steamDeckAutoFrameCap", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "apply a Steam Deck frame cap when com_maxfps is still at the global default");
static idCVar com_steamDeckFrameCap("com_steamDeckFrameCap", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "Steam Deck frame cap override (0 = detected display refresh, clamped for Deck)", 0, 1000);
static idCVar r_screen("r_screen", "-1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "SDL3 display index to target (-1 = auto/current display)");
static idCVar r_multiScreen("r_multiScreen", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "multi-screen mode (0 = single display, 1 = span all displays)", 0, 1);

static const unsigned char s_scantokey[128] = {
	0,          27,    '1',       '2',        '3',    '4',         '5',      '6',
	'7',        '8',    '9',       '0',        '-',    '=',          K_BACKSPACE, 9,
	'q',        'w',    'e',       'r',        't',    'y',         'u',      'i',
	'o',        'p',    '[',       ']',        K_ENTER,K_CTRL,      'a',      's',
	'd',        'f',    'g',       'h',        'j',    'k',         'l',      ';',
	'\'',       '`',    K_SHIFT,   '\\',       'z',    'x',         'c',      'v',
	'b',        'n',    'm',       ',',        '.',    '/',         K_SHIFT,  K_KP_STAR,
	K_ALT,      ' ',    K_CAPSLOCK,K_F1,       K_F2,   K_F3,        K_F4,     K_F5,
	K_F6,       K_F7,   K_F8,      K_F9,       K_F10,  K_PAUSE,     K_SCROLL, K_HOME,
	K_UPARROW,  K_PGUP, K_KP_MINUS,K_LEFTARROW,K_KP_5, K_RIGHTARROW,K_KP_PLUS,K_END,
	K_DOWNARROW,K_PGDN, K_INS,     K_DEL,      0,      0,           0,        K_F11,
	K_F12,      0,      0,         K_LWIN,     K_RWIN, K_MENU,      0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0
};

static const unsigned char s_scantoshift[128] = {
	0,           27,    '!',       '@',        '#',    '$',         '%',      '^',
	'&',        '*',    '(',       ')',        '_',    '+',         K_BACKSPACE, 9,
	'Q',        'W',    'E',       'R',        'T',    'Y',         'U',      'I',
	'O',        'P',    '{',       '}',        K_ENTER,K_CTRL,      'A',      'S',
	'D',        'F',    'G',       'H',        'J',    'K',         'L',      ':',
	'|',        '~',    K_SHIFT,   '\\',       'Z',    'X',         'C',      'V',
	'B',        'N',    'M',       '<',        '>',    '?',         K_SHIFT,  K_KP_STAR,
	K_ALT,      ' ',    K_CAPSLOCK,K_F1,       K_F2,   K_F3,        K_F4,     K_F5,
	K_F6,       K_F7,   K_F8,      K_F9,       K_F10,  K_PAUSE,     K_SCROLL, K_HOME,
	K_UPARROW,  K_PGUP, K_KP_MINUS,K_LEFTARROW,K_KP_5, K_RIGHTARROW,K_KP_PLUS,K_END,
	K_DOWNARROW,K_PGDN, K_INS,     K_DEL,      0,      0,           0,        K_F11,
	K_F12,      0,      0,         K_LWIN,     K_RWIN, K_MENU,      0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0,
	0,          0,      0,         0,          0,      0,           0,        0
};

static unsigned char s_rightAltKey = K_ALT;

typedef struct {
	int		key;
	bool	down;
	int		time;
} sdlKeyboardEvent_t;

typedef struct {
	int		action;
	int		value;
	int		time;
} sdlMouseEvent_t;

typedef struct {
	int		axis;
	int		value;
} sdlJoystickAxisEvent_t;

static const int SDL3_INPUT_QUEUE_SIZE = 512;
static const int SDL3_INPUT_QUEUE_MASK = SDL3_INPUT_QUEUE_SIZE - 1;
static const int SDL3_MAX_MOUSE_DELTA_PER_EVENT = 32767;
static const int SDL3_MAX_MOUSE_WHEEL_STEPS_PER_EVENT = 64;

static_assert((SDL3_INPUT_QUEUE_SIZE & SDL3_INPUT_QUEUE_MASK) == 0, "input queue size must be power-of-two");

static sdlKeyboardEvent_t s_keyboardQueue[SDL3_INPUT_QUEUE_SIZE];
static sdlMouseEvent_t s_mouseQueue[SDL3_INPUT_QUEUE_SIZE];
static int s_keyboardHead = 0;
static int s_keyboardTail = 0;
static int s_mouseHead = 0;
static int s_mouseTail = 0;

static sdlKeyboardEvent_t s_polledKeyboard[SDL3_INPUT_QUEUE_SIZE];
static sdlMouseEvent_t s_polledMouse[SDL3_INPUT_QUEUE_SIZE];
static int s_polledKeyboardCount = 0;
static int s_polledMouseCount = 0;

// Protected by CRITICAL_SECTION_ONE, including checked polled-slice ownership.
static sysKeyboardDisposition_t s_keyboardDisposition[SDL3_INPUT_QUEUE_SIZE];
static sysEventDispositionTag_t s_mouseDisposition[SDL3_INPUT_QUEUE_SIZE];
static sysKeyboardDisposition_t s_polledKeyboardDisposition[SDL3_INPUT_QUEUE_SIZE];
static sysEventDispositionTag_t s_polledMouseDisposition[SDL3_INPUT_QUEUE_SIZE];
struct sdlInputDispositionState_t {
    sysInputDispositionSlice_t slice;
    unsigned next = 0;
    bool checked = false;
};
static sdlInputDispositionState_t s_keyboardDispositionState, s_mouseDispositionState;
static std::uint64_t s_inputDispositionHighwater = 0;
// Ring admission and checked slice serials share one never-reset namespace.
static std::uint64_t s_keyboardRetirementSerials[SDL3_INPUT_QUEUE_SIZE];
static std::uint64_t s_mouseRetirementSerials[SDL3_INPUT_QUEUE_SIZE];
class SDL3_InputStorageLock {
public:
    SDL3_InputStorageLock() { Sys_EnterCriticalSection(CRITICAL_SECTION_ONE); }
    ~SDL3_InputStorageLock() { Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE); }
    SDL3_InputStorageLock(const SDL3_InputStorageLock&) = delete;
    SDL3_InputStorageLock& operator=(const SDL3_InputStorageLock&) = delete;
};
static sdlJoystickAxisEvent_t s_polledJoystick[MAX_JOYSTICK_AXIS];
static int s_polledJoystickCount = 0;

static int s_joystickAxisState[MAX_JOYSTICK_AXIS] = { 0 };
#if defined(OPENQ4_SIGMATOUCH)
static int s_touchAxisState[MAX_JOYSTICK_AXIS] = { 0 };
static int SDL3_ReadJoystickAxis(int axis) {
	if (axis == AXIS_ROLL && (s_touchAxisState[AXIS_SIDE] != 0 ||
		s_touchAxisState[AXIS_FORWARD] != 0 || s_touchAxisState[AXIS_YAW] != 0 ||
		s_touchAxisState[AXIS_PITCH] != 0)) {
		return 127;
	}
	if (axis != AXIS_ROLL && s_touchAxisState[axis] != 0) {
		return s_touchAxisState[axis];
	}
	return s_joystickAxisState[axis];
}
#else
static int SDL3_ReadJoystickAxis(int axis) { return s_joystickAxisState[axis]; }
#endif
static bool s_gamepadButtonsDown[SDL_GAMEPAD_BUTTON_COUNT] = { false };
static bool s_gamepadLeftTriggerDown = false;
static bool s_gamepadRightTriggerDown = false;
static bool s_joystickRumbleActive = false;
// PAD-08: what the trigger motors last got, what the game last said about the
// player, and what the active controller's light and triggers last showed.
static Uint16 s_triggerRumbleLeft = 0;
static Uint16 s_triggerRumbleRight = 0;
static int s_triggerRumbleUntilTime = 0;
static int s_triggerRumbleLastUpdateTime = 0;
static int s_feedbackFeel = 0;
static int s_feedbackHealth = -1;
static int s_feedbackTeam = -1;
static int s_feedbackStateTime = 0;
static int s_feedbackSentFeel = -1;
static int s_feedbackSentColor = -1;
static int s_feedbackColorTime = 0;
static Uint16 s_joystickRumbleLow = 0;
static Uint16 s_joystickRumbleHigh = 0;
static int s_joystickRumbleUntilTime = 0;
static int s_joystickRumbleLastUpdateTime = 0;
static bool s_lowBatteryRumbleScaleActive = false;
static int s_lowBatteryRumblePercent = -1;
static const int SDL3_RUMBLE_DEBOUNCE_MSEC = 40;
static const int SDL3_MAX_JOYSTICK_BUTTONS = 48;
static bool s_joystickButtonsDown[SDL3_MAX_JOYSTICK_BUTTONS] = { false };
static Uint8 s_joystickHatState = SDL_HAT_CENTERED;
static bool s_gamepadGyroEnabled = false;
static Uint64 s_gamepadGyroLastTimestamp = 0;
static float s_gamepadGyroRemainderX = 0.0f;	// the gyro menu pointer's sub-pixel remainders
static float s_gamepadGyroRemainderY = 0.0f;
static bool s_gamepadAccelEnabled = false;
static openq4::GyroCalibration s_gyroCalibration;
static openq4::GyroFilterState s_gyroFilter;
static openq4::GyroGravity s_gyroGravity;
static openq4::GyroVector s_gyroAccel;
static bool s_gyroHaveAccel = false;
static char s_gyroIdentity[openq4::CONTROLLER_IDENTITY_CHARS] = { 0 };	// whose calibration is loaded
// View rotation gyro motion has earned and the usercmd has not taken yet, in
// degrees. Protected by CRITICAL_SECTION_ONE.
static float s_gyroLookYaw = 0.0f;
static float s_gyroLookPitch = 0.0f;
// The test panel (PAD-07): the gyro's last asked view rate in degrees a
// second and when, and the rumble test's start (0: none) and running step.
static float s_gyroTestYaw = 0.0f;
static float s_gyroTestPitch = 0.0f;
static int s_gyroTestTime = 0;
static int s_rumbleTestStart = 0;
static int s_rumbleTestStep = 0;
static const int SDL3_RUMBLE_TEST_STEP_MSEC = 600;	// each motor's turn
static const int SDL3_RUMBLE_TEST_ON_MSEC = 400;	// of which it runs
static bool s_gamepadTouchpadFingerActive = false;
static int s_gamepadTouchpadIndex = -1;
static int s_gamepadTouchpadFinger = -1;
static float s_gamepadTouchpadLastX = 0.0f;
static float s_gamepadTouchpadLastY = 0.0f;
static float s_gamepadTouchpadRemainderX = 0.0f;
static float s_gamepadTouchpadRemainderY = 0.0f;
static bool s_touchscreenFingerActive = false;
static SDL_FingerID s_touchscreenFingerId = 0;
static SDL_TouchID s_touchscreenDeviceId = 0;
static bool s_sdlAppInBackground = false;
// Frees the audio a low-memory notice may take; main thread only. osLevel is
// Android's onTrimMemory level, SOUND_TRIM_LEVEL_UNKNOWN elsewhere.
void S_TrimMemory(const char *reason, int osLevel);
// The onTrimMemory level reported with the notice not yet answered, folded to the
// most severe (SoundTrimFoldLevel); SDL's event itself carries no level.
static SDL_AtomicInt s_sdlTrimMemoryLevel = { SOUND_TRIM_LEVEL_UNKNOWN };
#if defined(__ANDROID__)
// Main-thread state consumed outside SDL's pump, before gameplay/audio resume.
static bool s_sdlAppSuspendedSinceQuery = false;
static SDL_AtomicInt s_sdlAppBackgrounded = { 0 };
static int s_sdlAppSuspendedAt = 0, s_sdlAppSuspendedMs = 0;
void S_SetDevicePaused(bool paused);
// Session.cpp: single player's "Suspended" save, written while the app goes to
// the background, so the system ending the app in the background loses nothing.
void Session_SuspendSave(void);
// Session.cpp: tells a multiplayer client how long the app was away, from this
// pump, before the frame's network processing can read what queued meanwhile.
void Session_AppForeground(int suspendedMs);
// How long the last completed background stay lasted, in milliseconds.
int Sys_SDL_LastSuspensionMs(void) {
	return s_sdlAppSuspendedMs;
}
bool Sys_SDL_IsAppBackgrounded(void) {
	return SDL_GetAtomicInt(&s_sdlAppBackgrounded) != 0;
}
bool Sys_SDL_ConsumeAppSuspension(void) {
	if (s_sdlAppInBackground) return false;
	const bool suspended = s_sdlAppSuspendedSinceQuery;
	s_sdlAppSuspendedSinceQuery = false;
	return suspended;
}
#endif

// This engine links one SDL module for its process lifetime; it never unloads
// and replaces that module. Its identity is not regenerated by video shutdown.
// Window and exclusive registration identities have independent saturating
// counters. An old claim is retained across window loss until explicit release.
static openq4::NativeWindowPublication s_nativeInputWindow, s_nativeInputClaim;
static std::uint64_t s_nativeWindowHighwater=0, s_nativeClaimHighwater=0;
static bool s_nativeWindowLive=false, s_nativeWindowExhausted=false;

static void SDL3_RetireNativeWindowPublication() noexcept {
    openq4::NativeInputBeforeWindowChange();
    s_nativeWindowLive=false;
}
static void SDL3_PublishNativeWindowIdentity() noexcept {
#if defined(_WIN32)
    const auto handle=reinterpret_cast<std::uintptr_t>(win32.hWnd);
    const auto window=s_sdlWindow ? static_cast<std::uint64_t>(SDL_GetWindowID(s_sdlWindow)) : 0;
    if(!handle || !window){SDL3_RetireNativeWindowPublication();return;}
    if(!s_nativeWindowLive || s_nativeInputWindow.handle!=handle || s_nativeInputWindow.window!=window){
        openq4::NativeInputBeforeWindowChange();
        if(s_nativeWindowHighwater==UINT64_MAX){s_nativeWindowExhausted=true;s_nativeWindowLive=false;return;}
        s_nativeInputWindow={};s_nativeInputWindow.handle=handle;s_nativeInputWindow.window=window;
        s_nativeInputWindow.lifetime=++s_nativeWindowHighwater;s_nativeInputWindow.module=1;
    }
    s_nativeWindowLive=!s_nativeWindowExhausted;
#endif
}
static bool SDL3_SameNativeWindowClaim(const openq4::NativeWindowPublication& a,const openq4::NativeWindowPublication& b) noexcept {
    return a.handle==b.handle && a.window==b.window && a.lifetime==b.lifetime && a.module==b.module &&
        a.association==b.association && a.registration==b.registration;
}
bool openq4::Sys_QueryNativeInputWindow(NativeWindowPublication& out) noexcept {
    if(!Sys_EventDispositionBoundThread())return false;
    auto candidate=s_nativeInputWindow;
    candidate.windowAllowed=!s_nativeWindowExhausted && s_nativeWindowLive && s_sdlWindow && s_sdlVideoReferenceHeld &&
        win32.activeApp && !s_sdlAppInBackground;
    candidate.providerOwned=s_nativeInputClaim.registration!=0;
    candidate.module=s_nativeInputClaim.module ? s_nativeInputClaim.module : s_nativeInputWindow.module;
    candidate.association=s_nativeInputClaim.association;candidate.registration=s_nativeInputClaim.registration;
    out=candidate;return true;
}
bool openq4::Sys_AcquireNativeInputWindowClaim(NativeWindowPublication& out) noexcept {
#if defined(_WIN32) && defined(OPENQ4_SDL3_CHECKED_NATIVE_QUEUE) && OPENQ4_SDL3_CHECKED_NATIVE_QUEUE
    NativeWindowPublication current;
    if(!NativeInputPublicationSlotEmpty() || s_nativeInputClaim.registration || !Sys_EventDispositionEpoch() ||
        !Sys_QueryNativeInputWindow(current) || !current.windowAllowed || !current.handle || !current.window ||
        !current.lifetime || !current.module || s_nativeClaimHighwater>UINT64_MAX-2)return false;
    NativeInputBeforeWindowChange();
    current.association=++s_nativeClaimHighwater;current.registration=++s_nativeClaimHighwater;current.providerOwned=true;
    s_nativeInputClaim=current;out=current;return true;
#else
    (void)out;return false;
#endif
}
bool openq4::Sys_ReleaseNativeInputWindowClaim(const NativeWindowPublication& expected) noexcept {
    if(!Sys_EventDispositionBoundThread() || !s_nativeInputClaim.registration ||
        !SDL3_SameNativeWindowClaim(expected,s_nativeInputClaim))return false;
    NativeInputBeforeWindowChange();s_nativeInputClaim={};return true;
}

static bool s_haveAbsoluteMousePosition = false;
static int s_absoluteMouseX = 0;
static int s_absoluteMouseY = 0;
static bool s_menuMouseRouteActive = false;
static idUserInterface *s_trackedMenuGui = NULL;
static bool s_trackedConsoleActive = false;
static bool s_haveMenuMousePosition = false;
static idUserInterface *s_menuMouseGui = NULL;	// the menu GUI the tracked position belongs to
static float s_menuMouseX = 0.0f;
static float s_menuMouseY = 0.0f;
static float s_menuMouseRemainderX = 0.0f;
static float s_menuMouseRemainderY = 0.0f;
static bool s_ignoreNextMenuWarpMotion = false;
static float s_menuWarpWindowX = 0.0f;
static float s_menuWarpWindowY = 0.0f;
static bool s_menuMouseInsideWindow = true;
static bool s_vrPointerActive = false;
static bool s_windowAspectSnapActive = false;
static float s_windowAspectSnapRatio = 0.0f;
static bool s_screenParmTransitionActive = false;
static bool s_preserveWindowOnShutdown = false;
static bool s_waylandSpanWarningLogged = false;

static const int SDL3_LIFECYCLE_PENDING_BACKGROUND = 1 << 0;
static const int SDL3_LIFECYCLE_PENDING_FOREGROUND = 1 << 1;
static const int SDL3_LIFECYCLE_PENDING_LOW_MEMORY = 1 << 2;

typedef enum {
	SDL3_VIDEO_DRIVER_UNKNOWN = 0,
	SDL3_VIDEO_DRIVER_WAYLAND,
	SDL3_VIDEO_DRIVER_X11,
	SDL3_VIDEO_DRIVER_WINDOWS,
	SDL3_VIDEO_DRIVER_COCOA,
	SDL3_VIDEO_DRIVER_UIKIT,
	SDL3_VIDEO_DRIVER_ANDROID
} sdl3VideoDriver_t;

static sdl3VideoDriver_t s_sdlVideoDriver = SDL3_VIDEO_DRIVER_UNKNOWN;
static char s_sdlVideoDriverName[32] = "unknown";

typedef struct {
	int x;
	int y;
	int width;
	int height;
	bool valid;
} sdl3WindowedPlacement_t;

static sdl3WindowedPlacement_t s_windowedPlacement = { 0, 0, 0, 0, false };
#ifndef ID_DEDICATED
static uint64_t s_windowPlacementLease = 0;
static sysWindowPlacementSnapshot_t s_windowPlacementBaseline;
#endif

void* GLimp_ExtensionPointer(const char* name);

bool QGL_Init(const char *dllname);
void QGL_Shutdown(void);


static int SDL3_EventMilliseconds(Uint64 timestampNs) {
	const int nowMs = Sys_Milliseconds();
	if (timestampNs == 0) {
		return nowMs;
	}
	const Uint64 sdlNowNs = SDL_GetTicksNS();
	const int64_t deltaMs = (timestampNs >= sdlNowNs)
		? static_cast<int64_t>((timestampNs - sdlNowNs) / 1000000ULL)
		: -static_cast<int64_t>((sdlNowNs - timestampNs) / 1000000ULL);
	const int64_t mapped = static_cast<int64_t>(nowMs) + deltaMs;
	if (mapped <= 0) {
		return 0;
	}
	if (mapped >= idMath::INT_MAX) {
		return idMath::INT_MAX;
	}
	return static_cast<int>(mapped);
}

static Uint32 s_sdlRoutedMouseButtonDownMask = 0;
static Uint32 s_sdlRoutedMouseButtonPollMask = 0;

static void SDL3_ClearInputQueues(void) {
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	Sys_InvalidateEventQueue(); // Invalidate before clearing even an empty slice.
	for (int i = 0; i < SDL3_INPUT_QUEUE_SIZE; ++i) {
		s_keyboardQueue[i] = {}; s_mouseQueue[i] = {};
		s_polledKeyboard[i] = {}; s_polledMouse[i] = {};
		s_keyboardDisposition[i] = {}; s_mouseDisposition[i] = {};
		s_polledKeyboardDisposition[i] = {}; s_polledMouseDisposition[i] = {};
        s_keyboardRetirementSerials[i] = 0; s_mouseRetirementSerials[i] = 0;
	}
	s_keyboardDispositionState = {}; s_mouseDispositionState = {};
	// s_inputDispositionHighwater deliberately survives clear/shutdown/re-init.
	s_keyboardHead = s_keyboardTail = 0;
	s_mouseHead = s_mouseTail = 0;
	s_polledKeyboardCount = 0;
	s_polledMouseCount = 0;
	s_polledJoystickCount = 0;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
	s_haveAbsoluteMousePosition = false;
	s_haveMenuMousePosition = false;
	s_menuMouseX = 0.0f;
	s_menuMouseY = 0.0f;
	s_menuMouseRemainderX = 0.0f;
	s_menuMouseRemainderY = 0.0f;
	s_sdlRelativeMouseRemainderX = 0.0f;
	s_sdlRelativeMouseRemainderY = 0.0f;
	s_sdlRoutedMouseButtonDownMask = 0;
	s_sdlRoutedMouseButtonPollMask = 0;
	s_gamepadGyroLastTimestamp = 0;
	s_gamepadGyroRemainderX = 0.0f;
	s_gamepadGyroRemainderY = 0.0f;
	s_gamepadTouchpadFingerActive = false;
	s_gamepadTouchpadIndex = -1;
	s_gamepadTouchpadFinger = -1;
	s_gamepadTouchpadLastX = 0.0f;
	s_gamepadTouchpadLastY = 0.0f;
	s_gamepadTouchpadRemainderX = 0.0f;
	s_gamepadTouchpadRemainderY = 0.0f;
	s_touchscreenFingerActive = false;
	s_touchscreenFingerId = 0;
	s_touchscreenDeviceId = 0;
	s_ignoreNextMenuWarpMotion = false;
	s_menuWarpWindowX = 0.0f;
	s_menuWarpWindowY = 0.0f;
}

static bool SDL3_IsMousePollActionValid(int action) {
	return action >= M_ACTION1 && action <= M_DELTAZ;
}

static bool SDL3_ShouldQueueMousePoll(int action, int value) {
	if (!SDL3_IsMousePollActionValid(action)) {
		return false;
	}
	if ((action == M_DELTAX || action == M_DELTAY || action == M_DELTAZ) && value == 0) {
		return false;
	}
	return true;
}

#if defined(OPENQ4_SDL3_LINUX_HOST)
static const char *SDL3_EnvString(const char *name) {
	const char *value = getenv(name);
	return (value != NULL && value[0] != '\0') ? value : "<unset>";
}
#endif

static const char *SDL3_HintString(const char *name) {
	const char *value = SDL_GetHint(name);
	return (value != NULL && value[0] != '\0') ? value : "<unset>";
}

// Also needed on Darwin: SDL3_SetANGLEHintDefaults uses it to leave an ANGLE
// path the user set in the environment alone.
#if defined(OPENQ4_SDL3_LINUX_HOST) || defined(OPENQ4_SDL3_DARWIN_HOST)
static bool SDL3_EnvHasValue(const char *name) {
	const char *value = getenv(name);
	return value != NULL && value[0] != '\0';
}
#endif

#if defined(OPENQ4_SDL3_LINUX_HOST)
static bool SDL3_EnvFlagEnabled(const char *name) {
	const char *value = getenv(name);
	return value != NULL && value[0] != '\0' && idStr::Icmp(value, "0") != 0 && idStr::Icmp(value, "false") != 0;
}
#endif

static bool SDL3_StringEquals(const char *a, const char *b) {
	return a != NULL && b != NULL && idStr::Icmp(a, b) == 0;
}

#if defined(OPENQ4_SDL3_DARWIN_HOST)
static void SDL3_SetHintDefaultLogged(const char *name, const char *value, const char *context) {
	if (name == NULL || name[0] == '\0' || value == NULL) {
		return;
	}
	if (!SDL_SetHintWithPriority(name, value, SDL_HINT_DEFAULT)) {
		// Sys_Printf instead of common->Printf: the hint defaults are also
		// applied before engine init by the early startup splash/console path.
		Sys_Printf("SDL3: failed to set %s hint %s=%s\n", context != NULL ? context : "default", name, value);
	}
}
#endif

static bool SDL3_IsMacOSMetalBridge(void) {
#if defined(OPENQ4_SDL3_DARWIN_HOST) && defined(OPENQ4_MACOS_METAL_BRIDGE)
	return true;
#else
	return false;
#endif
}

static const char *SDL3_GraphicsBridgeDescription(void) {
	return SDL3_IsMacOSMetalBridge()
		? "macOS Metal bridge (SDL3/Cocoa host, OpenGL renderer compatibility path)"
		: "OpenGL";
}

#if defined(OPENQ4_SDL3_DARWIN_HOST)
/*
===============
SDL3_SetANGLEHintDefaults

macOS ships no OpenGL ES, so SDL's cocoa EGL path is only usable with a
translation layer (ANGLE, GLES-on-Metal). SDL dlopens the bare leaf names
"libEGL.dylib" and "libGLESv2.dylib", which dyld does not resolve from the
executable's own directory, so a staged ANGLE would be invisible without an
absolute path. Look bundle-relative first, then beside the executable -- the
same order the Vulkan module uses to find MoltenVK.

Applied only when the selected renderer is the GLES module. SDL_HINT_OPENGL_LIBRARY
is consulted when creating *any* GL context, not just an ES one, so setting it
process-wide on macOS points desktop context creation at ANGLE as well: every
core-profile candidate then fails with "Failed getting OpenGL context version"
and the ladder silently falls back to 2.1 compatibility. That fallback still
reaches ARB2, so a desktop smoke test stays green while core 4.1 is quietly
unreachable -- gate on the API rather than trusting the comment that nothing
loads until an ES context is requested.

An explicit environment override always wins.

The executable directory comes from _NSGetExecutablePath, not SDL_GetBasePath:
this runs from Sys_SDL_ApplyVideoHintDefaults *before* SDL_Init, and
SDL_GetBasePath returns NULL until the video subsystem is up. Anchoring on the
uninitialised SDL call made the whole search bail on its first line, which is
why a staged ANGLE was invisible without SDL_EGL_LIBRARY set by hand.
_NSGetExecutablePath has no such ordering dependency and is what the engine's
own macOS Sys_EXEPath is built on.
===============
*/
/*
===============
SDL3_LoadedAngleImagePath

Returns the path of an already-loaded dylib with this leaf name, or NULL.

The renderer module links libGLESv2 and is loaded before the window exists, so
by the time the ES context is created ANGLE is already in the process -- and the
module resolved it through its own rpath list, which meson populates from the
staged ANGLE directory ahead of @loader_path. Handing SDL a path we merely
*guessed* (the executable directory) pointed it at a second, byte-identical copy
at a different path. dyld keys images by resolved path, so that is two ANGLE
images: SDL creates the context in one while the module's linked entry points
call into the other, which then reports no current context and returns NULL for
GL_VERSION.

Asking dyld what is actually loaded removes the guess.
===============
*/
static const char *SDL3_LoadedAngleImagePath(const char *leafName) {
	const uint32_t imageCount = _dyld_image_count();
	for (uint32_t i = 0; i < imageCount; ++i) {
		const char *imageName = _dyld_get_image_name(i);
		if (imageName == NULL) {
			continue;
		}
		const char *slash = strrchr(imageName, '/');
		const char *leaf = (slash != NULL) ? slash + 1 : imageName;
		if (idStr::Icmp(leaf, leafName) == 0) {
			return imageName;
		}
	}
	return NULL;
}

static const char *SDL3_DarwinExecutableDir(void) {
	static char exeDir[PATH_MAX];

	if (exeDir[0] != '\0') {
		return exeDir;
	}

	uint32_t bufferSize = (uint32_t)sizeof(exeDir);
	if (_NSGetExecutablePath(exeDir, &bufferSize) != 0) {
		exeDir[0] = '\0';
		return exeDir;
	}

	// Trim to the directory, keeping the trailing separator so callers can
	// concatenate a leaf name directly.
	char *lastSlash = strrchr(exeDir, '/');
	if (lastSlash == NULL) {
		exeDir[0] = '\0';
		return exeDir;
	}
	lastSlash[1] = '\0';
	return exeDir;
}

static void SDL3_SetANGLEHintDefaults(void) {
	static const struct {
		const char *hint;
		const char *leafName;
	} angleLibraries[] = {
		{ SDL_HINT_EGL_LIBRARY, "libEGL.dylib" },
		{ SDL_HINT_OPENGL_LIBRARY, "libGLESv2.dylib" },
	};

	// Sys_SDL_ApplyVideoHintDefaults is also called from the early splash/console
	// path, before the renderer module is booted, where the API is not yet known.
	// SDL3_WindowServices_PrepareWindowSystem calls it again before the game
	// window is created, which is the call that matters for the GL context.
	const rendererModuleStatus_t &moduleStatus = R_RendererModule_GetStatus();
	if (moduleStatus.activeApi != RENDER_MODULE_API_GLES &&
			moduleStatus.requestedApi != RENDER_MODULE_API_GLES) {
		return;
	}

	const char *basePath = SDL3_DarwinExecutableDir();
	if (basePath == NULL || basePath[0] == '\0') {
		return;
	}

	// Whatever ANGLE the renderer module already loaded wins: matching its exact
	// path is what keeps this to a single driver instance.
	const char *loadedGLES = SDL3_LoadedAngleImagePath("libGLESv2.dylib");
	char loadedAngleDir[1024] = { 0 };
	if (loadedGLES != NULL) {
		idStr::snPrintf(loadedAngleDir, sizeof(loadedAngleDir), "%s", loadedGLES);
		char *lastSlash = strrchr(loadedAngleDir, '/');
		if (lastSlash != NULL) {
			lastSlash[1] = '\0';
		} else {
			loadedAngleDir[0] = '\0';
		}
	}

	for (size_t i = 0; i < sizeof(angleLibraries) / sizeof(angleLibraries[0]); ++i) {
		if (SDL3_EnvHasValue(angleLibraries[i].hint)) {
			continue;
		}

		if (loadedAngleDir[0] != '\0') {
			char loadedCandidate[1024];
			SDL_PathInfo loadedInfo;
			idStr::snPrintf(loadedCandidate, sizeof(loadedCandidate), "%s%s", loadedAngleDir, angleLibraries[i].leafName);
			if (SDL_GetPathInfo(loadedCandidate, &loadedInfo)) {
				SDL3_SetHintDefaultLogged(angleLibraries[i].hint, loadedCandidate, "loaded ANGLE (GLES on Metal)");
				continue;
			}
		}

		const char *searchDirs[] = { "../Frameworks/", "" };
		for (size_t d = 0; d < sizeof(searchDirs) / sizeof(searchDirs[0]); ++d) {
			char candidate[1024];
			SDL_PathInfo info;

			idStr::snPrintf(candidate, sizeof(candidate), "%s%s%s",
				basePath, searchDirs[d], angleLibraries[i].leafName);
			if (!SDL_GetPathInfo(candidate, &info)) {
				continue;
			}

			SDL3_SetHintDefaultLogged(angleLibraries[i].hint, candidate, "staged ANGLE (GLES on Metal)");
			break;
		}
	}
}
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE
// On iOS/visionOS the engine runs on a dedicated 16 MB worker thread while
// UIKit window/surface/keyboard operations must run on the main thread.
static void SDL3_RunOnAppleMainSync(void (*fn)(void *), void *ctx) {
	if (pthread_main_np() != 0) {
		fn(ctx);
	} else {
		dispatch_sync_f(dispatch_get_main_queue(), ctx, fn);
	}
}
#endif

static void SDL3_SetVideoHintDefaults(void) {
	// openQ4 consumes committed UTF-8 text but does not render composition or
	// candidate lists itself. Ask SDL to keep the platform-native IME UI so
	// IBus/Fcitx (and the native services on other SDL hosts) remain usable.
	(void)SDL_SetHintWithPriority(SDL_HINT_IME_IMPLEMENTED_UI, "none", SDL_HINT_DEFAULT);
#if defined(__APPLE__) && TARGET_OS_IPHONE && !TARGET_OS_VISION
	// Lock UIKit orientations to landscape so keyboard presentation under
	// UIScene never flips the Vulkan swapchain to portrait dimensions.
	(void)SDL_SetHintWithPriority(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight", SDL_HINT_OVERRIDE);
#endif
#if defined(OPENQ4_SDL3_LINUX_HOST)
	const bool disableWaylandLibdecor = SDL3_EnvFlagEnabled("OPENQ4_WAYLAND_DISABLE_LIBDECOR");
	if (SDL3_EnvFlagEnabled("OPENQ4_FORCE_X11") &&
			!SDL3_EnvHasValue("SDL_VIDEO_DRIVER") &&
			!SDL3_EnvHasValue("SDL_VIDEODRIVER")) {
		(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "x11", SDL_HINT_DEFAULT);
	}
	if (!disableWaylandLibdecor && SDL3_EnvFlagEnabled("OPENQ4_WAYLAND_PREFER_LIBDECOR")) {
		(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_PREFER_LIBDECOR, "1", SDL_HINT_DEFAULT);
	}
	if (SDL3_EnvFlagEnabled("OPENQ4_WAYLAND_SYNC_WINDOW_OPS")) {
		(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_SYNC_WINDOW_OPERATIONS, "1", SDL_HINT_DEFAULT);
	}
	(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_ALLOW_LIBDECOR, disableWaylandLibdecor ? "0" : "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_MODE_EMULATION, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_MODE_SCALING, "aspect", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_VIDEO_WAYLAND_SCALE_TO_DISPLAY, "0", SDL_HINT_DEFAULT);
#endif
#if defined(OPENQ4_SDL3_DARWIN_HOST)
	if (SDL3_IsMacOSMetalBridge()) {
		SDL3_SetHintDefaultLogged(SDL_HINT_VIDEO_DRIVER, "cocoa", "macOS Metal bridge");
		// Metal-first with graceful fallback so NULL-name SDL_CreateRenderer
		// calls can never hard-fail when the Metal driver is unavailable.
		SDL3_SetHintDefaultLogged(SDL_HINT_RENDER_DRIVER, "metal,gpu,software", "macOS Metal bridge");
		SDL3_SetHintDefaultLogged(SDL_HINT_GPU_DRIVER, "metal", "macOS Metal bridge");
		SDL3_SetHintDefaultLogged(SDL_HINT_VIDEO_METAL_AUTO_RESIZE_DRAWABLE, "1", "macOS Metal bridge");
	}
	SDL3_SetANGLEHintDefaults();
#endif
}

static void SDL3_SetAppMetadataDefaults(void) {
	if (s_sdlAppMetadataAttempted) {
		return;
	}
	s_sdlAppMetadataAttempted = true;

	// Keep the Wayland app_id aligned with the installed openq4.desktop file so
	// compositors can group the window and select the packaged icon correctly.
	if (!SDL_SetAppMetadata(GAME_NAME, PROJECT_VERSION, "openq4")) {
		Sys_Printf("SDL3: failed to set application metadata: %s\n", SDL_GetError());
	}
}

/*
===============
Sys_SDL_ApplyVideoHintDefaults

Called by the early startup splash/console path before its
SDL_InitSubSystem(SDL_INIT_VIDEO)/SDL_CreateRenderer calls so application
metadata and platform hint defaults (including the macOS Metal bridge
render-driver selection) are in effect for the first SDL video use of the
process, not just for GLimp_Init. Safe to call repeatedly; the hints are set
at default priority and metadata is attempted once.
===============
*/
void Sys_SDL_ApplyVideoHintDefaults(void) {
	SDL3_SetAppMetadataDefaults();
	SDL3_SetVideoHintDefaults();
}

static void SDL3_UpdateVideoDriverProfile(void) {
	const char *driverName = SDL_GetCurrentVideoDriver();
	if (driverName == NULL || driverName[0] == '\0') {
		driverName = "unknown";
	}

	idStr::snPrintf(s_sdlVideoDriverName, sizeof(s_sdlVideoDriverName), "%s", driverName);

	if (SDL3_StringEquals(driverName, "wayland")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_WAYLAND;
	} else if (SDL3_StringEquals(driverName, "x11")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_X11;
	} else if (SDL3_StringEquals(driverName, "windows")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_WINDOWS;
	} else if (SDL3_StringEquals(driverName, "cocoa")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_COCOA;
	} else if (SDL3_StringEquals(driverName, "uikit")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_UIKIT;
	} else if (SDL3_StringEquals(driverName, "android")) {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_ANDROID;
	} else {
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_UNKNOWN;
	}
}

static openq4::sdl3::VideoDriverKind SDL3_CurrentVideoDriverKind(void) {
	switch (s_sdlVideoDriver) {
		case SDL3_VIDEO_DRIVER_WAYLAND: return openq4::sdl3::VideoDriverKind::Wayland;
		case SDL3_VIDEO_DRIVER_X11: return openq4::sdl3::VideoDriverKind::X11;
		case SDL3_VIDEO_DRIVER_WINDOWS: return openq4::sdl3::VideoDriverKind::Windows;
		case SDL3_VIDEO_DRIVER_COCOA: return openq4::sdl3::VideoDriverKind::Cocoa;
		case SDL3_VIDEO_DRIVER_UIKIT: return openq4::sdl3::VideoDriverKind::UIKit;
		case SDL3_VIDEO_DRIVER_ANDROID: return openq4::sdl3::VideoDriverKind::Android;
		default: return openq4::sdl3::VideoDriverKind::Unknown;
	}
}

static bool SDL3_IsNativeWaylandVideoDriver(void) {
	return s_sdlVideoDriver == SDL3_VIDEO_DRIVER_WAYLAND;
}

static bool SDL3_IsSystemManagedUIKitDriver(void) {
	return openq4::sdl3::IsSystemManagedUIKitDriver(SDL3_CurrentVideoDriverKind());
}

bool Sys_SDL_IsGameWindowFocused(void) {
	if (s_sdlAppInBackground || !s_sdlVideoReferenceHeld || s_sdlWindow == NULL) {
		return false;
	}

	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
#if defined(__APPLE__) && TARGET_OS_IPHONE
	// UIKit foreground windows do not set desktop SDL_WINDOW_INPUT_FOCUS.
	return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
#else
	return (flags & SDL_WINDOW_INPUT_FOCUS) != 0 &&
		(flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
#endif
}

// False while the game window shows nothing: hidden (r_hiddenWindow, batch
// jobs), minimized, not created yet, or the app is in the background. The
// frame limiter then presents at most 60 Hz on every platform (HF-07).
bool Sys_SDL_IsGameWindowShown(void) {
	if (s_sdlAppInBackground || !s_sdlVideoReferenceHeld || s_sdlWindow == NULL) {
		return false;
	}
	return (SDL_GetWindowFlags(s_sdlWindow) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
}

// The refresh rate of the display the game window is on, 0 when unknown, for
// the frame-pacing reports. Looked up at most twice a second.
float Sys_SDL_GetWindowRefreshHz(void) {
	static Uint64 lastLookupMsec = 0;
	static float refreshHz = 0.0f;
	if (!s_sdlVideoReferenceHeld || s_sdlWindow == NULL) {
		lastLookupMsec = 0;
		refreshHz = 0.0f;
		return 0.0f;
	}
	const Uint64 nowMsec = SDL_GetTicks();
	if (lastLookupMsec == 0 || nowMsec - lastLookupMsec >= 500) {
		lastLookupMsec = nowMsec > 0 ? nowMsec : 1;
		refreshHz = 0.0f;
		const SDL_DisplayID display = SDL_GetDisplayForWindow(s_sdlWindow);
		const SDL_DisplayMode *mode = display != 0 ? SDL_GetCurrentDisplayMode(display) : NULL;
		if (mode != NULL && mode->refresh_rate > 0.0f) {
			refreshHz = mode->refresh_rate;
		}
	}
	return refreshHz;
}

static bool SDL3_UseAbsoluteWindowPlacement(void) {
	return openq4::sdl3::UsesAbsoluteWindowPlacement(SDL3_CurrentVideoDriverKind());
}

static void SDL3_PrintVideoDriverSummary(void) {
	if (s_sdlVideoDriverSummaryLogged) {
		return;
	}

	common->Printf("SDL3: current video driver: %s\n", s_sdlVideoDriverName);

	const int driverCount = SDL_GetNumVideoDrivers();
	common->Printf("SDL3: available video drivers:");
	for (int i = 0; i < driverCount; ++i) {
		const char *driverName = SDL_GetVideoDriver(i);
		common->Printf(" %s", (driverName != NULL && driverName[0] != '\0') ? driverName : "<unknown>");
	}
	common->Printf("\n");

#if defined(OPENQ4_SDL3_LINUX_HOST)
	common->Printf(
		"SDL3: Linux video environment: OPENQ4_FORCE_X11=%s OPENQ4_WAYLAND_DISABLE_LIBDECOR=%s OPENQ4_WAYLAND_PREFER_LIBDECOR=%s OPENQ4_WAYLAND_SYNC_WINDOW_OPS=%s SDL_VIDEO_DRIVER=%s SDL_VIDEODRIVER=%s WAYLAND_DISPLAY=%s DISPLAY=%s\n",
		SDL3_EnvString("OPENQ4_FORCE_X11"),
		SDL3_EnvString("OPENQ4_WAYLAND_DISABLE_LIBDECOR"),
		SDL3_EnvString("OPENQ4_WAYLAND_PREFER_LIBDECOR"),
		SDL3_EnvString("OPENQ4_WAYLAND_SYNC_WINDOW_OPS"),
		SDL3_EnvString("SDL_VIDEO_DRIVER"),
		SDL3_EnvString("SDL_VIDEODRIVER"),
		SDL3_EnvString("WAYLAND_DISPLAY"),
		SDL3_EnvString("DISPLAY"));

	if (SDL3_IsNativeWaylandVideoDriver()) {
		common->Printf(
			"SDL3: native Wayland active; compositor-controlled window placement and Wayland-first OpenGL fallback ordering enabled.\n");
		common->Printf(
			"SDL3: Wayland hints: ALLOW_LIBDECOR=%s PREFER_LIBDECOR=%s MODE_EMULATION=%s MODE_SCALING=%s SCALE_TO_DISPLAY=%s SYNC_WINDOW_OPERATIONS=%s\n",
			SDL3_HintString(SDL_HINT_VIDEO_WAYLAND_ALLOW_LIBDECOR),
			SDL3_HintString(SDL_HINT_VIDEO_WAYLAND_PREFER_LIBDECOR),
			SDL3_HintString(SDL_HINT_VIDEO_WAYLAND_MODE_EMULATION),
			SDL3_HintString(SDL_HINT_VIDEO_WAYLAND_MODE_SCALING),
			SDL3_HintString(SDL_HINT_VIDEO_WAYLAND_SCALE_TO_DISPLAY),
			SDL3_HintString(SDL_HINT_VIDEO_SYNC_WINDOW_OPERATIONS));
	} else if (s_sdlVideoDriver == SDL3_VIDEO_DRIVER_X11 && getenv("WAYLAND_DISPLAY") != NULL) {
		common->Printf("SDL3: X11 video driver active in a Wayland session; running through XWayland.\n");
	}
#endif

	s_sdlVideoDriverSummaryLogged = true;
}

static void SDL3_PrintGraphicsBridgeSummary(void) {
	if (s_sdlGraphicsBridgeSummaryLogged) {
		return;
	}

	common->Printf("SDL3: graphics bridge: %s\n", SDL3_GraphicsBridgeDescription());

#if defined(OPENQ4_SDL3_DARWIN_HOST)
	if (SDL3_IsMacOSMetalBridge()) {
		common->Printf(
			"SDL3: macOS Metal bridge keeps rendering on the existing OpenGL compatibility path; no native Metal renderer rewrite is selected.\n");
		common->Printf(
			"SDL3: macOS Metal bridge hints: SDL_VIDEO_DRIVER=%s SDL_RENDER_DRIVER=%s SDL_GPU_DRIVER=%s SDL_VIDEO_METAL_AUTO_RESIZE_DRAWABLE=%s\n",
			SDL3_HintString(SDL_HINT_VIDEO_DRIVER),
			SDL3_HintString(SDL_HINT_RENDER_DRIVER),
			SDL3_HintString(SDL_HINT_GPU_DRIVER),
			SDL3_HintString(SDL_HINT_VIDEO_METAL_AUTO_RESIZE_DRAWABLE));
	}
#endif

	s_sdlGraphicsBridgeSummaryLogged = true;
}

static void SDL3_QueueKeyboardInput(int key, bool down, int time) {
	if (key <= 0 || key >= K_LAST_KEY) {
		return;
	}
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	const int next = (s_keyboardHead + 1) & SDL3_INPUT_QUEUE_MASK;
	if (next == s_keyboardTail) {
		Sys_InvalidateEventQueue(); // Legacy eviction is observable before loss.
		// Tracked or not, the oldest input goes; the native owner retires on the changed token.
		s_keyboardDisposition[s_keyboardTail] = {};
        s_keyboardRetirementSerials[s_keyboardTail] = 0;
		s_keyboardTail = (s_keyboardTail + 1) & SDL3_INPUT_QUEUE_MASK;
	}
	s_keyboardDisposition[s_keyboardHead] = {};
    s_keyboardRetirementSerials[s_keyboardHead] = 0;
	s_keyboardQueue[s_keyboardHead].key = key;
	s_keyboardQueue[s_keyboardHead].down = down;
	s_keyboardQueue[s_keyboardHead].time = time;
	s_keyboardHead = next;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
}

static void SDL3_QueueMouseInput(int action, int value, int time) {
	if (!SDL3_ShouldQueueMousePoll(action, value)) {
		return;
	}
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	const int next = (s_mouseHead + 1) & SDL3_INPUT_QUEUE_MASK;
	if (next == s_mouseTail) {
		Sys_InvalidateEventQueue(); // Legacy eviction is observable before loss.
		// Tracked or not, the oldest input goes; the native owner retires on the changed token.
		s_mouseDisposition[s_mouseTail] = {};
        s_mouseRetirementSerials[s_mouseTail] = 0;
		s_mouseTail = (s_mouseTail + 1) & SDL3_INPUT_QUEUE_MASK;
	}
	s_mouseDisposition[s_mouseHead] = {};
    s_mouseRetirementSerials[s_mouseHead] = 0;
	s_mouseQueue[s_mouseHead].action = action;
	s_mouseQueue[s_mouseHead].value = value;
	s_mouseQueue[s_mouseHead].time = time;
	s_mouseHead = next;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
}

#ifndef ID_DEDICATED
void RetainedUI_QueueInput(const retainedUIInput_t& event, int time) {
	if (!RetainedUI_IsOpen()) return;
	void* payload = Mem_Alloc(sizeof(event)); memcpy(payload,&event,sizeof(event));
	Sys_QueEvent(time,SE_RETAINED_UI,static_cast<int>(RetainedUI_InputGeneration()),0,sizeof(event),payload);
}
#endif
static bool s_retainedKeyOwners[K_LAST_KEY] = {};
static bool SDL3_QueueRetainedKey(int key, bool down, bool repeated, int source, int time, bool allowConsoleKey = true, bool shiftDown = false) {
	if (key <= 0 || key >= K_LAST_KEY) return false;
	const bool previouslyOwned = s_retainedKeyOwners[key];
	if (!down) s_retainedKeyOwners[key] = false;
	const bool reserved = (allowConsoleKey && (key == Sys_GetConsoleKey(false) || key == Sys_GetConsoleKey(true) || key == K_SC_GRAVE)) ||
		(key == K_ESCAPE && (shiftDown || idKeyInput::IsDown(K_SHIFT)));
	if (RetainedUI_IsOpen() && !(console && console->Active()) && !reserved) {
		s_retainedKeyOwners[key] = down;
		retainedUIInput_t event;
		event.kind = retainedUIInput_t::KEY; event.key = key; event.source = source;
		event.down = down; event.repeated = repeated;
		RetainedUI_QueueInput(event,time);
		return true;
	}
	// A repeat belonging to the old menu must not run a gameplay binding.
	return previouslyOwned && down;
}
static void SDL3_QueueRetainedPointer(float x, float y, int time) {
	retainedUIInput_t event; event.kind = retainedUIInput_t::POINTER; event.x = x; event.y = y;
	RetainedUI_QueueInput(event,time);
}
static void SDL3_QueueRetainedFocus(bool focused, int time) {
	retainedUIInput_t event; event.kind = retainedUIInput_t::FOCUS; event.down = focused;
	RetainedUI_QueueInput(event,time);
}
static void SDL3_QueueRetainedCancel(int time) {
	retainedUIInput_t event; event.kind = retainedUIInput_t::CANCEL;
	RetainedUI_QueueInput(event,time);
}
static bool SDL3_IsLoadingOrInitScreen(void) {
	return Session_IsLoadingOrInitScreen();
}

static bool SDL3_ShouldRouteMenuMouse(void) {
	// Disabled input and hidden batch-render windows must never synchronize or
	// warp the host cursor when a GUI becomes active.
	if (!s_sdlWindow || !win32.in_mouse.GetBool() || (SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_HIDDEN)) {
		return false;
	}
	if (SDL3_IsLoadingOrInitScreen()) {
		return false;
	}
	return ( session != NULL && session->IsGUIActive() ) || ( console != NULL && console->Active() );
}

static idUserInterface *SDL3_GetActiveMenuGui(void) {
	if (RetainedUI_IsOpen()) return NULL;
	// The GUI that receives menu input, which may be a retained screen covering
	// the active one (the main menu's home screen); its cursor is the one drawn.
	return ( session != NULL ) ? Session_MenuInputGUI() : NULL;
}

static bool SDL3_IsMouseCaptured(void) {
	if (!s_sdlWindow) {
		return false;
	}
	return SDL_GetWindowRelativeMouseMode(s_sdlWindow) || SDL_GetWindowMouseGrab(s_sdlWindow);
}

// Warping or confining the pointer moves the *user's* cursor, not just ours.  A
// window created hidden (r_hiddenWindow, used by batch renderer jobs and the
// automated smokes) or one that is minimized has no pointer to own, and neither
// does a run with mouse input disabled.  win32.activeApp starts out true and is
// only corrected by a focus event, which a hidden window never receives, so the
// focus guard below cannot catch this on its own.  Deliberately not a focus test:
// that is already handled for the grab, and widening it here risks normal play.
static bool SDL3_OwnsSystemPointer(void) {
	if (!s_sdlWindow || !win32.in_mouse.GetBool()) {
		return false;
	}
	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
}

static bool s_sdlLoadingContinueClickthrough = false;

static void SDL3_UpdateLoadingContinueClickthrough(void) {
#ifndef ID_DEDICATED
	const bool wantClickthrough = openQ4_AcceptingLoadingContinueInput();
	if (wantClickthrough == s_sdlLoadingContinueClickthrough) {
		return;
	}
	s_sdlLoadingContinueClickthrough = wantClickthrough;
	if (wantClickthrough) {
		// Mouse grab is disabled during level loads; allow a click that refocuses
		// the game window on "press any key to continue" to dismiss the gate in one click.
		(void)SDL_SetHintWithPriority(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1", SDL_HINT_NORMAL);
	} else {
		(void)SDL_ResetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH);
	}
#endif
}

static void SDL3_SetMouseHintDefaults(void) {
	(void)SDL_SetHintWithPriority(SDL_HINT_MOUSE_RELATIVE_MODE_CENTER, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_MOUSE_RELATIVE_WARP_MOTION, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_MOUSE_TOUCH_EVENTS, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_TOUCH_MOUSE_EVENTS, "0", SDL_HINT_DEFAULT);
}

static void SDL3_SetControllerHintDefaults(void) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
#if defined(__APPLE__) && TARGET_OS_IPHONE
	// Disable HIDAPI on UIKit: SDL's iOS HIDAPI driver probes CoreBluetooth
	// (requiring Bluetooth privacy prompts), whereas all iOS/visionOS gamepads
	// are handled cleanly via Apple's GameController / MFi backend.
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "0", SDL_HINT_OVERRIDE);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_STEAM, "0", SDL_HINT_OVERRIDE);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_MFI, "1", SDL_HINT_DEFAULT);
#else
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "auto", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_PS4, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_STEAM, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_SWITCH2, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_XBOX, "1", SDL_HINT_DEFAULT);
#if defined(OPENQ4_SDL3_LINUX_HOST)
	(void)SDL_SetHintWithPriority(SDL_HINT_HIDAPI_UDEV, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_LINUX_CLASSIC, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_LINUX_DEADZONES, "0", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_HIDAPI_STEAMDECK, "1", SDL_HINT_DEFAULT);
#endif
#if defined(OPENQ4_SDL3_DARWIN_HOST)
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_IOKIT, "1", SDL_HINT_DEFAULT);
	(void)SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_MFI, "1", SDL_HINT_DEFAULT);
#endif
#endif
#endif
}

static void SDL3_ResetMenuMouseTracking(void) {
	s_haveMenuMousePosition = false;
	s_menuMouseX = 0.0f;
	s_menuMouseY = 0.0f;
	s_menuMouseRemainderX = 0.0f;
	s_menuMouseRemainderY = 0.0f;
	s_ignoreNextMenuWarpMotion = false;
	s_menuWarpWindowX = 0.0f;
	s_menuWarpWindowY = 0.0f;
}

static void SDL3_SetMenuMouseTrackingPosition(float cursorX, float cursorY) {
	s_haveMenuMousePosition = true;
	s_menuMouseGui = SDL3_GetActiveMenuGui();
	s_menuMouseX = cursorX;
	s_menuMouseY = cursorY;
	s_menuMouseRemainderX = 0.0f;
	s_menuMouseRemainderY = 0.0f;
	s_haveAbsoluteMousePosition = false;
}

static void SDL3_InvalidateMenuMouseRouting(void) {
	SDL3_ResetMenuMouseTracking();
	s_menuMouseRouteActive = false;
}

static bool SDL3_ShouldHideCursorForLoadingOrInit(void) {
	if (!s_sdlWindow || !SDL3_IsLoadingOrInitScreen()) {
		return false;
	}
	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	if ((flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) != 0) {
		return false;
	}
	return win32.activeApp && (win32.cdsFullscreen || s_menuMouseInsideWindow);
}

static void SDL3_UpdateCursorVisibility(void) {
	if (!s_sdlWindow) {
		return;
	}

	if (SDL3_IsMouseCaptured()) {
		(void)SDL_HideCursor();
		return;
	}

	if (SDL3_ShouldHideCursorForLoadingOrInit()) {
		(void)SDL_HideCursor();
		return;
	}

	if (SDL3_ShouldRouteMenuMouse() && win32.activeApp && (win32.cdsFullscreen || s_menuMouseInsideWindow) &&
		!(RetainedUI_IsOpen() && !(console && console->Active()))) {
		(void)SDL_HideCursor();
		return;
	}

	(void)SDL_ShowCursor();
}

static int SDL3_ConsumeMouseDelta(float delta, float &remainder) {
	if (!std::isfinite(delta) || !std::isfinite(remainder)) {
		remainder = 0.0f;
		return 0;
	}
	const float accumulated = delta + remainder;
	if (!std::isfinite(accumulated)) {
		remainder = 0.0f;
		return 0;
	}
	const float clampedAccumulated = idMath::ClampFloat(
		-static_cast<float>(SDL3_MAX_MOUSE_DELTA_PER_EVENT),
		static_cast<float>(SDL3_MAX_MOUSE_DELTA_PER_EVENT),
		accumulated);
	const int whole = static_cast<int>(clampedAccumulated);
	remainder = clampedAccumulated - static_cast<float>(whole);
	return whole;
}

static openq4::MouseMotionReport SDL3_MouseMotionReport(const SDL_MouseMotionEvent &motion) {
	openq4::MouseMotionReport report;
	report.window = static_cast<std::uint32_t>(motion.windowID);
	report.device = static_cast<std::uint32_t>(motion.which);
	report.timestamp = motion.timestamp;
	report.buttons = static_cast<std::uint32_t>(motion.state);
	report.x = motion.x;
	report.y = motion.y;
	report.xrel = motion.xrel;
	report.yrel = motion.yrel;
	return report;
}

/*
===============
SDL3_JoinMouseMotionRun

openQ4 (HF-09): folds the motion reports queued straight behind `motion` into
it, under the rule in MouseMotionRun.h, and returns how many reports it now
holds. A high-rate mouse queues one report per poll, up to 8000 a second;
joined, each run costs one SE_MOUSE event and one poll entry per axis however
many reports it held. Only this thread takes events from SDL's queue, so the
report seen at its head is the one the take below removes; the peek also
skips SDL's poll sentinel, so a report the raw input thread queued since this
cycle's pump can join and is handled a frame sooner.
===============
*/
static int SDL3_JoinMouseMotionRun(SDL_MouseMotionEvent &motion) {
	openq4::MouseMotionReport run = SDL3_MouseMotionReport(motion);
	int reports = 1;
	SDL_Event next;
	while (SDL_PeepEvents(&next, 1, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1 &&
			next.type == SDL_EVENT_MOUSE_MOTION &&
			openq4::MouseMotionRunAccepts(run, reports, SDL3_MouseMotionReport(next.motion))) {
		if (SDL_PeepEvents(&next, 1, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION) != 1) {
			break;
		}
		openq4::MouseMotionRunJoin(run, SDL3_MouseMotionReport(next.motion));
		++reports;
	}
	if (reports > 1) {
		motion.timestamp = run.timestamp;
		motion.state = static_cast<SDL_MouseButtonFlags>(run.buttons);
		motion.x = run.x;
		motion.y = run.y;
		motion.xrel = run.xrel;
		motion.yrel = run.yrel;
	}
	s_mouseMotionReports += static_cast<std::uint64_t>(reports);
	s_mouseMotionReportsJoined += static_cast<std::uint64_t>(reports - 1);
	return reports;
}

typedef struct {
	float guiWidth;
	float guiHeight;
	float pixelWidth;
	float pixelHeight;
	float drawAreaX;
	float drawAreaY;
	float drawAreaWidth;
	float drawAreaHeight;
	float windowToPixelX;
	float windowToPixelY;
	float pixelToWindowX;
	float pixelToWindowY;
	float xScale;
	float yScale;
	float xOffset;
	float yOffset;
} sdl3GuiMouseTransform_t;

static bool SDL3_BuildGuiMouseTransform(sdl3GuiMouseTransform_t &transform) {
	if (!s_sdlWindow) {
		return false;
	}

	int windowWidth = 0;
	int windowHeight = 0;
	int pixelWidth = 0;
	int pixelHeight = 0;

	if (!SDL_GetWindowSize(s_sdlWindow, &windowWidth, &windowHeight) || windowWidth <= 0 || windowHeight <= 0) {
		return false;
	}

	if (!SDL_GetWindowSizeInPixels(s_sdlWindow, &pixelWidth, &pixelHeight) || pixelWidth <= 0 || pixelHeight <= 0) {
		pixelWidth = windowWidth;
		pixelHeight = windowHeight;
	}

	transform.guiWidth = static_cast<float>(SCREEN_WIDTH);
	transform.guiHeight = static_cast<float>(SCREEN_HEIGHT);
	transform.pixelWidth = static_cast<float>(pixelWidth);
	transform.pixelHeight = static_cast<float>(pixelHeight);
	transform.windowToPixelX = static_cast<float>(pixelWidth) / static_cast<float>(windowWidth);
	transform.windowToPixelY = static_cast<float>(pixelHeight) / static_cast<float>(windowHeight);
	transform.pixelToWindowX = static_cast<float>(windowWidth) / static_cast<float>(pixelWidth);
	transform.pixelToWindowY = static_cast<float>(windowHeight) / static_cast<float>(pixelHeight);

	// Match the fullscreen-2D viewport region (selected monitor on multi-monitor spans).
	transform.drawAreaX = static_cast<float>(engineWindowState.uiViewportX);
	transform.drawAreaY = static_cast<float>(engineWindowState.uiViewportY);
	transform.drawAreaWidth = static_cast<float>(engineWindowState.uiViewportWidth);
	transform.drawAreaHeight = static_cast<float>(engineWindowState.uiViewportHeight);

	if (transform.drawAreaWidth <= 0.0f || transform.drawAreaHeight <= 0.0f) {
		transform.drawAreaX = 0.0f;
		transform.drawAreaY = 0.0f;
		transform.drawAreaWidth = transform.pixelWidth;
		transform.drawAreaHeight = transform.pixelHeight;
	} else {
		transform.drawAreaX = idMath::ClampFloat(0.0f, transform.pixelWidth, transform.drawAreaX);
		transform.drawAreaY = idMath::ClampFloat(0.0f, transform.pixelHeight, transform.drawAreaY);
		if (transform.drawAreaX + transform.drawAreaWidth > transform.pixelWidth) {
			transform.drawAreaWidth = transform.pixelWidth - transform.drawAreaX;
		}
		if (transform.drawAreaY + transform.drawAreaHeight > transform.pixelHeight) {
			transform.drawAreaHeight = transform.pixelHeight - transform.drawAreaY;
		}
		if (transform.drawAreaWidth <= 0.0f || transform.drawAreaHeight <= 0.0f) {
			transform.drawAreaX = 0.0f;
			transform.drawAreaY = 0.0f;
			transform.drawAreaWidth = transform.pixelWidth;
			transform.drawAreaHeight = transform.pixelHeight;
		}
	}

	static idCVar *uiAspectCorrectionCVar = NULL;
	if (uiAspectCorrectionCVar == NULL && cvarSystem != NULL) {
		uiAspectCorrectionCVar = cvarSystem->Find("ui_aspectCorrection");
	}
	const bool preserveAspect = (uiAspectCorrectionCVar != NULL)
		? uiAspectCorrectionCVar->GetBool()
		: cvarSystem->GetCVarBool("ui_aspectCorrection");
	if (preserveAspect) {
		const float scaleX = transform.drawAreaWidth / transform.guiWidth;
		const float scaleY = transform.drawAreaHeight / transform.guiHeight;
		const float uniformPhysicalScale = (scaleX < scaleY) ? scaleX : scaleY;
		const float drawWidth = transform.guiWidth * uniformPhysicalScale;
		const float drawHeight = transform.guiHeight * uniformPhysicalScale;
		const float virtualPerPhysicalX = transform.guiWidth / transform.drawAreaWidth;
		const float virtualPerPhysicalY = transform.guiHeight / transform.drawAreaHeight;
		transform.xScale = uniformPhysicalScale * virtualPerPhysicalX;
		transform.yScale = uniformPhysicalScale * virtualPerPhysicalY;
		transform.xOffset = (transform.drawAreaWidth - drawWidth) * 0.5f * virtualPerPhysicalX;
		transform.yOffset = (transform.drawAreaHeight - drawHeight) * 0.5f * virtualPerPhysicalY;
	} else {
		transform.xScale = 1.0f;
		transform.yScale = 1.0f;
		transform.xOffset = 0.0f;
		transform.yOffset = 0.0f;
	}

	if (transform.xScale <= 0.0f || transform.yScale <= 0.0f) {
		return false;
	}

	return true;
}

static bool SDL3_GetActiveGuiTextInputState(idRectangle &area, float &cursorOffset) {
	idUserInterface *activeGui = SDL3_GetActiveMenuGui();
	return activeGui != NULL && activeGui->GetTextInputState(area, cursorOffset);
}

// The text input area SDL was last given, for SDL3_UpdateTextInputArea.
static SDL_Window *s_textInputAreaWindow = NULL;
static SDL_Rect s_textInputArea = { 0, 0, 0, 0 };
static int s_textInputAreaCursor = 0;

static void SDL3_UpdateTextInputArea(void) {
	if (!s_sdlWindow || !s_sdlTextInputActive) {
		s_textInputAreaWindow = NULL;
		return;
	}

	int windowWidth = 0;
	int windowHeight = 0;
	if (!SDL_GetWindowSize(s_sdlWindow, &windowWidth, &windowHeight) ||
			windowWidth <= 0 || windowHeight <= 0) {
		return;
	}

	// Give the native IME a stable command-line area for the console. Focused
	// GUI edit controls expose their exact field rectangle and visible caret
	// offset below. Coordinates passed to SDL are logical window units, not
	// high-DPI drawable pixels.
	SDL_Rect textArea;
	int cursorOffset = 0;
	if (console != NULL && console->Active()) {
		const int margin = idMath::ClampInt(0, windowWidth / 4, 8);
		const int height = idMath::ClampInt(1, windowHeight, 32);
		textArea.x = margin;
		textArea.y = idMath::ClampInt(0, windowHeight - 1, windowHeight - height);
		textArea.w = idMath::ClampInt(1, windowWidth, windowWidth - (margin * 2));
		textArea.h = height;
		cursorOffset = idMath::ClampInt(0, textArea.w, 16);
	} else {
		idRectangle guiArea;
		float guiCursorOffset = 0.0f;
		sdl3GuiMouseTransform_t transform;
		if (!SDL3_GetActiveGuiTextInputState(guiArea, guiCursorOffset) ||
				!SDL3_BuildGuiMouseTransform(transform)) {
			return;
		}

		const float guiToPixelX = transform.xScale * (transform.drawAreaWidth / transform.guiWidth);
		const float guiToPixelY = transform.yScale * (transform.drawAreaHeight / transform.guiHeight);
		const float pixelX = transform.drawAreaX +
			((guiArea.x * transform.xScale) + transform.xOffset) * (transform.drawAreaWidth / transform.guiWidth);
		const float pixelY = transform.drawAreaY +
			((guiArea.y * transform.yScale) + transform.yOffset) * (transform.drawAreaHeight / transform.guiHeight);
		const int anchorX = idMath::ClampInt(0, windowWidth - 1, static_cast<int>(pixelX * transform.pixelToWindowX));
		const int anchorY = idMath::ClampInt(0, windowHeight - 1, static_cast<int>(pixelY * transform.pixelToWindowY));
		const int requestedWidth = static_cast<int>(guiArea.w * guiToPixelX * transform.pixelToWindowX);
		const int requestedHeight = static_cast<int>(guiArea.h * guiToPixelY * transform.pixelToWindowY);
		textArea.x = anchorX;
		textArea.y = anchorY;
		textArea.w = idMath::ClampInt(1, windowWidth - anchorX, requestedWidth);
		textArea.h = idMath::ClampInt(1, windowHeight - anchorY, requestedHeight);
		cursorOffset = idMath::ClampInt(
			0,
			textArea.w,
			static_cast<int>(guiCursorOffset * guiToPixelX * transform.pixelToWindowX));
	}

	// openQ4 (HF-09): this runs twice a frame while text input is on; on
	// Windows each update is three IME calls, so pass on only a change.
	if (s_textInputAreaWindow == s_sdlWindow && s_textInputAreaCursor == cursorOffset &&
			SDL_memcmp(&s_textInputArea, &textArea, sizeof(textArea)) == 0) {
		return;
	}
	if (!SDL_SetTextInputArea(s_sdlWindow, &textArea, cursorOffset)) {
		common->DPrintf("SDL3: text input candidate area could not be updated: %s\n", SDL_GetError());
		s_textInputAreaWindow = NULL;
		return;
	}
	s_textInputAreaWindow = s_sdlWindow;
	s_textInputArea = textArea;
	s_textInputAreaCursor = cursorOffset;
}

static void SDL3_UpdateTextInputState(void) {
	if (!s_sdlWindow) {
		s_sdlTextInputActive = false;
		s_textInputAreaWindow = NULL;
		return;
	}

	idRectangle guiTextArea;
	float guiCursorOffset = 0.0f;
	const bool consoleAcceptsText = console != NULL && console->Active();
	const bool guiAcceptsText = SDL3_GetActiveGuiTextInputState(guiTextArea, guiCursorOffset);
	const bool shouldAcceptText = win32.activeApp && (consoleAcceptsText || guiAcceptsText);
	if (shouldAcceptText && !s_sdlTextInputActive) {
		bool started = false;
#if defined(__APPLE__) && TARGET_OS_IPHONE
		struct StartTextReq {
			SDL_Window *window;
			bool ok;
		} req = { s_sdlWindow, false };
		SDL3_RunOnAppleMainSync([](void *ctx) {
			StartTextReq *r = static_cast<StartTextReq *>(ctx);
			r->ok = SDL_StartTextInput(r->window);
		}, &req);
		started = req.ok;
#else
		started = SDL_StartTextInput(s_sdlWindow);
#endif
		if (started) {
			s_sdlTextInputActive = true;
			s_sdlTextInputFailureLogged = false;
			// a new session (perhaps of a new window) is always given its area
			s_textInputAreaWindow = NULL;
		} else if (!s_sdlTextInputFailureLogged) {
			common->Printf("SDL3: text input could not be enabled: %s\n", SDL_GetError());
			s_sdlTextInputFailureLogged = true;
		}
	} else if (!shouldAcceptText && s_sdlTextInputActive) {
#if defined(__APPLE__) && TARGET_OS_IPHONE
		SDL3_RunOnAppleMainSync([](void *ctx) {
			SDL_Window *win = static_cast<SDL_Window *>(ctx);
			(void)SDL_ClearComposition(win);
			(void)SDL_StopTextInput(win);
		}, s_sdlWindow);
#else
		(void)SDL_ClearComposition(s_sdlWindow);
		(void)SDL_StopTextInput(s_sdlWindow);
#endif
		s_sdlTextInputActive = false;
		s_sdlTextInputFailureLogged = false;
	}

	SDL3_UpdateTextInputArea();
}

static bool SDL3_MapWindowMouseToGuiCursor(float windowMouseX, float windowMouseY, float &cursorX, float &cursorY) {
	sdl3GuiMouseTransform_t transform;
	if (!SDL3_BuildGuiMouseTransform(transform)) {
		return false;
	}

	float pixelMouseX = windowMouseX * transform.windowToPixelX - transform.drawAreaX;
	float pixelMouseY = windowMouseY * transform.windowToPixelY - transform.drawAreaY;
	const float drawX = pixelMouseX * (transform.guiWidth / transform.drawAreaWidth);
	const float drawY = pixelMouseY * (transform.guiHeight / transform.drawAreaHeight);

	cursorX = (drawX - transform.xOffset) / transform.xScale;
	cursorY = (drawY - transform.yOffset) / transform.yScale;
	return true;
}

static bool SDL3_MapWindowMouseToConsoleCursor(float windowMouseX, float windowMouseY, float &cursorX, float &cursorY) {
	sdl3GuiMouseTransform_t transform;
	if (!SDL3_BuildGuiMouseTransform(transform)) {
		return false;
	}

	float pixelMouseX = windowMouseX * transform.windowToPixelX - transform.drawAreaX;
	float pixelMouseY = windowMouseY * transform.windowToPixelY - transform.drawAreaY;

	cursorX = pixelMouseX * (static_cast<float>(SCREEN_WIDTH) / transform.drawAreaWidth);
	cursorY = pixelMouseY * (static_cast<float>(SCREEN_HEIGHT) / transform.drawAreaHeight);

	return true;
}

static bool SDL3_MapWindowMouseToRoutedCursor(float windowMouseX, float windowMouseY, float &cursorX, float &cursorY) {
	if (console != NULL && console->Active()) {
		return SDL3_MapWindowMouseToConsoleCursor(windowMouseX, windowMouseY, cursorX, cursorY);
	}

	idUserInterface *activeGui = SDL3_GetActiveMenuGui();
	if (activeGui != NULL) {
		return SDL3_MapWindowMouseToGuiCursor(windowMouseX, windowMouseY, cursorX, cursorY);
	}

	return false;
}

// The same menu GUI can also miss steps: it ignores input while its view loads
// or while one screen hands off to the next, and it clamps its cursor while the
// pointer is outside the UI viewport. Once the event queue is empty every step
// sent so far has been delivered, so a cursor more than a step's rounding away
// from our tracking lost some.
static bool SDL3_MenuCursorMissedSteps(idUserInterface *gui) {
	if (!s_haveMenuMousePosition || (console != NULL && console->Active()) || Sys_HasQueuedEvents()) {
		return false;
	}
	return fabsf(gui->CursorX() - s_menuMouseX) > 1.5f || fabsf(gui->CursorY() - s_menuMouseY) > 1.5f;
}

static bool SDL3_UpdateRoutedMouseDelta(float menuMouseX, float menuMouseY, int &dx, int &dy) {
	// When the menu GUI changes (a retained screen opens centred over the main
	// menu), or it missed steps, its cursor is not where the pointer is. Take the
	// next step from that cursor so it lands on the pointer; otherwise the offset
	// was kept for good and the drawn cursor's reach was a rectangle short of the
	// screen's edges until the user swung against the other side. Later steps
	// come from our own tracking: several motion events can arrive before the
	// GUI applies any of them.
	idUserInterface *activeGui = SDL3_GetActiveMenuGui();
	if (activeGui != NULL && (!s_haveMenuMousePosition || activeGui != s_menuMouseGui ||
			SDL3_MenuCursorMissedSteps(activeGui))) {
		SDL3_SetMenuMouseTrackingPosition(activeGui->CursorX(), activeGui->CursorY());
	}

	float previousX = 0.0f;
	float previousY = 0.0f;
	if (!s_haveMenuMousePosition) {
		SDL3_SetMenuMouseTrackingPosition(menuMouseX, menuMouseY);
		return true;
	}
	previousX = s_menuMouseX;
	previousY = s_menuMouseY;

	dx = SDL3_ConsumeMouseDelta(menuMouseX - previousX, s_menuMouseRemainderX);
	dy = SDL3_ConsumeMouseDelta(menuMouseY - previousY, s_menuMouseRemainderY);
	s_menuMouseX = menuMouseX;
	s_menuMouseY = menuMouseY;
	s_haveMenuMousePosition = true;
	s_haveAbsoluteMousePosition = false;
	return true;
}

static void SDL3_QueueMouseDelta(int dx, int dy, int eventTime) {
	if (dx == 0 && dy == 0) {
		return;
	}

	Sys_QueEvent(eventTime, SE_MOUSE, dx, dy, 0, NULL);
	if (dx != 0) {
		SDL3_QueueMouseInput(M_DELTAX, dx, eventTime);
	}
	if (dy != 0) {
		SDL3_QueueMouseInput(M_DELTAY, dy, eventTime);
	}
}

static void SDL3_QueueControllerActivity(int eventTime, int value) {
	// SE_JOYSTICK_AXIS is consumed by the framework's active-input tracker.  SDL
	// keeps gameplay axes on the polled path, so this lightweight event carries
	// only post-deadzone device activity and cannot alter a usercmd.
	if (idMath::Abs(value) >= 16) {
		Sys_QueEvent(eventTime, SE_JOYSTICK_AXIS, AXIS_SIDE, idMath::ClampChar(value), 0, NULL);
	}
}

static void SDL3_LogPressedKeyName(int key, SDL_Scancode scancode, SDL_Keycode keycode) {
#ifndef ID_DEDICATED
	if (key <= 0 || key >= K_LAST_KEY || !in_namePressed.GetBool()) {
		return;
	}
	const char *bindName = idKeyInput::KeyNumToString(key, false);
	const char *displayName = idKeyInput::KeyNumToString(key, true);
	if (scancode != SDL_SCANCODE_UNKNOWN) {
		const char *sdlScancodeName = SDL_GetScancodeName(scancode);
		const char *sdlKeyName = (keycode != SDLK_UNKNOWN) ? SDL_GetKeyName(keycode) : "";
		if (bindName != NULL && displayName != NULL && idStr::Cmp(bindName, displayName) != 0) {
			common->Printf("in_namePressed: bind=\"%s\" label=\"%s\" keynum=%d (sdl scancode=\"%s\" key=\"%s\")\n",
				bindName, displayName, key,
				sdlScancodeName ? sdlScancodeName : "",
				sdlKeyName ? sdlKeyName : "");
		} else {
			common->Printf("in_namePressed: bind=\"%s\" keynum=%d (sdl scancode=\"%s\" key=\"%s\")\n",
				bindName ? bindName : "", key,
				sdlScancodeName ? sdlScancodeName : "",
				sdlKeyName ? sdlKeyName : "");
		}
	} else {
		if (bindName != NULL && displayName != NULL && idStr::Cmp(bindName, displayName) != 0) {
			common->Printf("in_namePressed: bind=\"%s\" label=\"%s\" keynum=%d\n", bindName, displayName, key);
		} else {
			common->Printf("in_namePressed: bind=\"%s\" keynum=%d\n", bindName ? bindName : "", key);
		}
	}
#else
	(void)key;
	(void)scancode;
	(void)keycode;
#endif
}

static void SDL3_QueueMouseButtonEvent(int key, bool down, int eventTime, bool pollState) {
	if (key == 0) {
		return;
	}
	if (down) {
		SDL3_LogPressedKeyName(key, SDL_SCANCODE_UNKNOWN, SDLK_UNKNOWN);
	}
	const int buttonIndex = key - K_MOUSE1;
	const Uint32 buttonBit = (buttonIndex >= 0 && buttonIndex < 32) ? (1u << buttonIndex) : 0u;
	if (down) {
		s_sdlRoutedMouseButtonDownMask |= buttonBit;
		if (pollState) {
			s_sdlRoutedMouseButtonPollMask |= buttonBit;
		} else {
			s_sdlRoutedMouseButtonPollMask &= ~buttonBit;
		}
	} else {
		if ((s_sdlRoutedMouseButtonPollMask & buttonBit) != 0u) {
			pollState = true;
		}
		s_sdlRoutedMouseButtonDownMask &= ~buttonBit;
		s_sdlRoutedMouseButtonPollMask &= ~buttonBit;
	}

	if (!SDL3_QueueRetainedKey(key,down,false,4096+key,eventTime))
		Sys_QueEvent(eventTime, SE_KEY, key, down ? 1 : 0, 0, NULL);
	if (pollState) {
		SDL3_QueueMouseInput(M_ACTION1 + (key - K_MOUSE1), down ? 1 : 0, eventTime);
	}
}

static bool SDL3_SetRoutedCursorFromWindowPosition(float windowMouseX, float windowMouseY, int &dx, int &dy) {
	if (RetainedUI_IsOpen() && !(console && console->Active())) {
		if (!std::isfinite(windowMouseX) || !std::isfinite(windowMouseY)) return false;
		dx = dy = 0;
		SDL3_QueueRetainedPointer(windowMouseX,windowMouseY,Sys_Milliseconds());
		return true;
	}
	float cursorX = 0.0f;
	float cursorY = 0.0f;
	if (!SDL3_MapWindowMouseToRoutedCursor(windowMouseX, windowMouseY, cursorX, cursorY)) {
		SDL3_ResetMenuMouseTracking();
		return false;
	}

	if (console != NULL && console->Active()) {
		console->SetMousePosition(cursorX, cursorY);
	} else {
		idUserInterface *activeGui = SDL3_GetActiveMenuGui();
		if (activeGui != NULL) {
			activeGui->SetCursor(cursorX, cursorY);
		}
	}

	s_menuMouseInsideWindow = true;
	return SDL3_UpdateRoutedMouseDelta(cursorX, cursorY, dx, dy);
}

static void SDL3_SyncSystemMouseToActiveCursor(void) {
	if (!SDL3_ShouldRouteMenuMouse() || !win32.activeApp) {
		return;
	}
	// While a VR session owns controller input, the weapon hand drives menus
	// through Sys_PostVRPointer. Polling or warping the desktop OS mouse here
	// yanks the menu cursor back to the stale desktop cursor every frame,
	// producing two offset cursors and continuous hover-sound flicker.
	if (VR_HasInputFocus()) {
		return;
	}
	// Retained controls consume the absolute coordinates in queued SDL motion
	// and button events. They never move the OS cursor to a 640x480 GUI cursor.
	if (RetainedUI_IsOpen() && !(console && console->Active())) return;

	if (!SDL3_OwnsSystemPointer()) {
		return;
	}

	if (console != NULL && console->Active()) {
		float windowMouseX = 0.0f;
		float windowMouseY = 0.0f;
		(void)SDL_GetMouseState(&windowMouseX, &windowMouseY);

		float cursorX = 0.0f;
		float cursorY = 0.0f;
		if (!SDL3_MapWindowMouseToConsoleCursor(windowMouseX, windowMouseY, cursorX, cursorY)) {
			return;
		}

		console->SetMousePosition(cursorX, cursorY);
		s_ignoreNextMenuWarpMotion = false;
		s_menuMouseInsideWindow = true;
		SDL3_SetMenuMouseTrackingPosition(cursorX, cursorY);
		return;
	}

	idUserInterface *activeGui = SDL3_GetActiveMenuGui();
	if (activeGui != NULL) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
		float windowMouseX = 0.0f;
		float windowMouseY = 0.0f;
		(void)SDL_GetMouseState(&windowMouseX, &windowMouseY);

		float cursorX = 0.0f;
		float cursorY = 0.0f;
		if (!SDL3_MapWindowMouseToGuiCursor(windowMouseX, windowMouseY, cursorX, cursorY)) {
			return;
		}

		activeGui->SetCursor(cursorX, cursorY);
		s_ignoreNextMenuWarpMotion = false;
		s_menuMouseInsideWindow = true;
		SDL3_SetMenuMouseTrackingPosition(cursorX, cursorY);
		return;
#else
		sdl3GuiMouseTransform_t transform;
		if (!SDL3_BuildGuiMouseTransform(transform)) {
			return;
		}

		const float cursorX = activeGui->CursorX();
		const float cursorY = activeGui->CursorY();
		const float drawX = (cursorX * transform.xScale) + transform.xOffset;
		const float drawY = (cursorY * transform.yScale) + transform.yOffset;
		const float pixelMouseX = transform.drawAreaX + drawX * (transform.drawAreaWidth / transform.guiWidth);
		const float pixelMouseY = transform.drawAreaY + drawY * (transform.drawAreaHeight / transform.guiHeight);
		const float windowMouseX = pixelMouseX * transform.pixelToWindowX;
		const float windowMouseY = pixelMouseY * transform.pixelToWindowY;

		SDL_WarpMouseInWindow(s_sdlWindow, windowMouseX, windowMouseY);
		s_ignoreNextMenuWarpMotion = true;
		s_menuWarpWindowX = windowMouseX;
		s_menuWarpWindowY = windowMouseY;
		s_menuMouseInsideWindow = true;
		SDL3_SetMenuMouseTrackingPosition(cursorX, cursorY);
		return;
#endif
	}
}

static int SDL3_ClampJoystickValue(int value) {
	if (value < -127) {
		return -127;
	}
	if (value > 127) {
		return 127;
	}
	return value;
}

static float SDL3_ClampRange(float value, float minValue, float maxValue) {
	if (!std::isfinite(value)) {
		return minValue;
	}
	if (value < minValue) {
		return minValue;
	}
	if (value > maxValue) {
		return maxValue;
	}
	return value;
}

static Uint16 SDL3_ClampRumbleValue(float value) {
	if (!std::isfinite(value) || value <= 0.0f) {
		return 0;
	}
	if (value >= 1.0f) {
		return 0xffff;
	}
	return static_cast<Uint16>(value * 65535.0f + 0.5f);
}

static float SDL3_ClampUnit(float value) {
	return SDL3_ClampRange(value, 0.0f, 1.0f);
}

static float SDL3_ClampRumbleScale(float value) {
	return SDL3_ClampRange(value, 0.0f, 2.0f);
}

static SDL_PowerState SDL3_GetControllerPowerInfo(int &percent) {
	percent = -1;
	const char *probe = in_joystickPowerProbe.GetString();
	if (probe[0] != '\0' && (s_sdlGamepad || s_sdlJoystick)) {
		// in_joystickPowerProbe: "<state> <percent>"
		idCmdArgs args;
		args.TokenizeString(probe, false);
		percent = args.Argc() > 1 ? idMath::ClampInt(0, 100, atoi(args.Argv(1))) : -1;
		if (!idStr::Icmp(args.Argv(0), "battery")) {
			return SDL_POWERSTATE_ON_BATTERY;
		}
		if (!idStr::Icmp(args.Argv(0), "charging")) {
			return SDL_POWERSTATE_CHARGING;
		}
		if (!idStr::Icmp(args.Argv(0), "charged")) {
			return SDL_POWERSTATE_CHARGED;
		}
		if (!idStr::Icmp(args.Argv(0), "wired")) {
			return SDL_POWERSTATE_NO_BATTERY;
		}
		percent = -1;
		return SDL_POWERSTATE_UNKNOWN;
	}
	if (s_sdlGamepad) {
		return SDL_GetGamepadPowerInfo(s_sdlGamepad, &percent);
	}
	if (s_sdlJoystick) {
		return SDL_GetJoystickPowerInfo(s_sdlJoystick, &percent);
	}
	return SDL_POWERSTATE_UNKNOWN;
}

static void SDL3_UpdateLowBatteryRumbleLog(bool active, int percent, float cap) {
	if (active == s_lowBatteryRumbleScaleActive && (!active || percent == s_lowBatteryRumblePercent)) {
		return;
	}

	if (active) {
		common->Printf("controller: battery at %d%%; capping effective rumble scale to %.2f\n", percent, cap);
	} else if (s_lowBatteryRumbleScaleActive) {
		common->Printf("controller: battery recovered; restoring configured rumble scale.\n");
	}

	s_lowBatteryRumbleScaleActive = active;
	s_lowBatteryRumblePercent = active ? percent : -1;
}

static float SDL3_GetEffectiveRumbleScale(void) {
	const float configuredScale = SDL3_ClampRumbleScale(in_joystickRumbleScale.GetFloat());
	const int threshold = in_joystickLowBatteryRumbleThreshold.GetInteger();
	const float lowBatteryCap = SDL3_ClampRumbleScale(in_joystickLowBatteryRumbleScale.GetFloat());

	if (configuredScale <= 0.0f || lowBatteryCap >= configuredScale || threshold <= 0) {
		SDL3_UpdateLowBatteryRumbleLog(false, -1, lowBatteryCap);
		return configuredScale;
	}

	int percent = -1;
	const SDL_PowerState powerState = SDL3_GetControllerPowerInfo(percent);
	const bool lowBattery =
		powerState == SDL_POWERSTATE_ON_BATTERY &&
		percent >= 0 &&
		percent <= threshold;

	SDL3_UpdateLowBatteryRumbleLog(lowBattery, percent, lowBatteryCap);
	return lowBattery ? lowBatteryCap : configuredScale;
}

static float SDL3_NormalizeSignedAxisFloat(Sint16 value) {
	float normalized = static_cast<float>(value) / 32767.0f;
	if (normalized < -1.0f) {
		normalized = -1.0f;
	} else if (normalized > 1.0f) {
		normalized = 1.0f;
	}
	return normalized;
}

// A radial selector uses physical direction and its own 35% threshold. Keep
// this sample before the configurable aiming dead zone, response curve and
// inversion; applying those first would move the wheel's threshold.
static void SDL3_PublishRadialStick(Sint16 rawX, Sint16 rawY) {
	if (cvarSystem == NULL || !cvarSystem->IsInitialized()) {
		return;
	}
	// openQ4 (HF-09): an axis is written only when its sample changed, or when
	// something else rewrote the cvar since; formatting the float for the cvar
	// cost more than the rest of the axis update.
	static const char *const names[2] = { "ui_radialStickX", "ui_radialStickY" };
	static bool written[2] = { false, false };
	static Sint16 writtenRaw[2] = { 0, 0 };
	static float writtenValue[2] = { 0.0f, 0.0f };	// what the cvar read back as
	const Sint16 raw[2] = { rawX, rawY };
	for (int axis = 0; axis < 2; ++axis) {
		if (written[axis] && raw[axis] == writtenRaw[axis] && cvarSystem->GetCVarFloat(names[axis]) == writtenValue[axis]) {
			continue;
		}
		cvarSystem->SetCVarFloat(names[axis], SDL3_NormalizeSignedAxisFloat(raw[axis]));
		written[axis] = true;
		writtenRaw[axis] = raw[axis];
		writtenValue[axis] = cvarSystem->GetCVarFloat(names[axis]);
	}
}

static int SDL3_AxisFloatToJoystickValue(float value) {
	if (!std::isfinite(value)) {
		return 0;
	}
	return SDL3_ClampJoystickValue(static_cast<int>(roundf(value * 127.0f)));
}

// openQ4 (PAD-02): both sticks go through openq4::ShapeStick (ControllerLook.h).
static float SDL3_StickDeadZone(const idCVar &stick) {
	const float own = stick.GetFloat();
	return SDL3_ClampRange(own >= 0.0f ? own : in_joystickDeadZone.GetFloat(), 0.0f, 0.95f);
}

static openq4::StickShape SDL3_MoveStickShape(void) {
	openq4::StickShape shape;
	shape.innerDeadZone = SDL3_StickDeadZone(in_joystickMoveDeadZone);
	shape.outerDeadZone = in_joystickMoveOuterDeadZone.GetFloat();
	shape.curve = in_joystickMoveCurve.GetFloat();
	shape.axial = in_joystickMoveDeadZoneAxial.GetBool();
	return shape;
}

static openq4::StickShape SDL3_LookStickShape(void) {
	openq4::StickShape shape;
	shape.innerDeadZone = SDL3_StickDeadZone(in_joystickLookDeadZone);
	shape.outerDeadZone = in_joystickLookOuterDeadZone.GetFloat();
	shape.curve = in_joystickLookCurve.GetFloat();
	return shape;
}

// A throttle or other lone axis: the movement stick's dead zones, no curve.
static openq4::StickShape SDL3_LoneAxisShape(void) {
	openq4::StickShape shape = SDL3_MoveStickShape();
	shape.curve = 1.0f;
	shape.axial = false;
	return shape;
}

static void SDL3_NormalizeStickAxes(Sint16 rawX, Sint16 rawY, const openq4::StickShape &shape, int &outX, int &outY) {
	const openq4::StickValue shaped = openq4::ShapeStick(SDL3_NormalizeSignedAxisFloat(rawX), SDL3_NormalizeSignedAxisFloat(rawY), shape);
	outX = SDL3_AxisFloatToJoystickValue(shaped.x);
	outY = SDL3_AxisFloatToJoystickValue(shaped.y);
}

static int SDL3_NormalizeSignedAxis(Sint16 value, const openq4::StickShape &shape) {
	int x = 0;
	int y = 0;
	SDL3_NormalizeStickAxes(value, 0, shape, x, y);
	return x;
}

static int SDL3_NormalizeTriggerAxis(Sint16 value) {
	float normalized = static_cast<float>(value) / 32767.0f;
	normalized = SDL3_ClampUnit(normalized);

	return SDL3_AxisFloatToJoystickValue(normalized);
}

static bool SDL3_IsJoystickAxisAvailable(int axis, int numAxes) {
	return axis >= 0 && axis < numAxes;
}

static int SDL3_ResolveJoystickAxis(const idCVar &axisCVar, int autoAxis, int numAxes) {
	const int configuredAxis = axisCVar.GetInteger();
	const int axis = (configuredAxis < 0) ? autoAxis : configuredAxis;
	return SDL3_IsJoystickAxisAvailable(axis, numAxes) ? axis : -1;
}

static bool SDL3_ShouldUseDedicatedJoystickLookAxes(int lookAxisX, int lookAxisY) {
	const int mode = in_joystickUseDedicatedLookAxes.GetInteger();
	if (mode == 0) {
		return false;
	}

	if (mode > 0) {
		return lookAxisX >= 0 || lookAxisY >= 0;
	}

	return lookAxisX >= 0 && lookAxisY >= 0;
}

static bool SDL3_ShouldUseDedicatedJoystickLookAxes(int numAxes) {
	return SDL3_ShouldUseDedicatedJoystickLookAxes(
		SDL3_ResolveJoystickAxis(in_joystickLookAxisX, 2, numAxes),
		SDL3_ResolveJoystickAxis(in_joystickLookAxisY, 3, numAxes));
}

static Sint16 SDL3_GetJoystickAxisOrZero(int axis) {
	return axis >= 0 ? SDL_GetJoystickAxis(s_sdlJoystick, axis) : 0;
}

static void SDL3_NormalizeJoystickAxisPair(int axisX, int axisY, const openq4::StickShape &shape, int &outX, int &outY) {
	outX = 0;
	outY = 0;

	if (axisX >= 0 && axisY >= 0) {
		SDL3_NormalizeStickAxes(
			SDL3_GetJoystickAxisOrZero(axisX),
			SDL3_GetJoystickAxisOrZero(axisY),
			shape,
			outX,
			outY);
	} else if (axisX >= 0) {
		outX = SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(axisX), shape);
	} else if (axisY >= 0) {
		outY = SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(axisY), shape);
	}
}

static const int s_joyKeys[32] = {
	K_JOY1, K_JOY2, K_JOY3, K_JOY4, K_JOY5, K_JOY6, K_JOY7, K_JOY8,
	K_JOY9, K_JOY10, K_JOY11, K_JOY12, K_JOY13, K_JOY14, K_JOY15, K_JOY16,
	K_JOY17, K_JOY18, K_JOY19, K_JOY20, K_JOY21, K_JOY22, K_JOY23, K_JOY24,
	K_JOY25, K_JOY26, K_JOY27, K_JOY28, K_JOY29, K_JOY30, K_JOY31, K_JOY32
};

static const int s_auxKeys[16] = {
	K_AUX1, K_AUX2, K_AUX3, K_AUX4, K_AUX5, K_AUX6, K_AUX7, K_AUX8,
	K_AUX9, K_AUX10, K_AUX11, K_AUX12, K_AUX13, K_AUX14, K_AUX15, K_AUX16
};

static int SDL3_JoyKeyFromOrdinal(int ordinal) {
	if (ordinal < 0) {
		return 0;
	}

	if (ordinal < static_cast<int>(sizeof(s_joyKeys) / sizeof(s_joyKeys[0]))) {
		return s_joyKeys[ordinal];
	}

	ordinal -= static_cast<int>(sizeof(s_joyKeys) / sizeof(s_joyKeys[0]));
	if (ordinal < static_cast<int>(sizeof(s_auxKeys) / sizeof(s_auxKeys[0]))) {
		return s_auxKeys[ordinal];
	}

	return 0;
}

static int SDL3_MapGamepadButton(Uint8 button) {
	switch (button) {
		case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return K_JOY1;
		case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return K_JOY2;
		case SDL_GAMEPAD_BUTTON_SOUTH: return K_JOY3;
		case SDL_GAMEPAD_BUTTON_EAST: return K_JOY4;
		case SDL_GAMEPAD_BUTTON_NORTH: return K_JOY5;
		case SDL_GAMEPAD_BUTTON_WEST: return K_JOY6;
		case SDL_GAMEPAD_BUTTON_START: return K_JOY7;
		case SDL_GAMEPAD_BUTTON_BACK: return K_JOY8;
		case SDL_GAMEPAD_BUTTON_DPAD_UP: return K_JOY9;
		case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return K_JOY10;
		case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return K_JOY11;
		case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return K_JOY12;
		case SDL_GAMEPAD_BUTTON_LEFT_STICK: return K_JOY13;
		case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return K_JOY14;
		case SDL_GAMEPAD_BUTTON_GUIDE: return K_JOY17;
		case SDL_GAMEPAD_BUTTON_TOUCHPAD: return K_JOY18;
		case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return K_JOY19;
		case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return K_JOY20;
		case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return K_JOY21;
		case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return K_JOY22;
		case SDL_GAMEPAD_BUTTON_MISC1: return K_JOY23;
		case SDL_GAMEPAD_BUTTON_MISC2: return K_JOY24;
		case SDL_GAMEPAD_BUTTON_MISC3: return K_JOY25;
		case SDL_GAMEPAD_BUTTON_MISC4: return K_JOY26;
		case SDL_GAMEPAD_BUTTON_MISC5: return K_JOY27;
		case SDL_GAMEPAD_BUTTON_MISC6: return K_JOY28;
		default:
			break;
	}

	return 0;
}

static void SDL3_ResetRumbleState(void) {
	s_joystickRumbleActive = false;
	s_joystickRumbleLow = 0;
	s_joystickRumbleHigh = 0;
	s_joystickRumbleUntilTime = 0;
	s_joystickRumbleLastUpdateTime = 0;
}

static bool SDL3_HasRumbleTarget(void) {
	return s_sdlGamepad != NULL || s_sdlJoystick != NULL;
}

static bool SDL3_SendControllerRumble(Uint16 low, Uint16 high, Uint32 durationMsec) {
	if (s_sdlGamepad) {
		return SDL_RumbleGamepad(s_sdlGamepad, low, high, durationMsec);
	}
	if (s_sdlJoystick) {
		return SDL_RumbleJoystick(s_sdlJoystick, low, high, durationMsec);
	}
	return false;
}

static void SDL3_ResetExpiredRumbleState(int now) {
	if (s_joystickRumbleActive && now >= s_joystickRumbleUntilTime) {
		SDL3_ResetRumbleState();
	}
}

static void SDL3_StopControllerRumble(void) {
	if (SDL3_HasRumbleTarget()) {
		(void)SDL3_SendControllerRumble(0, 0, 0);
	}
	if (s_sdlGamepad && (s_triggerRumbleLeft != 0 || s_triggerRumbleRight != 0)) {
		(void)SDL_RumbleGamepadTriggers(s_sdlGamepad, 0, 0, 0);
	}
	s_triggerRumbleLeft = 0;
	s_triggerRumbleRight = 0;
	s_triggerRumbleUntilTime = 0;
	SDL3_ResetRumbleState();
}

static bool SDL3_ActiveGamepadHas(const char *capability) {
	return s_sdlGamepad != NULL && SDL_GetBooleanProperty(SDL_GetGamepadProperties(s_sdlGamepad), capability, false);
}

/*
===============
SDL3_SendTriggerFeel

A DualSense's adaptive triggers (PAD-08): the trigger's resistance follows
the held weapon. The 47-byte state is the DualSense output report SDL passes
through SDL_SendGamepadEffect; bit 0x04 of its first byte writes the right
trigger's 11-byte effect at offset 10 and bit 0x08 the left trigger's at 21.
Effect 0x05 clears, 0x01 is resistance from a start position at a force, and
0x06 is a vibration at a frequency and strength from a start position. Both
triggers get the weapon's feel; the one not firing is zoom, lighter.
===============
*/
static void SDL3_SendTriggerFeel(int feel) {
	if (!s_sdlGamepad || SDL_GetRealGamepadType(s_sdlGamepad) != SDL_GAMEPAD_TYPE_PS5) {
		return;
	}
	static const Uint8 effects[4][11] = {
		{ 0x05, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },		// none
		{ 0x01, 0, 60, 0, 0, 0, 0, 0, 0, 0, 0 },	// light: a little resistance all the way
		{ 0x01, 0, 160, 0, 0, 0, 0, 0, 0, 0, 0 },	// heavy: firm resistance all the way
		{ 0x06, 15, 63, 128, 0, 0, 0, 0, 0, 0, 0 },	// beam: resistance and a hum once pulled
	};
	static const Uint8 clear[11] = { 0x05, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
	const int index = idMath::ClampInt(0, 3, feel);
	// the weapon's feel goes on whichever trigger fires; the other is cleared
	const bool leftFires = idStr::Icmp(idKeyInput::GetBinding(K_JOY16), "_attack") == 0;
	Uint8 state[47];
	memset(state, 0, sizeof(state));
	state[0] = 0x04 | 0x08;
	memcpy(state + 10, leftFires ? clear : effects[index], 11);
	memcpy(state + 21, leftFires ? effects[index] : clear, 11);
	(void)SDL_SendGamepadEffect(s_sdlGamepad, state, sizeof(state));
}

// Before the active controller stops being it, and when play stops: the
// triggers go slack.
static void SDL3_ClearControllerFeedback(void) {
	if (s_sdlGamepad && s_feedbackSentFeel > 0 && SDL_GamepadConnected(s_sdlGamepad)) {
		SDL3_SendTriggerFeel(CONTROLLER_FEEL_NONE);
	}
	s_feedbackSentFeel = -1;
	s_feedbackSentColor = -1;
}

/*
===============
SDL3_UpdateControllerFeedback

Once a frame (PAD-08): the active controller's light and trigger feel follow
what the game last said about the player. The light shows the team in a team
match, health in single-player (green through amber to red) and openQ4's
orange otherwise. The trigger feel is the held weapon's during play and
nothing in a menu, the console or once the game stops saying.
===============
*/
static void SDL3_UpdateControllerFeedback(void) {
	if (!s_sdlGamepad) {
		return;
	}
	const int now = Sys_Milliseconds();
	const bool playing = now - s_feedbackStateTime < 500 && !SDL3_ShouldRouteMenuMouse();

	if (in_joystickLight.GetBool() && SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN)) {
		int red = 255, green = 96, blue = 0;
		if (playing && s_feedbackTeam == 0) {
			red = 40; green = 255; blue = 40;		// Marine
		} else if (playing && s_feedbackTeam == 1) {
			red = 255; green = 60; blue = 0;		// Strogg
		} else if (playing && s_feedbackHealth >= 0) {
			const float health = idMath::ClampFloat(0.0f, 1.0f, s_feedbackHealth / 100.0f);
			red = health >= 0.5f ? static_cast<int>(255.0f * (1.0f - health) * 2.0f) : 255;
			green = health >= 0.5f ? 255 : static_cast<int>(255.0f * health * 2.0f);
			// coarse steps: a light that changes with every point of health floods the controller
			red = (red / 32) * 32;
			green = (green / 32) * 32;
			blue = 0;
		}
		const int color = (red << 16) | (green << 8) | blue;
		if (color != s_feedbackSentColor && now - s_feedbackColorTime >= 150) {
			(void)SDL_SetGamepadLED(s_sdlGamepad, static_cast<Uint8>(red), static_cast<Uint8>(green), static_cast<Uint8>(blue));
			s_feedbackSentColor = color;
			s_feedbackColorTime = now;
		}
	}

	const int feel = (playing && in_joystick.GetBool() && in_joystickRumble.GetBool() && in_joystickAdaptiveTriggers.GetBool()) ?
		s_feedbackFeel : CONTROLLER_FEEL_NONE;
	if (feel != s_feedbackSentFeel) {
		if (feel != CONTROLLER_FEEL_NONE || s_feedbackSentFeel > 0) {
			SDL3_SendTriggerFeel(feel);
		}
		s_feedbackSentFeel = feel;
	}
}


/*
===============
SDL3_UpdateRumbleTest

Once a frame (PAD-07): the rumble test's steps. Each motor the active
controller has runs for SDL3_RUMBLE_TEST_ON_MSEC of its turn, strong, light,
left trigger, right trigger, and the test ends after the last. It drives SDL
directly: the Rumble switch, its strength and the menus' silence are for play.
===============
*/
static void SDL3_UpdateRumbleTest(void) {
	if (s_rumbleTestStart == 0) {
		return;
	}
	if (!s_sdlGamepad) {
		s_rumbleTestStart = 0;
		s_rumbleTestStep = 0;
		return;
	}
	const bool motors = SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN);
	const bool triggers = SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN);
	int steps[4];
	int count = 0;
	if (motors) {
		steps[count++] = 1;
		steps[count++] = 2;
	}
	if (triggers) {
		steps[count++] = 3;
		steps[count++] = 4;
	}
	const int elapsed = Sys_Milliseconds() - s_rumbleTestStart;
	const int turn = elapsed / SDL3_RUMBLE_TEST_STEP_MSEC;
	const bool done = elapsed < 0 || turn >= count;
	const int step = (!done && elapsed % SDL3_RUMBLE_TEST_STEP_MSEC < SDL3_RUMBLE_TEST_ON_MSEC) ? steps[turn] : 0;
	if (step != s_rumbleTestStep) {
		const Uint16 level = 0xA000;
		if (motors) {
			(void)SDL_RumbleGamepad(s_sdlGamepad, step == 1 ? level : 0, step == 2 ? level : 0,
				step == 1 || step == 2 ? SDL3_RUMBLE_TEST_ON_MSEC : 0);
		}
		if (triggers) {
			(void)SDL_RumbleGamepadTriggers(s_sdlGamepad, step == 3 ? level : 0, step == 4 ? level : 0,
				step == 3 || step == 4 ? SDL3_RUMBLE_TEST_ON_MSEC : 0);
		}
		s_rumbleTestStep = step;
	}
	if (done) {
		s_rumbleTestStart = 0;
		s_rumbleTestStep = 0;
	}
}


static bool SDL3_ShouldSkipRumbleUpdate(Uint16 low, Uint16 high, int now, int untilTime) {
	return s_joystickRumbleActive &&
		s_joystickRumbleLow == low &&
		s_joystickRumbleHigh == high &&
		now < s_joystickRumbleLastUpdateTime + SDL3_RUMBLE_DEBOUNCE_MSEC &&
		untilTime <= s_joystickRumbleUntilTime + SDL3_RUMBLE_DEBOUNCE_MSEC;
}

// openQ4 (HF-09): whether the active controller's axes already show this poll
// cycle's state, so a later axis event of the same cycle has nothing to add.
static bool SDL3_ControllerAxesCurrent(SDL_JoystickID device) {
	return device != 0 && s_controllerAxesDevice == device && s_controllerAxesCycle == s_sdlPollCycle;
}

static void SDL3_NoteControllerAxesSampled(SDL_JoystickID device) {
	s_controllerAxesDevice = device;
	s_controllerAxesCycle = s_sdlPollCycle;
	++s_controllerAxisSamples;
}

static void SDL3_ClearJoystickAxisStateUnlocked(void) {
	memset(s_joystickAxisState, 0, sizeof(s_joystickAxisState));
	// cleared axes are no longer the device's: the next axis event samples it again
	s_controllerAxesDevice = 0;
}

static void SDL3_ClearJoystickState(void) {
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	SDL3_ClearJoystickAxisStateUnlocked();
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
	SDL3_PublishRadialStick(0, 0);
}

static void SDL3_ClearControllerTrackingStateUnlocked(void) {
	SDL3_ClearJoystickAxisStateUnlocked();
	memset(s_gamepadButtonsDown, 0, sizeof(s_gamepadButtonsDown));
	s_gamepadLeftTriggerDown = false;
	s_gamepadRightTriggerDown = false;
	memset(s_joystickButtonsDown, 0, sizeof(s_joystickButtonsDown));
	s_joystickHatState = SDL_HAT_CENTERED;
}

static void SDL3_ClearControllerTrackingState(void) {
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	SDL3_ClearControllerTrackingStateUnlocked();
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
	SDL3_PublishRadialStick(0, 0);
}

static void SDL3_PostControllerKeyEvent(int key, bool down, int eventTime) {
	if (key == 0) {
		return;
	}
	if (down) {
		SDL3_LogPressedKeyName(key, SDL_SCANCODE_UNKNOWN, SDLK_UNKNOWN);
	}

	if (!SDL3_QueueRetainedKey(key,down,false,2048+key,eventTime))
		Sys_QueEvent(eventTime, SE_KEY, key, down ? 1 : 0, 0, NULL);
	SDL3_QueueKeyboardInput(key, down, eventTime);
}

static bool SDL3_TriggerButtonIsDown(int triggerValue, bool wasDown, int pressThreshold) {
	if (pressThreshold <= 0) {
		return triggerValue > 0;
	}

	const int releaseThreshold = idMath::ClampInt(1, pressThreshold, pressThreshold - 8);
	return wasDown ? triggerValue >= releaseThreshold : triggerValue >= pressThreshold;
}

static void SDL3_UpdateTriggerButtons(int leftTrigger, int rightTrigger, int eventTime) {
	const float threshold = SDL3_ClampUnit(in_joystickTriggerThreshold.GetFloat());
	const int pressThreshold = static_cast<int>(roundf(threshold * 127.0f));
	const bool leftDown = SDL3_TriggerButtonIsDown(leftTrigger, s_gamepadLeftTriggerDown, pressThreshold);
	const bool rightDown = SDL3_TriggerButtonIsDown(rightTrigger, s_gamepadRightTriggerDown, pressThreshold);

	if (leftDown != s_gamepadLeftTriggerDown) {
		s_gamepadLeftTriggerDown = leftDown;
		SDL3_PostControllerKeyEvent(K_JOY16, leftDown, eventTime);
	}
	if (rightDown != s_gamepadRightTriggerDown) {
		s_gamepadRightTriggerDown = rightDown;
		SDL3_PostControllerKeyEvent(K_JOY15, rightDown, eventTime);
	}
}

static void SDL3_UpdateGamepadAxes(int eventTime) {
	if (!s_sdlGamepad) {
		SDL3_ClearJoystickState();
		return;
	}

	const bool southpaw = in_joystickSouthpaw.GetBool();
	const SDL_GamepadAxis moveAxisX = southpaw ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX;
	const SDL_GamepadAxis moveAxisY = southpaw ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY;
	const SDL_GamepadAxis lookAxisX = southpaw ? SDL_GAMEPAD_AXIS_LEFTX : SDL_GAMEPAD_AXIS_RIGHTX;
	const SDL_GamepadAxis lookAxisY = southpaw ? SDL_GAMEPAD_AXIS_LEFTY : SDL_GAMEPAD_AXIS_RIGHTY;
	const Sint16 rawLookX = SDL_GetGamepadAxis(s_sdlGamepad, lookAxisX);
	const Sint16 rawLookY = SDL_GetGamepadAxis(s_sdlGamepad, lookAxisY);
	SDL3_PublishRadialStick(rawLookX, rawLookY);
	int moveX = 0;
	int moveY = 0;
	int lookX = 0;
	int lookY = 0;

	SDL3_NormalizeStickAxes(
		SDL_GetGamepadAxis(s_sdlGamepad, moveAxisX),
		SDL_GetGamepadAxis(s_sdlGamepad, moveAxisY),
		SDL3_MoveStickShape(),
		moveX,
		moveY);
	SDL3_NormalizeStickAxes(
		rawLookX,
		rawLookY,
		SDL3_LookStickShape(),
		lookX,
		lookY);

	moveY = -moveY;
	if (in_joystickInvertLook.GetBool()) {
		lookY = -lookY;
	}

	const int leftTrigger = SDL3_NormalizeTriggerAxis(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
	const int rightTrigger = SDL3_NormalizeTriggerAxis(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));

	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	s_joystickAxisState[AXIS_SIDE] = lookX;
	s_joystickAxisState[AXIS_FORWARD] = lookY;
	// Keep SDL gamepad triggers available as modern digital binds (LT/RT) instead of
	// also folding them into the legacy vertical movement axis.
	s_joystickAxisState[AXIS_UP] = 0;
	s_joystickAxisState[AXIS_ROLL] = 127;
	s_joystickAxisState[AXIS_YAW] = moveX;
	s_joystickAxisState[AXIS_PITCH] = moveY;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);

	SDL3_UpdateTriggerButtons(leftTrigger, rightTrigger, eventTime);
	const int activity = Max(Max(idMath::Abs(moveX), idMath::Abs(moveY)), Max(idMath::Abs(lookX), idMath::Abs(lookY)));
	SDL3_QueueControllerActivity(eventTime, activity);
	SDL3_NoteControllerAxesSampled(s_sdlGamepadId);
}

static void SDL3_UpdateJoystickAxes(void) {
	if (!s_sdlJoystick) {
		SDL3_ClearJoystickState();
		return;
	}

	const openq4::StickShape loneAxis = SDL3_LoneAxisShape();
	const int numAxes = SDL_GetNumJoystickAxes(s_sdlJoystick);
	int moveAxisX = SDL3_ResolveJoystickAxis(in_joystickMoveAxisX, 0, numAxes);
	int moveAxisY = SDL3_ResolveJoystickAxis(in_joystickMoveAxisY, 1, numAxes);
	int lookAxisX = SDL3_ResolveJoystickAxis(in_joystickLookAxisX, 2, numAxes);
	int lookAxisY = SDL3_ResolveJoystickAxis(in_joystickLookAxisY, 3, numAxes);
	const int upAxis = SDL3_ResolveJoystickAxis(in_joystickUpAxis, 4, numAxes);
	const int upAxisNegative = SDL3_ResolveJoystickAxis(in_joystickUpAxisNegative, 5, numAxes);
	const bool hasDedicatedLookAxis = SDL3_ShouldUseDedicatedJoystickLookAxes(lookAxisX, lookAxisY);

	if (hasDedicatedLookAxis && in_joystickSouthpaw.GetBool()) {
		const int oldMoveAxisX = moveAxisX;
		const int oldMoveAxisY = moveAxisY;
		moveAxisX = lookAxisX;
		moveAxisY = lookAxisY;
		lookAxisX = oldMoveAxisX;
		lookAxisY = oldMoveAxisY;
	}

	int moveX = 0;
	int moveY = 0;
	int lookX = 0;
	int lookY = 0;
	int up = 0;
	SDL3_PublishRadialStick(
		SDL3_GetJoystickAxisOrZero(hasDedicatedLookAxis ? lookAxisX : moveAxisX),
		SDL3_GetJoystickAxisOrZero(hasDedicatedLookAxis ? lookAxisY : moveAxisY));

	SDL3_NormalizeJoystickAxisPair(
		moveAxisX,
		moveAxisY,
		SDL3_MoveStickShape(),
		moveX,
		moveY);
	moveY = -moveY;

	if (hasDedicatedLookAxis) {
		SDL3_NormalizeJoystickAxisPair(
			lookAxisX,
			lookAxisY,
			SDL3_LookStickShape(),
			lookX,
			lookY);
		if (in_joystickInvertLook.GetBool()) {
			lookY = -lookY;
		}
	}

	if (upAxis >= 0 && upAxisNegative >= 0 && upAxis != upAxisNegative) {
		const int upPositive = SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(upAxis), loneAxis);
		const int upNegative = SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(upAxisNegative), loneAxis);
		up = SDL3_ClampJoystickValue(upPositive - upNegative);
	} else if (upAxis >= 0) {
		up = SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(upAxis), loneAxis);
	} else if (upAxisNegative >= 0) {
		up = -SDL3_NormalizeSignedAxis(SDL3_GetJoystickAxisOrZero(upAxisNegative), loneAxis);
	}

	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	s_joystickAxisState[AXIS_SIDE] = lookX;
	s_joystickAxisState[AXIS_FORWARD] = lookY;
	s_joystickAxisState[AXIS_UP] = up;
	s_joystickAxisState[AXIS_ROLL] = hasDedicatedLookAxis ? 127 : 0;
	s_joystickAxisState[AXIS_YAW] = moveX;
	s_joystickAxisState[AXIS_PITCH] = moveY;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);

	const int activity = Max(Max(idMath::Abs(moveX), idMath::Abs(moveY)),
		Max(Max(idMath::Abs(lookX), idMath::Abs(lookY)), idMath::Abs(up)));
	SDL3_QueueControllerActivity(Sys_Milliseconds(), activity);
	SDL3_NoteControllerAxesSampled(s_sdlJoystickId);
}

/*
===============
SDL3_UpdateStickResponseSettings

openQ4 (PAD-02): keeps the stick-response settings consistent, once a frame.

The first call, after the configs have run, fills the per-stick dead zones and
the look speeds in from the two classic settings, so an existing profile keeps
its feel and the menus have real values to show. Afterwards the classic
settings still work as before: changing in_joystickDeadZone sets both sticks,
and changing in_joystickLookSensitivity sets both look speeds.

Choosing a preset writes its curve, dead zones and boost; editing any of
those shows Custom (0) when the result matches no preset. Returns whether the
shaped axes need sampling again.
===============
*/
static bool s_stickResponseReady = false;

static float SDL3_ClassicLookSpeed(const char *turnKeySpeed) {
	// Full-stick speed through 0.15.0: the turn-key speed x Look Sensitivity x
	// the run scale, which always-run applied all the time.
	const float sensitivity = SDL3_ClampRange(in_joystickLookSensitivity.GetFloat(), 0.1f, 4.0f);
	const float runScale = cvarSystem->GetCVarBool("in_alwaysRun") ? cvarSystem->GetCVarFloat("in_anglespeedkey") : 1.0f;
	return SDL3_ClampRange(cvarSystem->GetCVarFloat(turnKeySpeed) * sensitivity * runScale, 1.0f, 720.0f);
}

static openq4::StickResponseValues SDL3_CurrentStickResponse(void) {
	openq4::StickResponseValues values;
	values.lookInnerDeadZone = in_joystickLookDeadZone.GetFloat();
	values.lookOuterDeadZone = in_joystickLookOuterDeadZone.GetFloat();
	values.moveInnerDeadZone = in_joystickMoveDeadZone.GetFloat();
	values.moveOuterDeadZone = in_joystickMoveOuterDeadZone.GetFloat();
	values.lookCurve = in_joystickLookCurve.GetFloat();
	values.boostSpeed = in_joystickTurnBoost.GetFloat();
	values.boostRamp = in_joystickTurnBoostRamp.GetFloat();
	return values;
}

static bool SDL3_UpdateStickResponseSettings(void) {
	bool changed = false;

	if (!s_stickResponseReady) {
		s_stickResponseReady = true;
		if (in_joystickLookDeadZone.GetFloat() < 0.0f) {
			in_joystickLookDeadZone.SetFloat(SDL3_ClampRange(in_joystickDeadZone.GetFloat(), 0.0f, 0.95f));
		}
		if (in_joystickMoveDeadZone.GetFloat() < 0.0f) {
			in_joystickMoveDeadZone.SetFloat(SDL3_ClampRange(in_joystickDeadZone.GetFloat(), 0.0f, 0.95f));
		}
		if (in_joystickYawSpeed.GetFloat() <= 0.0f) {
			in_joystickYawSpeed.SetFloat(SDL3_ClassicLookSpeed("in_yawspeed"));
		}
		if (in_joystickPitchSpeed.GetFloat() <= 0.0f) {
			in_joystickPitchSpeed.SetFloat(SDL3_ClassicLookSpeed("in_pitchspeed"));
		}
		changed = true;
	} else {
		if (in_joystickDeadZone.IsModified()) {
			const float deadZone = SDL3_ClampRange(in_joystickDeadZone.GetFloat(), 0.0f, 0.95f);
			in_joystickLookDeadZone.SetFloat(deadZone);
			in_joystickMoveDeadZone.SetFloat(deadZone);
			changed = true;
		}
		if (in_joystickLookSensitivity.IsModified()) {
			in_joystickYawSpeed.SetFloat(SDL3_ClassicLookSpeed("in_yawspeed"));
			in_joystickPitchSpeed.SetFloat(SDL3_ClassicLookSpeed("in_pitchspeed"));
			changed = true;
		}
		if (in_joystickResponse.IsModified()) {
			openq4::StickResponseValues preset;
			if (openq4::StickResponsePresetValues(in_joystickResponse.GetInteger(), preset)) {
				in_joystickLookDeadZone.SetFloat(preset.lookInnerDeadZone);
				in_joystickLookOuterDeadZone.SetFloat(preset.lookOuterDeadZone);
				in_joystickMoveDeadZone.SetFloat(preset.moveInnerDeadZone);
				in_joystickMoveOuterDeadZone.SetFloat(preset.moveOuterDeadZone);
				in_joystickLookCurve.SetFloat(preset.lookCurve);
				in_joystickTurnBoost.SetFloat(preset.boostSpeed);
				in_joystickTurnBoostRamp.SetFloat(preset.boostRamp);
			}
			changed = true;
		}
		if (in_joystickLookDeadZone.GetFloat() < 0.0f || in_joystickMoveDeadZone.GetFloat() < 0.0f) {
			// reset to the default by a console reset or Load Defaults: take the classic value again
			const float deadZone = SDL3_ClampRange(in_joystickDeadZone.GetFloat(), 0.0f, 0.95f);
			if (in_joystickLookDeadZone.GetFloat() < 0.0f) {
				in_joystickLookDeadZone.SetFloat(deadZone);
			}
			if (in_joystickMoveDeadZone.GetFloat() < 0.0f) {
				in_joystickMoveDeadZone.SetFloat(deadZone);
			}
			changed = true;
		}
		if (in_joystickYawSpeed.GetFloat() <= 0.0f) {
			in_joystickYawSpeed.SetFloat(SDL3_ClassicLookSpeed("in_yawspeed"));
			changed = true;
		}
		if (in_joystickPitchSpeed.GetFloat() <= 0.0f) {
			in_joystickPitchSpeed.SetFloat(SDL3_ClassicLookSpeed("in_pitchspeed"));
			changed = true;
		}
		changed = changed || in_joystickLookDeadZone.IsModified() || in_joystickMoveDeadZone.IsModified() ||
			in_joystickLookOuterDeadZone.IsModified() || in_joystickMoveOuterDeadZone.IsModified() ||
			in_joystickMoveDeadZoneAxial.IsModified() || in_joystickLookCurve.IsModified() ||
			in_joystickYawSpeed.IsModified() || in_joystickPitchSpeed.IsModified() ||
			in_joystickTurnBoost.IsModified() || in_joystickTurnBoostRamp.IsModified();
	}

	if (!changed) {
		return false;
	}

	in_joystickResponse.SetInteger(openq4::StickResponsePresetFor(SDL3_CurrentStickResponse()));

	// The classic settings follow where one value can still say it: the dead
	// zone while both sticks agree, Look Sensitivity for the turn speed.
	if (openq4::StickResponseNear(in_joystickLookDeadZone.GetFloat(), in_joystickMoveDeadZone.GetFloat()) &&
			!openq4::StickResponseNear(in_joystickDeadZone.GetFloat(), in_joystickLookDeadZone.GetFloat())) {
		in_joystickDeadZone.SetFloat(in_joystickLookDeadZone.GetFloat());
	}
	const float turnKeySpeed = cvarSystem->GetCVarFloat("in_yawspeed") *
		(cvarSystem->GetCVarBool("in_alwaysRun") ? cvarSystem->GetCVarFloat("in_anglespeedkey") : 1.0f);
	if (turnKeySpeed > 0.0f) {
		const float sensitivity = SDL3_ClampRange(in_joystickYawSpeed.GetFloat() / turnKeySpeed, 0.1f, 4.0f);
		if (fabsf(sensitivity - in_joystickLookSensitivity.GetFloat()) > 0.0005f) {
			in_joystickLookSensitivity.SetFloat(sensitivity);
		}
	}

	in_joystickDeadZone.ClearModified();
	in_joystickLookSensitivity.ClearModified();
	in_joystickResponse.ClearModified();
	in_joystickLookDeadZone.ClearModified();
	in_joystickMoveDeadZone.ClearModified();
	in_joystickLookOuterDeadZone.ClearModified();
	in_joystickMoveOuterDeadZone.ClearModified();
	in_joystickMoveDeadZoneAxial.ClearModified();
	in_joystickLookCurve.ClearModified();
	in_joystickYawSpeed.ClearModified();
	in_joystickPitchSpeed.ClearModified();
	in_joystickTurnBoost.ClearModified();
	in_joystickTurnBoostRamp.ClearModified();
	return true;
}

static void SDL3_SetJoystickHat(Uint8 newHat, int eventTime) {
	const Uint8 oldHat = s_joystickHatState;
	const bool oldUp = (oldHat & SDL_HAT_UP) != 0;
	const bool oldDown = (oldHat & SDL_HAT_DOWN) != 0;
	const bool oldRight = (oldHat & SDL_HAT_RIGHT) != 0;
	const bool oldLeft = (oldHat & SDL_HAT_LEFT) != 0;
	const bool newUp = (newHat & SDL_HAT_UP) != 0;
	const bool newDown = (newHat & SDL_HAT_DOWN) != 0;
	const bool newRight = (newHat & SDL_HAT_RIGHT) != 0;
	const bool newLeft = (newHat & SDL_HAT_LEFT) != 0;

	if (oldUp != newUp) {
		SDL3_PostControllerKeyEvent(K_JOY9, newUp, eventTime);
	}
	if (oldDown != newDown) {
		SDL3_PostControllerKeyEvent(K_JOY10, newDown, eventTime);
	}
	if (oldRight != newRight) {
		SDL3_PostControllerKeyEvent(K_JOY11, newRight, eventTime);
	}
	if (oldLeft != newLeft) {
		SDL3_PostControllerKeyEvent(K_JOY12, newLeft, eventTime);
	}

	s_joystickHatState = newHat;
}

static void SDL3_ReleaseGamepadState(int eventTime) {
	SDL3_QueueRetainedCancel(eventTime);
	for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
		if (!s_gamepadButtonsDown[i]) {
			continue;
		}
		s_gamepadButtonsDown[i] = false;
		SDL3_PostControllerKeyEvent(SDL3_MapGamepadButton(static_cast<Uint8>(i)), false, eventTime);
	}

	if (s_gamepadLeftTriggerDown) {
		s_gamepadLeftTriggerDown = false;
		SDL3_PostControllerKeyEvent(K_JOY16, false, eventTime);
	}
	if (s_gamepadRightTriggerDown) {
		s_gamepadRightTriggerDown = false;
		SDL3_PostControllerKeyEvent(K_JOY15, false, eventTime);
	}
}

static void SDL3_ReleaseJoystickState(int eventTime) {
	SDL3_QueueRetainedCancel(eventTime);
	for (int i = 0; i < SDL3_MAX_JOYSTICK_BUTTONS; ++i) {
		if (!s_joystickButtonsDown[i]) {
			continue;
		}
		s_joystickButtonsDown[i] = false;
		SDL3_PostControllerKeyEvent(SDL3_JoyKeyFromOrdinal(i), false, eventTime);
	}

	SDL3_SetJoystickHat(SDL_HAT_CENTERED, eventTime);
}

/*
===============
SDL3_DeactivateController

The active controller stops being it (PAD-01): its rumble stops and every
button, trigger and axis it held releases, so nothing stays down across a
handover or a loss. The device stays open; closing is SDL3_CloseController's.
===============
*/
static void SDL3_DeactivateController(int eventTime) {
	if (!s_sdlGamepad && !s_sdlJoystick) {
		return;
	}

	SDL3_StopControllerRumble();
	SDL3_ClearControllerFeedback();
	if (s_sdlGamepad) {
		SDL3_ReleaseGamepadState(eventTime);
		if (in_joystickPlayerLight.GetBool() && SDL_GamepadConnected(s_sdlGamepad)) {
			(void)SDL_SetGamepadPlayerIndex(s_sdlGamepad, -1);
		}
		if (s_gamepadGyroEnabled) {
			(void)SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_GYRO, false);
		}
		if (s_gamepadAccelEnabled) {
			(void)SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_ACCEL, false);
		}
	} else {
		SDL3_ReleaseJoystickState(eventTime);
	}
	s_sdlGamepad = NULL;
	s_sdlGamepadId = 0;
	s_sdlJoystick = NULL;
	s_sdlJoystickId = 0;
	s_gamepadGyroEnabled = false;
	s_gamepadAccelEnabled = false;
	s_gamepadGyroLastTimestamp = 0;
	s_gamepadTouchpadFingerActive = false;
	SDL3_ClearJoystickState();
}

static Uint64 SDL3_GamepadSensorTimestamp(const SDL_GamepadSensorEvent &event) {
	if (event.sensor_timestamp != 0) {
		return event.sensor_timestamp;
	}
	return event.timestamp;
}

static sdlController_t *SDL3_FindController(SDL_JoystickID id);
static void SDL3_ControllerIdentity(const sdlController_t &controller, char *identity, int identitySize);

/*
===============
Gyro calibration storage

in_gyroCalibration holds "<identity>,<x>,<y>,<z>" for up to eight
controllers, newest first, separated by semicolons: the bias each one's gyro
reports at rest, in radians per second.
===============
*/
static const int SDL3_MAX_GYRO_CALIBRATIONS = 8;

static bool SDL3_ParseGyroCalibration(const idStr &entry, idStr &identity, openq4::GyroVector &offset) {
	idStr fields[4];
	int field = 0;
	int start = 0;
	for (int i = 0; i <= entry.Length() && field < 4; ++i) {
		if (i == entry.Length() || entry[i] == ',') {
			fields[field++] = entry.Mid(start, i - start);
			start = i + 1;
		}
	}
	if (field != 4 || fields[0].Length() == 0) {
		return false;
	}
	identity = fields[0];
	offset.x = static_cast<float>(atof(fields[1].c_str()));
	offset.y = static_cast<float>(atof(fields[2].c_str()));
	offset.z = static_cast<float>(atof(fields[3].c_str()));
	return openq4::GyroFinite(offset) && openq4::GyroLength(offset) < 1.0f;
}

static bool SDL3_FindGyroCalibration(const char *wanted, openq4::GyroVector &offset) {
	const idStr stored = in_gyroCalibration.GetString();
	int start = 0;
	while (start < stored.Length()) {
		int end = stored.Find(';', start);
		if (end < 0) {
			end = stored.Length();
		}
		idStr identity;
		openq4::GyroVector entryOffset;
		if (SDL3_ParseGyroCalibration(stored.Mid(start, end - start), identity, entryOffset) && identity == wanted) {
			offset = entryOffset;
			return true;
		}
		start = end + 1;
	}
	return false;
}

static void SDL3_StoreGyroCalibration(const char *identity, const openq4::GyroVector &offset) {
	if (identity[0] == '\0' || strchr(identity, ',') != NULL || strchr(identity, ';') != NULL) {
		return;
	}
	openq4::GyroVector storedOffset;
	if (SDL3_FindGyroCalibration(identity, storedOffset) &&
			fabsf(storedOffset.x - offset.x) < 0.002f && fabsf(storedOffset.y - offset.y) < 0.002f &&
			fabsf(storedOffset.z - offset.z) < 0.002f) {
		// the stored value is as good; do not rewrite the config for sensor noise
		return;
	}
	idStr updated = va("%s,%.4f,%.4f,%.4f", identity, offset.x, offset.y, offset.z);
	const idStr stored = in_gyroCalibration.GetString();
	int kept = 1;
	int start = 0;
	while (start < stored.Length() && kept < SDL3_MAX_GYRO_CALIBRATIONS) {
		int end = stored.Find(';', start);
		if (end < 0) {
			end = stored.Length();
		}
		const idStr entry = stored.Mid(start, end - start);
		idStr entryIdentity;
		openq4::GyroVector entryOffset;
		if (SDL3_ParseGyroCalibration(entry, entryIdentity, entryOffset) && entryIdentity != identity) {
			updated += ";";
			updated += entry;
			++kept;
		}
		start = end + 1;
	}
	in_gyroCalibration.SetString(updated.c_str());
}

static void SDL3_PublishGyroCalibrationState(void) {
	int state = 0;
	if (s_sdlGamepad && s_gamepadGyroEnabled) {
		state = s_gyroCalibration.manual ? 2 : (s_gyroCalibration.measured ? 3 : 1);
	}
	if (in_gyroCalibrationState.GetInteger() != state) {
		in_gyroCalibrationState.SetInteger(state);
	}
}

static void SDL3_ResetGyroMotion(void) {
	s_gamepadGyroLastTimestamp = 0;
	s_gamepadGyroRemainderX = 0.0f;
	s_gamepadGyroRemainderY = 0.0f;
	s_gyroFilter = openq4::GyroFilterState();
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	s_gyroLookYaw = 0.0f;
	s_gyroLookPitch = 0.0f;
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
}

static void SDL3_UpdateGamepadSensorState(bool logCapabilities) {
	s_gamepadGyroEnabled = false;
	s_gamepadAccelEnabled = false;
	SDL3_ResetGyroMotion();

	if (!s_sdlGamepad) {
		SDL3_PublishGyroCalibrationState();
		return;
	}

	const int touchpadCount = SDL_GetNumGamepadTouchpads(s_sdlGamepad);
	const bool hasGyro = SDL_GamepadHasSensor(s_sdlGamepad, SDL_SENSOR_GYRO);
	const bool hasAccel = SDL_GamepadHasSensor(s_sdlGamepad, SDL_SENSOR_ACCEL);
	if (logCapabilities) {
		common->Printf("controller: SDL gamepad capabilities: touchpads=%d gyro=%s accelerometer=%s\n", touchpadCount,
			hasGyro ? "yes" : "no", hasAccel ? "yes" : "no");
	}

	if (!hasGyro) {
		SDL3_PublishGyroCalibrationState();
		return;
	}

	// the calibration belongs to the device: load this one's when it takes charge
	const sdlController_t *controller = SDL3_FindController(s_sdlGamepadId);
	char identity[openq4::CONTROLLER_IDENTITY_CHARS] = { 0 };
	if (controller != NULL) {
		SDL3_ControllerIdentity(*controller, identity, sizeof(identity));
	}
	if (idStr::Cmp(identity, s_gyroIdentity) != 0) {
		idStr::Copynz(s_gyroIdentity, identity, sizeof(s_gyroIdentity));
		s_gyroCalibration = openq4::GyroCalibration();
		s_gyroGravity = openq4::GyroGravity();
		s_gyroHaveAccel = false;
		openq4::GyroVector stored;
		if (SDL3_FindGyroCalibration(identity, stored)) {
			s_gyroCalibration.offset = stored;
			s_gyroCalibration.measured = true;
		}
	}

	const bool wantsGyro = in_joystick.GetBool() && (in_gyro.GetBool() || in_gyroMenuPointer.GetBool());
	if (!SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_GYRO, wantsGyro)) {
		if (wantsGyro) {
			common->Printf("controller: failed to enable SDL gamepad gyro: %s\n", SDL_GetError());
		}
		SDL3_PublishGyroCalibrationState();
		return;
	}
	s_gamepadGyroEnabled = wantsGyro;
	// the accelerometer tells Player Space which way is down, and rest from motion
	if (hasAccel && SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_ACCEL, wantsGyro)) {
		s_gamepadAccelEnabled = wantsGyro;
	}

	if (logCapabilities && wantsGyro) {
		const float dataRate = SDL_GetGamepadSensorDataRate(s_sdlGamepad, SDL_SENSOR_GYRO);
		if (dataRate > 0.0f) {
			common->Printf("controller: SDL gamepad gyro enabled at %.1f Hz\n", dataRate);
		} else {
			common->Printf("controller: SDL gamepad gyro enabled\n");
		}
	}
	SDL3_PublishGyroCalibrationState();
}

/*
===============
SDL3_UpdateGyroSettings

The gyro ratios are filled in once (PAD-04). A profile that already aimed
with gyro starts from what the mouse path made of it, so its feel is kept;
one that never did starts at 1:1. Changing in_gyroSensitivity afterwards
sets both ratios, as it always set the gyro speed.
===============
*/
static bool s_gyroSettingsReady = false;

static float SDL3_LegacyGyroRatio(const char *mouseScale) {
	return openq4::LegacyGyroRatio(in_gyroSensitivity.GetFloat(), cvarSystem->GetCVarFloat("sensitivity"),
		cvarSystem->GetCVarFloat(mouseScale));
}

static void SDL3_UpdateGyroSettings(void) {
	const bool first = !s_gyroSettingsReady;
	s_gyroSettingsReady = true;
	if (!first && in_gyroSensitivity.IsModified()) {
		in_gyroYawRatio.SetFloat(SDL3_LegacyGyroRatio("m_yaw"));
		in_gyroPitchRatio.SetFloat(SDL3_LegacyGyroRatio("m_pitch"));
	}
	const bool usedGyro = in_gyro.GetBool() || fabsf(in_gyroSensitivity.GetFloat() - 1.0f) > 0.0005f;
	if (in_gyroYawRatio.GetFloat() <= 0.0f) {
		in_gyroYawRatio.SetFloat(usedGyro ? SDL3_LegacyGyroRatio("m_yaw") : 1.0f);
	}
	if (in_gyroPitchRatio.GetFloat() <= 0.0f) {
		in_gyroPitchRatio.SetFloat(usedGyro ? SDL3_LegacyGyroRatio("m_pitch") : 1.0f);
	}
	in_gyroSensitivity.ClearModified();
}

/*
===============
SDL3_HandleGamepadSensorEvent

Every gyro sample of the active controller: calibration, the small-motion
filters, the turning space and the ratio, then to play as degrees of view
(Sys_GetGyroLook) or, in a menu, to the pointer. The accelerometer only
informs the calibration and Player Space.
===============
*/
static void SDL3_HandleGamepadSensorEvent(const SDL_GamepadSensorEvent &event, int eventTime) {
	if (!in_joystick.GetBool() || !s_sdlGamepad || event.which != s_sdlGamepadId) {
		return;
	}
	if (event.sensor == SDL_SENSOR_ACCEL) {
		s_gyroAccel.x = event.data[0];
		s_gyroAccel.y = event.data[1];
		s_gyroAccel.z = event.data[2];
		s_gyroHaveAccel = openq4::GyroFinite(s_gyroAccel);
		return;
	}
	if (event.sensor != SDL_SENSOR_GYRO || !(in_gyro.GetBool() || in_gyroMenuPointer.GetBool())) {
		return;
	}
	if (!s_gamepadGyroEnabled) {
		SDL3_UpdateGamepadSensorState(false);
		if (!s_gamepadGyroEnabled) {
			return;
		}
	}

	const Uint64 sensorTimestamp = SDL3_GamepadSensorTimestamp(event);
	if (sensorTimestamp == 0 || s_gamepadGyroLastTimestamp == 0 || sensorTimestamp <= s_gamepadGyroLastTimestamp) {
		s_gamepadGyroLastTimestamp = sensorTimestamp;
		return;
	}

	const Uint64 deltaNs = sensorTimestamp - s_gamepadGyroLastTimestamp;
	s_gamepadGyroLastTimestamp = sensorTimestamp;

	float deltaSeconds = static_cast<float>(static_cast<double>(deltaNs) / 1000000000.0);
	deltaSeconds = SDL3_ClampRange(deltaSeconds, 0.0f, 0.050f);
	if (deltaSeconds <= 0.0f) {
		return;
	}

	openq4::GyroVector raw;
	raw.x = event.data[0];
	raw.y = event.data[1];
	raw.z = event.data[2];
	if (!openq4::GyroFinite(raw)) {
		return;
	}

	// calibration runs on every sample, in play and in menus alike
	static const openq4::GyroCalibrationSettings calibrationSettings;
	const openq4::GyroCalibrationEvent calibrationEvent = openq4::UpdateGyroCalibration(s_gyroCalibration, raw,
		s_gyroHaveAccel ? &s_gyroAccel : NULL, deltaSeconds, calibrationSettings);
	if (calibrationEvent == openq4::GyroCalibrationEvent::ManualDone) {
		common->Printf("controller: gyro calibrated (bias %.4f %.4f %.4f rad/s)\n",
			s_gyroCalibration.offset.x, s_gyroCalibration.offset.y, s_gyroCalibration.offset.z);
	} else if (calibrationEvent == openq4::GyroCalibrationEvent::ManualMoved) {
		common->Printf("controller: gyro calibration: the controller moved; hold it still\n");
	}
	if (calibrationEvent == openq4::GyroCalibrationEvent::ManualDone || calibrationEvent == openq4::GyroCalibrationEvent::RestCorrected) {
		SDL3_StoreGyroCalibration(s_gyroIdentity, s_gyroCalibration.offset);
	}
	if (calibrationEvent != openq4::GyroCalibrationEvent::None) {
		SDL3_PublishGyroCalibrationState();
	}
	if (s_gyroCalibration.manual) {
		// while the player holds it still to calibrate, nothing aims
		return;
	}

	const openq4::GyroVector calibrated = openq4::ApplyGyroCalibration(s_gyroCalibration, raw);
	if (s_gyroHaveAccel) {
		openq4::UpdateGyroGravity(s_gyroGravity, calibrated, s_gyroAccel, deltaSeconds);
	}

	openq4::GyroFilterSettings filterSettings;
	filterSettings.tightening = SDL3_ClampRange(in_gyroDeadZone.GetFloat(), 0.0f, 2.0f);
	filterSettings.smoothing = SDL3_ClampRange(in_gyroSmoothing.GetFloat(), 0.0f, 0.5f);
	const openq4::GyroVector filtered = openq4::FilterGyro(s_gyroFilter, calibrated, deltaSeconds, filterSettings);

	openq4::GyroLookSettings lookSettings;
	lookSettings.yawRatio = in_gyroYawRatio.GetFloat() > 0.0f ? in_gyroYawRatio.GetFloat() : 1.0f;
	lookSettings.pitchRatio = in_gyroPitchRatio.GetFloat() > 0.0f ? in_gyroPitchRatio.GetFloat() : 1.0f;
	lookSettings.invertYaw = in_gyroInvertYaw.GetBool();
	lookSettings.invertPitch = in_gyroInvertPitch.GetBool();
	const openq4::GyroTurn look = openq4::ComputeGyroLook(
		openq4::ComputeGyroTurn(filtered, s_gyroGravity, in_gyroSpace.GetInteger()), deltaSeconds, lookSettings);
	// the test panel's trace (PAD-07): the view rate this sample asks for
	s_gyroTestYaw = look.yaw / deltaSeconds;
	s_gyroTestPitch = look.pitch / deltaSeconds;
	s_gyroTestTime = eventTime;

	// a deliberate turn (20 degrees a second) is controller use; sensor noise is not
	const bool deliberate = openq4::GyroLength(filtered) > 0.35f;

	// Play takes gyro aim whenever no menu or console has the pointer. It does
	// not wait for the mouse to be captured: a player with the mouse turned off
	// still aims with the gyro. What arrives while the game is not taking
	// input is dropped by the usercmd generator.
	if (SDL3_ShouldRouteMenuMouse()) {
		// In a menu the gyro can move the pointer: a 40 degree sweep crosses the window.
		Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
		s_gyroLookYaw = 0.0f;
		s_gyroLookPitch = 0.0f;
		Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
		if (!in_gyroMenuPointer.GetBool()) {
			s_gamepadGyroRemainderX = 0.0f;
			s_gamepadGyroRemainderY = 0.0f;
			return;
		}
		int windowWidth = SCREEN_WIDTH;
		int windowHeight = SCREEN_HEIGHT;
		if (s_sdlWindow) {
			(void)SDL_GetWindowSize(s_sdlWindow, &windowWidth, &windowHeight);
		}
		const float pixelsPerDegree = static_cast<float>(Max(windowWidth, 1)) / 40.0f;
		const int dx = SDL3_ConsumeMouseDelta(-look.yaw * pixelsPerDegree, s_gamepadGyroRemainderX);
		const int dy = SDL3_ConsumeMouseDelta(look.pitch * pixelsPerDegree, s_gamepadGyroRemainderY);
		SDL3_QueueMouseDelta(dx, dy, eventTime);
		if (deliberate && (dx != 0 || dy != 0)) {
			SDL3_QueueControllerActivity(eventTime, 127);
		}
		return;
	}
	if (!in_gyro.GetBool()) {
		return;
	}

	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	// what the usercmd has not taken stays bounded: a stalled frame must not spin the view
	s_gyroLookYaw = idMath::ClampFloat(-360.0f, 360.0f, s_gyroLookYaw + look.yaw);
	s_gyroLookPitch = idMath::ClampFloat(-180.0f, 180.0f, s_gyroLookPitch + look.pitch);
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
	if (deliberate) {
		SDL3_QueueControllerActivity(eventTime, 127);
	}
}

/*
===============
SDL3_CalibrateGyro_f

calibrateGyro: the hold-still calibration. The controller rests on a table
or in still hands for two seconds; moving it starts the two seconds again.
===============
*/
static void SDL3_CalibrateGyro_f(const idCmdArgs &args) {
	(void)args;
	if (!s_sdlGamepad || !SDL_GamepadHasSensor(s_sdlGamepad, SDL_SENSOR_GYRO)) {
		common->Printf("calibrateGyro: the active controller has no gyro\n");
		return;
	}
	if (!s_gamepadGyroEnabled) {
		common->Printf("calibrateGyro: turn Gyro on first (in_gyro 1)\n");
		return;
	}
	openq4::BeginGyroCalibration(s_gyroCalibration);
	SDL3_PublishGyroCalibrationState();
	common->Printf("controller: gyro calibration started; hold the controller still\n");
}

static bool SDL3_GamepadTouchpadEventMatchesTrackedFinger(const SDL_GamepadTouchpadEvent &event) {
	return s_gamepadTouchpadFingerActive &&
		event.touchpad == s_gamepadTouchpadIndex &&
		event.finger == s_gamepadTouchpadFinger;
}

static void SDL3_OpenAllControllers(void);
static bool SDL3_IsSteamDeckPlatformProfile(void);

static void SDL3_HandleGamepadTouchpadEvent(const SDL_GamepadTouchpadEvent &event, int eventTime) {
	if (!in_joystick.GetBool() || !s_sdlGamepad || event.which != s_sdlGamepadId) {
		return;
	}

	const int mode = in_touchpadMode.GetInteger();
	if (mode <= 0 || mode >= 3) {
		if (event.type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP && SDL3_GamepadTouchpadEventMatchesTrackedFinger(event)) {
			s_gamepadTouchpadFingerActive = false;
		}
		return;
	}

	if (event.type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN) {
		if (s_gamepadTouchpadFingerActive) {
			return;
		}
		s_gamepadTouchpadFingerActive = true;
		s_gamepadTouchpadIndex = event.touchpad;
		s_gamepadTouchpadFinger = event.finger;
		s_gamepadTouchpadLastX = event.x;
		s_gamepadTouchpadLastY = event.y;
		s_gamepadTouchpadRemainderX = 0.0f;
		s_gamepadTouchpadRemainderY = 0.0f;
		return;
	}

	if (!SDL3_GamepadTouchpadEventMatchesTrackedFinger(event)) {
		return;
	}

	if (event.type == SDL_EVENT_GAMEPAD_TOUCHPAD_UP) {
		s_gamepadTouchpadFingerActive = false;
		return;
	}
	if (event.type != SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION) {
		return;
	}

	bool shouldRoute = false;
	if (mode == 1) {
		shouldRoute = SDL3_ShouldRouteMenuMouse();
	} else if (mode == 2) {
		shouldRoute = SDL3_IsMouseCaptured() && !SDL3_ShouldRouteMenuMouse();
	}
	if (!shouldRoute) {
		s_gamepadTouchpadLastX = event.x;
		s_gamepadTouchpadLastY = event.y;
		s_gamepadTouchpadRemainderX = 0.0f;
		s_gamepadTouchpadRemainderY = 0.0f;
		return;
	}

	int windowWidth = SCREEN_WIDTH;
	int windowHeight = SCREEN_HEIGHT;
	if (s_sdlWindow) {
		(void)SDL_GetWindowSize(s_sdlWindow, &windowWidth, &windowHeight);
		if (windowWidth <= 0) {
			windowWidth = SCREEN_WIDTH;
		}
		if (windowHeight <= 0) {
			windowHeight = SCREEN_HEIGHT;
		}
	}

	const float sensitivity = SDL3_ClampRange(in_touchpadSensitivity.GetFloat(), 0.0f, 8.0f);
	const float deltaX = (event.x - s_gamepadTouchpadLastX) * static_cast<float>(windowWidth) * sensitivity;
	const float deltaY = (event.y - s_gamepadTouchpadLastY) * static_cast<float>(windowHeight) * sensitivity;
	s_gamepadTouchpadLastX = event.x;
	s_gamepadTouchpadLastY = event.y;

	const int dx = SDL3_ConsumeMouseDelta(deltaX, s_gamepadTouchpadRemainderX);
	const int dy = SDL3_ConsumeMouseDelta(deltaY, s_gamepadTouchpadRemainderY);
	SDL3_QueueMouseDelta(dx, dy, eventTime);
	if (dx != 0 || dy != 0) {
		SDL3_QueueControllerActivity(eventTime, 127);
	}
}

#if defined(__ANDROID__) && !defined(OPENQ4_SIGMATOUCH)
static void SDL3_UpdateAndroidTouchControls() {
	if (s_sdlWindow == NULL) return;
	int width = 0, height = 0;
	(void)SDL_GetWindowSize(s_sdlWindow, &width, &height);
	AndroidTouchControls_Frame(width, height, SDL_GetWindowDisplayScale(s_sdlWindow),
		win32.activeApp && !s_sdlFocusInputReleased);
}

static bool SDL3_IsNonTouchPlayEvent(const SDL_Event &event) {
	switch (event.type) {
		case SDL_EVENT_KEY_DOWN:
			return !event.key.repeat && event.key.scancode != SDL_SCANCODE_AC_BACK &&
				event.key.scancode != SDL_SCANCODE_VOLUMEUP && event.key.scancode != SDL_SCANCODE_VOLUMEDOWN &&
				event.key.scancode != SDL_SCANCODE_POWER;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
			return event.button.which != SDL_TOUCH_MOUSEID;
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
			return in_joystick.GetBool();
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			return in_joystick.GetBool() && abs(static_cast<int>(event.gaxis.value)) > 16000;
		case SDL_EVENT_JOYSTICK_AXIS_MOTION:
			return in_joystick.GetBool() && abs(static_cast<int>(event.jaxis.value)) > 16000;
		default:
			return false;
	}
}
#endif

// The interface variant's signals (docs/dev/ui/interface-variants.md): the
// devices SDL reports, and what the player last used. Android reports no
// keyboards or mice to SDL, so there a keyboard counts once a key outside the
// system's own (Back, volume, media) arrives while no text field takes the
// on-screen keyboard, and a mouse once it moves.
static struct {
	bool devicesCurrent = false, keyboardAttached = false, mouseAttached = false, gamepadAttached = false, touchscreen = false;
	bool keyboardUsed = false, mouseUsed = false, gamepadUsed = false;
	openq4::ui::InterfacePointer pointer = openq4::ui::InterfacePointer::None;
	float mouseTravel = 0; // pixels the mouse moved since a finger last led
} s_interface;

static void SDL3_RefreshInterfaceDevices(void) {
	s_interface.devicesCurrent = true;
	s_interface.keyboardAttached = SDL_HasKeyboard();
	s_interface.mouseAttached = SDL_HasMouse();
	s_interface.gamepadAttached = (SDL_WasInit(SDL_INIT_GAMEPAD) != 0 && SDL_HasGamepad()) ||
		(SDL_WasInit(SDL_INIT_JOYSTICK) != 0 && SDL_HasJoystick());
	s_interface.touchscreen = false;
	int count = 0;
	if (SDL_TouchID *devices = SDL_GetTouchDevices(&count)) {
		for (int i = 0; i < count; ++i) {
			if (SDL_GetTouchDeviceType(devices[i]) == SDL_TOUCH_DEVICE_DIRECT) s_interface.touchscreen = true;
		}
		SDL_free(devices);
	}
}

static void SDL3_NoteInterfaceTouch(void) {
	s_interface.pointer = openq4::ui::InterfacePointer::Touch;
	s_interface.touchscreen = true;
	s_interface.mouseTravel = 0;
}

// A mouse leads once it has moved a few pixels past a finger's lead, or at
// a press: a warped cursor or a bumped desk does not take the touch layout
// away. Touch and pen emulation never count.
static void SDL3_NoteInterfaceMouse(SDL_MouseID which, float travel) {
	if (which == SDL_TOUCH_MOUSEID || which == SDL_PEN_MOUSEID || !std::isfinite(travel) || travel <= 0.0f) return;
	s_interface.mouseUsed = true;
	if (s_interface.pointer == openq4::ui::InterfacePointer::Mouse) return;
	s_interface.mouseTravel += travel;
	if (s_interface.mouseTravel >= 6.0f) s_interface.pointer = openq4::ui::InterfacePointer::Mouse;
}

static void SDL3_NoteInterfaceKey(SDL_Keycode key) {
	switch (key) {
		case SDLK_UNKNOWN: case SDLK_AC_BACK: case SDLK_AC_HOME: case SDLK_AC_SEARCH: case SDLK_AC_FORWARD:
		case SDLK_VOLUMEUP: case SDLK_VOLUMEDOWN: case SDLK_MUTE: case SDLK_POWER: case SDLK_SLEEP: case SDLK_MENU:
		case SDLK_MEDIA_PLAY: case SDLK_MEDIA_PAUSE: case SDLK_MEDIA_PLAY_PAUSE: case SDLK_MEDIA_STOP:
		case SDLK_MEDIA_NEXT_TRACK: case SDLK_MEDIA_PREVIOUS_TRACK: case SDLK_MEDIA_FAST_FORWARD: case SDLK_MEDIA_REWIND:
			return;
		default:
			break;
	}
	if (s_sdlWindow != NULL && SDL_TextInputActive(s_sdlWindow)) return;
	s_interface.keyboardUsed = true;
}

void Sys_SDL_InterfaceSignals(openq4::ui::InterfaceSignals &signals) {
	if (!s_interface.devicesCurrent && SDL_WasInit(SDL_INIT_VIDEO)) SDL3_RefreshInterfaceDevices();
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
	signals.mobileBuild = true;
#endif
	// openQ4: the device class does not change while the game runs, and each
	// query is a JNI call on Android; the UI asks several times a frame. Keep
	// the answer once video is up (before that, SDL may not know yet).
	static bool deviceClassKnown = false, sdlTablet = false, sdlTV = false;
	if (!deviceClassKnown) {
		sdlTablet = SDL_IsTablet();
		sdlTV = SDL_IsTV();
		deviceClassKnown = SDL_WasInit(SDL_INIT_VIDEO) != 0;
	}
	signals.sdlTablet = sdlTablet;
	signals.sdlTV = sdlTV;
	signals.touchscreen = s_interface.touchscreen || signals.mobileBuild;
	signals.keyboard = s_interface.keyboardAttached || s_interface.keyboardUsed;
	signals.mouse = s_interface.mouseAttached || s_interface.mouseUsed;
	signals.gamepad = s_interface.gamepadAttached || s_interface.gamepadUsed || s_controllerCount > 0;
	signals.pointer = s_interface.pointer;
	signals.pointerHeld = s_touchscreenFingerActive || SDL_GetMouseState(NULL, NULL) != 0;
	const float scale = engineWindowState.displayScale > 0.0f ? engineWindowState.displayScale : 1.0f;
	const int shorter = (std::min)(engineWindowState.vidWidth, engineWindowState.vidHeight);
	signals.smallestWidthDp = shorter > 0 ? static_cast<float>(shorter) / scale : 0.0f;
}

// A device arriving or leaving: an added mouse takes the desktop
// presentation at once (a player connects one to use it), and the last
// mouse leaving gives the presentation back to the device.
static void SDL3_HandleInterfaceDeviceEvent(const SDL_Event &event) {
	SDL3_RefreshInterfaceDevices();
	if (event.type == SDL_EVENT_MOUSE_ADDED && event.mdevice.which != SDL_TOUCH_MOUSEID && event.mdevice.which != SDL_PEN_MOUSEID) {
		s_interface.pointer = openq4::ui::InterfacePointer::Mouse;
	} else if (event.type == SDL_EVENT_MOUSE_REMOVED && !s_interface.mouseAttached &&
			s_interface.pointer == openq4::ui::InterfacePointer::Mouse) {
		s_interface.pointer = openq4::ui::InterfacePointer::None;
		s_interface.mouseUsed = false;
	} else if (event.type == SDL_EVENT_KEYBOARD_REMOVED && !s_interface.keyboardAttached) {
		s_interface.keyboardUsed = false;
	} else if ((event.type == SDL_EVENT_GAMEPAD_REMOVED || event.type == SDL_EVENT_JOYSTICK_REMOVED) && !s_interface.gamepadAttached) {
		s_interface.gamepadUsed = false;
	}
}

static void SDL3_HandleFingerEvent(const SDL_TouchFingerEvent &event, int eventTime) {
	if (!in_touchscreen.GetBool() || !s_sdlWindow) {
		return;
	}
	if (event.type == SDL_EVENT_FINGER_DOWN) {
		SDL3_NoteInterfaceTouch();
	}

	const SDL_WindowID windowId = SDL_GetWindowID(s_sdlWindow);
	if (event.windowID != 0 && windowId != 0 && event.windowID != windowId) {
		return;
	}

	const bool down = event.type == SDL_EVENT_FINGER_DOWN;
	const bool up = event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED;
	const bool motion = event.type == SDL_EVENT_FINGER_MOTION;
#if defined(__ANDROID__) && !defined(OPENQ4_SIGMATOUCH)
	const androidTouchPhase_t phase = down ? ANDROID_TOUCH_DOWN :
		event.type == SDL_EVENT_FINGER_CANCELED ? ANDROID_TOUCH_CANCEL : up ? ANDROID_TOUCH_UP : ANDROID_TOUCH_MOVE;
	if (AndroidTouchControls_HandleFinger(phase, static_cast<long long>(event.touchID),
			static_cast<long long>(event.fingerID), event.x, event.y)) return;
#endif

	if (down) {
		if (s_touchscreenFingerActive) {
			return;
		}
		s_touchscreenFingerActive = true;
		s_touchscreenFingerId = event.fingerID;
		s_touchscreenDeviceId = event.touchID;
	} else if (!s_touchscreenFingerActive || event.fingerID != s_touchscreenFingerId || event.touchID != s_touchscreenDeviceId) {
		return;
	}
	idKeyInput::NotePointerSource(true);

	int windowWidth = SCREEN_WIDTH;
	int windowHeight = SCREEN_HEIGHT;
	(void)SDL_GetWindowSize(s_sdlWindow, &windowWidth, &windowHeight);
	if (windowWidth <= 0) {
		windowWidth = SCREEN_WIDTH;
	}
	if (windowHeight <= 0) {
		windowHeight = SCREEN_HEIGHT;
	}

	const float windowMouseX = SDL3_ClampRange(event.x, 0.0f, 1.0f) * static_cast<float>(windowWidth);
	const float windowMouseY = SDL3_ClampRange(event.y, 0.0f, 1.0f) * static_cast<float>(windowHeight);
	int dx = 0;
	int dy = 0;
	const bool routed = SDL3_ShouldRouteMenuMouse() && SDL3_SetRoutedCursorFromWindowPosition(windowMouseX, windowMouseY, dx, dy);

	// The routed GUI took the finger's position above. A zero-delta pointer
	// event lets a retained menu follow the finger as it moves (a list drag, a
	// tab-strip swipe), not only where it pressed and lifted.
	if (motion && routed && !RetainedUI_IsOpen() && !(console && console->Active())) {
		Sys_QueEvent(eventTime, SE_MOUSE, 0, 0, 0, NULL);
	}
	if (down || up) {
		const bool acceptsLoadingInput = openQ4_AcceptingLoadingContinueInput();
		const bool wasPressed = (s_sdlRoutedMouseButtonDownMask & 1u) != 0u;
		if (routed || acceptsLoadingInput || (up && wasPressed)) {
			SDL3_QueueMouseButtonEvent(K_MOUSE1, down, eventTime, routed);
		}
	}
	// A lifted finger leaves no pointer behind in the retained menus, so the
	// control it touched does not stay lit as a hovered one (section 13.6).
	if (up && routed && RetainedUI_IsOpen() && !(console && console->Active())) {
		retainedUIInput_t leave; leave.kind = retainedUIInput_t::POINTER_LEAVE;
		RetainedUI_QueueInput(leave,eventTime);
	}

	if (up) {
		s_touchscreenFingerActive = false;
		s_touchscreenFingerId = 0;
		s_touchscreenDeviceId = 0;
	}
}

static bool s_sdlKeyboardGrabbed = false;
// Enabling the grab can fail for the window's whole life (native Wayland
// without the keyboard shortcuts inhibitor). Try once per capture instead of
// every frame; the latch clears when the grab is no longer wanted.
static bool s_sdlKeyboardGrabFailed = false;

static void SDL3_UpdateKeyboardGrab(void) {
#ifndef ID_DEDICATED
	if (!s_sdlWindow) {
		s_sdlKeyboardGrabbed = false;
		s_sdlKeyboardGrabFailed = false;
		return;
	}
	const bool shouldGrabKeyboard = in_grabKeyboard.GetBool() &&
		win32.activeApp &&
		!s_sdlFocusInputReleased &&
		SDL3_IsMouseCaptured();
	if (!shouldGrabKeyboard) {
		s_sdlKeyboardGrabFailed = false;
	} else if (s_sdlKeyboardGrabFailed) {
		return;
	}
	if (shouldGrabKeyboard == s_sdlKeyboardGrabbed) {
		return;
	}
	if (SDL_SetWindowKeyboardGrab(s_sdlWindow, shouldGrabKeyboard)) {
		s_sdlKeyboardGrabbed = shouldGrabKeyboard;
	} else {
		static bool s_sdlKeyboardGrabFailureReported = false;
		if (!s_sdlKeyboardGrabFailureReported) {
			s_sdlKeyboardGrabFailureReported = true;
			common->Printf("SDL3: failed to %s keyboard grab: %s\n",
				shouldGrabKeyboard ? "enable" : "disable", SDL_GetError());
		}
		s_sdlKeyboardGrabbed = SDL_GetWindowKeyboardGrab(s_sdlWindow);
		s_sdlKeyboardGrabFailed = shouldGrabKeyboard;
	}
#endif
}

static void SDL3_ReleaseFocusInputState(int eventTime) {
	if (s_sdlFocusInputReleased) {
		return;
	}
	s_sdlFocusInputReleased = true;
	SDL3_QueueRetainedFocus(false,eventTime);
	memset(s_retainedKeyOwners,0,sizeof(s_retainedKeyOwners));

	// Desktop focus changes do not necessarily produce the app-level
	// background events used on handheld/mobile platforms. Release every
	// latched input path here too so Alt+Tab cannot leave fullscreen relative
	// mouse mode, controller buttons, triggers, hats, or axes stuck active.
#if defined(OPENQ4_SIGMATOUCH)
	Quake4_ClearTouchInput();
	Quake4_ResetTouchState();
#elif defined(__ANDROID__)
	AndroidTouchControls_Release();
#endif
	SDL3_ClearInputQueues();
	idKeyInput::ClearStates();
	Sys_GrabMouseCursor(false);
	SDL3_UpdateKeyboardGrab();
	SDL3_StopControllerRumble();
	SDL3_ReleaseGamepadState(eventTime);
	SDL3_ReleaseJoystickState(eventTime);
	SDL3_ClearJoystickState();
}

static bool SDL3_IsUserInputEvent(Uint32 eventType) {
	switch (eventType) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
		case SDL_EVENT_TEXT_EDITING:
		case SDL_EVENT_TEXT_EDITING_CANDIDATES:
		case SDL_EVENT_TEXT_INPUT:
		case SDL_EVENT_MOUSE_MOTION:
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
		case SDL_EVENT_MOUSE_WHEEL:
		case SDL_EVENT_GAMEPAD_REMAPPED:
		case SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED:
		case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
		case SDL_EVENT_GAMEPAD_BUTTON_UP:
		case SDL_EVENT_GAMEPAD_AXIS_MOTION:
		case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
		case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
		case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
		case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
		case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
		case SDL_EVENT_JOYSTICK_BUTTON_UP:
		case SDL_EVENT_JOYSTICK_HAT_MOTION:
		case SDL_EVENT_JOYSTICK_AXIS_MOTION:
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_MOTION:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
			return true;
		default:
			return false;
	}
}

static void SDL3_SetLifecyclePendingFlag(int flag) {
	for (;;) {
		const int currentFlags = SDL_GetAtomicInt(&s_sdlLifecyclePending);
		const int newFlags = currentFlags | flag;
		if (newFlags == currentFlags || SDL_CompareAndSwapAtomicInt(&s_sdlLifecyclePending, currentFlags, newFlags)) {
			return;
		}
	}
}

static void SDL3_ClearLifecyclePendingFlag(int flag) {
	for (;;) {
		const int currentFlags = SDL_GetAtomicInt(&s_sdlLifecyclePending);
		const int newFlags = currentFlags & ~flag;
		if (newFlags == currentFlags || SDL_CompareAndSwapAtomicInt(&s_sdlLifecyclePending, currentFlags, newFlags)) {
			return;
		}
	}
}

// Clears the flag and reports whether it was set, so one notice is answered once.
static bool SDL3_TakeLifecyclePendingFlag(int flag) {
	for (;;) {
		const int currentFlags = SDL_GetAtomicInt(&s_sdlLifecyclePending);
		if ((currentFlags & flag) == 0) {
			return false;
		}
		if (SDL_CompareAndSwapAtomicInt(&s_sdlLifecyclePending, currentFlags, currentFlags & ~flag)) {
			return true;
		}
	}
}

static void SDL3_HandleAppBackgroundTransition(int eventTime, const char *reason);

static void SDL3_ReportTrimMemoryLevel(int level) {
	for (;;) {
		const int pending = SDL_GetAtomicInt(&s_sdlTrimMemoryLevel);
		const int folded = SoundTrimFoldLevel(pending, level);
		if (folded == pending || SDL_CompareAndSwapAtomicInt(&s_sdlTrimMemoryLevel, pending, folded)) {
			return;
		}
	}
}

#if defined(__ANDROID__)
// OpenQ4Activity.onTrimMemory records the level here, on Android's UI thread,
// before SDL queues the notice it turns that level into.
extern "C" JNIEXPORT void JNICALL Java_com_darkmatter_openq4_OpenQ4Activity_nativeTrimMemoryLevel(JNIEnv *, jclass, jint level) {
	SDL3_ReportTrimMemoryLevel(static_cast<int>(level));
}
#endif

// Answers one low-memory notice on the main thread, at the level reported with it.
static void SDL3_AnswerLowMemoryNotice(const char *source) {
	const int level = SDL_SetAtomicInt(&s_sdlTrimMemoryLevel, SOUND_TRIM_LEVEL_UNKNOWN);
	common->Printf("SDL3: low-memory event received from %s (trim level %d).\n", source, level);
	S_TrimMemory("os low-memory", level);
}

static bool SDLCALL SDL3_LifecycleEventWatch(void *userdata, SDL_Event *event) {
	(void)userdata;

	if (event == NULL) {
		return true;
	}

	switch (event->type) {
		case SDL_EVENT_TERMINATING:
		case SDL_EVENT_WILL_ENTER_BACKGROUND:
		case SDL_EVENT_DID_ENTER_BACKGROUND:
			SDL3_SetLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_BACKGROUND);
#if defined(__ANDROID__)
			// SDL's Android pump sends these on the engine thread, then blocks
			// before returning the queued event. Release input and stop OpenAL
			// now. Other-thread events retain the deferred main-thread path.
			if (Posix_IsMainThread()) {
				SDL3_HandleAppBackgroundTransition(Sys_Milliseconds(), "android pause");
			}
#endif
			break;

		case SDL_EVENT_WILL_ENTER_FOREGROUND:
		case SDL_EVENT_DID_ENTER_FOREGROUND:
			SDL3_SetLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_FOREGROUND);
			break;

		case SDL_EVENT_LOW_MEMORY:
#if defined(__ANDROID__)
			// SDL's Android pump sends onTrimMemory's notice on the engine thread and,
			// while the app is in the background, stays blocked there until it
			// returns. A pending flag waited for that return, long after the system
			// had chosen which process to kill; answer it now instead.
			if (Posix_IsMainThread()) {
				SDL3_AnswerLowMemoryNotice("android lifecycle");
				break;
			}
#endif
			SDL3_SetLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_LOW_MEMORY);
			break;

		default:
			break;
	}

	return true;
}

static void SDL3_RegisterLifecycleEventWatch(void) {
	if (s_sdlLifecycleEventWatchRegistered) {
		return;
	}

	SDL_SetAtomicInt(&s_sdlLifecyclePending, 0);
	if (SDL_AddEventWatch(SDL3_LifecycleEventWatch, NULL)) {
		s_sdlLifecycleEventWatchRegistered = true;
	} else {
		common->Printf("SDL3: could not install lifecycle event watch: %s\n", SDL_GetError());
	}
}

static void SDL3_UnregisterLifecycleEventWatch(void) {
	if (s_sdlLifecycleEventWatchRegistered) {
		SDL_RemoveEventWatch(SDL3_LifecycleEventWatch, NULL);
		s_sdlLifecycleEventWatchRegistered = false;
	}
	SDL_SetAtomicInt(&s_sdlLifecyclePending, 0);
}

static void SDL3_HandleAppBackgroundTransition(int eventTime, const char *reason) {
#if defined(__ANDROID__)
	SDL_SetAtomicInt(&s_sdlAppBackgrounded, 1);
	S_SetDevicePaused(true);
#endif
	if (s_sdlAppInBackground) {
		return;
	}

	openq4::NativeInputBeforeWindowChange();
	s_sdlAppInBackground = true;
#if defined(__ANDROID__)
	s_sdlAppSuspendedSinceQuery = true;
	s_sdlAppSuspendedAt = Sys_Milliseconds();
#endif
	openq4::NativeInputBeforeWindowChange();
	win32.activeApp = false;
	win32.movingWindow = false;
	s_menuMouseInsideWindow = false;
	SDL3_InvalidateMenuMouseRouting();

	common->Printf("SDL3: application entering background (%s); releasing input and writing config.\n", reason);
	SDL3_ReleaseFocusInputState(eventTime);
	if (s_sdlGamepad && s_gamepadGyroEnabled) {
		(void)SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_GYRO, false);
		s_gamepadGyroEnabled = false;
	}
	if (s_sdlGamepad && s_gamepadAccelEnabled) {
		(void)SDL_SetGamepadSensorEnabled(s_sdlGamepad, SDL_SENSOR_ACCEL, false);
		s_gamepadAccelEnabled = false;
	}
	SDL3_UpdateCursorVisibility();
	if (session != NULL) {
		session->SetPlayingSoundWorld();
	}

	if (cvarSystem != NULL && cvarSystem->IsInitialized()) {
		cvarSystem->SetModifiedFlags(CVAR_ARCHIVE);
	}
	if (common != NULL && common->IsInitialized() && fileSystem != NULL && fileSystem->IsInitialized()) {
		common->WriteConfigToFile(CONFIG_FILE);
#if defined(__ANDROID__)
		// SDL blocks this thread once the event pump returns, and Android may
		// then end the process without another call: save now (section 13.6).
		Session_SuspendSave();
#endif
	}
}

static void SDL3_HandleAppForegroundTransition(int eventTime, const char *reason) {
	if (!s_sdlAppInBackground) {
		return;
	}

	openq4::NativeInputBeforeWindowChange();
	s_sdlAppInBackground = false;
#if defined(__ANDROID__)
	SDL_SetAtomicInt(&s_sdlAppBackgrounded, 0);
	s_sdlAppSuspendedMs = Sys_Milliseconds() - s_sdlAppSuspendedAt;
	Session_AppForeground(s_sdlAppSuspendedMs);
#endif
	openq4::NativeInputBeforeWindowChange();
	win32.activeApp = Sys_SDL_IsGameWindowFocused();
	SDL3_QueueRetainedFocus(win32.activeApp,eventTime);
	win32.movingWindow = false;
	s_menuMouseInsideWindow = s_sdlWindow != NULL &&
		(SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_MOUSE_FOCUS) != 0;
	SDL3_InvalidateMenuMouseRouting();
	SDL3_ClearInputQueues();
	idKeyInput::ClearStates();

	common->Printf("SDL3: application returned to foreground (%s); reacquiring input.\n", reason);
	SDL3_OpenAllControllers();
	if (s_sdlGamepad) {
		SDL3_UpdateGamepadSensorState(false);
		SDL3_UpdateGamepadAxes(eventTime);
	} else if (s_sdlJoystick) {
		SDL3_UpdateJoystickAxes();
	}
	if (win32.activeApp) {
		s_sdlFocusInputReleased = false;
		Sys_GrabMouseCursor(true);
	}
	SDL3_UpdateCursorVisibility();
	if (session != NULL) {
		session->SetPlayingSoundWorld();
	}
}

static void SDL3_ProcessPendingLifecycleEvents(int eventTime) {
	const int pendingFlags = SDL_SetAtomicInt(&s_sdlLifecyclePending, 0);
	if (pendingFlags == 0) {
		return;
	}

	if ((pendingFlags & SDL3_LIFECYCLE_PENDING_LOW_MEMORY) != 0) {
		SDL3_AnswerLowMemoryNotice("lifecycle event watch");
	}
	if ((pendingFlags & SDL3_LIFECYCLE_PENDING_BACKGROUND) != 0) {
		SDL3_HandleAppBackgroundTransition(eventTime, "event watch");
	}
	if ((pendingFlags & SDL3_LIFECYCLE_PENDING_FOREGROUND) != 0) {
		SDL3_HandleAppForegroundTransition(eventTime, "event watch");
	}
}

// The prompt glyph family of a gamepad: the label printed on its south button
// tells Xbox (A), PlayStation (cross) and Nintendo (B) layouts apart; the
// steamdeck profile's built-in controls print A as Xbox pads do.
static const char *SDL3_GamepadFamily(SDL_Gamepad *pad) {
	switch (SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_SOUTH)) {
		case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
			return "playstation";
		case SDL_GAMEPAD_BUTTON_LABEL_B:
			return "nintendo";
		case SDL_GAMEPAD_BUTTON_LABEL_A:
			return idStr::Icmp(cvarSystem->GetCVarString("com_platformProfile"), "steamdeck") == 0 ? "steamdeck" : "xbox";
		default:
			return "generic";
	}
}

static sdlController_t *SDL3_FindController(SDL_JoystickID id) {
	for (int i = 0; id != 0 && i < s_controllerCount; ++i) {
		if (s_controllers[i].id == id) {
			return &s_controllers[i];
		}
	}
	return NULL;
}

static const char *SDL3_ControllerName(const sdlController_t &controller) {
	const char *name = controller.pad ? SDL_GetGamepadName(controller.pad) : SDL_GetJoystickName(controller.joystick);
	return (name != NULL && name[0] != '\0') ? name : "controller";
}

// What stays the same when a device reconnects: its GUID, and its serial
// number where it reports one, which tells two pads of one model apart.
static void SDL3_ControllerIdentity(const sdlController_t &controller, char *identity, int identitySize) {
	char guid[64];
	guid[0] = '\0';
	SDL_GUIDToString(SDL_GetJoystickGUIDForID(controller.id), guid, sizeof(guid));
	const char *serial = controller.pad ? SDL_GetGamepadSerial(controller.pad) : SDL_GetJoystickSerial(controller.joystick);
	if (serial != NULL && serial[0] != '\0') {
		idStr::snPrintf(identity, identitySize, "%s/%s", guid, serial);
	} else {
		idStr::snPrintf(identity, identitySize, "%s", guid);
	}
}

static const char *SDL3_ControllerPowerName(SDL_PowerState state) {
	switch (state) {
		case SDL_POWERSTATE_ON_BATTERY: return "battery";
		case SDL_POWERSTATE_CHARGING: return "charging";
		case SDL_POWERSTATE_CHARGED: return "charged";
		case SDL_POWERSTATE_NO_BATTERY: return "wired";
		default: return "unknown";
	}
}

// The active controller's identity and power, for the notices and the menus.
static void SDL3_PublishControllerState(void) {
	if (cvarSystem == NULL || !cvarSystem->IsInitialized()) {
		// the last controllers close after the cvars have gone
		return;
	}
	const sdlController_t *controller = SDL3_FindController(s_controllerRoster.Active());
	in_gamepadCount.SetInteger(s_controllerCount);
	if (controller == NULL || (!s_sdlGamepad && !s_sdlJoystick)) {
		in_gamepadInstance.SetInteger(0);
		in_gamepadName.SetString("");
		in_gamepadPower.SetString("unknown");
		in_gamepadBattery.SetInteger(-1);
		return;
	}
	int percent = -1;
	const SDL_PowerState power = SDL3_GetControllerPowerInfo(percent);
	in_gamepadInstance.SetInteger(static_cast<int>(controller->id));
	in_gamepadName.SetString(SDL3_ControllerName(*controller));
	in_gamepadPower.SetString(SDL3_ControllerPowerName(power));
	in_gamepadBattery.SetInteger(percent);
}

/*
===============
SDL3_ActivateController

An open controller takes charge: the prompts' family, Confirm and Back, the
axes, rumble, gyro, touchpad and battery are its from here.
===============
*/
static void SDL3_ActivateController(SDL_JoystickID id, int eventTime) {
	sdlController_t *controller = SDL3_FindController(id);
	if (controller == NULL) {
		in_gamepadFamily.SetString("none");
		return;
	}

	SDL3_ClearControllerTrackingState();
	if (controller->pad) {
		s_sdlGamepad = controller->pad;
		s_sdlGamepadId = id;
		in_gamepadFamily.SetString(SDL3_GamepadFamily(controller->pad));
		SDL3_UpdateGamepadAxes(eventTime);
		SDL3_UpdateGamepadSensorState(true);
		// the controller in use is player 1 (PAD-08); MP-25's seats number the rest
		if (in_joystickPlayerLight.GetBool()) {
			(void)SDL_SetGamepadPlayerIndex(controller->pad, 0);
		}
		s_feedbackSentFeel = -1;
		s_feedbackSentColor = -1;
	} else {
		s_sdlJoystick = controller->joystick;
		s_sdlJoystickId = id;
		// A joystick SDL cannot map as a gamepad reports no labels.
		in_gamepadFamily.SetString("generic");
		SDL3_UpdateJoystickAxes();
	}
	common->Printf("controller: '%s' is the active controller\n", SDL3_ControllerName(*controller));
}

static void SDL3_ApplyControllerChange(openq4::ControllerChange change, int eventTime) {
	if (change == openq4::ControllerChange::None) {
		return;
	}
	// the outgoing device's held buttons and axes release before the new one speaks
	SDL3_DeactivateController(eventTime);
	if (change == openq4::ControllerChange::Lost) {
		in_gamepadFamily.SetString("none");
		common->Printf("controller: the active controller disconnected and no other is connected\n");
	} else {
		SDL3_ActivateController(s_controllerRoster.Active(), eventTime);
	}
	SDL3_PublishControllerState();
}

/*
===============
SDL3_OpenController

Opens a device that connected and adds it to the roster. A gamepad is opened
as one; anything SDL cannot map opens as a plain joystick. Whether it takes
charge is the roster's decision: the first device does, a gamepad does over a
plain joystick, and the saved device (in_joystickDevice) always does.
===============
*/
static bool SDL3_OpenController(SDL_JoystickID id, int eventTime) {
	if (!in_joystick.GetBool() || id == 0 || SDL3_FindController(id) != NULL) {
		return false;
	}
	if (s_controllerCount >= openq4::CONTROLLER_ROSTER_MAX) {
		common->Printf("controller: more than %d controllers connected; ignoring the newest\n", openq4::CONTROLLER_ROSTER_MAX);
		return false;
	}

	sdlController_t controller = { id, NULL, NULL };
	if (SDL_IsGamepad(id)) {
		controller.pad = SDL_OpenGamepad(id);
	} else {
		controller.joystick = SDL_OpenJoystick(id);
	}
	if (!controller.pad && !controller.joystick) {
		common->Printf("controller: could not open device %u: %s\n", static_cast<unsigned int>(id), SDL_GetError());
		return false;
	}

	char identity[openq4::CONTROLLER_IDENTITY_CHARS];
	SDL3_ControllerIdentity(controller, identity, sizeof(identity));
	openq4::ControllerChange change = openq4::ControllerChange::None;
	if (!s_controllerRoster.Add(static_cast<std::uint32_t>(id), controller.pad != NULL, identity, change)) {
		if (controller.pad) {
			SDL_CloseGamepad(controller.pad);
		} else {
			SDL_CloseJoystick(controller.joystick);
		}
		return false;
	}
	s_controllers[s_controllerCount++] = controller;

	if (controller.pad) {
		common->Printf("controller: opened SDL gamepad '%s'\n", SDL3_ControllerName(controller));
	} else {
		const int numAxes = SDL_GetNumJoystickAxes(controller.joystick);
		common->Printf("controller: opened SDL joystick '%s' (axes=%d, buttons=%d, hats=%d, dedicatedLook=%s)\n",
			SDL3_ControllerName(controller), numAxes, SDL_GetNumJoystickButtons(controller.joystick),
			SDL_GetNumJoystickHats(controller.joystick), SDL3_ShouldUseDedicatedJoystickLookAxes(numAxes) ? "yes" : "no");
	}
	SDL3_ApplyControllerChange(change, eventTime);
	SDL3_PublishControllerState();
	return true;
}

/*
===============
SDL3_CloseController

A device went away. When it was the active one, what it held releases and
another connected controller takes over; with none left the family becomes
"none", which the menus' notice and the single-player pause follow.
===============
*/
static void SDL3_CloseController(SDL_JoystickID id, int eventTime) {
	sdlController_t *controller = SDL3_FindController(id);
	if (controller == NULL) {
		return;
	}
	if (id == s_sdlGamepadId || id == s_sdlJoystickId) {
		SDL3_DeactivateController(eventTime);
	}
	if (controller->pad) {
		SDL_CloseGamepad(controller->pad);
	} else {
		SDL_CloseJoystick(controller->joystick);
	}
	const int index = static_cast<int>(controller - s_controllers);
	for (int i = index; i + 1 < s_controllerCount; ++i) {
		s_controllers[i] = s_controllers[i + 1];
	}
	--s_controllerCount;
	SDL3_ApplyControllerChange(s_controllerRoster.Remove(static_cast<std::uint32_t>(id)), eventTime);
	SDL3_PublishControllerState();
}

static void SDL3_CloseAllControllers(int eventTime) {
	if (s_controllerCount == 0 && !s_sdlGamepad && !s_sdlJoystick) {
		// nothing was open: leave the cvars alone, as shutdown runs this late
		s_controllerRoster.Clear();
		return;
	}
	SDL3_DeactivateController(eventTime);
	for (int i = 0; i < s_controllerCount; ++i) {
		if (s_controllers[i].pad) {
			SDL_CloseGamepad(s_controllers[i].pad);
		} else {
			SDL_CloseJoystick(s_controllers[i].joystick);
		}
	}
	s_controllerCount = 0;
	s_controllerRoster.Clear();
	if (cvarSystem != NULL && cvarSystem->IsInitialized()) {
		in_gamepadFamily.SetString("none");
	}
	SDL3_PublishControllerState();
}

// Every gamepad, then every joystick SDL cannot map as one.
static void SDL3_OpenAllControllers(void) {
	if (!in_joystick.GetBool()) {
		return;
	}
	const int eventTime = Sys_Milliseconds();
	(void)s_controllerRoster.SetPreference(in_joystickDevice.GetString());

	int gamepadCount = 0;
	SDL_JoystickID *gamepads = SDL_GetGamepads(&gamepadCount);
	if (gamepads) {
		for (int i = 0; i < gamepadCount; ++i) {
			(void)SDL3_OpenController(gamepads[i], eventTime);
		}
		SDL_free(gamepads);
	}

	int joystickCount = 0;
	SDL_JoystickID *joysticks = SDL_GetJoysticks(&joystickCount);
	if (joysticks) {
		for (int i = 0; i < joystickCount; ++i) {
			if (!SDL_IsGamepad(joysticks[i])) {
				(void)SDL3_OpenController(joysticks[i], eventTime);
			}
		}
		SDL_free(joysticks);
	}
}

// Whether the active controller holds anything now: a button, a trigger past
// Trigger Press, a hat off centre, or a stick past its dead zone. Charge never
// moves away from a controller that is being held.
static bool SDL3_ActiveControllerHolding(void) {
	if (s_sdlGamepad) {
		for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
			if (s_gamepadButtonsDown[i]) {
				return true;
			}
		}
		if (s_gamepadLeftTriggerDown || s_gamepadRightTriggerDown) {
			return true;
		}
	} else if (s_sdlJoystick) {
		for (int i = 0; i < SDL3_MAX_JOYSTICK_BUTTONS; ++i) {
			if (s_joystickButtonsDown[i]) {
				return true;
			}
		}
		if (s_joystickHatState != SDL_HAT_CENTERED) {
			return true;
		}
	} else {
		return false;
	}
	// The event thread is the only writer of the axis state. A throttle
	// (AXIS_UP) resting off centre is not holding, as it is not use.
	return s_joystickAxisState[AXIS_SIDE] != 0 || s_joystickAxisState[AXIS_FORWARD] != 0 ||
		s_joystickAxisState[AXIS_YAW] != 0 || s_joystickAxisState[AXIS_PITCH] != 0;
}

// Use is a button press, or a stick or trigger moved past its dead zone. Use
// of a waiting controller can hand charge to it (ControllerRoster says when);
// use of the active one is reported too, so the roster knows how long it has
// rested.
static void SDL3_NoteControllerUse(SDL_JoystickID id, int eventTime) {
	if (id == 0) {
		return;
	}
	// SDL re-centres a device's axes as it disconnects; those last events are
	// not use, and a departing device must not take charge on its way out.
	const sdlController_t *controller = SDL3_FindController(id);
	if (controller == NULL || !(controller->pad ? SDL_GamepadConnected(controller->pad) : SDL_JoystickConnected(controller->joystick))) {
		return;
	}
	const std::uint32_t twinBefore = s_controllerRoster.ActiveTwin();
	const openq4::ControllerChange change = s_controllerRoster.NoteUse(static_cast<std::uint32_t>(id), eventTime, SDL3_ActiveControllerHolding());
	const std::uint32_t twin = s_controllerRoster.ActiveTwin();
	if (change == openq4::ControllerChange::None && twin != 0 && twin != twinBefore) {
		const sdlController_t *active = SDL3_FindController(static_cast<SDL_JoystickID>(s_controllerRoster.Active()));
		common->Printf("controller: '%s' moves with '%s': one controller seen as two devices (a remapper or Steam Input); '%s' keeps charge\n",
			SDL3_ControllerName(*controller), active != NULL ? SDL3_ControllerName(*active) : "?",
			active != NULL ? SDL3_ControllerName(*active) : "?");
	}
	SDL3_ApplyControllerChange(change, eventTime);
}

static bool SDL3_GamepadAxisIsUse(SDL_Gamepad *pad, Uint8 axis) {
	if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
		const int pressThreshold = Max(1, static_cast<int>(roundf(SDL3_ClampUnit(in_joystickTriggerThreshold.GetFloat()) * 127.0f)));
		return SDL3_NormalizeTriggerAxis(SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(axis))) >= pressThreshold;
	}
	const bool southpaw = in_joystickSouthpaw.GetBool();
	int x = 0;
	int y = 0;
	SDL3_NormalizeStickAxes(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY),
		southpaw ? SDL3_LookStickShape() : SDL3_MoveStickShape(), x, y);
	if (x != 0 || y != 0) {
		return true;
	}
	SDL3_NormalizeStickAxes(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX), SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY),
		southpaw ? SDL3_MoveStickShape() : SDL3_LookStickShape(), x, y);
	return x != 0 || y != 0;
}

// A plain joystick's sticks; a throttle resting off-centre is not use.
static bool SDL3_JoystickAxisIsUse(SDL_Joystick *joystick) {
	const int numAxes = SDL_GetNumJoystickAxes(joystick);
	const int axes[4] = {
		SDL3_ResolveJoystickAxis(in_joystickMoveAxisX, 0, numAxes), SDL3_ResolveJoystickAxis(in_joystickMoveAxisY, 1, numAxes),
		SDL3_ResolveJoystickAxis(in_joystickLookAxisX, 2, numAxes), SDL3_ResolveJoystickAxis(in_joystickLookAxisY, 3, numAxes) };
	for (int pair = 0; pair < 2; ++pair) {
		int x = 0;
		int y = 0;
		SDL3_NormalizeStickAxes(
			axes[pair * 2] >= 0 ? SDL_GetJoystickAxis(joystick, axes[pair * 2]) : 0,
			axes[pair * 2 + 1] >= 0 ? SDL_GetJoystickAxis(joystick, axes[pair * 2 + 1]) : 0,
			pair == 0 ? SDL3_MoveStickShape() : SDL3_LookStickShape(), x, y);
		if (x != 0 || y != 0) {
			return true;
		}
	}
	return false;
}

static const char *SDL3_PowerStateName(SDL_PowerState state) {
	switch (state) {
		case SDL_POWERSTATE_ERROR: return "error";
		case SDL_POWERSTATE_UNKNOWN: return "unknown";
		case SDL_POWERSTATE_ON_BATTERY: return "on-battery";
		case SDL_POWERSTATE_NO_BATTERY: return "no-battery";
		case SDL_POWERSTATE_CHARGING: return "charging";
		case SDL_POWERSTATE_CHARGED: return "charged";
		default: return "unrecognized";
	}
}

static const char *SDL3_JoystickTypeName(SDL_JoystickType type) {
	switch (type) {
		case SDL_JOYSTICK_TYPE_UNKNOWN: return "unknown";
		case SDL_JOYSTICK_TYPE_GAMEPAD: return "gamepad";
		case SDL_JOYSTICK_TYPE_WHEEL: return "wheel";
		case SDL_JOYSTICK_TYPE_ARCADE_STICK: return "arcade-stick";
		case SDL_JOYSTICK_TYPE_FLIGHT_STICK: return "flight-stick";
		case SDL_JOYSTICK_TYPE_DANCE_PAD: return "dance-pad";
		case SDL_JOYSTICK_TYPE_GUITAR: return "guitar";
		case SDL_JOYSTICK_TYPE_DRUM_KIT: return "drum-kit";
		case SDL_JOYSTICK_TYPE_ARCADE_PAD: return "arcade-pad";
		case SDL_JOYSTICK_TYPE_THROTTLE: return "throttle";
		case SDL_JOYSTICK_TYPE_COUNT: return "count";
		default: return "unrecognized";
	}
}

static const char *SDL3_NonEmptyString(const char *value) {
	return (value != NULL && value[0] != '\0') ? value : "<unreported>";
}

static void SDL3_GUIDToText(SDL_GUID guid, char *buffer, int bufferSize) {
	if (buffer == NULL || bufferSize <= 0) {
		return;
	}
	buffer[0] = '\0';
	SDL_GUIDToString(guid, buffer, bufferSize);
	if (buffer[0] == '\0') {
		idStr::snPrintf(buffer, bufferSize, "<unreported>");
	}
}

static void SDL3_PrintGamepadSensorLine(SDL_Gamepad *pad, SDL_SensorType sensor, const char *label) {
	const bool hasSensor = SDL_GamepadHasSensor(pad, sensor);
	if (!hasSensor) {
		common->Printf("    %s: no\n", label);
		return;
	}

	const bool enabled = SDL_GamepadSensorEnabled(pad, sensor);
	const float dataRate = SDL_GetGamepadSensorDataRate(pad, sensor);
	if (dataRate > 0.0f) {
		common->Printf("    %s: yes enabled=%s rate=%.1f Hz\n", label, enabled ? "yes" : "no", dataRate);
	} else {
		common->Printf("    %s: yes enabled=%s rate=unreported\n", label, enabled ? "yes" : "no");
	}
}

static void SDL3_PrintControllerPowerLine(const char *prefix, SDL_PowerState state, int percent) {
	if (percent >= 0) {
		common->Printf("%s%s %d%%\n", prefix, SDL3_PowerStateName(state), percent);
	} else {
		common->Printf("%s%s\n", prefix, SDL3_PowerStateName(state));
	}
}

static void SDL3_PrintActiveGamepadDetails(void) {
	if (!s_sdlGamepad) {
		common->Printf("  active gamepad: none\n");
		return;
	}

	const SDL_GamepadType type = SDL_GetGamepadType(s_sdlGamepad);
	const SDL_GamepadType realType = SDL_GetRealGamepadType(s_sdlGamepad);
	const char *typeName = SDL_GetGamepadStringForType(type);
	const char *realTypeName = SDL_GetGamepadStringForType(realType);
	SDL_Joystick *joystick = SDL_GetGamepadJoystick(s_sdlGamepad);
	SDL_GUID padGuid = {};
	if (joystick != NULL) {
		padGuid = SDL_GetJoystickGUID(joystick);
	}
	char guid[64];
	SDL3_GUIDToText(padGuid, guid, sizeof(guid));

	common->Printf("  active gamepad: id=%u name=%s\n", static_cast<unsigned int>(s_sdlGamepadId), SDL3_NonEmptyString(SDL_GetGamepadName(s_sdlGamepad)));
	common->Printf("    path: %s\n", SDL3_NonEmptyString(SDL_GetGamepadPath(s_sdlGamepad)));
	common->Printf("    serial: %s\n", SDL3_NonEmptyString(SDL_GetGamepadSerial(s_sdlGamepad)));
	common->Printf("    guid: %s\n", guid);
	common->Printf("    type: %s realType=%s steamHandle=%s\n",
		SDL3_NonEmptyString(typeName),
		SDL3_NonEmptyString(realTypeName),
		SDL_GetGamepadSteamHandle(s_sdlGamepad) != 0 ? "yes" : "no");
	// What the HUD's and the menus' prompts draw, a forced in_promptStyle
	// marked, and the face layout the automatic Confirm and Back swap follows.
	static const char *const glyphFamilies[5] = { "generic", "xbox", "playstation", "nintendo", "steamdeck" };
	int faceLabels[4];
	const int glyphFamily = idMath::ClampInt(0, 4, Sys_SDL_GamepadGlyphFamily(faceLabels));
	common->Printf("    prompt glyphs: %s%s, face layout: %s\n", glyphFamilies[glyphFamily],
		cvarSystem->GetCVarInteger("in_promptStyle") > 0 ? " (in_promptStyle)" : "", in_gamepadFamily.GetString());

	int powerPercent = -1;
	const SDL_PowerState powerState = SDL_GetGamepadPowerInfo(s_sdlGamepad, &powerPercent);
	SDL3_PrintControllerPowerLine("    power: ", powerState, powerPercent);
	common->Printf("    haptics and lights: rumble=%s triggerMotors=%s adaptiveTriggers=%s light=%s playerLights=%s\n",
		SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN) ? "yes" : "no",
		SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN) ? (in_joystickTriggerRumble.GetBool() ? "yes" : "yes (off)") : "no",
		SDL_GetRealGamepadType(s_sdlGamepad) == SDL_GAMEPAD_TYPE_PS5 ? (in_joystickAdaptiveTriggers.GetBool() ? "yes" : "yes (off)") : "no",
		SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN) ? (in_joystickLight.GetBool() ? "yes" : "yes (off)") : "no",
		SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_PLAYER_LED_BOOLEAN) ? (in_joystickPlayerLight.GetBool() ? "yes" : "yes (off)") : "no");

	const int touchpadCount = SDL_GetNumGamepadTouchpads(s_sdlGamepad);
	common->Printf("    touchpads: %d\n", touchpadCount);
	for (int i = 0; i < touchpadCount; ++i) {
		common->Printf("      [%d] fingers=%d\n", i, SDL_GetNumGamepadTouchpadFingers(s_sdlGamepad, i));
	}

	SDL3_PrintGamepadSensorLine(s_sdlGamepad, SDL_SENSOR_GYRO, "gyro");
	SDL3_PrintGamepadSensorLine(s_sdlGamepad, SDL_SENSOR_ACCEL, "accelerometer");
	static const char *const gyroSpaces[3] = { "yaw", "roll", "player" };
	static const char *const gyroActivations[4] = { "always", "off while held", "on while held", "while zoomed" };
	common->Printf("    gyro route: cvar=%s enabled=%s yawRatio=%.3f pitchRatio=%.3f space=%s%s activation=%s tightening=%.3f smoothing=%.3f invertYaw=%s invertPitch=%s menuPointer=%s\n",
		in_gyro.GetBool() ? "on" : "off",
		s_gamepadGyroEnabled ? "yes" : "no",
		in_gyroYawRatio.GetFloat(),
		in_gyroPitchRatio.GetFloat(),
		gyroSpaces[idMath::ClampInt(0, 2, in_gyroSpace.GetInteger())],
		(in_gyroSpace.GetInteger() == 2 && !s_gyroGravity.valid) ? " (no accelerometer reading yet: yaw)" : "",
		gyroActivations[idMath::ClampInt(0, 3, in_gyroActivation.GetInteger())],
		in_gyroDeadZone.GetFloat(),
		in_gyroSmoothing.GetFloat(),
		in_gyroInvertYaw.GetBool() ? "yes" : "no",
		in_gyroInvertPitch.GetBool() ? "yes" : "no",
		in_gyroMenuPointer.GetBool() ? "on" : "off");
	common->Printf("    gyro calibration: %s bias=%.4f %.4f %.4f rad/s\n",
		s_gyroCalibration.manual ? "calibrating" : (s_gyroCalibration.measured ? "measured" : "not measured"),
		s_gyroCalibration.offset.x, s_gyroCalibration.offset.y, s_gyroCalibration.offset.z);
	common->Printf("    touchpad route: mode=%d sensitivity=%.3f trackedFinger=%s\n",
		in_touchpadMode.GetInteger(),
		in_touchpadSensitivity.GetFloat(),
		s_gamepadTouchpadFingerActive ? "yes" : "no");
}

static void SDL3_PrintActiveJoystickDetails(void) {
	if (!s_sdlJoystick) {
		common->Printf("  active joystick: none\n");
		return;
	}

	char guid[64];
	SDL3_GUIDToText(SDL_GetJoystickGUID(s_sdlJoystick), guid, sizeof(guid));

	common->Printf("  active joystick: id=%u name=%s\n", static_cast<unsigned int>(s_sdlJoystickId), SDL3_NonEmptyString(SDL_GetJoystickName(s_sdlJoystick)));
	common->Printf("    path: %s\n", SDL3_NonEmptyString(SDL_GetJoystickPath(s_sdlJoystick)));
	common->Printf("    serial: %s\n", SDL3_NonEmptyString(SDL_GetJoystickSerial(s_sdlJoystick)));
	common->Printf("    guid: %s\n", guid);
	common->Printf("    type: %s axes=%d buttons=%d hats=%d dedicatedLook=%s\n",
		SDL3_JoystickTypeName(SDL_GetJoystickType(s_sdlJoystick)),
		SDL_GetNumJoystickAxes(s_sdlJoystick),
		SDL_GetNumJoystickButtons(s_sdlJoystick),
		SDL_GetNumJoystickHats(s_sdlJoystick),
		SDL3_ShouldUseDedicatedJoystickLookAxes(SDL_GetNumJoystickAxes(s_sdlJoystick)) ? "yes" : "no");

	int powerPercent = -1;
	const SDL_PowerState powerState = SDL_GetJoystickPowerInfo(s_sdlJoystick, &powerPercent);
	SDL3_PrintControllerPowerLine("    power: ", powerState, powerPercent);
}

/*
===============
SDL3_InputStats_f

inputStats [reset] (HF-09): the reports the input layer received since the
last reset against the work it did for them. A mouse's reports fold into
runs, one SE_MOUSE event each; the active controller's axes are sampled at
most once per poll cycle, however many axis events the cycle held.
===============
*/
static void SDL3_InputStats_f(const idCmdArgs &args) {
	if (args.Argc() > 1 && idStr::Icmp(args.Argv(1), "reset") == 0) {
		s_mouseMotionReports = 0;
		s_mouseMotionReportsJoined = 0;
		s_controllerAxisEvents = 0;
		s_controllerAxisSamples = 0;
		common->Printf("inputStats: counts reset\n");
		return;
	}
	const std::uint64_t runs = s_mouseMotionReports - s_mouseMotionReportsJoined;
	common->Printf("inputStats: mouse reports=%llu runs=%llu (%.2f reports per run)\n",
		static_cast<unsigned long long>(s_mouseMotionReports), static_cast<unsigned long long>(runs),
		runs > 0 ? static_cast<double>(s_mouseMotionReports) / static_cast<double>(runs) : 0.0);
	common->Printf("inputStats: controller axis events=%llu axis samples=%llu poll cycles=%u\n",
		static_cast<unsigned long long>(s_controllerAxisEvents), static_cast<unsigned long long>(s_controllerAxisSamples),
		s_sdlPollCycle);
}

static void SDL3_ListControllers_f(const idCmdArgs &args) {
	(void)args;

	common->Printf("SDL3 controller diagnostics:\n");
	common->Printf("  in_joystick=%s gamepadSubsystem=%s joystickSubsystem=%s\n",
		in_joystick.GetBool() ? "on" : "off",
		s_sdlGamepadSubsystemActive ? "active" : "inactive",
		s_sdlJoystickSubsystemActive ? "active" : "inactive");
	common->Printf("  Steam Deck profile: %s autoFrameCap=%s deckFrameCap=%d com_maxfps=%d\n",
		SDL3_IsSteamDeckPlatformProfile() ? "yes" : "no",
		com_steamDeckAutoFrameCap.GetBool() ? "on" : "off",
		com_steamDeckFrameCap.GetInteger(),
		com_maxfps.GetInteger());
	common->Printf("  touchscreen route: %s activeFinger=%s\n",
		in_touchscreen.GetBool() ? "on" : "off",
		s_touchscreenFingerActive ? "yes" : "no");
	common->Printf("  rumble: enabled=%s scale=%.3f lowBatteryThreshold=%d lowBatteryScale=%.3f lowBatteryCapActive=%s\n",
		in_joystickRumble.GetBool() ? "yes" : "no",
		in_joystickRumbleScale.GetFloat(),
		in_joystickLowBatteryRumbleThreshold.GetInteger(),
		in_joystickLowBatteryRumbleScale.GetFloat(),
		s_lowBatteryRumbleScaleActive ? "yes" : "no");
	common->Printf("  SDL controller hints: HIDAPI=%s enhancedReports=%s backgroundEvents=%s PS4=%s PS5=%s Steam=%s Switch=%s Switch2=%s Xbox=%s\n",
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI),
		SDL3_HintString(SDL_HINT_JOYSTICK_ENHANCED_REPORTS),
		SDL3_HintString(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_PS4),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_PS5),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_STEAM),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_SWITCH),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_SWITCH2),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_XBOX));
#if defined(OPENQ4_SDL3_LINUX_HOST)
	common->Printf("  SDL Linux controller hints: HIDAPI_UDEV=%s LinuxClassic=%s LinuxDeadzones=%s SteamDeck=%s\n",
		SDL3_HintString(SDL_HINT_HIDAPI_UDEV),
		SDL3_HintString(SDL_HINT_JOYSTICK_LINUX_CLASSIC),
		SDL3_HintString(SDL_HINT_JOYSTICK_LINUX_DEADZONES),
		SDL3_HintString(SDL_HINT_JOYSTICK_HIDAPI_STEAMDECK));
#endif
#if defined(OPENQ4_SDL3_DARWIN_HOST)
	common->Printf("  SDL macOS controller hints: IOKit=%s MFi=%s\n",
		SDL3_HintString(SDL_HINT_JOYSTICK_IOKIT),
		SDL3_HintString(SDL_HINT_JOYSTICK_MFI));
#endif

	// every open controller, the active one marked, and the saved choice
	const char *choice = in_joystickDevice.GetString();
	common->Printf("  open controllers (%d), device choice: %s%s\n", s_controllerCount,
		choice[0] != '\0' ? choice : "automatic (the last one used)",
		choice[0] == '\0' ? "" : (s_controllerRoster.PreferenceConnected() ? " (connected)" : " (not connected; automatic until it returns)"));
	for (int i = 0; i < s_controllerCount; ++i) {
		const sdlController_t &controller = s_controllers[i];
		char identity[openq4::CONTROLLER_IDENTITY_CHARS];
		SDL3_ControllerIdentity(controller, identity, sizeof(identity));
		common->Printf("    [%d] id=%u%s %s name=%s identity=%s\n", i, static_cast<unsigned int>(controller.id),
			static_cast<std::uint32_t>(controller.id) == s_controllerRoster.Active() ? " active" : "",
			controller.pad ? "gamepad" : "joystick", SDL3_ControllerName(controller), identity);
	}

	SDL3_PrintActiveGamepadDetails();
	SDL3_PrintActiveJoystickDetails();

	int gamepadCount = 0;
	SDL_JoystickID *gamepads = SDL_GetGamepads(&gamepadCount);
	common->Printf("  SDL gamepads (%d):\n", gamepadCount);
	if (gamepads != NULL) {
		for (int i = 0; i < gamepadCount; ++i) {
			const SDL_JoystickID id = gamepads[i];
			const char *typeName = SDL_GetGamepadStringForType(SDL_GetGamepadTypeForID(id));
			const char *realTypeName = SDL_GetGamepadStringForType(SDL_GetRealGamepadTypeForID(id));
			common->Printf("    [%d] id=%u%s name=%s type=%s realType=%s path=%s\n",
				i,
				static_cast<unsigned int>(id),
				(id == s_sdlGamepadId) ? " active" : "",
				SDL3_NonEmptyString(SDL_GetGamepadNameForID(id)),
				SDL3_NonEmptyString(typeName),
				SDL3_NonEmptyString(realTypeName),
				SDL3_NonEmptyString(SDL_GetGamepadPathForID(id)));
		}
		SDL_free(gamepads);
	}

	int joystickCount = 0;
	SDL_JoystickID *joysticks = SDL_GetJoysticks(&joystickCount);
	common->Printf("  SDL joysticks (%d):\n", joystickCount);
	if (joysticks != NULL) {
		for (int i = 0; i < joystickCount; ++i) {
			const SDL_JoystickID id = joysticks[i];
			common->Printf("    [%d] id=%u%s gamepad=%s name=%s type=%s path=%s\n",
				i,
				static_cast<unsigned int>(id),
				(id == s_sdlJoystickId) ? " active" : "",
				SDL_IsGamepad(id) ? "yes" : "no",
				SDL3_NonEmptyString(SDL_GetJoystickNameForID(id)),
				SDL3_JoystickTypeName(SDL_GetJoystickTypeForID(id)),
				SDL3_NonEmptyString(SDL_GetJoystickPathForID(id)));
		}
		SDL_free(joysticks);
	}
}

#include "VirtualController.inl"

static void SDL3_InitControllerSubsystems(void) {
	SDL3_SetControllerHintDefaults();

	if (!in_joystick.GetBool()) {
		SDL3_CloseAllControllers(Sys_Milliseconds());
		SDL3_ClearControllerTrackingState();
		return;
	}

	if (!s_sdlGamepadSubsystemActive) {
		if (SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
			s_sdlGamepadSubsystemActive = true;
			SDL_SetGamepadEventsEnabled(true);
		} else {
			common->Printf("SDL3: could not initialize gamepad subsystem: %s\n", SDL_GetError());
		}
	}

	if (!s_sdlJoystickSubsystemActive) {
		if (SDL_InitSubSystem(SDL_INIT_JOYSTICK)) {
			s_sdlJoystickSubsystemActive = true;
			SDL_SetJoystickEventsEnabled(true);
		} else {
			common->Printf("SDL3: could not initialize joystick subsystem: %s\n", SDL_GetError());
		}
	}

	SDL3_OpenAllControllers();
}

static void SDL3_ShutdownControllerSubsystems(void) {
	SDL3_CloseAllControllers(Sys_Milliseconds());
	SDL3_DetachVirtualControllers();

	if (s_sdlGamepadSubsystemActive) {
		SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
		s_sdlGamepadSubsystemActive = false;
	}
	if (s_sdlJoystickSubsystemActive) {
		SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
		s_sdlJoystickSubsystemActive = false;
	}

	SDL3_ClearControllerTrackingState();
}

// Keep in sync with K_FIRST_SCANCODE..K_LAST_SCANCODE in src/framework/KeyInput.h.
static const SDL_Scancode s_sdlExtendedScancodeMap[] = {
	SDL_SCANCODE_A,
	SDL_SCANCODE_B,
	SDL_SCANCODE_C,
	SDL_SCANCODE_D,
	SDL_SCANCODE_E,
	SDL_SCANCODE_F,
	SDL_SCANCODE_G,
	SDL_SCANCODE_H,
	SDL_SCANCODE_I,
	SDL_SCANCODE_J,
	SDL_SCANCODE_K,
	SDL_SCANCODE_L,
	SDL_SCANCODE_M,
	SDL_SCANCODE_N,
	SDL_SCANCODE_O,
	SDL_SCANCODE_P,
	SDL_SCANCODE_Q,
	SDL_SCANCODE_R,
	SDL_SCANCODE_S,
	SDL_SCANCODE_T,
	SDL_SCANCODE_U,
	SDL_SCANCODE_V,
	SDL_SCANCODE_W,
	SDL_SCANCODE_X,
	SDL_SCANCODE_Y,
	SDL_SCANCODE_Z,
	SDL_SCANCODE_1,
	SDL_SCANCODE_2,
	SDL_SCANCODE_3,
	SDL_SCANCODE_4,
	SDL_SCANCODE_5,
	SDL_SCANCODE_6,
	SDL_SCANCODE_7,
	SDL_SCANCODE_8,
	SDL_SCANCODE_9,
	SDL_SCANCODE_0,
	SDL_SCANCODE_MINUS,
	SDL_SCANCODE_EQUALS,
	SDL_SCANCODE_LEFTBRACKET,
	SDL_SCANCODE_RIGHTBRACKET,
	SDL_SCANCODE_BACKSLASH,
	SDL_SCANCODE_NONUSHASH,
	SDL_SCANCODE_SEMICOLON,
	SDL_SCANCODE_APOSTROPHE,
	SDL_SCANCODE_GRAVE,
	SDL_SCANCODE_COMMA,
	SDL_SCANCODE_PERIOD,
	SDL_SCANCODE_SLASH,
	SDL_SCANCODE_NONUSBACKSLASH,
	SDL_SCANCODE_F16,
	SDL_SCANCODE_F17,
	SDL_SCANCODE_F18,
	SDL_SCANCODE_F19,
	SDL_SCANCODE_F20,
	SDL_SCANCODE_F21,
	SDL_SCANCODE_F22,
	SDL_SCANCODE_F23,
	SDL_SCANCODE_F24,
	SDL_SCANCODE_INTERNATIONAL1,
	SDL_SCANCODE_INTERNATIONAL2,
	SDL_SCANCODE_INTERNATIONAL3,
	SDL_SCANCODE_INTERNATIONAL4,
	SDL_SCANCODE_INTERNATIONAL5,
	SDL_SCANCODE_INTERNATIONAL6,
	SDL_SCANCODE_LANG1,
	SDL_SCANCODE_LANG2,
	SDL_SCANCODE_LANG3,
	SDL_SCANCODE_LANG4,
	SDL_SCANCODE_LANG5,
	SDL_SCANCODE_KP_00,
	SDL_SCANCODE_KP_000,
	SDL_SCANCODE_KP_LEFTPAREN,
	SDL_SCANCODE_KP_RIGHTPAREN,
	SDL_SCANCODE_MUTE,
	SDL_SCANCODE_VOLUMEUP,
	SDL_SCANCODE_VOLUMEDOWN,
	SDL_SCANCODE_MODE,
	SDL_SCANCODE_MEDIA_PLAY,
	SDL_SCANCODE_MEDIA_PAUSE,
	SDL_SCANCODE_MEDIA_NEXT_TRACK,
	SDL_SCANCODE_MEDIA_PREVIOUS_TRACK,
	SDL_SCANCODE_MEDIA_STOP,
	SDL_SCANCODE_MEDIA_PLAY_PAUSE,
	SDL_SCANCODE_AC_SEARCH,
	SDL_SCANCODE_AC_HOME,
	SDL_SCANCODE_AC_BACK,
	SDL_SCANCODE_AC_FORWARD,
	SDL_SCANCODE_AC_STOP,
	SDL_SCANCODE_AC_REFRESH,
	SDL_SCANCODE_AC_BOOKMARKS
};
static_assert(sizeof(s_sdlExtendedScancodeMap) / sizeof(s_sdlExtendedScancodeMap[0]) == K_NUM_SCANCODES,
	"s_sdlExtendedScancodeMap must match K_FIRST_SCANCODE..K_LAST_SCANCODE in KeyInput.h");

static int SDL3_MapExtendedScancode(SDL_Scancode scancode) {
#if defined(__ANDROID__)
	if (scancode == SDL_SCANCODE_AC_BACK) {
		return K_ESCAPE;
	}
#endif
	for (int i = 0; i < K_NUM_SCANCODES; ++i) {
		if (s_sdlExtendedScancodeMap[i] == scancode) {
			return K_FIRST_SCANCODE + i;
		}
	}
	return 0;
}

static int SDL3_MapPhysicalScancode(SDL_Scancode scancode) {
	switch (scancode) {
#if defined( __ANDROID__ )
		case SDL_SCANCODE_AC_BACK: return K_ESCAPE;
#endif
		case SDL_SCANCODE_ESCAPE: return K_ESCAPE;
		case SDL_SCANCODE_RETURN: return K_ENTER;
		case SDL_SCANCODE_TAB: return K_TAB;
		case SDL_SCANCODE_BACKSPACE: return K_BACKSPACE;
		case SDL_SCANCODE_SPACE: return K_SPACE;

		case SDL_SCANCODE_LCTRL:
		case SDL_SCANCODE_RCTRL: return K_CTRL;
		case SDL_SCANCODE_LSHIFT:
		case SDL_SCANCODE_RSHIFT: return K_SHIFT;
		case SDL_SCANCODE_LALT: return K_ALT;
		case SDL_SCANCODE_RALT: return s_rightAltKey;
		case SDL_SCANCODE_LGUI: return K_LWIN;
		case SDL_SCANCODE_RGUI: return K_RWIN;
		case SDL_SCANCODE_APPLICATION: return K_MENU;
		case SDL_SCANCODE_MENU: return K_MENU;
		case SDL_SCANCODE_POWER: return K_POWER;

		case SDL_SCANCODE_CAPSLOCK: return K_CAPSLOCK;
		case SDL_SCANCODE_SCROLLLOCK: return K_SCROLL;
		case SDL_SCANCODE_PAUSE: return K_PAUSE;
		case SDL_SCANCODE_PRINTSCREEN: return K_PRINT_SCR;

		case SDL_SCANCODE_UP: return K_UPARROW;
		case SDL_SCANCODE_DOWN: return K_DOWNARROW;
		case SDL_SCANCODE_LEFT: return K_LEFTARROW;
		case SDL_SCANCODE_RIGHT: return K_RIGHTARROW;
		case SDL_SCANCODE_INSERT: return K_INS;
		case SDL_SCANCODE_DELETE: return K_DEL;
		case SDL_SCANCODE_HOME: return K_HOME;
		case SDL_SCANCODE_END: return K_END;
		case SDL_SCANCODE_PAGEUP: return K_PGUP;
		case SDL_SCANCODE_PAGEDOWN: return K_PGDN;

		case SDL_SCANCODE_F1: return K_F1;
		case SDL_SCANCODE_F2: return K_F2;
		case SDL_SCANCODE_F3: return K_F3;
		case SDL_SCANCODE_F4: return K_F4;
		case SDL_SCANCODE_F5: return K_F5;
		case SDL_SCANCODE_F6: return K_F6;
		case SDL_SCANCODE_F7: return K_F7;
		case SDL_SCANCODE_F8: return K_F8;
		case SDL_SCANCODE_F9: return K_F9;
		case SDL_SCANCODE_F10: return K_F10;
		case SDL_SCANCODE_F11: return K_F11;
		case SDL_SCANCODE_F12: return K_F12;
		case SDL_SCANCODE_F13: return K_F13;
		case SDL_SCANCODE_F14: return K_F14;
		case SDL_SCANCODE_F15: return K_F15;

		case SDL_SCANCODE_NUMLOCKCLEAR: return K_KP_NUMLOCK;
		case SDL_SCANCODE_KP_DIVIDE: return K_KP_SLASH;
		case SDL_SCANCODE_KP_MULTIPLY: return K_KP_STAR;
		case SDL_SCANCODE_KP_MINUS: return K_KP_MINUS;
		case SDL_SCANCODE_KP_PLUS: return K_KP_PLUS;
		case SDL_SCANCODE_KP_ENTER: return K_KP_ENTER;
		case SDL_SCANCODE_RETURN2: return K_KP_ENTER;
		case SDL_SCANCODE_KP_1: return K_KP_END;
		case SDL_SCANCODE_KP_2: return K_KP_DOWNARROW;
		case SDL_SCANCODE_KP_3: return K_KP_PGDN;
		case SDL_SCANCODE_KP_4: return K_KP_LEFTARROW;
		case SDL_SCANCODE_KP_5: return K_KP_5;
		case SDL_SCANCODE_KP_6: return K_KP_RIGHTARROW;
		case SDL_SCANCODE_KP_7: return K_KP_HOME;
		case SDL_SCANCODE_KP_8: return K_KP_UPARROW;
		case SDL_SCANCODE_KP_9: return K_KP_PGUP;
		case SDL_SCANCODE_KP_0: return K_KP_INS;
		case SDL_SCANCODE_KP_PERIOD: return K_KP_DEL;
		case SDL_SCANCODE_KP_COMMA: return ',';
		case SDL_SCANCODE_KP_EQUALS: return K_KP_EQUALS;
		case SDL_SCANCODE_KP_EQUALSAS400: return K_KP_EQUALS;

		case SDL_SCANCODE_A: return 'a';
		case SDL_SCANCODE_B: return 'b';
		case SDL_SCANCODE_C: return 'c';
		case SDL_SCANCODE_D: return 'd';
		case SDL_SCANCODE_E: return 'e';
		case SDL_SCANCODE_F: return 'f';
		case SDL_SCANCODE_G: return 'g';
		case SDL_SCANCODE_H: return 'h';
		case SDL_SCANCODE_I: return 'i';
		case SDL_SCANCODE_J: return 'j';
		case SDL_SCANCODE_K: return 'k';
		case SDL_SCANCODE_L: return 'l';
		case SDL_SCANCODE_M: return 'm';
		case SDL_SCANCODE_N: return 'n';
		case SDL_SCANCODE_O: return 'o';
		case SDL_SCANCODE_P: return 'p';
		case SDL_SCANCODE_Q: return 'q';
		case SDL_SCANCODE_R: return 'r';
		case SDL_SCANCODE_S: return 's';
		case SDL_SCANCODE_T: return 't';
		case SDL_SCANCODE_U: return 'u';
		case SDL_SCANCODE_V: return 'v';
		case SDL_SCANCODE_W: return 'w';
		case SDL_SCANCODE_X: return 'x';
		case SDL_SCANCODE_Y: return 'y';
		case SDL_SCANCODE_Z: return 'z';

		case SDL_SCANCODE_1: return '1';
		case SDL_SCANCODE_2: return '2';
		case SDL_SCANCODE_3: return '3';
		case SDL_SCANCODE_4: return '4';
		case SDL_SCANCODE_5: return '5';
		case SDL_SCANCODE_6: return '6';
		case SDL_SCANCODE_7: return '7';
		case SDL_SCANCODE_8: return '8';
		case SDL_SCANCODE_9: return '9';
		case SDL_SCANCODE_0: return '0';

		case SDL_SCANCODE_MINUS: return '-';
		case SDL_SCANCODE_EQUALS: return '=';
		case SDL_SCANCODE_LEFTBRACKET: return '[';
		case SDL_SCANCODE_RIGHTBRACKET: return ']';
		case SDL_SCANCODE_BACKSLASH: return '\\';
		case SDL_SCANCODE_NONUSHASH: return K_SC_NONUSHASH;
		case SDL_SCANCODE_NONUSBACKSLASH: return K_SC_NONUSBACKSLASH;
		case SDL_SCANCODE_SEMICOLON: return ';';
		case SDL_SCANCODE_APOSTROPHE: return '\'';
		case SDL_SCANCODE_GRAVE: return '`';
		case SDL_SCANCODE_COMMA: return ',';
		case SDL_SCANCODE_PERIOD: return '.';
		case SDL_SCANCODE_SLASH: return '/';
		default: return 0;
	}
}

static int SDL3_MapKeycode(SDL_Keycode keycode) {
	switch (keycode) {
#if defined( __ANDROID__ )
		case SDLK_AC_BACK: return K_ESCAPE;
#endif
		case SDLK_ESCAPE: return K_ESCAPE;
		case SDLK_RETURN: return K_ENTER;
		case SDLK_TAB: return K_TAB;
		case SDLK_BACKSPACE: return K_BACKSPACE;
		case SDLK_SPACE: return K_SPACE;

		case SDLK_LCTRL:
		case SDLK_RCTRL: return K_CTRL;
		case SDLK_LSHIFT:
		case SDLK_RSHIFT: return K_SHIFT;
		case SDLK_LALT: return K_ALT;
		case SDLK_RALT: return s_rightAltKey;
		case SDLK_LGUI: return K_LWIN;
		case SDLK_RGUI: return K_RWIN;
		case SDLK_APPLICATION:
		case SDLK_MENU: return K_MENU;
		case SDLK_POWER: return K_POWER;

		case SDLK_CAPSLOCK: return K_CAPSLOCK;
		case SDLK_SCROLLLOCK: return K_SCROLL;
		case SDLK_PAUSE: return K_PAUSE;
		case SDLK_PRINTSCREEN: return K_PRINT_SCR;

		case SDLK_UP: return K_UPARROW;
		case SDLK_DOWN: return K_DOWNARROW;
		case SDLK_LEFT: return K_LEFTARROW;
		case SDLK_RIGHT: return K_RIGHTARROW;
		case SDLK_INSERT: return K_INS;
		case SDLK_DELETE: return K_DEL;
		case SDLK_HOME: return K_HOME;
		case SDLK_END: return K_END;
		case SDLK_PAGEUP: return K_PGUP;
		case SDLK_PAGEDOWN: return K_PGDN;

		case SDLK_F1: return K_F1;
		case SDLK_F2: return K_F2;
		case SDLK_F3: return K_F3;
		case SDLK_F4: return K_F4;
		case SDLK_F5: return K_F5;
		case SDLK_F6: return K_F6;
		case SDLK_F7: return K_F7;
		case SDLK_F8: return K_F8;
		case SDLK_F9: return K_F9;
		case SDLK_F10: return K_F10;
		case SDLK_F11: return K_F11;
		case SDLK_F12: return K_F12;
		case SDLK_F13: return K_F13;
		case SDLK_F14: return K_F14;
		case SDLK_F15: return K_F15;

		case SDLK_NUMLOCKCLEAR: return K_KP_NUMLOCK;
		case SDLK_KP_DIVIDE: return K_KP_SLASH;
		case SDLK_KP_MULTIPLY: return K_KP_STAR;
		case SDLK_KP_MINUS: return K_KP_MINUS;
		case SDLK_KP_PLUS: return K_KP_PLUS;
		case SDLK_KP_ENTER:
		case SDLK_RETURN2: return K_KP_ENTER;
		case SDLK_KP_1: return K_KP_END;
		case SDLK_KP_2: return K_KP_DOWNARROW;
		case SDLK_KP_3: return K_KP_PGDN;
		case SDLK_KP_4: return K_KP_LEFTARROW;
		case SDLK_KP_5: return K_KP_5;
		case SDLK_KP_6: return K_KP_RIGHTARROW;
		case SDLK_KP_7: return K_KP_HOME;
		case SDLK_KP_8: return K_KP_UPARROW;
		case SDLK_KP_9: return K_KP_PGUP;
		case SDLK_KP_0: return K_KP_INS;
		case SDLK_KP_PERIOD: return K_KP_DEL;
		case SDLK_KP_COMMA: return ',';
		case SDLK_KP_EQUALS:
		case SDLK_KP_EQUALSAS400: return K_KP_EQUALS;
		default:
			break;
	}

	if ((keycode & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK)) != 0) {
		return 0;
	}

	if (keycode > 0 && keycode < K_BACKSPACE) {
		return static_cast<int>(keycode);
	}

	// K_BACKSPACE..K_LAST_KEY is the engine's special-key space (mouse, joystick,
	// function keys, ...). Only the Latin-1 characters with dedicated keyNum_t
	// slots map through by character; other layout-specific keycodes fall back
	// to the caller's physical scancode mapping so they stay bindable without
	// colliding with special keys.
	switch (keycode) {
		case K_INVERTED_EXCLAMATION:
		case K_SUPERSCRIPT_TWO:
		case K_ACUTE_ACCENT:
		case K_MASCULINE_ORDINATOR:
		case K_GRAVE_A:
		case K_CEDILLA_C:
		case K_GRAVE_E:
		case K_GRAVE_I:
		case K_TILDE_N:
		case K_GRAVE_O:
		case K_GRAVE_U:
			return static_cast<int>(keycode);
		default:
			return 0;
	}
}

// The engine key the active layout gives a scancode by its character, or 0.
// layoutKeycode is SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false).
static int SDL3_MapLayoutKey(SDL_Scancode scancode, SDL_Keycode layoutKeycode) {
	const int translatedKey = SDL3_MapKeycode(layoutKeycode);
	// On ISO layouts (such as UK QWERTY) the extra key next to Left Shift or
	// Enter can produce '\\', colliding with SDL_SCANCODE_BACKSLASH. Keep
	// those physical ISO keys independently bindable via K_SC_*.
	if (translatedKey == '\\') {
		if (scancode == SDL_SCANCODE_NONUSBACKSLASH) {
			return K_SC_NONUSBACKSLASH;
		}
		if (scancode == SDL_SCANCODE_NONUSHASH) {
			return K_SC_NONUSHASH;
		}
	}
	return translatedKey;
}

// Whether a key of the active layout already gives this engine key by its
// character. The scan covers every key that has a K_SC_* slot, which includes
// all the US character keys and the ISO and international extras.
static bool SDL3_LayoutTypesKey(int key) {
	for (int i = 0; i < K_NUM_SCANCODES; ++i) {
		const SDL_Scancode other = s_sdlExtendedScancodeMap[i];
		if (SDL3_MapLayoutKey(other, SDL_GetKeyFromScancode(other, SDL_KMOD_NONE, false)) == key) {
			return true;
		}
	}
	return false;
}

static int SDL3_MapScancode(SDL_Scancode scancode) {
	const SDL_Keycode translatedKeycode = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
	const int translatedKey = SDL3_MapLayoutKey(scancode, translatedKeycode);
	if (translatedKey != 0) {
		return translatedKey;
	}

	// A character key whose layout character has no engine key (Cyrillic and
	// Greek letters, u-umlaut, e-acute, the section sign) stays the US key at its
	// position, so the stock binds keep working. It takes its K_SC_* slot only
	// when another key of the layout already types that key: sharp s beside the
	// German '-' key, Turkish dotless i beside the 'i' key.
	const int physicalKey = SDL3_MapPhysicalScancode(scancode);
	if (physicalKey > K_SPACE && physicalKey < K_BACKSPACE && !SDL3_LayoutTypesKey(physicalKey)) {
		return physicalKey;
	}

	const int extendedKey = SDL3_MapExtendedScancode(scancode);
	if (extendedKey != 0) {
		return extendedKey;
	}

	return physicalKey;
}

static int SDL3_MapControlChar(int key, bool down, SDL_Keymod modState) {
	if (!down) {
		return 0;
	}

	// Keep SDL text handling aligned with legacy WM_CHAR behavior for control keys.
	switch (key) {
		case K_BACKSPACE: return '\b';
		case K_TAB: return '\t';
		case K_ENTER:
		case K_KP_ENTER: return '\r';
		default:
			break;
	}

	if ((modState & SDL_KMOD_CTRL) != 0 && (modState & SDL_KMOD_ALT) == 0) {
		if (key >= 'a' && key <= 'z') {
			return (key - 'a') + 1;
		}
	}

	return 0;
}

static int SDL3_MapMouseButton(Uint8 button) {
	switch (button) {
		case SDL_BUTTON_LEFT: return K_MOUSE1;
		case SDL_BUTTON_RIGHT: return K_MOUSE2;
		case SDL_BUTTON_MIDDLE: return K_MOUSE3;
		case SDL_BUTTON_X1: return K_MOUSE4;
		case SDL_BUTTON_X2: return K_MOUSE5;
		default:
			if (button >= 6 && button <= 8) {
				return K_MOUSE1 + (button - 1);
			}
			return 0;
	}
}

typedef struct {
	SDL_DisplayID id;
	int index;
} sdl3DisplaySelection_t;

static int SDL3_FindDisplayIndex(const SDL_DisplayID *displays, int displayCount, SDL_DisplayID displayId) {
	if (displayId == 0 || displays == NULL || displayCount <= 0) {
		return -1;
	}

	for (int i = 0; i < displayCount; ++i) {
		if (displays[i] == displayId) {
			return i;
		}
	}

	return -1;
}

static const char *SDL3_DisplayOrientationName(SDL_DisplayOrientation orientation) {
	switch (orientation) {
		case SDL_ORIENTATION_LANDSCAPE: return "landscape";
		case SDL_ORIENTATION_LANDSCAPE_FLIPPED: return "landscape-flipped";
		case SDL_ORIENTATION_PORTRAIT: return "portrait";
		case SDL_ORIENTATION_PORTRAIT_FLIPPED: return "portrait-flipped";
		default: return "unknown";
	}
}

static void SDL3_FormatDisplayMode(const SDL_DisplayMode *mode, char *buffer, int bufferSize) {
	if (buffer == NULL || bufferSize <= 0) {
		return;
	}
	if (mode == NULL || mode->w <= 0 || mode->h <= 0) {
		idStr::snPrintf(buffer, bufferSize, "unavailable");
		return;
	}
	if (mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0) {
		idStr::snPrintf(buffer, bufferSize, "%dx%d @ %.2f Hz (%d/%d) pd=%.2f",
			mode->w,
			mode->h,
			mode->refresh_rate,
			mode->refresh_rate_numerator,
			mode->refresh_rate_denominator,
			mode->pixel_density);
	} else {
		idStr::snPrintf(buffer, bufferSize, "%dx%d @ %.2f Hz pd=%.2f",
			mode->w,
			mode->h,
			mode->refresh_rate,
			mode->pixel_density);
	}
}

static void SDL3_PrintDisplayList(void) {
	int displayCount = 0;
	SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);
	if (displays == NULL || displayCount <= 0) {
		common->Printf("SDL3: no displays detected (%s)\n", SDL_GetError());
		if (displays != NULL) {
			SDL_free(displays);
		}
		return;
	}

	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
	common->Printf("SDL3: detected %d display(s):\n", displayCount);

	for (int i = 0; i < displayCount; ++i) {
		const SDL_DisplayID display = displays[i];
		const char *name = SDL_GetDisplayName(display);
		if (name == NULL || name[0] == '\0') {
			name = "<unnamed>";
		}

		const float contentScale = SDL_GetDisplayContentScale(display);
		const SDL_DisplayOrientation naturalOrientation = SDL_GetNaturalDisplayOrientation(display);
		const SDL_DisplayOrientation currentOrientation = SDL_GetCurrentDisplayOrientation(display);
		const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(display);
		const SDL_DisplayMode *currentMode = SDL_GetCurrentDisplayMode(display);
		char desktopModeText[96];
		char currentModeText[96];
		SDL3_FormatDisplayMode(desktopMode, desktopModeText, sizeof(desktopModeText));
		SDL3_FormatDisplayMode(currentMode, currentModeText, sizeof(currentModeText));

		SDL_Rect bounds;
		if (SDL_GetDisplayBounds(display, &bounds)) {
			common->Printf("  [%d]%s %s (%dx%d @ %d,%d, contentScale %.2f, orientation %s/%s, desktop %s, current %s)\n",
				i,
				(display == primaryDisplay) ? " *" : "",
				name,
				bounds.w,
				bounds.h,
				bounds.x,
				bounds.y,
				contentScale,
				SDL3_DisplayOrientationName(naturalOrientation),
				SDL3_DisplayOrientationName(currentOrientation),
				desktopModeText,
				currentModeText);
		} else {
			common->Printf("  [%d]%s %s (bounds unavailable: %s, contentScale %.2f, orientation %s/%s, desktop %s, current %s)\n",
				i,
				(display == primaryDisplay) ? " *" : "",
				name,
				SDL_GetError(),
				contentScale,
				SDL3_DisplayOrientationName(naturalOrientation),
				SDL3_DisplayOrientationName(currentOrientation),
				desktopModeText,
				currentModeText);
		}
	}

	SDL_free(displays);
}

static sdl3DisplaySelection_t SDL3_ResolveTargetDisplay(bool warnOnInvalidScreenIndex) {
	sdl3DisplaySelection_t selection;
	selection.id = 0;
	selection.index = -1;

	const int requestedScreen = r_screen.GetInteger();
	const SDL_DisplayID currentDisplay = s_sdlWindow ? SDL_GetDisplayForWindow(s_sdlWindow) : 0;
	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();

	int displayCount = 0;
	SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);

	if (displays != NULL && displayCount > 0) {
		if (requestedScreen >= 0) {
			if (requestedScreen < displayCount) {
				selection.id = displays[requestedScreen];
				selection.index = requestedScreen;
			} else {
				selection.id = (primaryDisplay != 0) ? primaryDisplay : displays[0];
				selection.index = SDL3_FindDisplayIndex(displays, displayCount, selection.id);
				if (warnOnInvalidScreenIndex) {
					common->Printf(
						"SDL3: r_screen %d is out of range for %d display(s); using display %d.\n",
						requestedScreen, displayCount, selection.index);
				}
			}
		} else {
			if (currentDisplay != 0) {
				selection.id = currentDisplay;
				selection.index = SDL3_FindDisplayIndex(displays, displayCount, currentDisplay);
			}

			if (selection.id == 0) {
				selection.id = (primaryDisplay != 0) ? primaryDisplay : displays[0];
				selection.index = SDL3_FindDisplayIndex(displays, displayCount, selection.id);
			}
		}
	} else {
		if (warnOnInvalidScreenIndex) {
			common->Printf("SDL3: could not enumerate displays; falling back to primary display.\n");
		}
		selection.id = primaryDisplay;
		selection.index = -1;
	}

	if (displays != NULL) {
		SDL_free(displays);
	}

	return selection;
}

#if defined(OPENQ4_SDL3_POSIX_HOST)
static bool SDL3_QueryDesktopResolution(int *width, int *height, const char *platformName) {
	if (width == NULL || height == NULL) {
		return false;
	}

	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
	const SDL_DisplayID display = (selectedDisplay.id != 0) ? selectedDisplay.id : SDL_GetPrimaryDisplay();
	const char *logPrefix = (platformName != NULL && platformName[0] != '\0') ? platformName : "SDL3";

	const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(display);
	if (desktopMode != NULL && desktopMode->w > 0 && desktopMode->h > 0) {
		*width = desktopMode->w;
		*height = desktopMode->h;
		return true;
	}

	const SDL_DisplayMode *currentMode = SDL_GetCurrentDisplayMode(display);
	if (currentMode != NULL && currentMode->w > 0 && currentMode->h > 0) {
		common->DPrintf("%s: desktop display mode unavailable, using current display mode %dx%d\n",
			logPrefix, currentMode->w, currentMode->h);
		*width = currentMode->w;
		*height = currentMode->h;
		return true;
	}

	SDL_Rect bounds;
	if (display != 0 && SDL_GetDisplayBounds(display, &bounds) && bounds.w > 0 && bounds.h > 0) {
		common->DPrintf("%s: desktop display mode unavailable, using display bounds %dx%d\n",
			logPrefix, bounds.w, bounds.h);
		*width = bounds.w;
		*height = bounds.h;
		return true;
	}

	return false;
}
#endif

static bool SDL3_IsSteamDeckPlatformProfile(void) {
	if (cvarSystem == NULL || !cvarSystem->IsInitialized()) {
		return false;
	}
	const char *profile = cvarSystem->GetCVarString("com_platformProfile");
	return profile != NULL && idStr::Icmp(profile, "steamdeck") == 0;
}

// openQ4: the HUD's and the menus' prompts draw a controller's buttons in the
// glyph family of the controller SDL reports (ui-visual-design.md 13.5).
// in_promptStyle forces a family when a remapping layer hides the real device
// (a forced Nintendo family also confirms menus on the east button), and the
// steamdeck platform profile selects Steam Deck glyphs for the built-in controls.
static idCVar in_promptStyle("in_promptStyle", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER,
	"controller prompt glyphs: 0 the controller's own, 1 Xbox, 2 PlayStation, 3 Nintendo, 4 Steam Deck, 5 generic", 0, 5);

static int SDL3_FaceLabel(SDL_GamepadButtonLabel label) {
	switch (label) {
		case SDL_GAMEPAD_BUTTON_LABEL_A: return 1;
		case SDL_GAMEPAD_BUTTON_LABEL_B: return 2;
		case SDL_GAMEPAD_BUTTON_LABEL_X: return 3;
		case SDL_GAMEPAD_BUTTON_LABEL_Y: return 4;
		case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return 5;
		case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return 6;
		case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return 7;
		case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return 8;
		default: return 0;
	}
}

/*
===============
Sys_SDL_GamepadGlyphFamily

The prompt glyph family: 0 generic, 1 Xbox, 2 PlayStation, 3 Nintendo,
4 Steam Deck. faceLabels receives the label printed on the south, east, west
and north buttons, as SDL reports it: 1 A, 2 B, 3 X, 4 Y, 5 cross, 6 circle,
7 square, 8 triangle, 0 unknown.
===============
*/
int Sys_SDL_GamepadGlyphFamily(int faceLabels[4]) {
	static const int xbox[4] = { 1, 2, 3, 4 }, playstation[4] = { 5, 6, 7, 8 }, nintendo[4] = { 2, 1, 4, 3 }, unknown[4] = { 0, 0, 0, 0 };
	int family = in_promptStyle.GetInteger();
	if (family == 0) {
		if (SDL3_IsSteamDeckPlatformProfile()) {
			family = 4;
		} else if (s_sdlGamepad != NULL) {
			switch (SDL_GetGamepadType(s_sdlGamepad)) {
				case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: family = 1; break;
				case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: family = 2; break;
				case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
				case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: family = 3; break;
				default: family = 5; break;
			}
		} else {
			family = 5;
		}
		// The printed labels, which the forced families below assume.
		if (family != 4 && family != 5 && s_sdlGamepad != NULL) {
			static const SDL_GamepadButton positions[4] = { SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST,
				SDL_GAMEPAD_BUTTON_NORTH };
			bool known = true;
			for (int i = 0; i < 4; ++i) {
				faceLabels[i] = SDL3_FaceLabel(SDL_GetGamepadButtonLabel(s_sdlGamepad, positions[i]));
				known = known && faceLabels[i] != 0;
			}
			if (known) {
				return family;
			}
		}
	}
	const int *labels = family == 2 ? playstation : family == 3 ? nintendo : family == 1 || family == 4 ? xbox : unknown;
	for (int i = 0; i < 4; ++i) {
		faceLabels[i] = labels[i];
	}
	return family == 5 ? 0 : family;
}

static int SDL3_DetectSteamDeckFrameCap(void) {
	const int configuredCap = com_steamDeckFrameCap.GetInteger();
	if (configuredCap > 0) {
		return idMath::ClampInt(1, 1000, configuredCap);
	}

	int detectedRefresh = 60;
	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
	SDL_DisplayID display = selectedDisplay.id;
	if (display == 0) {
		display = SDL_GetPrimaryDisplay();
	}

	if (display != 0) {
		const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(display);
		if (desktopMode != NULL && desktopMode->refresh_rate > 1.0f) {
			detectedRefresh = static_cast<int>(desktopMode->refresh_rate + 0.5f);
		}
	}

	return idMath::ClampInt(40, 90, detectedRefresh);
}

static void SDL3_ApplySteamDeckPerformanceDefaults(void) {
	static const int OPENQ4_GLOBAL_DEFAULT_MAXFPS = 240;

	if (!SDL3_IsSteamDeckPlatformProfile() || !com_steamDeckAutoFrameCap.GetBool()) {
		return;
	}

	const int currentMaxFps = com_maxfps.GetInteger();
	if (currentMaxFps != OPENQ4_GLOBAL_DEFAULT_MAXFPS) {
		common->Printf("Steam Deck performance defaults: preserving configured com_maxfps %d.\n", currentMaxFps);
		return;
	}

	const int deckFrameCap = SDL3_DetectSteamDeckFrameCap();
	com_maxfps.SetInteger(deckFrameCap);
	common->Printf("Steam Deck performance defaults: setting com_maxfps to %d.\n", deckFrameCap);
}

struct sdl3WindowBorders_t {
	int top;
	int left;
	int bottom;
	int right;
};

static int SDL3_SaturateWindowCoordinate(int64_t value) {
	if (value <= static_cast<int64_t>(idMath::INT_MIN)) {
		return idMath::INT_MIN;
	}
	if (value >= static_cast<int64_t>(idMath::INT_MAX)) {
		return idMath::INT_MAX;
	}
	return static_cast<int>(value);
}

static sdl3WindowBorders_t SDL3_GetWindowBorders(void) {
	sdl3WindowBorders_t borders = { 0, 0, 0, 0 };
	if (s_sdlWindow == NULL) {
		return borders;
	}
	if ((SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_BORDERLESS) != 0) {
		return borders;
	}

	bool haveBorders = SDL_GetWindowBordersSize(
		s_sdlWindow, &borders.top, &borders.left, &borders.bottom, &borders.right);
#if defined(OPENQ4_SDL3_DARWIN_HOST)
	if (!haveBorders) {
		haveBorders = Sys_SDL_GetNativeWindowBorders(
			s_sdlWindow, &borders.top, &borders.left, &borders.bottom, &borders.right);
		if (haveBorders) {
			SDL_ClearError();
		}
	}
#endif
	(void)haveBorders;

	// A backend that cannot report decorations is required by SDL to return
	// zeroes. Also reject negative or implausibly large values before any frame
	// arithmetic, since these dimensions come from the window server.
	borders.top = idMath::ClampInt(0, 16384, borders.top);
	borders.left = idMath::ClampInt(0, 16384, borders.left);
	borders.bottom = idMath::ClampInt(0, 16384, borders.bottom);
	borders.right = idMath::ClampInt(0, 16384, borders.right);
	return borders;
}

static void SDL3_ClientOriginToFrameOrigin(int clientX, int clientY, int &frameX, int &frameY) {
	const sdl3WindowBorders_t borders = SDL3_GetWindowBorders();
	frameX = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(clientX) - borders.left);
	frameY = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(clientY) - borders.top);
}

static void SDL3_FrameOriginToClientOrigin(int frameX, int frameY, int &clientX, int &clientY) {
	const sdl3WindowBorders_t borders = SDL3_GetWindowBorders();
	clientX = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(frameX) + borders.left);
	clientY = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(frameY) + borders.top);
}

static bool SDL3_GetDisplayWindowedPlacementBounds(SDL_DisplayID display, SDL_Rect &bounds) {
	if (display != 0 && SDL_GetDisplayUsableBounds(display, &bounds)) {
		return true;
	}
	if (display != 0 && SDL_GetDisplayBounds(display, &bounds)) {
		return true;
	}
	return false;
}

static bool SDL3_GetVirtualDisplayBounds(SDL_Rect &bounds) {
	int displayCount = 0;
	SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);
	if (displays == NULL || displayCount <= 0) {
		if (displays != NULL) {
			SDL_free(displays);
		}
		return false;
	}

	bool hasBounds = false;
	for (int i = 0; i < displayCount; ++i) {
		SDL_Rect displayBounds;
		if (!SDL_GetDisplayBounds(displays[i], &displayBounds)) {
			continue;
		}

		if (!hasBounds) {
			bounds = displayBounds;
			hasBounds = true;
			continue;
		}

		const int left = (displayBounds.x < bounds.x) ? displayBounds.x : bounds.x;
		const int top = (displayBounds.y < bounds.y) ? displayBounds.y : bounds.y;
		const int right = ((displayBounds.x + displayBounds.w) > (bounds.x + bounds.w)) ? (displayBounds.x + displayBounds.w) : (bounds.x + bounds.w);
		const int bottom = ((displayBounds.y + displayBounds.h) > (bounds.y + bounds.h)) ? (displayBounds.y + displayBounds.h) : (bounds.y + bounds.h);

		bounds.x = left;
		bounds.y = top;
		bounds.w = right - left;
		bounds.h = bottom - top;
	}

	SDL_free(displays);
	return hasBounds;
}

static bool SDL3_RectsOverlap(const SDL_Rect &a, const SDL_Rect &b) {
	const int64_t aRight = static_cast<int64_t>(a.x) + a.w;
	const int64_t aBottom = static_cast<int64_t>(a.y) + a.h;
	const int64_t bRight = static_cast<int64_t>(b.x) + b.w;
	const int64_t bBottom = static_cast<int64_t>(b.y) + b.h;
	const int64_t overlapLeft = (a.x > b.x) ? a.x : b.x;
	const int64_t overlapTop = (a.y > b.y) ? a.y : b.y;
	const int64_t overlapRight = (aRight < bRight) ? aRight : bRight;
	const int64_t overlapBottom = (aBottom < bBottom) ? aBottom : bBottom;
	return overlapRight > overlapLeft && overlapBottom > overlapTop;
}

static bool SDL3_WindowRectIntersectsAnyDisplay(int frameX, int frameY, int clientWidth, int clientHeight) {
	if (clientWidth <= 0 || clientHeight <= 0) {
		return false;
	}

	const sdl3WindowBorders_t borders = SDL3_GetWindowBorders();
	SDL_Rect windowRect;
	windowRect.x = frameX;
	windowRect.y = frameY;
	windowRect.w = SDL3_SaturateWindowCoordinate(
		static_cast<int64_t>(clientWidth) + borders.left + borders.right);
	windowRect.h = SDL3_SaturateWindowCoordinate(
		static_cast<int64_t>(clientHeight) + borders.top + borders.bottom);

	int displayCount = 0;
	SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);
	if (displays == NULL || displayCount <= 0) {
		if (displays != NULL) {
			SDL_free(displays);
		}
		return false;
	}

	bool intersects = false;
	for (int i = 0; i < displayCount; ++i) {
		SDL_Rect displayBounds;
		if (SDL_GetDisplayBounds(displays[i], &displayBounds) && SDL3_RectsOverlap(windowRect, displayBounds)) {
			intersects = true;
			break;
		}
	}

	SDL_free(displays);
	return intersects;
}

static int SDL3_ClampWindowDimension(int value, int minValue, int maxValue) {
	if (maxValue <= 0) {
		return 1;
	}
	const int effectiveMin = (minValue > maxValue) ? maxValue : minValue;
	return idMath::ClampInt(effectiveMin, maxValue, value);
}

static void SDL3_ConstrainWindowRectToBounds(int &frameX, int &frameY, int &clientWidth, int &clientHeight, const SDL_Rect &bounds, bool recenterIfOutside) {
	const sdl3WindowBorders_t borders = SDL3_GetWindowBorders();
	const int64_t availableClientWidth = static_cast<int64_t>(bounds.w) - borders.left - borders.right;
	const int64_t availableClientHeight = static_cast<int64_t>(bounds.h) - borders.top - borders.bottom;
	const int maxClientWidth = availableClientWidth > 1 ? static_cast<int>(availableClientWidth) : 1;
	const int maxClientHeight = availableClientHeight > 1 ? static_cast<int>(availableClientHeight) : 1;
	clientWidth = SDL3_ClampWindowDimension(clientWidth, 320, maxClientWidth);
	clientHeight = SDL3_ClampWindowDimension(clientHeight, 240, maxClientHeight);

	const int64_t frameWidth = static_cast<int64_t>(clientWidth) + borders.left + borders.right;
	const int64_t frameHeight = static_cast<int64_t>(clientHeight) + borders.top + borders.bottom;
	const int maxX = SDL3_SaturateWindowCoordinate(
		static_cast<int64_t>(bounds.x) + bounds.w - frameWidth);
	const int maxY = SDL3_SaturateWindowCoordinate(
		static_cast<int64_t>(bounds.y) + bounds.h - frameHeight);

	if (maxX < bounds.x) {
		frameX = bounds.x;
	} else {
		if (recenterIfOutside && (frameX < bounds.x || frameX > maxX)) {
			frameX = SDL3_SaturateWindowCoordinate(
				static_cast<int64_t>(bounds.x) + (static_cast<int64_t>(bounds.w) - frameWidth) / 2);
		}
		frameX = idMath::ClampInt(bounds.x, maxX, frameX);
	}

	if (maxY < bounds.y) {
		frameY = bounds.y;
	} else {
		if (recenterIfOutside && (frameY < bounds.y || frameY > maxY)) {
			frameY = SDL3_SaturateWindowCoordinate(
				static_cast<int64_t>(bounds.y) + (static_cast<int64_t>(bounds.h) - frameHeight) / 2);
		}
		frameY = idMath::ClampInt(bounds.y, maxY, frameY);
	}
}

static void SDL3_GetWindowPositionOnDisplay(SDL_DisplayID display, int width, int height, int &targetX, int &targetY) {
	targetX = win32.win_xpos.GetInteger();
	targetY = win32.win_ypos.GetInteger();

	if (display == 0) {
		return;
	}

	SDL_Rect bounds;
	if (!SDL_GetDisplayBounds(display, &bounds)) {
		return;
	}

	if (r_screen.GetInteger() >= 0) {
		const int maxX = bounds.x + bounds.w - width;
		const int maxY = bounds.y + bounds.h - height;

		if (maxX < bounds.x) {
			targetX = bounds.x;
		} else {
			targetX = idMath::ClampInt(bounds.x, maxX, targetX);
		}

		if (maxY < bounds.y) {
			targetY = bounds.y;
		} else {
			targetY = idMath::ClampInt(bounds.y, maxY, targetY);
		}
	}
}

// Since SDL 3.4.18, SDL_SetWindowBordered fails on video drivers without border
// control (Android, KMSDRM, offscreen, dummy) even when nothing would change.
// Ask SDL only for a real change, as earlier releases effectively did.
static bool SDL3_SetWindowBorderedCompat(bool bordered) {
	const bool borderless = (SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_BORDERLESS) != 0;
	return bordered != borderless || SDL_SetWindowBordered(s_sdlWindow, bordered);
}

static bool SDL3_SetWindowPositionCompat(int frameX, int frameY, SDL_DisplayID display, bool centerOnWayland, const char *description) {
	if (!s_sdlWindow) {
		return false;
	}

	if (SDL3_IsNativeWaylandVideoDriver()) {
		if (!centerOnWayland || display == 0) {
			return true;
		}

		const int centered = SDL_WINDOWPOS_CENTERED_DISPLAY(display);
		if (!SDL_SetWindowPosition(s_sdlWindow, centered, centered)) {
			common->DPrintf("SDL3: native Wayland could not apply %s display placement: %s\n",
				description != NULL ? description : "window", SDL_GetError());
			return false;
		}
		return true;
	}

	int clientX = frameX;
	int clientY = frameY;
	SDL3_FrameOriginToClientOrigin(frameX, frameY, clientX, clientY);
	if (!SDL_SetWindowPosition(s_sdlWindow, clientX, clientY)) {
		common->Printf("SDL3: failed to %s: %s\n",
			description != NULL ? description : "move window", SDL_GetError());
		return false;
	}

	return true;
}

// windowMinimizeTest (cheat): minimize the game window as leaving full screen
// does, so the frame cap of a window that shows nothing (HF-07) can be
// measured without input. The window stays minimized until it is restored.
static void SDL3_WindowMinimizeTest_f(const idCmdArgs &args) {
	(void)args;
	if (s_sdlWindow == NULL) {
		common->Printf("windowMinimizeTest: no game window\n");
		return;
	}
	if (!SDL_MinimizeWindow(s_sdlWindow)) {
		common->Printf("windowMinimizeTest: %s\n", SDL_GetError());
		return;
	}
	(void)SDL_SyncWindow(s_sdlWindow);
	common->Printf("windowMinimizeTest: minimized=%d shown=%d\n",
		(SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_MINIMIZED) != 0 ? 1 : 0,
		Sys_SDL_IsGameWindowShown() ? 1 : 0);
}

// Explicit, one-shot development request through the engine's own window.
// A successful request is not proof of focus: the compositor may refuse it,
// and pacing qualification must independently observe the whole interval.
static void SDL3_WindowFocusTest_f(const idCmdArgs &args) {
	const bool reportOnly = args.Argc() == 2 && strcmp(args.Argv(1), "report") == 0;
	if ((!reportOnly && args.Argc() != 1) || s_sdlWindow == NULL) {
		common->Printf("windowFocusTest: requires an existing visible windowed game window\n");
		return;
	}
	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	if ((flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN)) != 0) {
		common->Printf("windowFocusTest: hidden, minimized or fullscreen window refused\n");
		return;
	}
	// Bind external observations to the render window, not another window in
	// the same process (such as the engine console). No native focus API is used.
	void *nativeWindow = NULL;
#if !defined(OPENQ4_SDL3_POSIX_HOST)
	nativeWindow = win32.hWnd;
#endif
	common->Printf("windowFocusTest: nativeWindow=%p\n", nativeWindow);
	if (reportOnly) return;
	const bool requested = SDL_RaiseWindow(s_sdlWindow);
	common->Printf("windowFocusTest: requestAccepted=%d focused=%d\n", requested ? 1 : 0,
		(SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_INPUT_FOCUS) != 0 ? 1 : 0);
	if (!requested) common->Printf("windowFocusTest: %s\n", SDL_GetError());
}

// Pushes the event an operating system sends under memory pressure (Android, iOS)
// through SDL's queue and event watchers, so the response is testable anywhere.
// An optional Android onTrimMemory level is recorded first, as the activity does.
static void SDL3_TestLowMemoryNotice_f(const idCmdArgs &args) {
	if (args.Argc() > 1) {
		SDL3_ReportTrimMemoryLevel(atoi(args.Argv(1)));
	}
	SDL_Event event;
	SDL_zero(event);
	event.type = SDL_EVENT_LOW_MEMORY;
	event.common.timestamp = SDL_GetTicksNS();
	if (!SDL_PushEvent(&event)) {
		common->Printf("testLowMemoryNotice: %s\n", SDL_GetError());
		return;
	}
	common->Printf("testLowMemoryNotice: low-memory event pushed\n");
}

static void SDL3_ListDisplays_f(const idCmdArgs &args) {
	(void)args;
	SDL3_PrintDisplayList();

	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
	const char *name = selectedDisplay.id ? SDL_GetDisplayName(selectedDisplay.id) : NULL;
	if (name == NULL || name[0] == '\0') {
		name = "<unnamed>";
	}

	common->Printf("SDL3: r_screen = %d, selected display = %d (%s)\n",
		r_screen.GetInteger(),
		selectedDisplay.index,
		name);
}

static void SDL3_ListDisplayModes_f(const idCmdArgs &args) {
	sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(true);

	if (args.Argc() > 1 && idStr::IsNumeric(args.Argv(1))) {
		const int requestedIndex = atoi(args.Argv(1));
		int displayCount = 0;
		SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);
		if (displays != NULL && requestedIndex >= 0 && requestedIndex < displayCount) {
			selectedDisplay.id = displays[requestedIndex];
			selectedDisplay.index = requestedIndex;
		}
		if (displays != NULL) {
			SDL_free(displays);
		}
	}

	SDL_DisplayID display = selectedDisplay.id;
	if (display == 0) {
		display = SDL_GetPrimaryDisplay();
		selectedDisplay.index = -1;
	}

	if (display == 0) {
		common->Printf("SDL3: no valid display found for mode listing.\n");
		return;
	}

	const char *name = SDL_GetDisplayName(display);
	if (name == NULL || name[0] == '\0') {
		name = "<unnamed>";
	}

	int modeCount = 0;
	SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display, &modeCount);
	if (modes == NULL || modeCount <= 0) {
		common->Printf("SDL3: no fullscreen modes reported for display %d (%s): %s\n",
			selectedDisplay.index, name, SDL_GetError());
		if (modes != NULL) {
			SDL_free(modes);
		}
		return;
	}

	const float contentScale = SDL_GetDisplayContentScale(display);
	common->Printf("SDL3: fullscreen modes for display %d (%s, contentScale %.2f):\n",
		selectedDisplay.index,
		name,
		contentScale);
	for (int i = 0; i < modeCount; ++i) {
		const SDL_DisplayMode *mode = modes[i];
		if (mode == NULL || mode->w <= 0 || mode->h <= 0) {
			continue;
		}
		char modeText[96];
		SDL3_FormatDisplayMode(mode, modeText, sizeof(modeText));
		common->Printf("  [%d] %s\n", i, modeText);
	}

	SDL_free(modes);
}

static float SDL3_FindNearestCommonAspectRatio(int width, int height) {
	if (width <= 0 || height <= 0) {
		return 0.0f;
	}

	static const float commonAspectRatios[] = {
		5.0f / 4.0f,
		4.0f / 3.0f,
		3.0f / 2.0f,
		16.0f / 10.0f,
		16.0f / 9.0f,
		21.0f / 9.0f,
		32.0f / 9.0f
	};

	const float currentAspect = static_cast<float>(width) / static_cast<float>(height);
	float nearestAspect = commonAspectRatios[0];
	float nearestDelta = fabsf(currentAspect - nearestAspect);

	for (int i = 1; i < static_cast<int>(sizeof(commonAspectRatios) / sizeof(commonAspectRatios[0])); ++i) {
		const float candidate = commonAspectRatios[i];
		const float delta = fabsf(currentAspect - candidate);
		if (delta < nearestDelta) {
			nearestDelta = delta;
			nearestAspect = candidate;
		}
	}

	return nearestAspect;
}

static void SDL3_DisableWindowAspectSnap(void) {
	if (!s_windowAspectSnapActive) {
		return;
	}

	if (s_sdlWindow && !SDL_SetWindowAspectRatio(s_sdlWindow, 0.0f, 0.0f)) {
		common->Printf("SDL3: failed to clear aspect ratio lock: %s\n", SDL_GetError());
	}

	s_windowAspectSnapActive = false;
	s_windowAspectSnapRatio = 0.0f;
}

static void SDL3_EnableWindowAspectSnapFromCurrentSize(void) {
	if (!s_sdlWindow || win32.cdsFullscreen || r_borderless.GetBool()) {
		return;
	}

	int width = 0;
	int height = 0;
	if (!SDL_GetWindowSize(s_sdlWindow, &width, &height) || width <= 0 || height <= 0) {
		return;
	}

	const float targetAspect = SDL3_FindNearestCommonAspectRatio(width, height);
	if (targetAspect <= 0.0f) {
		return;
	}

	if (s_windowAspectSnapActive && fabsf(s_windowAspectSnapRatio - targetAspect) < 0.0005f) {
		return;
	}

	if (!SDL_SetWindowAspectRatio(s_sdlWindow, targetAspect, targetAspect)) {
		common->Printf("SDL3: failed to set aspect ratio lock: %s\n", SDL_GetError());
		return;
	}

	s_windowAspectSnapActive = true;
	s_windowAspectSnapRatio = targetAspect;
}

static void SDL3_UpdateWindowAspectSnap(bool sawResizeEvent) {
	if (!s_sdlWindow || win32.cdsFullscreen || r_borderless.GetBool()) {
		SDL3_DisableWindowAspectSnap();
		return;
	}

	const bool shiftDown = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;
	if (!shiftDown) {
		SDL3_DisableWindowAspectSnap();
		return;
	}

	if (sawResizeEvent) {
		SDL3_EnableWindowAspectSnapFromCurrentSize();
	}
}

static SDL_DisplayID SDL3_ResolveViewportDisplay(void) {
	if (r_screen.GetInteger() < 0) {
		const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
		if (primaryDisplay != 0) {
			return primaryDisplay;
		}
	}

	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
	if (r_screen.GetInteger() >= 0 && selectedDisplay.id != 0) {
		return selectedDisplay.id;
	}

	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
	if (primaryDisplay != 0) {
		return primaryDisplay;
	}

	return selectedDisplay.id;
}

static int SDL3_ClampViewportPixel(double value, int minValue, int maxValue) {
	if (!std::isfinite(value) || value <= static_cast<double>(minValue)) {
		return minValue;
	}
	if (value >= static_cast<double>(maxValue)) {
		return maxValue;
	}
	return static_cast<int>(value);
}

// HDR state of the window's display, for HDR display output (VK-08). SDL
// publishes it as window properties and announces every change. The renderer
// polls this snapshot from its own thread using an even/odd seqlock (even =
// stable, odd = update in progress), so SDL is only asked on the main thread
// and readers always observe a consistent triple.
static std::atomic<unsigned int> s_displayHDRGeneration{ 2 };
static std::atomic<bool> s_displayHDREnabled{ false };
static std::atomic<float> s_displayHDRWhiteLevel{ 1.0f };
static std::atomic<float> s_displayHDRHeadroom{ 1.0f };

static void SDL3_RefreshDisplayHDRState( void ) {
	bool enabled = false;
	float whiteLevel = 1.0f, headroom = 1.0f;
	if (s_sdlWindow) {
		const SDL_PropertiesID properties = SDL_GetWindowProperties(s_sdlWindow);
		if (properties) {
			enabled = SDL_GetBooleanProperty(properties, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
			whiteLevel = SDL_GetFloatProperty(properties, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f);
			headroom = SDL_GetFloatProperty(properties, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
		}
	}
	if (!std::isfinite(whiteLevel) || whiteLevel <= 0.0f) whiteLevel = 1.0f;
	if (!std::isfinite(headroom) || headroom < 1.0f) headroom = 1.0f;
	if (enabled == s_displayHDREnabled.load(std::memory_order_relaxed) &&
			whiteLevel == s_displayHDRWhiteLevel.load(std::memory_order_relaxed) &&
			headroom == s_displayHDRHeadroom.load(std::memory_order_relaxed)) {
		return;
	}
	const unsigned int gen = s_displayHDRGeneration.load(std::memory_order_relaxed);
	const unsigned int nextEven = (gen + 2u == 0u) ? 2u : (gen + 2u);
	s_displayHDRGeneration.store(gen + 1u, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	s_displayHDREnabled.store(enabled, std::memory_order_relaxed);
	s_displayHDRWhiteLevel.store(whiteLevel, std::memory_order_relaxed);
	s_displayHDRHeadroom.store(headroom, std::memory_order_relaxed);
	s_displayHDRGeneration.store(nextEven, std::memory_order_release);
	common->Printf("SDL3: display HDR %s, SDR white %.0f nits, headroom %.2f\n",
		enabled ? "on" : "off", whiteLevel * 80.0f, headroom);
}

static bool SDL3_WindowServices_QueryDisplayHDRState(renderDisplayHDRState_t *outState) {
	if (!outState) return false;
	unsigned int generation;
	for (;;) {
		generation = s_displayHDRGeneration.load(std::memory_order_acquire);
		if ((generation & 1u) != 0u) {
			continue;
		}
		outState->hdrEnabled = s_displayHDREnabled.load(std::memory_order_relaxed);
		outState->sdrWhiteLevel = s_displayHDRWhiteLevel.load(std::memory_order_relaxed);
		outState->hdrHeadroom = s_displayHDRHeadroom.load(std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_acquire);
		if (generation == s_displayHDRGeneration.load(std::memory_order_relaxed)) {
			break;
		}
	}
	outState->generation = generation;
	return true;
}

// The window's safe area (SDL_GetWindowSafeArea, in window coordinates) as
// framebuffer-pixel insets. Desktop windows report the whole window: no inset.
static void SDL3_RefreshSafeArea( void ) {
	engineWindowState.safeAreaLeft = engineWindowState.safeAreaTop = 0;
	engineWindowState.safeAreaRight = engineWindowState.safeAreaBottom = 0;
	int width = 0, height = 0, pixelWidth = 0, pixelHeight = 0;
	SDL_Rect safe;
	if (!s_sdlWindow || !SDL_GetWindowSize(s_sdlWindow, &width, &height) || !SDL_GetWindowSizeInPixels(s_sdlWindow, &pixelWidth, &pixelHeight) ||
		width <= 0 || height <= 0 || pixelWidth <= 0 || pixelHeight <= 0 || !SDL_GetWindowSafeArea(s_sdlWindow, &safe) || safe.w <= 0 || safe.h <= 0) {
		return;
	}
	const double scaleX = static_cast<double>(pixelWidth) / width, scaleY = static_cast<double>(pixelHeight) / height;
	// Round each inset outward so the safe area never reaches into the unsafe edge.
	engineWindowState.safeAreaLeft = SDL3_ClampViewportPixel(std::ceil(safe.x * scaleX), 0, pixelWidth);
	engineWindowState.safeAreaTop = SDL3_ClampViewportPixel(std::ceil(safe.y * scaleY), 0, pixelHeight);
	engineWindowState.safeAreaRight = SDL3_ClampViewportPixel(pixelWidth - std::floor((static_cast<double>(safe.x) + safe.w) * scaleX), 0, pixelWidth);
	engineWindowState.safeAreaBottom = SDL3_ClampViewportPixel(pixelHeight - std::floor((static_cast<double>(safe.y) + safe.h) * scaleY), 0, pixelHeight);
}

static void SDL3_SetUIViewport( int x, int y, int width, int height ) {
	engineWindowState.uiViewportX = x;
	engineWindowState.uiViewportY = y;
	engineWindowState.uiViewportWidth = width;
	engineWindowState.uiViewportHeight = height;
	SDL3_RefreshSafeArea();
#ifndef OPENQ4_RENDERER_MODULE_ONLY
	// mirrored for the statically linked renderer; module renderers poll
	// this state through the window services each present
	glConfig.uiViewportX = x;
	glConfig.uiViewportY = y;
	glConfig.uiViewportWidth = width;
	glConfig.uiViewportHeight = height;
#endif
}

static void SDL3_SetVidSize( int width, int height ) {
	engineWindowState.vidWidth = width;
	engineWindowState.vidHeight = height;
#ifndef OPENQ4_RENDERER_MODULE_ONLY
	glConfig.vidWidth = width;
	glConfig.vidHeight = height;
#endif
}

static void SDL3_SetFullscreenState( bool fullscreen ) {
	engineWindowState.isFullscreen = fullscreen;
#ifndef OPENQ4_RENDERER_MODULE_ONLY
	glConfig.isFullscreen = fullscreen;
#endif
}

static void SDL3_UpdateDisplayViewport(SDL_DisplayID display, int windowX, int windowY, int windowWidth, int windowHeight, int pixelWidth, int pixelHeight) {
	int uiX = 0;
	int uiY = 0;
	int uiWidth = pixelWidth;
	int uiHeight = pixelHeight;

	if (windowWidth > 0 && windowHeight > 0 && pixelWidth > 0 && pixelHeight > 0 && display != 0) {
		SDL_Rect displayBounds;
		if (SDL_GetDisplayBounds(display, &displayBounds)) {
			const int64_t windowLeft = static_cast<int64_t>(windowX);
			const int64_t windowTop = static_cast<int64_t>(windowY);
			const int64_t windowRight = windowLeft + static_cast<int64_t>(windowWidth);
			const int64_t windowBottom = windowTop + static_cast<int64_t>(windowHeight);
			const int64_t displayLeft = static_cast<int64_t>(displayBounds.x);
			const int64_t displayTop = static_cast<int64_t>(displayBounds.y);
			const int64_t displayRight = displayLeft + static_cast<int64_t>(displayBounds.w);
			const int64_t displayBottom = displayTop + static_cast<int64_t>(displayBounds.h);

			const int64_t overlapLeft = (windowLeft > displayLeft) ? windowLeft : displayLeft;
			const int64_t overlapTop = (windowTop > displayTop) ? windowTop : displayTop;
			const int64_t overlapRight = (windowRight < displayRight) ? windowRight : displayRight;
			const int64_t overlapBottom = (windowBottom < displayBottom) ? windowBottom : displayBottom;

			if (overlapRight > overlapLeft && overlapBottom > overlapTop) {
				const double pixelScaleX = static_cast<double>(pixelWidth) / static_cast<double>(windowWidth);
				const double pixelScaleY = static_cast<double>(pixelHeight) / static_cast<double>(windowHeight);
				const double localLeft = static_cast<double>(overlapLeft - windowLeft);
				const double localTop = static_cast<double>(overlapTop - windowTop);
				const double localRight = static_cast<double>(overlapRight - windowLeft);
				const double localBottom = static_cast<double>(overlapBottom - windowTop);

				int pixelLeft = SDL3_ClampViewportPixel(std::floor(localLeft * pixelScaleX), 0, pixelWidth);
				int pixelTop = SDL3_ClampViewportPixel(std::floor(localTop * pixelScaleY), 0, pixelHeight);
				int pixelRight = SDL3_ClampViewportPixel(std::ceil(localRight * pixelScaleX), pixelLeft, pixelWidth);
				int pixelBottom = SDL3_ClampViewportPixel(std::ceil(localBottom * pixelScaleY), pixelTop, pixelHeight);

				pixelLeft = idMath::ClampInt(0, pixelWidth, pixelLeft);
				pixelTop = idMath::ClampInt(0, pixelHeight, pixelTop);
				pixelRight = idMath::ClampInt(pixelLeft, pixelWidth, pixelRight);
				pixelBottom = idMath::ClampInt(pixelTop, pixelHeight, pixelBottom);

				const int viewportWidth = pixelRight - pixelLeft;
				const int viewportHeight = pixelBottom - pixelTop;
				if (viewportWidth > 0 && viewportHeight > 0) {
					uiX = pixelLeft;
					uiY = pixelTop;
					uiWidth = viewportWidth;
					uiHeight = viewportHeight;
				}
			}
		}
	}

	SDL3_SetUIViewport( uiX, uiY, uiWidth, uiHeight );
}

static void SDL3_UpdateFullWindowViewport(int pixelWidth, int pixelHeight) {
	SDL3_SetUIViewport( 0, 0, pixelWidth, pixelHeight );
}

static void SDL3_RecordWindowedPlacement(int x, int y, int width, int height) {
	if (Sys_WindowPlacementLeaseActive() || width <= 0 || height <= 0) {
		return;
	}

	s_windowedPlacement.x = x;
	s_windowedPlacement.y = y;
	s_windowedPlacement.width = width;
	s_windowedPlacement.height = height;
	s_windowedPlacement.valid = true;
}

static void SDL3_SnapshotCurrentWindowedPlacement(void) {
	if (!s_sdlWindow || win32.cdsFullscreen || !SDL3_UseAbsoluteWindowPlacement()) {
		return;
	}
	const SDL_WindowFlags windowFlags = SDL_GetWindowFlags(s_sdlWindow);
	if ((windowFlags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS)) != 0) {
		// OS-initiated fullscreen (not tracked by win32.cdsFullscreen) must
		// never be recorded as a windowed placement.
		return;
	}

	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
	if (SDL_GetWindowPosition(s_sdlWindow, &x, &y) && SDL_GetWindowSize(s_sdlWindow, &width, &height)) {
		int frameX = x;
		int frameY = y;
		SDL3_ClientOriginToFrameOrigin(x, y, frameX, frameY);
		SDL3_RecordWindowedPlacement(frameX, frameY, width, height);
	}
}

struct sdl3AppliedWindowPlacement_t {
	SDL_Window *window = NULL;
	SDL_WindowFlags windowFlags = 0;
	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
	int pixelWidth = 0;
	int pixelHeight = 0;
	int screen = -1;
	float displayScale = 0.0f;
	unsigned long long displayTopologyGeneration = 0;
	bool canPersist = false;
	bool useAbsolute = false;
	bool valid = false;
};
static sdl3AppliedWindowPlacement_t s_appliedWindowPlacement;

static void SDL3_RefreshWindowPlacement(void) {
	if (!s_sdlWindow) {
		s_appliedWindowPlacement.valid = false;
		s_appliedWindowPlacement.window = NULL;
		return;
	}

	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
	int pixelWidth = 0;
	int pixelHeight = 0;
	const SDL_WindowFlags windowFlags = SDL_GetWindowFlags(s_sdlWindow);
	const bool windowIsHidden = (windowFlags & SDL_WINDOW_HIDDEN) != 0;
	// Check the actual SDL fullscreen flag as well as the engine's own
	// bookkeeping: OS-initiated transitions (macOS green traffic-light
	// button) never set win32.cdsFullscreen, and persisting the fullscreen
	// space's forced move/resize would corrupt the saved windowed placement.
	const bool windowIsFullscreen = (windowFlags & SDL_WINDOW_FULLSCREEN) != 0;
	const bool canPersistWindowedPlacement = !windowIsHidden && !windowIsFullscreen && !win32.cdsFullscreen && !s_screenParmTransitionActive && !Sys_WindowPlacementLeaseActive();
	const bool isWindowedResizable = (windowFlags & SDL_WINDOW_BORDERLESS) == 0;
	const bool useAbsolutePlacement = SDL3_UseAbsoluteWindowPlacement();

	const bool haveWindowPosition = SDL_GetWindowPosition(s_sdlWindow, &x, &y);
	const bool haveWindowSize = SDL_GetWindowSize(s_sdlWindow, &width, &height);
	if (!SDL_GetWindowSizeInPixels(s_sdlWindow, &pixelWidth, &pixelHeight)) {
		pixelWidth = width;
		pixelHeight = height;
	}
	const float rawDisplayScale = SDL_GetWindowDisplayScale(s_sdlWindow);
	const float uiDisplayScale = std::isfinite(rawDisplayScale) && rawDisplayScale > 0.0f ? rawDisplayScale : 1.0f;
	const int screenValue = r_screen.GetInteger();
	const unsigned long long displayTopologyGen = Sys_DisplayTopologyGeneration();

	if (s_appliedWindowPlacement.valid &&
		s_appliedWindowPlacement.window == s_sdlWindow &&
		s_appliedWindowPlacement.windowFlags == windowFlags &&
		s_appliedWindowPlacement.x == x &&
		s_appliedWindowPlacement.y == y &&
		s_appliedWindowPlacement.width == width &&
		s_appliedWindowPlacement.height == height &&
		s_appliedWindowPlacement.pixelWidth == pixelWidth &&
		s_appliedWindowPlacement.pixelHeight == pixelHeight &&
		s_appliedWindowPlacement.screen == screenValue &&
		s_appliedWindowPlacement.displayScale == uiDisplayScale &&
		s_appliedWindowPlacement.displayTopologyGeneration == displayTopologyGen &&
		s_appliedWindowPlacement.canPersist == canPersistWindowedPlacement &&
		s_appliedWindowPlacement.useAbsolute == useAbsolutePlacement) {
		return;
	}

	int frameX = x;
	int frameY = y;
	if (haveWindowPosition && useAbsolutePlacement) {
		SDL3_ClientOriginToFrameOrigin(x, y, frameX, frameY);
	}
	if (haveWindowPosition && canPersistWindowedPlacement && useAbsolutePlacement) {
		if (win32.win_xpos.GetInteger() != frameX) {
			win32.win_xpos.SetInteger(frameX);
		}
		if (win32.win_ypos.GetInteger() != frameY) {
			win32.win_ypos.SetInteger(frameY);
		}
		win32.win_xpos.ClearModified();
		win32.win_ypos.ClearModified();
	}

	if (haveWindowSize && canPersistWindowedPlacement) {
		if (isWindowedResizable && width > 0 && height > 0) {
			if (r_windowWidth.GetInteger() != width) {
				r_windowWidth.SetInteger(width);
			}
			if (r_windowHeight.GetInteger() != height) {
				r_windowHeight.SetInteger(height);
			}
			r_windowWidth.ClearModified();
			r_windowHeight.ClearModified();
		}
	}

	if (canPersistWindowedPlacement && isWindowedResizable && haveWindowPosition && haveWindowSize && useAbsolutePlacement) {
		SDL3_RecordWindowedPlacement(frameX, frameY, width, height);
	}

	if (pixelWidth > 0 && pixelHeight > 0) {
		SDL3_SetVidSize( pixelWidth, pixelHeight );
	}
	engineWindowState.displayScale = uiDisplayScale;
	engineWindowState.pixelDensityX = width > 0 && pixelWidth > 0 ? static_cast<float>(pixelWidth) / width : 1.0f;
	engineWindowState.pixelDensityY = height > 0 && pixelHeight > 0 ? static_cast<float>(pixelHeight) / height : 1.0f;

	if (useAbsolutePlacement) {
		SDL3_UpdateDisplayViewport(SDL3_ResolveViewportDisplay(), x, y, width, height, pixelWidth, pixelHeight);
	} else {
		SDL3_UpdateFullWindowViewport(pixelWidth, pixelHeight);
	}

	s_appliedWindowPlacement.window = s_sdlWindow;
	s_appliedWindowPlacement.windowFlags = windowFlags;
	s_appliedWindowPlacement.x = x;
	s_appliedWindowPlacement.y = y;
	s_appliedWindowPlacement.width = width;
	s_appliedWindowPlacement.height = height;
	s_appliedWindowPlacement.pixelWidth = pixelWidth;
	s_appliedWindowPlacement.pixelHeight = pixelHeight;
	s_appliedWindowPlacement.screen = screenValue;
	s_appliedWindowPlacement.displayScale = uiDisplayScale;
	s_appliedWindowPlacement.displayTopologyGeneration = displayTopologyGen;
	s_appliedWindowPlacement.canPersist = canPersistWindowedPlacement;
	s_appliedWindowPlacement.useAbsolute = useAbsolutePlacement;
	s_appliedWindowPlacement.valid = true;
}

static void SDL3_PrintWaylandWindowState(const char *description) {
	if (!s_sdlWindow || !SDL3_IsNativeWaylandVideoDriver()) {
		return;
	}

	int x = 0;
	int y = 0;
	int width = 0;
	int height = 0;
	int pixelWidth = 0;
	int pixelHeight = 0;
	const bool havePosition = SDL_GetWindowPosition(s_sdlWindow, &x, &y);
	const bool haveSize = SDL_GetWindowSize(s_sdlWindow, &width, &height);
	const bool havePixelSize = SDL_GetWindowSizeInPixels(s_sdlWindow, &pixelWidth, &pixelHeight);
	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	const float pixelDensity = SDL_GetWindowPixelDensity(s_sdlWindow);
	const float displayScale = SDL_GetWindowDisplayScale(s_sdlWindow);
	const SDL_DisplayID display = SDL_GetDisplayForWindow(s_sdlWindow);

	int displayIndex = -1;
	int displayCount = 0;
	SDL_DisplayID *displays = SDL_GetDisplays(&displayCount);
	if (displays != NULL) {
		displayIndex = SDL3_FindDisplayIndex(displays, displayCount, display);
		SDL_free(displays);
	}

	const char *displayName = (display != 0) ? SDL_GetDisplayName(display) : NULL;
	if (displayName == NULL || displayName[0] == '\0') {
		displayName = "<unknown>";
	}

	common->Printf(
		"SDL3: native Wayland window state after %s: pos=%s%d,%d size=%s%dx%d pixels=%s%dx%d pixelDensity=%.2f displayScale=%.2f fullscreen=%s display=%d (%s)\n",
		description != NULL ? description : "screen change",
		havePosition ? "" : "<unreported> ",
		x,
		y,
		haveSize ? "" : "<unreported> ",
		width,
		height,
		havePixelSize ? "" : "<unreported> ",
		pixelWidth,
		pixelHeight,
		pixelDensity,
		displayScale,
		(flags & SDL_WINDOW_FULLSCREEN) != 0 ? "yes" : "no",
		displayIndex,
		displayName);
}

#if defined(OPENQ4_SDL3_DARWIN_HOST)
/*
===============
SDL3_FindExactPixelFullscreenMode

Selects the fullscreen mode whose PIXEL dimensions (w/h scaled by
pixel_density) exactly match the requested size. SDL_DisplayMode w/h are in
points, so on Retina displays the native pixel resolutions only appear as
high-density modes that point-based matching would misinterpret (a
1920x1080-point 2x mode is 3840x2160 pixels).
===============
*/
static bool SDL3_FindExactPixelFullscreenMode(SDL_DisplayID display, int pixelWidth, int pixelHeight, float requestedRefresh, SDL_DisplayMode &outMode) {
	int modeCount = 0;
	SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display, &modeCount);
	if (modes == NULL) {
		return false;
	}

	bool found = false;
	float bestScore = 0.0f;
	for (int i = 0; i < modeCount; ++i) {
		const SDL_DisplayMode *candidate = modes[i];
		if (candidate == NULL) {
			continue;
		}
		const float density = candidate->pixel_density > 0.0f ? candidate->pixel_density : 1.0f;
		const int candidatePixelWidth = (int)(candidate->w * density + 0.5f);
		const int candidatePixelHeight = (int)(candidate->h * density + 0.5f);
		if (candidatePixelWidth != pixelWidth || candidatePixelHeight != pixelHeight) {
			continue;
		}
		// Nearest refresh to the request. Legacy calls this only for a nonzero
		// rate its whole-hertz bucket lacks; Auto is decided by the shared rule.
		const float score = -fabsf(candidate->refresh_rate - requestedRefresh);
		if (!found || score > bestScore) {
			found = true;
			bestScore = score;
			outMode = *candidate;
		}
	}
	SDL_free(modes);
	return found;
}
#endif

static bool SDL3_LeaveFullscreenAndRestoreDesktopMode(void) {
	if (!s_sdlWindow) {
		return true;
	}

	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	if ((flags & SDL_WINDOW_FULLSCREEN) == 0) {
		return true;
	}

	if (!SDL_SetWindowFullscreenMode(s_sdlWindow, NULL)) {
		common->Printf("SDL3: failed to set desktop fullscreen mode before exit: %s\n", SDL_GetError());
	}

	if (!SDL_SetWindowFullscreen(s_sdlWindow, false)) {
		common->Printf("SDL3: failed to leave fullscreen: %s\n", SDL_GetError());
		return false;
	}

	if (!SDL_SyncWindow(s_sdlWindow)) {
		common->Printf("SDL3: failed to synchronize window after leaving fullscreen: %s\n", SDL_GetError());
	}

	return true;
}

static void SDL3_SyncWindowAfterScreenChange(const char *description) {
	if (!s_sdlWindow) {
		return;
	}

	if (!SDL_SyncWindow(s_sdlWindow)) {
		common->DPrintf("SDL3: failed to synchronize window after %s: %s\n",
			description != NULL ? description : "screen change",
			SDL_GetError());
	}
}

/*
===============
Sys_SDL_EmergencyReleaseGameWindow

Called from the fatal-error console path before it shows the error window.
A fatal error can arrive with the game window still in (exclusive)
fullscreen; without releasing it the user sees a frozen fullscreen frame
instead of the error text. Main-thread callers only.
===============
*/
void Sys_SDL_EmergencyReleaseGameWindow(void) {
	if (!s_sdlWindow) {
		return;
	}
#if defined(__ANDROID__)
	// Hiding the game does not release SDL's single Android window slot.
	// Retire its published native handle before the fatal console replaces it.
	SDL_StopTextInput(s_sdlWindow);
	SDL_GL_MakeCurrent(s_sdlWindow, NULL);
	SDL3_RetireNativeWindowPublication();
	SDL_DestroyWindow(s_sdlWindow);
	s_sdlWindow = NULL;
#else
	(void)SDL3_LeaveFullscreenAndRestoreDesktopMode();
	SDL_HideWindow(s_sdlWindow);
#endif
}

#if defined(_WIN32)
static void SDL3_MinimizeOnFullscreenFocusLoss(void) {
	// The same rule as SDL's own: unset or "auto", only an exclusive mode
	// minimizes, so the desktop's display mode comes back. Desktop-resolution
	// fullscreen is an ordinary, non-topmost window that Alt+Tab and the
	// Snipping Tool already draw over; minimizing it only made switching away
	// slow (the swapchain shrinks to nothing and is rebuilt on return). An
	// explicit hint value applies to either kind.
	if (!s_sdlWindow) {
		return;
	}

	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	if ((flags & SDL_WINDOW_FULLSCREEN) == 0) {
		return;
	}

	const char *hint = SDL_GetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS);
	if (!hint || !*hint || SDL_strcasecmp(hint, "auto") == 0) {
		if (SDL_GetWindowFullscreenMode(s_sdlWindow) == NULL) {
			return;
		}
	} else if (!SDL_GetHintBoolean(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, false)) {
		return;
	}

	if (!SDL_MinimizeWindow(s_sdlWindow)) {
		common->DPrintf("SDL3: failed to minimize fullscreen window on focus loss: %s\n", SDL_GetError());
	}
}
#endif

// The SYSTEM page's exclusive rule, defined with the strict window service.
static bool SDL3_StrictFullscreenMode(SDL_DisplayID display, int width, int height, int refresh, SDL_DisplayMode &selected);

void Sys_SDL_KeepWindowResponsive(void);
static void *SDL3_NativeWindowForSplash(void);

static bool SDL3_ApplyScreenParms(glimpParms_t parms) {
	if (!s_sdlWindow) {
		return false;
	}

	if (SDL3_IsSystemManagedUIKitDriver()) {
		// UIKit (iOS/visionOS) owns window geometry and fullscreen state.
		// Only ensure the window is shown when initially hidden; skip
		// desktop placement, border and multi-display calls.
		const SDL_WindowFlags currentFlags = SDL_GetWindowFlags(s_sdlWindow);
		if (!parms.hiddenWindow && (currentFlags & SDL_WINDOW_HIDDEN) != 0) {
			if (openq4::sdl3::ShouldApplyFullscreenOnlyWhileHidden(SDL3_CurrentVideoDriverKind())) {
				(void)SDL_SetWindowFullscreen(s_sdlWindow, true);
			}
			(void)SDL_ShowWindow(s_sdlWindow);
		}
		win32.cdsFullscreen = !parms.hiddenWindow;
		SDL3_SetFullscreenState(!parms.hiddenWindow);
		SDL3_RefreshWindowPlacement();
		return true;
	}

	if (parms.hiddenWindow) {
		parms.fullScreen = false;
		parms.borderless = false;
	}

	s_screenParmTransitionActive = true;

	SDL3_DisableWindowAspectSnap();

	const bool useBorderlessWindow = !parms.fullScreen && parms.borderless;
	bool spanDisplays = (r_multiScreen.GetInteger() == 1);
	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(true);
	SDL_DisplayID display = selectedDisplay.id;
	if (display == 0) {
		display = SDL_GetPrimaryDisplay();
	}
	bool reapplyDecoratedWindowPlacement = false;
	bool reapplyRecenterIfOutside = false;
	int reapplyFrameX = 0;
	int reapplyFrameY = 0;
	int reapplyClientWidth = 0;
	int reapplyClientHeight = 0;

	if (spanDisplays && SDL3_IsNativeWaylandVideoDriver()) {
		if (!s_waylandSpanWarningLogged) {
			common->Printf(
				"SDL3: native Wayland does not expose absolute multi-display window placement; using the selected display instead of r_multiScreen spanning.\n");
			s_waylandSpanWarningLogged = true;
		}
		spanDisplays = false;
	}

	if (parms.fullScreen) {
		SDL3_SnapshotCurrentWindowedPlacement();

		if (!SDL3_SetWindowBorderedCompat(true)) {
			common->Printf("SDL3: failed to restore window borders: %s\n", SDL_GetError());
		}

		const bool useDesktopFullscreen = r_fullscreenDesktop.GetBool();
		int targetX = 0;
		int targetY = 0;

		if (useDesktopFullscreen && spanDisplays) {
			if (!SDL_SetWindowFullscreen(s_sdlWindow, false)) {
				common->Printf("SDL3: failed to leave fullscreen before spanned desktop mode: %s\n", SDL_GetError());
			}
			if (!SDL3_SetWindowBorderedCompat(false)) {
				common->Printf("SDL3: failed to disable window borders for spanned desktop mode: %s\n", SDL_GetError());
			}

			SDL_Rect bounds;
			if (SDL3_GetVirtualDisplayBounds(bounds)) {
				(void)SDL3_SetWindowPositionCompat(bounds.x, bounds.y, display, true, "place spanned desktop window");
				(void)SDL_SetWindowSize(s_sdlWindow, bounds.w, bounds.h);
			} else {
				(void)SDL3_SetWindowPositionCompat(targetX, targetY, display, true, "place desktop window");
				(void)SDL_SetWindowSize(s_sdlWindow, parms.width, parms.height);
			}
		} else if (useDesktopFullscreen) {
			SDL_Rect bounds;
			if (display != 0 && SDL_GetDisplayBounds(display, &bounds)) {
				targetX = bounds.x;
				targetY = bounds.y;
			} else {
				SDL3_GetWindowPositionOnDisplay(display, parms.width, parms.height, targetX, targetY);
			}
			(void)SDL3_SetWindowPositionCompat(targetX, targetY, display, true, "place desktop fullscreen window");

			if (!SDL_SetWindowFullscreenMode(s_sdlWindow, NULL)) {
				common->Printf("SDL3: failed to select desktop fullscreen mode: %s\n", SDL_GetError());
			}
		} else {
			SDL_DisplayMode mode;
			memset(&mode, 0, sizeof(mode));
			const float requestedRefresh = parms.displayHz > 0 ? static_cast<float>(parms.displayHz) : 0.0f;
			// The SYSTEM page's rule first, in pixels, so startup, vid_restart and
			// Alt+Enter choose the mode an Apply chooses: the exact size, the
			// highest rate of a whole-hertz choice, and for Auto the rate nearest
			// the desktop's (src/sys/DisplayModeRule.h). glConfig dimensions are
			// read back via SDL_GetWindowSizeInPixels.
			bool hasClosestMode = display != 0 &&
				SDL3_StrictFullscreenMode(display, parms.width, parms.height, parms.displayHz, mode);
#if defined(OPENQ4_SDL3_DARWIN_HOST)
			// A rate the exact pixel size lacks keeps that size at the nearest
			// rate: Retina displays expose their native pixel sizes only as
			// high-density modes whose w/h are points, which the point-size
			// fallback below would misread.
			if (!hasClosestMode && parms.displayHz > 0) {
				hasClosestMode = display != 0 &&
					SDL3_FindExactPixelFullscreenMode(display, parms.width, parms.height, requestedRefresh, mode);
			}
#endif
			// Point-size matching over the standard (1x-density) mode list: the
			// legacy tolerance for a size or rate the display does not offer.
			if (!hasClosestMode) {
				hasClosestMode = display != 0 &&
					SDL_GetClosestFullscreenDisplayMode(display, parms.width, parms.height, requestedRefresh, false, &mode);
			}

			if (hasClosestMode && mode.displayID == 0) {
				mode.displayID = display;
			}

			const int modeWidth = hasClosestMode ? mode.w : parms.width;
			const int modeHeight = hasClosestMode ? mode.h : parms.height;
			SDL3_GetWindowPositionOnDisplay(display, modeWidth, modeHeight, targetX, targetY);
			(void)SDL3_SetWindowPositionCompat(targetX, targetY, display, true, "place fullscreen window");

			if (hasClosestMode && !SDL_SetWindowFullscreenMode(s_sdlWindow, &mode)) {
				common->Printf("SDL3: failed to set fullscreen mode %dx%d@%.2f: %s\n",
					mode.w, mode.h, mode.refresh_rate, SDL_GetError());
				(void)SDL_SetWindowFullscreenMode(s_sdlWindow, NULL);
			} else if (!hasClosestMode) {
				common->Printf("SDL3: no fullscreen mode matched %dx%d @ %.2f Hz on display %d; using desktop mode.\n",
					parms.width, parms.height, requestedRefresh, selectedDisplay.index);
				(void)SDL_SetWindowFullscreenMode(s_sdlWindow, NULL);
			}
		}

		if (!(useDesktopFullscreen && spanDisplays)) {
			if (!SDL_SetWindowFullscreen(s_sdlWindow, true)) {
				common->Printf("SDL3: failed to enter fullscreen: %s\n", SDL_GetError());
				s_screenParmTransitionActive = false;
				return false;
			}
		}
	} else {
		if (!SDL3_LeaveFullscreenAndRestoreDesktopMode()) {
			s_screenParmTransitionActive = false;
			return false;
		}
		(void)SDL_SetWindowFullscreenMode(s_sdlWindow, NULL);

		if (!SDL3_SetWindowBorderedCompat(!useBorderlessWindow)) {
			common->Printf("SDL3: failed to set border mode: %s\n", SDL_GetError());
		}

		if (useBorderlessWindow) {
			SDL_Rect bounds;
			if (spanDisplays && SDL3_GetVirtualDisplayBounds(bounds)) {
				if (!SDL_SetWindowSize(s_sdlWindow, bounds.w, bounds.h)) {
					common->Printf("SDL3: failed to resize borderless spanned window: %s\n", SDL_GetError());
				}
				(void)SDL3_SetWindowPositionCompat(bounds.x, bounds.y, display, true, "place borderless spanned window");
			} else if (display != 0 && SDL_GetDisplayBounds(display, &bounds)) {
				if (!SDL_SetWindowSize(s_sdlWindow, bounds.w, bounds.h)) {
					common->Printf("SDL3: failed to resize borderless window: %s\n", SDL_GetError());
				}
				(void)SDL3_SetWindowPositionCompat(bounds.x, bounds.y, display, true, "place borderless window");
			} else {
				if (!SDL_SetWindowSize(s_sdlWindow, parms.width, parms.height)) {
					common->Printf("SDL3: failed to resize window: %s\n", SDL_GetError());
				}
			}
		} else {
			int restoredWidth = parms.width;
			int restoredHeight = parms.height;
			int restoredX = win32.win_xpos.GetInteger();
			int restoredY = win32.win_ypos.GetInteger();

			if (s_windowedPlacement.valid) {
				restoredWidth = s_windowedPlacement.width;
				restoredHeight = s_windowedPlacement.height;
				restoredX = s_windowedPlacement.x;
				restoredY = s_windowedPlacement.y;
			}

			const bool needsRecoveryPlacement = !SDL3_WindowRectIntersectsAnyDisplay(restoredX, restoredY, restoredWidth, restoredHeight);
			bool constrainedToDisplay = false;
			if (display != 0) {
				SDL_Rect bounds;
				if (SDL3_GetDisplayWindowedPlacementBounds(display, bounds)) {
					const bool recenterIfOutside = (r_screen.GetInteger() >= 0) || needsRecoveryPlacement;
					SDL3_ConstrainWindowRectToBounds(restoredX, restoredY, restoredWidth, restoredHeight, bounds, recenterIfOutside);
					constrainedToDisplay = true;
				}
			}

			if (!constrainedToDisplay) {
				restoredWidth = idMath::ClampInt(320, 16384, restoredWidth);
				restoredHeight = idMath::ClampInt(240, 16384, restoredHeight);
			}
			reapplyDecoratedWindowPlacement = !parms.hiddenWindow && SDL3_UseAbsoluteWindowPlacement();
			reapplyRecenterIfOutside = (r_screen.GetInteger() >= 0) || needsRecoveryPlacement;
			reapplyFrameX = restoredX;
			reapplyFrameY = restoredY;
			reapplyClientWidth = restoredWidth;
			reapplyClientHeight = restoredHeight;

			if (!SDL_SetWindowSize(s_sdlWindow, restoredWidth, restoredHeight)) {
				common->Printf("SDL3: failed to resize window: %s\n", SDL_GetError());
			}

			int targetX = restoredX;
			int targetY = restoredY;

			(void)SDL3_SetWindowPositionCompat(
				targetX,
				targetY,
				display,
				r_screen.GetInteger() >= 0,
				"move window");
		}
	}

	win32.cdsFullscreen = parms.fullScreen;
	SDL3_SetFullscreenState( parms.fullScreen );

	if (parms.hiddenWindow) {
		if (!SDL_HideWindow(s_sdlWindow)) {
			common->DPrintf("SDL3: failed to hide render window: %s\n", SDL_GetError());
		}
	} else {
		// The renderer still has its programs to load before the engine presents
		// the first frame, and a shown window that has never been drawn reads as
		// the game vanishing. Show it while the splash still holds the foreground
		// and keep the splash above it; the first presented frame retires it.
		if (!SDL_ShowWindow(s_sdlWindow)) {
			common->DPrintf("SDL3: failed to show render window: %s\n", SDL_GetError());
		}
		Sys_KeepSplashAboveWindow(SDL3_NativeWindowForSplash());
		// Let the window take its first paint now; the renderer reads no
		// messages until the first frame.
		Sys_SDL_KeepWindowResponsive();
	}

	if (!parms.hiddenWindow) {
		SDL3_SyncWindowAfterScreenChange(parms.fullScreen ? "fullscreen change" : "windowed change");
	}

	// Some window servers cannot report decorations until the window has been
	// shown and composited. Repeat decorated placement after the first sync so
	// the requested frame origin and client size are corrected with the final
	// title-bar/border extents before the renderer presents its first frame.
	if (reapplyDecoratedWindowPlacement) {
		SDL_Rect bounds;
		if (display != 0 && SDL3_GetDisplayWindowedPlacementBounds(display, bounds)) {
			SDL3_ConstrainWindowRectToBounds(
				reapplyFrameX,
				reapplyFrameY,
				reapplyClientWidth,
				reapplyClientHeight,
				bounds,
				reapplyRecenterIfOutside);
		}
		if (!SDL_SetWindowSize(s_sdlWindow, reapplyClientWidth, reapplyClientHeight)) {
			common->Printf("SDL3: failed to apply chrome-aware client size: %s\n", SDL_GetError());
		}
		(void)SDL3_SetWindowPositionCompat(
			reapplyFrameX,
			reapplyFrameY,
			display,
			false,
			"apply chrome-aware window placement");
		SDL3_SyncWindowAfterScreenChange("chrome-aware window placement");
	}
	s_screenParmTransitionActive = false;
	SDL3_RefreshWindowPlacement();
	SDL3_UpdateCursorVisibility();
	SDL3_PrintWaylandWindowState(parms.fullScreen ? "fullscreen change" : "windowed change");

	return true;
}



static void SDL3_InitDesktopMode(void) {
	const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
	const SDL_DisplayID display = (selectedDisplay.id != 0) ? selectedDisplay.id : SDL_GetPrimaryDisplay();
	const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(display);
	if (desktopMode) {
		win32.desktopBitsPixel = SDL_BITSPERPIXEL(desktopMode->format);
		win32.desktopWidth = desktopMode->w;
		win32.desktopHeight = desktopMode->h;
	} else {
		win32.desktopBitsPixel = 32;
		win32.desktopWidth = 1920;
		win32.desktopHeight = 1080;
	}
}

// The platform handle the splash is stacked against (Windows only).
static void *SDL3_NativeWindowForSplash(void) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
	return NULL;
#else
	const SDL_PropertiesID props = s_sdlWindow ? SDL_GetWindowProperties(s_sdlWindow) : 0;
	return props != 0 ? SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL) : NULL;
#endif
}

// A splash stacked above the game window must be released before that window
// is destroyed: Windows would destroy it along with its owner.
static void SDL3_DestroyGameWindow(void) {
	if (s_sdlWindow && s_sdlKeyboardGrabbed) {
		(void)SDL_SetWindowKeyboardGrab(s_sdlWindow, false);
	}
	s_sdlKeyboardGrabbed = false;
	s_sdlKeyboardGrabFailed = false;
	Sys_KeepSplashAboveWindow(NULL);
	SDL_DestroyWindow(s_sdlWindow);
	s_sdlWindow = NULL;
	s_textInputAreaWindow = NULL;
	s_sdlTextInputActive = false;
}

static void SDL3_UpdateNativeWindowHandles(void) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
	if (s_nativeWindowLive) {
		SDL3_RetireNativeWindowPublication();
	}
	win32.hWnd = NULL;
	win32.hDC = NULL;
	// the rendering context handle is owned by the context half of the seam
	// (renderer/OpenGL/gl_ContextSDL3.cpp); the old reverse write is gone
	win32.hGLRC = NULL;
#else
	if (!s_sdlWindow) {
		if (s_nativeWindowLive || win32.hWnd != NULL) {
			SDL3_RetireNativeWindowPublication();
		}
		win32.hWnd = NULL;
		win32.hDC = NULL;
		win32.hGLRC = NULL;
		return;
	}

	SDL_PropertiesID props = SDL_GetWindowProperties(s_sdlWindow);
	if (props == 0) {
		if (s_nativeWindowLive || win32.hWnd != NULL) {
			SDL3_RetireNativeWindowPublication();
		}
		win32.hWnd = NULL;
		win32.hDC = NULL;
		win32.hGLRC = NULL;
		return;
	}

	HWND newHwnd = (HWND)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
	HDC newHdc = (HDC)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HDC_POINTER, NULL);
	const auto newHandle = reinterpret_cast<std::uintptr_t>(newHwnd);
	const auto newWindow = static_cast<std::uint64_t>(SDL_GetWindowID(s_sdlWindow));
	if (s_nativeWindowLive && newHandle != 0 && newWindow != 0 &&
		win32.hWnd == newHwnd && s_nativeInputWindow.handle == newHandle && s_nativeInputWindow.window == newWindow) {
		win32.hDC = newHdc;
		win32.hGLRC = NULL;
		return;
	}

	SDL3_RetireNativeWindowPublication();
	win32.hWnd = newHwnd;
	win32.hDC = newHdc;
	win32.hGLRC = NULL;
	SDL3_PublishNativeWindowIdentity();
#endif
}

static const char *SDL3_DisplayEventName(SDL_EventType eventType) {
	switch (eventType) {
		case SDL_EVENT_DISPLAY_ORIENTATION: return "orientation changed";
		case SDL_EVENT_DISPLAY_ADDED: return "added";
		case SDL_EVENT_DISPLAY_REMOVED: return "removed";
		case SDL_EVENT_DISPLAY_MOVED: return "moved";
		case SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED: return "desktop mode changed";
		case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED: return "current mode changed";
		case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED: return "content scale changed";
		case SDL_EVENT_DISPLAY_USABLE_BOUNDS_CHANGED: return "usable bounds changed";
		default: return "state changed";
	}
}

// Display lists cached by the settings service recapture when this moves.
static unsigned long long sdl3DisplayTopologyGeneration = 1;

unsigned long long Sys_DisplayTopologyGeneration( void ) {
	return sdl3DisplayTopologyGeneration;
}

static void SDL3_HandleDisplayEvent(const SDL_DisplayEvent &event) {
	// Display events are process-wide, not associated with one SDL window. A
	// dock/undock, monitor hotplug, mode change, or compositor scale change can
	// therefore arrive without a matching window event. Refresh every derived
	// display/framebuffer value and invalidate logical-to-pixel input routing so
	// the next event cannot use stale monitor or high-DPI coordinates.
	common->Printf(
		"SDL3: display %s (id %u); refreshing desktop, window, and input state.\n",
		SDL3_DisplayEventName(event.type),
		static_cast<unsigned int>(event.displayID));
	++sdl3DisplayTopologyGeneration;
	SDL3_InitDesktopMode();
	SDL3_RefreshWindowPlacement();
	SDL3_InvalidateMenuMouseRouting();
	SDL3_UpdateCursorVisibility();
	SDL3_UpdateTextInputState();
}

// SDL sets the window's fullscreen flag as it queues each fullscreen event, so
// an event handled here can be stale: the engine's own fullscreen to fullscreen
// apply may queue LEAVE then ENTER, both handled after its transition guard is
// released. Only a window that is windowed now leaves engine fullscreen.
static void SDL3_HandleFullscreenWindowEvent(bool entered) {
	if (!entered && !s_screenParmTransitionActive &&
		(s_sdlWindow == NULL || (SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_FULLSCREEN) == 0)) {
		win32.cdsFullscreen = false;
	}
	SDL3_SetFullscreenState(entered || win32.cdsFullscreen);
}

static void SDL3_HandleWindowEvent(const SDL_WindowEvent &event, int eventTime) {
	switch (event.type) {
		case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
			cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
			break;

		case SDL_EVENT_WINDOW_FOCUS_GAINED:
			openq4::NativeInputBeforeWindowChange();
			win32.activeApp = true;
			SDL3_QueueRetainedFocus(true,eventTime);
			s_sdlFocusInputReleased = false;
#if !defined(OPENQ4_SDL3_POSIX_HOST)
			win32.printScreenFocusReleaseUntil = 0;
#endif
			idKeyInput::ClearStates();
			com_editorActive = false;
			s_menuMouseInsideWindow = s_sdlWindow != NULL &&
				(SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_MOUSE_FOCUS) != 0;
			SDL3_InvalidateMenuMouseRouting();
			Sys_GrabMouseCursor(true);
			SDL3_UpdateCursorVisibility();
			if (session != NULL) {
				session->SetPlayingSoundWorld();
			}
			break;

		case SDL_EVENT_WINDOW_FOCUS_LOST:
			openq4::NativeInputBeforeWindowChange();
			win32.activeApp = false;
			win32.movingWindow = false;
			s_menuMouseInsideWindow = false;
			SDL3_InvalidateMenuMouseRouting();
			SDL3_ReleaseFocusInputState(eventTime);
			SDL3_UpdateCursorVisibility();
#if defined(_WIN32)
			// Match the classic Win32 behavior Warfork uses: minimizing true fullscreen on
			// deactivation lets system UI like Win+Shift+S / Print Screen take foreground cleanly.
			SDL3_MinimizeOnFullscreenFocusLoss();
#endif
			if (session != NULL) {
				session->SetPlayingSoundWorld();
			}
			break;

		case SDL_EVENT_WINDOW_MOVED:
			SDL3_RefreshWindowPlacement();
			SDL3_InvalidateMenuMouseRouting();
			break;

		case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
		case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
			// OS-initiated transitions (macOS green traffic-light button,
			// Window menu, Wayland WM) never pass through the engine's
			// screen-parm path; keep derived state consistent with the actual
			// window so placement persistence and cursor routing behave.
			SDL3_HandleFullscreenWindowEvent(event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN);
			SDL3_RefreshWindowPlacement();
			SDL3_InvalidateMenuMouseRouting();
			SDL3_UpdateCursorVisibility();
			break;

		case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
			// The operating system's HDR switch, or a new SDR content brightness.
			SDL3_RefreshDisplayHDRState();
			break;

		case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
		case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
			++sdl3DisplayTopologyGeneration;
			SDL3_RefreshDisplayHDRState();
			SDL3_InitDesktopMode();
			SDL3_RefreshWindowPlacement();
			SDL3_InvalidateMenuMouseRouting();
			SDL3_UpdateCursorVisibility();
			break;

		case SDL_EVENT_WINDOW_HIDDEN:
		case SDL_EVENT_WINDOW_MINIMIZED:
			openq4::NativeInputBeforeWindowChange();
			win32.activeApp = false;
			s_menuMouseInsideWindow = false;
			SDL3_InvalidateMenuMouseRouting();
			SDL3_ReleaseFocusInputState(eventTime);
			SDL3_UpdateCursorVisibility();
			if (session != NULL) {
				session->SetPlayingSoundWorld();
			}
			break;

		case SDL_EVENT_WINDOW_SHOWN:
		case SDL_EVENT_WINDOW_RESTORED:
			openq4::NativeInputBeforeWindowChange();
			win32.activeApp = Sys_SDL_IsGameWindowFocused();
			SDL3_QueueRetainedFocus(win32.activeApp,eventTime);
			s_menuMouseInsideWindow = s_sdlWindow != NULL &&
				(SDL_GetWindowFlags(s_sdlWindow) & SDL_WINDOW_MOUSE_FOCUS) != 0;
			SDL3_RefreshWindowPlacement();
			SDL3_InvalidateMenuMouseRouting();
			if (win32.activeApp) {
				s_sdlFocusInputReleased = false;
				Sys_GrabMouseCursor(true);
			}
			SDL3_UpdateCursorVisibility();
			if (session != NULL) {
				session->SetPlayingSoundWorld();
			}
			break;

		case SDL_EVENT_WINDOW_RESIZED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			// Query the drawable size directly to avoid stale/asymmetric event payloads.
			SDL3_RefreshWindowPlacement();
			SDL3_InvalidateMenuMouseRouting();
			break;

		case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
			// A rotation, a shown or hidden system bar, a fold.
			SDL3_RefreshSafeArea();
			break;

		case SDL_EVENT_WINDOW_MOUSE_ENTER:
			s_menuMouseInsideWindow = true;
			if (SDL3_ShouldRouteMenuMouse() && !SDL3_IsMouseCaptured()) {
				SDL3_SyncSystemMouseToActiveCursor();
			}
			SDL3_UpdateCursorVisibility();
			break;

		case SDL_EVENT_WINDOW_MOUSE_LEAVE:
			{
				retainedUIInput_t leave; leave.kind = retainedUIInput_t::POINTER_LEAVE;
				RetainedUI_QueueInput(leave,eventTime);
			}
			s_menuMouseInsideWindow = false;
			SDL3_ResetMenuMouseTracking();
			SDL3_UpdateCursorVisibility();
			break;

		default:
			break;
	}

	SDL3_UpdateTextInputState();
	(void)eventTime;
}

static bool SDL3_EventWindowID(const SDL_Event &event, SDL_WindowID &windowID) {
	if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
		windowID = event.window.windowID;
		return true;
	}

	switch (event.type) {
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			windowID = event.key.windowID;
			return true;
		case SDL_EVENT_TEXT_EDITING:
			windowID = event.edit.windowID;
			return true;
		case SDL_EVENT_TEXT_EDITING_CANDIDATES:
			windowID = event.edit_candidates.windowID;
			return true;
		case SDL_EVENT_TEXT_INPUT:
			windowID = event.text.windowID;
			return true;
		case SDL_EVENT_MOUSE_MOTION:
			windowID = event.motion.windowID;
			return true;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			windowID = event.button.windowID;
			return true;
		case SDL_EVENT_MOUSE_WHEEL:
			windowID = event.wheel.windowID;
			return true;
		case SDL_EVENT_FINGER_DOWN:
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_MOTION:
		case SDL_EVENT_FINGER_CANCELED:
			windowID = event.tfinger.windowID;
			return true;
		default:
			windowID = 0;
			return false;
	}
}

static bool SDL3_EventTargetsGameWindow(const SDL_Event &event) {
	SDL_WindowID eventWindowID = 0;
	if (!SDL3_EventWindowID(event, eventWindowID)) {
		return true;
	}

	const SDL_WindowID gameWindowID = s_sdlWindow != NULL ? SDL_GetWindowID(s_sdlWindow) : 0;
	return gameWindowID != 0 && eventWindowID == gameWindowID;
}

// A long load on the main thread (an engine reload, such as a renderer switch)
// runs without the frame loop's pump. Windows calls a window that has read no
// message for five seconds Not Responding and covers it with a ghost, which on
// a fullscreen window is a white screen; desktop compositors elsewhere ask to
// force-quit it. This only moves the operating system's messages into SDL's
// queue. Nothing reads them here: the frame loop handles every event, in order,
// once the load ends. Throttled, because the loading hook runs per file read.
void Sys_SDL_KeepWindowResponsive(void) {
	static bool pumping = false;
	static Uint64 lastPumpMsec = 0;
	if (pumping || !s_sdlVideoReferenceHeld || s_sdlWindow == NULL || !SDL_IsMainThread() || NativeInput_OwnsPump()) {
		return;
	}
	const Uint64 now = SDL_GetTicks();
	if (now - lastPumpMsec < 50) {
		return;
	}
	lastPumpMsec = now;
	pumping = true;
	SDL_PumpEvents();
	pumping = false;
}

#if defined(__APPLE__) && TARGET_OS_IPHONE
// iOS and visionOS: only SDL's main thread, the UIKit thread, may pump SDL.
// Startup runs there, and SDL_PollEvent pumps as on other hosts. The engine
// thread takes what the UIKit thread pumps: Apple_SignalFrameTick pumps before
// each frame tick, and a later tick can pump while a frame is still draining.
// An engine thread cycle therefore takes only the events queued when it began,
// as SDL's poll sentinel ends a cycle, so a controller axis event pumped
// meanwhile reaches the next cycle and its sample (HF-09).
struct sdl3AppleEventCycle_t {
	bool	pumps;		// on SDL's main thread
	int		remaining;	// events still to take of those queued when it began
};

static sdl3AppleEventCycle_t SDL3_BeginAppleEventCycle(void) {
	sdl3AppleEventCycle_t cycle;
	cycle.pumps = SDL_IsMainThread();
	cycle.remaining = cycle.pumps ? 0 : SDL_PeepEvents(NULL, 0, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
	return cycle;
}

static bool SDL3_NextAppleEvent(sdl3AppleEventCycle_t &cycle, SDL_Event *event) {
	if (cycle.pumps) {
		return SDL_PollEvent(event);
	}
	if (cycle.remaining <= 0 || SDL_PeepEvents(event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) != 1) {
		return false;
	}
	--cycle.remaining;
	return true;
}
#endif

bool Sys_SDL_PumpEvents(void) {
    if (NativeInput_OwnsPump()) return true; // Before housekeeping and both legacy Poll loops.
#if defined(OPENQ4_SDL3_POSIX_HOST)
	if (!Posix_IsMainThread()) {
		// The async timer thread reaches this through Sys_PollMouseInputEvents
		// when com_asyncInput is enabled. SDL event pumping and window APIs
		// are main-thread-only on macOS (and not thread-safe anywhere), so
		// off-thread callers skip the pump; the input queues they drain are
		// already mutex-protected and the main loop keeps the pump fresh.
		return false;
	}
	const bool gameWindowReady = s_sdlVideoReferenceHeld && s_sdlWindow;
	if (!gameWindowReady) {
		SDL3_ProcessPendingLifecycleEvents(Sys_Milliseconds());
		if (!Posix_ConsoleNeedsEventPump()) {
			return false;
		}

		SDL_Event event;
#if defined(__APPLE__) && TARGET_OS_IPHONE
		sdl3AppleEventCycle_t appleCycle = SDL3_BeginAppleEventCycle();
		while (SDL3_NextAppleEvent(appleCycle, &event))
#else
		while (SDL_PollEvent(&event))
#endif
		{
			if (Posix_ConsoleProcessEvent(&event)) {
				continue;
			}
			if (event.type == SDL_EVENT_QUIT) {
				common->Printf("SDL3: SDL_EVENT_QUIT received (console pump)\n");
				cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
			}
		}
		return true;
	}
#else
	if (!s_sdlVideoReferenceHeld || !s_sdlWindow) {
		return false;
	}
#endif

	SDL3_ProcessPendingLifecycleEvents(Sys_Milliseconds());
	SDL3_UpdateTextInputState();
#if defined(__ANDROID__) && !defined(OPENQ4_SIGMATOUCH)
	SDL3_UpdateAndroidTouchControls();
#endif

	if (in_joystick.IsModified()) {
		if (in_joystick.GetBool()) {
			SDL3_InitControllerSubsystems();
		} else {
			SDL3_ShutdownControllerSubsystems();
		}
		in_joystick.ClearModified();
	}
	SDL3_VirtualControllerFrame();
	SDL3_UpdateControllerFeedback();
	SDL3_UpdateRumbleTest();
	idKeyInput::UpdateControllerLayout();
	if (in_joystickLight.IsModified() || in_joystickPlayerLight.IsModified()) {
		s_feedbackSentColor = -1;
		if (s_sdlGamepad) {
			(void)SDL_SetGamepadPlayerIndex(s_sdlGamepad, in_joystickPlayerLight.GetBool() ? 0 : -1);
		}
		in_joystickLight.ClearModified();
		in_joystickPlayerLight.ClearModified();
	}
	if (in_joystickDevicePin.IsModified()) {
		in_joystickDevicePin.ClearModified();
		const sdlController_t *active = SDL3_FindController(s_controllerRoster.Active());
		if (in_joystickDevicePin.GetBool() && active != NULL) {
			char identity[openq4::CONTROLLER_IDENTITY_CHARS];
			SDL3_ControllerIdentity(*active, identity, sizeof(identity));
			in_joystickDevice.SetString(identity);
		} else {
			in_joystickDevice.SetString("");
		}
	}
	if (in_joystickDevicePin.GetBool() != (in_joystickDevice.GetString()[0] != '\0')) {
		// the row shows what in_joystickDevice says, however it was set
		in_joystickDevicePin.SetBool(in_joystickDevice.GetString()[0] != '\0');
		in_joystickDevicePin.ClearModified();
	}
	if (in_joystickDevice.IsModified()) {
		// the saved device takes charge at once when it is connected
		SDL3_ApplyControllerChange(s_controllerRoster.SetPreference(in_joystickDevice.GetString()), Sys_Milliseconds());
		SDL3_PublishControllerState();
		in_joystickDevice.ClearModified();
	}
	if (in_joystickPowerProbe.IsModified()) {
		SDL3_PublishControllerState();
		in_joystickPowerProbe.ClearModified();
	}
	if (in_joystickRumble.IsModified() || in_joystickRumbleScale.IsModified() ||
			in_joystickLowBatteryRumbleThreshold.IsModified() || in_joystickLowBatteryRumbleScale.IsModified()) {
		if (!in_joystickRumble.GetBool() || in_joystickRumbleScale.GetFloat() <= 0.0f) {
			SDL3_StopControllerRumble();
		}
		s_lowBatteryRumbleScaleActive = false;
		s_lowBatteryRumblePercent = -1;
		in_joystickRumble.ClearModified();
		in_joystickRumbleScale.ClearModified();
		in_joystickLowBatteryRumbleThreshold.ClearModified();
		in_joystickLowBatteryRumbleScale.ClearModified();
	}
	SDL3_UpdateGyroSettings();
	if (in_gyro.IsModified() || in_gyroMenuPointer.IsModified() || in_gyroSpace.IsModified() ||
			in_touchpadMode.IsModified() || in_touchpadSensitivity.IsModified() ||
			in_touchscreen.IsModified()) {
		// the sensors follow the two switches; the other gyro settings are read with each sample
		SDL3_UpdateGamepadSensorState(false);
		s_gamepadTouchpadFingerActive = false;
		s_gamepadTouchpadRemainderX = 0.0f;
		s_gamepadTouchpadRemainderY = 0.0f;
		if (!in_touchscreen.GetBool()) {
			s_touchscreenFingerActive = false;
#if defined(__ANDROID__) && !defined(OPENQ4_SIGMATOUCH)
			AndroidTouchControls_Release();
#endif
		}
		in_gyro.ClearModified();
		in_gyroMenuPointer.ClearModified();
		in_gyroSpace.ClearModified();
		in_touchpadMode.ClearModified();
		in_touchpadSensitivity.ClearModified();
		in_touchscreen.ClearModified();
	}
	if (SDL3_UpdateStickResponseSettings() || in_joystickTriggerThreshold.IsModified() ||
			in_joystickMoveCurve.IsModified() || in_joystickInvertLook.IsModified() ||
			in_joystickSouthpaw.IsModified() || in_joystickUseDedicatedLookAxes.IsModified() ||
			in_joystickMoveAxisX.IsModified() || in_joystickMoveAxisY.IsModified() ||
			in_joystickLookAxisX.IsModified() || in_joystickLookAxisY.IsModified() ||
			in_joystickUpAxis.IsModified() || in_joystickUpAxisNegative.IsModified()) {
		const int eventTime = Sys_Milliseconds();
		if (s_sdlGamepad) {
			SDL3_UpdateGamepadAxes(eventTime);
		} else if (s_sdlJoystick) {
			SDL3_UpdateJoystickAxes();
		}
		in_joystickTriggerThreshold.ClearModified();
		in_joystickMoveCurve.ClearModified();
		in_joystickInvertLook.ClearModified();
		in_joystickSouthpaw.ClearModified();
		in_joystickUseDedicatedLookAxes.ClearModified();
		in_joystickMoveAxisX.ClearModified();
		in_joystickMoveAxisY.ClearModified();
		in_joystickLookAxisX.ClearModified();
		in_joystickLookAxisY.ClearModified();
		in_joystickUpAxis.ClearModified();
		in_joystickUpAxisNegative.ClearModified();
	}

	SDL3_UpdateLoadingContinueClickthrough();
	bool sawResizeEvent = false;
	// The first SDL_PollEvent below pumps the devices for this cycle (HF-09);
	// for the iOS and visionOS engine thread the UIKit thread has pumped them.
	++s_sdlPollCycle;
	SDL_Event event;
#if defined(__APPLE__) && TARGET_OS_IPHONE
	sdl3AppleEventCycle_t appleCycle = SDL3_BeginAppleEventCycle();
	while (SDL3_NextAppleEvent(appleCycle, &event))
#else
	while (SDL_PollEvent(&event))
#endif
	{
		const int eventTime = SDL3_EventMilliseconds(event.common.timestamp);

#if defined(OPENQ4_SDL3_POSIX_HOST)
		if (Posix_ConsoleProcessEvent(&event)) {
			continue;
		}
#endif
		if (event.type >= SDL_EVENT_DISPLAY_FIRST && event.type <= SDL_EVENT_DISPLAY_LAST) {
			SDL3_HandleDisplayEvent(event.display);
			SDL3_RefreshDisplayHDRState();
			continue;
		}
		// Support windows share SDL's process-wide event queue. Never route a
		// splash/console window event into the game's focus or input state.
		if (!SDL3_EventTargetsGameWindow(event)) {
			continue;
		}

		if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
			if (event.window.type == SDL_EVENT_WINDOW_RESIZED) {
				sawResizeEvent = true;
			}
			SDL3_HandleWindowEvent(event.window, eventTime);
			continue;
		}
		if (!win32.activeApp && SDL3_IsUserInputEvent(event.type) && !SDL3_IsVirtualControllerEvent(event)) {
			// Events already queued when focus was lost can arrive after the
			// focus event. Do not relatch input until the game window is active.
			// A virtual test controller lives in this process, not on the
			// desktop, and a hidden test window never has the focus.
			continue;
		}
#if defined(__ANDROID__) && !defined(OPENQ4_SIGMATOUCH)
		if (SDL3_IsNonTouchPlayEvent(event)) AndroidTouchControls_OtherInput();
#endif

		switch (event.type) {
			case SDL_EVENT_KEYBOARD_ADDED:
			case SDL_EVENT_KEYBOARD_REMOVED:
			case SDL_EVENT_MOUSE_ADDED:
			case SDL_EVENT_MOUSE_REMOVED:
				SDL3_HandleInterfaceDeviceEvent(event);
				break;

			case SDL_EVENT_QUIT:
				common->Printf("SDL3: SDL_EVENT_QUIT received\n");
				cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
				break;

			case SDL_EVENT_TERMINATING:
				SDL3_ClearLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_BACKGROUND);
				SDL3_HandleAppBackgroundTransition(eventTime, "terminating");
				break;

			case SDL_EVENT_WILL_ENTER_BACKGROUND:
				SDL3_ClearLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_BACKGROUND);
				SDL3_HandleAppBackgroundTransition(eventTime, "will enter background");
				break;

			case SDL_EVENT_DID_ENTER_BACKGROUND:
				SDL3_ClearLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_BACKGROUND);
				SDL3_HandleAppBackgroundTransition(eventTime, "did enter background");
				break;

			case SDL_EVENT_WILL_ENTER_FOREGROUND:
				SDL3_ClearLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_FOREGROUND);
				SDL3_HandleAppForegroundTransition(eventTime, "will enter foreground");
				break;

			case SDL_EVENT_DID_ENTER_FOREGROUND:
				SDL3_ClearLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_FOREGROUND);
				SDL3_HandleAppForegroundTransition(eventTime, "did enter foreground");
				break;

			case SDL_EVENT_LOW_MEMORY:
				// The event watch flags each notice as SDL queues it, and the pending pass
				// at the top of this pump has usually answered it already; trimming again
				// here ran every notice twice. Answer it only if that pass has not.
				if (SDL3_TakeLifecyclePendingFlag(SDL3_LIFECYCLE_PENDING_LOW_MEMORY) || !s_sdlLifecycleEventWatchRegistered) {
					SDL3_AnswerLowMemoryNotice("OS");
				}
				break;

			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP: {
				const bool down = (event.type == SDL_EVENT_KEY_DOWN) && event.key.down;
				const int key = SDL3_MapScancode(event.key.scancode);
				if (down && !event.key.repeat) SDL3_NoteInterfaceKey(event.key.key);

				if (down && !event.key.repeat && key == K_ENTER && (event.key.mod & SDL_KMOD_ALT) != 0) {
					cvarSystem->SetCVarBool("r_fullscreen", !renderSystem->IsFullScreen());
					cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "vid_restart partial\n");
					break;
				}

				if (key == K_PRINT_SCR && Sys_HandlePrintScreenHotkey(down)) {
					break;
				}

				if (key != 0) {
					if (down && !event.key.repeat) {
						SDL3_LogPressedKeyName(key, event.key.scancode, event.key.key);
					}
					const bool retained = SDL3_QueueRetainedKey(
						key,
						down,
						event.key.repeat,
						1024 + static_cast<int>(event.key.scancode),
						eventTime,
						!openq4::Console_IgnoreConsoleKey(),
						(event.key.mod & SDL_KMOD_SHIFT) != 0);
					// Keep parity with the old Win32 path: these are queued from keyboard polling.
					if (!retained && key != K_PRINT_SCR && key != K_CTRL && key != K_ALT && key != K_RIGHT_ALT) {
						const auto metadata = openq4::EncodeKeyEventMetadata({
							(event.key.mod & SDL_KMOD_CTRL) != 0,(event.key.mod & SDL_KMOD_SHIFT) != 0,
							(event.key.mod & SDL_KMOD_ALT) != 0,event.key.repeat});
						void* payload = Mem_Alloc(static_cast<int>(metadata.size()));
						memcpy(payload,metadata.data(),metadata.size());
						Sys_QueEvent(eventTime, SE_KEY, key, down, static_cast<int>(metadata.size()), payload);
					}

					const int controlChar = SDL3_MapControlChar(key, down, event.key.mod);
					if (!retained && controlChar != 0) {
						Sys_QueEvent(eventTime, SE_CHAR, controlChar, 0, 0, NULL);
					}

					SDL3_QueueKeyboardInput(key, down, eventTime);
				}

				SDL3_UpdateWindowAspectSnap(false);
				break;
			}

			case SDL_EVENT_TEXT_EDITING:
			case SDL_EVENT_TEXT_EDITING_CANDIDATES:
				// SDL_HINT_IME_IMPLEMENTED_UI=none keeps preedit and candidate
				// rendering in the native IME. Only committed text is queued.
				break;

			case SDL_EVENT_TEXT_INPUT: {
				if (!s_sdlTextInputActive) {
					break;
				}
				const char *text = event.text.text;
				if (!text) {
					break;
				}
				size_t remaining = SDL_strlen(text);
				while (remaining > 0) {
					const Uint32 codepoint = SDL_StepUTF8(&text, &remaining);
					if (codepoint == 0) {
						break;
					}
					// Quake 4 edit widgets, console fields, and stock bitmap fonts
					// share an 8-bit character contract. Never narrow an arbitrary
					// Unicode codepoint into a different visible byte; ignore commits
					// outside the asset-supported range until those consumers and
					// fonts gain an end-to-end Unicode representation.
					if (codepoint == SDL_INVALID_UNICODE_CODEPOINT || codepoint > 0xff ||
							!idStr::CharIsPrintable(static_cast<byte>(codepoint))) {
						if (!s_sdlUnsupportedTextInputLogged) {
							common->DPrintf("SDL3: ignoring committed text outside the stock single-byte font range.\n");
							s_sdlUnsupportedTextInputLogged = true;
						}
						continue;
					}
					Sys_QueEvent(eventTime, SE_CHAR, static_cast<int>(codepoint), 0, 0, NULL);
				}
				break;
			}

			case SDL_EVENT_MOUSE_MOTION:
			{
				// One run of reports at a time, however fast the mouse polls (HF-09).
				const int motionReports = SDL3_JoinMouseMotionRun(event.motion);
#if defined(__APPLE__) && TARGET_OS_IPHONE
				// the reports joined into this one were taken from the cycle too
				appleCycle.remaining -= motionReports - 1;
#else
				(void)motionReports;
#endif
				// While the VR weapon hand is actively pointing at a menu screen, ignore
				// stray desktop OS mouse motion so the two pointers never fight each other.
				if (VR_HasInputFocus() && s_vrPointerActive && SDL3_ShouldRouteMenuMouse() && !SDL3_IsMouseCaptured() &&
						!(console && console->Active())) {
					break;
				}
				// Touch synthesises no mouse events (SDL_HINT_TOUCH_MOUSE_EVENTS 0).
				idKeyInput::NotePointerSource(false);
				// The motion a menu cursor warp makes is not the player's.
				if (!(s_ignoreNextMenuWarpMotion && fabsf(event.motion.x - s_menuWarpWindowX) <= 1.0f &&
						fabsf(event.motion.y - s_menuWarpWindowY) <= 1.0f)) {
					SDL3_NoteInterfaceMouse(event.motion.which, std::fabs(event.motion.xrel) + std::fabs(event.motion.yrel));
				}
				if (RetainedUI_IsOpen() && !(console && console->Active())) {
					if (SDL3_ShouldRouteMenuMouse() && !SDL3_IsMouseCaptured())
						SDL3_QueueRetainedPointer(event.motion.x,event.motion.y,eventTime);
					break;
				}
				if (!std::isfinite(event.motion.x) || !std::isfinite(event.motion.y) ||
						!std::isfinite(event.motion.xrel) || !std::isfinite(event.motion.yrel)) {
					s_sdlRelativeMouseRemainderX = 0.0f;
					s_sdlRelativeMouseRemainderY = 0.0f;
					s_haveAbsoluteMousePosition = false;
					SDL3_ResetMenuMouseTracking();
					break;
				}
				int dx = 0;
				int dy = 0;
				const bool mouseCaptured = SDL3_IsMouseCaptured();

				if (mouseCaptured) {
					dx = SDL3_ConsumeMouseDelta(event.motion.xrel, s_sdlRelativeMouseRemainderX);
					dy = SDL3_ConsumeMouseDelta(event.motion.yrel, s_sdlRelativeMouseRemainderY);
					s_haveAbsoluteMousePosition = false;
					SDL3_ResetMenuMouseTracking();
				} else if (SDL3_ShouldRouteMenuMouse()) {
					s_sdlRelativeMouseRemainderX = 0.0f;
					s_sdlRelativeMouseRemainderY = 0.0f;
					float menuMouseX = 0.0f;
					float menuMouseY = 0.0f;
					const bool warpMotionEvent = s_ignoreNextMenuWarpMotion &&
						fabsf(event.motion.x - s_menuWarpWindowX) <= 1.0f &&
						fabsf(event.motion.y - s_menuWarpWindowY) <= 1.0f;

					if (warpMotionEvent) {
						s_ignoreNextMenuWarpMotion = false;
						if (SDL3_MapWindowMouseToRoutedCursor(event.motion.x, event.motion.y, menuMouseX, menuMouseY)) {
							SDL3_SetMenuMouseTrackingPosition(menuMouseX, menuMouseY);
						}
					} else {
						if (s_ignoreNextMenuWarpMotion) {
							s_ignoreNextMenuWarpMotion = false;
						}

						if (SDL3_MapWindowMouseToRoutedCursor(event.motion.x, event.motion.y, menuMouseX, menuMouseY)) {
							(void)SDL3_UpdateRoutedMouseDelta(menuMouseX, menuMouseY, dx, dy);
						} else {
							SDL3_ResetMenuMouseTracking();
						}
					}
				} else {
					const int absoluteX = static_cast<int>(event.motion.x);
					const int absoluteY = static_cast<int>(event.motion.y);
					s_sdlRelativeMouseRemainderX = 0.0f;
					s_sdlRelativeMouseRemainderY = 0.0f;
					SDL3_ResetMenuMouseTracking();
					if (!s_haveAbsoluteMousePosition) {
						s_absoluteMouseX = absoluteX;
						s_absoluteMouseY = absoluteY;
						s_haveAbsoluteMousePosition = true;
					} else {
						dx = absoluteX - s_absoluteMouseX;
						dy = absoluteY - s_absoluteMouseY;
						s_absoluteMouseX = absoluteX;
						s_absoluteMouseY = absoluteY;
					}
				}

				if ((mouseCaptured || SDL3_ShouldRouteMenuMouse()) && (dx != 0 || dy != 0)) {
					SDL3_QueueMouseDelta(dx, dy, eventTime);
				}
				break;
			}

			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP: {
				idKeyInput::NotePointerSource(false);
				if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) SDL3_NoteInterfaceMouse(event.button.which, 1000.0f);
				const bool routedMouseInput = SDL3_IsMouseCaptured() || SDL3_ShouldRouteMenuMouse();
				if (RetainedUI_IsOpen() && !(console && console->Active()) && SDL3_ShouldRouteMenuMouse())
					SDL3_QueueRetainedPointer(event.button.x,event.button.y,eventTime);
				const int key = SDL3_MapMouseButton(event.button.button);
				if (key != 0) {
					const bool down = event.button.down;
					const int buttonIndex = key - K_MOUSE1;
					const bool wasPressed = (buttonIndex >= 0 && buttonIndex < 32)
						&& ((s_sdlRoutedMouseButtonDownMask & (1u << buttonIndex)) != 0u);
					if (routedMouseInput || openQ4_AcceptingLoadingContinueInput() || (!down && wasPressed)) {
						// Don't latch poll-path button state from the loading-continue
						// gate into the first gameplay usercmd frame.
						SDL3_QueueMouseButtonEvent(key, down, eventTime, routedMouseInput);
					}
				}
				break;
			}

			case SDL_EVENT_MOUSE_WHEEL: {
				SDL3_NoteInterfaceMouse(event.wheel.which, 1000.0f);
				float deltaY = event.wheel.y;
				if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
					deltaY = -deltaY;
				}

				deltaY += s_sdlMouseWheelRemainderY;
				if (!std::isfinite(deltaY)) {
					s_sdlMouseWheelRemainderY = 0.0f;
					break;
				}
				deltaY = idMath::ClampFloat(
					-static_cast<float>(SDL3_MAX_MOUSE_WHEEL_STEPS_PER_EVENT),
					static_cast<float>(SDL3_MAX_MOUSE_WHEEL_STEPS_PER_EVENT),
					deltaY);
				int wheelSteps = static_cast<int>(deltaY);
				s_sdlMouseWheelRemainderY = deltaY - static_cast<float>(wheelSteps);
				if (wheelSteps != 0) {
					const bool wheelDown = wheelSteps < 0;
					int absSteps = wheelSteps == idMath::INT_MIN ? idMath::INT_MAX : (wheelDown ? -wheelSteps : wheelSteps);
					if (absSteps > SDL3_MAX_MOUSE_WHEEL_STEPS_PER_EVENT) {
						absSteps = SDL3_MAX_MOUSE_WHEEL_STEPS_PER_EVENT;
					}
					const int queuedWheelSteps = wheelDown ? -absSteps : absSteps;
					const int wheelKey = wheelDown ? K_MWHEELDOWN : K_MWHEELUP;
					for (int i = 0; i < absSteps; ++i) {
						Sys_QueEvent(eventTime, SE_KEY, wheelKey, true, 0, NULL);
						Sys_QueEvent(eventTime, SE_KEY, wheelKey, false, 0, NULL);
					}
					SDL3_QueueMouseInput(M_DELTAZ, queuedWheelSteps, eventTime);
				}
				break;
			}

			case SDL_EVENT_GAMEPAD_ADDED:
				// Every gamepad opens (PAD-01); the roster decides whether it takes charge.
				(void)SDL3_OpenController(event.gdevice.which, eventTime);
				SDL3_HandleInterfaceDeviceEvent(event);
				break;

			case SDL_EVENT_GAMEPAD_REMOVED:
				SDL3_CloseController(event.gdevice.which, eventTime);
				SDL3_HandleInterfaceDeviceEvent(event);
				break;

			case SDL_EVENT_GAMEPAD_REMAPPED:
			case SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED:
				if (in_joystick.GetBool() && s_sdlGamepad && event.gdevice.which == s_sdlGamepadId) {
					SDL3_UpdateGamepadSensorState(true);
					SDL3_UpdateGamepadAxes(eventTime);
				}
				break;

			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
				if (event.gbutton.down) {
					s_interface.gamepadUsed = true;
				}
				if (in_joystick.GetBool()) {
					if (event.gbutton.down) {
						// a press on a waiting controller hands charge to it, then counts
						SDL3_NoteControllerUse(event.gbutton.which, eventTime);
					}
					if (s_sdlGamepad && event.gbutton.which == s_sdlGamepadId) {
						const int button = static_cast<int>(event.gbutton.button);
						if (button >= 0 && button < SDL_GAMEPAD_BUTTON_COUNT) {
							const bool down = event.gbutton.down;
							if (s_gamepadButtonsDown[button] != down) {
								s_gamepadButtonsDown[button] = down;
								SDL3_PostControllerKeyEvent(SDL3_MapGamepadButton(event.gbutton.button), down, eventTime);
							}
						}
					}
				}
				break;

			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
				if (in_joystick.GetBool()) {
					if (s_sdlGamepad && event.gaxis.which == s_sdlGamepadId) {
						++s_controllerAxisEvents;
						// every axis event of the cycle reads the state its first one did
						if (!SDL3_ControllerAxesCurrent(s_sdlGamepadId)) {
							SDL3_UpdateGamepadAxes(eventTime);
						}
					}
					// use of any controller, the active one included: it is how the roster knows rest
					const sdlController_t *source = SDL3_FindController(event.gaxis.which);
					if (source != NULL && source->pad != NULL && SDL3_GamepadAxisIsUse(source->pad, event.gaxis.axis)) {
						SDL3_NoteControllerUse(event.gaxis.which, eventTime);
					}
				}
				break;

			case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
			case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
			case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
				SDL3_HandleGamepadTouchpadEvent(event.gtouchpad, eventTime);
				break;

			case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
				SDL3_HandleGamepadSensorEvent(event.gsensor, eventTime);
				break;

			case SDL_EVENT_JOYSTICK_ADDED:
				// a gamepad opens on its SDL_EVENT_GAMEPAD_ADDED
				if (!SDL_IsGamepad(event.jdevice.which)) {
					(void)SDL3_OpenController(event.jdevice.which, eventTime);
				}
				SDL3_HandleInterfaceDeviceEvent(event);
				break;

			case SDL_EVENT_JOYSTICK_REMOVED:
				SDL3_CloseController(event.jdevice.which, eventTime);
				SDL3_HandleInterfaceDeviceEvent(event);
				break;

			case SDL_EVENT_JOYSTICK_BATTERY_UPDATED:
				if (event.jbattery.which == s_sdlGamepadId || event.jbattery.which == s_sdlJoystickId) {
					SDL3_PublishControllerState();
				}
				break;

			case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
			case SDL_EVENT_JOYSTICK_BUTTON_UP:
				if (in_joystick.GetBool()) {
					if (event.jbutton.down) {
						SDL3_NoteControllerUse(event.jbutton.which, eventTime);
					}
					if (s_sdlJoystick && event.jbutton.which == s_sdlJoystickId) {
						const int button = static_cast<int>(event.jbutton.button);
						if (button >= 0 && button < SDL3_MAX_JOYSTICK_BUTTONS) {
							const bool down = event.jbutton.down;
							if (s_joystickButtonsDown[button] != down) {
								s_joystickButtonsDown[button] = down;
								SDL3_PostControllerKeyEvent(SDL3_JoyKeyFromOrdinal(button), down, eventTime);
							}
						}
					}
				}
				break;

			case SDL_EVENT_JOYSTICK_HAT_MOTION:
				if (in_joystick.GetBool()) {
					if (event.jhat.value != SDL_HAT_CENTERED) {
						SDL3_NoteControllerUse(event.jhat.which, eventTime);
					}
					if (s_sdlJoystick && event.jhat.which == s_sdlJoystickId) {
						SDL3_SetJoystickHat(event.jhat.value, eventTime);
					}
				}
				break;

			case SDL_EVENT_JOYSTICK_AXIS_MOTION:
				if (in_joystick.GetBool()) {
					if (s_sdlJoystick && event.jaxis.which == s_sdlJoystickId) {
						++s_controllerAxisEvents;
						if (!SDL3_ControllerAxesCurrent(s_sdlJoystickId)) {
							SDL3_UpdateJoystickAxes();
						}
					}
					const sdlController_t *source = SDL3_FindController(event.jaxis.which);
					if (source != NULL && source->joystick != NULL && SDL3_JoystickAxisIsUse(source->joystick)) {
						SDL3_NoteControllerUse(event.jaxis.which, eventTime);
					}
				}
				break;

			case SDL_EVENT_FINGER_DOWN:
			case SDL_EVENT_FINGER_MOTION:
			case SDL_EVENT_FINGER_UP:
			case SDL_EVENT_FINGER_CANCELED:
#if !defined(OPENQ4_SIGMATOUCH)
				SDL3_HandleFingerEvent(event.tfinger, eventTime);
#endif
				break;

			default:
				break;
		}
	}

	// Keep render dimensions in sync even if the platform misses or coalesces resize events.
	SDL3_ProcessPendingLifecycleEvents(Sys_Milliseconds());
	SDL3_RefreshWindowPlacement();
	SDL3_UpdateWindowAspectSnap(sawResizeEvent);
#if defined(OPENQ4_SIGMATOUCH)
	// The POSIX guard above guarantees this runs on the engine thread. Process
	// lifecycle transitions before accepting a batch from the UI thread.
	window = s_sdlWindow;
	Quake4_UpdateTouchScreenMode();
	if (win32.activeApp && !s_sdlFocusInputReleased) {
		Quake4_DrainTouchInput();
	} else {
		Quake4_ClearTouchInput();
	}
#elif defined(__ANDROID__)
	SDL3_UpdateAndroidTouchControls();
#endif

	return true;
}

/*
====================
MapKey

Map from windows to Doom keynums
====================
*/
int MapKey(int key) {
	int result;
	int modified;
	bool isExtended;

	modified = (key >> 16) & 255;

	if (modified > 127) {
		return 0;
	}

	isExtended = ((key & (1 << 24)) != 0);

	if (isExtended) {
		switch (modified) {
			case 0x35:
				return K_KP_SLASH;
			default:
				break;
		}
	}

	const unsigned char *scanToKey = Sys_GetScanTable();
	result = scanToKey[modified];

	if (isExtended) {
		switch (result) {
			case K_PAUSE:
				return K_KP_NUMLOCK;
			case 0x0D:
				return K_KP_ENTER;
			case 0x2F:
				return K_KP_SLASH;
			case 0xAF:
				return K_KP_PLUS;
			case K_KP_STAR:
				return K_PRINT_SCR;
			case K_ALT:
				return K_RIGHT_ALT;
			default:
				break;
		}
	} else {
		switch (result) {
			case K_HOME:
				return K_KP_HOME;
			case K_UPARROW:
				return K_KP_UPARROW;
			case K_PGUP:
				return K_KP_PGUP;
			case K_LEFTARROW:
				return K_KP_LEFTARROW;
			case K_RIGHTARROW:
				return K_KP_RIGHTARROW;
			case K_END:
				return K_KP_END;
			case K_DOWNARROW:
				return K_KP_DOWNARROW;
			case K_PGDN:
				return K_KP_PGDN;
			case K_INS:
				return K_KP_INS;
			case K_DEL:
				return K_KP_DEL;
			default:
				break;
		}
	}

	return result;
}

void Sys_InitScanTable(void) {
	idStr lang = cvarSystem->GetCVarString("sys_lang");
	if (lang.Length() == 0) {
		lang = "english";
	}

	// Keep legacy Win32 behavior: English maps RightAlt to K_ALT for bind compatibility.
	// Polish joins the list because "Polish (Programmers)" carries the whole
	// accented alphabet on the AltGr layer, and the Brazilian ABNT2, Czech,
	// Hungarian, Turkish Q and Ukrainian layouts put characters there too.
	s_rightAltKey = K_ALT;
	if (lang.Icmp("spanish") == 0 ||
		lang.Icmp("french") == 0 ||
		lang.Icmp("german") == 0 ||
		lang.Icmp("italian") == 0 ||
		lang.Icmp("polish") == 0 ||
		lang.Icmp("brazilian") == 0 ||
		lang.Icmp("czech") == 0 ||
		lang.Icmp("hungarian") == 0 ||
		lang.Icmp("turkish") == 0 ||
		lang.Icmp("ukrainian") == 0) {
		s_rightAltKey = K_RIGHT_ALT;
	}
}

const unsigned char *Sys_GetScanTable(void) {
	return s_scantokey;
}

unsigned char Sys_GetConsoleKey(bool shifted) {
	const SDL_Keymod modState = shifted ? SDL_KMOD_SHIFT : SDL_KMOD_NONE;
	const SDL_Keycode translatedKeycode = SDL_GetKeyFromScancode(SDL_SCANCODE_GRAVE, modState, false);
	const int translatedKey = SDL3_MapKeycode(translatedKeycode);

	if (translatedKey > 0 && translatedKey <= 255) {
		return static_cast<unsigned char>(translatedKey);
	}

	return shifted ? s_scantoshift[41] : s_scantokey[41];
}

unsigned char Sys_MapCharForKey(int key) {
	return static_cast<unsigned char>(key);
}

const char *Sys_GetLocalizedKeyName(int keynum) {
#ifndef ID_DEDICATED
	if (keynum < K_FIRST_SCANCODE || keynum > K_LAST_SCANCODE) {
		return NULL;
	}
	if (SDL_WasInit(SDL_INIT_VIDEO) == 0) {
		return NULL;
	}
	const SDL_Scancode scancode = s_sdlExtendedScancodeMap[keynum - K_FIRST_SCANCODE];
	const SDL_Keycode keycode = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
	const char *name = (keycode != SDLK_UNKNOWN) ? SDL_GetKeyName(keycode) : SDL_GetScancodeName(scancode);
	if (name == NULL || name[0] == '\0') {
		name = SDL_GetScancodeName(scancode);
	}
	if (name == NULL || name[0] == '\0') {
		return NULL;
	}
	static char buffers[8][64];
	static int bufferIndex = 0;
	char *dst = buffers[bufferIndex++ & 7];
	idStr::Copynz(dst, name, sizeof(buffers[0]));
	return dst;
#else
	(void)keynum;
	return NULL;
#endif
}

void IN_ActivateMouse(void) {
	if (!s_sdlWindow || !win32.in_mouse.GetBool() || SDL3_IsMouseCaptured() || SDL3_IsSystemManagedUIKitDriver()) {
		return;
	}

	if (SDL3_IsNativeWaylandVideoDriver()) {
		if (!SDL_SetWindowRelativeMouseMode(s_sdlWindow, true)) {
			common->Printf("SDL3: failed to enable relative mouse mode: %s\n", SDL_GetError());
			return;
		}
		if (!SDL_SetWindowMouseGrab(s_sdlWindow, true)) {
			common->DPrintf("SDL3: native Wayland could not confine mouse pointer; continuing with relative mouse mode: %s\n", SDL_GetError());
		}
		(void)SDL_HideCursor();
		(void)SDL_GetRelativeMouseState(NULL, NULL);
		s_sdlRelativeMouseRemainderX = 0.0f;
		s_sdlRelativeMouseRemainderY = 0.0f;
		win32.mouseGrabbed = SDL3_IsMouseCaptured();
		SDL3_ResetMenuMouseTracking();
		SDL3_UpdateCursorVisibility();
		SDL3_UpdateKeyboardGrab();
		return;
	}

	if (!SDL_SetWindowMouseGrab(s_sdlWindow, true)) {
		common->Printf("SDL3: failed to grab mouse: %s\n", SDL_GetError());
		return;
	}
	if (!SDL_SetWindowRelativeMouseMode(s_sdlWindow, true)) {
		common->Printf("SDL3: failed to enable relative mouse mode: %s\n", SDL_GetError());
		(void)SDL_SetWindowMouseGrab(s_sdlWindow, false);
		return;
	}

	(void)SDL_HideCursor();
	(void)SDL_GetRelativeMouseState(NULL, NULL);
	s_sdlRelativeMouseRemainderX = 0.0f;
	s_sdlRelativeMouseRemainderY = 0.0f;
	win32.mouseGrabbed = SDL3_IsMouseCaptured();
	SDL3_ResetMenuMouseTracking();
	SDL3_UpdateCursorVisibility();
	SDL3_UpdateKeyboardGrab();
}

void IN_DeactivateMouse(void) {
	if (!s_sdlWindow || !SDL3_IsMouseCaptured()) {
		return;
	}

	(void)SDL_SetWindowRelativeMouseMode(s_sdlWindow, false);
	(void)SDL_SetWindowMouseGrab(s_sdlWindow, false);
	if (SDL3_ShouldRouteMenuMouse()) {
		SDL3_SyncSystemMouseToActiveCursor();
	} else {
		SDL3_ResetMenuMouseTracking();
	}
	win32.mouseGrabbed = SDL3_IsMouseCaptured();
	s_haveAbsoluteMousePosition = false;
	s_sdlRelativeMouseRemainderX = 0.0f;
	s_sdlRelativeMouseRemainderY = 0.0f;
	SDL3_UpdateCursorVisibility();
	SDL3_UpdateKeyboardGrab();
}

static void SDL3_PrintMouseCaptureDiagnosticsLine(const char *label) {
	const bool hasWindow = s_sdlWindow != NULL;
	const bool relativeMode = hasWindow && SDL_GetWindowRelativeMouseMode(s_sdlWindow);
	const bool mouseGrab = hasWindow && SDL_GetWindowMouseGrab(s_sdlWindow);
	const bool keyboardGrab = hasWindow && SDL_GetWindowKeyboardGrab(s_sdlWindow);
	const bool captured = SDL3_IsMouseCaptured();

	common->Printf(
		"SDL3 mouse capture diagnostics %s: window=%s videoDriver=%s nativeWayland=%s in_mouse=%s relative=%s grab=%s captured=%s kbdGrab=%s\n",
		label != NULL ? label : "state",
		hasWindow ? "yes" : "no",
		s_sdlVideoDriverName,
		SDL3_IsNativeWaylandVideoDriver() ? "yes" : "no",
		win32.in_mouse.GetBool() ? "on" : "off",
		relativeMode ? "on" : "off",
		mouseGrab ? "on" : "off",
		captured ? "yes" : "no",
		keyboardGrab ? "on" : "off");
}

static void SDL3_MouseCaptureDiagnostics_f(const idCmdArgs &args) {
	int iterations = 1;
	if (args.Argc() > 1) {
		if (idStr::IsNumeric(args.Argv(1))) {
			iterations = idMath::ClampInt(1, 8, atoi(args.Argv(1)));
		} else {
			common->Printf("SDL3 mouse capture diagnostics: ignoring non-numeric repeat count '%s'\n", args.Argv(1));
		}
	}

	common->Printf("SDL3 mouse capture diagnostics: begin repeat=%d\n", iterations);
	SDL3_PrintMouseCaptureDiagnosticsLine("before");
	if (!s_sdlWindow) {
		common->Printf("SDL3 mouse capture diagnostics: skipped; no SDL window is active.\n");
		return;
	}

	for (int iteration = 0; iteration < iterations; ++iteration) {
		common->Printf("SDL3 mouse capture diagnostics: iteration %d/%d\n", iteration + 1, iterations);
		IN_ActivateMouse();
		SDL3_PrintMouseCaptureDiagnosticsLine("after activate");
		IN_DeactivateMouse();
		SDL3_PrintMouseCaptureDiagnosticsLine("after deactivate");
	}
}

void IN_DeactivateMouseIfWindowed(void) {
	if (!win32.cdsFullscreen) {
		IN_DeactivateMouse();
	}
}

void IN_Frame(void) {
	win32.mouseGrabbed = SDL3_IsMouseCaptured();

	bool shouldGrab = true;
	const bool loadingOrInitScreen = SDL3_IsLoadingOrInitScreen();
	const bool routeMenuMouse = SDL3_ShouldRouteMenuMouse();
	const bool consoleActive = console != NULL && console->Active();
	idUserInterface *activeMenuGui = routeMenuMouse ? SDL3_GetActiveMenuGui() : NULL;

	if (activeMenuGui != s_trackedMenuGui || consoleActive != s_trackedConsoleActive) {
		// Match the Alt+Tab recovery path when gameplay/menu transitions swap the
		// active GUI or console overlay without generating a focus event.
		SDL3_InvalidateMenuMouseRouting();
		s_trackedMenuGui = activeMenuGui;
		s_trackedConsoleActive = consoleActive;
	}

#if !defined(OPENQ4_SDL3_POSIX_HOST)
	if (win32.printScreenFocusReleaseUntil != 0) {
		const uint32_t now = static_cast<uint32_t>(GetTickCount());
		if (static_cast<int32_t>(win32.printScreenFocusReleaseUntil - now) > 0) {
			shouldGrab = false;
		} else {
			win32.printScreenFocusReleaseUntil = 0;
		}
	}
#endif

	if (!SDL3_OwnsSystemPointer()) {
		// Covers disabled mouse input and, beyond the focus test below, a window
		// that is hidden or minimized and therefore has no pointer to confine.
		shouldGrab = false;
	}
	if (loadingOrInitScreen || routeMenuMouse || openQ4_IsAnyToolActive()) {
		shouldGrab = false;
	}
	if (!win32.activeApp) {
		// Fullscreen must not bypass compositor focus. Session::Frame requests a
		// grab every tick during gameplay, including frames already queued after
		// focus loss, so keep relative mode disabled until focus is restored.
		shouldGrab = false;
	}

	if (!win32.cdsFullscreen) {
		if (win32.mouseReleased) {
			shouldGrab = false;
		}
		if (win32.movingWindow) {
			shouldGrab = false;
		}
	}

	if (shouldGrab != win32.mouseGrabbed) {
		if (win32.mouseGrabbed) {
			IN_DeactivateMouse();
		} else {
			IN_ActivateMouse();
		}
	}

	if (!VR_HasInputFocus()) {
		s_vrPointerActive = false;
	}
	if (routeMenuMouse && !s_haveMenuMousePosition) {
		// Keep routed mouse state aligned whenever routing activates or is invalidated.
		SDL3_SyncSystemMouseToActiveCursor();
	} else if (!routeMenuMouse && s_menuMouseRouteActive) {
		SDL3_ResetMenuMouseTracking();
	}
	s_menuMouseRouteActive = routeMenuMouse;
	SDL3_UpdateCursorVisibility();
	SDL3_UpdateKeyboardGrab();
	SDL3_UpdateTextInputState();
	SDL3_UpdateLoadingContinueClickthrough();
}

void Sys_GrabMouseCursor(bool grabIt) {
#ifndef ID_DEDICATED
	if (grabIt && !win32.activeApp) {
		// Do not let the per-frame gameplay request consume the release marker;
		// the focus-gained path needs that transition to reacquire explicitly.
		IN_DeactivateMouse();
		return;
	}
	const bool wasMouseReleased = win32.mouseReleased;
	win32.mouseReleased = !grabIt;
	if (!grabIt) {
		// Explicit release requests must win even in fullscreen. IN_Frame keeps
		// normal fullscreen gameplay captured, but focus/background transitions
		// use this API specifically to hand the pointer back to the compositor.
		IN_DeactivateMouse();
		SDL3_UpdateCursorVisibility();
		return;
	}
	if (wasMouseReleased != win32.mouseReleased) {
		IN_Frame();
	}
#else
	(void)grabIt;
#endif
}

void Sys_InitInput(void) {
	common->Printf("\n------- Input Initialization -------\n");
	openq4::NativeInputBeforeWindowChange();
	win32.activeApp = true;
	s_sdlFocusInputReleased = false;
	win32.mouseReleased = false;
	win32.movingWindow = false;
	win32.mouseGrabbed = SDL3_IsMouseCaptured();
	s_menuMouseRouteActive = false;
	s_trackedMenuGui = NULL;
	s_trackedConsoleActive = false;
	SDL3_ResetMenuMouseTracking();
	s_menuMouseInsideWindow = true;
	SDL3_UpdateCursorVisibility();

	SDL3_UpdateTextInputState();

	if (win32.in_mouse.GetBool()) {
		Sys_GrabMouseCursor(false);
		common->Printf("mouse: SDL3 initialized.\n");
	} else {
		common->Printf("Mouse control not active.\n");
	}

	SDL3_InitControllerSubsystems();
	if (in_joystick.GetBool()) {
		if (s_sdlGamepad || s_sdlJoystick) {
			common->Printf("joystick: SDL3 initialized.\n");
		} else {
			common->Printf("joystick: SDL3 initialized (no device detected).\n");
		}
	} else {
		common->Printf("Joystick control not active.\n");
	}

	win32.in_mouse.ClearModified();
	in_joystick.ClearModified();
	in_joystickLowBatteryRumbleThreshold.ClearModified();
	in_joystickLowBatteryRumbleScale.ClearModified();
	in_gyro.ClearModified();
	in_gyroMenuPointer.ClearModified();
	in_gyroSpace.ClearModified();
	in_touchpadMode.ClearModified();
	in_touchpadSensitivity.ClearModified();
	in_touchscreen.ClearModified();
	com_steamDeckAutoFrameCap.ClearModified();
	com_steamDeckFrameCap.ClearModified();
	SDL3_ClearInputQueues();
	common->Printf("------------------------------------\n");
}

void Sys_ShutdownInput(void) {
	openq4::NativeInputBeforeInputBlockerChange();
	IN_DeactivateMouse();

	if (s_sdlWindow && s_sdlTextInputActive) {
		(void)SDL_ClearComposition(s_sdlWindow);
		(void)SDL_StopTextInput(s_sdlWindow);
		s_sdlTextInputActive = false;
	}

	SDL3_ShutdownControllerSubsystems();
	SDL3_ClearInputQueues();
}

void Sys_ClearInputEvents(void) {
	SDL3_ClearInputQueues();
	SDL3_UpdateLoadingContinueClickthrough();
}

// All checked methods acquire SDL storage first, then observe the disposition
// mutex. No disposition method holds that mutex while acquiring SDL storage.
static bool SDL3_DeferredKeyboardKey(int key) {
    return key == K_PRINT_SCR || key == K_CTRL || key == K_ALT || key == K_RIGHT_ALT;
}
static bool SDL3_InputValid(const sdlKeyboardEvent_t& value, const sysKeyboardDisposition_t& tag) {
    return value.key > 0 && value.key < K_LAST_KEY && value.time >= 0 &&
        (tag.Empty() || (Sys_EventDispositionTagCurrent(tag.parent) &&
        (!tag.deferredEmission || (SDL3_DeferredKeyboardKey(value.key) && tag.deferredEmission != tag.parent.emission))));
}
static bool SDL3_InputValid(const sdlMouseEvent_t& value, const sysEventDispositionTag_t& tag) {
    return SDL3_ShouldQueueMousePoll(value.action, value.value) && value.time >= 0 &&
        (tag.Empty() || Sys_EventDispositionTagCurrent(tag));
}
static sysKeyboardInputDisposition_t SDL3_TrackedInput(const sdlKeyboardEvent_t& value, const sysKeyboardDisposition_t& tag) {
    return {value.key, value.down, value.time, tag};
}
static sysMouseInputDisposition_t SDL3_TrackedInput(const sdlMouseEvent_t& value, const sysEventDispositionTag_t& tag) {
    return {value.action, value.value, value.time, tag};
}

bool Sys_QueKeyboardInputWithDisposition(sysKeyboardInputDisposition_t& input) noexcept {
    SDL3_InputStorageLock lock;
    const sdlKeyboardEvent_t value{input.key, input.down, input.time};
    if (input.disposition.Empty() || !SDL3_InputValid(value, input.disposition)) return false;
    const int next = (s_keyboardHead + 1) & SDL3_INPUT_QUEUE_MASK;
    if (next == s_keyboardTail) {
        Sys_InvalidateEventQueue(); return false; // Preserve full ring and caller.
    }
    if (s_inputDispositionHighwater == (std::numeric_limits<std::uint64_t>::max)()) return false;
    s_keyboardQueue[s_keyboardHead] = value;
    s_keyboardDisposition[s_keyboardHead] = input.disposition;
    s_keyboardRetirementSerials[s_keyboardHead] = ++s_inputDispositionHighwater;
    s_keyboardHead = next;
    input = {};
    return true;
}
bool Sys_QueMouseInputWithDisposition(sysMouseInputDisposition_t& input) noexcept {
    SDL3_InputStorageLock lock;
    const sdlMouseEvent_t value{input.action, input.value, input.time};
    if (input.disposition.Empty() || !SDL3_InputValid(value, input.disposition)) return false;
    const int next = (s_mouseHead + 1) & SDL3_INPUT_QUEUE_MASK;
    if (next == s_mouseTail) {
        Sys_InvalidateEventQueue(); return false; // Preserve full ring and caller.
    }
    if (s_inputDispositionHighwater == (std::numeric_limits<std::uint64_t>::max)()) return false;
    s_mouseQueue[s_mouseHead] = value;
    s_mouseDisposition[s_mouseHead] = input.disposition;
    s_mouseRetirementSerials[s_mouseHead] = ++s_inputDispositionHighwater;
    s_mouseHead = next;
    input = {};
    return true;
}

template<class Value, class Tag>
static bool SDL3_PollInputWithDisposition(Value (&queue)[SDL3_INPUT_QUEUE_SIZE], Tag (&tags)[SDL3_INPUT_QUEUE_SIZE],
    std::uint64_t (&serials)[SDL3_INPUT_QUEUE_SIZE], const int& head, int& tail, Value (&polled)[SDL3_INPUT_QUEUE_SIZE], Tag (&polledTags)[SDL3_INPUT_QUEUE_SIZE],
    int& count, sdlInputDispositionState_t& state, sysInputDispositionLane_t lane, sysInputDispositionSlice_t& out) {
    SDL3_InputStorageLock lock;
    const auto epoch = Sys_EventDispositionEpoch(), token = Sys_EventQueueToken();
    if (!epoch || !token || state.checked || count != 0 ||
        s_inputDispositionHighwater == (std::numeric_limits<std::uint64_t>::max)()) return false;
    // Preflight the entire queued inventory before moving any ownership.
    for (int i = tail; i != head; i = (i + 1) & SDL3_INPUT_QUEUE_MASK) {
        if (!SDL3_InputValid(queue[i], tags[i])) return false;
    }
    if (epoch != Sys_EventDispositionEpoch() || token != Sys_EventQueueToken()) return false;
    while (tail != head) {
        polled[count] = queue[tail]; polledTags[count] = tags[tail];
        queue[tail] = {}; tags[tail] = {}; serials[tail] = 0;
        ++count; tail = (tail + 1) & SDL3_INPUT_QUEUE_MASK;
    }
    state.slice = {epoch, token, ++s_inputDispositionHighwater, lane, static_cast<unsigned>(count)};
    state.next = 0; state.checked = true;
    out = state.slice;
    return true;
}
bool Sys_PollKeyboardInputWithDisposition(sysInputDispositionSlice_t& out) noexcept {
    return SDL3_PollInputWithDisposition(s_keyboardQueue, s_keyboardDisposition, s_keyboardRetirementSerials, s_keyboardHead, s_keyboardTail,
        s_polledKeyboard, s_polledKeyboardDisposition, s_polledKeyboardCount, s_keyboardDispositionState,
        sysInputDispositionLane_t::Keyboard, out);
}
bool Sys_PollMouseInputWithDisposition(sysInputDispositionSlice_t& out) noexcept {
    return SDL3_PollInputWithDisposition(s_mouseQueue, s_mouseDisposition, s_mouseRetirementSerials, s_mouseHead, s_mouseTail,
        s_polledMouse, s_polledMouseDisposition, s_polledMouseCount, s_mouseDispositionState,
        sysInputDispositionLane_t::Mouse, out);
}

static bool SDL3_InputSliceCurrent(const sysInputDispositionSlice_t& expected, const sdlInputDispositionState_t& state) {
    return state.checked && expected == state.slice && expected.serial &&
        expected.epoch && expected.epoch == Sys_EventDispositionEpoch() &&
        expected.streamToken && expected.streamToken == Sys_EventQueueToken();
}
template<class Value, class Tag, class Output>
static sysEventTransfer_t SDL3_PeekInputWithDisposition(const sysInputDispositionSlice_t& expected,
    const sdlInputDispositionState_t& state, const Value (&polled)[SDL3_INPUT_QUEUE_SIZE],
    const Tag (&tags)[SDL3_INPUT_QUEUE_SIZE], sysInputDispositionSlot_t& slot, Output& out) {
    SDL3_InputStorageLock lock;
    if (!SDL3_InputSliceCurrent(expected, state)) return sysEventTransfer_t::Refused;
    if (state.next == state.slice.count) return sysEventTransfer_t::Empty;
    if (!SDL3_InputValid(polled[state.next], tags[state.next])) return sysEventTransfer_t::Refused;
    out = SDL3_TrackedInput(polled[state.next], tags[state.next]);
    slot = {state.slice, state.next};
    return sysEventTransfer_t::Ready;
}
template<class Value, class Tag, class Output>
static sysEventTransfer_t SDL3_TakeInputWithDisposition(const sysInputDispositionSlot_t& expected,
    sdlInputDispositionState_t& state, Value (&polled)[SDL3_INPUT_QUEUE_SIZE],
    Tag (&tags)[SDL3_INPUT_QUEUE_SIZE], Output& out) {
    SDL3_InputStorageLock lock;
    if (!SDL3_InputSliceCurrent(expected.slice, state) || expected.index != state.next ||
        state.next >= state.slice.count || !SDL3_InputValid(polled[state.next], tags[state.next]))
        return sysEventTransfer_t::Refused;
    out = SDL3_TrackedInput(polled[state.next], tags[state.next]);
    polled[state.next] = {}; tags[state.next] = {};
    ++state.next;
    return sysEventTransfer_t::Ready;
}
sysEventTransfer_t Sys_PeekKeyboardInputWithDisposition(const sysInputDispositionSlice_t& slice,
    sysInputDispositionSlot_t& slot, sysKeyboardInputDisposition_t& out) noexcept {
    return SDL3_PeekInputWithDisposition(slice, s_keyboardDispositionState, s_polledKeyboard, s_polledKeyboardDisposition, slot, out);
}
sysEventTransfer_t Sys_PeekMouseInputWithDisposition(const sysInputDispositionSlice_t& slice,
    sysInputDispositionSlot_t& slot, sysMouseInputDisposition_t& out) noexcept {
    return SDL3_PeekInputWithDisposition(slice, s_mouseDispositionState, s_polledMouse, s_polledMouseDisposition, slot, out);
}
sysEventTransfer_t Sys_TakeKeyboardInputWithDisposition(const sysInputDispositionSlot_t& slot,
    sysKeyboardInputDisposition_t& out) noexcept {
    return SDL3_TakeInputWithDisposition(slot, s_keyboardDispositionState, s_polledKeyboard, s_polledKeyboardDisposition, out);
}
sysEventTransfer_t Sys_TakeMouseInputWithDisposition(const sysInputDispositionSlot_t& slot,
    sysMouseInputDisposition_t& out) noexcept {
    return SDL3_TakeInputWithDisposition(slot, s_mouseDispositionState, s_polledMouse, s_polledMouseDisposition, out);
}
static bool SDL3_EndInputWithDisposition(const sysInputDispositionSlice_t& expected, sdlInputDispositionState_t& state, int& count) {
    SDL3_InputStorageLock lock;
    if (!SDL3_InputSliceCurrent(expected, state) || state.next != state.slice.count) return false;
    state = {}; count = 0;
    return true;
}
bool Sys_EndKeyboardInputWithDisposition(const sysInputDispositionSlice_t& expected) noexcept {
    return SDL3_EndInputWithDisposition(expected, s_keyboardDispositionState, s_polledKeyboardCount);
}
bool Sys_EndMouseInputWithDisposition(const sysInputDispositionSlice_t& expected) noexcept {
    return SDL3_EndInputWithDisposition(expected, s_mouseDispositionState, s_polledMouseCount);
}


static bool SDL3_RetirementValue(const sdlKeyboardEvent_t& value, const sysKeyboardDisposition_t& tag) {
    return value.key > 0 && value.key < K_LAST_KEY && value.time >= 0 && tag.parent.ShapeValid() &&
        (!tag.deferredEmission || (SDL3_DeferredKeyboardKey(value.key) && tag.deferredEmission != tag.parent.emission));
}
static bool SDL3_RetirementValue(const sdlMouseEvent_t& value, const sysEventDispositionTag_t& tag) {
    return SDL3_ShouldQueueMousePoll(value.action, value.value) && value.time >= 0 && tag.ShapeValid();
}
static openq4::NativeInputHead SDL3_RetirementHead(const sdlKeyboardEvent_t& value, const sysKeyboardDisposition_t& tag,
    openq4::NativeInputLane lane, std::uint64_t serial, unsigned slot) {
    return {lane, serial, slot, tag.parent, {SE_KEY, value.key, value.down ? 1 : 0, value.time, 0, 0, tag.deferredEmission}};
}
static openq4::NativeInputHead SDL3_RetirementHead(const sdlMouseEvent_t& value, const sysEventDispositionTag_t& tag,
    openq4::NativeInputLane lane, std::uint64_t serial, unsigned slot) {
    return {lane, serial, slot, tag, {SE_MOUSE, value.action, value.value, value.time, 0, 0, 0}};
}
// Caller already owns SDL storage. No Source lookup, active epoch requirement,
// native callback or mutation; legacy slices and untagged prefixes obstruct.
template<class Value, class Tag>
static sysEventTransfer_t SDL3_PeekRetirementInput(const sdlInputDispositionState_t& state, int count,
    const Value (&polled)[SDL3_INPUT_QUEUE_SIZE], const Tag (&polledTags)[SDL3_INPUT_QUEUE_SIZE],
    const Value (&queue)[SDL3_INPUT_QUEUE_SIZE], const Tag (&tags)[SDL3_INPUT_QUEUE_SIZE],
    const std::uint64_t (&serials)[SDL3_INPUT_QUEUE_SIZE], int head, int tail,
    openq4::NativeInputLane lane, openq4::NativeInputHead& out) {
    if (!Sys_EventDispositionBoundThread()) return sysEventTransfer_t::Refused;
    if (state.checked) {
        if (count < 0 || state.slice.count != static_cast<unsigned>(count) || state.slice.count > SDL3_INPUT_QUEUE_SIZE ||
            !state.slice.serial || state.next > state.slice.count) return sysEventTransfer_t::Refused;
        if (state.next == state.slice.count) return sysEventTransfer_t::Empty; // Exact empty End precedes ring access.
        if (!SDL3_RetirementValue(polled[state.next], polledTags[state.next])) return sysEventTransfer_t::Refused;
        const auto candidate = SDL3_RetirementHead(polled[state.next], polledTags[state.next], lane, state.slice.serial, state.next);
        const auto expectedLane = lane == openq4::NativeInputLane::Keyboard ? sysInputDispositionLane_t::Keyboard : sysInputDispositionLane_t::Mouse;
        if (state.slice.lane != expectedLane || state.slice.epoch != candidate.tag.dispatchEpoch ||
            state.slice.streamToken != candidate.tag.streamToken) return sysEventTransfer_t::Refused;
        out = candidate;
        return sysEventTransfer_t::Ready;
    }
    if (count != 0) return sysEventTransfer_t::Refused; // Unread legacy slice ownership is not inferred.
    if (head == tail) return sysEventTransfer_t::Empty;
    if (!serials[tail] || !SDL3_RetirementValue(queue[tail], tags[tail])) return sysEventTransfer_t::Refused;
    out = SDL3_RetirementHead(queue[tail], tags[tail], lane, serials[tail], static_cast<unsigned>(tail));
    return sysEventTransfer_t::Ready;
}
template<class Value, class Tag, class Output>
static sysEventTransfer_t SDL3_TakeRetirementInput(sdlInputDispositionState_t& state, int count,
    Value (&polled)[SDL3_INPUT_QUEUE_SIZE], Tag (&polledTags)[SDL3_INPUT_QUEUE_SIZE],
    Value (&queue)[SDL3_INPUT_QUEUE_SIZE], Tag (&tags)[SDL3_INPUT_QUEUE_SIZE],
    std::uint64_t (&serials)[SDL3_INPUT_QUEUE_SIZE], int head, int& tail, openq4::NativeInputLane lane,
    openq4::NativeInputRoute& route, const openq4::NativeInputRoute::CancellationPermit& permit, Output& out) {
    openq4::NativeInputHead actual;
    const auto status = SDL3_PeekRetirementInput(state,count,polled,polledTags,queue,tags,serials,head,tail,lane,actual);
    if (status != sysEventTransfer_t::Ready) return status;
    if (!route.AllowsCancellation(permit,actual)) return sysEventTransfer_t::Refused;
    if (state.checked) {
        const auto owned = SDL3_TrackedInput(polled[state.next],polledTags[state.next]);
        polled[state.next] = {}; polledTags[state.next] = {}; ++state.next;
        out = owned;
    } else {
        const auto owned = SDL3_TrackedInput(queue[tail],tags[tail]);
        queue[tail] = {}; tags[tail] = {}; serials[tail] = 0;
        tail = (tail + 1) & SDL3_INPUT_QUEUE_MASK;
        out = owned;
    }
    return sysEventTransfer_t::Ready;
}
sysEventTransfer_t Sys_PeekKeyboardInputForRetirement(openq4::NativeInputHead& out) noexcept {
    SDL3_InputStorageLock lock;
    return SDL3_PeekRetirementInput(s_keyboardDispositionState,s_polledKeyboardCount,s_polledKeyboard,s_polledKeyboardDisposition,
        s_keyboardQueue,s_keyboardDisposition,s_keyboardRetirementSerials,s_keyboardHead,s_keyboardTail,openq4::NativeInputLane::Keyboard,out);
}
sysEventTransfer_t Sys_PeekMouseInputForRetirement(openq4::NativeInputHead& out) noexcept {
    SDL3_InputStorageLock lock;
    return SDL3_PeekRetirementInput(s_mouseDispositionState,s_polledMouseCount,s_polledMouse,s_polledMouseDisposition,
        s_mouseQueue,s_mouseDisposition,s_mouseRetirementSerials,s_mouseHead,s_mouseTail,openq4::NativeInputLane::Mouse,out);
}
sysEventTransfer_t Sys_TakeKeyboardInputForRetirement(openq4::NativeInputRoute& route,
    const openq4::NativeInputRoute::CancellationPermit& permit, sysKeyboardInputDisposition_t& out) noexcept {
    SDL3_InputStorageLock lock;
    return SDL3_TakeRetirementInput(s_keyboardDispositionState,s_polledKeyboardCount,s_polledKeyboard,s_polledKeyboardDisposition,
        s_keyboardQueue,s_keyboardDisposition,s_keyboardRetirementSerials,s_keyboardHead,s_keyboardTail,openq4::NativeInputLane::Keyboard,route,permit,out);
}
sysEventTransfer_t Sys_TakeMouseInputForRetirement(openq4::NativeInputRoute& route,
    const openq4::NativeInputRoute::CancellationPermit& permit, sysMouseInputDisposition_t& out) noexcept {
    SDL3_InputStorageLock lock;
    return SDL3_TakeRetirementInput(s_mouseDispositionState,s_polledMouseCount,s_polledMouse,s_polledMouseDisposition,
        s_mouseQueue,s_mouseDisposition,s_mouseRetirementSerials,s_mouseHead,s_mouseTail,openq4::NativeInputLane::Mouse,route,permit,out);
}
static bool SDL3_EndRetirementInput(const sysInputDispositionSlice_t& expected, sdlInputDispositionState_t& state, int& count) {
    SDL3_InputStorageLock lock;
    if (!Sys_EventDispositionBoundThread() || !state.checked || !expected.serial || expected != state.slice ||
        count < 0 || expected.count != static_cast<unsigned>(count) || state.next != expected.count) return false;
    state = {}; count = 0;
    return true; // Empty metadata only, never a receipt for queued input.
}
bool Sys_EndKeyboardInputForRetirement(const sysInputDispositionSlice_t& expected) noexcept {
    return SDL3_EndRetirementInput(expected,s_keyboardDispositionState,s_polledKeyboardCount);
}
bool Sys_EndMouseInputForRetirement(const sysInputDispositionSlice_t& expected) noexcept {
    return SDL3_EndRetirementInput(expected,s_mouseDispositionState,s_polledMouseCount);
}

int Sys_PollKeyboardInputEvents(void) {
    SDL3_InputStorageLock lock;
    if (s_keyboardDispositionState.checked) { Sys_InvalidateEventQueue(); return 0; }
    s_polledKeyboardCount = 0;
    while (s_keyboardTail != s_keyboardHead && s_polledKeyboardCount < SDL3_INPUT_QUEUE_SIZE) {
        if (!s_keyboardDisposition[s_keyboardTail].Empty()) { Sys_InvalidateEventQueue(); break; }
        s_polledKeyboard[s_polledKeyboardCount] = s_keyboardQueue[s_keyboardTail];
        s_polledKeyboardDisposition[s_polledKeyboardCount] = {};
        s_keyboardQueue[s_keyboardTail] = {};
        s_keyboardRetirementSerials[s_keyboardTail] = 0;
        ++s_polledKeyboardCount;
        s_keyboardTail = (s_keyboardTail + 1) & SDL3_INPUT_QUEUE_MASK;
    }
    return s_polledKeyboardCount;
}

int Sys_ReturnKeyboardInputEvent(const int n, int &ch, bool &state) {
    sdlKeyboardEvent_t value{};
    {
        SDL3_InputStorageLock lock;
        if (s_keyboardDispositionState.checked) {
            Sys_InvalidateEventQueue(); ch = 0; state = false; return 0;
        }
        if (n < 0 || n >= s_polledKeyboardCount) { ch = 0; state = false; return 0; }
        if (!s_polledKeyboardDisposition[n].Empty()) {
            Sys_InvalidateEventQueue(); ch = 0; state = false; return 0;
        }
        value = s_polledKeyboard[n];
    }
    ch = value.key; state = value.down;
    if (ch <= 0 || ch >= K_LAST_KEY) { ch = 0; state = false; return 0; }
    if (SDL3_DeferredKeyboardKey(ch)) Sys_QueEvent(value.time, SE_KEY, ch, state, 0, NULL);
    return ch;
}

void Sys_EndKeyboardInputEvents(void) {
    SDL3_InputStorageLock lock;
    if (s_keyboardDispositionState.checked) { Sys_InvalidateEventQueue(); return; }
    s_polledKeyboardCount = 0;
}

int Sys_PollMouseInputEvents(void) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
    (void)Sys_SDL_PumpEvents();
#endif
    SDL3_InputStorageLock lock;
    if (s_mouseDispositionState.checked) { Sys_InvalidateEventQueue(); return 0; }
    s_polledMouseCount = 0;
    while (s_mouseTail != s_mouseHead && s_polledMouseCount < SDL3_INPUT_QUEUE_SIZE) {
        if (!s_mouseDisposition[s_mouseTail].Empty()) { Sys_InvalidateEventQueue(); break; }
        s_polledMouse[s_polledMouseCount] = s_mouseQueue[s_mouseTail];
        s_polledMouseDisposition[s_polledMouseCount] = {};
        s_mouseQueue[s_mouseTail] = {};
        s_mouseRetirementSerials[s_mouseTail] = 0;
        ++s_polledMouseCount;
        s_mouseTail = (s_mouseTail + 1) & SDL3_INPUT_QUEUE_MASK;
    }
    return s_polledMouseCount;
}

int Sys_ReturnMouseInputEvent(const int n, int &action, int &value) {
    SDL3_InputStorageLock lock;
    if (s_mouseDispositionState.checked) {
        Sys_InvalidateEventQueue(); action = 0; value = 0; return 0;
    }
    if (n < 0 || n >= s_polledMouseCount) { action = 0; value = 0; return 0; }
    if (!s_polledMouseDisposition[n].Empty()) {
        Sys_InvalidateEventQueue(); action = 0; value = 0; return 0;
    }
    action = s_polledMouse[n].action; value = s_polledMouse[n].value;
    if (!SDL3_ShouldQueueMousePoll(action, value)) { action = 0; value = 0; return 0; }
    return 1;
}

void Sys_EndMouseInputEvents(void) {
    SDL3_InputStorageLock lock;
    if (s_mouseDispositionState.checked) { Sys_InvalidateEventQueue(); return; }
    s_polledMouseCount = 0;
}

int Sys_PollJoystickInputEvents(void) {
	if (!in_joystick.GetBool()) {
		s_polledJoystickCount = 0;
		return 0;
	}

	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	s_polledJoystickCount = 0;
	for (int axis = 0; axis < MAX_JOYSTICK_AXIS; ++axis) {
		s_polledJoystick[s_polledJoystickCount].axis = axis;
		s_polledJoystick[s_polledJoystickCount].value = SDL3_ReadJoystickAxis(axis);
		s_polledJoystickCount++;
	}
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);

	return s_polledJoystickCount;
}

int Sys_ReturnJoystickInputEvent(const int n, int &axis, int &value) {
	if (n < 0 || n >= s_polledJoystickCount) {
		axis = 0;
		value = 0;
		return 0;
	}

	axis = s_polledJoystick[n].axis;
	value = s_polledJoystick[n].value;
	return 1;
}

void Sys_EndJoystickInputEvents(void) {
}

bool Sys_GetJoystickAxisState(int axis, int &value) {
	if (!in_joystick.GetBool() || axis < 0 || axis >= MAX_JOYSTICK_AXIS) {
		value = 0;
		return false;
	}

	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	value = SDL3_ReadJoystickAxis(axis);
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);

	return true;
}

/*
===============
Sys_GetGyroLook

openQ4 (PAD-04): the view rotation gyro motion has earned since the usercmd
last took it, in degrees of the engine's view angles (yaw to the left, pitch
downwards), with the gyro's own ratio and inversion applied. The usercmd
consumes it; the late-look path peeks.
===============
*/
bool Sys_GetGyroLook(float &yaw, float &pitch, bool consume) {
	Sys_EnterCriticalSection(CRITICAL_SECTION_ONE);
	yaw = s_gyroLookYaw;
	pitch = s_gyroLookPitch;
	if (consume) {
		s_gyroLookYaw = 0.0f;
		s_gyroLookPitch = 0.0f;
	}
	Sys_LeaveCriticalSection(CRITICAL_SECTION_ONE);
	return yaw != 0.0f || pitch != 0.0f;
}

/*
===============
Sys_SetJoystickTriggerRumble

openQ4 (PAD-08): the trigger motors, on controllers that have them. Under
in_joystickRumble, its strength and its low-battery cap, with a switch of
its own.
===============
*/
bool Sys_HasScreenKeyboardSupport(void) {
	return SDL_HasScreenKeyboardSupport();
}

void Sys_StartControllerRumbleTest(void) {
	if (!in_joystick.GetBool() || !s_sdlGamepad) {
		return;
	}
	SDL3_StopControllerRumble();
	s_rumbleTestStart = Sys_Milliseconds();
	if (s_rumbleTestStart == 0) {
		s_rumbleTestStart = 1;
	}
	s_rumbleTestStep = 0;
	common->Printf("controller: rumble test\n");
}

bool Sys_GetControllerTestState(controllerTestState_t &state) {
	memset(&state, 0, sizeof(state));
	if (!in_joystick.GetBool() || !s_sdlGamepad) {
		return false;
	}
	state.present = true;
	state.leftX = SDL3_ClampRange(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f, -1.0f, 1.0f);
	state.leftY = SDL3_ClampRange(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f, -1.0f, 1.0f);
	state.rightX = SDL3_ClampRange(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f, -1.0f, 1.0f);
	state.rightY = SDL3_ClampRange(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f, -1.0f, 1.0f);
	state.leftTrigger = SDL3_ClampUnit(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 32767.0f);
	state.rightTrigger = SDL3_ClampUnit(SDL_GetGamepadAxis(s_sdlGamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 32767.0f);
	for (int button = 0; button < SDL_GAMEPAD_BUTTON_COUNT; ++button) {
		const int key = SDL3_MapGamepadButton(static_cast<Uint8>(button));
		if (key >= K_JOY1 && key - K_JOY1 < 32 && SDL_GetGamepadButton(s_sdlGamepad, static_cast<SDL_GamepadButton>(button))) {
			state.buttons |= 1u << (key - K_JOY1);
		}
	}
	// the triggers press as buttons past Trigger Press: the left is K_JOY16
	const float threshold = SDL3_ClampUnit(in_joystickTriggerThreshold.GetFloat());
	if (state.leftTrigger > 0.0f && state.leftTrigger >= threshold) {
		state.buttons |= 1u << (K_JOY16 - K_JOY1);
	}
	if (state.rightTrigger > 0.0f && state.rightTrigger >= threshold) {
		state.buttons |= 1u << (K_JOY15 - K_JOY1);
	}
	state.hasGyro = SDL_GamepadHasSensor(s_sdlGamepad, SDL_SENSOR_GYRO);
	state.hasRumble = SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN);
	state.hasTriggerRumble = SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN);
	state.steamInput = SDL_GetGamepadSteamHandle(s_sdlGamepad) != 0 &&
		(!state.hasGyro || SDL_GetNumGamepadTouchpads(s_sdlGamepad) <= 0);
	const int gyroAge = Sys_Milliseconds() - s_gyroTestTime;
	if (state.hasGyro && gyroAge >= 0 && gyroAge < 100) {
		state.gyroYaw = s_gyroTestYaw;
		state.gyroPitch = s_gyroTestPitch;
	}
	state.motor = s_rumbleTestStep;
	return true;
}

bool Sys_SetJoystickTriggerRumble(float left, float right, int durationMsec) {
	if (s_rumbleTestStart != 0) {
		return false;
	}
	if (!in_joystick.GetBool() || !in_joystickRumble.GetBool() || !in_joystickTriggerRumble.GetBool() || durationMsec <= 0 ||
			!SDL3_ActiveGamepadHas(SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN)) {
		return false;
	}
	const float scale = SDL3_GetEffectiveRumbleScale();
	const Uint16 leftLevel = SDL3_ClampRumbleValue(SDL3_ClampUnit(left) * scale);
	const Uint16 rightLevel = SDL3_ClampRumbleValue(SDL3_ClampUnit(right) * scale);
	const int now = Sys_Milliseconds();
	const int untilTime = now + durationMsec;
	if (leftLevel == s_triggerRumbleLeft && rightLevel == s_triggerRumbleRight && now < s_triggerRumbleUntilTime &&
			now < s_triggerRumbleLastUpdateTime + SDL3_RUMBLE_DEBOUNCE_MSEC &&
			untilTime <= s_triggerRumbleUntilTime + SDL3_RUMBLE_DEBOUNCE_MSEC) {
		return true;
	}
	if (!SDL_RumbleGamepadTriggers(s_sdlGamepad, leftLevel, rightLevel, static_cast<Uint32>(durationMsec))) {
		return false;
	}
	s_triggerRumbleLeft = leftLevel;
	s_triggerRumbleRight = rightLevel;
	s_triggerRumbleUntilTime = untilTime;
	s_triggerRumbleLastUpdateTime = now;
	return true;
}

// What the active controller's light and trigger feel follow; the game says
// it every frame of play, and SDL3_UpdateControllerFeedback applies it.
void Sys_SetControllerPlayerState(int weaponFeel, int health, int team) {
	s_feedbackFeel = idMath::ClampInt(CONTROLLER_FEEL_NONE, CONTROLLER_FEEL_BEAM, weaponFeel);
	s_feedbackHealth = health;
	s_feedbackTeam = team;
	s_feedbackStateTime = Sys_Milliseconds();
}

bool Sys_SetJoystickRumble(float lowFrequency, float highFrequency, int durationMsec) {
	const int now = Sys_Milliseconds();
	if (s_rumbleTestStart != 0) {
		return false;
	}

	if (!in_joystick.GetBool() || !in_joystickRumble.GetBool() || durationMsec <= 0) {
		if (s_joystickRumbleActive) {
			SDL3_StopControllerRumble();
		}
		return false;
	}

	if (!SDL3_HasRumbleTarget()) {
		SDL3_ResetRumbleState();
		return false;
	}

	const float scale = SDL3_GetEffectiveRumbleScale();
	const Uint16 low = SDL3_ClampRumbleValue(SDL3_ClampUnit(lowFrequency) * scale);
	const Uint16 high = SDL3_ClampRumbleValue(SDL3_ClampUnit(highFrequency) * scale);
	if (low == 0 && high == 0) {
		if (s_joystickRumbleActive) {
			SDL3_StopControllerRumble();
		}
		return true;
	}

	SDL3_ResetExpiredRumbleState(now);

	const int untilTime = now + durationMsec;
	if (SDL3_ShouldSkipRumbleUpdate(low, high, now, untilTime)) {
		return true;
	}

	if (!SDL3_SendControllerRumble(low, high, static_cast<Uint32>(durationMsec))) {
		SDL3_ResetRumbleState();
		return false;
	}

	s_joystickRumbleActive = true;
	s_joystickRumbleLow = low;
	s_joystickRumbleHigh = high;
	s_joystickRumbleUntilTime = untilTime;
	s_joystickRumbleLastUpdateTime = now;
	return true;
}

#ifndef ID_DEDICATED
void Sys_PostVRControllerKey(int key, bool down) {
	const int eventTime = Sys_Milliseconds();
	if (key >= K_MOUSE1 && key <= K_MOUSE8) {
		// the menu pointer clicks like the mouse, never through the usercmd poll
		SDL3_QueueMouseButtonEvent(key, down, eventTime, false);
		return;
	}
	SDL3_PostControllerKeyEvent(key, down, eventTime);
}

// The virtual screen shows the window's whole 2D viewport, which menus lay out
// for, so the pointer becomes the window position the mouse would have there.
bool Sys_PostVRPointer(bool onScreen, float u, float v) {
	const int eventTime = Sys_Milliseconds();
	if (console != NULL && console->Active()) {
		s_vrPointerActive = false;
		return false;
	}
	if (!onScreen || !std::isfinite(u) || !std::isfinite(v)) {
		s_vrPointerActive = false;
		if (RetainedUI_IsOpen()) {
			retainedUIInput_t leave;
			leave.kind = retainedUIInput_t::POINTER_LEAVE;
			RetainedUI_QueueInput(leave, eventTime);
		}
		return false;
	}
	sdl3GuiMouseTransform_t transform;
	if (!SDL3_BuildGuiMouseTransform(transform)) {
		s_vrPointerActive = false;
		return false;
	}
	const float windowX = (transform.drawAreaX + idMath::ClampFloat(0.0f, 1.0f, u) * transform.drawAreaWidth) * transform.pixelToWindowX;
	const float windowY = (transform.drawAreaY + idMath::ClampFloat(0.0f, 1.0f, v) * transform.drawAreaHeight) * transform.pixelToWindowY;
	// The pointer is a controller in the player's hand: prompts name its
	// buttons, never a keyboard's (a retained menu's pointer and clicks bypass
	// the main event loop that otherwise tells the families apart).
	idKeyInput::PreliminaryJoystickEvent(127);
	if (RetainedUI_IsOpen()) {
		s_vrPointerActive = true;
		SDL3_QueueRetainedPointer(windowX, windowY, eventTime);
		return true;
	}
	idUserInterface *activeGui = SDL3_GetActiveMenuGui();
	float cursorX = 0.0f;
	float cursorY = 0.0f;
	if (activeGui == NULL || !SDL3_MapWindowMouseToGuiCursor(windowX, windowY, cursorX, cursorY)) {
		s_vrPointerActive = false;
		return false;
	}
	s_vrPointerActive = true;
	// Keep menu mouse tracking aligned with the VR pointer without resetting it,
	// so IN_Frame does not sync/warp the desktop OS mouse back to the old cursor.
	SDL3_SetMenuMouseTrackingPosition(cursorX, cursorY);
	const int dx = static_cast<int>(roundf(cursorX - activeGui->CursorX()));
	const int dy = static_cast<int>(roundf(cursorY - activeGui->CursorY()));
	if (dx != 0 || dy != 0) {
		Sys_QueEvent(eventTime, SE_MOUSE, dx, dy, 0, NULL);
	}
	return true;
}
#endif












void GLimp_PreserveWindowOnShutdown(bool preserve) {
	s_preserveWindowOnShutdown = preserve;
}





/*
===========================================================

SMP acceleration

===========================================================
*/

#if !defined(OPENQ4_SDL3_POSIX_HOST)
static DWORD WINAPI GLimp_RenderThreadWrapper(LPVOID) {
	if (win32.glimpRenderThread != NULL) {
		win32.glimpRenderThread();
	}
	(void)SDL_GL_MakeCurrent(s_sdlWindow, NULL);
	return 0;
}
#endif

bool GLimp_SpawnRenderThread(void (*function)(void)) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
	(void)function;
	return false;
#else
	SYSTEM_INFO info;

	GetSystemInfo(&info);
	if (info.dwNumberOfProcessors < 2) {
		return false;
	}

	win32.renderCommandsEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
	win32.renderCompletedEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
	win32.renderActiveEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (!win32.renderCommandsEvent || !win32.renderCompletedEvent || !win32.renderActiveEvent) {
		if (win32.renderCommandsEvent) { CloseHandle(win32.renderCommandsEvent); win32.renderCommandsEvent = NULL; }
		if (win32.renderCompletedEvent) { CloseHandle(win32.renderCompletedEvent); win32.renderCompletedEvent = NULL; }
		if (win32.renderActiveEvent) { CloseHandle(win32.renderActiveEvent); win32.renderActiveEvent = NULL; }
		common->Warning("GLimp_SpawnRenderThread: CreateEvent failed");
		return false;
	}
	win32.glimpRenderThread = function;

	win32.renderThreadHandle = CreateThread(
		NULL,
		0,
		GLimp_RenderThreadWrapper,
		NULL,
		0,
		&win32.renderThreadId);

	if (!win32.renderThreadHandle) {
		CloseHandle(win32.renderCommandsEvent); win32.renderCommandsEvent = NULL;
		CloseHandle(win32.renderCompletedEvent); win32.renderCompletedEvent = NULL;
		CloseHandle(win32.renderActiveEvent); win32.renderActiveEvent = NULL;
		common->Error("GLimp_SpawnRenderThread: failed");
	}

	SetThreadPriority(win32.renderThreadHandle, THREAD_PRIORITY_ABOVE_NORMAL);
	return true;
#endif
}

void *GLimp_BackEndSleep(void) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
	return NULL;
#else
	void *data;

	ResetEvent(win32.renderActiveEvent);
	SetEvent(win32.renderCompletedEvent);
	WaitForSingleObject(win32.renderCommandsEvent, INFINITE);

	ResetEvent(win32.renderCompletedEvent);
	ResetEvent(win32.renderCommandsEvent);
	data = win32.smpData;
	SetEvent(win32.renderActiveEvent);

	return data;
#endif
}

void GLimp_FrontEndSleep(void) {
#if !defined(OPENQ4_SDL3_POSIX_HOST)
	WaitForSingleObject(win32.renderCompletedEvent, INFINITE);
#endif
}

void GLimp_WakeBackEnd(void *data) {
#if defined(OPENQ4_SDL3_POSIX_HOST)
	(void)data;
#else
	int r;

	win32.smpData = data;
	r = WaitForSingleObject(win32.renderActiveEvent, 0);
	if (r == WAIT_OBJECT_0) {
		common->FatalError("GLimp_WakeBackEnd: already signaled");
	}

	r = WaitForSingleObject(win32.renderCommandsEvent, 0);
	if (r == WAIT_OBJECT_0) {
		common->FatalError("GLimp_WakeBackEnd: commands already signaled");
	}

	SetEvent(win32.renderCommandsEvent);

	r = WaitForSingleObject(win32.renderActiveEvent, 5000);
	if (r == WAIT_TIMEOUT) {
		common->FatalError("GLimp_WakeBackEnd: WAIT_TIMEOUT");
	}
#endif
}

/*
===============================================================================

	Phase B5b window services: the engine-owned half of the window/context
	seam (docs/dev/archive/2026-10-18/plans/2026-07-16-vulkan-renderer-phase-b.md). The context
	half lives in renderer/OpenGL/gl_ContextSDL3.cpp and drives these
	callbacks; at Phase B8 they cross the renderer-module boundary through
	renderImport_t.windowServices.

===============================================================================
*/

static bool s_teardownPreserveWindow = false;

static void SDL3_FillWindowInfo(renderModuleWindowInfo_t *outInfo) {
	memset(outInfo, 0, sizeof(*outInfo));
	outInfo->hasWindow = s_sdlWindow != NULL;
	outInfo->sdlWindow = s_sdlWindow;
#if !defined(OPENQ4_SDL3_POSIX_HOST)
	outInfo->nativeWindowHandle = win32.hWnd;
	outInfo->nativeDisplayHandle = win32.hDC;
#endif
	outInfo->pixelWidth = engineWindowState.vidWidth;
	outInfo->pixelHeight = engineWindowState.vidHeight;
	outInfo->uiViewportX = engineWindowState.uiViewportX;
	outInfo->uiViewportY = engineWindowState.uiViewportY;
	outInfo->uiViewportWidth = engineWindowState.uiViewportWidth;
	outInfo->uiViewportHeight = engineWindowState.uiViewportHeight;
}

static void SDL3_ParmsFromWindowParms(const renderWindowParms_t *src, glimpParms_t &dst) {
	memset(&dst, 0, sizeof(dst));
	dst.width = src->width;
	dst.height = src->height;
	dst.fullScreen = src->fullScreen;
	dst.borderless = src->borderless;
	dst.hiddenWindow = src->hiddenWindow;
	dst.stereo = src->stereo;
	dst.displayHz = src->displayHz;
	dst.multiSamples = src->multiSamples;
}

static void SDL3_ApplyFramebufferDesc(const renderFramebufferDesc_t *desc) {
	SDL_GL_ResetAttributes();
	(void)SDL_GL_SetAttribute(SDL_GL_RED_SIZE, desc->redBits);
	(void)SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, desc->greenBits);
	(void)SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, desc->blueBits);
	(void)SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, desc->alphaBits);
	(void)SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, desc->depthBits);
	(void)SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, desc->stencilBits);
	(void)SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, desc->doubleBuffer ? 1 : 0);
	if (desc->stereo) {
		(void)SDL_GL_SetAttribute(SDL_GL_STEREO, 1);
	}
	if (desc->multiSamples > 1) {
		(void)SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
		(void)SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, desc->multiSamples);
#if defined(_WIN32)
		// Prevent WGL from dropping an unsupported hardware MSAA count onto a
		// software GDI Generic pixel format before the MSAA fallback loop runs.
		(void)SDL_GL_SetAttribute(SDL_GL_ACCELERATED_VISUAL, 1);
#endif
	}
	if (desc->glESProfile) {
		// An ES context is always an explicit version request: there is no
		// meaningful "unversioned ES" and SDL must know before it picks a
		// driver, because on desktop this routes through EGL/ANGLE rather
		// than the platform's desktop-GL path.
		(void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, desc->glMajor);
		(void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, desc->glMinor);
		(void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
	} else if (desc->explicitGLVersion) {
		(void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, desc->glMajor);
		(void)SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, desc->glMinor);
		(void)SDL_GL_SetAttribute(
			SDL_GL_CONTEXT_PROFILE_MASK,
			desc->glCoreProfile ? SDL_GL_CONTEXT_PROFILE_CORE : SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
	}
	(void)SDL_GL_SetAttribute(
		SDL_GL_CONTEXT_FLAGS,
		desc->glDebugContext ? SDL_GL_CONTEXT_DEBUG_FLAG : 0);
}

static bool SDL3_WindowServices_PrepareWindowSystem(void) {
	SDL3_SetMouseHintDefaults();
	Sys_SDL_ApplyVideoHintDefaults();

	if (!s_sdlVideoReferenceHeld) {
		// SDL video initialization is reference counted. The game renderer must
		// acquire its own reference instead of adopting the splash/console ref;
		// otherwise the window teardown can invalidate their cached SDL objects.
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
			common->Printf("SDL3: failed to initialize video subsystem: %s\n", SDL_GetError());
			return false;
		}
		openq4::NativeInputBeforeWindowChange();
		s_sdlVideoReferenceHeld = true;
	}
	SDL3_RegisterLifecycleEventWatch();
	SDL3_UpdateVideoDriverProfile();
	SDL3_PrintVideoDriverSummary();
	SDL3_PrintGraphicsBridgeSummary();
	SDL3_ApplySteamDeckPerformanceDefaults();

	if (!s_sdlDiagnosticCommandsRegistered) {
		cmdSystem->AddCommand("listDisplays", SDL3_ListDisplays_f, CMD_FL_SYSTEM, "lists SDL3 displays and monitor indices");
		cmdSystem->AddCommand("listDisplayModes", SDL3_ListDisplayModes_f, CMD_FL_SYSTEM, "lists SDL3 fullscreen display modes (optional display index)");
		cmdSystem->AddCommand("listControllers", SDL3_ListControllers_f, CMD_FL_SYSTEM, "lists SDL3 controller, sensor, touchpad, and battery diagnostics");
		cmdSystem->AddCommand("inputStats", SDL3_InputStats_f, CMD_FL_SYSTEM, "shows how many mouse reports and controller axis events the input layer received and how few it processed; inputStats reset starts the count again");
		cmdSystem->AddCommand("calibrateGyro", SDL3_CalibrateGyro_f, CMD_FL_SYSTEM, "measures the active controller's gyro bias: hold it still for two seconds");
		cmdSystem->AddCommand("virtualController", SDL3_VirtualController_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "development: attach and drive SDL virtual controllers inside this process, so the controller layer can be tested without hardware or operating-system input; requires cheats");
		cmdSystem->AddCommand("sdl3MouseCaptureDiagnostics", SDL3_MouseCaptureDiagnostics_f, CMD_FL_SYSTEM, "toggles SDL3 mouse capture and prints backend state; optional repeat count is clamped to 1..8");
		cmdSystem->AddCommand("windowMinimizeTest", SDL3_WindowMinimizeTest_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "development: minimize the game window, as leaving full screen does, so the frame cap of a window that shows nothing can be measured without input; requires cheats");
		cmdSystem->AddCommand("windowFocusTest", SDL3_WindowFocusTest_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "development: request foreground focus once for an already visible windowed game window, or use report to identify it without changing focus; requires cheats and separate permission when automated");
		cmdSystem->AddCommand("testLowMemoryNotice", SDL3_TestLowMemoryNotice_f, CMD_FL_SYSTEM, "pushes an operating-system low-memory event through SDL, as Android and iOS deliver one; an optional Android onTrimMemory level goes with it");
		s_sdlDiagnosticCommandsRegistered = true;
	}

	if (!s_sdlDisplaySummaryLogged) {
		SDL3_PrintDisplayList();
		s_sdlDisplaySummaryLogged = true;
	}

	SDL3_InitDesktopMode();
	return true;
}

// which API the live window was created for; a preserved window of the
// wrong kind cannot be reused across a renderer-API switch
static int s_sdlWindowSurfaceKind = RENDER_SURFACE_GL;

#if defined(OPENQ4_SDL3_DARWIN_HOST)
// macOS has no system Vulkan driver; the renderer runs on MoltenVK, a
// Vulkan-on-Metal translation layer shipped inside the package. SDL's own
// search list already starts at @executable_path/../Frameworks/libMoltenVK.dylib,
// but loose (non-app-bundle) binaries may stage the library either beside the
// executable or in a Frameworks child directory. The renderer module must end
// up on the SAME image SDL creates the surface with. Pinning the resolved path
// removes both hazards. A system Vulkan loader, when the user has the SDK
// installed, still wins: the hint is only set when a bundled dylib is present.
static void SDL3_PinBundledMoltenVKLibrary(void) {
	if (SDL_GetHint(SDL_HINT_VULKAN_LIBRARY) != NULL) {
		return;
	}

	idStr exeDir = Sys_EXEPath();
	exeDir.StripFilename();

	const char *relativeCandidates[] = {
		"/../Frameworks/libMoltenVK.dylib",
		"/Frameworks/libMoltenVK.dylib",
		"/libMoltenVK.dylib",
	};
	for (int i = 0; i < (int)(sizeof(relativeCandidates) / sizeof(relativeCandidates[0])); i++) {
		idStr candidate = exeDir + relativeCandidates[i];
		FILE *probe = fopen(candidate.c_str(), "rb");
		if (probe == NULL) {
			continue;
		}
		fclose(probe);
		if (!SDL_SetHint(SDL_HINT_VULKAN_LIBRARY, candidate.c_str())) {
			common->Warning("SDL3: failed to pin bundled MoltenVK (%s)", SDL_GetError());
			return;
		}
		common->Printf("SDL3: bundled MoltenVK pinned at %s\n", candidate.c_str());
		return;
	}
}
#endif

static bool SDL3_WindowServices_CreateWindowForFramebuffer(const renderFramebufferDesc_t *desc, const renderWindowParms_t *parms,
														   renderModuleWindowInfo_t *outInfo, bool *outReusedPreservedWindow) {
	if (parms == NULL || outInfo == NULL) {
		return false;
	}
	const int requestedSurfaceKind = desc != NULL ? desc->surfaceKind : RENDER_SURFACE_GL;
#if defined(OPENQ4_SDL3_DARWIN_HOST)
	if (requestedSurfaceKind == RENDER_SURFACE_VULKAN) {
		SDL3_PinBundledMoltenVKLibrary();
	}
#endif
	if (requestedSurfaceKind == RENDER_SURFACE_GL && desc != NULL) {
		SDL3_ApplyFramebufferDesc(desc);
	}

	if (s_sdlWindow != NULL && s_sdlWindowSurfaceKind != requestedSurfaceKind) {
		common->Printf("SDL3: preserved window is for a different rendering API; recreating\n");
		SDL3_RetireNativeWindowPublication();
		SDL3_DestroyGameWindow();
	}

	const bool reusePreserved = s_sdlWindow != NULL;
	if (outReusedPreservedWindow != NULL) {
		*outReusedPreservedWindow = reusePreserved;
	}

	if (reusePreserved) {
		common->Printf("SDL3: reusing preserved %s window\n", requestedSurfaceKind == RENDER_SURFACE_VULKAN ? "Vulkan" : "OpenGL");
	} else {
		SDL_WindowFlags flags = (requestedSurfaceKind == RENDER_SURFACE_VULKAN ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL)
				| SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
		if (!parms->fullScreen && parms->borderless) {
			flags |= SDL_WINDOW_BORDERLESS;
		}

		s_sdlWindow = SDL_CreateWindow(GAME_WINDOW_TITLE, parms->width, parms->height, flags);
		if (!s_sdlWindow) {
			// SDL's reason is the only actionable detail here: without it the
			// caller reports a bare window-creation failure and the real cause
			// (no Vulkan loader, an unsupported flag, no surface extension) is lost.
			common->Warning("SDL3: SDL_CreateWindow(%s, %dx%d, flags=0x%llx) failed: %s",
					requestedSurfaceKind == RENDER_SURFACE_VULKAN ? "Vulkan" : "OpenGL",
					parms->width, parms->height, (unsigned long long)flags, SDL_GetError());
			return false;
		}
		s_sdlWindowSurfaceKind = requestedSurfaceKind;

		if (!parms->fullScreen && !parms->hiddenWindow) {
			int targetX = win32.win_xpos.GetInteger();
			int targetY = win32.win_ypos.GetInteger();
			int targetWidth = parms->width;
			int targetHeight = parms->height;

			const sdl3DisplaySelection_t selectedDisplay = SDL3_ResolveTargetDisplay(false);
			if (selectedDisplay.id != 0) {
				SDL_Rect bounds;
				if (SDL3_GetDisplayWindowedPlacementBounds(selectedDisplay.id, bounds)) {
					const bool needsRecoveryPlacement = !SDL3_WindowRectIntersectsAnyDisplay(targetX, targetY, targetWidth, targetHeight);
					const bool recenterIfOutside = (r_screen.GetInteger() >= 0) || needsRecoveryPlacement;
					SDL3_ConstrainWindowRectToBounds(targetX, targetY, targetWidth, targetHeight, bounds, recenterIfOutside);
				}
			}

			(void)SDL_SetWindowSize(s_sdlWindow, targetWidth, targetHeight);
			(void)SDL3_SetWindowPositionCompat(
				targetX,
				targetY,
				selectedDisplay.id,
				r_screen.GetInteger() >= 0,
				"place initial window");
		}
	}

	SDL3_FillWindowInfo(outInfo);
	return true;
}

static void SDL3_WindowServices_DestroyAttemptWindow(void) {
	if (s_sdlWindow != NULL) {
		SDL3_RetireNativeWindowPublication();
		SDL3_DestroyGameWindow();
	}
}

static bool SDL3_WindowServices_ApplyScreenParms(const renderWindowParms_t *parms) {
	glimpParms_t glimpParms;
	SDL3_ParmsFromWindowParms(parms, glimpParms);
	return SDL3_ApplyScreenParms(glimpParms);
}

static void SDL3_WindowServices_RefreshNativeWindowHandles(renderModuleWindowInfo_t *outInfo) {
	SDL3_UpdateNativeWindowHandles();
	if (outInfo != NULL) {
		SDL3_FillWindowInfo(outInfo);
	}
}

static void SDL3_WindowServices_NotifyWindowReady(void) {
	openq4::NativeInputBeforeWindowChange();
	win32.activeApp = true;
	s_sdlFocusInputReleased = false;
	win32.wglErrors = 0;
	SDL3_UpdateCursorVisibility();
}

static void SDL3_WindowServices_BeginWindowTeardown(void) {
	s_teardownPreserveWindow = s_preserveWindowOnShutdown && s_sdlWindow != NULL;

	SDL3_DisableWindowAspectSnap();
	IN_DeactivateMouse();
	SDL3_ShutdownControllerSubsystems();
	openq4::NativeInputBeforeWindowChange();
	s_sdlAppInBackground = false;
#if defined(__ANDROID__)
	SDL_SetAtomicInt(&s_sdlAppBackgrounded, 0);
#endif
	if (!s_teardownPreserveWindow) {
		(void)SDL3_LeaveFullscreenAndRestoreDesktopMode();
	}
	if (s_sdlWindow && s_sdlTextInputActive) {
		(void)SDL_ClearComposition(s_sdlWindow);
		(void)SDL_StopTextInput(s_sdlWindow);
		s_sdlTextInputActive = false;
	}
}

static void SDL3_WindowServices_FinishWindowTeardown(void) {
	if (s_sdlWindow && !s_teardownPreserveWindow) {
		SDL3_RetireNativeWindowPublication();
		SDL3_DestroyGameWindow();
	}

	if (s_sdlVideoReferenceHeld && !s_teardownPreserveWindow) {
		SDL3_UnregisterLifecycleEventWatch();
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
		openq4::NativeInputBeforeWindowChange();
		s_sdlVideoReferenceHeld = false;
		s_sdlVideoDriver = SDL3_VIDEO_DRIVER_UNKNOWN;
		idStr::snPrintf(s_sdlVideoDriverName, sizeof(s_sdlVideoDriverName), "unknown");
		s_sdlGraphicsBridgeSummaryLogged = false;
	}

	if (!s_teardownPreserveWindow) {
		win32.hWnd = NULL;
	}
	win32.hDC = NULL;
	win32.hGLRC = NULL;
	if (!s_teardownPreserveWindow) {
		win32.cdsFullscreen = false;
		SDL3_SetFullscreenState( false );
	}

	SDL3_ClearInputQueues();
	s_teardownPreserveWindow = false;
}

static void SDL3_WindowServices_GetDesktopResolution(int *width, int *height) {
	(void)Sys_GetDesktopResolution(width, height);
}

static bool SDL3_WindowServices_PreferCompatibilityFallbackFirst(const char **outMessage) {
	if (SDL3_IsNativeWaylandVideoDriver()) {
		if (outMessage != NULL) {
			*outMessage = "SDL3: native Wayland r_glTier auto will try the unversioned compatibility fallback before explicit profile contexts.\n";
		}
		return true;
	}
	if (s_sdlVideoDriver == SDL3_VIDEO_DRIVER_COCOA) {
		// Apple OpenGL only offers 2.1 compatibility or 3.2+/4.1 core, so
		// every versioned compatibility candidate above 2.1 is guaranteed to
		// fail; try the unversioned compatibility fallback first.
		if (outMessage != NULL) {
			*outMessage = "SDL3: macOS r_glTier auto will try the unversioned compatibility fallback before explicit profile contexts.\n";
		}
		return true;
	}
	return false;
}

static void SDL3_WindowServices_CountContextError(void) {
	win32.wglErrors++;
}

static void *SDL3_WindowServices_CreateGLContext(void) {
	if (!s_sdlWindow) {
		return NULL;
	}
	return (void *)SDL_GL_CreateContext(s_sdlWindow);
}

static bool SDL3_WindowServices_MakeGLContextCurrent(void *context) {
	if (!s_sdlWindow) {
		return false;
	}
	return SDL_GL_MakeCurrent(s_sdlWindow, (SDL_GLContext)context);
}

static void SDL3_WindowServices_DestroyGLContext(void *context) {
	if (context != NULL) {
		(void)SDL_GL_DestroyContext((SDL_GLContext)context);
	}
}

static bool SDL3_WindowServices_IsGLContextCurrent(void *context) {
	return s_sdlWindow != NULL && context != NULL
		&& SDL_GL_GetCurrentWindow() == s_sdlWindow
		&& SDL_GL_GetCurrentContext() == (SDL_GLContext)context;
}

static bool SDL3_WindowServices_SwapGLWindow(void) {
	return s_sdlWindow != NULL && SDL_GL_SwapWindow(s_sdlWindow);
}

static bool SDL3_WindowServices_SetGLSwapInterval(int interval) {
	return SDL_GL_SetSwapInterval(interval);
}

static bool SDL3_WindowServices_GetGLSwapInterval(int *outInterval) {
	return SDL_GL_GetSwapInterval(outInterval);
}

static bool SDL3_WindowServices_GetGLAttribute(int attribute, int *outValue) {
	if (outValue == NULL) {
		return false;
	}
	SDL_GLAttr sdlAttribute;
	switch (attribute) {
		case RENDER_GLATTR_CONTEXT_MAJOR_VERSION:	sdlAttribute = SDL_GL_CONTEXT_MAJOR_VERSION; break;
		case RENDER_GLATTR_CONTEXT_MINOR_VERSION:	sdlAttribute = SDL_GL_CONTEXT_MINOR_VERSION; break;
		case RENDER_GLATTR_CONTEXT_PROFILE_MASK:	sdlAttribute = SDL_GL_CONTEXT_PROFILE_MASK; break;
		case RENDER_GLATTR_CONTEXT_FLAGS:			sdlAttribute = SDL_GL_CONTEXT_FLAGS; break;
		case RENDER_GLATTR_MULTISAMPLE_BUFFERS:		sdlAttribute = SDL_GL_MULTISAMPLEBUFFERS; break;
		case RENDER_GLATTR_MULTISAMPLE_SAMPLES:		sdlAttribute = SDL_GL_MULTISAMPLESAMPLES; break;
		case RENDER_GLATTR_DEPTH_SIZE:				sdlAttribute = SDL_GL_DEPTH_SIZE; break;
		case RENDER_GLATTR_STENCIL_SIZE:			sdlAttribute = SDL_GL_STENCIL_SIZE; break;
		default: return false;
	}
	if (!SDL_GL_GetAttribute(sdlAttribute, outValue)) {
		return false;
	}
	if (attribute == RENDER_GLATTR_CONTEXT_PROFILE_MASK) {
		switch (*outValue) {
			case SDL_GL_CONTEXT_PROFILE_CORE:			*outValue = RENDER_GLPROFILE_CORE; break;
			case SDL_GL_CONTEXT_PROFILE_COMPATIBILITY:	*outValue = RENDER_GLPROFILE_COMPATIBILITY; break;
			case SDL_GL_CONTEXT_PROFILE_ES:				*outValue = RENDER_GLPROFILE_ES; break;
			default:									*outValue = RENDER_GLPROFILE_DEFAULT; break;
		}
	}
	return true;
}

static void *SDL3_WindowServices_GetGLProcAddress(const char *name) {
	return (void *)SDL_GL_GetProcAddress(name);
}

static const char *SDL3_WindowServices_GetVideoErrorString(void) {
	return SDL_GetError();
}

static void SDL3_WindowServices_InitInput(void) {
	Sys_InitInput();
}

static void SDL3_WindowServices_ShutdownInput(void) {
	Sys_ShutdownInput();
}

static void SDL3_WindowServices_GrabMouseCursor(bool grabIt) {
	Sys_GrabMouseCursor(grabIt);
}

static bool SDL3_WindowServices_GetVulkanInstanceExtensions(const char **outNames, int maxNames, int *outCount) {
	if (outCount != NULL) {
		*outCount = 0;
	}
	Uint32 sdlCount = 0;
	const char *const *names = SDL_Vulkan_GetInstanceExtensions(&sdlCount);
	if (names == NULL) {
		common->Warning("SDL3: SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError());
		return false;
	}
	if (outCount != NULL) {
		*outCount = (int)sdlCount;
	}
	if (outNames != NULL) {
		if (maxNames < 0 || (int)sdlCount > maxNames) {
			const int toCopy = maxNames > 0 ? maxNames : 0;
			for (int i = 0; i < toCopy; i++) {
				outNames[i] = names[i];
			}
			common->Warning("SDL3: Vulkan instance extension buffer too small (need %u, have %d)", sdlCount, maxNames);
			return false;
		}
		for (int i = 0; i < (int)sdlCount; i++) {
			outNames[i] = names[i];
		}
	}
	return true;
}

static bool SDL3_WindowServices_CreateVulkanSurface(void *vkInstance, unsigned long long *outVkSurface) {
	if (outVkSurface != NULL) {
		*outVkSurface = 0;
	}
	if (s_sdlWindow == NULL || vkInstance == NULL || outVkSurface == NULL) {
		return false;
	}
	if (s_sdlWindowSurfaceKind != RENDER_SURFACE_VULKAN) {
		common->Warning("SDL3: CreateVulkanSurface on a window not created for Vulkan");
		return false;
	}
	VkSurfaceKHR surface = 0;
#if defined(__APPLE__) && TARGET_OS_IPHONE
	struct CreateVkSurfaceReq {
		SDL_Window *window;
		VkInstance instance;
		VkSurfaceKHR *outSurface;
		bool ok;
	} req = { s_sdlWindow, (VkInstance)vkInstance, &surface, false };
	SDL3_RunOnAppleMainSync([](void *ctx) {
		CreateVkSurfaceReq *r = static_cast<CreateVkSurfaceReq *>(ctx);
		r->ok = SDL_Vulkan_CreateSurface(r->window, r->instance, NULL, r->outSurface);
	}, &req);
	if (!req.ok) {
		common->Warning("SDL3: SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
		return false;
	}
#else
	if (!SDL_Vulkan_CreateSurface(s_sdlWindow, (VkInstance)vkInstance, NULL, &surface)) {
		common->Warning("SDL3: SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
		return false;
	}
#endif
	*outVkSurface = (unsigned long long)surface;
	// what this window's display presents, before the first swapchain asks
	SDL3_RefreshDisplayHDRState();
	return true;
}

#ifndef ID_DEDICATED
static bool SDL3_PlacementError(const char* reason, char* error, int size) {
	if (error && size>0) idStr::snPrintf(error,size,"%s",reason);
	return false;
}
static sysWindowPlacementSnapshot_t SDL3_ReadPlacementSettings() {
	sysWindowPlacementSnapshot_t value;
	value.x=win32.win_xpos.GetInteger(); value.y=win32.win_ypos.GetInteger();
	value.width=r_windowWidth.GetInteger(); value.height=r_windowHeight.GetInteger();
	value.normalX=s_windowedPlacement.x; value.normalY=s_windowedPlacement.y;
	value.normalWidth=s_windowedPlacement.width; value.normalHeight=s_windowedPlacement.height; value.normalValid=s_windowedPlacement.valid;
	return value;
}
static bool SDL3_SamePlacement(const sysWindowPlacementSnapshot_t& a, const sysWindowPlacementSnapshot_t& b) {
	return a.x==b.x && a.y==b.y && a.width==b.width && a.height==b.height &&
		a.normalX==b.normalX && a.normalY==b.normalY && a.normalWidth==b.normalWidth && a.normalHeight==b.normalHeight && a.normalValid==b.normalValid;
}
bool Sys_WindowPlacementLeaseActive() { return s_windowPlacementLease!=0; }
bool Sys_BeginWindowPlacementLease(uint64_t token, sysWindowPlacementSnapshot_t* baseline, char* error, int errorSize) {
	if (!token || !baseline || s_windowPlacementLease) return SDL3_PlacementError("Window placement is already leased or the request is invalid",error,errorSize);
	s_windowPlacementBaseline=SDL3_ReadPlacementSettings(); s_windowPlacementLease=token;
	*baseline=s_windowPlacementBaseline; if (error && errorSize>0) error[0]='\0'; return true;
}
bool Sys_ReadWindowPlacementLease(uint64_t token, sysWindowPlacementSnapshot_t* current, char* error, int errorSize) {
	if (!token || token!=s_windowPlacementLease || !current) return SDL3_PlacementError("Window placement lease is unavailable",error,errorSize);
	*current=SDL3_ReadPlacementSettings(); if (error && errorSize>0) error[0]='\0'; return true;
}
bool Sys_BuildWindowPlacementCommit(uint64_t token, const sysWindowPlacementSnapshot_t* expectedCurrent,
	const renderWindowState_s* actual, sysWindowPlacementSnapshot_t* committed, char* error, int errorSize) {
	if (!token || token!=s_windowPlacementLease || !expectedCurrent || !actual || !committed || !s_sdlWindow)
		return SDL3_PlacementError("Window placement commit requires a live lease and window",error,errorSize);
	if (!SDL3_SamePlacement(SDL3_ReadPlacementSettings(),*expectedCurrent))
		return SDL3_PlacementError("Window placement changed outside the settings attempt",error,errorSize);
	if (actual->logicalWidth<=0 || actual->logicalHeight<=0 || actual->minimized)
		return SDL3_PlacementError("Window placement commit requires valid actual dimensions",error,errorSize);
	sysWindowPlacementSnapshot_t result=*expectedCurrent;
	if (!actual->fullscreen && !actual->borderless && !actual->hidden && !actual->maximized) {
		result.width=actual->logicalWidth; result.height=actual->logicalHeight;
		if (actual->positionValid && SDL3_UseAbsoluteWindowPlacement()) {
			int top=0,left=0,bottom=0,right=0;
			bool borders=SDL_GetWindowBordersSize(s_sdlWindow,&top,&left,&bottom,&right);
#if defined(OPENQ4_SDL3_DARWIN_HOST)
			if (!borders) borders=Sys_SDL_GetNativeWindowBorders(s_sdlWindow,&top,&left,&bottom,&right);
#endif
			if (!borders || top<0 || left<0 || bottom<0 || right<0 || top>16384 || left>16384 || bottom>16384 || right>16384)
				return SDL3_PlacementError("Actual window frame offsets are unavailable",error,errorSize);
			result.x=SDL3_SaturateWindowCoordinate(int64_t(actual->windowX)-left);
			result.y=SDL3_SaturateWindowCoordinate(int64_t(actual->windowY)-top);
			result.normalX=result.x; result.normalY=result.y; result.normalWidth=result.width; result.normalHeight=result.height; result.normalValid=true;
		}
	}
	// Maximized/fullscreen/borderless/hidden observations never overwrite the
	// captured normal rectangle. SDL cannot expose its compositor-internal copy.
	*committed=result; if (error && errorSize>0) error[0]='\0'; return true;
}
bool Sys_ApplyWindowPlacementLease(uint64_t token, const sysWindowPlacementSnapshot_t* expectedCurrent,
	const sysWindowPlacementSnapshot_t* finalState, char* error, int errorSize) {
	if (!token || token!=s_windowPlacementLease || !expectedCurrent || !finalState)
		return SDL3_PlacementError("Window placement lease is unavailable",error,errorSize);
	if (!SDL3_SamePlacement(SDL3_ReadPlacementSettings(),*expectedCurrent))
		return SDL3_PlacementError("Window placement changed outside the settings attempt",error,errorSize);
	if (finalState->normalValid && (finalState->normalWidth<=0 || finalState->normalHeight<=0))
		return SDL3_PlacementError("The normal window restore rectangle is invalid",error,errorSize);
	// Validate all ownership before the first setter; a later setter refusal
	// remains a partial failure with the lease retained. No modified flags are
	// cleared, so unrelated/archive persistence remains the coordinator's choice.
	if (expectedCurrent->x!=finalState->x) win32.win_xpos.SetInteger(finalState->x);
	if (expectedCurrent->y!=finalState->y) win32.win_ypos.SetInteger(finalState->y);
	if (expectedCurrent->width!=finalState->width) r_windowWidth.SetInteger(finalState->width);
	if (expectedCurrent->height!=finalState->height) r_windowHeight.SetInteger(finalState->height);
	const auto observed=SDL3_ReadPlacementSettings();
	if (observed.x!=finalState->x || observed.y!=finalState->y || observed.width!=finalState->width || observed.height!=finalState->height)
		return SDL3_PlacementError("Window placement write was refused or normalized",error,errorSize);
	s_windowedPlacement.x=finalState->normalX; s_windowedPlacement.y=finalState->normalY;
	s_windowedPlacement.width=finalState->normalWidth; s_windowedPlacement.height=finalState->normalHeight; s_windowedPlacement.valid=finalState->normalValid;
	if (error && errorSize>0) error[0]='\0'; return true;
}
bool Sys_FinishWindowPlacementLease(uint64_t token, const sysWindowPlacementSnapshot_t* expectedCurrent,
	const sysWindowPlacementSnapshot_t* finalState, char* error, int errorSize) {
	if (!Sys_ApplyWindowPlacementLease(token,expectedCurrent,finalState,error,errorSize)) return false;
	s_windowPlacementLease=0; s_windowPlacementBaseline={}; return true;
}
#endif

// Strict settings operations are separate from legacy startup negotiation.
// Every observation comes from SDL; querying never persists placement CVars.
struct sdl3StrictDisplayList_t {
	int count = 0;
	SDL_DisplayID *ids = SDL_GetDisplays(&count);
	~sdl3StrictDisplayList_t() { if (ids) SDL_free(ids); }
	bool Valid() const { return ids && count > 0 && count <= 1024; }
	int Index(SDL_DisplayID display) const {
		if (Valid()) for (int i = 0; i < count; ++i) if (ids[i] == display) return i;
		return -1;
	}
};

static bool SDL3_StrictModePixels(const SDL_DisplayMode *mode, int &width, int &height) {
	if (!mode || mode->w <= 0 || mode->h <= 0 || !std::isfinite(mode->pixel_density) || mode->pixel_density <= 0) return false;
	const double w = std::floor(static_cast<double>(mode->w) * mode->pixel_density + 0.5);
	const double h = std::floor(static_cast<double>(mode->h) * mode->pixel_density + 0.5);
	if (!std::isfinite(w) || !std::isfinite(h) || w < 1 || h < 1 || w > idMath::INT_MAX || h > idMath::INT_MAX) return false;
	width = static_cast<int>(w); height = static_cast<int>(h);
	return true;
}

static void SDL3_QueryDisplayViewport(renderWindowState_t &state) {
	state.uiViewportX = state.uiViewportY = 0;
	state.uiViewportWidth = state.pixelWidth; state.uiViewportHeight = state.pixelHeight;
	if (!state.positionValid || !SDL3_UseAbsoluteWindowPlacement()) return;
	SDL_Rect bounds;
	const SDL_DisplayID display = SDL3_ResolveViewportDisplay();
	if (!display || !SDL_GetDisplayBounds(display, &bounds) || bounds.w <= 0 || bounds.h <= 0) return;
	// Same floor/ceil overlap policy as SDL3_UpdateDisplayViewport, evaluated
	// without publishing engine state or falling back to stale cached sizes.
	const int64_t left = state.windowX, top = state.windowY;
	const int64_t right = left + state.logicalWidth, bottom = top + state.logicalHeight;
	const int64_t displayRight = static_cast<int64_t>(bounds.x) + bounds.w;
	const int64_t displayBottom = static_cast<int64_t>(bounds.y) + bounds.h;
	const int64_t overlapLeft = left > bounds.x ? left : bounds.x;
	const int64_t overlapTop = top > bounds.y ? top : bounds.y;
	const int64_t overlapRight = right < displayRight ? right : displayRight;
	const int64_t overlapBottom = bottom < displayBottom ? bottom : displayBottom;
	if (overlapRight <= overlapLeft || overlapBottom <= overlapTop) return;
	const double scaleX = static_cast<double>(state.pixelWidth) / state.logicalWidth;
	const double scaleY = static_cast<double>(state.pixelHeight) / state.logicalHeight;
	const int x = SDL3_ClampViewportPixel(std::floor((overlapLeft-left)*scaleX), 0, state.pixelWidth);
	const int y = SDL3_ClampViewportPixel(std::floor((overlapTop-top)*scaleY), 0, state.pixelHeight);
	const int r = SDL3_ClampViewportPixel(std::ceil((overlapRight-left)*scaleX), x, state.pixelWidth);
	const int b = SDL3_ClampViewportPixel(std::ceil((overlapBottom-top)*scaleY), y, state.pixelHeight);
	if (r > x && b > y) {
		state.uiViewportX = x; state.uiViewportY = y;
		state.uiViewportWidth = r-x; state.uiViewportHeight = b-y;
	}
}

// SDL's Wayland driver emulates exclusive modes per window: it never switches
// the output, so SDL_GetCurrentDisplayMode keeps the desktop, and the window's
// buffer and viewport follow its own fullscreen mode, which
// SDL_GetWindowFullscreenMode returns while it is fullscreen. Every other
// driver, XWayland included, switches the display, whose current mode stays
// authoritative.
static const SDL_DisplayMode *SDL3_StrictObservedMode(const renderWindowState_t &state) {
	if (SDL3_IsNativeWaylandVideoDriver() && state.fullscreen && !state.fullscreenDesktop) {
		const SDL_DisplayMode *applied = SDL_GetWindowFullscreenMode(s_sdlWindow);
		if (applied && (!applied->displayID || applied->displayID == state.displayId)) return applied;
	}
	return SDL_GetCurrentDisplayMode(state.displayId);
}

static bool SDL3_WindowServices_QueryWindowState(renderWindowState_t *outState) {
	if (!outState || !s_sdlWindow) return SDL_SetError("No SDL window or window-state output");
	renderWindowState_t state = {};
	state.displayId = SDL_GetDisplayForWindow(s_sdlWindow);
	sdl3StrictDisplayList_t displays;
	state.displayIndex = displays.Index(state.displayId);
	if (!state.displayId || state.displayIndex < 0) return SDL_SetError("The SDL window display is unavailable");
	const SDL_WindowFlags flags = SDL_GetWindowFlags(s_sdlWindow);
	state.windowFlags = static_cast<unsigned long long>(flags);
	state.fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
	state.fullscreenDesktop = state.fullscreen && SDL_GetWindowFullscreenMode(s_sdlWindow) == NULL;
	state.borderless = (flags & SDL_WINDOW_BORDERLESS) != 0;
	state.hidden = (flags & SDL_WINDOW_HIDDEN) != 0;
	state.minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
	state.maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
	state.focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
	state.positionValid = SDL3_UseAbsoluteWindowPlacement() && SDL_GetWindowPosition(s_sdlWindow, &state.windowX, &state.windowY);
	if (!SDL_GetWindowSize(s_sdlWindow, &state.logicalWidth, &state.logicalHeight) ||
		!SDL_GetWindowSizeInPixels(s_sdlWindow, &state.pixelWidth, &state.pixelHeight) ||
		state.logicalWidth <= 0 || state.logicalHeight <= 0 || state.pixelWidth <= 0 || state.pixelHeight <= 0)
		return SDL_SetError("The SDL window dimensions are unavailable or invalid");
	state.displayScale = SDL_GetWindowDisplayScale(s_sdlWindow);
	if (!std::isfinite(state.displayScale) || state.displayScale <= 0) return SDL_SetError("The SDL window display scale is invalid");
	state.pixelDensityX = static_cast<float>(state.pixelWidth) / state.logicalWidth;
	state.pixelDensityY = static_cast<float>(state.pixelHeight) / state.logicalHeight;
	const SDL_DisplayMode *mode = SDL3_StrictObservedMode(state);
	if (SDL3_StrictModePixels(mode, state.modePixelWidth, state.modePixelHeight) &&
		std::isfinite(mode->refresh_rate) && mode->refresh_rate >= 0) {
		state.currentModeValid = true; state.modeWidth = mode->w; state.modeHeight = mode->h;
		state.refreshRate = mode->refresh_rate; state.modePixelDensity = mode->pixel_density;
	}
	SDL3_QueryDisplayViewport(state);
	*outState = state;
	return true;
}

static bool SDL3_StrictWindowFailure(const char *message, char *error, int errorSize, bool fromSDL = false) {
	if (error && errorSize > 0) idStr::snPrintf(error, errorSize, "%s%s%s", message, fromSDL ? ": " : "", fromSDL ? SDL_GetError() : "");
	return false;
}

static bool SDL3_StrictFullscreenMode(SDL_DisplayID display, int width, int height, int refresh, SDL_DisplayMode &selected) {
	// The shared exclusive rule (src/sys/DisplayModeRule.h) over SDL's own list,
	// which the SYSTEM capture copies in this order: 59.94 belongs to the 60-Hz
	// choice, Auto takes the rate nearest the desktop's, and no neighbouring
	// resolution or other rate bucket is used.
	const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(display);
	if (!desktop || !std::isfinite(desktop->refresh_rate) || desktop->refresh_rate < 0) return false;
	int count = 0;
	SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(display, &count);
	if (!modes) return false;
	const int chosen = openq4::SelectDisplayMode(count, [&](int i, openq4::DisplayModeCandidate &mode) {
		const SDL_DisplayMode *option = modes[i];
		if (!option || (option->displayID && option->displayID != display) ||
			!SDL3_StrictModePixels(option, mode.pixelWidth, mode.pixelHeight)) return false;
		mode.refresh = option->refresh_rate;
		return true;
	}, width, height, refresh, desktop->refresh_rate);
	if (chosen >= 0) { selected = *modes[chosen]; selected.displayID = display; }
	SDL_free(modes);
	return chosen >= 0;
}

static bool SDL3_StrictDisplayBounds(const sdl3StrictDisplayList_t &displays, SDL_DisplayID selected,
	bool span, SDL_Rect &bounds) {
	if (!span) return SDL_GetDisplayBounds(selected, &bounds) && bounds.w > 0 && bounds.h > 0;
	int64_t left = 0, top = 0, right = 0, bottom = 0;
	for (int i = 0; i < displays.count; ++i) {
		SDL_Rect current;
		if (!SDL_GetDisplayBounds(displays.ids[i], &current) || current.w <= 0 || current.h <= 0) return false;
		const int64_t r = static_cast<int64_t>(current.x) + current.w;
		const int64_t b = static_cast<int64_t>(current.y) + current.h;
		if (i == 0 || current.x < left) left = current.x;
		if (i == 0 || current.y < top) top = current.y;
		if (i == 0 || r > right) right = r;
		if (i == 0 || b > bottom) bottom = b;
	}
	if (right-left <= 0 || bottom-top <= 0 || right-left > 16384 || bottom-top > 16384) return false;
	bounds = {static_cast<int>(left),static_cast<int>(top),static_cast<int>(right-left),static_cast<int>(bottom-top)};
	return true;
}

static bool SDL3_WindowServices_ApplyScreenParmsStrict(const renderWindowRequest_t *request,
	renderWindowState_t *outState, char *error, int errorSize) {
	if (!request || !outState || !s_sdlWindow) return SDL3_StrictWindowFailure("No SDL window, request or result",error,errorSize);
	const renderWindowParms_t parms = request->parms;
	if (parms.width < 320 || parms.width > 16384 || parms.height < 240 || parms.height > 16384 ||
		parms.displayHz < 0 || parms.displayHz > 1000 || (!request->displayId && request->displayIndex < -1) ||
		(parms.hiddenWindow && (parms.fullScreen || parms.borderless)))
		return SDL3_StrictWindowFailure("Invalid strict window dimensions, display or hidden-window policy",error,errorSize);
	if (s_screenParmTransitionActive) return SDL3_StrictWindowFailure("A window transition is already active",error,errorSize);
	if (request->restorePlacement && !SDL3_UseAbsoluteWindowPlacement())
		return SDL3_StrictWindowFailure("Absolute restore placement is unavailable on this window system",error,errorSize);
	sdl3StrictDisplayList_t displays;
	if (!displays.Valid()) return SDL3_StrictWindowFailure("Display enumeration failed",error,errorSize,true);
	SDL_DisplayID display = request->displayId;
	if (!display && request->displayIndex >= 0) {
		if (request->displayIndex >= displays.count) return SDL3_StrictWindowFailure("Requested display index is unavailable",error,errorSize);
		display = displays.ids[request->displayIndex];
	}
	if (!display) {
		display = SDL_GetDisplayForWindow(s_sdlWindow);
		if (displays.Index(display) < 0) display = SDL_GetPrimaryDisplay();
	}
	if (displays.Index(display) < 0) return SDL3_StrictWindowFailure("Requested display identity is unavailable",error,errorSize);
	const bool spannedDesktop = parms.fullScreen && request->fullscreenDesktop && request->spanDisplays;
	const bool borderless = (!parms.fullScreen && parms.borderless) || spannedDesktop;
	const bool span = borderless && request->spanDisplays;
	if (span && !SDL3_UseAbsoluteWindowPlacement()) return SDL3_StrictWindowFailure("Spanned windows are unavailable on this window system",error,errorSize);
	SDL_Rect bounds;
	if (!SDL3_StrictDisplayBounds(displays,display,span,bounds)) return SDL3_StrictWindowFailure("Requested display bounds are unavailable",error,errorSize,true);
	SDL_DisplayMode selectedMode = {};
	const bool exclusive = parms.fullScreen && !request->fullscreenDesktop;
	if (exclusive && !SDL3_StrictFullscreenMode(display,parms.width,parms.height,parms.displayHz,selectedMode))
		return SDL3_StrictWindowFailure("No exact fullscreen pixel mode and refresh matches the request",error,errorSize);
	int desktopPixelWidth = 0, desktopPixelHeight = 0;
	const bool desktopFullscreen = parms.fullScreen && request->fullscreenDesktop && !span;
	if (desktopFullscreen && !SDL3_StrictModePixels(SDL_GetDesktopDisplayMode(display),desktopPixelWidth,desktopPixelHeight))
		return SDL3_StrictWindowFailure("The requested desktop fullscreen mode is unavailable",error,errorSize);
	renderWindowState_t before = {};
	if (!SDL3_WindowServices_QueryWindowState(&before)) return SDL3_StrictWindowFailure("Cannot observe the existing window",error,errorSize,true);
	const int targetWidth = borderless ? bounds.w : parms.width;
	const int targetHeight = borderless ? bounds.h : parms.height;
	if (targetWidth > 16384 || targetHeight > 16384) return SDL3_StrictWindowFailure("Requested window exceeds supported dimensions",error,errorSize);
	// Transition suppression prevents incidental SDL events from persisting
	// partial geometry. All returns release it; a failure is not a rollback.
	struct Transition {
		Transition() { s_screenParmTransitionActive = true; }
		~Transition() { s_screenParmTransitionActive = false; }
	} transition;
	if (s_windowAspectSnapActive) {
		if (!SDL_SetWindowAspectRatio(s_sdlWindow,0,0)) return SDL3_StrictWindowFailure("Cannot clear the window aspect constraint",error,errorSize,true);
		s_windowAspectSnapActive = false; s_windowAspectSnapRatio = 0;
	}
	if (before.fullscreen) {
		if (!SDL_SetWindowFullscreen(s_sdlWindow,false) || !SDL_SyncWindow(s_sdlWindow))
			return SDL3_StrictWindowFailure("Cannot leave the previous fullscreen mode",error,errorSize,true);
	}
	if (before.maximized || before.minimized) {
		if (!SDL_RestoreWindow(s_sdlWindow) || !SDL_SyncWindow(s_sdlWindow))
			return SDL3_StrictWindowFailure("Cannot restore the previous window state",error,errorSize,true);
	}
	if (!SDL_SetWindowFullscreenMode(s_sdlWindow,exclusive ? &selectedMode : NULL))
		return SDL3_StrictWindowFailure("Cannot select the requested fullscreen mode",error,errorSize,true);
	if (!SDL3_SetWindowBorderedCompat(!borderless)) return SDL3_StrictWindowFailure("Cannot apply window borders",error,errorSize,true);
	int x = bounds.x, y = bounds.y;
	if (!borderless && !parms.fullScreen) {
		if (before.positionValid && before.displayId == display) { x = before.windowX; y = before.windowY; }
		else {
			x = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(bounds.x) + (static_cast<int64_t>(bounds.w)-targetWidth)/2);
			y = SDL3_SaturateWindowCoordinate(static_cast<int64_t>(bounds.y) + (static_cast<int64_t>(bounds.h)-targetHeight)/2);
		}
	}
	if (request->restorePlacement) { x = request->windowX; y = request->windowY; }
	else if (!SDL3_UseAbsoluteWindowPlacement()) x = y = SDL_WINDOWPOS_CENTERED_DISPLAY(display);
	// Native Wayland refuses to move a toplevel ("cannot position non-popup
	// windows") after SDL has recorded the requested display, which the next
	// fullscreen entry uses. The compositor owns windowed placement there, so the
	// refusal is the expected outcome, not a failed apply.
	if (!SDL_SetWindowPosition(s_sdlWindow,x,y) && SDL3_UseAbsoluteWindowPlacement())
		return SDL3_StrictWindowFailure("Cannot place the window on the requested display",error,errorSize,true);
	if (parms.fullScreen && !spannedDesktop) {
		if (!SDL_SetWindowFullscreen(s_sdlWindow,true)) return SDL3_StrictWindowFailure("Cannot enter the requested fullscreen mode",error,errorSize,true);
	} else if (!SDL_SetWindowSize(s_sdlWindow,targetWidth,targetHeight)) {
		return SDL3_StrictWindowFailure("Cannot apply the requested logical window size",error,errorSize,true);
	}
	if (parms.hiddenWindow ? !SDL_HideWindow(s_sdlWindow) : !SDL_ShowWindow(s_sdlWindow))
		return SDL3_StrictWindowFailure("Cannot apply window visibility",error,errorSize,true);
	if (request->maximized && !SDL_MaximizeWindow(s_sdlWindow))
		return SDL3_StrictWindowFailure("Cannot restore the maximized window state",error,errorSize,true);
	if (!SDL_SyncWindow(s_sdlWindow)) return SDL3_StrictWindowFailure("Requested window transition did not synchronize",error,errorSize,true);
	renderWindowState_t actual = {};
	if (!SDL3_WindowServices_QueryWindowState(&actual)) return SDL3_StrictWindowFailure("Cannot observe the applied window",error,errorSize,true);
	const bool fullscreen = parms.fullScreen && !spannedDesktop;
	if (actual.fullscreen != fullscreen || (fullscreen && actual.fullscreenDesktop != request->fullscreenDesktop) ||
		(!fullscreen && actual.borderless != borderless) || actual.hidden != parms.hiddenWindow || actual.minimized || actual.maximized != request->maximized ||
		(!span && actual.displayId != display))
		return SDL3_StrictWindowFailure("Observed window flags or display do not match the request",error,errorSize);
	if (!fullscreen && (actual.logicalWidth != targetWidth || actual.logicalHeight != targetHeight))
		return SDL3_StrictWindowFailure("Observed logical window dimensions do not match the request",error,errorSize);
	if (request->restorePlacement && (!actual.positionValid || actual.windowX != request->windowX || actual.windowY != request->windowY))
		return SDL3_StrictWindowFailure("Observed window placement does not match the explicit restore coordinates",error,errorSize);
	if (borderless && SDL3_UseAbsoluteWindowPlacement() && (!actual.positionValid || actual.windowX != bounds.x || actual.windowY != bounds.y))
		return SDL3_StrictWindowFailure("Observed borderless placement does not match the requested bounds",error,errorSize);
	if (exclusive && (!actual.currentModeValid || actual.modePixelWidth != parms.width || actual.modePixelHeight != parms.height ||
		actual.pixelWidth != parms.width || actual.pixelHeight != parms.height ||
		(parms.displayHz > 0 && std::floor(actual.refreshRate + 0.5f) != parms.displayHz)))
		return SDL3_StrictWindowFailure("Observed exclusive display mode does not match the request",error,errorSize);
	// The window itself may be smaller than the display, as on a notched MacBook.
	if (desktopFullscreen && (!actual.currentModeValid || actual.modePixelWidth != desktopPixelWidth || actual.modePixelHeight != desktopPixelHeight ||
		!openq4::DesktopFullscreenPixelsFit(actual.pixelWidth,actual.pixelHeight,desktopPixelWidth,desktopPixelHeight)))
		return SDL3_StrictWindowFailure("Observed desktop fullscreen mode does not match the display",error,errorSize);
	win32.cdsFullscreen = parms.fullScreen;
	SDL3_SetFullscreenState(parms.fullScreen);
	SDL3_SetVidSize(actual.pixelWidth,actual.pixelHeight);
	SDL3_SetUIViewport(actual.uiViewportX,actual.uiViewportY,actual.uiViewportWidth,actual.uiViewportHeight);
	engineWindowState.displayScale = actual.displayScale;
	engineWindowState.pixelDensityX = actual.pixelDensityX; engineWindowState.pixelDensityY = actual.pixelDensityY;
	// SDL's observation exposes the current maximized size, not its hidden
	// normal restore rectangle. Do not replace our normal placement cache with
	// maximized geometry or claim that the typed snapshot preserves that cache.
	if (!parms.fullScreen && !borderless && !parms.hiddenWindow && !actual.maximized && actual.positionValid) {
		int frameX = actual.windowX, frameY = actual.windowY;
		SDL3_ClientOriginToFrameOrigin(actual.windowX,actual.windowY,frameX,frameY);
		SDL3_RecordWindowedPlacement(frameX,frameY,actual.logicalWidth,actual.logicalHeight);
	}
	if (error && errorSize > 0) error[0] = '\0';
	*outState = actual;
	SDL3_UpdateCursorVisibility();
	return true;
}

// A recoverable renderer restart must keep SDL's display enumeration alive:
// quitting its final video reference invalidates every saved SDL_DisplayID.
// The engine caller owns one matching release for each successful retain,
// including across failed attempts which temporarily have no renderer window.
static bool SDL3_WindowServices_RetainVideoSystem() {
	if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0)
		return SDL_SetError("Cannot retain an inactive SDL video system");
	return SDL_InitSubSystem(SDL_INIT_VIDEO);
}

static void SDL3_WindowServices_ReleaseVideoSystem() {
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

static const renderWindowServices_t s_sdl3WindowServices = {
	SDL3_WindowServices_PrepareWindowSystem,
	SDL3_WindowServices_CreateWindowForFramebuffer,
	SDL3_WindowServices_DestroyAttemptWindow,
	SDL3_WindowServices_ApplyScreenParms,
	SDL3_WindowServices_RefreshNativeWindowHandles,
	SDL3_WindowServices_NotifyWindowReady,
	SDL3_WindowServices_BeginWindowTeardown,
	SDL3_WindowServices_FinishWindowTeardown,
	SDL3_WindowServices_GetDesktopResolution,
	SDL3_WindowServices_PreferCompatibilityFallbackFirst,
	SDL3_WindowServices_CountContextError,
	SDL3_WindowServices_CreateGLContext,
	SDL3_WindowServices_MakeGLContextCurrent,
	SDL3_WindowServices_DestroyGLContext,
	SDL3_WindowServices_IsGLContextCurrent,
	SDL3_WindowServices_SwapGLWindow,
	SDL3_WindowServices_SetGLSwapInterval,
	SDL3_WindowServices_GetGLSwapInterval,
	SDL3_WindowServices_GetGLAttribute,
	SDL3_WindowServices_GetGLProcAddress,
	SDL3_WindowServices_GetVideoErrorString,
	SDL3_WindowServices_InitInput,
	SDL3_WindowServices_ShutdownInput,
	SDL3_WindowServices_GrabMouseCursor,
	SDL3_WindowServices_GetVulkanInstanceExtensions,
	SDL3_WindowServices_CreateVulkanSurface,
	SDL3_WindowServices_QueryWindowState,
	SDL3_WindowServices_ApplyScreenParmsStrict,
	SDL3_WindowServices_RetainVideoSystem,
	SDL3_WindowServices_ReleaseVideoSystem,
	SDL3_WindowServices_QueryDisplayHDRState,
};

const renderWindowServices_t *Sys_GetRenderWindowServices(void) {
	return &s_sdl3WindowServices;
}

#if !defined( ID_DEDICATED ) && !defined( __ANDROID__ ) && !( defined( __APPLE__ ) && TARGET_OS_IPHONE )
namespace {

struct sdl3BrowseDirState_t {
	std::mutex mutex;
	bool inFlight = false;
	bool hasResult = false;
	bool cancelled = false;
	int requestTag = 0;
	std::string selectedPath;
};

sdl3BrowseDirState_t g_sdl3BrowseDirState;

void SDLCALL SDL3_BrowseDirectoryCallback( void *userdata, const char *const *filelist, int filter ) {
	(void)filter;
	const int tag = static_cast<int>( reinterpret_cast<intptr_t>( userdata ) );
	std::lock_guard<std::mutex> lock( g_sdl3BrowseDirState.mutex );
	g_sdl3BrowseDirState.inFlight = false;
	g_sdl3BrowseDirState.hasResult = true;
	g_sdl3BrowseDirState.requestTag = tag;
	if ( filelist != NULL && filelist[0] != NULL && filelist[0][0] != '\0' ) {
		g_sdl3BrowseDirState.selectedPath = filelist[0];
		g_sdl3BrowseDirState.cancelled = false;
	} else {
		g_sdl3BrowseDirState.selectedPath.clear();
		g_sdl3BrowseDirState.cancelled = true;
	}
}

} // namespace
#endif

bool Sys_CanBrowseDirectory( void ) {
#if defined( ID_DEDICATED ) || defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE )
	return false;
#else
	return Sys_CanOpenFileManager() && s_sdlWindow != NULL;
#endif
}

bool Sys_BrowseDirectory( const char *initialPath, int requestTag ) {
#if defined( ID_DEDICATED ) || defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE )
	(void)initialPath;
	(void)requestTag;
	return false;
#else
	if ( !Sys_CanBrowseDirectory() ) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock( g_sdl3BrowseDirState.mutex );
		if ( g_sdl3BrowseDirState.inFlight ) {
			return false;
		}
		g_sdl3BrowseDirState.inFlight = true;
		g_sdl3BrowseDirState.hasResult = false;
		g_sdl3BrowseDirState.cancelled = false;
		g_sdl3BrowseDirState.requestTag = requestTag;
		g_sdl3BrowseDirState.selectedPath.clear();
	}
	const char *defaultLocation = NULL;
	if ( initialPath != NULL && initialPath[0] != '\0' && openq4::folder_policy::IsSafeAbsoluteOSPath( initialPath ) ) {
		defaultLocation = initialPath;
	}
	SDL_ShowOpenFolderDialog(
		SDL3_BrowseDirectoryCallback,
		reinterpret_cast<void *>( static_cast<intptr_t>( requestTag ) ),
		s_sdlWindow,
		defaultLocation,
		false );
	return true;
#endif
}

bool Sys_PollBrowseDirectoryResult( int &outRequestTag, idStr &outSelectedPath, bool &outCancelled ) {
#if defined( ID_DEDICATED ) || defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE )
	outRequestTag = 0;
	outSelectedPath.Clear();
	outCancelled = false;
	return false;
#else
	std::lock_guard<std::mutex> lock( g_sdl3BrowseDirState.mutex );
	if ( !g_sdl3BrowseDirState.hasResult ) {
		return false;
	}
	outRequestTag = g_sdl3BrowseDirState.requestTag;
	outSelectedPath = g_sdl3BrowseDirState.selectedPath.c_str();
	outCancelled = g_sdl3BrowseDirState.cancelled;
	g_sdl3BrowseDirState.hasResult = false;
	g_sdl3BrowseDirState.selectedPath.clear();
	return true;
#endif
}

/*
===============================================================================
	Context half of the seam. Physically renderer-owned; compiled into this
	translation unit only for build shapes that keep the statically linked
	renderer (macOS, legacy backends, dedicated). Module-only clients get the
	context half from the renderer module, which reaches this backend purely
	through renderWindowServices_t.
===============================================================================
*/
#ifndef OPENQ4_RENDERER_MODULE_ONLY
#define OPENQ4_SDL3_CONTEXT_IMPL 1
#define OPENQ4_SDL3_CONTEXT_ENCLOSED 1
#include "../../renderer/OpenGL/gl_ContextSDL3.cpp"
#endif
