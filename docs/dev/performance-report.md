# Frame-rate report: 0.13.2 against the current source

Measured 7-8 November 2026 on the RTX 4060 Laptop (section 2); the 0.13.2 baseline is
the tag rebuilt with the same per-frame logging as the current source and validated
against the release binary. Section 10 declares the FPS-01 budgets from the reference
run of the evening of 8 November; section 11 re-tiers the presets to refresh classes
(FPS-02) and redeclares the budgets from the run of 9 November. The run chain's output lives under `.tmp/perf-suite/`
(appendix); the plan it feeds is the FPS category of the
[development roadmap](roadmap.md#frame-rate-recovery-and-performance-budgets).

## 1. Summary

- **The frame-rate drop since 0.13.2 is the current Ultra preset, not slower code.** At
  2560x1440 on OpenGL the current Ultra runs the seven stock-map scenes at 19-58 fps where
  0.13.2's Ultra ran them at 125-303; the same current binary at the 0.13.2 settings runs
  them at 119-273, within noise of 0.13.2 in five scenes (section 3.1). The settings carry
  12-49 ms of every 25-53 ms frame; the code carries at most 0.6 ms.
- **What the Ultra frame is made of (OpenGL).** The 16-sample RGBA16F scene target is the
  largest single cost, 12-29 ms per frame, because every forward lighting pass shades 16
  samples per pixel; 4 samples double the frame rate everywhere, 8 samples recover 36-52%
  (section 4.2). Shadow maps are the indoor residual: 33 of hub2's 54 ms, 30 of them
  point lights whose six cube faces re-render whenever a caster moves (section 4.1). The
  screen-space chain (SSAO at full resolution, 16-sample motion blur, tone map, bloom,
  SMAA ultra) is 10-14 ms at 16 samples. The GPU is the limit in every scene (section
  4.3).
- **Vulkan renders a different Ultra.** The device offers 2, 4 and 8 colour samples for
  the scene format, so the backend clamps the preset's 16 to 8 and the current Ultra runs
  1.7-2.7x faster there (50-121 fps). At equal settings the Vulkan backend regressed where
  OpenGL's did not: +0.8 to +2.3 ms per frame in every scene, 85-90% of it GPU-side draw
  time; 1.3 ms of the airdefense1 share is the soft-particle depth capture, a feature
  0.13.2's backend did not draw, which breaks the forward render pass to resolve the
  8-sample depth; the five backend features added since 0.13.2 that stay on at those
  settings cost nothing measurable (section 3.3).
- **The one OpenGL equal-settings regression is the retained HUD in storage2.** The scene
  is CPU-bound at 3.4 ms per frame, and the retained HUD's layer composition binds an
  offscreen target per layer and mask, each bind flushing the 2D batch as a full-screen
  view: 17 two-dimensional views and 34 render-target commands per frame against the
  classic HUD's 7 and 17, about 0.4 ms of main-thread time, +0.5 to +1.2 ms of frame time
  depending on the scene's regime (section 6). The 2 October build equals 0.13.2 and the
  15 October build carries the step, bracketing the 8 October commit that made the
  retained HUD the gameplay HUD.
- **Fresh installs.** 0.13.2's auto-detected settings run airdefense1 at 229 fps uncapped
  (226 on Vulkan); the current build's Enhanced tier runs it at 190 on both backends
  and caps at 120 (section 3.2). The current build loads levels 20-45% faster.
- **Hitches.** The entity spawn path stalls 115-225 ms on both builds and backends
  (synchronous model, animation and sound loads). The current OpenGL Ultra pays 2-3x the
  first-use draw excess of 0.13.2 (resource builds at 16 samples), 4-16 ms on Vulkan with
  its restored pipeline cache. hub2 at Ultra shows 100-124 ms frames every turn from
  point-light cube re-renders; one 393 ms storage2 frame sat in the event pump (section
  5).
- **Headroom.** The current Ultra needs a 3-12x speed-up for 220 fps average and 180 fps
  1% low on this GPU; no optimization of its recipe closes that. 0.13.2's own Ultra meets
  220 only in the lighter scenes and 180 only in storage2. A re-tiered Ultra built from
  the measured levers lands near 100 fps at 2560x1440 on this laptop (section 7), so the
  targets have to be declared per tier and machine.
- **Deliverables.** `tools/tests/performance_suite.py` (scripted scenarios, per-frame
  traces, toggle ladders, attribution, hitch events, idle-launch retry, the report), the
  `profileFrameWork` CSV path and early stop, this report, and the roadmap's FPS-01 to
  FPS-09 (section 8) with the regression gate of section 9.
- **Budgets.** FPS-01 named this laptop the reference machine and declared a warm-mean
  and p99 budget per scenario for Ultra, Quality and Enhanced on both backends
  (section 10, `docs/dev/performance-budgets.json`); `performance_suite.py check` gates a
  candidate run against them.
- **Re-tiered presets.** FPS-02 rebuilt the three tiers from the measured feature costs
  to hold refresh classes on the reference machine on both backends: Enhanced 144 fps
  average and 90 fps 1% low, Quality 100/60, Ultra 75/45. All three meet them in every
  scene (Ultra 91-188 fps, Quality 120-238, Enhanced 166-298). The previous Ultra is
  now **Maximum**, an everything-on choice with no frame-rate target. Point-light cube
  maps were the lever: Ultra and Quality use 512 cubes, and Enhanced leaves point lights
  on stencil shadows. A fresh install caps at the display's refresh rate (section 11).
- **Caveats.** One shared development laptop; three launches
  that missed the foreground were repeated; the 25 September bisection build did not
  build in pass 2 and is bracketed by the equal 2 October build.

## 2. Test methodology

### Hardware and software

| Item | Value |
|---|---|
| CPU | Intel Core i7-13700H (14 cores / 20 threads, Raptor Lake, laptop) |
| GPU | NVIDIA GeForce RTX 4060 Laptop GPU, 8 GB, driver 591.74 (Windows driver 32.0.15.9174), max SM clock 3105 MHz |
| Display path | hybrid laptop: the Intel Iris Xe drives the internal 2560x1440 240 Hz panel, the RTX renders |
| RAM | 40 GB |
| OS | Windows 11 Home 10.0.26200 |
| Toolchain | MSVC 19.50 (VS 18), Meson 1.10.2, ninja 1.13; `--buildtype=debugoptimized -Db_ndebug=true` (the release configuration), x64 |

The machine is a shared development box and, since FPS-01, the project's reference
machine for frame-rate budgets (section 10). Each
launch records the system CPU load and the GPU utilisation, clock, temperature,
power and memory once a second (`load` in every `result.json`); the report quotes
those numbers where a run may have been disturbed.

### Builds under test

| Label | Source | Notes |
|---|---|---|
| `v0132` | tag `v0.13.2` (fcdd56967, 2026-09-14) rebuilt from source with the release flags; game libraries from the companion repository commit the release used (openQ4-game 8f411dbc) | carries the same per-frame logging command as the current build; runs with the unmodified release `pak0.pk4`/`pak1.pk4` (the engine's expected pak checksums were patched to the release values because a rebuild packs three load-screen images and 51 light-grid packs differently) |
| `v0132rel` | the published 0.13.2 Windows x64 release package, unmodified | validates the rebuild: same pacing snapshot numbers; no per-frame trace (the command does not exist there) and integer-millisecond percentiles only |
| `head` | `main` at d856fe6bb (2026-11-07) plus the frame-logging extension described below (now part of `main`) | built in a detached worktree with the same flags; `pak1.pk4` is split into `pak1.pk4` + `pak2.pk4` since the content-pack work |
| `headeq` | the same `head` binaries at the 0.13.2 Ultra settings | isolates code changes from settings changes |
| `b<sha>` | `main` at intermediate first-parent commits, one per week between the two tags | bisection builds, measured at the 0.13.2 Ultra settings against `v0132` |

### Settings

Every build is measured at its own **Ultra** preset (`applyPerformancePreset ultra`),
then `com_maxfps 0` and `r_swapInterval 0` (no frame cap, no vsync), fullscreen
2560x1440 (`r_mode -1`, `r_customWidth 2560`, `r_customHeight 1440`,
`r_fullscreen 1`, `r_fullscreenDesktop 0`). The first launch of each configuration
applies the preset and archives it; the measured launches start from that archived
configuration and re-assert the cap and vsync values on the command line.
`developer 1` and `logFile 2` are on, as in every other openQ4 timing harness, so
late-load warnings are visible in the logs.

The two Ultra presets are not the same preset:

| Setting | 0.13.2 Ultra | current Ultra |
|---|---|---|
| MSAA (`r_multiSamples`) | 8 | 16; on OpenGL this GPU really renders 16 samples (`GL_MAX_SAMPLES` 32; `Renderer AA: MSAA requested=16 effective=16 reason=active`) into the RGBA16F scene target, on Vulkan the device offers 2, 4 and 8 samples for that format and the backend clamps to 8 (`Forward render target MSAA: requested 16, effective 8`) |
| Post AA (`r_postAA`) | 1 (SMAA medium) | 3 (SMAA ultra) |
| Temporal AA (`r_temporalAA`) | 0 | 2 (automatic; stays off at native scale) |
| Shadow maps (`r_useShadowMap`) | 0 (stencil shadows) | 1: 4096 projected / 2048 point, cascaded (4), PCSS 13 taps, point lights shadow-mapped, 16384 atlas, unlimited updates per view |
| SSAO | 0 | 1, 32 samples, full resolution on OpenGL |
| Bloom | 0 | 1, 5 mips |
| HDR tone map | 0 | 1 (the RGBA16F scene target is on in both) |
| Motion blur | 0 | 1, 16 samples |
| PBR materials | 0 | 1 |
| Portal distance cull (`r_portalsDistanceCull`) | 1 | 0 (default changed in d361e62ea) |
| Speakers / falloff / radio | 6 / quadratic / 0.5 | device layout / linear / 0.9 |
| Frame cap (`com_maxfps`) | 240 | 240 (lifted to 0 for every measurement) |

`headeq` forces exactly the 24 cvars whose effective value differs between the two
archived Ultra configurations (`listCvars` diff) back to the 0.13.2 values;
everything else, including features that did not exist in 0.13.2 (asynchronous
sound decoding, precise frame wait, level image prefetch, the retained user
interface, the PBR material pipeline when off), stays at the current build's
defaults.

### Scenarios

All scenarios run on retail single-player maps from the Steam installation, are
driven entirely by console scripts (`g_autoExecAfterMapLoad`), and never synthesise
keyboard or mouse input. Camera motion is `benchmarkViewSweep 720 30000`: two full
turns in 30 s, driven by game time, so every build sees the same frustum sequence.
The player is in `god`/`notarget`/`noclip` so the scripted world runs undisturbed.
Each pass lasts 30 s plus a 1 s margin; pass 1 of a launch is the **cold** pass
(first use of shaders, models, sounds and interface documents after the load), pass
2 the **warm** pass. Each configuration runs three launches (rounds) per scenario,
builds interleaved within a round so thermal drift and background load fall on all
builds alike.

| Scenario | Map, area | Why it is in the suite |
|---|---|---|
| `outdoor_airdefense1` (core: outdoor, portal sky) | Air Defense 1, raised vantage 456 units above the landing zone (`setviewpos 10324 -6964 420 12 0 0`) | The classic opening: the whole valley with the portal sky, the distant refinery towers, the scripted marine/strogg battle, burning wrecks and BSE smoke columns. Long sight lines and the most visible areas per frame of any stock map. |
| `outdoor_convoy1` (core: outdoor, long distance) | Convoy 1, canyon vantage 460 units above the convoy road (`setviewpos -20115 56796 700 12 0 0`) | The longest sight lines in the campaign: the convoy road, canyon walls, vehicles, the refinery on the horizon under the portal sky, mostly terrain and static geometry with few effects, so it isolates visibility and draw-call cost. |
| `combat_airdefense1` (core: combat) | Air Defense 1, open battlefield west of the landing zone (`9400 -6700`) | A spawned wave of 8 strogg (marines, grunts, a gunner), 6 marines, a light tank and a gladiator fights around the player: AI think, pathfinding, weapon fire, projectiles, damage effects, ragdolls. The wave is respawned per pass so the warm pass sees the same workload as the cold pass. |
| `effects_airdefense1` (core: effect-heavy) | same battlefield | Twelve exploding barrels detonated one every 2.4 s during the window while four gunners (grenades), two light tanks (rockets) and four hyperblaster marines fight: explosion lights and shadows, debris, smoke, blaster glows, plus the preset's whole post chain (SSAO, bloom, HDR tone map, motion blur, SMAA/TAA). |
| `indoor_storage2` (additional: tight indoor) | Storage 2, upper deck at the tactical squad spawn (`-656 1264 -2688`) | Dim Strogg interior with 42 shadow-casting lights within 700 units; the map where the equal-settings regression was first seen. |
| `indoor_hub2` (additional: indoor shadow-heavy) | Nexus Hub 2 processing hall at the sentry spawn (`3568 -5780 -296`) | The densest shadow-casting light cluster of the campaign (55 within 700 units) in a tall multi-level hall: shadow-map atlas pressure, many interactions per surface. |
| `vehicle_walker` (additional: vehicle) | Walker, the mech bay; the player enters the walker by script | Vehicle physics and cockpit view with the level's scripted assault. |
| `transition_ad1_ad2` (transition) | Air Defense 1 then `map game/airdefense2` | Level-load and map-change cost; the loads of every other launch are recorded too (cold = fresh save path, warm = later rounds). |
| `hitch_firstuse` (hitch catalog) | Air Defense 1 battlefield, static view | One first-use event at a time with every frame recorded: `give all`, the first spawn of a model class (gladiator, light tank), the first explosion, and on the current build the first shot (`in_presentationViewProbeAttack`), the scope overlay (`testWeaponScope 1`) and the flashlight. |

Discarded candidates, for the record: the spawn points of storage2, medlabs, hub2,
putra, process2, dispersal, waste and hangar2 are dark start areas or cinematic
locks (the medlabs player is bound to the operating table and ignores
`setviewpos`); building_b's spawn and the Air Defense 1 positions around
(9200, -5400) are indoors; hangar1 starts in corridors.

### Measurements and definitions

- **Frame time** is the interval between consecutive frame starts on the
  presentation clock (`startMs` of consecutive rows in the per-frame CSV), i.e. the
  real cadence of presented frames.
- **Average fps** = 1000 / mean frame time over the 30 s window.
- **1% low** = 1000 / p99 frame time; **0.1% low** = 1000 / p99.9 frame time (the
  slowest 1% and 0.1% of frames). The suite also records the "slowest-1%-average"
  form.
- **Worst frame** = the longest frame in the window; **variance** is reported as the
  standard deviation and the coefficient of variation of frame times.
- A **hitch** is a frame longer than twice the median frame time of its pass.
- The engine's own `framePacingSnapshot` (present rate and p50/p95/p99/max) is
  recorded per pass as a cross-check; on the release 0.13.2 binary it is the only
  timing source (integer milliseconds).
- Per-pass tables report the median over the passes of a group (cold or warm); the
  spread of the per-pass averages is shown in brackets.
- The **settings share** of a gap is `head - headeq` (same binary, two presets); the
  **code share** is `headeq - v0132` (two binaries, one preset).
- A launch whose GPU stays idle (`nvidia-smi` utilization below 20% over the launch)
  while frames are being logged did not hold the foreground fullscreen window and
  rendered nothing. Three launches of the chain did this, each the first measured
  launch of its run and two of them with nobody at the machine; the current build then
  paces every frame at roughly 45 Hz with one swapchain recreation in the log, 0.13.2's
  Vulkan backend recreates its swapchain every frame and runs at 15 fps. The suite now
  waits three seconds before every client launch, repeats a launch whose GPU stayed
  idle (`--max-retries`, default 1, the first attempt kept under `round<N>_suspect<k>`),
  lists such launches under **Warnings** in the report and can leave them out of the
  tables (`report --drop-suspect`). The three were run again in phase 3; their first
  attempts are excluded from this document.

### Per-frame logging

`profileFrameWork <n> [csv]` already captured up to 60000 frames with a per-phase
split (wait, events, configuration, commands, session, draw, tail) but wrote only
when the requested count was reached. The suite needed a bounded-duration capture,
so the command now accepts an optional relative `.csv` path below the save path and
`profileFrameWork 0` stops early and writes the frames captured so far
(`src/framework/FrameWorkProfile.h` `Stop()`, `src/framework/Common.cpp`). The same
profiler was ported to the 0.13.2 worktree for the baseline rebuild (not shipped).

### Reproducing a result

```bash
python tools/tests/performance_suite.py list
python tools/tests/performance_suite.py run --output .tmp/perf-suite/matrix-gl \
  --config v0132=.tmp/stock-runtime/perf-0132:gl:own-ultra \
  --config head=.tmp/stock-runtime/perf-head:gl:own-ultra \
  --config headeq=.tmp/stock-runtime/perf-head:gl:eq-0132-ultra \
  --scenarios timed --rounds 3 --passes 2 --duration-ms 30000 --width 2560 --height 1440
python tools/tests/performance_suite.py report --runs .tmp/perf-suite/matrix-gl --out .tmp/perf-suite/matrix-gl/report
```

`report` writes `summary.md` (per-scenario tables, the build comparison with the
settings/code split and the 220/180 target factors, feature ladders for toggle runs,
the longest frames with their phase split, first-use events, level loads and the
per-launch load), `aggregate.json` and `passes.json`, plus one frame-time plot per
scenario. `--attribution` adds the renderer metrics, GPU timers and the 256-frame
benchmark capture to each pass, `--cpu-sample 20` records CPU stacks of pass 1 with
`tools/debug/cpu_sampler.py`, `--toggle LABEL=cmd;cmd` turns a launch into a
feature ladder (base, toggle, base, ...), `--shots` screenshots the view at the end
of each pass, and `--hidden`/`--windowed` run the scripts without the fullscreen
display (smoke tests only: hidden windows are capped at 60 Hz).

## 3. Results

### 3.1 OpenGL: both builds at their own Ultra, and the current build at the 0.13.2 settings

Three launches per build and scenario, interleaved; the warm pass (pass 2 of each
launch) is the steady state, the median of the three launches is shown. The full
per-pass tables, plots and the cold passes are in `.tmp/perf-suite/matrix-gl/report/`.

| Scenario | Build | avg fps | 1% low | 0.1% low | mean ms | p99 ms | worst ms |
|---|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | v0132 | 188.7 | 116.4 | 47.4 | 5.30 | 8.59 | 40.7 |
| | headeq | 169.3 | 87.6 | 50.8 | 5.91 | 11.41 | 29.3 |
| | head | 39.9 | 22.0 | 14.8 | 25.08 | 45.39 | 84.2 |
| outdoor_convoy1 | v0132 | 157.7 | 90.1 | 62.4 | 6.34 | 11.11 | 113.1 |
| | headeq | 160.2 | 91.4 | 65.8 | 6.24 | 10.95 | 19.7 |
| | head | 27.5 | 16.0 | 12.4 | 36.37 | 62.50 | 86.0 |
| combat_airdefense1 | v0132 | 125.0 | 72.5 | 55.3 | 8.00 | 13.79 | 41.4 |
| | headeq | 132.9 | 88.7 | 53.6 | 7.53 | 11.28 | 43.5 |
| | head | 25.4 | 16.7 | 12.7 | 39.44 | 59.84 | 161.1 |
| effects_airdefense1 | v0132 | 127.7 | 94.9 | 64.5 | 7.83 | 10.53 | 24.1 |
| | headeq | 119.4 | 62.4 | 43.1 | 8.37 | 16.03 | 35.1 |
| | head | 25.1 | 15.8 | 13.3 | 39.82 | 63.33 | 75.5 |
| indoor_storage2 | v0132 | 303.0 | 180.2 | 117.5 | 3.30 | 5.55 | 11.8 |
| | headeq | 272.7 | 147.9 | 85.7 | 3.67 | 6.76 | 26.0 |
| | head | 37.3 | 22.1 | 16.0 | 26.77 | 45.32 | 393.3 |
| indoor_hub2 | v0132 | 234.7 | 154.5 | 134.8 | 4.26 | 6.47 | 13.9 |
| | headeq | 232.1 | 154.8 | 130.5 | 4.31 | 6.46 | 15.2 |
| | head | 18.7 | 10.6 | 8.1 | 53.40 | 94.36 | 124.1 |
| vehicle_walker (one pass per launch) | v0132 | 217.5 | 164.0 | 87.1 | 4.60 | 6.10 | 17.5 |
| | headeq | 214.2 | 159.6 | 100.5 | 4.67 | 6.27 | 16.2 |
| | head | 58.0 | 36.2 | 28.8 | 17.23 | 27.63 | 39.9 |

The gap between the two Ultra experiences, split into the share the settings carry
(same binary, two presets) and the share the code carries (two binaries, one preset),
in milliseconds per frame of the warm pass:

| Scenario | head - v0132 | settings share (head - headeq) | code share (headeq - v0132) | code share, % of 0.13.2 frame | code share by phase (session / draw) |
|---|---:|---:|---:|---:|---|
| outdoor_airdefense1 | +19.78 | +19.17 | +0.61 | +11.5% | +0.21 / +0.38 |
| outdoor_convoy1 | +30.03 | +30.13 | -0.10 | -1.6% | -0.01 / -0.08 |
| combat_airdefense1 | +31.44 | +31.91 | -0.47 | -5.9% | -0.20 / -0.28 |
| effects_airdefense1 | +31.99 | +31.45 | +0.54 | +6.9% | +0.26 / +0.19 |
| indoor_storage2 | +23.47 | +23.10 | +0.37 | +11.2% | +0.04 / +0.33 |
| indoor_hub2 | +49.14 | +49.09 | +0.05 | +1.2% | +0.03 / +0.01 |
| vehicle_walker | +12.63 | +12.56 | +0.07 | +1.5% | +0.02 / +0.05 |

Cold passes (pass 1, the first 30 s after the level is live) differ little from the
warm ones on any build; the first-use costs fall inside the first seconds and the
window averages them out. The 0.13.2 and equal-settings builds show them as a higher
hitch count rather than a lower average (storage2: 86 frames above twice the median
cold against 51 warm on 0.13.2; 122 against 87 on headeq):

| Scenario | v0132 cold avg / 1% low | headeq cold avg / 1% low | head cold avg / 1% low |
|---|---:|---:|---:|
| outdoor_airdefense1 | 188.9 / 105.5 | 172.2 / 88.4 | 39.8 / 21.5 |
| outdoor_convoy1 | 150.9 / 91.9 | 156.3 / 88.2 | 23.4 / 14.6 |
| combat_airdefense1 | 113.4 / 59.0 | 127.4 / 76.0 | 25.6 / 17.2 |
| effects_airdefense1 | 132.2 / 94.7 | 131.2 / 66.3 | 25.1 / 15.6 |
| indoor_storage2 | 294.3 / 163.8 | 266.2 / 127.7 | 37.5 / 22.6 |
| indoor_hub2 | 232.9 / 152.9 | 232.0 / 145.3 | 19.4 / 11.4 |

What the OpenGL matrix establishes:

- **The frame-rate drop is the preset, not the code.** At the 0.13.2 settings the
  current build is within noise of 0.13.2 on convoy1, hub2 and the walker, faster in
  the combat wave, and 7-12% slower only in storage2, airdefense1 and the effects
  scene. The current Ultra preset costs 12 to 49 ms per frame on this GPU at
  2560x1440, which turns 125-303 fps into 19-58 fps.
- **The equal-settings difference is a renderer difference.** Of the +0.4 to +0.6 ms
  in storage2 and airdefense1, 0.33-0.38 ms is in the draw phase (renderer front end,
  backend and swap) and 0.04-0.21 ms in the session phase (game tic and
  presentation). Section 6 bisects it; the toggle ladders in section 4 price the
  features that exist only in the current build (retained HUD, soft particles, light
  grid, reverb, presentation interpolation).
- **The current build has more short spikes at equal settings.** Its 1% low is 18-34%
  below 0.13.2 in storage2, airdefense1 and the effects scene while the averages are
  within 12%. In the warm passes of the effects scene it has 183 frames above twice
  the median against 17 on 0.13.2; the extra spike time is 2.6 s of draw and 0.9 s
  of session over three launches. The combat wave shows the opposite (its 1% low is
  22% better), so this is scene-specific, not a general tail regression.
- **Levels load 35-45% faster on the current build**: airdefense1 in 7.1 s against
  10.3 s, convoy1 6.7 s against 10.7 s, hub2 3.2 s against 5.4 s, storage2 3.1 s
  against 4.8 s, walker 3.3 s against 5.4 s (engine `msec to load`, median of the
  warm launches).
- **Variance scales with the frame time.** Standard deviations are 0.7-1.9 ms at
  3-8 ms frames on both builds, 6-15 ms at the current Ultra's 25-53 ms frames; the
  coefficient of variation stays in the same 15-35% band, so the heavier preset does
  not add relative jitter beyond its longer frames, except for its outright stalls
  (section 5).

### 3.2 What a fresh install gets

The `own-default` configurations launch each build with no saved configuration and no
preset argument, so the build applies its own first-launch choice; the measurement then
lifts the frame cap and vsync like every other run.

| | 0.13.2 first launch | current first launch |
|---|---|---|
| Detection | legacy machine spec: `This system qualifies for Ultra quality!` (`com_machineSpec 3`, 7956 MB video memory) | `First-launch performance preset 'enhanced': dedicated GPU capacity; not a measured frame rate; GPU=discrete, RAM=40658 MiB, dedicated VRAM=8188 MiB, drawable=2560x1440, CPUs=20` |
| MSAA / post AA | 8 / SMAA medium | 2 / SMAA high, TAA automatic |
| Anisotropic filtering | 16 | 4 |
| Shadow maps | off (stencil) | 1024 projected / 512 point, 5 taps |
| SSAO / bloom / HDR tone map / PBR | off / off / off / off | 12 samples / on / on / on |
| Portal distance cull | 1 | 0 |
| Frame cap (`com_maxfps`) | 240 (the cvar default, untouched) | 120 (the Enhanced recipe) |
| Startup banner | `Quality profile: com_machineSpec=3 com_videoRam=7956 com_performancePreset='balanced'` | `Quality profile: com_machineSpec=0 com_videoRam=64 com_performancePreset='minimum'`, printed before the device exists; the detected tier is applied afterwards and `com_videoRam` is never corrected |

Uncapped, the two first-launch configurations are close; capped, they are not:

| Scenario (warm) | 0.13.2 default: avg / 1% low / mean ms | current default: avg / 1% low / mean ms | uncapped difference |
|---|---:|---:|---:|
| outdoor_airdefense1 | 229.2 / 149.9 / 4.36 | 189.8 / 116.7 / 5.27 | -17% avg, -22% 1% low |
| combat_airdefense1 | 136.5 / 93.8 / 7.32 | 131.2 / 81.3 / 7.62 | -4% avg, -13% 1% low |

A player with a 240 Hz display therefore moved from about 229 fps in the Air Defense
valley to a 120 fps cap, with 4x instead of 16x anisotropic filtering: half the frame
rate and softer textures from the first launch, before any Ultra selection. Both the
cap and the filtering level are recipe choices in `src/framework/PerformancePreset.cpp`
(FPS-02 in the roadmap), not costs of the new rendering features, which account for the
4-17% uncapped difference.

### 3.3 Vulkan: the same matrix on the Vulkan backend

The same three builds and scenarios with `r_renderApi vulkan`, three interleaved
launches each; the warm pass is shown, the median of the three launches. Full tables,
plots and cold passes are in `.tmp/perf-suite/matrix-vk/report/`. 0.13.2 shipped the
Vulkan backend as an opt-in preview, so this is a backend-to-backend comparison of
two releases of the same renderer, not a measurement of what most players see.

| Scenario | Build | avg fps | 1% low | 0.1% low | mean ms | p99 ms | worst ms |
|---|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | v0132 | 220.0 | 122.9 | 78.5 | 4.55 | 8.13 | 21.0 |
| | headeq | 151.4 | 96.5 | 67.2 | 6.60 | 10.36 | 26.5 |
| | head | 68.9 | 45.2 | 38.8 | 14.51 | 22.14 | 31.1 |
| outdoor_convoy1 | v0132 | 193.8 | 124.6 | 77.6 | 5.16 | 8.03 | 18.4 |
| | headeq | 136.7 | 103.0 | 65.7 | 7.31 | 9.71 | 21.1 |
| | head | 72.5 | 53.8 | 37.2 | 13.80 | 18.57 | 37.2 |
| combat_airdefense1 | v0132 | 151.9 | 108.9 | 70.3 | 6.58 | 9.19 | 20.1 |
| | headeq | 113.2 | 60.6 | 45.2 | 8.83 | 16.49 | 41.5 |
| | head | 51.6 | 39.4 | 27.6 | 19.39 | 25.40 | 52.5 |
| effects_airdefense1 | v0132 | 153.7 | 107.9 | 63.9 | 6.51 | 9.26 | 30.4 |
| | headeq | 113.0 | 77.1 | 48.8 | 8.85 | 12.97 | 28.8 |
| | head | 50.5 | 37.7 | 30.4 | 19.81 | 26.54 | 39.1 |
| indoor_storage2 | v0132 | 373.7 | 227.8 | 159.4 | 2.68 | 4.39 | 14.3 |
| | headeq | 285.9 | 183.0 | 123.9 | 3.50 | 5.46 | 12.8 |
| | head | 68.2 | 37.8 | 31.4 | 14.67 | 26.49 | 35.0 |
| indoor_hub2 | v0132 | 244.8 | 161.7 | 123.0 | 4.08 | 6.18 | 21.7 |
| | headeq | 197.1 | 114.5 | 78.4 | 5.07 | 8.73 | 18.4 |
| | head | 49.6 | 31.8 | 28.9 | 20.18 | 31.46 | 41.2 |
| vehicle_walker (one pass per launch) | v0132 | 270.9 | 195.1 | 125.2 | 3.69 | 5.12 | 10.8 |
| | headeq | 180.6 | 121.3 | 82.9 | 5.54 | 8.25 | 14.7 |
| | head | 121.3 | 83.8 | 57.9 | 8.24 | 11.93 | 19.8 |

The gap split as in 3.1, milliseconds per frame of the warm pass:

| Scenario | head - v0132 | settings share (head - headeq) | code share (headeq - v0132) | code share, % of 0.13.2 frame | code share by phase (session / draw) |
|---|---:|---:|---:|---:|---|
| outdoor_airdefense1 | +9.96 | +7.91 | +2.05 | +45.1% | +0.26 / +1.73 |
| outdoor_convoy1 | +8.64 | +6.49 | +2.15 | +41.7% | +0.21 / +1.94 |
| combat_airdefense1 | +12.81 | +10.56 | +2.25 | +34.2% | +0.43 / +1.84 |
| effects_airdefense1 | +13.30 | +10.96 | +2.34 | +35.9% | +0.31 / +2.02 |
| indoor_storage2 | +11.99 | +11.17 | +0.82 | +30.6% | +0.08 / +0.74 |
| indoor_hub2 | +16.10 | +15.11 | +0.99 | +24.3% | +0.09 / +0.82 |
| vehicle_walker (cold) | +4.55 | +2.70 | +1.85 | +50.1% | +0.14 / +1.65 |

Backend against backend, warm average fps (OpenGL from 3.1, Vulkan from above):

| Scenario | v0132 GL / VK | headeq GL / VK | head GL / VK |
|---|---:|---:|---:|
| outdoor_airdefense1 | 188.7 / 220.0 (+17%) | 169.3 / 151.4 (-11%) | 39.9 / 68.9 (+73%) |
| outdoor_convoy1 | 157.7 / 193.8 (+23%) | 160.2 / 136.7 (-15%) | 27.5 / 72.5 (+164%) |
| combat_airdefense1 | 125.0 / 151.9 (+22%) | 132.9 / 113.2 (-15%) | 25.4 / 51.6 (+103%) |
| effects_airdefense1 | 127.7 / 153.7 (+20%) | 119.4 / 113.0 (-5%) | 25.1 / 50.5 (+101%) |
| indoor_storage2 | 303.0 / 373.7 (+23%) | 272.7 / 285.9 (+5%) | 37.3 / 68.2 (+83%) |
| indoor_hub2 | 234.7 / 244.8 (+4%) | 232.1 / 197.1 (-15%) | 18.7 / 49.6 (+165%) |
| vehicle_walker | 217.5 / 270.9 (+25%) | 214.2 / 180.6 (-16%) | 58.0 / 121.3 (+109%) |

What the Vulkan matrix establishes:

- **Ultra renders half the samples on Vulkan.** The device reports 2, 4 and 8 colour
  samples for the scene format, so the backend clamps the preset's 16 to 8 (`Forward
  render target MSAA: requested 16, effective 8`), while the OpenGL path renders all
  16 (GL_MAX_SAMPLES 32). That, not a faster backend, is most of the 1.7-2.7x between
  the two Ultra columns; section 4.2 prices the OpenGL preset at 8 samples directly.
  Even at 8 samples the current Ultra is GPU-bound at 50-72 fps (GPU 82-89% busy).
- **The Vulkan backend regressed at equal settings, OpenGL's did not.** 0.13.2's
  Vulkan backend was 4-25% faster than its OpenGL one; the current backend at the
  0.13.2 settings is 5-16% slower than the current OpenGL in six of seven scenes.
  Its code share is +0.8 to +2.3 ms per frame in every scene, 85-90% of it in the
  draw phase, against +0.6 ms at most on OpenGL. The backend has 55 commits since
  2 October (render-thread prototype and frame snapshots, depth clip control,
  window-view multisampling, the portal-sky mask, shadow ownership, PBR and probe
  work, HDR capture targets); the features among them that stay active at the
  0.13.2 settings are priced in section 4.1 and the storage2 attribution in 4.3.
- **The current build allocates more.** Whole-GPU memory in use (`nvidia-smi`) is
  1299-1360 MiB on 0.13.2, 1622-1986 MiB on the current build at the same settings,
  and 3375-7290 MiB at the current Ultra; hub2 at Ultra leaves under 1 GiB of the
  RTX 4060's 8 GiB free, with the 16384 shadow atlas (1 GiB), the 8-sample FP16
  scene and 1739 resident images. The engine's own device-local figure at the
  `gfxInfo` dump is 2931 of a 6365 MiB budget on hub2, lower because the dump runs
  ten seconds in.
- **Tails follow the averages.** The current build's 1% low at equal settings is
  12-44% below 0.13.2 in every scene; its hitch counts (frames above twice the
  median) are higher at both of its settings.
- **Levels load 20-27% faster on the current build under Vulkan too** (airdefense1
  6.8 s against 8.6 s, convoy1 5.5-5.8 s against 7.6 s, hub2 3.1-3.2 s against 4.5 s,
  storage2 2.7 s against 3.8 s, walker 3.3 s against 4.7 s).

**Vulkan feature ladders at the current Ultra.** The procedure of section 4.1 on the
Vulkan backend (8 real samples), effects_airdefense1 and indoor_hub2; the outdoor
ladder's phase-2 launch missed the foreground and was repeated in phase 3 (below). Base
windows were 18.6-21.4 ms in the effects scene and 19.9-23.3 ms in hub2, so single
toggles under about 1.5 ms in hub2 are inside its spread. Two Vulkan-only toggles are
added: SSAO at half resolution (`r_ssaoResolution 2`) and the render-thread prototype
(`r_vkRenderThread 1`).

| Window (feature turned off) | effects delta ms (of 19.8) | effects % | hub2 delta ms (of 22.1) | hub2 % | hub2 fps in the window |
|---|---:|---:|---:|---:|---:|
| `shadowMap` | -4.92 | -25.4% | -6.77 | -31.3% | 67.4 |
| `pointShadows` | -6.70 | -31.9% | -6.42 | -28.1% | 60.8 |
| `csm` | -2.45 | -12.8% | -0.49 | -2.2% | 46.6 |
| `pcss` | +0.23 | +1.1% | -1.91 | -8.3% | 47.0 |
| `ssao` | -1.14 | -5.6% | -2.51 | -11.9% | 53.8 |
| `ssaoHalf` (`r_ssaoResolution 2`) | -0.12 | -0.6% | -1.25 | -5.5% | 46.4 |
| `hdr` | -1.00 | -5.0% | +1.64 | +7.7% | 43.8 |
| `motionBlur` | -0.44 | -2.2% | +1.36 | +6.4% | 44.0 |
| `bloom` | -1.57 | -7.7% | -1.31 | -6.3% | 51.0 |
| `smaaMedium` | -0.87 | -4.3% | +2.44 | +11.3% | 41.5 |
| `postOff` | +0.07 | +0.4% | +0.10 | +0.5% | 45.3 |
| `pbr` | +0.32 | +1.7% | -0.65 | -2.8% | 44.8 |
| `allPostOff` | -4.46 | -23.1% | -6.70 | -30.3% | 64.9 |
| `allModernOff` | -10.34 | -53.8% | -16.85 | -76.7% | 195.2 |
| `renderThread` (`r_vkRenderThread 1`) | -0.39 | -2.0% | -0.35 | -1.6% | 44.8 |

- **At 8 samples the shadow maps are a quarter to a third of the frame in both scenes**
  (5-7 ms), the point-light cube maps most of it as on OpenGL, the cascades 2.5 ms in the
  effects scene and the 13-tap PCSS filter 1.9 ms in hub2. The screen-space chain is
  another 4.5-6.7 ms (23-30%): SSAO 1.1-2.5 ms, bloom 1.3-1.6 ms, the tone map 1 ms in
  the effects scene; half-resolution SSAO recovers 1.25 ms in hub2.
- **With every modern feature off inside the launch the Vulkan frame reaches the
  equal-settings frame** (8.9 ms against headeq's 8.85 in the effects scene, 5.1 against
  5.07 in hub2), unlike OpenGL where the 16-sample target kept 16.7 and 8.9 ms (section
  4.1): on Vulkan the preset and the 0.13.2 settings already share the sample count, so
  the modern features are the whole of the Ultra gap there.
- **The render-thread prototype gains nothing yet**: within 0.4 ms of the base windows
  in both scenes, with 4 ms of the frame moved into the session phase (2.3 to 6.6 ms in
  the effects scene), a lower 1% low (27.7 against 38-45 fps) and the longest frames of
  the ladder (52 ms).

**Restart variants on Vulkan.** As in section 4.2, one launch each, warm pass, the current
build at its Ultra preset with 8 (the clamped preset), 4 and no samples, and with the
screen-space chain off from launch:

| Scenario | configuration | avg fps | 1% low | mean ms | saving vs the preset | VRAM MiB |
|---|---|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | Ultra, MSAA 8 (preset) | 68.4 | 46.5 | 14.62 | | 4984 |
| | Ultra, MSAA 4 | 84.2 | 55.6 | 11.87 | -2.75 (-19%) | 4812 |
| | Ultra, MSAA off | 99.6 | 63.3 | 10.04 | -4.58 (-31%) | 4667 |
| | Ultra, post chain off | 93.1 | 58.1 | 10.74 | -3.88 (-27%) | 4717 |
| effects_airdefense1 | Ultra, MSAA 8 (preset) | 50.1 | 40.3 | 19.96 | | 4790 |
| | Ultra, MSAA 4 | 59.7 | 40.6 | 16.75 | -3.21 (-16%) | 4908 |
| | Ultra, MSAA off | 68.0 | 43.8 | 14.70 | -5.26 (-26%) | 5343 |
| | Ultra, post chain off | 70.9 | 55.3 | 14.10 | -5.86 (-29%) | 4815 |
| indoor_hub2 | Ultra, MSAA 8 (preset) | 50.4 | 30.2 | 19.83 | | 7482 |
| | Ultra, MSAA 4 | 54.3 | 31.5 | 18.41 | -1.42 (-7%) | 7181 |
| | Ultra, MSAA off | 69.7 | 38.2 | 14.36 | -5.47 (-28%) | 6717 |
| | Ultra, post chain off | 66.4 | 38.4 | 15.05 | -4.78 (-24%) | 6895 |

Eight samples cost 4.6-5.5 ms per frame on Vulkan (26-31%), against the 12-29 ms of the
16-sample OpenGL target; the post chain 3.9-5.9 ms (24-29%). With MSAA off the Vulkan
Ultra runs 18-30% faster than the OpenGL Ultra with MSAA off (10.0 against 12.2 ms,
14.7 against 18.8, 14.4 against 20.6): the backend's shadow-map and post passes are
faster than the modern OpenGL executor's, while its classic forward path is slower (the
code share above). hub2 still holds 6.7-7.5 GB of video memory in every variant.

**Defaults on Vulkan.** At each build's auto-detected first-launch settings, warm:
combat_airdefense1 157.3 fps on the current build against 147.7 on 0.13.2 (+6.5%; the
cold passes are equal at 151), 20% above the same preset on OpenGL (131.2); outdoor
airdefense1 189.6 fps, the same as on OpenGL (189.8). 0.13.2's outdoor default launch
missed the foreground and was repeated in phase 3 (below).

**Drift and the equal-settings ladder on Vulkan.** The thirteen-window drift launches of
section 4.2 on Vulkan: in airdefense1 the current build is slower than 0.13.2 by +1.74 to
+2.00 ms in every one of the thirteen windows (6.52 against 4.62 ms on average, +41%),
where OpenGL had the two builds within 0.05 ms; in storage2 the current build steps
through the same scripted regime as on OpenGL (3.6-3.8 ms, then 6.9-7.1 ms from the third
window, 4.2-5.5 ms at the end). 0.13.2's storage2 drift launch missed the foreground and
was repeated in phase 3. The equal-settings ladder on Vulkan, airdefense1 (base windows
6.50-6.74 ms on the current build, 4.46-4.88 on 0.13.2):

| Window | 0.13.2 (of 4.6 ms) | current at 0.13.2 settings (of 6.5 ms) | Note |
|---|---:|---:|---|
| `portalCullOff` | -0.29 | -0.25 | as on OpenGL |
| `presInterp` | -0.03 | +0.03 | no cost |
| `lightGrid` | +0.02 | +0.03 | no cost |
| `reverb` | -0.06 | -0.02 | no cost |
| `hudClassic` | -0.02 | +0.05 | no cost |
| `softParticles` (`r_softParticles 0`) | -0.06 | **-1.31 (-20%)** | 0.33-0.37 ms on both builds on OpenGL |

**Soft particles are 1.3 ms of the Vulkan code share in airdefense1.** 0.13.2's Vulkan
backend never drew them (its `RB_DrawSurfHasSoftParticleStage` returns false and it has no
soft-particle pipeline); the current backend does, and for the first soft particle of a
view it captures the scene depth with `VK_Exec_CaptureCurrentDepth`, which leaves the
forward render pass, resolves the 8-sample depth into `_currentDepth` and re-enters the
pass with its attachments reloaded. That is four times what the same effect costs on
OpenGL. It accounts for 1.25 of the +1.9 ms in airdefense1; the rest of that, and the
whole +0.8 ms in storage2, which has few particles, is pursued by the phase-3 ladder of
the backend features that stay on at the 0.13.2 settings and by the attribution below.

**CPU and GPU attribution on Vulkan.** The attribution launches of section 4.3 on the
Vulkan backend; medians of the 256 retained frames after the warm pass, milliseconds (the
Vulkan capture reports the backend inside `submit`, and `fence wait` is the part of it
spent waiting for the GPU):

| Scenario | Build | CPU frame | front end | submit | fence wait | GPU frame | frame interval (matrix) |
|---|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | head (Ultra) | 10.3 | 2 | 8 | 6.7 | 11.7 | 14.5 |
| | headeq | 4.9 | 1 | 3 | 2.4 | 6.0 | 6.6 |
| combat_airdefense1 | head (Ultra) | 17.7 | 3 | 14 | 12.0 | 19.8 | 19.4 |
| | headeq | 8.0 | 2 | 5 | 3.0 | 9.2 | 8.8 |
| effects_airdefense1 | head (Ultra) | 16.9 | 2.5 | 14 | 11.3 | 18.6 | 19.8 |
| | headeq | 9.1 | 2 | 6 | 4.7 | 10.3 | 8.9 |
| indoor_hub2 | head (Ultra) | 21.7 | 2 | 19 | 16.9 | 22.5 | 20.2 |
| | headeq | 6.1 | 1 | 4 | 3.1 | 6.7 | 5.1 |

`rendererMetrics summary` medians over each launch (integer milliseconds; draws per frame):

| Scenario | v0132: fe / submit / draws | headeq: fe / submit / draws | head: fe / submit / draws |
|---|---|---|---|
| outdoor_airdefense1 | 1 / 2 / 435 | 1 / 3 / 502 | 2 / 9 / 462 |
| combat_airdefense1 | 2 / 2 / 766 | 3 / 4 / 859 | 3 / 12 / 1517 |
| effects_airdefense1 | 2 / 3 / 694 | 2 / 5 / 741 | 3 / 14 / 1422 |
| indoor_hub2 | 1 / 2 / 337 | 1 / 3 / 338 | 2 / 17 / 1067 |

- **The Vulkan Ultra is GPU-bound like the OpenGL one**: the GPU frame is 11.7-22.5 ms
  against frame intervals of 14.5-20.2, and 7-17 of the 8-19 ms the CPU spends in
  `submit` is the fence wait. **So is the current build at the 0.13.2 settings**: its GPU
  frame (6.0-10.3 ms) is at or above the frame interval (5.1-8.9), which is where the
  draw-phase code share of the gap split comes from: the frame waits on GPU work that
  0.13.2's backend did not issue.
- **The current build issues 7-15% more draws than 0.13.2 in the airdefense1 scenes at
  equal settings** (502 against 435, 859 against 766, 741 against 694) and the same number
  in hub2 (338 against 337), while on OpenGL the two builds issue the same draws
  everywhere (section 4.3). The extra draws follow the particle-heavy scenes, consistent
  with the soft-particle stages that the Vulkan backend now draws through their own
  pipeline; its `submit` median is one to two integer milliseconds above 0.13.2's.
- **Main-thread samples** (150 Hz over 20 s of the warm pass): both builds spend 25-28%
  of the thread waiting for the fence or the present at the 0.13.2 settings; on 0.13.2
  the time inside the backend resolves to `VK_GuiExecutor_BeginFrame` (26% inclusive, the
  frame-start wait), `R_AddEffectSurfaces` (18%) and `VK_GuiExecutor_Draw3DView` (14%),
  and the game side (`rvBSE::Render`, 8-10% inclusive) is the same on both builds. For
  the current build the renderer module's symbols did not load in this run, so its 26% of
  renderer time appears under the module's exports (`GetRenderAPI`,
  `openQ4_Mem_GetModuleStats`); the storage2 attribution of phase 3 runs with the
  symbols staged and carries the comparison.

**Release binary.** The 0.13.2 release executable and the rebuilt 0.13.2 are within 5% of
each other on Vulkan as on OpenGL (present interval -3.4% to +5.2% across airdefense1,
combat and hub2, two launches each), so the rebuild with the frame logger stands for the
release in this report.

**Vulkan feature ladder, airdefense1 (phase 3).** The repeated launch held the GPU at
97%; base windows 14.2-15.3 ms. Savings: `shadowMap` -3.93 ms (-27%), `pointShadows`
-3.65 (-26%), `csm` -2.61 (-18%), `bloom` -1.39 (-9%), `hdr` -1.21 (-8%), `ssao` -0.87
(-6%), `motionBlur` -0.73 (-5%), `postOff` -0.50, `smaaMedium` -0.10, `pbr` -0.07,
`renderThread` -0.02; `allPostOff` -4.24 (-30%) and `allModernOff` -7.68 (-54%, to 6.53
ms, the equal-settings frame of 6.60). Two toggles cost rather than save: `pcss` +2.14 ms
(the 9-tap mode-0 filter is slower than the 13-tap PCSS here, or its pipeline permutation
was built inside the window: longest frame 31.8 ms) and `ssaoHalf` +0.64 (half-resolution
SSAO does not pay outdoors; it saved 1.25 ms in hub2).

**The backend features that stay on at the 0.13.2 settings cost nothing measurable.**
The `toggles-eq-vk2` ladder on airdefense1 (bases 6.57-6.89 ms, every toggle twice):
retained snapshot indices -0.16 / -0.01 ms, window-view multisampling +0.04 / +0.06, the
portal-sky mask +0.06 / +0.05, authored ARB program translation +0.01 / +0.04, the precise
frame wait +0.02 / -0.01; soft particles -1.20 / -1.27 ms (-18 / -19%) once more. Of the
+1.9 ms Vulkan code share in airdefense1, 1.25 ms is therefore the soft-particle capture
and about 0.65 ms stays unattributed by toggles (the attribution's extra draws point at
the soft-particle stages themselves). In storage2 the scripted regime confounds the small
toggles; one quiet-regime window reads snapshot retention at -0.31 ms (-7.5%), a single
unconfirmed sample.

**Re-runs of the two lost 0.13.2 launches.** The default-preset launch on Vulkan: 0.13.2's
auto-detected settings run airdefense1 at 226 fps warm (220 cold) against the current
build's 190 (191), -16%, the same picture as OpenGL's 229 against 190 (section 3.2). The
storage2 drift launch on Vulkan: 0.13.2 steps through the same scripted regime (3.0 ms,
then 5.2-5.8, then 3.2-3.9) and the current build sits above it by +0.6-0.8 ms in the quiet
regime and +1.1-1.9 ms in the busy one (+21-36%); where OpenGL's difference was a constant
1.0-1.2 ms, Vulkan's grows with the scene's load, GPU-bound extra work against OpenGL's
CPU-bound one (section 6).

## 4. Where the frame time goes

### 4.1 OpenGL feature ladders: what each Ultra feature costs in one launch

One launch per scene on the current build at its Ultra preset; windows of 15 s alternate
between the full preset (`base0`, `base1`, ...) and one feature turned off, and every
toggle is read against the mean of its two neighbouring base windows, so slow drift
inside the launch cancels. The base windows stayed within 23.9-24.2 ms in airdefense1,
37.2-41.8 ms in the effects wave (its phase-2 launch overflowed the console buffer and
was repeated in phase 3) and 50.5-55.2 ms in hub2. Negative numbers are savings; the
last column is the frame rate the window reached.

| Window (feature turned off) | airdefense1 delta ms (of 24.0) | airdefense1 % | effects delta ms (of 39.7) | effects % | hub2 delta ms (of 52.6) | hub2 % | hub2 fps in the window |
|---|---:|---:|---:|---:|---:|---:|---:|
| `shadowMap` (`r_useShadowMap 0`, stencil shadows instead) | -5.06 | -21.0% | -14.85 | -36.4% | -33.35 | -62.2% | 49.4 |
| `pointShadows` (`r_shadowMapPointLights 0`, point lights back to stencil) | -4.97 | -20.7% | -11.59 | -30.6% | -30.34 | -57.5% | 44.6 |
| `csm` (`r_shadowMapCSM 0`) | -2.91 | -12.1% | -7.80 | -19.1% | -5.19 | -9.6% | 20.5 |
| `pcss` (filter mode 0, 9 taps) | -0.40 | -1.7% | +0.24 | +0.6% | -6.91 | -12.9% | 21.4 |
| `ssao` (`r_ssao 0`) | -2.14 | -8.9% | -5.44 | -13.2% | -6.12 | -11.3% | 20.8 |
| `hdr` (`r_hdrToneMap 0`) | -2.95 | -12.2% | -3.54 | -9.3% | +0.07 | +0.1% | 19.2 |
| `motionBlur` (`r_motionBlur 0`) | -2.31 | -9.6% | +0.33 | +0.8% | -2.46 | -4.8% | 20.5 |
| `bloom` (`r_bloom 0`) | -0.79 | -3.3% | -1.74 | -4.3% | -1.92 | -3.6% | 19.3 |
| `smaaMedium` (`r_postAA 1`) | -0.10 | -0.4% | +0.31 | +0.8% | +1.45 | +2.9% | 19.2 |
| `postOff` (`r_postAA 0`) | -0.50 | -2.1% | -2.09 | -5.2% | -1.68 | -3.3% | 20.4 |
| `pbr` (`r_pbrMaterials 0`) | +0.04 | +0.2% | +1.33 | +3.3% | +3.33 | +6.4% | 18.2 |
| `allPostOff` (SSAO, bloom, tone map, motion blur, post AA off) | -4.86 | -20.3% | -9.65 | -24.3% | -12.38 | -23.6% | 25.0 |
| `allModernOff` (all of the above plus shadow maps and PBR off; SMAA medium kept) | -7.22 | -30.2% | -23.31 | -58.3% | -44.89 | -83.5% | 113.0 |

Reading the ladders:

- **Shadow maps dominate the indoor scene.** In hub2 they are 33 of 53 ms, and 30 ms of
  that is the point lights: a point light with any moving caster in range re-renders all
  six cube faces every frame, because only projected lights compose dynamic casters over
  cached static depth (`RB_ShadowMapStaticCacheable` in `src/renderer/draw_arb2.cpp`).
  The cascades and the 13-tap PCSS filter are each worth 5-7 ms there. Outdoors the
  shadow maps cost 5 ms of 24; in the effects wave, 15 of 40 ms (point lights 12, the
  cascades 8), with the screen-space chain another 10 ms (SSAO 5.4, the tone map 3.5).
- **The screen-space chain is the second block.** SSAO (32 samples at full resolution on
  OpenGL), motion blur (16 samples) and the HDR tone map each cost 2-3 ms in airdefense1
  and 2-6 ms in hub2; bloom under 2 ms; SMAA ultra against medium is within noise.
  Turning the whole chain off in the launch saves 5 ms outdoors and 12 ms indoors.
- **In-launch toggles under-estimate the restart cost.** With every modern feature turned
  off inside the launch, airdefense1 still runs 16.7 ms and hub2 8.9 ms, against 5.9 and
  4.3 ms for the same binary launched at the 0.13.2 settings. The two differences that an
  in-launch toggle cannot undo are the scene target's 16 samples (an `r_multiSamples`
  change needs a restart) and the render targets and prepasses the post chain allocated
  at startup. Section 4.2 measures those with restart configurations.
- **PBR off, SMAA medium and the HDR tone map in hub2 read as zero or slightly
  negative savings**: those features cost nothing measurable in these scenes at this
  frame time (the +1.5 to +3.3 ms readings are within the 2-5 ms spread of the hub2 base
  windows).

**Equal-settings ladder.** The same procedure on both builds at the 0.13.2 Ultra settings,
on airdefense1 (base windows stable within 0.03 ms) and storage2, for the features that
exist only in the current build or whose defaults changed:

| Window | 0.13.2 (airdefense1, of 5.2 ms) | current at 0.13.2 settings (airdefense1, of 5.2 ms) | Note |
|---|---:|---:|---|
| `portalCullOff` (`r_portalsDistanceCull 0`, the new default) | -0.08 | -0.20 | culling off is marginally faster here |
| `presInterp` (`g_presentationInterpolation 0`) | +0.05 | -0.03 | no cost |
| `lightGrid` (`r_useLightGrid 0`) | 0.00 | 0.00 | no cost |
| `reverb` (`s_useEAXReverb 0`) | 0.00 | 0.00 | no cost |
| `hudClassic` (`ui_retained 0`) | -0.05 (cvar absent: control window) | -0.02 | the retained HUD costs nothing measurable here |
| `softParticles` (`r_softParticles 0`) | -0.37 | -0.33 | 6-7% on both builds, not a regression |

None of the suspected small-cost features explains the +0.6 ms the current build spends
in airdefense1 at equal settings; it sits in the renderer front end, backend and game
tic outside these toggles, which is what the bisection (section 6) and the attribution
(section 4.3) address. The storage2 ladder is not usable for feature costs: the scene's
own script roughly doubled the frame time in the middle of the launch on both builds
alike (3.4 to 5.9 ms), but at every same-position window the current build was 6-15%
slower than 0.13.2, confirming the matrix.

**Repeated storage2 ladder** (phase 3: three toggles, each three times per launch, both
builds on both backends). Stencil shadows (`r_shadows 0`) are a third of the
equal-settings frame in the quiet regime, -2.0 to -2.5 ms (-35 to -43%) on both builds
and backends, and 0.7-1.6 ms in the busy regime. Presentation interpolation reads -0.1
to -0.45 ms on the current build and within 0.2 ms on 0.13.2, inside the regime noise. The
retained HUD (`ui_retained 0`), in the one window whose neighbouring bases are stable
(the third, in the busy regime), costs 0.35 ms per frame on OpenGL and 0.22 ms on Vulkan
on the current build; the same window on 0.13.2, where the cvar does not exist, reads
-0.02 and +0.17 ms. Section 6 puts the HUD's main-thread cost at about 0.4 ms per frame.

### 4.2 Restart variants: MSAA sample count and the post chain

MSAA and the render targets the post chain allocates can only change with a restart, so
these are separate configurations of the current build at its Ultra preset: 16 samples
(the preset), 4, none, and the preset with the screen-space chain off from launch (SSAO,
bloom, tone map and motion blur off, SMAA medium kept, shadow maps and 16x MSAA kept).
One launch each, warm pass; the GPU was 81-90% busy in every one of them.

| Scenario | configuration | avg fps | 1% low | mean ms | saving vs 16x Ultra | VRAM MiB |
|---|---|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | Ultra, MSAA 16 | 39.3 | 24.4 | 25.46 | | 5782 |
| | Ultra, MSAA 8 (phase 3) | 62.7 | 35.3 | 15.94 | -9.06 (-36%) | 5232 |
| | Ultra, MSAA 4 | 74.2 | 42.9 | 13.48 | -11.98 (-47%) | 4944 |
| | Ultra, MSAA off | 81.9 | 46.1 | 12.20 | -13.26 (-52%) | 4717 |
| | Ultra, post chain off | 64.4 | 29.9 | 15.53 | -9.93 (-39%) | 5387 |
| effects_airdefense1 | Ultra, MSAA 16 | 24.6 | 14.1 | 40.63 | | 5808 |
| | Ultra, MSAA 8 (phase 3) | 42.8 | 30.4 | 23.35 | -16.59 (-42%) | 5268 |
| | Ultra, MSAA 4 | 49.8 | 38.9 | 20.09 | -20.54 (-51%) | 4971 |
| | Ultra, MSAA off | 53.3 | 36.4 | 18.75 | -21.88 (-54%) | 4745 |
| | Ultra, post chain off | 36.0 | 21.4 | 27.78 | -12.85 (-32%) | 5029 |
| indoor_hub2 | Ultra, MSAA 16 | 18.6 | 10.3 | 53.67 | | 5731 |
| | Ultra, MSAA 8 (phase 3) | 39.2 | 17.5 | 25.50 | -27.63 (-52%) | 5181 |
| | Ultra, MSAA 4 | 41.0 | 17.8 | 24.39 | -29.28 (-55%) | 4894 |
| | Ultra, MSAA off | 48.6 | 20.0 | 20.57 | -33.10 (-62%) | 4666 |
| | Ultra, post chain off | 25.3 | 12.2 | 39.59 | -14.08 (-26%) | 5335 |

- **The 16-sample scene target is the largest single cost in every scene**, 12 to
  29 ms per frame, because it multiplies with every forward lighting pass: each light's
  interaction pass shades 16 samples per covered pixel, so the light-dense hub2 loses
  more to it than the outdoor scenes. Going from 16 to 4 samples doubles the frame rate
  everywhere (39 to 74, 25 to 50, 19 to 41 fps); turning MSAA off entirely adds only
  another 1 to 4 ms. Eight samples (a separate phase-3 run, whose own 16-sample launches
  read 25.0, 39.9 and 53.1 ms) sit in between at 15.9, 23.4 and 25.5 ms: 36-52% below 16
  samples and 2.5-4.9 ms above 4. At 8 samples the OpenGL Ultra is still 9-29% slower
  than the Vulkan Ultra at its 8 (14.6, 20.0 and 19.8 ms, section 3.3).
- **The post chain costs 10-14 ms at 16 samples**, two to three times what the
  in-launch ladder measured, because its passes read and resolve the 16-sample target
  and allocate their own targets at startup; at 4 samples the same passes are
  proportionally cheaper. The two costs overlap and must be reduced together.
- **Shadow maps remain the indoor residual**: hub2 at MSAA 4 is still 24 ms against the
  4.3 ms of the same binary at the 0.13.2 settings, and section 4.1 placed 30 ms of the
  16-sample frame in the point-light cube maps.
- **Video memory** at the current Ultra is 5.7-5.8 GB of the 8 GB card (1 GiB of it the
  16384 shadow atlas), 4.7-4.9 GB at MSAA 4 or off; 0.13.2's Ultra and the current
  Enhanced default use 0.8-1.3 GB.

**Scene regime and the equal-settings difference.** The drift launches play seven
identical 15 s windows back to back on storage2 and airdefense1 with both builds at the
0.13.2 settings. In storage2 the frame time steps from 2.3-3.4 ms to 4.6-5.8 ms about 45 s
after the level is live and partly recovers after two and a half minutes, identically on
both builds: the level's own script, not the engine, drives that. Against it the current
build is slower by a constant 1.0-1.2 ms in every window (3.38 against 2.37 ms in the
quiet opening, 5.8 against 4.7 ms in the busy regime; 0.9-1.0 ms of it in the draw phase).
In airdefense1 the two builds are within 0.05 ms of each other in all thirteen windows,
whereas the three-launch matrix read +0.6 ms there: the scripted valley battle plays out
differently from launch to launch, so that scene's equal-settings difference is inside its
launch-to-launch spread. The storage2 difference is the one solid equal-settings
regression on OpenGL (sections 6 and 4.3 pursue it); the effects scene's extra spike
frames are the other.

### 4.3 CPU and GPU attribution (OpenGL)

The attribution launches add `r_rendererMetrics 1` and `r_rendererGpuTimers 1` to each
pass and run `rendererBenchmarkCapture` after it, which writes the 256 retained frames
with the CPU front end, submit, backend and present times and the delayed whole-frame GPU
time (the 0.13.2 binary prints the capture summary but has no CSV path argument). The
main-thread stack sampler did not run in this phase: its start marker did not allow for
the timestamp prefix the log puts on every echoed token (fixed; the Vulkan phase and the
storage2 follow-up carry the samples).

Median of the 256 frames after the warm pass, milliseconds:

| Scenario | Build | CPU frame | front end | submit | backend | GPU frame | frame interval (matrix) |
|---|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | head (Ultra) | 17.3 | 2 | 3 | 3 | 18.8 | 25.1 |
| | headeq | 4.5 | 1 | 3 | 3 | 4.8 | 5.9 |
| combat_airdefense1 | head (Ultra) | 33.9 | 4 | 6 | 6 | 36.6 | 39.4 |
| | headeq | 7.3 | 2 | 5 | 5 | 8.1 | 7.5 |
| effects_airdefense1 | head (Ultra) | 36.7 | 4 | 6 | 6 | 38.4 | 39.8 |
| | headeq | 7.0 | 1 | 1.5 | 1 | 7.4 | 8.4 |
| indoor_hub2 | head (Ultra) | 46.5 | 4 | 7 | 7 | 49.2 | 53.4 |
| | headeq | 5.0 | 1 | 4 | 4 | 5.2 | 4.3 |

`rendererMetrics summary` medians over each launch (integer milliseconds; draws per frame):

| Scenario | v0132: fe / submit / be / draws | headeq: fe / submit / be / draws | head: fe / submit / be / draws |
|---|---|---|---|
| outdoor_airdefense1 | 1 / 2 / 2 / 428 | 1 / 3 / 3 / 420 | 2 / 3 / 3 / 624 |
| combat_airdefense1 | 2 / 4 / 4 / 788 | 2 / 3 / 3 / 789 | 5 / 6 / 6 / 1794 |
| effects_airdefense1 | 2 / 4 / 4 / 661 | 2 / 2 / 2 / 669 | 4 / 6 / 6 / 1676 |
| indoor_hub2 | 1 / 3 / 3 / 331 | 1 / 3 / 3 / 344 | 3 / 6 / 6 / 1246 |

- **The current Ultra is GPU-bound in every scene.** The GPU frame equals the frame
  interval within a few milliseconds, the GPU was 81-90% busy over the launches, and the
  CPU's own work (front end plus submit plus backend) is 8-17 ms of a 25-53 ms frame; the
  rest of the CPU frame is the driver waiting for the queue. Cutting CPU work alone would
  not raise the Ultra frame rate on this GPU; section 4.2's sample count and section 4.1's
  shadow maps and post passes are the levers.
- **The shadow passes multiply the draw calls** 1.5x outdoors and 2.3-3.8x in the combat,
  effects and hub2 scenes (point-light cube maps are six passes per light per frame).
  That is also the CPU-side cost that would surface once the GPU is relieved.
- **At equal settings the current build issues the same draw calls as 0.13.2** (420
  against 428, 789 against 788, 669 against 661, 344 against 331), so the storage2
  difference of section 4.2 is not a draw-count or visibility difference; the stack
  samples of the follow-up run attribute it.


## 5. Hitch catalog

**First-use events** (`hitch_firstuse`: one event at a time on a static view, every frame
recorded, two launches per build; "excess" is the event's longest frame minus the pass
median):

| Event | 0.13.2 Ultra: median / longest frame (excess) | current Ultra: median / longest frame (excess) | Where the time goes |
|---|---:|---:|---|
| `give all` (first weapons and their GUIs) | 7.1 / 17.8 ms (+10.7) | 41.5 / 63.6 ms (+22) | spread over several frames (7 above twice the median on 0.13.2) |
| first spawn of a gladiator | 7.2 / 210.6 ms (+203) | 44.0 / 226.9 ms (+183) | the spawn command loads the model, animations, skins and sounds synchronously: 171-212 ms in the `commands` phase on both builds |
| first spawn of a light tank | 7.5 / 136.5 ms (+129) | 44.1 / 175.7 ms (+132) | same class, 124-161 ms in `commands` |
| first explosion | 7.9 / 22.6 ms (+15) | 45.5 / 79.3 ms (+34) | effect, debris and light setup, `draw` dominated |
| first shot (current build only) | | 46.5 / 94.5 ms (+48) | 91 ms in `draw`: first use of the muzzle flash and projectile materials at Ultra |
| scope overlay (current build only) | | 46.0 / 89.9 ms (+44) | `draw` |
| flashlight (current build only) | | 46.7 / 79.6 ms (+33) | `draw` |

The spawn hitches are the same class on both builds and belong to the entity spawn path,
not to rendering. Everything else costs two to three times more excess on the current
Ultra than the same event on 0.13.2, in the draw phase: the first use of a material or
effect at Ultra also builds its shadow-map, post and 16-sample resources.

**Sustained spikes during the sweeps** (matrix, warm passes):

- **hub2, current Ultra: 100-124 ms frames at the same sweep direction every turn** (about
  10-12 s and 25-27 s into each 30 s pass, `draw` 97-123 ms). The point-shadow ladder
  removes them: with `r_shadowMapPointLights 0` the window's p99 fell from 84-116 ms to
  37 ms and its worst frame from 100+ to 43 ms. Lights entering the view re-render their
  cube maps; this is the hitch form of the FPS-03 cost.
- **storage2, current Ultra: one 393 ms frame** (134 ms in `events`, the SDL event pump,
  plus 252 ms in `draw`) 2.4 s into a warm pass; and 98.7 ms with 83 ms in `events` in the
  same pass. Event-pump bursts of this size were seen before under desktop activity; this
  one coincides with no recorded run disturbance and stays in the catalog.
- **0.13.2 convoy1: 113 ms** (70 ms in `events`) once in a warm pass; otherwise 0.13.2's
  worst frames are 24-60 ms, almost all `draw`.
- **convoy1 round 2, current Ultra, cold pass: a disturbed launch.** It recorded 241
  frames over 62 s of wall time, two draw stalls of 2.0 and 3.0 s and 47 s without a
  complete frame, at 21:08-21:10 on 7 November, the minute this session's tooling started
  on the machine and the per-launch GPU sampler stopped getting readings. Rounds 1 and 3
  of the same configuration show a worst frame of 78 ms. It is excluded from the catalog
  as external; it is the reason the cold `worst` column of section 3.1 reads 3016.9 ms for
  that scene.

**Level loads and the transition** (engine `msec to load`, median of the warm launches):
the current build loads airdefense1 in 7.1 s against 9.0 s (game init 3.3 against 4.2 s,
media finish 0.9 against 2.1 s) and changes from airdefense1 to airdefense2 in 1.8 s
against 2.8-3.2 s. Cold loads (a fresh save path, the generated image cache empty) are
0.2-3 s longer on both builds.

**On Vulkan** (`hitch-vk`, two launches per build): the spawn hitches are the same class
and size as on OpenGL (gladiator 176-224 ms, light tank 115-145 ms, 106-210 ms of each in
`commands` on both builds), so they belong to the entity spawn path whatever the backend.
The first-use draw excess that costs the current OpenGL Ultra 33-48 ms per event is 4-16
ms on Vulkan (explosion 31 ms against a 23 ms median, first shot 31, scope 39, flashlight
28): the Vulkan backend restores its pipeline cache at startup (`Vulkan: pipeline cache
restored`) and has no 16-sample resources to build, which places the OpenGL first-use cost
in the modern executor's program and resource builds at Ultra. The airdefense1 to
airdefense2 transition takes 1.8-1.9 s on the current build against 2.8-3.2 s on 0.13.2,
as on OpenGL, with 29-39 ms frames (6-20 ms of session, 13-26 ms of draw) at the current
Ultra while the level streams in, against 17 ms at most on 0.13.2.

**Cold against warm passes.** The first 30 s after a level is live costs the 0.13.2 and
equal-settings builds extra spike frames rather than a lower average (storage2: 86 frames
above twice the median cold against 51 warm on 0.13.2, 122 against 87 on the current
build); at the current Ultra the first-use frames hide inside the 25-53 ms frame time.


## 6. Bisection of the equal-settings difference

The bisection builds one commit per week between the 0.13.2 tag and the current head
(`.tmp/perf/bisect-shas.txt`), stages its client, renderer modules and game library as a
runtime beside the two baselines, and measures it at the 0.13.2 settings against the
0.13.2 rebuild on storage2 and airdefense1 (two passes each, OpenGL). Commits older than
the frame-logger patch have no per-frame trace, so every build is also compared on the
engine's own pacing snapshots (present interval and integer percentiles), which the
report prints for all of them.

Pass 1 (phase 2) built one of the six candidates, 834564945 of 2 October:

| Scenario | pass | 834564945 present ms (Hz) | 0.13.2 present ms (Hz) | delta |
|---|---|---:|---:|---:|
| indoor_storage2 | cold | 2.92 (342.9) | 2.83 (354.4) | +0.09 (+3.2%) |
| indoor_storage2 | warm | 2.90 (345.2) | 2.85 (351.0) | +0.04 (+1.6%) |
| outdoor_airdefense1 | cold | 4.74 (211.4) | 4.78 (209.2) | -0.04 (-0.9%) |
| outdoor_airdefense1 | warm | 4.86 (205.8) | 4.79 (209.0) | +0.08 (+1.6%) |

The 2 October build is within 3% of 0.13.2 in both scenes, so the storage2 difference of
sections 3.1 and 4.2 (+1.0-1.2 ms per frame at equal settings, 0.9-1.0 ms of it in the
draw phase) entered after 2 October. The other five candidates (1083fc9ec, 156ced3fd,
56a74bd48, b9c663758, 8a44904fb) did not build in pass 1: a dedicated-server link
failure (the optimized-MSVC COMDAT trap), a stale extracted RmlUi subproject tree in the
shared bisection worktree (`VectorElement.h(108) C3668`), and a tracked resource file
(`openQ4Version.rc`) the worktree had lost. Pass 2 (phase 3) rebuilds them client-only
after `git reset --hard` and a clean subproject extraction, staging from the build
directory.

**What the storage2 difference is made of.** The phase-3 attribution launches
(`attrib-storage2-gl`, `attrib-storage2-vk`: two launches per build and backend at the
0.13.2 settings, renderer metrics, GPU timers and 20 s of main-thread stacks, with the
symbols of both builds resolved this time). Warm pass, median of the two launches:

| | 0.13.2, OpenGL | current, OpenGL | 0.13.2, Vulkan | current, Vulkan |
|---|---:|---:|---:|---:|
| mean frame ms (fps) | 3.41 (294) | 3.91 (256) | 2.85 (351) | 3.63 (275) |
| session / draw phase ms | 0.33 / 3.05 | 0.38 / 3.50 | 0.29 / 2.54 | 0.38 / 3.22 |
| GPU frame ms (benchmark capture; 0.13.2 has none) | | 2.65-2.85 | | 3.49-3.62 |
| draws per frame / draw-view commands per frame | 289-292 / 8 | 298-301 / 18 | 295 / 8 | 302-304 / 18 |
| main thread in the HUD draw (`idPlayer::DrawHUD`, inclusive) | under 6% (under 0.2 ms) | 14-16% (0.56-0.61 ms) | 4.2-4.4% (0.12 ms) | 15.3-15.6% (0.55-0.57 ms) |
| main thread in the scene front end (`R_RenderView`) | 24% (0.82 ms) | 21% (0.83 ms) | 29% (0.82 ms) | 23% (0.82 ms) |
| main thread in the backend less the present wait | 0.90 ms | 1.09 ms | 0.73 ms | 0.89 ms |
| main thread in the game tic (`idSessionLocal::Frame`) | 9% (0.31 ms) | 8% (0.32 ms) | 10% (0.28 ms) | 10-11% (0.37 ms) |

- The current build is +0.50 ms per frame on OpenGL and +0.78 ms on Vulkan in these
  launches (+15% and +27%); the drift windows of section 4.2 read +1.0-1.2 ms on OpenGL
  in the same regime, so the difference moves with what the scene shows.
- **The retained HUD is about 0.4 ms of main-thread time per frame.** On the current
  build `idPlayer::DrawHUD` leads to `idUserInterfaceLocal::DrawRemasteredHud`,
  `RetainedUI_DrawViewRoot` and the RmlUi frame (`openq4::ui::Runtime::Frame`,
  `Rml::Context::Render`), 14-16% of the thread against 4% for 0.13.2's classic HUD. On
  OpenGL storage2 is CPU-bound at these settings (GPU frame 2.7-2.9 ms of a 3.9 ms
  interval; 13% of the thread waiting in the swap against 19% on 0.13.2), so the cost
  reaches the frame time; the repeated ladder's `ui_retained 0` window recovers 0.22-0.35
  ms of it. The retained HUD was excluded as a cause in section 4.1 on airdefense1, where
  the frame is GPU-bound and CPU work is hidden; storage2 is where it shows.
- **On Vulkan the frame is GPU-bound at these settings** (GPU frame 3.5-3.6 ms, the frame
  interval 3.63), so its +0.78 ms is GPU work the 0.13.2 backend did not issue, the HUD's
  own draws included; the backend's main-thread time less the wait grows 0.16-0.19 ms on
  both backends.
- **The ten extra draw-view commands per frame are the retained HUD's.** The current
  build issues 18 against 0.13.2's 8 in storage2 on both backends, with 7-9 more draws,
  where airdefense1, combat, effects and hub2 show the same count on both builds (8-9). A
  per-frame metrics run (`r_rendererMetrics 2`, `viewdiag2`) breaks the current build's
  storage2 frame into 1 3D view, 17 2D views and 34 render-target commands with the
  retained HUD; with `ui_retained 0` the same frame has 7 2D views and 17 render-target
  commands, exactly 0.13.2's, and with the HUD off 6 and 18. The retained HUD composes its
  layers through offscreen targets (`BindTarget` in `src/ui/RetainedUI.cpp`, the layer and
  mask composition in `src/ui/retained/Runtime.cpp`), and every render-target bind flushes
  the pending 2D batch as a full-screen view (`BindRenderTexture` in
  `src/renderer/RenderSystem.cpp`): in storage2's HUD state that is ten extra 2D views and
  seventeen render-target switches per frame, each a viewport and scissor setup, a
  command round trip and, on Vulkan, a render-pass boundary with attachment store and
  load. That is where the HUD's 0.4 ms of main-thread time and most of the Vulkan GPU
  share go; airdefense1's HUD state at its test position composes no such layers (9 views
  on both builds), which is why the ladders there saw nothing. The scene front end, the
  game tic and the visible surfaces are otherwise equal, so the storage2 difference is
  not visibility or interaction work.

**Pass 2** rebuilt the candidates client-only. The 15 October build (156ced3fd) carries
the storage2 difference: warm pass 5.08 ms against 0.13.2's 4.14 (+0.93 ms, +22%; the
cold passes, 5.45 against 3.24, straddle the scene's regime step because the newer build
loads faster) while airdefense1 is within 2% (4.90 against 4.81 ms). With the 2 October
build within 3% of 0.13.2, the storage2 step entered between 2 and 15 October, the window
in which 7b7671c86 (8 October, "Bring the gameplay HUD into the new UI with the Remastered
layout") made the retained HUD the gameplay HUD; that is the composition the attribution
above names. The 25 September build did not build in pass 2 (its own build wrapper
rejected the keep-going argument; it is bracketed by the equal 2 October build), and the
22 October, 29 October and 3 November builds were left unmeasured when the chain was
paused on the morning of 8 November; they would only confirm persistence of a step the
current build still shows.

On Vulkan the equal-settings difference is larger and present in every scene (section
3.3). Its first attributed component is the soft-particle depth capture, 1.3 ms in
airdefense1, a feature the 0.13.2 backend did not have; the rest of the Vulkan share and
the storage2 difference on both backends are what the phase-3 ladders and the storage2
attribution pursue.

## 7. Headroom against the 220 / 180 targets

The targets are 220 fps average (a 4.55 ms mean frame) and 180 fps 1% low (a 5.56 ms
p99) at 2560x1440. The suite's `needs` column is the factor by which a configuration's
mean frame time and p99 must shrink to reach them; warm passes, median of three
launches, average / 1% low (the walker scene is one pass per launch):

| Scenario | 0.13.2 Ultra, OpenGL | 0.13.2 Ultra, Vulkan | current at 0.13.2 settings, OpenGL | current at 0.13.2 settings, Vulkan | current Ultra, OpenGL | current Ultra, Vulkan |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 1.17 / 1.55 | 1.00 / 1.46 | 1.30 / 2.05 | 1.45 / 1.87 | 5.51 / 8.18 | 3.19 / 3.98 |
| outdoor_convoy1 | 1.40 / 2.00 | 1.14 / 1.44 | 1.37 / 1.97 | 1.61 / 1.75 | 8.00 / 11.25 | 3.03 / 3.35 |
| combat_airdefense1 | 1.76 / 2.48 | 1.45 / 1.65 | 1.66 / 2.03 | 1.94 / 2.97 | 8.66 / 10.78 | 4.26 / 4.57 |
| effects_airdefense1 | 1.72 / 1.90 | 1.43 / 1.67 | 1.84 / 2.88 | 1.95 / 2.33 | 8.76 / 11.39 | 4.36 / 4.77 |
| indoor_storage2 | 0.73 / 1.00 | 0.59 / 0.79 | 0.81 / 1.22 | 0.77 / 0.98 | 5.90 / 8.14 | 3.23 / 4.76 |
| indoor_hub2 | 0.94 / 1.17 | 0.90 / 1.11 | 0.95 / 1.16 | 1.12 / 1.57 | 11.76 / 16.98 | 4.44 / 5.66 |
| vehicle_walker | 1.01 / 1.10 | 0.81 / 0.92 | 1.03 / 1.13 | 1.22 / 1.48 | 3.79 / 4.97 | 1.81 / 2.15 |

A factor at or below 1.00 means the target is met.

- **The targets describe the 0.13.2 class of settings in the lighter scenes, on this
  GPU.** 0.13.2's own Ultra reaches 220 average only in storage2 and hub2 on OpenGL (303
  and 235 fps) and in airdefense1, storage2, hub2 and the walker on Vulkan; its 1% low
  reaches 180 only in storage2 (180 on OpenGL, 228 on Vulkan) and the walker (195 on
  Vulkan). The combat and effects waves miss both targets on every build and backend,
  0.13.2 included (x1.4-1.8 average), because their frame is set by the scripted
  battle's lights, particles and casters, not by a setting.
- **Closing the equal-settings difference returns the current build to that line, no
  further.** At the 0.13.2 settings the current build needs x0.8-1.95; removing the code
  share of sections 3.1 and 3.3 (0.3-1.2 ms on OpenGL, 0.8-2.3 ms on Vulkan) puts it where
  0.13.2 is, which still misses 220 in the outdoor, combat and effects scenes.
- **No optimization of the current Ultra recipe reaches the targets on this GPU.** The
  current Ultra needs x5.5-11.8 average on OpenGL and x3.0-4.4 on Vulkan, x8-17 and
  x3.4-5.7 for the 1% low. The measured levers (sections 4.1 and 4.2, OpenGL warm): MSAA
  16 to 4 halves the frame (x1.9-2.2); the post chain off from launch x1.4-1.6; shadow maps
  off x1.2-2.6 (hub2 54 to 20 ms). Multiplied they reach the 0.13.2-settings frame, because
  together they are the 0.13.2 settings. A re-tiered Ultra with 4 samples and SMAA, shadow
  maps under a point-light budget, half-resolution SSAO and the tone map would land, by
  these ladders, near 8-12 ms outdoors (85-125 fps) and 10-15 ms in hub2 on this GPU: a
  100 fps class tier at 2560x1440 on an RTX 4060 Laptop, not 220. The tier that holds
  220 / 180 here is the 0.13.2-class recipe (8 samples, SMAA medium, stencil shadows, no
  screen-space chain), and only in the lighter scenes.
- **The 1% low target is the harder half.** Where the average passes, the p99 often does
  not (hub2 on OpenGL: 235 average, 155 fps 1% low on 0.13.2); section 5 places those
  frames in scripted spawns, first-use loads and the point-light cube re-renders, so the
  1% low target needs the hitch work of section 8 as much as the frame-rate work, and a
  definition that says whether level-script spawn frames count.
- **Transfer to other machines.** Every figure here is from the RTX 4060 Laptop, which
  FPS-01 made the reference machine; the ratios between configurations transfer (the
  sample count, shadow maps and post chain cost the same share of a frame on a faster card
  of the same architecture), the absolute frame rates do not. Section 10 holds the
  absolute budgets for this machine; the roadmap's targets are to be declared per tier and
  hardware, and 220 / 180 should name the tier and the machine it applies to.

## 8. Optimization roadmap

The plan lives in the [development roadmap](roadmap.md#frame-rate-recovery-and-performance-budgets)
as the FPS category; this is its summary, in the order the measurements rank the work.

| Task | What it does | Why, from this report |
|---|---|---|
| FPS-01 performance suite, baselines and budgets (closed) | Keep `performance_suite.py` the single frame-rate measurement; both backends measured on the reference machine; a warm-mean and p99 budget declared per scenario, tier and backend (section 10); the `check` table and the report's `aggregate.json` go beside the release notes. | A fixed line to measure the work below, and every release, against (section 10). |
| FPS-02 re-tier the presets to declared budgets | Rebuild Ultra, Quality and Enhanced from the measured feature costs; declare the resolution and frame-time budget each tier must hold; keep an explicit "everything on" choice with no frame-rate claim; decide the fresh-install cap, anisotropy and tier; fix the startup banner. | The preset, not the code, carries the 4-12x drop (section 3.1); fresh installs lost half their frame rate to a 120 cap and 4x anisotropy (section 3.2). |
| FPS-03 shadow-map cost | Compose dynamic casters over cached point-light cube maps, cull cube faces, apply the update budget at every tier, size the atlas by tier and video memory, cheaper PCSS with distance, remove the quadratic light scan on Vulkan. | 30 of hub2's 54 ms are point-light cube maps re-rendered every frame; they also produce the periodic 100 ms frames (sections 4.1, 5). |
| FPS-04 post-processing chain | Half-resolution SSAO on OpenGL, pass merging, MSAA-aware resolves, tone-map and motion-blur sample policy per tier. | 10-14 ms at 16 samples, 2-3 ms per pass at 4 (sections 4.1, 4.2). |
| FPS-05 MSAA and the HDR scene target | Sample-count policy per tier and resolution, resolve cost, MSAA 4 + SMAA as the Ultra candidate, the effective count in `gfxInfo` and the settings menu. | 16 samples are the largest single cost on OpenGL (12-29 ms per frame, section 4.2); the Vulkan backend clamps the same preset to 8 samples, so the two backends render different Ultra images and the Vulkan Ultra is 1.7-2.7x faster for that reason alone (section 3.3). |
| FPS-06 equal-settings regressions | Compose the retained HUD's layers in one pass instead of a render-target round trip per layer; make the Vulkan soft-particle capture read the prepass depth without breaking the forward pass; bisect the rest; close within 3% average and 10% p99 of 0.13.2 on every scene. | Section 6: the retained HUD's layer composition is ten extra 2D views and seventeen render-target switches per frame in storage2 (0.4 ms of main-thread time on OpenGL, GPU render-pass boundaries on Vulkan); section 3.3: the Vulkan soft-particle capture (1.3 ms in airdefense1); the five new Vulkan backend features cost nothing measurable. |
| FPS-07 hitch catalog | Attribute and remove the first-use and sustained spikes of section 5 or give them budgets; a declared ceiling for the hitch scenario. | Section 5. |
| FPS-08 CPU-side renderer and game cost | Front end, submission and tic cost once the GPU is relieved; render-thread stage 2 under REN-07; shared with HF-07. | Draw calls multiply 1.5-3.8x with shadow maps; the Quality floor of HF-07 is CPU-bound; the Vulkan render-thread prototype gains nothing at the GPU-bound Ultra and lengthens the tails (section 3.3). |
| FPS-09 regression gate | The suite in the release checklist with the FPS-01 budgets as gates, the cvar-default diff, the preset self-test and the toggle ladder as commit evidence. | Section 9. |


## 9. Regression prevention

Most of the frame rate lost between 0.13.2 and 0.14 went to settings and defaults that
nobody measured as they changed (section 6). FPS-09 turns the measurement into a gate.
It has one measured check, which a release cannot be cut without, and checks that need
no GPU and run in CI on every pull request and every push to `main`.

| Check | When it runs | What it needs | Command |
|---|---|---|---|
| Performance gate (9.1) | Before every release, and after a renderer, game-loop or asset-loading change | The reference machine, a staged build, about three hours of visible fullscreen windows | `python tools/tests/performance_suite.py gate` |
| Gate record (9.2) | The manual release workflow | Nothing | `python tools/tests/performance_suite.py gate --verify-record` |
| Cvar-default diff (9.4) | CI | Nothing | `python tools/tests/performance_cvar_defaults.py` |
| Preset and frame-profile tests (9.5) | CI | A C++ compiler | `performance_preset_check.py`, `ui_performance_presets.py`, the native tests |
| Toggle ladder (9.6) | Every commit that touches post effects, shadows or presentation | A staged build and a GPU; one launch | `python tools/tests/performance_suite.py run --toggle` |

### 9.1 The performance gate

One command measures the build, reports it, checks it against the budgets and writes the
record:

```
python tools/tests/performance_suite.py gate --release X.Y.Z
```

- **What it measures.** The staged `.install` (re-stage after building; the gate refuses
  a stage older than `builddir`, and `--runtime` names another tree such as the frozen
  release candidate of [release qualification](release-qualification.md)). The seven
  timed scenarios, at the build's own Ultra, Quality and Enhanced presets, on OpenGL and
  Vulkan, three rounds of two passes each, fullscreen 2560x1440 with the frame cap and
  vsync off: the recipe of the reference runs in section 11. That is 126 measured
  launches and six that apply the presets, about an hour and a half per backend.
- **Where it writes.** `.tmp/perf-suite/gate-<timestamp>/` (`--output`): one run
  directory per backend (`gl/`, `vk/`, the tiers interleaved inside it and labelled by
  tier), then `report/summary.md` and `report/aggregate.json`. With `--release` the
  record goes to `docs/dev/releases/vX.Y.Z.performance.json` and its table to
  `<output>/gate.md`; without it both go to `<output>/gate.json` and `gate.md`
  (`--record` and `--markdown` name other paths).
- **The verdict.** `check` against
  [`performance-budgets.json`](performance-budgets.json): a budget fails when the warm
  mean frame time is more than 5 % over it or the p99 more than 10 % over it. The gate
  exits 0 only when every budget in scope was measured and passed; a scene whose
  launches produced no trace, or only launches that did not render, fails it.
- **Machine hygiene.** No builds, no second client, no console utilities, and leave the
  machine alone: the windows are visible, fullscreen and must hold the foreground. The
  suite records CPU and GPU load per launch, repeats a launch whose GPU stayed idle (the
  client missed the foreground and rendered nothing), leaves any that still did out of
  the verdict and lists them under **Warnings** in the report.

Narrower runs, and runs that already exist:

```
# A rehearsal of the tooling or of one change: quick, and never a release's record.
python tools/tests/performance_suite.py gate --backends vk --tiers quality --scenarios core --rounds 1

# What a real run would launch, without launching it.
python tools/tests/performance_suite.py gate --dry-run

# One backend per sitting, then the record from both.
python tools/tests/performance_suite.py gate --backends gl --output .tmp/perf-suite/gate-X.Y.Z
python tools/tests/performance_suite.py gate --backends vk --output .tmp/perf-suite/gate-X.Y.Z
python tools/tests/performance_suite.py gate --check-only --release X.Y.Z \
    --runs .tmp/perf-suite/gate-X.Y.Z/gl .tmp/perf-suite/gate-X.Y.Z/vk
```

`--check-only --runs` measures nothing: it reports and checks the given run directories
and writes the record. A narrowed gate judges only its scope, marks the other budgets
`out of scope` and writes a record flagged partial.

When a budget fails, rerun that scene before calling it a regression, above all when
only the p99 is over (section 10.4): `gate --backends <api> --tiers <tier> --scenarios
<scene> --output <another directory>`, then `--check-only` with the first runs and the
new one. Launches of the same tier and backend are pooled, so the medians then cover
all of them. A scene that stays over is a regression: fix it, or, when the release
changes a preset on purpose, redeclare the budgets (9.3).

### 9.2 The gate record and the release workflow

The record is a small JSON file: the release it is for, the date, the verdict, the scope
(backends, tiers, scenarios, rounds, passes), the machine and whether it is the
reference machine, the tested build (version line, the commit that line names, the
client's SHA-256), the budgets file and a SHA-256 of its budget entries and tolerances,
the run and report directories, and one row per budget with the budget, the limits, the
measured mean and p99, the deltas and the status. Commit it with the release notes:

```
docs/dev/releases/vX.Y.Z.md                  the curated notes
docs/dev/releases/vX.Y.Z.performance.json    the gate record
```

Only the JSON belongs in that directory. Tests read every `v*.md` there as release
notes, which is why the table is written to the output directory instead; the release
workflow prints it from the record.

The manual release workflow (`manual-release.yml`, step **Validate performance gate
record**) refuses a release whose record is missing or does not qualify it. It runs

```
python tools/tests/performance_suite.py gate --verify-record docs/dev/releases/vX.Y.Z.performance.json --version X.Y.Z
```

which needs no GPU and works the verdict out again from the record's rows. The record
qualifies the release when it names that version, every budget of the committed file
has a measured row inside its limits, OpenGL and Vulkan and all three tiers are
covered, the run was complete and on the reference machine, and the budgets it was
checked against are the committed ones. The page and the reasons go to the job summary.

- **A rehearsal is not blocked.** With `rehearsal` (or the ARM64 evidence-candidate
  run) the step reports the result and goes on, since nothing is published.
- **A waiver has to be written down.** The `performance_gate_waiver` input takes the
  reason for releasing without a qualifying record. The release then proceeds, with the
  reason in the job summary and a warning annotation on the run.
- **Changing the budgets invalidates the record.** After `budgets` rewrites the file,
  make the record again; `--check-only` on the same runs is enough.

### 9.3 Budgets per scenario, not one global number

Sections 10 and 11 record, for each timed scenario, tier and backend, the median warm
mean and p99 frame time on the reference machine. When a release changes a preset on
purpose, redeclare with `budgets` (the command is in section 10) and commit the new
file with the release notes, saying in the notes what got slower and why.

Two rules of the plan are still applied by hand:

- **First-use hitches.** `hitch_firstuse` is not a timed scenario, so the gate does
  not run it. Before a release, run it on both renderers
  (`run --scenarios hitch_firstuse --config ...`) and check it:
  `python tools/tests/performance_suite.py hitch --runs <those runs>` fails when a
  first-use event's longest frame is over its declared ceiling (33 ms, the
  `hitchCeilings` block of the budget file; section 33). A long frame of a kind
  section 33 does not list blocks the release like a failed budget.
- **Per-system budgets.** Game tic, renderer front end, backend submit, GPU, sound
  update and HUD have no declared millisecond budgets yet. Until they do, a system
  that grows in the `profileFrameWork` phase means or the `r_rendererMetrics 1`
  summaries of an `--attribution` run needs its reason in the commit.

### 9.4 The cvar-default diff

`tools/tests/performance_cvar_defaults.py` reads every cvar definition out of the C++
sources and compares the defaults of the ones with a performance cost against the
committed baseline, [`performance-cvar-defaults.json`](performance-cvar-defaults.json).
It launches nothing.

- **Which cvars.** Everything defined under `src/renderer/`, `src/bse/` and
  `src/sound/`; everything a performance preset sets (the names in
  `src/framework/PerformancePreset.cpp`); and, wherever they are defined, the `r_`,
  `image_`, `bse_` and `s_` families and the frame-pacing, preset, machine-class,
  worker-thread, asset-loading, per-eye rendering, presentation and retained-interface
  cvars named by `SCOPE_NAME_PATTERNS` at the top of the script. The rule is a set of
  directories and name prefixes, so a new cvar of a family is in scope the day it is
  added. `--list` prints the set.
- **What fails.** A default that differs from the baseline, an in-scope cvar the
  baseline does not have, a baseline entry the sources no longer define, and a changed
  default that has no release note yet.
- **Changing a default.** Measure it first (9.1 or 9.6). Write the release note in
  [`release-completion.md`](release-completion.md), naming the cvar. Then run
  `python tools/tests/performance_cvar_defaults.py --update`, which rewrites the
  baseline and lists the change (name, old, new) under `pending`. The check passes once
  an entry of `release-completion.md` dated after the last release names every pending
  cvar. Commit the source change, the note and the baseline together.
- **Adding or removing a cvar** needs `--update` and no note.
- **At a release** run `--release` (with `--date YYYY-MM-DD` when it is not today). It
  clears `pending` and moves `released_through`, the date after which entries of
  `release-completion.md` count as the next release's notes.

A default written as a macro or a constant is recorded with the values the sources give
that name, and a cvar defined in several preprocessor branches with every variant, so a
platform's default cannot change unseen either. `idModeCVar` defaults are recorded per
mode.

### 9.5 What CI runs

None of these needs a GPU or the game's data. The Python checks run in the
`script-smoke` and Python-check jobs of `commit-validation.yml` and
`push-verification.yml`, and locally under `tools/validation/openq4_validate.py`; the
native tests run with `meson test` in every build job.

| Check | Covers |
|---|---|
| `performance_cvar_defaults.py` | The cvar-default diff of 9.4. |
| `performance_cvar_defaults.py --self-test` | Its parser and baseline rules, on synthetic sources. |
| `performance_suite.py self-test` | `budgets`, `check`, the gate's record, `--verify-record` and the gate's run plan, on synthetic runs; a launch fails the test. |
| `performance_preset_check.py` | The preset system check: its version moves when a preset value or a detection rule changes, and both of its screens read what the session publishes. |
| `ui_performance_presets.py --mutations --adjacent` | Applying a preset through the settings host replaces exactly the preset's target cvars and leaves every other setting alone. |
| `openq4-ui-performance-presets` (native) | The preset model itself, compiled from `src/framework/PerformancePreset.cpp`. |
| `openq4-frame-work-profile` (native) | The per-frame recorder behind `profileFrameWork`, which the suite's traces come from. |

The engine's own `performancePresetSelfTest` console command (every preset command is
registered and every preset target is a cvar the running build has) needs a running
client. `performance_presets_smoke.py` and `rendering_selection_smoke.py` run it on the
staged build; CI only checks their syntax.

### 9.6 The toggle ladder as commit evidence

A commit that touches a post effect, shadows or presentation carries a before and an
after measurement in its message. The toggle ladder is the cheap way to get one: a
single launch that alternates the feature with base windows, each toggle priced
against its two neighbouring bases, so slow drift cancels.

```
python tools/tests/performance_suite.py run --output .tmp/perf-suite/<name>-before \
    --config head=.install:vk:own-ultra --scenarios effects_airdefense1 --rounds 1 --duration-ms 8000 \
    --toggle "bloom=r_bloom 0" --toggle "ssao=r_ssao 0"
python tools/tests/performance_suite.py report --runs .tmp/perf-suite/<name>-before --out .tmp/perf-suite/<name>-before/report
```

- Run it on the build before the change and again after it, with the same scenario,
  backend, settings profile and toggles, and paste the two rows of the report's
  **Feature ladders** table for the feature you changed into the commit message, with
  the scenario, backend and tier.
- Pick the scene that exercises the code: `effects_airdefense1` for post effects and
  particles, `indoor_hub2` or `indoor_storage2` for shadows, `outdoor_convoy1` for
  presentation. A toggle is any console command list (`LABEL=cmd;cmd`); the base
  windows restore the toggled cvars. Settings that need a restart (`r_multiSamples`)
  cannot be toggled in a launch; compare two settings profiles instead (section 2).
- **Which commits.** Changes under `src/renderer/` to the post-processing chain
  (bloom, SSAO, tone map, motion blur, depth of field, anti-aliasing, CRT), to shadow
  maps or stencil shadows, and changes to frame presentation and pacing (swap chain,
  frame cap, presentation interpolation) in `src/renderer/`, `src/framework/` and
  `src/sys/`. A commit that only changes the default of one of their cvars needs the
  ladder too, beside the note of 9.4.
- The ladder is evidence for one change on one machine, not a gate: any machine with a
  discrete GPU will do, and the numbers are compared with each other, never with the
  budgets. It still opens a visible fullscreen window.

## 10. Declared budgets (FPS-01)

These are the frame-time budgets of the current presets on the reference machine, the
RTX 4060 Laptop of section 2, fullscreen 2560x1440, frame cap and vsync off. They are
regression ceilings for the build as it stands, not targets: no tier holds 220 / 180 in
every scene. FPS-02 has since re-tiered the presets and redeclared the budgets (section
11), and the first full gate redeclared them again on 29 November 2026 (section 35);
[`performance-budgets.json`](performance-budgets.json) holds section 35's budgets,
and the tables below remain the record of the presets before the re-tier. The FPS-01
Ultra recipe lives on as the Maximum preset, so section 10.1 is what Maximum costs.

- **Build.** `main` 94e0b14ec, debugoptimized with `b_ndebug=true` (the release
  configuration), staged into the fixed runtime `.tmp/stock-runtime/perf-ref`, client
  SHA-256 `44064cda370395a79c14a2e899647027ad113283d7c03e155e24f476ed2efd4b`.
- **Run.** `ref-gl` and `ref-vk` (appendix): the seven timed scenarios at the build's own
  `own-ultra`, `own-quality` and `own-enhanced` profiles, the three tiers interleaved,
  three rounds of two passes each, 63 launches per backend. One Vulkan Quality launch
  missed the foreground and was repeated.
- **Budget.** For each scenario, tier and backend: the median over the three launches of
  the warm pass's (p2) mean frame interval and p99 frame interval from
  `profileFrameWork`. The gate limit is the budget plus 5 % (mean) or 10 % (p99).
  The walker scene measures one pass per launch, so its budget is that cold pass. In
  storage2 every launch measures the same window position relative to the map script's
  frame-time doubling (section 4.2), so the p2 windows compare like with like.

Commands:

```
python tools/tests/performance_suite.py budgets --runs .tmp/perf-suite/ref-gl .tmp/perf-suite/ref-vk \
    --machine "RTX 4060 Laptop reference (MSI Vector GP77 13VF)" --out docs/dev/performance-budgets.json
python tools/tests/performance_suite.py check --budgets docs/dev/performance-budgets.json --runs <candidate runs>
```

`check` prints one row per budget (budget, measured, delta, verdict), notes a host or
display that differs from the reference, exits 1 on any failure, and with
`--require-all` also fails a budget the candidate did not measure. The reference runs
checked against their own file pass all 42 budgets.

### 10.1 Ultra

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 25.18 (40) | 42.77 (23) | 26.44 / 47.05 | 14.34 (70) | 21.39 (47) | 15.06 / 23.53 |
| outdoor_convoy1 | 34.98 (29) | 55.26 (18) | 36.73 / 60.79 | 16.07 (62) | 20.73 (48) | 16.87 / 22.80 |
| combat_airdefense1 | 39.19 (26) | 50.74 (20) | 41.15 / 55.81 | 18.97 (53) | 23.21 (43) | 19.92 / 25.53 |
| effects_airdefense1 | 39.98 (25) | 52.98 (19) | 41.98 / 58.28 | 19.49 (51) | 25.14 (40) | 20.46 / 27.65 |
| indoor_storage2 | 26.68 (38) | 40.92 (24) | 28.01 / 45.01 | 14.54 (69) | 27.14 (37) | 15.27 / 29.85 |
| indoor_hub2 | 51.54 (19) | 87.12 (12) | 54.12 / 95.83 | 20.87 (48) | 31.34 (32) | 21.91 / 34.47 |
| vehicle_walker | 17.25 (58) (single pass) | 29.56 (34) | 18.11 / 32.52 | 8.22 (122) (single pass) | 10.62 (94) | 8.63 / 11.68 |

### 10.2 Quality

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 6.82 (147) | 10.92 (92) | 7.16 / 12.01 | 6.71 (149) | 9.63 (104) | 7.05 / 10.59 |
| outdoor_convoy1 | 10.24 (98) | 13.94 (72) | 10.75 / 15.33 | 9.84 (102) | 28.61 (35) | 10.33 / 31.47 |
| combat_airdefense1 | 9.73 (103) | 17.36 (58) | 10.22 / 19.10 | 8.89 (112) | 13.26 (75) | 9.34 / 14.59 |
| effects_airdefense1 | 9.50 (105) | 11.77 (85) | 9.97 / 12.95 | 8.64 (116) | 13.72 (73) | 9.07 / 15.09 |
| indoor_storage2 | 7.07 (141) | 11.13 (90) | 7.42 / 12.24 | 6.67 (150) | 11.47 (87) | 7.00 / 12.62 |
| indoor_hub2 | 11.20 (89) | 19.90 (50) | 11.76 / 21.89 | 8.57 (117) | 12.52 (80) | 9.00 / 13.77 |
| vehicle_walker | 5.83 (172) (single pass) | 8.31 (120) | 6.12 / 9.14 | 5.21 (192) (single pass) | 8.03 (124) | 5.47 / 8.83 |

### 10.3 Enhanced

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 5.65 (177) | 10.03 (100) | 5.93 / 11.03 | 5.16 (194) | 6.84 (146) | 5.42 / 7.52 |
| outdoor_convoy1 | 6.48 (154) | 8.63 (116) | 6.80 / 9.49 | 6.12 (163) | 18.24 (55) | 6.43 / 20.06 |
| combat_airdefense1 | 8.11 (123) | 15.07 (66) | 8.52 / 16.58 | 6.92 (144) | 13.12 (76) | 7.27 / 14.43 |
| effects_airdefense1 | 7.67 (130) | 15.21 (66) | 8.05 / 16.73 | 6.59 (152) | 16.70 (60) | 6.92 / 18.37 |
| indoor_storage2 | 6.25 (160) | 11.68 (86) | 6.56 / 12.85 | 4.52 (221) | 7.91 (126) | 4.75 / 8.70 |
| indoor_hub2 | 6.90 (145) | 10.24 (98) | 7.25 / 11.26 | 5.97 (168) | 8.52 (117) | 6.27 / 9.37 |
| vehicle_walker | 4.67 (214) (single pass) | 7.96 (126) | 4.90 / 8.76 | 4.29 (233) (single pass) | 7.65 (131) | 4.50 / 8.41 |

### 10.4 Notes on the budgets

- **The Ultra budgets differ by backend for a reason.** Vulkan clamps the preset's 16
  samples to 8 (section 3.3), so the two backends' Ultra budgets measure different
  images. FPS-05 makes the sample count the same; the budgets follow.
- **Vulkan convoy1 at Quality and Enhanced carries a presentation stall.** The warm
  window of two of the three Quality launches and one of the three Enhanced launches
  holds a run of slow frames (87 and 151 frames above 25 ms, worst 121 ms, at Quality;
  41 frames, worst 99 ms, at Enhanced). The other launches, OpenGL and the Vulkan Ultra
  launches show none. The median keeps the stall in those two p99 budgets (28.61 and
  18.24 ms against means of 9.84 and 6.12 ms). Corrected on 9 November (FPS-02): this
  is not a game-side hitch. The slow frames arrive steadily, about 45 a second, 20 to
  31 seconds into the warm pass, while the per-frame work stays short; the time is
  spent waiting on presentation. Some of those launches log `GPU frame timing reset:
  reason=Vulkan swapchain recreation` at that moment. It belongs to the Vulkan
  presentation work under FPS-07; once it is fixed, redeclare those budgets lower.
- **p99 noise between days.** Checking the 7 November Ultra runs of d856fe6bb
  (`matrix-gl`/`matrix-vk`, label `head`) against these budgets: every mean is within
  4 % except Vulkan convoy1 (14 % faster, inside that scene's launch spread of 58-71
  fps). The OpenGL p99 is 11-20 % higher in four scenes, and the Vulkan walker p99 12 %
  higher. That run interleaved three builds and is a different build, so it does not
  separate a tail improvement from noise. Until FPS-09 settles the round count, treat a
  p99-only failure as provisional: rerun that scenario before calling it a regression.

## 11. Re-tiered presets (FPS-02)

FPS-02 rebuilt Enhanced, Quality and Ultra so that each holds a declared frame-rate
class on the reference machine, kept the previous Ultra recipe as an explicit
everything-on preset named **Maximum** that carries no frame-rate target, and
redeclared the budgets of section 10 from the re-tiered build. The machine-readable
budgets in [`performance-budgets.json`](performance-budgets.json) were this
section's until 29 November 2026, when the first full gate passed against them and
redeclared them from its own runs (section 35).

### 11.1 Refresh classes

Each class applies to every timed scenario, on OpenGL and on Vulkan, as the warm-pass
mean and p99 frame interval on the reference machine (RTX 4060 Laptop, fullscreen
2560x1440, frame cap and vsync off):

| Preset | Average fps | 1% low fps | Mean ms | p99 ms |
|---|---:|---:|---:|---:|
| Enhanced | 144 | 90 | 6.94 | 11.1 |
| Quality | 100 | 60 | 10.0 | 16.7 |
| Ultra | 75 | 45 | 13.3 | 22.2 |
| Maximum | none | none | none | none |

The classes follow common display refresh rates, so a tier names the display it can
keep fed. The 220 fps average and 180 fps 1% low of section 7 stay a goal for the
lighter scenes, not a tier gate: no recipe with shadow-mapped lights and the modern
post chain reaches it in hub2, combat or convoy1 on this GPU.

### 11.2 What the levers cost

The candidates were screened on the FPS-01 reference runtime (`perf-ref`, 94e0b14ec):
each was a shipped preset with cvar overrides (`<preset>+cvar=value`), measured in five
scenes (combat, effects, hub2, convoy1, storage2), one launch of two passes per scene
and backend (`screen-*`, `screen2-*`, `screen3-*` in the appendix). The table gives
the worst scene's warm mean and p99 in milliseconds.

| Candidate | OpenGL worst mean / p99 | Vulkan worst mean / p99 |
|---|---:|---:|
| Enhanced (FPS-01): 2x MSAA, all lights shadow-mapped | 8.11 / 15.07 | 6.92 / 16.70 |
| Enhanced, point lights on stencil | 6.26 / 10.9 | 6.15 / 9.1 |
| Enhanced, MSAA off | 6.74 / 12.8 | 5.51 / 9.4 |
| Enhanced, MSAA off, point lights on stencil, 16x AF (chosen) | 6.12 / 10.4 | 4.82 / 8.5 |
| Enhanced, every light on stencil | 6.41 / 10.7 | 6.28 / 9.7 |
| Quality (FPS-01): 4x MSAA, 1024 point cubes | 11.20 / 19.90 | 9.84 / 28.61 |
| Quality, 512 point cubes | 9.54 / 14.0 | 10.16 / 12.2 |
| Quality, 2x MSAA | 10.24 / 18.4 | 8.82 / 11.2 |
| Quality, 2x MSAA, 512 point cubes (chosen) | 8.67 / 11.8 | 9.07 / 12.3 |
| Ultra base: Quality with 4096 projected maps, 13 taps, 8192 atlas, 32 SSAO, SMAA ultra | 13.13 / 21.6 | 11.81 / 15.1 |
| base + four cascades | 17.00 / 23.5 | 11.91 / 15.3 |
| base + 8-sample motion blur | 13.75 / 22.6 | 12.00 / 15.6 |
| base + 2048 point cubes | 22.07 / 49.9 | 15.77 / 26.6 |
| base with 2x MSAA | 12.12 / 21.1 | 10.36 / 13.8 |
| base with 512 point cubes (chosen) | 11.11 / 14.7 | 10.64 / 14.4 |

The FPS-01 rows are the section 10 budgets of the same runtime.

- **Point-light cube maps are the lever.** In hub2 on OpenGL, 2048 cubes double the
  Ultra base's p99 (21.6 to 49.9 ms) and 512 cubes cut it to 14.7; no other single
  change moves a tier as far. At Enhanced, leaving point lights on the stencil shadows
  retail used frees 2-4 ms of p99 in every scene.
- **Projected shadow maps at 1024 cost nothing over stencil.** Enhanced with every
  light on stencil is no faster than Enhanced with only point lights on stencil, so
  Enhanced keeps shadow maps for projected and parallel lights.
- **Cascades cost about 4 ms per frame on OpenGL** in the airdefense1 scenes and hub2,
  and next to nothing on Vulkan. Ultra leaves them to Maximum. At an 8192 atlas the
  Vulkan backend also logged shadow-pass failures with cascades on; Maximum's 16384
  atlas does not.
- **MSAA is worth about 1 ms per halving** once point cubes are small (Ultra base 4x to
  2x: 13.1 to 12.1 ms on OpenGL, 11.8 to 10.4 on Vulkan). Ultra keeps 4x, which both
  backends honour, so the two backends now render the same Ultra image (FPS-05).
- **Motion blur at 8 samples costs about 0.6 ms**; Ultra leaves it to Maximum.
- **Anisotropic filtering is free** at this resolution; every modern tier uses 16x.

### 11.3 The recipes

| Preset | Changes from the FPS-01 recipe |
|---|---|
| Enhanced | MSAA 2x to off (SMAA high stays), point lights back on stencil shadows (`r_shadowMapPointLights 0`; projected and parallel lights keep 1024 maps), anisotropy 4x to 16x, frame cap 120 to 144. |
| Quality | MSAA 4x to 2x, point cubes 1024 to 512, anisotropy 8x to 16x. |
| Ultra | MSAA 16x request to 4x, point cubes 2048 to 512 with 9-tap fixed filtering, atlas 16384 to 8192, cascades and motion blur off. Projected maps stay 4096 with 13-tap PCSS; SSAO 32 samples, SMAA ultra and the 240 cap stay. |
| Maximum | New: the FPS-01 Ultra recipe unchanged. Its cost is section 10.1. |

`r_shadowMapPointLights` was already a preset target fixed at 1; it now follows the
preset table, so the SYSTEM catalog keeps its target list. Auto-Detect still never
recommends Quality or higher.

### 11.4 Fresh installs and the startup banner

- **Frame cap.** An automatic recommendation (Auto-Detect, or the first launch of a
  fresh installation) caps `com_maxfps` at the whole-hertz refresh rate of the display
  the window is on, and keeps the tier's own cap when that rate is unknown or outside
  30-1000 Hz. A preset chosen by name keeps its table cap. On the reference machine's
  240 Hz panel the detected Enhanced therefore presents up to 240 fps instead of the
  120 that section 3.2 measured.
- **Banner.** The `Quality profile:` line now says when it is printing the first-launch
  bootstrap preset, and prints the detected profile again once detection has applied
  it, with `com_videoRam` corrected to the measured video memory (8188 MB on OpenGL,
  7956 MB on Vulkan on this laptop) instead of the bootstrap 64 MB.

### 11.5 The Vulkan point-light policy fix

With point-light shadow maps disabled by policy, the Vulkan shadow-map admission loop
tested the light's casters and the atlas capacity before the policy, found no map
casters for a point light (none are collected when its maps are off), and reported a
hard `shadow map pass failed for lightDef` that stuck to the light. The light still
drew stencil shadows, but the failure was logged and counted in every Vulkan launch
with point maps off. The policy check now runs before the caster and capacity checks
(`src/renderer/Vulkan/vk_ShadowMap.cpp`). The Vulkan smoke at Enhanced logs no failure
and draws the same 41 stencil volumes, and `renderer_vulkan_shadow_compatibility.py`
passes.

### 11.6 Results and budgets

- **Build.** `main` a4f7f2002 with the FPS-02 change (committed as the FPS-02 commit),
  debugoptimized with `b_ndebug=true`, staged into `.tmp/stock-runtime/perf-head`,
  client SHA-256 `6d1e35432d096b389502ffb1551b074d0b711b9d688a7bf36df91c04f9d69f1b`.
- **Run.** `fps02-gl` and `fps02-vk`: the seven timed scenarios at `own-ultra`,
  `own-quality` and `own-enhanced`, interleaved, three rounds of two passes, 63
  launches per backend. Every launch held the foreground; none was repeated. No launch
  logged a shadow-pass failure or a Vulkan swapchain recreation.
- **Budgets.** Redeclared with the section 10 command and method (`--runs
  .tmp/perf-suite/fps02-gl .tmp/perf-suite/fps02-vk`); 42 entries from 126 launches.
  The runs checked against the new file pass all 42 with `--require-all`.

Every tier meets its class in every scene on both backends:

| Preset | Class mean / p99 ms | OpenGL worst mean / p99 ms (fps) | Vulkan worst mean / p99 ms (fps) |
|---|---:|---:|---:|
| Enhanced | 6.94 / 11.1 | 6.03 combat / 10.39 combat (166 / 96) | 5.04 combat / 8.98 combat (198 / 111) |
| Quality | 10.0 / 16.7 | 8.30 hub2 / 11.70 combat (120 / 86) | 7.61 hub2 / 10.69 combat (131 / 94) |
| Ultra | 13.3 / 22.2 | 10.97 hub2 / 15.40 storage2 (91 / 65) | 10.40 storage2 / 15.01 storage2 (96 / 67) |

Across the seven scenes Enhanced runs 166-298 fps, Quality 120-238 and Ultra 91-188.
Against FPS-01, hub2 at Ultra on OpenGL went from 19 to 91 fps.

#### 11.6.1 Ultra

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 6.70 (149) | 9.34 (107) | 7.04 / 10.27 | 7.65 (131) | 9.88 (101) | 8.03 / 10.87 |
| outdoor_convoy1 | 8.90 (112) | 12.71 (79) | 9.35 / 13.98 | 8.64 (116) | 12.76 (78) | 9.07 / 14.04 |
| combat_airdefense1 | 9.32 (107) | 12.95 (77) | 9.79 / 14.24 | 9.67 (103) | 11.58 (86) | 10.15 / 12.74 |
| effects_airdefense1 | 9.03 (111) | 11.65 (86) | 9.48 / 12.81 | 10.22 (98) | 12.42 (80) | 10.73 / 13.66 |
| indoor_storage2 | 9.36 (107) | 15.40 (65) | 9.83 / 16.94 | 10.40 (96) | 15.01 (67) | 10.92 / 16.51 |
| indoor_hub2 | 10.97 (91) | 14.45 (69) | 11.52 / 15.89 | 9.38 (107) | 12.46 (80) | 9.85 / 13.71 |
| vehicle_walker | 5.81 (172) (single pass) | 8.46 (118) | 6.10 / 9.31 | 5.32 (188) (single pass) | 6.08 (164) | 5.59 / 6.69 |

#### 11.6.2 Quality

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 5.46 (183) | 9.60 (104) | 5.73 / 10.56 | 5.42 (185) | 7.63 (131) | 5.69 / 8.39 |
| outdoor_convoy1 | 7.31 (137) | 10.48 (95) | 7.67 / 11.53 | 6.36 (157) | 9.46 (106) | 6.68 / 10.41 |
| combat_airdefense1 | 7.92 (126) | 11.70 (86) | 8.32 / 12.87 | 7.27 (138) | 10.69 (94) | 7.63 / 11.76 |
| effects_airdefense1 | 7.53 (133) | 10.19 (98) | 7.91 / 11.21 | 7.35 (136) | 9.01 (111) | 7.72 / 9.91 |
| indoor_storage2 | 5.70 (176) | 7.33 (136) | 5.99 / 8.06 | 5.14 (194) | 6.44 (155) | 5.40 / 7.08 |
| indoor_hub2 | 8.30 (120) | 11.33 (88) | 8.71 / 12.46 | 7.61 (131) | 10.07 (99) | 7.99 / 11.08 |
| vehicle_walker | 4.55 (220) (single pass) | 6.04 (166) | 4.78 / 6.64 | 4.19 (238) (single pass) | 4.85 (206) | 4.40 / 5.33 |

#### 11.6.3 Enhanced

| Scenario | GL mean ms (fps) | GL p99 ms (1% low) | GL gate mean / p99 ms | VK mean ms (fps) | VK p99 ms (1% low) | VK gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 4.42 (226) | 6.95 (144) | 4.64 / 7.64 | 3.92 (255) | 5.23 (191) | 4.12 / 5.75 |
| outdoor_convoy1 | 4.83 (207) | 6.87 (146) | 5.07 / 7.56 | 4.09 (244) | 6.28 (159) | 4.29 / 6.91 |
| combat_airdefense1 | 6.03 (166) | 10.39 (96) | 6.33 / 11.43 | 5.04 (198) | 8.98 (111) | 5.29 / 9.88 |
| effects_airdefense1 | 5.36 (187) | 8.38 (119) | 5.63 / 9.22 | 4.58 (218) | 7.29 (137) | 4.81 / 8.02 |
| indoor_storage2 | 4.15 (241) | 5.69 (176) | 4.36 / 6.26 | 3.36 (298) | 4.46 (224) | 3.53 / 4.91 |
| indoor_hub2 | 3.87 (258) | 5.65 (177) | 4.06 / 6.21 | 3.43 (292) | 4.14 (242) | 3.60 / 4.55 |
| vehicle_walker | 3.93 (254) (single pass) | 4.56 (219) | 4.13 / 5.02 | 3.50 (286) (single pass) | 4.06 (246) | 3.67 / 4.47 |

### 11.7 Notes

- **Enhanced has the least margin.** The OpenGL combat wave uses 87 % of the mean class
  and 94 % of the p99 class. There the regression gate (+10 % p99, 11.43 ms) sits above
  the class (11.1 ms), so a candidate can pass `check` and still miss the class. A
  release that claims the class compares against both.
- **The Vulkan convoy1 stall did not recur.** Section 10.4's presentation stall left no
  trace in these 63 Vulkan launches (convoy1 p99 9.46 ms at Quality against 28.61 at
  FPS-01). It stays open under FPS-07 until its cause is found.
- **Maximum is not budgeted.** It carries no frame-rate claim; section 10.1 records what
  it cost at 94e0b14ec, and the FPS-03 to FPS-05 work lowers that cost.

## 12. Post-processing chain (FPS-04)

FPS-04 priced the screen-space passes of the re-tiered presets on both backends, cut the
OpenGL chain down to what the Vulkan chain already did, and declared a per-scene budget for
the chain at Ultra. The passes are SSAO, bloom, the HDR tone map and SMAA; motion blur is
Maximum only since FPS-02.

### 12.1 What changed (OpenGL)

Vulkan already blended SSAO into the multisampled scene target, drew it at half
resolution below 32 samples, and read the scene once for bloom and the tone map. OpenGL
did none of the three:

- **Half-resolution SSAO.** `r_ssaoResolution` (automatic by default) now applies to both
  renderers. Below the maximum sample count (Quality's 20, Enhanced's 12) the occlusion is
  drawn for the even pixel of each 2x2 block into a half-size target and upsampled with
  depth-aware weights, the same two passes as Vulkan (`RB_DrawSSAOHalf` in
  `draw_common.cpp`, modes 3 and 4 of `glprogs/ssao.fs`). Ultra's 32 samples stay at full
  resolution, the user's decision of 5 November.
- **SSAO without a scene copy.** The occlusion is a scalar factor. The classic pass now
  writes it alone and the blend unit multiplies it into every sample of the scene target,
  instead of resolving the whole 2x or 4x multisampled RGBA16F scene into `_currentRender`
  first. The occlusion-field path of native PBR views, the full-resolution debug view and
  the new validation switch `r_glSSAOReferenceComposition 1` keep the copy.
- **One scene read for bloom and the tone map.** The composite resolved the scene into
  `_currentRender` a second time after writing it. Every later reader in the view already
  takes its own copy (authored post-process surfaces, the cel ink, the underwater pass,
  materials that need the current render, presentation), so the copy was dropped and the
  flag marked stale.
- The SSAO normal is reconstructed only once the distance fade keeps a pixel, which leaves
  the result unchanged.

At Ultra the OpenGL chain therefore resolves the multisampled scene twice a frame (bloom
input and presentation) instead of four times, the same as Vulkan.

### 12.2 Method

Feature costs come from in-launch toggle ladders in hidden 2560x1440 windows: windows of
4 s with a 360 degree view sweep at the scene's reference pose, each toggle read against
the mean of its two neighbouring base windows, and the per-frame GPU time of
`rendererBenchmarkCapture` (timestamp queries, microseconds) as the measure. This is the
shadow audit's configuration method; it is immune to the window focus that fullscreen
launches depend on (section 12.6). The chain toggle turns SSAO, bloom, the tone map and
SMAA off together, which also releases the scene target, so it exceeds the sum of the
four single toggles. The arena row is the Air Defense 1 battlefield pose shared by the
combat and effects scenarios, without their spawned waves.

Builds: `fps04-base` (`main` 4f67e7fa3) and `fps04-head` (the same with the FPS-04
change), debugoptimized with `b_ndebug=true`, measured one after the other on the
reference laptop with every peer session idle.

### 12.3 Ultra

GPU milliseconds per frame. Base is the mean of the six base windows; the passes are
savings when turned off.

| Build | Scene | GPU frame | SSAO | Bloom | Tone map | SMAA | Whole chain |
|---|---|---:|---:|---:|---:|---:|---:|
| OpenGL before | hub2 | 7.34 | 2.11 | 0.42 | 0.91 | 0.28 | 3.71 |
| OpenGL after | hub2 | 6.61 | 1.80 | 0.57 | 0.62 | 0.44 | 2.63 |
| Vulkan | hub2 | 6.81 | 0.93 | 0.43 | 0.46 | 0.38 | 1.61 |
| OpenGL before | storage2 | 7.80 | 2.59 | 0.77 | 1.17 | 0.47 | 4.66 |
| OpenGL after | storage2 | 7.37 | 2.75 | 0.53 | 0.67 | 0.24 | 4.00 |
| Vulkan | storage2 | 7.96 | 2.57 | 0.43 | 0.76 | 0.37 | 3.61 |
| OpenGL before | arena | 7.38 | 1.25 | 0.41 | 0.77 | 0.18 | 2.55 |
| OpenGL after | arena | 6.95 | 0.85 | 0.60 | 0.73 | 0.48 | 1.65 |
| Vulkan | arena | 7.24 | 1.17 | 0.49 | 0.53 | 0.40 | 1.86 |
| OpenGL before | airdefense1 | 6.48 | 0.96 | 0.47 | 0.54 | 0.42 | 2.09 |
| OpenGL after | airdefense1 | 5.86 | 0.19 | 0.10 | 0.23 | 0.23 | 1.35 |
| Vulkan | airdefense1 | 6.24 | 0.23 | 0.30 | 0.26 | 0.25 | 1.06 |
| OpenGL before | convoy1 | 7.30 | 1.35 | 0.83 | 0.48 | 0.39 | 1.76 |
| OpenGL after | convoy1 | 6.73 | 0.41 | 0.41 | 0.45 | 0.29 | 0.77 |
| Vulkan | convoy1 | 6.59 | 0.76 | 0.40 | 0.32 | 0.17 | 1.18 |

- **The OpenGL Ultra frame is 0.4-0.7 ms of GPU shorter in every scene** and its chain
  0.7-1.1 ms cheaper. The base windows varied by 0.2-0.7 ms within a launch, except in
  storage2 (1.8 ms), whose scripted lights change the scene mid-launch on both builds.
- **SSAO is the largest pass everywhere.** Storage2's near walls give it the widest pixel
  radius, 2.6-2.75 ms on both backends at full resolution. Where the camera looks across
  open ground it costs 0.2-1.2 ms.
- **OpenGL's full-resolution SSAO still costs up to twice Vulkan's in hub2** (1.80 against
  0.93 ms). The shader is the same. The difference lies outside it, most likely in
  OpenGL's depth copies for SSAO (the world-only snapshot and the final depth), which half
  resolution does not shrink (section 12.4); it was not measured separately.

### 12.4 Quality and the half-resolution pass

The same ladder with only SSAO and the whole chain toggled:

| Scene | OpenGL SSAO before / after | OpenGL chain before / after | OpenGL GPU frame before / after | Vulkan SSAO / chain |
|---|---:|---:|---:|---:|
| hub2 | 1.42 / 1.01 | 2.20 / 2.10 | 6.17 / 6.00 | 0.11 / 0.76 |
| storage2 | 1.33 / 0.80 | 2.55 / 2.19 | 5.74 / 5.34 | 0.38 / 1.30 |
| arena | 0.53 / 0.00 | 1.57 / 1.20 | 6.46 / 6.25 | 0.13 / 0.64 |
| airdefense1 | 0.25 / 0.03 | 1.35 / 0.90 | 5.92 / 5.72 | 0.14 / 0.74 |
| convoy1 | 0.62 / 0.13 | 1.34 / 0.96 | 6.90 / 6.71 | 0.12 / 0.56 |

Half resolution takes 0.4-0.55 ms off SSAO where it has work to do and the OpenGL Quality
frame is 0.2-0.4 ms shorter. Its remaining 0.8-1.0 ms in hub2 and storage2 against
Vulkan's 0.1-0.4 ms sits outside the occlusion shader, most likely in the depth copies
named above: the next lever, recorded under section 12.7 and taken in section 12.8. Enhanced (12 samples) takes the same half-resolution path; it was not priced.

### 12.5 Declared budgets and shares

Declared for the Ultra preset on the reference machine at 2560x1440, on both backends,
in the GPU time of section 12.2: the worse backend's whole-chain cost plus 25 %, rounded
up to 0.1 ms.

| Scene | Whole-chain budget | OpenGL after | Vulkan | OpenGL before |
|---|---:|---:|---:|---:|
| hub2 | 3.3 | 2.63 | 1.61 | 3.71 (over) |
| storage2 | 5.0 | 4.00 | 3.61 | 4.66 |
| arena (combat, effects) | 2.4 | 1.65 | 1.86 | 2.55 (over) |
| airdefense1 | 1.7 | 1.35 | 1.06 | 2.09 (over) |
| convoy1 | 1.5 | 0.77 | 1.18 | 1.76 (over) |

Each pass has a share of the Ultra refresh-class frame (13.3 ms, section 11.1) that it
may not exceed in any of these scenes, on either backend:

| Pass | Share of 13.3 ms | Ceiling | Highest after FPS-04 | Highest before (OpenGL) |
|---|---:|---:|---|---|
| SSAO | 22.5 % | 3.0 ms | 2.75 storage2, OpenGL | 2.59 storage2 |
| Tone map | 7.5 % | 1.0 ms | 0.76 storage2, Vulkan | 1.17 storage2 (over) |
| Bloom | 6 % | 0.8 ms | 0.60 arena, OpenGL | 0.83 convoy1 (over) |
| SMAA ultra | 4.5 % | 0.6 ms | 0.48 arena, OpenGL | 0.47 storage2 |

The whole chain may take at most 37.5 % of the class frame (storage2) and 25 % elsewhere.
Every scene and pass is inside its budget on both backends after FPS-04; before it, four
of the five OpenGL chains, its tone map and its bloom were over. The vehicle level
(walker) was not priced: its whole Ultra frame is 5.3-5.8 ms (section 11.6.1).

### 12.6 Fullscreen ladders

The same toggles ran fullscreen through `performance_suite.py run --toggle` (`fps04-*` in
the appendix): Ultra on OpenGL for both builds and on Vulkan, and Quality on OpenGL.
Six of the 30 launches lost the foreground part-way, which pins a window at exactly
60 Hz without idling the GPU, so the suite's idle check did not catch it; shell calls of
other sessions on the shared machine are the likely cause. Where the launches held, the
Vulkan Ultra ladders were steady (hub2 base windows 7.69-7.76 ms): the chain was 3.66 ms
of the hub2 frame (SSAO 1.84, bloom 0.63, tone map 0.69, SMAA 0.50) and 2.89 ms in the
effects wave. Fullscreen frame-interval deltas run 1.4-2 times the hidden GPU deltas of
section 12.3, in the same order of passes; they also carry CPU and presentation effects
that a GPU timer does not see, and the two regimes run the GPU at different loads. The
budgets are stated in the hidden GPU measure only, and the fullscreen frame-rate budgets
of section 11 remain the frame-rate gate. The OpenGL Quality ladders
held; their base windows put the after build 0.4-0.5 ms faster outdoors (Air Defense 1,
convoy1) and within 0.1 ms in hub2, storage2 and the combat wave (the before build's effects
launch drifted too far to read).

### 12.7 Pictures, and what is left

- **Composition.** Frozen captures at the reference poses of hub2, storage2, the arena,
  Air Defense 1 and convoy1, multiply composition against `r_glSSAOReferenceComposition 1`
  in the same launch: at most one level of difference, on 0-439 pixels of 1.93 million.
- **Half resolution.** The PBR laboratory's matched control (`ssao-classic-half`) now
  holds OpenGL to Vulkan's limits: the occlusion debug view differs from full resolution by
  2.07 levels on average with a +0.02 bias and darkens 1.1 % more classic pixels, against
  Vulkan's 2.07, +0.02 and 1.2 %. The SSAO laboratory controls pass 10/10 on OpenGL with
  and without the modern visible path and on Vulkan. Final frames at the five poses differ
  from full resolution by at most one level at the 99th percentile on both renderers.
- **Not changed:** bloom draws its first level at full resolution on both backends
  (three full-size passes); starting the pyramid at half size would change the glow and is
  left to a decision. Ultra's full-resolution SSAO is the user's choice; half resolution
  would save about 1 ms there. OpenGL's SSAO depth copies, the largest OpenGL-only cost
  left in the chain, were priced and cut afterwards (section 12.8).

### 12.8 OpenGL's SSAO depth copies (follow-up)

The 0.8-1.0 ms that OpenGL's half-resolution SSAO still cost in hub2 and storage2 was
almost all one depth copy. OpenGL takes its world-only depth snapshot in a depth fill of
its own before the prepass: the world surfaces are drawn into the scene's multisampled
depth, resolved into `_ssaoWorldDepth`, and the depth is cleared again. Vulkan draws the
world first in its own prepass and copies between the phases.

**Price list** (hidden 2560x1440 window, 2x MSAA at Quality and 4x at Ultra, in-launch
toggles read as GPU frame time; per-copy timestamps proved useless here, because a
blit's window absorbs the backlog of the work queued before it):

- The snapshot's resolve costs 0.5-1.0 ms of GPU frame time in hub2 and storage2; the
  world fill and the clear around it about 0.1 ms. In Air Defense 1, the arena and convoy1,
  where a portal-sky backdrop view draws into the same scene target first, the same
  resolve costs nothing measurable.
- The finished-depth copy SSAO takes for its foreground test, the light grid's
  `_currentDepth` copy after the prepass and the other finished-depth copies cost about
  0.1 ms or less each. Outdoors one light-grid copy per frame costs about 0.3 ms even with
  SSAO off; it is not an SSAO cost (lead below).
- Copying the multisampled depth unresolved, sample for sample, costs almost nothing.
  The resolve itself is cheap where the snapshot's first reader needs it, and expensive
  early in the frame or after the scene's depth has been read before the prepass ended.

**What changed:**

- With a multisampled scene target the snapshot is drawn into a depth target of its
  own, of the scene depth's format, size and sample count, with the scene's colour image
  attached but never written, so alpha-to-coverage covers exactly the samples it covered
  before. The snapshot's first reader (the native-PBR occlusion field, or SSAO itself)
  resolves it. The samples and the resolve are those of the old path, so the picture does
  not change. The target costs one depth buffer: about 29 MB at 1440p with 2x MSAA and
  59 MB with 4x.
- A view drawn after another 3D view into the same scene target in the same frame (a
  portal-sky backdrop) keeps the snapshot in the scene's depth: there the old resolve is
  free and the second target would cost 0.2-0.3 ms.
- The finished depth is copied once per view for far-depth preservation, SSAO and the cel
  world ink, which used to copy it two or three times when all were active.
- `r_glSSAOReferenceSnapshot 1` restores the old in-scene snapshot for comparisons.

A Vulkan-style snapshot between the prepass's phases was tried first and dropped: reading
the scene's depth halfway through the prepass made the frame 0.2-0.7 ms dearer outdoors.

**Result** (GPU ms per frame, the default path against `r_glSSAOReferenceSnapshot 1` in the
same launch, three alternating rounds; negative is faster):

| Scene | Quality | Ultra |
|---|---:|---:|
| hub2 | -1.05 | -1.03 |
| storage2 | -0.59 | -0.57 |
| arena | +0.01 | -0.02 |
| airdefense1 | -0.07 | -0.09 |
| convoy1 | -0.05 | -0.04 |

OpenGL's half-resolution SSAO at Quality now costs 0.2-0.4 ms in hub2 and storage2, as
Vulkan's 0.1-0.4 ms does; its full-resolution Ultra SSAO in hub2 1.1 ms, against 1.80 ms
before and Vulkan's 0.93 ms. Frozen captures at the five reference poses on OpenGL Quality and Ultra, the default path against `r_glSSAOReferenceSnapshot 1` in the same launch, are identical in the final frame and the occlusion debug view (at most three pixels by one level, on the outdoor poses, where both settings take the same path). The PBR laboratory's SSAO controls pass 10/10 on OpenGL with and without the modern visible path.

**Leads:** the outdoor light-grid copy (about 0.3 ms with SSAO off in Air Defense 1, the arena
and convoy1, absent indoors), and why the in-scene resolve is free after a portal-sky
backdrop view, which this measurement only exploits.

## 13. MSAA and the HDR scene target (FPS-05)

FPS-05 measured the sample counts, the HDR scene target and the post-AA alternatives at the
Ultra preset on both backends, fixed one sample-count policy so that a preset draws the same
image on both, and made the effective count and its resolves visible.

### 13.1 Method

The FPS-04 method (section 12.2): in-launch toggle ladders in hidden 2560x1440 windows at the
five reference poses, a 360 degree sweep per 4 s window, `rendererBenchmarkCapture` GPU time,
each configuration against the mean of its neighbouring Ultra base windows (4x MSAA, SMAA
ultra, RGBA16F target). Both backends rebuild the scene target on the first frame after an
`r_multiSamples` or `r_hdrSceneTarget` change, so every count is measured in one launch.
Runtime `fps05-base` (`main` 6d3f1a566), measured with every peer session holding off. The
base windows varied by 0.03-0.46 ms within a launch, except storage2 (2.1-2.6 ms), whose
scripted lights change the scene mid-launch.

### 13.2 Results

GPU milliseconds per frame. "LDR target" is `r_hdrSceneTarget 0` (RGBA8) with the rest of
Ultra unchanged.

**OpenGL**

| Configuration | hub2 | storage2 | arena | airdefense1 | convoy1 |
|---|---:|---:|---:|---:|---:|
| 0x + SMAA | 6.71 | 7.41 | 6.69 | 5.82 | 6.27 |
| 2x + SMAA | 5.51 | 6.76 | 6.41 | 5.92 | 6.40 |
| **4x + SMAA (Ultra)** | 6.03 | 7.50 | 6.88 | 5.88 | 6.55 |
| 8x + SMAA | 7.23 | 9.22 | 8.12 | 6.99 | 7.30 |
| 16x + SMAA | 14.12 | 18.39 | 16.15 | 11.91 | 13.90 |
| 4x, no SMAA | 5.61 | 7.06 | 6.54 | 5.84 | 6.42 |
| No AA | 5.88 | 6.93 | 5.93 | 5.77 | 5.98 |
| TAA only | 6.71 | 7.76 | 6.34 | 5.70 | 6.52 |
| 4x + SMAA, LDR target | 5.49 | 6.30 | 6.10 | 5.67 | 6.31 |
| 0x + SMAA, LDR target | 5.94 | 6.72 | 6.28 | 5.83 | 6.21 |

**Vulkan**

| Configuration | hub2 | storage2 | arena | airdefense1 | convoy1 |
|---|---:|---:|---:|---:|---:|
| 0x + SMAA | 5.86 | 7.22 | 6.06 | 5.61 | 5.73 |
| 2x + SMAA | 6.08 | 7.73 | 6.34 | 5.90 | 6.13 |
| **4x + SMAA (Ultra)** | 6.82 | 8.82 | 7.22 | 6.17 | 6.51 |
| 8x + SMAA | 8.64 | 11.34 | 9.58 | 8.16 | 8.81 |
| 16x request (draws 8x) | 8.65 | 11.42 | 9.61 | 8.14 | 9.05 |
| 4x, no SMAA | 6.40 | 8.55 | 6.83 | 5.96 | 6.37 |
| No AA | 5.68 | 6.37 | 6.02 | 5.49 | 5.75 |
| TAA only | 6.02 | 7.47 | 6.21 | 5.83 | 6.13 |
| 4x + SMAA, LDR target | 6.34 | 7.49 | 6.69 | 6.08 | 6.11 |
| 0x + SMAA, LDR target | 5.74 | 5.82 | 5.89 | 5.56 | 5.05 |

- **16 samples are the outlier.** OpenGL draws them (`GL_MAX_SAMPLES` 32) at 2.0-2.5 times the
  4x frame, 6.0-10.9 ms more, more than the whole post chain of section 12. The Vulkan renderer
  never draws more than 8 (`VK_Image_SelectSampleCount`), so a 16x request costs exactly what 8x
  does there: the old Maximum drew two different images.
- **8x costs 0.75-1.7 ms over 4x on OpenGL and 1.8-2.5 ms on Vulkan**, for edges SMAA ultra
  already smooths.
- **4x with SMAA costs little over SMAA alone.** On OpenGL it is within -0.7 to +0.3 ms of 0x +
  SMAA: SMAA works harder without MSAA (0.5-0.8 ms on its own in the indoor scenes, 0.1-0.4 at
  4x), so in hub2 4x is cheaper than none. On Vulkan 4x costs 0.6-1.6 ms over SMAA alone.
- **TAA alone costs what SMAA alone does** (within 0.4 ms either way on both backends) and
  replaces the geometric smoothing with temporal accumulation; it stays the choice for scaled
  rendering (`r_temporalAA 2`), not a tier default.
- **The LDR target saves 0.1-1.3 ms at 4x** but clips the highlights bloom and the tone map are
  built on, so every tier that tone maps keeps the RGBA16F target (`r_hdrSceneTarget` follows
  the preset's tone map).

### 13.3 Policy

| Preset | MSAA | Post AA | Why |
|---|---:|---|---|
| Minimum, Low Power, Low, Performance | 0 | as FPS-02 | no post chain; unchanged |
| Balanced | 2x | SMAA medium | unchanged |
| Enhanced | 0 | SMAA high | FPS-02's choice; MSAA was its largest optional cost |
| Quality | 2x | SMAA high | on OpenGL often cheaper than SMAA alone (SMAA has fewer edges left); 0.2-0.5 ms over it on Vulkan |
| **Ultra** | **4x** | SMAA ultra | within 0.3 ms of SMAA alone on OpenGL and 0.6-1.6 ms on Vulkan; 8x costs 0.75-2.5 ms more for little |
| **Maximum** | **8x** (was a 16x request) | SMAA ultra | the most the Vulkan renderer draws, so Maximum is one image on both renderers; 16x on OpenGL cost 6-11 ms over 4x |

No preset asks for more than 8 samples; the presets self-test enforces it. 16x stays a manual
choice in the settings menu for OpenGL, and Vulkan reports drawing it at 8x. The count does not
change with resolution: MSAA's cost scales with the pixel count like the rest of the frame, the
tier classes are declared at 2560x1440 (section 11.1), and render scale or a lower tier is the
lever above that.

### 13.4 Visibility

- `gfxInfo` names the clamp on Vulkan (`reason=vulkan-clamp` where it draws fewer samples than
  asked; OpenGL already reported `gl-max-clamp`) and adds a line with the resolves of the last
  complete frame, each copy out of a multisampled target (`MSAA resolves last frame: color=1
  depth=3` at Ultra on both backends since FPS-04 and its follow-up).
- `r_multiSamplesEffective` (read-only) holds the count the last main scene drew with.
- The settings menu's MSAA row now carries a note naming the trade-off (each step up costs frame
  time; Ultra uses 4x with SMAA; Vulkan draws at most 8x) and, where the renderer draws fewer
  samples than applied, a line naming the count it draws, in all twelve languages.

## 14. The Awakening's outdoor battle (FPS-08 evidence), 17 November 2026

The first Awakening mission's landing-zone battle (`m01_stranarus_trench1`,
reached with `g_autoSkipCinematics 1` and a teleport to 160 160) was reported as
very slow. Hidden-window probes on the reference laptop, `.tmp/m01-polish/`:

- **Ultra, 2560x1440, GL:** about 27 ms a frame (frame interval 29-47 ms,
  spikes near 90 ms): about 7 ms game, 20 ms drawing (`profileFrameWork`,
  developer off). Ultra's class (75/45) is not met; this scene is not in the suite.
- **With the AI frozen** (`ai_freeze 1`) the same view takes about 16 ms with
  shadows on or off, and the point-cube cache size makes no measurable
  difference: the battle, not the map, costs the frame. 476 light definitions
  and 44,259 interactions; 80-90 lights in view in the open trench. The share
  of shadow-casting lights matches retail outdoor maps (35% `noshadows` against
  22-44% in airdefense1, convoy1, mcc_landing and hub1).
- **Shadows are not the battle's cost:** about 35 shadowed lights a view,
  about 26 of them cache hits; about ten fresh passes at 0.1-0.15 ms of GPU each.
- **CPU samples** (Visual Studio collector, xperf): drawing about 33% of the
  process, game 22%, the OpenGL driver 17%. In the game module,
  `idClip::ClipModelsTouchingBounds` and `idClipModel::Unlink` took about 48%.
  Interaction creation for animated models (`R_CreateLightTris`,
  `R_CalcInteractionCullBits`) took about 12% of the process.

Three changes with the same results, each with a switch to compare (`g_clipFastQueries 0` for the
first two):

1. `idClip::Contents` gathered every clip model (`-1`) and filtered by its
   content mask afterwards, defeating the sector contents test for every point
   query: openQ4's liquid probes for each projectile, physics particle and AI,
   every frame. It now gathers by the mask. Its share of trace gathering fell
   from about 58% to 8%.
2. `idClipModel::Unlink` rescanned every link in a sector for each sector a
   moving model left. It now marks the sector's contents summary stale (still a
   superset), and a query that would scan the sector refreshes it first.
   `Unlink` fell from about 516k samples to 13k (plus 86k of refreshes).

3. `R_CalcInteractionCullBits` tested each vertex of a surface against every
   light-frustum plane crossing it in a separate `Dot` + `CmpLT` pass, so an
   animated character in a light's corner was read up to six times per light,
   every frame. On x64, while the SSE2 SIMD processor is active, the kernel in
   `src/rendergeo/InteractionCullBits.h` reads each vertex once and evaluates
   the same planes with the same arithmetic in the same order: the bits are
   identical. `tools/tests/interaction_cull_bits_test.py` compiles the engine's
   own `Dot` and `CmpLT` code as the reference and compares 2.49 million
   vertices over every skip mask and vertex counts 0-52, including vertices
   placed on the epsilon (a one-rounding change to the sum order fails it).
   In the battle the cull-bit work fell from 25.3% to about 17% of the
   renderer's samples. `r_cullBitsOnePass 0` restores the per-plane passes.

Changes 1 and 2 cut about 10% of game-module time in the battle. Wall-clock A/B windows
were not usable: with `notarget` the spawners keep adding enemies nobody kills,
and other sessions loaded the machine to 100%, so the evidence is CPU-sample
shares from two runs. The remaining clip cost is ordinary movement traces
(projectile and monster slide moves, ground contacts). Not done: animated
models still rebuild every light interaction every frame (`R_CreateLightTris`
about 4% of the process after change 3), the driver's submission cost, and the
4-5% spent in OpenAL mixing.

## 15. CPU profile of the stock combat and hub2 scenes (FPS-08 evidence), 18 November 2026

A round of CPU sampling on the current build, to rank what the main thread
spends a frame on. Hidden 1280x720 windows on the reference laptop, OpenGL,
the Quality preset, the suite's `combat_airdefense1` wave and `indoor_hub2`
view with `benchmarkViewSweep`; 20 s of samples from the Visual Studio
collector, exported with `xperf -a dumper` and symbolized with
`llvm-symbolizer` against the build's PDBs (the collector's traces carry no
image debug identities, so `xperf -symbols` cannot name openQ4's frames). A
hidden window paces at 60 Hz, so shares are per frame of work, not frame
rates; other sessions kept the machine at 40-60% load, which ruled out
wall-clock A/Bs, so changes were judged by sample ratios inside one profile.

In the combat scene the main thread holds 94% of the samples. Shares of all
samples:

| Work | Share | Notes |
| --- | --- | --- |
| OpenGL driver | 28% | 11 points of it under draw submission (`RB_DrawElementsWithCounters`) |
| BSE effects (`R_AddEffectSurfaces`) | 10.6% | sprite particles 3.2, the per-frame walk of each segment's particle list 2.9 (cache misses on `mEndTime`) |
| Point-light shadow cube faces | 2.7% | the driver's cost of switching render target six times a cube |
| Depth copies for soft particles and SSAO | 2.2% | `CopyDepthbuffer`, mostly driver |
| Posed MD5 bounds | 2.0% | every animated model is skinned twice more a frame for its bounds: once in the game tic, once for the presentation pose |
| Static buffers re-specified for per-frame geometry | 1.8% | animated meshes and effects get a `glBufferData` each frame through `R_CreateAmbientCache` |
| Faded-decal pass | 1.0% | fixed, below |
| OpenAL (its own thread) | 4.5% | |

**Fixed: the faded-decal pass.** Every view, every decal on every entity in
view zeroed its vertex map, copied each vertex onto itself and remapped its
indexes, though a decal only changes when a triangle reaches its stay time or
a winding is added. A decal now records whether every vertex is referenced
(set by the pass, cleared by any addition) and its oldest triangle's start
time; while both say nothing can go, the pass returns at once. The pass it
skips would keep every triangle, move no vertex and leave the geometry flags
alone, so the result is exact. In the combat scene the pass fell from 4.9% to
0.9% of the scene front end (`RenderScene`), and per decal drawn it is 8.8
times cheaper. `r_decalFadeEarlyOut 0` runs the full pass on every decal.

**Measured and set aside: a framebuffer per cube face.** Giving each face of
a cube target its own framebuffer, attached once, made a face a bind instead
of a re-attachment. With the static cache off in hub2 (every cube redrawn
every frame) binding cost 0.62 of the caster drawing with it and 0.46
without: NVIDIA's driver charges for the render-target switch itself, and
six switches a cube remain. The change was reverted. The way to recover the
2.7% is fewer switches: all six faces in one target (layered rendering or a
cube atlas).

**Fixed: one render target per point cube.** OpenGL now attaches a point
shadow cube's colour and depth as one layered target, and the caster vertex
shader names each face through `gl_Layer`, which
`ARB_shader_viewport_layer_array` (or `AMD_vertex_shader_layer`) allows
outside a geometry shader. The CPU still walks the six faces with their own
matrices and per-face caster culling, so every face draws exactly the casters
it drew before; only the target switches go. One clear covers the six faces,
and a compose copies the cached cube into the scratch cube with
`glCopyImageSubData`, one call per image, where it used to bind both cubes and
blit each face. A cube now costs one bind of it and one back to the scene
target, where it took one bind a face (two composing) besides those. Without the extensions, or when the
two cubes' images differ, the faces are drawn one at a time as before, and
`r_shadowMapPointLayered 0` forces that for comparison. Vulkan followed on
24 November, with one rendering scope a cube where it had six
([measurements](vulkan-resource-profiling.md#shadow-map-savings-from-opengl-24-november-2026)). Shadows are
bit-identical: hub2 with `ai_freeze 1` and `g_stopTime 1`, five views with
the static cache off and five with it on, and four views of the combat wave
(composing over cached cubes), each captured layered, face by face and
layered again in one session, differ only where two layered captures also
differ (the animated HUD and one pixel of the battle). CPU samples, one build
toggled by the cvar:

| Scene | Cube pass, share of all samples | Binding / caster drawing | Non-drawing cube work / caster drawing |
| --- | --- | --- | --- |
| hub2, static cache off (every cube redrawn), face by face | 10.8% | 0.42 | 0.80 |
| hub2, static cache off, layered | 9.5% | 0.25 | 0.49 |
| Combat wave (cubes composed), face by face | 7.8% | 1.61 | 3.26 |
| Combat wave, layered | 2.6% | 0.56 | 1.11 |

Caster drawing itself did not grow (6.0% and 6.4% of hub2's samples), so the
driver did not move the switch cost into the draws. The combat wave varies
from run to run in how many cubes it composes; an earlier pair, taken while a
second probe overlapped it, gave 3.1% and 2.2% with the same direction in
every ratio. What remains is the one bind to each cube and the one back to
the scene target, about equal in cost: drawing all of a view's cubes before
its scene target is bound would take most of the rest. The opt-in shared
interaction stream (`RB_SharedWorldInteractionGLRenderPointMap`) still draws
face by face.

**Audio.** Per-thread CPU in hub2: the OpenAL mixer takes about 12% of a core
with a still camera and 16% while the view turns, 6% with
`s_useEAXReverb 0`. The four reverb slots run on silence too (the scene had
no audible voices), and turning re-sends each slot's panning every frame. Off
the main thread, so not a frame-rate cost on this machine, but a power and
low-core-count one.

Follow-ups, in order of measured share: the BSE particle walk and sprite
evaluation; the two render-target switches each point cube still makes
(down from one or two a face, above); the per-frame static
buffers for geometry that lives one frame; the double skinning for posed
bounds; the depth-copy framebuffer attach and detach; idle reverb slots
(done, below).

### Follow-up: idle reverb slots and the turning view

OpenAL Soft 1.25.1 runs every effect slot that holds a reverb on every mixer
update, whether or not a source feeds it, and each new set of slot
parameters makes it recompute every playing source as well (read from its
`alu.cpp` and `effects/reverb.cpp`). openQ4 kept all four area slots bound
and, while the view turned, sent every slot all 23 parameters each frame
because its panning had moved a fraction of a degree.

**What changed.** A slot that no playing voice has fed for longer than its
reverb rings now holds the null effect, which the mixer skips. The hold is
the reflection and late delays plus 1.5 times the slowest band's decay time
(90 dB down) plus a quarter second, from the slot's current preset: 2.5 s for
Generic, 15.4 s for Hangar. A voice wakes the slot before it attaches a send
or starts playing. The wake is published at once, because the frame's
deferred updates would otherwise reach the mixer after a source that
`alSourcePlay` started immediately. Before a slot goes idle, the sweep checks
that no playing source still sends to it. While a slot's requested
parameters keep changing in panning alone, the panning is resent only after
it has moved 0.05 (about 3 degrees). Once the view stops, the exact value is
sent.
`s_reverbIdleSlots 0` keeps all four reverbs running and
`s_reverbPanStep 0` resends every change. With both at 0 the old behaviour
returns exactly. `listReverbs` marks idle slots.

**Mixer cost, measured precisely.** The machine sat at 100% load from other
sessions, so the game's thread CPU moved by up to 3 points between two
identical windows (`s_useEAXReverb 0`, where the cvars do nothing). The cost
was therefore measured with a loopback benchmark: the shipped OpenAL32.dll
1.25.1 renders as fast as it can, with HRTF, 48 kHz, 480-sample updates as
the device uses, four EAX reverb slots holding Stone Corridor, Stone Corridor,
Bathroom and Hangar, and the view turning at 24 degrees a second as in
`benchmarkViewSweep 720 30000`. Figures are the minimum of 9 interleaved
6-second runs, in ms of mixing per second of audio:

| Scene | Before | After | No reverb slots |
| --- | ---: | ---: | ---: |
| No voices, still | 15.6 | 4.1 (idle slots) | 3.9 |
| No voices, turning | 15.7 (median 19.3) | 4.1 (idle slots) | 3.9 |
| 16 voices feeding the slots, still | 28.1 | 28.1 | 15.6 |
| 16 voices, turning | 30.8 (median 34.0) | 28.2 (median 31.5) | 15.6 |

With no voices, idle slots remove the whole reverb cost of the mix, about
three quarters of it. With voices playing, the slots must run. Resending the
panning every frame then cost about 9% more than a still view, and the
0.05 step brings that back to the still cost, cutting slot updates from 240 to
26 a second. On the main thread those updates took 0.27 ms of AL calls a
second, falling to 0.06.

**In game** (hub2, Quality, hidden window; per-thread CPU over 10 s windows
in one process, switching the cvars between windows, so the threads and
device stay the same): the mixer thread went from 4.5% to 3.1% of a core
with a still view (three windows each) and from 7.3% to 3.1% while turning
(two each). `s_reverbIdleSlots 1` alone gave 3.1% turning, and
`s_reverbPanStep 0.05` alone left it at 7.3%, since the scene had no voices.
The parent round's 12% and 16% were read under different load, and the
kit's thread tagging (start addresses in msvcrt.dll) read back as 0 in this
session. These figures show the direction; the loopback table gives the
size.

**The sound is unchanged.** OpenAL's wave writer recorded hub2 with 9 voices
playing, then `s_volume 0` for 18 s, then sound again, once with each
behaviour. The reverb tails after the stop match within 0.9 dB per 250 ms
block from -48 dB down to -151 dB, 118 dB below the playing level. At that
point the new build's slots went idle and the old one rang on inaudibly. The
level 0.5-4.5 s after sound resumed is -32.8 dB before and -32.7 dB after.
`SoundReverbCoreTest` covers the hold for every retail preset and the pan
step rules, and `sound_settings.py` passes its 35 mutants. The checked
settings path accepts slot 0 parked on the null effect while it still owns
its reverb.

## 16. The BSE particle runtime (FPS-08), 18 November 2026

Section 15 put BSE effects at 10.6% of the combat scene's samples under
`R_AddEffectSurfaces`. Counted with the game tic's own servicing of client
effects (`idRenderWorldLocal::UpdateEffectDef` from `rvClientEffect::Think`,
another 3.6%), effects took 12.8% of all samples. The wave keeps about 3,100
live particles in about 190 effects and 860 segments each frame
(`bse_speeds 1`).

**Where it went.** `rvSegment::UpdateSimpleParticles` was 3.6% of all
samples, 3.3 of them on one line: the load of each particle's `mEndTime`
while walking the segment's used list. Particles are objects several cache
lines long reached through `mNext`, so every particle was a cache miss every frame, only
to be counted as live. The walk ran for every serviced effect, drawn or not.
Drawing the same particles then missed again on the virtual `Render` call of
each one.

**What changed** (`src/bse/`):

- **Expiry stops at the first live particle** (`bse_particleListEarlyOut`).
  A simple segment's list is already in end-time order. Spawning inserts by
  end time, and only complex segments (constant, physics, timeout effects,
  electricity, lights) push to the front. So the expired particles are the
  ones at the head, and every particle after the first live one is live. The
  segment now keeps its list's tail, length and first and last end times
  through every change to the list. A frame with nothing to retire touches no
  particle; retiring takes them off the head in the old order. The live count
  the walk used to sum is the list's length, because only electricity
  overrides `Update` and its segments are complex. Spawning appends at the
  tail when the new particle ends strictly later than it, which is where the
  old walk would have put it. An equal end time still walks, so ties keep
  their order. Constant segments push their particles' end times on as they
  draw, so their tail is re-read before each insertion.
- **The next particle is fetched while one is drawn or updated**
  (`bse_particlePrefetch`), and each segment's first particle is fetched
  while the previous segment draws.
- **Two small exact skips without a cvar.** `ServiceEffect` looks the effect's
  decl name up only when `bse_singleEffect` is set, the only filter that can
  drop an effect there (`EC_IGNORE` is never rate limited). A sprite with zero
  rotation takes sin(±0) = ±0 and cos(±0) = 1 instead of calling `sinf` and
  `cosf`. Both are too small to resolve on their own in these profiles.

**Exactness.** Neither cvar changes a particle, vertex, bound or free-list
order. A validation build (not committed) checked, after every expiry pass,
that the list was in end-time order and its kept length, tail and end times
matched a full walk. It checked every generic pass the same way and every
fast-path insertion's tail end time against the tail particle. In the combat
wave and hub2 it ran 9.4 million list checks, 1.4 million generic passes and
0.5 million insertions without a mismatch. `bse_lifecycle_runtime.py` (start,
stop, restart, delete, save and restore of a stock effect) and
`bse_retail_parity.py` pass.

**Measured** with the method of section 15, but inside one profile: the probe
flips the cvars every 1.5 s for 60 s, and a `listCvars` or `listCmds` burst
marks which state each window is in. 150 ms around every burst is dropped.
Each cost is divided by the rest of the frame's tic and scene work
(`idGameLocal::RunFrame` plus `idRenderWorldLocal::RenderScene`, less BSE),
which the change does not touch, so frame-rate drift between windows cancels.
Combat wave, Quality, OpenGL, both cvars off against on (four profiles: 0.74,
0.74, 0.76 with prefetch held on, 0.77 on the final build):

| BSE work per frame, relative to the rest of the frame | Off | On | On / off |
| --- | ---: | ---: | ---: |
| All effects (service and draw) | 0.505 | 0.390 | 0.77 |
| Servicing | 0.227 | 0.097 | 0.43 |
| Expiry walk (`UpdateSimpleParticles`) | 0.130 | 0.005 | 0.03 |
| Spawning (`Check`) | 0.039 | 0.034 | 0.87 |
| Drawing (`RenderEffect`) | 0.278 | 0.293 | 1.05 |

Effects fell from 9.4% to 7.5% of all samples in that profile, and from
13.3% to 9.8% in the first. Drawing rises a little because the misses the
walk used to take now land on the first touch in the draw, for effects in
view. Off-screen effects no longer pay them at all. Prefetching on its own,
with the early-out held on, took drawing to 0.86 and 0.96 of its cost in two
profiles. The virtual-call miss fell from 1.45% to 0.21% of samples, part of
it moving to the next field read. In hub2, where most effects are serviced
but few are in view, effects cost 0.47 of their former per-frame work
(servicing 0.32).

**Measured and set aside.** Bounding a particle surface as each particle
writes its vertices, instead of reading them back afterwards, cost more
(0.60% + 0.95% of samples in the per-particle bounds step, against 1.36% for
the pass it replaced). Fetching two particles ahead, by following the
already-requested next particle's link, waited on that link and drew at 1.07
of one-ahead.

What remains in effects, about 7.5% of the combat scene: sprite and line
evaluation (envelope table lookups, positions, `sinf`/`cosf`), the per-model
vertex-cache release in `rvBSE::Render`, and per-frame owner updates.

## 17. What GPU particles could save (FPS-08), 21 November 2026

The question was whether moving BSE particles to the GPU would pay. Stock
effects are small for a GPU (the combat wave keeps about 3,100 live
particles, section 16), so the gain can only be CPU time. This section
measures its upper bound: the CPU cost of drawing every effect.

**Why only part of BSE could move.** A particle's position is a closed form
of its age (`rvParticle::EvaluatePosition`: start position, velocity,
acceleration, friction and offset envelopes), with no state carried between
frames. Sprites, lines and oriented quads could therefore be written once at
spawn and positioned by a vertex shader. Physics particles could not: they
trace the world and render models (`game->Translation` with
`CONTENTS_SOLID | CONTENTS_RENDERMODEL`), start impact effects and bounce, and
a depth-buffer collision would see only what is on screen. Light, decal,
model, debris, electricity and linked-trail segments also stay on the CPU.

**Method.** The combat wave of section 15 (`game/airdefense1`, Quality,
1280x720, hidden window, `benchmarkViewSweep`) alternated `bse_render 0` and
`1` in 24 windows in ABBA order. Each window waited 400 ms and then captured
60 frames with `profileFrameWork`. `bse_render 0` makes `rvBSE::Render`
return before building any geometry and stops effect decals. Effect lights are
presented during servicing (`rvSegment::Handle`), so they stay on and the
difference is the drawing work alone. Each on window was compared with its
neighbouring off windows on the median frame work (total less wait). One
further run attached the sampler (section 15's method, with the same
`listCvars`/`listCmds` markers) to split the difference. Other sessions held
the machine at about 95% CPU throughout, so the absolute milliseconds are
inflated; the shares are the steadier result.

| Run | Off-window median work (ms) | Drawing effects, paired median (ms) | Range over pairs (ms) |
| --- | ---: | ---: | --- |
| OpenGL 1 (8 pairs, 90-frame windows) | 12.97 | +3.77 | +0.90 to +6.94 |
| OpenGL 2 | 12.40 | +2.97 | -0.21 to +7.32 |
| OpenGL 3 | 9.93 | +1.93 | -4.03 to +11.98 |
| Vulkan 1 | 7.21 | +2.50 | -1.32 to +4.60 |
| Vulkan 2 | 10.14 | +2.60 | -0.83 to +5.23 |

Drawing effects costs about 2-4 ms of main-thread work per frame in this
scene, 20-30% of it. Nearly all of it is in the draw phase; the session phase
moves by under 0.2 ms.

**Where it goes** (OpenGL, sampled; each cost over the game tic less BSE
servicing, which `bse_render` does not change):

| Work | Off | On | Share of the difference |
| --- | ---: | ---: | ---: |
| Main thread (tic, scene and backend) | 5.781 | 6.812 | 100% |
| Front end, `R_AddEffectSurfaces` | 0.094 | 0.718 | 61% |
| CPU particle geometry, `rvBSEManagerLocal::RenderEffect` | 0.002 | 0.472 | 46% |
| of it: sprites / lines / envelope evaluation / vertex-cache release | | | 20 / 7 / 8 / 3% |
| Backend, `RB_ExecuteBackEndCommands` | 3.312 | 3.818 | 49% |
| of it: the soft-particle stage | 0.001 | 0.447 | 43% |
| OpenGL driver (all callers) | 2.804 | 3.178 | 36% |

Inside the soft-particle stage, 38% is the draws themselves, 30% the
once-per-view depth copy (`backEnd.currentDepthCopied` already limits it to
one), and 21% driver state. Vertex upload (`R_CreateAmbientCache`), BSE
servicing and decals do not move. The front-end and backend rows overlap
the driver row, so the shares do not add up to 100%.

**What GPU particles would remove.** The CPU geometry row: about 46% of the
drawing cost, roughly 1-1.3 ms per frame here, and less in quieter scenes
(hub2 services most of its effects off screen, section 16). Particles would
still be drawn and still need scene depth, so the backend half stays. Fewer,
instanced draws could reduce it, but so could batching the soft-particle
draws in the existing path. A full GPU simulation like DOOM (2016)'s, with
depth-buffer collision and its own particle lighting, would also change how
stock effects behave and look, which the stock-asset goal rules out. A
vertex-shader path for simple sprite and line segments is the only form worth
a prototype, judged against this bound. The Vulkan split was not sampled.

Runtime: the staged `.install` of 21 November 15:09 (client
`8b150828cba27f9d05a5d50c971d8a57e4ce44a05a3b664af37cfc6d35233088`,
renderer-gl `442ea68d...`, renderer-vk `acc6f425...`), built from `main` at
30f05fa50 or later; `src/bse` and `tr_light.cpp` are unchanged from there to
7045268b4. The scenario and scripts are in `.tmp/gpu-particles/`
(`combat_bse_render.cfg`, `ab.py`, `phases_render.py`); the raw runs were not
kept.

## 18. The retained HUD's composition (FPS-06), 22 November 2026

Section 6 attributed storage2's equal-settings difference to the retained HUD: 17
two-dimensional views and 34 render-target commands a frame against the classic HUD's 7
and 17. This section finds what composed them, removes it, and records what was and was
not measured.

**What it was.** A trace of every composition target the retained renderer allocates
(`AllocateSlot` in `src/ui/retained/Runtime.cpp`) showed six a frame in storage2, all from
one element, twice: the static grain on the Strogg gauges. Storage 2 comes after the
player's conversion, so its HUD is the Strogg one, which is why the Marine scenes of the
suite never showed the cost. The grain was authored as a sheet of ten translated tiles
(two columns by five rows of the installed `s_static` texture) under each gauge's fill
mask. A moving textured sheet under a mask can be neither cached nor drawn directly, so
each visible gauge took the general path every frame: a target for the tiles, a scratch
copy, a target for the mask, the mask applied and the result composited, which is five
target switches, three clears and five flushed 2D batches per gauge. The moving transform
also kept the whole Strogg HUD document from replaying its settled frame, so RmlUi
traversed and resubmitted it every frame.

**The change.** The grain is now authored as the EKG already was: one stationary quad
over the gauge whose repeating texture coordinates scroll (`image-offset-x` 0 to 1 and
`image-offset-y` 0 to -4 over the same two seconds; `tools/ui/remastered_hud_status.py`,
which regenerates `remastered_strogg.rui` and `remastered_strogg_awakening.rui`). A single
additive image that covers its mask is textured straight through the mask's cells with
no target, and a scrolling texture coordinate advances inside a replayed frame. No engine
code changed.

**Counts.** Hidden-window launches at the 0.13.2 settings on OpenGL, `r_rendererMetrics 2`,
most frequent per-frame value in a 2.5 s window:

| Scene | 2D views / target commands, retained HUD | classic HUD (`ui_retained 0`) |
|---|---:|---:|
| indoor_storage2, before | 17 / 34 | 7 / 17 |
| indoor_storage2 | 7 / 18 | 7 / 17 |
| indoor_hub2 | 7 / 18 | 7 / 17 |
| outdoor_airdefense1 | 7 / 18 | 7 / 17 |
| outdoor_convoy1 | 7 / 18 | 7 / 17 |
| combat_airdefense1 | 7 / 18 | 7 / 17 |
| effects_airdefense1 | 7 / 18 | 7 / 17 |
| vehicle_walker | 7 / 18 | 7 / 17 |

The retained HUD now adds no 2D view in any suite scene. Its one extra target command is
the root's own bind of the window before it draws; no batch is pending there, so it
flushes no view.

**The HUD's own main-thread time.** `ui_retainedProfile 30` in storage2 with the grain
moving, three hidden-window launches of each runtime (the same engine build; only the two
documents differ):

| | before | after |
|---|---:|---:|
| Retained HUD submission, median per frame | 0.37, 0.84, 0.94 ms | 0.19, 0.30, 0.33 ms |
| The Strogg HUD document alone, mean per frame | 0.38, 0.82, 1.07 ms | 0.21, 0.23, 0.25 ms |
| HUD documents replayed from their settled frame | 2.8-3.0 of 4 | 3.9-4.0 of 4 |

These are self-timed sections of the main thread, taken while other work shared the
machine, so the spread between launches is contention; the ordering held in every pair.
They cover the retained front end only. The backend's share of the ten extra views and
sixteen target commands, and the GPU's on Vulkan, are on top of it and were not measured.

**Pictures.** With reduced motion holding the grain at its rest position and the game
stopped (`g_stopTime 1`, `ui_retainedReplay 0`), the ammo gauge, whose only moving part is
the grain, was compared over 61,600 pixels at 2538x1312 without MSAA. The old and new
documents differ in 15,170 of them, 12,974 by one level of 255 and none by more than
seven: the single quad sits a fraction of a pixel from where RmlUi snapped each tile.
OpenGL and Vulkan draw identical pixels for each document. With motion on, two shots a few
frames apart show the grain moving 5 px left and 18-19 px down in 46-56 ms on the new
document and 5-6 px left and 19-22 px down in 53-69 ms on the old one: the same four rows
down and one column left every two seconds.

**Set aside: cutting the mask to each tile in the engine.** The first attempt kept the
tiles and taught the direct path to texture, for each tile, the mask cells inside it, cut
along the tile's edges. It removed the targets (7 views and 18 target commands, pictures
within one level of the general path on both backends) but cut and resubmitted about
10,000 vertices every frame, and the HUD's own time rose from 0.6-0.9 ms to 1.0-1.7 ms.
With the grain re-authored nothing in the HUD needs it, so it was not kept. The Strogg
pause menu's level block still tiles the same grain under a mask; it is a menu, outside
this category's frame-rate scenes, and can take the same re-authoring.

**Not measured.** Frame times. The suite's fullscreen launches need the machine and its
display to themselves, and neither was available: other sessions were building and
running clients throughout, and a hidden-window GPU ladder attempted alongside them
moved by more than a millisecond between identical windows. FPS-06's closure test (within
3% average and 10% p99 of 0.13.2 on every suite scene on both backends) is therefore still
open for storage2. The Vulkan soft-particle depth capture is section 19.

Runtimes: a worktree build of `main` at 590f2a20e (`debugoptimized`, `b_ndebug=true`,
client `137d167db54f59af...` with the documents as committed there and
`bb8e051175a7ed0f...` with the regenerated ones; the client embeds its pack's hash, so
the two differ by that alone). Scripts and raw runs: `.tmp/fps06/` (`phases.py`,
`pictures2.py`, `final.sh`, `final/`).

## 19. The Vulkan depth capture (FPS-06), 22 November 2026

Section 3.3 put 1.3 ms of the Vulkan backend's airdefense1 share on the soft-particle
depth capture, four times OpenGL's cost for the same effect. This section finds where
that time went and removes most of it.

**Where it went.** Two timing phases around the first depth capture of a frame
(`feedbackDepthResolve` and `feedbackDepthCopy` in `r_vkGpuPhaseProfile`) split it: at
the 0.13.2 settings (8 samples) the multisample resolve took 0.60 ms and the flipping copy
into `_currentDepth` 0.04 ms. A trace of the callers found two captures a frame in the
outdoor scenes, both for soft particles and both needed: one in the portal-sky view and
one in the main view, each against its own depth. Two captures of 0.64 ms are the 1.3 ms.

The resolve itself was not the cost. After the resolve pass, `VK_Exec_DepthResolveBarrier`
moved the multisampled depth target to the sampled layout, and the capture then moved it
straight back to the attachment layout to resume rendering; nothing sampled it in between.
On the reference GPU a multisampled depth image leaving its attachment layout costs a pass
over every sample.

**The change.** A depth capture (`VK_Exec_CopyRender`) now leaves a multisampled source
in its attachment layout: the barrier after the resolve synchronizes it without changing
the layout. The resolve, its sample-zero mode, the scratch image and the copy are
unchanged, so the captured depth is the same. `r_vkDepthCaptureLayoutReference 1` restores
the two transitions for comparison. Every depth capture takes the path: soft particles,
the heat haze's depth test, depth-reading post materials and the SSAO and cel-ink world
depth copies.

**Cost.** Hidden-window launches on Vulkan, 300 profiled frames per window while the view
turns once, mean GPU time; `reference` is `r_vkDepthCaptureLayoutReference 1` in the same
launch, and the two windows of each setting agreed within 0.03 ms on the resolve:

| Scene, 0.13.2 settings (8 samples) | captures a frame | resolve, reference | resolve, now | portal-sky view | main view's post-fog pass |
|---|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 2 | 0.60 ms | 0.12 ms | 1.25 to 0.67-0.71 ms | 0.79 to 0.24-0.25 ms |
| combat_airdefense1 | 2 | 0.60 ms | 0.12 ms | 1.25 to 0.64 ms | 0.98-1.05 to 0.30 ms |
| effects_airdefense1 | 2 | 0.60 ms | 0.12 ms | 1.25 to 0.64 ms | 0.98 to 0.34 ms |
| outdoor_convoy1 | 2 | not captured | 0.13 ms | 0.77 ms now | 0.40-0.45 ms now |
| vehicle_walker | 2 | 0.63 ms | 0.15 ms | 1.66 to 1.13-1.20 ms | 0.85 to 0.29-0.31 ms |
| indoor_hub2 | 1 | 0.58 ms | 0.14 ms | none | 0.89-1.01 to 0.31 ms |
| indoor_storage2 | 1 | 0.84-0.85 ms | 0.18-0.21 ms | none | 0.64-0.77 to 0.24-0.38 ms |

Each capture is 0.44 to 0.65 ms cheaper, so a frame with a portal sky saves about 1 ms of
GPU time and an indoor frame about 0.5 ms. In airdefense1 the two views together went from
5.0 ms to 4.2-4.3 ms. The capture that was 1.3 ms a frame is now about 0.33 ms (two
resolves of 0.12 ms and two copies of 0.04 ms).

At today's Ultra preset (4 samples), which takes three depth captures a frame in the
airdefense1 scenes (SSAO's world depth among them), the resolve fell from 0.31 ms to
0.08 ms, the main view from 4.53-4.55 ms to 4.16-4.17 ms in outdoor_airdefense1 and the
portal-sky view from 0.88 ms to 0.62 ms. So the change reaches every multisampled preset,
not only the 0.13.2 comparison.

**Pictures and validation.** With the game stopped, shots with the change and with the
reference in one launch are identical in outdoor_airdefense1, effects_airdefense1,
indoor_hub2 and vehicle_walker outside the HUD's scrolling EKG (zero differing pixels of
3.3 million; the EKG box differs equally between two shots of the same setting). The
Vulkan validation layer reported nothing in those scenes or in indoor_storage2.

**Also priced.** A third phase, `feedbackColor`, times the frame's first colour copy out of
the active target: 0.15-0.23 ms at 8 samples and 0.12-0.13 ms at 4 where a scene takes
one. It is a resolve of the colour target and shows no comparable waste.

**Not measured.** Frame times: these are GPU phase timings from hidden windows on a
machine other sessions were using, which the per-phase means tolerated (windows of one
setting repeat within 0.03 ms) but which say nothing about fullscreen frame rate. OpenGL's
cost for the same capture was not re-measured here. FPS-06's closure test against 0.13.2
remains open.

Runtime: a worktree build of `main` at 1848bdde8 plus this change (`debugoptimized`,
`b_ndebug=true`; client `3bbc1a30b7432647...`, renderer-vk `758a6a723ea91992...`).
Scripts and raw runs: `.tmp/fps06/` (`vkphase.py`, `vkpic.py`, `vksurvey.sh`, `vksurvey/`,
`vkpic1/`, `vkpic2/`).

## Appendix: artifacts

Everything below lives in the repository's ignored `.tmp/` tree on the measurement machine;
nothing of it is committed. A run directory holds `plan.json`, one `summary.jsonl` record per
launch, each launch's engine log, per-frame CSVs, cvar dump and (where taken) stack samples
under `<label>/<scenario>/round<N>/`, and `report/summary.md` with `aggregate.json`,
`passes.json` and one frame-time plot per scenario, regenerated at any time with
`python tools/tests/performance_suite.py report --runs <dir> --out <dir>/report`.

**Runtimes** (`.tmp/stock-runtime/`, each a client, its renderer modules, game libraries
and paks; SHA-256 of `openQ4-client_x64.exe`):

| Runtime | Build | Client SHA-256 |
|---|---|---|
| `perf-head` | `main` d856fe6bb + the frame-logger extension, debugoptimized, b_ndebug (worktree `.tmp/wt-perf-head`, build `.tmp/perf-build-head`) for sections 3-9; restaged on 9 November from `.install` with the FPS-02 build for section 11 | `aa07229e9204932206709afaa7575c677baf70a5ca86457ccb818e64976c40b1` (sections 3-9), `6d1e35432d096b389502ffb1551b074d0b711b9d688a7bf36df91c04f9d69f1b` (section 11) |
| `perf-0132` | tag `v0.13.2` (fcdd56967) + the same extension, release paks (worktree `.tmp/wt-perf-0132`, build `.tmp/perf-build-0132`) | `0313af56a5ba763180304ceb7f72af8a6a330367fd5cce6e0b367b2d6bf59385` |
| `v0132-release` | the published 0.13.2 Windows x64 package, unmodified | `a15d3a1a956843914d4dff1cee081e777f14d571f172a5050749c85dff543ac1` |
| `perf-bisect-834564945` | `main` at 834564945 (2 October), pass 1 | `93b50504578f6b2172897b0164b3355799b819c725e2460406b0c5e9b26e14af` |
| `perf-bisect-156ced3fd` | `main` at 156ced3fd (15 October), pass 2, client-only staging | `32dc13aafe9d1776034e5afdf244cff31cd35040037dce49fafa6426805235fd` |
| `perf-ref` | `main` 94e0b14ec, debugoptimized, b_ndebug, staged from `.install` (the FPS-01 reference runtime, section 10) | `44064cda370395a79c14a2e899647027ad113283d7c03e155e24f476ed2efd4b` |
| `fps04-base` | `main` 4f67e7fa3, debugoptimized, b_ndebug (worktree `.tmp/wt-fps03`, build `.tmp/fps03-build`), section 12 before | `dae2d0d55c0babff9064667b285829213f67534567772c700ea3096eac7497e7` (renderer-gl `a088d314...`) |
| `fps04-head` | the same with the FPS-04 change, section 12 after | `986ba61998357430ca29b3385dd668857b43eda196f9d6027d682bfde3ced8c4` (renderer-gl `fb407391...`) |

`perf-bisect-56a74bd48` (22 October) was built but not measured before the chain was paused.
The renderer and game modules of `perf-head` carry PDB paths into `.tmp/perf-build-head`,
which was relinked after staging; the suite therefore hands the sampler the runtime's own
directories as its symbol path (section 3.3).

**Run directories** (`created` is the local time the run's plan was written; a run's
launches follow it in the order of its `summary.jsonl`):

| Run directory | builds | API | scenarios | launches | created | note |
|---|---|---|---|---:|---|---|
| `.tmp/perf-suite/matrix-gl` | v0132/head/headeq | gl | the seven timed scenarios | 63 | 2026-11-07 20:33 | section 3.1 |
| `.tmp/perf-suite/toggles-gl` | head | gl | outdoor_airdefense1, effects_airdefense1, indoor_hub2 | 3 | 2026-11-07 22:02 | effects launch overflowed the console buffer, repeated below |
| `.tmp/perf-suite/toggles-eq-gl` | v0132/headeq | gl | indoor_storage2, outdoor_airdefense1 | 4 | 2026-11-07 22:41 | section 4.1 |
| `.tmp/perf-suite/msaa-gl` | head/headm4/headm0/headnopost | gl | outdoor_airdefense1, effects_airdefense1, indoor_hub2 | 12 | 2026-11-07 22:58 | section 4.2 |
| `.tmp/perf-suite/default-gl` | v0132def/headdef | gl | outdoor_airdefense1, combat_airdefense1 | 4 | 2026-11-07 23:16 | section 3.2 |
| `.tmp/perf-suite/drift-gl` | v0132/headeq | gl | indoor_storage2, outdoor_airdefense1 | 4 | 2026-11-07 23:22 | section 4.2 |
| `.tmp/perf-suite/attrib-gl` | v0132/head/headeq | gl | outdoor_airdefense1, combat_airdefense1, effects_airdefense1, indoor_hub2 | 12 | 2026-11-07 23:39 | section 4.3 |
| `.tmp/perf-suite/hitch-gl` | v0132/head | gl | hitch_firstuse, transition_ad1_ad2 | 8 | 2026-11-07 23:56 | section 5 |
| `.tmp/perf-suite/release-gl` | v0132rel/v0132 | gl | outdoor_airdefense1, combat_airdefense1, indoor_hub2 | 12 | 2026-11-08 00:03 | section 2 |
| `.tmp/perf-suite/bisect-gl/834564945` | v0132/b834564945 | gl | indoor_storage2, outdoor_airdefense1 | 8 | 2026-11-08 00:31 | section 6 |
| `.tmp/perf-suite/matrix-vk` | v0132/head/headeq | vk | the seven timed scenarios | 63 | 2026-11-08 00:50 | section 3.3 |
| `.tmp/perf-suite/toggles-vk` | head | vk | outdoor_airdefense1, effects_airdefense1, indoor_hub2 | 3 | 2026-11-08 02:12 | outdoor launch idle, excluded and repeated below |
| `.tmp/perf-suite/toggles-eq-vk` | v0132/headeq | vk | indoor_storage2, outdoor_airdefense1 | 4 | 2026-11-08 02:48 | section 3.3 |
| `.tmp/perf-suite/msaa-vk` | head/headm4/headm0/headnopost | vk | outdoor_airdefense1, effects_airdefense1, indoor_hub2 | 12 | 2026-11-08 03:06 | section 3.3 |
| `.tmp/perf-suite/default-vk` | v0132def/headdef | vk | outdoor_airdefense1, combat_airdefense1 | 4 | 2026-11-08 03:23 | 0.13.2 outdoor launch idle, excluded and repeated below |
| `.tmp/perf-suite/drift-vk` | v0132/headeq | vk | indoor_storage2, outdoor_airdefense1 | 4 | 2026-11-08 03:29 | 0.13.2 storage2 launch idle, excluded and repeated below |
| `.tmp/perf-suite/attrib-vk` | v0132/head/headeq | vk | outdoor_airdefense1, combat_airdefense1, effects_airdefense1, indoor_hub2 | 12 | 2026-11-08 03:47 | section 3.3 |
| `.tmp/perf-suite/hitch-vk` | v0132/head | vk | hitch_firstuse, transition_ad1_ad2 | 8 | 2026-11-08 04:04 | section 5 |
| `.tmp/perf-suite/release-vk` | v0132rel/v0132 | vk | outdoor_airdefense1, combat_airdefense1, indoor_hub2 | 12 | 2026-11-08 04:11 | section 3.3 |
| `.tmp/perf-suite/toggles-gl-effects` | head | gl | effects_airdefense1 | 1 | 2026-11-08 04:30 | section 4.1 |
| `.tmp/perf-suite/msaa8-gl` | head/headm8 | gl | outdoor_airdefense1, effects_airdefense1, indoor_hub2 | 6 | 2026-11-08 04:45 | section 4.2 |
| `.tmp/perf-suite/toggles-eq-repeat-gl` | v0132/headeq | gl | indoor_storage2 | 2 | 2026-11-08 04:54 | section 4.1 |
| `.tmp/perf-suite/toggles-eq-repeat-vk` | v0132/headeq | vk | indoor_storage2 | 2 | 2026-11-08 05:07 | section 4.1 |
| `.tmp/perf-suite/attrib-storage2-gl` | v0132/headeq | gl | indoor_storage2 | 4 | 2026-11-08 05:20 | section 6, stack samples |
| `.tmp/perf-suite/attrib-storage2-vk` | v0132/headeq | vk | indoor_storage2 | 4 | 2026-11-08 05:26 | section 6, stack samples |
| `.tmp/perf-suite/toggles-eq-vk2` | headeq | vk | indoor_storage2, outdoor_airdefense1 | 2 | 2026-11-08 05:32 | section 3.3 |
| `.tmp/perf-suite/toggles-vk-outdoor` | head | vk | outdoor_airdefense1 | 1 | 2026-11-08 05:48 | section 3.3 |
| `.tmp/perf-suite/ref-gl` | ultra/quality/enhanced (`perf-ref`) | gl | the seven timed scenarios | 63 | 2026-11-08 18:32 | section 10, FPS-01 reference run |
| `.tmp/perf-suite/ref-vk` | ultra/quality/enhanced (`perf-ref`) | vk | the seven timed scenarios | 63 | 2026-11-08 19:59 | section 10; Quality outdoor round 3 idle, repeated |
| `.tmp/perf-suite/default-vk-redo` | v0132def | vk | outdoor_airdefense1 | 1 | 2026-11-08 05:58 | section 3.3 |
| `.tmp/perf-suite/drift-vk-redo` | v0132 | vk | indoor_storage2 | 1 | 2026-11-08 06:00 | section 3.3 |
| `.tmp/perf-suite/viewdiag`, `viewdiag2` | v0132/headeq | gl | indoor_storage2, hidden window, `r_rendererMetrics 2` | 3 | 2026-11-08 06:10 | section 6, the view breakdown |
| `.tmp/perf-suite/bisect-gl/156ced3fd` | v0132/b156ced3fd | gl | indoor_storage2, outdoor_airdefense1 | 8 | 2026-11-08 06:16 | section 6 |
| `.tmp/perf-suite/screen-gl`, `screen-vk` | ten preset+override candidates (`perf-ref`) | gl, vk | combat, effects, hub2, convoy1, storage2 | 50 each | 2026-11-08 22:01, 23:13 | section 11.2 |
| `.tmp/perf-suite/screen2-gl`, `screen2-vk` | four candidates (`perf-ref`) | gl, vk | the same five | 20 each | 2026-11-09 00:30, 00:59 | section 11.2 |
| `.tmp/perf-suite/screen3-gl`, `screen3-vk` | three candidates (`perf-ref`) | gl, vk | the same five | 15 each | 2026-11-09 01:29, 01:51 | section 11.2 |
| `.tmp/perf-suite/fps02-gl` | ultra/quality/enhanced (`perf-head`, FPS-02 build) | gl | the seven timed scenarios | 63 | 2026-11-09 02:38 | section 11.6, FPS-02 reference run |
| `.tmp/perf-suite/fps02-vk` | ultra/quality/enhanced (`perf-head`, FPS-02 build) | vk | the seven timed scenarios | 63 | 2026-11-09 04:02 | section 11.6 |
| `.tmp/perf-suite/fps04-ultra-gl`, `fps04-ultra-vk`, `fps04-quality-gl` | head/base (`fps04-head`, `fps04-base`) | gl, vk, gl | the six multi-pass timed scenarios, toggle ladders | 12, 6, 12 | 2026-11-12 19:49, 20:29, 20:50 | section 12.6; six launches lost the foreground |
| `.tmp/fps03-close/price/` | before/after (`fps04-base`, `fps04-head`) | gl, vk | hub2, storage2, arena, airdefense1, convoy1, hidden GPU ladders | 30 | 2026-11-12 21:11 | sections 12.3-12.5 (`pricesummary.py`) |
| `.tmp/fps03-close/img/` | before/after | gl, vk | the same five poses, frozen captures | 20 | 2026-11-12 18:58 | section 12.7 (`imgsummary.py`) |

**Chain scripts and kits** (`.tmp/perf/`): `phase2.sh` and `phase3.sh` with their step
scripts (`run_matrix.sh`, `run_toggles.sh`, `run_msaa.sh`, `run_default.sh`,
`run_drift.sh`, `run_extra.sh`, `run_bisect.sh`, `run_bisect2.sh`,
`build_bisect.ps1`, `build_bisect_client.ps1`), the chain logs under
`.tmp/perf-suite/*.log` (`phase2.log`, `phase3.log`, `bisect-gl.log` carry the step
markers and the pause), the bisection build logs under `.tmp/perf/bisect-logs/<sha>/`, and
the 0.13.2 game-library checkout the first bisection candidate needed
(`.tmp/perf/game-repo/`).

## 20. Static optic art and HUD document size (FPS-06), 23 November 2026

A round of optimizations confined to the retained HUD documents (`.rui`) and
their generators; no engine code changed. Each HUD document was measured with
the native `--hud-bench` and in the engine with `ui_retainedProfile` (and
`ui_hudProfile` for events) in hidden-window scenes, baseline and candidate
built from the same engine and staged side by side.

**Where the vertices were.** At rest in the engine the Marine and Strogg HUDs
cost 0.07 and 0.14 ms a frame (their gauges are already cached layers) and the
tank HUD 0.08-0.21 ms. The outliers were the static optics: the air-defence
cannon's HUD drew 218k vertices a frame at 720p and the zoom scopes 117k
(machine gun), 170k (nailgun) and 137k (railgun), because their rings,
radial gradients and hazes are large antialiased meshes resubmitted every
frame, ten times that at 4K.

**The change.** Each run of optic art that never moves or changes now sits
under an isolating group (opacity 0.999) the size of the view, which the
runtime caches as a layer and composites as one quad a frame. Runs keep their
places between the moving parts (the compasses, the nailgun's lock lines,
arrow, readouts and lock-driven glow, the railgun's turning ring, ammunition
cells and sweep), so nothing changes order. Two traps found on the way: a
nested opacity layer inside such a group keeps it from caching (the cannon's
glow now carries its 0.44 in its gradient stops), and a layer keeps only what
lies inside its group's box, so a group inside the 960 dp optical center cut
the hazes off at wide views; the groups span the view instead.

| HUD (engine) | Before | After |
| --- | --- | --- |
| Air-defence cannon, 720p | 218k vertices, 0.82-0.98 ms | 20k, 0.39-0.57 ms |
| Air-defence cannon, 4K | 414k, 2.3-7.6 ms | 40k, 0.83-0.99 ms |
| Machine gun scope, 1080p moving, OpenGL | 166k, 1.36 ms | 25k, 0.91 ms |
| Railgun scope, 1080p moving, OpenGL | 234k, 4.11 ms | 34k, 0.68 ms |
| Nailgun scope, 1080p moving, OpenGL | 264k, 1.82 ms | 47k, 0.62 ms |
| Scopes at 4K over the Marine HUD | 207k / 326k / 347k | 40k / 65k / 55k |

The moving-scope rows are `ui_scope_performance.py`, which passes on both
builds; on Vulkan the three scopes went from 5.5, 7.0 and 4.0 ms to 0.7-1.6,
0.8-3.5 and 0.9-2.2 ms over three runs on a shared machine. Pictures of the
frozen cannon view differ by at most 2/255 inside the optic; the scopes match
side by side (the remaining differences are the scene's smoke and the railgun
sweep's phase between runs).

**Document size.** The four weapon wheels, the quick-chat wheel, the HUD
artwork catalog and its coverage registry were written indented, about four
times their content. They are now compact JSON with identical content:
weapon wheels 5.1-7.5 MB to 1.1-1.7 MB, quick chat 4.2 to 0.9 MB, the
artwork catalog 8.2 to 2.1 MB. Loading a weapon wheel through the native
loader took 142 ms with the indented file and 87 ms compact, process start
included; the catalog is parsed once a level on a loading worker.

**Smaller items.** The kill feed's glide, which moved four lines with a track
each, now moves the feed in one track; ten state declarations the Competitive
scoreline no longer reads are gone. A kill feed event costs 1-2 ms in the
debug-optimized engine either way, most of it flushing that frame's pending
HUD state before the event runs.

**Left alone.** The vehicle HUD's gauges (16k uncached vertices) have moving
fills, where a cached layer would be invalidated as they move; the Awakening
speeder's race pips (23k in the bench) were not measured in the engine.

## 21. Depth of field (REN-12), 25 November 2026

REN-12's depth of field had not been priced. It is situational rather than part of
the always-on chain: the weapon wheel, a focused in-world screen, scripted cinematic
focus and the `r_dof` capture camera.

**Method.** Hidden-window ladders on airdefense1's reference pose, frozen
(`g_stopTime 1`), Ultra with `r_depthOfField 1`, view 2538x1312 (a 2560x1440 window),
RTX 4060 Laptop. Each variant sits between DoF-off windows. The game's lens is driven
through the `script` console command with no input: the screen-focus lens is
`sys.setDepthOfFieldLens( 50, 12, 12 )` plus `sys.setDepthOfField( 48, 2, 0 )`
(the focused screen's 50 mm f/2 at 12 px), the cinematic lens
`sys.setDepthOfFieldLens( 85, 0, 0 )` plus autofocus at f/2. Vulkan gains a `dof`
GPU phase (`r_vkGpuPhaseProfile`) around the captures, passes and composite. It is
timed inside one command buffer, so CPU contention on the shared machine does not
reach it. The phase includes the drain of the work before it, so it reads higher
than the whole-frame delta. OpenGL has only the whole-frame GPU time, read at the
25th percentile of each window's own frames. A first OpenGL run, taken while peers
compiled, stalled 100-800 ms a frame and was discarded.

**Where the time went.** The bokeh gather took every blurred pixel through the
quality's full spiral: 128 samples for a script or a focused screen, 64 for the
wheel, whatever the pixel's blur. At 1080p the screen-focus lens's 6-texel disc put
128 samples 0.94 texels apart, three times denser than the wheel's 1.55. The
other passes are small by comparison, but the 3x3 tent read nine taps and the
composite rewrote every in-focus pixel unchanged.

**The change.**
- The game's focus (wheel, screen, script) now takes the samples its blur needs.
  On the largest disc they sit 1.5 gather texels apart (`DOF_GATHER_SPACING`), or
  as far apart as the quality's count puts them, whichever is wider. A smaller
  disc keeps that spacing with fewer samples, in proportion to its area, but never
  fewer than 16. The screen-focus lens takes 51 samples at 1080p, 75 at this view
  and still 128 at 4K. The wheel keeps 64 from 1080p up and takes 31 at 720p.
  The `r_dof` capture camera keeps its quality's full count on every pixel, and so
  does the game's focus under `r_dofFixedSamples 1`, the reference toggle.
- The tent is four bilinear taps half a texel off centre, the same filter
  exactly. The composite discards pixels it would leave unchanged. The gather
  loop no longer carries an angle for round apertures and folds the per-pass
  terms out of the loop.

| Vulkan `dof` phase, ms | Before | After | After, `r_dofFixedSamples 1` |
| --- | ---: | ---: | ---: |
| Screen-focus lens | 1.93 | 1.34 | 1.88 |
| Cinematic lens | 1.85 | 1.18 | 1.61 |
| `r_dof` camera, quality 2 | 0.89 | 0.67 | - |
| `r_dof` camera, quality 3 | 2.41 | 1.88 | - |

At 1920x1080 the laptop GPU shifted clocks between windows (DoF-off windows
3.0-7.5 ms), so only same-launch figures are firm: the screen-focus lens took
0.92 ms against 1.33 with the full count, and before the change it took 1.40-1.70.

OpenGL was resolved on 9 December 2026 by adding a non-blocking 4-slot `GL_TIMESTAMP`
GPU timer query ring around `RB_STD_DepthOfField` (`r_dofProfile`, `src/renderer/draw_common.cpp`
& `src/renderer/DepthOfField.cpp`), avoiding `GL_TIME_ELAPSED` nesting with `RendererMetrics`
and isolating the DoF pass from whole-frame GPU clock noise. Measured at `2538x1312` Ultra
on `game/airdefense1` (`r_ignoreGLErrors 0`, `0` GL errors, 40–41 steady-state samples per
case, RTX 4060 Laptop):

| OpenGL `RB_STD_DepthOfField` (`GL_TIMESTAMP`), ms | Spaced (`r_dofFixedSamples 0`) | Fixed (`r_dofFixedSamples 1`) | Saving |
| --- | ---: | ---: | ---: |
| Screen-focus lens (50 mm f/2, 1269×656 gather, 75 vs 128 samples) | 0.854 (0.850–0.859) | 1.186 (1.181–1.202) | -0.332 (-28.0%) |
| Cinematic lens (85 mm f/2, 1269×656 gather) | 1.018 (1.012–1.026) | 1.211 (1.204–1.220) | -0.193 (-15.9%) |
| `r_dof` camera, quality 2 (128 samples, 1269×656) | 0.800 (0.793–0.811) | - | - |
| `r_dof` camera, quality 3 (192 samples, 2538×1312 full-res) | 3.556 (3.535–3.588) | - | - |
| `r_dof` camera, quality 2 after `vid_restart` | 0.801 (0.793–0.807) | - | 0 GL errors |

(Earlier 25 November whole-frame OpenGL ladders had found GPU clock drift of 5.2–15.4 ms
across windows, masking the 0.2–0.3 ms pass difference until the per-pass `GL_TIMESTAMP`
timer ring was added.)

**Pictures.** Inside one launch, spaced samples against the full count differ by
at most 6 levels (screen) and 8 levels (cinematic) at the 99.9th percentile. Both
are at PSNR 44 dB, and the share of pixels off by more than 8 levels (0.09 %)
matches two identical windows of the old build. Crops at 1:1 cannot be told apart.
Across launches the scene's animation moves 60 % of pixels even with DoF off. On
the static fifth of the frame, the new shaders at full count match the old ones to
1-2 levels, and the camera's frames are identical.

## 22. A renderer round: copies, layouts and posed bounds (FPS-08), 25 November 2026

A round of profiling and code audit across the renderer on both backends, to
find work a frame does for nothing and defects on shipping paths. Four audits
read the OpenGL frame path, the front end, the Vulkan frame path and the post
chain; every finding was checked against the code before it was changed, and
the ones that could not be measured or reproduced are listed at the end as
leads rather than fixed.

**Method.** The Visual Studio collector that section 15 used returned no CPU
samples at all (another profiler on the shared machine held the kernel
sampling session), so the profiles here come from `tools/debug/cpu_sampler.py`,
which suspends the busiest thread, copies its stack and walks it offline: 300
samples a second for 25 s in a hidden 1280x720 window, Quality preset, the
suite's `combat_airdefense1` wave and `indoor_hub2` view under
`benchmarkViewSweep`. Shares are of the main thread's running samples; samples
blocked in a wait or in the hidden window's pacing spin are dropped. The walk
cannot unwind through the graphics drivers, so driver time shows as a share
without callers and about half the samples have no path back to the frame
loop: engine functions are ranked by their own share, not by inclusive time
that passes through a driver. Other sessions kept the machine at 100% load
throughout, so nothing here is a wall-clock A/B. Each change is judged by a
count the engine prints, a picture comparison inside one launch, a GPU
timestamp inside one command buffer, or a sample ratio.

**Where the main thread's time goes** (combat wave, Vulkan, share of running
samples):

| Work | Share | Notes |
| --- | ---: | --- |
| Vulkan driver | 10% or more | attributed to the driver's nearest export |
| `memcpy` | 7.9% | 2.2% copying geometry into the frame ring (`VK_Ring_Alloc`), 0.8% frame-temp vertices for effects |
| BSE effects (`R_AddEffectSurfaces`) | 8.4% | with their servicing in the game tic, 2.3% more |
| Skinning for drawing | 2.5% | `TransformVertsAndTangents` |
| Skinning for bounds | 2.3% | `TransformVertsNew` under `BoundsFromJoints`: once a tic and once a rendered frame for every animating model |
| Legacy HUD state under the retained HUD | 1.8% | `idUserInterfaceLocal::StateChanged` from `idPlayer::DrawHUD` |
| Receiver scan for shadow-map admission | 1.4% | `R_ShadowMapReceiversAllowMaps`, rescanned each time an interaction of the light is rebuilt |
| Ambient caches for regenerated meshes | 1.4% | `R_CreateAmbientCache`: a new static block for every skinned surface every frame |
| Overlays on skinned models | 1.2% | `AddOverlaySurfacesToModel` |

On OpenGL the same engine rows appear under a driver share of at least 12%,
plus 4% in the driver's locks.

### 22.1 Poses between tics take their bounds from the tic

`idRenderModelMD5::BoundsFromJoints` skins every vertex of a model to bound one
pose. The game asks for it once a tic (`idAnimator::GetBounds`) and again for
every pose drawn between two tics (`idEntity::UpdatePresentationPose`, the view
weapon, client models), so a character's mesh was skinned for its bounds once
a tic and once more for every rendered frame, besides the skin that draws it.

A skinned vertex is a weighted sum of what each of its joints makes of a
joint-space offset, `v = sum( w * ( R * o + t ) )`. Between two poses it
therefore moves no further, on any model axis, than the furthest any joint
carries any of its offsets, times the vertex's summed weights. Each joint's
offsets lie in a box known from the mesh, and the largest of a linear function
over a box comes from its centre and half size. So the mesh in the new pose
lies inside its exact bounds in the old pose, widened on each axis by that
travel: about a dozen multiplies a joint (`PosedBoundsCore.h`,
`idRenderModel::BoundsFromReferencePose`). The animator keeps the pose its
exact bounds were skinned from (`idAnimator::GetPresentationBounds`) and
poses between tics are bounded from it; a pose more than
`r_posedBoundsReferenceLimit` (16) units of travel away is skinned as before,
and so is every tic, so nothing the game logic reads changes.

Two cheaper-looking routes were measured on the stock characters first and set
aside. The union of the posed joint boxes alone holds the mesh but is 14-20%
longer than the exact bounds on its worst axis and 30-45% larger in volume
(marine, Strogg marine, gladiator, grunt and gunner over their animations),
because a vertex weighted lightly to a distant joint drags that joint's box
with it. Skinning only the vertices whose joint boxes reach outside the bounds
found so far is exact but skips only 12-37% of the vertices on four of five
characters (48% at best with one vertex to a test).

- **Containment.** `r_posedBoundsFromReference 2` skins every pose it answers
  and compares. In the combat wave, 20,000 answers: none outside its widened
  bounds, 99.8% within the limit, mean travel 0.3-1.4 units and at most 15.8.
  `PosedBoundsCoreTest` checks 1,200 random pose pairs against a
  double-precision skin, a quarter turn that only the box's half size can
  bound, unnormalized weights, joints without weights and non-finite joints.
- **Cost.** Skinning for bounds is `idSIMD_SSE2::TransformVertsNew` and skinning
  for drawing is `TransformVertsAndTangents`, which the change does not touch
  and which stands for how much animated geometry a profile saw. Main-thread
  samples in 30 s profiles of the combat wave on Vulkan (300 a second, one
  rendered frame a tic; the wave differs from launch to launch, so each
  setting was profiled twice, alternating):

  | Profile | Bounds skinning, samples | Draw skinning, samples | Bounds / draw |
  | --- | ---: | ---: | ---: |
  | Every pose skinned (`r_posedBoundsFromReference 0`) | 85, 110 | 97, 99 | 0.88, 1.11 |
  | Widened | 36, 66 | 79, 84 | 0.46, 0.79 |

  Bounds skinning falls from 0.99 to 0.62 of the draw skinning on
  average, with a wide spread between launches. A third of the bounds requests
  were for poses between tics in the baseline profile (34% by callers), and
  what remains is the tic's own exact skin. That one runs once a tic and the
  pose between tics once a rendered frame, so the share removed should grow
  with the frame rate. That was not measured: a hidden window paces at 60 Hz,
  and slowing time to get several frames a tic (`timescale 0.25`) switches the
  interpolation off, so those profiles show no poses between tics at all.

### 22.2 OpenGL copies the view only for a reader

`r_debugRenderToTexture 1` now counts whole-view colour and depth copies
(`CpyFrameBuf`, `CpyDepthBuf`).

- **The post-process pass.** `RB_STD_DrawShaderPasses` copied the view into
  `_currentRender`, a float image, whenever its first surface sorted as
  post-process. The game's resolve, anti-aliasing and composite passes sort
  there and sample only `_forwardRenderResolvedAlbedo` and `_postProcessAlbedo*`,
  so every frame on every preset from Performance up paid a full-window copy
  that nothing read. The pass now scans its surfaces for a stage that samples
  `_currentRender` (the test the per-stage fallback already used) and copies
  only then (`r_postProcessCaptureOnDemand`).
- **The light grid's depth copy.** `RB_PrepareLightGridDepthTexture` ran in
  every view once the light grid program existed, which is from the first map
  with a grid until the renderer restarts: the HUD, each of the game's
  fullscreen passes, and every view of later maps without a grid. It now runs
  where the light grid pass can draw, a 3D view of a world with a grid
  (`r_lightGridDepthOnDemand`). The fog pass, which writes no depth, no longer
  discards the copy either; Vulkan had the same reset and loses it too.

| Quality preset, hidden window, copies a frame | Colour before | Colour after | Depth before | Depth after |
| --- | ---: | ---: | ---: | ---: |
| `game/airdefense2` (light grid, as every multiplayer map) | 3 | 2 | 10 | 3 |
| `game/hub2` | 2 | 1 | 3 | 3 |
| `game/airdefense1`, combat wave | 3 | 2 | 4 | 4 |

Pictures: with the world frozen (`g_stopTime 1`), captures with the old and
new behaviour inside one launch are identical in every pixel in hub2 and in
airdefense2.

### 22.3 Vulkan leaves multisampled depth an attachment

Section 19 found that moving a multisampled depth image out of its attachment
layout and back costs about a pass over every sample, and removed that round
trip around depth captures. Two more were left:

- `VK_Exec_SetRenderTarget` moved the outgoing target's depth to the sampled
  layout with its colour. The game unbinds its multisampled forward target once
  a frame and the next frame's bind moved the depth back. No shader samples a
  multisampled depth image (only colour has `sampler2DMS` readers); every
  reader takes a resolved copy.
- The frame's depth resolve (`VK_Exec_ResolveRenderTargets` with
  `resolveDepth`) left its source in the sampled layout too.

Both now keep a multisampled depth image in the attachment layout
(`r_vkDepthTargetLayoutReference 1` restores the moves). Every later user
starts from the tracked layout, so only barriers change.

Two barriers a frame go (123 to 121 in `rendererVulkanMemoryInfo` at every
sample count). Whole-frame GPU time comes from `rendererBenchmarkCapture`, 256
frames a window, at 2560x1440 in a hidden window on hub2 with the world frozen
(`g_stopTime 1`), Quality preset with the sample count overridden. Windows
alternate between the two settings in one launch, and each window of the new
layouts is paired with the reference window after it; two launches:

| Anti-aliasing | Pairs | Reference minus new, median of the pairs | Reference slower in |
| --- | ---: | ---: | ---: |
| 2x | 8 | +0.10 ms | 6 |
| 4x | 8 | +0.05 ms | 6 |
| 8x | 7 | +0.28 ms | 7 |

Other sessions' clients shared the GPU through both launches. The frame read
about 6.3 ms at every sample count, where a quiet stretch earlier in the day
read 4.6 ms at 2x and 6.3 ms at 8x, and windows of one setting moved by up to
0.4 ms. The saving at 2x and 8x is small but repeats; the 4x figure is inside
the noise.

That quiet stretch had used `r_vkDepthCaptureLayoutReference` as the reference
and read 0.34, 1.18 and 2.30 ms at 2x, 4x and 8x. The switch also restores the
round trips that section 19 removed, so those figures are that change and this
one together, at the Quality preset, whose SSAO and soft-particle captures make
more of them than the 0.13.2 settings section 19 measured. They are not this
change's, which is why it has a switch of its own.

Pictures at 2x and 4x are identical in every pixel between the two settings
inside one launch, and the Khronos validation layer reports nothing with the
new layouts.

### 22.4 Defects fixed

- **A light updated while effects are added broke the view's visibility
  stamps.** `R_CreateLightRefs` and `R_CreateEntityRefs` bumped `tr.viewCount`
  to tell which areas already hold a reference. The view being built keeps its
  visible areas, entities and lights under the same counter. Effects are
  serviced inside `R_AddEffectSurfaces`, and an effect whose light starts,
  moves or changes size there rebuilds that light's references in the middle
  of the view. From then on, for the rest of that view, `R_CullEffectByArea`
  finds no area visible and drops the effects later in the list, and an entity
  or light asked for again gets a second view entry. Area references now have
  their own stamp (`tr.areaRefCount`, `portalArea_t::refCount`). This one was
  found by reading and was not seen in play: in the combat wave no light's
  references were rebuilt while effects were added (`bse_frameCounters` now
  prints the count as `areaRefs`), at normal speed or with `timescale 0.25`,
  and the effects culled by area are as many on the old build as on the new
  (11.7 and 11.3 a view).
- **A freed frame-temp overflow block was revived and never freed again.** When
  a frame's temp allocations overflow the legacy arena, `AllocFrameTemp` hands
  out a static block that is already on the deferred free list.
  `R_TouchVertexCache` cannot tell it from a live static block, and
  `idVertexCache::Touch` moved it back among the live ones, where nothing owned
  it: the header and its memory leaked for the rest of the session. `Touch`
  now leaves a block without an owner alone. Only Vulkan fills that arena
  (OpenGL streams temp data through the upload ring), and a stock firefight
  filled 1.8 MB of its 2 MB, so Vulkan's arena is now 8 MB.
- **The underwater view was timed in frames.** Its warp, caustics and particle
  drift read `backEnd.frameCount / 60`, so they ran at the frame rate's
  multiple of their authored speed and through a pause. Both backends now pass
  the view's `floatTime`, as materials do.
- **A full Vulkan pipeline set stayed full.** The sets are keyed on the scene
  target's formats and sample count, and nothing evicted. A full stage set
  returned no pipeline for every new key, which drops the surface; the other
  sets returned another key's pipeline. A full set now asks for every pipeline
  to be retired at the next frame start (the path a swapchain format change
  takes), at most once in 600 frames, and the stage set holds 256 instead of
  64. Cycling sixteen anti-aliasing and HDR settings in one session did not
  fill the old set in hub2, so no failure was reproduced.
  `rendererVulkanMemoryInfo` now prints each set's count.

### 22.5 Smaller savings

- The automatic temporal anti-aliasing rule read `com_maxfps` through the cvar
  system by name, and is asked for every surface that keeps its previous
  positions; it now finds the cvar once.
- `R_AddModelSurfaces` projected the bounds of every view entity for its
  scissor, including entities that are in the view only to cast a shadow and
  whose rectangle is already empty. Intersecting into an empty rectangle
  leaves it empty, so those are skipped.

### 22.6 Leads, not changed

In rough order of what they look worth. None is measured unless it says so.
[Section 23](#23-the-renderer-round-continued-state-queries-and-the-receiver-scan-fps-08-25-november-2026) takes them up one by one and says what
became of each.

- **Vulkan copies stencil shadow volumes into the frame ring every frame**
  (`VK_Exec_BindShadowGeometry`), where ambient geometry is resident. Balanced
  and Performance draw all shadows as volumes. In hub2 at
  Balanced the frame ring takes 1.49 MB a frame with stencil shadows and
  0.50 MB with `r_shadows 0` (`rendererVulkanMemoryInfo`, 331 frames each): about
  1 MB a frame, some 0.14 ms of copying at the rate the static geometry work
  measured.
- **The receiver scan** above rescans a light's whole interaction list each
  time one of its interactions is rebuilt (1.4% of the combat wave on Vulkan).
  Keeping the verdict across a change needs the entity-side inputs it reads
  (view entities, remembered models) to invalidate it too.
- **Regenerated skinned surfaces take a new static vertex block every frame**,
  and a second for stencil shadow casters. Frame-temp blocks for surfaces
  regenerated this frame would do, once every holder of the pointer drops it
  when the snapshot is kept into the next frame.
- **OpenGL's light grid pass** sets about 90 pieces of state per receiver
  surface (25 uniforms, six texture units bound and unbound) for one draw.
- **OpenGL's soft-particle stage** rebinds its program and uploads nine
  uniforms for every stage; six are constant for the view.
- **The game's post chain** makes two or three plain full-screen copies a
  frame (the resolve into the SMAA source, SMAA's normalize pass, and a
  resolve that is a copy when anti-aliasing is off).
- **SSAO copies the finished depth into its own image** even when
  `_currentDepth` already holds it.
- **Subviews and the resolution scale.** Read from the code, not reproduced:
  with Resolution Scale below 100% on OpenGL, a remote camera's crop is sized
  against the window, not the scaled target, and direct mirrors draw at native
  scale into it.
- **Back sides of two-sided skinned surfaces** re-derive their tangents every
  frame; the front side's, with the normal negated, are the same basis.
- **Every draw surface zeroes a 296-byte deformation record** that only the
  shared deformation path reads.
- **The legacy HUD's state** is still evaluated every frame under the retained
  HUD (1.8% of the combat wave).

## 23. The renderer round continued: state queries and the receiver scan (FPS-08), 25 November 2026

The leads section 22 ranked were taken up one by one: each was measured first,
with the profiles and the kit of that section, and only what held up was
changed. Two changes came of it, one of them from a profile rather than from
the list, and most of the list turned out smaller than it read (23.4). The
method and the machine are section 22's: a hidden 1280x720 window that paces
at 60 Hz, the Quality preset, the suite's `combat_airdefense1` wave and
`indoor_hub2` view, other sessions sharing the machine, and so counts and
comparisons inside one launch rather than wall-clock frame rates.

### 23.1 OpenGL asks the driver for nothing it set itself

**The cost.** A state query (`glIsEnabled`, `glGetIntegerv`, `glGetError`) is
answered from the driver's own state. A driver that queues an application's
commands for a worker thread (NVIDIA's threaded optimisation, Mesa's glthread)
has to finish every queued command before it can answer, so each query makes
the calling thread wait for the driver. A profile of the light grid map for
lead four showed it: a third of the main thread's running samples sat in the
driver's wait for its own thread, called from `idImage::CopyDepthbuffer`,
`CopyFramebuffer` and the shadow map passes, where section 22's profiles of a
driver without a worker thread had the same share inside the driver's drawing
code.

**The count.** A wrapper that notes the call site of every state query that
reaches the driver (`r_glStateQueryReport`) counted 49 a frame in hub2 at the
Quality preset:

| Queries a frame | Asked by | For |
| ---: | --- | --- |
| 24 | the four copies of the screen and the depth buffer | both framebuffer bindings, the read and draw buffers, the scissor test and its box, to put them back |
| 7 | render target clears | the scissor test, to turn it off and back on |
| 9 | three shadow map passes | blending, the scissor and stencil tests and the clear colour, to put them back |
| 3 | the SSAO occlusion pass | the viewport, the scissor box and the scissor test |
| 3 | full-screen passes | the array buffer binding |
| 1 | the multisample resolve | the scissor test |
| 2 | the error flag | once at the end of the frame, once in the resolve |

Every one of those values had been set by the renderer. The combat wave, with
six or seven copies and about seven shadow map passes a frame, asked 68 to 73
as the fight went on.

**What changed.**

- *State the renderer set is remembered* (`GLQueryShadow.h`,
  `r_glStateQueries`). In the OpenGL module, macros replace `glEnable`,
  `glDisable`, `glScissor`, `glViewport`, `glClearColor`, `glPushAttrib` and
  `glPopAttrib` and the queries for every source file, which is every caller
  there is. The setters record what they set (the enables of blending and the
  scissor, stencil, cull and depth tests, the scissor box, the viewport, the
  clear colour); a pushed attribute group comes back with its pop; a query of a
  recorded value is answered without the driver. A value nothing has set yet is
  asked for once. A value the driver may not keep as given is not recorded: a
  scissor box with a negative size, a viewport larger than the implementation's
  limit, a clear colour outside [0,1]. The array buffer binding is answered
  from the vertex cache's own record. The call sites are unchanged.
- *A copy takes the state it puts back from the bound target*
  (`r_glCopyTargetState`). The back end binds a render target to both
  framebuffer bindings and selects its buffers every time it makes one current,
  and records it in `backEnd.renderTexture`, which the copies already trusted
  for their source. A target is compared with OpenGL the first time a copy sees
  it and every 64th copy after that; one that differs is reported and asked
  about from then on, and the copy that found the difference uses the driver's
  answer. The check found one such caller at once: the SSAO pass points
  `backEnd.renderTexture` at its world depth target for one copy without
  binding it. It now names the target that stays bound
  (`backEnd.copyBoundTarget`).
- *The resolve reads the error flag only when the answer is used*: before a
  depth resolve, whose own check must not find an older error, or while errors
  are being reported (`r_ignoreGLErrors 0`). The check at the end of the frame
  still finds whatever is pending. What differs is the rare frame with an
  error in it: an error raised while the scene was drawn now stays pending
  through the post chain, where a buffer storage operation would count it as
  its own failure, as it already did for any error raised after the resolve.

| Queries reaching the driver, a frame (Quality) | Before | After |
| --- | ---: | ---: |
| `game/hub2` | 49.0 | 1.24 |
| `game/airdefense2` (light grid) | 49.0 | 1.31 |
| `game/airdefense1`, combat wave | 68 to 73 | 1.4 |

What is left in these scenes is the error flag at the end of the frame and,
once in 64 copies, the four values a copy compares. Paths they do not run may
still ask, and an image upload still reads the error flag (a preset switch
that reloads textures shows as up to 19 reads a frame while it lasts);
`r_glStateQueryReport` names the call site of every query that reaches the
driver.

**Exactness.** Both changes have a mode that answers, asks the driver as well
and reports a difference (`r_glStateQueries 2`, `r_glCopyTargetState 2`). With
both on, no difference in hub2, in airdefense2, in the combat wave, or in hub2
under each of the nine presets from Minimum to Maximum. Screenshots with the
world frozen are identical in every pixel between the old and the new path
inside one launch, in hub2 and in airdefense2. `renderer_gl_display_policy`
compiles both pieces against a driver that counts the queries it answers and
keeps OpenGL's rules for the attribute stack, clamped viewports and rejected
sizes; all 25 deliberate breakages of the two pieces fail it.

**What it buys depends on the driver, and was not measured where it matters.**
With a driver that draws on the calling thread a query is cheap, and the
main thread's CPU time is the same (hub2 view sweep, CPU seconds a second of
the main thread over 25 s, a launch each):

| | Launch 1 | 2 | 3 | 4 | 5 | Mean |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Queries asked (`r_glStateQueries 0`, `r_glCopyTargetState 0`) | 0.325 | 0.311 | 0.292 | 0.318 | 0.221 | 0.293 |
| Answered | 0.289 | 0.318 | 0.291 | 0.305 | 0.281 | 0.297 |

In those launches no other thread of the process used more than 0.011 CPU
seconds a second: the driver was not using a worker thread, with either path.
It had been in two earlier profiles of the old path, where its wait for that
thread was 21% (hub2, 12 s) and 33% (airdefense2, 25 s) of the main thread's
running samples; in the hub2 launch it stopped using the thread before the
next window. Whether NVIDIA's driver uses its worker thread is its own
decision ("Threaded optimisation: Auto") and cannot be set from the
application, so the frame time with the thread in use and the queries gone was
not measured. The claim that stands is the count.

**Not covered.** The state record belongs to the OpenGL module; the OpenGL ES
module keeps its queries except in the copies, whose code is shared.
On Linux both pieces pass GCC's syntax check in all three renderer modules
(every file of the OpenGL module, the changed files of the other two) and
Clang's for the changed OpenGL files; nothing was run there, and macOS was not
compiled. A frame handed to a headset ends with the record forgotten, since
the compositor's calls are not the renderer's; that path was not run on a
headset.

### 23.2 Vulkan's receiver scan follows its interactions

A light that renders shadow maps may leave its stencil volumes out only if
none of its receivers needs them (`R_ShadowMapReceiversAllowMaps`: authored
GLSL lighting has no shadow map sampler). The verdict for a view was memoized
on the view light and thrown away whenever one of the light's interactions
changed state. An animating entity frees and rebuilds its interaction with
every light it touches in every view, so each of those cost a walk of that
light's whole interaction list: 1.4% of the combat wave on Vulkan in section
22's profile.

The memo is now corrected from the interaction that changed
(`R_ShadowMapReceiverScanChanged`, `r_shadowMapReceiverScanIncremental`). While
it allows maps, every interaction on the list passed, so the one that changed
decides alone. While it does not, the scan stopped at the interaction that
blocked it and read nothing after it: nothing that happens to another
interaction changes the verdict while that one still blocks, and once it does
not, or leaves the list, the list is read again at the next question. Only a
whole scan ever concludes that a light's receivers allow maps. An interaction
that is being built also takes the verdict its entity recorded from the same
model a moment earlier instead of walking the model's surfaces again for every
light.

| Combat wave, Vulkan, Quality | Whole scan after any change | Corrected in place |
| --- | ---: | ---: |
| Whole scans of a light's list, a frame | 50.0 | 6.1 |
| Interactions tested, a frame | 4,948 | 651 (546 in whole scans, 105 one at a time) |
| The scan and its upkeep, of the main thread's running samples | 1.66% (49 of 2,955) | 0.61% (35 of 5,745) |

A second launch of the new path tested 761 interactions a frame and sampled
0.63% (36 of 5,712); the old path's second launch was lost to a stall of the
sampler. Other sessions loaded the machine unevenly across the launches (1,801
frames in the old path's window, 1,410 and 1,524 in the new path's), so it is
the shares that compare, not the sample counts, and frame time was not
compared at all.

`r_shadowMapReceiverScanIncremental 2` keeps the old protocol's verdict beside
the new one and compares them at every question: 206,899 answers in the
combat wave and 106,350 in hub2, none different.
`rendererVulkanMemoryInfo` prints the counts.

### 23.3 Smaller

- `_currentRender` and `_currentDepth` are recognised by image name for every
  image of every stage drawn, and the emitter-panel test by material name for
  every surface of every interaction built. Each now looks at the first
  character before it compares the prefix (0.5% of the combat wave on Vulkan,
  0.3% on OpenGL, in string compares).
- `rendererVulkanMemoryInfo` splits what Vulkan's frame rings were filled with:
  vertex streams that are not resident, index lists, the index lists of
  surfaces whose vertices are resident, and the two streams of stencil shadow
  volumes (`r_vkResourceProfile 1`).

### 23.4 Section 22's leads, measured

| Lead | What the measurement says | Now |
| --- | --- | --- |
| Vulkan copies stencil shadow volumes into the frame ring | hub2 view sweep, kB a frame: 1,223 into the rings at Performance, of them 482 of volume vertices and 425 of volume indexes; 1,177 at Balanced, 467 and 368. At Quality the view's lights render shadow maps and no volume is uploaded | left: resident copies of static volumes need a key that outlives the frame, and the upload memo is keyed on pointers and lives one frame. The largest piece of Vulkan's uploads at the presets that draw volumes |
| The receiver scan | 23.2 | done |
| A static vertex block a frame for every skinned surface | 1.4% of the combat wave on Vulkan, of which about 0.4% is the allocation and 0.4% the copy; frame-temp blocks would save the first | left: a snapshot kept into the next frame holds the pointer |
| OpenGL's light grid state per receiver | 0.36% of the main thread's running samples with 45 receivers in view (`game/airdefense2`), about 0.02 ms a frame | set aside |
| OpenGL's soft-particle uniforms | the stage is 3.0% of the combat wave on OpenGL, 1.1% of it the draws themselves and 0.4% the depth capture | left |
| The post chain's plain copies, SSAO's own depth copy | not measured: GPU time, and a `_currentDepth` taken earlier in the view is not known to be the finished depth | left |
| Subviews under Resolution Scale | not reproduced. Both stock render maps are 512x256, a subview's crop is taken in the virtual units of the crop around it, so it always fits; the camera feeds of `game/storage1` and `game/mcc_1` show nothing at the start of the map | open, unverified |
| Back-side tangents | `R_DeriveTangents` is 0.03% of the combat wave | set aside |
| The 296-byte deformation record | every `memset` on the main thread together is 0.27%; five shared domains read the zeroed record without asking whether it was initialised | set aside |
| The legacy HUD's state under the retained HUD | 1.2% on Vulkan, 0.4% on OpenGL; the stock windows' scripts still run their time events from that state under the retained HUD | left to the interface work |

[Section 24](#24-resident-stencil-shadow-volumes-on-vulkan-fps-08-26-november-2026) takes up the first row.

New from this round:

- **Vulkan copies every index list into the frame ring every frame**, the
  lists of surfaces whose vertices are resident included: 164 of 188 kB a
  frame at Performance and 319 of 441 kB at Quality in the hub2 sweep.
  Resident index lists need an identity for an index array first; a vertex
  stream has its cache block's.
- **At Quality the same sweep uploads 441 kB of vertex streams that are not
  resident a frame**, against 94 kB at Performance. Not looked into.
- **The error flag at the end of the frame is the one state query left on
  OpenGL** (`GL_CheckErrors`), and a depth resolve for temporal anti-aliasing
  adds one in the middle of the frame. It is how a driver error reaches the
  log today; reading it less often would remove the last forced wait.

## 24. Resident stencil shadow volumes on Vulkan (FPS-08), 26 November 2026

Section 23.4 left one lead as the largest piece of Vulkan's uploads: at
Performance and Balanced, which draw every shadow as a stencil volume, both
streams of every volume were copied into the frame rings every frame.
(Enhanced still draws its point lights' shadows that way; the three presets
below Performance draw no shadows.) This section takes it up. The method is section 22's (hidden 1280x720 window paced
at 60 Hz, `indoor_hub2`, other sessions sharing the machine), with one
addition: where a setting can be switched inside a launch, the two settings
alternate in phases of the same launch and the main thread's CPU time is read
at each phase boundary, so that both see the same map, driver state and load.

### 24.1 What the copies were made of

Counted over one whole revolution of the hub2 view sweep (22 s, 1,321
frames), the rings took 1,465 kB a frame, 965 kB of it shadow volumes: 508 kB
of volume vertices and 457 kB of volume index lists. Balanced and Performance
give the same numbers; at Quality the view's lights render shadow maps and no
volume is uploaded. (Section 23's figures were eight-second windows of the
same sweep, which is why they differ from these and between the two presets.)

A temporary counter in the upload path, since removed, split two 600-frame
windows of that sweep by what a volume is:

| Share of the volume bytes | Window A | Window B |
| --- | ---: | ---: |
| Vertices of volumes that own their projected vertices (prelight volumes) | 77% | 59% |
| Index lists of those volumes | 76% | 53% |
| ... of which the same bytes as the frame before | 100% | 100% |
| Vertices of volumes cast from an entity's surface, in a block that persists | about 46% of the rest | about 23% of the rest |
| Index lists of such volumes that repeat | 59% of the rest | 31% of the rest |
| Index bytes a draw actually reads (caps left out when the view is outside) | 84% | 72% |

So most of the copying moved bytes that never change: dmap's combined volume
of the static world for each static light. What does change is cast from
models that animate. Copying only the index range a draw reads was the other
idea; at a sixth to a quarter of the index bytes that still have to be copied
it was not worth a second code path.

### 24.2 What changed

Vulkan already keeps the vertex streams of surfaces that outlive their frame
in a persistent buffer (`r_vkStaticGeometry`): a stream is identified by its
vertex cache block and the serial of that block's allocation, and is copied
once when it has been the same allocation for 150 ms.

- *A volume's vertex stream is such a block.* A prelight volume's projected
  vertices have a block of their own; a volume cast from an entity's surface
  borrows the block of that surface's paired vertices, which every light's
  volume of the surface shares. Either becomes resident the same way, in the
  same buffer.
- *An index list becomes resident where it shares a block's life.* An index
  list is not in the vertex cache and has no serial. But the surface that owns
  a block was allocated with its index list and frees the block when it is
  freed (`R_GeoFreeVertexCaches`), so for that surface the block's header and
  serial identify the list too. A volume qualifies when it has projected
  vertices and the block names the surface's own `shadowCache` field as its
  owner: every prelight volume. Its list is kept under the block's key with
  one bit set, with the list's address and length beside the serial, so that
  a surface that ever showed another list under the same block would start
  again. A volume that borrows its block does not qualify: its list is one of
  many over that block, a new one for each light and each time the
  interaction is built again, and it stays in the ring.
- The buffer takes index lists as well as vertices, and an index offset is
  decoded like a vertex offset (`VK_Exec_IndexStream`) wherever a volume is
  bound, including the shared interaction domain's prepared volumes.

`r_vkStaticShadowVolumes 0` copies every volume as before.
`rendererVulkanMemoryInfo` prints the volume bytes drawn from resident copies.

### 24.3 Result

| hub2 view sweep, one revolution, kB a frame (Balanced and Performance alike) | Copied | Resident |
| --- | ---: | ---: |
| Into the frame rings, everything | 1,465 | 781 |
| Volume vertices into the rings | 508 | 113 |
| Volume index lists into the rings | 457 | 162 |
| Volume bytes drawn from resident copies | 0 | 685 |

Seven tenths of the volume bytes and nearly half of everything the rings took
no longer move. At Enhanced, which draws only its point lights' shadows as
volumes, the same revolution copied 848 kB of volumes a frame and copies 186.
In the combat wave at Balanced, where sixteen animated
characters cast volumes that are rebuilt every tic, 606 of 1,284 kB of volume
bytes a frame come from resident copies. It depends on the map: at the player
start of four others (Balanced, one revolution, kB a frame),

| Map | Volume bytes still copied | Drawn from resident copies |
| --- | ---: | ---: |
| `game/mcc_1` | 125 | 706 |
| `game/airdefense2` | 97 | 128 |
| `game/storage2` | 0 | 66 |
| `game/medlabs` | 439 | 106 |

`medlabs` draws few prelight volumes there: its volumes are cast from entity
surfaces, whose lists stay in the ring.

**What it costs to copy.** Main thread CPU time a frame at a static hub2 view
where the old path copies 1,050 kB of volumes a frame and the new one 267 kB,
phases of 900 frames alternating in one launch, four of each:

| ms of main-thread CPU a frame | Copied | Resident | Difference |
| --- | ---: | ---: | ---: |
| Balanced | 3.18 (2.95 to 3.30) | 2.68 (2.59 to 2.78) | 0.50 |
| Performance | 3.31 (3.04 to 3.63) | 3.00 (2.62 to 3.21) | 0.31 |
| Balanced, a quieter machine | 2.87 (2.81 to 3.00) | 2.19 (2.10 to 2.27) | 0.68 |

Each of the twelve adjacent pairs is lower with the volumes resident, by 0.07
to 0.90 ms. That is 0.4 to 0.9 ms for each megabyte no longer copied, several
times the 0.14 ms section 22 assumed. The rings are memory mapped for the
device to read, and by this measurement writing them is slow; the same then
holds for what the rings still take (24.4). Two later launches at Enhanced,
on a machine whose load moved a phase by a millisecond either way, did not
resolve the difference: 3.73 against 3.64 ms and 3.16 against 3.05 ms, six of
eight pairs lower.

**Exactness.** `r_vkStaticGeometry 2` compares every resident stream with its
source at every draw. With it on: 212,939 draws of resident streams in hub2 at
three presets, the combat wave and the four maps above, none different. (The
comparison reads the resident buffer back, and those runs drew 3 to 43 frames
a second; hub2 and the combat wave draw 60 without it.) Pictures of a frozen world are identical in every
pixel with volumes resident and copied, with the scene drawn normally and with
the volumes themselves drawn in colour (`r_showShadows 2`).
`renderer_vulkan_static_geometry` runs the real functions against an
allocator double: promotion, a recycled header, another list under the same
block, a borrowed block, a copy of the surface, both switches and the
comparison mode; all 22 deliberate breakages of the new code fail it.

**Not covered.** The render thread modes (`r_vkRenderThread 1` and `2`) were
not run; in mode 2 the snapshot's copies never qualify, as before. The buffer
(96 MiB) held 2 to 4 MB of resident streams in these scenes, so its eviction
under pressure, which volumes now share with surfaces, was exercised only by
the test. On Linux the executor passes GCC's and Clang's syntax checks and the
two tests pass; the game was not run there.

### 24.4 What the rings still take

hub2 view sweep, one revolution, kB a frame:

| | Performance | Balanced | Quality |
| --- | ---: | ---: | ---: |
| Everything | 780 | 781 | 813 |
| Volume vertices (models that animate) | 113 | 113 | 0 |
| Volume index lists (volumes cast from entity surfaces) | 162 | 162 | 0 |
| Vertex streams that are not resident | 177 | 178 | 427 |
| Index lists | 277 | 277 | 320 |
| ... of surfaces whose vertices are resident | 222 | 223 | 226 |
| ... of which the surface's own list | 122 | 122 | 122 |

Leads, in the order the numbers suggest:

- **A surface's own index list could ride on its vertex block as a prelight
  volume's does**: the surface owns the block and the list alike. That is the
  last row, more than half of the index bytes of resident surfaces. Light
  interactions draw subsets of their own over the same block and would stay.
- **The index lists of static volumes cast from entity surfaces** (a static
  model under a light that never moved keeps its volume) repeat every frame
  and are still copied: a third to a half of that row in play, all of it
  while the world stands still. They need an identity of their own, for
  instance an index cache block given to a volume once it has lasted.
- **At Quality 0.4 MB a frame of vertex streams are not resident**, as section
  23 noted; still not looked into.

[Section 25](#25-a-surfaces-own-index-list-on-vulkan-fps-08-26-november-2026) takes up the first of these.

## 25. A surface's own index list on Vulkan (FPS-08), 26 November 2026

Section 24.4's first lead, taken up with section 24's method and machine.
Vulkan copied every index list into the frame's index ring every frame, the
lists of surfaces whose vertices are resident included: 223 kB a frame over a
revolution of the hub2 view sweep at every preset, 122 kB of it the list a
surface draws itself with. Section 24 priced a megabyte copied into the rings
at 0.4 to 0.9 ms.

### 25.1 What changed

A model surface's own index list shares the life of its vertex block exactly
as a prelight volume's does (24.2): the surface owns the block (the block
names the surface's `ambientCache` field as its owner) and the list alike, and
frees the block when it is freed. So once a surface's vertex stream is
resident, the list it draws itself with is kept in the same buffer under that
block's key (`VK_StaticGeo_SurfaceIndexOffset`), with the list's address and
length checked at every draw.

- *Only beside a resident vertex stream.* That one condition leaves out
  everything that should be left out: 2D surfaces, whose blocks are recycled
  inside a frame; surfaces the compute pass may skin; and whatever is rebuilt
  every tic, which never stays long enough to become resident.
- *Only for the surface that owns the block.* A light interaction draws the
  same block with an index subset of its own, a new one for each light; it is
  refused, and so is a copy of the surface made for a frame. When an
  interaction lies wholly inside its light and points at the surface's own
  list, the per-frame memo already serves it from the surface's copy.
- *What keeps the list true.* No code was found that changes a kept surface's
  index list alone. What rebuilds a kept surface's geometry in place
  (overlays, beams, a re-posed skinned mesh and its reversed back side) frees
  its vertex caches first, as OpenGL's buffer objects need it to, and the
  block's new serial starts the list again.
- The three places that bound an uploaded surface's index list straight from
  the ring (`VK_Exec_BindTriGeometry`, the planned world-ambient draws and the
  planned 2D draws) decode the offset like the others. Two binds remain on the
  ring: the raw shadow batch and the special-effects quad, which bind what
  they have just put there.

`r_vkStaticSurfaceIndexes 0` copies every surface's list as before.
`rendererVulkanMemoryInfo` prints the list bytes drawn from resident copies.

### 25.2 Result

| hub2 view sweep, one revolution, kB a frame | Copied | Resident |
| --- | ---: | ---: |
| Balanced: into the frame rings, everything | 789 | 671 |
| Balanced: index lists into the ring | 287 | 167 |
| Quality: into the frame rings, everything | 810 | 691 |
| Quality: index lists into the ring | 317 | 197 |
| Index lists drawn from resident copies, either preset | 0 | 122 |

At a static hub2 view the rings take 285 kB a frame at Quality where they
took 470, and 543 at Balanced where they took 678. In the combat wave at
Quality 407 kB of index lists a frame are drawn from resident copies, and at
the player start of four other maps 29 (`game/airdefense2`), 38
(`game/storage2`), 90 (`game/medlabs`) and 108 kB (`game/mcc_1`).

**Time.** Not resolved. At the static view at Quality, phases of 900 frames
alternating in one launch, the two pairs that ran undisturbed were each 0.035
ms a frame lower with the lists resident (4.10 against 4.13 and 4.24 against
4.27), which is two steps of that clock at this phase length. Other sessions
then loaded the machine until the client drew 17 frames a second, and the
rest of that launch and the Balanced one are void. A later launch, read by
the thread's cycle count instead (exact where the accounted time moves in
steps), did not resolve it on the busy machine either: 6.16 against 6.18 ms,
with phases of either kind moving by 0.7 ms. Section 24's price for a
megabyte puts the 0.12 MB of the sweep at 0.05 to 0.11 ms a frame.

**Exactness.** With `r_vkStaticGeometry 2`, which compares every resident
stream with its source at every draw: 329,735 draws of resident streams,
none different, in hub2 at Balanced and Quality, the combat wave, the player
start of four other maps and a second map loaded in the same launch, where
every block of the first map is freed and its headers come back with new
serials. Pictures of a frozen world are identical in every pixel with the
lists resident and copied, at Quality and at Balanced.
`renderer_vulkan_static_geometry` and `renderer_vulkan_gui_upload` run the
real functions: the delay, the owner, a light interaction's triangles (with a
subset and with the surface's own list), a frame's copy, a surface without a
list, another list under the same block, a recycled header, both switches,
the comparison mode, the gate on the vertex stream and the 2D case; all
34 deliberate breakages of sections 24 and 25 fail one of the two.

**Not covered.** As in section 24: the render thread modes were not run, the
buffer's eviction under pressure was exercised only by the test, and nothing
was run on Linux beyond the two tests and GCC's and Clang's syntax checks.

### 25.3 What the rings still take

hub2 view sweep, one revolution, kB a frame:

| | Balanced | Quality |
| --- | ---: | ---: |
| Everything | 671 | 691 |
| Volume vertices (models that animate) | 113 | 0 |
| Volume index lists (volumes cast from entity surfaces) | 162 | 0 |
| Vertex streams that are not resident | 177 | 428 |
| Index lists | 167 | 197 |
| ... of light interactions over a resident surface | 107 | 102 |

The two index rows that remain have one thing in common: a light
interaction's index subset and the index list of a volume cast from an
entity's surface both belong to an interaction, not to a surface, and no
vertex cache block shares their life. A static interaction keeps both for as
long as neither its light nor its entity changes. Giving such a list an index
cache block of its own once the interaction has lasted would let both become
resident; that is a change to the front end, for Vulkan only. The 0.4 MB of
vertex streams that are not resident at Quality is still not looked into.
[Section 26](#26-the-vertex-streams-quality-copies-every-frame-fps-08-26-november-2026) looks into it.

## 26. The vertex streams Quality copies every frame (FPS-08), 26 November 2026

Section 25.3's last line, looked into with section 24's method and machine.
It ends in a finding and one counter; nothing in what is drawn changes.

### 26.1 What they are

Models that are built anew every frame: skinned meshes, almost all of it.

| hub2 view sweep, one revolution, a frame | Balanced | Quality | Quality, `r_shadowMapConservativeCasters 0` |
| --- | ---: | ---: | ---: |
| Vertex streams copied into the ring, kB | 183 | 427 | 318 |
| ... of models generated anew each frame, kB | 156 | 401 | 292 |
| Streams of such models | 3.2 | 8.4 | 7.5 |

What is left at Quality is 24 kB of frame-temporary geometry (deforms and
effects), up to 18 kB of streams still inside the 150 ms before they become
resident, 1.5 kB of 2D and under 1 kB of small rigid surfaces rebuilt each
frame.

A counter in the upload, taken out again afterwards, sorted every stream that
went to the ring by the reason the resident cache gave for refusing it:

- *The cache is right to refuse them.* Every one of these streams sat in a
  block whose header had been seen with another serial. A skinned mesh frees
  its vertex caches and takes new ones each time it is posed
  (`idMD5Mesh::UpdateSurface`), so no block of it lives the 150 ms a resident
  copy asks for, and none should.
- *None is copied twice.* Of 11,167 such streams in the Quality window, none
  had been copied earlier in its frame: the per-frame memo holds between the
  shadow-map passes and the view.
- *Most of them really move.* A hash of each stream against the same
  surface's previous one: 83% of the bytes at Quality differed (88% at
  Balanced). The other 17%, 70 kB a frame, are meshes posed again into the
  pose they already had.
- *Why Quality has more.* A shadow map draws the caster itself, where a
  stencil shadow draws a volume built from it. A skinned mesh whose shadow is
  in view while the mesh is not reaches the card as a volume at Balanced (the
  113 kB of volume vertices in 25.3, 32 bytes a vertex) and as the mesh's
  whole vertex stream at Quality (64 bytes a vertex). On top of that,
  `r_shadowMapConservativeCasters` (on by default) submits casters whose own
  interaction is not visible: 109 kB a frame of the 427, and a larger share
  of the meshes that did not move (about 30% of those bytes were unchanged).

In the combat wave at Quality, three windows at different moments of the
fight: 1,103 of 2,024 kB a frame, 738 of 1,627 and 541 of 783 belonged to
generated models. The rest was not broken down there.

### 26.2 What was decided

Nothing is wasted in the way the earlier sections found waste: this is
geometry that changes, copied once. By section 24's price for a megabyte it
costs 0.16 to 0.36 ms a frame at Quality in this sweep and 0.06 to 0.14 at
Balanced. Three ways to make it smaller were weighed and none was taken:

- *Position-only caster streams.* A mesh that only shadow maps draw needs its
  positions, 12 bytes of the 64 (and texture coordinates where its material
  is perforated). By the difference between the presets about 245 kB a frame
  are such meshes, so the bound is about 200 kB, 0.08 to 0.18 ms. It needs a
  second vertex layout in the caster pipelines and the knowledge, at the
  first upload, that the view will not draw the mesh later in the frame.
- *The conservative caster rule.* 109 kB a frame here, with the skinning and
  the shadow-map draws of those meshes. It is a rule about which shadows are
  right, not about uploads, and was left as it is; the figure is what it
  costs in this view.
- *Meshes posed into the same pose.* 70 kB a frame at Quality. Skipping them
  means the front end knowing a pose has not changed before it skins, which
  would save the skinning as well; the entities concerned were not
  identified.

Skinning on the graphics card (`r_gpuSkinning`) is what would take the whole
row away, and has prerequisites of its own.

### 26.3 The counter that stays

With `r_vkResourceProfile 1`, `rendererVulkanMemoryInfo` prints
`deformedVertexBytes` beside `vertexStreamBytes`: of the vertex streams copied
into the ring, those of models generated anew each frame, the subsets a light
interaction draws over one included. It is the "generated" row above, so the
split can be read on any map without the temporary counter.
`renderer_vulkan_gui_upload` runs the real upload for it (a generated model,
a light's subset over one, a rigid surface, a resident stream); with three
more deliberate breakages, all 37 of sections 24 to 26 fail one of the two
tests. GCC's and Clang's syntax checks and both tests pass on Linux.

**Not covered.** The classification is one view sweep in one map; the combat
wave has only the counter's two numbers. The 17% and the 245 kB are read from
one launch each, and the second is a difference between two presets, not a
count of caster-only meshes.

## 27. An interaction's index lists on Vulkan (FPS-08), 26 November 2026

Section 25.3's lead, taken up with section 24's method and machine. Two kinds
of index list belong to a light interaction, not to a surface: the part of a
surface a light reaches (its light triangles), and a stencil volume cast from
an entity's surface, which borrows that surface's vertex block. Vulkan copied
both into the frame's index ring every frame, about 105 kB a frame of light
triangles over resident surfaces in the hub2 view sweep at either preset.

### 27.1 What changed

Such a list has no identity the executor can trust. It lives on the heap, and
when its interaction is rebuilt the same address can come back with the same
length and other triangles. Sections 24 and 25 got an identity from the
vertex block a list shares its life with; these lists share none.

The front end has always had a place for one: a surface's `indexCache`, a
vertex cache block for its index list, filled only where `r_useIndexBuffers`
says a buffer object draws faster, which is off by default and means nothing
to Vulkan, whose vertex cache is plain memory. So in the Vulkan module a
surface interaction that has lasted is given such blocks for its own lists
(`R_InteractionIndexBlockDue`), and the executor keeps a resident copy under
the block exactly as it does for a vertex stream
(`VK_StaticGeo_InteractionIndexOffset`): the block's serial is the list's
identity, and the block is freed with the surface that holds the list.

- *Lasting.* A surface interaction is stamped when it is first linked into a
  view and is due its blocks 150 ms later. One that is rebuilt every tic (a
  moving light, an animated model) has its surfaces freed, the stamp with
  them, before that, so nothing is allocated and freed again for it each
  frame. The time is read once a frame, so every view of a frame answers
  alike. With the executor's own 150 ms a list is resident about 0.3 s after
  its interaction is first drawn.
- *Only lists nothing else covers.* A volume with projected vertices owns its
  vertex block and its list rides on that (24.2). A light that reaches the
  whole surface draws the surface's own list (25.1). A packed surface's light
  triangles are a frame's copy with a frame's block. None of the three is
  given a block.
- *Only while it would be used.* No blocks while a frame snapshot for the
  render thread would copy them (its copies are not served), with
  `r_vkStaticGeometry 0`, or when the device refused the resident buffer.
- *Only the surface that owns the block*, and only for the whole block: a
  frame's copy of the surface is refused, as in 25.1. The lookup comes after
  the per-frame memo, after the surface's own (25.1) in the upload and after
  the volume's own (24.2) in the shadow bind.
- The block holds a copy of the list. `r_vkStaticGeometry 2` therefore
  compares the resident copy with the block and the block with the list
  drawn from, at every draw.

`r_vkStaticInteractionIndexes 0` copies these lists as before and gives no
further list a block; blocks already given stay until their interactions go.
`rendererVulkanMemoryInfo` prints the bytes drawn from resident copies.

### 27.2 Result

| hub2 view sweep, one revolution, kB a frame | Copied | Resident |
| --- | ---: | ---: |
| Balanced: into the frame rings, everything | 656 | 535 |
| Balanced: surfaces' index lists into the ring | 154 | 56 |
| Balanced: volumes' index lists into the ring | 163 | 138 |
| Quality: into the frame rings, everything | 687 | 589 |
| Quality: index lists into the ring | 194 | 96 |
| Interactions' lists drawn from resident copies, Balanced | 0 | 124 |
| ... at Quality | 0 | 100 |

Of the volumes' lists only 25 kB a frame become resident while the world
plays: the rest belong to models that animate. With the world frozen all of them do,
and the rings take 186 kB a frame at Balanced where they took 556, and 180
at Quality where they took 282.

Elsewhere, interactions' lists drawn from resident copies, kB a frame: 171
to 181 in the combat wave at Quality, and at the player start of four other
maps 82 (`game/airdefense2`), 0 (`game/storage2`), 54 (`game/medlabs`) and
400 (`game/mcc_1`).

**Memory.** After one revolution of the sweep at Balanced 521 blocks hold
0.26 MB of lists a second time in main memory, and the resident buffer holds
3.10 MB where it held 2.83, of 96.

**Time.** Not measured. Other sessions' builds held the machine at full load
for most of this work, and sections 24 and 25 showed that an effect of this
size does not come out of that. Section 24's price for a megabyte puts the
0.10 to 0.12 MB of the sweep at 0.04 to 0.11 ms a frame. Against it stand one
touch of each block's place in the vertex cache's list a frame and a lookup
in the resident table where a copy was made; neither was priced.

**Exactness.** With `r_vkStaticGeometry 2`: 285,610 draws of resident
streams, none different, in hub2 at Balanced and Quality, the combat wave,
the player start of four other maps and a second map loaded in the same
launch. Pictures of a frozen world are identical in every pixel with the
lists resident, copied and resident again, at Quality and at Balanced.
`renderer_vulkan_static_geometry` runs the real lookup and the front end's
real rule: the delay on both sides, the owner, a frame's copy, part of a
block, a block that is not an index block, a recycled header, a volume cast
from a surface, the switches, both comparisons, the clock read once a frame,
an interaction rebuilt every tic, the render thread and a refused buffer;
`renderer_vulkan_gui_upload` runs the real upload for the order of the three
answers. All 62 deliberate breakages of sections 24 to 27 fail one of the
two. GCC's and Clang's syntax checks of the front end in the OpenGL, OpenGL
ES and Vulkan modules pass on Linux, with both tests, and a hidden OpenGL
session in hub2 ran as before.

**Not covered.** The render thread modes were not run: the rule stands down
there by reading, and by the test. The lists' blocks are never purged while
their interactions live (the vertex cache purges nothing), so a level in
which very many static interactions are each drawn once keeps them all; hub2
is the only total that was read. Nothing was run on Linux beyond the tests
and the syntax checks.

### 27.3 What the rings still take

hub2 view sweep, one revolution, kB a frame:

| | Balanced | Quality |
| --- | ---: | ---: |
| Everything | 535 | 589 |
| Volume vertices (models that animate) | 113 | 0 |
| Volume index lists (models that animate) | 138 | 0 |
| Vertex streams (models that animate, section 26) | 177 | 428 |
| Index lists | 56 | 96 |

What is left is geometry that is built anew every frame or every tic, with
the lists that go with it: the meshes of section 26, their shadow volumes at
Balanced, and the light triangles of interactions that are rebuilt. Nothing
static of any size is copied in this view any more. The ways further down
are section 26.2's, and skinning on the graphics card.

## 28. A hardening round: what gives way, and one saving (FPS-08), 28 November 2026

Sections 22 to 27 looked for time. This round looked for what gives way: a
table that fills, an allocation the device refuses, a restart in the middle
of a capture, a file that is not what its header says. Four reads covered the
Vulkan device and frame code, the Vulkan executors, the OpenGL back end, and
the shared front end with its loaders. Each finding was checked against the
code before anything was changed, and several were dropped there. Most of
what follows cannot be reached with stock assets on this machine, so
[28.5](#285-what-was-exercised) says which fixes ran and which were only read.

### 28.1 Vulkan

- **Pipeline sets that stayed full.** The executor keeps one set of pipelines
  per kind of pass, keyed on the render target's formats and sample count, and
  nothing evicts. Section 22 gave the stage set a way out
  (`VK_Exec_PipelineSetFull`: retire every pipeline at the next frame). The
  special set (interactions, shadows, fog, volumetrics; 96 entries), the post
  set (every post-process and scene-effect pass; 128) and the temporal-resolve
  and scene-scale sets (8 each) did not ask for it. A full special set dropped
  every light for the rest of the session, and each getter still built a
  pipeline for every draw before finding no room for it. They ask now, and the
  special getters ask before building. hub2 at Quality holds 12 special and
  12 post pipelines; a new sample count adds 5 and 4, so the limits are a long
  session of settings changes away, not a frame. `r_vkPipelineSetTestLimit`
  makes the special and post sets full at a chosen count, for testing.
- **Strict pipeline lookups ignored alpha to coverage.** The cache keys on it;
  the strict lookup the shared whole-view paths use took whichever entry came
  first.
- **Upload memos across front-end frames.** The per-frame memo of what was
  uploaded is keyed by vertex cache headers and index pointers, which the
  next front-end frame recycles. Two cases were already handled (2D views
  bypass it, a tiled readback clears it). A recording that stays open across
  front-end frames for any other reason now clears it too
  (`VK_GuiExecutor_FrontEndFrame`, on every set-buffer command).
  `rendererVulkanMemoryInfo` counts it: 3 times in a hub2 launch.
- **Index lists larger than the frame ring** (2,097,152 indexes) were refused
  before their resident copy was asked for, without a word. The test is gone;
  the ring's own allocator refuses and reports what it cannot hold.
- **The world-depth clear** of the portal-sky mask is clamped to the render
  area, as the view clear beside it already was.
- **A depth atlas the device cannot allocate** was asked for again by every
  view of every frame, with a warning each time. The failed size is
  remembered for the video generation, and half of it is tried: 16384, 8192,
  4096, 2048, then stencil volumes.
- **The sampler cache** held 160 samplers and, when full, answered every new
  combination with the first sampler made, whatever its filter and address
  mode. Each LOD-bias step of dynamic resolution, each anisotropy and filter
  mode adds one per address mode in use. It holds 1,024 now and answers with
  the closest match (address mode, then filter) when full.
- **A window with no extent** during start-up's resized swapchain or a mode
  change counted as a failure, though the device keeps its old swapchain and
  the frame loop already waits for a size.
- **The volumetric targets were named through `va()`**, whose ring of buffers
  is not thread safe, on a path the render thread can run.
- **A fog light material with no stage** was read through stage 0 (below).

### 28.2 OpenGL

- **Capture buffers survived a device restart.** The save preview and the
  video capture ring hold pixel-pack buffer names and fences; only the full
  shutdown released them. After `vid_restart` their names belonged to the new
  context's objects (a vertex buffer, usually): the next captured frame was
  read into it, a size change reallocated it, and stopping the recording
  deleted it. The restart path releases them while the old context is
  current.
- **A scratch image that got fewer samples than it asked for** never equalled
  the next request, so both images of a target were reallocated, with two
  warnings, on every call. Issue #257 fixed one caller; the image now
  remembers the sample count it was asked for (`scratchRequestedSamples`),
  which covers a device limit below the setting as well.
- **The exposure pyramid stopped at twelve levels.** Above 4096 pixels the
  last level is two texels wide, and reading texel 0 metered the left half of
  the screen (a quarter at 8K). Sixteen levels, as Vulkan has.
- **The colour-mapping program had no failure latch**: a program that would
  not build was built again, with its warning, at every swap while gamma or
  brightness was off neutral.

### 28.3 Loaders and the front end

- **MD3.** The shader record is 68 bytes in the file. The loader kept a
  material pointer in its last field, 8 bytes on a 64-bit build, so it walked
  the table 72 bytes at a time and wrote each pointer over the 4 bytes after
  its record: the first index of the first triangle, in the usual layout,
  after the consistency check had run. The record is the file's again and the
  model keeps its materials. The model also has a constructor (a failed load
  left `md3` as heap garbage), every failed load leaves the default model, a
  reload frees the previous copy, and the frame numbers, which are entity
  shader parms other entity types use for other things, stay inside the
  surface's frames.
- **A `.proc` that failed to load was retained.** The world took its file's
  timestamp before the header was read. A wrong id or version, or an error
  part of the way through, left that timestamp on a half-built world, and the
  same map command again took the "retaining existing map" branch. The
  timestamp is set when the whole file has parsed.
- **Prelight shadow indexes** were not checked against their vertices, where
  the model surfaces and the generated cache's reader both check. **Portals
  between areas with no node tree** were given a single empty area the
  portals did not fit.
- **ASE**: a `*MATERIAL_REF` outside the material list, and a file with no
  list at all, indexed past it. **LightWave, ASE and Maya**: a converter that
  gave up after adding its surfaces was ignored, and the surface without
  geometry dropped the whole map load; the load fails and the model defaults.
- **MD5**: a joint could name itself or a later joint as its parent, whose
  matrix was unset stack memory.
- **Fog lights**: a `fogLight` material with no stage block has no stage 0
  (the stage array is not allocated). The portal flood and both renderers'
  fog passes read it; one shared domain already checked.
- **Stack buffers sized by a mesh.** 22 temporary buffers sized by a vertex
  or index count (shadow caches, turbo shadows, deforms, overlays, MD5
  weights, tangent tables, a packed-mesh index batch) use
  `OPENQ4_ALLOC16_SCRATCH`: the stack below 256 KB, the heap above. The
  materialised packed-mesh copies in the deforms, overlays and decals were
  left as they are: they are read after the block that declares them ends,
  which a scoped heap buffer would not survive.
- **A view entity of another view** was handed to the model outside a view
  (traces and decals at tic time). Only animation LOD reads it, and that is
  off by default.

### 28.4 OpenGL sends soft-particle settings once

Section 22 left this: the soft-particle stage bound its program and uploaded
nine uniforms for every stage, six of them the same for the whole view. The
uniform value record that material programs share
(`r_glslSkipRedundantUniforms`) already skips a write of a value the program
holds; the built-in stage did not use it. It does now, with no other change.

| Combat scene on `game/airdefense2`, Quality, 600 frames each | Uniform writes a frame |
| --- | ---: |
| `r_glslSkipRedundantUniforms 0` | 461 |
| `r_glslSkipRedundantUniforms 1` | 13 |

Frozen-time pictures with the record on, off and on again are identical, and
differ from a picture with soft particles off. The time was not measured: at
this size it is below what the shared machine resolves.

### 28.5 What was exercised

- **Full pipeline sets.** With `r_vkPipelineSetTestLimit 14` in hub2 at
  Quality, a change of sample count filled the special and post sets: one
  retirement was logged, and the pictures before, after and with the limit
  lifted are identical.
- **Restart during a capture.** `vid_restart` in the middle of `recordVideo`
  with gamma at 1.3, on both renderers: the video is saved (220 frames), and
  the pictures before and after the restart are identical with and without
  the gamma pass.
- **MD3.** A two-shader, two-frame file written in the file's layout, the
  same with no shader, a truncated one and a missing one, spawned in hub2 and
  reloaded on both renderers: drawn, with the out-of-range frame held to the
  last frame and the bad files as placeholder boxes.
- **Map loading.** hub2 parsed from source with an empty cache directory and
  loaded a second time ("retaining existing map"); eight more stock maps
  across both renderers, with no renderer warning.
- **Old against new.** Three views in hub2 at Quality and Balanced on both
  renderers against the build from before the round. One Vulkan view is
  identical; the others differ by what two launches of the old build differ
  by (animated lights; up to 6 levels on Vulkan, up to 72 on OpenGL, in the
  same 0.06 to 1.7% of pixels).
- **Check modes.** `r_vkStaticGeometry 2` over a view sweep at Balanced and
  Quality: no difference. `r_glStateQueries 2`: no mismatch.
- **Tests.** `tools/tests/renderer_hardening_contract.py` holds every fix,
  and runs the exposure pyramid and the atlas fallback as arithmetic. Three
  harnesses that compile renderer code against stand-ins gained the new
  members, and the screen-change one a zero-extent case.

Read and fixed, not triggered: the atlas fallback (needs an allocation to
fail), the full sampler cache, the zero-extent start, the scratch image
sample clamp (needs a device limit below the setting), the exposure pyramid
above 4096 pixels (arithmetic only), the colour-mapping latch, the stale
upload memo's picture (the counter shows the condition occurs), and every
malformed-file path except MD3's.

### 28.6 Leads, not changed

None is measured.

- **Shadow map caches were wiped when a second render world drew**, on both
  renderers. Done the same day: [28.7](#287-the-shadow-caches-keep-each-worlds-maps).
- **Vulkan binds a vertex and an index buffer for every indexed draw.**
  Resident streams share one buffer and could be bound once, with the offsets
  in the draw.
- **Vulkan rebuilds the light's shadow uniform block for every space**: a
  512-byte block, the filter settings, four normal offsets and about fifteen
  cvar reads, where only five rows depend on the space.
- **Vulkan's ambient stage walk** binds its pipeline and descriptor set for
  every stage; the depth fill beside it skips a bind of the same value.
- **Gamma and brightness off neutral cost a full-window copy and a pass every
  frame** on both renderers (OpenGL copies into an RGBA16F image, and the CRT
  filter copies again). Brightness alone needs no copy.
- **OpenGL's copies attach and detach a scratch framebuffer** on every copy,
  3 to 13 times a frame.
- **`R_BindARBProgram` scans the program table** (up to 200 records of 440
  bytes) on every bind; a user program's identifier is its index.
- **The portal fog test evaluates the fog light's registers on every portal
  visit**, and deformed surfaces upload their index list every frame though
  the source's is cached.
- Robustness, left: three mid-frame readback paths that only warn when the
  recording cannot resume; a windowless VR frame with no stand-in target; the
  render graph retrying a refused allocation every frame; and the
  function-lifetime stack buffers of 28.3.

### 28.7 The shadow caches keep each world's maps

A cached shadow map is keyed by its light's index, and a light index means
something inside one render world only. Both back ends remembered a single
world (pointer, map CRC, map name) and emptied the whole cache when a view of
any other world prepared. That is right for a map change. With two worlds in
one frame (a GUI's model window, which is an `idRenderWindow` with a world of
its own, or the level editor's preview beside the game) each view emptied the
other's maps: every frame began with nothing cached, and a view drew again
only what its update budget allowed. It was read as a cost; reproduced, it
also takes shadows away, because the lights past the budget have no map that
frame.

`ShadowMapCacheWorlds.h` remembers up to sixteen worlds and their identities.
A view empties only what its own world can no longer vouch for: another map
in the same world object, or a world not seen before (a freed world's address
is reused). Vulkan's entries and light history already carried their world;
OpenGL's did not, so its entries, its history and every lookup by light index
now do (`g_shadowMapCacheRenderWorld` is the world of the view in progress).

hub2 at Quality, with GUI panels spawned in view whose GUI holds a model
window (`rr_w3_abc.cfg`), old build against new:

| | Before | After |
| --- | --- | --- |
| Vulkan, the game's view: cached maps used | 0 | 11 (1 projected, 10 point) |
| Vulkan, the game's view: point maps drawn again each frame | 7 (42 cube faces) | 0 |
| Vulkan, the GUI's view: its one map | drawn every frame | cached |
| OpenGL, shadow passes timed over 61 frames: map renders / reuses | 26 / 0 | 12 / 47 |

With one world nothing changes: 15 of 15 maps come from the cache on both
renderers before and after, a map change in the middle of a session still
starts the new map from nothing, and the three hub2 views match the earlier
build within launch noise. `tools/tests/renderer_shadow_cache_worlds.py`
compiles the table and runs its cases (a known world, a map change in the
same world object, a new world, the least recently used world giving up its
slot, a wrapped frame counter) and holds both back ends to it.

Who meets this: any model preview drawn while the game's world is drawn too.
The stock interface's player model window is one, shown over a running
match; the retained interface draws its model previews through the same
class (`idRenderWindow`, into a target of its own), so a preview open during
a match is the same case; so is the level editor's preview.

The figures above were taken with the model windows on world surfaces, which
is how a second world could be put on screen from a console script. That
arrangement turned out to be a defect of its own (28.8) and is refused now,
so the scene no longer reproduces the two-world case; the table's cases and
the back ends' use of it are held by the test.

### 28.8 A model window in a GUI on a world surface

Seen while testing 28.7: with the same commands, Vulkan drew such a GUI over
the whole view in one launch and left it out in another, and the game's view
lost its lighting in some; OpenGL drew the panel but never the model.

A model window asks for its scene from `idRenderWindow::Draw`. For a GUI
shown full screen that is ordinary 2D time. For a GUI on a world surface it
is the middle of `R_RenderGuiSurf`, inside the front end of the view that
shows the GUI, and `idRenderWorldLocal::RenderScene` was never made for that:
it flushed the GUI's quads drawn so far as a full-screen 2D view, rendered
the model's world into a rectangle of the screen underneath the view being
built, and replaced `tr.primaryWorld` and `tr.primaryView`, which the back
ends read to find the main scene (its render target, its post chain). What
the frame then showed depended on what the back end did with a primary view
that was a GUI's. The code is the original engine's; only full-screen GUIs
ever held a model window in the stock game.

Such a scene is refused now (`tr.guiRecursionLevel > 0`, and not an
independent view), with one warning; the rest of the GUI draws on its
surface. Three Vulkan launches and one OpenGL launch of the single-panel
scene now show the same picture (the panel with the GUI's background, the
game's view lit), the game's view keeps its 15 cached shadow maps, and the
four-panel scene that came out dark on Vulkan is lit on both renderers.
Drawing the model there would need the scene rendered to a target first, as
the retained interface does for its previews; nothing stock needs it.

## 29. Applying a preset and restarting the renderer (FPS-07), 28 November 2026

The question was the black screen after the system check's Apply (the screen
that recommends a preset before the main menu when the preset system
changes), and how long a renderer restart takes in general. Measured with a
hidden 1280x720 window at the main menu on the reference laptop (RTX 4060),
warm caches, millisecond console timestamps: the time from the command to the
main menu's first frame. Nothing is presented in between.

### 29.1 The system check restarted everything, whatever had changed

Apply queued `vid_restart` and `s_restart` for any change. A full video
restart closes the window and the device, opens them again, loads every image
and font again and rebuilds every menu document; the sound restart reloads
the samples. A first launch applies its detected preset through
`Common_StartupPresetRestartCommands`, which restarts the renderer only for a
pending renderer module selection or a window that carries the samples itself
(OpenGL ES, or desktop OpenGL with `r_glWindowMultisample`), and the sound
device only for the speaker layout or EFX. Everything else in a preset
reaches the running devices, as the Settings page applies it
([settings live apply](ui/settings-live-apply.md)). The check now asks the
same rule, with the values from before the apply.

| Apply on the check, Low to Enhanced (33 settings) | Before | After |
| --- | ---: | ---: |
| Vulkan: answer to the main menu's first frame | 3,943 ms | 91 ms |
| OpenGL | 3,206 ms | 181 ms |

After the change nothing restarts. The log names what followed in the
background on Vulkan: 2 materials re-parsed for the high-quality hint, and 34
textures reloaded over 19 frames in 400 ms (at most 24 ms in one frame) while
the menu was already up. `performancePresetCheck status` afterwards reports
no setting left to change. Where a restart is needed, the screen is given two
frames to show that it is working before the window goes away.

### 29.2 What a restart is made of

A plain `vid_restart` at the main menu, Vulkan, 2,723 ms to the first frame:

| Stage | ms |
| --- | ---: |
| Shutting the device down | 174 |
| Device and swapchain | 434 |
| Images and the console font | 525 |
| The retained interface's first frame | 1,551 |
| The frame itself | about 60 |

The last-but-one row was not the fonts the log seemed to name. A CPU sample
of eight restarts in a row put 22% of the main thread in the JSON reader and
writer, another 5% in the lexical scans that guard them and 14% in the heap.
`RefreshResources` saves every loaded document's state, shuts every document
down, loads each again and restores it, all before anything draws, and ten
menu documents are loaded at the main menu though one is on screen. A new log
line gives the phases:

```
Retained UI resource refresh phases: save=17 shutdown=46 load=1257 restore=231 total=1551 msec, 10 documents, 35218 KB of snapshots
```

- **Load, 1,257 ms.** Each document was parsed again from its source text,
  3.5 MB of it on average. The runtime being shut down already holds the
  parsed model, and models are shared: the refresh keeps it
  (`Runtime::CopyLoadedDocument`) and loads the document from it. A language
  change still parses the source.
- **Restore, 231 ms.** A snapshot carries its document's whole source as its
  identity, so that a saved game can tell which revision it names. Restoring
  decoded that copy and compared it with the source for every document. A
  snapshot the same document wrote begins with the document's own encoded
  identity byte for byte; compared as bytes it needs no decoding, and only
  what follows is parsed. Any other snapshot is read in full, as before.

| `vid_restart` at the main menu, to the first frame | Before | After |
| --- | ---: | ---: |
| Vulkan | 2,674 to 2,723 ms | 1,644 to 1,739 ms |
| OpenGL | 2,545 to 2,568 ms | 1,624 to 1,641 ms |
| of it the interface's refresh | 1,513 to 1,551 ms | 316 to 358 ms |
| load | 1,208 to 1,257 ms | 185 to 199 ms |
| restore | 231 to 239 ms | 65 to 81 ms |

At 2560x1440 the restart took 2,979 ms on Vulkan and 2,595 ms on OpenGL
before; that size was not measured again. In a map with the HUD up there are
19 documents and 53 MB of snapshots, and the refresh takes 549 ms on OpenGL
after the change (1,098 ms in one Vulkan run on a loaded machine); it was not
measured there before.

### 29.3 Checked

- The native interface tests pass with two new snapshot cases: a second
  `document` member after a recognised identity is refused as the duplicate
  key it is, and the same snapshot with its identity spelled differently
  takes the full parse and restores the same instance. Of 329 native tests,
  324 pass; the five that do not are unrelated to this change (a content
  file another change moved, a test stand-in missing a new setting, two that
  fail without it, and one that timed out under load and passes alone).
- A restart in a map with the HUD shown, on both renderers: the picture
  after it differs from the picture before it in one HUD element (0.3% of
  pixels), and the build from before this change shows the same difference
  in the same place.
- `performance_preset_check.py` holds the check to the first launch's rule.

### 29.4 What a restart still costs, not changed

- **The device and its images, about a second.** Opening the Vulkan device
  takes 0.3 s of it, and loading every image again 0.5 s.
- **The hidden menu documents** are still rebuilt before the first frame
  (0.2 s for ten). They could wait for the frames after it, but their owners
  publish state into them while they are hidden, so that needs the restore
  made on demand for each document.
- **Nothing is shown during a restart.** The last picture could be kept and
  drawn first by the new device.
- Not measured: a slower disk or CPU, a cold cache, 4K, and a restart with
  the stock interface (which has no documents to rebuild).

## 30. Effects: the portal sky, and the particle hot path (FPS-08), 28 November 2026

A second pass over BSE after section 16, asking what an old or low-end PC
still pays for effects. `bse_speeds 1` now prints the time spent, which is
what every number here comes from:

```
bse_time: service 512 usec in 296 effects with 221 spawned, draw 2957 usec in 70 models with 26598 particles
```

One line per game tic: the tic's own servicing plus every view drawn since
the last line. "Particles" are the ones written into effect models, so one
drawn in two views counts twice.

Two scenes on `game/airdefense1` (Quality, 1280x720, hidden window, 60 Hz
tic): the combat wave of section 15, and a stress scene of 48 looping stock
effects in a grid (barrel fire, spot fire, spark showers, light beams, big
teleports, vehicle dust, hub fog, MP impact bursts) that settles at about
29,000 live particles and repeats within 2% from launch to launch. Before and
after are two staged runtimes of the same commit, launched in turn.

### 30.1 Every effect in the map was built for the portal sky

`R_AddEffectSurfaces` runs once per view, and a portal sky is a view. Both of
its effect culls stood down for that view (`R_IsPortalSkyView()` in
`R_CullEffectByArea` and `R_CullEffectByFrustum`, in since May with no reason
recorded). So in a map with a portal sky, every live effect had its particle
geometry built for the sky camera each frame before the main view built its
own. `bse_frameCounters 2`, stress scene, per frame:

| View | Effects alive | Built | Culled before building | Built, then dropped | Submitted |
| --- | ---: | ---: | ---: | ---: | ---: |
| Portal sky, before | 148 | 147 | 0 | 145 | 2 |
| Main view, before | 148 | 54 | 94 | 0 | 52 |
| Portal sky, after | 126 | 11 | 114 | 5 | 6 |
| Main view, after | 126 | 57 | 69 | 4 | 50 |

In the combat wave the sky camera at times faced the battle, and then the
playfield's effects were not just built but submitted: 170 effects and 470
surfaces drawn into the sky view behind the sky room's walls. After: 13
effects and 26 surfaces.

The sky view now culls like any other (`bse_cullPortalSky`, default 1). The
frustum test is the one that view already applied after building; the area
test asks whether the effect's areas are among the ones the sky camera sees.
Effects that live in the sky room pass both.

**The area test needed a cache to pay.** An effect whose origin area is out
of sight falls back to `BoundsInAreas`, a walk of the area tree with its
bounds. To a portal sky that is every map effect in front of the camera, and
for a wide ambient effect the walk visits much of the tree: sampled, the sky
cull spent about a third of what it saved there (276 samples in
`BoundsInAreas_r` and `idBounds::PlaneSide`, against 72 before). Each effect
def now keeps the area of its origin until the origin moves, and the areas of
a box 48 units larger than its bounds for as long as the bounds stay inside
that box and within 160 units of it. The cached list can only name more areas
than the exact bounds, so it never culls what the exact test would keep.
Afterwards those two functions take 34 samples, and `PointInArea` falls from 0.8% of the samples to 0.05%. A list that fills its 32
entries is now treated as visible: it may have stopped before reaching the
area in view.

Measured alone, in one launch (`bse_cullPortalSky` 0 and 1 in 24 alternating
windows of 60 frames, `profileFrameWork`, paired medians): the combat wave's
main-thread frame work falls by 0.58 ms of 4.97 on OpenGL (12%) and by
0.35 ms of 5.32 on Vulkan (7%).

### 30.2 The particle hot path

Sampled in the stress scene (main thread, share of running samples):

| Function | Before | After |
| --- | ---: | ---: |
| `sinf` + `cosf` | 16.5% | 0 |
| `idDeclTable::TableLookup` + `rvEnvParms::Evaluate` | 8.6% | inlined |
| `rvSegment::LinkUsedParticle` | 6.3% | 1.8% |
| `lrintf` + `rintf` + `_fdtest` | 3.4% | 0 |
| Running samples in 22 s | 5,800 | 4,054 |

- **One range reduction for a sine and a cosine** (`bse_fastTrig`,
  `src/bse/ParticleMath.h`). A rotated sprite called `sinf` and `cosf`; an
  oriented particle called three of each. The Cephes single-precision kernels
  give both from one reduction. This is the one change that is not
  bit-identical: results are within 2 units in the last place of Visual C++'s
  (70% of pairs identical, no error above 6e-8), which moves a vertex by less
  than a ten-thousandth of a unit. Angles of 8192 radians and up go to the
  library. `bse_fastTrig 0` restores the library calls.
- **Envelopes evaluate in place.** A drawn particle evaluates four to six
  envelopes (tint, fade, size, rotation, and angle and offset when authored).
  Each was a call into another file and a virtual `TableLookup` per
  component. The lookup's arithmetic is now `idDeclTable::TableLookupInline`
  (the virtual one calls it) and the three evaluators are inline, with the
  same operations in the same order.
- **A new particle finds its place from the tail.** A simple segment's list
  is in end-time order, and section 16 appended a particle that ends last
  without walking. But when lifetimes vary, most new particles belong a
  little way in from the tail, behind the few that outlive them, and those
  still walked from the head past every older particle, each a cache miss.
  Particles now carry a back link, and the place is found from the tail. The
  place is the same one: in a list in end-time order the particles ending
  strictly earlier are its leading run. Constant segments rewrite their end
  times as they draw, so they keep the walk from the head. A validation build
  compared the two answers and checked every back link, tail and count after
  each change to a list, through both scenes, without a mismatch.
- **Colour bytes without two library calls.** Visual C++ reaches `lrintf`'s
  conversion through `lrintf` and `rintf`. `RoundToByte` is the instruction
  itself; it gives the same low byte for every float, tested over 44 million
  values including the ones a long cannot hold.
- **Bounds four lanes at a time**, with the comparisons in `AddPoint`'s order,
  so the bounds are the same bits even for a vertex that is not a number.
- **Small ones.** `idDrawVert::Clear` before assigning every member it
  clears; the spawn orientation (two arctangents and a square root) for
  oriented particles only, the only ones that read it; `bse_frameCounters`
  and `g_decals` looked up by name once instead of per skipped particle and
  per decal; no string copy of the effect's name on every play.
  `rvSegment::Sort`, unused, would have broken the list order and is gone.

`tools/tests/native/BSEParticleMathTest.cpp` holds the sine and cosine, the
rounding and the bounds to the library and the scalar code;
`bse_retail_parity.py` pins the list order, the sky cull and the table rule.
`bse_lifecycle_runtime.py` passes (start, stop, restart, delete, save and
restore of a stock effect).

### 30.3 Result

Stress scene, per game tic (medians of the quiet windows of four launches
each, OpenGL; Vulkan the same within noise):

| | Before | After | |
| --- | ---: | ---: | ---: |
| Effect models built | 205 | 70 | |
| Particles written | 55,000 | 27,000 | |
| Drawing effects | 7.2 ms | 3.0 ms | -58% |
| per particle written (10th percentile) | 123 ns | 100 ns | -19% |
| Servicing effects | 1.2 ms | 0.53 ms | -56% |
| Effects, total | 8.4 ms | 3.5 ms | -58% |

Combat wave, per game tic (six 5 s windows of one launch each; the wave is
not repeatable, so these are ranges):

| | Before | After |
| --- | --- | --- |
| Effect models built | 169-311 | 44-109 |
| Particles written | 3,300-3,650 | 1,250-1,720 |
| Drawing effects | 0.74-0.92 ms | 0.21-0.34 ms |
| Servicing effects | 0.28-0.39 ms | 0.24-0.43 ms |

Servicing in the wave does not move: its lists are short, so the insertion
walk was never long there. What is left per particle in the stress scene is
mostly memory: 29,000 particles are 9 MB, read through linked lists.

### 30.4 What a low-end PC still pays for effects

- **CPU.** 0.45 to 0.75 ms a frame in the combat wave on the reference
  laptop, down from 1.0 to 1.3. A CPU a third as fast pays about 2 ms of a
  16.7 ms frame where it paid 3 to 4. The portal-sky saving is the larger part, and it applies to exactly
  the open maps that are heaviest.
- **`bse_scale` is not the lever.** Raven authored 486 segments with a
  `detail` level (422 at 0.5) that are dropped when `bse_scale` is below it,
  and 984 emitters with a count range that it thins. No preset lowers it.
  Measured in the combat wave: 3,170 live particles at 1, 2,840 at 0.45 and
  2,530 at 0.25. A fifth fewer particles for visibly thinner weapon and
  monster effects is not worth changing a preset for; the cvar is archived
  and stays available.
- **GPU.** Section 17 and the low-end preset work stand: on an integrated GPU
  the cost of effects is fill, the soft-particle stage and its depth copy
  (on the Iris Xe at 1080p, 0.5 ms for soft particles alone and 2.5 ms once
  nothing else needs the copy, of a Low frame that is now about 9.5 ms).
  Taken on 29 November: `r_softParticles` defaults to `-1`, on from the
  Performance preset up and off on Minimum, Low Power and Low. In the combat
  wave on the Iris Xe at Low the GPU frame falls from 12.4 to 10.4 ms, nearly
  all of it in the portal-sky view
  ([performance presets](ui/performance-presets.md#soft-particles-follow-the-tier-29-november-2026)).

### 30.5 GPU particles, again

Section 17 put the most GPU evaluation could remove at 46% of the cost of
drawing effects, about 1 to 1.3 ms in the combat wave. Most of that was the
portal-sky building, which is gone. Building particle geometry now takes
0.21 to 0.34 ms a tic there, and GPU evaluation could remove only the share
that belongs to sprites, lines and oriented quads without physics or trails,
not the per-effect work around them: under 0.3 ms on the reference CPU, under
1 ms on one a third as fast. Against that stand a second vertex path per
particle type and blend on OpenGL, Vulkan and OpenGL ES, envelope tables as
textures, spawn uploads, and a classic path that cannot run it. It is not
worth building. The larger remainder is one any CPU path can take: effect
geometry is still copied once more on its way to the frame's buffers
(`memcpy`, 11% of the stress scene's samples).

**Open.** Effect geometry written straight into the frame's buffers. The
second service each effect gets per frame (the game tic's and the
renderer's). Particles sized for the cache (an unlocked particle carries its
effect's 48-byte spawn frame). On the GPU side, the main view's depth copy on
the bottom presets, which heat haze still asked for; section 31 removes it.


## 31. The low tiers on an integrated GPU (FPS-10), 29 November 2026

The record of this work is in
[performance presets](ui/performance-presets.md#two-depth-copies-the-low-tiers-no-longer-make-29-november-2026);
this section keeps what bears on measuring.

### 31.1 What was removed

A stack sample of the calls that copy depth (`cpu_sampler.py` over a hidden
Vulkan client on the Intel Iris Xe at Low, every stack through
`VK_Exec_CopyRender`) named two callers in every frame. One was heat haze's
depth test. The other was the portal-sky mask, a pass section 4 had priced at
+0.05 ms on the reference GPU and that nobody had priced on an integrated one:
there its depth capture is 2.4 ms, two thirds of the sky view. Both are now
automatic (`r_heatHazeDepthReject -1`, `r_vkPortalSkyMask -1`), and the mask
runs only where SSAO reuses its capture, which is also where it saves time on
the reference GPU: 0.3 ms at Ultra and 1.0 ms at Maximum, nothing at Enhanced
and Quality, and a loss of 0.13 to 0.20 ms at Balanced and Performance, which
therefore gain that back.

### 31.2 A capped GPU hides what a change saves

The first A/B of the two changes together, in a hidden window, showed no gain:
the removed passes were gone from the phase timings and the lighting pass had
grown by the same amount.

| Iris Xe, Low, combat wave | GPU frame | Lighting | Sky view | Haze stage |
| --- | ---: | ---: | ---: | ---: |
| Hidden window (60 Hz), before | 10.05 ms | 3.39 ms | 2.67 ms | 2.13 ms |
| Hidden window (60 Hz), now | 10.83 ms | 5.93 ms | 1.44 ms | 0.34 ms |
| Cap lifted, before | 9.91 ms | 3.51 ms | 2.59 ms | 2.05 ms |
| Cap lifted, now | 6.39 ms | 3.58 ms | 0.80 ms | 0.22 ms |

A hidden window never presents faster than 60 Hz (HF-07), and the presets
below Performance cap at 60 or 30 themselves. With time to spare, the
integrated GPU lowers its clock until the frame fills most of the period, so
its phase times measure the cap, not the work. `com_hiddenWindowCap 0` (new)
lets a hidden window follow `com_maxfps`; with `com_maxfps 0` set after the
preset the GPU is the limit and the frame rate reads the result directly: 103
to 161 fps.

This bears on earlier figures. Every hidden-window GPU ladder in this report
ran under the 60 Hz cap. On the reference GPU the windows of sections 12, 13
and 18 to 30 compared like with like inside one launch and their base windows
agreed to 0.2 to 0.7 ms, so their differences stand as measured; they were
not re-measured with the cap lifted, and a discrete GPU also scales its clock.
On the Iris Xe the soft-particle figure of 29 November (12.4 to 10.4 ms) was
taken capped and understates the saving. New pass pricing should lift the cap.

### 31.3 The caps hold on both renderers

At each preset's own cap, in the suite's timed scenes on the Iris Xe at
1920x1080 (hidden window, one launch per scene, warm pass):

| Preset (cap), renderer | Scenes | Frame rate | Work p50 | Work p99 | Frames over the period |
| --- | ---: | ---: | ---: | ---: | ---: |
| Low (60), OpenGL | 7 | 60.0 to 60.0 fps | 3.0 to 7.0 ms | 8.4 to 11.2 ms | 7 of 13,020 |
| Low (60), Vulkan | 7 | 60.0 to 60.0 fps | 5.7 to 7.3 ms | 9.3 to 12.7 ms | 10 of 13,021 |
| Low Power (30), OpenGL | 4 | 30.0 to 30.0 fps | 5.6 to 8.0 ms | 14.6 to 19.5 ms | 3 of 3,719 |
| Low Power (30), Vulkan | 4 | 30.0 to 30.0 fps | 10.2 to 10.9 ms | 16.5 to 19.9 ms | 1 of 3,724 |
| Minimum (30), OpenGL | 4 | 30.0 to 30.0 fps | 5.7 to 8.5 ms | 15.5 to 18.3 ms | 1 of 3,720 |
| Minimum (30), Vulkan | 4 | 30.0 to 30.0 fps | 9.7 to 11.2 ms | 15.7 to 18.8 ms | 0 of 3,723 |

A frame's work is its time less the limiter's wait. OpenGL starts on the
laptop's discrete GPU, so for these runs the Windows per-application graphics
preference of the staged client was set to the power-saving GPU and restored
afterwards; `GL_RENDERER` in each log names the Iris Xe.

**Not measured.** An older integrated GPU (Intel UHD 620 class) and a
decade-old quad-core CPU: neither was available. The Iris Xe's Low frame is
6.4 ms of GPU time at 1080p, so a GPU a third as fast is near the 16.7 ms
period there. Combat frame work on the i7-13700H is 6 to 7 ms at the median;
a CPU a third as fast would not hold 60 fps in the combat wave, which is
FPS-08's game-tic and front-end cost and not a preset's.

**Lead.** At Performance on an integrated GPU the portal-sky view still copies
its depth for the soft particles drawn in it (1.8 ms on the Iris Xe).


## 32. Shadow-map cost at the re-tiered Ultra (FPS-03 closed), 29 November 2026

FPS-03 opened with shadow maps at 33 of the old Ultra's 54 ms in hub2. Its
closure asks for a declared share of the re-tiered Ultra frame in hub2 and
storage2 on both backends, and pictures at the reference poses.

### 32.1 The declared share

**Shadow maps add at most 20% to the Ultra frame over the same lights drawn
with stencil shadows, in hub2 and storage2, on both renderers.** The share is
the toggle `r_useShadowMap 0` in a fullscreen ladder, priced against the base
windows either side of it. It is declared by hand in
[`performance-budgets.json`](performance-budgets.json) (`shadowMapShare`), which
`budgets` carries over when it rewrites the file.

Measured fullscreen at 2560x1440 (build `g31640258`, one ladder per scene and
renderer, 12 s windows):

| Scene, renderer | Ultra frame | Stencil instead of maps | Share | No shadows at all |
| --- | ---: | ---: | ---: | ---: |
| hub2, OpenGL | 6.43 ms | -0.69 ms | 10.7% | -1.35 ms (21.0%) |
| hub2, Vulkan | 7.20 ms | -0.86 ms | 12.0% | -2.05 ms (28.4%) |
| storage2, OpenGL | 7.13 to 8.88 ms | -0.84 ms | 11.7% | -2.23 ms (25.9%) |
| storage2, Vulkan | 8.09 to 9.71 ms | -0.92 ms | 11.4% | -2.07 ms (22.0%) |

storage2's base windows drift with its scripted alarm; each toggle is priced
against its own neighbours. The same toggles in a hidden window with the cap
lifted (section 31.2) read 1.0 to 1.25 ms of GPU frame, 15 to 18% of about
7 ms, and the Vulkan phase timer puts the map passes themselves at 1.46 ms in
hub2 (1.13 ms reading cached maps into the view, 0.28 ms composing live
casters, 0.04 ms of point cubes drawn).

### 32.2 Pictures

Ultra, game stopped, HUD and gun hidden, three captures from one pose: the
preset, `r_useShadowMap 0` and `r_shadows 0`. Shadow is where a picture is more
than 10 levels of 255 darker than the unshadowed one.

| Scene | Stencil's shadow, share of the view | Mapped keeps of it: OpenGL | Vulkan | Mapped adds, share of the view |
| --- | ---: | ---: | ---: | ---: |
| hub2 | 6.4% | 97.8% | 97.9% | 0.64% |
| Air Defense 1 | 5.2 to 10.5% | 98.6% | 99.3% | 0.06 to 0.32% |
| convoy1 | 24.0% | 99.3% | 99.5% | 0.17 to 0.18% |
| storage2 | 0.0% | identical | identical | 0.00% |

What the mapped picture does not keep is the soft edge: 0.07 to 0.17% of the
view. storage2's reference pose shows no shadow at all, and its mapped and
stencil pictures are equal in every pixel; three more poses there show under
1% of shadow and lights that keep flickering with the game stopped, so that
map says nothing about shadows from a still picture. Its shadows were checked
when they were fixed (the alarm lights, 11 November).

### 32.3 Enhanced and point lights

Enhanced maps projected and parallel lights and leaves point lights on stencil
volumes. Mapping them too (`r_shadowMapPointLights 1`), fullscreen:

| Scene | Enhanced: OpenGL | Vulkan | With point lights mapped: OpenGL | Vulkan |
| --- | ---: | ---: | ---: | ---: |
| hub2 | 3.34 ms (299 fps) | 3.49 ms (287 fps) | 4.89 ms (204 fps) | 5.54 ms (181 fps) |
| storage2 | 3.29 ms | 3.37 ms | 3.31 ms | 3.46 ms |
| combat wave | 4.45 ms | 4.55 ms | 4.82 ms | 4.67 ms |

Enhanced could map its point lights and stay inside its 144 / 90 class even in
hub2, the densest cluster in the campaign, at a cost of 1.5 to 2.0 ms there
and under 0.4 ms elsewhere. The ladder of 27 November keeps Enhanced as it is;
a player who wants it sets Shadows to Medium. No preset changed.

### 32.4 What was set aside

One static cube for both ownerships of a composed Vulkan light (4 of 24 fresh
maps on the walk that measured it), per-face cube culling (0.07 to 0.16 ms of
all cube work) and static-world volumes under mapped lights (kept, so the
stencil fallback stays instant) were measured earlier and not built. Nothing
else is open under FPS-03.


## 33. The hitch catalog again (FPS-07), 29 November 2026

Section 5 catalogued the hitches of the old Ultra. The same scenario and a
survey of every frame of the gate's runs, on build `g31640258`, fullscreen.

### 33.1 First-use events

`hitch_firstuse`, two launches per preset and renderer; the longest frame of
each event's window, as the frame's own work:

| Event | OpenGL Ultra | OpenGL Quality | Vulkan Ultra | Vulkan Quality | Section 5, old Ultra on OpenGL |
| --- | ---: | ---: | ---: | ---: | ---: |
| `give all` | 17.7 ms | 13.8 ms | 14.3 ms | 14.6 ms | 63.6 ms |
| first explosion | 14.0 ms | 12.4 ms | 15.1 ms | 10.3 ms | 79.3 ms |
| first shot | 15.5 ms | 10.3 ms | 10.7 ms | 22.6 ms | 94.5 ms |
| scope overlay | 13.6 ms | 14.7 ms | 15.3 ms | 8.6 ms | 89.9 ms |
| flashlight | 16.1 ms | 11.0 ms | 10.8 ms | 9.4 ms | 79.6 ms |
| first spawn of a gladiator | 200.7 ms | 197.3 ms | 182.9 ms | 186.7 ms | 226.9 ms |
| first spawn of a light tank | 114.3 ms | 112.9 ms | 119.6 ms | 112.2 ms | 175.7 ms |

The window medians are 5.4 to 9.6 ms, so a first use now costs at most one
extra frame's worth of time. **Declared ceiling: 33 ms** (two frames at
60 Hz) for the five first-use events, in `performance-budgets.json`
(`hitchCeilings`), checked by

```
python tools/tests/performance_suite.py hitch --runs <hitch_firstuse runs>
```

which passes on both renderers (20 pass, 8 exempt). The two spawns are exempt
and stay in the table: the time is the console `spawn` command loading a class
the map did not precache (105 to 190 ms in the `commands` phase, the same on
0.13.2). Campaign spawners precache what they spawn, through their `def_`
keys at map load, so play does not take that path.

### 33.2 Sustained spikes

Every frame of the gate's Ultra launches (about 390,000 frames):

- **The hub2 point-shadow frames are gone.** Section 5 had 100 to 124 ms
  frames at the same sweep direction every turn. hub2 at Ultra on OpenGL now
  has no frame above 25 ms in 14,515 warm frames (longest 12.3 ms); on Vulkan
  only the event frames below.
- **The level transition** draws no frame above 16 ms on either renderer.
- **One class is left: a frame of 40 to 100 ms in the event pump about once a
  minute.** 94 frames in the gate's 234 passes have more than 20 ms in the
  `events` phase, at no particular offset into a pass, on both renderers and
  at every preset. It is not a regression and not the renderer: the 0.13.2
  build has them at the same rate in the same campaign (one per 58 to 62 s
  against one per 54 to 62 s), they occur in a hidden window, and they occur
  with gamepads switched off (`in_joystick 0`: 2 in 186 s against 3). The
  storage2 frame of section 5 (134 ms of events) is this class. What on the
  machine sends the window something that takes that long to answer is not
  identified: an overlay or peripheral tool hooking the message pump is the
  likely kind of cause, and a run with such software closed would tell. Until
  then FPS-07 stays open on this one class.

### 33.3 Load-time classes and their budgets

The classes that the loading work (21 and 28 November) left, each measured
there, are declared as they stand. None occurs in play.

| Class | Budget | Where |
| --- | ---: | --- |
| Building a retained menu document for the first time | 80 ms | menus and loads |
| A single large read or animation | 60 ms | loads |
| A multiplayer client's first frame | 240 ms | the hand-off out of a load |
| First frame after a renderer restart | 1.7 s | applying a setting that needs one |


## 34. Against 0.13.2 at its own settings (FPS-06), 29 November 2026

The first fullscreen comparison since the HUD and depth-capture work: build
`g31640258` at `eq-0132-ultra` against the 0.13.2 rebuild at its Ultra, the
seven timed scenes, two launches each, interleaved, warm passes. On Vulkan a
third configuration, `eq-0132-ultra-work`, also turns off soft particles and
the heat-haze depth test, the two effects that read a copy of the scene depth
and that 0.13.2's Vulkan backend did not draw. The cvars the two builds share
were diffed again at these settings: nothing else that reaches the renderer
differs.

### 34.1 OpenGL

| Scene | 0.13.2 mean / p99 | Current mean / p99 | Mean | p99 |
| --- | ---: | ---: | ---: | ---: |
| outdoor_airdefense1 | 4.97 / 7.51 ms | 4.57 / 9.06 ms | -8.0% | +20.6% |
| outdoor_convoy1 | 5.72 / 7.20 ms | 5.20 / 7.63 ms | -9.0% | +6.0% |
| combat_airdefense1 | 7.05 / 9.38 ms | 6.78 / 13.08 ms | -3.9% | +39.5% |
| effects_airdefense1 | 7.11 / 9.49 ms | 6.80 / 11.35 ms | -4.4% | +19.6% |
| indoor_storage2 | 3.08 / 4.48 ms | 2.69 / 5.05 ms | -12.8% | +12.9% |
| indoor_hub2 | 4.25 / 6.46 ms | 3.97 / 6.76 ms | -6.7% | +4.6% |
| vehicle_walker | 4.35 / 5.47 ms | 3.83 / 5.38 ms | -11.8% | -1.6% |

The current build is faster on average in every scene, by 4 to 13%. Its p99 is
inside the 10% bound in three scenes and outside it in four. The cause is the
shape of the frame times, not a slower frame:

| combat_airdefense1 | Frames with a game tic: draw | Other frames: draw |
| --- | ---: | ---: |
| 0.13.2 | 5.71 ms | 6.50 ms |
| Current | 7.74 ms | 4.81 ms |

0.13.2 was bound by the GPU on every frame, so its frames were even at about
7.3 ms. The current build draws a frame without a game tic in 4.8 ms, and a
frame with one, which carries the new poses, particles and shadow volumes, in
7.7 ms: four frames in ten at these frame rates. Its p99 is the slow kind of
frame. Under a 60 Hz cap, where every frame carries a tic, the current build's
work per frame is lower than 0.13.2's at the median and in the tail (6.17 and
11.92 ms against 7.27 and 17.51 ms, hidden window, combat wave). So an
uncapped OpenGL player gets a higher frame rate than on 0.13.2 with less even
frames, and a capped one gets shorter frames throughout. Evening the uncapped
frames out means moving tic-frame work (pose and shadow-volume updates) off
the frame that presents it, which is FPS-08's front end and REN-07's thread.

### 34.2 Vulkan

| Scene | 0.13.2 mean | Current, equal settings | Current, equal work | p99, equal work |
| --- | ---: | ---: | ---: | ---: |
| outdoor_airdefense1 | 4.45 ms | 5.12 ms (+15.2%) | 4.65 ms (+4.4%) | +4.0% |
| outdoor_convoy1 | 5.11 ms | 5.62 ms (+10.0%) | 5.15 ms (+0.8%) | +1.2% |
| combat_airdefense1 | 6.65 ms | 7.42 ms (+11.5%) | 6.92 ms (+4.0%) | +19.9% |
| effects_airdefense1 | 6.53 ms | 7.86 ms (+20.3%) | 7.01 ms (+7.4%) | +13.5% |
| indoor_storage2 | 2.78 ms | 3.03 ms (+8.9%) | 2.81 ms (+1.0%) | +1.8% |
| indoor_hub2 | 4.00 ms | 4.36 ms (+9.2%) | 4.15 ms (+3.9%) | +3.5% |
| vehicle_walker | 3.67 ms | 4.17 ms (+13.6%) | 3.75 ms (+2.3%) | +15.9% |

At equal settings the current build is 9 to 20% slower. Of that, 0.2 to
0.85 ms a frame is soft particles and the heat-haze depth test at eight
samples: effects the 0.13.2 Vulkan backend did not draw, and that OpenGL has
drawn in both builds. With those two off the difference is 0.03 to 0.48 ms,
1 to 7%: inside the 3% bound in storage2, convoy1 and the walker, and 4 to 7%
over 0.13.2 in the three Air Defense scenes and hub2. Frames are even on
Vulkan (a tic frame and the others take the same time), so this remainder is
GPU work in every frame. It is not attributed yet.

### 34.3 Where FPS-06 stands

Not closed: its bound is 3% on the mean and 10% on the p99 in every scene on
both renderers.

- OpenGL meets the mean everywhere with room, and misses the p99 in four
  scenes for the reason in 34.1.
- Vulkan at equal work misses the mean in four scenes by 1 to 4 points.
- The retained HUD's composition and the depth capture's layout round trip,
  the two components found before, are confirmed gone in fullscreen: storage2
  on OpenGL, where the difference was first measured at +1.0 to 1.2 ms, is now
  0.39 ms faster than 0.13.2.


## 35. The first full gate, and the budgets redeclared (FPS-09), 29 November 2026

`performance_suite.py gate` on the staged build of commit `31640258f` (clean
tree), the reference machine, fullscreen 2560x1440: 132 launches, 126
measured, none without a rendered frame, 161 minutes. **All 42 budgets
passed** against the budgets of 9 November:

| Tier | Mean against budget | p99 against budget | Average frame rate | 1% low | Class (average / 1% low) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ultra | -41.6% to -4.9% | -32.7% to -4.6% | 123 to 198 fps | 89 to 175 fps | 75 / 45 |
| Quality | -46.1% to -3.6% | -45.8% to -8.7% | 183 to 257 fps | 113 to 226 fps | 100 / 60 |
| Enhanced | -26.0% to +1.2% | -29.9% to +0.0% | 220 to 305 fps | 128 to 265 fps | 144 / 90 |

The build is faster than its budgets by up to 46% (hub2 at Quality on OpenGL,
8.30 to 4.47 ms), mostly the shadow-map, effects and renderer rounds since 9
November. Budgets that loose would let a third of that be lost unnoticed, so
they are redeclared from this run's 126 launches (`budgets`), with the same
tolerances; the redeclared file passes its own runs. Every tier is far inside
its refresh class, which is the owner's room to spend on quality if wanted.

**Ultra**

| Scenario | gl mean ms (fps) | gl p99 ms (1% low) | gl gate mean / p99 ms | vk mean ms (fps) | vk p99 ms (1% low) | vk gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 5.71 (175) | 7.91 (126) | 6.00 / 8.70 | 5.61 (178) | 7.12 (140) | 5.89 / 7.83 |
| outdoor_convoy1 | 7.06 (142) | 10.39 (96) | 7.41 / 11.43 | 7.20 (139) | 8.59 (116) | 7.56 / 9.45 |
| combat_airdefense1 | 7.35 (136) | 11.23 (89) | 7.72 / 12.35 | 7.41 (135) | 8.68 (115) | 7.78 / 9.55 |
| effects_airdefense1 | 7.32 (137) | 11.11 (90) | 7.69 / 12.22 | 7.39 (135) | 8.70 (115) | 7.76 / 9.57 |
| indoor_storage2 | 7.28 (137) | 10.94 (91) | 7.64 / 12.03 | 8.15 (123) | 10.29 (97) | 8.56 / 11.32 |
| indoor_hub2 | 6.41 (156) | 9.93 (101) | 6.73 / 10.92 | 7.08 (141) | 8.87 (113) | 7.43 / 9.76 |
| vehicle_walker | 5.19 (193) (single pass) | 6.37 (157) | 5.45 / 7.01 | 5.06 (198) (single pass) | 5.71 (175) | 5.31 / 6.28 |

**Quality**

| Scenario | gl mean ms (fps) | gl p99 ms (1% low) | gl gate mean / p99 ms | vk mean ms (fps) | vk p99 ms (1% low) | vk gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 4.39 (228) | 6.75 (148) | 4.61 / 7.42 | 4.57 (219) | 5.99 (167) | 4.80 / 6.59 |
| outdoor_convoy1 | 4.76 (210) | 7.21 (139) | 5.00 / 7.93 | 5.10 (196) | 6.03 (166) | 5.36 / 6.63 |
| combat_airdefense1 | 5.33 (188) | 8.87 (113) | 5.60 / 9.76 | 5.47 (183) | 7.41 (135) | 5.74 / 8.15 |
| effects_airdefense1 | 5.25 (190) | 8.63 (116) | 5.51 / 9.49 | 5.37 (186) | 6.97 (144) | 5.64 / 7.67 |
| indoor_storage2 | 3.99 (251) | 6.12 (164) | 4.19 / 6.73 | 4.26 (235) | 5.02 (199) | 4.47 / 5.52 |
| indoor_hub2 | 4.47 (224) | 6.14 (163) | 4.69 / 6.75 | 4.74 (211) | 5.63 (178) | 4.98 / 6.19 |
| vehicle_walker | 3.89 (257) (single pass) | 5.11 (196) | 4.08 / 5.62 | 4.04 (248) (single pass) | 4.43 (226) | 4.24 / 4.87 |

**Enhanced**

| Scenario | gl mean ms (fps) | gl p99 ms (1% low) | gl gate mean / p99 ms | vk mean ms (fps) | vk p99 ms (1% low) | vk gate mean / p99 ms |
|---|---:|---:|---:|---:|---:|---:|
| outdoor_airdefense1 | 3.85 (260) | 6.22 (161) | 4.04 / 6.84 | 3.88 (258) | 4.83 (207) | 4.07 / 5.31 |
| outdoor_convoy1 | 3.75 (267) | 6.25 (160) | 3.94 / 6.88 | 3.81 (262) | 4.40 (227) | 4.00 / 4.84 |
| combat_airdefense1 | 4.46 (224) | 7.83 (128) | 4.68 / 8.61 | 4.55 (220) | 7.26 (138) | 4.78 / 7.99 |
| effects_airdefense1 | 4.49 (223) | 7.44 (134) | 4.71 / 8.18 | 4.46 (224) | 5.99 (167) | 4.68 / 6.59 |
| indoor_storage2 | 3.28 (305) | 5.39 (186) | 3.44 / 5.93 | 3.35 (299) | 3.89 (257) | 3.52 / 4.28 |
| indoor_hub2 | 3.36 (298) | 5.19 (193) | 3.53 / 5.71 | 3.47 (288) | 4.14 (242) | 3.64 / 4.55 |
| vehicle_walker | 3.36 (298) (single pass) | 4.51 (222) | 3.53 / 4.96 | 3.38 (296) (single pass) | 3.77 (265) | 3.55 / 4.15 |

The record of the run (`gate.json`, with the build's SHA-256 and every row) is
in `.tmp/perf-suite/campaign-20261129/gate/`. It is not a release's record:
no version is assigned to this commit. The next release commits its own as
`docs/dev/releases/vX.Y.Z.performance.json`, which the release workflow
requires.


## 36. The Awakening's outdoor battle resolved (FPS-08), 4 December 2026

Section 14 documented the first Awakening mission's landing-zone outdoor battle
(`game/m01_stranarus_trench1`, `g_autoSkipCinematics 1`, `setviewpos 160 160 0 270`,
2560x1440) missing Ultra's 75/45 fps target on the reference RTX 4060 Laptop
(i7-13700H). Re-baselining the current tree (hidden-window `profileFrameWork`
traces, `.tmp/m01-perf/`, `com_maxfps 0`, `r_swapInterval 0`, `developer 0`)
showed that even after the November renderer and effects rounds, the battle
still missed Ultra on both backends:

- **OpenGL Ultra baseline:** 17.39 ms mean (57.5 fps), p99 27.44 ms (36.4 fps),
  `session` 2.90 ms, `draw` 14.44 ms (frozen AI: 13.72 ms / 72.9 fps).
- **Vulkan Ultra baseline:** 11.80 ms mean (84.8 fps), p99 23.60 ms (42.4 fps),
  `session` 2.31 ms, `draw` 9.44 ms (frozen AI: 9.95 ms / 100.5 fps).

### 36.1 Changes landed

Stack-sampler profiles (`tools/debug/cpu_sampler.py`) on both backends named
eight concrete bottlenecks across the game module, SIMD math, UI runtime, and
both renderers. Every change preserves exact visuals and stock-asset behavior:

1. **OpenGL `EndFrame` error-query drain (`src/renderer/RenderSystem.cpp`,
   `src/renderer/GLQueryShadow.h`, `src/renderer/tr_backend.cpp`).**
   `idRenderSystemLocal::EndFrame` still called `GL_CheckErrors()` (`glGetError()`)
   on every frame even when `r_ignoreGLErrors` was `1` (default), `r_glStateQueries`
   was active, and no image-policy reload was observing errors. On NVIDIA's
   threaded OpenGL driver that single query stalled the main thread for 14.29%
   of Ultra samples (`NtWaitForSingleObject` draining the previous frame) and
   kept the driver's worker thread off on Quality and Enhanced. Gating the
   `EndFrame` call on `!r_ignoreGLErrors.GetBool() || !R_GLShadow_QueriesEnabled() || R_ImagePolicyActive()`
   (while still flushing `R_GLDebugOutput_FlushMessages()`) drops OpenGL driver
   queries from 1.40/frame to 0.33-0.40/frame (`RenderSystem_init.cpp:2624`
   falls to 0.00/frame). In a paired Quality A/B on M01, `r_ignoreGLErrors 0`
   ran at 10.91 ms (91.7 fps) / p99 20.39 ms (49.0 fps) against 6.94 ms
   (144.1 fps) / p99 11.60 ms (86.2 fps) with the gate active (-3.97 ms mean,
   -8.79 ms p99).
2. **OpenGL shadow-map `GLOBAL`-over-`LOCAL` layering and interaction hot-path
   caching (`src/renderer/draw_arb2.cpp`, `src/renderer/tr_render.cpp`).**
   Added `r_shadowMapLayerGlobalOnLocal` (default `1`) and
   `SHADOWMAP_RENDER_LAYER_ON_LOCAL`: when an uncached projected/CSM `GLOBAL`
   pass follows `LOCAL` on the same light in the same frame on the scratch
   render target, it skips rebuilding projected state, clearing depth, blitting
   cascades, and redrawing `globalCasters`, layering only `secondaryCasters` +
   `quaternaryCasters` (or skipping the pass when both are empty). In the M01
   battle this halved OpenGL `atlasTiles` (56/56 to 28/28), `updates` (14 to 7),
   and `farSlot` blits (14/0 to 7/0). Added a 64-entry depth-sampling state
   cache (`RB_ShadowMapSetDepthSamplingState`), TMU-tracked
   `RB_BindInteractionImage`, extended GLSL interaction uniform caches, point
   shadow space-matrix dedup, verbose-counter gating, and per-space
   `localLightOrigin`/`localViewOrigin`/`lightProject` caching in
   `RB_CreateSingleDrawInteractionsFiltered`.
3. **Vulkan perforated-caster local-depth reuse, cross-view clean-light
   receiver cache, and per-space light-project cache
   (`src/renderer/Vulkan/vk_ShadowMap.cpp`, `src/renderer/Vulkan/vk_Interactions.cpp`,
   `src/rendergeo/RenderGeometry.h`, `src/rendergeo/RenderGeometryLocalDefs.cpp`,
   `src/renderer/tr_light.cpp`).**
   Allowed `MC_PERFORATED` global casters in `VK_ShadowMap_CanReuseLocalDepth`
   when hashed alpha is off or stable (`r_shadowMapStableAlphaHash`). Added a
   cross-view clean-light receiver verdict cache on `idRenderLightLocal`
   maintained incrementally on interaction/entity changes (`r_shadowMapReceiverScanIncremental 2`:
   `compared=502816 mismatches=0`, scans 10,404 to 1,565,
   `R_ShadowMapReceiverScanBlocker` CPU self 2.60% to 0.00%). Mirrored the
   per-space light-project localization cache into
   `VK_CreateSingleDrawInteractions` (self CPU 2.22% to 1.27%).
4. **Entity/interaction churn elimination (`src/renderer/Interaction.h`,
   `src/renderer/Interaction.cpp`, `src/renderer/tr_light.cpp`,
   `src/renderer/RenderWorld.cpp`).**
   Added `idInteraction::AllocAndLinkEmpty` for pre-culled entity/light pairs,
   hoisted per-light invariants and pre-culled with `R_CullLocalBox` in
   `CreateLightDefInteractions`, allowed cross-pointer joint-content hash reuse
   for `keepDynamicModel`, and extended the in-place `UpdateEntityDef` fast
   path to non-callback `DM_STATIC` and `DM_CACHED` entities when placement,
   bounds, model, and interaction-routing flags match (`entityRefs` 137-195 to
   72-130/frame; `idBlockAlloc<idInteraction>::Alloc` 1.44% to 0.67% on VK).
5. **Contiguous clip-sector entry arrays (`src/game/physics/Clip.h`,
   `src/game/physics/Clip.cpp`).**
   Maintained a flat `clipSectorEntry_t` array per sector in exact LIFO link
   order (synced on link, unlink, enable, disable, contents, and model load),
   used by `UpdateDynamicContents` and `ClipModelsTouchingBounds` under
   `g_clipFastQueries` (skipping `model->checked` on single-sector queries;
   `g_clipFastQueries 0` keeps the legacy linked-list walk).
   `ClipModelsTouchingBounds` self CPU dropped from 4.38% to 0.35% (GL) and
   from 4.11% to 0.27% (VK).
6. **Game animator reference-pose bounds reuse (`src/game/anim/Anim.h`,
   `src/game/anim/Anim_Blend.cpp`, `src/game/gamesys/SysCvar.h`,
   `src/game/gamesys/SysCvar.cpp`).**
   Added `g_animatorBoundsFromReference` (default `1`) and
   `frameBoundsTransformTime` in `idAnimator::GetBounds`: reuses exact
   `frameBounds` when the pose has not advanced and widens from reference-pose
   bounds otherwise, falling back to `BoundsFromJoints` past
   `r_posedBoundsReferenceLimit`. Under `r_posedBoundsFromReference 2`, over
   58,000 consecutive answers widened ~99.4% of queries with `0` outside their
   bounds; `TransformVertsNew` self CPU dropped from 2.26% to 0.35% (GL) and
   from 1.80% to 0.07% (VK).
7. **SSE2 `DecalPointCull` (`src/idlib/math/Simd_SSE2.h`,
   `src/idlib/math/Simd_SSE2.cpp`).**
   Implemented 4-wide SSE2 `DecalPointCull` for `idDrawVert` and
   `rvSilTraceVertT` preserving scalar left-to-right float accumulation and
   sign-bit semantics; verified bit-identical across 137,446 vertices (lengths
   0-67 and 1024, including `-0.0`, `0.0`, and `NaN`). Self CPU dropped from
   1.46% to 0.57% (GL) and from 1.08% to 0.47% (VK).
8. **UI register `dynamic_cast` removal (`src/ui/Winvar.h`,
   `src/ui/RegExp.cpp`, `src/ui/Window.cpp`).**
   Added `idWinVar::IsFloatPtr()`, eliminated per-register `dynamic_cast` in
   `idRegister::SetToRegs` and `GetFromRegs`, and replaced the scalar constant
   register copy loop in `idWindow::EvaluateRegisters` with `memcpy`.
   `idWindow::StateChanged` inclusive CPU dropped from 1.80% to 0.94% on VK.

### 36.2 Measured results (2560x1440, RTX 4060 Laptop)

Every refresh-class preset now passes both mean and 1% low (p99) targets in the
Awakening M01 landing-zone battle on both OpenGL and Vulkan:

| Preset | Class (avg / 1% low) | GL mean ms (fps) | GL p99 ms (1% low) | VK mean ms (fps) | VK p99 ms (1% low) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ultra (before) | 75 / 45 | 17.39 (57.5) | 27.44 (36.4) | 11.80 (84.8) | 23.60 (42.4) |
| Ultra (after, sampled) | 75 / 45 | 9.91 (100.9) | 15.88 (63.0) | 10.09 (99.1) | 17.21 (58.1) |
| Ultra (after, unsampled) | 75 / 45 | 10.97 (91.1) | 21.19 (47.2) | 9.85 (101.5) | 13.07 (76.5) |
| Quality (after) | 100 / 60 | 6.94 (144.1) | 11.60 (86.2) | 6.64 (150.6) | 11.90 (84.0) |
| Enhanced (after) | 144 / 90 | 5.56 (179.8) | 10.07 (99.3) | 5.59 (178.9) | 10.60 (94.3) |

Game-tic (`session`) mean fell from 2.90 ms to 0.96-1.23 ms on OpenGL and from
2.31 ms to 0.89-1.02 ms on Vulkan. On Vulkan Ultra the main thread now spends
25.3% of samples waiting on GPU completion (`gpuP50Us = 9,875`, `cpuP50Us = 6,761`).

All five outdoor battle spots from `.tmp/m01-polish/perf2.cfg` pass Ultra's
75/45 class at 2560x1440 on both backends:

| M01 spot | Viewpos | GL Ultra mean / p99 ms (fps / 1% low) | VK Ultra mean / p99 ms (fps / 1% low) |
| --- | --- | ---: | ---: |
| `lz` | `160 160 0 270` | 9.74 / 14.70 (102.7 / 68.0) | 9.81 / 11.48 (102.0 / 87.1) |
| `seq3` | `320 -800 0 270` | 9.09 / 14.41 (110.0 / 69.4) | 9.75 / 11.46 (102.6 / 87.3) |
| `harvester` | `464 -1552 0 270` | 8.79 / 13.51 (113.7 / 74.0) | 9.41 / 14.05 (106.2 / 71.2) |
| `bunkers` | `-160 -2144 0 270` | 7.75 / 13.97 (129.0 / 71.6) | 7.48 / 10.00 (133.7 / 100.0) |
| `beach` | `352 -2416 0 270` | 9.42 / 16.09 (106.1 / 62.2) | 9.85 / 12.45 (101.5 / 80.3) |

Stock-map regression check (Ultra, 2560x1440, hidden-window): `game/airdefense1`
ran at 6.12 / 8.94 ms (163.5 / 111.8 fps) on OpenGL and 6.65 / 9.98 ms
(150.5 / 100.2 fps) on Vulkan; `game/hub2` ran at 6.98 / 8.97 ms (143.3 / 111.5 fps)
on OpenGL and 9.01 / 10.71 ms (111.0 / 93.3 fps) on Vulkan.

### 36.3 Visual parity and qualification

- **Frozen same-tick pixel parity (`ai_freeze 1; g_stopTime 1`, 2560x1440 Ultra):**
  - OpenGL (`r_shadowMapLayerGlobalOnLocal 0; r_glStateQueries 0` vs `1; 1`) and
    Vulkan (`r_vkShadowOwnershipUnion 0; r_vkShadowOwnershipCopy 0` vs `1; 1`)
    each produced `0` differing pixels (`max_delta = 0`) across the entire 3D
    world; the only 0.29% image delta lies strictly inside the animated HUD EKG
    heartbeat box (`x=[1165, 1482]`, `y=[1188, 1268]`).
- **Automated checks passed:** `testSIMD`, standalone SSE2 `DecalPointCull`
  bit-exact check (137,446 vertices), `physics_workloads.py` bit-exact digest
  parity (`g_clipFastQueries 0; g_animatorBoundsFromReference 0` vs `1; 1` on
  `sp-ragdolls` `['ec96e256', 'ca05e591', 'ca05e591']` and `sp-stacks`
  `['acc4167b', 'db201824', 'db201824']`), `clip_query_fast_path_contract.py`,
  `ui_retained_hud_state.py`, `interaction_cull_bits_test.py`,
  `renderer_player_visibility.py`,
  `renderer_vulkan_world_interaction_compatibility.py`,
  `renderer_image_policy_boundaries.py`,
  `linux_arm64_source_portability.py`, `repository_path_portability.py`,
  `performance_cvar_defaults.py`, and `roadmap_index_contract.py`.

## 37. Air Defense 1 heavy combat optimization (FPS-08, 4 December 2026)

Profiled the `combat_airdefense1` benchmark wave from `tools/tests/performance_suite.py`
(`game/airdefense1`, 8 Strogg + 6 Marines + 1 Light Tank + 1 Gladiator fighting around
`AD1_ARENA_VIEW`, 12 s warm 720-degree sweep at 2560x1440, `com_hiddenWindowCap 0`,
`com_maxfps 0`, `r_swapInterval 0`, RTX 4060 Laptop / i7-13700H). On `c02d8e3bd`,
Vulkan Quality (6.78 ms / 147.4 fps, p99 12.58 ms) and Vulkan Enhanced (5.41 ms / 185.0 fps,
p99 9.38 ms) were 100% CPU-bound (`ZwWaitForMultipleObjects` 0.00% on Quality vs
`gpuP50Us = 5,194`), and single-threaded OpenGL Quality ran at 6.91 ms (144.8 fps).

### 37.1 Root causes and changes

1. **Off-screen shadow-caster-only MD5 skinning and overlay skipping
   (`src/renderer/Model_local.h`, `src/renderer/Model_md5.cpp`,
   `src/renderer/ModelOverlay.h`, `src/renderer/ModelOverlay.cpp`,
   `src/rendergeo/RenderGeometry.h`, `src/rendergeo/RenderGeometryLocalDefs.cpp`,
   `src/renderer/tr_local.h`, `src/renderer/tr_light.cpp`,
   `src/renderer/tr_lightrun.cpp`, `src/renderer/Interaction.cpp`).**
   Off-screen shadow-caster-only MD5 characters (`vEntity->scissorRect.IsEmpty()`,
   non-RT) previously ran full tangent/normal skinning (`TransformVertsAndTangents` +
   `MultiplyJoints`) and rebuilt non-shadow-casting wound overlays even though no GL or
   Vulkan shadow pass reads normals, tangents, or non-shadow overlays. Added
   `r_shadowOnlyDynamicModel` (default `1`), `idRenderModelMD5::InstantiateShadowDynamicModel`
   (using `TransformVertsNew` on `ent->joints`), `idRenderModelOverlay::HasShadowCastingMaterial`,
   and automatic upgrade to full tangents/overlays whenever an entity becomes visible in
   any view. Also hoisted the `silTraceVerts`/`baseVerts` dispatch outside the inner
   vertex loop in `AddOverlaySurfacesToModel`, accumulated overlay bounds inline, and
   added an early-out in `RemoveOverlaySurfacesFromModel`.
   `R_EntityDefDynamicModel` fell from 0.54 ms (8.0%) to 0.22 ms (4.1%) on VK Quality
   (-59%) and `AddOverlaySurfacesToModel` fell from 0.19 ms (2.8%) to <0.02 ms.
2. **Birth-frame temp ambient caching with cross-frame static promotion
   (`src/renderer/Model.h`, `src/renderer/Model_md5.cpp`,
   `src/renderer/ModelOverlay.cpp`, `src/renderer/tr_light.cpp`,
   `src/renderer/tr_main.cpp`, `src/renderer/Interaction.cpp`).**
   Freshly deformed MD5 and overlay meshes previously allocated static `vertexCache.Alloc`
   blocks every frame, churning static buffer allocations and Vulkan `vkStaticGeo`
   lookups (`VK_StaticGeo_Find` 0.8%, `RtlSizeHeap` 1.5%). Added
   `r_deformedFrameTempCache` (default `1`): freshly deformed surfaces stream through
   `vertexCache.AllocFrameTemp` on their birth frame (when front-end and back-end do not
   overlap) and automatically promote to persistent static caches if the pose survives
   across a frame boundary. `R_CreateAmbientCache` dropped from 0.16-0.23 ms to
   0.04-0.08 ms (-50% to -83%) and `VK_StaticGeo_Find` dropped out of animated draws.
3. **Direct-register SSE2 `SSE2_StoreVec3` (`src/idlib/math/Simd_SSE2.cpp`).**
   Replaced the stack-spilling `float lanes[4]` store-forwarding sequence with direct
   `_mm_storel_pi` + `_mm_store_ss(_mm_movehl_ps)` register stores (eliminating 4
   store-forwarding stalls per skinned vertex in `TransformVertsAndTangents`).
4. **Retail SP HUD state-cache fix (`src/game/Player.cpp`).**
   `idPlayer::DrawHUD` wrote the Awakening-only `"playerYaw"` float into `_hud` on every
   render frame even in retail Quake 4 (`guis/hud.gui` does not read it), invalidating
   `ui_retainedHudStateCache` every frame whenever the camera turned and walking the
   unseen 200-window stock HUD tree (`idWindow::StateChanged` 2.8-3.6% of total frame
   time). Scoped the write to `FS_AwakeningActive()`.
5. **World/entity decal frustum culling, per-tic stage-color caching, and wider
   material-register memoization (`src/renderer/ModelDecal.h`,
   `src/renderer/ModelDecal.cpp`, `src/renderer/tr_local.h`).**
   Added lazy `tri.bounds` + `R_CullLocalBox` frustum culling (`r_decalFrustumCull`,
   default `1`), per-tic baked stage-color caching across non-tic frames and subviews
   (`r_decalColorCache`, default `1`), expanded `viewEntity_t::shaderRegisterMemoMaterials`
   from 4 to 16 slots so world decals and multi-material characters avoid overflowing the
   per-view register memo, and skipped unused `AllocFrameTemp` index caches on Vulkan
   decals (`newTri->indexes` is already frame-allocated). `AddDecalDrawSurf` fell from
   0.19 ms to 0.11 ms (-42%) on VK Quality.
6. **BSE effect bounds caching, inline cache check, and Vulkan submit/memo tuning
   (`src/renderer/RenderWorld.h`, `src/renderer/RenderWorld.cpp`,
   `src/renderer/tr_light.cpp`, `src/bse/BSE_Effect.cpp`,
   `src/bse/BSE_Segment.cpp`, `src/renderer/Vulkan/vk_GuiExecutor.cpp`).**
   Cached unioned `rvRenderEffectLocal` dynamic-model bounds across frustum/area/portal
   cull passes (`R_EffectBuildCullBounds` dropped from 1.0% to <0.1% on GL Quality),
   moved the `_bse_runtime` vertex-cache check inline into `rvSegment::ClearSurface`
   (eliminating the cold `renderModel->FreeVertexCache()` pass, ~0.4%), frame-copied
   Vulkan BSE indexes directly instead of allocating unused temp index caches in
   `R_CreateFrameSubmitTri`, and added Fibonacci pointer hash mixing (`VK_TriMemo_Index`)
   to Vulkan's direct-mapped `vertMemo`/`idxMemo` tables.

### 37.2 Measured results (2560x1440, RTX 4060 Laptop)

`combat_airdefense1` (warm 12 s 720-degree combat sweep, 2560x1440):

| Backend & Preset | Before mean ms (fps) | After mean ms (fps) | Mean delta | Before p99 ms (1% low) | After p99 ms (1% low) | p99 delta |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Vulkan Ultra | 7.74 (129.3) | 6.89 (145.0) | -0.85 ms (+11.0%) | 12.06 (82.9) | 9.42 (106.2) | -2.64 ms (+21.9%) |
| Vulkan Quality | 6.78 (147.4) | 5.43 (184.1) | -1.35 ms (+19.9%) | 12.58 (79.5) | 8.38 (119.3) | -4.20 ms (+33.4%) |
| Vulkan Enhanced | 5.41 (185.0) | 4.14 (241.5) | -1.27 ms (+23.5%) | 9.38 (106.6) | 7.32 (136.7) | -2.06 ms (+22.0%) |
| OpenGL Ultra | 7.23 (138.4) | 7.27 (137.5) | GPU-bound (see A/B below) | 11.63 (86.0) | 12.47 (80.2) | GPU-bound |
| OpenGL Quality | 6.91 (144.8) | 5.93 (168.7) | -0.98 ms (+14.2%) | 10.40 (96.1) | 11.02 (90.7) | +0.62 ms |
| OpenGL Enhanced | 4.54 (220.0) | 4.78 (209.1) | see A/B below | 8.31 (120.3) | 9.81 (101.9) | see A/B below |

On Vulkan Ultra and Quality the main thread moved from CPU-bound to GPU-bound
(`ZwWaitForMultipleObjects` GPU-wait headroom rose from 5.0% to 25.9% on Ultra and from
0.0% to 12.5% on Quality).

Because NVIDIA's OpenGL driver dynamically switches between single-threaded (`thr=1`)
and threaded (`thr=2`) execution across process launches and live AI waves vary slightly
between runs, paired A/B toggle verification (`r_deformedFrameTempCache`,
`r_shadowOnlyDynamicModel`, `r_decalFrustumCull`, `r_decalColorCache` all `0` vs all `1`,
on top of the always-on SIMD/HUD/BSE/memo wins) confirmed consistent wins on both
backends:

- OpenGL Ultra (`thr=1` paired, 8 s): 9.96 -> 7.85 ms (-2.11 ms / +21.2%), p99 24.86 -> 15.66 ms (-37.0%), CPU front end (`R_RenderView`) 2.65 -> 1.75 ms (-34.0%).
- OpenGL Enhanced (`thr=2` paired, 10 s): 5.04 -> 4.96 ms (198.4 -> 201.6 fps), p99 11.16 -> 9.66 ms (-13.4%).
- Vulkan Quality (paired, 10 s): 5.32 -> 5.16 ms (187.9 -> 193.6 fps).
- Vulkan Enhanced (paired, 10 s): 4.82 -> 4.69 ms (207.7 -> 213.3 fps).
- `effects_airdefense1` regression check (Quality, 2560x1440, 8 s): Vulkan Quality improved from 5.36 ms (186.7 fps, p99 10.75 ms) with toggles `0` to 5.13 ms (195.0 fps, p99 7.52 ms / 133.0 fps, -30.0% p99) with toggles `1`; OpenGL Quality ran at 5.97 ms (167.4 fps, p99 10.45 ms).

### 37.3 Visual parity and qualification

- **Frozen same-tick pixel parity (`g_stopTime 1; ai_freeze 1; g_screenShake 0`, 2560x1440, two arena angles):**
  toggling `r_deformedFrameTempCache`, `r_shadowOnlyDynamicModel`, `r_decalFrustumCull`,
  and `r_decalColorCache` from `0` to `1` produced `0 / 3,329,856` differing pixels
  (`max_delta = 0`) on both OpenGL and Vulkan at both camera angles.
- **Automated checks passed:** `+testSIMD` (`TransformVertsNew` 32 clocks,
  `TransformVertsAndTangents` 61 clocks, `TransformVertsAndTangentsFast` 49 clocks),
  `renderer_vulkan_decal_compatibility.py`, `renderer_render_thread_contract.py`,
  `renderer_vulkan_world_interaction_compatibility.py`,
  `renderer_player_visibility.py`, `ui_retained_hud_state.py`,
  `linux_arm64_source_portability.py`, `repository_path_portability.py`,
  `performance_cvar_defaults.py` (905 CVars, 4 added), and `roadmap_index_contract.py`.

## 38. Air Defense 1 heavy combat GPU & light-interaction round (FPS-08), 4 December 2026

With CPU front-end time brought under GPU time on Ultra and Quality in section 37, a
third optimization round targeted the remaining GPU phases (`worldLights`, `ssaoDraw`,
`ssaoDepth`, and `bloom`) plus per-light CPU/command-recording overhead on both Vulkan
and OpenGL.

### 38.1 Changes

1. **Shadow-map and interaction shader optimization (Vulkan & OpenGL):**
   - `src/renderer/Vulkan/shaders/interaction_shadow.frag`,
     `src/renderer/Vulkan/shaders/interaction_shadow_point.frag`,
     `src/renderer/Vulkan/shaders/interaction.frag`,
     `content/baseoq4/pak0/glprogs/shadow_interaction.fs`,
     `content/baseoq4/pak0/glprogs/shadow_point_interaction.fs`,
     `content/baseoq4/pak0/glprogs/material_interaction.fs`.
   - Hoisted projected-shadow receiver and footprint bias calculations into a single
     per-cascade `ShadowBiases` call (1 `sqrt`/divide instead of 15 across PCSS + 13-tap
     PCF), hoisted `textureSize(shadowRawMap, 0)` out of the 13-tap bilinear compare loop
     on Vulkan, replaced 20 per-fragment `length(rotation * offset)` `sqrt` calls with
     exact compile-time lengths (orthonormal rotation invariant), and hoisted
     `ShadowReceiverBias()` + scaled tangent axes out of the point-shadow PCF tap loop.
   - Separated native PBR (`pc.d.x > 0.5`) before the classic `bumpMap` sample on Vulkan,
     kept implicit-LOD `RetailTexture` in uniform control flow for full TMU throughput and
     low register pressure across `SampleShadowFactor`, and discarded zero-light fragments
     before translucent shadow fetches, specular ALU, and RGBA16F additive ROP blends
     (plus early light-attenuation/shadow `discard` and guarded `uAmbientNormalMap` cube
     sampling on OpenGL).
2. **Conservative hardware depth bounds on opaque interactions (Vulkan & OpenGL):**
   - `src/renderer/tr_local.h`, `src/renderer/RenderSystem_init.cpp`,
     `src/renderer/tr_light.cpp`, `src/renderer/draw_arb2.cpp`,
     `src/renderer/Vulkan/vk_Interactions.cpp`.
   - Added `r_interactionDepthBounds` (default `1`), computing exact conservative
     window-depth bounds directly from all corners of `light->frustumTris` with eye-space
     padding (`Max(4.0, 2.5% * span)`) for zero-clamped non-ambient lights so hardware
     depth-bounds testing rejects out-of-range pixels in Hi-Z without clipping light edges
     across frustum planes. Hoisted OpenGL enable/disable to the per-light chain scope
     (`rbInteractionDepthBoundsScope_t`), and cached `lastCullMode`, `lastLightFalloffSet`,
     and `lastLightImageSet` in `vkInterPass_t`.
3. **SSAO pass efficiency, deferred normal default, and clean `_currentDepth` reuse:**
   - `src/renderer/Vulkan/shaders/post_ssao.frag`,
     `content/baseoq4/pak0/glprogs/ssao.fs`,
     `src/renderer/Vulkan/vk_PostProcess.cpp`,
     `src/renderer/Vulkan/vk_GuiExecutor.cpp`,
     `src/renderer/Vulkan/vk_ExecutorHooks.h`.
   - Flipped `r_vkSSAODeferredNormal` default from `0` to `1` (matching OpenGL's deferred
     normal reconstruction past the distance fade) and added `r_vkReuseCurrentDepth`
     (default `1`) so Vulkan reuses the view's clean `_currentDepth` capture instead of
     resolving and blitting depth a second time for SSAO (`ssaoDepth` 156.5 -> 0.6 us).
   - Replaced per-tap `cos`/`sin` in the 32-tap spiral loop with a 2-register incremental
     golden-angle rotation, added early view-Z rejection before XY reconstruction and
     `inversesqrt`, added fast `finalDepth >= sourceDepth` foreground check and far-depth
     `OcclusionMain`/`FilterMain` early-outs, bypassed redundant depth fetches in
     full-resolution `ResolveMain`, and added exact `ao >= 1.0` `discard` on hardware
     multiply-blend passes to avoid 4x MSAA RGBA16F RMW traffic on sky, foreground, far,
     and unoccluded pixels.
   - Combined `VK_GuiExecutor_GetImageDescriptor` 2D validation into a single image-entry
     lookup and cached per-view soft-particle uniform ring offsets in
     `VK_Exec_DrawAmbientStages`.
4. **Exact 4-tap bilinear Bloom extract & downsample (Vulkan & OpenGL):**
   - `src/renderer/Vulkan/shaders/post_bloom_extract.frag`,
     `src/renderer/Vulkan/shaders/post_bloom_downsample.frag`,
     `src/renderer/Vulkan/vk_PostProcess.cpp`,
     `content/baseoq4/pak0/glprogs/bloom_extract.fs`,
     `content/baseoq4/pak0/glprogs/bloom_downsample.fs`,
     `src/renderer/draw_common.cpp`.
   - Replaced the 9-tap 3x3 binomial filter with mathematically identical 4-tap bilinear
     taps (`+/-0.5` texels on extract; `+/-0.75` texels on even-dimension downsamples).
5. **Interaction triangle clipping CPU fast path (`src/renderer/Interaction.cpp`):**
   - Added a fast `tri->bounds.PlaneDistance(localClipPlanes[i]) < 0.0f` early-out in
     `R_CreateLightTris` and staged accepted indices in a 4096-entry stack buffer before
     allocating `newTri` once (referencing `tri->indexes` directly when all triangles
     survive and avoiding heap allocation when none survive).

### 38.2 Measured results (2560x1440, RTX 4060 Laptop)

`combat_airdefense1` (warm 12 s 720-degree combat sweep, 2560x1440; comparing against
section 37 `r2` and pre-FPS-08 airdefense1 `base`):

| Backend & Preset | Base ms (fps) | Round 2 ms (fps) | Round 3 ms (fps) | Round 2 -> 3 | Base -> Round 3 | Round 3 p99 ms (1% low) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Vulkan Ultra | 7.74 (129.3) | 6.89 (145.0) | 6.68 (149.6) | -0.21 ms (+3.1%) | -1.06 ms (+15.9%) | 10.48 (95.4) |
| Vulkan Quality | 6.78 (147.4) | 5.43 (184.1) | 4.93 (202.9) | -0.50 ms (+10.1%) | -1.85 ms (+37.5%) | 8.75 (114.3) |
| Vulkan Enhanced | 5.41 (185.0) | 4.14 (241.5) | 4.07 (245.8) | -0.07 ms (+1.7%) | -1.34 ms (+32.9%) | 7.21 (138.7) |
| OpenGL Ultra | 7.23 (138.4) | 7.27 (137.5) | 6.89 (145.2) | -0.38 ms (+5.5%) | -0.34 ms (+4.9%) | 12.31 (81.2) |
| OpenGL Quality | 6.91 (144.8) | 5.93 (168.7) | 5.33 (187.8) | -0.60 ms (+11.3%) | -1.58 ms (+29.6%) | 10.56 (94.7) |
| OpenGL Enhanced | 4.54 (220.0) | 4.78 (209.1) | 4.68 (213.6) | -0.10 ms (+2.1%) | +0.14 ms (-3.0%) | 9.20 (108.7) |

Vulkan GPU phase breakdown (`r_vkGpuPhaseTimings`, Round 2 -> Round 3):

| Vulkan GPU Phase | Ultra (us) | Ultra delta | Quality (us) | Quality delta |
| --- | ---: | ---: | ---: | ---: |
| `worldView` (total) | 5,910.1 -> 5,361.7 | -548.4 us (-9.3%) | 4,221.7 -> 3,981.8 | -239.9 us (-5.7%) |
| `worldLights` | 2,545.7 -> 2,330.4 | -215.3 us (-8.5%) | 2,159.8 -> 2,170.5 | +10.7 us (+0.5%) |
| `ssaoDepth` | 156.5 -> 0.6 | -155.9 us (-99.6%) | 147.7 -> 0.6 | -147.1 us (-99.6%) |
| `ssaoDraw` | 1,444.6 -> 1,302.1 | -142.5 us (-9.9%) | 438.9 -> 410.2 | -28.7 us (-6.5%) |
| `bloom` | 864.0 -> 811.4 | -52.7 us (-6.1%) | 796.1 -> 730.7 | -65.4 us (-8.2%) |

`effects_airdefense1` non-regression check (Quality, 2560x1440, 8 s): Vulkan Quality
improved from 4.99 ms (200.3 fps, p99 7.49 ms) with toggles `0` to **4.76 ms (210.0 fps,
p99 7.00 ms / 142.9 fps)** with defaults `1`; OpenGL Quality ran at **5.14 ms (194.5 fps,
p99 8.99 ms)**.

### 38.3 Visual parity and qualification

- **Frozen same-tick pixel parity (`g_stopTime 1; ai_freeze 1; g_screenShake 0`, 2560x1440):**
  toggling all Round 1-3 comparison CVars (`r_deformedFrameTempCache`,
  `r_shadowOnlyDynamicModel`, `r_decalFrustumCull`, `r_decalColorCache`,
  `r_interactionDepthBounds`, plus `r_vkSSAODeferredNormal` and `r_vkReuseCurrentDepth`
  with SSAO and Bloom active) produced `0 / 3,329,856` differing pixels (`max_delta = 0`)
  across all six captures (two camera angles + SSAO/Bloom active check on both OpenGL and
  Vulkan).
- **Automated checks passed:** `vk_shader_header_pin.py`,
  `renderer_vulkan_decal_compatibility.py`, `renderer_render_thread_contract.py`,
  `renderer_vulkan_world_interaction_compatibility.py`,
  `renderer_player_visibility.py`, `ui_retained_hud_state.py`,
  `linux_arm64_source_portability.py`, `repository_path_portability.py`,
  `performance_cvar_defaults.py`, and `roadmap_index_contract.py`.

---

## 39. Air Defense 1 heavy combat GPU pass-elimination & point-shadow gather round (FPS-08, 4 December 2026)

Building on section 38 (`r3_final`), a fourth optimization round profiled Vulkan GPU
sub-phases (`worldLights` point-cube filtering, `portalView`, `ssaoDraw`, `smaaWeights`,
`feedbackDepthCopy`, `targetResolve`, and the 4th SMAA `normalize` copy pass) and removed
redundant GPU passes and texture lookups on Vulkan and OpenGL while keeping identical
visual output.

### 39.1 Changes

1. **Direct MSAA depth resolve into `_currentDepth` (Vulkan):**
   - `src/renderer/Vulkan/vk_Image.cpp`, `src/renderer/Vulkan/vk_GuiExecutor.cpp`.
   - Enabled `VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT` and full depth+stencil
     attachment views on 2D single-layer depth copy targets (`VK_Image_MakeDepthCopyTarget`),
     and resolved MSAA depth directly into the destination depth target in `VK_Exec_CopyRender`
     (`directDepthResolve`, gated by `!r_vkCopyResolveScratchReference`), eliminating the
     scratch depth resolve target and `vkCmdBlitImage` copy (`feedbackDepthCopy`
     `41.0 -> 0.0 us`).
2. **Zero-copy early world depth reuse & depth-only portal sky color masking (Vulkan):**
   - `src/renderer/Vulkan/vk_GuiExecutor.cpp`, `src/renderer/Vulkan/vk_PostProcess.cpp`.
   - Masked color writes (`colorWriteOff = true`, `GLS_COLORMASK | GLS_ALPHAMASK`) during
     `VK_Exec_FillDepthSurface` and `VK_Exec_DrawWorldDepth` so the early world-depth
     prepass skips unused RGBA16F color traffic, and added `r_vkReuseEarlyWorldDepth`
     (default `1`) so full-framebuffer views sample `vkPostScene.earlyWorldDepth` directly
     for both `VK_Post_DrawSkyMask` and SSAO instead of blitting into `_vkSSAOWorldDepth`
     (`portalView` `489.6 -> 367.1 us` Ultra, `432.8 -> 301.0 us` Quality).
3. **Direct single-sample forward render & 3-pass SMAA ping-pong (OpenGL & Vulkan):**
   - `src/game/Game_render.cpp`, `content/baseoq4/pak0/materials/postprocess_openq4.mtr`,
     `content/baseoq4/pak0/glprogs/smaa_{edge,weights,blend}.fs`,
     `src/renderer/Vulkan/shaders/material_smaa_{edge,weights,blend}.frag`,
     `src/renderer/Vulkan/material_program_sources.json`,
     `src/renderer/Vulkan/vk_MaterialSourceSignatures.h`.
   - When `forwardRenderSamples <= 0` and `forwardRenderPassResolvedRT != NULL`, render
     directly into `forwardRenderPassResolvedRT` and skip the 1x -> 1x `ResolveMSAA` copy
     (eliminating `targetResolve` on Enhanced).
   - Swapped SMAA ping-pong targets to `edge -> _postProcessAlbedo0`,
     `weights -> _postProcessAlbedo1`, `blend -> _postProcessAlbedo0`, removing the
     4th full-screen `normalize` copy pass while keeping `_postProcessAlbedo2` as scene
     source and `_postProcessAlbedo0` as the final SMAA output.
   - Added an early `e.r == 0.0 && e.g == 0.0 -> discard;` in `smaa_weights` before offset
     setup, explicit `textureLod(..., 0.0)` across SMAA passes, deferred `offset1`/`offset2`
     after early discard in `smaa_edge`, and loop-hoisted `SearchX`/`SearchY` stepping while
     keeping `MaterialImageCoord` uniform orientation checks (`smaaWeights` `213.6 -> 101.2 us`
     Ultra, `126.3 -> 62.5 us` Quality; `smaaEdge` `44.1 -> 42.7 us` Ultra).
4. **Vectorized 4x `textureGather` point-light shadow filtering & explicit-LOD shadow/post shaders:**
   - `src/renderer/Vulkan/shaders/interaction_shadow_point.frag`,
     `src/renderer/Vulkan/shaders/interaction_shadow.frag`,
     `content/baseoq4/pak0/glprogs/shadow_interaction.fs`,
     `src/renderer/Vulkan/shaders/post_ssao.frag`,
     `src/renderer/Vulkan/shaders/post_bloom_{blur,composite}.frag`,
     `content/baseoq4/pak0/glprogs/bloom.fs`.
   - Replaced 16 per-texel cube compares (and 9 interior grid compares) in Vulkan
     `SamplePointShadowGrid` with 4x `textureGather(shadowRawMap, ..., 0)` (`PointShadowGatherQuad`)
     on interior 4x4 cube-face blocks (`worldLights` `2,330.4 -> 2,013.0 us` Ultra,
     `2,170.5 -> 1,692.5 us` Quality), kept OpenGL `shadow_point_interaction.fs` at its
     register-clean baseline, gated projected shadow `dFdx`/`dFdy` depth gradients by active
     cascade count on both backends, and applied `textureLod(..., 0.0)` + hoisted loop
     invariants in Vulkan `post_ssao.frag` (`ssaoDraw` `1,302.1 -> 1,132.7 us` Ultra,
     `410.2 -> 339.5 us` Quality) and Bloom (`abs(hdrPostGamma - 1.0) > 1.0e-4` guard).

### 39.2 Measured results (2560x1440, RTX 4060 Laptop)

`combat_airdefense1` (warm 12 s 720-degree combat sweep, 2560x1440; OpenGL rows compare
matched `nvoglv64` threaded-worker `thr=2` runs; comparing against section 38 `r3_final`
and pre-FPS-08 airdefense1 `base`):

| Backend & Preset | Base ms (fps) | Round 3 ms (fps) | Round 4 ms (fps) | Round 3 -> 4 | Base -> Round 4 | Round 4 p99 ms (1% low) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Vulkan Ultra | 7.74 (129.3) | 6.68 (149.6) | 6.01 (166.5) | -0.67 ms (+11.3%) | -1.73 ms (+28.8%) | 10.04 (99.6) |
| Vulkan Quality | 6.78 (147.4) | 4.93 (202.9) | 4.46 (224.4) | -0.47 ms (+10.6%) | -2.32 ms (+52.2%) | 7.87 (127.1) |
| Vulkan Enhanced | 5.41 (185.0) | 4.07 (245.8) | 3.99 (250.9) | -0.08 ms (+2.1%) | -1.42 ms (+35.6%) | 7.88 (126.9) |
| OpenGL Ultra | 7.23 (138.4) | 6.89 (145.2) | 6.65 (150.4) | -0.24 ms (+3.6%) | -0.58 ms (+8.7%) | 11.51 (86.9) |
| OpenGL Quality | 6.91 (144.8) | 5.33 (187.8) | 5.40 (185.3) | +0.07 ms (-1.3%) | -1.51 ms (+28.0%) | 9.88 (101.2) |
| OpenGL Enhanced | 4.54 (220.0) | 4.68 (213.6) | 4.50 (222.1) | -0.18 ms (+4.0%) | -0.04 ms (+1.0%) | 8.56 (116.8) |

Vulkan GPU phase breakdown (`r_vkGpuPhaseTimings`, Round 3 -> Round 4):

| Vulkan GPU Phase | Ultra (us) | Ultra delta | Quality (us) | Quality delta |
| --- | ---: | ---: | ---: | ---: |
| `worldView` (total) | 5,361.7 -> 4,786.9 | -574.8 us (-10.7%) | 3,981.8 -> 3,356.7 | -625.1 us (-15.7%) |
| `worldLights` | 2,330.4 -> 2,013.0 | -317.4 us (-13.6%) | 2,170.5 -> 1,692.5 | -478.0 us (-22.0%) |
| `ssaoDraw` | 1,302.1 -> 1,132.7 | -169.3 us (-13.0%) | 410.2 -> 339.5 | -70.7 us (-17.2%) |
| `portalView` | 489.6 -> 367.1 | -122.5 us (-25.0%) | 432.8 -> 301.0 | -131.8 us (-30.5%) |
| `smaaWeights` | 213.6 -> 101.2 | -112.3 us (-52.6%) | 126.3 -> 62.5 | -63.7 us (-50.5%) |
| `worldAmbientPost` | 302.4 -> 228.8 | -73.6 us (-24.3%) | 237.4 -> 164.2 | -73.2 us (-30.8%) |
| `feedbackDepthCopy` | 41.0 -> 0.0 | -41.0 us (-100.0%) | 39.8 -> 0.0 | -39.8 us (-100.0%) |
| `feedbackDepthResolve` | 78.8 -> 71.3 | -7.5 us (-9.5%) | 57.6 -> 39.1 | -18.5 us (-32.1%) |
| `smaaEdge` | 44.1 -> 42.7 | -1.5 us (-3.4%) | 37.9 -> 37.6 | -0.2 us (-0.6%) |
| `bloom` | 811.4 -> 807.3 | -4.0 us (-0.5%) | 730.7 -> 747.2 | +16.6 us (+2.3%) |

`effects_airdefense1` non-regression check (Quality, 2560x1440, 8 s): Vulkan Quality
improved further from 4.76 ms (210.0 fps) in Round 3 to **4.27 ms (233.9 fps, p99
7.04 ms / 142.1 fps)** (+11.4% over Round 3); OpenGL Quality improved from 5.14 ms to
**5.11 ms (195.8 fps, p99 9.43 ms / 106.1 fps)**.

### 39.3 Visual parity and qualification

- **Frozen same-tick pixel parity (`g_stopTime 1; ai_freeze 1; g_screenShake 0`, 2560x1440):**
  toggling all Round 1-4 comparison CVars (`r_deformedFrameTempCache`,
  `r_shadowOnlyDynamicModel`, `r_decalFrustumCull`, `r_decalColorCache`,
  `r_interactionDepthBounds`, plus `r_vkSSAODeferredNormal`, `r_vkReuseCurrentDepth`,
  `r_vkReuseEarlyWorldDepth`, and `r_vkCopyResolveScratchReference` with SSAO, Bloom,
  and SMAA Ultra active) produced `0 / 3,329,856` differing pixels (`max_delta = 0`)
  across all six captures on both OpenGL and Vulkan.
- **Automated checks passed:** `vk_shader_header_pin.py`,
  `vulkan_material_sources.py --check`, `performance_cvar_defaults.py`,
  `renderer_msaa_cvar_safety.py`, `renderer_vulkan_decal_compatibility.py`,
  `renderer_render_thread_contract.py`, `renderer_vulkan_world_interaction_compatibility.py`,
  `renderer_player_visibility.py`, `renderer_scaled_scene_presentation.py`,
  `renderer_classic_cinematic_post_domain.py`, `vk_temporal_resolve_shader_pin.py`,
  `ui_retained_hud_state.py`, `linux_arm64_source_portability.py`,
  `repository_path_portability.py`, and `roadmap_index_contract.py`.

## 40. An engine-wide robustness and optimisation round, 6 December 2026

Earlier hardening rounds (section 28 and the 3 December round) concentrated
on the renderers. This round read the parts they covered less closely: the
loaders, the framework and idlib, the GUI and retained interface code, the
network and server browser, the game code, the renderer front end and both
back ends. Seven read-only audits produced the leads. Each lead was checked
against the code, and its history where that mattered, before anything was
changed. Some were dropped or deferred at that stage; [40.10](#4010-left-for-later)
lists them. Nothing here changes a save or multiplayer wire format, or the
picture of a frame that drew correctly before.

### 40.1 Loaders and files

- **AAS files are checked before use.** Section counts are bounded at 4,194,304
  entries. The largest section in any of the 150 stock files is 55,676 (a
  faceIndex), so the bound only catches nonsense. Every `(` and `)` the parser
  expects is now checked, so a truncated file stops at once instead of spinning
  at end of file. Every cross-reference is validated before
  `FinishAreas` and the tactical pass read it: edge vertices, face planes (the
  odd plane of each pair included), edges and areas, area faces and clusters,
  node planes and children, portals, portal indexes and cluster portals
  (`idAASFileLocal::ValidateReferences`). Special reachabilities are linked
  before they are read, so a failed read frees them. Every stock AAS file in
  `pak001.pk4` and `pak002.pk4` passes an offline copy of the checks, with
  portal 0 and cluster 0 kept as the reserved entries they are.
- **Map `export` blocks** built their key names in a 1,024-byte stack buffer
  with `sprintf`. They use `idStr` now, and an export entity removed from the
  list is freed.
- **Material expressions** recursed without limit. Past 512 levels the
  material is defaulted with one warning.
- **Trace model cylinders and cones** checked their side count against limits
  that overflowed before the comparison. They are checked against the vertex,
  edge and polygon limits now.
- **A damaged `addon.conf`** that reads short is ignored with a warning instead
  of parsing an uninitialised buffer.

### 40.2 Framework and idlib

- **A config that runs itself**, or a `vstr` that runs itself without a
  `wait`, filled the command buffer as fast as it emptied it and hung the game
  for good. After 65,536 commands without a wait the rest of the buffer is
  dropped with a warning (`CMD_MAX_COMMANDS_PER_EXECUTE`).
- **Settings that cannot be saved** were retried on every frame: the whole
  serialisation, a temporary file, a flush and a failed rename, at frame rate
  on the main thread, with no message. After a failed write the frame loop
  waits five seconds before trying again, warns once, and says when a save
  succeeds again. Quit, shutdown and error paths still try every time.
  `WriteConfiguration` itself is unchanged.
- **`FatalError` off the main thread** ran the full shutdown on that thread.
  The shutdown waits for the job system and the render thread, one of which was
  making the call, so it waited forever. The error is now queued for the main
  thread, which raises it with the normal teardown, and the calling thread
  unwinds as `Error` does.
- **`va()` and `FloatArrayToString`** picked their ring slot with a plain
  `static int`, and the Vulkan executor calls `va()` on the render thread. The
  slot index is atomic now.

### 40.3 GUI and retained interface

- **GUI named events** that raise themselves, directly or through each other,
  recursed until the stack overflowed. Nesting is capped at 16, with 4,096
  events per outermost event, and the first few refusals are logged.
- **A retained HUD draw that failed** (an unmapped material, a refused
  presentation) failed again on the next frame. Each frame captured the whole
  HUD and then drew the stock HUD as well. The bridge now holds the stock HUD
  for a second after a failure before it tries again.
- **The multiplayer HUD's six key prompts** each scanned every key binding,
  every frame. They are looked up four times a second.
- **The SDL device class** (tablet, TV) is read once video is up. On Android
  each query is a JNI call, and the interface asked several times a frame.

### 40.4 Network and server browser

- **Match requests** forced a full match view to every client's reliable
  channel for each request, including refused ones. A burst of refused
  requests from one client could overflow everyone else's reliable queue and
  disconnect them. Only an operation that may have changed the match (applied,
  or handed to the adapter) forces a view now. A real change still raises the
  revision through the unforced comparison.
- **The historical one-byte ready toggle** skipped the 250 ms pacing the
  versioned ready operation has, and every toggle changed the session
  revision. It is paced the same way now (`RELIABLE_FLOOD_READY`).
- **The server browser refiltered the whole list for every reply.** That
  meant clearing the list widget and re-adding every visible row, which is
  quadratic in the number of servers. Once the list holds 64 servers, replies
  that arrive within 100 ms of the last pass share the next one. A short list
  still shows each reply at once.

### 40.5 Game code

- **Aim assistance after a quickload.** The target being followed and the last
  values written to the `in_aimAssist*` CVars survived `MapShutdown`, which
  resets those CVars. With the crosshair on a target, the first frame after a
  load computed the same values as the stale copy, wrote nothing, and left
  assistance off until the crosshair moved. Both are reset with the map now.
- **A `visualView` that is not a camera** was cast to one when a player start
  teleported the player. It is ignored with a warning now.
- **The cleared scripted depth of field** stayed active for the rest of the
  map, so every view read a dozen keys to blur nothing. It is put away once its
  fade-out ends.
- **Per-frame string work:**
  - The scope GUI check no longer builds a heap string on every weapon think.
  - The controller's trigger feel is classified once per weapon name instead
    of every frame.
  - `TouchTriggers` reads `useSimpleTriggerClip` once, not once per touching
    clip model.

### 40.6 Renderer front end

- **Wound and decal overlays leaked their index buffers.** Since overlays were
  marked as deformed on 4 December, `R_ReallyFreeStaticTriSurf` skipped their
  indexes, which only a packed MD5R surface had been allowed to release. The
  release now covers every deformed surface that allocated its own indexes
  (`numAllocedIndices > 0`). An overlay leaked a buffer each time it grew, each
  time it was hidden for a shadow-only pass and re-added, and when it was freed.
- **The interaction table is grown, not dropped.** It is sized once with 100
  spare entity and light slots. id's code dropped it on overflow ("we may want
  to resize this in the future if it turns out to be common"), after which every
  visible light walked each entity's interaction list, every view, for the rest
  of the map. The Awakening's m09 boss fight and m01 overflow it. It now grows
  by half and is refilled from the lights' interaction chains. The fallback
  above 256 MB is the old drop.
- **`FreeModel`** waits for a frame in flight on the render thread before it
  deletes a model, as the image and world paths already did.

### 40.7 OpenGL

- **The modern GL side pipeline cleared all 4,096 GPU-driven buckets** (a few
  megabytes) every frame. Each bucket is cleared as it is handed out, so the
  full clear did nothing.
- **Contexts without core DSA** (macOS, GLES, GL below 4.5) scanned the
  extension list for `GL_EXT_direct_state_access` on every texture bind the bind
  tracker missed. The answer is kept from the capability probe.
- **A modern executor that failed to start** after creating its objects (for
  example, on a driver that will not compile one of its shaders) ran the full
  shutdown. That also took down the GL state cache and the shadow planner,
  clustered lighting and atlas modules for the rest of the session, and the
  classic path uses them too. The state cache then reported one texture unit and
  refused binds above it. Those modules are brought back now
  (`R_ModernGLExecutor_FailInit`). An executor that is unavailable from the
  start already left them in that state.
- **The shadow planner's light list outlived the side pipeline.** Only a frame
  that runs the side pipeline rebuilds the list, and the list holds that frame's
  light addresses. Once the pipeline went idle, the classic shadow-map update
  order kept matching those addresses against recycled frame memory. A stale
  fairness boost went to whichever light landed there, and `gfxInfo` read
  through the old addresses too. The first idle frame drops the list now
  (`R_ModernShadowPlanner_ForgetFrame`).

### 40.8 Vulkan

- **Projected shadow cache updates were discarded.** Since 3 December, an
  update leaves its tile shader read-only, ready to be sampled where it lives,
  unless the light's other pass copied it in the same view. Publication still
  accepted only the transfer-source layout, so most updates were cleared at the
  end of the view and those lights re-rendered their maps every frame. It
  accepts both resting layouts now (`VK_ShadowMap_ProjectedEntryHoldsContent`).
  This never shipped in a release.
- **The swapchain image's first barrier** started at the top of the pipe. The
  submission waits on the acquire semaphore at colour-attachment output, so the
  layout change could run before the display had released the image. It starts
  at colour-attachment output now, as the HDR output path's barrier already
  did.
- **A sampler refresh** that resolves to the sampler an image already has
  (for example a LOD-bias or anisotropy change that does not apply to it) no
  longer gives the image a new generation, which dropped every cached
  descriptor for it.

### 40.9 What was exercised

- **Both renderers.** Air Defense 1 was loaded on OpenGL and Vulkan,
  headless, before and after the round. The logs are clean: every AAS size
  loads, the configuration is written and read back, and there are no new
  warnings.
- **Interaction table.** 250 lights were spawned into Air Defense 1. The table
  grew to 1,491 entities by 934 lights and the map ran on with no table error.
- **Multiplayer.** A listen server on q4dm1 with two bots reached play with no
  new warnings.
- **Shadow plan after the side pipeline.** On OpenGL, Air Defense 1 ran with
  the shadow-map report on, which plans five lights, and then off. The idle
  frames report no descriptors, and `gfxInfo` no longer prints lights from the
  last active frame.
- **Static checks.** These tests were run:
  - the 242 CI tests that read the changed files;
  - the 84 that read the files changed afterwards;
  - the 16 that read the OpenGL files changed last.

  The one runtime test among the 16 refused the unstaged `.install` tree, as
  its guard should. Six contracts were updated or respected:
  - `renderer_vulkan_shadow_compatibility.py` now requires the shared
    resting-layout check.
  - `renderer_vulkan_md5r_compatibility.py` now requires the general
    owned-index release.
  - The settings harnesses compile `WriteConfiguration`, which kept its
    signature and body.
  - The scope harness's minimal `idStr` shaped the scope check.
  - The server-browser harness expects each reply at once, which set the
    64-server threshold.
  - An Awakening contract pins the master pitch and roll lookup order, so that
    hoist was dropped.
- **Not reached at run time:**
  - Vulkan projected shadow caching. No projected shadow-map light came up in
    the headless views, so that fix was only read.
  - The off-main-thread fatal path, the AAS rejections and the command-buffer
    cap. These need malformed input.
  - A modern GL executor that fails to start. The driver here starts it.

### 40.10 Left for later

- Recursion in the parser's macro string concatenation (needs a malformed
  macro chain).
- Per-command private-CVar scan (`CommandContainsPrivateCVar`, about 10 to
  20 ms over a full config).
- `idStrPool`'s fixed 1,024 buckets.
- A `std::string` per captured HUD primitive.
- Spawn-argument lookups that run once per think.
- The classic hook's per-frame model and decl lookups while it is out.
- `ImageFromFile`'s render-thread sync before its lookup (opt-in render thread
  only).
- Per-frame `glGet` state queries and deferred-sampler uniform lookups on the
  opt-in modern GL paths.
- Fog-light register evaluation on every portal visit (lead 28.6).
- Four lower-priority Vulkan leads.

## 41. Cross-backend render-state overhead & OpenGL DoF GPU timing (VK-06 / FPS-08 / REN-12), 9 December 2026

Closed three §28.6 per-frame state-churn leads across OpenGL and Vulkan alongside
section 21's OpenGL DoF pass timer:

1. **OpenGL persistent copy-target FBO cache (`src/renderer/Image_load.cpp`, `src/renderer/OpenGL/gl_Image.cpp`).**
   Replaced the single attach/detach `r_copyFramebufferFbo` / `r_copyDepthbufferFbo`
   FBOs with 16-slot color and 8-slot depth persistent caches (`R_BindCachedCopyFBO`),
   eliminating per-copy `glFramebufferTexture2D` reattachment and driver FBO completeness
   revalidation across `CopyFramebuffer` and `CopyDepthbuffer` (3–13 copies/frame).
   `idImage::PurgeImage()` invalidates any cached slot before `glDeleteTextures`, and
   `R_PurgeFramebufferCopyFBOs()` tears down cleanly on `vid_restart` (`0` GL errors
   across post-`vid_restart` captures).
2. **OpenGL zero-copy brightness-only display mapping (`src/renderer/draw_common.cpp`).**
   In `RB_ApplyColorMappingsToBackBuffer()`, when `|r_gamma - 1.0| <= 0.0001` and
   `r_brightness <= 2.0`, scales RGB directly in-place onto the default backbuffer with
   one blended fullscreen quad (`GLS_ALPHAMASK` preserving alpha), eliminating the
   full-window `RGBA16F` `CopyFramebuffer` and GLSL copy pass completely. Verified on
   `game/airdefense1` (`r_ignoreGLErrors 0`, `0` GL errors) against the GLSL copy path
   (`r_gamma 1.0002`): `brightness 0.65` (`maxDiff 1`, `meanDiff 0.0820`, `0.0000% > 1`),
   `brightness 1.45` (`maxDiff 1`, `meanDiff 0.0579`, `0.0000% > 1`), and `brightness 1.80`
   (`maxDiff 1`, `meanDiff 0.0050`, `0.0000% > 1`).
3. **Vulkan executor vertex/index and ambient pipeline/set-0 bind deduplication (`src/renderer/Vulkan/vk_GuiExecutor.cpp`).**
   Added per-command-buffer vertex/index buffer bind tracking (`VK_Exec_CmdBindVertexBuffer`
   / `VK_Exec_CmdBindIndexBuffer`, reset at main-rendering begin/end/suspend) and a scoped
   ambient stage bind cache across `VK_Exec_DrawAmbientStages` (deduplicating redundant
   `vkCmdBindPipeline`, `vkCmdBindDescriptorSets(set 0)`, `vkCmdSetDepthCompareOp`, and
   `vkCmdSetDepthWriteEnable` while resetting on PBR environment draws, authored `newStage`
   passes, and `_currentRender` captures). Measured with `r_vkValidation 1` (`0` validation
   errors) and `r_vkResourceProfile 1` (`rendererVulkanMemoryInfo`) over 30 frames per map:

| Map (30 frames, `r_vkValidation 1`) | Ambient pipeline binds skipped | Ambient set-0 binds skipped | Exact VB / IB binds skipped | Validation errors |
| --- | ---: | ---: | ---: | ---: |
| `game/airdefense1` | 1,230 / 2,280 (53.9%) | 480 / 2,280 (21.1%) | 720 / 330 | 0 |
| `game/hub2` | 600 / 1,050 (57.1%) | 150 / 1,050 (14.3%) | 0 / 0 | 0 |
| `game/convoy1` | 1,290 / 2,610 (49.4%) | 120 / 2,610 (4.6%) | 240 / 390 | 0 |

4. **OpenGL `GL_TIMESTAMP` DoF GPU timer ring (`r_dofProfile`)**: see section 21 above.

## 42. Render-thread `glConfig` repair, snapshot vertex deduplication, and HF-07 1440p floor (REN-07 / HF-07), 9 December 2026

1. **Vulkan render-thread `thread_local glConfig` handoff repair (`src/renderer/Vulkan/vk_RenderThread.cpp`).**
   Commit `2af852fcf` (2 December) removed `rt_config = glConfig;` / `glConfig = rt_config;`,
   leaving the worker thread's `thread_local glConfig.isInitialized == false` so
   `RB_ExecuteBackEndCommands` silently returned with `0` Vulkan submissions in both
   `r_vkRenderThread 1` and `2`. Restored the mutex-guarded `rt_config` snapshot handoff
   (verified `60/60` real Vulkan frame submissions per mode, `r_vkValidation 1` `0` errors)
   and tightened `tools/tests/renderer_render_thread_runtime.py` to start `glConfig`
   uninitialized (`width=0, isInitialized=false`) and assert both propagation and
   main-thread overlap isolation.
2. **`FrameSnapshot` `verts -> ambientCache` deduplication & Mode 2 `VK_StaticGeo` residency (`FrameSnapshot.cpp`, `FrameSnapshotRetain.h`, `VertexCache.h/.cpp`, `vk_GuiExecutor.cpp`).**
   Audited every Vulkan and shared-domain reader of `tri->verts`, then updated
   `viewSnapshot_t::Geometry()` to freeze `copy->ambientCache` first and alias
   `copy->verts = static_cast<idDrawVert *>(copy->ambientCache->virtMem)` when
   `!frontEndStreams && !gpuSkinningDeferred && !R_TriHasPrimBatchMesh` (eliminating
   double static vertex `memcmp`/retention and double dynamic vertex frame-arena copies).
   Carried the opaque original header address (`vertCache_t::snapshotSource`, never
   dereferenced by the worker) on never-rewritten (`nextRefusals == 1`) static `TAG_USED`
   snapshots so `VK_StaticGeo_VertexOffset` / `VK_StaticGeo_VolumeVertexOffset` remain
   resident in Mode 2 (`r_vkStaticGeometry 2` verified `1,704` draws / `17.9 MB`, `0`
   mismatches, `0` validation errors).

| Metric (`r_vkRenderThread 2`, 1280×720 Quality `airdefense1`, quiet host) | Before (real render) | After | Delta |
| --- | ---: | ---: | ---: |
| Mode 2 mean frame time (Mode 0: `2.521 ms`, Mode 1: `2.144 ms`) | 2.670 ms | 2.257 ms | -0.413 ms (-15.5%) |
| Mode 2 p50 / p99 frame time | 2.55 / 4.90 ms | 2.10 / 4.50 ms | -17.6% / -8.2% |
| Snapshot CPU time / frame (`cpuUs`) | 1,004.3 us | 728.4 us | -27.5% |
| Snapshot thread work / frame (`cycles`) | 2.879 M | 2.084 M | -27.6% |
| Copied bytes / frame | 2.456 MB | 1.352 MB | -45.0% |
| Retained static vertex bytes / frame | 2.886 MB | 1.534 MB | -46.9% |
| Retained snapshot cache max (`index + vertex`) | 5.315 MB (1,453) | 3.418 MB (1,221) | -35.7% (`vEnt 378 -> 201`) |
| Mode 2 Vulkan ring vertex traffic (60 frames) | 191.4 MB (`0` hits) | 74.5 MB (`10,316` hits) | -61.1% |

3. **Native 2560×1440 fullscreen Quality `HF-07` qualification (`tools/tests/airdefense_performance.py`, RTX 4060 Laptop, quiet host):**

| Configuration (`2560x1440` Quality, 720° sweep, `p99 <= 6.67 ms` gate) | Mean FPS | p99 (ms) | Max (ms) | Gate |
| --- | ---: | ---: | ---: | --- |
| Vulkan Mode 0 (default, single run) | 231.69 | 5.85 | 8.60 | PASS |
| Vulkan Mode 0 (default, `--runs 3` #1 / #2 / #3) | 228.43 / 225.05 / 232.66 | 6.45 / 6.55 / 6.50 | 11.71 / 8.93 / 10.74 | PASS (3/3) |
| Vulkan Mode 1 (`r_vkRenderThread 1`) | 229.04 | 6.65 | 9.05 | PASS |
| Vulkan Mode 2 (`r_vkRenderThread 2`) | 228.94 | 7.15 | 10.29 | MISS (+0.48 ms) |
| OpenGL Quality | 190.68 | 9.30 | 13.55 | MISS (+2.63 ms) |

## 43. Vulkan hierarchical state cache, persistent dirty-rect shadow compose & VK-06 closure (VK-06), 11 December 2026

1. **Five-level hierarchical state/descriptor cache (`src/renderer/Vulkan/VulkanStateCache.h`, `r_vkStateCache`, default `1`).**
   Extended bind deduplication across `view -> light -> space -> material -> stage` scopes covering graphics pipelines, compatible descriptor-set prefixes (`0..5`), per-material image-descriptor memoization (`VK_Exec_ImageDescriptorMemoized`), viewport/scissor/cull/winding/depth/depth-bias/depth-bounds state, and independent `FRONT`/`BACK` stencil state across both classic and shared-domain (`r_rendererShared* 1`) executors. Over 90-frame Quality `2560x1440` windows (`r_vkResourceProfile 1`), skips `71.8–85.1%` of pipeline binds, `80.1–93.0%` of dynamic state calls, `22.8–29.8%` of descriptor binds (`31,706–107,185` descriptor sets), and `35.8–39.8%` of image hash lookups (`43,549–122,090` memo hits), with **0 / 2,073,600 differing pixels** across `airdefense1`, `hub2`, and `convoy1` (classic and shared-domain).
2. **Persistent dirty-rect composed projected shadow tiles (`src/renderer/Vulkan/vk_ShadowMap.cpp`, `r_vkShadowComposeDirtyRect`, default `1`).**
   Replaced per-frame full-tile depth copies for cached projected passes with dynamic casters by a bounded 8-tile persistent pool (`VK_SHADOW_MAX_COMPOSE_TILES`) seeded once from the static projected cache and restored via batched `vkCmdCopyImage2` over only the padded (`±8 px`) dirty bounding rectangles modified by the previous frame's dynamic casters, with hardware `vkCmdSetScissor` clamped to the active dirty rect. At Quality `2048x2048` (`r_shadowMapProjectedCSM 0`), `game/hub2` restores `488–575K` of `4.19M` texels (**86.3–88.4% saved**; up to **94.3%**), dropping `shadowCache` GPU time **8.4x** (`135 -> 16 us`, total shadow GPU `0.27 -> 0.16 ms`) and full-frame GPU time by `-136 us` on `hub2` and `-122 us` on `convoy1` with zero dynamic shadow ghosts (`D32_SFLOAT` copy format was tested and rejected at `1.70 vs 1.59 ms`).
3. **Static index & shadow-volume stream reconciliation (`r_vkStaticGeometry 1`):**
   Re-verified `63.6%` (`3.38 MB/frame`) ring-traffic reduction on `airdefense1` (`indexBytes -76.3%`, `vertexStreamBytes -62.0%`, `56,445` verify hits with `0` mismatches) and `76.2%` static-geometry hit share on `convoy1` within a bounded `3.3–3.8 MiB` resident pool.
4. **Paired visible-windowed `ABCD-DCBA` & live ABBA Quality `2560x1440` tails (RTX 4060 `591.74`, `0/0/0 -> 1/1/1`):**
   - `game/airdefense1`: back-end submit `p50` `7,459 -> 5,628 us` (`-24.5%`), GPU `p50/p99` `3,722/3,903 -> 3,320/3,341 us` (`-10.8% / -14.4%`); live ABBA presented `p50/p99` `7.97/18.63 -> 7.07/17.36 ms` (`-11.3% / -6.8%`).
   - `game/hub2`: back-end submit `p50` `3,037 -> 2,759 us` (`-9.2%`), GPU `p50/p99` `4,057/4,649 -> 3,922/4,506 us` (`-135 / -143 us`), presented `p95` `30.12 -> 21.87 ms` (`-27.4%`).
   - `game/convoy1`: back-end submit `p50` `7,989 -> 5,718 us` (`-28.4%`), CPU `p50` `14,074 -> 11,688 us` (`-17.0%`), GPU `p50/p99` `4,753/4,785 -> 4,642/4,658 us` (`-111 / -127 us`), presented `p50/p95/p99` `15.85/29.52/41.30 -> 12.72/23.76/29.43 ms` (`-19.8% / -19.5% / -28.7%`).
   - Verified `0` `r_vkValidation 1` errors/warnings on NVIDIA RTX 4060 (`591.74`) and Intel Iris Xe (`101.5590`) including `vid_restart` and shared-domain toggles, SP/MP HDR regression pass (`renderer_vulkan_hdr_gameplay.py`), and native unit tests (`renderer_vulkan_state_cache.py`); see [vulkan-resource-profiling.md](vulkan-resource-profiling.md#hierarchical-state-cache-dirty-rect-shadow-compose--vk-06-closure-11-december-2026).


## 44. A week-long robustness, correctness and efficiency review, 12 December 2026

Every commit from 5 to 12 December (`526ea6ab0..0416c1e5a`, 160 commits over 1,325 files) was reviewed for robustness, correctness and efficiency, and each finding was checked by a second, adversarial reviewer before anything was changed. Of 437 findings, 11 were refuted, 41 were left as deliberate or not worth changing, and 383 went to fixing. 355 are fixed, 16 partly, 1 was already fixed and 11 are deferred to owner decisions (see 44.6). A second pass applied changes one fix needed in another area's files, closed reviewer follow-ups and cleared GCC 13 warnings on lines new in the window.

### 44.1 Files, saves and storage (Windows non-ASCII profiles)

- Engine paths on Windows are ANSI code page text; several new boundaries treated them as UTF-8. Durable writes (settings, journal, checkpoints), save moves, the multi-view demo library, the video encoder, the level-load cache writer and the Game Options storage tools now decode the ANSI code page, use the narrow `std::filesystem::path` constructor and catch filesystem exceptions, so a profile such as `C:\Users\José` no longer makes Clear Cache, saves or settings writes fail or terminate the game. Folder-picker results are converted back to the code page and refused when they cannot be represented. DBCS trail bytes (cp932/936/949/950) are no longer rewritten as separators.
- Game Options no longer walks the whole cache on every refresh: the measured size is cached and re-measured when the page opens and after Clear Cache, which now also covers the `generated/` tree 0.15.0 left under the save folder.
- Recommendation for the owner: a UTF-8 `activeCodePage` application manifest would remove this class of problem, but changes every narrow path API at once.

### 44.2 Input, console and multiplayer

- Default binds work again on non-Latin and German layouts: physical keys whose layout keycode has no ASCII meaning map by scancode to the US key (as in 0.15.0); text input is unchanged.
- Remote-admin Apply no longer joins its settings with `;` into one rcon line (the server ran it as a single command, so the first setting swallowed the rest). The client sends one validated `serverAdminApply` request, offered only when the server advertises `si_uiTargetProtocol` 4 or later; an older 0.16 development server gets a localized "Server update required." and nothing is sent. The server also orders rcon redirect output and command execution correctly.
- One-time config migrations bring 0.15.0 values forward: `g_simpleItems` absorbs `g_mpFlatOpponentWeapons` (`g_simpleItemsStylesMigrated`), and the retuned volumetric defaults and `com_levelLoadPreloadMaxEntries` move only when a config still holds the exact 0.15.0 values (`com_releaseDefaultsMigrated`).

### 44.3 Renderer (OpenGL, Vulkan, ray tracing)

- The three items left open by the 7 December review are fixed: light-grid images load under `r_vkRenderThread 1`, borrowed tri-surface index and silhouette blocks are never freed by the borrower (native ownership test added), and raw GL framebuffer binds keep the state cache in step.
- Deformed surfaces now carry real bounds, so cascade rejection no longer culls them wrongly; freed lights forget their adaptive shadow tier before the handle is reused.
- Vulkan: the RT cinematic pre-pass shares the executor's residency record (no stale or duplicate uploads), optional light-grid and irradiance-cache pipelines are checked by every consumer, shadow-ray self-exclusion matches the G-buffer for `noSelfShadow` entities and the view weapon, the blue-noise table is generated once per module (about 85 ms saved per RT init), depth images request `TRANSFER_SRC` only where the device supports it, and async pipeline warm-up is cancelled before the join at shutdown.
- `RunParallelFor` raises a worker failure once every worker has stopped and keeps the loading screen alive while it drains; its callers release batch handles and purge half-finished models on that error.

### 44.4 Game, camera rigs and AI

- Camera rigs present as a sampled alternate view, so rig playback above the tic rate no longer judders, and authored cuts reset temporal history.
- Monsters no longer chase a multiplayer player's stale spawn-time AAS location; AI, bot, Horde and physics fixes keep retail behaviour where a change was accidental.

### 44.5 Apple mobile, build and CI

- The iOS/visionOS build compiles and links (Meson Objective-C++ arguments, C++ standard, C linkage); render resolution is written as a percent; the engine thread holds the POSIX main-thread identity while SDL pumping, windows and the clipboard stay on the UIKit thread; `openq4://continue` loads the newest save through a registered `loadNewestGame` command.
- CI self-tests for the Apple bundle and IPA tools run in Commit Validation and Push Verification.

### 44.6 Verification and left for later

- Verification: MSVC debug build of every target, Linux GCC 13 build, native Meson tests, the Python contract sweep and regenerated SPIR-V headers (`vk_shader_header_pin.py`). Apple sources were reviewed but not compiled; a hosted `macos-15` run of `apple-mobile-build.yml` is still needed.
- Left for later (owner decisions): `r_screenshotFormat` 0.15.0 configs keep TGA; render-thread sampler-state writes in the opt-in `r_vkRenderThread` modes (serialise them or split lookup identity from live sampler state); the VR profile hold time and desktop baseline after an in-VR engine reload; the Apple workflow push trigger; full-restart window preservation on iOS; a UTF-8 code page manifest on Windows. Runtime checks that need hardware (non-Latin keyboards, VR headsets, iOS devices, HDR displays) remain open.

## 45. Weapon scope cold/warm optimization & cross-engine efficiency round, 15 December 2026

An optimization, bug-fix, and refinement round focused on eliminating cold-start and steady-state framerate drops when opening retained weapon scopes (Machinegun, Railgun, Nailgun, and vehicle scopes) alongside targeted renderer, game/BSE, collision, audio, and framework optimizations (zero SP savegame or MP wire/demo format changes).

### 45.1 Weapon scope & retained UI pipeline optimizations

1. **Analytical vector tessellation & gradient fast paths (`src/ui/retained/Vector.cpp`, `src/ui/retained/Document.{h,cpp}`, `tools/ui/build_retained_scopes.py`, `content/baseoq4/pak0/guis/weapons/nailgun_scope.rui`):**
   - Added exact piecewise-linear `PaintType::Diamond` evaluation (quadrant/stop early-outs, zero `hypot`), precomputed radial/linear gradient stop tables with `lowConstStop`/`highConstStop` constant-color early-outs, direct `PaintType::Solid` rectangle emit, convex 3/4-vertex `libtess2` bypass in `Fill()`, and O(N) `Coverage::Emit`.
   - Added analytical concentric polar ring tessellation (`EmitRadialRect`) with angular sector culling (`[sectorStart, sectorCount]`) and min-step-8 power-of-2 dyadic interior tiling (< `0.5/255` error), cutting `focus-feather` geometry from **39,818 → 2,888** vertices on Machinegun and **40,777 → 2,536** vertices on Nailgun in under `1.05 ms` and isolating static Nailgun haze into `outer-haze-still`.
2. **Compact 16-byte vertex cache & async background scope warming (`src/ui/retained/VectorCompile.h`, `src/ui/retained/VectorElement.{h,cpp}`, `src/ui/UserInterfaceRetained.{h,cpp}`, `src/game/gamesys/RetainedScope.h`, `src/game/Game_local.cpp`, `src/game/Weapon.{h,cpp}`, `src/framework/Session.cpp`):**
   - Replaced 48-byte `VectorVertex` storage with 16-byte `PackedVectorVertex` (`float x, y; uint16_t r, g, b, a`) inside a process-wide thread-safe 64 MiB LRU `SharedMeshCache` (purged on `ui_antialias` change), shrinking all three scopes combined from **41.8 MiB → 15.5 MiB** and eliminating per-view recompilation.
   - Prefetched gameplay scope documents into `parsedDocumentCache` in both SP and MP and launched asynchronous background warming (`UI_RetainedWarmGameplayScopes`) on worker threads via transient warm views (destroyed on completion) so cold first-zoom hits the warm mesh cache.
   - Standalone unwarmed CPU benchmark (`openq4-retained-ui-benchmark --scope ... 30 2560 1440`): Machinegun `cold_vector_compile_ms` `40.2 → 33.1 ms` (`held_kb` `35.0 → 26.1 MB`, `-25.5%`), Railgun `50.3 → 30.6 ms` (`-39.2%`, `51.0 → 38.1 MB`, `-25.3%`), Nailgun `73.6 → 41.6 ms` (`-43.5%`, `64.5 → 52.9 MB`, `-18.0%`).
3. **Direct quarter/half-resolution masked backdrop blur & single-pass shader precache (`content/baseoq4/pak0/glprogs/glsl/retained_blur.glslfp`, `src/renderer/BuiltinModelPreviewShader.h`, `src/renderer/MaterialProgramSource.cpp`, `src/renderer/Material.cpp`, `src/renderer/draw_arb2.cpp`, `src/ui/retained/Runtime.{h,cpp}`, `src/ui/RetainedUI.cpp`):**
   - Added a built-in `_retained/blurMaskedResolve` shader (aperture `discard` for `alpha < 1/510`) and `_retainedBlur/quarter{Down,H,V}` + `_retainedBlurMasked{Q,H}/<slot>` materials with a 4×4 box prefilter in `retained_blur.glslfp`.
   - Enabled `SoftenBackdropMaskedDirect` at quarter resolution (`Max(1, (W+2)/4)` × `Max(1, (H+2)/4)`, `sigma >= 10`, any viewport `>= 16×16` including non-multiple-of-4 windowed viewports such as `2538×1312`) and half resolution (`6 <= sigma < 10`) with deferred masked backdrop forwarding (`L2 → L1` before `InvalidateFrame()`), immediate first-frame layer caching on non-warming views (`AllowImmediateLayerCache() = !warming` eliminating the Frame 2 re-draw spike), and stale-slot reclamation.
   - Replaced transient GLSL precache stages in `draw_arb2.cpp` with persistent shareable `precachedRetainedStages[2]` (`glslProgramShareable = true`) and wired Vulkan async pipeline warm-up (`VK_GuiExecutor_StartAsyncPipelineWarmup`) for `glsl/retained_blur.glsl` and `_retained/blurMaskedResolve`, eliminating cold first-zoom shader compilation on both APIs.

### 45.2 Quiet-machine 2560×1440 (`2538×1312` client) weapon scope benchmarks

Measured on `game/airdefense1` (NVIDIA RTX 4060 Laptop `591.74`, quiet host, `r_multiSamples 0`, `ui_retained 1`, frozen world with live per-frame yaw/lock reticle updates) against baseline `f51206fba`:

| OpenGL `2560x1440` (`2538x1312` client) | Baseline (`f51206fba`) | Candidate | Delta |
| --- | ---: | ---: | ---: |
| Unzoomed `drawMs` mean / p99 | 5.587 / 10.301 ms | 6.083 / 8.449 ms | +0.496 / -1.852 ms |
| **Machinegun** cold peak `drawMs` (`totalMs`) | 60.98 (75.53) ms | **26.24** (40.53) ms | **-57.0%** (-46.3%) |
| Machinegun Frame 2 `drawMs` | 16.50 ms | **6.22 ms** | **-62.3%** |
| Machinegun warm `drawMs` mean / p99 | 7.150 / 15.264 ms | **5.736 / 7.864 ms** | **-19.8% / -48.5%** |
| Machinegun scope UI CPU / verts | 1.086 ms / 39,818 | **0.212 ms / 96** | **-80.5% / -99.8%** |
| **Railgun** cold peak `drawMs` (`totalMs`) | 93.89 (107.13) ms | **50.20** (63.24) ms | **-46.5%** (-41.0%) |
| Railgun Frame 2 `drawMs` | 19.39 ms | **6.14 ms** | **-68.3%** |
| Railgun warm `drawMs` mean / p99 | 8.605 / 16.924 ms | **5.639 / 7.829 ms** | **-34.5% / -53.7%** |
| Railgun scope UI CPU / verts | 1.611 ms / 54,753 | **0.255 ms / 4,928** | **-84.2% / -91.0%** |
| **Nailgun** cold peak `drawMs` (`totalMs`) | 86.87 (99.24) ms | **42.85** (55.58) ms | **-50.7%** (-44.0%) |
| Nailgun Frame 2 `drawMs` | 24.44 ms | **4.86 ms** | **-80.1%** |
| Nailgun warm `drawMs` mean / p99 | 7.973 / 15.619 ms | **5.308 / 7.104 ms** | **-33.4% / -54.5%** |
| Nailgun scope UI CPU / verts | 1.347 ms / 64,545 | **0.317 ms / 1,590** | **-76.5% / -97.5%** |
| Live weapon switch + zoom peak `drawMs` (`totalMs`) | 34.36 (45.41) ms | **17.27** (26.54) ms | **-49.7%** (-41.6%) |

| Vulkan `2560x1440` (`2538x1312` client) | Baseline (`f51206fba`) | Candidate | Delta |
| --- | ---: | ---: | ---: |
| Unzoomed `drawMs` mean / p99 | 3.333 / 6.949 ms | **2.792 / 4.236 ms** | **-16.2% / -39.0%** |
| **Machinegun** cold peak `drawMs` (`totalMs`) | 173.28 (189.52) ms | **15.18** (30.09) ms | **-91.2%** (-84.1%) |
| Machinegun Frame 2 `drawMs` | 13.13 ms | **2.17 ms** | **-83.5%** |
| Machinegun warm `drawMs` mean / p99 | 6.039 / 23.248 ms | **2.737 / 4.263 ms** | **-54.7% / -81.7%** |
| Machinegun scope UI CPU / verts | 1.721 ms / 39,818 | **0.194 ms / 96** | **-88.7% / -99.8%** |
| **Railgun** cold peak `drawMs` (`totalMs`) | 104.50 (120.44) ms | **45.26** (57.92) ms | **-56.7%** (-51.9%) |
| Railgun Frame 2 `drawMs` | 22.51 ms | **3.42 ms** | **-84.8%** |
| Railgun warm `drawMs` mean / p99 | 8.475 / 19.459 ms | **3.160 / 4.919 ms** | **-62.7% / -74.7%** |
| Railgun scope UI CPU / verts | 2.601 ms / 54,753 | **0.271 ms / 4,928** | **-89.6% / -91.0%** |
| **Nailgun** cold peak `drawMs` (`totalMs`) | 107.26 (123.50) ms | **38.24** (52.23) ms | **-64.3%** (-57.7%) |
| Nailgun Frame 2 `drawMs` | 29.31 ms | **2.86 ms** | **-90.2%** |
| Nailgun warm `drawMs` mean / p99 | 8.410 / 22.880 ms | **2.798 / 4.155 ms** | **-66.7% / -81.8%** |
| Nailgun scope UI CPU / verts | 2.574 ms / 64,545 | **0.288 ms / 1,590** | **-88.8% / -97.5%** |

All three scopes verified `direct_masks_mean: 1.0`, `backdrop_fallbacks: 0`, and visual split-frame parity on both OpenGL and Vulkan (razor-sharp central aperture, smooth concentric peripheral blur, zero banding or seam artifacts).

### 45.3 Cross-engine renderer, game, collision, sound & framework optimizations

- **Vulkan & OpenGL renderers (`vk_Backend.cpp`, `vk_GuiExecutor.cpp`, `vk_Image.cpp`, `vk_ShadowMap.cpp`, `vk_RenderThread.cpp`, `gl_RenderTexture.cpp`, `ModernGLExecutor.cpp`, `RenderWorld.cpp`, `ImageManager.cpp`, `Material.cpp`):** fused `RC_SET_RENDERTEXTURE` + `RC_CLEAR_RENDERTARGET`/`RC_COPY_RENDER` into single dynamic-rendering `LOAD_OP_CLEAR` transitions; routed `idImage::SubImageUpload` through the persistent staging ring instead of per-upload transient VMA buffers; fast-pathed `VK_Exec_UploadTriGeometry`; throttled `VK_ShadowMap_PublishLiveVramSample` to every 30 frames; made `R_RenderThread_OnRenderThread` lock-free; cached `configuredDrawBuffers` in `idRenderTexture::MakeCurrent`; skipped `UpdateForcedAmbientLight` work when `r_forceAmbient <= 0`; added hash lookup to `idImageManager::ScratchImage`; added constant-op folding and evaluation fast paths in `idMaterial`.
- **Game, BSE, physics, HUD & bots (`BSE*.cpp`, `Player.cpp`, `PlayerView.cpp`, `Subtitles.inl`, `Weapon{Railgun,Nailgun}.cpp`, `VehicleParts.cpp`, `Clip.cpp`, `Entity.cpp`, `Bot*.cpp`, `AAS_tactical.cpp`):** added dirty-state gating across player HUD, input overlay, zoom GUI, railgun/nailgun scopes, vehicle cursor GUIs, and subtitle layout (`SubtitleState.h`/`Subtitles.inl`); cached liquid-overlay materials and bot control-zone triggers; optimized BSE emitter/owner updates and `rvElectricityParticle`; streamlined `idClip::Contents` and `idEntity::TouchTriggers`.
- **Framework, collision, sound, allocator & UI state (`CollisionModel_*.cpp`, `snd_emitter.cpp`, `Heap.cpp`, `Dict.cpp`, `Parser.cpp`, `PrivateCommand.h`, `CVarSystem.cpp`, `DeclManager.cpp`, `ParallelJobSystem.cpp`, `UserInterface.cpp`, `retained/State.cpp`):** switched CM `checkcount` to `uint32_t` with wraparound reset (`AdvanceCheckCount`), deferred `CM_ResolveMaterialType` to the winning hit polygon, and split `ContentsTrmVolume` out of line from point-contents checks; cached per-emitter liquid-submersion queries in `idSoundEmitterLocal::Update`; added unchanged-value fast path in `idDict::Set` and incremental state diffing in `retained/State.cpp`; guarded `idParser::ReadDefineParms` against recursive macro blowups (`TOKEN_FL_RECURSIVE_DEFINE` + `MAX_MACRO_EXPANSIONS`); reduced private-CVar scan passes; hashed `FindLoadedDeclFile`; reduced job-system wakeups to match promoted work; and aligned per-module memory-stat counters.
- **Verification:** all 15 targeted Meson suites (`openq4-ui-scope-paint-{machinegun,railgun,nailgun}`, `openq4-ui-retained-screens-{optics,loading-hud,menus}`, `openq4-retained-ui`, `openq4-ui-state`, `openq4-material-compiler`, `openq4-vulkan-material-{sources,cache}`, `openq4-dict-identity`, `openq4-job-system`, `openq4-aas-tactical-game`, `openq4-ui-presentation`), 13 Python contract suites (`ui_retained_{gate,scopes,layer_pool}.py`, `renderer_{hardening,render_thread,vulkan_material_resources,vulkan_shadow_compatibility}.py`, `material_constant_registers_contract.py`, `performance_cvar_defaults.py`, `parallel_job_system.py`, `crosshair_cvar_refresh_contract.py`, `roadmap_index_contract.py`, `repository_path_portability.py`), `source_charset_integrity.py`, `build_retained_scopes.py --check`, and live staged `game/airdefense1` validation probes under `r_ignoreGLErrors 0` and `r_vkValidation 1` passed with `0` errors.
