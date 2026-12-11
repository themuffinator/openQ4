# Android and mobile rendering

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [Android build and packaging](../android-build.md),
[port integration and credits](../android-gles-integration.md),
[standalone host](../../../mobile/android/README.md).

## AND completion checkpoints

**Estimate: 70%; 1/5 tasks closed.** Onboarding, touch and several lifecycle
repairs are already integrated; they are not all still archived. S25 and emulator
checks are bounded evidence, not the complete Adreno/Mali/API/lifecycle matrix.
The Quest flavor is integrated, with emulator and test-runtime evidence only.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| AND-01 — Closed | Phone/emulator scope, startup ownership, UI-thread binding, background handling, Back/cutouts and touch controls repaired; S25 save/touch/audio checks exist; host-owned orientation and the portrait thumb deck pass a mid-match emulator rotation; the per-orientation layout editor, suspension save, multiplayer resume/reconnect and Quest flavor package checks pass native/JVM and emulator probes. | None; S25 hardware checks pass (layout, portrait, suspension save, background kill/restore, multiplayer reconnect, editor by hand). Residuals moved to AND-02/AND-04. |
| AND-02 — Partial | The device harness and S25 (Adreno 830, API 36) campaign pass cold and warm: real level transitions, save/load, audio residency, storage, thermal and per-model budgets. | S25 sustain and multiplayer phases; audible and gamepad/mouse/keyboard checks; Mali and API-floor devices. |
| AND-03 — Partial | Verified package repair/import, localized setup, settings return, control/interface setup and save/log export implemented; scoped device round trips pass. | Release-signing continuity; removable-storage volume placement and SAF direct-FD in-place PK4 reading (#274); cloud/removable providers; interrupted-process recovery; physical setup/accessibility and upgrade matrix. |
| AND-04 — Partial | Touch presets, UI/text sizing, an opt-in portrait orientation, retained safe areas, HUD safe-area and thumb-deck positioning and the per-orientation layout editor exist. 27 November: interface-variant selector (AND-04.1) and 48 dp touch reach (AND-04.2). 8 December: full touch menu coverage across all 29 dedicated touch `.rui` documents (Marine/Strogg/Awakening, Load/Save, Chapters, Arena, Demos, Credits, Multiplayer/Player Setup, Join/Create Server, MP Welcome/Escape/Buy/Summary, Keyboard, Preset Check, all Settings) plus menu-level overlays (Mods, Updates, Objectives) and loading `TAP TO CONTINUE` (AND-04.3), touch choice-popup drag/fling, slider/scroll disambiguation, 500 ms long-press tooltips, family-aware prefetch, and mobile-fitting `SCREEN`/`CONTROLS` rows with `view.gamepad` gating (AND-04.4); qualified by `openq4-ui-retained-touch`, runtime unit tests and live 360 dp phone/landscape/tablet SP and MP captures. | AND-04.5 fresh/saved device-class profile matrix and AND-04.6 physical device qualification (finger play, IME/Bluetooth peripherals, cutouts/gesture bars/folds/multi-window); device-based GLES presets and limits; raised weapon control over portrait readouts; stock GUIs in portrait. |
| AND-05 — Partial | The archived Quest change (`65aa9bd88`) is integrated with refresh-rate, performance-level, thermal and frame-thread services; the `-Popenq4Quest` release APK with its generated headset manifest passes `verify_android_apk.py --variant quest`, and the emulator plays Air Defense 1 in stereo on the test runtime (12 November). | On a headset: installation/assets, stereo gameplay, controller/UI interaction, comfort, session recovery and sustained thermal/refresh budgets; distribution decision. |

## AND task evidence and acceptance

- [x] **AND-01 — P1, integration: recover onboarding, controls and lifecycle work.**
  Review archived Android changes for touch controls (`486ecf735`), diagnostics/
  lifecycle (`3ce244cda`), background tic sleep (`819846f5d`), cutouts (`20766e8d1`),
  launcher/localized data preflight (`ba6d3af2e`, `c5845ca2d`, `2f1d2d681`) and
  emulator support (`023f0eeee`, `1484195c4`). Preserve newer release signing,
  verification, notices, existing usable assets during failed extraction and the
  retained UI. Accept each integrated feature independently with recovery tests.
  Select an explicit ABI/API/device/flavor matrix before integration. Current
  Meson/Gradle admit ARM64 phones and a separate debug-only x86_64 emulator
  package. Both use exact library/asset allowlists and coordinated native
  metadata; Quest still needs its own staging and variant checks.
  The [diagnostic emulator recovery](../platform-recovery-review.md#android-diagnostic-emulator-recovery-20-october-2026)
  passes native/package builds, phone regression checks and silent SP save/load
  and MP movement/release on a current GLES3, 16 KiB x86_64 image. The API 24
  image tested exposes only GLES2 and is rejected before installation. Engine
  captures exposed touch/HUD overlap and corner-hit issues; the recorded follow-up
  APK fixes them for the default landscape layout and passes fresh SP/MP probes.
  Full editable/portrait layouts retain their separate acceptance.
  Preserve matching SDL/native versions, 16 KiB
  alignment, certificate identity and licensing. Reject test-runtime/debug payloads
  from published APKs; toolchain/API bumps require their own qualification.
  Stage-one archived-change review and explicit phone/emulator/Quest scope matrix
  are complete in the [recovery review](../platform-recovery-review.md). Feature
  integration, flavor verification and physical-device qualification remain open.
  The [single-window startup/fatal handoff](../platform-recovery-review.md#android-window-ownership-19-october-2026)
  is repaired and passes Windows/Linux production-method checks and the matching
  ARM64/API 24 cross-build. The [S25 check](../platform-recovery-review.md#s25-startup-data-path-and-upgrade-check-19-october-2026)
  reaches Storage 1, captures the opening scene and writes a save; restoration
  exposes a retained-UI thread-binding failure. The
  [engine-thread binding repair](../platform-recovery-review.md#android-ui-engine-thread-binding-19-october-2026)
  passes native Windows/Linux checks. The subsequent
  [S25 restore round trip](../platform-recovery-review.md#s25-original-save-restore-round-trip-20-october-2026)
  loads the original Storage 1 save, writes/reloads another save and exits
  cleanly on the recorded timer/GUI-repair APK. The later export APK also
  [restores a copy from its backup ZIP](../platform-recovery-review.md#s25-exported-save-restore-20-october-2026),
  saves/reloads again and exits normally. Broader campaign/lifecycle behavior
  retains its own device gates.
  [Background audio/input and SP resume](../platform-recovery-review.md#android-background-audio-and-single-player-resume-19-october-2026)
  now run before SDL blocks and return live SP behind the pause menu. Native
  Windows/Linux recovery controls and both builds pass. The S25 touch check
  below also passes audible background/resume and paused SP return; sustained
  suspension, process death and resumed network sessions remain unqualified.
  [Background timer recovery](../platform-recovery-review.md#android-background-timer-recovery-19-october-2026)
  adds 100 ms background waits and bounded catch-up at every Android timescale;
  production Windows/Linux cadence, freeze and shutdown checks pass. Physical
  power/suspension and resumed network sessions remain unqualified.
  [Back and fatal-console controls](../platform-recovery-review.md#android-back-and-fatal-console-controls-19-october-2026)
  now route Android Back through menu/pause navigation, accept a single touch
  owner with release/cancellation rules and use density-scaled error controls.
  Native/JVM recovery checks and both platform builds pass; physical touch,
  gesture, readability and cutout qualification remain required.
  [Cutout/configuration recovery](../platform-recovery-review.md#android-cutout-and-configuration-recovery-19-october-2026)
  now keeps the actual SDL surface clear of camera cutouts and retains the
  remaining child system/IME insets. Windows/Linux host checks and exact debug
  package verification pass; real rotation/density/input and portrait work remain.
  [Gameplay touch recovery](../platform-recovery-review.md#android-gameplay-touch-recovery-20-october-2026)
  now integrates the standalone vector controls with independent usercmd motion,
  preserved quick taps, touch-driven weapon selection and contact cancellation.
  Windows/Linux behavioral checks, both native builds and exact APK checks pass;
  the debug S25 updates preserve all six existing save files. Scripted
  gameplay/save round trips and physical move/look/fire, tap/hold weapon
  selection and background/resume audio pass on the recorded S25 builds.
  The full editable layout/portrait contract and setup integration remain open.
  [Portrait and orientation ownership](../platform-recovery-review.md#android-portrait-thumb-deck-and-orientation-ownership-8-november-2026)
  add section 13.6's thumb deck and stop SDL's window creation from replacing
  the landscape lock with `FULL_USER`; portrait is an Interface setup choice.
  Native/JVM checks and a silent emulator probe (`--mode rotate`) pass a
  landscape-portrait-landscape turn mid-match with movement, fire and save/load.
  Physical portrait play and the per-orientation layout editor remain.
  The [touch layout editor, suspension save, network resume and Quest flavor checks](../platform-recovery-review.md#android-touch-layout-editor-suspension-save-network-resume-and-quest-flavor-checks-9-november-2026)
  close the remaining implementation. Section 13.6's editor moves, resizes,
  fades and hides each control per orientation, reachable from setup and the
  game's Settings > Controls; single player is saved as `Suspended` when it
  leaves the foreground, so CONTINUE survives process death; a multiplayer
  client reconnects after a stay the server did not survive; and Android
  audio now resumes in multiplayer, where the session's resume never ran.
  `verify_android_apk.py --variant quest` and `-Dandroid_headset=true` give
  AND-05 its flavor-aware package checks. Native, JVM, C++/Java placement and
  retained-UI checks pass, and the emulator probes (`--mode lifecycle`,
  `--mode resume`) pass the layout record, background save, `am kill` and
  restore, and reconnect/keep-alive against a dedicated server.
  [On the S25](../platform-recovery-review.md#s25-physical-checks-9-november-2026)
  the same checks pass on hardware: the edited landscape layout, portrait play
  with the thumb deck, the `Suspended` save, Android's background kill and an
  exact restore, a 57-second multiplayer stay that reconnects past the dropped
  channel's disconnects, and the editor driven by hand (which found and fixed
  taps pinning controls). Closed 9 November 2026. Human-finger portrait play
  and the raised weapon control over the armour readout move to AND-04;
  audible resume and Adreno/Mali breadth stay with AND-02; Quest device work
  is AND-05.
- [ ] **AND-02 — P1, qualification: real Adreno/Mali gameplay.** Cover the API floor
  and current Android, ES3 capability differences, stock SP/MP, saves, map/campaign
  transitions, materials/shadows/ETC2/EAC, cold/warm caches, audio and touch/gamepad/
  mouse/keyboard. Exercise focus, suspend, low memory, process death, rotation,
  density and cutouts. Retain thermal, memory, storage and sustained frame budgets.
  Include compressed input, pending decode, retained CPU PCM and uploaded OpenAL
  residency together. Qualify Android's own OpenAL provider/capabilities rather
  than inheriting desktop provider assumptions; depend on AUD-03/CORE-03 limits.
  [Device harness and S25 campaign](../platform-recovery-review.md#android-device-qualification-s25-10-november-2026):
  `android_device_qualification.py` drives stock play through setup's
  debuggable-only `diagnostic_launch`, with no OS input. On the S25 the campaign
  passes cold and warm. It plays `hangar1` to `mcc_landing` through the levels'
  own end triggers, loads `airdefense1`, `convoy1` and `process1` fresh, and
  restores a `process1` save exactly. Five stages hold about 60 fps;
  `process1` is render-bound at 27 fps (AND-04 presets). Thermal status stays
  at 0 and PSS peaks at 2.83 GB. Android's OpenAL Soft through OpenSL keeps
  decoded PCM in OpenAL only, at most 253 MiB of sample data on `mcc_landing`.
  [`android-device-budgets.json`](../android-device-budgets.json) holds the
  per-model limits. Still open: the phone's sustain and multiplayer phases
  (interrupted), audible and gamepad/mouse/keyboard checks, and Mali and
  API-floor hardware.
  [Quit abort fixed](../platform-recovery-review.md#android-quit-abort-13-november-2026)
  (13 November): quitting through `exit()` ran libhwui's static destructors,
  which destroyed the HWUI worker pool's mutex under its threads and aborted
  every quit. Android now leaves with `_exit()` once shutdown is done, and the
  emulator smoke fails on any native abort in the engine's process.
- [ ] **AND-03 — P1, implementation and qualification: player setup and upgrades.**
  Finish scoped-storage onboarding, retail-pak validation, localized insufficient
  space/extraction/retry messages, accessible logs and save backup/export. Validate
  interrupted onboarding, APK upgrades and signing-certificate continuity. Keep
  proprietary retail data outside the APK. Optional SigmaTouch/host dependencies
  require a compatible distribution licence, not merely an available licence.
  The [extracted-package repair](../platform-recovery-review.md#android-extracted-package-repair-18-october-2026)
  now verifies a bounded per-file manifest on every launch and atomically repairs
  missing/truncated/mismatched files behind `.ready`. Windows/Linux production-
  Java tests cover interruption, replacement failure, low-space preflight and
  save preservation; a real 810 MB package passes selective repair. Full engine
  PK4 checks remain enabled. Broader provider acceptance and release-signed
  device-upgrade evidence keep AND-03 open. Android now preserves the host's
  data directory when retail
  packs are absent, with production Android/desktop selection tests. An S25
  debug APK update preserves save bytes, and the original Storage 1 save now
  passes a device restore/resave/reload round trip on the recorded timer/GUI
  package. The current export APK also passes an exported-save restore/resave/
  reload check; release certificate-continuity qualification remains required.
  [Early native diagnostics](../platform-recovery-review.md#android-early-diagnostic-path-19-october-2026)
  now share the host's save/log directory, with production native/JVM recovery
  checks on Windows/Linux and both platform builds. The S25 now records a
  successful installed-data check and exports its earlier native logs through
  the system picker; broader device diagnostics remain open.
  The [retail verifier backend](../platform-recovery-review.md#android-retail-verifier-backend-19-october-2026)
  now checks the complete required set, engine-compatible checksums and every
  entry's payload, with optional/language findings, bounded progress and
  cancellation. The local retail set passes; the setup entry point below now
  invokes it for imports and installed-data checks.
  The [document import backend](../platform-recovery-review.md#android-document-import-backend-19-october-2026)
  now copies granted provider streams through verified temporary files, preserves
  existing destinations on failure and resumes from completed archives. Host
  recovery and provider-adapter checks pass. The setup entry point below connects
  picker/grant ownership and localized recovery; physical provider acceptance
  remains open.
  The [localized setup entry point](../platform-recovery-review.md#android-language-and-data-setup-19-october-2026)
  now connects language selection, the system folder picker, read-only persisted
  grants, verified import/check, bundled-file preparation and explicit SP/MP
  launch. Progress/cancellation and retry preserve completed archives; native
  storage ownership blocks setup until the game actually exits. Four resource
  sets and Windows/Linux pipeline checks cover this increment. Release signing
  continuity and
  physical provider/lifecycle/accessibility/visual acceptance remain open.
  [Settings re-entry](../platform-recovery-review.md#android-settings-return-21-october-2026)
  now opens setup without ending the native game and returns to the same session.
  Two emulator handoffs preserve map/save state; desktop visibility and
  native/JVM recovery controls pass. Physical navigation on the new APK remains
  unqualified, and storage operations still require the game to finish closing.
  [Touch controls setup](../platform-recovery-review.md#android-controls-setup-21-october-2026)
  adds Default/Compact/Left-handed presets, size/sensitivity controls, a live
  look-speed test and detected-controller information. Drafts stay separate
  from applied settings, which reach the engine at startup/foreground entry.
  Native/JVM, negative controls and two emulator handoffs pass. Physical setup
  interaction, controller behavior and full editor/portrait acceptance remain.
  [Interface setup](../platform-recovery-review.md#android-interface-setup-21-october-2026)
  previews the section 13.2 viewing profiles with independent UI and text size.
  Each Apply reaches `ui_retainedScale`/`ui_retainedTextScale` once at
  foreground entry, so later in-game size changes survive a return. JVM/JNI,
  native parser and mutation checks pass, and the emulator drives the page from
  Apply to the engine. Physical S25 interaction and the in-game Interface
  settings page remain open.
  The [save and log export flow](../platform-recovery-review.md#android-save-and-log-export-20-october-2026)
  now prepares bounded ZIPs with per-file integrity records and copies them to
  new documents chosen through the system picker. It preserves original saves,
  includes release setup diagnostics and holds native storage ownership until
  provider cleanup completes. Localized cancellation/retry, Windows/Linux
  production-Java tests and exact APK packaging cover this increment. S25
  picker exports to Downloads pass independent ZIP/manifest checks with all six
  original save files unchanged; a copy from the ZIP restores on that same
  package. Cloud/removable providers, interrupted-process recovery and release
  signing continuity remain open.
  **Removable storage & in-place SAF PK4 reading (11 December 2026, #274).**
  Keep `AndroidManifest.xml` free of broad `EXTERNAL_STORAGE` /
  `MANAGE_EXTERNAL_STORAGE` permissions (`android_setup_flow.py`), while
  eliminating internal-storage duplication on microSD-equipped handhelds and
  phones in two coordinated steps: (1) expose Android's zero-permission
  removable app-specific volumes (`Context.getExternalFilesDirs(null)` /
  `Context.getExternalCacheDirs()`) in setup so copied retail archives,
  extracted `PackageStorage` overlay packs (`baseoq4/`), and generated caches
  (`fs_cachepath`) can live on a mounted SD card while small private saves,
  configs, and logs stay on internal `getFilesDir()/saves`; and (2) add
  in-place read-only PK4 mounting from the existing persisted
  `ACTION_OPEN_DOCUMENT_TREE` grant by opening seekable local/SD `.pk4`
  descriptors via `ContentResolver` (`ParcelFileDescriptor` /
  `AssetFileDescriptor`) and passing read-only FDs to native
  `idFileSystemLocal`, falling back cleanly to the verified copy flow for
  non-seekable/cloud document providers and recovering cleanly when a card is
  unmounted or a grant is revoked. Gate: JDK host storage/setup/import tests,
  native FD-backed PK4 checksum/read/fallback unit tests, preserved
  no-`EXTERNAL_STORAGE` manifest assertion, and physical removable-SD device
  qualification.
- [ ] **AND-04 — P2, implementation and qualification: mobile UI and defaults.**
  Qualify touch targets, keyboard entry, safe areas, HUD/menu scaling, bindings and
  overlay configuration. Select mobile presets from device results; explicitly
  handle GLES feature limits rather than assuming desktop temporal/post parity.
  The retained menus now keep their text and controls inside the window's
  [safe area](../ui/retained-screens.md#the-windows-safe-area-1-november-2026)
  while their bands and backdrops run full-bleed (`LAY-016` partial), and
  the Remastered HUD's edge readouts follow the same
  [safe area](../ui/remastered-hud.md#the-windows-safe-area-2-november-2026);
  cutout, gesture-bar, fold and multi-window qualification on devices
  remains. In portrait the Remastered HUD's bottom readouts now rise above the
  touch thumb deck while the overlay is active, and **Landscape and portrait**
  on the Interface page opts into turning the device; stock GUIs in portrait,
  the Touch HUD preset as a whole and readouts behind a raised weapon control
  remain; the S25 (19.5:9) shows the weapon control over the armour readout
  too, and human-finger portrait play moved here from AND-01.
  Mobile defaults, 10 November: the [hardware-range audit](../ui/performance-presets.md#hardware-range-audit-10-november-2026)
  uses the S25's AND-02 results. A phone in the 12 GB class keeps the
  Performance ceiling with a 1080p-class scene (85% on the S25 instead of 50%),
  smaller phones a 720p-class scene, phones with at most 4 GiB the shadowless
  Low Power, and a detected cap stays at the preset's 60 on a 120 Hz panel.
  This is policy from one device: a Mali phone, a mid-range phone and a fresh
  first launch on the S25 still have to confirm it.
  **Mobile interface variant (plan, 27 November).** The retained interface
  gains a touch variant for phones, tablets and handhelds that keeps every
  function players expect; the VR variant and headset detection belong to the
  VR track. Work items, each with its acceptance gate:
  - **AND-04.1 Interface-variant selector (shared with the VR variant).** One runtime
    variant (`desktop`, `touch`, `vr`) and device class from SDL3 signals, the
    VR session and `ui_interfaceVariant`, switching live; view sources and an
    engine query. Gate: native resolver/latch/source tests and a headless
    client resolving each forced and automatic case.
    [Contract](../ui/interface-variants.md).
  - **AND-04.2 Touch fundamentals across the retained menus.** 48 dp hit
    regions by reach (INP-007) for a finger and in the touch/VR variants, on
    top of release activation, 8 dp cancel, 500 ms long-press tooltip pinning,
    drag lists, choice-popup drag and momentum fling, slider vs. vertical-scroll
    disambiguation and tab swipes. Gate: native reach, choice-scroll, slider
    and long-press tests (`openq4-ui-scrollbar-runtime`,
    `openq4-ui-choice-scroll-runtime`); device finger checks remain physical.
  - **AND-04.3 Dedicated touch layouts (implementation & desktop verification
    complete 8 December).** Every retained screen adapts cleanly in physical dp
    from 360 dp portrait phones to landscape phones and tablets with authentic
    Marine, Strogg and Awakening framing
    ([contract](../ui/interface-variants.md#the-touch-variant)): all 29
    dedicated touch `.rui` documents (Marine/Awakening `game`, `controls`,
    `audio`, `system`; `mp_preferences`, `msgbox`, `presetcheck`, `keyboard`;
    Marine/Strogg/Awakening `loadgame` and `savegame`; `chapters`, `arena`,
    `demos`, `credits`; `multiplayer` with 3D Player Setup, `joingame`,
    `createserver`, `mp_welcome`, `mp_escape`, `mp_buy`, `mp_summary`),
    menu-level touch overlays (Title with Mods and Updates, Pauses with
    Objectives, Single Player, Campaigns, Difficulty, Settings, Restart screens,
    Arena Pause) with family-aware prefetch, and loading `TAP TO CONTINUE`
    (`#str_233410` across all 12 languages). Gate: generator `--check`,
    `openq4-ui-retained-touch` and the full retained native suite, plus live
    OpenGL captures across 360 dp portrait phone, landscape phone, tablet, SP
    and MP.
  - **AND-04.4 Device-fitting rows (implementation & desktop verification
    complete 8 December).** Mobile `SCREEN` hides desktop window/resolution/
    multiscreen/display-mode rows and wrappers (focusing `V-Sync` first with
    zero landscape 2-up grid gap); touch `CONTROLS` orders `TOUCH`/`CONTROLLER`/
    `AIM` first, leads `TOUCH` with `ON-SCREEN CONTROLS`, hides mouse-only and
    keyboard-only rows without those peripherals and gates key-binding tabs on
    `view.keyboard || view.gamepad`. Gate: `openq4-ui-retained-controls`,
    `openq4-ui-retained-touch`, `settings_menu_coverage.py` and live phone/
    landscape captures.
  - **AND-04.5 Device-class defaults.** Text size starts from the device class
    (phone, tablet, handheld) once, never over a saved choice. Gate: a fresh
    and a saved profile on each class.
  - **AND-04.6 Device qualification.** Human-finger use, IME/on-screen keyboard
    entry, Bluetooth keyboard/mouse switching, cutouts, folds and multi-window
    on phones and tablets; the in-engine first-run interface prompt for touch
    devices without Android's setup. Physical devices only.
- [ ] **AND-05 — P2, integration and qualification: standalone Quest.** After
  VR-01/AND-01, qualify real installation, assets, stereo gameplay, controller/UI
  interaction, comfort, session recovery and sustained refresh/thermal budgets.
  Decide sideload/store packaging policy. Keep emulator/test-runtime results
  separate from headset support and x86_64 emulator builds separate from publication.
  Require AND-01's flavor-aware package verification and VR-06 lifecycle tests.
  Integrated 12 November ([evidence](../platform-recovery-review.md#meta-quest-flavor-integration-12-november-2026)):
  the archived change's Android loader, ES session binding and GLES
  presentation sit on the current renderer, and its sRGB decode draw now
  invalidates the GLES program and texture caches. Where the runtime offers
  them, the engine also chooses the refresh rate (`vr_refreshRate`), holds the
  CPU/GPU level (`vr_performanceLevel`), reports thermal limits and names the
  frame thread. Gradle `-Popenq4Quest=true` packages `com.darkmatter.openq4.quest`
  with a manifest generated from the phone's, and its release APK passes
  `verify_android_apk.py --variant quest`. On the x86_64 AVD the test runtime,
  which only the emulator's debug APK may carry, runs Air Defense 1 in stereo
  with a head turn, the 90 Hz request, sustained-high levels and a thermal
  report (`android_emulator_smoke.py --mode vr`). This is emulator evidence
  only: every qualification point above still needs a headset, and the
  packaging policy a decision.
