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




#include "NativeInputDispatch.h"
#include "Session_local.h"
#include "NativeInputPublications.h"
#include "ArenaCampaign.h"
#include "async/RetailNetDemo.h"
#include "BuildVersion.h"
#include "SaveGameReleases.h"
#include "VRSystemLocal.h"
#include "SessionVR.h"
#include "../sys/NetworkEndpoint.h"
#if defined( __has_include )
#if __has_include( "openq4_savegame_compat_generated.h" )
#include "openq4_savegame_compat_generated.h"
#endif
#endif
#ifndef OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH
#define OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH ""
#endif
#ifndef OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT
#define OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT -1
#endif
#define private public
#define protected public
#include "Game_local.h"
#undef protected
#undef private
#include "../imagetools/ImageTools.h"
#include "../ui/RetainedUI.h"
#include "../ui/SettingsService.h"
#include "../ui/UserInterfaceManaged.h"
#include "../ui/UserInterfaceRetained.h"
#include "../sound/SoundCapture.h"
#include <functional>
#include <memory>
#include <chrono>
#include "DurableFile.h"
#include "LoadingPresentation.h"
#include "SaveGameTransaction.h"
#include "VideoCapture.h"
#include "UserStorage.h"
#include <filesystem>
#if defined( USE_SDL3 )
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_error.h>
#endif
#include "ParallelJobSystem.h"
#if defined( __APPLE__ )
#include <TargetConditionals.h>
#endif

#if defined( __APPLE__ ) && TARGET_OS_IPHONE
// Optional shell callback (mobile/apple/shell/openq4_apple_touch.m), called on
// the engine thread once a map has loaded.
extern "C" __attribute__((weak)) void OpenQ4_Apple_OnMapLoaded( void );
#endif

struct sessionSaveStorageJob_t;
struct sessionSavePreviewJob_t;
struct sessionSaveCommitJob_t;
static std::function<bool()> sessionPendingCheckpoint;
static std::shared_ptr<sessionSaveStorageJob_t> sessionPendingCheckpointStorage;
static std::shared_ptr<sessionSavePreviewJob_t> sessionPendingCheckpointPreviewStorage;
static std::shared_ptr<sessionSaveCommitJob_t> sessionPendingCheckpointCommit;
static bool sessionFinishingPendingSave = false;
static idStr sessionPendingCheckpointPreview;
static int sessionPendingCheckpointSince = 0;
static bool sessionPendingCheckpointPreviewReady = false;

idCVar	idSessionLocal::com_showAngles( "com_showAngles", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_minTics( "com_minTics", "1", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_showTics( "com_showTics", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_fixedTic( "com_fixedTic", "0", CVAR_SYSTEM | CVAR_INTEGER, "", 0, 10 );
idCVar	idSessionLocal::com_showDemo( "com_showDemo", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_skipGameDraw( "com_skipGameDraw", "0", CVAR_SYSTEM | CVAR_BOOL, "" );
idCVar	idSessionLocal::com_aviDemoSamples( "com_aviDemoSamples", "16", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_aviDemoWidth( "com_aviDemoWidth", "256", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_aviDemoHeight( "com_aviDemoHeight", "256", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_aviDemoTics( "com_aviDemoTics", "2", CVAR_SYSTEM | CVAR_INTEGER, "", 1, 60 );
idCVar	idSessionLocal::com_wipeSeconds( "com_wipeSeconds", "1", CVAR_SYSTEM, "" );
idCVar	idSessionLocal::com_guid( "com_guid", "", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_ROM, "" );
idCVar	idSessionLocal::com_lastQuicksave( "com_lastQuicksave", "Quicksave0", CVAR_SYSTEM | CVAR_ARCHIVE, "last quicksave slot" );
idCVar	com_loadingContinueAutoAdvance( "com_loadingContinueAutoAdvance", "0", CVAR_SYSTEM | CVAR_INTEGER, "auto-accept the single-player loading-screen continue gate after N msec (testing), 0 = off", 0, 60000, idCmdSystem::ArgCompletion_Integer<0,60000> );
idCVar	com_skipLoadingContinue( "com_skipLoadingContinue", "0", CVAR_SYSTEM | CVAR_BOOL, "skip the single-player loading-screen continue gate (testing)" );
static idCVar com_captureLoadingScreen( "com_captureLoadingScreen", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT, "diagnostic: capture each map's finished loading screen with the engine screenshot command, as screenshots/loading_<n>.tga" );
static idCVar ui_testGuiInGame( "ui_testGuiInGame", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_CHEAT, "draw the loaded game behind testGUI for transparent overlay validation" );
idCVar	com_minLoadingGuiMsec( "com_minLoadingGuiMsec", "250", CVAR_SYSTEM | CVAR_INTEGER, "minimum time to show the loading GUI before blocking map work starts", 0, 2000, idCmdSystem::ArgCompletion_Integer<0,2000> );
idCVar	com_showLevelLoadTimes( "com_showLevelLoadTimes", "1", CVAR_SYSTEM | CVAR_BOOL, "print detailed phase timings for level loads" );
static idCVar com_saveGameProfile( "com_saveGameProfile", "0", CVAR_SYSTEM | CVAR_INTEGER, "save profiling: 0 off, 1 phase timings, 2 per-class detail, 3 dictionary and commit detail", 0, 3 );
static idCVar com_saveGameCommitOnWorker( "com_saveGameCommitOnWorker", "0", CVAR_SYSTEM | CVAR_BOOL, "experimental checkpoint file transaction on a worker; frame-time qualification pending" );
static idCVar com_saveGameCopyOnWorker( "com_saveGameCopyOnWorker", "0", CVAR_SYSTEM | CVAR_BOOL, "experimental checkpoint copy on storage worker; overall frame-time qualification pending" );
static idCVar com_loadingWarmFirstFrame( "com_loadingWarmFirstFrame", "1", CVAR_SYSTEM | CVAR_BOOL,
	"single player: draw a level's first view once, unseen, before the loading screen hands over, so the first frame of play does no one-time work" );
static idCVar com_saveGameAutosaveOnWorker( "com_saveGameAutosaveOnWorker", "1", CVAR_SYSTEM | CVAR_BOOL,
	"write a level's start autosave on the checkpoint storage worker and finish it on a later frame, so the hand-off from the loading screen does not wait for the disk" );
idCVar	com_skipLogoVideos( "com_skipLogoVideos", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "skip startup logo videos and go straight to the main menu" );
idCVar	com_showLevelshotBounds( "com_showLevelshotBounds", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "draw a centered 4:3 frame guide for levelshot composition" );
idCVar	s_muteUnfocused( "s_muteUnfocused", "1", CVAR_ARCHIVE | CVAR_BOOL, "mute all audio when the application is out of focus" );

#if defined( USE_SDL3 )
bool Sys_SDL_IsGameWindowFocused( void );
float Sys_SDL_GetWindowRefreshHz( void );
#if defined( __ANDROID__ )
#include "../sys/android/android_public.h"
bool Sys_SDL_ConsumeAppSuspension( void );
void S_SetDevicePaused( bool paused );
#endif
#elif defined( _WIN32 )
bool Sys_IsGameWindowFocused( void );
#endif

idSessionLocal		sessLocal;
idSession			*session = &sessLocal;

// Implemented by FileSystem.cpp as an engine-only coordinator hook; this is
// intentionally not part of the public module-facing idFileSystem ABI.
void FS_ReleaseLevelLoadCache( void );

static float Session_UpdateMetricAverage( float currentAverage, float sample, int sampleCount ) {
	const int averagingWindow = idMath::ClampInt( 1, 120, sampleCount );
	if ( averagingWindow <= 1 ) {
		return sample;
	}
	return currentAverage + ( sample - currentAverage ) / static_cast<float>( averagingWindow );
}

static int Session_FindPresentationCap( void ) {
	if ( cvarSystem == NULL ) {
		return 0;
	}

	// Must match the cap Common_ThrottlePresentationFrame actually paces to, not raw
	// com_maxfps: when the two disagree the pacifier admits frames faster than the
	// throttle will release them and each one sleeps away the difference.
	return openQ4_GetRequestedPresentationCap();
}

#ifdef ID_DEDICATED
// A dedicated map load presents nothing; its pacifier only keeps connected
// clients alive, and gains nothing from running faster than this, however high
// com_maxfps goes. (Client loading screens are paced by LoadingFramePacer.)
static const float SESSION_MAX_BLOCKING_LOAD_REDRAW_HZ = 60.0f;

static float Session_GetBlockingLoadFrameIntervalMsec( void ) {
	// Honour a *lower* cap, but never let a high cap drive the pacifier faster
	// than the ceiling above: tying it directly to com_maxfps made load wall
	// clock scale as W / (1 - R/P).
	const float ceilingMsec = 1000.0f / SESSION_MAX_BLOCKING_LOAD_REDRAW_HZ;
	const int presentationCap = Session_FindPresentationCap();
	if ( presentationCap > 0 ) {
		return Max( ceilingMsec, 1000.0f / static_cast<float>( presentationCap ) );
	}

	// Uncapped blocking load hooks can fire extremely often during asset I/O.
	// Keep the legacy one-tic pacing as the conservative fallback in that mode.
	return Max( ceilingMsec, common->GetUserCmdMsecFloat() );
}
#endif

static void Session_BeginBlockingLoadPresentationFrame( void ) {
	if ( Session_FindPresentationCap() > 0 ) {
		openQ4_BeginPresentationFrame();
	} else {
		com_frameRealTime = Sys_Milliseconds();
	}
}

static const char *Session_GetFramePacingBoundName( openq4FramePacingBound_t boundMode ) {
	switch ( boundMode ) {
		case OPENQ4_FRAME_BOUND_SIMULATION:
			return "simulation";
		case OPENQ4_FRAME_BOUND_VSYNC:
			return "vsync";
		case OPENQ4_FRAME_BOUND_PRESENTATION_CAP:
			return "presentation-cap";
		case OPENQ4_FRAME_BOUND_UNCAPPED:
			return "frame-work";
		default:
			return "collecting";
	}
}

// Sub-millisecond: the 240 Hz budget (p95 4.6 ms, p99 6.3 ms) cannot be
// judged from whole-millisecond bins (PresentationPacing.h).
float Session_GetFramePacingPercentileMsec( const openq4FramePacingStats_t &stats, int percentile ) {
	return openq4::FramePacingPercentileMsec( stats.frameIntervalBins, stats.frameSampleCount, percentile, stats.maxFrameMsec );
}

static void Session_PrintFramePacingSummary( const openq4FramePacingStats_t &stats, const char *reason ) {
	common->Printf(
		"Frame pacing%s (%s): bound=%s, samples=%d, present=%.2f ms (%.1f Hz), p50=%.2f ms, p95=%.2f ms, p99=%.2f ms, max=%.2f ms, async=%.2f ms (%.1f Hz), ticDelta/frame=%.2f, gameTics/frame=%.2f, wait overshoot=%.2f ms, wake jitter=%.2f ms, swapInterval=%d, cap=%d, refresh=%.1f Hz\n",
		reason != NULL ? reason : "",
		stats.multiplayer ? "MP" : "SP",
		Session_GetFramePacingBoundName( stats.boundMode ),
		stats.frameSampleCount,
		stats.avgFrameMsec,
		stats.avgFrameHz,
		Session_GetFramePacingPercentileMsec( stats, 50 ),
		Session_GetFramePacingPercentileMsec( stats, 95 ),
		Session_GetFramePacingPercentileMsec( stats, 99 ),
		stats.maxFrameMsec,
		stats.asyncStats.avgDeltaMsec,
		stats.asyncStats.avgHz,
		stats.avgTicsPerFrame,
		stats.avgGameTicsPerFrame,
		stats.avgWaitOvershootMsec,
		stats.avgWakeJitterMsec,
		stats.swapInterval,
		stats.presentationCap,
		stats.refreshHz );
}

#ifndef ID_DEDICATED
void openQ4_PrintPresentationThrottleStats( const char *reason );
void openQ4_ResetPresentationThrottleStats( void );
void openQ4_PrintPresentationLatencyStats( const char *reason );
void openQ4_ResetPresentationLatencyStats( void );

static void Session_FramePacingSnapshot_f( const idCmdArgs &args ) {
	const char *reason = NULL;
	idStr reasonText;
	if ( args.Argc() > 1 ) {
		reasonText = args.Args( 1, -1 );
		reason = reasonText.c_str();
	}

	sessLocal.PrintFramePacingSnapshot( reason );
	openQ4_PrintPresentationThrottleStats( reasonText.Length() ? va( " snapshot %s", reasonText.c_str() ) : " snapshot" );
	openQ4_PrintPresentationLatencyStats( reasonText.Length() ? va( " snapshot %s", reasonText.c_str() ) : " snapshot" );
}

static void Session_FramePacingReset_f( const idCmdArgs &args ) {
	sessLocal.ResetFramePacingStats();
	openQ4_ResetPresentationThrottleStats();
	openQ4_ResetPresentationLatencyStats();
	common->Printf( "Frame pacing stats reset\n" );
}

/*
================
Session_TestControllerLoss_f

openQ4: testControllerLoss 1|0 stands in for a controller's loss or return
for the menus' notices (section 13.7), touching no device.
================
*/
static void Session_TestControllerLoss_f( const idCmdArgs &args ) {
	if ( args.Argc() > 1 && atoi( args.Argv( 1 ) ) == 0 ) {
		sessLocal.ResolveRetainedNotices( RETAINED_NOTICE_CONTROLLER );
	} else {
		sessLocal.PushRetainedNotice( "#str_231541", RETAINED_NOTICE_CONTROLLER, "", "", RETAINED_NOTICE_UNDO_NONE, true );
	}
}

/*
================
Session_TestControlsKey_f

openQ4: testControlsKey <key> stands in for a key pressed and released on
the retained CONTROLS page (a wait for a key, or Delete on a row), touching
no device.
================
*/
static void Session_TestControlsKey_f( const idCmdArgs &args ) {
	const int key = args.Argc() == 2 ? idKeyInput::StringToKeyNum( args.Argv( 1 ) ) : -1;
	if ( key < 0 ) {
		common->Printf( "usage: testControlsKey <key>\n" );
		return;
	}
	sysEvent_t event;
	memset( &event, 0, sizeof( event ) );
	event.evType = SE_KEY;
	event.evValue = key;
	event.evValue2 = 1;
	const bool taken = sessLocal.RetainedControlsKey( &event );
	event.evValue2 = 0;
	sessLocal.RetainedControlsKey( &event );
	common->Printf( "testControlsKey %s taken=%d\n", args.Argv( 1 ), taken ? 1 : 0 );
}

static void Session_TestWaitBox_f( const idCmdArgs &args ) {
	int durationMsec = 2000;
	bool network = false;
	const char *reason = NULL;
	idStr reasonText;

	if ( args.Argc() > 1 ) {
		durationMsec = atoi( args.Argv( 1 ) );
	}
	if ( args.Argc() > 2 ) {
		network = ( atoi( args.Argv( 2 ) ) != 0 );
	}
	if ( args.Argc() > 3 ) {
		reasonText = args.Args( 3, -1 );
		reason = reasonText.c_str();
	}

	sessLocal.RunTimedWaitBoxPacingTest( durationMsec, network, reason );
}

static void Session_TestMessageBox_f( const idCmdArgs &args ) {
	int durationMsec = 2000;
	bool network = false;
	const char *reason = NULL;
	idStr reasonText;

	if ( args.Argc() > 1 ) {
		durationMsec = atoi( args.Argv( 1 ) );
	}
	if ( args.Argc() > 2 ) {
		network = ( atoi( args.Argv( 2 ) ) != 0 );
	}
	if ( args.Argc() > 3 ) {
		reasonText = args.Args( 3, -1 );
		reason = reasonText.c_str();
	}

	sessLocal.RunTimedMessageBoxPacingTest( durationMsec, network, reason );
}
#endif

// What holds the frame rate (PresentationPacing.h): a cap that is met at any
// rate, the display's refresh under vsync, game tics, or the frame's own work.
static openq4FramePacingBound_t Session_ClassifyFramePacing( const openq4FramePacingStats_t &stats ) {
	if ( !stats.valid ) {
		return OPENQ4_FRAME_BOUND_UNKNOWN;
	}

	openq4::FramePacingBoundInput input;
	input.avgFrameMsec = stats.avgFrameMsec;
	input.presentationCap = stats.presentationCap;
	input.swapInterval = stats.swapInterval;
	input.refreshHz = stats.refreshHz;
	input.ticMsec = 1000.0f / static_cast<float>( USERCMD_HZ );
	input.avgTicsPerFrame = stats.avgTicsPerFrame;
	input.avgGameTicsPerFrame = stats.avgGameTicsPerFrame;
	input.waitedForTic = stats.lastRequestedWaitMsec > 0;
	switch ( openq4::ClassifyFramePacing( input ) ) {
		case openq4::FramePacingBound::Simulation:
			return OPENQ4_FRAME_BOUND_SIMULATION;
		case openq4::FramePacingBound::Vsync:
			return OPENQ4_FRAME_BOUND_VSYNC;
		case openq4::FramePacingBound::PresentationCap:
			return OPENQ4_FRAME_BOUND_PRESENTATION_CAP;
		case openq4::FramePacingBound::FrameWork:
			return OPENQ4_FRAME_BOUND_UNCAPPED;
		default:
			return OPENQ4_FRAME_BOUND_UNKNOWN;
	}
}

// these must be kept up to date with window Levelshot in guis/mainmenu.gui
const int PREVIEW_X = 211;
const int PREVIEW_Y = 31;
const int PREVIEW_WIDTH = 398;
const int PREVIEW_HEIGHT = 298;

#ifndef ID_DEDICATED
static bool Session_IsRetailSaveGameName( const idStr &gameName ) {
	return gameName.Icmp( SAVEGAME_GAME_NAME_RETAIL ) == 0;
}

static bool Session_IsLegacyopenQ4SaveGameName( const idStr &gameName ) {
	return gameName.Icmp( SAVEGAME_GAME_NAME_LEGACY_OPENQ4 ) == 0;
}

static bool Session_IsSupportedSaveGameName( const idStr &gameName ) {
	return Session_IsRetailSaveGameName( gameName ) || Session_IsLegacyopenQ4SaveGameName( gameName );
}

static bool Session_SaveGameHeaderUsesEntityFilter( const idStr &gameName ) {
	return Session_IsRetailSaveGameName( gameName );
}

static bool Session_IsCompatibleSaveGameVersion( const int version );
#endif
static const int SESSION_MAX_SAVEGAME_DICT_KV = 16384;
static const int SESSION_MAX_CMD_DEMO_DICT_KV = 16384;
static const int SESSION_MAX_CMD_DEMO_TOTAL_KV = 65536;
static const int SESSION_MAX_CMD_DEMO_HEADER_BYTES = 16 * 1024 * 1024;
static const int SESSION_MAX_SAVEGAME_BYTES = 512 * 1024 * 1024;
static const int SESSION_MAX_SAVE_DESCRIPTION_BYTES = 8192;
static const int SESSION_MAX_SAVE_PREVIEW_BYTES = 64 * 1024 * 1024;
static const int SESSION_SAVE_PREVIEW_DELETE_MAGIC = 'O' | ( 'Q' << 8 ) | ( '4' << 16 ) | ( 'D' << 24 );
static const int SESSION_SAVE_PREVIEW_DELETE_VERSION = 1;
static const char *SESSION_SAVEGAME_NO_OVERWRITE_TOKEN = "nooverwrite";
static const int SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_MAGIC = 'O' | ( 'Q' << 8 ) | ( '4' << 16 ) | ( 'S' << 24 );
static const int SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_VERSION = 5;
// Wire-ABI stamps and integrity trailers were introduced in v3.
static const int SESSION_OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION = 3;
static_assert( SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_VERSION == OPENQ4_SAVEGAME_PORTABLE_VERSION,
	"the current payload is the portable one" );
// Oldest v3 layout this build has a verified decoder for: the build that
// introduced v3. A payload's layout build is the build it carries, or for a
// release that stamped build 1, its release's build (SaveGameReleases.h); the
// fields added within v3 are then read by the build that added each. Refuse
// anything below the floor during preflight, while the session is intact.
static const int SESSION_OPENQ4_SAVEGAME_MINIMUM_SUPPORTED_BUILD = 640;
static const int SESSION_OPENQ4_SAVEGAME_FOOTER_MAGIC = 'O' | ( 'Q' << 8 ) | ( '4' << 16 ) | ( 'F' << 24 );
static const int SESSION_OPENQ4_SAVEGAME_FOOTER_VERSION = 1;
static const int SESSION_OPENQ4_SAVEGAME_FOOTER_BYTES = 5 * static_cast<int>( sizeof( int ) );
static const int SESSION_OPENQ4_SAVEGAME_INTEGRITY_MAGIC = 'O' | ( 'Q' << 8 ) | ( '4' << 16 ) | ( 'I' << 24 );
static const int SESSION_OPENQ4_SAVEGAME_INTEGRITY_VERSION = 1;
static const int SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES = 4 * static_cast<int>( sizeof( int ) );
static const int SESSION_OPENQ4_SAVEGAME_SOURCE_STAMP_MAX_BYTES = 128;
static const int SESSION_OPENQ4_SAVEGAME_ABI_STAMP_MAX_BYTES = 96;
static const char *SESSION_LEGACY_SAVEGAME_WIRE_ABI = "windows-msvcabi-x64-le-raw1";

#ifndef ID_DEDICATED
static const char *Session_GetSaveGameWireABI( void );

static const char *Session_GetSaveGameWireABI( void ) {
#if defined( _WIN32 )
	#define SESSION_SAVEGAME_ABI_OS "windows"
	#define SESSION_SAVEGAME_ABI_COMPILER "msvcabi"
#elif defined( __APPLE__ )
	#define SESSION_SAVEGAME_ABI_OS "macos"
	#define SESSION_SAVEGAME_ABI_COMPILER "itaniumabi"
#elif defined( __linux__ )
	#define SESSION_SAVEGAME_ABI_OS "linux"
	#define SESSION_SAVEGAME_ABI_COMPILER "itaniumabi"
#else
	#define SESSION_SAVEGAME_ABI_OS "unknownos"
	#define SESSION_SAVEGAME_ABI_COMPILER "unknownabi"
#endif

#if defined( _M_X64 ) || defined( __x86_64__ )
	#define SESSION_SAVEGAME_ABI_ARCH "x64"
#elif defined( _M_ARM64 ) || defined( __aarch64__ )
	#define SESSION_SAVEGAME_ABI_ARCH "arm64"
#elif defined( _M_IX86 ) || defined( __i386__ )
	#define SESSION_SAVEGAME_ABI_ARCH "x86"
#elif defined( _M_ARM ) || defined( __arm__ )
	#define SESSION_SAVEGAME_ABI_ARCH "arm32"
#else
	#define SESSION_SAVEGAME_ABI_ARCH "unknownarch"
#endif

#if defined( __BYTE_ORDER__ ) && defined( __ORDER_BIG_ENDIAN__ ) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	#define SESSION_SAVEGAME_ABI_ENDIAN "be"
#else
	#define SESSION_SAVEGAME_ABI_ENDIAN "le"
#endif

	return SESSION_SAVEGAME_ABI_OS "-" SESSION_SAVEGAME_ABI_COMPILER "-" SESSION_SAVEGAME_ABI_ARCH "-" SESSION_SAVEGAME_ABI_ENDIAN "-raw1";

#undef SESSION_SAVEGAME_ABI_ENDIAN
#undef SESSION_SAVEGAME_ABI_ARCH
#undef SESSION_SAVEGAME_ABI_COMPILER
#undef SESSION_SAVEGAME_ABI_OS
}
#endif

// Every slot rename is a write-through/directory-synced step, so the commit
// order survives a power loss: backups before publication, payload last. A
// filesystem that cannot confirm the barrier still gets the rename; the caller
// is told the weaker guarantee instead of rolling back a completed move. Runs
// on the checkpoint worker too: no console, VFS, game or CVar access. Inline:
// dedicated builds compile the commit operations but never call them.
static inline bool Session_MoveSaveFileDurably( const std::string &from, const std::string &to,
	std::string &durabilityUnconfirmed, std::string &error ) {
	// fs_savepath may be relative to the working directory. OS paths are narrow
	// native text (the ANSI code page on Windows), as the narrow path
	// constructor and string() read and write them; a path they cannot convert
	// goes through unchanged and the durable move rejects it.
	const auto native = []( const std::string &path ) {
		try {
			std::error_code code;
			const auto absolute = std::filesystem::absolute( std::filesystem::path( path ), code );
			if ( code ) return path;
			return absolute.lexically_normal().string();
		} catch ( const std::exception & ) {
			return path;
		}
	};
	bool moved = false;
	if ( openq4::DurableMoveExact( native( from ), native( to ), moved, error ) ) return true;
	if ( !moved ) return false;
	durabilityUnconfirmed = error;
	error.clear();
	return true;
}

#ifndef ID_DEDICATED
static bool Session_IsSafeSaveMaterialPath( const idStr &path ) {
	if ( path.IsEmpty() ) {
		return true;
	}
	if ( path.Length() >= MAX_STRING_CHARS || path[0] == '/' || path[0] == '\\' ) {
		return false;
	}
	if ( idStr::FindText( path.c_str(), ".." ) >= 0 ) {
		return false;
	}

	for ( int i = 0; i < path.Length(); i++ ) {
		const unsigned char ch = static_cast<unsigned char>( path[i] );
		if ( ch <= ' ' || ch >= 128 || ch == '\\' || ch == ':' || ch == '"' || ch == '<' || ch == '>' || ch == '|' ) {
			return false;
		}
	}

	return true;
}

static bool Session_SaveDescriptionMatchesSlot( const idStr &expectedSlotName, const idStr &descriptionSaveName ) {
	if ( expectedSlotName.IsEmpty() || descriptionSaveName.IsEmpty() ) {
		return false;
	}

	idStr scrubbedName = descriptionSaveName;
	sessLocal.ScrubSaveGameFileName( scrubbedName );
	return scrubbedName.Icmp( expectedSlotName ) == 0;
}

static bool Session_WriteSaveGameBytes( idFile *file, const void *buffer, int len, const char *fieldName, const char *savePath ) {
	if ( len < 0 ) {
		common->Warning( "Savegame '%s' has invalid negative %s write length %d",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "data", len );
		return false;
	}
	if ( len == 0 ) {
		return true;
	}
	if ( buffer == NULL ) {
		common->Warning( "Savegame '%s' has null source while writing %s",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "data" );
		return false;
	}

	const int offset = file->Tell();
	const int bytesWritten = file->Write( buffer, len );
	if ( bytesWritten != len ) {
		common->Warning( "Savegame '%s' failed while writing %s at offset %d (wrote %d of %d)",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "data", offset, bytesWritten, len );
		return false;
	}

	return true;
}

static bool Session_WriteSaveGameInt( idFile *file, int value, const char *fieldName, const char *savePath ) {
	const int offset = file->Tell();
	const int bytesWritten = file->WriteInt( value );
	if ( bytesWritten != sizeof( value ) ) {
		common->Warning( "Savegame '%s' failed while writing %s at offset %d (wrote %d of %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "integer",
			offset,
			bytesWritten,
			static_cast<int>( sizeof( value ) ) );
		return false;
	}
	return true;
}

static bool Session_WriteSaveGameUnsignedInt( idFile *file, unsigned int value, const char *fieldName, const char *savePath ) {
	const int offset = file->Tell();
	const int bytesWritten = file->WriteUnsignedInt( value );
	if ( bytesWritten != sizeof( value ) ) {
		common->Warning( "Savegame '%s' failed while writing %s at offset %d (wrote %d of %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "unsigned integer",
			offset,
			bytesWritten,
			static_cast<int>( sizeof( value ) ) );
		return false;
	}
	return true;
}

static bool Session_WriteSaveGameString( idFile *file, const char *string, int maxLength, const char *fieldName, const char *savePath ) {
	if ( string == NULL ) {
		string = "";
	}

	const int len = idStr::Length( string );
	if ( len < 0 || len > maxLength ) {
		common->Warning( "Savegame '%s' has invalid %s length %d (max %d)",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "string", len, maxLength );
		return false;
	}

	return Session_WriteSaveGameInt( file, len, fieldName, savePath ) &&
		Session_WriteSaveGameBytes( file, string, len, fieldName, savePath );
}

static bool Session_WriteSaveGameCString( idFile *file, const char *string, int maxLength, const char *fieldName, const char *savePath ) {
	if ( string == NULL ) {
		string = "";
	}

	const int len = idStr::Length( string );
	if ( len < 0 || len >= maxLength ) {
		common->Warning( "Savegame '%s' has invalid %s length %d (max %d)",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "string", len, maxLength - 1 );
		return false;
	}

	return Session_WriteSaveGameBytes( file, string, len + 1, fieldName, savePath );
}

static bool Session_WriteSaveGameDict( idFile *file, const idDict &dict, const char *fieldName, const char *savePath ) {
	const int count = dict.GetNumKeyVals();
	if ( count < 0 || count > SESSION_MAX_SAVEGAME_DICT_KV ) {
		common->Warning( "Savegame '%s' has invalid %s key/value count %d (max %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "dictionary",
			count,
			SESSION_MAX_SAVEGAME_DICT_KV );
		return false;
	}

	if ( !Session_WriteSaveGameInt( file, count, fieldName, savePath ) ) {
		return false;
	}

	for ( int i = 0; i < count; i++ ) {
		const idKeyValue *kv = dict.GetKeyVal( i );
		if ( kv == NULL ) {
			common->Warning( "Savegame '%s' has NULL %s key/value pair %d",
				savePath ? savePath : "<unknown>", fieldName ? fieldName : "dictionary", i );
			return false;
		}
		if ( !Session_WriteSaveGameCString( file, kv->GetKey(), MAX_STRING_CHARS, va( "%s key %d", fieldName ? fieldName : "dictionary", i ), savePath ) ||
			 !Session_WriteSaveGameCString( file, kv->GetValue(), MAX_STRING_CHARS, va( "%s value %d", fieldName ? fieldName : "dictionary", i ), savePath ) ) {
			return false;
		}
	}

	return true;
}

static bool Session_WriteSaveTextLine( idFile *file, const char *line, bool quoted, const char *fieldName, const char *savePath ) {
	idStr output;
	if ( quoted ) {
		output = "\"";
		output += line ? line : "";
		output += "\"\n";
	} else {
		output = line ? line : "";
		output += "\n";
	}

	return Session_WriteSaveGameBytes( file, output.c_str(), output.Length(), fieldName, savePath );
}

static bool Session_ValidateStagedSaveDescription( const idStr &descriptionPath, const idStr &expectedSlotName, saveType_t saveType ) {
	idStr gameDir = cvarSystem->GetCVarString( "fs_game" );
	idFile *file = fileSystem->OpenFileRead( descriptionPath.c_str(), true, gameDir.Length() ? gameDir.c_str() : NULL );
	if ( file == NULL ) {
		common->Warning( "Failed to reopen staged save description '%s' for validation", descriptionPath.c_str() );
		return false;
	}

	const int len = file->Length();
	if ( len <= 0 || len > SESSION_MAX_SAVE_DESCRIPTION_BYTES ) {
		common->Warning( "Staged save description '%s' has invalid size %d (max %d)",
			descriptionPath.c_str(), len, SESSION_MAX_SAVE_DESCRIPTION_BYTES );
		fileSystem->CloseFile( file );
		return false;
	}

	char *buffer = new char[ len + 1 ];
	const int bytesRead = file->Read( buffer, len );
	fileSystem->CloseFile( file );
	if ( bytesRead != len ) {
		common->Warning( "Staged save description '%s' is truncated (read %d of %d)",
			descriptionPath.c_str(), bytesRead, len );
		delete[] buffer;
		return false;
	}
	buffer[ len ] = '\0';

	idStr sidecarSaveName;
	idStr sidecarDescription;
	idStr sidecarScreenshot;
	bool sidecarNoOverwrite = false;
	bool valid = true;
	{
		idLexer src( buffer, len, descriptionPath.c_str(), LEXFL_NOERRORS | LEXFL_NOSTRINGCONCAT );
		idToken tok;
		if ( src.ReadToken( &tok ) ) {
			sidecarSaveName = tok;
		} else {
			valid = false;
		}
		if ( valid && src.ReadToken( &tok ) ) {
			sidecarDescription = tok;
		} else {
			valid = false;
		}
		if ( valid && src.ReadToken( &tok ) ) {
			sidecarScreenshot = tok;
		}
		if ( valid && src.ReadToken( &tok ) ) {
			if ( !idStr::Icmp( tok.c_str(), SESSION_SAVEGAME_NO_OVERWRITE_TOKEN ) ) {
				sidecarNoOverwrite = true;
			} else {
				common->Warning( "Staged save description '%s' has unexpected token '%s'",
					descriptionPath.c_str(), tok.c_str() );
				valid = false;
			}
		}
		if ( valid && src.ReadToken( &tok ) ) {
			common->Warning( "Staged save description '%s' has trailing token '%s'",
				descriptionPath.c_str(), tok.c_str() );
			valid = false;
		}
	}

	delete[] buffer;

	if ( valid && !Session_SaveDescriptionMatchesSlot( expectedSlotName, sidecarSaveName ) ) {
		common->Warning( "Staged save description '%s' names slot '%s', expected '%s'",
			descriptionPath.c_str(), sidecarSaveName.c_str(), expectedSlotName.c_str() );
		valid = false;
	}
	if ( valid && ( sidecarSaveName.Length() >= MAX_STRING_CHARS || sidecarDescription.Length() >= MAX_STRING_CHARS ) ) {
		common->Warning( "Staged save description '%s' has an oversized display token", descriptionPath.c_str() );
		valid = false;
	}
	if ( valid && !Session_IsSafeSaveMaterialPath( sidecarScreenshot ) ) {
		common->Warning( "Staged save description '%s' has unsafe screenshot material '%s'",
			descriptionPath.c_str(), sidecarScreenshot.c_str() );
		valid = false;
	}

	const bool expectNoOverwrite = ( saveType == ST_AUTO || saveType == ST_CHECKPOINT );
	if ( valid && sidecarNoOverwrite != expectNoOverwrite ) {
		common->Warning( "Staged save description '%s' no-overwrite marker is %s but expected %s",
			descriptionPath.c_str(), sidecarNoOverwrite ? "present" : "absent", expectNoOverwrite ? "present" : "absent" );
		valid = false;
	}
	if ( valid && saveType == ST_AUTO && sidecarScreenshot.IsEmpty() ) {
		common->Warning( "Staged autosave description '%s' is missing its loadscreen material", descriptionPath.c_str() );
		valid = false;
	}
	if ( valid && saveType != ST_AUTO && !sidecarScreenshot.IsEmpty() ) {
		common->Warning( "Staged save description '%s' unexpectedly names screenshot material '%s'",
			descriptionPath.c_str(), sidecarScreenshot.c_str() );
		valid = false;
	}

	return valid;
}

static bool Session_ReadSaveGameInt( idFile *file, int &value, const char *fieldName, const char *savePath ) {
	const int offset = file->Tell();
	const int bytesRead = file->ReadInt( value );
	if ( bytesRead != sizeof( value ) ) {
		common->Warning( "Savegame '%s' is truncated while reading %s at offset %d (read %d of %d)",
			savePath ? savePath : "<unknown>", fieldName ? fieldName : "integer", offset, bytesRead, static_cast<int>( sizeof( value ) ) );
		return false;
	}
	return true;
}

static bool Session_ReadSaveGameUnsignedInt( idFile *file, unsigned int &value, const char *fieldName, const char *savePath ) {
	const int offset = file->Tell();
	const int bytesRead = file->ReadUnsignedInt( value );
	if ( bytesRead != sizeof( value ) ) {
		common->Warning( "Savegame '%s' is truncated while reading %s at offset %d (read %d of %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "unsigned integer",
			offset,
			bytesRead,
			static_cast<int>( sizeof( value ) ) );
		return false;
	}
	return true;
}

static bool Session_ReadSaveGameString( idFile *file, idStr &string, int maxLength, const char *fieldName, const char *savePath ) {
	int len = 0;
	const int lengthOffset = file->Tell();
	if ( !Session_ReadSaveGameInt( file, len, fieldName, savePath ) ) {
		string.Clear();
		return false;
	}

	const int remainingBytes = Max( 0, file->Length() - file->Tell() );
	if ( len < 0 || len > maxLength || len > remainingBytes ) {
		common->Warning( "Savegame '%s' has invalid %s length %d at offset %d (remaining %d, max %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "string",
			len,
			lengthOffset,
			remainingBytes,
			maxLength );
		string.Clear();
		return false;
	}

	string.Fill( ' ', len );
	if ( len > 0 ) {
		const int dataOffset = file->Tell();
		const int bytesRead = file->Read( &string[0], len );
		if ( bytesRead != len ) {
			common->Warning( "Savegame '%s' is truncated while reading %s data at offset %d (read %d of %d)",
				savePath ? savePath : "<unknown>", fieldName ? fieldName : "string", dataOffset, bytesRead, len );
			string.Clear();
			return false;
		}
	}

	return true;
}

static bool Session_ReadSaveGameCString( idFile *file, idStr &string, int maxLength, const char *fieldName, const char *savePath ) {
	string.Clear();

	const int offset = file->Tell();
	for ( int len = 0; len < maxLength; len++ ) {
		char ch = '\0';
		const int bytesRead = file->Read( &ch, 1 );
		if ( bytesRead != 1 ) {
			common->Warning( "Savegame '%s' is truncated while reading %s at offset %d (read %d of 1)",
				savePath ? savePath : "<unknown>", fieldName ? fieldName : "string", file->Tell(), bytesRead );
			string.Clear();
			return false;
		}
		if ( ch == '\0' ) {
			return true;
		}
		string += ch;
	}

	common->Warning( "Savegame '%s' has unterminated %s at offset %d (max %d)",
		savePath ? savePath : "<unknown>", fieldName ? fieldName : "string", offset, maxLength );
	string.Clear();
	return false;
}

static bool Session_ReadSaveGameDict( idFile *file, idDict &dict, const char *fieldName, const char *savePath ) {
	int count = 0;
	if ( !Session_ReadSaveGameInt( file, count, fieldName, savePath ) ) {
		dict.Clear();
		return false;
	}
	if ( count < 0 || count > SESSION_MAX_SAVEGAME_DICT_KV ) {
		common->Warning( "Savegame '%s' has invalid %s key/value count %d (max %d)",
			savePath ? savePath : "<unknown>",
			fieldName ? fieldName : "dictionary",
			count,
			SESSION_MAX_SAVEGAME_DICT_KV );
		dict.Clear();
		return false;
	}

	dict.Clear();
	for ( int i = 0; i < count; i++ ) {
		idStr key;
		idStr value;
		if ( !Session_ReadSaveGameCString( file, key, MAX_STRING_CHARS, va( "%s key %d", fieldName ? fieldName : "dictionary", i ), savePath ) ||
			 !Session_ReadSaveGameCString( file, value, MAX_STRING_CHARS, va( "%s value %d", fieldName ? fieldName : "dictionary", i ), savePath ) ) {
			dict.Clear();
			return false;
		}
		dict.Set( key, value );
	}

	return true;
}

static bool Session_GetBoundedSaveGameLength( idFile *file, const idStr &savePath, const char *operation, int &fileLength ) {
	fileLength = file != NULL ? file->Length() : -1;
	if ( fileLength <= 0 || fileLength > SESSION_MAX_SAVEGAME_BYTES ) {
		common->Warning( "Savegame '%s' has invalid %s size %d bytes (maximum total .save size %d bytes)",
			savePath.c_str(), operation != NULL ? operation : "file", fileLength, SESSION_MAX_SAVEGAME_BYTES );
		return false;
	}
	return true;
}

static bool Session_CalculateSaveGameChecksum( idFile *file, int protectedLength, unsigned int &checksum, const idStr &savePath ) {
	int fileLength = -1;
	if ( !Session_GetBoundedSaveGameLength( file, savePath, "checksum input", fileLength ) ) {
		return false;
	}
	if ( protectedLength < 0 || protectedLength > fileLength ) {
		common->Warning( "Savegame '%s' has invalid checksum length %d (file length %d)",
			savePath.c_str(), protectedLength, fileLength );
		return false;
	}
	if ( file->Seek( 0, FS_SEEK_SET ) != 0 ) {
		common->Warning( "Savegame '%s' failed to seek to the checksum start", savePath.c_str() );
		return false;
	}

	static const int CHECKSUM_CHUNK_BYTES = 64 * 1024;
	byte *buffer = new byte[ CHECKSUM_CHUNK_BYTES ];
	uint32_t crc = 0;
	CRC32_InitChecksum( crc );
	int remaining = protectedLength;
	while ( remaining > 0 ) {
		const int chunkBytes = Min( remaining, CHECKSUM_CHUNK_BYTES );
		const int bytesRead = file->Read( buffer, chunkBytes );
		if ( bytesRead != chunkBytes ) {
			common->Warning( "Savegame '%s' is truncated while checksumming offset %d (read %d of %d)",
				savePath.c_str(), protectedLength - remaining, bytesRead, chunkBytes );
			delete[] buffer;
			return false;
		}
		CRC32_UpdateChecksum( crc, buffer, chunkBytes );
		remaining -= chunkBytes;
	}
	delete[] buffer;
	CRC32_FinishChecksum( crc );
	checksum = static_cast<unsigned int>( crc );
	return true;
}

// layoutBuild, when given, receives the build the payload's layout is read as.
// A joined checkpoint worker supplies this only for the immutable memory view
// of the exact bytes it wrote and read back. Bind the checksum to that view and
// length; loads, recovery and synchronous saves always calculate their own CRC.
struct sessionVerifiedSaveChecksum_t {
	const idFile *file;
	int protectedLength;
	unsigned int checksum;
};

// What payload preflight read, for the restore and the Load Game page.
struct sessionSaveGamePayload_t {
	int		version;		// payload version; 0 for an unstamped payload
	int		layoutBuild;
	bool	otherPlatform;	// refused because another platform's build wrote it
};

static bool Session_ValidateSaveGamePayload( idFile *file, const idStr &savePath, bool allowLegacyPayload, sessionSaveGamePayload_t *payloadOut = NULL,
		const sessionVerifiedSaveChecksum_t *verifiedChecksum = NULL ) {
	if ( payloadOut != NULL ) {
		payloadOut->version = 0;
		payloadOut->layoutBuild = BUILD_NUMBER;
		payloadOut->otherPlatform = false;
	}
	int fileLength = -1;
	if ( !Session_GetBoundedSaveGameLength( file, savePath, "payload preflight", fileLength ) ) {
		return false;
	}
	const int payloadOffset = file->Tell();
	if ( payloadOffset < 0 || payloadOffset > fileLength ||
		 fileLength - payloadOffset < static_cast<int>( sizeof( int ) ) ) {
		common->Warning( "Savegame '%s' is too short for a game payload (payload offset %d, length %d)",
			savePath.c_str(), payloadOffset, fileLength );
		return false;
	}

	int marker = 0;
	if ( !Session_ReadSaveGameInt( file, marker, "payload marker", savePath.c_str() ) ) {
		file->Seek( payloadOffset, FS_SEEK_SET );
		return false;
	}

	if ( marker != SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_MAGIC ) {
		const bool legacyCompatible = allowLegacyPayload && BUILD_NUMBER > 0 && marker == BUILD_NUMBER &&
			idStr::Icmp( Session_GetSaveGameWireABI(), SESSION_LEGACY_SAVEGAME_WIRE_ABI ) == 0;
		if ( !legacyCompatible ) {
			common->Warning( "Savegame '%s' has unsupported legacy payload build/marker %d (expected build %d or marker 0x%08x)",
				savePath.c_str(), marker, BUILD_NUMBER, SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_MAGIC );
		}
		if ( file->Seek( payloadOffset, FS_SEEK_SET ) != 0 ) {
			common->Warning( "Savegame '%s' failed to rewind to payload offset %d", savePath.c_str(), payloadOffset );
			return false;
		}
		return legacyCompatible;
	}

	const int minimumStampedBytes = 5 * static_cast<int>( sizeof( int ) ) + SESSION_OPENQ4_SAVEGAME_FOOTER_BYTES;
	if ( fileLength - payloadOffset < minimumStampedBytes ) {
		common->Warning( "Savegame '%s' is too short for a stamped openQ4 payload/footer (payload offset %d, length %d)",
			savePath.c_str(), payloadOffset, fileLength );
		file->Seek( payloadOffset, FS_SEEK_SET );
		return false;
	}

	int payloadVersion = 0;
	int payloadBuild = 0;
	idStr payloadSourceStamp;
	int payloadSourceFileCount = 0;
	idStr payloadWireABI;
	bool valid =
		Session_ReadSaveGameInt( file, payloadVersion, "payload version", savePath.c_str() ) &&
		Session_ReadSaveGameInt( file, payloadBuild, "payload build", savePath.c_str() ) &&
		Session_ReadSaveGameString( file, payloadSourceStamp, SESSION_OPENQ4_SAVEGAME_SOURCE_STAMP_MAX_BYTES, "payload source stamp", savePath.c_str() ) &&
		Session_ReadSaveGameInt( file, payloadSourceFileCount, "payload source file count", savePath.c_str() );

	if ( valid && ( payloadVersion < OPENQ4_SAVEGAME_V2_VERSION ||
		 payloadVersion > SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_VERSION ) ) {
		common->Warning( "Savegame '%s' has unsupported payload version %d (supported %d to %d)",
			savePath.c_str(), payloadVersion,
			OPENQ4_SAVEGAME_V2_VERSION,
			SESSION_OPENQ4_SAVEGAME_COMPATIBILITY_VERSION );
		valid = false;
	}
	if ( valid && payloadVersion >= SESSION_OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION ) {
		valid = Session_ReadSaveGameString( file, payloadWireABI, SESSION_OPENQ4_SAVEGAME_ABI_STAMP_MAX_BYTES,
			"payload wire ABI", savePath.c_str() );
	} else if ( valid ) {
		// Version 2 predates the stamp; it is the layout v2 shipped.
		payloadWireABI = OPENQ4_SAVEGAME_V2_WIRE_ABI;
	}
	if ( valid && ( payloadSourceStamp.IsEmpty() || payloadSourceFileCount < 0 ) ) {
		common->Warning( "Savegame '%s' has invalid payload source file count %d",
			savePath.c_str(), payloadSourceFileCount );
		valid = false;
	}

	if ( valid ) {
		const openQ4SaveGameRelease_t *release = OpenQ4_FindSaveGameRelease( payloadBuild, payloadSourceStamp.c_str(), payloadSourceFileCount );
		// A source tree without git history (GitHub's "Download ZIP") builds
		// as build 0, older than every save layout, so the floor below refused
		// every save such a build wrote, its own included. A payload with this
		// executable's own build and exact source stamp was written by this
		// executable: it is read as the current layout, here and by the game
		// module, which decodes the payload with the same function.
		const int layoutBuild = OpenQ4_SaveGameReadLayoutBuild( payloadVersion, payloadBuild,
			payloadSourceStamp.c_str(), payloadSourceFileCount,
			BUILD_NUMBER, OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH, OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT );
		const int minimumBuild = payloadVersion == OPENQ4_SAVEGAME_V2_VERSION ?
			OPENQ4_SAVEGAME_V2_FIRST_RELEASE_BUILD : SESSION_OPENQ4_SAVEGAME_MINIMUM_SUPPORTED_BUILD;
		// Version 5 loads on every build in the portable family; earlier
		// versions only on the wire ABI that wrote them.
		const char *wireABI = payloadVersion >= OPENQ4_SAVEGAME_PORTABLE_VERSION ?
			OpenQ4_SaveGamePortableWireABI( Session_GetSaveGameWireABI() ) : Session_GetSaveGameWireABI();
		if ( payloadOut != NULL ) {
			payloadOut->version = payloadVersion;
			payloadOut->layoutBuild = layoutBuild;
		}
		if ( payloadWireABI.Icmp( wireABI ) != 0 ) {
			common->Warning( "Savegame '%s' wire ABI '%s' is incompatible with this '%s' build",
				savePath.c_str(), payloadWireABI.c_str(), wireABI );
			if ( payloadOut != NULL ) {
				payloadOut->otherPlatform = true;
			}
			valid = false;
		} else if ( layoutBuild < minimumBuild && payloadBuild <= 0 ) {
			common->Warning( "Savegame '%s' was written by another openQ4 built without git history (build 0), whose save layout is unknown",
				savePath.c_str() );
			valid = false;
		} else if ( layoutBuild < minimumBuild ) {
			common->Warning( "Savegame '%s' was written by an older openQ4 (build %d, below build %d, the oldest this build can restore)",
				savePath.c_str(), layoutBuild, minimumBuild );
			valid = false;
		} else if ( release != NULL ) {
			common->DPrintf( "Savegame '%s' was written by openQ4 %s; reading it as build %d\n",
				savePath.c_str(), release->version, release->build );
		} else if ( payloadBuild != BUILD_NUMBER ||
				OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT < 0 ||
				payloadSourceStamp.Icmp( OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH ) != 0 ||
				payloadSourceFileCount != OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT ) {
			common->DPrintf( "Savegame '%s' was produced by build/source %d/%s (%d files); current schema-compatible build/source is %d/%s (%d files)\n",
				savePath.c_str(), payloadBuild, payloadSourceStamp.c_str(), payloadSourceFileCount,
				BUILD_NUMBER, OPENQ4_SAVEGAME_COMPAT_SOURCE_HASH, OPENQ4_SAVEGAME_COMPAT_SOURCE_FILE_COUNT );
		}
	}

	const int compatibilityHeaderEnd = file->Tell();
	int protectedLength = fileLength;
	if ( valid && payloadVersion >= SESSION_OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION ) {
		const int integrityOffset = fileLength - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES;
		if ( integrityOffset <= compatibilityHeaderEnd + SESSION_OPENQ4_SAVEGAME_FOOTER_BYTES ||
			 file->Seek( integrityOffset, FS_SEEK_SET ) != 0 ) {
			common->Warning( "Savegame '%s' has invalid integrity trailer offset %d", savePath.c_str(), integrityOffset );
			valid = false;
		}

		int integrityMarker = 0;
		int integrityVersion = 0;
		int savedProtectedLength = 0;
		unsigned int savedChecksum = 0;
		if ( valid && ( !Session_ReadSaveGameInt( file, integrityMarker, "integrity marker", savePath.c_str() ) ||
			 !Session_ReadSaveGameInt( file, integrityVersion, "integrity version", savePath.c_str() ) ||
			 !Session_ReadSaveGameInt( file, savedProtectedLength, "integrity protected length", savePath.c_str() ) ||
			 !Session_ReadSaveGameUnsignedInt( file, savedChecksum, "integrity checksum", savePath.c_str() ) ) ) {
			valid = false;
		}
		if ( valid && integrityMarker != SESSION_OPENQ4_SAVEGAME_INTEGRITY_MAGIC ) {
			common->Warning( "Savegame '%s' has invalid integrity marker 0x%08x", savePath.c_str(), integrityMarker );
			valid = false;
		}
		if ( valid && integrityVersion != SESSION_OPENQ4_SAVEGAME_INTEGRITY_VERSION ) {
			common->Warning( "Savegame '%s' has integrity version %d, expected %d",
				savePath.c_str(), integrityVersion, SESSION_OPENQ4_SAVEGAME_INTEGRITY_VERSION );
			valid = false;
		}
		if ( valid && savedProtectedLength != integrityOffset ) {
			common->Warning( "Savegame '%s' integrity length %d does not match trailer offset %d",
				savePath.c_str(), savedProtectedLength, integrityOffset );
			valid = false;
		}

		unsigned int calculatedChecksum = 0;
		if ( valid ) {
			if ( verifiedChecksum != NULL && verifiedChecksum->file == file &&
					verifiedChecksum->protectedLength == savedProtectedLength ) {
				calculatedChecksum = verifiedChecksum->checksum;
			} else if ( !Session_CalculateSaveGameChecksum( file, savedProtectedLength, calculatedChecksum, savePath ) ) {
				valid = false;
			}
		}
		if ( valid && calculatedChecksum != savedChecksum ) {
			common->Warning( "Savegame '%s' failed its integrity check (stored 0x%08x, calculated 0x%08x)",
				savePath.c_str(), savedChecksum, calculatedChecksum );
			valid = false;
		}
		protectedLength = savedProtectedLength;
	}

	const int footerOffset = protectedLength - SESSION_OPENQ4_SAVEGAME_FOOTER_BYTES;
	if ( valid && ( footerOffset <= compatibilityHeaderEnd || file->Seek( footerOffset, FS_SEEK_SET ) != 0 ) ) {
		common->Warning( "Savegame '%s' has invalid payload footer offset %d (payload offset %d, length %d)",
			savePath.c_str(), footerOffset, payloadOffset, protectedLength );
		valid = false;
	}

	int footerMarker = 0;
	int footerVersion = 0;
	int savedFooterOffset = 0;
	int savedObjectCount = 0;
	int savedSyncCount = 0;
	if ( valid && ( !Session_ReadSaveGameInt( file, footerMarker, "payload footer marker", savePath.c_str() ) ||
		 !Session_ReadSaveGameInt( file, footerVersion, "payload footer version", savePath.c_str() ) ||
		 !Session_ReadSaveGameInt( file, savedFooterOffset, "payload footer offset", savePath.c_str() ) ||
		 !Session_ReadSaveGameInt( file, savedObjectCount, "payload footer object count", savePath.c_str() ) ||
		 !Session_ReadSaveGameInt( file, savedSyncCount, "payload footer sync count", savePath.c_str() ) ) ) {
		valid = false;
	}

	if ( valid && footerMarker != SESSION_OPENQ4_SAVEGAME_FOOTER_MAGIC ) {
		common->Warning( "Savegame '%s' has invalid payload footer marker 0x%08x",
			savePath.c_str(), footerMarker );
		valid = false;
	}
	if ( valid && footerVersion != SESSION_OPENQ4_SAVEGAME_FOOTER_VERSION ) {
		common->Warning( "Savegame '%s' has footer version %d, expected %d",
			savePath.c_str(), footerVersion, SESSION_OPENQ4_SAVEGAME_FOOTER_VERSION );
		valid = false;
	}
	if ( valid && savedFooterOffset != footerOffset ) {
		common->Warning( "Savegame '%s' footer offset %d does not match EOF footer offset %d",
			savePath.c_str(), savedFooterOffset, footerOffset );
		valid = false;
	}
	if ( valid && ( savedObjectCount < 0 || savedSyncCount < 0 ) ) {
		common->Warning( "Savegame '%s' has invalid footer counts (objects %d, sync markers %d)",
			savePath.c_str(), savedObjectCount, savedSyncCount );
		valid = false;
	}

	if ( file->Seek( payloadOffset, FS_SEEK_SET ) != 0 ) {
		common->Warning( "Savegame '%s' failed to rewind to payload offset %d", savePath.c_str(), payloadOffset );
		return false;
	}
	return valid;
}

static bool Session_RelativeSaveFileExists( const idStr &relativePath ) {
	idStr osPath = fileSystem->RelativePathToOSPath( relativePath.c_str(), "fs_savepath" );
	idFile *file = fileSystem->OpenExplicitFileRead( osPath.c_str() );
	if ( file == NULL ) {
		return false;
	}
	fileSystem->CloseFile( file );
	return true;
}

static bool Session_ValidateStagedSavePreview( const idStr &previewPath ) {
	idStr gameDir = cvarSystem->GetCVarString( "fs_game" );
	idFile *file = fileSystem->OpenFileRead( previewPath.c_str(), true, gameDir.Length() ? gameDir.c_str() : NULL );
	if ( file == NULL ) {
		return false;
	}

	const int len = file->Length();
	if ( len < 18 || len > SESSION_MAX_SAVE_PREVIEW_BYTES ) {
		common->Warning( "Staged save preview '%s' has invalid size %d (max %d)",
			previewPath.c_str(), len, SESSION_MAX_SAVE_PREVIEW_BYTES );
		fileSystem->CloseFile( file );
		return false;
	}

	unsigned char header[18];
	const int bytesRead = file->Read( header, static_cast<int>( sizeof( header ) ) );
	if ( bytesRead != static_cast<int>( sizeof( header ) ) ) {
		fileSystem->CloseFile( file );
		common->Warning( "Staged save preview '%s' is truncated while reading header", previewPath.c_str() );
		return false;
	}

	if ( header[0] == 0xFF && header[1] == 0xD8 ) {
		idTempArray<unsigned char> buffer( static_cast<unsigned int>( len ) );
		memcpy( buffer.Ptr(), header, sizeof( header ) );
		const int remaining = len - static_cast<int>( sizeof( header ) );
		const int tailRead = remaining > 0 ? file->Read( buffer.Ptr() + sizeof( header ), remaining ) : 0;
		fileSystem->CloseFile( file );
		if ( tailRead != remaining ) {
			common->Warning( "Staged save preview '%s' is truncated while reading JPEG data", previewPath.c_str() );
			return false;
		}
		const unsigned char *data = buffer.Ptr();
		const size_t size = static_cast<size_t>( len );
		if ( data[size - 2] != 0xFF || data[size - 1] != 0xD9 ) {
			common->Warning( "Staged save preview '%s' is missing JPEG end-of-image marker", previewPath.c_str() );
			return false;
		}
		bool sawSof = false;
		bool sawSos = false;
		int width = 0;
		int height = 0;
		size_t pos = 2;
		while ( pos + 1 < size ) {
			while ( pos < size && data[pos] != 0xFF ) {
				++pos;
			}
			while ( pos < size && data[pos] == 0xFF ) {
				++pos;
			}
			if ( pos >= size ) {
				break;
			}
			const unsigned char marker = data[pos++];
			if ( marker == 0xD9 ) {
				break;
			}
			if ( marker == 0xDA ) {
				sawSos = true;
				break;
			}
			if ( marker == 0x01 || ( marker >= 0xD0 && marker <= 0xD8 ) ) {
				continue;
			}
			if ( pos + 2 > size ) {
				sawSof = false;
				break;
			}
			const size_t segLen = ( static_cast<size_t>( data[pos] ) << 8 ) | static_cast<size_t>( data[pos + 1] );
			if ( segLen < 2 || pos + segLen > size ) {
				sawSof = false;
				break;
			}
			if ( marker == 0xC0 || marker == 0xC2 ) {
				if ( segLen < 8 ) {
					sawSof = false;
					break;
				}
				const int precision = data[pos + 2];
				height = ( static_cast<int>( data[pos + 3] ) << 8 ) | static_cast<int>( data[pos + 4] );
				width = ( static_cast<int>( data[pos + 5] ) << 8 ) | static_cast<int>( data[pos + 6] );
				const int components = data[pos + 7];
				if ( precision != 8 || ( components != 1 && components != 3 ) ||
						width <= 0 || height <= 0 || width > 8192 || height > 8192 ) {
					common->Warning( "Staged save preview '%s' has invalid JPEG frame %dx%d (%d-bit, %d ch)",
						previewPath.c_str(), width, height, precision, components );
					return false;
				}
				sawSof = true;
			}
			pos += segLen;
		}
		if ( !sawSof || !sawSos ) {
			common->Warning( "Staged save preview '%s' has malformed JPEG structure", previewPath.c_str() );
			return false;
		}
		return true;
	}

	fileSystem->CloseFile( file );

	const int imageType = header[2];
	const int width = header[12] | ( header[13] << 8 );
	const int height = header[14] | ( header[15] << 8 );
	const int bitsPerPixel = header[16];
	if ( imageType != 2 && imageType != 10 ) {
		common->Warning( "Staged save preview '%s' has unsupported TGA image type %d", previewPath.c_str(), imageType );
		return false;
	}
	if ( width <= 0 || height <= 0 || width > 8192 || height > 8192 ) {
		common->Warning( "Staged save preview '%s' has invalid dimensions %dx%d", previewPath.c_str(), width, height );
		return false;
	}
	if ( bitsPerPixel != 24 && bitsPerPixel != 32 ) {
		common->Warning( "Staged save preview '%s' has unsupported TGA bit depth %d", previewPath.c_str(), bitsPerPixel );
		return false;
	}

	return true;
}

static bool Session_IsSavePreviewDeletionMarker( const idStr &relativePath ) {
	idStr osPath = fileSystem->RelativePathToOSPath( relativePath.c_str(), "fs_savepath" );
	idFile *file = fileSystem->OpenExplicitFileRead( osPath.c_str() );
	if ( file == NULL || file->Length() != 2 * static_cast<int>( sizeof( int ) ) ) {
		if ( file != NULL ) {
			fileSystem->CloseFile( file );
		}
		return false;
	}

	int marker = 0;
	int version = 0;
	const bool matches = file->ReadInt( marker ) == sizeof( marker ) &&
		file->ReadInt( version ) == sizeof( version ) &&
		marker == SESSION_SAVE_PREVIEW_DELETE_MAGIC && version == SESSION_SAVE_PREVIEW_DELETE_VERSION;
	fileSystem->CloseFile( file );
	return matches;
}

static bool Session_CreateSavePreviewDeletionMarker( const idStr &relativePath ) {
	idFile *file = fileSystem->OpenFileWrite( relativePath.c_str(), "fs_savepath" );
	if ( file == NULL ) {
		return false;
	}

	const bool written =
		Session_WriteSaveGameInt( file, SESSION_SAVE_PREVIEW_DELETE_MAGIC, "preview deletion marker", relativePath.c_str() ) &&
		Session_WriteSaveGameInt( file, SESSION_SAVE_PREVIEW_DELETE_VERSION, "preview deletion version", relativePath.c_str() );
	const bool synced = written && file->Sync();
	fileSystem->CloseFile( file );
	return written && synced;
}

static void Session_RemoveRelativeSaveFile( const idStr &relativePath ) {
	idStr osPath = fileSystem->RelativePathToOSPath( relativePath.c_str(), "fs_savepath" );
	fileSystem->RemoveExplicitFile( osPath.c_str() );
}

static void Session_WarnSaveDurabilityUnconfirmed( const std::string &reason ) {
	static bool warned = false;
	if ( !warned ) {
		warned = true;
		common->Warning( "Saved files were renamed, but this filesystem did not confirm the change is on disk: %s", reason.c_str() );
	}
}

static bool Session_RenameRelativeSaveFile( const idStr &from, const idStr &to ) {
	idStr fromOSPath = fileSystem->RelativePathToOSPath( from.c_str(), "fs_savepath" );
	idStr toOSPath = fileSystem->RelativePathToOSPath( to.c_str(), "fs_savepath" );
	std::string unconfirmed, error;
	if ( !Session_MoveSaveFileDurably( fromOSPath.c_str(), toOSPath.c_str(), unconfirmed, error ) ) {
		common->DPrintf( "Save rename '%s' -> '%s' failed: %s\n", from.c_str(), to.c_str(), error.c_str() );
		return false;
	}
	if ( !unconfirmed.empty() ) Session_WarnSaveDurabilityUnconfirmed( unconfirmed );
	return true;
}

static bool Session_AppendSaveGameIntegrityTrailer( const idStr &relativePath ) {
	idStr osPath = fileSystem->RelativePathToOSPath( relativePath.c_str(), "fs_savepath" );
	idFile *readFile = fileSystem->OpenExplicitFileRead( osPath.c_str() );
	if ( readFile == NULL ) {
		common->Warning( "Failed to reopen savegame '%s' for integrity protection", relativePath.c_str() );
		return false;
	}

	int protectedLength = -1;
	if ( !Session_GetBoundedSaveGameLength( readFile, relativePath, "staged write", protectedLength ) ) {
		fileSystem->CloseFile( readFile );
		return false;
	}
	if ( protectedLength > SESSION_MAX_SAVEGAME_BYTES - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES ) {
		common->Warning( "Staged savegame '%s' is %d bytes before its %d-byte integrity trailer (maximum total .save size %d bytes)",
			relativePath.c_str(), protectedLength, SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES, SESSION_MAX_SAVEGAME_BYTES );
		fileSystem->CloseFile( readFile );
		return false;
	}
	unsigned int checksum = 0;
	const bool checksumReady = Session_CalculateSaveGameChecksum( readFile, protectedLength, checksum, relativePath );
	fileSystem->CloseFile( readFile );
	if ( !checksumReady ) {
		return false;
	}

	idFile *appendFile = fileSystem->OpenFileAppend( relativePath.c_str(), true, "fs_savepath" );
	if ( appendFile == NULL ) {
		common->Warning( "Failed to open savegame '%s' for its integrity trailer", relativePath.c_str() );
		return false;
	}

	const bool written =
		Session_WriteSaveGameInt( appendFile, SESSION_OPENQ4_SAVEGAME_INTEGRITY_MAGIC, "integrity marker", relativePath.c_str() ) &&
		Session_WriteSaveGameInt( appendFile, SESSION_OPENQ4_SAVEGAME_INTEGRITY_VERSION, "integrity version", relativePath.c_str() ) &&
		Session_WriteSaveGameInt( appendFile, protectedLength, "integrity protected length", relativePath.c_str() ) &&
		Session_WriteSaveGameUnsignedInt( appendFile, checksum, "integrity checksum", relativePath.c_str() );
	const bool synced = written && appendFile->Sync();
	fileSystem->CloseFile( appendFile );
	if ( written && !synced ) {
		common->Warning( "Failed to persist savegame integrity trailer '%s'", relativePath.c_str() );
	}
	return written && synced;
}

static bool Session_SyncRelativeSaveFile( const idStr &relativePath ) {
	idFile *file = fileSystem->OpenFileAppend( relativePath.c_str(), true, "fs_savepath" );
	if ( file == NULL ) {
		return false;
	}
	const bool synced = file->Sync();
	fileSystem->CloseFile( file );
	return synced;
}

struct sessionStagedSaveFile_t {
	idStr	tempName;
	idStr	finalName;
	idStr	backupName;
	bool	required;
	bool	backedUp;
	bool	committed;
};

static void Session_InitStagedSaveFile( sessionStagedSaveFile_t &file, const idStr &tempName, const idStr &finalName, bool required ) {
	file.tempName = tempName;
	file.finalName = finalName;
	file.backupName = finalName;
	file.backupName += ".prev";
	file.required = required;
	file.backedUp = false;
	file.committed = false;
}

static void Session_RollbackStagedSaveFiles( sessionStagedSaveFile_t *files, int numFiles ) {
	for ( int i = numFiles - 1; i >= 0; i-- ) {
		if ( files[i].committed ) {
			Session_RemoveRelativeSaveFile( files[i].finalName );
			files[i].committed = false;
		}
		if ( files[i].backedUp ) {
			Session_RenameRelativeSaveFile( files[i].backupName, files[i].finalName );
			files[i].backedUp = false;
		}
		Session_RemoveRelativeSaveFile( files[i].tempName );
	}
}

static void Session_CleanupCommittedSaveFiles( sessionStagedSaveFile_t *files, int numFiles ) {
	for ( int i = 0; i < numFiles; i++ ) {
		if ( files[i].backedUp ) {
			Session_RemoveRelativeSaveFile( files[i].backupName );
			files[i].backedUp = false;
		}
	}
}

static bool Session_CommitStagedSaveFiles( sessionStagedSaveFile_t *files, int numFiles ) {
	for ( int i = 0; i < numFiles; i++ ) {
		Session_RemoveRelativeSaveFile( files[i].backupName );
		if ( Session_RelativeSaveFileExists( files[i].finalName ) ) {
			if ( !Session_RenameRelativeSaveFile( files[i].finalName, files[i].backupName ) ) {
				common->Warning( "Failed to back up save file '%s' before committing '%s'",
					files[i].finalName.c_str(), files[i].tempName.c_str() );
				Session_RollbackStagedSaveFiles( files, numFiles );
				return false;
			}
			files[i].backedUp = true;
		}
	}

	for ( int i = 0; i < numFiles; i++ ) {
		if ( Session_RenameRelativeSaveFile( files[i].tempName, files[i].finalName ) ) {
			files[i].committed = true;
			continue;
		}

		if ( files[i].required ) {
			common->Warning( "Failed to commit save file '%s' to '%s'",
				files[i].tempName.c_str(), files[i].finalName.c_str() );
			Session_RollbackStagedSaveFiles( files, numFiles );
			return false;
		}

		if ( files[i].backedUp ) {
			Session_RenameRelativeSaveFile( files[i].backupName, files[i].finalName );
			files[i].backedUp = false;
		}
	}

	Session_CleanupCommittedSaveFiles( files, numFiles );
	return true;
}

static bool Session_ValidateSaveGameHeader( idFile *file, const idStr &savePath,
		const sessionVerifiedSaveChecksum_t *verifiedChecksum = NULL ) {
	idStr gamename;
	idStr saveMap;
	idStr entityFilter;
	int version = 0;

	int stagedFileLength = -1;
	if ( !Session_GetBoundedSaveGameLength( file, savePath, "staged validation", stagedFileLength ) ) {
		return false;
	}

	bool valid = true;
	valid = valid && Session_ReadSaveGameString( file, gamename, MAX_STRING_CHARS, "game name", savePath.c_str() );
	valid = valid && Session_IsSupportedSaveGameName( gamename );
	valid = valid && Session_ReadSaveGameInt( file, version, "version", savePath.c_str() );
	valid = valid && Session_IsCompatibleSaveGameVersion( version );
	valid = valid && Session_ReadSaveGameString( file, saveMap, MAX_STRING_CHARS, "map name", savePath.c_str() );
	if ( valid && Session_SaveGameHeaderUsesEntityFilter( gamename ) ) {
		valid = Session_ReadSaveGameString( file, entityFilter, MAX_STRING_CHARS, "entity filter", savePath.c_str() );
	}
	for ( int i = 0; valid && i < MAX_ASYNC_CLIENTS; i++ ) {
		idDict persistentPlayerInfo;
		valid = Session_ReadSaveGameDict( file, persistentPlayerInfo, va( "persistent player info %d", i ), savePath.c_str() );
	}
	if ( valid && saveMap.IsEmpty() ) {
		common->Warning( "Staged savegame '%s' has an empty map name", savePath.c_str() );
		valid = false;
	}
	if ( valid ) {
		valid = Session_ValidateSaveGamePayload( file, savePath, false, NULL, verifiedChecksum );
	}

	return valid;
}

static bool Session_ValidateStagedSaveGameHeader( const idStr &savePath ) {
	idStr gameDir = cvarSystem->GetCVarString( "fs_game" );
	idFile *file = fileSystem->OpenFileRead( savePath.c_str(), true, gameDir.Length() ? gameDir.c_str() : NULL );
	if ( file == NULL ) {
		common->Warning( "Failed to reopen staged savegame '%s' for validation", savePath.c_str() );
		return false;
	}
	const bool valid = Session_ValidateSaveGameHeader( file, savePath );
	fileSystem->CloseFile( file );
	return valid;
}

struct sessionRecoverSaveFile_t {
	idStr finalName;
	idStr tempName;
	idStr backupName;
};

static void Session_InitRecoverSaveFile( sessionRecoverSaveFile_t &file, const idStr &finalName ) {
	file.finalName = finalName;
	file.tempName = finalName;
	file.tempName += ".tmp";
	file.backupName = finalName;
	file.backupName += ".prev";
}

static bool Session_RecoverInterruptedSaveFiles( const idStr &gameFile, const idStr &descriptionFile, const idStr &previewFile ) {
	sessionRecoverSaveFile_t files[3];
	Session_InitRecoverSaveFile( files[0], gameFile );
	Session_InitRecoverSaveFile( files[1], descriptionFile );
	Session_InitRecoverSaveFile( files[2], previewFile );

	const bool tempGameExists = Session_RelativeSaveFileExists( files[0].tempName );
	bool anyBackupExists = false;
	bool anyTempExists = tempGameExists;
	for ( int i = 0; i < 3; i++ ) {
		anyBackupExists |= Session_RelativeSaveFileExists( files[i].backupName );
		anyTempExists |= Session_RelativeSaveFileExists( files[i].tempName );
	}

	if ( !tempGameExists && !anyBackupExists ) {
		// Description/preview temporaries alone cannot represent a commit. They
		// may remain after a failed capture or description write.
		if ( anyTempExists ) {
			Session_RemoveRelativeSaveFile( files[1].tempName );
			Session_RemoveRelativeSaveFile( files[2].tempName );
		}
		if ( Session_IsSavePreviewDeletionMarker( previewFile ) ) {
			Session_RemoveRelativeSaveFile( previewFile );
		}
		return true;
	}

	// The payload is committed last. A valid final payload with no payload
	// temporary therefore proves that every required sidecar rename completed.
	if ( !tempGameExists && Session_RelativeSaveFileExists( gameFile ) &&
		 Session_ValidateStagedSaveGameHeader( gameFile ) ) {
		for ( int i = 0; i < 3; i++ ) {
			Session_RemoveRelativeSaveFile( files[i].tempName );
			Session_RemoveRelativeSaveFile( files[i].backupName );
		}
		if ( Session_IsSavePreviewDeletionMarker( previewFile ) ) {
			Session_RemoveRelativeSaveFile( previewFile );
		}
		common->Printf( "Recovered committed savegame '%s' after interrupted cleanup\n", gameFile.c_str() );
		return true;
	}

	// A commit starts only once every component is staged, and it backs up each
	// existing final before publishing any temporary. With no backups, a payload
	// final beside its own temporary therefore proves no commit began: the save
	// was interrupted while staging, and a sidecar temporary that was never
	// written must not be mistaken for one already published.
	const bool commitMayHavePublished = anyBackupExists || !Session_RelativeSaveFileExists( gameFile );
	bool recovered = true;
	for ( int i = 0; i < 3; i++ ) {
		const bool tempExists = Session_RelativeSaveFileExists( files[i].tempName );
		const bool backupExists = Session_RelativeSaveFileExists( files[i].backupName );
		if ( backupExists ) {
			Session_RemoveRelativeSaveFile( files[i].finalName );
			if ( !Session_RenameRelativeSaveFile( files[i].backupName, files[i].finalName ) ) {
				common->Warning( "Failed to restore interrupted save backup '%s' to '%s'",
					files[i].backupName.c_str(), files[i].finalName.c_str() );
				recovered = false;
			}
		} else if ( ( tempGameExists && !tempExists && commitMayHavePublished ) || ( !tempGameExists && anyBackupExists ) ) {
			// This component was committed without replacing an older file.
			Session_RemoveRelativeSaveFile( files[i].finalName );
		}
		Session_RemoveRelativeSaveFile( files[i].tempName );
	}

	if ( recovered ) {
		common->Printf( "Rolled back interrupted savegame '%s'\n", gameFile.c_str() );
	}
	return recovered;
}

static void Session_RemoveStagedSaveFiles( const idStr &gameFile, const idStr &descriptionFile, const idStr &previewFile ) {
	Session_RemoveRelativeSaveFile( gameFile );
	Session_RemoveRelativeSaveFile( descriptionFile );
	if ( !previewFile.IsEmpty() ) {
		Session_RemoveRelativeSaveFile( previewFile );
	}
}

static void Session_RestoreGeneratedSaveState( idSessionLocal &session, bool generatedSaveName, saveType_t saveType, const idStr &previousLastQuicksave, int previousLastCheckPoint ) {
	if ( !generatedSaveName ) {
		return;
	}

	if ( saveType == ST_QUICK ) {
		idSessionLocal::com_lastQuicksave.SetString( previousLastQuicksave );
	} else if ( saveType == ST_CHECKPOINT ) {
		session.lastCheckPoint = previousLastCheckPoint;
	}
}

class sessionSaveOperationGuard_t {
public:
	sessionSaveOperationGuard_t( idSessionLocal &session, const std::shared_ptr<idFile *> &openFileOwner,
		const idStr &tempGameFile, const idStr &tempDescriptionFile, const idStr &tempPreviewFile,
		bool generatedSaveName, saveType_t saveType, const idStr &previousLastQuicksave, int previousLastCheckPoint ) :
		session( session ), openFileOwner( openFileOwner ), openFile( *openFileOwner ), tempGameFile( tempGameFile ),
		tempDescriptionFile( tempDescriptionFile ), tempPreviewFile( tempPreviewFile ),
		generatedSaveName( generatedSaveName ), saveType( saveType ),
		previousLastQuicksave( previousLastQuicksave ), previousLastCheckPoint( previousLastCheckPoint ), complete( false ), preserveRecovery( false ) {
	}

	~sessionSaveOperationGuard_t() {
		if ( openFile != NULL ) {
			fileSystem->CloseFile( openFile );
			openFile = NULL;
		}
		if ( !complete ) {
			if ( renderSystem != NULL ) renderSystem->CancelSavePreview();
			if ( !preserveRecovery ) Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
			Session_RestoreGeneratedSaveState( session, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
			session.syncNextGameFrame = true;
			if ( soundSystem != NULL ) {
				soundSystem->SetMute( session.insideExecuteMapChange );
			}
		}
	}

	void Complete( void ) {
		complete = true;
	}

	void PreserveRecovery() { preserveRecovery = true; }

private:
	idSessionLocal &session;
	std::shared_ptr<idFile *> openFileOwner;
	idFile *&openFile;
	idStr tempGameFile;
	idStr tempDescriptionFile;
	idStr tempPreviewFile;
	bool generatedSaveName;
	saveType_t saveType;
	idStr previousLastQuicksave;
	int previousLastCheckPoint;
	bool complete;
	bool preserveRecovery;
};

class sessionRenderCropGuard_t {
public:
	sessionRenderCropGuard_t( int width, int height ) : active( false ) {
		if ( renderSystem != NULL && renderSystem->IsOpenGLRunning() && width > 0 && height > 0 ) {
			renderSystem->CropRenderSize( width, height, false, true );
			active = true;
		}
	}

	~sessionRenderCropGuard_t() {
		if ( active && renderSystem != NULL ) {
			renderSystem->UnCrop();
		}
	}

private:
	bool active;
};
#endif

void idSessionLocal::ResetFramePacingStats( void ) {
	memset( &framePacingStats, 0, sizeof( framePacingStats ) );
	framePacingWindowMsec = 0.0;
	framePacingStats.boundMode = OPENQ4_FRAME_BOUND_UNKNOWN;
	framePacingLastFrameClock = 0.0;
	framePacingLastLatchedTic = -1;
	framePacingLastLoggedBound = OPENQ4_FRAME_BOUND_UNKNOWN;
	framePacingLastLoggedSampleCount = 0;
}

void idSessionLocal::PrintFramePacingSnapshot( const char *reason ) const {
	idStr reasonText = " snapshot";
	if ( reason != NULL && reason[ 0 ] != '\0' ) {
		reasonText += " ";
		reasonText += reason;
	}

	if ( !framePacingStats.valid ) {
		common->Printf( "Frame pacing%s unavailable: no samples collected yet\n", reasonText.c_str() );
		return;
	}

	Session_PrintFramePacingSummary( framePacingStats, reasonText.c_str() );
	// The HUD's avgFrameMsec is an exponential moving average after 120
	// samples. Benchmarks need the arithmetic mean of every interval since
	// reset, including stalls; keep that separate from the live diagnostic.
	if ( framePacingStats.frameSampleCount > 0 ) {
		common->Printf( "Frame timing window (%s): samples=%d, span_ms=%llu, mean_ms=%.6f\n",
			framePacingStats.multiplayer ? "MP" : "SP", framePacingStats.frameSampleCount,
			static_cast<unsigned long long>( framePacingWindowMsec + 0.5 ), framePacingWindowMsec / framePacingStats.frameSampleCount );
	}
}

void idSessionLocal::SampleMultiplayerFramePacing( void ) {
	latchedTicNumber = com_ticNumber;
	UpdateFramePacingStats( 0, 0, 0 );
}

void openQ4_PrintFramePacingSnapshot( const char *reason ) {
	sessLocal.PrintFramePacingSnapshot( reason );
}

void openQ4_RecordMultiplayerFramePacing( void ) {
	sessLocal.SampleMultiplayerFramePacing();
}

void idSessionLocal::UpdateFramePacingStats( int requestedWaitMsec, int actualWaitMsec, int gameTicsToRun ) {
	openq4AsyncTimingStats_t asyncStats;
	openQ4_GetAsyncTimingStats( asyncStats, 120 );

	const int sampleCount = Max( framePacingStats.frameSampleCount, 1 );

	// One interval per presentation frame, from the high-resolution stamp the
	// frame limiter takes as it releases the frame.
	const double frameStartMsec = openQ4_GetPresentationFrameStartMsec();
	if ( framePacingLastFrameClock > 0.0 && frameStartMsec > framePacingLastFrameClock ) {
		const double frameDeltaMsec = frameStartMsec - framePacingLastFrameClock;
		const float frameDelta = static_cast<float>( frameDeltaMsec );
		framePacingStats.lastFrameMsec = frameDelta;
		++framePacingStats.frameSampleCount;
		framePacingWindowMsec += frameDeltaMsec;
		framePacingStats.avgFrameMsec = Session_UpdateMetricAverage( framePacingStats.avgFrameMsec, frameDelta, framePacingStats.frameSampleCount );
		framePacingStats.avgFrameHz = framePacingStats.avgFrameMsec > 0.0f ? 1000.0f / framePacingStats.avgFrameMsec : 0.0f;
		if ( framePacingStats.frameSampleCount == 1 || frameDelta < framePacingStats.minFrameMsec ) {
			framePacingStats.minFrameMsec = frameDelta;
		}
		framePacingStats.maxFrameMsec = Max( framePacingStats.maxFrameMsec, frameDelta );
		++framePacingStats.frameIntervalBins[ openq4::FramePacingBin( frameDeltaMsec ) ];
	}
	if ( frameStartMsec > 0.0 ) {
		framePacingLastFrameClock = frameStartMsec;
	}

	if ( framePacingLastLatchedTic >= 0 ) {
		const int ticDelta = Max( 0, latchedTicNumber - framePacingLastLatchedTic );
		framePacingStats.lastTicDelta = ticDelta;
		framePacingStats.avgTicsPerFrame = Session_UpdateMetricAverage( framePacingStats.avgTicsPerFrame, static_cast<float>( ticDelta ), sampleCount );
	}
	framePacingLastLatchedTic = latchedTicNumber;

	framePacingStats.multiplayer = idAsyncNetwork::IsActive();
	framePacingStats.lastGameTics = Max( 0, gameTicsToRun );
	framePacingStats.avgGameTicsPerFrame = Session_UpdateMetricAverage( framePacingStats.avgGameTicsPerFrame, static_cast<float>( framePacingStats.lastGameTics ), sampleCount );

	framePacingStats.lastRequestedWaitMsec = Max( 0, requestedWaitMsec );
	framePacingStats.lastWaitMsec = Max( 0, actualWaitMsec );
	framePacingStats.lastWaitOvershootMsec = Max( 0, framePacingStats.lastWaitMsec - framePacingStats.lastRequestedWaitMsec );
	framePacingStats.lastWakeJitterMsec = abs( framePacingStats.lastWaitMsec - framePacingStats.lastRequestedWaitMsec );
	framePacingStats.avgWaitOvershootMsec = Session_UpdateMetricAverage( framePacingStats.avgWaitOvershootMsec, static_cast<float>( framePacingStats.lastWaitOvershootMsec ), sampleCount );
	framePacingStats.avgWakeJitterMsec = Session_UpdateMetricAverage( framePacingStats.avgWakeJitterMsec, static_cast<float>( framePacingStats.lastWakeJitterMsec ), sampleCount );

	framePacingStats.swapInterval = cvarSystem != NULL ? cvarSystem->GetCVarInteger( "r_swapInterval" ) : 0;
	framePacingStats.presentationCap = Session_FindPresentationCap();
#if defined( USE_SDL3 )
	framePacingStats.refreshHz = Sys_SDL_GetWindowRefreshHz();
#else
	framePacingStats.refreshHz = 0.0f;
#endif
	framePacingStats.asyncStats = asyncStats;
	framePacingStats.valid = ( framePacingStats.frameSampleCount > 0 ) || asyncStats.valid;
	framePacingStats.boundMode = Session_ClassifyFramePacing( framePacingStats );

	const bool shouldPeriodicLog = framePacingStats.frameSampleCount >= ( framePacingLastLoggedSampleCount + 120 );
	if ( com_showFramePacing.GetInteger() >= 2
		&& framePacingStats.valid
		&& framePacingStats.frameSampleCount >= 8
		&& ( framePacingStats.boundMode != framePacingLastLoggedBound || shouldPeriodicLog ) ) {
		Session_PrintFramePacingSummary( framePacingStats, "" );
		framePacingLastLoggedBound = framePacingStats.boundMode;
		framePacingLastLoggedSampleCount = framePacingStats.frameSampleCount;
	}
}

#ifndef ID_DEDICATED
static bool Session_IsCompatibleSaveGameVersion( const int version ) {
	return version == SAVEGAME_VERSION ||
		version == LEGACY_OPENQ4_SAVEGAME_VERSION ||
		version == LEGACY_OPENQ4_SAVEGAME_VERSION_ALT;
}
#endif

static int Session_CountVisibleSmallChars( const char *string ) {
	if ( !( string && *string ) ) {
		return 0;
	}

	int count = 0;
	const unsigned char *s = reinterpret_cast<const unsigned char *>( string );
	while ( *s ) {
		const int colorEscapeLength = idStr::ColorEscapeLength( reinterpret_cast<const char *>( s ) );
		if ( colorEscapeLength > 0 ) {
			s += colorEscapeLength;
			continue;
		}
		count++;
		s++;
	}
	return count;
}

static void Session_DrawScaledSmallString( float x, float y, float charWidth, float charHeight,
	const char *string, const idVec4 &setColor, bool forceColor, const idMaterial *material ) {
	if ( !( string && *string ) || !material || charWidth <= 0.0f || charHeight <= 0.0f ) {
		return;
	}

	idVec4 color;
	const unsigned char *s = reinterpret_cast<const unsigned char *>( string );
	float xx = x;
	renderSystem->SetColor( setColor );

	while ( *s ) {
		idVec4 parsedColor;
		bool resetToDefault = false;
		const int colorEscapeLength = idStr::ColorEscapeLength( reinterpret_cast<const char *>( s ), &parsedColor, &resetToDefault );
		if ( colorEscapeLength > 0 ) {
			if ( !forceColor ) {
				if ( resetToDefault ) {
					renderSystem->SetColor( setColor );
				} else {
					color = parsedColor;
					color[3] = setColor[3];
					renderSystem->SetColor( color );
				}
			}
			s += colorEscapeLength;
			continue;
		}

		const int ch = *s & 255;
		if ( ch != ' ' ) {
			const int row = ch >> 4;
			const int col = ch & 15;
			const float frow = row * 0.0625f;
			const float fcol = col * 0.0625f;
			const float size = 0.0625f;
			renderSystem->DrawStretchPic( xx, y, charWidth, charHeight,
				fcol, frow, fcol + size, frow + size, material );
		}

		xx += charWidth;
		s++;
	}

	renderSystem->SetColor( colorWhite );
}

static void Session_DrawOutlinedScaledString( float x, float y, float charWidth, float charHeight,
	const char *string, const idVec4 &mainColor, const idVec4 &outlineColor, const idMaterial *material ) {
	if ( !( string && *string ) ) {
		return;
	}

	const float outlineOffsetX = idMath::ClampFloat( 2.0f, 8.0f, charWidth * 0.10f );
	const float outlineOffsetY = idMath::ClampFloat( 2.0f, 10.0f, charHeight * 0.035f );

	Session_DrawScaledSmallString( x - outlineOffsetX, y, charWidth, charHeight, string, outlineColor, true, material );
	Session_DrawScaledSmallString( x + outlineOffsetX, y, charWidth, charHeight, string, outlineColor, true, material );
	Session_DrawScaledSmallString( x, y - outlineOffsetY, charWidth, charHeight, string, outlineColor, true, material );
	Session_DrawScaledSmallString( x, y + outlineOffsetY, charWidth, charHeight, string, outlineColor, true, material );
	Session_DrawScaledSmallString( x, y, charWidth, charHeight, string, mainColor, true, material );
}

static bool Session_FileExistsInSearchPaths( const char *path ) {
	if ( path == NULL || path[0] == '\0' ) {
		return false;
	}

	return ( fileSystem->ReadFile( path, NULL, NULL ) != -1 );
}

static void Session_NormalizeMapDeclPath( const char *mapPath, idStr &normalizedPath ) {
	normalizedPath = ( mapPath != NULL ) ? mapPath : "";
	normalizedPath.BackSlashesToSlashes();
	normalizedPath.Strip( ' ' );
	normalizedPath.Strip( '\t' );
	normalizedPath.StripTrailingWhitespace();
	normalizedPath.StripQuotes();
	normalizedPath.StripFileExtension();

	if ( !idStr::Icmpn( normalizedPath.c_str(), "maps/", 5 ) ) {
		normalizedPath = normalizedPath.c_str() + 5;
	}
}

#ifndef ID_DEDICATED
static bool Session_IsSafeNormalizedMapPath( const idStr &path ) {
	if ( path.IsEmpty() || path.Length() >= MAX_STRING_CHARS || path[0] == '/' || path[0] == '\\' ) {
		return false;
	}
	if ( idStr::FindText( path.c_str(), ".." ) >= 0 ) {
		return false;
	}

	for ( int i = 0; i < path.Length(); i++ ) {
		const unsigned char ch = static_cast<unsigned char>( path[i] );
		if ( ch <= ' ' || ch >= 128 || ch == '\\' || ch == ':' || ch == '"' || ch == '<' || ch == '>' || ch == '|' ) {
			return false;
		}
	}
	return true;
}
#endif

static bool Session_IsMapFilterWhitespace( const char ch ) {
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static void Session_NormalizeEntityFilterToken( const char *entityFilter, idStr &normalizedFilter ) {
	normalizedFilter = ( entityFilter != NULL ) ? entityFilter : "";
	normalizedFilter.Strip( ' ' );
	normalizedFilter.Strip( '\t' );
	normalizedFilter.StripTrailingWhitespace();
	normalizedFilter.StripQuotes();
}

static bool Session_ShouldDefaultFirstEntityFilter( const idStr &normalizedPath );

static void Session_NormalizeMapPathAndEntityFilter( const char *mapPath, const char *entityFilter,
	idStr &normalizedMapPath, idStr &normalizedEntityFilter, const bool defaultFirstEntityFilter = true ) {
	idStr mapToken = ( mapPath != NULL ) ? mapPath : "";
	mapToken.BackSlashesToSlashes();
	mapToken.Strip( ' ' );
	mapToken.Strip( '\t' );
	mapToken.StripTrailingWhitespace();
	mapToken.StripQuotes();

	Session_NormalizeEntityFilterToken( entityFilter, normalizedEntityFilter );

	int split = -1;
	for ( int i = mapToken.Length() - 1; i >= 0; --i ) {
		if ( Session_IsMapFilterWhitespace( mapToken[ i ] ) ) {
			split = i;
			break;
		}
	}

	if ( split > 0 ) {
		idStr mapPart = mapToken.Left( split );
		idStr filterPart = mapToken.Right( mapToken.Length() - split - 1 );
		idStr normalizedFilterPart;
		mapPart.Strip( ' ' );
		mapPart.Strip( '\t' );
		mapPart.StripTrailingWhitespace();
		mapPart.StripQuotes();
		Session_NormalizeEntityFilterToken( filterPart.c_str(), normalizedFilterPart );

		if ( mapPart.Length() > 0 && normalizedFilterPart.Length() > 0 ) {
			mapToken = mapPart;
			if ( normalizedEntityFilter.Length() == 0 ) {
				normalizedEntityFilter = normalizedFilterPart;
			}
		}
	}

	Session_NormalizeMapDeclPath( mapToken.c_str(), normalizedMapPath );
	if ( defaultFirstEntityFilter && normalizedEntityFilter.Length() == 0 && Session_ShouldDefaultFirstEntityFilter( normalizedMapPath ) ) {
		normalizedEntityFilter = "first";
	}
}

static bool Session_GetMapDeclDictForNormalizedPath( const idStr &normalizedPath, idDict &outMapDecl ) {
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	const idDecl *mapDecl = declManager->FindType( DECL_MAPDEF, normalizedPath.c_str(), false );
	const idDeclEntityDef *mapDef = static_cast<const idDeclEntityDef *>( mapDecl );
	if ( mapDef != NULL ) {
		outMapDecl = mapDef->dict;
		outMapDecl.Set( "path", mapDef->GetName() );
		return true;
	}

	const int numMaps = fileSystem->GetNumMaps();
	for ( int i = 0; i < numMaps; ++i ) {
		const idDict *candidate = fileSystem->GetMapDecl( i );
		if ( candidate == NULL ) {
			continue;
		}

		idStr candidatePath;
		Session_NormalizeMapDeclPath( candidate->GetString( "path" ), candidatePath );
		if ( candidatePath.IsEmpty() ) {
			continue;
		}

		if ( !fileSystem->FilenameCompare( normalizedPath.c_str(), candidatePath.c_str() ) ) {
			outMapDecl = *candidate;
			return true;
		}
	}

	return false;
}

static bool Session_MapDefDeclExistsWithoutParsing( const idStr &normalizedPath ) {
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	const int numMapDefs = declManager->GetNumDecls( DECL_MAPDEF );
	for ( int i = 0; i < numMapDefs; ++i ) {
		const idDecl *mapDecl = declManager->DeclByIndex( DECL_MAPDEF, i, false );
		if ( mapDecl == NULL ) {
			continue;
		}

		idStr mapDeclPath;
		Session_NormalizeMapDeclPath( mapDecl->GetName(), mapDeclPath );
		if ( mapDeclPath.IsEmpty() ) {
			continue;
		}

		if ( !fileSystem->FilenameCompare( normalizedPath.c_str(), mapDeclPath.c_str() ) ) {
			return true;
		}
	}

	return false;
}

static bool Session_ShouldDefaultFirstEntityFilter( const idStr &normalizedPath ) {
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	if ( Session_MapDefDeclExistsWithoutParsing( normalizedPath ) ) {
		return false;
	}

	idStr firstSegmentPath = normalizedPath;
	firstSegmentPath += "_first";
	return Session_MapDefDeclExistsWithoutParsing( firstSegmentPath );
}

static void Session_ApplyEntityFilterToServerInfo( idDict &serverInfo, const char *entityFilter ) {
	idStr normalizedFilter;
	Session_NormalizeEntityFilterToken( entityFilter, normalizedFilter );
	cvarSystem->SetCVarString( "si_entityFilter", normalizedFilter.c_str() );

	if ( normalizedFilter.Length() > 0 ) {
		serverInfo.Set( "si_entityFilter", normalizedFilter.c_str() );
	} else {
		serverInfo.Delete( "si_entityFilter" );
	}
}

static const char *Session_GetEntityFilterArg( const idCmdArgs &args ) {
	return ( args.Argc() > 2 ) ? args.Argv( 2 ) : "";
}

static bool Session_GetMapDeclDict( const char *mapPath, const char *entityFilter, idDict &outMapDecl ) {
	outMapDecl.Clear();

	idStr normalizedPath;
	idStr normalizedEntityFilter;
	Session_NormalizeMapPathAndEntityFilter( mapPath, entityFilter, normalizedPath, normalizedEntityFilter );
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	if ( normalizedEntityFilter.Length() > 0 ) {
		idStr filteredPath = normalizedPath;
		filteredPath += "_";
		filteredPath += normalizedEntityFilter;
		filteredPath.Strip( ' ' );
		filteredPath.Strip( '\t' );
		filteredPath.StripTrailingWhitespace();
		filteredPath.StripQuotes();
		filteredPath.BackSlashesToSlashes();
		filteredPath.Replace( " ", "_" );
		if ( Session_GetMapDeclDictForNormalizedPath( filteredPath, outMapDecl ) ) {
			return true;
		}
	}

	if ( Session_GetMapDeclDictForNormalizedPath( normalizedPath, outMapDecl ) ) {
		return true;
	}

	if ( entityFilter == NULL || entityFilter[0] == '\0' ) {
		idStr firstSegmentPath = normalizedPath;
		firstSegmentPath += "_first";
		if ( Session_GetMapDeclDictForNormalizedPath( firstSegmentPath, outMapDecl ) ) {
			return true;
		}
	}

	return false;
}

/*
===============
Session_LevelDisplayName
===============
*/
idStr Session_LevelDisplayName( const char *map, const char *entityFilter ) {
	idStr mapPath = map != NULL ? map : "";
	if ( idStr::Icmpn( mapPath.c_str(), "maps/", 5 ) == 0 ) {
		mapPath = mapPath.c_str() + 5;
	}
	mapPath.StripFileExtension();
	if ( mapPath.IsEmpty() ) {
		return "";
	}
	idDict mapDecl;
	if ( Session_GetMapDeclDict( mapPath.c_str(), entityFilter != NULL ? entityFilter : "", mapDecl ) ) {
		const char *name = mapDecl.GetString( "name", "" );
		if ( name[0] != '\0' ) {
			return common->GetLanguageDict()->GetString( name );
		}
	}
	idStr shortName = mapPath;
	shortName.StripPath();
	return shortName;
}

#ifndef ID_DEDICATED
static bool Session_SaveGameMapExists( const idStr &normalizedPath, const idStr &normalizedEntityFilter ) {
	if ( !Session_IsSafeNormalizedMapPath( normalizedPath ) ) {
		return false;
	}

	idStr mapFile = "maps/";
	mapFile += normalizedPath;
	mapFile.SetFileExtension( ".map" );
	if ( Session_FileExistsInSearchPaths( mapFile.c_str() ) ) {
		return true;
	}

	// Segmented maps may resolve through an entity-filter-specific mapDef.
	idDict mapDecl;
	if ( Session_GetMapDeclDict( normalizedPath.c_str(), normalizedEntityFilter.c_str(), mapDecl ) ) {
		idStr declaredPath;
		Session_NormalizeMapDeclPath( mapDecl.GetString( "path", normalizedPath.c_str() ), declaredPath );
		if ( Session_IsSafeNormalizedMapPath( declaredPath ) ) {
			mapFile = "maps/";
			mapFile += declaredPath;
			mapFile.SetFileExtension( ".map" );
			if ( Session_FileExistsInSearchPaths( mapFile.c_str() ) ) {
				return true;
			}
		}
	}

	return false;
}
#endif

static const char *SESSION_SAVE_DESC_AUTOSAVE_LABEL = "#str_107240";
static const char *SESSION_SAVE_DESC_QUICKSAVE_LABEL = "#str_107241";
static const char *SESSION_SAVE_DESC_CHECKPOINT_LABEL = "#str_107656";

static bool Session_GetTrailingDigit( const idStr &value, int &digit ) {
	if ( value.Length() <= 0 ) {
		return false;
	}

	const char ch = value[ value.Length() - 1 ];
	if ( ch < '0' || ch > '9' ) {
		return false;
	}

	digit = ch - '0';
	return true;
}

#ifndef ID_DEDICATED
static void Session_GenerateSaveFileName( idSessionLocal &session, idStr &saveName, saveType_t saveType ) {
	switch ( saveType ) {
		case ST_AUTO: {
			const char *mapName = session.mapSpawnData.serverInfo.GetString( "si_map" );
			const char *entityFilter = session.mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
			if ( entityFilter[0] != '\0' ) {
				saveName = va( "Autosave %s %s", mapName, entityFilter );
			} else {
				saveName = va( "Autosave %s", mapName );
			}
			break;
		}

		case ST_CHECKPOINT: {
			const int checkpointSlot = ( static_cast<unsigned int>( static_cast<unsigned char>( session.lastCheckPoint ) ) - 1 ) & 1;
			session.lastCheckPoint = checkpointSlot;
			saveName = va( "Checkpoint%d", checkpointSlot );
			break;
		}

		case ST_QUICK: {
			idStr currentQuickSave = idSessionLocal::com_lastQuicksave.GetString();
			if ( currentQuickSave.IsEmpty() ) {
				currentQuickSave = "Quicksave0";
			}

			int currentSlot = 0;
			const bool hasSlotSuffix = Session_GetTrailingDigit( currentQuickSave, currentSlot );
			const int quicksaveSlot = ( currentSlot + 1 ) & 3;

			if ( hasSlotSuffix ) {
				saveName = currentQuickSave.Left( currentQuickSave.Length() - 1 );
			} else {
				saveName = currentQuickSave;
			}
			if ( saveName.IsEmpty() ) {
				saveName = "Quicksave";
			}
			saveName += va( "%d", quicksaveSlot );
			idSessionLocal::com_lastQuicksave.SetString( saveName );
			break;
		}

		case ST_REGULAR:
		default:
			saveName = "SaveGame";
			break;
	}
}

static const char *Session_GetGeneratedSaveLabel( saveType_t saveType ) {
	switch ( saveType ) {
		case ST_AUTO:
			return SESSION_SAVE_DESC_AUTOSAVE_LABEL;
		case ST_CHECKPOINT:
			return SESSION_SAVE_DESC_CHECKPOINT_LABEL;
		case ST_QUICK:
		default:
			return SESSION_SAVE_DESC_QUICKSAVE_LABEL;
	}
}

static void Session_EscapeSaveDescription( idStr &description ) {
	description.Replace( "\\", "\\\\" );
	description.Replace( "\"", "\\\"" );
}
#endif

static bool Session_ResolveImageFilePath( const idStr &imagePath, idStr &resolvedPath ) {
	if ( imagePath.Length() <= 0 ) {
		return false;
	}

	idStr canonicalPath = imagePath;
	canonicalPath.BackSlashesToSlashes();

	idStr basePath = canonicalPath;
	idStr requestedExtension;
	basePath.ExtractFileExtension( requestedExtension );
	requestedExtension.ToLower();

	if ( requestedExtension.Length() > 0 ) {
		if ( Session_FileExistsInSearchPaths( canonicalPath.c_str() ) ) {
			resolvedPath = canonicalPath;
			return true;
		}
		basePath.StripFileExtension();
	}

	static const char *supportedExtensions[] = { "tga", "dds", "jpg", NULL };

	if ( requestedExtension.Length() > 0 ) {
		idStr requestedCandidate = basePath;
		requestedCandidate += ".";
		requestedCandidate += requestedExtension;
		if ( Session_FileExistsInSearchPaths( requestedCandidate.c_str() ) ) {
			resolvedPath = requestedCandidate;
			return true;
		}
	}

	for ( int i = 0; supportedExtensions[ i ] != NULL; i++ ) {
		if ( requestedExtension.Length() > 0 && requestedExtension == supportedExtensions[ i ] ) {
			continue;
		}

		idStr candidate = basePath;
		candidate += ".";
		candidate += supportedExtensions[ i ];
		if ( Session_FileExistsInSearchPaths( candidate.c_str() ) ) {
			resolvedPath = candidate;
			return true;
		}
	}

	return false;
}

static bool Session_ResolveSiblingImageFilePath( const idStr &resolvedBasePath, const char *suffix, idStr &resolvedPath ) {
	if ( resolvedBasePath.Length() <= 0 || suffix == NULL || suffix[ 0 ] == '\0' ) {
		return false;
	}

	idStr baseNoExt = resolvedBasePath;
	idStr preferredExtension;
	baseNoExt.ExtractFileExtension( preferredExtension );
	preferredExtension.ToLower();
	baseNoExt.StripFileExtension();
	baseNoExt += suffix;

	if ( preferredExtension.Length() > 0 ) {
		idStr preferredCandidate = baseNoExt;
		preferredCandidate += ".";
		preferredCandidate += preferredExtension;
		if ( Session_FileExistsInSearchPaths( preferredCandidate.c_str() ) ) {
			resolvedPath = preferredCandidate;
			return true;
		}
	}

	static const char *supportedExtensions[] = { "tga", "dds", "jpg", NULL };
	for ( int i = 0; supportedExtensions[ i ] != NULL; i++ ) {
		if ( preferredExtension.Length() > 0 && preferredExtension == supportedExtensions[ i ] ) {
			continue;
		}

		idStr candidate = baseNoExt;
		candidate += ".";
		candidate += supportedExtensions[ i ];
		if ( Session_FileExistsInSearchPaths( candidate.c_str() ) ) {
			resolvedPath = candidate;
			return true;
		}
	}

	return false;
}

static bool Session_LoadResolvedImageRGBA( const idStr &resolvedPath, byte *&pic, int &width, int &height ) {
	pic = NULL;
	width = 0;
	height = 0;

	R_LoadImage( resolvedPath.c_str(), &pic, &width, &height, NULL, false );
	return ( pic != NULL && width > 0 && height > 0 );
}

static byte *Session_CreateResampledImageRegion( const byte *src, int srcWidth, int srcHeight,
	int srcX, int srcY, int regionWidth, int regionHeight, int destWidth, int destHeight ) {
	if ( src == NULL || srcWidth <= 0 || srcHeight <= 0 || destWidth <= 0 || destHeight <= 0 ) {
		return NULL;
	}

	srcX = idMath::ClampInt( 0, srcWidth - 1, srcX );
	srcY = idMath::ClampInt( 0, srcHeight - 1, srcY );
	regionWidth = idMath::ClampInt( 1, srcWidth - srcX, regionWidth );
	regionHeight = idMath::ClampInt( 1, srcHeight - srcY, regionHeight );

	byte *cropped = (byte *)R_StaticAlloc( regionWidth * regionHeight * 4 );
	for ( int y = 0; y < regionHeight; y++ ) {
		const byte *srcRow = src + ( ( srcY + y ) * srcWidth + srcX ) * 4;
		byte *dstRow = cropped + y * regionWidth * 4;
		memcpy( dstRow, srcRow, regionWidth * 4 );
	}

	if ( regionWidth == destWidth && regionHeight == destHeight ) {
		return cropped;
	}

	byte *resampled = R_ResampleTexture( cropped, regionWidth, regionHeight, destWidth, destHeight );
	R_StaticFree( cropped );
	return resampled;
}

static void Session_BlitRGBA( byte *dest, int destWidth, int destHeight, int destX, int destY,
	const byte *src, int srcWidth, int srcHeight ) {
	if ( dest == NULL || src == NULL || destWidth <= 0 || destHeight <= 0 || srcWidth <= 0 || srcHeight <= 0 ) {
		return;
	}

	if ( destX < 0 || destY < 0 || destX + srcWidth > destWidth || destY + srcHeight > destHeight ) {
		return;
	}

	for ( int y = 0; y < srcHeight; y++ ) {
		byte *destRow = dest + ( ( destY + y ) * destWidth + destX ) * 4;
		const byte *srcRow = src + y * srcWidth * 4;
		memcpy( destRow, srcRow, srcWidth * 4 );
	}
}

static bool openQ4_IsSingleplayerGameType( void ) {
	const char *gameType = cvarSystem->GetCVarString( "si_gameType" );
	return !( gameType && gameType[ 0 ] && idStr::Icmp( gameType, "singleplayer" ) != 0 );
}

static idEntity *openQ4_FindSpawnedEntityByBaseClass( const char *className ) {
	if ( !gameEdit || !className || !className[ 0 ] ) {
		return NULL;
	}

	for ( idEntity *ent = gameEdit->GetFirstSpawnedEntity(); ent; ent = gameEdit->GetNextSpawnedEntity( ent ) ) {
		if ( gameEdit->EntityIsDerivedFrom( ent, className ) ) {
			return ent;
		}
	}

	return NULL;
}

#ifndef ID_DEDICATED
static void Session_IAmTheDuke_f( const idCmdArgs &args ) {
	(void)args;
	sessLocal.ToggleIAmTheDuke();
}
#endif

static void Session_ReplicateColumnIntoRect( byte *dest, int destWidth, int destHeight,
	int sourceX, int rectX, int rectY, int rectWidth, int rectHeight ) {
	if ( dest == NULL || destWidth <= 0 || destHeight <= 0 || rectWidth <= 0 || rectHeight <= 0 ) {
		return;
	}

	sourceX = idMath::ClampInt( 0, destWidth - 1, sourceX );
	rectX = idMath::ClampInt( 0, destWidth, rectX );
	rectY = idMath::ClampInt( 0, destHeight, rectY );
	rectWidth = idMath::ClampInt( 0, destWidth - rectX, rectWidth );
	rectHeight = idMath::ClampInt( 0, destHeight - rectY, rectHeight );

	for ( int y = 0; y < rectHeight; y++ ) {
		const byte *sourcePixel = dest + ( ( rectY + y ) * destWidth + sourceX ) * 4;
		byte *destPixel = dest + ( ( rectY + y ) * destWidth + rectX ) * 4;
		for ( int x = 0; x < rectWidth; x++, destPixel += 4 ) {
			destPixel[ 0 ] = sourcePixel[ 0 ];
			destPixel[ 1 ] = sourcePixel[ 1 ];
			destPixel[ 2 ] = sourcePixel[ 2 ];
			destPixel[ 3 ] = sourcePixel[ 3 ];
		}
	}
}

static void Session_ReplicateRowIntoRect( byte *dest, int destWidth, int destHeight,
	int sourceY, int rectX, int rectY, int rectWidth, int rectHeight ) {
	if ( dest == NULL || destWidth <= 0 || destHeight <= 0 || rectWidth <= 0 || rectHeight <= 0 ) {
		return;
	}

	sourceY = idMath::ClampInt( 0, destHeight - 1, sourceY );
	rectX = idMath::ClampInt( 0, destWidth, rectX );
	rectY = idMath::ClampInt( 0, destHeight, rectY );
	rectWidth = idMath::ClampInt( 0, destWidth - rectX, rectWidth );
	rectHeight = idMath::ClampInt( 0, destHeight - rectY, rectHeight );

	for ( int y = 0; y < rectHeight; y++ ) {
		byte *destRow = dest + ( ( rectY + y ) * destWidth + rectX ) * 4;
		const byte *sourceRow = dest + ( sourceY * destWidth + rectX ) * 4;
		memcpy( destRow, sourceRow, rectWidth * 4 );
	}
}

static bool Session_GetLoadingCanvasExpansion( float &windowAspect, bool &expandHorizontally, bool &expandVertically,
	int &viewportPixelWidth, int &viewportPixelHeight ) {
	windowAspect = static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( SCREEN_HEIGHT );
	expandHorizontally = false;
	expandVertically = false;
	viewportPixelWidth = 0;
	viewportPixelHeight = 0;

	if ( !cvarSystem->GetCVarBool( "ui_aspectCorrection" ) ) {
		return false;
	}

	float viewportWidth = static_cast<float>( engineWindowState.uiViewportWidth );
	float viewportHeight = static_cast<float>( engineWindowState.uiViewportHeight );
	if ( viewportWidth <= 0.0f || viewportHeight <= 0.0f ) {
		viewportWidth = static_cast<float>( engineWindowState.vidWidth );
		viewportHeight = static_cast<float>( engineWindowState.vidHeight );
	}

	if ( viewportWidth <= 0.0f || viewportHeight <= 0.0f ) {
		return false;
	}

	const float targetAspect = static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( SCREEN_HEIGHT );
	const float aspectEpsilon = 0.0001f;

	viewportPixelWidth = idMath::Ftoi( viewportWidth );
	viewportPixelHeight = idMath::Ftoi( viewportHeight );
	windowAspect = viewportWidth / viewportHeight;
	if ( windowAspect > targetAspect + aspectEpsilon ) {
		expandHorizontally = true;
	} else if ( windowAspect + aspectEpsilon < targetAspect ) {
		expandVertically = true;
	}

	return expandHorizontally || expandVertically;
}

/*
================
Expanded loading background

In a window that is not 4:3 the session widens the loading screen: it composes
the map's levelshot, and any _left/_right/_top/_bottom art beside it, into one
picture of the window's shape. The picture exists only in memory. The renderer
holds it as a scratch image whose name starts with '_', so the stock GUI's
implicit material and the retained screen's _retained/ material both find it by
name whatever their image options. The session keeps the pixels too, because a
video restart reallocates scratch images without their contents.

Nothing is written under fs_savepath or read back through the search paths, so
a pure lock has nothing to refuse and a pure server's clients see the wide
background as well: its sources are VFS reads that the lock already admits (the
loadscreen pack is client-only and allowed). Builds until 9 November 2026
published the picture as guis/assets/generated/loadscreens/<map>_<w>x<h>.tga;
this build never names those files (see FS_IsGeneratedLoadscreenPath).
================
*/
#define SESSION_LOADING_BACKGROUND_IMAGE	"_expandedLoadingBackground"

struct sessionLoadingBackground_t {
	// SESSION_LOADING_BACKGROUND_IMAGE_<w>x<h>, empty while none is held. The
	// size is part of the name because the retained interface keeps an image's
	// dimensions by its name, and a picture of another shape must not reuse them.
	idStr			imageName;
	idList<byte>	pixels;				// RGBA, top row first, exactly as uploaded
	int				width = 0;
	int				height = 0;
	int				restartCount = 0;	// renderSystem->GetVideoRestartCount() at the upload
};
static sessionLoadingBackground_t sessionLoadingBackground;

// Allocates the held image at the pixels' size and uploads them.
static bool Session_UploadLoadingBackground( void ) {
	sessionLoadingBackground_t &background = sessionLoadingBackground;
	idImageOpts options;
	options.width = background.width;
	options.height = background.height;
	options.format = FMT_RGBA8;
	options.numLevels = 1;
	options.isPersistant = true;
	idImage *image = renderSystem->CreateImage( background.imageName.c_str(), &options, TF_LINEAR );
	if ( image == NULL ) {
		return false;
	}
	int width = 0;
	int height = 0;
	renderSystem->GetImageSize( image, width, height );
	if ( width != background.width || height != background.height ||
		!renderSystem->UploadImage( background.imageName.c_str(), background.pixels.Ptr(), background.width, background.height ) ) {
		return false;
	}
	background.restartCount = renderSystem->GetVideoRestartCount();
	return true;
}

// A load that shows the stock levelshot keeps no picture. The held image shrinks
// to one black pixel, so a GUI that still names it draws nothing stale. During
// shutdown the renderer's own teardown owns the image; only the pixels go.
static void Session_ReleaseLoadingBackground( bool shrinkImage ) {
	sessionLoadingBackground_t &background = sessionLoadingBackground;
	if ( shrinkImage && background.imageName.Length() > 0 && renderSystem != NULL ) {
		static const byte black[4] = { 0, 0, 0, 255 };
		idImageOpts options;
		options.width = 1;
		options.height = 1;
		options.format = FMT_RGBA8;
		options.numLevels = 1;
		options.isPersistant = true;
		if ( renderSystem->CreateImage( background.imageName.c_str(), &options, TF_LINEAR ) != NULL ) {
			renderSystem->UploadImage( background.imageName.c_str(), black, 1, 1 );
		}
	}
	background.imageName.Clear();
	background.pixels.Clear();
	background.width = 0;
	background.height = 0;
	background.restartCount = 0;
}

// Each session frame, before any GUI draws: a video restart reallocated the held
// image empty, so put its pixels back. A loading screen can outlive one, as the
// retained screen held over a multiplayer join does.
static void Session_RestoreLoadingBackground( void ) {
	sessionLoadingBackground_t &background = sessionLoadingBackground;
	if ( background.pixels.Num() == 0 || renderSystem == NULL ||
		renderSystem->GetVideoRestartCount() == background.restartCount ) {
		return;
	}
	if ( !Session_UploadLoadingBackground() ) {
		common->Warning( "Could not restore expanded loading background '%s' after a video restart",
			background.imageName.c_str() );
		Session_ReleaseLoadingBackground( true );
		return;
	}
	common->DPrintf( "Expanded loading background '%s' restored after a video restart\n", background.imageName.c_str() );
}

static bool Session_PrepareExpandedLoadingBackground( const idStr &backgroundPath, idStr &imageName ) {
	float windowAspect = 0.0f;
	bool expandHorizontally = false;
	bool expandVertically = false;
	int viewportWidth = 0;
	int viewportHeight = 0;
	if ( !Session_GetLoadingCanvasExpansion( windowAspect, expandHorizontally, expandVertically, viewportWidth, viewportHeight ) ||
		renderSystem == NULL || !renderSystem->IsOpenGLRunning() ) {
		return false;
	}

	idStr resolvedCenterPath;
	if ( !Session_ResolveImageFilePath( backgroundPath, resolvedCenterPath ) ) {
		return false;
	}

	idStr resolvedLeftPath;
	idStr resolvedRightPath;
	idStr resolvedTopPath;
	idStr resolvedBottomPath;

	bool hasLeft = false;
	bool hasRight = false;
	bool hasTop = false;
	bool hasBottom = false;
	if ( expandHorizontally ) {
		hasLeft = Session_ResolveSiblingImageFilePath( resolvedCenterPath, "_left", resolvedLeftPath );
		hasRight = Session_ResolveSiblingImageFilePath( resolvedCenterPath, "_right", resolvedRightPath );
	}
	if ( expandVertically ) {
		hasTop = Session_ResolveSiblingImageFilePath( resolvedCenterPath, "_top", resolvedTopPath );
		hasBottom = Session_ResolveSiblingImageFilePath( resolvedCenterPath, "_bottom", resolvedBottomPath );
	}

	byte *centerPic = NULL;
	int centerWidth = 0;
	int centerHeight = 0;
	if ( !Session_LoadResolvedImageRGBA( resolvedCenterPath, centerPic, centerWidth, centerHeight ) ) {
		return false;
	}

	byte *leftPic = NULL;
	byte *rightPic = NULL;
	byte *topPic = NULL;
	byte *bottomPic = NULL;
	int leftWidth = 0, leftHeight = 0;
	int rightWidth = 0, rightHeight = 0;
	int topWidth = 0, topHeight = 0;
	int bottomWidth = 0, bottomHeight = 0;

	if ( hasLeft && !Session_LoadResolvedImageRGBA( resolvedLeftPath, leftPic, leftWidth, leftHeight ) ) {
		hasLeft = false;
	}
	if ( hasRight && !Session_LoadResolvedImageRGBA( resolvedRightPath, rightPic, rightWidth, rightHeight ) ) {
		hasRight = false;
	}
	if ( hasTop && !Session_LoadResolvedImageRGBA( resolvedTopPath, topPic, topWidth, topHeight ) ) {
		hasTop = false;
	}
	if ( hasBottom && !Session_LoadResolvedImageRGBA( resolvedBottomPath, bottomPic, bottomWidth, bottomHeight ) ) {
		hasBottom = false;
	}

	// Levelshots are authored as square textures, but the stock loading GUI first stretches
	// them into the 4:3 virtual canvas and only then uniformly scales that canvas to the
	// current screen. Compose the expanded background in that same display space.
	const int centerDisplayHeight = centerHeight;
	const int centerDisplayWidth = Max( 1, idMath::Ftoi( centerDisplayHeight * ( static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( SCREEN_HEIGHT ) ) + 0.5f ) );

	int outputWidth = centerDisplayWidth;
	int outputHeight = centerDisplayHeight;
	int centerX = 0;
	int centerY = 0;

	if ( expandHorizontally ) {
		outputWidth = Max( centerDisplayWidth, idMath::Ftoi( windowAspect * centerDisplayHeight + 0.5f ) );
		centerX = ( outputWidth - centerDisplayWidth ) / 2;
	} else {
		outputHeight = Max( centerDisplayHeight, idMath::Ftoi( centerDisplayWidth / windowAspect + 0.5f ) );
		centerY = ( outputHeight - centerDisplayHeight ) / 2;
	}

	idTempArray<byte> composite( outputWidth * outputHeight * 4 );
	memset( composite.Ptr(), 0, outputWidth * outputHeight * 4 );

	byte *centerResampled = Session_CreateResampledImageRegion( centerPic, centerWidth, centerHeight, 0, 0, centerWidth, centerHeight, centerDisplayWidth, centerDisplayHeight );
	if ( centerResampled == NULL ) {
		R_StaticFree( centerPic );
		if ( leftPic ) {
			R_StaticFree( leftPic );
		}
		if ( rightPic ) {
			R_StaticFree( rightPic );
		}
		if ( topPic ) {
			R_StaticFree( topPic );
		}
		if ( bottomPic ) {
			R_StaticFree( bottomPic );
		}
		return false;
	}

	Session_BlitRGBA( composite.Ptr(), outputWidth, outputHeight, centerX, centerY, centerResampled, centerDisplayWidth, centerDisplayHeight );
	R_StaticFree( centerResampled );

	if ( expandHorizontally ) {
		const int leftWidthPixels = centerX;
		const int rightWidthPixels = outputWidth - centerX - centerDisplayWidth;

		if ( leftWidthPixels > 0 ) {
			Session_ReplicateColumnIntoRect( composite.Ptr(), outputWidth, outputHeight, centerX, 0, 0, leftWidthPixels, outputHeight );
			if ( hasLeft && leftPic != NULL ) {
				const int cropWidth = Max( 1, idMath::Ftoi( leftWidth * ( static_cast<float>( leftWidthPixels ) / static_cast<float>( centerDisplayWidth ) ) + 0.5f ) );
				byte *leftResampled = Session_CreateResampledImageRegion( leftPic, leftWidth, leftHeight,
					Max( 0, leftWidth - cropWidth ), 0, cropWidth, leftHeight, leftWidthPixels, outputHeight );
				if ( leftResampled != NULL ) {
					Session_BlitRGBA( composite.Ptr(), outputWidth, outputHeight, 0, 0, leftResampled, leftWidthPixels, outputHeight );
					R_StaticFree( leftResampled );
				}
			}
		}

		if ( rightWidthPixels > 0 ) {
			Session_ReplicateColumnIntoRect( composite.Ptr(), outputWidth, outputHeight, centerX + centerDisplayWidth - 1,
				centerX + centerDisplayWidth, 0, rightWidthPixels, outputHeight );
			if ( hasRight && rightPic != NULL ) {
				const int cropWidth = Max( 1, idMath::Ftoi( rightWidth * ( static_cast<float>( rightWidthPixels ) / static_cast<float>( centerDisplayWidth ) ) + 0.5f ) );
				byte *rightResampled = Session_CreateResampledImageRegion( rightPic, rightWidth, rightHeight,
					0, 0, cropWidth, rightHeight, rightWidthPixels, outputHeight );
				if ( rightResampled != NULL ) {
					Session_BlitRGBA( composite.Ptr(), outputWidth, outputHeight, centerX + centerDisplayWidth, 0,
						rightResampled, rightWidthPixels, outputHeight );
					R_StaticFree( rightResampled );
				}
			}
		}
	} else {
		const int topHeightPixels = centerY;
		const int bottomHeightPixels = outputHeight - centerY - centerDisplayHeight;

		if ( topHeightPixels > 0 ) {
			Session_ReplicateRowIntoRect( composite.Ptr(), outputWidth, outputHeight, centerY, 0, 0, outputWidth, topHeightPixels );
			if ( hasTop && topPic != NULL ) {
				const int cropHeight = Max( 1, idMath::Ftoi( topHeight * ( static_cast<float>( topHeightPixels ) / static_cast<float>( centerDisplayHeight ) ) + 0.5f ) );
				byte *topResampled = Session_CreateResampledImageRegion( topPic, topWidth, topHeight,
					0, Max( 0, topHeight - cropHeight ), topWidth, cropHeight, outputWidth, topHeightPixels );
				if ( topResampled != NULL ) {
					Session_BlitRGBA( composite.Ptr(), outputWidth, outputHeight, 0, 0, topResampled, outputWidth, topHeightPixels );
					R_StaticFree( topResampled );
				}
			}
		}

		if ( bottomHeightPixels > 0 ) {
			Session_ReplicateRowIntoRect( composite.Ptr(), outputWidth, outputHeight, centerY + centerDisplayHeight - 1,
				0, centerY + centerDisplayHeight, outputWidth, bottomHeightPixels );
			if ( hasBottom && bottomPic != NULL ) {
				const int cropHeight = Max( 1, idMath::Ftoi( bottomHeight * ( static_cast<float>( bottomHeightPixels ) / static_cast<float>( centerDisplayHeight ) ) + 0.5f ) );
				byte *bottomResampled = Session_CreateResampledImageRegion( bottomPic, bottomWidth, bottomHeight,
					0, 0, bottomWidth, cropHeight, outputWidth, bottomHeightPixels );
				if ( bottomResampled != NULL ) {
					Session_BlitRGBA( composite.Ptr(), outputWidth, outputHeight, 0, centerY + centerDisplayHeight,
						bottomResampled, outputWidth, bottomHeightPixels );
					R_StaticFree( bottomResampled );
				}
			}
		}
	}

	R_StaticFree( centerPic );
	if ( leftPic ) {
		R_StaticFree( leftPic );
	}
	if ( rightPic ) {
		R_StaticFree( rightPic );
	}
	if ( topPic ) {
		R_StaticFree( topPic );
	}
	if ( bottomPic ) {
		R_StaticFree( bottomPic );
	}

	idList<byte> pixels;
	pixels.SetNum( outputWidth * outputHeight * 4 );
	memcpy( pixels.Ptr(), composite.Ptr(), pixels.Num() );

	// The picture is composed at the levelshot's resolution and held without
	// mipmaps. Halve it, as a mip chain would, while it is at least twice the
	// window, so drawing it minifies by less than two and stays smooth, and
	// while it exceeds the device's texture size.
	const int maxTextureSize = renderSystem->GetGLConfig().maxTextureSize;
	while ( outputWidth >= 2 && outputHeight >= 2 &&
		( ( outputWidth >= 2 * viewportWidth && outputHeight >= 2 * viewportHeight ) ||
			( maxTextureSize > 0 && ( outputWidth > maxTextureSize || outputHeight > maxTextureSize ) ) ) ) {
		const int halfWidth = outputWidth / 2;
		const int halfHeight = outputHeight / 2;
		byte *halved = R_ResampleTexture( pixels.Ptr(), outputWidth, outputHeight, halfWidth, halfHeight );
		if ( halved == NULL ) {
			break;
		}
		pixels.SetNum( halfWidth * halfHeight * 4 );
		memcpy( pixels.Ptr(), halved, pixels.Num() );
		R_StaticFree( halved );
		outputWidth = halfWidth;
		outputHeight = halfHeight;
	}
	if ( maxTextureSize > 0 && ( outputWidth > maxTextureSize || outputHeight > maxTextureSize ) ) {
		common->DPrintf( "Expanded loading background for '%s' exceeds the texture size; using the source levelshot\n",
			backgroundPath.c_str() );
		return false;
	}

	sessionLoadingBackground_t &background = sessionLoadingBackground;
	const idStr name = va( SESSION_LOADING_BACKGROUND_IMAGE "_%dx%d", outputWidth, outputHeight );
	if ( background.imageName.Icmp( name ) != 0 ) {
		Session_ReleaseLoadingBackground( true );
	}
	background.imageName = name;
	background.pixels.Swap( pixels );
	background.width = outputWidth;
	background.height = outputHeight;

	bool uploaded = Session_UploadLoadingBackground();
	if ( !uploaded ) {
		common->Warning( "Could not upload expanded loading background '%s'; using the source levelshot", name.c_str() );
	} else {
		const idMaterial *material = declManager->FindMaterial( name.c_str() );
		if ( material == NULL || material->TestMaterialFlag( MF_DEFAULTED ) ) {
			common->DPrintf( "Expanded loading background '%s' has no usable material; using the source levelshot\n",
				name.c_str() );
			uploaded = false;
		}
	}
	if ( !uploaded ) {
		Session_ReleaseLoadingBackground( true );
		return false;
	}
	common->DPrintf( "Expanded loading background '%s' composed in memory from '%s'\n", name.c_str(), resolvedCenterPath.c_str() );
	imageName = name;
	return true;
}

void idSessionLocal::SetMainMenuBackgroundMontageGuiVars( void ) {
	static const char *menuBackgrounds[] = {
		"gfx/guis/mainmenu/level_mcc.dds",
		"gfx/guis/mainmenu/level_convoy1.dds",
		"gfx/guis/mainmenu/level_core1.dds",
		"gfx/guis/mainmenu/level_process1_first.dds",
		"gfx/guis/mainmenu/level_tram1.dds"
	};
	static const int numMenuBackgrounds = sizeof( menuBackgrounds ) / sizeof( menuBackgrounds[ 0 ] );
	static const char *menuBackgroundMask = "gfx/guis/mainmenu/level_edge_fade";
	static const char *fallbackBackground = "gfx/guis/loadscreens/generic";

	if ( guiMainMenu == NULL ) {
		return;
	}

	for ( int i = 0; i < numMenuBackgrounds; i++ ) {
		idStr resolvedPath;
		if ( !Session_ResolveImageFilePath( menuBackgrounds[ i ], resolvedPath ) ) {
			if ( !Session_ResolveImageFilePath( fallbackBackground, resolvedPath ) ) {
				resolvedPath = fallbackBackground;
			}
		}

		guiMainMenu->SetStateString( va( "menu_bg_%d", i + 1 ), resolvedPath.c_str() );

		idMaterial *material = const_cast<idMaterial *>( declManager->FindMaterial( resolvedPath.c_str() ) );
		if ( material != NULL ) {
			material->EnsureNotPurged();
			material->SetSort( SS_GUI );
		}
		renderSystem->PreloadImage( resolvedPath.c_str() );
		openQ4_UpdateInitialization();
	}

	idMaterial *maskMaterial = const_cast<idMaterial *>( declManager->FindMaterial( menuBackgroundMask ) );
	if ( maskMaterial != NULL ) {
		maskMaterial->EnsureNotPurged();
		maskMaterial->SetSort( SS_GUI );
	}

	guiMainMenu->SetStateInt( "menu_bg_count", numMenuBackgrounds );
}

void idSessionLocal::PrimeMainMenuGuiResources( void ) {
	static const char *fallbackLevelshot = "gfx/guis/loadscreens/generic";

	if ( guiMainMenu == NULL ) {
		return;
	}

	SetMainMenuBackgroundMontageGuiVars();
	guiMainMenu->SetStateString( "browser_levelshot", fallbackLevelshot );

	idMaterial *fallbackMaterial = const_cast<idMaterial *>( declManager->FindMaterial( fallbackLevelshot ) );
	if ( fallbackMaterial != NULL ) {
		fallbackMaterial->EnsureNotPurged();
		fallbackMaterial->SetSort( SS_GUI );
	}
	renderSystem->PreloadImage( fallbackLevelshot );

	// The GUI buffers these commands when it activates. Resolve them during
	// startup/level load so returning to the main menu never parses them late.
	declManager->FindSound( "main_menu" );
	declManager->FindSound( "main_menu_gameplay" );
	if ( guiRetainedLoad != NULL ) {
		UI_RetainedPrecacheImage( fallbackLevelshot );
	}
}

static void Session_DrawFallbackLoadingScreen() {
	if ( RetainedUI_DrawInitialization( common->GetLanguageDict()->GetString( "#str_104351" ) ) ) return;
	static const idVec4 loadingTextColor( 0.94f, 0.62f, 0.05f, 1.0f );

	const float virtualWidth = static_cast<float>( SCREEN_WIDTH );
	const float virtualHeight = static_cast<float>( SCREEN_HEIGHT );
	float splashX = 0.0f;
	float splashY = 0.0f;
	float splashW = virtualWidth;
	float splashH = virtualHeight;
	float correctedX = 0.0f;
	float correctedY = 0.0f;
	float correctedW = virtualWidth;
	float correctedH = virtualHeight;
	float textScaleX = 1.0f;
	float textScaleY = 1.0f;

	float viewportWidth = static_cast<float>( engineWindowState.uiViewportWidth );
	float viewportHeight = static_cast<float>( engineWindowState.uiViewportHeight );
	if ( viewportWidth <= 0.0f || viewportHeight <= 0.0f ) {
		viewportWidth = static_cast<float>( engineWindowState.vidWidth );
		viewportHeight = static_cast<float>( engineWindowState.vidHeight );
	}

	if ( viewportWidth > 0.0f && viewportHeight > 0.0f ) {
		const float scaleX = viewportWidth / virtualWidth;
		const float scaleY = viewportHeight / virtualHeight;
		const float uniformPhysicalScale = ( scaleX < scaleY ) ? scaleX : scaleY;
		const float drawWidth = virtualWidth * uniformPhysicalScale;
		const float drawHeight = virtualHeight * uniformPhysicalScale;
		const float virtualPerPhysicalX = virtualWidth / viewportWidth;
		const float virtualPerPhysicalY = virtualHeight / viewportHeight;

		textScaleX = uniformPhysicalScale * virtualPerPhysicalX;
		textScaleY = uniformPhysicalScale * virtualPerPhysicalY;
		correctedX = ( viewportWidth - drawWidth ) * 0.5f * virtualPerPhysicalX;
		correctedY = ( viewportHeight - drawHeight ) * 0.5f * virtualPerPhysicalY;
		correctedW = virtualWidth * textScaleX;
		correctedH = virtualHeight * textScaleY;
	}

	if ( cvarSystem->GetCVarBool( "ui_aspectCorrection" ) ) {
		splashX = correctedX;
		splashY = correctedY;
		splashW = correctedW;
		splashH = correctedH;
	}

	renderSystem->SetColor( idVec4( 24.0f / 255.0f, 26.0f / 255.0f, 8.0f / 255.0f, 1.0f ) );
	renderSystem->DrawStretchPic( 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
	renderSystem->FlushGui();

	const idMaterial *splashMaterial = declManager->FindMaterial( "gfx/splashScreen", false );
	if ( splashMaterial ) {
		renderSystem->SetColor( colorWhite );
		renderSystem->DrawStretchPic( splashX, splashY, splashW, splashH, 0, 0, 1, 1, splashMaterial );
	}

	renderSystem->SetColor( colorWhite );
}

static void Session_DrawLevelshotBounds() {
	if ( !com_showLevelshotBounds.GetBool() ) {
		return;
	}

	const float screenW = static_cast<float>( renderSystem->GetScreenWidth() );
	const float screenH = static_cast<float>( renderSystem->GetScreenHeight() );
	if ( screenW <= 0.0f || screenH <= 0.0f ) {
		return;
	}

	float guideX = 0.0f;
	float guideY = 0.0f;
	float guideW = screenW;
	float guideH = screenH;

	const float targetAspect = static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( SCREEN_HEIGHT );
	const float screenAspect = screenW / screenH;
	if ( screenAspect > targetAspect ) {
		guideW = screenH * targetAspect;
		guideX = ( screenW - guideW ) * 0.5f;
	} else if ( screenAspect < targetAspect ) {
		guideH = screenW / targetAspect;
		guideY = ( screenH - guideH ) * 0.5f;
	}

	const float minDimension = ( screenW < screenH ) ? screenW : screenH;
	const float lineThickness = Max( 1.0f, minDimension / 540.0f );
	const idMaterial *white = declManager->FindMaterial( "_white" );
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();

	renderSystem->SetUseUIViewportFor2D( false );
	renderSystem->SetColor4( 1.0f, 0.65f, 0.0f, 0.9f );
	renderSystem->DrawStretchPic( guideX, guideY, guideW, lineThickness, 0.0f, 0.0f, 1.0f, 1.0f, white );
	renderSystem->DrawStretchPic( guideX, guideY + guideH - lineThickness, guideW, lineThickness, 0.0f, 0.0f, 1.0f, 1.0f, white );
	renderSystem->DrawStretchPic( guideX, guideY, lineThickness, guideH, 0.0f, 0.0f, 1.0f, 1.0f, white );
	renderSystem->DrawStretchPic( guideX + guideW - lineThickness, guideY, lineThickness, guideH, 0.0f, 0.0f, 1.0f, 1.0f, white );
	renderSystem->SetColor( colorWhite );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

// A difficulty's localized name, as the retained screens show it: the names
// the difficulty pages give, Warlord the fifth (the Arena's NIGHTMARE is
// another ladder's).
const char *Session_SkillName( int skill ) {
	static const char *skills[] = { "#str_200014", "#str_200015", "#str_200016", "#str_200017", "#str_41117" };
	return common->GetLanguageDict()->GetString( skills[ idMath::ClampInt( 0, 4, skill ) ] );
}

// The current difficulty's name, as the retained pause and loading screens
// show it.
static const char *Session_GetSkillName( void ) {
	return Session_SkillName( cvarSystem->GetCVarInteger( "g_skill" ) );
}

// A play time as the retained screens show it: hours, minutes and seconds.
idStr Session_RetainedPlayTime( int seconds ) {
	seconds = Max( 0, seconds );
	return va( "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60 );
}

// Two parts of a line the retained screens show, joined as the language
// joins a list (#str_231533: in English the two around a middle dot);
// either alone when the other is empty.
idStr Session_RetainedList( const char *first, const char *second ) {
	if ( first == NULL || first[0] == '\0' ) {
		return second != NULL ? second : "";
	}
	if ( second == NULL || second[0] == '\0' ) {
		return first;
	}
	return va( common->GetLanguageDict()->GetString( "#str_231533" ), first, second );
}

static const char *Session_GetLongMPGameTypeName( const char *gametype ) {
	if ( !gametype || !gametype[ 0 ] ) {
		return "";
	}

	if ( !idStr::Icmp( gametype, "Tourney" ) ) {
		return common->GetLocalizedString( "#str_107676" );
	}
	if ( !idStr::Icmp( gametype, "Team DM" ) ) {
		return common->GetLocalizedString( "#str_107677" );
	}
	if ( !idStr::Icmp( gametype, "CTF" ) ) {
		return common->GetLocalizedString( "#str_107678" );
	}
	if ( !idStr::Icmp( gametype, "DM" ) ) {
		return common->GetLocalizedString( "#str_107679" );
	}
	if ( !idStr::Icmp( gametype, "One Flag CTF" ) ) {
		return common->GetLocalizedString( "#str_107680" );
	}
	if ( !idStr::Icmp( gametype, "Arena CTF" ) ) {
		return common->GetLocalizedString( "#str_107681" );
	}
	if ( !idStr::Icmp( gametype, "Arena One Flag CTF" ) ) {
		return common->GetLocalizedString( "#str_107682" );
	}
	if ( !idStr::Icmp( gametype, "DeadZone" ) ) {
		return common->GetLocalizedString( "#str_122001" );
	}
	// openQ4's own modes, by the names mp/GameTypes.cpp gives them.
	static const char *const openQ4Modes[][2] = {
		{ "Duel", "#str_41300" }, { "Clan Arena", "#str_41301" }, { "Freeze Tag", "#str_41302" }, { "Red Rover", "#str_41303" },
		{ "Overload", "#str_41304" }, { "Harvester", "#str_41305" }, { "Domination", "#str_41306" }, { "Attack Defend", "#str_41307" },
		{ "Horde", "#str_41308" }
	};
	for ( int i = 0; i < static_cast<int>( sizeof( openQ4Modes ) / sizeof( openQ4Modes[0] ) ); ++i ) {
		if ( !idStr::Icmp( gametype, openQ4Modes[i][0] ) ) {
			return common->GetLocalizedString( openQ4Modes[i][1] );
		}
	}

	return gametype;
}

static idStr Session_GetMPLoadLimitString( const idDict &serverInfo ) {
	const char *gameType = serverInfo.GetString( "si_gameType" );
	const bool useCaptureLimit =
		( !idStr::Icmp( gameType, "CTF" ) ) ||
		( !idStr::Icmp( gameType, "Arena CTF" ) ) ||
		( !idStr::Icmp( gameType, "One Flag CTF" ) ) ||
		( !idStr::Icmp( gameType, "Arena One Flag CTF" ) );

	const int limit = useCaptureLimit ? serverInfo.GetInt( "si_captureLimit" ) : serverInfo.GetInt( "si_fragLimit" );
	if ( limit <= 0 ) {
		return "";
	}

	const char *label = common->GetLocalizedString( useCaptureLimit ? "#str_107661" : "#str_107660" );
	return va( "%s %d", label, limit );
}

static bool Session_IsLoadingContinueKey( int key ) {
	if ( key <= 0 || key >= K_LAST_KEY ) {
		return false;
	}

	switch ( key ) {
		case K_COMMAND:
		case K_CAPSLOCK:
		case K_SCROLL:
		case K_POWER:
		case K_PRINT_SCR:
		case K_RIGHT_ALT:
			return false;
		default:
			return true;
	}
}

static bool Session_IsLoadingContinueChar( int ch ) {
	return ch >= K_SPACE;
}

/*
The stock single-player loading screens sound the end of the load and the
press that closes them: FinishedLoading plays load_screen_ready, and the
continue button's onAction plays load_screen_click, each as a "play" menu
command. The continue gate holds inside the map change and hands its events
to no GUI, so neither command ever runs, and the retained screen that stands
in for the stock ones has no scripts. The session plays both, for the two
stock screens that author them and for the retained screen. A map's own
loading GUI is left alone: what it authored is its own.
*/
static bool Session_LoadingScreenPlaysStockSounds( const idUserInterface *gui, bool retained ) {
	if ( gui == NULL ) {
		return false;
	}
	return retained || idStr::Icmp( gui->Name(), "guis/loading/generic.gui" ) == 0 ||
		idStr::Icmp( gui->Name(), "guis/loading/intro.gui" ) == 0;
}

// Plays in the world the session has playing, on the channel its play command
// and the retained menus use. Nothing plays while no world is (s_muteUnfocused).
static void Session_PlayLoadingScreenSound( const char *shader, bool log ) {
	idSoundWorld *world = soundSystem->GetPlayingSoundWorld();
	if ( world != NULL ) {
		world->PlayShaderDirectly( shader, 1 );
	}
	if ( log ) {
		const char *playing = world == NULL ? "none" : world == soundSystem->GetSoundWorldFromId( SOUNDWORLD_MENU ) ? "menu" :
			world == soundSystem->GetSoundWorldFromId( SOUNDWORLD_GAME ) ? "game" : "other";
		common->Printf( "Loading screen sound %s world=%s muted=%d\n", shader, playing, soundSystem->IsMuted() ? 1 : 0 );
	}
}

static bool Session_ShouldSilenceAudioWhenUnfocused() {
	// in a headset the desktop window is rarely focused
	if ( vrSystem != NULL && vrSystem->IsActive() ) {
		return false;
	}
#if defined( USE_SDL3 )
	return s_muteUnfocused.GetBool() && !Sys_SDL_IsGameWindowFocused();
#elif defined( _WIN32 )
	return s_muteUnfocused.GetBool() && !Sys_IsGameWindowFocused();
#else
	return false;
#endif
}

void RandomizeStack( void ) {
	// attempt to force uninitialized stack memory bugs
	int		bytes = 4000000;
	byte	*buf = (byte *)_alloca( bytes );

	int	fill = rand()&255;
	for ( int i = 0 ; i < bytes ; i++ ) {
		buf[i] = fill;
	}
}

/*
=================
Session_RescanSI_f
=================
*/
void Session_RescanSI_f( const idCmdArgs &args ) {
	sessLocal.mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	if ( game && idAsyncNetwork::server.IsActive() ) {
		game->SetServerInfo( sessLocal.mapSpawnData.serverInfo );
	}
}

/*
=================
Session_PublishSI_f

openQ4: publishes the named server info cvars and nothing else. rescanSI takes
every one, so a setting an operator had typed for the next map (si_map,
si_gameType, si_ruleset...) went live whenever the map database announced what
plays next. Names only, because the values (si_mapPick's ';' lists) would not
survive the command line.
=================
*/
void Session_PublishSI_f( const idCmdArgs &args ) {
	bool changed = false;
	for ( int i = 1; i < args.Argc(); i++ ) {
		const idCVar *cvar = cvarSystem->Find( args.Argv( i ) );
		if ( cvar == NULL || ( cvar->GetFlags() & CVAR_SERVERINFO ) == 0 ) {
			common->DWarning( "publishSI: %s is not a server info cvar", args.Argv( i ) );
			continue;
		}
		if ( idStr::Cmp( sessLocal.mapSpawnData.serverInfo.GetString( cvar->GetName() ), cvar->GetString() ) != 0 ) {
			sessLocal.mapSpawnData.serverInfo.Set( cvar->GetName(), cvar->GetString() );
			changed = true;
		}
	}
	if ( changed && game && idAsyncNetwork::server.IsActive() ) {
		game->SetServerInfo( sessLocal.mapSpawnData.serverInfo );
	}
}

#ifndef ID_DEDICATED
static bool Session_IsLightGridBakeMultiplayerMap( const idStr &mapName ) {
	return idStr::Icmpn( mapName.c_str(), "mp/", 3 ) == 0;
}

static void Session_NormalizeLightGridMapName( idStr &mapName ) {
	mapName.BackSlashesToSlashes();
	mapName.StripLeading( "maps/" );
	mapName.StripFileExtension();
}

static bool Session_LightGridMapListContains( const idList<idStr> &mapTargets, const idStr &mapName ) {
	for ( int i = 0; i < mapTargets.Num(); i++ ) {
		if ( mapTargets[ i ].Icmp( mapName ) == 0 ) {
			return true;
		}
	}

	return false;
}

static bool Session_LightGridMapExists( const idStr &mapName ) {
	idStr mapFile = "maps/";
	mapFile += mapName;
	mapFile.SetFileExtension( ".map" );
	return fileSystem->FindFile( mapFile, true ) != FIND_NO;
}

static void Session_AppendAllLightGridMaps( idList<idStr> &mapTargets ) {
	idList<idStr> singleplayerMaps;
	idList<idStr> multiplayerMaps;

	const int numMaps = fileSystem->GetNumMaps();
	for ( int i = 0; i < numMaps; i++ ) {
		const idDict *mapDecl = fileSystem->GetMapDecl( i );
		if ( mapDecl == NULL ) {
			continue;
		}

		idStr mapName = mapDecl->GetString( "path" );
		Session_NormalizeLightGridMapName( mapName );
		if ( mapName.Length() <= 0 ) {
			continue;
		}

		idList<idStr> &targetList = Session_IsLightGridBakeMultiplayerMap( mapName ) ? multiplayerMaps : singleplayerMaps;
		if ( !Session_LightGridMapListContains( targetList, mapName ) ) {
			targetList.Append( mapName );
		}
	}

	for ( int i = 0; i < singleplayerMaps.Num(); i++ ) {
		mapTargets.Append( singleplayerMaps[ i ] );
	}
	for ( int i = 0; i < multiplayerMaps.Num(); i++ ) {
		mapTargets.Append( multiplayerMaps[ i ] );
	}
}

static void Session_AppendAllMultiplayerLightGridMaps( idList<idStr> &mapTargets ) {
	idList<idStr> multiplayerMaps;

	const int numMaps = fileSystem->GetNumMaps();
	for ( int i = 0; i < numMaps; i++ ) {
		const idDict *mapDecl = fileSystem->GetMapDecl( i );
		if ( mapDecl == NULL ) {
			continue;
		}

		idStr mapName = mapDecl->GetString( "path" );
		Session_NormalizeLightGridMapName( mapName );
		if ( mapName.Length() <= 0 || !Session_IsLightGridBakeMultiplayerMap( mapName ) ) {
			continue;
		}

		if ( !Session_LightGridMapListContains( multiplayerMaps, mapName ) ) {
			multiplayerMaps.Append( mapName );
		}
	}

	for ( int i = 0; i < multiplayerMaps.Num(); i++ ) {
		mapTargets.Append( multiplayerMaps[ i ] );
	}
}

static void Session_BuildLightGridOutputPaths( const idStr &mapName, idStr &lightGridPath, idStr &atlasDir, idStr *packPath = NULL ) {
	lightGridPath = "maps/";
	lightGridPath += mapName;
	lightGridPath.SetFileExtension( ".lightgrid" );

	atlasDir = "env/maps/";
	atlasDir += mapName;

	if ( packPath != NULL ) {
		*packPath = "maps/";
		*packPath += mapName;
		packPath->SetFileExtension( ".lightgridpack" );
	}
}

static bool Session_IsLightGridAtlasArtifact( const idStr &relativePath ) {
	idStr fileName = relativePath;
	fileName.StripPath();
	if ( fileName.Icmpn( "area", 4 ) != 0 ) {
		return false;
	}
	return idStr::FindText( fileName.c_str(), "_lightgrid_amb" ) >= 0 ||
		idStr::FindText( fileName.c_str(), "_lightgrid_vis" ) >= 0 ||
		idStr::FindText( fileName.c_str(), "_lightgrid_pos" ) >= 0;
}

static void Session_RemoveLightGridAtlasArtifacts( const idStr &atlasDir, const char *extension ) {
	idFileList *fileList = fileSystem->ListFiles( atlasDir.c_str(), extension, true, true );
	if ( fileList == NULL ) {
		return;
	}

	for ( int i = 0; i < fileList->GetNumFiles(); i++ ) {
		idStr relativePath = fileList->GetFile( i );
		if ( !Session_IsLightGridAtlasArtifact( relativePath ) ) {
			continue;
		}

		fileSystem->RemoveFile( relativePath.c_str() );
	}

	fileSystem->FreeFileList( fileList );
}

static void Session_RemoveLightGridBakeOutputsForMap( const idStr &mapName ) {
	idStr lightGridPath;
	idStr atlasDir;
	idStr packPath;
	Session_BuildLightGridOutputPaths( mapName, lightGridPath, atlasDir, &packPath );

	fileSystem->RemoveFile( lightGridPath.c_str() );
	fileSystem->RemoveFile( va( "%s.prev", lightGridPath.c_str() ) );
	fileSystem->RemoveFile( va( "%s.baking", lightGridPath.c_str() ) );
	fileSystem->RemoveFile( packPath.c_str() );
	fileSystem->RemoveFile( va( "%s.prev", packPath.c_str() ) );
	fileSystem->RemoveFile( va( "%s.baking", packPath.c_str() ) );
	Session_RemoveLightGridAtlasArtifacts( atlasDir, ".tga" );
	Session_RemoveLightGridAtlasArtifacts( atlasDir, ".prev" );
}

static bool Session_CurrentLightGridOutputsComplete( const lightGridBakeOptions_t &options, idStr &mapName, int &requiredAtlasCount ) {
	requiredAtlasCount = 0;

	// caller-buffer out-params: idStr/idList must not resize across the
	// renderer-module ABI
	char bakeMapName[ MAX_OSPATH ];
	static const int MAX_BAKE_AREAS = 4096;
	int validAreaIndices[ MAX_BAKE_AREAS ];
	int numValidAreaIndices = 0;
	if ( !renderSystem->GetCurrentLightGridBakeInfo( options, bakeMapName, sizeof( bakeMapName ), validAreaIndices, MAX_BAKE_AREAS, numValidAreaIndices ) ) {
		return false;
	}
	if ( numValidAreaIndices > MAX_BAKE_AREAS ) {
		// more areas than the buffer holds: report incomplete so the bake
		// re-runs rather than trusting a truncated completeness check
		common->Warning( "Session_CurrentLightGridOutputsComplete: %d bake areas exceed the %d-entry buffer", numValidAreaIndices, MAX_BAKE_AREAS );
		return false;
	}
	mapName = bakeMapName;
	Session_NormalizeLightGridMapName( mapName );
	if ( mapName.Length() <= 0 ) {
		return false;
	}
	requiredAtlasCount = numValidAreaIndices;

	idStr lightGridPath;
	idStr atlasDir;
	idStr packPath;
	Session_BuildLightGridOutputPaths( mapName, lightGridPath, atlasDir, &packPath );
	if ( fileSystem->FindFile( packPath.c_str(), true ) != FIND_NO && renderSystem->LightGridPackFileMatchesBakeOptions( packPath.c_str(), options ) ) {
		return true;
	}
	if ( fileSystem->FindFile( lightGridPath.c_str(), true ) == FIND_NO ) {
		return false;
	}
	if ( !renderSystem->LightGridFileMatchesBakeOptions( lightGridPath.c_str(), options ) ) {
		return false;
	}

	for ( int i = 0; i < numValidAreaIndices; i++ ) {
		const int areaIndex = validAreaIndices[ i ];

		idStr atlasPath = va( "%s/area%i_lightgrid_amb.tga", atlasDir.c_str(), areaIndex );
		if ( fileSystem->FindFile( atlasPath.c_str(), true ) == FIND_NO ) {
			return false;
		}
		idStr visibilityPath = va( "%s/area%i_lightgrid_vis.tga", atlasDir.c_str(), areaIndex );
		if ( fileSystem->FindFile( visibilityPath.c_str(), true ) == FIND_NO ) {
			return false;
		}
		idStr probePath = va( "%s/area%i_lightgrid_pos.tga", atlasDir.c_str(), areaIndex );
		if ( fileSystem->FindFile( probePath.c_str(), true ) == FIND_NO ) {
			return false;
		}
	}

	return true;
}

static void Session_PrintLightGridBakeUsage() {
	common->Printf( "usage: bakeLightGrids [all | all-mp | <map> ...] [force] [-quit] [limit<num>] [bounce<num>] [size<num>] [blends<num>] [samples<num>] [separateAreas] [grid ( x y z )]\n" );
	common->Printf( "If no map names are given, the currently loaded map is baked.\n" );
	common->Printf( "Without 'force', maps whose .lightgridpack output or required .lightgrid metadata plus area atlas files already exist are skipped.\n" );
	common->Printf( "When map names, 'all', or 'all-mp' are given, openQ4 loads each map automatically, prints live progress to the console/log, and writes .lightgridpack plus loose .lightgrid/TGA fallback outputs to fs_savepath.\n" );
	common->Printf( "'separateAreas' rebuilds one portal-area probe layout at a time and streams .lightgrid metadata during the bake to reduce peak CPU memory usage.\n" );
	common->Printf( "Multiplayer targets are cheat-protected; enable cheats first with 'sv_cheats 1' or 'net_allowCheats 1'.\n" );
	common->Printf( "This bake is diffuse-only and LDR. It does not output the BFG EXR/PBR light-grid data path.\n" );
}

static bool Session_ParseLightGridBakeArgs( const idCmdArgs &args, lightGridBakeOptions_t &options,
	idList<idStr> &mapTargets, bool &bakeAll, bool &bakeAllMultiplayer, bool &forceBake, bool &autoQuit, int &resumeIndex, bool &helpRequested, bool &requestedTargets ) {
	renderSystem->GetDefaultLightGridBakeOptions( options );
	bakeAll = false;
	bakeAllMultiplayer = false;
	forceBake = false;
	autoQuit = false;
	resumeIndex = 0;
	helpRequested = false;
	requestedTargets = false;
	mapTargets.Clear();

	for ( int i = 1; i < args.Argc(); i++ ) {
		idStr rawToken = args.Argv( i );
		idStr option = rawToken;
		option.StripLeading( "-" );

		if ( option.Icmp( "h" ) == 0 || option.Icmp( "help" ) == 0 ) {
			helpRequested = true;
			return true;
		}

		if ( option.Icmp( "all" ) == 0 ) {
			bakeAll = true;
			requestedTargets = true;
			continue;
		}
		if ( option.Icmp( "all-mp" ) == 0 || option.Icmp( "allmp" ) == 0 ) {
			bakeAllMultiplayer = true;
			requestedTargets = true;
			continue;
		}
		if ( option.Icmp( "force" ) == 0 ) {
			forceBake = true;
			continue;
		}

		if ( option.Icmp( "quit" ) == 0 || option.Icmp( "autoquit" ) == 0 ) {
			autoQuit = true;
			continue;
		}
		if ( option.Icmp( "separateAreas" ) == 0 || option.Icmp( "separate" ) == 0 || option.Icmp( "streamAreas" ) == 0 ) {
			options.separateAreas = true;
			continue;
		}

		if ( option.IcmpPrefix( "resumeIndex" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "resumeIndex" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			resumeIndex = Max( 0, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "limit" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "limit" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			options.maxProbes = idMath::ClampInt( 1, 16384, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "bounce" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "bounce" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			options.bounces = Max( 1, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "size" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "size" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			options.captureSize = idMath::ClampInt( 16, 1024, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "blends" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "blends" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			options.blends = idMath::ClampInt( 1, 32, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "samples" ) == 0 ) {
			idStr value = option;
			value.StripLeading( "samples" );
			if ( value.Length() <= 0 ) {
				if ( i + 1 >= args.Argc() ) {
					common->Printf( "bakeLightGrids: missing value for %s\n", rawToken.c_str() );
					return false;
				}
				value = args.Argv( ++i );
			}
			options.samples = idMath::ClampInt( 1, 4096, atoi( value.c_str() ) );
			continue;
		}

		if ( option.IcmpPrefix( "grid" ) == 0 ) {
			if ( i + 5 < args.Argc() && idStr::Icmp( args.Argv( i + 1 ), "(" ) == 0 && idStr::Icmp( args.Argv( i + 5 ), ")" ) == 0 ) {
				options.gridSize.x = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 2 ) ) ) );
				options.gridSize.y = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 3 ) ) ) );
				options.gridSize.z = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 4 ) ) ) );
				i += 5;
				continue;
			}
			if ( i + 3 < args.Argc() ) {
				options.gridSize.x = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 1 ) ) ) );
				options.gridSize.y = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 2 ) ) ) );
				options.gridSize.z = Max( 1.0f, static_cast<float>( atof( args.Argv( i + 3 ) ) ) );
				i += 3;
				continue;
			}

			common->Printf( "bakeLightGrids: expected 'grid x y z' or 'grid ( x y z )'\n" );
			return false;
		}

		if ( rawToken.Length() > 0 && rawToken[ 0 ] == '-' ) {
			common->Printf( "bakeLightGrids: unknown option '%s'\n", rawToken.c_str() );
			return false;
		}

		idStr mapName = rawToken;
		Session_NormalizeLightGridMapName( mapName );
		if ( mapName.Length() > 0 && !Session_LightGridMapListContains( mapTargets, mapName ) ) {
			requestedTargets = true;
			mapTargets.Append( mapName );
		}
	}

	if ( bakeAll && bakeAllMultiplayer ) {
		common->Printf( "bakeLightGrids: ignoring 'all-mp' because 'all' was requested\n" );
		bakeAllMultiplayer = false;
	}

	if ( bakeAll || bakeAllMultiplayer ) {
		if ( mapTargets.Num() > 0 ) {
			common->Printf( "bakeLightGrids: ignoring explicit map names because '%s' was requested\n", bakeAll ? "all" : "all-mp" );
		}
		mapTargets.Clear();
		if ( bakeAll ) {
			Session_AppendAllLightGridMaps( mapTargets );
		} else {
			Session_AppendAllMultiplayerLightGridMaps( mapTargets );
		}
	} else {
		idList<idStr> validatedTargets;
		for ( int i = 0; i < mapTargets.Num(); i++ ) {
			if ( !Session_LightGridMapExists( mapTargets[ i ] ) ) {
				common->Printf( "bakeLightGrids: skipping missing map '%s'\n", mapTargets[ i ].c_str() );
				continue;
			}
			validatedTargets.Append( mapTargets[ i ] );
		}
		mapTargets = validatedTargets;
	}

	return true;
}

static void Session_BuildLightGridBakeResumeArgs( const lightGridBakeOptions_t &options, const idList<idStr> &mapTargets,
	bool bakeAll, bool bakeAllMultiplayer, bool forceBake, bool autoQuit, int resumeIndex, idCmdArgs &reloadArgs ) {
	reloadArgs.AppendArg( "openq4_resumeBakeLightGrids" );

	if ( bakeAll ) {
		reloadArgs.AppendArg( "all" );
	} else if ( bakeAllMultiplayer ) {
		reloadArgs.AppendArg( "all-mp" );
	} else {
		for ( int i = 0; i < mapTargets.Num(); i++ ) {
			reloadArgs.AppendArg( mapTargets[ i ].c_str() );
		}
	}

	if ( forceBake ) {
		reloadArgs.AppendArg( "force" );
	}

	if ( autoQuit ) {
		reloadArgs.AppendArg( "-quit" );
	}

	reloadArgs.AppendArg( "-limit" );
	reloadArgs.AppendArg( va( "%i", options.maxProbes ) );
	reloadArgs.AppendArg( "-bounce" );
	reloadArgs.AppendArg( va( "%i", options.bounces ) );
	reloadArgs.AppendArg( "-size" );
	reloadArgs.AppendArg( va( "%i", options.captureSize ) );
	reloadArgs.AppendArg( "-blends" );
	reloadArgs.AppendArg( va( "%i", options.blends ) );
	reloadArgs.AppendArg( "-samples" );
	reloadArgs.AppendArg( va( "%i", options.samples ) );
	reloadArgs.AppendArg( "-grid" );
	reloadArgs.AppendArg( va( "%.3f", options.gridSize.x ) );
	reloadArgs.AppendArg( va( "%.3f", options.gridSize.y ) );
	reloadArgs.AppendArg( va( "%.3f", options.gridSize.z ) );
	reloadArgs.AppendArg( "-resumeIndex" );
	reloadArgs.AppendArg( va( "%i", resumeIndex ) );
}

static void Session_ReloadLightGridBakeBatch( const lightGridBakeOptions_t &options, const idList<idStr> &mapTargets,
	bool bakeAll, bool bakeAllMultiplayer, bool forceBake, bool autoQuit, int resumeIndex, bool useMultiplayerModule ) {
	cvarSystem->SetCVarString( "si_gameType", useMultiplayerModule ? "DM" : "singleplayer" );
	cvarSystem->SetCVarString( "com_nextGameModule", useMultiplayerModule ? "game_mp" : "game_sp" );

	idCmdArgs reloadArgs;
	Session_BuildLightGridBakeResumeArgs( options, mapTargets, bakeAll, bakeAllMultiplayer, forceBake, autoQuit, resumeIndex, reloadArgs );

	common->Printf(
		"bakeLightGrids: reloading engine into %s to continue at map %i of %i\n",
		useMultiplayerModule ? "game_mp" : "game_sp",
		resumeIndex + 1,
		mapTargets.Num() );
	cmdSystem->SetupReloadGameModule( reloadArgs );
}

static bool Session_WaitForLightGridBakeView( const idStr &mapName ) {
	const int startMsec = Sys_Milliseconds();
	const int maxWaitMsec = 10000;
	const int maxFrames = 240;

	for ( int frame = 0; frame < maxFrames && Sys_Milliseconds() - startMsec < maxWaitMsec; frame++ ) {
		if ( renderSystem->HasPrimaryRenderView() ) {
			if ( frame > 0 ) {
				common->Printf( "bakeLightGrids: render view ready for %s after %i warm-up frame(s)\n", mapName.c_str(), frame );
			}
			return true;
		}

		common->GUIFrame( false, true );
	}

	common->Printf( "bakeLightGrids: timed out waiting for render view after loading '%s'\n", mapName.c_str() );
	return renderSystem->HasPrimaryRenderView();
}

static bool Session_LoadLightGridBakeMap( const idStr &mapName ) {
	sessLocal.Stop();

	if ( Session_IsLightGridBakeMultiplayerMap( mapName ) ) {
		if ( cvarSystem->GetCVarInteger( "net_serverDedicated" ) != 0 ) {
			common->Printf( "bakeLightGrids: forcing net_serverDedicated 0 so multiplayer maps can render during baking\n" );
			cvarSystem->SetCVarInteger( "net_serverDedicated", 0 );
		}

		cvarSystem->SetCVarString( "si_gameType", "DM" );
		cvarSystem->SetCVarString( "si_map", mapName.c_str() );

		idCmdArgs spawnArgs;
		spawnArgs.AppendArg( "spawnServer" );
		spawnArgs.AppendArg( mapName.c_str() );
		cmdSystem->BufferCommandArgs( CMD_EXEC_NOW, spawnArgs );
	} else {
		cvarSystem->SetCVarString( "si_gameType", "singleplayer" );
		cvarSystem->SetCVarString( "si_map", mapName.c_str() );
		sessLocal.StartNewGame( mapName.c_str(), true );
	}

	if ( !sessLocal.mapSpawned ) {
		common->Printf( "bakeLightGrids: failed to load map '%s'\n", mapName.c_str() );
		return false;
	}

	return Session_WaitForLightGridBakeView( mapName );
}

static bool Session_CanBakeLightGridMap( const idStr &mapName ) {
	if ( !Session_IsLightGridBakeMultiplayerMap( mapName ) || idAsyncNetwork::AreCheatsEnabled() ) {
		return true;
	}

	common->Printf(
		"bakeLightGrids: multiplayer target '%s' is cheat-protected. Set sv_cheats 1 or net_allowCheats 1 before baking.\n",
		mapName.c_str() );
	return false;
}

static bool Session_BakeLightGridCurrentMap( const lightGridBakeOptions_t &options, bool forceBake, bool *wasSkipped = NULL ) {
	if ( wasSkipped != NULL ) {
		*wasSkipped = false;
	}

	if ( sessLocal.IsMultiplayer() && !idAsyncNetwork::AreCheatsEnabled() ) {
		common->Printf( "bakeLightGrids: the current multiplayer map is cheat-protected. Set sv_cheats 1 or net_allowCheats 1 before baking.\n" );
		return false;
	}

	if ( sessLocal.mapSpawned && !renderSystem->HasPrimaryRenderView() ) {
		idStr waitMapName = cvarSystem->GetCVarString( "si_map" );
		if ( !Session_WaitForLightGridBakeView( waitMapName ) ) {
			return false;
		}
	}

	idStr mapName;
	int requiredAtlasCount = 0;
	const bool outputsComplete = Session_CurrentLightGridOutputsComplete( options, mapName, requiredAtlasCount );
	if ( outputsComplete ) {
		if ( forceBake ) {
			common->Printf( "bakeLightGrids: force requested; cleaning existing outputs for %s\n", mapName.c_str() );
			Session_RemoveLightGridBakeOutputsForMap( mapName );
		} else {
			common->Printf( "bakeLightGrids: skipping %s because packed or loose light-grid outputs already exist for %i baked area(s)\n", mapName.c_str(), requiredAtlasCount );
			if ( wasSkipped != NULL ) {
				*wasSkipped = true;
			}
			return true;
		}
	} else if ( forceBake && mapName.Length() > 0 ) {
		common->Printf( "bakeLightGrids: force requested; removing any stale outputs for %s before baking\n", mapName.c_str() );
		Session_RemoveLightGridBakeOutputsForMap( mapName );
	}

	// Console-loaded SP maps need not update the archived multiplayer si_map.
	// Label the bake with the same active-world identity used for its outputs.
	return renderSystem->BakeCurrentLightGrids( options, mapName.IsEmpty() ? NULL : mapName.c_str() );
}

static void Session_RunLightGridBake( const idCmdArgs &args ) {
	lightGridBakeOptions_t options;
	idList<idStr> mapTargets;
	bool bakeAll = false;
	bool bakeAllMultiplayer = false;
	bool forceBake = false;
	bool autoQuit = false;
	int resumeIndex = 0;
	bool helpRequested = false;
	bool requestedTargets = false;

	if ( !Session_ParseLightGridBakeArgs( args, options, mapTargets, bakeAll, bakeAllMultiplayer, forceBake, autoQuit, resumeIndex, helpRequested, requestedTargets ) ) {
		Session_PrintLightGridBakeUsage();
		return;
	}

	if ( helpRequested ) {
		Session_PrintLightGridBakeUsage();
		return;
	}

	Sys_ShowConsole( 1, false );

	if ( mapTargets.Num() <= 0 ) {
		if ( requestedTargets ) {
			common->Printf( "bakeLightGrids: no valid map targets were found.\n" );
			return;
		}

		if ( !Session_BakeLightGridCurrentMap( options, forceBake ) ) {
			if ( !sessLocal.mapSpawned ) {
				common->Printf( "bakeLightGrids: no map target was provided and no current map is loaded.\n" );
				Session_PrintLightGridBakeUsage();
			}
			return;
		}

		if ( autoQuit ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
		}
		return;
	}

	if ( resumeIndex >= mapTargets.Num() ) {
		common->Printf( "bakeLightGrids: all requested maps are already complete.\n" );
		if ( autoQuit ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
		}
		return;
	}

	common->Printf( "bakeLightGrids: batch mode with %i map(s), starting at %i\n", mapTargets.Num(), resumeIndex + 1 );

	for ( int mapIndex = resumeIndex; mapIndex < mapTargets.Num(); mapIndex++ ) {
		const idStr &mapName = mapTargets[ mapIndex ];
		const bool needsMultiplayerModule = Session_IsLightGridBakeMultiplayerMap( mapName );
		const char *requiredModule = needsMultiplayerModule ? "game_mp" : "game_sp";
		const char *activeModule = cvarSystem->GetCVarString( "com_activeGameModule" );

		if ( !Session_CanBakeLightGridMap( mapName ) ) {
			return;
		}

		if ( idStr::Icmp( activeModule, requiredModule ) != 0 ) {
			Session_ReloadLightGridBakeBatch( options, mapTargets, bakeAll, bakeAllMultiplayer, forceBake, autoQuit, mapIndex, needsMultiplayerModule );
			return;
		}

		common->Printf( "bakeLightGrids: [%i/%i] loading %s\n", mapIndex + 1, mapTargets.Num(), mapName.c_str() );
		if ( !Session_LoadLightGridBakeMap( mapName ) ) {
			return;
		}

		if ( !Session_BakeLightGridCurrentMap( options, forceBake ) ) {
			return;
		}
	}

	common->Printf( "bakeLightGrids: batch completed for %i map(s)\n", mapTargets.Num() );
	if ( autoQuit ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
	}
}

static void Session_BakeLightGrids_f( const idCmdArgs &args ) {
	Session_RunLightGridBake( args );
}

static void Session_openQ4ResumeBakeLightGrids_f( const idCmdArgs &args ) {
	Session_RunLightGridBake( args );
}

/*
==================
Session_Map_f

Restart the server on a different map
==================
*/
static void Session_CampaignSelect_f( const idCmdArgs &args ) {
    const bool start = args.Argc() == 3 && !idStr::Icmp( args.Argv( 2 ), "start" );
    const bool chapters = args.Argc() == 3 && !idStr::Icmp( args.Argv( 2 ), "chapters" );
    if ( args.Argc() < 2 || args.Argc() > 3 || ( args.Argc() == 3 && !start && !chapters ) ) {
        common->Printf( "usage: campaignSelect quake4|awakening|arena [start|chapters]\n" ); return;
    }
    sessLocal.SelectCampaign( args.Argv( 1 ), start, chapters );
}

static void Session_CampaignRemount_f( const idCmdArgs &args ) {
    const bool start = args.Argc() == 3 && !idStr::Icmp( args.Argv( 2 ), "start" );
    const bool chapters = args.Argc() == 3 && !idStr::Icmp( args.Argv( 2 ), "chapters" );
    if ( args.Argc() < 2 || args.Argc() > 3 || ( args.Argc() == 3 && !start && !chapters ) ) {
        common->Printf( "usage: campaignRemount quake4|awakening|arena [start|chapters]\n" ); return;
    }
    // The difficulty page opened ahead of the switch learns its campaign's
    // state in place (SelectCampaign, UpdatePendingCampaignRemount).
    idUserInterface *page = sessLocal.pendingRemountQueued ? sessLocal.pendingRemountPage : NULL;
    sessLocal.pendingRemountPage = NULL;
    sessLocal.pendingRemountQueued = false;
    sessLocal.RemountCampaign( args.Argv( 1 ), start, chapters, page );
}

static void Session_CampaignMenu_f( const idCmdArgs &args ) {
    if ( args.Argc() > 2 || ( args.Argc() == 2 && idStr::Icmp( args.Argv( 1 ), "campaigns" ) ) ) return;
    sessLocal.OpenCampaignSelector( args.Argc() == 2 );
}

static void Session_CampaignList_f( const idCmdArgs &args ) {
    const idCampaignContentInfo info = fileSystem->GetAwakeningContentInfo();
    common->Printf( "CAMPAIGN quake4 available=1 gameDir=baseoq4 module=game_sp\n" );
    common->Printf( "CAMPAIGN awakening present=%d available=%d gameDir=q4xbase module=game_sp missing=%s\n", info.present, info.ready, info.missing.c_str() );
    common->Printf( "CAMPAIGN arena available=1 gameDir=baseoq4 module=game_mp active=%s\n", cvarSystem->GetCVarString( "fs_game" ) );
}

static void Session_Map_f( const idCmdArgs &args ) {
	idStr		map, string;
	idStr		entityFilter;
	findFile_t	ff;
	idCmdArgs	rl_args;

	Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), map, entityFilter );
	if ( !map.Length() ) {
		return;
	}

	// make sure the level exists before trying to change, so that
	// a typo at the server console won't end the game
	// handle addon packs through reloadEngine
	string = "maps/";
	string += map;
	string.SetFileExtension( ".map" );
	ff = fileSystem->FindFile( string, true );
	switch ( ff ) {
	case FIND_NO:
		common->Printf( "Can't find map %s\n", string.c_str() );
		return;
	case FIND_ADDON:
		common->Printf( "map %s is in an addon pak - reloading\n", string.c_str() );
		rl_args.AppendArg( "map" );
		rl_args.AppendArg( map );
		if ( entityFilter.Length() > 0 ) {
			rl_args.AppendArg( entityFilter.c_str() );
		}
		cmdSystem->SetupReloadEngine( rl_args );
		return;
	default:
		break;
	}

	const bool developerMapStart = cvarSystem->GetCVarBool( "developer" );
	sessLocal.StartNewGame( map, developerMapStart, entityFilter.c_str() );
}

/*
==================
Session_RestartLevel_f

Restart the current single-player level from its beginning, at the current
difficulty or the one given
==================
*/
static void Session_RestartLevel_f( const idCmdArgs &args ) {
	int skill = cvarSystem->GetCVarInteger( "g_skill" );
	if ( args.Argc() == 2 ) {
		const char *value = args.Argv( 1 );
		if ( value[0] < '0' || value[0] > '4' || value[1] != '\0' ) {
			common->Printf( "usage: restartLevel [skill 0-4]\n" );
			return;
		}
		skill = value[0] - '0';
	} else if ( args.Argc() > 2 ) {
		common->Printf( "usage: restartLevel [skill 0-4]\n" );
		return;
	}
	sessLocal.RestartLevelAtSkill( skill );
}

/*
==================
Session_DevMap_f

Restart the server on a different map in developer mode
==================
*/
static void Session_DevMap_f( const idCmdArgs &args ) {
	idStr map, string, entityFilter;
	findFile_t	ff;
	idCmdArgs	rl_args;	

	Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), map, entityFilter );
	if ( !map.Length() ) {
		return;
	}

	// make sure the level exists before trying to change, so that
	// a typo at the server console won't end the game
	// handle addon packs through reloadEngine
	string = "maps/";
	string += map;
	string.SetFileExtension( ".map" );
	ff = fileSystem->FindFile( string, true );
	switch ( ff ) {
	case FIND_NO:
		common->Printf( "Can't find map %s\n", string.c_str() );
		return;
	case FIND_ADDON:
		common->Printf( "map %s is in an addon pak - reloading\n", string.c_str() );
		rl_args.AppendArg( "devmap" );
		rl_args.AppendArg( map );
		if ( entityFilter.Length() > 0 ) {
			rl_args.AppendArg( entityFilter.c_str() );
		}
		cmdSystem->SetupReloadEngine( rl_args );
		return;
	default:
		break;
	}

	const char *activeModule = cvarSystem->GetCVarString( "com_activeGameModule" );
	if ( idStr::Icmp( activeModule, "game_mp" ) == 0 ) {
		idAsyncNetwork::SetCheatsEnabled( true );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "spawnServer %s", map.c_str() ) );
		return;
	}

	cvarSystem->SetCVarBool( "developer", true );
	sessLocal.StartNewGame( map, true, entityFilter.c_str() );
}

/*
==================
Session_TestMap_f
==================
*/
static void Session_TestMap_f( const idCmdArgs &args ) {
	idStr map, string, entityFilter;

	Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), map, entityFilter );
	if ( !map.Length() ) {
		return;
	}

	cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );

	string = "dmap maps/";
	string += map;
	string.SetFileExtension( ".map" );
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, string );

	if ( entityFilter.Length() > 0 ) {
		string = "devmap ";
		string += map;
		string += " ";
		string += entityFilter;
	} else {
		string = "devmap ";
		string += map;
	}
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, string );
}

/*
==================
Session_openQ4StartSingleplayer_f
==================
*/
static void Session_openQ4StartSingleplayer_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		common->Printf( "USAGE: openq4_startSingleplayer <map> [devmap] [entityFilter]\n" );
		return;
	}

	const bool devmap = args.Argc() > 2 && atoi( args.Argv( 2 ) ) != 0;
	const char *entityFilter = ( args.Argc() > 3 ) ? args.Argv( 3 ) : "";
	// InitGame replays archived configuration and startup arguments during a
	// module swap. Apply the new-game selection after that replay, before spawn.
	if ( args.Argc() > 5 ) {
		cvarSystem->SetCVarInteger( "g_skill", idMath::ClampInt( 0, 4, atoi( args.Argv( 4 ) ) ) );
		cvarSystem->SetCVarBool( "g_turboMode", atoi( args.Argv( 5 ) ) != 0 );
	}
	sessLocal.StartNewGame( args.Argv( 1 ), devmap, entityFilter );
}

/*
==================
Session_openQ4AssertMapState_f
==================
*/
static void Session_openQ4AssertMapState_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		common->Printf( "USAGE: openq4_assertMapState <map> [entityFilter]\n" );
		return;
	}

	idStr expectedMap;
	idStr expectedEntityFilter;
	Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), expectedMap, expectedEntityFilter );
	if ( expectedMap.Length() == 0 ) {
		common->Error( "openQ4 map state assertion needs a non-empty expected map" );
		return;
	}

	idStr actualMap;
	idStr actualEntityFilter;
	Session_NormalizeMapDeclPath( sessLocal.mapSpawnData.serverInfo.GetString( "si_map", "" ), actualMap );
	Session_NormalizeEntityFilterToken( sessLocal.mapSpawnData.serverInfo.GetString( "si_entityFilter", "" ), actualEntityFilter );

	common->Printf( "openQ4 map state: map=%s entityFilter=%s expectedMap=%s expectedEntityFilter=%s\n",
		actualMap.c_str(),
		actualEntityFilter.c_str(),
		expectedMap.c_str(),
		expectedEntityFilter.c_str() );

	const bool mapMatches = fileSystem->FilenameCompare( actualMap.c_str(), expectedMap.c_str() ) == 0;
	const bool filterMatches = idStr::Icmp( actualEntityFilter.c_str(), expectedEntityFilter.c_str() ) == 0;
	if ( !mapMatches || !filterMatches ) {
		common->Error( "openQ4 map state mismatch: expected map=%s entityFilter=%s, got map=%s entityFilter=%s",
			expectedMap.c_str(),
			expectedEntityFilter.c_str(),
			actualMap.c_str(),
			actualEntityFilter.c_str() );
	}
}

/*
==================
Session_openQ4AssertMPGameplayView_f
==================
*/
static void Session_openQ4AssertMPGameplayView_f( const idCmdArgs &args ) {
	if ( !sessLocal.IsMapSpawned() || !sessLocal.IsMultiplayer() ||
			sessLocal.GetActiveGUI() != NULL ) {
		common->Error( "openq4_assertMPGameplayView failed: map=%d multiplayer=%d gui=%d",
			sessLocal.IsMapSpawned() ? 1 : 0,
			sessLocal.IsMultiplayer() ? 1 : 0,
			sessLocal.GetActiveGUI() != NULL ? 1 : 0 );
		return;
	}

	common->Printf( "OPENQ4_STOCK_BASELINE_MP_CLIENT_VIEW gui=0\n" );
}

/*
==================
Session_openQ4AssertMenuActivation_f
==================
*/
static void Session_openQ4AssertMenuActivation_f( const idCmdArgs &args ) {
	const int maxMsec = args.Argc() > 1 ? atoi( args.Argv( 1 ) ) : 50;
	const bool gameMenuRequested = args.Argc() > 2 && idStr::Icmp( args.Argv( 2 ), "game" ) == 0;
	if ( gameMenuRequested && args.Argc() == 4 && idStr::Icmp( args.Argv( 3 ), "reopen" ) == 0 &&
		maxMsec > 0 && sessLocal.IsMapSpawned() && game != NULL && sessLocal.GetActiveGUI() != NULL ) {
		// A review screen can remain open into the next warmup. Exercise the
		// game's ordinary close handler before measuring a fresh menu opening;
		// this is a semantic GUI action, with no injected keyboard/mouse event.
		game->HandleGuiCommands( "close" );
		sessLocal.SetGUI( NULL, NULL );
	}
	if ( maxMsec < 1 || !sessLocal.IsMapSpawned() || sessLocal.GetActiveGUI() != NULL ) {
		common->Error( "openq4_assertMenuActivation requires active gameplay with no GUI and a positive millisecond limit" );
		return;
	}

	const int startMsec = Sys_Milliseconds();
	if ( gameMenuRequested ) {
		idUserInterface *gameMenu = NULL;
		if ( game == NULL || game->HandleESC( &gameMenu ) != ESC_GUI || gameMenu == NULL ) {
			common->Error( "openq4_assertMenuActivation: game did not provide its in-game menu" );
			return;
		}
		sessLocal.SetGUI( gameMenu, NULL );
	} else {
		sessLocal.StartMenu( false );
	}
	const int elapsedMsec = Max( 0, Sys_Milliseconds() - startMsec );
	if ( sessLocal.GetActiveMenu() == NULL || elapsedMsec > maxMsec ) {
		common->Error( "openq4_assertMenuActivation failed: active=%d elapsed=%dms limit=%dms",
			sessLocal.GetActiveMenu() != NULL ? 1 : 0, elapsedMsec, maxMsec );
		return;
	}

	common->Printf( "OPENQ4_MENU_ACTIVATION PASS elapsed=%dms limit=%dms\n", elapsedMsec, maxMsec );
}
#endif

/*
==================
Sess_WritePrecache_f
==================
*/
static void Sess_WritePrecache_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "USAGE: writePrecache <execFile>\n" );
		return;
	}
	idStr	str = args.Argv(1);
	str.DefaultFileExtension( ".cfg" );
	idFile *f = fileSystem->OpenFileWrite( str );
	declManager->WritePrecacheCommands( f );
	renderModelManager->WritePrecacheCommands( f );
	uiManager->WritePrecacheCommands( f );

	fileSystem->CloseFile( f );
}

/*
===============
idSessionLocal::MaybeWaitOnCDKey
===============
*/
bool idSessionLocal::MaybeWaitOnCDKey( void ) {
	return false;
}

/*
===============================================================================

SESSION LOCAL
  
===============================================================================
*/

/*
===============
idSessionLocal::Clear
===============
*/
void idSessionLocal::Clear() {
	
	insideUpdateScreen = false;
	insidePacifierUpdate = false;
	startupLoadingHandoff = false;
	openq4::NativeInputBeforeSessionChange();
	insideExecuteMapChange = false;
	stopDepth = 0;
	preserveWipeDuringStop = false;

	openq4::NativeInputBeforeSessionChange();
	loadingSaveGame = false;
	savegameFile = NULL;
	savegameVersion = 0;

	currentMapName.Clear();
	currentFilterString.Clear();
	aviDemoShortName.Clear();
	msgFireBack[ 0 ].Clear();
	msgFireBack[ 1 ].Clear();

	timeHitch = 0;
	lastCheckPoint = -1;
	objectiveFailed = false;
	ResetFramePacingStats();

	rw = NULL;
	sw = NULL;
	menuSoundWorld = NULL;
	requestedSoundWorld = NULL;
	readDemo = NULL;
	writeDemo = NULL;
	renderdemoVersion = 0;
	cmdDemoFile = NULL;
	activeRenderDemoName.Clear();
	renderDemoDurationName.Clear();
	renderDemoPaused = false;
	renderDemoSeeking = false;
	renderDemoSeekRestartPending = false;
	renderDemoSeekRestartPresentationPending = false;
	renderDemoSeekWorkDeferred = false;
	renderDemoStepPending = false;
	renderDemoFramePayloadPending = false;
	renderDemoSeekMuteOwned = false;
	renderDemoSeekRestoreMute = false;
	renderDemoPlaybackRate = 1.0f;
	renderDemoStartViewTime = 0;
	renderDemoKnownDurationMS = -1;
	renderDemoSeekTargetMS = 0;
	renderDemoSeekDeadlineMS = 0;
	renderDemoRecordState = RENDER_DEMO_RECORD_IDLE;
	renderDemoRecordFile = NULL;
	renderDemoRecordPath.Clear();
	renderDemoRecordFrames = 0;
	renderDemoRecordStartMsec = 0;
	renderDemoRecordSegments.Clear();
	renderDemoNextSegmentReason.Clear();
	renderDemoRecordTimeUS = 0;
	renderDemoRecordLastFrameClockUS = 0.0;
	renderDemoRecordLastFrameDraw = 0;
	renderDemoDrawSerial = 0;
	renderDemoRecordHealthMsec = 0;
	renderDemoRecordKeyframeUS = 0;
	renderDemoFrameClock = false;
	renderDemoUserCmdHz = 0;
	renderDemoTimedFrames = false;
	renderDemoFrameTimeUS = 0;
	renderDemoPrevFrameTimeUS = 0;
	renderDemoPendingFrameDeltaUS = -1;
	renderDemoPlayClockUS = 0.0;
	renderDemoPlayRealClockUS = -1.0;
	renderDemoPlayHeader.Clear();
	renderDemoPlaySegments.Clear();
	renderDemoPlaySegment = -1;
	renderDemoPlayMap.Clear();
	renderDemoLevelLoadOpen = false;
	renderDemoPlayTimeline.entries.Clear();
	renderDemoPlayTimelineValid = false;
	renderDemoSeekJumpEntry = -1;
	renderDemoSeekStartedMsec = 0;

	syncNextGameFrame = false;
	syncNextGameFrameAwaitingAsyncTicLog = false;
	cinematicStateValid = false;
	cinematicActive = false;
	mapSpawned = false;
	levelResourcesLoaded = false;
	openq4::NativeInputBeforeSessionChange();
	guiActive = NULL;
	// uiManager owns and frees these, and an engine reload frees them with it.
	// Init finds them again; a dedicated server's session leaves them NULL.
	guiMainMenu = guiRestartMenu = guiGameOver = guiMsg = guiTakeNotes = guiIntro = NULL;
	guiMsgStock = guiMsgRetained = NULL;
	guiInGame = guiLoading = guiTest = NULL;
	guiSystem = guiSystemParent = NULL;
	guiSystemParentHandle = NULL;
	systemGuiTransition = systemGuiBackEvent = false;
	guiRetainedHome = guiRetainedTitle = guiRetainedPause = guiRetainedPauseStrogg = guiRetainedPauseAwakening = NULL;
	retainedPauseStrogg = -1;
	campaignRemounting = false;
	pendingRemountPage = NULL;
	pendingRemountCampaign.Clear();
	pendingRemountAt = 0;
	pendingRemountQueued = false;
	retainedNewestSave = 0;
	guiRetainedReleasing = NULL;
	retainedReleaseUntil = 0;
	retainedSubpageFrom = NULL;
	retainedDetailTarget = 0;
	retainedDetailCampaign.Clear();
	retainedSubpageDeeper = false;
	retainedSubpageBegan = 0;
	retainedSubpageUntil = 0;
	retainedSubpageKind = RETAINED_SUBPAGE_CAMPAIGN;
	retainedHomeReturning = false;
	retainedHomeUnderMessage = false;
	retainedJoinReturn = false;
	guiRetainedLoad = NULL;
	retainedPageHome = NULL;
	retainedPagePending = NULL;
	retainedPageAt = 0;
	retainedPageReturn = false;
	retainedLoadSlots.Clear();
	retainedLoadTimes.Clear();
	retainedLoadNames.Clear();
	retainedLoadLocations.Clear();
	retainedSaveGeneration = 0;
	retainedLoadFirst = 0;
	retainedLoadSelected = -1;
	guiRetainedSave = NULL;
	retainedSaveTarget.Clear();
	guiRetainedRestart = NULL;
	guiRetainedLoadStrogg = NULL;
	guiRetainedSaveStrogg = NULL;
	guiRetainedRestartStrogg = NULL;
	guiRetainedLoadAwakening = NULL;
	guiRetainedSaveAwakening = NULL;
	guiRetainedRestartAwakening = NULL;
	retainedSettingsAwakening = false;
	guiRetainedDemos = NULL;
	retainedModSelected = -1;
	guiRetainedRestartMenu = NULL;
	guiRetainedCredits = NULL;
	guiRetainedArena = NULL;
	guiRetainedMpPage = NULL;
	retainedMpPageDest = 0;
	retainedMpPageLeft = 0;
	retainedMpPageAt = 0;
	retainedSetupModels.Clear(); retainedSetupNames.Clear();
	retainedSetupMarineModels.Clear(); retainedSetupMarineNames.Clear();
	retainedSetupStroggModels.Clear(); retainedSetupStroggNames.Clear();
	retainedSetupCvar.Clear(); retainedSetupValue.Clear(); retainedSetupLanguage.Clear();
	retainedSetupCatalog = 0; retainedSetupFirst = 0; retainedSetupDeclCount = -1; retainedSetupPreviewTeam = -1; retainedSetupRotation = 200;
	guiRetainedMpPreferences = NULL;
	retainedMpPreferencesParent = NULL;
	retainedMpPreferencesParentHandle = NULL;
	retainedMpPrefsModels.Clear(); retainedMpPrefsMarineModels.Clear(); retainedMpPrefsStroggModels.Clear();
	guiRetainedSettingsPage = NULL;
	retainedSettingsDest = 0;
	retainedSettingsLeft = 0;
	retainedSettingsAt = 0;
	guiRetainedCreate = NULL;
	retainedLevelshots.Clear();
	retainedLevelshotsFrom = 0;
	retainedWarmShown = NULL;
	retainedWarmFocus.Clear();
	retainedWarmFrom = 0;
	retainedWarmDone = false;
	retainedCreateMaps.Clear();
	retainedCreateMapFirst = 0;
	retainedCreateMapSelected = -1;
	retainedCreateBanGuids.Clear();
	retainedCreateBanSelected = -1;
	guiRetainedJoin = NULL;
	retainedJoinServers.Clear();
	retainedJoinFirst = 0;
	retainedJoinAddress.Clear();
	retainedJoinRevision = -1;
	retainedJoinShotMap.Clear();
	retainedJoinShot.Clear();
	retainedJoinDetailRow = -1;
	guiRetainedAudio = NULL;
	retainedAudioParent = NULL;
	retainedAudioParentHandle = NULL;
	guiRetainedGame = NULL;
	retainedGameParent = NULL;
	retainedGameParentHandle = NULL;
	guiRetainedControls = NULL;
	guiOnScreenKeyboard = NULL;
	oskOwner = NULL;
	oskLayer = 0;
	oskShift = false;
	oskEnding = false;
	oskConsole = false;
	retainedControlsParent = NULL;
	retainedControlsParentHandle = NULL;
	retainedControlsCapture = -1;
	retainedControlsCaptured = -1;
	retainedNotices.Clear();
	retainedNoticesDirty = false;
	retainedNoticesGui = NULL;
	retainedNoticeGamepad.Clear();
	guiCaptureNotice = NULL;
	captureNoticeText.Clear();
	captureNoticeShownAt = -1;
	captureNoticeLeavingAt = -1;
	retainedDemoRows.Clear();
	retainedDemoFirst = 0;
	retainedDemoSelected = -1;
	retainedDemoFilter = 0;
	loadGameFailure = LOADGAME_FAILURE_NONE;
	guiRetainedEscape = guiRetainedWelcome = guiRetainedMultiplayer = NULL;
	guiRetainedSummary = guiRetainedArenaPause = retainedMultiplayerTarget = NULL;
	guiRetainedBuy = NULL;
	retainedMultiplayerSummary = false;
	retainedMultiplayerBuy = false;
	retainedSummaryTyping = false;
	retainedSummaryCaret = 0;
	retainedMultiplayerWelcome = false;
	retainedMultiplayerUncovered = false;
	retainedMultiplayerRevision = -1;
	retainedMultiplayerHandoff = -1;
	retainedMultiplayerHandoffUntil = 0;
	retainedStock.Clear();
	retainedHandoffUntil = 0;
	menuPointerGui = NULL;
	menuPointerX = menuPointerY = 0.0f;
	retainedPointerX = retainedPointerY = 0.0f;
	retainedLoadingActive = false;
	retainedLoadingPhase = 0;
	retainedLoadingLoaded = retainedLoadingTotal = -1;
	retainedLoadingTip = -1;
	retainedLoadingTipSlot = 0;
	retainedLoadingTipAt = 0;
	ClearRetainedLoadingHold();
	retainedRosterCount = 0;
	retainedRosterConnecting = 0;
	retainedRosterKnown = false;
	demoReturnGui = NULL;
	demoOverlayVisible = false;
	demoBrowserMode = true;
	demoMenuOpenedOverPlayback = false;
	demoResumeAfterMenu = false;
	demoActiveType = DEMO_LIBRARY_UNKNOWN;
	aviCaptureMode = false;
	timeDemo = TD_NO;
	waitingOnBind = false;
	lastPacifierTime = 0;
	loadingFramePacer.Reset();
	loadingAssetQueueActive = false;
	loadingAssetQueueTotal = 0;
	loadingAssetQueueLoaded = 0;
	loadingAssetQueueStartPct = 0.0f;
	iamTheDukeActive = false;
	
	msgRunning = false;
	guiMsgRestore = NULL;
	msgIgnoreButtons = false;
	menuIntroBlackoutActive = false;
	menuIntroBlackoutAwaitMenuMusic = false;
	menuIntroBlackoutFadeStart = -1;
	fallbackMenuStartTime = -1;

	bytesNeededForMapLoad = 0;

#if ID_CONSOLE_LOCK
	emptyDrawCount = 0;
#endif
	ClearWipe();

	loadGameList.Clear();
	modsList.Clear();
	demoLibrary.Clear();
	demoLibraryFilter = "all";
	demoSelectedPath.Clear();

	authEmitTimeout = 0;
	authWaitBox = false;
	memset( cdkey, 0, sizeof( cdkey ) );
	memset( xpkey, 0, sizeof( xpkey ) );
	cdkey_state = CDKEY_NA;
	xpkey_state = CDKEY_NA;

	authMsg.Clear();
}

/*
===============
idSessionLocal::idSessionLocal
===============
*/
idSessionLocal::idSessionLocal() {
	openq4::NativeInputBeforeSessionChange();
	guiInGame = guiMainMenu = guiIntro \
		= guiRestartMenu = guiLoading = guiGameOver = guiActive \
		= guiTest = guiMsg = guiMsgRestore = guiTakeNotes = guiDemoMenu = NULL;
	guiMsgStock = guiMsgRetained = NULL;
	guiDemoList = NULL;
	
	menuSoundWorld = NULL;
	
	Clear();
}

/*
===============
idSessionLocal::~idSessionLocal
===============
*/
idSessionLocal::~idSessionLocal() {
}

/*
===============
idSessionLocal::Stop

called on errors and game exits
===============
*/
void idSessionLocal::Stop() {
	StopInternal( false, false );
}

/*
===============
idSessionLocal::StopPreservingWipe

Used for a completed scene-to-menu fade whose held black frame must survive
world teardown until the destination GUI has received its reveal event.
===============
*/
void idSessionLocal::StopPreservingWipe() {
	StopInternal( true, false );
}

/*
===============
idSessionLocal::StopForShutdown

Stops the active game and network session before configuration flush/engine exit
without re-priming main-menu resources that Shutdown() is about to destroy.
===============
*/
void idSessionLocal::StopForShutdown() {
	StopInternal( false, true );
}

void Session_StopForShutdown( void ) {
	sessLocal.StopForShutdown();
}

/*
===============
idSessionLocal::ReleaseLevelResources

Reclaims level-owned world, game, renderer, sound, decl, BSE, and GUI resources
after disconnecting or aborting a map load, leaving front-end menus and
persistent engine assets intact and ready to present.
===============
*/
void idSessionLocal::ReleaseLevelResources( bool forShutdown ) {
	const bool declInsideLoad = declManager != NULL && declManager->GetInsideLoad();
	if ( !levelResourcesLoaded && currentMapName.IsEmpty() && !declInsideLoad ) {
		return;
	}

	const int startMsec = Sys_Milliseconds();
	levelResourcesLoaded = false;

	ClearRetainedLoadingRoster();
	Session_ReleaseLoadingBackground( !forShutdown );

	currentMapName.Clear();
	currentFilterString.Clear();
	lastCheckPoint = -1;

	mapSpawnData.serverInfo.Clear();
	mapSpawnData.syncedCVars.Clear();
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.userInfo[i].Clear();
		mapSpawnData.persistentPlayerInfo[i].Clear();
	}
	memset( &mapSpawnData.mapSpawnUsercmd, 0, sizeof( mapSpawnData.mapSpawnUsercmd ) );

	// Drop retained level screens and loading GUI references before purging.
	ReleaseRetainedLevelGuis();
	RetainedUI_ClearModelWorlds();

	// Release game-side level state (mapFile, AAS, multiplayer game state,
	// unused MD5 animations) while the render world is still intact.
	if ( game != NULL ) {
		game->HandleMainMenuCommands( "releaseLevelMemory", NULL );
	}

	// Free the render world's BSP/proc geometry, portals, light grids, and
	// level-owned area models before the renderer purges unreferenced models
	// and images.
	if ( rw != NULL ) {
		rw->InitFromMap( NULL );
	}

	if ( forShutdown ) {
		// On engine shutdown, avoid re-priming main-menu media that Shutdown()
		// is about to destroy, while still balancing any interrupted load.
		if ( declInsideLoad ) {
			if ( renderSystem != NULL ) {
				renderSystem->EndLevelLoad();
			}
			if ( soundSystem != NULL ) {
				soundSystem->EndLevelLoad( NULL );
			}
			declManager->EndLevelLoad();
			if ( bse != NULL ) {
				bse->EndLevelLoad();
			}
		}
		return;
	}

	if ( renderSystem != NULL ) {
		renderSystem->ShutdownSpecialEffects();
	}

	// Run a menu-only level-load purge cycle: mark non-persistent decls, models,
	// images, and sounds unreferenced, purge gameplay/level GUIs, re-reference
	// only the surviving front-end/menu GUIs and persistent materials, then free
	// everything left unreferenced.
	if ( declManager != NULL ) {
		declManager->BeginLevelLoad();
	}
	if ( renderSystem != NULL ) {
		renderSystem->BeginLevelLoad();
	}
	if ( soundSystem != NULL ) {
		soundSystem->BeginLevelLoad();
	}
	if ( bse != NULL ) {
		bse->BeginLevelLoad();
	}

	if ( uiManager != NULL ) {
		UI_PurgeLevelGuis();
		UI_ReloadForLevelLoad();
	}

	if ( declManager != NULL ) {
		whiteMaterial = declManager->FindMaterial( "_white" );
		if ( preserveWipeDuringStop && wipeMaterial != NULL ) {
			wipeMaterial = declManager->FindMaterial( wipeMaterial->GetName() );
		}
	}

#ifndef ID_DEDICATED
	if ( !IsDedicatedServer() ) {
		PrimeMainMenuGuiResources();
	}
#endif

	if ( gameEdit != NULL ) {
		gameEdit->FlushUnusedAnims();
	}

	if ( renderSystem != NULL ) {
		renderSystem->EndLevelLoad();
	}
	if ( soundSystem != NULL ) {
		soundSystem->EndLevelLoad( NULL );
	}
	if ( declManager != NULL ) {
		declManager->EndLevelLoad();
	}
	if ( bse != NULL ) {
		bse->EndLevelLoad();
	}
	if ( uiManager != NULL ) {
		uiManager->EndLevelLoad();
	}

	FS_ReleaseLevelLoadCache();
	Sys_ReleaseFreeHeapMemory();

	common->DPrintf( "idSessionLocal::ReleaseLevelResources: completed in %d msec\n", Sys_Milliseconds() - startMsec );
}

/*
===============
idSessionLocal::StopInternal

Preserve the outer stop's wipe policy across nested Stop calls, and reclaim
level resources once the outermost teardown completes.
===============
*/
void idSessionLocal::StopInternal( bool preserveWipe, bool forShutdown ) {
	const bool outermostStop = stopDepth == 0;
	if ( outermostStop ) {
		preserveWipeDuringStop = preserveWipe;
	}
	stopDepth++;
	const auto finishStopPolicy = [this, outermostStop]() {
		stopDepth--;
		if ( outermostStop ) {
			preserveWipeDuringStop = false;
		}
	};

	try {
		if ( !preserveWipeDuringStop ) {
			ClearWipe();
		}
		if ( outermostStop && savegameFile != NULL ) {
			fileSystem->CloseFile( savegameFile );
			savegameFile = NULL;
			openq4::NativeInputBeforeSessionChange();
			loadingSaveGame = false;
		}

		idAsyncNetwork::multiViewDemo.SessionStop();

		// clear mapSpawned and demo playing flags
		UnloadMap();

		// Leaving the game ends a campaign recording. One still waiting for its
		// first level survives, as the title's new game may reload the game module.
		if ( renderDemoRecordState == RENDER_DEMO_RECORD_SUSPENDED ) {
			StopRecordingRenderDemo();
		}

		// disconnect async client
		idAsyncNetwork::client.DisconnectFromServer();

		// kill async server
		idAsyncNetwork::server.Kill();

		if ( sw ) {
			sw->StopAllSounds();
			sw->ClearAllSoundEmitters();
		}

		insideUpdateScreen = false;
		openq4::NativeInputBeforeSessionChange();
		insideExecuteMapChange = false;
		retainedLoadingActive = false;
		loadingAssetQueueActive = false;
		loadingAssetQueueTotal = 0;
		loadingAssetQueueLoaded = 0;
		ClearRetainedLoadingHold();

		// drop all guis
		SetGUI( NULL, NULL );

		if ( outermostStop ) {
			ReleaseLevelResources( forShutdown );
			if ( !forShutdown && !IsDedicatedServer() && soundSystem != NULL ) {
				if ( menuSoundWorld != NULL ) {
					SetPlayingSoundWorld( menuSoundWorld );
				}
				soundSystem->SetMute( false );
			}
		}
	}
	catch( ... ) {
		// A recoverable drop during MapShutdown must not poison the policy for
		// later Stop calls after the outer exception is handled.
		finishStopPolicy();
		throw;
	}

	finishStopPolicy();
}

/*
===============
idSessionLocal::Shutdown
===============
*/
void idSessionLocal::Shutdown() {
	FinishPendingSave( true );
	int i;

	if ( aviCaptureMode ) {
		EndAVICapture();
	}
	VideoCapture_Shutdown();

	StopInternal( false, true );
	if ( IsRenderDemoRecording() ) {
		StopRecordingRenderDemo();
	}

	// Sound worlds must be released through soundSystem so the internal
	// soundWorlds registry is updated before soundSystem shutdown walks it.
	SetPlayingSoundWorld( NULL );

	if ( sw ) {
		soundSystem->FreeSoundWorld( sw );
		sw = NULL;
	}

	if ( menuSoundWorld ) {
		soundSystem->FreeSoundWorld( menuSoundWorld );
		menuSoundWorld = NULL;
	}

	if ( rw ) {
		delete rw;
		rw = NULL;
	}
		
	mapSpawnData.serverInfo.Clear();
	mapSpawnData.syncedCVars.Clear();
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.userInfo[i].Clear();
		mapSpawnData.persistentPlayerInfo[i].Clear();
	}

	if ( guiMainMenu_MapList != NULL ) {
		guiMainMenu_MapList->Shutdown();
		uiManager->FreeListGUI( guiMainMenu_MapList );
		guiMainMenu_MapList = NULL;
	}
#ifndef ID_DEDICATED
	arenaCampaign.Shutdown();
#endif
	ShutdownDemoSystem();
	Session_ReleaseLoadingBackground( false );

	Clear();
}

/*
===============
idSessionLocal::IsMultiplayer
===============
*/
bool	idSessionLocal::IsMultiplayer() {
	return idAsyncNetwork::IsActive();
}

/*
===============
idSessionLocal::IsDedicatedServer

The client's renderer starts only with net_serverDedicated 0, and SpawnServer_f
shuts it down when the client turns into a dedicated server, so 1 without a
device is a dedicated server. While a client converts, its device is still
running.
===============
*/
bool idSessionLocal::IsDedicatedServer() const {
#ifdef ID_DEDICATED
	return true;
#else
	return idAsyncNetwork::serverDedicated.GetInteger() == 1 &&
		( renderSystem == NULL || !renderSystem->IsOpenGLRunning() );
#endif
}

bool idSessionLocal::IsIAmTheDukeActive( void ) const {
	return iamTheDukeActive && mapSpawned && !idAsyncNetwork::IsActive();
}

void idSessionLocal::ToggleIAmTheDuke( void ) {
	if ( idAsyncNetwork::IsActive() || !openQ4_IsSingleplayerGameType() ) {
		common->Printf( "iamtheduke is single-player only.\n" );
		return;
	}

	if ( !mapSpawned || !gameEdit || !gameEdit->PlayerIsValid() ) {
		common->Printf( "You must be in a single-player game to use this command.\n" );
		return;
	}

	idPlayer *player = static_cast<idPlayer *>( openQ4_FindSpawnedEntityByBaseClass( "idPlayer" ) );
	if ( player != NULL && player->health <= 0 ) {
		common->Printf( "You must be alive to use this command.\n" );
		return;
	}

	iamTheDukeActive = !iamTheDukeActive;
	common->Printf( "iamtheduke %s\n", iamTheDukeActive ? "ON" : "OFF" );
}

void idSessionLocal::DrawIAmTheDukeOverlay( void ) const {
	if ( !IsIAmTheDukeActive() ) {
		return;
	}

	static const char *lines[] = {
		"Mustin Jarshall",
		"",
		"NiceColdDuke"
	};

	const idMaterial *charSetMaterial = declManager->FindMaterial( "fonts/english/bigchars" );
	if ( charSetMaterial == NULL ) {
		return;
	}

	const float margin = 16.0f;
	const float maxLineChars = static_cast<float>( Session_CountVisibleSmallChars( lines[0] ) );
	if ( maxLineChars <= 0.0f ) {
		return;
	}

	const float charWidth = idMath::Floor( ( SCREEN_WIDTH - margin * 2.0f ) / maxLineChars );
	const float charHeight = idMath::Floor( Min( ( SCREEN_HEIGHT - margin * 2.0f ) / 3.0f, charWidth * 3.5f ) );
	const float lineAdvance = charHeight;
	const float totalHeight = lineAdvance * 3.0f;
	const float startY = idMath::Floor( ( SCREEN_HEIGHT - totalHeight ) * 0.5f );
	const idVec4 outlineColor( 0.0f, 0.0f, 0.0f, 0.95f );
	const idVec4 mainColor( 0.96f, 0.99f, 1.0f, 1.0f );

	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );

	for ( int i = 0; i < 3; i++ ) {
		const char *line = lines[ i ];
		if ( line[ 0 ] == '\0' ) {
			continue;
		}

		const float visibleChars = static_cast<float>( Session_CountVisibleSmallChars( line ) );
		const float lineWidth = visibleChars * charWidth;
		const float x = idMath::Floor( ( SCREEN_WIDTH - lineWidth ) * 0.5f );
		const float y = startY + lineAdvance * static_cast<float>( i );
		Session_DrawOutlinedScaledString( x, y, charWidth, charHeight, line, mainColor, outlineColor, charSetMaterial );
	}

	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

/*
================
sessionCaptureDrawGuard_t

The wipe capture and the save preview draw outside UpdateScreen, into a render
crop they push themselves. That is drawing code all the same. Any print inside
it (an fs_debug file lookup, a developer DPrintf, a non-precached decl warning)
offers PacifierUpdate a loading-screen redraw, or refresh-on-print an
UpdateScreen. That frame's BeginFrame resets the crop stack under the capture,
which then copies the wrong rect, and the capture's UnCrop drops the map with
"currentRenderCrop < 1". Holding insideUpdateScreen keeps both out until the
crop is popped, and clears it again if the draw throws.
================
*/
class sessionCaptureDrawGuard_t {
public:
	explicit sessionCaptureDrawGuard_t( idSessionLocal &session ) :
		session( session ), owner( !session.insideUpdateScreen ) {
		session.insideUpdateScreen = true;
	}

	~sessionCaptureDrawGuard_t() {
		// a capture nested in a screen update leaves the flag to that update
		if ( owner ) {
			session.insideUpdateScreen = false;
		}
	}

private:
	idSessionLocal &session;
	bool owner;
};

/*
================
idSessionLocal::StartWipe

Draws and captures the current state, then starts a wipe with that image
================
*/
void idSessionLocal::StartWipe( const char *_wipeMaterial, bool hold ) {
	if ( IsDedicatedServer() ) {
		// Dedicated servers never own a presentation surface to capture for wipes.
		return;
	}
	console->Close();
	wipeToBlack = cvarSystem->GetCVarBool( "ui_retained" ) && !idStr::Icmp( _wipeMaterial, "gfx/wipes/fade" );
	if ( wipeToBlack ) {
		// Keep the live menu/world at native resolution and close it to black
		// before any assets or GUI owners are torn down. No 640x480 capture.
		wipeFadeStarted = Sys_Milliseconds();
		wipeFadeDuration = cvarSystem->GetCVarBool( "ui_retainedReducedMotion" ) ? 80 : 240;
		wipeHold = hold;
		return;
	}

	{
		// ExecuteMapChange captures while the loading screen still redraws on prints
		sessionCaptureDrawGuard_t captureDraw( *this );

		// render the current screen into a texture for the wipe model
		renderSystem->CropRenderSize( 640, 480, true );

		Draw();

		renderSystem->CaptureRenderToImage( "_scratch");
		renderSystem->UnCrop();
	}

	wipeMaterial = declManager->FindMaterial( _wipeMaterial, false );

	wipeStartTic = com_ticNumber;
	const int wipeDurationMsec = idMath::Ftoi( com_wipeSeconds.GetFloat() * 1000.0f + 0.5f );
	wipeStopTic = wipeStartTic + common->GetUserCmdTicsForMsecCeil( wipeDurationMsec );
	wipeHold = hold;
}

/*
================
idSessionLocal::WarmFirstGameFrame

Draws one view into a capture, as a save preview does, while the loading screen
still owns the screen: nothing is presented, and the next loading frame draws
over it. Single player draws the player's view through game->Draw(0).
Multiplayer warms the loaded render world directly with a synthetic camera
inside a valid portal area so render targets, shader/pipeline caches, and
static GPU buffers warm before the first server snapshot arrives.
================
*/
int idSessionLocal::WarmFirstGameFrame() {
#ifdef ID_DEDICATED
	return 0;
#else
	if ( IsDedicatedServer() || !com_loadingWarmFirstFrame.GetBool() ||
			readDemo || timeDemo != TD_NO || com_skipGameDraw.GetBool() || renderSystem == NULL || !renderSystem->IsOpenGLRunning() ) {
		return 0;
	}
	const bool multiplayerWarm = idAsyncNetwork::IsActive() || IsMultiplayer();
	if ( multiplayerWarm && ( rw == NULL || rw->NumAreas() <= 0 ) ) {
		return 0;
	}
	const int start = Sys_Milliseconds();
	{
		sessionCaptureDrawGuard_t warmDraw( *this );
		const int screenW = renderSystem->GetScreenWidth();
		const int screenH = renderSystem->GetScreenHeight();
		sessionRenderCropGuard_t warmCrop( screenW, screenH );
		if ( !multiplayerWarm ) {
			common->SetRenderableGameFrame( true );
			game->Draw( 0 );
		} else {
			renderView_t warmView;
			memset( &warmView, 0, sizeof( warmView ) );
			warmView.x = 0;
			warmView.y = 0;
			warmView.width = SCREEN_WIDTH;
			warmView.height = SCREEN_HEIGHT;
			warmView.fov_x = 90.0f;
			warmView.fov_y = 60.0f;
			warmView.viewaxis.Identity();
			warmView.vieworg.Zero();
			warmView.time = 0;
			warmView.shaderParms[0] = 1.0f;
			warmView.shaderParms[1] = 1.0f;
			warmView.shaderParms[2] = 1.0f;
			warmView.shaderParms[3] = 1.0f;
			if ( rw->PointInArea( warmView.vieworg ) < 0 ) {
				const int numAreas = rw->NumAreas();
				for ( int area = 0; area < numAreas; area++ ) {
					if ( rw->NumPortalsInArea( area ) > 0 ) {
						const exitPortal_t portal = rw->GetPortal( area, 0 );
						if ( portal.w != NULL && portal.w->GetNumPoints() > 0 ) {
							const idVec3 center = portal.w->GetCenter();
							idPlane portalPlane;
							portal.w->GetPlane( portalPlane );
							const idVec3 normal = portalPlane.Normal();
							const idVec3 posA = center + normal * 8.0f;
							const idVec3 posB = center - normal * 8.0f;
							if ( rw->PointInArea( posA ) >= 0 ) {
								warmView.vieworg = posA;
								break;
							}
							if ( rw->PointInArea( posB ) >= 0 ) {
								warmView.vieworg = posB;
								break;
							}
						}
					}
				}
			}
			rw->RenderScene( &warmView );
		}
		// Runs the queued view through the back end without a present.
		renderSystem->CaptureRenderToImage( "_scratch" );
	}
	return Max( 1, Sys_Milliseconds() - start );
#endif
}

/*
================
idSessionLocal::CompleteWipe
================
*/
void idSessionLocal::CompleteWipe() {
	if ( IsDedicatedServer() ) {
		return;
	}
	if ( wipeToBlack ) {
		bool capturedMiddle = false;
		do {
			Session_BeginBlockingLoadPresentationFrame();
			UpdateScreen( true );
			if ( !capturedMiddle && cvarSystem->GetCVarBool( "ui_retainedCaptureLoadFade" ) &&
				 Sys_Milliseconds() - wipeFadeStarted >= wipeFadeDuration / 2 ) {
				capturedMiddle = true;
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "screenshot \"screenshots/loading-fade-middle.tga\"" );
			}
			Sys_Sleep( 1 );
		} while ( Sys_Milliseconds() - wipeFadeStarted < wipeFadeDuration );
		// Present the terminal black frame; the loop's previous frame may have
		// been just short of the deadline. Loading starts only after this swap.
		Session_BeginBlockingLoadPresentationFrame();
		UpdateScreen( true );
		if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) common->Printf( "RETAINED_LOAD_FADE duration=%d terminal=black\n", wipeFadeDuration );
		if ( cvarSystem->GetCVarBool( "ui_retainedCaptureLoadFade" ) ) cmdSystem->BufferCommandText( CMD_EXEC_NOW, "screenshot \"screenshots/loading-fade-black.tga\"" );
		return;
	}
	if ( com_ticNumber == 0 ) {
		// if the async thread hasn't started, we would hang here
		wipeStopTic = 0;
		UpdateScreen( true );
		return;
	}
	while ( com_ticNumber < wipeStopTic ) {
#if ID_CONSOLE_LOCK
		emptyDrawCount = 0;
#endif
		Session_BeginBlockingLoadPresentationFrame();
		UpdateScreen( true );
	}
}

/*
================
idSessionLocal::ShowLoadingGui
================
*/
void idSessionLocal::ShowLoadingGui() {
	if ( IsDedicatedServer() ) {
		// Dedicated servers have no loading GUI or initialized renderer. Map loads
		// must continue directly instead of entering the client presentation loop.
		return;
	}
	// The retained loading screen presents its levelshot alone, its framing
	// parked past the view's edges, and scrolls the framing in once its first
	// frame is up (section 14.17): that frame builds the view and uploads the
	// levelshot, and its cost must not eat the motion. Every path out of here
	// plays it, so the framing can never stay parked.
	const auto frameIn = [this]() {
		if ( retainedLoadingActive && guiLoading != NULL ) {
			guiLoading->HandleNamedEvent( "frameIn" );
		}
	};
	if ( com_ticNumber == 0 ) {
		frameIn();
		return;
	}
	console->Close();

	// introduced in D3XP code. don't think it actually fixes anything, but doesn't hurt either
#if 1
	// Try and prevent the while loop from being skipped over (long hitch on the main thread?)
	const int minShowMsec = idMath::ClampInt( 0, 2000, com_minLoadingGuiMsec.GetInteger() );
	int stop = Sys_Milliseconds() + minShowMsec;
	int force = minShowMsec > 0 ? 2 : 1;
	bool firstFrame = true;
	while ( Sys_Milliseconds() < stop || force-- > 0 ) {
		openQ4_BeginPresentationFrame();
		com_frameTime = common->GetUserCmdTime( com_ticNumber );
		session->Frame();
		session->UpdateScreen( false );
		if ( firstFrame ) {
			firstFrame = false;
			frameIn();
		}
	}
#else
	int stop = com_ticNumber + common->GetUserCmdTicsForMsecCeil( 1000 );
	frameIn();
	while ( com_ticNumber < stop ) {
		openQ4_BeginPresentationFrame();
		com_frameTime = common->GetUserCmdTime( com_ticNumber );
		session->Frame();
		session->UpdateScreen( false );
	}
#endif
}



/*
================
idSessionLocal::ClearWipe
================
*/
void idSessionLocal::ClearWipe( void ) {
	menuStartWipeHeld = false;
	wipeToBlack = false;
	wipeHold = false;
	wipeStopTic = 0;
	wipeStartTic = wipeStopTic + 1;
}

// The start-up view a game start presents (FadeToStartView). File scope: the
// session clears its members across the game-module reload a start can make,
// and the start runs on through it.
static bool sessionStartView = false;
// Draw's run of consecutive frames of the view outside a map change: a run
// this long means nothing followed the start, and the menu comes back.
static int sessionStartViewRunStart = 0, sessionStartViewLastDraw = 0;
static const int SESSION_START_VIEW_IDLE_MSEC = 5000;

/*
================
idSessionLocal::CanPresentStartView
================
*/
bool idSessionLocal::CanPresentStartView() const {
	return !IsDedicatedServer() && cvarSystem->GetCVarBool( "ui_retained" ) &&
		renderSystem != NULL && renderSystem->IsOpenGLRunning();
}

/*
================
idSessionLocal::StartViewActive
================
*/
bool idSessionLocal::StartViewActive() const {
	return sessionStartView;
}

/*
================
idSessionLocal::FadeToStartView

The live screen fades to black, as a level change's does, unless the start-up
view already shows (no menu, no level: the fallback screen draws it).
================
*/
bool idSessionLocal::FadeToStartView( bool reveal ) {
	if ( !CanPresentStartView() ) {
		return false;
	}
	if ( !sessionStartView && ( guiActive != NULL || mapSpawned ) ) {
		StartWipe( "gfx/wipes/fade", true );
		CompleteWipe();
	}
	BeginStartView( reveal );
	return true;
}

/*
================
idSessionLocal::BeginStartView

The black hands over to the start-up view, which opens on black and fades in
by itself (its veil, 240 ms): its first frame presents now. With `reveal` the
fade in plays out here, so the view, not black, stays on screen through a
step that presents nothing.
================
*/
void idSessionLocal::BeginStartView( bool reveal ) {
	ClearWipe();
	const bool fresh = !RetainedUI_HasInitializationView();
	sessionStartView = true;
	sessionStartViewRunStart = 0;
	// Built now, it opens with its entrance. Afterwards it is already up: one
	// built again across a module reload comes back as it is.
	Session_BeginBlockingLoadPresentationFrame();
	UpdateScreen( true );
	RetainedUI_SetInitializationContinues( true );
	if ( reveal && fresh && !cvarSystem->GetCVarBool( "ui_retainedReducedMotion" ) ) {
		const int start = Sys_Milliseconds();
		do {
			Session_BeginBlockingLoadPresentationFrame();
			UpdateScreen( true );
			Sys_Sleep( 1 );
		} while ( Sys_Milliseconds() - start < 260 );
	}
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "START_VIEW begin fresh=%d reveal=%d\n", fresh ? 1 : 0, reveal ? 1 : 0 );
	}
	if ( cvarSystem->GetCVarBool( "ui_retainedCaptureLoadFade" ) ) {
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "screenshot \"screenshots/loading-start-view.tga\"" );
	}
}

/*
================
idSessionLocal::EndStartView
================
*/
void idSessionLocal::EndStartView() {
	if ( sessionStartView && cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "START_VIEW end\n" );
	}
	sessionStartView = false;
	RetainedUI_SetInitializationContinues( false );
}

/*
================
Session_TestGUI_f
================
*/
static void Session_TestGUI_f( const idCmdArgs &args ) {
	sessLocal.TestGUI( args.Argv(1) );
}

#ifndef ID_DEDICATED
// This diagnostic exercises the same semantic browser actions as the menu.
// It neither synthesizes input events nor accepts arbitrary console commands.
static idStr Session_BrowserDiagnosticText( const char *source ) {
	idStr text = source != NULL ? source : "";
	for ( int i = 0; i < text.Length(); ++i ) {
		const unsigned char value = static_cast<unsigned char>( text[ i ] );
		if ( ( value < 32 && value != '\t' ) || value == 127 ) {
			text[ i ] = ' ';
		}
	}
	return text;
}

static void Session_OpenQ4Browser_f( const idCmdArgs &args ) {
	idUserInterface *gui = session->GetActiveGUI();
	if ( gui == NULL || gui != sessLocal.guiMainMenu || gui != sessLocal.guiActive ) {
		common->Printf( "openq4_browser requires the active main menu\n" );
		return;
	}
	const char *verb = args.Argv( 1 );
	if ( args.Argc() == 2 && !idStr::Icmp( verb, "open" ) ) {
		gui->HandleNamedEvent( "main_to_browser" );
		return;
	}
	if ( args.Argc() == 2 && !idStr::Icmp( verb, "report" ) ) {
		int visible = 0;
		const int maximumRows = Min( idAsyncNetwork::client.serverList.Num(), 4096 );
		while ( visible < maximumRows && gui->State().GetString(
			va( "serverList_item_%d", visible ) )[ 0 ] != '\0' ) {
			++visible;
		}
		idStr selectedAddress;
		const bool selected = idAsyncNetwork::client.serverList.GetSelectedAddress( selectedAddress );
		const int reportRows = Min( visible, 256 );
		common->Printf( "BROWSER_STATE discovered=%d visible=%d selected=%d selected_row=%d lan=%d scan=%d truncated=%d\n",
			idAsyncNetwork::client.serverList.Num(), visible, selected,
			gui->State().GetInt( "serverList_sel_0", "-1" ),
			gui->State().GetBool( "lanSet" ),
			static_cast<int>( idAsyncNetwork::client.serverList.GetState() ), visible > reportRows );
		for ( int i = 0; i < reportRows; ++i ) {
			const idStr row = Session_BrowserDiagnosticText(
				gui->State().GetString( va( "serverList_item_%d", i ) ) );
			common->Printf( "BROWSER_ROW index=%d text=%s\n", i, row.c_str() );
		}
		static const char *const details[] = {
			"browser_selected", "server_IP", "server_name", "server_map",
			"server_gameType", "server_passworded", "browser_levelshot",
			"loadNotice", "loadPct", "sortNotice", "filterMod", "browser_count"
		};
		for ( int i = 0; i < static_cast<int>( sizeof( details ) / sizeof( details[ 0 ] ) ); ++i ) {
			const idStr value = Session_BrowserDiagnosticText( gui->State().GetString( details[ i ] ) );
			common->Printf( "BROWSER_DETAIL key=%s value=%s\n", details[ i ], value.c_str() );
		}
		// The server tooltip: whether it shows, its address, and its lists'
		// items, which the lists read until one is missing.
		common->Printf( "BROWSER_TOOLTIP visible=%d ip=%s\n", gui->State().GetBool( "serverinfo_visible" ),
			Session_BrowserDiagnosticText( gui->State().GetString( "server_tooltip_ip" ) ).c_str() );
		static const char *const tooltipLists[] = { "server_tooltip_playerlist", "server_tooltip_settingslist" };
		for ( int list = 0; list < 2; ++list ) {
			for ( int i = 0; i < MAX_ASYNC_CLIENTS; ++i ) {
				const idKeyValue *item = gui->State().FindKey( va( "%s_item_%d", tooltipLists[ list ], i ) );
				if ( item == NULL ) {
					break;
				}
				common->Printf( "BROWSER_TOOLTIP list=%s item=%d value=%s\n", tooltipLists[ list ], i,
					Session_BrowserDiagnosticText( item->GetValue().c_str() ).c_str() );
			}
		}
		static const char *const windows[] = {
			"desktop::curr", "desktop::dest", "desktop::active", "desktop::blockBrowser",
			"p_main::visible", "p_mp_browse::visible", "p_mp_browse::rect",
			"anim_mainOut::notime", "anim_mpBrowseIn::notime"
		};
		for ( int i = 0; i < static_cast<int>( sizeof( windows ) / sizeof( windows[ 0 ] ) ); ++i ) {
			idStr presentation;
			const bool found = gui->GetPresentationValue( windows[ i ], presentation );
			const idStr value = Session_BrowserDiagnosticText( presentation.c_str() );
			common->Printf( "BROWSER_WINDOW key=%s found=%d value=%s\n",
				windows[ i ], found, value.c_str() );
		}
		return;
	}
	if ( args.Argc() == 3 && !idStr::Icmp( verb, "source" ) ) {
		if ( idStr::Icmp( args.Argv( 2 ), "lan" ) && idStr::Icmp( args.Argv( 2 ), "internet" ) ) {
			common->Printf( "openq4_browser source requires lan or internet\n" );
			return;
		}
		gui->SetStateBool( "lanSet", !idStr::Icmp( args.Argv( 2 ), "lan" ) );
		gui->HandleNamedEvent( "showMpBrowse" );
		gui->StateChanged( common->GetPresentationTime() );
		return;
	}
	if ( args.Argc() == 3 && !idStr::Icmp( verb, "select" ) ) {
		const char *number = args.Argv( 2 );
		int row = -1;
		bool valid = !idStr::Cmp( number, "-1" );
		if ( !valid && number[ 0 ] != '\0' ) {
			row = 0;
			valid = true;
			for ( int i = 0; number[ i ] != '\0'; ++i ) {
				if ( number[ i ] < '0' || number[ i ] > '9' || row > 409 ) {
					valid = false;
					break;
				}
				row = row * 10 + number[ i ] - '0';
			}
		}
		if ( !valid || row >= 4096 || ( row >= 0 &&
			( row >= idAsyncNetwork::client.serverList.Num() ||
			  gui->State().GetString( va( "serverList_item_%d", row ) )[ 0 ] == '\0' ) ) ) {
			common->Printf( "openq4_browser select requires an existing visible row or -1\n" );
			return;
		}
		gui->SetStateInt( "serverList_sel_0", row );
		idAsyncNetwork::client.serverList.GUIUpdateSelected();
		gui->StateChanged( common->GetPresentationTime() );
		return;
	}
	if ( args.Argc() == 3 && !idStr::Icmp( verb, "hover" ) ) {
		// The server tooltip without a pointer: a visible row treated as the
		// hovered one, or -1 to follow the pointer again.
		const char *number = args.Argv( 2 );
		int row = -1;
		bool valid = !idStr::Cmp( number, "-1" );
		if ( !valid && number[ 0 ] != '\0' ) {
			row = 0;
			valid = true;
			for ( int i = 0; number[ i ] != '\0'; ++i ) {
				if ( number[ i ] < '0' || number[ i ] > '9' || row > 409 ) {
					valid = false;
					break;
				}
				row = row * 10 + number[ i ] - '0';
			}
		}
		if ( !valid || row >= 4096 ) {
			common->Printf( "openq4_browser hover requires a visible row or -1\n" );
			return;
		}
		idAsyncNetwork::client.serverList.SetHoverOverride( row );
		return;
	}
	if ( args.Argc() == 3 && !idStr::Icmp( verb, "action" ) ) {
		static const char *const actions[] = {
			"InitServerBrowser", "updateServers", "refreshServers", "FilterServers",
			"click_serverList", "connect", "toggleFavorite", "sortFavorite",
			"sortServerName", "sortPlayers", "sortPing", "sortGameType", "sortMap",
			"sortGame", "sortLocked", "sortDed", "sortPB", "sortRepeater",
			"server_clearSort", "filterByNextMod", "filterByPrevMod", "updateFilterByMod"
		};
		for ( int i = 0; i < static_cast<int>( sizeof( actions ) / sizeof( actions[ 0 ] ) ); ++i ) {
			if ( !idStr::Icmp( args.Argv( 2 ), actions[ i ] ) ) {
				sessLocal.HandleMainMenuCommands( actions[ i ] );
				return;
			}
		}
		common->Printf( "openq4_browser action is not a supported browser operation\n" );
		return;
	}
	common->Printf( "usage: openq4_browser open | report | source <lan|internet> | select <visible-row|-1> | hover <visible-row|-1> | action <browser-operation>\n" );
}

static void Session_OpenQ4GuiGet_f( const idCmdArgs &args ) {
	idUserInterface *gui = session->GetActiveGUI();
	if ( args.Argc() != 2 || gui == NULL ) {
		common->Printf( "usage: openq4_guiGet <window::variable> with an active GUI\n" );
		return;
	}
	idStr value;
	if ( !gui->GetPresentationValue( args.Argv( 1 ), value ) ) {
		common->Printf( "openq4_guiGet: unknown GUI variable\n" );
		return;
	}
	common->Printf( "GUI_VALUE %s=%s\n", args.Argv( 1 ), value.c_str() );
}

// Runs a classic GUI window's onAction (or onBackAction with "back") and
// dispatches the command it issues, as a click on the window would, so a
// harness can drive a menu without device input.
static void Session_OpenQ4GuiAction_f( const idCmdArgs &args ) {
	idUserInterface *gui = session->GetActiveGUI();
	const bool back = args.Argc() == 3 && !idStr::Icmp( args.Argv( 2 ), "back" );
	if ( gui == NULL || ( args.Argc() != 2 && !back ) ) {
		common->Printf( "usage: openq4_guiAction <window> [back] with an active classic GUI\n" );
		return;
	}
	idStr command;
	if ( !UI_RunLegacyWindowAction( gui, args.Argv( 1 ), back, command ) ) {
		common->Printf( "openq4_guiAction: %s has no reachable %s\n", args.Argv( 1 ), back ? "onBackAction" : "onAction" );
		return;
	}
	common->Printf( "GUI_ACTION %s%s cmd=%s\n", args.Argv( 1 ), back ? " back" : "", command.c_str() );
	if ( command.Length() ) {
		sessLocal.DispatchCommand( gui, command.c_str() );
	}
}

/*
================
Session_OpenQ4GuiFocus_f

openQ4: openq4_guiFocus [next|previous] steps the active classic GUI's focus
as a menu's Down or Up arrow does and reports where it stands, touching no
device; without an argument it only reports.
================
*/
static void Session_OpenQ4GuiFocus_f( const idCmdArgs &args ) {
	idUserInterface *gui = session->GetActiveGUI();
	const int direction = args.Argc() != 2 ? 0 : !idStr::Icmp( args.Argv( 1 ), "next" ) ? 1 : !idStr::Icmp( args.Argv( 1 ), "previous" ) ? -1 : 0;
	idStr report;
	if ( gui == NULL || args.Argc() > 2 || ( args.Argc() == 2 && direction == 0 ) || !UI_StepLegacyFocus( gui, direction, report ) ) {
		common->Printf( "usage: openq4_guiFocus [next|previous] with an active classic GUI\n" );
		return;
	}
	common->Printf( "GUI_FOCUS %s\n", report.c_str() );
}

void Session_OnScreenKeyboard_f( const idCmdArgs &args );	// Session_menu.cpp

static void Session_RetainedGui_f( const idCmdArgs &args ) {
#ifndef ID_DEDICATED
	// While a retained home screen covers the legacy menu, or the multiplayer
	// card the game's menu, it is the GUI that receives input, so the semantic
	// diagnostics address it.
	idUserInterface* gui = sessLocal.GetActiveGUI();
	if ( sessLocal.guiRetainedHome != NULL && gui == sessLocal.guiMainMenu ) {
		gui = sessLocal.guiRetainedHome;
	} else if ( sessLocal.RetainedMultiplayerCovers() ) {
		gui = sessLocal.guiRetainedMultiplayer;
	}
	// The right stick held at x,y for the given milliseconds: the session turns
	// Player Setup's preview here, and the view scrolls its detail area below.
	if ( args.Argc() == 5 && !idStr::Cmp( args.Argv( 1 ), "stick" ) ) {
		const bool turned = sessLocal.TurnRetainedPlayerSetup( gui, atof( args.Argv( 2 ) ), atof( args.Argv( 4 ) ) * 0.001f );
		common->Printf( "RETAINED_GUI_STICK turned=%d rotation=%.2f\n", turned ? 1 : 0, sessLocal.retainedSetupRotation );
	}
	if ( UI_RetainedDiagnostic( gui, args ) ) {
		sessLocal.DispatchCommand( gui, "openq4-retained-actions" );
		return;
	}
#endif
	common->Printf( "openq4_retainedGui: requires a retained test/active GUI and report | cursor | inspect <id> | textfit <id> <text> | widget <id> | focus <id> | pointer <x> <y> | click | menu <action> <0|1> | stick <x> <y> <msec> | number <begin|replace|select|preedit|input|undo|redo|commit|keep|reload|cancel> <id> [text or offsets] | state <id> <value> | pending <key> <value> | lines <key> <line> [line ...] | presentation <alias> <value> <override:0|1> | event <name> | trigger | update | save | restore\n" );
}

// The summary card's chat field without device input: "<text>" types it with
// the caret at its end, "caret <n>" moves the caret, "stop" stops typing and
// keeps the entry, "send" sends it through the game's chatmessage.
static void Session_SummaryChat_f( const idCmdArgs &args ) {
#ifndef ID_DEDICATED
	if ( !sessLocal.RetainedSummaryCovers() || args.Argc() < 2 ) {
		common->Printf( "usage: openq4_summaryChat <text> | caret <n> | stop | send (while the summary card covers the match summary)\n" );
		return;
	}
	idUserInterface *summary = sessLocal.GetActiveGUI();
	if ( !idStr::Icmp( args.Argv( 1 ), "stop" ) ) {
		sessLocal.EndRetainedSummaryChat( false );
	} else if ( !idStr::Icmp( args.Argv( 1 ), "send" ) ) {
		sessLocal.DispatchCommand( summary, "chatmessage" );
		sessLocal.retainedSummaryCaret = 0;
		sessLocal.PublishRetainedSummaryChat();
	} else if ( !idStr::Icmp( args.Argv( 1 ), "caret" ) && args.Argc() == 3 ) {
		sessLocal.BeginRetainedSummaryChat( false );
		const idStr current = summary->State().GetString( "chattext" );
		int caret = idMath::ClampInt( 0, current.Length(), atoi( args.Argv( 2 ) ) );
		while ( caret > 0 && caret < current.Length() && ( static_cast<unsigned char>( current[ caret ] ) & 0xc0 ) == 0x80 ) {
			caret--;
		}
		sessLocal.retainedSummaryCaret = caret;
		sessLocal.PublishRetainedSummaryChat();
	} else {
		sessLocal.BeginRetainedSummaryChat( false );
		const idStr raw = args.Args( 1, -1 );
		idStr text;
		for ( int i = 0; i < raw.Length(); ) {
			const unsigned char b = static_cast<unsigned char>( raw[ i ] );
			int len = 1;
			if ( b < 0x80 ) {
				len = 1;
			} else if ( ( b & 0xe0 ) == 0xc0 && i + 1 < raw.Length() && ( static_cast<unsigned char>( raw[ i + 1 ] ) & 0xc0 ) == 0x80 ) {
				len = 2;
			} else if ( ( b & 0xf0 ) == 0xe0 && i + 2 < raw.Length() && ( static_cast<unsigned char>( raw[ i + 1 ] ) & 0xc0 ) == 0x80 &&
				( static_cast<unsigned char>( raw[ i + 2 ] ) & 0xc0 ) == 0x80 ) {
				len = 3;
			} else if ( ( b & 0xf8 ) == 0xf0 && i + 3 < raw.Length() && ( static_cast<unsigned char>( raw[ i + 1 ] ) & 0xc0 ) == 0x80 &&
				( static_cast<unsigned char>( raw[ i + 2 ] ) & 0xc0 ) == 0x80 && ( static_cast<unsigned char>( raw[ i + 3 ] ) & 0xc0 ) == 0x80 ) {
				len = 4;
			} else {
				i++;
				continue;
			}
			if ( text.Length() + len > idSessionLocal::RETAINED_SUMMARY_CHAT_LIMIT ) {
				break;
			}
			text.Append( raw.c_str() + i, len );
			i += len;
		}
		summary->SetStateString( "chattext", text.c_str() );
		sessLocal.retainedSummaryCaret = text.Length();
		sessLocal.PublishRetainedSummaryChat();
	}
	common->Printf( "SUMMARY_CHAT typing=%d entry=\"%s\" caret=%d\n", sessLocal.retainedSummaryTyping ? 1 : 0,
		summary->State().GetString( "chattext" ), sessLocal.retainedSummaryCaret );
#endif
}

static void Session_SystemSettings_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		if ( !idStr::Icmp( args.Argv( 1 ), "open" ) ) {
			common->Printf( "OPENQ4_SYSTEM operation=open result=%d\n", sessLocal.OpenSystemSettings() ? 1 : 0 );
			sessLocal.ReportSystemSettings();
			return;
		}
		if ( !idStr::Icmp( args.Argv( 1 ), "back" ) ) {
			common->Printf( "OPENQ4_SYSTEM operation=back result=%d\n", sessLocal.ReturnSystemSettings() ? 1 : 0 );
			sessLocal.ReportSystemSettings();
			return;
		}
		if ( !idStr::Icmp( args.Argv( 1 ), "report" ) ) {
			sessLocal.ReportSystemSettings();
			return;
		}
	}
	common->Printf( "usage: openq4_system open | report | back (requires ui_retained 1 or ui_retainedSystem 1, and the normal main menu)\n" );
}

// Reports the ui_retained gate, the retained screen presenting now and the
// number of live retained views; with the gate off that number stays zero.
static void Session_RetainedStatus_f( const idCmdArgs & ) {
	sessLocal.ReportRetainedScreens();
}

static void Session_OpenQ4GuiSet_f( const idCmdArgs &args ) {
	idUserInterface *gui = session->GetActiveGUI();
	if ( args.Argc() != 3 || gui == NULL ) {
		common->Printf( "usage: openq4_guiSet <window::variable|gui::key> <value> with an active GUI\n" );
		return;
	}
	// gui::<key> is the GUI's own state, a stock list's selection
	// (<list>_sel_0) among it.
	if ( !idStr::Icmpn( args.Argv( 1 ), "gui::", 5 ) && args.Argv( 1 )[5] != '\0' ) {
		gui->SetStateString( args.Argv( 1 ) + 5, args.Argv( 2 ) );
		gui->StateChanged( common->GetPresentationTime() );
		return;
	}
	if ( !gui->SetPresentationValue( args.Argv( 1 ), args.Argv( 2 ) ) ) {
		common->Printf( "openq4_guiSet: unknown GUI variable\n" );
		return;
	}
	gui->StateChanged( common->GetPresentationTime() );
}

static void Session_GuiEvent_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		return;
	}

	idUserInterface *activeGui = session->GetActiveGUI();
	if ( activeGui == NULL ) {
		return;
	}

	const char *eventName = args.Args( 1, -1 );
	if ( eventName == NULL || eventName[0] == '\0' ) {
		return;
	}

	activeGui->HandleNamedEvent( eventName );
	sessLocal.PumpApplicationActions( activeGui );
}
#endif

/*
================
idSessionLocal::TestGUI
================
*/
void idSessionLocal::TestGUI( const char *guiName ) {
	// The name can point into the current test instance. Stage a distinct view
	// before releasing it, and retain the live test if replacement fails.
	const idStr path( guiName != NULL ? guiName : "" );
	idUserInterface *next = NULL;
	if ( !path.IsEmpty() ) {
		next = uiManager->FindGui( path, true, true, false );
		if ( next == NULL ) { return; }
	}
	idUserInterface *previous = guiTest;
	openq4::NativeInputBeforeSessionChange();
	guiTest = NULL;
	if ( previous != NULL && previous != guiActive ) {
		previous->Activate( false, common->GetPresentationTime() );
		PumpApplicationActions( previous );
		uiManager->DeAlloc( previous );
	}
	openq4::NativeInputBeforeSessionChange();
	guiTest = next;
	if ( guiTest != NULL ) {
		guiTest->Activate( true, common->GetPresentationTime() );
		PumpApplicationActions( guiTest );
	}
}

/*
================
FindUnusedFileName
================
*/
static idStr FindUnusedFileName( const char *format ) {
	int i;
	char	filename[1024];

	for ( i = 0 ; i < 999 ; i++ ) {
		idStr::snPrintf( filename, sizeof( filename ), format, i );
		int len = fileSystem->ReadFile( filename, NULL, NULL );
		if ( len <= 0 ) {
			return filename;	// file doesn't exist
		}
	}

	return filename;
}

/*
================
Session_DemoShot_f
================
*/
static void Session_DemoShot_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		idStr filename = FindUnusedFileName( "demos/shot%03i.demo" );
		sessLocal.DemoShot( filename );
	} else {
		sessLocal.DemoShot( va( "demos/shot_%s.demo", args.Argv(1) ) );
	}
}

#ifndef ID_DEDICATED
/*
================
Session_RecordDemo_f
================
*/
static void Session_RecordDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		idStr filename = FindUnusedFileName( "demos/demo%03i.demo" );
		sessLocal.StartRecordingRenderDemo( filename );
	} else {
		sessLocal.StartRecordingRenderDemo( va( "demos/%s.demo", args.Argv(1) ) );
	}
}

/*
================
Session_CompressDemo_f
================
*/
static void Session_CompressDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		sessLocal.CompressDemoFile( va( "%d", DEMO_SCHEME_BLOCKS ), args.Argv(1) );
	} else if ( args.Argc() == 3 ) {
		sessLocal.CompressDemoFile( args.Argv(2), args.Argv(1) );
	} else {
		common->Printf( "use: compressDemo <file> [scheme]\n"
			"writes <file>_compressed.demo; scheme 4 (the default) is the block container every\n"
			"recording now uses, 0 to 3 the older streams: none, LZW, LZSS, Huffman\n" );
	}
}

/*
================
Session_StopRecordingDemo_f
================
*/
static void Session_StopRecordingDemo_f( const idCmdArgs &args ) {
	sessLocal.StopRecordingRenderDemo();
}

/*
================
Session_PlayDemo_f
================
*/
static void Session_PlayDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() >= 2 ) {
		sessLocal.StartPlayingRenderDemo( va( "demos/%s", args.Argv(1) ) );
	}
}

/*
================
Session_TimeDemo_f
================
*/
static void Session_TimeDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() >= 2 ) {
		// openQ4 MP-22: a multi-view demo, a recording of one player's view or a
		// Quake 4 1.4.2 network demo times as well
		if ( idStr( args.Argv( 1 ) ).CheckExtension( ".mvd" ) || openq4_retail::IsRetailNetDemoName( args.Argv( 1 ) ) ) {
			// openQ4 MP-26: under the campaign it was recorded with
			bool refused = false;
			if ( !idMultiViewDemo::PrepareRecordedCampaign( args, args.Argv( 1 ), refused ) ) {
				idAsyncNetwork::multiViewDemo.StartTimeDemo( args.Argv( 1 ), false );
			}
			return;
		}
		sessLocal.TimeRenderDemo( va( "demos/%s", args.Argv(1) ), ( args.Argc() > 2 ) );
	}
}

/*
================
Session_TimeDemoQuit_f
================
*/
static void Session_TimeDemoQuit_f( const idCmdArgs &args ) {
	if ( args.Argc() >= 2 && ( idStr( args.Argv( 1 ) ).CheckExtension( ".mvd" ) ||
			openq4_retail::IsRetailNetDemoName( args.Argv( 1 ) ) ) ) {
		// openQ4 MP-26: under the campaign it was recorded with
		bool refused = false;
		if ( !idMultiViewDemo::PrepareRecordedCampaign( args, args.Argv( 1 ), refused ) ) {
			idAsyncNetwork::multiViewDemo.StartTimeDemo( args.Argv( 1 ), true );
		}
		return;
	}
	sessLocal.TimeRenderDemo( va( "demos/%s", args.Argv(1) ) );
	if ( sessLocal.timeDemo == TD_YES ) {
		// this allows hardware vendors to automate some testing
		sessLocal.timeDemo = TD_YES_THEN_QUIT;
	}
}

/*
================
Session_AVIDemo_f
================
*/
static void Session_AVIDemo_f( const idCmdArgs &args ) {
	sessLocal.AVIRenderDemo( va( "demos/%s", args.Argv(1) ) );
}

/*
================
Session_AVIGame_f
================
*/
static void Session_AVIGame_f( const idCmdArgs &args ) {
	sessLocal.AVIGame( args.Argv(1) );
}

/*
================
Session_AVICmdDemo_f
================
*/
static void Session_AVICmdDemo_f( const idCmdArgs &args ) {
	sessLocal.AVICmdDemo( args.Argv(1) );
}

/*
================
Session_WriteCmdDemo_f
================
*/
static void Session_WriteCmdDemo_f( const idCmdArgs &args ) {
	if ( args.Argc() == 1 ) {
		idStr	filename = FindUnusedFileName( "demos/cmdDemo%03i.cdemo" );
		sessLocal.WriteCmdDemo( filename );
	} else if ( args.Argc() == 2 ) {
		sessLocal.WriteCmdDemo( va( "demos/%s.cdemo", args.Argv( 1 ) ) );
	} else {
		common->Printf( "usage: writeCmdDemo [demoName]\n" );
	}
}

/*
================
Session_PlayCmdDemo_f
================
*/
static void Session_PlayCmdDemo_f( const idCmdArgs &args ) {
	sessLocal.StartPlayingCmdDemo( args.Argv(1) );
}

/*
================
Session_TimeCmdDemo_f
================
*/
static void Session_TimeCmdDemo_f( const idCmdArgs &args ) {
	sessLocal.TimeCmdDemo( args.Argv(1) );
}
#endif

/*
================
Session_Disconnect_f
================
*/
static void Session_Disconnect_f( const idCmdArgs &args ) {
	// An Arena match left during its end-of-match ceremony was already decided:
	// record and report that result, as skipping the ceremony would.
	if ( arenaCampaign.FinishDecidedResult() ) {
		return;
	}
	// An Arena match left part way through returns to its own browser with a
	// report, not to the title screen. Read the token before AbortMatch clears it.
	const int arenaToken = arenaCampaign.ActiveMatchToken();
	arenaCampaign.AbortMatch();
	sessLocal.Stop();
	sessLocal.StartMenu();
	if ( soundSystem ) {
		soundSystem->SetMute( false );
	}
	if ( arenaToken != 0 ) {
		arenaCampaign.ReportAbandoned( arenaToken );
	}
}

#ifdef ID_DEMO_BUILD
/*
================
Session_EndOfDemo_f
================
*/
static void Session_EndOfDemo_f( const idCmdArgs &args ) {
	sessLocal.Stop();
	sessLocal.StartMenu();
	if ( soundSystem ) {
		soundSystem->SetMute( false );
	}
	if ( sessLocal.guiActive ) {
		sessLocal.guiActive->HandleNamedEvent( "endOfDemo" );
	}
}
#endif

#ifndef ID_DEDICATED
/*
================
Session_ExitCmdDemo_f
================
*/
static void Session_ExitCmdDemo_f( const idCmdArgs &args ) {
	if ( !sessLocal.cmdDemoFile ) {
		common->Printf( "not reading from a cmdDemo\n" );
		return;
	}
	fileSystem->CloseFile( sessLocal.cmdDemoFile );
	common->Printf( "Command demo exited at logIndex %i\n", sessLocal.logIndex );
	sessLocal.cmdDemoFile = NULL;
}
#endif

/*
================
idSessionLocal::StartRecordingRenderDemo
================
*/
void idSessionLocal::StartRecordingRenderDemo( const char *demoName ) {
	if ( IsRenderDemoRecording() ) {
		// allow it to act like a toggle
		StopRecordingRenderDemo();
		return;
	}

	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::StartRecordingRenderDemo: no name specified\n" );
		return;
	}
	if ( IsDedicatedServer() ) {
		common->Printf( "Dedicated servers cannot record render demos.\n" );
		return;
	}
	if ( readDemo != NULL || cmdDemoFile != NULL ) {
		common->Printf( "Stop demo playback before recording a demo.\n" );
		return;
	}

	console->Close();

	renderDemoRecordPath = demoName;
	renderDemoRecordFrames = 0;
	renderDemoRecordTimeUS = 0;
	renderDemoRecordStartMsec = Sys_Milliseconds();
	renderDemoRecordSegments.Clear();
	renderDemoNextSegmentReason.Clear();
	renderDemoRecordHealthMsec = Sys_Milliseconds();

	if ( mapSpawned && !insideExecuteMapChange ) {
		// if we are in a map already, dump the current state
		BeginRenderDemoSegment( "start" );
	} else {
		// From the title or between levels: the next single-player level starts
		// the recording, so a campaign can be recorded from its first frame. The
		// file opens with that level, so nothing is left behind if none comes.
		renderDemoRecordState = RENDER_DEMO_RECORD_ARMED;
		renderDemoNextSegmentReason = "start";
		common->Printf( "will record to %s once the next level loads\n", renderDemoRecordPath.c_str() );
	}
}

/*
================
idSessionLocal::OpenRenderDemoRecordFile

Opens the recording's file with its first level: the stream version and the
header that tells playback which content to load and how long a frame is.
================
*/
bool idSessionLocal::OpenRenderDemoRecordFile() {
	renderDemoRecordFile = new idDemoFile;
	if ( !renderDemoRecordFile->OpenForWriting( renderDemoRecordPath.c_str() ) ) {
		common->Printf( "error opening %s\n", renderDemoRecordPath.c_str() );
		delete renderDemoRecordFile;
		renderDemoRecordFile = NULL;
		return false;
	}

	renderDemoRecordFile->WriteInt( DS_VERSION );
	renderDemoRecordFile->WriteInt( OPENQ4_RENDERDEMO_CURRENT_VERSION );

	// What playback needs to find the right content and keep time across levels.
	idDict header;
	header.Set( "game", fileSystem->GetActiveGameDir() );
	header.Set( "campaign", FS_AwakeningActive() ? "awakening" : "quake4" );
	header.Set( "mode", idAsyncNetwork::IsActive() ? "multiplayer" : "singleplayer" );
	header.SetInt( "userCmdHz", common->GetUserCmdHz() );
	header.SetInt( "skill", cvarSystem->GetCVarInteger( "g_skill" ) );
	header.Set( "build", ENGINE_VERSION );
	renderDemoRecordFile->WriteInt( DS_SESSION );
	renderDemoRecordFile->WriteInt( DSC_HEADER );
	renderDemoRecordFile->WriteDict( header );

	common->Printf( "recording to %s\n", renderDemoRecordFile->GetName() );
	return true;
}

/*
================
idSessionLocal::StopRecordingRenderDemo

Ends a recording cleanly: the stream's DSC_END record, then the raw summary
the demo library reads. A recording that never reached a level holds no
frames, so its file is removed instead of left unplayable.
================
*/
void idSessionLocal::StopRecordingRenderDemo() {
	if ( !IsRenderDemoRecording() ) {
		common->Printf( "idSessionLocal::StopRecordingRenderDemo: not recording\n" );
		return;
	}
	if ( renderDemoRecordFile == NULL ) {
		// still armed: no level began, so no file was ever opened
		common->Printf( "cancelled recording %s before any level loaded.\n", renderDemoRecordPath.c_str() );
		renderDemoRecordState = RENDER_DEMO_RECORD_IDLE;
		renderDemoRecordPath.Clear();
		renderDemoNextSegmentReason.Clear();
		renderDemoRecordSegments.Clear();
		renderDemoRecordFrames = 0;
		return;
	}
	if ( renderDemoRecordState == RENDER_DEMO_RECORD_RECORDING ) {
		sw->StopWritingDemo();
		rw->StopWritingDemo();
	}
	writeDemo = NULL;
	renderDemoRecordState = RENDER_DEMO_RECORD_IDLE;

	idDemoFile *file = renderDemoRecordFile;
	renderDemoRecordFile = NULL;
	const idStr path = renderDemoRecordPath;
	renderDemoRecordPath.Clear();
	renderDemoNextSegmentReason.Clear();

	if ( renderDemoRecordSegments.Num() == 0 || renderDemoRecordFrames <= 0 ) {
		file->Close();
		delete file;
		fileSystem->RemoveFile( path.c_str() );
		renderDemoRecordSegments.Clear();
		common->Printf( "stopped recording %s: no level was recorded, so the file was removed.\n", path.c_str() );
		return;
	}

	// the last frame's time, where the timeline ends
	const int durationMS = static_cast<int>( Min( renderDemoRecordTimeUS / 1000, static_cast<int64>( idMath::INT_MAX ) ) );
	idDict end;
	end.SetInt( "frames", renderDemoRecordFrames );
	end.SetInt( "segments", renderDemoRecordSegments.Num() );
	end.SetInt( "durationMS", durationMS );
	file->WriteInt( DS_SESSION );
	file->WriteInt( DSC_END );
	file->WriteDict( end );

	idDict summary;
	summary.SetInt( "version", OPENQ4_RENDERDEMO_CURRENT_VERSION );
	summary.SetInt( "frames", renderDemoRecordFrames );
	summary.SetInt( "durationMS", durationMS );
	summary.SetInt( "userCmdHz", common->GetUserCmdHz() );
	summary.SetInt( "segments", renderDemoRecordSegments.Num() );
	summary.Set( "game", fileSystem->GetActiveGameDir() );
	for ( int i = 0; i < renderDemoRecordSegments.Num(); i++ ) {
		const renderDemoSegment_t &segment = renderDemoRecordSegments[i];
		// v13 appends the start time, which earlier readers never look for
		summary.Set( va( "segment%d", i ), va( "%d %s %s %s %d", segment.startFrame, segment.reason.c_str(),
			segment.map.c_str(), segment.entityFilter.IsEmpty() ? "-" : segment.entityFilter.c_str(),
			segment.startMS >= 0 ? segment.startMS : durationMS ) );
	}
	const double streamMB = file->StreamBytesWritten() / ( 1024.0 * 1024.0 );
	const bool summarized = file->CloseWithTrailer( summary );
	// the file is whole now: its blocks, the one that ends it and the summary
	const double fileMB = file->BytesWritten() / ( 1024.0 * 1024.0 );
	delete file;
	common->Printf( "stopped recording %s: %d frames, %d s over %d segment%s, %.1f MB of stream in a %.1f MB file%s.\n", path.c_str(),
		renderDemoRecordFrames, durationMS / 1000,
		renderDemoRecordSegments.Num(), renderDemoRecordSegments.Num() == 1 ? "" : "s",
		streamMB, fileMB,
		summarized ? "" : "; it could not be finished cleanly and is kept as an interrupted recording" );
	renderDemoRecordSegments.Clear();
	renderDemoRecordFrames = 0;
	renderDemoRecordTimeUS = 0;
}

/*
================
idSessionLocal::StopPlayingRenderDemo

Reports timeDemo numbers and finishes any avi recording
================
*/
void idSessionLocal::StopPlayingRenderDemo() {
	FinishRenderDemoSeek();
	if ( !readDemo ) {
		timeDemo = TD_NO;
		return;
	}

	// Record the stop time before doing anything that could be time consuming 
	int timeDemoStopTime = Sys_Milliseconds();

	EndAVICapture();

	readDemo->Close();

	sw->StopAllSounds();
	SetPlayingSoundWorld( menuSoundWorld );

	// the file is already closed, so name it from the session
	common->Printf( "stopped playing %s.\n", activeRenderDemoName.c_str() );
	delete readDemo;
	readDemo = NULL;
	CloseRenderDemoLevelLoad();
	renderDemoFrameClock = false;
	renderDemoPlaySegments.Clear();
	renderDemoPlaySegment = -1;
	renderDemoPlayTimeline.entries.Clear();
	renderDemoPlayTimelineValid = false;
	renderDemoSeekJumpEntry = -1;
	activeRenderDemoName.Clear();
	renderDemoPaused = false;
	renderDemoSeeking = false;
	renderDemoStepPending = false;
	renderDemoFramePayloadPending = false;
	renderDemoPlaybackRate = 1.0f;
	renderDemoTimedFrames = false;
	renderDemoPendingFrameDeltaUS = -1;
	renderDemoPlayRealClockUS = -1.0;
	if ( sw != NULL ) {
		sw->SetSlowmoSpeed( 1.0f );
		if ( sw->IsPaused() ) {
			sw->UnPause();
		}
	}

	if ( timeDemo ) {
		// report the stats
		float	demoSeconds = ( timeDemoStopTime - timeDemoStartTime ) * 0.001f;
		float	demoFPS = numDemoFrames / demoSeconds;
		idStr	message = va( "%i frames rendered in %3.1f seconds = %3.1f fps\n", numDemoFrames, demoSeconds, demoFPS );

		common->Printf( "%s", message.c_str() );
		if ( timeDemo == TD_YES_THEN_QUIT ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
		} else {
			soundSystem->SetMute( true );
			MessageBox( MSG_OK, message, "Time Demo Results", true );
			soundSystem->SetMute( false );
		}
		timeDemo = TD_NO;
	}
}

/*
================
idSessionLocal::DemoShot

A demoShot is a single frame demo
================
*/
void idSessionLocal::DemoShot( const char *demoName ) {
	StartRecordingRenderDemo( demoName );

	// force draw one frame
	UpdateScreen();

	StopRecordingRenderDemo();
}

/*
================
idSessionLocal::StartPlayingRenderDemo
================
*/
void idSessionLocal::StartPlayingRenderDemo( idStr demoName ) {
	if ( IsDedicatedServer() ) {
		// Nothing would show it, and the playback stops the server.
		common->Printf( "Dedicated servers cannot play demos.\n" );
		return;
	}
	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::StartPlayingRenderDemo: no name specified\n" );
		return;
	}
	demoName.DefaultFileExtension( ".demo" );

	// A campaign demo needs the content of the campaign it was recorded in;
	// refuse before tearing down whatever is running.
	idStr refusal;
	if ( !Session_RenderDemoContentMatches( demoName.c_str(), refusal ) ) {
		common->Warning( "Render demo '%s' cannot play here: %s", demoName.c_str(), refusal.c_str() );
		return;
	}
	if ( IsRenderDemoRecording() ) {
		// One file cannot be recorded while another plays into the same worlds.
		StopRecordingRenderDemo();
	}

	int cachedDuration =
		!renderDemoDurationName.IsEmpty() && !renderDemoDurationName.Icmp( demoName )
			? renderDemoKnownDurationMS : -1;
	const bool restoreDemoMenu = guiDemoMenu != NULL && guiActive == guiDemoMenu;
	const bool restoreMuteOnFailure = soundSystem->IsMuted();

	// make sure localSound / GUI intro music shuts up
	sw->StopAllSounds();
	sw->PlayShaderDirectly( "", 0 );	
	menuSoundWorld->StopAllSounds();
	menuSoundWorld->PlayShaderDirectly( "", 0 );

	// exit any current game
	Stop();

	// automatically put the console away
	console->Close();

	// bring up the loading screen manually, since demos won't
	// call ExecuteMapChange()
// jmarshall - quake 4 loading gui
	guiLoading = uiManager->FindGui( "guis/loading/generic.gui", true, false, true );
// jmarshall end
	guiLoading->SetStateString( "demo", common->GetLanguageDict()->GetString( "#str_02087" ) );
	readDemo = new idDemoFile;
	if ( !readDemo->OpenForReading( demoName ) ) {
		common->Printf( "couldn't open %s\n", demoName.c_str() );
		delete readDemo;
		readDemo = NULL;
		Stop();
		StartMenu();
		soundSystem->SetMute( restoreMuteOnFailure );
		return;
	}
	activeRenderDemoName = demoName;
	levelResourcesLoaded = true;
	// A campaign demo's summary gives its duration and level starts up front.
	ResetRenderDemoPlaybackSession();
	if ( renderDemoPlayHeader.GetInt( "durationMS", "-1" ) >= 0 ) {
		cachedDuration = renderDemoPlayHeader.GetInt( "durationMS" );
		renderDemoDurationName = demoName;
	}
	renderDemoPaused = false;
	renderDemoSeekRestartPending = false;
	renderDemoSeekRestartPresentationPending = false;
	renderDemoSeekJumpEntry = -1;
	renderDemoSeekWorkDeferred = false;
	renderDemoStepPending = false;
	renderDemoFramePayloadPending = false;
	renderDemoPlaybackRate = 1.0f;
	renderDemoTimedFrames = false;
	renderDemoFrameTimeUS = 0;
	renderDemoPrevFrameTimeUS = 0;
	renderDemoPendingFrameDeltaUS = -1;
	renderDemoPlayClockUS = 0.0;
	renderDemoPlayRealClockUS = -1.0;
	renderDemoStartViewTime = 0;
	renderDemoKnownDurationMS = cachedDuration;
	renderDemoSeekDeadlineMS = 0;
	SetPlayingSoundWorld( sw );
	if ( sw != NULL ) {
		sw->SetSlowmoSpeed( 1.0f );
		if ( sw->IsPaused() ) {
			sw->UnPause();
		}
	}

	openq4::NativeInputBeforeSessionChange();
	insideExecuteMapChange = true;
	UpdateScreen();
	openq4::NativeInputBeforeSessionChange();
	insideExecuteMapChange = false;
	guiLoading->SetStateString( "demo", "" );

	// setup default render demo settings
	// that's default for <= legacy engine v1.1
	renderdemoVersion = 1;
	savegameVersion = 16;
	// a retail stream reads its 2D model in the legacy layout (renderdemoVersion
	// 0) and paces its frames by their view times
	memset( &retailPortalSkyPending, 0, sizeof( retailPortalSkyPending ) );
	memset( &retailPortalSkyView, 0, sizeof( retailPortalSkyView ) );
	retailLastFrameViewTime = -1;
	if ( readDemo->IsRetailRenderStream() ) {
		renderdemoVersion = 0;
		renderDemoTimedFrames = true;
		// its timeline is its frames', which keeps counting across level changes
		renderDemoFrameClock = true;
	}

	numDemoFrames = 0;
	memset( &currentDemoRenderView, 0, sizeof( currentDemoRenderView ) );
	// The first successfully decoded render view replaces this sentinel.
	// It lets the EOF compatibility path distinguish a complete legacy
	// demoShot from a truncated stream that never supplied a usable view.
	demoTimeOffset = idMath::INT_MIN;
	AdvanceRenderDemo( true );
	if ( readDemo == NULL || numDemoFrames != 1 ||
		 demoTimeOffset == idMath::INT_MIN ) {
		if ( readDemo != NULL ) {
			common->Warning( "Render demo '%s' did not contain a complete first frame",
				demoName.c_str() );
			Stop();
			StartMenu( false );
		}
		return;
	}
	renderDemoStartViewTime = currentDemoRenderView.time;

	// the first frame is on screen; the next one is due after its own duration
	SyncRenderDemoPlayClock();
	timeDemoStartTime = Sys_Milliseconds();
	if ( restoreDemoMenu && guiDemoMenu != NULL ) {
		// The menu chooses its visual mode in onActivate, so publish the current
		// playback state before the synchronous SetGUI activation.
		UpdateDemoMenuGui();
		SetGUI( guiDemoMenu, NULL );
		UpdateDemoMenuGui();
	}
}

/*
================
idSessionLocal::DrawRetailPortalSky

A retail render demo records the portal-sky view the frame drew before its
main view; playback draws it the same way, as the game does.
================
*/
void idSessionLocal::DrawRetailPortalSky() {
	if ( readDemo != NULL && readDemo->IsRetailRenderStream() && retailPortalSkyView.time != 0 ) {
		rw->RenderScene( &retailPortalSkyView, RF_DEFER_COMMAND_SUBMIT | RF_PORTAL_SKY );
	}
}

/*
================
idSessionLocal::TimeRenderDemo
================
*/
void idSessionLocal::TimeRenderDemo( const char *demoName, bool twice ) {
	idStr demo = demoName;
	const bool restoreMuteOnFailure = soundSystem->IsMuted();
	
	// no sound in time demos
	soundSystem->SetMute( true );

	StartPlayingRenderDemo( demo );
	
	if ( twice && readDemo ) {
		// cycle through once to precache everything
		guiLoading->SetStateString( "demo", common->GetLanguageDict()->GetString( "#str_04852" ) );
		guiLoading->StateChanged( common->GetPresentationTime() );
		while ( readDemo ) {
			openq4::NativeInputBeforeSessionChange();
			insideExecuteMapChange = true;
			UpdateScreen();
			openq4::NativeInputBeforeSessionChange();
			insideExecuteMapChange = false;
			AdvanceRenderDemo( true );
		}
		guiLoading->SetStateString( "demo", "" );
		StartPlayingRenderDemo( demo );
	}
	

	if ( !readDemo ) {
		soundSystem->SetMute( restoreMuteOnFailure );
		return;
	}

	timeDemo = TD_YES;
}


/*
================
idSessionLocal::BeginAVICapture
================
*/
void idSessionLocal::BeginAVICapture( const char *demoName ) {
	idStr name = demoName;
	name.ExtractFileBase( aviDemoShortName );
	// a video at the game's rate over com_aviDemoTics, through the ordinary
	// video capture (com_video*): the session steps exactly that many tics,
	// and a render demo exactly that interval, per recorded frame
	if ( !VideoCapture_Start( aviDemoShortName.c_str(), com_aviDemoTics.GetInteger() ) ) {
		return;
	}
	aviCaptureMode = true;
	aviDemoFrameCount = 0;
	aviTicStart = 0;
}

/*
================
idSessionLocal::EndAVICapture
================
*/
void idSessionLocal::EndAVICapture() {
	if ( !aviCaptureMode ) {
		return;
	}

	VideoCapture_Stop();

	aviCaptureMode = false;
}


/*
================
idSessionLocal::AVIRenderDemo
================
*/
void idSessionLocal::AVIRenderDemo( const char *_demoName ) {
	idStr	demoName = _demoName;	// copy off from va() buffer

	StartPlayingRenderDemo( demoName );
	if ( !readDemo ) {
		return;
	}

	BeginAVICapture( demoName.c_str() ) ;
	// capture from here on steps a fixed interval, from the middle of one
	SyncRenderDemoPlayClock();

	// I don't understand why I need to do this twice, something
	// strange with the nvidia swapbuffers?
	UpdateScreen();
}

/*
================
idSessionLocal::AVICmdDemo
================
*/
void idSessionLocal::AVICmdDemo( const char *demoName ) {
	StartPlayingCmdDemo( demoName );

	BeginAVICapture( demoName ) ;
}

/*
================
idSessionLocal::AVIGame

Start AVI recording the current game session
================
*/
void idSessionLocal::AVIGame( const char *demoName ) {
	if ( aviCaptureMode ) {
		EndAVICapture();
		return;
	}
	if ( VideoCapture_Active() ) {
		common->Printf( "Already recording video (stopVideo ends it).\n" );
		return;
	}

	if ( !mapSpawned ) {
		common->Printf( "No map spawned.\n" );
	}

	if ( !demoName || !demoName[0] ) {
		idStr filename = FindUnusedFileName( "demos/game%03i.game" );
		demoName = filename.c_str();

		// write a one byte stub .game file just so the FindUnusedFileName works,
		fileSystem->WriteFile( demoName, demoName, 1 );
	}

	BeginAVICapture( demoName ) ;
}

/*
================
idSessionLocal::CompressDemoFile
================
*/
void idSessionLocal::CompressDemoFile( const char *scheme, const char *demoName ) {
	idStr	fullDemoName = "demos/";
	fullDemoName += demoName;
	fullDemoName.DefaultFileExtension( ".demo" );
	idStr compressedName = fullDemoName;
	compressedName.StripFileExtension();
	compressedName.Append( "_compressed.demo" );

	const int targetScheme = idStr::IsNumeric( scheme ) ? atoi( scheme ) : -1;
	if ( targetScheme < DEMO_SCHEME_NONE || targetScheme > DEMO_SCHEME_BLOCKS ) {
		common->Printf( "compressDemo: scheme must be 0 to %d\n", DEMO_SCHEME_BLOCKS );
		return;
	}
	const int savedCompression = cvarSystem->GetCVarInteger( "com_compressDemos" );
	const bool savedPreload = cvarSystem->GetCVarBool( "com_preloadDemos" );
	cvarSystem->SetCVarBool( "com_preloadDemos", false );
	// a copy in the block container is always packed
	cvarSystem->SetCVarInteger( "com_compressDemos", 1 );

	idDemoFile demoread, demowrite;
	const bool opened = demoread.OpenForReading( fullDemoName );
	if ( !opened ) {
		common->Printf( "Could not open %s for reading\n", fullDemoName.c_str() );
	} else if ( !demowrite.OpenForRepacking( compressedName, targetScheme ) ) {
		common->Printf( "Could not open %s for writing\n", compressedName.c_str() );
		demoread.Close();
	} else {
		common->SetRefreshOnPrint( true );
		common->Printf( "Compressing %s to %s...\n", fullDemoName.c_str(), compressedName.c_str() );

		bool copied = true;
		if ( targetScheme == DEMO_SCHEME_BLOCKS && demoread.IsBlockStream() ) {
			// block for block: the copy keeps the frames, times and level starts
			copied = demowrite.CopyBlocksFrom( demoread );
		} else {
			static const int bufferSize = 65535;
			static char buffer[bufferSize];
			int bytesRead;
			while ( 0 != ( bytesRead = demoread.Read( buffer, bufferSize ) ) ) {
				demowrite.Write( buffer, bytesRead );
				common->Printf( "." );
			}
			copied = !demowrite.WriteFailed();
		}

		demoread.Close();
		// A campaign demo's summary sits outside its stream; carry it over so
		// the library still describes the copy. A source without one was cut
		// short, and so is its copy.
		idDict summary;
		bool closed = true;
		if ( copied && idDemoFile::ReadTrailer( fullDemoName.c_str(), summary ) ) {
			closed = demowrite.CloseWithTrailer( summary );
		} else {
			demowrite.Close();
		}
		common->Printf( copied && closed ? "Done\n" : "The copy is incomplete: the source is damaged or the disk is full\n" );
		common->SetRefreshOnPrint( false );
	}

	cvarSystem->SetCVarBool( "com_preloadDemos", savedPreload );
	cvarSystem->SetCVarInteger( "com_compressDemos", savedCompression );

}


/*
===============
idSessionLocal::StartNewGame
===============
*/
void idSessionLocal::StartNewGame( const char *mapName, bool devmap, const char *entityFilter ) {
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot start singleplayer games.\n" );
	return;
#else
	if ( IsDedicatedServer() ) {
		common->Printf( "Dedicated servers cannot start singleplayer games.\n" );
		return;
	}
	idStr normalizedMapName;
	idStr normalizedEntityFilter;
	Session_NormalizeMapPathAndEntityFilter( mapName, entityFilter, normalizedMapName, normalizedEntityFilter );
	if ( normalizedMapName.Length() == 0 ) {
		return;
	}

	if ( idAsyncNetwork::server.IsActive() ) {
		common->Printf("Server running, use si_map / serverMapRestart\n");
		return;
	}
	if ( idAsyncNetwork::client.IsActive() ) {
		common->Printf("Client running, disconnect from server first\n");
		return;
	}

	const char *activeModule = cvarSystem->GetCVarString( "com_activeGameModule" );
	if ( idStr::Icmp( activeModule, "game_sp" ) != 0 ) {
		// The module reload comes first and presents nothing while it tears the
		// interface down: the menu goes to the start-up view before it.
		FadeToStartView( true );
		cvarSystem->SetCVarString( "si_gameType", "singleplayer" );
		cvarSystem->SetCVarString( "com_nextGameModule", "game_sp" );
		idCmdArgs reloadArgs;
		reloadArgs.AppendArg( "openq4_startSingleplayer" );
		reloadArgs.AppendArg( normalizedMapName.c_str() );
		reloadArgs.AppendArg( devmap ? "1" : "0" );
		reloadArgs.AppendArg( normalizedEntityFilter.c_str() );
		reloadArgs.AppendArg( va( "%d", cvarSystem->GetCVarInteger( "g_skill" ) ) );
		reloadArgs.AppendArg( cvarSystem->GetCVarBool( "g_turboMode" ) ? "1" : "0" );
		cmdSystem->SetupReloadGameModule( reloadArgs );
		return;
	}

	// clear the userInfo so the player starts out with the defaults
	mapSpawnData.userInfo[0].Clear();
	mapSpawnData.persistentPlayerInfo[0].Clear();
	mapSpawnData.userInfo[0] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );

	mapSpawnData.serverInfo.Clear();
	mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
	mapSpawnData.serverInfo.Set( "si_gameType", "singleplayer" );
	Session_ApplyEntityFilterToServerInfo( mapSpawnData.serverInfo, normalizedEntityFilter.c_str() );

	// set the devmap key so any play testing items will be given at
	// spawn time to set approximately the right weapons and ammo
	if(devmap) {
		mapSpawnData.serverInfo.Set( "devmap", "1" );
	}

	mapSpawnData.syncedCVars.Clear();
	mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );

	MoveToNewMap( normalizedMapName.c_str() );
	if ( com_WriteSingleDeclFile.GetBool() ) {
		Frame();
		UpdateScreen( true );
		declManager->WriteDeclFile();
	}
#endif
}

/*
===============
idSessionLocal::GetAutoSaveName
===============
*/
idStr idSessionLocal::GetAutoSaveName( const char *mapName ) const {
	const char *entityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	if ( entityFilter[0] != '\0' ) {
		return va( "Autosave %s %s", mapName, entityFilter );
	}
	return va( "Autosave %s", mapName );
}

#ifndef ID_DEDICATED
/*
===============
Session_ReadSaveGameLoadout

Reads only a savegame's header: the loadout each player carried when it was
written. Fails unless the save belongs to expectedMap.
===============
*/
static bool Session_ReadSaveGameLoadout( const idStr &savePath, const char *expectedMap, idDict loadout[MAX_ASYNC_CLIENTS] ) {
	const idStr game = cvarSystem->GetCVarString( "fs_game" );
	idFile *file = fileSystem->OpenFileRead( savePath, true, game.Length() ? game.c_str() : NULL );
	if ( file == NULL ) {
		return false;
	}

	idStr gameName, saveMap, entityFilter;
	int version = 0;
	bool valid = Session_ReadSaveGameString( file, gameName, MAX_STRING_CHARS, "game name", savePath.c_str() ) &&
		Session_IsSupportedSaveGameName( gameName ) &&
		Session_ReadSaveGameInt( file, version, "version", savePath.c_str() ) &&
		Session_IsCompatibleSaveGameVersion( version ) &&
		Session_ReadSaveGameString( file, saveMap, MAX_STRING_CHARS, "map name", savePath.c_str() );
	if ( valid && Session_SaveGameHeaderUsesEntityFilter( gameName ) ) {
		valid = Session_ReadSaveGameString( file, entityFilter, MAX_STRING_CHARS, "entity filter", savePath.c_str() );
	}
	for ( int i = 0; valid && i < MAX_ASYNC_CLIENTS; i++ ) {
		valid = Session_ReadSaveGameDict( file, loadout[i], va( "persistent player info %d", i ), savePath.c_str() );
	}
	fileSystem->CloseFile( file );

	if ( valid ) {
		idStr normalizedSaveMap, normalizedExpectedMap, unusedFilter;
		Session_NormalizeMapPathAndEntityFilter( saveMap.c_str(), "", normalizedSaveMap, unusedFilter, false );
		Session_NormalizeMapPathAndEntityFilter( expectedMap, "", normalizedExpectedMap, unusedFilter, false );
		valid = normalizedSaveMap.Icmp( normalizedExpectedMap ) == 0;
	}
	return valid;
}
#endif

/*
===============
idSessionLocal::RestartLevelAtSkill

Restarts the running single-player level from its beginning at a difficulty.
Loading a save would bring back the difficulty it was written with, and a map
picks its enemies, items and their health as it spawns, so only a fresh spawn
gives a new difficulty its full effect. The player gets back the loadout they
entered the level with, read from the level's start autosave - the slot the
death screen's Restart loads. Without one, the loadout from the last save or
level start is kept.
===============
*/
bool idSessionLocal::RestartLevelAtSkill( int skill ) {
#ifdef ID_DEDICATED
	common->Printf( "Dedicated servers cannot restart single-player levels.\n" );
	return false;
#else
	if ( !mapSpawned || IsMultiplayer() || IsDemoPlaybackActive() ) {
		common->Printf( "restartLevel: only a running single-player level can be restarted\n" );
		return false;
	}
	const idStr mapName = mapSpawnData.serverInfo.GetString( "si_map" );
	if ( mapName.IsEmpty() ) {
		common->Printf( "restartLevel: no current map\n" );
		return false;
	}
	skill = idMath::ClampInt( 0, 4, skill );

	idStr autoSave = GetAutoSaveName( mapName.c_str() );
	ScrubSaveGameFileName( autoSave );
	autoSave.SetFileExtension( ".save" );
	const idStr autoSavePath = idStr( "savegames/" ) + autoSave;
	idDict loadout[MAX_ASYNC_CLIENTS];
	if ( Session_ReadSaveGameLoadout( autoSavePath, mapName.c_str(), loadout ) ) {
		for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			mapSpawnData.persistentPlayerInfo[i] = loadout[i];
		}
		common->Printf( "restartLevel: %s at skill %d with the loadout from %s\n", mapName.c_str(), skill, autoSavePath.c_str() );
	} else {
		common->Printf( "restartLevel: %s at skill %d; no usable %s, so the loadout from the last save or level start is kept\n",
			mapName.c_str(), skill, autoSavePath.c_str() );
	}

	cvarSystem->SetCVarInteger( "g_skill", skill );
	// Reloading the same map keeps lastCheckPoint, and a checkpoint written
	// before now holds the old difficulty. Dying should reload the fresh start
	// autosave instead.
	lastCheckPoint = -1;
	if ( renderDemoRecordState == RENDER_DEMO_RECORD_RECORDING ) {
		renderDemoNextSegmentReason = "restart";
	}
	MoveToNewMap( mapName.c_str() );
	return true;
#endif
}

/*
===============
idSessionLocal::MoveToNewMap

Leaves the existing userinfo and serverinfo
===============
*/
void idSessionLocal::MoveToNewMap( const char *mapName ) {
	idStr normalizedMapName;
	idStr embeddedEntityFilter;
	// Preserve filters already chosen by map/devmap/session-command callers.
	Session_NormalizeMapPathAndEntityFilter( mapName, "", normalizedMapName, embeddedEntityFilter, false );
	if ( normalizedMapName.Length() == 0 ) {
		return;
	}
	if ( embeddedEntityFilter.Length() > 0 ) {
		Session_ApplyEntityFilterToServerInfo( mapSpawnData.serverInfo, embeddedEntityFilter.c_str() );
	}
	mapSpawnData.serverInfo.Set( "si_map", normalizedMapName.c_str() );

	ExecuteMapChange();

	if ( !mapSpawnData.serverInfo.GetBool("devmap") ) {
		// Autosave at the beginning of the level
		SaveGame( NULL, ST_AUTO );
	}
	// openQ4: the level is a reached chapter of its campaign.
	RecordCampaignChapter();

	SetGUI( NULL, NULL );
}

/*
==============
SaveCmdDemoFromFile
==============
*/
void idSessionLocal::SaveCmdDemoToFile( idFile *file ) {

	mapSpawnData.serverInfo.WriteToFileHandle( file );

	for ( int i = 0 ; i < MAX_ASYNC_CLIENTS ; i++ ) {
		mapSpawnData.userInfo[i].WriteToFileHandle( file );
		mapSpawnData.persistentPlayerInfo[i].WriteToFileHandle( file );
	}

	file->Write( &mapSpawnData.mapSpawnUsercmd, sizeof( mapSpawnData.mapSpawnUsercmd ) );

	if ( numClients < 1 ) {
		numClients = 1;
	}
	file->Write( loggedUsercmds, numClients * logIndex * sizeof( loggedUsercmds[0] ) );
}

/*
==============
idSessionLocal::LoadCmdDemoFromFile
==============
*/
static bool Session_ReadCmdDemoCString(
	idFile *file,
	idStr &string,
	const int headerStart,
	idStr &error ) {
	string.Clear();
	for ( int len = 0; len < MAX_STRING_CHARS; len++ ) {
		if ( file->Tell() < headerStart ||
			 file->Tell() - headerStart >= SESSION_MAX_CMD_DEMO_HEADER_BYTES ) {
			error = "command-demo header exceeds the supported size";
			string.Clear();
			return false;
		}
		char ch = '\0';
		if ( file->Read( &ch, 1 ) != 1 ) {
			error = "truncated command-demo dictionary string";
			string.Clear();
			return false;
		}
		if ( ch == '\0' ) {
			return true;
		}
		string += ch;
	}
	error = "unterminated command-demo dictionary string";
	string.Clear();
	return false;
}

static bool Session_ReadCmdDemoDict(
	idFile *file,
	idDict &dict,
	const int headerStart,
	int &totalKeyValues,
	idStr &error ) {
	dict.Clear();
	int count = 0;
	if ( file->ReadInt( count ) != sizeof( count ) ) {
		error = "truncated command-demo dictionary count";
		return false;
	}
	if ( count < 0 || count > SESSION_MAX_CMD_DEMO_DICT_KV ||
		 totalKeyValues > SESSION_MAX_CMD_DEMO_TOTAL_KV - count ) {
		error = va( "invalid command-demo dictionary count %d", count );
		return false;
	}
	totalKeyValues += count;

	for ( int i = 0; i < count; i++ ) {
		idStr key;
		idStr value;
		if ( !Session_ReadCmdDemoCString( file, key, headerStart, error ) ||
			 !Session_ReadCmdDemoCString( file, value, headerStart, error ) ) {
			dict.Clear();
			return false;
		}
		dict.Set( key, value );
	}
	return true;
}

static bool Session_ParseCmdDemoHeader(
	idFile *file,
	mapSpawnData_t &parsed,
	idStr &error ) {
	error.Clear();
	if ( file == NULL || file->Length() <= 0 ) {
		error = "empty command-demo file";
		return false;
	}

	const int headerStart = file->Tell();
	if ( headerStart < 0 ) {
		error = "invalid command-demo file position";
		return false;
	}

	int totalKeyValues = 0;
	if ( !Session_ReadCmdDemoDict(
			file, parsed.serverInfo, headerStart, totalKeyValues, error ) ) {
		return false;
	}
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( !Session_ReadCmdDemoDict(
				file, parsed.userInfo[i], headerStart, totalKeyValues, error ) ||
			 !Session_ReadCmdDemoDict(
				file, parsed.persistentPlayerInfo[i],
				headerStart, totalKeyValues, error ) ) {
			return false;
		}
	}

	const int spawnCommandBytes =
		static_cast<int>( sizeof( parsed.mapSpawnUsercmd ) );
	if ( file->Tell() < headerStart ||
		 file->Tell() - headerStart >
			SESSION_MAX_CMD_DEMO_HEADER_BYTES - spawnCommandBytes ||
		 file->Length() - file->Tell() < spawnCommandBytes ||
		 file->Read( parsed.mapSpawnUsercmd, spawnCommandBytes ) != spawnCommandBytes ) {
		error = "truncated command-demo map user commands";
		return false;
	}

	const int commandBytes = file->Length() - file->Tell();
	if ( commandBytes < static_cast<int>( sizeof( logCmd_t ) ) ) {
		error = "command demo contains no complete command frames";
		return false;
	}
	if ( commandBytes % static_cast<int>( sizeof( logCmd_t ) ) != 0 ) {
		error = "command-demo command stream is truncated or ABI-incompatible";
		return false;
	}
	return true;
}

bool idSessionLocal::LoadCmdDemoFromFile( idFile *file, idStr &error ) {
	mapSpawnData_t parsed;
	if ( !Session_ParseCmdDemoHeader( file, parsed, error ) ) {
		return false;
	}

	mapSpawnData.serverInfo = parsed.serverInfo;
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.userInfo[i] = parsed.userInfo[i];
		mapSpawnData.persistentPlayerInfo[i] = parsed.persistentPlayerInfo[i];
	}
	memcpy( mapSpawnData.mapSpawnUsercmd,
		parsed.mapSpawnUsercmd, sizeof( mapSpawnData.mapSpawnUsercmd ) );
	return true;
}

bool idSessionLocal::ValidateCmdDemoFile( const char *path, idStr &error ) {
	error.Clear();
	idFile *file = fileSystem->OpenFileRead( path, false );
	if ( file == NULL ) {
		error = "command-demo file not found";
		return false;
	}
	mapSpawnData_t parsed;
	const bool valid = Session_ParseCmdDemoHeader( file, parsed, error );
	fileSystem->CloseFile( file );
	return valid;
}

/*
==============
idSessionLocal::WriteCmdDemo

Dumps the accumulated commands for the current level.
This should still work after disconnecting from a level
==============
*/
void idSessionLocal::WriteCmdDemo( const char *demoName, bool save ) {
	
	if ( !demoName[0] ) {
		common->Printf( "idSessionLocal::WriteCmdDemo: no name specified\n" );
		return;
	}

	idStr statsName;
	if (save) {
		statsName = demoName;
		statsName.StripFileExtension();
		statsName.DefaultFileExtension(".stats");
	}

	common->Printf( "writing save data to %s\n", demoName );

	idFile *cmdDemoFile = fileSystem->OpenFileWrite( demoName );
	if ( !cmdDemoFile ) {
		common->Printf( "Couldn't open for writing %s\n", demoName );
		return;
	}

	if ( save ) {
		cmdDemoFile->Write( &logIndex, sizeof( logIndex ) );
	}
	
	SaveCmdDemoToFile( cmdDemoFile );

	if ( save ) {
		idFile *statsFile = fileSystem->OpenFileWrite( statsName );
		if ( statsFile ) {
			statsFile->Write( &statIndex, sizeof( statIndex ) );
			statsFile->Write( loggedStats, numClients * statIndex * sizeof( loggedStats[0] ) );
			fileSystem->CloseFile( statsFile );
		}
	}

	fileSystem->CloseFile( cmdDemoFile );
}

/*
===============
idSessionLocal::FinishCmdLoad
===============
*/
void idSessionLocal::FinishCmdLoad() {
}

/*
===============
idSessionLocal::StartPlayingCmdDemo
===============
*/
void idSessionLocal::StartPlayingCmdDemo(const char *demoName) {
	if ( IsDedicatedServer() ) {
		// A command demo replays a single-player game.
		common->Printf( "Dedicated servers cannot play demos.\n" );
		return;
	}
	// exit any current game
	Stop();

	idStr fullDemoName = "demos/";
	fullDemoName += demoName;
	if ( fullDemoName.Length() < 6 ||
		 idStr::Icmp( fullDemoName.c_str() + fullDemoName.Length() - 6, ".cdemo" ) != 0 ) {
		fullDemoName += ".cdemo";
	}
	cmdDemoFile = fileSystem->OpenFileRead(fullDemoName);

	if ( cmdDemoFile == NULL ) {
		common->Printf( "Couldn't open %s\n", fullDemoName.c_str() );
		StartMenu( false );
		return;
	}

// jmarshall - quake 4 loading gui
	guiLoading = uiManager->FindGui("guis/loading/generic.gui", true, false, true);
// jmarshall end
	//cmdDemoFile->Read(&loadGameTime, sizeof(loadGameTime));

	idStr error;
	if ( !LoadCmdDemoFromFile( cmdDemoFile, error ) ) {
		common->Warning( "Rejected command demo '%s': %s",
			fullDemoName.c_str(), error.c_str() );
		fileSystem->CloseFile( cmdDemoFile );
		cmdDemoFile = NULL;
		StartMenu( false );
		return;
	}

	// start the map
	ExecuteMapChange();

	cmdDemoFile = fileSystem->OpenFileRead(fullDemoName);

	// have to do this twice as the execmapchange clears the cmddemofile
	if ( cmdDemoFile == NULL || !LoadCmdDemoFromFile( cmdDemoFile, error ) ) {
		common->Warning( "Could not restart command demo '%s' after map load: %s",
			fullDemoName.c_str(),
			cmdDemoFile == NULL ? "file not found" : error.c_str() );
		Stop();
		StartMenu( false );
		return;
	}

	// run one frame to get the view angles correct
	RunGameTic();
}

/*
===============
idSessionLocal::TimeCmdDemo
===============
*/
void idSessionLocal::TimeCmdDemo( const char *demoName ) {
	StartPlayingCmdDemo( demoName );
	ClearWipe();
	UpdateScreen();

	int		startTime = Sys_Milliseconds();
	int		count = 0;
	int		minuteStart, minuteEnd;
	float	sec;

	// run all the frames in sequence
	minuteStart = startTime;

	while( cmdDemoFile ) {
		RunGameTic();
		count++;

		if ( count / 3600 != ( count - 1 ) / 3600 ) {
			minuteEnd = Sys_Milliseconds();
			sec = ( minuteEnd - minuteStart ) / 1000.0;
			minuteStart = minuteEnd;
			common->Printf( "minute %i took %3.1f seconds\n", count / 3600, sec );
			UpdateScreen();
		}
	}

	int		endTime = Sys_Milliseconds();
	sec = ( endTime - startTime ) / 1000.0;
	common->Printf( "%i seconds of game, replayed in %5.1f seconds\n", count / 60, sec );
}

/*
===============
idSessionLocal::UnloadMap

Performs cleanup that needs to happen between maps, or when a
game is exited.
Exits with mapSpawned = false
===============
*/
void idSessionLocal::UnloadMap() {
	FinishPendingSave( true );
	RetainedUI_Close();
	// Parses a level's loads never took.
	UI_RetainedPrefetchClear();
	CloseSystemSettings();
	UI_SettingsLevelUnloaded();
	EndRetainedSummaryChat( true );
	RetireRetainedMultiplayer( false );
	retainedPauseStrogg = -1;
	guiRetainedReleasing = NULL;
	retainedReleaseUntil = 0;
	retainedMultiplayerTarget = NULL;
	retainedMultiplayerUncovered = false;
	retainedMultiplayerHandoff = -1;
	retainedMultiplayerHandoffUntil = 0;
	retainedMpPreferencesParent = NULL;
	retainedMpPreferencesParentHandle = NULL;
	ClearRetainedLoadingHold();
	// A level-load generation owns worker-visible file handles and immutable
	// staging buffers. Join it before any game, render-world, renderer-module,
	// or filesystem state used by the outgoing map can be destroyed.
	fileSystem->CancelLevelLoadCache();
	if ( renderSystem != NULL ) {
		renderSystem->ResetGpuFrameTiming( "session unload" );
	}
	StopPlayingRenderDemo();

	// Before teardown, so the outgoing level's deletions are not recorded.
	if ( renderDemoRecordState == RENDER_DEMO_RECORD_RECORDING ) {
		if ( idAsyncNetwork::IsActive() ) {
			// A multiplayer recording keeps its historical one-map scope.
			StopRecordingRenderDemo();
		} else {
			// A single-player recording runs on through level transitions,
			// save loads, death reloads and restarts; the next level starts a
			// new segment, and Stop() ends it at the menu.
			SuspendRenderDemoRecording();
		}
	}

	if ( com_showFramePacing.GetInteger() >= 2 && framePacingStats.valid ) {
		Session_PrintFramePacingSummary( framePacingStats, " final" );
	}

	// Stop the game sound world before the entities that own its emitters are
	// destroyed. ~idEntity frees its emitter without stopping it, and a freed
	// emitter is only recycled once its channel list is empty, so every looping
	// sound from the outgoing session otherwise survives into the next one.
	// idSessionLocal::Stop() already does this, which is why quitting to the
	// menu first was clean while loading a savegame over a live map was not.
	if ( soundSystem ) {
		soundSystem->StopAllSounds( SOUNDWORLD_GAME );
	}

	// end the current map in the game
	if ( game ) {
		game->MapShutdown();
	}

	if ( cmdDemoFile ) {
		fileSystem->CloseFile( cmdDemoFile );
		cmdDemoFile = NULL;
	}

	// drop every render entity/light the outgoing session registered, matching
	// the original engine's teardown order; InitFromMap's same-map retain path
	// frees them too, but only after the next map has already begun loading
	if ( rw ) {
		rw->FreeDefs();
	}

	// Clear remaining game-world sound emitters and reset transient audio
	// modifiers (slowmo, underwater, envirosuit, class fades) now that every
	// game entity and render def referencing them has been destroyed.
	if ( sw ) {
		sw->StopAllSounds();
		sw->ClearAllSoundEmitters();
		sw->SetSlowmoSpeed( 1.0f );
		sw->SetEnviroSuit( false );
		sw->SetUnderwater( false );
		for ( int c = 0; c < SOUND_MAX_CLASSES; c++ ) {
			sw->FadeSoundClasses( c, 0.0f, 0.0f );
		}
		if ( sw->IsPaused() ) {
			sw->UnPause();
		}
	}

	iamTheDukeActive = false;
	objectiveFailed = false;
	mapSpawned = false;
}

/*
===============
Session_BuildLevelLoadCacheSettings

Only settings that can alter source selection, decoded CPU data, image/sample
policy, or renderer-owned cache payloads belong here.  Display-only settings
must not cause manifest churn.
===============
*/
static void Session_BuildLevelLoadCacheSettings( idStr &settings ) {
	static const char *const settingNames[] = {
		"com_binaryRead",
		"r_renderer",
		"r_actualRenderer",
		"r_mergeModelSurfaces",
		"r_slopVertex",
		"r_slopTexCoord",
		"r_slopNormal",
		"r_useNewSkinning",
		"r_useFastSkinning",
		"r_forceConvertMD5R",
		"r_convertMD5toMD5R",
		"r_convertStaticToMD5R",
		"r_convertProcToMD5R",
		"r_pbrMaterials",
		"image_downSize",
		"image_downSizeLimit",
		"image_downSizeSpecular",
		"image_downSizeSpecularLimit",
		"image_downSizeBump",
		"image_downSizeBumpLimit",
		"image_ignoreHighQuality",
		"image_picmip",
		"image_picmipFilter",
		"image_picmipMinSize",
		"image_usePrecompressedTextures",
		"s_useCompression",
		"sys_lang"
	};
	settings = "level-load-settings-v2;";
	for ( unsigned int i = 0; i < sizeof( settingNames ) / sizeof( settingNames[ 0 ] ); i++ ) {
		settings += settingNames[ i ];
		settings += '=';
		settings += cvarSystem->GetCVarString( settingNames[ i ] );
		settings += ';';
	}
}

/*
===============
The retained loading screen's phase line (section 14.17)

The loader's phases in order, each shown with its place among them. While the
renderer loads its model and image queues, the queue's own count replaces the
place, and Ready reports the load time.
===============
*/
enum {
	RETAINED_LOAD_IDLE,
	RETAINED_LOAD_MAP,
	RETAINED_LOAD_WORLD,
	RETAINED_LOAD_ASSETS,
	RETAINED_LOAD_FINISHING,
	RETAINED_LOAD_READY
};
static const int RETAINED_LOAD_PHASES = RETAINED_LOAD_FINISHING;
static const char *const retainedLoadPhaseNames[] = { "", "#str_200040", "#str_230032", "#str_230033", "#str_230034", "#str_230035" };

void idSessionLocal::SetRetainedLoadingPhase( int phase, const char *count ) {
	if ( !retainedLoadingActive || guiLoading == NULL || phase < RETAINED_LOAD_IDLE || phase > RETAINED_LOAD_READY ) {
		return;
	}
	retainedLoadingPhase = phase;
	retainedLoadingLoaded = retainedLoadingTotal = -1;
	idStr place;
	if ( count != NULL ) {
		place = count;
	} else if ( phase != RETAINED_LOAD_IDLE && phase <= RETAINED_LOAD_PHASES ) {
		place = va( "%d/%d", phase, RETAINED_LOAD_PHASES );
	}
	guiLoading->SetStateString( "loading_phase", phase != RETAINED_LOAD_IDLE ?
		common->GetLanguageDict()->GetString( retainedLoadPhaseNames[ phase ] ) : "" );
	guiLoading->SetStateString( "loading_count", place.c_str() );
	guiLoading->StateChanged( common->GetPresentationTime() );
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "RETAINED_LOADING_PHASE phase=%d count=%s\n", phase, place.c_str() );
	}
}

void idSessionLocal::PublishRetainedLoadingCount() {
	if ( !retainedLoadingActive || guiLoading == NULL || !loadingAssetQueueActive ) {
		return;
	}
	if ( retainedLoadingPhase != RETAINED_LOAD_ASSETS ) {
		SetRetainedLoadingPhase( RETAINED_LOAD_ASSETS );
	}
	if ( loadingAssetQueueLoaded == retainedLoadingLoaded && loadingAssetQueueTotal == retainedLoadingTotal ) {
		return;
	}
	retainedLoadingLoaded = loadingAssetQueueLoaded;
	retainedLoadingTotal = loadingAssetQueueTotal;
	guiLoading->SetStateString( "loading_count", va( "%d/%d", loadingAssetQueueLoaded, loadingAssetQueueTotal ) );
}

// The multiplayer arsenal holds this many kinds of item, as the stock row does.
static const int RETAINED_ARSENAL_ICONS = 20;

// The item icons are colour-coded materials (hud.mtr's icon guides): one stage
// drawing the icon image tinted by constant red, green and blue. The retained
// screen draws images, not materials, so it takes the stage's image and tint;
// anything else is drawn by its own name, untinted.
static void Session_ResolveTintedIcon( const char *icon, idStr &image, float tint[3] ) {
	image = icon;
	image.StripFileExtension();
	tint[0] = tint[1] = tint[2] = 1.0f;
	const idMaterial *material = declManager->FindMaterial( icon, false );
	if ( material == NULL || material->GetState() == DS_DEFAULTED || material->GetTextLength() <= 0 ) {
		return;
	}
	const int length = material->GetTextLength();
	idTempArray<char> text( length + 1 );
	material->GetText( text.Ptr() );
	idLexer src( text.Ptr(), static_cast<int>( strlen( text.Ptr() ) ), icon,
		LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES | LEXFL_NOWARNINGS );
	idToken token;
	idStr map;
	float colour[3] = { 1.0f, 1.0f, 1.0f };
	int depth = 0;
	int stages = 0;
	while ( src.ReadToken( &token ) ) {
		if ( token == "{" ) {
			stages += ++depth == 2 ? 1 : 0;
		} else if ( token == "}" ) {
			--depth;
		} else if ( depth == 2 && ( !token.Icmp( "map" ) ) ) {
			if ( src.ReadTokenOnLine( &token ) ) {
				map = token;
			}
		} else if ( depth == 2 && ( !token.Icmp( "red" ) || !token.Icmp( "green" ) || !token.Icmp( "blue" ) ) ) {
			const int channel = !token.Icmp( "red" ) ? 0 : !token.Icmp( "green" ) ? 1 : 2;
			idToken value;
			if ( src.ReadTokenOnLine( &value ) && value.type == TT_NUMBER ) {
				colour[channel] = idMath::ClampFloat( 0.0f, 1.0f, value.GetFloatValue() );
			}
		}
	}
	if ( stages != 1 || map.Length() == 0 || !UI_RetainedImageSource( map.c_str() ) ) {
		return;
	}
	image = map;
	image.StripFileExtension();
	tint[0] = colour[0];
	tint[1] = colour[1];
	tint[2] = colour[2];
}

void idSessionLocal::PublishRetainedLoadingIcon( int index, const char *icon ) {
	// The multiplayer arsenal (section 14.17): each kind of item as it spawns,
	// fading in over 150 ms in its color code.
	if ( !retainedLoadingActive || guiLoading == NULL || icon == NULL || icon[0] == '\0' || index < 1 ||
			index > RETAINED_ARSENAL_ICONS ) {
		return;
	}
	idStr image;
	float tint[3];
	Session_ResolveTintedIcon( icon, image, tint );
	guiLoading->SetStateString( va( "load_icon_src_%d", index ), UI_RetainedImageSource( image.c_str() ) ? image.c_str() : "" );
	guiLoading->SetStateFloat( va( "load_icon_r_%d", index ), tint[0] );
	guiLoading->SetStateFloat( va( "load_icon_g_%d", index ), tint[1] );
	guiLoading->SetStateFloat( va( "load_icon_b_%d", index ), tint[2] );
	guiLoading->StateChanged( common->GetPresentationTime() );
	guiLoading->HandleNamedEvent( va( "arsenal%d", index ) );
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "RETAINED_LOADING_ARSENAL %d %s %.2f %.2f %.2f\n", index, image.c_str(), tint[0], tint[1], tint[2] );
	}
}

// Single player loading tips (section 14.17): localized one- or two-line
// tips run under a TIP tag in the band's leading part while the level loads,
// changing every 6 s; the continue prompt takes the band once it is ready.
// The document cross-fades its two slots over 250 ms (tipA, tipB).
static const char *const RETAINED_LOADING_TIPS[] = {
	"#str_230052", "#str_230053", "#str_230054", "#str_230055", "#str_230056", "#str_230057", "#str_230058", "#str_230059", "#str_230060", "#str_230061", "#str_230062", "#str_230063", "#str_230064", "#str_230065", "#str_230066", "#str_230067", "#str_230068", "#str_230069"
};
static const int RETAINED_LOADING_TIP_MSEC = 6000;

void idSessionLocal::PublishRetainedLoadingTip( bool first ) {
	if ( !retainedLoadingActive || guiLoading == NULL || guiLoading->State().GetBool( "loading_mp" ) ) {
		return;
	}
	const int now = common->GetPresentationTime();
	const int count = static_cast<int>( sizeof( RETAINED_LOADING_TIPS ) / sizeof( RETAINED_LOADING_TIPS[0] ) );
	if ( first ) {
		// Each load starts somewhere else in the list.
		retainedLoadingTip = static_cast<int>( static_cast<unsigned>( Sys_Milliseconds() ) % static_cast<unsigned>( count ) );
		retainedLoadingTipSlot = 0;
		guiLoading->SetStateString( "loading_tip_b", "" );
	} else {
		if ( retainedLoadingTip < 0 || now - retainedLoadingTipAt < RETAINED_LOADING_TIP_MSEC ) {
			return;
		}
		retainedLoadingTip = ( retainedLoadingTip + 1 ) % count;
		retainedLoadingTipSlot ^= 1;
	}
	retainedLoadingTipAt = now;
	guiLoading->SetStateString( retainedLoadingTipSlot ? "loading_tip_b" : "loading_tip_a", RETAINED_LOADING_TIPS[ retainedLoadingTip ] );
	guiLoading->StateChanged( now );
	guiLoading->HandleNamedEvent( retainedLoadingTipSlot ? "tipB" : "tipA" );
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "RETAINED_LOADING_TIP index=%d key=%s\n", retainedLoadingTip, RETAINED_LOADING_TIPS[ retainedLoadingTip ] );
	}
}

// Player- or server-supplied text for a retained screen: Quake 4's ^ color,
// icon and command escapes, control bytes and malformed UTF-8 are dropped, a
// line break past maxLines lines reads as a space, at most maxBytes bytes are
// kept (never splitting a character), and text that would read as a #str_ key
// stays literal. The console turns backslashes into slashes, so a cvar can
// carry no typed line break; the card wraps the text itself. The Join Game
// page's server rows read the same way.
idStr Session_RetainedPlayerText( const char *text, int maxBytes, int maxLines ) {
	idStr plain = text != NULL ? text : "";
	plain.RemoveEscapes();
	idStr out;
	int lines = 1;
	for ( int i = 0; i < plain.Length(); i++ ) {
		const unsigned char c = static_cast<unsigned char>( plain[ i ] );
		// A break past the last line, and a tab, read as a space.
		if ( c == '\n' || c == '\t' ) {
			const char last = out.Length() > 0 ? out[ out.Length() - 1 ] : '\n';
			if ( c != '\t' && lines < maxLines && last != '\n' ) {
				lines++;
				out += '\n';
			} else if ( last != '\n' && last != ' ' && out.Length() < maxBytes ) {
				out += ' ';
			}
			continue;
		}
		// Controls, stray continuation bytes and malformed sequences are
		// dropped, and so are spaces that would start a line.
		if ( c < 0x20 || c == 0x7f || ( c >= 0x80 && c < 0xc0 ) || c >= 0xf8 ||
			( c == ' ' && ( out.Length() == 0 || out[ out.Length() - 1 ] == '\n' ) ) ) {
			continue;
		}
		const int length = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
		bool whole = i + length <= plain.Length();
		for ( int byte = 1; whole && byte < length; byte++ ) {
			whole = ( static_cast<unsigned char>( plain[ i + byte ] ) & 0xc0 ) == 0x80;
		}
		if ( !whole ) {
			continue;
		}
		if ( out.Length() + length > maxBytes ) {
			break;
		}
		out.Append( plain.c_str() + i, length );
		i += length - 1;
	}
	while ( out.Length() > 0 && ( out[ out.Length() - 1 ] == '\n' || out[ out.Length() - 1 ] == ' ' ) ) {
		out.CapLength( out.Length() - 1 );
	}
	if ( idStr::Icmpn( out.c_str(), "#str_", 5 ) == 0 ) {
		out.Insert( ' ', 0 );
	}
	return out;
}

idStr Session_RetainedColoredText( const char *text, int maxBytes, int maxLines ) {
	idStr colored = text != NULL ? text : "";
	colored.RemoveEscapes( S_ESCAPE_ICON | S_ESCAPE_COMMAND );
	idStr out;
	int lines = 1;
	bool lineStart = true;
	for ( int i = 0; i < colored.Length(); i++ ) {
		if ( colored[ i ] == '^' ) {
			int escType = 0;
			const int escLen = idStr::IsEscape( colored.c_str() + i, &escType );
			if ( escLen > 0 ) {
				if ( ( escType & ( S_ESCAPE_COLOR | S_ESCAPE_COLORINDEX ) ) != 0 ) {
					if ( out.Length() + escLen > maxBytes ) {
						break;
					}
					out.Append( colored.c_str() + i, escLen );
				}
				i += escLen - 1;
				continue;
			}
		}
		const unsigned char c = static_cast<unsigned char>( colored[ i ] );
		if ( c == '\n' || c == '\t' ) {
			const char last = out.Length() > 0 ? out[ out.Length() - 1 ] : '\n';
			if ( c != '\t' && lines < maxLines && !lineStart ) {
				if ( out.Length() + 1 > maxBytes ) {
					break;
				}
				lines++;
				out += '\n';
				lineStart = true;
			} else if ( !lineStart && last != ' ' && out.Length() < maxBytes ) {
				out += ' ';
			}
			continue;
		}
		if ( c < 0x20 || c == 0x7f || ( c >= 0x80 && c < 0xc0 ) || c >= 0xf8 ||
			( c == ' ' && lineStart ) ) {
			continue;
		}
		const int length = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
		bool whole = i + length <= colored.Length();
		for ( int byte = 1; whole && byte < length; byte++ ) {
			whole = ( static_cast<unsigned char>( colored[ i + byte ] ) & 0xc0 ) == 0x80;
		}
		if ( !whole ) {
			continue;
		}
		if ( out.Length() + length > maxBytes ) {
			break;
		}
		out.Append( colored.c_str() + i, length );
		lineStart = false;
		i += length - 1;
	}
	while ( out.Length() > 0 && ( out[ out.Length() - 1 ] == '\n' || out[ out.Length() - 1 ] == ' ' ) ) {
		out.CapLength( out.Length() - 1 );
	}
	idStr visible = out;
	visible.RemoveEscapes();
	bool anyVisible = false;
	for ( int i = 0; i < visible.Length(); i++ ) {
		if ( visible[ i ] != ' ' && visible[ i ] != '\n' ) {
			anyVisible = true;
			break;
		}
	}
	if ( !anyVisible ) {
		return "";
	}
	if ( idStr::Icmpn( visible.c_str(), "#str_", 5 ) == 0 ) {
		out.Insert( ' ', 0 );
	}
	return out;
}

// The loading server card's rows: six names per list, then "+N more".
static const int RETAINED_ROSTER_ROWS = 7;

void idSessionLocal::ClearRetainedLoadingRoster() {
	retainedRosterCount = 0;
	retainedRosterConnecting = 0;
	retainedRosterKnown = false;
}

void idSessionLocal::NoteRetainedLoadingPlayer( const idDict &userInfo ) {
	retainedRosterKnown = true;
	const idStr name = Session_RetainedColoredText( userInfo.GetString( "ui_name" ), 48, 1 );
	if ( retainedRosterCount >= RETAINED_ROSTER_SLOTS || name.Length() == 0 ) {
		return;
	}
	retainedRosterName[ retainedRosterCount ] = name;
	retainedRosterTeam[ retainedRosterCount ] = !idStr::Icmp( userInfo.GetString( "ui_spectate" ), "Spectate" ) ? -1 :
		!idStr::Icmp( userInfo.GetString( "ui_team" ), "Strogg" ) ? 1 : 0;
	retainedRosterCount++;
}

void idSessionLocal::NoteRetainedLoadingConnecting( int count ) {
	retainedRosterKnown = true;
	retainedRosterConnecting = count > 0 ? count : 0;
}

// The multiplayer loading card (section 14.17): the game module names the
// mode, its enforced limits and whether it has teams from the server info
// (gameLocal's own copy is set only when the map spawns); the session adds
// the players known as the load starts and the server's message.
void idSessionLocal::PublishRetainedLoadingServer( const idDict &serverInfo ) {
	static const char *const queried[] = { "si_gameType", "si_fragLimit", "si_captureLimit", "si_controlTime", "si_roundLimit",
		"si_scoreLimit", "si_timeLimit", "si_instagib", "si_quadHog", "si_vampiric", "si_weaponsFrenzy", "si_weaponArena",
		"si_powerups", "si_tourneyLimit", "si_hordeWaves" };
	for ( int i = 0; i < static_cast<int>( sizeof( queried ) / sizeof( queried[0] ) ); i++ ) {
		guiLoading->SetStateString( va( "query_%s", queried[ i ] ), serverInfo.GetString( queried[ i ] ) );
	}
	guiLoading->SetStateBool( "server_answered", false );
	guiLoading->SetStateBool( "server_team_mode", false );
	if ( game != NULL ) {
		game->HandleMainMenuCommands( "retainedLoadingServer", guiLoading );
	}
	const bool answered = guiLoading->State().GetBool( "server_answered" );
	const bool teams = answered && guiLoading->State().GetBool( "server_team_mode" );

	// The card wraps the message and clips it at three lines.
	const idStr message = Session_RetainedColoredText( serverInfo.GetString( "si_motd" ), 256, 3 );
	guiLoading->SetStateString( "server_message", message.c_str() );

	idStr lists[ 3 ];
	int counts[ 3 ] = { 0, 0, 0 };
	int spectators = 0;
	for ( int i = 0; i < retainedRosterCount; i++ ) {
		if ( retainedRosterTeam[ i ] < 0 ) {
			spectators++;
			continue;
		}
		const int list = teams ? retainedRosterTeam[ i ] : 2;
		if ( counts[ list ] < RETAINED_ROSTER_ROWS - 1 ) {
			lists[ list ] += lists[ list ].Length() ? "\n" : "";
			lists[ list ] += retainedRosterName[ i ];
			lists[ list ] += "^0";
		}
		counts[ list ]++;
	}
	int rows = 0;
	for ( int list = 0; list < 3; list++ ) {
		int shown = counts[ list ] < RETAINED_ROSTER_ROWS - 1 ? counts[ list ] : RETAINED_ROSTER_ROWS - 1;
		if ( counts[ list ] > shown ) {
			lists[ list ] += va( "\n%s", va( common->GetLanguageDict()->GetString( "#str_230070" ), counts[ list ] - shown ) );
			shown++;
		}
		rows = shown > rows ? shown : rows;
	}
	idStr extra;
	if ( spectators > 0 ) {
		extra = va( common->GetLanguageDict()->GetString( "#str_230072" ), spectators );
	}
	if ( retainedRosterConnecting > 0 ) {
		extra = Session_RetainedList( extra.c_str(), va( common->GetLanguageDict()->GetString( "#str_230071" ), retainedRosterConnecting ) );
	}
	guiLoading->SetStateBool( "server_roster_known", retainedRosterKnown );
	guiLoading->SetStateBool( "server_team_mode", teams );
	guiLoading->SetStateInt( "server_roster_rows", rows );
	guiLoading->SetStateString( "server_team_a", lists[ 0 ].c_str() );
	guiLoading->SetStateString( "server_team_b", lists[ 1 ].c_str() );
	guiLoading->SetStateString( "server_players", lists[ 2 ].c_str() );
	guiLoading->SetStateString( "server_roster_extra", extra.c_str() );
	guiLoading->StateChanged( common->GetPresentationTime() );
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "RETAINED_LOADING_SERVER answered=%d teams=%d players=%d spectators=%d connecting=%d rows=%d message=%d\n",
			answered ? 1 : 0, teams ? 1 : 0, retainedRosterCount - spectators, spectators, retainedRosterConnecting, rows,
			message.Length() );
	}
	// Each load captures its own roster.
	ClearRetainedLoadingRoster();
}

/*
===============
idSessionLocal::LoadLoadingGui
===============
*/
void idSessionLocal::LoadLoadingGui( const char *mapName ) {
	if ( IsDedicatedServer() ) {
		guiLoading = NULL;
		return;
	}
	// load / program a gui to stay up on the screen while loading
	idStr stripped = mapName;
	stripped.StripFileExtension();
	stripped.StripPath();

	const char *loadingLevelName = mapName;
	const char *loadingObjectives = "";
	const char *loadingAuthor = "";
	idStr loadingBackground = "gfx/guis/loadscreens/generic";
	bool loadingBackgroundCanvasFill = false;
	const char *loadGuiOverride = "";
	const char *spawnGameType = mapSpawnData.serverInfo.GetString( "si_gameType", cvarSystem->GetCVarString( "si_gameType" ) );
	const char *spawnMapPath = mapSpawnData.serverInfo.GetString( "si_map", mapName );
	const char *spawnEntityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	const bool mapLooksMultiplayer = !idStr::Icmpn( spawnMapPath, "mp/", 3 );
	const bool isMultiplayerLoad = mapLooksMultiplayer || ( spawnGameType[ 0 ] != '\0' && idStr::Icmp( spawnGameType, "singleplayer" ) != 0 );
	PrepareRetainedLevel( spawnMapPath, isMultiplayerLoad );

	idDict mapDeclDict;
	const idDict *mapDef = Session_GetMapDeclDict( spawnMapPath, spawnEntityFilter, mapDeclDict ) ? &mapDeclDict : NULL;
	if ( mapDef ) {
		loadingLevelName = common->GetLanguageDict()->GetString( mapDef->GetString( "name", spawnMapPath ) );
		loadingObjectives = common->GetLanguageDict()->GetString( mapDef->GetString( "objectives", "" ) );

		const char *loadingAuthorKey = mapDef->GetString( "author", "" );
		if ( loadingAuthorKey[ 0 ] == '\0' ) {
			// Add-on packs commonly store the loadscreen subtitle under `loading_message`.
			loadingAuthorKey = mapDef->GetString( "loading_message", "" );
		}
		loadingAuthor = common->GetLanguageDict()->GetString( loadingAuthorKey );

		loadGuiOverride = mapDef->GetString( "loadgui", "" );
		const char *loadImage = mapDef->GetString( "loadimage", "" );
		if ( loadImage[0] ) {
			loadingBackground = loadImage;
		} else if ( idStr::Icmp( loadGuiOverride, "guis/loading/intro.gui" ) == 0 &&
				Session_FileExistsInSearchPaths( "gfx/guis/loadscreens/e3_load.tga" ) ) {
			loadingBackground = "gfx/guis/loadscreens/e3_load";
		} else {
			// Match MP levelshot fallback behavior (including addon extraction).
			char screenshot[ MAX_STRING_CHARS ];
			fileSystem->FindMapScreenshot( spawnMapPath, screenshot, MAX_STRING_CHARS );
			loadingBackground = screenshot;
		}
	} else {
		// Keep non-mapDef paths consistent with MP levelshot handling.
		char screenshot[ MAX_STRING_CHARS ];
		fileSystem->FindMapScreenshot( spawnMapPath, screenshot, MAX_STRING_CHARS );
		loadingBackground = screenshot;
	}

	idStr expandedLoadingBackground;
	if ( Session_PrepareExpandedLoadingBackground( loadingBackground, expandedLoadingBackground ) ) {
		loadingBackground = expandedLoadingBackground;
		loadingBackgroundCanvasFill = true;
	} else {
		Session_ReleaseLoadingBackground( true );
	}

	char guiMap[ MAX_STRING_CHARS ];
	idStr::Copynz( guiMap, va( "guis/map/%s.gui", stripped.c_str() ), sizeof( guiMap ) );
	// give the gamecode a chance to override
	//game->GetMapLoadingGUI( guiMap );

	if ( loadGuiOverride[0] && uiManager->CheckGui( loadGuiOverride ) ) {
		guiLoading = uiManager->FindGui( loadGuiOverride, true, false, true );
	} else if ( uiManager->CheckGui( guiMap ) ) {
		guiLoading = uiManager->FindGui( guiMap, true, false, true );
	} else if ( isMultiplayerLoad && uiManager->CheckGui( "guis/loading/mplevel.gui" ) ) {
		guiLoading = uiManager->FindGui( "guis/loading/mplevel.gui", true, false, true );
	} else if ( loadingObjectives[0] && uiManager->CheckGui( "guis/loading/splevel.gui" ) ) {
		guiLoading = uiManager->FindGui( "guis/loading/splevel.gui", true, false, true );
	} else {
		guiLoading = uiManager->FindGui("guis/loading/generic.gui", true, false, true);
	}
	// ui_retained replaces the stock loading screens; map-specific GUIs stay.
	idUserInterface *legacyLoading = guiLoading;
	guiLoading = SelectRetainedLoadingGui( guiLoading, isMultiplayerLoad );
	const bool retainedLoading = guiLoading != legacyLoading;

	if ( guiLoading ) {
		guiLoading->SetStateFloat( "map_loading", 0.0f );
		guiLoading->SetStateString( "loading_bkgnd", loadingBackground.c_str() );
		guiLoading->SetStateInt( "loading_bkgnd_canvasfill", loadingBackgroundCanvasFill ? 1 : 0 );
		// Preserve compatibility with GUIs that still key off the old "wide" state to select
		// the full-canvas branch used by dynamically expanded levelshots.
		guiLoading->SetStateInt( "loading_bkgnd_wide", loadingBackgroundCanvasFill ? 1 : 0 );
		guiLoading->SetStateString( "loading_levelname", loadingLevelName );
		guiLoading->SetStateString( "loading_objectives", loadingObjectives );
		guiLoading->SetStateString( "loading_author", loadingAuthor );
		guiLoading->SetStateInt( "loading_author_visible", loadingAuthor[ 0 ] ? 1 : 0 );
		guiLoading->SetStateString( "loading_message", "" );
		guiLoading->SetStateString( "server_loadinfo", "" );
		guiLoading->SetStateString( "server_name", "" );
		guiLoading->SetStateString( "server_ip", "" );
		guiLoading->SetStateString( "server_gametype", "" );
		guiLoading->SetStateString( "server_limit", "" );

		if ( isMultiplayerLoad ) {
			const char *serverName = mapSpawnData.serverInfo.GetString( "si_name", cvarSystem->GetCVarString( "si_name" ) );
			idStr serverAddress = networkSystem->GetServerAddress();
			if ( !serverAddress.Length() ) {
				char localEndpoint[idNetworkEndpoint::LOCAL_ENDPOINT_TEXT_SIZE];
				if ( idNetworkEndpoint::FormatLocalServerEndpoint( cvarSystem->GetCVarString( "net_ip" ),
						cvarSystem->GetCVarInteger( "net_port" ), localEndpoint, sizeof( localEndpoint ) ) ) {
					serverAddress = localEndpoint;
				}
			}
			const char *gameType = mapSpawnData.serverInfo.GetString( "si_gameType", cvarSystem->GetCVarString( "si_gameType" ) );
			const char *localizedGameType = Session_GetLongMPGameTypeName( gameType );
			const idStr limitText = Session_GetMPLoadLimitString( mapSpawnData.serverInfo );

			if ( serverName && serverName[ 0 ] ) {
				guiLoading->SetStateString( "server_name", retainedLoading ?
					Session_RetainedColoredText( serverName, 96, 1 ).c_str() : serverName );
			}
			if ( serverAddress.Length() ) {
				guiLoading->SetStateString( "server_ip", serverAddress.c_str() );
			}
			if ( localizedGameType && localizedGameType[ 0 ] ) {
				guiLoading->SetStateString( "server_gametype", localizedGameType );
			}
			if ( limitText.Length() ) {
				guiLoading->SetStateString( "server_limit", limitText.c_str() );
			}
			// The retained card asks the game for its mode, limits and teams,
			// and adds the players known now and the server's message.
			if ( retainedLoading ) {
				PublishRetainedLoadingServer( mapSpawnData.serverInfo );
			}
		}

		guiLoading->SetStateInt( "load_icons", 0 );
		for ( int i = 1; i <= 20; i++ ) {
			guiLoading->SetStateInt( va( "load_icon_%d", i ), 0 );
			guiLoading->SetStateString( va( "load_icon_img_%d", i ), "" );
		}
		guiLoading->StateChanged( common->GetPresentationTime() );

		const char *fallbackLoadingBackground = "gfx/guis/loadscreens/generic";
		const idMaterial *mat = declManager->FindMaterial( loadingBackground.c_str() );
		if ( mat == NULL || mat->TestMaterialFlag( MF_DEFAULTED ) ) {
			// Keep loading-screen redraw on a known-good GUI material if a map-specific
			// levelshot or generated expansion could not be resolved at runtime.
			if ( idStr::Icmp( loadingBackground, fallbackLoadingBackground ) != 0 &&
				 idStr::Icmp( loadingBackground, "gfx/guis/loadscreens/generic.tga" ) != 0 ) {
				common->Warning( "Loading GUI background '%s' could not be resolved, falling back to '%s'",
					loadingBackground.c_str(), fallbackLoadingBackground );
				loadingBackground = fallbackLoadingBackground;
				loadingBackgroundCanvasFill = false;
				guiLoading->SetStateString( "loading_bkgnd", loadingBackground.c_str() );
				guiLoading->SetStateInt( "loading_bkgnd_canvasfill", 0 );
				guiLoading->SetStateInt( "loading_bkgnd_wide", 0 );
				guiLoading->StateChanged( common->GetPresentationTime() );
				mat = declManager->FindMaterial( loadingBackground.c_str() );
			}
		}
		if ( mat != NULL && !mat->TestMaterialFlag( MF_DEFAULTED ) ) {
			mat->SetSort( SS_GUI );
		}
		if ( retainedLoading ) {
			// The retained screen draws the levelshot as an image node. Its source
			// must be a plain VFS image name; anything else keeps the generic art.
			guiLoading->SetStateString( "loading_levelshot", UI_RetainedImageSource( loadingBackground.c_str() ) ?
				loadingBackground.c_str() : fallbackLoadingBackground );
			// The message line under the level name: the game type in
			// multiplayer, the difficulty in single player (section 14.17).
			const char *entryDetail = isMultiplayerLoad ? Session_GetLongMPGameTypeName(
				mapSpawnData.serverInfo.GetString( "si_gameType", cvarSystem->GetCVarString( "si_gameType" ) ) ) : Session_GetSkillName();
			guiLoading->SetStateString( "loading_detail", entryDetail ? entryDetail : "" );
			guiLoading->StateChanged( common->GetPresentationTime() );
			// The shared document keeps its last load's line until reset.
			retainedLoadingActive = true;
			SetRetainedLoadingPhase( RETAINED_LOAD_IDLE );
			PublishRetainedLoadingTip( true );
		}
	}
}

// Whether an image the renderer would load by this name is installed: the
// name itself, or the name with one of the image formats it tries.
static bool Session_ImageInstalled( const char *name ) {
	static const char *const extensions[] = { "", ".tga", ".dds", ".jpg", ".png" };
	for ( int i = 0; i < static_cast<int>( sizeof( extensions ) / sizeof( extensions[0] ) ); ++i ) {
		if ( Session_FileExistsInSearchPaths( va( "%s%s", name, extensions[i] ) ) ) {
			return true;
		}
	}
	return false;
}

/*
===============
idSessionLocal::PrecacheRetainedLevelImages

Every objective screenshot this level can show on the retained pause
screen's Objectives page resolves inside the level load, as the levelshot
does, so opening the page reads no picture mid-frame. Only while a retained
pause document is loaded; a game module that does not answer lists none.
===============
*/
void idSessionLocal::PrecacheRetainedLevelImages() {
#ifndef ID_DEDICATED
	if ( ( guiRetainedPause == NULL && guiRetainedPauseStrogg == NULL && guiRetainedPauseAwakening == NULL ) || game == NULL ||
			guiMainMenu == NULL ) {
		return;
	}
	guiMainMenu->SetStateInt( "level_image_count", 0 );
	game->HandleMainMenuCommands( "retainedLevelImages", guiMainMenu );
	const int count = guiMainMenu->State().GetInt( "level_image_count", "0" );
	for ( int i = 0; i < count; i++ ) {
		const idStr image = guiMainMenu->State().GetString( va( "level_image_%d", i ), "" );
		if ( UI_RetainedImageSource( image.c_str() ) && Session_ImageInstalled( image.c_str() ) ) {
			UI_RetainedPrecacheImage( image.c_str() );
		}
	}
#endif
}

#ifndef ID_DEDICATED
// How long ago the newest save was written, for the pause screen's time
// line: just now within a minute, then in minutes, then in hours.
static idStr Session_RetainedSaveAge( ID_TIME_T saved, ID_TIME_T now ) {
	const long long seconds = now > saved ? static_cast<long long>( now - saved ) : 0;
	if ( seconds < 60 ) {
		return common->GetLanguageDict()->GetString( "#str_230050" );
	}
	if ( seconds < 3600 ) {
		return va( common->GetLanguageDict()->GetString( "#str_230048" ), static_cast<int>( seconds / 60 ) );
	}
	return va( common->GetLanguageDict()->GetString( "#str_230049" ), static_cast<int>( seconds / 3600 ) );
}
#endif

/*
===============
idSessionLocal::PublishRetainedPauseState

The retained pause screen's level block and Objectives page: the level,
difficulty, the map's objectives summary and its levelshot, and what the
game publishes (the objectives with their descriptions and screenshots, the
completed ones, the time in the mission and the run's play time).
===============
*/
void idSessionLocal::PublishRetainedPauseState( idUserInterface *gui ) {
#ifndef ID_DEDICATED
	if ( gui == NULL ) {
		return;
	}
	const char *mapPath = mapSpawnData.serverInfo.GetString( "si_map", currentMapName.c_str() );
	const char *entityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	idDict mapDeclDict;
	const bool known = Session_GetMapDeclDict( mapPath, entityFilter, mapDeclDict );
	const char *level = known ? common->GetLanguageDict()->GetString( mapDeclDict.GetString( "name", mapPath ) ) : mapPath;
	const char *objectives = known ? common->GetLanguageDict()->GetString( mapDeclDict.GetString( "objectives", "" ) ) : "";
	gui->SetStateString( "pause_level", level );
	gui->SetStateString( "pause_detail", Session_GetSkillName() );
	gui->SetStateString( "pause_objectives", objectives );
	gui->SetStateString( "pause_shot", RetainedPauseShot( mapPath ).c_str() );
	// The game publishes the objectives the player holds, the time in the
	// mission and the run's play time. A game module that does not leaves the
	// map's own summary and no time lines.
	gui->SetStateInt( "pause_objective_count", 0 );
	gui->SetStateInt( "pause_mission_seconds", -1 );
	gui->SetStateInt( "pause_total_seconds", -1 );
	if ( game != NULL && mapSpawned ) {
		game->HandleMainMenuCommands( "retainedPauseState", gui );
	}
	// An objective's screenshot shows only when it is a plain image name that
	// is installed; any other leaves its frame empty. The Objectives page
	// lists eight (OBJECTIVE_PAGE_ROWS in build_retained_screens.py).
	const int pageRows = 8;
	const int held = gui->State().GetInt( "pause_objective_count", "0" );
	for ( int i = 0; i < held && i < pageRows; i++ ) {
		const idStr shot = gui->State().GetString( va( "pause_objective_shot_%d", i ), "" );
		if ( shot.Length() > 0 && ( !UI_RetainedImageSource( shot.c_str() ) || !Session_ImageInstalled( shot.c_str() ) ) ) {
			gui->SetStateString( va( "pause_objective_shot_%d", i ), "" );
		}
	}
	// The time in the mission and the run's play time, unless a save from an
	// earlier build began the run; under them, how long ago the newest save
	// was written.
	const int seconds = gui->State().GetInt( "pause_mission_seconds", "-1" );
	const int total = gui->State().GetInt( "pause_total_seconds", "-1" );
	idStr stats, saved;
	if ( seconds >= 0 ) {
		stats = va( common->GetLanguageDict()->GetString( "#str_231532" ), Session_RetainedPlayTime( seconds ).c_str() );
		if ( total >= 0 ) {
			stats = Session_RetainedList( stats.c_str(), va( common->GetLanguageDict()->GetString( "#str_231524" ),
				Session_RetainedPlayTime( total ).c_str() ) );
		}
		if ( retainedNewestSave > 0 ) {
			saved = Session_RetainedSaveAge( retainedNewestSave, time( NULL ) );
		}
	}
	gui->SetStateString( "pause_stats", stats.c_str() );
	gui->SetStateString( "pause_saved", saved.c_str() );
	gui->StateChanged( common->GetPresentationTime() );
#endif
}

// The level block's levelshot, chosen as the loading screen chooses its
// picture: the map's loadimage, the intro art for a map that loads through
// the intro screen, then its menu levelshot. A candidate that is not an
// installed, plain image name falls through, ending at the generic art. The
// map's segment is the running one's unless an entity filter names another.
idStr idSessionLocal::RetainedPauseShot( const char *mapPath, const char *entityFilter ) const {
	idStrList candidates;
	idDict mapDeclDict;
	if ( entityFilter == NULL ) {
		entityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	}
	if ( Session_GetMapDeclDict( mapPath, entityFilter, mapDeclDict ) ) {
		candidates.Append( mapDeclDict.GetString( "loadimage", "" ) );
		if ( !idStr::Icmp( mapDeclDict.GetString( "loadgui", "" ), "guis/loading/intro.gui" ) ) {
			candidates.Append( "gfx/guis/loadscreens/e3_load" );
		}
	}
	char screenshot[ MAX_STRING_CHARS ];
	fileSystem->FindMapScreenshot( mapPath, screenshot, sizeof( screenshot ) );
	candidates.Append( screenshot );
	for ( int i = 0; i < candidates.Num(); ++i ) {
		if ( candidates[i].Length() > 0 && UI_RetainedImageSource( candidates[i].c_str() ) && Session_ImageInstalled( candidates[i].c_str() ) ) {
			return candidates[i];
		}
	}
	return "gfx/guis/loadscreens/generic";
}

/*
===============================================================================

Campaign chapters

Every level of a campaign is a chapter, listed in the order the campaign
plays it (the levels' nextMap keys; Quake 4 plays storage1 and process1 twice,
once for each entity filter). A chapter unlocks when the player reaches its
level: every level start outside devmap records it in the campaign's archived
mask, and a level start autosave on disk counts too, so progress made before
the list existed shows, and deleting saves keeps what was reached. Configs
are per game directory, so each campaign keeps its own mask.

Starting a chapter loads its level's start autosave, with the arsenal and the
difficulty the player reached it with. Without one the level starts fresh at
the chosen difficulty, with the map's devmap arsenal where it has one, and
writes the start autosave a normal level start would.

===============================================================================
*/

#ifndef ID_DEDICATED
struct sessionChapter_t {
	const char *	map;
	const char *	entityFilter;
};

static const sessionChapter_t SESSION_QUAKE4_CHAPTERS[] = {
	{ "game/airdefense1", "" }, { "game/airdefense2", "" }, { "game/hangar1", "" }, { "game/hangar2", "" },
	{ "game/mcc_landing", "" }, { "game/mcc_1", "" }, { "game/convoy1", "" }, { "game/building_b", "" },
	{ "game/convoy2", "" }, { "game/convoy2b", "" }, { "game/hub1", "" }, { "game/hub2", "" },
	{ "game/medlabs", "" }, { "game/walker", "" }, { "game/dispersal", "" }, { "game/recomp", "" },
	{ "game/putra", "" }, { "game/waste", "" }, { "game/mcc_2", "" }, { "game/storage1", "first" },
	{ "game/storage2", "" }, { "game/storage1", "second" }, { "game/tram1", "" }, { "game/tram1b", "" },
	{ "game/process1", "first" }, { "game/process2", "" }, { "game/process1", "second" }, { "game/network1", "" },
	{ "game/network2", "" }, { "game/core1", "" }, { "game/core2", "" }
};

static const sessionChapter_t SESSION_AWAKENING_CHAPTERS[] = {
	{ "game/m01_stranarus_trench1", "" }, { "game/m01_stranarus_trench2", "" }, { "game/m02_trianfac", "" },
	{ "game/m03_airassault", "" }, { "game/m04_prison", "" }, { "game/m05_bio", "" }, { "game/m06_mcc", "" },
	{ "game/m06_mcc_invasion", "" }, { "game/m07_race", "" }, { "game/m07_race1", "" }, { "game/m07_race2", "" },
	{ "game/m08_cryofac", "" }, { "game/m09_valkaryne", "" }
};

static idCVar ui_chaptersQuake4( "ui_chaptersQuake4", "1", CVAR_GUI | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NOCHEAT,
	"the Quake 4 campaign's chapters reached: bit n is its (n+1)th level in campaign order" );
static idCVar ui_chaptersAwakening( "ui_chaptersAwakening", "1", CVAR_GUI | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NOCHEAT,
	"the Awakening campaign's chapters reached: bit n is its (n+1)th level in campaign order" );

// The chapter labels and their explanations (the *_openq4.lang tables).
static const char *const SESSION_CHAPTER_STATUS_SAVED = "#str_231283";
static const char *const SESSION_CHAPTER_STATUS_FRESH = "#str_231284";
static const char *const SESSION_CHAPTER_STATUS_LOCKED = "#str_231285";
static const char *const SESSION_CHAPTER_DETAIL_SAVED = "#str_231286";
static const char *const SESSION_CHAPTER_DETAIL_FRESH = "#str_231287";
// A fresh start from a page with no difficulty of its own (the retained CHAPTERS page).
static const char *const SESSION_CHAPTER_DETAIL_FRESH_CURRENT = "#str_231551";
static const char *const SESSION_CHAPTER_DETAIL_LOCKED = "#str_231288";

static bool Session_AwakeningCampaignActive() {
	return FS_AwakeningActive();
}

static const sessionChapter_t *Session_CampaignChapters( int &count ) {
	if ( Session_AwakeningCampaignActive() ) {
		count = static_cast<int>( sizeof( SESSION_AWAKENING_CHAPTERS ) / sizeof( SESSION_AWAKENING_CHAPTERS[0] ) );
		return SESSION_AWAKENING_CHAPTERS;
	}
	count = static_cast<int>( sizeof( SESSION_QUAKE4_CHAPTERS ) / sizeof( SESSION_QUAKE4_CHAPTERS[0] ) );
	return SESSION_QUAKE4_CHAPTERS;
}

static idCVar &Session_CampaignChapterMask() {
	return Session_AwakeningCampaignActive() ? ui_chaptersAwakening : ui_chaptersQuake4;
}

// The active campaign's chapter for a level start, or -1. A segmented level
// is its filter's chapter; the others ignore the filter a level transition
// leaves behind.
static int Session_CampaignChapterIndex( const char *map, const char *entityFilter ) {
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStr normalizedMap;
	idStr normalizedFilter;
	Session_NormalizeMapPathAndEntityFilter( map, entityFilter, normalizedMap, normalizedFilter );
	for ( int i = 0; i < count; i++ ) {
		if ( !normalizedMap.Icmp( chapters[i].map ) &&
			 ( chapters[i].entityFilter[0] == '\0' || !normalizedFilter.Icmp( chapters[i].entityFilter ) ) ) {
			return i;
		}
	}
	return -1;
}

// A mod that plays over either campaign keeps both campaigns' saves in its
// one save folder. A save made on a level of the campaign not running stays
// out of this campaign's save lists; saves of any other map (a mod's own
// levels) list under both.
bool Session_SaveMapFromOtherCampaign( const char *map ) {
	const bool awakening = Session_AwakeningCampaignActive();
	const sessionChapter_t *other = awakening ? SESSION_QUAKE4_CHAPTERS : SESSION_AWAKENING_CHAPTERS;
	const int count = awakening ?
		static_cast<int>( sizeof( SESSION_QUAKE4_CHAPTERS ) / sizeof( SESSION_QUAKE4_CHAPTERS[0] ) ) :
		static_cast<int>( sizeof( SESSION_AWAKENING_CHAPTERS ) / sizeof( SESSION_AWAKENING_CHAPTERS[0] ) );
	idStr normalizedMap;
	idStr normalizedFilter;
	Session_NormalizeMapPathAndEntityFilter( map, "", normalizedMap, normalizedFilter );
	for ( int i = 0; i < count; i++ ) {
		if ( !normalizedMap.Icmp( other[i].map ) ) {
			return true;
		}
	}
	return false;
}

// The chapters reached, with each one's start autosave as the save list names
// it ("" when there is none). A start autosave on disk counts as reached and
// is recorded, so the unlock outlives the save.
static int Session_CampaignChaptersReached( idSessionLocal &session, idStrList &saves ) {
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStrList slots;
	idList<fileTIME_T> times;
	session.GetSaveGameList( slots, times );
	idCVar &mask = Session_CampaignChapterMask();
	int reached = mask.GetInteger() | 1;
	saves.SetNum( count );
	for ( int i = 0; i < count; i++ ) {
		// The name GetAutoSaveName gives the level's start autosave. Saves are
		// matched without case: a level transition may spell the map's name
		// in its own case (game/M02_TrianFac), and so does the file.
		idStr slot = chapters[i].entityFilter[0] != '\0' ? va( "Autosave %s %s", chapters[i].map, chapters[i].entityFilter ) :
			va( "Autosave %s", chapters[i].map );
		session.ScrubSaveGameFileName( slot );
		saves[i].Clear();
		for ( int j = 0; j < slots.Num(); j++ ) {
			if ( !slots[j].Icmp( slot ) ) {
				saves[i] = slots[j];
				reached |= 1 << i;
				break;
			}
		}
	}
	if ( reached != mask.GetInteger() ) {
		mask.SetInteger( reached );
	}
	return reached;
}
#endif

/*
===============
idSessionLocal::RecordCampaignChapter

The level that just started is reached (MoveToNewMap): not under devmap, as
its start autosave is not written then.
===============
*/
void idSessionLocal::RecordCampaignChapter() {
#ifndef ID_DEDICATED
	if ( IsMultiplayer() || mapSpawnData.serverInfo.GetBool( "devmap" ) ) {
		return;
	}
	const char *map = mapSpawnData.serverInfo.GetString( "si_map" );
	const int chapter = Session_CampaignChapterIndex( map, mapSpawnData.serverInfo.GetString( "si_entityFilter", "" ) );
	if ( chapter < 0 ) {
		return;
	}
	idCVar &mask = Session_CampaignChapterMask();
	const int reached = mask.GetInteger() | 1 | ( 1 << chapter );
	if ( reached != mask.GetInteger() ) {
		mask.SetInteger( reached );
		common->Printf( "CAMPAIGN_CHAPTER reached %d %s\n", chapter + 1, map );
	}
#endif
}

/*
===============
idSessionLocal::PublishCampaignChapters

The active campaign's chapters into the campaign page: the retained page's
chapter.* rows, or the stock page's list items. `select` chooses a chapter;
otherwise the page's choice stays while it is reached, else the furthest one
reached is chosen. The chosen chapter's levelshot, name, explanation and
whether it can start follow.
===============
*/
void idSessionLocal::PublishCampaignChapters( idUserInterface *gui, int select ) {
#ifndef ID_DEDICATED
	if ( gui == NULL ) {
		return;
	}
	const bool retained = idStr::CheckExtension( gui->Name(), ".rui" );
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStrList saves;
	const int reached = Session_CampaignChaptersReached( *this, saves );
	const idLangDict *language = common->GetLanguageDict();

	idStrList names;
	names.SetNum( count );
	int furthest = 0;
	for ( int i = 0; i < count; i++ ) {
		idDict mapDecl;
		const char *name = Session_GetMapDeclDict( chapters[i].map, chapters[i].entityFilter, mapDecl ) ?
			language->GetString( mapDecl.GetString( "name", chapters[i].map ) ) : chapters[i].map;
		names[i] = va( "%02d  %s", i + 1, name );
		const bool open = ( reached & ( 1 << i ) ) != 0;
		if ( open ) {
			furthest = i;
		}
		const char *status = !open ? SESSION_CHAPTER_STATUS_LOCKED : saves[i].Length() ? SESSION_CHAPTER_STATUS_SAVED : SESSION_CHAPTER_STATUS_FRESH;
		if ( retained ) {
			gui->SetStateString( va( "chapter.row%d.name", i ), names[i].c_str() );
			gui->SetStateString( va( "chapter.row%d.location", i ), language->GetString( status ) );
			gui->SetStateBool( va( "chapter.row%d.open", i ), open );
			// The row's save mark: a level reached that has its start autosave.
			gui->SetStateBool( va( "chapter.row%d.saved", i ), open && saves[i].Length() > 0 );
		} else {
			// A locked row reads gray: the stock list cannot disable one.
			gui->SetStateString( va( "chapters_item_%d", i ), va( open ? "%s\t%s" : S_COLOR_GRAY "%s\t" S_COLOR_GRAY "%s",
				names[i].c_str(), language->GetString( status ) ) );
			gui->SetStateBool( va( "chapters_item_%d_greyed", i ), !open );
		}
	}

	// A chapter the page picks stays chosen, locked or not (the stock list
	// cannot refuse a row); one kept from before must still be reached.
	int chosen = select;
	if ( chosen < 0 || chosen >= count ) {
		chosen = retained ? gui->State().GetInt( "chapter.selected", "-1" ) : gui->State().GetInt( "chapters_sel_0", "-1" );
		if ( chosen < 0 || chosen >= count || !( reached & ( 1 << chosen ) ) ) {
			chosen = furthest;
		}
	}
	const bool open = ( reached & ( 1 << chosen ) ) != 0;
	const bool saved = open && saves[chosen].Length() > 0;
	const idStr shot = open ? RetainedPauseShot( chapters[chosen].map, chapters[chosen].entityFilter ) : idStr( "gfx/guis/loadscreens/generic" );
	const char *fresh = gui->State().FindKey( "skill" ) != NULL ? SESSION_CHAPTER_DETAIL_FRESH : SESSION_CHAPTER_DETAIL_FRESH_CURRENT;
	const char *detail = language->GetString( !open ? SESSION_CHAPTER_DETAIL_LOCKED : saved ? SESSION_CHAPTER_DETAIL_SAVED : fresh );
	if ( retained ) {
		gui->SetStateInt( "chapter.count", count );
		gui->SetStateInt( "chapter.first", 0 );
		gui->SetStateInt( "chapter.selected", chosen );
		gui->SetStateBool( "chapter.open", open );
		gui->SetStateString( "chapter.shot", shot.c_str() );
		gui->SetStateString( "chapter.name", names[chosen].c_str() );
		gui->SetStateString( "chapter.detail", detail );
		UI_RetainedPrecacheImage( shot.c_str() );
	} else {
		gui->DeleteStateVar( va( "chapters_item_%d", count ) );
		gui->SetStateInt( "chapter_count", count );
		gui->SetStateString( "chapters_sel_0", va( "%d", chosen ) );
		gui->SetStateBool( "chapter_open", open );
		gui->SetStateString( "chapter_shot", shot.c_str() );
		gui->SetStateString( "chapter_name", names[chosen].c_str() );
		gui->SetStateString( "chapter_detail", detail );
	}
	gui->StateChanged( common->GetPresentationTime() );
#endif
}

/*
===============
idSessionLocal::CampaignSummaryShots

The active campaign's levelshots for the retained Campaign page's summaries
(section 13.7): its first level's, for NEW GAME, and the furthest reached
one's, for CHAPTERS.
===============
*/
void idSessionLocal::CampaignSummaryShots( idStr &first, idStr &furthest ) {
#ifndef ID_DEDICATED
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStrList saves;
	const int reached = Session_CampaignChaptersReached( *this, saves );
	int last = 0;
	for ( int i = 0; i < count; i++ ) {
		if ( reached & ( 1 << i ) ) {
			last = i;
		}
	}
	first = RetainedPauseShot( chapters[0].map, chapters[0].entityFilter );
	furthest = RetainedPauseShot( chapters[last].map, chapters[last].entityFilter );
#endif
}

/*
===============
idSessionLocal::StartCampaignChapter

Starts a reached chapter of the active campaign: from its level's start
autosave, else fresh (see Campaign chapters above). False leaves the menu as
it was: the chapter is locked or unknown.
===============
*/
bool idSessionLocal::StartCampaignChapter( int chapter ) {
#ifdef ID_DEDICATED
	return false;
#else
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStrList saves;
	const int reached = Session_CampaignChaptersReached( *this, saves );
	if ( chapter < 0 || chapter >= count || !( reached & ( 1 << chapter ) ) ) {
		common->Printf( "CAMPAIGN_CHAPTER refused %d: locked\n", chapter + 1 );
		return false;
	}
	if ( saves[chapter].Length() ) {
		common->Printf( "CAMPAIGN_CHAPTER start %d from %s\n", chapter + 1, saves[chapter].c_str() );
		// Preflight refusals preserve the menu; deeper failures rebuild it.
		if ( LoadGame( saves[chapter].c_str() ) ) {
			return true;
		}
		common->Printf( "CAMPAIGN_CHAPTER %s refused; starting the level fresh\n", saves[chapter].c_str() );
	} else {
		common->Printf( "CAMPAIGN_CHAPTER start %d fresh\n", chapter + 1 );
	}
	// The first level is the campaign's own start. A later one takes the
	// map's devmap arsenal, then drops the key so this start writes its
	// autosave and is reached, and the next level transition plays on as
	// normal.
	StartNewGame( chapters[chapter].map, chapter > 0, chapters[chapter].entityFilter );
	if ( mapSpawned && mapSpawnData.serverInfo.GetBool( "devmap" ) ) {
		mapSpawnData.serverInfo.Delete( "devmap" );
		SaveGame( NULL, ST_AUTO );
		RecordCampaignChapter();
	}
	return true;
#endif
}
/*
===============
Session_CampaignChapters_f / Session_CampaignChapter_f

The active campaign's chapters, one CAMPAIGN_CHAPTER line each, and starting
one by its number, as the campaign page does.
===============
*/
#ifndef ID_DEDICATED
static void Session_CampaignChapters_f( const idCmdArgs &args ) {
	int count = 0;
	const sessionChapter_t *chapters = Session_CampaignChapters( count );
	idStrList saves;
	const int reached = Session_CampaignChaptersReached( sessLocal, saves );
	for ( int i = 0; i < count; i++ ) {
		common->Printf( "CAMPAIGN_CHAPTER %d map=%s filter=%s reached=%d save=%s\n", i + 1, chapters[i].map,
			chapters[i].entityFilter[0] ? chapters[i].entityFilter : "-", ( reached >> i ) & 1, saves[i].Length() ? saves[i].c_str() : "-" );
	}
}

static void Session_CampaignChapter_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "usage: campaignChapter <number>\n" );
		return;
	}
	sessLocal.StartCampaignChapter( atoi( args.Argv( 1 ) ) - 1 );
}
#endif

/*
===============
idSessionLocal::GetBytesNeededForMapLoad
===============
*/
int idSessionLocal::GetBytesNeededForMapLoad( const char *mapName ) {
	idDict mapDeclDict;
	const char *entityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	const idDict *mapDef = Session_GetMapDeclDict( mapName, entityFilter, mapDeclDict ) ? &mapDeclDict : NULL;
	const int machineSpec = idMath::ClampInt( 0, 3, com_machineSpec.GetInteger() );
	const int fallbackBytes = ( machineSpec < 2 ) ? ( 200 * 1024 * 1024 ) : ( 400 * 1024 * 1024 );

	if ( mapDef ) {
		// Stock map defs commonly provide size0..size2 only, so for ultra-spec
		// systems (or missing entries) walk down to the closest available key.
		for ( int spec = machineSpec; spec >= 0; --spec ) {
			const int bytesNeeded = mapDef->GetInt( va( "size%d", spec ), "0" );
			if ( bytesNeeded > 0 ) {
				return bytesNeeded;
			}
		}

		return fallbackBytes;
	} else {
		return fallbackBytes;
	}
}

/*
===============
idSessionLocal::SetBytesNeededForMapLoad
===============
*/
void idSessionLocal::SetBytesNeededForMapLoad( const char *mapName, int bytesNeeded ) {
	idDecl *mapDecl = const_cast<idDecl *>(declManager->FindType( DECL_MAPDEF, mapName, false ));
	idDeclEntityDef *mapDef = static_cast<idDeclEntityDef *>( mapDecl );

	if ( com_updateLoadSize.GetBool() && mapDef ) {
		// we assume that if com_updateLoadSize is true then the file is writable

		mapDef->dict.SetInt( va("size%d", com_machineSpec.GetInteger()), bytesNeeded );

		idStr declText = "\nmapDef ";
		declText += mapDef->GetName();
		declText += " {\n";
		for (int i=0; i<mapDef->dict.GetNumKeyVals(); i++) {
			const idKeyValue *kv = mapDef->dict.GetKeyVal( i );
			if ( kv && (kv->GetKey().Cmp("classname") != 0 ) ) {
				declText += "\t\"" + kv->GetKey() + "\"\t\t\"" + kv->GetValue() + "\"\n";
			}
		}
		declText += "}";
		mapDef->SetText( declText );
		mapDef->ReplaceSourceFileText();
	}
}

/*
===============
idSessionLocal::ExecuteMapChange

Performs the initialization of a game based on mapSpawnData, used for both single
player and multiplayer, but not for renderDemos, which don't
create a game at all.
Exits with mapSpawned = true
===============
*/
void idSessionLocal::ExecuteMapChange( bool noFadeWipe ) {
	int		i;
	bool	reloadingSameMap;

	// Why the next segment of a campaign recording begins: the first level of
	// an armed recording, a save load, a restart (RestartLevelAtSkill) or a level.
	if ( IsRenderDemoRecording() ) {
		if ( renderDemoRecordState == RENDER_DEMO_RECORD_ARMED ) {
			renderDemoNextSegmentReason = "start";
		} else if ( loadingSaveGame && savegameFile != NULL ) {
			renderDemoNextSegmentReason = "load";
		} else if ( renderDemoNextSegmentReason.IsEmpty() ) {
			renderDemoNextSegmentReason = "level";
		}
	}

	loadingAssetQueueActive = false;
	loadingAssetQueueTotal = 0;
	loadingAssetQueueLoaded = 0;
	loadingAssetQueueStartPct = 0.0f;
	// LoadLoadingGui turns it on when the retained loading screen presents.
	retainedLoadingActive = false;
	// The last load's screen may still be held over its join.
	ClearRetainedLoadingHold();

	// Start each load from a clean pacifier budget so a hitch recorded during the
	// previous map change cannot keep throttling this one, on the display the
	// window is on now.
	loadingFramePacer.Configure( openQ4_GetDisplayRefreshHz(), Session_FindPresentationCap() );
	loadingFramePacer.Reset();

	// close console and remove any prints from the notify lines
	console->Close();

	// mute sound
	soundSystem->SetMute( true );

	// clear all menu sounds
	menuSoundWorld->ClearAllSoundEmitters();

	// unpause the game sound world
	// NOTE: we UnPause again later down. not sure this is needed
	if ( sw->IsPaused() ) {
		sw->UnPause();
	}

	// A map change from the startup screen (a +map launch, a map command before
	// any menu) hands that screen straight to the loading screen. It used to
	// fade to black and hold black, the window unanswered, while the previous
	// level unloaded and the loading screen built; the startup view now keeps
	// presenting through that until the loading screen's first frame.
	struct startupHandoffScope_t {
		bool &active;
		explicit startupHandoffScope_t( bool &flag ) : active( flag ) {}
		~startupHandoffScope_t() { active = false; }
	} startupHandoffScope( startupLoadingHandoff );
	// A game start that already shows that view (Create Server's, past its
	// module reload) hands it over the same way.
	startupLoadingHandoff = ( !mapSpawned && guiActive == NULL && !IsDedicatedServer() && RetainedUI_HasInitializationView() ) ||
		StartViewActive();
	// A start that already faded its menu to black and holds it (Create
	// Server's, under ui_retained 0) must not fade again: the restarted fade
	// would show whatever draws behind the menu that has gone.
	const bool heldBlack = wipeToBlack && wipeHold && Sys_Milliseconds() - wipeFadeStarted >= wipeFadeDuration;
	const bool fade = !noFadeWipe && !startupLoadingHandoff && !heldBlack;
	// A game started from the menus (a new game, a loaded one, a server joined)
	// fades the menu to black and goes to the start-up view at once, not to
	// black held until the loading screen builds. A level change keeps its fade.
	const bool startFromMenu = fade && ( guiActive != NULL || !mapSpawned ) && CanPresentStartView();
	if ( fade ) {
		// capture the current screen and start a wipe
		StartWipe( "gfx/wipes/fade", true );

		// immediately complete the wipe to fade out the level transition
		// run the wipe to completion
		CompleteWipe();
	}
	if ( IsMultiplayer() ) {
		// Retire the menu after its final black frame has been presented.
		SetGUI( NULL, NULL );
	}
	if ( startFromMenu ) {
		BeginStartView( false );
		startupLoadingHandoff = true;
	}

	// extract the map name from serverinfo
	idStr mapString = mapSpawnData.serverInfo.GetString( "si_map" );
	idStr filterString = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );

	idStr fullMapName = "maps/";
	fullMapName += mapString;
	fullMapName.StripFileExtension();

	// shut down the existing game if it is running
	UnloadMap();
	console->SetProcFileOutOfDate( false );
	// The level's retained documents parse on workers while the level loads.
	PrefetchRetainedLevel();

	// don't do the deferred caching if we are reloading the same map
	if ( fullMapName == currentMapName && filterString == currentFilterString ) {
		reloadingSameMap = true;
	} else {
		reloadingSameMap = false;
		currentMapName = fullMapName;
		currentFilterString = filterString;
		lastCheckPoint = -1;
	}
	levelResourcesLoaded = true;
	fileSystem->SetAssetLogName( fullMapName.c_str() );
	// Reset before BeginLevelLoadCache can publish work.  Preload workers add
	// their reads to this counter, so resetting after the generation starts can
	// nondeterministically discard bytes already read by a worker.
	fileSystem->ResetReadCount();
	idStr levelLoadCacheSettings;
	Session_BuildLevelLoadCacheSettings( levelLoadCacheSettings );
#ifdef ID_DEDICATED
	const char *levelLoadGameMode = "dedicated";
#else
	const char *levelLoadGameMode = IsMultiplayer() ? "multiplayer" : "singleplayer";
#endif
	fileSystem->BeginLevelLoadCache( fullMapName.c_str(), levelLoadGameMode,
		filterString.c_str(), levelLoadCacheSettings.c_str() );

	RetainedUI_ClearModelWorlds();
	if ( !reloadingSameMap && com_SingleDeclFile.GetBool() ) {
		declManager->FlushDecls();
		declManager->StartLoadingDecls();
		declManager->LoadDeclsFromFile();
		declManager->LoadDeclsFromFile();
		declManager->FinishLoadingDecls();
	}

	// note which media we are going to need to load
	if ( !reloadingSameMap ) {
		declManager->BeginLevelLoad();
		renderSystem->BeginLevelLoad();
		soundSystem->BeginLevelLoad();
		if ( bse ) {
			bse->BeginLevelLoad();
		}
	}

	if ( com_showLevelLoadTimes.GetBool() ) common->Printf( "GUI_LEVEL_PURGE_DONE\n" );
	uiManager->BeginLevelLoad();
	// Every GUI's media resolve again inside the load; an unchanged retained
	// document keeps its view instead of re-initializing.
	UI_ReloadForLevelLoad();
#ifndef ID_DEDICATED
	// Level-load purging clears media-use marks established at session startup.
	// Re-reference every in-game menu resource while the normal precache window
	// is active, keeping the first Escape press free of filesystem work.
	PrimeMainMenuGuiResources();
#endif

	// set the loading gui that we will wipe to
	LoadLoadingGui( mapString );

	// cause prints to force screen updates as a pacifier,
	// and draw the loading gui instead of game draws
	struct mapChangeLoadScope_t {
		idSessionLocal &sess;
		bool presentationActive;
		explicit mapChangeLoadScope_t( idSessionLocal &owner ) : sess( owner ), presentationActive( false ) {}
		~mapChangeLoadScope_t() {
			if ( presentationActive ) {
				LoadingPresentation_End();
			}
			sess.insideExecuteMapChange = false;
			sess.retainedLoadingActive = false;
			sess.loadingAssetQueueActive = false;
		}
	} mapChangeLoadScope( *this );
	openq4::NativeInputBeforeSessionChange();
	insideExecuteMapChange = true;
	startupLoadingHandoff = false;
	EndStartView();
	LoadingPresentation_Begin( "map" );
	mapChangeLoadScope.presentationActive = true;

	// if this works out we will probably want all the sizes in a def file although this solution will 
	// work for new maps etc. after the first load. we can also drop the sizes into the default.cfg
	if ( !reloadingSameMap  ) {
		bytesNeededForMapLoad = GetBytesNeededForMapLoad( mapString.c_str() );
	} else {
		bytesNeededForMapLoad = 30 * 1024 * 1024;
	}

	ClearWipe();

	// let the loading gui spin for 1 second to animate out
	ShowLoadingGui();

	// note any warning prints that happen during the load process
	common->ClearWarnings( mapString );

	// release the mouse cursor
	// before we do this potentially long operation
	Sys_GrabMouseCursor( false );

	// if net play, we get the number of clients during mapSpawnInfo processing
	if ( !idAsyncNetwork::IsActive() ) {
		numClients = 1;
	} 
	
	int start = Sys_Milliseconds();
	int phaseStart = start;
	int renderWorldMsec = 0;
	int gameInitMsec = 0;
	int playerSpawnMsec = 0;
	int cacheJoinMsec = 0;
	int mediaFinishMsec = 0;
	int mediaRenderMsec = 0;
	int mediaSoundMsec = 0;
	int mediaDeclMsec = 0;
	int mediaBseMsec = 0;
	int mediaLoadSizeMsec = 0;
	int mediaUiMsec = 0;
	int settleMsec = 0;
	int settleFrameMsec[10] = { 0 };

	common->Printf( "--------- Map Initialization ---------\n" );
	common->Printf( "Map: %s\n", mapString.c_str() );

	// let the renderSystem load all the geometry
	SetRetainedLoadingPhase( RETAINED_LOAD_MAP );
	if ( !rw->InitFromMap( fullMapName ) ) {
		common->Error( "couldn't load %s", fullMapName.c_str() );
	}
	renderWorldMsec = Sys_Milliseconds() - phaseStart;
	phaseStart = Sys_Milliseconds();

	// for the synchronous networking we needed to roll the angles over from
	// level to level, but now we can just clear everything
	usercmdGen->InitForNewMap();
	memset( &mapSpawnData.mapSpawnUsercmd, 0, sizeof( mapSpawnData.mapSpawnUsercmd ) );

	// set the user info
	for ( i = 0; i < numClients; i++ ) {
		game->SetUserInfo( i, mapSpawnData.userInfo[i], false );
		game->SetPersistentPlayerInfo( i, mapSpawnData.persistentPlayerInfo[i] );
	}

	// load and spawn all other entities ( from a savegame possibly )
	SetRetainedLoadingPhase( RETAINED_LOAD_WORLD );
	if ( loadingSaveGame && savegameFile ) {
		if ( game->InitFromSaveGame( fullMapName, rw, savegameFile ) == false ) {
			// If the loadgame failed, restart the map with the player persistent data
			openq4::NativeInputBeforeSessionChange();
			loadingSaveGame = false;
			fileSystem->CloseFile( savegameFile );
			savegameFile = NULL;

			game->SetServerInfo( mapSpawnData.serverInfo );
			game->InitFromNewMap( fullMapName, rw, idAsyncNetwork::server.IsActive(), idAsyncNetwork::client.IsActive(), Sys_Milliseconds() );
		}
	} else {
		game->SetServerInfo( mapSpawnData.serverInfo );
		game->InitFromNewMap( fullMapName, rw, idAsyncNetwork::server.IsActive(), idAsyncNetwork::client.IsActive(), Sys_Milliseconds() );
	}
	gameInitMsec = Sys_Milliseconds() - phaseStart;
	phaseStart = Sys_Milliseconds();

	if ( !idAsyncNetwork::IsActive() && !loadingSaveGame ) {
		// spawn players
		for ( i = 0; i < numClients; i++ ) {
			game->SpawnPlayer( i, false, NULL );
		}
	}
	playerSpawnMsec = Sys_Milliseconds() - phaseStart;
	phaseStart = Sys_Milliseconds();
	// The single-player spawn took its HUD and weapon wheel documents.
	SettleRetainedLevelPrefetch();
	PrecacheRetainedLevelImages();
	fileSystem->FinishLevelLoadCache( true );
	cacheJoinMsec = Sys_Milliseconds() - phaseStart;
	phaseStart = Sys_Milliseconds();

	// actually purge/load the media
	int mediaPhaseStart = phaseStart;
	if ( !reloadingSameMap ) {
		renderSystem->EndLevelLoad();
		SetRetainedLoadingPhase( RETAINED_LOAD_FINISHING );
		mediaRenderMsec = Sys_Milliseconds() - mediaPhaseStart;
		mediaPhaseStart = Sys_Milliseconds();
		soundSystem->EndLevelLoad( fullMapName.c_str() );
		mediaSoundMsec = Sys_Milliseconds() - mediaPhaseStart;
		mediaPhaseStart = Sys_Milliseconds();
		declManager->EndLevelLoad();
		mediaDeclMsec = Sys_Milliseconds() - mediaPhaseStart;
		mediaPhaseStart = Sys_Milliseconds();
		if ( bse ) {
			bse->EndLevelLoad();
		}
		mediaBseMsec = Sys_Milliseconds() - mediaPhaseStart;
		mediaPhaseStart = Sys_Milliseconds();
		SetBytesNeededForMapLoad( mapString.c_str(), fileSystem->GetReadCount() );
		mediaLoadSizeMsec = Sys_Milliseconds() - mediaPhaseStart;
		mediaPhaseStart = Sys_Milliseconds();
	}
	uiManager->EndLevelLoad();
	mediaUiMsec = Sys_Milliseconds() - mediaPhaseStart;
	FS_ReleaseLevelLoadCache();
	mediaFinishMsec = Sys_Milliseconds() - phaseStart;
	phaseStart = Sys_Milliseconds();

	if ( !idAsyncNetwork::IsActive() && !loadingSaveGame ) {
		// run a few frames to allow everything to settle
		for ( i = 0; i < 10; i++ ) {
			const int settleFrameStart = Sys_Milliseconds();
			game->RunFrame( mapSpawnData.mapSpawnUsercmd, 0, true, 0 ); // serverGameFrame isn't used
			settleFrameMsec[i] = Sys_Milliseconds() - settleFrameStart;
		}
	}
	settleMsec = Sys_Milliseconds() - phaseStart;

	// hand back what the load allocated and freed (on glibc it sits in the job
	// workers' malloc arenas) before play starts
	phaseStart = Sys_Milliseconds();
	Sys_ReleaseFreeHeapMemory();
	const int heapReleaseMsec = Sys_Milliseconds() - phaseStart;

	// The first frame of play does one-time work: programs linked and render
	// targets made on first use, the driver's first draws, the HUD's first
	// raster. Done here, behind the loading screen, it no longer stalls the
	// hand-off into the level.
	const int warmFrameMsec = WarmFirstGameFrame();
	if ( warmFrameMsec > 0 ) {
		PacifierUpdate();
	}

	common->Printf ("-----------------------------------\n");

	int	msec = Sys_Milliseconds() - start;
	common->Printf( "%6d msec to load %s\n", msec, mapString.c_str() );
	if ( com_showLevelLoadTimes.GetBool() ) {
		common->Printf(
			"Map load phases: renderWorld=%d gameInit=%d playerSpawn=%d cacheJoin=%d mediaFinish=%d settle=%d total=%d msec\n",
			renderWorldMsec,
			gameInitMsec,
			playerSpawnMsec,
			cacheJoinMsec,
			mediaFinishMsec,
			settleMsec,
			msec );
		common->Printf(
			"Map media phases: render=%d sound=%d decl=%d bse=%d loadSize=%d ui=%d total=%d msec\n",
			mediaRenderMsec,
			mediaSoundMsec,
			mediaDeclMsec,
			mediaBseMsec,
			mediaLoadSizeMsec,
			mediaUiMsec,
			mediaFinishMsec );
		if ( settleMsec > 0 ) {
			common->Printf(
				"Map settle frames: %d %d %d %d %d %d %d %d %d %d msec\n",
				settleFrameMsec[0],
				settleFrameMsec[1],
				settleFrameMsec[2],
				settleFrameMsec[3],
				settleFrameMsec[4],
				settleFrameMsec[5],
				settleFrameMsec[6],
				settleFrameMsec[7],
				settleFrameMsec[8],
				settleFrameMsec[9] );
		}
		common->Printf( "Map heap release: %d msec\n", heapReleaseMsec );
		common->Printf( "Map first-frame warm-up: %d msec\n", warmFrameMsec );
	}

	// let the game trigger interaction generation after the first game frame
	// so lights and entities have presented to the render world.

	common->PrintWarnings();

	// The phase line reports the load time once the level is ready, in tenths
	// of a second as the language writes them (#str_231534, "%d.%d s").
	const int loadTenths = Max( 0, msec + 50 ) / 100;
	SetRetainedLoadingPhase( RETAINED_LOAD_READY,
		va( common->GetLanguageDict()->GetString( "#str_231534" ), loadTenths / 10, loadTenths % 10 ) );
	if ( guiLoading ) {
		float pct = idMath::ClampFloat( 0.0f, 1.0f, guiLoading->State().GetFloat( "map_loading" ) );
		while ( pct < 1.0f ) {
			Session_BeginBlockingLoadPresentationFrame();

			// Ease out quickly to full once loading has completed while keeping the motion smooth.
			const float remaining = 1.0f - pct;
			const float step = Max( 0.01f, remaining * 0.25f );
			pct = Min( 1.0f, pct + step );

			guiLoading->SetStateFloat( "map_loading", pct );
			guiLoading->StateChanged( common->GetPresentationTime() );
			Sys_GenerateEvents();
			UpdateScreen();
		}
		// Diagnostic: the finished loading screen, as the screenshot command
		// draws it while the load still owns the screen. Console commands do
		// not run inside a load, so nothing else can capture it.
		if ( com_captureLoadingScreen.GetBool() ) {
			static int loadingScreenCaptures = 0;
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "screenshot \"screenshots/loading_%d.tga\"", ++loadingScreenCaptures ) );
		}
	}

	const int loadingContinueAutoAdvanceMsec = idMath::ClampInt( 0, 60000, com_loadingContinueAutoAdvance.GetInteger() );
	const bool logLoadingContinueGate = ( loadingContinueAutoAdvanceMsec > 0 ) || ( com_showFramePacing.GetInteger() >= 2 );
	const bool waitForSPContinue =
		guiLoading &&
		!IsMultiplayer() &&
		!idAsyncNetwork::IsActive() &&
		!loadingSaveGame &&
		!com_skipLoadingContinue.GetBool();
	if ( !waitForSPContinue && logLoadingContinueGate ) {
		common->Printf( "Loading continue gate skipped (guiLoading=%d, isMultiplayer=%d, async=%d, loadingSaveGame=%d, skipCvar=%d)\n",
			guiLoading != NULL ? 1 : 0,
			IsMultiplayer() ? 1 : 0,
			idAsyncNetwork::IsActive() ? 1 : 0,
			loadingSaveGame ? 1 : 0,
			com_skipLoadingContinue.GetBool() ? 1 : 0 );
	}
	bool loadingScreenContinued = false;
	if ( waitForSPContinue ) {
		Session_BeginBlockingLoadPresentationFrame();
		guiLoading->HandleNamedEvent( "FinishedLoading" );
		guiLoading->StateChanged( common->GetPresentationTime() );
		// The completion sound plays in the menu world, the world the session
		// plays under a loading screen (SetPlayingSoundWorld). The load emptied
		// it, and the level's own sounds stay out of the mix until the press.
		// The load muted sound and stopped the sound clock, and the gate holds
		// inside the map change, where Frame never mixes, so the gate mixes for
		// itself. A sound started at the stale clock would count as played out.
		const bool loadingScreenSounds = Session_LoadingScreenPlaysStockSounds( guiLoading, retainedLoadingActive );
		if ( loadingScreenSounds ) {
			SetPlayingSoundWorld( menuSoundWorld );
			soundSystem->SetMute( false );
			soundSystem->Render();
			Session_PlayLoadingScreenSound( "load_screen_ready", logLoadingContinueGate );
		}
		UpdateScreen();

		if ( logLoadingContinueGate ) {
			common->Printf( "Loading continue gate entered%s\n",
				loadingContinueAutoAdvanceMsec > 0 ? va( " (auto-advance %d ms)", loadingContinueAutoAdvanceMsec ) : "" );
		}

		bool waitingForContinue = true;
		bool acceptContinueInput = false;
		bool loadingContinueAutoAdvanced = false;
		const int loadingContinueStartTime = common->GetPresentationTime();
		openQ4_SetLoadingContinueInputActive( true );
		while ( waitingForContinue ) {
			Sys_GenerateEvents();

			while ( waitingForContinue ) {
				sysEvent_t ev = eventLoop->GetEvent();
				if ( ev.evType == SE_NONE ) {
					break;
				}

				if ( ev.evType == SE_KEY ) {
					idKeyInput::PreliminaryKeyEvent( ev.evValue, ( ev.evValue2 != 0 ) );
				} else if ( ev.evType == SE_MOUSE ) {
					idKeyInput::PreliminaryMouseEvent( ev.evValue, ev.evValue2 );
				} else if ( ev.evType == SE_JOYSTICK_AXIS ) {
					idKeyInput::PreliminaryJoystickEvent( ev.evValue2 );
				}

				if ( ev.evType == SE_CONSOLE ) {
					cmdSystem->BufferCommandText( CMD_EXEC_APPEND, (char *)ev.evPtr );
					cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "\n" );
				} else if ( waitingForContinue && acceptContinueInput &&
						( ( ev.evType == SE_KEY && ev.evValue2 && Session_IsLoadingContinueKey( ev.evValue ) ) ||
						  ( ev.evType == SE_CHAR && Session_IsLoadingContinueChar( ev.evValue ) ) ) ) {
					waitingForContinue = false;
				}

				if ( ev.evPtr ) {
					Mem_Free( ev.evPtr );
				}
			}

			if ( waitingForContinue && loadingContinueAutoAdvanceMsec > 0 ) {
				const int elapsedMsec = Max( 0, common->GetPresentationTime() - loadingContinueStartTime );
				if ( elapsedMsec >= loadingContinueAutoAdvanceMsec ) {
					loadingContinueAutoAdvanced = true;
					waitingForContinue = false;
				}
			}

			if ( waitingForContinue ) {
				if ( Session_FindPresentationCap() > 0 ) {
					Session_BeginBlockingLoadPresentationFrame();
				}
				// Touching a controller, or the mouse, switches the prompt: the
				// retained screen's adapter publishes prompt.glyphs as it redraws.
				UpdateScreen();
				if ( loadingScreenSounds ) {
					UpdateSoundWorldFocus();
					soundSystem->Render();
				}
				if ( Session_FindPresentationCap() <= 0 ) {
					Sys_Sleep( static_cast<int>( idMath::Ceil( common->GetUserCmdMsecFloat() ) ) );
					com_frameRealTime = Sys_Milliseconds();
				}
				acceptContinueInput = true;
			}
		}
		openQ4_SetLoadingContinueInputActive( false );
		// The auto-accept stands in for the player's press, and sounds as one.
		loadingScreenContinued = loadingScreenSounds;

		if ( logLoadingContinueGate ) {
			const int loadingContinueElapsedMsec = Max( 0, common->GetPresentationTime() - loadingContinueStartTime );
			common->Printf( "Loading continue gate completed via %s after %d ms\n",
				loadingContinueAutoAdvanced ? "auto-advance" : "input", loadingContinueElapsedMsec );
		}

		// The same key/button used to continue would otherwise remain latched into
		// the first gameplay frame and can immediately trigger gameplay input.
		idKeyInput::ClearStates();
		Sys_ClearInputEvents();
	}

	LoadingPresentation_End();
	mapChangeLoadScope.presentationActive = false;

	// capture the current screen and start a wipe, unless a multiplayer join
	// keeps the loading screen up for the Welcome card: its fade replaces it
	if ( !BeginRetainedLoadingHold() ) {
		StartWipe( "gfx/wipes/fade_blend" );
	}

	usercmdGen->Clear();
#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	// a level change made in play never shows the shell play stopping, so it
	// drops its own touch state (a latched Objectives toggle) here
	if ( OpenQ4_Apple_OnMapLoaded != NULL ) {
		OpenQ4_Apple_OnMapLoaded();
	}
#endif

	// start saving commands for possible writeCmdDemo usage
	logIndex = 0;
	statIndex = 0;
	lastSaveIndex = 0;

	// don't bother spinning over all the tics we spent loading
	lastGameTic = latchedTicNumber = com_ticNumber;
	HandleAppResume( true );

	// remove any prints from the notify lines
	console->ClearNotifyLines();

	// stop drawing the laoding screen
	openq4::NativeInputBeforeSessionChange();
	insideExecuteMapChange = false;
	retainedLoadingActive = false;

	// openQ4: Doom 3 raised the process's working set for the load and reset it
	// here with Sys_SetPhysicalWorkMemory( -1, -1 ). Only the reset survived,
	// and on Windows it empties the working set: 100 ms of trimming between the
	// loading screen and the level, then page faults through the first frames.
	// The heap release above already returns what the load freed.

	// set the game sound world for playback
	SetPlayingSoundWorld( sw );

	// when loading a save game the sound is paused
	if ( sw->IsPaused() ) {
		// unpause the game sound world
		sw->UnPause();
	}

	// restart entity sound playback
	soundSystem->SetMute( false );

	// The press sounds in the game world that takes over from the loading
	// screen, as the stock screen's "close ; play load_screen_click" did.
	if ( loadingScreenContinued ) {
		Session_PlayLoadingScreenSound( "load_screen_click", logLoadingContinueGate );
	}

	// we are valid for game draws now
	mapSpawned = true;
	if ( IsDedicatedServer() ) {
		common->Printf( "Dedicated map ready: %s\n", mapString.c_str() );
	}
	ResetFramePacingStats();
	Sys_ClearEvents();

	// A campaign recording resumes with this level as its next segment.
	ContinueRenderDemoAfterMapChange();
}

/*
===============
LoadGame_f
===============
*/
static bool Session_CommandRequestsQuickSave( const idCmdArgs &args ) {
	return args.Argc() < 2 || !idStr::Icmp( args.Argv(1), "quick" );
}

static const char *Session_CommandLoadGameName( const idCmdArgs &args ) {
	return Session_CommandRequestsQuickSave( args ) ? NULL : args.Argv(1);
}

static saveType_t Session_CommandSaveGameType( const idCmdArgs &args ) {
	if ( Session_CommandRequestsQuickSave( args ) ) {
		return ST_QUICK;
	}
	if ( !idStr::Icmp( args.Argv(1), "checkPoint" ) ) {
		return ST_CHECKPOINT;
	}
	return ST_REGULAR;
}

static const char *Session_CommandSaveGameName( const idCmdArgs &args ) {
	return ( Session_CommandSaveGameType( args ) == ST_REGULAR ) ? args.Argv(1) : NULL;
}

void LoadGame_f( const idCmdArgs &args ) {
	console->Close();
	sessLocal.LoadGame( Session_CommandLoadGameName( args ) );
}

#ifndef ID_DEDICATED
/*
===============
LoadNewestGame_f

openq4://continue and the Continue App Intent: the title's CONTINUE. While the
retained title presents it is that CONTINUE, which opens the Load Game page
with the reason a load fails; elsewhere the newest save loads. A game already
running is the one to continue, so it is never replaced by a save.
===============
*/
static void LoadNewestGame_f( const idCmdArgs & ) {
	console->Close();
	if ( sessLocal.mapSpawned ) {
		common->Printf( "loadNewestGame: a game is already running\n" );
		return;
	}
	if ( sessLocal.guiRetainedHome != NULL && sessLocal.guiActive == sessLocal.guiMainMenu ) {
		sessLocal.HandleRetainedSessionRequest( sessLocal.guiRetainedHome, "continue" );
		return;
	}
	idStrList fileList;
	idList<fileTIME_T> fileTimes;
	sessLocal.GetSaveGameList( fileList, fileTimes );
	if ( fileTimes.Num() == 0 ) {
		common->Printf( "loadNewestGame: no saved game to continue\n" );
		return;
	}
	sessLocal.LoadGame( fileList[ fileTimes[0].index ].c_str() );
}
#endif

/*
===============
SaveGame_f
===============
*/
void SaveGame_f( const idCmdArgs &args ) {
	sessLocal.SaveGame( Session_CommandSaveGameName( args ), Session_CommandSaveGameType( args ) );
}

// Exercise the existing autosave serializer at a suspended cinematic beat.
// Normal player saves still obey the cinematic restriction in SaveGame().
#ifndef ID_DEDICATED
static void TestAutoSave_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 || !cvarSystem->GetCVarBool( "developer" ) ) {
		common->Printf( "testAutoSave <slot> requires developer 1\n" );
		return;
	}
	const bool saved = sessLocal.SaveGame( args.Argv( 1 ), ST_AUTO );
	common->Printf( "TEST_AUTOSAVE slot=%s saved=%d\n", args.Argv( 1 ), saved ? 1 : 0 );
}
#endif

/*
===============
TakeViewNotes_f
===============
*/
void TakeViewNotes_f( const idCmdArgs &args ) {
	const char *p = ( args.Argc() > 1 ) ? args.Argv( 1 ) : "";
	sessLocal.TakeNotes( p );
}

/*
===============
TakeViewNotes2_f
===============
*/
void TakeViewNotes2_f( const idCmdArgs &args ) {
	const char *p = ( args.Argc() > 1 ) ? args.Argv( 1 ) : "";
	sessLocal.TakeNotes( p, true );
}

/*
===============
idSessionLocal::TakeNotes
===============
*/
void idSessionLocal::TakeNotes( const char *p, bool extended ) {
// jmarshall - notes
/*
	if ( !mapSpawned ) {
		common->Printf( "No map loaded!\n" );
		return;
	}

	if ( extended ) {
		guiTakeNotes = uiManager->FindGui( "guis/takeNotes2.gui", true, false, true );

#if 0
		const char *people[] = {
			"Nobody", "Adam", "Brandon", "David", "PHook", "Jay", "Jake",
				"PatJ", "Brett", "Ted", "Darin", "Brian", "Sean"
		};
#else
		const char *people[] = {
			"Tim", "Kenneth", "Robert", 
			"Matt", "Mal", "Jerry", "Steve", "Pat",
			"Xian", "Ed", "Fred", "James", "Eric", "Andy", "Seneca", "Patrick", "Kevin",
			"MrElusive", "Jim", "Brian", "John", "Adrian", "Nobody"
		};
#endif
		const int numPeople = sizeof( people ) / sizeof( people[0] );

		idListGUI * guiList_people = uiManager->AllocListGUI();
		guiList_people->Config( guiTakeNotes, "person" );
		for ( int i = 0; i < numPeople; i++ ) {
			guiList_people->Push( people[i] );
		}
		uiManager->FreeListGUI( guiList_people );

	} else {
		guiTakeNotes = uiManager->FindGui( "guis/takeNotes.gui", true, false, true );
	}

	SetGUI( guiTakeNotes, NULL );
	guiActive->SetStateString( "note", "" );
	guiActive->SetStateString( "notefile", p );
	guiActive->SetStateBool( "extended", extended );
	guiActive->Activate( true, com_frameTime );
*/
}

/*
===============
Session_Hitch_f
===============
*/
void Session_Hitch_f( const idCmdArgs &args ) {
	idSoundWorld *sw = soundSystem->GetPlayingSoundWorld();
	if ( sw ) {
		soundSystem->SetMute(true);
		sw->Pause();
		Sys_EnterCriticalSection();
	}
	if ( args.Argc() == 2 ) {
		Sys_Sleep( atoi(args.Argv(1)) );
	} else {
		Sys_Sleep( 100 );
	}
	if ( sw ) {
		Sys_LeaveCriticalSection();
		sw->UnPause();
		soundSystem->SetMute(false);
	}
}

/*
===============
idSessionLocal::ScrubSaveGameFileName

Turns a bad file name into a good one or your money back
===============
*/
void idSessionLocal::ScrubSaveGameFileName( idStr &saveFileName ) const {
	int i;
	idStr inFileName;

	inFileName = saveFileName;
	//inFileName.RemoveColors();
	inFileName.StripFileExtension();

	saveFileName.Clear();

	int len = inFileName.Length();
	for ( i = 0; i < len; i++ ) {
		if ( strchr( "',.~!@#$%^&*()[]{}<>\\|/=?+;:-\'\"", inFileName[i] ) ) {
			// random junk
			saveFileName += '_';
		} else if ( (const unsigned char)inFileName[i] >= 128 ) {
			// high ascii chars
			saveFileName += '_';
		} else if ( inFileName[i] <= ' ' ) {
			// Avoid whitespace and control characters in save-slot filenames.
			saveFileName += '_';
		} else {
			saveFileName += inFileName[i];
		}
	}

	static const int MAX_SAVEGAME_BASENAME = 96;
	if ( saveFileName.Length() > MAX_SAVEGAME_BASENAME ) {
		saveFileName = saveFileName.Left( MAX_SAVEGAME_BASENAME );
	}

	idStr deviceName = saveFileName;
	deviceName.ToUpper();
	const bool reservedDeviceName =
		deviceName.Icmp( "CON" ) == 0 ||
		deviceName.Icmp( "PRN" ) == 0 ||
		deviceName.Icmp( "AUX" ) == 0 ||
		deviceName.Icmp( "NUL" ) == 0 ||
		deviceName.Icmp( "CLOCK_" ) == 0 ||
		( deviceName.Length() == 4 &&
			( deviceName.Left( 3 ).Icmp( "COM" ) == 0 || deviceName.Left( 3 ).Icmp( "LPT" ) == 0 ) &&
			deviceName[3] >= '1' && deviceName[3] <= '9' );
	if ( reservedDeviceName ) {
		saveFileName = "_" + saveFileName;
	}
}

struct sessionSaveStorageJob_t {
	std::string path, payload, descriptionPath, description, error;
	// Destroy/join jobs before releasing the immutable source. The worker only
	// reads snapshotData; it never calls idFile, VFS or game interfaces.
	std::unique_ptr<idFile> snapshot;
	const char *snapshotData = nullptr;
	bool success = false;
	unsigned int protectedLength = 0;
	unsigned int checksum = 0;
	double msec = 0.0;
	std::unique_ptr<idJobList> jobs;
};

// No game, VFS, console or CVar calls are made by commit workers. Renames are
// durable (see Session_MoveSaveFileDurably) and the exact remove is
// thread-safe; metadata inspection also rejects nonregular leaf paths and
// distinguishes a missing file from an access error.
struct sessionSaveCommitFileOps_t {
	// Set when a rename happened but its durability barrier was not confirmed.
	std::string durabilityUnconfirmed;
	bool Exists( const std::string& path, bool& exists, std::string& error ) {
		std::error_code code;
		std::filesystem::file_status status;
		try {
			status = std::filesystem::symlink_status( std::filesystem::path( path ), code );
		} catch ( const std::exception & ) {
			code = std::make_error_code( std::errc::invalid_argument );
		}
		if ( status.type() == std::filesystem::file_type::not_found ) { exists = false; return true; }
		if ( code || !std::filesystem::is_regular_file( status ) ) {
			error = "cannot inspect regular save file: " + path;
			return false;
		}
		exists = true;
		return true;
	}
	bool Move( const std::string& from, const std::string& to, std::string& error ) {
		return Session_MoveSaveFileDurably( from, to, durabilityUnconfirmed, error );
	}
	bool Remove( const std::string& path, std::string& error ) {
		bool exists = false;
		if ( !Exists( path, exists, error ) ) return false;
		if ( !exists ) return true;
#if defined( USE_SDL3 ) && !defined( _WIN32 )
		if ( SDL_RemovePath( path.c_str() ) ) return true;
		error = SDL_GetError();
#else
		// SDL reads paths as UTF-8; Windows OS paths are ANSI code page text.
		std::error_code code;
		try {
			std::filesystem::remove( std::filesystem::path( path ), code );
		} catch ( const std::exception & ) {
			code = std::make_error_code( std::errc::invalid_argument );
		}
		if ( !code ) return true;
		error = code.message();
#endif
		return false;
	}
};

struct sessionSaveCommitJob_t {
	std::array<openq4::SaveGameTransactionFile, 3> files;
	openq4::SaveGameTransactionResult result;
	std::string durabilityUnconfirmed;
	bool removePreview = false;
	double msec = 0.0;
	// Join before releasing any strings/state read by the worker.
	std::unique_ptr<idJobList> jobs;
};

#ifndef ID_DEDICATED
static void Session_CommitCheckpointFiles( const idJobContext& context ) {
	auto& commit = *static_cast<sessionSaveCommitJob_t*>( context.data );
	const auto begin = std::chrono::steady_clock::now();
	try {
		sessionSaveCommitFileOps_t ops;
		commit.result = openq4::CommitSaveGame( commit.files, ops, commit.removePreview );
		commit.durabilityUnconfirmed = ops.durabilityUnconfirmed;
	} catch ( const std::exception& error ) {
		// The exact paths and recovery sentinels must survive an interrupted job.
		commit.result.recoveryNeeded = true;
		commit.result.error = error.what();
	}
	commit.msec = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - begin ).count();
}

static bool Session_QueueCheckpointCommit( sessionSaveCommitJob_t& commit ) {
	commit.jobs = jobSystem.CreateJobList( "checkpoint-commit", 1, 0, idJobPriority::LOW );
	if ( commit.jobs && commit.jobs->AddJob( Session_CommitCheckpointFiles, &commit ) ) {
		const auto submitted = commit.jobs->Submit();
		if ( submitted == idJobSubmitResult::ACCEPTED || submitted == idJobSubmitResult::EXECUTED_SYNCHRONOUSLY ) return true;
	}
	commit.jobs.reset();
	return false;
}
#endif

struct sessionSavePreviewJob_t {
	std::string path, error;
	std::unique_ptr<idJobList> jobs;
	bool success = false;
	double msec = 0.0;
};

// PollSavePreview has closed the renderer's small JPEG before this job starts.
// Persist and verify that exact image off the game thread; ordinary saves and
// unavailable/disabled workers retain the existing checked synchronous path.
static void Session_PersistCheckpointPreview( const idJobContext &context ) {
	sessionSavePreviewJob_t &preview = *static_cast<sessionSavePreviewJob_t *>( context.data );
	const auto begin = std::chrono::steady_clock::now();
	constexpr size_t maxThumbnailBytes = 256 * 1024;
	std::string bytes;
	if ( openq4::DurableReadExact( preview.path, maxThumbnailBytes, bytes, preview.error ) == openq4::DurableReadResult::Present &&
		bytes.size() >= 18 && bytes.size() <= maxThumbnailBytes ) {
		const unsigned char *data = reinterpret_cast<const unsigned char *>( bytes.data() );
		const size_t size = bytes.size();
		// This proof is deliberately limited to the renderer's baseline 8-bit
		// 3-component 320x240 JPEG output, not arbitrary save-menu images.
		bool valid = data[0] == 0xFF && data[1] == 0xD8 && data[size - 2] == 0xFF && data[size - 1] == 0xD9;
		bool sawSof0 = false;
		bool sawSos = false;
		size_t pos = 2;
		while ( valid && pos + 1 < size ) {
			if ( data[pos] != 0xFF ) {
				valid = false;
				break;
			}
			while ( pos < size && data[pos] == 0xFF ) ++pos;
			if ( pos >= size ) {
				valid = false;
				break;
			}
			const unsigned char marker = data[pos++];
			if ( marker == 0xDA ) {
				sawSos = true;
				break;
			}
			if ( marker == 0xD9 ) break;
			if ( marker == 0x01 || ( marker >= 0xD0 && marker <= 0xD8 ) ) continue;
			if ( pos + 2 > size ) {
				valid = false;
				break;
			}
			const size_t segLen = ( static_cast<size_t>( data[pos] ) << 8 ) | static_cast<size_t>( data[pos + 1] );
			if ( segLen < 2 || pos + segLen > size ) {
				valid = false;
				break;
			}
			if ( marker == 0xC0 ) {
				if ( segLen < 8 || data[pos + 2] != 8 ||
					( ( static_cast<int>( data[pos + 3] ) << 8 ) | static_cast<int>( data[pos + 4] ) ) != 240 ||
					( ( static_cast<int>( data[pos + 5] ) << 8 ) | static_cast<int>( data[pos + 6] ) ) != 320 ||
					data[pos + 7] != 3 ) {
					valid = false;
					break;
				}
				sawSof0 = true;
			} else if ( marker >= 0xC1 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC ) {
				valid = false;
				break;
			}
			pos += segLen;
		}
		if ( valid && sawSof0 && sawSos && openq4::DurableReplaceExact( preview.path, bytes, preview.error ) ) {
			std::string verified;
			preview.success = openq4::DurableReadExact( preview.path, bytes.size(), verified, preview.error ) == openq4::DurableReadResult::Present &&
				verified == bytes;
		}
	}
	if ( !preview.success && preview.error.empty() ) preview.error = "checkpoint preview validation or readback failed";
	preview.msec = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - begin ).count();
}

static void Session_QueueCheckpointPreview( sessionSavePreviewJob_t &preview ) {
	if ( !jobSystem.IsInitialized() || jobSystem.IsSynchronous() ) return;
	preview.jobs = jobSystem.CreateJobList( "checkpoint-preview", 1, 0, idJobPriority::LOW );
	if ( preview.jobs && preview.jobs->AddJob( Session_PersistCheckpointPreview, &preview ) ) {
		const idJobSubmitResult submitted = preview.jobs->Submit();
		if ( submitted == idJobSubmitResult::ACCEPTED || submitted == idJobSubmitResult::EXECUTED_SYNCHRONOUSLY ) return;
	}
	preview.jobs.reset();
}

// No VFS, console, game, renderer or CVar access on this worker. Its exact path
// and immutable bytes are owned until the job is joined. DurableFile supplies
// checked writes, sync and native Unicode paths on each supported platform.
#ifndef ID_DEDICATED
static void Session_WriteCheckpointPayload( const idJobContext &context ) {
	sessionSaveStorageJob_t &storage = *static_cast<sessionSaveStorageJob_t *>( context.data );
	const auto begin = std::chrono::steady_clock::now();
	if ( storage.snapshotData != nullptr ) {
		storage.payload.assign( storage.snapshotData, storage.protectedLength );
	}
	const unsigned int size = static_cast<unsigned int>( storage.payload.size() );
	const unsigned int checksum = CRC32_BlockChecksum( storage.payload.data(), static_cast<int>( size ) );
	storage.protectedLength = size;
	storage.checksum = checksum;
	const unsigned int trailer[] = { SESSION_OPENQ4_SAVEGAME_INTEGRITY_MAGIC,
		SESSION_OPENQ4_SAVEGAME_INTEGRITY_VERSION, size, checksum };
	for ( unsigned int value : trailer ) {
		for ( int shift = 0; shift < 32; shift += 8 ) storage.payload.push_back( static_cast<char>( value >> shift ) );
	}
	if ( openq4::DurableReplaceExact( storage.path, storage.payload, storage.error ) ) {
		std::string verified;
		if ( openq4::DurableReadExact( storage.path, storage.payload.size(), verified, storage.error ) == openq4::DurableReadResult::Present ) {
			storage.success = verified == storage.payload;
			if ( !storage.success ) storage.error = "checkpoint payload readback differs from its snapshot";
		}
	}
	if ( storage.success ) {
		storage.success = openq4::DurableReplaceExact( storage.descriptionPath, storage.description, storage.error );
		if ( storage.success ) {
			std::string verified;
			storage.success = openq4::DurableReadExact( storage.descriptionPath, storage.description.size(), verified, storage.error ) == openq4::DurableReadResult::Present &&
				verified == storage.description;
			if ( !storage.success && storage.error.empty() ) storage.error = "checkpoint description readback differs from its snapshot";
		}
	}
	storage.msec = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - begin ).count();
}

static bool Session_QueueCheckpointStorage( sessionSaveStorageJob_t &storage, idFile *&fileOut, bool copyOnWorker ) {
	storage.jobs = jobSystem.CreateJobList( "checkpoint-storage", 1, 0, idJobPriority::LOW );
	if ( copyOnWorker ) {
		storage.protectedLength = static_cast<unsigned int>( fileOut->Length() );
		storage.snapshotData = fileOut->GetDataPtr();
		storage.snapshot.reset( fileOut );
		fileOut = NULL;
	} else {
		storage.payload.assign( fileOut->GetDataPtr(), fileOut->Length() );
	}
	if ( storage.jobs && storage.jobs->AddJob( Session_WriteCheckpointPayload, &storage ) ) {
		const idJobSubmitResult submitted = storage.jobs->Submit();
		if ( submitted == idJobSubmitResult::ACCEPTED || submitted == idJobSubmitResult::EXECUTED_SYNCHRONOUSLY ) return true;
	}
	// No job was accepted. Return ownership to the checked synchronous
	// fallback without losing or copying the completed snapshot.
	if ( storage.snapshot ) fileOut = storage.snapshot.release();
	storage.snapshotData = nullptr;
	return false;
}
#endif

// Game serializers issue many small writes and query the offset for each field.
// Keep those operations in memory; stdio ftell can query the OS even while its
// write buffer is populated. The committed bytes and transaction stay identical.
class sessionSaveSnapshot_t : public idFile_Memory {
public:
	explicit sessionSaveSnapshot_t( const char *name ) : idFile_Memory( name ) {
		// Most checkpoints fit the bounded background-storage payload. Allocate
		// that much on the first write instead of repeatedly copying live-state
		// bytes while the game thread builds its snapshot.
		SetGranularity( static_cast<int>( openq4::DurableFileMaxBytes ) );
	}
	virtual int Write( const void *buffer, int length ) {
		const int limit = SESSION_MAX_SAVEGAME_BYTES - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES;
		if ( length > 0 && length > limit - Tell() ) {
			common->Error( "Savegame snapshot exceeds maximum size %d", limit );
			return 0;
		}
		return idFile_Memory::Write( buffer, length );
	}
};

class sessionSaveProfile_t {
public:
	sessionSaveProfile_t() : enabled( com_saveGameProfile.GetBool() ), count( 0 ), last( enabled ? Sys_GetClockTicks() : 0.0 ) {}
	void Mark( const char *name ) {
		if ( enabled && count < 24 ) {
			const double now = Sys_GetClockTicks();
			names[count] = name;
			msec[count++] = ( now - last ) * 1000.0 / Sys_ClockTicksPerSecond();
			last = now;
		}
	}
	void Report( const char *slot ) const {
		if ( !enabled ) return;
		double total = 0.0;
		for ( int i = 0; i < count; ++i ) {
			common->Printf( "Save profile: slot=%s phase=%s ms=%.3f\n", slot, names[i], msec[i] );
			total += msec[i];
		}
		common->Printf( "Save profile: slot=%s phase=total ms=%.3f\n", slot, total );
	}
	void Resume() { if ( enabled ) last = Sys_GetClockTicks(); }
private:
	bool enabled;
	int count;
	double last;
	const char *names[24];
	double msec[24];
};

/*
===============
idSessionLocal::SaveForSuspension

Android may end a backgrounded app at any time without another call, so
single player is saved as it leaves the foreground (ui-visual-design.md
13.6: saves survive process death). The save is the "Suspended" autosave:
it needs no screenshot, which a backgrounded window cannot draw, it rolls
over each time and CONTINUE, which resumes the newest save, finds it after a
restart. Nothing is saved, and no message is shown, where a save would be
refused or would not resume cleanly: multiplayer, menus over a level that is
not running, loading, demos, cinematics, death or a failed objective.
===============
*/
static idCVar com_suspendSave( "com_suspendSave", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,
	"Android: save single player as 'Suspended' whenever the app goes to the background, so the system ending it there loses no progress" );

bool idSessionLocal::SaveForSuspension( void ) {
#if defined( __ANDROID__ ) && !defined( ID_DEDICATED )
	if ( !com_suspendSave.GetBool() || !mapSpawned || insideExecuteMapChange || IsMultiplayer() || readDemo
			|| IsDemoPlaybackActive() || com_editorActive || game == NULL || idAsyncNetwork::IsActive() ) {
		return false;
	}
	if ( game->InCinematic() || objectiveFailed || game->GetPersistentPlayerInfo( 0 ).GetInt( "health" ) <= 0
			|| Sys_GetDriveFreeSpace( cvarSystem->GetCVarString( "fs_savepath" ) ) < 25 ) {
		common->Printf( "Not saving for the background: the game cannot be saved now\n" );
		return false;
	}
	common->Printf( "Saving 'Suspended' as the app goes to the background\n" );
	return SaveGame( "Suspended", ST_AUTO );
#else
	return false;
#endif
}

void Session_SuspendSave( void ) {
	sessLocal.SaveForSuspension();
}

/*
===============
idSessionLocal::SaveForRendererRestart

Another rendering API or GPU is taken up by an engine reload, and a reload ends
the running game. Single player is carried across it in the "RendererRestart"
autosave, like the "Suspended" save above: it needs no screenshot, shows no HUD
message and rolls over each time. The reload's post command loads it again.

Nothing is offered where a save would be refused or would not resume cleanly:
multiplayer, loading, demos, the editor, cinematics, death or a failed
objective. The Rendering page then asks for the main menu, as it always did.
===============
*/
static const char *const SESSION_RENDERER_RESTART_SAVE = "RendererRestart";

bool idSessionLocal::CanSaveForRendererRestart( void ) const {
#ifdef ID_DEDICATED
	return false;
#else
	if ( !mapSpawned || insideExecuteMapChange || loadingSaveGame || readDemo || IsDemoPlaybackActive()
			|| com_editorActive || game == NULL || idAsyncNetwork::IsActive() ) {
		return false;
	}
	return !game->InCinematic() && !objectiveFailed && game->GetPersistentPlayerInfo( 0 ).GetInt( "health" ) > 0;
#endif
}

bool idSessionLocal::SaveForRendererRestart( void ) {
#ifdef ID_DEDICATED
	return false;
#else
	if ( !CanSaveForRendererRestart() || IsMultiplayer()
			|| Sys_GetDriveFreeSpace( cvarSystem->GetCVarString( "fs_savepath" ) ) < 25 ) {
		common->Printf( "Not restarting the renderer: the game cannot be saved now\n" );
		return false;
	}
	common->Printf( "Saving '%s' to carry the game across the renderer restart\n", SESSION_RENDERER_RESTART_SAVE );
	return SaveGame( SESSION_RENDERER_RESTART_SAVE, ST_AUTO ) && FinishPendingSave( true );
#endif
}

void idSessionLocal::QueueRendererRestart( void ) {
	idCmdArgs resume;
	resume.AppendArg( "resumeAfterRendererRestart" );
	cmdSystem->SetupReloadEngineMenu( resume );
}

#ifndef ID_DEDICATED
// The reload's post command. A save that will not load leaves the player at the
// main menu, where the reload would have put them, rather than at a blank screen.
static void Session_ResumeAfterRendererRestart_f( const idCmdArgs &args ) {
	if ( !sessLocal.LoadGame( SESSION_RENDERER_RESTART_SAVE ) ) {
		common->Warning( "The game saved before the renderer restart could not be loaded" );
		sessLocal.StartMenu();
	}
}
#endif

/*
===============
Session_AppForeground

The SDL pump's return from the Android background. A multiplayer client
reconnects when the server has dropped it while the app was away, instead of
waiting out the time-out (ui-visual-design.md 13.6). This runs before the
frame's network processing: a disconnect the server queued meanwhile must not
reach the client first, which would end the match behind a message box.
===============
*/
void Session_AppForeground( int suspendedMs ) {
	if ( idAsyncNetwork::client.IsActive() ) {
		idAsyncNetwork::client.ApplicationResumed( suspendedMs );
	}
}

/*
===============
idSessionLocal::SaveGame
===============
*/
bool idSessionLocal::SaveGame( const char *saveName, saveType_t saveType ) {
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot save games.\n" );
	return false;
#else
	FinishPendingSave( true );
	sessionSaveProfile_t profile;
	int i;
	idStr gameFile, previewFile, descriptionFile, tempGameFile, tempPreviewFile, tempDescriptionFile, mapName, saveSlotName, saveSlotFileName;
	const std::shared_ptr<idFile *> fileState( new idFile *( NULL ) );
	idFile *&fileOut = *fileState;
	const idStr previousLastQuicksave = com_lastQuicksave.GetString();
	const int previousLastCheckPoint = lastCheckPoint;
	bool generatedSaveName = false;

	if ( !mapSpawned ) {
		common->Printf( "Not playing a game.\n" );
		return false;
	}

	if ( IsMultiplayer() ) {
		common->Printf( "Can't save during net play.\n" );
		return false;
	}

	if ( game->GetPersistentPlayerInfo( 0 ).GetInt( "health" ) <= 0 ) {
		MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_104311" ), common->GetLanguageDict()->GetString ( "#str_104312" ), true );
		common->Printf( "You must be alive to save the game\n" );
		return false;
	}

	if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "setup-health" );

	if ( Sys_GetDriveFreeSpace( cvarSystem->GetCVarString( "fs_savepath" ) ) < 25 ) {
		MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_104313" ), common->GetLanguageDict()->GetString ( "#str_104314" ), true );
		common->Printf( "Not enough drive space to save the game\n" );
		return false;
	}

	if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "setup-space" );

	if ( objectiveFailed ) {
		MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_107654" ), common->GetLanguageDict()->GetString( "#str_104312" ), true );
		common->Printf( "Can't save after failed mission.\n" );
		return false;
	}

	if ( game->InCinematic() && saveType != ST_AUTO ) {
		common->Printf( "Can't save during a cinematic.\n" );
		return false;
	}

	const bool explicitSaveName = ( saveName != NULL && saveName[0] != '\0' );
	if ( explicitSaveName ) {
		saveSlotName = saveName;
	} else {
		generatedSaveName = true;
		Session_GenerateSaveFileName( *this, saveSlotName, saveType );
	}

	// setup up filenames and paths
	gameFile = saveSlotName;
	ScrubSaveGameFileName( gameFile );
	if ( gameFile.IsEmpty() ) {
		common->Warning( "Save name '%s' does not contain a valid file name\n", saveSlotName.c_str() );
		Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
		return false;
	}
	saveSlotFileName = gameFile;

	soundSystem->SetMute( true );

	gameFile = "savegames/" + gameFile;
	gameFile.SetFileExtension( ".save" );

	previewFile = gameFile;
	previewFile.SetFileExtension( ".jpg" );
	idStr legacyPreviewFile = gameFile;
	legacyPreviewFile.SetFileExtension( ".tga" );

	descriptionFile = gameFile;
	descriptionFile.SetFileExtension( ".txt" );

	tempGameFile = gameFile;
	tempGameFile += ".tmp";
	tempPreviewFile = previewFile;
	tempPreviewFile += ".tmp";
	tempDescriptionFile = descriptionFile;
	tempDescriptionFile += ".tmp";
	const std::shared_ptr<sessionSaveOperationGuard_t> operationGuard( new sessionSaveOperationGuard_t( *this, fileState,
		tempGameFile, tempDescriptionFile, tempPreviewFile,
		generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint ) );

	if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "setup-paths" );

	if ( !Session_RecoverInterruptedSaveFiles( gameFile, descriptionFile, previewFile ) ) {
		common->Warning( "Could not recover interrupted save files for '%s'", gameFile.c_str() );
		Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
		syncNextGameFrame = true;
		soundSystem->SetMute( insideExecuteMapChange );
		return false;
	}
	if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "setup-recovery" );
	Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
	if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "setup-cleanup" );

	// Snapshot live game state on the game thread before touching the payload
	// file. Only the completed, bounded snapshot is written to staged storage.
	fileOut = new sessionSaveSnapshot_t( tempGameFile.c_str() );
	if ( fileOut == NULL ) {
		common->Warning( "Failed to open save file '%s'\n", tempGameFile.c_str() );
		Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
		syncNextGameFrame = true;
		soundSystem->SetMute( insideExecuteMapChange );
		return false;
	}

	profile.Mark( "setup" );
	// Write screenshot
	const bool deferredPreview = saveType == ST_CHECKPOINT && renderSystem->BeginSavePreview();
	// The autosave a level starts with goes the checkpoint's way: the payload is
	// written, flushed and read back on the storage worker, and the save
	// finishes on a later frame. Its flush used to hold the hand-off from the
	// loading screen to the level. Named autosaves (a renderer restart, an app
	// going to the background) stay synchronous: their callers need them done.
	const bool deferredAutosave = saveType == ST_AUTO && !explicitSaveName && com_saveGameAutosaveOnWorker.GetBool();
	const auto previewStorage = deferredPreview ? std::make_shared<sessionSavePreviewJob_t>() : nullptr;
	if ( previewStorage ) previewStorage->path = fileSystem->RelativePathToOSPath( tempPreviewFile.c_str(), "fs_savepath" );
	if ( saveType != ST_AUTO && !deferredPreview ) {
		if ( rw ) {
			rw->PushMarkedDefs();
		}
		// Declared before the crop, so the crop is popped while still guarded.
		sessionCaptureDrawGuard_t previewDraw( *this );
		// The current crop can be smaller than the drawable in legacy
		// r_screenFraction mode.  Push a physical-size crop so all screen-space
		// feedback targets see one coherent frame, then restore the prior crop.
		sessionRenderCropGuard_t previewCrop( renderSystem->GetScreenWidth(), renderSystem->GetScreenHeight() );
		common->SetRenderableGameFrame( true );
		game->Draw( 0 );
		// The renderer reduces the coherent physical frame after readback.
		renderSystem->CaptureRenderToFile( tempPreviewFile, true, 320, 240 );
	}

	profile.Mark( "preview" );
	mapName = mapSpawnData.serverInfo.GetString( "si_map" );

	// Write the retail-style description sidecar:
	// slot name, menu display label, preview material, optional no-overwrite marker.
	const auto descriptionSnapshot = std::make_shared<idFile_Memory>( tempDescriptionFile.c_str() );
	idFile *fileDesc = descriptionSnapshot.get();

	idStr escapedSlotName = saveSlotName;
	Session_EscapeSaveDescription( escapedSlotName );

	idStr mapDisplayName = mapName;
	idStr saveImage = "gfx/guis/loadscreens/generic";
	idDict mapDeclDict;
	const char *entityFilter = mapSpawnData.serverInfo.GetString( "si_entityFilter", "" );
	const idDict *mapDef = Session_GetMapDeclDict( mapName, entityFilter, mapDeclDict ) ? &mapDeclDict : NULL;
	if ( mapDef ) {
		mapDisplayName = common->GetLanguageDict()->GetString( mapDef->GetString( "name", mapName ) );
		const char *loadImage = mapDef->GetString( "loadimage", "" );
		if ( loadImage[0] != '\0' ) {
			saveImage = loadImage;
		}
	}

	idStr menuDescription = "^:";
	if ( explicitSaveName && saveType == ST_REGULAR ) {
		menuDescription += saveSlotName;
	} else if ( explicitSaveName && saveType == ST_AUTO && !saveSlotName.Icmp( SESSION_RENDERER_RESTART_SAVE ) ) {
		// It is not a map start: name it after the action that wrote it.
		menuDescription += common->GetLanguageDict()->GetString( "#str_230153" );
	} else {
		menuDescription += common->GetLanguageDict()->GetString( Session_GetGeneratedSaveLabel( saveType ) );
	}
	menuDescription += "\t^0";
	menuDescription += mapDisplayName;
	Session_EscapeSaveDescription( menuDescription );

	bool descriptionWritten = true;
	descriptionWritten = descriptionWritten && Session_WriteSaveTextLine( fileDesc, escapedSlotName.c_str(), true, "description slot name", tempDescriptionFile.c_str() );
	descriptionWritten = descriptionWritten && Session_WriteSaveTextLine( fileDesc, menuDescription.c_str(), true, "description menu label", tempDescriptionFile.c_str() );

	if ( saveType == ST_AUTO ) {
		descriptionWritten = descriptionWritten && Session_WriteSaveTextLine( fileDesc, saveImage.c_str(), true, "description preview image", tempDescriptionFile.c_str() );
	} else {
		descriptionWritten = descriptionWritten && Session_WriteSaveTextLine( fileDesc, "", true, "description preview image", tempDescriptionFile.c_str() );
	}

	if ( saveType == ST_AUTO || saveType == ST_CHECKPOINT ) {
		descriptionWritten = descriptionWritten && Session_WriteSaveTextLine( fileDesc, SESSION_SAVEGAME_NO_OVERWRITE_TOKEN, false, "description no-overwrite marker", tempDescriptionFile.c_str() );
	}

	if ( !descriptionWritten ) {
		common->Warning( "Failed to write description file '%s'\n", tempDescriptionFile.c_str() );
		fileSystem->CloseFile( fileOut );
		fileOut = NULL;
		Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
		Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
		syncNextGameFrame = true;
		soundSystem->SetMute( insideExecuteMapChange );
		return false;
	}

	profile.Mark( "description" );
	// Write SaveGame Header:
	// Game Name / Version / Map Name / Entity Filter / Persistent Player Info
	bool headerWritten = true;
	headerWritten = headerWritten && Session_WriteSaveGameString( fileOut, SAVEGAME_GAME_NAME_RETAIL, MAX_STRING_CHARS, "game name", tempGameFile.c_str() );
	headerWritten = headerWritten && Session_WriteSaveGameInt( fileOut, SAVEGAME_VERSION, "version", tempGameFile.c_str() );
	headerWritten = headerWritten && Session_WriteSaveGameString( fileOut, mapName.c_str(), MAX_STRING_CHARS, "map name", tempGameFile.c_str() );
	headerWritten = headerWritten && Session_WriteSaveGameString( fileOut, mapSpawnData.serverInfo.GetString( "si_entityFilter" ), MAX_STRING_CHARS, "entity filter", tempGameFile.c_str() );

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.persistentPlayerInfo[i] = game->GetPersistentPlayerInfo( i );
		headerWritten = headerWritten &&
			Session_WriteSaveGameDict( fileOut, mapSpawnData.persistentPlayerInfo[i], va( "persistent player info %d", i ), tempGameFile.c_str() );
	}

	if ( !headerWritten ) {
		common->Warning( "Failed to write savegame header '%s'\n", tempGameFile.c_str() );
		fileSystem->CloseFile( fileOut );
		fileOut = NULL;
		Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
		Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
		syncNextGameFrame = true;
		soundSystem->SetMute( insideExecuteMapChange );
		return false;
	}

	game->SaveGame( fileOut, saveType );
	profile.Mark( "serialize" );
	std::shared_ptr<sessionSaveStorageJob_t> storage;
	if ( ( deferredPreview || deferredAutosave ) && jobSystem.IsInitialized() && !jobSystem.IsSynchronous() &&
		fileOut->Length() > 0 && static_cast<size_t>( fileOut->Length() ) <=
		openq4::DurableFileMaxBytes - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES ) {
		storage = std::make_shared<sessionSaveStorageJob_t>();
		storage->path = fileSystem->RelativePathToOSPath( tempGameFile.c_str(), "fs_savepath" );
		// The former synchronous sidecar open created this directory. A fresh
		// profile must have its save path before the worker attempts a replace.
		fileSystem->CreateOSPath( storage->path.c_str() );
		storage->descriptionPath = fileSystem->RelativePathToOSPath( tempDescriptionFile.c_str(), "fs_savepath" );
		storage->description.assign( descriptionSnapshot->GetDataPtr(), descriptionSnapshot->Length() );
		if ( !Session_QueueCheckpointStorage( *storage, fileOut, com_saveGameCopyOnWorker.GetBool() ) ) {
			storage.reset();
		}
	}
	profile.Mark( "queue-storage" );

	// The game thread owns the immutable snapshot and transaction guard across
	// frames. A checkpoint preview comes from normal presentation; finalization
	// runs only after readback completes, or after a bounded failure fallback.
	auto finish = [=]() mutable -> bool {
		idFile *&fileOut = *fileState;
		profile.Resume();
		int stagedProtectedLength = -1;
		idFile *stagedSnapshot = storage && storage->snapshot ? storage->snapshot.get() : fileOut;
		const bool stagedSizeValid = Session_GetBoundedSaveGameLength( stagedSnapshot, tempGameFile, "staged write", stagedProtectedLength ) &&
			stagedProtectedLength <= SESSION_MAX_SAVEGAME_BYTES - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES;
		if ( !stagedSizeValid ) {
			if ( stagedProtectedLength > SESSION_MAX_SAVEGAME_BYTES - SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES &&
				 stagedProtectedLength <= SESSION_MAX_SAVEGAME_BYTES ) {
				common->Warning( "Staged savegame '%s' is %d bytes before its %d-byte integrity trailer (maximum total .save size %d bytes)",
					tempGameFile.c_str(), stagedProtectedLength, SESSION_OPENQ4_SAVEGAME_INTEGRITY_BYTES, SESSION_MAX_SAVEGAME_BYTES );
			}
			fileSystem->CloseFile( fileOut );
			fileOut = NULL;
			Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
			Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
			syncNextGameFrame = true;
			soundSystem->SetMute( insideExecuteMapChange );
			return false;
		}

		if ( storage ) {
			fileSystem->CloseFile( fileOut );
			fileOut = NULL;
			storage->snapshot.reset();
			storage->snapshotData = nullptr;
			if ( !storage->success ) {
				common->Warning( "Failed to persist checkpoint '%s': %s", gameFile.c_str(), storage->error.c_str() );
				return false;
			}
			if ( com_saveGameProfile.GetBool() ) common->Printf( "Checkpoint storage worker: %.3f ms\n", storage->msec );
		} else {
			// Persist the complete snapshot in one bulk write. The existing validation
			// and payload-last transaction below still gate publication of the slot.
			idFile *payloadFile = fileSystem->OpenFileWrite( tempGameFile );
			const bool payloadWritten = payloadFile != NULL &&
				payloadFile->Write( fileOut->GetDataPtr(), stagedProtectedLength ) == stagedProtectedLength;
			const bool payloadSynced = payloadWritten && payloadFile->Sync();
			if ( payloadFile != NULL ) {
				fileSystem->CloseFile( payloadFile );
			}
			fileSystem->CloseFile( fileOut );
			fileOut = NULL;
			if ( !payloadSynced ) {
				common->Warning( "Failed to persist staged savegame '%s'", tempGameFile.c_str() );
				Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
				Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
				syncNextGameFrame = true;
				soundSystem->SetMute( insideExecuteMapChange );
				return false;
			}

			profile.Mark( "payload-sync" );
			if ( !Session_AppendSaveGameIntegrityTrailer( tempGameFile ) ) {
				common->Warning( "Failed to protect staged savegame '%s' with an integrity trailer", tempGameFile.c_str() );
				Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
				Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
				syncNextGameFrame = true;
				soundSystem->SetMute( insideExecuteMapChange );
				return false;
			}

		}
		if ( !storage ) {
			idFile *descriptionFile = fileSystem->OpenFileWrite( tempDescriptionFile );
			const bool persisted = descriptionFile != NULL &&
				descriptionFile->Write( descriptionSnapshot->GetDataPtr(), descriptionSnapshot->Length() ) == descriptionSnapshot->Length() && descriptionFile->Sync();
			if ( descriptionFile != NULL ) fileSystem->CloseFile( descriptionFile );
			if ( !persisted ) {
				common->Warning( "Failed to persist description file '%s'", tempDescriptionFile.c_str() );
				return false;
			}
		}
		profile.Mark( "integrity" );
		if ( !Session_ValidateStagedSaveDescription( tempDescriptionFile, saveSlotFileName, saveType ) ) {
			common->Warning( "Staged save description '%s' failed validation", tempDescriptionFile.c_str() );
			return false;
		}
		bool payloadValid;
		if ( storage ) {
			// The joined worker read the persisted file back and compared every
			// byte with this immutable payload, including its integrity trailer.
			// Validate the header/footer/trailer against those same bytes and the
			// worker's calculated CRC, without hashing the full snapshot again on
			// the game thread. No load or recovery path receives this proof.
			idFile_Memory verifiedPayload( tempGameFile.c_str(),
				static_cast<const char *>( storage->payload.data() ),
				static_cast<int>( storage->payload.size() ) );
			const sessionVerifiedSaveChecksum_t verifiedChecksum = { &verifiedPayload,
				static_cast<int>( storage->protectedLength ), storage->checksum };
			payloadValid = Session_ValidateSaveGameHeader( &verifiedPayload, tempGameFile, &verifiedChecksum );
		} else {
			payloadValid = Session_ValidateStagedSaveGameHeader( tempGameFile );
		}
		if ( !payloadValid ) {
			common->Warning( "Staged savegame '%s' failed validation", tempGameFile.c_str() );
			Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
			Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
			syncNextGameFrame = true;
			soundSystem->SetMute( insideExecuteMapChange );
			return false;
		}

		profile.Mark( "validation" );
		// A joined preview worker has already synchronized and read back these
		// exact staged bytes. Keep the normal header check, without a second
		// disk barrier on the game thread. Failed/unsubmitted jobs use the old path.
		const bool previewPersisted = previewStorage && previewStorage->jobs && previewStorage->success;
		if ( previewStorage && previewStorage->jobs && com_saveGameProfile.GetBool() ) {
			common->Printf( "Checkpoint preview worker: %.3f ms verified=%d\n", previewStorage->msec, previewPersisted ? 1 : 0 );
		}
		const bool previewReady = ( saveType != ST_AUTO && Session_ValidateStagedSavePreview( tempPreviewFile ) &&
			( previewPersisted || Session_SyncRelativeSaveFile( tempPreviewFile ) ) );
		if ( !previewReady ) {
			Session_RemoveRelativeSaveFile( tempPreviewFile );
			if ( !Session_CreateSavePreviewDeletionMarker( tempPreviewFile ) ) {
				common->Warning( "Failed to stage preview deletion marker '%s'", tempPreviewFile.c_str() );
				Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
				Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
				syncNextGameFrame = true;
				soundSystem->SetMute( insideExecuteMapChange );
				return false;
			}
		}
		sessionStagedSaveFile_t stagedFiles[3];
		int numStagedFiles = 0;
		Session_InitStagedSaveFile( stagedFiles[numStagedFiles++], tempDescriptionFile, descriptionFile, true );
		Session_InitStagedSaveFile( stagedFiles[numStagedFiles++], tempPreviewFile, previewFile, true );
		// The payload is the commit point. Sidecars must be in place before its
		// final rename so interrupted saves can be recovered deterministically.
		Session_InitStagedSaveFile( stagedFiles[numStagedFiles++], tempGameFile, gameFile, true );

		profile.Mark( "preview-sync" );
		std::shared_ptr<sessionSaveCommitJob_t> commit;
		if ( deferredPreview && com_saveGameCommitOnWorker.GetBool() && jobSystem.IsInitialized() && !jobSystem.IsSynchronous() ) {
			commit = std::make_shared<sessionSaveCommitJob_t>();
			commit->removePreview = !previewReady;
			for ( int n = 0; n < 3; ++n ) {
				commit->files[n].temporary = fileSystem->RelativePathToOSPath( stagedFiles[n].tempName.c_str(), "fs_savepath" );
				commit->files[n].final = fileSystem->RelativePathToOSPath( stagedFiles[n].finalName.c_str(), "fs_savepath" );
				commit->files[n].backup = fileSystem->RelativePathToOSPath( stagedFiles[n].backupName.c_str(), "fs_savepath" );
			}
			if ( !Session_QueueCheckpointCommit( *commit ) ) commit.reset();
		}
		if ( commit ) {
			profile.Mark( "queue-commit" );
		} else if ( !Session_CommitStagedSaveFiles( stagedFiles, numStagedFiles ) ) {
			Session_RemoveStagedSaveFiles( tempGameFile, tempDescriptionFile, tempPreviewFile );
			Session_RestoreGeneratedSaveState( *this, generatedSaveName, saveType, previousLastQuicksave, previousLastCheckPoint );
			syncNextGameFrame = true;
			soundSystem->SetMute( insideExecuteMapChange );
			return false;
		} else if ( com_saveGameProfile.GetInteger() >= 3 ) {
			profile.Mark( "commit-files" );
		}

		auto complete = [=]() mutable -> bool {
			if ( commit ) {
				profile.Resume();
				if ( com_saveGameProfile.GetBool() ) common->Printf( "Checkpoint commit worker: %.3f ms committed=%d cleanup=%d recovery=%d\n",
					commit->msec, commit->result.committed, commit->result.cleanupComplete, commit->result.recoveryNeeded );
				if ( !commit->result.committed ) {
					if ( commit->result.recoveryNeeded ) operationGuard->PreserveRecovery();
					common->Warning( "Failed to commit checkpoint '%s': %s", gameFile.c_str(), commit->result.error.c_str() );
					return false;
				}
				if ( !commit->result.cleanupComplete ) common->Warning( "Checkpoint cleanup deferred: %s", commit->result.error.c_str() );
				if ( !commit->durabilityUnconfirmed.empty() ) Session_WarnSaveDurabilityUnconfirmed( commit->durabilityUnconfirmed );
			}
			if ( !previewReady && !commit ) Session_RemoveRelativeSaveFile( previewFile );
			// Remove any legacy TGA thumbnail left by an earlier build for this slot.
			Session_RemoveRelativeSaveFile( legacyPreviewFile );
			Session_RemoveRelativeSaveFile( legacyPreviewFile + ".tmp" );
			Session_RemoveRelativeSaveFile( legacyPreviewFile + ".prev" );
			if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "commit-preview" );

			// A deferred save never held a frame, so there is no gap to resync.
			if ( !deferredPreview && !( deferredAutosave && storage ) ) syncNextGameFrame = true;
			soundSystem->SetMute( insideExecuteMapChange );
			if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "commit-sound" );

			if ( saveType != ST_AUTO ) game->NotifySaveGameComplete();
			if ( com_saveGameProfile.GetInteger() >= 3 ) profile.Mark( "commit-ui" );
			common->Printf( "Saved '%s'\n", saveSlotName.c_str() );
			operationGuard->Complete();
			retainedNewestSave = time( NULL );
			profile.Mark( "commit" );
			profile.Report( saveSlotName.c_str() );
			return true;
		};
		if ( commit ) {
			// Build the continuation before publishing its job owner. Allocation
			// failure then joins the local job before the guard cleans staged paths.
			sessionPendingCheckpoint = std::move( complete );
			sessionPendingCheckpointCommit = commit;
			return true;
		}
		return complete();
	};
	if ( deferredAutosave && storage ) {
		// Nothing to capture: the save finishes once its storage job has.
		sessionPendingCheckpointPreview.Clear();
		sessionPendingCheckpointSince = Sys_Milliseconds();
		sessionPendingCheckpointPreviewReady = true;
		sessionPendingCheckpointStorage = storage;
		sessionPendingCheckpointPreviewStorage = nullptr;
		sessionPendingCheckpoint = finish;
		soundSystem->SetMute( insideExecuteMapChange );
		return true;
	}
	if ( deferredPreview ) {
		sessionPendingCheckpointPreview = tempPreviewFile;
		sessionPendingCheckpointSince = Sys_Milliseconds();
		sessionPendingCheckpointPreviewReady = false;
		sessionPendingCheckpointStorage = storage;
		sessionPendingCheckpointPreviewStorage = previewStorage;
		sessionPendingCheckpoint = finish;
		soundSystem->SetMute( insideExecuteMapChange );
		return true;
	}
	return finish();
#endif
}

bool idSessionLocal::FinishPendingSave( bool wait ) {
	// UpdateScreen while waiting can refresh a save menu. Defer those reads
	// instead of recursively entering the same transaction or exposing it.
	if ( sessionFinishingPendingSave ) return false;
	struct finishingGuard_t {
		finishingGuard_t() { sessionFinishingPendingSave = true; }
		~finishingGuard_t() { sessionFinishingPendingSave = false; }
	} finishingGuard;
	while ( sessionPendingCheckpoint ) {
		if ( !sessionPendingCheckpointPreviewReady ) {
			const int result = renderSystem->PollSavePreview( sessionPendingCheckpointPreview.c_str() );
			if ( result != 0 || Sys_Milliseconds() - sessionPendingCheckpointSince >= 2000 ) {
				sessionPendingCheckpointPreviewReady = true;
				if ( result == 1 && sessionPendingCheckpointPreviewStorage ) {
					Session_QueueCheckpointPreview( *sessionPendingCheckpointPreviewStorage );
				} else if ( result != 1 ) {
					renderSystem->CancelSavePreview();
					common->Warning( "Checkpoint preview unavailable; preserving the game snapshot" );
				}
			}
		}
		const bool storageReady = !sessionPendingCheckpointStorage || sessionPendingCheckpointStorage->jobs->TryWait();
		const bool previewStorageReady = !sessionPendingCheckpointPreviewStorage || !sessionPendingCheckpointPreviewStorage->jobs ||
			sessionPendingCheckpointPreviewStorage->jobs->TryWait();
		const bool commitReady = !sessionPendingCheckpointCommit || sessionPendingCheckpointCommit->jobs->TryWait();
		if ( !sessionPendingCheckpointPreviewReady || !storageReady || !previewStorageReady || !commitReady ) {
			if ( !wait ) return false;
			UpdateScreen( false );
			Sys_Sleep( 1 );
			continue;
		}
		std::function<bool()> finish = std::move( sessionPendingCheckpoint );
		sessionPendingCheckpoint = nullptr;
		sessionPendingCheckpointStorage.reset();
		sessionPendingCheckpointPreviewStorage.reset();
		sessionPendingCheckpointCommit.reset();
		if ( !finish() ) return false;
		// Validation can enqueue a file transaction. Loading/quitting must wait
		// through that second stage too; gameplay polling yields until next frame.
		if ( sessionPendingCheckpoint && !wait ) return false;
	}
	return true;
}

void Session_FinishPendingSave() {
	sessLocal.FinishPendingSave( true );
}

/*
===============
idSessionLocal::ExecuteSaveGameMapChange
===============
*/
bool idSessionLocal::ExecuteSaveGameMapChange( const char *saveName ) {
	try {
		ExecuteMapChange();
	} catch ( const idException &error ) {
		// GameLib has unwound its owned restore objects. Stop the session with
		// normal error policy again, close its file and present a fresh menu.
		openQ4_saveGameRestore.file = NULL;
		openQ4_saveGameRestore.layoutBuild = 0;
		openQ4_saveGameRestore.version = 0;
		common->Warning( "LoadGame '%s': could not restore saved state: %s", saveName, error.error );
		Stop();
		loadGameFailure = LOADGAME_FAILURE_RESTORE;
		ShowSaveRestoreFailure( saveName );
		return false;
	}
	return true;
}

/*
===============
idSessionLocal::LoadGame
===============
*/
bool idSessionLocal::LoadGame( const char *saveName ) {
	FinishPendingSave( true );
#ifdef	ID_DEDICATED
	common->Printf( "Dedicated servers cannot load games.\n" );
	return false;
#else
	if ( IsDedicatedServer() ) {
		common->Printf( "Dedicated servers cannot load games.\n" );
		return false;
	}
	int i;
	int loadedSavegameVersion = 0;
	idStr in, loadFile, saveMap, gamename, entityFilter, requestedSaveName, normalizedSaveMap, normalizedEntityFilter;
	idDict loadedPersistentPlayerInfo[MAX_ASYNC_CLIENTS];

	// Each refusal below records why, for the Load Game page to say.
	loadGameFailure = LOADGAME_FAILURE_UNREADABLE;
	if ( IsMultiplayer() ) {
		common->Printf( "Can't load during net play.\n" );
		return false;
	}

	requestedSaveName = ( saveName != NULL && saveName[0] != '\0' ) ? saveName : com_lastQuicksave.GetString();
	if ( requestedSaveName.IsEmpty() ) {
		requestedSaveName = "Quicksave0";
	}

	loadFile = requestedSaveName;
	ScrubSaveGameFileName( loadFile );
	if ( loadFile.IsEmpty() ) {
		common->Warning( "Save name '%s' does not contain a valid file name\n", requestedSaveName.c_str() );
		return false;
	}

	const char *activeModule = cvarSystem->GetCVarString( "com_activeGameModule" );
	if ( idStr::Icmp( activeModule, "game_sp" ) != 0 ) {
		cvarSystem->SetCVarString( "si_gameType", "singleplayer" );
		cvarSystem->SetCVarString( "com_nextGameModule", "game_sp" );
		idCmdArgs reloadArgs;
		reloadArgs.AppendArg( "loadGame" );
		reloadArgs.AppendArg( requestedSaveName.c_str() );
		cmdSystem->SetupReloadGameModule( reloadArgs );
		return true;
	}

	//Hide the dialog box if it is up.
	StopBox();

	loadFile.SetFileExtension( ".save" );

	in = "savegames/";
	in += loadFile;
	idStr descriptionPath = in;
	descriptionPath.SetFileExtension( ".txt" );
	idStr previewPath = in;
	previewPath.SetFileExtension( ".jpg" );
	if ( !Session_RecoverInterruptedSaveFiles( in, descriptionPath, previewPath ) ) {
		common->Warning( "Could not recover interrupted save files for '%s'", in.c_str() );
		return false;
	}
	idStr legacyPreviewPath = in;
	legacyPreviewPath.SetFileExtension( ".tga" );
	if ( Session_RelativeSaveFileExists( legacyPreviewPath + ".tmp" ) || Session_RelativeSaveFileExists( legacyPreviewPath + ".prev" ) ) {
		if ( !Session_RecoverInterruptedSaveFiles( in, descriptionPath, legacyPreviewPath ) ) {
			common->Warning( "Could not recover interrupted legacy preview files for '%s'", in.c_str() );
			return false;
		}
	}

	// Open savegame file
	// only allow loads from the game directory because we don't want a base game to load
	idStr game = cvarSystem->GetCVarString( "fs_game" );
	idFile *loadGameFile = fileSystem->OpenFileRead( in, true, game.Length() ? game : NULL );

	if ( loadGameFile == NULL ) {
		common->Warning( "Couldn't open savegame file %s", in.c_str() );
		return false;
	}
	int loadGameFileLength = -1;
	loadGameFailure = LOADGAME_FAILURE_DAMAGED;
	if ( !Session_GetBoundedSaveGameLength( loadGameFile, in, "load preflight", loadGameFileLength ) ) {
		fileSystem->CloseFile( loadGameFile );
		return false;
	}

	openq4::NativeInputBeforeSessionChange();
	loadingSaveGame = false;
	savegameFile = NULL;

	// Read in save game header
	// Game Name / Version / Map Name / [Entity Filter] / Persistent Player Info

	// game
	bool headerValid = true;
	headerValid = headerValid && Session_ReadSaveGameString( loadGameFile, gamename, MAX_STRING_CHARS, "game name", in.c_str() );
	if ( headerValid && !Session_IsSupportedSaveGameName( gamename ) ) {
		common->Warning( "Attempted to load an invalid savegame header '%s' from %s", gamename.c_str(), in.c_str() );
		headerValid = false;
	}

	// version
	headerValid = headerValid && Session_ReadSaveGameInt( loadGameFile, loadedSavegameVersion, "version", in.c_str() );
	if ( headerValid && !Session_IsCompatibleSaveGameVersion( loadedSavegameVersion ) ) {
		common->Warning( "Savegame '%s' has unsupported outer version %d", in.c_str(), loadedSavegameVersion );
		headerValid = false;
	}

	// map
	headerValid = headerValid && Session_ReadSaveGameString( loadGameFile, saveMap, MAX_STRING_CHARS, "map name", in.c_str() );

	// retail Quake 4 stores an entity filter after the map name.
	// Older openQ4 saves omitted it, so only consume it from retail-style headers.
	if ( headerValid && Session_SaveGameHeaderUsesEntityFilter( gamename ) ) {
		headerValid = Session_ReadSaveGameString( loadGameFile, entityFilter, MAX_STRING_CHARS, "entity filter", in.c_str() );
	} else {
		entityFilter.Clear();
	}

	// persistent player info
	for ( i = 0; headerValid && i < MAX_ASYNC_CLIENTS; i++ ) {
		headerValid = Session_ReadSaveGameDict( loadGameFile, loadedPersistentPlayerInfo[i], va( "persistent player info %d", i ), in.c_str() );
	}
	sessionSaveGamePayload_t payload = { 0, BUILD_NUMBER, false };
	if ( headerValid ) {
		// Reject truncated, stale, or source-incompatible payloads before
		// ExecuteMapChange tears down the currently running map.
		headerValid = Session_ValidateSaveGamePayload( loadGameFile, in, true, &payload );
		if ( payload.otherPlatform ) {
			loadGameFailure = LOADGAME_FAILURE_PLATFORM;
		}
	}
	if ( headerValid && saveMap.IsEmpty() ) {
		common->Warning( "Savegame '%s' has an empty map name", in.c_str() );
		headerValid = false;
	}
	if ( headerValid ) {
		Session_NormalizeMapPathAndEntityFilter( saveMap.c_str(), entityFilter.c_str(), normalizedSaveMap, normalizedEntityFilter );
		if ( !Session_IsSafeNormalizedMapPath( normalizedSaveMap ) ) {
			common->Warning( "Savegame '%s' has unsafe map path '%s'", in.c_str(), saveMap.c_str() );
			headerValid = false;
		} else if ( !Session_SaveGameMapExists( normalizedSaveMap, normalizedEntityFilter ) ) {
			common->Warning( "Savegame '%s' references unavailable map '%s'", in.c_str(), normalizedSaveMap.c_str() );
			headerValid = false;
			loadGameFailure = LOADGAME_FAILURE_MAP;
		}
	}
	if ( !headerValid ) {
		fileSystem->CloseFile( loadGameFile );
		return false;
	}
	loadGameFailure = LOADGAME_FAILURE_NONE;

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		mapSpawnData.persistentPlayerInfo[i] = loadedPersistentPlayerInfo[i];
	}
	savegameVersion = loadedSavegameVersion;

	openq4::NativeInputBeforeSessionChange();
	loadingSaveGame = true;
	savegameFile = loadGameFile;
	loadGameFile = NULL;

	common->DPrintf( "loading a v%d savegame\n", savegameVersion );

	// The game reads the payload's GUI records through the engine, which reads
	// them in the format and layout of the build that wrote it until the
	// restore ends.
	struct sessionSaveGameRestoreScope_t {
		sessionSaveGameRestoreScope_t( const idFile *file, const sessionSaveGamePayload_t &payload ) {
			openQ4_saveGameRestore.file = file;
			openQ4_saveGameRestore.layoutBuild = payload.layoutBuild;
			openQ4_saveGameRestore.version = payload.version;
		}
		~sessionSaveGameRestoreScope_t() {
			openQ4_saveGameRestore.file = NULL;
			openQ4_saveGameRestore.layoutBuild = 0;
			openQ4_saveGameRestore.version = 0;
		}
	} saveGameRestoreScope( savegameFile, payload );

	if ( saveMap.Length() > 0 ) {
		// Start loading map
		mapSpawnData.serverInfo.Clear();

		mapSpawnData.serverInfo = *cvarSystem->MoveCVarsToDict( CVAR_SERVERINFO );
		mapSpawnData.serverInfo.Set( "si_gameType", "singleplayer" );

		mapSpawnData.serverInfo.Set( "si_map", normalizedSaveMap );
		Session_ApplyEntityFilterToServerInfo( mapSpawnData.serverInfo, normalizedEntityFilter.c_str() );

		mapSpawnData.syncedCVars.Clear();
		mapSpawnData.syncedCVars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );

		mapSpawnData.mapSpawnUsercmd[0] = usercmdGen->TicCmd( latchedTicNumber );
		// make sure no buttons are pressed
		mapSpawnData.mapSpawnUsercmd[0].buttons = 0;

		if ( !ExecuteSaveGameMapChange( requestedSaveName.c_str() ) ) {
			return false;
		}

		SetGUI( NULL, NULL );
	}

	if ( loadingSaveGame ) {
		fileSystem->CloseFile( savegameFile );
		openq4::NativeInputBeforeSessionChange();
		loadingSaveGame = false;
		savegameFile = NULL;
	}

	return true;
#endif
}

/*
===============
idSessionLocal::DeleteGame
===============
*/
bool idSessionLocal::DeleteGame( const char *saveName ) {
	FinishPendingSave( true );
	if ( saveName == NULL || saveName[0] == '\0' ) {
		return false;
	}

	idStr deleteFile = saveName;
	ScrubSaveGameFileName( deleteFile );
	if ( deleteFile.IsEmpty() ) {
		common->Warning( "Save name '%s' does not contain a valid file name\n", saveName );
		return false;
	}

	idStr quicksaveName = com_lastQuicksave.GetString();
	idStr quicksaveFile = quicksaveName;
	ScrubSaveGameFileName( quicksaveFile );
	if ( !idStr::Icmp( deleteFile, quicksaveFile ) ) {
		int currentSlot = 0;
		const bool hasSlotSuffix = Session_GetTrailingDigit( quicksaveName, currentSlot );
		const int previousSlot = ( currentSlot - 1 ) & 3;
		if ( hasSlotSuffix ) {
			quicksaveName = quicksaveName.Left( quicksaveName.Length() - 1 );
		}
		if ( quicksaveName.IsEmpty() ) {
			quicksaveName = "Quicksave";
		}
		quicksaveName += va( "%d", previousSlot );
		com_lastQuicksave.SetString( quicksaveName );
	}

	static const char *SAVE_EXTENSIONS[] = { ".save", ".jpg", ".tga", ".txt" };
	for ( int i = 0; i < static_cast<int>( sizeof( SAVE_EXTENSIONS ) / sizeof( SAVE_EXTENSIONS[0] ) ); i++ ) {
		idStr path = va( "savegames/%s%s", deleteFile.c_str(), SAVE_EXTENSIONS[i] );
		fileSystem->RemoveFile( path.c_str() );
		path += ".tmp";
		fileSystem->RemoveFile( path.c_str() );
		path = va( "savegames/%s%s.prev", deleteFile.c_str(), SAVE_EXTENSIONS[i] );
		fileSystem->RemoveFile( path.c_str() );
	}
	return true;
}

/*
===============
idSessionLocal::ProcessEvent
===============
*/
bool idSessionLocal::QueryNativeInputPublication(openq4::NativeSessionPublication& out) const noexcept {
    if (!Sys_EventDispositionBoundThread()) return false;
    const auto transition = openq4::NativeInputSessionTransition();
    openq4::NativeSessionPublication value;
    value.current = reinterpret_cast<std::uintptr_t>(guiTest ? guiTest : guiActive);
    value.transition = transition;
    value.inputAllowed = transition && value.current && !insideExecuteMapChange && !loadingSaveGame &&
        !com_asyncInput.GetBool() && !openq4::Console_BlocksNativeInput() && !RetainedUI_IsOpen();
    out = value; return true;
}
bool openq4::Session_QueryNativeInputPublication(NativeSessionPublication& out) noexcept {
    return sessLocal.QueryNativeInputPublication(out);
}
bool idSessionLocal::IsGUIActive() const {
	return guiActive != NULL || guiTest != NULL || RetainedUI_IsOpen();
}

bool idSessionLocal::IsLoadingOrInitScreen() const {
	if ( openQ4_IsAnyToolActive() || RetainedUI_IsOpen() || ( console != NULL && console->Active() ) ) {
		return false;
	}
	if ( guiActive != NULL && guiActive == guiMsg ) {
		return false;
	}
	if ( insideExecuteMapChange || startupLoadingHandoff || loadingSaveGame || StartViewActive() ) {
		return true;
	}
	if ( guiLoadingHold != NULL && !retainedLoadingHoldFading ) {
		return true;
	}
	if ( ( common == NULL || !common->IsInitialized() || openQ4_IsInitializationActive() ) && !IsGUIActive() ) {
		return true;
	}
	if ( !mapSpawned && !IsDemoPlaybackActive() && !IsGUIActive() ) {
		return true;
	}
	return false;
}

bool Session_IsLoadingOrInitScreen( void ) {
	return sessLocal.IsLoadingOrInitScreen();
}

bool idSessionLocal::ProcessEvent( const sysEvent_t *event ) {
    if (!NativeInput_SessionCurrent()) return false;
	if ( event->evType == SE_RETAINED_UI ) return RetainedUI_ProcessEvent( event );
	// openQ4 (PAD-05): the on-screen keyboard over the console takes the
	// controller, Menu included, and the pointer over its panel first
	if ( oskConsole && console->Active() && OnScreenKeyboardEvent( event ) ) {
		return true;
	}
	// hitting escape anywhere brings up the menu
	// openQ4: except with the console down, where Escape first puts away the
	// console (idConsoleLocal::KeyDownEvent); a second press brings up the menu
	// The controller's Menu button does the same whatever it is bound to, so a
	// pad can always reach the menu. The View button does not (PAD-06): in play
	// it follows its binding, the scoreboard or the objectives while held, as
	// the shipped layout and section 13.5 have it; inside a menu it goes back.
	if ( !( event->evValue == K_ESCAPE && idKeyInput::IsDown( K_SHIFT ) ) &&
		!guiActive && !guiTest && !RetainedUI_IsOpen() && event->evType == SE_KEY && event->evValue2 == 1 &&
		( ( event->evValue == K_ESCAPE && !console->Active() ) || event->evValue == K_JOY7 ) ) {
		console->Close();
		if (!NativeInput_SessionCurrent()) return true;
		if ( IsDemoPlaybackActive() ) {
			OpenDemoMenu( false );
			return true;
		}
		if ( game ) {
			idUserInterface	*gui = NULL;
			escReply_t		op;
			op = game->HandleESC( &gui );
			if (!NativeInput_SessionCurrent()) return true;
			if ( op == ESC_IGNORE ) {
				return true;
			} else if ( op == ESC_GUI ) {
				SetGUI( gui, NULL );
				return true;
			}
		}
		StartMenu();
		return true;
	}

	// let the pull-down console take it if desired
	if ( console->ProcessEvent( event, false ) ) {
        if (!NativeInput_SessionCurrent()) return true;
		RetainedUI_FrameInput();
		return true;
	}
    if (!NativeInput_SessionCurrent()) return false;
	if ( RetainedUI_IsOpen() ) return RetainedUI_ProcessEvent( event );

	// if we are testing a GUI, send all events to it
	if ( guiTest ) {
		// hitting escape exits the testgui
		if ( event->evType == SE_KEY && event->evValue2 == 1 && event->evValue == K_ESCAPE ) {
			TestGUI( NULL );
			return true;
		}
		
		static const char *cmd;
		cmd = guiTest->HandleEvent( event, common->GetPresentationTime() );
        if (!NativeInput_SessionCurrent()) return true;
		if ( cmd && cmd[0] ) {
			bool closeRequested = false;
			if ( UI_DispatchApplicationActions( guiTest, cmd, closeRequested ) ) {
                if (!NativeInput_SessionCurrent()) return true;
				if ( closeRequested ) TestGUI( NULL );
			} else common->Printf( "testGui event returned: '%s'\n", cmd );
		}
		return true;
	}

	// menus / etc
	if ( guiActive ) {
		MenuEvent( event );
		return true;
	}

	// if we aren't in a game, force the console to take it
	if ( !mapSpawned ) {
		console->ProcessEvent( event, true );
		return true;
	}

	// in game, exec bindings for all key downs
	if ( event->evType == SE_KEY && event->evValue2 == 1 ) {
		idKeyInput::ExecKeyBinding( event->evValue );
		return true;
	}

	return false;
}

/*
===============
idSessionLocal::DrawWipeModel

Draw the fade material over everything that has been drawn
===============
*/
void	idSessionLocal::DrawWipeModel() {
	if ( wipeToBlack ) {
		const float t = idMath::ClampFloat( 0, 1, ( Sys_Milliseconds() - wipeFadeStarted ) / float( Max( 1, wipeFadeDuration ) ) );
		if ( !wipeHold && t >= 1 ) return;
		const bool viewport = renderSystem->GetUseUIViewportFor2D();
		renderSystem->SetUseUIViewportFor2D( false );
		renderSystem->SetColor4( 0, 0, 0, t * t * ( 3 - 2 * t ) );
		renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		renderSystem->SetUseUIViewportFor2D( viewport );
		return;
	}
	int		latchedTic = com_ticNumber;

	if (  wipeStartTic >= wipeStopTic ) {
		return;
	}

	if ( !wipeHold && latchedTic >= wipeStopTic ) {
		return;
	}

	float fade = ( float )( latchedTic - wipeStartTic ) / ( wipeStopTic - wipeStartTic );
	renderSystem->SetColor4( 1, 1, 1, fade );
	renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, wipeMaterial );
}

/*
===============
idSessionLocal::AdvanceRenderDemo
===============
*/
void idSessionLocal::AdvanceRenderDemo( bool singleFrameOnly ) {
	if ( readDemo == NULL ) {
		return;
	}
	if ( renderDemoSeeking && !singleFrameOnly ) {
		ProcessRenderDemoSeekBudget();
		return;
	}
	// One frame for a step, a seek or a timedemo. Otherwise every frame whose
	// time the playback clock has passed: the clock runs at the playback rate
	// in real time (fixed steps while capturing), and the frame on screen is
	// the first one whose time is still ahead of it. A recording keeps its own
	// frame rate this way, whatever the rate of the display playing it.
	static const int RENDER_DEMO_MAX_FRAMES_PER_UPDATE = 64;
	int framesLeft = 1;
	bool paced = false;
	bool stepped = false;
	if ( !timeDemo && !singleFrameOnly ) {
		if ( renderDemoStepPending ) {
			renderDemoStepPending = false;
			stepped = true;
		} else {
			const double elapsedUS = RenderDemoPlaybackElapsedUS();
			if ( renderDemoPaused ) {
				return;
			}
			renderDemoPlayClockUS += aviCaptureMode
				? elapsedUS
				: elapsedUS * idMath::ClampFloat( 0.05f, 16.0f, renderDemoPlaybackRate );
			if ( static_cast<double>( renderDemoFrameTimeUS ) > renderDemoPlayClockUS ) {
				// the frame on screen is not over yet
				return;
			}
			framesLeft = RENDER_DEMO_MAX_FRAMES_PER_UPDATE;
			paced = true;
		}
	}

	while( framesLeft > 0 ) {
		if ( renderDemoSeeking && singleFrameOnly &&
			 renderDemoSeekDeadlineMS > 0 &&
			 Sys_Milliseconds() > renderDemoSeekDeadlineMS ) {
			renderDemoSeekWorkDeferred = true;
			break;
		}
		int		ds = DS_FINISHED;
		if ( readDemo->IsRetailRenderStream() ) {
			// A retail Quake 4 render demo: byte tokens, retail records. Its end
			// is the end of the stream, which reads as DS_FINISHED below.
			unsigned char retailToken = DS_FINISHED;
			if ( readDemo->Read( &retailToken, 1 ) == 1 && retailToken != DS_FINISHED ) {
				if ( retailToken == DS_RENDER ) {
					renderDemoFramePayloadPending = true;
					if ( rw->ProcessRetailDemoCommand( readDemo, &currentDemoRenderView, &retailPortalSkyPending, &demoTimeOffset ) ) {
						renderDemoFramePayloadPending = false;
						// the recording's own clock: the view times of its frames
						const int viewTime = currentDemoRenderView.time;
						const int deltaMS = retailLastFrameViewTime < 0 ? 0 : idMath::ClampInt( 0, 1000, viewTime - retailLastFrameViewTime );
						retailLastFrameViewTime = viewTime;
						renderDemoPendingFrameDeltaUS = deltaMS * 1000;
						retailPortalSkyView = retailPortalSkyPending;
						retailPortalSkyPending.time = 0;
						CompleteRenderDemoFrame();
						framesLeft--;
						if ( paced && static_cast<double>( renderDemoFrameTimeUS ) > renderDemoPlayClockUS ) {
							framesLeft = 0;
						}
					}
					continue;
				}
				if ( retailToken == DS_SOUND ) {
					renderDemoFramePayloadPending = true;
					if ( !sw->ProcessRetailDemoCommand( readDemo ) ) {
						common->Warning( "Render demo '%s' contains a malformed sound command; playback stopped safely",
							activeRenderDemoName.c_str() );
						Stop();
						StartMenu( false );
						break;
					}
					continue;
				}
				if ( retailToken == DS_VERSION ) {
					// retail's savegame version, which nothing here depends on
					int retailVersion = 0;
					if ( readDemo->ReadInt( retailVersion ) != sizeof( retailVersion ) ) {
						common->Warning( "Render demo '%s' has a truncated version token; playback stopped safely",
							activeRenderDemoName.c_str() );
						Stop();
						StartMenu( false );
						break;
					}
					common->Printf( "reading a retail Quake 4 render demo\n" );
					continue;
				}
				// A retail stream has no end record, and the LZSS and Huffman
				// coders decode padding past their last real byte: undecodable
				// bytes after a complete frame, once the file is read to its end
				// or a few bytes before it, are its end.
				if ( !renderDemoFramePayloadPending && numDemoFrames > 0 ) {
					byte rest[64];
					if ( readDemo->StreamInputExhausted() ||
						 readDemo->Read( rest, sizeof( rest ) ) < static_cast<int>( sizeof( rest ) ) ) {
						common->DPrintf( "Render demo '%s' ends with coder padding after frame %d\n",
							activeRenderDemoName.c_str(), numDemoFrames );
						readDemo->Close();
						continue;
					}
				}
				common->Warning( "Render demo '%s' contains invalid retail token %d; playback stopped safely",
					activeRenderDemoName.c_str(), static_cast<int>( retailToken ) );
				Stop();
				StartMenu( false );
				break;
			}
		}
		const int tokenBytes = readDemo->IsRetailRenderStream() ? 0 : readDemo->ReadInt( ds );
		if ( tokenBytes != 0 && tokenBytes != sizeof( ds ) ) {
			common->Warning( "Render demo '%s' has a truncated top-level token; playback stopped safely",
				activeRenderDemoName.c_str() );
			Stop();
			StartMenu( false );
			break;
		}
		if ( ds == DS_FINISHED ) {
			if ( ResumeRenderDemoAfterDamage() ) {
				// a damaged block: playback goes on from the next level or keyframe
				continue;
			}
			if ( renderDemoFramePayloadPending ) {
				// Early demoShot writers could end directly after a complete
				// first render view without emitting DC_END_FRAME. Accept only
				// that exact EOF case. Any later unterminated frame is a
				// malformed multi-frame stream, not a one-frame demo.
				if ( tokenBytes == 0 && readDemo->IsOpen() &&
					 singleFrameOnly &&
					 numDemoFrames == 0 &&
					 demoTimeOffset != idMath::INT_MIN ) {
					renderDemoFramePayloadPending = false;
					numDemoFrames = 1;
					renderDemoKnownDurationMS = 0;
					renderDemoDurationName = activeRenderDemoName;
					common->DPrintf( "Accepted legacy render demoShot without DC_END_FRAME: %s\n",
						activeRenderDemoName.c_str() );
					break;
				}
				if ( !readDemo->IsBlockStream() || numDemoFrames <= 0 ) {
					common->Warning( "Render demo '%s' ended before DC_END_FRAME; playback stopped safely",
						activeRenderDemoName.c_str() );
					Stop();
					StartMenu( false );
					break;
				}
				// A block recording cut short between two blocks of one frame, or
				// damaged from there on: that frame is lost with them, and what
				// played before it is the demo. It ends as any interrupted
				// recording does.
				renderDemoFramePayloadPending = false;
			}
			if ( numDemoFrames <= 0 ) {
				common->Warning( "Render demo '%s' contains no complete frames",
					activeRenderDemoName.c_str() );
				Stop();
				StartMenu( false );
				break;
			}
			renderDemoKnownDurationMS = RenderDemoCurrentTimeMS();
			renderDemoDurationName = activeRenderDemoName;
			if ( readDemo->IsBlockStream() && !readDemo->ReachedCleanEnd() ) {
				// a recording that was cut short, or damaged from here on
				common->Printf( "Render demo '%s' ends at frame %d without its closing record: the recording was interrupted.\n",
					activeRenderDemoName.c_str(), numDemoFrames );
			}
			if ( numDemoFrames != 1 ) {
				// if the demo has a single frame (a demoShot), continuously replay
				// the renderView that has already been read
				Stop();
				StartMenu();
			}
			break;
		}
		if ( ds == DS_RENDER ) {
			renderDemoFramePayloadPending = true;
			if ( rw->ProcessDemoCommand( readDemo, &currentDemoRenderView, &demoTimeOffset ) ) {
				// The render world returns true once the full frame payload has been consumed.
				renderDemoFramePayloadPending = false;
				if ( !CompleteRenderDemoFrame() ) {
					common->Warning( "Render demo '%s' has a frame without its time; playback stopped safely",
						activeRenderDemoName.c_str() );
					Stop();
					StartMenu( false );
					break;
				}
				framesLeft--;
				if ( paced && static_cast<double>( renderDemoFrameTimeUS ) > renderDemoPlayClockUS ) {
					// this frame is still ahead of the clock: it is the one to show
					framesLeft = 0;
				}
			}
			continue;
		}
		if ( ds == DS_SOUND ) {
			renderDemoFramePayloadPending = true;
			if ( !sw->ProcessDemoCommand( readDemo ) ) {
				common->Warning( "Render demo '%s' contains a malformed sound command; playback stopped safely",
					activeRenderDemoName.c_str() );
				Stop();
				StartMenu( false );
				break;
			}
			continue;
		}
		if ( ds == DS_SESSION && renderdemoVersion >= OPENQ4_RENDERDEMO_SESSION_VERSION ) {
			// A campaign recording's header, a level's segment or its clean end.
			bool finished = false;
			if ( !ProcessRenderDemoSessionRecord( finished ) ) {
				common->Warning( "Render demo '%s' contains a malformed session record; playback stopped safely",
					activeRenderDemoName.c_str() );
				Stop();
				StartMenu( false );
				break;
			}
			if ( readDemo == NULL ) {
				break;
			}
			if ( finished ) {
				// DSC_END: the summary trailer follows, so stop reading here
				// exactly as the stream's end would. Commands the last game tic
				// wrote after the last drawn frame are complete; they just have
				// no frame left to show.
				renderDemoFramePayloadPending = false;
				if ( numDemoFrames <= 0 ) {
					common->Warning( "Render demo '%s' ended without a complete frame; playback stopped safely",
						activeRenderDemoName.c_str() );
					Stop();
					StartMenu( false );
					break;
				}
				renderDemoKnownDurationMS = RenderDemoCurrentTimeMS();
				renderDemoDurationName = activeRenderDemoName;
				if ( numDemoFrames != 1 ) {
					Stop();
					StartMenu();
				} else {
					// A one-frame recording (demoShot) keeps showing its frame,
					// and never reads past its end again.
					readDemo->Close();
				}
				break;
			}
			continue;
		}
		// appears in v1.2, with savegame format 17
		if ( ds == DS_VERSION ) {
			int streamVersion = 0;
			if ( readDemo->ReadInt( streamVersion ) != sizeof( streamVersion ) ) {
				common->Warning( "Render demo '%s' has a truncated version token; playback stopped safely",
					activeRenderDemoName.c_str() );
				Stop();
				StartMenu( false );
				break;
			}
			if ( streamVersion < 1 ||
				 streamVersion > OPENQ4_RENDERDEMO_CURRENT_VERSION ) {
				common->Warning( "Render demo '%s' uses unsupported stream version %d (supported: 1-%d)",
					activeRenderDemoName.c_str(), streamVersion,
					OPENQ4_RENDERDEMO_CURRENT_VERSION );
				Stop();
				StartMenu( false );
				break;
			}
			renderdemoVersion = streamVersion;
			renderDemoTimedFrames = renderdemoVersion >= OPENQ4_RENDERDEMO_FRAME_TIME_VERSION;
			common->Printf( "reading a v%d render demo\n", renderdemoVersion );
			// set the savegameVersion to current for render demo paths that share the savegame paths
			savegameVersion = SAVEGAME_VERSION;
			continue;
		}
		common->Warning( "Render demo '%s' contains invalid token %d; playback stopped safely",
			activeRenderDemoName.c_str(), ds );
		Stop();
		StartMenu( false );
		break;
	}

	if ( readDemo != NULL &&
		 ( stepped || ( paced && static_cast<double>( renderDemoFrameTimeUS ) <= renderDemoPlayClockUS ) ) ) {
		// A step shows its frame for the frame's own duration, and playback too
		// far behind to catch up in one update drops what it owes rather than
		// racing through it on the following ones.
		SyncRenderDemoPlayClock();
	}

	if ( com_showDemo.GetBool() ) {
		// the recorded view's own time shows how fast the recorded action plays
		common->Printf( "frame:%i timeUS:%lld clockUS:%.0f view:%i\n", numDemoFrames,
			static_cast<long long>( renderDemoFrameTimeUS ), renderDemoPlayClockUS, currentDemoRenderView.time );
	}

}

/*
===============
idSessionLocal::DrawCmdGraph

Graphs yaw angle for testing smoothness
===============
*/
static const int	ANGLE_GRAPH_HEIGHT = 128;
static const int	ANGLE_GRAPH_STRETCH = 3;
void idSessionLocal::DrawCmdGraph() {
	if ( !com_showAngles.GetBool() ) {
		return;
	}
	renderSystem->SetColor4( 0.1f, 0.1f, 0.1f, 1.0f );
	renderSystem->DrawStretchPic( 0, 480-ANGLE_GRAPH_HEIGHT, MAX_BUFFERED_USERCMD*ANGLE_GRAPH_STRETCH, ANGLE_GRAPH_HEIGHT, 0, 0, 1, 1, whiteMaterial );
	renderSystem->SetColor4( 0.9f, 0.9f, 0.9f, 1.0f );
	for ( int i = 0 ; i < MAX_BUFFERED_USERCMD-4 ; i++ ) {
		usercmd_t	cmd = usercmdGen->TicCmd( latchedTicNumber - (MAX_BUFFERED_USERCMD-4) + i );
		int h = cmd.angles[1];
		h >>= 8;
		h &= (ANGLE_GRAPH_HEIGHT-1);
		renderSystem->DrawStretchPic( i* ANGLE_GRAPH_STRETCH, 480-h, 1, h, 0, 0, 1, 1, whiteMaterial );
	}
}

/*
===============
idSessionLocal::BeginLoadingAssetQueue
===============
*/
void idSessionLocal::BeginLoadingAssetQueue( int totalAssets ) {
	loadingAssetQueueActive = false;
	loadingAssetQueueTotal = 0;
	loadingAssetQueueLoaded = 0;

	if ( totalAssets <= 0 || !insideExecuteMapChange || guiLoading == NULL ) {
		return;
	}

	loadingAssetQueueActive = true;
	loadingAssetQueueTotal = totalAssets;
	loadingAssetQueueStartPct = idMath::ClampFloat( 0.0f, 1.0f, guiLoading->State().GetFloat( "map_loading" ) );
}

/*
===============
idSessionLocal::AdvanceLoadingAssetQueue
===============
*/
void idSessionLocal::AdvanceLoadingAssetQueue( int loadedAssets ) {
	if ( !loadingAssetQueueActive || loadedAssets <= 0 ) {
		return;
	}

	loadingAssetQueueLoaded = Min( loadingAssetQueueTotal, loadingAssetQueueLoaded + loadedAssets );
	PacifierUpdate();
}

/*
===============
idSessionLocal::EndLoadingAssetQueue
===============
*/
void idSessionLocal::EndLoadingAssetQueue() {
	if ( !loadingAssetQueueActive ) {
		return;
	}

	loadingAssetQueueLoaded = loadingAssetQueueTotal;
	PacifierUpdate();

	loadingAssetQueueActive = false;
	loadingAssetQueueTotal = 0;
	loadingAssetQueueLoaded = 0;
}

/*
===============
idSessionLocal::PacifierUpdate
===============
*/
void idSessionLocal::PacifierUpdate() {
	if ( openQ4_UpdateInitialization() ) return;
	if ( !( insideExecuteMapChange || startupLoadingHandoff ) || insidePacifierUpdate ) {
		return;
	}
	// Printing from a loading redraw or network send offers another pacifier
	// update. The time gate alone cannot prevent recursion when that work takes
	// longer than the interval: a nested send can mutate an unfinished fragment.
	struct PacifierScope {
		bool &active;
		explicit PacifierScope( bool &flag ) : active( flag ) { active = true; }
		~PacifierScope() { active = false; }
	} scope( insidePacifierUpdate );

#ifdef ID_DEDICATED
	// Dedicated map loads have no client presentation path, but the server
	// pacifier must still run often enough to keep connected clients alive.
	const int dedicatedTime = Sys_Milliseconds();
	const float dedicatedMinIntervalMs = Session_GetBlockingLoadFrameIntervalMsec();
	if ( lastPacifierTime != 0 && static_cast<float>( dedicatedTime - lastPacifierTime ) < dedicatedMinIntervalMs ) {
		return;
	}
	lastPacifierTime = dedicatedTime;
	idAsyncNetwork::server.PacifierUpdate();
	return;
#endif

	// never do pacifier screen updates while inside the
	// drawing code, or we can have various recursive problems
	if ( insideUpdateScreen ) {
		return;
	}
	// Before its loading screen exists, a map change from the startup screen
	// presents the startup view, only where the interface can draw it now
	// (not inside another document's build).
	if ( startupLoadingHandoff && !insideExecuteMapChange && !RetainedUI_CanUpdateInitialization() ) {
		return;
	}

	// Most offers come between items of loading work and end here. The pacer
	// presents on a steady cadence at the display's rate and charges each
	// redraw's measured cost, from the offer to the end of the present, so a
	// slow present path slows the cadence instead of consuming the load.
	const double offerMsec = LoadingPresentation_Now();
	if ( !loadingFramePacer.Due( offerMsec ) ) {
		return;
	}
	const float pacifierIntervalMs = static_cast<float>( loadingFramePacer.Interval() );

	// The pacer admitted this frame; the frame limiter must not sleep on it.
	if ( Session_FindPresentationCap() > 0 ) {
		openQ4_BeginPacedPresentationFrame();
	} else {
		com_frameRealTime = Sys_Milliseconds();
	}

	const int presentationTime = common->GetPresentationTime();
	int elapsedMs = presentationTime - lastPacifierTime;
	if ( static_cast<float>( elapsedMs ) < pacifierIntervalMs ) {
		elapsedMs = static_cast<int>( idMath::Ceil( pacifierIntervalMs ) );
	}

	if ( guiLoading ) {
		float shownPct = idMath::ClampFloat( 0.0f, 1.0f, guiLoading->State().GetFloat( "map_loading" ) );
		float targetPct = shownPct;
		float byteTargetPct = shownPct;
		bool hasByteTarget = false;

		if ( bytesNeededForMapLoad > 0 ) {
			const float n = Max( 0.0f, static_cast<float>( fileSystem->GetReadCount() ) );
			byteTargetPct = idMath::ClampFloat( 0.0f, 1.0f, n / bytesNeededForMapLoad );
			targetPct = byteTargetPct;
			hasByteTarget = true;
		}

		if ( loadingAssetQueueActive && loadingAssetQueueTotal > 0 ) {
			const float queueFloorFraction = idMath::ClampFloat( 0.0f, 1.0f,
				static_cast<float>( loadingAssetQueueLoaded ) / static_cast<float>( loadingAssetQueueTotal ) );
			const int nextLoaded = Min( loadingAssetQueueTotal, loadingAssetQueueLoaded + 1 );
			const float queueCeilFraction = idMath::ClampFloat( 0.0f, 1.0f,
				static_cast<float>( nextLoaded ) / static_cast<float>( loadingAssetQueueTotal ) );
			const float queueFloor = loadingAssetQueueStartPct + ( 1.0f - loadingAssetQueueStartPct ) * queueFloorFraction;
			const float queueCeil = loadingAssetQueueStartPct + ( 1.0f - loadingAssetQueueStartPct ) * queueCeilFraction;

			// Keep queue accounting authoritative, but allow byte-read progress to animate
			// smoothly within the current queued-asset bucket.
			if ( hasByteTarget ) {
				targetPct = idMath::ClampFloat( queueFloor, queueCeil, byteTargetPct );
			} else {
				targetPct = queueFloor;
			}
		}

		// Loading bars should be monotonic.
		targetPct = Max( targetPct, shownPct );
		PublishRetainedLoadingCount();
		PublishRetainedLoadingTip( false );

		// Keep progress accurate, but smooth visual jumps when read-count deltas arrive in bursts.
		const float alpha = idMath::ClampFloat( 0.0f, 1.0f, ( elapsedMs * 0.001f ) * 20.0f );
		if ( targetPct >= shownPct ) {
			shownPct += ( targetPct - shownPct ) * alpha;
			if ( ( targetPct - shownPct ) < 0.002f ) {
				shownPct = targetPct;
			}
		}

		guiLoading->SetStateFloat( "map_loading", shownPct );
		guiLoading->StateChanged( presentationTime );
	}

	Sys_GenerateEvents();

	UpdateScreen();
	loadingFramePacer.Presented( offerMsec, LoadingPresentation_Now() );
	lastPacifierTime = Sys_Milliseconds();

	idAsyncNetwork::client.PacifierUpdate();
	idAsyncNetwork::server.PacifierUpdate();
}

/*
===============
idSessionLocal::Draw
===============
*/
void idSessionLocal::Draw() {
	// a recording tells consecutive gameplay frames from ones a menu or a load came between
	renderDemoDrawSerial++;
	// A message box during a game start stopped it: the box shows.
	if ( StartViewActive() && guiActive != NULL && guiActive == guiMsg ) EndStartView();
	if ( ( guiActive != NULL || mapSpawned ) && !StartViewActive() ) RetainedUI_EndInitialization();
	Session_RestoreLoadingBackground();
	static const int fallbackMenuDelayMs = 3000;
	const int presentationTime = common->GetPresentationTime();
	if ( guiDemoMenu != NULL && ( IsDemoPlaybackActive() || guiActive == guiDemoMenu ) ) {
		UpdateDemoMenuGui();
	}

	bool fullConsole = false;
	float menuIntroBlackoutAlpha = 0.0f;
	bool drawingFallbackLoadingScreen = false;

	if ( insideExecuteMapChange ) {
		if ( guiLoading ) {
			guiLoading->Redraw( presentationTime );
		}
		if ( guiActive == guiMsg ) {
			guiMsg->Redraw( presentationTime );
		}
	} else if ( StartViewActive() ) {
		// A game start's start-up view, over the menu it started from or the
		// level it leaves, until its loading screen. Outside the map change a
		// long run of these frames means nothing followed: the menu returns.
		if ( !startupLoadingHandoff ) {
			const int now = Sys_Milliseconds();
			if ( sessionStartViewRunStart == 0 || now - sessionStartViewLastDraw > 1000 ) {
				sessionStartViewRunStart = now;
			}
			sessionStartViewLastDraw = now;
			if ( now - sessionStartViewRunStart > SESSION_START_VIEW_IDLE_MSEC ) {
				common->Warning( "idSession: no map change followed the game start; returning to the menu" );
				EndStartView();
				if ( guiActive == NULL && !mapSpawned ) {
					StartMenu();
				}
			}
		}
		if ( !RetainedUI_DrawInitialization( common->GetLanguageDict()->GetString( "#str_104350" ) ) ) {
			Session_DrawFallbackLoadingScreen();
		}
		fullConsole = true;
	} else if ( guiTest ) {
		// Transparent optical overlays can be checked over a real render target
		// without synthesizing zoom or other host input. Black remains default.
		const bool scene = ui_testGuiInGame.GetBool() && mapSpawned && !com_skipGameDraw.GetBool() &&
			GetLocalClientNum() >= 0 && game->Draw( GetLocalClientNum() );
		if ( !scene ) {
			renderSystem->SetColor( colorBlack );
			renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		}
		guiTest->Redraw( presentationTime );
	} else if ( guiActive ) {
		// A screen that took input this frame presents at the pointer.
		CarryMenuPointer();

		// draw the frozen gui in the background
		if ( guiActive == guiMsg && guiMsgRestore ) {
			if ( guiMsgRestore == guiMainMenu && guiRetainedHome != NULL ) {
				// The retained home that covers the legacy menu stays behind the
				// box (UpdateRetainedHome), as the legacy menu would.
				DrawRetainedHome( presentationTime );
			} else {
				guiMsgRestore->Redraw( presentationTime );
			}
		}
		
		// draw the menus full screen
		if ( guiActive == guiTakeNotes && !com_skipGameDraw.GetBool() ) {
			game->Draw( GetLocalClientNum() );
		}

		if ( guiActive == guiDemoMenu && readDemo != NULL ) {
			// Playback controls are translucent, so keep the current recorded
			// frame live behind them even though this GUI does not request the
			// ordinary in-game "gameDraw" path.
			DrawRetailPortalSky();
			rw->RenderScene( &currentDemoRenderView );
			renderSystem->DrawDemoPics();
		} else if ( guiActive == guiSystem || guiActive->State().GetBool( "gameDraw" ) ||
				// In a headset every menu during play keeps the world around it:
				// the menu is a panel in the off hand, not a screen in a void (VR-09).
				( guiActive != guiTakeNotes && mapSpawned && vrSystem != NULL && vrSystem->IsActive() ) ) {
			if ( mapSpawned && !com_skipGameDraw.GetBool() && GetLocalClientNum() >= 0 ) {
				bool gameDraw = game->Draw( GetLocalClientNum() );
				if ( !gameDraw ) {
					renderSystem->SetColor( colorBlack );
					renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
				}
			} else {
				renderSystem->SetColor( colorBlack );
				renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
			}
		}

		// Out of sight, before the page on screen draws: the pages it leads to.
		WarmRetainedPages();
		if ( RetainedPageActive() ) {
			// A retained page over the home that handed off to it.
			DrawRetainedPageHome( presentationTime );
		}
		if ( guiRetainedHome != NULL && guiActive == guiMainMenu ) {
			// ui_retained: the retained title or pause screen covers the legacy
			// menu while it rests at home or hands a page over.
			DrawRetainedHome( presentationTime );
		} else if ( RetainedMultiplayerCovers() ) {
			// The multiplayer card covers the game's menu, which keeps its
			// timelines running unseen; the game view is drawn above.
			UI_RunTimeEvents( guiActive, presentationTime );
			guiRetainedMultiplayer->Redraw( presentationTime );
		} else {
			guiActive->Redraw( presentationTime );
		}

		if ( guiActive == guiMainMenu ) {
			if ( menuIntroBlackoutActive ) {
				if ( menuIntroBlackoutAwaitMenuMusic ) {
					menuIntroBlackoutAlpha = 1.0f;
				} else {
				if ( menuIntroBlackoutFadeStart < 0 ) {
					menuIntroBlackoutFadeStart = presentationTime;
				}

				const float fadeElapsed = static_cast<float>( presentationTime - menuIntroBlackoutFadeStart );
				const float fadeDurationMs = 350.0f;
				const float t = idMath::ClampFloat( 0.0f, 1.0f, fadeElapsed / fadeDurationMs );
				menuIntroBlackoutAlpha = 1.0f - t;

				if ( t >= 1.0f ) {
					menuIntroBlackoutActive = false;
					menuIntroBlackoutAwaitMenuMusic = false;
					menuIntroBlackoutFadeStart = -1;
					menuIntroBlackoutAlpha = 0.0f;
				}
				}
			}
		} else {
			menuIntroBlackoutActive = false;
			menuIntroBlackoutAwaitMenuMusic = false;
			menuIntroBlackoutFadeStart = -1;
		}
	} else if ( readDemo ) {
		DrawRetailPortalSky();
		rw->RenderScene( &currentDemoRenderView );
		renderSystem->DrawDemoPics();
	} else if ( mapSpawned ) {
		bool gameDraw = false;
		// normal drawing for both single and multi player
		if ( !com_skipGameDraw.GetBool() && GetLocalClientNum() >= 0 ) {
			// draw the game view
			int	start = Sys_Milliseconds();
			gameDraw = game->Draw( GetLocalClientNum() );
			int end = Sys_Milliseconds();
			time_gameDraw += ( end - start );	// note time used for com_speeds
		}
		if ( !gameDraw ) {
			renderSystem->SetColor( colorBlack );
			renderSystem->DrawStretchPic( 0, 0, 640, 480, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		}

		// save off the 2D drawing from the game, and end the recorded frame:
		// only gameplay draws make frames, so a recording skips menus,
		// pauses and loading screens, and every one of them is recorded
		if ( writeDemo ) {
			EndRenderDemoRecordFrame();
		}
		// A pause screen that just closed releases the softened view.
		if ( guiRetainedReleasing != NULL ) {
			guiRetainedReleasing->Redraw( presentationTime );
		}
		// Prepare loaded weapon scope overlays asynchronously (one step per
		// frame, out of sight) so first-time zoom incurs no cold compile hitch.
		if ( !writeDemo && !insideExecuteMapChange ) {
			UI_RetainedWarmGameplayScopes();
		}
	} else {
#if ID_CONSOLE_LOCK
		if ( con_allowConsole.GetBool() ) {
			drawingFallbackLoadingScreen = true;
			const bool firstFallback = fallbackMenuStartTime < 0;
			Session_DrawFallbackLoadingScreen();
			if ( firstFallback ) {
				fallbackMenuStartTime = Sys_Milliseconds();
			} else if ( guiMainMenu != NULL && ( Sys_Milliseconds() - fallbackMenuStartTime ) >= fallbackMenuDelayMs ) {
				StartMenu();
			}
		} else {
			emptyDrawCount++;
			if ( emptyDrawCount > 5 ) {
				// it's best if you can avoid triggering the watchgod by doing the right thing somewhere else
				assert( false );
				common->Warning( "idSession: triggering mainmenu watchdog" );
				emptyDrawCount = 0;
				StartMenu();
			}
			renderSystem->SetColor4( 0, 0, 0, 1 );
			renderSystem->DrawStretchPic( 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, 0, 0, 1, 1, declManager->FindMaterial( "_white" ) );
		}
#else
		// when this fallback branch is hit, show loading instead of a full-screen console
		drawingFallbackLoadingScreen = true;
		// The watchdog counts from the end of the first fallback frame. That
		// frame can take seconds (after a renderer change it restores the
		// menus' resources), and startup commands still waiting, such as a
		// +devmap, must get a frame to run before the main menu opens.
		const bool firstFallback = fallbackMenuStartTime < 0;
		Session_DrawFallbackLoadingScreen();
		if ( firstFallback ) {
			fallbackMenuStartTime = Sys_Milliseconds();
		} else if ( guiMainMenu != NULL && !startupLoadingHandoff && ( Sys_Milliseconds() - fallbackMenuStartTime ) >= fallbackMenuDelayMs ) {
			// A map change already under way owns what comes next.
			StartMenu();
		}
#endif
		fullConsole = true;
	}

	if ( !drawingFallbackLoadingScreen ) {
		fallbackMenuStartTime = -1;
	}

	if ( menuIntroBlackoutAlpha > 0.0f ) {
		const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
		const float screenW = static_cast<float>( renderSystem->GetScreenWidth() );
		const float screenH = static_cast<float>( renderSystem->GetScreenHeight() );
		renderSystem->SetUseUIViewportFor2D( false );
		renderSystem->SetColor4( 0.0f, 0.0f, 0.0f, menuIntroBlackoutAlpha );
		renderSystem->DrawStretchPic( 0.0f, 0.0f, screenW, screenH, 0.0f, 0.0f, 1.0f, 1.0f, whiteMaterial );
		renderSystem->SetColor( colorWhite );
		renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
	}

#if ID_CONSOLE_LOCK
	if ( !fullConsole && emptyDrawCount ) {
		common->DPrintf( "idSession: %d empty frame draws\n", emptyDrawCount );
		emptyDrawCount = 0;
	}
	fullConsole = false;
#endif

	if ( mapSpawned && !insideExecuteMapChange && !guiActive && !readDemo && !StartViewActive() ) {
		DrawIAmTheDukeOverlay();
		Session_DrawLevelshotBounds();
#ifdef __ANDROID__
		AndroidTouchControls_Draw();
#endif
	}

	if ( guiActive == NULL && demoOverlayVisible && IsDemoPlaybackActive() &&
		 guiDemoMenu != NULL && !insideExecuteMapChange ) {
		demoBrowserMode = false;
		UpdateDemoMenuGui();
		guiDemoMenu->Redraw( presentationTime );
	}

	// A loading screen held over a multiplayer join covers the game and its
	// menu until the Welcome card presents, and fades out over the card.
	if ( guiLoadingHold != NULL && !insideExecuteMapChange ) {
		guiLoadingHold->Redraw( presentationTime );
	}

	// the on-screen keyboard stands over whichever screen holds the field it types into
	DrawOnScreenKeyboard( presentationTime );

	// non-interactive gameplay capture confirmation toast (suppressed during screenshot capture)
	if ( guiActive == NULL && !insideExecuteMapChange && !StartViewActive() && !cvarSystem->GetCVarBool( "r_screenshotInProgress" ) ) {
		DrawCaptureNotice( presentationTime );
	}

	// draw the wipe material on top of this if it hasn't completed yet
	RetainedUI_Draw();
	DrawWipeModel();
	
	// draw debug graphs
	DrawCmdGraph();

	// draw the half console / notify console on top of everything
	if ( !fullConsole && !IsMainMenuIntroPlaying() ) {
		console->Draw( false );
	}
}

/*
===============
idSessionLocal::UpdateScreen
===============
*/
void idSessionLocal::UpdateScreen( bool outOfSequence ) {

	if ( IsDedicatedServer() ) {
		return;
	}

#ifdef _WIN32

	if ( com_editors ) {
		if ( !Sys_IsWindowVisible() ) {
			return;
		}
	}
#endif

	if ( insideUpdateScreen ) {
		return;
//		common->FatalError( "idSessionLocal::UpdateScreen: recursively called" );
	}

	insideUpdateScreen = true;
	struct updateScreenGuard_t {
		bool &inside;
		bool vrBegan;
		bool active;
		~updateScreenGuard_t( void ) {
			if ( active ) {
				if ( vrBegan && vrSystem != NULL ) {
					vrSystem->EndFrame();
				}
				inside = false;
			}
		}
	} updateGuard = { insideUpdateScreen, false, true };

	// if this is a long-operation update and we are in windowed mode,
	// release the mouse capture back to the desktop
	if ( outOfSequence ) {
		Sys_GrabMouseCursor( false );
	}

	renderSystem->SetLoadingScreenSwapIntervalBypass( insideExecuteMapChange );

	// a video recording reads back the frames of the ordinary frame loop
	if ( !outOfSequence ) {
		VideoCapture_BeforePresent();
	}

	UI_SettingsRenderFrame settingsFrame;
	const double presentStart = LoadingPresentation_Now();
	// a running VR session paces this update on the headset and hands the
	// renderer this frame's swapchain images
	updateGuard.vrBegan = true;
	vrSystem->BeginFrame();
	renderSystem->BeginFrame( renderSystem->GetScreenWidth(), renderSystem->GetScreenHeight() );

	// draw everything
	Draw();
	vrSystem->DrawMenuPointer();

	settingsFrame.Submitting();
	if ( com_speeds.GetBool() ) {
		renderSystem->EndFrame( &time_frontend, &time_backend );
	} else {
		renderSystem->EndFrame( NULL, NULL );
	}
	settingsFrame.Presented();
	RetainedUI_FrameSubmitted();
	LoadingPresentation_Presented( presentStart, LoadingPresentation_Now() );
	vrSystem->EndFrame();

	insideUpdateScreen = false;
	updateGuard.active = false;

	// the frames video capture asked for, once the GPU has read them back
	if ( !outOfSequence ) {
		VideoCapture_AfterPresent();
	}
}

/*
===============
idSessionLocal::Frame
===============
*/
void idSessionLocal::HandleAppResume( bool afterMapLoad ) {
#if defined( USE_SDL3 ) && defined( __ANDROID__ )
	if ( !Sys_SDL_ConsumeAppSuspension() ) return;
	// Do this outside SDL's event watch: the renderer is current again, and
	// opening the menu switches off the gameplay sound world before unmuting.
	if ( !afterMapLoad && mapSpawned && !insideExecuteMapChange && !IsGUIActive() &&
		 !readDemo && !com_editorActive && !idAsyncNetwork::IsActive() ) {
		StartMenu();
	}
	S_SetDevicePaused( false );
#else
	(void)afterMapLoad;
#endif
}

/*
===============
idSessionLocal::HandleVRFocusLoss

A player whose headset came off, or whose runtime opened its own menu over
the game, can neither see nor steer: single player pauses on the menu, as
Escape would, and waits there for them. Multiplayer cannot pause.
===============
*/
void idSessionLocal::HandleVRFocusLoss() {
	if ( !VR_ConsumeFocusLoss() || !vr_pauseOnFocusLoss.GetBool() ) {
		return;
	}
	if ( mapSpawned && !insideExecuteMapChange && !IsGUIActive() && !readDemo && !com_editorActive && !idAsyncNetwork::IsActive() ) {
		common->Printf( "VR: the headset lost input focus; single player is paused on the menu\n" );
		StartMenu();
	}
}

void idSessionLocal::Frame() {
	FinishPendingSave( false );
	HandleAppResume( false );
	HandleVRFocusLoss();
	// Re-derive the playing sound world from the current focus state before the
	// mix runs, so s_muteUnfocused can never leave audio switched off once the
	// window is back.
	UpdateSoundWorldFocus();

	soundSystem->Render();

	// Editors that completely take over the game
	if ( com_editorActive && ( com_editors & ( EDITOR_RADIANT | EDITOR_GUI ) ) ) {
		return;
	}

	// if the console is down, an editor is active, or a loading/init screen
	// owns the view, do not hold the mouse cursor
	if ( console->Active() || com_editorActive || Session_IsLoadingOrInitScreen() ) {
		Sys_GrabMouseCursor( false );
	} else {
		Sys_GrabMouseCursor( true );
	}

	// Video capture records the frame UpdateScreen presents (VideoCapture.cpp);
	// a fixed-rate recording runs this many tics a frame, aviDemo/aviGame its own
	const int captureTics = aviCaptureMode ? com_aviDemoTics.GetInteger() : VideoCapture_FixedTicsPerFrame();

	// at startup, we may be backwards
	if ( latchedTicNumber > com_ticNumber ) {
		latchedTicNumber = com_ticNumber;
	}
	const int previousLatchedTicNumber = latchedTicNumber;

	// Phase 2 decouples presentation from simulation: only fixed-rate capture
	// still waits for exact async tics before the foreground frame proceeds.
	// Render demos no longer do: a recording (v13) stamps every gameplay frame
	// with its own time instead of holding the game to two tics a frame, which
	// ran it at 30 Hz, and playback paces frames on those times
	// (AdvanceRenderDemo).
	int	minTic = previousLatchedTicNumber + 1;
	if ( com_minTics.GetInteger() > 1 ) {
		minTic = lastGameTic + com_minTics.GetInteger();
	}

	// fixedTic lets us run a forced number of usercmd each frame without timing
	if ( com_fixedTic.GetInteger() ) {
		minTic = previousLatchedTicNumber;
	} else if ( captureTics > 0 ) {
		// Fixed-rate capture should only advance once the next capture-sized block of
		// async tics is ready; otherwise repeated-state presentation frames can
		// incorrectly rerun capture work faster than the requested cadence.
		minTic = lastGameTic + captureTics;
	}

	int requestedWaitMsec = 0;
	int actualWaitMsec = 0;
	const bool shouldWaitForGameTic = captureTics > 0;
	const int latchedTicBeforeWait = previousLatchedTicNumber;

	if ( shouldWaitForGameTic && minTic > latchedTicBeforeWait ) {
		requestedWaitMsec = common->GetUserCmdTime( minTic ) - common->GetUserCmdTime( latchedTicBeforeWait );
	}

	if ( shouldWaitForGameTic ) {
		const int waitStartMsec = Sys_Milliseconds();
#if defined( _WIN32 )
		// Demo / capture playback still consumes exact tics instead of repeated-state presentation.
		while( 1 ) {
			latchedTicNumber = com_ticNumber;
			if ( latchedTicNumber >= minTic ) {
				break;
			}
			Sys_Sleep( 1 );
		}
#else
		while( 1 ) {
			latchedTicNumber = com_ticNumber;
			if ( latchedTicNumber >= minTic ) {
				break;
			}
			Sys_WaitForEvent( TRIGGER_EVENT_ONE );
		}
#endif
		actualWaitMsec = Max( 0, Sys_Milliseconds() - waitStartMsec );
	} else {
		latchedTicNumber = com_ticNumber;
	}

	// send frame and mouse events to active guis
	GuiFrameEvents();

	// advance demos
	if ( readDemo ) {
		UpdateFramePacingStats( requestedWaitMsec, actualWaitMsec, 0 );
		AdvanceRenderDemo( false );
		return;
	}

	//------------ single player game tics --------------

	if ( !mapSpawned || IsGUIActive() ) {
		if ( !com_asyncInput.GetBool() ) {
			// early exit, won't do RunGameTic .. but still need to update mouse position for GUIs
			usercmdGen->GetDirectUsercmd();
		}
	}

	if ( !mapSpawned ) {
		UpdateFramePacingStats( requestedWaitMsec, actualWaitMsec, 0 );
		return;
	}

	if ( IsGUIActive() ) {
		lastGameTic = latchedTicNumber;
		UpdateFramePacingStats( requestedWaitMsec, actualWaitMsec, 0 );
		return;
	}

	// in message box / GUIFrame, idSessionLocal::Frame is used for GUI interactivity
	// but we early exit to avoid running game frames
	if ( idAsyncNetwork::IsActive() ) {
		UpdateFramePacingStats( requestedWaitMsec, actualWaitMsec, 0 );
		return;
	}

	// check for user info changes
	if ( cvarSystem->GetModifiedFlags() & CVAR_USERINFO ) {
		mapSpawnData.userInfo[0] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
		game->SetUserInfo( 0, mapSpawnData.userInfo[0], false );
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	}

	// see how many usercmds we are going to run
	int	numCmdsToRun = latchedTicNumber - lastGameTic;
	if ( !shouldWaitForGameTic && latchedTicNumber < minTic ) {
		numCmdsToRun = 0;
	}

	// don't let a long onDemand sound load unsync everything
	if ( timeHitch ) {
		int	skip = common->GetUserCmdTicsForMsecFloor( timeHitch );
		lastGameTic += skip;
		numCmdsToRun -= skip;
		timeHitch = 0;
	}

	// don't get too far behind after a hitch
	if ( numCmdsToRun > 10 ) {
		lastGameTic = latchedTicNumber - 10;
	}

	if ( com_fixedTic.GetInteger() > 0 ) {
		// this may cause commands run in a previous frame to
		// be run again if we are going at above the real time rate
		lastGameTic = latchedTicNumber - com_fixedTic.GetInteger();
	} else if ( captureTics > 0 ) {
		lastGameTic = latchedTicNumber - captureTics;
	}

	// force only one game frame update this frame.  the game code requests this after skipping cinematics
	// so we come back immediately after the cinematic is done instead of a few frames later which can
	// cause sounds played right after the cinematic to not play.
	if ( syncNextGameFrame ) {
		if ( latchedTicNumber > lastGameTic ) {
			if ( com_showFramePacing.GetInteger() >= 2 ) {
				common->Printf( "syncNextGameFrame consuming next async tic (latched=%d, lastGameTic=%d)\n",
					latchedTicNumber, lastGameTic );
			}
			lastGameTic = latchedTicNumber - 1;
			syncNextGameFrame = false;
			syncNextGameFrameAwaitingAsyncTicLog = false;
		} else if ( com_showFramePacing.GetInteger() >= 2 && !syncNextGameFrameAwaitingAsyncTicLog ) {
			common->Printf( "syncNextGameFrame waiting for next async tic (latched=%d, lastGameTic=%d)\n",
				latchedTicNumber, lastGameTic );
			syncNextGameFrameAwaitingAsyncTicLog = true;
		}
	} else {
		syncNextGameFrameAwaitingAsyncTicLog = false;
	}

	// create client commands, which will be sent directly
	// to the game
	if ( com_showTics.GetBool() ) {
		common->Printf( "%i ", latchedTicNumber - lastGameTic );
	}

	int	gameTicsToRun = latchedTicNumber - lastGameTic;
	int i;
	for ( i = 0 ; i < gameTicsToRun ; i++ ) {
		RunGameTic();
		if ( !mapSpawned ) {
			// exited game play
			break;
		}
		if ( syncNextGameFrame ) {
			// long game frame, so break out and continue executing as if there was no hitch
			break;
		}
	}

	UpdateFramePacingStats( requestedWaitMsec, actualWaitMsec, i );
}

/*
================
idSessionLocal::RunGameTic
================
*/
void idSessionLocal::RunGameTic() {
	logCmd_t	logCmd;
	usercmd_t	cmd;

	// if we are doing a command demo, read or write from the file
	if ( cmdDemoFile ) {
		if ( cmdDemoFile->Read( &logCmd, sizeof( logCmd ) ) != sizeof( logCmd ) ) {
			common->Printf( "Command demo completed at logIndex %i\n", logIndex );
			fileSystem->CloseFile( cmdDemoFile );
			cmdDemoFile = NULL;
			if ( aviCaptureMode ) {
				EndAVICapture();
				Shutdown();
			}
			// we fall out of the demo to normal commands
			// the impulse and chat character toggles may not be correct, and the view
			// angle will definitely be wrong
		} else {
			cmd = logCmd.cmd;
			cmd.ByteSwap();
			logCmd.consistencyHash = LittleLong( logCmd.consistencyHash );
		}
	}
	
	// if we didn't get one from the file, get it locally
	if ( !cmdDemoFile ) {
		// get a locally created command
		if ( com_asyncInput.GetBool() ) {
			cmd = usercmdGen->TicCmd( lastGameTic );
		} else {
			cmd = usercmdGen->GetDirectUsercmd();
		}
		lastGameTic++;
	}

	// run the game logic every player move
	int	start = Sys_Milliseconds();
	gameReturn_t	ret = game->RunFrame( &cmd, 0, true, 0 ); // jmarshall: serverGameFrame isn't used

	int end = Sys_Milliseconds();
	time_gameFrame += end - start;	// note time used for com_speeds

	// check for constency failure from a recorded command
	if ( cmdDemoFile ) {
		if ( ret.consistencyHash != logCmd.consistencyHash ) {
			common->Printf( "Consistency failure on logIndex %i\n", logIndex );
			Stop();
			return;
		}
	}

	// save the cmd for cmdDemo archiving
	if ( logIndex < MAX_LOGGED_USERCMDS ) {
		loggedUsercmds[logIndex].cmd = cmd;
		// save the consistencyHash for demo playback verification
		loggedUsercmds[logIndex].consistencyHash = ret.consistencyHash;
		if (logIndex % 30 == 0 && statIndex < MAX_LOGGED_STATS) {
			loggedStats[statIndex].health = ret.health;
			loggedStats[statIndex].heartRate = ret.heartRate;
			loggedStats[statIndex].stamina = ret.stamina;
			loggedStats[statIndex].combat = ret.combat;
			statIndex++;
		}
		logIndex++;
	}

	syncNextGameFrame = ret.syncNextGameFrame;
	const bool gameInCinematic = game->InCinematic();
	if ( com_showFramePacing.GetInteger() >= 2 && ( !cinematicStateValid || gameInCinematic != cinematicActive ) ) {
		common->Printf(
			"cinematic %s (latched=%d, lastGameTic=%d, syncNextGameFrame=%d)\n",
			gameInCinematic ? "entered" : "exited",
			latchedTicNumber,
			lastGameTic,
			syncNextGameFrame ? 1 : 0 );
	}
	cinematicStateValid = true;
	cinematicActive = gameInCinematic;
	if ( syncNextGameFrame && com_showFramePacing.GetInteger() >= 2 ) {
		common->Printf( "syncNextGameFrame requested by game code (latched=%d, lastGameTic=%d)\n",
			latchedTicNumber, lastGameTic );
	}

	if ( ret.sessionCommand[0] ) {
		idCmdArgs args;

		args.TokenizeString( ret.sessionCommand, false );

		if ( !idStr::Icmp( args.Argv(0), "map" ) ) {
			idStr commandMap;
			idStr commandEntityFilter;
			Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), commandMap, commandEntityFilter );
			if ( commandMap.Length() == 0 ) {
				return;
			}

			// get current player states
			for ( int i = 0 ; i < numClients ; i++ ) {
				mapSpawnData.persistentPlayerInfo[i] = game->GetPersistentPlayerInfo( i );
			}
			// clear the devmap key on serverinfo, so player spawns
			// won't get the map testing items
			mapSpawnData.serverInfo.Delete( "devmap" );
			Session_ApplyEntityFilterToServerInfo( mapSpawnData.serverInfo, commandEntityFilter.c_str() );

			// go to the next map
			MoveToNewMap( commandMap.c_str() );
		} else if ( !idStr::Icmp( args.Argv(0), "devmap" ) ) {
			idStr commandMap;
			idStr commandEntityFilter;
			Session_NormalizeMapPathAndEntityFilter( args.Argv( 1 ), Session_GetEntityFilterArg( args ), commandMap, commandEntityFilter );
			if ( commandMap.Length() == 0 ) {
				return;
			}

			mapSpawnData.serverInfo.Set( "devmap", "1" );
			Session_ApplyEntityFilterToServerInfo( mapSpawnData.serverInfo, commandEntityFilter.c_str() );
			MoveToNewMap( commandMap.c_str() );
		} else if ( !idStr::Icmp( args.Argv(0), "nextMap" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "nextMap" );
		} else if ( !idStr::Icmp( args.Argv(0), "died" ) ) {
			// restart on the same map
			UnloadMap();
			OpenRestartMenu();
		} else if ( !idStr::Icmp( args.Argv(0), "disconnect" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "stoprecording ; disconnect" );
		} else if ( !idStr::Icmp( args.Argv(0), "endOfDemo" ) ) {
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "endOfDemo" );
		} else if ( !idStr::Icmp( args.Argv(0), "objectiveFailed" ) ) {
			objectiveFailed = true;
		} else if ( !idStr::Icmp( args.Argv(0), "endOfGame" ) ) {
			if ( guiGameOver ) {
				SetGUI( guiGameOver, NULL );
			} else {
				cmdSystem->BufferCommandText( CMD_EXEC_INSERT, "stoprecording ; disconnect" );
			}
		}
	}
}

#ifndef ID_DEDICATED
/*
===============
Session_DeclareMultiplayerMenuGameCVars

The create-server menu and Player Setup edit multiplayer settings, and the
menu is reachable while the game module runs as game_sp - it is not reloaded
as game_mp until spawnServer. A GUI widget resolves its cvar once, when the gui
is parsed, and idChoiceWindow::InitVars warns and then does nothing at all when
the name is absent. The split single-player library never declared these, so
the rows were inert for anyone who reached multiplayer from a cold start or
straight out of single player.

Since CORE-07 the one game module declares them in both modes, and the menu is
parsed after it loads, so this declaration is now a safety net for the time
before the module loads (removing it is a CORE-07 follow-up). It keeps the
module's defaults so the static registration matches. That registration keeps
the current value and only adopts the reset value and range, so whatever the
player picked in the menu is what the match starts with.

Common::Init declares them before it executes the configs, so a saved value
lands on this declaration. Declared afterwards, the config's seta created a bare
console cvar first, this function skipped the name, and the setting lost its
kind: the retained menu could not read it (23 November 2026, REL-01 clean-install
run). Session::Init still calls it for any path that skipped that step.
===============
*/
void Session_DeclareMultiplayerMenuGameCVars( void ) {
	struct menuGameCVar_t {
		const char *name;
		const char *value;
		int flags;
	};
	// The Create Server page's host settings and the multiplayer HUD and
	// spectating options Player Setup edits (the multiplayer menu tree audit,
	// 20 November 2026), each with game_mp's default and kind.
	static const menuGameCVar_t menuGameCVars[] = {
		{ "bot_minPlayers",			"0",	CVAR_INTEGER },
		{ "bot_skill",				"3",	CVAR_INTEGER },
		{ "g_mapRotation",			"1",	CVAR_INTEGER },
		{ "g_mapQueue",				"1",	CVAR_BOOL },
		{ "si_itemTimers",			"1",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_timeouts",			"0",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_spectatorLock",		"0",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_autoJoin",			"1",	CVAR_BOOL | CVAR_SERVERINFO },
		{ "si_ownerAutoJoin",		"1",	CVAR_BOOL | CVAR_SERVERINFO },
		{ "si_overtime",			"120",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_mercyLimit",			"0",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_roundLimit",			"8",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_hordeWaves",			"12",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_hordeStartWave",		"1",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_hordeDifficulty",		"1",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_hordeLives",			"1",	CVAR_INTEGER | CVAR_SERVERINFO },
		{ "si_hordeAwakening",		"0",	CVAR_BOOL | CVAR_SERVERINFO },
		{ "si_maxBrightskin",		"1",	CVAR_FLOAT | CVAR_SERVERINFO },
		{ "si_forcedModels",		"1",	CVAR_BOOL | CVAR_SERVERINFO },
		{ "ui_weaponOrder",			"",		CVAR_USERINFO },
		// MP-17: Player Identity, on unless the player turns it off
		{ "ui_identity",			"1",	CVAR_BOOL | CVAR_USERINFO },
		{ "ui_autoJoin",			"0",	CVAR_BOOL | CVAR_USERINFO },
		{ "ui_autoAction",			"",		CVAR_NOCHEAT },
		{ "ui_model_marine",		"",		CVAR_USERINFO },
		{ "ui_model_strogg",		"",		CVAR_USERINFO },
		{ "g_inactivity",			"0",	CVAR_INTEGER },
		{ "g_deathCamera",			"0",	CVAR_BOOL | CVAR_NOCHEAT },
		{ "g_chaseCameraRange",		"96",	CVAR_FLOAT | CVAR_NOCHEAT },
		{ "g_chaseCameraHeight",	"12",	CVAR_FLOAT | CVAR_NOCHEAT },
		{ "g_playerLean",			"1",	CVAR_FLOAT },
		{ "net_clientPredictWeaponSwitch", "1", CVAR_BOOL },
		{ "g_precachePlayerModels",	"1",	CVAR_BOOL },
		{ "net_clientLagOMeter",	"0",	CVAR_BOOL | CVAR_NOCHEAT },
		{ "hud_hitSound",			"1",	CVAR_INTEGER },
		{ "hud_damageNumbers",		"1",	CVAR_INTEGER },
		{ "hud_damageNumberStyle",	"1",	CVAR_INTEGER },
		{ "hud_damageNumberScale",	"1",	CVAR_FLOAT },
		{ "hud_scorePlums",			"1",	CVAR_BOOL },
		{ "hud_objectiveMarkers",	"1",	CVAR_BOOL },
		{ "hud_hordeRadar",			"1",	CVAR_INTEGER },
		{ "hud_hordeRadarScale",	"1.0",	CVAR_FLOAT },
		{ "hud_hordeRadarRange",	"1400",	CVAR_FLOAT },
		{ "hud_crosshairAmmo",		"0",	CVAR_BOOL },
		{ "hud_crosshairNames",		"1",	CVAR_INTEGER },
		{ "hud_itemTimers",			"1",	CVAR_BOOL },
		{ "hud_teamLocations",		"1",	CVAR_BOOL },
		{ "hud_localClock",			"0",	CVAR_INTEGER },
		{ "hud_showSpeed",			"0",	CVAR_BOOL },
		{ "hud_showInput",			"0",	CVAR_BOOL },
		{ "ui_spectatorSpeed",		"100",	CVAR_INTEGER | CVAR_USERINFO },
		{ "g_spectatorFollowView",	"0",	CVAR_INTEGER },
		// the multiplayer announcer: 1 openQ4's, 0 Quake 4's
		{ "g_announcer",			"1",	CVAR_INTEGER },
		{ "g_forceModel",			"",		0 },
		{ "g_forceMarineModel",		"",		0 },
		{ "g_forceStroggModel",		"",		0 },
		{ "g_simpleItems",			"0",	CVAR_INTEGER },
		{ "g_skipPlayerShadowsMP",	"0",	CVAR_BOOL },
		{ "g_skipItemShadowsMP",	"0",	CVAR_BOOL },
		{ "cl_player_outline_enemy",	"0",	CVAR_FLOAT },
		{ "cl_player_outline_team",		"0",	CVAR_FLOAT },
		{ "cl_player_outline_width",	"2.0",	CVAR_FLOAT },
		{ "cl_player_rimlight_enemy",	"0",	CVAR_FLOAT },
		{ "cl_player_rimlight_team",	"0",	CVAR_FLOAT },
		{ "cl_player_visibility_enemy_color", "1 0.12 0.05", 0 },
		{ "cl_player_visibility_team_color",  "0.1 0.85 0.25", 0 },
		{ "cl_player_brightskin_enemy",	"0",	CVAR_FLOAT },
		{ "cl_player_brightskin_team",	"0",	CVAR_FLOAT },
		{ "cl_player_brightskin_enemy_color", "1 0.05 0.02", 0 },
		{ "cl_player_brightskin_team_color",  "0.05 1 0.22", 0 }
	};

	for ( int i = 0; i < (int)( sizeof( menuGameCVars ) / sizeof( menuGameCVars[0] ) ); i++ ) {
		const int flags = CVAR_GAME | CVAR_ARCHIVE | menuGameCVars[i].flags;
		const idCVar *existing = cvarSystem->Find( menuGameCVars[i].name );
		if ( existing == NULL ) {
			cvarSystem->SetCVarString( menuGameCVars[i].name, menuGameCVars[i].value, flags );
			continue;
		}
		// A launch option's +set made a console cvar first. Give it this
		// declaration's kind and archive flag and keep its value; without the
		// kind the retained menu cannot read it.
		if ( ( existing->GetFlags() & flags ) != flags ) {
			const idStr value = existing->GetString();
			cvarSystem->SetCVarString( menuGameCVars[i].name, value.c_str(), flags );
		}
	}
}
#endif

/*
===============
idSessionLocal::Init

Called in an orderly fashion at system startup,
so commands, cvars, files, etc are all available
===============
*/
void idSessionLocal::Init() {

	common->Printf( "-------- Initializing Session --------\n" );

	cmdSystem->AddCommand( "writePrecache", Sess_WritePrecache_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "writes precache commands" );

	VideoCapture_Init();
	UserStorage_InitCommands();

#ifndef	ID_DEDICATED
	cmdSystem->AddCommand( "openq4_startSingleplayer", Session_openQ4StartSingleplayer_f, CMD_FL_SYSTEM, "internal helper to start singleplayer after game-module switches" );
	cmdSystem->AddCommand( "openq4_assertMapState", Session_openQ4AssertMapState_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "asserts the active map and entity filter for validation harnesses" );
	cmdSystem->AddCommand( "openq4_assertMPGameplayView", Session_openQ4AssertMPGameplayView_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "asserts that multiplayer rendering is not covered by an active session GUI" );
	cmdSystem->AddCommand( "openq4_assertMenuActivation", Session_openQ4AssertMenuActivation_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "opens the in-game menu and asserts a bounded activation time for validation harnesses" );
	cmdSystem->AddCommand( "openq4_resumeBakeLightGrids", Session_openQ4ResumeBakeLightGrids_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "internal helper to continue light-grid baking after game-module switches" );
	cmdSystem->AddCommand( "iamtheduke", Session_IAmTheDuke_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "toggles the SP-only iamtheduke cheat text overlay" );
	cmdSystem->AddCommand( "bakeLightGrids", Session_BakeLightGrids_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "bakes openQ4-compatible lightgrid metadata and irradiance atlases for the current map or a batch of maps" );
    cmdSystem->AddCommand( "campaignSelect", Session_CampaignSelect_f, CMD_FL_SYSTEM, "selects a built-in single-player campaign" );
    cmdSystem->AddCommand( "campaignRemount", Session_CampaignRemount_f, CMD_FL_SYSTEM, "switches to a built-in single-player campaign in place (queued by campaignSelect)" );
    cmdSystem->AddCommand( "campaignList", Session_CampaignList_f, CMD_FL_SYSTEM, "reports built-in campaign content readiness without mounting it" );
    cmdSystem->AddCommand( "campaignMenu", Session_CampaignMenu_f, CMD_FL_SYSTEM, "opens the single-player or campaign selector" );
    cmdSystem->AddCommand( "campaignChapters", Session_CampaignChapters_f, CMD_FL_SYSTEM, "lists the active campaign's chapters and which are reached" );
    cmdSystem->AddCommand( "campaignChapter", Session_CampaignChapter_f, CMD_FL_SYSTEM, "starts a reached chapter of the active campaign by its number" );
	cmdSystem->AddCommand( "map", Session_Map_f, CMD_FL_SYSTEM, "loads a map", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "devmap", Session_DevMap_f, CMD_FL_SYSTEM, "loads a map in developer mode", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "testmap", Session_TestMap_f, CMD_FL_SYSTEM, "tests a map", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "restartLevel", Session_RestartLevel_f, CMD_FL_SYSTEM, "restarts the current single-player level from its beginning: restartLevel [skill 0-4]" );
	cmdSystem->AddCommand( "framePacingSnapshot", Session_FramePacingSnapshot_f, CMD_FL_SYSTEM, "prints the current frame-pacing diagnostics summary" );
	cmdSystem->AddCommand( "framePacingReset", Session_FramePacingReset_f, CMD_FL_SYSTEM, "resets frame-pacing diagnostics before a measured window" );
	cmdSystem->AddCommand( "testWaitBox", Session_TestWaitBox_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "opens a timed wait box and prints frame-pacing stats: testWaitBox <msec> [network 0/1] [reason]" );
	cmdSystem->AddCommand( "testControllerLoss", Session_TestControllerLoss_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "stands in for a controller's loss (1) or return (0) for the menus' notices" );
	cmdSystem->AddCommand( "testControlsKey", Session_TestControlsKey_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "stands in for a key pressed on the retained CONTROLS page: testControlsKey <key>" );
	cmdSystem->AddCommand( "testMessageBox", Session_TestMessageBox_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "opens a timed message box and prints frame-pacing stats: testMessageBox <msec> [network 0/1] [reason]" );

	cmdSystem->AddCommand( "writeCmdDemo", Session_WriteCmdDemo_f, CMD_FL_SYSTEM, "writes a command demo" );
	cmdSystem->AddCommand( "playCmdDemo", Session_PlayCmdDemo_f, CMD_FL_SYSTEM, "plays back a command demo" );
	cmdSystem->AddCommand( "timeCmdDemo", Session_TimeCmdDemo_f, CMD_FL_SYSTEM, "times a command demo" );
	cmdSystem->AddCommand( "exitCmdDemo", Session_ExitCmdDemo_f, CMD_FL_SYSTEM, "exits a command demo" );
	cmdSystem->AddCommand( "aviCmdDemo", Session_AVICmdDemo_f, CMD_FL_SYSTEM, "writes AVIs for a command demo" );
	cmdSystem->AddCommand( "aviGame", Session_AVIGame_f, CMD_FL_SYSTEM, "writes AVIs for the current game" );

	cmdSystem->AddCommand( "recordDemo", Session_RecordDemo_f, CMD_FL_SYSTEM, "records a demo" );
	cmdSystem->AddCommand( "stopRecording", Session_StopRecordingDemo_f, CMD_FL_SYSTEM, "stops demo recording" );
	cmdSystem->AddCommand( "playDemo", Session_PlayDemo_f, CMD_FL_SYSTEM, "plays back a demo", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "timeDemo", Session_TimeDemo_f, CMD_FL_SYSTEM, "times a demo", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "timeDemoQuit", Session_TimeDemoQuit_f, CMD_FL_SYSTEM, "times a demo and quits", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "aviDemo", Session_AVIDemo_f, CMD_FL_SYSTEM, "writes AVIs for a demo", idCmdSystem::ArgCompletion_DemoName );
	cmdSystem->AddCommand( "compressDemo", Session_CompressDemo_f, CMD_FL_SYSTEM, "compresses a demo file", idCmdSystem::ArgCompletion_DemoName );
#endif

	cmdSystem->AddCommand( "disconnect", Session_Disconnect_f, CMD_FL_SYSTEM, "disconnects from a game" );
	cmdSystem->AddCommand( "vr_offer", Session_VROffer_f, CMD_FL_SYSTEM,
		"the one-time question at the title when a VR runtime is installed: status, yes, no, open, or reset to ask again" );
	cmdSystem->AddCommand( "vr_setup", Session_VRSetup_f, CMD_FL_SYSTEM, "opens VR SETUP (play space, height, turning, weapon hand) over the retained title or pause" );

#ifdef ID_DEMO_BUILD
	cmdSystem->AddCommand( "endOfDemo", Session_EndOfDemo_f, CMD_FL_SYSTEM, "ends the demo version of the game" );
#endif

	cmdSystem->AddCommand( "demoShot", Session_DemoShot_f, CMD_FL_SYSTEM, "writes a screenshot for a demo" );
	cmdSystem->AddCommand( "testGUI", Session_TestGUI_f, CMD_FL_SYSTEM, "tests a gui" );
#ifndef ID_DEDICATED
	cmdSystem->AddCommand( "openq4_retainedGui", Session_RetainedGui_f, CMD_FL_SYSTEM, "inspect a normal retained GUI or submit semantic diagnostics without device input" );
	cmdSystem->AddCommand( "openq4_onScreenKeyboard", Session_OnScreenKeyboard_f, CMD_FL_SYSTEM, "report the on-screen keyboard or press its keys without device input" );
	cmdSystem->AddCommand( "openq4_summaryChat", Session_SummaryChat_f, CMD_FL_SYSTEM, "type, move the caret in, stop or send the match summary card's chat entry without device input" );
	cmdSystem->AddCommand( "openq4_system", Session_SystemSettings_f, CMD_FL_SYSTEM, "open, return or inspect the opt-in normal SYSTEM child without device input" );
	cmdSystem->AddCommand( "ui_retainedStatus", Session_RetainedStatus_f, CMD_FL_SYSTEM, "report the ui_retained gate and the live retained screens" );
#endif
#ifndef	ID_DEDICATED
	cmdSystem->AddCommand( "GuiEvent", Session_GuiEvent_f, CMD_FL_SYSTEM, "sends a named event to the active gui" );
	cmdSystem->AddCommand( "openq4_guiSet", Session_OpenQ4GuiSet_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "sets an existing active GUI variable for engine-scripted layout validation" );
	cmdSystem->AddCommand( "openq4_guiGet", Session_OpenQ4GuiGet_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "reports an existing active GUI variable for engine-scripted layout validation" );
	cmdSystem->AddCommand( "openq4_guiAction", Session_OpenQ4GuiAction_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "runs a classic GUI window's onAction, or onBackAction with back, as a click would, for engine-scripted validation" );
	cmdSystem->AddCommand( "openq4_guiFocus", Session_OpenQ4GuiFocus_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "steps a classic GUI's focus as a menu's arrow key does (next, previous) and reports the focused window, for engine-scripted validation" );
	cmdSystem->AddCommand( "openq4_browser", Session_OpenQ4Browser_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "reports and exercises main-menu server-browser operations for engine-scripted validation" );
	cmdSystem->AddCommand( "saveGame", SaveGame_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "saves a game" );
	cmdSystem->AddCommand( "testAutoSave", TestAutoSave_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "writes a named autosave for developer lifecycle validation" );
	cmdSystem->AddCommand( "loadGame", LoadGame_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "loads a game", idCmdSystem::ArgCompletion_SaveGame );
	cmdSystem->AddCommand( "loadNewestGame", LoadNewestGame_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "loads the newest saved game when no game is running, as the title's CONTINUE does" );
	cmdSystem->AddCommand( "resumeAfterRendererRestart", Session_ResumeAfterRendererRestart_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "loads the game that a renderer restart saved" );
#endif

	cmdSystem->AddCommand( "takeViewNotes", TakeViewNotes_f, CMD_FL_SYSTEM, "take notes about the current map from the current view" );
	cmdSystem->AddCommand( "takeViewNotes2", TakeViewNotes2_f, CMD_FL_SYSTEM, "extended take view notes" );

	cmdSystem->AddCommand( "rescanSI", Session_RescanSI_f, CMD_FL_SYSTEM, "internal - rescan serverinfo cvars and tell game" );
	cmdSystem->AddCommand( "publishSI", Session_PublishSI_f, CMD_FL_SYSTEM, "internal - publish the named serverinfo cvars only: publishSI <cvar> [cvar...]" );

	cmdSystem->AddCommand( "hitch", Session_Hitch_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "hitches the game" );

#ifndef ID_DEDICATED
	// A rejected recoverable restart can leave no device until the next safe
	// settings frame restores it. Never issue drawing commands into that gap.
	// The commands above draw nothing, so they register regardless; a
	// dedicated server never has a device, and spawning a map needs its
	// worlds below and rescanSI, which copies its settings into the map.
	// This client is a dedicated server too when its engine starts with
	// net_serverDedicated 1 (launched with it, or reloaded after turning into
	// one): like openQ4-ded, it gets the worlds and none of the menus.
	const bool dedicatedServer = IsDedicatedServer();
	if ( !dedicatedServer ) {
		if ( !renderSystem || !renderSystem->IsOpenGLRunning() ) return;
	}
#endif

	// the same idRenderWorld will be used for all games
	// and demos, insuring that level specific models
	// will be freed
	rw = renderSystem->AllocRenderWorld();
	sw = soundSystem->AllocSoundWorld( rw );

	menuSoundWorld = soundSystem->AllocSoundWorld( rw );

	// we have a single instance of the main menu
#ifdef ID_DEDICATED
	common->Printf( "Dedicated server: skipping client GUI preload.\n" );
#else
	if ( dedicatedServer ) {
		// The menus stay NULL, as Clear() left them; StartMenu and the other
		// menu paths check for that.
		common->Printf( "Dedicated server: skipping client GUI preload.\n" );
	} else {
		Session_DeclareMultiplayerMenuGameCVars();
		// The retained screens' documents parse on workers while the stock menus load.
		PrefetchRetainedScreens();
#ifndef ID_DEMO_BUILD
		guiMainMenu = uiManager->FindGui( "guis/mainmenu.gui", true, false, true );
#else
		guiMainMenu = uiManager->FindGui( "guis/demo_mainmenu.gui", true, false, true );
#endif
		// Resolve and retain menu media while the session is initialized. Doing
		// this synchronously from StartMenu made the first ESC press wait on image,
		// material, and sound lookup before the GUI could be activated.
		PrimeMainMenuGuiResources();
		// An engine reload (a campaign's game directory, an Arena match's module)
		// preloads the retained screens again: their pictures precache as the
		// first start's do, never as late loads.
		const bool retainedInsideLoad = declManager->GetInsideLoad();
		declManager->SetInsideLoad( true );
		PreloadRetainedScreens();
		UI_RetainedPrefetchClear();
		declManager->SetInsideLoad( retainedInsideLoad );
		guiMainMenu_MapList = uiManager->AllocListGUI();
		guiMainMenu_MapList->Config( guiMainMenu, "mapList" );
		idAsyncNetwork::client.serverList.GUIConfig( guiMainMenu, "serverList" );
		guiRestartMenu = uiManager->FindGui( "guis/restart.gui", true, false, true );
		guiGameOver = uiManager->FindGui( "guis/gameover.gui", true, false, true );
		// The stock box; a box that the retained pop-up can present finds that
		// when it is first needed (SelectMessageBox).
		guiMsgStock = guiMsg = uiManager->FindGui( "guis/msg.gui", true, false, true );
		guiMsgRetained = NULL;
		guiTakeNotes = uiManager->FindGui( "guis/takeNotes.gui", true, false, true );
		guiIntro = uiManager->FindGui( "guis/intro.gui", true, false, true );
		InitDemoSystem();
		arenaCampaign.Init();
		// An engine reload (a campaign's game directory, an Arena match's module)
		// is a load: its levelshots precache now, not on the front end's idle frames.
		if ( common->IsInitialized() ) {
			PrecacheRetainedLevelshots( true, true );
			PrecacheRetainedLevelshots( true, false );
		}
	}
#endif

	whiteMaterial = declManager->FindMaterial( "_white" );

	guiInGame = NULL;
	openq4::NativeInputBeforeSessionChange();
	guiTest = NULL;

	openq4::NativeInputBeforeSessionChange();
	guiActive = NULL;
	guiHandle = NULL;

	ReadCDKey();

	common->Printf( "session initialized\n" );
	common->Printf( "--------------------------------------\n" );
}

/*
===============
idSessionLocal::GetLocalClientNum
===============
*/
int idSessionLocal::GetLocalClientNum() {
	if ( idAsyncNetwork::client.IsActive() ) {
		return idAsyncNetwork::client.GetLocalClientNum();
	} else if ( idAsyncNetwork::server.IsActive() ) {
		if ( idAsyncNetwork::serverDedicated.GetInteger() == 0 ) {
			return 0;
		} else if ( idAsyncNetwork::server.IsClientInGame( idAsyncNetwork::serverDrawClient.GetInteger() ) ) {
			return idAsyncNetwork::serverDrawClient.GetInteger();
		} else {
			return -1;
		}
	} else {
		return 0;
	}
}

/*
===============
idSessionLocal::SetPlayingSoundWorld
===============
*/
void idSessionLocal::SetPlayingSoundWorld( idSoundWorld *soundWorld ) {
	// Record what the session actually wants playing and let
	// UpdateSoundWorldFocus() decide what reaches the sound system. Folding the
	// focus test straight into the stored world used to latch: a call made while
	// the window happened to be unfocused - most importantly the one that ends
	// ExecuteMapChange() - handed the sound system NULL, and nothing re-derived
	// it afterwards, so the level played out in silence.
	requestedSoundWorld = soundWorld;
	UpdateSoundWorldFocus();
}

/*
===============
idSessionLocal::UpdateSoundWorldFocus

Applies the unfocused-silence preference on top of the world the session asked
for. Called every frame so audio always comes back with the window, even when no
focus event is delivered (the window was never focused to begin with, the video
reference was being re-acquired when the world was selected, and so on).
===============
*/
void idSessionLocal::UpdateSoundWorldFocus() {
	if ( soundSystem == NULL ) {
		return;
	}

	idSoundWorld *targetSoundWorld = requestedSoundWorld;

	// openQ4 MP-22: a demo export records its sound track whatever has focus
	if ( targetSoundWorld != NULL && !VideoCapture_Active() && !Sound_CaptureActive() && Session_ShouldSilenceAudioWhenUnfocused() ) {
		targetSoundWorld = NULL;
	}

	soundSystem->SetPlayingSoundWorld( targetSoundWorld );
}

void idSessionLocal::SetPlayingSoundWorld() {
	const bool systemMenuActive = guiSystem != NULL &&
		( guiActive == guiSystem || ( guiActive == guiMsg && guiMsgRestore == guiSystem ) );
	const bool arenaPauseMenuActive = guiActive != NULL &&
		idStr::Icmp( guiActive->Name(), "guis/arena_pause.gui" ) == 0;
	// A retained page stands in for a main-menu page, and so does every
	// retained front-end screen presented without a level: Single Player and
	// its sub-pages, the Multiplayer page and its sub-pages. In a level the
	// pages those lead to, such as the settings sub-pages, stand in for
	// main-menu pages too: their sounds and the menu music must not fall
	// silent behind the paused game.
	if ( guiActive && ( guiActive == guiMainMenu || systemMenuActive || arenaPauseMenuActive || guiActive == guiIntro || guiActive == guiLoading ||
			RetainedPageActive() || RetainedChildPageActive() || ( guiActive == guiMsg && !mapSpawned ) ||
			( !mapSpawned && UI_IsRetainedPath( guiActive->Name() ) ) ) ) {
		SetPlayingSoundWorld( menuSoundWorld );
	} else {
		SetPlayingSoundWorld( sw );
	}
}

/*
===============
idSessionLocal::TimeHitch

this is used by the sound system when an OnDemand sound is loaded, so the game action
doesn't advance and get things out of sync
===============
*/
void idSessionLocal::TimeHitch( int msec ) {
	timeHitch += msec;
}

/*
=================
idSessionLocal::ReadCDKey
=================
*/
void idSessionLocal::ReadCDKey( void ) {
	memset( cdkey, 0, sizeof( cdkey ) );
	memset( xpkey, 0, sizeof( xpkey ) );
	cdkey_state = CDKEY_NA;
	xpkey_state = CDKEY_NA;
	authEmitTimeout = 0;
	authWaitBox = false;
	authMsg.Clear();
}

/*
================
idSessionLocal::WriteCDKey
================
*/
void idSessionLocal::WriteCDKey( void ) {
	
}

/*
===============
idSessionLocal::ClearKey
===============
*/
void idSessionLocal::ClearCDKey( bool valid[ 2 ] ) {
	(void)valid;
}

/*
================
idSessionLocal::GetCDKey
================
*/
const char *idSessionLocal::GetCDKey( bool xp ) {
	(void)xp;
	return "";
}

/*
===============
idSessionLocal::EmitGameAuth
Legacy no-op (CD key auth removed).
===============
*/
void idSessionLocal::EmitGameAuth( void ) {
}

/*
================
idSessionLocal::CheckKey
Legacy compatibility shim: always accepts and reports valid.
================
*/
bool idSessionLocal::CheckKey( const char *key, bool netConnect, bool offline_valid[ 2 ] ) {
	(void)key;
	(void)netConnect;
	offline_valid[ 0 ] = true;
	offline_valid[ 1 ] = true;
	return true;
}

/*
===============
idSessionLocal::CDKeysAreValid
Legacy compatibility shim: always true.
===============
*/
bool idSessionLocal::CDKeysAreValid( bool strict ) {
	(void)strict;
	return true;
}

/*
===============
idSessionLocal::WaitingForGameAuth
===============
*/
bool idSessionLocal::WaitingForGameAuth( void ) {
	return false;
}

/*
===============
idSessionLocal::CDKeysAuthReply
===============
*/
void idSessionLocal::CDKeysAuthReply( bool valid, const char *auth_msg ) {
	(void)valid;
	(void)auth_msg;
}

/*
===============
idSessionLocal::GetCurrentMapName
===============
*/
const char *idSessionLocal::GetCurrentMapName() {
	return currentMapName.c_str();
}

/*
===============
idSessionLocal::GetSaveGameVersion
===============
*/
int idSessionLocal::GetSaveGameVersion( void ) {
	return savegameVersion;
}

/*
===============
idSessionLocal::GetAuthMsg
===============
*/
const char *idSessionLocal::GetAuthMsg( void ) {
	return authMsg.c_str();
}
