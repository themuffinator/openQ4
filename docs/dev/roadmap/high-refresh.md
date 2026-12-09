# High refresh presentation and input

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [historical high-refresh scope](../archive/2026-10-18/high-framerate-rendering-plan.md),
[temporal presentation](../temporal-presentation.md), and current
`src/game/Game_local.cpp`, `src/framework/async/AsyncServer.cpp` and
`src/framework/UsercmdGen.cpp`.

## HF completion checkpoints

**Estimate: 82%; 6/9 tasks closed.** Presentation implementation is mature within
its declared exclusions. On 9 December 2026 Vulkan cleared the native 2560×1440
fullscreen Quality floor (`<= 6.67 ms` p99) 4/4 times in default mode 0
(`225–233 FPS`, p99 `5.85–6.55 ms`) and in mode 1 (`229 FPS`, p99 `6.65 ms`);
OpenGL Quality p99 (`9.30 ms`), Vulkan mode 2 p99 (`7.15 ms`), 240 Hz desktop
reference budgets, and physical display checks remain open.

| Task / state | Completed points and evidence | Remaining subpoints / closure boundary |
| --- | --- | --- |
| HF-01 — Closed | Clock ownership specified; million-tick scheduling and deterministic state/event fixtures pass. | Keep simulation and presentation clocks separate; physical pacing belongs to HF-07. |
| HF-02 — Closed | Shared high-resolution fractional phase; frozen scene samples; SP/MP runtime and reset coverage. | Preserve integer API boundaries and XR host/display clock distinction. |
| HF-03 — Closed | Opt-in late look consumes input once; production/native and live SP evidence establishes the scoped implementation. | Default stays off; remote-play and physical checks are tracked by HF-08. |
| HF-04 — Closed | View lights, debris/trails and active ragdoll draw ownership implemented; other categories have explicit dispositions. | Keep authoritative events unchanged; human motion review remains HF-08. |
| HF-05 — Closed | Alternate/spectator cameras interpolate with cut/reset rules; vehicle and remote-body policies documented. | Playing clients' remote bodies remain on the tick; do not silently broaden this closure. |
| HF-06 — Closed | Cross-system probes cover exactly-once gameplay, TAA, shadows, save/load, restart, demos, AVI and simulated stereo. | Physical motion/headset review remains HF-08/VR-02. |
| HF-07 — Partial | Cap/policy matrix, precise wait, pacing histograms, present timing, reference runner and CPU attribution exist. The 240 Hz budgets name their hardware, scene and settings (`frameRateTargets`). On 9 December 2026 native 2560×1440 fullscreen Quality rotations (`airdefense_performance.py`) passed on Vulkan default mode 0 in 4/4 runs (`225.1–232.7 FPS` mean, `5.85–6.55 ms` p99 <= `6.67 ms`, `8.60–11.71 ms` max; official `--runs 3`: `228.4/225.1/232.7 FPS`, `6.45/6.55/6.50 ms` p99) and on Vulkan mode 1 (`229.0 FPS`, `6.65 ms` p99). | Quality p99 <= 6.67 ms on OpenGL (`190.7 FPS`, `9.30 ms` p99) and Vulkan mode 2 (`228.9 FPS`, `7.15 ms` p99); 240 Hz p95/p99 on the reference desktop; foreground VSync/VRR and physical display checks. 360 Hz remains experimental. |
| HF-08 — Partial | Loopback host/client, zoom, lift, loss/jitter, rapid-turn and cockpit probes pass; sensor/review tooling exists. | Measure click-to-photon latency; review cuts, weapons/TAA, debris and ragdolls in motion; retain vehicle late-look exclusion. |
| HF-09 — Partial | Runs of mouse reports join into one event below the per-event clamp; the active controller's axes are read once per SDL poll cycle; IME area and radial-stick writes happen only on change; queue overflow reports once per burst. Production code is compiled against a model SDL queue with mutants; a live client with a virtual pad read 12 axis events of one cycle once, and the controller runtime scenarios pass. | A physical 1–8 kHz mouse and a fast-reporting controller in play (`inputStats`). |

## HF task evidence and acceptance

- [x] **HF-01 — P0, decision and qualification: specify clock ownership.** Preserve
  exact scheduling versus the current 16 ms game/snapshot clock unless a separate
  gameplay-timing project is accepted. Specify wall, usercmd, game, prediction,
  pose, material/effect, UI, audio and capture time; cover slow motion, competitive
  pause, ordinary SP pause and Arena freeze. Test long-run timestamp agreement,
  event ordering and unchanged gameplay across presentation caps. Completed:
  [clock ownership contract](../presentation-clock.md), one-million-tick production
  scheduler/SP/MP/network agreement and deterministic event/state fixtures across
  presentation caps. Cross-system qualification subsequently closed under HF-06;
  reference pacing and physical review remain HF-07/HF-08.
- [x] **HF-02 — P1, implementation: improve fractional presentation precision.**
  Replace or justify millisecond-quantized draw-phase sampling using one
  high-resolution monotonic tick-phase source and one frozen scene sample. Keep
  established integer timestamp APIs at their boundaries. Test 16/17 ms scheduling,
  non-divisor refresh rates, jitter, catch-up, missed ticks, resets and clock wrap;
  verify no accumulated phase error or authoritative state mutation.
  Include VR smooth-turn/frame deltas and distinguish the host clock from XR
  predicted display time. Completed: shared monotonic fractional SP/MP policy,
  one frozen phase per scene, unchanged integer API boundaries and high-resolution
  XR host deltas. Native/pause tests and 256 live samples each in SP and MP pass;
  see the [clock contract](../presentation-clock.md) and [evidence](../baseline-evidence.md).
- [x] **HF-03 — P1, implementation: finish low-latency look presentation.** The
  optional `GetPresentationViewDelta()` sampler had no game-side consumer.
  Integrate a defined presentation-only path for mouse and applicable controller/
  gyro input, respecting sensitivity, zoom, filtering, recoil and UI ownership.
  Define displayed aim versus authoritative firing, prevent double consumption and
  keep collision/network commands authoritative. Measure input-to-display latency
  as well as smoothness; previous-to-current interpolation has a deliberate delay.
  The existing helper deliberately omits filtering; choose and test a filtered-
  versus-late-look policy. Define same-fire-frame muzzle/tracer/impact alignment
  for stock and `launchFromBarrel` weapons before enablement. Cosmetic correction
  must not alter authoritative traces, damage, projectile spawns, network events
  or RNG. Test rapid turns, zoom, movers and prediction recovery with identical
  authoritative command/event replay. Completed, opt-in (`in_presentationView 0`
  default): an absolute-angle engine sampler (game API 54) covering mouse, gyro,
  look keys and sticks without consuming input, and one frozen per-draw SP/MP
  correction that turns only the drawn eye and what it holds. Filtered input keeps
  the authoritative view; aim, firing alignment and exclusions are defined in the
  [presentation owners contract](../presentation-owners.md). The native pipeline
  test, mutation-checked contract and live SP probe show input consumed once
  (turn rate within 0.03% in both modes), the drawn view equal to the sampled input
  within 0.007° and about 16 ms of delay removed. Live MP, zoom, mover and
  prediction-recovery runs and physical latency moved to HF-08.
- [x] **HF-04 — P1, implementation and qualification: close remaining visual
  ownership gaps.** Inventory muzzle-flash lights, independent weapon effects,
  unbound client models, world BSE, trails, debris, fractures, active articulated
  figures and stateful joint modifiers. Reuse completed GUI-light, bound-effect and
  projectile fixes. Implement bounded draw-only owners with spawn/age/sound events
  executed once, or record a precise release exclusion. Test moving/rotating
  carriers, attachments, terminal projectile states and restore/reconciliation.
  Completed: draw-only owners for the view muzzle-flash light and flashlight,
  unbound client debris, brass and gibs with their trails, and active AF
  (ragdoll) poses blended between their two authoritative samples; every other
  category has a recorded disposition in the
  [presentation owners contract](../presentation-owners.md). Live SP counters show
  99% of ragdoll draws blended and thrown barrel debris interpolated, with no
  errors; all new state is transient. A by-eye review moved to HF-08.
- [x] **HF-05 — P2, decision and implementation: alternate views and remote
  actors.** Define cinematic, private/security, third-person, spectator and nested
  camera smoothing with cut/discontinuity rules. Keep remote-player interpolation
  separate from the generic entity pass until snapshot smoothing, server rewind
  and visible aim agree. Local-body admission is already implemented and needs
  regression coverage, not reintroduction. Qualify vehicles and joint-bound cameras.
  Depend on MP-07's prediction/rewind contract before changing remote poses.
  Completed: cinematic and private cameras, third person (on foot and in
  vehicles) and the death camera are sampled once per tick and drawn on the scene
  clock. They restart on authored cuts, camera or kind changes, skipped ticks,
  jumps and non-interpolable carriers. Decision: while the local client plays,
  remote bodies stay on the tick, because MP-07 rewinds by the displayed pose age
  and a draw-phase delay would need a protocol change. A spectating client,
  which fires nothing, draws remote bodies, the followed player's third person
  and the death camera on its camera's clock. Both rules are contract-pinned
  beside the local-body admission. Vehicle cockpit eyes are bounded to under
  0.05 units against their interpolated cockpit, and nested monitor views keep
  their static cameras; see the
  [presentation owners contract](../presentation-owners.md). By-eye review of
  cut-heavy cinematics and cockpits is HF-08.
- [x] **HF-06 — P1, qualification: preserve cross-system presentation.** Exercise
  TAA history/motion vectors, shadow caches, BSE multi-view servicing, retained UI,
  demo/AVI clocks, audio, VR and save/map resets together. Verify repeated draws and
  stereo/subviews do not rerun Think, prediction, scripts or effect events and that
  presentation buffers remain valid for their actual renderer lifetime.
  Account for intentional current bypasses: `PreparePlayerSceneForRender` skips
  demo/timedemo playback, altered tic rates prevent fractional animation, and
  noninterpolated cameras return the scene to authoritative time. Define game/
  network-demo, render-demo and timedemo behavior separately; preserve deterministic
  playback/benchmark meaning before extending smooth presentation to those paths.
  Progress: per-system behavior, including the separate game/network-demo,
  render-demo, command-demo and timedemo rules, is defined in the
  [presentation owners contract](../presentation-owners.md); new owners are transient
  and contract-tested against Think, physics, sound and effect creation. A
  diagnostic guard now counts event dispatch, script threads, entity physics and
  effect spawns that start inside a prepared draw, and the runtime harness fails
  on any. Effects BSE starts while the renderer services it (particle impacts,
  nested segments; once per particle or effect step) are counted apart. Every
  SP and MP case on 24 October counted none. A session that records a render
  demo under late look, then plays it back with `timeDemoQuit`, captured and
  played back cleanly. Stereo draws from the in-tree OpenXR test runtime (2,340
  frames) and a remote-camera monitor drawn in every frame also counted none.
  Completed: one session ran temporal AA, shadow maps, late look, retained UI
  and audio together, through a save and load, a `vid_restart` and an AVI
  capture. All four captures recorded 256 interpolated late-look draws, with no
  gameplay in any draw and no errors, so presentation state reseeds across map
  resets and renderer restarts. Frames taken mid-turn under TAA and late look
  show no ghosting. Viewing in motion on the reference display and a physical
  headset run move to HF-08 and the VR track.
- [ ] **HF-07 — P1, qualification: establish supported frame-rate behavior.** Declare
  target hardware/scenes/settings and latency/p95/p99 budgets for 240 Hz (4.17 ms
  frame interval); retain 360 Hz (2.78 ms) as experimental until qualified. Include
  30/60/120/144/165/240/360 and uncapped, VSync/VRR where available, low-FPS catch-up,
  menu/loading/background policy and preset/Steam Deck overrides. Verify physical
  motion and pacing; a cap, average FPS or hidden capture alone cannot close it.
  Added reference, 27 October, with the workload moved to Quality (the preset
  below Ultra, its 144 FPS cap lifted) on 28 October: native 2560 x 1440
  fullscreen `game/airdefense1` starting-position rotations with the Remastered
  HUD must keep **every frame <=6.67 ms**. The first Quality run on Vulkan
  averages 114.1 FPS (8.76 ms) with a 13.80 ms p99 and a 24.08 ms maximum;
  qualification remains open. The earlier maximum-quality runs are historical.
  See the [airdefense checkpoint](../ui/runtime-performance.md#airdefense-maximum-quality-reference-27-october-2026)
  and the [Quality workload](../ui/runtime-performance.md#quality-workload-and-deferred-shadow-scrolling-28-october-2026).
  On 3 November a [frame attribution](../ui/runtime-performance.md#quality-frame-attribution-and-effect-culling-3-november-2026)
  found this workload CPU-bound. One thread runs the game tic, the scene front
  end and Vulkan command recording in turn, and a frame that takes a tic adds
  about 3 ms to it, so GPU work alone cannot meet the floor. The front end
  (36% of the main thread) and recording (26%) lead; the game tic takes 19%.
  Effects now take the frustum test before the portal-area walk, and the HUD's
  powerup clear runs once instead of every tic. Both are exact and cut about 4%
  of main-thread work. `tools/debug/cpu_sampler.py` samples main-thread stacks
  without an elevated shell. Meeting the floor still needs recording moved off
  the main thread, a cheaper tic and front end, and less GPU post-processing.
  A render-thread prototype (`r_vkRenderThread`, default 0) moves Vulkan
  recording, submit and present off the main thread; its design, hazards and
  stages are under REN-07. Its first stage overlaps the backend only with the
  next game tic. In paired rotations the median frame fell about 0.5 ms (9.21
  to 8.69 ms), p95 and p99 did not improve, and a GPU-bound run showed no
  gain. Overlapping the front end as well (stage 2) is what can lift the
  steady floor.
  Further implementation, 3 November: frame ownership now lasts through
  main-thread retirement, including when the worker finishes first. This fixes
  skipped cleanup, lost worker errors and out-of-order queued world changes.
  Map cleanup and restart drain the worker before erasing world resources.
  Debug primitives synchronize only when their storage changes, and surface/
  swapchain recovery is deferred to the main thread. Input-to-swap timing uses
  the completed frame's successful swap receipt rather than the asynchronous
  `EndFrame` return. The reference suite now fails on failed/missing reports
  and missing refresh coverage, and records `--render-thread 0|1|2`. Executable
  tests exercise fast/slow completion, errors, restart, delayed timing receipts
  and acquire/present recovery. Windowed Vulkan SP/MP host/client and OpenGL SP
  checks pass with five successful flash receipts per role and no gameplay in
  sampled draws; see [lifetime evidence](../presentation-owners.md#threaded-lifetime-validation-3-november-2026).
  Progress, 4 November: special-effect commands now snapshot their enable mask
  and parameters, including forced effects, for both GL and Vulkan. Changing
  controller values during the next game tic no longer waits for the worker;
  resource creation and teardown still synchronize. Backend preflight latches
  the command's frame number before preparing resources. Vulkan shadow-cache
  stamps, GPU/query/readback ages, classic deformation validation and clustered
  generations use that submitted frame, independently of the front-end counter.
  The four Vulkan interaction/shadow failure paths now unwind recording and
  deliver recoverable/fatal receipts after main-thread retirement. Executable
  tests cover queued views across edits/reset, an advanced front-end counter,
  current-frame queries that must not retire, and fatality preservation. Test
  registration and the earlier swap-wrapper test fixtures are repaired too.
  See [submission evidence](../presentation-owners.md#submitted-frame-ownership-4-november-2026).
  Full front-end overlap is now available experimentally with
  `r_vkRenderThread 2`; REN-07 records the ownership implementation and remaining
  qualification. The every-frame Quality floor and physical reference
  qualification remain open. See [overlap evidence](../presentation-owners.md#full-front-end-overlap-4-november-2026).
  Progress: targets, budgets and the measurement procedure are declared in the
  [presentation owners contract](../presentation-owners.md), with
  `presentation_look_runtime.py` for engine-side latency and smoothness; its
  `pacing` case runs the cap matrix and judges 240 Hz against the budget, but
  only operator-declared `--reference` runs qualify. An occluded window on a
  loaded machine presented 57 Hz (GL) and 15 Hz (Vulkan) at a 240 cap. A later
  engine-side matrix held 30/60/120/144/165 and reached 189–204 Hz at 240 (p95
  7.2–8.5 ms). On that laptop (hybrid graphics, 240 Hz panel) preparing a draw
  costs 0.35 ms of a 5 ms frame, and vsync settles at 138 Hz. The declared
  frame-rate policy (hidden-window, loading and preset caps) is contract-pinned,
  and a hidden window capped at 240 measured 60.0 Hz. Through 100 ms stalls
  (`com_presentationStallProbe`) the drawn view never stepped backwards and late
  look still matched its sampled input. The main menu follows the cap. Variable
  refresh and adaptive vsync are reference-run cases. On 25 October the frame
  cap began sleeping on SDL's high-resolution delay and busy-waiting only its
  measured oversleep (`com_preciseFrameWait 0` keeps the old wait): at 144 Hz
  the old wait woke about 1 ms late at p95 and the new one was not late, and at
  60 Hz the busy-wait halved. Windows 11 now keeps the 1 ms timer behind other
  windows. Hidden and minimized windows present at most 60 Hz on every platform
  (a minimized client held 59.5 Hz). Frame pacing statistics moved from whole
  milliseconds, which read a steady 240 Hz cadence as p95 5 ms, to 50 µs bins.
  The report gained the display refresh and names what holds the rate, and the
  overlay judges the 240 Hz budget. The limiter's late-wake count no longer
  includes frames that overran. Vulkan can now time when frames reach the
  display (`r_vkPresentTiming`, `VK_KHR_present_wait`): at 144 Hz here, frames
  drawn at p99 13.5 ms were presented at p99 22.1 ms, a gap draw-side numbers
  cannot show. `presentation_reference_suite.py --reference` runs the whole
  reference procedure (both renderers' cap matrices full screen, vsync,
  adaptive vsync, variable refresh under the reported refresh, the policy cases,
  the sensor session and the review) and writes one summary. A windowed
  rehearsal of the whole suite on 26 October (32 cases) found and fixed three
  faults in the procedure: slow windows reported nothing, image regeneration
  outran the per-case timeout, and the summary dropped cases it could not judge.
  Physical runs on the desktop reference remain.
  Quiet baseline, 5 November: in the first measurement window without peer
  load, the Quality rotation is GPU-bound on its laptop reference. Render-thread
  modes 0, 1 and 2 each average about 9.5–9.9 ms. GPU work averages 10.0 ms per
  frame, with a 14.9 ms maximum, and 2,014 of 2,016 frames exceed 6.67 ms on the
  GPU alone. SSAO is the largest lever (about 1.9 ms), then bloom (about 0.5 ms).
  With SSAO off, the median is 6.1–6.35 ms but p99 stays about 11 ms, and every
  configuration still has isolated 20–38 ms frames. Exact optimization cannot
  close the floor. It needs a decision on the Quality workload plus removal of
  those long frames; see the [quiet baseline](../presentation-owners.md#quiet-quality-floor-baseline-5-november-2026).
  The user chose half-resolution SSAO for Quality, with Ultra kept at full
  resolution. On Vulkan, `r_ssaoResolution 0` (automatic) now halves it below
  32 samples. The SSAO draw is 55–57% cheaper (about 1.0–1.2 ms), and AO-only
  captures match full resolution to a mean of 0.001–0.004. The world-depth
  snapshot SSAO takes mid-prepass costs another measured 0.75 ms and is the
  next GPU lever. Long-frame attribution (`cpu_sampler.py frames` with
  `profileFrameWork` start times) found and fixed whole-cache clears of
  mode 2's retained index streams. It also traced streamed-sound starts to the
  main thread, since moved to job workers under AUD-03
  ([stream starts](../presentation-owners.md#streamed-sound-starts-off-the-main-thread-5-november-2026)),
  and window-message bursts to desktop activity; see
  [half-resolution SSAO](../presentation-owners.md#half-resolution-ssao-for-quality-5-november-2026)
  and [long-frame attribution](../presentation-owners.md#long-frame-attribution-5-november-2026).
  The every-frame floor stays open: about 7.7 ms of GPU work remains per frame,
  and main-thread tic frames exceed 6.67 ms.
  **Floor decision, 5 November:** the user replaced the every-frame rule with a
  percentile budget. The Quality floor is now a **99th-percentile frame
  interval at or under 6.67 ms**; the maximum is reported but not judged.
  `airdefense_performance.py` gates on p99 and records the Vulkan worker
  mode (`--render-thread`). In quiet windows the half-resolution Quality GPU
  frame averages 6.9–7.4 ms, so the p99 floor still needs about 2.5 ms of
  mean frame time removed, as well as the heavy-view tail. Clipping the portal
  sky to its visible region is not exact in the current pass order: the
  compiled map has no sky faces, so where the backdrop shows is only known
  from the main view's depth, after the backdrop is drawn. See
  [where the floor stands](../presentation-owners.md#half-resolution-ssao-for-quality-5-november-2026).
  A portal-sky mask now gets that depth early. At the backdrop's depth clear,
  Vulkan draws the main view's world depth single-sample and keeps the backdrop
  to the pixels it leaves far, dilated one pixel. It is exact against
  full-frame captures, and the same capture replaces SSAO's prepass snapshot.
  Normalized to bloom under heavy GPU contention, the GPU frame fell 16% (about
  1.1 ms); the CPU cost of the early world draw still needs a quiet run. See
  the [portal-sky mask](../presentation-owners.md#portal-sky-mask-5-november-2026).
  **Re-measured, 28 November** (quiet host, three fullscreen runs each, on
  `99a53e175`): the mean is now inside the floor, so the p99 tail is what is
  left. Vulkan averages 187–197 FPS (p95 5.85–6.55 ms) with p99 7.30–8.40 ms
  in the default `r_vkRenderThread 0`; mode 1 gives 7.55–8.85 ms and no longer
  helps. OpenGL averages 176–180 FPS with p99 9.25–10.90 ms. Every workload
  check passes; the harness's Quality readback was corrected for the shadow
  ladder, and the gate now mutes audio. The long frames gather in one sector
  of the turn (about 180–320°). On Vulkan they are main-thread frames: the GPU
  frame is 4.67 ms and never exceeds 6.0 ms, while frame building reaches
  6.5–6.9 ms there (model surfaces and interactions, effect area tests, ambient
  surfaces, and presentation-pose entity updates that rebuild interactions
  every rendered frame). On OpenGL both the GPU (p99 7.8 ms) and the CPU
  (p99 8.8 ms) are over, and 87% of the long frames also ran a tic. A
  candidate that skipped OpenGL's end-of-frame error read (17% of that main
  thread, waiting on the driver thread) changed nothing in an interleaved
  A/B and was not landed. No exact change this round closes the 0.6–1.7 ms
  (Vulkan) and 2.6–4.2 ms (OpenGL) gaps. That needs effect geometry off the
  main thread or on the GPU (FPS-08), interaction reuse across pose updates,
  a cheaper OpenGL GPU frame in the heavy views, or a Quality workload
  decision; see [where the floor stands](../presentation-owners.md#where-the-quality-floor-stands-28-november-2026).
  The 240 Hz budgets now name their hardware, scene and settings: the
  suite's `pacing` turn at Enhanced with the cap raised, judged only on the
  operator's desktop reference; 360 Hz stays reported only. They are recorded
  with the Quality floor and the frame-rate policy under `frameRateTargets` in
  `docs/dev/performance-budgets.json`. An automated rehearsal of the whole
  matrix (`presentation_reference_suite.py`, full screen, not `--reference`)
  ran all 24 pacing runs and the policy cases. Caps hold from 30 to 165 Hz; at
  240 the laptop draws 212–234 Hz with p95 7.2–8.4 ms, over budget. Hidden and
  minimized windows present 60.0 and 59.4 Hz, and the menu and catch-up cases
  are clean. See the [matrix rehearsal](../presentation-owners.md#automated-240-hz-matrix-rehearsal-28-november-2026).
  The sensor session, the by-eye review and the physical VSync/VRR checks on
  the reference desktop remain.
  **Re-measured, 9 December 2026** (quiet host, native 2560×1440 fullscreen
  Quality `airdefense_performance.py`, RTX 4060 Laptop): Vulkan default mode 0
  now **passes** the `>= 150 FPS` mean / `<= 6.67 ms` p99 floor across all 4
  runs (initial run `231.69 FPS` mean, `5.85 ms` p99, `8.60 ms` max; official
  `--runs 3`: `228.43 / 225.05 / 232.66 FPS`, p99 `6.45 / 6.55 / 6.50 ms`, max
  `11.71 / 8.93 / 10.74 ms`), down from `187–197 FPS` / `7.30–8.40 ms` p99 on
  28 November. Vulkan `r_vkRenderThread 1` also passes (`229.04 FPS`, `6.65 ms`
  p99, `9.05 ms` max), while `r_vkRenderThread 2` reaches `228.94 FPS` with
  `7.15 ms` p99 (`10.29 ms` max) and OpenGL reaches `190.68 FPS` with `9.30 ms`
  p99 (`13.55 ms` max); see [performance report section 42](../performance-report.md#42-render-thread-glconfig-repair-snapshot-vertex-deduplication-and-hf-07-1440p-floor-ren-07--hf-07-9-december-2026).
- [ ] **HF-08 — P1, qualification: late look and alternate views in play.**
  Run late look in live MP (listen host and remote client, prediction recovery),
  zoomed, on lifts and trams and through rapid turns, and measure physical
  input-to-display latency on the HF-07 reference before any change to the
  `in_presentationView 0` default. Review cinematic, security-camera, third-person
  and death-camera smoothing and cuts, ragdolls, debris, the view lights and
  temporal AA under late look by eye. Engine-side evidence alone cannot close it.
  Progress, 24 October: loopback listen-host and remote-client runs consumed
  input once with late look off and on (−220.00 ±0.01°/s) and drew the input
  sampled for each draw (p95 0.0001°), removing about 16 ms in both. The
  frame-to-frame residual fell from 0.26° (host) and 1.17° (client) to 0.08°.
  Spectating and a walker cockpit entered by script were also exercised (the
  cockpit is linear within each tick to 0.0001°); see the
  [presentation owners contract](../presentation-owners.md). Zoomed (railgun,
  50% sensitivity), riding a lift and a remote client losing 5% of its packets
  showed the same: input consumed once, the drawn view equal to the input
  sampled for the draw, and about 16 ms removed. So did a remote client under
  40 ms latency, 10 ms jitter and 5% loss each way, confirmed by `netImpairment`
  after the join. Rapid turns at 2200°/s consumed input once and cut the
  frame-to-frame residual from 4.67° to 0.09°. Physical latency now has its instrument:
  `com_latencyFlash` paints the first frame after a fire press for click-to-photon
  sensors (procedure in the owners contract). Late look stays excluded in vehicles by decision, because
  vehicles turn under their own rate limits (a walker turned 196°/s for a
  220°/s input). Q4's trams are vehicles (the ridden `player_tram` is a
  marine-driven tramcar), so the same decision covers them. Physical latency and
  the by-eye review remain. Both now have engine-side support (25 October).
  `framePacingSnapshot` times each frame from the draw's late-look input sample
  and from a flash press to the swap, so a sensor reading separates into the
  engine's share and the display's. `presentation_look_runtime.py --scenario
  review` runs captioned review sessions (turns under TAA, firing through the
  cheat-gated `in_presentationViewProbeAttack`, third person, ragdoll and
  debris, the death camera, the opening cinematic and a monitor) and writes the
  operator's checklist. Its `sensor` case is the click-to-photon session: the
  operator presses fire with a sensor on the flashed edge, and the snapshot
  gives the engine's press-to-swap time for the same presses.
  Threaded-backend timing correction, 3 November: input clocks travel with the
  drawn frame and are recorded on the main thread after its backend completes,
  using the timestamp of its successful swap. Failed/withheld and hidden frames
  do not count as latency samples; resetting statistics excludes older frames
  that retire later. This corrects the engine-side instrument, not the still
  pending click-to-photon measurement or by-eye review.
- [ ] **HF-09 — P1, implementation: high-rate input devices cost per frame, not
  per report.** SDL 3.4 queues one motion event per mouse report (its Windows
  raw input thread at the full polling rate, up to 8000 a second) and one event
  per changed controller axis. The SDL3 platform layer turned each motion
  report into an SE_MOUSE event and two mouse-poll entries, so an 8 kHz mouse
  overflowed the 256-entry event queue in any frame over 32 ms and the
  512-entry mouse ring over 64 ms, evicting key events and motion and printing
  a line per dropped event; and each axis event re-read the whole controller
  and rewrote `ui_radialStickX/Y`, though SDL pumps devices once per poll cycle
  and every event of the cycle reads the same state. Acceptance: runs of
  motion reports join (same window and mouse, finite, each axis within 16384
  counts and 4096 reports) with equal totals and unchanged order relative to
  every other event; one controller axis sample per cycle with use still
  judged per event; no IME area or radial cvar write without a change;
  overflow reported once per burst with the dropped count. Progress, 25
  November: implemented (`src/sys/MouseMotionRun.h`, `sdl3_backend.cpp`,
  `win_main.cpp`, `posix_main.cpp`) with the `inputStats` command;
  `sdl3_input_coalescing.py` compiles the production functions against a
  model SDL 3.4 queue (peek skips the poll sentinel) and matches every flood
  to the report-by-report path, rejecting nine mutants of the join rule and
  the cycle guard; `sys_event_queue_ownership.py` pins the overflow report on
  both queues. Live client, `airdefense1`, SDL virtual Xbox pad: six axes in
  one frame gave 12 axis events in one cycle and one sample, with the final
  sticks, triggers and radial cvars exact and all released together; the
  `controller_runtime.py` handover, twins, turn-rate, layout, assist, feedback
  and gyro scenarios pass (turn rate and gyro also miss under a fully loaded
  machine, equally on the previous build in interleaved A/B runs). Remaining: a
  physical 1–8 kHz mouse and a fast-reporting controller in a live session,
  read through `inputStats`; a hidden harness window has no captured mouse, so
  the live mouse path is covered only by the compiled harness.
