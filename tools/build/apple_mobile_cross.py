#!/usr/bin/env python3
"""Generate an Apple mobile (iOS/iPadOS/visionOS) Meson cross file."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import platform
import subprocess


@dataclass(frozen=True)
class AppleMobileLane:
    name: str
    sdk: str
    cpu_family: str
    cpu: str
    triple: str
    min_version: str
    min_version_flag: str
    is_simulator: bool
    is_visionos: bool


APPLE_MOBILE_LANES: dict[str, AppleMobileLane] = {
    "iphoneos-arm64": AppleMobileLane(
        name="iphoneos-arm64",
        sdk="iphoneos",
        cpu_family="aarch64",
        cpu="arm64",
        triple="arm64-apple-ios16.0",
        min_version="16.0",
        min_version_flag="-miphoneos-version-min=16.0",
        is_simulator=False,
        is_visionos=False,
    ),
    "iphonesimulator-arm64": AppleMobileLane(
        name="iphonesimulator-arm64",
        sdk="iphonesimulator",
        cpu_family="aarch64",
        cpu="arm64",
        triple="arm64-apple-ios16.0-simulator",
        min_version="16.0",
        min_version_flag="-mios-simulator-version-min=16.0",
        is_simulator=True,
        is_visionos=False,
    ),
    "xros-arm64": AppleMobileLane(
        name="xros-arm64",
        sdk="xros",
        cpu_family="aarch64",
        cpu="arm64",
        triple="arm64-apple-xros2.5",
        min_version="2.5",
        min_version_flag="-target",
        is_simulator=False,
        is_visionos=True,
    ),
    "xrsimulator-arm64": AppleMobileLane(
        name="xrsimulator-arm64",
        sdk="xrsimulator",
        cpu_family="aarch64",
        cpu="arm64",
        triple="arm64-apple-xros2.5-simulator",
        min_version="2.5",
        min_version_flag="-target",
        is_simulator=True,
        is_visionos=True,
    ),
}

DEFAULT_LANE = "iphoneos-arm64"


def meson_string(value: str) -> str:
    if any(c in value for c in "\r\n\0"):
        raise ValueError("Cross-file values cannot contain newlines or NULs")
    return "'" + value.replace("\\", "/").replace("'", "\\'") + "'"


def resolve_xcrun_tool(sdk: str, tool: str) -> str:
    if platform.system() != "Darwin":
        raise ValueError(
            f"Cannot auto-query xcrun for '{tool}' on {platform.system()}; pass --sdk-root and --toolchain-bin explicitly."
        )
    result = subprocess.run(
        ["xcrun", "--sdk", sdk, "--find", tool],
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0 or not result.stdout.strip():
        raise ValueError(f"xcrun failed to locate '{tool}' for SDK '{sdk}': {result.stderr.strip()}")
    return result.stdout.strip()


def resolve_sdk_root(sdk: str) -> str:
    if platform.system() != "Darwin":
        raise ValueError(
            f"Cannot auto-query xcrun SDK path for '{sdk}' on {platform.system()}; pass --sdk-root explicitly."
        )
    result = subprocess.run(
        ["xcrun", "--sdk", sdk, "--show-sdk-path"],
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0 or not result.stdout.strip():
        raise ValueError(f"xcrun failed to locate SDK '{sdk}': {result.stderr.strip()}")
    return result.stdout.strip()


def generate(
    lane_name: str,
    sdk_root: str | None = None,
    toolchain_bin: Path | None = None,
    pkg_config: str = "pkg-config",
) -> str:
    if lane_name not in APPLE_MOBILE_LANES:
        raise ValueError(
            f"Unsupported Apple mobile lane '{lane_name}'. Expected one of: {', '.join(sorted(APPLE_MOBILE_LANES))}"
        )
    lane = APPLE_MOBILE_LANES[lane_name]
    resolved_sdk = sdk_root if sdk_root is not None else resolve_sdk_root(lane.sdk)
    if not resolved_sdk.strip():
        raise ValueError("SDK root path cannot be empty")

    if toolchain_bin is not None:
        base = toolchain_bin.as_posix().rstrip("/")
        tools = {
            "c": f"{base}/clang",
            "cpp": f"{base}/clang++",
            "objc": f"{base}/clang",
            "objcpp": f"{base}/clang++",
            "ar": f"{base}/ar",
            "strip": f"{base}/strip",
        }
    else:
        tools = {
            "c": resolve_xcrun_tool(lane.sdk, "clang"),
            "cpp": resolve_xcrun_tool(lane.sdk, "clang++"),
            "objc": resolve_xcrun_tool(lane.sdk, "clang"),
            "objcpp": resolve_xcrun_tool(lane.sdk, "clang++"),
            "ar": resolve_xcrun_tool(lane.sdk, "ar"),
            "strip": resolve_xcrun_tool(lane.sdk, "strip"),
        }

    common_flags = [
        "-arch",
        lane.cpu,
        "-target",
        lane.triple,
        "-isysroot",
        resolved_sdk,
    ]
    if lane.min_version_flag != "-target":
        common_flags.append(lane.min_version_flag)

    c_args = common_flags
    cpp_args = common_flags + ["-stdlib=libc++"]
    objc_args = common_flags + ["-fobjc-arc"]
    objcpp_args = common_flags + ["-stdlib=libc++", "-fobjc-arc"]
    link_args = common_flags + ["-stdlib=libc++"]

    def format_list(items: list[str]) -> str:
        return "[" + ", ".join(meson_string(item) for item in items) + "]"

    lines = [
        f"# Generated by tools/build/apple_mobile_cross.py; Apple mobile lane '{lane.name}'.",
        "[binaries]",
        f"c = {meson_string(tools['c'])}",
        f"cpp = {meson_string(tools['cpp'])}",
        f"objc = {meson_string(tools['objc'])}",
        f"objcpp = {meson_string(tools['objcpp'])}",
        f"ar = {meson_string(tools['ar'])}",
        f"strip = {meson_string(tools['strip'])}",
        f"pkg-config = {meson_string(pkg_config)}",
        "",
        "[host_machine]",
        "system = 'darwin'",
        f"cpu_family = '{lane.cpu_family}'",
        f"cpu = '{lane.cpu}'",
        "endian = 'little'",
        "",
        "[properties]",
        "needs_exe_wrapper = true",
        f"sys_root = {meson_string(resolved_sdk)}",
        f"apple_mobile_lane = {meson_string(lane.name)}",
        f"apple_sdk = {meson_string(lane.sdk)}",
        f"apple_min_version = {meson_string(lane.min_version)}",
        f"apple_is_simulator = {'true' if lane.is_simulator else 'false'}",
        f"apple_is_visionos = {'true' if lane.is_visionos else 'false'}",
        "",
        "[built-in options]",
        "b_staticpic = true",
        f"c_args = {format_list(c_args)}",
        f"cpp_args = {format_list(cpp_args)}",
        f"objc_args = {format_list(objc_args)}",
        f"objcpp_args = {format_list(objcpp_args)}",
        f"c_link_args = {format_list(link_args)}",
        f"cpp_link_args = {format_list(link_args)}",
        f"objc_link_args = {format_list(link_args)}",
        f"objcpp_link_args = {format_list(link_args)}",
        "",
    ]
    return "\n".join(lines)


def build_parser() -> argparse.ArgumentParser:
    """Command-line parser; tools/tests/apple_mobile_build_contract.py checks the driver's call against it."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--lane",
        choices=sorted(APPLE_MOBILE_LANES),
        default=DEFAULT_LANE,
        help="Target Apple mobile lane.",
    )
    parser.add_argument(
        "--sdk-root",
        default=None,
        help="Explicit Apple SDK sysroot path (defaults to xcrun --sdk <sdk> --show-sdk-path on macOS).",
    )
    parser.add_argument(
        "--toolchain-bin",
        type=Path,
        default=None,
        help="Optional explicit toolchain bin directory containing clang/clang++/ar/strip.",
    )
    parser.add_argument(
        "--pkg-config",
        default="pkg-config",
        help="pkg-config binary path.",
    )
    parser.add_argument("--out", required=True, type=Path, help="Output cross-file path.")
    return parser


def main() -> None:
    parser = build_parser()
    args = parser.parse_args()
    try:
        contents = generate(
            lane_name=args.lane,
            sdk_root=args.sdk_root,
            toolchain_bin=args.toolchain_bin,
            pkg_config=args.pkg_config,
        )
    except ValueError as exc:
        parser.error(str(exc))
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(contents, encoding="utf-8")
    print(args.out.resolve())


if __name__ == "__main__":
    main()
