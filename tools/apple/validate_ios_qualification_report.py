#!/usr/bin/env python3
"""Validate physical Apple device qualification reports for IOS-05.

Rejects simulator runs, unpinned commits, missing binary hashes, or incomplete
gameplay/input/audio/thermal/visionOS-3D checks so IOS-05 evidence stays bound
to exact integrated openQ4 builds.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
from pathlib import Path

VALID_DEVICE_CLASSES = {
    "iphone",
    "ipad-60hz",
    "ipad-promotion",
    "vision-pro",
}

REQUIRED_COMMON_CHECKS = (
    "sp_campaign",
    "awakening_sp",
    "arena_mode",
    "save_load_local",
    "portable_save_crossload",
    "mp_desktop_peer",
    "controller_input",
    "controller_rumble",
    "audio_interruption",
    "background_resume",
    "thermal_jetsam_soak",
)

REQUIRED_IOS_CHECKS = (
    "touch_controls",
    "gyro_aim",
)

REQUIRED_VISIONOS_CHECKS = (
    "vision_window_2d",
    "vision_stereo_3d_panel",
    "vision_foveation",
    "vision_spatial_audio_front",
    "vision_3d_to_arena_swap",
)

HEX40_RE = re.compile(r"^[0-9a-f]{40}$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")


def parse_os_version(version_str: str) -> tuple[int, int] | None:
    m = re.match(r"^(\d+)\.(\d+)(?:\.\d+)?$", version_str.strip())
    if not m:
        return None
    return int(m.group(1)), int(m.group(2))


def validate_report(data: dict[str, object]) -> list[str]:
    errors: list[str] = []

    if data.get("schemaVersion") != 1:
        errors.append(f"schemaVersion must be 1, got {data.get('schemaVersion')!r}")

    # 1. Exact build identity binding
    build = data.get("build")
    if not isinstance(build, dict):
        errors.append("missing 'build' object")
    else:
        commit = str(build.get("commit", ""))
        if not HEX40_RE.match(commit):
            errors.append(f"build.commit must be a 40-char lowercase git SHA, got {commit!r}")
        for field in ("ipaSha256", "gameModuleSha256"):
            digest = str(build.get(field, ""))
            if not SHA256_RE.match(digest):
                errors.append(f"build.{field} must be a 64-char lowercase SHA-256 hex digest")
        if build.get("retailAssetsBundled") is not False:
            errors.append("build.retailAssetsBundled must explicitly be false")

    # 2. Physical Apple hardware attestation (never simulators)
    device = data.get("device")
    device_class = ""
    if not isinstance(device, dict):
        errors.append("missing 'device' object")
    else:
        if device.get("isSimulator") is not False:
            errors.append("device.isSimulator must be false; simulator runs do not qualify IOS-05")
        device_class = str(device.get("class", ""))
        if device_class not in VALID_DEVICE_CLASSES:
            errors.append(f"device.class must be one of {sorted(VALID_DEVICE_CLASSES)}, got {device_class!r}")
        if not str(device.get("model", "")).strip():
            errors.append("device.model must be a non-empty hardware model identifier")
        os_ver = parse_os_version(str(device.get("osVersion", "")))
        if os_ver is None:
            errors.append(f"device.osVersion invalid: {device.get('osVersion')!r}")
        elif device_class == "vision-pro" and os_ver < (2, 5):
            errors.append(f"vision-pro requires visionOS >= 2.5, got {device.get('osVersion')!r}")
        elif device_class in {"iphone", "ipad-60hz", "ipad-promotion"} and os_ver < (16, 0):
            errors.append(f"{device_class} requires iOS/iPadOS >= 16.0, got {device.get('osVersion')!r}")

    # 3. Required test matrix checks
    checks = data.get("checks")
    if not isinstance(checks, dict):
        errors.append("missing 'checks' object")
    else:
        required = list(REQUIRED_COMMON_CHECKS)
        if device_class == "vision-pro":
            required.extend(REQUIRED_VISIONOS_CHECKS)
        elif device_class in {"iphone", "ipad-60hz", "ipad-promotion"}:
            required.extend(REQUIRED_IOS_CHECKS)

        for key in required:
            entry = checks.get(key)
            if not isinstance(entry, dict):
                errors.append(f"checks.{key} missing")
                continue
            status = entry.get("status")
            if status != "pass":
                errors.append(f"checks.{key}.status must be 'pass' for qualification, got {status!r}")
            if not str(entry.get("notes", "")).strip():
                errors.append(f"checks.{key}.notes must record observed behavior/evidence")

    return errors


def _make_sample_report(device_class: str) -> dict[str, object]:
    is_vision = device_class == "vision-pro"
    keys = list(REQUIRED_COMMON_CHECKS) + list(
        REQUIRED_VISIONOS_CHECKS if is_vision else REQUIRED_IOS_CHECKS
    )
    return {
        "schemaVersion": 1,
        "contributor": "sample-tester",
        "dateUtc": "2026-12-09",
        "build": {
            "commit": "a" * 40,
            "version": "0.15.0-dev",
            "lane": "xros-arm64" if is_vision else "iphoneos-arm64",
            "ipaSha256": "b" * 64,
            "gameModuleSha256": "c" * 64,
            "retailAssetsBundled": False,
        },
        "device": {
            "class": device_class,
            "model": "Apple Vision Pro (M2)" if is_vision else "iPhone 16 Pro",
            "osVersion": "2.5" if is_vision else "18.2",
            "isSimulator": False,
        },
        "checks": {
            k: {"status": "pass", "notes": f"Verified {k} on physical hardware."}
            for k in keys
        },
    }


def self_test() -> int:
    # Valid iPhone and Vision Pro reports pass.
    for cls in ("iphone", "ipad-60hz", "ipad-promotion", "vision-pro"):
        errs = validate_report(_make_sample_report(cls))
        assert not errs, f"Sample {cls} report failed: {errs}"

    # Simulator report rejected.
    sim = _make_sample_report("iphone")
    sim["device"]["isSimulator"] = True  # type: ignore[index]
    errs = validate_report(sim)
    assert any("isSimulator" in e for e in errs), f"Expected simulator failure, got {errs}"

    # Short/unpinned git SHA rejected.
    bad_sha = _make_sample_report("vision-pro")
    bad_sha["build"]["commit"] = "deadbeef"  # type: ignore[index]
    errs = validate_report(bad_sha)
    assert any("build.commit" in e for e in errs), f"Expected commit SHA failure, got {errs}"

    # Missing visionOS 3D check rejected.
    missing_3d = _make_sample_report("vision-pro")
    del missing_3d["checks"]["vision_foveation"]  # type: ignore[index]
    errs = validate_report(missing_3d)
    assert any("vision_foveation" in e for e in errs), f"Expected vision_foveation failure, got {errs}"

    # File CLI round-trip check.
    with tempfile.TemporaryDirectory(prefix="openq4-ios-qual-") as td:
        p = Path(td) / "report.json"
        p.write_text(json.dumps(_make_sample_report("iphone")), encoding="utf-8")
        loaded = json.loads(p.read_text(encoding="utf-8"))
        assert not validate_report(loaded)

    print("validate_ios_qualification_report: self-test ok")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Validate an IOS-05 physical device qualification report.")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("report", nargs="?", type=Path)
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if not args.report:
        parser.error("Provide a JSON report path or --self-test")
    data = json.loads(args.report.read_text(encoding="utf-8"))
    errs = validate_report(data)
    if errs:
        for e in errs:
            print(f"IOS-05 report FAIL: {e}", file=sys.stderr)
        return 1
    print(f"IOS-05 report PASS: {args.report}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
