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

**Estimate: 15%; 0/6 tasks closed.** This credits the patch-by-patch inventory
and proposed decisions (IOS-01) and the first shared fixes on main (IOS-02). No
external build or user report is accepted as evidence for an integrated openQ4
Apple-mobile package.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| IOS-01 — Partial decision work | Every engine, game and SDL patch classified and mapped to main; build, layout, module and distribution decisions proposed ([inventory](../ios-port-integration.md)). | Consult the author; the maintainer accepts or amends the proposed decisions. |
| IOS-02 — Partial | Two batches landed with tests: OpenAL latched errors, every master slot, one save notice, the liquid test after a map, mapped-module game state, the Vulkan pipeline-cache checkpoint, the POSIX fatal-signal backtrace, the SDL window-creation reason; the menu's player def read without media, empty-glyph names, feedback-capture refusal reasons, the after-present window reconcile; in-world screen touch shared with Android; a thread-safe case-recovery listing cache. | Remaining candidates (0005-B, 0019-B/D); macOS, Android-device, Linux timing and Wayland runs of the landed batches. |
| IOS-03 — Not started | External iPhone/iPad implementation available for reference. | Static device/simulator builds, shell/data import, lifecycle/audio, retained UI, twelve-language localization and measured presets. |
| IOS-04 — Not started | External visionOS window/stereo implementation available for reference. | Integrate shared stereo rendering, ornament/controller controls and declared interaction limits. |
| IOS-05 — Not started | No integrated-build physical-device evidence. | iPhone/iPad/Vision Pro campaigns, saves/portable cross-loads, MP, input/audio, thermal/memory and comfort; exact contributor build identities. |
| IOS-06 — Not started; optional P3 | No integrated release package. | Distribution decision, signing/IPA workflow, licensing, installation guides and evidence-earned support tier. |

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
  - Build the engine, the Vulkan renderer and both game modules statically for
    `arm64` device and simulator lanes, against MoltenVK, SDL3 and OpenAL Soft
    through Meson subprojects.
  - Port the app shell: display-link main loop, onboarding and `q4base`
    import with the official 1.4.2 checksum table, settings, data-only mods,
    audio-session interruptions, lifecycle and backgrounding.
  - Bring over the touch controls, gyro aim and controller defaults.
  - Use the retained UI and its safe area rather than port-specific menus.
  - Localize every shell string through the project's language tables, in all
    twelve languages, not only the port's four.
  - Make the quality tier a mobile preset chosen from device results.

  The macOS CI runner builds both lanes unsigned, and the simulator boots to
  gameplay with retail assets where licensing allows.
- [ ] **IOS-04 — P2, implementation: visionOS window and 3D mode.** Port the
  window mode, ornament controls and the stereoscopic world-locked screen. Its
  per-eye rendering, foveation, comfort and depth settings and controller input
  carry over. Share the stereo eye in the render front end and the stereo
  present path with the VR work (VR-01 and VR-06) rather than adding a second
  stereo path. Declare what the 3D mode does not support, such as menu input.
- [ ] **IOS-05 — P2, qualification: Apple devices.** Use real iPhone,
  iPad (60 Hz and ProMotion) and Apple Vision Pro hardware. Cover:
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
- [ ] **IOS-06 — P3, release: packages and player documentation.** Add signed
  IPA artifacts for iOS and visionOS to the manual release workflow under
  IOS-01's distribution decision. Cover licences and notices, player
  installation and data-import guides, and release notes. Then list the
  platforms in [platform support](../platform-support.md) at the tier their
  evidence earns, and add a `README.md` bullet once players can install the
  integrated build.
