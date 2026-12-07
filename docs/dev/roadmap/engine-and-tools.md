# Engine loading safety and developer tools

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [job service](../parallel-job-system.md), [loading caches](../loading-cache-modernization.md),
[runtime refinements](../core-runtime-refinements.md), [map workspace](../level-editor-modernization.md),
[AAS compiler](../aas-compiler.md), [dmap](../dmap-compilation.md).

The map-editor work resumed on 6 November 2026 and TOOL-01 through TOOL-04 are
closed; the editor stays labelled experimental. Compiler/runtime compatibility
fixes and the UI visual editor have their own items.

## CORE completion checkpoints

**Estimate: 95%; 6/7 tasks closed.** CORE-01, CORE-02 (not promoted), CORE-03,
CORE-04, CORE-05 and CORE-06 are closed. CORE-07, one game module for
single-player and multiplayer, is implemented and qualified on Windows x64 and
Linux x64, and builds and packages for Linux ARM64 and Android.
macOS, a preview platform, is qualified through its own evidence gate rather
than CORE-01.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| CORE-01 — Closed | GUI precache, expression-storage, coordinates and hit-map fixes; clean 0.14.1 Windows x64 and Linux x64 packages pass dedicated and SP tours with jobs on and off, jobs parity, dedicated exits, renderer budgets on both backends and the retail baseline; Linux jobs-on level-change memory growth fixed. | — |
| CORE-02 — Closed: not promoted | Current-build cold/warm tours, corrupt-cache fallback, bounded staging and map-change generations measured; the opt-in cache is slower cold (40%) and warm (7-14%), so it stays off. | — |
| CORE-03 — Closed | SP load profiled: remaining main-thread image decode is under 5% of the load, not worth moving; dedicated servers no longer read and discard every level image prefetch (media finish 8.5 s to 1.5 s over 24 loads). | — |
| CORE-04 — Closed | Strict strings; configure warnings fixed (RmlUi's not reproduced); diagnostics reviewed; collision contents decoding fixed; MSVC ASan gameplay (dedicated tour, SP combat, compilers, malformed and fuzzed AAS data) with no report; T-junction ASan/UBSan fixture. | — |
| CORE-05 — Closed | `hub2` sliver and silhouette repairs; #209's maps profiled and compiling in minutes with byte-identical output; collision contents decoded as retail; rebuilt maps load, render and navigate (AI take cover) in SP with compile memory recorded. | — |
| CORE-06 — Closed | Tactical features generated as Quake 4 does (98.8% of 7,422 retail features reproduced exactly); `runAASTactical`; rebuilt `airdefense1` AI takes cover as on retail data; malformed data dropped or rejected, fuzzed. | — |
| CORE-07 — Partial | One game tree and one library (`game_<arch>`) serve the campaign and network play, game API 64 (65 since 25 November); campaign saves, the network protocol, network demos and MVDs unchanged and cross-loaded with the pre-merge build; mode switches in one process; Windows x64 tests and smokes. Linux x64: dedicated, client-demo, save and mode-switch smokes, saves cross-loading with Windows, the module really unloaded at each mode change. Linux ARM64 cross build validated and packaged; Android build and verified APK. Every official map A/B against the pre-merge build; eleven cross-mode leaks gated. Third review (25 November): cvars, commands and every merged hunk against both old trees; seven minor leaks gated, five masked regression tests repaired, mode cvars safe in a kept image, retired modules retired by the updater. | macOS build and smoke; an Android emulator or device run; a human session across both modes; then the follow-ups below. |

## CORE task evidence and acceptance

- [x] **CORE-01 — P1, qualification: foundation final-package evidence.** Repeat
  job on/off, renderer-budget, retail baseline, map-cycle/cancellation and
  deterministic dedicated shutdown checks on clean committed final packages and
  required platforms. Keep installed content read-only and dedicated BSE disabled.
  Progress, 26 October: three map-cycle defects a Codex AUD-03 round found on
  23 October are fixed. Map precache instantiated the multiplayer menu GUIs
  afresh on every load and never freed them (about 1.1 GiB over its community
  map tour); precache now reuses the GUI template. Every interface window
  reserved 4,096 expression entries up front (the bulk of The Awakening's
  Trian Factory growth); the storage now grows on demand. Windows never drawn
  kept unset coordinates that abort an autosave. Hit maps are freed by the
  engine's own allocator through the declaration manager (renderer API 25).
  Static fixtures with failing controls cover each; the map tours themselves
  were not rerun on main, and the tour harnesses remain to be refitted to
  main's audio interfaces.
  Progress, 6 November: [map-cycle tours](../parallel-job-system.md#map-cycle-and-shutdown-evidence-6-november-2026)
  on the Windows x64 development build. The dedicated server loaded `q4dm1`-
  `q4dm8` three times with jobs threaded and with `jobs_enable 0`: 24/24 loads
  each, lap peaks 391/427/427 MiB, exit 0 within 0.42 s and `jobsShutdown PASS`.
  The SP client toured four campaign maps three times, then `airdefense1`/
  `hangar2` six times; both settle within a fixed band (the last four
  `airdefense1` visits within 27 MiB) and shut down cleanly.
  Closed 6 November on [clean final packages](../parallel-job-system.md#final-package-qualification-6-november-2026):
  0.14.1 Windows x64 and Linux x64 packages built from `00f4b4003` as the
  release workflow builds them, recording `openq4_dirty=false`. On both, the
  dedicated 24-load tours with jobs on and off, five starts and quits each with
  one synchronous self-test, the SP campaign with jobs on and off and the
  `airdefense1`/`hangar2` tours plateau and end in `jobsShutdown PASS`, and the
  dedicated server never starts its effects runtime. Four `storage1` runs give
  identical game state with jobs on and off. All nine required renderer-budget
  cases pass on OpenGL and Vulkan, and the retail baseline passes its SP
  capture, demo playback, save and load and multiplayer server and client. The Linux tours
  found SP memory rising about 60 MiB per level change with jobs on, because
  glibc kept the worker heap arenas; the engine now returns free heap memory
  after each load, and the eight-lap tour stays level with jobs off. A fast
  package also exposed a frame-counted lift settle in `sp-storage1-second`,
  which now waits in real time as well. macOS, a preview platform, is qualified
  through the macOS evidence gate.
- [x] **CORE-02 — P2, optimization: cache and loading promotion.** Investigate cold
  load regressions, per-file Sync, cache identity and rewrite churn before enabling
  learned/generated-cache experiments. Default worker DDS reading already exists.
  Require cold/warm baselines, corrupt-cache fallback, bounded memory and cancel/
  restart/disconnect coverage; generated data remains disposable under savepath.
  Closed 6 November, [not promoted](../loading-cache-modernization.md#current-build-measurement-and-promotion-decision-6-november-2026):
  on three dedicated laps of eight stock maps, `com_levelLoadModernization 1`
  took 8.5 s cold and 7.7-7.9 s warm against 6.1-7.2 s for the classic path,
  although every warm load replayed its manifest without rejection and staging
  stayed under 1 MiB. All 45 deliberately corrupted payloads were rebuilt from
  source with no partial file left, and map changes closed every generation.
  The experiment stays default-off.
- [x] **CORE-03 — P2, implementation: justified background asset work.** Extend
  detached decode/transcode/upload scheduling and portal-aware prioritization only
  after profiling, with immutable ownership handoffs, backpressure, cancellation
  and main-thread adoption. Do not move game callbacks, GL calls or live parsers
  onto workers without a proven lifetime and thread-safety contract.
  Closed 6 November after [profiling](../parallel-job-system.md#background-asset-work-profile-6-november-2026):
  of a 15.9 s SP `airdefense1` load, image decode left on the main thread is
  0.72 s and GL upload 0.31 s, with the DDS reads already on workers; moving the
  decode would save under 5% and is not justified. The profile showed dedicated
  servers reading and discarding every prefetched level image; only a running
  renderer now prefetches, which cut media finish from 8.5 s to 1.5 s over 24
  dedicated loads.
- [x] **CORE-04 — P2, implementation and qualification: compiler and safety debt.**
  Strict-string compliance is done (31 October): the sources are const-correct
  and `/Zc:strictStrings-` is removed, so MSVC enforces it. Broaden sanitizer
  gameplay and focused fuzzing for remaining parsers, event normalization and
  geometry. Preserve existing bounds, malformed-network rejection, archive/path
  safety and source provenance. Track reproduced issues individually rather than
  treating prior hardening as proof of every parser or full restore transaction.
  Reproduce historical RmlUi wrap/revision and four native input fixtures' SDL
  subproject-header warnings on a fresh current configure; repair remaining
  dependency/header mismatches without updating dependencies solely to satisfy
  an obsolete warning. Recheck lazy pre-cache/missing-retail-image diagnostics
  separately.
  Progress, 6 November ([details](../core-runtime-refinements.md#follow-up-configure-warnings-and-diagnostics-6-november-2026)):
  a fresh configure reproduced the SDL include-sandbox warning, now in three
  engine libraries as well as the fixtures, plus a content-pack newline warning;
  both are fixed, and a fresh configure with native tests prints no Meson
  warning. The RmlUi wrap warning does not reproduce on a fresh configure. A
  dedicated `q4dm1` load logs no lazy pre-cache warning; `burn_misc_sm` and the
  `explosion_deform3` stage are genuine retail data gaps and keep their warnings;
  dedicated program-path lines now end. Shipped `.cm` contents were decoded by
  name although Quake 4 wrote them through a shifted table, so vehicle, fly, shot
  and item clips loaded as the wrong contents; see
  [collision contents names](../dmap-compilation.md#collision-contents-names-6-november-2026).
  New coverage: the T-junction fixture checks the indexed hash against the
  original bin scans under Clang ASan+UBSan and MSVC, and 30 seeded mutations of
  AAS tactical sections load safely. Closed with
  [AddressSanitizer gameplay](../core-runtime-refinements.md#addresssanitizer-gameplay-6-november-2026):
  with `/INFERASANLIBS:NO` and explicit `/MD` runtime libraries an MSVC ASan
  build links every module. A dedicated 16-load tour, SP combat on the rebuilt
  #209 map, `dmap` of `hub2` and the #209 map, tactical generation, and all
  malformed and fuzzed AAS inputs ran with no report. Linux ASan gameplay was
  not run (system-drive space).
- [x] **CORE-05 — P1, implementation and qualification: safe compiled geometry.**
  The historical `hub2` 36,635,340-index failure is repaired, not an outstanding
  request to raise the 16,777,216-index safety bound or redesign the surface format.
  [T-junction sliver repair](../dmap-compilation.md#sliver-multiplication-in-t-junction-repair-31-october-2026)
  reduced the supplied map to 298,438 triangles with a 153,000-index largest
  surface on the recorded Windows build. The compile produces collision and
  navigation data, loads into SP gameplay and saves. Optimizer zero-area rejection
  has separate Windows/Linux evidence. The
  [silhouette scratch repair](../dmap-compilation.md#silhouette-edges-on-large-surfaces-1-november-2026)
  preserves all 78,794 edges in the large pipe surface, removes the previous
  `MAX_SIL_EDGES` warnings and retains small-surface behavior. Production fixtures
  and runtime stencil views are recorded; the traceability table records the
  reporter's successful rebuild confirmation.
  Remaining: complete bounded-memory rendering, collision and actual AI behavior
  qualification, and investigate other diagnostics individually. Successful AAS
  generation and map entry alone do not prove navigation or whole-map parity.
  Track #209's separate excessive compile time on the supplied `airdefense1` and
  `core1` maps. The reporter confirms eventual completion, with two days reported
  for `airdefense1`; the maps' increased explicit subdivision is a profiling lead.
  Confirm the completed-run command/build and `hidef2kbc72` asset identity, then
  measure stage timings and memory against stock assets and profile the slow pass.
  The earlier log ending in global T-junction repair does not establish that the
  whole delay occurs there or that the earlier `hub2` fixes regressed. See the
  [5 November evidence](../dmap-compilation.md#airdefense1-and-core1-slow-compile-report-5-november-2026).
  Closed 6 November. Profiling the supplied #209 maps against the retail
  packages found passes that grew with the square of a curve's triangles. dmap
  scanned per-plane groups, crowded vertex bins and growing triangle lists once
  per triangle, and the AAS leaf merge tested every portal plane against every
  portal point. Indexes, list tails and a bounds test fix each pass
  ([evidence](../dmap-compilation.md#compile-time-on-dense-patches-6-november-2026)).
  The supplied `airdefense1` now compiles in 4-5 minutes (138-198 s geometry,
  64 s AAS, 1.18 GB peak) and `core1` in about 3 (1.75 GB). Six stock maps give
  byte-identical `.proc` files and four identical AAS files, and stock
  `airdefense1`'s AAS fell from 692 s to 58 s. Its rebuilt map and the supplied
  one load in SP with valid navigation, render, and give tactical AI cover.
  Shipped collision files now decode their clip contents as Quake 4 wrote them
  ([collision contents names](../dmap-compilation.md#collision-contents-names-6-november-2026)).
  Compiler diagnostics such as `BuildOptTriangles: couldn't locate opposite`
  are kept unchanged. #209 itself stays open for the reporter to confirm on a
  published build.
  7 December: thin slab cells (brush entities and patches) gave gravitational
  and ledge splits a separating portal unbounded along the slab. The leaf merge
  then missed a tree reference and freed a node still in use, which crashed
  Horde's `aasEnsure` on q4dm7, q4dm8 and q4dm10. Splits now clip by the
  planes above the node, and merged nodes are freed only after the tree has
  been repointed. The `aas_compiler_contract.py` contract and its opt-in
  `--runtime` check guard both
  ([evidence](../aas-compiler.md#thin-cells-and-the-leaf-merge-7-december-2026)).
- [x] **CORE-06 — P2, implementation and qualification: AAS tactical generation.**
  Complete cover/lean/corner/pinch/vantage generation or retain an explicit
  rebuilt-map limitation; path/swim compilation already exists. Test stock/custom
  rebuilt data and actual AI consumers, including malformed or absent tactical
  data. These compiler gaps remain independent of the map-editor pause.
  Closed 6 November ([evidence](../aas-compiler.md#tactical-features)): the AAS
  compiler places cover, lean, look-over and corner features after optimization,
  reproducing the rules of Quake 4's own generator, and `runAASTactical`
  regenerates them on existing files. On the retail geometry of all 28 shipped
  `aas32` files it reproduced 7,333 of 7,422 retail features (98.8%), each with
  retail's flags and normal; `core2`, `convoy1`, `convoy2`, `network2` and
  `storage2` match exactly. Each area now lists only its own features, unlike
  retail's modulo-1024 bucket quirk. A fully rebuilt `airdefense1` (242
  features) loads in SP, and spawned tactical AI take cover at the same spot as
  on retail data. The loader rejects truncated or negative sections and drops
  inconsistent spans or indexes with a warning; 30 seeded mutations all load
  safely. Pinch and vantage come only from `info_tactical_feature`, as in Quake 4.
- [ ] **CORE-07 — P1, implementation and qualification: one game module.**
  Merge the single-player (`src/game/`) and multiplayer (`src/mpgame/`) game
  trees into one tree and one library that the engine loads for either mode,
  without changing either mode's behaviour, campaign saves, the network
  protocol or any demo format. Contract and evidence:
  [unified game module](../unified-game-module.md).
  Progress, 24 November: implemented. `src/game/` is the only game tree and
  builds `game_<arch>`; the engine passes the mode in `gameImport_t` (API 64)
  and still reloads the library when the next session needs the other mode.
  Real differences are runtime gates (`gameLocal.isMultiplayer`,
  `gameLocal.IsMultiplayerMode()`, `idModeCVar`). Every save and message
  serializer matches its original tree; two merged constants that would have
  changed campaign saves are guarded. On Windows x64: base and Awakening saves
  cross-load with the pre-merge build, older saves behave as before, both
  builds join each other in network play, retail 1.4.2 network demos and
  cross-build MVDs play, and one process switches campaign, network play and
  campaign again. Packaging, staging, CI and the test suite expect the single
  module; staging and the Windows installer remove the retired
  `game-sp`/`game-mp` files.
  Progress, 25 November: Linux x64 builds `game_x64.so`, which exports only
  its entry points. The dedicated smoke and all 22 client-demo checks pass.
  Linux and Windows restore each other's campaign saves with identical object
  tables. One process switches campaign, network play and campaign again, and
  the dynamic loader shows the module finalised and loaded fresh at each
  change. The Linux ARM64 cross build passes the workflow's ELF and export
  checks, the stage validator and packaging, and its dedicated smoke passes
  under qemu. The Android build produces `libgame_arm64.so`, and its release
  APK passes `verify_android_apk.py`. To link, the APK needed a scratch fix for
  a GLES renderer link break on main that is not part of this item. macOS was
  not run: no Apple hardware here, and the hosted lanes need a push.
  Also 25 November: every official map against the pre-merge build: 42
  campaign maps, and 49 multiplayer maps in each listed game type, on servers
  and listen clients. The A/B found eleven places where merged text had
  reached the other mode. They are now gated and pinned by
  `unified_game_mode_parity_contract.py`. Since then, campaign saves match the
  old build byte for byte apart from the documented server-info keys and
  fields neither build initialises. Every map logs the old build's warnings
  exactly, and server and client entity lists match on every multiplayer case.
  Third review, 25 November: every cvar and console command compared with both
  old trees, and five hunk-by-hunk reviews of the merge (three for the
  campaign, two for network play, including its menus with no map loaded and
  the single-player-only sources now compiled into it). No difference in
  gameplay, saves, the wire format or anything visible; seven minor ones
  (debug prints, a cheat's vehicle branch, load-time work) are now gated to the
  mode whose library had them. Five recovered game regressions had failed since
  the merge, hidden because their suite already failed before it; they pass
  again. The mode cvars now follow the mode even where a platform keeps the
  module's image loaded across a mode change (macOS keeps any image with
  thread-local variables). The in-game updater retires the old split modules,
  and a mod that still ships only those gets a console warning. A mode change
  no longer reports the mode cvars as declared twice. Rechecked against the
  pre-merge build: six campaign maps, eight server cases and a listen server
  log the same warnings and hold the same entities and saved object tables.
  Remaining: the macOS build and smoke; an Android emulator or device run; a
  human session across both modes. Follow-ups once closed: keep one
  loaded library across a mode change, and remove the engine's workarounds for
  the split (the multiplayer menu cvars it declares for the campaign module).
  Fourth check, 28 November: the tree, build, loader, packaging, updater,
  launch generator and tests hold no split-module assumption beyond four
  stale descriptions, now corrected. The campaign, network play and campaign
  switch in one process has a checked-in smoke,
  `tools/tests/game_mode_switch_smoke.py`, which passes on Windows x64.
  openPR06 (PREY, always one library) has no merge technique to adopt. It
  never reloads its module between modes, which is the first follow-up here.
  Found and fixed the same day (user decision): a mode cvar's value survived
  a mode change, so a listen server started after the campaign or from the
  main menu kept the campaign's `pm_usecylinder 0` (box collision) and
  archived it, where a dedicated server used the cylinder. The pre-merge build
  did the same. The value now follows the mode until the player sets it, and
  an archived default is read as that default, which repairs affected configs.
  The campaign no longer saves the box it follows, so the config keeps only a
  value the player set
  ([unified game module](../unified-game-module.md#fourth-check-28-november-2026)).

## TOOL completion checkpoints

**Estimate: 100%; 4/4 tasks closed.** Work resumed on 6 November 2026 and the
[level editor](../level-editor-modernization.md) now authors, builds and plays
Quake 4 maps. It stays labelled experimental; the legacy Radiant source remains
unbuilt and separate, and the UI visual editor is a separate UI-06 obligation.
macOS, a preview platform, is qualified through its own evidence gate.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| TOOL-01 — Closed | Docked, tabbed and resizable panels with persisted layout; 3D plus top/front/side wireframe views and quad; per-map camera and view state; static entity models; typed inspector from entityDef `editor_*` declarations; source-linked diagnostics; all labels fit in 12 languages at 720p, 1080p and 2160p; GL and Vulkan. | — |
| TOOL-02 — Closed | Lossless brushDef3/patch adapters; grid, snap, move, turn, scale and texture lock; one undo step per gesture or tool; groups, layers, prefabs, duplicate, reference-repairing rename; bounded background asset index; all 543,372 retail primitives round-trip. | — |
| TOOL-03 — Closed | Sandboxed child-process builds with progress, cancel and linked diagnostics; outputs published only after a whole successful build; isolated play client; editor state kept; authored and stock maps built and played with AI on the rebuilt navigation. | — |
| TOOL-04 — Closed | Fault-injected storage and builds, external-edit detection, atomic saves, recovery, randomized undo/redo, renderer switch and resized restart, Windows and Linux runs, declared latency budgets met; the old restart label defect no longer reproduces. | — |

## TOOL task evidence and acceptance

- [x] **TOOL-01 — P2, implementation: complete the map workspace.** Build on the
  existing transactional document service and source preview. Add docking,
  orthographic views/camera persistence, richer entity/model previews, typed
  properties and linked diagnostics. Qualify localized responsive layouts, native
  input/high DPI and desktop backends. This is not restored MFC Radiant.
  Closed 6 November ([workspace](../level-editor-modernization.md#milestone-4-the-docked-workspace-tool-01),
  [evidence](../level-editor-modernization.md#qualification-evidence-6-november-2026)):
  Panels dock left, right or (Problems) under the views, two to a
  dock as tabs, resize and persist in `editorExperimental_layout`. Top, front
  and side wireframes drawn through the GUI device context join the 3D view,
  alone or as a quad; each map's cameras, view mode, grid, texture lock, layers
  and selection persist. Point entities show their static models, loaded
  within a per-frame budget; the inspector types properties from entityDef
  `editor_*` declarations and refuses ill-typed values, and validation links
  each problem to its entity or primitive. Every label fits in all 12
  languages at 1280x720, 1920x1080 and 2538x1312 in two layouts (the first
  runs found wrapping in nine languages). OpenGL and Vulkan pass the workspace
  phase, including a renderer switch and a resized restart; input is driven
  through engine events into the workspace GUI, and a physical pointer and
  keyboard pass remains the owner's hands-on check.
- [x] **TOOL-02 — P2, implementation: geometry and asset authoring.** Add lossless
  brush/patch adapters, grid/snapping/transforms, texture locking, one undo action
  per gesture, layers/groups/prefabs and safe rename/reference repair. Make asset
  indexing asynchronous and bounded. Test cancellation, mixed selections, large
  maps and preservation of untouched source.
  Closed 6 November ([geometry](../level-editor-modernization.md#milestone-3-geometry-and-asset-authoring-tool-02)):
  Lossless `brushDef3`/patch adapters rewrite only changed numbers;
  all 543,372 primitives of the 79 retail maps serialize byte for byte and every
  valid one survives locked transforms (five degenerate retail brushes are
  reported). Move, turn, scale and snap act on mixed selections with per-face
  texture lock; grouped transactions make each gesture or tool one undo step,
  and a cancelled gesture restores the exact revision. `func_group` groups,
  `editor_layer` layers, prefabs that rename collisions and keep their links,
  duplicates whose links follow the copies, and renames that repair `target`,
  `bind` and entityDef-declared references. Asset names are indexed a bounded
  slice per frame, with cancellation and size limits. On a 20,000-brush map,
  turning 5,000 brushes and 1,000 entities is one 146-227 ms step.
- [x] **TOOL-03 — P2, implementation: build and play workflow.** Integrate dmap/AAS
  progress, cancellation and source-linked diagnostics with an isolated play
  sandbox and editor-state restoration. Preserve previous playable output on
  failure. Consume CORE-05/CORE-06 compiler capabilities and qualify stock/custom map
  round trips and AI use of rebuilt data.
  Closed 6 November ([build and play](../level-editor-modernization.md#milestone-5-build-and-play-tool-03)):
  Builds run the dedicated server as a child process (SDL3, or
  `posix_spawn` where the Linux dedicated server has no SDL3) against a sandbox
  save path; `com_compilerOutput` keeps `.proc`/`.aas` there. Progress, cancel
  and diagnostics are mapped through `idMapFile::Resolve`'s renumbering to the
  source brush. Outputs replace the previous set only after a whole successful
  build, with rollback; leaks, errors, timeouts, cancels and hung compilers
  leave it untouched. Play starts an isolated client with the sandbox as its
  profile while the editor keeps its state. A room authored only with editor
  commands built (navigation with 5 areas and 8 reachabilities) and its
  marines walked about 200 and 150 units around a pillar; stock `airdefense1`
  was edited, rebuilt (1,170 areas, 242 tactical features) and played with
  tactical AI taking cover. Two engine defects found on the way are fixed: a
  leak in a map whose folder was not beside the engine aborted `dmap`, and the
  dedicated server then hung in shutdown.
- [x] **TOOL-04 — P2, qualification: authoring reliability.** Cover forced I/O
  failure, external edits, atomic saves, recovery, repeated undo/redo, renderer
  switches and Windows/Linux/macOS workflows. Declare startup/edit/selection/view
  latency budgets. Keep the known unbuilt legacy Radiant defects distinct from
  the supported experimental workspace and the separate UI visual editor.
  Reproduce and fix workspace labels disappearing after full video restart on
  GL/Vulkan; Vulkan reactivation helping one run does not close both backends.
  Closed 6 November ([qualification](../level-editor-modernization.md#milestone-6-qualification-tool-04)):
  Fault-injected storage covers short writes, sync, backup and
  promotion failures and conflicts (2,938 document checks), and build staging
  and promotion failures roll back; external edits are detected while a map
  is open; 2,000 randomized edits and gestures undo to the original bytes.
  The workspace phase covers a renderer switch, a resized restart, view state
  across a client restart and the declared budgets on `airdefense1`: startup
  6 s, edit 100 ms, selection 16 ms, view drawing 16 ms at the 95th percentile
  and validation 250 ms, all met on both backends. Windows is qualified end to
  end; Linux passes the native suites under GCC and Clang sanitizers and the
  build-and-play phase on a GCC build under Xvfb; macOS is qualified through the platform evidence gate.
  The restart label defect no longer reproduces with the old or the new
  editor on either backend. Legacy Radiant defects stay recorded as unbuilt
  source, apart from this editor and the UI visual editor.
