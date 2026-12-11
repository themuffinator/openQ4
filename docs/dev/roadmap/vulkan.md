# Vulkan rendering

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [Vulkan gap history](../archive/2026-10-18/plans/2026-09-20-vulkan-gap-closure.md),
[frame pacing](../vulkan-frame-pacing.md), [device selection](../vulkan-device-selection.md),
[authored programs](../vulkan-material-programs.md), [HDR](../vulkan-hdr.md), and
[point-shadow evidence](../vulkan-point-shadow-parity.md).

## VK completion checkpoints

**Estimate: 88%; 5/8 tasks closed.** Windows NVIDIA/Intel qualification and bounded
laboratory results earn implementation credit. Failed strict image/pacing checks
and untested drivers remain open, with no tolerance or support-tier change.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| VK-01 — Partial | Windows x64 NVIDIA/Intel support re-qualified post-VK-04..VK-08 on clean `7479b0f3` (`dirty=False`): exact-package `benchmark` (`60/60`), 2-cycle 8-map `soak` (`3/3` with `vid_restart`, `1.05x` NV / `1.10x` Intel process growth), startup recovery gameplay (`8/8`), live surface/withheld/device-loss + 3x resize + VRAM-limit stress drill (`2/2`), full 29-map SP + 20-map MP sweeps plus pinned-preset `30/30` parity (`0` validation messages across `120+` validated Vulkan runs), Linux x64 WSL2 `Mesa 25.2.8 llvmpipe` CI regression (`SP+vid_restart` & `MP`, `0` validation errors), and synced Vulkan contract/policy suites. | Physical AMD, bare-metal Linux GPU and Apple Silicon MoltenVK SP/MP qualification; original reporter confirmation on 12 GB NVIDIA VRAM loss (`#217`/`#231`). |
| VK-02 — Partial | Six controlled foreground samples (`3866569f`) pass 28 ms p99 on NVIDIA/Intel; objective Windows PCI display-adapter route telemetry (`direct` Intel vs `hybrid` NVIDIA->Intel `BOE09F9`) added to `renderer_vulkan_presentation.py`; post-VK-06 real-swapchain (`r_hiddenWindow 0`, `7479b0f3`) 11-case multi-scene/preset/VSync PresentMon 2.6.0 + phase-separation matrix separates `<0.08 ms` fence/acquire waits from `4.94-10.11 ms` hybrid compositor queues (`5/5` VSync-off NVIDIA scenes `12.60-16.70 ms` ETW / `12.13-18.14 ms` engine; Intel `hub2` balanced honestly retained at `41.13 ms` GPU-bound). | Interactive `Default`-desktop foreground repeats on post-VK-06 build (isolated `exebox-*` shell desktop cannot grant `GetForegroundWindow()`), physical direct-NVIDIA display route (MUX/external monitor), battery/DC power states, and physical AMD/Linux/macOS visible pacing. |
| VK-03 — Closed | Complete driver inventories, bounded automatic adapter retry, explicit-device preservation and failure/restart controls pass. | Preserve cleanup invariants; broader physical adapters remain VK-01. |
| VK-04 — Closed | Authored GLSL/ARB, live reload/repair, source/uniform/pipeline/driver-descriptor pressure, ARB VFS override SHA-256 verification, hardware `alphaToCoverage`, exact `alphaTest`, texgen, decals, `_currentRender`/`_currentDepth`, offscreen subviews, HDR, animated MD5 GPU skinning, translucent mapped-fallback shadows, all five paired laboratories (`98/98` strict GL/Vulkan controls on NVIDIA; `21/21` + `26/26` independent controls on Intel; 4x MSAA hardware `alphaToCoverage`), and live `game/airdefense2` translated `heatHazeWithMask.vfp` (`r_vkValidation 1`) pass. | Preserve compiler/executor invariants; physical AMD/Linux/MoltenVK driver breadth stays under VK-01 and 4x MSAA silhouette edge parity stays under VK-07. |
| VK-05 — Closed | Exposure-domain changes, late-failure cleanup, in-frame/out-of-frame `envshot` (`256`/`1024`), mixed-axis (`640x1000`, `1920x600`) and partial-tile (`1920x1200`) linear-HDR captures, authored GLSL/ARB `SS_POST_PROCESS` + engine DOF/CRT/TAA/SMAA/bloom/auto-exposure combinations, HDR-off PBR preview, complex subview (`remoteRenderMap`/`mirrorRenderMap`) and material whole-view fallback, runtime exposure discontinuities/faults (`r_vkHDRPrepareFailure 1/2/3`, teleport, 90° turn, FOV jump), classic stock display-referred fallback (`airdefense1`, `process1`), stock SP/MP 0x/4x lifecycle gameplay (`r_vkValidation 1`), and GPU self-tests (`536` fixtures before/after `vid_restart`) pass on Windows x64 NVIDIA/Intel. | Preserve HDR/fallback invariants; physical AMD/Linux/MoltenVK driver breadth stays under VK-01, 4x MSAA silhouette edges stay under VK-07, and physical HDR10/scRGB monitor output stays under VK-08. |
| VK-06 — Closed | Resource counters, lazy image residency, five-cycle NVIDIA/Intel/GL soaks (residual growth attributed to bounded front-end pools), resident static geometry + surface/interaction/shadow-volume index streams (`r_vkStaticGeometry`, `-63.6%` to `-79.4%` ring traffic, `0` verify mismatches), layered point shadow cubes (`r_shadowMapPointLayered`, `VK_EXT_shader_viewport_index_layer`, with `r_shadowMapCascadeFarCache` measured and left out), five-level hierarchical state/bind/image-memo cache (`VulkanStateCache.h`, `r_vkStateCache`, `-71.8%` to `-85.1%` pipeline binds, `-80.1%` to `-93.0%` dynamic state calls, `-35.8%` to `-39.8%` descriptor hash lookups, `0` differing pixels across classic and shared-domain modes), persistent dirty-rect composed shadow tiles (`r_vkShadowComposeDirtyRect`, `-86.3%` to `-94.3%` restored texels and `8.4x` `135 -> 16 us` `shadowCache` GPU speedup on `hub2`, `-136 us` / `-122 us` total GPU on `hub2`/`convoy1`), paired visible-windowed `ABCD-DCBA` + live ABBA presented tail improvements (`convoy1` `p50/p95/p99` `-19.8% / -19.5% / -28.7%`, `airdefense1` live `p50/p99` `-11.3% / -6.8%`, `hub2` `p95` `-27.4%`), `0` `r_vkValidation 1` errors on NVIDIA RTX 4060 & Intel Iris Xe (including `vid_restart` and shared-domain toggles), SP/MP HDR regression pass, and explicit decisions for indirect/Hi-Z, parallel recording, transfer overlap, and pipeline warm-up are recorded. | Preserve bounded caches, parity, and restart generation invariants; broader platform/driver breadth stays under VK-01 and future occlusion/CPU work stays under `REN-16`/`FPS-08`. |
| VK-07 — Closed | Failed-write handling, MSAA resize/restart/cubemap comparisons, 50–200% depth/intensity views (`34/34`, `max <= 1`), nested/legacy-cropped remote views, cropped `envshot` faces and multisampled window views (`12/12` NVIDIA `max <= 2`; Intel `nested`/`nested-control`/`nested-restarted` and `6/6` cube faces `max <= 1` and `nested-cropped` `-98.8%` with zero Gen12 MCS corruption via deterministic `color_resolve.frag` `UNORM8` rounding and partial-rect scratch resolve), tiled larger-than-window captures (`45/45` tiles on NVIDIA & Intel `max <= 1`, plus `10240x5760` 64-tile recovery), oblique mirror clipping (`r_skipSubviewClip 0/1`), depth-bounds/scissor invariants, depth-hack matrix + viewport-range precedence (`VK_UsesWeaponDepthRange` + `cl_gunfov`), 2D/3D `r_showOverDraw` parity, wireframe/normal/edge/silhouette/light-scissor/tex-polarity/clear debug views (`18/18` 0x NVIDIA & Intel and `18/18` 4x NVIDIA at `100.0%`), capability-limited `wideLines`/`largePoints` clamping, asynchronous labelled stencil readbacks (`r_showLightCount 3`, `r_showShadowCount 2–4`, zero current-frame stall), `r_portalsDistanceCull` fades, `levelshotProbe` depth (0x/4x), `VK_EXT_debug_utils` labels, bounded deferred-destroy telemetry (`overflow=0` across burst self-tests and 3x restarts), and live `rendererVulkanRenderTargetsSelfTest` pass on Windows x64 NVIDIA/Intel with `0` `r_vkValidation 1` messages. | Preserve capture, diagnostic-readback, and deferred-destroy invariants; physical AMD/Linux/MoltenVK driver breadth stays under VK-01. |
| VK-08 — Partial | HDR10/scRGB swapchain selection and `VK_EXT_hdr_metadata` (including live `paperWhite` tracking and SDR-off no-recreate guard), SDL3 display state with swapchain recreation, post-SMAA-blend HDR scene reference refresh (`100.0000%` shoulder accuracy across `r_postAA 2`), dedicated full-screen HDR calibration screen (`r_hdrOutputCalibration 2` across desktop/Awakening/touch in all 12 locales `#str_234157..#str_234166`), admitted linear PBR HDR10/scRGB qualification, native C++ swapchain/metadata contracts (`renderer_vulkan_vk08_contract.py`), OpenGL SDR fallback, and FPS-01 GPU phase timers (`0.11-0.39 ms` RTX 4060, `0.43-2.46 ms` Intel Iris Xe) pass on NVIDIA/Intel (`r_vkValidation 1`, `0` errors), off by default. | Hardware-blocked on SDR-only `BOE09F9`: physical HDR10/scRGB monitor visual review by the project owner, live OS HDR toggle and monitor moves on real HDR hardware, and Linux (gamescope/Steam Deck OLED) / MoltenVK HDR surface qualification. |

## VK task evidence and acceptance

- [ ] **VK-01 — P1, qualification: extend the supported driver/platform matrix.**
  Preserve Windows x64 NVIDIA/Intel support and qualify AMD, physical Linux GPUs
  and MoltenVK on real Apple hardware separately. Cover stock SP/MP, restarts,
  device/surface loss, resize, captures, long sessions and final-package budgets.
  Software Vulkan CI remains useful regression evidence but cannot promote a
  physical platform or change `best` by itself.
  Progress, 3 November: the [qualification runner contract](../vulkan-support-evidence.md)
  now records hidden/offscreen versus synchronous-benchmark scope explicitly and
  refuses configuration overrides of its window/input/filesystem invariants.
  Physical AMD, Linux and Apple hardware results are still required.
  Progress, 10 November: Windows x64 support was rechecked on a clean
  debugoptimized build of `8735ad1b`, the first since the 4 October sign-off,
  with OpenGL as the warning reference on the RTX 4060 (591.74) and Iris Xe
  (101.5590). All 29 SP maps passed (87 runs), as did the two-cycle, eight-map
  soak with a video restart: process growth at most 1.09x on NVIDIA, 1.15x on
  Intel and 1.11x on OpenGL. The MP sweep passed 59 of 60 runs. The NVIDIA
  q4dm6 run logged three bot-dependent decl and ragdoll warnings that OpenGL
  did not, and a full rerun of that map passed on all three. The validation
  layers logged nothing in any of the 102 Vulkan runs. This does not cover
  later Vulkan back-end commits on main, AMD, VK-02 pacing or the VK-04 image
  gates.
  Progress, 16 November: device loss under video-memory pressure (#217, #231:
  an uncompressed 16 GB texture pack on a 12 GB NVIDIA card) now degrades
  instead of wedging. Mipmapped material textures give up top levels as the
  device-local heap passes 80/90/97% of `r_vkTextureMemoryLimit` (default 90%
  of the `VK_EXT_memory_budget` budget), and retry one level smaller on an
  out-of-memory result. A blocked device takes no new images or staging,
  refused staging is freed at once, and a level load stops decoding until the
  queued restart. Verified on the RTX 4060 laptop with a 7.8 GB test pack under
  `r_vkTextureMemoryLimit 2500` and with the presentation-failure drill during
  a load, through to the next-launch OpenGL fallback. The NVIDIA desktop loss
  itself and an unlimited oversubscription run were not reproduced; reporter
  confirmation on the original hardware remains open.
  Progress, 11 December 2026: re-qualified Windows x64 NVIDIA/Intel support
  post-VK-04..VK-08 and CORE-08..CORE-13 on a clean `debugoptimized` package
  of `7479b0f3` (`dirty=False`, `harnessMatches=True`; RTX 4060 `591.74` /
  Vulkan `1.4.325` and Iris Xe `101.5590` / Vulkan `1.3.284`) and repaired five
  drifted Vulkan contract/policy suites (`renderer_display_presentation.py`
  for CORE-11 upload rings, `macos_moltenvk_policy.py` policy note in
  `meson.build`, `renderer_vulkan_gui_residency.py`,
  `renderer_vulkan_decal_compatibility.py`, and
  `renderer_vulkan_world_interaction_compatibility.py`) — see
  [11 December 2026 evidence](../vulkan-support-evidence.md#post-vk-04vk-08-windows-x64-re-qualification-and-wsl2-llvmpipe-regression-11-december-2026).
  Exact-package `benchmark` passed `60/60` (`12/12` scene budgets: NVIDIA p99
  `7-11 ms`, Intel p99 `7-10 ms`, OpenGL p99 `7-9 ms` vs `28 ms` budget);
  two-cycle eight-map `soak` with mid-run `vid_restart` passed `3/3` (`16/16`
  stops, process growth `1.05x` NVIDIA / `1.10x` Intel / `1.07x` GL, `0`
  validation messages); same-process startup recovery gameplay passed `8/8`
  (`window`/`surface`/`swapchain`/`resources` x SP/MP); live swapchain stress
  drills (`r_vkHiddenWindowPresent 1`, `r_vkValidation 1`) passed `2/2` on
  NVIDIA and Intel across simulated surface loss, withheld-image `VK_TIMEOUT`,
  device-loss automatic `vid_restart`, `960x600`/`1600x900`/`1280x720` resizes,
  and `r_vkTextureMemoryLimit 64` (`8/8` captures each, `0` validation
  messages); full 29-map SP + 20-map MP sweeps logged `0` validation messages
  across all `98` Vulkan runs (`60/60` MP individual runs, `84/87` SP runs at
  120-frame settle with only `game/mcc_2` catching its scripted wake-up fade
  across NV/Intel/GL), and pinned `com_performancePreset=balanced` reruns
  passed `15/15` SP (including settled `mcc_2`) and `15/15` MP with zero
  warning differences vs OpenGL. Linux x64 WSL2 `Mesa 25.2.8 llvmpipe`
  (`Vulkan 1.4.318`, GCC `13.3.0`) also passed all five native C++ Vulkan
  contract tests plus live SP (`game/airdefense1` with `vid_restart`) and MP
  (`mp/q4dm1`) runs under `VK_LAYER_KHRONOS_validation` (`0` validation
  messages, drawn captures); this remains software-Vulkan CI regression
  evidence only and does not promote Linux or alter `best`. **Still open
  (hardware-locked):** physical AMD Radeon GPUs, bare-metal Linux GPUs,
  Apple Silicon MoltenVK, and original reporter 12 GB NVIDIA confirmation.
- [ ] **VK-02 — P1, investigation and qualification: visible presentation pacing.**
  Reproduce the hybrid-adapter/power-state conditions using current foreground
  windowed workloads and unchanged budgets. Separate host scheduling, fence waits,
  GPU execution and display presentation. Hidden Vulkan now renders offscreen;
  use actual presentation evidence for queue/latency claims and retain the older
  failure conditions. Close with repeated direct/hybrid-adapter results meeting
  the declared budget, or a reviewed support-scope limitation tied to retained
  reproduction evidence. Merely recording an exception does not qualify a failing
  configuration as supported.
  Progress, 3 November: the [visible-window runner](../vulkan-frame-pacing.md#visible-window-diagnostics-3-november-2026)
  retains presentation/CPU/GPU phases, focus, competing clients and power state.
  Six diagnostic repeats remain failed: foreground ownership was not observed,
  one NVIDIA repeat exceeded the budget, and Intel lacks the timing extension.
  A GPU-dependent first-run preset was also found and is now pinned. These
  results do not replace the required foreground/direct/hybrid/power controls.
  Progress, 4 November: readiness now requires an idle environment and sustained
  focus on the identified game window; foreground events also reject brief
  interruptions between polls. The native and observer controls pass. A
  [coordinated quiet window](../vulkan-frame-pacing.md#coordinated-foreground-repeats-4-november-2026)
  after a completed MP batch now supplies three foreground measurements per
  adapter: NVIDIA ETW p99 11.28–11.85 ms and Intel 20.80–20.86 ms, all within
  the unchanged 28 ms budget with zero trace loss and no observed contention.
  The first NVIDIA probe is qualified by a separate immutable-input reanalysis
  after fixing UTF-16 status-log decoding; its failed original is retained.
  Intel's GDI stream has no available swapchain address. Physical display
  routing, alternate power states and the broader matrix remain open.
  Progress, 11 December 2026: added objective Windows PCI display-adapter route
  telemetry (`observe_window_display_adapter` / `classify_display_adapter_route`)
  to `tools/tests/renderer_vulkan_presentation.py` (`--self-test` passing),
  proving that on this host Intel Iris Xe (`0x8086`/`0xa7a0`) drives
  `\\.\DISPLAY1` (`MONITOR\BOE09F9`) directly (`displayAdapterRoute="direct"`)
  while NVIDIA RTX 4060 (`0x10de`/`0x28a0`) runs cross-adapter
  (`displayAdapterRoute="hybrid"`). See
  [11 December 2026 phase-separation results](../vulkan-frame-pacing.md#display-adapter-route-telemetry-and-post-vk-06-real-swapchain-phase-separation-11-december-2026).
  Strict `ForegroundObserver` repeats ran in an isolated non-input Win32
  desktop (`exebox-*`) where `GetForegroundWindow()` always returns `0`, so the
  harness failed closed as designed (`device-0-repeat-1` retained). An 11-case
  real-swapchain (`r_hiddenWindow 0`) diagnostic matrix on clean `7479b0f3`
  using `PresentMon-2.6.0-x64.exe` (`0` lost ETW events), `VK_KHR_present_wait`,
  and `logs/timing.csv` phase breakdown separated synchronization from display
  queues: on NVIDIA `hybrid`, `frameFenceWaitUs` (`20-76 us`),
  `acquireImageUs` (`14-48 us`), `swapUs` (`232-646 us`), and `gpuUs`
  (`1.67-2.40 ms`) are minimal across `airdefense1` balanced/quality-modern,
  `hub2`, `convoy1`, and `storage1`, with `5/5` VSync-off scenes passing ETW
  (`12.60-16.70 ms` p99) and `VK_KHR_present_wait` (`12.13-18.14 ms` p99) and
  `r_swapInterval 1/-1` passing engine presentation (`18.05-18.79 ms` p99;
  downstream compositor queue wait `4.94-10.11 ms`). On Intel `direct`,
  `airdefense1` (`12.74-12.94 ms` GPU p99) and `convoy1` (`7.56 ms` GPU p99)
  stay within budget while `hub2` at `1280x720` `balanced` (`r_screenFraction 100`)
  is honestly retained as integrated-GPU-bound (`41.13 ms` GPU p99, `29.79 ms`
  `frameFenceWaitUs`, `0.02 ms` acquire, `0.35 ms` swap). **Still open:**
  interactive `Default`-desktop foreground repeats of the post-VK-06 build,
  physical direct-NVIDIA display route (MUX/external monitor), battery/DC power
  states, and physical AMD/Linux/macOS visible pacing.
- [x] **VK-03 — P1, implementation: finish bounded device admission and recovery.**
  Audit fixed-size instance/extension enumeration, optional extension truncation,
  the explicit-device index limit and retry after later resource/device creation
  failure. Preserve explicit adapter selection. Exercise incomplete/error/capacity
  driver responses, automatic fallback, repeated restart and resource cleanup.
  Completed, 23 October: [complete inventories and adapter retry](../vulkan-device-selection.md#complete-inventories-and-adapter-retry-23-october-2026-vk-03)
  replace every fixed-size or truncating list (probe layers/extensions, renderer
  instance and window extensions, the optional device-extension lookup, present
  modes, an eight-image swapchain cap) with complete, fail-closed inventories.
  Automatic starts resume on the next compatible adapter after a logical-device,
  swapchain or resource failure (bounded to four); explicit `r_vkDevice` choices
  never substitute and accept indices to 255. 107 native fake-driver cases, the
  production startup route against adapter doubles and hardware drills
  (`r_vkStartupFailureDevice`) on NVIDIA/Dozen/Intel cover it; three repeated
  `vid_restart`s in airdefense1 held Vulkan memory at the same blocks and
  allocations. Physical AMD, Linux and MoltenVK qualification stays under VK-01.
- [x] **VK-04 — P1, qualification and targeted implementation: authored material
  parity.** Expand executable GLSL/ARB and VFS-override coverage across mixed and
  custom lighting, alpha/translucent receivers, animated models, texgen, decals,
  `_currentRender`/`_currentDepth`, offscreen views and reloads. Implement reproduced
  missing semantics; do not recreate the existing program translator/executor.
  Require visible paired GL/Vulkan results, bounded resources and safe rejection.
  Make rejection visible and intentional: current failed authored GLSL/ARB stages
  are skipped, while failed diagnostic translation of a stock pair retains its
  native path. Specify the supported subset and missing-stage/material/frame
  fallback policy; test appearance, diagnostics and recovery after reload. Existing
  per-program compile/allocation diagnostics should be retained, not recreated.
  Progress, 23 October: the [rejection, capacity and fallback policy](../vulkan-material-programs.md#rejection-capacity-and-fallback-policy-23-october-2026-vk-04)
  is specified and implemented. Skips are per stage and reported once per program
  and reason; `reportShaderPrograms` lists state, diagnostics, draws, skips and
  stale versions. The 256-version table evicts frame-safe stale versions instead
  of filling for good, a full ARB table no longer ends the session, the
  per-frame draw and program-pipeline limits are raised, and capacity warnings no
  longer repeat every frame. Shader parameters with no Vulkan value follow GL
  (registers or default) instead of skipping the stage, and authored pipelines
  honour alpha-to-coverage. The [paired laboratories](../vulkan-material-programs.md#laboratory-results-on-the-committed-build-23-october-2026)
  pass on a clean build of that commit: authored GLSL (20 controls), live reload
  and repair (16) and translated ARB (15), each within one display level of
  OpenGL with exact recovery images and no validation messages. Capacity and
  eviction limits, the authored-lighting laboratory and mod content remained open
  at that checkpoint. Progress, 3 November: [compiler-storage recovery](../vulkan-material-programs.md#compiler-storage-recovery-3-november-2026-vk-04)
  fixes rejection of large-source edits before the version table fills. Validated
  GPU runs now cover 271 small-source versions and 181 padded-source versions,
  safe eviction at both limits and exact reload/restart recovery. Descriptor,
  uniform and pipeline exhaustion, broader authored lighting and mod content
  remain open. The integrated-build lighting repeat passes all 26 independent
  controls per backend, but its strict full-frame comparison still fails five
  shadow-boundary pixels across three cases; the image gate remains unchanged.
  Progress, 4 November: [native draw-resource controls](../vulkan-material-programs.md#draw-resource-failure-and-capacity-controls-4-november-2026)
  exercise the four-pool descriptor quota, four-MiB uniform ring, 512-entry
  pipeline cache and frame-slot recovery on Windows and Linux. A reproduced
  descriptor-allocation failure no longer consumes unused uniform reservations
  and starves later draws. Real uniform-pressure controls now pass on NVIDIA
  and Intel, including load reduction, reload and restart, with all sixteen
  GL/Vulkan image pairs within one display level. Pipeline pressure reproduced
  new programs remaining absent after reload; the existing eviction policy now
  reclaims safely retired stale versions when their pipelines fill the cache.
  Both adapters pass the corrected pipeline-pressure sequence with exact
  recovery and all sixteen GL/Vulkan pairs within one display level.
  Descriptor-driver failure on GPU, broader lighting and mod-content
  qualification remain open.
  Progress, 6 November: the [real-driver descriptor drill](../vulkan-material-programs.md#descriptor-refusal-on-real-drivers-6-november-2026)
  (`r_vkMaterialDescriptorPoolTest`) passes on NVIDIA and Intel. Both drivers
  refuse over-quota authored draws, skipped redundant stages leave images
  unchanged, and skips stop once both frame slots return to production pools.
  Reload and restart with and without the drill recover exactly; all sixteen
  GL/Vulkan pairs are within one display level. The descriptor-driver subpoint
  is closed. Broader lighting/mod content and the strict lighting gate remain.
  Progress, 6 November (depth): [clip-space depth control](../vulkan-material-programs.md#clip-space-depth-control-6-november-2026-vk-04)
  makes Vulkan clip and round depth as OpenGL does where `VK_EXT_depth_clip_control`
  exists (NVIDIA and Intel here). The three point-stencil pixels of the strict
  lighting comparison are gone on NVIDIA. One point-map and one projected-map
  shadow-filter pixel remain, unchanged by the convention, so the gate stays
  failed. The change exposed and fixed a second depth remap in displaced
  authored vertex shaders; all three authored laboratories pass again.
  Progress, 9 December: [authored lighting strict parity](../vulkan-material-programs.md#authored-lighting-strict-parity-and-regression-fixes-9-december-2026-vk-04)
  now passes all 26/26 full-frame GL/Vulkan comparisons on NVIDIA RTX 4060 Laptop
  (`maximumError <= 2`, `overTolerancePixels = 0` on every case, including
  `mapped` at max 2 and `projected_mapped` at max 1, zero GL debug warnings and
  zero Vulkan validation errors). The qualification also caught and repaired
  three regressions: ASE `*MESH` reset in `Model_ase.cpp` zeroing `*NODE_TM`
  normal transforms, `ModernGLExecutor` clearing `GL_TEXTURE_COMPARE_MODE`
  without invalidating ARB2's shadow depth-sampling cache (`GL debug id=131222`),
  and Vulkan level-load material precaching emitting warnings for unrendered
  broken/incomplete shaders ahead of draw time. All four VK-04 laboratories
  (authored lighting 26/26, material programs 20/20, translated ARB 15/15, live
  reload 16/16) pass strict GL/Vulkan comparison on NVIDIA; Intel Iris Xe passes
  all 26 independent lighting controls and `projected_mapped` (`max = 1`, `0`
  over 2 levels) under the pinned `enhanced` preset, leaving only cross-vendor
  reference differences (1 background stencil-edge pixel and 9 point-cube filter
  pixels vs the NVIDIA GL reference). Broader mod-content coverage remains open.
  Completed, 11 December: [expanded parity, ARB VFS override verification and VK-04 closure](../vulkan-material-programs.md#expanded-parity-arb-vfs-override-verification-and-vk-04-closure-11-december-2026-vk-04)
  adds hardware MSAA `alphaToCoverage`, exact `GL_GREATER` `alphaTest`,
  translucent authored `customLighting` stencil-shadow fallback under mapped
  requests, texgen normal/skybox/POT fixes, chained `sampler2D` helper Y-flip
  with safe mixed-overload rejection, built-in inverse/transpose matrices, safe
  ARB `RCP`/`RSQ`/`LG2`, ARB source-signature VFS override verification
  (`material_program_sources.json` / `VK_MaterialPrograms_NativeARBFamily`),
  startup sky warmup vertex-input repair, and four OpenGL reference parity fixes
  under default `r_rendererModernVisible 1`. On the final staged build
  (`r_vkValidation 1`, `--gl-debug`, zero validation or GL debug errors),
  `tools/tests/renderer_vulkan_material_parity.py` passes **21/21** strict
  full-frame GL/Vulkan comparisons on 0x MSAA NVIDIA (`max <= 2`, `0` over
  tolerance; exact `19,330` translucent shadow pixels, `maxDiffVsCpu = 0` on
  animated MD5 GPU skinning, `maxDiffVsPreReload = 0` on reload/restart),
  **21/21** independent controls on 4x MSAA NVIDIA (hardware `alphaToCoverage`
  reducing `perforated_glsl_exact` `orangePixels` `18,818 -> 9,102` on both
  backends, `max = 1` / `0` over tolerance on both perforated cutouts; 1–2px
  4x MSAA silhouette edges tracked under VK-07) and **21/21** independent
  controls on 0x MSAA Intel Iris Xe (11/21 strict vs NVIDIA GL). All four core
  laboratories also pass on the final build (lighting 26/26, programs 20/20,
  reload 16/16, ARB 15/15 — **98/98** strict paired controls), alongside
  42/42 compiler tests, 33/33 + 4/4 stock `.vfp` ARB translator tests,
  manifest/cache/resource/compatibility contracts, and live `game/airdefense2`
  validation (`91` translated `heatHazeWithMask.vfp` draws, `0` skipped, `0`
  validation errors, `0` incremental receiver-scan mismatches). Physical AMD,
  Linux and MoltenVK driver breadth remains under VK-01.
- [x] **VK-05 — P1, implementation and qualification: internal HDR and complex
  view composition.** Extend complete-scene admission for remaining baked/material,
  portal, capture, nested and authored-post combinations. Verify radiance, alpha,
  image orientation, exposure, reset and whole-view fallback. Current production
  PBR is display-referred; internal linear HDR and HDR monitor output are separate
  capabilities (HDR monitor output is VK-08). Share temporal/shadow acceptance with REN-03/REN-04 and HF-06.
  Progress, 23 October: [domain changes and late failures](../vulkan-hdr.md#domain-changes-settling-and-admission-counts-23-october-2026-vk-05)
  now keep per-domain exposure, invalidate temporal history on a flip, settle a
  linear view that missed its output, and release the accumulation after a failed
  combine. `rendererVulkanHDRInfo` reports the main view's outcome and per-map
  admission counts. The GPU self-tests pass under validation. No declined
  combination was admitted; classic ambient blends were shown unsafe to admit.
  Progress, 3 November: [in-frame HDR cubemap capture](../vulkan-hdr.md#hdr-cubemap-capture-3-november-2026-vk-05vk-07)
  now uses the existing float scene target without stretching the capture's
  viewport. This fixes a reproduced 81-level cube-face difference; all 42
  paired post/cubemap controls pass within one level, with exact main-view
  recovery. Complete-view material admission remains required. Tiled/out-of-frame
  captures and arbitrary portal/nested/material combinations remain open.
  Decision, 6 November: classic stock stages (non-replace/add blends, dynamic,
  texgen and cinematic stages, late sorts and the subviews that draw them) [stay
  display-referred](../vulkan-hdr.md#stock-content-stays-display-referred-6-november-2026-vk-05),
  matching OpenGL and retail, instead of being re-blended in linear light.
  Their admission scope is closed as declined by design. On Vulkan, requesting
  the linear scene on stock `airdefense1` and `process1` leaves every capture
  byte-identical, declines every main view and admits nothing. Authored post
  effects of admitted PBR views remain.
  Progress, 9 December: tiled captures of admitted PBR linear-HDR views pass
  `tools/tests/renderer_tiled_capture.py` (`linear-post`, `linear-direct`, plus
  `direct`, `post`, `restored`) on NVIDIA RTX 4060 Laptop with all 45/45
  GL/Vulkan per-tile comparisons within 1 display level (`max = 0` on all 18
  `direct` and `linear-direct` tiles) and zero validation errors.
  Completed, 11 December: [authored post, out-of-frame/tiled captures, complex views and VK-05 closure](../vulkan-hdr.md#authored-post-out-of-frametiled-captures-complex-views-and-vk-05-closure-11-december-2026-vk-05)
  fixes OpenGL's tiled linear-HDR scissor contract (`tr.tiledCaptureScissorSuppressed`,
  plus `tr.viewportOffset` in `RB_PresentSceneRenderTexture`), OpenGL's HDR-off
  PBR preview `[0, 1]` post-handoff clamp, OpenGL's main-view `SUBVIEW`/`REMOTE_CAMERA`
  linear-scene decline, Vulkan's in-frame preview capture target selection
  (`VK_TemporalPresentation_HDRCaptureInFrame`) and `temporalSceneTiled` reset,
  Vulkan's SP 0x MSAA game-owned temporal depth stamp (`VK_TemporalPresentation_EndView`),
  and `R_TemporalPresentation_PrintStatus_f`'s double-buffered frame-slot read.
  On the final staged build (`r_vkValidation 1`, `--gl-debug`, zero validation
  or GL debug errors), `tools/tests/renderer_vulkan_hdr_combinations.py` passes
  **21/21** strict GL/Vulkan comparisons on 0x MSAA NVIDIA (`max = 1` across
  every paired frame, TAA `max = 2`, `0` over 2 levels across all 18 cubemap
  faces `vk05_preview256`/`vk05_cube256`/`vk05_cube1024`, `640x1000`, `1920x600`,
  `1920x1200` with bloom + SMAA Ultra + authored GLSL post, all paired linear
  `.pfm` captures, `crt.fs` shader model `maxDiff = 1` on both backends,
  exposure discontinuities/faults `1/2/3`, and `maxDiff = 0` full-frame + `.pfm`
  restoration), **21/21** independent controls on 0x Intel Iris Xe, and **21/21**
  independent controls per backend on 4x MSAA NVIDIA. `renderer_tiled_capture.py`
  (`45/45` tiles on both NVIDIA and Intel), `renderer_vulkan_hdr_post.py`
  (`36/36` GL, `41/41` Vulkan, `42/42` pairs `max = 1`),
  `renderer_hdr_linear_capture.py` (`lifecycle` `18/18` GL & `20/20` Vulkan;
  `composition` `21/21` pairs), `renderer_hdr_stock_fallback.py` (GL & Vulkan on
  `airdefense1` / `process1`), `renderer_vulkan_hdr_gameplay.py` (all 4 SP/MP
  0x/4x runs with `r_vkValidation 1`), live `rendererVulkanHDRSelfTest`
  (`536` GPU fixtures twice across `vid_restart`), and all HDR math/unit/readback
  contracts pass. Physical AMD/Linux/MoltenVK driver breadth remains under
  VK-01, 4x MSAA silhouette edge parity under VK-07, and physical HDR display
  output under VK-08.
- [x] **VK-06 — P2, measured optimization: submission and resource lifetime.**
  Profile descriptor/pipeline churn, barriers, command recording, uploads and
  attachment reuse before changing them. Preserve GUI/transparency/post order,
  bounded caches and restart generations. Require matching output, resource
  plateaus and improved frame-time tails on a declared workload before promotion.
  Record decisions for indirect drawing/Hi-Z culling, parallel command recording,
  transfer/upload overlap and pipeline warm-up. Production currently uses one
  graphics queue; the timeline-semaphore bring-up test does not prove asynchronous
  production overlap. A measured decision to defer a mechanism is valid; adding
  it without a workload and correctness/benefit gate is not required modernization.
  Decision, 23 October (pipeline warm-up): deferred. The 6 October Intel Xe
  measurement of airdefense1 plus a full camera sweep created 33 pipelines in
  49 ms total (slowest 11 ms) from an empty cache and 4 ms (slowest 0.5 ms) from
  the persisted cache, which is written at shutdown and before each level load
  (`VulkanDevice.cpp`). Revisit only with a stock or mod workload whose
  first-encounter hitch exceeds that. The cache keeps one blob for the last
  device; switching adapters (including the new automatic retry) discards it.
  Indirect/Hi-Z, parallel recording and upload overlap still need their profile.
  Progress, 3 November: [opt-in executor counters](../vulkan-resource-profiling.md)
  expose descriptor reuse/churn, mapped-ring uploads, target changes, rendering
  scopes, barriers and submissions alongside the existing memory/pipeline report.
  They introduce no GPU wait/query and do not establish production overlap.
  Short diagnostic intervals kept heap/pipeline counts stable with negligible
  descriptor churn. The linked profile records measured reasons to defer new
  cache/warm-up, indirect/Hi-Z, parallel-recording and transfer mechanisms;
  it does not promote an optimization or close the broader timing/soak gates.
  Progress, 4 November: a longer stock-map tour reproduced table exhaustion at
  a video restart because old maps' purged images were reloaded. The
  [residency correction](../vulkan-resource-profiling.md#restart-residency-failure-4-november-2026)
  keeps those handles lazy, preserves checked recovery and reports live image
  slots. Native controls pass on Windows and Linux. Corrected two-cycle tours
  complete all 16 map stops on both NVIDIA and Intel, peak at 2,372 of 4,096
  image slots, and report no Vulkan/validation warnings. Same-map allocation
  and process-memory growth remains recorded; these bounded tours do not
  establish long-session plateaus or promote an optimization.
  Progress, 6 November: the [five-cycle soak](../vulkan-resource-profiling.md#five-cycle-soak-6-november-2026)
  ran 40 stops on the clean `1243eb6a` package on NVIDIA, Intel and GL, all
  passing, with no validation messages. After the first cycle, Vulkan process
  growth (at most 94 MiB on NVIDIA and 60 MiB on Intel over three cycles) is no
  larger than GL's 97 MiB. Heap allocations stay 12 or 13 above resident images
  throughout. The remaining one slot per cycle was traced, by listing every
  image, to the retained interface's layer pool (capped at 48 slots and
  256 MiB, with reuse and eviction) and a second loaded copy of one core1
  objective image. Both are bounded front-end pools, not Vulkan lifetime
  defects. This closes the long-session plateau evidence. What remains is
  promoting an optimization with improved frame-time tails, which the
  measured deferral decisions above do not yet justify.
  Progress, 24 November: [resident static geometry](../vulkan-resource-profiling.md#resident-static-geometry-24-november-2026)
  is the first promoted optimization. A CPU profile of the Air Defense 1
  sweep put 23.5% of the back end in copying geometry into the frame rings
  every frame. Vertex streams that outlive their frame are now copied once
  into a persistent buffer (`r_vkStaticGeometry`, default 1), keyed on the
  vertex cache header and a new per-allocation serial so a recycled header
  can never alias. In one launch with interleaved windows the upload time
  fell from 439 to 238 microseconds a frame at a still view and from 527 to
  262 in a sweep, and ring traffic about halved. Frozen captures are
  bit-identical off, on and after a restart; the comparing mode
  (`r_vkStaticGeometry 2`) found nothing in about 60,000 draws; a native
  harness covers the lifetime rules. Shadow maps on devices without packed
  24-bit depth (AMD, Apple) take plain 32-bit float depth instead of the
  stencil-carrying form nothing read, half the memory, bit-identical here
  through the `r_vkShadowDepthFormatTest` drill. Still open: the presented
  frame-time tails this task asks for (no quiet machine or sampling profiler
  after the change) and index streams.
  Progress, 24 November, later: the two OpenGL shadow-map savings Vulkan
  lacked were [measured](../vulkan-resource-profiling.md#shadow-map-savings-from-opengl-24-november-2026),
  each before it was kept, and one landed. Point shadow cubes are drawn as
  one six-layer target, the caster vertex shader naming each face
  (`r_shadowMapPointLayered`, through `VK_EXT_shader_viewport_index_layer`; a
  device without it keeps one rendering scope a face). On Hub 2 with ten
  cubes redrawn a view the shadow pass's recording time fell from 0.74 to
  0.60 ms in six pairs of six, and with three cubes composing in a frozen Air
  Defense 1 battle its floor fell by 0.02 ms and the point pass's GPU time by
  0.01 ms in eight pairs of eight. Frozen captures are bit-identical layered
  and face by face, and the validation layer reports nothing, on the RTX 4060
  and on the Intel Iris Xe. The whole-light
  cascade's cached still scenery (`r_shadowMapCascadeFarCache`) was
  prototyped through the cache phase and the compose scope, found
  bit-identical, and left out: it removes 20 to 176 caster draws a view (0.01
  to 0.04 ms of recording), but copying the tile back costs as much GPU time
  as the drawing it replaces at Quality and more at Ultra. The shadow pass's
  GPU time rose by 0.03 ms on Air Defense 1 and by 0.12 ms at Ultra, and did
  not move on Convoy 1. The Vulkan shadow report gained the pass's caster
  draws and indexes, its cube rendering scopes and its CPU time. Two costs
  the measurements exposed stay open: a depth tile copy takes about 0.05 ms
  on this GPU, which makes the cache phase the largest part of Hub 2's shadow
  pass, and a light with any cutout caster draws both ownership maps in full
  (566 caster draws a view on Convoy 1).
  Progress, 9 December 2026: added per-command-buffer vertex/index buffer bind
  deduplication (`VK_Exec_CmdBindVertexBuffer` / `VK_Exec_CmdBindIndexBuffer`)
  and scoped ambient pipeline/set-0/depth-state caching (`vkAmbientStageBindCache_t`)
  in `src/renderer/Vulkan/vk_GuiExecutor.cpp`, with skip counters reported by
  `rendererVulkanMemoryInfo` (`r_vkResourceProfile 1`). Verified over 30-frame
  captures with `r_vkValidation 1` (`0` errors on all three maps): `game/airdefense1`
  skips `1,230 / 2,280` (`53.9%`) ambient pipeline binds, `480 / 2,280` (`21.1%`)
  set-0 binds, and `720 / 330` exact VB/IB binds; `game/hub2` skips `600 / 1,050`
  (`57.1%`) ambient pipeline binds and `150 / 1,050` (`14.3%`) set-0 binds; and
  `game/convoy1` skips `1,290 / 2,610` (`49.4%`) ambient pipeline binds, `120 / 2,610`
  (`4.6%`) set-0 binds, and `240 / 390` exact VB/IB binds ([report section 41](../performance-report.md#41-cross-backend-render-state-overhead--opengl-dof-gpu-timing-vk-06--fps-08--ren-12-9-december-2026)).
  Closed, 11 December 2026: reconciled resident static surface/interaction/shadow-volume
  index streams (`-63.6%` / `3.38 MB/frame` ring reduction on `airdefense1`, `56,445` verify
  hits with `0` mismatches); promoted five-level hierarchical stage-split dirty versioning
  and descriptor/image-memo caching (`VulkanStateCache.h`, `r_vkStateCache`, default `1`,
  native suite `tools/tests/renderer_vulkan_state_cache.py`) cutting Quality `2560x1440`
  pipeline binds by `71.8–85.1%`, dynamic state calls by `80.1–93.0%`, descriptor binds by
  `22.8–29.8%`, and image hash lookups by `35.8–39.8%` with `0 / 2,073,600` differing pixels
  across classic and shared-domain paths on `airdefense1`, `hub2`, and `convoy1`; promoted
  persistent dirty-rect composed projected shadow tiles (`r_vkShadowComposeDirtyRect`, default
  `1`, bounded 8-tile pool, hardware scissor locked to dirty rect, after rejecting `D32_SFLOAT`
  depth copies at `1.70 vs 1.59 ms`) cutting `hub2` `2048x2048` restored texels by `86.3–94.3%`,
  `shadowCache` GPU time `8.4x` (`135 -> 16 us`), and full-frame GPU time by `-136 us` on `hub2`
  and `-122 us` on `convoy1` with zero moving-caster shadow ghosts; verified paired
  visible-windowed `ABCD-DCBA` and live ABBA Quality `2560x1440` presented frame-time tail
  improvements (`airdefense1` back-end submit `-24.5%`, live `p50/p99` `-11.3% / -6.8%`;
  `hub2` `p95` `-27.4%`, GPU `p99` `-143 us`; `convoy1` submit `-28.4%`, `p50/p95/p99`
  `-19.8% / -19.5% / -28.7%`), `0` `r_vkValidation 1` errors/warnings across NVIDIA RTX 4060
  (`591.74`) and Intel Iris Xe (`101.5590`) including `vid_restart` and shared-domain toggles,
  SP/MP HDR gameplay continuity (`renderer_vulkan_hdr_gameplay.py`), and recorded explicit
  decisions deferring indirect/Hi-Z (tracked under `REN-16`/`FPS-08`), parallel command
  recording, steady-state per-frame ring transfer overlap (`CORE-11` async transfer handles
  asset uploads), and broader pipeline precompilation beyond persisted cache + async warm-up
  ([profile closure](../vulkan-resource-profiling.md#hierarchical-state-cache-dirty-rect-shadow-compose--vk-06-closure-11-december-2026),
  [report section 43](../performance-report.md#43-vulkan-hierarchical-state-cache-persistent-dirty-rect-shadow-compose--vk-06-closure-vk-06-11-december-2026)).
- [x] **VK-07 — P2, qualification: capture and developer diagnostics.** Compare
  Vulkan debug views and engine captures with their GL contracts for color/depth/
  stencil interpretation, cubemap faces, nested targets, clipping/depth hacks,
  MSAA resolves and resize/restart. Preserve capability-limited line/point sizes
  and intentional asynchronous diagnostic readbacks. Require labelled frame
  identity, bounded deferred resources and no accidental current-frame wait or
  stale result presented as current. Use engine-generated captures throughout.
  Progress, 23 October: the [capture inventory](../vulkan-captures.md) records every
  readback's timing and identity. `glReadPixels` no longer returns a cleared
  frame or a skewed, resized rectangle as success, failed captures are not saved
  as screenshots, hidden-window frames are readable whatever the surface allows,
  and stencil readbacks print their frame, age, view and target and are dropped
  after a failed submission. Progress, 3 November: the [paired capture sequence](../vulkan-captures.md#cubemap-and-write-failure-qualification-3-november-2026)
  passes 121 RGBA/cubemap comparisons at each of 4x and 8x MSAA within one display level,
  with exact per-backend resize/restart recovery. Failed filesystem writes now
  fail screenshots, stop incomplete cubemaps and prevent incomplete probe reloads.
  Arbitrary nested targets and the remaining debug/readback combinations stay
  open; this fixture does not qualify all of VK-07.
  Progress, 4 November: [debug-view comparisons](../vulkan-captures.md#debug-view-qualification-fixture-4-november-2026)
  pass 25 pairs at each of 0x/4x/8x MSAA for 50–100% game-owned scene targets.
  Larger-target probes exposed GL debug readbacks using window dimensions;
  active-viewport/attachment sizing now corrects that path. Native extent,
  MSAA and state-restoration controls pass on Windows and Linux. The corrected
  34-case sequence passes at each of 0x/4x/8x MSAA from 50% through 200% scale,
  within the unchanged two-level full-frame limit and with exact reload/restart
  recovery. Actual cropped, offset and nested GPU comparisons remain open.
  Progress, 6 November: [tiled captures](../vulkan-captures.md#tiled-captures-6-november-2026)
  larger than the window repeated one tile on Vulkan, which ignored the tile
  viewport offset. Each view of a tiled frame now moves by the offset, and
  view scissors are cut at the attachment edge. On NVIDIA, Vulkan places every
  tile correctly (box-filtered correlation 0.999). 26 of 27 GL/Vulkan tile
  comparisons are within one display level; the remaining one is an OpenGL
  tile that repeats another. Tiling through the game-owned post-process target
  is wrong on both backends, identically.
  Progress, 6 November (tiled, closed): both backends offset views drawn
  *into* a render texture as well as views drawn to the window. Now only window
  draws take the tile offset; a view drawn into a target sized to the capture
  stays at the target's origin, and its composite moves instead. OpenGL and
  Vulkan (NVIDIA and Intel) now pass the gated `direct`, `post` and `restored`
  cases (box-filtered correlation 0.999 direct, 0.9998 post), and all 27
  GL/Vulkan tile comparisons on each device are within one display level.
  Progress, 6 November (views): the [nested/cropped/offset fixture](../vulkan-captures.md#nested-cropped-and-offset-views-6-november-2026)
  found that remote-camera captures into ordinary file textures (the stock
  `textures/common/camera1` idiom) failed on both backends. Those textures
  are block-compressed with mips, so Vulkan blitted into BC1 and OpenGL bound
  an incomplete framebuffer. Both now re-create such a destination as one RGBA8
  level of the capture size, as Quake 4's `glCopyTexImage2D` did. Nested,
  legacy-cropped nested and restarted nested views then pass on each backend
  and match within one display level. An `envshot` under the legacy crop
  drew each face at half size in a corner on both backends, because
  `BeginFrame` sizes `glConfig` to the capture. The window size is now kept,
  and non-window-sized captures skip that crop. Still open: Vulkan does not
  multisample views drawn straight to the window, as OpenGL's 4x MSAA window
  does: GUI `renderDef` edges (112 pixels, at most 11 levels) and a remote
  capture inside an `envshot` face (113 edge pixels).
  Progress, 6 November (MSAA): [window-view multisampling](../vulkan-captures.md#window-view-multisampling-6-november-2026)
  renders those views into a seeded, window-sized multisampled target in the
  swapchain's row order and copies their rectangle back. On NVIDIA the whole
  view sequence now passes, both differences included, and they return with
  `r_vkWindowViewMultisample 0`. Capture views stay single-sample, as on
  OpenGL. Intel's multisampled edges still differ from NVIDIA's OpenGL
  reference.
  Progress, 6 November (stencil): the [stencil debug fixture](../vulkan-captures.md#stencil-debug-views-and-the-weapon-depth-hack-6-november-2026)
  found that the debug tools started with an undefined scissor test, so
  `r_showShadowCount` counted different areas on each backend (overdraw 1.8 on
  OpenGL, 3.9 on Vulkan). The tools now enable it themselves. Shadow- and
  light-count images and their printed overdraw then match exactly at 0x and
  4x, and the weapon depth hack's depth view is within one level. At 4x, lit
  geometry edges still differ in up to 20 pixels, by up to 8 levels.
  Progress, 24 November (OpenGL parity audit): a walk of the OpenGL back end
  against Vulkan's, pass by pass and cvar by cvar, found settings and
  diagnostics Vulkan ignored. Fixed, each compared with OpenGL in frozen
  captures: the Ambient Light setting (`r_forceAmbient`: the lift is +66.8
  display levels on OpenGL and +66.9 on Vulkan at the same view, where
  Vulkan drew none); the Weapon FOV setting (`cl_gunfov`, with its temporal
  motion vectors); `r_skipRender`; `r_singleTriangle`, which the `benchmark`
  command's "single tri" row depends on; the frame clear colours the debug
  tools pick (`r_clear` forms, `r_showOverDraw`, `r_lockSurfaces`,
  `r_singleArea`); and the back end's command counts in the renderer metrics
  and `r_debugRenderToTexture`. `com_speeds` reported a back-end time of zero
  on both renderers, because the counters were cleared before they were read;
  it now reports the frame's. Every render command OpenGL executes has a
  Vulkan case.
  Progress, 9 December (remaining VK-07 parity & capture-tool gaps closed):
  (1) opt-in `r_portalsDistanceCull` fade quads now draw on Vulkan right after
  interactions/light scale (`VK_DebugTools_DrawPortalFades`), using
  `viewDef->visibleAreas` and front-end image preloading so `r_vkRenderThread 2`
  stays race-free; stock `game/mcc_1` portals (`p3_half`, `p4_half`, `p4_full`)
  match OpenGL within 0.17–0.23 mean display levels (`p95 = 1.0`, `RT0` vs `RT2`
  `p95 = 0.0`). (2) `levelshotProbe` depth capture (`VK_Exec_CaptureLevelshotDepth`)
  now reads back the active main-view depth attachment on Vulkan (supporting D16,
  D24S8 and D32/D32S8, both row orientations, and automatic MSAA depth resolve)
  before debug tools draw; on `mp/q4dm1` (NVIDIA RTX 4060, `r_vkValidation 1`),
  GL 0x vs VK 0x agree with `100.00%` sky-mask match and `depth_rel_p95 = 0.000018`,
  and VK 4x MSAA resolves identically (`depth_rel_p95 = 0.000000`). (3) Authored
  GLSL Gaussian sample-array parameters (`gaussianSampleOffsets`, `_Horizontal`,
  `_Vertical`, `gaussianSampleWeights`, `gaussianSampleWeights2`) are shared with
  OpenGL via `GaussianBlurCore.h` and lowered by `oq4material::CompileGLSL` into
  an opt-in extended std140 uniform block (`UniformBlockWithArrays`, preserving
  the 1,328-byte `UniformBlock` for non-array shaders); 2D and separable 1D
  authored blur materials match OpenGL with `p95 = 0.0` (mean `0.15–0.29`), and
  `MaterialCompilerTest` (40 cases) and `renderer_vulkan_material_resources.py`
  pass. (4) `VK_EXT_debug_utils` is now enabled whenever the loader provides it
  (without requiring `r_vkValidation 1`), naming core device/swapchain/sync,
  ring, pipeline layout, image/view, authored shader module and
  `idRenderTexture::ApplyDebugLabel` objects and bracketing every GPU phase and
  major pass with balanced `vkCmdBeginDebugUtilsLabelEXT`/`End` regions; all
  checks pass with zero Vulkan validation errors.
  Progress, 9 December (oversized tiled screenshots, direct mirrors, and
  `_currentDepth` swizzle): `VK_GuiExecutor_ReadPixels` now resets per-slot
  frame rings, transient descriptor pools, and deferred destroys on
  `resumeAfterReadback`, fixing the 10240 x 5760 (64-tile) Vulkan partial-fill
  bug (both `post` and `direct` fill 64/64 tiles cleanly with `r_vkValidation 1`,
  and `renderer_tiled_capture.py` passes 45/45 GL/Vulkan tiles within 1 level).
  Direct `SS_SUBVIEW` mirrors under `r_ssao`/`r_celShading` world-depth captures
  now run snapshot phases depth-only before a depth-only clear and sort-ordered
  fill, and sampled depth `VkImageView`s apply `(R, R, R, 1)` luminance swizzle
  with separate identity attachment views, matching OpenGL on REN-01 Room A/B
  (`mean = 0.11`, `p99 = 1.0`, `r_vkRenderThread 0/2`, zero validation errors).
  Closed, 11 December (cross-vendor 4x MSAA resolve/MCS parity, full diagnostics
  parity, depth-hack precedence & deferred-destroy telemetry): `color_resolve.frag`
  now quantizes resolved `UNORM8` averages deterministically with downward
  halfway-tie rounding matching OpenGL/NVIDIA across 1x–16x MSAA (exact byte
  check tightened in `VK_Exec_TestColorResolveCase`), and `VK_Exec_CopyRender`
  on Intel (`0x8086`) routes partial-rect MSAA resolves through full-extent
  scratch (`avoidPartialDirectResolve`) and `RGBA8` shader resolve—eliminating
  Intel Iris Xe 4x `view-nested` errors (`max=160, over2=323 -> max=1, over2=0`,
  pass), passing all `6/6` `cropped-cube` faces (`max <= 1`), and cutting
  `view-nested-cropped` by `98.8%` (`2,796 -> 34` px, zero Gen12 MCS
  corruption). Added `VK_UsesWeaponDepthRange` across all Vulkan 3D passes so
  `modelDepthHack != 0` overrides the `[0, 0.5]` weapon depth range as on
  OpenGL, added `RB_ShowOverdraw()` to `VK_GuiExecutor_Draw2DView` for 2D/3D
  overdraw parity (fixing 4x MSAA `r_showOverDraw 1`), and added
  `vkDeferredDestroyPeakSlot` / `vkDeferredDestroyFlushedTotal` telemetry to
  `VK_Device_PrintMemoryInfo`. Verified with `r_vkValidation 1` (`0` errors
  across all 12 Vulkan runs on RTX 4060 `591.74` and Intel Iris Xe `101.5590`):
  `renderer_vulkan_vk07_contract.py` (including compiled native C++ unit tests
  for `wideLines`/`largePoints`, depth-hack matrix/range precedence, and async
  stencil formatting), `renderer_vk07_diagnostics_capture.py` (`18/18` pass vs
  GL at 0x on both NVIDIA and Intel, `18/18` pass at `100.0%` at 4x on NVIDIA,
  exact `63.6` async labelled stencil overdraw, exact `0 -> 32,385` oblique
  mirror clipping, exact 3x `vid_restart` recovery with `overflow=0`),
  `renderer_tiled_capture.py` (`45/45` tiles on NVIDIA & Intel, `max <= 1`),
  `renderer_debug_capture.py` (`34/34` at 4x NVIDIA, `max <= 1`),
  `renderer_view_capture.py` (`12/12` NVIDIA, `6/6` cube + `nested` pass on
  Intel), and live `rendererVulkanRenderTargetsSelfTest` (`peakSlot=564 > 512`
  drained to `overflow=0`, `flushed=1654` on both GPUs); see
  [capture closure](../vulkan-captures.md#intel-4x-msaa-resolvemcs-parity-diagnostics-parity-depth-hack--deferred-destroy-qualification--vk-07-closure-11-december-2026).
- [ ] **VK-08 — P2, implementation: HDR display output.** Present on HDR10 and
  scRGB displays. Today the swapchain is always 8-bit sRGB
  (`VK_COLOR_SPACE_SRGB_NONLINEAR_KHR`) and both tone curves end at SDR white,
  so the RGBA16F scene of VK-05 never reaches the display as HDR.
  Swapchain: enable `VK_EXT_swapchain_colorspace` where present and choose HDR10
  (10-bit, `HDR10_ST2084`) or scRGB (FP16, `EXTENDED_SRGB_LINEAR`) from what the
  surface reports, with `VK_EXT_hdr_metadata` where the device offers it; every
  other surface keeps the SDR swapchain. Display state: read SDL3's HDR state,
  SDR white level and headroom for the window's display, and follow changes
  (the operating system's HDR switch, a move to another monitor) by recreating
  the swapchain, without `vid_restart` or an application restart.
  Output transform: retarget the stock and PBR filmic curves to the display's
  peak instead of 1.0, convert Rec.709 to Rec.2020 and PQ-encode for HDR10, and
  scale scRGB so paper white lands where the user set it. The 6 November
  decision stands: stock content stays display-referred, and its added range
  comes from the curve's shoulder, not from re-blending classic stages in linear
  light. Exposure, auto exposure, bloom and TAA keep their scene-domain
  behaviour. Composition: authored post effects, SMAA, the HUD, menus and the
  retained interface, subtitles, cinematics and loading screens stay SDR and are
  placed at a paper-white level in the output pass; no SDR element exceeds it.
  Settings: HDR output (automatic or off), peak brightness, paper white and a
  calibration screen, following the [UI visual design](../ui-visual-design.md) with
  `#str_*` entries in every language table, and requested and effective state
  with the reason for any fallback in `gfxInfo` and `rendererVulkanHDRInfo`.
  Captures: screenshots, levelshots, save previews, `envshot` and light-grid and
  probe bakes stay SDR and match the SDR presentation; an HDR capture format is
  a separate decision. Boundaries: OpenGL, GLES and Apple GL stay SDR and say
  so; VR presents SDR through OpenXR; MoltenVK, Linux and Steam Deck OLED
  (gamescope) qualify only where their Vulkan surfaces report HDR colour
  spaces, and otherwise fall back. Acceptance: on a physical HDR10 monitor
  under Windows, and on the scRGB path, stock `airdefense1` and a PBR laboratory
  scene show highlights above paper white without clipping or hue shifts; the
  interface at paper white matches its SDR appearance; switching HDR in the
  operating system and moving between SDR and HDR monitors recover cleanly with
  no stale swapchain; HDR output off is byte-identical to the current SDR
  presentation; captures are unchanged; and the output pass is priced under
  FPS-01. Qualification needs an HDR display and the owner's review.
  Progress, 29 November: [implemented](../vulkan-hdr.md#hdr-display-output-29-november-2026-vk-08),
  off by default (`r_hdrOutput 0`). The frame is composed unchanged in the SDR
  format; with HDR output it lands in a composition image and one output pass
  writes the HDR10 or scRGB image from it, so SDR output and every capture
  are untouched by construction. Scene highlights come from a per-pixel gain
  that re-expands the tone curve's shoulder where the finished frame still
  shows the tone-mapped scene; it needs `r_hdrToneMap 1`, and without it the
  frame presents at SDR levels. Settings rows (HDR Output, HDR Peak
  Brightness, HDR Paper White, HDR Calibration Pattern) apply at once, in
  twelve language tables. The development display is SDR and its surface
  lists no HDR colour space, so the evidence is the output transform measured
  on a hidden window's stand-in images (`renderer_hdr_output.py`, 17 checks,
  no validation messages) and `hdr_output_math.py`.
  Progress, 11 December 2026: all non-hardware-blocked VK-08 items are now
  complete and verified on both NVIDIA RTX 4060 Laptop and Intel Iris Xe with
  `r_vkValidation 1` (`0` errors) — see
  [11 December 2026 checkpoint](../vulkan-hdr.md#hardening-dedicated-calibration-screen-multi-vendor-pbr--fps-01-cost-pricing-11-december-2026).
  Completed: dedicated full-screen HDR calibration screen (`r_hdrOutputCalibration 2`,
  `hdrCalibration-panel` in desktop, Awakening and touch retained UIs across all
  12 language tables `#str_234157..#str_234166` with live Peak Brightness, Paper
  White, SDR Tone Curve `Gamma 2.2` / `Piecewise sRGB`, Reset to Automatic and
  Done over strictly paper-white UI framing); post-SMAA-blend HDR scene
  reference refresh eliminating pre-AA highlight edge halos (`renderer_hdr_output.py`
  `20/20` at `100.0000%` on both NVIDIA and Intel including `r_postAA 2`, mode 2
  calibration, `r_hdrOutputSDRCurve 1` and `vid_restart` recovery); admitted
  linear PBR laboratory HDR10/scRGB qualification on both GPUs (`100.0%` match,
  `45.3%` above paper white, `maxHueRatioErr 0.00087`, `0` SDR screenshot diff
  pixels); `VK_EXT_hdr_metadata` live `paperWhite` (`maxFrameAverageLightLevel`)
  tracking and SDR-off display-generation in-place refresh without redundant
  swapchain recreation; native C++ swapchain/metadata contract suite
  (`tools/tests/renderer_vulkan_vk08_contract.py`); OpenGL SDR fallback check;
  and FPS-01 GPU phase timers (`VK_GPU_PHASE_HDR_OUTPUT_REF` /
  `VK_GPU_PHASE_HDR_OUTPUT`, combined `0.11–0.39 ms` on RTX 4060 and
  `0.43–2.46 ms` on Intel Iris Xe across 720p/1080p/1440p). **Still open
  (hardware-blocked on the SDR-only `BOE09F9` development display):** physical
  HDR10/scRGB monitor visual review by the project owner, live OS HDR toggle /
  monitor-move swapchain presentation on real HDR hardware, and Linux
  (gamescope/Steam Deck OLED) / MoltenVK HDR surface qualification.
