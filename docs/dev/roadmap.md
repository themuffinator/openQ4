# openQ4 development roadmap

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../user/release-status.md).

This is openQ4's single active development plan: where each area stands and what is still open. Each category's full checkpoints, acceptance conditions and evidence are in its own document under [`roadmap/`](roadmap/), linked from its section below.

- [Maintaining the roadmap](roadmap/maintaining.md): how to add, update and close work items.
- [Baseline and dependencies](roadmap/baseline.md): behavior to preserve and what depends on what.
- [Report and contribution traceability](roadmap/traceability.md): GitHub issues and PRs mapped to work items.

Status reconciled on 29 November 2026 against the task checkboxes, the UI register and each category's dated checkpoints. Uncommitted work and other branches are not credited.

## Progress overview

| Measure | Result |
| --- | --- |
| Roadmap tasks closed | **64 / 207** (143 open) |
| Categories | 21: 1 complete, 19 partial, 1 not started; the nine OPT decisions are not scored |
| UI requirements | 0 / 317 verified (120 partial, 197 pending); 0 / 358 migration variants and 0 / 7 final gates accepted |
| Quality frame-time gate | Failing: p99 of 7.30-8.40 ms on Vulkan and 9.25-10.90 ms on OpenGL against 6.67 ms (28 November) |
| Preset frame rates | Every tier meets its refresh class at 2560x1440 on GL and Vulkan; Ultra runs at 136-193 fps on GL and 123-198 fps on Vulkan on the reference laptop (29 November; [performance report](performance-report.md)) |
| Release acceptance | 0 / 4 REL tasks closed; 0.15.0 is the available release |
| [1.0 gate](roadmap/version-1.md#the-10-gate) | 0 / 34 gate tasks closed (proposed, not yet approved) |

Completion estimates are engineering judgments, accurate to about ±10 points, not measured effort; do not average them. See [completion estimates](roadmap/maintaining.md#completion-estimates).

| Category | Estimate | Closed | Main remaining work |
| --- | ---: | ---: | --- |
| [Governance (GOV)](#governance-and-baseline-evidence) | 100% | 3 / 3 | None; maintenance only |
| [High refresh (HF)](#high-refresh-presentation-and-input) | 82% | 6 / 9 | Quality p99 floor, physical latency and motion review |
| [Vulkan (VK)](#vulkan-rendering) | 60% | 1 / 8 | Driver breadth, pacing, soaks, HDR display check |
| [Ray tracing (RT)](#vulkan-ray-tracing) | 92% | 13 / 14 | Linux/second-vendor RT, Awakening, remaining stock-map Rule 6 breadth |
| [Modern rendering (REN)](#modern-rendering-engine) | 40% | 7 / 30 | Lighting ownership, shadow LOD/caching/contact upgrades, G-buffer GTAO/SSR, lit smoke, emissive fill, reactive decals, tone mappers/LUTs, auto-PBR, transparency overdraw capping, IES lights |
| [Frame rate (FPS)](#frame-rate-recovery-and-performance-budgets) | 80% | 7 / 10 | 0.13.2 regressions, one stall, CPU cost |
| [Virtual reality (VR)](#virtual-reality) | 74% | 4 / 9 | Real-headset gameplay, comfort and budgets |
| [Android (AND)](#android-and-mobile-rendering) | 70% | 1 / 5 | Device breadth, setup upgrades, Quest headset |
| [iOS and visionOS (IOS)](#ios-ipados-and-visionos) | 68% | 0 / 6 | macOS CI Xcode runs, author signoff, real Apple hardware qualification |
| [User interface (UI)](#new-user-interface) | 31% | 2 / 11 | Toolkit, editor, migration and seven gates |
| [Retail and campaigns (Q4)](#retail-quake-4-compatibility-and-campaigns) | 75% | 1 / 9 | Full playthroughs, effect parity, save breadth |
| [Physics (PHYS)](#rigid-body-and-ragdoll-physics) | 90% | 2 / 6 | Multiplayer and Awakening envelope repeat, worst frame, default decision |
| [Multiplayer (MP)](#multiplayer-bots-arena-and-demos) | 55% | 3 / 26 | Human play, parity items, demos, splitscreen, Horde |
| [Audio and voice (AUD)](#audio-and-voice) | 80% | 0 / 7 | Listening, device and subtitle checks |
| [Controller (PAD)](#controller-experience) | 75% | 0 / 10 | Physical runs, keyboard, setup panel, feel reviews |
| [Platforms (PLAT) and packaging (PKG)](#desktop-platforms-and-packaging) | 55% / 92% | 0 / 5, 4 / 6 | Physical signoffs; update measurements |
| [Steam (STEAM)](#steam-integration) | 0% | 0 / 6 | Identity, licence and distribution decisions first |
| [Engine (CORE) and map tools (TOOL)](#engine-loading-safety-and-developer-tools) | 62% / 67% | 6 / 17, 4 / 6 | CORE-07 check; Linux/macOS/HD-pack & promotion gates for CORE-08..CORE-13 (Windows x64 implemented/verified); glTF 2.0, SIMD/jobified anim & BSE, thread-safe CM/AI vis cache, idLib hygiene; Valve 220/TrenchBroom, dev profiler/inspector |
| [Deferred decisions (OPT)](#deferred-design-decisions) | Not scored | 9 decisions | Choose scope before any implementation |
| [Release (REL)](#release-qualification-and-completion-rules) | 55% | 0 / 4 | Other platforms, human reviews, signing, promotion |

## Priorities and sequence

**P0** establishes safety and evidence, **P1** closes gaps in the intended product, **P2** adds broader functionality and measured improvements, and **P3** is optional. Each delivery increment passes through the same stages; independent workstreams run in parallel.

1. **Baseline**, complete: current ownership, clocks, inventory and evidence agree.
2. **Product gaps**, in progress: player flows through the intended UI and runtime.
3. **Motion and rendering**, in progress: correctness, latency and frame-time budgets.
4. **Tools and broader quality**: authoring and runtime workloads meet their gates.
5. **Package qualification**: exact release packages pass the platform, device and human matrix.

Which stage each task belongs to, and the dependencies between workstreams, are in [delivery sequence and dependencies](roadmap/baseline.md#delivery-sequence-and-dependencies).

## The road to 1.0

Proposed 29 November 2026, awaiting the project owner's approval. 1.0 is a complete, supported replacement for Quake 4 on Windows x64 and Linux x64 with Steam Deck, with saves, settings and network play that later 1.x releases keep working. Default-on features must pass; opt-in features may ship marked *Experimental* or *Preview*. 34 of the open tasks form the gate, each to a stated scope; every other open task continues after 1.0. Three decisions remain: the interface's 1.0 scope, The Awakening's status and Windows signing. Releases keep their 0.x numbering until the gate closes.

Gate, decisions and version-number policy: [roadmap/version-1.md](roadmap/version-1.md).

## Governance and baseline evidence

Complete. Keep evidence and defaults aligned as later changes land.

Closed: GOV-01, GOV-02, GOV-03.

Checkpoints, acceptance and evidence: [roadmap/governance.md](roadmap/governance.md).

## High refresh presentation and input

Presentation is mature within its declared exclusions. The Quality p99 floor still misses, by 0.6-1.7 ms on Vulkan and 2.6-4.2 ms on OpenGL; physical latency, a motion review and a high-polling-rate input check remain.

- **HF-07** Establish supported frame-rate behavior. *P1, partial.*
- **HF-08** Late look and alternate views in play. *P1, partial.*
- **HF-09** High-rate input devices cost per frame, not per report. *P1, partial.*

Closed: HF-01, HF-02, HF-03, HF-04, HF-05, HF-06.

Checkpoints, acceptance and evidence: [roadmap/high-refresh.md](roadmap/high-refresh.md).

## Vulkan rendering

Stable on Windows x64, experimental on Linux and macOS. Open: driver breadth, visible pacing, material, HDR and capture combinations, resource soaks, and HDR display output (VK-08), which awaits a physical HDR display.

- **VK-01** Extend the supported driver/platform matrix. *P1, partial.*
- **VK-02** Visible presentation pacing. *P1, partial.*
- **VK-04** Authored material parity. *P1, partial.*
- **VK-05** Internal HDR and complex view composition. *P1, partial.*
- **VK-06** Submission and resource lifetime. *P2, partial.*
- **VK-07** Capture and developer diagnostics. *P2, partial.*
- **VK-08** HDR display output. *P2, partial.*

Closed: VK-03.

Checkpoints, acceptance and evidence: [roadmap/vulkan.md](roadmap/vulkan.md).

## Vulkan ray tracing

Implemented opt-in as **Experimental** (`r_rayTracing 0` default keeps the unchanged Vulkan path); RT-01 through RT-06 and RT-08 through RT-14 are closed and qualified on Windows x64 (RTX 4060 + Intel Iris Xe fallback, including stock translucent/decal/2-layer blend/live-GUI/mirror parity, RT-coupled volumetrics with `r_useShadowMap 0`, shared-TLAS per-eye Stereo/VR RT, native PBR linear HDR parity, and RT-14 governance). Open: Linux x64, second-vendor RT GPU, Awakening `q4xbase`, and broader stock-map Rule 6 qualification (RT-07).

- **RT-07** Availability. *P2, partial.*

Closed: RT-01, RT-02, RT-03, RT-04, RT-05, RT-06, RT-08, RT-09, RT-10, RT-11, RT-12, RT-13, RT-14.

Checkpoints, acceptance and evidence: [roadmap/ray-tracing.md](roadmap/ray-tracing.md).

## Modern rendering engine

Shared classic domains, TAA and dynamic resolution, post-processing, GTAO, parallax occlusion, opt-in character mesh refinement, and blue-noise Vogel-disk shadow PCF are closed. Open: aggregate lighting ownership, combined-effect and performance qualification, platform breadth, shadowed volumetrics, depth of field, filmic blue-noise dithering, outdoor/stereo occlusion culling, shadow LOD/caching/contact/material upgrades, G-buffer GTAO and material-aware SSR, environment-aware raster smoke, synthesized emissive fill lights, physically reactive decals, selectable filmic tone mappers with 3D color-grading LUTs, stock-asset auto-PBR with drop-in sidecars, screen-tile transparency overdraw capping, and IES photometric light profiles.

- **REN-02** Finish aggregate modern lit-frame ownership. *P2, partial.*
- **REN-03** Shadow production scope. *P1, partial.*
- **REN-05** Remaining PBR quality and portability. *P1, partial.*
- **REN-06** Probes, baked data and advanced effects. *P2, partial.*
- **REN-07** Remove demonstrated CPU/GPU stalls. *P2, partial.*
- **REN-09** Shadowed volumetric lighting. *P2, partial.*
- **REN-12** Depth of field. *P2, partial.*
- **REN-13** Dynamic depth of field in the campaign's cinematics. *P2, partial.*
- **REN-15** Filmic blue-noise output dithering. *P2, not started.*
- **REN-16** Software and hierarchical-Z occlusion culling for open scenes and stereo views. *P2, not started.*
- **REN-18** Adaptive shadow-map resolution tiers and VRAM-aware cache budgeting. *P2, not started.*
- **REN-19** Screen-space contact shadows. *P2, not started.*
- **REN-20** Copy-free dual-cube static/dynamic point-shadow split. *P2, not started.*
- **REN-21** Per-face point-cube cache invalidation. *P2, not started.*
- **REN-22** Perforated shadow density dithering and analytical skin subsurface scattering. *P2, not started.*
- **REN-23** G-buffer-backed GTAO and material-aware SSR. *P2, not started.*
- **REN-24** Environment-aware lit and absorbing raster smoke. *P2, not started.*
- **REN-25** Auto-synthesized emissive-surface and in-world GUI fill lights. *P2, not started.*
- **REN-26** Physically reactive surface-modifying decals. *P2, not started.*
- **REN-27** Selectable filmic tone mappers, scotopic eye adaptation and 3D color-grading LUTs. *P2, not started.*
- **REN-28** Stock-asset auto-PBR classification and drop-in sidecar texture maps. *P2, not started.*
- **REN-29** Screen-tile transparency overdraw capping and cross-emitter particle batching. *P2, not started.*
- **REN-30** IES photometric light profiles. *P2, not started.*

Closed: REN-01, REN-04, REN-08, REN-10, REN-11, REN-14, REN-17.

Checkpoints, acceptance and evidence: [roadmap/modern-rendering.md](roadmap/modern-rendering.md).

## Frame-rate recovery and performance budgets

Presets are re-tiered to refresh classes and every tier meets its class at 2560x1440 on GL and Vulkan; the release gate, shadow-map cost and the low tiers closed on 29 November 2026. Open: the last equal-settings gaps against 0.13.2, one unexplained event-pump stall and CPU-side cost.

- **FPS-06** Equal-settings regressions. *P1, partial.*
- **FPS-07** Hitch catalog. *P1, partial.*
- **FPS-08** CPU-side renderer and game cost. *P2, partial.*

Closed: FPS-01, FPS-02, FPS-03, FPS-04, FPS-05, FPS-09, FPS-10.

Checkpoints, acceptance and evidence: [roadmap/frame-rate.md](roadmap/frame-rate.md).

## Virtual reality

PC OpenXR on OpenGL and Vulkan is qualified on the simulated runtime. Open: real-headset gameplay, comfort and frame budgets, physical stereo displays, headset detection on real runtimes and the VR menus read in a headset. Standalone Quest is AND-05.

- **VR-02** Real headset gameplay and comfort. *P1, partial.*
- **VR-04** Stereo frame cost. *P2, partial.*
- **VR-07** Stereoscopic 3D without a headset. *P3, partial.*
- **VR-08** Headset detection and automatic VR. *P2, partial.*
- **VR-09** The VR interface. *P2, partial.*

Closed: VR-01, VR-03, VR-05, VR-06.

Checkpoints, acceptance and evidence: [roadmap/virtual-reality.md](roadmap/virtual-reality.md).

## Android and mobile rendering

An experimental ARM64 GLES client with scoped device and emulator evidence. Open: device and lifecycle breadth, setup upgrades, mobile UI qualification and Quest on a headset.

- **AND-02** Real Adreno/Mali gameplay. *P1, partial.*
- **AND-03** Player setup and upgrades. *P1, partial.*
- **AND-04** Mobile UI and defaults. *P2, partial.*
- **AND-05** Standalone Quest. *P2, partial.*

Closed: AND-01.

Checkpoints, acceptance and evidence: [roadmap/android.md](roadmap/android.md).

## iOS, iPadOS and visionOS

In-tree Apple mobile engine/renderer/shell integration, SDL3 patches, shared external stereo panel seam, 12-language localization, unsigned CI workflow, IPA/bundle verification, player guides, and IOS-05 qualification tooling are landed with Windows x64 and Linux GCC contract/unit/Vulkan verification. Open: author consultation, macOS CI Xcode lane runs, physical iPhone/iPad/Vision Pro hardware reports, and signed sideload release packaging.

- **IOS-01** Adopt the port. *P2, partial.*
- **IOS-02** Shared engine fixes first. *P2, partial.*
- **IOS-03** iOS and iPadOS client. *P2, partial.*
- **IOS-04** visionOS window and 3D mode. *P2, partial.*
- **IOS-05** Apple devices. *P2, not started (checklist tooling ready).*
- **IOS-06** Packages and player documentation. *P3, partial.*

Checkpoints, acceptance and evidence: [roadmap/ios.md](roadmap/ios.md).

## New user interface

Many retained screens and HUDs run by default, but no requirement is accepted at product level (0 / 317; 120 partial). Open: the production toolkit and editor, full source-bound migration, input and accessibility, and the seven final gates.

- **UI-01** Complete production settings and essential pages. *P1, partial.*
- **UI-02** Text, input and accessibility. *P1, partial.*
- **UI-03** Complete player and multiplayer workflows. *P1, partial.*
- **UI-04** Full GUI corpus migration. *P1, partial.*
- **UI-05** Resolve visual policy conflicts. *P1, partial.*
- **UI-06** Finish the visual authoring editor. *P1, partial.*
- **UI-07** Full UI performance. *P1, partial.*
- **UI-08** Final cutover. *P1, partial.*
- **UI-09** Production toolkit and engine integration. *P1, partial.*

Closed: UI-10, UI-11.

Checkpoints, acceptance and evidence: [roadmap/user-interface.md](roadmap/user-interface.md).

## Retail Quake 4 compatibility and campaigns

The retail gap ledger is closed and saves write portable v5. Open: full campaign playthroughs, effect parity, broader restore graphs, platform and historical-save evidence, and campaign demos.

- **Q4-02** Complete stock campaign and mode transitions. *P1, partial.*
- **Q4-03** Remaining BSE/effect parity. *P1, partial.*
- **Q4-04** Awakening campaign closure. *P1, partial.*
- **Q4-05** Save failure recovery. *P1, partial.*
- **Q4-06** Portable saves. *P3, partial.*
- **Q4-07** Genuine historical save corpus. *P1, partial.*
- **Q4-08** Save cost and durability. *P2, partial.*
- **Q4-09** Campaign demo recording and playback. *P2, partial.*

Closed: Q4-01.

Checkpoints, acceptance and evidence: [roadmap/retail-and-campaigns.md](roadmap/retail-and-campaigns.md).

## Rigid-body and ragdoll physics

Enhanced physics is opt-in; `g_enhancedPhysics 0` runs the unchanged legacy path. Open: the multiplayer and Awakening envelope scenes repeated on the current solver, a worst-frame overrun of up to 0.3 ms on two workloads, a review in motion and the default decision.

- **PHYS-02** Enhanced rigid bodies. *P2, partial.*
- **PHYS-03** Enhanced ragdolls and articulated figures. *P2, partial.*
- **PHYS-04** Behavior preservation and the impulse guard. *P1 for promotion, partial (reopened).*
- **PHYS-06** Promotion. *P2, partial.*

Closed: PHYS-01, PHYS-05.

Checkpoints, acceptance and evidence: [roadmap/physics.md](roadmap/physics.md).

## Multiplayer bots Arena and demos

Bot traversal, broader navigation and demo reliability are closed. Open: human play and physical workflows, the reference-parity items (match flow, pools, modifiers, HUD, spectating, identity, moderation, discovery, movement), the demo container and workflow, splitscreen and Horde.

- **MP-01** Competitive framework release closure. *P1, partial.*
- **MP-04** Arena completion. *P1, partial.*
- **MP-06** Liquid extensions. *P2, partial.*
- **MP-07** Coupled prediction and rewind. *P1, partial.*
- **MP-08** Network and content interoperability. *P1, partial.*
- **MP-09** Bot combat strength. *P1, partial.*
- **MP-10** Buying rules and the buy card. *P2, partial.*
- **MP-11** Classic multiplayer ruleset. *P2, partial.*
- **MP-12** Casual match flow and voting parity. *P1, partial.*
- **MP-13** Map pools, rotation and the player queue. *P2, partial.*
- **MP-14** Rulesets, modifiers and presets. *P2, partial.*
- **MP-15** Competitive HUD and client options. *P2, partial.*
- **MP-16** Live spectating and casting. *P2, partial.*
- **MP-17** Player identity, persistence and ranking. *P1, partial.*
- **MP-18** Server administration and moderation. *P1, partial.*
- **MP-19** Server discovery. *P1, partial.*
- **MP-20** Movement parity and a ProMode-style option. *P1, not started.*
- **MP-21** One demo container and a compatibility registry. *P1, partial.*
- **MP-22** The player's demo workflow. *P1, partial.*
- **MP-23** Demo storage efficiency. *P2, partial.*
- **MP-24** Demo robustness and platform breadth. *P1, partial.*
- **MP-25** Multiplayer splitscreen for up to four local players. *P2, not started.*
- **MP-26** Horde, a co-operative wave mode against Quake 4's Strogg. *P2, partial.*

Closed: MP-02, MP-03, MP-05.

Checkpoints, acceptance and evidence: [roadmap/multiplayer.md](roadmap/multiplayer.md).

## Audio and voice

Implementation is far along but no task is formally closed. Open: listening, microphone and device checks, mobile memory, and dialogue and subtitle coverage.

- **AUD-01** Retail distance semantics. *P1, partial.*
- **AUD-02** Physical device and timing lifecycle. *P1, partial.*
- **AUD-03** Bounded decode and compressed streaming. *P2, partial.*
- **AUD-04** Surround and mod reverb. *P2, partial.*
- **AUD-05** Functional multiplayer voice. *P1, partial.*
- **AUD-06** Independent dialogue volume. *P2, partial.*
- **AUD-07** Dialogue subtitles. *P1, partial.*

Checkpoints, acceptance and evidence: [roadmap/audio.md](roadmap/audio.md).

## Controller experience

Built and qualified with in-process virtual controllers. Open: the on-screen keyboard, the setup panel, stock-menu rows, multiplayer captures, the feel reviews and every physical run; PAD-10 is optional.

- **PAD-01** The controller in your hands is the one in charge. *P1, partial.*
- **PAD-02** Stick aim that reaches full speed and turns quickly. *P1, partial.*
- **PAD-03** Aim assistance for controllers. *P1, partial.*
- **PAD-04** Gyro aiming on its own terms. *P2, partial.*
- **PAD-05** Typing with only a controller. *P1, partial.*
- **PAD-06** A complete layout and settings. *P1, partial.*
- **PAD-07** Controller setup and test panel. *P2, partial.*
- **PAD-08** Haptics and lights. *P2, partial.*
- **PAD-09** Controller families on real hardware. *P1, partial.*
- **PAD-10** Advanced and assistive input. *P3, not started.*

Checkpoints, acceptance and evidence: [roadmap/controller.md](roadmap/controller.md).

## Desktop platforms and packaging

Windows x64 and Linux x64/Steam Deck are first-class; macOS arm64 and Linux ARM64 are previews. Open: Steam Deck, ARM64 and macOS physical signoff, the next release's update-download measurements and the first in-place update between two signed releases.

- **PLAT-01** Linux x64 and Steam Deck hardware breadth. *P1, partial.*
- **PLAT-02** Linux ARM64 promotion. *P1, partial.*
- **PLAT-03** Windows ARM64 client. *P1, partial.*
- **PLAT-04** macOS arm64 release evidence. *P1, partial.*
- **PLAT-05** Apple renderer and packaging decisions. *P2, partial.*
- **PKG-05** Delta-aware channels. *P2, implemented, measurement open.*
- **PKG-06** In-game updater and content storage. *P3, implemented, first in-place update open.*

Closed: PKG-01, PKG-02, PKG-03, PKG-04.

Checkpoints, acceptance and evidence: [roadmap/platforms-and-packaging.md](roadmap/platforms-and-packaging.md).

## Steam integration

Not started. STEAM-01's identity, licence and distribution decision comes first; with Steam absent or disabled the game always runs the unchanged path.

- **STEAM-01** Identity, licensing and distribution. *P2, decision pending.*
- **STEAM-02** Optional platform-services layer. *P2, not started.*
- **STEAM-03** Rich presence. *P2, not started.*
- **STEAM-04** Friends, invites and joining. *P2, not started.*
- **STEAM-05** Deck and client conveniences. *P2, not started.*
- **STEAM-06** Detection and lifecycle matrix. *P2, not started.*

Checkpoints, acceptance and evidence: [roadmap/steam.md](roadmap/steam.md).

## Engine loading safety and developer tools

Loading safety, compilers and core map-editor tools (TOOL-01 through TOOL-04) are closed. CORE-08 through CORE-13 (parallel level/asset loading, fast `.map`/PK4 I/O, generated-cache v2, Vulkan upload/RT BLAS/GL binary pre-warming, parallel startup decls/retained-UI cache/resident mode switching, and opt-in mip streaming/LRU retention) are implemented and verified on Windows x64, with Linux/macOS, promotion and HD-pack gates remaining. Also open: macOS, Android and human-session qualification for the unified game module (CORE-07), glTF 2.0 model/animation loading, SIMD joint blending with jobified pose/BSE emission and compact animation caches, thread-safe collision queries with deferred AI visibility caching, and core `idLib` allocator/atlas/spatial math/diagnostic hygiene (CORE-14 through CORE-17), Valve 220/TrenchBroom map interoperability (TOOL-05), and an opt-in in-engine developer profiler and live lighting/PBR inspector (TOOL-06).

- **CORE-07** One game module. *P1, partial.*
- **CORE-08** Parallel level-load phases, model/animation workers and early image prefetch. *P2, partial.*
- **CORE-09** Fast `.map` entity-only parsing and lock-free PK4 reads. *P2, partial.*
- **CORE-10** Fast generated-cache pipeline (`com_levelLoadModernization` v2) and single-pass image identity. *P2, partial.*
- **CORE-11** Vulkan persistent staging ring, whole-texture uploads and shader/BLAS load pre-warming. *P2, partial.*
- **CORE-12** Parallel startup declarations, retained-UI caching and in-place mode switching. *P2, partial.*
- **CORE-13** Progressive texture mip streaming and cross-level LRU asset retention. *P3, partial.*
- **CORE-14** glTF 2.0 static and skeletal model/animation pipeline. *P2, not started.*
- **CORE-15** SIMD joint blending, jobified skeletal pose/BSE emission and compact animation caches. *P2, not started.*
- **CORE-16** Thread-safe collision queries, contact manifold reduction and deferred AI visibility cache. *P2, not started.*
- **CORE-17** Core `idLib` allocators, atlas packing, spatial math and diagnostic warning hygiene. *P3, not started.*
- **TOOL-05** Valve 220 `.map` and TrenchBroom authoring interoperability. *P2, not started.*
- **TOOL-06** Interactive in-engine developer profiler and live lighting/PBR inspector. *P3, not started.*

Closed: CORE-01, CORE-02, CORE-03, CORE-04, CORE-05, CORE-06, TOOL-01, TOOL-02, TOOL-03, TOOL-04.

Checkpoints, acceptance and evidence: [roadmap/engine-and-tools.md](roadmap/engine-and-tools.md).

## Deferred design decisions

Nine deferred ambitions, not promised features: higher simulation rates, GPU skinning promotion, further GPU features, broadcast, extra gametypes, Awakening's unreachable content, authored audio mixing, other titles and further Steam services. Promote one into a task with scope and acceptance before implementing it.

Checkpoints, acceptance and evidence: [roadmap/deferred-decisions.md](roadmap/deferred-decisions.md).

## Release qualification and completion rules

One frozen package per candidate runs the [release qualification](release-qualification.md) matrix; the Windows x64 0.16.0 candidate C3 passes it. Open: the other platforms' packages, human and device reviews, hardware lifecycle cases, signing and the promotion decision.

- **REL-01** Exact final-package matrix. *P1, partial.*
- **REL-02** Visual and human evidence. *P1, partial.*
- **REL-03** Lifecycle and failure matrix. *P1, partial.*
- **REL-04** Close only proven scope. *P1, partial.*

Checkpoints, acceptance and evidence: [roadmap/release.md](roadmap/release.md).
