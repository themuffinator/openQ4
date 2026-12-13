// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#include "openq4_apple_audio.h"
#include "openq4_apple_blackbox.h"
#include <pthread.h>
#include <stdatomic.h>

// Engine C bridge (src/sys/macos/macos_sdl3_main.cpp) to the non-archived host
// ducking multiplier, Sys_SetHostAudioDuckGain() in src/sys/sys_local.cpp. That
// function has C++ linkage, so this Objective-C file cannot call it directly.
extern void OpenQ4_Apple_SetHostAudioDuckGain(float gain);

static NSString *const kMixWithOthersKey = @"openq4.audio.mixWithOthers";
static atomic_bool g_audioInitialized = false;
static atomic_bool g_audioInterrupted = false;
static atomic_bool g_audioBackgrounded = false;
static atomic_bool g_secondaryAudioActive = false;
static atomic_bool g_mixWithOthers = true;
// The engine thread glides the gain every frame and the main thread mutes it on
// interruption or backgrounding. Each side updates g_currentDuckGain and pushes
// it under g_duckLock, and the tick reads the flags under it as well, so a tick
// that started before a mute can never push its stale gain after it.
static pthread_mutex_t g_duckLock = PTHREAD_MUTEX_INITIALIZER;
static float g_currentDuckGain = 1.0f;

// Main thread: silence game audio now. The engine loop may already be paused
// and tick no more.
static void OpenQ4_Apple_MuteHostAudio(void) {
	pthread_mutex_lock(&g_duckLock);
	g_currentDuckGain = 0.0f;
	OpenQ4_Apple_SetHostAudioDuckGain(0.0f);
	pthread_mutex_unlock(&g_duckLock);
}

static void OpenQ4_Apple_ApplySessionCategory(void) {
	@autoreleasepool {
		AVAudioSession *session = AVAudioSession.sharedInstance;
		const bool mix = atomic_load(&g_mixWithOthers);
		// Playback in both modes, as the upstream port settled on: Ambient would
		// let the Ring/Silent switch mute the game. The setting decides only
		// whether other apps' audio keeps playing alongside it.
		AVAudioSessionCategoryOptions opts = mix ? AVAudioSessionCategoryOptionMixWithOthers : 0;
		NSError *err = nil;
		if (![session setCategory:AVAudioSessionCategoryPlayback mode:AVAudioSessionModeDefault options:opts error:&err]) {
			OpenQ4_Apple_BlackBoxLog("audio: setCategory failed: %s",
									 err ? err.localizedDescription.UTF8String : "unknown");
		}
		if (![session setActive:YES error:&err]) {
			OpenQ4_Apple_BlackBoxLog("audio: setActive(YES) failed: %s",
									 err ? err.localizedDescription.UTF8String : "unknown");
		}
		atomic_store(&g_secondaryAudioActive, session.secondaryAudioShouldBeSilencedHint);
	}
}

void OpenQ4_Apple_AudioInit(void) {
	if (atomic_exchange(&g_audioInitialized, true)) {
		return;
	}
	@autoreleasepool {
		NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
		if ([defaults objectForKey:kMixWithOthersKey] != nil) {
			atomic_store(&g_mixWithOthers, [defaults boolForKey:kMixWithOthersKey]);
		}
		OpenQ4_Apple_ApplySessionCategory();

		NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
		[nc addObserverForName:AVAudioSessionInterruptionNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						NSNumber *typeVal = note.userInfo[AVAudioSessionInterruptionTypeKey];
						if (typeVal == nil) {
							return;
						}
						if (typeVal.unsignedIntegerValue == AVAudioSessionInterruptionTypeBegan) {
							atomic_store(&g_audioInterrupted, true);
							OpenQ4_Apple_MuteHostAudio();
							OpenQ4_Apple_BlackBoxLog("audio: interruption began");
						} else if (typeVal.unsignedIntegerValue == AVAudioSessionInterruptionTypeEnded) {
							atomic_store(&g_audioInterrupted, false);
							OpenQ4_Apple_ApplySessionCategory();
							OpenQ4_Apple_BlackBoxLog("audio: interruption ended");
						}
					}];

		[nc addObserverForName:AVAudioSessionSilenceSecondaryAudioHintNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						NSNumber *typeVal = note.userInfo[AVAudioSessionSilenceSecondaryAudioHintTypeKey];
						if (typeVal != nil) {
							const bool silence = (typeVal.unsignedIntegerValue ==
												  AVAudioSessionSilenceSecondaryAudioHintTypeBegin);
							atomic_store(&g_secondaryAudioActive, silence);
						}
					}];

		[nc addObserverForName:AVAudioSessionRouteChangeNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						NSNumber *reason = note.userInfo[AVAudioSessionRouteChangeReasonKey];
						if (reason != nil &&
							reason.unsignedIntegerValue == AVAudioSessionRouteChangeReasonOldDeviceUnavailable) {
							OpenQ4_Apple_BlackBoxLog("audio: output route disconnected");
						}
					}];
	}
}

void OpenQ4_Apple_AudioTickFrame(float dtSeconds) {
	if (dtSeconds <= 0.0f || dtSeconds > 0.25f) {
		dtSeconds = 1.0f / 60.0f;
	}
	const float maxStep = dtSeconds * 4.0f; // 250 ms full glide

	// The flags are read under the lock too: a mute that lands after this read
	// waits for the push below and then wins.
	pthread_mutex_lock(&g_duckLock);
	float target = 1.0f;
	if (atomic_load(&g_audioInterrupted) || atomic_load(&g_audioBackgrounded)) {
		target = 0.0f;
	} else if (atomic_load(&g_secondaryAudioActive)) {
		// Duck game audio gently when Siri, navigation, or background audio speaks.
		target = 0.25f;
	}
	if (g_currentDuckGain < target) {
		g_currentDuckGain += maxStep;
		if (g_currentDuckGain > target) {
			g_currentDuckGain = target;
		}
	} else if (g_currentDuckGain > target) {
		g_currentDuckGain -= maxStep;
		if (g_currentDuckGain < target) {
			g_currentDuckGain = target;
		}
	}
	OpenQ4_Apple_SetHostAudioDuckGain(g_currentDuckGain);
	pthread_mutex_unlock(&g_duckLock);
}

void OpenQ4_Apple_AudioSetMixWithOthers(bool mixWithOthers) {
	atomic_store(&g_mixWithOthers, mixWithOthers);
	@autoreleasepool {
		[NSUserDefaults.standardUserDefaults setBool:mixWithOthers forKey:kMixWithOthersKey];
	}
	OpenQ4_Apple_ApplySessionCategory();
}

bool OpenQ4_Apple_AudioGetMixWithOthers(void) {
	return atomic_load(&g_mixWithOthers);
}

bool OpenQ4_Apple_AudioIsInterrupted(void) {
	return atomic_load(&g_audioInterrupted);
}

void OpenQ4_Apple_AudioSetBackgrounded(bool backgrounded) {
	atomic_store(&g_audioBackgrounded, backgrounded);
	if (backgrounded) {
		OpenQ4_Apple_MuteHostAudio();
	}
}
