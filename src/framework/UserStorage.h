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
