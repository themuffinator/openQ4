# Frame-rate recovery and performance budgets

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [performance report](../performance-report.md) (methodology, build matrices, feature
ladders, hitch catalog, bisection, headroom), `tools/tests/performance_suite.py`,
`src/framework/PerformancePreset.cpp` and the startup detection in `src/framework/Common.cpp`,
the shadow-map scheduling in `src/renderer/draw_arb2.cpp` and
`src/renderer/Vulkan/vk_ShadowMap.cpp`, the MSAA and SSAO policy in
`src/renderer/RenderSystem_init.cpp`, and the HF-07 attribution in
[runtime performance](../ui/runtime-performance.md).

The 7-8 November 2026 measurement on the RTX 4060 Laptop (2560x1440, frame cap and vsync
off, nine scripted stock-map scenarios, three interleaved launches per build) found no
general code regression since 0.13.2. At the 0.13.2 Ultra settings the current build is
within noise of 0.13.2 on convoy1, hub2, the combat wave and the walker and 7-12% slower on
storage2, airdefense1 and the effects wave. The frame-rate drop players report is the
current **Ultra preset**, which costs 12-49 ms per frame on that GPU (19-58 fps where
0.13.2 Ultra runs 113-336 fps): 16x MSAA into the RGBA16F scene target (this GPU honours
the 16 samples; MSAA 4 alone doubles the airdefense1 frame rate), shadow-mapped point
lights with 13-tap PCSS, cascades and a 16384 atlas (30 of hub2's 54 ms), full-resolution
32-sample SSAO, 16-sample motion blur, bloom and the HDR tone map. A fresh install
auto-detects Enhanced with a 120 fps cap. This category restores a measured, budgeted
preset ladder, removes the structural costs behind it, closes the equal-settings
differences and installs a release gate, so that "Ultra" again means the best image the
reference hardware can hold at its declared frame rate rather than every maximum at once.

## FPS completion checkpoints

**Estimate: 80%; 7/10 tasks closed.** The suite, the two baselines, the per-feature
cost attribution and the declared per-scenario budgets exist on the reference machine
(the RTX 4060 Laptop). Enhanced, Quality and Ultra are re-tiered to refresh classes and
meet them on both backends; the previous Ultra is the Maximum preset. Structural work has
largely landed: FPS-03 closed with a declared shadow-map share, FPS-04 closed the
post-processing chain with declared per-scene budgets on both backends, FPS-05 fixed
one MSAA policy that draws the same image on both backends, FPS-09's gate passed its
first full run and FPS-10 closed the low tiers (all 29 November). Open: FPS-06 (OpenGL
is faster than 0.13.2 on average and less even uncapped; Vulkan is within 1 to 7% at
equal work), FPS-07 (one unexplained event-pump stall, not the build's) and FPS-08
(CPU-side cost).

| Task / state | Completed points and evidence | Remaining subpoints / closure boundary |
| --- | --- | --- |
| FPS-01 — Closed | Suite (nine scripted stock-map scenarios, per-frame traces, cold/warm passes, toggle ladders, attribution, hitch events, transitions, idle-launch retry), 0.13.2 and current baselines on both backends, report with the settings/code split; the RTX 4060 Laptop named the reference machine; 42 budgets (7 scenarios x Ultra/Quality/Enhanced x OpenGL/Vulkan, warm mean and p99) declared from 126 launches of 94e0b14ec in `docs/dev/performance-budgets.json` and report section 10; `budgets` and `check` subcommands. | Budgets redeclared by FPS-02 (report section 11); the gate itself is FPS-09. |
| FPS-02 — Closed | Refresh classes declared at 2560x1440 on the reference machine (Enhanced 144/90, Quality 100/60, Ultra 75/45 fps average/1% low); candidates screened on both backends; the three recipes rebuilt (point cubes 512 or stencil, MSAA 0/2/4, no cascades or motion blur below Maximum); `maximum` added as the everything-on preset without a frame-rate claim; detected starts capped at the display refresh; the startup banner reports the bootstrap and the detected profile with corrected video memory; Vulkan point-policy admission fixed; 42 budgets redeclared from 126 launches, every tier inside its class in every scene. | Closed. |
| FPS-03 — Closed | Point-light cube maps identified as the dominant shadow cost; static caching and importance budgets already exist. FPS-02 sized the tiers around them: 512 cubes at Quality and Ultra, stencil point shadows at Enhanced, 2048 only at Maximum. The Vulkan light scan no longer keeps the stencil volumes of non-prelit mapped lights, including lights with an interaction left unbuilt in the view (identical images, CPU-neutral on the stock scenes). The point cube cache holds a whole view on both backends (64 slots within a memory bound, no eviction of cubes in use); OpenGL composes moving and cutout casters over cached static cubes; the default nine-tap point filter reads its sixteen texels once; receivers skip unlit fragments; the OpenGL timer queries run only for the report. In hub2 at Quality on OpenGL the shadow-mapped frame fell from 12.0 to 6.6 ms of GPU and 11.8 to 5.2 ms of CPU (hidden-window probe). Since then (10 November): Vulkan composes over cached cubes too, mapped lights shed their stencil front-end work, each projected light takes a tile size that lets a crowded view fit, the projected cache is bounded by memory, OpenGL cubes are depth only, cutouts that cannot change are cached, and Vulkan reads unchanged projected maps where they live. | Closed 29 November 2026 ([report section 32](../performance-report.md#32-shadow-map-cost-at-the-re-tiered-ultra-fps-03-closed-29-november-2026)): declared share 20% of the Ultra frame over stencil shadows in hub2 and storage2, measured 10.7 to 12.0% fullscreen on both backends; mapped keeps 97.8 to 99.5% of stencil's shadow at the reference poses; tier budgets redeclared from the gate's 126 launches. Enhanced could map point lights inside its class (hub2 +1.5 to 2.0 ms) and is left as the ladder of 27 November has it. Set aside as measured: one static cube for both ownerships of a composed Vulkan light, per-face cube culling, static-world volumes. |
| FPS-04 — Closed | OpenGL now draws SSAO at half resolution below 32 samples (Quality, Enhanced) with Vulkan's two passes, blends it into the multisampled scene instead of copying the scene, and reads the scene once for bloom and the tone map; at Ultra it resolves the scene twice a frame instead of four times, like Vulkan. Hidden-window GPU ladders in five scenes on both backends: the OpenGL Ultra frame 0.4-0.7 ms shorter and its chain 0.7-1.1 ms cheaper, OpenGL Quality SSAO 0.4-0.55 ms cheaper; per-scene Ultra chain budgets (1.5-5.0 ms) and per-pass shares of the 13.3 ms Ultra frame declared and met on both backends, where four of five old OpenGL chains were over. Pictures unchanged within one level; PBR laboratory SSAO controls 10/10 on both. [Report section 12](../performance-report.md#12-post-processing-chain-fps-04). | Closed. Outside the gate: bloom's full-resolution first level and Ultra's SSAO resolution, a user decision. OpenGL's SSAO depth copies were cut afterwards ([report section 12.8](../performance-report.md#128-opengls-ssao-depth-copies-follow-up): hub2 and storage2 0.6-1.05 ms faster on OpenGL, pictures unchanged). |
| FPS-05 — Closed | Sample counts 0/2/4/8/16, the LDR target and SMAA/TAA alternatives priced at Ultra on both backends in five scenes (hidden-window GPU ladders): 16x on OpenGL costs 6.0-10.9 ms over 4x and Vulkan never draws more than 8, 8x costs 0.75-2.5 ms over 4x, 4x + SMAA is within -0.7..+0.3 ms of SMAA alone on OpenGL and 0.6-1.6 ms on Vulkan. Policy: Ultra 4x + SMAA ultra (confirmed), Quality 2x, Enhanced none, Maximum 8x instead of a 16x request, so every preset draws one image on both renderers; no preset asks for more than 8 (self-test); the count does not change with resolution. `gfxInfo` names the Vulkan clamp and the resolves per frame, `r_multiSamplesEffective` holds the drawn count, and the settings menu's MSAA row names the trade-off and the clamp in twelve languages. [Report section 13](../performance-report.md#13-msaa-and-the-hdr-scene-target-fps-05). | Closed. |
| FPS-06 — Partial | Equal-settings deltas attributed: in storage2 the retained HUD's layer composition (17 two-dimensional views and 34 render-target commands per frame against the classic HUD's 7 and 17; about 0.4 ms of main-thread time); on Vulkan the soft-particle depth capture (1.3 ms in airdefense1). The 2 October build equals 0.13.2 and the 15 October build carries the storage2 step, bracketing the 8 October retained-HUD commit (bisection); interpolation, light grid, reverb, portal cull and the five new Vulkan backend features cost nothing measurable. 22 November: the composition is gone. It was the Strogg gauges' static grain, a sheet of ten translated tiles under each fill mask, which took six offscreen targets a frame and kept the Strogg HUD from replaying; it is now one stationary quad with scrolling texture coordinates, as the EKG is. Storage2 carries 7 two-dimensional views and 18 render-target commands with the retained HUD (17 and 34 before; the classic HUD 7 and 17), every suite scene reads the same, and the HUD's own main-thread time fell from 0.4-0.9 to 0.2-0.3 ms a frame in a hidden-window profile; pictures within seven levels of 255, identical on OpenGL and Vulkan ([report section 18](../performance-report.md#18-the-retained-huds-composition-fps-06-22-november-2026)). The Vulkan depth capture cost 0.64 ms each, two a frame outdoors (portal sky and main view), because the multisampled depth target was moved to the sampled layout and back around every capture; it now stays an attachment, and the resolve is 0.12 ms instead of 0.60 at 8 samples and 0.08 instead of 0.31 at 4, about 1 ms of GPU time a frame outdoors and 0.5 ms indoors at the 0.13.2 settings, with identical pictures and a clean validation layer ([report section 19](../performance-report.md#19-the-vulkan-depth-capture-fps-06-22-november-2026)). 23 November, in the HUD documents alone: the static optic art of the air-defence cannon and the three zoom scopes is a cached layer, 218k vertices a frame to 20k for the cannon at 720p and 166-264k to 25-47k for the moving scopes at 1080p (railgun 4.1 to 0.7 ms), and the weapon wheels, quick chat and HUD artwork catalog are compact JSON, about a quarter of their size ([report section 20](../performance-report.md#20-static-optic-art-and-hud-document-size-fps-06-23-november-2026)). | Measured fullscreen 29 November ([report section 34](../performance-report.md#34-against-0132-at-its-own-settings-fps-06-29-november-2026)): OpenGL is 3.9 to 12.8% faster than 0.13.2 on the mean in all seven scenes; Vulkan is 8.9 to 20.3% slower at equal settings and 0.8 to 7.4% at equal work (soft particles and the heat-haze depth test off, which 0.13.2's Vulkan backend did not draw). Remaining: OpenGL's p99 is over the 10% bound in four scenes, because frames that carry a game tic take 7.7 ms where the others take 4.8 ms (0.13.2 took 7.3 ms for both); Vulkan's equal-work mean is over the 3% bound in four scenes by 1 to 4 points of unattributed GPU work. |
| FPS-07 — Partial | Hitch classes recorded: 2-3 s cold draw stalls at Ultra, periodic 100 ms hub2 frames, a 393 ms storage2 frame, first-use events. Level loads and startup: one display-rate pacer, checkpoints in every long stretch and the stall sampler behind `com_loadingFrameTrace 2`; Air Defense 1 now loads at a 16.7 ms median, worst 54-60 ms against 1.6-2.3 s ([loading presentation](../loading-presentation.md)). | 29 November ([report section 33](../performance-report.md#33-the-hitch-catalog-again-fps-07-29-november-2026)): the five first-use events cost 9 to 23 ms at their worst on both backends at Ultra and Quality (64 to 95 ms on the old OpenGL Ultra) against a declared 33 ms ceiling that `performance_suite.py hitch` checks; the un-precached `spawn` loads are a developer command's and exempt; hub2's periodic 100 ms frames are gone (no frame over 25 ms in 14,515); the transition draws nothing over 16 ms; the load-time classes carry declared budgets. One class open: a 40 to 100 ms frame in the event pump about once a minute, at the same rate on 0.13.2, in hidden windows and with gamepads off, so not the build's, but its cause on the machine is not identified (a run with overlay and peripheral software closed would tell). |
| FPS-08 — Partial | The Awakening's outdoor battle ([report section 14](../performance-report.md#14-the-awakenings-outdoor-battle-fps-08-evidence-17-november-2026)): game 22% and drawing 33% of the process; two exact clip-world fixes (contents gathered by mask, sector contents refreshed lazily) cut about 10% of game time, and one-pass light-interaction cull bits (bit-identical, natively tested) cut that renderer work by about 30%. HF-07 attribution: the Quality frame is CPU-bound on one thread; Vulkan render-thread stage 1 landed and gains nothing at the GPU-bound Ultra (within 0.4 ms, longer tails). Constant material registers restored on both renderers (they were never marked constant, so every surface evaluated its registers every view): 69-87% of register set-ups now take the parse-time block, saving 5-22 µs per frame in hub2, convoy2 and the airdefense1 arena, which whole-frame timings cannot resolve; see [Constant material registers](../material-constant-registers.md). 25 November ([report section 22](../performance-report.md#22-a-renderer-round-copies-layouts-and-posed-bounds-fps-08-25-november-2026)): poses drawn between tics take their bounds from the tic's exact bounds instead of skinning the mesh again, OpenGL copies the view and the depth buffer only for a reader (a light grid map's frame makes 3 depth copies where it made 10), and Vulkan keeps multisampled depth an attachment across the target unbind and the depth resolve. Continued the same day ([report section 23](../performance-report.md#23-the-renderer-round-continued-state-queries-and-the-receiver-scan-fps-08-25-november-2026)): OpenGL answers the state queries it used to ask the driver (49 a frame at Quality, now between one and two), and Vulkan corrects a light's receiver verdict from the interaction that changed (4,948 interactions tested a frame in the combat wave, now 651). 26 November ([report section 24](../performance-report.md#24-resident-stencil-shadow-volumes-on-vulkan-fps-08-26-november-2026)): Vulkan keeps static stencil shadow volumes resident instead of copying them into the frame rings every frame (965 kB of volumes a frame in the hub2 sweep become 275, and the main thread spends 0.3 to 0.7 ms less a frame at Balanced and Performance). The index list a resident surface draws itself with is resident too ([report section 25](../performance-report.md#25-a-surfaces-own-index-list-on-vulkan-fps-08-26-november-2026)): 789 kB a frame into the rings become 671 at Balanced, 810 become 691 at Quality. The vertex streams Quality still copies are skinned meshes that shadow maps draw as casters ([report section 26](../performance-report.md#26-the-vertex-streams-quality-copies-every-frame-fps-08-26-november-2026)): 401 of 427 kB a frame, each copied once, left as they are. The index lists that belong to a lasting light interaction are resident too ([report section 27](../performance-report.md#27-an-interactions-index-lists-on-vulkan-fps-08-26-november-2026)): 687 kB a frame into the rings become 589 at Quality, 656 become 535 at Balanced. 28 November ([report section 30](../performance-report.md#30-effects-the-portal-sky-and-the-particle-hot-path-fps-08-28-november-2026)): a portal sky no longer has every effect in the map built for it (205 effect models a frame become 70 in the stress scene, and the combat wave's main-thread frame is 0.58 ms shorter on OpenGL and 0.35 ms on Vulkan), and the particle draw and spawn paths lose their library trigonometry, per-lookup virtual calls and head-first insertion walk: effects cost 3.5 ms a tic where they cost 8.4 in the stress scene, and 0.45 to 0.75 ms where they cost 1.0 to 1.3 in the combat wave. 4 December ([report section 36](../performance-report.md#36-the-awakenings-outdoor-battle-resolved-fps-08-4-december-2026)): Awakening M01 outdoor battle (`m01_stranarus_trench1`) now clears Ultra (75/45), Quality (100/60), and Enhanced (144/90) at 2560x1440 on both OpenGL and Vulkan (LZ Ultra GL 17.39/27.44 -> 9.74-10.97/14.70-21.19 ms, VK 11.80/23.60 -> 9.81-9.85/11.48-13.07 ms; all 5 outdoor spots 101-134 fps mean, 62-100 fps 1% low) via gating OpenGL's per-frame `EndFrame` `GL_CheckErrors` drain (0.33-0.40 queries/frame), OpenGL `GLOBAL`-over-`LOCAL` shadow layering (`r_shadowMapLayerGlobalOnLocal`), Vulkan perforated local-depth reuse + cross-view clean-light receiver cache + per-space light-project caching, entity/interaction churn reduction, contiguous clip-sector arrays, animator reference-pose bounds reuse (`g_animatorBoundsFromReference`), SSE2 `DecalPointCull`, and UI `dynamic_cast` removal. 9 December ([report section 41](../performance-report.md#41-cross-backend-render-state-overhead--opengl-dof-gpu-timing-vk-06--fps-08--ren-12-9-december-2026)): closed three §28.6 state-churn leads — persistent 16-color/8-depth OpenGL copy-target FBO caches with purge/restart invalidation (`0` GL errors post-`vid_restart`), zero-copy in-place OpenGL brightness-only backbuffer mapping (`maxDiff=1`, `0.0000% > 1` vs GLSL copy at `0.65`/`1.45`/`1.80`), and Vulkan executor VB/IB + ambient pipeline/set-0 bind deduplication (`49.4–57.1%` ambient pipeline binds and `4.6–21.1%` set-0 binds skipped across `airdefense1`/`hub2`/`convoy1`, `r_vkValidation 1` `0` errors). | Remaining front-end/submission work (including backward-liveness dead-op pruning on dynamic `idMaterial` expression bytecode, hierarchical state versioning shared with `REN-02`/`VK-06`, and animation/BSE/collision CPU offload tracked under `CORE-15`/`CORE-16`) and stage-2 render-thread overlap; shared with HF-07 and REN-07. |
| FPS-09 — Closed | 29 November: the gate is built. `performance_suite.py gate` runs the timed scenes at Ultra, Quality and Enhanced on both backends, reports, checks the budgets and writes the record `docs/dev/releases/vX.Y.Z.performance.json`; the manual release workflow verifies that record (`gate --verify-record`: this version, every budget inside its limits, both backends, three tiers, the reference machine, the committed budgets) and refuses a release without it unless a waiver reason is written, while a rehearsal reports and goes on. `performance_cvar_defaults.py` holds the defaults of 862 performance-relevant cvars and fails in CI on a changed default with no release note; it, its self-test and the gate's self-test run beside the preset and frame-profile tests. The toggle-ladder commit rule and the release steps are in [report section 9](../performance-report.md#9-regression-prevention) and [release qualification](../release-qualification.md). | Closed 29 November 2026: the head of `main` (`31640258f`, the build the next release is cut from) was gated in full on the reference machine, 132 launches, all 42 budgets passed, and the budgets were redeclared from that run ([report section 35](../performance-report.md#35-the-first-full-gate-and-the-budgets-redeclared-fps-09-29-november-2026)). The next release's own record is required by the release workflow. The first-use hitch ceiling is now a command (`hitch`); per-system budgets are still by hand, and the toggle-ladder rule is documented, not enforced. |
| FPS-10 — Closed | Low drops stencil shadows and the light grid and holds 60 fps in six timed scenes on an Intel Iris Xe at 1080p (was 44-55 in combat and outdoors); Minimum and Low Power hold 30 ([performance presets](../ui/performance-presets.md#low-end-measurements-24-november-2026)). 29 November: the three bottom presets draw particles without the depth fade (`r_softParticles -1`, automatic by tier), 12.4 to 10.4 ms of GPU frame in the combat wave on the Iris Xe at Low ([performance presets](../ui/performance-presets.md#soft-particles-follow-the-tier-29-november-2026)). The same day, by the owner's decision, Auto-Detect gives a PC's integrated GPU Low (Apple Silicon keeps Balanced; the Deck, phones and ARM boards keep their ceilings), and the two depth copies the bottom presets still made each frame are gone: heat haze copies none for itself there (`r_heatHazeDepthReject -1`) and the Vulkan portal-sky mask runs only where SSAO reuses its capture (`r_vkPortalSkyMask -1`). With the GPU kept busy, Low goes from 9.91 to 6.39 ms of GPU frame in the combat wave on the Iris Xe (103 to 161 fps) and Minimum from 9.92 to 6.29. At their own caps Low, Low Power and Minimum hold 60, 30 and 30 fps in every timed scene on OpenGL and on Vulkan ([performance presets](../ui/performance-presets.md#two-depth-copies-the-low-tiers-no-longer-make-29-november-2026)). | Closed on the hardware available. Not measured, for want of the hardware: an older integrated GPU (UHD 620 class) and a decade-old quad-core CPU, whose combat tic cost belongs to FPS-08. A lead for Performance on integrated GPUs: the portal-sky view's own soft-particle depth copy (1.8 ms on the Iris Xe). |

## FPS task evidence and acceptance

- [x] **FPS-01 — P0, qualification: performance suite, baselines and budgets.** Keep
  `tools/tests/performance_suite.py` the single way frame rates are measured for this
  project: scripted stock-map scenarios driven by `g_autoExecAfterMapLoad` and
  `benchmarkViewSweep`, never synthesized input; per-frame traces from
  `profileFrameWork`; cold and warm passes; interleaved builds; the per-launch CPU/GPU
  load record. Run the OpenGL and Vulkan matrices on the project's reference machine,
  then declare a per-scenario budget (warm mean frame time and p99) for each supported
  tier at 2560x1440 and record it in the [performance report](../performance-report.md)
  beside the release notes. Close when the budgets exist for both backends on the
  reference machine and the suite's `report` output is the artifact the release
  workflow cites. Completed so far: the suite, the OpenGL and Vulkan matrices of 0.13.2,
  the current build and the current build at the 0.13.2 settings on the RTX 4060 Laptop,
  the settings/code split, and the feature ladders and restart variants on both backends.
  Closed 8 November 2026. The reference machine is the RTX 4060 Laptop (MSI Vector GP77
  13VF, i7-13700H, 2560x1440 fullscreen) that measured the report. The reference run
  (`.tmp/perf-suite/ref-gl`, `ref-vk`, runtime `.tmp/stock-runtime/perf-ref`, `main`
  94e0b14ec, client SHA-256 `44064cda...`) measured the seven timed scenarios at
  `own-ultra`, `own-quality` and `own-enhanced` on OpenGL and Vulkan, three rounds of
  two passes each, 126 launches (one idle launch repeated). `performance_suite.py
  budgets` wrote the 42 warm-mean and p99 budgets with their gate limits (+5% mean,
  +10% p99) to [`performance-budgets.json`](../performance-budgets.json), and section 10 of
  the report tabulates them. `performance_suite.py check --budgets
  docs/dev/performance-budgets.json --runs <candidate runs>` gates a candidate run
  (exit 1 on a regression). The release checklist in
  [release-completion.md](../release-completion.md) cites the `check` table and the
  `report` output (`summary.md`, `aggregate.json`) as the release artifact. The Vulkan
  convoy1 p99 budgets at Quality and Enhanced contain a Vulkan presentation stall
  (slow presents with short frame work, sometimes a swapchain recreation; FPS-07), not
  a game-side hitch.
- [x] **FPS-02 — P0, decision and implementation: re-tier the presets to declared
  budgets.** Ultra currently requests every maximum at once and no tier is tied to a
  frame rate. Declare, per tier, the resolution and reference hardware it must hold and
  the frame-time budget it must meet (the user's Ultra target is 220 fps average and
  180 fps 1% low at 2560x1440 on the reference machine). Rebuild the Ultra, Quality and
  Enhanced recipes in `src/framework/PerformancePreset.cpp` from the measured feature
  costs: MSAA sample count (FPS-05), shadow-map tier (FPS-03), SSAO resolution and
  samples, motion-blur samples, bloom mips and SMAA quality (FPS-04). Keep an explicit
  "everything on" choice for players who want it, labelled without a frame-rate claim.
  Decide the fresh-install behaviour from the `own-default` measurements: the
  auto-detected tier, its frame cap against the display refresh rate, and the startup
  banner that today prints the bootstrap `minimum` profile with 64 MB of video memory
  before the device exists (`Quality profile:` in `src/framework/Common.cpp`; the
  detected tier is applied later and `com_videoRam` is never corrected). Update the
  preset self-test, the SYSTEM catalog and the player documentation together. Close when
  every re-tiered preset meets its declared budget on the reference machine on both
  backends (rerun `performance_suite.py budgets` for the new recipes and commit the
  updated `performance-budgets.json`), the self-test passes, and the release notes describe the change and what a
  player must re-select.
  Closed 9 November 2026. The targets are refresh classes at 2560x1440 on the reference
  machine, on both backends and in every timed scenario: Enhanced 144 fps average and
  90 fps 1% low, Quality 100/60, Ultra 75/45; 220/180 stays a goal for the lighter
  scenes, not a tier gate. Screening on both backends (report section 11.2) priced the
  levers: point-light cube size dominates (2048 cubes double the hub2 p99), cascades
  cost about 4 ms on OpenGL, MSAA about 1 ms per halving once cubes are small. The new
  recipes (section 11.3): Enhanced drops MSAA for SMAA high, leaves point lights on
  stencil shadows (`r_shadowMapPointLights` is now a per-preset value) and caps at
  144; Quality uses 2x MSAA and 512 cubes; Ultra uses 4x MSAA, 512 cubes, an 8192
  atlas and no cascades or motion blur; all use 16x anisotropy. The previous Ultra
  recipe is the new `maximum` preset (**Maximum**, localized in the 12 language
  tables), which carries no frame-rate claim and which Auto-Detect never selects. An
  automatic recommendation caps `com_maxfps` at the display's whole-hertz refresh
  rate; the `Quality profile:` banner names the first-launch bootstrap and reprints the
  detected profile with `com_videoRam` corrected. The Vulkan shadow-map admission now
  applies the point-light policy before the caster and capacity checks, which had
  logged sticky `shadow map pass failed` errors with point maps off. The FPS-02 run
  (`.tmp/perf-suite/fps02-gl`, `fps02-vk`, 126 launches) meets every class: Ultra
  91-188 fps, Quality 120-238, Enhanced 166-298, worst p99 15.40, 11.70 and 10.39 ms;
  `performance_suite.py budgets` redeclared the 42 budgets, and the runs pass `check
  --require-all`. The preset self-test (`presets=8`), `ui_performance_presets.py`, the
  SYSTEM catalog tests and the in-game preset smoke pass on both backends. Player
  guidance and re-selection notes are in [display settings](../../user/display-settings.md)
  and [release-completion.md](../release-completion.md).
  Follow-up, 10 November: the [hardware-range audit](../ui/performance-presets.md#hardware-range-audit-10-november-2026)
  extends the ladder to nine presets without changing these three recipes or
  their budgets. A new **Low** preset serves the documented minimum PC, Minimum
  and Low Power draw no shadows, and Auto-Detect places 12, 16 and 24 GiB cards
  on Quality and Ultra by memory and resolution class (Maximum stays manual).
  The reference laptop still detects Enhanced. The larger classes are policy
  derived from this item's measurements, not measured on such cards.
  Follow-up, 17 November (#233): ARM64 Linux boards without a discrete or Apple
  GPU are capped at Performance, as the Steam Deck is, and Minimum and Low Power
  drop the light grid and, through their 30 Hz cap, automatic temporal AA; see
  [ARM boards and the low-power floor](../ui/performance-presets.md#arm-boards-and-the-low-power-floor-17-november-2026).
  Model-suite coverage only: no ARM board ran it.
- [x] **FPS-03 — P1, implementation: shadow-map cost.** In hub2 the shadow maps are 33 of
  the current Ultra's 54 ms per frame and 30 ms of that is point lights: a point light
  with any moving caster in range re-renders all six cube faces every frame, because
  only projected lights compose dynamic casters over cached static depth
  (`RB_ShadowMapStaticCacheable`, `src/renderer/draw_arb2.cpp`). Implement the
  dynamic-caster composition for point lights, cull cube faces that cannot reach the
  view, make the importance-ordered update budget (`r_shadowMapMaxUpdatesPerView`) part
  of every tier instead of unlimited at Ultra, size the atlas and the per-light maps by
  tier and available video memory (the 16384 atlas is 1 GiB of the 8 GB card), lower
  the PCSS tap count with distance, and remove the per-surface quadratic light scan
  on Vulkan (`R_ShadowMapLightWillUseShadowMaps`). Close when hub2 and storage2 at the
  re-tiered Ultra spend less than a declared share of the frame on shadow maps on both
  backends, with image comparisons showing no shadow regression at the stock maps'
  reference poses.
  Completed so far: the Vulkan light scan (9 November 2026). On Vulkan,
  `R_ShadowMapLightWillUseShadowMaps` treated any NULL surface slot of a light's
  interactions as unknown. A finished interaction leaves every surface with no geometry
  or outside the light NULL, so Vulkan kept and linked the stencil volumes of every
  non-prelit shadow-mapped light that OpenGL drops. The scan now counts only the filled
  slots of a finished interaction, answers for the whole model while one is being built,
  and still treats an unbuilt one as unknown. It is memoized on the view light,
  invalidated by every interaction state change and by a GLSL program reload, which
  replaces the per-surface rescan; `renderer_vulkan_shadow_compatibility.py` pins the
  contract. At the Quality preset on Vulkan, hub2 now drops the volumes of 3.4-3.8
  non-prelit mapped lights per view (none before) and storage2 of 0.3; Air Defense 1 has
  no such light. Eight frozen poses on hub2, storage2 and Air Defense 1 render
  byte-identical images with the old and the new scan (a ninth did not freeze), and
  the shadow-map counters match. **The CPU result is neutral within measurement.** An
  ABBA frozen-pose A/B in hub2 (hidden 2560x1440, `profileFrameWork` draw time) differs
  by -0.10 ms (sd 0.26) and +0.07 ms (sd 0.65). `tools/debug/cpu_sampler.py` puts
  `R_RenderView` at 7.9% against 8.3% of main-thread samples (-0.07 ms per frame) and
  the scan itself at no samples. The fullscreen `performance_suite.py` ladder at
  `own-quality` stayed within -0.08/+0.15 ms in the one hub2 round that held the
  foreground; those frames are GPU-bound. The saving is small for two reasons. Prelit
  lights, 12-19 of hub2's shadowing lights per view, keep their volumes by design before
  the scan, so the separate 2.6% prelit fallback-volume share is untouched. Dynamic
  volumes are still built while another entity's interaction on the same light is
  unbuilt (`createShadowVolumes` per frame did not fall), and a light with an
  interaction that is never built in the view keeps its volumes. With its volumes
  dropped, a light whose map pass fails draws unshadowed for one frame before the sticky
  fallback restores them, as on OpenGL. This was seen once, for the weapon flashlight,
  in about twenty launches, and did not recur in four targeted runs.
  Unbuilt interactions (9 November 2026, follow-up). An unbuilt interaction no longer
  holds a light's volumes once it cannot gain receivers in the view: either its entity
  is not a view entity, or `AddActiveInteraction`, the only builder, which runs once
  per interaction per view, returned leaving it unbuilt (`unbuiltVisitView`). At the
  end of each view every non-prelit mapped light can now drop its volumes. Airdefense2
  with the flashlight has 2,723 elided and 0 kept light-views against 1,811 and 912;
  hub2 has 8,121 and 0 against 7,901 and 183. Ten frozen poses on hub2, storage2, Air
  Defense 1 and airdefense2 render byte-identical images with the rule on and off (an
  eleventh did not freeze). An interaction still waiting for its entity's turn in
  `R_AddModelSurfaces` stays unknown, so entities processed before it keep their
  volumes; that costs work but never a shadow. On the stock scenes no dynamic volume is
  built under a non-prelit mapped light (`createShadowVolumes` did not change), so this
  ordering costs nothing measurable there. The CPU change could not be measured above
  the noise of a machine at 76% load. `cpu_sampler.py` puts the shadow-volume linking it
  removes at 0.03% against 0.11% of airdefense2's main-thread samples. A light whose
  map is not ready in the frame `r_shadows` or `r_useShadowMap` is switched back on now
  draws unshadowed for that one frame, as on OpenGL.
  Audit round (9 November 2026). The [audit](../shadowmapping-audit-2026-11-09.md) counted
  the stock lights (10,477 shadow-casting point lights against 518 projected, forty lit
  at once in hub2) and found the point cube cache held twelve. In the hub2 sweep 29
  cubes were re-rendered every frame. Done on both backends: a 64-slot cache inside
  `r_shadowMapPointCacheMegs` that never evicts a cube in use, the nine-tap point filter
  as one pass over its sixteen texels, no shadow filtering for unlit fragments, and a
  quarter-second live-caster window so per-tic entities stop flipping into the static
  set at high refresh. Also on both: live casters composed over a copy of the cached
  static cube (`r_shadowMapPointCompose`), which on Vulkan brought the point phase to
  half to two thirds of its GPU time where lights have live casters (0.06 to 0.15 ms
  a frame in hub2 and the airdefense1 arena, no measurable CPU change). Done on
  OpenGL: one static entry for both ownerships, and
  timer queries only while the report is on, which were about half of that scene's
  CPU frame. Hub2 at Quality on OpenGL: 12.0 to 6.6 ms of GPU and 11.8 to 5.2 ms of
  CPU, the premium over stencil point shadows down from 5.7/4.1 ms to 1.1/0.8 ms;
  on Vulkan the mapped frame is within 0.1 ms of GPU of the stencil one in hub2 and
  storage2. These are hidden-window probe figures, not fullscreen budgets.
  Audit round (27 November 2026). A [second audit](../shadowmapping-audit-2026-11-27.md)
  of planning, map rendering and receivers on both backends fixed fourteen items.
  The cascade guard is sized in the cascade's own texels (Air Defense 1's nearest
  cascade 0.91 to 0.58 units a texel at Quality; 98.8% to 99.1% of stencil's shadow
  kept on both backends), eye depth is interpolated unclamped so pixels at the
  player's feet keep their cascade, atlas room freed by a halving is handed back,
  resident maps expire by time and not by frames drawn, OpenGL releases cubes past
  a lowered slot limit, honours the stencil supplement of a hybrid light and
  remembers a failed program load, and the static-caster signature carries
  ownership. A follow-up the same day ended the single-map collapse when a view
  slice reaches behind a cascaded light's source plane: the slice is cut where the
  light begins, and on mcc_landing, looking up under `outdoor_Main`, 68% to 87% of
  stencil's shadow is kept on both backends. Five more leads followed: an animating
  caster whose shadow cannot reach the view is left out of the map (Hub 2 on Vulkan
  with eight marines behind the camera: 49 caster draws a view to 5.5, CPU frame 3.5
  to 3.0 ms), Vulkan releases shadow memory unused for half a minute, caster passes
  keep one front face on both backends, OpenGL's moment passes prove their
  framebuffer, and Vulkan's shadow timing spans are read only after their frame slot
  retires. Vulkan then filters each PCSS-lite tap bilinearly (`r_vkShadowBilinearPCSS`,
  default 1): penumbra grain at Air Defense 1 falls from 0.048 to 0.022 with coverage
  unchanged, and soft projected shadows no longer match OpenGL pixel for pixel; `0`
  restores the match. A point light that found Vulkan's memory-bounded cube pool empty
  was drawn for a frame with no shadow, because its stencil volumes had been elided:
  the back end now reports the pool's pressure and the front end keeps point lights'
  volumes while it lasts (Hub 2 at Maximum: the "required shadow resource
  unavailable" warning in every run before, in none after). The pool ran out because
  the 512 MiB point cache was sized for 512 cubes: cubes above 512, which only the top
  shadow level draws, now get three times `r_shadowMapPointCacheMegs`, and that hall
  goes from 21 cache slots and five cubes rendered a view to 64 slots and 0.2, with
  no overflow. Cascades can now be sized by their slice's bounding sphere so that
  turning the view does not change their scale (`r_shadowMapCascadeStableExtent`, the
  number of nearest cascades; the owner chose 2 as the default): at Air Defense 1 a
  full turn resamples each cascade 8 times with the tight box and never with the
  sphere, for texels at the tight fit's worst direction on the near two; the far one,
  which would be about a third coarser, keeps the tight box. The OpenGL fix for
  lights that need a map and stencil together was then checked on screen with a
  forced case (3.25% of the view wrong before, 0.05% after; no stock view takes the
  path, and the shadow report now prints `hybrid=` to show when one does), and PBR
  receivers on both renderers skip the shadow filter where the light does not reach
  (pictures identical; the showcase overview 6.6 ms against 6.7 to 7.6 on OpenGL).
  Sunlight's soft edge then got its own rule (`r_shadowMapSunAngle`, default 1
  degree): for parallel and distant point lights PCSS-lite widens by the gap between
  caster and receiver times the sun's apparent size, where the point-source rule
  divided by the blocker's depth and left sunlight at the base radius. Contact
  shadows are unchanged, distant casters soften, coverage against stencil stays at
  99.7%, and both renderers agree. The owner kept the 1 degree default. It costs
  about 0.05 to 0.1 ms of GPU at 1440p on Vulkan in the Air Defense 1 arena (paired
  median +0.04 ms over 24 interleaved pairs) and about the same on OpenGL. The
  parallel-light branch was checked on scenery in Hangar 2, whose sunlight outside
  the hangar is a parallel light: the renderers move together at every size, and
  thin shadows thrown far turn grainy above about 2 degrees (the nine-tap filter's
  limit). Open: the default's look in motion.
  Stencil front-end work (10 November 2026). A mapped light no longer builds or
  submits the volumes it does not draw: prelit lights shed them like any other, an
  animated model gets none (the old test asked the instantiated snapshot, always
  static) and has them rebuilt when its light returns to stencil, and a caster beyond
  its shadow LOD distance stays in the map with its volume instead of putting the
  light on the stencil supplement for good. Atlas lights shed volumes only in a view
  whose atlas is certain to hold them all, and Vulkan's receiver scan no longer waits
  for entities the view cannot see. In the airdefense1 arena shadow volumes built per
  frame went from over thirty to none on both backends; the CPU frame is 0.14 ms
  shorter on OpenGL and 0.1 ms on Vulkan against the switch.
  Atlas tile sizes (10 November 2026). Quality and Ultra cut four projected atlas
  tiles and a light with both receiver ownerships takes two; convoy2's start view
  has up to eight such lights, and on Vulkan five went to stencil for the level and
  one was drawn unshadowed. The front end now sizes each atlas light's tile once the
  view is finished: full size while the view fits, else halved from the lights that
  cover the least world up, to a quarter at most. Vulkan cuts the atlas by buddy
  allocation, OpenGL's grid cell is the smallest tile, and neither evicts a projected
  tile in use. That view now maps eleven atlas passes with none on stencil; no preset
  changed and a view that fitted before renders as before.
  Projected cache memory (10 November 2026). The projected cache counted eight
  entries whatever their size, so that view drew three of its eleven atlas passes
  again every view. `r_shadowMapProjectedCacheSize` now counts full-size maps' worth
  of tile texels (default eight, the same memory ceiling) and a map cut down takes
  its share; OpenGL's cache is bounded by its atlas instead. All eleven passes are
  reused on Vulkan and OpenGL misses none. The frame-time gain
  there is small, 0.24 ms of Vulkan GPU across six alternating pairs and nothing
  resolved on OpenGL.
  Depth-only point cubes on OpenGL (10 November 2026). An OpenGL point cube also
  kept a colour cube of packed depth that only the receivers without hardware
  compare, the opt-in modern renderers and the debug overlay read. It is now made
  only while one of those needs it (`r_shadowMapPointDepthOnly`, on by default):
  resident shadow memory in the combat view 212 to 152 MiB, 64 cubes in the 512 MiB
  bound where 42 fitted, and GPU frames 0.45 ms shorter there and 0.21 ms in hub2
  over six alternating pairs.
  Static cutout casters (10 November 2026). Every cutout (alpha-tested) caster was
  classed live, so a light that reaches a grate or a wire cap copied its cached map
  and redrew the cutout every view: 25 passes a frame in convoy2's start view, 20 of
  them with no other live caster. A cutout is now live only while its coverage can
  change (`r_shadowMapStaticCutouts`, on by default): 3 passes composed there, the
  Vulkan shadow phases 1.36 to 0.71 ms, and the OpenGL frame 1.75 ms shorter on the
  GPU over six alternating pairs. Skipping the cube faces a view cannot see was
  measured afterwards and set aside: all per-view cube work is then 0.07 to 0.16 ms
  of Vulkan GPU in four scenes.
  Resident projected tiles on Vulkan (10 November 2026). Vulkan copied every reused
  projected map into the view's atlas, each view, to sample it there. A reused map
  with no moving caster is now read where it lives (`r_vkShadowSampleResident`, on
  by default): in convoy2's start view the cache phase fell from 0.54 to 0.04 ms and
  all shadow phases from 0.68 to 0.18 ms, with captures identical to the byte and
  the validation layers silent.
  Walking (10 November 2026). The cache had only been measured with the camera
  turning on the spot. Moving the player through the level showed lights rendering
  their maps again with unchanged casters: the static signature hashed whether the
  view also saw each caster's stencil volume, which flips as the player walks past.
  Without that bit a 1,200 unit walk through hub2 renders 24 fresh maps where it
  rendered 48 on Vulkan and 18 where it rendered 41 on OpenGL, and the views that
  render any fall from about 20 to 4 to 7. The picture check for it found the
  projected filter's grain following a light's tile around the atlas, so a cached
  map and the same map drawn fresh differed (19,000 pixels in hub2's start view,
  both renderers); the kernel now turns by the texel within the tile and they agree
  to within 1 pixel on Vulkan and 77 on OpenGL. One static cube for both ownerships
  of a composed Vulkan light was measured at 4 of 24 fresh maps on that walk and
  not built.
  Static membership (10 November 2026). Which still casters a map held also
  followed the camera: the shadow LOD admitted an entity's shadow within 768 units
  and dropped it beyond, and a model's first snapshot counted as the model moving
  for a quarter of a second. A static caster of a still light is now in the map at
  any distance and a first snapshot is not motion; fresh maps on four walks fall
  from 24 to 18, 79 to 63, 10 to 8 and 11 to 7, and shadow-mapped lights cast the
  shadows of still scenery beyond 768 units.
  Scratch cube pool (10 November 2026). Vulkan's pool of scratch point cubes only
  grew, to 512 cubes: one view from outside a level left 2.0 GB resident. It now has
  the cache's memory figure again as its ceiling (85 cubes at Quality) and releases
  what no view has needed for five seconds: 1.1 GB at that view, 0.6 GB ten seconds
  after it. Remaining:
  the fullscreen budgets, including whether Enhanced can map point lights.
  (Static volumes under mapped lights were measured on 11 November: about 7 ms
  and 4 MiB for all of hub2, built once, and kept so the stencil fallback stays
  instant. Under a light that moves they were built every frame, 27 a view in
  storage2's alarm room, and are now left out with the dynamic models'.)
  (A receiver pass with nothing to cast no longer sends its light to the stencil
  fallback: OpenGL cycled such a light in and out every 240 views and Vulkan never
  released it. Found by the openD3 session on Doom 3's hell1; no stock Quake 4 view
  tried shows it, so it was reproduced with a temporary switch and is pinned by
  the shared rule's self-test.)
  (On Vulkan a light whose only `noSelfShadow` casters are live, a character
  standing in it, now keeps one resident map for both receiver ownerships, as
  OpenGL does: two or three point cubes fewer in medlabs and network1, half the
  resident spotlight tiles in hub2 and medlabs, and the LOCAL map is no longer
  rendered again each time a character walks in or out.)
  (A light that moves now draws its maps directly instead of publishing
  each one to the cache, copying it and composing over the copy: 560 passes on one
  hub2 route, `r_shadowMapCacheMovingLights`.) (A light whose map failed once now stops building its stencil volumes
  again after 240 views without another failure, `r_shadowMapStencilFallbackViews`;
  before, it built them for the rest of the level.) (Shadow maps now follow the
  stencil rule for which triangles cast: open geometry stores the ones that face
  away from the light, sealed hulls keep their near shell, and the face to discard
  follows the handedness of each light's projection, `r_shadowMapCasterCulling`.
  storage2's alarm lights had been blocked by a one-sided floor.) (OpenGL's
  shadow receivers no longer normalize the stock normal-map sample, which lit
  every raised edge harder under a shadow map than without one; OpenGL now
  agrees with stencil as closely as Vulkan does.) (A still light's maps are no
  longer rendered again when two of its casters change places in the view's
  entity order, or when a rising frame rate makes a caster at rest count as moving
  again: the static signature is a sum of per-caster hashes and the oldest frame
  that counts as recent never moves back. On two walks in the airdefense1 arena
  every fresh map was for the order, 8 and 8 on Vulkan and 8 and 20 on OpenGL,
  and none is left. The world's geometry joins a still light's casters only when
  a door connects an area, which the map needs.)
  Closed 29 November 2026 ([report section 32](../performance-report.md#32-shadow-map-cost-at-the-re-tiered-ultra-fps-03-closed-29-november-2026)).
  Declared: shadow maps add at most 20% to the Ultra frame over the same lights with
  stencil shadows in hub2 and storage2 (`shadowMapShare` in
  `performance-budgets.json`). Measured fullscreen at 2560x1440 on build `g31640258`:
  10.7% and 11.7% on OpenGL, 12.0% and 11.4% on Vulkan (0.69 to 0.92 ms of frames of
  6.4 to 8.9 ms; all shadows together 21 to 28%). Pictures at the reference poses, the
  game stopped: the mapped picture keeps 97.8/97.9% of stencil's shadow in hub2,
  98.6/99.3% in Air Defense 1 and 99.3/99.5% in convoy1 (OpenGL/Vulkan), the rest
  being the soft edge; storage2's pose shows no shadow and its two pictures are
  equal. The tier budgets were redeclared from the first full gate (report section
  35). The open question of Enhanced is answered by measurement: with its point
  lights mapped it runs hub2 at 4.89 ms on OpenGL and 5.54 ms on Vulkan against 3.34
  and 3.49 ms, inside its 144/90 class; the shadow ladder of 27 November is unchanged.
- [x] **FPS-04 — P1, implementation: post-processing chain cost.** Price and reduce the
  screen-space passes the current Ultra adds: SSAO (full resolution on OpenGL; the
  half-resolution path exists only on Vulkan and only below 32 samples), motion blur
  (16 samples), the HDR tone map (3 ms in airdefense1 at 16x MSAA), bloom (5 mips) and
  SMAA ultra: 10-14 ms per frame at 16 samples on OpenGL, 4-6 ms at 8 samples on Vulkan.
  Bring the half-resolution SSAO to OpenGL, merge passes that read the same
  scene target, make the resolves MSAA-aware so the tone map does not pay a second
  resolve, and set the sample counts per tier. Close when the post chain at the
  re-tiered Ultra costs less than a declared budget per scene on both backends and the
  feature ladders show each pass within its share.
  Closed 12 November 2026. FPS-02 had already taken motion blur and 16-sample MSAA out of
  Ultra, so the chain left to price was SSAO, bloom, the tone map and SMAA. Vulkan already
  did what this item asked of OpenGL; OpenGL now does the same. SSAO follows
  `r_ssaoResolution` on both renderers (automatic: full resolution at Ultra's 32 samples,
  half below, so Quality and Enhanced draw the two half-resolution passes of
  `VK_Post_DrawSSAOHalf`, `RB_DrawSSAOHalf` on OpenGL). The classic SSAO pass writes only
  its factor and the blend unit multiplies it into every sample of the multisampled scene,
  instead of resolving the scene into `_currentRender` first; native PBR's occlusion
  field, the full-resolution debug view and `r_glSSAOReferenceComposition 1` (a validation
  switch) keep the copy. The bloom/tone-map composite no longer resolves the finished scene
  a second time: every later reader in the view takes its own copy. At Ultra the OpenGL
  chain resolves the scene twice a frame instead of four times, as Vulkan does; these are
  the merged scene reads and MSAA-aware resolves. Sample counts per tier stay as FPS-02 set
  them (SSAO 32/20/12, bloom 5 levels, SMAA ultra/high/high, motion blur Maximum only); the
  price list below is their justification. Measured on the reference laptop with in-launch
  GPU ladders in hidden 2560x1440 windows (`rendererBenchmarkCapture` GPU time, toggles
  against neighbouring base windows), hub2, storage2, the Air Defense 1 arena, Air Defense
  1 and convoy1: the OpenGL Ultra frame is 0.4-0.7 ms of GPU shorter, its chain 0.7-1.1 ms
  cheaper (hub2 3.71 to 2.63 ms), and OpenGL Quality's SSAO 0.4-0.55 ms cheaper. Declared
  Ultra budgets for the whole chain, the worse backend plus 25%: hub2 3.3, storage2 5.0,
  arena 2.4 (combat and effects), Air Defense 1 1.7 and convoy1 1.5 ms. Per-pass shares
  of the 13.3 ms Ultra class frame: SSAO 22.5% (3.0 ms), tone map 7.5% (1.0), bloom 6%
  (0.8), SMAA 4.5% (0.6). Every scene and pass is inside them on both backends; before
  this change four of the five OpenGL chains, the OpenGL tone map (1.17 ms in storage2)
  and bloom (0.83 ms in convoy1) were over. The vehicle level was not priced. The
  fullscreen ladders of the same toggles lost the foreground in six of 30 launches on the
  shared machine; where they held they agree in order of cost, and the Vulkan hub2 chain
  was 3.66 ms of a 7.7 ms frame. Pictures: multiply composition matches the copy within
  one level on at most 439 pixels per pose; half resolution matches full within one level
  at the 99th percentile, and the PBR laboratory's matched control now holds OpenGL to
  Vulkan's limits (2.07 levels mean, +0.02 bias, 1.1% more darkened pixels; the SSAO
  controls pass 10/10 on both renderers). Outside the gate: bloom's full-resolution
  first level (a look change) and Ultra's SSAO resolution (the user's choice, about 1 ms).
  See [report section 12](../performance-report.md#12-post-processing-chain-fps-04).
  Follow-up, 13 November 2026: OpenGL's SSAO world-depth snapshot is drawn into a depth
  target of its own and resolved where SSAO reads it, and the finished depth is copied
  once per view; hub2 and storage2 are 0.6-1.05 ms faster at Quality and Ultra, outdoor
  poses unchanged ([report section 12.8](../performance-report.md#128-opengls-ssao-depth-copies-follow-up)).
- [x] **FPS-05 — P1, decision and implementation: MSAA and the HDR scene target.** The
  Ultra recipe requests 16 samples; OpenGL renders them on this GPU (`GL_MAX_SAMPLES` 32)
  into an RGBA16F target at 2560x1440, where MSAA 4 alone doubles the airdefense1 frame
  rate, while the Vulkan backend clamps the request to the device's 8 colour samples
  (`Forward render target MSAA: requested 16, effective 8`), so the two backends render
  different Ultra images and the Vulkan Ultra is 1.7-2.7x faster for that reason alone.
  Measure 16/8/4/2/0 with and without the HDR target and with SMAA/TAA alternatives on
  both backends (16/4/0 and 8/4/0 are in the report), declare the sample-count policy
  per tier and resolution so that a preset means the same sample count on both backends,
  and make the resolve and the sample count visible in `gfxInfo` and the settings menu.
  Close when the chosen Ultra sample count is justified by the measurements in the
  report, both backends honour it or report the clamp, and the settings menu names the
  trade-off.
  Closed 13 November 2026. FPS-02 had already moved Ultra to 4x; this item priced every
  count and fixed the policy. In-launch GPU ladders in hidden 2560x1440 windows at the five
  reference poses (`rendererBenchmarkCapture` GPU time against neighbouring Ultra base
  windows; both backends rebuild the scene target on an `r_multiSamples` change): OpenGL draws
  16 samples at 2.0-2.5 times the 4x frame (6.0-10.9 ms more) while the Vulkan renderer never
  draws more than 8 (`VK_Image_SelectSampleCount`), so the old Maximum was two images; 8x
  costs 0.75-1.7 ms over 4x on OpenGL and 1.8-2.5 ms on Vulkan; 4x + SMAA ultra is within
  -0.7 to +0.3 ms of SMAA alone on OpenGL (SMAA works harder without MSAA) and 0.6-1.6 ms on
  Vulkan; TAA alone costs what SMAA alone does; the LDR target saves 0.1-1.3 ms but clips
  the highlights the tone map and bloom need, so tone-mapping tiers keep RGBA16F. Policy:
  Ultra keeps 4x + SMAA ultra, Quality 2x + SMAA high, Enhanced SMAA high without MSAA, and
  Maximum asks for 8x instead of 16x, the most the Vulkan renderer draws, so every preset
  draws one image on both renderers; the presets self-test refuses a preset above 8. The
  count does not change with resolution (MSAA scales with the pixel count; render scale or
  a lower tier is the lever above 2560x1440). 16x stays a manual OpenGL choice. Visible:
  `gfxInfo` reports `reason=vulkan-clamp` and a line of the last frame's resolves (each
  copy out of a multisampled target), `r_multiSamplesEffective` (read-only) holds the count
  the last main scene drew with, and the settings menu's MSAA row carries a note naming the
  trade-off and, where the renderer draws fewer samples than applied, a line naming the
  count, in all twelve languages. Checked: captures of the page on Vulkan at a 16x request
  (the clamp line names 8x) and OpenGL (no line), the presets self-test on both, the new
  `msaa_status` case of `ui_settings_service.py`. See
  [report section 13](../performance-report.md#13-msaa-and-the-hdr-scene-target-fps-05).
- [ ] **FPS-06 — P1, investigation and implementation: equal-settings regressions.** At
  the 0.13.2 settings the current build is slower than 0.13.2 on OpenGL by a constant
  1.0-1.2 ms per frame in storage2 (0.9-1.0 ms of it in the draw phase, in every window
  of the drift launches; airdefense1 is within 0.05 ms) and spends more spike frames in
  the effects wave (183 against 17 over three warm launches); the 2 October build
  (834564945) is within 3% of 0.13.2, so the storage2 regression entered after it. On
  Vulkan the current build is slower in every scene, +0.8 to +2.3 ms per frame (+24-50%),
  85-90% of it in the draw phase, where 0.13.2's Vulkan backend was 4-25% faster than its
  OpenGL one; 1.3 ms of the airdefense1 share is the soft-particle depth capture, a
  feature the 0.13.2 backend did not draw, which leaves the forward pass and resolves the
  8-sample depth per view (four times OpenGL's cost for the same effect), and the current
  build issues 7-15% more draws in the airdefense1 scenes. In storage2 the difference is
  the retained HUD: its layer composition binds an offscreen target per layer and mask,
  every bind flushes the pending 2D batch as a full-screen view, and the frame carries 17
  two-dimensional views and 34 render-target commands against the classic HUD's 7 and 17
  (`r_rendererMetrics 2`), about 0.4 ms of main-thread time on OpenGL and render-pass
  boundaries with attachment store and load on Vulkan, where that scene is GPU-bound.
  Presentation interpolation, the light grid, reverb, the portal cull and the five Vulkan
  backend features that stay on at the 0.13.2 settings (snapshot retention, window-view
  multisampling, the portal-sky mask, ARB program translation, the precise frame wait)
  cost nothing measurable. Compose the retained HUD's layers in one offscreen pass, or
  with scissor and stencil instead of per-layer targets, so the HUD adds one 2D view like
  the classic one; make the Vulkan soft-particle capture read the prepass depth without a
  render-pass break; the bisection (one build per week at the 0.13.2 settings against the
  0.13.2 rebuild) places the storage2 step between the 2 October and 15 October builds,
  around the 8 October commit that made the retained HUD the gameplay HUD, so the HUD
  composition is the fix to verify; then fix or document each remaining component. Close when the current build at the 0.13.2
  settings is within 3% average and 10% p99 of 0.13.2 on every suite scene on both
  backends.
  Progress, 22 November: the storage2 composition was the Strogg gauges' static grain (the
  level follows the player's conversion, so its HUD is the Strogg one). Ten translated
  tiles of the installed `s_static` texture under each gauge's fill mask took the general
  masked path every frame, six offscreen targets in all, and the moving transform kept the
  Strogg HUD document from replaying. The grain is now one stationary quad with scrolling
  repeating texture coordinates, the EKG's own construction
  (`tools/ui/remastered_hud_status.py`; no engine change). Hidden-window counts at the
  0.13.2 settings: storage2 7 two-dimensional views and 18 render-target commands with the
  retained HUD against 17 and 34 before and the classic HUD's 7 and 17, and the same 7 and
  18 in all seven suite scenes. The retained HUD's own main-thread time fell from 0.37-0.94
  to 0.19-0.33 ms a frame (median of 30 frames, three launches each, on a shared machine).
  At rest the gauge differs from the tiled sheet in a quarter of its pixels, mostly by one
  level of 255 and by seven at most, identically on OpenGL and Vulkan; in motion it scrolls
  at the same rate. An engine path that cut the mask to each tile was tried first and set
  aside: it removed the targets but raised the HUD's own time. Still open: the fullscreen
  frame times of this change against 0.13.2, which need the machine and its display to
  themselves; bisection pass 2. See
  [report section 18](../performance-report.md#18-the-retained-huds-composition-fps-06-22-november-2026).
  The Vulkan depth capture, the same day: two timing phases (`feedbackDepthResolve`,
  `feedbackDepthCopy`) put 0.60 ms of each capture in the multisample resolve and 0.04 ms
  in the copy, and the outdoor scenes take two captures a frame, one in the portal-sky
  view and one in the main view, both for soft particles and both needed. The resolve was
  not the cost: after it the multisampled depth target was moved to the sampled layout and
  straight back to the attachment layout, which on the reference GPU costs a pass over
  every sample. A depth capture now leaves the target an attachment
  (`r_vkDepthCaptureLayoutReference 1` restores the transitions). At the 0.13.2 settings
  the resolve is 0.12-0.15 ms where it was 0.58-0.64 ms in five scenes (0.18-0.21 from 0.85
  in storage2), a frame with a portal sky saves about 1 ms of GPU time and an indoor frame
  about 0.5 ms; at today's Ultra (4 samples, three captures a frame in airdefense1) it is
  0.08 ms from 0.31 ms. Pictures are identical with the game stopped in four scenes and
  the validation layer is silent in five. The capture is the same resolve into the same
  image, so this is not the prepass-depth read the original plan named; that read is no
  longer needed for the cost. Still open on Vulkan: the 7-15% more draws in the
  airdefense1 scenes and the remainder in storage2, and fullscreen frame times. See
  [report section 19](../performance-report.md#19-the-vulkan-depth-capture-fps-06-22-november-2026).
  Fullscreen, 29 November ([report section 34](../performance-report.md#34-against-0132-at-its-own-settings-fps-06-29-november-2026)):
  the seven timed scenes, two interleaved launches per build, build `g31640258` at
  `eq-0132-ultra` against the 0.13.2 rebuild. OpenGL: the current build's mean frame is
  3.9 to 12.8% shorter in every scene (storage2, where the regression was found, 2.69
  against 3.08 ms). Its p99 is inside 10% in convoy1, hub2 and the walker and outside
  in the three Air Defense scenes and storage2 (+13 to +40%): 0.13.2 was GPU-bound on
  every frame and even, where the current build draws a frame without a game tic in
  4.8 ms and one with a tic in 7.7 ms (combat wave), so its p99 is the tic frame. Under
  a 60 Hz cap its work per frame is below 0.13.2's at the median and in the tail (6.17
  and 11.92 ms against 7.27 and 17.51 ms). Vulkan: +8.9 to +20.3% at equal settings; a
  new profile, `eq-0132-ultra-work`, turns off soft particles and the heat-haze depth
  test, which cost 0.2 to 0.85 ms a frame at eight samples and which 0.13.2's Vulkan
  backend did not draw, and leaves +0.8 to +7.4% (0.03 to 0.48 ms), inside the bound in
  storage2, convoy1 and the walker. The shared cvars were diffed again; nothing else
  that reaches the renderer differs. Open: evening out OpenGL's uncapped frames (the
  tic frame's pose and shadow-volume work, with FPS-08 and REN-07) and the 1 to 4
  points of GPU work on Vulkan in the Air Defense scenes and hub2.
- [ ] **FPS-07 — P1, implementation: hitch catalog.** Attribute and remove the stalls the
  matrices recorded: 2.0 s and 3.0 s draw stalls in a cold convoy1 pass at the current
  Ultra, periodic 100-124 ms draw frames in hub2 at the same sweep direction every turn,
  a 393 ms storage2 frame (134 ms of events, 252 ms of draw), and the first-use events of
  the `hitch_firstuse` scenario (weapons, first spawns, first explosion, scope, flashlight)
  and the level transition. Close when each class is attributed in the report, fixed or
  given a declared budget, and the hitch scenario shows no frame above a declared ceiling
  outside level loads on both backends.
  Progress, 17 November (multiplayer): a player or bot arriving with a model
  nobody had used yet had its declaration, head, skin and images read from
  disk mid-match, on the server and on every client that could see them, and
  the first fall of a match read its damage definition the same way. A
  six-bot match logged 53 such loads; it now logs none, with every player
  model loaded with the map (`g_precachePlayerModels`) at no measurable cost
  in load time ([measured](../mp-audit-2026-11-17.md#measured)).
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): multiplayer
  `FindEntityDef` answers from a per-map cache; item timers collect their
  items once a send instead of three passes over every entity slot a
  recipient; an item whose model does not move keeps its PVS areas instead of
  dropping them every tic; the local HUD is published once a frame, not once
  a prediction pass; entities that are neither networked nor map entities
  skip the snapshot PVS test. None of these was measured.
  Level loads and startup, 21 November ([loading presentation](../loading-presentation.md)):
  the startup and loading screens presented only when the work offered a
  frame, through two pacers that held them near 30 and 60 Hz, so an Air
  Defense 1 load showed 157 frames in 6.5 s (a 22 ms median between frames,
  p95 93 ms) with a freeze of up to 2.8 s while the opening cinematic was
  skipped, and startup a 25 ms median (p95 65 ms). One pacer
  (`LoadingFramePacer`) now presents both at the display's refresh or a whole
  divisor of it of at most 90 Hz, holding presentation under 40% of the time;
  `idCommon::LoadingCheckpoint` offers frames between the items of every long
  stretch the stall sampler named (declarations, map entities, the cinematic
  skip, script statements, stock menus, `.proc` and collision parsing, image
  headers, zip seeks); waits for worker parses keep presenting; paced frames
  skip the frame limiter's sleep; and the hit-material search, the script
  compiler's constant lookup and font atlas rasterisation that filled the gaps
  are indexed or parallel, with identical results. The same load now shows
  389 frames at a 16.7 ms median (p95 22-23 ms, worst 54-60 ms) in the same
  time, and startup a 17 ms median (p95 30-33 ms), on both renderers.
  `com_loadingFrameTrace 1` reports each period, `2` the call path behind each
  gap. The hand-off into a single-player level, 200-380 ms with the last
  loading frame on screen, now has no gap over about 50 ms: the Windows working-set
  trim after each load is gone (100-130 ms, and most of multiplayer's 720 ms),
  the start-of-level autosave writes on the checkpoint storage worker, and the
  level's first view is drawn once, unseen, behind the loading screen
  (`LOADING_HANDOFF` in the trace). A `+map` launch hands the startup view
  straight to the loading screen instead of fading to black and holding black
  (longest gap 23-43 ms, Cryofac included). Still open in this class: building a
  retained document (50-80 ms, not divisible), single large reads and
  animations (40-60 ms), and a multiplayer client's first frame (120-240 ms).
  Progress, 28 November: skipping a cinematic in play froze the last picture
  for the whole fast-forward (1.3 s for Air Defense 1's opening, 11,624 game
  frames in one `RunFrame`). The skip now runs 33 ms of it between presented
  frames, which show the last picture softened with a small spinner, and ends
  on the same game frame, about 40 ms later in all
  ([skipping the intro in play](../airdefense1-optimization-evidence.md#2026-11-28-skipping-the-intro-in-play)).
  The fast-forward's own cost (0.12 ms a game frame) is attributed: effects
  17-25%, physics 14-18%, AI 8-16%, scripts under 2%; the only waste, a
  per-think dictionary lookup (about 1%), is removed. The rest is simulation the
  level needs after the skip, so further cuts belong to the particle runtime.
  Applying a preset and restarting the renderer, 28 November ([report section 29](../performance-report.md#29-applying-a-preset-and-restarting-the-renderer-fps-07-28-november-2026)):
  the system check's Apply queued a full `vid_restart` and `s_restart` for any
  change, 3.2 to 3.9 s with nothing presented before the main menu; it now
  asks the rule a first launch uses and restarts only what cannot take the
  new values (nothing, for a preset on Vulkan or a plain OpenGL window), so
  the menu's first frame comes 0.09 to 0.18 s after the answer. A restart
  itself spent 1.55 s of its 2.6 to 2.7 s in the retained interface, which
  parsed every loaded document again from source and decoded each snapshot's
  copy of that source; documents are loaded from the parsed model they
  already have and a snapshot the same document wrote is recognised by its
  identity's bytes, for a refresh of 0.32 to 0.36 s and a first frame at 1.6
  to 1.7 s. Left: the device and image reload (about a second), the hidden
  documents rebuilt before the first frame, and a picture to show meanwhile.
  The catalog again, 29 November ([report section 33](../performance-report.md#33-the-hitch-catalog-again-fps-07-29-november-2026)),
  fullscreen on build `g31640258`. First use: `give all`, the first explosion, shot,
  scope and flashlight take 8.6 to 22.6 ms for their longest frame on both backends at
  Ultra and Quality, with window medians of 5.4 to 9.6 ms. Declared ceiling 33 ms
  (`hitchCeilings` in `performance-budgets.json`); `performance_suite.py hitch --runs`
  checks it and passes (20 of 20). The first spawn of a gladiator or light tank still
  takes 110 to 200 ms in the `commands` phase, as on 0.13.2: it is the console `spawn`
  command loading a class the map did not precache, which campaign spawners do through
  their `def_` keys, so it is exempt and recorded. Sustained: over the gate's 390,000
  Ultra frames hub2 has no frame above 25 ms on OpenGL (it had 100 to 124 ms frames
  every turn), and the level transition none above 16 ms. Load-time classes are
  declared at their measured values (a retained document's first build 80 ms, a single
  large read 60 ms, a multiplayer client's first frame 240 ms, the first frame after a
  renderer restart 1.7 s). What is left is one class: a frame of 40 to 100 ms in the
  event pump about once a minute (94 in 234 passes). The 0.13.2 build shows it at the
  same rate in the same campaign, it occurs in hidden windows and with `in_joystick 0`,
  and the storage2 frame of the first catalog was one, so it is neither a regression
  nor the renderer; what on the machine causes it is not found. Close when it is
  identified, or shown absent with overlay and peripheral software closed.
- [ ] **FPS-08 — P2, implementation: CPU-side renderer and game cost.** The HF-07
  attribution found the Quality frame CPU-bound on one thread (tic, scene front end and
  Vulkan recording in turn); the render-thread prototype's first stage gained 0.5 ms
  there and nothing at the GPU-bound Ultra (within 0.4 ms in the Vulkan ladders, with
  4 ms of the frame moved into the session phase and longer tails).
  Measure the front end, backend submission (OpenGL draw submission with shadow maps) and
  game tic per scene from the attribution runs, land the stage-2 overlap under REN-07,
  and reduce the front-end and tic work the attribution names. Close when the CPU-bound
  scenes meet their declared budgets with the GPU as the limit; shared with HF-07.
  Progress, 18 November ([report section 15](../performance-report.md#15-cpu-profile-of-the-stock-combat-and-hub2-scenes-fps-08-evidence-18-november-2026)):
  a CPU profile of the stock combat and hub2 scenes ranks the main thread's
  work: BSE effects 10.6%, point-cube render-target switches 2.7%, depth copies
  2.2%, posed MD5 bounds 2.0%, per-frame static buffers 1.8%. The faded-decal
  pass now skips decals with nothing to remove (exact; 4.9% to 0.9% of the
  combat front end, `r_decalFadeEarlyOut`). A framebuffer per cube face was
  measured and reverted: the driver charges for the switch, not the attachment.
  OpenGL point cubes are now drawn into one layered target, the vertex shader
  naming each face (`r_shadowMapPointLayered`, bit-identical): non-drawing cube
  work fell from 0.80 to 0.49 of caster drawing in hub2 with the cache off and
  from 3.26 to 1.11 in the composing combat wave. Each cube still makes two
  switches, to it and back to the scene target.
  BSE particles ([report section 16](../performance-report.md#16-the-bse-particle-runtime-fps-08-18-november-2026)):
  expiry stops at the first live particle of an end-time-ordered list and
  spawning appends at its tail (`bse_particleListEarlyOut`), and the next
  particle is fetched while one is drawn (`bse_particlePrefetch`); both exact.
  Effects' per-frame work fell to 0.77 of before in the combat wave (servicing
  0.43, the expiry walk 0.03) and to 0.47 in hub2. Fused surface bounds and
  two-ahead prefetching were measured slower and dropped.
  GPU particles, 21 November ([report section 17](../performance-report.md#17-what-gpu-particles-could-save-fps-08-21-november-2026)):
  drawing effects costs 2-4 ms of the combat wave's CPU frame (`bse_render`
  A/B on both renderers). GPU evaluation would remove only the CPU particle
  geometry, 46% of that or about 1-1.3 ms; the soft-particle draws and depth
  copy stay. Physics particles must stay on the CPU for stock behavior.
  Effects, 28 November ([report section 30](../performance-report.md#30-effects-the-portal-sky-and-the-particle-hot-path-fps-08-28-november-2026)):
  a portal sky culls effects like any other view (`bse_cullPortalSky`), where it
  had every live effect in the map built for it each frame and the ones it
  faced drawn behind its walls; each effect keeps its portal-area lookups
  between views. Particles take one range reduction for a sine and cosine
  (`bse_fastTrig`, within 2 units in the last place), evaluate envelopes in
  place, round colours and bound surfaces without library calls, and find
  their place in a list from its tail. `bse_speeds 1` prints the time. Effects
  cost 3.5 ms a tic where they cost 8.4 in a 29,000-particle stress scene and
  0.45 to 0.75 ms where they cost 1.0 to 1.3 in the combat wave. That takes
  most of what GPU particles could have saved (now under 0.3 ms there), so
  they are not planned; `bse_scale` thins the wave's particles by a fifth at
  most and no preset lowers it.
  Renderer round, 25 November ([report section 22](../performance-report.md#22-a-renderer-round-copies-layouts-and-posed-bounds-fps-08-25-november-2026)):
  a stack-sampler profile of the combat wave on both backends and a read of the
  frame paths. A pose drawn between tics takes its bounds from the tic's exact
  bounds, widened by the distance the joints travelled, where it used to skin
  the whole mesh for them on every rendered frame (`r_posedBoundsFromReference`;
  never outside in 20,000 poses, about a unit wider; bounds skinning from 0.99
  to 0.62 of the draw skinning at one rendered frame a tic). OpenGL copies the
  view for a post-process pass only when a material samples it, and the depth
  buffer for the light grid only where that pass draws: a Quality frame on a
  light grid map makes 3 depth and 2 colour copies where it made 10 and 3,
  pictures identical (`r_postProcessCaptureOnDemand`,
  `r_lightGridDepthOnDemand`). Vulkan no longer moves multisampled depth to the
  sampled layout when its target is unbound or its depth is resolved
  (`r_vkDepthTargetLayoutReference`; two fewer barriers a frame, about 0.1 ms
  of GPU time at 2x and 0.3 ms at 8x at 2560x1440). Fixed with them: area
  references sharing the view's visibility stamp, a freed frame-temp overflow
  block that a touch revived for good, the underwater view's frame-counted
  clock, and a Vulkan pipeline set that stayed full. The section ranks what was
  read and left: shadow volume vertices copied into Vulkan's frame ring (1 MB
  a frame in hub2 at Balanced), the receiver scan for shadow-map admission,
  a static block a frame for every skinned surface, OpenGL's light grid and
  soft-particle state, and the post chain's plain copies.
  Renderer round continued, 25 November ([report section 23](../performance-report.md#23-the-renderer-round-continued-state-queries-and-the-receiver-scan-fps-08-25-november-2026)):
  each lead of section 22 measured before it was touched. OpenGL asked the
  driver 49 state queries a frame at Quality, about 70 in the combat wave, for
  values the renderer had set itself (the scissor test around clears and
  copies, framebuffer bindings around copies, the viewport after SSAO), and a
  query makes a driver with a worker thread finish everything queued first:
  21% and 33% of the main thread's running samples in the two profiles that
  caught the driver using its thread. The OpenGL module now records what its
  setters set and answers the queries itself (`GLQueryShadow.h`,
  `r_glStateQueries`), and a copy takes the state it restores from the bound
  target (`r_glCopyTargetState`): between one and two queries a frame reach
  the driver, pictures identical, no difference in the check modes in any
  preset. Not measured: frame time with the driver's thread in use, which the
  application cannot switch on. Vulkan's receiver scan for shadow-map
  admission is corrected from the interaction that changed instead of
  rescanned (`r_shadowMapReceiverScanIncremental`): 4,948 interactions tested
  a frame in the combat wave become 651, verdicts identical. Set aside on
  measurement: the light grid state (0.02 ms a frame), back-side tangents
  (0.03%), the deformation record clear (every memset together 0.27%). Left:
  stencil shadow volumes in Vulkan's frame ring (0.8 to 0.9 MB of 1.2 MB a
  frame at Performance and Balanced in hub2, vertices and indexes about
  evenly; needs resident copies with a key that outlives the frame), every
  index list copied each frame, a static block a frame for skinned surfaces,
  the post chain's copies, the legacy HUD's state, and the unverified subview
  crop under Resolution Scale.
  Resident shadow volumes, 26 November ([report section 24](../performance-report.md#24-resident-stencil-shadow-volumes-on-vulkan-fps-08-26-november-2026)):
  the largest lead section 23 left. At Performance and Balanced Vulkan copied
  both streams of every stencil volume into the frame rings each frame, 965 kB of
  the 1,465 kB a frame the rings took over a revolution of the hub2 sweep, and
  half to three quarters of those bytes belong to prelight volumes that never
  change.
  A volume's vertex stream is now resident like a surface's
  (`r_vkStaticGeometry`, keyed on the vertex cache block and its serial), and
  the index list of a volume that owns its block rides on that block's
  identity, since the surface allocates and frees the two together
  (`r_vkStaticShadowVolumes`). The rings take 781 kB a frame, 275 kB of it
  volumes; the main thread spends 0.3 to 0.7 ms less a frame at a static hub2
  view (three launches, phases alternating inside each, every pair lower),
  which prices a megabyte copied into the rings at 0.4 to 0.9 ms rather than
  the 0.14 ms assumed before. Pictures identical; 212,939 draws of resident
  streams compared with their sources in six maps, none different. Left: the
  index lists of static volumes cast from entity surfaces (they need an
  identity of their own), a surface's own index list, which could ride on its
  vertex block the same way (122 kB a frame at every preset), and 0.4 MB a
  frame of vertex streams that are not resident at Quality.
  A surface's own index list, 26 November ([report section 25](../performance-report.md#25-a-surfaces-own-index-list-on-vulkan-fps-08-26-november-2026)):
  section 24's first lead. Vulkan copied every index list into the frame ring
  each frame, 122 kB a frame of them (hub2 sweep, every preset) the list a
  surface whose vertices are already resident draws itself with. That list
  now rides on the surface's vertex block as a prelight volume's does: the
  surface owns block and list alike, and what rebuilds a kept surface in
  place frees its vertex caches first (`r_vkStaticSurfaceIndexes`; asked for
  only beside a resident vertex stream, after the per-frame memo). The rings
  take 671 kB a frame at Balanced and 691 at Quality where they took 789 and
  810. The time was not resolved from the machine's noise (two undisturbed
  pairs 0.035 ms a frame lower; section 24's price gives 0.05 to 0.11 ms).
  Pictures identical; 329,735 draws of resident streams compared with their
  sources in six maps and across a map change, none different. Left: the
  index lists that belong to an interaction (a light's subset over a resident
  surface, 105 kB a frame, and a static volume cast from an entity's
  surface), which need an index cache block of their own, and the vertex
  streams that are not resident at Quality.
  The vertex streams Quality copies, 26 November ([report section 26](../performance-report.md#26-the-vertex-streams-quality-copies-every-frame-fps-08-26-november-2026)):
  looked into, and left as they are. 401 of the 427 kB a frame (hub2 sweep)
  are skinned meshes, posed anew each frame, each copied once; 83% of the
  bytes differ from the frame before. Quality has more of them than Balanced
  (156 kB) because a shadow map draws the caster mesh itself where a stencil
  shadow draws a volume built from it, and because
  `r_shadowMapConservativeCasters` submits casters whose own interaction is
  not visible (109 kB). The whole row costs 0.16 to 0.36 ms a frame by
  section 24's price. Weighed and not taken: position-only streams for
  meshes only shadow maps draw (bound about 200 kB a frame; a second caster
  vertex layout), the conservative caster rule itself, and meshes posed into
  the pose they had (70 kB). `rendererVulkanMemoryInfo` now prints
  `deformedVertexBytes`, the share of generated models in what the ring
  takes. Left: the index lists that belong to an interaction, as above.
  An interaction's index lists, 26 November ([report section 27](../performance-report.md#27-an-interactions-index-lists-on-vulkan-fps-08-26-november-2026)):
  the lead above. A light's index subset over a surface and a stencil volume
  cast from an entity's surface live on the heap with no identity the
  executor can trust. In the Vulkan module a surface interaction that has
  been linked for 150 ms is given index cache blocks for those lists
  (`R_InteractionIndexBlockDue`; never one rebuilt every tic, nor under the
  render thread), and the executor keeps a resident copy under the block's
  serial (`r_vkStaticInteractionIndexes`). The rings take 589 kB a frame at
  Quality where they took 687, and 535 at Balanced where they took 656 (hub2
  sweep). Time not measured on the loaded machine (0.04 to 0.11 ms by section
  24's price). Pictures identical; 285,610 draws compared with their sources
  in six maps and across a map change, none different. What the rings still
  take in that view is geometry built anew every frame or tic.
  A hardening round, 28 November ([report section 28](../performance-report.md#28-a-hardening-round-what-gives-way-and-one-saving-fps-08-28-november-2026)):
  four reads of the renderers for what gives way under a full table, a device
  limit, a restart or a malformed file, each finding checked against the code
  before it was changed. Vulkan: the special, post, temporal-resolve and
  scene-scale pipeline sets recover when full, as the stage set does, and a
  special getter builds nothing for a set with no room
  (`r_vkPipelineSetTestLimit` exercises it: one retirement, pictures
  identical); strict pipeline lookups key on alpha to coverage; the upload
  memos are forgotten when an open recording meets another front-end frame
  (three times in a hub2 launch); a depth atlas the device cannot allocate is
  halved once instead of retried every view; the sampler cache holds 1,024
  and answers with the nearest sampler when full; a window with no extent
  does not fail a start. OpenGL: a device restart releases the save preview
  and the video capture ring; a scratch image that got fewer samples than it
  asked for is not reallocated every frame; the exposure pyramid reaches one
  texel up to 16,384 pixels; the soft-particle stage writes its uniforms
  through the value record (461 to 13 writes a frame). Loaders and front end:
  the MD3 shader record, constructor, failed load and frame range; a failed
  `.proc` load no longer retained; prelight shadow indexes, ASE material
  references, converter results, MD5 joint parents and fog materials without
  a stage checked; 22 geometry-sized stack buffers moved to the stack-or-heap
  macro. `tools/tests/renderer_hardening_contract.py` holds each fix. The
  section lists what was exercised at run time, what was only read, and the
  leads left: the per-space shadow uniform block and the per-draw buffer
  binds on Vulkan, and the gamma pass's full-window copy on both renderers.
  The first lead, taken the same day ([28.7](../performance-report.md#287-the-shadow-caches-keep-each-worlds-maps)):
  the shadow map caches emptied themselves whenever a view of another render
  world prepared, so a GUI's model window beside the game left neither world
  a cached map. Each world keeps its own entries now (`ShadowMapCacheWorlds.h`,
  `tools/tests/renderer_shadow_cache_worlds.py`): with such a window in view
  in hub2, Vulkan's game view uses 11 cached maps where it used none and
  redrew 7 point maps a frame, and OpenGL reuses 47 of 59 shadow passes
  where it reused none. Found testing it (28.8): a model window in a GUI on
  a world surface asked for its scene from inside the view that shows the
  GUI, which flushed the half-drawn GUI full screen and replaced the primary
  view the back ends look for; that scene is refused, and the GUI draws
  without the model.
  Awakening M01 outdoor battle resolved, 4 December ([report section 36](../performance-report.md#36-the-awakenings-outdoor-battle-resolved-fps-08-4-december-2026)):
  resolved the `game/m01_stranarus_trench1` landing-zone battle slowdown so
  Ultra (75/45), Quality (100/60), and Enhanced (144/90) all pass at 2560x1440
  on both OpenGL and Vulkan on the RTX 4060 Laptop (LZ Ultra GL 17.39/27.44 ->
  9.74-10.97/14.70-21.19 ms, VK 11.80/23.60 -> 9.81-9.85/11.48-13.07 ms;
  Quality GL 6.94/11.60 ms, VK 6.64/11.90 ms; Enhanced GL 5.56/10.07 ms, VK
  5.59/10.60 ms; all five outdoor M01 spots 101-134 fps mean and 62-100 fps 1%
  low). Changes: gated OpenGL's per-frame `EndFrame` `GL_CheckErrors()` query
  under `r_ignoreGLErrors && R_GLShadow_QueriesEnabled() && !R_ImagePolicyActive()`
  (cutting driver queries from 1.40 to 0.33-0.40/frame and Quality GL from
  10.91/20.39 to 6.94/11.60 ms in a paired A/B), layered OpenGL `GLOBAL`
  projected/CSM shadow passes directly over `LOCAL` (`r_shadowMapLayerGlobalOnLocal`,
  halving atlas tiles/updates/far blits) with shadow depth-sampling, TMU,
  uniform, and per-space light-project caching, enabled Vulkan perforated
  local-depth reuse + cross-view clean-light receiver caching (`compared=502816
  mismatches=0`, blocker scan 2.60% -> 0.00%) + per-space light-project caching
  (`VK_CreateSingleDrawInteractions` 2.22% -> 1.27%), reduced entity/interaction
  churn via `AllocAndLinkEmpty` and in-place `DM_STATIC`/`DM_CACHED`
  `UpdateEntityDef` reuse, added contiguous clip-sector entry arrays
  (`ClipModelsTouchingBounds` 4.38% -> 0.35% GL, 4.11% -> 0.27% VK), reused
  reference-pose bounds in `idAnimator::GetBounds` (`g_animatorBoundsFromReference`,
  0 outside bounds in >58k checks, `TransformVertsNew` 2.26% -> 0.35% GL,
  1.80% -> 0.07% VK), added bit-identical SSE2 `DecalPointCull` (137,446-vertex
  verification), and removed UI register `dynamic_cast`. Same-tick frozen
  screenshots on OpenGL and Vulkan show 0 differing world pixels (`max_delta=0`).
  Air Defense 1 heavy combat follow-up, 4 December ([report section 37](../performance-report.md#37-air-defense-1-heavy-combat-optimization-fps-08-4-december-2026)):
  extended the combat CPU optimizations to `combat_airdefense1` (2560x1440, RTX 4060
  Laptop): Vulkan Ultra 7.74 -> 6.89 ms (+11.0%, p99 12.06 -> 9.42 ms / +21.9%),
  Vulkan Quality 6.78 -> 5.43 ms (+19.9%, p99 12.58 -> 8.38 ms / +33.4%), Vulkan
  Enhanced 5.41 -> 4.14 ms (+23.5%, p99 9.38 -> 7.32 ms / +22.0%), and OpenGL Quality
  6.91 -> 5.93 ms (+14.2%; paired single-threaded OpenGL Ultra 9.96 -> 7.85 ms / +21.2%,
  p99 24.86 -> 15.66 ms). Changes: off-screen shadow-caster-only MD5 skinning and
  non-shadow overlay skipping (`r_shadowOnlyDynamicModel`, `R_EntityDefDynamicModel`
  0.54 -> 0.22 ms), birth-frame temp ambient caching with cross-frame static promotion
  (`r_deformedFrameTempCache`, `R_CreateAmbientCache` -50% to -83%), direct-register
  SSE2 `SSE2_StoreVec3`, scoping Awakening-only `playerYaw` HUD updates to
  `FS_AwakeningActive()` (eliminating 2.8-3.6% retail SP `idWindow::StateChanged`
  churn), decal frustum culling + per-tic stage-color caching (`r_decalFrustumCull`,
  `r_decalColorCache`) + 16-slot `shaderRegisterMemoMaterials`, BSE effect render-bounds
  caching + inline cache check, and Vulkan upload-memo Fibonacci hashing + unused
  decal/BSE `indexCache` skip. Frozen two-angle captures show `0 / 3,329,856` differing
  pixels (`max_delta=0`) on both OpenGL and Vulkan; `effects_airdefense1` Vulkan Quality
  p99 improved from 10.75 to 7.52 ms.
  Air Defense 1 heavy combat GPU & light-interaction round, 4 December ([report section 38](../performance-report.md#38-air-defense-1-heavy-combat-gpu--light-interaction-round-fps-08-4-december-2026)):
  cut GPU frame time on top of the CPU round across all six `combat_airdefense1` profiles
  (2560x1440, RTX 4060 Laptop): Vulkan Ultra 6.89 -> 6.68 ms (149.6 fps; GPU `worldView`
  5,910 -> 5,362 us / -9.3%, `worldLights` -215 us, `ssaoDepth` 156.5 -> 0.6 us,
  `ssaoDraw` -143 us, `bloom` -53 us), Vulkan Quality 5.43 -> 4.93 ms (202.9 fps,
  +37.5% over pre-round base), Vulkan Enhanced 4.14 -> 4.07 ms (245.8 fps, p99 7.21 ms),
  OpenGL Ultra 7.27 -> 6.89 ms (145.2 fps), OpenGL Quality 5.93 -> 5.33 ms (187.8 fps,
  +29.6% over base), and OpenGL Enhanced 4.78 -> 4.68 ms (213.6 fps). Changes: hoisted
  projected/point shadow receiver biases, `textureSize`, and constant Poisson tap lengths
  in Vulkan & OpenGL shadow shaders plus zero-light fragment `discard`, conservative
  eye-space-padded hardware depth bounds on opaque zero-clamp interactions
  (`r_interactionDepthBounds`, default `1`), Vulkan clean `_currentDepth` reuse for SSAO
  (`r_vkReuseCurrentDepth`, default `1`) and deferred SSAO normal default
  (`r_vkSSAODeferredNormal`, default `1`), register-lean incremental-rotation SSAO +
  full-res resolve depth-fetch bypass + multiply-blend `ao >= 1.0` `discard`, exact
  4-tap bilinear Bloom extract & even downsample on Vulkan and OpenGL, Vulkan interaction
  cull/light-descriptor caching + soft-particle uniform reuse, and `R_CreateLightTris`
  bounds early-out + stack index staging. Frozen six-capture parity (two angles + SSAO &
  Bloom active on both OpenGL and Vulkan) verified `0 / 3,329,856` differing pixels
  (`max_delta=0`); `effects_airdefense1` Vulkan Quality improved to 4.76 ms (210.0 fps,
  p99 7.00 ms).
  Air Defense 1 heavy combat GPU pass-elimination & point-shadow gather round, 4 December
  ([report section 39](../performance-report.md#39-air-defense-1-heavy-combat-gpu-pass-elimination--point-shadow-gather-round-fps-08-4-december-2026)):
  extended GPU pass elimination and shader optimization across `combat_airdefense1`
  (2560x1440, RTX 4060 Laptop): Vulkan Ultra 6.68 -> 6.01 ms (166.5 fps, +28.8% over
  pre-FPS-08 base; GPU `worldView` 5,362 -> 4,787 us / -10.7%, `worldLights` -317 us,
  `ssaoDraw` -169 us, `portalView` -123 us, `smaaWeights` 213.6 -> 101.2 us / -52.6%,
  `feedbackDepthCopy` 41.0 -> 0.0 us), Vulkan Quality 4.93 -> 4.46 ms (224.4 fps, p99
  7.87 ms, +52.2% over base; `worldView` -625 us, `worldLights` -478 us), Vulkan
  Enhanced 4.07 -> 3.99 ms (250.9 fps, +35.6% over base), OpenGL Ultra 6.89 -> 6.65 ms
  (150.4 fps, p99 11.51 ms), OpenGL Quality 5.40 ms (185.3 fps, p99 9.88 ms, +28.0% over
  base), and OpenGL Enhanced 4.68 -> 4.50 ms (222.1 fps, p99 8.56 ms). Changes: direct
  MSAA depth resolve into `_currentDepth` on Vulkan (`feedbackDepthCopy` eliminated),
  depth-only color masking on Vulkan early world-depth prepass + direct reuse for portal
  sky mask and SSAO (`r_vkReuseEarlyWorldDepth`, default `1`), direct single-sample
  forward target rendering skipping 1x `ResolveMSAA`, 3-pass SMAA ping-pong removing the
  4th `normalize` copy pass + early zero-edge `discard` & `textureLod` in SMAA shaders,
  4x `textureGather` interior point-shadow grid filtering in Vulkan
  `interaction_shadow_point.frag`, cascade-gated projected-shadow depth gradients, and
  explicit-LOD SSAO & Bloom shader refinements. Frozen six-capture parity (including
  `r_vkReuseEarlyWorldDepth`, `r_vkCopyResolveScratchReference`, and SMAA Ultra) verified
  `0 / 3,329,856` differing pixels (`max_delta=0`) on both backends; `effects_airdefense1`
  Vulkan Quality improved to 4.27 ms (233.9 fps, p99 7.04 ms) and OpenGL Quality 5.11 ms
  (195.8 fps).
  An engine-wide robustness and optimisation round, 6 December
  ([report section 40](../performance-report.md#40-an-engine-wide-robustness-and-optimisation-round-6-december-2026)):
  seven read-only audits outside the renderers' usual ground, each finding
  checked before it was changed. Frame-rate items: Vulkan projected shadow
  cache updates are published again (since 3 December most were discarded and
  re-rendered every frame); the interaction table grows instead of being
  dropped for the map when The Awakening's spawns overflow it; the modern GL
  side pipeline stops clearing 4,096 buckets a frame; non-DSA GL contexts stop
  scanning the extension list per texture bind; failed configuration writes,
  retained HUD draws and the server browser's per-reply refilter no longer
  repeat every frame or reply. Robustness: AAS reference validation, command-buffer
  loop cap, off-main-thread fatal errors, GUI event recursion, overlay index
  leak, swapchain acquire barrier, a failed GL executor start keeping the
  shared modules up, the idle side pipeline's stale shadow plan, and
  match-request and ready flood pacing.
  Cross-backend render-state overhead & OpenGL DoF GPU timing round, 9 December
  ([report section 41](../performance-report.md#41-cross-backend-render-state-overhead--opengl-dof-gpu-timing-vk-06--fps-08--ren-12-9-december-2026)):
  closed three §28.6 per-frame state-churn leads across both renderers: (1) OpenGL
  `CopyFramebuffer` / `CopyDepthbuffer` now reuse persistent 16-slot color and 8-slot
  depth FBO caches (`R_BindCachedCopyFBO`, invalidated in `idImage::PurgeImage` and
  `R_PurgeFramebufferCopyFBOs`), removing per-copy `glFramebufferTexture2D` attach/detach
  revalidation (`0` GL errors across `vid_restart`); (2) OpenGL `RB_ApplyColorMappingsToBackBuffer`
  handles gamma-1.0 brightness (`<= 2.0`) directly in-place with one blended quad instead
  of copying the full window into an `RGBA16F` scratch texture (`maxDiff=1`, `0.0000% > 1`
  vs GLSL copy at `0.65`, `1.45`, `1.80`, `0` GL errors); (3) Vulkan `vk_GuiExecutor`
  deduplicates redundant vertex/index buffer binds and ambient pipeline, set-0 descriptor,
  and dynamic depth-state binds across world and 2D draws, skipping `49.4–57.1%` of
  ambient pipeline binds (`1,230/2,280` `airdefense1`, `600/1,050` `hub2`, `1,290/2,610`
  `convoy1`) and `4.6–21.1%` of set-0 binds with `0` Vulkan validation errors; and
  (4) non-blocking OpenGL `GL_TIMESTAMP` DoF GPU profiling (`r_dofProfile`) closed
  REN-12's unmeasured OpenGL saving (`-28.0%` screen-focus, `-15.9%` cinematic at 1440p).
- [x] **FPS-09 — P1, qualification: regression gate.** Put the suite in the release
  checklist (`docs/dev/release-completion.md`, the manual release workflow): the core
  scenarios on the reference machine before every release and on every renderer,
  game-loop or asset-loading change, with the per-scenario budgets from FPS-01 as the
  gate (5% average, 10% p99; `performance_suite.py check` against
  `performance-budgets.json`), a cvar-default diff that fails when a default with a
  performance cost changes without a release note, the preset self-test, and the toggle
  ladder as the required before/after evidence in commits that touch post effects,
  shadows or presentation. Close when a release candidate has been gated by it once.
  Built, 29 November ([report section 9](../performance-report.md#9-regression-prevention)):
  `performance_suite.py gate` is the one command (run, report, check, record), with
  `--check-only` for runs that exist and narrowing options for a rehearsal. The record
  is committed beside the release notes as `docs/dev/releases/vX.Y.Z.performance.json`
  and the manual release workflow verifies it without a GPU; a missing or failing
  record stops a release unless `performance_gate_waiver` gives the reason, which
  lands in the job summary. The cvar-default diff
  (`tools/tests/performance_cvar_defaults.py`, baseline
  `docs/dev/performance-cvar-defaults.json`) scans the sources for every cvar under
  the renderer, effects and sound trees, every preset target and the pacing, preset,
  threading and loading families: a changed default fails until it is accepted with
  `--update`, and stays failing until an entry in `release-completion.md` dated after
  the last release names the cvar; a release clears the list with `--release`. The
  preset tests and the native frame-profile test were already in CI; the in-game
  `performancePresetSelfTest` still needs a launched client. Open: gating a release
  candidate, and the two rules of the plan that are still manual (new hitch classes,
  per-system budgets).
  Closed 29 November 2026 ([report section 35](../performance-report.md#35-the-first-full-gate-and-the-budgets-redeclared-fps-09-29-november-2026)).
  No release candidate exists between releases, so the gate was run on what the next
  one will be cut from: the head of `main` at `31640258f`, a clean tree, staged and
  measured on the reference machine in fullscreen, 132 launches in 161 minutes. All 42
  budgets passed, 5 to 46% under the budgets of 9 November, and the budgets were
  redeclared from those 126 measured launches; the record verifies. A release still
  has to commit its own record, which the workflow checks. Since then the first-use
  hitch rule is a command too (`performance_suite.py hitch`, FPS-07).
- [x] **FPS-10 — P1, qualification: the low tiers hold their caps on low-end PCs.**
  Minimum and Low Power must hold 30 fps and Low 60 fps at native resolution on the
  low-end hardware of the past decade, without lowering the render scale (presets
  never change it). Measure each tier at its own frame cap with `performance_suite.py`
  (old and new recipes interleaved, GPU phase timestamps for attribution) on an
  integrated GPU at 1920x1080 on both backends, and on an older iGPU (Intel UHD 620
  class) and a decade-old quad-core CPU where available; decide which tier Auto-Detect
  gives integrated GPUs; reduce the engine costs that every tier pays on such GPUs
  (the Vulkan depth capture's blit, the portal-sky view). Close when every low tier
  holds its cap in the timed scenes on that hardware and Auto-Detect recommends a tier
  that does. Completed so far (24 November 2026): Low no longer draws stencil shadows
  or the light grid and holds 60 fps in all six timed scenes on the Intel Iris Xe at
  1080p on Vulkan, where it ran 44-55 fps in combat and outdoors; Minimum and Low Power
  hold 30 fps there ([performance presets](../ui/performance-presets.md#low-end-measurements-24-november-2026)).
  Closed 29 November 2026. Detection: the owner chose Low for a PC's integrated GPU
  (x86 and Windows on ARM), with Apple Silicon left at Balanced; the Steam Deck, phones
  and ARM boards keep the ceilings decided for them. The preset system version is
  `1.c4e4c2c5`. Engine costs: a CPU-stack sample of who copies depth at Low named the
  Vulkan portal-sky mask, which draws the main view's world depth early and captures
  it, and heat haze's depth test. The mask pays only where its capture replaces the
  SSAO snapshot (measured at seven presets on two GPUs), so `r_vkPortalSkyMask -1`
  runs it only then; `r_heatHazeDepthReject -1` makes no capture for the haze alone
  on the three bottom presets, which draw haze as retail did. Measured on the Iris Xe
  at 1080p with the GPU kept busy (`com_hiddenWindowCap 0`, added for this: under a
  cap that GPU lowers its clock and hides the saving): Low 9.91 to 6.39 ms of GPU
  frame in the combat wave (103 to 161 fps), Minimum 9.92 to 6.29, Performance 15.52
  to 13.94 (68 fps, no room under its 60 fps cap, which confirms Low as the detected
  tier). At their own caps, in the suite's timed scenes on the Iris Xe: Low holds
  60 fps in all seven on OpenGL and on Vulkan (frame work p50 3.0 to 7.3 ms, p99 8.4
  to 12.8 ms), Low Power and Minimum 30 fps in the four core scenes on both. OpenGL
  ran on the Iris Xe through the Windows per-application graphics preference. Not
  measured, the hardware not being available: a UHD 620 class GPU and a decade-old
  quad-core CPU. Left as a lead: at Performance on an integrated GPU the portal-sky
  view still copies depth for its own soft particles (1.8 ms on the Iris Xe).
