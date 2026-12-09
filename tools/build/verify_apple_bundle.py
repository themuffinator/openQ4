#!/usr/bin/env python3
"""Verify built openQ4 iOS / visionOS .app or .ipa bundles against release invariants."""

from __future__ import annotations

import argparse
import plistlib
import re
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path

EXPECTED_LOCALES = (
    "en",
    "es",
    "fr",
    "it",
    "pl",
    "ru",
    "de",
    "pt-BR",
    "cs",
    "hu",
    "tr",
    "uk",
)

FORBIDDEN_PRIVATE_APIS = (
    b"CADisplayLinkPrivate",
    b"UIApplicationPrivate",
    b"LSApplicationWorkspace",
    b"_private_mvk",
)


def verify_app_bundle(app_dir: Path, lane: str, public_build: bool) -> list[str]:
    errors: list[str] = []
    if not app_dir.is_dir():
        return [f"bundle directory not found: {app_dir}"]

    is_vision = lane.startswith("xr")

    # 1. Info.plist validation
    plist_path = app_dir / "Info.plist"
    if not plist_path.is_file():
        errors.append("missing Info.plist")
    else:
        try:
            plist = plistlib.loads(plist_path.read_bytes())
        except Exception as exc:
            errors.append(f"unparseable Info.plist: {exc}")
            plist = {}
        if plist:
            version = str(plist.get("CFBundleShortVersionString", ""))
            if not version or "unset" in version.lower():
                errors.append(f"Info.plist CFBundleShortVersionString invalid/unset: {version!r}")
            url_types = plist.get("CFBundleURLTypes") or []
            schemes = [s for e in url_types for s in e.get("CFBundleURLSchemes", [])]
            if "openq4" not in schemes:
                errors.append("Info.plist missing openq4:// URL scheme")
            if not plist.get("UIFileSharingEnabled"):
                errors.append("Info.plist missing UIFileSharingEnabled=true")
            if is_vision:
                manifest = plist.get("UIApplicationSceneManifest") or {}
                if not manifest.get("UIApplicationSupportsMultipleScenes"):
                    errors.append("visionOS Info.plist missing UIApplicationSupportsMultipleScenes")
                if "CADisableMinimumFrameDurationOnPhone" in plist:
                    errors.append("visionOS Info.plist must not contain CADisableMinimumFrameDurationOnPhone")
            else:
                if not plist.get("CADisableMinimumFrameDurationOnPhone"):
                    errors.append("iOS Info.plist missing CADisableMinimumFrameDurationOnPhone")

    # 2. Main executable & CORE-07 unified game module
    exe = app_dir / "openQ4"
    if not exe.is_file():
        errors.append("missing main executable openQ4")
    fw_dir = app_dir / "Frameworks"
    if not (fw_dir / "game_arm64.dylib").is_file():
        errors.append("missing unified CORE-07 Frameworks/game_arm64.dylib")
    for legacy in ("game-sp_arm64.dylib", "game-mp_arm64.dylib", "renderer-vk_arm64.dylib"):
        if (fw_dir / legacy).exists():
            errors.append(f"forbidden split/dynamic module present: Frameworks/{legacy}")

    # 3. Runtime baseoq4 packs & zero retail q4base leakage
    baseoq4 = app_dir / "baseoq4"
    if not (baseoq4 / "pak0.pk4").is_file():
        errors.append("missing baseoq4/pak0.pk4")
    if not (baseoq4 / "mod.json").is_file():
        errors.append("missing baseoq4/mod.json")

    for entry in app_dir.rglob("*"):
        low = entry.name.lower()
        if low == "q4base":
            errors.append(f"forbidden proprietary directory bundled: {entry.relative_to(app_dir)}")
        if re.fullmatch(r"pak\d{3}\.pk4", low):
            errors.append(f"forbidden retail archive bundled: {entry.relative_to(app_dir)}")

    # 4. All 12 .lproj localizations present
    for locale in EXPECTED_LOCALES:
        lproj = app_dir / f"{locale}.lproj"
        if not (lproj / "Localizable.strings").is_file():
            errors.append(f"missing {locale}.lproj/Localizable.strings")
        if not (lproj / "InfoPlist.strings").is_file():
            errors.append(f"missing {locale}.lproj/InfoPlist.strings")

    # 5. Binary hygiene scan (public builds must not expose dev bridge listener or private APIs)
    if exe.is_file():
        blob = exe.read_bytes()
        for token in FORBIDDEN_PRIVATE_APIS:
            if token in blob:
                errors.append(f"forbidden private API marker found in executable: {token.decode()}")
        if public_build and b"openQ4-dev-bridge" in blob:
            errors.append("public build executable contains DEBUG dev-bridge listener thread")

    return errors


def verify_path(target: Path, lane: str, public_build: bool) -> list[str]:
    if target.is_file() and target.suffix.lower() == ".ipa":
        with tempfile.TemporaryDirectory(prefix="openq4-verify-ipa-") as td:
            with zipfile.ZipFile(target, "r") as zf:
                zf.extractall(td)
            payload = Path(td) / "Payload"
            apps = list(payload.glob("*.app")) if payload.is_dir() else []
            if len(apps) != 1:
                return [f"IPA must contain exactly one Payload/*.app, found {len(apps)}"]
            return verify_app_bundle(apps[0], lane, public_build)
    return verify_app_bundle(target, lane, public_build)


def _create_synthetic_app(root: Path, is_vision: bool) -> Path:
    app = root / "openQ4.app"
    (app / "Frameworks").mkdir(parents=True)
    (app / "baseoq4").mkdir(parents=True)
    (app / "openQ4").write_bytes(b"\xcf\xfa\xed\xfeOPENQ4_CLEAN_BINARY")
    (app / "Frameworks" / "game_arm64.dylib").write_bytes(b"\xcf\xfa\xed\xfeGAME")
    (app / "baseoq4" / "pak0.pk4").write_bytes(b"PK\x03\x04")
    (app / "baseoq4" / "mod.json").write_text('{"name":"openQ4"}', encoding="utf-8")

    for locale in EXPECTED_LOCALES:
        lproj = app / f"{locale}.lproj"
        lproj.mkdir(parents=True)
        (lproj / "Localizable.strings").write_text('"k" = "v";\n', encoding="utf-8")
        (lproj / "InfoPlist.strings").write_text('"k" = "v";\n', encoding="utf-8")

    plist: dict[str, object] = {
        "CFBundleIdentifier": "com.darkmatter.openq4",
        "CFBundleShortVersionString": "0.15.0",
        "CFBundleVersion": "100",
        "UIFileSharingEnabled": True,
        "CFBundleURLTypes": [{"CFBundleURLSchemes": ["openq4"]}],
    }
    if is_vision:
        plist["UIApplicationSceneManifest"] = {"UIApplicationSupportsMultipleScenes": True}
    else:
        plist["CADisableMinimumFrameDurationOnPhone"] = True
    (app / "Info.plist").write_bytes(plistlib.dumps(plist))
    return app


def self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="openq4-verify-selftest-") as td:
        root = Path(td)

        # Positive: valid iOS and visionOS bundles pass cleanly.
        ios_app = _create_synthetic_app(root / "ios", is_vision=False)
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
        assert not errs, f"Valid iOS bundle failed: {errs}"

        vis_app = _create_synthetic_app(root / "vision", is_vision=True)
        errs = verify_path(vis_app, "xros-arm64", public_build=True)
        assert not errs, f"Valid visionOS bundle failed: {errs}"

        # Negative 1: retail pak001.pk4 leaked into bundle -> rejected.
        (ios_app / "baseoq4" / "pak001.pk4").write_bytes(b"RETAIL")
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
        assert any("pak001.pk4" in e for e in errs), f"Expected retail pak failure, got {errs}"
        (ios_app / "baseoq4" / "pak001.pk4").unlink()

        # Negative 2: legacy split game-sp_arm64.dylib -> rejected.
        (ios_app / "Frameworks" / "game-sp_arm64.dylib").write_bytes(b"OLD")
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
        assert any("game-sp_arm64.dylib" in e for e in errs), f"Expected split game failure, got {errs}"
        (ios_app / "Frameworks" / "game-sp_arm64.dylib").unlink()

        # Negative 3: public build containing dev bridge -> rejected.
        (ios_app / "openQ4").write_bytes(b"\xcf\xfa\xed\xfeopenQ4-dev-bridge")
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
        assert any("dev-bridge" in e for e in errs), f"Expected public dev-bridge failure, got {errs}"
        # Same binary is allowed in non-public DEBUG builds.
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=False)
        assert not errs, f"Debug build should allow dev-bridge, got {errs}"

        # Negative 4: missing locale -> rejected.
        shutil.rmtree(vis_app / "uk.lproj")
        errs = verify_path(vis_app, "xros-arm64", public_build=True)
        assert any("uk.lproj" in e for e in errs), f"Expected missing locale failure, got {errs}"

    print("verify_apple_bundle: self-test ok (iOS + visionOS positive & negative gates)")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Verify built openQ4 Apple .app or .ipa bundle.")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--bundle", type=Path)
    parser.add_argument("--lane", default="iphoneos-arm64")
    parser.add_argument("--public", action="store_true")
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if not args.bundle:
        parser.error("--bundle is required unless --self-test is passed")
    errs = verify_path(args.bundle, args.lane, args.public)
    if errs:
        for e in errs:
            print(f"verify_apple_bundle FAIL: {e}", file=sys.stderr)
        return 1
    print(f"verify_apple_bundle: ok ({args.bundle}, lane={args.lane}, public={args.public})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
