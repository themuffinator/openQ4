// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Push NSUserDefaults-backed Apple settings into engine CVars and shell modules.
void OpenQ4_Apple_SettingsApply(void);

// Thread-safe accessors backed by NSUserDefaults.
float OpenQ4_Apple_SettingFloat(const char *key, float fallback);
void OpenQ4_Apple_SettingSetFloat(const char *key, float value);
void OpenQ4_Apple_SettingSetString(const char *key, const char *value);

// Present / dismiss the UIKit settings sheet.
void OpenQ4_Apple_ShowSettings(void);
void OpenQ4_Apple_HideSettings(void);

#ifdef __cplusplus
}
#endif
