# Desktop platforms and packaging

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [platform support](../platform-support.md), [Deck QA](../steam-deck-qa.md),
[Linux ARM64 evidence](../linux-arm64-signoff-evidence.md),
[macOS policy](../macos-support-matrix-policy.md), [macOS evidence](../macos-signoff-evidence.md),
[content pack distribution](../content-pack-distribution.md).

## PLAT completion checkpoints

**Estimate: 55%; 0/5 tasks closed.** Existing build/package work and supported
desktop paths earn credit. Hosted CI, software graphics and community reports
remain narrower than final-package physical-device signoff.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PLAT-01 — Partial | Linux x64/Deck platform implementation, hosted compositor paths and scoped stock/runtime evidence exist. | Physical GNOME/KWin/wlroots, Deck LCD/OLED and game/desktop modes; input/audio hotplug, suspend, displays and reported pacing. |
| PLAT-02 — Partial | Linux ARM64 builds, packages and assetless client/dedicated CI exist. | Physical desktop-GL hardware SP/save/MP, audible sound, input/display recovery and accepted archive-bound signoff. |
| PLAT-03 — Partial | Windows ARM64 native build/stage and assetless dedicated startup exist. | Automated client/renderer/audio startup first; then hardware SP/MP/save/controllers and package checks. |
| PLAT-04 — Partial | macOS arm64 bundle/build/provider work, hosted startup and community gameplay reports exist. | Floor/current OS, both package variants, Finder/DMG/copied app, signing/Gatekeeper, symbols and physical display/input/audio/gameplay matrix. |
| PLAT-05 — Partial | Apple renderer/backend policies and compatibility repairs documented. | Current hardware reproduction of rendering/context/MSAA/VBO/module behavior; MoltenVK separately; explicit package/architecture/backend decisions. |

## PLAT task evidence and acceptance

- [ ] **PLAT-01 — P1, qualification: Linux x64 and Steam Deck hardware breadth.**
  Broaden physical GNOME/KWin/wlroots/SteamOS, Wayland/XWayland, audio/input hotplug,
  suspend/resume, HiDPI/display and package coverage. Execute the Deck hardware
  checklist across available LCD/OLED/game/desktop modes and Steam Input routes.
  Its engineering implementation is already present; hosted compositor/WSLg tests
  cannot substitute for its remaining physical-device checks. Retain the specific
  CachyOS/RTX 3070 pacing report until matching evidence closes it.
- [ ] **PLAT-02 — P1, qualification: Linux ARM64 promotion.** Use physical
  desktop-GL-capable AArch64 hardware for native-Wayland SP/save-load, MP peers,
  packaged dedicated/client, audible audio, input and display recovery. Bind the
  accepted reports to exact candidate archive/runtime hashes under the existing
  evidence policy before changing the preview release tier.
- [ ] **PLAT-03 — P1, implementation and qualification: Windows ARM64 client.**
  Add automated client startup/renderer/audio evidence, then real-hardware SP/MP,
  save/load, controllers and package checks using available GL/Vulkan drivers.
  Native build/stage and assetless dedicated startup already exist and do not
  establish client support.
- [ ] **PLAT-04 — P1, qualification: macOS arm64 release evidence.** Use real Apple
  hardware/compliant Apple-hosted workflow at the documented macOS 11 floor and
  latest supported public macOS. Qualify both published package variants, SP/MP,
  dedicated scope, Retina/displays, input/audio, Finder/terminal/DMG/copied-app
  discovery, signing/notarization/Gatekeeper and matching symbols. Run the existing
  full Signoff/CollectResults validators before first-class claims. Legacy evidence
  schema companion-SHA fields must describe the in-tree source identity.
- [ ] **PLAT-05 — P2, investigation and qualification: Apple renderer and
  packaging decisions.** Recheck historical points/pixels/letterbox, failed
  context/MSAA preferences, VBO workaround cost and module transitions on current
  hardware. Qualify MoltenVK separately; retain its translation-layer description.
  Intel/universal2/Rosetta publication, removing the Metal-bridge package, native
  Metal and retiring comparison backends require explicit policy and evidence
  decisions; an old plan is not authorization to change the current release matrix.

## PKG completion checkpoints

**Estimate: 92%; 4/6 tasks closed (16 November 2026).** PKG-01 to PKG-04 are
implemented and proven on local candidates; their release-workflow steps first
run with the next release. PKG-05 needs that release's measurements; PKG-06's
updater is implemented (#227), its key generated and the signing secret set;
it waits for an in-place update between two signed releases. Evidence:
[implementation status](../content-pack-distribution.md#implementation-status-6-november-2026),
[updater](../content-pack-distribution.md#implementation-16-november-2026).

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PKG-01 — Closed | Rootless per-platform update archives, Windows `-symbols.zip`, `content-packs.json`, release-note pack status, localized missing/mismatched-pack report (12 languages), patch releases refuse bulk changes; `verify-update` and `verify-identity` proved on consecutive Windows candidates and wired into the release job. | None. |
| PKG-02 — Closed | `content_packs.json` drives engine, Meson, packagers, installer, verifiers and Android; pak0/pak1/pak2 split, and since 28 November the Awakening's own client-only, non-bulk `pak3.pk4` (11.7 MB, in update and full archives; [the Awakening's pack](../content-pack-distribution.md#the-awakenings-pack-28-november-2026)); packs built once per release and reused by source digest; `-text` checkout makes Windows and Linux packs identical; client-only packs `PURE_NEVER` and optional on servers; retired packs skipped and deleted. | None. |
| PKG-03 — Closed | Software DXT decode for renderers without S3TC; 51/51 packs accepted with every area resident on GL, GL software decode and Vulkan; atlases and `core2` metadata trimmed (pak1 267.5 → 96.4 MB); `waste` re-baked; loadscreen format decided: keep TGA + DDS. | None. |
| PKG-04 — Closed | Content generations, overlays pak4–pak9 (pak3 is the Awakening's pack) rebuilt from changed files with the base kept byte-identical from the generation's blobs, size budget, generation bump folding; one-file fix shipped as a verified 153 KB overlay. | None. |
| PKG-05 — Implemented, measurement open | Installer downloads only missing or different bulk packs, SHA-256 and release URL compiled in; AppImages embed `gh-releases-zsync` information and publish `.zsync`; itch.io declined. | Measure update downloads for each channel on the next release (maintainer decision, 6 November). |
| PKG-06 — Implemented, first in-place update open | In-game updater under the recorded constraints (#227): Ed25519-signed `openq4-update.json` with the key compiled in, compiled release URL, WinHTTP / system libcurl, staged `.update/` swapped by `openQ4-updater` after exit with backup and rollback, per-user installs only; macOS, AppImage, Flatpak, Snap, Android and development builds get the release page. Native, helper and manifest-tool tests. The manifest keeps `packs` to `pak0`-`pak9`, the only names 0.15.0's updater accepts there, and lists language packs (`zpak_*`) under `language_packs`, which 0.15.0 ignores; the manifest-tool test checks the generated manifest against 0.15.0's rule (5 December). | Key generated and `OPENQ4_UPDATE_SIGNING_KEY` set (16 November). Update the first signed release in place to the next one on Windows and Linux (only builds carrying the key trust it). |

## PKG task evidence and acceptance

- [x] **PKG-01 — P1, implementation: update archives and content-pack status.**
  Every Windows and Linux package has a rootless `-update` archive without the
  bulk packs, and the Windows PDBs moved to `-symbols.zip`. `content-packs.json`
  is published with each release, the notes gain a Content Packs section, and
  the startup report for a missing or mismatched client-only pack is localized.
  A release with the previous release's major.minor refuses a changed bulk pack.
  Local Windows x64 candidates: full 841.8 MB, update 54.0 MB, symbols 88.3 MB;
  `verify-update` reproduced all 394 files of candidate B from A plus B's update
  archive (395 of C with C's changed standalone `pak1.pk4`), and
  `verify-identity` matched five archives to the manifest. The release job runs
  both before publishing.
- [x] **PKG-02 — P1, implementation: split pak1 by change rate and audience.** Done
  in `849a65032` and later. pak0 gained `liquid_lab` and the script overrides,
  pak1 holds light grids and pak2 loadscreens; the generated table drives every
  consumer. Packs are built once per release and reused by source digest; WSL
  and Windows build identical pak0. `content_pack_split_smoke.py`: a dedicated
  server with only pak0 hosts `mp/q4dm1`, and a joining client keeps pak1 and
  pak2 off the pure list and lights the map from its packed grid. The engine
  skips and names unlisted `pakN.pk4`; the installer deletes them.
- [x] **PKG-03 — P1, decision and implementation: ship only what the runtime reads.**
  Renderers without S3TC decode pack atlases on the CPU, so no renderer needs
  the loose TGAs, which pak1 no longer carries (96.4 MB).
  `lightgrid_pack_load_test.py` accepts all 51 packs with every area resident on
  OpenGL, OpenGL with `r_lightGridSoftwareDecode 1` and Vulkan. `waste` was
  re-baked with the shipped settings; its v4 loose grid had lit nothing. The
  maintainer kept TGA + DDS loadscreens (6 November): DDS-only would have saved
  455 MB but needed an engine change, because retail TGAs share 69 of the 70
  names, and would compose wide-screen backgrounds from DXT1.
  `loadscreen_format_audit.py` showed every reader on GL and Vulkan at normal and
  reduced texture quality from the release packs.
- [x] **PKG-04 — P2, implementation: overlay packs.** pak1 and pak2 record content
  generation 1. `overlay-plan` declares an overlay for files changed since the
  generation, within `overlay_budget_bytes` (25 MB), and proposes a new
  generation past it or for removals; `generation-bump` folds overlays. A
  one-file loadscreen fix shipped as a 153 KB `pak3.pk4`, verified at startup
  and read in place of pak2's copy, with pak2 rebuilt to its published MD5.
- [ ] **PKG-05 — P2, implementation: delta-aware channels.** Implemented: AppImages
  carry `gh-releases-zsync` update information and publish `.zsync` files; the
  Windows installer keeps a current pack, uses one beside `setup.exe`, or
  downloads it from the release URL with the SHA-256 compiled in. The itch.io
  channel was declined. Remaining exit: measured update downloads for one
  release on each channel, taken on the next release by the maintainer's
  choice; the installer's download path is first compiled and run there.
- [ ] **PKG-06 — P3, decision: in-game updater and content storage.** Decided
  6 November 2026: plan an in-game updater, built under the recorded
  constraints (signed manifest and compiled release URL, platform HTTPS client,
  helper-process replacement, per-user installs, Sparkle deltas on macOS,
  whole-APK Android). Bulk sources stay in Git with this decision. Implemented
  16 November 2026 for #227 ([design](../content-pack-distribution.md#implementation-16-november-2026)):
  the Updates button and a startup check in release builds read the latest
  release's signed manifest; Windows and Linux installs download, verify, stage
  and hand over to `openQ4-updater`, which swaps the files after the game exits
  and restarts it. The key was generated and its workflow secret set on
  16 November. Remaining exit: updating the first signed release in place to
  the next one on Windows and Linux, since only builds carrying the key trust
  its signatures.
