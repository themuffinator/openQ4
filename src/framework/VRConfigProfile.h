/*
===========================================================================

openQ4 VR vs. flatscreen sparse configuration profile manager.
Copyright (C) 2026 DarkMatter Productions

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __VR_CONFIG_PROFILE_H__
#define __VR_CONFIG_PROFILE_H__

class idFile;
class idCVar;
class idStr;

extern idCVar vr_separateConfig;

#define VR_CONFIG_FILE		"openQ4_vr.cfg"
#define VR_AUTOEXEC_FILE	"autoexec_vr.cfg"

// Registers vr_profile console command; safe on dedicated servers (no-op).
void	VRConfigProfile_InitCommands( void );

// Called once during Common::Init() after openQ4Config.cfg and autoexec.cfg
// have executed. Captures the desktop baseline and, when VR is active at boot
// (and vr_separateConfig is enabled), applies openQ4_vr.cfg (or first-time VR
// comfort defaults) plus optional autoexec_vr.cfg.
void	VRConfigProfile_InitFromStartup( bool vrActiveAtBoot );

// Synchronizes the active profile state with live VR session activity and
// vr_separateConfig (called from Session_UpdateVR on the main thread).
void	VRConfigProfile_SyncActiveState( void );

// True while the sparse VR profile overlay is actively engaged.
bool	VRConfigProfile_IsActive( void );

// Prevents transient vid_restart / renderer-reload session teardowns from
// spuriously flipping back to the desktop profile while VR is active.
void	VRConfigProfile_SetRendererRestarting( bool restarting );

// Flushes openQ4_vr.cfg cleanly during shutdown if the VR profile is active.
void	VRConfigProfile_FlushBeforeShutdown( void );

// Writes the sparse VR overlay (JOY1..JOY32 binds + VR-scoped archived CVars)
// to the supplied checked memory sink.
void	VRConfigProfile_WriteOverlay( idFile *f );

// Callbacks used by WriteConfigToFileChecked(CONFIG_FILE) while the VR profile
// is active so openQ4Config.cfg preserves the desktop baseline for VR-scoped
// CVars and JOY1..JOY32 binds while still saving all shared settings live.
bool	VRConfigProfile_ResolveBaseConfigCVar( const char *name, const char *liveValue, idStr &outValue );
const char *VRConfigProfile_ResolveBaseConfigKey( int keyNum, const char *liveBinding );

// User/UI actions: copy desktop baseline into VR profile or reset VR profile
// back to desktop baseline + safe first-time VR defaults.
bool	VRConfigProfile_CopyDesktopToVR( void );
bool	VRConfigProfile_ResetVRProfile( void );

// Returns true when openQ4_vr.cfg exists on disk under the active save root.
bool	VRConfigProfile_HasSavedOverlayFile( void );

// Monotonic revision bumped whenever the VR profile enters, leaves, writes,
// copies, or resets so UI status labels stay synchronized without per-frame I/O.
unsigned int VRConfigProfile_GetRevision( void );

#endif /* !__VR_CONFIG_PROFILE_H__ */
