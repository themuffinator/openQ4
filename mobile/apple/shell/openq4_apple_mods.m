// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * Data-only mod discovery, case normalization, and startup argument builder
 * for iOS, iPadOS, and visionOS.
 *
 * Validation is shared with desktop native tests via AppleMobileCore.h
 * (openq4::apple::ValidateDataOnlyModDirectory). Unsigned native binaries
 * (.dll/.so/.dylib/.framework) are refused because Apple mobile platforms
 * prohibit loading third-party executable code from Documents/.
 */
#import <Foundation/Foundation.h>
#include "openq4_apple_blackbox.h"
#include "openq4_apple_loc.h"
#include "openq4_apple_mods.h"
#include "openq4_apple_onboarding.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Mirrors openq4::apple::ModValidationResult.
typedef enum openq4AppleModStatus_e {
	OPENQ4_APPLE_MOD_VALID = 0,
	OPENQ4_APPLE_MOD_RESERVED = 1,
	OPENQ4_APPLE_MOD_INVALID_NAME = 2,
	OPENQ4_APPLE_MOD_NATIVE_CODE = 3,
	OPENQ4_APPLE_MOD_NO_PAKS = 4,
} openq4AppleModStatus_t;

extern int OpenQ4_Apple_CoreValidateModDir(
	const char *dirName,
	const char *const *entries,
	int entryCount);

static NSString *const kActiveModKey = @"openq4.mods.activeMod";
static NSString *const kManifestName = @"mod.json";

@implementation OpenQ4AppleModInfo
@end

static NSString *OpenQ4_DocsDir(void) {
	return [NSString stringWithUTF8String:OpenQ4_Apple_DocumentsPath()];
}

static BOOL OpenQ4_IsSymlink(NSString *path) {
	NSDictionary *attrs = [NSFileManager.defaultManager attributesOfItemAtPath:path error:NULL];
	return [attrs.fileType isEqualToString:NSFileTypeSymbolicLink];
}

static BOOL OpenQ4_IsEngineWrittenName(NSString *name) {
	static NSArray<NSString *> *owned = nil;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		owned = @[ @"savegames", @"screenshots", @"logs", @"generated", @"demos",
				   @"openQ4Config.cfg", @"config.spec" ];
	});
	for (NSString *n in owned) {
		if ([name caseInsensitiveCompare:n] == NSOrderedSame) {
			return YES;
		}
	}
	return NO;
}

static openq4AppleModStatus_t OpenQ4_ValidateDirectory(NSString *dirName, NSString *fullPath) {
	NSArray<NSString *> *entries = [NSFileManager.defaultManager contentsOfDirectoryAtPath:fullPath error:NULL];
	if (entries == nil) {
		return OPENQ4_APPLE_MOD_NO_PAKS;
	}
	const int count = (int)entries.count;
	const char **names = (const char **)calloc((size_t)(count > 0 ? count : 1), sizeof(const char *));
	if (names == NULL) {
		return OPENQ4_APPLE_MOD_NO_PAKS;
	}
	for (int i = 0; i < count; ++i) {
		names[i] = entries[i].UTF8String;
	}
	const openq4AppleModStatus_t status =
		(openq4AppleModStatus_t)OpenQ4_Apple_CoreValidateModDir(dirName.UTF8String, names, count);
	free(names);
	return status;
}

static void OpenQ4_LowercaseTree(NSString *dir, int *renamed, int *conflicts) {
	NSFileManager *fm = NSFileManager.defaultManager;
	NSArray<NSString *> *entries = [fm contentsOfDirectoryAtPath:dir error:NULL];
	for (NSString *entry in entries) {
		if ([entry hasPrefix:@"."] || OpenQ4_IsEngineWrittenName(entry)) {
			continue;
		}
		NSString *path = [dir stringByAppendingPathComponent:entry];
		if (OpenQ4_IsSymlink(path)) {
			continue;
		}
		NSString *lower = entry.lowercaseString;
		if (![lower isEqualToString:entry]) {
			NSString *dst = [dir stringByAppendingPathComponent:lower];
			if ([fm fileExistsAtPath:dst]) {
				(*conflicts)++;
			} else if ([fm moveItemAtPath:path toPath:dst error:NULL]) {
				(*renamed)++;
				path = dst;
			} else {
				(*conflicts)++;
			}
		}
		BOOL isDir = NO;
		if ([fm fileExistsAtPath:path isDirectory:&isDir] && isDir) {
			OpenQ4_LowercaseTree(path, renamed, conflicts);
		}
	}
}

void OpenQ4_Apple_NormalizeModFolders(void) {
	@autoreleasepool {
		NSFileManager *fm = NSFileManager.defaultManager;
		NSString *docs = OpenQ4_DocsDir();
		int renamed = 0;
		int conflicts = 0;
		for (NSString *entry in [fm contentsOfDirectoryAtPath:docs error:NULL]) {
			NSString *path = [docs stringByAppendingPathComponent:entry];
			BOOL isDir = NO;
			if (OpenQ4_IsSymlink(path) || ![fm fileExistsAtPath:path isDirectory:&isDir] || !isDir) {
				continue;
			}
			const openq4AppleModStatus_t status = OpenQ4_ValidateDirectory(entry, path);
			if (status != OPENQ4_APPLE_MOD_VALID) {
				continue;
			}
			NSString *lower = entry.lowercaseString;
			if (![lower isEqualToString:entry]) {
				NSString *dst = [docs stringByAppendingPathComponent:lower];
				if (![fm fileExistsAtPath:dst] && [fm moveItemAtPath:path toPath:dst error:NULL]) {
					renamed++;
					path = dst;
				} else {
					conflicts++;
				}
			}
			OpenQ4_LowercaseTree(path, &renamed, &conflicts);
		}
		if (renamed > 0 || conflicts > 0) {
			OpenQ4_Apple_BlackBoxLog("mods: normalized %d names (%d conflicts)", renamed, conflicts);
		}
	}
}

NSArray<OpenQ4AppleModInfo *> *OpenQ4_Apple_ScanMods(void) {
	NSFileManager *fm = NSFileManager.defaultManager;
	NSString *docs = OpenQ4_DocsDir();
	NSMutableArray<OpenQ4AppleModInfo *> *results = [NSMutableArray array];

	for (NSString *entry in [fm contentsOfDirectoryAtPath:docs error:NULL]) {
		NSString *path = [docs stringByAppendingPathComponent:entry];
		BOOL isDir = NO;
		if (OpenQ4_IsSymlink(path) || ![fm fileExistsAtPath:path isDirectory:&isDir] || !isDir) {
			continue;
		}
		const openq4AppleModStatus_t status = OpenQ4_ValidateDirectory(entry, path);
		if (status != OPENQ4_APPLE_MOD_VALID && status != OPENQ4_APPLE_MOD_NATIVE_CODE) {
			continue;
		}
		if (![entry isEqualToString:entry.lowercaseString]) {
			continue;
		}
		OpenQ4AppleModInfo *info = [OpenQ4AppleModInfo new];
		info.directoryName = entry;
		info.displayName = entry;
		info.version = @"";
		info.hasNativeCodeWarning = (status == OPENQ4_APPLE_MOD_NATIVE_CODE);

		NSString *manifestPath = [path stringByAppendingPathComponent:kManifestName];
		NSData *data = [NSData dataWithContentsOfFile:manifestPath];
		if (data != nil) {
			id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL];
			if ([parsed isKindOfClass:NSDictionary.class]) {
				NSDictionary *dict = (NSDictionary *)parsed;
				if ([dict[@"name"] isKindOfClass:NSString.class]) {
					info.displayName = dict[@"name"];
				}
				if ([dict[@"version"] isKindOfClass:NSString.class]) {
					info.version = dict[@"version"];
				}
			}
		}
		[results addObject:info];
	}

	[results sortUsingComparator:^NSComparisonResult(OpenQ4AppleModInfo *a, OpenQ4AppleModInfo *b) {
		return [a.displayName localizedCaseInsensitiveCompare:b.displayName];
	}];
	return results;
}

const char *OpenQ4_Apple_GetActiveMod(void) {
	static char activeBuf[128];
	activeBuf[0] = '\0';
	@autoreleasepool {
		NSString *stored = [NSUserDefaults.standardUserDefaults stringForKey:kActiveModKey];
		if (stored.length > 0) {
			strlcpy(activeBuf, stored.UTF8String, sizeof(activeBuf));
		}
	}
	return activeBuf;
}

bool OpenQ4_Apple_SetActiveMod(const char *dirName) {
	@autoreleasepool {
		NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
		if (dirName == NULL || dirName[0] == '\0') {
			[defaults removeObjectForKey:kActiveModKey];
			return true;
		}
		NSString *name = [[NSString stringWithUTF8String:dirName] lowercaseString];
		if (name.length == 0) {
			return false;
		}
		NSString *fullPath = [OpenQ4_DocsDir() stringByAppendingPathComponent:name];
		if (OpenQ4_ValidateDirectory(name, fullPath) != OPENQ4_APPLE_MOD_VALID) {
			OpenQ4_Apple_BlackBoxLog("mods: refused non-data-only or invalid mod '%s'", dirName);
			return false;
		}
		[defaults setObject:name forKey:kActiveModKey];
		return true;
	}
}

NSString *OpenQ4_Apple_ActiveModDisplayName(void) {
	NSString *chosen = [NSUserDefaults.standardUserDefaults stringForKey:kActiveModKey];
	if (chosen.length == 0) {
		return OpenQ4_L(@"mods.none");
	}
	for (OpenQ4AppleModInfo *m in OpenQ4_Apple_ScanMods()) {
		if ([m.directoryName isEqualToString:chosen]) {
			return m.version.length > 0
				? [NSString stringWithFormat:@"%@ %@", m.displayName, m.version]
				: m.displayName;
		}
	}
	return [NSString stringWithFormat:OpenQ4_L(@"mods.missing"), chosen];
}

const char *const *OpenQ4_Apple_BuildModStartupArgs(int *outCount) {
	static char **s_args = NULL;
	static int s_argCount = 0;

	for (int i = 0; i < s_argCount; ++i) {
		free(s_args[i]);
	}
	free(s_args);
	s_args = NULL;
	s_argCount = 0;
	if (outCount != NULL) {
		*outCount = 0;
	}

	@autoreleasepool {
		NSString *chosen = [NSUserDefaults.standardUserDefaults stringForKey:kActiveModKey];
		if (chosen.length == 0) {
			return NULL;
		}
		NSString *fullPath = [OpenQ4_DocsDir() stringByAppendingPathComponent:chosen];
		if (OpenQ4_ValidateDirectory(chosen, fullPath) != OPENQ4_APPLE_MOD_VALID) {
			OpenQ4_Apple_BlackBoxLog("mods: stored mod '%s' unavailable; launching baseoq4",
									 chosen.UTF8String);
			return NULL;
		}

		// fs_game alone, as on desktop: the engine mounts baseoq4 (retained UI,
		// localized string tables, fonts, openq4_profile_ios.cfg) beneath any
		// mod, and a mod.json "campaign": "awakening" mounts q4xbase beneath it,
		// which an explicit fs_game_base would block.
		NSArray<NSString *> *args = @[ @"+set", @"fs_game", chosen ];
		s_argCount = (int)args.count;
		s_args = (char **)calloc((size_t)s_argCount, sizeof(char *));
		if (s_args == NULL) {
			s_argCount = 0;
			return NULL;
		}
		for (int i = 0; i < s_argCount; ++i) {
			s_args[i] = strdup(args[i].UTF8String);
		}
		if (outCount != NULL) {
			*outCount = s_argCount;
		}
		return (const char *const *)s_args;
	}
}
