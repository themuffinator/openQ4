// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

const char *OpenQ4_Apple_MvkEnvApplied(void);
int OpenQ4_Apple_MvkEnvSet(const char *key, const char *value);
void OpenQ4_Apple_MvkEnvClear(void);

#ifdef __cplusplus
}
#endif
