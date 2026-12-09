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
#include <SDL3/SDL_system.h>
#include <SDL3/SDL_video.h>
#include <pthread.h>
#include <atomic>
#include <vector>
#include <string>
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

namespace {
std::atomic<bool> appleEngineThreadRunning{ false };
std::atomic<bool> appleEngineStopRequested{ false };
std::atomic<bool> appleFrameTickSignaled{ false };
pthread_mutex_t appleFrameMutex = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t appleFrameCond = PTHREAD_COND_INITIALIZER;
pthread_t appleEngineThread;

void Apple_SignalFrameTick( void *userdata ) {
	(void)userdata;
	pthread_mutex_lock( &appleFrameMutex );
	appleFrameTickSignaled.store( true, std::memory_order_release );
	pthread_cond_signal( &appleFrameCond );
	pthread_mutex_unlock( &appleFrameMutex );
}

void *Apple_EngineThreadMain( void *userdata ) {
	(void)userdata;
	pthread_setname_np( "openQ4-engine" );

	// Adopt every main-thread-bound engine owner onto this 16 MB worker thread
	// before the first frame runs.
	(void)OpenQ4_AdoptEngineThread();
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

		Sys_HandlePendingQuitSignal();
		if ( OpenQ4_Apple_PreFrame != nullptr ) {
			OpenQ4_Apple_PreFrame();
		}
		common->Frame();
		if ( OpenQ4_Apple_PostFrame != nullptr ) {
			OpenQ4_Apple_PostFrame();
		}
	}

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

extern "C" void OpenQ4_Apple_SetCvar( const char *name, const char *value ) {
	if ( name == nullptr || name[0] == '\0' || value == nullptr || cvarSystem == nullptr ) {
		return;
	}
	cvarSystem->SetCVarString( name, value );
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

	if ( !Apple_StartEngineThread() ) {
		return 1;
	}

	// Attach CADisplayLink frame pacing to the primary SDL window when present.
	int numWindows = 0;
	SDL_Window **windows = SDL_GetWindows( &numWindows );
	if ( windows != NULL && numWindows > 0 && windows[0] != NULL ) {
		SDL_SetiOSAnimationCallback( windows[0], 1, Apple_SignalFrameTick, NULL );
	}
	if ( windows != NULL ) {
		SDL_free( windows );
	}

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
