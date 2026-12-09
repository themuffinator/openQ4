// Copyright (C) 2026 DarkMatter Productions
#ifndef __PLATFORM_IDENTITY_H__
#define __PLATFORM_IDENTITY_H__

#include <string>

/*
Pure platform-identity and managed-update policy helpers shared by
sys_public.h, Updater.cpp, and native unit tests.
Adapted from openQ4-ios (0022, 0033).
*/
namespace openq4 {

inline const char *AppleBuildOsPrefix( bool isVision, bool isIphone, bool isSimulator ) noexcept {
	if ( isVision ) {
		return isSimulator ? "visionos-sim" : "visionos";
	}
	if ( isIphone ) {
		return isSimulator ? "ios-sim" : "ios";
	}
	return "macos";
}

inline std::string AppleBuildString( bool isVision, bool isIphone, bool isSimulator, const char *arch ) {
	const char *safeArch = ( arch != nullptr && arch[ 0 ] != '\0' ) ? arch : "unknown";
	return std::string( AppleBuildOsPrefix( isVision, isIphone, isSimulator ) ) + "-" + safeArch;
}

inline const char *AppleUpdaterOsKey( bool isVision, bool isIphone ) noexcept {
	if ( isVision ) {
		return "visionos";
	}
	if ( isIphone ) {
		return "ios";
	}
	return "macos";
}

inline std::string UpdaterPlatformKey( const char *osKey, const char *arch ) {
	const char *safeOs = ( osKey != nullptr && osKey[ 0 ] != '\0' ) ? osKey : "unknown";
	const char *safeArch = ( arch != nullptr && arch[ 0 ] != '\0' ) ? arch : "unknown";
	return std::string( safeOs ) + "-" + safeArch;
}

inline const char *AppleUpdateManagedByLabel( bool isVision, bool isIphone ) noexcept {
	if ( isVision ) {
		return "visionOS app bundle";
	}
	if ( isIphone ) {
		return "iOS app bundle";
	}
	return "macOS app bundle";
}

struct ManagedUpdateDecision {
	bool	allowStartupCheck = true;
	bool	allowNetworkCheck = true;
	bool	allowInPlaceInstall = true;
};

inline ManagedUpdateDecision EvaluateManagedUpdatePolicy( const char *managedBy, bool checksDisabled ) noexcept {
	ManagedUpdateDecision decision;
	if ( checksDisabled ) {
		decision.allowStartupCheck = false;
		decision.allowNetworkCheck = false;
		decision.allowInPlaceInstall = false;
		return decision;
	}
	if ( managedBy != nullptr && managedBy[ 0 ] != '\0' ) {
		decision.allowInPlaceInstall = false;
	}
	return decision;
}

} // namespace openq4

#endif /* !__PLATFORM_IDENTITY_H__ */
