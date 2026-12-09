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

// Lock-free seqlock publisher for external stereo panel compositors.
// The engine thread writes a completed L/R + screen snapshot only after both
// eyes have rendered; BeginResizeOrShutdown() immediately invalidates readers
// before Vulkan destroys/recreates the underlying eye images.
class StereoPanelPublisher {
public:
	void BeginResizeOrShutdown() noexcept {
		const uint64_t seq = m_seq.load( std::memory_order_relaxed );
		m_seq.store( seq + 1, std::memory_order_release );
		m_valid = false;
		m_leftTexture = 0;
		m_rightTexture = 0;
		m_screenTexture = 0;
		m_hasScreenLayer = false;
		m_width = 0;
		m_height = 0;
		++m_generation;
		m_seq.store( seq + 2, std::memory_order_release );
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
		const uint64_t seq = m_seq.load( std::memory_order_relaxed );
		m_seq.store( seq + 1, std::memory_order_release );
		m_width = width;
		m_height = height;
		m_leftTexture = swapEyes ? rightTexture : leftTexture;
		m_rightTexture = swapEyes ? leftTexture : rightTexture;
		m_screenTexture = screenTexture;
		m_hasScreenLayer = hasScreenLayer && screenTexture != 0;
		m_valid = true;
		++m_completedPairs;
		m_seq.store( seq + 2, std::memory_order_release );
	}

	bool AcquireLatest( StereoPanelSnapshot &out ) const noexcept {
		for ( int attempt = 0; attempt < 8; ++attempt ) {
			const uint64_t seq1 = m_seq.load( std::memory_order_acquire );
			if ( ( seq1 & 1u ) != 0u ) {
				continue;
			}
			StereoPanelSnapshot snap;
			snap.valid = m_valid;
			snap.generation = m_generation;
			snap.completedPairs = m_completedPairs;
			snap.width = m_width;
			snap.height = m_height;
			snap.leftTexture = m_leftTexture;
			snap.rightTexture = m_rightTexture;
			snap.screenTexture = m_screenTexture;
			snap.hasScreenLayer = m_hasScreenLayer;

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
	std::atomic<uint64_t>	m_seq{ 0 };
	bool					m_valid = false;
	uint64_t				m_generation = 0;
	uint64_t				m_completedPairs = 0;
	int						m_width = 0;
	int						m_height = 0;
	uintptr_t				m_leftTexture = 0;
	uintptr_t				m_rightTexture = 0;
	uintptr_t				m_screenTexture = 0;
	bool					m_hasScreenLayer = false;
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
