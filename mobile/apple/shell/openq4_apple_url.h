// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Install iOS UIApplicationDelegate / UISceneDelegate URL hooks before main().
void OpenQ4_Apple_InstallURLHandler(void);

// Parse and enqueue an openq4:// deep link (safe allowlist via AppleMobileCore.h).
void OpenQ4_Apple_HandleURL(const char *urlStr);

// Drain validated commands onto the engine command queue once init completes.
void OpenQ4_Apple_DrainPendingURLs(void);

// Mark engine startup complete so queued deep links may execute.
void OpenQ4_Apple_MarkEngineReadyForURLs(void);

// Print active delegate hook diagnostic information.
void OpenQ4_Apple_ReportURLHandler(void);

#ifdef __cplusplus
}
#endif
