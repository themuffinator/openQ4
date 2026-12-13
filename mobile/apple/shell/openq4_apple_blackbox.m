// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#import <Foundation/Foundation.h>
#include "openq4_apple_blackbox.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_blackboxMutex = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_blackboxFile = NULL;
static char g_blackboxPath[1024];
static char g_blackboxPrewarmPath[1024];

// iOS 15 and later may prewarm the app: start it unasked, run its constructors
// (this init among them), stop it before UIApplicationMain, and later launch
// it for real or discard it unused. ActivePrewarm=1 marks such a process.
static bool OpenQ4_BlackBoxIsPrewarm(void) {
	const char *prewarm = getenv("ActivePrewarm");
	return prewarm != NULL && strcmp(prewarm, "1") == 0;
}

void OpenQ4_Apple_BlackBoxInit(void) {
	bool prewarm = false;
	@autoreleasepool {
		pthread_mutex_lock(&g_blackboxMutex);
		if (g_blackboxFile != NULL) {
			pthread_mutex_unlock(&g_blackboxMutex);
			return;
		}
		NSArray<NSString *> *dirs =
			NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
		NSString *docs = dirs.firstObject;
		if (docs != nil) {
			NSString *logDir = [[docs stringByAppendingPathComponent:@"baseoq4"]
				stringByAppendingPathComponent:@"logs"];
			[NSFileManager.defaultManager createDirectoryAtPath:logDir
									withIntermediateDirectories:YES
													 attributes:nil
														  error:nil];
			NSString *path = [logDir stringByAppendingPathComponent:@"apple_blackbox.log"];
			// A crash is read after the relaunch, so the previous run's log is
			// kept as apple_blackbox.prev.log (one generation) before this run
			// truncates its own. The first launch has nothing to keep (ENOENT).
			// A prewarm discarded unused leaves its marker: that log is no run,
			// and rotating it would replace the run kept before it.
			NSString *prevPath = [logDir stringByAppendingPathComponent:@"apple_blackbox.prev.log"];
			NSString *markerPath = [logDir stringByAppendingPathComponent:@".apple_blackbox.prewarm"];
			strlcpy(g_blackboxPrewarmPath, markerPath.fileSystemRepresentation, sizeof(g_blackboxPrewarmPath));
			if (unlink(g_blackboxPrewarmPath) != 0) {
				(void)rename(path.fileSystemRepresentation, prevPath.fileSystemRepresentation);
			}
			prewarm = OpenQ4_BlackBoxIsPrewarm();
			if (prewarm) {
				// The main queue first drains under UIApplicationMain, which a
				// prewarmed process reaches only when it is launched for real.
				const int marker = open(g_blackboxPrewarmPath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
				if (marker >= 0) {
					close(marker);
					dispatch_async(dispatch_get_main_queue(), ^{
						(void)unlink(g_blackboxPrewarmPath);
						OpenQ4_Apple_BlackBoxLog("blackbox: prewarmed launch resumed");
					});
				}
			}
			strlcpy(g_blackboxPath, path.fileSystemRepresentation, sizeof(g_blackboxPath));
			g_blackboxFile = fopen(g_blackboxPath, "w");
			if (g_blackboxFile != NULL) {
				setvbuf(g_blackboxFile, NULL, _IOLBF, 0);
			}
		}
		pthread_mutex_unlock(&g_blackboxMutex);
	}
	if (prewarm) {
		OpenQ4_Apple_BlackBoxLog("blackbox: prewarmed launch");
	}
}

void OpenQ4_Apple_BlackBoxLog(const char *fmt, ...) {
	if (fmt == NULL) {
		return;
	}
	char body[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(body, sizeof(body), fmt, args);
	va_end(args);

	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);

	pthread_mutex_lock(&g_blackboxMutex);
	if (g_blackboxFile != NULL) {
		fprintf(g_blackboxFile, "[%lld.%03ld] %s\n",
				(long long)ts.tv_sec, ts.tv_nsec / 1000000L, body);
		fflush(g_blackboxFile);
	}
	pthread_mutex_unlock(&g_blackboxMutex);
}

const char *OpenQ4_Apple_BlackBoxPath(void) {
	return g_blackboxPath;
}
