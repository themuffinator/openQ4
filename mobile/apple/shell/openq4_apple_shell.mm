// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * Apple mobile (iOS, iPadOS, visionOS) app shell coordinator.
 *
 * Bridges pure C++ policy logic in src/sys/macos/AppleMobileCore.h to the
 * Objective-C shell modules and implements the weak engine lifecycle hooks
 * declared in src/sys/macos/macos_sdl3_main.cpp.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import "../compat/openq4_apple_compat.h"

#include "../../../src/sys/macos/AppleMobileCore.h"
#include "../../../src/sys/macos/AppleTouchBridge.h"
#include "openq4_apple_audio.h"
#include "openq4_apple_blackbox.h"
#include "openq4_apple_bridge.h"
#include "openq4_apple_metrics.h"
#include "openq4_apple_mods.h"
#include "openq4_apple_mvkenv.h"
#include "openq4_apple_onboarding.h"
#include "openq4_apple_settings.h"
#include "openq4_apple_touch.h"
#include "openq4_apple_url.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <string>
#include <time.h>
#include <typeinfo>
#include <vector>

namespace {

std::atomic<bool> g_appPaused{ false };
std::atomic<bool> g_firstFramePresented{ false };
double g_lastFrameTimestamp = 0.0;

double MonotonicSeconds(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

void InstallMemoryPressureObserver(void) {
	dispatch_queue_t q = dispatch_queue_create("com.darkmatter.openq4.mempressure", DISPATCH_QUEUE_SERIAL);
	dispatch_source_t src = dispatch_source_create(
		DISPATCH_SOURCE_TYPE_MEMORYPRESSURE,
		0,
		DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
		q);
	if (src == nullptr) {
		return;
	}
	dispatch_source_set_event_handler(src, ^{
		const unsigned long flags = dispatch_source_get_data(src);
		OpenQ4_Apple_BlackBoxLog("memory pressure: %s",
								 (flags & DISPATCH_MEMORYPRESSURE_CRITICAL) ? "CRITICAL" : "warning");
	});
	dispatch_resume(src);
	CFRetain((CFTypeRef)src);
}

void OpenQ4_Apple_TerminateHandler(void) {
	try {
		const std::exception_ptr current = std::current_exception();
		if (current) {
			std::rethrow_exception(current);
		} else {
			OpenQ4_Apple_BlackBoxLog("std::terminate invoked with no active exception");
		}
	} catch (const std::exception &ex) {
		OpenQ4_Apple_BlackBoxLog("std::terminate C++ exception %s: %s", typeid(ex).name(), ex.what());
	} catch (...) {
		OpenQ4_Apple_BlackBoxLog("std::terminate unknown C++ exception");
	}
	std::abort();
}

void ProbeUnifiedGameModule(void) {
	@autoreleasepool {
		// CORE-07 unified game module: Frameworks/game_arm64.dylib exports GetGameAPI.
		NSString *fwPath = [NSBundle.mainBundle.privateFrameworksPath
			stringByAppendingPathComponent:@"game_arm64.dylib"];
		void *handle = dlopen(fwPath.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
		if (handle != nullptr) {
			const bool hasEntry = (dlsym(handle, "GetGameAPI") != nullptr);
			OpenQ4_Apple_BlackBoxLog("amfi probe: game_arm64.dylib OK (GetGameAPI=%s)",
									 hasEntry ? "present" : "MISSING");
			dlclose(handle);
		} else {
			const char *err = dlerror();
			OpenQ4_Apple_BlackBoxLog("amfi probe: game_arm64.dylib unavailable (%s)",
									 err ? err : "unknown");
		}
	}
}

void InstallAppLifecycleObservers(void) {
	@autoreleasepool {
		NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
		[nc addObserverForName:UIApplicationWillResignActiveNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						(void)note;
						g_appPaused.store(true, std::memory_order_release);
						OpenQ4_Apple_AudioSetBackgrounded(true);
						OpenQ4_Apple_BlackBoxLog("lifecycle: will resign active");
					}];
		[nc addObserverForName:UIApplicationDidEnterBackgroundNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						(void)note;
						g_appPaused.store(true, std::memory_order_release);
						OpenQ4_Apple_AudioSetBackgrounded(true);
						OpenQ4_Apple_BlackBoxLog("lifecycle: did enter background");
					}];
		[nc addObserverForName:UIApplicationDidBecomeActiveNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						(void)note;
						g_appPaused.store(false, std::memory_order_release);
						OpenQ4_Apple_AudioSetBackgrounded(false);
						OpenQ4_Apple_BlackBoxLog("lifecycle: did become active");
					}];
	}
}

} // namespace

__attribute__((constructor))
static void OpenQ4_Apple_ShellPreMainInit(void) {
	OpenQ4_Apple_BlackBoxInit();
	std::set_terminate(&OpenQ4_Apple_TerminateHandler);
	InstallMemoryPressureObserver();
	OpenQ4_Apple_BlackBoxLog("shell: pre-main init (mvk.env=%s)", OpenQ4_Apple_MvkEnvApplied());
	ProbeUnifiedGameModule();
}

// ---------------------------------------------------------------------------
// C bridges to src/sys/macos/AppleMobileCore.h
// ---------------------------------------------------------------------------

extern "C" int OpenQ4_Apple_CoreIsAllowedMvkEnvKey(const char *key) {
	if (key == nullptr) {
		return 0;
	}
	return openq4::apple::IsAllowedMvkEnvKey(key) ? 1 : 0;
}

extern "C" void OpenQ4_Apple_CoreClassifyQ4Base(
	const char *const *fileNames,
	int fileCount,
	openq4AppleAssetReport_t *outReport) {
	if (outReport == nullptr) {
		return;
	}
	std::vector<std::string> names;
	if (fileNames != nullptr && fileCount > 0) {
		names.reserve(static_cast<std::size_t>(fileCount));
		for (int i = 0; i < fileCount; ++i) {
			if (fileNames[i] != nullptr) {
				names.emplace_back(fileNames[i]);
			}
		}
	}
	const openq4::apple::RetailAssetReport report = openq4::apple::ClassifyRetailQ4BaseFiles(names);
	outReport->state = static_cast<openq4AppleAssetState_t>(report.state);
	outReport->foundOfficialPaks = report.foundOfficialPaks;
	outReport->requiredOfficialPaks = report.requiredOfficialPaks;
	outReport->hasLanguageZpak = report.hasLanguageZpak;

	std::string missing;
	for (std::size_t i = 0; i < report.missingPaks.size() && i < 6; ++i) {
		if (!missing.empty()) {
			missing += ", ";
		}
		missing += report.missingPaks[i];
	}
	if (report.missingPaks.size() > 6) {
		missing += ", ...";
	}
	std::snprintf(outReport->missingSummary, sizeof(outReport->missingSummary), "%s", missing.c_str());

	std::string collisions;
	for (std::size_t i = 0; i < report.collidingNames.size() && i < 4; ++i) {
		if (!collisions.empty()) {
			collisions += ", ";
		}
		collisions += report.collidingNames[i];
	}
	std::snprintf(outReport->collisionSummary, sizeof(outReport->collisionSummary), "%s", collisions.c_str());
}

extern "C" int OpenQ4_Apple_CoreValidateModDir(
	const char *dirName,
	const char *const *entries,
	int entryCount) {
	if (dirName == nullptr) {
		return static_cast<int>(openq4::apple::ModValidationResult::InvalidName);
	}
	std::vector<std::string> list;
	if (entries != nullptr && entryCount > 0) {
		list.reserve(static_cast<std::size_t>(entryCount));
		for (int i = 0; i < entryCount; ++i) {
			if (entries[i] != nullptr) {
				list.emplace_back(entries[i]);
			}
		}
	}
	return static_cast<int>(openq4::apple::ValidateDataOnlyModDirectory(dirName, list));
}

extern "C" int OpenQ4_Apple_CoreParseURL(const char *url, char *outArg, size_t outArgSize) {
	if (outArg != nullptr && outArgSize > 0) {
		outArg[0] = '\0';
	}
	if (url == nullptr) {
		return static_cast<int>(openq4::apple::DeepLinkKind::Invalid);
	}
	const openq4::apple::DeepLinkAction action = openq4::apple::ParseDeepLinkURL(url);
	if (outArg != nullptr && outArgSize > 0 && !action.argument.empty()) {
		std::snprintf(outArg, outArgSize, "%s", action.argument.c_str());
	}
	return static_cast<int>(action.kind);
}

extern "C" void OpenQ4_Apple_CoreFloatingStick(
	float originX, float originY, float curX, float curY, float maxRadius, float deadzone,
	float *outSide, float *outForward) {
	const openq4::apple::TouchStickAxes axes =
		openq4::apple::ComputeFloatingStick(originX, originY, curX, curY, maxRadius, deadzone);
	if (outSide != nullptr) {
		*outSide = axes.side;
	}
	if (outForward != nullptr) {
		*outForward = axes.forward;
	}
}

extern "C" void OpenQ4_Apple_CoreTouchLook(
	float dx, float dy, float sensDegPer100Pt, bool invertY,
	float *outYaw, float *outPitch) {
	const openq4::apple::LookAnglesDelta look =
		openq4::apple::ComputeTouchLookDegrees(dx, dy, sensDegPer100Pt, invertY);
	if (outYaw != nullptr) {
		*outYaw = look.yawDegrees;
	}
	if (outPitch != nullptr) {
		*outPitch = look.pitchDegrees;
	}
}

extern "C" void OpenQ4_Apple_CoreGyroLook(
	float yawRadSec, float pitchRadSec, float dt, float sens, float deadzoneDegSec, bool invertY,
	float *outYaw, float *outPitch) {
	const openq4::apple::LookAnglesDelta look =
		openq4::apple::ComputeGyroLookDegrees(yawRadSec, pitchRadSec, dt, sens, deadzoneDegSec, invertY);
	if (outYaw != nullptr) {
		*outYaw = look.yawDegrees;
	}
	if (outPitch != nullptr) {
		*outPitch = look.pitchDegrees;
	}
}

extern "C" void OpenQ4_Apple_CoreTapNDC(
	float xPt, float yPt, float widthPt, float heightPt,
	float *outNdcX, float *outNdcY) {
	const openq4::apple::ScreenTapNDC ndc =
		openq4::apple::ViewPointToScreenTapNDC(xPt, yPt, widthPt, heightPt);
	if (outNdcX != nullptr) {
		*outNdcX = ndc.x;
	}
	if (outNdcY != nullptr) {
		*outNdcY = ndc.y;
	}
}

extern "C" void OpenQ4_Apple_CoreHudInsets(
	float safeTopPt, float chromeBottomPt, float safeBottomPt, float thumbDeckTopPt, float viewHeightPt,
	float *outTopPt, float *outBottomEdgePt) {
	const openq4::apple::TouchHudInsets insets =
		openq4::apple::ComputeTouchHudInsets(safeTopPt, chromeBottomPt, safeBottomPt, thumbDeckTopPt, viewHeightPt);
	if (outTopPt != nullptr) {
		*outTopPt = insets.topWindowPoints;
	}
	if (outBottomEdgePt != nullptr) {
		*outBottomEdgePt = insets.bottomEdgeWindowPoints;
	}
}

// ---------------------------------------------------------------------------
// Engine lifecycle hooks (weakly referenced by src/sys/macos/macos_sdl3_main.cpp)
// ---------------------------------------------------------------------------

extern "C" void OpenQ4_Apple_OnEngineThreadStarted(void) {
	OpenQ4_Apple_BlackBoxLog("shell: engine thread adopted and running");
	g_lastFrameTimestamp = MonotonicSeconds();
}

extern "C" void OpenQ4_Apple_MainReady(void) {
	InstallAppLifecycleObservers();
	OpenQ4_Apple_AudioInit();
	OpenQ4_Apple_MetricsInit();
	OpenQ4_Apple_SettingsApply();
	OpenQ4_Apple_TouchSetup();
	OpenQ4_Apple_BridgeStart();
	OpenQ4_Apple_MarkEngineReadyForURLs();
	OpenQ4_Apple_BlackBoxLog("shell: main ready");
}

extern "C" bool OpenQ4_Apple_ShouldPauseFrameLoop(void) {
	return g_appPaused.load(std::memory_order_acquire);
}

// The engine pthread has no run loop to drain autorelease pools, so each hook
// drains its own; without one, objects the frameworks autorelease here would
// pile up until the thread exits.
extern "C" void OpenQ4_Apple_PreFrame(void) {
	@autoreleasepool {
		const double now = MonotonicSeconds();
		const float dt = g_lastFrameTimestamp > 0.0 ? static_cast<float>(now - g_lastFrameTimestamp) : (1.0f / 60.0f);
		g_lastFrameTimestamp = now;

		OpenQ4_Apple_AudioTickFrame(dt);
		OpenQ4_Apple_TouchFrame();
		OpenQ4_Apple_DrainPendingURLs();
		OpenQ4_Apple_DrainConsoleCommands();
	}
}

extern "C" void OpenQ4_Apple_PostFrame(void) {
	@autoreleasepool {
		const double now = MonotonicSeconds();
		const double frameMs = g_lastFrameTimestamp > 0.0 ? (now - g_lastFrameTimestamp) * 1000.0 : 0.0;
		OpenQ4_Apple_MetricsRecordFrame(frameMs);

		if (!g_firstFramePresented.exchange(true, std::memory_order_acq_rel)) {
			OpenQ4_Apple_DismissStartupLoadingOverlay();
		}
	}
}
