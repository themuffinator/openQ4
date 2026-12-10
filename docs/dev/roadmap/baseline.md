# Roadmap baseline and dependencies

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md): the review provenance, the behavior current work must preserve, and the order in which work depends on other work.

## Review provenance

Updated 8 November 2026 with the frame-rate recovery category (FPS),
21 November 2026 with the controller experience category (PAD) and a staged
splitscreen plan (MP-25), and 22 November 2026 with a gap review of the
ray-tracing category (RT). On 28 November 2026 the dashboard's task counts,
UI register counts and the FPS, PAD and PKG rows were reconciled with the task
checkboxes, the register and each category's dated checkpoints, which carry
progress through 27 November; nothing was retested for that. The progress
review otherwise dates from 4 November and uses the integrated source and
recorded evidence through `c09500893cea22bd7becd7a1b6ece5439c408cde`. The MP-02
closeout and task counts additionally include its later integrated safety
qualification and the accepted timing-contention caveat of 4 November.
Uncommitted changes and work on other branches are not credited. This documentation
review did not rerun gameplay or qualify a new package. Each evidence entry retains
its own tested source, binaries, assets and limitations. The earlier stage-one
baseline is `7674acef91c2653e8c6153ae11e7b158c05e52ff`, recorded in
[baseline evidence](../baseline-evidence.md); it is not the revision of every later test.

## Status reconciliation in this review

- **Player Setup:** implemented in the Multiplayer page, with 2 November effect/
  readback evidence and 3 November scale/tall-layout work. Earlier statements that
  the page is missing are historical; full UI/editor/device acceptance remains.
- **Liquids:** the AAS water-jump flag defect is fixed and generated swim/water-jump
  links are checked. Static liquids, player/bot swimming and replicated air are
  selected scope; swimming monsters, new animations and moving volumes are deferred.
- **Compiled geometry:** CORE-05 is closed. Besides the repaired `hub2` sliver
  explosion and silhouette scratch, the #209 maps that took days now compile in
  minutes to unchanged output, collision clips decode as Quake 4 wrote them, and
  CORE-06 adds the AI's tactical features to rebuilt navigation.
- **Saves:** v5 portable encoding and Windows/Linux cross-loads exist; legacy readers,
  Apple/ARM64 qualification and historical-mod failures keep their separate gates.
- **Evidence limits:** the UI register remains wholly unaccepted at product level;
  Q4-07 records missing historical `.tmp/stage-two/` artifacts. Their recorded hashes
  preserve provenance but do not make absent artifacts independently reviewable.

## Current baseline to preserve

| Area | Current implementation and boundary |
| --- | --- |
| High refresh | Rendering is decoupled from exact 60 Hz scheduling. Camera, view weapon, eligible world transforms and skeletons interpolate; local multiplayer body presentation, ordinary joint modifiers, clock-phase correction and weapon GUI, muzzle-flash and flashlight lights are aligned. Alternate views, client debris and active ragdoll poses share the clock, and opt-in late look turns the drawn view toward unapplied input. Remote actors and the recorded exclusions in the [presentation owners contract](../presentation-owners.md) remain separate work. |
| Game time | Ordinary game code advances in 16 ms steps. Network game timestamps deliberately use that same clock while scheduling uses the exact 60 Hz ladder. Do not apply a global 16-to-16.667 ms conversion as a presentation fix. |
| Vulkan | Stable supported on Windows x64 following the October NVIDIA/Intel qualification; experimental on Linux and macOS. The user-requested 28 October GPU policy makes fresh desktop `best` prefer compatible high-performance Vulkan hardware with OpenGL fallback; saved explicit choices persist. Android keeps GLES. This does not expand hardware qualification. Historical failed runs remain evidence for their specific builds and conditions. |
| Modern rendering | Native GL/Vulkan PBR is default-on for authored PBR materials; stock materials stay classic. Shared classic rendering domains are qualified individually on Windows GL/Vulkan (REN-01) and remain default-off. Aggregate modern-visible lighting still has `MODERN_LIGHTING_PARITY_PROVEN_DOMAINS=0`; these are different promotion decisions. |
| Temporal rendering | Automatic TAAU supports subnative bilinear/bicubic scaling and dynamic resolution on eligible desktop GL/Vulkan paths; crop/nearest modes are excluded, and VR takes only explicit per-eye TAA (`r_temporalAA 1`), without dynamic resolution. Rigid, skinned and first-person weapon motion vectors and reactive effect coverage exist. Dynamic resolution and GPU skinning remain opt-in. GLES has no temporal resolve. |
| VR | The active source implements PC OpenXR on OpenGL (GLX/WGL, and EGL on Wayland) and Vulkan, headset submission without desktop presentation, stereo, tracked input, room scale, standing/seated play spaces, crouch, two-handed aiming, world-GUI pointing, per-eye TAA, haptics, comfort controls and vehicle views, all qualified on the simulated runtime. A standalone Meta Quest flavor (AND-05) is integrated and checked on the emulator's simulated headset; real-headset qualification remains open ([checklist](../vr-headset-qualification.md)). |
| Android | Experimental ARM64/API 24+ GLES3 client, SDLActivity host, in-tree game modules, signed APK/release verification and dependency licensing are implemented. Onboarding/import/export, touch, the per-orientation touch layout editor, the background suspension save and multiplayer resume are integrated with scoped S25/emulator evidence. A Meta Quest flavor (OpenXR on the GLES renderer) is integrated with emulator evidence only. Physical device/lifecycle breadth stays open under AND-01 through AND-05. |
| UI | Many retained screens and HUDs now run by default. The register preserves 363 rows, 317 active requirements and 46 superseded rows. UI-10 reconciled retail/base/Awakening mounts to 358 source/include-bound variants; all remain unaccepted for migration. Historical hashes and invalidated inventory acceptance are preserved. |
| Retail and Awakening | Canonical SP/MP sources and BSE are in-tree. Awakening is additive SP content under `q4xbase`, not a separate multiplayer module. Retail decl/BSE audits, stock transition chains and selected Awakening-state probes have scoped evidence; full playthroughs remain open. Saves now write portable v5 with Windows/Linux cross-load evidence while retaining legacy readers; other target qualification remains Q4-06/Q4-07. |
| Multiplayer | Dual-stack networking, pure asset checks and bounded rcon2 exist. Actual MP defaults are `net_mpLagCompensation 0` and `net_mpPredictMode 0`. Clients advertise bounded remote extrapolation, and server rewind subtracts it from the displayed pose age; the coupled implementation and remaining peer qualification are recorded under MP-07. Retail 2.85 interoperability is outside the current openQ4 2.42 protocol contract. |
| Platforms | Windows x64 and Linux x64/Steam Deck are first-class platform targets; macOS arm64 and Linux ARM64 are previews; Windows ARM64 and Android are experimental. iOS, iPadOS and visionOS run only in an external port pinned to withdrawn `v0.14.000`; integration is IOS-01 through IOS-06. Renderer tiers are separate from platform tiers. |
| Foundations and tools | The bounded job service, worker DDS prefetch, generated-cache experiments, native dmap/AAS commands, save-format compatibility readers and experimental map workspace already exist. Their remaining scope is defined below. |

## Delivery sequence and dependencies

| Stage | Work to conduct | Exit condition |
| --- | --- | --- |
| 1. Establish the current baseline — complete | GOV-01 through GOV-03, HF-01/HF-02, Q4-01, UI-10; scope/recovery review for VR-01/VR-06 and AND-01 | Current-source ownership, clocks, compatibility inventory, tests and evidence identities agree. [Closure evidence](../baseline-evidence.md) retains reproduced failures and later-stage qualification limits. |
| 2. Close product gaps — in progress | UI-01/UI-02 plus the first UI-06 editor round trip, UI-07 measurements and UI-09 toolkit work, then UI-03/UI-04 at accepted scope; Q4-02 through Q4-05/Q4-07/Q4-08, MP-01 through MP-09, MP-12, MP-17 through MP-22, MP-24, AUD-01 through AUD-07, PAD-01 through PAD-03, PAD-05 and PAD-06; selected VR-01 and AND-01/AND-03 scope; preserve completed VR-06 | Required player flows work through the intended UI and runtime; remaining unsupported cases are explicit and fail safely. |
| 3. Improve motion and rendering — in progress | Preserve closed HF-03 through HF-06 and VK-03; finish HF-07/HF-08, remaining VK-01 through VK-07 scope, REN-01 through REN-08 and FPS-01 through FPS-10 | Visible gameplay meets declared correctness, latency and frame-time budgets with rollback paths intact. |
| 4. Complete tools and broader quality | Remaining UI-06 scope, CORE-01 through CORE-06, CORE-08 through CORE-14, TOOL-05, TOOL-06, PHYS-01 through PHYS-06, STEAM-01 through STEAM-05, IOS-01 through IOS-04, remaining P2 items, including MP-10, MP-11, MP-13 through MP-16, MP-23, MP-25, MP-26, PAD-04, PAD-07, PAD-08, PAD-10, VK-08, REN-09, REN-10, REN-12, REN-13, REN-15 through REN-22, RT-01 through RT-06 and RT-08 through RT-14 (TOOL-01 through TOOL-04 closed 6 November 2026, REN-11 on 21 November 2026, REN-14 on 3 December 2026) | Authoring and runtime workloads meet their stated completion gates; optimizations are justified by measurements. |
| 5. Qualify packages and promote scope | PLAT-01 through PLAT-05, PKG-01 through PKG-05, STEAM-06, IOS-05/IOS-06, REL-01 through REL-04, UI-07/UI-08/UI-11, VR-02, RT-07, PAD-09, AND-02 and selected AND-05 scope | Exact release packages pass the selected platform, device, gameplay, visual and human acceptance matrix. |

Independent workstreams may proceed together. GPU/renderer optimization depends on
the current timing and workload baseline; UI cutover depends on its complete
requirements and migration evidence; support promotion depends on physical device
and final-package evidence. Optional P3 work never silently becomes a prerequisite
for shipping an already supported configuration.

These stages apply to each delivery increment, rather than deferring all testing
to a final project-wide phase. Important dependencies are:

| Work | Required predecessor or boundary |
| --- | --- |
| Full UI migration/cutover | UI-10 refreshed inventory and resolved scope; a real SYSTEM editor round trip and RmlUi decision at `GATE-003`; shared toolkit/editor qualification at `GATE-004`; UI-11 evidence-controlled acceptance. Working screens may continue to improve before full-product acceptance. |
| Remote-player smoothing or lag-compensation promotion | HF-01 and MP-07 must define the displayed remote pose, extrapolation and server rewind together. Do not enable both corrections independently. |
| Quest VR integration | VR-01's PC Vulkan/EGL integration and VR-06 lifecycle are in place; AND-01's flavor-aware package checks are in place; the standalone flavor is integrated (AND-05, 12 November), and its headset qualification and distribution decision remain AND-05. PC headset qualification (VR-02) can proceed independently. |
| Android sustained operation | AND-02 includes AUD-03/CORE-03 aggregate memory and cancellation behavior, not only renderer FPS. |
| Modern-renderer promotion | Each REN-01 shared-domain gate is separate from REN-02 aggregate visible-lighting ownership. Keep their defaults and rollback decisions independent. |
| Preset re-tiering (FPS-02) | FPS-01's recorded budgets first; the FPS-03, FPS-04 and FPS-05 cost reductions decide what each tier can afford. HF-07's Quality floor and FPS-02's Ultra budget are measured by the same suite on the same reference machine; neither is qualified from a hidden or windowed capture. |
| Content pack split, trim and overlays (PKG-02 through PKG-04) | PKG-01's verifier first proves identical bulk-pack bytes across platforms and consecutive candidates. Client-only packs need their pure-server exemption before the dedicated server drops them. |
| Enhanced physics default (PHYS-06) | PHYS-01's recorded baseline and budgets first; PHYS-04's behavior envelope and PHYS-05's save/multiplayer/demo integration must pass before `g_enhancedPhysics` defaults on. `0` always runs the unchanged legacy path. |
| Steam integration (STEAM-02 through STEAM-06) | STEAM-01's app-identity, licence and distribution decision first. Joining and invites use MP-08's interoperability contract and the existing MP join flow. Steam absent or disabled always runs the unchanged path. |
| iOS and visionOS (IOS-02 through IOS-06) | IOS-01's patch inventory and build, layout and distribution decisions first. Shared fixes land through IOS-02, with regression evidence on the existing platforms, before the Apple targets build on them. visionOS stereo shares the VR stereo front end (VR-01/VR-06). Device qualification needs Apple hardware this project does not have. |
| Portable saves (Q4-06) | Q4-05's restore validation and Q4-07's historical readers stay authoritative for existing saves. Cross-platform qualification on a target follows that target's platform evidence (PLAT/AND), and the stages run in their listed order. |
| Casual match flow, moderation and ranking (MP-12, MP-17, MP-18) | MP-17's identity decision before bans keyed to identity, reconnect restoration and ratings; casual timeouts and votes reuse the managed `MatchTime()` pause and proposal pipeline rather than a second one. Address bans, flood control and the inactivity policy need no identity. |
| Demo container, workflow, storage and robustness (MP-21 through MP-24) | MP-21's container and registry before MP-22's client recording and MP-23's MVD compression; MP-24's fixtures accompany every format change. MP-05 stays closed at its selected scope, and every version a release wrote keeps its reader. |
| Multiplayer splitscreen (MP-25) | Multiplayer only: the single-player game and the Awakening campaign never gain local players. Each local player is an ordinary client on the wire, so MP-08's protocol, MP-17's identity, MP-18's per-client caps and MP-22's client recording apply per player without a second path. Per-viewport HUD and menus build on the retained interface (UI-03/UI-04/UI-09); per-viewport cost is measured against FPS-01's budgets before any preset enables effects in splitscreen. Seats build on PAD-01's device layer, and chat entry on PAD-05's keyboard. Stages 1 to 5 (listen server) need no protocol change. Stage 6's remote transport (decision D1) follows MP-08's packet budget and MP-21's registry. |
| Horde (MP-26) | Monster snapshot state is a protocol change: it follows MP-08's packet budget and MP-21's registry and keeps every older demo playable. Wildcard waves reuse MP-14's modifier layer, maps and presets go through MP-13 and MP-14, bots as fighters build on MP-09, and Horde stays unranked under MP-17. The stock Quake 4 roster only; Awakening content stays scoped to its campaign. |
| Vulkan ray tracing (RT-02 through RT-14) | RT-01's hardware, budget, licence and translation decisions first. Ray tracing builds on VK-03 admission, VK-06 resource counters and the existing TAAU, motion vectors and GPU skinning paths; RT-06 follows the VK-05/VK-07/VK-08 capture and HDR work and VR-01 stereo; RT-08 through RT-12 extend the RT-02..RT-06 Vulkan RT core without altering `r_rayTracing 0`; RT-13 couples with REN-09 volumetrics and VR-02/VR-07 stereo; RT-14 requires an explicit Rule 2 / Rule 5 governance decision before any implementation. `r_rayTracing 0` always runs the unchanged Vulkan path, and no other renderer depends on it. |
| Shadowed volumetrics, GTAO and parallax occlusion (REN-09 through REN-11) | REN-10 and REN-11 closed 21 November 2026. REN-09 samples the REN-03 shadow maps and replaces the REN-06 froxel leaf; REN-10 keeps SSAO and its REN-05 controls as the fallback and comparison. Each is default-off with exact rollback, and FPS-01's budgets price every tier before a preset enables it; a new preset setting carries the SYSTEM catalog ripple. |
| HDR display output (VK-08) | VK-05's exposure domain and tone curves first. The 6 November display-referred decision for stock content stands, so VK-08 changes the output transform and interface composition, not scene composition. Vulkan only: OpenGL, GLES and VR stay SDR and report it, and HDR output off always presents the unchanged SDR path. A new display setting carries the SYSTEM catalog ripple; qualification needs a physical HDR display. |
| Server discovery (MP-19) | A decision on a project-controlled master or list service before the Internet source can be qualified on a fresh install; Steam lobbies and matchmaking remain STEAM/OPT-09. |
| Controller experience (PAD-01 through PAD-10) | PAD-01's every-pad device layer is the one MP-25's seats use, and PAD-08's player LEDs follow those seats. PAD-02 and PAD-04 share one look transform with HF-03's late look. PAD-03's input-source flag and multiplayer setting follow MP-08's protocol and MP-21's demo registry, and stay off in the competitive rulesets. PAD-05's keyboard is the fallback STEAM-05 defers to Steam's keyboard where it reaches it. PAD-09 is the controller record UI-02, the PLAT signoffs, AND-02 and the MP human checks cite. Mouse and keyboard behavior never changes. |
| Level and asset loading modernization (CORE-08 through CORE-13) | Builds on the closed CORE-01 job service, CORE-02 pure-server cache gates, CORE-03 load profiling and FPS-07 `LoadingFramePacer`. CORE-11 coordinates with VK-06 resource lifetime, RT-02 static BLAS pools and FPS-07 hitch ceilings; CORE-12's in-place mode switching follows CORE-07 qualification and preserves `idModeCVar` and pure-lock isolation; CORE-13 honors VK-01's `r_vkTextureMemoryLimit` pressure rules with exact blocking-load rollback. Stock PK4s stay read-only, pure-server enforcement never weakens, and `jobs_enable 0` / `jobs_deterministic 1` keep deterministic fallback. |
| Modern authoring formats and dev inspector (CORE-14, TOOL-05, TOOL-06) | CORE-14 integrates with `CORE-10` binary caching, `REN-05` PBR material binding, Vulkan RT BLAS generation and optional `r_gpuSkinning` (`OPT-02`) without altering stock `.md5`/`.lwo`/`.ase` behavior. TOOL-05 builds on `CORE-05`/`CORE-06` `dmap`/`AAS` compilation and keeps retail `brushDef3` serialization byte-identical. TOOL-06 stays strictly opt-in/dev-only and routes any saved light/scene edits through `TOOL-01`/`TOOL-02` transactional storage while respecting multiplayer cheat and pure-server guards. |
| Output dithering, occlusion culling and shadow refinements (REN-15 through REN-22) | REN-15 reuses the clean-room blue-noise generator from RT-08, keeps exact `r_dither 0` rollback, and bypasses when `VK-08` HDR display output is active. REN-16 coordinates with `idJobSystem`, `FPS-08` CPU profiling and `VR-04` stereo budgets, requires zero false-occlusion popping across mirrors/subviews/off-axis frustums, and keeps exact opt-off rollback. REN-17 builds on `REN-15`'s shared blue-noise texture and `REN-04` TAA while keeping `REN-03`'s existing Poisson/PCSS filters as exact rollback. REN-18 builds on `REN-03`/`FPS-03`/`VK-06` shadow pools and `VK-01`'s `r_vkTextureMemoryLimit` policy with hysteresis to avoid cache thrash and exact uniform-size rollback. REN-19 folds into the interaction pass, auto-bypasses when `r_rayTracing 1` hardware RT shadows are active, stays stereo/subview-safe, and keeps exact `r_contactShadows 0` rollback. REN-20 and REN-21 build on `REN-03`'s point-cube cache, `LOCAL`/`GLOBAL` ownership and `r_shadowMapPointLayered` with exact copy-and-compose and full-cube invalidation rollbacks. REN-22 optionally reuses `REN-15` blue-noise dithering while keeping opaque cutout and inorganic material rendering byte-identical when off. |
