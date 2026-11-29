# iOS, iPadOS and visionOS

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [rebelancap/openQ4-ios](https://github.com/rebelancap/openQ4-ios)
(GPL-3.0; release v1.1.0, 13 October 2026), [platform support](../platform-support.md),
[macOS VM workflow](../macos-vm-testing-workflow.md).

Requested 3 November 2026. An external port already runs openQ4 on iPhone and
iPad (iOS 16+) and on Apple Vision Pro (visionOS 2.5+), and it is published and
tested. It plays the story campaign with saves, the Arena Campaign and openQ4
multiplayer, with touch, gyro and controller input. On Vision Pro it adds a
window mode and a stereoscopic, world-locked 3D screen. It uses the Vulkan
renderer through a static MoltenVK, SDL3 and OpenAL Soft. Porting from it is
preferred to a fresh implementation. It is not part of this repository.

Its structure determines the work:
- It pins openQ4 `v0.14.000` (`1621aa21`), the withdrawn release, in
  `UPSTREAM.pin`, and keeps upstream pristine.
- It applies 29 engine patches, two game patches and four SDL patches with
  `patch --fuzz=0`. The largest are the Vulkan backend's live swapchain extent,
  timers and stereo present (0019, 213 KB) and the SDL3 backend's input, text,
  mouse, safe-area and screen changes (0005, 84 KB).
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

**Estimate: 5%; 0/6 tasks closed.** This credits the identified external port and
initial integration analysis only. No external build or user report is accepted
as evidence for an integrated openQ4 Apple-mobile package.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| IOS-01 — Partial decision work | Upstream pin, patch counts, shell/build structure and static-module constraints identified. | Consult the author; classify every patch/file; settle Meson/Xcode split, layout, static modules and distribution. |
| IOS-02 — Not started | Shared-fix candidates identified in the external port. | Rebase/integrate individually; test Windows/Linux/macOS/Android regressions; reconcile touch and saves with canonical implementations. |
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
