#!/usr/bin/env python3
"""Strict localization contract for mobile/apple/ (all 12 openQ4 locales)."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
APPLE_DIR = REPO_ROOT / "mobile" / "apple"
RESOURCES_DIR = APPLE_DIR / "Resources"
SYNC_SCRIPT = REPO_ROOT / "tools" / "build" / "sync_apple_localization.py"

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

EXPECTED_INFOPLIST_KEYS = {
    "NSBluetoothAlwaysUsageDescription",
    "NSBluetoothPeripheralUsageDescription",
}

STRINGS_LINE_RE = re.compile(r'^"((?:[^"\\]|\\.)+)"\s*=\s*"((?:[^"\\]|\\.)+)";\s*$')
FORMAT_SPEC_RE = re.compile(r"%(?:\d+\$)?(?:[-+#0 ]*)?(?:\d+)?(?:\.\d+)?(?:ll|l|hh|h|z)?[@diuoxXfFeEgGaAcsp%]")


def fail(msg: str) -> None:
    print(f"apple_localization_contract FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def unescape_strings(val: str) -> str:
    return val.replace("\\n", "\n").replace('\\"', '"').replace("\\\\", "\\")


def parse_strings_file(path: Path) -> dict[str, str]:
    if not path.is_file():
        fail(f"missing {path.relative_to(REPO_ROOT)}")
    out: dict[str, str] = {}
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("/*") or line.startswith("//"):
            continue
        m = STRINGS_LINE_RE.match(line)
        if not m:
            fail(f"{path.relative_to(REPO_ROOT)}:{lineno}: invalid .strings syntax: {line!r}")
        key = unescape_strings(m.group(1))
        val = unescape_strings(m.group(2))
        if not key or not val:
            fail(f"{path.relative_to(REPO_ROOT)}:{lineno}: empty key or value")
        if key in out:
            fail(f"{path.relative_to(REPO_ROOT)}:{lineno}: duplicate key {key!r}")
        out[key] = val
    return out


def extract_code_keys() -> set[str]:
    keys: set[str] = set()
    pattern = re.compile(r'OpenQ4_L\(@"([^"]+)"\)|LocalizedStringKey\("([^"]+)"\)')
    for path in APPLE_DIR.rglob("*"):
        if path.suffix in {".m", ".mm", ".swift", ".h"}:
            text = path.read_text(encoding="utf-8")
            for a, b in pattern.findall(text):
                keys.add(a or b)
    return keys


def extract_format_specs(value: str) -> list[str]:
    specs = FORMAT_SPEC_RE.findall(value)
    return [s for s in specs if s != "%%"]


def main() -> int:
    code_keys = extract_code_keys()
    if not code_keys:
        fail("no OpenQ4_L or LocalizedStringKey references found under mobile/apple/")

    # 1. Verify sync generator has zero drift.
    res = subprocess.run([sys.executable, str(SYNC_SCRIPT), "--check"], capture_output=True, text=True)
    if res.returncode != 0:
        fail(f"sync_apple_localization.py --check failed:\n{res.stderr.strip()}")

    # 2. Verify all 12 .lproj directories and parse English baseline.
    en_loc = parse_strings_file(RESOURCES_DIR / "en.lproj" / "Localizable.strings")
    missing_in_en = sorted(code_keys - set(en_loc))
    unused_in_en = sorted(set(en_loc) - code_keys)
    if missing_in_en:
        fail(f"en.lproj/Localizable.strings missing keys referenced in code: {missing_in_en}")
    if unused_in_en:
        fail(f"en.lproj/Localizable.strings has orphaned keys not referenced in code: {unused_in_en}")

    en_specs = {k: extract_format_specs(v) for k, v in en_loc.items()}

    for locale in EXPECTED_LOCALES:
        lproj = RESOURCES_DIR / f"{locale}.lproj"
        loc = parse_strings_file(lproj / "Localizable.strings")
        plist = parse_strings_file(lproj / "InfoPlist.strings")

        if set(loc) != set(en_loc):
            missing = sorted(set(en_loc) - set(loc))
            extra = sorted(set(loc) - set(en_loc))
            fail(f"{locale}.lproj/Localizable.strings key mismatch: missing={missing}, extra={extra}")

        if set(plist) != EXPECTED_INFOPLIST_KEYS:
            fail(f"{locale}.lproj/InfoPlist.strings keys must match {sorted(EXPECTED_INFOPLIST_KEYS)}, got {sorted(plist)}")

        for key, val in loc.items():
            specs = extract_format_specs(val)
            if sorted(specs) != sorted(en_specs[key]):
                fail(
                    f"{locale}.lproj/Localizable.strings key {key!r}: format specifier mismatch "
                    f"(expected {en_specs[key]}, got {specs})"
                )

    print(
        f"apple_localization_contract: ok ({len(EXPECTED_LOCALES)} locales, "
        f"{len(en_loc)} Localizable keys, {len(EXPECTED_INFOPLIST_KEYS)} InfoPlist keys)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
