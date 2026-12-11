/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 GPL Source Code (?Doom 3 Source Code?).  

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

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/

#ifndef __SYS_PUBLIC__
#define __SYS_PUBLIC__

#include <stdint.h>

class idStr;

/*
===============================================================================

	Non-portable system services.

===============================================================================
*/


// Win32
#if defined(WIN32) || defined(_WIN32)

#define BUILD_OS_ID						0
#if defined( _M_X64 ) || defined( __x86_64__ )
	#define	BUILD_STRING				"win-x64"
	#define	CPUSTRING					"x64"
#elif defined( _M_IX86 ) || defined( __i386__ )
	#define	BUILD_STRING				"win-x86"
	#define	CPUSTRING					"x86"
#elif defined( _M_ARM64 ) || defined( __aarch64__ )
	#define	BUILD_STRING				"win-arm64"
	#define	CPUSTRING					"arm64"
#else
	#define	BUILD_STRING				"win-unknown"
	#define	CPUSTRING					"unknown"
#endif
#define CPU_EASYARGS					1

#define ALIGN16( x )					__declspec(align(16)) x
#define PACKED

#define _alloca16( x )					((void *)((((intptr_t)_alloca( (x)+15 )) + 15) & ~15))

#define PATHSEPERATOR_STR				"\\"
#define PATHSEPERATOR_CHAR				'\\'

#define ID_INLINE						__forceinline
#define ID_INLINE_EXTERN				__forceinline
#define ID_STATIC_TEMPLATE				static

#define assertmem( x, y )				assert( _CrtIsValidPointer( x, y, true ) )

#endif

// Mac OSX / iOS / visionOS
#if defined(MACOS_X) || defined(__APPLE__)

#define BUILD_OS_ID					1
#include <TargetConditionals.h>
#ifdef __ppc__
	#define	BUILD_STRING				"macos-ppc"
	#define	CPUSTRING					"ppc"
	#define CPU_EASYARGS				0
#elif defined(__i386__)
	#define	BUILD_STRING				"macos-x86"
	#define	CPUSTRING					"x86"
	#define CPU_EASYARGS				1
#elif defined(__x86_64__)
	#if defined(TARGET_OS_VISION) && TARGET_OS_VISION
		#define	BUILD_STRING			"visionos-sim-x64"
	#elif defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
		#define	BUILD_STRING			"ios-sim-x64"
	#else
		#define	BUILD_STRING			"macos-x64"
	#endif
	#define	CPUSTRING					"x64"
	#define CPU_EASYARGS				1
#elif defined(__aarch64__) || defined(__arm64__)
	#if defined(TARGET_OS_VISION) && TARGET_OS_VISION
		#if defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR
			#define	BUILD_STRING		"visionos-sim-arm64"
		#else
			#define	BUILD_STRING		"visionos-arm64"
		#endif
	#elif defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
		#if defined(TARGET_OS_SIMULATOR) && TARGET_OS_SIMULATOR
			#define	BUILD_STRING		"ios-sim-arm64"
		#else
			#define	BUILD_STRING		"ios-arm64"
		#endif
	#else
		#define	BUILD_STRING			"macos-arm64"
	#endif
	#define	CPUSTRING					"arm64"
	#define CPU_EASYARGS				1
#else
	#define	BUILD_STRING				"macos-unknown"
	#define	CPUSTRING					"unknown"
	#define CPU_EASYARGS				1
#endif

// Clang rejects an alignment attribute that trails a declarator with a
// constructor initialiser, so prefix the declaration the way the Linux
// branch does and keep parenthesised initialisers building on macOS.
#define ALIGN16( x )					__attribute__((aligned(16))) x

#ifdef __MWERKS__
#define PACKED
#include <alloca.h>
#else
#define PACKED							__attribute__((packed))
#endif

#define _alloca							alloca
#define _alloca16( x )					((void *)((((intptr_t)alloca( (x)+15 )) + 15) & ~15))

#define PATHSEPERATOR_STR				"/"
#define PATHSEPERATOR_CHAR				'/'

#define __cdecl
#define ASSERT							assert

#define ID_INLINE						inline
#define ID_INLINE_EXTERN				inline
#define ID_STATIC_TEMPLATE

#define assertmem( x, y )

#endif


// Linux
#ifdef __linux__

#ifdef __i386__
	#define	BUILD_STRING				"linux-x86"
	#define BUILD_OS_ID					2
	#define CPUSTRING					"x86"
	#define CPU_EASYARGS				1
#elif defined(__ppc__)
	#define	BUILD_STRING				"linux-ppc"
	#define BUILD_OS_ID					2
	#define CPUSTRING					"ppc"
	#define CPU_EASYARGS				0
#elif defined(__x86_64__)
	#define	BUILD_STRING				"linux-x64"
	#define BUILD_OS_ID					2
	#define CPUSTRING					"x64"
	#define CPU_EASYARGS				1
#elif defined(__aarch64__) || defined(__arm64__)
	#define	BUILD_STRING				"linux-arm64"
	#define BUILD_OS_ID					2
	#define CPUSTRING					"arm64"
	#define CPU_EASYARGS				1
#endif

#define _alloca							alloca
#define _alloca16( x )					((void *)((((intptr_t)alloca( (x)+15 )) + 15) & ~15))

#define ALIGN16( x )					__attribute__((aligned(16))) x
#define PACKED							__attribute__((packed))

#define PATHSEPERATOR_STR				"/"
#define PATHSEPERATOR_CHAR				'/'

#define __cdecl
#define ASSERT							assert

#define ID_INLINE						inline
#define ID_INLINE_EXTERN				inline
#define ID_STATIC_TEMPLATE

#define assertmem( x, y )

#endif

#ifdef __GNUC__
#define id_attribute(x) __attribute__(x)
#else
#define id_attribute(x)  
#endif

typedef enum {
	CPUID_NONE							= 0x00000,
	CPUID_UNSUPPORTED					= 0x00001,	// unsupported (386/486)
	CPUID_GENERIC						= 0x00002,	// unrecognized processor
	CPUID_INTEL							= 0x00004,	// Intel
	CPUID_AMD							= 0x00008,	// AMD
	CPUID_MMX							= 0x00010,	// Multi Media Extensions
	CPUID_3DNOW							= 0x00020,	// 3DNow!
	CPUID_SSE							= 0x00040,	// Streaming SIMD Extensions
	CPUID_SSE2							= 0x00080,	// Streaming SIMD Extensions 2
	CPUID_SSE3							= 0x00100,	// Streaming SIMD Extentions 3 aka Prescott's New Instructions
	CPUID_ALTIVEC						= 0x00200,	// AltiVec
	CPUID_HTT							= 0x01000,	// Hyper-Threading Technology
	CPUID_CMOV							= 0x02000,	// Conditional Move (CMOV) and fast floating point comparison (FCOMI) instructions
	CPUID_FTZ							= 0x04000,	// Flush-To-Zero mode (denormal results are flushed to zero)
	CPUID_DAZ							= 0x08000	// Denormals-Are-Zero mode (denormal source operands are set to zero)
} cpuid_t;

typedef enum {
	FPU_EXCEPTION_INVALID_OPERATION		= 1,
	FPU_EXCEPTION_DENORMALIZED_OPERAND	= 2,
	FPU_EXCEPTION_DIVIDE_BY_ZERO		= 4,
	FPU_EXCEPTION_NUMERIC_OVERFLOW		= 8,
	FPU_EXCEPTION_NUMERIC_UNDERFLOW		= 16,
	FPU_EXCEPTION_INEXACT_RESULT		= 32
} fpuExceptions_t;

typedef enum {
	FPU_PRECISION_SINGLE				= 0,
	FPU_PRECISION_DOUBLE				= 1,
	FPU_PRECISION_DOUBLE_EXTENDED		= 2
} fpuPrecision_t;

typedef enum {
	FPU_ROUNDING_TO_NEAREST				= 0,
	FPU_ROUNDING_DOWN					= 1,
	FPU_ROUNDING_UP						= 2,
	FPU_ROUNDING_TO_ZERO				= 3
} fpuRounding_t;

typedef enum {
	AXIS_SIDE,
	AXIS_FORWARD,
	AXIS_UP,
	AXIS_ROLL,
	AXIS_YAW,
	AXIS_PITCH,
	MAX_JOYSTICK_AXIS
} joystickAxis_t;

typedef enum {
	SE_NONE,				// evTime is still valid
	SE_KEY,					// key code/down flag; optional KeyEventMetadata.h payload captures modifiers/repeat
	SE_CHAR,				// evValue is an ascii char
	SE_MOUSE,				// evValue and evValue2 are reletive signed x / y moves
	SE_JOYSTICK_AXIS,		// evValue is an axis number and evValue2 is the current state (-127 to 127)
	SE_CONSOLE,				// evPtr is a char*, from typing something at a non-game console
	SE_RETAINED_UI			// engine-owned retained input payload; consumed before game/legacy GUI dispatch
} sysEventType_t;

typedef enum {
	M_ACTION1,
	M_ACTION2,
	M_ACTION3,
	M_ACTION4,
	M_ACTION5,
	M_ACTION6,
	M_ACTION7,
	M_ACTION8,
	M_DELTAX,
	M_DELTAY,
	M_DELTAZ
} sys_mEvents;

typedef struct sysEvent_s {
	sysEventType_t	evType;
	int				evValue;
	int				evValue2;
	int				evPtrLength;		// bytes of data pointed to by evPtr, for journaling
	void *			evPtr;				// this must be manually freed if not NULL
} sysEvent_t;

typedef struct sysMemoryStats_s {
	int memoryLoad;
	int totalPhysical;
	int availPhysical;
	int totalPageFile;
	int availPageFile;
	int totalVirtual;
	int availVirtual;
	int availExtendedVirtual;
} sysMemoryStats_t;

typedef uintptr_t address_t;

#if defined( WIN32 ) || defined( _WIN32 )
typedef uintptr_t idSocketHandle_t;
#else
typedef int idSocketHandle_t;
#endif

template<class type> class idList;		// for Sys_ListFiles


void			Sys_Init( void );
void			Sys_Shutdown( void );
void			Sys_Error( const char *error, ...);
void			Sys_Quit( void );

bool			Sys_AlreadyRunning( void );
// gives up the single-instance lock Sys_AlreadyRunning took, for a client that
// became a dedicated server (which takes none), so the game can start again
void			Sys_ReleaseInstanceLock( void );

// note that this isn't journaled...
char *			Sys_GetClipboardData( void );
void			Sys_SetClipboardData( const char *string );
// Copies a captured image to the OS clipboard. rgbBottomUp holds width * height * 3
// packed RGB bytes (bottom row first, matching screenshot readback); pngData/pngBytes
// optionally supply an already-encoded PNG payload for MIME-based clipboards.
bool			Sys_SetClipboardImage( const unsigned char *rgbBottomUp, int width, int height,
					const unsigned char *pngData = NULL, int pngBytes = 0 );

// will go to the various text consoles
// NOT thread safe - never use in the async paths
void			Sys_Printf( const char *msg, ... )id_attribute((format(printf,1,2)));

// guaranteed to be thread-safe
void			Sys_DebugPrintf( const char *fmt, ... )id_attribute((format(printf,1,2)));
void			Sys_DebugVPrintf( const char *fmt, va_list arg );

// a decent minimum sleep time to avoid going below the process scheduler speeds
#define			SYS_MINSLEEP	20

// allow game to yield CPU time
// NOTE: due to SYS_MINSLEEP this is very bad portability karma, and should be completely removed
void			Sys_Sleep( int msec );

// Sys_Milliseconds should only be used for profiling purposes,
// any game related timing information should come from event timestamps
int				Sys_Milliseconds( void );

// Fill a caller-owned buffer from the operating system CSPRNG. Gameplay
// random generators and timing entropy are never substitutes for this API.
// Implementations leave the buffer untouched when validation fails.
bool			Sys_GetSecureRandomBytes( void *buffer, int bytes );

// for accurate performance testing; a monotonic wall clock, not CPU cycles
double			Sys_GetClockTicks( void );
double			Sys_ClockTicksPerSecond( void );

// display-only CPU frequency estimate, 0.0 when unavailable
double			Sys_GetApproximateProcessorFrequencyHz( void );
idStr			Sys_FormatFrequency( double hertz );
idStr			Sys_FormatMemoryMB( int megabytes );
idStr			Sys_FormatProcessorSummary( const char *modelName, const char *architecture, int physicalCores, int logicalCores, int packages, double hertz );

// returns a selection of the CPUID_* flags
cpuid_t			Sys_GetProcessorId( void );
const char *	Sys_GetProcessorString( void );

// returns true if the FPU stack is empty
bool			Sys_FPU_StackIsEmpty( void );

// empties the FPU stack
void			Sys_FPU_ClearStack( void );

// returns the FPU state as a string
const char *	Sys_FPU_GetState( void );

// enables the given FPU exceptions
void			Sys_FPU_EnableExceptions( int exceptions );

// sets the FPU precision
void			Sys_FPU_SetPrecision( int precision );

// sets the FPU rounding mode
void			Sys_FPU_SetRounding( int rounding );

// sets Flush-To-Zero mode (only available when CPUID_FTZ is set)
void			Sys_FPU_SetFTZ( bool enable );

// sets Denormals-Are-Zero mode (only available when CPUID_DAZ is set)
void			Sys_FPU_SetDAZ( bool enable );

// returns amount of system ram
int				Sys_GetSystemRam( void );

// returns amount of video ram
int				Sys_GetVideoRam( void );
// queries the current desktop resolution for the active display selection
bool			Sys_GetDesktopResolution( int *width, int *height );
// counts display topology changes (SDL display events and a window moving to
// another display or scale), so cached display lists know when to recapture
unsigned long long	Sys_DisplayTopologyGeneration( void );

// returns amount of drive space in path
int				Sys_GetDriveFreeSpace( const char *path );

// returns memory stats
void			Sys_GetCurrentMemoryStatus( sysMemoryStats_t &stats );
void			Sys_GetExeLaunchMemoryStatus( sysMemoryStats_t &stats );
// this process's private memory (commit charge, or anonymous resident memory plus swap)
// and resident set, in bytes; false where the OS reports neither
bool			Sys_GetProcessMemoryUsage( unsigned long long &privateBytes, unsigned long long &residentBytes );

// returns heap memory the allocator holds free to the OS; called after a level
// load, where it is most worth its cost. A no-op where the allocator does this itself.
void			Sys_ReleaseFreeHeapMemory( void );

// lock and unlock memory
bool			Sys_LockMemory( void *ptr, int bytes );
bool			Sys_UnlockMemory( void *ptr, int bytes );

// set amount of physical work memory
void			Sys_SetPhysicalWorkMemory( int minBytes, int maxBytes );

// allows retrieving the call stack at execution points
void			Sys_GetCallStack( address_t *callStack, const int callStackSize );
const char *	Sys_GetCallStackStr( const address_t *callStack, const int callStackSize );
const char *	Sys_GetCallStackCurStr( int depth );
const char *	Sys_GetCallStackCurAddressStr( int depth );
void			Sys_ShutdownSymbols( void );

// DLL loading, the path should be a fully qualified OS path to the DLL file to be loaded
intptr_t		Sys_DLL_Load( const char *dllName );
void *			Sys_DLL_GetProcAddress(intptr_t dllHandle, const char *procName );
void			Sys_DLL_Unload(intptr_t dllHandle );

// event generation
void			Sys_GenerateEvents( void );
sysEvent_t		Sys_GetEvent( void );
void			Sys_ClearEvents( void );
// true while queued events wait for Sys_GetEvent
bool			Sys_HasQueuedEvents( void );

// input is tied to windows, so it needs to be started up and shut down whenever 
// the main window is recreated
void			Sys_InitInput( void );
void			Sys_ShutdownInput( void );


/*
===============================================================================

	Engine-owned window state (Phase B5a of the renderer-module seam).

	The platform window layer owns these fields; GUI/session code reads them
	here instead of through the renderer's glConfig. Until the window seam
	completes (B5b), the platform layer also mirrors each write into glConfig
	so the statically-linked renderer keeps frame-exact values.

===============================================================================
*/

typedef struct engineWindowState_s {
	int			vidWidth;			// framebuffer pixel size
	int			vidHeight;
	int			uiViewportX;		// UI-safe viewport inside the framebuffer
	int			uiViewportY;
	int			uiViewportWidth;
	int			uiViewportHeight;
	int			displayFrequency;
	bool		isFullscreen;
	float		displayScale;     // physical pixels per density-independent UI unit
	float		pixelDensityX;   // window-coordinate to framebuffer conversion
	float		pixelDensityY;
	// The window's safe area (clear of camera cutouts, rounded corners and
	// system bars) as framebuffer-pixel insets from each framebuffer edge.
	int			safeAreaLeft;
	int			safeAreaTop;
	int			safeAreaRight;
	int			safeAreaBottom;
} engineWindowState_t;

extern engineWindowState_t engineWindowState;

// Platform-neutral mobile/host audio ducking and touch chrome HUD clearance
// (shared by iOS/visionOS shells and Android audio focus / touch controls).
void			Sys_SetHostAudioDuckGain( float gain );
float			Sys_GetHostAudioDuckGain( void );
void			Sys_SetTouchHudInsets( float topWindowPoints, float bottomEdgeWindowPoints );
float			Sys_GetTouchHudTopInset( void );
float			Sys_GetTouchHudBottomEdge( void );

// NULL-terminated list of the sys_lang values the engine knows, in the order
// the cvar offers them. Framework code matches string-table and pak names
// against it so a stray file cannot invent a language with no font or codepage
// policy behind it.
extern const char *	sysLanguageNames[];

// window/context teardown owned by the platform layer; declared here so
// framework code does not need renderer-internal headers to reach them
void			GLimp_Shutdown( void );
void			GLimp_PreserveWindowOnShutdown( bool preserve );
void			Sys_ClearInputEvents( void );
void			Sys_InitScanTable( void );
const unsigned char *Sys_GetScanTable( void );
unsigned char	Sys_GetConsoleKey( bool shifted );
// map a scancode key to a char
// does nothing on win32, as SE_KEY == SE_CHAR there
// on other OSes, consider the keyboard mapping
unsigned char	Sys_MapCharForKey( int key );
// Return a localized layout display label (UTF-8/ASCII) for a layout-independent
// K_SC_* scancode keynum using the active keyboard layout, or NULL if unavailable.
const char *	Sys_GetLocalizedKeyName( int keynum );

// keyboard input polling
int				Sys_PollKeyboardInputEvents( void );
int				Sys_ReturnKeyboardInputEvent( const int n, int &ch, bool &state );
void			Sys_EndKeyboardInputEvents( void );

// mouse input polling
int				Sys_PollMouseInputEvents( void );
int				Sys_ReturnMouseInputEvent( const int n, int &action, int &value );
void			Sys_EndMouseInputEvents( void );

// joystick input polling
int				Sys_PollJoystickInputEvents( void );
int				Sys_ReturnJoystickInputEvent( const int n, int &axis, int &value );
void			Sys_EndJoystickInputEvents( void );
bool			Sys_GetJoystickAxisState( int axis, int &value );
bool			Sys_SetJoystickRumble( float lowFrequency, float highFrequency, int durationMsec );
// openQ4 (PAD-04): view rotation gyro motion has earned since the usercmd last
// took it, in degrees of the view angles (yaw to the left, pitch downwards),
// already scaled by the gyro's own ratio. consume false only looks (late look).
bool			Sys_GetGyroLook( float &yaw, float &pitch, bool consume );
// openQ4 (PAD-08): haptics and lights beyond the two rumble motors, each where
// the controller has it and each with its own switch. The trigger motors
// (0..1 each), and what the controller's light and trigger feel follow: the
// held weapon's feel (CONTROLLER_FEEL_*), health 0..100 and team, -1 for none.
bool			Sys_SetJoystickTriggerRumble( float left, float right, int durationMsec );
void			Sys_SetControllerPlayerState( int weaponFeel, int health, int team );
// openQ4 (PAD-07): what the active controller is doing right now, for the
// Controls page's test panel. Sticks as the device reports them (-1..1, y
// down) before any dead zone; buttons as bits, bit n for K_JOY1 + n, the
// triggers' two among them once past Trigger Press; the gyro as the view rate
// it asks for in degrees a second (zero while gyro aiming and the gyro pointer
// are both off). motor is the rumble test's running step: 1 strong, 2 light,
// 3 left trigger, 4 right trigger, 0 none. steamInput: Steam stands between
// the game and the controller and passes no gyro or no touchpad on.
struct controllerTestState_t {
	bool			present;
	float			leftX, leftY, rightX, rightY;
	float			leftTrigger, rightTrigger;
	unsigned int	buttons;
	bool			hasGyro, hasRumble, hasTriggerRumble, steamInput;
	float			gyroYaw, gyroPitch;
	int				motor;
};
bool			Sys_GetControllerTestState( controllerTestState_t &state );
// Runs each motor the active controller has for a moment, one after another,
// whatever the Rumble switch says: the player asked to feel them.
void			Sys_StartControllerRumbleTest( void );
// openQ4 (PAD-05): whether the platform shows a keyboard of its own when a
// text field takes input (Android, a Steam Deck in game mode, a touch tablet).
// Where it does, the game's on-screen keyboard stays away.
bool			Sys_HasScreenKeyboardSupport( void );
enum {
	CONTROLLER_FEEL_NONE = 0,	// no trigger effect
	CONTROLLER_FEEL_LIGHT,		// automatic and light weapons: a little resistance
	CONTROLLER_FEEL_HEAVY,		// shotgun, launchers, railgun: firm resistance
	CONTROLLER_FEEL_BEAM		// lightning gun, gauntlet: a hum under the finger
};
// openQ4: controller rumble comes from two places. The sound system sends the
// rumble of what the player hears once a frame (Sys_UpdateJoystickRumble), and
// gameplay adds short pulses of its own, a shot or a hit (Sys_PulseJoystickRumble,
// idSys::ControllerRumblePulse). Each motor gets the stronger of the two until
// the pulse ends. Main thread only; in_joystickRumble and in_joystickRumbleScale
// apply to both.
void			Sys_UpdateJoystickRumble( float soundLowFrequency, float soundHighFrequency, int soundDurationMsec );
void			Sys_PulseJoystickRumble( float lowFrequency, float highFrequency, int durationMsec );
// a shot in the trigger that fires (whichever trigger is bound to attack), and
// a hit felt from its side: direction -1 from the left .. 1 from the right
void			Sys_PulseJoystickTriggerRumble( float strength, int durationMsec );
void			Sys_PulseJoystickRumbleDirected( float strength, float direction, int durationMsec );
// openQ4 VR: delivers a tracked-controller button exactly like a gamepad
// button, to the event queue (menus, console) and the key poll queue (usercmd
// bindings); mouse buttons are the menu pointer's clicks and take the mouse's
// route instead. Main thread only; implemented by the SDL3 client backend, the
// only one that builds OpenXR.
void			Sys_PostVRControllerKey( int key, bool down );
// openQ4 VR: the controller points at the virtual screen at (u, v), 0..1 left
// to right and top to bottom, or has left it. Moves the open menu's cursor the
// way the mouse would; returns false when no menu takes a pointer.
bool			Sys_PostVRPointer( bool onScreen, float u, float v );

// when the console is down, or the game is about to perform a lengthy
// operation like map loading, the system can release the mouse cursor
// when in windowed mode
void			Sys_GrabMouseCursor( bool grabIt );

void			Sys_ShowWindow( bool show );
bool			Sys_IsWindowVisible( void );
void			Sys_ShowConsole( int visLevel, bool quitOnClose );
void			Sys_ShowSplash( void );
// Stacks the splash above the newly shown game window, so it stays on screen
// until the engine presents its first frame and retires it with
// Sys_DestroySplash. NULL releases that stacking before the window goes away.
void			Sys_KeepSplashAboveWindow( void *nativeWindow );
// Long work before the first frame (idCommon::StartupCheckpoint) calls this:
// a splash that is still up keeps answering the desktop and, once the work has
// run for half a second, shows a moving activity bar. No-op without a splash.
void			Sys_UpdateSplash( void );
void			Sys_DestroySplash( void );


void			Sys_Mkdir( const char *path );
ID_TIME_T			Sys_FileTimeStamp( FILE *fp );
// NOTE: do we need to guarantee the same output on all platforms?
const char *	Sys_TimeStampToStr( ID_TIME_T timeStamp );
const char *	Sys_DefaultCDPath( void );
const char *	Sys_DefaultBasePath( void );
const char *	Sys_DefaultSavePath( void );
const char *	Sys_DefaultCachePath( void );
const char *	Sys_DefaultPicturesPath( void );
const char *	Sys_DefaultVideosPath( void );
const char *	Sys_EXEPath( void );

// Safe desktop file-manager handoff (separate from Sys_OpenURL's HTTP(S)-only policy).
bool			Sys_CanOpenFileManager( void );
bool			Sys_OpenDirectory( const char *osPath );
bool			Sys_RevealFile( const char *osPath );

// Async native OS directory picker (SDL3 SDL_ShowOpenFolderDialog on desktop).
// Results are marshaled safely onto the main thread via Sys_PollBrowseDirectoryResult.
bool			Sys_CanBrowseDirectory( void );
bool			Sys_BrowseDirectory( const char *initialPath, int requestTag );
bool			Sys_PollBrowseDirectoryResult( int &outRequestTag, idStr &outSelectedPath, bool &outCancelled );

// When the executable is associated with a platform application bundle
// (macOS openQ4.app), returns true and fills packageRoot with the trusted
// runtime-content root. Self-contained macOS apps use Contents/Resources;
// legacy adjacent packages return the directory beside the bundle. Returns
// false on platforms and layouts without a separate package root.
bool			Sys_GetPackageRootDirectory( char *packageRoot, int packageRootSize );

// Returns the trusted root used only for dynamic game-module discovery.
// Self-contained macOS apps keep flat Mach-O dylibs in Contents/Frameworks;
// legacy packages use their adjacent package root. Other platforms return
// false because their normal executable directory is already searched.
bool			Sys_GetGameModuleRootDirectory( char *moduleRoot, int moduleRootSize );

// use fs_debug to verbose Sys_ListFiles
// returns -1 if directory was not found (the list is cleared)
int				Sys_ListFiles( const char *directory, const char *extension, idList<class idStr> &list );

// know early if we are performing a fatal error shutdown so the error message doesn't get lost
void			Sys_SetFatalError( const char *error );

// display perference dialog
void			Sys_DoPreferences( void );

/*
==============================================================

	Networking

==============================================================
*/

typedef enum {
	NA_BAD,					// an address lookup failed
	NA_LOOPBACK,
	NA_BROADCAST,
	NA_IP,
	NA_IP6,
// jmarshall
	NA_BOT,
// jmarshall end
	// IPv6 has no broadcast address. NA_MULTICAST6 stands in for it during LAN
	// discovery and resolves to the net_mcast6addr group in the platform layer.
	// It is appended so the values above keep the numbering the game module was
	// built against.
	NA_MULTICAST6
} netadrtype_t;

typedef struct {
	netadrtype_t	type;
	unsigned char	ip[4];
	unsigned char	ip6[16];
	unsigned int	scopeId;
	unsigned short	port;
} netadr_t;

#define	PORT_ANY			-1

class idPort {
public:
				idPort();				// initializes the platform socket state and port
	virtual		~idPort();

	// if the InitForPort fails, the idPort.port field will remain 0
	bool		InitForPort( int portNumber );
	int			GetPort( void ) const { return bound_to.port; }
	netadr_t	GetAdr( void ) const { return bound_to; }
	void		Close();

	bool		GetPacket( netadr_t &from, void *data, int &size, int maxSize );
	bool		GetPacketBlocking( netadr_t &from, void *data, int &size, int maxSize, int timeout );
	void		SendPacket( const netadr_t to, const void *data, int size );

	int			packetsRead;
	int			bytesRead;

	int			packetsWritten;
	int			bytesWritten;

private:
	netadr_t	bound_to;		// interface and port
	idSocketHandle_t	netSocket;		// OS specific socket
	idSocketHandle_t	netSocket6;		// OS specific IPv6 socket
	void *		platformData;		// OS specific per-socket state
};

class idTCP {
public:
				idTCP();
	virtual		~idTCP();

	// if host is host:port, the value of port is ignored
	bool		Init( const char *host, int port );
	void		Close();

	// returns -1 on failure (and closes socket)
	// those are non blocking, can be used for polling
	// there is no buffering, you are not guaranteed to Read or Write everything in a single call
	// (specially on win32, see recv and send documentation)
	int			Read( void *data, int size );
	int			Write( void *data, int size );

private:
	netadr_t	address;		// remote address
	idSocketHandle_t	fd;				// OS specific socket
};

				// parses the port number
				// can also do DNS resolve if you ask for it.
				// NOTE: DNS resolve is a slow/blocking call, think before you use
				// ( could be exploited for server DoS )
bool			Sys_StringToNetAdr( const char *s, netadr_t *a, bool doDNSResolve );
				// every distinct address s names, up to maxCandidates, in the order a
				// connection should try them; the first is what Sys_StringToNetAdr
				// returns. Returns how many were written.
int				Sys_StringToNetAdrCandidates( const char *s, netadr_t *candidates, int maxCandidates, bool doDNSResolve );
const char *	Sys_NetAdrToString( const netadr_t a );
bool			Sys_IsLANAddress( const netadr_t a );
				// this machine's first non-loopback IPv4 address (no port)
bool			Sys_GetLocalIPAddress( netadr_t &out );
bool			Sys_CompareNetAdrBase( const netadr_t a, const netadr_t b );

void			Sys_InitNetworking( void );
void			Sys_ShutdownNetworking( void );
				// simulated network conditions (net_force*) and what each open port's
				// delay lines have done with them
void			Sys_NetImpairmentReport( void );


/*
==============================================================

	Multi-threading

==============================================================
*/

typedef unsigned int (*xthread_t)( void * );

typedef enum {
	THREAD_NORMAL,
	THREAD_ABOVE_NORMAL,
	THREAD_HIGHEST
} xthreadPriority;

typedef struct {
	const char *	name;
	uintptr_t		threadHandle;
	uint32_t		threadId;
	volatile bool	stopRequested;
} xthreadInfo;

const int MAX_THREADS				= 10;
extern xthreadInfo *g_threads[MAX_THREADS];
extern int			g_thread_count;

void				Sys_CreateThread( xthread_t function, void *parms, xthreadPriority priority, xthreadInfo &info, const char *name, xthreadInfo *threads[MAX_THREADS], int *thread_count );
void				Sys_DestroyThread( xthreadInfo& info ); // sets threadHandle back to 0
void				Sys_RequestThreadStop( xthreadInfo& info );
bool				Sys_IsThreadStopRequested( const xthreadInfo& info );
bool				Sys_IsCurrentThreadStopRequested( void );

// find the name of the calling thread
// if index != NULL, set the index in g_threads array (use -1 for "main" thread)
const char *		Sys_GetThreadName( int *index = 0 );
 
const int MAX_CRITICAL_SECTIONS		= 4;

enum {
	CRITICAL_SECTION_ZERO = 0,
	CRITICAL_SECTION_ONE,
	CRITICAL_SECTION_TWO,
	CRITICAL_SECTION_THREE
};

void				Sys_EnterCriticalSection( int index = CRITICAL_SECTION_ZERO );
void				Sys_LeaveCriticalSection( int index = CRITICAL_SECTION_ZERO );

const int MAX_TRIGGER_EVENTS		= 4;

enum {
	TRIGGER_EVENT_ZERO = 0,
	TRIGGER_EVENT_ONE,
	TRIGGER_EVENT_TWO,
	TRIGGER_EVENT_THREE
};

void				Sys_WaitForEvent( int index = TRIGGER_EVENT_ZERO );
void				Sys_TriggerEvent( int index = TRIGGER_EVENT_ZERO );

/*
==============================================================

	idSys

==============================================================
*/

class idSys {
public:
	virtual void			DebugPrintf( const char *fmt, ... )id_attribute((format(printf,2,3))) = 0;
	virtual void			DebugVPrintf( const char *fmt, va_list arg ) = 0;

	virtual double			GetClockTicks( void ) = 0;
	virtual double			ClockTicksPerSecond( void ) = 0;
	virtual cpuid_t			GetProcessorId( void ) = 0;
	virtual const char *	GetProcessorString( void ) = 0;
	virtual const char *	FPU_GetState( void ) = 0;
	virtual bool			FPU_StackIsEmpty( void ) = 0;
	virtual void			FPU_SetFTZ( bool enable ) = 0;
	virtual void			FPU_SetDAZ( bool enable ) = 0;

	virtual void			FPU_EnableExceptions( int exceptions ) = 0;

	virtual bool			LockMemory( void *ptr, int bytes ) = 0;
	virtual bool			UnlockMemory( void *ptr, int bytes ) = 0;

	virtual void			GetCallStack( address_t *callStack, const int callStackSize ) = 0;
	virtual const char *	GetCallStackStr( const address_t *callStack, const int callStackSize ) = 0;
	virtual const char *	GetCallStackCurStr( int depth ) = 0;
	virtual void			ShutdownSymbols( void ) = 0;

	virtual intptr_t		DLL_Load( const char *dllName ) = 0;
	virtual void *			DLL_GetProcAddress(intptr_t dllHandle, const char *procName ) = 0;
	virtual void			DLL_Unload(intptr_t dllHandle ) = 0;
	virtual void			DLL_GetFileName( const char *baseName, char *dllName, int maxLength ) = 0;

	virtual sysEvent_t		GenerateMouseButtonEvent( int button, bool down ) = 0;
	virtual sysEvent_t		GenerateMouseMoveEvent( int deltax, int deltay ) = 0;

	virtual void			OpenURL( const char *url, bool quit ) = 0;
	virtual void			StartProcess( const char *exePath, bool quit ) = 0;

	virtual int				Milliseconds(void) = 0;
	virtual bool			SecureRandomBytes( void *buffer, int bytes ) = 0;
	// openQ4: a short gamepad rumble from gameplay (0..1 per motor), mixed with
	// the sound system's rumble until it ends; see Sys_PulseJoystickRumble.
	virtual void			ControllerRumblePulse( float lowFrequency, float highFrequency, int durationMsec ) = 0;
	// openQ4 (PAD-08): a shot in the firing trigger's motor, a hit felt from
	// its side (direction -1 left .. 1 right), and the state the controller's
	// light and trigger feel follow; see Sys_SetControllerPlayerState.
	virtual void			ControllerTriggerPulse( float strength, int durationMsec ) = 0;
	virtual void			ControllerDirectionalPulse( float strength, float direction, int durationMsec ) = 0;
	virtual void			ControllerSetPlayerState( int weaponFeel, int health, int team ) = 0;
};

extern idSys *				sys;

bool Sys_LoadOpenAL( void );
void Sys_FreeOpenAL( void );

#define STRINGIZE_INDIRECT(F, X) F(X)
#define STRINGIZE(X) #X
#define __LINESTR__ STRINGIZE_INDIRECT(STRINGIZE, __LINE__)
#define __FILELINEFUNC__ (__FILE__ " " __LINESTR__ " " __FUNCTION__)
#define __FUNCLINE__ ( __FUNCTION__ " " __LINESTR__ )

#endif /* !__SYS_PUBLIC__ */
