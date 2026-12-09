// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct openq4AppleMetrics_s {
	uint64_t	framesCompleted;
	uint64_t	availableMemoryBytes;
	int			thermalState; // 0=nominal, 1=fair, 2=serious, 3=critical
	double		lastFrameMs;
} openq4AppleMetrics_t;

void OpenQ4_Apple_MetricsInit(void);
void OpenQ4_Apple_MetricsRecordFrame(double frameMs);
void OpenQ4_Apple_MetricsSnapshot(openq4AppleMetrics_t *out);

#ifdef __cplusplus
}
#endif
