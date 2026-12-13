/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company.

This file is part of the Doom 3 GPL Source Code. See docs/legal for details.

===========================================================================
*/

#include "../../idlib/precompiled.h"
#include "../../framework/CmdSystem.h"
#include "../../framework/Common.h"
#include "../../framework/Console.h"
#include "../../framework/CVarSystem.h"
#include "../../framework/EngineThreadAdoption.h"
#include "../../framework/Session.h"
#include "../posix/posix_public.h"
#include "../sys_public.h"

#include <TargetConditionals.h>

#define SDL_MAIN_HANDLED
#if !defined( OPENQ4_SWIFT_MAIN )
#include <SDL3/SDL_main.h>
#endif

#if TARGET_OS_IPHONE
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_system.h>
#include <SDL3/SDL_thread.h>
#include <SDL3/SDL_video.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <signal.h>
#include <atomic>
#include <mutex>
#include <vector>
#include <string>
#include <utility>
#endif

static void Sys_HandlePendingQuitSignal(void) {
	const int quitSignal = Posix_ConsumeQuitSignal();
	if (quitSignal == 0) {
		return;
	}

	Posix_SetExit(128 + quitSignal);
	common->Printf("Exiting on %s\n", Posix_SignalName(quitSignal));
	common->Quit();
}

#if TARGET_OS_IPHONE

// Optional hooks implemented by the Apple mobile app shell (mobile/apple/shell/).
// Declared weak so the engine links cleanly standalone as well as inside the
// iOS / visionOS app targets.
extern "C" __attribute__((weak)) void OpenQ4_Apple_MainReady( void );
extern "C" __attribute__((weak)) void OpenQ4_Apple_PreFrame( void );
extern "C" __attribute__((weak)) void OpenQ4_Apple_PostFrame( void );
extern "C" __attribute__((weak)) bool OpenQ4_Apple_ShouldPauseFrameLoop( void );
extern "C" __attribute__((weak)) void OpenQ4_Apple_OnEngineThreadStarted( void );
extern "C" __attribute__((weak)) bool OpenQ4_Apple_WaitForOnboarding( int *ioArgc, char ***ioArgv );

// The Objective-C runtime functions behind @autoreleasepool (libobjc), for the
// frame loop in this C++ file.
extern "C" void *objc_autoreleasePoolPush( void );
extern "C" void objc_autoreleasePoolPop( void *pool );

namespace {
std::atomic<bool> appleEngineThreadRunning{ false };
std::atomic<bool> appleEngineStopRequested{ false };
std::atomic<bool> appleFrameTickSignaled{ false };
// True once the engine thread holds the POSIX main-thread identity, so its
// frame drains SDL's event queue; the UIKit thread then pumps SDL each tick.
std::atomic<bool> appleEngineDrainsSDLEvents{ false };
pthread_mutex_t appleFrameMutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t appleFrameCond = PTHREAD_COND_INITIALIZER;
pthread_t appleEngineThread;
thread_local bool appleOnEngineThread = false;
// The window whose display link paces frames, and whether a UIKit-thread
// attach to a replacement window is on its way.
std::atomic<SDL_WindowID> appleFrameTickWindow{ 0 };
std::atomic<bool> appleFrameTickAttachQueued{ false };

// Alternate stack for fatal signal handlers on the engine thread. sigaltstack
// is per-thread, and Posix_InitSigs installs its stack on the UIKit thread.
unsigned char appleEngineSignalStack[ 64 * 1024 ];

// The engine thread has no run loop to drain autorelease pools, so each frame
// drains what the frameworks autorelease during it.
struct appleAutoreleasePool_t {
	appleAutoreleasePool_t() : pool( objc_autoreleasePoolPush() ) {}
	~appleAutoreleasePool_t() { objc_autoreleasePoolPop( pool ); }
	appleAutoreleasePool_t( const appleAutoreleasePool_t & ) = delete;
	appleAutoreleasePool_t &operator=( const appleAutoreleasePool_t & ) = delete;
	void *pool;
};

// The cvar system is single-threaded. While the engine thread runs frames,
// writes from other threads wait here until it applies them, and readers on
// other threads get the copies it makes before each frame.
std::mutex appleCvarMutex;
std::vector<std::pair<std::string, std::string>> appleCvarQueue;

struct appleCvarCopy_t {
	std::string	name;
	std::string	value;
	bool		copied;
};
std::vector<appleCvarCopy_t> appleCvarCopies;

// Copies value into a caller's buffer of bufferSize (at least 1) bytes.
void Apple_CopyCvarValue( const char *value, char *buffer, size_t bufferSize ) {
	size_t length = strlen( value );
	if ( length >= bufferSize ) {
		length = bufferSize - 1;
	}
	memcpy( buffer, value, length );
	buffer[length] = '\0';
}

void Apple_ApplyQueuedCvars( void ) {
	std::vector<std::pair<std::string, std::string>> pending;
	{
		std::lock_guard<std::mutex> lock( appleCvarMutex );
		pending.swap( appleCvarQueue );
		// Until the copies below are made, readers get the values being set.
		for ( const std::pair<std::string, std::string> &entry : pending ) {
			for ( appleCvarCopy_t &copy : appleCvarCopies ) {
				if ( idStr::Icmp( copy.name.c_str(), entry.first.c_str() ) == 0 ) {
					copy.value = entry.second;
					copy.copied = true;
				}
			}
		}
	}
	if ( cvarSystem == nullptr ) {
		return;
	}
	// Set without the lock, so the UIKit thread never waits on a cvar change.
	for ( const std::pair<std::string, std::string> &entry : pending ) {
		cvarSystem->SetCVarString( entry.first.c_str(), entry.second.c_str() );
	}
	std::lock_guard<std::mutex> lock( appleCvarMutex );
	for ( appleCvarCopy_t &copy : appleCvarCopies ) {
		copy.value = cvarSystem->GetCVarString( copy.name.c_str() );
		copy.copied = true;
	}
}

void Apple_SignalFrameTick( void *userdata ) {
	(void)userdata;
	// SDL gathers device input and runs its main-thread callbacks only when
	// pumped, and its pump must run on the UIKit thread. CADisplayLink calls
	// this there, before the frame that drains the queue.
	if ( appleEngineDrainsSDLEvents.load( std::memory_order_acquire )
			&& SDL_IsMainThread() && SDL_WasInit( SDL_INIT_EVENTS ) != 0 ) {
		SDL_PumpEvents();
	}
	pthread_mutex_lock( &appleFrameMutex );
	appleFrameTickSignaled.store( true, std::memory_order_release );
	pthread_cond_signal( &appleFrameCond );
	pthread_mutex_unlock( &appleFrameMutex );
}

// UIKit thread: paces frames with the CADisplayLink of SDL's first window.
bool Apple_AttachFrameTicks( void ) {
	int numWindows = 0;
	SDL_Window **windows = SDL_GetWindows( &numWindows );
	bool attached = false;
	if ( windows != NULL && numWindows > 0 && windows[0] != NULL
			&& SDL_SetiOSAnimationCallback( windows[0], 1, Apple_SignalFrameTick, NULL ) ) {
		appleFrameTickWindow.store( SDL_GetWindowID( windows[0] ), std::memory_order_release );
		attached = true;
	}
	if ( windows != NULL ) {
		SDL_free( windows );
	}
	return attached;
}

void Apple_ReattachFrameTicks( void *context ) {
	(void)context;
	(void)Apple_AttachFrameTicks();
	appleFrameTickAttachQueued.store( false, std::memory_order_release );
	// The engine thread waits for the tick its lost display link would have
	// sent. If no window took the display link, it asks again after the frame.
	Apple_SignalFrameTick( nullptr );
}

// Engine thread, after each frame. A full renderer restart destroys the SDL
// window, and SDL stops that window's display link with it, which would leave
// this thread waiting for a tick forever: the new window takes over pacing.
void Apple_KeepFrameTicksAttached( void ) {
	if ( SDL_WasInit( SDL_INIT_VIDEO ) == 0 ) {
		return;
	}
	const SDL_WindowID paced = appleFrameTickWindow.load( std::memory_order_acquire );
	if ( paced != 0 && SDL_GetWindowFromID( paced ) != NULL ) {
		return;
	}
	int numWindows = 0;
	SDL_Window **windows = SDL_GetWindows( &numWindows );
	if ( windows == NULL ) {
		return;
	}
	SDL_free( windows );
	if ( numWindows > 0 && !appleFrameTickAttachQueued.exchange( true, std::memory_order_acq_rel ) ) {
		dispatch_async_f( dispatch_get_main_queue(), nullptr, Apple_ReattachFrameTicks );
	}
}

void *Apple_EngineThreadMain( void *userdata ) {
	(void)userdata;
	pthread_setname_np( "openQ4-engine" );
	appleOnEngineThread = true;

	// Without its own alternate stack, a stack overflow on this thread could
	// not write the fatal diagnostics.
	stack_t signalStack = {};
	signalStack.ss_sp = appleEngineSignalStack;
	signalStack.ss_size = sizeof( appleEngineSignalStack );
	(void)sigaltstack( &signalStack, nullptr );

	// Adopt every main-thread-bound engine owner onto this 16 MB worker thread
	// before the first frame runs.
	(void)OpenQ4_AdoptEngineThread();
	appleEngineDrainsSDLEvents.store( Posix_IsMainThread(), std::memory_order_release );
	if ( OpenQ4_Apple_OnEngineThreadStarted != nullptr ) {
		OpenQ4_Apple_OnEngineThreadStarted();
	}

	while ( !appleEngineStopRequested.load( std::memory_order_acquire ) ) {
		pthread_mutex_lock( &appleFrameMutex );
		while ( !appleFrameTickSignaled.load( std::memory_order_acquire )
				&& !appleEngineStopRequested.load( std::memory_order_acquire ) ) {
			pthread_cond_wait( &appleFrameCond, &appleFrameMutex );
		}
		appleFrameTickSignaled.store( false, std::memory_order_release );
		pthread_mutex_unlock( &appleFrameMutex );

		if ( appleEngineStopRequested.load( std::memory_order_acquire ) ) {
			break;
		}
		if ( OpenQ4_Apple_ShouldPauseFrameLoop != nullptr && OpenQ4_Apple_ShouldPauseFrameLoop() ) {
			continue;
		}

		const appleAutoreleasePool_t autoreleasePool;
		Sys_HandlePendingQuitSignal();
		Apple_ApplyQueuedCvars();
		if ( OpenQ4_Apple_PreFrame != nullptr ) {
			OpenQ4_Apple_PreFrame();
		}
		common->Frame();
		if ( OpenQ4_Apple_PostFrame != nullptr ) {
			OpenQ4_Apple_PostFrame();
		}
		Apple_KeepFrameTicksAttached();
	}

	// SDL frees the event memory this thread took only when it cleans its TLS.
	SDL_CleanupTLS();
	appleEngineThreadRunning.store( false, std::memory_order_release );
	return nullptr;
}

bool Apple_StartEngineThread( void ) {
	if ( appleEngineThreadRunning.exchange( true, std::memory_order_acq_rel ) ) {
		return true;
	}
	appleEngineStopRequested.store( false, std::memory_order_release );

	pthread_attr_t attr;
	pthread_attr_init( &attr );
	// Quake 4's game/renderer/decl recursion exceeds iOS's 512 KB secondary
	// pthread default; allocate a 16 MB stack matching desktop headroom.
	const size_t kEngineStackBytes = 16u * 1024u * 1024u;
	(void)pthread_attr_setstacksize( &attr, kEngineStackBytes );
	const int rc = pthread_create( &appleEngineThread, &attr, Apple_EngineThreadMain, nullptr );
	pthread_attr_destroy( &attr );
	if ( rc != 0 ) {
		appleEngineThreadRunning.store( false, std::memory_order_release );
		common->FatalError( "Apple_StartEngineThread: pthread_create failed (%d)", rc );
		return false;
	}
	return true;
}
} // namespace

extern "C" void OpenQ4_Apple_TriggerFrameTick( void ) {
	Apple_SignalFrameTick( nullptr );
}

extern "C" void OpenQ4_Apple_ExecuteConsoleCommand( const char *cmd ) {
	if ( cmd == nullptr || cmd[0] == '\0' || cmdSystem == nullptr ) {
		return;
	}
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, cmd );
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "\n" );
}

extern void Sys_SetTouchMotion( float side, float forward, float yaw, float pitch, bool active, unsigned buttons, unsigned canceledButtons, int nextWeapon, int reload );
extern void Sys_ResetTouchMotion( void );
extern void Sys_SetTouchScreenTap( float ndcX, float ndcY );

extern "C" void OpenQ4_Apple_SetTouchMotion(
	float side, float forward, float yawDeg, float pitchDeg,
	bool active, unsigned int buttons, unsigned int canceledButtons,
	int nextWeaponTaps, int reloadTaps ) {
	Sys_SetTouchMotion( side, forward, yawDeg, pitchDeg, active, buttons, canceledButtons, nextWeaponTaps, reloadTaps );
}

extern "C" void OpenQ4_Apple_ResetTouchMotion( void ) {
	Sys_ResetTouchMotion();
}

extern "C" void OpenQ4_Apple_SetTouchScreenTap( float ndcX, float ndcY ) {
	Sys_SetTouchScreenTap( ndcX, ndcY );
}

extern "C" void OpenQ4_Apple_SetTouchHudInsets( float topWindowPoints, float bottomEdgeWindowPoints ) {
	Sys_SetTouchHudInsets( topWindowPoints, bottomEdgeWindowPoints );
}

extern "C" void OpenQ4_Apple_SetHostAudioDuckGain( float gain ) {
	Sys_SetHostAudioDuckGain( gain );
}

extern "C" void OpenQ4_Apple_SetCvar( const char *name, const char *value ) {
	if ( name == nullptr || name[0] == '\0' || value == nullptr || cvarSystem == nullptr ) {
		return;
	}
	if ( appleEngineThreadRunning.load( std::memory_order_acquire ) && !appleOnEngineThread ) {
		// Queued for the engine thread's next frame; a newer write to the same
		// cvar replaces the queued value.
		std::lock_guard<std::mutex> lock( appleCvarMutex );
		for ( std::pair<std::string, std::string> &entry : appleCvarQueue ) {
			if ( idStr::Icmp( entry.first.c_str(), name ) == 0 ) {
				entry.second = value;
				return;
			}
		}
		appleCvarQueue.emplace_back( name, value );
		return;
	}
	cvarSystem->SetCVarString( name, value );
}

// Copies a cvar's value into buffer and returns 1. While the engine thread runs
// frames, a reader on another thread gets the value queued for that thread, or
// else the copy it made before its latest frame. The first such read of a cvar
// returns 0: the engine thread copies it from its next frame on.
extern "C" int OpenQ4_Apple_CopyCvar( const char *name, char *buffer, size_t bufferSize ) {
	if ( name == nullptr || name[0] == '\0' || buffer == nullptr || bufferSize == 0 || cvarSystem == nullptr ) {
		return 0;
	}
	if ( !appleEngineThreadRunning.load( std::memory_order_acquire ) || appleOnEngineThread ) {
		Apple_CopyCvarValue( cvarSystem->GetCVarString( name ), buffer, bufferSize );
		return 1;
	}
	std::lock_guard<std::mutex> lock( appleCvarMutex );
	for ( const std::pair<std::string, std::string> &entry : appleCvarQueue ) {
		if ( idStr::Icmp( entry.first.c_str(), name ) == 0 ) {
			Apple_CopyCvarValue( entry.second.c_str(), buffer, bufferSize );
			return 1;
		}
	}
	for ( const appleCvarCopy_t &copy : appleCvarCopies ) {
		if ( idStr::Icmp( copy.name.c_str(), name ) == 0 ) {
			if ( !copy.copied ) {
				return 0;
			}
			Apple_CopyCvarValue( copy.value.c_str(), buffer, bufferSize );
			return 1;
		}
	}
	appleCvarCopies.push_back( appleCvarCopy_t{ name, std::string(), false } );
	return 0;
}

extern "C" int OpenQ4_Apple_IsInGame( void ) {
	if ( session == nullptr ) {
		return 0;
	}
	const char *mapName = session->GetCurrentMapName();
	if ( mapName == nullptr || mapName[0] == '\0' ) {
		return 0;
	}
	if ( session->IsGUIActive() || session->readDemo != nullptr ) {
		return 0;
	}
	if ( console != nullptr && console->Active() ) {
		return 0;
	}
	return 1;
}

extern "C" int OpenQ4_Apple_IsDemoPlayback( void ) {
	return ( session != nullptr && session->readDemo != nullptr ) ? 1 : 0;
}

extern "C" int OpenQ4_Apple_InitAndStartEngine( int argc, char **argv ) {
	Posix_EarlyInit();

	if ( OpenQ4_Apple_WaitForOnboarding != nullptr ) {
		if ( !OpenQ4_Apple_WaitForOnboarding( &argc, &argv ) ) {
			return 0;
		}
	}

	if ( argc > 1 && argv != NULL ) {
		common->Init( argc - 1, const_cast<const char **>( &argv[1] ), NULL );
	} else {
		common->Init( 0, NULL, NULL );
	}

	Sys_HandlePendingQuitSignal();
	Posix_LateInit();

	// From here on the running UIKit run loop drives every frame, so SDL's pump
	// must not spin that run loop itself. SDL_RunApp turns this off once main
	// returns; a SwiftUI host never calls SDL_RunApp.
	SDL_SetiOSEventPump( false );

	if ( !Apple_StartEngineThread() ) {
		return 1;
	}

	// Attach CADisplayLink frame pacing to the primary SDL window when present.
	(void)Apple_AttachFrameTicks();

	if ( OpenQ4_Apple_MainReady != nullptr ) {
		OpenQ4_Apple_MainReady();
	}

	// Signal one initial tick immediately so the first frame presents promptly.
	Apple_SignalFrameTick( nullptr );
	return 0;
}

#if !defined( OPENQ4_SWIFT_MAIN )
static int SDLCALL OpenQ4_Main(int argc, char **argv) {
	return OpenQ4_Apple_InitAndStartEngine( argc, argv );
}

int main(int argc, char **argv) {
	static char emptyArg0[] = "openQ4";
	char *emptyArgv[] = { emptyArg0, NULL };
	if (argc <= 0 || argv == NULL) {
		argc = 1;
		argv = emptyArgv;
	}
	return SDL_RunApp(argc, argv, OpenQ4_Main, NULL);
}
#endif

#else /* !TARGET_OS_IPHONE (macOS desktop) */

static int SDLCALL OpenQ4_Main(int argc, char **argv) {
	Posix_EarlyInit();

	if (argc > 1 && argv != NULL) {
		common->Init(argc - 1, const_cast<const char **>(&argv[1]), NULL);
	} else {
		common->Init(0, NULL, NULL);
	}

#ifndef ID_DEDICATED
	Sys_DestroySplash();
#endif
	Sys_HandlePendingQuitSignal();
	Posix_LateInit();

	while (1) {
		Sys_HandlePendingQuitSignal();
		common->Frame();
	}

	return 0;
}

int main(int argc, char **argv) {
	static char emptyArg0[] = "openQ4";
	char *emptyArgv[] = { emptyArg0, NULL };
	if (argc <= 0 || argv == NULL) {
		argc = 1;
		argv = emptyArgv;
	}
	return SDL_RunApp(argc, argv, OpenQ4_Main, NULL);
}

#endif /* TARGET_OS_IPHONE */
