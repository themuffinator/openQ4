# Maintaining the roadmap

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Rules for keeping the [openQ4 development roadmap](../roadmap.md) accurate.

## Layout

- [`roadmap.md`](../roadmap.md) is the brief index: the progress overview, the category table, the delivery stages and, per category, a short status, one line per open task and the closed task IDs. Keep it brief; put no evidence, dates or measurements there beyond its overview figures.
- Each category document in this directory holds that category's completion checkpoints, the task checkboxes with their acceptance conditions and the dated evidence. Record progress there.
- When a task opens, closes, is added or is renamed, update its category document and its index line together, with the index's counts. `tools/tests/roadmap_index_contract.py` fails when they disagree or a roadmap link is broken.
- [The road to 1.0](version-1.md) places every open task either in the 1.0 gate or after 1.0. A new task goes after 1.0 unless the project owner puts it in the gate; when a gate task closes, update the gate count there and in the index. The same check fails when a task is unplaced or the count is wrong.
- Keep the index's category headings: the [archive manifest](../archive/2026-10-18/manifest.json) and other documents link to them.

## Planning authority

The roadmap is the single active development plan for openQ4. It consolidates the
outstanding implementation, integration, compatibility and release qualification
work across the engine, games, renderers, platforms and tools. Work should extend
the current implementation and close its remaining gaps while preserving retail
Quake 4 behavior and the supported package layout.

The [planning archive](../archive/2026-10-18/README.md) preserves the previous plans,
proposals and their evidence. Historical checkboxes and instructions there do not
set current priorities or establish present support. Technical contracts, visual
specifications, requirement registers, format policies and test procedures remain
in force where this roadmap incorporates them. They provide detail and evidence;
future work and decisions are coordinated here.

## How to use this roadmap

- Keep task IDs stable. Record implementation commits, exact tested package,
  evidence and remaining limitations against an item before closing it. Split an
  item if implementation is complete but its qualification remains open.
- **P0** establishes safety, truthful scope and the evidence needed by other work.
  **P1** closes functional or qualification gaps in the intended product.
  **P2** completes broader functionality and measured quality improvements.
  **P3** is a deferred design decision or optional expansion, not a release promise.
- **Implementation** means code is missing; **integration** means relevant code
  exists outside the active source or is not connected to the production path;
  **qualification** means a scoped implementation exists but needs the stated
  evidence; **decision** means scope or compatibility policy must be settled first.
- All unchecked items remain open. A capability a category document describes as implemented
  should not be rebuilt merely because an older plan calls it missing.
- Priorities order work within the selected delivery scope; they are not a promise
  that every P1 item ships in the next release. Select an explicit release subset
  with its dependencies, exclusions and rollback policy before implementation.
  Optional platforms/features do not block unrelated supported configurations.
- Close implementation and qualification separately. Each selected item needs an
  accountable workstream, exact source entry points, a failing/reproduction case
  where applicable, regression checks and the evidence required for its exit.
  Existing source-token checks establish contracts, not behavior or timing.
- Keep the progress overview and category checkpoints synchronized with accepted
  evidence. Historical test counts and dated results describe their original build,
  not an assertion that the same suite or package has just been rerun.
- Keep completed release material in [release completion](../release-completion.md)
  and polished player notes in `releases/`. Those are release records, not a
  second development backlog. Keep the [capability matrix](../engine-capability-matrix.md)
  and [platform support matrix](../platform-support.md) aligned with accepted evidence.
- GitHub issues retain reports, reproductions and contributor discussion; PRs
  retain proposed changes and review. Link them to the work items here. A partial
  fix or merged PR does not close a report whose remaining symptoms are unproven,
  and a request for reporter evidence is not grounds for automatic stale closure.

## Completion estimates

These are engineering judgments of progress toward each category's stated scope,
including implementation, integration and qualification. They are **not measured
fractions of effort, support certifications or release-readiness percentages**.
Allow roughly **±10 percentage points** for partial categories. A 0% means no
implementation/baseline acceptance is credited beyond the proposed scope; 100%
means the bounded category gates are closed, not that maintenance ends.

Credit working production paths and scoped behavioral evidence; retain substantial
remaining work for missing semantics, end-to-end play, physical devices, performance
and final-package acceptance. Do not average these percentages into a project total:
categories differ greatly in size, overlap through dependencies and include optional
work. Optional P3 scope remains labelled in its task; the nine OPT decisions have no
accepted implementation denominator and are excluded. The task closure column is
exact; the estimate column is deliberately approximate.

## Reading and maintaining completion checkpoints

Every category document has a current breakdown by its existing task IDs. **Closed**
means that task's selected acceptance scope is closed; **partial** means useful
implementation or evidence exists but its full gate remains open; **not started**,
**decision pending** and **paused** distinguish the other states. A row's
remaining column supplies the next completion substeps, not a new parallel backlog.
The detailed task retains its full conditions and evidence links.

- Update a checkpoint, its estimate, the dashboard counts and relevant evidence
  together. Do not close a task merely to align it with its estimated percentage.
- Dated progress paragraphs are historical checkpoints. A later result supersedes
  an earlier remaining-work statement only for the same behavior and configuration;
  failed runs, unsupported cases and untested platforms remain evidence.
- A test harness, synthetic device or map-start probe earns only its demonstrated
  scope. It cannot substitute for physical interaction, sustained performance or
  an ordered playthrough. A code fix still needs its applicable acceptance tests.
- Preserve deliberate scope boundaries: MP-05's selected demo scope, VR-06's active
  GL lifecycle scope, optional Q4-06/VR-05/PKG-06/IOS-06 work, the level editor's
  experimental label and the deferred real-WAN/cross-architecture MP peer gates.

## Plan archive and traceability

The [archive index](../archive/2026-10-18/README.md) and
[relocation manifest](../archive/2026-10-18/manifest.json) map every superseded planning
file to its retained location and the owning roadmap sections. The manifest binds
original Git content and migrated archive bytes. Historical design constraints
used by tests and UI requirement sources remain traceable; their paths and hashes
are updated without accepting or deleting requirements.

Keep new work in the roadmap. Put implementation contracts, investigations and
validation evidence in the relevant technical reference, linked from the task.
Add newly discovered gaps to the roadmap with a stable ID and acceptance condition instead
of starting another competing plan.
