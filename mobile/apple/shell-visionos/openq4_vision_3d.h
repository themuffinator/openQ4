// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Toggle visionOS world-locked stereo 3D panel mode (1 = enter, 0 = exit).
void OpenQ4_Vision3D_Set(int on);
int OpenQ4_Vision3D_IsOn(void);

// Lifecycle callbacks from SwiftUI and the compositor thread.
void OpenQ4_Vision3D_SpaceOpened(void);
void OpenQ4_Vision3D_Finalize(void);
void OpenQ4_Vision3D_ImmersiveEnded(void);

// Engine teardown deferral hook (referenced weakly by src/framework/Common.cpp).
int OpenQ4_Vision3D_HoldRendererTeardown(void);

// Diagnostics recorded from OpenQ4CompositorConfiguration and spatial audio setup.
void OpenQ4_Vision3D_NoteLayoutCaps(int dedicated, int layered, int shared,
									int supportsFov, int wantFov, int fovEnabled);
void OpenQ4_Vision3D_NoteSpatialAudio(int state);

#ifdef __cplusplus
}
#endif
