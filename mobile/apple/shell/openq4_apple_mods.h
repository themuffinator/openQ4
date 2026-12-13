// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <stdbool.h>

#ifdef __OBJC__
#import <Foundation/Foundation.h>

@interface OpenQ4AppleModInfo : NSObject
@property (nonatomic, copy) NSString *directoryName;
@property (nonatomic, copy) NSString *displayName;
@property (nonatomic, copy) NSString *version;
@property (nonatomic, assign) BOOL hasNativeCodeWarning;
@end

NSArray<OpenQ4AppleModInfo *> *OpenQ4_Apple_ScanMods(void);
NSString *OpenQ4_Apple_ActiveModDisplayName(void);
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Lowercase Windows-sourced mod folders/files without following symlinks or
// modifying engine-written savegames/configs.
void OpenQ4_Apple_NormalizeModFolders(void);

// Returns active mod directory name (empty string for base openQ4).
const char *OpenQ4_Apple_GetActiveMod(void);

// Persist a validated data-only mod selection (pass NULL or "" for base game).
bool OpenQ4_Apple_SetActiveMod(const char *dirName);

// Build startup arguments (+set fs_game <mod>). The engine keeps baseoq4's
// retained UI, fonts, strings, and iOS profile mounted beneath the mod, and
// the mod's mod.json "campaign" chooses its base, as on desktop.
const char *const *OpenQ4_Apple_BuildModStartupArgs(int *outCount);

#ifdef __cplusplus
}
#endif
