// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

/*
===============================================================================

	Unified engine thread-ownership adoption.

	Mobile hosts (such as iOS and visionOS) must initialize UIKit/SDL video on
	the platform main thread before running the engine frame loop on a dedicated
	high-stack engine thread. Several engine subsystems record their owner
	std::thread::id during Init() and enforce single-thread affinity afterward.

	Sys_AdoptEngineThread() transfers all recorded engine-side owner thread IDs
	to the calling thread in one coordinated hand-off, called once on the engine
	thread before the first frame while the platform main thread is idle outside
	the engine.

===============================================================================
*/

struct engineThreadAdoptionReport_t {
	bool	commonAdopted;
	bool	fileSystemAdopted;
	bool	usercmdAdopted;
	bool	eventDispositionAdopted;
	bool	retainedUIAdopted;
	bool	uiPresenceAdopted;
	bool	rendererAdopted;
	int		retainedCanvasesAdopted;
};

// Individual subsystem hooks (called by Sys_AdoptEngineThread and native tests).
bool Common_AdoptMainThread( void );
bool FileSystem_AdoptMainThread( void );
bool UsercmdGen_AdoptMainThread( void );
bool Sys_AdoptEventDispositionThread( void ) noexcept;
bool RetainedUI_AdoptEditThread( int *outAdoptedCanvases = nullptr );
bool UI_AdoptNativePresenceThread( void );

// Unified hand-off entry point. Returns true when every active owner transferred
// cleanly to the calling thread.
bool Sys_AdoptEngineThread( engineThreadAdoptionReport_t *outReport = nullptr );

#ifdef __cplusplus
extern "C" {
#endif

// C-ABI entry points for Objective-C / Swift mobile hosts.
int		OpenQ4_AdoptEngineThread( void );
void	OpenQ4_iOS_AdoptEngineThreadIdentity( void );

#ifdef __cplusplus
}
#endif
