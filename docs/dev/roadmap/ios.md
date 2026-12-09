# iOS, iPadOS and visionOS

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [rebelancap/openQ4-ios](https://github.com/rebelancap/openQ4-ios)
(GPL-3.0; release 1.2.0, 27 November 2026), the
[iOS port integration inventory](../ios-port-integration.md),
[platform support](../platform-support.md),
[macOS VM workflow](../macos-vm-testing-workflow.md).

Requested 3 November 2026. An external port already runs openQ4 on iPhone and
iPad (iOS 16+) and on Apple Vision Pro (visionOS 2.5+), and it is published and
tested. It plays the story campaign with saves, the Arena Campaign and openQ4
multiplayer, with touch, gyro and controller input. On Vision Pro it adds a
window mode and a stereoscopic, world-locked 3D screen. It uses the Vulkan
renderer through a static MoltenVK, SDL3 and OpenAL Soft. Porting from it is
preferred to a fresh implementation. It is not part of this repository.

Its structure determines the work:
- It pins openQ4 `v0.15.0` (`0fc858e6e`) in `UPSTREAM.pin` and keeps upstream
  pristine. Main has since moved about 300 commits, including the unified game
  module (CORE-07).
- It applies 33 engine patches, six game patches and four SDL patches with
  `patch --fuzz=0`. The largest are the Vulkan backend's timers, live swapchain
  extent and stereo present (0019, 180 KB) and the SDL3 backend's input, text,
  mouse, safe-area and screen changes (0005, 90 KB).
- An Objective-C/Swift app shell (`ios/shell`, `ios/shell-visionos`) adds a
  checksum-verified `q4base` import that fixes file-name case, settings, data-only
  mods, Siri intents, audio sessions, diagnostics and four localized languages.
- It builds with Xcode, xcodegen and CMake scripts. iOS loads no code outside
  the signed app, so the renderer and both game modules link statically.

Every item follows the project rules: Meson stays the primary build, SDL3 stays
the platform layer, game-library changes land in `src/game`,
displayed text goes through the language tables, and the port's author is
credited in `AGENTS.md`, `README.md` and the release notes when code lands.

## IOS completion checkpoints

**Estimate: 68%; 0/6 tasks closed.** Twelve integration rounds landed the
shared Vulkan/mobile diagnostics, static Vulkan renderer mode, unified engine
thread adoption, Apple platform layer, SDL 3.4.18 Apple patches, Meson Apple
cross-build tooling, `mobile/apple/` iOS/iPadOS and visionOS shells, shared
`STEREO3D_EXTERNAL_PANEL` seam, 12-language Apple localization, unsigned CI
workflow, IPA/bundle verifiers, licenses, player guides, and IOS-05 device
checklist validator — all verified by Windows x64 MSVC, Linux GCC, and live
Vulkan runs. All six tasks remain open pending author consultation (IOS-01),
macOS/Wayland runs (IOS-02), hosted `macos-15` Xcode CI builds (IOS-03/04),
physical Apple hardware reports (IOS-05), and signed sideload release
publication (IOS-06). No external build or user report is accepted as evidence
for an integrated openQ4 Apple-mobile package.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| IOS-01 — Partial decision work | Every engine, game and SDL patch classified and mapped to main; build, layout (`mobile/apple/`), unified `game_arm64.dylib` + static Vulkan renderer, and non-commercial sideload decisions implemented and documented ([inventory](../ios-port-integration.md)). | Consult the author; the maintainer accepts or amends the proposed decisions. |
| IOS-02 — Partial | Shared engine batches landed with native & live Vulkan tests: OpenAL latched errors, every master slot, one save notice, liquid/sound-world map shutdown, mapped-module game state, Vulkan pipeline-cache checkpoint, submit timing + recreate accounting + pass trace (`openq4-vulkan-diagnostics-core`), POSIX fatal-signal backtrace, `SDL_CreateWindow` reason, menu def read, empty-glyph names, feedback-capture refusal reasons, after-present window reconcile, shared in-world screen touch, `OSListingCache.h`, host audio ducking + safe-area diagnostics + touch HUD insets (`openq4-host-mobile-services`), and managed-update policy (`openq4-apple-platform-policy`). | Remaining high-risk render-pass trimming (`0019-D`) if needed; macOS, Android-device, Linux timing and Wayland runs of the landed batches. |
| IOS-03 — Partial | Static Vulkan renderer mode (`-Dstatic_renderer_vk=true`, verified live on Windows x64 with zero `renderer-*.dll`), unified `Sys_AdoptEngineThread()` (`openq4-engine-thread-adoption`), `TARGET_OS_IPHONE` layer in `src/sys/macos/`, `openq4_profile_ios.cfg`, 4 zero-fuzz SDL 3.4.18 Apple patches + Meson cross-build tooling (`openq4-apple-mobile-build-contract`), `mobile/apple/shell/` (onboarding, atomic retail 1.4.2 import, data-only mods, `openq4://` deep links, App Intents, `AVAudioSession` ducking, unified `openq4::touch::MotionState` touch/gyro overlay, `NSUserDefaults` settings, `openq4-apple-mobile-core`, `openq4-apple-touch-bridge`), SDL3 UIKit hooks, and all 12 `.lproj` localizations (`openq4-apple-localization-contract`). | Live execution of `.github/workflows/apple-mobile-build.yml` on `macos-15` Xcode runners for `iphoneos-arm64` / `iphonesimulator-arm64` and simulator gameplay boot. |
| IOS-04 — Partial | Shared `STEREO3D_EXTERNAL_PANEL` / `r_stereoExternalPanel` renderer seam (`VulkanStereoPanel.h`, `RenderSystem_vr.cpp`, `vk_VRPresentation.cpp`, `PlayerView.cpp`, `Com_DeferTeardownWhile3D`, `openq4-vulkan-stereo-panel`, verified live on Windows x64 Vulkan with decoupled 1920x1080 targets and SBS capture), `mobile/apple/shell-visionos/` (SwiftUI `@main`, dedicated + layered foveated CompositorServices Metal compositor, window-park blackout curtain, front-stage spatial audio), `mobile/apple/project.yml`, `Info-visionos.plist`, and `openq4-apple-visionos-contract`. | Live execution of `.github/workflows/apple-mobile-build.yml` on `macos-15` with visionOS SDK (`xros-arm64` / `xrsimulator-arm64`) and xrOS simulator verification. |
| IOS-05 — Not started (tooling ready) | Contributor hardware qualification validator (`tools/apple/validate_ios_qualification_report.py`, `openq4-ios-qualification-validator`) and runbook ([checklist](../ios-device-qualification-checklist.md)) landed; zero integrated physical-device evidence yet. | Physical iPhone, iPad (60 Hz and ProMotion), and Apple Vision Pro reports bound to exact integrated build hashes covering campaigns, Awakening, Arena, portable save cross-loads, desktop MP, touch/gyro/controller/rumble, audio/thermal/Jetsam, and 3D comfort. |
| IOS-06 — Partial; optional P3 | Non-commercial sideload IPA packager (`package_apple_ipa.py`), bundle verifier (`verify_apple_bundle.py`), unsigned CI workflow (`.github/workflows/apple-mobile-build.yml`), third-party notices in `LICENSES/`, player guides ([iOS](../../user/ios-setup.md), [visionOS](../../user/visionos-setup.md)), and honest `Not published` rows in [platform support](../platform-support.md). | Maintainer distribution/signing integration in `manual-release.yml`, evidence-earned support tier promotion after IOS-05, and `README.md` bullet once packages ship. |

## IOS task evidence and acceptance

- [ ] **IOS-01 — P2, decision and integration plan: adopt the port.** Contact the
  port's author and agree how they take part. Inventory every overlay patch,
  shell file and build script, and class each one:
  - a platform-neutral fix that belongs on main for every platform (for
    example zip seek caching, OpenAL error latching, live swapchain extent and
    pipeline-cache checkpoints, missing BC texture support, `vid_restart` under
    a renderer module, in-world GUI touch, rumble);
  - an Apple platform layer;
  - port-only behaviour to drop or redesign.

  Map each patch to the current main, which has moved well past `v0.14.000`:
  portable saves (Q4-06), retained UI, the safe area and the renderer modules.
  Record the decisions:
  - **Build.** Use Meson cross files for the engine, renderer and game
    libraries, with a generated Xcode app target for the shell, or
    justify another split.
  - **Repository layout.** Place the shell and Apple assets under
    `mobile/apple/` (or as `docs/dev/source-layout.md` decides) and the SDL
    patches under `subprojects/`.
  - **Static modules.** Decide how static linking coexists with the dynamic
    game-module and renderer-module contract.
  - **Distribution.** Choose sideloaded IPAs or a store submission. The game
    modules stay under the Quake 4 SDK EULA, so distribution is free and
    non-commercial.

  Gate: the inventory and decisions are documented, and the author has been
  consulted.
- [ ] **IOS-02 — P2, integration: shared engine fixes first.** Land the
  platform-neutral patches from IOS-01 one by one, rebased onto main. Each needs
  its own test or reproduction, and each must show that Windows, Linux, macOS
  and Android are unchanged or improved. In-world GUI touch and the touch-look
  model should serve Android too (AND-01, AND-04), not become a second
  implementation. Reconcile the port's save handling (its payload-v3 GUI shapes,
  stamp and refusal patches) with Q4-05, Q4-06 and Q4-07 instead of carrying a
  separate reader.
  - 29 November 2026, first batch, credited to the port's author. Landed: one
    "Game Saved" notice (game 0003); no liquid query without a map, and the
    sound world's pointer taken back at map shutdown (game 0005); multiplayer
    menu state, buying decls and the crosshair material cleared for a module
    that stays mapped (game 0006, 0007); the browser asks and accepts every
    master slot while authorization stays on slot 0 (0024); OpenAL drains
    latched errors, deletes rather than leaks a failed filter and latches a
    real failure (0012); the Vulkan pipeline cache is checkpointed on the main
    thread after a quiet period (0021); fatal signals print a backtrace where
    `<execinfo.h>` exists (0036); `SDL_CreateWindow` failures name SDL's
    reason (0005-M). The port's save-stamp table, rumble envelope, zip seek
    cache, BC-texture and vid_restart patches are dropped or redesigned, as the
    inventory records.
  - Evidence, Windows x64 (`.install` staged from that build, retail 1.4.2
    assets): `mp_master_smoke.py` passes, with its new check that a master in
    `net_master1` answers `NETScan` while `net_master0` has nothing behind it.
    `game_mode_switch_smoke.py` passes (game_sp, game_mp, game_sp in one
    process). A save, a render-demo recording, `disconnect` and `playDemo` on
    `game/airdefense2` (Vulkan) and `game/airdefense1` (GL) finish cleanly
    with no OpenAL error, with sound running through OpenAL Soft's wave writer.
    A 45 s Vulkan run logs `pipelines created since the last checkpoint`
    mid-map. The source contracts `network_ipv6_support.py` and
    `mp_match_series_live_transaction_contract.py` pass; the latter's
    map-shutdown harness now counts the sound-hook release. Linux:
    `posix_signal.cpp` compiles against glibc with the backtrace enabled. Not
    yet run: macOS and Android runtimes of this batch, and a Linux
    fatal-signal run.
  - 29 November 2026, second batch, credited to the port's author. Landed:
    the main menu copies `player_marine_mp_ui` without precaching its media,
    returning a decl it parsed to unparsed so the game's level-load lookup
    still caches it (0010); a TTF face that rasterises no pixels for a
    covered printable letter names those letters (0018); the post-process
    skip warning names why a Vulkan feedback capture was refused, with counts
    (0019-E); the Vulkan window poll runs again after the present, when the
    frame has closed, for window-driven surfaces only, one attempt per window
    size (0019-C, `VulkanWindowReconcile.h`).
  - Evidence, Windows x64: `openq4-vulkan-window-reconcile` (9 checks:
    adoption after the present, one attempt for a surface that keeps its own
    extent, re-arming on a new size, minimized and open-frame cases) passes.
    A visible 640x480 Vulkan window, muted with input off, resized twice from
    outside with `SetWindowPos`, rebuilds its swapchain once per size, as
    before the change; a first version that polled every surface rebuilt
    twice, because SDL's size lags the driver's OUT_OF_DATE by a frame, and
    is what limited the poll to window-driven surfaces. The menu no longer
    loads the 19 crosshair materials the def names (71 to 53 decls loaded
    before the first map). Save, render demo and `playDemo` runs on GL,
    Vulkan and Vulkan with `r_vkRenderThread 1`, the menu runs and
    `game_mode_switch_smoke.py` log no glyph warning, no refused capture, no
    OpenAL error and no fatal error, with the TTF atlases built. Not yet run:
    a Wayland resize, which is the case the poll exists for.
  - 29 November 2026, in-world screen touch (game patch 0001, redesigned and
    shared with Android, credited to the port's author). A quick, still tap on
    the Android look area (within the tap slop, under 350 ms) publishes one
    screen tap through `Sys_SetTouchScreenTap` and the read-only
    `in_touchTapX`/`Y`/`Seq` cvars. In single player the game casts its focus
    ray from the eye through that point instead of the crosshair, after VR's
    fingertip touch, and clicks the world screen the ray focused this tic,
    button down then up a tic later (`ScreenTouchCore.h`). A tap asserts no
    button, so a miss does nothing and never fires; a focus lingering from
    the crosshair is not clicked. `touchTap <x> <y>` publishes the same tap
    for scripted checks; `in_touchWorldScreens 0` turns it off.
  - Evidence, Windows x64, hidden Vulkan client on `game/airdefense2`, eye
    48 units in front of the live lift call `func_elevator_3_gui3`: turned
    25 degrees so the crosshair misses, taps at x = 0.3, 0.4 and 0.5 press the
    screen with its cursor at 0.25, 0.53 and 0.78 across it and run its
    `changefloor "2" ; activate` command; the mirrored tap logs no screen in
    reach; facing it, a centre tap presses it the same way.
    `openq4-screen-touch-core` (27 checks: NDC, the centre identity, signs and
    angles, the press sequence, stale and overlapping taps), the extended
    `AndroidTouchControlsTest` (a tap at its touch-down point, no tap for a
    drag that returns, a held touch, a control or a cancelled touch) and
    `android_touch_controls.py` (a production look tap reaches the engine
    once, as NDC, with no fire) pass, as do `game_mode_switch_smoke.py` and
    a save and render-demo run. Not yet run: an Android device or emulator
    with a finger.
  - 29 November 2026, case-recovery directory listings (patch 0011,
    redesigned, credited to the port's author). `OSListingCache.h` keeps one
    listing per directory for the letter-case recovery a case-sensitive
    filesystem (`fs_caseSensitiveOS 1`: Linux, macOS, Android, iOS) runs at
    every missed loose open, guarded by a mutex for the loading threads and
    shared read-only once built. Only directories outside the writable roots
    (`fs_savepath`, `fs_cachepath`, `fs_homepath`, `fs_devpath`) are kept, so
    generated-cache writes and off-thread renames need no invalidation; the
    filesystem clears it at start and shutdown and when a kept directory
    gains a subdirectory, and a write or remove drops its own directory.
    `OpenOSFile`'s last fallback now uses it rather than `ListOSFiles`, whose
    six-entry cache was shared unguarded with the loading threads.
    `com_showLevelLoadTimes 1` reports listings made and reused;
    `fs_cacheDirectoryListings 0` turns it off.
  - Evidence: `openq4-os-listing-cache` (24 checks: exact spelling first,
    folded and missing names, missing directories, uncached roots, Forget,
    Clear, root matching, and four threads looking up while the main thread
    clears and forgets) passes on Windows and under ThreadSanitizer in WSL.
    Windows x64 with `fs_caseSensitiveOS 1` forced, `game/airdefense2`: a map
    load made 1714 listings without the cache and 85 with it (1629 reused),
    loading the same 1386 images with no warning; load times on this shared
    machine varied too much between identical runs to compare.
    `filesystem_case_segments.py` pins the new shape, and
    `game_mode_switch_smoke.py`, the level-load, write-path and pure-pack
    contracts and a screen-tap run pass. Not yet run: the timing on Linux or
    a device, where each listing also stats every entry.
- [ ] **IOS-03 — P2, implementation: iOS and iPadOS client.**
  - 9 December 2026: Landed static Vulkan renderer mode (`-Dstatic_renderer_vk=true`),
    unified `Sys_AdoptEngineThread()` across all eight thread-affinity owners,
    `TARGET_OS_IPHONE` support in `src/sys/macos/`, `openq4_profile_ios.cfg`, four
    zero-fuzz SDL 3.4.18 Apple patches (`subprojects/packagefiles/sdl3/apple/`),
    Meson cross-build + dependency scripts (`apple_mobile_cross.py`,
    `prepare_apple_mobile_deps.sh`, `build_apple_mobile.sh`), `mobile/apple/shell/`
    (retail 1.4.2 atomic onboarding, data-only mods, injection-safe `openq4://`
    deep links, App Intents, `AVAudioSession` ducking, UIKit touch + CoreMotion
    gyro unified through `openq4::touch::MotionState`, `NSUserDefaults` settings),
    SDL3 Apple UIKit hooks, and all 12 `.lproj` localizations.
  - Evidence (Windows x64 MSVC + WSL Linux GCC): `openq4-apple-mobile-core`,
    `openq4-apple-touch-bridge`, `openq4-engine-thread-adoption`,
    `openq4-apple-platform-policy`, `openq4-host-mobile-services`,
    `openq4-apple-mobile-build-contract`, `openq4-apple-localization-contract`,
    and live Windows x64 static-Vulkan (`builddir-ios-static-vk`) runs on
    `game/airdefense2` pass. Remaining: hosted `macos-15` Xcode CI builds for
    `iphoneos-arm64` / `iphonesimulator-arm64` and simulator gameplay boot.
- [ ] **IOS-04 — P2, implementation: visionOS window and 3D mode.**
  - 9 December 2026: Landed shared `STEREO3D_EXTERNAL_PANEL` / `r_stereoExternalPanel`
    renderer seam (`VulkanStereoPanel.h`, `RenderSystem_vr.cpp`, `vk_VRPresentation.cpp`,
    `PlayerView.cpp`, `Com_DeferTeardownWhile3D` in `Common.cpp`), `mobile/apple/shell-visionos/`
    (SwiftUI `@main`, CompositorServices dedicated + layered `render_target_array_index`
    foveated Metal compositor, window-park blackout card, front-stage spatial audio),
    `mobile/apple/project.yml`, `Info-visionos.plist`, and asset catalogs; interaction
    limits documented in [visionOS setup](../../user/visionos-setup.md).
  - Evidence (Windows x64 MSVC + WSL Linux GCC): `openq4-vulkan-stereo-panel`,
    `openq4-apple-visionos-contract`, and live Windows x64 Vulkan runs on
    `game/airdefense2` (`r_stereo3D 1` SBS capture and decoupled 1920x1080
    `r_stereoExternalPanel 1`) pass cleanly. Remaining: hosted `macos-15`
    visionOS SDK CI builds (`xros-arm64` / `xrsimulator-arm64`) and xrOS
    simulator verification.
- [ ] **IOS-05 — P2, qualification: Apple devices.** Use real iPhone,
  iPad (60 Hz and ProMotion) and Apple Vision Pro hardware. Contributor report
  validator (`tools/apple/validate_ios_qualification_report.py`,
  `openq4-ios-qualification-validator`) and runbook
  ([Apple device qualification checklist](../ios-device-qualification-checklist.md))
  are in-tree. Cover:
  - the SP campaign, Awakening and the Arena;
  - save and load, including cross-loading portable saves with desktop and
    Android (Q4-06; both targets are 64-bit little-endian);
  - multiplayer with desktop peers;
  - touch, gyro, controllers and rumble;
  - audio interruptions, backgrounding, memory and thermal budgets, storage,
    and the 3D mode's comfort and frame pacing.

  Bind each report to the exact build hashes under the existing evidence
  policy. This project has no Apple hardware, so accept contributor evidence
  only on those terms. The port's existing user reports count as background,
  not as qualification of the integrated build.
- [ ] **IOS-06 — P3, release: packages and player documentation.**
  - 9 December 2026: Landed `.github/workflows/apple-mobile-build.yml`,
    `tools/build/package_apple_ipa.py` (`openq4-apple-ipa-package`),
    `tools/build/verify_apple_bundle.py` (`openq4-apple-bundle-verify`),
    `LICENSES/{MoltenVK,openal-soft,volk,VulkanMemoryAllocator}.txt`,
    player guides ([iOS setup](../../user/ios-setup.md), [visionOS setup](../../user/visionos-setup.md)),
    and `Not published` entries in [platform support](../platform-support.md).
  - Remaining: integrate signed sideload IPAs into `manual-release.yml` under
    IOS-01's non-commercial policy, promote platform support tier once IOS-05
    evidence lands, and add a `README.md` bullet once players can install the
    integrated build.
