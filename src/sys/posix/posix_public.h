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

#ifndef __SYS_POSIX__
#define __SYS_POSIX__

#include <signal.h>

void		Posix_QueEvent( sysEventType_t type, int value, int value2, int ptrLength, void *ptr );
const char*	Posix_Cwd( void );

// called first thing. does InitSigs and various things
void		Posix_EarlyInit( );
// called after common has been initialized
void		Posix_LateInit( );

// true on the process main thread (or before Posix_EarlyInit records it);
// Cocoa/SDL3 window and event APIs must stay on the main thread on macOS
bool		Posix_IsMainThread( void );
// makes the calling thread the main thread for Posix_IsMainThread: the Apple
// mobile host moves the identity to its engine thread through
// Sys_AdoptEngineThread
void		Posix_AdoptMainThread( void );

// append fatal error text to the always-writable save-path breadcrumb file
// harvested by support tooling
void		Posix_AppendFatalBreadcrumb( const char *text );
// resolve and cache the breadcrumb path (called from Posix_LateInit)
void		Posix_InitFatalBreadcrumbPath( void );
// async-signal-safe append using the cached path only
void		Posix_AppendFatalBreadcrumbRaw( const char *text );

void		Posix_InitPThreads( );
void		Posix_InitSigs( );
void		Posix_ClearSigs( );
int			Posix_ConsumeQuitSignal( );
const char *Posix_SignalName( int signum );

void		Posix_Exit( int ret );
void		Posix_SetExit(int ret); // override the exit code
void		Posix_SetExitSpawn( const char *exeName ); // set the process to be spawned when we quit
void		Posix_RunExitSpawn( void );

void		Posix_StartAsyncThread( void );
extern xthreadInfo asyncThread;

bool		Posix_AddKeyboardPollEvent( int key, bool state );
bool		Posix_AddMousePollEvent( int action, int value );

void		Posix_PollInput( void );
void		Posix_InitConsoleInput( void );
void		Posix_ConsoleAppendText( const char *message );
void		Posix_ConsoleSetFatalError( const char *message );
void		Posix_ConsoleLateInit( void );
bool		Posix_ConsoleNeedsEventPump( void );
bool		Posix_ConsoleProcessEvent( const void *eventData );
void		Posix_ConsoleFrame( void );
void		Posix_ConsoleFatalErrorWait( void );
#if defined( __ANDROID__ )
// True once the fatal-error console owns the screen; the touch overlay uses
// this to fall back to its blank control set.
bool		Posix_ConsoleFatalErrorActive( void );
// Ends the fatal-error wait from the host input thread.
void		Posix_ConsoleRequestFatalDismiss( void );
#endif
void		Posix_ShutdownConsole( void );
void		Posix_Shutdown( void );

#if defined( __ANDROID__ )
// Console output goes to logcat under the tag "openQ4"; see
// sys/android/android_log.cpp for why it does not go through stdout. The
// values match <android/log.h>'s android_LogPriority, which android_log.cpp
// static-asserts, so callers here need not include that header.
enum {
	SYS_ANDROID_LOG_DEBUG	= 3,
	SYS_ANDROID_LOG_INFO	= 4,
	SYS_ANDROID_LOG_WARN	= 5,
	SYS_ANDROID_LOG_ERROR	= 6
};
// buffers until a newline, so one engine line becomes one logcat record
void		Sys_AndroidLogPrint( int priority, const char *text );
// emits a line the engine left unterminated
void		Sys_AndroidLogFlush( void );
#endif

void		Sys_FPE_handler( int signum, siginfo_t *info, void *context );
void		Sys_DoStartProcess( const char *exeName, bool dofork = true ); // if not forking, current process gets replaced

void		Sys_AsyncThread( void );

#endif

