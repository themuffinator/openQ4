#!/usr/bin/env python3
"""Exercise tools/build/update_manifest.py against a fake release.

Builds a manifest from fake update archives and packs and checks that 0.15.0's
updater would accept it: 0.15.0 refuses the whole manifest over any name in
"packs" but pak0-pak9, so a language pack must go under "language_packs".
Then generates a throwaway key into a copy of UpdateSigningKey.h, signs,
verifies, and checks the refusals: a missing required platform, a published
pack that does not match content-packs.json, a bulk language pack, a Windows
update zip that installed games would refuse to extract, a key that does not
match the compiled public key, and a tampered manifest. The tool's zip limits
must be no looser than the ones compiled into src/updater/UpdateCore.cpp. The
signing checks are skipped when `cryptography` is not installed.
"""

from __future__ import annotations

import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools" / "build" / "update_manifest.py"
HEADER = ROOT / "src" / "updater" / "UpdateSigningKey.h"
UPDATE_CORE = ROOT / "src" / "updater" / "UpdateCore.cpp"
ZIP_LIMIT_NAMES = ("MAX_ZIP_ARCHIVE_BYTES", "MAX_ZIP_ENTRY_BYTES", "MAX_ZIP_TOTAL_BYTES", "MAX_ZIP_ENTRIES")
ZIP_LIMIT_RE = re.compile(r"static constexpr std::uint(?:32|64)_t (MAX_ZIP_[A-Z_]+) = ([0-9uUlL *]+);")


def run(*args: str, env: dict | None = None) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(TOOL), *args], capture_output=True, text=True, env=env)


def load_tool():
    spec = importlib.util.spec_from_file_location("openq4_update_manifest", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def compiled_zip_limits() -> dict[str, int]:
    """ExtractZip's limits, as UpdateCore.cpp spells them (512ull * 1024 * 1024)."""
    limits = {}
    for name, expression in ZIP_LIMIT_RE.findall(UPDATE_CORE.read_text(encoding="utf-8")):
        value = 1
        for factor in expression.split("*"):
            value *= int(factor.strip().rstrip("uUlL"))
        limits[name] = value
    return limits


def zip_bytes(members: list[tuple[str, bytes]], compression: int = zipfile.ZIP_DEFLATED) -> bytes:
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", compression=compression) as archive:
        for name, data in members:
            archive.writestr(name, data)
    return buffer.getvalue()


def claim_sizes(data: bytes, size: int) -> bytes:
    """Rewrite each central directory record's uncompressed size: ExtractZip and
    the manifest tool refuse from that field, before inflating anything."""
    out = bytearray(data)
    eocd = out.rindex(b"PK\x05\x06")
    count, _, offset = struct.unpack_from("<HII", out, eocd + 10)
    for _ in range(count):
        if out[offset:offset + 4] != b"PK\x01\x02":
            raise RuntimeError("unexpected zip directory layout")
        struct.pack_into("<I", out, offset + 24, size)
        name_length, extra_length, comment_length = struct.unpack_from("<HHH", out, offset + 28)
        offset += 46 + name_length + extra_length + comment_length
    return bytes(out)


HEX32 = re.compile(r"^[0-9a-fA-F]{32}$")
HEX64 = re.compile(r"^[0-9a-fA-F]{64}$")
MAX_DOWNLOAD_BYTES = 4 * 1024 * 1024 * 1024


def accepted_by_0150(document: dict) -> str:
    """The pack checks of ParseManifest in v0.15.0's src/updater/UpdateCore.cpp.

    Returns "" when 0.15.0 would accept the manifest's pack list, else why not.
    0.15.0 ignores members it does not know, such as "language_packs".
    """
    packs = document.get("packs")
    if not isinstance(packs, list):
        return "manifest has no pack list"
    seen = set()
    for entry in packs:
        name = entry.get("name") if isinstance(entry, dict) else None
        # IsPackName: exactly "pak" + one digit + ".pk4"
        if not (isinstance(name, str) and len(name) == 8 and name[:3] == "pak" and name[3].isdigit()
                and name[3].isascii() and name[4:] == ".pk4"):
            return f"pack name {name!r} is not pak0-pak9"
        size = entry.get("size")
        if not (isinstance(entry.get("md5"), str) and HEX32.fullmatch(entry["md5"])
                and isinstance(entry.get("sha256"), str) and HEX64.fullmatch(entry["sha256"])
                and isinstance(size, int) and not isinstance(size, bool) and 0 <= size <= MAX_DOWNLOAD_BYTES
                and isinstance(entry.get("bulk"), bool)):
            return f"pack entry {name} is invalid"
        if name in seen:
            return f"pack {name} is listed twice"
        seen.add(name)
    return ""


def main() -> int:
    try:
        import cryptography  # noqa: F401
        have_cryptography = True
    except ImportError:
        have_cryptography = False

    failures: list[str] = []

    def check(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)
            print("FAIL:", message)

    scratch = Path(tempfile.mkdtemp(prefix="openq4-update-manifest-"))
    try:
        artifacts = scratch / "artifacts"
        artifacts.mkdir()
        version = "0.15.0"
        for name in (
            f"openq4-{version}-linux-x64-update.tar.xz",
            f"openq4-{version}-linux-arm64-preview-update.tar.xz",
            f"openq4-{version}-windows-x64-symbols.zip",
        ):
            (artifacts / name).write_bytes(name.encode() * 10)
        # the tool opens Windows update zips, which installed games extract themselves
        for name in (f"openq4-{version}-windows-x64-update.zip", f"openq4-{version}-windows-arm64-update.zip"):
            (artifacts / name).write_bytes(zip_bytes([("README.txt", name.encode() * 10),
                                                      ("baseoq4/game_x64.dll", b"game module")]))
        pak1 = b"light grids" * 100
        (artifacts / "pak1.pk4").write_bytes(pak1)
        packs = {
            "version_tag": version,
            "packs": [
                {"name": "pak0.pk4", "md5": "0" * 32, "sha256": "1" * 64, "size": 5, "bulk": False},
                {"name": "pak1.pk4", "md5": hashlib.md5(pak1).hexdigest(), "sha256": hashlib.sha256(pak1).hexdigest(),
                 "size": len(pak1), "bulk": True},
                {"name": "pak3.pk4", "md5": "2" * 32, "sha256": "3" * 64, "size": 7, "bulk": False},
                {"name": "zpak_english_awakening.pk4", "md5": "4" * 32, "sha256": "5" * 64, "size": 9, "bulk": False},
            ],
        }
        content_packs = artifacts / f"openq4-{version}-content-packs.json"
        content_packs.write_text(json.dumps(packs), encoding="utf-8")
        manifest = artifacts / "openq4-update.json"
        build = ["build", "--version", version, "--tag", "v" + version, "--artifact-dir", str(artifacts),
                 "--content-packs", str(content_packs), "--out", str(manifest),
                 "--require", "windows-x64", "--require", "linux-x64"]

        result = run(*build)
        check(result.returncode == 0, f"build succeeds: {result.stderr}")
        document = json.loads(manifest.read_text(encoding="utf-8"))
        check(sorted(document["packages"]) == ["linux-arm64", "linux-x64", "windows-arm64", "windows-x64"],
              f"all four platforms found ({sorted(document['packages'])})")
        check(document["packages"]["linux-arm64"]["archive"].endswith("-linux-arm64-preview-update.tar.xz"),
              "the preview Linux ARM64 archive is used")
        win = artifacts / f"openq4-{version}-windows-x64-update.zip"
        check(document["packages"]["windows-x64"]["sha256"] == hashlib.sha256(win.read_bytes()).hexdigest(),
              "archive digest")
        check(document["tag"] == "v" + version and document["schema"] == 1 and document["product"] == "openQ4", "header fields")
        reason = accepted_by_0150(document)
        check(not reason, f"0.15.0's updater accepts the manifest ({reason})")
        check([pack["name"] for pack in document["packs"]] == ["pak0.pk4", "pak1.pk4", "pak3.pk4"],
              f"packs keeps every numbered pack ({[pack['name'] for pack in document['packs']]})")
        check([pack["name"] for pack in document.get("language_packs", [])] == ["zpak_english_awakening.pk4"],
              "the language pack is listed under language_packs")
        check(accepted_by_0150({"packs": document["packs"] + document["language_packs"]}) != "",
              "the 0.15.0 check refuses a language pack under packs")

        bulk_language = dict(packs, packs=packs["packs"] + [
            {"name": "zpak_french_awakening.pk4", "md5": "6" * 32, "sha256": "7" * 64, "size": 9, "bulk": True}])
        bulk_packs = scratch / "bulk-language.json"
        bulk_packs.write_text(json.dumps(bulk_language), encoding="utf-8")
        bad = run("build", "--version", version, "--tag", "v" + version, "--artifact-dir", str(artifacts),
                  "--content-packs", str(bulk_packs), "--out", str(scratch / "x.json"))
        check(bad.returncode != 0 and "cannot be a bulk pack" in bad.stderr, "a bulk language pack is refused")

        bad = run("build", "--version", version, "--tag", "v" + version, "--artifact-dir", str(artifacts),
                  "--content-packs", str(content_packs), "--out", str(scratch / "x.json"), "--require", "windows-x64",
                  "--require", "linux-x64", "--require", "linux-arm64", "--require", "windows-arm64")
        check(bad.returncode == 0, "every platform can be required when present")

        # Installed games refuse to extract a zip over ExtractZip's limits, and a
        # later release cannot change the limits they already have.
        tool = load_tool()
        compiled = compiled_zip_limits()
        check(sorted(compiled) == sorted(ZIP_LIMIT_NAMES), f"ExtractZip's limits found in UpdateCore.cpp ({sorted(compiled)})")
        for name in ZIP_LIMIT_NAMES:
            ours = getattr(tool, name, None)
            check(isinstance(ours, int) and name in compiled and 0 < ours <= compiled[name],
                  f"the tool's {name} ({ours}) is no looser than UpdateCore.cpp's ({compiled.get(name)})")

        def zip_refusal(data: bytes) -> str:
            """Why the tool refuses a Windows update zip of these bytes, or ""."""
            fixture = scratch / "fixture-update.zip"
            fixture.write_bytes(data)
            try:
                tool.check_update_zip(fixture)
            except tool.ManifestError as exc:
                return str(exc)
            return ""

        win_zip = win.read_bytes()
        check(zip_refusal(win_zip) == "", "the fake release's update zip is accepted")
        reason = zip_refusal(b"not a zip" * 10)
        check("not a readable zip" in reason, f"an update archive that is not a zip is refused ({reason})")
        saved_limit = tool.MAX_ZIP_ARCHIVE_BYTES
        tool.MAX_ZIP_ARCHIVE_BYTES = len(win_zip) - 1
        try:
            reason = zip_refusal(win_zip)
        finally:
            tool.MAX_ZIP_ARCHIVE_BYTES = saved_limit
        check(f"is {len(win_zip)} bytes" in reason, f"an archive over the size limit is refused ({reason})")
        # directory entries count toward the limit, as they do in the zip directory
        entries = [(f"docs/{index:05d}.txt", b"") for index in range(tool.MAX_ZIP_ENTRIES - 1)] + [("docs/", b"")]
        reason = zip_refusal(zip_bytes(entries, zipfile.ZIP_STORED))
        check(reason == "", f"a zip of exactly {tool.MAX_ZIP_ENTRIES} entries is accepted ({reason})")
        too_many = zip_bytes(entries + [("more/", b"")], zipfile.ZIP_STORED)
        reason = zip_refusal(too_many)
        check(f"has {tool.MAX_ZIP_ENTRIES + 1} entries" in reason, f"one entry too many is refused ({reason})")
        single = zip_bytes([("baseoq4/zpak_english_large.pk4", b"pack")])
        reason = zip_refusal(claim_sizes(single, tool.MAX_ZIP_ENTRY_BYTES))
        check(reason == "", f"a file of exactly the per-file limit is accepted ({reason})")
        reason = zip_refusal(claim_sizes(single, tool.MAX_ZIP_ENTRY_BYTES + 1))
        check("per file" in reason, f"a file over the per-file limit is refused ({reason})")
        fitting = tool.MAX_ZIP_TOTAL_BYTES // tool.MAX_ZIP_ENTRY_BYTES
        reason = zip_refusal(claim_sizes(zip_bytes([(f"baseoq4/zpak_{index}.pk4", b"pack") for index in range(fitting)]),
                                         tool.MAX_ZIP_ENTRY_BYTES))
        check(reason == "", f"files that fill the total limit are accepted ({reason})")
        reason = zip_refusal(claim_sizes(zip_bytes([(f"baseoq4/zpak_{index}.pk4", b"pack") for index in range(fitting + 1)]),
                                         tool.MAX_ZIP_ENTRY_BYTES))
        check("unpacks to" in reason, f"files over the total limit are refused ({reason})")
        win.write_bytes(too_many)
        bad = run(*build[:-4], "--out", str(scratch / "x.json"), "--require", "windows-x64")
        check(bad.returncode != 0 and win.name in bad.stderr and "entries" in bad.stderr,
              f"build refuses a Windows update zip installed games would not extract ({bad.stderr.strip()})")
        win.write_bytes(win_zip)

        (artifacts / "pak1.pk4").write_bytes(b"not the pack")
        bad = run(*build[:-4], "--out", str(scratch / "x.json"))
        check(bad.returncode != 0 and "does not match" in bad.stderr, "a published pack that differs is refused")
        (artifacts / "pak1.pk4").write_bytes(pak1)
        (artifacts / f"openq4-{version}-linux-x64-update.tar.xz").unlink()
        bad = run(*build)
        check(bad.returncode != 0 and "linux-x64" in bad.stderr, "a missing required platform is refused")
        bad = run("build", "--version", version, "--tag", "v0.15.1", "--artifact-dir", str(artifacts),
                  "--content-packs", str(content_packs), "--out", str(scratch / "x.json"))
        check(bad.returncode != 0, "a tag that is not v + version is refused")

        if not have_cryptography:
            print("update manifest tool: signing checks skipped (cryptography is not installed)")
            return report(failures)

        header = scratch / "UpdateSigningKey.h"
        shutil.copy2(HEADER, header)
        private = scratch / "keys" / "signing.pem"
        result = run("keygen", "--private-key", str(private), "--header", str(header))
        check(result.returncode == 0 and private.is_file(), f"keygen: {result.stderr}")
        check(run("keygen", "--private-key", str(private), "--header", str(header)).returncode != 0,
              "keygen refuses to overwrite a key")
        check(run("keygen", "--private-key", str(ROOT / ".tmp" / "never.pem"), "--header", str(header)).returncode != 0,
              "keygen refuses a key inside the repository")
        compiled = header.read_text(encoding="utf-8")
        check('OPENQ4_UPDATE_SIGNING_PUBLIC_KEY ""' not in compiled, "public key written to the header")

        env = dict(os.environ, OPENQ4_UPDATE_SIGNING_KEY=private.read_text(encoding="ascii"))
        result = run("sign", "--manifest", str(manifest), "--check-header", str(header), env=env)
        check(result.returncode == 0, f"sign: {result.stderr}")
        signature = manifest.with_name(manifest.name + ".sig")
        check(len(signature.read_text(encoding="ascii").strip()) == 128, "hex signature")
        check(run("verify", "--manifest", str(manifest), "--header", str(header)).returncode == 0, "verify")

        other = dict(os.environ, OPENQ4_UPDATE_SIGNING_KEY="ab" * 32)
        result = run("sign", "--manifest", str(manifest), "--out", str(scratch / "other.sig"), "--check-header",
                     str(header), env=other)
        check(result.returncode != 0 and "does not match" in result.stderr, "a key the build does not trust is refused")

        manifest.write_bytes(manifest.read_bytes().replace(b'"schema": 1', b'"schema": 1 '))
        check(run("verify", "--manifest", str(manifest), "--header", str(header)).returncode != 0,
              "a changed manifest no longer verifies")
        check(run("verify", "--manifest", str(manifest), "--header", str(HEADER)).returncode != 0
              if 'OPENQ4_UPDATE_SIGNING_PUBLIC_KEY ""' in HEADER.read_text(encoding="utf-8") else True,
              "an empty compiled key verifies nothing")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    return report(failures)


def report(failures: list[str]) -> int:
    if failures:
        print(f"{len(failures)} update manifest tool checks failed")
        return 1
    print("update manifest tool: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
