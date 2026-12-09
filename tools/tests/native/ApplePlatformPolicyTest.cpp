// Copyright (C) 2026 DarkMatter Productions

#include "src/sys/PlatformIdentity.h"
#include "src/sys/sdl3/SDL3WindowPolicy.h"

#include <cstdio>

static int failures = 0;

static void Expect( bool condition, const char *name ) {
	if ( !condition ) {
		std::fprintf( stderr, "FAIL: %s\n", name );
		++failures;
	}
}

int main() {
	// 1. Apple build strings for all lanes.
	Expect( openq4::AppleBuildString( false, false, false, "arm64" ) == "macos-arm64", "macos arm64 build string" );
	Expect( openq4::AppleBuildString( false, true, false, "arm64" ) == "ios-arm64", "ios device arm64 build string" );
	Expect( openq4::AppleBuildString( false, true, true, "arm64" ) == "ios-sim-arm64", "ios sim arm64 build string" );
	Expect( openq4::AppleBuildString( true, true, false, "arm64" ) == "visionos-arm64", "visionos device arm64 build string (vision takes precedence over iphone)" );
	Expect( openq4::AppleBuildString( true, true, true, "arm64" ) == "visionos-sim-arm64", "visionos sim arm64 build string" );
	Expect( openq4::AppleBuildString( false, false, false, "" ) == "macos-unknown", "empty arch falls back to unknown" );

	// 2. Updater platform keys and managed-by labels.
	Expect( openq4::UpdaterPlatformKey( openq4::AppleUpdaterOsKey( false, false ), "arm64" ) == "macos-arm64", "macos updater key" );
	Expect( openq4::UpdaterPlatformKey( openq4::AppleUpdaterOsKey( false, true ), "arm64" ) == "ios-arm64", "ios updater key" );
	Expect( openq4::UpdaterPlatformKey( openq4::AppleUpdaterOsKey( true, true ), "arm64" ) == "visionos-arm64", "visionos updater key" );
	Expect( openq4::UpdaterPlatformKey( "windows", "x64" ) == "windows-x64", "windows updater key" );
	Expect( std::string( openq4::AppleUpdateManagedByLabel( false, false ) ) == "macOS app bundle", "macos managed label" );
	Expect( std::string( openq4::AppleUpdateManagedByLabel( false, true ) ) == "iOS app bundle", "ios managed label" );
	Expect( std::string( openq4::AppleUpdateManagedByLabel( true, true ) ) == "visionOS app bundle", "visionos managed label" );

	// 3. Managed update policy matrix.
	{
		const auto desktop = openq4::EvaluateManagedUpdatePolicy( nullptr, false );
		Expect( desktop.allowStartupCheck && desktop.allowNetworkCheck && desktop.allowInPlaceInstall,
			"unmanaged desktop allows startup check, network check, and in-place install" );

		const auto macos = openq4::EvaluateManagedUpdatePolicy( "macOS app bundle", false );
		Expect( macos.allowStartupCheck && macos.allowNetworkCheck && !macos.allowInPlaceInstall,
			"macOS bundle checks for releases but blocks in-place overwrite" );

		const auto ios = openq4::EvaluateManagedUpdatePolicy( "iOS app bundle", true );
		Expect( !ios.allowStartupCheck && !ios.allowNetworkCheck && !ios.allowInPlaceInstall,
			"iOS/visionOS disables startup checks, network checks, and in-place install" );
	}

	// 4. SDL3 window driver policy (0005-B scoped to UIKit only; Android untouched).
	using openq4::sdl3::VideoDriverKind;
	Expect( openq4::sdl3::ParseVideoDriverName( "uikit" ) == VideoDriverKind::UIKit, "parse uikit" );
	Expect( openq4::sdl3::ParseVideoDriverName( "android" ) == VideoDriverKind::Android, "parse android" );
	Expect( openq4::sdl3::ParseVideoDriverName( "wayland" ) == VideoDriverKind::Wayland, "parse wayland" );
	Expect( openq4::sdl3::ParseVideoDriverName( "windows" ) == VideoDriverKind::Windows, "parse windows" );
	Expect( openq4::sdl3::ParseVideoDriverName( "cocoa" ) == VideoDriverKind::Cocoa, "parse cocoa" );
	Expect( openq4::sdl3::ParseVideoDriverName( "x11" ) == VideoDriverKind::X11, "parse x11" );
	Expect( openq4::sdl3::ParseVideoDriverName( nullptr ) == VideoDriverKind::Unknown, "parse null" );

	Expect( !openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::Wayland ), "wayland disables absolute placement" );
	Expect( !openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::UIKit ), "uikit disables absolute placement" );
	Expect( openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::Windows ), "windows keeps absolute placement" );
	Expect( openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::X11 ), "x11 keeps absolute placement" );
	Expect( openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::Cocoa ), "cocoa keeps absolute placement" );
	Expect( openq4::sdl3::UsesAbsoluteWindowPlacement( VideoDriverKind::Android ), "android keeps existing placement until reproduced" );

	Expect( openq4::sdl3::IsSystemManagedUIKitDriver( VideoDriverKind::UIKit ), "uikit is system-managed" );
	Expect( !openq4::sdl3::IsSystemManagedUIKitDriver( VideoDriverKind::Android ), "android not routed into uikit guard" );
	Expect( openq4::sdl3::ShouldApplyFullscreenOnlyWhileHidden( VideoDriverKind::UIKit ), "uikit fullscreen only while hidden" );
	Expect( !openq4::sdl3::ShouldApplyFullscreenOnlyWhileHidden( VideoDriverKind::Windows ), "windows normal fullscreen" );

	if ( failures != 0 ) {
		std::fprintf( stderr, "ApplePlatformPolicyTest: %d failure(s)\n", failures );
		return 1;
	}
	std::printf( "ApplePlatformPolicyTest: all checks passed\n" );
	return 0;
}
