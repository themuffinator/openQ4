// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

/*
===============================================================================

	External stereo panel presentation state & math (IOS-04 / visionOS).

	Header-only C++17/20 core shared between Vulkan/vk_VRPresentation.cpp,
	RenderSystem_vr.cpp, Common.cpp teardown deferral, and native CI tests.

	Provides:
	  - Panel resolution clamping (1920x1080 floor .. 2880x1620 ceiling, even)
	  - Off-axis eye projection skew and weapon-plane convergence math
	  - Atomic completed-pair publication with resize/shutdown invalidation gate
	  - Bounded renderer-teardown deferral while an external 3D space exits

===============================================================================
*/

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <thread>

namespace openq4::vk {

constexpr int STEREO_PANEL_MIN_WIDTH = 1920;
constexpr int STEREO_PANEL_MIN_HEIGHT = 1080;
constexpr int STEREO_PANEL_MAX_WIDTH = 2880;
constexpr int STEREO_PANEL_MAX_HEIGHT = 1620;
constexpr float STEREO_MIN_CONVERGENCE_UNITS = 8.0f;

struct StereoPanelExtent {
	int width = STEREO_PANEL_MIN_WIDTH;
	int height = STEREO_PANEL_MIN_HEIGHT;
};

// Clamp external stereo panel dimensions into the supported even-aligned range
// [1920x1080 .. 2880x1620] so half-resolution passes never see odd extents.
inline StereoPanelExtent ClampStereoPanelExtent( int requestedWidth, int requestedHeight ) noexcept {
	StereoPanelExtent out;
	int w = (std::clamp)( requestedWidth, STEREO_PANEL_MIN_WIDTH, STEREO_PANEL_MAX_WIDTH );
	int h = (std::clamp)( requestedHeight, STEREO_PANEL_MIN_HEIGHT, STEREO_PANEL_MAX_HEIGHT );
	w &= ~1;
	h &= ~1;
	out.width = (std::max)( w, STEREO_PANEL_MIN_WIDTH );
	out.height = (std::max)( h, STEREO_PANEL_MIN_HEIGHT );
	return out;
}

// Compute off-axis projection skew term for P[8]:
//   proj00 * (x - eyeOffset) + P[8] * (-convergence) == proj00 * x / convergence
//   => deltaP8 = -proj00 * eyeOffset / convergence.
inline float ComputeEyeOffAxisSkew( float proj00, float eyeOffset, float convergence ) noexcept {
	if ( !std::isfinite( proj00 ) || !std::isfinite( eyeOffset ) || !std::isfinite( convergence ) ) {
		return 0.0f;
	}
	const float conv = (std::max)( convergence, STEREO_MIN_CONVERGENCE_UNITS );
	return -( proj00 * eyeOffset ) / conv;
}

// Blend weapon stereo convergence between the comfortable panel plane
// (weaponConvergence, depth=0) and world convergence (depth=+1), or push
// slightly behind the panel for negative depth (-1..0).
inline float ComputeWeaponStereoConvergence(
	float worldConvergence,
	float weaponConvergence,
	float weaponDepth ) noexcept {
	const float worldConv = std::isfinite( worldConvergence )
		? (std::max)( worldConvergence, STEREO_MIN_CONVERGENCE_UNITS )
		: 240.0f;
	const float gunConv = std::isfinite( weaponConvergence )
		? (std::max)( weaponConvergence, STEREO_MIN_CONVERGENCE_UNITS )
		: 24.0f;
	const float t = std::isfinite( weaponDepth ) ? (std::clamp)( weaponDepth, -1.0f, 1.0f ) : 0.0f;
	if ( t >= 0.0f ) {
		return (std::max)( gunConv + ( worldConv - gunConv ) * t, STEREO_MIN_CONVERGENCE_UNITS );
	}
	// Negative depth pulls the weapon slightly behind the panel plane.
	return (std::max)( gunConv * ( 1.0f + 0.5f * t ), STEREO_MIN_CONVERGENCE_UNITS );
}

struct StereoPanelSnapshot {
	bool		valid = false;
	uint64_t	generation = 0;
	uint64_t	completedPairs = 0;
	int			width = 0;
	int			height = 0;
	uintptr_t	leftTexture = 0;
	uintptr_t	rightTexture = 0;
	uintptr_t	screenTexture = 0;
	bool		hasScreenLayer = false;
};

// Seqlock publisher for external stereo panel compositors; readers never block.
// The engine thread writes a completed L/R + screen snapshot only after both
// eyes have rendered; BeginResizeOrShutdown() immediately invalidates readers
// before Vulkan destroys/recreates the underlying eye images. The visionOS
// host also invalidates from its main queue, so writers take turns: each one
// claims the sequence by moving it from even to odd.
class StereoPanelPublisher {
public:
	void BeginResizeOrShutdown() noexcept {
		const uint64_t seq = BeginWrite();
		m_valid.store( false, std::memory_order_relaxed );
		m_leftTexture.store( 0, std::memory_order_relaxed );
		m_rightTexture.store( 0, std::memory_order_relaxed );
		m_screenTexture.store( 0, std::memory_order_relaxed );
		m_hasScreenLayer.store( false, std::memory_order_relaxed );
		m_width.store( 0, std::memory_order_relaxed );
		m_height.store( 0, std::memory_order_relaxed );
		m_generation.fetch_add( 1, std::memory_order_relaxed );
		EndWrite( seq );
	}

	void PublishCompletedPair(
		int width,
		int height,
		uintptr_t leftTexture,
		uintptr_t rightTexture,
		uintptr_t screenTexture,
		bool hasScreenLayer,
		bool swapEyes ) noexcept {
		if ( width <= 0 || height <= 0 || leftTexture == 0 || rightTexture == 0 ) {
			BeginResizeOrShutdown();
			return;
		}
		const uint64_t seq = BeginWrite();
		m_width.store( width, std::memory_order_relaxed );
		m_height.store( height, std::memory_order_relaxed );
		m_leftTexture.store( swapEyes ? rightTexture : leftTexture, std::memory_order_relaxed );
		m_rightTexture.store( swapEyes ? leftTexture : rightTexture, std::memory_order_relaxed );
		m_screenTexture.store( screenTexture, std::memory_order_relaxed );
		m_hasScreenLayer.store( hasScreenLayer && screenTexture != 0, std::memory_order_relaxed );
		m_valid.store( true, std::memory_order_relaxed );
		m_completedPairs.fetch_add( 1, std::memory_order_relaxed );
		EndWrite( seq );
	}

	bool AcquireLatest( StereoPanelSnapshot &out ) const noexcept {
		for ( int attempt = 0; attempt < 8; ++attempt ) {
			const uint64_t seq1 = m_seq.load( std::memory_order_acquire );
			if ( ( seq1 & 1u ) != 0u ) {
				continue;
			}
			StereoPanelSnapshot snap;
			snap.valid = m_valid.load( std::memory_order_relaxed );
			snap.generation = m_generation.load( std::memory_order_relaxed );
			snap.completedPairs = m_completedPairs.load( std::memory_order_relaxed );
			snap.width = m_width.load( std::memory_order_relaxed );
			snap.height = m_height.load( std::memory_order_relaxed );
			snap.leftTexture = m_leftTexture.load( std::memory_order_relaxed );
			snap.rightTexture = m_rightTexture.load( std::memory_order_relaxed );
			snap.screenTexture = m_screenTexture.load( std::memory_order_relaxed );
			snap.hasScreenLayer = m_hasScreenLayer.load( std::memory_order_relaxed );

			std::atomic_thread_fence( std::memory_order_acquire );
			const uint64_t seq2 = m_seq.load( std::memory_order_relaxed );
			if ( seq1 == seq2 ) {
				out = snap;
				return snap.valid;
			}
		}
		out = {};
		return false;
	}

	uint64_t Generation() const noexcept {
		StereoPanelSnapshot snap;
		(void)AcquireLatest( snap );
		return snap.generation;
	}

private:
	// Claims the writer slot: waits while another writer holds the sequence odd,
	// then moves it from even to odd. A release store of the odd value would not
	// order the payload stores that follow it; the release fence does, so a
	// reader that sees any new payload also sees the sequence change.
	uint64_t BeginWrite() noexcept {
		uint64_t seq = m_seq.load( std::memory_order_relaxed );
		for ( ;; ) {
			if ( ( seq & 1u ) != 0u ) {
				std::this_thread::yield();
				seq = m_seq.load( std::memory_order_relaxed );
				continue;
			}
			if ( m_seq.compare_exchange_weak( seq, seq + 1, std::memory_order_acquire, std::memory_order_relaxed ) ) {
				break;
			}
		}
		std::atomic_thread_fence( std::memory_order_release );
		return seq;
	}

	void EndWrite( uint64_t seq ) noexcept {
		m_seq.store( seq + 2, std::memory_order_release );
	}

	std::atomic<uint64_t>	m_seq{ 0 };
	std::atomic<bool>		m_valid{ false };
	std::atomic<uint64_t>	m_generation{ 0 };
	std::atomic<uint64_t>	m_completedPairs{ 0 };
	std::atomic<int>		m_width{ 0 };
	std::atomic<int>		m_height{ 0 };
	std::atomic<uintptr_t>	m_leftTexture{ 0 };
	std::atomic<uintptr_t>	m_rightTexture{ 0 };
	std::atomic<uintptr_t>	m_screenTexture{ 0 };
	std::atomic<bool>		m_hasScreenLayer{ false };
};

enum class TeardownDeferralDecision {
	ProceedNow,
	DeferFirstFrame,
	DeferWaiting,
	ProceedTimedOut,
};

// Bounded teardown deferral while an external 3D immersive space exits before
// Vulkan device teardown (Com_DeferTeardownWhile3D).
inline TeardownDeferralDecision EvaluateTeardownDeferral(
	bool holdRequested,
	int nowMs,
	int &waitStartMs,
	int timeoutMs = 10000 ) noexcept {
	if ( !holdRequested ) {
		waitStartMs = 0;
		return TeardownDeferralDecision::ProceedNow;
	}
	if ( waitStartMs == 0 ) {
		waitStartMs = nowMs > 0 ? nowMs : 1;
		return TeardownDeferralDecision::DeferFirstFrame;
	}
	if ( nowMs - waitStartMs > timeoutMs ) {
		waitStartMs = 0;
		return TeardownDeferralDecision::ProceedTimedOut;
	}
	return TeardownDeferralDecision::DeferWaiting;
}

} // namespace openq4::vk
