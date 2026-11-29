// Copyright (C) 2026 DarkMatter Productions
// The swap-time window poll's decision (VulkanWindowReconcile.h), driven
// through a simulated swapchain whose surface may refuse the window's size.
#include "../../../src/renderer/Vulkan/VulkanWindowReconcile.h"
#include <cstdio>
#include <cstdlib>

namespace {

int checks = 0;
void Require( bool condition, const char *message ) {
	if ( !condition ) {
		std::fprintf( stderr, "VulkanWindowReconcileTest: %s\n", message );
		std::exit( 1 );
	}
	checks++;
}

// A swapchain whose recreate takes the window size, unless the surface pins
// its own extent (a concrete currentExtent the window does not match).
struct Swapchain {
	vkWindowReconcile_t poll;
	uint32_t width = 1280, height = 720;
	bool pinned = false;
	uint32_t pinnedWidth = 0, pinnedHeight = 0;
	int recreates = 0;

	Swapchain() { VK_WindowReconcile_Reset( poll ); }

	// One frame: the poll before the present (frame open) and after it.
	void Frame( int windowWidth, int windowHeight ) {
		for ( int pass = 0; pass < 2; pass++ ) {
			const bool frameOpen = pass == 0;
			if ( VK_WindowReconcile_ShouldRecreate( poll, windowWidth, windowHeight, width, height, frameOpen ) ) {
				recreates++;
				width = pinned ? pinnedWidth : (uint32_t)windowWidth;
				height = pinned ? pinnedHeight : (uint32_t)windowHeight;
			}
		}
	}
};

}

int main() {
	{
		Swapchain chain;
		chain.Frame( 1280, 720 );
		Require( chain.recreates == 0, "a matching window never recreates" );
		chain.Frame( 1600, 900 );
		Require( chain.recreates == 1 && chain.width == 1600 && chain.height == 900,
			"a resized window is adopted after the present of the same frame" );
		for ( int i = 0; i < 10; i++ ) {
			chain.Frame( 1600, 900 );
		}
		Require( chain.recreates == 1, "an adopted size does not recreate again" );
	}
	{
		Swapchain chain;
		chain.pinned = true;
		chain.pinnedWidth = 1280;
		chain.pinnedHeight = 720;
		for ( int i = 0; i < 100; i++ ) {
			chain.Frame( 1281, 721 );
		}
		Require( chain.recreates == 1, "a surface that keeps its own extent costs one recreate, not one per frame" );
		chain.Frame( 1400, 800 );
		Require( chain.recreates == 2, "a new window size gets a fresh attempt" );
		chain.Frame( 1280, 720 );
		chain.Frame( 1281, 721 );
		Require( chain.recreates == 3, "agreeing again re-arms the attempt for an earlier size" );
	}
	{
		Swapchain chain;
		chain.Frame( 0, 0 );
		chain.Frame( -1, 720 );
		Require( chain.recreates == 0, "a minimized or unknown window is left to the zero-extent path" );
	}
	{
		vkWindowReconcile_t poll;
		VK_WindowReconcile_Reset( poll );
		Require( !VK_WindowReconcile_ShouldRecreate( poll, 800, 600, 1280, 720, true ),
			"an open frame never recreates" );
		Require( VK_WindowReconcile_ShouldRecreate( poll, 800, 600, 1280, 720, false ),
			"the closed frame that follows does" );
	}
	std::printf( "VulkanWindowReconcileTest: %d checks passed\n", checks );
	return 0;
}
