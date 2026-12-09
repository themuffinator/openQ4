// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Configure AVAudioSession and observe interruptions, route changes, and
// secondary-audio ducking. Smooth gain glides drive openQ4's non-archived
// Sys_SetHostAudioDuckGain() without mutating archived s_volume.
void OpenQ4_Apple_AudioInit(void);
void OpenQ4_Apple_AudioTickFrame(float dtSeconds);
void OpenQ4_Apple_AudioSetMixWithOthers(bool mixWithOthers);
bool OpenQ4_Apple_AudioGetMixWithOthers(void);
bool OpenQ4_Apple_AudioIsInterrupted(void);
void OpenQ4_Apple_AudioSetBackgrounded(bool backgrounded);

#ifdef __cplusplus
}
#endif
