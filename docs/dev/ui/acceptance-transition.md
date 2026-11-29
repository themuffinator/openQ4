# UI acceptance transition

The [requirement register](product-requirements.md) and the
[migration manifest](migration-manifest.json) record product acceptance, but
their checkpoint, revision, archive and inventory audits never grant it. This
transition (roadmap UI-11) is the one audit that may mark a requirement
verified, accept a milestone or final gate, or accept a migration resource.
Those audits keep their restrictions.

`tools/ui/validate_product_requirements.py --acceptance` runs it; the rules live
in `tools/ui/acceptance_transition.py` so that they can be reviewed apart from
the other modes. No requirement or resource has been accepted with it yet.

## What a transition names

A transition lists every requirement it accepts with `--accept ID` and every
migration resource with `--accept-resource RESOURCE_ID` (the manifest's
`path@closure` identity). Nothing else in the register or manifest may change.
There is no flag that accepts a group, a milestone or the corpus, and the audit
fails if a record claims a requirement or resource the transition does not name.

Each accepted requirement moves from pending or partial to verified. Its
normative fields stay as they were, its current evidence is kept, and its
`acceptance_evidence` cites acceptance records added by the same transition.
Each accepted resource becomes `accepted` with a reviewed family, a retained
replacement document, reviewed bitmap exceptions, and behavior and visual
evidence that cite acceptance records. The baseline's accepted-resource count
follows the manifest.

## Acceptance records

An acceptance record is a committed JSON document under
`docs/dev/ui/acceptance/`, registered as evidence of kind `acceptance_record`
with its path, SHA-256 and scope. It carries every field the register's
evidence policy requires (`per_acceptance_record_required`) and these in
addition:

| Field | Meaning |
| --- | --- |
| `acceptance_schema` | `1`. |
| `id` | The record's register key. |
| `prepared_by` | Who assembled the evidence. |
| `reviewer_or_review_outcome` | `reviewer`, `outcome` (`accepted`) and ISO `date`, not later than the audit; the reviewer cannot be the author, compared after Unicode compatibility folding with case, spacing and format characters such as zero-width spaces ignored. |
| `milestone` | The milestone of the gates the record accepts, otherwise `null`. |
| `executed`, `rendered` | Whether binaries ran and output was rendered; the matching hash, build, host and capture fields are present exactly when true. |
| `requirement_ids`, `resource_ids` | The exact claims. |
| `requirements` | A proof for each claimed requirement. |
| `resources` | A proof for each claimed resource. |

`source_or_asset_hashes` binds tracked files by SHA-256 at `engine_revision`.
Binary, log and image hashes bind the executed and rendered artifacts, which must
exist with those bytes when the transition is audited. Every proof item has a
`result` of `passed` and cites `evidence`: keys of those three hash maps, or
`operation:N` for an entry of `exact_commands_or_operations`.

A requirement proof repeats the requirement's exact current text and proves:

- each `acceptance_evidence_needed` conjunct, in order and word for word;
- each machine-readable constraint key;
- each dependency (below).

The record must also bind every normative source document the requirement cites.

A resource proof names the replacement document (which the record binds), the
manifest's bitmap exceptions and separate `behavior` and `artwork` claims.
Artwork claims must cite a rendered image: source text alone cannot establish
artwork.

The record itself must already exist at `HEAD` with the registered bytes;
an untracked record or an edited working copy cannot grant acceptance. Commit
reviewed records before auditing the acceptance transition. Evidence paths may
not contain control characters, including Git batch-protocol line breaks.

Once a transition records an acceptance record, its register entry is frozen.
Other evidence entries may re-bind a document hash when the document grows,
but no audit lets an acceptance record's path, hash or scope change: a
rewritten record would put unreviewed bytes behind an acceptance. A change
that needs a different record withdraws the acceptance and accepts again with
a new record.

## Dependencies, gates and final acceptance

Dependencies resolve through recorded supersessions to the requirements that
replace them. A proof covers exactly the resolved set:

- A verified dependency is cited by its own acceptance records, which must
  still be current.
- A milestone gate (`GATE-001` to `GATE-006`) may accept its bounded exit scope
  while a broader shared dependency stays partial. The record then proves that
  dependency at the gate's milestone, with a bounded scope statement and
  evidence. Evidence at another milestone does not count, and a pending
  dependency cannot be proved this way.
- A final gate (`FINAL-*`) and the cutover gate `GATE-007` need every
  requirement that a supersession has not replaced verified, apart from the
  final gates themselves, and every migration resource accepted. `GATE-007`
  has no bounded milestone route.
- Anything else needs its dependencies verified.

A requirement cannot depend on itself, including through a successor that
depends on the requirement it replaces.

## Staleness and withdrawal

A record goes stale when any file it binds no longer has the recorded bytes, or
when its hashes do not describe its engine revision, or when that revision is
not in the audited history. A transition refuses stale records, including those
of dependencies accepted earlier.

The checkpoint audit applies the same rule to everything accepted before it.
It also rechecks every recorded binary, log and image, including those of
verified dependencies. A replaced executable or missing capture invalidates
the acceptance even when its source files have not changed.
When a change makes an acceptance stale, the increment must either record a new
acceptance or withdraw the old one:

- `--withdraw ID` returns a verified requirement to partial. Its acceptance
  records join its current evidence as history.
- `--withdraw-resource RESOURCE_ID` returns an accepted resource to pending.
  The records it cited stay in the register, and each still names the
  resource in its `resource_ids`.

Gates follow the same route and are never accepted by a checkpoint.

An acceptance also lapses when what it stood on is withdrawn. A requirement
whose record proved a dependency by that dependency's acceptance needs the
dependency still verified; a gate's dependency proved at the gate's milestone
scope may stay partial. A final gate (`FINAL-*`, `GATE-007`) needs every
applicable requirement still verified and every migration resource still
accepted. A checkpoint that withdraws one of them must withdraw what stood on
it in the same increment, and an acceptance transition refuses to proceed
while such an acceptance stands.

## Inventory revisions

An inventory revision (`--inventory-revision`) keeps a resource's acceptance
only while its `path@closure` identity is unchanged, so the same source and
include text. An accepted resource whose identity is gone, because its file
or one of its includes changed or it left every configuration, returns as a
new pending variant. The revised manifest names each such resource and the
acceptance records it cited under `withdrawn_acceptance`; those records stay
in the register as history, and the baseline's accepted-resource count
follows the new manifest. The revision refuses to proceed while a verified
final gate would be left over an unaccepted resource, or while any acceptance
it keeps is stale; withdraw those in a checkpoint first.

## Commands

```bash
python tools/ui/validate_product_requirements.py --baseline <HEAD> --acceptance --accept WID-001 --output .tmp/ui/acceptance/<new>.json
```

```bash
python tools/ui/validate_product_requirements.py --baseline <HEAD> --withdraw WID-001 --output .tmp/ui/requirements/<new>.json
```

The baseline is the commit the transition starts from, and the register's
`baseline.engine_revision` names it, as for every other audit.

## Validation

`tools/tests/ui_requirement_acceptance.py` runs the production transition and
checkpoint audits against disposable Git repositories. Its 32 tests cover a
complete acceptance, supersession resolution, a gate's bounded milestone scope,
resource acceptance and a final gate with every requirement and resource. They
also cover the failures the roadmap lists:

- stale evidence and changed sources;
- hashes that do not describe the record's revision, and a revision outside the
  audited history;
- partial conjuncts and constraints;
- missing dependencies, a dependency that skips a supersession, and a
  dependency proved at another milestone or still pending;
- unqualified resources, including missing behavior or artwork, artwork without
  a rendered image, an unreviewed family or bitmap exception, and an unbound
  replacement;
- broad or implicit claims, self-review and incomplete records.
- uncommitted or modified records and control characters in evidence paths;
- logs offered as artwork, nonimage files with image names, and PNG/TGA
  screenshot evidence;
- changed or missing binaries, logs and images after earlier acceptance;
- a rewritten and re-bound acceptance record, refused by the checkpoint,
  revision and transition audits, and an earlier record that does not claim
  the row citing it;
- a withdrawn dependency or migration resource under requirements and final
  gates still verified, while a gate keeps a dependency it proved at its own
  milestone scope;
- reviewer names that differ from the author only in spacing, a zero-width
  character or fullwidth letters;
- a later transition over landed acceptance, including a dependency whose
  record has gone stale.

`tools/tests/ui_inventory_revision.py` covers an inventory revision that
keeps unchanged accepted resources and names each withdrawn one.

The checkpoint, revision, archive and inventory audits still refuse
acceptance, and each rechecks earlier acceptance: a stale acceptance blocks
them until it is withdrawn, and a withdrawal must keep its history. The command line refuses `--accept` without `--acceptance`. The
existing archive and inventory suites pass unchanged, and the current register
passes the extended checkpoint audit.

## Limitations

The transition audits what the records claim against the present files and the
audited history. It does not rerun builds, tests or captures, and it cannot judge
whether a review was competent: it requires every claim to be proved item by
item and reviewed by someone other than its author. Retail assets are not tracked
files, so a record binds them through the manifest's resource identity rather
than by hash, and an inventory revision withdraws the acceptance when that
identity changes.

The image check recognizes PNG, TGA and JPEG headers; it does not decode the
pixels or judge their visual content. Review still needs the actual rendered
output and the exact scope the record claims.

Source hashes accept either line-ending form of a tracked file, so that Windows
and POSIX checkouts agree; a tracked binary asset that changes only in its CR
and LF bytes is not detected. Staleness is measured against the working tree,
so audit a clean checkout. Executed and rendered artifacts are local files,
usually under the ignored `.tmp/`; once anything is accepted, a checkpoint on
another machine needs those artifacts present with their recorded bytes.

## Reviews

- **28 October 2026:** a source review found that records did not have to be
  committed, artwork could cite only a log, and earlier acceptance did not
  recheck binary and capture artifacts. All three were repaired, and evidence
  paths now reject control characters.
- **29 November 2026:** an independent review, made without the author's
  conclusions and with reproductions on fixture repositories, found that an
  acceptance record could be rewritten and its hash re-bound in a later
  checkpoint, keeping a stale acceptance verified, and that withdrawing a
  dependency or resource left whatever stood on it verified. It also found
  reviewer names that differed from the author only in spacing or character
  forms, revision and archive audits that did not recheck earlier acceptance,
  inventory revisions that dropped accepted resources without recording the
  withdrawal, a supersession cycle that crashed rather than failing, and
  a successor that could depend on the requirement it replaces. Each is
  repaired and has a fixture above, and the review found the rest of the
  transition sound: exact claims, conjunct and constraint proof, evidence
  resolution, path validation, revision ancestry, committed records, strict
  types, duplicate keys, milestone scope and final-gate counting.

No product requirement, gate or migration resource was accepted by either
review.
