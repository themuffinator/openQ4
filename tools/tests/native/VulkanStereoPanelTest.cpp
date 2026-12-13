// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
// Native tests for Vulkan external stereo panel state, math, and teardown deferral.

#include "src/renderer/Vulkan/VulkanStereoPanel.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>

using namespace openq4::vk;

static int g_failures = 0;

static bool Near( float a, float b, float eps = 1e-4f ) {
	return std::fabs( a - b ) <= eps;
}

#define CHECK( cond )                                                                 \
	do {                                                                              \
		if ( !( cond ) ) {                                                            \
			std::fprintf( stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #cond ); \
			++g_failures;                                                             \
		}                                                                             \
	} while ( 0 )

static void TestExtentClamp() {
	// Below floor -> clamped up to 1920x1080.
	const StereoPanelExtent low = ClampStereoPanelExtent( 800, 600 );
	CHECK( low.width == 1920 && low.height == 1080 );

	// Above ceiling -> clamped down to 2880x1620.
	const StereoPanelExtent high = ClampStereoPanelExtent( 4096, 2160 );
	CHECK( high.width == 2880 && high.height == 1620 );

	// Odd mid-range dimensions align to even.
	const StereoPanelExtent odd = ClampStereoPanelExtent( 2561, 1441 );
	CHECK( odd.width == 2560 && odd.height == 1440 );
	CHECK( ( odd.width & 1 ) == 0 && ( odd.height & 1 ) == 0 );
}

static void TestStereoMath() {
	// Off-axis skew cancels eye translation at depth == convergence:
	// proj00*(x - e) + skew*(-conv) == proj00*x.
	const float proj00 = 1.0f;
	const float eyeOffset = 1.25f;
	const float conv = 240.0f;
	const float skew = ComputeEyeOffAxisSkew( proj00, eyeOffset, conv );
	const float projected = ( proj00 * ( 10.0f - eyeOffset ) + skew * ( -conv ) ) / conv;
	const float mono = ( proj00 * 10.0f ) / conv;
	CHECK( Near( projected, mono, 1e-5f ) );

	// Near-zero or NaN convergence never divides by zero.
	const float safeSkew = ComputeEyeOffAxisSkew( 1.0f, 1.0f, 0.0f );
	CHECK( Near( safeSkew, -1.0f / STEREO_MIN_CONVERGENCE_UNITS ) );
	const float nanSkew = ComputeEyeOffAxisSkew( std::numeric_limits<float>::quiet_NaN(), 1.0f, 128.0f );
	CHECK( Near( nanSkew, 0.0f ) );

	// Weapon convergence: depth 0 sits at weaponConvergence, +1 blends to worldConvergence.
	CHECK( Near( ComputeWeaponStereoConvergence( 240.0f, 24.0f, 0.0f ), 24.0f ) );
	CHECK( Near( ComputeWeaponStereoConvergence( 240.0f, 24.0f, 1.0f ), 240.0f ) );
	CHECK( Near( ComputeWeaponStereoConvergence( 240.0f, 24.0f, 0.5f ), 132.0f ) );
	CHECK( ComputeWeaponStereoConvergence( 240.0f, 24.0f, -1.0f ) >= STEREO_MIN_CONVERGENCE_UNITS );
}

static void TestStereoPublisherLifecycle() {
	StereoPanelPublisher pub;
	StereoPanelSnapshot snap;

	// Initially invalid until a complete pair is published.
	CHECK( !pub.AcquireLatest( snap ) );
	CHECK( !snap.valid && snap.completedPairs == 0 );

	// Publish complete pair (normal eye order).
	pub.PublishCompletedPair( 1920, 1080, 0x1001, 0x1002, 0x1003, true, false );
	CHECK( pub.AcquireLatest( snap ) );
	CHECK( snap.valid );
	CHECK( snap.completedPairs == 1 );
	CHECK( snap.width == 1920 && snap.height == 1080 );
	CHECK( snap.leftTexture == 0x1001 && snap.rightTexture == 0x1002 );
	CHECK( snap.screenTexture == 0x1003 && snap.hasScreenLayer );

	// Publish swapped eyes.
	pub.PublishCompletedPair( 2560, 1440, 0x2001, 0x2002, 0, false, true );
	CHECK( pub.AcquireLatest( snap ) );
	CHECK( snap.completedPairs == 2 );
	CHECK( snap.leftTexture == 0x2002 && snap.rightTexture == 0x2001 );
	CHECK( !snap.hasScreenLayer );

	// Resize / shutdown invalidation immediately revokes handles and bumps generation.
	const uint64_t genBefore = snap.generation;
	pub.BeginResizeOrShutdown();
	CHECK( !pub.AcquireLatest( snap ) );
	CHECK( !snap.valid );
	CHECK( snap.leftTexture == 0 && snap.rightTexture == 0 && snap.screenTexture == 0 );
	CHECK( snap.generation == genBefore + 1 );

	// Incomplete pair (missing right eye) refuses publication and stays invalid.
	pub.PublishCompletedPair( 1920, 1080, 0x3001, 0, 0x3003, true, false );
	CHECK( !pub.AcquireLatest( snap ) );
}

static constexpr int kConcurrentPublishes = 20000;
static constexpr int kConcurrentInvalidates = 20000;

// The engine thread publishes while the visionOS main queue invalidates and the
// compositor reads. Every snapshot a reader gets must be one writer's whole
// update, and once both writers stop the sequence must rest even.
static void TestStereoPublisherConcurrentWriters() {
	StereoPanelPublisher pub;
	std::atomic<int> writersRunning{ 2 };
	std::atomic<int> torn{ 0 };
	std::atomic<int> regressed{ 0 };

	std::thread reader( [&pub, &writersRunning, &torn, &regressed]() {
		uint64_t lastGeneration = 0;
		uint64_t lastPairs = 0;
		while ( writersRunning.load( std::memory_order_acquire ) > 0 ) {
			StereoPanelSnapshot snap;
			if ( pub.AcquireLatest( snap ) ) {
				// Publisher tuples are ( n, n, n, n + 1, n + 2 ).
				const uintptr_t n = static_cast<uintptr_t>( snap.width );
				const bool whole = snap.width > 0 && snap.height == snap.width
					&& snap.leftTexture == n && snap.rightTexture == n + 1
					&& snap.screenTexture == n + 2 && snap.hasScreenLayer;
				if ( !whole ) {
					torn.fetch_add( 1, std::memory_order_relaxed );
				}
				if ( snap.generation < lastGeneration || snap.completedPairs < lastPairs ) {
					regressed.fetch_add( 1, std::memory_order_relaxed );
				}
				lastGeneration = snap.generation;
				lastPairs = snap.completedPairs;
			} else if ( snap.valid || snap.width != 0 || snap.height != 0 || snap.leftTexture != 0
					|| snap.rightTexture != 0 || snap.screenTexture != 0 || snap.hasScreenLayer ) {
				// An invalid snapshot never carries a handle or an extent.
				torn.fetch_add( 1, std::memory_order_relaxed );
			}
		}
	} );
	std::thread publisher( [&pub, &writersRunning]() {
		for ( int i = 1; i <= kConcurrentPublishes; ++i ) {
			const uintptr_t n = static_cast<uintptr_t>( i );
			pub.PublishCompletedPair( i, i, n, n + 1, n + 2, true, false );
		}
		writersRunning.fetch_sub( 1, std::memory_order_release );
	} );
	std::thread invalidator( [&pub, &writersRunning]() {
		for ( int i = 0; i < kConcurrentInvalidates; ++i ) {
			pub.BeginResizeOrShutdown();
		}
		writersRunning.fetch_sub( 1, std::memory_order_release );
	} );
	publisher.join();
	invalidator.join();
	reader.join();

	CHECK( torn.load() == 0 );
	CHECK( regressed.load() == 0 );

	// A sequence left odd at rest would hide this publish from every reader.
	pub.PublishCompletedPair( 7, 7, 7, 8, 9, true, false );
	StereoPanelSnapshot snap;
	CHECK( pub.AcquireLatest( snap ) );
	CHECK( snap.width == 7 && snap.leftTexture == 7 && snap.rightTexture == 8 && snap.screenTexture == 9 );
	CHECK( snap.completedPairs == static_cast<uint64_t>( kConcurrentPublishes ) + 1 );
	CHECK( snap.generation == static_cast<uint64_t>( kConcurrentInvalidates ) );
}

static void TestTeardownDeferral() {
	int waitStart = 0;

	// Not holding -> proceed immediately.
	CHECK( EvaluateTeardownDeferral( false, 1000, waitStart, 10000 ) == TeardownDeferralDecision::ProceedNow );
	CHECK( waitStart == 0 );

	// Hold starts -> DeferFirstFrame and records timestamp.
	CHECK( EvaluateTeardownDeferral( true, 5000, waitStart, 10000 ) == TeardownDeferralDecision::DeferFirstFrame );
	CHECK( waitStart == 5000 );

	// Within 10s -> DeferWaiting.
	CHECK( EvaluateTeardownDeferral( true, 12000, waitStart, 10000 ) == TeardownDeferralDecision::DeferWaiting );

	// Past 10s -> ProceedTimedOut and clears timer.
	CHECK( EvaluateTeardownDeferral( true, 15001, waitStart, 10000 ) == TeardownDeferralDecision::ProceedTimedOut );
	CHECK( waitStart == 0 );

	// Hold clears before timeout -> ProceedNow and clears timer.
	CHECK( EvaluateTeardownDeferral( true, 20000, waitStart, 10000 ) == TeardownDeferralDecision::DeferFirstFrame );
	CHECK( EvaluateTeardownDeferral( false, 20500, waitStart, 10000 ) == TeardownDeferralDecision::ProceedNow );
	CHECK( waitStart == 0 );
}

int main() {
	TestExtentClamp();
	TestStereoMath();
	TestStereoPublisherLifecycle();
	TestStereoPublisherConcurrentWriters();
	TestTeardownDeferral();

	if ( g_failures != 0 ) {
		std::fprintf( stderr, "VulkanStereoPanelTest FAILED (%d failure(s))\n", g_failures );
		return 1;
	}
	std::printf( "VulkanStereoPanelTest PASS\n" );
	return 0;
}
