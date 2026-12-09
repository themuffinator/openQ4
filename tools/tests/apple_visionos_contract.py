#!/usr/bin/env python3
"""Contract checks for mobile/apple/ visionOS shell, XcodeGen spec, and Info plists."""

from __future__ import annotations

import json
import plistlib
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
APPLE_DIR = REPO_ROOT / "mobile" / "apple"
VISION_DIR = APPLE_DIR / "shell-visionos"

UNEXPORTED_ALIGNED_NEW_SYMBOLS = [
    "__ZnwmSt11align_val_t",
    "__ZnamSt11align_val_t",
    "__ZdlPvSt11align_val_t",
    "__ZdaPvSt11align_val_t",
    "__ZnwmSt11align_val_tRKSt9nothrow_t",
    "__ZnamSt11align_val_tRKSt9nothrow_t",
    "__ZdlPvSt11align_val_tRKSt9nothrow_t",
    "__ZdaPvSt11align_val_tRKSt9nothrow_t",
    "__ZdlPvmSt11align_val_t",
    "__ZdaPvmSt11align_val_t",
]


def fail(msg: str) -> None:
    print(f"apple_visionos_contract FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def check_plists() -> None:
    ios_plist = APPLE_DIR / "Info.plist"
    vision_plist = APPLE_DIR / "Info-visionos.plist"
    for p in (ios_plist, vision_plist):
        if not p.is_file():
            fail(f"missing {p.relative_to(REPO_ROOT)}")

    ios_data = plistlib.loads(ios_plist.read_bytes())
    vision_data = plistlib.loads(vision_plist.read_bytes())

    for label, data in (("Info.plist", ios_data), ("Info-visionos.plist", vision_data)):
        for key in (
            "CFBundleIdentifier",
            "CFBundleShortVersionString",
            "CFBundleVersion",
            "UIFileSharingEnabled",
            "LSSupportsOpeningDocumentsInPlace",
            "GCSupportsControllerUserInteraction",
            "NSBluetoothAlwaysUsageDescription",
        ):
            if key not in data:
                fail(f"{label} missing required key '{key}'")
        url_types = data.get("CFBundleURLTypes") or []
        schemes = [s for entry in url_types for s in entry.get("CFBundleURLSchemes", [])]
        if "openq4" not in schemes:
            fail(f"{label} missing openq4:// CFBundleURLSchemes entry")

    # iOS-only keys.
    if not ios_data.get("CADisableMinimumFrameDurationOnPhone"):
        fail("Info.plist must set CADisableMinimumFrameDurationOnPhone=true for ProMotion")
    if not ios_data.get("LSRequiresIPhoneOS"):
        fail("Info.plist must set LSRequiresIPhoneOS=true")
    orientations = ios_data.get("UISupportedInterfaceOrientations", [])
    if set(orientations) != {
        "UIInterfaceOrientationLandscapeLeft",
        "UIInterfaceOrientationLandscapeRight",
    }:
        fail(f"Info.plist orientations must be landscape-only, got {orientations}")

    # visionOS-only keys & forbidden iOS keys.
    manifest = vision_data.get("UIApplicationSceneManifest") or {}
    if not manifest.get("UIApplicationSupportsMultipleScenes"):
        fail("Info-visionos.plist must declare UIApplicationSupportsMultipleScenes inside UIApplicationSceneManifest")
    for forbidden in (
        "UISupportedInterfaceOrientations",
        "CADisableMinimumFrameDurationOnPhone",
        "LSRequiresIPhoneOS",
        "UIRequiredDeviceCapabilities",
        "UIStatusBarHidden",
    ):
        if forbidden in vision_data:
            fail(f"Info-visionos.plist must NOT carry iOS-only key '{forbidden}'")


def check_project_yml() -> None:
    proj_path = APPLE_DIR / "project.yml"
    if not proj_path.is_file():
        fail("missing mobile/apple/project.yml")
    text = proj_path.read_text(encoding="utf-8")

    # Ensure both iOS and visionOS targets exist and carry load-bearing settings.
    for token in (
        "  openQ4:",
        "  openQ4-visionOS:",
        "PRODUCT_BUNDLE_IDENTIFIER: com.darkmatter.openq4",
        'DEVELOPMENT_TEAM: ""',
        "STRIP_INSTALLED_PRODUCT: NO",
        "COPY_PHASE_STRIP: NO",
        "OPENQ4_APPLE_MOBILE=1",
        "OPENQ4_RENDERER_MODULE_STATIC=1",
        "OPENQ4_SWIFT_MAIN=1",
        "OPENQ4_VISIONOS_3D=1",
        "OPENQ4_PUBLIC_BUILD=1",
        "game_arm64.dylib",
        "CompositorServices.framework",
        "ARKit.framework",
    ):
        if token not in text:
            fail(f"mobile/apple/project.yml missing required token: {token}")

    if "game-sp_arm64.dylib" in text or "game-mp_arm64.dylib" in text:
        fail("mobile/apple/project.yml must use unified CORE-07 game_arm64.dylib, not split SP/MP dylibs")

    for sym in UNEXPORTED_ALIGNED_NEW_SYMBOLS:
        flag = f"-Wl,-unexported_symbol,{sym}"
        if text.count(flag) < 2:
            fail(f"mobile/apple/project.yml must unexport {sym} in BOTH iOS and visionOS targets")

    # Split visionOS target block (under targets:, not schemes:) and ensure unavailable frameworks are excluded.
    targets_section = text.split("\ntargets:\n", 1)[1]
    vision_section = targets_section.split("  openQ4-visionOS:", 1)[1]
    for unavailable in ("OpenGLES.framework", "CoreMotion.framework", "MetricKit.framework"):
        if unavailable in vision_section:
            fail(f"openQ4-visionOS target must not link unavailable framework {unavailable}")


def check_visionos_sources() -> None:
    required_files = [
        "openq4_vision_app.swift",
        "openq4_host_view_controller.h",
        "openq4_host_view_controller.m",
        "openq4_immersive.h",
        "openq4_immersive.m",
        "openq4_vision_3d.h",
        "openq4_vision_3d.m",
        "openq4_vision_bridging.h",
    ]
    for rel in required_files:
        path = VISION_DIR / rel
        if not path.is_file():
            fail(f"missing mobile/apple/shell-visionos/{rel}")

    # Enforce source-layout.md filename rule (no OpenQ4* filenames).
    for path in APPLE_DIR.rglob("*"):
        if "OpenQ4" in path.name:
            fail(f"filename violates source-layout.md mixed-case rule (OpenQ4): {path.relative_to(REPO_ROOT)}")

    immersive_src = (VISION_DIR / "openq4_immersive.m").read_text(encoding="utf-8")
    for token in (
        "OpenQ4_VK_StereoPanelSnapshot",
        "render_target_array_index",
        "MTLPrimitiveTopologyClassTriangle",
        "cp_drawable_compute_projection",
        "cp_drawable_get_rasterization_rate_map",
        "generateMipmapsForTexture",
        "powf(1.0f - dim01, 2.2f)",
        "oq4-3d-fidelity.log",
    ):
        if token not in immersive_src:
            fail(f"openq4_immersive.m missing required compositor contract token: {token}")

    app_src = (VISION_DIR / "openq4_vision_app.swift").read_text(encoding="utf-8")
    for token in (
        "CompositorLayerConfiguration",
        ".foveationEnabled",
        ".dedicated",
        ".layered",
        ".immersionStyle(selection: .constant(.mixed), in: .mixed)",
        "setIntendedSpatialExperience",
        "OpenQ4_Apple_HandleURL",
    ):
        if token not in app_src:
            fail(f"openq4_vision_app.swift missing required SwiftUI/Compositor token: {token}")

    v3d_src = (VISION_DIR / "openq4_vision_3d.m").read_text(encoding="utf-8")
    for token in (
        "r_stereoExternalPanel 1",
        "r_stereoExternalPanel 0",
        "OpenQ4_Vision3D_HoldRendererTeardown",
        "OpenQ4_VK_StereoPanelInvalidate",
        "UIWindowSceneGeometryPreferencesVision",
    ):
        if token not in v3d_src:
            fail(f"openq4_vision_3d.m missing required lifecycle token: {token}")


def check_asset_catalogs() -> None:
    manifests = [
        APPLE_DIR / "Assets.xcassets" / "Contents.json",
        APPLE_DIR / "Assets.xcassets" / "AppIcon.appiconset" / "Contents.json",
        APPLE_DIR / "Assets-visionos.xcassets" / "Contents.json",
        APPLE_DIR / "Assets-visionos.xcassets" / "AppIcon.solidimagestack" / "Contents.json",
    ]
    for path in manifests:
        if not path.is_file():
            fail(f"missing asset catalog manifest: {path.relative_to(REPO_ROOT)}")
        try:
            json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            fail(f"invalid JSON in {path.relative_to(REPO_ROOT)}: {exc}")


def main() -> int:
    check_plists()
    check_project_yml()
    check_visionos_sources()
    check_asset_catalogs()
    print("apple_visionos_contract: ok (plists, project.yml, visionOS shell/compositor, asset catalogs)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
