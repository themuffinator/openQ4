// Copyright (C) 2026 DarkMatter Productions
#ifndef __VULKAN_RECREATE_ACCOUNTING_H__
#define __VULKAN_RECREATE_ACCOUNTING_H__

#include <stdint.h>
#include <string.h>

/*
Swapchain recreate accounting (VulkanDevice.cpp).
Every swapchain recreation performs vkDeviceWaitIdle and rebuilds per-image
objects; tracking the trigger reason lets diagnostics distinguish a real
resize or swap-interval change from recurring acquire/present invalidation.
Adapted from openQ4-ios (IOS-02).
*/
typedef enum {
	VK_RECREATE_POLL = 0,               // window pixel size differed on a window-driven surface
	VK_RECREATE_ACQUIRE,                // vkAcquireNextImageKHR returned OUT_OF_DATE
	VK_RECREATE_PRESENT_SUBOPTIMAL,     // vkQueuePresentKHR returned SUBOPTIMAL with changed extent
	VK_RECREATE_PRESENT_OUT_OF_DATE,    // vkQueuePresentKHR returned OUT_OF_DATE
	VK_RECREATE_SWAP_INTERVAL,          // requested swap interval changed
	VK_RECREATE_HDR_OUTPUT,             // requested or display HDR output state changed
	VK_RECREATE_OTHER,                  // explicit recovery, withheld images, or torn-down swapchain
	VK_RECREATE_REASON_COUNT
} vkRecreateReason_t;

struct vkRecreateAccounting_t {
	uint64_t			lifetimeCounts[ VK_RECREATE_REASON_COUNT ];
	uint64_t			windowCounts[ VK_RECREATE_REASON_COUNT ];
	uint64_t			surfaceRecoveries;
	vkRecreateReason_t	lastReason;
	uint32_t			lastWidth;
	uint32_t			lastHeight;
	bool				hasLast;
};

inline const char *VK_RecreateAccounting_ReasonName( vkRecreateReason_t reason ) {
	switch ( reason ) {
		case VK_RECREATE_POLL: return "poll";
		case VK_RECREATE_ACQUIRE: return "acquire";
		case VK_RECREATE_PRESENT_SUBOPTIMAL: return "present-suboptimal";
		case VK_RECREATE_PRESENT_OUT_OF_DATE: return "present-out-of-date";
		case VK_RECREATE_SWAP_INTERVAL: return "swap-interval";
		case VK_RECREATE_HDR_OUTPUT: return "hdr-output";
		case VK_RECREATE_OTHER:
		default: return "other";
	}
}

inline void VK_RecreateAccounting_Reset( vkRecreateAccounting_t &state ) {
	memset( &state, 0, sizeof( state ) );
	state.lastReason = VK_RECREATE_OTHER;
}

inline void VK_RecreateAccounting_Record( vkRecreateAccounting_t &state, vkRecreateReason_t reason,
		uint32_t width, uint32_t height ) {
	if ( reason < 0 || reason >= VK_RECREATE_REASON_COUNT ) {
		reason = VK_RECREATE_OTHER;
	}
	state.lifetimeCounts[ reason ]++;
	state.windowCounts[ reason ]++;
	state.lastReason = reason;
	state.lastWidth = width;
	state.lastHeight = height;
	state.hasLast = true;
}

inline void VK_RecreateAccounting_RecordSurfaceRecovery( vkRecreateAccounting_t &state ) {
	state.surfaceRecoveries++;
}

inline uint64_t VK_RecreateAccounting_LifetimeTotal( const vkRecreateAccounting_t &state ) {
	uint64_t total = 0;
	for ( int i = 0; i < VK_RECREATE_REASON_COUNT; ++i ) {
		total += state.lifetimeCounts[ i ];
	}
	return total;
}

inline uint64_t VK_RecreateAccounting_TakeWindow( vkRecreateAccounting_t &state,
		uint64_t outCounts[ VK_RECREATE_REASON_COUNT ] ) {
	uint64_t total = 0;
	for ( int i = 0; i < VK_RECREATE_REASON_COUNT; ++i ) {
		total += state.windowCounts[ i ];
		if ( outCounts != NULL ) {
			outCounts[ i ] = state.windowCounts[ i ];
		}
		state.windowCounts[ i ] = 0;
	}
	return total;
}

#endif /* !__VULKAN_RECREATE_ACCOUNTING_H__ */
