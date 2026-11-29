// Copyright (C) 2026 DarkMatter Productions
#ifndef __VULKAN_WINDOW_RECONCILE_H__
#define __VULKAN_WINDOW_RECONCILE_H__

#include <stdint.h>

/*
The swap-time window poll (vk_Backend.cpp). A swapchain can be rebuilt only
while no frame is open, and every frame that drew is still open when its swap
command runs, so the poll runs before the present and again after it, when the
frame has closed. That second poll is what lets a window-driven surface
(Wayland, where the driver never reports OUT_OF_DATE for a resize) follow the
window. From openQ4-ios.

The caller asks only for a window-driven surface: one with an extent of its
own reports a resize through SUBOPTIMAL or OUT_OF_DATE, and SDL's pixel size
can lag that by a frame. A swapchain whose extent stays different from the
window's pixel size would otherwise ask for a recreate after every present,
and each one idles the device. So each window size gets one attempt: the next
attempt waits until the size changes or the two agree again.
*/
struct vkWindowReconcile_t {
	int		attemptedWidth;
	int		attemptedHeight;
};

inline void VK_WindowReconcile_Reset( vkWindowReconcile_t &state ) {
	state.attemptedWidth = 0;
	state.attemptedHeight = 0;
}

// True when the swapchain should be rebuilt for this window size now.
inline bool VK_WindowReconcile_ShouldRecreate( vkWindowReconcile_t &state, int windowWidth, int windowHeight,
		uint32_t extentWidth, uint32_t extentHeight, bool frameOpen ) {
	if ( windowWidth <= 0 || windowHeight <= 0 ) {
		return false;	// minimized or unknown; the zero-extent path owns it
	}
	if ( (uint32_t)windowWidth == extentWidth && (uint32_t)windowHeight == extentHeight ) {
		VK_WindowReconcile_Reset( state );
		return false;
	}
	if ( frameOpen ) {
		return false;	// the open frame presents into the old swapchain
	}
	if ( windowWidth == state.attemptedWidth && windowHeight == state.attemptedHeight ) {
		return false;	// this size had its recreate; the surface chose another extent
	}
	state.attemptedWidth = windowWidth;
	state.attemptedHeight = windowHeight;
	return true;
}

#endif /* !__VULKAN_WINDOW_RECONCILE_H__ */
