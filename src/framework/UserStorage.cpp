/*
===========================================================================

openQ4 user file storage, capture routing, and OS folder helpers.
Copyright (C) 2026 DarkMatter Productions

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#include "../idlib/precompiled.h"
#include "UserStorage.h"
#include "Session.h"
#include "VRSystem.h"
#include "../sys/FolderPolicy.h"

#include <cstdio>
#include <ctime>

#if defined( _WIN32 ) || defined( WIN32 )
#include "../sys/win32/win_crash.h"
#endif

static const char *screenshotPathSuggestions[] = { "system", "savepath", NULL };
static const char *videoPathSuggestions[] = { "system", "savepath", NULL };

idCVar fs_portable(
	"fs_portable", "0", CVAR_SYSTEM | CVAR_INIT | CVAR_BOOL,
	"1 roots user data, captures, logs and caches in a 'user/' folder beside the executable (also enabled automatically when portable.txt sits beside the executable)" );
idCVar fs_portableActive(
	"fs_portableActive", "0", CVAR_SYSTEM | CVAR_ROM | CVAR_BOOL,
	"1 while openQ4 is running in portable user-data mode" );
idCVar fs_screenshotPath(
	"fs_screenshotPath", "system", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT,
	"where interactive screenshots are saved: 'system' (OS Pictures/openQ4, or user/screenshots in portable mode), 'savepath' (<fs_savepath>/<gamedir>/screenshots), or an absolute directory path",
	idCmdSystem::ArgCompletion_String<screenshotPathSuggestions> );
idCVar fs_videoPath(
	"fs_videoPath", "system", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT,
	"where recorded videos are saved: 'system' (OS Videos/openQ4, or user/videos in portable mode), 'savepath' (<fs_savepath>/<gamedir>/videos), or an absolute directory path",
	idCmdSystem::ArgCompletion_String<videoPathSuggestions> );
idCVar r_screenshotNaming(
	"r_screenshotNaming", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_INTEGER | CVAR_NOCHEAT,
	"automatic screenshot naming: 0 = timestamped (<map>_YYYYMMDD-HHMMSS), 1 = sequential (shot00001)",
	0, 1, idCmdSystem::ArgCompletion_Integer<0, 1> );
idCVar r_screenshotCopyClipboard(
	"r_screenshotCopyClipboard", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT,
	"1 copies interactive screenshots to the system clipboard" );
idCVar r_screenshotSound(
	"r_screenshotSound", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT,
	"1 plays a subtle confirmation cue when taking an interactive screenshot" );
idCVar r_screenshotNotice(
	"r_screenshotNotice", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT,
	"1 shows an on-screen confirmation notice when saving a screenshot or video" );

namespace {

bool	g_cliSavePathOverride = false;
bool	g_portableActive = false;
idStr	g_portableRoot;

bool UserStorage_OSFileExists( const char *osPath ) {
	if ( osPath == NULL || osPath[0] == '\0' ) {
		return false;
	}
	FILE *fp = std::fopen( osPath, "rb" );
	if ( fp != NULL ) {
		std::fclose( fp );
		return true;
	}
	return false;
}

idStr UserStorage_NormalizeDir( const char *raw ) {
	idStr dir( raw != NULL ? raw : "" );
	dir.StripLeading( ' ' );
	dir.StripTrailing( ' ' );
#if defined( _WIN32 ) || defined( WIN32 )
	dir.SlashesToBackSlashes();
	while ( dir.Length() > 3 && dir[dir.Length() - 1] == '\\' ) {
		dir.CapLength( dir.Length() - 1 );
	}
#else
	dir.BackSlashesToSlashes();
	while ( dir.Length() > 1 && dir[dir.Length() - 1] == '/' ) {
		dir.CapLength( dir.Length() - 1 );
	}
#endif
	return dir;
}

bool UserStorage_EnsureDirectoryExists( const char *osDir ) {
	if ( osDir == NULL || osDir[0] == '\0' || fileSystem == NULL ) {
		return false;
	}
	char probePath[openq4::folder_policy::MAX_OS_PATH_BYTES];
#if defined( _WIN32 ) || defined( WIN32 )
	const bool isWin = true;
#else
	const bool isWin = false;
#endif
	if ( !openq4::folder_policy::AppendNativePath( osDir, ".dir_probe", isWin, probePath, sizeof( probePath ) ) ) {
		return false;
	}
	fileSystem->CreateOSPath( probePath );
	return true;
}

idStr UserStorage_SavePathSubdir( const char *gameDir, const char *leaf ) {
	const char *saveRoot = cvarSystem != NULL ? cvarSystem->GetCVarString( "fs_savepath" ) : "";
	if ( saveRoot == NULL || saveRoot[0] == '\0' ) {
		return idStr();
	}
	idStr dir = UserStorage_NormalizeDir( saveRoot );
	if ( gameDir != NULL && gameDir[0] != '\0' ) {
		char joined[openq4::folder_policy::MAX_OS_PATH_BYTES];
#if defined( _WIN32 ) || defined( WIN32 )
		const bool isWin = true;
#else
		const bool isWin = false;
#endif
		if ( openq4::folder_policy::AppendNativePath( dir.c_str(), gameDir, isWin, joined, sizeof( joined ) ) ) {
			dir = joined;
		}
	}
	if ( leaf != NULL && leaf[0] != '\0' ) {
		char joined[openq4::folder_policy::MAX_OS_PATH_BYTES];
#if defined( _WIN32 ) || defined( WIN32 )
		const bool isWin = true;
#else
		const bool isWin = false;
#endif
		if ( openq4::folder_policy::AppendNativePath( dir.c_str(), leaf, isWin, joined, sizeof( joined ) ) ) {
			dir = joined;
		}
	}
	return dir;
}

const char *UserStorage_ActiveGameDir( void ) {
	if ( fileSystem != NULL && fileSystem->IsInitialized() ) {
		const char *dir = fileSystem->GetActiveGameDir();
		if ( dir != NULL && dir[0] != '\0' ) {
			return dir;
		}
	}
	return OPENQ4_GAMEDIR;
}

void UserStorage_OpenResolvedFolder( const char *label, const idStr &osDir, bool createIfMissing ) {
	if ( !UserStorage_CanOpenFileManager() ) {
		common->Printf( "%s: %s (opening the desktop file manager is unavailable in this mode)\n", label, osDir.c_str() );
		return;
	}
	if ( osDir.IsEmpty() ) {
		common->Warning( "%s: path is unavailable", label );
		return;
	}
	if ( createIfMissing ) {
		UserStorage_EnsureDirectoryExists( osDir.c_str() );
	}
	if ( Sys_OpenDirectory( osDir.c_str() ) ) {
		common->Printf( "Opened %s: %s\n", label, osDir.c_str() );
	} else {
		common->Warning( "Could not open %s: %s", label, osDir.c_str() );
	}
}

void UserStorage_Paths_f( const idCmdArgs &args ) {
	(void)args;
	idStr screenshotDir;
	bool screenshotVfs = false;
	UserStorage_ResolveScreenshotDir( screenshotDir, screenshotVfs );

	idStr videoDir;
	UserStorage_ResolveVideoDir( videoDir );

	const char *saveRoot = cvarSystem->GetCVarString( "fs_savepath" );
	const char *cacheRoot = cvarSystem->GetCVarString( "fs_cachepath" );
	const char *baseRoot = cvarSystem->GetCVarString( "fs_basepath" );

	common->Printf( "openQ4 paths (%s):\n",
		g_portableActive ? "portable mode" : ( g_cliSavePathOverride ? "command-line fs_savepath" : "standard install" ) );
	common->Printf( "  User Data   : %s\n", saveRoot );
	common->Printf( "  Config      : %s\n", UserStorage_ResolveConfigDir().c_str() );
	common->Printf( "  Saves       : %s\n", UserStorage_ResolveSavesDir().c_str() );
	common->Printf( "  Demos       : %s\n", UserStorage_ResolveDemosDir().c_str() );
	common->Printf( "  Screenshots : %s (fs_screenshotPath=\"%s\")\n", screenshotDir.c_str(), fs_screenshotPath.GetString() );
	common->Printf( "  Videos      : %s (fs_videoPath=\"%s\")\n", videoDir.c_str(), fs_videoPath.GetString() );
	common->Printf( "  Logs        : %s\n", UserStorage_ResolveLogsDir().c_str() );
	common->Printf( "  Crashes     : %s\n", UserStorage_ResolveCrashesDir().c_str() );
	common->Printf( "  Cache       : %s\n", cacheRoot );
	common->Printf( "  Game Assets : %s\n", baseRoot );
}

void UserStorage_OpenSaveFolder_f( const idCmdArgs &args ) {
	(void)args;
	UserStorage_OpenResolvedFolder( "saves folder", UserStorage_ResolveSavesDir(), true );
}

void UserStorage_OpenConfigFolder_f( const idCmdArgs &args ) {
	(void)args;
	UserStorage_OpenResolvedFolder( "config folder", UserStorage_ResolveConfigDir(), true );
}

void UserStorage_OpenScreenshotsFolder_f( const idCmdArgs &args ) {
	(void)args;
	idStr dir;
	bool vfsRelative = false;
	UserStorage_ResolveScreenshotDir( dir, vfsRelative );
	UserStorage_OpenResolvedFolder( "screenshots folder", dir, true );
}

void UserStorage_OpenVideosFolder_f( const idCmdArgs &args ) {
	(void)args;
	idStr dir;
	UserStorage_ResolveVideoDir( dir );
	UserStorage_OpenResolvedFolder( "videos folder", dir, true );
}

void UserStorage_OpenDemosFolder_f( const idCmdArgs &args ) {
	(void)args;
	UserStorage_OpenResolvedFolder( "demos folder", UserStorage_ResolveDemosDir(), true );
}

void UserStorage_OpenLogsFolder_f( const idCmdArgs &args ) {
	(void)args;
	UserStorage_OpenResolvedFolder( "logs folder", UserStorage_ResolveLogsDir(), true );
}

void UserStorage_OpenCrashesFolder_f( const idCmdArgs &args ) {
	(void)args;
	UserStorage_OpenResolvedFolder( "crashes folder", UserStorage_ResolveCrashesDir(), true );
}

} // namespace

void UserStorage_NoteFilesystemInit( bool cliSavePathOverride, bool portableActive, const char *portableRoot ) {
	g_cliSavePathOverride = cliSavePathOverride;
	g_portableActive = portableActive;
	g_portableRoot = UserStorage_NormalizeDir( portableRoot );
	fs_portableActive.SetBool( portableActive );

#if defined( _WIN32 ) || defined( WIN32 )
	const idStr crashDir = UserStorage_ResolveCrashesDir();
	if ( !crashDir.IsEmpty() ) {
		Sys_SetCrashDirectory( crashDir.c_str() );
	}
#endif
}

void UserStorage_InitCommands( void ) {
	cmdSystem->AddCommand( "paths", UserStorage_Paths_f, CMD_FL_SYSTEM, "prints resolved openQ4 user, media, log and cache directories" );
	cmdSystem->AddCommand( "openSaveFolder", UserStorage_OpenSaveFolder_f, CMD_FL_SYSTEM, "opens the savegames folder in the system file manager" );
	cmdSystem->AddCommand( "openConfigFolder", UserStorage_OpenConfigFolder_f, CMD_FL_SYSTEM, "opens the configuration folder in the system file manager" );
	cmdSystem->AddCommand( "openScreenshotsFolder", UserStorage_OpenScreenshotsFolder_f, CMD_FL_SYSTEM, "opens the screenshots folder in the system file manager" );
	cmdSystem->AddCommand( "openVideosFolder", UserStorage_OpenVideosFolder_f, CMD_FL_SYSTEM, "opens the videos folder in the system file manager" );
	cmdSystem->AddCommand( "openDemosFolder", UserStorage_OpenDemosFolder_f, CMD_FL_SYSTEM, "opens the demos folder in the system file manager" );
	cmdSystem->AddCommand( "openLogsFolder", UserStorage_OpenLogsFolder_f, CMD_FL_SYSTEM, "opens the logs folder in the system file manager" );
	cmdSystem->AddCommand( "openCrashesFolder", UserStorage_OpenCrashesFolder_f, CMD_FL_SYSTEM, "opens the crashes folder in the system file manager" );
}

bool UserStorage_IsPortableActive( void ) {
	return g_portableActive;
}

bool UserStorage_HasCliSavePathOverride( void ) {
	return g_cliSavePathOverride;
}

bool UserStorage_CanOpenFileManager( void ) {
#if defined( ID_DEDICATED )
	return false;
#else
	if ( !Sys_CanOpenFileManager() ) {
		return false;
	}
	if ( vrSystem != NULL && vrSystem->IsActive() ) {
		return false;
	}
	return true;
#endif
}

idStr UserStorage_ResolveConfigDir( void ) {
	return UserStorage_SavePathSubdir( OPENQ4_GAMEDIR, NULL );
}

idStr UserStorage_ResolveSavesDir( void ) {
	return UserStorage_SavePathSubdir( UserStorage_ActiveGameDir(), "savegames" );
}

idStr UserStorage_ResolveDemosDir( void ) {
	return UserStorage_SavePathSubdir( UserStorage_ActiveGameDir(), "demos" );
}

idStr UserStorage_ResolveLogsDir( void ) {
	return UserStorage_SavePathSubdir( OPENQ4_GAMEDIR, "logs" );
}

idStr UserStorage_ResolveCrashesDir( void ) {
	return UserStorage_SavePathSubdir( OPENQ4_GAMEDIR, "crashes" );
}

bool UserStorage_ResolveScreenshotDir( idStr &outOSDir, bool &outUseVfsRelative ) {
	const idStr saveFallback = UserStorage_SavePathSubdir( UserStorage_ActiveGameDir(), "screenshots" );
	const char *configured = fs_screenshotPath.GetString();
	const openq4::folder_policy::CapturePathMode mode = openq4::folder_policy::ParseCapturePathMode( configured );

	if ( mode == openq4::folder_policy::CapturePathMode::Custom ) {
		outOSDir = UserStorage_NormalizeDir( configured );
		outUseVfsRelative = false;
		return !outOSDir.IsEmpty();
	}

	if ( mode == openq4::folder_policy::CapturePathMode::Invalid ) {
		static bool warnedInvalid = false;
		if ( !warnedInvalid ) {
			warnedInvalid = true;
			common->Warning( "fs_screenshotPath '%s' is not 'system', 'savepath', or a safe absolute path; falling back to savepath",
				configured );
		}
		outOSDir = saveFallback;
		outUseVfsRelative = true;
		return !outOSDir.IsEmpty();
	}

	if ( mode == openq4::folder_policy::CapturePathMode::SavePath || g_cliSavePathOverride ) {
		outOSDir = saveFallback;
		outUseVfsRelative = true;
		return !outOSDir.IsEmpty();
	}

	// CapturePathMode::System
	if ( g_portableActive && !g_portableRoot.IsEmpty() ) {
		char portableDir[openq4::folder_policy::MAX_OS_PATH_BYTES];
#if defined( _WIN32 ) || defined( WIN32 )
		const bool isWin = true;
#else
		const bool isWin = false;
#endif
		if ( openq4::folder_policy::AppendNativePath( g_portableRoot.c_str(), "screenshots", isWin, portableDir, sizeof( portableDir ) ) ) {
			outOSDir = portableDir;
			outUseVfsRelative = false;
			return true;
		}
	}

	const char *picturesDir = Sys_DefaultPicturesPath();
	if ( picturesDir != NULL && picturesDir[0] != '\0' && openq4::folder_policy::IsSafeAbsoluteOSPath( picturesDir ) ) {
		outOSDir = UserStorage_NormalizeDir( picturesDir );
		outUseVfsRelative = false;
		return true;
	}

	outOSDir = saveFallback;
	outUseVfsRelative = true;
	return !outOSDir.IsEmpty();
}

bool UserStorage_ResolveInteractiveScreenshotTarget(
	const char *extension,
	idStr &outTargetPath,
	idStr &outOSPath,
	idStr &outDisplayName,
	bool &outIsOSPath ) {
	const char *ext = ( extension != NULL && extension[0] != '\0' ) ? extension : ".png";
	idStr osDir;
	bool useVfsRelative = true;
	if ( !UserStorage_ResolveScreenshotDir( osDir, useVfsRelative ) || osDir.IsEmpty() ) {
		return false;
	}

#if defined( _WIN32 ) || defined( WIN32 )
	const bool isWin = true;
#else
	const bool isWin = false;
#endif

	const bool useSequential = ( r_screenshotNaming.GetInteger() == 1 );
	if ( useSequential ) {
		for ( int index = 0; index <= 99999; ++index ) {
			char fileName[64];
			idStr::snPrintf( fileName, sizeof( fileName ), "shot%05d%s", index, ext );
			char candidateOS[openq4::folder_policy::MAX_OS_PATH_BYTES];
			if ( !openq4::folder_policy::AppendNativePath( osDir.c_str(), fileName, isWin, candidateOS, sizeof( candidateOS ) ) ) {
				return false;
			}
			if ( index == 99999 || !UserStorage_OSFileExists( candidateOS ) ) {
				outDisplayName = fileName;
				outOSPath = candidateOS;
				outIsOSPath = !useVfsRelative;
				outTargetPath = useVfsRelative ? va( "screenshots/%s", fileName ) : outOSPath;
				return true;
			}
		}
		return false;
	}

	// Timestamped naming: <prefix>_<map>_YYYYMMDD-HHMMSS.<ext>
	const char *prefix = NULL;
	const char *activeGameDir = UserStorage_ActiveGameDir();
	if ( FS_AwakeningActive() ) {
		prefix = "awakening";
	} else if ( activeGameDir != NULL && activeGameDir[0] != '\0' &&
		idStr::Icmp( activeGameDir, OPENQ4_GAMEDIR ) != 0 &&
		idStr::Icmp( activeGameDir, BASE_GAMEDIR ) != 0 ) {
		prefix = activeGameDir;
	}

	const char *mapName = ( session != NULL ) ? session->GetCurrentMapName() : NULL;
	if ( mapName == NULL || mapName[0] == '\0' ) {
		mapName = "menu";
	}

	std::time_t now = std::time( NULL );
	std::tm localTm;
	memset( &localTm, 0, sizeof( localTm ) );
#if defined( _WIN32 ) || defined( WIN32 )
	localtime_s( &localTm, &now );
#else
	localtime_r( &now, &localTm );
#endif
	const int year = localTm.tm_year + 1900;
	const int month = localTm.tm_mon + 1;
	const int day = localTm.tm_mday;
	const int hour = localTm.tm_hour;
	const int minute = localTm.tm_min;
	const int second = localTm.tm_sec;

	for ( int attempt = 1; attempt <= 999; ++attempt ) {
		char fileName[192];
		if ( !openq4::folder_policy::FormatCaptureFilename(
			prefix, mapName, year, month, day, hour, minute, second, attempt, ext, fileName, sizeof( fileName ) ) ) {
			return false;
		}
		char candidateOS[openq4::folder_policy::MAX_OS_PATH_BYTES];
		if ( !openq4::folder_policy::AppendNativePath( osDir.c_str(), fileName, isWin, candidateOS, sizeof( candidateOS ) ) ) {
			return false;
		}
		if ( attempt == 999 || !UserStorage_OSFileExists( candidateOS ) ) {
			outDisplayName = fileName;
			outOSPath = candidateOS;
			outIsOSPath = !useVfsRelative;
			outTargetPath = useVfsRelative ? va( "screenshots/%s", fileName ) : outOSPath;
			return true;
		}
	}
	return false;
}

bool UserStorage_ResolveVideoDir( idStr &outOSDir ) {
	idStr relFolder = cvarSystem != NULL ? cvarSystem->GetCVarString( "com_videoFolder" ) : "videos";
	relFolder.BackSlashesToSlashes();
	relFolder.StripTrailing( '/' );
	const bool customLegacyFolder = relFolder.Length() > 0 && idStr::Icmp( relFolder.c_str(), "videos" ) != 0;
	if ( relFolder.Length() == 0 || relFolder.Find( ".." ) >= 0 || relFolder[0] == '/' || relFolder.Find( ':' ) >= 0 ) {
		relFolder = "videos";
	}
	const idStr saveFallback = UserStorage_SavePathSubdir( UserStorage_ActiveGameDir(), relFolder.c_str() );

	const char *configured = fs_videoPath.GetString();
	const openq4::folder_policy::CapturePathMode mode = openq4::folder_policy::ParseCapturePathMode( configured );

	if ( mode == openq4::folder_policy::CapturePathMode::Custom ) {
		outOSDir = UserStorage_NormalizeDir( configured );
		return !outOSDir.IsEmpty();
	}

	if ( mode == openq4::folder_policy::CapturePathMode::Invalid ) {
		static bool warnedInvalid = false;
		if ( !warnedInvalid ) {
			warnedInvalid = true;
			common->Warning( "fs_videoPath '%s' is not 'system', 'savepath', or a safe absolute path; falling back to savepath",
				configured );
		}
		outOSDir = saveFallback;
		return !outOSDir.IsEmpty();
	}

	// Preserve existing savepath behavior when requested, when CLI fs_savepath
	// isolates a harness run, or when the player explicitly customized com_videoFolder.
	if ( mode == openq4::folder_policy::CapturePathMode::SavePath || g_cliSavePathOverride || customLegacyFolder ) {
		outOSDir = saveFallback;
		return !outOSDir.IsEmpty();
	}

	// CapturePathMode::System
	if ( g_portableActive && !g_portableRoot.IsEmpty() ) {
		char portableDir[openq4::folder_policy::MAX_OS_PATH_BYTES];
#if defined( _WIN32 ) || defined( WIN32 )
		const bool isWin = true;
#else
		const bool isWin = false;
#endif
		if ( openq4::folder_policy::AppendNativePath( g_portableRoot.c_str(), "videos", isWin, portableDir, sizeof( portableDir ) ) ) {
			outOSDir = portableDir;
			return true;
		}
	}

	const char *videosDir = Sys_DefaultVideosPath();
	if ( videosDir != NULL && videosDir[0] != '\0' && openq4::folder_policy::IsSafeAbsoluteOSPath( videosDir ) ) {
		outOSDir = UserStorage_NormalizeDir( videosDir );
		return true;
	}

	outOSDir = saveFallback;
	return !outOSDir.IsEmpty();
}

void UserStorage_NotifyCaptureSaved(
	bool isVideo,
	const char *osPath,
	const char *displayName,
	const unsigned char *rgbBottomUp,
	int width,
	int height,
	const unsigned char *pngData,
	int pngBytes ) {
#if defined( ID_DEDICATED )
	(void)isVideo;
	(void)osPath;
	(void)displayName;
	(void)rgbBottomUp;
	(void)width;
	(void)height;
	(void)pngData;
	(void)pngBytes;
#else
	if ( !isVideo && r_screenshotCopyClipboard.GetBool() && rgbBottomUp != NULL && width > 0 && height > 0 ) {
		if ( Sys_SetClipboardImage( rgbBottomUp, width, height, pngData, pngBytes ) ) {
			common->DPrintf( "Screenshot copied to clipboard (%dx%d)\n", width, height );
		}
	}

	if ( !isVideo && r_screenshotSound.GetBool() && soundSystem != NULL ) {
		idSoundWorld *world = soundSystem->GetPlayingSoundWorld();
		if ( world != NULL ) {
			world->PlayShaderDirectly( "main_menu_selection", 1 );
		}
	}

	if ( r_screenshotNotice.GetBool() ) {
		Session_NotifyCaptureSaved( isVideo, osPath != NULL ? osPath : "", displayName != NULL ? displayName : "" );
	}
#endif
}
