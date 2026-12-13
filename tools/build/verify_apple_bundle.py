#!/usr/bin/env python3
"""Verify built openQ4 iOS / visionOS .app or .ipa bundles against release invariants."""

from __future__ import annotations

import argparse
import json
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from collections.abc import Callable
from pathlib import Path

CONTENT_PACKS_TABLE = Path(__file__).resolve().with_name("content_packs.json")
# Game folders of a retail Quake 4 or Quake 4: The Awakening install.
RETAIL_DIRECTORIES = ("q4base", "q4mp", "q4xbase")
# Retail pack names (pak001, game000, q4cmp_pak001, zpak_english, zpak_english_01), to word the report.
RETAIL_PACK_PATTERN = re.compile(r"(?:pak\d{3}|game\d{3}|q4cmp_pak\d{3}|zpak_[a-z]+(?:_\d{2})?)\.pk4")
# project.yml signs the game module with this codesign; only macOS has it.
CODESIGN = "/usr/bin/codesign"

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


def openq4_pack_names() -> frozenset[str]:
    """The packs tools/build/content_packs.json declares: the only pk4 archives a bundle may carry."""
    document = json.loads(CONTENT_PACKS_TABLE.read_text(encoding="utf-8"))
    return frozenset(pack["name"].lower() for pack in document["packs"])


def retail_asset_problems(app_dir: Path) -> list[str]:
    """Proprietary Quake 4 content in a bundle: a retail game folder, or a pk4 that is not an openQ4 pack."""
    allowed = openq4_pack_names()
    problems: list[str] = []
    for entry in sorted(app_dir.rglob("*")):
        low = entry.name.lower()
        relative = entry.relative_to(app_dir).as_posix()
        if low in RETAIL_DIRECTORIES:
            problems.append(f"forbidden proprietary directory bundled: {relative}")
        elif low.endswith(".pk4") and low not in allowed:
            if RETAIL_PACK_PATTERN.fullmatch(low):
                problems.append(f"forbidden retail archive bundled: {relative}")
            else:
                problems.append(f"forbidden archive bundled, not an openQ4 content pack: {relative}")
    return problems


def codesign_team(target: Path, run: Callable[..., subprocess.CompletedProcess[str]]) -> str | None:
    """The TeamIdentifier codesign reports for a signed file or bundle ("not set" when ad hoc)."""
    shown = run([CODESIGN, "--display", "--verbose=1", str(target)], capture_output=True, text=True, errors="replace")
    match = re.search(r"^TeamIdentifier=(.+)$", (shown.stdout or "") + (shown.stderr or ""), re.MULTILINE)
    return match.group(1).strip() if match else None


def game_module_signature_problems(app_dir: Path, platform: str = sys.platform,
                                   run: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run) -> list[str]:
    """In a signed bundle, Frameworks/game_arm64.dylib and the app must verify, and the module must
    carry the app's team.

    Xcode signs only the nested code its own embed phases copy; project.yml copies the game
    module with a script and signs it there. A device refuses to load a module that is unsigned,
    ad hoc or signed for another team. Only macOS has codesign, and an unsigned bundle has no
    _CodeSignature/CodeResources, so both skip the check.
    """
    module = app_dir / "Frameworks" / "game_arm64.dylib"
    if platform != "darwin" or not (app_dir / "_CodeSignature" / "CodeResources").is_file() or not module.is_file():
        return []
    try:
        verified = run([CODESIGN, "--verify", "--strict", str(module)],
                       capture_output=True, text=True, errors="replace")
        if verified.returncode != 0:
            detail = ((verified.stderr or "") + (verified.stdout or "")).strip()
            return [f"signed bundle carries an unsigned or invalid Frameworks/game_arm64.dylib: {detail}"]
        sealed = run([CODESIGN, "--verify", "--strict", str(app_dir)],
                     capture_output=True, text=True, errors="replace")
        if sealed.returncode != 0:
            detail = ((sealed.stderr or "") + (sealed.stdout or "")).strip()
            return [f"signed bundle {app_dir.name} does not verify: {detail}"]
        app_team, module_team = codesign_team(app_dir, run), codesign_team(module, run)
    except OSError as exc:
        return [f"signed bundle, but codesign could not check Frameworks/game_arm64.dylib: {exc}"]
    if app_team and module_team and app_team != module_team:
        return [f"Frameworks/game_arm64.dylib TeamIdentifier={module_team} does not match "
                f"the app's TeamIdentifier={app_team}"]
    return []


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

    # 3. Runtime baseoq4 packs & zero retail Quake 4 leakage
    baseoq4 = app_dir / "baseoq4"
    if not (baseoq4 / "pak0.pk4").is_file():
        errors.append("missing baseoq4/pak0.pk4")
    if not (baseoq4 / "mod.json").is_file():
        errors.append("missing baseoq4/mod.json")
    errors.extend(retail_asset_problems(app_dir))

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

    # 6. Signed bundles: the game module is signed for the app's team (checked on macOS)
    errors.extend(game_module_signature_problems(app_dir))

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

        # Negative 1: a retail pack, a pk4 that is not an openQ4 pack, or a retail game folder -> rejected.
        retail = ("pak001.pk4", "game000.pk4", "q4cmp_pak001.pk4", "zpak_english.pk4", "zpak_english_01.pk4")
        for name in (*retail, "Mod.PK4"):
            kind = "retail archive" if name in retail else "not an openQ4 content pack"
            (ios_app / "baseoq4" / name).write_bytes(b"RETAIL")
            errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
            assert any(name in e and kind in e for e in errs), f"Expected {kind} for {name}, got {errs}"
            (ios_app / "baseoq4" / name).unlink()
        for name in RETAIL_DIRECTORIES:
            (ios_app / name).mkdir()
            errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
            assert any(f"directory bundled: {name}" in e for e in errs), f"Expected {name} refused, got {errs}"
            (ios_app / name).rmdir()
        # Every openQ4 content pack passes, the Awakening language pack included.
        assert "zpak_english_awakening.pk4" in openq4_pack_names()
        for name in openq4_pack_names():
            (ios_app / "baseoq4" / name).write_bytes(b"PK\x03\x04")
        errs = verify_path(ios_app, "iphoneos-arm64", public_build=True)
        assert not errs, f"openQ4 content packs must pass, got {errs}"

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

        # Negative 5: a signed bundle's game module that does not verify, or carries another team -> rejected.
        # codesign is faked here, so every host runs these checks; the real check runs only on macOS.
        def fake_codesign(app_team: str, module_team: str, verify_code: int = 0, app_verify_code: int = 0):
            def run(command: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
                if "--verify" in command:
                    code = verify_code if command[-1].endswith(".dylib") else app_verify_code
                    error = f"{command[-1]}: code object is not signed at all" if code else ""
                    return subprocess.CompletedProcess(command, code, "", error)
                team = module_team if command[-1].endswith(".dylib") else app_team
                return subprocess.CompletedProcess(command, 0, "", f"Identifier=x\nTeamIdentifier={team}\n")
            return run

        def no_codesign(command: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
            raise FileNotFoundError(command[0])

        (ios_app / "_CodeSignature").mkdir()
        (ios_app / "_CodeSignature" / "CodeResources").write_bytes(b"<plist/>")
        for app_team in ("ABCDE12345", "not set"):  # team-signed device build, ad hoc simulator build
            errs = game_module_signature_problems(ios_app, "darwin", fake_codesign(app_team, app_team))
            assert not errs, f"Module signed like the app must pass, got {errs}"
        errs = game_module_signature_problems(ios_app, "darwin", fake_codesign("ABCDE12345", "ABCDE12345", 1))
        assert any("not signed at all" in e for e in errs), f"Expected unsigned module failure, got {errs}"
        errs = game_module_signature_problems(ios_app, "darwin", fake_codesign("ABCDE12345", "ABCDE12345", 0, 1))
        assert any("does not verify" in e for e in errs), f"Expected broken app seal failure, got {errs}"
        errs = game_module_signature_problems(ios_app, "darwin", fake_codesign("ABCDE12345", "not set"))
        assert any("TeamIdentifier=not set" in e for e in errs), f"Expected team mismatch failure, got {errs}"
        errs = game_module_signature_problems(ios_app, "darwin", no_codesign)
        assert any("could not check" in e for e in errs), f"Expected missing codesign failure, got {errs}"
        # Other hosts have no codesign, and an unsigned bundle has no team to match.
        assert not game_module_signature_problems(ios_app, "linux", fake_codesign("ABCDE12345", "not set"))
        shutil.rmtree(ios_app / "_CodeSignature")
        assert not game_module_signature_problems(ios_app, "darwin", fake_codesign("ABCDE12345", "not set"))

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
