# iOS port integration inventory

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../user/release-status.md).

This is the IOS-01 inventory for adopting [rebelancap/openQ4-ios](https://github.com/rebelancap/openQ4-ios)
(GPL-3.0) into openQ4. It classifies every patch the port carries, maps each one
to the current main, and records the integration decisions. The schedule and
acceptance gates stay in [roadmap/ios.md](roadmap/ios.md).

## The port as read

Read on 29 November 2026 at port release **1.2.0** (`7f9dffa`, 27 November 2026).

- **Pin.** `UPSTREAM.pin` names openQ4 **v0.15.0** (`0fc858e6e`, build 2636).
  Engine and game are one commit, since the game sources moved in-tree in 0.14.
  Main is about 300 commits past that tag. CORE-07 has since merged
  `src/mpgame` into `src/game` and ships one game module.
- **Overlay.** It carries 33 engine patches (`overlay/patches`, numbered to
  0036 with gaps), six game patches (`overlay/patches-game`) and four SDL patches
  (`overlay/patches-sdl/apple`), applied with `patch --fuzz=0`.
- **Shell.** The app shell has two parts. `ios/shell` is Objective-C plus
  Siri intents in Swift: onboarding with the 1.4.2 checksum import, settings,
  touch, mods, audio session, metrics, deep links, a console bridge and
  localization. `ios/shell-visionos` is SwiftUI with the immersive 3D screen.
  Together they are about 610 KB.
- **Build.** Shell scripts compile the engine and the Vulkan renderer into one
  static archive. They take the source lists from `tools/build/meson_sources.py`.
  SDL3 is built with SDL's own CMake, and MoltenVK and OpenAL Soft are static.
  xcodegen generates the Xcode project from `ios/project.yml`.
- **Modules.** The game modules ship as signed dylibs inside the app bundle and
  are loaded with `dlopen` (port decision D-014). A static game link would need
  `__DOOM_DLL__` undefined, which silently disables BSE. The renderer is linked
  statically behind `OPENQ4_RENDERER_MODULE_STATIC`.
- **Threading.** `common->Init` runs on the main thread. Every frame then runs
  on a 16 MB engine thread paced by a CADisplayLink, and every UIKit call is
  sent back to the main thread. Most of the Apple-only patches exist for this.

## Classes

- **Shared**: a fix every platform needs, landed on main under IOS-02.
- **Apple**: an Apple platform-layer change. It is adopted behind
  `TARGET_OS_IPHONE` / `TARGET_OS_VISION` when the Apple build lands (IOS-03,
  IOS-04).
- **Redesign**: port-only behaviour that main already covers with a canonical
  implementation. The Apple build uses main's version, extended where needed.
- **Drop**: already fixed on main, or would regress it.

## Engine patches

| Patch | What it does | Class | On main / disposition |
| --- | --- | --- | --- |
| 0001 platform layer | UIKit/Metal in `macos_compat.mm`, `macos_misc.mm`, `macos_sdl3.cpp`; sandbox save path; video RAM from available memory | Apple | Applies cleanly. Its only shell dependency is `OpenQ4_iOS_DocumentsPath`, which an in-engine `NSFileManager` lookup can replace |
| 0002 display-link main loop | Deferred init, per-frame tick, shell queues, debug commands, touch state API | Apple; the touch/button layer is Redesign | Applies. Needs about 25 shell symbols. Touch must feed main's `openq4::touch` model rather than a second one |
| 0003 static renderer module | `GetRenderAPI` called directly, re-activation allowed, no GL fallback | Apple (build shape) | Applies. Inert unless `OPENQ4_RENDERER_MODULE_STATIC` is defined; a desktop static-Vulkan lane could exercise it |
| 0004 static module glue | Drops module forwarders and the renderer's own idlib init in a static link | Apple (build shape) | Applies; same define |
| 0005 SDL3 backend | Split below | mixed | 3 of 43 hunks fail |
| 0006 BC-less textures, image reload | Refuses DDS without BC; `image_skipSourceTimeChecks`; keeps runtime and persistent images | Drop | Main already refuses BC without support and CPU-decodes (`Image_files.cpp`), and its TTF atlases survive reloads. The source-time cvar depends on the shell wiping `generated/` |
| 0007 Common | `ios` platform profile, preset clamps, retained-UI migration, quit without `Shutdown`, thread identity | Apple; skipping the SYSTEM CHECK and the port-install migrations are Redesign | Context drift only. The mobile preset follows FPS-10. The SYSTEM CHECK stays and is reworded for mobile |
| 0008 touch look | Touch look in degrees, pad wheel and look scale, `in_touchAim*` transport | Redesign | One hunk fails against PAD-02. Main has `in_joystickYawSpeed`/`PitchSpeed`, the radial stick and `openq4::touch::MotionState` |
| 0009 Session | Split below | mixed | One hunk fails; that fix is already on main |
| 0010 menu model list | Copies `player_marine_mp_ui` with no caching; iOS save names and refusal tags | Decl copy **Shared, landed**; the rest Apple or Drop | The menu no longer precaches the def's media (on desktop, 19 crosshair materials); a decl this lookup parsed goes back to unparsed so the game's caching lookup in a level load still precaches it. Refusal text is already on main (`Session_LoadFailureText`) |
| 0011 case-insensitive listing cache | Per-directory listing cache and resolver memo; `InvalidateCachedOSPath` | **Shared, landed (redesigned)** | `OSListingCache.h`: mutex-guarded, listings shared read-only, kept only for directories outside the writable roots (save, cache, home and dev paths), so the off-thread renames and generated-cache writes never need an invalidation. Cleared at filesystem start and shutdown and when a kept directory gains a subdirectory; a write or remove drops its own directory. `OpenOSFile`'s last fallback uses it instead of `ListOSFiles`, whose small cache was shared unguarded with the loading threads. The resolver memo is not carried: main's exact-spelling stat already avoids most walks. `fs_cacheDirectoryListings 0` turns it off |
| 0012 OpenAL latched errors | Drain before `alGenFilters`/`alGenEffects`; latch a real filter failure | **Shared, landed** | Drained silently, the handle from a failed creation is deleted instead of leaked, and the latch lives on the hardware and resets at device init |
| 0013 announce exit | Black-box line in `Posix_Exit`; drains shell queues | Apple | Shell-dependent |
| 0014 zip seek cache | Inflates the whole member on first seek | Drop | Main's lazy seek cache (9b11e5755) is better: capped at 32 MB and keeps the loading checkpoint |
| 0015 loading-asset names | Activity breadcrumb in `FindType`/`GetModel` | Apple | A generic "last asset" fatal-dump breadcrumb is a separate idea |
| 0016 audio ducking | Shell duck gain in `snd_emitter.cpp` | Apple | Could become a generic host gain that Android audio focus also uses |
| 0017 diagnostics safe area | FPS text inside the shell's safe area | Redesign | Use `engineWindowState.safeArea*`, which Android cutouts need too |
| 0018 empty glyph names | Warns about printable glyphs that rasterise empty | **Shared, landed** | No shipped face triggers it in SP, MP, menu or demo runs on GL and Vulkan |
| 0019 Vulkan backend | Split below | mixed | Does not apply. Must land together with 0021 |
| 0021 swapchain extent, recreate accounting, cache checkpoint | Smaller window wins over `currentExtent`; per-reason counts; SUBOPTIMAL limiter; cache saved every 600 frames | Checkpoint **Shared, landed**; the rest Redesign | Main recreates on SUBOPTIMAL only when the extent changed, so the limiter guards against a rule main does not have. The smaller-extent rule serves the port's render scale, which main does with `r_screenFraction`/dynamic resolution. The checkpoint runs on the main thread with the render thread joined, after a quiet period |
| 0022 build string | `BUILD_STRING` names ios/visionos/sim | Apple | Applies. The updater `PlatformKey` still says `macos` and needs its own key |
| 0023 GPU markers in lights and shadows | Shadow timer stages and pass-trace hooks | Drop (timers); Shared with 0019-B (hooks) | Main has `VulkanShadowTiming.cpp` and shadow phases in `r_vkGpuPhaseProfile` |
| 0024 internet masters | Query and accept every master slot; `netScan`; quakehub default on iOS; reject counts | Query and accept **Shared, landed**; the default master and `netScan` Drop | `NETScan` already exists, and a second command whose name differs only in case would collide with it. MP-19 keeps id's master as the default. Lists are accepted from any resolved master slot; `authKey` and `newVersion` still come from slot 0 only |
| 0025 vid_restart under a module | Hands glConfig to the engine thread; full restart downgraded to partial | Apple (hand-off); Drop (downgrade) | Main performs a real full device restart under Vulkan |
| 0027 stereo eye | `R_Stereo_SetEye`, view and projection skew | Redesign (IOS-04) | Main has `Stereo_BuildEyeView` and per-eye views through `idPlayerView::StereoView`. The port's `r_stereo3d` collides, case-insensitively, with main's `r_stereo3D` |
| 0028 rumble envelope | Multiplies rumble by the shake envelope | Drop | Main already drives rumble from `currentAmplitude`, the same envelope, so this would square it. The port carries the same double application on v0.15.0 |
| 0029 renderer owner thread | `OpenQ4_iOS_AdoptRendererThread` | Apple | Threading model |
| 0031 port save stamps | Maps the port's ios-1.0.0/1.1.0 stamps to upstream builds | Apple (migration data) | Main has its own fix for unnumbered builds (7d3a479fc). Carry the table only if the integrated build must load existing port saves, recorded as Q4-07 corpus data |
| 0032 engine-thread adoption | Event disposition, retained UI, native presence follow the engine thread | Apple | Prefer one adoption API, or run Init on the engine thread |
| 0033 updater inert | No update check on iOS | Redesign | Fold into `Sys_UpdateManagedBy` with a "no check" rule |
| 0034 retained canvases | Canvas and system thread ids become mutable | Apple | With 0032 |
| 0035 HUD clears touch chrome | iOS twin of `AndroidTouchControls_HudTop` | Apple | Better as one shared touch-chrome inset hook |
| 0036 fatal-signal backtrace | `backtrace_symbols_fd` before `_exit` (iOS only) | **Shared, landed** | Enabled wherever `<execinfo.h>` exists (glibc, Apple), with `backtrace()` primed at startup. Android keeps its runtime's handlers, and musl has no header |

### 0005, the SDL3 backend

| Piece | Class | Disposition |
| --- | --- | --- |
| A. Apple includes, `RunOnMainSync` | Apple | With IOS-03 |
| B. System-managed window (uikit, android): fullscreen only while hidden, no placement | Shared, candidate | Ungated and changes Android. Needs a reproduction on Android (placement failures on a renderer restart) before it lands |
| C. Landscape orientation hint | Apple | |
| D. Window focus on uikit | Apple | Root cause of 0009-D, which then becomes unnecessary |
| E. Render scale from the shell | Redesign | Main's `r_screenFraction`, `r_resolutionScaleMode` and dynamic resolution |
| F. Text input on the main thread; keyboard on tap | Apple; the tap policy is Redesign | Merge with main's on-screen keyboard rule and AND-04 IME work |
| G. Controller menus, HIDAPI off | HIDAPI hint Apple; stepping Redesign | Retained UI has controller focus navigation |
| H. Rumble diagnostics | Redesign | PAD-07 test panel, `controller_runtime.py` virtual pads |
| I. Safe area | Redesign; the full-window viewport is Apple | `SDL3_RefreshSafeArea` → `engineWindowState.safeArea*` |
| J. Simulator test hooks | Redesign | Dev tooling |
| K. Mouse grab off | Apple | |
| L. Vulkan surface on the main thread | Apple | |
| M. `SDL_CreateWindow` failure names SDL's reason | **Shared, landed** | The flags are printed in full: `SDL_WindowFlags` is 64-bit |

### 0009, the Session

| Piece | Class | Disposition |
| --- | --- | --- |
| A. `r_iosBrightness` overlay | Redesign | Vulkan display mapping already applies `r_brightness`/`r_gamma` |
| B. Save rescue, `loadNewestGame`, `restartLevelFromSave` | Redesign | Main has CONTINUE, localized load-failure reasons and portable saves; map `openq4://continue` onto CONTINUE |
| C. Directory-listing invalidation after a save | Drop | Saves are under the save path, whose listings are never kept |
| D. Unfocused audio not silenced | Apple | Unneeded once 0005-D lands |
| E. Loading screen drawn by the shell | Apple | A blocked run loop exhausts CAMetalLayer drawables |
| F. visionOS double frame per eye | Redesign (IOS-04) | Use main's desktop stereo path |
| G. Menu game-cvar typing | Drop | Already on main |

### 0019, the Vulkan backend

| Piece | Class | Disposition |
| --- | --- | --- |
| A. CPU stage timers (`r_vkSpeeds`) | Mostly Drop | Main times the fence, acquire and present through `r_rendererMetrics`. A separate submit phase is worth adding there, because MoltenVK encodes on submit |
| B. GPU timestamps; one-frame pass trace; pass counters | Timestamps Drop; trace and counters Shared, candidate | Main's `r_vkGpuPhaseProfile` is more complete. MoltenVK moves mid-pass timestamps to the pass boundary, which also affects main's macOS preview |
| C. Window reconcile after present | **Shared, landed** | Main's swap-time resize poll could never fire, because a drawn frame is still open at the swap. It now runs again after the present, only for a window-driven surface (Wayland): a surface with its own extent recreates through SUBOPTIMAL/OUT_OF_DATE, and SDL's size lagging it by a frame caused a second recreate on Windows. Each window size gets one attempt (`VulkanWindowReconcile.h`), so a permanent mismatch cannot recreate every frame |
| D. Render-pass trimming (lazy begin, clear on first use) | Shared in principle; high risk | Must audit every draw site added since 0.15.0 and the temporal history targets. Land behind a cvar, gated by validation layers and image comparisons |
| E. Reasons for refused feedback captures | **Shared, landed** | The post-process skip warning names the reason and the refused/attempted counts |
| F. Recreate reasons | With 0021 | |
| G. visionOS stereo present | Apple (Metal hand-off, compositor interface, bounded acquire); the pairing machinery is Redesign | visionOS becomes a third consumer of main's stereo targets (`VK_Exec_SetDefaultOutput`, `vk_VRPresentation.cpp`), beside OpenXR and the desktop layouts. Eye images must follow the HDR swapchain format |
| H. Trace plumbing | With B | |

## Game patches

| Patch | What it does | Class | On main / disposition |
| --- | --- | --- | --- |
| 0001 in-world GUI touch ray | Casts the focus ray through the touched point; clicks without firing | **Shared, landed (redesigned)** | A quick, still tap on Android's look area publishes one screen tap (`Sys_SetTouchScreenTap`, read-only `in_touchTap*` cvars, the `ui_radialTouch*` pattern); the game casts its focus ray through it beside VR's `FindVRTouch` and clicks the screen it focuses, down then up a tic later (`ScreenTouchCore.h`). The port's five cvars and click latch are replaced; the iOS shell will call the same publisher. SP only, like VR touch; `in_touchWorldScreens 0` turns it off |
| 0003 one save notice | "Game Saved" showed twice (HUD and objective system) | **Shared, landed** | Fixed in `idPlayer::SaveMessage`, its only caller |
| 0004 port v2 saves | Reads the port's own v2 saves with its wire ABI | Apple | Follows 0031 |
| 0005 liquid test without a map | No liquid query without an active map; a render demo after a map crashed | **Shared, landed** | Also clears the sound world's pointer at map shutdown, because the module behind it can unload |
| 0006 MP state on a mapped module | Clears `retainedMenuPublished`; buying manager forgets cached decls | **Shared, landed** | The path a module that stays mapped (macOS dyld, iOS) takes on a game reload, which `unified-game-module.md` lists as not yet run |
| 0007 crosshair canvas material | `_white` looked up every frame; test overrides cleared | **Shared, landed** | The overrides are dropped at game shutdown, not on every respawn, so `testCrosshair` keeps working |

## SDL patches

All four still apply to SDL 3.4.18 (`subprojects/SDL3-3.4.18`). None of them
compiles on Windows, Linux or Android, so they can go into the SDL wrap's
`diff_files` with the Apple build.

- 0001 soft-keyboard backspace, 0002 SwiftUI scene-delegate coexistence and
  0003 visionOS window geometry are uikit only.
- 0004 restarts a stopped MFi haptics engine. It is also compiled into macOS
  desktop builds, so it changes macOS rumble, and it adds a serial queue that
  needs a concurrency review.

## Shell dependencies

The engine patches call these shell functions, all `OpenQ4_iOS_*` unless named
otherwise. An engine patch cannot land before the shell without stubs for them.

- 0001: `DocumentsPath`.
- 0002: `AudioSessionInit`, `MetricsInit`, `BridgeStart`, `BridgeDrain`,
  `FontCheck`, `BlackBoxPhase`, `StartupArgs`, `InitComplete`, `EngineReady`,
  `SettingsApply`, `TouchSetup`, `TouchFrame`, `TouchSetVisible`,
  `ShowSettings`, `ReportFrameLoop`, `SetBootStatus`, `ShowBootOverlay`,
  `EnsureGameData`, `StartFrameLoop`, `NoteMainAlive`, `LoadProgressDone`,
  `AvailableMemoryMB`, `TakeFramePacingCounters`, `ThermalState`.
- 0005: `RunOnMainSync`, `RenderScale`, `RenderPixelSize`.
- 0007: `ServiceRunLoopDuringInit`, `TraceLine`, `LoadProgressDone`, `BlackBox`,
  `SaveText`, and `OpenQ4_Vision3D_HoldRendererTeardown`.
- 0009: `NoteMainAlive`, `ServiceRunLoopDuringInit`, `SetActivity`,
  `LoadProgress`, `SaveText`.
- 0016: `openQ4_iOSDuckGain`. 0017: `SafeAreaFractions`. 0033: `SaveText`.
  0035: `TouchHudTop`.

The patches export `EngineFrame`, the input injectors, `InGame`/`InCinematic`
and `openq4_engine_main` back to the shell.

## Decisions

These are proposed and wait on the consultation in the last item.

- **Build.** Meson stays the build for the engine, the Vulkan renderer and the
  game module, through Apple cross files for the `iphoneos`, `iphonesimulator`,
  `xros` and `xrsimulator` lanes. A generated Xcode target builds only the shell
  and the bundle. The port's hand-written clang scripts already take their
  source lists from `meson_sources.py`, so moving to Meson loses nothing. SDL3
  for uikit is built with SDL's own CMake through a Meson `cmake` subproject,
  because the project's Meson port of SDL has an empty uikit backend.
- **Layout.** The shell and Apple assets go under `mobile/apple/` (`shell`,
  `shell-visionos`, `project.yml`, asset catalogs), next to `mobile/android/`.
  Engine-side Apple code stays in `src/sys/macos/` behind `TARGET_OS_IPHONE`,
  as the port has it. The SDL patches go under `subprojects/packagefiles/`.
  `docs/dev/source-layout.md` gains the `mobile/apple/` row when the first file
  lands.
- **Modules.** After CORE-07 there is one game module, so the port's two-idlib
  isolation is no longer needed. Keep the game module a signed dylib embedded in
  the app's `Frameworks` and loaded through the normal loader (the port's
  D-014): BSE stays attached, and the game keeps its own idlib. Link the Vulkan
  renderer statically behind `OPENQ4_RENDERER_MODULE_STATIC` (0003, 0004, 0029).
  Its threading must coexist with main's render thread (REN-07); that is an
  IOS-03 acceptance point. Data-only mods work; mods with their own native code
  cannot load on iOS.
- **Distribution.** Unsigned CI builds for both lanes; signed IPAs only as
  sideload packages (SideStore, AltStore), free and non-commercial, because the
  game module stays under the Quake 4 SDK EULA. No App Store submission.
- **Consultation.** The port's author has not yet been contacted. The
  maintainer decides how the author takes part (co-maintaining `mobile/apple/`,
  reviewing the IOS-03 lane, or the port continuing downstream on top of the
  shared fixes). Until then, port code lands with the author credited as the
  commit author or co-author.

## In-tree integration status (9 December 2026)

Twelve implementation rounds landed the cross-platform and Apple mobile foundations
directly in this repository, credited to `rebelancap`:

- **Shared infrastructure (IOS-02):** `VulkanRecreateAccounting.h`, `VulkanPassTrace.h`,
  `RENDERER_PRESENT_SUBMIT` / `queueSubmitUs`, `DiagnosticSafeArea.h`, `HostMobileServices.h`,
  `Sys_SetHostAudioDuckGain`, `Sys_SetTouchHudInsets`, `con_fpsCompact`, `con_diagnosticCorner`,
  `PlatformIdentity.h`, `SDL3WindowPolicy.h`, and `Sys_UpdateChecksDisabled()`.
- **Static renderer & engine threading (IOS-03):** `-Dstatic_renderer_vk=true`
  (`OPENQ4_RENDERER_MODULE_STATIC`), unified `Sys_AdoptEngineThread()` across all eight
  thread-affinity owners (`EngineThreadAdoption.h`), `TARGET_OS_IPHONE` support in
  `src/sys/macos/`, `openq4_profile_ios.cfg`, four zero-fuzz SDL 3.4.18 Apple patches under
  `subprojects/packagefiles/sdl3/apple/`, `tools/build/apple_mobile_cross.py`, and
  `tools/build/prepare_apple_mobile_deps.sh`.
- **App shell, touch, settings, and localization (IOS-03):** `mobile/apple/shell/`
  (backed by `AppleMobileCore.h` and `AppleTouchBridge.h`), unified `openq4::touch::MotionState`
  in `UsercmdGen.cpp`, SDL3 UIKit main-thread/HIDAPI/landscape/focus hooks in `sdl3_backend.cpp`,
  and all 12 `.lproj` bundles synced by `tools/build/sync_apple_localization.py`.
- **visionOS 3D stereo panel (IOS-04):** `VulkanStereoPanel.h`, `STEREO3D_EXTERNAL_PANEL` /
  `r_stereoExternalPanel` shared through `RenderSystem_vr.cpp`, `vk_VRPresentation.cpp`, and
  `PlayerView.cpp`, `Com_DeferTeardownWhile3D` in `Common.cpp`, `mobile/apple/shell-visionos/`,
  and `mobile/apple/project.yml`.
- **CI, packaging, licenses, and IOS-05 qualification tooling (IOS-05, IOS-06):**
  `tools/build/build_apple_mobile.sh`, `tools/build/package_apple_ipa.py`,
  `tools/build/verify_apple_bundle.py`, `.github/workflows/apple-mobile-build.yml`,
  `tools/apple/validate_ios_qualification_report.py`, `docs/dev/ios-device-qualification-checklist.md`,
  `LICENSES/{MoltenVK,openal-soft,volk,VulkanMemoryAllocator}.txt`, `docs/user/ios-setup.md`, and
  `docs/user/visionos-setup.md`.
- **Still pending before closing IOS-01..IOS-06:** author consultation & decision sign-off (IOS-01),
  macOS/Linux/Wayland runtime runs of IOS-02 batches, live `macos-15` Xcode CI builds & simulator
  boots (IOS-03, IOS-04), contributor physical iPhone/iPad/Vision Pro reports bound to exact
  integrated hashes (IOS-05), and signed sideload release artifacts (IOS-06).

## Findings to report to the port

- 0028 squares the rumble envelope: v0.15.0 already drives rumble from it.
- `netScan` and `NETScan` are the same command name.
- The port's `r_stereo3d` and main's `r_stereo3D` are the same cvar name.
- The fixes now on main (OpenAL, master slots, save notice, liquid test,
  mapped-module state, crosshair material, signal backtrace, pipeline-cache
  checkpoint) can leave the overlay once the port's pin moves past them.
