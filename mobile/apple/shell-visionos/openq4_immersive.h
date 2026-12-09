// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#import <CompositorServices/CompositorServices.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct openq4ImmersiveStats_s {
	int			frames;
	int			consumedPairs;
	int			withheldDrawables;
	int			invalidated;
	int			views;
	int			rateMaps;
	int			dedicatedLayout;
	int			foveatedLayered;
	int			drawableWidth;
	int			drawableHeight;
	int			panelWidth;
	int			panelHeight;
	float		dimSetting;
} openq4ImmersiveStats_t;

extern volatile int openq4_immStop;
extern volatile int openq4_immRunning;

// Entry point spawned on a dedicated render thread by SwiftUI's CompositorLayer.
void OpenQ4_Immersive_Run(cp_layer_renderer_t layer_renderer);

// World-locked panel placement & surroundings dimming controls.
void OpenQ4_Immersive_SetPanel(float distMeters, float halfWidthMeters, float halfHeightMeters);
void OpenQ4_Immersive_SetHeight(float heightMeters);
void OpenQ4_Immersive_GetPanel(float *distMeters, float *halfWidthMeters,
							   float *halfHeightMeters, float *heightMeters);
void OpenQ4_Immersive_SetDim(float dim01);
float OpenQ4_Immersive_GetDim(void);
void OpenQ4_Immersive_Recenter(void);
void OpenQ4_Immersive_GetStats(openq4ImmersiveStats_t *out);

#ifdef __cplusplus
}
#endif
