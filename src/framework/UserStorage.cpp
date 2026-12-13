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
#include <filesystem>
#include <string>
#include <vector>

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
// The last measured cache size. A walk stats every cached file, so the menu
// measures when its page opens and after Clear Cache, not on every refresh.
bool		g_cacheBytesKnown = false;
uint64_t	g_cacheBytes = 0;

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

#if defined( _WIN32 ) || defined( WIN32 )
// Whether byte 'index' of ANSI code page text starts a character, so that a
// '\\' there is a separator and not the trail byte of a DBCS character.
bool UserStorage_IsAnsiCharStart( const char *text, int index ) {
	int i = 0;
	while ( i < index ) {
		const bool lead = IsDBCSLeadByte( static_cast<BYTE>( text[i] ) ) != FALSE && text[i + 1] != '\0';
		i += lead ? 2 : 1;
	}
	return i == index;
}
#endif

idStr UserStorage_NormalizeDir( const char *raw ) {
	idStr dir( raw != NULL ? raw : "" );
	dir.StripLeading( ' ' );
	dir.StripTrailing( ' ' );
#if defined( _WIN32 ) || defined( WIN32 )
	// '/' is never a DBCS trail byte, so this byte-wise pass is safe
	dir.SlashesToBackSlashes();
	while ( dir.Length() > 3 && dir[dir.Length() - 1] == '\\' &&
		UserStorage_IsAnsiCharStart( dir.c_str(), dir.Length() - 1 ) ) {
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

bool UserStorage_OpenResolvedFolder( const char *label, const idStr &osDir, bool createIfMissing ) {
	if ( !UserStorage_CanOpenFileManager() ) {
		common->Printf( "%s: %s (opening the desktop file manager is unavailable in this mode)\n", label, osDir.c_str() );
		return false;
	}
	if ( osDir.IsEmpty() ) {
		common->Warning( "%s: path is unavailable", label );
		return false;
	}
	if ( createIfMissing ) {
		UserStorage_EnsureDirectoryExists( osDir.c_str() );
	}
	if ( Sys_OpenDirectory( osDir.c_str() ) ) {
		common->Printf( "Opened %s: %s\n", label, osDir.c_str() );
		return true;
	}
	common->Warning( "Could not open %s: %s", label, osDir.c_str() );
	return false;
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

void UserStorage_ClearCache_f( const idCmdArgs &args ) {
	(void)args;
	userStorageCacheClearResult_t result;
	UserStorage_ClearCache( result );
	// files it could not remove are still cache, so only nothing at all is empty
	if ( result.filesRemoved <= 0 && result.filesSkipped <= 0 ) {
		common->Printf( "openQ4 cache is already empty.\n" );
		return;
	}
	const idStr freedStr = UserStorage_FormatBytes( result.bytesFreed );
	if ( result.filesSkipped > 0 ) {
		common->Printf( "Cleared %d cache file(s) (%s freed; %d in-use file(s) skipped).\n",
			result.filesRemoved, freedStr.c_str(), result.filesSkipped );
	} else {
		common->Printf( "Cleared %d cache file(s) (%s freed).\n",
			result.filesRemoved, freedStr.c_str() );
	}
}

// Engine OS paths are the bytes the CRT's fopen takes: the narrow constructor
// reads them the same way (the ANSI code page on Windows, a byte copy elsewhere).
std::filesystem::path UserStorage_OSPathToPath( const char *osPath ) {
	if ( osPath == NULL || osPath[0] == '\0' ) {
		return std::filesystem::path();
	}
	return std::filesystem::path( osPath );
}

// The generated/ trees under fs_cachepath and under fs_savepath: 0.15.0 wrote
// the image, shader and sound caches to the save folder, and the level-load,
// animation and Vulkan pipeline caches still write there. Every file in them
// is regenerable. When both roots are the same folder it is listed once.
void UserStorage_CollectCacheGeneratedDirs( idStrList &outDirs ) {
	outDirs.Clear();
	if ( cvarSystem == NULL ) {
		return;
	}
#if defined( _WIN32 ) || defined( WIN32 )
	const bool isWin = true;
#else
	const bool isWin = false;
#endif
	const char *const roots[] = {
		cvarSystem->GetCVarString( "fs_cachepath" ),
		cvarSystem->GetCVarString( "fs_savepath" )
	};
	const char *const candidates[] = {
		OPENQ4_GAMEDIR,
		BASE_GAMEDIR,
		"q4xbase",
		UserStorage_ActiveGameDir()
	};
	for ( int r = 0; r < static_cast<int>( sizeof( roots ) / sizeof( roots[0] ) ); ++r ) {
		const char *root = roots[r];
		if ( root == NULL || root[0] == '\0' || !openq4::folder_policy::IsSafeAbsoluteOSPath( root ) ) {
			continue;
		}
		for ( int i = 0; i < static_cast<int>( sizeof( candidates ) / sizeof( candidates[0] ) ); ++i ) {
			const char *gameDir = candidates[i];
			if ( gameDir == NULL || gameDir[0] == '\0' ) {
				continue;
			}
			char gamePath[openq4::folder_policy::MAX_OS_PATH_BYTES];
			char genPath[openq4::folder_policy::MAX_OS_PATH_BYTES];
			if ( !openq4::folder_policy::AppendNativePath( root, gameDir, isWin, gamePath, sizeof( gamePath ) ) ||
				 !openq4::folder_policy::AppendNativePath( gamePath, "generated", isWin, genPath, sizeof( genPath ) ) ) {
				continue;
			}
			const idStr normalized = UserStorage_NormalizeDir( genPath );
			bool duplicate = false;
			for ( int j = 0; j < outDirs.Num(); ++j ) {
				if ( outDirs[j].Icmp( normalized ) == 0 ) {
					duplicate = true;
					break;
				}
			}
			if ( !duplicate ) {
				outDirs.Append( normalized );
			}
		}
	}
}

int UserStorage_CaptureModeIndex( const char *configured ) {
	const openq4::folder_policy::CapturePathMode mode = openq4::folder_policy::ParseCapturePathMode( configured );
	if ( mode == openq4::folder_policy::CapturePathMode::Custom ) {
		return 2;
	}
	if ( mode == openq4::folder_policy::CapturePathMode::SavePath ) {
		return 1;
	}
	return 0;
}

#if defined( _WIN32 ) || defined( WIN32 )
// Converts text between two code pages through UTF-16. An ANSI target must
// take every character exactly: no best-fit substitute, no default character.
bool UserStorage_ConvertCodePage( const char *text, UINT fromCodePage, UINT toCodePage, idStr &out ) {
	if ( text == NULL || text[0] == '\0' ) {
		out.Clear();
		return true;
	}
	if ( fromCodePage == toCodePage ) {
		const idStr copy( text );
		out = copy;
		return true;
	}
	const int wideLen = MultiByteToWideChar( fromCodePage, MB_ERR_INVALID_CHARS, text, -1, NULL, 0 );
	if ( wideLen <= 0 ) {
		out.Clear();
		return false;
	}
	std::wstring wide( static_cast<size_t>( wideLen ), L'\0' );
	if ( MultiByteToWideChar( fromCodePage, MB_ERR_INVALID_CHARS, text, -1, &wide[0], wideLen ) <= 0 ) {
		out.Clear();
		return false;
	}
	// UTF-8 takes no default-character arguments and encodes any UTF-16 that a
	// successful decode produced
	const bool toUtf8 = ( toCodePage == CP_UTF8 );
	const DWORD flags = toUtf8 ? 0 : WC_NO_BEST_FIT_CHARS;
	BOOL usedDefault = FALSE;
	const int bytes = WideCharToMultiByte( toCodePage, flags, wide.c_str(), -1, NULL, 0, NULL, toUtf8 ? NULL : &usedDefault );
	if ( bytes <= 0 || usedDefault ) {
		out.Clear();
		return false;
	}
	std::string narrow( static_cast<size_t>( bytes ), '\0' );
	if ( WideCharToMultiByte( toCodePage, flags, wide.c_str(), -1, &narrow[0], bytes, NULL, toUtf8 ? NULL : &usedDefault ) <= 0 ||
		 usedDefault ) {
		out.Clear();
		return false;
	}
	out = narrow.c_str();
	return true;
}
#endif

} // namespace

bool UserStorage_OSPathToUtf8( const char *osPath, idStr &outUtf8 ) {
#if defined( _WIN32 ) || defined( WIN32 )
	return UserStorage_ConvertCodePage( osPath, GetACP(), CP_UTF8, outUtf8 );
#else
	const idStr copy( osPath != NULL ? osPath : "" );
	outUtf8 = copy;
	return true;
#endif
}

bool UserStorage_Utf8ToOSPath( const char *utf8, idStr &outOSPath ) {
#if defined( _WIN32 ) || defined( WIN32 )
	return UserStorage_ConvertCodePage( utf8, CP_UTF8, GetACP(), outOSPath );
#else
	const idStr copy( utf8 != NULL ? utf8 : "" );
	outOSPath = copy;
	return true;
#endif
}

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
	cmdSystem->AddCommand( "clearCache", UserStorage_ClearCache_f, CMD_FL_SYSTEM, "removes regenerable cache files from the generated folders under fs_cachepath and fs_savepath" );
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

bool UserStorage_CanBrowseDirectory( void ) {
#if defined( ID_DEDICATED )
	return false;
#else
	if ( !UserStorage_CanOpenFileManager() ) {
		return false;
	}
	return Sys_CanBrowseDirectory();
#endif
}

uint64_t UserStorage_MeasureCacheBytes( void ) {
	idStrList genDirs;
	UserStorage_CollectCacheGeneratedDirs( genDirs );
	uint64_t totalBytes = 0;
	for ( int i = 0; i < genDirs.Num(); ++i ) {
		// a path the code page cannot convert, or a walk that throws, counts nothing
		try {
			std::error_code ec;
			const std::filesystem::path root = UserStorage_OSPathToPath( genDirs[i].c_str() );
			const std::filesystem::file_status rootStatus = std::filesystem::symlink_status( root, ec );
			if ( ec || !std::filesystem::is_directory( rootStatus ) || std::filesystem::is_symlink( rootStatus ) ) {
				continue;
			}
			uint64_t rootBytes = 0;
			std::filesystem::recursive_directory_iterator it( root, std::filesystem::directory_options::skip_permission_denied, ec );
			const std::filesystem::recursive_directory_iterator end;
			while ( !ec && it != end ) {
				// the entry's cached type and size; a link is never a regular file here
				std::error_code stEc;
				const std::filesystem::file_status st = it->symlink_status( stEc );
				if ( !stEc && std::filesystem::is_regular_file( st ) ) {
					const uintmax_t sz = it->file_size( stEc );
					if ( !stEc ) {
						rootBytes += static_cast<uint64_t>( sz );
					}
				}
				it.increment( ec );
			}
			totalBytes += rootBytes;
		} catch ( const std::exception & ) {
		}
	}
	g_cacheBytes = totalBytes;
	g_cacheBytesKnown = true;
	return totalBytes;
}

bool UserStorage_ClearCache( userStorageCacheClearResult_t &outResult ) {
	outResult.filesRemoved = 0;
	outResult.filesSkipped = 0;
	outResult.bytesFreed = 0;
	g_cacheBytesKnown = false;

	idStrList genDirs;
	UserStorage_CollectCacheGeneratedDirs( genDirs );
	for ( int i = 0; i < genDirs.Num(); ++i ) {
		// a root that cannot be converted or walked is left alone and reported as skipped
		try {
			std::error_code ec;
			const std::filesystem::path root = UserStorage_OSPathToPath( genDirs[i].c_str() );
			const std::filesystem::file_status rootStatus = std::filesystem::symlink_status( root, ec );
			if ( ec || !std::filesystem::is_directory( rootStatus ) || std::filesystem::is_symlink( rootStatus ) ) {
				continue;
			}
			std::vector<std::filesystem::path> filesToRemove;
			std::vector<uintmax_t> fileBytes;
			std::vector<std::filesystem::path> dirsToPrune;
			std::filesystem::recursive_directory_iterator it( root, std::filesystem::directory_options::skip_permission_denied, ec );
			const std::filesystem::recursive_directory_iterator end;
			while ( !ec && it != end ) {
				std::error_code stEc;
				const std::filesystem::file_status st = it->symlink_status( stEc );
				if ( !stEc && !std::filesystem::is_symlink( st ) ) {
					if ( std::filesystem::is_regular_file( st ) ) {
						std::error_code szEc;
						const uintmax_t sz = it->file_size( szEc );
						filesToRemove.push_back( it->path() );
						fileBytes.push_back( szEc ? 0 : sz );
					} else if ( std::filesystem::is_directory( st ) ) {
						dirsToPrune.push_back( it->path() );
					}
				}
				it.increment( ec );
			}

			for ( size_t f = 0; f < filesToRemove.size(); ++f ) {
				std::error_code rmEc;
				if ( std::filesystem::remove( filesToRemove[f], rmEc ) && !rmEc ) {
					outResult.filesRemoved++;
					outResult.bytesFreed += static_cast<uint64_t>( fileBytes[f] );
				} else {
					outResult.filesSkipped++;
				}
			}

			for ( size_t d = dirsToPrune.size(); d > 0; --d ) {
				std::error_code rmEc;
				(void)std::filesystem::remove( dirsToPrune[d - 1], rmEc );
			}
		} catch ( const std::exception & ) {
			outResult.filesSkipped++;
		}
	}
	return true;
}

idStr UserStorage_FormatShortPath( const char *osPath, int maxChars ) {
	if ( osPath == NULL || osPath[0] == '\0' ) {
		return "";
	}
	// Display text is UTF-8. A path the code page cannot decode shows '?' for
	// its non-ASCII bytes rather than invalid text.
	const idStr osNormalized = UserStorage_NormalizeDir( osPath );
	idStr normalized;
	if ( !UserStorage_OSPathToUtf8( osNormalized.c_str(), normalized ) ) {
		normalized = osNormalized;
		for ( int i = 0; i < normalized.Length(); ++i ) {
			if ( static_cast<unsigned char>( normalized[i] ) >= 0x80 ) {
				normalized[i] = '?';
			}
		}
	}
	const int len = normalized.Length();
	if ( maxChars < 12 || len <= maxChars ) {
		return normalized;
	}
	// Prefer keeping the last two path components preceded by "..." so players
	// immediately recognize e.g. "...\Pictures\openQ4" or ".../openQ4/screenshots".
	int slashes = 0;
	int cutPos = len;
	for ( int i = len - 1; i >= 0; --i ) {
		if ( normalized[i] == '/' || normalized[i] == '\\' ) {
			slashes++;
			if ( slashes == 2 ) {
				cutPos = i;
				break;
			}
		}
	}
	if ( cutPos > 0 && cutPos < len && ( 3 + ( len - cutPos ) ) <= maxChars ) {
		return idStr( "..." ) + normalized.Mid( cutPos, len - cutPos );
	}
	// the tail starts on a character, never inside a UTF-8 sequence
	int tailStart = len - ( maxChars - 3 );
	while ( tailStart < len && ( static_cast<unsigned char>( normalized[tailStart] ) & 0xC0 ) == 0x80 ) {
		++tailStart;
	}
	return idStr( "..." ) + normalized.Mid( tailStart, len - tailStart );
}

idStr UserStorage_FormatBytes( uint64_t bytes ) {
	if ( bytes == 0 ) {
		return "0 MB";
	}
	if ( bytes < 1024ull * 1024ull ) {
		const double kb = static_cast<double>( bytes ) / 1024.0;
		return va( "%.0f KB", kb < 1.0 ? 1.0 : kb );
	}
	if ( bytes < 1024ull * 1024ull * 1024ull ) {
		const double mb = static_cast<double>( bytes ) / ( 1024.0 * 1024.0 );
		return va( "%.1f MB", mb );
	}
	const double gb = static_cast<double>( bytes ) / ( 1024.0 * 1024.0 * 1024.0 );
	return va( "%.2f GB", gb );
}

void UserStorage_GetInfo( userStorageInfo_t &outInfo, bool remeasureCache ) {
	outInfo.saveRoot = UserStorage_NormalizeDir( cvarSystem != NULL ? cvarSystem->GetCVarString( "fs_savepath" ) : "" );
	outInfo.cacheRoot = UserStorage_NormalizeDir( cvarSystem != NULL ? cvarSystem->GetCVarString( "fs_cachepath" ) : "" );

	bool vfsRel = false;
	UserStorage_ResolveScreenshotDir( outInfo.screenshotsDir, vfsRel );
	UserStorage_ResolveVideoDir( outInfo.videosDir );
	outInfo.savesDir = UserStorage_ResolveSavesDir();
	outInfo.demosDir = UserStorage_ResolveDemosDir();
	outInfo.configDir = UserStorage_ResolveConfigDir();
	outInfo.logsDir = UserStorage_ResolveLogsDir();
	outInfo.crashesDir = UserStorage_ResolveCrashesDir();

	outInfo.storageMode = g_portableActive ? 1 : ( g_cliSavePathOverride ? 2 : 0 );
	const openq4::folder_policy::CapturePathMode rawShotMode =
		openq4::folder_policy::ParseCapturePathMode( fs_screenshotPath.GetString() );
	if ( rawShotMode == openq4::folder_policy::CapturePathMode::System ) {
		outInfo.screenshotMode = vfsRel ? 1 : 0;
	} else {
		outInfo.screenshotMode = UserStorage_CaptureModeIndex( fs_screenshotPath.GetString() );
	}
	const openq4::folder_policy::CapturePathMode rawVideoMode =
		openq4::folder_policy::ParseCapturePathMode( fs_videoPath.GetString() );
	if ( rawVideoMode == openq4::folder_policy::CapturePathMode::System ) {
		const idStr saveVideosDir = UserStorage_SavePathSubdir( UserStorage_ActiveGameDir(), "videos" );
		outInfo.videoMode = ( outInfo.videosDir.Icmp( saveVideosDir ) == 0 ) ? 1 : 0;
	} else {
		outInfo.videoMode = UserStorage_CaptureModeIndex( fs_videoPath.GetString() );
	}
	outInfo.cacheBytes = ( remeasureCache || !g_cacheBytesKnown ) ? UserStorage_MeasureCacheBytes() : g_cacheBytes;
	outInfo.canOpenFileManager = UserStorage_CanOpenFileManager();
	outInfo.canBrowseDirectory = UserStorage_CanBrowseDirectory();
}

bool UserStorage_SetScreenshotPathMode( int mode ) {
	if ( mode == 0 ) {
		fs_screenshotPath.SetString( "system" );
		return true;
	}
	if ( mode == 1 ) {
		fs_screenshotPath.SetString( "savepath" );
		return true;
	}
	if ( mode == 2 ) {
		// If already a valid custom path, keep it; otherwise let caller trigger a folder picker.
		return openq4::folder_policy::ParseCapturePathMode( fs_screenshotPath.GetString() ) == openq4::folder_policy::CapturePathMode::Custom;
	}
	return false;
}

bool UserStorage_SetVideoPathMode( int mode ) {
	if ( mode == 0 ) {
		fs_videoPath.SetString( "system" );
		return true;
	}
	if ( mode == 1 ) {
		fs_videoPath.SetString( "savepath" );
		return true;
	}
	if ( mode == 2 ) {
		return openq4::folder_policy::ParseCapturePathMode( fs_videoPath.GetString() ) == openq4::folder_policy::CapturePathMode::Custom;
	}
	return false;
}

// A folder picker result is UTF-8 and the capture CVars hold engine OS paths.
// A folder the ANSI code page cannot name exactly is refused, never stored
// under a substitute name.
static bool UserStorage_PickedFolderToOSPath( const char *cvarName, const char *pickedPath, idStr &outOSPath ) {
	outOSPath.Clear();
	if ( pickedPath == NULL || pickedPath[0] == '\0' ) {
		common->Warning( "%s: rejected empty folder path", cvarName );
		return false;
	}
	idStr osPath;
	if ( !UserStorage_Utf8ToOSPath( pickedPath, osPath ) ) {
		common->Warning( "%s: rejected a folder whose name the system code page cannot represent", cvarName );
		return false;
	}
	if ( osPath.IsEmpty() || !openq4::folder_policy::IsSafeAbsoluteOSPath( osPath.c_str() ) ) {
		common->Warning( "%s: rejected unsafe folder path", cvarName );
		return false;
	}
	outOSPath = UserStorage_NormalizeDir( osPath.c_str() );
	return true;
}

bool UserStorage_SetCustomScreenshotPath( const char *pickedPath ) {
	idStr clean;
	if ( !UserStorage_PickedFolderToOSPath( "fs_screenshotPath", pickedPath, clean ) ) {
		return false;
	}
	fs_screenshotPath.SetString( clean.c_str() );
	return true;
}

bool UserStorage_SetCustomVideoPath( const char *pickedPath ) {
	idStr clean;
	if ( !UserStorage_PickedFolderToOSPath( "fs_videoPath", pickedPath, clean ) ) {
		return false;
	}
	fs_videoPath.SetString( clean.c_str() );
	return true;
}

bool UserStorage_OpenFolderByKind( const char *kind ) {
	if ( kind == NULL || kind[0] == '\0' ) {
		return false;
	}
	if ( idStr::Icmp( kind, "screenshots" ) == 0 ) {
		idStr dir;
		bool vfsRel = false;
		UserStorage_ResolveScreenshotDir( dir, vfsRel );
		return UserStorage_OpenResolvedFolder( "screenshots folder", dir, true );
	}
	if ( idStr::Icmp( kind, "videos" ) == 0 ) {
		idStr dir;
		UserStorage_ResolveVideoDir( dir );
		return UserStorage_OpenResolvedFolder( "videos folder", dir, true );
	}
	if ( idStr::Icmp( kind, "saves" ) == 0 ) {
		return UserStorage_OpenResolvedFolder( "saves folder", UserStorage_ResolveSavesDir(), true );
	}
	if ( idStr::Icmp( kind, "demos" ) == 0 ) {
		return UserStorage_OpenResolvedFolder( "demos folder", UserStorage_ResolveDemosDir(), true );
	}
	if ( idStr::Icmp( kind, "config" ) == 0 ) {
		return UserStorage_OpenResolvedFolder( "config folder", UserStorage_ResolveConfigDir(), true );
	}
	if ( idStr::Icmp( kind, "logs" ) == 0 ) {
		return UserStorage_OpenResolvedFolder( "logs folder", UserStorage_ResolveLogsDir(), true );
	}
	if ( idStr::Icmp( kind, "crashes" ) == 0 ) {
		return UserStorage_OpenResolvedFolder( "crashes folder", UserStorage_ResolveCrashesDir(), true );
	}
	return false;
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
