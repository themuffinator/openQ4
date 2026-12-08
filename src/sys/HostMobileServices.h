// Copyright (C) 2026 DarkMatter Productions
#ifndef __HOST_MOBILE_SERVICES_H__
#define __HOST_MOBILE_SERVICES_H__

#include <atomic>
#include <cmath>

/*
Platform-neutral mobile host hooks shared across iOS/visionOS and Android:
- Non-archived host audio ducking gain (so OS audio-session ducking or Android
  audio focus attenuates the mix without ratcheting down archived s_volume).
- Touch chrome HUD top/bottom inset reservations in SDL window points (so the
  retained HUD clears top-corner chrome and portrait thumb decks through one
  shared engine seam).
Adapted from openQ4-ios (0016, 0035) and unified with Android.
*/
namespace openq4 {

inline float ClampHostAudioDuckGain( float gain ) noexcept {
	if ( !std::isfinite( gain ) || gain <= 0.0f ) {
		return 0.0f;
	}
	return gain >= 1.0f ? 1.0f : gain;
}

inline float ClampTouchHudInset( float windowPoints ) noexcept {
	if ( !std::isfinite( windowPoints ) || windowPoints <= 0.0f ) {
		return 0.0f;
	}
	return windowPoints;
}

struct HostMobileServicesState {
	std::atomic<float> audioDuckGain{ 1.0f };
	std::atomic<float> touchHudTopInset{ 0.0f };
	std::atomic<float> touchHudBottomEdge{ 0.0f };

	void SetAudioDuckGain( float gain ) noexcept {
		audioDuckGain.store( ClampHostAudioDuckGain( gain ), std::memory_order_relaxed );
	}

	float GetAudioDuckGain() const noexcept {
		return audioDuckGain.load( std::memory_order_relaxed );
	}

	void SetTouchHudInsets( float topWindowPoints, float bottomEdgeWindowPoints ) noexcept {
		touchHudTopInset.store( ClampTouchHudInset( topWindowPoints ), std::memory_order_relaxed );
		touchHudBottomEdge.store( ClampTouchHudInset( bottomEdgeWindowPoints ), std::memory_order_relaxed );
	}

	float GetTouchHudTopInset() const noexcept {
		return touchHudTopInset.load( std::memory_order_relaxed );
	}

	float GetTouchHudBottomEdge() const noexcept {
		return touchHudBottomEdge.load( std::memory_order_relaxed );
	}
};

} // namespace openq4

#endif /* !__HOST_MOBILE_SERVICES_H__ */
