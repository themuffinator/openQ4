#!/usr/bin/env python3
"""Validate physical Apple device qualification reports for IOS-05.

Rejects simulator runs, simulator or mismatched build lanes, unpinned commits,
missing binary hashes, or incomplete gameplay/input/audio/thermal/visionOS-3D
checks so IOS-05 evidence stays bound to exact integrated openQ4 device builds.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import re
import sys
import tempfile
from pathlib import Path

# The device build lane (tools/build/apple_mobile_cross.py) each device class
# must be qualified with; simulator lanes never qualify.
DEVICE_CLASS_LANES = {
    "iphone": "iphoneos-arm64",
    "ipad-60hz": "iphoneos-arm64",
    "ipad-promotion": "iphoneos-arm64",
    "vision-pro": "xros-arm64",
}

VALID_DEVICE_CLASSES = set(DEVICE_CLASS_LANES)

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


def validate_report(data: object) -> list[str]:
    if not isinstance(data, dict):
        return [f"report must be a JSON object, got {type(data).__name__}"]
    errors: list[str] = []

    if data.get("schemaVersion") != 1:
        errors.append(f"schemaVersion must be 1, got {data.get('schemaVersion')!r}")

    # The device class decides which build lane qualifies.
    device = data.get("device")
    device_class = str(device.get("class", "")) if isinstance(device, dict) else ""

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
        lane = str(build.get("lane", ""))
        expected_lane = DEVICE_CLASS_LANES.get(device_class)
        if "simulator" in lane.lower():
            errors.append(f"build.lane {lane!r} is a simulator lane; simulator builds do not qualify IOS-05")
        elif expected_lane is not None and lane != expected_lane:
            errors.append(f"build.lane must be {expected_lane!r} for {device_class}, got {lane!r}")
        elif expected_lane is None and lane not in set(DEVICE_CLASS_LANES.values()):
            errors.append(f"build.lane must be one of {sorted(set(DEVICE_CLASS_LANES.values()))}, got {lane!r}")

    # 2. Physical Apple hardware attestation (never simulators)
    if not isinstance(device, dict):
        errors.append("missing 'device' object")
    else:
        if device.get("isSimulator") is not False:
            errors.append("device.isSimulator must be false; simulator runs do not qualify IOS-05")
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
    # Explicit checks rather than assert, which python -O strips.
    failures: list[str] = []

    def expect(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)

    def rejects(report: object, needle: str, label: str) -> None:
        errs = validate_report(report)
        expect(any(needle in e for e in errs), f"expected a {needle} failure for {label}, got {errs}")

    # A complete report for every device class passes.
    for cls in sorted(VALID_DEVICE_CLASSES):
        errs = validate_report(_make_sample_report(cls))
        expect(not errs, f"sample {cls} report failed: {errs}")

    # Simulator report rejected.
    sim = _make_sample_report("iphone")
    sim["device"]["isSimulator"] = True  # type: ignore[index]
    rejects(sim, "isSimulator", "a simulator run")

    # A simulator lane is rejected even when the device claims to be hardware.
    for cls, lane in (("iphone", "iphonesimulator-arm64"), ("vision-pro", "xrsimulator-arm64")):
        sim_lane = _make_sample_report(cls)
        sim_lane["build"]["lane"] = lane  # type: ignore[index]
        rejects(sim_lane, "build.lane", f"{cls} built on {lane}")

    # The other device family's lane, or no lane, is rejected.
    for cls, lane in (("vision-pro", "iphoneos-arm64"), ("ipad-promotion", "xros-arm64")):
        wrong_lane = _make_sample_report(cls)
        wrong_lane["build"]["lane"] = lane  # type: ignore[index]
        rejects(wrong_lane, "build.lane", f"{cls} built on {lane}")
    no_lane = _make_sample_report("iphone")
    del no_lane["build"]["lane"]  # type: ignore[index]
    rejects(no_lane, "build.lane", "a report without build.lane")

    # Short/unpinned git SHA rejected.
    bad_sha = _make_sample_report("vision-pro")
    bad_sha["build"]["commit"] = "deadbeef"  # type: ignore[index]
    rejects(bad_sha, "build.commit", "a short commit")

    # Missing visionOS 3D check rejected.
    missing_3d = _make_sample_report("vision-pro")
    del missing_3d["checks"]["vision_foveation"]  # type: ignore[index]
    rejects(missing_3d, "vision_foveation", "a missing visionOS check")

    # A report that is not a JSON object fails without raising.
    for value in ([], "report", 1, None):
        rejects(value, "JSON object", f"a top-level {type(value).__name__}")

    # File CLI round-trip: a complete report passes; a top-level array and
    # malformed JSON each end in a FAIL line, not a traceback.
    with tempfile.TemporaryDirectory(prefix="openq4-ios-qual-") as td:
        for name, text, want in (
            ("report.json", json.dumps(_make_sample_report("iphone")), 0),
            ("array.json", "[]", 1),
            ("broken.json", "{", 1),
        ):
            p = Path(td) / name
            p.write_text(text, encoding="utf-8")
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                got = main([str(p)])
            expect(got == want, f"CLI on {name} returned {got}, expected {want}")
            if want:
                expect("IOS-05 report FAIL" in err.getvalue(), f"CLI on {name} printed no FAIL line: {err.getvalue()!r}")

    if failures:
        for failure in failures:
            print(f"validate_ios_qualification_report self-test FAIL: {failure}", file=sys.stderr)
        return 1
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
    try:
        data = json.loads(args.report.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(f"IOS-05 report FAIL: cannot read {args.report} as JSON: {exc}", file=sys.stderr)
        return 1
    errs = validate_report(data)
    if errs:
        for e in errs:
            print(f"IOS-05 report FAIL: {e}", file=sys.stderr)
        return 1
    print(f"IOS-05 report PASS: {args.report}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
