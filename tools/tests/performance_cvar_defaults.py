#!/usr/bin/env python3
"""Fail when a cvar default with a performance cost changes without a release note (FPS-09).

A changed default is the cheapest way to lose frame rate between two releases:
0.13.2 to 0.14 lost most of its frame rate to presets and defaults, not to code
(docs/dev/performance-report.md section 6). This check needs no GPU and no game
launch. It reads the cvar definitions out of the C++ sources and compares their
defaults with the committed baseline, docs/dev/performance-cvar-defaults.json.

Scope: which cvars count as having a performance cost. The rule is derived
from the tree, not from a hand-kept list:

  1. every cvar defined under src/renderer/, src/bse/ or src/sound/ (the
     renderers, the effects runtime and the sound mixer);
  2. every cvar a performance preset sets: a name quoted in
     src/framework/PerformancePreset.cpp;
  3. anywhere else in src/, a cvar whose name starts with one of
     SCOPE_NAME_PATTERNS: the r_, image_, bse_ and s_ families wherever they
     are defined, frame pacing, presets and the machine class, worker
     threads, asset loading, per-eye rendering, presentation smoothing, and
     the retained interface and HUD.

Vendored code (src/external/) and the offline tools (src/tools/,
src/imagetools/, src/mayaimport/) are not scanned.

What it reads: `idCVar name( "cvar", "default", flags, ... )` and
`idModeCVar name( "cvar", "sp default", spFlags, "mp default", mpFlags, ... )`
(docs/dev/unified-game-module.md), across lines, in every preprocessor branch
except `#if 0`, with adjacent string literals joined. A default that is not a
string literal is recorded as its expression text; when that text names a
`#define` or a `const char *` constant whose every definition is a literal,
the literals are recorded with it, so changing the macro's value is a changed
default too. A cvar defined more than once with different defaults
(preprocessor branches around or inside the definition, a module that declares
its own copy) is recorded with every variant. The tree defines no cvar through
a macro of its own; one that did would not be seen.

    python tools/tests/performance_cvar_defaults.py            # the check (CI)
    python tools/tests/performance_cvar_defaults.py --update   # accept the tree's defaults
    python tools/tests/performance_cvar_defaults.py --release  # a release was cut: clear `pending`
    python tools/tests/performance_cvar_defaults.py --self-test

The check fails on a changed default, on an in-scope cvar the baseline does
not have, on a baseline entry the tree no longer defines, and while a changed
default is waiting for its release note. `--update` rewrites the baseline and
appends every changed default (name, old, new) to its `pending` list; a
pending entry is satisfied once the cvar's name appears in an unreleased entry
of docs/dev/release-completion.md, which is an entry whose heading is dated
after the baseline's `released_through`. `--release` clears `pending` and
moves `released_through` to the release date. A new cvar needs `--update` but
no release note; a removed one likewise.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import re
import sys
import tempfile
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
BASELINE = "docs/dev/performance-cvar-defaults.json"
RELEASE_NOTES = "docs/dev/release-completion.md"
SCHEMA = 1

SOURCE_SUFFIXES = (".cpp", ".h", ".hpp", ".inl", ".mm", ".m", ".c", ".cc")
SKIPPED_DIRECTORIES = ("src/external", "src/tools", "src/imagetools", "src/mayaimport")
SCOPE_DIRECTORIES = ("src/renderer", "src/bse", "src/sound")
PRESET_TABLE = "src/framework/PerformancePreset.cpp"
# Names that cost frame or loading time wherever they are defined. Each is the
# start of a name, so a new cvar of the same family is in scope the day it is
# added; the families are the ones the tree had when this was written.
SCOPE_NAME_PATTERNS = (
    # Renderer, texture, effect and sound settings defined outside their own directories (window and display
    # modes in src/sys, migration markers in src/framework, voice chat in src/game).
    r"r_", r"image_", r"bse_", r"s_",
    # Frame pacing: the frame cap, the tic and its wait, the timer the wait relies on.
    r"com_maxfps", r"com_fixedTic", r"com_minTics", r"com_preciseTic", r"com_preciseFrameWait",
    r"com_steamDeck\w*FrameCap", r"win_timerUpdate", r"win_keepTimerResolution",
    # Presets and the machine class they are chosen from.
    r"com_performancePreset", r"com_machineSpec", r"com_platformProfile", r"com_videoRam", r"sys_videoRam",
    # Worker threads, and work moved to or from them.
    r"jobs_", r"com_asyncSound", r"com_asyncInput", r"com_forceGenericSIMD", r"com_saveGame\w*OnWorker",
    # Asset loading.
    r"com_levelLoad", r"com_loadingWarmFirstFrame", r"fs_cache", r"fs_reusePackHandles",
    # Per-eye rendering cost.
    r"vr_renderScale", r"vr_performanceLevel", r"vr_refreshRate", r"vr_vehicleStereo", r"vr_mirror",
    # Presentation smoothing between tics, and the retained interface and HUD (their caches and effects).
    r"g_presentation", r"in_presentationView", r"ui_retained", r"ui_hudLayout",
)
SCOPE_NAME_RE = re.compile(r"(?:" + "|".join(SCOPE_NAME_PATTERNS) + r")")

DEFINITION_RE = re.compile(r"\b(idCVar|idModeCVar)\s+((?:\w+\s*::\s*)*\w+)\s*\(")
DEFINE_RE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[ \t]+(.+?)[ \t]*$", re.MULTILINE)
CONSTANT_RE = re.compile(r"\bconst\s+char\s*\*\s*(?:const\s+)?([A-Za-z_]\w*)\s*=\s*([^;]+?)\s*;")
DIRECTIVE_RE = re.compile(r"[ \t]*#[ \t]*([a-z]+)\b(.*)")
CONDITIONAL_OPENERS = ("if", "ifdef", "ifndef")
MAX_BRANCH_VARIANTS = 64
NUMBER_RE = re.compile(r"[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?[fFuUlL]*")
DATED_HEADING_RE = re.compile(
    r"^## .*?(\d{1,2})\s+(January|February|March|April|May|June|July|August|September|October|November|December)"
    r"\s+(\d{4})\s*$", re.MULTILINE)
MONTHS = {name: index + 1 for index, name in enumerate(
    "January February March April May June July August September October November December".split())}
SIMPLE_ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", '"': '"', "'": "'", "a": "\a", "b": "\b",
                  "f": "\f", "v": "\v", "?": "?"}


# ----------------------------------------------------------------------------
# Reading C++
# ----------------------------------------------------------------------------

def literal_end(text: str, start: int) -> int:
    """The index after the string or character literal whose opening quote is at `start`. A raw string
    (R"tag(...)tag") runs to its closing tag; any other literal that reaches the end of its line was not one
    (an apostrophe in an #error line) and ends there."""
    quote = text[start]
    n = len(text)
    if quote == '"' and start > 0 and text[start - 1] == "R":
        opening = text.find("(", start)
        if opening >= 0 and opening - start <= 17 and "\n" not in text[start:opening]:
            closing = text.find(")" + text[start + 1:opening] + '"', opening)
            return n if closing < 0 else closing + (opening - start) + 1
    i = start + 1
    while i < n:
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote:
            return i + 1
        if c == "\n":
            return i
        i += 1
    return n


def blank(out: list[str], begin: int, end: int) -> None:
    for k in range(begin, end):
        if out[k] != "\n":
            out[k] = " "


def blank_comments(text: str) -> tuple[str, str]:
    """Two copies of the text, each as long as the original with the same line breaks: one with the comments
    replaced by spaces, and one with the insides of string and character literals blanked as well, in which a
    match can only be code."""
    source = list(text)
    code = list(text)
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
            end = literal_end(text, i)
            blank(code, i + 1, end - 1)
            i = end
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            end = i
            # A line comment ends at the first newline that no backslash continues.
            while end < n and not (text[end] == "\n" and text[end - 1] != "\\"):
                end += 1
            blank(source, i, end)
            blank(code, i, end)
            i = end
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            blank(source, i, end)
            blank(code, i, end)
            i = end
        else:
            i += 1
    return "".join(source), "".join(code)


def disabled_lines(code: str) -> set[int]:
    """The line numbers (from 0) inside a branch that never compiles: `#if 0` up to its #else, #elif or #endif,
    and the #else of an `#if 1`."""
    dead: set[int] = set()
    stack: list[dict[str, bool]] = []
    for index, line in enumerate(code.split("\n")):
        directive = re.match(r"[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b(.*)", line)
        if directive:
            word, rest = directive.group(1), directive.group(2).strip()
            if word in ("if", "ifdef", "ifndef"):
                stack.append({"dead": word == "if" and rest == "0", "else_dead": word == "if" and rest == "1",
                              "outer": bool(stack) and (stack[-1]["dead"] or stack[-1]["outer"])})
            elif word in ("elif", "else") and stack:
                stack[-1]["dead"] = stack[-1]["else_dead"]
            elif word == "endif" and stack:
                stack.pop()
            continue
        if stack and (stack[-1]["dead"] or stack[-1]["outer"]):
            dead.add(index)
    return dead


def blank_lines(text: str, lines: set[int]) -> str:
    if not lines:
        return text
    return "\n".join("" if index in lines else line for index, line in enumerate(text.split("\n")))


def split_arguments(text: str, start: int) -> tuple[list[str], int] | None:
    """The top-level arguments of the call whose `(` is at `start`, and the index after its `)`."""
    assert text[start] == "("
    depth, i, n = 0, start, len(text)
    begin = start + 1
    arguments: list[str] = []
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
            i = literal_end(text, i)
            continue
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                arguments.append(text[begin:i].strip())
                return arguments, i + 1
        elif c == "," and depth == 1:
            arguments.append(text[begin:i].strip())
            begin = i + 1
        elif c == ";" and depth == 1:
            return None           # a declaration that was not a call after all
        i += 1
    return None


def branch_variants(lines: list[str]) -> list[str]:
    """Every text these lines can preprocess to: one per combination of the conditional branches among them
    (`"0",` under #ifdef and `"1",` under its #else inside one argument list). `#if 0` and the #else of
    `#if 1` never compile and give no variant."""
    variants = [""]
    i = 0
    while i < len(lines):
        directive = DIRECTIVE_RE.match(lines[i])
        if directive is None:
            variants = [variant + lines[i] + "\n" for variant in variants]
            i += 1
            continue
        if directive.group(1) not in CONDITIONAL_OPENERS:
            i += 1                  # #define, #pragma, a stray #endif: no text of its own
            continue
        condition = directive.group(2).strip() if directive.group(1) == "if" else ""
        branches: list[list[str]] = [[]]
        depth, j = 1, i + 1
        while j < len(lines):
            inner = DIRECTIVE_RE.match(lines[j])
            word = inner.group(1) if inner else ""
            if word in CONDITIONAL_OPENERS:
                depth += 1
            elif word == "endif":
                depth -= 1
                if depth == 0:
                    break
            elif word in ("else", "elif") and depth == 1:
                branches.append([])
                j += 1
                continue
            branches[-1].append(lines[j])
            j += 1
        if condition == "0":
            branches = branches[1:] or [[]]
        elif condition == "1":
            branches = branches[:1]
        elif len(branches) == 1:
            branches.append([])     # no #else: the block is there or it is not
        alternatives = [text for branch in branches for text in branch_variants(branch)]
        variants = [variant + text for variant in variants for text in alternatives][:MAX_BRANCH_VARIANTS]
        i = j + 1
    return variants


def call_variants(text: str, start: int) -> list[list[str]]:
    """The argument lists of the call whose `(` is at `start`: one, or one per preprocessor branch inside it."""
    parsed = split_arguments(text, start)
    if parsed is None:
        return []
    arguments, end = parsed
    inner = text[start + 1:end - 1]
    if "#" not in inner or not any(DIRECTIVE_RE.match(line) for line in inner.split("\n")):
        return [arguments]
    found: list[list[str]] = []
    for variant in branch_variants(inner.split("\n")):
        split = split_arguments("(" + variant + ")", 0)
        if split is not None and split[0] not in found:
            found.append(split[0])
    return found


def string_literal_value(expression: str) -> str | None:
    """The value of an expression made only of adjacent string literals ("a" "b"), else None."""
    i, n = 0, len(expression)
    parts: list[str] = []
    while i < n:
        c = expression[i]
        if c.isspace():
            i += 1
            continue
        if c != '"':
            return None
        end = literal_end(expression, i)
        if end <= i + 1 or expression[end - 1] != '"':
            return None
        parts.append(unescape(expression[i + 1:end - 1]))
        i = end
    return "".join(parts) if parts else None


def unescape(body: str) -> str:
    out: list[str] = []
    i, n = 0, len(body)
    while i < n:
        c = body[i]
        if c == "\\" and i + 1 < n:
            nxt = body[i + 1]
            if nxt == "\n":               # a line continuation inside a literal
                i += 2
                continue
            out.append(SIMPLE_ESCAPES.get(nxt, "\\" + nxt))
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def normalise_expression(expression: str) -> str:
    return " ".join(expression.split())


def default_value(expression: str, defines: dict[str, set[str]]) -> Any:
    """A literal default as its string; anything else as {"expr": text}. When the text is the name of a macro or
    a `const char *` constant and every definition of that name in the scanned tree is a literal, the entry also
    carries them: {"value": ...} for one, {"values": [...]} when preprocessor branches give several."""
    literal = string_literal_value(expression)
    if literal is not None:
        return literal
    text = normalise_expression(expression)
    entry: dict[str, Any] = {"expr": text}
    resolved: list[str] = []
    for body in sorted(defines.get(text, set())):
        value = string_literal_value(body)
        if value is None and NUMBER_RE.fullmatch(body):
            value = body
        if value is None:
            return entry
        if value not in resolved:
            resolved.append(value)
    if len(resolved) == 1:
        entry["value"] = resolved[0]
    elif resolved:
        entry["values"] = sorted(resolved)
    return entry


def source_files(repository: Path) -> list[Path]:
    src = repository / "src"
    if not src.is_dir():
        raise SystemExit(f"{repository} has no src directory")
    files = []
    for path in src.rglob("*"):
        if path.suffix.lower() not in SOURCE_SUFFIXES or not path.is_file():
            continue
        relative = path.relative_to(repository).as_posix()
        if any(relative.startswith(skipped + "/") for skipped in SKIPPED_DIRECTORIES):
            continue
        files.append(path)
    return sorted(files, key=lambda p: p.relative_to(repository).as_posix())


def read_source(path: Path) -> tuple[str, str]:
    """A source file as (text without comments or dead branches, the same with literals blanked). Blanked lines
    are emptied in both, so line numbers survive but offsets are shared only between the two copies."""
    # The inherited id/Raven sources are 8-bit; latin-1 reads any byte and never fails.
    source, code = blank_comments(path.read_text(encoding="latin-1").replace("\r\n", "\n"))
    dead = disabled_lines(code)
    return blank_lines(source, dead), blank_lines(code, dead)


def scan(repository: Path) -> dict[str, dict[str, Any]]:
    """Every cvar definition under src/: name -> {"defaults": [variant...], "files": [relative paths]}."""
    texts = {path.relative_to(repository).as_posix(): read_source(path) for path in source_files(repository)}
    defines: dict[str, set[str]] = {}
    for source, _ in texts.values():
        for pattern in (DEFINE_RE, CONSTANT_RE):
            for match in pattern.finditer(source):
                defines.setdefault(match.group(1), set()).add(match.group(2).strip())
    found: dict[str, dict[str, Any]] = {}
    for relative, (source, code) in texts.items():
        # Definitions are found in the copy whose literals are blank, so text inside a string never matches,
        # and their arguments are read at the same offsets of the copy that still has them.
        for match in DEFINITION_RE.finditer(code):
            for arguments in call_variants(source, match.end() - 1):
                if len(arguments) < 3:
                    continue
                name = string_literal_value(arguments[0])
                if name is None or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
                    continue
                if match.group(1) == "idModeCVar":
                    if len(arguments) < 5:
                        continue
                    default: Any = {"sp": default_value(arguments[1], defines),
                                    "mp": default_value(arguments[3], defines)}
                else:
                    default = default_value(arguments[1], defines)
                entry = found.setdefault(name, {"defaults": [], "files": []})
                if default not in entry["defaults"]:
                    entry["defaults"].append(default)
                if relative not in entry["files"]:
                    entry["files"].append(relative)
    for entry in found.values():
        entry["defaults"].sort(key=lambda value: json.dumps(value, sort_keys=True))
        entry["files"].sort()
    return found


def preset_targets(repository: Path) -> set[str]:
    table = repository / PRESET_TABLE
    if not table.is_file():
        return set()
    text, _ = blank_comments(table.read_text(encoding="latin-1"))
    return set(re.findall(r'"([A-Za-z]+_[A-Za-z0-9_]+)"', text))


def in_scope(name: str, files: list[str], targets: set[str]) -> bool:
    if any(path.startswith(directory + "/") for path in files for directory in SCOPE_DIRECTORIES):
        return True
    if name in targets:
        return True
    return SCOPE_NAME_RE.match(name) is not None


def scoped_defaults(repository: Path) -> tuple[dict[str, Any], dict[str, list[str]]]:
    """The in-scope cvars of a tree: name -> default (one variant) or {"variants": [...]}, and name -> files."""
    targets = preset_targets(repository)
    defaults: dict[str, Any] = {}
    files: dict[str, list[str]] = {}
    for name, entry in scan(repository).items():
        if not in_scope(name, entry["files"], targets):
            continue
        variants = entry["defaults"]
        defaults[name] = variants[0] if len(variants) == 1 else {"variants": variants}
        files[name] = entry["files"]
    return dict(sorted(defaults.items())), files


# ----------------------------------------------------------------------------
# Baseline
# ----------------------------------------------------------------------------

def show(value: Any) -> str:
    """A default as one cell of a table."""
    if isinstance(value, str):
        return json.dumps(value, ensure_ascii=True)
    if value is None:
        return "-"
    if "variants" in value:
        return " | ".join(show(v) for v in value["variants"])
    if "sp" in value:
        return f"sp {show(value['sp'])}, mp {show(value['mp'])}"
    if "value" in value:
        return f"{value['expr']} = {json.dumps(value['value'], ensure_ascii=True)}"
    if "values" in value:
        return f"{value['expr']} = " + " | ".join(json.dumps(v, ensure_ascii=True) for v in value["values"])
    return f"{value['expr']} (expression)"


def load_baseline(path: Path) -> dict[str, Any]:
    if not path.is_file():
        raise SystemExit(f"{path} does not exist; create it with --update")
    doc = json.loads(path.read_text(encoding="utf-8"))
    if doc.get("schema") != SCHEMA:
        raise SystemExit(f"{path}: schema {doc.get('schema')!r}, expected {SCHEMA}")
    return doc


def write_baseline(path: Path, doc: dict[str, Any]) -> None:
    ordered = {
        "schema": SCHEMA,
        "about": "Defaults of the cvars with a performance cost, read from the sources by "
                 "tools/tests/performance_cvar_defaults.py (FPS-09). Do not edit by hand: --update accepts the tree's "
                 "defaults and lists each changed one under `pending` until a release note names it; --release clears "
                 "`pending`.",
        "released_through": doc.get("released_through", ""),
        "pending": sorted(doc.get("pending", []), key=lambda item: (item["name"], json.dumps(item, sort_keys=True))),
        "cvars": dict(sorted(doc.get("cvars", {}).items())),
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(json.dumps(ordered, indent=1, ensure_ascii=True) + "\n")


def compare(baseline: dict[str, Any], current: dict[str, Any]) -> dict[str, list[tuple[str, Any, Any]]]:
    recorded = baseline.get("cvars", {})
    return {
        "changed": [(name, recorded[name], current[name]) for name in sorted(current)
                    if name in recorded and recorded[name] != current[name]],
        "added": [(name, None, current[name]) for name in sorted(current) if name not in recorded],
        "removed": [(name, recorded[name], None) for name in sorted(recorded) if name not in current],
    }


def unreleased_notes(text: str, released_through: str) -> str:
    """The entries of the release record dated after `released_through` (ISO date). Without a date, or in a record
    that has no dated `## Title, 28 November 2026` headings, the whole text."""
    headings = list(DATED_HEADING_RE.finditer(text))
    if not released_through or not headings:
        return text
    boundary = dt.date.fromisoformat(released_through)
    sections = list(re.finditer(r"^## .*$", text, re.MULTILINE))
    kept: list[str] = []
    for index, section in enumerate(sections):
        dated = DATED_HEADING_RE.match(text, section.start())
        if dated is None or dated.start() != section.start():
            continue
        day = dt.date(int(dated.group(3)), MONTHS[dated.group(2)], int(dated.group(1)))
        if day > boundary:
            end = sections[index + 1].start() if index + 1 < len(sections) else len(text)
            kept.append(text[section.start():end])
    return "\n".join(kept)


def unnoted(pending: list[dict[str, Any]], notes: str) -> list[dict[str, Any]]:
    return [item for item in pending
            if re.search(r"(?<![A-Za-z0-9_])" + re.escape(item["name"]) + r"(?![A-Za-z0-9_])", notes) is None]


def table(rows: list[tuple[str, ...]], header: tuple[str, ...]) -> str:
    widths = [max(len(row[i]) for row in [header, *rows]) for i in range(len(header))]
    lines = ["  ".join(cell.ljust(width) for cell, width in zip(row, widths)).rstrip() for row in [header, *rows]]
    lines.insert(1, "  ".join("-" * width for width in widths))
    return "\n".join(lines)


def run_check(repository: Path, baseline_path: Path, notes_path: Path) -> int:
    baseline = load_baseline(baseline_path)
    current, files = scoped_defaults(repository)
    diff = compare(baseline, current)
    rows: list[tuple[str, ...]] = []
    for kind in ("changed", "added", "removed"):
        for name, old, new in diff[kind]:
            rows.append((kind, name, show(old), show(new), ", ".join(files.get(name, [])) or "-"))
    notes = unreleased_notes(notes_path.read_text(encoding="utf-8"), baseline.get("released_through", "")) \
        if notes_path.is_file() else ""
    waiting = unnoted(baseline.get("pending", []), notes)
    failed = bool(rows or waiting)
    if rows:
        print(f"performance_cvar_defaults: the tree differs from {BASELINE}\n")
        print(table(rows, ("what", "cvar", "baseline", "tree", "defined in")))
        print("\nA changed default with a performance cost needs a release note. Measure it "
              "(performance_suite.py, docs/dev/performance-report.md section 9), write the note in "
              f"{RELEASE_NOTES} naming the cvar, then accept the defaults with\n"
              "    python tools/tests/performance_cvar_defaults.py --update\n"
              "A new or removed cvar needs only --update.")
    if waiting:
        if rows:
            print()
        since = baseline.get("released_through") or "the start of the record"
        print(f"performance_cvar_defaults: changed defaults without a release note (no entry of {RELEASE_NOTES} dated "
              f"after {since} names the cvar)\n")
        print(table([(item["name"], show(item["old"]), show(item["new"])) for item in waiting], ("cvar", "was", "now")))
    if not failed:
        pending = len(baseline.get("pending", []))
        print(f"performance_cvar_defaults: ok ({len(current)} cvars, {pending} changed default(s) noted for the next release)")
    return 1 if failed else 0


def run_update(repository: Path, baseline_path: Path) -> int:
    current, _ = scoped_defaults(repository)
    if baseline_path.is_file():
        baseline = load_baseline(baseline_path)
    else:
        baseline = {"schema": SCHEMA, "released_through": "", "pending": [], "cvars": {}}
    diff = compare(baseline, current)
    pending = list(baseline.get("pending", []))
    for name, old, new in diff["changed"]:
        # One entry per cvar: a second change before the release keeps the oldest `old`, and a default that returns
        # to it needs no note after all.
        earlier = next((item for item in pending if item["name"] == name), None)
        if earlier is None:
            pending.append({"name": name, "old": old, "new": new})
        elif earlier["old"] == new:
            pending.remove(earlier)
        else:
            earlier["new"] = new
    pending = [item for item in pending if item["name"] in current]
    baseline["pending"] = pending
    baseline["cvars"] = current
    write_baseline(baseline_path, baseline)
    print(f"performance_cvar_defaults: wrote {baseline_path} ({len(current)} cvars; {len(diff['changed'])} changed, "
          f"{len(diff['added'])} added, {len(diff['removed'])} removed; {len(pending)} pending)")
    for item in pending:
        print(f"  pending: {item['name']}  {show(item['old'])} -> {show(item['new'])}")
    return 0


def run_release(baseline_path: Path, date: str) -> int:
    baseline = load_baseline(baseline_path)
    day = dt.date.fromisoformat(date) if date else dt.date.today()
    cleared = len(baseline.get("pending", []))
    baseline["pending"] = []
    baseline["released_through"] = day.isoformat()
    write_baseline(baseline_path, baseline)
    print(f"performance_cvar_defaults: cleared {cleared} pending entr{'y' if cleared == 1 else 'ies'}; "
          f"release notes dated after {day.isoformat()} count from now")
    return 0


# ----------------------------------------------------------------------------
# Self-test
# ----------------------------------------------------------------------------

SELF_TEST_SOURCES = {
    "src/renderer/RenderSystem_init.cpp": r'''
#define DEFAULT_SIZE "1024"
#define DEFAULT_TAPS 9
#define AMBIGUOUS "1"
#define COMPUTED va( "%d", 3 )
#ifdef _WIN32
static const char *PLATFORM_DEFAULT = "1";
#else
static const char *PLATFORM_DEFAULT = "0";
#endif
idCVar r_plain( "r_plain", "1", CVAR_RENDERER | CVAR_BOOL, "plain" );
idCVar r_multiLine(
	"r_multiLine",			// the name
	"0.5" /* half */,
	CVAR_RENDERER | CVAR_FLOAT,
	"spans, lines (with a comma, and a paren) in its \"help\"",
	0.0f, 1.0f, idCmdSystem::ArgCompletion_Integer<0,1> );
idCVar r_joined( "r_joined", "ab" "cd"
	"ef", CVAR_RENDERER, "adjacent literals" );
idCVar r_macro( "r_macro", DEFAULT_SIZE, CVAR_RENDERER | CVAR_INTEGER, "macro default" );
idCVar r_number( "r_number", DEFAULT_TAPS, CVAR_RENDERER, "numeric macro" );
idCVar r_expression( "r_expression", va( "%d", 4 * 2 ), CVAR_RENDERER, "an expression" );
idCVar r_ambiguous( "r_ambiguous", AMBIGUOUS, CVAR_RENDERER, "a macro defined twice" );
idCVar r_computed( "r_computed", COMPUTED, CVAR_RENDERER, "a macro that is not a literal" );
idCVar r_constant( "r_constant", PLATFORM_DEFAULT, CVAR_RENDERER, "a constant chosen per platform" );
idCVar r_branched(
	"r_branched",
#ifdef ID_DEDICATED
	"0",
#else
	"1",
#endif
	CVAR_RENDERER | CVAR_BOOL,
	"a default chosen by the preprocessor inside the argument list"
);
idCVar r_optional( "r_optional", "8", CVAR_RENDERER,
#if 0
	"never compiled", 0, 1,
#endif
#ifdef _DEBUG
	"debug help"
#else
	"help"
#endif
);
idCVar r_escaped( "r_escaped", "a\"b\\c", CVAR_RENDERER, "escapes" );
idCVar r_empty( "r_empty", "", CVAR_RENDERER, "empty default" );
// idCVar r_commented( "r_commented", "1", CVAR_RENDERER, "in a line comment" );
/* idCVar r_blockCommented( "r_blockCommented", "1", CVAR_RENDERER, "in a block comment" ); */
#if 0
idCVar r_disabled( "r_disabled", "1", CVAR_RENDERER, "compiled out" );
#else
idCVar r_enabled( "r_enabled", "2", CVAR_RENDERER, "the live branch of an #if 0" );
#endif
#ifdef _WIN32
idCVar r_platform( "r_platform", "1", CVAR_RENDERER, "windows" );
#else
idCVar r_platform( "r_platform", "0", CVAR_RENDERER, "elsewhere" );
#endif
	static idCVar r_local( "r_local", "3", CVAR_RENDERER, "function static" );
idCVar idRenderThing::r_member( "r_member", "4", CVAR_RENDERER, "static member" );
extern idCVar r_declared;
idCVar *FindThing( const char *name );
void Use( void ) { idCVar copy( other ); const char *s = "idCVar r_inString( \"r_inString\", \"1\", 0, \"\" );"; }
''',
    "src/renderer/Other.cpp": r'''
#define AMBIGUOUS "2"
idCVar r_plain( "r_plain", "1", CVAR_RENDERER | CVAR_BOOL, "the same default declared again" );
''',
    "src/framework/Common.cpp": r'''
idCVar com_maxfps( "com_maxfps", "250", CVAR_SYSTEM | CVAR_ARCHIVE, "frame cap" );
idCVar com_allowConsole( "com_allowConsole", "0", CVAR_SYSTEM, "not a performance cvar" );
idCVar g_fov( "g_fov", "90", CVAR_GAME, "not in scope" );
''',
    "src/framework/PerformancePreset.cpp": r'''
static const char *targets[] = { "com_maxfps", "g_presetOwned" };
''',
    "src/game/gamesys/SysCvar.cpp": r'''
idModeCVar pm_mode( "pm_mode", "0", CVAR_GAME, "1", CVAR_GAME | CVAR_ARCHIVE, "differs per mode, not in scope" );
idModeCVar g_presentationThing( "g_presentationThing", "0", CVAR_GAME, "1", CVAR_GAME, "differs per mode" );
idCVar g_presetOwned( "g_presetOwned", "7", CVAR_GAME, "a preset target outside the scoped directories" );
''',
    "src/external/vendor/vendor.cpp": r'''
idCVar r_vendored( "r_vendored", "1", 0, "vendored code is not scanned" );
''',
}

SELF_TEST_EXPECTED = {
    "com_maxfps": "250",
    "g_presentationThing": {"sp": "0", "mp": "1"},
    "g_presetOwned": "7",
    "r_ambiguous": {"expr": "AMBIGUOUS", "values": ["1", "2"]},
    "r_branched": {"variants": ["0", "1"]},
    "r_computed": {"expr": "COMPUTED"},
    "r_constant": {"expr": "PLATFORM_DEFAULT", "values": ["0", "1"]},
    "r_empty": "",
    "r_enabled": "2",
    "r_escaped": 'a"b\\c',
    "r_expression": {"expr": 'va( "%d", 4 * 2 )'},
    "r_joined": "abcdef",
    "r_local": "3",
    "r_macro": {"expr": "DEFAULT_SIZE", "value": "1024"},
    "r_member": "4",
    "r_multiLine": "0.5",
    "r_number": {"expr": "DEFAULT_TAPS", "value": "9"},
    "r_optional": "8",
    "r_plain": "1",
    "r_platform": {"variants": ["0", "1"]},
}

SELF_TEST_NOTES = """# record

## A default changed, 2 March 2031

- `com_maxfps` now defaults to 300.

## Older entry, 1 January 2031

- `r_plain` was mentioned before the release.
"""


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def write_tree(root: Path, sources: dict[str, str]) -> None:
    for relative, text in sources.items():
        target = root / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="latin-1", newline="\n")


def quiet(function, *args) -> int:
    """Runs one of the commands with its report discarded."""
    import contextlib
    import io
    with contextlib.redirect_stdout(io.StringIO()):
        return function(*args)


def self_test() -> int:
    scratch = ROOT / ".tmp"
    scratch.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="performance-cvar-defaults-", dir=scratch) as directory:
        root = Path(directory)
        write_tree(root, SELF_TEST_SOURCES)
        baseline = root / BASELINE
        notes = root / RELEASE_NOTES
        notes.parent.mkdir(parents=True, exist_ok=True)
        notes.write_text(SELF_TEST_NOTES, encoding="utf-8")

        current, files = scoped_defaults(root)
        expect(current == SELF_TEST_EXPECTED,
               "parser: " + json.dumps({k: [current.get(k), SELF_TEST_EXPECTED.get(k)]
                                        for k in sorted(set(current) | set(SELF_TEST_EXPECTED))
                                        if current.get(k) != SELF_TEST_EXPECTED.get(k)}))
        expect(list(current) == sorted(current), "the scan is sorted by name")
        expect(files["r_plain"] == ["src/renderer/Other.cpp", "src/renderer/RenderSystem_init.cpp"],
               "a cvar declared twice with one default is one entry naming both files")

        # A first --update creates the baseline; it is byte-stable and LF-only, and the check then passes.
        expect(quiet(run_update, root, baseline) == 0, "--update creates the baseline")
        first = baseline.read_bytes()
        expect(b"\r" not in first and first.endswith(b"}\n"), "the baseline is LF text with a final newline")
        expect(quiet(run_update, root, baseline) == 0 and baseline.read_bytes() == first, "--update is idempotent")
        expect(json.loads(first)["pending"] == [], "a new baseline has nothing pending")
        expect(quiet(run_check, root, baseline, notes) == 0, "the tree matches its own baseline")

        def edit(relative: str, old: str, new: str) -> None:
            target = root / relative
            text = target.read_text(encoding="latin-1")
            expect(old in text, f"self-test fixture lost {old!r}")
            target.write_text(text.replace(old, new), encoding="latin-1", newline="\n")

        # A changed default fails until --update, and then until a release note names it.
        edit("src/renderer/RenderSystem_init.cpp", '"r_plain", "1", CVAR_RENDERER | CVAR_BOOL, "plain"',
             '"r_plain", "0", CVAR_RENDERER | CVAR_BOOL, "plain"')
        expect(quiet(run_check, root, baseline, notes) == 1, "a changed default fails the check")
        edit("src/renderer/Other.cpp", '"r_plain", "1"', '"r_plain", "0"')
        expect(quiet(run_update, root, baseline) == 0, "--update accepts the change")
        expect(json.loads(baseline.read_text(encoding="utf-8"))["pending"] == [{"name": "r_plain", "old": "1", "new": "0"}],
               "--update lists the changed default as pending")
        expect(quiet(run_check, root, baseline, notes) == 0,
               "without a release boundary any mention in the record satisfies a pending default")
        expect(quiet(run_release, baseline, "2031-02-01") == 0, "--release")
        expect(json.loads(baseline.read_text(encoding="utf-8"))["pending"] == [], "--release clears pending")

        # After the release, only entries dated later count as the candidate's notes.
        edit("src/renderer/RenderSystem_init.cpp", '"r_plain", "0", CVAR_RENDERER | CVAR_BOOL, "plain"',
             '"r_plain", "1", CVAR_RENDERER | CVAR_BOOL, "plain"')
        edit("src/renderer/Other.cpp", '"r_plain", "0"', '"r_plain", "1"')
        edit("src/framework/Common.cpp", '"com_maxfps", "250"', '"com_maxfps", "300"')
        expect(quiet(run_update, root, baseline) == 0, "--update accepts two changes")
        pending = json.loads(baseline.read_text(encoding="utf-8"))["pending"]
        expect([item["name"] for item in pending] == ["com_maxfps", "r_plain"], "pending is sorted by name")
        expect(quiet(run_check, root, baseline, notes) == 1,
               "r_plain is named only in an entry older than the release, so it still needs a note")
        waiting = unnoted(pending, unreleased_notes(SELF_TEST_NOTES, "2031-02-01"))
        expect([item["name"] for item in waiting] == ["r_plain"], "com_maxfps is noted, r_plain is not")
        expect(unnoted([{"name": "r_pla"}], "`r_plain`") == [{"name": "r_pla"}], "a note must name the whole cvar")

        # A default that goes back to what the last release shipped needs no note.
        edit("src/renderer/RenderSystem_init.cpp", '"r_plain", "1", CVAR_RENDERER | CVAR_BOOL, "plain"',
             '"r_plain", "0", CVAR_RENDERER | CVAR_BOOL, "plain"')
        edit("src/renderer/Other.cpp", '"r_plain", "1"', '"r_plain", "0"')
        expect(quiet(run_update, root, baseline) == 0, "--update accepts the revert")
        pending = json.loads(baseline.read_text(encoding="utf-8"))["pending"]
        expect([item["name"] for item in pending] == ["com_maxfps"], "a reverted default leaves pending")
        expect(quiet(run_check, root, baseline, notes) == 0, "the remaining pending default is noted")

        # A new cvar and a removed one each fail the check and need --update, but no release note.
        edit("src/framework/Common.cpp", 'idCVar g_fov(', 'idCVar r_added( "r_added", "5", 0, "new" );\nidCVar g_fov(')
        expect(quiet(run_check, root, baseline, notes) == 1, "an in-scope cvar missing from the baseline fails")
        edit("src/renderer/RenderSystem_init.cpp", 'idCVar r_empty( "r_empty", "", CVAR_RENDERER, "empty default" );', "")
        diff = compare(load_baseline(baseline), scoped_defaults(root)[0])
        expect([name for name, _, _ in diff["added"]] == ["r_added"] and [name for name, _, _ in diff["removed"]] == ["r_empty"]
               and diff["changed"] == [], "added and removed are reported apart from changed")
        expect(quiet(run_update, root, baseline) == 0, "--update accepts an added and a removed cvar")
        expect([item["name"] for item in json.loads(baseline.read_text(encoding="utf-8"))["pending"]] == ["com_maxfps"],
               "an added or removed cvar is not pending")
        expect(quiet(run_check, root, baseline, notes) == 0, "the check passes again")

        # Only one variant of a multiply defined cvar changing is still a change.
        edit("src/renderer/RenderSystem_init.cpp", '"r_platform", "0"', '"r_platform", "2"')
        diff = compare(load_baseline(baseline), scoped_defaults(root)[0])
        expect(diff["changed"] == [("r_platform", {"variants": ["0", "1"]}, {"variants": ["1", "2"]})],
               "one changed variant is a changed default")
    print(f"performance_cvar_defaults: self-test ok ({len(SELF_TEST_EXPECTED)} parsed definitions)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--repository", type=Path, default=ROOT, help="source tree to scan (default: this checkout)")
    parser.add_argument("--baseline", type=Path, default=None, help=f"baseline file (default: {BASELINE} of this checkout)")
    parser.add_argument("--release-notes", type=Path, default=None,
                        help=f"candidate release notes (default: {RELEASE_NOTES} of this checkout)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--update", action="store_true", help="rewrite the baseline from the tree; changed defaults become pending")
    mode.add_argument("--release", action="store_true", help="a release was cut: clear pending and move the release boundary")
    mode.add_argument("--list", action="store_true", help="print the in-scope cvars of the tree and where each is defined")
    mode.add_argument("--self-test", action="store_true", help="exercise the parser and the baseline rules on synthetic sources")
    parser.add_argument("--date", default="", help="with --release: the release date, YYYY-MM-DD (default: today)")
    args = parser.parse_args(argv)
    repository = args.repository.resolve()
    baseline = args.baseline.resolve() if args.baseline else ROOT / BASELINE
    notes = args.release_notes.resolve() if args.release_notes else ROOT / RELEASE_NOTES
    if args.self_test:
        return self_test()
    if args.update:
        return run_update(repository, baseline)
    if args.release:
        return run_release(baseline, args.date)
    if args.list:
        current, files = scoped_defaults(repository)
        print(table([(name, show(value), ", ".join(files[name])) for name, value in current.items()],
                    ("cvar", "default", "defined in")))
        return 0
    return run_check(repository, baseline, notes)


if __name__ == "__main__":
    sys.exit(main())
