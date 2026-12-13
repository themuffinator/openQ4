#!/usr/bin/env python3
"""Strict localization contract for mobile/apple/ (all 12 openQ4 locales)."""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path
from typing import NoReturn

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
FORMAT_SPEC_RE = re.compile(
    r"%(?P<position>\d+\$)?(?P<spec>(?:[-+#0 ]*)?(?:\d+)?(?:\.\d+)?(?:ll|l|hh|h|z)?[@diuoxXfFeEgGaAcsp%])"
)


def fail(msg: str) -> NoReturn:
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


def format_arguments(value: str) -> dict[int, str]:
    """Map each argument a format string takes, numbered from 1, to its specifier.

    stringWithFormat: takes its arguments in order: a sequential specifier takes
    the next one and a positional one (%2$d) names it. The specifier is kept
    without its position, so a translation may move an argument only by naming
    it, and must give it English's exact specifier wherever it goes.
    """
    arguments: dict[int, str] = {}
    sequential = positional = 0
    for match in FORMAT_SPEC_RE.finditer(value):
        spec = "%" + match["spec"]
        if spec == "%%":
            continue
        if match["position"]:
            positional += 1
            index = int(match["position"][:-1])
            if index < 1:
                raise ValueError(f"argument positions start at 1, got {match[0]!r}")
        else:
            sequential += 1
            index = sequential
        if arguments.setdefault(index, spec) != spec:
            raise ValueError(f"argument {index} is formatted as both {arguments[index]!r} and {spec!r}")
    if sequential and positional:
        raise ValueError("mixes sequential and positional format specifiers")
    return arguments


def format_arguments_or_fail(value: str, context: str) -> dict[int, str]:
    try:
        return format_arguments(value)
    except ValueError as error:
        fail(f"{context}: {error}")


def check_format_rules() -> None:
    """The comparison itself: argument order and type, positions and mixed styles."""
    english = format_arguments("Incomplete q4base: %d of %d required paks found. Missing: %@")
    if english != {1: "%d", 2: "%d", 3: "%@"}:
        fail(f"format_arguments misread its English sample: {english}")
    for same in (
        "Incomplete q4base: %d / %d required paks found. Missing: %@",
        "Of the %2$d required paks, %1$d were found. Missing: %3$@",
        "100%% %d / %d: %@",
    ):
        if format_arguments(same) != english:
            fail(f"format_arguments rejected {same!r}, which takes English's arguments")
    for different in (
        "Missing: %@ (%d / %d)",  # %@ would read the first int as an object
        "%d / %d",
        "%d / %d: %@ %@",
        "%2$d / %1$d: %3$s",
    ):
        if format_arguments(different) == english:
            fail(f"format_arguments accepted {different!r}, which takes other arguments than English")
    for invalid in ("%2$d / %d: %3$@", "%1$d / %1$@", "%0$d"):
        try:
            format_arguments(invalid)
        except ValueError:
            continue
        fail(f"format_arguments accepted the invalid format {invalid!r}")


def main() -> int:
    check_format_rules()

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

    en_args = {
        k: format_arguments_or_fail(v, f"en.lproj/Localizable.strings key {k!r}") for k, v in en_loc.items()
    }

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
            context = f"{locale}.lproj/Localizable.strings key {key!r}"
            args = format_arguments_or_fail(val, context)
            if args != en_args[key]:
                fail(
                    f"{context}: format specifier mismatch, by argument "
                    f"(expected {en_args[key]}, got {args})"
                )

    print(
        f"apple_localization_contract: ok ({len(EXPECTED_LOCALES)} locales, "
        f"{len(en_loc)} Localizable keys, {len(EXPECTED_INFOPLIST_KEYS)} InfoPlist keys)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
