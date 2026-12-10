/*
===========================================================================

openQ4 — Unified Per-Resource Asset Residency Accounting (CORE-13 / TOOL-06)

Tracks resident bytes, static vs. dynamic level lifetime, cross-level LRU
retention, hits, and eviction counts across textures, models, and audio so
both console diagnostics (listAssetResidency) and the interactive developer
profiler (TOOL-06) can inspect memory usage without allocating.

===========================================================================
*/

#ifndef __ASSET_RESIDENCY_H__
#define __ASSET_RESIDENCY_H__

struct assetSubsystemResidency_t {
	int64	residentBytes = 0;		// total currently resident bytes
	int64	staticBytes = 0;		// persistent / outside-level / intrinsic bytes
	int64	dynamicBytes = 0;		// active current-level bytes
	int64	retainedLruBytes = 0;	// unreferenced cross-level LRU cache bytes
	int64	peakResidentBytes = 0;	// high-water resident mark
	int		residentCount = 0;
	int		staticCount = 0;
	int		dynamicCount = 0;
	int		retainedLruCount = 0;
	int64	lruHits = 0;			// cumulative cross-level reuses without reload
	int64	lruEvictions = 0;		// cumulative evictions (budget / slot / pure / pressure)
};

struct assetMipStreamingStats_t {
	bool	enabled = false;
	int		entryMaxDimension = 256;
	int		pendingCount = 0;
	int		promotedCount = 0;
	int		budgetSkippedCount = 0;
	int64	promotedBytes = 0;
};

struct assetResidencySnapshot_t {
	assetSubsystemResidency_t	textures;
	assetSubsystemResidency_t	models;
	assetSubsystemResidency_t	audio;
	assetMipStreamingStats_t	mipStreaming;
	int64						retentionBudgetBytes = 0;
	int64						vramLimitBytes = 0;
};

void	R_GetModelResidencyStats( assetSubsystemResidency_t &out );
int		R_EvictRetainedLruModels( const char *reason );
void	R_GetAssetResidencySnapshot( assetResidencySnapshot_t &out );

#endif /* !__ASSET_RESIDENCY_H__ */
