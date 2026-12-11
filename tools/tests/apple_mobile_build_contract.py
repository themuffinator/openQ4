#!/usr/bin/env python3
"""Contract checks for Apple mobile SDL3 patches, cross-files, and Meson wiring."""

from __future__ import annotations

import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools" / "build"))

import apple_mobile_cross  # noqa: E402
from wrap_sources import wrap_source  # noqa: E402


EXPECTED_SDL_PATCHES = (
    "0001-ios-softkeyboard-backspace.patch",
    "0002-swiftui-scene-delegate-coexist.patch",
    "0003-visionos-window-geometry-from-the-scene.patch",
    "0004-mfi-rumble-restarts-a-stopped-haptics-engine.patch",
)


def check_sdl_apple_patches() -> None:
    patch_dir = REPO_ROOT / "subprojects" / "packagefiles" / "sdl3" / "apple"
    sdl_root = wrap_source("sdl3")
    assert patch_dir.is_dir(), f"Missing SDL3 Apple patch directory: {patch_dir}"
    assert sdl_root.is_dir(), f"Missing vendored SDL3 source directory: {sdl_root}"

    actual = tuple(sorted(p.name for p in patch_dir.glob("*.patch")))
    assert actual == EXPECTED_SDL_PATCHES, f"Expected patches {EXPECTED_SDL_PATCHES}, found {actual}"

    # Apply every patch in sequence with zero fuzz to a scratch copy via git apply --check.
    for name in EXPECTED_SDL_PATCHES:
        patch_path = patch_dir / name
        result = subprocess.run(
            ["git", "apply", "--check", "--verbose", str(patch_path)],
            cwd=sdl_root,
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0, (
            f"SDL3 Apple patch {name} failed --check against {sdl_root}:\n{result.stderr}"
        )

    # Also verify cumulative application in an isolated temp copy so overlapping files
    # (e.g. SDL_uikitviewcontroller.m in patches 0001 and 0003) combine cleanly.
    target_files = [
        "src/video/uikit/SDL_uikitviewcontroller.m",
        "src/video/uikit/SDL_uikitappdelegate.h",
        "src/video/uikit/SDL_uikitappdelegate.m",
        "src/video/uikit/SDL_uikitvideo.h",
        "src/video/uikit/SDL_uikitvideo.m",
        "src/video/uikit/SDL_uikitmodes.h",
        "src/video/uikit/SDL_uikitmodes.m",
        "src/video/uikit/SDL_uikitmetalview.m",
        "src/video/uikit/SDL_uikitwindow.m",
        "src/joystick/apple/SDL_mfijoystick.m",
    ]
    with tempfile.TemporaryDirectory(prefix="openq4-sdl-patch-check-") as tmp:
        tmp_root = pathlib.Path(tmp)
        for rel in target_files:
            dst = tmp_root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(sdl_root / rel, dst)
        for name in EXPECTED_SDL_PATCHES:
            patch_path = patch_dir / name
            result = subprocess.run(
                ["git", "apply", str(patch_path)],
                cwd=tmp_root,
                capture_output=True,
                text=True,
            )
            assert result.returncode == 0, (
                f"Cumulative SDL3 patch application failed at {name}:\n{result.stderr}"
            )

    # Verify patch 0004 keeps nil-queue safety checks in cleanup and setIntensity.
    rumble_patch = (patch_dir / "0004-mfi-rumble-restarts-a-stopped-haptics-engine.patch").read_text(encoding="utf-8")
    assert rumble_patch.count("if (_queue == nil)") >= 2, (
        "Patch 0004 must guard nil _queue in both cleanup and setIntensity"
    )


def check_cross_file_generator() -> None:
    expected_lanes = {
        "iphoneos-arm64": ("iphoneos", "16.0", "arm64-apple-ios16.0", False, False),
        "iphonesimulator-arm64": ("iphonesimulator", "16.0", "arm64-apple-ios16.0-simulator", True, False),
        "xros-arm64": ("xros", "2.5", "arm64-apple-xros2.5", False, True),
        "xrsimulator-arm64": ("xrsimulator", "2.5", "arm64-apple-xros2.5-simulator", True, True),
    }
    assert set(apple_mobile_cross.APPLE_MOBILE_LANES) == set(expected_lanes)

    for lane, (sdk, min_ver, triple, is_sim, is_vision) in expected_lanes.items():
        text = apple_mobile_cross.generate(
            lane_name=lane,
            sdk_root=f"/Applications/Xcode.app/SDKs/{sdk}.sdk",
            toolchain_bin=pathlib.Path("/Applications/Xcode.app/Toolchains/usr/bin"),
        )
        assert "system = 'darwin'" in text
        assert "cpu_family = 'aarch64'" in text
        assert "cpu = 'arm64'" in text
        assert f"apple_mobile_lane = '{lane}'" in text
        assert f"apple_sdk = '{sdk}'" in text
        assert f"apple_min_version = '{min_ver}'" in text
        assert f"apple_is_simulator = {'true' if is_sim else 'false'}" in text
        assert f"apple_is_visionos = {'true' if is_vision else 'false'}" in text
        assert triple in text
        assert "'-stdlib=libc++'" in text
        assert "'-fobjc-arc'" in text

    # Reject unknown lane and control characters cleanly.
    for bad_lane in ("", "macos-arm64", "tvos-arm64"):
        try:
            apple_mobile_cross.generate(bad_lane, sdk_root="/sdk", toolchain_bin=pathlib.Path("/bin"))
        except ValueError:
            pass
        else:
            raise AssertionError(f"Expected ValueError for unsupported lane '{bad_lane}'")

    try:
        apple_mobile_cross.meson_string("bad\nvalue")
    except ValueError:
        pass
    else:
        raise AssertionError("Expected ValueError for newline in meson_string")


def check_deps_script_and_meson() -> None:
    deps_script = (REPO_ROOT / "tools" / "build" / "prepare_apple_mobile_deps.sh").read_text(encoding="utf-8")
    for token in (
        'SDL3_VERSION="3.4.18"',
        'OPENAL_SOFT_VERSION="1.25.2"',
        'MOLTENVK_VERSION="v1.4.1"',
        'MOLTENVK_TAR_NAME="MoltenVK-all.tar"',
        "--fuzz=0",
        "iphoneos-arm64",
        "iphonesimulator-arm64",
        "xros-arm64",
        "xrsimulator-arm64",
        "--verify-only",
    ):
        assert token in deps_script, f"prepare_apple_mobile_deps.sh missing expected token: {token}"
    assert "privateapi.tar" not in deps_script or "forbidden" in deps_script.lower()

    meson_options = (REPO_ROOT / "meson_options.txt").read_text(encoding="utf-8")
    for opt in ("'static_renderer_vk'", "'apple_mobile_lane'", "'apple_deps_root'"):
        assert opt in meson_options, f"meson_options.txt missing option {opt}"

    meson_build = (REPO_ROOT / "meson.build").read_text(encoding="utf-8")
    for token in (
        "apple_mobile_lane = get_option('apple_mobile_lane')",
        "apple_deps_root = get_option('apple_deps_root').strip()",
        "OPENQ4_APPLE_MOBILE=1",
        "OPENQ4_SWIFT_MAIN=1",
        "OPENQ4_VISIONOS_3D=1",
        "OPENQ4_RENDERER_MODULE_STATIC",
    ):
        assert token in meson_build, f"meson.build missing expected Apple mobile wiring: {token}"


def main() -> int:
    check_sdl_apple_patches()
    check_cross_file_generator()
    check_deps_script_and_meson()
    print("apple_mobile_build_contract: PASS (4 SDL3 patches, 4 cross lanes, deps script, Meson wiring)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
