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

#ifndef __USER_STORAGE_H__
#define __USER_STORAGE_H__

#include "../idlib/precompiled.h"

// Engine-owned CVars controlling user-facing capture locations and screenshot UX.
extern idCVar fs_portable;
extern idCVar fs_portableActive;
extern idCVar fs_screenshotPath;
extern idCVar fs_videoPath;
extern idCVar r_screenshotNaming;
extern idCVar r_screenshotCopyClipboard;
extern idCVar r_screenshotSound;
extern idCVar r_screenshotNotice;

// Called by idFileSystemLocal::Init() once fs_savepath / fs_cachepath / portable
// mode have been resolved. Also informs the Windows crash handler of the active
// crash directory so dumps sit beside baseoq4/logs/fatal.log.
void UserStorage_NoteFilesystemInit( bool cliSavePathOverride, bool portableActive, const char *portableRoot );

// Registers the `paths` and `open*Folder` console commands (called during Session::Init).
void UserStorage_InitCommands( void );

bool UserStorage_IsPortableActive( void );
bool UserStorage_HasCliSavePathOverride( void );
bool UserStorage_CanOpenFileManager( void );
bool UserStorage_CanBrowseDirectory( void );

enum userStorageBrowseTag_t {
	USER_STORAGE_BROWSE_NONE = 0,
	USER_STORAGE_BROWSE_SCREENSHOTS = 1,
	USER_STORAGE_BROWSE_VIDEOS = 2
};

struct userStorageInfo_t {
	idStr	saveRoot;
	idStr	cacheRoot;
	idStr	screenshotsDir;
	idStr	videosDir;
	idStr	savesDir;
	idStr	demosDir;
	idStr	configDir;
	idStr	logsDir;
	idStr	crashesDir;
	int		storageMode;		// 0 = standard, 1 = portable, 2 = cli fs_savepath
	int		screenshotMode;		// 0 = system, 1 = savepath, 2 = custom
	int		videoMode;			// 0 = system, 1 = savepath, 2 = custom
	uint64_t cacheBytes;
	bool	canOpenFileManager;
	bool	canBrowseDirectory;
};

struct userStorageCacheClearResult_t {
	int			filesRemoved;
	int			filesSkipped;
	uint64_t	bytesFreed;
};

// cacheBytes is the last measured size; remeasureCache walks the cache again.
// The first call, and the first after UserStorage_ClearCache, always measures.
void UserStorage_GetInfo( userStorageInfo_t &outInfo, bool remeasureCache = false );
bool UserStorage_SetScreenshotPathMode( int mode );
bool UserStorage_SetVideoPathMode( int mode );
// Take a folder picker result (UTF-8) and store it as an engine OS path; false
// for an unsafe path or one the system code page cannot represent.
bool UserStorage_SetCustomScreenshotPath( const char *pickedPath );
bool UserStorage_SetCustomVideoPath( const char *pickedPath );
bool UserStorage_OpenFolderByKind( const char *kind );
// Walks the generated/ trees under fs_cachepath and fs_savepath (never
// throws) and remembers the result for UserStorage_GetInfo.
uint64_t UserStorage_MeasureCacheBytes( void );
bool UserStorage_ClearCache( userStorageCacheClearResult_t &outResult );
// A shortened UTF-8 form of an engine OS path, for display.
idStr UserStorage_FormatShortPath( const char *osPath, int maxChars );
idStr UserStorage_FormatBytes( uint64_t bytes );

// Engine OS paths are ANSI code page text on Windows (what the CRT and
// Sys_ConvertWideToWindowsPath use) and UTF-8 elsewhere; the UI, SDL and the
// folder picker use UTF-8. Both return false, with an empty result, when the
// text has no exact form in the other encoding.
bool UserStorage_OSPathToUtf8( const char *osPath, idStr &outUtf8 );
bool UserStorage_Utf8ToOSPath( const char *utf8, idStr &outOSPath );

// Resolves where interactive screenshots land.
// When outUseVfsRelative is true, callers write a VFS-relative path under
// fs_savepath ("screenshots/<name>"), preserving CLI-isolated harness behavior.
// When false, callers write directly to outOSDir/<name> via OpenExplicitFileWrite.
bool UserStorage_ResolveScreenshotDir( idStr &outOSDir, bool &outUseVfsRelative );

// Computes the next unused target path for an interactive screenshot command.
// - outTargetPath: either "screenshots/<name>" (when outIsOSPath == false) or
//   the full OS path (when outIsOSPath == true).
// - outOSPath: always the full OS path on disk.
// - outDisplayName: short filename suitable for user-facing notices.
bool UserStorage_ResolveInteractiveScreenshotTarget(
	const char *extension,
	idStr &outTargetPath,
	idStr &outOSPath,
	idStr &outDisplayName,
	bool &outIsOSPath );

// Resolves where video recordings land (honoring fs_videoPath, portable mode,
// CLI fs_savepath isolation, and legacy com_videoFolder customizations).
bool UserStorage_ResolveVideoDir( idStr &outOSDir );

idStr UserStorage_ResolveConfigDir( void );
idStr UserStorage_ResolveSavesDir( void );
idStr UserStorage_ResolveDemosDir( void );
idStr UserStorage_ResolveLogsDir( void );
idStr UserStorage_ResolveCrashesDir( void );

// Called on the main thread after an interactive screenshot or video finishes
// writing to disk. Handles clipboard copy, subtle shutter sound, and UI notices.
void UserStorage_NotifyCaptureSaved(
	bool isVideo,
	const char *osPath,
	const char *displayName,
	const unsigned char *rgbBottomUp = NULL,
	int width = 0,
	int height = 0,
	const unsigned char *pngData = NULL,
	int pngBytes = 0 );

// Implemented in Session_menu.cpp (no-op on dedicated builds).
void Session_NotifyCaptureSaved( bool isVideo, const char *osPath, const char *displayName );

#endif /* !__USER_STORAGE_H__ */
