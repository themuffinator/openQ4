// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#import <Foundation/Foundation.h>
#include <os/proc.h>
#include <stdatomic.h>
#include "openq4_apple_metrics.h"
#include "openq4_apple_blackbox.h"

static atomic_uint_fast64_t g_framesCompleted = 0;
static atomic_int g_thermalState = 0;
static double g_lastFrameMs = 0.0;

static int MapThermalState(NSProcessInfoThermalState state) {
	switch (state) {
		case NSProcessInfoThermalStateNominal:  return 0;
		case NSProcessInfoThermalStateFair:     return 1;
		case NSProcessInfoThermalStateSerious:  return 2;
		case NSProcessInfoThermalStateCritical: return 3;
	}
	return 0;
}

void OpenQ4_Apple_MetricsInit(void) {
	@autoreleasepool {
		atomic_store(&g_thermalState, MapThermalState(NSProcessInfo.processInfo.thermalState));
		[NSNotificationCenter.defaultCenter
			addObserverForName:NSProcessInfoThermalStateDidChangeNotification
						object:nil
						 queue:NSOperationQueue.mainQueue
					usingBlock:^(NSNotification *note) {
						(void)note;
						const int next = MapThermalState(NSProcessInfo.processInfo.thermalState);
						atomic_store(&g_thermalState, next);
						OpenQ4_Apple_BlackBoxLog("metrics: thermal state -> %d (avail=%llu MiB)",
							next, (unsigned long long)(os_proc_available_memory() / (1024ULL * 1024ULL)));
					}];
	}
}

void OpenQ4_Apple_MetricsRecordFrame(double frameMs) {
	atomic_fetch_add(&g_framesCompleted, 1);
	g_lastFrameMs = frameMs;
}

void OpenQ4_Apple_MetricsSnapshot(openq4AppleMetrics_t *out) {
	if (out == NULL) {
		return;
	}
	out->framesCompleted = (uint64_t)atomic_load(&g_framesCompleted);
	out->availableMemoryBytes = (uint64_t)os_proc_available_memory();
	out->thermalState = atomic_load(&g_thermalState);
	out->lastFrameMs = g_lastFrameMs;
}
