#!/usr/bin/env python3
"""Generate packaged HTML documentation for openQ4 releases."""

from __future__ import annotations

import argparse
import html
import os
import re
import shutil
import sys
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Any
from urllib.parse import urlsplit


ROOT_DOCS = (
    Path("README.md"),
    Path("BUILDING.md"),
    Path("TECHNICAL.md"),
    Path("LICENSING.md"),
)
COMMUNITY_DOCS = (
    Path(".github") / "CONTRIBUTING.md",
    Path(".github") / "CODE_OF_CONDUCT.md",
)
SAFE_LINK_SCHEMES = {
    "http",
    "https",
    "mailto",
}
REPOSITORY_BLOB_BASE = "https://github.com/themuffinator/openQ4/blob/main/"
REPOSITORY_TREE_BASE = "https://github.com/themuffinator/openQ4/tree/main/"
DEVELOPMENT_ROADMAP = Path("docs/dev/roadmap.md")


SITE_CSS = r"""
:root {
  --bg: #091019;
  --panel: rgba(15, 22, 33, 0.9);
  --panel-strong: rgba(18, 27, 39, 0.97);
  --border: rgba(255, 139, 61, 0.2);
  --border-strong: rgba(255, 139, 61, 0.46);
  --text: #edf1f6;
  --muted: #a8b6c7;
  --accent: #ff8b3d;
  --accent-soft: #ffc08d;
  --link: #ffc08d;
  --code-bg: #0d131b;
  --code-border: rgba(255, 255, 255, 0.08);
  --shadow: 0 28px 70px rgba(0, 0, 0, 0.34);
  --radius: 18px;
  --radius-sm: 13px;
}

* {
  box-sizing: border-box;
}

html {
  scroll-behavior: smooth;
}

body {
  margin: 0;
  color: var(--text);
  font-family: "Bahnschrift", "Trebuchet MS", "Segoe UI", sans-serif;
  line-height: 1.7;
  background:
    radial-gradient(circle at top, rgba(255, 139, 61, 0.14), transparent 30%),
    radial-gradient(circle at 84% 14%, rgba(61, 133, 255, 0.12), transparent 18%),
    linear-gradient(180deg, #091019 0%, #090d14 44%, #0b1017 100%);
  min-height: 100vh;
}

body::before {
  content: "";
  position: fixed;
  inset: 0;
  pointer-events: none;
  background: linear-gradient(rgba(255, 255, 255, 0.012), rgba(255, 255, 255, 0.012)) 0 0 / 100% 3px;
  opacity: 0.18;
}

a {
  color: var(--link);
  text-decoration: none;
}

a:hover {
  text-decoration: underline;
}

img {
  max-width: 100%;
}

code,
pre,
kbd,
samp {
  font-family: "Cascadia Code", Consolas, monospace;
}

.shell {
  width: min(1400px, calc(100% - 28px));
  margin: 24px auto 48px;
}

.topbar,
.sidebar,
.article,
.toc,
.hero,
.catalog,
.footer {
  border: 1px solid var(--border);
  border-radius: var(--radius);
  background: var(--panel);
  box-shadow: var(--shadow);
  backdrop-filter: blur(10px);
}

.topbar {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 18px;
  padding: 18px 22px;
  margin-bottom: 20px;
  background:
    linear-gradient(145deg, rgba(255, 139, 61, 0.1), rgba(15, 22, 33, 0.96) 42%, rgba(15, 22, 33, 0.95)),
    var(--panel);
}

.brand {
  display: grid;
  gap: 4px;
}

.brand a {
  color: var(--text);
}

.eyebrow {
  display: inline-block;
  letter-spacing: 0.16em;
  text-transform: uppercase;
  font-size: 0.72rem;
  color: var(--accent-soft);
}

.brand-title {
  font-size: clamp(1.45rem, 3vw, 2rem);
  font-weight: 700;
  letter-spacing: 0.03em;
}

.brand-subtitle {
  color: var(--muted);
  font-size: 0.95rem;
}

.action-row,
.hero-actions,
.hero-meta,
.article-meta {
  display: flex;
  flex-wrap: wrap;
  gap: 10px;
}

.button,
.chip {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  border-radius: 999px;
  padding: 10px 15px;
  border: 1px solid rgba(255, 255, 255, 0.08);
  background: rgba(255, 255, 255, 0.03);
  color: var(--text);
}

.button:hover {
  text-decoration: none;
  border-color: var(--border-strong);
  background: rgba(255, 139, 61, 0.12);
}

.button.primary {
  background: linear-gradient(180deg, #ff9a54, #d46522);
  color: #111822;
  border-color: rgba(255, 139, 61, 0.5);
  font-weight: 700;
}

.chip {
  color: var(--muted);
  padding: 8px 12px;
}

.layout {
  display: grid;
  grid-template-columns: 270px minmax(0, 1fr) 240px;
  gap: 18px;
}

.sidebar,
.toc {
  position: sticky;
  top: 20px;
  align-self: start;
  padding: 18px;
}

.sidebar h2,
.toc h2 {
  margin: 0 0 14px;
  font-size: 0.96rem;
  letter-spacing: 0.08em;
  text-transform: uppercase;
  color: var(--accent-soft);
}

.nav-group + .nav-group {
  margin-top: 18px;
}

.nav-group h3 {
  margin: 0 0 10px;
  color: var(--muted);
  font-size: 0.8rem;
  letter-spacing: 0.08em;
  text-transform: uppercase;
}

.nav-links,
.toc-links {
  list-style: none;
  margin: 0;
  padding: 0;
  display: grid;
  gap: 6px;
}

.nav-links a,
.toc-links a {
  display: block;
  padding: 9px 11px;
  border-radius: 12px;
  color: var(--muted);
  border: 1px solid transparent;
}

.nav-links a:hover,
.toc-links a:hover {
  text-decoration: none;
  color: var(--text);
  border-color: rgba(255, 255, 255, 0.07);
  background: rgba(255, 255, 255, 0.03);
}

.nav-links a.active,
.toc-links a.active {
  color: var(--text);
  background: rgba(255, 139, 61, 0.12);
  border-color: rgba(255, 139, 61, 0.35);
}

.toc-links ul {
  list-style: none;
  margin: 6px 0 0 12px;
  padding: 0 0 0 10px;
  border-left: 1px solid rgba(255, 255, 255, 0.08);
}

.article,
.hero,
.catalog,
.footer {
  padding: 26px;
}

.hero {
  background:
    linear-gradient(140deg, rgba(255, 139, 61, 0.12), rgba(17, 24, 33, 0.94) 44%, rgba(17, 24, 33, 0.98)),
    var(--panel);
}

.hero-banner {
  width: 100%;
  display: block;
  border-radius: 14px;
  border: 1px solid rgba(255, 255, 255, 0.08);
  margin-bottom: 18px;
}

.hero h1,
.article-header h1 {
  margin: 0 0 12px;
  font-size: clamp(2rem, 4.2vw, 3.2rem);
  line-height: 1.08;
  letter-spacing: 0.02em;
}

.hero p,
.article-header p {
  margin: 0 0 14px;
}

.hero .lead,
.article-header .lead {
  max-width: 820px;
  color: var(--muted);
  font-size: 1.04rem;
}

.catalog {
  margin-top: 20px;
}

.catalog h2 {
  margin: 0 0 14px;
  color: var(--accent-soft);
  font-size: clamp(1.4rem, 2.5vw, 1.9rem);
}

.card-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 16px;
}

.card {
  border-radius: var(--radius-sm);
  border: 1px solid rgba(255, 255, 255, 0.08);
  background: var(--panel-strong);
  padding: 18px;
}

.card h3 {
  margin: 0 0 10px;
  font-size: 1.08rem;
}

.card p {
  margin: 0 0 10px;
  color: var(--muted);
}

.card ul {
  margin: 0;
  padding-left: 18px;
  color: var(--muted);
}

.card li + li {
  margin-top: 7px;
}

.article-header {
  padding-bottom: 18px;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
  margin-bottom: 20px;
}

.article-content {
  min-width: 0;
}

.article-content h1,
.article-content h2,
.article-content h3,
.article-content h4,
.article-content h5,
.article-content h6 {
  margin: 28px 0 12px;
  line-height: 1.2;
}

.article-content h2 {
  font-size: 1.7rem;
  color: var(--accent-soft);
}

.article-content h3 {
  font-size: 1.25rem;
}

.article-content h4 {
  font-size: 1.05rem;
}

.article-content p {
  margin: 0 0 16px;
}

.article-content ul,
.article-content ol {
  margin: 0 0 18px;
  padding-left: 24px;
}

.article-content li + li {
  margin-top: 8px;
}

.article-content hr {
  border: 0;
  height: 1px;
  margin: 26px 0;
  background: linear-gradient(90deg, transparent, rgba(255, 255, 255, 0.16), transparent);
}

.article-content blockquote,
.article-content .admonition {
  margin: 18px 0;
  padding: 16px 18px;
  border-radius: 14px;
  border-left: 4px solid var(--accent);
  background: rgba(255, 255, 255, 0.04);
}

.article-content .admonition-title {
  margin: 0 0 8px;
  font-weight: 700;
  color: var(--text);
}

.article-content .admonition.tip {
  border-left-color: #5ac98f;
}

.article-content .admonition.important {
  border-left-color: #6fb5ff;
}

.article-content .admonition.warning,
.article-content .admonition.caution {
  border-left-color: #ff6f61;
}

.article-content pre {
  margin: 16px 0;
  padding: 16px;
  overflow-x: auto;
  border-radius: 14px;
  border: 1px solid var(--code-border);
  background: var(--code-bg);
  color: #f6c59d;
  font-size: 0.9rem;
  line-height: 1.58;
}

.article-content code {
  padding: 0.14em 0.42em;
  border-radius: 8px;
  background: var(--code-bg);
  color: #f6c59d;
  font-size: 0.92em;
}

.article-content pre code {
  padding: 0;
  background: transparent;
}

.article-content table {
  width: 100%;
  border-collapse: collapse;
  margin: 18px 0;
  overflow: hidden;
  border-radius: 14px;
  border: 1px solid rgba(255, 255, 255, 0.08);
}

.article-content thead {
  background: rgba(255, 139, 61, 0.1);
}

.article-content th,
.article-content td {
  padding: 12px 14px;
  text-align: left;
  vertical-align: top;
  border-bottom: 1px solid rgba(255, 255, 255, 0.08);
}

.article-content tbody tr:nth-child(even) {
  background: rgba(255, 255, 255, 0.02);
}

.article-content details {
  margin: 18px 0;
  border-radius: 14px;
  border: 1px solid rgba(255, 255, 255, 0.08);
  background: rgba(255, 255, 255, 0.03);
  padding: 12px 16px;
}

.article-content summary {
  cursor: pointer;
  color: var(--text);
  font-weight: 700;
}

.article-content .task-box {
  display: inline-grid;
  place-items: center;
  width: 1.1rem;
  height: 1.1rem;
  margin-right: 0.45rem;
  border-radius: 4px;
  border: 1px solid rgba(255, 255, 255, 0.25);
  background: rgba(255, 255, 255, 0.04);
  color: transparent;
  font-size: 0.8rem;
  font-weight: 700;
}

.article-content .task-box.done {
  background: rgba(90, 201, 143, 0.14);
  border-color: rgba(90, 201, 143, 0.4);
  color: #7ee5a7;
}

.article-content img {
  display: block;
  border-radius: 14px;
  border: 1px solid rgba(255, 255, 255, 0.08);
  margin: 18px auto;
}

.article-content p[align="center"],
.article-content div[align="center"] {
  text-align: center;
}

.article-content sub {
  color: var(--muted);
}

.footer {
  margin-top: 20px;
  color: var(--muted);
  font-size: 0.92rem;
}

.footer p:last-child {
  margin-bottom: 0;
}

@media (max-width: 1180px) {
  .layout {
    grid-template-columns: 250px minmax(0, 1fr);
  }

  .toc {
    display: none;
  }
}

@media (max-width: 860px) {
  .shell {
    width: min(100% - 18px, 1400px);
    margin-top: 16px;
  }

  .topbar,
  .hero,
  .catalog,
  .sidebar,
  .article,
  .footer {
    padding: 18px;
  }

  .topbar {
    align-items: start;
    flex-direction: column;
  }

  .layout,
  .card-grid {
    grid-template-columns: 1fr;
  }

  .sidebar,
  .toc {
    position: static;
  }
}
"""


@dataclass(frozen=True)
class DocSpec:
    source_relative: Path
    output_relative: Path
    group: str
    title: str
    nav_title: str
    summary: str


@dataclass(frozen=True)
class GeneratedDocSite:
    output_root: Path
    index_path: Path
    page_count: int


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate packaged HTML documentation for an openQ4 release."
    )
    parser.add_argument("--source-root", default=".", help="openQ4 repository root.")
    parser.add_argument("--output-dir", required=True, help="Directory to populate with HTML docs.")
    parser.add_argument("--version", required=True, help="Release version string.")
    parser.add_argument("--platform", required=True, help="Target package platform.")
    parser.add_argument("--arch", required=True, help="Target package architecture.")
    return parser.parse_args(argv[1:])


def require_markdown_module() -> Any:
    try:
        import markdown as markdown_lib
    except ImportError as exc:
        raise RuntimeError(
            "Release HTML docs require the Python-Markdown package. "
            "Install it with: python -m pip install markdown"
        ) from exc
    return markdown_lib


def is_relative_to(path: Path, root: Path) -> bool:
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def validate_output_root(source_root: Path, output_root: Path) -> None:
    source_root = source_root.resolve()
    raw_output_root = output_root
    output_root = output_root.resolve()
    output_anchor = Path(output_root.anchor).resolve()

    if raw_output_root.is_symlink():
        raise RuntimeError(f"refusing to generate release docs into a symlinked output directory: {raw_output_root}")
    if output_root == output_anchor:
        raise RuntimeError(f"refusing to replace filesystem root while generating docs: {output_root}")
    if output_root == source_root or is_relative_to(source_root, output_root):
        raise RuntimeError(
            "refusing to generate release docs into the source root or one of its parent directories: "
            f"{output_root}"
        )
    if is_relative_to(output_root, source_root):
        relative = output_root.relative_to(source_root)
        first_part = relative.parts[0] if relative.parts else ""
        if first_part not in {".tmp", ".install"} and not first_part.startswith("builddir"):
            raise RuntimeError(
                "refusing to replace a source-controlled repository directory while generating docs: "
                f"{output_root}"
            )
    if output_root.exists() and not output_root.is_dir():
        raise RuntimeError(f"release docs output path exists but is not a directory: {output_root}")


def validate_source_root(source_root: Path) -> Path:
    if source_root.is_symlink():
        raise RuntimeError(f"release docs source root must not be a symlink: {source_root}")
    resolved = source_root.resolve()
    if not resolved.is_dir():
        raise RuntimeError(f"release docs source root not found: {resolved}")
    return resolved


def require_regular_doc_source(path: Path, relative: Path) -> None:
    if path.is_symlink():
        raise RuntimeError(f"refusing to package symlinked documentation source: {relative.as_posix()}")
    if not path.is_file():
        raise RuntimeError(f"documentation source is not a regular file: {relative.as_posix()}")


def collect_doc_sources(source_root: Path) -> list[Path]:
    docs: list[Path] = []
    seen: set[str] = set()

    for relative in (*ROOT_DOCS, *COMMUNITY_DOCS):
        candidate = source_root / relative
        if candidate.exists() or candidate.is_symlink():
            require_regular_doc_source(candidate, relative)
            docs.append(relative)
            seen.add(relative.as_posix().lower())

    for base in (Path("docs/user"), Path("docs/dev")):
        base_path = source_root / base
        if not base_path.is_dir():
            continue
        for path in sorted(base_path.rglob("*")):
            relative = path.relative_to(source_root)
            if path.is_symlink():
                raise RuntimeError(f"refusing to package symlinked documentation source: {relative.as_posix()}")
            if path.suffix.lower() != ".md":
                continue
            if not path.is_file():
                continue
            key = relative.as_posix().lower()
            if key in seen:
                continue
            docs.append(relative)
            seen.add(key)

    return docs


def classify_group(relative: Path) -> str:
    if relative.parent == Path("."):
        return "Project"
    if relative.parts[0] == ".github":
        return "Project"
    if len(relative.parts) >= 2 and relative.parts[0] == "docs" and relative.parts[1] == "user":
        return "User Guides"
    if relative.parts[:3] == ("docs", "dev", "archive"):
        return "Planning Archive"
    if len(relative.parts) >= 3 and relative.parts[0] == "docs" and relative.parts[1] == "dev" and relative.parts[2] == "proposals":
        return "Research and Proposals"
    if len(relative.parts) >= 3 and relative.parts[0] == "docs" and relative.parts[1] == "dev" and relative.parts[2] == "legacy":
        return "Legacy Notes"
    return "Developer Guides"


def default_nav_title(relative: Path) -> str:
    if relative == DEVELOPMENT_ROADMAP:
        return "Development roadmap"
    if relative == Path("README.md"):
        return "Overview"
    if relative == Path("BUILDING.md"):
        return "Build Guide"
    if relative == Path("TECHNICAL.md"):
        return "Technical Reference"
    if relative == Path(".github") / "CONTRIBUTING.md":
        return "Contributing"
    if relative == Path(".github") / "CODE_OF_CONDUCT.md":
        return "Code of Conduct"

    stem = relative.stem.replace("-", " ").replace("_", " ").strip()
    if not stem:
        stem = relative.name
    return " ".join(part.capitalize() if part.islower() else part for part in stem.split())


def resolve_site_relative(source_relative: Path, target: str) -> str | None:
    """Resolve a relative link target against a document's site location.

    Returns the normalized root-relative posix path, or None when the target
    escapes the documentation root.
    """
    parts: list[str] = []
    combined = PurePosixPath(source_relative.parent.as_posix()) / target
    for part in combined.parts:
        if part == ".":
            continue
        if part == "..":
            if not parts:
                return None
            parts.pop()
        else:
            parts.append(part)
    return "/".join(parts)


def rewrite_markdown_links(
    text: str,
    *,
    source_relative: Path | None = None,
    rendered_sources: set[str] | None = None,
    output_root: Path | None = None,
) -> str:
    pattern = re.compile(r"(!?\[(?:[^\[\]]|!\[[^\]]*\]\([^)]+\))+\]\()([^)]+)(\))")

    def replace(match: re.Match[str]) -> str:
        prefix, target, suffix = match.groups()
        stripped_target = target.strip()
        if stripped_target.startswith("#"):
            return match.group(0)

        parsed = urlsplit(stripped_target)
        if parsed.scheme:
            scheme = parsed.scheme.lower()
            if scheme not in SAFE_LINK_SCHEMES:
                return prefix + "#" + suffix
            return match.group(0)

        hash_suffix = ""
        if "#" in stripped_target:
            base, fragment = stripped_target.split("#", 1)
            stripped_target = base
            hash_suffix = "#" + fragment

        if stripped_target.lower().endswith(".md"):
            if rendered_sources is not None and source_relative is not None:
                resolved = resolve_site_relative(source_relative, stripped_target)
                if resolved is None or resolved.lower() not in rendered_sources:
                    # The target exists in the repository but is not part of the
                    # generated site; keep the link alive by pointing at the
                    # repository copy instead of a dead local page.
                    repo_target = resolved if resolved is not None else stripped_target
                    return prefix + REPOSITORY_BLOB_BASE + repo_target + hash_suffix + suffix
            stripped_target = stripped_target[:-3] + ".html"

        elif stripped_target.endswith("/") and source_relative is not None:
            # Source directories are browsed in the repository, rather than
            # copied into player documentation with compiler inputs.
            resolved = resolve_site_relative(source_relative, stripped_target)
            if resolved is not None:
                return prefix + REPOSITORY_TREE_BASE + resolved + hash_suffix + suffix

        elif output_root is not None and source_relative is not None:
            # Repository source files linked from developer notes that are not
            # packaged into the offline HTML site point at the repository copy
            # instead of producing dead local links.
            resolved = resolve_site_relative(source_relative, stripped_target)
            if resolved is not None and not (output_root / resolved).exists():
                return prefix + REPOSITORY_BLOB_BASE + resolved + hash_suffix + suffix

        return prefix + stripped_target + hash_suffix + suffix

    return pattern.sub(replace, text)


def copy_docs_asset_tree(source_root: Path, destination_root: Path) -> None:
    if source_root.is_symlink():
        raise RuntimeError(f"refusing to copy symlinked documentation asset directory: {source_root}")
    if not source_root.is_dir():
        return

    for path in sorted(source_root.rglob("*")):
        relative = path.relative_to(source_root)
        if path.is_symlink():
            raise RuntimeError(f"refusing to copy symlinked documentation asset: {relative.as_posix()}")
        destination = destination_root / relative
        if path.is_dir():
            destination.mkdir(parents=True, exist_ok=True)
        elif path.is_file():
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, destination)
        else:
            raise RuntimeError(f"refusing to copy non-regular documentation asset: {relative.as_posix()}")


def copy_docs_auxiliary_file(source_root: Path, relative: Path, destination: Path) -> None:
    source = source_root / relative
    if source.is_symlink():
        raise RuntimeError(f"refusing to copy symlinked documentation auxiliary file: {relative.as_posix()}")
    if not source.is_file():
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, destination)


def convert_github_callouts(text: str) -> str:
    lines = text.splitlines()
    result: list[str] = []
    index = 0

    while index < len(lines):
        stripped = lines[index].strip()
        match = re.match(r"^>\s*\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$", stripped)
        if match is None:
            result.append(lines[index])
            index += 1
            continue

        level = match.group(1).lower()
        result.append(f"!!! {level}")
        index += 1
        while index < len(lines) and lines[index].lstrip().startswith(">"):
            content = lines[index].lstrip()[1:]
            if content.startswith(" "):
                content = content[1:]
            if content:
                result.append("    " + content)
            else:
                result.append("")
            index += 1

    return "\n".join(result)


def convert_task_lists(text: str) -> str:
    result: list[str] = []
    pattern = re.compile(r"^(\s*[-*+]\s+)\[( |x|X)\]\s+(.*)$")

    for line in text.splitlines():
        match = pattern.match(line)
        if match is None:
            result.append(line)
            continue

        prefix, state, body = match.groups()
        classes = "task-box done" if state.lower() == "x" else "task-box"
        symbol = "&#10003;" if state.lower() == "x" else "&nbsp;"
        result.append(f'{prefix}<span class="{classes}">{symbol}</span> {body}')

    return "\n".join(result)


def prepare_markdown(
    text: str,
    *,
    source_relative: Path | None = None,
    rendered_sources: set[str] | None = None,
    output_root: Path | None = None,
) -> str:
    normalized = text.replace("\r\n", "\n")
    normalized = re.sub(
        r"(?m)^<details(?![^>]*markdown=)",
        '<details markdown="1"',
        normalized,
    )
    normalized = re.sub(
        r"(?m)^<div(?![^>]*markdown=)",
        '<div markdown="1"',
        normalized,
    )
    normalized = rewrite_markdown_links(
        normalized,
        source_relative=source_relative,
        rendered_sources=rendered_sources,
        output_root=output_root,
    )
    normalized = convert_task_lists(normalized)
    normalized = convert_github_callouts(normalized)
    return normalized


def strip_markdown_preview(text: str) -> str:
    preview = re.sub(r"!\[([^\]]*)\]\([^)]+\)", r"\1", text)
    preview = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", preview)
    preview = re.sub(r"`([^`]+)`", r"\1", preview)
    preview = re.sub(r"<[^>]+>", "", preview)
    preview = preview.replace("**", "").replace("__", "").replace("*", "").replace("_", "")
    preview = re.sub(r"\s+", " ", preview)
    return preview.strip()


def extract_title_and_summary(relative: Path, text: str) -> tuple[str, str]:
    lines = text.replace("\r\n", "\n").splitlines()

    title = default_nav_title(relative)
    for line in lines:
        match = re.match(r"^#\s+(.*)$", line.strip())
        if match is not None:
            title = strip_markdown_preview(match.group(1))
            break

    summary_lines: list[str] = []
    in_code_block = False
    title_found = False
    for raw_line in lines:
        stripped = raw_line.strip()
        if stripped.startswith("```"):
            in_code_block = not in_code_block
            continue
        if in_code_block:
            continue

        if not title_found:
            if re.match(r"^#\s+", stripped):
                title_found = True
            continue

        if not stripped:
            if summary_lines:
                break
            continue

        if stripped.startswith(("#", ">", "-", "*", "|", "<")):
            if summary_lines:
                break
            continue

        if re.match(r"^\d+\.\s+", stripped):
            if summary_lines:
                break
            continue

        summary_lines.append(stripped)

    summary = strip_markdown_preview(" ".join(summary_lines))
    return title, summary


def build_doc_specs(source_root: Path) -> list[DocSpec]:
    specs: list[DocSpec] = []
    for relative in collect_doc_sources(source_root):
        title, summary = extract_title_and_summary(
            relative,
            (source_root / relative).read_text(encoding="utf-8"),
        )
        if not summary and relative == Path("README.md"):
            summary = (
                "Project overview, runtime scope, compatibility goals, and the main "
                "documentation map for openQ4."
            )
        specs.append(
            DocSpec(
                source_relative=relative,
                output_relative=relative.with_suffix(".html"),
                group=classify_group(relative),
                title=title,
                nav_title=default_nav_title(relative) if relative == DEVELOPMENT_ROADMAP or relative.parent in (Path("."), Path(".github")) else title,
                summary=summary,
            )
        )
    # Keep the active plan first within developer navigation; retain the
    # established relative order of all other documents.
    specs.sort(key=lambda spec: spec.source_relative != DEVELOPMENT_ROADMAP)
    return specs


def relative_href(current_parent: Path, target: Path) -> str:
    return os.path.relpath(target, start=current_parent if current_parent != Path(".") else Path(".")).replace("\\", "/")


def render_sidebar(specs: list[DocSpec], current_output: Path) -> str:
    grouped: dict[str, list[DocSpec]] = {}
    for spec in specs:
        grouped.setdefault(spec.group, []).append(spec)

    group_order = (
        "Project",
        "User Guides",
        "Developer Guides",
        "Research and Proposals",
        "Legacy Notes",
        "Planning Archive",
    )

    sections: list[str] = []
    current_parent = current_output.parent
    for group in group_order:
        group_specs = grouped.get(group)
        if not group_specs:
            continue

        links = []
        for spec in group_specs:
            href = relative_href(current_parent, spec.output_relative)
            if spec.output_relative == current_output:
                links.append(
                    f'<li><a class="active" href="{html.escape(href)}">{html.escape(spec.nav_title)}</a></li>'
                )
            else:
                links.append(
                    f'<li><a href="{html.escape(href)}">{html.escape(spec.nav_title)}</a></li>'
                )

        sections.append(
            "\n".join(
                [
                    '<section class="nav-group">',
                    f"<h3>{html.escape(group)}</h3>",
                    '<ul class="nav-links">',
                    *links,
                    "</ul>",
                    "</section>",
                ]
            )
        )

    return "\n".join(sections)


def normalize_toc_tokens(tokens: list[dict[str, Any]], title: str) -> list[dict[str, Any]]:
    if len(tokens) == 1 and tokens[0].get("level") == 1:
        token_name = strip_markdown_preview(str(tokens[0].get("name", "")))
        if token_name == title:
            return list(tokens[0].get("children", []))
    return tokens


def render_toc_items(items: list[dict[str, Any]]) -> str:
    if not items:
        return ""

    rendered: list[str] = ['<ul class="toc-links">']
    for item in items:
        heading_id = html.escape(str(item.get("id", "")))
        heading_name = strip_markdown_preview(str(item.get("name", "")))
        rendered.append(f'<li><a href="#{heading_id}">{html.escape(heading_name)}</a>')
        children = item.get("children") or []
        if children:
            rendered.append(render_toc_items(list(children)))
        rendered.append("</li>")
    rendered.append("</ul>")
    return "\n".join(rendered)


def render_doc_page(
    spec: DocSpec,
    specs: list[DocSpec],
    version: str,
    platform: str,
    arch: str,
    body_html: str,
    toc_tokens: list[dict[str, Any]],
) -> str:
    current_parent = spec.output_relative.parent
    css_href = relative_href(current_parent, Path("_static") / "site.css")
    docs_home_href = relative_href(current_parent, Path("index.html"))
    package_home_href = relative_href(current_parent, Path("..") / "README.html")
    overview_href = relative_href(current_parent, Path("README.html"))

    sidebar_html = render_sidebar(specs, spec.output_relative)
    toc_html = render_toc_items(normalize_toc_tokens(toc_tokens, spec.title))
    if not toc_html:
        toc_html = '<p class="brand-subtitle">This page has no generated section index.</p>'

    summary_html = (
        f'<p class="lead">{html.escape(spec.summary)}</p>'
        if spec.summary
        else '<p class="lead">Included in the packaged openQ4 offline documentation set.</p>'
    )

    return "\n".join(
        [
            "<!DOCTYPE html>",
            '<html lang="en">',
            "<head>",
            '  <meta charset="UTF-8">',
            '  <meta name="viewport" content="width=device-width, initial-scale=1.0">',
            '  <meta name="color-scheme" content="dark">',
            f"  <title>{html.escape(spec.title)} | openQ4 Documentation</title>",
            f'  <link rel="stylesheet" href="{html.escape(css_href)}">',
            "</head>",
            "<body>",
            '  <div class="shell">',
            '    <header class="topbar">',
            '      <div class="brand">',
            '        <span class="eyebrow">Packaged HTML documentation</span>',
            f'        <a class="brand-title" href="{html.escape(docs_home_href)}">openQ4 Documentation</a>',
            f'        <div class="brand-subtitle">Release {html.escape(version)} · {html.escape(platform)} · {html.escape(arch)}</div>',
            "      </div>",
            '      <div class="action-row">',
            f'        <a class="button primary" href="{html.escape(docs_home_href)}">Docs Home</a>',
            f'        <a class="button" href="{html.escape(overview_href)}">Project Overview</a>',
            f'        <a class="button" href="{html.escape(package_home_href)}">Package Home</a>',
            '        <a class="button" href="https://github.com/themuffinator/openQ4">GitHub</a>',
            "      </div>",
            "    </header>",
            '    <div class="layout">',
            '      <aside class="sidebar">',
            '        <h2>Documentation</h2>',
            sidebar_html,
            "      </aside>",
            '      <main class="article">',
            '        <header class="article-header">',
            f'          <span class="eyebrow">{html.escape(spec.group)}</span>',
            f"          <h1>{html.escape(spec.title)}</h1>",
            summary_html,
            '          <div class="article-meta">',
            f'            <span class="chip">{html.escape(spec.source_relative.as_posix())}</span>',
            f'            <span class="chip">Release {html.escape(version)}</span>',
            "          </div>",
            "        </header>",
            f'        <article class="article-content">{body_html}</article>',
            "      </main>",
            '      <aside class="toc">',
            '        <h2>On This Page</h2>',
            toc_html,
            "      </aside>",
            "    </div>",
            '    <footer class="footer">',
            f'      <p>Offline release documentation generated from the openQ4 repository sources for version <strong>{html.escape(version)}</strong>.</p>',
            f'      <p><a href="{html.escape(docs_home_href)}">Documentation home</a> | <a href="{html.escape(package_home_href)}">Package home</a> | <a href="https://www.darkmatter-quake.com">Website</a></p>',
            "    </footer>",
            "  </div>",
            "</body>",
            "</html>",
        ]
    )


def render_index_page(
    specs: list[DocSpec],
    version: str,
    platform: str,
    arch: str,
) -> str:
    grouped: dict[str, list[DocSpec]] = {}
    for spec in specs:
        grouped.setdefault(spec.group, []).append(spec)

    def render_group(group: str, description: str) -> str:
        links = grouped.get(group, [])
        if not links:
            return ""

        items = [
            f'<li><a href="{html.escape(spec.output_relative.as_posix())}">{html.escape(spec.nav_title)}</a></li>'
            for spec in links
        ]
        return "\n".join(
            [
                '<article class="card">',
                f'<span class="eyebrow">{html.escape(group)}</span>',
                f"<h3>{html.escape(description)}</h3>",
                '<ul>',
                *items,
                "</ul>",
                "</article>",
            ]
        )

    cards = [
        render_group("Project", "Core project guides and high-level references."),
        render_group("User Guides", "Runtime settings, gameplay-facing features, and troubleshooting."),
        render_group("Developer Guides", "Implementation notes, audits, and current engineering references."),
        render_group("Research and Proposals", "Long-form technical investigations and design proposals."),
        render_group("Legacy Notes", "Historical context and archived notes kept for reference."),
        render_group("Planning Archive", "Historical plans and proposals, superseded by the development roadmap."),
    ]
    cards = [card for card in cards if card]

    return "\n".join(
        [
            "<!DOCTYPE html>",
            '<html lang="en">',
            "<head>",
            '  <meta charset="UTF-8">',
            '  <meta name="viewport" content="width=device-width, initial-scale=1.0">',
            '  <meta name="color-scheme" content="dark">',
            "  <title>openQ4 Documentation Portal</title>",
            '  <link rel="stylesheet" href="_static/site.css">',
            "</head>",
            "<body>",
            '  <div class="shell">',
            '    <header class="topbar">',
            '      <div class="brand">',
            '        <span class="eyebrow">Offline HTML documentation</span>',
            '        <a class="brand-title" href="index.html">openQ4 Documentation Portal</a>',
            f'        <div class="brand-subtitle">Release {html.escape(version)} · {html.escape(platform)} · {html.escape(arch)} · {len(specs)} documents</div>',
            "      </div>",
            '      <div class="action-row">',
            '        <a class="button primary" href="README.html">Project Overview</a>',
            '        <a class="button" href="BUILDING.html">Build Guide</a>',
            '        <a class="button" href="TECHNICAL.html">Technical Reference</a>',
            '        <a class="button" href="../README.html">Package Home</a>',
            "      </div>",
            "    </header>",
            '    <section class="hero">',
            '      <img class="hero-banner" src="assets/docs/img/banner.png" alt="openQ4 banner">',
            '      <span class="eyebrow">openQ4 Release Documentation</span>',
            '      <h1>Full offline HTML docs, shipped with the release package.</h1>',
            '      <p class="lead">This package includes the project overview, build and technical references, user guides, developer notes, and proposal research converted into a browsable HTML site with internal links preserved.</p>',
            '      <div class="hero-actions">',
            '        <a class="button primary" href="README.html">Open Project Overview</a>',
            '        <a class="button" href="docs/user/light-grids.html">User Guide Example</a>',
            '        <a class="button" href="docs/dev/roadmap.html">Development roadmap</a>',
            '      </div>',
            '      <div class="hero-meta">',
            f'        <span class="chip">Release {html.escape(version)}</span>',
            f'        <span class="chip">{html.escape(platform)}</span>',
            f'        <span class="chip">{html.escape(arch)}</span>',
            '        <span class="chip">Generated from repository Markdown sources</span>',
            "      </div>",
            "    </section>",
            '    <section class="catalog">',
            "      <h2>Included Documentation</h2>",
            '      <div class="card-grid">',
            *cards,
            "      </div>",
            "    </section>",
            '    <footer class="footer">',
            '      <p>These pages are bundled directly into the release archive so the package remains self-documenting even when viewed offline.</p>',
            '      <p><a href="../README.html">Package home</a> | <a href="https://github.com/themuffinator/openQ4">Repository</a> | <a href="https://www.darkmatter-quake.com">Website</a></p>',
            "    </footer>",
            "  </div>",
            "</body>",
            "</html>",
        ]
    )


def generate_release_docs_site(
    *,
    source_root: Path,
    output_root: Path,
    version: str,
    platform: str,
    arch: str,
) -> GeneratedDocSite:
    source_root = validate_source_root(source_root)
    validate_output_root(source_root, output_root)
    output_root = output_root.resolve()

    markdown_lib = require_markdown_module()
    specs = build_doc_specs(source_root)
    if not specs:
        raise RuntimeError(f"no Markdown documentation sources were found under {source_root}")

    if output_root.exists():
        shutil.rmtree(output_root)
    output_root.mkdir(parents=True, exist_ok=True)

    (output_root / "_static").mkdir(parents=True, exist_ok=True)
    (output_root / "_static" / "site.css").write_text(SITE_CSS, encoding="utf-8")

    docs_assets_source = source_root / "assets" / "docs" / "img"
    if docs_assets_source.is_dir():
        docs_assets_dest = output_root / "assets" / "docs" / "img"
        copy_docs_asset_tree(docs_assets_source, docs_assets_dest)

    for auxiliary in (
        Path("LICENSE"),
        Path("LICENSES/QUAKE-4-SDK-EULA.rtf"),
        Path("LICENSES/DOOM-3-ADDITIONAL-TERMS.txt"),
        Path("LICENSES/DOOM-3-BFG-ADDITIONAL-TERMS.txt"),
        Path("src/game/LICENSE"),
        Path("src/game/LICENSE"),
    ):
        copy_docs_auxiliary_file(source_root, auxiliary, output_root / auxiliary)
    khronos_notice = Path("LICENSES") / "KHRONOS-GLES-MIT.txt"
    copy_docs_auxiliary_file(source_root, khronos_notice, output_root / khronos_notice)

    # Keep linked requirement/archive records, UI sources and licence notices
    # available offline. These are authored records/fixtures, not extracted art.
    for relative in (
        "LICENSES/RmlUi.txt", "LICENSES/JsonCpp.txt", "LICENSES/libtess2.txt", "LICENSES/zlib-ng.txt",
        "LICENSES/openxr-sdk.txt", "subprojects/openxr.wrap",
        "docs/dev/ui/migration-manifest.json",
        "docs/dev/ui/product-requirements.json",
        "docs/dev/ui/inventory-sources.json",
        "docs/dev/game-test-coverage.json",
        "docs/dev/performance-budgets.json",
        "docs/dev/performance-cvar-defaults.json",
        "docs/dev/android-device-budgets.json",
        "docs/dev/voice-generation-lines.json",
        "docs/dev/retail-overlay-audit.csv",
        "docs/dev/archive/2026-10-18/manifest.json",
        # The editable atlas sheets the visual specification links (6, 14.19).
        "docs/dev/ui/atlas/medlabs-implant.html",
        "docs/dev/ui/atlas/awakening-menu.html",
        "subprojects/rmlui.wrap", "subprojects/packagefiles/libtess2/double-precision.patch",
        "subprojects/packagefiles/rmlui/masked-hit-test.patch",
        "subprojects/packagefiles/jsoncpp/subnormal-numbers.patch",
        "tools/ui/retained_system.py",
        "tools/ui/capture_legacy_baseline.py",
        "tools/ui/system_settings_probe.py",
        "tools/ui/fixtures/system-settings-smoke.rui",
        "tools/ui/fixtures/system-settings-smoke.cfg",
        "tools/ui/fixtures/system-settings-smoke-resume.cfg",
        "tools/ui/fixtures/managed-settings-smoke.rui",
        "tools/ui/fixtures/managed-settings-smoke.cfg",
        "tools/ui/fixtures/managed-settings-smoke-resume.cfg",
        "tools/ui/fixtures/presentation-alias-smoke.rui",
        "tools/ui/fixtures/presentation-alias-smoke.cfg",
        "tools/ui/fixtures/presentation-alias-smoke-resume.cfg",
        "tools/ui/fixtures/event-program-smoke.rui",
        "tools/ui/fixtures/event-program-smoke.cfg",
        "tools/ui/fixtures/event-program-smoke-resume.cfg",
        "tools/ui/legacy_import.py", "tools/ui/legacy_inventory.py", "tools/ui/legacy_syntax.py",
        "tools/ui/verify_composition_capture.py", "tools/ui/verify_interaction_capture.py",
        "tools/ui/verify_mask_capture.py",
        "tools/ui/verify_binding_capture.py",
        "tools/ui/fixtures/binding-smoke.rui", "tools/ui/fixtures/binding-smoke.cfg",
        "tools/ui/fixtures/binding-first.json", "tools/ui/fixtures/binding-final.json",
        "tools/ui/fixtures/presentation-smoke.gui", "tools/ui/fixtures/presentation-smoke.cfg",
        "tools/ui/fixtures/composition-smoke.rui", "tools/ui/fixtures/document-smoke.rui",
        "tools/ui/fixtures/interaction-smoke.rui", "tools/ui/fixtures/interaction-smoke.cfg",
        "tools/ui/fixtures/mask-smoke.rui", "tools/ui/fixtures/vector-smoke.rui",
    ):
        auxiliary = Path(relative)
        copy_docs_auxiliary_file(source_root, auxiliary, output_root / auxiliary)

    rendered_sources = {spec.source_relative.as_posix().lower() for spec in specs}
    for spec in specs:
        raw_text = (source_root / spec.source_relative).read_text(encoding="utf-8")
        prepared_text = prepare_markdown(
            raw_text,
            source_relative=spec.source_relative,
            rendered_sources=rendered_sources,
            output_root=output_root,
        )
        markdown_engine = markdown_lib.Markdown(
            extensions=[
                "extra",
                "admonition",
                "sane_lists",
                "toc",
                "md_in_html",
            ],
            extension_configs={
                "toc": {
                    "permalink": False,
                }
            },
        )
        body_html = markdown_engine.convert(prepared_text)
        body_html = re.sub(r"<h1[^>]*>.*?</h1>\s*", "", body_html, count=1, flags=re.S)
        body_html = re.sub(r"<div align=\"center\">\s*</div>", "", body_html, flags=re.S)
        page_html = render_doc_page(
            spec,
            specs,
            version,
            platform,
            arch,
            body_html,
            list(markdown_engine.toc_tokens),
        )

        destination = output_root / spec.output_relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(page_html, encoding="utf-8")

    index_path = output_root / "index.html"
    index_path.write_text(
        render_index_page(specs, version, platform, arch),
        encoding="utf-8",
    )

    return GeneratedDocSite(
        output_root=output_root,
        index_path=index_path,
        page_count=len(specs),
    )


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    result = generate_release_docs_site(
        source_root=Path(args.source_root),
        output_root=Path(args.output_dir),
        version=args.version,
        platform=args.platform,
        arch=args.arch,
    )
    print(f"Generated openQ4 HTML docs: {result.index_path} ({result.page_count} pages)")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main(sys.argv))
    except RuntimeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1) from exc
