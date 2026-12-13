// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#pragma once

/*
===============================================================================

	Jetsam process-memory VRAM budget (iOS / iPadOS / visionOS).

	Standard headers only and no <climits> macros: the engine's
	Sys_GetVideoRam includes this after precompiled.h, whose idlib headers
	undefine INT_MAX and block snprintf, so it ships the same policy that
	AppleMobileCoreTest checks through AppleMobileCore.h.

===============================================================================
*/

#include <cstdint>
#include <limits>

namespace openq4::apple {

// A third of what the process may still allocate before Jetsam ends it;
// 512 MB when the OS reports no limit.
inline int ComputeJetsamBudgetMB( std::uint64_t availableBytes ) noexcept {
	if ( availableBytes == 0 ) {
		return 512;
	}
	const std::uint64_t budgetMB = ( availableBytes / ( 1024ULL * 1024ULL ) ) / 3ULL;
	if ( budgetMB == 0 ) {
		return 1;
	}
	const int maxBudgetMB = ( std::numeric_limits<int>::max )();
	if ( budgetMB > static_cast<std::uint64_t>( maxBudgetMB ) ) {
		return maxBudgetMB;
	}
	return static_cast<int>( budgetMB );
}

} // namespace openq4::apple
