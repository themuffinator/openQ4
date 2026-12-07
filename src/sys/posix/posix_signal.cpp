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
#include "../../idlib/precompiled.h"
#include "posix_public.h"
#include "../../renderer/RendererStartupDiagnostics.h"
#include "../../framework/GameModuleDiagnostics.h"

// module-only clients carry no renderer TUs; the crash breadcrumb loses the
// startup-phase detail rather than reaching into the module from a signal
// handler
static const char *Posix_RendererStartupPhaseName( void ) {
#ifdef OPENQ4_RENDERER_MODULE_ONLY
	return "unavailable (module renderer)";
#else
	return R_RendererStartupPhaseSignalName();
#endif
}

#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <atomic>

// glibc and Apple libSystem provide backtrace(); musl does not ship the header,
// and Android leaves fatal signals to its own runtime (Posix_InitSigs), so
// neither gets the stack dump.
#if !defined( __ANDROID__ ) && defined( __has_include )
#if __has_include( <execinfo.h> )
#include <execinfo.h>
#define OPENQ4_POSIX_SIGNAL_BACKTRACE 1
#endif
#endif

struct posixSignalRoute_t {
	int signum;
	const char *name;
	bool graceful;
};

static const posixSignalRoute_t signalRoutes[] = {
	{ SIGHUP, "SIGHUP", true },
	{ SIGINT, "SIGINT", true },
	{ SIGTERM, "SIGTERM", true },
	{ SIGQUIT, "SIGQUIT", true },
	{ SIGILL, "SIGILL", false },
	{ SIGTRAP, "SIGTRAP", false },
#if defined( SIGIOT ) && SIGIOT != SIGABRT
	{ SIGIOT, "SIGIOT", false },
#endif
	{ SIGBUS, "SIGBUS", false },
	{ SIGFPE, "SIGFPE", false },
	{ SIGSEGV, "SIGSEGV", false },
	{ SIGABRT, "SIGABRT", false },
	{ -1, NULL, false }
};

// Sized to match POSIX_CONSOLE_FATAL_SIZE (posix_syscon.cpp) so the fatal
// message is not truncated on its way to the console fatal buffer.
static char fatalError[ 4096 ];
static std::atomic<int> pendingQuitSignal( 0 );
static std::atomic<int> activeFatalSignal( 0 );
static_assert( std::atomic<int>::is_always_lock_free, "Signal handler flags must be lock-free" );
#if !defined( __ANDROID__ )
static unsigned char posix_altSignalStack[ 64 * 1024 ];
#endif

static const posixSignalRoute_t *Posix_FindSignalRoute( int signum ) {
	for ( int i = 0; signalRoutes[ i ].signum != -1; ++i ) {
		if ( signalRoutes[ i ].signum == signum ) {
			return &signalRoutes[ i ];
		}
	}
	return NULL;
}

const char *Posix_SignalName( int signum ) {
	const posixSignalRoute_t *route = Posix_FindSignalRoute( signum );
	if ( route != NULL ) {
		return route->name;
	}
	return "unknown signal";
}

static void Posix_WriteSignalText( const char *text ) {
	if ( text == NULL ) {
		return;
	}

	size_t length = 0;
	while ( text[ length ] != '\0' ) {
		length++;
	}
	if ( length > 0 ) {
		write( STDERR_FILENO, text, length );
	}
}

static void Posix_WriteSignalNumber( int value ) {
	char buffer[ 16 ];
	// filled back to front, so reserve the last byte for the terminator
	// Posix_WriteSignalText needs
	int pos = sizeof( buffer ) - 1;
	unsigned int number;

	buffer[ pos ] = '\0';

	if ( value < 0 ) {
		Posix_WriteSignalText( "-" );
		number = static_cast<unsigned int>( -( value + 1 ) ) + 1U;
	} else {
		number = static_cast<unsigned int>( value );
	}

	do {
		buffer[ --pos ] = static_cast<char>( '0' + ( number % 10 ) );
		number /= 10;
	} while ( number > 0 && pos > 0 );

	Posix_WriteSignalText( buffer + pos );
}

static void Posix_AppendBounded( char *dst, size_t dstSize, size_t &used, const char *src ) {
	if ( dst == NULL || dstSize == 0 || src == NULL ) {
		return;
	}
	while ( *src != '\0' && used + 1 < dstSize ) {
		dst[ used++ ] = *src++;
	}
	dst[ used ] = '\0';
}

/*
================
Posix_ClearSigs
================
*/
void Posix_ClearSigs( ) {
	struct sigaction action;
	
	/* Set up the structure */
	memset( &action, 0, sizeof( action ) );
	action.sa_handler = SIG_DFL;
	sigemptyset( &action.sa_mask );
	action.sa_flags = 0;

	for ( int i = 0; signalRoutes[ i ].signum != -1; ++i ) {
#if defined( __ANDROID__ )
		// Android's runtime owns fatal signal handlers, including deliberate
		// faults used by ART. Install/reset only our graceful quit routes.
		if ( !signalRoutes[ i ].graceful ) {
			continue;
		}
#endif
		if ( sigaction( signalRoutes[ i ].signum, &action, NULL ) != 0 ) {
			Sys_Printf( "Failed to reset %s handler: %s\n", signalRoutes[ i ].name, strerror( errno ) );
		}
	}
	if ( sigaction( SIGPIPE, &action, NULL ) != 0 ) {
		Sys_Printf( "Failed to reset SIGPIPE handler: %s\n", strerror( errno ) );
	}
}

/*
================
sig_handler
================
*/
static void sig_handler( int signum, siginfo_t *info, void *context ) {
	(void)info;
	(void)context;
	const int savedErrno = errno;

	const posixSignalRoute_t *route = Posix_FindSignalRoute( signum );
	if ( route != NULL && route->graceful ) {
		pendingQuitSignal.store( signum, std::memory_order_release );
		Posix_WriteSignalText( "openQ4: received " );
		Posix_WriteSignalText( route->name );
		Posix_WriteSignalText( ", requesting shutdown\n" );
		errno = savedErrno;
		return;
	}

	int expectedFatal = 0;
	if ( !activeFatalSignal.compare_exchange_strong( expectedFatal, signum, std::memory_order_acq_rel ) ) {
		// Another thread may already be writing the primary crash report/backtrace.
		// Pause briefly so we don't truncate its output, then bail out cleanly.
		struct timespec waitStep;
		waitStep.tv_sec = 2;
		waitStep.tv_nsec = 0;
		(void)nanosleep( &waitStep, NULL );
		Posix_WriteSignalText( "openQ4: double fault while handling " );
		Posix_WriteSignalText( Posix_SignalName( expectedFatal ) );
		Posix_WriteSignalText( "; second signal " );
		Posix_WriteSignalText( Posix_SignalName( signum ) );
		Posix_WriteSignalText( ", bailing out\n" );
		_exit( 128 + signum );
	}
	Posix_WriteSignalText( "openQ4: fatal signal " );
	Posix_WriteSignalText( Posix_SignalName( signum ) );
	Posix_WriteSignalText( " (" );
	Posix_WriteSignalNumber( signum );
	Posix_WriteSignalText( "), exiting without unsafe engine shutdown\n" );

	// idCommonLocal::FatalError parks its message here before it runs engine
	// teardown, and that teardown can fault long before Sys_Error gets to print
	// it -- a renderer that fails to bring up its device tears the session down
	// from a startup state the shutdown path never expected. Reporting the
	// parked message turns an unexplained signal death back into the actionable
	// cause (issue #96). Reading a static buffer stays async-signal-safe.
	if ( fatalError[0] != '\0' ) {
		Posix_WriteSignalText( "openQ4: fatal error being reported: " );
		Posix_WriteSignalText( fatalError );
		Posix_WriteSignalText( "\n" );
	}

	Posix_WriteSignalText( "openQ4: last renderer startup phase: " );
	Posix_WriteSignalText( Posix_RendererStartupPhaseName() );
	Posix_WriteSignalText( "\n" );
	Posix_WriteSignalText( "openQ4: last game module phase: " );
	Posix_WriteSignalText( Com_GameModuleLoadPhaseSignalName() );
	Posix_WriteSignalText( "\n" );

	// Mirror the stderr breadcrumb into the save-path fatal file so support
	// bundles capture signal deaths. Pure memory ops plus the raw
	// open/write/close appender keep this async-signal-safe.
	char breadcrumb[ 448 ];
	size_t breadcrumbLen = 0;
	breadcrumb[ 0 ] = '\0';
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, "fatal signal " );
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, Posix_SignalName( signum ) );
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, "; last renderer startup phase: " );
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, Posix_RendererStartupPhaseName() );
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, "; last game module phase: " );
	Posix_AppendBounded( breadcrumb, sizeof( breadcrumb ), breadcrumbLen, Com_GameModuleLoadPhaseSignalName() );
	Posix_AppendFatalBreadcrumbRaw( breadcrumb );

	// Its own line so the fatal message keeps a bounded stack buffer of its own;
	// every FatalError message in the engine is a single short line, and the
	// untruncated text has already gone to stderr above.
	if ( fatalError[0] != '\0' ) {
		char fatalBreadcrumb[ 512 ];
		size_t fatalBreadcrumbLen = 0;
		fatalBreadcrumb[ 0 ] = '\0';
		Posix_AppendBounded( fatalBreadcrumb, sizeof( fatalBreadcrumb ), fatalBreadcrumbLen, "fatal error being reported: " );
		Posix_AppendBounded( fatalBreadcrumb, sizeof( fatalBreadcrumb ), fatalBreadcrumbLen, fatalError );
		Posix_AppendFatalBreadcrumbRaw( fatalBreadcrumb );
	}

#if defined( OPENQ4_POSIX_SIGNAL_BACKTRACE )
	// The faulting stack, one frame per line (module + offset, and the symbol
	// where the image keeps one). The handler _exit()s, so the OS writes no crash
	// report of its own: without this a signal death left only its name.
	// backtrace_symbols_fd writes straight to the descriptor without allocating;
	// Posix_InitSigs primes backtrace() so its one-time loader work is done.
	{
		// Guard against dynamic-linker lock deadlock inside backtrace() if the
		// fatal signal fired mid-dlopen/symbol resolution.
		struct sigaction alrmAction;
		memset( &alrmAction, 0, sizeof( alrmAction ) );
		alrmAction.sa_handler = SIG_DFL;
		(void)sigaction( SIGALRM, &alrmAction, NULL );
		(void)alarm( 5 );

		void *frames[ 64 ];
		const int count = backtrace( frames, 64 );
		Posix_WriteSignalText( "openQ4: fatal signal backtrace:\n" );
		backtrace_symbols_fd( frames, count, STDERR_FILENO );
		(void)alarm( 0 );
	}
#endif

	_exit( 128 + signum );
}

/*
================
Posix_InitSigs
================
*/
void Posix_InitSigs( ) {
	struct sigaction action;
	struct sigaction ignoreAction;

	fatalError[0] = '\0';
	pendingQuitSignal.store( 0, std::memory_order_relaxed );
	activeFatalSignal.store( 0, std::memory_order_relaxed );

#if !defined( __ANDROID__ )
	// Give fatal signal handlers an alternate stack so stack-overflow SIGSEGV
	// can still write stderr diagnostics, the fatal breadcrumb, and backtrace.
	bool altStackReady = false;
	stack_t altStack;
	memset( &altStack, 0, sizeof( altStack ) );
	altStack.ss_sp = posix_altSignalStack;
	altStack.ss_size = sizeof( posix_altSignalStack );
	altStack.ss_flags = 0;
	if ( sigaltstack( &altStack, NULL ) == 0 ) {
		altStackReady = true;
	}
#endif

#if defined( OPENQ4_POSIX_SIGNAL_BACKTRACE )
	// The first backtrace() call may load the unwinder and allocate, which a
	// signal handler must not do; take that cost now.
	{
		void *primeFrames[ 1 ];
		backtrace( primeFrames, 1 );
	}
#endif
	
	/* Set up the structure */
	memset( &action, 0, sizeof( action ) );
	action.sa_sigaction = sig_handler;
	sigemptyset( &action.sa_mask );

	for ( int i = 0; signalRoutes[ i ].signum != -1; ++i ) {
#if defined( __ANDROID__ )
		// Android's runtime owns fatal signal handlers, including deliberate
		// faults used by ART. Install/reset only our graceful quit routes.
		if ( !signalRoutes[ i ].graceful ) {
			continue;
		}
		action.sa_flags = SA_SIGINFO;
#else
		action.sa_flags = SA_SIGINFO | ( ( !signalRoutes[ i ].graceful && altStackReady ) ? SA_ONSTACK : 0 );
#endif
		if ( sigaction( signalRoutes[ i ].signum, &action, NULL ) != 0 ) {
			Sys_Printf( "Failed to set %s handler: %s\n", signalRoutes[ i ].name, strerror( errno ) );
		}
	}

	memset( &ignoreAction, 0, sizeof( ignoreAction ) );
	ignoreAction.sa_handler = SIG_IGN;
	sigemptyset( &ignoreAction.sa_mask );
	if ( sigaction( SIGPIPE, &ignoreAction, NULL ) != 0 ) {
		Sys_Printf( "Failed to ignore SIGPIPE: %s\n", strerror( errno ) );
	}

	// if the process is backgrounded (running non interactively)
	// then SIGTTIN or SIGTOU could be emitted, if not caught, turns into a SIGSTP
	signal( SIGTTIN, SIG_IGN );
	signal( SIGTTOU, SIG_IGN );	
}

/*
========================
Posix_ConsumeQuitSignal
========================
*/
int Posix_ConsumeQuitSignal( ) {
	return pendingQuitSignal.exchange( 0, std::memory_order_acq_rel );
}

/*
==================
Sys_SetFatalError
==================
*/
void Sys_SetFatalError( const char *error ) {
	if ( error == NULL ) {
		fatalError[0] = '\0';
		Posix_ConsoleSetFatalError( NULL );
		return;
	}

	strncpy( fatalError, error, sizeof( fatalError ) - 1 );
	fatalError[sizeof( fatalError ) - 1] = '\0';
	Posix_ConsoleSetFatalError( fatalError );
}
