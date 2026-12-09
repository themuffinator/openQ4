// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#ifdef __OBJC__
#import <Foundation/Foundation.h>
NSString *OpenQ4_Apple_Localized(NSString *key);
#define OpenQ4_L(key) OpenQ4_Apple_Localized(key)
#endif

#ifdef __cplusplus
extern "C" {
#endif

const char *OpenQ4_Apple_LocalizedCString(const char *key);

#ifdef __cplusplus
}
#endif
