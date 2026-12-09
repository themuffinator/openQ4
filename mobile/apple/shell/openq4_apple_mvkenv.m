// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * Apply Documents/mvk.env before MoltenVK or OpenAL Soft initializes.
 * Strictly restricted to MVK_CONFIG_* and ALSOFT_* keys via AppleMobileCore.h.
 */
#import <Foundation/Foundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "openq4_apple_mvkenv.h"

extern int OpenQ4_Apple_CoreIsAllowedMvkEnvKey(const char *key);

#define OPENQ4_MVKENV_MAX_LINES 64

static char g_applied[2048];

static NSString *OpenQ4_MvkEnvPath(void) {
	NSArray<NSString *> *dirs =
		NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
	return dirs.count > 0 ? [dirs[0] stringByAppendingPathComponent:@"mvk.env"] : nil;
}

__attribute__((constructor))
static void OpenQ4_Apple_MvkEnvApply(void) {
	@autoreleasepool {
		NSString *path = OpenQ4_MvkEnvPath();
		if (path == nil) {
			snprintf(g_applied, sizeof(g_applied), "(no Documents directory)");
			return;
		}
		FILE *f = fopen(path.fileSystemRepresentation, "r");
		if (f == NULL) {
			snprintf(g_applied, sizeof(g_applied), "(defaults)");
			return;
		}
		int applied = 0;
		size_t used = 0;
		char line[512];
		for (int n = 0; n < OPENQ4_MVKENV_MAX_LINES && fgets(line, sizeof(line), f) != NULL; ++n) {
			size_t len = strlen(line);
			while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
							   line[len - 1] == ' ' || line[len - 1] == '\t')) {
				line[--len] = '\0';
			}
			if (len == 0 || line[0] == '#') {
				continue;
			}
			char *eq = strchr(line, '=');
			if (eq == NULL) {
				continue;
			}
			*eq = '\0';
			const char *key = line;
			const char *val = eq + 1;
			if (!OpenQ4_Apple_CoreIsAllowedMvkEnvKey(key)) {
				continue;
			}
			setenv(key, val, 1);
			++applied;
			int written = snprintf(g_applied + used, sizeof(g_applied) - used,
								   "%s%s=%s", used > 0 ? " " : "", key, val);
			if (written > 0 && (size_t)written < sizeof(g_applied) - used) {
				used += (size_t)written;
			}
		}
		fclose(f);
		if (applied == 0) {
			snprintf(g_applied, sizeof(g_applied), "(empty)");
		}
	}
}

const char *OpenQ4_Apple_MvkEnvApplied(void) {
	return g_applied[0] != '\0' ? g_applied : "(not evaluated)";
}

int OpenQ4_Apple_MvkEnvSet(const char *key, const char *value) {
	if (key == NULL || value == NULL || !OpenQ4_Apple_CoreIsAllowedMvkEnvKey(key)) {
		return -1;
	}
	@autoreleasepool {
		NSString *path = OpenQ4_MvkEnvPath();
		NSString *nsKey = [NSString stringWithUTF8String:key];
		NSString *nsVal = [NSString stringWithUTF8String:value];
		if (path == nil || nsKey == nil || nsVal == nil) {
			return -1;
		}
		NSMutableArray<NSString *> *lines = [NSMutableArray array];
		NSString *existing = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
		if (existing != nil) {
			NSString *prefix = [nsKey stringByAppendingString:@"="];
			for (NSString *l in [existing componentsSeparatedByString:@"\n"]) {
				if (l.length > 0 && ![l hasPrefix:prefix]) {
					[lines addObject:l];
				}
			}
		}
		[lines addObject:[NSString stringWithFormat:@"%@=%@", nsKey, nsVal]];
		NSString *out = [[lines componentsJoinedByString:@"\n"] stringByAppendingString:@"\n"];
		return [out writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil] ? 0 : -1;
	}
}

void OpenQ4_Apple_MvkEnvClear(void) {
	@autoreleasepool {
		NSString *path = OpenQ4_MvkEnvPath();
		if (path != nil) {
			[NSFileManager.defaultManager removeItemAtPath:path error:nil];
		}
	}
}
