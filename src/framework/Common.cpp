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




#include <algorithm>

#include "NativeInputDispatch.h"
#include "EngineThreadAdoption.h"
#if defined( __APPLE__ )
#include <TargetConditionals.h>
#endif
#if defined( __APPLE__ ) && TARGET_OS_IPHONE
#include "../sys/posix/posix_public.h"	// Posix_AdoptMainThread
#endif
//#include "../renderer/Image.h"
#include "../bse/BSE_API.h"
#include "../imagetools/ImageTools.h"
#include "../rendergeo/RenderGeometry.h"
#include "../renderer/Vulkan/VulkanStereoPanel.h"
#include "../renderer/RendererModule.h"
#include "../ui/RetainedUI.h"
#include "../ui/SettingsService.h"
#include "ArenaCampaign.h"
#include "CVarCompletionSnapshot.h"
#include "GameModuleDiagnostics.h"
#include "RenderDoc.h"
#include "ParallelJobSystem.h"
#include "LevelEditor.h"
#include "Updater.h"
#include "VRConfigProfile.h"
#include "VRSystemLocal.h"
#include "openq4_build_id_generated.h"
#include "DurableFile.h"
#include "SettingsPersistence.h"
#include "PerformancePreset.h"
#include "PerformancePresetCheck.h"
#include "SessionPresetCheck.h"
#include "CVarAssignmentCapture.h"
#include "InitializationPresentation.h"
#include "LoadingPresentation.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "FileSystemPathValidation.h"
#include "SaveGameReleases.h"
#include "../sys/NetworkEndpoint.h"

#include "PresentationPacing.h"
#include "../sys/DisplayModeRule.h"
#include "FrameWorkProfile.h"

#if defined( USE_SDL3 )
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_cpuinfo.h>
#if defined( __ANDROID__ )
#include <SDL3/SDL_system.h>	// SDL_IsTablet
#endif
// The refresh of the display the game window is on, 0 when unknown (sdl3_backend.cpp).
float Sys_SDL_GetWindowRefreshHz( void );
// Reads the operating system's window messages into SDL's queue during a load (sdl3_backend.cpp).
void Sys_SDL_KeepWindowResponsive( void );
#endif

#define	MAX_PRINT_MSG_SIZE	4096
#define MAX_WARNING_LIST	256

void openQ4_PrintFramePacingSnapshot( const char *reason );
void openQ4_RecordMultiplayerFramePacing( void );
void Session_FinishPendingSave();
bool Common_HasStartupVariable( const char *match );
#ifndef ID_DEDICATED
void Session_DeclareMultiplayerMenuGameCVars( void );
#endif
static void Com_ProfileFrameWork_f( const idCmdArgs &args );

static const int OPENQ4_ENTITYDEF_MEDIA_CACHE_TOOL_MASK =
	EDITOR_RADIANT |
	EDITOR_MODVIEW |
	EDITOR_AAS |
	EDITOR_SPAWN_GUI |
	EDITOR_DECL_VALIDATING;

typedef enum {
	ERP_NONE,
	ERP_FATAL,						// exit the entire game with a popup window
	ERP_DROP,						// print to console and disconnect from game
	ERP_DISCONNECT					// don't kill server
} errorParm_t;

struct version_s {
			version_s( void ) { idStr::snPrintf( string, sizeof( string ), "%s", OPENQ4_PRODUCT_VERSION_FULL ); }
	char	string[256];
} version;

struct build_info_s {
#if defined( _DEBUG )
			build_info_s( void ) { idStr::snPrintf( string, sizeof( string ), "%s (debug, %s, %s %s)", OPENQ4_PRODUCT_VERSION_FULL, BUILD_STRING, __DATE__, __TIME__ ); }
#else
			build_info_s( void ) { idStr::snPrintf( string, sizeof( string ), "%s (%s, %s %s)", OPENQ4_PRODUCT_VERSION_FULL, BUILD_STRING, __DATE__, __TIME__ ); }
#endif
	char	string[256];
} buildInfo;

static void Common_WriteLogIdentityBanner( idFile *file ) {
	if ( file == NULL ) {
		return;
	}

	char line[sizeof( version.string ) + 2];
	idStr::snPrintf( line, sizeof( line ), "%s\n", version.string );
	file->Write( line, idLib::SizeToInt( strlen( line ), "Common_WriteLogIdentityBanner" ) );
}

idCVar com_version( "si_version", version.string, CVAR_SYSTEM|CVAR_ROM|CVAR_SERVERINFO, "engine version" );
idCVar com_buildInfo( "com_buildInfo", buildInfo.string, CVAR_SYSTEM|CVAR_ROM, "detailed engine build information" );
idCVar com_skipRenderer( "com_skipRenderer", "0", CVAR_BOOL|CVAR_SYSTEM, "skip the renderer completely" );
idCVar com_machineSpec( "com_machineSpec", "-1", CVAR_INTEGER | CVAR_ARCHIVE | CVAR_SYSTEM, "hardware classification, -1 = not detected, 0 = low quality, 1 = medium quality, 2 = high quality, 3 = ultra quality" );
const char *com_performancePresetArgs[] = { "minimum", "lowpower", "low", "performance", "balanced", "enhanced", "quality", "ultra", "maximum", NULL };
static const char *com_performancePresetValueStrings[] = { "balanced", "minimum", "lowpower", "low", "performance", "enhanced", "quality", "ultra", "maximum", NULL };
idCVar com_performancePreset( "com_performancePreset", "balanced", CVAR_ARCHIVE | CVAR_SYSTEM, "coherent system performance preset: minimum, lowpower (both without shadows), low, performance, balanced, enhanced, quality, ultra, maximum (everything on, no frame-rate target)", com_performancePresetValueStrings, idCmdSystem::ArgCompletion_String<com_performancePresetArgs> );
idCVar com_performancePresetCheck( "com_performancePresetCheck", "", CVAR_ARCHIVE | CVAR_SYSTEM | CVAR_NOCHEAT, "the performance preset system version this configuration last checked; a different version shows the system check before the main menu (see performancePresetCheck)" );
idCVar com_purgeAll( "com_purgeAll", "0", CVAR_BOOL | CVAR_ARCHIVE | CVAR_SYSTEM, "purge everything between level loads" );
idCVar com_fastMapParse( "com_fastMapParse", "1", CVAR_BOOL | CVAR_SYSTEM, "use zero-primitive-allocation entity-only .map parsing when precompiled collision data exists" );
idCVar com_WriteSingleDeclFile( "com_WriteSingleDeclFile", "0", CVAR_SYSTEM | CVAR_BOOL, "write a packed decl file after startup or map loads; use com_singleDeclFileWriteMode for openQ4 or exact-retail game-type coverage" );
idCVar com_memoryMarker( "com_memoryMarker", "-1", CVAR_INTEGER | CVAR_SYSTEM | CVAR_INIT, "used as a marker for memory stats" );
idCVar com_preciseTic( "com_preciseTic", "1", CVAR_BOOL|CVAR_SYSTEM, "run one game tick every async thread update" );
idCVar com_asyncInput( "com_asyncInput", "0", CVAR_BOOL|CVAR_SYSTEM, "sample input from the async thread" );
#if defined( ID_DEDICATED )
static const char *OPENQ4_JOBS_DETERMINISTIC_DEFAULT = "1";
#else
static const char *OPENQ4_JOBS_DETERMINISTIC_DEFAULT = "0";
#endif
idCVar jobs_enable( "jobs_enable", "1", CVAR_BOOL | CVAR_ARCHIVE | CVAR_INIT | CVAR_SYSTEM, "enable the portable job service; 0 preserves all work by executing job lists synchronously" );
idCVar jobs_deterministic( "jobs_deterministic", OPENQ4_JOBS_DETERMINISTIC_DEFAULT, CVAR_BOOL | CVAR_ARCHIVE | CVAR_INIT | CVAR_SYSTEM, "execute every job inline in deterministic insertion order (default on dedicated servers)" );
idCVar jobs_numThreads( "jobs_numThreads", "0", CVAR_INTEGER | CVAR_ARCHIVE | CVAR_INIT | CVAR_SYSTEM, "portable job worker threads (0 = automatic, 1..32 = explicit)", 0, 32, idCmdSystem::ArgCompletion_Integer<0,32> );
idCVar jobs_queueCapacity( "jobs_queueCapacity", "64", CVAR_INTEGER | CVAR_ARCHIVE | CVAR_INIT | CVAR_SYSTEM, "maximum admitted job lists; saturated submissions fail explicitly and remain retryable", 1, 1024, idCmdSystem::ArgCompletion_Integer<1,1024> );
#define ASYNCSOUND_INFO "0: mix sound inline, 1: memory mapped async mix, 2: callback mixing, 3: write async mix"
#if defined( MACOS_X )
idCVar com_asyncSound( "com_asyncSound", "2", CVAR_INTEGER|CVAR_SYSTEM|CVAR_ROM, ASYNCSOUND_INFO );
#elif defined( __linux__ )
idCVar com_asyncSound( "com_asyncSound", "3", CVAR_INTEGER|CVAR_SYSTEM|CVAR_ROM, ASYNCSOUND_INFO );
#else
idCVar com_asyncSound( "com_asyncSound", "1", CVAR_INTEGER|CVAR_SYSTEM, ASYNCSOUND_INFO, 0, 1 );
#endif
idCVar com_productionMode("com_productionMode", "0", CVAR_SYSTEM | CVAR_BOOL, "0 - no special behavior, 1 - building a production build, 2 - running a production build");

idCVar com_forceGenericSIMD( "com_forceGenericSIMD", "0", CVAR_BOOL | CVAR_SYSTEM | CVAR_NOCHEAT, "force generic platform independent SIMD" );
idCVar com_developer( "developer", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "developer mode" );
idCVar con_allowConsole( "con_allowConsole", "1", CVAR_BOOL | CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT, "allow toggling the console with the tilde key; set to 0 to require Ctrl+Alt+Tilde" );
idCVar com_speeds( "com_speeds", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "show engine timings" );
idCVar com_showFPS( "com_showFPS", "0", CVAR_INTEGER | CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT, "show frames rendered per second: 1 = in-game only, 2 = legacy always on", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar com_maxfps( "com_maxfps", "240", CVAR_INTEGER | CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT, "presentation frame cap, 0 = uncapped", 0, 1000, idCmdSystem::ArgCompletion_Integer<0,1000> );
static idCVar com_preciseFrameWait( "com_preciseFrameWait", "1", CVAR_BOOL | CVAR_SYSTEM | CVAR_NOCHEAT, "frame cap wait: 1 = sleep on the high-resolution timer and spin only its measured wake-up error, 0 = whole-millisecond sleeps and a fixed spin" );
static idCVar com_presentationStallProbe( "com_presentationStallProbe", "0", CVAR_INTEGER | CVAR_SYSTEM | CVAR_CHEAT, "development probe: once a second, stall one frame this many milliseconds, so hitch catch-up can be measured without a real hitch; requires cheats", 0, 1000 );
idCVar com_showFramePacing( "com_showFramePacing", "0", CVAR_INTEGER | CVAR_SYSTEM | CVAR_NOCHEAT, "show frame pacing diagnostics: 1 = HUD overlay, 2 = overlay plus console logging", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar com_showMemoryUsage( "com_showMemoryUsage", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "show total and per frame memory usage" );
idCVar com_showAsyncStats( "com_showAsyncStats", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "show async network stats" );
idCVar com_showSoundDecoders( "com_showSoundDecoders", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "show sound decoders" );
idCVar com_timestampPrints( "com_timestampPrints", "0", CVAR_SYSTEM, "print time with each console print, 1 = sec, 2 = msec", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar com_timescale( "timescale", "1", CVAR_SYSTEM | CVAR_FLOAT, "scales the time", 0.1f, 10.0f );
idCVar com_logFile( "logFile", "0", CVAR_SYSTEM | CVAR_NOCHEAT, "1 = buffer log, 2 = flush after each print", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar com_logFileName( "logFileName", "qconsole.log", CVAR_SYSTEM | CVAR_NOCHEAT, "name of log file, if empty, qconsole.log will be used" );
// A renderer-startup retry reopens the filesystem in this process. Keep the
// original failure and owner teardown in the same diagnostic log.
static bool com_preserveStartupRecoveryLog = false;
idCVar com_autoScreenshot( "com_autoScreenshot", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT, "take a one-shot screenshot after map load (diagnostic)" );
idCVar com_makingBuild( "com_makingBuild", "0", CVAR_BOOL | CVAR_SYSTEM, "1 when making a build" );
idCVar com_updateLoadSize( "com_updateLoadSize", "0", CVAR_BOOL | CVAR_SYSTEM | CVAR_NOCHEAT, "update the load size after loading a map" );
idCVar com_videoRam( "com_videoRam", "64", CVAR_INTEGER | CVAR_SYSTEM | CVAR_NOCHEAT | CVAR_ARCHIVE, "holds the last amount of detected video ram" );
idCVar com_activeGameModule( "com_activeGameModule", "", CVAR_SYSTEM | CVAR_NOCHEAT, "active game module (game_sp/game_mp)" );
idCVar com_nextGameModule( "com_nextGameModule", "", CVAR_SYSTEM | CVAR_NOCHEAT, "internal one-shot game module override for reloadEngine" );
idCVar com_residentGameModeSwitch( "com_residentGameModeSwitch", "1", CVAR_SYSTEM | CVAR_BOOL, "keep game_<arch> resident and switch SP/MP mode in place when the filesystem layout is unchanged" );
idCVar com_platformProfile( "com_platformProfile", "default", CVAR_SYSTEM | CVAR_INIT, "startup platform profile (default, steamdeck, couch or ios)" );

static bool openQ4_IsValidGameModuleName( const char *moduleName );

idCVar com_product_lang_ext( "com_product_lang_ext", "1", CVAR_INTEGER | CVAR_SYSTEM | CVAR_ARCHIVE, "Extension to use when creating language files." );
idCVar r_skipGlowOverlay( "r_skipGlowOverlay", "0", CVAR_ARCHIVE | CVAR_RENDERER, "skip glow overlays when non-zero" );
static idCVar r_softParticlesAutoMigrated( "r_softParticlesAutoMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for r_softParticles becoming automatic by preset tier" );
static idCVar r_borderlessDefaultMigrated( "r_borderlessDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for legacy bordered window defaults" );
static idCVar net_rateDefaultMigrated( "net_rateDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the legacy 25600 B/s network rate caps" );
static idCVar r_screenFractionPresetMigrated( "r_screenFractionPresetMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for render scales lowered by older performance presets" );
static idCVar ui_autoSwitchDefaultMigrated( "ui_autoSwitchDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the smart weapon switch default" );
static idCVar vr_weaponOffsetDefaultMigrated( "vr_weaponOffsetDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the VR weapon offsets that held weapons replaced" );
static idCVar vr_hudHeightDefaultMigrated( "vr_hudHeightDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the VR HUD height that moved below the line of sight" );
static idCVar vr_hudWidthDefaultMigrated( "vr_hudWidthDefaultMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for enlarging the VR floating HUD width" );
static idCVar s_audioDefaultsMigrated( "s_audioDefaultsMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "number of one-time audio default migrations already applied" );
static idCVar g_simpleItemsStylesMigrated( "g_simpleItemsStylesMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for g_simpleItems taking over g_mpFlatOpponentWeapons" );
static idCVar com_releaseDefaultsMigrated( "com_releaseDefaultsMigrated", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER, "number of one-time migrations of defaults retuned after 0.15.0 already applied" );

static void Common_MigrateLegacyConsoleAllowCVar( void ) {
	idCVar *legacyAllowConsole = cvarSystem->Find( "com_allowConsole" );
	if ( legacyAllowConsole == NULL || ( legacyAllowConsole->GetFlags() & CVAR_STATIC ) != 0 ) {
		return;
	}

	if ( idStr::Cmp( con_allowConsole.GetString(), "1" ) != 0 ) {
		return;
	}

	if ( idStr::Cmp( legacyAllowConsole->GetString(), con_allowConsole.GetString() ) == 0 ) {
		return;
	}

	common->Printf( "Migrating legacy console config: copying com_allowConsole to con_allowConsole (%s)\n", legacyAllowConsole->GetString() );
	con_allowConsole.SetString( legacyAllowConsole->GetString() );
}

static void Common_MigrateLinuxLegacyLowVRamTexturePreset( void ) {
#if defined( __linux__ )
	const int archivedVideoRam = com_videoRam.GetInteger();
	if ( archivedVideoRam >= 128 ) {
		return;
	}

	const bool legacyTextureCap =
		cvarSystem->GetCVarBool( "image_ignoreHighQuality" ) &&
		cvarSystem->GetCVarInteger( "image_downSize" ) != 0 &&
		cvarSystem->GetCVarInteger( "image_downSizeLimit" ) == 256;
	if ( !legacyTextureCap ) {
		return;
	}

	const int detectedVideoRam = Sys_GetVideoRam();
	if ( detectedVideoRam < 128 ) {
		return;
	}

	common->Printf(
		"Migrating legacy Linux VRAM config: replacing archived %dMB texture downsize preset with detected %dMB VRAM\n",
		archivedVideoRam,
		detectedVideoRam );
	com_videoRam.SetInteger( detectedVideoRam );
	cvarSystem->SetCVarInteger( "image_ignoreHighQuality", 0, CVAR_ARCHIVE );
	cvarSystem->SetCVarInteger( "image_downSize", 0, CVAR_ARCHIVE );
	cvarSystem->SetCVarInteger( "image_downSizeLimit", 0, CVAR_ARCHIVE );
	cvarSystem->SetCVarInteger( "image_downSizeSpecular", 0, CVAR_ARCHIVE );
	cvarSystem->SetCVarInteger( "image_downSizeBump", 0, CVAR_ARCHIVE );
#endif
}

/*
==================
Common_MigrateLegacySoftParticles

r_softParticles was an on/off setting that defaulted to on and had no menu
entry, and every config archives it. Its default is now -1, automatic: on from
the Performance preset up and off on Minimum, Low Power and Low. A saved 1
cannot be told from a deliberate one, so it moves to automatic once; a saved 0
stays off, and a 1 set afterwards stays on.
==================
*/
static void Common_MigrateLegacySoftParticles( void ) {
	if ( r_softParticlesAutoMigrated.GetBool() ) {
		return;
	}

	if ( cvarSystem->GetCVarInteger( "r_softParticles" ) == 1 ) {
		common->Printf( "Migrating legacy display config: r_softParticles 1 -> -1 (on from the Performance preset up)\n" );
		cvarSystem->SetCVarInteger( "r_softParticles", -1, CVAR_ARCHIVE );
	}

	r_softParticlesAutoMigrated.SetBool( true );
}

static void Common_MigrateLegacyBorderlessWindowDefault( void ) {
#if defined( _WIN32 )
	if ( r_borderlessDefaultMigrated.GetBool() ) {
		return;
	}

	if ( !cvarSystem->GetCVarBool( "r_borderless" ) ) {
		common->Printf( "Migrating legacy display config: enabling borderless windowed presentation\n" );
		cvarSystem->SetCVarBool( "r_borderless", true, CVAR_ARCHIVE );
	}

	r_borderlessDefaultMigrated.SetBool( true );
#endif
}

/*
==================
Common_MigrateLegacyNetworkRateCaps

net_serverMaxClientRate / net_clientMaxRate are archived, so raising their
defaults reaches new installs only.  Everyone who has ever run openQ4 keeps the
25600 B/s these shipped with, and that cap does not shed bytes - the channel's
token bucket refuses whole snapshots until the previous packet has been paid
for, so any snapshot over ~1280 bytes drags the update rate below the one the
server was asked for.  Measured on a listen server, a client being served ~2.9KB
snapshots got 2-3 a second instead of 20.

Only the exact legacy default is rewritten: anyone who deliberately chose a rate
did not type 25600, and their choice is left alone.  Once.
==================
*/
static void Common_MigrateLegacyNetworkRateCaps( void ) {
	if ( net_rateDefaultMigrated.GetBool() ) {
		return;
	}

	// Kept in step with the defaults in idAsyncNetwork; tools/tests/network_security.py
	// pins the pair so they cannot drift apart silently.
	static const int legacyNetworkRate = 25600;
	static const int modernNetworkRate = 128000;
	static const char * const rateCVars[] = { "net_serverMaxClientRate", "net_clientMaxRate" };
	for ( int i = 0; i < 2; i++ ) {
		if ( cvarSystem->GetCVarInteger( rateCVars[i] ) != legacyNetworkRate ) {
			continue;
		}
		common->Printf( "Migrating legacy network config: %s %d -> %d B/s\n",
						rateCVars[i], legacyNetworkRate, modernNetworkRate );
		cvarSystem->SetCVarInteger( rateCVars[i], modernNetworkRate, CVAR_ARCHIVE );
	}

	net_rateDefaultMigrated.SetBool( true );
}

/*
==================
Common_MigrateLegacyVRWeaponOffsets

The first VR builds placed the view weapon at the controller's aim with
archived offsets of -5 along it and -3 up. Weapons are now held by their own
grip and the offsets only fine-tune that hold, so the old defaults would push
every gun back out of the hand. Only that exact pair is reset, once.
==================
*/
static void Common_MigrateLegacyVRWeaponOffsets( void ) {
	if ( vr_weaponOffsetDefaultMigrated.GetBool() ) {
		return;
	}
	if ( cvarSystem->GetCVarFloat( "vr_weaponOffsetX" ) == -5.0f && cvarSystem->GetCVarFloat( "vr_weaponOffsetZ" ) == -3.0f ) {
		common->Printf( "Migrating legacy VR config: weapons are held by their own grip, vr_weaponOffsetX -5 and vr_weaponOffsetZ -3 -> 0\n" );
		cvarSystem->SetCVarFloat( "vr_weaponOffsetX", 0.0f, CVAR_ARCHIVE );
		cvarSystem->SetCVarFloat( "vr_weaponOffsetZ", 0.0f, CVAR_ARCHIVE );
	}
	vr_weaponOffsetDefaultMigrated.SetBool( true );
}

/*
==================
Common_MigrateLegacyVRHudHeight

The head-locked HUD used to hang 0.1 m below eye level, which left its
panels round the middle of the view, over whatever the player was aiming at.
It now hangs below the line of sight by default. Every archived setting is
saved, so a configuration still holding the old default moves to the new
one, once; any other height was chosen and stays.
==================
*/
static void Common_MigrateLegacyVRHudHeight( void ) {
	if ( vr_hudHeightDefaultMigrated.GetBool() ) {
		return;
	}
	if ( cvarSystem->GetCVarFloat( "vr_hudHeightOffset" ) == -0.1f ) {
		common->Printf( "Migrating legacy VR config: the HUD hangs below the line of sight, vr_hudHeightOffset -0.1 -> -0.3\n" );
		cvarSystem->SetCVarFloat( "vr_hudHeightOffset", -0.3f, CVAR_ARCHIVE );
	}
	vr_hudHeightDefaultMigrated.SetBool( true );
}

/*
==================
Common_MigrateLegacyVRHudWidth

The head-locked floating HUD quad used to be 1.2 m wide at 1.4 m (~46 deg),
which packed classic HUD panels toward the centre and made text hard to read.
Enlarge the default to 2.0 m (~71 deg) once for configs still holding 1.2;
any custom width stays.
==================
*/
static void Common_MigrateLegacyVRHudWidth( void ) {
	if ( vr_hudWidthDefaultMigrated.GetBool() ) {
		return;
	}
	if ( cvarSystem->GetCVarFloat( "vr_hudWidth" ) == 1.2f ) {
		common->Printf( "Migrating legacy VR config: enlarging floating HUD width, vr_hudWidth 1.2 -> 2.0\n" );
		cvarSystem->SetCVarFloat( "vr_hudWidth", 2.0f, CVAR_ARCHIVE );
	}
	vr_hudWidthDefaultMigrated.SetBool( true );
}

/*
==================
Common_MigratePresetRenderScale

Performance presets and their automatic detection used to lower r_screenFraction
(Performance 85%, Low 75%, Minimum 50%, and less on large displays). Presets no
longer touch the render scale, so a scale below native that came with a named
preset returns to 100% once. A custom configuration is left alone, as is any
scale set after this runs. Runs on the saved configuration before autoexec.cfg,
so a scale an autoexec sets is kept. Returns whether it changed a setting.
==================
*/
static bool Common_MigratePresetRenderScale( void ) {
	if ( r_screenFractionPresetMigrated.GetBool() ) {
		return false;
	}
	// An empty value is a configuration without a render scale (a dedicated server).
	const char *scale = cvarSystem->GetCVarString( "r_screenFraction" );
	const int screenFraction = ( scale != NULL && scale[0] != '\0' ) ? atoi( scale ) : 100;
	const char *preset = cvarSystem->GetCVarString( "com_performancePreset" );
	if ( screenFraction < 100 && preset != NULL && openq4::FindPerformancePreset( preset ) != NULL ) {
		common->Printf( "Migrating render scale set by the '%s' performance preset: r_screenFraction %d -> 100 (native)\n", preset, screenFraction );
		cvarSystem->SetCVarInteger( "r_screenFraction", 100, CVAR_ARCHIVE );
	}
	r_screenFractionPresetMigrated.SetBool( true );
	return true;
}

/*
==================
Common_MigrateLegacyAutoSwitchDefault

ui_autoSwitch was Quake 4's on/off switch and every profile archived its
default, 1, which now means "always switch". Smart switching (2) is the new
default, so the exact old default moves to it, once. 0 was a deliberate choice
and is left alone; so is anything set after this runs.
==================
*/
static void Common_MigrateLegacyAutoSwitchDefault( void ) {
	if ( ui_autoSwitchDefaultMigrated.GetBool() ) {
		return;
	}
	const char *autoSwitch = cvarSystem->GetCVarString( "ui_autoSwitch" );
	if ( autoSwitch != NULL && idStr::Cmp( autoSwitch, "1" ) == 0 ) {
		common->Printf( "Migrating legacy weapon switch config: ui_autoSwitch 1 -> 2 (smart)\n" );
		cvarSystem->SetCVarInteger( "ui_autoSwitch", 2, CVAR_ARCHIVE );
	}
	ui_autoSwitchDefaultMigrated.SetBool( true );
}

/*
==================
Common_MigrateLegacySimpleItems

0.15.0's g_simpleItems ran from 0 to 3, 3 being the colored pickups with the
upward sweep, and a separate g_mpFlatOpponentWeapons colored the weapons
opponents hold. g_simpleItems now holds both: 3 is the colored pickups with
the held weapons, 4 the swept pickups and 5 the swept pickups with the held
weapons. No code declares g_mpFlatOpponentWeapons any more, so a config that
still carries it predates the change: its pair moves to the matching style,
once. 0 and 1 have no held-weapon variant and stay. A style given on the
command line is already in the new numbering.
==================
*/
static void Common_MigrateLegacySimpleItems( void ) {
	if ( g_simpleItemsStylesMigrated.GetBool() ) {
		return;
	}
	const idCVar *legacyHeldWeapons = cvarSystem->Find( "g_mpFlatOpponentWeapons" );
	if ( legacyHeldWeapons != NULL && ( legacyHeldWeapons->GetFlags() & CVAR_STATIC ) == 0 &&
		!Common_HasStartupVariable( "g_simpleItems" ) ) {
		const int style = cvarSystem->GetCVarInteger( "g_simpleItems" );
		const bool heldWeapons = legacyHeldWeapons->GetBool();
		int migrated = style;
		if ( style == 3 ) {
			migrated = heldWeapons ? 5 : 4;
		} else if ( style == 2 && heldWeapons ) {
			migrated = 3;
		}
		if ( migrated != style ) {
			common->Printf( "Migrating legacy multiplayer item config: g_simpleItems %d with g_mpFlatOpponentWeapons %d -> g_simpleItems %d\n",
				style, heldWeapons ? 1 : 0, migrated );
			cvarSystem->SetCVarInteger( "g_simpleItems", migrated, CVAR_ARCHIVE );
		}
	}
	g_simpleItemsStylesMigrated.SetBool( true );
}

/*
==================
Common_MigrateLegacyAudioDefaults

Archived audio defaults that turned out wrong; changing a default reaches new
installs only. s_audioDefaultsMigrated counts the steps already applied, and
each step rewrites only the exact legacy value, once.

Step 1:
- s_numberOfSpeakers 6 asked OpenAL for 5.1 on every device, so Windows downmixed
  it on headphones and OpenAL Soft's automatic HRTF never engaged. The device
  layout (0) gives a 5.1 system the same 5.1, so 6 is moved to it. 2 is left
  alone: it was retail's default and may be a deliberate choice.
- s_radioChatterFraction 0.5 was a guess; Quake 4 1.4.2 ships 0.9.
- s_quadraticFalloff 1 was Doom 3's value; Quake 4 1.4.2 ships 0 (linear) and
  does not archive it.

Step 2:
- The minimum, lowpower and performance presets switched room reverb off. Every
  preset keeps it now, so a profile still on one of those presets with reverb
  off gets it back.

Step 3:
- s_openALHRTF 0 (auto) was the default, and OpenAL Soft turns HRTF on for any
  endpoint the system labels headphones, which many laptop and front-panel
  outputs are whatever is plugged in. Its built-in HRTF thins the bass of every
  positional sound, so HRTF is a choice now (default 1, off). An archived 0
  cannot be told from a deliberate Auto, so it moves to off once; Auto and On
  stay in the menu.
==================
*/
static const int OPENQ4_AUDIO_DEFAULTS_MIGRATION_STEPS = 3;

static void Common_MigrateLegacyAudioDefaults( void ) {
	const int applied = s_audioDefaultsMigrated.GetInteger();
	if ( applied >= OPENQ4_AUDIO_DEFAULTS_MIGRATION_STEPS ) {
		return;
	}
	if ( applied < 1 ) {
		if ( cvarSystem->GetCVarInteger( "s_numberOfSpeakers" ) == 6 ) {
			common->Printf( "Migrating legacy audio config: s_numberOfSpeakers 6 -> 0 (the output device's own layout)\n" );
			cvarSystem->SetCVarInteger( "s_numberOfSpeakers", 0, CVAR_ARCHIVE );
		}
		if ( cvarSystem->GetCVarFloat( "s_radioChatterFraction" ) == 0.5f ) {
			common->Printf( "Migrating legacy audio config: s_radioChatterFraction 0.5 -> 0.9\n" );
			cvarSystem->SetCVarFloat( "s_radioChatterFraction", 0.9f, CVAR_ARCHIVE );
		}
		if ( cvarSystem->GetCVarBool( "s_quadraticFalloff" ) ) {
			common->Printf( "Migrating legacy audio config: s_quadraticFalloff 1 -> 0 (linear, as retail)\n" );
			cvarSystem->SetCVarBool( "s_quadraticFalloff", false );
		}
	}
	if ( applied < 2 && !cvarSystem->GetCVarBool( "s_useEAXReverb" ) ) {
		static const char * const reverblessPresets[] = { "minimum", "lowpower", "performance" };
		for ( int i = 0; i < 3; i++ ) {
			if ( idStr::Icmp( com_performancePreset.GetString(), reverblessPresets[i] ) == 0 ) {
				common->Printf( "Migrating legacy audio config: the %s preset keeps room reverb now, s_useEAXReverb 0 -> 1\n", reverblessPresets[i] );
				cvarSystem->SetCVarBool( "s_useEAXReverb", true, CVAR_ARCHIVE );
				break;
			}
		}
	}
	if ( applied < 3 && cvarSystem->GetCVarInteger( "s_openALHRTF" ) == 0 ) {
		common->Printf( "Migrating legacy audio config: s_openALHRTF 0 -> 1 (headphone HRTF is off unless chosen; Settings > Audio turns it on)\n" );
		cvarSystem->SetCVarInteger( "s_openALHRTF", 1, CVAR_ARCHIVE );
	}
	s_audioDefaultsMigrated.SetInteger( OPENQ4_AUDIO_DEFAULTS_MIGRATION_STEPS );
}

/*
==================
Common_MigrateLegacyReleaseDefaults

Archived defaults retuned after 0.15.0; a changed default reaches new installs
only. com_releaseDefaultsMigrated counts the steps already applied, and each
step rewrites only the exact 0.15.0 value, once.

Step 1:
- Volumetric lighting was retuned as a set (r_volumetricIntensity 12 -> 24,
  r_volumetricAnisotropy 0.35 -> 0.52, r_volumetricSunIntensity 0.08 -> 0.24,
  r_froxelVolumetricDensity 0.00012 -> 0.00006). The four move together and
  only while all four hold the 0.15.0 values: one changed value means the set
  was tuned by hand.
- com_levelLoadPreloadMaxEntries 64, 0.15.0's default and maximum, -> 512.
==================
*/
static const int OPENQ4_RELEASE_DEFAULTS_MIGRATION_STEPS = 1;

static void Common_MigrateLegacyReleaseDefaults( void ) {
	const int applied = com_releaseDefaultsMigrated.GetInteger();
	if ( applied >= OPENQ4_RELEASE_DEFAULTS_MIGRATION_STEPS ) {
		return;
	}
	if ( applied < 1 ) {
		if ( cvarSystem->GetCVarFloat( "r_volumetricIntensity" ) == 12.0f
				&& cvarSystem->GetCVarFloat( "r_volumetricAnisotropy" ) == 0.35f
				&& cvarSystem->GetCVarFloat( "r_volumetricSunIntensity" ) == 0.08f
				&& cvarSystem->GetCVarFloat( "r_froxelVolumetricDensity" ) == 0.00012f ) {
			common->Printf( "Migrating legacy volumetric lighting config to the retuned set: r_volumetricIntensity 24, r_volumetricAnisotropy 0.52, r_volumetricSunIntensity 0.24, r_froxelVolumetricDensity 0.00006\n" );
			cvarSystem->SetCVarString( "r_volumetricIntensity", "24.0", CVAR_ARCHIVE );
			cvarSystem->SetCVarString( "r_volumetricAnisotropy", "0.52", CVAR_ARCHIVE );
			cvarSystem->SetCVarString( "r_volumetricSunIntensity", "0.24", CVAR_ARCHIVE );
			cvarSystem->SetCVarString( "r_froxelVolumetricDensity", "0.00006", CVAR_ARCHIVE );
		}
		if ( cvarSystem->GetCVarInteger( "com_levelLoadPreloadMaxEntries" ) == 64 ) {
			common->Printf( "Migrating legacy level-load config: com_levelLoadPreloadMaxEntries 64 -> 512\n" );
			cvarSystem->SetCVarInteger( "com_levelLoadPreloadMaxEntries", 512, CVAR_ARCHIVE );
		}
	}
	com_releaseDefaultsMigrated.SetInteger( OPENQ4_RELEASE_DEFAULTS_MIGRATION_STEPS );
}

static int commonLastPresentationCap = -1;
static double commonNextPresentationFrameClock = 0.0;
static bool commonNextPresentationFrameValid = false;
static double commonPresentationFrameStartClock = 0.0;

// How late each throttled wake came against its target, the limiter's own
// precision apart from the work a frame does (framePacingSnapshot, HF-07).
static const int COMMON_THROTTLE_LATENESS_HISTORY = 2048;
static float commonThrottleLatenessMsec[ COMMON_THROTTLE_LATENESS_HISTORY ];
static int commonThrottleLatenessCount = 0;
static int commonThrottleLatenessNext = 0;
// Time the waits since framePacingReset spent busy-waiting, the limiter's CPU cost.
static double commonThrottleSpinMsec = 0.0;
static int commonThrottleSpinWaits = 0;

// How late the precise wait's recent sleeps woke; the spin covers their 95th
// percentile (PresentationPacing.h).
static openq4::LimiterOversleepWindow commonLimiterOversleep;

static void Common_ResetPresentationThrottle( void ) {
	commonNextPresentationFrameClock = 0.0;
	commonNextPresentationFrameValid = false;
}

static double Common_GetPresentationClockNow( void ) {
	return Sys_GetClockTicks();
}

static double Common_GetPresentationClockUnitsPerSecond( void ) {
	return Sys_ClockTicksPerSecond();
}

#if defined( USE_SDL3 )
bool Sys_SDL_IsGameWindowShown( void );
#endif

// Whether the game window shows anything. Hidden windows (r_hiddenWindow, the
// light-grid bake) and minimized ones do not, on any platform.
static bool Common_IsGameWindowShown( void ) {
#if defined( USE_SDL3 )
	return Sys_SDL_IsGameWindowShown();
#elif defined( _WIN32 )
	// Win32 IsWindowVisible() reports TRUE for minimized windows
	return Sys_IsWindowVisible();
#else
	return true;
#endif
}

static idCVar com_hiddenWindowCap( "com_hiddenWindowCap", "1", CVAR_SYSTEM | CVAR_BOOL, "1 = a hidden or minimized window presents at 60 Hz at most, whatever com_maxfps says; 0 = it follows com_maxfps, for headless frame-time measurements that need the GPU kept busy" );

static int Common_GetRequestedPresentationCap( void ) {
	// a headset session paces every frame through xrWaitFrame
	if ( vrSystem != NULL && vrSystem->IsPacing() ) {
		return 0;
	}
	// openQ4 MP-22: a multi-view timedemo measures frames as fast as they come
	if ( idAsyncNetwork::multiViewDemo.IsTimeDemo() ) {
		return 0;
	}

	// A window that shows nothing never presents faster than 60 Hz, uncapped
	// included, so a hidden or minimized client does not spin (HF-07).
	// com_hiddenWindowCap 0 lifts that for a headless measurement: under the cap
	// a GPU with time to spare lowers its clock, an integrated one by a lot, and
	// every pass then times longer the less work the frame holds (FPS-10).
	return openq4::PresentationCapForWindow( com_maxfps.GetInteger(), Common_IsGameWindowShown() || !com_hiddenWindowCap.GetBool() );
}

// Whether the limiter waits on the high-resolution timer (PresentationPacing.h).
// com_preciseFrameWait 0 restores whole-millisecond sleeps and a fixed spin.
static bool Common_UsePreciseFrameWait( void ) {
#if defined( USE_SDL3 )
	return com_preciseFrameWait.GetBool();
#else
	return false;
#endif
}

// SDL_DelayNS sleeps on a high-resolution waitable timer on Windows and on
// nanosleep elsewhere, so a sleep can end within a fraction of a millisecond.
static void Common_PreciseSleep( double msec ) {
#if defined( USE_SDL3 )
	SDL_DelayNS( static_cast<Uint64>( msec * 1000000.0 ) );
#else
	Sys_Sleep( Max( 1, static_cast<int>( idMath::Floor( static_cast<float>( msec ) ) ) ) );
#endif
}

/*
=================
openQ4_PrintPresentationThrottleStats

The limiter's wake lateness since the last framePacingReset: a frame that
had to wait wakes this long after its target. Frames that arrive already
late (the work took longer than the cap) never wait and are not counted.
=================
*/
void openQ4_PrintPresentationThrottleStats( const char *reason ) {
	const int count = commonThrottleLatenessCount;
	if ( count <= 0 ) {
		common->Printf( "Presentation throttle%s: no waits\n", reason );
		return;
	}
	idList<float> sorted;
	sorted.SetNum( count );
	for ( int i = 0; i < count; i++ ) {
		sorted[ i ] = commonThrottleLatenessMsec[ i ];
	}
	std::sort( sorted.Ptr(), sorted.Ptr() + count );
	const auto at = [&]( float fraction ) { return sorted[ Min( count - 1, static_cast<int>( fraction * ( count - 1 ) + 0.5f ) ) ]; };
	common->Printf( "Presentation throttle%s: waits=%d late p50=%.3f p95=%.3f p99=%.3f max=%.3f ms, spin mean=%.3f ms\n",
		reason, count, at( 0.5f ), at( 0.95f ), at( 0.99f ), sorted[ count - 1 ],
		commonThrottleSpinWaits > 0 ? commonThrottleSpinMsec / commonThrottleSpinWaits : 0.0 );
}

void openQ4_ResetPresentationThrottleStats( void ) {
	commonThrottleLatenessCount = 0;
	commonThrottleLatenessNext = 0;
	commonThrottleSpinMsec = 0.0;
	commonThrottleSpinWaits = 0;
}

/*
=================
Common_RecordFrameInputToSwap

How long after its input each frame reached the screen's swap chain (HF-08):
from the first late-look sample of the draw, and from the press behind a drawn
latency flash, to the backend's successful swap or present. The main thread
records the frame at retirement, including an asynchronous backend. A sensor's
click-to-photon reading minus pressToSwap leaves the GPU, compositor and display.
Input older than a quarter second was taken outside an ordinary frame (a load) and is
dropped rather than counted.
=================
*/

static const int COMMON_INPUT_TO_SWAP_HISTORY = 2048;

struct commonInputToSwapRing_t {
	float	msec[ COMMON_INPUT_TO_SWAP_HISTORY ];
	int		count;
	int		next;
};

static commonInputToSwapRing_t commonLookSampleToSwap;
static commonInputToSwapRing_t commonFlashPressToSwap;
static double commonInputToSwapResetClock = 0.0;

static void Common_AddInputToSwap( commonInputToSwapRing_t &ring, double inputClock, double swapClock, double clockUnitsPerSecond ) {
	if ( inputClock <= 0.0 || swapClock < inputClock ) {
		return;
	}
	const double msec = ( ( swapClock - inputClock ) * 1000.0 ) / clockUnitsPerSecond;
	if ( msec > 250.0 ) {
		return;
	}
	ring.msec[ ring.next ] = static_cast<float>( msec );
	ring.next = ( ring.next + 1 ) % COMMON_INPUT_TO_SWAP_HISTORY;
	ring.count = Min( ring.count + 1, COMMON_INPUT_TO_SWAP_HISTORY );
}

void Common_RecordFrameInputToSwap( double lookSampleClock, double flashPressClock, double swapClock ) {
	const double clockUnitsPerSecond = Common_GetPresentationClockUnitsPerSecond();
	if ( clockUnitsPerSecond <= 0.0 ) {
		return;
	}
	if ( lookSampleClock >= commonInputToSwapResetClock ) {
		Common_AddInputToSwap( commonLookSampleToSwap, lookSampleClock, swapClock, clockUnitsPerSecond );
	}
	if ( flashPressClock >= commonInputToSwapResetClock ) {
		Common_AddInputToSwap( commonFlashPressToSwap, flashPressClock, swapClock, clockUnitsPerSecond );
	}
}

static idStr Common_InputToSwapPercentiles( const commonInputToSwapRing_t &ring ) {
	const int count = ring.count;
	if ( count <= 0 ) {
		return "none";
	}
	idList<float> sorted;
	sorted.SetNum( count );
	for ( int i = 0; i < count; i++ ) {
		sorted[ i ] = ring.msec[ i ];
	}
	std::sort( sorted.Ptr(), sorted.Ptr() + count );
	const auto at = [&]( float fraction ) { return sorted[ Min( count - 1, static_cast<int>( fraction * ( count - 1 ) + 0.5f ) ) ]; };
	return va( "p50=%.3f p95=%.3f p99=%.3f max=%.3f ms", at( 0.5f ), at( 0.95f ), at( 0.99f ), sorted[ count - 1 ] );
}

void openQ4_PrintPresentationLatencyStats( const char *reason ) {
	common->Printf( "Presentation latency%s: lookSamples=%d sampleToSwap %s; flashes=%d pressToSwap %s\n",
		reason, commonLookSampleToSwap.count, Common_InputToSwapPercentiles( commonLookSampleToSwap ).c_str(),
		commonFlashPressToSwap.count, Common_InputToSwapPercentiles( commonFlashPressToSwap ).c_str() );
}

void openQ4_ResetPresentationLatencyStats( void ) {
	// A threaded frame handed off before this reset may retire afterwards.
	commonInputToSwapResetClock = Common_GetPresentationClockNow();
	commonLookSampleToSwap.count = commonLookSampleToSwap.next = 0;
	commonFlashPressToSwap.count = commonFlashPressToSwap.next = 0;
}

/*
=================
openQ4_GetPresentationThrottleLatenessP95

The com_showFramePacing overlay's view of the same lateness: p95 over the
recent waits, sorted at most four times a second, 0 with no waits.
=================
*/
float openQ4_GetPresentationThrottleLatenessP95( void ) {
	static int lastSortMsec = 0;
	static float latenessP95 = 0.0f;
	const int nowMsec = Sys_Milliseconds();
	if ( lastSortMsec != 0 && nowMsec - lastSortMsec >= 0 && nowMsec - lastSortMsec < 250 ) {
		return latenessP95;
	}
	lastSortMsec = nowMsec != 0 ? nowMsec : 1;
	const int count = commonThrottleLatenessCount;
	if ( count <= 0 ) {
		latenessP95 = 0.0f;
		return latenessP95;
	}
	static float sorted[ COMMON_THROTTLE_LATENESS_HISTORY ];
	memcpy( sorted, commonThrottleLatenessMsec, count * sizeof( sorted[ 0 ] ) );
	std::sort( sorted, sorted + count );
	latenessP95 = sorted[ Min( count - 1, static_cast<int>( 0.95f * ( count - 1 ) + 0.5f ) ) ];
	return latenessP95;
}

int openQ4_GetRequestedPresentationCap( void ) {
	return Common_GetRequestedPresentationCap();
}

float openQ4_GetDisplayRefreshHz( void ) {
#if defined( USE_SDL3 )
	return Sys_SDL_GetWindowRefreshHz();
#else
	return 0.0f;
#endif
}

static void Common_ThrottlePresentationFrame( void ) {
	const int cap = Common_GetRequestedPresentationCap();

	if ( cap <= 0 ) {
		commonLastPresentationCap = cap;
		Common_ResetPresentationThrottle();
		return;
	}

	const double clockUnitsPerSecond = Common_GetPresentationClockUnitsPerSecond();
	if ( clockUnitsPerSecond <= 0.0 ) {
		commonLastPresentationCap = cap;
		Common_ResetPresentationThrottle();
		return;
	}

	const double nowClock = Common_GetPresentationClockNow();
	const double frameClockUnits = clockUnitsPerSecond / static_cast<double>( cap );
	const double frameMsec = 1000.0 / static_cast<double>( cap );
	if ( cap != commonLastPresentationCap || !commonNextPresentationFrameValid ) {
		commonLastPresentationCap = cap;
		commonNextPresentationFrameClock = nowClock + frameClockUnits;
		commonNextPresentationFrameValid = true;
		return;
	}

	// A long hitch or debugger break should restart pacing from "now" instead of sleeping forever.
	if ( nowClock > commonNextPresentationFrameClock + frameClockUnits * 4.0
		|| nowClock + frameClockUnits * 4.0 < commonNextPresentationFrameClock ) {
		commonNextPresentationFrameClock = nowClock;
	}

	// Sleep away the bulk of the frame period, then use the high-resolution counter
	// for the last slice so low frame caps don't pick up an extra scheduler quantum.
	// The slice covers how late a sleep wakes: as measured for the high-resolution
	// timer, a fixed eighth of the frame for millisecond sleeps.
	const bool preciseWait = Common_UsePreciseFrameWait();
	const double sleepSlackMsec = preciseWait
		? openq4::LimiterSpinMsec( commonLimiterOversleep )
		: openq4::LegacyLimiterSpinMsec( frameMsec );

	// Never wait longer than a few frame periods here however the clock behaves. The
	// tail of this loop is a deliberate busy-spin for sub-millisecond precision, so a
	// counter that stalls or runs backwards would otherwise wedge the process with no
	// way out.
	const double waitDeadlineClock = Common_GetPresentationClockNow() + frameClockUnits * 4.0;
	// Only a frame that arrives before its target waits. One whose work overran
	// the period is late already, which says nothing about the limiter's own
	// precision, so it is not counted as a late wake.
	bool waited = false;
	double spinStartClock = -1.0;
	while ( true ) {
		const double spinNowClock = Common_GetPresentationClockNow();
		const double remainingClockUnits = commonNextPresentationFrameClock - spinNowClock;
		if ( remainingClockUnits <= 0.0 ) {
			if ( waited ) {
				commonThrottleLatenessMsec[ commonThrottleLatenessNext ] =
					static_cast<float>( ( -remainingClockUnits * 1000.0 ) / clockUnitsPerSecond );
				commonThrottleLatenessNext = ( commonThrottleLatenessNext + 1 ) % COMMON_THROTTLE_LATENESS_HISTORY;
				commonThrottleLatenessCount = Min( commonThrottleLatenessCount + 1, COMMON_THROTTLE_LATENESS_HISTORY );
				if ( spinStartClock >= 0.0 ) {
					commonThrottleSpinMsec += ( ( spinNowClock - spinStartClock ) * 1000.0 ) / clockUnitsPerSecond;
				}
				++commonThrottleSpinWaits;
			}
			break;
		}
		waited = true;

		if ( spinNowClock >= waitDeadlineClock ) {
			// The clock is not behaving; drop the backlog and resynchronise next frame
			// rather than spinning against a target we can never reach.
			Common_ResetPresentationThrottle();
			commonLastPresentationCap = cap;
			return;
		}

		const double remainingMsec = ( remainingClockUnits * 1000.0 ) / clockUnitsPerSecond;
		if ( remainingMsec <= sleepSlackMsec ) {
			if ( spinStartClock < 0.0 ) {
				spinStartClock = spinNowClock;
			}
			continue;
		}

		if ( preciseWait ) {
			const double sleepMsec = remainingMsec - sleepSlackMsec;
			Common_PreciseSleep( sleepMsec );
			const double sleptMsec = ( ( Common_GetPresentationClockNow() - spinNowClock ) * 1000.0 ) / clockUnitsPerSecond;
			commonLimiterOversleep.Add( sleptMsec - sleepMsec );
		} else {
			const int sleepMsec = Max( 1, static_cast<int>( idMath::Floor( static_cast<float>( remainingMsec - sleepSlackMsec ) ) ) );
			Sys_Sleep( sleepMsec );
		}
	}

	commonNextPresentationFrameClock += frameClockUnits;
}

static void Common_BeginPresentationFrame( bool throttle ) {
    static std::uint64_t nativeInputPresentation = 0;
    if (nativeInputPresentation != UINT64_MAX) ++nativeInputPresentation;
    NativeInput_BeginFrame(nativeInputPresentation);
	if ( idAsyncNetwork::serverDedicated.GetInteger() == 1 || !throttle ) {
		Common_ResetPresentationThrottle();
	} else {
		Common_ThrottlePresentationFrame();
	}

	com_frameRealTime = Sys_Milliseconds();
	commonPresentationFrameStartClock = Common_GetPresentationClockNow();
}

void openQ4_BeginPresentationFrame( void ) {
	Common_BeginPresentationFrame( true );
}

void openQ4_BeginPacedPresentationFrame( void ) {
	// The loading-frame pacer already decided this frame is due; the limiter
	// keeping its own schedule on top would sleep the load away.
	Common_BeginPresentationFrame( false );
}

double openQ4_GetPresentationFrameStartMsec( void ) {
	const double clockUnitsPerSecond = Common_GetPresentationClockUnitsPerSecond();
	if ( commonPresentationFrameStartClock <= 0.0 || clockUnitsPerSecond <= 0.0 ) {
		return 0.0;
	}
	return ( commonPresentationFrameStartClock * 1000.0 ) / clockUnitsPerSecond;
}

// While the single-player loading-screen continue gate is waiting for input, the
// mouse is neither captured nor routed to a menu GUI, so the platform backends
// would normally discard button events. This flag tells them to queue buttons
// as key events so a click can dismiss the gate.
static bool commonLoadingContinueInputActive = false;

#if defined( __APPLE__ ) && TARGET_OS_IPHONE
// Optional shell callback: invoked when the engine enters or leaves the
// post-load "press any key to continue" gate so a UIKit loading overlay can
// dismiss itself cleanly.
extern "C" __attribute__((weak)) void OpenQ4_Apple_OnLoadingContinueActive( bool active );
#endif

void openQ4_SetLoadingContinueInputActive( bool active ) {
#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	if ( OpenQ4_Apple_OnLoadingContinueActive != NULL ) {
		OpenQ4_Apple_OnLoadingContinueActive( active );
	}
#endif
	commonLoadingContinueInputActive = active;
}

bool openQ4_AcceptingLoadingContinueInput( void ) {
	return commonLoadingContinueInputActive;
}

// com_speeds times
int				time_gameFrame;
int				time_gameDraw;
int				time_frontend;			// renderSystem frontend time
int				time_backend;			// renderSystem backend time

int				com_frameTime;			// simulation time for the current frame in milliseconds
int				com_frameRealTime;		// presentation time for the current frame in milliseconds
int				com_frameNumber;		// variable frame number
volatile int	com_ticNumber;			// 60 hz tics
int				com_editors;			// currently opened editor(s)
bool			com_editorActive;		//  true if an editor has focus

/*
==================
openQ4_GetActiveToolFlags
==================
*/
int openQ4_GetActiveToolFlags( int flags ) {
	if ( flags == EDITOR_ALL ) {
		return com_editors;
	}

	return com_editors & flags;
}

/*
==================
openQ4_IsAnyToolActive
==================
*/
bool openQ4_IsAnyToolActive( void ) {
	return com_editorActive || LevelEditor_UIIsActive() || openQ4_GetActiveToolFlags( EDITOR_ALL ) != 0;
}

/*
==================
openQ4_ToolPrint
==================
*/
void openQ4_ToolPrint( const char *text ) {
	bool toolPrinted = false;

	if ( text == NULL || text[0] == '\0' ) {
		return;
	}

#ifdef ID_ALLOW_TOOLS
	if ( openQ4_GetActiveToolFlags( EDITOR_DECL ) != 0 ) {
		toolPrinted = DeclBrowserPrint( text ) || toolPrinted;
	}

	if ( openQ4_GetActiveToolFlags( EDITOR_DEBUGGER ) != 0 ) {
		DebuggerServerPrint( text );
		toolPrinted = true;
	}

	if ( openQ4_GetActiveToolFlags( EDITOR_RADIANT ) != 0 ) {
		RadiantPrint( text );
		toolPrinted = true;
	}

	if ( openQ4_GetActiveToolFlags( EDITOR_MATERIAL ) != 0 ) {
		MaterialEditorPrintConsole( text );
		toolPrinted = true;
	}
#endif

	if ( !toolPrinted ) {
		common->Printf( "%s", text );
	}
}

/*
==================
openQ4_ShouldCacheEntityDefMedia
==================
*/
bool openQ4_ShouldCacheEntityDefMedia( bool noCaching ) {
	return !noCaching && openQ4_GetActiveToolFlags( OPENQ4_ENTITYDEF_MEDIA_CACHE_TOOL_MASK ) == 0;
}

#ifdef _WIN32
HWND			com_hwndMsg = NULL;
bool			com_outputMsg = false;
unsigned int	com_msgID = -1;
#endif

#ifdef __DOOM_DLL__
idGame *		game = NULL;
idGameEdit *	gameEdit = NULL;
#endif

class rvBSEManagerDisabled : public rvBSEManager {
public:
	virtual bool				Init( void ) { return true; }
	virtual bool				Shutdown( void ) {
		for ( int i = 0; i < traceModels.Num(); ++i ) {
			delete traceModels[i];
		}
		traceModels.Clear();
		return true;
	}

	virtual bool				PlayEffect( class rvRenderEffectLocal *def, float time ) { return false; }
	virtual bool				ServiceEffect( class rvRenderEffectLocal *def, float ownerTime, float presentationTime ) { return false; }
	virtual idRenderModel *		RenderEffect( class rvRenderEffectLocal *def, const struct viewDef_s *view ) { return NULL; }
	virtual void				StopEffect( rvRenderEffectLocal *def ) { }
	virtual bool				IsEffectStopped( const rvRenderEffectLocal *def ) const { return false; }
	virtual void				SetEffectStopped( rvRenderEffectLocal *def, bool stopped ) { }
	virtual void				FreeEffect( rvRenderEffectLocal *def ) { }
	virtual float				EffectDuration( const rvRenderEffectLocal *def ) { return 0.0f; }

	virtual bool				CheckDefForSound( const renderEffect_t *def ) { return false; }

	virtual void				BeginLevelLoad( void ) { }
	virtual void				EndLevelLoad( void ) { }

	virtual void				StartFrame( void ) { }
	virtual void				EndFrame( void ) { }
	virtual bool				Filtered( const char *name, effectCategory_t category ) { return true; }

	virtual void				UpdateRateTimes( void ) { }
	virtual bool				CanPlayRateLimited( effectCategory_t category ) { return false; }

	virtual int					AddTraceModel( idTraceModel *model ) {
		traceModels.Append( model );
		return traceModels.Num() - 1;
	}

	virtual idTraceModel *		GetTraceModel( int index ) {
		if ( index < 0 || index >= traceModels.Num() ) {
			return NULL;
		}
		return traceModels[index];
	}

	virtual void				FreeTraceModel( int index ) {
		if ( index < 0 || index >= traceModels.Num() ) {
			return;
		}
		delete traceModels[index];
		traceModels[index] = NULL;
	}

	virtual int					DemoParticleLayout( const rvDeclEffect *, const renderEffect_t *, float, int *, int ) {
		return -1;
	}

private:
	idList<idTraceModel *>		traceModels;
};

static rvBSEManagerDisabled	bseDisabledLocal;
rvBSEManager *	bse = &bseDisabledLocal;
rvDeclEffectEdit *declEffectEdit = NULL;
BSE_AllocDeclEffect_t bseAllocDeclEffect = NULL;

// writes si_version to the config file - in a kinda obfuscated way
//#define ID_WRITE_VERSION

static const char *Common_GetNonEmptyEnv( const char *name ) {
	const char *value = getenv( name );
	return ( value != NULL && value[0] != '\0' ) ? value : NULL;
}

static bool Common_IsEnvFlagFalse( const char *value ) {
	return value != NULL &&
		( idStr::Icmp( value, "0" ) == 0 ||
		  idStr::Icmp( value, "false" ) == 0 ||
		  idStr::Icmp( value, "no" ) == 0 ||
		  idStr::Icmp( value, "off" ) == 0 );
}

static bool Common_IsEnvFlagTrue( const char *value ) {
	return value != NULL &&
		( idStr::Icmp( value, "1" ) == 0 ||
		  idStr::Icmp( value, "true" ) == 0 ||
		  idStr::Icmp( value, "yes" ) == 0 ||
		  idStr::Icmp( value, "on" ) == 0 ||
		  idStr::Icmp( value, "steamdeck" ) == 0 );
}

#if defined( __linux__ )
static bool Common_FileContainsAnyToken( const char *path, const char **tokens, int numTokens ) {
	FILE *file = fopen( path, "r" );
	if ( file == NULL ) {
		return false;
	}

	char buffer[512];
	while ( fgets( buffer, sizeof( buffer ), file ) != NULL ) {
		idStr line = buffer;
		for ( int i = 0; i < numTokens; ++i ) {
			if ( tokens[i] != NULL && line.Find( tokens[i], false ) >= 0 ) {
				fclose( file );
				return true;
			}
		}
	}

	fclose( file );
	return false;
}
#endif

static bool Common_HasSteamDeckHostSignal( void ) {
	const char *explicitSignals[] = {
		"OPENQ4_STEAMDECK",
		"OPENQ4_AUTODETECT_STEAMDECK",
		"SteamDeck",
		"STEAM_DECK",
		"STEAMDECK",
		"steamdeck",
		"SteamOS",
		"STEAMOS",
		"steamos"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( explicitSignals ) / sizeof( explicitSignals[0] ) ); ++i ) {
		const char *value = Common_GetNonEmptyEnv( explicitSignals[i] );
		if ( Common_IsEnvFlagFalse( value ) ) {
			return false;
		}
		if ( Common_IsEnvFlagTrue( value ) ) {
			return true;
		}
	}

#if defined( __linux__ )
	const char *dmiTokens[] = {
		"steam deck",
		"jupiter",
		"galileo"
	};
	if ( Common_FileContainsAnyToken( "/sys/devices/virtual/dmi/id/product_name", dmiTokens, static_cast<int>( sizeof( dmiTokens ) / sizeof( dmiTokens[0] ) ) ) ||
		 Common_FileContainsAnyToken( "/sys/devices/virtual/dmi/id/board_name", dmiTokens, static_cast<int>( sizeof( dmiTokens ) / sizeof( dmiTokens[0] ) ) ) ) {
		return true;
	}

	const char *steamOsTokens[] = {
		"ID=steamos",
		"ID_LIKE=steamos",
		"VARIANT_ID=steamdeck",
		"SteamOS"
	};
	if ( Common_FileContainsAnyToken( "/etc/os-release", steamOsTokens, static_cast<int>( sizeof( steamOsTokens ) / sizeof( steamOsTokens[0] ) ) ) ||
		 Common_FileContainsAnyToken( "/run/host/os-release", steamOsTokens, static_cast<int>( sizeof( steamOsTokens ) / sizeof( steamOsTokens[0] ) ) ) ) {
		return true;
	}
#endif

	return false;
}

// openQ4: Steam's Big Picture mode (SteamTenfoot) means a television across the
// room, the Couch viewing profile of ui-visual-design.md section 13.2.
// OPENQ4_COUCH forces the answer either way.
static bool Common_HasCouchHostSignal( void ) {
	const char *explicitSignals[] = {
		"OPENQ4_COUCH",
		"OPENQ4_AUTODETECT_COUCH",
		"SteamTenfoot"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( explicitSignals ) / sizeof( explicitSignals[0] ) ); ++i ) {
		const char *value = Common_GetNonEmptyEnv( explicitSignals[i] );
		if ( Common_IsEnvFlagFalse( value ) ) {
			return false;
		}
		if ( Common_IsEnvFlagTrue( value ) ) {
			return true;
		}
	}
	return false;
}

static bool Common_HasRaspberryPiHostSignal( void ) {
	const char *explicitSignals[] = {
		"OPENQ4_RASPBERRYPI",
		"OPENQ4_RPI",
		"OPENQ4_AUTODETECT_RASPBERRYPI",
		"RaspberryPi",
		"RASPBERRY_PI",
		"raspberrypi"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( explicitSignals ) / sizeof( explicitSignals[0] ) ); ++i ) {
		const char *value = Common_GetNonEmptyEnv( explicitSignals[i] );
		if ( Common_IsEnvFlagFalse( value ) ) {
			return false;
		}
		if ( Common_IsEnvFlagTrue( value ) ) {
			return true;
		}
	}

#if defined( __linux__ )
	const char *piTokens[] = {
		"raspberry pi"
	};
	if ( Common_FileContainsAnyToken( "/proc/device-tree/model", piTokens, static_cast<int>( sizeof( piTokens ) / sizeof( piTokens[0] ) ) ) ||
		 Common_FileContainsAnyToken( "/sys/firmware/devicetree/base/model", piTokens, static_cast<int>( sizeof( piTokens ) / sizeof( piTokens[0] ) ) ) ||
		 Common_FileContainsAnyToken( "/proc/cpuinfo", piTokens, static_cast<int>( sizeof( piTokens ) / sizeof( piTokens[0] ) ) ) ) {
		return true;
	}
#endif

	return false;
}

static bool Common_HasExplicitLowPowerHostSignal( void ) {
	const char *explicitSignals[] = {
		"OPENQ4_LOWPOWER",
		"OPENQ4_LOW_POWER",
		"OPENQ4_AUTODETECT_LOWPOWER"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( explicitSignals ) / sizeof( explicitSignals[0] ) ); ++i ) {
		const char *value = Common_GetNonEmptyEnv( explicitSignals[i] );
		if ( Common_IsEnvFlagFalse( value ) ) {
			return false;
		}
		if ( Common_IsEnvFlagTrue( value ) ) {
			return true;
		}
	}
	return false;
}

static bool Common_HostCpuIsArm64( void ) {
#if defined( __aarch64__ ) || defined( _M_ARM64 ) || defined( __arm64__ )
	return true;
#else
	return false;
#endif
}

class idCommonLocal : public idCommon {
public:
								idCommonLocal( void );

	virtual void				Init( int argc, const char **argv, const char *cmdline );
	virtual void				Shutdown( void );
	virtual void				Quit( void );
	virtual bool				IsInitialized( void ) const;
	virtual void				Frame( void );
	virtual void				GUIFrame( bool execCmd, bool network );
	virtual void				Async( void );
	virtual void				StartupVariable( const char *match, bool once );
	virtual int					GetUserCmdHz( void ) const;
	virtual int					GetUserCmdMSec( void ) const;
	virtual void				SetGameTimeScale( float scale );
	virtual float				GetGameTimeScale( void ) const;
	virtual int					GetUserCmdTime( int ticNumber ) const;
	virtual int					GetUserCmdDeltaMsec( int ticNumber ) const;
	virtual int					GetFrameTime( void ) const;
	virtual bool				IsRenderableGameFrame( void ) const;
	virtual void				SetRenderableGameFrame( bool in );
	virtual const char *		GetErrorMessage( void ) const;
	virtual void				InitTool( const int tool, const idDict *dict );
	virtual bool				IsToolActive( void ) const;
	virtual rvISourceControl *	GetSourceControl( void );
	virtual void				ActivateTool( bool active );
	virtual void				WriteConfigToFile( const char *filename );
	bool					WriteConfigToFileChecked( const char *filename, bool coordinatorOwnsLock, std::string& error );
	virtual void				WriteFlaggedCVarsToFile( const char *filename, int flags, const char *setCmd );
	virtual void				ModViewThink( void );
	virtual void				RunAlwaysThinkGUIs( int time );
	virtual void				DebuggerCheckBreakpoint( idInterpreter *interpreter, idProgram *program, int instructionPointer );
	virtual bool				DoingDeclValidation( void );
	virtual void				SetCrashReportAutoSendString( const char *psString );
	virtual void				LoadToolsDLL( void );
	virtual void				UnloadToolsDLL( void );
	virtual void				BeginRedirect( char *buffer, int buffersize, void (*flush)( const char * ) );
	virtual void				EndRedirect( void );
	virtual void				SetRefreshOnPrint( bool set );
	virtual void				Printf( const char *fmt, ... ) id_attribute((format(printf,2,3)));
	virtual void				VPrintf( const char *fmt, va_list arg );
	virtual void				PrintFramePacingSnapshot( const char *reason );
	virtual void				LoadingCheckpoint( void );
	virtual void				StartupCheckpoint( void );
	virtual int					GetParallelWorkerCount( void ) const;
	virtual void				RunParallelFor( int count, void ( *func )( int index, void *userData ), void *userData, int minGrain = 1, bool pumpLoading = false );
	virtual void				DPrintf( const char *fmt, ... ) id_attribute((format(printf,2,3)));
	virtual void				Warning( const char *fmt, ... ) id_attribute((format(printf,2,3)));
	virtual void				DWarning( const char *fmt, ...) id_attribute((format(printf,2,3)));
	virtual void				PrintWarnings( void );
	virtual void				ClearWarnings( const char *reason );
	virtual void				Error( const char *fmt, ... ) id_attribute((format(printf,2,3)));
	virtual void				FatalError( const char *fmt, ... ) id_attribute((format(printf,2,3)));
	virtual const idLangDict *	GetLanguageDict( void );

	virtual const char *		KeysFromBinding( const char *bind );
	virtual const char *		KeysFromBindingForPrompt( const char *bind );
	virtual const char *		BindingFromKey( const char *key );

	virtual int					ButtonState( int key );
	virtual int					KeyState( int key );

	void						InitGame( void );
	void						ShutdownGame( bool reloading );
	void						PrintLoadingMessage( const char *msg );

	// localization
	void						InitLanguageDict( bool applyStartupSysLang, bool allowAutoLanguageSelect );
	void						LocalizeGui( const char *fileName, idLangDict &langDict );
	void						LocalizeMapData( const char *fileName, idLangDict &langDict );
	void						LocalizeSpecificMapData( const char *fileName, idLangDict &langDict, const idLangDict &replaceArgs );

	void						SetMachineSpec( void );

private:
	void						InitCommands( void );
	void						InitRenderSystem( void );
	void						InitSIMD( void );
	bool						AddStartupCommands( void );
	void						ParseCommandLine( int argc, const char **argv );
	void						ClearCommandLine( void );
	bool						SafeMode( void );
	void						ApplyAutomaticPlatformProfile( void );

static idStr Common_BuildPlatformProfileConfigName( const char *profileName ) {
	idStr profile = profileName;
	idStr sanitized;

	for ( int i = 0; i < profile.Length(); ++i ) {
		const char c = profile[i];
		if ( ( c >= 'a' && c <= 'z' ) ||
			( c >= 'A' && c <= 'Z' ) ||
			( c >= '0' && c <= '9' ) ||
			c == '_' || c == '-' ) {
			sanitized.Append( c );
		}
	}
	sanitized.ToLower();

	if ( sanitized.Length() == 0 || sanitized.Icmp( "default" ) == 0 ) {
		return "";
	}
	if ( sanitized.Icmp( "steamdeck" ) != 0
			&& sanitized.Icmp( "couch" ) != 0
			&& sanitized.Icmp( "ios" ) != 0 ) {
		return "";
	}

	return va( "openq4_profile_%s.cfg", sanitized.c_str() );
}
	void						CheckToolMode( void );
	void						CloseLogFile( void );
	void						DumpWarnings( void );
	void						SingleAsyncTic( void );
	void						AttachBSE( void );
	void						DetachBSE( void );
	void						LoadGameDLL( void );
	void						UnloadGameDLL( void );
public:
	void						WriteConfiguration( void );
	bool						RemountCampaign( const char *gameDir, const char *gameBase );
	bool						CanSwitchGameModeInPlace( const char *requestedModule ) const;
	void						SwitchGameModeInPlace( const char *requestedModule, bool &oldShutdownComplete, bool &newInitStarted );
private:
	void						FilterLangList( idStrList* list, idStr lang );

	bool						com_fullyInitialized;
	bool						com_renderableGameFrame;
	bool						com_refreshOnPrint;		// update the screen every print for dmap
	int							com_errorEntered;		// 0, ERP_DROP, etc
	bool						com_shuttingDown;

	idFile *					logFile;

	char						errorMessage[MAX_PRINT_MSG_SIZE];

	char *						rd_buffer;
	int							rd_buffersize;
	void						(*rd_flush)( const char *buffer );

	idStr						warningCaption;
	idStrList					warningList;
	idStrList					errorList;

	intptr_t					gameDLL;
	idStr						loadedGameDLLPath;
	idCVarCompletionSnapshot	gameModuleCompletions;	// captured when gameDLL loaded
	bool						gameShutdownCalled;
	bool						gameShutdownAfterDeclsCalled;

	idLangDict					languageDict;
	uint64_t					languageDictHash = 0;		// content of languageDict when the retained UI last heard of it
	bool						languageDictHashed = false;

#ifdef ID_WRITE_VERSION
	idCompressor *				config_compressor;
#endif
};

idCommonLocal	commonLocal;
idCommon *		common = &commonLocal;


/*
==================
idCommonLocal::idCommonLocal
==================
*/
idCommonLocal::idCommonLocal( void ) {
	com_fullyInitialized = false;
	com_renderableGameFrame = true;
	com_refreshOnPrint = false;
	com_errorEntered = 0;
	com_shuttingDown = false;

	logFile = NULL;

	errorMessage[0] = '\0';

	rd_buffer = NULL;
	rd_buffersize = 0;
	rd_flush = NULL;

	gameDLL = 0;
	gameShutdownCalled = false;
	gameShutdownAfterDeclsCalled = false;

#ifdef ID_WRITE_VERSION
	config_compressor = NULL;
#endif
}

/*
==================
idCommonLocal::BeginRedirect
==================
*/
void idCommonLocal::BeginRedirect( char *buffer, int buffersize, void (*flush)( const char *) ) {
	if ( !buffer || !buffersize || !flush ) {
		return;
	}
	rd_buffer = buffer;
	rd_buffersize = buffersize;
	rd_flush = flush;

	*rd_buffer = 0;
}

/*
==================
idCommonLocal::EndRedirect
==================
*/
void idCommonLocal::EndRedirect( void ) {
	if ( rd_flush && rd_buffer[ 0 ] ) {
		rd_flush( rd_buffer );
	}

	rd_buffer = NULL;
	rd_buffersize = 0;
	rd_flush = NULL;
}

#ifdef _WIN32

/*
==================
EnumWindowsProc
==================
*/
BOOL CALLBACK EnumWindowsProc( HWND hwnd, LPARAM lParam ) {
	char buff[1024];

	::GetWindowText( hwnd, buff, sizeof( buff ) );
	if ( idStr::Icmpn( buff, EDITOR_WINDOWTEXT, idStr::Length( EDITOR_WINDOWTEXT ) ) == 0 ) {
		com_hwndMsg = hwnd;
		return FALSE;
	}
	return TRUE;
}

/*
==================
FindEditor
==================
*/
bool FindEditor( void ) {
	com_hwndMsg = NULL;
	EnumWindows( EnumWindowsProc, 0 );
	return !( com_hwndMsg == NULL );
}

#endif

/*
==================
idCommonLocal::CloseLogFile
==================
*/
void idCommonLocal::CloseLogFile( void ) {
	if ( logFile ) {
		com_logFile.SetBool( false ); // make sure no further VPrintf attempts to open the log file again
		fileSystem->CloseFile( logFile );
		logFile = NULL;
	}
}

/*
==================
idCommonLocal::SetRefreshOnPrint
==================
*/
void idCommonLocal::SetRefreshOnPrint( bool set ) {
	com_refreshOnPrint = set;
}

/*
==================
Common_QueueOffMainThread

The console, the warning list and the error unwind belong to the main thread.
The Vulkan render thread (r_vkRenderThread) records and presents a frame while
the main thread runs the next game tic, so whatever it prints is queued here
and replayed by the main thread, in order, at its next print or frame.
==================
*/
struct comOffMainThreadPrint_t {
	bool			warning;
	std::string		text;
};

static std::atomic<std::thread::id>			com_mainThreadId{ std::thread::id() };
static std::mutex							com_offMainThreadMutex;
static std::vector<comOffMainThreadPrint_t>	com_offMainThreadPrints;
static std::atomic<bool>					com_offMainThreadPending( false );
static const size_t							COM_MAX_OFF_MAIN_THREAD_PRINTS = 1024;
// a fatal error raised off the main thread, raised again by the main thread
static std::string							com_offMainThreadFatal;

static bool Common_OnMainThread( void ) {
	// before Init records the main thread, everything runs on it
	const std::thread::id owner = com_mainThreadId.load( std::memory_order_acquire );
	return owner == std::thread::id() || std::this_thread::get_id() == owner;
}

bool Common_AdoptMainThread( void ) {
	std::lock_guard<std::mutex> lock( com_offMainThreadMutex );
	com_mainThreadId.store( std::this_thread::get_id(), std::memory_order_release );
	return true;
}

static bool Common_QueueOffMainThread( bool warning, const char *text ) {
	if ( Common_OnMainThread() ) {
		return false;
	}
	std::lock_guard<std::mutex> lock( com_offMainThreadMutex );
	if ( com_offMainThreadPrints.size() < COM_MAX_OFF_MAIN_THREAD_PRINTS ) {
		com_offMainThreadPrints.push_back( { warning, text } );
	}
	com_offMainThreadPending.store( true, std::memory_order_release );
	return true;
}

static void Common_QueueOffMainThreadFatal( const char *text ) {
	std::lock_guard<std::mutex> lock( com_offMainThreadMutex );
	if ( com_offMainThreadFatal.empty() ) {
		com_offMainThreadFatal = ( text != NULL && text[0] != '\0' ) ? text : "fatal error off the main thread";
	}
	com_offMainThreadPending.store( true, std::memory_order_release );
}

static void Common_FlushOffMainThreadPrints( void ) {
	if ( !com_offMainThreadPending.load( std::memory_order_acquire ) || !Common_OnMainThread() ) {
		return;
	}
	std::vector<comOffMainThreadPrint_t> prints;
	std::string fatal;
	{
		std::lock_guard<std::mutex> lock( com_offMainThreadMutex );
		prints.swap( com_offMainThreadPrints );
		fatal.swap( com_offMainThreadFatal );
		com_offMainThreadPending.store( false, std::memory_order_release );
	}
	for ( const comOffMainThreadPrint_t &print : prints ) {
		if ( print.warning ) {
			common->Warning( "%s", print.text.c_str() );
		} else {
			common->Printf( "%s", print.text.c_str() );
		}
	}
	if ( !fatal.empty() ) {
		common->FatalError( "%s", fatal.c_str() );
	}
}

/*
==================
idCommonLocal::VPrintf

A raw string should NEVER be passed as fmt, because of "%f" type crashes.
==================
*/
void idCommonLocal::VPrintf( const char *fmt, va_list args ) {
	char		msg[MAX_PRINT_MSG_SIZE];
	int			timeLength;
	static bool	logFileFailed = false;

	// if the cvar system is not initialized
	if ( !cvarSystem->IsInitialized() ) {
		return;
	}

	// optionally put a timestamp at the beginning of each print,
	// so we can see how long different init sections are taking
	if ( com_timestampPrints.GetInteger() ) {
		int	t = Sys_Milliseconds();
		if ( com_timestampPrints.GetInteger() == 1 ) {
			t /= 1000;
		}
		sprintf( msg, "[%i]", t );
		timeLength = idLib::SizeToInt( strlen( msg ), "idCommonLocal::VPrintf timestamp" );
	} else {
		timeLength = 0;
	}

	// don't overflow
	if ( idStr::vsnPrintf( msg+timeLength, MAX_PRINT_MSG_SIZE-timeLength-1, fmt, args ) < 0 ) {
		msg[sizeof(msg)-2] = '\n'; msg[sizeof(msg)-1] = '\0'; // avoid output garbling
		Sys_Printf( "idCommon::VPrintf: truncated to %zu characters\n", strlen(msg)-1 );
	}

	if ( Common_QueueOffMainThread( false, msg ) ) {
		return;
	}
	Common_FlushOffMainThreadPrints();

	if ( rd_buffer ) {
		const char *text = msg;
		while ( *text ) {
			int used = idLib::SizeToInt( strlen( rd_buffer ), "idCommonLocal::VPrintf redirect buffer" );
			int available = rd_buffersize - used - 1;
			if ( available <= 0 ) {
				rd_flush( rd_buffer );
				*rd_buffer = 0;
				used = 0;
				available = rd_buffersize - 1;
			}
			if ( available <= 0 ) {
				break;
			}

			const int remaining = idLib::SizeToInt( strlen( text ), "idCommonLocal::VPrintf redirect text" );
			const int copyLength = Min( available, remaining );
			memcpy( rd_buffer + used, text, copyLength );
			rd_buffer[used + copyLength] = '\0';
			text += copyLength;

			if ( *text ) {
				rd_flush( rd_buffer );
				*rd_buffer = 0;
			}
		}
		return;
	}

	// echo to console buffer
	console->Print( msg );

	// remove any color codes
	//idStr::RemoveColors( msg );

	// echo to dedicated console and early console
	Sys_Printf( "%s", msg );

	// print to script debugger server
	// DebuggerServerPrint( msg );

#if 0	// !@#
#if defined(_DEBUG) && defined(WIN32)
	if ( strlen( msg ) < 512 ) {
		TRACE( msg );
	}
#endif
#endif

	// logFile
	// Each thread writes one print at a time to the log. A print made while
	// writing the log (idFile_Permanent::Write reports a failed write with
	// Printf) reaches the console only: written to the failing log, it failed
	// and printed again, recursing until the stack overflowed (#219).
	static thread_local bool writingLog = false;
	if ( com_logFile.GetInteger() && !logFileFailed && !writingLog && fileSystem->IsInitialized() ) {
		static bool recursing;

		if ( !logFile && !recursing ) {
			struct tm *newtime;
			ID_TIME_T aclock;
			idStr fileName = com_logFileName.GetString()[0] ? com_logFileName.GetString() : "qconsole.log";
			if ( fileName.Icmp( "auto" ) == 0 ) {
				fileName = "logs/openq4_%Y%m%d_%H%M%S.log";
			}

			char resolvedFileName[MAX_OSPATH];
			const char *fileNameToOpen = fileName.c_str();

			time( &aclock );
			newtime = localtime( &aclock );
			if ( newtime && fileName.Find( '%' ) != -1 ) {
				// Validate strftime specifiers before calling UCRT strftime, which aborts on invalid % tokens.
				bool formatValid = true;
				for ( const char *p = fileName.c_str(); *p; ++p ) {
					if ( *p != '%' ) {
						continue;
					}
					const char spec = *( ++p );
					if ( !spec || !strchr( "aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%", spec ) ) {
						formatValid = false;
						break;
					}
				}
				if ( formatValid && strftime( resolvedFileName, sizeof( resolvedFileName ), fileName.c_str(), newtime ) > 0 ) {
					fileNameToOpen = resolvedFileName;
				}
			}

			// fileSystem->OpenFileWrite can cause recursive prints into here
			recursing = true;

			logFile = com_preserveStartupRecoveryLog
					? fileSystem->OpenFileAppend( fileNameToOpen, false, "fs_savepath" )
					: fileSystem->OpenFileWrite( fileNameToOpen );
			if ( !logFile ) {
				logFileFailed = true;
				FatalError( "failed to open log file '%s'\n", fileNameToOpen );
			}

			recursing = false;

			if ( com_logFile.GetInteger() > 1 ) {
				// force it to not buffer so we get valid
				// data even if we are crashing
				logFile->ForceFlush();
			}

			Common_WriteLogIdentityBanner( logFile );
			const char *timeStr = newtime ? asctime( newtime ) : "<unknown time>\n";
			Printf( "log file '%s' opened on %s\n", fileNameToOpen, timeStr ? timeStr : "<unknown time>\n" );
		}
		if ( logFile ) {
			const int length = idLib::SizeToInt( strlen( msg ), "idCommonLocal::VPrintf log message" );
			writingLog = true;
			const bool written = logFile->Write( msg, length ) == length;
			if ( written ) {
				logFile->Flush();	// ForceFlush doesn't help a whole lot
			}
			writingLog = false;
			if ( !written ) {
				// A full or vanished disk: stop logging for this session rather
				// than fail on every later print.
				idFile *failedLog = logFile;
				logFile = NULL;
				logFileFailed = true;
				fileSystem->CloseFile( failedLog );
				Printf( "Log file write failed; logging stopped for this session\n" );
			}
		}
	}

	// don't trigger any updates if we are in the process of doing a fatal error
	if ( com_errorEntered != ERP_FATAL ) {
		// update the console if we are in a long-running command, like dmap
		if ( com_refreshOnPrint ) {
			session->UpdateScreen();
		}

		// let session redraw the animated loading screen if necessary
		session->PacifierUpdate();
	}

#ifdef _WIN32

	if ( com_outputMsg ) {
		if ( com_msgID == -1 ) {
			com_msgID = ::RegisterWindowMessage( DMAP_MSGID );
			if ( !FindEditor() ) {
				com_outputMsg = false;
			} else {
				Sys_ShowWindow( false );
			}
		}
		if ( com_hwndMsg ) {
			ATOM atom = ::GlobalAddAtom( msg );
			::PostMessage( com_hwndMsg, com_msgID, 0, static_cast<LPARAM>(atom) );
		}
	}

#endif
}

/*
==================
idCommonLocal::Printf

Both client and server can use this, and it will output to the appropriate place.

A raw string should NEVER be passed as fmt, because of "%f" type crashers.
==================
*/
void idCommonLocal::Printf( const char *fmt, ... ) {
	va_list argptr;
	va_start( argptr, fmt );
	VPrintf( fmt, argptr );
	va_end( argptr );
}

/*
==================
idCommonLocal::PrintFramePacingSnapshot
==================
*/
void idCommonLocal::PrintFramePacingSnapshot( const char *reason ) {
	openQ4_PrintFramePacingSnapshot( reason );
}

/*
==================
idCommonLocal::LoadingCheckpoint
==================
*/
void idCommonLocal::LoadingCheckpoint( void ) {
	if ( !Common_OnMainThread() || session == NULL ) {
		return;
	}
	// The startup screen is offered first; a level load's screen otherwise.
	session->PacifierUpdate();
}

/*
==================
idCommonLocal::StartupCheckpoint
==================
*/
void idCommonLocal::StartupCheckpoint( void ) {
	if ( !Common_OnMainThread() ) {
		return;
	}
#if defined( USE_SDL3 )
	// A window whose thread reads no messages for five seconds is ghosted as
	// Not Responding; this only queues SDL's events, it handles none of them.
	Sys_SDL_KeepWindowResponsive();
#endif
	Sys_UpdateSplash();
}

/*
==================
idCommonLocal::GetParallelWorkerCount
==================
*/
int idCommonLocal::GetParallelWorkerCount( void ) const {
	if ( !jobSystem.IsInitialized() || jobSystem.IsSynchronous() ) {
		return 0;
	}
	return static_cast<int>( jobSystem.GetWorkerThreadCount() );
}

// Main thread only: set while it runs RunParallelFor items, or updates the
// loading screen, beside the workers. An Error() there unwinds only, as it
// does on a worker, so the session is not stopped under running workers;
// RunParallelFor raises it.
static int com_parallelForItemDepth = 0;

/*
==================
idCommonLocal::RunParallelFor

An item that throws, or calls Error() on any thread, stops the claiming of
further items, as does a loading screen update that fails between chunks.
Once every worker has stopped, the first such error is raised on the main
thread with Error(), as the serial loop would have raised it.
==================
*/
void idCommonLocal::RunParallelFor( int count, void ( *func )( int index, void *userData ), void *userData, int minGrain, bool pumpLoading ) {
	if ( count <= 0 || func == NULL ) {
		return;
	}

	const int grain = ( minGrain > 1 ) ? minGrain : 1;
	const int workerCount = GetParallelWorkerCount();
	if ( count <= grain || workerCount <= 0 || !Common_OnMainThread() ) {
		for ( int i = 0; i < count; ++i ) {
			func( i, userData );
			if ( pumpLoading && ( ( i + 1 ) % grain ) == 0 ) {
				LoadingCheckpoint();
			}
		}
		return;
	}

	const int totalChunks = ( count + grain - 1 ) / grain;
	const int dispatchWorkers = Min( workerCount, totalChunks - 1 );
	if ( dispatchWorkers <= 0 ) {
		for ( int i = 0; i < count; ++i ) {
			func( i, userData );
			if ( pumpLoading && ( ( i + 1 ) % grain ) == 0 ) {
				LoadingCheckpoint();
			}
		}
		return;
	}

	struct parallelForState_t {
		int						count;
		int						grain;
		void					( *func )( int index, void *userData );
		void *					userData;
		std::atomic<int>		nextIndex;
		std::atomic<bool>		failed;
		bool					checkpointFailed;	// main thread only
		char					error[MAX_PRINT_MSG_SIZE];	// written once, by the first failure

		// first item of the next chunk, or -1 once the items are gone or one failed
		int Claim( void ) {
			if ( failed.load( std::memory_order_relaxed ) ) {
				return -1;
			}
			const int start = nextIndex.fetch_add( grain, std::memory_order_relaxed );
			return ( start < count ) ? start : -1;
		}
		void Fail( const char *message ) {
			if ( !failed.exchange( true, std::memory_order_acq_rel ) ) {
				idStr::Copynz( error, message, sizeof( error ) );
			}
		}
		void RunChunk( int start, bool mainThread ) {
			const int end = Min( start + grain, count );
			if ( mainThread ) {
				com_parallelForItemDepth++;
			}
			try {
				for ( int i = start; i < end; ++i ) {
					func( i, userData );
				}
			} catch ( const idException &e ) {
				Fail( e.error );
			} catch ( const std::exception &e ) {
				Fail( e.what() );
			} catch ( ... ) {
				Fail( "RunParallelFor: an item threw an unknown exception" );
			}
			if ( mainThread ) {
				com_parallelForItemDepth--;
			}
		}
		// The loading screen between chunks, on the main thread. An Error()
		// there is held like an item's, so the session is not stopped under
		// running workers; once it has failed it is not updated again.
		void Checkpoint( idCommonLocal *owner ) {
			if ( checkpointFailed ) {
				return;
			}
			com_parallelForItemDepth++;
			try {
				owner->LoadingCheckpoint();
			} catch ( const idException &e ) {
				checkpointFailed = true;
				Fail( e.error );
			} catch ( const std::exception &e ) {
				checkpointFailed = true;
				Fail( e.what() );
			} catch ( ... ) {
				checkpointFailed = true;
				Fail( "RunParallelFor: the loading screen threw an unknown exception" );
			}
			com_parallelForItemDepth--;
		}
	};

	parallelForState_t state;
	state.count = count;
	state.grain = grain;
	state.func = func;
	state.userData = userData;
	state.nextIndex.store( 0, std::memory_order_relaxed );
	state.failed.store( false, std::memory_order_relaxed );
	state.checkpointFailed = false;
	state.error[0] = '\0';

	auto workerEntry = []( const idJobContext &context ) {
		parallelForState_t *s = static_cast<parallelForState_t *>( context.data );
		for ( int start = s->Claim(); start >= 0; start = s->Claim() ) {
			s->RunChunk( start, false );
		}
	};

	std::unique_ptr<idJobList> list = jobSystem.CreateJobList(
		"RunParallelFor",
		static_cast<std::size_t>( dispatchWorkers ),
		0,
		idJobPriority::HIGH );
	if ( list == NULL ) {
		for ( int i = 0; i < count; ++i ) {
			func( i, userData );
			if ( pumpLoading && ( ( i + 1 ) % grain ) == 0 ) {
				LoadingCheckpoint();
			}
		}
		return;
	}

	bool addedAll = true;
	for ( int w = 0; w < dispatchWorkers; ++w ) {
		if ( !list->AddJob( workerEntry, &state ) ) {
			addedAll = false;
			break;
		}
	}

	if ( !addedAll || list->Submit() != idJobSubmitResult::ACCEPTED ) {
		for ( ;; ) {
			const int start = state.nextIndex.fetch_add( grain, std::memory_order_relaxed );
			if ( start >= count ) {
				break;
			}
			const int end = Min( start + grain, count );
			for ( int i = start; i < end; ++i ) {
				func( i, userData );
			}
			if ( pumpLoading ) {
				LoadingCheckpoint();
			}
		}
		return;
	}

	// Main thread participates in work-stealing and keeps loading presentation
	// responsive between slices and while draining the last workers.
	for ( int start = state.Claim(); start >= 0; start = state.Claim() ) {
		state.RunChunk( start, true );
		if ( pumpLoading ) {
			state.Checkpoint( this );
		}
	}

	if ( pumpLoading ) {
		while ( !list->TryWait() ) {
			state.Checkpoint( this );
			std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
		}
	}
	// a worker entry the job system cancelled had claimed nothing, so only a
	// recorded failure leaves items undone
	list->Wait();
	if ( state.failed.load( std::memory_order_acquire ) ) {
		// what the workers queued first: their warnings, or a fatal error
		Common_FlushOffMainThreadPrints();
		Error( "%s", state.error );
	}
}

/*
==================
idCommonLocal::DPrintf

prints message that only shows up if the "developer" cvar is set
==================
*/
void idCommonLocal::DPrintf( const char *fmt, ... ) {
	va_list		argptr;
	char		msg[MAX_PRINT_MSG_SIZE];
		
	if ( !cvarSystem->IsInitialized() || !com_developer.GetBool() ) {
		return;			// don't confuse non-developers with techie stuff...
	}

	va_start( argptr, fmt );
	idStr::vsnPrintf( msg, sizeof(msg), fmt, argptr );
	va_end( argptr );
	msg[sizeof(msg)-1] = '\0';

	if ( !Common_OnMainThread() ) {
		char colored[MAX_PRINT_MSG_SIZE];
		idStr::snPrintf( colored, sizeof( colored ), S_COLOR_RED "%s", msg );
		Common_QueueOffMainThread( false, colored );
		return;
	}

	// never refresh the screen, which could cause reentrency problems
	bool temp = com_refreshOnPrint;
	com_refreshOnPrint = false;

	Printf( S_COLOR_RED"%s", msg );

	com_refreshOnPrint = temp;
}

/*
==================
idCommonLocal::DWarning

prints warning message in yellow that only shows up if the "developer" cvar is set
==================
*/
void idCommonLocal::DWarning( const char *fmt, ... ) {
	va_list		argptr;
	char		msg[MAX_PRINT_MSG_SIZE];
		
	if ( !com_developer.GetBool() ) {
		return;			// don't confuse non-developers with techie stuff...
	}

	va_start( argptr, fmt );
	idStr::vsnPrintf( msg, sizeof(msg), fmt, argptr );
	va_end( argptr );
	msg[sizeof(msg)-1] = '\0';

	Printf( S_COLOR_YELLOW"WARNING: %s\n", msg );
}

/*
==================
idCommonLocal::Warning

prints WARNING %s and adds the warning message to a queue to be printed later on
==================
*/
void idCommonLocal::Warning( const char *fmt, ... ) {
	va_list		argptr;
	char		msg[MAX_PRINT_MSG_SIZE];
		
	va_start( argptr, fmt );
	idStr::vsnPrintf( msg, sizeof(msg), fmt, argptr );
	va_end( argptr );
	msg[sizeof(msg)-1] = 0;

	if ( Common_QueueOffMainThread( true, msg ) ) {
		return;
	}

	Printf( S_COLOR_YELLOW "WARNING: " S_COLOR_RED "%s\n", msg );

	if ( warningList.Num() < MAX_WARNING_LIST ) {
		warningList.AddUnique( msg );
	}
}

/*
==================
idCommonLocal::PrintWarnings
==================
*/
void idCommonLocal::PrintWarnings( void ) {
	int i;

	if ( !warningList.Num() ) {
		return;
	}

	warningList.Sort();

	Printf( "------------- Warnings ---------------\n" );
	Printf( "during %s...\n", warningCaption.c_str() );

	for ( i = 0; i < warningList.Num(); i++ ) {
		Printf( S_COLOR_YELLOW "WARNING: " S_COLOR_RED "%s\n", warningList[i].c_str() );
	}
	if ( warningList.Num() ) {
		if ( warningList.Num() >= MAX_WARNING_LIST ) {
			Printf( "more than %d warnings\n", MAX_WARNING_LIST );
		} else {
			Printf( "%d warnings\n", warningList.Num() );
		}
	}
}

/*
==================
idCommonLocal::ClearWarnings
==================
*/
void idCommonLocal::ClearWarnings( const char *reason ) {
	warningCaption = reason;
	warningList.Clear();
}

/*
==================
idCommonLocal::DumpWarnings
==================
*/
void idCommonLocal::DumpWarnings( void ) {
	int			i;
	idFile		*warningFile;

	if ( !warningList.Num() ) {
		return;
	}

	warningFile = fileSystem->OpenFileWrite( "warnings.txt", "fs_savepath" );
	if ( warningFile ) {

		warningFile->Printf( "------------- Warnings ---------------\n\n" );
		warningFile->Printf( "during %s...\n", warningCaption.c_str() );
		warningList.Sort();
		for ( i = 0; i < warningList.Num(); i++ ) {
		//	warningList[i].RemoveColors();
			warningFile->Printf( "WARNING: %s\n", warningList[i].c_str() );
		}
		if ( warningList.Num() >= MAX_WARNING_LIST ) {
			warningFile->Printf( "\nmore than %d warnings!\n", MAX_WARNING_LIST );
		} else {
			warningFile->Printf( "\n%d warnings.\n", warningList.Num() );
		}

		warningFile->Printf( "\n\n-------------- Errors ---------------\n\n" );
		errorList.Sort();
		for ( i = 0; i < errorList.Num(); i++ ) {
			//errorList[i].RemoveColors();
			warningFile->Printf( "ERROR: %s", errorList[i].c_str() );
		}

		warningFile->ForceFlush();

		fileSystem->CloseFile( warningFile );

#if defined(_WIN32) && !defined(_DEBUG)
		idStr	osPath;
		osPath = fileSystem->RelativePathToOSPath( "warnings.txt", "fs_savepath" );
		WinExec( va( "Notepad.exe %s", osPath.c_str() ), SW_SHOW );
#endif
	}
}

/*
==================
Com_FlushBufferedOutput

Sys_Printf reaches the terminal through stdio, which buffers. The error paths
below finish in Sys_Error, and a fault raised by the teardown they run first
kills the process through _exit(), which discards every buffered stream: the
terminal ends mid-sentence several KB behind the message that explains the exit,
pointing at whichever subsystem happened to be printing (issue #96). Push the
buffers out before running teardown that could fault.
==================
*/
static void Com_FlushBufferedOutput( void ) {
	fflush( NULL );
}

/*
==================
idCommonLocal::Error
==================
*/
void idCommonLocal::Error( const char *fmt, ... ) {
	va_list		argptr;
	static int	lastErrorTime;
	static int	errorCount;
	int			currentTime;

	int code = ERP_DROP;

	const bool onMainThread = Common_OnMainThread();
	if ( !onMainThread || com_parallelForItemDepth > 0 ) {
		// The error unwind belongs to the main thread, outside parallel items.
		// Record the message and unwind this thread only; its owner re-raises
		// it on the main thread (RunParallelFor once its workers have stopped).
		char msg[MAX_PRINT_MSG_SIZE];
		va_start( argptr, fmt );
		idStr::vsnPrintf( msg, sizeof( msg ), fmt, argptr );
		va_end( argptr );
		msg[sizeof( msg ) - 1] = '\0';
		if ( !onMainThread ) {
			char warning[MAX_PRINT_MSG_SIZE];
			idStr::snPrintf( warning, sizeof( warning ), "error off the main thread: %s", msg );
			Common_QueueOffMainThread( true, warning );
		}
		throw idException( msg );
	}

	// always turn this off after an error
	com_refreshOnPrint = false;

	// when we are running automated scripts, make sure we
	// know if anything failed
	if ( cvarSystem->GetCVarInteger( "fs_copyfiles" ) ) {
		code = ERP_FATAL;
	}

	// if we don't have GL running, make it a fatal error
	// (module-only builds have a NULL renderSystem until the renderer module
	// publishes its interfaces, which counts as "not running")
	if ( !renderSystem || !renderSystem->IsOpenGLRunning() ) {
		code = ERP_FATAL;
	}

	// if we got a recursive error, make it fatal
	if ( com_errorEntered ) {
		// if we are recursively erroring while exiting
		// from a fatal error, just kill the entire
		// process immediately, which will prevent a
		// full screen rendering window covering the
		// error dialog
		if ( com_errorEntered == ERP_FATAL ) {
			// A second error raised while unwinding a fatal error used to call
			// Sys_Quit() here, which exits with EXIT_SUCCESS and prints nothing:
			// the original fatal message never reached the log, the shell saw a
			// clean exit, and the user was left with a truncated log ending at
			// whichever teardown step tripped over uninitialized state.
			// Report both messages and exit through the fatal path instead.
			char secondary[ sizeof( errorMessage ) ];
			va_list argptr2;

			va_start( argptr2, fmt );
			idStr::vsnPrintf( secondary, sizeof( secondary ), fmt, argptr2 );
			va_end( argptr2 );
			secondary[ sizeof( secondary ) - 1 ] = '\0';

			Sys_Printf( "FATAL: %s\n", errorMessage );
			Sys_Printf( "FATAL: secondary error while shutting down: %s\n", secondary );
			Com_FlushBufferedOutput();

			Sys_Error( "%s (secondary error while shutting down: %s)", errorMessage, secondary );
		}
		code = ERP_FATAL;
	}

	// A save restore owns its partial object graph. Let it unwind before the
	// session closes the save or releases the map's renderer/script resources.
	// The load transaction reports this failure through the ordinary save UI.
	if ( code == ERP_DROP && openQ4_saveGameRestore.file != NULL ) {
		char restoreError[ sizeof( errorMessage ) ];
		va_start( argptr, fmt );
		idStr::vsnPrintf( restoreError, sizeof( restoreError ), fmt, argptr );
		va_end( argptr );
		restoreError[ sizeof( restoreError ) - 1 ] = '\0';
		throw idException( restoreError );
	}

	// if we are getting a solid stream of ERP_DROP, do an ERP_FATAL
	currentTime = Sys_Milliseconds();
	if ( currentTime - lastErrorTime < 100 ) {
		if ( ++errorCount > 3 ) {
			code = ERP_FATAL;
		}
	} else {
		errorCount = 0;
	}
	lastErrorTime = currentTime;

	com_errorEntered = code;

	va_start (argptr,fmt);
	idStr::vsnPrintf( errorMessage, sizeof(errorMessage), fmt, argptr );
	va_end (argptr);
	errorMessage[sizeof(errorMessage)-1] = '\0';

	// copy the error message to the clip board
	Sys_SetClipboardData( errorMessage );

	// add the message to the error list
	errorList.AddUnique( errorMessage );

	// Dont shut down the session for gui editor or debugger
	if ( !( com_editors & ( EDITOR_GUI | EDITOR_DEBUGGER ) ) ) {
#ifndef ID_DEDICATED
		// A recoverable drop can bypass the ordinary disconnect command. Restore
		// Arena's temporary server rules before the session tears its server down,
		// recording a result the match had already decided.
		if ( arenaCampaign.NeedsCleanup() ) {
			arenaCampaign.RecordDecidedResult();
			arenaCampaign.AbortMatch();
		}
#endif
		session->Stop();
	}

	if ( code == ERP_DISCONNECT ) {
		com_errorEntered = 0;
		throw idException( errorMessage );
	// The gui editor doesnt want thing to com_error so it handles exceptions instead
	} else if( com_editors & ( EDITOR_GUI | EDITOR_DEBUGGER ) ) {
		com_errorEntered = 0;
		throw idException( errorMessage );
	} else if ( code == ERP_DROP ) {
		Printf( "********************\nERROR: %s\n********************\n", errorMessage );
		com_errorEntered = 0;
		throw idException( errorMessage );
	} else {
		Printf( "********************\nERROR: %s\n********************\n", errorMessage );
	}

	// Only attempt a renderer restart fallback when GL is actually live.
	// renderSystem is NULL on module-only builds when erroring out before the
	// renderer module has published its interfaces (e.g. filesystem startup).
	if ( renderSystem && renderSystem->IsOpenGLRunning() && cvarSystem->GetCVarBool( "r_fullscreen" ) ) {
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "vid_restart partial windowed\n" );
	}

	Com_FlushBufferedOutput();

	Shutdown();

	Sys_Error( "%s", errorMessage );
}

/*
==================
idCommonLocal::FatalError

Dump out of the game to a system dialog
==================
*/
void idCommonLocal::FatalError( const char *fmt, ... ) {
	va_list		argptr;

	if ( !Common_OnMainThread() ) {
		// openQ4: Shutdown() below stops the job system and the render thread and
		// waits for them, and one of them is running this call, so it waited for
		// itself forever: out of memory in a loader job hung the process with no
		// message. Record the error for the main thread, which raises it at its
		// next print or frame with the normal teardown, and unwind this thread
		// the way Error() does.
		char msg[MAX_PRINT_MSG_SIZE];
		va_start( argptr, fmt );
		idStr::vsnPrintf( msg, sizeof( msg ), fmt, argptr );
		va_end( argptr );
		msg[sizeof( msg ) - 1] = '\0';
		Sys_Printf( "FATAL (off the main thread): %s\n", msg );
		Common_QueueOffMainThreadFatal( msg );
		throw idException( msg );
	}

	// if we got a recursive error, make it fatal
	if ( com_errorEntered ) {
		// if we are recursively erroring while exiting
		// from a fatal error, just kill the entire
		// process immediately, which will prevent a
		// full screen rendering window covering the
		// error dialog

		Sys_Printf( "FATAL: recursed fatal error:\n%s\n", errorMessage );

		va_start( argptr, fmt );
		idStr::vsnPrintf( errorMessage, sizeof(errorMessage), fmt, argptr );
		va_end( argptr );
		errorMessage[sizeof(errorMessage)-1] = '\0';

		Sys_Printf( "%s\n", errorMessage );
		Com_FlushBufferedOutput();

		// exit through the fatal path rather than Sys_Quit(): Sys_Quit() reports
		// EXIT_SUCCESS and writes no durable record, so a recursed fatal used to
		// look like a clean shutdown to the shell and to support tooling
		Sys_Error( "%s", errorMessage );
	}
	com_errorEntered = ERP_FATAL;

	va_start( argptr, fmt );
	idStr::vsnPrintf( errorMessage, sizeof(errorMessage), fmt, argptr );
	va_end( argptr );
	errorMessage[sizeof(errorMessage)-1] = '\0';

	// log the message before Shutdown closes the log file; Sys_Error output
	// is invisible on windowed builds without an attached console
	Printf( "********************\nFATAL: %s\n********************\n", errorMessage );

	// Only attempt a renderer restart fallback when GL is actually live.
	// renderSystem is NULL on module-only builds when a fatal error fires
	// before the renderer module has published its interfaces (e.g. failing
	// to open the log file during filesystem startup).
	if ( renderSystem && renderSystem->IsOpenGLRunning() && cvarSystem->GetCVarBool( "r_fullscreen" ) ) {
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "vid_restart partial windowed\n" );
	}

	Sys_SetFatalError( errorMessage );

	// Shutdown() below runs the whole engine teardown, and FatalError can fire
	// from anywhere in startup -- including before the session has allocated the
	// state that teardown walks. Get the message out of the stdio buffers first
	// so a fault in teardown cannot swallow it (issue #96).
	Com_FlushBufferedOutput();

	Shutdown();

	Sys_Error( "%s", errorMessage );
}

/*
==================
idCommonLocal::Quit
==================
*/
void idCommonLocal::Quit( void ) {

#ifdef ID_ALLOW_TOOLS
	if ( com_editors & EDITOR_RADIANT ) {
		RadiantInit();
		return;
	}
#endif

	// don't try to shutdown if we are in a recursive error
	if ( !com_errorEntered ) {
#ifndef ID_DEDICATED
		// Arena temporarily overrides archived multiplayer and user settings.
		// Restore and flush them while the session and filesystem are still
		// alive; session shutdown is too late to repair a config written during
		// the active match. A result already decided is recorded first.
		if ( arenaCampaign.NeedsCleanup() ) {
			arenaCampaign.RecordDecidedResult();
			arenaCampaign.AbortMatch();
			WriteConfiguration();
		}
#endif
		// openQ4: a multiplayer map can carry its own settings (mapdb.txt) and a
		// connected client can receive CVAR_NETWORKSYNC overrides from a remote
		// server. Both can touch archived cvars while connected and are restored
		// when the session stops, but the configuration is written from the frame
		// loop, and a quit has no frame after the stop: stop the active network
		// session while the configuration can still be written.
		if ( idAsyncNetwork::server.IsActive() || idAsyncNetwork::client.IsActive() ) {
			Session_StopForShutdown();
			WriteConfiguration();
		}
		// Flush any archived changes made on the final frame (e.g. menu edits right before quit).
		WriteConfiguration();
		Shutdown();
	}

	Sys_Quit();
}


/*
============================================================================

COMMAND LINE FUNCTIONS

+ characters separate the commandLine string into multiple console
command lines.

All of these are valid:

doom +set test blah +map test
doom set test blah+map test
doom set test blah + map test

============================================================================
*/

#define		MAX_CONSOLE_LINES	64
int			com_numConsoleLines;
idCmdArgs	com_consoleLines[MAX_CONSOLE_LINES];
static bool	com_droppedStartupCommands = false;

int Com_GetNumStartupCommandLines( void ) {
	return com_numConsoleLines;
}

const idCmdArgs *Com_GetStartupCommandLine( int index ) {
	if ( index < 0 || index >= com_numConsoleLines ) {
		return NULL;
	}
	return &com_consoleLines[ index ];
}

/*
==================
idCommonLocal::ParseCommandLine
==================
*/
void idCommonLocal::ParseCommandLine( int argc, const char **argv ) {
	int i;
	bool droppedCommands;
	bool droppingCurrentCommand;

	com_numConsoleLines = 0;
	droppedCommands = false;
	droppingCurrentCommand = false;
	// API says no program path
	for ( i = 0; i < argc; i++ ) {
		if ( idStr::Icmp( argv[ i ], "--portable" ) == 0 ) {
			droppingCurrentCommand = false;
			if ( com_numConsoleLines >= MAX_CONSOLE_LINES ) {
				droppedCommands = true;
				droppingCurrentCommand = true;
				continue;
			}
			com_consoleLines[ com_numConsoleLines ].Clear();
			com_consoleLines[ com_numConsoleLines ].AppendArg( "set" );
			com_consoleLines[ com_numConsoleLines ].AppendArg( "fs_portable" );
			com_consoleLines[ com_numConsoleLines ].AppendArg( "1" );
			com_numConsoleLines++;
		} else if ( argv[ i ][ 0 ] == '+' ) {
			droppingCurrentCommand = false;
			if ( com_numConsoleLines >= MAX_CONSOLE_LINES ) {
				droppedCommands = true;
				droppingCurrentCommand = true;
				continue;
			}
			com_consoleLines[ com_numConsoleLines ].Clear();
			com_consoleLines[ com_numConsoleLines ].AppendArg( argv[ i ] + 1 );
			com_numConsoleLines++;
		} else {
			if ( droppingCurrentCommand ) {
				continue;
			}
			if ( !com_numConsoleLines ) {
				if ( com_numConsoleLines >= MAX_CONSOLE_LINES ) {
					droppedCommands = true;
					continue;
				}
				com_numConsoleLines++;
				com_consoleLines[ com_numConsoleLines - 1 ].Clear();
			}
			com_consoleLines[ com_numConsoleLines-1 ].AppendArg( argv[ i ] );
		}
	}

	if ( droppedCommands ) {
		// the log file is not open yet, so AddStartupCommands repeats this warning once it is
		com_droppedStartupCommands = true;
		Printf( "^3WARNING: command line contains more than %d startup commands; extra commands were ignored\n", MAX_CONSOLE_LINES );
	}
}

/*
==================
idCommonLocal::ClearCommandLine
==================
*/
void idCommonLocal::ClearCommandLine( void ) {
	for ( int i = 0; i < com_numConsoleLines; ++i ) {
		com_consoleLines[ i ].ClearSensitive();
	}
	idCmdArgs::ClearArgsScratch();
	com_numConsoleLines = 0;
}

/*
==================
idCommonLocal::SafeMode

Check for "safe" on the command line, which will
skip loading of config file (DoomConfig.cfg)
==================
*/
bool idCommonLocal::SafeMode( void ) {
	int			i;

	for ( i = 0 ; i < com_numConsoleLines ; i++ ) {
		if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "safe" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "cvar_restart" ) ) {
			com_consoleLines[ i ].Clear();
			return true;
		}
	}
	return false;
}

/*
==================
idCommonLocal::CheckToolMode

Check for "renderbump", "dmap", or "editor" on the command line,
and force fullscreen off in those cases
==================
*/
void idCommonLocal::CheckToolMode( void ) {
	int			i;

	for ( i = 0 ; i < com_numConsoleLines ; i++ ) {
		if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "guieditor" ) ) {
			com_editors |= EDITOR_GUI;
		}
		else if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "debugger" ) ) {
			com_editors |= EDITOR_DEBUGGER;
		}
		else if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "editor" ) ) {
			com_editors |= EDITOR_RADIANT;
		}
		// Nerve: Add support for the material editor
		else if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "materialEditor" ) ) {
			com_editors |= EDITOR_MATERIAL;
		}
		
		if ( !idStr::Icmp( com_consoleLines[ i ].Argv(0), "renderbump" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "editor" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "editorExperimental" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "guieditor" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "debugger" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "dmap" )
			|| !idStr::Icmp( com_consoleLines[ i ].Argv(0), "materialEditor" )
			) {
			cvarSystem->SetCVarBool( "r_fullscreen", false );
			return;
		}
	}
}

/*
==================
idCommonLocal::StartupVariable

Searches for command line parameters that are set commands.
If match is not NULL, only that cvar will be looked for.
That is necessary because cddir and basedir need to be set
before the filesystem is started, but all other sets should
be after execing the config and default.
==================
*/
bool Common_HasStartupVariable( const char *match ) {
	if ( match == NULL || match[ 0 ] == '\0' ) {
		return false;
	}

	for ( int i = 0; i < com_numConsoleLines; ++i ) {
		if ( com_consoleLines[ i ].Argc() < 2 ) {
			continue;
		}
		if ( idStr::Cmp( com_consoleLines[ i ].Argv( 0 ), "set" ) ) {
			continue;
		}
		if ( !idStr::Icmp( com_consoleLines[ i ].Argv( 1 ), match ) ) {
			return true;
		}
	}

	return false;
}

/*
==================
Common_IsRetailGameDirFile

True when the file a relative path resolves to is a loose file in the retail
game directory. GOG's Quake 4 installers write q4base/autoexec.cfg with the
language picked at install time, and tools that extract every language variant
leave whichever came last (issue #199).
==================
*/
static bool Common_IsRetailGameDirFile( const char *relativePath ) {
	idFile *file = fileSystem->OpenFileRead( relativePath );
	if ( file == NULL ) {
		return false;
	}

	idStr directory = file->GetFullPath();
	fileSystem->CloseFile( file );
	directory.BackSlashesToSlashes();
	directory.StripFilename();
	directory.StripPath();
	return directory.Icmp( BASE_GAMEDIR ) == 0;
}

void idCommonLocal::StartupVariable( const char *match, bool once ) {
	int			i;
	const char *s;

	i = 0;
	while (	i < com_numConsoleLines ) {
		const int lineArgc = com_consoleLines[ i ].Argc();
		if ( lineArgc < 2 ) {
			i++;
			continue;
		}

		if ( idStr::Cmp( com_consoleLines[ i ].Argv( 0 ), "set" ) ) {
			i++;
			continue;
		}

		s = com_consoleLines[ i ].Argv(1);
		if ( !s || !s[0] ) {
			i++;
			continue;
		}

		if ( !match || !idStr::Icmp( s, match ) ) {
			// Match the regular "set" console command by preserving the full tail
			// of the startup line as the cvar value. This keeps multi-word launch
			// arguments intact even when a launcher/debugger doesn't quote them.
			const char *value = ( lineArgc >= 3 ) ? com_consoleLines[ i ].Args( 2, lineArgc - 1 ) : "";
			cvarSystem->SetCVarString( s, value );
			if ( once ) {
				// kill the line
				int j = i + 1;
				while ( j < com_numConsoleLines ) {
					com_consoleLines[ j - 1 ] = com_consoleLines[ j ];
					j++;
				}
				com_numConsoleLines--;
				continue;
			}
		}
		i++;
	}
}

/*
==================
idCommonLocal::AddStartupCommands

Adds command line parameters as script statements
Commands are separated by + signs

Returns true if any late commands were added, which
will keep the demoloop from immediately starting
==================
*/
bool idCommonLocal::AddStartupCommands( void ) {
	int		i;
	bool	added;

	if ( com_droppedStartupCommands ) {
		Warning( "command line contains more than %d startup commands; extra commands were ignored", MAX_CONSOLE_LINES );
	}

	added = false;
	// quote every token, so args with semicolons can work
	for ( i = 0; i < com_numConsoleLines; i++ ) {
		if ( !com_consoleLines[i].Argc() ) {
			continue;
		}

		// set commands won't override menu startup
		if ( idStr::Icmpn( com_consoleLines[i].Argv(0), "set", 3 ) ) {
			added = true;
		}
		// directly as tokenized so nothing gets screwed
		cmdSystem->BufferCommandArgs( CMD_EXEC_APPEND, com_consoleLines[i] );
	}

	return added;
}

/*
=================
idCommonLocal::InitTool
=================
*/
void idCommonLocal::InitTool( const int tool, const idDict *dict ) {
	if ( cvarSystem->GetCVarBool( "r_fullscreen" ) ) {
		cvarSystem->SetCVarBool( "r_fullscreen", false );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "vid_restart\n" );
	}

	LoadToolsDLL();
	idKeyInput::ClearStates();

#ifdef ID_ALLOW_TOOLS
	if ( tool & EDITOR_SOUND ) {
		SoundEditorInit( dict );
	} else if ( tool & EDITOR_LIGHT ) {
		LightEditorInit( dict );
	} else if ( tool & EDITOR_PARTICLE ) {
		ParticleEditorInit( dict );
	} else if ( tool & EDITOR_AF ) {
		AFEditorInit( dict );
	} else if ( tool & EDITOR_DECL ) {
		DeclBrowserInit( dict );
	} else if ( tool & EDITOR_PDA ) {
		PDAEditorInit( dict );
	} else if ( tool & EDITOR_SCRIPT ) {
		ScriptEditorInit( dict );
	} else if ( tool & EDITOR_GUI ) {
		GUIEditorInit();
	} else if ( tool & EDITOR_RADIANT ) {
		RadiantInit();
	} else if ( tool & EDITOR_MATERIAL ) {
		MaterialEditorInit();
	}
#else
	(void)tool;
	(void)dict;
#endif
}

/*
==================
idCommonLocal::ActivateTool

Activates or Deactivates a tool
==================
*/
void idCommonLocal::ActivateTool( bool active ) {
	com_editorActive = active;
	Sys_GrabMouseCursor( !active );
}

/*
==================
idCommonLocal::GetUserCmdHz
==================
*/
int idCommonLocal::GetUserCmdHz( void ) const {
	return USERCMD_HZ;
}

/*
==================
idCommonLocal::GetUserCmdMSec
==================
*/
int idCommonLocal::GetUserCmdMSec( void ) const {
	return USERCMD_MSEC;
}

static std::atomic<float> openQ4_gameTimeScale( 1.0f );

void idCommonLocal::SetGameTimeScale( float scale ) {
	if ( FLOAT_IS_NAN( scale ) || FLOAT_IS_INF( scale ) ) {
		scale = 1.0f;
	}
	scale = idMath::ClampFloat( 0.01f, 1.0f, scale );
	openQ4_gameTimeScale.store( scale, std::memory_order_release );

	if ( soundSystem != NULL ) {
		idSoundWorld *soundWorld = soundSystem->GetPlayingSoundWorld();
		if ( soundWorld != NULL ) {
			soundWorld->SetSlowmoSpeed( scale );
		}
	}
}

float idCommonLocal::GetGameTimeScale( void ) const {
	return openQ4_gameTimeScale.load( std::memory_order_acquire );
}

/*
==================
idCommonLocal::GetUserCmdTime
==================
*/
int idCommonLocal::GetUserCmdTime( int ticNumber ) const {
	return idCommon::GetUserCmdTime( ticNumber );
}

/*
==================
idCommonLocal::GetUserCmdDeltaMsec
==================
*/
int idCommonLocal::GetUserCmdDeltaMsec( int ticNumber ) const {
	return idCommon::GetUserCmdDeltaMsec( ticNumber );
}

/*
==================
idCommonLocal::GetFrameTime
==================
*/
int idCommonLocal::GetFrameTime( void ) const {
	return com_frameTime;
}

/*
==================
idCommonLocal::IsRenderableGameFrame
==================
*/
bool idCommonLocal::IsRenderableGameFrame( void ) const {
	return com_renderableGameFrame;
}

/*
==================
idCommonLocal::SetRenderableGameFrame
==================
*/
void idCommonLocal::SetRenderableGameFrame( bool in ) {
	com_renderableGameFrame = in;
}

/*
==================
idCommonLocal::GetErrorMessage
==================
*/
const char *idCommonLocal::GetErrorMessage( void ) const {
	return errorMessage;
}

/*
==================
idCommonLocal::IsToolActive
==================
*/
bool idCommonLocal::IsToolActive( void ) const {
	return com_editorActive;
}

/*
==================
idCommonLocal::DoingDeclValidation
==================
*/
bool idCommonLocal::DoingDeclValidation( void ) {
	const int validationMask = EDITOR_DECL | EDITOR_DECL_VALIDATING;
	return openQ4_GetActiveToolFlags( validationMask ) == validationMask;
}

/*
==================
idCommonLocal::GetSourceControl
==================
*/
rvISourceControl *idCommonLocal::GetSourceControl( void ) {
	return NULL;
}

/*
==================
idCommonLocal::ModViewThink
==================
*/
void idCommonLocal::ModViewThink( void ) {
}

/*
==================
idCommonLocal::RunAlwaysThinkGUIs
==================
*/
void idCommonLocal::RunAlwaysThinkGUIs( int time ) {
	uiManager->RunAlwaysThinkGUIs( time );
}

/*
==================
idCommonLocal::DebuggerCheckBreakpoint
==================
*/
void idCommonLocal::DebuggerCheckBreakpoint( idInterpreter *interpreter, idProgram *program, int instructionPointer ) {
#ifdef ID_ALLOW_TOOLS
	DebuggerServerCheckBreakpoint( interpreter, program, instructionPointer );
#else
	(void)interpreter;
	(void)program;
	(void)instructionPointer;
#endif
}

/*
==================
idCommonLocal::SetCrashReportAutoSendString
==================
*/
void idCommonLocal::SetCrashReportAutoSendString( const char *psString ) {
	(void)psString;
}

/*
==================
idCommonLocal::LoadToolsDLL
==================
*/
void idCommonLocal::LoadToolsDLL( void ) {
}

/*
==================
idCommonLocal::UnloadToolsDLL
==================
*/
void idCommonLocal::UnloadToolsDLL( void ) {
}

/*
==================
idCommonLocal::WriteFlaggedCVarsToFile
==================
*/
void idCommonLocal::WriteFlaggedCVarsToFile( const char *filename, int flags, const char *setCmd ) {
	idFile *f;

	f = fileSystem->OpenFileWrite( filename );
	if ( !f ) {
		Printf( "Couldn't write %s.\n", filename );
		return;
	}
	cvarSystem->WriteFlaggedVariables( flags, setCmd, f );
	fileSystem->CloseFile( f );
}

/*
==================
idCommonLocal::WriteConfigToFile
==================
*/
// The legacy serializers ignore Write/Printf return values. Record failures in
// the sink, including formatting truncation, before publishing any bytes.
class idCheckedConfigMemory : public idFile_Memory {
public:
	explicit idCheckedConfigMemory( const char *name ) : idFile_Memory( name ), failed( false ) {}
	bool Failed() const { return failed; }
	int Write( const void *buffer, int len ) override {
		if ( failed || len < 0 || ( len > 0 && buffer == NULL ) ||
			static_cast<size_t>( len ) > openq4::DurableFileMaxBytes - static_cast<size_t>( Length() ) ) {
			failed = true;
			return 0;
		}
		if ( len == 0 ) return 0;
		const int written = idFile_Memory::Write( buffer, len );
		if ( written != len ) failed = true;
		return written;
	}
	int Printf( const char *fmt, ... ) override {
		va_list args;
		va_start( args, fmt );
		const int written = Format( fmt, args, true );
		va_end( args );
		return written;
	}
	int VPrintf( const char *fmt, va_list args ) override { return Format( fmt, args, false ); }
private:
	int Format( const char *fmt, va_list args, bool crlf ) {
		char buffer[4096];
		const int length = idStr::vsnPrintf( buffer, sizeof( buffer ), fmt, args );
		if ( length < 0 || length >= static_cast<int>( sizeof( buffer ) ) ) {
			failed = true;
			return 0;
		}
		if ( !crlf ) return Write( buffer, length );
		idStr text( buffer );
		text.Replace( "\n", "\r\n" );
		return Write( text.c_str(), text.Length() );
	}
	bool failed;
};

static bool Common_SettingsSaveDirectory( std::string& directory, std::string& error ) {
	if ( fileSystem == NULL || !fileSystem->IsInitialized() || cvarSystem == NULL ) {
		error = "configuration filesystem is unavailable";
		return false;
	}
	std::string root = cvarSystem->GetCVarString( "fs_savepath" );
	if ( root.empty() || root.size() > 32768 ) {
		error = "configuration save root is empty or oversized";
		return false;
	}
	size_t prefix = 0;
	// What the qpath rules below check. fs_savepath is ANSI code page text on
	// Windows, where the second byte of a DBCS character can be 0x5C ('\\') or
	// 0x7C ('|'): a byte inside such a character is no separator, and the rules
	// see the character as a plain one.
	std::string checkedRoot = root;
#ifdef _WIN32
	for ( size_t i = 0; i < root.size(); ++i ) {
		if ( IsDBCSLeadByte( static_cast<BYTE>( root[i] ) ) && i + 1 < root.size() ) {
			checkedRoot[i] = checkedRoot[i + 1] = '_';
			++i;
		} else if ( root[i] == '\\' ) {
			root[i] = checkedRoot[i] = '/';
		}
	}
	if ( root.size() >= 3 && ( ( root[0] >= 'A' && root[0] <= 'Z' ) || ( root[0] >= 'a' && root[0] <= 'z' ) ) &&
		root[1] == ':' && root[2] == '/' ) {
		prefix = 3;
	} else if ( root.size() > 2 && root[0] == '/' && root[1] == '/' ) {
		// UNC paths require both a server and a share before our game directory.
		const size_t share = root.find( '/', 2 );
		if ( share != std::string::npos && share + 1 < root.size() ) prefix = 2;
	}
#else
	if ( root[0] == '/' ) prefix = 1;
#endif
	if ( prefix == 0 ) {
		error = "configuration save root must be an absolute native path";
		return false;
	}
	if ( root.size() > prefix && root.back() == '/' ) {
		root.pop_back();
		checkedRoot.pop_back();
	}
	const char *reason = NULL;
	if ( root.size() > prefix && !FS_ValidateRelativeWritePath( checkedRoot.c_str() + prefix, &reason ) ) {
		error = std::string( "invalid configuration save root: " ) + reason;
		return false;
	}
	if ( root.back() != '/' ) root += '/';
	directory = root + "baseoq4/";
	error.clear();
	return true;
}

static void Common_CreateSettingsParent( const std::string& path ) {
	// CreateOSPath recognizes only the native separator. DurableFile accepts
	// these exact slash paths without VFS case correction or search fallbacks.
	std::string nativePath = path;
#ifdef _WIN32
	for ( char& c : nativePath ) if ( c == '/' ) c = '\\';
#endif
	fileSystem->CreateOSPath( nativePath.c_str() );
}

bool Common_SettingsPersistencePaths( std::string& journal, std::string& lock, std::string& error ) {
	std::string directory;
	if ( !Common_SettingsSaveDirectory( directory, error ) ) return false;
	const std::string resolvedJournal = directory + "ui-settings-recovery.dat";
	const std::string resolvedLock = directory + ".settings-recovery.lock";
	Common_CreateSettingsParent( resolvedJournal );
	journal = resolvedJournal;
	lock = resolvedLock;
	error.clear();
	return true;
}

typedef bool ( *cvarWriteOverrideFn_t )( const char *name, const char *liveValue, idStr &outValue, void *userData );
extern void CVar_WriteFlaggedVariablesFiltered( int flags, const char *setCmd, idFile *f, cvarWriteOverrideFn_t overrideFn, void *userData );

static bool Common_VRBaseConfigCVarOverride( const char *name, const char *liveValue, idStr &outValue, void *userData ) {
	(void)userData;
	return VRConfigProfile_ResolveBaseConfigCVar( name, liveValue, outValue );
}

static const char *Common_VRBaseConfigKeyOverride( int keyNum, const char *liveBinding, void *userData ) {
	(void)userData;
	return VRConfigProfile_ResolveBaseConfigKey( keyNum, liveBinding );
}

bool Common_ReadSettingsFile( const char *filename, std::string &outBytes ) {
	outBytes.clear();
	if ( filename == NULL || filename[0] == '\0' ) {
		return false;
	}
	std::string directory, error;
	if ( Common_SettingsSaveDirectory( directory, error ) ) {
		const std::string path = directory + filename;
		const openq4::DurableReadResult status = openq4::DurableReadExact( path, openq4::DurableFileMaxBytes, outBytes, error );
		if ( status == openq4::DurableReadResult::Present ) {
			return true;
		}
		if ( status == openq4::DurableReadResult::Missing ) {
			return false;
		}
	}
	if ( fileSystem != NULL && fileSystem->IsInitialized() ) {
		char *buf = NULL;
		const int len = fileSystem->ReadFile( filename, reinterpret_cast<void **>( &buf ), NULL );
		if ( len >= 0 && buf != NULL ) {
			outBytes.assign( buf, static_cast<size_t>( len ) );
			fileSystem->FreeFile( buf );
			return true;
		}
	}
	return false;
}

bool Common_WriteVRConfigOverlayOnly( std::string &error ) {
	if ( UI_SettingsBlocksConfigWrite() ) {
		error = "settings recovery blocks configuration writes";
		return false;
	}
	std::string journal, lock;
	if ( !Common_SettingsPersistencePaths( journal, lock, error ) ) {
		return false;
	}
	openq4::DurableFileLease lease;
	if ( !lease.TryAcquire( lock, error ) ) {
		return false;
	}
	std::string pending;
	const openq4::DurableReadResult status = openq4::DurableReadExact( journal, openq4::DurableFileMaxBytes, pending, error );
	if ( status == openq4::DurableReadResult::Failed ) return false;
	if ( status == openq4::DurableReadResult::Present ) {
		error = "settings recovery journal blocks configuration writes";
		return false;
	}
	const std::string vrDestination = journal.substr( 0, journal.find_last_of( '/' ) + 1 ) + VR_CONFIG_FILE;
	idCheckedConfigMemory vrMemory( "vr-configuration" );
	VRConfigProfile_WriteOverlay( &vrMemory );
	if ( vrMemory.Failed() ) {
		error = "VR configuration serialization failed or exceeded its size limit";
		return false;
	}
	const std::string vrBytes( vrMemory.GetDataPtr(), vrMemory.Length() );
	Common_CreateSettingsParent( vrDestination );
	const bool committed = openq4::DurableReplaceExact( vrDestination, vrBytes, error );
	if ( fileSystem != NULL ) {
		fileSystem->ClearDirCache();
	}
	return committed;
}

bool Common_RemoveVRConfigOverlayFile( std::string &error ) {
	if ( UI_SettingsBlocksConfigWrite() ) {
		error = "settings recovery blocks configuration writes";
		return false;
	}
	std::string journal, lock;
	if ( !Common_SettingsPersistencePaths( journal, lock, error ) ) {
		return false;
	}
	openq4::DurableFileLease lease;
	if ( !lease.TryAcquire( lock, error ) ) {
		return false;
	}
	std::string pending;
	const openq4::DurableReadResult status = openq4::DurableReadExact( journal, openq4::DurableFileMaxBytes, pending, error );
	if ( status == openq4::DurableReadResult::Failed ) return false;
	if ( status == openq4::DurableReadResult::Present ) {
		error = "settings recovery journal blocks configuration writes";
		return false;
	}
	const std::string vrDestination = journal.substr( 0, journal.find_last_of( '/' ) + 1 ) + VR_CONFIG_FILE;
	const bool removed = openq4::DurableRemoveExact( vrDestination, error );
	if ( fileSystem != NULL ) {
		fileSystem->ClearDirCache();
	}
	return removed;
}

bool idCommonLocal::WriteConfigToFileChecked( const char *filename, bool coordinatorOwnsLock, std::string& error ) {
	if ( !coordinatorOwnsLock && UI_SettingsBlocksConfigWrite() ) {
		error = "settings recovery blocks configuration writes";
		return false;
	}
	const char *reason = NULL;
	if ( !FS_ValidateRelativeWritePath( filename, &reason ) ) {
		error = std::string( "invalid configuration filename: " ) + reason;
		return false;
	}
	const std::string firstSegment = std::string( filename ).substr( 0, std::string( filename ).find( '/' ) );
	if ( idStr::Icmp( firstSegment.c_str(), "ui-settings-recovery.dat" ) == 0 ||
		idStr::Icmp( firstSegment.c_str(), ".settings-recovery.lock" ) == 0 ) {
		error = "configuration filename is reserved for settings recovery";
		return false;
	}
	// Callbacks from serialization must not enter a second write, even when the
	// coordinator already owns the process-external lease.
	static bool writing = false;
	if ( writing ) { error = "configuration write is already active"; return false; }
	struct WriteScope {
		bool& active;
		explicit WriteScope( bool& value ) : active( value ) { active = true; }
		~WriteScope() { active = false; }
	} scope( writing );

	std::string journal, lock;
	if ( !Common_SettingsPersistencePaths( journal, lock, error ) ) return false;
	openq4::DurableFileLease lease;
	if ( !coordinatorOwnsLock ) {
		if ( !lease.TryAcquire( lock, error ) ) return false;
		std::string pending;
		const openq4::DurableReadResult status = openq4::DurableReadExact( journal, openq4::DurableFileMaxBytes, pending, error );
		if ( status == openq4::DurableReadResult::Failed ) return false;
		if ( status == openq4::DurableReadResult::Present ) {
			error = "settings recovery journal blocks configuration writes";
			return false;
		}
	}
	// Derive the destination from the same root snapshot used by the lease,
	// rather than re-reading a CVar or consulting the active mod's search path.
	const std::string destination = journal.substr( 0, journal.find_last_of( '/' ) + 1 ) + filename;
	idCheckedConfigMemory memory( "configuration" );
#ifdef ID_WRITE_VERSION
	if ( config_compressor == NULL ) { error = "configuration version compressor is unavailable"; return false; }
	ID_TIME_T t = time( NULL );
	const char *curtime = ctime( &t );
	if ( curtime == NULL ) { error = "configuration version timestamp is unavailable"; return false; }
	idStr runtag = cvarSystem->GetCVarString( "si_version" );
	runtag += " - ";
	runtag += curtime;
	idCheckedConfigMemory compressed( "compressed" );
	config_compressor->Init( &compressed, true, 8 );
	const int consumed = config_compressor->Write( runtag.c_str(), runtag.Length() );
	config_compressor->FinishCompress();
	if ( consumed != runtag.Length() || compressed.Failed() ) {
		error = "configuration version compression failed";
		return false;
	}
	idBase64 out;
	out.Encode( (const byte *)compressed.GetDataPtr(), compressed.Length() );
	memory.Printf( "// %s\n", out.c_str() );
#endif
	const bool splitVRProfile = ( idStr::Icmp( filename, CONFIG_FILE ) == 0 && VRConfigProfile_IsActive() );
	if ( splitVRProfile ) {
		const std::string vrDestination = journal.substr( 0, journal.find_last_of( '/' ) + 1 ) + VR_CONFIG_FILE;
		idCheckedConfigMemory vrMemory( "vr-configuration" );
		VRConfigProfile_WriteOverlay( &vrMemory );
		if ( vrMemory.Failed() ) { error = "VR configuration serialization failed or exceeded its size limit"; return false; }
		const std::string vrBytes( vrMemory.GetDataPtr(), vrMemory.Length() );
		Common_CreateSettingsParent( vrDestination );
		if ( !openq4::DurableReplaceExact( vrDestination, vrBytes, error ) ) {
			fileSystem->ClearDirCache();
			return false;
		}
		idKeyInput::WriteBindingsFiltered( &memory, Common_VRBaseConfigKeyOverride, NULL );
		CVar_WriteFlaggedVariablesFiltered( CVAR_ARCHIVE, "seta", &memory, Common_VRBaseConfigCVarOverride, NULL );
	} else {
		idKeyInput::WriteBindings( &memory );
		cvarSystem->WriteFlaggedVariables( CVAR_ARCHIVE, "seta", &memory );
	}
	if ( memory.Failed() ) { error = "configuration serialization failed or exceeded its size limit"; return false; }
	const std::string bytes( memory.GetDataPtr(), memory.Length() );
	Common_CreateSettingsParent( destination );
	const bool committed = openq4::DurableReplaceExact( destination, bytes, error );
	// A failed durability barrier may follow an already-visible rename.
	fileSystem->ClearDirCache();
	return committed;
}

bool Common_WriteSettingsConfiguration( bool coordinatorOwnsLock, std::string& error ) {
	if ( !commonLocal.WriteConfigToFileChecked( CONFIG_FILE, coordinatorOwnsLock, error ) ) return false;
	cvarSystem->ClearModifiedFlags( CVAR_ARCHIVE );
	return true;
}

void idCommonLocal::WriteConfigToFile( const char *filename ) {
	// Keep the public void ABI; the settings coordinator uses the checked API.
	if ( UI_SettingsBlocksConfigWrite() ) return;
	std::string error;
	if ( !WriteConfigToFileChecked( filename, false, error ) ) {
		Printf( "Couldn't write configuration: %s.\n", error.c_str() );
	}
}


/*
===============
idCommonLocal::WriteConfiguration

Writes key bindings and archived cvars to config file if modified
===============
*/
void idCommonLocal::WriteConfiguration( void ) {
	// if we are quiting without fully initializing, make sure
	// we don't write out anything
	if ( !com_fullyInitialized ) {
		return;
	}
	if ( UI_SettingsBlocksConfigWrite() ) return;
#ifndef ID_DEDICATED
	// Arena owns a temporary transaction of archived multiplayer rules. Do not
	// serialize that transaction; once it restores the player's values, the
	// ordinary modified-flag path writes the durable configuration.
	if ( arenaCampaign.NeedsCleanup() ) {
		return;
	}
#endif

	if ( !( cvarSystem->GetModifiedFlags() & CVAR_ARCHIVE ) ) {
		return;
	}
	std::string error;
	if ( !WriteConfigToFileChecked( CONFIG_FILE, false, error ) ) return;
	cvarSystem->ClearModifiedFlags( CVAR_ARCHIVE );
	session->WriteCDKey();
}

/*
===============
Common_ConfigWriteDue / Common_ConfigWriteFinished

openQ4: a failed write keeps the archive flag set so a later attempt still
saves the change, and the frame loop used to make that attempt at once, every
frame: the whole serialisation, a write-through temporary file, a flush, a
failed rename and a directory-cache clear at frame rate on the main thread,
with no word to the player. After a failure the frame loop now waits
CONFIG_WRITE_RETRY_MSEC and says once that settings are not being saved.
Shutdown, quit and error paths call WriteConfiguration() directly and always
try.
===============
*/
static const int	CONFIG_WRITE_RETRY_MSEC = 5000;
static int			configWriteRetryAtMsec = 0;		// 0 = no failed write pending
static bool			configWriteAttempted = false;
static bool			configWriteFailureReported = false;

static bool Common_ConfigWriteDue( void ) {
	configWriteAttempted = false;
	if ( configWriteRetryAtMsec != 0 && Sys_Milliseconds() - configWriteRetryAtMsec < 0 ) {
		return false;
	}
	// Only a write that will really be attempted can fail: the cases
	// WriteConfiguration returns early for are not failures.
	configWriteAttempted = common->IsInitialized() && ( cvarSystem->GetModifiedFlags() & CVAR_ARCHIVE ) != 0 &&
		!UI_SettingsBlocksConfigWrite();
#ifndef ID_DEDICATED
	configWriteAttempted = configWriteAttempted && !arenaCampaign.NeedsCleanup();
#endif
	return true;
}

static void Common_ConfigWriteFinished( void ) {
	if ( !configWriteAttempted ) {
		return;
	}
	if ( cvarSystem->GetModifiedFlags() & CVAR_ARCHIVE ) {
		configWriteRetryAtMsec = Sys_Milliseconds() + CONFIG_WRITE_RETRY_MSEC;
		if ( configWriteRetryAtMsec == 0 ) {
			configWriteRetryAtMsec = 1;
		}
		if ( !configWriteFailureReported ) {
			configWriteFailureReported = true;
			common->Warning( "could not save settings to %s; trying again every %d seconds", CONFIG_FILE, CONFIG_WRITE_RETRY_MSEC / 1000 );
		}
		return;
	}
	configWriteRetryAtMsec = 0;
	if ( configWriteFailureReported ) {
		configWriteFailureReported = false;
		common->Printf( "settings saved to %s\n", CONFIG_FILE );
	}
}

/*
===============
KeysFromBinding()
Returns the key bound to the command
===============
*/
const char* idCommonLocal::KeysFromBinding( const char *bind ) {
	return idKeyInput::KeysFromBinding( bind );
}

/*
===============
KeysFromBindingForPrompt()
Returns the key bound to the command using the emphasized center-prompt form
===============
*/
const char* idCommonLocal::KeysFromBindingForPrompt( const char *bind ) {
	return idKeyInput::KeysFromBindingForPrompt( bind );
}

/*
===============
BindingFromKey()
Returns the binding bound to key
===============
*/
const char* idCommonLocal::BindingFromKey( const char *key ) {
	return idKeyInput::BindingFromKey( key );
}

/*
===============
ButtonState()
Returns the state of the button
===============
*/
int	idCommonLocal::ButtonState( int key ) {
	return usercmdGen->ButtonState(key);
}

/*
===============
ButtonState()
Returns the state of the key
===============
*/
int	idCommonLocal::KeyState( int key ) {
	return usercmdGen->KeyState(key);
}

//============================================================================

#ifdef ID_ALLOW_TOOLS
/*
==================
Com_Editor_f

  we can start the editor dynamically, but we won't ever get back
==================
*/
static void Com_Editor_f( const idCmdArgs &args ) {
	RadiantInit();
}

/*
=============
Com_ScriptDebugger_f
=============
*/
static void Com_ScriptDebugger_f( const idCmdArgs &args ) {
	// Make sure it wasnt on the command line
	if ( !( com_editors & EDITOR_DEBUGGER ) ) {
		common->Printf( "Script debugger is currently disabled\n" );
		// DebuggerClientLaunch();
	}
}

/*
=============
Com_EditGUIs_f
=============
*/
static void Com_EditGUIs_f( const idCmdArgs &args ) {
	GUIEditorInit();
}

/*
=============
Com_MaterialEditor_f
=============
*/
static void Com_MaterialEditor_f( const idCmdArgs &args ) {
	// Turn off sounds
	soundSystem->SetMute( true );
	MaterialEditorInit();
}
#endif // ID_ALLOW_TOOLS

/*
=================
Com_Export_MD5R_f
=================
*/
static void Com_Export_MD5R_f( const idCmdArgs &args ) {
	(void)args;
	renderSystem->ExportMD5R( false );
}

/*
=====================
Com_Export_Cmp_MD5R_f
=====================
*/
static void Com_Export_Cmp_MD5R_f( const idCmdArgs &args ) {
	(void)args;
	renderSystem->ExportMD5R( true );
}

/*
============
idCmdSystemLocal::PrintMemInfo_f

This prints out memory debugging data
============
*/
static void PrintMemInfo_f( const idCmdArgs &args ) {

}

#ifdef ID_ALLOW_TOOLS
/*
==================
Com_EditLights_f
==================
*/
static void Com_EditLights_f( const idCmdArgs &args ) {
	LightEditorInit( NULL );
	cvarSystem->SetCVarInteger( "g_editEntityMode", 1 );
}

/*
==================
Com_EditSounds_f
==================
*/
static void Com_EditSounds_f( const idCmdArgs &args ) {
	SoundEditorInit( NULL );
	cvarSystem->SetCVarInteger( "g_editEntityMode", 2 );
}

/*
==================
Com_EditDecls_f
==================
*/
static void Com_EditDecls_f( const idCmdArgs &args ) {
	idDict dict;

	if ( args.Argc() > 1 ) {
		dict.Set( args.Argv( 1 ), "1" );
	}

	commonLocal.InitTool( EDITOR_DECL, &dict );
}

/*
==================
Com_EditAFs_f
==================
*/
static void Com_EditAFs_f( const idCmdArgs &args ) {
	AFEditorInit( NULL );
}

/*
==================
Com_EditParticles_f
==================
*/
static void Com_EditParticles_f( const idCmdArgs &args ) {
	ParticleEditorInit( NULL );
}

/*
==================
Com_EditScripts_f
==================
*/
static void Com_EditScripts_f( const idCmdArgs &args ) {
	ScriptEditorInit( NULL );
}

/*
==================
Com_EditPDAs_f
==================
*/
static void Com_EditPDAs_f( const idCmdArgs &args ) {
	PDAEditorInit( NULL );
}
#endif // ID_ALLOW_TOOLS

/*
==================
Com_Error_f

Just throw a fatal error to test error shutdown procedures.
==================
*/
static void Com_Error_f( const idCmdArgs &args ) {
	if ( !com_developer.GetBool() ) {
		commonLocal.Printf( "error may only be used in developer mode\n" );
		return;
	}

	if ( args.Argc() > 1 ) {
		commonLocal.FatalError( "Testing fatal error" );
	} else {
		commonLocal.Error( "Testing drop error" );
	}
}

/*
==================
Com_Freeze_f

Just freeze in place for a given number of seconds to test error recovery.
==================
*/
static void Com_Freeze_f( const idCmdArgs &args ) {
	float	s;
	int		start, now;

	if ( args.Argc() != 2 ) {
		commonLocal.Printf( "freeze <seconds>\n" );
		return;
	}

	if ( !com_developer.GetBool() ) {
		commonLocal.Printf( "freeze may only be used in developer mode\n" );
		return;
	}

	s = atof( args.Argv(1) );

	start = eventLoop->Milliseconds();

	while ( 1 ) {
		now = eventLoop->Milliseconds();
		if ( ( now - start ) * 0.001f > s ) {
			break;
		}
	}
}

/*
=================
Com_Crash_f

A way to force a bus error for development reasons
=================
*/
static void Com_Crash_f( const idCmdArgs &args ) {
	if ( !com_developer.GetBool() ) {
		commonLocal.Printf( "crash may only be used in developer mode\n" );
		return;
	}

	* ( int * ) 0 = 0x12345678;
}

/*
=================
Com_Quit_f
=================
*/
static void Com_Quit_f( const idCmdArgs &args ) {
	commonLocal.Quit();
}

/*
===============
Com_WriteConfig_f

Write the config file to a specific name
===============
*/
void Com_WriteConfig_f( const idCmdArgs &args ) {
	idStr	filename;

	if ( args.Argc() != 2 ) {
		commonLocal.Printf( "Usage: writeconfig <filename>\n" );
		return;
	}

	filename = args.Argv(1);
	filename.DefaultFileExtension( ".cfg" );
	commonLocal.Printf( "Writing %s.\n", filename.c_str() );
	commonLocal.WriteConfigToFile( filename );
}

/*
=================
Com_SetMachineSpecs_f
=================
*/
void Com_SetMachineSpec_f( const idCmdArgs &args ) {
	commonLocal.SetMachineSpec();
}

using openQ4PerformancePreset_t = openq4::PerformancePreset;
static const auto& OPENQ4_PERFORMANCE_PRESETS = openq4::PerformancePresets();
static const int OPENQ4_PERFORMANCE_PRESET_COUNT = openq4::PerformancePresetCount;
static const char *OPENQ4_DEFAULT_PERFORMANCE_PRESET = openq4::PerformancePresetDefaultName;
static const int OPENQ4_PERFORMANCE_PRESET_MAX_SHADOW_UPDATES = 1024;
static const int OPENQ4_PERFORMANCE_PRESET_MIN_UPLOAD_FRAME_BUFFERS = 3;
static const int OPENQ4_PERFORMANCE_PRESET_MAX_UPLOAD_FRAME_BUFFERS = 8;
static const int OPENQ4_PERFORMANCE_PRESET_MAX_EMITTER_CHANNELS = 48;
static const int OPENQ4_PERFORMANCE_PRESET_UNLIMITED_BUDGET_RANK = 0x7fffffff;
static const int OPENQ4_PERFORMANCE_PRESET_UNKNOWN_SYSTEM_RAM_MB = openq4::PerformancePresetUnknownSystemRamMB;
static const int OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB = openq4::PerformancePresetUnknownVideoRamMB;
static const int OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_SYSTEM_RAM_MB = openq4::PerformancePresetMaxSystemRamMB;
static const int OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_VIDEO_RAM_MB = openq4::PerformancePresetMaxVideoRamMB;

static const auto& OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS = openq4::PerformancePresetTargets();
static const int OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT = openq4::PerformancePresetTargetCount;

static bool Common_PerformancePresetTargetIsDeclared( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return false;
	}
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		if ( idStr::Icmp( OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[i], name ) == 0 ) {
			return true;
		}
	}
	return false;
}

static const openQ4PerformancePreset_t *Common_FindPerformancePreset( const char *name ) {
 return name != NULL ? openq4::FindPerformancePreset(name) : NULL;
}

static const openQ4PerformancePreset_t *Common_DefaultPerformancePreset( void ) {
	return Common_FindPerformancePreset( OPENQ4_DEFAULT_PERFORMANCE_PRESET );
}

static void Common_BuildPerformancePresetNameList( idStr &names, const char *separator ) {
	names.Clear();
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
		if ( i > 0 ) {
			names += separator;
		}
		names += OPENQ4_PERFORMANCE_PRESETS[i].name;
	}
}

static void Common_PrintApplyPerformancePresetUsage( void ) {
	idStr names;
	Common_BuildPerformancePresetNameList( names, "|" );
	common->Printf( "Usage: applyPerformancePreset [%s]\n", names.c_str() );
}

static void Common_PrintAutoDetectPerformancePresetUsage( void ) {
	common->Printf( "Usage: autoDetectPerformancePreset\n" );
}

static bool Common_PerformancePresetTargetIsKnown( const char *name ) {
	return name != NULL && name[0] != '\0' && cvarSystem->Find( name ) != NULL;
}

static bool Common_PerformancePresetAllTargetsKnown( const char *presetName, bool quiet ) {
	bool allKnown = true;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		const char *cvarName = OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[i];
		if ( !Common_PerformancePresetTargetIsKnown( cvarName ) ) {
			if ( !quiet ) {
				common->Warning( "Performance preset '%s' references unknown cvar '%s'", presetName, cvarName );
			}
			allKnown = false;
		}
	}
	return allKnown;
}

static bool Common_SetPerformancePresetString( const char *presetName, const char *cvarName, const char *value, bool quiet ) {
	if ( !Common_PerformancePresetTargetIsDeclared( cvarName ) ) {
		if ( !quiet ) {
			common->Warning( "Performance preset '%s' writes undeclared cvar '%s'", presetName, cvarName != NULL ? cvarName : "" );
		}
		return false;
	}
	if ( !Common_PerformancePresetTargetIsKnown( cvarName ) ) {
		if ( !quiet ) {
			common->Warning( "Performance preset '%s' references unknown cvar '%s'", presetName, cvarName );
		}
		return false;
	}
	cvarSystem->SetCVarString( cvarName, value != NULL ? value : "", CVAR_ARCHIVE );
	const idCVar *cvar = cvarSystem->Find( cvarName );
	if ( cvar != NULL && idStr::Icmp( cvar->GetString(), value != NULL ? value : "" ) == 0 ) {
		return true;
	}
	if ( !quiet ) {
		common->Warning(
			"Performance preset '%s' could not set cvar '%s' to '%s' (actual '%s')",
			presetName,
			cvarName,
			value != NULL ? value : "",
			cvar != NULL ? cvar->GetString() : "<missing>" );
	}
	return false;
}

static bool Common_SetPerformancePresetInt( const char *presetName, const char *cvarName, int value, bool quiet ) {
	if ( !Common_PerformancePresetTargetIsDeclared( cvarName ) ) {
		if ( !quiet ) {
			common->Warning( "Performance preset '%s' writes undeclared cvar '%s'", presetName, cvarName != NULL ? cvarName : "" );
		}
		return false;
	}
	if ( !Common_PerformancePresetTargetIsKnown( cvarName ) ) {
		if ( !quiet ) {
			common->Warning( "Performance preset '%s' references unknown cvar '%s'", presetName, cvarName );
		}
		return false;
	}
	cvarSystem->SetCVarInteger( cvarName, value, CVAR_ARCHIVE );
	const idCVar *cvar = cvarSystem->Find( cvarName );
	if ( cvar != NULL && cvar->GetInteger() == value ) {
		return true;
	}
	if ( !quiet ) {
		common->Warning(
			"Performance preset '%s' could not set cvar '%s' to %d (actual '%s')",
			presetName,
			cvarName,
			value,
			cvar != NULL ? cvar->GetString() : "<missing>" );
	}
	return false;
}

struct openQ4PerformancePresetCVarBackup_t {
	const char *name;
	bool valid;
	int flags;
	idStr value;
};

static void Common_BackupPerformancePresetCVars( openQ4PerformancePresetCVarBackup_t backups[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] ) {
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		backups[i].name = OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[i];
		idCVar *cvar = cvarSystem->Find( backups[i].name );
		backups[i].valid = ( cvar != NULL );
		backups[i].flags = backups[i].valid ? cvar->GetFlags() : 0;
		backups[i].value = backups[i].valid ? cvar->GetString() : "";
	}
}

static void Common_RestorePerformancePresetCVarFlags( idCVar *cvar, int flags ) {
	if ( cvar == NULL ) {
		return;
	}

	cvar->RemoveFlag( CVAR_ALL );
	cvar->SetFlag( static_cast<cvarFlags_t>( flags ) );
}

static void Common_RestorePerformancePresetCVars( const openQ4PerformancePresetCVarBackup_t backups[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] ) {
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		idCVar *cvar = cvarSystem->Find( backups[i].name );
		if ( backups[i].valid ) {
			cvarSystem->SetCVarString( backups[i].name, backups[i].value.c_str(), CVAR_ARCHIVE );
			cvar = cvarSystem->Find( backups[i].name );
			Common_RestorePerformancePresetCVarFlags( cvar, backups[i].flags );
		} else if ( cvar != NULL ) {
			cvar->RemoveFlag( CVAR_ARCHIVE );
			cvar->ClearModified();
		}
	}
}

static void Common_RestorePerformancePresetModifiedFlags( int modifiedFlags ) {
	cvarSystem->ClearModifiedFlags( CVAR_ALL );
	if ( modifiedFlags != 0 ) {
		cvarSystem->SetModifiedFlags( modifiedFlags );
	}
}

static bool Common_ApplyPerformancePreset( const openQ4PerformancePreset_t &preset, bool quiet = false ) {
	if ( !Common_PerformancePresetAllTargetsKnown( preset.name, quiet ) ) {
		if ( !quiet ) {
			common->Printf( "Performance preset '%s' did not apply because one or more target cvars are unavailable.\n", preset.name );
		}
		return false;
	}

 openq4::PerformancePresetAssignments expansion; std::string expansionError;
 if (!openq4::ExpandPerformancePreset(preset,expansion,expansionError)) {
  if (!quiet) common->Warning("Performance preset '%s' could not expand: %s",preset.name,expansionError.c_str());
  return false;
 }

	openQ4PerformancePresetCVarBackup_t backups[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT];
	const int savedModifiedFlags = cvarSystem->GetModifiedFlags();
	Common_BackupPerformancePresetCVars( backups );

 bool applied = true;
 for (size_t i=0;i+1<expansion.size();++i) {
  const auto& assignment=expansion[i];
  if (const auto number=std::get_if<int>(&assignment.value))
   applied &= Common_SetPerformancePresetInt(preset.name,assignment.key,*number,quiet);
  else applied &= Common_SetPerformancePresetString(preset.name,assignment.key,std::get<std::string>(assignment.value).c_str(),quiet);
 }

	// Commit the public selection marker only after every profile target accepted
	// its value. Any unexpected normalization failure rolls the whole apply back.
	if ( applied ) {
		applied = Common_SetPerformancePresetString( preset.name, "com_performancePreset", preset.name, quiet );
	}
	if ( !applied ) {
		Common_RestorePerformancePresetCVars( backups );
		Common_RestorePerformancePresetModifiedFlags( savedModifiedFlags );
	}

	if ( !quiet && applied ) {
		common->Printf( "Applied performance preset '%s'. Run vid_restart for video/texture changes and s_restart for audio backend changes.\n", preset.name );
	} else if ( !quiet ) {
		common->Printf( "Performance preset '%s' did not apply cleanly and was rolled back; see warnings above.\n", preset.name );
	}

	return applied;
}

// Retain the stock console command, but never revive its separate resolution,
// texture, vsync and obsolete card-specific recipes.
void Com_ExecMachineSpec_f( const idCmdArgs &args ) {
 const auto *preset=openq4::PerformancePresetForMachineSpec(com_machineSpec.GetInteger());
 if(args.Argc()!=1||!preset){
  common->Printf("execMachineSpec requires no arguments and com_machineSpec 0..3. Settings were preserved.\n");
  return;
 }
 Common_ApplyPerformancePreset(*preset);
}

static int Common_SanitizePerformancePresetMemoryMB( int rawMegabytes, int fallbackMegabytes, int maxReasonableMegabytes ) {
 return openq4::SanitizePerformancePresetMemoryMB(rawMegabytes,fallbackMegabytes,maxReasonableMegabytes);
}

bool Common_CapturePerformancePresetSignals(openq4::PerformancePresetSignals& output,std::string& error) {
 openq4::PerformancePresetSignals signals;
 if (!renderSystem || !renderSystem->GetGLConfig().isInitialized) {
  error="Renderer capability observation is unavailable";return false;
 }
 const auto& config=renderSystem->GetGLConfig();
 signals.explicitLowPower=Common_HasExplicitLowPowerHostSignal();
 signals.raspberryPi=Common_HasRaspberryPiHostSignal();
 signals.steamDeck=idStr::Icmp(com_platformProfile.GetString(),"steamdeck")==0 || Common_HasSteamDeckHostSignal();
 signals.arm64=Common_HostCpuIsArm64();
#if defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE )
 signals.mobile=true;
#elif defined( __linux__ )
 signals.linuxHost=true;
#endif
 signals.appleGpu=RendererIsAppleGpu(config.renderer_string);
#if defined( USE_SDL3 )
 // Unlike the legacy platform getters, SDL reports 0 on query failure instead
 // of inventing 512/1024/2048 MiB. Use one observation on all supported hosts.
 signals.systemRamMB=SDL_GetSystemRAM();
#else
 signals.systemRamMB=Sys_GetSystemRam();
#endif
 signals.videoRamMB=config.dedicatedVideoMemoryMB;
 signals.gpuClass=config.gpuClass;
 signals.drawableWidth=config.vidWidth;signals.drawableHeight=config.vidHeight;
 // The retired GetCardCaps reports false unconditionally; observe the actual
 // live backend instead. Vulkan does not populate GL-specific capability bits.
 const bool vulkan=config.version_string && RendererNameContains(config.version_string,"Vulkan");
 signals.postAAAvailable=vulkan || (config.GLSLProgramAvailable && config.GLSL130Available && config.backendCaps.hasFBO);
 signals.modernEffects=signals.postAAAvailable && (vulkan || config.maxTextureSize>=4096);
 // Apple GL 2.1 has GLSL 1.20 and runs the classic material path well. Missing
 // SMAA/HDR/post support says nothing about its texture or MSAA performance.
 // Only a limited classic material pipeline/texture size warrants Minimum.
 const bool classicPrograms=config.GLSLProgramAvailable ||
  (config.ARBVertexProgramAvailable && config.ARBFragmentProgramAvailable);
 signals.legacyRenderer=!vulkan && (!classicPrograms || config.maxTextureSize<2048);
#if defined( USE_SDL3 )
 signals.logicalCpus=SDL_GetNumLogicalCPUCores();
 // The display the window is on, so a detected start can match its rate.
 signals.displayRefreshHz=openq4::DisplayRefreshHertz(Sys_SDL_GetWindowRefreshHz());
#endif
 output=signals;error.clear();return true;
}
static bool Common_DetectPerformancePreset( openQ4PerformancePreset_t &preset, idStr &reason, int *videoRamMB = NULL ) {
 openq4::PerformancePresetSignals signals;std::string error;
 if (!Common_CapturePerformancePresetSignals(signals,error)) {reason=error.c_str();return false;}
 const auto detected=openq4::DetectPerformancePreset(signals);
 if (videoRamMB!=NULL) *videoRamMB=detected.videoRamMB;
 if (!openq4::ResolveDetectedPerformancePreset(detected,preset)) {reason="detected profile is unavailable";return false;}
 using Reason=openq4::PerformancePresetReason;
 const char* policy="unknown hardware; conservative starting point";
 switch(detected.reason){
  case Reason::ExplicitLowPower:policy="explicit low-power request";break;
  case Reason::RaspberryPi:policy="Raspberry Pi host";break;
  case Reason::SteamDeck:policy="Steam Deck power budget";break;
  case Reason::Mobile:policy="mobile power budget";break;
  case Reason::LegacyRenderer:policy="limited active renderer capabilities";break;
  case Reason::Software:policy="software renderer";break;
  case Reason::Virtual:policy="virtual GPU";break;
  case Reason::LowMemory:policy="constrained memory";break;
  case Reason::ModestMemory:policy="modest or unknown system memory";break;
  case Reason::Dedicated:policy="dedicated GPU capacity; not a measured frame rate";break;
  case Reason::Shared:policy="shared-memory GPU budget";break;
  case Reason::Resolution:policy="drawable resolution budget";break;
  case Reason::Cpu:policy="limited or unknown CPU concurrency";break;
  case Reason::ArmBoard:policy="ARM board power budget";break;
  default:break;
 }
 reason=va("%s; GPU=%s, RAM=%d MiB, dedicated VRAM=%d MiB (0=unknown/shared), drawable=%dx%d, CPUs=%d, post AA=%d, display=%d Hz (0=unknown), frame cap=%d",
  policy,RendererGpuClassName(signals.gpuClass),detected.systemRamMB,detected.videoRamMB,
  signals.drawableWidth,signals.drawableHeight,signals.logicalCpus,preset.postAA,
  signals.displayRefreshHz,preset.maxFps);
 return true;
}

static bool Common_ApplyPerformancePresetCommand( const idCmdArgs &args, bool quiet = false ) {
	if ( args.Argc() > 2 ) {
		if ( !quiet ) {
			Common_PrintApplyPerformancePresetUsage();
			common->Printf( "Too many arguments for applyPerformancePreset.\n" );
		}
		return false;
	}

	const bool explicitPreset = args.Argc() > 1;
	const char *presetName = explicitPreset ? args.Argv( 1 ) : com_performancePreset.GetString();
	const openQ4PerformancePreset_t *preset = Common_FindPerformancePreset( presetName );
	if ( preset == NULL ) {
		if ( explicitPreset ) {
			if ( !quiet ) {
				Common_PrintApplyPerformancePresetUsage();
				common->Printf( "Unknown performance preset '%s'.\n", presetName != NULL ? presetName : "" );
			}
			return false;
		}

		const openQ4PerformancePreset_t *defaultPreset = Common_DefaultPerformancePreset();
		if ( defaultPreset == NULL ) {
			if ( !quiet ) {
				common->Printf( "Unknown selected performance preset '%s' and default preset '%s' is unavailable.\n", presetName != NULL ? presetName : "", OPENQ4_DEFAULT_PERFORMANCE_PRESET );
			}
			return false;
		}
		if ( !quiet ) {
			common->Printf( "Unknown selected performance preset '%s'; applying default preset '%s'.\n", presetName != NULL ? presetName : "", defaultPreset->name );
		}
		preset = defaultPreset;
	}

	return Common_ApplyPerformancePreset( *preset, quiet );
}

static void Com_ApplyPerformancePreset_f( const idCmdArgs &args ) {
	Common_ApplyPerformancePresetCommand( args );
}

static bool Common_AutoDetectPerformancePresetCommand( const idCmdArgs &args, bool quiet = false ) {
	if ( args.Argc() > 1 ) {
		if ( !quiet ) {
			Common_PrintAutoDetectPerformancePresetUsage();
			common->Printf( "Too many arguments for autoDetectPerformancePreset.\n" );
		}
		return false;
	}

	idStr reason;
	openQ4PerformancePreset_t preset;
	if ( !Common_DetectPerformancePreset( preset, reason ) ) {
		if ( !quiet ) common->Printf( "Auto-detect unavailable: %s. Settings were preserved.\n", reason.c_str() );
		return false;
	}

	if ( !quiet ) {
		common->Printf( "Auto-detected performance preset '%s' (%s).\n", preset.name, reason.c_str() );
	}
	return Common_ApplyPerformancePreset( preset, quiet );
}

static void Com_AutoDetectPerformancePreset_f( const idCmdArgs &args ) {
	Common_AutoDetectPerformancePresetCommand( args );
}

// The reporter-facing summary of the tier, video memory, preset and ambient
// floor behind the image (issue #73). Printed at every startup, and again after
// a first launch's detection replaces the bootstrap profile.
static void Common_PrintQualityProfile( bool firstLaunchBootstrap = false ) {
	if ( firstLaunchBootstrap ) {
		common->Printf( "Quality profile: first launch; bootstrap preset '%s' until the device is detected\n",
			com_performancePreset.GetString() );
		return;
	}
	common->Printf(
		"Quality profile: com_machineSpec=%d com_videoRam=%d com_performancePreset='%s' r_forceAmbient=%.3f\n",
		com_machineSpec.GetInteger(),
		com_videoRam.GetInteger(),
		com_performancePreset.GetString(),
		cvarSystem->GetCVarFloat( "r_forceAmbient" ) );
}

static bool Common_BootstrapStartupPerformancePreset(
	openQ4PerformancePresetCVarBackup_t bootstrap[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] ) {
	const auto *preset = Common_FindPerformancePreset( "minimum" );
	if ( preset == NULL || !Common_ApplyPerformancePreset( *preset, true ) ) return false;
	Common_BackupPerformancePresetCVars( bootstrap );
	return true;
}

#ifndef ID_DEDICATED
static bool Common_PerformancePresetValueChanged(
	const openQ4PerformancePresetCVarBackup_t before[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT], const char *name ) {
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		if ( idStr::Icmp( before[i].name, name ) != 0 ) {
			continue;
		}
		const idCVar *cvar = cvarSystem->Find( name );
		return before[i].valid && cvar != NULL && idStr::Icmp( before[i].value.c_str(), cvar->GetString() ) != 0;
	}
	return false;
}

/*
===============
Common_StartupPresetRestartCommands

What a first launch's detected preset needs restarted, given the values the
running devices were created with (openPR06 issue #61). Every other target
reaches them as it stands, as the Settings page applies it (settings-live-apply.md):
texture reduction and sampling reload the images they affect
(idImageManager::CheckCvars), image_ignoreHighQuality re-parses the materials
that read it, the upload stream resizes itself at BeginFrame, and the shadow,
post-processing and benchmark-budget cvars are read per frame. 3D views
multisample in render targets, so r_multiSamples needs a new window only where
the window itself carries the samples (OpenGL ES, or desktop OpenGL with
r_glWindowMultisample); Vulkan's swapchain is single-sample. A renderer module
selection still pending reloads through vid_restart. The sound device takes its
speaker layout and EFX when it opens.

The detection runs before any interface, game or menu media loads, so those load
once, under the detected settings. Until this, every first launch shut the
device down and brought it up again, whatever the preset changed.
===============
*/
static idStr Common_StartupPresetRestartCommands(
	const openQ4PerformancePresetCVarBackup_t before[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] ) {
	const auto api = R_RendererModule_GetStatus().activeApi;
	const bool windowCarriesSamples = api == RENDER_MODULE_API_GLES ||
		( ( api == RENDER_MODULE_API_GL || api == RENDER_MODULE_API_GL_MODULE ) &&
			( cvarSystem->GetCVarBool( "r_glWindowMultisample" ) || cvarSystem->GetCVarBool( "r_glesContext" ) ) );
	idStr commands;
	if ( R_RendererModule_SelectionReloadPending() ||
		( windowCarriesSamples && Common_PerformancePresetValueChanged( before, "r_multiSamples" ) ) ) {
		commands += "vid_restart\n";
	}
	if ( Common_PerformancePresetValueChanged( before, "s_numberOfSpeakers" ) ||
		Common_PerformancePresetValueChanged( before, "s_useEAXReverb" ) ) {
		commands += "s_restart\n";
	}
	return commands;
}

// First launch starts with a small bootstrap profile until a real device can be
// observed. Keep settings supplied by autoexec/launch options over that profile;
// a named profile is an explicit choice, including Minimum. Existing saved
// configurations never enter this path just because their spec marker is gone.
// restartCommands receives what the running devices cannot take as they stand.
static bool Common_ApplyStartupPerformancePreset(
	const openQ4PerformancePresetCVarBackup_t bootstrap[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT],
	const bool assigned[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT], idStr &restartCommands ) {
	restartCommands.Clear();
	idStr reason;
	bool explicitPreset = false;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		if ( assigned[i] && idStr::Icmp( bootstrap[i].name, "com_performancePreset" ) == 0 ) explicitPreset = true;
	}
	openQ4PerformancePreset_t detectedPreset;
	int detectedVideoRamMB = 0;
	const char *name = explicitPreset ? com_performancePreset.GetString() : "auto";
	const auto *preset = explicitPreset ? Common_FindPerformancePreset( name ) :
		( Common_DetectPerformancePreset( detectedPreset, reason, &detectedVideoRamMB ) ? &detectedPreset : NULL );
	if ( preset == NULL ) {
		common->Printf( "First-launch performance detection unavailable (requested '%s'): %s\n",
			name != NULL ? name : "", reason.c_str() );
		return false;
	}
	openQ4PerformancePresetCVarBackup_t configured[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT];
	Common_BackupPerformancePresetCVars( configured );
	const int modifiedFlags = cvarSystem->GetModifiedFlags();
	if ( !Common_ApplyPerformancePreset( *preset, true ) ) return false;
	bool restored = true;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		const auto &value = configured[i];
		if ( idStr::Icmp( value.name, "com_performancePreset" ) == 0 ) continue;
		if ( value.valid && ( assigned[i] || value.value != bootstrap[i].value || Common_HasStartupVariable( value.name ) ) ) {
			restored &= Common_SetPerformancePresetString( preset->name, value.name, value.value.c_str(), false );
		}
	}
	if ( !restored ) {
		Common_RestorePerformancePresetCVars( configured );
		Common_RestorePerformancePresetModifiedFlags( modifiedFlags );
		return false;
	}
	// The bootstrap ran before a device existed; record what the device reported.
	if ( detectedVideoRamMB > 0 ) com_videoRam.SetInteger( detectedVideoRamMB );
	restartCommands = Common_StartupPresetRestartCommands( configured );
	common->Printf( "First-launch performance preset '%s'%s%s; preserving configured overrides.\n",
		preset->name, reason.c_str()[0] == '\0' ? "" : ": ", reason.c_str() );
	Common_PrintQualityProfile();
	return true;
}
#endif // !ID_DEDICATED

static const char *commonCommandCompletionMatch = NULL;
static bool commonCommandCompletionFound = false;

/*
==============================================================================
The system check (PerformancePresetCheck.h). com_performancePresetCheck holds
the preset system version this configuration last checked: the first launch's
detection records it, as does any answer to the check. The session asks
Common_PerformancePresetCheckDue before the main menu first opens.
==============================================================================
*/

static int Common_PerformancePresetTier( const char *name ) {
	const auto &presets = openq4::PerformancePresets();
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
		if ( name != NULL && idStr::Icmp( presets[i].name, name ) == 0 ) {
			return i;
		}
	}
	return -1;
}

// The settings applying `preset` would change: each target whose live value differs.
static int Common_PerformancePresetDifferences( const openQ4PerformancePreset_t &preset ) {
	openq4::PerformancePresetAssignments expansion;
	std::string error;
	if ( !openq4::ExpandPerformancePreset( preset, expansion, error ) ) {
		return OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT;
	}
	int differences = 0;
	for ( const auto &assignment : expansion ) {
		const idCVar *cvar = cvarSystem->Find( assignment.key );
		if ( cvar == NULL ) {
			++differences;
		} else if ( const auto number = std::get_if<int>( &assignment.value ) ) {
			differences += cvar->GetInteger() != *number;
		} else {
			differences += idStr::Icmp( cvar->GetString(), std::get<std::string>( assignment.value ).c_str() ) != 0;
		}
	}
	return differences;
}

static bool Common_DetectPerformancePresetCheck( openq4::PerformancePresetCheck &check, openQ4PerformancePreset_t &resolved, std::string &error ) {
	openq4::PerformancePresetSignals signals;
	if ( !Common_CapturePerformancePresetSignals( signals, error ) ) {
		return false;
	}
	const auto detected = openq4::DetectPerformancePreset( signals );
	if ( !openq4::ResolveDetectedPerformancePreset( detected, resolved ) ) {
		error = "detected profile is unavailable";
		return false;
	}
	openq4::PerformancePresetCheck found;
	found.stored = com_performancePresetCheck.GetString();
	found.version = openq4::PerformancePresetSystemVersion();
	found.neverChecked = found.stored.empty();
	found.current = com_performancePreset.GetString();
	found.recommended = resolved.name;
	found.currentTier = Common_PerformancePresetTier( com_performancePreset.GetString() );
	found.recommendedTier = Common_PerformancePresetTier( resolved.name );
	found.differences = Common_PerformancePresetDifferences( resolved );
	found.matches = found.differences == 0;
	const auto &config = renderSystem->GetGLConfig();
	found.adapter = config.renderer_string != NULL ? config.renderer_string : "";
	found.gpuClass = signals.gpuClass;
	found.reason = detected.reason;
	found.systemRamMB = detected.systemRamMB;
	found.videoRamMB = detected.videoRamMB;
	found.logicalCpus = signals.logicalCpus;
	found.drawableWidth = signals.drawableWidth;
	found.drawableHeight = signals.drawableHeight;
	found.displayRefreshHz = signals.displayRefreshHz;
	found.maxFps = resolved.maxFps;
	found.postAA = resolved.postAA;
	idStr reason;
	openQ4PerformancePreset_t again;
	if ( Common_DetectPerformancePreset( again, reason ) ) {
		found.summary = reason.c_str();
	}
	check = std::move( found );
	error.clear();
	return true;
}

bool Common_PerformancePresetCheckDue() {
#ifdef ID_DEDICATED
	return false;
#else
	if ( cvarSystem->GetCVarBool( "net_serverDedicated" ) || com_editorActive || com_skipRenderer.GetBool() ) {
		return false;
	}
	// A pending settings recovery owns the display and preset fields first.
	if ( UI_SettingsStartupActive() || UI_SettingsRecoveryPending() ) {
		return false;
	}
	return idStr::Cmp( com_performancePresetCheck.GetString(), openq4::PerformancePresetSystemVersion().c_str() ) != 0;
#endif
}

bool Common_DescribePerformancePresetCheck( openq4::PerformancePresetCheck &check, std::string &error ) {
	openQ4PerformancePreset_t resolved;
	return Common_DetectPerformancePresetCheck( check, resolved, error );
}

void Common_RecordPerformancePresetCheck( const char *answer ) {
	const std::string version = openq4::PerformancePresetSystemVersion();
	common->Printf( "Performance preset check: recorded version %s (was '%s'; %s)\n", version.c_str(),
		com_performancePresetCheck.GetString(), answer != NULL ? answer : "recorded" );
	com_performancePresetCheck.SetString( version.c_str() );
}

void Common_ClearPerformancePresetCheck() {
	com_performancePresetCheck.SetString( "" );
}

bool Common_ApplyPerformancePresetCheck( bool &changed, std::string &error, std::string &restartCommands ) {
	changed = false;
	restartCommands.clear();
	openq4::PerformancePresetCheck check;
	openQ4PerformancePreset_t resolved;
	if ( !Common_DetectPerformancePresetCheck( check, resolved, error ) ) {
		common->Printf( "Performance preset check: detection unavailable (%s); settings were preserved\n", error.c_str() );
		return false;
	}
	// what the renderer and the sound device are running with
	openQ4PerformancePresetCVarBackup_t before[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT];
	Common_BackupPerformancePresetCVars( before );
	if ( !Common_ApplyPerformancePreset( resolved, true ) ) {
		error = "the detected preset did not apply; settings were preserved";
		common->Printf( "Performance preset check: %s\n", error.c_str() );
		return false;
	}
	changed = check.differences > 0;
	// The detection observed this device; record what it reported, as the
	// first launch does.
	if ( check.videoRamMB > 0 ) {
		com_videoRam.SetInteger( check.videoRamMB );
	}
	common->Printf( "Performance preset check: applied '%s' (%d setting%s changed; %s)\n", resolved.name,
		check.differences, check.differences == 1 ? "" : "s", check.summary.c_str() );
	Common_RecordPerformancePresetCheck( "applied the recommendation" );
#ifndef ID_DEDICATED
	// The check used to restart the renderer and the sound device whatever
	// had changed: a new window and device, every image and font loaded again
	// and every menu document rebuilt, seconds of black between the check and
	// the main menu. A preset's settings apply to running devices, as the
	// Settings page applies them and as a first launch does; restart only
	// what the same rule says cannot take them.
	restartCommands = Common_StartupPresetRestartCommands( before ).c_str();
#endif
	return true;
}

static void Common_CommandCompletionFindCallback( const char *name ) {
	if ( commonCommandCompletionMatch != NULL && idStr::Icmp( name, commonCommandCompletionMatch ) == 0 ) {
		commonCommandCompletionFound = true;
	}
}

static bool Common_CommandIsRegistered( const char *name ) {
	commonCommandCompletionMatch = name;
	commonCommandCompletionFound = false;
	cmdSystem->CommandCompletion( Common_CommandCompletionFindCallback );
	commonCommandCompletionMatch = NULL;
	return commonCommandCompletionFound;
}

static bool Common_ValidatePerformancePresetTargetCVars( void ) {
	bool passed = true;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		const char *cvarName = OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[i];
		if ( !Common_PerformancePresetTargetIsKnown( cvarName ) ) {
			common->Printf( "PerformancePreset self-test failed: target cvar '%s' is not registered\n", cvarName );
			passed = false;
		}
		for ( int j = i + 1; j < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++j ) {
			const char *otherCvarName = OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[j];
			if ( idStr::Icmp( cvarName, otherCvarName ) == 0 ) {
				common->Printf( "PerformancePreset self-test failed: duplicate target cvar '%s'\n", cvarName );
				passed = false;
			}
		}
	}
	return passed;
}

static bool Common_ValidatePerformancePresetCVarsRestored( const openQ4PerformancePresetCVarBackup_t backups[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] ) {
	bool passed = true;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		idCVar *cvar = cvarSystem->Find( backups[i].name );
		if ( backups[i].valid ) {
			if ( cvar == NULL ) {
				common->Printf( "PerformancePreset self-test failed: restore lost cvar '%s'\n", backups[i].name );
				passed = false;
				continue;
			}
			if ( idStr::Icmp( cvar->GetString(), backups[i].value.c_str() ) != 0 ) {
				common->Printf(
					"PerformancePreset self-test failed: restore left %s as '%s', expected '%s'\n",
					backups[i].name,
					cvar->GetString(),
					backups[i].value.c_str() );
				passed = false;
			}
			if ( cvar->GetFlags() != backups[i].flags ) {
				common->Printf(
					"PerformancePreset self-test failed: restore left %s flags 0x%x, expected 0x%x\n",
					backups[i].name,
					cvar->GetFlags(),
					backups[i].flags );
				passed = false;
			}
		} else if ( cvar != NULL && ( cvar->GetFlags() & CVAR_ARCHIVE ) != 0 ) {
			common->Printf( "PerformancePreset self-test failed: restore left newly-created cvar '%s' archived\n", backups[i].name );
			passed = false;
		}
	}
	return passed;
}

static bool Common_CheckPerformancePresetString( const char *presetName, const char *cvarName, const char *expected ) {
	idCVar *cvar = cvarSystem->Find( cvarName );
	if ( cvar == NULL ) {
		common->Printf( "PerformancePreset self-test failed: %s did not create/find cvar %s\n", presetName, cvarName );
		return false;
	}
	if ( idStr::Icmp( cvar->GetString(), expected ) != 0 ) {
		common->Printf(
			"PerformancePreset self-test failed: %s set %s to '%s', expected '%s'\n",
			presetName,
			cvarName,
			cvar->GetString(),
			expected );
		return false;
	}
	return true;
}

static bool Common_CheckPerformancePresetInt( const char *presetName, const char *cvarName, int expected ) {
	idCVar *cvar = cvarSystem->Find( cvarName );
	if ( cvar == NULL ) {
		common->Printf( "PerformancePreset self-test failed: %s did not create/find cvar %s\n", presetName, cvarName );
		return false;
	}
	if ( cvar->GetInteger() != expected ) {
		common->Printf(
			"PerformancePreset self-test failed: %s set %s to %d, expected %d\n",
			presetName,
			cvarName,
			cvar->GetInteger(),
			expected );
		return false;
	}
	return true;
}

static bool Common_CheckPerformancePresetTargetsArchived( const char *presetName ) {
	bool passed = true;
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT; ++i ) {
		const char *cvarName = OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS[i];
		const idCVar *cvar = cvarSystem->Find( cvarName );
		if ( cvar == NULL || ( cvar->GetFlags() & CVAR_ARCHIVE ) == 0 ) {
			common->Printf( "PerformancePreset self-test failed: %s did not archive cvar %s\n", presetName, cvarName );
			passed = false;
		}
	}
	return passed;
}

// A preset names one sample count on every renderer: the Vulkan renderer draws
// at most 8, so no preset asks for more (FPS-05). 16 stays a manual OpenGL choice.
static bool Common_PerformancePresetMultiSamplesAreValid( int samples ) {
	return samples == 0 || samples == 2 || samples == 4 || samples == 8;
}

static bool Common_PerformancePresetBenchmarkNameIsValid( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return false;
	}
	return idStr::Icmp( name, "low" ) == 0 ||
		idStr::Icmp( name, "baseline" ) == 0 ||
		idStr::Icmp( name, "modern" ) == 0 ||
		idStr::Icmp( name, "high-end" ) == 0;
}

static bool Common_PerformancePresetIsNamed( const openQ4PerformancePreset_t &preset, const char *name ) {
	return preset.name != NULL && name != NULL && idStr::Icmp( preset.name, name ) == 0;
}

static int Common_PerformancePresetBudgetRank( int value ) {
	return value == 0 ? OPENQ4_PERFORMANCE_PRESET_UNLIMITED_BUDGET_RANK : value;
}

static bool Common_PerformancePresetCheckExpectedInt( const openQ4PerformancePreset_t &preset, const char *fieldName, int value, int expected ) {
	if ( value == expected ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s is %d, expected %d\n", preset.name, fieldName, value, expected );
	return false;
}

static bool Common_PerformancePresetCheckIntAtLeast( const openQ4PerformancePreset_t &preset, const char *fieldName, int value, int minimum ) {
	if ( value >= minimum ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s is %d, expected at least %d\n", preset.name, fieldName, value, minimum );
	return false;
}

static bool Common_PerformancePresetCheckIntAtMost( const openQ4PerformancePreset_t &preset, const char *fieldName, int value, int maximum ) {
	if ( value <= maximum ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s is %d, expected at most %d\n", preset.name, fieldName, value, maximum );
	return false;
}

static bool Common_PerformancePresetCheckBenchmarkPreset( const openQ4PerformancePreset_t &preset, const char *expected ) {
	if ( preset.rendererBenchmarkPreset != NULL && expected != NULL && idStr::Icmp( preset.rendererBenchmarkPreset, expected ) == 0 ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s renderer benchmark preset is '%s', expected '%s'\n", preset.name, preset.rendererBenchmarkPreset != NULL ? preset.rendererBenchmarkPreset : "", expected != NULL ? expected : "" );
	return false;
}

static bool Common_PerformancePresetCheckRestoredAudio( const openQ4PerformancePreset_t &preset ) {
	bool passed = true;
	// The speaker layout is the output device's, not a performance tier's.
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_numberOfSpeakers", preset.numberOfSpeakers, 0 );
	// Room reverb is part of the authored mix; every tier keeps it.
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_useEAXReverb", preset.useEAXReverb, 1 );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_maxEmitterChannels", preset.maxEmitterChannels, OPENQ4_PERFORMANCE_PRESET_MAX_EMITTER_CHANNELS );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_maxSoundsPerShader", preset.maxSoundsPerShader, 0 );
	return passed;
}

static bool Common_ValidatePerformancePresetIntent( const openQ4PerformancePreset_t &preset ) {
	bool passed = true;

	// Enhanced is the affordable modern-effects tier; lower tiers retain stencil.
	// Each tier names one level of the shadow ladder (PerformancePreset.h), which
	// carries every shadow value: none for the three tiers for the documented
	// minimum hardware and below, Quake 4's stencil shadows for Performance and
	// Balanced, and one shadow-map level for each of the four modern tiers.
	const bool shadowMapTier = Common_PerformancePresetIsNamed( preset, "enhanced" ) || Common_PerformancePresetIsNamed( preset, "quality" ) || Common_PerformancePresetIsNamed( preset, "ultra" ) || Common_PerformancePresetIsNamed( preset, "maximum" );
	const bool shadowlessTier = Common_PerformancePresetIsNamed( preset, "minimum" ) || Common_PerformancePresetIsNamed( preset, "lowpower" )
		|| Common_PerformancePresetIsNamed( preset, "low" );
	const int expectedShadowQuality = shadowlessTier ? openq4::ShadowQualityOff
		: !shadowMapTier ? openq4::ShadowQualityOriginal
		: Common_PerformancePresetIsNamed( preset, "enhanced" ) ? openq4::ShadowQualityLow
		: Common_PerformancePresetIsNamed( preset, "quality" ) ? openq4::ShadowQualityMedium
		: Common_PerformancePresetIsNamed( preset, "ultra" ) ? openq4::ShadowQualityHigh
		: openq4::ShadowQualityUltra;
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "shadow level", preset.shadowQuality, expectedShadowQuality );
	// A shadow-map budget makes moving shadows stale: the tiers that draw
	// shadow maps leave it unlimited.
	if ( shadowMapTier ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_shadowMapMaxUpdatesPerView", preset.shadowMapMaxUpdates, 0 );
	}
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_bloom", preset.bloom, shadowMapTier ? 1 : 0 );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_ssao", preset.ssao, shadowMapTier ? 1 : 0 );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_hdrToneMap", preset.hdrToneMap, shadowMapTier ? 1 : 0 );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_motionBlur", preset.motionBlur, Common_PerformancePresetIsNamed( preset, "maximum" ) ? 1 : 0 );
	// The game's depth of field (weapon wheel, scripted cinematics) belongs to
	// the top half of the ladder, the same tiers as the modern effects.
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_depthOfField", preset.depthOfField, shadowMapTier ? 1 : 0 );
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_crt", preset.crt, 0 );
	// The shadowless tiers also skip the light-grid indirect pass; Performance
	// restores it, and every tier above it keeps it.
	passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_useLightGrid", preset.useLightGrid, shadowlessTier ? 0 : 1 );

	if ( shadowlessTier ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_maxfps", preset.maxFps, Common_PerformancePresetIsNamed( preset, "low" ) ? 60 : 30 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 0 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "low" );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_downSize", preset.downSize, 1 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_ignoreHighQuality", preset.ignoreHighQuality, 1 );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "s_maxSoundsPerShader", preset.maxSoundsPerShader, 1 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_numberOfSpeakers", preset.numberOfSpeakers, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_useEAXReverb", preset.useEAXReverb, 1 );
		passed &= Common_PerformancePresetCheckIntAtMost( preset, "s_maxEmitterChannels", preset.maxEmitterChannels, 32 );
		passed &= Common_PerformancePresetCheckIntAtMost( preset, "r_rendererUploadMegs", preset.uploadMegs, 8 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_rendererUploadFrameBuffers", preset.uploadFrameBuffers, OPENQ4_PERFORMANCE_PRESET_MIN_UPLOAD_FRAME_BUFFERS );
	} else if ( Common_PerformancePresetIsNamed( preset, "performance" ) ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 1 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "baseline" );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 1 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_downSize", preset.downSize, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_ignoreHighQuality", preset.ignoreHighQuality, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_numberOfSpeakers", preset.numberOfSpeakers, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "s_useEAXReverb", preset.useEAXReverb, 1 );
		passed &= Common_PerformancePresetCheckIntAtMost( preset, "s_maxEmitterChannels", preset.maxEmitterChannels, 40 );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "r_rendererUploadMegs", preset.uploadMegs, 16 );
	} else if ( Common_PerformancePresetIsNamed( preset, "balanced" ) ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 2 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "baseline" );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "r_multiSamples", preset.multiSamples, 2 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 1 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_downSize", preset.downSize, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_ignoreHighQuality", preset.ignoreHighQuality, 0 );
		passed &= Common_PerformancePresetCheckRestoredAudio( preset );
	} else if ( Common_PerformancePresetIsNamed( preset, "enhanced" ) ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 2 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "modern" );
		// FPS-02 Enhanced holds 144 Hz: SMAA high instead of MSAA.
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 0 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 2 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_maxfps", preset.maxFps, 144 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_anisotropy", preset.anisotropy, 16 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_ssaoSamples", preset.ssaoSamples, 12 );
		passed &= Common_PerformancePresetCheckRestoredAudio( preset );
	} else if ( Common_PerformancePresetIsNamed( preset, "quality" ) ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 3 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "modern" );
		// FPS-02 Quality holds 100 Hz with every light class shadow-mapped.
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 2 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_anisotropy", preset.anisotropy, 16 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_usePrecompressedTextures", preset.usePrecompressedTextures, 1 );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "r_rendererUploadMegs", preset.uploadMegs, 32 );
		passed &= Common_PerformancePresetCheckRestoredAudio( preset );
	} else if ( Common_PerformancePresetIsNamed( preset, "ultra" ) ) {
		// FPS-02 Ultra: the best image that holds 75 Hz on the reference machine.
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 3 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "high-end" );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 4 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_anisotropy", preset.anisotropy, 16 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 3 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_ssaoSamples", preset.ssaoSamples, 32 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_usePrecompressedTextures", preset.usePrecompressedTextures, 1 );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "r_rendererUploadMegs", preset.uploadMegs, 32 );
		passed &= Common_PerformancePresetCheckRestoredAudio( preset );
	} else if ( Common_PerformancePresetIsNamed( preset, "maximum" ) ) {
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "com_machineSpec", preset.machineSpec, 3 );
		passed &= Common_PerformancePresetCheckBenchmarkPreset( preset, "high-end" );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_multiSamples", preset.multiSamples, 8 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_anisotropy", preset.anisotropy, 16 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_postAA", preset.postAA, 3 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_ssaoSamples", preset.ssaoSamples, 32 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_bloomMipCount", preset.bloomMipCount, 5 );
		passed &= Common_PerformancePresetCheckExpectedInt( preset, "r_motionBlurSamples", preset.motionBlurSamples, 16 );

		passed &= Common_PerformancePresetCheckExpectedInt( preset, "image_usePrecompressedTextures", preset.usePrecompressedTextures, 1 );
		passed &= Common_PerformancePresetCheckIntAtLeast( preset, "r_rendererUploadMegs", preset.uploadMegs, 32 );
		passed &= Common_PerformancePresetCheckRestoredAudio( preset );
	} else {
		common->Printf( "PerformancePreset self-test failed: %s has no intent validation branch\n", preset.name );
		passed = false;
	}

	return passed;
}

// The shadow ladder: off and original draw no shadow maps, every later level
// does, no level asks for less than the one before, and each shadow-map level
// reads back as itself (the menu's Shadows choice shows a level by that match).
static bool Common_ValidateShadowQualityLadder( void ) {
	bool passed = true;
	const auto &levels = openq4::ShadowQualities();
	for ( int i = 0; i < openq4::ShadowQualityCount; ++i ) {
		const openq4::ShadowQuality &level = levels[i];
		const bool valid = level.name != NULL && level.name[0] != '\0'
			&& level.shadows == ( i == openq4::ShadowQualityOff ? 0 : 1 )
			&& level.useShadowMap == ( i >= openq4::ShadowQualityLow ? 1 : 0 )
			&& ( level.pointLights == 0 || level.pointLights == 1 )
			&& level.size >= 128 && level.size <= 4096
			&& level.pointSize >= 128 && level.pointSize <= 2048
			&& ( level.filterTaps == 1 || level.filterTaps == 5 || level.filterTaps == 9 || level.filterTaps == 13 )
			&& ( level.pointFilterTaps == 1 || level.pointFilterTaps == 5 || level.pointFilterTaps == 9 || level.pointFilterTaps == 13 )
			&& level.filterMode >= 0 && level.filterMode <= 2
			&& level.pointFilterMode >= 0 && level.pointFilterMode <= 1
			&& level.atlasSize >= 2048 && level.atlasSize <= 16384
			&& ( level.csm == 0 || level.csm == 1 ) && ( level.projectedCSM == 0 || level.projectedCSM == 1 )
			// a cascaded light takes a 2x2 block of cells: the atlas holds one
			&& level.atlasSize >= level.size * ( level.csm != 0 ? 2 : 1 );
		if ( !valid ) {
			common->Printf( "PerformancePreset self-test failed: shadow level %d has out-of-range values\n", i );
			passed = false;
		}
		if ( openq4::ShadowQualityFor( level ) != i ) {
			common->Printf( "PerformancePreset self-test failed: shadow level %d reads back as %d\n", i, openq4::ShadowQualityFor( level ) );
			passed = false;
		}
		if ( i >= openq4::ShadowQualityMedium ) {
			const openq4::ShadowQuality &previous = levels[i - 1];
			if ( level.size < previous.size || level.pointSize < previous.pointSize || level.filterTaps < previous.filterTaps
					|| level.pointFilterTaps < previous.pointFilterTaps || level.filterMode < previous.filterMode
					|| level.pointFilterMode < previous.pointFilterMode || level.atlasSize < previous.atlasSize
					|| level.pointLights < previous.pointLights || level.csm < previous.csm ) {
				common->Printf( "PerformancePreset self-test failed: shadow level %s asks for less than %s\n", level.name, previous.name );
				passed = false;
			}
		}
	}
	// A mix no level names is custom, never the nearest level.
	openq4::ShadowQuality mixed = levels[openq4::ShadowQualityMedium];
	mixed.filterTaps = 13;
	if ( openq4::ShadowQualityFor( mixed ) != -1 ) {
		common->Printf( "PerformancePreset self-test failed: a custom shadow mix reads back as a level\n" );
		passed = false;
	}
	return passed;
}

static bool Common_PerformancePresetCheckNonDecreasingInt( const openQ4PerformancePreset_t &previousPreset, const openQ4PerformancePreset_t &preset, const char *fieldName, int previousValue, int value ) {
	if ( value >= previousValue ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s %d is below %s %d\n", preset.name, fieldName, value, previousPreset.name, previousValue );
	return false;
}

static bool Common_PerformancePresetCheckNonDecreasingBudget( const openQ4PerformancePreset_t &previousPreset, const openQ4PerformancePreset_t &preset, const char *fieldName, int previousValue, int value ) {
	if ( Common_PerformancePresetBudgetRank( value ) >= Common_PerformancePresetBudgetRank( previousValue ) ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s budget %d is below %s %d (0 means unlimited)\n", preset.name, fieldName, value, previousPreset.name, previousValue );
	return false;
}

static bool Common_PerformancePresetCheckNonIncreasingInt( const openQ4PerformancePreset_t &previousPreset, const openQ4PerformancePreset_t &preset, const char *fieldName, int previousValue, int value ) {
	if ( value <= previousValue ) {
		return true;
	}
	common->Printf( "PerformancePreset self-test failed: %s %s %d is above %s %d\n", preset.name, fieldName, value, previousPreset.name, previousValue );
	return false;
}

static bool Common_ValidatePerformancePresetProgression( void ) {
	bool passed = true;
	for ( int i = 1; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
		const openQ4PerformancePreset_t &previousPreset = OPENQ4_PERFORMANCE_PRESETS[i - 1];
		const openQ4PerformancePreset_t &preset = OPENQ4_PERFORMANCE_PRESETS[i];

		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "com_machineSpec", previousPreset.machineSpec, preset.machineSpec );
		// Entering the shadow-mapped tiers may trade MSAA for the modern effects
		// (FPS-02: Enhanced spends its 144 Hz budget on them and keeps SMAA high);
		// within a renderer class sample counts only rise.
		if ( ( previousPreset.shadowQuality >= openq4::ShadowQualityLow ) == ( preset.shadowQuality >= openq4::ShadowQualityLow ) ) {
			passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_multiSamples", previousPreset.multiSamples, preset.multiSamples );
		}
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_postAA", previousPreset.postAA, preset.postAA );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "com_maxfps", previousPreset.maxFps, preset.maxFps );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "image_anisotropy", previousPreset.anisotropy, preset.anisotropy );
		passed &= Common_PerformancePresetCheckNonDecreasingBudget( previousPreset, preset, "image_downSizeLimit", previousPreset.downSizeLimit, preset.downSizeLimit );
		passed &= Common_PerformancePresetCheckNonDecreasingBudget( previousPreset, preset, "s_maxSoundsPerShader", previousPreset.maxSoundsPerShader, preset.maxSoundsPerShader );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "shadow level", previousPreset.shadowQuality, preset.shadowQuality );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_useLightGrid", previousPreset.useLightGrid, preset.useLightGrid );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_ssaoSamples", previousPreset.ssaoSamples, preset.ssaoSamples );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_bloomMipCount", previousPreset.bloomMipCount, preset.bloomMipCount );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_motionBlurSamples", previousPreset.motionBlurSamples, preset.motionBlurSamples );
		passed &= Common_PerformancePresetCheckNonDecreasingBudget( previousPreset, preset, "r_shadowMapMaxUpdatesPerView", previousPreset.shadowMapMaxUpdates, preset.shadowMapMaxUpdates );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_rendererUploadMegs", previousPreset.uploadMegs, preset.uploadMegs );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "r_rendererUploadFrameBuffers", previousPreset.uploadFrameBuffers, preset.uploadFrameBuffers );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "s_numberOfSpeakers", previousPreset.numberOfSpeakers, preset.numberOfSpeakers );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "s_useEAXReverb", previousPreset.useEAXReverb, preset.useEAXReverb );
		passed &= Common_PerformancePresetCheckNonDecreasingInt( previousPreset, preset, "s_maxEmitterChannels", previousPreset.maxEmitterChannels, preset.maxEmitterChannels );

		passed &= Common_PerformancePresetCheckNonIncreasingInt( previousPreset, preset, "image_downSize", previousPreset.downSize, preset.downSize );
		passed &= Common_PerformancePresetCheckNonIncreasingInt( previousPreset, preset, "image_ignoreHighQuality", previousPreset.ignoreHighQuality, preset.ignoreHighQuality );
		passed &= Common_PerformancePresetCheckNonIncreasingInt( previousPreset, preset, "image_usePrecompressedTextures", previousPreset.usePrecompressedTextures, preset.usePrecompressedTextures );
	}
	return passed;
}

static bool Common_ValidatePerformancePresetDefinition( const openQ4PerformancePreset_t &preset ) {
	bool passed = true;
	if ( preset.name == NULL || preset.name[0] == '\0' || Common_FindPerformancePreset( preset.name ) != &preset ) {
		common->Printf( "PerformancePreset self-test failed: invalid preset name\n" );
		passed = false;
	}
	if ( !Common_PerformancePresetBenchmarkNameIsValid( preset.rendererBenchmarkPreset ) ) {
		common->Printf( "PerformancePreset self-test failed: %s uses invalid renderer benchmark preset '%s'\n", preset.name, preset.rendererBenchmarkPreset );
		passed = false;
	}
	if ( preset.machineSpec < 0 || preset.machineSpec > 3 ||
		 !Common_PerformancePresetMultiSamplesAreValid( preset.multiSamples ) ||
		 preset.postAA < 0 || preset.postAA > 4 ||
		 preset.maxFps < 0 || preset.maxFps > 1000 ||
		 preset.anisotropy < 1 || preset.anisotropy > 16 ||
		 preset.downSizeLimit < 0 ||
		 ( preset.downSize != 0 && preset.downSize != 1 ) ||
		 ( preset.ignoreHighQuality != 0 && preset.ignoreHighQuality != 1 ) ||
		 preset.usePrecompressedTextures < 0 || preset.usePrecompressedTextures > 2 ||
		 preset.maxSoundsPerShader < 0 ||
		 preset.shadowQuality < 0 || preset.shadowQuality >= openq4::ShadowQualityCount ||
		 preset.ssaoSamples < 4 || preset.ssaoSamples > 32 ||
		 preset.bloomMipCount < 1 || preset.bloomMipCount > 5 ||
		 preset.motionBlurSamples < 1 || preset.motionBlurSamples > 16 ||

		 preset.shadowMapMaxUpdates < 0 || preset.shadowMapMaxUpdates > OPENQ4_PERFORMANCE_PRESET_MAX_SHADOW_UPDATES ||
		 ( preset.bloom != 0 && preset.bloom != 1 ) ||
		 ( preset.ssao != 0 && preset.ssao != 1 ) ||
		 ( preset.hdrToneMap != 0 && preset.hdrToneMap != 1 ) ||
		 ( preset.motionBlur != 0 && preset.motionBlur != 1 ) ||
		 ( preset.depthOfField != 0 && preset.depthOfField != 1 ) ||
		 ( preset.crt != 0 && preset.crt != 1 ) ||
		 ( preset.useLightGrid != 0 && preset.useLightGrid != 1 ) ||
		 preset.uploadMegs < 1 || preset.uploadMegs > 128 ||
		 preset.uploadFrameBuffers < OPENQ4_PERFORMANCE_PRESET_MIN_UPLOAD_FRAME_BUFFERS || preset.uploadFrameBuffers > OPENQ4_PERFORMANCE_PRESET_MAX_UPLOAD_FRAME_BUFFERS ||
		 ( preset.numberOfSpeakers != 0 && preset.numberOfSpeakers != 2 && preset.numberOfSpeakers != 6 ) ||
		 ( preset.useEAXReverb != 0 && preset.useEAXReverb != 1 ) ||
		 preset.maxEmitterChannels <= 0 || preset.maxEmitterChannels > OPENQ4_PERFORMANCE_PRESET_MAX_EMITTER_CHANNELS ) {
		common->Printf( "PerformancePreset self-test failed: %s has out-of-range values\n", preset.name );
		passed = false;
	}
	passed &= Common_ValidatePerformancePresetIntent( preset );
	return passed;
}

static bool Common_ValidatePerformancePresetNameList( const char *listName, const char **names, bool defaultMustBeFirst ) {
	bool passed = true;
	int argCount = 0;
	for ( ; names[argCount] != NULL; ++argCount ) {
		if ( argCount >= OPENQ4_PERFORMANCE_PRESET_COUNT ) {
			common->Printf( "PerformancePreset self-test failed: %s has more entries than preset definitions\n", listName );
			passed = false;
			continue;
		}
		if ( Common_FindPerformancePreset( names[argCount] ) == NULL ) {
			common->Printf( "PerformancePreset self-test failed: %s entry %d is unknown preset '%s'\n", listName, argCount, names[argCount] );
			passed = false;
		}
		for ( int j = 0; j < argCount; ++j ) {
			if ( idStr::Icmp( names[j], names[argCount] ) == 0 ) {
				common->Printf( "PerformancePreset self-test failed: duplicate %s entry '%s'\n", listName, names[argCount] );
				passed = false;
			}
		}
	}
	if ( argCount != OPENQ4_PERFORMANCE_PRESET_COUNT ) {
		common->Printf( "PerformancePreset self-test failed: %s has %d entries for %d preset definitions\n", listName, argCount, OPENQ4_PERFORMANCE_PRESET_COUNT );
		passed = false;
	}
	if ( defaultMustBeFirst && ( names[0] == NULL || idStr::Icmp( names[0], OPENQ4_DEFAULT_PERFORMANCE_PRESET ) != 0 ) ) {
		common->Printf( "PerformancePreset self-test failed: %s must start with default preset '%s'\n", listName, OPENQ4_DEFAULT_PERFORMANCE_PRESET );
		passed = false;
	}
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
		bool found = false;
		for ( int j = 0; names[j] != NULL; ++j ) {
			if ( idStr::Icmp( OPENQ4_PERFORMANCE_PRESETS[i].name, names[j] ) == 0 ) {
				found = true;
				break;
			}
		}
		if ( !found ) {
			common->Printf( "PerformancePreset self-test failed: preset '%s' is missing from %s\n", OPENQ4_PERFORMANCE_PRESETS[i].name, listName );
			passed = false;
		}
	}
	return passed;
}

static bool Common_ValidatePerformancePresetDefinitions( void ) {
	bool passed = true;
	passed &= Common_ValidatePerformancePresetNameList( "command completion choices", com_performancePresetArgs, false );
	passed &= Common_ValidatePerformancePresetNameList( "cvar value strings", com_performancePresetValueStrings, true );
	if ( Common_DefaultPerformancePreset() == NULL ) {
		common->Printf( "PerformancePreset self-test failed: default preset '%s' is missing\n", OPENQ4_DEFAULT_PERFORMANCE_PRESET );
		passed = false;
	}
	for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
		if ( !Common_ValidatePerformancePresetDefinition( OPENQ4_PERFORMANCE_PRESETS[i] ) ) {
			passed = false;
		}
		for ( int j = i + 1; j < OPENQ4_PERFORMANCE_PRESET_COUNT; ++j ) {
			if ( idStr::Icmp( OPENQ4_PERFORMANCE_PRESETS[i].name, OPENQ4_PERFORMANCE_PRESETS[j].name ) == 0 ) {
				common->Printf( "PerformancePreset self-test failed: duplicate preset '%s'\n", OPENQ4_PERFORMANCE_PRESETS[i].name );
				passed = false;
			}
		}
	}
	passed &= Common_ValidateShadowQualityLadder();
	passed &= Common_ValidatePerformancePresetProgression();
	return passed;
}

static bool Common_ValidatePerformancePresetApplied( const openQ4PerformancePreset_t &preset ) {
	bool passed = true;
	const openq4::ShadowQuality &shadow = openq4::ShadowQualities()[idMath::ClampInt( 0, openq4::ShadowQualityCount - 1, preset.shadowQuality )];
	passed &= Common_CheckPerformancePresetString( preset.name, "com_performancePreset", preset.name );
	passed &= Common_CheckPerformancePresetInt( preset.name, "com_machineSpec", preset.machineSpec );
	passed &= Common_CheckPerformancePresetString( preset.name, "r_rendererBenchmarkPreset", preset.rendererBenchmarkPreset );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_multiSamples", preset.multiSamples );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_postAA", preset.postAA );
	passed &= Common_CheckPerformancePresetInt( preset.name, "com_maxfps", preset.maxFps );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_anisotropy", preset.anisotropy );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_usePrecompressedTextures", preset.usePrecompressedTextures );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSize", preset.downSize );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSizeLimit", preset.downSizeLimit );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSizeSpecular", preset.downSize );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSizeBump", preset.downSize );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSizeSpecularLimit", 64 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_downSizeBumpLimit", preset.downSize != 0 ? 256 : 0 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_ignoreHighQuality", preset.ignoreHighQuality );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_writeGeneratedImages", 1 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "s_maxSoundsPerShader", preset.maxSoundsPerShader );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_useShadowMap", shadow.useShadowMap );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapSize", shadow.size );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapMaxUpdatesPerView", preset.shadowMapMaxUpdates );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_bloom", preset.bloom );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_ssao", preset.ssao );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_hdrToneMap", preset.hdrToneMap );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_motionBlur", preset.motionBlur );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_crt", preset.crt );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_useLightGrid", preset.useLightGrid );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_rendererUploadMegs", preset.uploadMegs );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_rendererUploadFrameBuffers", preset.uploadFrameBuffers );
	passed &= Common_CheckPerformancePresetInt( preset.name, "s_numberOfSpeakers", preset.numberOfSpeakers );
	passed &= Common_CheckPerformancePresetInt( preset.name, "s_useEAXReverb", preset.useEAXReverb );
	passed &= Common_CheckPerformancePresetInt( preset.name, "s_maxEmitterChannels", preset.maxEmitterChannels );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapPointSize", shadow.pointSize );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapFilterTaps", shadow.filterTaps );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapPointFilterTaps", shadow.pointFilterTaps );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapFilterMode", shadow.filterMode );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapPointFilterMode", shadow.pointFilterMode );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapAtlasSize", shadow.atlasSize );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_ssaoSamples", preset.ssaoSamples );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_bloomMipCount", preset.bloomMipCount );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_motionBlurSamples", preset.motionBlurSamples );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapPointLights", shadow.pointLights );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_hdrSceneTarget", preset.hdrToneMap );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadows", shadow.shadows );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_skipBump", 0 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_skipSpecular", 0 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_skipSky", 0 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "image_picmip", 0 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapCSM", shadow.csm );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapCascadeCount", 4 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapProjectedCSM", shadow.projectedCSM );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapCascadeStabilize", 1 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_motionBlurObjectVectors", 1 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapHashedAlpha", 1 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_shadowMapTranslucentReceivers", 1 );
	passed &= Common_CheckPerformancePresetInt( preset.name, "r_depthOfField", preset.depthOfField );
	passed &= Common_CheckPerformancePresetTargetsArchived( preset.name );
	return passed;
}

// Synthetic machines for the platform ceilings, so a self-test on any host
// covers the small boards and Apple Silicon it is not running on.
static bool Common_ValidatePerformancePresetPlatformCeilings( void ) {
	openq4::PerformancePresetSignals board;
	board.arm64 = board.linuxHost = true;
	board.gpuClass = RendererGpuClass::Integrated;
	board.systemRamMB = 16384;
	board.modernEffects = board.postAAAvailable = true;
	board.logicalCpus = 8;
	board.drawableWidth = 1920;
	board.drawableHeight = 1080;
	board.displayRefreshHz = 144;
	struct platformCase_t {
		const char *label;
		openq4::PerformancePresetSignals signals;
		const char *preset;
		int maxFps;
	};
	platformCase_t cases[] = {
		{ "16 GiB ARM board", board, "performance", 60 },
		{ "Raspberry Pi", board, "lowpower", 30 },
		{ "Apple Silicon on Asahi Linux", board, "balanced", 144 },
		{ "Apple Silicon on macOS", board, "balanced", 144 },
		{ "Windows on ARM", board, "low", 144 },
		{ "x86 integrated GPU", board, "low", 144 },
		{ "Steam Deck", board, "performance", 60 },
	};
	cases[1].signals.raspberryPi = true;
	cases[1].signals.systemRamMB = 8058;
	cases[1].signals.logicalCpus = 4;
	cases[2].signals.appleGpu = true;
	cases[3].signals.appleGpu = true;
	cases[3].signals.linuxHost = false;
	cases[4].signals.linuxHost = false;
	cases[5].signals.arm64 = false;
	cases[6].signals.arm64 = false;
	cases[6].signals.steamDeck = true;
	bool passed = true;
	for ( const platformCase_t &entry : cases ) {
		const openq4::PerformancePresetDetection detected = openq4::DetectPerformancePreset( entry.signals );
		if ( detected.preset == NULL || idStr::Icmp( detected.preset->name, entry.preset ) != 0 || detected.maxFps != entry.maxFps ) {
			common->Printf( "PerformancePreset self-test failed: %s detected '%s' at %d Hz, expected '%s' at %d Hz\n", entry.label,
				detected.preset != NULL ? detected.preset->name : "", detected.maxFps, entry.preset, entry.maxFps );
			passed = false;
		}
	}
	return passed;
}

static void Com_PerformancePresetSelfTest_f( const idCmdArgs &args ) {
	bool passed = true;

	if ( !Common_CommandIsRegistered( "applyPerformancePreset" ) ) {
		common->Printf( "PerformancePreset self-test failed: applyPerformancePreset command is not registered\n" );
		passed = false;
	}
	if ( !Common_CommandIsRegistered( "autoDetectPerformancePreset" ) ) {
		common->Printf( "PerformancePreset self-test failed: autoDetectPerformancePreset command is not registered\n" );
		passed = false;
	}
	if ( !Common_CommandIsRegistered( "performancePresetSelfTest" ) ) {
		common->Printf( "PerformancePreset self-test failed: performancePresetSelfTest command is not registered\n" );
		passed = false;
	}

	const bool definitionsPassed = Common_ValidatePerformancePresetDefinitions();
	passed &= definitionsPassed;
	const bool targetsPassed = Common_ValidatePerformancePresetTargetCVars();
	passed &= targetsPassed;

	idStr reason;
	openQ4PerformancePreset_t detectedPreset;
	if ( !Common_DetectPerformancePreset( detectedPreset, reason ) ) {
		common->Printf( "PerformancePreset self-test failed: %s\n", reason.c_str() );
		return;
	}
	const char *detectedPresetName = detectedPreset.name;
	if ( Common_FindPerformancePreset( detectedPresetName ) == NULL ) {
		common->Printf( "PerformancePreset self-test failed: auto-detect returned unknown preset '%s'\n", detectedPresetName != NULL ? detectedPresetName : "" );
		passed = false;
	}
	if ( idStr::Icmp( detectedPresetName, "maximum" ) == 0 ) {
		common->Printf( "PerformancePreset self-test failed: auto-detect selected Maximum, which has no frame-rate target\n" );
		passed = false;
	}
	if ( Common_SanitizePerformancePresetMemoryMB( 0, OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB, OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_VIDEO_RAM_MB ) != OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB ||
		 Common_SanitizePerformancePresetMemoryMB( OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_VIDEO_RAM_MB + 1, OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB, OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_VIDEO_RAM_MB ) != OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB ||
		 Common_SanitizePerformancePresetMemoryMB( 6144, OPENQ4_PERFORMANCE_PRESET_UNKNOWN_VIDEO_RAM_MB, OPENQ4_PERFORMANCE_PRESET_MAX_REASONABLE_VIDEO_RAM_MB ) != 6144 ) {
		common->Printf( "PerformancePreset self-test failed: memory telemetry sanitizer returned an unexpected value\n" );
		passed = false;
	}
	passed &= Common_ValidatePerformancePresetPlatformCeilings();

	openQ4PerformancePresetCVarBackup_t backups[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT];
	const int savedModifiedFlags = cvarSystem->GetModifiedFlags();
	Common_BackupPerformancePresetCVars( backups );

	if ( definitionsPassed && targetsPassed ) {
		for ( int i = 0; i < OPENQ4_PERFORMANCE_PRESET_COUNT; ++i ) {
			if ( !Common_ApplyPerformancePreset( OPENQ4_PERFORMANCE_PRESETS[i], true ) ) {
				common->Printf( "PerformancePreset self-test failed: %s did not apply cleanly\n", OPENQ4_PERFORMANCE_PRESETS[i].name );
				passed = false;
			}
			if ( !Common_ValidatePerformancePresetApplied( OPENQ4_PERFORMANCE_PRESETS[i] ) ) {
				passed = false;
			}
		}

		idCmdArgs explicitArgs( "applyPerformancePreset quality", false );
		if ( !Common_ApplyPerformancePresetCommand( explicitArgs, true ) ||
			 !Common_ValidatePerformancePresetApplied( *Common_FindPerformancePreset( "quality" ) ) ) {
			common->Printf( "PerformancePreset self-test failed: explicit command argument did not apply quality\n" );
			passed = false;
		}

		com_performancePreset.SetString( "performance" );
		idCmdArgs noArgArgs( "applyPerformancePreset", false );
		if ( !Common_ApplyPerformancePresetCommand( noArgArgs, true ) ||
			 !Common_ValidatePerformancePresetApplied( *Common_FindPerformancePreset( "performance" ) ) ) {
			common->Printf( "PerformancePreset self-test failed: no-argument command did not apply selected cvar value\n" );
			passed = false;
		}

		if ( Common_ApplyPerformancePresetCommand( idCmdArgs( "applyPerformancePreset not-a-preset", false ), true ) ||
			 !Common_ValidatePerformancePresetApplied( *Common_FindPerformancePreset( "performance" ) ) ) {
			common->Printf( "PerformancePreset self-test failed: invalid explicit command argument mutated preset state\n" );
			passed = false;
		}

		if ( Common_ApplyPerformancePresetCommand( idCmdArgs( "applyPerformancePreset quality extra", false ), true ) ||
			 !Common_ValidatePerformancePresetApplied( *Common_FindPerformancePreset( "performance" ) ) ) {
			common->Printf( "PerformancePreset self-test failed: extra explicit command argument mutated preset state\n" );
			passed = false;
		}

		com_performancePreset.SetString( "not-a-preset" );
		if ( idStr::Icmp( com_performancePreset.GetString(), OPENQ4_DEFAULT_PERFORMANCE_PRESET ) != 0 ) {
			common->Printf( "PerformancePreset self-test failed: invalid stored cvar did not normalize to '%s'\n", OPENQ4_DEFAULT_PERFORMANCE_PRESET );
			passed = false;
		}
		if ( !Common_ApplyPerformancePresetCommand( noArgArgs, true ) ||
			 !Common_ValidatePerformancePresetApplied( *Common_DefaultPerformancePreset() ) ) {
			common->Printf( "PerformancePreset self-test failed: invalid stored cvar did not normalize to or fall back to the default preset\n" );
			passed = false;
		}

		{
			idCmdArgs autoDetectArgs( "autoDetectPerformancePreset", false );
			if ( !Common_AutoDetectPerformancePresetCommand( autoDetectArgs, true ) ||
				 !Common_ValidatePerformancePresetApplied( detectedPreset ) ) {
				common->Printf( "PerformancePreset self-test failed: auto-detect command did not apply detected preset '%s'\n", detectedPreset.name );
				passed = false;
			}
		}

		const openQ4PerformancePreset_t *performancePreset = Common_FindPerformancePreset( "performance" );
		if ( performancePreset != NULL ) {
			Common_ApplyPerformancePreset( *performancePreset, true );
			openQ4PerformancePreset_t invalidPreset = *performancePreset;
			invalidPreset.anisotropy = 17;
			if ( Common_ApplyPerformancePreset( invalidPreset, true ) ||
				 !Common_ValidatePerformancePresetApplied( *performancePreset ) ) {
				common->Printf( "PerformancePreset self-test failed: rejected target normalization did not roll back atomically\n" );
				passed = false;
			}
			if ( Common_AutoDetectPerformancePresetCommand( idCmdArgs( "autoDetectPerformancePreset unexpected", false ), true ) ||
				 !Common_ValidatePerformancePresetApplied( *performancePreset ) ) {
				common->Printf( "PerformancePreset self-test failed: invalid auto-detect command argument mutated preset state\n" );
				passed = false;
			}
		}
	}

	Common_RestorePerformancePresetCVars( backups );
	passed &= Common_ValidatePerformancePresetCVarsRestored( backups );
	Common_RestorePerformancePresetModifiedFlags( savedModifiedFlags );

	if ( passed ) {
		common->Printf( "PerformancePreset self-test passed (presets=%d autodetect=%s reason='%s')\n", OPENQ4_PERFORMANCE_PRESET_COUNT, detectedPresetName, reason.c_str() );
	} else {
		common->Printf( "PerformancePreset self-test failed\n" );
	}
}

typedef struct openQ4JobSelfTestStage_s {
	std::atomic<int> *phase;
	std::atomic<bool> *failed;
	int expectedPhase;
	int replacementPhase;
} openQ4JobSelfTestStage_t;

static void Common_JobSelfTestStage( const idJobContext &context ) {
	openQ4JobSelfTestStage_t *stage = static_cast<openQ4JobSelfTestStage_t *>( context.data );
	if ( stage == NULL || stage->phase == NULL || stage->failed == NULL ) {
		return;
	}
	if ( stage->phase->load( std::memory_order_acquire ) != stage->expectedPhase ) {
		stage->failed->store( true, std::memory_order_release );
	}
	stage->phase->store( stage->replacementPhase, std::memory_order_release );
}

static void Common_JobSelfTestIncrement( const idJobContext &context ) {
	std::atomic<int> *counter = static_cast<std::atomic<int> *>( context.data );
	if ( counter != NULL ) {
		counter->fetch_add( 1, std::memory_order_relaxed );
	}
}

static bool Common_JobSubmitSucceeded( const idJobSubmitResult result ) {
	return result == idJobSubmitResult::ACCEPTED ||
		result == idJobSubmitResult::EXECUTED_SYNCHRONOUSLY;
}

static void Com_JobsStats_f( const idCmdArgs &args ) {
	( void )args;
	const idJobSystemMetrics metrics = jobSystem.GetMetrics();
	common->Printf(
		"Job system: initialized=%s mode=%s workers=%u accepting=%s queued=%llu/%d highWater=%llu running=%llu sleeping=%llu\n",
		jobSystem.IsInitialized() ? "yes" : "no",
		metrics.synchronous ? "synchronous" : "threaded",
		metrics.workerThreads,
		metrics.accepting ? "yes" : "no",
		static_cast<unsigned long long>( metrics.queuedLists ),
		jobs_queueCapacity.GetInteger(),
		static_cast<unsigned long long>( metrics.queueHighWatermark ),
		static_cast<unsigned long long>( metrics.runningJobs ),
		static_cast<unsigned long long>( metrics.sleepingWorkers ) );
	common->Printf(
		"Job totals: lists submitted=%llu completed=%llu cancelled=%llu failed=%llu rejected=%llu; jobs submitted=%llu executed=%llu cancelled=%llu failed=%llu; wakes=%llu priorityPromotions=%llu execution=%lluus wait=%lluus\n",
		static_cast<unsigned long long>( metrics.submittedLists ),
		static_cast<unsigned long long>( metrics.completedLists ),
		static_cast<unsigned long long>( metrics.cancelledLists ),
		static_cast<unsigned long long>( metrics.failedLists ),
		static_cast<unsigned long long>( metrics.rejectedSubmissions ),
		static_cast<unsigned long long>( metrics.submittedJobs ),
		static_cast<unsigned long long>( metrics.executedJobs ),
		static_cast<unsigned long long>( metrics.cancelledJobs ),
		static_cast<unsigned long long>( metrics.failedJobs ),
		static_cast<unsigned long long>( metrics.workerWakeups ),
		static_cast<unsigned long long>( metrics.priorityPromotions ),
		static_cast<unsigned long long>( metrics.totalExecutionMicroseconds ),
		static_cast<unsigned long long>( metrics.totalWaitMicroseconds ) );
}

static void Com_VerifyFastMapParse_f( const idCmdArgs &args ) {
	idFileList *mapFiles = fileSystem->ListFilesTree( "maps", ".map", true );
	if ( mapFiles == NULL ) {
		common->Warning( "verifyFastMapParse FAILED: could not enumerate maps" );
		return;
	}
	const char *filter = ( args.Argc() > 1 ) ? args.Argv( 1 ) : NULL;
	int checked = 0;
	int failed = 0;
	int totalFullMs = 0;
	int totalFastMs = 0;

	for ( int i = 0; i < mapFiles->GetNumFiles(); i++ ) {
		const char *path = mapFiles->GetFile( i );
		if ( filter != NULL && filter[0] != '\0' && idStr::FindText( path, filter, false ) < 0 ) {
			continue;
		}
		idMapFile fullMap;
		idMapFile fastMap;

		const int t0 = Sys_Milliseconds();
		const bool fullOk = fullMap.Parse( path, false, false, false );
		const int t1 = Sys_Milliseconds();
		const bool fastOk = fastMap.Parse( path, false, false, true );
		const int t2 = Sys_Milliseconds();

		totalFullMs += ( t1 - t0 );
		totalFastMs += ( t2 - t1 );
		checked++;

		if ( !fullOk || !fastOk ) {
			common->Warning( "verifyFastMapParse MISMATCH %s: parse ok full=%d fast=%d", path, fullOk ? 1 : 0, fastOk ? 1 : 0 );
			failed++;
			continue;
		}
		if ( fullMap.GetGeometryCRC() != fastMap.GetGeometryCRC() ) {
			common->Warning( "verifyFastMapParse MISMATCH %s: crc full=0x%08x fast=0x%08x",
				path, fullMap.GetGeometryCRC(), fastMap.GetGeometryCRC() );
			failed++;
			continue;
		}
		if ( fullMap.GetNumEntities() != fastMap.GetNumEntities() ) {
			common->Warning( "verifyFastMapParse MISMATCH %s: pre-resolve entities full=%d fast=%d",
				path, fullMap.GetNumEntities(), fastMap.GetNumEntities() );
			failed++;
			continue;
		}
		fullMap.Resolve();
		fastMap.Resolve();
		if ( fullMap.GetNumEntities() != fastMap.GetNumEntities() ) {
			common->Warning( "verifyFastMapParse MISMATCH %s: post-resolve entities full=%d fast=%d",
				path, fullMap.GetNumEntities(), fastMap.GetNumEntities() );
			failed++;
			continue;
		}
		bool entityDiff = false;
		for ( int e = 0; e < fullMap.GetNumEntities() && !entityDiff; e++ ) {
			const idDict &a = fullMap.GetEntity( e )->epairs;
			const idDict &b = fastMap.GetEntity( e )->epairs;
			if ( a.GetNumKeyVals() != b.GetNumKeyVals() ) {
				common->Warning( "verifyFastMapParse MISMATCH %s: ent %d key count full=%d fast=%d",
					path, e, a.GetNumKeyVals(), b.GetNumKeyVals() );
				entityDiff = true;
				break;
			}
			for ( int k = 0; k < a.GetNumKeyVals(); k++ ) {
				const idKeyValue *ka = a.GetKeyVal( k );
				const idKeyValue *kb = b.GetKeyVal( k );
				if ( ka->GetKey().Cmp( kb->GetKey() ) != 0 || ka->GetValue().Cmp( kb->GetValue() ) != 0 ) {
					common->Warning( "verifyFastMapParse MISMATCH %s: ent %d kv %d ('%s'='%s' vs '%s'='%s')",
						path, e, k, ka->GetKey().c_str(), ka->GetValue().c_str(), kb->GetKey().c_str(), kb->GetValue().c_str() );
					entityDiff = true;
					break;
				}
			}
		}
		if ( entityDiff ) {
			failed++;
		}
	}
	fileSystem->FreeFileList( mapFiles );

	if ( failed == 0 && checked > 0 ) {
		common->Printf( "verifyFastMapParse PASS maps=%d fullMs=%d fastMs=%d\n", checked, totalFullMs, totalFastMs );
	} else {
		common->Warning( "verifyFastMapParse FAILED maps=%d failed=%d fullMs=%d fastMs=%d", checked, failed, totalFullMs, totalFastMs );
	}
}

static void Com_JobsSelfTest_f( const idCmdArgs &args ) {
	( void )args;
	bool passed = jobSystem.IsInitialized();
	std::atomic<int> phase( 0 );
	std::atomic<bool> dependencyFailed( false );
	std::atomic<int> parallelCount( 0 );
	openQ4JobSelfTestStage_t rootData = { &phase, &dependencyFailed, 0, 1 };
	openQ4JobSelfTestStage_t dependentData = { &phase, &dependencyFailed, 1, 2 };
	const idJobSystemMetrics before = jobSystem.GetMetrics();

	std::unique_ptr<idJobList> root = jobSystem.CreateJobList( "engine-self-test-root", 1, 0, idJobPriority::HIGH );
	std::unique_ptr<idJobList> dependent = jobSystem.CreateJobList( "engine-self-test-dependent", 1, 1, idJobPriority::NORMAL );
	std::unique_ptr<idJobList> batch = jobSystem.CreateJobList( "engine-self-test-batch", 8, 0, idJobPriority::LOW );
	passed &= root != NULL && dependent != NULL && batch != NULL;
	if ( passed ) {
		passed &= root->AddJob( Common_JobSelfTestStage, &rootData );
		passed &= Common_JobSubmitSucceeded( root->Submit() );
		passed &= root->Wait();
		passed &= dependent->AddDependency( *root );
		passed &= dependent->AddJob( Common_JobSelfTestStage, &dependentData );
		passed &= Common_JobSubmitSucceeded( dependent->Submit() );
		passed &= dependent->Wait();
		for ( int jobIndex = 0; jobIndex < 8; ++jobIndex ) {
			passed &= batch->AddJob( Common_JobSelfTestIncrement, &parallelCount );
		}
		passed &= Common_JobSubmitSucceeded( batch->Submit() );
		passed &= batch->Wait();
	}

	const idJobSystemMetrics after = jobSystem.GetMetrics();
	passed &= !dependencyFailed.load( std::memory_order_acquire );
	passed &= phase.load( std::memory_order_acquire ) == 2;
	passed &= parallelCount.load( std::memory_order_acquire ) == 8;
	passed &= after.submittedLists >= before.submittedLists + 3;
	passed &= after.executedJobs >= before.executedJobs + 10;
	passed &= after.failedLists == before.failedLists;

	if ( passed ) {
		common->Printf( "jobsSelfTest PASS v1 mode=%s workers=%u phase=%d batch=%d\n",
			after.synchronous ? "synchronous" : "threaded",
			after.workerThreads,
			phase.load(),
			parallelCount.load() );
	} else {
		common->Warning( "jobsSelfTest FAILED v1 root=%s dependent=%s batch=%s phase=%d batchCount=%d",
			root != NULL ? idJobListStatusName( root->GetStatus() ) : "unavailable",
			dependent != NULL ? idJobListStatusName( dependent->GetStatus() ) : "unavailable",
			batch != NULL ? idJobListStatusName( batch->GetStatus() ) : "unavailable",
			phase.load(),
			parallelCount.load() );
	}
}

static void Common_NetIPv4SelfTestFailure( bool &passed, const char *reason ) {
	common->Printf( "IPv4 network self-test failure: %s\n", reason );
	passed = false;
}

static void Com_NetIPv4SelfTest_f( const idCmdArgs &args ) {
	(void)args;
	bool passed = true;

	netadr_t address;
	if ( !Sys_StringToNetAdr( "127.0.0.1:65535", &address, false ) ||
			( address.type != NA_LOOPBACK && address.type != NA_IP ) ||
			address.ip[0] != 127 || address.ip[1] != 0 || address.ip[2] != 0 || address.ip[3] != 1 || address.port != 65535 ) {
		Common_NetIPv4SelfTestFailure( passed, "numeric IPv4 endpoint did not round-trip" );
	}
	if ( !Sys_StringToNetAdr( "255.255.255.255:65535", &address, false ) ||
			address.type != NA_IP || address.ip[0] != 255 || address.ip[1] != 255 ||
			address.ip[2] != 255 || address.ip[3] != 255 || address.port != 65535 ) {
		Common_NetIPv4SelfTestFailure( passed, "IPv4 broadcast literal did not parse" );
	}
	if ( Sys_StringToNetAdr( "localhost", &address, false ) || address.type != NA_BAD ) {
		Common_NetIPv4SelfTestFailure( passed, "numeric-only resolution accepted a hostname" );
	}
	if ( !Sys_StringToNetAdr( "localhost:65535", &address, true ) ||
			( address.type != NA_LOOPBACK && address.type != NA_IP ) ||
			address.port != 65535 ) {
		Common_NetIPv4SelfTestFailure( passed, "DNS-enabled localhost did not resolve to IPv4" );
	}
	if ( Sys_StringToNetAdr( "127.0.0.1:65536", &address, false ) || address.type != NA_BAD ) {
		Common_NetIPv4SelfTestFailure( passed, "out-of-range port was accepted" );
	}

	static const char * const testCVarNames[] = { "net_ip", "net_forceLatency", "net_forceDrop" };
	static const char * const testCVarValues[] = { "127.0.0.1", "0", "0" };
	idStr savedCVarValues[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ];
	int savedCVarFlags[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ] = {};
	bool savedCVars[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ] = {};
	const int savedModifiedFlags = cvarSystem->GetModifiedFlags();
	for ( int i = 0; i < static_cast<int>( sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ); ++i ) {
		idCVar *cvar = cvarSystem->Find( testCVarNames[i] );
		if ( cvar == NULL ) {
			continue;
		}
		savedCVars[i] = true;
		savedCVarValues[i] = cvar->GetString();
		savedCVarFlags[i] = cvar->GetFlags();
		cvarSystem->SetCVarString( testCVarNames[i], testCVarValues[i] );
	}

	idPort invalidPort;
	if ( invalidPort.InitForPort( -2 ) || invalidPort.GetPort() != 0 ) {
		Common_NetIPv4SelfTestFailure( passed, "idPort accepted port -2" );
	}
	if ( invalidPort.InitForPort( 65536 ) || invalidPort.GetPort() != 0 ) {
		Common_NetIPv4SelfTestFailure( passed, "idPort accepted port 65536" );
	}

	idPort sender;
	idPort receiver;
	int receiverPort = 0;
	for ( int candidatePort = 65535; candidatePort >= 65472; --candidatePort ) {
		if ( receiver.InitForPort( candidatePort ) ) {
			receiverPort = candidatePort;
			break;
		}
	}
	if ( receiverPort == 0 || receiver.GetPort() != receiverPort || !sender.InitForPort( PORT_ANY ) ) {
		Common_NetIPv4SelfTestFailure( passed, "could not open IPv4 loopback sockets" );
	} else {
		if ( sender.packetsWritten != 0 || sender.bytesWritten != 0 || receiver.packetsRead != 0 || receiver.bytesRead != 0 ) {
			Common_NetIPv4SelfTestFailure( passed, "socket counters were not initialized" );
		}

		netadr_t destination;
		if ( !Sys_StringToNetAdr( va( "127.0.0.1:%d", receiverPort ), &destination, false ) ) {
			Common_NetIPv4SelfTestFailure( passed, "could not create the loopback destination" );
		} else {
			static const char payload[] = "openQ4 IPv4 loopback";
			sender.SendPacket( destination, payload, static_cast<int>( sizeof( payload ) ) );

			char received[sizeof( payload )];
			int receivedSize = 0;
			netadr_t source;
			if ( !receiver.GetPacketBlocking( source, received, receivedSize, sizeof( received ), 1000 ) ||
					receivedSize != sizeof( payload ) || memcmp( received, payload, sizeof( payload ) ) != 0 ||
					!Sys_CompareNetAdrBase( source, destination ) ) {
				Common_NetIPv4SelfTestFailure( passed, "UDP loopback payload did not round-trip" );
			}

			static const char reply[] = "openQ4 IPv4 reply";
			receiver.SendPacket( source, reply, static_cast<int>( sizeof( reply ) ) );
			netadr_t replySource;
			receivedSize = 0;
			if ( !sender.GetPacketBlocking( replySource, received, receivedSize, sizeof( received ), 1000 ) ||
					receivedSize != sizeof( reply ) || memcmp( received, reply, sizeof( reply ) ) != 0 ||
					!Sys_CompareNetAdrBase( replySource, destination ) || replySource.port != destination.port ) {
				Common_NetIPv4SelfTestFailure( passed, "UDP loopback reply did not round-trip" );
			}

			byte exactPacket[64];
			for ( int i = 0; i < static_cast<int>( sizeof( exactPacket ) ); ++i ) {
				exactPacket[i] = static_cast<byte>( i );
			}
			sender.SendPacket( destination, exactPacket, sizeof( exactPacket ) );
			byte exactReceived[sizeof( exactPacket )];
			receivedSize = 0;
			if ( !receiver.GetPacketBlocking( source, exactReceived, receivedSize, sizeof( exactReceived ), 1000 ) ||
					receivedSize != sizeof( exactPacket ) || memcmp( exactReceived, exactPacket, sizeof( exactPacket ) ) != 0 ) {
				Common_NetIPv4SelfTestFailure( passed, "exact-capacity UDP datagram was rejected" );
			}

			byte oversizePacket[sizeof( exactPacket ) + 1];
			memset( oversizePacket, 0x5a, sizeof( oversizePacket ) );
			static const byte markerPacket[] = { 0x49, 0x50, 0x76, 0x34 };
			sender.SendPacket( destination, oversizePacket, sizeof( oversizePacket ) );
			sender.SendPacket( destination, markerPacket, sizeof( markerPacket ) );
			// The read that meets an oversized datagram discards it and goes on to the
			// next one, so it cannot end a server's packet drain. Neither its bytes nor a
			// truncated copy may reach the caller, and the marker behind it must arrive:
			// in the same read, or in a second one if it was not yet queued.
			bool oversizeDelivered = false;
			bool markerReceived = false;
			for ( int markerRead = 0; markerRead < 2 && !markerReceived && !oversizeDelivered; ++markerRead ) {
				receivedSize = -1;
				if ( !receiver.GetPacketBlocking( source, exactReceived, receivedSize, sizeof( exactReceived ), 1000 ) ) {
					oversizeDelivered = receivedSize != 0;
				} else if ( receivedSize != sizeof( markerPacket ) || memcmp( exactReceived, markerPacket, sizeof( markerPacket ) ) != 0 ) {
					oversizeDelivered = true;
				} else {
					markerReceived = true;
				}
			}
			if ( oversizeDelivered ) {
				Common_NetIPv4SelfTestFailure( passed, "oversized UDP datagram was not rejected" );
			} else if ( !markerReceived ) {
				Common_NetIPv4SelfTestFailure( passed, "packet after oversized UDP datagram was not preserved" );
			}
		}

		const int previousPort = receiver.GetPort();
		receiver.Close();
		if ( receiver.GetPort() != 0 || !receiver.InitForPort( PORT_ANY ) || receiver.GetPort() == 0 || previousPort == 0 ) {
			Common_NetIPv4SelfTestFailure( passed, "socket close/reopen lifecycle failed" );
		}
	}

	sender.Close();
	receiver.Close();
	for ( int i = 0; i < static_cast<int>( sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ); ++i ) {
		if ( !savedCVars[i] ) {
			continue;
		}
		cvarSystem->SetCVarString( testCVarNames[i], savedCVarValues[i].c_str() );
		Common_RestorePerformancePresetCVarFlags( cvarSystem->Find( testCVarNames[i] ), savedCVarFlags[i] );
	}
	Common_RestorePerformancePresetModifiedFlags( savedModifiedFlags );
	if ( passed ) {
		common->Printf( "IPv4 network self-test: passed\n" );
	} else {
		common->Printf( "IPv4 network self-test: FAILED\n" );
	}
}

static void Common_NetIPv6SelfTestFailure( bool &passed, const char *reason ) {
	common->Printf( "IPv6 network self-test failure: %s\n", reason );
	passed = false;
}

static void Com_NetIPv6SelfTest_f( const idCmdArgs &args ) {
	(void)args;
	bool passed = true;

	netadr_t address;
	if ( !Sys_StringToNetAdr( "[::1]:65535", &address, false ) || address.type != NA_IP6 ||
			!idNetworkEndpoint::IsIPv6Loopback( address.ip6 ) || address.port != 65535 ) {
		Common_NetIPv6SelfTestFailure( passed, "bracketed IPv6 endpoint did not round-trip" );
	}
	if ( !Sys_StringToNetAdr( "::1", &address, false ) || address.type != NA_IP6 ||
			!idNetworkEndpoint::IsIPv6Loopback( address.ip6 ) || address.port != 0 ) {
		Common_NetIPv6SelfTestFailure( passed, "unbracketed IPv6 literal did not parse" );
	}
	if ( Sys_StringToNetAdr( "[::1]:65536", &address, false ) || address.type != NA_BAD ) {
		Common_NetIPv6SelfTestFailure( passed, "out-of-range IPv6 port was accepted" );
	}
	if ( Sys_StringToNetAdr( "[::1", &address, false ) || address.type != NA_BAD ) {
		Common_NetIPv6SelfTestFailure( passed, "unterminated IPv6 bracket was accepted" );
	}
	// An IPv4 peer arriving through the mapped range must resolve to one
	// identity, not a second IPv6 shaped one.
	if ( !Sys_StringToNetAdr( "[::ffff:127.0.0.1]:65535", &address, false ) || address.type != NA_LOOPBACK ||
			address.ip[0] != 127 || address.ip[1] != 0 || address.ip[2] != 0 || address.ip[3] != 1 || address.port != 65535 ) {
		Common_NetIPv6SelfTestFailure( passed, "IPv4-mapped address was not normalized" );
	}

	// The formatted text is the identity key for the server browser and for the
	// game module's ban list, so it has to be canonical and re-parseable.
	if ( !Sys_StringToNetAdr( "[2001:0db8:0000:0000:0000:0000:0000:0001]:27650", &address, false ) ||
			idStr::Cmp( Sys_NetAdrToString( address ), "[2001:db8::1]:27650" ) != 0 ) {
		Common_NetIPv6SelfTestFailure( passed, "IPv6 text was not canonicalized" );
	}
	netadr_t reparsed;
	if ( !Sys_StringToNetAdr( "[2001:db8::1]:27650", &address, false ) ||
			!Sys_StringToNetAdr( Sys_NetAdrToString( address ), &reparsed, false ) ||
			!Sys_CompareNetAdrBase( address, reparsed ) || reparsed.port != address.port ) {
		Common_NetIPv6SelfTestFailure( passed, "IPv6 address text did not survive a round-trip" );
	}
	netadr_t other;
	if ( !Sys_StringToNetAdr( "[2001:db8::2]:27650", &other, false ) || Sys_CompareNetAdrBase( address, other ) ) {
		Common_NetIPv6SelfTestFailure( passed, "distinct IPv6 addresses compared equal" );
	}
	if ( !Sys_StringToNetAdr( "[::1]:27650", &address, false ) || !Sys_IsLANAddress( address ) ) {
		Common_NetIPv6SelfTestFailure( passed, "IPv6 loopback was not treated as a LAN address" );
	}
	if ( !Sys_StringToNetAdr( "[fe80::1]:27650", &address, false ) || !Sys_IsLANAddress( address ) ) {
		Common_NetIPv6SelfTestFailure( passed, "IPv6 link-local was not treated as a LAN address" );
	}

	static const char * const testCVarNames[] = { "net_ip", "net_ip6", "net_enableIPv4", "net_enableIPv6", "net_forceLatency", "net_forceDrop" };
	static const char * const testCVarValues[] = { "127.0.0.1", "::1", "1", "1", "0", "0" };
	idStr savedCVarValues[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ];
	int savedCVarFlags[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ] = {};
	bool savedCVars[ sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ] = {};
	const int savedModifiedFlags = cvarSystem->GetModifiedFlags();
	for ( int i = 0; i < static_cast<int>( sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ); ++i ) {
		idCVar *cvar = cvarSystem->Find( testCVarNames[i] );
		if ( cvar == NULL ) {
			continue;
		}
		savedCVars[i] = true;
		savedCVarValues[i] = cvar->GetString();
		savedCVarFlags[i] = cvar->GetFlags();
		cvarSystem->SetCVarString( testCVarNames[i], testCVarValues[i] );
	}

	idPort invalidPort;
	if ( invalidPort.InitForPort( -2 ) || invalidPort.GetPort() != 0 ) {
		Common_NetIPv6SelfTestFailure( passed, "idPort accepted port -2" );
	}
	if ( invalidPort.InitForPort( 65536 ) || invalidPort.GetPort() != 0 ) {
		Common_NetIPv6SelfTestFailure( passed, "idPort accepted port 65536" );
	}

	// Bind IPv6 alone for the transport checks so every datagram below provably
	// travels over the IPv6 socket rather than falling back to IPv4.
	cvarSystem->SetCVarString( "net_enableIPv4", "0" );

	idPort sender;
	idPort receiver;
	int receiverPort = 0;
	for ( int candidatePort = 65471; candidatePort >= 65408; --candidatePort ) {
		if ( receiver.InitForPort( candidatePort ) ) {
			receiverPort = candidatePort;
			break;
		}
	}
	if ( receiverPort == 0 || receiver.GetPort() != receiverPort || !sender.InitForPort( PORT_ANY ) ) {
		// A host with IPv6 switched off is a supported configuration, so this
		// reports an unavailable transport instead of a failed contract.
		common->Printf( "IPv6 network self-test: skipped transport checks - the host bound no IPv6 socket\n" );
	} else {
		if ( sender.packetsWritten != 0 || sender.bytesWritten != 0 || receiver.packetsRead != 0 || receiver.bytesRead != 0 ) {
			Common_NetIPv6SelfTestFailure( passed, "socket counters were not initialized" );
		}

		netadr_t destination;
		if ( !Sys_StringToNetAdr( va( "[::1]:%d", receiverPort ), &destination, false ) || destination.type != NA_IP6 ) {
			Common_NetIPv6SelfTestFailure( passed, "could not create the IPv6 loopback destination" );
		} else {
			static const char payload[] = "openQ4 IPv6 loopback";
			sender.SendPacket( destination, payload, static_cast<int>( sizeof( payload ) ) );

			char received[sizeof( payload )];
			int receivedSize = 0;
			netadr_t source;
			if ( !receiver.GetPacketBlocking( source, received, receivedSize, sizeof( received ), 1000 ) ||
					receivedSize != sizeof( payload ) || memcmp( received, payload, sizeof( payload ) ) != 0 ||
					source.type != NA_IP6 || !Sys_CompareNetAdrBase( source, destination ) ) {
				Common_NetIPv6SelfTestFailure( passed, "IPv6 UDP loopback payload did not round-trip" );
			}

			static const char reply[] = "openQ4 IPv6 reply";
			receiver.SendPacket( source, reply, static_cast<int>( sizeof( reply ) ) );
			netadr_t replySource;
			receivedSize = 0;
			if ( !sender.GetPacketBlocking( replySource, received, receivedSize, sizeof( received ), 1000 ) ||
					receivedSize != sizeof( reply ) || memcmp( received, reply, sizeof( reply ) ) != 0 ||
					!Sys_CompareNetAdrBase( replySource, destination ) || replySource.port != destination.port ) {
				Common_NetIPv6SelfTestFailure( passed, "IPv6 UDP loopback reply did not round-trip" );
			}

			byte exactPacket[64];
			for ( int i = 0; i < static_cast<int>( sizeof( exactPacket ) ); ++i ) {
				exactPacket[i] = static_cast<byte>( i );
			}
			sender.SendPacket( destination, exactPacket, sizeof( exactPacket ) );
			byte exactReceived[sizeof( exactPacket )];
			receivedSize = 0;
			if ( !receiver.GetPacketBlocking( source, exactReceived, receivedSize, sizeof( exactReceived ), 1000 ) ||
					receivedSize != sizeof( exactPacket ) || memcmp( exactReceived, exactPacket, sizeof( exactPacket ) ) != 0 ) {
				Common_NetIPv6SelfTestFailure( passed, "exact-capacity IPv6 UDP datagram was rejected" );
			}

			byte oversizePacket[sizeof( exactPacket ) + 1];
			memset( oversizePacket, 0x5a, sizeof( oversizePacket ) );
			static const byte markerPacket[] = { 0x49, 0x50, 0x76, 0x36 };
			sender.SendPacket( destination, oversizePacket, sizeof( oversizePacket ) );
			sender.SendPacket( destination, markerPacket, sizeof( markerPacket ) );
			receivedSize = -1;
			if ( receiver.GetPacketBlocking( source, exactReceived, receivedSize, sizeof( exactReceived ), 1000 ) || receivedSize != 0 ) {
				Common_NetIPv6SelfTestFailure( passed, "oversized IPv6 UDP datagram was not rejected" );
			}
			receivedSize = 0;
			if ( !receiver.GetPacketBlocking( source, exactReceived, receivedSize, sizeof( exactReceived ), 1000 ) ||
					receivedSize != sizeof( markerPacket ) || memcmp( exactReceived, markerPacket, sizeof( markerPacket ) ) != 0 ) {
				Common_NetIPv6SelfTestFailure( passed, "packet after oversized IPv6 UDP datagram was not preserved" );
			}
		}

		const int previousPort = receiver.GetPort();
		receiver.Close();
		if ( receiver.GetPort() != 0 || !receiver.InitForPort( PORT_ANY ) || receiver.GetPort() == 0 || previousPort == 0 ) {
			Common_NetIPv6SelfTestFailure( passed, "IPv6 socket close/reopen lifecycle failed" );
		}

		// One endpoint must serve both families at the same port, which is what
		// lets a dual-stack server publish a single address to every client.
		cvarSystem->SetCVarString( "net_enableIPv4", "1" );
		idPort dualStack;
		if ( !dualStack.InitForPort( PORT_ANY ) || dualStack.GetPort() == 0 ) {
			Common_NetIPv6SelfTestFailure( passed, "dual-stack port did not bind" );
		} else {
			netadr_t dualDestination;
			static const char dualPayload[] = "openQ4 dual stack";
			char dualReceived[sizeof( dualPayload )];
			int dualSize = 0;
			netadr_t dualSource;
			if ( !Sys_StringToNetAdr( va( "[::1]:%d", dualStack.GetPort() ), &dualDestination, false ) ) {
				Common_NetIPv6SelfTestFailure( passed, "could not address the dual-stack port over IPv6" );
			} else {
				sender.SendPacket( dualDestination, dualPayload, static_cast<int>( sizeof( dualPayload ) ) );
				if ( !dualStack.GetPacketBlocking( dualSource, dualReceived, dualSize, sizeof( dualReceived ), 1000 ) ||
						dualSize != sizeof( dualPayload ) || dualSource.type != NA_IP6 ) {
					Common_NetIPv6SelfTestFailure( passed, "dual-stack port did not receive over IPv6" );
				}
			}
			if ( !Sys_StringToNetAdr( va( "127.0.0.1:%d", dualStack.GetPort() ), &dualDestination, false ) ) {
				Common_NetIPv6SelfTestFailure( passed, "could not address the dual-stack port over IPv4" );
			} else {
				idPort ipv4Sender;
				if ( !ipv4Sender.InitForPort( PORT_ANY ) ) {
					Common_NetIPv6SelfTestFailure( passed, "could not open an IPv4 sender for the dual-stack port" );
				} else {
					dualSize = 0;
					ipv4Sender.SendPacket( dualDestination, dualPayload, static_cast<int>( sizeof( dualPayload ) ) );
					if ( !dualStack.GetPacketBlocking( dualSource, dualReceived, dualSize, sizeof( dualReceived ), 1000 ) ||
							dualSize != sizeof( dualPayload ) || dualSource.type == NA_IP6 ) {
						Common_NetIPv6SelfTestFailure( passed, "dual-stack port did not receive over IPv4" );
					}
				}
				ipv4Sender.Close();
			}
		}
		dualStack.Close();
	}

	sender.Close();
	receiver.Close();
	for ( int i = 0; i < static_cast<int>( sizeof( testCVarNames ) / sizeof( testCVarNames[0] ) ); ++i ) {
		if ( !savedCVars[i] ) {
			continue;
		}
		cvarSystem->SetCVarString( testCVarNames[i], savedCVarValues[i].c_str() );
		Common_RestorePerformancePresetCVarFlags( cvarSystem->Find( testCVarNames[i] ), savedCVarFlags[i] );
	}
	Common_RestorePerformancePresetModifiedFlags( savedModifiedFlags );
	if ( passed ) {
		common->Printf( "IPv6 network self-test: passed\n" );
	} else {
		common->Printf( "IPv6 network self-test: FAILED\n" );
	}
}

#if defined( OPENQ4_VISIONOS_3D )
// Weak shell hook: returns non-zero while visionOS ImmersiveSpace teardown is
// still shutting down so Vulkan device destruction never races the compositor.
extern "C" __attribute__((weak)) int OpenQ4_Vision3D_HoldRendererTeardown( void );
static int com_teardownWait3DStart = 0;

static bool Com_DeferTeardownWhile3D( const char *command ) {
	const bool hold = OpenQ4_Vision3D_HoldRendererTeardown != nullptr
		&& OpenQ4_Vision3D_HoldRendererTeardown() != 0;
	const openq4::vk::TeardownDeferralDecision decision =
		openq4::vk::EvaluateTeardownDeferral( hold, Sys_Milliseconds(), com_teardownWait3DStart, 10000 );
	switch ( decision ) {
		case openq4::vk::TeardownDeferralDecision::ProceedNow:
			return false;
		case openq4::vk::TeardownDeferralDecision::DeferFirstFrame:
			common->Printf( "%s: leaving external 3D panel before rebuilding renderer\n", command );
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "wait\n%s\n", command ) );
			return true;
		case openq4::vk::TeardownDeferralDecision::DeferWaiting:
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "wait\n%s\n", command ) );
			return true;
		case openq4::vk::TeardownDeferralDecision::ProceedTimedOut:
			common->Warning( "%s: external 3D exit timed out after 10 s; proceeding with teardown", command );
			return false;
	}
	return false;
}
#endif

/*
=================
Com_ReloadEngine_f
=================
*/
void Com_ReloadEngine_f( const idCmdArgs &args ) {
	bool menu = false;

	if ( !commonLocal.IsInitialized() ) {
		return;
	}

#if defined( OPENQ4_VISIONOS_3D )
	if ( Com_DeferTeardownWhile3D( ( args.Argc() > 1 && idStr::Icmp( args.Argv( 1 ), "menu" ) == 0 )
			? "reloadEngine menu" : "reloadEngine" ) ) {
		return;
	}
#endif

#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	// Full in-place engine reloads rebuild UIKit/Metal surfaces and subsystem
	// thread bindings from the engine worker thread; direct the player to
	// restart the app instead (non-waiting box avoids nested modal stalls).
	const char *title = common->GetLanguageDict()->GetString( "#str_235002" );
	const char *body = common->GetLanguageDict()->GetString( "#str_235003" );
	common->Printf( "reloadEngine refused on Apple mobile: restart app to apply\n" );
	if ( session != NULL ) {
		session->MessageBox( MSG_OK, body, title, false );
	}
	return;
#endif

	if ( args.Argc() > 1 && idStr::Icmp( args.Argv( 1 ), "menu" ) == 0 ) {
		menu = true;
	}

	common->Printf( "============= ReloadEngine start =============\n" );
	fileSystem->SetIsFileLoadingAllowed( true );
	if ( !menu ) {
		if ( idAsyncNetwork::serverDedicated.GetInteger() != 1 ) {
			Sys_ShowConsole( 1, false );
		} else if ( renderSystem != NULL && renderSystem->IsOpenGLRunning() ) {
			// This client comes back from the reload as a dedicated server with
			// no window: the console becomes its only one and quits on close, as
			// SpawnServer_f makes it when a client converts.
			Sys_ShowConsole( cvarSystem->GetCVarBool( "r_hiddenWindow" ) ? 0 : 1, true );
		}
		// A dedicated server's console already is its only window and quits on
		// close: the reload leaves it as it is.
	}
	com_preserveStartupRecoveryLog = com_logFile.GetInteger() != 0;
	// A reload the menus ask for (entering or leaving the Awakening campaign,
	// loading a mod) keeps the game window, as a game-module swap does. A
	// replacement window is not always given the focus: Windows refuses it once
	// the pointer has passed over another program while the old window was gone,
	// and the menus of an unfocused window ignore the mouse. A change of
	// rendering API or device still builds its window afresh.
	struct preserveWindowScope_t {
		explicit preserveWindowScope_t( bool preserve ) { GLimp_PreserveWindowOnShutdown( preserve ); }
		~preserveWindowScope_t() { GLimp_PreserveWindowOnShutdown( false ); }
	};
	{
		// Flush pending archived edits (e.g. Create Server settings) before ShutdownGame/InitGame replays openQ4Config.cfg.
		commonLocal.WriteConfiguration();
		const bool preserveWindow = menu && idAsyncNetwork::serverDedicated.GetInteger() != 1 &&
			renderSystem != NULL && renderSystem->IsOpenGLRunning() && !R_RendererModule_SelectionReloadPending();
		preserveWindowScope_t preserveWindowScope( preserveWindow );
		commonLocal.ShutdownGame( true );
	}
	if ( !R_RendererModule_FinishSelectionReload() ) {
		common->FatalError( "renderer selection reload could not retire the previous module" );
		return;
	}
	commonLocal.InitGame();
	com_preserveStartupRecoveryLog = false;
	if ( !menu && !idAsyncNetwork::serverDedicated.GetBool() ) {
		Sys_ShowConsole( 0, false );
	}
	common->Printf( "============= ReloadEngine end ===============\n" );

	if ( !cmdSystem->PostReloadEngine() ) {
		if ( menu ) {
			session->StartMenu( );
		}
	}
	fileSystem->SetIsFileLoadingAllowed( false );
}

// The async thread must not search the global CVar registry while a game DLL is
// registering its static CVars; see openQ4_ShouldUseSmoothSingleplayerSlowTime.
static std::atomic<bool> openQ4_singleplayerGameModuleReady( false );

/*
=================
idCommonLocal::RemountCampaign

Switches the single-player campaign (Quake 4 and The Awakening, with or without
a player's mod over it) in place, at the menu, instead of reloading the engine:
the window, the renderer and its images, the sound device, the interfaces and
the session stay up. What depends on the game directories is rebuilt:

- the game module is shut down and unloaded, with the decls it allocated;
- the filesystem mounts the new search path (fs_game, fs_game_base);
- every decl is detached from its file and the decl folders are registered
  again, so the new game's files define them exactly as at a fresh start
  (DeclManager_BeginRemount), and decls in use parse again at once;
- the language strings load again and the game module loads and initializes
  (registering and claiming its own decls), then decls no file defines any
  more are settled (DeclManager_FinishRemount);
- images, models, interface files and sound samples the new search path
  resolves differently are loaded again.

Settings carry across: the config is written to the old game directory before
the switch and to the new one after it, rather than replaying the new game's
default.cfg and config over the player's current settings.

False when it failed part way; the engine is then in no state to continue and
the caller must reload it (reloadEngine) to finish the switch.
=================
*/
bool idCommonLocal::RemountCampaign( const char *gameDir, const char *gameBase ) {
	const idStr toGame = gameDir;
	const idStr toBase = gameBase;
	const idStr fromGame = fileSystem->GetActiveGameDir();
	const int start = Sys_Milliseconds();
	Printf( "CAMPAIGN_SWITCH begin from=%s to=%s base=%s\n", fromGame.c_str(), toGame.c_str(), toBase.c_str() );

	cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
	WriteConfiguration();

	soundSystem->StopAllSounds();
	Sound_PurgeSamplesForRemount();
	const bool wasFileLoadingAllowed = fileSystem->GetIsFileLoadingAllowed();
	fileSystem->SetIsFileLoadingAllowed( true );

	int unloadMsec = 0, mountMsec = 0, declMsec = 0, gameMsec = 0, mediaMsec = 0;
	try {
		int phase = Sys_Milliseconds();
		openQ4_singleplayerGameModuleReady.store( false, std::memory_order_release );
		SetGameTimeScale( 1.0f );
		// The one-shot lifecycle of ShutdownGame: the state is published before
		// crossing into module code.
		Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_SHUTDOWN );
		if ( game != NULL && !gameShutdownCalled ) { gameShutdownCalled = true; game->Shutdown(); }
		// cached collision polygons hold material decls, as in ShutdownGame
		collisionModelManager->Shutdown();
		// the module's decl objects go while its allocators and vtables exist
		DeclManager_ReleaseModuleDecls();
		Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_FINALIZE );
		if ( game != NULL && !gameShutdownAfterDeclsCalled ) { gameShutdownAfterDeclsCalled = true; game->ShutdownAfterDecls(); }
		UnloadGameDLL();
		unloadMsec = Sys_Milliseconds() - phase;

		phase = Sys_Milliseconds();
		cvarSystem->SetCVarString( "fs_game", toGame.c_str() );
		cvarSystem->SetCVarString( "fs_game_base", toBase.c_str() );
		cvarSystem->SetCVarString( "com_nextGameModule", "game_sp" );
		fileSystem->Restart();
		mountMsec = Sys_Milliseconds() - phase;

		phase = Sys_Milliseconds();
		DeclManager_BeginRemount();
		InitLanguageDict( false, false );
		declMsec = Sys_Milliseconds() - phase;

		phase = Sys_Milliseconds();
		LoadGameDLL();
		DeclManager_FinishRemount();
		gameMsec = Sys_Milliseconds() - phase;
	}
	catch ( idException &ex ) {
		Warning( "The campaign switch to '%s' failed in phase '%s' (%s); reloading the engine to finish it",
			toGame.c_str(), Com_GameModuleLoadPhaseName( Com_GetGameModuleLoadPhase() ), ex.error );
		fileSystem->SetIsFileLoadingAllowed( wasFileLoadingAllowed );
		return false;
	}

	// Media the new search path resolves to other files: images and models
	// compare their source stamps, interface files their timestamps.
	const int phase = Sys_Milliseconds();
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reloadImages\n" );
	renderModelManager->ReloadModels( false );
	uiManager->Reload( false );
	mediaMsec = Sys_Milliseconds() - phase;

	// the settings as they stand, now in the new game directory too
	cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
	WriteConfiguration();
	fileSystem->SetIsFileLoadingAllowed( wasFileLoadingAllowed );

	Printf( "CAMPAIGN_SWITCH end to=%s awakening=%d msec=%d (unload %d, mount %d, decls %d, game %d, media %d)\n",
		fileSystem->GetActiveGameDir(), FS_AwakeningActive() ? 1 : 0, Sys_Milliseconds() - start,
		unloadMsec, mountMsec, declMsec, gameMsec, mediaMsec );
	return true;
}

bool Com_RemountCampaign( const char *gameDir, const char *gameBase ) {
	return commonLocal.RemountCampaign( gameDir, gameBase );
}

/*
=================
Com_ReloadGameModule_f
=================
*/
void Com_ReloadGameModule_f( const idCmdArgs &args ) {
	if ( !commonLocal.IsInitialized() ) {
		return;
	}

	// Copy CVar-backed strings before teardown. Config replay and module unload
	// can replace their backing storage while this command is still running.
	const idStr requestedModule = cvarSystem->GetCVarString( "com_nextGameModule" );
	if ( !openQ4_IsValidGameModuleName( requestedModule.c_str() ) ) {
		common->Printf( "reloadGameModule requested without a valid com_nextGameModule; falling back to reloadEngine\n" );
		Com_ReloadEngine_f( args );
		return;
	}
#if defined( OPENQ4_VISIONOS_3D )
	if ( Com_DeferTeardownWhile3D( "reloadGameModule" ) ) {
		return;
	}
#endif
	const idStr previousModule = cvarSystem->GetCVarString( "com_activeGameModule" );

	common->Printf( "============= ReloadGameModule start =============\n" );
	fileSystem->SetIsFileLoadingAllowed( true );

#ifndef ID_DEDICATED
	if ( !com_skipRenderer.GetBool() && renderSystem->IsOpenGLRunning() ) {
		commonLocal.PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104350" ) );
	}
#endif

	// A module swap tears down and rebuilds the renderer, the sound system and
	// the whole decl set in the middle of a menu click. Without a guard an
	// ERP_DROP anywhere in there unwinds all the way to idCommonLocal::Frame,
	// which swallows it silently and leaves a half-built engine with no clue in
	// the log about which half failed.
	idStr swapError;
	idStr cleanupError;
	idStr rollbackError;
	gameModuleLoadPhase_t failedPhase = GAME_MODULE_PHASE_IDLE;
	bool swapFailed = false;
	bool oldShutdownComplete = false;
	bool newInitStarted = false;
	const bool tryInPlace = commonLocal.CanSwitchGameModeInPlace( requestedModule.c_str() );
	try {
		if ( tryInPlace ) {
			commonLocal.SwitchGameModeInPlace( requestedModule.c_str(), oldShutdownComplete, newInitStarted );
		} else {
			// Flush pending archived edits (e.g. Create Server settings) before ShutdownGame/InitGame replays openQ4Config.cfg.
			commonLocal.WriteConfiguration();
			GLimp_PreserveWindowOnShutdown( true );
			commonLocal.ShutdownGame( true );
			oldShutdownComplete = true;
			GLimp_PreserveWindowOnShutdown( false );
			newInitStarted = true;
			commonLocal.InitGame();
		}
	}
	catch( idException &ex ) {
		GLimp_PreserveWindowOnShutdown( false );
		swapFailed = true;
		swapError = ex.error;
		failedPhase = Com_GetGameModuleLoadPhase();

		// If the replacement InitGame (or an in-place resident switch) started,
		// its decls, renderer, UI or game object may be only partly initialized.
		// Tear that attempt back down before trying to restore the previous module.
		if ( newInitStarted || tryInPlace ) {
			try {
				commonLocal.ShutdownGame( true );
				oldShutdownComplete = true;
			}
			catch( idException &cleanupException ) {
				cleanupError = cleanupException.error;
			}
		}
	}

	if ( swapFailed ) {
		cvarSystem->SetCVarString( "com_nextGameModule", "" );
		common->Warning(
			"game module swap to '%s' failed at phase '%s': %s",
			requestedModule.c_str(),
			Com_GameModuleLoadPhaseName( failedPhase ),
			swapError.c_str() );

		bool rollbackSucceeded = false;
		if ( oldShutdownComplete && cleanupError.IsEmpty() && openQ4_IsValidGameModuleName( previousModule.c_str() ) ) {
			// The requested si_gameType already names the new module by this point.
			// Restore a safe canonical mode for the old module before declarations
			// are rebuilt; the user's archived settings replay normally afterwards.
			cvarSystem->SetCVarString(
				"si_gameType",
				idStr::Icmp( previousModule.c_str(), "game_mp" ) == 0 ? "DM" : "singleplayer" );
			cvarSystem->SetCVarString( "com_nextGameModule", previousModule.c_str() );
			try {
				commonLocal.InitGame();
				rollbackSucceeded = true;
			}
			catch( idException &rollbackException ) {
				rollbackError = rollbackException.error;
			}
		} else if ( !cleanupError.IsEmpty() ) {
			rollbackError = va( "partial replacement cleanup failed: %s", cleanupError.c_str() );
		} else if ( !oldShutdownComplete ) {
			rollbackError = "the previous module did not finish shutting down";
		} else {
			rollbackError = "the previously active module name was unavailable";
		}

		if ( !rollbackSucceeded ) {
			common->FatalError(
				"game module swap to '%s' failed (%s), and rollback to '%s' failed (%s)",
				requestedModule.c_str(),
				swapError.c_str(),
				previousModule.c_str(),
				rollbackError.c_str() );
			return;
		}

		common->Printf( "============= ReloadGameModule failed ============\n" );
		// Whatever was queued to run after the swap assumed the new module
		// came up. Do not run it; the next successful swap overwrites it. A
		// dedicated server it was holding back goes with it, so a later listen
		// server does not inherit the request.
		idAsyncNetwork::AbandonDeferredDedicatedSpawn();
#ifndef ID_DEDICATED
		// ArenaCampaign::Shutdown deliberately preserves its transaction across
		// the expected game_sp -> game_mp swap. If InitGame failed, that handoff
		// will never complete, so release the token and restore the saved server
		// settings before returning to a usable menu.
		if ( arenaCampaign.NeedsCleanup() ) {
			arenaCampaign.AbortMatch();
		}
#endif
		session->StartMenu();
		fileSystem->SetIsFileLoadingAllowed( false );
		return;
	}

	common->Printf( "============= ReloadGameModule end ===============\n" );

	if ( !cmdSystem->PostReloadEngine() ) {
#ifndef ID_DEDICATED
		// A successful module load is not enough for Arena: its replayed
		// spawnServer command is the second half of the transaction. If that
		// command disappeared, fail closed instead of leaving an active token
		// and archived multiplayer overrides stranded behind the main menu.
		const bool abandonedArenaLaunch = arenaCampaign.NeedsCleanup();
		if ( abandonedArenaLaunch ) {
			arenaCampaign.AbortMatch();
		}
#endif
		session->StartMenu();
#ifndef ID_DEDICATED
		// Say why the match never started, as every other failed launch does,
		// instead of reopening the browser as if the button had been ignored.
		if ( abandonedArenaLaunch ) {
			arenaCampaign.ReportStartFailure();
		}
#endif
	}
	fileSystem->SetIsFileLoadingAllowed( false );
}

/*
===============
idCommonLocal::GetLanguageDict
===============
*/
const idLangDict *idCommonLocal::GetLanguageDict( void ) {
	return &languageDict;
}

/*
===============
idCommonLocal::FilterLangList
===============
*/
void idCommonLocal::FilterLangList( idStrList* list, idStr lang ) {
	
	lang.Strip( ' ' );
	lang.Strip( '\t' );
	lang.Strip( '\r' );
	lang.Strip( '\n' );
	lang.ToLower();

	idStr temp;
	for( int i = 0; i < list->Num(); i++ ) {
		temp = (*list)[i];
		temp = temp.Right( temp.Length() - idStr::Length( "strings/" ) );
		temp = temp.Left(lang.Length());
		if(idStr::Icmp(temp, lang) != 0) {
			list->RemoveIndex(i);
			i--;
		}
	}
}

static void Common_NormalizeLanguageName( idStr &language ) {
	language.Strip( ' ' );
	language.Strip( '\t' );
	language.Strip( '\r' );
	language.Strip( '\n' );
	language.ToLower();
	if ( language.IsEmpty() ) {
		language = "english";
	}
}

static bool Common_TrySelectLanguage( const idStrList &languages, const char *candidate, idStr &selected ) {
	if ( candidate == NULL || candidate[ 0 ] == '\0' ) {
		return false;
	}

	for ( int i = 0; i < languages.Num(); ++i ) {
		if ( !languages[ i ].Icmp( candidate ) ) {
			selected = languages[ i ];
			return true;
		}
	}

	return false;
}

static void Common_AppendUniqueLanguage( idStrList &languages, const char *language ) {
	idStr selected;
	if ( language == NULL || language[ 0 ] == '\0' || Common_TrySelectLanguage( languages, language, selected ) ) {
		return;
	}
	languages.Append( language );
}

/*
===============
Common_AppendLanguagesWithStringTables

ListAvailableLanguagePacks only sees the retail zpak_<language> media archives,
because those are what carry a language's recorded dialogue. That is the right
test for a retail localisation, but it is the wrong one for a language whose
text ships in the base paks with no media pack of its own - openQ4 translates
its own strings for languages id never recorded VO for, and gating on the media
pack rejected them before the tables were ever consulted.

Take the union instead: a language is selectable if it has a media pack or a
string table. The dictionary loads English first and overlays the selected
language, so a text-only language still renders, just with English audio.
===============
*/
static void Common_AppendLanguagesWithStringTables( const idStrList &langFiles, idStrList &languages ) {
	const int prefixLength = idStr::Length( "strings/" );

	for ( int i = 0; i < langFiles.Num(); ++i ) {
		idStr fileName = langFiles[ i ];
		if ( fileName.Length() <= prefixLength ) {
			continue;
		}
		fileName = fileName.Right( fileName.Length() - prefixLength );

		// "<language>_<category>.lang"
		const int separator = fileName.Find( '_' );
		if ( separator <= 0 ) {
			continue;
		}
		fileName.CapLength( separator );
		fileName.ToLower();

		// Only names the engine actually knows, so a stray file cannot invent a
		// language the rest of the system has no font or codepage policy for.
		for ( int name = 0; sysLanguageNames[ name ] != NULL; ++name ) {
			if ( !fileName.Icmp( sysLanguageNames[ name ] ) ) {
				Common_AppendUniqueLanguage( languages, sysLanguageNames[ name ] );
				break;
			}
		}
	}
}

static const char *Common_MapLocaleLanguageCode( const char *languageCode ) {
	struct languageMap_t {
		const char *code;
		const char *sysLang;
	};
	static const languageMap_t languageMap[] = {
		{ "en", "english" },
		{ "es", "spanish" },
		{ "fr", "french" },
		{ "it", "italian" },
		{ "de", "german" },
		{ "ru", "russian" },
		{ "pl", "polish" },
		{ "ko", "korean" },
		{ "kr", "korean" },
		{ "ja", "japanese" },
		{ "jp", "japanese" },
		{ "zh", "chinese" },
		// Portuguese has one table, written for Brazil; it is still the closest
		// match for a European Portuguese locale.
		{ "pt", "brazilian" },
		{ "cs", "czech" },
		{ "hu", "hungarian" },
		{ "tr", "turkish" },
		{ "uk", "ukrainian" },
		{ NULL, NULL }
	};

	if ( languageCode == NULL || languageCode[ 0 ] == '\0' ) {
		return NULL;
	}

	for ( int i = 0; languageMap[ i ].code != NULL; ++i ) {
		if ( !idStr::Icmp( languageCode, languageMap[ i ].code ) ) {
			return languageMap[ i ].sysLang;
		}
	}

	return NULL;
}

static void Common_AppendPreferredLanguageFromLocaleToken( const char *localeToken, idStrList &preferredLanguages ) {
	idStr languageCode;
	int cutLength;

	if ( localeToken == NULL || localeToken[ 0 ] == '\0' ) {
		return;
	}

	languageCode = localeToken;
	languageCode.Strip( ' ' );
	languageCode.Strip( '\t' );
	languageCode.Strip( '\r' );
	languageCode.Strip( '\n' );
	if ( languageCode.IsEmpty() || !languageCode.Icmp( "C" ) || !languageCode.Icmp( "POSIX" ) ) {
		return;
	}

	languageCode.ToLower();
	cutLength = languageCode.Length();
	const char delimiters[] = { '_', '-', '.', '@' };
	const int numDelimiters = sizeof( delimiters ) / sizeof( delimiters[ 0 ] );
	for ( int i = 0; i < numDelimiters; ++i ) {
		const int delimiterIndex = languageCode.Find( delimiters[ i ] );
		if ( delimiterIndex >= 0 && delimiterIndex < cutLength ) {
			cutLength = delimiterIndex;
		}
	}
	languageCode.CapLength( cutLength );

	Common_AppendUniqueLanguage( preferredLanguages, Common_MapLocaleLanguageCode( languageCode.c_str() ) );
}

static void Common_AppendPreferredLanguagesFromLocaleList( const char *localeList, idStrList &preferredLanguages ) {
	idStr token;

	if ( localeList == NULL || localeList[ 0 ] == '\0' ) {
		return;
	}

	for ( int i = 0; ; ++i ) {
		const char ch = localeList[ i ];
		if ( ch == ':' || ch == ';' || ch == '\0' ) {
			Common_AppendPreferredLanguageFromLocaleToken( token.c_str(), preferredLanguages );
			token.Clear();
			if ( ch == '\0' ) {
				break;
			}
			continue;
		}
		token.Append( ch );
	}
}

#if defined( _WIN32 )
static const char *Common_MapWindowsPrimaryLanguage( WORD primaryLanguage ) {
	switch ( primaryLanguage ) {
		case LANG_ENGLISH: return "english";
		case LANG_SPANISH: return "spanish";
		case LANG_FRENCH: return "french";
		case LANG_ITALIAN: return "italian";
		case LANG_GERMAN: return "german";
		case LANG_RUSSIAN: return "russian";
		case LANG_POLISH: return "polish";
		case LANG_KOREAN: return "korean";
		case LANG_JAPANESE: return "japanese";
		case LANG_CHINESE: return "chinese";
		case LANG_PORTUGUESE: return "brazilian";
		case LANG_CZECH: return "czech";
		case LANG_HUNGARIAN: return "hungarian";
		case LANG_TURKISH: return "turkish";
		case LANG_UKRAINIAN: return "ukrainian";
		default: return NULL;
	}
}
#endif

static void Common_GetOSPreferredLanguages( idStrList &preferredLanguages ) {
	preferredLanguages.Clear();

#if defined( USE_SDL3 )
	int localeCount = 0;
	SDL_Locale **locales = SDL_GetPreferredLocales( &localeCount );
	if ( locales != NULL ) {
		for ( int i = 0; i < localeCount && locales[ i ] != NULL; ++i ) {
			Common_AppendPreferredLanguageFromLocaleToken( locales[ i ]->language, preferredLanguages );
		}
		SDL_free( locales );
	}
#endif

#if defined( _WIN32 )
	Common_AppendUniqueLanguage(
		preferredLanguages,
		Common_MapWindowsPrimaryLanguage( PRIMARYLANGID( GetUserDefaultUILanguage() ) ) );
#endif

	const char *envNames[] = {
		"LANGUAGE",
		"LC_ALL",
		"LC_MESSAGES",
		"LANG",
		NULL
	};
	for ( int i = 0; envNames[ i ] != NULL; ++i ) {
		Common_AppendPreferredLanguagesFromLocaleList( Common_GetNonEmptyEnv( envNames[ i ] ), preferredLanguages );
	}
}

static idStr Common_FormatLanguageList( const idStrList &languages ) {
	idStr formatted;

	for ( int i = 0; i < languages.Num(); ++i ) {
		if ( i > 0 ) {
			formatted += ", ";
		}
		formatted += languages[ i ];
	}

	return formatted;
}

static bool Common_ResolveLanguageSelection( const idStr &requestedLanguage, const idStrList &availableLanguagePacks, bool preferOSLanguage, idStr &resolvedLanguage, bool &usedOSPreference ) {
	idStrList preferredLanguages;

	resolvedLanguage = requestedLanguage;
	usedOSPreference = false;

	if ( availableLanguagePacks.Num() == 0 ) {
		return false;
	}

	if ( preferOSLanguage || !Common_TrySelectLanguage( availableLanguagePacks, requestedLanguage.c_str(), resolvedLanguage ) ) {
		Common_GetOSPreferredLanguages( preferredLanguages );
		for ( int i = 0; i < preferredLanguages.Num(); ++i ) {
			if ( Common_TrySelectLanguage( availableLanguagePacks, preferredLanguages[ i ].c_str(), resolvedLanguage ) ) {
				usedOSPreference = true;
				return idStr::Icmp( resolvedLanguage.c_str(), requestedLanguage.c_str() ) != 0;
			}
		}
	}

	if ( Common_TrySelectLanguage( availableLanguagePacks, requestedLanguage.c_str(), resolvedLanguage ) ) {
		return idStr::Icmp( resolvedLanguage.c_str(), requestedLanguage.c_str() ) != 0;
	}

	if ( Common_TrySelectLanguage( availableLanguagePacks, "english", resolvedLanguage ) ) {
		return idStr::Icmp( resolvedLanguage.c_str(), requestedLanguage.c_str() ) != 0;
	}

	resolvedLanguage = availableLanguagePacks[ 0 ];
	return idStr::Icmp( resolvedLanguage.c_str(), requestedLanguage.c_str() ) != 0;
}

/*
===============
idCommonLocal::InitLanguageDict
===============
*/
/*
===============
Common_LoadLanguageFileLayers

A mod that ships a string table under the same name as one beneath it (a copy of
english_openq4.lang taken from an older openQ4, say) replaces that whole file in
the search path, and every string its copy leaves out disappears: newer menus
then show raw #str_ ids. As idDeclManagerLocal::LoadDeclFileLayers does for decl
files, the copies the mod shadows are read first, from their own directories
(retail, the openQ4 runtime, then fs_game_base), and the mod's copy last, so its
strings win and only the ones it lacks come from below. A table no mod
directory holds loads as before.
===============
*/
static bool Common_IsLanguageModDir( const char *gameDir ) {
	return gameDir != NULL && gameDir[0] != '\0' && idStr::Icmp( gameDir, BASE_GAMEDIR ) && idStr::Icmp( gameDir, OPENQ4_GAMEDIR );
}

static bool Common_DirHoldsLanguageFile( const char *fileName, const char *gameDir ) {
	idFile *copy = fileSystem->OpenFileRead( fileName, false, gameDir );
	if ( copy == NULL ) {
		return false;
	}
	fileSystem->CloseFile( copy );
	return true;
}

static void Common_LoadLanguageFileLayers( idLangDict &dict, const char *fileName ) {
	const char *topGameDir = cvarSystem->GetCVarString( "fs_game" );
	const char *modBaseDir = cvarSystem->GetCVarString( "fs_game_base" );
	const char *modDir = NULL;
	if ( Common_IsLanguageModDir( topGameDir ) && Common_DirHoldsLanguageFile( fileName, topGameDir ) ) {
		modDir = topGameDir;
	} else if ( Common_IsLanguageModDir( modBaseDir ) && idStr::Icmp( modBaseDir, topGameDir ) &&
			Common_DirHoldsLanguageFile( fileName, modBaseDir ) ) {
		// the mod leaves the table to its base; layer beneath the base's copy
		modDir = modBaseDir;
		modBaseDir = "";
	}

	if ( modDir != NULL ) {
		// lowest first: each later copy's strings take precedence
		const char *lowerDirs[] = { BASE_GAMEDIR, OPENQ4_GAMEDIR, modBaseDir };
		const int numLowerDirs = (int)( sizeof( lowerDirs ) / sizeof( lowerDirs[0] ) );
		for ( int i = 0; i < numLowerDirs; i++ ) {
			const char *gameDir = lowerDirs[i];
			if ( gameDir[0] == '\0' || !idStr::Icmp( gameDir, modDir ) ) {
				continue;
			}
			// fs_game_base may name the runtime or retail directory itself
			bool alreadyLayered = false;
			for ( int j = 0; j < i; j++ ) {
				if ( !idStr::Icmp( lowerDirs[j], gameDir ) ) {
					alreadyLayered = true;
				}
			}
			if ( !alreadyLayered && Common_DirHoldsLanguageFile( fileName, gameDir ) ) {
				dict.Load( fileName, false, gameDir );
			}
		}
	}

	dict.Load( fileName, false );
}

void idCommonLocal::InitLanguageDict( bool applyStartupSysLang, bool allowAutoLanguageSelect ) {
	idStr fileName;
	languageDict.Clear();

	//D3XP: Instead of just loading a single lang file for each language
	//we are going to load all files that begin with the language name
	//similar to the way pak files work. So you can place english001.lang
	//to add new strings to the english language dictionary
	idFileList*	langFiles;
	langFiles =  fileSystem->ListFilesTree( "strings", ".lang", true );
	
	idStrList langList = langFiles->GetList();
	idStrList availableLanguagePacks;
	fileSystem->ListAvailableLanguagePacks( availableLanguagePacks );
	Common_AppendLanguagesWithStringTables( langList, availableLanguagePacks );
	const bool hasStartupSysLang = Common_HasStartupVariable( "sys_lang" );

	if ( applyStartupSysLang ) {
		// Let command-line sys_lang apply for the early startup dictionary load.
		StartupVariable( "sys_lang", false );
	}
	idStr langName = cvarSystem->GetCVarString( "sys_lang" );
	Common_NormalizeLanguageName( langName );
	const idStr requestedLangName = langName;
	idStr resolvedLangName;
	bool usedOSPreference = false;
	const bool languagePackChangedSelection = Common_ResolveLanguageSelection(
		requestedLangName,
		availableLanguagePacks,
		allowAutoLanguageSelect && !hasStartupSysLang,
		resolvedLangName,
		usedOSPreference );
	if ( languagePackChangedSelection ) {
		if ( usedOSPreference && allowAutoLanguageSelect && !hasStartupSysLang ) {
			common->Printf(
				"Selecting startup language '%s' from OS preference and available language packs (%s)\n",
				resolvedLangName.c_str(),
				Common_FormatLanguageList( availableLanguagePacks ).c_str() );
		} else if ( usedOSPreference ) {
			common->Printf(
				"Language pack for sys_lang '%s' is not available; using OS-preferred '%s' from available language packs (%s)\n",
				requestedLangName.c_str(),
				resolvedLangName.c_str(),
				Common_FormatLanguageList( availableLanguagePacks ).c_str() );
		} else {
			common->Printf(
				"Language pack for sys_lang '%s' is not available; using '%s' from available language packs (%s)\n",
				requestedLangName.c_str(),
				resolvedLangName.c_str(),
				Common_FormatLanguageList( availableLanguagePacks ).c_str() );
		}
		langName = resolvedLangName;
	}
	if ( idStr::Cmp( langName.c_str(), cvarSystem->GetCVarString( "sys_lang" ) ) != 0 ) {
		cvarSystem->SetCVarString( "sys_lang", langName.c_str() );
	}

	//Loop through the list and filter
	idStrList currentLangList = langList;
	FilterLangList(&currentLangList, langName);
	
	if ( currentLangList.Num() == 0 ) {
		// reset cvar to default and try to load again
		common->Printf( "No language files found for sys_lang '%s'; falling back to English\n", langName.c_str() );
		langName = "english";
		cvarSystem->SetCVarString( "sys_lang", langName.c_str() );
		currentLangList = langList;
		FilterLangList( &currentLangList, langName );
	}

	// Both the string tables and the byte-indexed fonts are 8-bit, so the
	// codepage has to be chosen before anything is loaded and it applies to the
	// English fallback tables as well - one dictionary cannot hold two
	// codepages. Polish selects Windows-1250; everything else Windows-1252.
	LangDict_SetActiveCodePage( LangDict_CodePageForLanguage( langName.c_str() ) );

	if ( idStr::Icmp( langName.c_str(), "english" ) != 0 ) {
		idStrList englishLangList = langList;
		FilterLangList( &englishLangList, "english" );
		for ( int i = 0; i < englishLangList.Num(); i++ ) {
			Common_LoadLanguageFileLayers( languageDict, englishLangList[i] );
		}
	}

	for( int i = 0; i < currentLangList.Num(); i++ ) {
		Common_LoadLanguageFileLayers( languageDict, currentLangList[i] );
	}

	fileSystem->FreeFileList(langFiles);

	Sys_InitScanTable();
	// The retained interface lays its text out again for a new dictionary. A
	// reload that read back the same strings (a campaign switch whose games
	// share their tables) leaves it as it is: that relayout costs over a second.
	uint64_t contentHash = 1469598103934665603ull;
	for ( int i = 0; i < languageDict.GetNumKeyVals(); i++ ) {
		const idLangKeyValue *kv = languageDict.GetKeyVal( i );
		for ( const idStr *text : { &kv->key, &kv->value } ) {
			for ( int c = 0; c <= text->Length(); c++ ) {
				contentHash = ( contentHash ^ (byte)( *text )[ c ] ) * 1099511628211ull;
			}
		}
	}
	contentHash ^= idStr::Hash( cvarSystem->GetCVarString( "sys_lang" ) );
	if ( !languageDictHashed || contentHash != languageDictHash ) {
		languageDictHashed = true;
		languageDictHash = contentHash;
		RetainedUI_LanguageChanged();
	}
}

/*
===============
idCommonLocal::LocalizeSpecificMapData
===============
*/
void idCommonLocal::LocalizeSpecificMapData( const char *fileName, idLangDict &langDict, const idLangDict &replaceArgs ) {
	idStr out, ws, work;

	idMapFile map;
	if ( map.Parse( fileName, false, false ) ) {
		int count = map.GetNumEntities();
		for ( int i = 0; i < count; i++ ) {
			idMapEntity *ent = map.GetEntity( i );
			if ( ent ) {
				for ( int j = 0; j < replaceArgs.GetNumKeyVals(); j++ ) {
					const idLangKeyValue *kv = replaceArgs.GetKeyVal( j );
					const char *temp = ent->epairs.GetString( kv->key );
					if ( temp && *temp ) {
						idStr val = kv->value;
						if ( val == temp ) {
							ent->epairs.Set( kv->key, langDict.AddString( temp ) );
						}
					}
				}
			}
		}
	map.Write( fileName, ".map" );
	}
}

/*
===============
idCommonLocal::LocalizeMapData
===============
*/
void idCommonLocal::LocalizeMapData( const char *fileName, idLangDict &langDict ) {
	const char *buffer = NULL;
	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );

	common->SetRefreshOnPrint( true );

	if ( fileSystem->ReadFile( fileName, (void**)&buffer ) > 0 ) {
		src.LoadMemory( buffer, idLib::SizeToInt( strlen( buffer ), "idCommonLocal::LocalizeMapData" ), fileName );
		if ( src.IsLoaded() ) {
			common->Printf( "Processing %s\n", fileName );
			idStr mapFileName;
			idToken token, token2;
			idLangDict replaceArgs;
			while ( src.ReadToken( &token ) ) {
				mapFileName = token;
				replaceArgs.Clear();
				src.ExpectTokenString( "{" );
				while ( src.ReadToken( &token) ) {
					if ( token == "}" ) {
						break;
					}
					if ( src.ReadToken( &token2 ) ) {
						if ( token2 == "}" ) {
							break;
						}
						replaceArgs.AddKeyVal( token, token2 );
					}
				}
				common->Printf( "  localizing map %s...\n", mapFileName.c_str() );
				LocalizeSpecificMapData( mapFileName, langDict, replaceArgs );
			}
		}
		fileSystem->FreeFile( (void*)buffer );
	}

	common->SetRefreshOnPrint( false );
}

/*
===============
idCommonLocal::LocalizeGui
===============
*/
void idCommonLocal::LocalizeGui( const char *fileName, idLangDict &langDict ) {
	idStr out, ws, work;
	const char *buffer = NULL;
	out.Empty();
	int k;
	char ch;
	char slash = '\\';
	char tab = 't';
	char nl = 'n';
	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );
	if ( fileSystem->ReadFile( fileName, (void**)&buffer ) > 0 ) {
		src.LoadMemory( buffer, idLib::SizeToInt( strlen( buffer ), "idCommonLocal::LocalizeGui" ), fileName );
		if ( src.IsLoaded() ) {
			idFile *outFile = fileSystem->OpenFileWrite( fileName ); 
			common->Printf( "Processing %s\n", fileName );
			session->UpdateScreen();
			idToken token;
			while( src.ReadToken( &token ) ) {
				src.GetLastWhiteSpace( ws );
				out += ws;
				if ( token.type == TT_STRING ) {
					out += va( "\"%s\"", token.c_str() );
				} else {
					out += token;
				}
				if ( out.Length() > 200000 ) {
					outFile->Write( out.c_str(), out.Length() );
					out = "";
				}
				work = token.Right( 6 );
				if ( token.Icmp( "text" ) == 0 || work.Icmp( "::text" ) == 0 || token.Icmp( "choices" ) == 0 ) {
					if ( src.ReadToken( &token ) ) {
						// see if already exists, if so save that id to this position in this file
						// otherwise add this to the list and save the id to this position in this file
						src.GetLastWhiteSpace( ws );
						out += ws;
						token = langDict.AddString( token );
						out += "\"";
						for ( k = 0; k < token.Length(); k++ ) {
							ch = token[k];
							if ( ch == '\t' ) {
								out += slash;
								out += tab;
							} else if ( ch == '\n' || ch == '\r' ) {
								out += slash;
								out += nl;
							} else {
								out += ch;
							}
						}
						out += "\"";
					}
				} else if ( token.Icmp( "comment" ) == 0 ) {
					if ( src.ReadToken( &token ) ) {
						// need to write these out by hand to preserve any \n's
						// see if already exists, if so save that id to this position in this file
						// otherwise add this to the list and save the id to this position in this file
						src.GetLastWhiteSpace( ws );
						out += ws;
						out += "\"";
						for ( k = 0; k < token.Length(); k++ ) {
							ch = token[k];
							if ( ch == '\t' ) {
								out += slash;
								out += tab;
							} else if ( ch == '\n' || ch == '\r' ) {
								out += slash;
								out += nl;
							} else {
								out += ch;
							}
						}
						out += "\"";
					}
				}
			}
			outFile->Write( out.c_str(), out.Length() );
			fileSystem->CloseFile( outFile );
		}
		fileSystem->FreeFile( (void*)buffer );
	}
}

/*
=================
ReloadLanguage_f
=================
*/
void Com_ReloadLanguage_f( const idCmdArgs &args ) {
	(void)args;
	const bool wasFileLoadingAllowed = fileSystem->GetIsFileLoadingAllowed();
	fileSystem->SetIsFileLoadingAllowed( true );
	commonLocal.InitLanguageDict( false, false );
	fileSystem->SetIsFileLoadingAllowed( wasFileLoadingAllowed );
}

/*
=================
Com_WriteAssetLog_f
=================
*/
void Com_WriteAssetLog_f( const idCmdArgs &args ) {
	(void)args;
	fileSystem->WriteAssetLog();
}

/*
=================
Com_ClearAssetLog_f
=================
*/
void Com_ClearAssetLog_f( const idCmdArgs &args ) {
	(void)args;
	fileSystem->ClearAssetLog();
}

typedef idHashTable<idStrList> ListHash;
void LoadMapLocalizeData(ListHash& listHash) {

	idStr fileName = "map_localize.cfg";
	const char *buffer = NULL;
	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );

	if ( fileSystem->ReadFile( fileName, (void**)&buffer ) > 0 ) {
		src.LoadMemory( buffer, idLib::SizeToInt( strlen( buffer ), "LoadMapLocalizeData" ), fileName );
		if ( src.IsLoaded() ) {
			idStr classname;
			idToken token;



			while ( src.ReadToken( &token ) ) {
				classname = token;
				src.ExpectTokenString( "{" );

				idStrList list;
				while ( src.ReadToken( &token) ) {
					if ( token == "}" ) {
						break;
					}
					list.Append(token);
				}

				listHash.Set(classname, list);
			}
		}
		fileSystem->FreeFile( (void*)buffer );
	}

}

void LoadGuiParmExcludeList(idStrList& list) {

	idStr fileName = "guiparm_exclude.cfg";
	const char *buffer = NULL;
	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );

	if ( fileSystem->ReadFile( fileName, (void**)&buffer ) > 0 ) {
		src.LoadMemory( buffer, idLib::SizeToInt( strlen( buffer ), "LoadGuiParmExcludeList" ), fileName );
		if ( src.IsLoaded() ) {
			idStr classname;
			idToken token;



			while ( src.ReadToken( &token ) ) {
				list.Append(token);
			}
		}
		fileSystem->FreeFile( (void*)buffer );
	}
}

bool TestMapVal(idStr& str) {
	//Already Localized?
	if(str.Find("#str_") != -1) {
		return false;
	}

	return true;
}

bool TestGuiParm(const char* parm, const char* value, idStrList& excludeList) {

	idStr testVal = value;

	//Already Localized?
	if(testVal.Find("#str_") != -1) {
		return false;
	}

	//Numeric
	if(testVal.IsNumeric()) {
		return false;
	}

	//Contains ::
	if(testVal.Find("::") != -1) {
		return false;
	}

	//Contains /
	if(testVal.Find("/") != -1) {
		return false;
	}

	if(excludeList.Find(testVal)) {
		return false;
	}

	return true;
}

void GetFileList(const char* dir, const char* ext, idStrList& list) {

	//Recurse Subdirectories
	idStrList dirList;
	Sys_ListFiles(dir, "/", dirList);
	for(int i = 0; i < dirList.Num(); i++) {
		if(dirList[i] == "." || dirList[i] == "..") {
			continue;
		}
		idStr fullName = va("%s/%s", dir, dirList[i].c_str());
		GetFileList(fullName, ext, list);
	}

	idStrList fileList;
	Sys_ListFiles(dir, ext, fileList);
	for(int i = 0; i < fileList.Num(); i++) {
		idStr fullName = va("%s/%s", dir, fileList[i].c_str());
		list.Append(fullName);
	}
}

int LocalizeMap(const char* mapName, idLangDict &langDict, ListHash& listHash, idStrList& excludeList, bool writeFile) {

	common->Printf("Localizing Map '%s'\n", mapName);

	int strCount = 0;
	
	idMapFile map;
	if ( map.Parse(mapName, false, false ) ) {
		int count = map.GetNumEntities();
		for ( int j = 0; j < count; j++ ) {
			idMapEntity *ent = map.GetEntity( j );
			if ( ent ) {

				idStr classname = ent->epairs.GetString("classname");

				//Hack: for info_location
				bool hasLocation = false;

				idStrList* list;
				listHash.Get(classname, &list);
				if(list) {

					for(int k = 0; k < list->Num(); k++) {

						idStr val = ent->epairs.GetString((*list)[k], "");
						
						if(val.Length() && classname == "info_location" && (*list)[k] == "location") {
							hasLocation = true;
						}

						if(val.Length() && TestMapVal(val)) {
							
							if(!hasLocation || (*list)[k] == "location") {
								//Localize it!!!
								strCount++;
								ent->epairs.Set( (*list)[k], langDict.AddString( val ) );
							}
						}
					}
				}

				listHash.Get("all", &list);
				if(list) {
					for(int k = 0; k < list->Num(); k++) {
						idStr val = ent->epairs.GetString((*list)[k], "");
						if(val.Length() && TestMapVal(val)) {
							//Localize it!!!
							strCount++;
							ent->epairs.Set( (*list)[k], langDict.AddString( val ) );
						}
					}
				}

				//Localize the gui_parms
				const idKeyValue* kv = ent->epairs.MatchPrefix("gui_parm");
				while( kv ) {
					if(TestGuiParm(kv->GetKey(), kv->GetValue(), excludeList)) {
						//Localize It!
						strCount++;
						ent->epairs.Set( kv->GetKey(), langDict.AddString( kv->GetValue() ) );
					}
					kv = ent->epairs.MatchPrefix( "gui_parm", kv );
				}
			}
		}
		if(writeFile && strCount > 0)  {
			//Before we write the map file lets make a backup of the original
			idStr file =  fileSystem->RelativePathToOSPath(mapName);
			idStr bak = file.Left(file.Length() - 4);
			bak.Append(".bak_loc");
			fileSystem->CopyFile( file, bak );
			
			map.Write( mapName, ".map" );
		}
	}

	common->Printf("Count: %d\n", strCount);
	return strCount;
}

/*
=================
LocalizeMaps_f
=================
*/
void Com_LocalizeMaps_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		common->Printf( "Usage: localizeMaps <count | dictupdate | all> <map>\n" );
		return;
	}

	int strCount = 0;
	
	bool count = false;
	bool dictUpdate = false;
	bool write = false;

	if ( idStr::Icmp( args.Argv(1), "count" ) == 0 ) {
		count = true;
	} else if ( idStr::Icmp( args.Argv(1), "dictupdate" ) == 0 ) {
		count = true;
		dictUpdate = true;
	} else if ( idStr::Icmp( args.Argv(1), "all" ) == 0 ) {
		count = true;
		dictUpdate = true;
		write = true;
	} else {
		common->Printf( "Invalid Command\n" );
		common->Printf( "Usage: localizeMaps <count | dictupdate | all>\n" );
		return;

	}

	idLangDict strTable;
	idStr filename = va("strings/english%.3i.lang", com_product_lang_ext.GetInteger());
	if(strTable.Load( filename ) == false) {
		//This is a new file so set the base index
		strTable.SetBaseID(com_product_lang_ext.GetInteger()*100000);
	}

	common->SetRefreshOnPrint( true );
	
	ListHash listHash;
	LoadMapLocalizeData(listHash);

	idStrList excludeList;
	LoadGuiParmExcludeList(excludeList);

	if(args.Argc() == 3) {
		strCount += LocalizeMap(args.Argv(2), strTable, listHash, excludeList, write);
	} else {
		idStrList files;
		GetFileList("z:/d3xp/d3xp/maps/game", "*.map", files);
		for ( int i = 0; i < files.Num(); i++ ) {
			idStr file =  fileSystem->OSPathToRelativePath(files[i]);
			strCount += LocalizeMap(file, strTable, listHash, excludeList, write);		
		}
	}

	if(count) {
		common->Printf("Localize String Count: %d\n", strCount);
	}

	common->SetRefreshOnPrint( false );

	if(dictUpdate) {
		strTable.Save( filename );
	}
}

/*
=================
LocalizeGuis_f
=================
*/
void Com_LocalizeGuis_f( const idCmdArgs &args ) {

	if ( args.Argc() != 2 ) {
		common->Printf( "Usage: localizeGuis <all | gui>\n" );
		return;
	}

	idLangDict strTable;

	idStr filename = va("strings/english%.3i.lang", com_product_lang_ext.GetInteger());
	if(strTable.Load( filename ) == false) {
		//This is a new file so set the base index
		strTable.SetBaseID(com_product_lang_ext.GetInteger()*100000);
	}

	idFileList *files;
	if ( idStr::Icmp( args.Argv(1), "all" ) == 0 ) {
		idStr game = cvarSystem->GetCVarString( "fs_game" );
		if(game.Length()) {
			files = fileSystem->ListFilesTree( "guis", "*.gui", true, game );
		} else {
			files = fileSystem->ListFilesTree( "guis", "*.gui", true );
		}
		for ( int i = 0; i < files->GetNumFiles(); i++ ) {
			commonLocal.LocalizeGui( files->GetFile( i ), strTable );
		}
		fileSystem->FreeFileList( files );

		if(game.Length()) {
			files = fileSystem->ListFilesTree( "guis", "*.pd", true, game );
		} else {
			files = fileSystem->ListFilesTree( "guis", "*.pd", true, "d3xp" );
		}
		
		for ( int i = 0; i < files->GetNumFiles(); i++ ) {
			commonLocal.LocalizeGui( files->GetFile( i ), strTable );
		}
		fileSystem->FreeFileList( files );

	} else {
		commonLocal.LocalizeGui( args.Argv(1), strTable );
	}
	strTable.Save( filename );
}

void Com_LocalizeGuiParmsTest_f( const idCmdArgs &args ) {

	common->SetRefreshOnPrint( true );

	idFile *localizeFile = fileSystem->OpenFileWrite( "gui_parm_localize.csv" ); 
	idFile *noLocalizeFile = fileSystem->OpenFileWrite( "gui_parm_nolocalize.csv" ); 

	idStrList excludeList;
	LoadGuiParmExcludeList(excludeList);

	idStrList files;
	GetFileList("z:/d3xp/d3xp/maps/game", "*.map", files);

	for ( int i = 0; i < files.Num(); i++ ) {
		
		common->Printf("Testing Map '%s'\n", files[i].c_str());
		idMapFile map;

		idStr file =  fileSystem->OSPathToRelativePath(files[i]);
		if ( map.Parse(file, false, false ) ) {
			int count = map.GetNumEntities();
			for ( int j = 0; j < count; j++ ) {
				idMapEntity *ent = map.GetEntity( j );
				if ( ent ) {
					const idKeyValue* kv = ent->epairs.MatchPrefix("gui_parm");
					while( kv ) {
						if(TestGuiParm(kv->GetKey(), kv->GetValue(), excludeList)) {
							idStr out = va("%s,%s,%s\r\n", kv->GetValue().c_str(), kv->GetKey().c_str(), file.c_str());
							localizeFile->Write( out.c_str(), out.Length() );
						} else {
							idStr out = va("%s,%s,%s\r\n", kv->GetValue().c_str(), kv->GetKey().c_str(), file.c_str());
							noLocalizeFile->Write( out.c_str(), out.Length() );
						}
						kv = ent->epairs.MatchPrefix( "gui_parm", kv );
					}
				}
			}
		}
	}
	
	fileSystem->CloseFile( localizeFile );
	fileSystem->CloseFile( noLocalizeFile );

	common->SetRefreshOnPrint( false );
}


void Com_LocalizeMapsTest_f( const idCmdArgs &args ) {

	ListHash listHash;
	LoadMapLocalizeData(listHash);


	common->SetRefreshOnPrint( true );

	idFile *localizeFile = fileSystem->OpenFileWrite( "map_localize.csv" ); 
	
	idStrList files;
	GetFileList("z:/d3xp/d3xp/maps/game", "*.map", files);

	for ( int i = 0; i < files.Num(); i++ ) {

		common->Printf("Testing Map '%s'\n", files[i].c_str());
		idMapFile map;

		idStr file =  fileSystem->OSPathToRelativePath(files[i]);
		if ( map.Parse(file, false, false ) ) {
			int count = map.GetNumEntities();
			for ( int j = 0; j < count; j++ ) {
				idMapEntity *ent = map.GetEntity( j );
				if ( ent ) {
					
					//Temp code to get a list of all entity key value pairs
					/*idStr classname = ent->epairs.GetString("classname");
					if(classname == "worldspawn" || classname == "func_static" || classname == "light" || classname == "speaker" || classname.Left(8) == "trigger_") {
						continue;
					}
					for( int i = 0; i < ent->epairs.GetNumKeyVals(); i++) {
						const idKeyValue* kv = ent->epairs.GetKeyVal(i);
						idStr out = va("%s,%s,%s,%s\r\n", classname.c_str(), kv->GetKey().c_str(), kv->GetValue().c_str(), file.c_str());
						localizeFile->Write( out.c_str(), out.Length() );
					}*/

					idStr classname = ent->epairs.GetString("classname");
					
					//Hack: for info_location
					bool hasLocation = false;

					idStrList* list;
					listHash.Get(classname, &list);
					if(list) {

						for(int k = 0; k < list->Num(); k++) {

							idStr val = ent->epairs.GetString((*list)[k], "");
							
							if(classname == "info_location" && (*list)[k] == "location") {
								hasLocation = true;
							}

							if(val.Length() && TestMapVal(val)) {
								
								if(!hasLocation || (*list)[k] == "location") {
									idStr out = va("%s,%s,%s\r\n", val.c_str(), (*list)[k].c_str(), file.c_str());
									localizeFile->Write( out.c_str(), out.Length() );
								}
							}
						}
					}

					listHash.Get("all", &list);
					if(list) {
						for(int k = 0; k < list->Num(); k++) {
							idStr val = ent->epairs.GetString((*list)[k], "");
							if(val.Length() && TestMapVal(val)) {
								idStr out = va("%s,%s,%s\r\n", val.c_str(), (*list)[k].c_str(), file.c_str());
								localizeFile->Write( out.c_str(), out.Length() );
							}
						}
					}
				}
			}
		}
	}

	fileSystem->CloseFile( localizeFile );

	common->SetRefreshOnPrint( false );
}

/*
=================
Com_StartBuild_f
=================
*/
void Com_StartBuild_f( const idCmdArgs &args ) {
	//globalImages->StartBuild();
}

/*
=================
Com_FinishBuild_f
=================
*/
void Com_FinishBuild_f( const idCmdArgs &args ) {
	
}

/*
==============
Com_Help_f
==============
*/
void Com_Help_f( const idCmdArgs &args ) {
	common->Printf( "\nCommonly used commands:\n" );
	common->Printf( "  spawnServer      - start the server.\n" );
	common->Printf( "  disconnect       - shut down the server.\n" );
	common->Printf( "  listCmds         - list all console commands.\n" );
	common->Printf( "  listCVars        - list all console variables.\n" );
	common->Printf( "  kick             - kick a client by number.\n" );
	common->Printf( "  gameKick         - kick a client by name.\n" );
	common->Printf( "  serverNextMap    - immediately load next map.\n" );
	common->Printf( "  serverMapRestart - restart the current map.\n" );
	common->Printf( "  serverForceReady - force all players to ready status.\n" );
	common->Printf( "\nCommonly used variables:\n" );
	common->Printf( "  si_name          - server name (change requires a restart to see)\n" );
	common->Printf( "  si_gametype      - type of game.\n" );
	common->Printf( "  si_fragLimit     - max kills to win (or lives in Last Man Standing).\n" );
	common->Printf( "  si_timeLimit     - maximum time a game will last.\n" );
	common->Printf( "  si_warmup        - do pre-game warmup.\n" );
	common->Printf( "  si_pure          - pure server.\n" );
	common->Printf( "  g_mapCycle       - name of .scriptcfg file for cycling maps.\n" );
	common->Printf( "See mapcycle.scriptcfg for an example of a mapcyle script.\n\n" );
}

/*
=================
idCommonLocal::InitCommands
=================
*/
void idCommonLocal::InitCommands( void ) {
	LevelEditor_InitCommands();
	cmdSystem->AddCommand( "profileFrameWork", Com_ProfileFrameWork_f, CMD_FL_SYSTEM, "capture 1..60000 complete engine frames without per-frame logging into diagnostics/frame-work.csv or a named .csv; 0 stops early and writes the frames captured so far" );
	cmdSystem->AddCommand( "error", Com_Error_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "causes an error" );
	cmdSystem->AddCommand( "crash", Com_Crash_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "causes a crash" );
	cmdSystem->AddCommand( "freeze", Com_Freeze_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "freezes the game for a number of seconds" );
	cmdSystem->AddCommand( "quit", Com_Quit_f, CMD_FL_SYSTEM, "quits the game" );
	cmdSystem->AddCommand( "exit", Com_Quit_f, CMD_FL_SYSTEM, "exits the game" );
	cmdSystem->AddCommand( "writeConfig", Com_WriteConfig_f, CMD_FL_SYSTEM, "writes a config file" );
	cmdSystem->AddCommand( "reloadEngine", Com_ReloadEngine_f, CMD_FL_SYSTEM, "reloads the engine down to including the file system" );
	cmdSystem->AddCommand( "reloadGameModule", Com_ReloadGameModule_f, CMD_FL_SYSTEM, "reloads the active game module while preserving the render window" );
	cmdSystem->AddCommand( "setMachineSpec", Com_SetMachineSpec_f, CMD_FL_SYSTEM, "detects system capabilities and sets com_machineSpec to appropriate value" );
	cmdSystem->AddCommand( "execMachineSpec", Com_ExecMachineSpec_f, CMD_FL_SYSTEM, "execs the appropriate config files and sets cvars based on com_machineSpec" );
	cmdSystem->AddCommand( "applyPerformancePreset", Com_ApplyPerformancePreset_f, CMD_FL_SYSTEM, "applies the selected openQ4 performance preset", idCmdSystem::ArgCompletion_String<com_performancePresetArgs> );
	cmdSystem->AddCommand( "autoDetectPerformancePreset", Com_AutoDetectPerformancePreset_f, CMD_FL_SYSTEM, "detects and applies a conservative openQ4 performance preset" );
	cmdSystem->AddCommand( "performancePresetCheck", Session_PresetCheck_f, CMD_FL_SYSTEM, "reports the performance preset system version and the system check, opens or answers the check, or clears its record" );
	cmdSystem->AddCommand( "performancePresetSelfTest", Com_PerformancePresetSelfTest_f, CMD_FL_SYSTEM, "validates openQ4 performance preset commands and cvar mappings" );
	cmdSystem->AddCommand( "jobsStats", Com_JobsStats_f, CMD_FL_SYSTEM, "prints bounded job-service scheduling and timing counters" );
	cmdSystem->AddCommand( "jobsSelfTest", Com_JobsSelfTest_f, CMD_FL_SYSTEM, "validates job execution, dependencies, deterministic fallback, and metrics" );
	cmdSystem->AddCommand( "verifyFastMapParse", Com_VerifyFastMapParse_f, CMD_FL_SYSTEM, "verifies entity-only streaming-CRC .map parsing against full parsing across maps" );
	cmdSystem->AddCommand( "netIPv4SelfTest", Com_NetIPv4SelfTest_f, CMD_FL_SYSTEM, "validates IPv4 parsing and UDP loopback transport" );
	cmdSystem->AddCommand( "netIPv6SelfTest", Com_NetIPv6SelfTest_f, CMD_FL_SYSTEM, "validates IPv6 parsing and UDP loopback transport" );

	cmdSystem->AddCommand("dmap", Dmap_f, CMD_FL_TOOL, "compiles a map", idCmdSystem::ArgCompletion_MapName);
	// The AAS compiler ships with dmap rather than the optional editor tools, so
	// map authors can rebuild navigation without an ID_ALLOW_TOOLS build.
	cmdSystem->AddCommand( "runAAS", RunAAS_f, CMD_FL_TOOL, "compiles AAS files for a map", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "runAASDir", RunAASDir_f, CMD_FL_TOOL, "compiles AAS files for all maps in a folder", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "runReach", RunReach_f, CMD_FL_TOOL, "calculates reachability for an AAS file", idCmdSystem::ArgCompletion_MapName );
	cmdSystem->AddCommand( "runAASTactical", RunAASTactical_f, CMD_FL_TOOL, "calculates tactical features for an AAS file", idCmdSystem::ArgCompletion_MapName );
	// openQ4 MP-26: a Horde server compiles the monster navigation a multiplayer
	// map lacks while the map loads, where tool commands are refused
	cmdSystem->AddCommand( "aasEnsure", AASEnsure_f, CMD_FL_SYSTEM, "compiles the listed AAS types a map lacks into the save path", idCmdSystem::ArgCompletion_MapName );

#ifdef ID_ALLOW_TOOLS
	// compilers	
	cmdSystem->AddCommand( "renderbump", RenderBump_f, CMD_FL_TOOL, "renders a bump map", idCmdSystem::ArgCompletion_ModelName );
	cmdSystem->AddCommand( "renderbumpFlat", RenderBumpFlat_f, CMD_FL_TOOL, "renders a flat bump map", idCmdSystem::ArgCompletion_ModelName );	
	cmdSystem->AddCommand( "roq", RoQFileEncode_f, CMD_FL_TOOL, "encodes a roq file" );
#endif

#ifdef ID_ALLOW_TOOLS
	// editors
	cmdSystem->AddCommand( "editor", Com_Editor_f, CMD_FL_TOOL, "launches the level editor Radiant" );
	cmdSystem->AddCommand( "editLights", Com_EditLights_f, CMD_FL_TOOL, "launches the in-game Light Editor" );
	cmdSystem->AddCommand( "editSounds", Com_EditSounds_f, CMD_FL_TOOL, "launches the in-game Sound Editor" );
	cmdSystem->AddCommand( "editDecls", Com_EditDecls_f, CMD_FL_TOOL, "launches the in-game Declaration Editor" );
	cmdSystem->AddCommand( "editAFs", Com_EditAFs_f, CMD_FL_TOOL, "launches the in-game Articulated Figure Editor" );
	cmdSystem->AddCommand( "editParticles", Com_EditParticles_f, CMD_FL_TOOL, "launches the in-game Particle Editor" );
	cmdSystem->AddCommand( "editScripts", Com_EditScripts_f, CMD_FL_TOOL, "launches the in-game Script Editor" );
	cmdSystem->AddCommand( "editGUIs", Com_EditGUIs_f, CMD_FL_TOOL, "launches the GUI Editor" );
	cmdSystem->AddCommand( "editPDAs", Com_EditPDAs_f, CMD_FL_TOOL, "launches the in-game PDA Editor" );
	cmdSystem->AddCommand( "debugger", Com_ScriptDebugger_f, CMD_FL_TOOL, "launches the Script Debugger" );

	//BSM Nerve: Add support for the material editor
	cmdSystem->AddCommand( "materialEditor", Com_MaterialEditor_f, CMD_FL_TOOL, "launches the Material Editor" );
#endif

	cmdSystem->AddCommand( "printMemInfo", PrintMemInfo_f, CMD_FL_SYSTEM, "prints memory debugging data" );
	cmdSystem->AddCommand( "exportMD5R", Com_Export_MD5R_f, CMD_FL_SYSTEM, "exports the active world MD5RProc companion and all supported loaded MD5R models when support is available" );
	cmdSystem->AddCommand( "exportCmpMD5R", Com_Export_Cmp_MD5R_f, CMD_FL_SYSTEM, "exports the active world MD5RProc companion and all supported loaded MD5R models in compressed form when support is available" );

	// idLib commands
	cmdSystem->AddCommand( "memoryDump", Mem_Dump_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "creates a memory dump" );
	cmdSystem->AddCommand( "memoryDumpCompressed", Mem_DumpCompressed_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "creates a compressed memory dump" );
	cmdSystem->AddCommand( "showStringMemory", idStr::ShowMemoryUsage_f, CMD_FL_SYSTEM, "shows memory used by strings" );
	cmdSystem->AddCommand( "showDictMemory", idDict::ShowMemoryUsage_f, CMD_FL_SYSTEM, "shows memory used by dictionaries" );
	cmdSystem->AddCommand( "listDictKeys", idDict::ListKeys_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "lists all keys used by dictionaries" );
	cmdSystem->AddCommand( "listDictValues", idDict::ListValues_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "lists all values used by dictionaries" );
	cmdSystem->AddCommand( "testSIMD", idSIMD::Test_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "test SIMD code" );

	// localization
	cmdSystem->AddCommand( "localizeGuis", Com_LocalizeGuis_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "localize guis" );
	cmdSystem->AddCommand( "localizeMaps", Com_LocalizeMaps_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "localize maps" );
	cmdSystem->AddCommand( "reloadLanguage", Com_ReloadLanguage_f, CMD_FL_SYSTEM, "reload language dict" );
	cmdSystem->AddCommand( "writeAssetLog", Com_WriteAssetLog_f, CMD_FL_SYSTEM, "generates log file of all the assets loaded" );
	cmdSystem->AddCommand( "clearAssetLog", Com_ClearAssetLog_f, CMD_FL_SYSTEM, "clears log of all the assets loaded" );

	//D3XP Localization
	cmdSystem->AddCommand( "localizeGuiParmsTest", Com_LocalizeGuiParmsTest_f, CMD_FL_SYSTEM, "Create test files that show gui parms localized and ignored." );
	cmdSystem->AddCommand( "localizeMapsTest", Com_LocalizeMapsTest_f, CMD_FL_SYSTEM, "Create test files that shows which strings will be localized." );

	// build helpers
	cmdSystem->AddCommand( "startBuild", Com_StartBuild_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "prepares to make a build" );
	cmdSystem->AddCommand( "finishBuild", Com_FinishBuild_f, CMD_FL_SYSTEM|CMD_FL_CHEAT, "finishes the build process" );
	RenderDoc_RegisterCommands();

#ifdef ID_DEDICATED
	cmdSystem->AddCommand( "help", Com_Help_f, CMD_FL_SYSTEM, "shows help" );
#endif
}

/*
=================
Common_SettingsRecoveryFatal

A recovery that cannot finish stops every later start the same way. Name the
journal so a player can delete it: the configuration it guards keeps the last
saved settings (an unconfirmed choice never reaches it).
=================
*/
static void Common_SettingsRecoveryFatal( const char *stage, const std::string &reason ) {
	std::string journal, lock, pathError;
	if ( Common_SettingsPersistencePaths( journal, lock, pathError ) ) {
		common->FatalError( "Settings %s recovery failed: %s. Recovery data was retained. Delete %s to start with your last saved settings.",
			stage, reason.c_str(), journal.c_str() );
	}
	common->FatalError( "Settings %s recovery failed: %s. Recovery data was retained.", stage, reason.c_str() );
}

/*
=================
idCommonLocal::InitRenderSystem
=================
*/
void idCommonLocal::InitRenderSystem( void ) {
	if ( com_skipRenderer.GetBool() ) {
		return;
	}

	if ( UI_SettingsStartupActive() ) {
		std::string recoveryError;
		if ( !UI_SettingsInitializeDisplay( recoveryError ) ) {
			Common_SettingsRecoveryFatal( "display", recoveryError );
			return;
		}
	} else renderSystem->InitOpenGL();

	// imagetools is a static library, so the executable and the renderer module
	// each hold a private copy of the texture-compression capability block that
	// gates precompressed-DDS selection. The renderer publishes into its own
	// copy during context bring-up; mirror it into ours or engine-side image
	// loads (material types, the session, GUI widgets) silently reject every DDS
	// replacement and CPU-decode compressed data the GPU could take directly.
	if ( renderSystem->IsOpenGLRunning() ) {
		const glconfig_t &rendererConfig = renderSystem->GetGLConfig();
		imageToolsCompressionCaps_t compressionCaps;
		compressionCaps.textureCompressionAvailable = rendererConfig.textureCompressionAvailable;
		compressionCaps.bptcTextureCompressionAvailable = rendererConfig.bptcTextureCompressionAvailable;
		compressionCaps.etc2TextureCompressionAvailable = rendererConfig.etc2TextureCompressionAvailable;
		ImageTools_SetCompressionCaps( compressionCaps );
	}

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104343" ) );
}

/*
=================
idCommonLocal::PrintLoadingMessage
=================
*/
static int Common_CountVisibleSmallChars( const char *string ) {
	if ( !( string && *string ) ) {
		return 0;
	}

	// Characters, not bytes: the string is UTF-8, and one cell draws one
	// character whatever its encoded length.
	int count = 0;
	const unsigned char *s = reinterpret_cast<const unsigned char *>( string );
	while ( *s ) {
		const int colorEscapeLength = idStr::ColorEscapeLength( reinterpret_cast<const char *>( s ) );
		if ( colorEscapeLength > 0 ) {
			s += colorEscapeLength;
			continue;
		}
		unsigned int codePoint = 0;
		count++;
		s += Max( 1, LangDict_NextCodePoint( reinterpret_cast<const char *>( s ), UTF8_MAX_BYTES, codePoint ) );
	}
	return count;
}

/*
=================
Common_SmallCharCellForCodePoint

The splash text is drawn from the console's 'bigchars' sheet, whose 256 cells
are the active codepage rather than Latin-1 (see Con_ConsoleCellForCodePoint),
so a code point is mapped onto the cell that draws it. Punctuation the
codepage lacks folds to ASCII; anything else draws as a question mark rather
than a wrong letter.
=================
*/
static int Common_SmallCharCellForCodePoint( unsigned int codePoint ) {
	unsigned char cell = 0;
	if ( LangDict_ByteForCodePoint( codePoint, cell ) ) {
		return cell;
	}
	const char *fold = LangDict_AsciiFoldForCodePoint( codePoint );
	return ( fold != NULL && fold[0] != '\0' ) ? (unsigned char)fold[0] : '?';
}

static void Common_DrawScaledSmallString( float x, float y, float charWidth, float charHeight,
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

		// Localized splash text is UTF-8; read whole characters, or a
		// multi-byte letter would draw as two unrelated cells.
		unsigned int codePoint = 0;
		const int codePointBytes = Max( 1, LangDict_NextCodePoint( reinterpret_cast<const char *>( s ), UTF8_MAX_BYTES, codePoint ) );
		const int ch = Common_SmallCharCellForCodePoint( codePoint );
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
		s += codePointBytes;
	}

	renderSystem->SetColor( idVec4( 1.0f, 1.0f, 1.0f, 1.0f ) );
}

namespace {
thread_local bool initializationActive = false;
std::atomic<bool> initializationScreenActive{ false };
bool initializationDrawing = false;
idStr initializationMessage;
openq4::LoadingFramePacer initializationPacing;
int initializationFrames = 0;
double initializationLastFrame = 0, initializationMaxGap = 0, initializationDrawMsec = 0;
// Trace-only: where loading starves presentation, and what each frame costs.
double initializationStart = 0, initializationLastHook = 0, initializationMaxHookGap = 0, initializationSubmit = 0;
double InitializationMilliseconds() {
	return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct InitializationScope {
	InitializationScope() {
		initializationMessage.Clear();
		initializationPacing = {};
		initializationPacing.Configure( openQ4_GetDisplayRefreshHz(), openQ4_GetRequestedPresentationCap() );
		initializationPacing.Reset();
		initializationFrames = 0;
		initializationLastFrame = initializationMaxGap = initializationDrawMsec = 0;
		initializationStart = initializationLastHook = InitializationMilliseconds();
		initializationMaxHookGap = initializationSubmit = 0;
		initializationActive = true;
		initializationScreenActive.store( true, std::memory_order_release );
		Sys_GrabMouseCursor( false );
		LoadingPresentation_Begin( "init" );
	}
	void Finish() {
		if ( !initializationActive ) return;
		initializationActive = false;
		initializationScreenActive.store( false, std::memory_order_release );
		LoadingPresentation_End();
		initializationMessage.Clear();
		// The view stays: until the session presents a menu or a level, its
		// fallback loading screen draws the same view on, the animation
		// continuous, instead of building a new one in its first frame
		// (idSessionLocal::Draw ends it, as does the interface's shutdown).
		if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
			common->Printf( "INITIALIZATION_PRESENTATION frames=%d drawMsec=%.3f maxGapMsec=%.3f maxHookGapMsec=%.3f totalMsec=%.3f\n",
				initializationFrames, initializationDrawMsec, initializationMaxGap, initializationMaxHookGap,
				InitializationMilliseconds() - initializationStart );
		}
	}
	~InitializationScope() { Finish(); }
};
}

bool openQ4_IsInitializationActive( void ) {
	return initializationScreenActive.load( std::memory_order_acquire );
}

bool openQ4_UpdateInitialization( void ) {
	// Thread-local ownership is checked before touching shared renderer/UI state.
	if ( !initializationActive ) return false;
	if ( !initializationDrawing ) {
		const double now = InitializationMilliseconds(), gap = now - initializationLastHook;
		initializationLastHook = now;
		initializationMaxHookGap = Max( initializationMaxHookGap, gap );
		if ( gap > 50 && cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
			common->Printf( "INITIALIZATION_HOOK_GAP msec=%.1f\n", gap );
		}
#if defined( USE_SDL3 )
		// An engine reload shows its new window long before the frame loop
		// pumps again; a window that reads no messages for five seconds is
		// ghosted as Not Responding (white, in fullscreen).
		Sys_SDL_KeepWindowResponsive();
#endif
	}
	if ( initializationDrawing || initializationMessage.IsEmpty() ||
		!initializationPacing.Due( InitializationMilliseconds() ) ||
		!RetainedUI_CanUpdateInitialization() ) return true;
	commonLocal.PrintLoadingMessage( initializationMessage.c_str() );
	if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
		common->Printf( "INITIALIZATION_UPDATE frame=%d\n", initializationFrames );
	}
	return true;
}

void idCommonLocal::PrintLoadingMessage( const char *msg ) {
	if ( !( msg && *msg ) || !renderSystem || !renderSystem->IsOpenGLRunning() ) {
		return;
	}
	if ( initializationDrawing ) return;
	struct DrawingScope {
		double start = InitializationMilliseconds();
		DrawingScope() { initializationDrawing = true; }
		~DrawingScope() {
			initializationDrawing = false;
			if ( initializationActive ) {
				const double end = InitializationMilliseconds();
				initializationPacing.Presented( start, end );
				if ( initializationFrames++ ) initializationMaxGap = Max( initializationMaxGap, end - initializationLastFrame );
				initializationLastFrame = end;
				initializationDrawMsec += end - start;
				LoadingPresentation_Presented( start, end );
				if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) {
					common->Printf( "INITIALIZATION_FRAME at=%.1f build=%.2f present=%.2f\n", end - initializationStart,
						( initializationSubmit > start ? initializationSubmit : end ) - start,
						initializationSubmit > start ? end - initializationSubmit : 0.0 );
				}
			}
		}
	} drawingScope;
	if ( initializationActive && msg != initializationMessage.c_str() ) initializationMessage = msg;

	UI_SettingsRenderFrame settingsFrame;
	renderSystem->BeginFrame( renderSystem->GetScreenWidth(), renderSystem->GetScreenHeight() );
	if ( RetainedUI_DrawInitialization( msg ) ) {
		initializationSubmit = InitializationMilliseconds();
		settingsFrame.Submitting();
		renderSystem->EndFrame( NULL, NULL );
		Sys_DestroySplash(); // the game window now has a frame to show
		settingsFrame.Presented();
		RetainedUI_FrameSubmitted();
		UI_SettingsFrame( false );
		return;
	}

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
		const float uniformPhysicalScale = Min( viewportWidth / virtualWidth, viewportHeight / virtualHeight );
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
	renderSystem->SetColor( idVec4( 1.0f, 1.0f, 1.0f, 1.0f ) );
	renderSystem->DrawStretchPic( splashX, splashY, splashW, splashH, 0, 0, 1, 1, declManager->FindMaterial( "gfx/splashScreen" ) );

	const int charCount = Common_CountVisibleSmallChars( msg );
	const float charWidth = SMALLCHAR_WIDTH * textScaleX;
	const float charHeight = SMALLCHAR_HEIGHT * textScaleY;
	const float textWidth = charCount * charWidth;
	const float textX = correctedX + ( correctedW - textWidth ) * 0.5f;
	const float textY = correctedY + 410.0f * textScaleY;
	Common_DrawScaledSmallString( textX, textY, charWidth, charHeight, msg,
		idVec4( 0.94f, 0.62f, 0.05f, 1.0f ), true, declManager->FindMaterial( "fonts/english/bigchars", false ) );
	renderSystem->SetColor( idVec4( 1.0f, 1.0f, 1.0f, 1.0f ) );
	settingsFrame.Submitting();
	renderSystem->EndFrame( NULL, NULL );
	Sys_DestroySplash(); // the game window now has a frame to show
	settingsFrame.Presented();
	RetainedUI_FrameSubmitted();
	UI_SettingsFrame( false ); // Startup/loading may observe recovery, never perform device or file work.
}

/*
=================
idCommonLocal::InitSIMD
=================
*/
void idCommonLocal::InitSIMD( void ) {
	idSIMD::InitProcessor( "doom", com_forceGenericSIMD.GetBool() );
	com_forceGenericSIMD.ClearModified();
}

/*
=================
Common_PresentationStallProbe

com_presentationStallProbe: a development stand-in for a hitch, such as a slow
read or a driver stall. Once a second one frame sleeps this many milliseconds,
so the catch-up that follows, and what is drawn across it, can be measured
without waiting for a real hitch.
=================
*/
static void Common_PresentationStallProbe( void ) {
	static int lastStallMsec = 0;
	const int stallMsec = com_presentationStallProbe.GetInteger();
	if ( stallMsec <= 0 ) {
		return;
	}
	const int now = Sys_Milliseconds();
	if ( now - lastStallMsec < 1000 ) {
		return;
	}
	lastStallMsec = now;
	Sys_Sleep( stallMsec );
}

static openq4::FrameWorkProfile commonFrameWorkProfile;
static idStr commonFrameWorkTracePath( "diagnostics/frame-work.csv" );

static double Common_FrameWorkNow() {
	return Common_GetPresentationClockNow() * 1000.0 / Common_GetPresentationClockUnitsPerSecond();
}

// A trace path given on the console must stay below the save path: relative,
// no parent references, no drive, .csv extension.
static bool Common_FrameWorkTracePathOk( const char *path ) {
	idStr candidate( path );
	if ( candidate.Length() < 5 || candidate[0] == '/' || candidate[0] == '\\' ) {
		return false;
	}
	if ( candidate.Find( ".." ) != -1 || candidate.Find( ':' ) != -1 ) {
		return false;
	}
	return idStr::Icmp( candidate.Right( 4 ), ".csv" ) == 0;
}

static void Common_WriteFrameWorkTrace() {
	const auto& samples=commonFrameWorkProfile.Samples();
	static const char* names[]{"gap","wait","events","configuration","commands","session","draw","tail"};
	idFile* file=fileSystem->OpenFileWrite(commonFrameWorkTracePath.c_str());
	if (file) {
		// startMs: Wait-phase start on the presentation clock (QueryPerformanceCounter
		// ticks in milliseconds on Windows), for tools/debug/cpu_sampler.py frames.
		file->Printf("frame,totalMs,gapMs,waitMs,eventsMs,configurationMs,commandsMs,sessionMs,drawMs,tailMs,startMs\n");
		for (const auto& sample:samples) {
			file->Printf("%d,%.6f",sample.frame,sample.Total());
			for (double value:sample.milliseconds) file->Printf(",%.6f",value);
			file->Printf(",%.6f\n",sample.startMs);
		}
		fileSystem->CloseFile(file);
	}
	std::vector<double> values; values.reserve(samples.size());
	for (int phase=-1; phase<static_cast<int>(openq4::FrameWorkPhase::Count); ++phase) {
		values.clear(); double total=0;
		for (const auto& sample:samples) {
			const double value=phase<0 ? sample.Total() : sample.milliseconds[phase];
			values.push_back(value); total+=value;
		}
		if (values.empty()) break;
		std::sort(values.begin(),values.end());
		common->Printf("Frame work phase=%s samples=%u mean_ms=%.6f p95_ms=%.6f p99_ms=%.6f max_ms=%.6f\n",
			phase<0 ? "total" : names[phase],static_cast<unsigned>(values.size()),total/values.size(),
			values[static_cast<size_t>(ceil(values.size()*.95))-1],values[static_cast<size_t>(ceil(values.size()*.99))-1],values.back());
	}
	common->Printf("Frame work trace: %s\n",file ? commonFrameWorkTracePath.c_str() : "file write unavailable");
}

static void Com_ProfileFrameWork_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 || args.Argc() > 3 ) {
		common->Printf( "usage: profileFrameWork <1..60000> [relative csv path below the save path]\n       profileFrameWork 0   (stop early and write the frames captured so far)\n" );
		return;
	}
	const int frames = atoi( args.Argv( 1 ) );
	if ( frames == 0 ) {
		if ( commonFrameWorkProfile.Stop() ) {
			Common_WriteFrameWorkTrace();
		} else {
			common->Printf( "Frame work profile: nothing captured\n" );
		}
		return;
	}
	if ( args.Argc() == 3 && !Common_FrameWorkTracePathOk( args.Argv( 2 ) ) ) {
		common->Printf( "profileFrameWork: the trace path must be a relative .csv path below the save path\n" );
		return;
	}
	if ( !commonFrameWorkProfile.Reset( frames ) ) {
		common->Printf( "usage: profileFrameWork <1..60000> [relative csv path below the save path]\n" );
		return;
	}
	commonFrameWorkTracePath = args.Argc() == 3 ? args.Argv( 2 ) : "diagnostics/frame-work.csv";
	common->Printf( "Frame work profile: requested %d complete frames -> %s\n", frames, commonFrameWorkTracePath.c_str() );
}

static void Common_MarkFrameWork(openq4::FrameWorkPhase phase) {
	if (commonFrameWorkProfile.Active()) commonFrameWorkProfile.Mark(phase,Common_FrameWorkNow());
}

static void Common_EndFrameWork(int frame) {
	if (!commonFrameWorkProfile.Active() || !commonFrameWorkProfile.End(frame,Common_FrameWorkNow())) return;
	Common_WriteFrameWorkTrace();
}

void idCommonLocal::Frame( void ) {
	try {
		Common_FlushOffMainThreadPrints();
		if (commonFrameWorkProfile.Active()) commonFrameWorkProfile.Begin(Common_FrameWorkNow());
		openQ4_BeginPresentationFrame();
		Common_PresentationStallProbe();
		Common_MarkFrameWork(openq4::FrameWorkPhase::Wait);

		// pump all the events
		Sys_GenerateEvents();
		Common_MarkFrameWork(openq4::FrameWorkPhase::Events);

		// Settings cleanup/confirmation is independent of GUI/input ownership and
		// SP pause. Finish it before deciding which values may reach disk.
		UI_SettingsFrame();
		// write config file if anything changed (after a failed write, every few seconds)
		if ( Common_ConfigWriteDue() ) {
			WriteConfiguration();
			Common_ConfigWriteFinished();
		}

		// change SIMD implementation if required
		if ( com_forceGenericSIMD.IsModified() ) {
			InitSIMD();
		}
		Common_MarkFrameWork(openq4::FrameWorkPhase::Configuration);

		eventLoop->RunEventLoop();

		com_frameTime = GetUserCmdTime( com_ticNumber );
		LevelEditor_Frame();

		idAsyncNetwork::RunFrame();

#ifndef ID_DEDICATED
		// Drive Arena presentation transitions from the common frame path: while
		// its listen server is active, idSessionLocal::Frame is intentionally not
		// called by the ordinary multiplayer branch below.
		arenaCampaign.Frame();
		// Report a finished update check or install once the title is idle.
		Updater_Frame();
#endif
		Common_MarkFrameWork(openq4::FrameWorkPhase::Commands);

	if ( idAsyncNetwork::IsActive() ) {
		if ( idAsyncNetwork::serverDedicated.GetInteger() != 1 ) {
			// Keep netplay flow the same as stock, but ensure audio mixes each frame.
			soundSystem->Render();
			session->GuiFrameEvents();
			openQ4_RecordMultiplayerFramePacing();
			Common_MarkFrameWork(openq4::FrameWorkPhase::Session);
			session->UpdateScreen( false );
		} else {
			Common_MarkFrameWork(openq4::FrameWorkPhase::Session);
		}
	} else {
			session->Frame();
			Common_MarkFrameWork(openq4::FrameWorkPhase::Session);

			// normal, in-sequence screen update
			session->UpdateScreen( false );
		}
		Common_MarkFrameWork(openq4::FrameWorkPhase::Draw);

		// report timing information
		if ( com_speeds.GetBool() ) {
			static int	lastTime;
			int		nowTime = Sys_Milliseconds();
			int		com_frameMsec = nowTime - lastTime;
			lastTime = nowTime;
			Printf( "frame:%i all:%3i gfr:%3i rf:%3i bk:%3i\n", com_frameNumber, com_frameMsec, time_gameFrame, time_frontend, time_backend );
			time_gameFrame = 0;
			time_gameDraw = 0;
		}	

		com_frameNumber++;

		// set idLib frame number for frame based memory dumps
		idLib::frameNumber = com_frameNumber;
		Common_EndFrameWork(com_frameNumber-1);

		// the FPU stack better be empty at this point or some bad code or compiler bug left values on the stack
		//if ( !Sys_FPU_StackIsEmpty() ) {
		//	Printf( Sys_FPU_GetState() );
		//	FatalError( "idCommon::Frame: the FPU stack is not empty at the end of the frame\n" );
		//}
	}

	catch( idException & ) {
		commonFrameWorkProfile.Abort();
		return;			// an ERP_DROP was thrown
	}
}

/*
=================
idCommonLocal::GUIFrame
=================
*/
void idCommonLocal::GUIFrame( bool execCmd, bool network ) {
	Common_FlushOffMainThreadPrints();
	openQ4_BeginPresentationFrame();
	Sys_GenerateEvents();
	UI_SettingsFrame( false ); // Poll only: loading callbacks must never restart recursively.
	eventLoop->RunEventLoop( execCmd );	// and execute any commands
	com_frameTime = GetUserCmdTime( com_ticNumber );
	if ( network ) {
		idAsyncNetwork::RunFrame();
	}
	session->Frame();
	session->UpdateScreen( false );	
}

/*
=================
idCommonLocal::SingleAsyncTic

The system will asyncronously call this function 60 times a second to
handle the time-critical functions that we don't want limited to
the frame rate:

sound mixing
user input generation (conditioned by com_asyncInput)
packet server operation
packet client operation

We are not using thread safe libraries, so any functionality put here must
be VERY VERY careful about what it calls.
=================
*/

typedef struct {
	int				milliseconds;			// should always be incremeting by 60hz
	int				deltaMsec;				// should always be one exact 60 Hz tic
	int				timeConsumed;			// msec spent in Com_AsyncThread()
	int				clientPacketsReceived;
	int				serverPacketsReceived;
	int				mostRecentServerPacketSequence;
} asyncStats_t;

static const int MAX_ASYNC_STATS = 1024;
asyncStats_t	com_asyncStats[MAX_ASYNC_STATS];		// indexed by com_ticNumber
int prevAsyncMsec;
double	lastTicMsec;
bool	lastTicMsecValid;

void openQ4_GetAsyncTimingStats( openq4AsyncTimingStats_t &stats, int maxSamples ) {
	memset( &stats, 0, sizeof( stats ) );

	if ( maxSamples <= 0 ) {
		return;
	}

	Sys_EnterCriticalSection();

	const int latestTic = com_ticNumber - 1;
	if ( latestTic < 0 ) {
		Sys_LeaveCriticalSection();
		return;
	}

	const int maxAvailableSamples = Min( latestTic + 1, MAX_ASYNC_STATS );
	const int requestedSamples = Min( maxSamples, maxAvailableSamples );
	if ( requestedSamples <= 0 ) {
		Sys_LeaveCriticalSection();
		return;
	}

	const float targetDeltaMsec = 1000.0f / static_cast<float>( USERCMD_HZ );
	float deltaSum = 0.0f;
	float timeConsumedSum = 0.0f;
	float jitterSum = 0.0f;

	for ( int i = 0; i < requestedSamples; ++i ) {
		const asyncStats_t &sample = com_asyncStats[( latestTic - i ) & ( MAX_ASYNC_STATS - 1 )];
		if ( sample.milliseconds <= 0 ) {
			break;
		}

		if ( stats.sampleCount == 0 ) {
			stats.lastDeltaMsec = sample.deltaMsec;
			stats.minDeltaMsec = sample.deltaMsec;
			stats.maxDeltaMsec = sample.deltaMsec;
		} else {
			stats.minDeltaMsec = Min( stats.minDeltaMsec, sample.deltaMsec );
			stats.maxDeltaMsec = Max( stats.maxDeltaMsec, sample.deltaMsec );
		}

		++stats.sampleCount;
		deltaSum += static_cast<float>( sample.deltaMsec );
		timeConsumedSum += static_cast<float>( sample.timeConsumed );
		jitterSum += idMath::Fabs( static_cast<float>( sample.deltaMsec ) - targetDeltaMsec );
	}

	Sys_LeaveCriticalSection();

	if ( stats.sampleCount <= 0 ) {
		return;
	}

	stats.valid = true;
	stats.avgDeltaMsec = deltaSum / static_cast<float>( stats.sampleCount );
	stats.avgHz = stats.avgDeltaMsec > 0.0f ? 1000.0f / stats.avgDeltaMsec : 0.0f;
	stats.avgTimeConsumedMsec = timeConsumedSum / static_cast<float>( stats.sampleCount );
	stats.avgJitterMsec = jitterSum / static_cast<float>( stats.sampleCount );
}

// The async thread must not search the global CVar registry while a game DLL is
// registering its static CVars. Module swaps grow that registry on the main
// thread and can invalidate an in-flight FindInternal traversal. Publish the
// only bit of module state needed by the timer after game->Init() completes.
// (declared before idCommonLocal::RemountCampaign, which also clears it)

static bool openQ4_ShouldUseSmoothSingleplayerSlowTime( float effectiveTimeScale ) {
	if ( !openQ4_singleplayerGameModuleReady.load( std::memory_order_acquire ) ||
		 idAsyncNetwork::IsActive() ) {
		return false;
	}

	return effectiveTimeScale < 0.999f;
}

void idCommonLocal::SingleAsyncTic( void ) {
	// main thread code can prevent this from happening while modifying
	// critical data structures
	Sys_EnterCriticalSection();

	asyncStats_t *stat = &com_asyncStats[com_ticNumber & (MAX_ASYNC_STATS-1)];
	memset( stat, 0, sizeof( *stat ) );
	stat->milliseconds = Sys_Milliseconds();
	stat->deltaMsec = stat->milliseconds - com_asyncStats[(com_ticNumber - 1) & (MAX_ASYNC_STATS-1)].milliseconds;

	if ( usercmdGen && com_asyncInput.GetBool() ) {
		usercmdGen->UsercmdInterrupt();
	}
// jmarshall
	//switch ( com_asyncSound.GetInteger() ) {
	//	case 1:
	//		soundSystem->AsyncUpdate( stat->milliseconds );
	//		break;
	//	case 3:
	//		soundSystem->AsyncUpdateWrite( stat->milliseconds );
	//		break;
	//}
// jmarshall end

	// we update com_ticNumber after all the background tasks
	// have completed their work for this tic
	com_ticNumber++;

	stat->timeConsumed = Sys_Milliseconds() - stat->milliseconds;

	Sys_LeaveCriticalSection();
}

/*
=================
idCommonLocal::Async
=================
*/
void idCommonLocal::Async( void ) {
	if ( com_shuttingDown ) {
		return;
	}

	int	msec = Sys_Milliseconds();
	if ( !lastTicMsecValid ) {
		lastTicMsec = static_cast<double>( msec ) - GetUserCmdMsecFloat();
		lastTicMsecValid = true;
	}

	if ( !com_preciseTic.GetBool() ) {
		// just run a single tic, even if the exact msec isn't precise
		SingleAsyncTic();
		return;
	}

	double ticMsec = GetUserCmdMsecFloat();

	// Accelerated time produces more tics. Slow time keeps the normal tic cadence
	// and lets the single-player game advance simulation by a smaller delta.
	float timescale = com_timescale.GetFloat() * openQ4_gameTimeScale.load( std::memory_order_acquire );
	const bool smoothSlowTime = openQ4_ShouldUseSmoothSingleplayerSlowTime( timescale );
	if ( !smoothSlowTime && timescale != 1.0f ) {
		ticMsec /= timescale;
		if ( ticMsec < 1.0 ) {
			ticMsec = 1.0;
		}
	}

	// don't skip too many
#if defined( __ANDROID__ )
	// Android may freeze the entire process between timer wakes. Bound every
	// timescale to ten current tics, including the first call after foreground,
	// rather than replaying minutes of accelerated input in the async worker.
	const bool boundCatchup = true;
	const double clampedCatchupMsec = 10.0 * ticMsec;
#else
	const bool boundCatchup = smoothSlowTime || timescale == 1.0f;
	const double clampedCatchupMsec = 10.0 * GetUserCmdMsecFloat();
#endif
	// openQ4: Sys_Milliseconds is an int and wraps to a large negative number
	// after 24.86 days of uptime. The last tic used to be an int as well and
	// wrapped with it; as a double it stays up near 2^31, every test below is
	// then false for the next 49.7 days, and no tic runs - a server that has
	// been up that long stops dead. The clock never goes backwards otherwise,
	// so a step back is the wrap: carry on from the new reading.
	if ( static_cast<double>( msec ) < lastTicMsec - clampedCatchupMsec ) {
		lastTicMsec = static_cast<double>( msec ) - ticMsec;
	}

	if ( boundCatchup && lastTicMsec + clampedCatchupMsec < static_cast<double>( msec ) ) {
		lastTicMsec = static_cast<double>( msec ) - clampedCatchupMsec;
	}

	while ( lastTicMsec + ticMsec <= static_cast<double>( msec ) ) {
		SingleAsyncTic();
		lastTicMsec += ticMsec;
	}
}

/*
=================
openQ4_GetAsyncThreadSleepMsec

The Linux async thread used to poll every millisecond so Async() could hit the
60 Hz grid. Almost all of those wakes found nothing due. Sleep until just
before the next tic instead. The last millisecond stays a short poll so the
tic is not a whole scheduler quantum late, and com_preciseTic 0 keeps the
historical 1 ms poll (one tic per wake).
=================
*/
int openQ4_GetAsyncThreadSleepMsec( void ) {
	if ( common == NULL || !lastTicMsecValid || !com_preciseTic.GetBool() ) {
		return 1;
	}

	// Same interval Async() will use for the next tic, including timescale.
	double ticMsec = common->GetUserCmdMsecFloat();
	const float timescale = com_timescale.GetFloat() * openQ4_gameTimeScale.load( std::memory_order_acquire );
	if ( !openQ4_ShouldUseSmoothSingleplayerSlowTime( timescale ) && timescale != 1.0f ) {
		ticMsec /= timescale;
		if ( ticMsec < 1.0 ) {
			ticMsec = 1.0;
		}
	}

	const double remaining = ( lastTicMsec + ticMsec ) - static_cast<double>( Sys_Milliseconds() );
	if ( remaining <= 2.0 ) {
		return 1;
	}

	// Cap the wait so a wrapped Sys_Milliseconds() cannot park the thread
	// until Async() notices and pulls lastTicMsec forward.
	int sleepMsec = static_cast<int>( remaining ) - 1;
	if ( sleepMsec > 50 ) {
		sleepMsec = 50;
	}
	if ( sleepMsec < 1 ) {
		sleepMsec = 1;
	}
	return sleepMsec;
}

// Mirror of the multiplayer rows in the GameLibs descriptor table
// (src/game/mp/GameTypes.cpp), including whether each row is selectable. The
// engine has to choose a game module before any module is loaded, so it cannot
// ask the game for its own table; tools/tests/game_type_module_selection.py
// cross-checks the two tables.
//
// This is an allowlist on purpose. "anything that is not singleplayer is
// multiplayer" meant a typo, a stale config or a mod-specific value booted
// game_mp and then forced a full renderer-tearing module swap on the first
// New Game.
struct openQ4GameTypeRoute_t {
	const char *name;
	bool selectable;
};

static const openQ4GameTypeRoute_t openQ4_multiplayerGameTypes[] = {
	{ "DM", true },
	{ "Tourney", true },
	{ "Team DM", true },
	{ "CTF", true },
	{ "One Flag CTF", true },
	{ "Arena CTF", true },
	{ "Arena One Flag CTF", true },
	{ "DeadZone", true },
	{ "Duel", true },
	{ "Clan Arena", true },
	{ "Freeze Tag", true },
	{ "Red Rover", true },
	// Reserved multiplayer wire tokens still route to game_mp so its validated
	// descriptor table remains append-only. They are normalized to DM before
	// game_mp registers its public si_gameType value list.
	{ "Overload", false },
	{ "Harvester", false },
	{ "Domination", false },
	{ "Attack Defend", false },
	// openQ4 MP-26
	{ "Horde", true },
	{ NULL, false }
};

static const char *openQ4_CanonicalMultiplayerGameType( const char *gameType, const bool selectableOnly ) {
	if ( gameType == NULL || gameType[0] == '\0' ) {
		return NULL;
	}
	for ( int i = 0; openQ4_multiplayerGameTypes[i].name != NULL; i++ ) {
		const openQ4GameTypeRoute_t &route = openQ4_multiplayerGameTypes[i];
		if ( idStr::Icmp( gameType, route.name ) == 0 && ( !selectableOnly || route.selectable ) ) {
			return route.name;
		}
	}
	return NULL;
}

#ifndef ID_DEDICATED
static bool openQ4_IsMultiplayerGameType( const char *gameType ) {
	return openQ4_CanonicalMultiplayerGameType( gameType, false ) != NULL;
}
#endif

static void openQ4_NormalizeGameTypeForModule( const char *moduleName ) {
	if ( idStr::Icmp( moduleName, "game_mp" ) != 0 ) {
		return;
	}

	const char *currentGameType = cvarSystem->GetCVarString( "si_gameType" );
	const char *canonicalGameType = openQ4_CanonicalMultiplayerGameType( currentGameType, true );
	if ( canonicalGameType != NULL ) {
		if ( idStr::Cmp( currentGameType, canonicalGameType ) != 0 ) {
			// CVar values use a case-insensitive early-out, so a direct "dm" ->
			// "DM" write is ignored. Cross a different valid value to make the
			// canonical spelling observable before declarations are rebuilt.
			cvarSystem->SetCVarString( "si_gameType", "singleplayer" );
			cvarSystem->SetCVarString( "si_gameType", canonicalGameType );
		}
		return;
	}

	// game_mp cannot initialize against an unsupported or single-player mode.
	// This covers joins, listen servers, and dedicated startup alike.
	common->Printf( "Selected game_mp with unsupported si_gameType '%s'; using DM for multiplayer module initialization.\n", currentGameType );
	cvarSystem->SetCVarString( "si_gameType", "DM" );
}

static bool openQ4_IsValidGameModuleName( const char *moduleName ) {
	return moduleName
		&& ( idStr::Icmp( moduleName, "game_sp" ) == 0 || idStr::Icmp( moduleName, "game_mp" ) == 0 );
}

static const char *openQ4_SelectGameModuleBaseName( void ) {
	const char *nextModule = cvarSystem->GetCVarString( "com_nextGameModule" );
	if ( openQ4_IsValidGameModuleName( nextModule ) ) {
		return idStr::Icmp( nextModule, "game_mp" ) == 0 ? "game_mp" : "game_sp";
	}

	const char *gameType = cvarSystem->GetCVarString( "si_gameType" );
#ifdef ID_DEDICATED
	// A dedicated server has no single-player mode at all (StartNewGame refuses
	// there), so keep the historical "anything but singleplayer" reading rather
	// than sending an unrecognised gametype to the single-player module.
	return ( gameType != NULL && idStr::Icmp( gameType, "singleplayer" ) == 0 ) ? "game_sp" : "game_mp";
#else
	return openQ4_IsMultiplayerGameType( gameType ) ? "game_mp" : "game_sp";
#endif
}

#if defined( _M_X64 ) || defined( __x86_64__ )
	#define OPENQ4_MODULE_ARCH_TAG "x64"
#elif defined( _M_IX86 ) || defined( __i386__ )
	#define OPENQ4_MODULE_ARCH_TAG "x86"
#elif defined( _M_ARM64 ) || defined( __aarch64__ )
	#define OPENQ4_MODULE_ARCH_TAG "arm64"
#else
	#define OPENQ4_MODULE_ARCH_TAG "unknown"
#endif
// One library (game_<arch>) serves both logical modules; game_sp and game_mp
// name the mode it is loaded for (CORE-07).
static void openQ4_BuildGameModuleBinaryNameForArch( const char *archTag, char outName[ MAX_OSPATH ] ) {
	idStr::snPrintf( outName, MAX_OSPATH, "game_%s", archTag );
}

static void openQ4_BuildGameModuleBinaryName( char outName[ MAX_OSPATH ] ) {
	openQ4_BuildGameModuleBinaryNameForArch( OPENQ4_MODULE_ARCH_TAG, outName );
}

static gameModuleMode_t openQ4_GameModuleMode( const char *moduleName ) {
	return ( moduleName != NULL && idStr::Icmp( moduleName, "game_mp" ) == 0 ) ? GAME_MODULE_MULTIPLAYER : GAME_MODULE_SINGLEPLAYER;
}

static void openQ4_DisableBSEWithWarning( const char *reason, bool showDialog = true ) {
	static bool warnedConsole = false;
	if ( !warnedConsole ) {
		warnedConsole = true;
		common->Warning( "BSE unavailable (%s). Effects will be disabled.", reason ? reason : "unknown reason" );
	}

#if defined( _WIN32 ) && !defined( ID_DEDICATED )
	static bool warnedDialog = false;
	if ( showDialog && !warnedDialog ) {
		warnedDialog = true;

		char message[1024];
		idStr::snPrintf(
			message,
			sizeof( message ),
			"BSE initialization failed.\n\nReason: %s\n\nEffects will be disabled.",
			reason ? reason : "unknown reason"
		);
		::MessageBoxA( NULL, message, "openQ4 Warning", MB_OK | MB_ICONWARNING | MB_SYSTEMMODAL );
	}
#endif

	::declEffectEdit = NULL;
	::bseAllocDeclEffect = openQ4_AllocIntegratedBSEDeclEffect;
	::bse = &bseDisabledLocal;
}

/*
=================
idCommonLocal::AttachBSE
=================
*/
void idCommonLocal::AttachBSE( void ) {
#ifdef __DOOM_DLL__
	::bse = &bseDisabledLocal;
	::declEffectEdit = NULL;
	::bseAllocDeclEffect = openQ4_AllocIntegratedBSEDeclEffect;

#if !defined( ID_DEDICATED )
	common->DPrintf( "Attaching integrated BSE.\n" );
	::bse = openQ4_GetIntegratedBSEManager();
	::declEffectEdit = openQ4_GetIntegratedBSEDeclEffectEdit();
#else
	common->DPrintf( "Attaching integrated BSE decl allocator with disabled runtime manager.\n" );
#endif
#endif
}

/*
=================
idCommonLocal::DetachBSE
=================
*/
void idCommonLocal::DetachBSE( void ) {
#ifdef __DOOM_DLL__
	::bse = &bseDisabledLocal;
	::declEffectEdit = NULL;
	::bseAllocDeclEffect = NULL;
#endif
}

static volatile sig_atomic_t com_lastGameModuleLoadPhase = GAME_MODULE_PHASE_IDLE;

static gameModuleLoadPhase_t Com_NormalizeGameModuleLoadPhase( sig_atomic_t phase ) {
	if ( phase < GAME_MODULE_PHASE_IDLE || phase >= GAME_MODULE_PHASE_COUNT ) {
		return GAME_MODULE_PHASE_IDLE;
	}
	return static_cast<gameModuleLoadPhase_t>( phase );
}

const char *Com_GameModuleLoadPhaseName( gameModuleLoadPhase_t phase ) {
	switch ( phase ) {
	case GAME_MODULE_PHASE_IDLE:
		return "idle";
	case GAME_MODULE_PHASE_LOCATE:
		return "locating game module binary";
	case GAME_MODULE_PHASE_BINARY_LOAD:
		return "loading game module binary (static initializers)";
	case GAME_MODULE_PHASE_RESOLVE_ENTRY_POINT:
		return "resolving GetGameAPI";
	case GAME_MODULE_PHASE_CALL_GET_GAME_API:
		return "calling GetGameAPI";
	case GAME_MODULE_PHASE_VERIFY_API_VERSION:
		return "verifying game API version";
	case GAME_MODULE_PHASE_GAME_INIT:
		return "game->Init()";
	case GAME_MODULE_PHASE_READY:
		return "game module ready";
	case GAME_MODULE_PHASE_GAME_SHUTDOWN:
		return "game->Shutdown()";
	case GAME_MODULE_PHASE_GAME_FINALIZE:
		return "game->ShutdownAfterDecls()";
	case GAME_MODULE_PHASE_BINARY_UNLOAD:
		return "unloading game module binary";
	default:
		return "unknown game module phase";
	}
}

void Com_SetGameModuleLoadPhase( gameModuleLoadPhase_t phase ) {
	com_lastGameModuleLoadPhase = static_cast<sig_atomic_t>( Com_NormalizeGameModuleLoadPhase( phase ) );
}

void Com_RecordGameModuleLoadPhase( gameModuleLoadPhase_t phase ) {
	Com_SetGameModuleLoadPhase( phase );
	if ( common != NULL ) {
		common->Printf( "game module phase: %s\n", Com_GameModuleLoadPhaseName( phase ) );
	}
}

gameModuleLoadPhase_t Com_GetGameModuleLoadPhase( void ) {
	return Com_NormalizeGameModuleLoadPhase( com_lastGameModuleLoadPhase );
}

const char *Com_GameModuleLoadPhaseSignalName( void ) {
	return Com_GameModuleLoadPhaseName( Com_NormalizeGameModuleLoadPhase( com_lastGameModuleLoadPhase ) );
}

/*
=================
Com_UnloadGameModuleBinary

Every game module unload goes through here. GetGameAPI registers the module's
static cvars, which points the value completion of each one it declares into
the module, the ones it shares with the engine and the renderer included
(CVarCompletionSnapshot.h). ShutdownAfterDecls clears only the CVAR_GAME ones,
so first put back the callbacks captured when the module was loaded.
=================
*/
static void Com_UnloadGameModuleBinary( intptr_t handle, idCVarCompletionSnapshot &completions ) {
	completions.Restore();
	completions.Clear();
	Mem_UnregisterModuleStats( (memModuleStats_t) Sys_DLL_GetProcAddress( handle, MEM_MODULE_STATS_ENTRY_POINT ) );
	Sys_DLL_Unload( handle );
}

/*
=================
idCommonLocal::LoadGameDLL
=================
*/
void idCommonLocal::LoadGameDLL( void ) {
	openQ4_singleplayerGameModuleReady.store( false, std::memory_order_release );
	SetGameTimeScale( 1.0f );
	gameShutdownCalled = false;
	gameShutdownAfterDeclsCalled = false;
	const char *gameModuleBaseName = openQ4_SelectGameModuleBaseName();
	openQ4_NormalizeGameTypeForModule( gameModuleBaseName );

#ifdef __DOOM_DLL__
	char			dllPath[ MAX_OSPATH ];
	char			preferredGameModuleBinary[ MAX_OSPATH ];
#if defined( MACOS_X ) || defined( __APPLE__ )
	char			universalGameModuleBinary[ MAX_OSPATH ];
#endif
	const char *	selectedModuleBinary;

	gameImport_t	gameImport;
	gameExport_t	gameExport;
	GetGameAPI_t	GetGameAPI;

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_LOCATE );

	openQ4_BuildGameModuleBinaryName( preferredGameModuleBinary );
	selectedModuleBinary = preferredGameModuleBinary;
	fileSystem->FindDLL( selectedModuleBinary, dllPath, true );

#if defined( MACOS_X ) || defined( __APPLE__ )
	// Thin packages retain architecture-specific module names. A universal2
	// package instead carries a single two-slice module, so both executable
	// slices must converge on the same trusted module name.
	if ( !dllPath[ 0 ] ) {
		openQ4_BuildGameModuleBinaryNameForArch( "universal2", universalGameModuleBinary );
		fileSystem->FindDLL( universalGameModuleBinary, dllPath, true );
		if ( dllPath[ 0 ] ) {
			selectedModuleBinary = universalGameModuleBinary;
		}
	}
#endif

	if ( !dllPath[ 0 ] ) {
		common->FatalError(
			"couldn't find game dynamic library '%s'",
			preferredGameModuleBinary
		);
		return;
	}
	common->Printf(
		"Selected game module: logical='%s' binary='%s' path='%s'\n",
		gameModuleBaseName,
		selectedModuleBinary,
		dllPath );
	const bool reusingResidentGameDLL = ( gameDLL != 0 );
	if ( !reusingResidentGameDLL ) {
		common->DPrintf( "Loading game DLL: '%s'\n", dllPath );
		Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_BINARY_LOAD );
		gameDLL = sys->DLL_Load( dllPath );
		if ( !gameDLL ) {
			common->Printf(
				"Game module load failed: logical='%s' binary='%s' path='%s'; inspect the preceding platform loader error.\n",
				gameModuleBaseName,
				selectedModuleBinary,
				dllPath );
			common->FatalError( "couldn't load game dynamic library '%s'", selectedModuleBinary );
			return;
		}
		loadedGameDLLPath = dllPath;
		// before GetGameAPI registers the module's cvars; spent by the unload
		gameModuleCompletions.Capture();
	} else {
		common->DPrintf( "Reusing resident game DLL: '%s'\n", dllPath );
	}

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_RESOLVE_ENTRY_POINT );
	GetGameAPI = (GetGameAPI_t) Sys_DLL_GetProcAddress( gameDLL, "GetGameAPI" );
	if ( !GetGameAPI ) {
		Com_UnloadGameModuleBinary( gameDLL, gameModuleCompletions );
		gameDLL = NULL;
		loadedGameDLLPath.Clear();
		common->FatalError( "couldn't find game DLL API" );
		return;
	}

	gameImport.version					= GAME_API_VERSION;
	gameImport.sys						= ::sys;
	gameImport.common					= ::common;
	gameImport.cmdSystem				= ::cmdSystem;
	gameImport.cvarSystem				= ::cvarSystem;
	gameImport.fileSystem				= ::fileSystem;
	gameImport.networkSystem			= ::networkSystem;
	gameImport.renderSystem				= ::renderSystem;
	gameImport.soundSystem				= ::soundSystem;
	gameImport.renderModelManager		= ::renderModelManager;
	gameImport.uiManager				= ::uiManager;
	gameImport.declManager				= ::declManager;
	gameImport.AASFileManager			= ::AASFileManager;
	gameImport.collisionModelManager	= ::collisionModelManager;
	gameImport.bse						= ::bse;
	gameImport.vrSystem					= ::vrSystem;
	gameImport.usercmdGen				= ::usercmdGen;
	gameImport.mode						= openQ4_GameModuleMode( gameModuleBaseName );

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_CALL_GET_GAME_API );
	const gameExport_t *gameExportPtr = GetGameAPI( &gameImport );
	if ( gameExportPtr == NULL ) {
		Com_UnloadGameModuleBinary( gameDLL, gameModuleCompletions );
		gameDLL = NULL;
		loadedGameDLLPath.Clear();
		common->FatalError(
			"game module '%s' returned no export table from GetGameAPI",
			selectedModuleBinary );
		return;
	}
	gameExport							= *gameExportPtr;

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_VERIFY_API_VERSION );
	if ( gameExport.version != GAME_API_VERSION ) {
		Com_UnloadGameModuleBinary( gameDLL, gameModuleCompletions );
		gameDLL = NULL;
		loadedGameDLLPath.Clear();
		common->FatalError( "wrong game DLL API version (expected %d, got %d)", GAME_API_VERSION, gameExport.version );
		return;
	}

	// the game module links its own idlib archive; fold its allocation
	// counters into the engine's total. Optional symbol, so a module built
	// before this existed is simply left out rather than rejected.
	Mem_RegisterModuleStats( (memModuleStats_t) Sys_DLL_GetProcAddress( gameDLL, MEM_MODULE_STATS_ENTRY_POINT ) );

	game								= gameExport.game;
	gameEdit							= gameExport.gameEdit;
	com_activeGameModule.SetString( gameModuleBaseName );
	com_nextGameModule.SetString( "" );

#endif

	// initialize the game object
	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_INIT );
	if ( game != NULL ) {
		game->Init();
	}
	openQ4_singleplayerGameModuleReady.store(
		game != NULL && idStr::Icmp( gameModuleBaseName, "game_sp" ) == 0,
		std::memory_order_release );
	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_READY );
}

/*
=================
idCommonLocal::UnloadGameDLL
=================
*/
void idCommonLocal::UnloadGameDLL( void ) {
	RetainedUI_ClearModelWorlds();
#ifdef __DOOM_DLL__

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_BINARY_UNLOAD );
	if ( gameDLL ) {
		Com_UnloadGameModuleBinary( gameDLL, gameModuleCompletions );
		gameDLL = NULL;
	}
	loadedGameDLLPath.Clear();
	game = NULL;
	gameEdit = NULL;
	com_activeGameModule.SetString( "" );

#endif
	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_IDLE );
}

/*
=================
idCommonLocal::CanSwitchGameModeInPlace

When switching between single-player (game_sp) and multiplayer (game_mp) under
the unified game_<arch> module and an unchanged filesystem search path, keep
the renderer, sound system, retained menus, engine declarations and the loaded
game_<arch> binary resident instead of tearing down and reloading the engine.
=================
*/
bool idCommonLocal::CanSwitchGameModeInPlace( const char *requestedModule ) const {
	if ( !com_residentGameModeSwitch.GetBool() ) {
		return false;
	}
	if ( !com_fullyInitialized || fileSystem == NULL || !fileSystem->IsInitialized() || game == NULL ) {
		return false;
	}
#ifdef ID_DEDICATED
	return false;
#else
	if ( idAsyncNetwork::serverDedicated.GetInteger() == 1 ) {
		return false;
	}
#endif
	if ( fileSystem->GetOSMask() != -1 || cvarSystem->GetCVarBool( "fs_restrict" ) ) {
		return false;
	}
	if ( R_RendererModule_SelectionReloadPending() ) {
		return false;
	}

	const char *cfgGame = cvarSystem->GetCVarString( "fs_game" );
	const char *cfgGameBase = cvarSystem->GetCVarString( "fs_game_base" );
	if ( idStr::Icmp( requestedModule, "game_mp" ) == 0 && !FS_MultiplayerAwakeningAllowed() ) {
		if ( FS_AwakeningActive() ||
			idStr::Icmp( cfgGame, "q4xbase" ) == 0 ||
			idStr::Icmp( cfgGameBase, "q4xbase" ) == 0 ) {
			return false;
		}
	}

	const char *effectiveCfgGame = ( cfgGame != NULL && cfgGame[ 0 ] != '\0' ) ? cfgGame : OPENQ4_GAMEDIR;
	const char *activeGameDir = fileSystem->GetActiveGameDir();
	if ( activeGameDir == NULL || idStr::Icmp( effectiveCfgGame, activeGameDir ) != 0 ) {
		return false;
	}

#ifdef __DOOM_DLL__
	if ( !gameDLL || loadedGameDLLPath.IsEmpty() ) {
		return false;
	}

	char dllPath[ MAX_OSPATH ];
	char preferredGameModuleBinary[ MAX_OSPATH ];
	openQ4_BuildGameModuleBinaryName( preferredGameModuleBinary );
	fileSystem->FindDLL( preferredGameModuleBinary, dllPath, true );
#if defined( MACOS_X ) || defined( __APPLE__ )
	if ( !dllPath[ 0 ] ) {
		char universalGameModuleBinary[ MAX_OSPATH ];
		openQ4_BuildGameModuleBinaryNameForArch( "universal2", universalGameModuleBinary );
		fileSystem->FindDLL( universalGameModuleBinary, dllPath, true );
	}
#endif
	if ( !dllPath[ 0 ] || idStr::Icmp( dllPath, loadedGameDLLPath.c_str() ) != 0 ) {
		return false;
	}
#endif

	return true;
}

/*
=================
idCommonLocal::SwitchGameModeInPlace
=================
*/
void idCommonLocal::SwitchGameModeInPlace( const char *requestedModule, bool &oldShutdownComplete, bool &newInitStarted ) {
	const int startMsec = Sys_Milliseconds();
	const idStr previousModule = com_activeGameModule.GetString();

	WriteConfiguration();

	int phaseMsec = Sys_Milliseconds();
	idAsyncNetwork::client.Shutdown();
	session->Stop();
	RetainedUI_ClearModelWorlds();
	if ( soundSystem != NULL ) {
		soundSystem->StopAllSounds();
	}
	const int stopMsec = Sys_Milliseconds() - phaseMsec;

	phaseMsec = Sys_Milliseconds();
	openQ4_singleplayerGameModuleReady.store( false, std::memory_order_release );
	SetGameTimeScale( 1.0f );

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_SHUTDOWN );
	if ( game != NULL && !gameShutdownCalled ) { gameShutdownCalled = true; game->Shutdown(); }

	collisionModelManager->Shutdown();
	DeclManager_ReleaseModuleDecls();

	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_FINALIZE );
	if ( game != NULL && !gameShutdownAfterDeclsCalled ) { gameShutdownAfterDeclsCalled = true; game->ShutdownAfterDecls(); }

	game = NULL;
	gameEdit = NULL;
	com_activeGameModule.SetString( "" );
	const int teardownMsec = Sys_Milliseconds() - phaseMsec;

	// Reopen the log file so logFileName changes between modes take effect
	// at the same boundary as ShutdownGame(true) + InitGame().
	const int savedLogFile = com_logFile.GetInteger();
	CloseLogFile();
	com_logFile.SetInteger( savedLogFile );

	oldShutdownComplete = true;
	newInitStarted = true;

	phaseMsec = Sys_Milliseconds();
	com_nextGameModule.SetString( requestedModule );
	openQ4_NormalizeGameTypeForModule( requestedModule );

	struct ModeSwitchDeclScope {
		ModeSwitchDeclScope() { DeclManager_SetModeSwitchReuse( true ); }
		~ModeSwitchDeclScope() { DeclManager_SetModeSwitchReuse( false ); }
	};
	{
		ModeSwitchDeclScope declReuseScope;
		LoadGameDLL();
	}
	const int initMsec = Sys_Milliseconds() - phaseMsec;

	Printf( "Resident game mode switch: %s -> %s in %d msec (stop %d, teardown %d, init %d)\n",
		previousModule.c_str(), requestedModule, Sys_Milliseconds() - startMsec,
		stopMsec, teardownMsec, initMsec );
}

/*
=================
idCommonLocal::IsInitialized
=================
*/
bool idCommonLocal::IsInitialized( void ) const {
	return com_fullyInitialized;
}

void idCommonLocal::ApplyAutomaticPlatformProfile( void ) {
	if ( idStr::Icmp( com_platformProfile.GetString(), "default" ) != 0 ) {
		return;
	}

#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	Printf( "Auto-selecting ios platform profile from host environment.\n" );
	com_platformProfile.SetString( "ios" );
	return;
#endif

	if ( Common_IsEnvFlagTrue( Common_GetNonEmptyEnv( "OPENQ4_DISABLE_STEAMDECK_AUTODETECT" ) ) ||
		 Common_IsEnvFlagTrue( Common_GetNonEmptyEnv( "OPENQ4_NO_STEAMDECK_AUTODETECT" ) ) ) {
		Printf( "Steam Deck platform profile auto-detection disabled by environment.\n" );
	} else if ( Common_HasSteamDeckHostSignal() ) {
		Printf( "Auto-selecting steamdeck platform profile from host environment.\n" );
		com_platformProfile.SetString( "steamdeck" );
		return;
	}

	// openQ4: a television (Big Picture) takes the Couch profile.
	if ( Common_HasCouchHostSignal() ) {
		Printf( "Auto-selecting couch platform profile from host environment.\n" );
		com_platformProfile.SetString( "couch" );
	}
}

/*
=================
idCommonLocal::SetMachineSpec
=================
*/
void idCommonLocal::SetMachineSpec( void ) {
	openq4::PerformancePresetSignals signals;
	std::string error;
	if ( !Common_CapturePerformancePresetSignals( signals, error ) ) {
		// Before a device exists, keep only actual host memory/power facts.
		// CPU frequency, ISA and an OS-wide VRAM inventory cannot rank its GPU.
#if defined( USE_SDL3 )
		signals.systemRamMB = SDL_GetSystemRAM();
#else
		signals.systemRamMB = Sys_GetSystemRam();
#endif
		signals.explicitLowPower = Common_HasExplicitLowPowerHostSignal();
		signals.raspberryPi = Common_HasRaspberryPiHostSignal();
		signals.steamDeck = idStr::Icmp( com_platformProfile.GetString(), "steamdeck" ) == 0 || Common_HasSteamDeckHostSignal();
#if defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE )
		signals.mobile = true;
#endif
	}
	const auto detected = openq4::DetectPerformancePreset( signals );
	com_machineSpec.SetInteger( detected.preset->machineSpec );
	com_videoRam.SetInteger( detected.videoRamMB );
	Printf( "Detected performance profile '%s': GPU=%s, system memory=%d MiB, dedicated video memory=%d MiB (0=unknown/shared).\n",
		detected.preset->name, RendererGpuClassName( signals.gpuClass ), detected.systemRamMB, detected.videoRamMB );
}

/*
=================
idCommonLocal::Init
=================
*/
void idCommonLocal::Init( int argc, const char **argv, const char *cmdline ) {
	try {
		com_mainThreadId.store( std::this_thread::get_id(), std::memory_order_release );

		// set interface pointers used by idLib
		idLib::sys			= sys;
		idLib::common		= common;
		idLib::cvarSystem	= cvarSystem;
		idLib::fileSystem	= fileSystem;

		// initialize idLib
		idLib::Init();

		// clear warning buffer
		ClearWarnings( GAME_NAME " initialization" );
		
		// parse command line options
		idCmdArgs args;
		if ( cmdline ) {
			// tokenize if the OS doesn't do it for us
			args.TokenizeString( cmdline, true );
			argv = args.GetArgs( &argc );
		}
		ParseCommandLine( argc, argv );

		// init console command system
		cmdSystem->Init();

		// init CVar system
		cvarSystem->Init();

		// start file logging right away, before early console or whatever
		StartupVariable( "win_outputDebugString", false );

		// register all static CVars
		idCVar::RegisterStaticVars();

		// print engine version
		Printf( "%s\n", buildInfo.string );

		// initialize key input/binding, done early so bind command exists
		idKeyInput::Init();

		// init the console so we can take prints
		console->Init();

		// get architecture info
		Sys_Init();

		// initialize networking
		Sys_InitNetworking();

		// override cvars from command line
		StartupVariable( NULL, false );
		ApplyAutomaticPlatformProfile();

#ifndef ID_DEDICATED
		// The splash must respect launch settings before creating any visible window.
		if ( !cvarSystem->GetCVarBool( "r_hiddenWindow" ) && !com_skipRenderer.GetBool() &&
			!idAsyncNetwork::serverDedicated.GetInteger() && !cvarSystem->GetCVarBool( "win_viewlog" ) ) {
			Sys_ShowSplash();
		}
#endif

		if ( !idAsyncNetwork::serverDedicated.GetInteger() && Sys_AlreadyRunning() ) {
			Sys_Quit();
		}

		// initialize processor specific SIMD implementation
		InitSIMD();

		// The job service is engine-owned and renderer-independent, so the same
		// lifecycle is available to clients, tools, and headless dedicated builds.
		// Disabling jobs never drops work: it selects the deterministic inline path.
		idJobSystemConfig jobConfig;
		jobConfig.synchronous = !jobs_enable.GetBool() || jobs_deterministic.GetBool();
		jobConfig.workerThreads = jobConfig.synchronous ? 0 :
			idJobSystem::ResolveWorkerThreadCount( jobs_numThreads.GetInteger() );
		jobConfig.maxQueuedLists = static_cast<std::size_t>( jobs_queueCapacity.GetInteger() );
		if ( !jobSystem.Initialize( jobConfig ) ) {
			FatalError( "Failed to initialize the portable job system" );
		}
		Printf( "Job system initialized: mode=%s workers=%u queueCapacity=%d (jobs_enable=%d deterministic=%d)\n",
			jobSystem.IsSynchronous() ? "synchronous" : "threaded",
			jobSystem.GetWorkerThreadCount(),
			jobs_queueCapacity.GetInteger(),
			jobs_enable.GetBool() ? 1 : 0,
			jobs_deterministic.GetBool() ? 1 : 0 );

		// init commands
		InitCommands();

#ifdef ID_WRITE_VERSION
		config_compressor = idCompressor::AllocArithmetic();
#endif

		// game specific initialization
		InitGame();

		// dump parsed command line for diagnostics (only when developer + logFile are enabled)
		if ( com_developer.GetBool() && com_logFile.GetInteger() ) {
			Printf( "Command line (parsed):\n" );
			for ( int i = 0; i < com_numConsoleLines; ++i ) {
				if ( !com_consoleLines[ i ].Argc() ) {
					continue;
				}
				const char *lineText = com_consoleLines[ i ].Args( 0, com_consoleLines[ i ].Argc() - 1 );
				if ( cvarSystem->CommandContainsPrivateCVar( lineText ) ) {
					idCmdArgs::ClearArgsScratch();
					Printf( "  %d: <private command redacted>\n", i );
					continue;
				}
				Printf( "  %d:", i );
				for ( int j = 0; j < com_consoleLines[ i ].Argc(); ++j ) {
					Printf( " %s", com_consoleLines[ i ].Argv( j ) );
				}
				Printf( "\n" );
			}
			Printf( "CVar snapshot: g_autoScreenshot=%s com_autoScreenshot=%s\n",
				cvarSystem->GetCVarString( "g_autoScreenshot" ),
				cvarSystem->GetCVarString( "com_autoScreenshot" ) );
		}

		if ( !AddStartupCommands() ) {
			// if the user didn't give any commands, run default action: the
			// main menu, after the system check when the presets have changed
			// since this configuration last checked (SessionPresetCheck.h)
			if ( !Session_StartPresetCheck() ) {
				session->StartMenu( true );
			}
		}

		if ( com_WriteSingleDeclFile.GetBool() ) {
			declManager->WriteDeclFile();
		}

		// Normally gone with the first presented loading frame.
		Sys_DestroySplash();

		Printf( "--- Common Initialization Complete ---\n" );

		// print all warnings queued during initialization
		PrintWarnings();

#ifdef	ID_DEDICATED
		Printf( "\nType 'help' for dedicated server info.\n\n" );
#endif

		// remove any prints from the notify lines
		console->ClearNotifyLines();
		
		ClearCommandLine();

		com_fullyInitialized = true;
	}

	catch( idException & ) {
		Sys_Error( "Error during initialization" );
	}
}


/*
=================
idCommonLocal::Shutdown
=================
*/
void idCommonLocal::Shutdown( void ) {

	// A committed checkpoint is a user operation, not cancellable preload work.
	// Finish its preview and storage job while both services still exist.
	Session_FinishPendingSave();
	com_shuttingDown = true;
	LevelEditor_Shutdown();

	// Stop every engine job before any subsystem it may reference is torn down.
	// Running jobs receive cancellation and are joined; queued jobs never start.
	jobSystem.Shutdown( idJobShutdownMode::CANCEL_PENDING );
	const idJobSystemMetrics shutdownJobMetrics = jobSystem.GetMetrics();
	if ( jobSystem.IsInitialized() || shutdownJobMetrics.queuedLists != 0 || shutdownJobMetrics.runningJobs != 0 ) {
		Warning( "jobsShutdown FAILED v1 initialized=%d queued=%llu running=%llu",
			jobSystem.IsInitialized() ? 1 : 0,
			static_cast<unsigned long long>( shutdownJobMetrics.queuedLists ),
			static_cast<unsigned long long>( shutdownJobMetrics.runningJobs ) );
	} else {
		Printf( "jobsShutdown PASS v1 initialized=0 queued=0 running=0\n" );
	}

	idAsyncNetwork::server.Kill();
	idAsyncNetwork::client.Shutdown();

	// Flush pending VR overlay edits before closing the OpenXR session.
	VRConfigProfile_FlushBeforeShutdown();

	// the OpenXR session shares the renderer's context: close it while that lives
	vrSystem->Shutdown();

	// game specific shut down
	ShutdownGame( false );

	// Release the engine/tool-side render-geometry copy after renderer teardown.
	// This is a no-op on static-renderer builds whose shared copy already stopped.
	R_ShutdownTriSurfData();

	// shut down non-portable system services
	Sys_Shutdown();
	RenderDoc_Shutdown();

	// shut down the console
	console->Shutdown();

	// shut down the key system
	idKeyInput::Shutdown();

	// shut down the cvar system
	cvarSystem->Shutdown();

	// shut down the console command system
	cmdSystem->Shutdown();

#ifdef ID_WRITE_VERSION
	delete config_compressor;
	config_compressor = NULL;
#endif

	// free any buffered warning messages
	ClearWarnings( GAME_NAME " shutdown" );
	warningCaption.Clear();
	errorList.Clear();

	// free language dictionary
	languageDict.Clear();

	// enable leak test
	Mem_EnableLeakTest( "doom" );

	// shutdown idLib
	idLib::ShutDown();
}

/*
=================
idCommonLocal::InitGame
=================
*/
void idCommonLocal::InitGame( void ) {
	// A game-module reload rebuilds declarations before it replays archived cfgs.
	// Canonicalize the pending multiplayer mode at the start of that rebuild;
	// doing this only in LoadGameDLL is too late for the decl checksum.
	const idStr pendingGameModule = openQ4_SelectGameModuleBaseName();
	const bool preservePendingGameType = openQ4_IsValidGameModuleName(
		cvarSystem->GetCVarString( "com_nextGameModule" ) );
	openQ4_NormalizeGameTypeForModule( pendingGameModule.c_str() );
	const idStr pendingGameType = cvarSystem->GetCVarString( "si_gameType" );

    // Multiplayer never mounts The Awakening: neither as the game nor as the
    // base beneath a mod, which keeps its place on top.  openQ4 MP-26: Horde
    // over The Awakening keeps it.
    if ( pendingGameModule == "game_mp" && FS_MultiplayerAwakeningAllowed() ) {
        // kept
    } else if ( pendingGameModule == "game_mp" && !idStr::Icmp( cvarSystem->GetCVarString( "fs_game" ), "q4xbase" ) ) {
        cvarSystem->SetCVarString( "fs_game", OPENQ4_GAMEDIR );
        cvarSystem->SetCVarString( "fs_game_base", "" );
    } else if ( pendingGameModule == "game_mp" && !idStr::Icmp( cvarSystem->GetCVarString( "fs_game_base" ), "q4xbase" ) ) {
        cvarSystem->SetCVarString( "fs_game_base", "" );
    }
	// initialize the file system
	fileSystem->Init();
	StartupCheckpoint();

	// attach the integrated BSE manager before decl initialization so DECL_EFFECT
	// allocation is available when effect declarations are parsed.
	AttachBSE();

	// resolve the active renderer path (r_renderApi) before decl
	// initialization, so every decl object the renderer allocates through
	// AllocMaterialDecl carries the vtable of the renderer instance that
	// will actually draw it (Phase B8 module seam)
	R_RendererModule_BootEarly();
	StartupCheckpoint();

	// initialize the declaration manager
	declManager->Init();
	StartupCheckpoint();

	// force r_fullscreen 0 if running a tool
	CheckToolMode();

	idFile *file = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( CONFIG_SPEC, "fs_savepath" ) );
	bool sysDetect = ( file == NULL );
	if ( file ) {
		fileSystem->CloseFile( file );
	}
	
	idCmdArgs args;
	bool detectStartupPreset = false;
	openQ4PerformancePresetCVarBackup_t startupPresetBootstrap[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT];
	bool startupPresetAssigned[OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT] = {};
	openq4::CVarAssignmentCapture startupPresetCapture;
#ifndef ID_DEDICATED
	detectStartupPreset = sysDetect && !SafeMode() && fileSystem->ReadFile( CONFIG_FILE, NULL ) < 0;
	if ( detectStartupPreset ) {
		detectStartupPreset = Common_BootstrapStartupPerformancePreset( startupPresetBootstrap );
	}
#endif

	// initialize the renderSystem data structures, but don't start OpenGL yet
	renderSystem->Init();
	StartupCheckpoint();

	// VR commands; its session opens once the renderer has a device
	vrSystem->Init();
	VRConfigProfile_InitCommands();

	// The render-geometry library is linked independently into module-only
	// renderers and the engine. Initialize the engine copy for dmap and the
	// other in-process tools after the renderer has installed its allocation
	// hooks, but before startup scripts can invoke a tool command. On static
	// renderer builds the shared copy is already initialized, so this is a no-op.
	R_InitTriSurfData();

	// initialize string database right off so we can use it for loading messages
	const idStr startupLanguageBeforeAutoSelect = cvarSystem->GetCVarString( "sys_lang" );
	const bool allowStartupLanguageAutoSelect = sysDetect && !Common_HasStartupVariable( "sys_lang" );
	InitLanguageDict( true, allowStartupLanguageAutoSelect );
	const bool startupLanguageAutoSelected =
		allowStartupLanguageAutoSelect &&
		idStr::Icmp( startupLanguageBeforeAutoSelect.c_str(), cvarSystem->GetCVarString( "sys_lang" ) ) != 0;

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104343" ) );

	// load the font, etc
	console->LoadGraphics();

	// init journalling, etc
	eventLoop->Init();

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104343" ) );

#ifndef ID_DEDICATED
	// The multiplayer menu edits game settings, and the configs run before the
	// game module loads and declares them. Declare them first, so a saved value
	// lands on the declaration rather than on a bare console cvar (Session.cpp).
	// Session::Init skips them for a dedicated server, as this does.
	if ( idAsyncNetwork::serverDedicated.GetInteger() != 1 ) {
		Session_DeclareMultiplayerMenuGameCVars();
	}
#endif

	// exec the startup scripts
	if ( fileSystem->ReadFile( "editor.cfg", NULL ) >= 0 ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "exec editor.cfg\n" );
	}
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "exec default.cfg\n" );
	if ( fileSystem->ReadFile( "openq4_defaults.cfg", NULL ) >= 0 ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "exec openq4_defaults.cfg\n" );
	}
	if ( detectStartupPreset ) {
		// Finish shipped defaults before taking the bootstrap baseline: they
		// are not user overrides. Keep the marker a valid profile name. Platform,
		// autoexec and launch choices execute after this point and take priority.
		cmdSystem->ExecuteCommandBuffer();
		detectStartupPreset = Common_BootstrapStartupPerformancePreset( startupPresetBootstrap );
		if ( detectStartupPreset ) startupPresetCapture.Begin( OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVARS.data(),
			OPENQ4_PERFORMANCE_PRESET_TOUCHED_CVAR_COUNT, startupPresetAssigned );
	}
	const idStr platformProfileConfig = Common_BuildPlatformProfileConfigName( com_platformProfile.GetString() );
	if ( platformProfileConfig.Length() > 0 && fileSystem->ReadFile( platformProfileConfig, NULL ) >= 0 ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "exec %s\n", platformProfileConfig.c_str() ) );
	}
#if ( defined( __ANDROID__ ) || ( defined( __APPLE__ ) && TARGET_OS_IPHONE ) ) && defined( USE_SDL3 )
	// openQ4: the device class's text size (docs/dev/ui/interface-variants.md).
	// The retained menus' 720 dp canvas spans the view rather than following
	// the platform's density, so a phone starts at 150 % and a tablet/headset at 125 %.
	// A default only, as a platform profile's: the saved config executed below
	// keeps the player's choice.
#if defined( __APPLE__ ) && TARGET_OS_VISION
	cvarSystem->SetCVarFloat( "ui_retainedTextScale", 1.25f );
#else
	cvarSystem->SetCVarFloat( "ui_retainedTextScale", SDL_IsTablet() ? 1.25f : 1.5f );
#endif
#endif

	// skip the config file if "safe" is on the command line
	bool migratedRenderScale = false;
	if ( !SafeMode() ) {
		if ( fileSystem->ReadFile( CONFIG_FILE, NULL ) >= 0 ) {
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "exec " CONFIG_FILE "\n" );
			// Before autoexec.cfg, which may set its own render scale.
			cmdSystem->ExecuteCommandBuffer();
			migratedRenderScale = Common_MigratePresetRenderScale();
		} else {
			// A new configuration has no preset-lowered scale to repair.
			r_screenFractionPresetMigrated.SetBool( true );
		}
	}

	// An installer's q4base/autoexec.cfg supplies the first launch's language.
	// After that the saved config holds the player's Settings choice, which a
	// player's own autoexec.cfg elsewhere may still override.
	const bool keepSavedLanguage = !sysDetect && !SafeMode() && Common_IsRetailGameDirFile( "autoexec.cfg" );
	idStr savedLanguage;
	if ( keepSavedLanguage ) {
		cmdSystem->ExecuteCommandBuffer();
		savedLanguage = cvarSystem->GetCVarString( "sys_lang" );
	}
	if ( fileSystem->ReadFile( "autoexec.cfg", NULL ) >= 0 ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "exec autoexec.cfg\n" );
	}

	// run cfg execution
	cmdSystem->ExecuteCommandBuffer();
	if ( keepSavedLanguage && savedLanguage.Icmp( cvarSystem->GetCVarString( "sys_lang" ) ) != 0 ) {
		Printf( "Keeping the saved language '%s' over sys_lang '%s' from " BASE_GAMEDIR "/autoexec.cfg.\n",
			savedLanguage.c_str(), cvarSystem->GetCVarString( "sys_lang" ) );
		cvarSystem->SetCVarString( "sys_lang", savedLanguage.c_str() );
	}

	// re-override anything from the config files with command line args
	StartupVariable( NULL, false );
	startupPresetCapture.End();
	if ( preservePendingGameType ) {
		// A queued campaign/module handoff owns its mode. Replayed base configs
		// and one-shot launch settings must not turn a requested CTF game into DM.
		cvarSystem->SetCVarString( "si_gameType", pendingGameType.c_str() );
		openQ4_NormalizeGameTypeForModule( pendingGameModule.c_str() );
	}

	// Reload the language dictionary after cfg/autoexec and command-line cvars
	// have settled, so +set sys_lang wins over archived startup scripts.
	const bool wasFileLoadingAllowed = fileSystem->GetIsFileLoadingAllowed();
	fileSystem->SetIsFileLoadingAllowed( true );
	InitLanguageDict( false, false );
	fileSystem->SetIsFileLoadingAllowed( wasFileLoadingAllowed );

	// A missing or mismatched light-grid or loadscreen pack is reported here,
	// in the player's language, rather than in English at filesystem startup.
	FS_RaiseDeferredContentPackFailure();

	bool repairedUnsetMachineSpec = false;
	if ( com_machineSpec.GetInteger() < 0 ) {
		Printf( "com_machineSpec is unset; detecting system quality tier.\n" );
		SetMachineSpec();
		// Repair only the legacy classification. The old four-tier command also
		// overwrites resolution, AA, textures and VSync using host-wide VRAM.
		// A missing marker is not permission to replace an existing config.
		repairedUnsetMachineSpec = true;
	}

#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	// Default pointer source to touch so retained menus do not park a cursor
	// arrow in the corner before a mouse or trackpad reports motion.
	idKeyInput::NotePointerSource( true );

	// Clamp archived quality tier and speaker count on Apple mobile: Ultra (3)
	// can exceed Jetsam process budgets, and 5.1 (6) OpenAL Soft mixers can
	// fail EFX setup on mobile audio sessions.
	if ( com_machineSpec.GetInteger() > 2 ) {
		Printf( "Apple mobile: clamping archived com_machineSpec %d -> 2\n", com_machineSpec.GetInteger() );
		com_machineSpec.SetInteger( 2 );
	}
	if ( cvarSystem->GetCVarInteger( "s_numberOfSpeakers" ) != 2 ) {
		Printf( "Apple mobile: clamping s_numberOfSpeakers %d -> 2\n", cvarSystem->GetCVarInteger( "s_numberOfSpeakers" ) );
		cvarSystem->SetCVarInteger( "s_numberOfSpeakers", 2 );
	}
#endif

	Common_MigrateLegacyConsoleAllowCVar();

	// Unconditional, because the "This system qualifies for ..." banner above
	// only prints on the run that detects the tier. Every later run -- which is
	// every run a reporter actually sends -- said nothing about which quality
	// tier, VRAM figure, preset or ambient floor produced the image they are
	// asking about (issue #73). A first launch has only the bootstrap profile
	// here; the detected one is printed once the device exists.
	Common_PrintQualityProfile( detectStartupPreset );

	// if any archived cvars are modified after this, we will trigger a writing of the config file
	cvarSystem->ClearModifiedFlags( CVAR_ARCHIVE );
	if ( repairedUnsetMachineSpec || startupLanguageAutoSelected || migratedRenderScale ) {
		cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
	}
	Common_MigrateLinuxLegacyLowVRamTexturePreset();
	Common_MigrateLegacyBorderlessWindowDefault();
	Common_MigrateLegacySoftParticles();
	Common_MigrateLegacyNetworkRateCaps();
	Common_MigrateLegacyVRWeaponOffsets();
	Common_MigrateLegacyVRHudHeight();
	Common_MigrateLegacyVRHudWidth();
	Common_MigrateLegacyAutoSwitchDefault();
	Common_MigrateLegacySimpleItems();
	Common_MigrateLegacyAudioDefaults();
	Common_MigrateLegacyReleaseDefaults();

	// cvars are initialized, but not the rendering system. Allow preference startup dialog
	Sys_DoPreferences();
	std::string settingsRecoveryError;
	if ( !UI_SettingsStartup( settingsRecoveryError ) ) {
		Common_SettingsRecoveryFatal( "startup", settingsRecoveryError );
		return;
	}

	// init the user command input code
	usercmdGen->Init();

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104346" ) );

	// start the sound system, but don't do any hardware operations yet
	soundSystem->Init();
	StartupCheckpoint();

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104347" ) );

	// init async network
	idAsyncNetwork::Init();
	Updater_Init();
	StartupCheckpoint();

	// A first launch's detected preset, applied once the device exists.
	bool startupPresetApplied = false;
	idStr startupPresetRestart;

#ifdef	ID_DEDICATED
	idAsyncNetwork::server.InitPort();
	cvarSystem->SetCVarBool( "s_noSound", true );
#else
	if ( idAsyncNetwork::serverDedicated.GetInteger() == 1 ) {
		idAsyncNetwork::server.InitPort();
		cvarSystem->SetCVarBool( "s_noSound", true );
	} else {
		// init OpenGL, which will open a window and connect sound and input hardware
		PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104348" ) );
		if ( !com_skipRenderer.GetBool() && !R_RendererModule_PrepareStartupDevice() ) {
			// No UI, BSE runtime, game DLL or session has been initialized yet.
			// The regular owner teardown releases renderer-allocated declarations
			// and console materials while their module and idLib are still live.
			com_preserveStartupRecoveryLog = logFile != NULL;
			ShutdownGame( true );
			if ( !R_RendererModule_RetryFailedStartup() ) {
				FatalError( "renderer startup recovery could not retire the failed module" );
				return;
			}
			InitGame();
			com_preserveStartupRecoveryLog = false;
			return;
		}
		InitRenderSystem();
		StartupCheckpoint();
		// Detect as soon as the device can be observed, before the interface,
		// the game and the menu precache load anything: they then load once,
		// under the detected settings, and the running device takes the preset
		// without a restart unless it changes what the device was created with
		// (openPR06 issue #61). A pending settings recovery owns these fields.
		if ( detectStartupPreset && !UI_SettingsStartupActive() && !UI_SettingsRecoveryPending() ) {
			startupPresetApplied = Common_ApplyStartupPerformancePreset( startupPresetBootstrap, startupPresetAssigned, startupPresetRestart );
		}
		// VR at boot is the renderer boot's decision (VR_BootDecide): no headset
		// session has started yet, so vrSystem->IsActive() is false here
		VRConfigProfile_InitFromStartup( !SafeMode() && VR_WantsRenderer() );
	}
#endif

	InitializationScope initializationScope;
	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104349" ) );

	// initialize the user interfaces
	uiManager->Init();

	// initialize the BSE system before the game DLL starts creating effects
	if ( bse && !bse->Init() ) {
		openQ4_DisableBSEWithWarning( "BSE initialization failed" );
	}

	// startup the script debugger
	// DebuggerServerInit();

	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104350" ) );

	// load the game dll
	LoadGameDLL();
	
	PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104351" ) );

	// init the session
	session->Init();
	initializationScope.Finish();

	// A pending settings recovery owns these fields. Publish the detection
	// marker only after successful startup, so a renderer fallback that re-enters
	// InitGame cannot mistake the temporary bootstrap for completed detection.
	const bool startupRecovery = UI_SettingsStartupActive() || UI_SettingsRecoveryPending();
	bool startupPresetReady = !detectStartupPreset;
	if ( startupPresetApplied && !startupRecovery ) {
		// What the running devices could not take as they stand restarts here,
		// before startup map commands run. Detection never changes the window mode.
		if ( !startupPresetRestart.IsEmpty() ) {
			idStr shown = startupPresetRestart;
			shown.Replace( "\n", " " );
			shown.StripTrailingWhitespace();
			common->Printf( "First-launch performance preset: restarting for settings the running devices cannot take (%s)\n",
				shown.c_str() );
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, startupPresetRestart.c_str() );
			cmdSystem->ExecuteCommandBuffer();
			// A rebuilt device has presented nothing yet: show the start-up
			// screen again at once, not a blank window until the menu draws.
			if ( startupPresetRestart.Find( "vid_restart" ) >= 0 ) {
				PrintLoadingMessage( common->GetLanguageDict()->GetString( "#str_104351" ) );
			}
		}
		startupPresetReady = true;
		// This detection is the system check: a new configuration starts on the
		// current presets, so the check has nothing to offer it.
		Common_RecordPerformancePresetCheck( "first launch" );
	}
	if ( sysDetect && startupPresetReady && !startupRecovery ) {
		file = fileSystem->OpenFileWrite( CONFIG_SPEC );
		if ( file != NULL ) fileSystem->CloseFile( file );
	}
}

/*
=================
idCommonLocal::ShutdownGame
=================
*/
void idCommonLocal::ShutdownGame( bool reloading ) {
	UI_SettingsShutdown();
	languageDictHashed = false;
	// Stop advertising a ready single-player module before any shutdown work can
	// race the async thread or mutate game-owned state.
	openQ4_singleplayerGameModuleReady.store( false, std::memory_order_release );
	SetGameTimeScale( 1.0f );

	// kill sound first
	//idSoundWorld *sw = soundSystem->GetPlayingSoundWorld();
	//if ( sw ) {
	//	sw->StopAllSounds();
	//}
	//soundSystem->ClearBuffer();

	// shutdown the script debugger
	// DebuggerServerShutdown();

	idAsyncNetwork::client.Shutdown();

	// shut down the session
	session->Shutdown();

	// The game owns GUI list handlers and may clear GUI, HUD, renderer, sound and
	// network state during Shutdown.  Run it while those engine services are
	// still alive, but keep the DLL loaded until game-owned decl instances with
	// module-local vtables have been released below.
	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_SHUTDOWN );
	if ( game != NULL && !gameShutdownCalled ) {
		// Set this before entering module code so a fatal error raised by game
		// teardown cannot recursively invoke the same half of the lifecycle.
		gameShutdownCalled = true;
		game->Shutdown();
	}

	// Cached collision polygons retain material declarations. A campaign or
	// module restart replaces those declarations, so retire the cache after
	// the game releases its clip models and before renderer/decl teardown.
	collisionModelManager->Shutdown();

	// shut down the user interfaces
	uiManager->Shutdown();

	// shut down the sound system
	soundSystem->Shutdown();

	// shut down async networking
	idAsyncNetwork::Shutdown();

	// shut down the user command input code
	usercmdGen->Shutdown();

	// shut down the event loop
	eventLoop->Shutdown();

	// shut down the renderSystem; NULL on module-only builds when a fatal
	// error shuts down before the renderer module published its interfaces
	if ( renderSystem ) {
		renderSystem->Shutdown();
	}

	// shutdown the decl manager while the game DLL is still loaded, because
	// game-owned decl types (e.g. entity/fx decls) can have module-local vtables.
	declManager->Shutdown();

	// Model decl destructors release idAnim references into the module animation
	// manager, and all module decl destructors depend on the module idLib.  Those
	// support resources therefore have a separate late teardown phase.
	Com_SetGameModuleLoadPhase( GAME_MODULE_PHASE_GAME_FINALIZE );
	if ( game != NULL && !gameShutdownAfterDeclsCalled ) {
		// As above, publish the one-shot state before crossing the module boundary.
		gameShutdownAfterDeclsCalled = true;
		game->ShutdownAfterDecls();
	}

	// unload the game dll after game-owned decl instances are released
	UnloadGameDLL();

	// shut down the BSE manager after game/decl data has been released
	if ( bse ) {
		bse->Shutdown();
	}
	DetachBSE();

	// dump warnings to "warnings.txt"
#ifdef DEBUG
	DumpWarnings();
#endif
	// only shut down the log file after all output is done
	const int savedLogFile = com_logFile.GetInteger();
	CloseLogFile();
	if ( reloading ) {
		com_logFile.SetInteger( savedLogFile );
	}

	// shut down the file system
	fileSystem->Shutdown( reloading );
}

#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) || defined( OPENQ4_RENDERER_MODULE_STATIC )
bool R_ImagePolicyAdoptRendererThread( void );
#endif

bool Sys_AdoptEngineThread( engineThreadAdoptionReport_t *outReport ) {
	engineThreadAdoptionReport_t report = {};
	report.commonAdopted = Common_AdoptMainThread();
	report.fileSystemAdopted = FileSystem_AdoptMainThread();
	report.usercmdAdopted = UsercmdGen_AdoptMainThread();
	report.eventDispositionAdopted = Sys_AdoptEventDispositionThread();
	report.retainedUIAdopted = RetainedUI_AdoptEditThread( &report.retainedCanvasesAdopted );
	report.uiPresenceAdopted = UI_AdoptNativePresenceThread();
#if !defined( OPENQ4_RENDERER_MODULE_ONLY ) || defined( OPENQ4_RENDERER_MODULE_STATIC )
	report.rendererAdopted = R_ImagePolicyAdoptRendererThread();
#else
	report.rendererAdopted = true;
#endif
#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	// iOS and visionOS: the POSIX main-thread paths (the SDL event drain, the
	// clipboard, the shutdown teardown) follow the frame loop to this thread
	Posix_AdoptMainThread();
#endif
	if ( outReport != nullptr ) {
		*outReport = report;
	}
	return report.commonAdopted
		&& report.fileSystemAdopted
		&& report.usercmdAdopted
		&& report.eventDispositionAdopted
		&& report.retainedUIAdopted
		&& report.uiPresenceAdopted
		&& report.rendererAdopted;
}

extern "C" int OpenQ4_AdoptEngineThread( void ) {
	engineThreadAdoptionReport_t report = {};
	const bool ok = Sys_AdoptEngineThread( &report );
	if ( common != nullptr ) {
		common->Printf(
			"Engine thread adopted (%s): common=%d fs=%d usercmd=%d events=%d ui=%d retained=%d(%d canvases) renderer=%d\n",
			ok ? "ok" : "partial",
			report.commonAdopted ? 1 : 0,
			report.fileSystemAdopted ? 1 : 0,
			report.usercmdAdopted ? 1 : 0,
			report.eventDispositionAdopted ? 1 : 0,
			report.uiPresenceAdopted ? 1 : 0,
			report.retainedUIAdopted ? 1 : 0,
			report.retainedCanvasesAdopted,
			report.rendererAdopted ? 1 : 0 );
	}
	return ok ? 1 : 0;
}

extern "C" void OpenQ4_iOS_AdoptEngineThreadIdentity( void ) {
	(void)OpenQ4_AdoptEngineThread();
}
