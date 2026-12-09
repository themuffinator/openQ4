// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#import <Foundation/Foundation.h>
#include "openq4_apple_blackbox.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static pthread_mutex_t g_blackboxMutex = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_blackboxFile = NULL;
static char g_blackboxPath[1024];

void OpenQ4_Apple_BlackBoxInit(void) {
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
			strlcpy(g_blackboxPath, path.fileSystemRepresentation, sizeof(g_blackboxPath));
			g_blackboxFile = fopen(g_blackboxPath, "w");
			if (g_blackboxFile != NULL) {
				setvbuf(g_blackboxFile, NULL, _IOLBF, 0);
			}
		}
		pthread_mutex_unlock(&g_blackboxMutex);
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
