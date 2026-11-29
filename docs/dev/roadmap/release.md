# Release qualification and completion rules

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

## REL completion checkpoints

**Estimate: 55%; 0/4 tasks closed.** Since 23 November 2026 one frozen package per
candidate runs the matrix in [release qualification](../release-qualification.md):
`release_qualification.py` hashes every file, proves the runtime is exactly the
release archive's, binds it to its commit and re-checks it around every case,
keeping every attempt. Candidate C1 (`174cb31a4`) was rejected for losing
players' multiplayer settings; C2 (`8016bc922`) failed audio output recovery,
which exposed streams starving under slow frames (fixed in `5b8f32617`); C3
(`7fc884a87`) passes the Windows x64 matrix.
Tests on different revisions still do not combine into an accepted package, and
this update promotes no release or support tier.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| REL-01 — Partial | Release-configuration Windows x64 candidates built from a frozen commit, packaged and frozen. On C3 (and C2): package layout, dedicated server, dedicated and listen-server multiplayer on all 20 stock MP maps (GL and Vulkan), all 29 stock SP maps on both renderers (in each Vulkan sweep one renderer's `mcc_2` capture fell in the map's scripted opening fades), the 31-stage campaign chain, campaign saves, Quake 4/Awakening switching, SP save/load and demo, pack reports, localization, a clean install and an upgrade over a 0.15.0 profile and save. C1's upgrade run found three settings defects, also in 0.15.0, fixed in `8016bc922`. | The same matrix on Linux x64/Steam Deck, macOS, Linux and Windows ARM64 and Android packages; multiplayer demos (MVD) in the matrix. |
| REL-02 — Partial | Engine-capture and diagnostic infrastructure, scoped visual/audio evidence and human-review procedures exist. C2 and C3 each wrote 49 contact sheets of every stock map's opening view on Vulkan beside OpenGL at the same viewpoint; the runner lists each review and records the reviewer's verdict (`record-human`). | The reviews themselves: matched visual acceptance from those sheets, actual motion/latency, audible sound, accessibility and VR comfort on physical devices with required permissions. |
| REL-03 — Partial | On C3 (and C2): cold and warm starts, start after generated-cache damage, resize and renderer restarts, a Vulkan relaunch, pause, slow motion, map change and clean shutdown; GL and Vulkan soaks of 16 stops with a `vid_restart` (process memory within 1.14 times); network loss and reconnect, IPv6; Vulkan startup recovery; effects across map changes and restores; audio output interruption, layout changes and the low-memory trim (C2 failed it: streams decoded on job workers refilled one buffer a frame and underran under slow frames, since 0.14.1; fixed in `5b8f32617`, C3 passes all 34 checks). C3's first OpenGL soak was ended by two machine-wide GPU resets (Windows LiveKernelEvent 141) from another process: the OpenGL client has no context-reset handling and exits without a message. | OpenGL recovery from a GPU reset (no `ARB_robustness` handling); device and surface loss, an unplugged audio device, background/suspend and high-DPI on real hardware, and every other platform. |
| REL-04 — Partial | Withdrawal policy, release-status page, curated unreleased material and support/promotion validators exist. Package checks run per candidate: provenance, exact archive, layout, symbols (C1 found the renderer and updater PDBs missing from the Windows symbols archive, fixed in `be420c1ad`) and signing (every Windows image unsigned). Upgrade notes cover the settings fix. | A signed Windows package or a stated decision against one; the promotion decision for the proven subset, with the support and capability matrices updated with it. |

Completion order for the selected release:

1. Freeze the intended supported subset, exclusions, source and package identities.
2. Run functional and lifecycle checks on those packages, retaining failures and
   rerunning affected configurations after fixes/restaging.
3. Obtain the physical/human evidence required by that subset; do not infer it from
   synthetic tests, hidden runs or unrelated historical packages.
4. Update acceptance/support records and player release notes together; promote only
   the proven subset. Optional/deferred features do not block unrelated support.

## REL task evidence and acceptance

- [ ] **REL-01 — P1, qualification: exact final-package matrix.** Build with
  project Meson wrappers/presets and restage current engine/renderer/game modules
  into `.install/`. Run SP, MP listen/client and dedicated roles against installed
  original assets, including campaign/mode transitions and save/demo cases.
  Record both passed and failed configurations, source/build identities and logs;
  no stale staged package or menu-only run qualifies gameplay.
  Use complete Git history for release version/save-layout generation; the current
  shallow-history rejection protects against erroneous legacy build-1 stamps.
  Test both clean installs and upgrades with existing archived CVars/configs,
  bindings, saves and mod selections. Qualify any default/config migration without
  erasing player choices merely to make upgraded installs match fresh defaults.
  Progress, 23 November: the [release qualification](../release-qualification.md)
  runner and `release_profile_runtime.py` run this matrix on one frozen package.
  Windows x64 candidate C1 lost players' settings (multiplayer-only settings
  dropped by `seta`'s missing archive flag, the multiplayer menu's 21 settings
  declared after the configs, the Failed Transfer default model; fixed in
  `8016bc922`); C2 and C3 pass. Other platforms are not run.
- [ ] **REL-02 — P1, qualification: visual and human evidence.** Use engine
  `screenshot` render-target captures and matched viewpoints/time. Perform actual
  motion, input latency, audible sound, accessibility and VR comfort checks on
  appropriate devices. Default to windowed tests. Fullscreen and input control
  require the project's specific prior user permission; never substitute OS
  screen capture or silently infer permission from a historical test plan.
  Progress, 23 November: C2's and C3's sweeps wrote matched Vulkan/OpenGL
  contact sheets of every stock map; the human reviews are listed in the matrix
  and not done.
- [ ] **REL-03 — P1, qualification: lifecycle and failure matrix.** Cover cold/warm
  starts, assets/cache failures, long sessions, map/campaign/mode changes, network
  loss/reconnect, saves/demos, device/surface/audio loss, resize/high DPI, pause/
  slow motion, background/suspend, shutdown and renderer/module recovery. Verify
  bounded resources, fallback and user-visible error behavior without lowering
  gates to turn historical failures green.
  Progress, 23 November: C3 passes the software lifecycle, soak, network,
  audio and renderer-recovery cases on Windows x64 (C2's audio failure exposed
  stream starvation, fixed in `5b8f32617`). A machine-wide GPU reset ended the
  OpenGL client without a message: GL has no context-reset recovery.
  Real-hardware loss, suspend and high-DPI remain.
- [ ] **REL-04 — P1, documentation and promotion: close only proven scope.** Keep
  published downloads distinct from current-source features. Record withdrawals
  in the shared release-status policy, player status page and historical notes;
  exclude them from version/changelog baselines without deleting evidence.
  Reconciliation on 23 October 2026 restores 0.13.2 as latest and marks 0.14.0
  withdrawn; 0.14.1 replaced 0.13.2 as the latest release in November 2026, and 0.15.0 replaced
  0.14.1 later that month. Update
  this roadmap, UI acceptance registers, support/capability matrices and curated
  release notes together. State hardware/backend exclusions, upgrade/reinstall
  requirements and opt-in defaults. Use the existing renderer promotion token,
  platform evidence validators, signing/symbol/licensing/package checks. A scoped
  local implementation pass, synthetic device or archived branch is not product
  acceptance. Record a deliberate exclusion when a feature will remain deferred.
  Progress, 23 November: candidates carry provenance, exact-archive, layout,
  symbols and signing checks; the symbols gap is fixed (`be420c1ad`) and C3's
  seven PDBs match their images. Windows packages are unsigned. Promotion is the
  project owner's decision.
