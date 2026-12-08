// Copyright (C) 2026 DarkMatter Productions
#ifndef __VULKAN_PASS_TRACE_H__
#define __VULKAN_PASS_TRACE_H__

#include <stdint.h>
#include <string.h>

/*
One-frame Vulkan dynamic-rendering pass trace and tile load/store accounting.
Records each vkCmdBeginRendering scope during a single armed frame (r_vkPassTrace 1)
and counts color/depth attachment LOAD and depth STORE operations — the tile
memory transfers that dominate mobile and Apple Silicon TBDR bandwidth.
Adapted from openQ4-ios (IOS-02).
*/
static const int VK_PASS_TRACE_MAX_ENTRIES = 128;

typedef enum {
	VK_PASS_LOAD_NONE = 0,
	VK_PASS_LOAD_LOAD,
	VK_PASS_LOAD_CLEAR,
	VK_PASS_LOAD_DONT_CARE
} vkPassLoadOp_t;

typedef enum {
	VK_PASS_STORE_NONE = 0,
	VK_PASS_STORE_STORE,
	VK_PASS_STORE_DONT_CARE
} vkPassStoreOp_t;

struct vkPassTraceEntry_t {
	const char *		site;
	uint32_t			width;
	uint32_t			height;
	uint32_t			colorAttachmentCount;
	vkPassLoadOp_t		colorLoad;
	vkPassStoreOp_t		colorStore;
	vkPassLoadOp_t		depthLoad;
	vkPassStoreOp_t		depthStore;
	bool				hasStencil;
	uint32_t			draws;
};

struct vkPassLoadStoreCounts_t {
	uint64_t			passes;
	uint64_t			colorLoads;
	uint64_t			depthLoads;
	uint64_t			depthStores;
};

struct vkPassTrace_t {
	bool				armed;
	int					count;
	int					dropped;
	vkPassTraceEntry_t	entries[ VK_PASS_TRACE_MAX_ENTRIES ];
	vkPassLoadStoreCounts_t frameCounts;
};

inline const char *VK_PassTrace_LoadOpName( vkPassLoadOp_t op ) {
	switch ( op ) {
		case VK_PASS_LOAD_LOAD: return "LOAD";
		case VK_PASS_LOAD_CLEAR: return "CLEAR";
		case VK_PASS_LOAD_DONT_CARE: return "DONT_CARE";
		case VK_PASS_LOAD_NONE:
		default: return "none";
	}
}

inline const char *VK_PassTrace_StoreOpName( vkPassStoreOp_t op ) {
	switch ( op ) {
		case VK_PASS_STORE_STORE: return "STORE";
		case VK_PASS_STORE_DONT_CARE: return "DONT_CARE";
		case VK_PASS_STORE_NONE:
		default: return "none";
	}
}

inline void VK_PassTrace_Reset( vkPassTrace_t &trace ) {
	memset( &trace, 0, sizeof( trace ) );
}

inline void VK_PassTrace_Arm( vkPassTrace_t &trace ) {
	memset( &trace, 0, sizeof( trace ) );
	trace.armed = true;
}

inline void VK_PassTrace_AccumulateAttachmentOps( vkPassLoadStoreCounts_t &counts,
		uint32_t colorAttachmentCount, vkPassLoadOp_t colorLoad,
		vkPassLoadOp_t depthLoad, vkPassStoreOp_t depthStore ) {
	counts.passes++;
	if ( colorAttachmentCount > 0 && colorLoad == VK_PASS_LOAD_LOAD ) {
		counts.colorLoads += colorAttachmentCount;
	}
	if ( depthLoad == VK_PASS_LOAD_LOAD ) {
		counts.depthLoads++;
	}
	if ( depthStore == VK_PASS_STORE_STORE ) {
		counts.depthStores++;
	}
}

inline void VK_PassTrace_RecordPass( vkPassTrace_t &trace, const char *site,
		uint32_t width, uint32_t height, uint32_t colorAttachmentCount,
		vkPassLoadOp_t colorLoad, vkPassStoreOp_t colorStore,
		vkPassLoadOp_t depthLoad, vkPassStoreOp_t depthStore, bool hasStencil ) {
	if ( !trace.armed ) {
		return;
	}
	VK_PassTrace_AccumulateAttachmentOps( trace.frameCounts, colorAttachmentCount,
		colorLoad, depthLoad, depthStore );
	if ( trace.count >= VK_PASS_TRACE_MAX_ENTRIES ) {
		trace.dropped++;
		return;
	}
	vkPassTraceEntry_t &entry = trace.entries[ trace.count++ ];
	entry.site = site != NULL ? site : "unknown";
	entry.width = width;
	entry.height = height;
	entry.colorAttachmentCount = colorAttachmentCount;
	entry.colorLoad = colorLoad;
	entry.colorStore = colorStore;
	entry.depthLoad = depthLoad;
	entry.depthStore = depthStore;
	entry.hasStencil = hasStencil;
	entry.draws = 0;
}

inline void VK_PassTrace_NoteDraw( vkPassTrace_t &trace ) {
	if ( !trace.armed || trace.count <= 0 ) {
		return;
	}
	trace.entries[ trace.count - 1 ].draws++;
}

inline int VK_PassTrace_CountEmptyPasses( const vkPassTrace_t &trace ) {
	int empty = 0;
	for ( int i = 0; i < trace.count; ++i ) {
		if ( trace.entries[ i ].draws == 0 ) {
			empty++;
		}
	}
	return empty;
}

#endif /* !__VULKAN_PASS_TRACE_H__ */
