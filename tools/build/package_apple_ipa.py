#!/usr/bin/env python3
"""Package an openQ4 Apple .app bundle into a reproducible sideload .ipa + manifest."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from verify_apple_bundle import RETAIL_DIRECTORIES, retail_asset_problems  # noqa: E402

# Payloads that are compressed already (a pk4 is a zip archive): stored, not deflated again.
STORED_SUFFIXES = (".pk4", ".png", ".jpg", ".jpeg")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_head_sha() -> str:
    res = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
    )
    return res.stdout.strip() if res.returncode == 0 else "unknown"


def package_ipa(app_dir: Path, output_ipa: Path, lane: str, version: str, build_number: str) -> Path:
    if not app_dir.is_dir() or app_dir.suffix != ".app":
        raise ValueError(f"Expected a .app directory, got: {app_dir}")

    # Guard against accidentally packaging proprietary retail Quake 4 content: the same
    # rule verify_apple_bundle.py applies (only the content_packs.json pk4s may ship).
    problems = retail_asset_problems(app_dir)
    if problems:
        raise ValueError("Refusing to package retail asset inside IPA: " + "; ".join(problems))

    output_ipa.parent.mkdir(parents=True, exist_ok=True)
    app_name = app_dir.name
    files = sorted(p for p in app_dir.rglob("*") if p.is_file())

    with zipfile.ZipFile(output_ipa, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for file_path in files:
            rel = file_path.relative_to(app_dir).as_posix()
            arcname = f"Payload/{app_name}/{rel}"
            info = zipfile.ZipInfo(arcname, date_time=(2026, 1, 1, 0, 0, 0))
            stored = rel.lower().endswith(STORED_SUFFIXES)
            info.compress_type = zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED
            # Regular files with Unix modes on any packaging host (extractors apply the mode
            # bits only to Unix entries). Preserve executable bit for Mach-O binaries / dylibs.
            mode = 0o755 if (rel == "openQ4" or rel.endswith(".dylib")) else 0o644
            info.create_system = 3
            info.external_attr = (stat.S_IFREG | mode) << 16
            # Stream each file: the bulk packs run to hundreds of MB. The size up front lets zipfile choose zip64.
            info.file_size = file_path.stat().st_size
            with file_path.open("rb") as source, zf.open(info, "w") as target:
                shutil.copyfileobj(source, target, 1 << 20)

    digest = sha256_file(output_ipa)
    sha_path = output_ipa.with_suffix(output_ipa.suffix + ".sha256")
    sha_path.write_text(f"{digest}  {output_ipa.name}\n", encoding="utf-8", newline="\n")

    game_dylib = app_dir / "Frameworks" / "game_arm64.dylib"
    manifest = {
        "name": "openQ4",
        "lane": lane,
        "version": version,
        "buildNumber": build_number,
        "commit": git_head_sha(),
        "ipa": output_ipa.name,
        "ipaSha256": digest,
        "gameModule": "Frameworks/game_arm64.dylib",
        "gameModuleSha256": sha256_file(game_dylib) if game_dylib.is_file() else "",
        "retailAssetsBundled": False,
        "distribution": "non-commercial-sideload-unsigned-or-user-signed",
    }
    manifest_path = output_ipa.with_suffix(".manifest.json")
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    return manifest_path


def self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="openq4-ipa-selftest-") as td:
        root = Path(td)
        app = root / "openQ4.app"
        (app / "Frameworks").mkdir(parents=True)
        (app / "baseoq4").mkdir(parents=True)
        (app / "openQ4").write_bytes(b"\xcf\xfa\xed\xfeOPENQ4")
        (app / "Frameworks" / "game_arm64.dylib").write_bytes(b"\xcf\xfa\xed\xfeGAME")
        (app / "baseoq4" / "pak0.pk4").write_bytes(b"PK\x03\x04")
        (app / "Info.plist").write_text("<plist/>", encoding="utf-8")

        ipa = root / "openQ4-ios.ipa"
        manifest_path = package_ipa(app, ipa, "iphoneos-arm64", "0.15.0", "42")
        assert ipa.is_file() and manifest_path.is_file()
        assert ipa.with_suffix(".ipa.sha256").is_file()
        with zipfile.ZipFile(ipa, "r") as zf:
            names = set(zf.namelist())
            infos = {info.filename: info for info in zf.infolist()}
            assert zf.testzip() is None
            assert zf.read("Payload/openQ4.app/baseoq4/pak0.pk4") == b"PK\x03\x04"
        assert "Payload/openQ4.app/openQ4" in names
        assert "Payload/openQ4.app/Frameworks/game_arm64.dylib" in names
        assert "Payload/openQ4.app/baseoq4/pak0.pk4" in names
        # Packs are stored, not deflated again; every entry is a regular Unix file, executables 0755.
        assert infos["Payload/openQ4.app/baseoq4/pak0.pk4"].compress_type == zipfile.ZIP_STORED
        assert infos["Payload/openQ4.app/Info.plist"].compress_type == zipfile.ZIP_DEFLATED
        for name, mode in (("openQ4", 0o755), ("Frameworks/game_arm64.dylib", 0o755), ("Info.plist", 0o644)):
            info = infos[f"Payload/openQ4.app/{name}"]
            assert info.create_system == 3 and info.external_attr >> 16 == stat.S_IFREG | mode, name
        # The same bundle packages to the same bytes.
        again = root / "again" / "openQ4-ios.ipa"
        package_ipa(app, again, "iphoneos-arm64", "0.15.0", "42")
        assert sha256_file(again) == sha256_file(ipa)

        # Negative tests: bundling a retail pack (pak001.pk4, game000.pk4) or game folder MUST fail loudly.
        for leak in (app / "baseoq4" / "pak001.pk4", app / "baseoq4" / "game000.pk4",
                     *(app / name for name in RETAIL_DIRECTORIES)):
            if leak.suffix:
                leak.write_bytes(b"RETAIL")
            else:
                leak.mkdir()
            try:
                package_ipa(app, root / "bad.ipa", "iphoneos-arm64", "0.15.0", "42")
                raise AssertionError(f"Expected refusal when {leak.name} is present")
            except ValueError as exc:
                assert leak.name in str(exc), exc
            if leak.suffix:
                leak.unlink()
            else:
                leak.rmdir()
        assert not (root / "bad.ipa").exists()

    print("package_apple_ipa: self-test ok")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Package an Apple .app bundle into an .ipa + manifest.")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--app", type=Path)
    parser.add_argument("--lane", default="iphoneos-arm64")
    parser.add_argument("--version", default="0.15.0")
    parser.add_argument("--build-number", default="1")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if not args.app or not args.output:
        parser.error("--app and --output are required unless --self-test is passed")
    manifest = package_ipa(args.app, args.output, args.lane, args.version, args.build_number)
    print(f"package_apple_ipa: wrote {args.output} and {manifest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
