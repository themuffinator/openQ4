// Copyright (C) 2026 DarkMatter Productions

#include "src/renderer/Vulkan/VulkanRecreateAccounting.h"
#include "src/renderer/Vulkan/VulkanPassTrace.h"

#include <cstdio>
#include <cstring>

static int failures = 0;

static void Expect( bool condition, const char *name ) {
	if ( !condition ) {
		std::fprintf( stderr, "FAIL: %s\n", name );
		++failures;
	}
}

int main() {
	// 1. Recreate accounting: reset, per-reason recording, window drain, lifetime retention.
	vkRecreateAccounting_t acc;
	VK_RecreateAccounting_Reset( acc );
	Expect( VK_RecreateAccounting_LifetimeTotal( acc ) == 0, "fresh accounting has zero total" );
	Expect( !acc.hasLast, "fresh accounting has no last reason" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_POLL ), "poll" ) == 0, "poll reason name" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_ACQUIRE ), "acquire" ) == 0, "acquire reason name" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_PRESENT_SUBOPTIMAL ), "present-suboptimal" ) == 0, "suboptimal reason name" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_PRESENT_OUT_OF_DATE ), "present-out-of-date" ) == 0, "out-of-date reason name" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_SWAP_INTERVAL ), "swap-interval" ) == 0, "swap-interval reason name" );
	Expect( std::strcmp( VK_RecreateAccounting_ReasonName( VK_RECREATE_HDR_OUTPUT ), "hdr-output" ) == 0, "hdr-output reason name" );

	VK_RecreateAccounting_Record( acc, VK_RECREATE_POLL, 1920, 1080 );
	VK_RecreateAccounting_Record( acc, VK_RECREATE_ACQUIRE, 1920, 1080 );
	VK_RecreateAccounting_Record( acc, VK_RECREATE_ACQUIRE, 1280, 720 );
	VK_RecreateAccounting_Record( acc, VK_RECREATE_SWAP_INTERVAL, 1280, 720 );
	// The count is the out-of-range reason a caller can pass: the enum has no
	// fixed underlying type, so casting a larger integer to it is undefined.
	VK_RecreateAccounting_Record( acc, VK_RECREATE_REASON_COUNT, 1280, 720 );
	VK_RecreateAccounting_RecordSurfaceRecovery( acc );

	Expect( VK_RecreateAccounting_LifetimeTotal( acc ) == 5, "lifetime total accumulates all reasons" );
	Expect( acc.lifetimeCounts[ VK_RECREATE_ACQUIRE ] == 2, "acquire count is 2" );
	Expect( acc.lifetimeCounts[ VK_RECREATE_OTHER ] == 1, "invalid reason falls back to other" );
	Expect( acc.surfaceRecoveries == 1, "surface recovery counted" );
	Expect( acc.hasLast && acc.lastReason == VK_RECREATE_OTHER && acc.lastWidth == 1280 && acc.lastHeight == 720, "last extent and reason tracked" );

	uint64_t windowCounts[ VK_RECREATE_REASON_COUNT ];
	const uint64_t windowTotal = VK_RecreateAccounting_TakeWindow( acc, windowCounts );
	Expect( windowTotal == 5, "first window drain returns 5" );
	Expect( windowCounts[ VK_RECREATE_POLL ] == 1 && windowCounts[ VK_RECREATE_SWAP_INTERVAL ] == 1, "window counts match recorded reasons" );
	Expect( VK_RecreateAccounting_TakeWindow( acc, windowCounts ) == 0, "second window drain is zeroed" );
	Expect( VK_RecreateAccounting_LifetimeTotal( acc ) == 5, "window drain preserves lifetime totals" );

	// 2. Pass trace: unarmed ignores, arm captures passes/draws/empty count, drops past capacity.
	vkPassTrace_t trace;
	VK_PassTrace_Reset( trace );
	VK_PassTrace_RecordPass( trace, "ignored", 640, 480, 1, VK_PASS_LOAD_CLEAR, VK_PASS_STORE_STORE, VK_PASS_LOAD_CLEAR, VK_PASS_STORE_DONT_CARE, true );
	Expect( trace.count == 0 && trace.frameCounts.passes == 0, "unarmed pass trace records nothing" );

	VK_PassTrace_Arm( trace );
	Expect( trace.armed && trace.count == 0, "arm activates empty trace" );
	VK_PassTrace_RecordPass( trace, "main", 2560, 1440, 1, VK_PASS_LOAD_CLEAR, VK_PASS_STORE_STORE, VK_PASS_LOAD_CLEAR, VK_PASS_STORE_STORE, true );
	VK_PassTrace_NoteDraw( trace );
	VK_PassTrace_NoteDraw( trace );
	VK_PassTrace_RecordPass( trace, "depth-resolve", 2560, 1440, 0, VK_PASS_LOAD_NONE, VK_PASS_STORE_NONE, VK_PASS_LOAD_LOAD, VK_PASS_STORE_STORE, false );
	VK_PassTrace_RecordPass( trace, "main-resume", 2560, 1440, 2, VK_PASS_LOAD_LOAD, VK_PASS_STORE_STORE, VK_PASS_LOAD_LOAD, VK_PASS_STORE_DONT_CARE, true );
	VK_PassTrace_NoteDraw( trace );

	Expect( trace.count == 3 && trace.dropped == 0, "recorded 3 passes without drops" );
	Expect( trace.frameCounts.passes == 3, "frame pass counter is 3" );
	Expect( trace.frameCounts.colorLoads == 2, "2 color attachments loaded on resume" );
	Expect( trace.frameCounts.depthLoads == 2, "2 depth loads across resolve and resume" );
	Expect( trace.frameCounts.depthStores == 2, "2 depth stores across main and resolve" );
	Expect( trace.entries[ 0 ].draws == 2 && trace.entries[ 1 ].draws == 0 && trace.entries[ 2 ].draws == 1, "per-pass draw counts tracked" );
	Expect( VK_PassTrace_CountEmptyPasses( trace ) == 1, "empty pass detector identifies zero-draw pass" );
	Expect( std::strcmp( VK_PassTrace_LoadOpName( VK_PASS_LOAD_DONT_CARE ), "DONT_CARE" ) == 0, "load op name" );
	Expect( std::strcmp( VK_PassTrace_StoreOpName( VK_PASS_STORE_STORE ), "STORE" ) == 0, "store op name" );

	// Overflow test: beyond VK_PASS_TRACE_MAX_ENTRIES drops entries but still counts frame ops.
	for ( int i = 0; i < VK_PASS_TRACE_MAX_ENTRIES + 5; ++i ) {
		VK_PassTrace_RecordPass( trace, "extra", 64, 64, 1, VK_PASS_LOAD_LOAD, VK_PASS_STORE_STORE, VK_PASS_LOAD_NONE, VK_PASS_STORE_NONE, false );
	}
	Expect( trace.count == VK_PASS_TRACE_MAX_ENTRIES, "entry buffer caps at VK_PASS_TRACE_MAX_ENTRIES" );
	Expect( trace.dropped == 8, "dropped count matches overflow passes" );
	Expect( trace.frameCounts.passes == static_cast<uint64_t>( 3 + VK_PASS_TRACE_MAX_ENTRIES + 5 ), "frame total still counts overflow passes" );

	if ( failures != 0 ) {
		std::fprintf( stderr, "VulkanDiagnosticsCoreTest: %d failure(s)\n", failures );
		return 1;
	}
	std::printf( "VulkanDiagnosticsCoreTest: all checks passed\n" );
	return 0;
}
