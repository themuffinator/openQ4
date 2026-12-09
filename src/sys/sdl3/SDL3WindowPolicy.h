// Copyright (C) 2026 DarkMatter Productions
#ifndef __SDL3_WINDOW_POLICY_H__
#define __SDL3_WINDOW_POLICY_H__

#include <cstddef>

/*
Pure window-driver policy queries for the SDL3 backend (sdl3_backend.cpp).
Separates desktop windowing drivers (Win32, X11, Cocoa), compositor-placed
Wayland, and system-managed mobile drivers (UIKit, Android).

Note on 0005-B (docs/dev/ios-port-integration.md): UIKit owns window placement
and fullscreen geometry exclusively; Android keeps its existing placement path
until a placement failure on renderer restart is reproduced on Android hardware.
*/
namespace openq4::sdl3 {

enum class VideoDriverKind {
	Unknown = 0,
	Wayland,
	X11,
	Windows,
	Cocoa,
	UIKit,
	Android
};

inline bool DriverNameEquals( const char *a, const char *b ) noexcept {
	if ( a == nullptr || b == nullptr ) {
		return false;
	}
	while ( *a != '\0' && *b != '\0' ) {
		if ( *a != *b ) {
			return false;
		}
		++a;
		++b;
	}
	return *a == *b;
}

inline VideoDriverKind ParseVideoDriverName( const char *driverName ) noexcept {
	if ( driverName == nullptr || driverName[ 0 ] == '\0' ) {
		return VideoDriverKind::Unknown;
	}
	if ( DriverNameEquals( driverName, "wayland" ) ) {
		return VideoDriverKind::Wayland;
	}
	if ( DriverNameEquals( driverName, "x11" ) ) {
		return VideoDriverKind::X11;
	}
	if ( DriverNameEquals( driverName, "windows" ) ) {
		return VideoDriverKind::Windows;
	}
	if ( DriverNameEquals( driverName, "cocoa" ) ) {
		return VideoDriverKind::Cocoa;
	}
	if ( DriverNameEquals( driverName, "uikit" ) ) {
		return VideoDriverKind::UIKit;
	}
	if ( DriverNameEquals( driverName, "android" ) ) {
		return VideoDriverKind::Android;
	}
	return VideoDriverKind::Unknown;
}

inline bool UsesAbsoluteWindowPlacement( VideoDriverKind driver ) noexcept {
	return driver != VideoDriverKind::Wayland && driver != VideoDriverKind::UIKit;
}

inline bool IsSystemManagedUIKitDriver( VideoDriverKind driver ) noexcept {
	return driver == VideoDriverKind::UIKit;
}

inline bool ShouldApplyFullscreenOnlyWhileHidden( VideoDriverKind driver ) noexcept {
	return driver == VideoDriverKind::UIKit;
}

} // namespace openq4::sdl3

#endif /* !__SDL3_WINDOW_POLICY_H__ */
