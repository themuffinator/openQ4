// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Thread-safe queue used by UIKit controls, deep links, and (in DEBUG builds)
// the developer console bridge to hand commands to the engine thread.
void OpenQ4_Apple_QueueConsoleCommand(const char *cmd);

// Drain queued commands on the engine thread (called from OpenQ4_Apple_PreFrame).
void OpenQ4_Apple_DrainConsoleCommands(void);

// Developer console bridge (TCP loopback, compiled ONLY in DEBUG non-public builds).
// In Release / OPENQ4_PUBLIC_BUILD builds these are compiled to inert no-ops.
bool OpenQ4_Apple_BridgeEnabled(void);
void OpenQ4_Apple_BridgeStart(void);

#ifdef __cplusplus
}
#endif
