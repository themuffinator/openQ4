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

#include "../idlib/precompiled.h"
#pragma hdrstop

#include "VRConfigProfile.h"
#include "VRConfigProfilePolicy.h"
#include "VRSystem.h"
#include "VRSystemLocal.h"
#include "KeyInput.h"

#include <array>
#include <string>

idCVar vr_separateConfig( "vr_separateConfig", "1", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,
	"1 = keep VR graphics, renderer, audio device, comfort settings and JOY* controller binds in openQ4_vr.cfg separate from flatscreen openQ4Config.cfg; 0 = share one config across VR and desktop" );

extern bool Common_HasStartupVariable( const char *match );
extern bool Common_ReadSettingsFile( const char *filename, std::string &outBytes );
extern bool Common_WriteVRConfigOverlayOnly( std::string &error );
extern bool Common_RemoveVRConfigOverlayFile( std::string &error );
extern bool CVar_ReadDefault( const char *name, idStr &output );
extern bool UI_SettingsBlocksConfigWrite();

namespace {

constexpr int kJoyKeyCount = 32;

// KeyInput.h places K_GRAVE_A = 224 between K_JOY27 and K_JOY28; enumerate
// K_JOY1..K_JOY32 explicitly rather than assuming contiguous integer values.
constexpr std::array<int, kJoyKeyCount> kJoyKeyNums = {
	K_JOY1,  K_JOY2,  K_JOY3,  K_JOY4,  K_JOY5,  K_JOY6,  K_JOY7,  K_JOY8,
	K_JOY9,  K_JOY10, K_JOY11, K_JOY12, K_JOY13, K_JOY14, K_JOY15, K_JOY16,
	K_JOY17, K_JOY18, K_JOY19, K_JOY20, K_JOY21, K_JOY22, K_JOY23, K_JOY24,
	K_JOY25, K_JOY26, K_JOY27, K_JOY28, K_JOY29, K_JOY30, K_JOY31, K_JOY32,
};

int FindVRScopedJoyIndex( int keyNum ) {
	for ( int j = 0; j < kJoyKeyCount; ++j ) {
		if ( kJoyKeyNums[static_cast<size_t>( j )] == keyNum ) {
			return j;
		}
	}
	return -1;
}

struct vrDesktopCVarSnapshot_t {
	bool			existed = false;
	std::string		value;
};

struct vrDesktopBaseline_t {
	bool valid = false;
	std::array<vrDesktopCVarSnapshot_t, openq4::vr_profile::kVRScopedCVars.size()> cvars;
	std::array<std::string, kJoyKeyCount> joyBinds;
};

vrDesktopBaseline_t		g_desktopBaseline;
std::array<bool, openq4::vr_profile::kVRScopedCVars.size()> g_startupPinnedCVars{};
bool					g_vrProfileActive = false;
bool					g_rendererRestarting = false;
bool					g_simulatedVRActive = false;
bool					g_startupCaptured = false;
unsigned int			g_vrProfileRevision = 1;

#ifndef ID_DEDICATED
// The profile outlasts a headset session that stopped while VR is still
// wanted (a device restart, a session recovery, a slow first start) for this
// long. It is counted in synchronized frames, at most one step per sync, so
// a long load or the startup before the first sync does not use it up.
constexpr unsigned int	kVRProfileHoldMsec = 10000;
constexpr unsigned int	kVRProfileHoldStepMsec = 1000;
unsigned int			g_vrHoldElapsedMsec = 0;
unsigned int			g_vrLastSyncMsec = 0;
bool					g_vrLastSyncValid = false;

void RestartVRProfileHold( void ) {
	g_vrHoldElapsedMsec = 0;
	g_vrLastSyncValid = false;
}
#endif

int FindVRScopedCVarIndex( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return -1;
	}
	for ( size_t i = 0; i < openq4::vr_profile::kVRScopedCVars.size(); ++i ) {
		if ( idStr::Icmp( name, openq4::vr_profile::kVRScopedCVars[i] ) == 0 ) {
			return static_cast<int>( i );
		}
	}
	return -1;
}

bool IsStartupPinnedCVar( const char *name ) {
	if ( Common_HasStartupVariable( name ) ) {
		return true;
	}
	const int idx = FindVRScopedCVarIndex( name );
	return ( idx >= 0 ) && g_startupPinnedCVars[static_cast<size_t>( idx )];
}

void CaptureDesktopBaseline( void ) {
	if ( cvarSystem == NULL ) {
		return;
	}
	for ( size_t i = 0; i < openq4::vr_profile::kVRScopedCVars.size(); ++i ) {
		const char *cvarName = openq4::vr_profile::kVRScopedCVars[i];
		const idCVar *cv = cvarSystem->Find( cvarName );
		if ( cv != NULL ) {
			g_desktopBaseline.cvars[i].existed = true;
			g_desktopBaseline.cvars[i].value = cv->GetString();
		} else {
			g_desktopBaseline.cvars[i].existed = false;
			g_desktopBaseline.cvars[i].value.clear();
		}
	}
	for ( int j = 0; j < kJoyKeyCount; ++j ) {
		const char *binding = idKeyInput::GetBinding( kJoyKeyNums[static_cast<size_t>( j )] );
		g_desktopBaseline.joyBinds[j] = ( binding != NULL ) ? binding : "";
	}
	g_desktopBaseline.valid = true;
}

void ApplyDesktopBaselineToLive( bool skipStartupVars ) {
	if ( !g_desktopBaseline.valid || cvarSystem == NULL ) {
		return;
	}
	for ( size_t i = 0; i < openq4::vr_profile::kVRScopedCVars.size(); ++i ) {
		const char *cvarName = openq4::vr_profile::kVRScopedCVars[i];
		if ( skipStartupVars && IsStartupPinnedCVar( cvarName ) ) {
			continue;
		}
		if ( g_desktopBaseline.cvars[i].existed ) {
			cvarSystem->SetCVarString( cvarName, g_desktopBaseline.cvars[i].value.c_str(), CVAR_ARCHIVE );
		} else {
			idStr defaultValue;
			if ( CVar_ReadDefault( cvarName, defaultValue ) ) {
				cvarSystem->SetCVarString( cvarName, defaultValue.c_str(), CVAR_ARCHIVE );
			}
		}
	}
	for ( int j = 0; j < kJoyKeyCount; ++j ) {
		idKeyInput::SetBinding( kJoyKeyNums[static_cast<size_t>( j )], g_desktopBaseline.joyBinds[j].c_str() );
	}
}

void ApplyFirstTimeVRDefaults( bool skipStartupVars ) {
	if ( cvarSystem == NULL ) {
		return;
	}
	for ( const openq4::vr_profile::FirstTimeVRDefault &def : openq4::vr_profile::kFirstTimeVRDefaults ) {
		if ( skipStartupVars && IsStartupPinnedCVar( def.name ) ) {
			continue;
		}
		cvarSystem->SetCVarString( def.name, def.value, CVAR_ARCHIVE );
	}
}

void ApplyParsedVRConfig( const openq4::vr_profile::ParsedVRConfig &parsed, bool skipStartupVars ) {
	if ( cvarSystem == NULL ) {
		return;
	}
	for ( const openq4::vr_profile::ParsedCVarEntry &entry : parsed.cvars ) {
		if ( skipStartupVars && IsStartupPinnedCVar( entry.name.c_str() ) ) {
			continue;
		}
		cvarSystem->SetCVarString( entry.name.c_str(), entry.value.c_str(), CVAR_ARCHIVE );
	}
	for ( const openq4::vr_profile::ParsedJoyBindEntry &bind : parsed.joyBinds ) {
		if ( bind.joyNumber >= 1 && bind.joyNumber <= kJoyKeyCount ) {
			idKeyInput::SetBinding( kJoyKeyNums[static_cast<size_t>( bind.joyNumber - 1 )], bind.binding.c_str() );
		}
	}
}

void TriggerAudioRestartIfDeviceChanged( const idStr &beforeDevice ) {
#ifndef ID_DEDICATED
	if ( cvarSystem == NULL || cmdSystem == NULL ) {
		return;
	}
	const char *afterDevice = cvarSystem->GetCVarString( "s_deviceName" );
	if ( afterDevice != NULL && idStr::Icmp( beforeDevice.c_str(), afterDevice ) != 0 ) {
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "s_restart\n" );
	}
#else
	(void)beforeDevice;
#endif
}

void EnterVRProfile( bool isStartup ) {
#ifdef ID_DEDICATED
	(void)isStartup;
	return;
#else
	if ( g_vrProfileActive || !vr_separateConfig.GetBool() || cvarSystem == NULL ) {
		return;
	}

	const idStr beforeDevice = cvarSystem->GetCVarString( "s_deviceName" );
	CaptureDesktopBaseline();

	std::string overlayText;
	const bool hadOverlay = Common_ReadSettingsFile( VR_CONFIG_FILE, overlayText );
	if ( hadOverlay ) {
		const openq4::vr_profile::ParsedVRConfig parsed = openq4::vr_profile::ParseVRConfigText( overlayText );
		ApplyParsedVRConfig( parsed, true );
		common->Printf( "VR_PROFILE enter source=%s cvars=%zu joyBinds=%zu%s\n",
			VR_CONFIG_FILE, parsed.cvars.size(), parsed.joyBinds.size(),
			parsed.rejectedLines > 0 ? va( " rejected=%zu", parsed.rejectedLines ) : "" );
	} else {
		ApplyFirstTimeVRDefaults( true );
		common->Printf( "VR_PROFILE enter source=first-time-defaults\n" );
	}

	g_vrProfileActive = true;
	++g_vrProfileRevision;

	if ( fileSystem != NULL && fileSystem->IsInitialized() && cmdSystem != NULL &&
		 fileSystem->ReadFile( VR_AUTOEXEC_FILE, NULL ) >= 0 ) {
		cmdSystem->BufferCommandText( isStartup ? CMD_EXEC_APPEND : CMD_EXEC_INSERT, "exec " VR_AUTOEXEC_FILE "\n" );
		if ( isStartup ) {
			cmdSystem->ExecuteCommandBuffer();
		}
	}

	if ( isStartup && common != NULL ) {
		common->StartupVariable( NULL, false );
	}
	// the sound device is already open at the startup entry too
	TriggerAudioRestartIfDeviceChanged( beforeDevice );

	if ( !hadOverlay ) {
		cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
	}
#endif
}

void LeaveVRProfile( void ) {
#ifdef ID_DEDICATED
	return;
#else
	if ( !g_vrProfileActive || cvarSystem == NULL ) {
		return;
	}

	// Flush pending VR edits into openQ4_vr.cfg before restoring desktop baseline.
	if ( common != NULL ) {
		common->WriteConfigToFile( CONFIG_FILE );
	}

	const idStr beforeDevice = cvarSystem->GetCVarString( "s_deviceName" );
	g_vrProfileActive = false;
	++g_vrProfileRevision;

	ApplyDesktopBaselineToLive( true );
	cvarSystem->ClearModifiedFlags( CVAR_ARCHIVE );
	TriggerAudioRestartIfDeviceChanged( beforeDevice );

	common->Printf( "VR_PROFILE leave restored=desktop\n" );
#endif
}

#ifndef ID_DEDICATED
void Cmd_VRProfile_f( const idCmdArgs &args ) {
	const char *verb = ( args.Argc() > 1 ) ? args.Argv( 1 ) : "status";
	if ( idStr::Icmp( verb, "copy" ) == 0 ) {
		if ( VRConfigProfile_CopyDesktopToVR() ) {
			common->Printf( "vr_profile: copied desktop settings to %s\n", VR_CONFIG_FILE );
		} else {
			common->Warning( "vr_profile: could not copy desktop settings to %s", VR_CONFIG_FILE );
		}
		return;
	}
	if ( idStr::Icmp( verb, "reset" ) == 0 ) {
		if ( VRConfigProfile_ResetVRProfile() ) {
			common->Printf( "vr_profile: reset VR profile to safe defaults\n" );
		} else {
			common->Warning( "vr_profile: could not reset %s", VR_CONFIG_FILE );
		}
		return;
	}
	if ( idStr::Icmp( verb, "simulate" ) == 0 ) {
		const bool enable = ( args.Argc() > 2 ) ? ( atoi( args.Argv( 2 ) ) != 0 ) : !g_simulatedVRActive;
		g_simulatedVRActive = enable;
		VRConfigProfile_SyncActiveState();
		common->Printf( "vr_profile: simulate=%d active=%d separate=%d\n",
			g_simulatedVRActive ? 1 : 0, g_vrProfileActive ? 1 : 0, vr_separateConfig.GetBool() ? 1 : 0 );
		return;
	}
	const bool hasOverlay = VRConfigProfile_HasSavedOverlayFile();
	const bool hasAutoexec = ( fileSystem != NULL && fileSystem->IsInitialized() &&
		fileSystem->ReadFile( VR_AUTOEXEC_FILE, NULL ) >= 0 );
	common->Printf( "VR_PROFILE status active=%d separate=%d simulated=%d overlay=%s(%s) autoexec=%s(%s) scopedCVars=%zu\n",
		g_vrProfileActive ? 1 : 0,
		vr_separateConfig.GetBool() ? 1 : 0,
		g_simulatedVRActive ? 1 : 0,
		VR_CONFIG_FILE, hasOverlay ? "present" : "none",
		VR_AUTOEXEC_FILE, hasAutoexec ? "present" : "none",
		openq4::vr_profile::kVRScopedCVars.size() );
}
#endif

} // namespace

void VRConfigProfile_InitCommands( void ) {
#ifndef ID_DEDICATED
	if ( cmdSystem != NULL ) {
		cmdSystem->AddCommand( "vr_profile", Cmd_VRProfile_f, CMD_FL_SYSTEM,
			"inspect or manage the separate VR settings profile (status | copy | reset | simulate <0|1>)" );
	}
#endif
}

void VRConfigProfile_InitFromStartup( bool vrActiveAtBoot ) {
#ifndef ID_DEDICATED
	// InitGame runs again for reloadEngine and a game module swap, and it has
	// just executed the desktop config: an overlay entered before is not live
	if ( g_vrProfileActive ) {
		g_vrProfileActive = false;
		++g_vrProfileRevision;
	}
	for ( size_t i = 0; i < openq4::vr_profile::kVRScopedCVars.size(); ++i ) {
		g_startupPinnedCVars[i] = Common_HasStartupVariable( openq4::vr_profile::kVRScopedCVars[i] );
	}
	CaptureDesktopBaseline();
	g_startupCaptured = true;
	// A settings recovery or transaction owns the live values: the profile
	// then waits for the headset session, as a later entry does.
	if ( vrActiveAtBoot && vr_separateConfig.GetBool() && !UI_SettingsBlocksConfigWrite() ) {
		// the headset session starts frames from now; the hold keeps the
		// profile until it does
		RestartVRProfileHold();
		EnterVRProfile( true );
	}
#else
	(void)vrActiveAtBoot;
#endif
}

void VRConfigProfile_SyncActiveState( void ) {
#ifndef ID_DEDICATED
	if ( g_rendererRestarting ) {
		return;
	}
	const unsigned int now = static_cast<unsigned int>( Sys_Milliseconds() );
	const unsigned int step = g_vrLastSyncValid ? now - g_vrLastSyncMsec : 0u;
	g_vrLastSyncMsec = now;
	g_vrLastSyncValid = true;

	// IsPacing, not IsActive: a running session that shows nothing this frame
	// (the headset taken off, the runtime's own menu) is still VR in use
	const bool sessionRuns = ( vrSystem != NULL && vrSystem->IsPacing() ) || g_simulatedVRActive;
	if ( sessionRuns ) {
		g_vrHoldElapsedMsec = 0;
	} else if ( g_vrHoldElapsedMsec < kVRProfileHoldMsec ) {
		g_vrHoldElapsedMsec += Min( step, kVRProfileHoldStepMsec );
	}
	// turning VR off, or vr_separateConfig 0, leaves at once
	const bool held = g_vrProfileActive && VR_WantsRenderer() && g_vrHoldElapsedMsec < kVRProfileHoldMsec;
	const bool shouldBeActive = ( sessionRuns || held ) && vr_separateConfig.GetBool();
	if ( shouldBeActive == g_vrProfileActive ) {
		return;
	}
	// a settings transaction owns the live values and holds config writes,
	// which LeaveVRProfile needs; switch once it ends
	if ( UI_SettingsBlocksConfigWrite() ) {
		return;
	}
	if ( shouldBeActive ) {
		EnterVRProfile( false );
	} else {
		LeaveVRProfile();
	}
#endif
}

bool VRConfigProfile_IsActive( void ) {
	return g_vrProfileActive;
}

void VRConfigProfile_SetRendererRestarting( bool restarting ) {
	g_rendererRestarting = restarting;
#ifndef ID_DEDICATED
	if ( !restarting ) {
		// the headset session comes back frames after the device
		RestartVRProfileHold();
	}
#endif
}

void VRConfigProfile_FlushBeforeShutdown( void ) {
#ifndef ID_DEDICATED
	if ( g_vrProfileActive && common != NULL ) {
		common->WriteConfigToFile( CONFIG_FILE );
	}
#endif
}

void VRConfigProfile_WriteOverlay( idFile *f ) {
	if ( f == NULL || cvarSystem == NULL ) {
		return;
	}
	f->Printf( "// openQ4 VR settings profile overlay (%s)\n", VR_CONFIG_FILE );
	f->Printf( "// Shared settings remain in %s\n", CONFIG_FILE );

	for ( int j = 0; j < kJoyKeyCount; ++j ) {
		const int keyNum = kJoyKeyNums[static_cast<size_t>( j )];
		const char *keyName = idKeyInput::KeyNumToString( keyNum, false );
		if ( keyName == NULL || keyName[0] == '\0' ) {
			continue;
		}
		const char *binding = idKeyInput::GetBinding( keyNum );
		if ( binding != NULL && binding[0] != '\0' ) {
			const std::string cleanBind = openq4::vr_profile::SanitizeConfigQuotedValue( binding );
			f->Printf( "bind \"%s\" \"%s\"\n", keyName, cleanBind.c_str() );
		} else {
			f->Printf( "unbind \"%s\"\n", keyName );
		}
	}

	for ( const char *cvarName : openq4::vr_profile::kVRScopedCVars ) {
		const idCVar *cv = cvarSystem->Find( cvarName );
		if ( cv == NULL || ( cv->GetFlags() & CVAR_PRIVATE ) != 0 ) {
			continue;
		}
		if ( ( cv->GetFlags() & CVAR_ARCHIVE ) == 0 ) {
			continue;
		}
		const std::string cleanVal = openq4::vr_profile::SanitizeConfigQuotedValue( cv->GetString() );
		f->Printf( "seta %s \"%s\"\n", cv->GetName(), cleanVal.c_str() );
	}
	++g_vrProfileRevision;
}

bool VRConfigProfile_ResolveBaseConfigCVar( const char *name, const char *liveValue, idStr &outValue ) {
	if ( !g_vrProfileActive || !g_desktopBaseline.valid ) {
		outValue = ( liveValue != NULL ) ? liveValue : "";
		return true;
	}
	const int idx = FindVRScopedCVarIndex( name );
	if ( idx < 0 ) {
		// Shared setting: always save live value to openQ4Config.cfg.
		outValue = ( liveValue != NULL ) ? liveValue : "";
		return true;
	}
	const vrDesktopCVarSnapshot_t &snap = g_desktopBaseline.cvars[static_cast<size_t>( idx )];
	if ( snap.existed ) {
		outValue = snap.value.c_str();
		return true;
	}
	// Late-registered game CVar not yet present when desktop baseline was taken:
	// write its declared default instead of leaking VR's live value into desktop config.
	if ( CVar_ReadDefault( name, outValue ) ) {
		return true;
	}
	return false;
}

const char *VRConfigProfile_ResolveBaseConfigKey( int keyNum, const char *liveBinding ) {
	if ( !g_vrProfileActive || !g_desktopBaseline.valid ) {
		return liveBinding;
	}
	const int joyIndex = FindVRScopedJoyIndex( keyNum );
	if ( joyIndex >= 0 ) {
		return g_desktopBaseline.joyBinds[static_cast<size_t>( joyIndex )].c_str();
	}
	return liveBinding;
}

bool VRConfigProfile_CopyDesktopToVR( void ) {
#ifdef ID_DEDICATED
	return false;
#else
	if ( g_vrProfileActive ) {
		const idStr beforeDevice = cvarSystem != NULL ? cvarSystem->GetCVarString( "s_deviceName" ) : "";
		ApplyDesktopBaselineToLive( false );
		if ( cvarSystem != NULL ) {
			cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
		}
		if ( common != NULL ) {
			common->WriteConfigToFile( CONFIG_FILE );
		}
		TriggerAudioRestartIfDeviceChanged( beforeDevice );
		return true;
	}
	std::string error;
	if ( !Common_WriteVRConfigOverlayOnly( error ) ) {
		common->Warning( "VRConfigProfile_CopyDesktopToVR failed: %s", error.c_str() );
		return false;
	}
	return true;
#endif
}

bool VRConfigProfile_ResetVRProfile( void ) {
#ifdef ID_DEDICATED
	return false;
#else
	if ( g_vrProfileActive ) {
		const idStr beforeDevice = cvarSystem != NULL ? cvarSystem->GetCVarString( "s_deviceName" ) : "";
		ApplyDesktopBaselineToLive( false );
		ApplyFirstTimeVRDefaults( false );
		if ( cvarSystem != NULL ) {
			cvarSystem->SetModifiedFlags( CVAR_ARCHIVE );
		}
		if ( common != NULL ) {
			common->WriteConfigToFile( CONFIG_FILE );
		}
		TriggerAudioRestartIfDeviceChanged( beforeDevice );
		return true;
	}
	std::string error;
	if ( !Common_RemoveVRConfigOverlayFile( error ) ) {
		common->Warning( "VRConfigProfile_ResetVRProfile failed: %s", error.c_str() );
		return false;
	}
	++g_vrProfileRevision;
	return true;
#endif
}

bool VRConfigProfile_HasSavedOverlayFile( void ) {
	std::string dummy;
	return Common_ReadSettingsFile( VR_CONFIG_FILE, dummy );
}

unsigned int VRConfigProfile_GetRevision( void ) {
	return g_vrProfileRevision;
}
