#!/usr/bin/env python3
"""Keep the brief roadmap index in step with its category documents.

docs/dev/roadmap.md lists every open task and the closed task IDs; the full
checkboxes, checkpoints and evidence live in docs/dev/roadmap/<category>.md.
This check fails when a task's state differs between the two, when the
dashboard counts drift from the checkboxes, or when a link in any roadmap
document points at a missing file or heading.
"""

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
INDEX = ROOT / "docs" / "dev" / "roadmap.md"
DETAIL = ROOT / "docs" / "dev" / "roadmap"

TASK_ID = r"[A-Z][A-Z0-9]*-\d+"
CHECKBOX = re.compile(rf"^- \[( |x)\] \*\*({TASK_ID}) — ", re.M)
OPEN_LINE = re.compile(rf"^- \*\*({TASK_ID})\*\* ", re.M)
CLOSED_LINE = re.compile(r"^Closed: (.+)\.$", re.M)
CATEGORY_ROW = re.compile(r"^\| \[[^\]]+\]\(#([a-z0-9-]+)\) \| [^|]+ \| ([^|]+) \|", re.M)
LINK = re.compile(r"\]\(([^)\s]+)\)")


def slug(heading: str) -> str:
    return re.sub(r"[^\w\- ]", "", heading.strip().lower()).replace(" ", "-")


def headings(text: str) -> set[str]:
    return {slug(line.lstrip("#")) for line in text.split("\n") if re.match(r"#{1,6} ", line)}


def sections(text: str) -> dict[str, str]:
    """H2 slug -> section body of the index."""
    parts = re.split(r"^## (.+)$", text, flags=re.M)
    return {slug(parts[k]): parts[k + 1] for k in range(1, len(parts), 2)}


def check_links(path: Path, text: str) -> None:
    for target in LINK.findall(text):
        if re.match(r"[a-z][a-z0-9+.-]*:", target):
            continue
        base, _, anchor = target.partition("#")
        dest = path if not base else (path.parent / base).resolve()
        if not dest.exists():
            raise AssertionError(f"{path.relative_to(ROOT)} links to missing {target}")
        if anchor and dest.suffix == ".md" and anchor not in headings(dest.read_text(encoding="utf-8")):
            raise AssertionError(f"{path.relative_to(ROOT)} links to missing heading {target}")


def check_version_gate(index: str, detail_tasks: dict[str, bool]) -> None:
    """Every open task is in the 1.0 gate or after it, once, and the gate count is true."""
    gate_doc = DETAIL / "version-1.md"
    text = gate_doc.read_text(encoding="utf-8")
    parts = sections(text)
    gate_body, after_body = parts.get("the-10-gate"), parts.get("after-10")
    if gate_body is None or after_body is None:
        raise AssertionError("roadmap/version-1.md needs its 'The 1.0 gate' and 'After 1.0' sections")
    gate = re.findall(rf"^\| \*\*({TASK_ID})\*\* \|", gate_body, re.M)
    after = re.findall(rf"\b({TASK_ID})\b", "\n".join(
        line for line in after_body.split("\n") if line.startswith("- **")))
    for tid in gate + after:
        if tid not in detail_tasks:
            raise AssertionError(f"roadmap/version-1.md lists {tid}, which no category document defines")
    listed = gate + after
    twice = sorted({tid for tid in listed if listed.count(tid) > 1})
    if twice:
        raise AssertionError(f"roadmap/version-1.md lists {twice} more than once")
    unplaced = [tid for tid, done in detail_tasks.items() if not done and tid not in listed]
    if unplaced:
        raise AssertionError(f"open tasks {unplaced} are neither in the 1.0 gate nor after 1.0")
    closed = sum(detail_tasks[tid] for tid in gate)
    count = f"**{closed} / {len(gate)} gate tasks closed.**"
    if count not in gate_body:
        raise AssertionError(f"roadmap/version-1.md must read {count!r}")
    if f"{closed} / {len(gate)} gate tasks closed" not in index:
        raise AssertionError(f"the roadmap index must show {closed} / {len(gate)} gate tasks closed")


def main() -> None:
    index = INDEX.read_text(encoding="utf-8")
    index_sections = sections(index)
    details = sorted(DETAIL.glob("*.md"))
    if not details:
        raise AssertionError("docs/dev/roadmap/ holds no category documents")

    linked = set(re.findall(r"\]\(roadmap/([a-z0-9-]+\.md)", index))
    missing = {d.name for d in details} - linked
    if missing:
        raise AssertionError(f"the roadmap index does not link {sorted(missing)}")

    detail_tasks: dict[str, bool] = {}
    for detail in details:
        text = detail.read_text(encoding="utf-8")
        check_links(detail, text)
        tasks = {tid: mark == "x" for mark, tid in CHECKBOX.findall(text)}
        if not tasks:
            continue
        # The category's index section is the one that links this document.
        owners = [name for name, body in index_sections.items() if f"](roadmap/{detail.name})" in body]
        if len(owners) != 1:
            raise AssertionError(f"exactly one index section must link roadmap/{detail.name}: {owners}")
        body = index_sections[owners[0]]
        listed_open = OPEN_LINE.findall(body)
        closed_match = CLOSED_LINE.search(body)
        listed_closed = closed_match.group(1).split(", ") if closed_match else []
        want_open = [tid for tid, done in tasks.items() if not done]
        want_closed = [tid for tid, done in tasks.items() if done]
        if listed_open != want_open:
            raise AssertionError(f"{owners[0]}: open tasks {listed_open} differ from roadmap/{detail.name} {want_open}")
        if listed_closed != want_closed:
            raise AssertionError(f"{owners[0]}: closed tasks {listed_closed} differ from roadmap/{detail.name} {want_closed}")

        row = dict(CATEGORY_ROW.findall(index)).get(owners[0])
        families = list(dict.fromkeys(tid.rsplit("-", 1)[0] for tid in tasks))
        expected = ", ".join(
            f"{sum(done for tid, done in tasks.items() if tid.startswith(f + '-'))} / "
            f"{sum(tid.startswith(f + '-') for tid in tasks)}" for f in families)
        if row is None or row.strip() != expected:
            raise AssertionError(f"{owners[0]}: dashboard shows {row!r}, checkboxes give {expected!r}")
        for tid in tasks:
            if tid in detail_tasks:
                raise AssertionError(f"{tid} has a checkbox in two category documents")
        detail_tasks.update(tasks)

    total, closed = len(detail_tasks), sum(detail_tasks.values())
    summary = f"| Roadmap tasks closed | **{closed} / {total}** ({total - closed} open) |"
    if summary not in index:
        raise AssertionError(f"the progress overview must read {summary!r}")
    if CHECKBOX.search(index):
        raise AssertionError("task checkboxes belong in the category documents, not the index")
    check_links(INDEX, index)
    check_version_gate(index, detail_tasks)
    print(f"roadmap_index_contract: ok ({len(details)} documents, {closed} / {total} tasks closed)")


if __name__ == "__main__":
    main()
