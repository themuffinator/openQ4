# Modern rendering engine

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [modernization history](../archive/2026-10-18/idtech5-modernization-roadmap.md),
[visible-light ownership history](../archive/2026-10-18/plans/2026-08-16-modern-visible-lighting-ownership.md),
[capability matrix](../engine-capability-matrix.md), [GPU skinning](../gpu-skinning-modernization.md),
[PBR production evidence](../archive/2026-10-18/plans/2026-10-04-pbr-production-readiness.md) and
[shadow production audit](../shadowmapping-final-audit-2026-09-05.md).

## REN completion checkpoints

**Estimate: 40%; 7/30 tasks closed (10 December 2026).** PBR, temporal features, qualified shared
rendering domains (REN-01), opt-in shape-preserving character mesh refinement
(REN-14), and opt-in blue-noise Vogel-disk shadow PCF (REN-17) exist. Aggregate modern lighting still has
`MODERN_LIGHTING_PARITY_PROVEN_DOMAINS=0`; neither feature presence nor domain
diagnostics establish whole-frame ownership or production performance. REN-15
through REN-30 add filmic blue-noise output dithering, opt-in outdoor/stereo
occlusion culling, blue-noise Vogel-disk shadow PCF, adaptive shadow-map LOD
and VRAM auto-budgeting, screen-space contact shadows, copy-free dual-cube
static/dynamic point-shadow splitting, per-face cube cache invalidation,
perforated shadow density and analytical skin SSS couplings, G-buffer-backed
GTAO and material-aware SSR, environment-aware raster smoke, synthesized
emissive-surface fill lights, physically reactive decals, selectable filmic
tone mappers with scotopic adaptation and 3D color-grading LUTs, stock-asset
auto-PBR / drop-in sidecar texture maps, screen-tile transparency overdraw
capping with cross-emitter batching, and IES photometric light profiles.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| REN-01 — Closed | All nine shared classic domains own stock (and, for subview forms stock content never authors, validation-room) views on a fresh GL/Vulkan package under the default preset, with 4x MSAA and with the post chain off: byte-identical to classic, visible content controls, named zero-commit rollback. They now draw into the scene target the classic walker uses. Defaults stay off. | Human appearance review of the retained captures and physical Linux/macOS/Android runs belong to platform qualification; default promotion is a separate owner decision. |
| REN-02 — Partial | In the laboratory the classic-lighting corridor owns classic stage shapes, cutouts, baked light, stencil-shadowed and shadow-mapped lights (bit 64, default `127`), overlays, CPU-skinned receivers, unlit classic ambient surfaces (bit 16) and lit classic translucent receivers (bit 32), each matched against native ARB2, composes with the shared domains behind `r_rendererOwnershipCompose`, and consumes `ClassicInteractionDomain`'s sealed interaction stream (`stream=1`). Since 9 December 2026 all 8/8 `game/airdefense1` poses are genuinely modern-owned both unshadowed (`0.0017–0.0098` mean level parity) and with full shadow maps (`0.0013–0.1271` standalone, `0.0065–0.2077` on `stream=1`, `P * (MV * v)` depth invariance, cached point-cube pool fast path, 4.4× fewer legacy draws `991 -> 225`, clean bit-16/32/64 rollbacks, 38/38 Round 9 lab controls + 9/9 GL self-tests pass). | Reducing CPU submit overhead (`5–6 ms` vs `3–4 ms` shadowed; `3.69 ms` vs `0.77 ms` unshadowed) via hierarchical lazy state/uniform rollback and stage-split dirty versioning across view/light/model/material/stage scopes, remaining stock-map blockers (`hub2` fog-blend overlays, `q4dm1` baked-order decals), Forward+ multi-point-cube PBR receiver pool, and sealed ambient/deform/GUI stream consumers before parity promotion. |
| REN-03 — Partial | Point/projected/CSM and hybrid shadow paths, caches and Vulkan translucent moments exist. A continuous-motion stock tour passes at default, cascaded and constrained budgets on GL/Vulkan with bounded slots and retained light; receivers after motion match a fresh render, as do moving doors, cutout and translucent casters under camera motion; static/live composition and cutout-alpha audits done (GL now falls back to stencil like Vulkan). The opt-in modern OpenGL receivers filter projected shadows with the classic kernel and PCSS-lite blocker search since 17 November; a widened PCSS radius now softens the same pixels as the classic receivers (84% overlap), where before it changed none. The 9 November [stencil-parity audit](../shadowmapping-audit-2026-11-09.md) fixed prelight-only (`noDynamicShadows`) lights losing their shadows, `noSelfShadow` world geometry no longer shadowing `noSelfShadow` receivers under prelit lights, the one-sided five-tap kernel and the packed-depth wrap at the far envelope. Since 23 November a light whose source lies outside its own box (an off-centre point light, a parallel sun) casts the static world into its map from the front caps of its dmap prelight volume, the triangles its stencil shadow is built from (`r_shadowMapPrelightCasters`): against stencil, mcc_landing's `light_9083` goes from 48.9% of a view wrongly shadowed to 0.01%, `light_9081` from 10.4% wrongly lit to 0.22%, and q4cmp13's suns from 30.9% wrongly lit to 0.7%, on both backends, with the existing motion, mover and caster-cycle gates passing; the `noSelfShadow` world-geometry rule has its image on both backends. Since 24 November the 78 stock volumes whose caps dmap folded away give their caps too (a grate inside the light's box keeps its holes, `r_shadowMapPrelightCutouts`), and distant and parallel lights store every caster by the stencil rule, with the face verdict measured right for their projections and almost none of the receiver bias that let light through behind a far-shell caster (`r_shadowMapDistantFarShell`, `r_shadowMapDistantFarShellBias`): over twelve off-centre lights the summed worst-view share that stencil shadows and the map lights falls from 29.0 to 5.4 points on both backends (hub2's `light_6456` 13.1% to 0.4%, Air Defense 1's `light_7910_cursed` 1.9% to 0.03%, `light_9083` 1.0% to 0.2%) while the share the map alone shadows rises from 9.4 to 10.1, every light's two shares together falling; the motion, mover, caster-cycle and sunlight gates pass on both. mcc_landing's `outdoor_Main` has no prelight volume, so the caster never reached it; the 23 November reading did not repeat. | Physical platforms; the quiet-machine FPS-02/FPS-03 budgets; for lights whose source lies outside their box: network1's tube lights, where a grate's own prelight caps darken 7.8% of a view that stencil leaves lit (6.8% before the round; cause not established), why the synthesized projections raster unmirrored against their determinant, and the 31 lights with no prelight volume, which keep their surface casters. The cascade range end is closed (19 November, whole-light last cascade). |
| REN-04 — Closed | Exact vectors, TAAU and dynamic resolution; cumulative resolve counters and a GL/Vulkan runtime gate (cuts, capture, pause, restart, failed presents, mirrors, stale timing, scale recovery, SMAA rollback). Mirror/remote-view, withheld-present and capture-depth gaps fixed; the picture is still at rest (#216). A temporally upscaled scene samples sharper texture mips (16-18% more detail at 50% scale, stability unchanged), and Vulkan corrects the NVIDIA driver's softer anisotropic filter, so its frames hold OpenGL's detail. | Human review of ghosting and disocclusion on the reference display and physical Linux/macOS/Android belong to platform qualification. |
| REN-05 — Partial | Authored PBR, animated/MD5R models, box probes and indirect-only SSAO/HBAO/GTAO have scoped evidence. SSAO parity controls repaired after half-resolution SSAO, with a matched half-resolution control; both the Intel Iris Xe Vulkan and Mesa (`llvmpipe`/`lavapipe`) SSAO/HBAO/GTAO residuals are traced to `cutout`'s alpha-tested mip-4/6 rounding boundary and tightly bounded to `cutout`'s AO neighbourhood (0 outside `cutout`, 0 directly lit PBR pixels, 30/30 on all four driver stacks and GL/Vulkan parity); skin substitutions and a mixed PBR/classic model on packed MD5R match CPU skinning. lavapipe's one-byte difference is traced to its texel decode and bounded to lavapipe. The showcase map qualifies skins, a mixed PBR/classic model, cutout coverage and shadows on both renderers (67/67 each, procedural stand-ins), and collapsing `shadow_interaction.fs`'s 40× duplicated cascade bodies eliminated the NVIDIA OpenGL PBR projected-shadow cold-compile RAM spike (4.2 GB -> 3.1 GB, zero spike over warm launch; cold launch 64 s -> 36 s, byte-identical captures). | Real textures.com materials (the owner's downloads); physical Linux/Apple fallback (PLAT). |
| REN-06 — Partial | Probe admission decided (RGBA8/sRGB/generated RGBA16F; compressed, oversized and authored HDR excluded); cold misses filter on a background job and publish within the 4 ms budget on both backends; SSR and SSGI pass individually and together with byte-exact master-off rollback on GL/Vulkan in seven stock scenes; a map's own baked probe, a probe captured in a stock scene and authored decals pass on both renderers; a scratch re-bake of one bundled grid is measured. | Re-bake of the cropped bundled grids (owner decision, evidence recorded); quiet-machine cost of the leaves beyond the first scene; other GPUs/platforms and appearance review (PLAT). |
| REN-07 — Partial | Device-aware presets, measured culling/HUD improvements and the opt-in Vulkan render thread exist: stage 1 (tic overlap) and stage 2 (front-end overlap) with retained index and static vertex streams. 23 November, Windows x64 Vulkan: the per-frame join that had removed all overlap since 6 November is fixed; frozen Quality captures are bit-identical between modes 0, 1 and 2 on four single-player views and within the mode 0 floor in multiplayer; 100 resize/scale cycles and a restart per mode stay within the memory, handle, cache and Vulkan-allocation bounds with validation clean. Snapshot work per mode 2 frame then fell 46% in a same-binary A/B (17.0 M to 9.2 M thread cycles): front-end-only streams are no longer frozen, frame-temporary indexes no longer thrash the retained index cache (under 1,000 entries, not 32,768), one lease per version per frame, reused per-view tables; parity unchanged. 9 December 2026: fixed a critical regression (`2af852fcf`, 2 Dec) that dropped `rt_config = glConfig` from `vk_RenderThread.cpp` so the worker's `thread_local glConfig.isInitialized` stayed false (`0` frames submitted in modes 1 & 2; now pinned in `renderer_render_thread_runtime.py`), eliminated duplicate `tri->verts` validation/retention/copying beside `tri->ambientCache` in `FrameSnapshot.cpp`, and restored `VK_StaticGeo` resident static vertex/shadow-volume residency in mode 2 via opaque `vertCache_t::snapshotSource` (`r_vkStaticGeometry 2` verified `1,704` draws / `17.9 MB`, `0` mismatches). Quiet apples-to-apples 1280×720 Quality comparison (`airdefense1`): mode 2 flipped from `2.670 ms` (+17.3% over mode 0) to `2.257 ms` (-10.5% below mode 0 `2.521 ms`; mode 1 `2.144 ms`), cutting copied bytes `-45.0%` (`2.46 -> 1.35 MB/f`), retained static vertex bytes `-46.9%` (`2.89 -> 1.53 MB/f`), resident cache `-35.7%` (`5.31 -> 3.42 MB`, `vEnt 378 -> 201`), snapshot CPU work `-27.6%` (`2.88 M -> 2.08 M cycles/f`), and mode 2 ring vertex traffic `-61.1%`; 4-map `r_vkValidation 1` parity verified bit-identical captures/readbacks (`0` validation errors). | Matched five-run quiet mode 0/1/2 promotion evidence (mode 0 now clears the 2560×1440 Quality floor 4/4 at `5.85–6.55 ms` p99 and mode 1 clears at `6.65 ms`; mode 2 is `7.15 ms` p99); physical display/input qualification; Wayland/macOS runtime coverage. |
| REN-08 — Closed | Motion blur coexists with TAA, owns exact skinned/weapon vectors, is frame-rate independent and reports requested/effective state; 41 GL/Vulkan combination cases pass. | Physical Linux/macOS/Android and appearance review belong to platform qualification. |
| REN-09 — Partial | Per-light shadowed scattering replaces the REN-06 leaf on GL and Vulkan: falloff/projection images, point, projected and cascaded-sun maps, stencil-light policy (none by default), oriented/projected stock fog volumes with multi-scattering light extinction, composite before fog and translucents (plus post-fog additive lit-fog pass), priority-ranked budgets, status reporting, exact rollback; frozen outdoor/indoor captures, moving casters, TAA history, dynamic resolution, subviews, VR stereo, rotated fog and HDR tonemapping pass on GL and Vulkan. 5 December 2026: fixed OpenGL face-culling restore bug (0.00–0.01 level GL/VK scatter agreement), added true oriented fog frustums, analytical frustum ray clipping, fast composite depth reconstruction (-42 to -70% full-res cost on shared machine), skybox preservation, and balanced defaults (`r_volumetricTotalLimit 0.35`; Air Defense 2 flashlight +34.3 -> +4.2 levels, Tram 1 +19.6 -> +1.8 levels). Evidence: [volumetric lighting](../volumetric-lighting.md). | Per-tier cost against FPS-01 on a quiet reference machine (a shared-machine ladder is recorded), the owner's visual review of the updated defaults, and physical Linux/macOS/Android runs with the Apple GL 2.1 and GLES declines (PLAT). |
| REN-10 — Closed | HBAO (`r_ssaoMethod 1`), GTAO (`2`) and a brute-force reference (`3`) beside SSAO on GL and Vulkan, sharing SSAO's occlusion target, separable filter, resolve and indirect-only PBR field; native PBR's multi-bounce and specular occlusion; classic multi-bounce; temporal pattern turn under TAA. GTAO closer to the reference than SSAO with fewer halos, HBAO as close as SSAO; backend parity, exact rollback, cost at or near SSAO ([evidence](../presentation-owners.md#ground-truth-ambient-occlusion-ren-10-21-november-2026)). | VR headset and GLES/mobile hardware runs; a preset decision. |
| REN-11 — Closed | Ray-marched parallax occlusion for the PBR `heightMap` keyword on GL and Vulkan: one shared kernel, refinement, distance fade, gradient-correct sampling, optional self-shadow; every lighting pass traces the same ray (per-light, shadow-mapped, ambient, environment, probes, grids, diagnostics). The retail `Parallaxbump` stage upgrades on Vulkan. Default off with byte-identical rollback; backend parity within the flat-surface noise; cost priced at 2560x1440 ([evidence](../parallax-occlusion.md#qualification-21-november-2026)). Stock content has no parallax surface. | Linux (Mesa GL and Vulkan) and the Android emulator (GLES declines cleanly) pass. VR headset confirmation and physical Linux GPUs, macOS and Android devices belong to platform qualification; a preset decision waits for authored content. |
| REN-12 — Partial | Depth of field on GL and Vulkan from one lens model (`DepthOfFieldCore.h`): thin-lens CoC from the view's field of view on a 36 mm sensor, autofocus with an eased pull, tile-dilated scatter-as-gather bokeh (round or bladed, highlight weighting) at half or full resolution, before motion blur and bloom. The `r_dof*` promotional camera is cheat-only with no menu entry. The game asks through `SetViewDepthOfField` (render API 38, a `renderViewDepthOfField_t`): the weapon wheel's view-weapon focus, a focused in-world GUI (a thin lens on the cursor's point, view weapon kept sharp by `VIEW_DOF_SHARP_VIEW_WEAPON`), and map scripts (`sys.setDepthOfField`, `setDepthOfFieldFocus`, `setDepthOfFieldLens`, `clearDepthOfField`, declared by the compiler on first use, state saved in the worldspawn's spawn args). The player's **Depth of Field** setting (`r_depthOfField`, SYSTEM catalog V8) gates both and is on from Enhanced up. Windows captures on both backends; `DepthOfFieldCore` native test. Priced and trimmed 25 November (performance report section 21): spaced gather samples cut ~1/3 of Vulkan `dof` cost, and on 9 December non-blocking `GL_TIMESTAMP` GPU timing (`r_dofProfile`) resolved OpenGL at 2538×1312 (`0.854` vs `1.186 ms` `-28.0%` screen-focus, `1.018` vs `1.211 ms` `-15.9%` cinematic, `0.800 ms` Q2, `3.556 ms` Q3, `0.801 ms` post-`vid_restart`, `0` GL errors). | No declared FPS budget for this situational pass; Linux, macOS and Android (GLES declines) not run; capture-tool review of the bokeh on authored character shots; the campaign's cinematics (REN-13). |
| REN-13 — Partial | Engine-driven cinematic focus (`CinematicDepthOfFieldCore.h`, `CinematicDepthOfField.h/.inl`) and per-scene campaign/Awakening direction table (`CinematicDepthOfFieldTable.h`, 25 rules) implemented on top of REN-12's thin lens with zero save-format or stock-script changes: tracks live animated head/eye joints, prioritizes lip-syncing/voice speakers, detects authored and geometric camera cuts, pulls focus smoothly in log space, supports held subjects, rack focus, and logo-card exclusions, and yields cleanly to explicit `sys.setDepthOfField*` scripts and `r_depthOfField 0`. Verified via `openq4-cinematic-depth-of-field-core` and `tools/tests/renderer_cinematic_dof.py` on `airdefense1` and `dispersal` across GL and Vulkan (0 validation errors, byte-identical off rollback, 0.06–0.16 level GL/VK parity, reviewed captures; 8 December 2026). | Remaining stock campaign cinematics' reviewed captures (beyond `airdefense1` and `dispersal`), direct `sys.setDepthOfField*` calls in Awakening `scripts/openq4/` scripts where desired, and owner visual review. |
| REN-14 — Closed | Load-time crease-aware Phong subdivision of animated MD5 bind-pose meshes (`Md5MeshRefinementCore.h`, `Model_md5.cpp`) behind opt-in `r_md5Subdivision` (`0` off default, `1` Medium 4×, `2` High 16×), exposed as **Character Mesh Detail** under **Settings → Display → Experimental** across all 12 language tables, plus console tuning (`r_md5SubdivisionCreaseAngle`, `r_md5SubdivisionStrength`, `r_md5SubdivisionScope`, `rendererMd5RefinementStatus`). Cross-submesh 3D position welding, canonical seam weights, per-sector planar-cap cylinder overrides (`KEEP_SHARP` / `SMOOTH_FULLY`), lockstep floating decal patch inheritance (marine shoulder/chest insignia), top-4 normalized joint-weight capping (`0` GPU-skinning residual-weight fallbacks), untouched unrefined bounds and `InstantiateBaseTraceModel` trace fallback, and on-demand Vulkan index-ring growth (8–48 MiB). Windows x64 GL & Vulkan validated with byte-identical off/live-rollback captures, exact bounds/trace/projectile hit invariance, stencil/shadow-map/wound-overlay parity, 24-case skinning/shadow benchmarks, and reviewed close-up captures (3 December 2026). | Physical Linux/macOS/Android GLES runs and project-owner visual review belong to platform/release qualification; hardware tessellation remains deferred. |
| REN-15 — Not started | None yet. | Hoist the clean-room 64×64 periodic Void-and-Cluster blue-noise generator (`vk_RayTracing.cpp`) into shared renderer core and apply opt-in triangular-distribution blue-noise dithering (`r_dither`) in OpenGL and Vulkan 8-bit SDR tone-map/display-mapping passes with exact `0` rollback and `VK-08` HDR bypass. |
| REN-16 — Not started | None yet. | Opt-in, backend-neutral software/Hi-Z occlusion culling pass (SIMD masked software rasterizer on `idJobSystem` or conservative Hi-Z visibility culling) reducing entity, light and shadow-caster work in open outdoor scenes, Horde arenas and dual-eye VR (`VR-04`) with exact opt-off rollback. |
| REN-17 — Closed | Shared clean-room 64×64 periodic Void-and-Cluster blue-noise generator (`BlueNoiseCore.h`, `openq4-blue-noise-core` native test) feeding OpenGL (`_blueNoise` on texture unit 11 with IGN fallback when `maxTextureImageUnits <= 11`) and Vulkan (`set 7, binding 6` persistent RGBA8 `NEAREST`/`REPEAT` tile). Opt-in golden-angle Vogel-disk PCF on point-light depth cubes (`r_shadowMapPointFilterMode 2`) and non-PCSS projected shadow maps (`r_shadowMapFilterMode 3`) with deterministic static spatial rotation when `!viewDef->temporalJitterEnabled` and 64-frame golden-ratio temporal phase stepping under `REN-04` TAA. Validated 10 December 2026 on Windows x64 OpenGL and Vulkan (`r_vkValidation 1`, `0` errors) across stock `game/airdefense2` (point & spotlight) and `game/airdefense1` (projected/CSM) via `tools/tests/renderer_shadow_vogel_pcf.py`: `0` changed pixels on live opt-off rollback and static non-TAA repeats, improved 5- and 9-tap penumbra gradation (`12.92 -> 14.01` Vulkan / `13.66 -> 14.86` GL 8×8 levels at 5 taps), `90/90` live TAA history resolves (`0` fallbacks), and steady-state 1280×720 GPU parity (`6.327` vs `6.388 ms` Vulkan 9-tap point, `6.515` vs `6.753 ms` Vulkan 5-tap projected, `4.957` vs `4.987 ms` GL 9-tap point). | Physical Linux/macOS/Android GLES runs and default-preset review belong to platform qualification (GLES and Apple GL 2.1 decline shadow maps to stencil automatically). |
| REN-18 — Not started | None yet. | Opt-in per-light radius-adaptive and distance/screen-coverage shadow-map resolution tiers plus VRAM-aware auto-budgeting with dual-watermark (e.g., 80%–90%) hysteresis-smoothed farthest-light downscaling to preserve world-space texel density and prevent point-cache thrash/spill while keeping near-light sharpness and exact uniform-size rollback. |
| REN-19 — Not started | None yet. | Opt-in noise-free per-light screen-space contact shadows (`r_contactShadows`) folded into the OpenGL and Vulkan interaction passes via a short view-space depth march with soft occlusion ramps and 2×2 quad-staggered derivative averaging, auto-bypassed when `r_rayTracing 1` hardware RT shadows are active, with exact `0` rollback. |
| REN-20 — Not started | None yet. | Opt-in copy-free dual-cube static/dynamic point-shadow split rendering live moving casters into a separate scratch cube (optionally 1–2 resolution tiers coarser with proportionally scaled PCF and bias) and taking `min(staticCube, dynCube)` in OpenGL and Vulkan receivers instead of copying resident static cubes per frame, preserving `LOCAL`/`GLOBAL` ownership and exact rollback. |
| REN-21 — Not started | None yet. | Opt-in per-face point-cube cache invalidation hashing casters per face (`0..5`) so warm misses re-render only dirtied faces rather than all six, coordinating with Vulkan single-pass layered point rendering and OpenGL face passes, with exact full-cube invalidation rollback. |
| REN-22 — Not started | None yet. | Opt-in material lighting and shadow couplings on OpenGL and Vulkan: ordered/blue-noise dithered partial-opacity density control for alpha-tested perforated casters (grates/fences/foliage) and asset-free analytical skin/flesh subsurface scattering (per-channel RGB wrapped diffuse + warm penumbra scatter) on eligible character materials, each with exact opt-off rollback. |
| REN-23 — Not started | None yet. | Opt-in lightweight normal + roughness/metalness G-buffer feeding bump-normal, depth-mip, bent-normal, temporally accumulated GTAO (`REN-10`) and material-aware SSR (`REN-06`) with full-resolution Fresnel × gloss compositing, Vulkan `terminateInvocation` early-out, and baked room cubemap fallbacks on OpenGL and Vulkan, with exact rollback. |
| REN-24 — Not started | None yet. | Opt-in environment-aware raster lighting and atmospheric blending for soft smoke, steam, dust and haze particles on OpenGL and Vulkan (darkness opacity fade, 6-axis directional ambient-cube + prime-light scene tint/scattering, and absorbing soot density) without requiring hardware RT, cooperating with `r_rtLitParticles` and `REN-29` while keeping exact `0` rollback. |
| REN-25 — Not started | None yet. | Opt-in bounded synthesis of dynamic projected fill lights from bright in-world GUI screens, emissive world/prop surfaces and view-weapon emissives on OpenGL and Vulkan without map edits, with reach/cone/budget caps and exact `0` rollback. |
| REN-26 — Not started | None yet. | Opt-in physically reactive surface-modifying decals on OpenGL and Vulkan: wet blood specular sheen/low roughness/film relief and matte dirt/scorch roughening + metalness masking across direct lighting and `REN-23` reflections, with exact opt-off rollback. |
| REN-27 — Not started | None yet. | Selectable filmic HDR tone-mapping curves (AgX, Khronos PBR Neutral, Reinhard, ACES with configurable highlight knee/desaturation and overbright headroom), opt-in scotopic low-light eye-adaptation desaturation and film grain, and opt-in CPU-baked 3D color-grading strip LUTs on OpenGL and Vulkan, aligned with `VK-08` HDR output and exact default rollback. |
| REN-28 — Not started | None yet. | Opt-in stock-asset auto-PBR material classification table (with live tuning) and automatic drop-in sidecar texture discovery (`_orm` / `_rmao` packed PBR maps and baked per-model `_ao` occlusion maps with directional micro-shadows without `.mtr` edits) on OpenGL and Vulkan, keeping stock classic shading as the unchanged default. |
| REN-29 — Not started | None yet. | Opt-in screen-tile transparency overdraw capping (per-tile fixed ring-buffer dropping farthest occluded layers) and cross-emitter transparent/BSE particle batching with separate emissive and absorbing index streams on OpenGL and Vulkan, bounding worst-case combat fill-rate spikes on iGPUs/mobile/VR (`FPS-10`, `VR-04`) with exact per-segment rollback. |
| REN-30 — Not started | None yet. | Opt-in clean-room IESNA LM-63 photometric light profile loader and symmetry-aware candela projection image generator for modern PBR/community maps (`REN-05`) on OpenGL and Vulkan, with editor preview support and zero effect on stock lights. |

## REN task evidence and acceptance

- [x] **REN-01 — P1, qualification: promote shared classic domains individually.**
  Finish fresh-package GL/Vulkan acceptance for root GUI, in-world GUI, ambient,
  interaction, fog/blend, deform, subview, cinematic/post and special-frame owners.
  Cover stock fixed cameras, mapped/stencil/hybrid lights, dynamic/cutout casters,
  direct/dynamic mirrors, remote/x-ray/refraction views, nested color/depth/cubemap
  targets, `_currentDepth`, root post and render-demo/Raven effects. Require
  nonzero executed ownership, same-backend classic parity, visible effect deltas,
  complete zero-commit rollback and human/platform evidence for each domain.
  Completed 13 November 2026 on Windows x64 OpenGL and Vulkan.
  `renderer_shared_domain_qualification.py` runs each domain on a fixed stock
  pose (or, for subview forms no stock material authors, a validation room
  compiled into the run's save path) from a freshly built package, under the
  default preset, with 4x MSAA and with the post chain off. Each check requires
  owned views on the active backend and none on the other, a frame
  byte-identical to classic (alone and with every domain on), a visible
  content control and a named zero-commit rollback. The final run, from a
  fresh package built from the change set, passed 98 of 99 domain checks in 87
  runs (RTX 4060 Laptop GPU). The one failure was classic flicker: OpenGL
  stencil shadows under 4x MSAA flipped isolated pixels between two classic
  frames. The cause is NVIDIA's OpenGL driver, which shades overlapping draws
  into a 4x or 8x multisampled target slightly differently from frame to
  frame with an identical command stream; the harness now serializes classic
  OpenGL draws (`r_glSerializeDraws`, validation only) and the combination
  passes. OpenGL render-demo playback under
  the default preset, left out of that run, now passes: the renderer's scene
  target starts every frame cleared, so uncovered pixels no longer carry the
  last frame's bloom.
  Under the default presets nothing had ever been owned. Fixed: the adapters
  refused every render target, though the classic walker draws the view into
  the renderer's own scene target or the game's forward target (both
  backends); Vulkan moved a view to the swapchain whenever a domain was on,
  which changed the classic work beside it by up to 18 levels; dense views
  overflowed the 1024 per-frame geometry records; every stock in-world GUI was
  refused for its mirrored GUI transform; the ambient domain refused any lit
  view; the interaction domain refused every CPU-skinned character (it read
  `deformedSurface` as GPU posing, the misreading classic fixed in #73) and
  every distant point light's projected map (labelled a cube); Vulkan batched
  the HUD with the final scene composite; and Raven fallbacks were miscounted.
  Stock-content boundaries, by design: the retained HUD's backdrop blur,
  ambient views with decals/BSE/post surfaces, cubemap and depth subview
  targets (no producer) and wall-clock GUI video parity. The all-mapped scene
  ran with the static shadow cache off until 14 November, when its two gaps
  closed: classic Vulkan no longer regenerates composed maps under the
  interaction switch (the sealed stream composes and reads resident hits
  like classic), and OpenGL's sealed cache records carry classic's light
  class, so a distant point light's cached pass is owned. The
  defaults stay off: promotion is an owner decision on the
  [evidence](../renderer-validation-matrix.md#shared-classic-domain-qualification-ren-01).
  Human appearance review and physical Linux/macOS/Android runs belong to
  platform qualification (PLAT), as for REN-08.
- [ ] **REN-02 — P2, implementation and qualification: finish aggregate modern
  lit-frame ownership.** Inventory the remaining material/light semantics against
  implemented shared corridors; finish coherent whole-frame lighting and
  composition before changing parity masks, auto-promotion or core-profile defaults.
  Require meaningful visible lighting, complete stock fallback and measured CPU/GPU
  benefit. Diagnostic readiness is not proof that the new executor owns gameplay.
  Progress, 6 November: the inventory is written
  ([modern lit-frame inventory](../modern-lit-frame-inventory.md)). No lighting
  domain is proven by default, so every lit stock frame declines to ARB2,
  usually as `lighting-parity-unproven`. The only per-material proof covers
  PBR and two narrow classic classes, and every modern-path corridor runs only
  in a laboratory mode (`r_pbrLinearScene`). The aggregate executor and the
  REN-01 shared domains are still mutually exclusive.
  Step 1 has begun: classic cutouts now join the proven classes and match
  native ARB2 in the laboratory: flat-bump diffuse cutouts on the forward
  path (`production-fixed-cutout`, mean 0.28 levels) and bumped, specular
  cutouts through the classic-lighting corridor (`production-fixed-cutout-bump`,
  mean 0.25), each with 5 bounded hole-edge pixels.
  Texture-matrix and vertex-coloured materials follow as corridor-only
  fallbacks (`production-fixed-texmatrix` and `production-fixed-vertex`,
  both mean 0.25 levels; an interaction takes its vertex colour from the last
  diffuse or specular stage, which the fixture now honours).
  Stage expressions (conditions, colours, matrices) and multi-set materials
  follow (`production-fixed-condition`, `-multistage`, mean 0.25 levels).
  Step 1 now covers the dominant classic interaction shapes inside the
  corridor; what remains of it is cutouts and light grids combined with
  those fallbacks.
  Step 3 is done: the classic-lighting and baked-grid corridors also run in
  display-referred modern frames (`r_pbrLinearScene 0`), and the fog/blend
  corridor already did. Every class above, the light grid and a fog light
  match native ARB2 there (`production-fixed*-display`, byte-identical except
  the grid's 1-level maximum).
  Step 2 is done for corridor-owned classic surfaces: ambient lights draw
  with ARB2's ambient normal cube there and match native ARB2
  (`production-fixed-ambient`, byte-identical in display frames).
  Progress, 23 November: step 1's combinations are owned for one stage set.
  A per-draw classic stage (`uClassicStage`) lets the depth and forward
  passes test a cutout's alpha and add baked light through the stage's
  texture matrices, colour and vertex colour, as ARB2 does. Cutouts with a
  texture matrix, vertex colour or a conditioned stage match native ARB2 at
  mean 0.25 levels with 3 to 5 bounded hole-edge pixels, and byte for byte in
  display frames apart from those pixels (`production-fixed-cutout-*`).
  Baked-light receivers are composed frames inside the controls' limits
  (`production-fixed-grid-*`); see the inventory for what those controls do
  and do not prove. Several stage sets with baked light, and several
  alpha-tested stages, decline by name.
  Step 4 is done for classic receivers of stencil-shadowed lights: a light
  ARB2 shadows with stencil volumes by policy is drawn by the corridor with
  ARB2's own stencil pass (`production-fixed-stencil`: mean 0.25 levels; in a
  display frame the specimen is byte-identical and 3 pixels of the whole
  frame differ by 1 level). Shadow-mapped lights, a stencil light that also
  lights a PBR surface, and the point-cube pool remain.
  Step 5: `r_rendererOwnershipCompose` (default 0) lets the aggregate
  executor and the shared world domains be requested together with one owner
  per pass. The aggregate executor composes the frame it owns while the
  shared interaction stream is sealed and left undrawn, and a frame it
  declines is drawn by that stream, byte-identical to ARB2
  (`production-fixed-compose`, `production-fixed-stencil-compose-fallback`).
  The corridor still derives its own interactions; moving it onto the sealed
  stream remains.
  Named rollbacks: `r_rendererModernClassicShapes` (bit 1 stage state, bit 2
  stencil lights; bits 4 and 8 since 24 November) and `r_rendererOwnershipCompose 0`. No parity mask,
  promotion token or default changed.
  Step 6 is not reached: no stock view is owned. Of eight
  `game/airdefense1` poses with the modern path requested and shadows off,
  the corridor declines four on skinned character geometry and four on a lit
  surface without a forward command, and the frames' first blockers are
  stage colour and stage conditions on shapes the corridor does not take
  ([census](../modern-lit-frame-inventory.md#stock-views-step-6)). Requesting
  the path there costs a declined frame 8.4 ms against ARB2's 4.9 ms on
  average (shared-machine numbers, not budget evidence), so there is a cost
  to remove and no benefit to show yet.
  Remaining, in order: the stock shapes that census names, shadow-mapped
  lights and the point-cube pool, the corridor on the sealed interaction
  stream, then measured CPU/GPU benefit on owned stock views before any
  promotion.
  Progress, 24 November: the lit shapes that census named are owned.
  - **Overlay stages** (`r_rendererModernClassicShapes` bit 4). A lit
    material's ambient stages are drawn by ARB2 over the composed frame in
    sort order when their colour does not depend on the lit colour beneath:
    additive glows (`generic_glow_mi` and its kin), `maskcolor` alpha writers
    with the `GL_DST_ALPHA, GL_ONE` reflections they weight (the marine
    helmet), and stages a stage expression keeps off. A material perforated
    only by such stages (the corpse-burn guide) draws opaque in a frame where
    none is active, as ARB2's depth fill does.
  - **Front-end geometry** (bit 8): CPU-skinned and other front-end-deformed
    receivers.
  - Laboratory, display frames against native ARB2: a glow, a conditioned
    and parm-coloured glow, and the mask-weighted shape are byte-identical
    on the specimen; a glow over baked light matches as its flat baseline
    does (mean 0.02, max 1). The linear scene and a fog or blend light
    decline overlays by name; clearing bit 4 hands the frame to ARB2.
    Every earlier control passes again.
  - A second census names every refusal (`gfxInfo` prints the material
    reason and a `Modern material proof:` line). On `game/airdefense1` the
    corridor is ready on two of eight poses, where the frame stops at an
    unlit decal; the other six stop at a lit translucent decal. A lookup by
    vertex cache replaced a per-surface scan of the submit plan, which had
    cost the newly ready poses 96 and 37 ms a frame; requesting the path now
    costs a declined frame 8.0 ms against ARB2's 4.1 (shared machine)
    ([census](../modern-lit-frame-inventory.md#stock-views-step-6)).

  Progress, 9 December: the two remaining census shapes are owned, delivering
  the **first genuinely modern-owned stock gameplay views** (8/8 unshadowed
  `game/airdefense1` poses, `exec=1 composed=1`, `Modern material proof:
  proven=1`):
  - **Unlit classic ambient surfaces** (`r_rendererModernClassicShapes` bit 16,
    default `63`): opaque unlit screens/glass write modern depth and all unlit
    non-PBR ambient surfaces (decals, glass, sky, smoke/effects) are handed to
    `RB_STD_DrawView` in pre-fog and post-fog sort order over the composed
    frame, declining in the linear scene (`unlit-ambient-linear-scene`), on
    pre-fog fog/blend lights (`unlit-ambient-fog-blend`), or when a modulating
    pre-fog decal would run after baked light-grid irradiance
    (`unlit-ambient-baked-order`).
  - **Lit classic translucent receivers** (bit 32): `MC_TRANSLUCENT` lit
    materials (such as stock `textures/decals/stain01bwet`) execute their
    translucent interactions in the corridor (`GL_LEQUAL`, `MF_POLYGONOFFSET`,
    `r_stencilTranslucentShadows`) and their ambient stages in the walker.
  - **Five stock-view parity bugs fixed:** sidecar/portal-sky premature
    composition and depth pollution (`RF_PORTAL_SKY` excluded from modern
    depth/forward/composition), `FinishVisibleComposition` buffer/sampler/
    `idVertexCache::InvalidateBufferBindings()` hygiene, `shouldCreateBackSides`
    backface culling in `ApplyCommandCullState`, `MaterialResourceTable`'s
    `alphaTestRegister` pre-set bug (which left perforated materials sampling
    `EXP_REG_TIME` instead of their stage's `alphaTest` register), and 1-ULP
    `GL_EQUAL` depth relaxation for fixed-function overlays over modern depth.
  - **Verification:** frozen same-frame ARB2 vs Modern GL parity across all 8
    owned `game/airdefense1` poses is `0.0017–0.0098` mean abs levels out of
    255 (`0.0003%–0.1140% > 2` levels, 0.000% ARB2 noise); bit-16 (`47`) and
    bit-32 (`31`) rollbacks decline cleanly by name; 41/41 PBR laboratory
    controls (including 11 new unlit-opaque/decal/postfog, translucent, and
    rollback controls — byte-identical on unlit opaque/decal/postfog, max 1
    level on lit translucent) and 9/9 OpenGL renderer self-tests pass.
    Shared-machine owned frame CPU averages `4.75 ms` (`submit 3.69 ms`) vs
    ARB2's `1.91 ms` (down from `8.0 ms` declined; GPU `1.03 ms` vs `3.44 ms`;
    [third census](../modern-lit-frame-inventory.md#stock-views-step-6)).

  Progress, 9 December (Round 9): shadow-mapped lights in the corridor,
  sealed `ClassicInteractionDomain` stream consumption, multi-point-cube pool
  fast path, and `P * (MV * v)` depth invariance:
  - **Shadow-mapped lights** (`r_rendererModernClassicShapes` bit 64, default
    `63` -> `127`): `RB_ARB2_DrawModernClassicShadowMappedLight` renders
    corridor-owned shadow-mapped lights directly into the corridor accumulation
    target with state-cache-synced FBO override restore, explicit
    `CT_FRONT_SIDED` culling after `RB_SetDefaultGLState()`, and pure-classic
    bypass of redundant modern PBR `PrepareReceiverMaps` / atlas slot checks;
    clearing bit 64 declines cleanly (`rollback-shadow-mapped:<light>`).
    `RB_ModernShadowMapRender` also copies cached `g_pointShadowMapCache[]`
    faces directly into `modernPointReceiverAtlas`.
  - **Sealed interaction stream (`stream=1`):** with
    `r_rendererOwnershipCompose 1 && r_rendererSharedWorldInteraction 1`,
    `PrepareClassicLighting` consumes `ClassicInteractionDomain`'s sealed
    stream instead of walking `vLight` chains independently.
  - **`P * (MV * v)` depth invariance:** unified clip-space evaluation across
    `ModernGLShaderLibrary` (`uProjectionMatrix`), `ModernClassicLightingGLSL`,
    `CompileLinearFogBlendProgram`, and `shadow_interaction.vs` /
    `shadow_point_interaction.vs` (gated by `uUseViewProjection` so legacy ARB2
    keeps `ftransform()`), eliminating ~200-ULP float32 world-origin depth
    cancellation at `airdefense1`'s ~15,000-unit coordinates.
  - **Verification:** all 8/8 shadowed `game/airdefense1` poses (`r_shadows 1,
    r_useShadowMap 1, r_shadowMapPointLights 1, r_shadowMapCSM 1`) are
    modern-owned (`exec=1 composed=1 shadowReady=1 shadowOwner=1`, 2–8
    shadow-mapped lights/view) at `0.0013–0.1271` mean abs levels vs ARB2
    (`0.0065–0.2077` with `stream=1`, `0.000%` ARB2 noise; 4.4× fewer legacy
    draws `991 -> 225` at `pose_0`, `gpu=1–2 ms`, `submit=5–6 ms` vs ARB2
    `3–4 ms`); bit-64 rollback (`63`), `game/hub2` (`overlay-fog-blend`), and
    `mp/q4dm1` fail closed cleanly; 14/14 isolated (`production-fixed-shadowmap-display`
    byte-identical `mean=0.0, max=0`; `production-fixed-compose` asserts
    `stream=1`), 24/24 corridor batch controls (38/38 total), and 9/9 GL
    renderer self-tests pass ([fourth census](../modern-lit-frame-inventory.md#stock-views-step-6)).

  Next, in order: reducing CPU submit overhead on owned stock views (including
  clean-room hierarchical lazy uniform/state rollback and stage-split dirty
  versioning across view, light, model, material and stage scopes so consecutive
  draws sharing a scope skip redundant rollback and uniform re-binding), broader
  stock-map coverage (`hub2` fog-blend overlays, `q4dm1` baked-order decals),
  Forward+ multi-point-cube PBR receiver pool, and sealed ambient/deform/GUI
  stream consumers before any parity promotion.
- [ ] **REN-03 — P1, qualification and implementation: shadow production scope.**
  Qualify point/projected/CSM, stencil/map hybrids, moments, movers, near emitters,
  dynamic/cutout/custom receivers and constrained budgets through full scenes and
  continuous motion. Audit point static/live composition and mapped dynamic-image/
  non-explicit-texcoord alpha cases; retain stencil fallback when coverage cannot
  be reproduced. Translucent moments already exist on Vulkan. Prove cache freshness,
  bounded memory, no missing/doubled receivers and retained light on fallback.
  Progress, 6 November: `renderer_shadow_motion_qualification.py` tours eight
  stock outdoor poses while panning continuously, at the default budget, with
  cascades and with one update per view. OpenGL renders fresh maps throughout
  with no receiver, budget or stencil fallback and no unshadowed light; the
  constrained budget takes 994 budget fallbacks with every light still
  shadowed. Vulkan reports no fallback or dropped query and stays inside its
  slot capacity. See the [shadow tour](../renderer-validation-matrix.md#continuous-motion-shadow-tour-6-november-2026-ren-03).
  The dynamic-image/non-explicit-texcoord alpha audit found OpenGL drawing
  unreproducible cutouts as solid depth; it now takes Vulkan's sticky stencil
  fallback (no stock material reaches the case).
  The point static/live composition audit found no defect: point lights never
  compose (dynamic casters defeat the cube cache on both backends), projected
  lights compose static depth with live casters. (Point lights compose on both
  backends since 9 November 2026, under FPS-03.)
  Image-level receiver check after motion (`--cases receivers`): at every
  tour pose the frame from the motion-warmed cache matches a fresh render on
  both backends (worst 0.002% of bytes), with a shadows-off control proving the
  poses show shadows. See [receiver images](../renderer-validation-matrix.md#continuous-motion-shadow-tour-6-november-2026-ren-03).
  Moving doors (`door-sweep`) and perforated cutout casters
  (`caster-cycle-cutout-sweep`) now run with the camera and its flashlight
  panning through every change, and cached shadows match fresh renders on
  both backends; the caster cycles gained image checks. These fixtures had
  stopped exercising the flashlight once `g_dynamicLightShadows` followed
  machine spec; the runner now pins it. See
  [movers and cutouts](../renderer-validation-matrix.md#continuous-motion-shadow-tour-6-november-2026-ren-03).
  Translucent casters under motion now have a fixture:
  `caster-cycle-translucent(-sweep)` spawns stock forcefield-glass crates in
  the flashlight with moments on; OpenGL admits exactly those casters, Vulkan
  draws its moment pass, and cached images match fresh ones while the camera
  turns. The gameplay benchmark's `shadow-translucent-medlabs` candidate
  remains unusable (it falls back for shadow geometry before translucent
  moments, stationary too). See [movers, cutouts and translucents](../renderer-validation-matrix.md#continuous-motion-shadow-tour-6-november-2026-ren-03).
  Weapon lights, 17 November (#235, #236): muzzle flashes, classic flashes and
  the light segments of weapon, monster and vehicle effects now follow
  `g_dynamicLightShadows` (on from Quality up), and explosion effects with no
  light of their own get a classic flash. The firer's body and gun, a
  projectile's own model and whatever an explosion starts inside are kept out
  of those shadows. A storage2 probe shows them mapped on both backends and
  drawn by the stencil path on Balanced, with no self-occlusion. See
  [weapon-light shadows](../release-completion.md#weapon-fire-and-explosions-cast-shadows-235-236-17-november-2026).
  Character self-shadows, 17 November (#238): `r_shadowMapCharacterSelfShadow`
  (off by default) lets skinned models ignore noSelfShadow ownership under
  shadow-mapped lights; verified on both backends, stencil unchanged. See
  [character self-shadows](../release-completion.md#characters-can-shadow-themselves-238-17-november-2026).
  25 November (#237): the player's world gun now keeps the entity-level rule
  with the body, so the option no longer casts a lone gun shadow on props. See
  [gun shadow](../release-completion.md#your-guns-shadow-follows-your-bodys-25-november-2026).
  Remaining: physical-platform breadth; combat-crowd cost of weapon-light
  shadows on Quality (FPS-03). The DISPLAY page's IMAGE QUALITY tab has a
  Character Self-Shadows row (17 November).
  Outdoor sunlight, 19 November (#239): Quality and Ultra cascade sunlight and
  distant sources (spotlights keep one map; Maximum still cascades them), and
  the last cascade holds the light's whole map so shadows continue past the
  reach, chosen per pixel where the last fitted crop ends. On ten frozen Air
  Defense 1 poses the share of stencil's shadow kept rises from 27.7% (single
  map) to 96.4% on both backends. See
  [cascaded sunlight](../shadowmapping-outdoor-terrain.md#cascaded-sunlight-on-quality-and-ultra-19-november-2026-239).
  OpenGL keeps the whole-light slot's still scenery cached and draws only
  moving casters over it (296 caster draws a frame against 359 for the old
  four-cascade layout). Distant lights now size each receiver's normal offset
  by the texel at its depth (`r_shadowMapDistantNormalOffsetDepth`): 96.4% to
  97.0% with cascades, 27.6% to 29.0% with one map, and fewer falsely darkened
  pixels on both backends. See
  [depth-sized offset](../shadowmapping-outdoor-terrain.md#normal-offset-sized-at-each-receivers-depth-for-distant-lights-19-november-2026).
  Remaining: re-measure the FPS-02 Quality/Ultra budgets with cascades on, on
  a quiet reference machine.
  Off-centre lights against stencil, 23 November:
  `renderer_shadow_stencil_parity_scan.py` isolates each shadow-casting point
  light whose source lies outside its own box (388 authored) and captures it
  with stencil shadows, shadow maps and none. On six such lights of
  mcc_landing the two backends agree, and the audit's unconfirmed item is
  settled: maps do cast whole surfaces where stencil holds only geometry in
  the light's volume, but the measured effect is 0.41% of a view at most. A
  trial that withheld and clipped those casters was withdrawn: both caster
  passes draw a model surface whole, and a caster that is admitted but not
  drawn sends the light to its stencil fallback (unshadowed on Vulkan for one
  light). The scan found two larger differences that are not that: the map of
  `light_9083`, a prelit fill light whose source lies outside the level,
  shadows structures stencil leaves lit (up to 49% of a view; light-facing
  casters reproduce stencil), and `light_9081` leaves lit 10% of a view that
  stencil shadows. The `noDynamicShadows` rule now has its image (waste's
  `light_8501`). See
  [off-centre lights against stencil](../shadowmapping-audit-2026-11-09.md#off-centre-lights-against-stencil).
  The static world from the stencil volume, 23 November: both lights and the
  casters outside the volume are one finding. The dmap prelight volume, read
  from the retail `.proc`, holds exactly the world triangles that face away
  from the light, cut to it; a map drew each world surface whole, and under
  distant and parallel lights it stored the faces turned towards the light
  (the terrain over `light_9083`'s buried origin; a handedness verdict that
  measurement contradicts for the two synthesized projections). A light whose
  source lies outside its own box now casts the static world as one caster,
  the front caps of that volume, in both windings
  (`r_shadowMapPrelightCasters`, default 1, 0 as before): `light_9083`
  48.9% to 0.01% of a view shadowed where stencil lights, `light_9081` 10.4%
  to 0.22% lit where stencil shadows (the volume keeps a piece of a ceiling
  that lies in the light's boundary plane) and q4cmp13's parallel suns 30.9%
  to 0.7%, on both backends; q4ctf2's fill lights 14.3% to 1.4% on Vulkan.
  No light is sent to its stencil fallback. 296 of the 405 stock lights of that kind take it.
  The fixed `noSelfShadow` world-geometry rule has its image: a stock marine
  crate behind `noSelfShadow` world geometry under mcc_1's `corey_light_3557`
  is as dark under maps as under stencil on both backends. The scan tool
  rebuilds interactions for each picture and takes projectors, parallel and
  distant lights, exact views and spawned stock entities. See
  [what the stock volumes hold](../shadowmapping-audit-2026-11-09.md#what-the-stock-volumes-hold).
  The rest of the off-centre lights, 24 November: in the order of what they
  moved. The far shell's leak was the receiver bias: a map of faces turned
  away from the light holds no receiver that faces it, so the bias only lights
  receivers close behind a caster. Distant and parallel lights now keep
  `r_shadowMapDistantFarShellBias` (default 0) of it, applied once in the
  shared projected state. The 78 folded volumes give their caps (a triangle
  on three even vertexes); a perforated surface inside the light's box keeps
  its own caster and its holes, one reaching outside casts solid as stencil
  does. The synthesized projections' face verdict was wrong as measured
  (`light_9083` from whole surfaces: 48.9% to 0.01% when turned), and sealed
  hulls under those lights take the far shell too
  (`r_shadowMapDistantFarShell`, 0 as before). Worst views summed over twelve
  lights, map only / stencil only: OpenGL 9.4 / 29.0 to 10.1 / 5.4, Vulkan 9.3
  / 29.1 to 10.5 / 5.4; hub2's `light_6456` 0.7% / 13.1% to 0.1% / 0.4%, Air
  Defense 1's `light_170` 2.2% to 1.0% stencil only, convoy1's `light_7744`
  4.3% to 1.4%, q4cmp13's suns 0.7-0.8% to 0.1-0.2%. `outdoor_Main` has no
  prelight volume in the retail `.proc`, so the caster could not reach it: its
  worst view is the same with the setting at 0 and 1, and three repeats give
  0.61% / 1.00% as a cube; with the far shell, as a wide source, 0.15% / 2.0%
  to 0.4% / 0.9%. Gates on the final build: the five door and six caster-cycle
  scenarios, Air Defense 1's outdoor and the cascade-motion scenarios and the
  continuous-motion receiver case on both backends, storage2's projectors
  unchanged, the in-engine self-tests on both. See
  [the rest of the off-centre lights](../shadowmapping-audit-2026-11-09.md#the-rest-of-the-off-centre-lights).
  Off-centre and projected handedness closure, 9 December: resolved all three
  open stencil-parity items. (1) `network1` `light_6365`'s 8.1%–8.3% map-only
  darkening is `func_static_53455` (`textures/glass/patternglass4`), a
  translucent glass cylinder under `t_wirecap`: stencil tests glass against the
  lit opaque wall behind it, while shadow maps evaluate true 3D depth at the
  glass (`r_shadowMapTranslucentReceivers 0` drops map-only to 0.15% GL /
  0.18% VK). (2) `R_ShadowMapClipPlanesMirrorWinding` had the inverted sign
  (`determinant < 0.0`): `NormalVectors` is an unmirrored 180-degree rotation
  (`det < 0`, like standard cameras and point cube faces), whereas
  `R_SetLightProject` negates `up` (`det > 0`, mirrored on 407/413 stock SP
  spotlights). Fixed to `determinant > 0.0`, removed the `!mirrored` special
  case in `R_ShadowMapLightMirrorsCasterWinding`, and added perspective
  hardware near-clip `matrix[14] = -(LIGHT_CLIP_EPSILON * wNormalLen)` in
  `R_ShadowMapClipPlanesToGLMatrix` so casters bolted flush on a spotlight apex
  (`hub2` `light_7984` `pillar_02b`, `storage2` `spinnyLight_1` `t8_square_3`)
  clip cleanly on both GL and Vulkan (`hub2` `light_7984` 0.04%/0.02% GL,
  0.03%/0.00% VK; `storage2` `spinnyLight_1` 0.00%/0.01% GL, 0.01%/0.01% VK;
  `mcc_landing` `light_9083` prelight-off 0.07%/0.22% GL, 0.07%/0.21% VK;
  `airdefense1` all 7 distant lights `<= 0.34%` map-only on both backends;
  `rendererShadowProjectedDiagnosticSelfTest` + `r_vkValidation 1` clean).
  (3) Scanned all 30 stock SP off-centre/parallel lights without prelight
  volumes across 12 retail maps: 28/30 are `<= 0.72%` map-only, and the only
  two above 1% (`convoy1` `light_8992` 5.47%, `light_101` 1.28%) are a Z-pass
  stencil artifact (`r_useExternalShadows 1`) on `SG_STATIC` canyon world areas
  (Z-fail stencil `r_useExternalShadows 0` matches shadow maps at 0.27%/0.44% GL,
  0.25%/0.42% VK on `light_8992` and 0.55%/0.46% GL, 0.56%/0.45% VK on
  `light_101`). See
  [projected winding handedness, apex near-clip, and no-prelight scan](../shadowmapping-audit-2026-11-09.md#projected-winding-handedness-apex-near-clip-and-no-prelight-scan-9-december).
- [x] **REN-04 — P1, qualification: temporal AA and dynamic resolution.** Exercise
  existing rigid/skinned/weapon exact vectors and reactive surfaces through
  interpolation, disocclusion, pause, cuts, failed presents, capture, multiple
  views and retained UI. Test delayed/stale GPU timing and resolution recovery.
  Require stable quality, separate native UI, valid previous-frame identity and
  immediate current-frame/SMAA fallback. Per-eye VR temporal AA is VR-05's (closed).
  Progress, 6 November: both backends now count how every resolve ended and why
  history was rejected (`rendererTemporalPresentationStatus`, `reset`), and
  `renderer_temporal_qualification.py` exercises native, TAAU and dynamic
  resolution, scale recovery, stale timing, pause, capture, cuts, `vid_restart`,
  SMAA rollback, MSAA, `r_vkRenderThread 2`, withheld images, surface and
  device loss and the mirror fixture, requiring history before and after each
  event with complete ownership. It reproduced and fixed three Vulkan gaps:
  subviews inherited the parent's temporal preparation (mirrors, remote and
  refraction views were jittered and retired the main history every frame),
  withheld presents retried a 1 s acquire per command (~27 s per frame), and
  capture frames presented screen-space effects without depth. See
  [temporal qualification](../temporal-presentation.md#validation).
  Progress, 11 November (#216): the resolved image moved by the whole jitter
  step every frame on both backends, because history was reprojected through
  each frame's jittered projection. History now lives on the unjittered grid
  (aligned previous camera, recentered upscaling input, the unjittered portal
  sky sampled in place), posed surfaces that were not re-posed keep exact
  motion, and `renderer_temporal_stability.py` measures the picture at rest.
  See [stability qualification](../temporal-presentation.md#stability-qualification-11-november-2026-issue-216).
  Completed 23 November 2026 on Windows x64 OpenGL and Vulkan, with the two
  open findings closed. While temporal AA upscales, material textures are
  sampled log2( scale ) mips sharper (`r_temporalAALodBias`, default 1, in
  quarter-mip steps with hysteresis so dynamic resolution does not rebuild
  samplers every few frames; OpenGL ES has no such sampler state and declines).
  The settled history holds 5% more detail at 75% scale and 16-18% more at
  50% on both backends, inside the unchanged stability limits; the stability
  gate gained control cases and passes all 14 single-player runs.
  The softer Vulkan frames were NVIDIA's Vulkan driver: with identical sampler
  state, top mip and trilinear results, it loses detail once anisotropy
  passes 1, where OpenGL and Intel's Vulkan driver gain it. The Vulkan sampler
  cache now biases anisotropic samplers on that driver by the measured 0.15
  to 0.25 of a mip (`r_vkAnisotropicLodBias`, 0 off), and native-resolution
  detail reads 30.7 against OpenGL's 30.4 where it read 27.5 against 31.0.
  `image_lodbias` (the retail cvar) is restored as the user's control. See
  [texture detail](../temporal-presentation.md#texture-detail-while-upscaling-and-under-vulkan-23-november-2026).
  Human review of ghosting and disocclusion on the reference display and
  physical Linux/macOS/Android runs belong to platform qualification (PLAT),
  as for REN-08. Native UI separation stays covered natively; capture frames
  cannot show it. Not rerun for this change: the multiplayer stability case.
  Resolved 9 December 2026: the 10240 x 5760 tiled Vulkan `screenshot` partial-fill
  defect was caused by `VK_GuiExecutor_ReadPixels`'s `resumeAfterReadback` path
  failing to reset per-slot rings/pools between tiles (uniform ring overflow at
  tile 31 of 64); all 64 tiles now complete cleanly in both `post` and `direct`
  modes with zero validation errors (`docs/dev/vulkan-captures.md`).
- [ ] **REN-05 — P1, qualification: remaining PBR quality and portability.**
  Reproduce strict residual Intel SSAO and lavapipe scalar/texture differences and
  recorded cutout/normal diagnostic mismatches; fix or explicitly bound exceptions.
  Qualify authored mixed-material mods, skin substitutions on packed MD5R, physical
  Linux and Apple fallback. Preserve stock appearance. Box probes, probe capture,
  animated/MD5R PBR and indirect-only SSAO are implemented and need regression
  evidence rather than another implementation phase.
  Progress, 6 November: the SSAO laboratory controls had failed on every GPU
  since automatic half-resolution SSAO (they compared the full-resolution field
  pass with a half-resolution classic pass); they now pin full resolution and
  pass exactly on NVIDIA. The Intel residual (4 classic, 6 debug pixels) is
  reproduced, unaffected by precise arithmetic, and bounded to Intel Vulkan
  only. See [SSAO parity](../renderer-validation-matrix.md#ssao-parity-controls-6-november-2026-ren-05).
  A matched half-resolution control now compares forced half-resolution SSAO
  on classic-only frames with full resolution: OpenGL is exact (one
  resolution), and Vulkan stays within 2.1 (NVIDIA) and 2.9 (Intel) levels
  on average with no bias. See [half resolution](../renderer-validation-matrix.md#ssao-parity-controls-6-november-2026-ren-05).
  Skin substitutions on packed MD5R are qualified: laboratory skins swap the
  skinned specimen's PBR metal for a PBR dielectric or a classic material,
  and MD5R draws both exactly like CPU skinning on both backends, with PBR
  ownership kept or released as authored. See [skin substitutions](../renderer-validation-matrix.md#skin-substitutions-on-packed-md5r-6-november-2026-ren-05).
  A mixed-material model (one skinned mesh, PBR above and classic below) keeps
  each part's owner on both backends, on CPU skinning and packed MD5R; OpenGL
  declines such frames to its light loop, whose native owner still draws the
  PBR part. See [skin substitutions](../renderer-validation-matrix.md#skin-substitutions-on-packed-md5r-6-november-2026-ren-05).
  That was the position on 6 November; the 23 November entry below
  supersedes its remaining list.
  Progress, 21 November: SSAO's dither is gone. Both renderers draw the raw
  AO into an occlusion target (full or half resolution) with sixteen
  interleaved sample patterns and resolve it with a depth-plane-aware tent
  that cancels them; native PBR's field filters the same target, so its
  classic pixels still match a classic-only frame and it now follows
  `r_ssaoResolution`. See [filtered SSAO occlusion](../presentation-owners.md#filtered-ssao-occlusion-21-november-2026).
  Progress, 23 November: the lavapipe run was made on a scratch disk on E:.
  The one-byte difference does not occur at `d30280aa2` (three runs, 41/41
  each, scalar, packed and separate forms identical; llvmpipe OpenGL 40/40).
  Its cause is lavapipe's texel decode, `float(k) * float(1/255)`, one float
  step from the rounded quotient for two of the laboratory's bytes; with
  exactly rounded scalars the October pixel returns. The ambient parity tool
  now allows at most four one-byte pixels between those forms on lavapipe
  only, read from the run's own logs. See
  [lavapipe](../renderer-validation-matrix.md#lavapipe-material-layout-difference-23-november-2026-ren-05).
  The same run found the ten current SSAO controls failing on Mesa since the
  21 November change (`ssao-on` on llvmpipe and lavapipe, and OpenGL/Vulkan
  parity on `ssao-classic-half`); that is open.
  Authored content outside the laboratory: the showcase runner now spawns a
  skin swapping a PBR material for another and for a classic one, a skinned
  model carrying both (CPU skinning and packed MD5R), measures the cutout
  fence's coverage and the light passing it, and compares the two renderers.
  Both pass 67/67 on procedural stand-ins. It found that the showcase fence
  had never cast a shadow (`twoSided` implies `noShadows`, a stock rule the
  PBR guide now states) and that OpenGL's first PBR draw under a mapped
  projected light costs a two-minute, 9.3 GB cold shader compile on NVIDIA,
  which belongs to the shadow items. See
  [showcase proofs](../renderer-validation-matrix.md#authoring-cutout-decal-and-probe-proofs-23-november-2026-ren-05-ren-06).
  Progress, 9 December: closed both remaining non-platform engineering items in
  REN-05.
  First, `content/baseoq4/pak0/glprogs/shadow_interaction.fs` previously
  duplicated `SampleShadowCascade` and `SampleTranslucentShadowCascade` four
  times inside their cascade-selector helpers and five times inside
  `SampleShadow()`/`SampleTranslucentShadow()` (40 inlined cascade bodies and
  ~820 texture fetch sites in the GLSL 1.10 PBR variant), and kept classic
  shading compiled past `return;` under `OPENQ4_PBR`. Factoring
  `AtlasRectByIndex`, unifying the selector helpers and folding each shadow
  sampler into a single 1–2-pass loop plus `#else` exclusion eliminated the
  NVIDIA OpenGL cold-compile memory spike on the full 67/67 synthetic PBR
  showcase (`renderer_pbr_showcase.py --synthetic --resolution 512`, forced
  cold shader compile on RTX 4060 Laptop GPU): cold capture dropped from 64 s
  and 4.2 GB private memory to 36 s and 3.1 GB (matching the 3.1 GB warm
  launch, below Vulkan's 3.5 GB), overview-only cold capture dropped from 23 s /
  4.2 GB to 9 s / 2.9 GB, all 46 OpenGL showcase captures stayed byte-identical
  (`max_delta = 0`), and the `--reference` Vulkan parity gate passed 67/67. See
  [showcase proofs](../renderer-validation-matrix.md#authoring-cutout-decal-and-probe-proofs-23-november-2026-ren-05-ren-06).
  Second, reproduced and closed the Mesa (`llvmpipe` OpenGL and `lavapipe`
  Vulkan, WSL2 Ubuntu 24.04 Mesa 25.2.8) and Intel Iris Xe Vulkan AO regressions
  across all 30 SSAO, HBAO and GTAO controls. On current HEAD, `ssaoMultiply`
  already eliminates the 23 November directly lit PBR pixel (`directChanged = 0`
  on every driver and AO method). Every remaining classic and debug difference
  across Intel Vulkan (`ssao` 2c/9d, `hbao` 7c/43d, `gtao` 10c/68d), Mesa
  `llvmpipe` (`ssao` 7c/21d, `hbao` 13c/49d, `gtao` 12c/77d), and Mesa
  `lavapipe` (`ssao` 7c/21d, `hbao` 12c/49d, `gtao` 15c/76d) sits strictly inside
  the `cutout` station's AO neighbourhood (`x=[670..753], y=[531..643]`, 0 pixels
  outside `cutout` in the 1,024,000-pixel frame): with `r_pbrMaterials 0` its
  alpha-tested depth fill binds the classic `FMT_RGBA8` diffuse (`R_MipMap`
  truncates 50% mips 4–6 to alpha 127, hole), while with `r_pbrMaterials 1` it
  binds `FMT_SRGBA8` PBR albedo (`openq4SRGB::Downsample` rounds mips 4–6 to
  alpha 128, solid). `renderer_pbr_laboratory.py` now pins the Intel Vulkan and
  Mesa `llvmpipe`/`lavapipe` per-method bounds strictly inside `cutout`'s
  disjoint AO box (`[655..765]x[520..655]`), enforcing 0 pixels outside `cutout`
  and 0 `directChanged` on every driver, and 0 everywhere on NVIDIA.
  `renderer_pbr_native_gl_parity.py` now also includes `hbao-`/`gtao-` in
  `STATION_JUDGED_PREFIXES` and records the classic PBR-off `*-classic-half`
  baselines in `CLASSIC_REFERENCES` while still judging all `*-debug-classic-half`
  AO fields (`0.000`–`0.040` levels max error); both NVIDIA GL/Vulkan and Mesa
  `llvmpipe`/`lavapipe` pass 30/30 AO parity controls, and negative mutation
  tests confirm outside-cutout, direct-lit, overflow, and non-exempt GPU diffs
  all fail. See
  [Mesa and Intel AO closure](../renderer-validation-matrix.md#mesa-and-intel-ao-closure-9-december-2026-ren-05).
  Remaining: qualification on the real textures.com materials, which waits on
  the owner's downloads (the drop folder is empty); and physical Linux and Apple
  fallback, which belongs to platform qualification (PLAT).
- [ ] **REN-06 — P2, qualification: probes, baked data and advanced effects.**
  Qualify probe capture orientation, generated-grid provenance and whether existing
  baked grids need regeneration after capture fixes. Broaden authored probe/decal
  scenes and resource captures. Validate default-off froxel, SSR and SSGI leaves
  individually and together with exact master-off rollback and bounded work.
  Keep their screen-space approximation limits explicit; classic decal routing
  does not require an invented Vulkan clustered-decal port.
  Qualify actual probe-source admission: the Vulkan loader requires immutable,
  nondefault cubemaps within the current 256-face-size ceiling, with supported
  authored RGBA8/generated RGBA16F storage. Test incomplete sources, storage/upload
  generations, reload and atlas exhaustion. Measure the synchronous upload-flush/
  readback path on source-cache misses and set cold/reload latency and memory
  budgets. Decide explicit support or exclusion for compressed, authored-HDR and
  oversized inputs; an HDR generator does not establish a general HDR loader.
  Progress, 6 November: admission is decided - authored RGBA8/sRGB and
  generated RGBA16F supported; compressed, oversized and authored HDR excluded
  with cleared output - and `gfxInfo` reports source-read and prefilter time per
  miss. The 56-control probe suite passes; a miss costs 3-6 ms to read (21 ms
  after reload) but 0.49-0.58 s to prefilter on the CPU, against the new 4 ms
  per-frame budget (memory: the fixed 44.7 MB atlas plus one transient source).
  Parallel tiles (bit-identical, both backends) cut the prefilter to 84-93 ms.
  See [probe sources](../vulkan-probe-sources.md#cold-miss-cost-and-budget-6-november-2026-ren-06).
  `renderer_screen_space_effects_qualification.py` captures each leaf, all three
  and master-off at a frozen pose: every leaf changes the frame, master-off is
  byte-identical to the baseline on both backends, and the combination costs at
  most 1.4 ms. It found Vulkan screenshots presenting the leaves without depth,
  now fixed. See [leaf captures](../renderer-validation-matrix.md#frozen-same-process-leaf-and-rollback-captures-6-november-2026-ren-06).
  The prefilter is now off the frame (`r_pbrProbeAsyncPrefilter`, default on):
  both backends filter on a background job, Vulkan also defers its copy and
  decode, and finished RGBA16F tiles upload within 2 ms a frame while the set
  keeps its analytic fallback. Probe work in any gameplay frame now peaks at
  2.1 ms (Vulkan) and 3.3 ms (OpenGL), inside the 4 ms budget; probes appear
  0.15-0.37 s after they are needed, and screenshots wait for them. See
  [background prefilter](../vulkan-probe-sources.md#background-prefilter-6-november-2026-ren-06).
  Probe capture orientation is qualified: the `probes-baked` control bakes two
  probes in the game and requires GL's cube convention in the written -Y face
  and in the reflection, and passed on both backends on 6 November. Grid
  provenance is established: every bundled light grid is a cropped June
  bake (37 multiplayer grids match logged 2560x1334 bakes, the June 18 batch
  1280x720), reproduced by the unfixed build; the bake is now correct, so the
  grids do need regenerating. Keeping them was the owner's decision on
  5 October; re-baking (about 24 minutes a large map, replacing pak1 data)
  waits on that decision being reversed. See
  [release notes](../release-completion.md).
  Progress, 23 November: broader authored scenes. The showcase map now
  carries a box probe captured in the engine and two authored decals; a
  further launch places a probe and a PBR specimen in `game/airdefense1`.
  On both renderers the probe changes every station, survives an image
  reload exactly, follows a second capture (new source generation, counted
  in `gfxInfo`) and returns with a third; the stock scene's pixels away from
  the specimen do not change at all with probes on; and the two renderers'
  captured faces agree. See
  [probe sources](../vulkan-probe-sources.md#authored-scenes-beyond-the-laboratory-23-november-2026-ren-06),
  which also maps each admission case (incomplete sources, generations,
  reload, atlas exhaustion) to its control.
  SSR and SSGI now run on seven stock scenes (three `airdefense1` poses and
  the `medlabs`, `tram1`, `hangar1` and `building_b` starts): fourteen
  launches pass, master-off is byte-identical everywhere, and their
  screen-space limits are restated. The froxel leaf is REN-09's shadowed
  volumetric lighting now; the harness keeps it in the combination and the
  rollback and no longer judges its own effect. See
  [more stock scenes](../renderer-validation-matrix.md#more-stock-scenes-23-november-2026-ren-06).
  For the owner's re-bake decision, `game/airdefense2` was baked in scratch
  with the bundled options (6.7 minutes): at 24 fixed views the bundled grid
  adds 0.00 levels and the re-bake 0.58, lighting a third to two thirds of
  the frame in four of six areas. Nothing in `pak1` changed. See
  [re-bake evidence](../renderer-validation-matrix.md#light-grid-re-bake-evidence-23-november-2026-ren-06).
  Remaining: re-baking the bundled grids (owner decision); a quiet-machine
  measurement of the leaves' cost beyond the first scene (today's GPU times
  were taken on a shared machine); other GPUs and platforms and review of
  the leaves' appearance (PLAT).
- [ ] **REN-07 — P2, measured optimization: remove demonstrated CPU/GPU stalls.**
  The 28 October [preset audit](../ui/performance-presets.md#preset-and-detection-audit-28-october-2026)
  adds Enhanced between Balanced and Quality and replaces host-wide memory
  ranking with active-device, shared-memory, resolution and CPU-aware detection.
  The follow-up applies the same policy on first launch, preserves existing
  configs/launch overrides, caps Android conservatively and intersects platform
  hints with verified memory limits. The seven-level ladder is sufficient.
  Further review separates Apple GL 2.1's optional post-effect limit from classic
  material capability, keeps failed SDL RAM queries unknown, and prevents repair
  of an unset legacy classification from overwriting saved graphics settings.
  The drawable follow-up also bounds automatic scene scale on high-resolution
  UMA/mobile displays, disables unavailable post AA, and routes stock quality
  commands through the canonical profiles. See the same audit for policy and
  validation limits; manual quality levels remain unchanged.
  Preset/runtime checks are separate from the still-open frame-time gate.
  The [backend/device follow-up](../ui/performance-presets.md#rendering-backend-and-device-selection-28-october-2026)
  groups renderer and stable GPU selection with the presets, prefers compatible
  discrete hardware, and checks active-device detection after a menu restart.
  Windows NVIDIA/Intel and simulated cross-platform selection coverage do not
  close the physical Linux/macOS/Android or frame-time gates.
  As requested on 28 October, subsequent airdefense qualification uses Quality
  (one preset below Ultra), native 2560 x 1440 fullscreen and the Remastered HUD.
  Disable the preset's 144 FPS cap for measurement; retain the strict per-frame
  150 FPS floor and checkpoint-stall requirement. Ultra remains maximum quality;
  the maximum-quality measurements below are historical, not the current gate.
  Current airdefense work adds strict full-window pacing evidence, cached-depth
  particle sorting and retained HUD vertex/frame-query reductions. Maximum
  quality currently remains GPU-bound; no frame-rate gate is closed.
  Bounding Vulkan shadow clears to occupied fresh blocks saves roughly 2 ms
  in paired native fullscreen rotations, with pixel-identical frozen captures.
  Avoiding unused post-process depth transitions and redundant MSAA capture
  blits saves a further roughly 0.1–0.2 ms and 0.8–0.9 ms in paired probes;
  render-target/HDR checks pass. A stale backend-view pointer found by temporal
  restart testing is fixed, and temporal/probe-source restart checks pass.
  Fresh opaque shadow ownership depth reuse saves another 0.38 ms on average
  across five matched rotations; 100 atlas/tile resize cycles remain bounded.
  Sampling the exact PCSS ownership depth union then removes the copy, saving
  2.53 ms across five matched rotations. Four view pairs are RGB-identical;
  Vulkan validation and another 100 atlas/tile resize cycles pass. Individual
  frame spikes still exceed the target, so this does not close the strict gate.
  Default-cache GPU diagnostics now isolate map production at 6.715 ms mean
  versus 1.824 ms for remaining lighting; 1,024 nested timing samples pass Vulkan
  validation. Zero-light receiver sampling and save-scalar inlining showed no
  useful gain and were removed; retain their evidence rather than repeating them.
  Omitting unused shadow stencil attachments saves 1.220 ms across five matched
  rotations, with validation and 100 bounded atlas/point-size cycles plus restart
  passing. Native maximum-quality qualification reaches 52.55 FPS mean with a
  29.82 ms worst frame; the strict floor remains unmet. Point-cube depth copying
  was slower in every pair and is removed.
  Expanded GPU attribution measures 15.008 ms in the main view and 2.269 ms in
  portal-sky rendering; SMAA is only 0.243 ms. All 1,024 frame masks and nested
  intervals pass Vulkan validation. Precomputed SSAO spiral offsets showed no
  useful speed gain across five pairs and were removed. These diagnostics do
  not supersede the strict qualification or close the performance gate.
  Conservative portal-sky discard matches four frozen views exactly, but five
  paired rotations improve the mean by only 0.21%, below repeat variation, and
  worsen the largest spike. The prototype and optional extension were removed.
  The restored-build native qualification records 53.35 FPS mean, 26.40 ms p99
  and 32.79 ms maximum; workload gates pass and all performance gates still fail.
  Finer GPU attribution measures 4.400 ms in projected-map production versus
  0.914 ms in point cubes, with 1,024 validated nested intervals. A conservative
  local-caster bounded-clear experiment preserved frozen-view/control parity
  but was 0.204% slower across five pairs and is removed. Prioritize projected
  map generation without reducing the quality contract.
  Caster depth ordering and compatible indirect batches also fail five-pair
  whole-frame comparisons (0.034% and 0.100% slower); both are removed.
  Optional pipeline counters now measure 143.5 million fragment invocations
  per frame in fresh projected maps. Stationary per-cascade captures locate
  most of that work in LOCAL cascades of perspective light 0; counter-enabled
  and disabled video-restart tests pass. An opaque-only shader specialization
  is 0.606% slower over three pairs and worsens p99/max in each pair, so it is
  removed. The counters remain default-off; no performance gate is closed.
  Receiver-bound diagnostics cover 100% of every cascade in all 76 samples,
  so they do not justify a simple receiver-driven rectangular crop.
  A fixed 32-call SSAO sequence also regresses the five-pair mean by 0.591%
  and is removed. No quality setting is reduced by these investigations.
  Read-only hardware sampling confirms sustained 100% GPU utilization at
  2550 MHz with no active clock-event flags in 55 busy samples; the repeated
  1,024-frame GPU profile is 18.378 ms. Investigate larger GPU-work reductions;
  these results do not support a device-setting change or close any gate.
  Checkpoint work now buffers the live snapshot, defers GL/Vulkan thumbnail
  readback, batches scalar/dictionary writes and writes bounded payloads and
  descriptions through the existing job/durable-file
  service. Reusing the joined worker's verified CRC reduces completion validation to
  about 0.2 ms. A save-only compiled-script checksum cache removes roughly 3 ms
  of repeated hashing; fresh-reference and compile/reload invalidation probes pass.
  Preview persistence/readback now also runs on a bounded worker, reducing its
  main-thread completion phase to about 0.3 ms; lifecycle, blocked-preview and
  native persistence-failure checks pass.
  Optional dictionary profiling now attributes 2.82–2.99 ms of warm snapshots
  to about 3.94 MB of dictionary data. Both production writers preserve byte
  parity with profiling enabled/disabled; Vulkan load/quit/reopen, corruption
  rejection and failed-payload preservation pass. Two scanning-based cache
  prototypes regressed and were removed. Immediate mutation-observer population
  also regressed first saves, so population now runs in bounded later game frames.
  Deferred reuse is enabled after 4,774 live byte comparisons, ten fresh-session
  saves without a measured cold penalty, and normal/reversed warm pairs showing
  a 15.42% mean reduction (13.56→11.47 ms). The largest observed population batch
  is 0.566 ms. Native mutation/lifetime/deadline/byte bounds and SP/MP wire tests,
  plus default-path lifecycle/corruption/failed-preview checks, pass. Checkpoint
  windows still exceed the target; worst-frame and stall-removal gates stay open.
  Moving the final snapshot copy to a worker cuts handoff means from 1.94 to
  0.19 ms, but normal/reversed pairs regress total work and window p99; that
  experiment remains disabled. Native ownership/rejection/storage-failure and
  live load/quit/corruption/fallback checks pass. Transaction setup/commit and
  live-state serialization remain targets; a commit outlier reaches 19.6 ms.
  Legacy GUI attribution finds 43 duplicate writes per snapshot. A bounded
  per-save cache passes 430 GL/VK fresh-byte comparisons and SP/MP wire/failure tests,
  reducing combined normal/reversed mean serialization 13.66→9.92 ms. Total
  checkpoint work and window p99 regress, so it remains disabled. Commit detail
  separates 1.31–4.96 ms in file operations from 0.34–0.45 ms in notification;
  experimental background publication now preserves payload-last commit and
  interrupted rollback. Native fault/recovery/lifetime tests, live rename-denial
  rollback/reload and GL disabled-job fallback pass. Ten normal/reversed samples
  per mode regress total work despite cheaper commits. A further balanced
  20-save run reduces total work 29.11→23.57 ms with nearly equal serialization,
  but window p99 medians regress; the switch remains disabled pending a
  consistent whole-frame gain. Combining publication with GUI reuse also fails:
  mean window p99 rises 29.22→34.73 ms despite lower total CPU work. A 32.69 ms
  setup outlier motivates finer preparation timing. Neither experiment closes
  the stall-removal gate. Fine timing identifies 1.85–4.30 ms of recovery work
  with developer/unbuffered logging, versus 0.08–0.17 ms with developer messages
  disabled. This is observer-cost evidence, not a product optimization; compare
  buffered-logging gameplay separately before promotion. That comparison still
  regresses mean p99 and the largest window, so both experiments remain off.
  Duplicate explicit-read developer traces are removed under the existing
  fs_debug policy: recovery now takes 0.09–0.21 ms in developer launches, with
  lifecycle/corruption/blocked-preview checks passing. Checkpoint windows still
  peak at 40.64/27.19/34.97 ms; this removes logging cost, not the entire stall.
  A retained Motion-validation candidate did not exercise the serialized GUI
  path and was removed; its apparent timing gain is explicitly invalidated.
  The latest staged default remains below the strict target at 53.68 FPS mean,
  27.65 ms p99 and 80.06 ms maximum, with native fullscreen/max-quality checks
  passing (`qualification-checkpoint-commit-vk`). The outlier remains in the
  result without an established cause; this rotation contains no saves.
  Damaged saves still fail independent load-time integrity checks;
  reload, immediate load/quit and failed-overwrite checks pass. Snapshot CPU
  time and first-use rendering still cause measurable hitches;
  keep the user's stall-removal gate open. See the
  [checkpoint measurements](../ui/runtime-performance.md#checkpoint-save-stalls-27-october-2026).
  The 3 November [frame attribution](../ui/runtime-performance.md#quality-frame-attribution-and-effect-culling-3-november-2026)
  finds the Quality rotation CPU-bound on its main thread (see HF-07). Exact
  effect-culling and HUD changes remove about 4% of that work. Per-frame ring
  copies of static geometry (3.6%), fallback shadow volumes for prelit lights
  (2.6%) and exact presentation-pose bounds (2.4%) remain measured candidates.
  Audit hot copy-helper GL state queries, cluster allocation/binning, per-frame
  pose work, shadow invalidation, render-target generations and upload lifetimes.
  Reuse existing job/measurement infrastructure. Shadow uniform caching already
  exists. Require at least five matched performance runs, unchanged quality/order,
  no p99 regression beyond the predeclared measurement tolerance in GOV-03 and
  bounded resources through at least 100 resize/scale cycles.
  - **Render thread: ownership and stages (3 November).** HF-07's attribution
    found one thread running the game tic (19% of it), the front end (36%) and
    Vulkan recording, submit and present (26%) in turn. The boundary for a
    render thread is `RB_ExecuteBackEndCommands`. Everything it reads must
    either belong to the frame it was handed or stay frozen until that frame
    completes.
    - **Ownership.** The main thread owns the game, the render world (entity,
      light and effect defs, decals, overlays), the front end, and the image
      and decl managers. `EndFrame` hands frame N to the render thread. Until N
      completes, the render thread owns:
      - frame N's command chain, frame memory and vertex-cache temps;
      - the Vulkan queue, command pool, upload batch, swapchain and deferred
        destroys;
      - backend-only state: executor rings and memos, the shadow atlas and its
        caches, the classic domains and the metrics accumulators.

      `R_RenderThread_Sync` runs on the main thread. It waits for the frame and
      then completes it: render-texture deletes, metrics, `R_ToggleSmpFrame`
      (frame memory and the deferred tri, light, entity and effect-model frees),
      `vertexCache.EndFrame`, and finally the queued render-world changes. The
      render thread never waits on the main thread. Its prints and warnings
      queue for the main thread, and `common->Error` unwinds only the render
      thread; the sync re-raises it on the main thread.
    - **Stage 1, prototyped: `r_vkRenderThread 1` (default 0, Vulkan only).**
      The next `BeginFrame` syncs, so only events, console commands, sound and
      the game tic overlap the backend. Frame memory, the command chain, scene
      packets, temporal state and vertex-cache temps keep one owner at a time,
      so nothing needs double buffering. While a frame is in flight:
      - Updates and frees of existing entity and light defs, and decals and
        overlays on them, queue and apply in call order at the sync.
        `GetRenderEntity` and `GetRenderLight` return the queued copy.
        `ModelTrace`, `GuiTrace` and `Trace` sync first when they would see a
        queued change.
      - Effect snapshots defer their delete to the sync.
      - Every other main-thread entry that touches backend-owned state syncs
        first: frame memory, the vertex cache, dynamic-model rebuilds, image
        creation, upload and purge, the upload batch and deferred destroys,
        render textures, readbacks, screenshots and save previews,
        special-effect changes, material cinematics, `vid_restart` and screen
        parameters, and world load and free.
      - Window-service polling and presentation recovery moved out of
        `GLimp_SwapBuffers` to the main thread, at hand-off and completion:
        they call SDL, set cvars and queue `vid_restart`.
      - Captures, tiled screenshots, loading screens, the Alpha Labs overlay
        (it walks the live lightDefs) and checked image reloads still run the
        backend inline.

      `renderThreadStats` counts threaded and inline frames, the main thread's
      waits, and every early sync by reason.
    - **Stage 1 lifetime repairs, 3 November.** A completed worker keeps the
      frame pending until the main thread collects it; clearing ownership on
      the worker could skip retirement and its errors entirely. Queued world
      operations now keep call order even when the backend completes between
      two updates. The previous-frame timing read precedes handoff, avoiding a
      race with the worker's counters. Debug-line, polygon and text mutations
      synchronize; empty-list expiry does not serialize ordinary game tics.
      Swapchain and lost-surface recovery queue from the worker and run on the
      main thread after retirement, including window-extent queries and surface
      creation. Native tests execute the actual handoff and recovery functions
      against controlled workers/drivers. `renderThreadStats` drains the frame
      before reporting/resetting, reports `completed`, and counts waits only
      when the backend was still busy. The prototype remains opt-in; physical
      Wayland/macOS testing and stage-2 performance remain unqualified.
    - **Remaining stage 1 limits.** Lazy image loads on first bind run on the
      render thread and invalidate the consumed-policy observation epoch, which costs cache
      receipts, not correctness.
    - **Stage 1 evidence (3 November, native 2560 x 1440 fullscreen Quality
      `game/airdefense1` rotations on a shared machine).**
      - **Stability.** Six launches ran more than 20,000 threaded frames,
        including a console `screenshot` (run inline) and a `vid_restart` with
        the thread live. The logs show no warnings or errors, and no early sync:
        during play only the `BeginFrame` wait fired.
      - **Quietest launch** (five in-launch pairs, renderer metrics on). The
        threaded median frame was 8.69 ms against 9.21 ms inline, better in four
        of five pairs. The mean was 9.00 ms against 9.27 ms. p95 rose from 13.5
        to 14.9 ms and p99 from 18.9 to 19.5 ms.
      - **Loaded launch** (five pairs, after discarding a load spike). The
        threaded mean was 12.85 ms against 13.23 ms, again better in four of
        five pairs, but p95 rose from 19.7 to 21.3 ms. On non-tic frames the
        threaded path was slower: 11.7 ms against 10.1 ms.
      - **GPU-bound under peer load.** Peer clients on the same GPU kept GPU
        time near 12.1 ms per frame in both modes, and the inline backend
        already waited 2.0 ms per frame on the frame fence (17 µs on 3
        November). The threaded backend's fence wait grew to 2.8 ms.
      - **Stack samples** (`tools/debug/cpu_sampler.py`). Inline, the main
        thread used 0.80 CPU-seconds per second, and the backend accounted for
        46% of its samples, 21% of them driver waits. Threaded, the main thread
        used 0.52 CPU-s/s and waited in `R_RenderThread_Sync` for 35% of its
        samples. The render thread used 0.25 CPU-s/s, spent 38% of its samples
        in driver waits and 27% idle.

      Verdict: stage 1 is a working opt-in prototype, but it cannot meet the
      floor. Only the tic overlaps the backend, the next front end still waits
      for it every frame, and the tic's render-world updates now apply serially
      at the sync. The tails did not improve; wake-up latency and the moved
      updates are candidates, not yet shown. Repeat the pairs on a quiet machine
      or the reference desktop before relying on the median gain. Stage 2 is the
      lever for the floor. `r_vkRenderThread` stays 0.
    - **Stage 2 prototype implemented, 4 November: `r_vkRenderThread 2`.**
      The next front end builds while Vulkan records/presents the previous
      frame. A single consumer remains in flight; the normal join moves to the
      next `EndFrame`, after GUI/VR command assembly. Default remains **0**.
      This implements overlap, not the HF-07 every-frame Quality budget.
      The 3 November ownership audit is addressed as follows:
      1. **Frame memory and commands.** Two arenas retain separate command
         chains. A thread-local submitted-frame selector keeps defensive backend
         allocations out of the producer arena. Large/aligned allocations are
         checked; deferred ambient/interaction triangles retire in a combined
         reference-count prepass, including shutdown.
      2. **Vertex cache.** Two temp-header and deferred-free lists follow the
         frame slots. Geometry caches and complete CPU skinning fallback are
         prepared before submission. Defensive backend allocations use only
         the submitted arena, without touching producer cache lists.
      3. **Dynamic models.** Submitted geometry, cache headers and CPU bytes,
         palettes, MD5R transforms and previous positions are copied. The
         initial implementation also copies static streams; reducing that cost
         needs measured, explicitly retained immutable storage.
      4. **Render world.** Submitted entity/light definitions are snapshots.
         Main-thread updates apply immediately in mode 2; mode 1 keeps ordered
         queued updates. Sticky shadow failures return through checked light
         receipts at retirement. World/model teardown still joins first.
      5. **Frame identity.** Special-effect commands, primary view, screenshot
         state and Vulkan display configuration belong to the submitted frame.
         Backend history, query ages, shadow caches and deformation hashes use
         that frame/view. A mode transition with an unsnapshotted queued view
         runs inline.
      6. **Scene packets.** Two packet frames and per-thread lookup/history
         tables prevent next-frame clearing from changing submitted packets.
         Front-end history seals at handoff, once per frame.
      7. **Temporal presentation.** Frame state and reset receipts are per-slot.
         Backend invalidations return to main-thread history at retirement.
      8. **Caches and counters.** Native material-family/diagnostic caches and
         skinning statistics are synchronized; metrics retain separate frame
         accumulators and actual worker-finish timestamps. Shadow readiness is
         published atomically. Renderer CVar changes join before mutation via
         renderer API 31; unchanged assignments do not wait.
      9. **Resources.** Submitted materials' static images/programs and usable
         light-grid areas prepare at handoff. Name-only image lookups lock the
         registry; sampler mutation, material reload/teardown and device changes
         retain barriers.
         Backend scratch targets and cinematic work retain exclusive access
         through those barriers; their first-use cost is still a profiling
         target. Captures, loading, checked image policy, locked surfaces and
         the Alpha Labs live-light path retain synchronous ownership.
      10. **Errors.** Recoverable/fatal worker failures retire exactly once on
          the main thread before the original severity is raised.

      `rendererFrameOwnershipSelfTest` mutates source streams/definitions and
      checks submitted copies, aliases and poisoned non-finalized records.
      Native tests exercise concurrent arenas, cache-slot retirement, shared
      triangle retirement, two negative controls and 1,011 worker handoffs.
      `renderThreadStats` reports both front ends started while busy and front
      ends completed before the backend. Windowed SP and MP host/client runs
      show both forms of overlap; OpenGL remains an inline control. See
      [ownership and validation evidence](../presentation-owners.md#full-front-end-overlap-4-november-2026).

      **Snapshot-cost iteration, 4 November.** The in-launch comparison runner
      exercises modes 0/1/2 in balanced order at windowed 1280 x 720 Quality,
      with uncapped presentation and VSync off. It retains per-window timing,
      optional snapshot accounting, runtime identities and peer-load evidence.
      Initial measurements identified about 13 MB of copying per mode-2 frame.
      Exact source ranges now share an owned copy within one view. All geometry
      preparation precedes copying, and a bounded arena-backed lookup avoids
      per-stream heap nodes. Later views still take new copies; borrowed game
      data and cross-view caching remain prohibited without a lifetime contract.
      Native tests cover aliasing, distinct ranges, preparation order, table
      growth/capacity fallback and later-view isolation. The final nine-window
      comparison passes and avoids 34.54% of requested snapshot copy bytes
      (4.64 MB/frame reused, 8.79 MB/frame copied). All host samples contained
      competing games/build tools; elapsed snapshot time was 3.98 ms/frame
      versus 3.49 ms before reuse, so no timing gain is established. All 15
      focused tests pass. See
      [comparison evidence](../presentation-owners.md#mode-comparisons-and-snapshot-reuse-4-november-2026).

      **Retained index streams, 4 November.** Mode 2 now retains immutable,
      owned index/silhouette-index and index-cache payloads across views and
      frames. Each acquisition compares the complete source range; address
      reuse or content/length changes create a new immutable version. Submitted
      frame leases survive replacement/eviction and release at retirement.
      The cache bounds payloads at 64 MiB and entries at 32,768; oversized
      ranges use ordinary snapshots. `r_vkSnapshotRetain 0` selects the earlier
      copy path for comparisons. Vertex/skinning streams still copy per view.
      Native tests cover replacement, lifetime, eviction and stale reuse.
      Same-binary mode comparisons pass all nine windows per run: copied bytes
      fall from 8.53 to 7.57 MB/frame (11.32%); elapsed snapshot time rises from
      2.90 to 5.23 ms amid competing workloads, so no timing gain is claimed.
      See [retention evidence](../presentation-owners.md#retained-index-streams-4-november-2026).

      **Retained vertex streams, overlap repair and qualification,
      23 November.** Mode 2 now also retains the vertex-class streams of
      static geometry (world areas and static models drawn through their own
      triangle records): vertices, CPU vertex-cache bytes, shadow vertices and
      the per-vertex and per-face tables. Posed, deformed, frame-allocated and
      GPU-skinned geometry keeps its per-view copies. The classification only
      selects candidates: every acquisition compares the complete range, a
      range rewritten in place is refused for a doubling run of acquisitions,
      leases survive replacement and eviction and release at retirement, and
      the cache holds at most 128 MiB and 32,768 entries. `r_vkSnapshotRetain`
      is now 0, 1 (index streams) or 2 (both, the default); cached versions are
      dropped when the vertex caches are purged or a world is freed. Native
      tests cover replacement, lifetime, eviction, refusal and stale reuse with
      four new negative controls. Same-binary comparisons: copied bytes fall
      from 6.86 to 2.65 MB/frame (61.4%). Elapsed snapshot time does not fall
      (4.90 and 6.18 ms/frame on a shared machine): a stack sample attributes
      the largest share of it, about 40%, to the validating comparison, so no
      CPU gain is claimed.

      Qualifying the modes found that modes 1 and 2 had not overlapped at all
      since 6 November: the engine clears the VR frame on every frame, and
      that call joined the render thread unconditionally. The join is removed
      for an already clear frame and pinned by the contract test. With the
      overlap restored, on Windows x64 Vulkan with a hidden window and
      validation layers on:
      - **Parity.** Frozen Quality captures (HUD hidden, temporal AA on) are
        bit-identical between modes 0, 1 and 2 on four single-player views
        (`airdefense1` twice, `hub2`, `medlabs`), as is the worker-drawn scene
        readback. A multiplayer listen server cannot be frozen and stays
        within the mode 0 frame-to-frame floor. Every measured window ran
        entirely on the render thread with no early join; mode 2 started 24
        to 149 of 150 front ends while the backend was still busy.
      - **Bounds.** 100 window-resize and scene-scale cycles and a full
        `vid_restart` per mode, with mode 0 as the control: private bytes grew
        1.0% (mode 1) and 1.4% (mode 2) between the second and the last
        20-cycle period, both below the control's 1.7%; handles and Vulkan
        allocations stayed flat; the retained caches stayed under 6 MiB; no
        validation message. A first run failed and is kept: dead entries
        filled the vertex cache across restarts, which the purge-time drop
        fixes.
      - **Timing, shared machine (95% host CPU, five to six competing
        clients).** Mode 1 beat mode 0 in all six paired windows (median of
        window means 8.3 to 8.6 ms against 10.6 to 10.9 ms). Mode 2 was slower
        in all six (11.6 to 13.0 ms), its snapshot costing 4.6 to 7.5 ms a
        frame. Neither is budget evidence; `r_vkRenderThread` stays 0 and the
        Quality floor is not claimed.

      Snapshot cost beyond copying, same day. Every retained stream is still
      compared in full; the cut is in work the snapshot did not need:
      - Silhouette, face-plane, dominant-triangle, shadow-vertex and
        mirror/duplicate tables are not frozen. Only the front end and three
        null-checked debug views read them, and a snapshot taken while one of
        those views is on keeps them (about 2.0 MB a frame).
      - Frame-temporary index streams take the per-view copy instead of
        thrashing the retained index cache, which now holds under 1,000
        entries instead of sitting at its 32,768 cap. Index ranges also join
        the per-view lookup.
      - A frame holds one lease per retained version, not one per
        acquisition, and the four per-view hash containers are replaced by
        reused open-addressing tables.
      - `rendererFrameSnapshotStats` reports `threadWork`, work on the
        snapshotting thread that excludes preemption.

      A same-binary A/B (only the Vulkan DLL differs, nine mode 2 windows
      each, interleaved) cut thread work from a median 17.0 M to 9.2 M cycles
      per frame (-46%), and elapsed snapshot time from 7.7 to 4.0 ms. Parity
      is unchanged (bit-identical HUD-hidden captures on the four
      single-player views), and the 100-cycle bounds check passes, with the
      retained caches under 6 MiB. On the shared host (79-99% CPU), the candidate's
      mode 2 windows fell below the same run's mode 0 in six of nine; the
      baseline's never did. That is not budget evidence.

      See [vertex retention](../presentation-owners.md#retained-vertex-streams-23-november-2026),
      [qualification evidence](../presentation-owners.md#overlap-repair-and-mode-qualification-23-november-2026)
      and [snapshot cost](../presentation-owners.md#snapshot-cost-beyond-copying-23-november-2026).

      **9 December 2026 (`vk_RenderThread` `glConfig` handoff repair, `verts -> ambientCache`
      deduplication & Mode 2 `VK_StaticGeo` residency).**
      - Fixed a silent regression introduced on 2 December (`2af852fcf`) that had
        removed `rt_config = glConfig;` / `glConfig = rt_config;` from
        `src/renderer/Vulkan/vk_RenderThread.cpp`: because `glConfig` is
        `thread_local` under `OPENQ4_RENDERER_VK_MODULE`, the worker thread saw
        `glConfig.isInitialized == false` and returned from
        `RB_ExecuteBackEndCommands` with `0` Vulkan frames submitted in modes 1
        and 2. Restored the mutex-synchronized `rt_config` handoff and tightened
        `tools/tests/renderer_render_thread_runtime.py` so `glconfig_t` starts
        uninitialized (`width=0, isInitialized=false`) and asserts worker
        propagation plus main-thread overlap isolation.
      - Closed the double-validation item in `src/renderer/FrameSnapshot.cpp`:
        `viewSnapshot_t::Geometry()` now freezes `copy->ambientCache` first and,
        after an exhaustive audit of all Vulkan and shared-domain `tri->verts`
        readers (`ClassicDeformDomain`, `ScenePackets`, `vk_GuiExecutor`,
        `vk_RayTracing`, `vk_ShadowMap`, `vk_DebugTools`, `tr_rendertools`),
        aliases `copy->verts` directly to `copy->ambientCache->virtMem` whenever
        `!frontEndStreams && !gpuSkinningDeferred && !R_TriHasPrimBatchMesh` and
        the frozen cache covers `numVerts * sizeof(idDrawVert)` (recording
        `aliasedVertexBytes` in `rendererFrameSnapshotStats`, remembering
        `source->verts` in `streamCopies`, and verifying `retainedStreams.Size() == 1`
        in `rendererFrameOwnershipSelfTest`).
      - Restored `r_vkStaticGeometry` resident vertex/shadow-volume lookup in
        mode 2 (`VertexCache.h/.cpp`, `FrameSnapshotRetain.h`, `FrameSnapshot.cpp`,
        `vk_GuiExecutor.cpp`): never-rewritten (`nextRefusals == 1`) static
        `TAG_USED` snapshots carry their opaque original header pointer in
        `vertCache_t::snapshotSource` (never dereferenced by the worker, always
        `NULL` on dynamic or rewritten ranges). Verified natively in
        `tools/tests/renderer_vulkan_static_geometry.py` and live under
        `r_vkStaticGeometry 2` (`1,704` Mode 2 resident draws / `17.9 MB`,
        `0` mismatches, `0` Vulkan validation errors).
      - **Quiet apples-to-apples comparison** (1280×720 Quality `airdefense1`
        sweep, `peer_activity=False`, real Vulkan rendering in all 3 modes;
        [performance report section 42](../performance-report.md#42-render-thread-glconfig-repair-snapshot-vertex-deduplication-and-hf-07-1440p-floor-ren-07--hf-07-9-december-2026)):
        mode 2 flipped from `2.670 ms` (+17.3% over mode 0) to `2.257 ms`
        (-10.5% below mode 0 `2.521 ms`; mode 1 `2.144 ms`), cutting copied
        bytes `-45.0%` (`2.456 -> 1.352 MB/f`), retained static vertex bytes
        `-46.9%` (`2.886 -> 1.534 MB/f`), resident snapshot cache `-35.7%`
        (`5.315 -> 3.418 MB`, `vertexEntries 378 -> 201`), snapshot CPU time
        `-27.5%` (`1,004 -> 728 us/f`, `2.879 M -> 2.084 M cycles/f`), and
        mode 2 ring vertex traffic `-61.1%` (`191.4 -> 74.5 MB` over 60 frames).
      - **Parity (`r_vkValidation 1`, 4 maps):** bit-identical SHA-256 captures
        and readbacks across modes 0, 1, and 2 on `sp_airdefense1` (arena &
        skyline), `sp_hub2`, and `sp_medlabs` (`maxDiff = 0`), inside mode 0's
        floor on `mp_q4dm1`, `4/4` ownership self-tests per map, `0` validation
        errors.

      **Still open:** quiet five-run promotion evidence for modes 1/2 (mode 0
      already passes HF-07's 2560×1440 Quality floor 4/4 at `5.85–6.55 ms` p99,
      mode 1 passes at `6.65 ms`, mode 2 reads `7.15 ms`); physical
      display/input qualification and Wayland/macOS runtime coverage. Do not
      promote `r_vkRenderThread` default from 0 without operator sign-off.
- [x] **REN-08 — P1, qualification and targeted implementation: complete post-
  processing combinations.** Qualify motion blur independently of TAA: it has its
  own history, limited rigid-opaque object vectors and subview/time-gap resets;
  existing gameplay benchmarks disable it. Cover skinned/weapon motion, mirrors/
  portals/remote views, frame caps, pause/slow frames and TAA/HDR/bloom/SSAO/scaling
  combinations on GL/Vulkan. Require no unrelated-subview history flicker, coherent
  effect strength and accurate requested/effective settings. Fix reproduced gaps
  or publish precise supported combinations, including Apple GL 2.1 offscreen/MSAA
  restrictions and Vulkan's effective 8x MSAA ceiling. Preserve unchanged gameplay.
  Completed 6 November 2026 on Windows x64 OpenGL and Vulkan. Fixed: temporal AA
  jitter read as a projection change, so motion blur never drew with TAA;
  rigid-only vectors smeared the view weapon and ignored skinning; blur length
  shrank with frame rate (now `r_motionBlurShutterMsec`, 0 restores it); equal
  presentation times, screenshots and dynamic-resolution scale steps reset the
  history; authored cuts did not. Both backends share `MotionBlurCore.h` (native
  test) and report `rendererMotionBlurStatus`. `renderer_motion_blur_qualification.py`
  passes all 41 cases and the coherence, rollback and weapon checks; supported
  combinations, Apple GL 2.1 and the Vulkan 8x ceiling are published in the
  [player guide](../../user/display-settings.md#motion-blur). Evidence:
  [motion blur qualification](../temporal-presentation.md#motion-blur-qualification-6-november-2026).
  Physical Linux/macOS/Android runs and appearance review remain with platform
  qualification (PLAT).
- [ ] **REN-09 — P2, implementation: shadowed volumetric lighting.** The REN-06
  froxel leaf is an unshadowed screen-space depth fog. Replace it with a
  view-frustum froxel volume that injects scattering from interaction lights,
  honours each light's falloff and projection images and samples the REN-03
  shadow maps (point, projected and the cascaded sunlight), so beams and shafts
  stop at their casters. Lights drawn with stencil shadows have no map to
  sample: decide per light whether they scatter unshadowed or not at all, and
  report the choice. Derive the medium from stock data and global settings:
  stock fog and blend lights keep their classic look, and no material, decl or
  map edits are required. Integrate front to back, reproject the volume with the
  TAA jitter and history resets, and composite before translucents so glass,
  particles and BSE effects sit correctly in the medium. Cover OpenGL and
  Vulkan, MSAA, dynamic resolution, mirrors and remote views, VR stereo, and the
  GLES/Apple GL 2.1 limits (decline cleanly where unsupported). Acceptance: a
  stock corridor, an outdoor sunlit map and a moving flashlight show shadowed
  shafts that follow their casters without temporal smear or light leaking;
  byte-identical rollback with the leaf off; requested and effective state
  reported; per-tier cost measured against the FPS-01 budgets before any preset
  enables it.
  Progress, 21 November 2026: implemented on both backends as per-light ray
  marching rather than a 3D froxel grid, because OpenGL keeps only the current
  light's shadow state (the march runs right after each light's GLOBAL receiver
  pass) and Vulkan's maps are resident only until the next view: each admitted
  light stage marches the view, jittered, through its world-space falloff and
  projection images and its own shadow map (point cube; projected atlas tile;
  cascaded sunlight, with the PCSS GLOBAL/LOCAL block pair on Vulkan) into a
  half-resolution RGBA16F scattering target, then a depth-aware 3x3 filter
  upsamples it and composites scene x transmittance + scattering before fog,
  blend lights and translucent surfaces. Fog, blend and ambient lights never
  scatter; stencil-shadowed lights add nothing unless
  `r_volumetricStencilLights 1`, and a shadow-casting light with neither a map
  nor volumes is skipped rather than leak. Sun-class lights (parallel, global,
  distant point) take `r_volumetricSunIntensity`. Temporal handling is the TAA
  history: the march offset turns per frame under a jittered view, and a
  volumetric setting change resets the history. `rendererVolumetricStatus` (and
  `gfxInfo`) reports requested and effective state per backend with each
  light's outcome; GLSL 1.20/Apple GL 2.1, the shared interaction stream, the
  HDR laboratory scene and GLES decline. `renderer_volumetric_lighting.py`
  (opt-in, hardware-bound) passes on GL and Vulkan for Air Defense 1 outdoors (5
  shadow-mapped lights), its swinging-light corridor (23 or 24, moving, so
  effect and status only) and Process 1 (8), with the Quality shadow
  configuration: frozen baselines identical, leaf-on master-off byte-identical
  to master-off, GL/Vulkan mean change within 0.6 of each other on the frozen
  scenes; it also passes with TAA and with 4x MSAA.
  Progress, 23 November 2026 ([evidence](../volumetric-lighting.md)):
  `renderer_volumetric_motion.py` (opt-in, hardware-bound) passes its five cases
  on GL and Vulkan. With a stock door pair between a spawned shadow-casting
  light and a camera that pans 540 degrees carrying the flashlight, 17 lights
  scatter (11 shadow-mapped); the scattered light from motion-warmed shadow
  caches matches fresh maps (at most 0.02% of pixels differ), is nowhere
  brighter than the same lights unshadowed (`r_volumetricDebug 2`, new), moves
  by 39.8 levels where the doors shadow the medium and returns with them, the
  backends within 0.01 levels of each other. Frozen halfway through opening
  under TAA, the history clears as fast with the leaf as without (18 to 21% of
  the first frame's residual left after 16 frames, against 24 to 29%). The
  scattering target follows the scene at half resolution at 50% scale and
  through forced dynamic resolution, and the native frame afterwards is
  byte-identical. Mirrors, a reflection and a remote camera scatter (five views
  a frame in the REN-01 validation room), `r_volumetricSubviews 0` leaves them
  clear and reports them declined, and `r_skipPostProcess 1` declines with its
  reason and an unchanged frame. That case found each backend reallocating its
  one depth copy and scattering target for every view of a frame (204
  allocations in 34 frozen frames); both now keep four pairs keyed by view size
  and allocate nothing while the views hold still. The status counts scattering
  views, subviews and declined views alike on both backends.
  `openxr_vr_volumetric_smoke.py` passes on GL and Vulkan: both eyes scatter
  (two main views a frame, 12 shadow-mapped passes), keep their parallax and
  return byte for byte with the leaf off. `renderer_volumetric_tiers.py`
  records the tier ladder and the tuning candidates: on this shared machine, in
  a hidden window at 2538x1312, the default half-resolution tier cost roughly
  0.2 to 1.0 ms of GPU frame time and full resolution 1 to 4 ms, with the
  leaf-off frame itself drifting by up to 5 ms, so none of it is budget
  evidence. No default changed: the same `r_volumetricIntensity 12` is faint in
  the Process 1 view (+2.5 levels mean), lifts the busy Air Defense 2 corridor
  as a whole (+31 levels at the median) and whites out the Tram 1 opening view
  (+80), and the lower candidates pull those views apart, which is a visual
  decision. The frozen-view harness passes again on the changed engine (six
  of six, and outdoors with 4x MSAA).
  Progress, 28 November 2026 ([evidence](../volumetric-lighting.md#fog-volumes-and-light-limits-28-november-2026)):
  the medium now takes its shape from stock data. Every stock fog light in view
  is a patch of thicker medium with the extinction the classic fog pass draws
  it with (4.7 over its fog distance) and an albedo from its colour; black fog
  absorbs and is left out. Each scattering light marches its overlap with each
  fog volume again, through the same stages and shadow map, attenuated by the
  fog between the eye and each step, into a second pooled target that is added
  after the classic fog and blend lights, so the classic fog keeps its look and
  the glow sits in it (`r_volumetricFogVolumes`, `r_volumetricFogIntensity`).
  The bound the tuning evidence asked for is in: one light's haze approaches
  `r_volumetricLightLimit` (0.35) times its own colour smoothly along a ray,
  and a light authored to cast no shadows, which has no shafts to show, is held
  to `r_volumetricFillLimit` (0.08). The Tram 1 opening view, whose ten
  scattering lights are all such fill lights, went from +80 levels at the
  median to +20; `0` on both limits restores the earlier picture exactly.
  `renderer_volumetric_fog.py` (opt-in, hardware-bound) passes on GL and
  Vulkan with a spawned fog volume, shadow-casting light and door pair in the
  Air Defense 2 corridor and with Process 1's own fog volumes; the status
  reports fog volumes, dark ones, fog passes and fill lights. The Vulkan march
  block already filled its 256-byte slice, so the fog volume rides in its
  spare components. A fog volume is taken as its world bounds: a fog light
  turned off the axes is its bounding box.
  Progress, 5 December 2026 ([evidence](../volumetric-lighting.md#scrutiny-radiometry-optimization-and-exposure-balance-5-december-2026)):
  full correctness, optimization and exposure-balance pass across both backends.
  Fixed `RB_Volumetric_EndPass` leaving `GL_CULL_FACE` disabled for the rest of
  the frame (which corrupted subsequent stencil shadows and classic fog caps on
  OpenGL), invalidated `currentRenderCopied` after GL composite, and added GL
  `LOCAL` shadow-map fallback and stencil-fallback parity. Upgraded fog volumes
  to true oriented/projected frustum clipping (dedicated 128-byte Vulkan push
  constants + GL uniforms) with analytical light-to-sample multi-scattering
  extinction and classic `fogPlane` top fade; added analytical 6-plane light
  frustum clipping, fast 1-`dot4` composite depth reconstruction, GL deferred
  batching and NDC triangle drawing, Vulkan state tracking, priority-ranked
  light/fog budgets, and clean declines under `r_skipInteractions 1` and
  path-traced views. Preserved skybox brightness and overall scene lighting
  levels (`r_volumetricTotalLimit 0.35`, `r_froxelVolumetricDensity 0.00006`,
  `r_volumetricIntensity 24`, `r_volumetricSunIntensity 0.24`,
  `r_volumetricAnisotropy 0.52`, `r_volumetricLightLimit 0.25`,
  `r_volumetricFillLimit 0.02`), cutting Air Defense 2 flashlight lift from
  +34.3 to +4.2 levels and Tram 1 from +19.6 to +1.8 levels while achieving
  0.00–0.01 level GL/Vulkan scatter agreement and cutting shared-machine
  full-resolution cost by 42–70%. All qualification harnesses (`lighting`,
  `fog`, `motion` with 4x MSAA for `smear`, `cost` ladder, rotated fog,
  `r_skipInteractions` decline and `r_hdrToneMap 1`) pass on GL and Vulkan.
  Open: the tier ladder and the performance suite on the quiet reference
  machine against the FPS-01 budgets; the owner's visual review of the updated
  defaults; the physical Linux, macOS and Android runs, including the Apple GL
  2.1 and GLES declines, which no driver here can be made to report (PLAT).
  Resolved 9 December 2026: Vulkan's direct-mirror reflection loss under the
  default preset (`r_ssao 1`) was fixed by running phased world-depth snapshots
  depth-only before a depth-only clear and sort-ordered depth fill whenever
  `SS_SUBVIEW` is present (`vk_GuiExecutor.cpp`); `renderer_volumetric_motion.py
  --cases subview` now matches OpenGL on both rooms (`baselineMirror = 17.58`
  vs `17.52`, `subviewShare = 8.90%` on both).
- [x] **REN-10 — P2, implementation: ground-truth ambient occlusion (GTAO).**
  Closed 21 November 2026. `r_ssaoMethod` selects the kernel of SSAO's
  occlusion pass: `0` SSAO (default), `1` HBAO (horizon rises above the
  tangent plane, evenly weighted per direction, strength from
  `r_ssaoIntensity`/`r_ssaoPower`; added at the owner's request), `2` GTAO
  (per-slice horizon search and the analytic cosine-weighted visible arc;
  slices turn evenly about the view direction), `3` a brute-force reference
  (256 cosine-weighted rays per pixel through the depth buffer, full
  resolution, unfiltered). The `r_ssao*` names stay: every method is
  screen-space ambient occlusion. All four share the
  occlusion target, separable filter, resolve and native PBR field, so the
  indirect-only application, resolution policy, MSAA, dynamic resolution,
  subviews, the view weapon and both backends are common. Native PBR folds
  GTAO's visibility through its coloured multi-bounce and specular occlusion;
  classic surfaces bounce with `r_ssaoMultiBounceAlbedo`. Under temporal AA
  HBAO's and GTAO's patterns turn a quarter pattern per frame. Evidence:
  [GTAO](../presentation-owners.md#ground-truth-ambient-occlusion-ren-10-21-november-2026)
  and `tools/tests/renderer_ao_reference.py`: on three stock poses GTAO is
  15-50% closer to the reference than SSAO at Quality and Ultra, darkens
  silhouettes a third to a half as much and crawls no more under motion;
  OpenGL and Vulkan agree to 0.001-0.01 levels; SSAO after GTAO is
  byte-identical; the PBR laboratory's `hbao-*` and `gtao-*` controls pass
  20/20 on OpenGL, the native owner and Vulkan. GTAO costs the same as SSAO
  or up to a third less at each tier on both backends; HBAO is as accurate as
  SSAO and costs between the two (within 0.2 ms of SSAO at Quality on OpenGL). VR headsets, GLES/mobile hardware and
  the temporal turn (screenshot frames carry no jitter) were not observed;
  whether presets move to GTAO is the owner's decision.
  Original scope: add GTAO beside the current SSAO: horizon search over the depth buffer,
  cosine-weighted visibility, a multi-bounce colour approximation and a
  specular occlusion term for PBR surfaces. Run at half or full resolution with
  depth-aware upsampling, and accumulate over frames through the TAA jitter and
  history where TAA is on. Keep SSAO's indirect-only application (REN-05), so
  direct interaction lighting is never darkened, and keep SSAO available with its
  laboratory controls. Cover OpenGL and Vulkan, MSAA, dynamic resolution,
  subviews, the view weapon, VR stereo and the mobile tiers. Acceptance: on
  stock scenes GTAO is measurably closer than SSAO to a high-sample brute-force
  reference, with no haloing at depth discontinuities or crawl under motion;
  both backends agree within the REN-05 SSAO parity tolerances; rollback is
  exact; and its cost at each tier is priced against SSAO under FPS-01 before
  the owner decides whether presets move to it.
- [x] **REN-11 — P2, implementation: parallax occlusion mapping.** Closed 21
  November 2026. Stock content turned out to have no parallax surface: two
  pak002 test materials and nine Awakening-drop test materials name a
  `parallax_bump` guide that no shipped guide defines, and no pak ships
  `glsl/Parallaxbump.glsl`, so only Vulkan's native translation of that
  program ever drew it and OpenGL skips the stage. The production height
  source is therefore the new PBR `heightMap` keyword (`heightScale`,
  `heightReference`), carried in the ORM alpha (`packORMH`). One kernel,
  `src/renderer/ParallaxOcclusion.h`, serves both backends: a march whose
  sample count scales with view angle and distance, secant refinement,
  gradient-correct sampling of every map, a distance fade back to the flat
  surface and an optional self-shadow ray toward each light. The shared
  admission decides once per surface, so every pass that lights it (each
  interaction, shadow-mapped receivers, ambient lights, environment, probes,
  baked grids, diagnostics) traces the same ray; cutouts and emissive
  materials draw flat, depth is never changed. The retail stage upgrades on
  Vulkan with its own scale and bias. `r_parallaxOcclusion` (default 0),
  `r_parallaxSamples`, `r_parallaxDistance`, `r_parallaxShadows`; `gfxInfo`
  reports requested and effective state. Evidence:
  [parallax occlusion](../parallax-occlusion.md#qualification-21-november-2026):
  the laboratory (`renderer_parallax_occlusion.py`) passes on GL and Vulkan,
  traced specimens change while their flat controls stay byte-identical,
  backends agree within the flat-surface noise, and the PBR laboratory is
  byte-identical to an unmodified build in 12/12 captures on both backends,
  with the feature off and on. Cost at 2560x1440 with a traced surface filling
  the frame: +1.3 ms (GL) and +1.5 ms (Vulkan) for the default ray, measured
  against FPS-01's Ultra budgets; no stock scenario or preset is affected.
  Linux (Mesa llvmpipe GL and lavapipe Vulkan, WSL) passes the same
  laboratory with the same figures; on the Android x86_64 emulator the GLES
  renderer, which has no native PBR owner, declines cleanly
  (`android_emulator_smoke.py --mode parallax`: identical frames off and on, no
  parallax draws, no warnings). VR stereo was not run on a headset, and physical
  Linux GPUs, macOS and Android devices belong to platform qualification
  (PLAT/AND); a preset decision waits for authored content.
- [ ] **REN-12 — P2, implementation: depth of field.** Partial, 23 November
  2026. A camera-quality depth of field for promotional captures and the
  weapon wheel ([player guide](../../user/depth-of-field.md)).
  `src/renderer/DepthOfFieldCore.h` holds the lens model and the pass plan
  both backends draw from: the signed circle of confusion of a thin lens,
  K * (1 - S / d), with the focal length following the view's field of view on
  a 36 mm sensor unless `r_dofFocalLength` sets one; an in-focus band
  (`r_dofFocusRange`); separate near and far scales; blur sizes in pixels of
  a 1080-line view. Seven passes in one program per backend
  (`glprogs/dof.fs`, `shaders/post_dof.frag`): a 1x1 autofocus target eased
  toward the median depth of five taps around `r_dofFocusX/Y`; a prefilter to
  colour plus CoC at half resolution (full at `r_dofQuality 3`); 8x8 tile
  maxima of the near CoC, dilated by its reach; a golden-angle scatter-as-gather
  where a sample counts when its own disc covers the pixel, a farther sample
  may not spill over a sharper nearer one and foreground blur bleeds over the
  focus plane, shaped by `r_dofBlades`/`r_dofBladeRoundness` and weighted by
  `r_dofHighlights`; a tent; and a composite blending by the full-resolution
  CoC and the near coverage. It runs on the main scene view before motion blur
  and bloom, never on a headset's eye, and leaves the HUD sharp. Every
  `r_dof*` cvar is a cheat with no menu entry (reset on a server without
  cheats). The game asks through `idRenderSystem::SetViewDepthOfField`
  (render API 38): the weapon wheel keeps the view weapon (its depth range)
  and the world within 128 units sharp and blurs beyond (visual spec 1.50,
  register revision 30, `WID-039`), with the weapon kept raised under the
  wheel in single player as in multiplayer (spec 1.51); where the renderer
  declines, the view effects document's Gaussian takes over. Evidence: Windows x64 captures on
  OpenGL and Vulkan at 2560x1440 on airdefense2 (autofocus, telephoto with
  six blades, the CoC debug view, the open wheel), the
  `openq4-depth-of-field-core` native test, `retained_view_effects.py` and the
  retained-screens wheel checks. Remaining: run Linux, macOS and the Android emulator (GLES declines by
  design), and review the bokeh on authored character shots.
  Progress, 23 November (second round): map scripts drive the same lens
  (`src/game/gamesys/ScriptedDepthOfField.h`): `sys.setDepthOfField( focus,
  fStop, blend )`, `sys.setDepthOfFieldFocus( entity, fStop, blend )` (follows
  an actor's eyes), `sys.setDepthOfFieldLens( focal, range, maxBlur )` and
  `sys.clearDepthOfField( blend )`, every change easing from the current focus
  (log-space focus pulls). The script compiler declares them on first use
  (`idCompiler::DeclareImplicitEvent`), so stock scripts compile to the same
  program and every existing save keeps its checksum; the state lives in the
  worldspawn's spawn args, so saves carry it without a format change. The
  request became `renderViewDepthOfField_t`; the weapon wheel still wins over
  the `r_dof` camera, which wins over a script. **Depth of Field** joins
  Settings > Display > Effects (retained page; SYSTEM catalog V8, journal
  fallback to V7) as `r_depthOfField`, a preset target on from Enhanced up
  (preset system version moves, so players are offered the system check);
  off, the wheel keeps its Gaussian and scripts draw nothing. Evidence: a
  `script` console call on airdefense2 draws a near focus and a 50 mm
  autofocus, the setting off and `clearDepthOfField` both return the frame
  to its reference. Third round (24 November): while the cursor is on an
  interactive in-world GUI the player view focuses a 50 mm f/2 lens on the
  cursor's point (eased in and out, the view weapon kept sharp), gated by
  the same setting, in both game modules; airdefense1 captures on Vulkan
  and OpenGL. Fourth round (25 November): priced and made cheaper
  ([performance report section 21](../performance-report.md#21-depth-of-field-ren-12-25-november-2026)).
  The game's focus (wheel, screen, script) now takes the samples its blur
  needs. They sit 1.5 gather texels apart (`DOF_GATHER_SPACING`), or wider
  where the quality's count is sparser, and a smaller disc takes
  proportionally fewer, down to 16. The `r_dof` camera keeps its full count, as does
  the game's focus under `r_dofFixedSamples 1`. Exact changes alongside:
  the 3x3 tent as four bilinear taps, the composite discarding in-focus
  pixels, a lighter gather loop. Vulkan gains a `dof` GPU phase. At
  2538x1312 on the reference laptop the Vulkan phase went from 1.93 to
  1.34 ms for the screen-focus lens, from 1.85 to 1.18 ms for a cinematic
  85 mm lens and from 0.89 to 0.67 ms for the camera. Same-launch pictures differ by at
  most 6-8 levels at the 99.9th percentile (PSNR 44 dB).
  Fifth round (9 December 2026): added a non-blocking 4-slot `GL_TIMESTAMP` GPU
  timer ring around `RB_STD_DepthOfField` gated by `r_dofProfile` (coexisting
  with `RendererMetrics` without nesting `GL_TIME_ELAPSED` and recreated cleanly
  across `vid_restart`). At 2538×1312 Ultra on `game/airdefense1` (`r_ignoreGLErrors 0`,
  `0` GL errors, 40–41 steady-state frames per case): screen-focus lens (50 mm f/2,
  1269×656 gather) fell from `1.186 ms` fixed (128 samples) to `0.854 ms` spaced (75
  samples, `-0.332 ms` / `-28.0%`), cinematic lens (85 mm f/2) fell from `1.211 ms` to
  `1.018 ms` (`-0.193 ms` / `-15.9%`), `r_dof` camera Quality 2 measured `0.800 ms`,
  Quality 3 full-resolution measured `3.556 ms`, and post-`vid_restart` Quality 2
  held `0.801 ms` with `0` GL errors.
- [ ] **REN-13 — P2, implementation: dynamic depth of field in the
  campaign's cinematics.** Not started; the user's direction (23 November
  2026) once REN-12's scripted lens exists. Stock assets stay the baseline:
  1. Engine-driven focus while a cinematic camera owns the view
     (`gameLocal.GetCamera()`): focus on the actor the shot frames or the one
     speaking (lip-sync channel), easing between them on cuts, a lens from the
     camera's field of view, no content change.
  2. A per-scene direction table for the shots that need more (rack focus,
     a held subject, a lens), keyed by map and camera, applied by the game
     rather than by editing Quake 4's scripts.
  3. The Awakening's cinematics, and openQ4's own scripts (`scripts/openq4/`)
     calling the `sys.` events directly.
  Acceptance: every stock cinematic plays with focus that follows its subject
  on GL and Vulkan, with the Depth of Field setting off restoring the original
  image, no save or script-program change, and a reviewed capture per scene.
  Progress, 8 December 2026: engine-driven cinematic focus
  (`src/game/gamesys/CinematicDepthOfFieldCore.h`, `CinematicDepthOfField.h/.inl`,
  `g_cinematicDof`, `g_cinematicDofTable`, `cinematicDofStatus`) and the
  engine-side per-scene direction table (`CinematicDepthOfFieldTable.h`, 25 rules
  covering stock Quake 4 campaign cameras and Awakening M01) are implemented with
  zero save-format or stock-script changes. Live presentation-aware head/eye
  joint tracking, lip-sync/voice speaker priority, authored and geometric cut
  detection, dummy camera-rig actor filtering, log-space focus pulls, held
  subjects, rack-focus interpolation and title-card exclusions (`disableDof`) all
  run behind `r_depthOfField`, while explicit `sys.setDepthOfField*` scripts win
  automatically. Fixed a cold-start Vulkan DoF autofocus validation hazard
  (`VUID-vkCmdDraw-None-09600` in `VK_Post_DepthOfField` when `focusValid` is
  false). Evidence: `openq4-cinematic-depth-of-field-core` native test passes
  all 10 groups, and `tools/tests/renderer_cinematic_dof.py` passes on OpenGL
  and Vulkan (`r_vkValidation 1`, 0 validation errors) across `game/dispersal`
  (`cin_camera_tactical_intro_1` including live `sys.setDepthOfField` override
  and `clearDepthOfField` handoff) and `game/airdefense1` (`cin_camera_intro_cin_1`
  logo exclusion exact 0-diff, Rhino Squad doorway and close-up dialogue shots):
  byte-identical `r_depthOfField 0` / `g_cinematicDof 0` rollback (`max_delta=0`)
  and 0.06–0.16 level GL/Vulkan parity across all captures. Remaining: reviewed
  captures for the remaining mid/late-campaign cinematics (`mcc_1`, `mcc_2`,
  `hangar1`, `medlabs`, `storage2`, `hub2`, `waste`, `recomp`, `core2`),
  Awakening `scripts/openq4/` direct `sys.` script integration where desired,
  and owner visual review.
- [x] **REN-14 — P3, implementation: shape-preserving mesh refinement for
  animated characters.** Closed 3 December 2026. Opt-in, default-off load-time
  Phong subdivision for animated MD5 bind-pose meshes in
  `src/renderer/Md5MeshRefinementCore.h` and `src/renderer/Model_md5.cpp`,
  shared across all renderer backends (OpenGL, Vulkan, OpenGL ES, MoltenVK)
  without new assets.
  1. Controlled by `r_md5Subdivision` (`0` Off [default], `1` Medium 4× tris,
     `2` High 16× tris), exposed live as **Character Mesh Detail** under
     **Settings → Display → Experimental** (`system.rui`,
     `system_awakening.rui`, `touch/system.rui`) across all 12 language tables,
     alongside console tuning (`r_md5SubdivisionCreaseAngle` default `45`,
     `r_md5SubdivisionStrength` default `0.55`, `r_md5SubdivisionScope` default
     `0` animated characters, `rendererMd5RefinementStatus [verbose]`, and
     `gfxInfo`). Live changes reload only eligible MD5 models on the next frame
     (`NeedsRefinementReload`). Level-load cache format bumped
     (`MD5_MODEL_CACHE_VERSION 2`, parser version `0x00020003U`) and keyed on
     refinement parameters. Dedicated servers stay unrefined (`0`).
  2. Shape and seam invariants (`openq4-md5-mesh-refinement-core` native test):
     original vertices remain fixed at `[0..baseNumVerts-1]` with exact
     original shading normals; 3D position welding across UV seams, smoothing
     splits and multi-material sub-mesh boundaries produces bit-identical
     positions and weights on both sides (`0` cracks); creases detected from
     face dihedral angles, boundary/non-manifold edges or smoothing-normal
     splits refine linearly with curvature fading to zero (`0.0` displacement
     on hard-edged cubes and `< 1e-5` planar error on flat end-caps); strength
     `0.55 < 1` prevents bulging; floating offset decal patches (e.g. marine
     `decal_rhino` / `decal_rhino2`, medic/tech patches) inherit host edge
     vectors in lockstep with zero poke-through; new vertex weights are capped
     to top-4 normalized influences so GPU skinning stays exact.
  3. Engine-side per-model/material overrides (`KEEP_SHARP` for turrets,
     vehicles, hard accessories, shields, teeth, hair and flare cards;
     `SMOOTH_FULLY` with per-sector smooth normals and planar end-cap rim
     projection for 6-sided cylindrical barrels/pipes).
  4. Bounds, traces and Vulkan scalability: `CalcBounds` and
     `AddPosedBoundsOffsets` slice strictly to `[0..baseNumVerts-1]`;
     `idRenderModelMD5::InstantiateBaseTraceModel` (wired in `tr_light.cpp`)
     keeps `ModelTrace` bit-identical even on models lacking explicit
     `SURF_COLLISION` meshes; Vulkan frame index rings grow on demand from
     `8 MiB` up to `48 MiB` (zero extra allocation when off) so dense Level-2
     stencil shadow volumes never overflow.
  Evidence (3 December 2026, Windows x64, RTX 4060 Laptop, staged `.install/`):
  - Native and UI tests: `openq4-md5-mesh-refinement-core`,
    `openq4-posed-bounds-core`, `openq4-level-load-cache-format`,
    `level_load_cache.py`, `lang_table_encoding.py`, `build_retained_screens.py --check`,
    and all 11 retained System UI runtime/preset/text-scale tests pass.
  - Runtime acceptance (`tools/tests/renderer_md5_refinement.py` on OpenGL and
    Vulkan with `r_vkValidation 1` and `r_checkBounds 1`): cold-off vs
    live-toggle and live `0 -> 1 -> 2 -> 0` rollback match byte-for-byte
    (SHA-256, `0` changed pixels) on both backends; all 8 bounds and
    `sys.tracePoint` probes (including non-`SURF_COLLISION`
    `char_marine_fatigues`) and projectile damage (`150 -> 50` HP) match
    identically across Levels `0`, `1` and `2`; stock Marines (with Rhino
    insignia patches), Strogg Grunt, Gladiator, Gunner and Sentry refine with
    zero seam cracks, preserved hard armor creases/flat panels, conforming
    blaster wound overlays (`idRenderModelOverlay`), and matching stencil
    shadows (`r_useShadowMap 0`) and shadow maps (`r_useShadowMap 1`);
    Experimental tab UI steps `r_md5Subdivision` live `0 -> 1 -> 2`; zero
    Vulkan validation errors, zero bounds warnings, zero ring overflows, and
    `0` GPU-skinning residual-weight fallbacks across all levels.
  - Performance matrix (6 actively animating characters under 2 shadow-casting
    lights, 1280×720, `41,711 -> 166,844 -> 667,376` refined tris across loaded
    models; `~109k` skinned verts/frame at Level 2):
    - OpenGL stencil (`gskin 0 / 1`): L0 `cpuSkin 118/90 µs`, `cpuP50 1.93/3.14 ms`, `gpuP50 4.49/4.17 ms`; L1 `492/306 µs`, `4.35/5.71 ms`, `5.61/4.13 ms`; L2 `1345/1148 µs`, `12.43/16.88 ms`, `5.00/5.21 ms`.
    - OpenGL shadow maps (`gskin 0 / 1`): L0 `cpuSkin 128/110 µs`, `cpuP50 2.30/3.52 ms`, `gpuP50 4.47/4.10 ms`; L1 `491/697 µs`, `6.78/11.22 ms`, `5.55/5.29 ms`; L2 `1860/1859 µs`, `15.25/26.05 ms`, `5.53/7.40 ms`.
    - Vulkan (`r_vkValidation 0`) stencil (`gskin 0 / 1`): L0 `cpuSkin 291/132 µs`, `cpuP50 5.40/3.08 ms`, `gpuP50 6.03/4.65 ms`; L1 `660/491 µs`, `4.91/6.36 ms`, `4.57/5.20 ms`; L2 `2835/1357 µs`, `20.91/13.80 ms`, `6.99/5.17 ms`.
    - Vulkan (`r_vkValidation 0`) shadow maps (`gskin 0 / 1`): L0 `cpuSkin 172/96 µs`, `cpuP50 2.57/3.86 ms`, `gpuP50 3.55/6.03 ms`; L1 `474/413 µs`, `4.64/5.86 ms`, `2.12/2.19 ms`; L2 `1850/1373 µs`, `13.92/13.86 ms`, `9.73/3.48 ms`.
  - Close-up comparison captures (Off vs High vs wireframe, shadows and wound
    overlays, Experimental tab) reviewed. Physical Linux/macOS/GLES runs and
    hardware tessellation remain deferred outside this task.
- [ ] **REN-15 — P2, implementation: filmic blue-noise output dithering.**
  Promote the clean-room 64×64 periodic Void-and-Cluster blue-noise generator
  currently used by Vulkan ray tracing (`src/renderer/Vulkan/vk_RayTracing.cpp`)
  into shared renderer core and apply opt-in triangular-distribution blue-noise
  dithering (gated by `r_dither`, with exact `0` rollback) in the final 8-bit
  SDR tone-map and display-mapping passes on OpenGL and Vulkan. Bypass
  automatically when `VK-08` 10-bit/HDR10/scRGB output is active or on
  unsupported GLES/Apple GL 2.1 paths. Acceptance: `r_dither 0` is
  byte-identical to pre-change captures on OpenGL and Vulkan (`0` changed
  pixels); `r_dither 1` demonstrably eliminates 8-bit luminance banding in dark
  interiors, volumetric haze, and fog gradients on both backends with
  `< 0.05 ms` GPU cost at 2560×1440 (`FPS-01`), zero Vulkan validation errors,
  and deterministic native blue-noise generator tests.
- [ ] **REN-16 — P2, implementation: software and hierarchical-Z occlusion
  culling for open scenes and stereo views.** Profile and implement an opt-in,
  backend-neutral occlusion culling pass (SIMD masked software occlusion
  rasterization scheduled on `idJobSystem`, or conservative hierarchical-Z
  visibility culling, gated behind a single rollback CVar) targeting open
  outdoor maps (`airdefense1`, `convoy1`, Awakening `m01_stranarus_trench1`),
  dense Horde arenas, and dual-eye VR (`VR-04`) where static portal visibility
  leaves occluded entities, dynamic lights, and shadow casters active. Preserve
  tight indoor portal-culled maps by skipping or keeping overhead negligible
  when portal visibility already bounds the scene. Acceptance: exact opt-off
  rollback; zero false-occlusion popping across scripted camera sweeps,
  animated characters, mirrors/subviews, and VR off-axis frustums; measurable
  net reduction in CPU/GPU frame time (mean and p99) on outdoor and stereo
  reference workloads (`FPS-01`/`VR-04`) on Windows and Linux with zero Vulkan
  validation errors.
- [x] **REN-17 — P2, implementation: blue-noise Vogel-disk shadow PCF.**
  Build on the shared clean-room 64×64 periodic Void-and-Cluster blue-noise
  texture hoisted in `REN-15` to add an opt-in golden-angle Vogel-disk PCF
  filter mode for point-light depth cubes and non-PCSS projected shadow maps on
  OpenGL and Vulkan (`interaction_shadow.frag`, `interaction_shadow_point.frag`,
  `glprogs/shadow_interaction.fs`, `glprogs/shadow_point_interaction.fs`).
  Support deterministic static spatial rotation (for still/non-TAA clarity) and
  frame-indexed temporal rotation when `REN-04` TAA is active so lower tap
  counts resolve cleanly without structured Poisson ring banding. Keep
  existing fixed/rotated Poisson and PCSS-lite modes intact with exact
  opt-off rollback. Acceptance: off mode matches pre-change OpenGL and Vulkan
  captures byte-for-byte (`0` changed pixels); Vogel-disk + blue-noise mode
  shows reduced edge banding and lower tap grain at 5–9 taps across point and
  projected lights on both backends (with and without TAA), stays within the
  existing shadow-filter GPU budget (`FPS-01`/`FPS-03`), passes `r_vkValidation 1`
  with zero errors, and degrades cleanly on GLES/Apple GL 2.1.
  Completed 10 December 2026 on Windows x64 OpenGL and Vulkan. Hoisted the
  clean-room 64×64 periodic Void-and-Cluster blue-noise generator, Vogel-disk
  spiral constants, and 64-frame golden-ratio temporal phase helper into
  `src/renderer/BlueNoiseCore.h` (verified by `openq4-blue-noise-core`), bound
  `_blueNoise` on OpenGL unit 11 (with IGN fallback when
  `glConfig.maxTextureImageUnits <= 11`) and Vulkan shadow descriptor set 7
  binding 6 (`VK_FORMAT_R8G8B8A8_UNORM` `NEAREST`/`REPEAT`, updated only at
  publish/device-idle boundaries), and wired `r_shadowMapFilterMode 3` (non-PCSS
  projected) and `r_shadowMapPointFilterMode 2` (point cubes) across
  `shadow_interaction.fs`, `shadow_point_interaction.fs`,
  `interaction_shadow.frag`, `interaction_shadow_point.frag`, and all four
  embedded SPIR-V headers (`vk_shader_header_pin.py: ok`,
  `renderer_vulkan_shadow_compatibility.py: ok`). Verified via
  `tools/tests/renderer_shadow_vogel_pcf.py` on stock `game/airdefense2` (point
  and spotlight) and `game/airdefense1` (projected/CSM) with `r_vkValidation 1`:
  `0` changed pixels on live opt-off rollback and static non-TAA repeats, `0`
  Vulkan validation or GL errors, `90/90` live TAA history resolves (`0`
  fallbacks on GL and Vulkan), visibly smoother 5–9 tap penumbras without
  contour stepping or coarse texel clumping (`12.92 -> 14.01` Vulkan and
  `13.66 -> 14.86` GL distinct luminance levels per 8×8 penumbra block at 5-tap
  point), and warmed-up 1280×720 GPU parity (`6.377`/`6.327 ms` vs
  `6.404`/`6.388 ms` Vulkan 5/9-tap point, `6.515 ms` vs `6.753 ms` Vulkan
  5-tap projected, `4.957 ms` vs `4.987 ms` GL 9-tap point). Physical
  Linux/macOS/Android runs belong to platform qualification; GLES and Apple GL
  2.1 decline shadow maps to stencil automatically.
- [x] **REN-18 — P2, implementation: adaptive shadow-map resolution tiers and
  VRAM-aware cache budgeting.** Extend the shadow planner and static/composed
  shadow pools on OpenGL and Vulkan so per-light shadow resolution scales
  adaptively by world-space light radius (keeping texel density consistent
  across small wall fixtures and large hall lights) and by view-space coverage
  and distance (stepping small or distant point-light cubes down to lower
  power-of-two tiers such as `256` or `128`, bounded by `r_shadowMapSize` and
  `r_shadowMapPointSize`), paired with distance and frame hysteresis so moving
  cameras do not thrash static cache slots. Add an auto-budget mode that queries
  live available GPU memory (honoring `r_vkTextureMemoryLimit` and leaving an
  explicit safety margin) and smoothly downscales the farthest cached point
  cubes under VRAM pressure via dual-watermark occupancy hysteresis (e.g.,
  ramping quality bias between 80% and 90% occupancy and growing back only with
  sustained headroom and frame hysteresis)—instead of spilling or evicting active
  lights. Reserve
  full-resolution maps for near and visually dominant lights, with optional
  smooth distance fade-out only below the minimum shadowable footprint.
  Acceptance: opt-off rollback restores uniform `r_shadowMapSize` /
  `r_shadowMapPointSize` and explicit cache-budget behavior byte-for-byte; zero
  cache thrash, popping, or cube-pool exhaustion across continuous camera sweeps
  and constrained-VRAM runs in light-dense maps (`hub2`, `storage2`,
  `airdefense1`, custom stress rooms) on OpenGL and Vulkan; measurable reduction
  in point-cache VRAM usage and multi-light shadow update cost with zero Vulkan
  validation errors and preserved near-light shadow sharpness.
  Completed 10 December 2026 on Windows x64 OpenGL and Vulkan. Implemented the
  backend-neutral tier, hysteresis, distance-fade, and dual-watermark VRAM
  auto-budgeting policy in `src/renderer/ShadowMapAdaptiveCore.h` (verified by
  `openq4-shadow-map-adaptive-core-test`), wired front-end planning and live
  memory sampling in `ShadowMapClassification.cpp`, `tr_light.cpp`, and
  `ClassicInteractionDomain.cpp` behind default-off CVars
  (`r_shadowMapAdaptiveResolution`, `r_shadowMapAdaptiveMinSize`,
  `r_shadowMapAdaptiveHysteresisFrames`, `r_shadowMapAutoBudget`,
  `r_shadowMapAutoBudgetMegs`, `r_shadowMapDistanceFade`), and extended both
  OpenGL (`draw_arb2.cpp`, `shadow_interaction.fs`,
  `shadow_point_interaction.fs`) and Vulkan (`vk_Image.cpp`, `vk_ShadowMap.cpp`,
  `vk_Interactions.cpp`, `interaction_shadow.frag`,
  `interaction_shadow_point.frag`, plus all four embedded SPIR-V headers;
  `vk_shader_header_pin.py: ok`, `renderer_vulkan_shadow_compatibility.py: ok`)
  with heterogeneous power-of-two point-cube cache/scratch tiers (`128..2048`),
  frame-fence-safe superseded-tier reclamation, byte-budget admission, live
  VMA/`VK_EXT_memory_budget` + `r_vkTextureMemoryLimit` and GL memory telemetry,
  and smooth shader distance fade. Verified via
  `tools/tests/renderer_shadow_adaptive_tiers.py` on Windows x64 RTX 4060 with
  `r_vkValidation 1`: `0` changed pixels (`SHA` match) on live opt-off rollback
  on both backends (`storage2` and 22-light `airdefense2` stress room), `0`
  Vulkan validation or GL/render/mask errors, `0` cube-pool exhaustions,
  identical GL/Vulkan tier assignments across all 5 test scenes, `0` rotation
  and translation thrash transitions across continuous `storage2` camera sweeps,
  resident shadow VRAM reductions of `-14.1%` (`airdefense1`), `-26.0%`
  (`stress_room`, `-46.8%` constrained auto-budget), `-28.5%` (`hub2`,
  `-45.0 MiB`), and `-36.1%` (`hub1`) on OpenGL and `-12.5%` (`airdefense1`),
  `-21.1%` (`stress_room`, `-41.4%` constrained auto-budget), `-19.7%` (`hub2`,
  `-45.0 MiB`), and `-41.1%` (`hub1`) on Vulkan with preserved near-light
  sharpness (`0.0000`–`0.0031` mean abs crop delta), and uncapped A-B-A 1280×720
  multi-light shadow update speedups (`-23.1%` shadow GPU / `-20.0%` shadow CPU
  on OpenGL, `-13.3%` settled shadow GPU / `-30.4%` shadow CPU on Vulkan).
- [ ] **REN-19 — P2, implementation: screen-space contact shadows.** Add an
  opt-in per-light screen-space contact shadow term (`r_contactShadows`, default
  `0`) folded directly into the OpenGL and Vulkan interaction shaders to ground
  small geometry—feet, pickups, pipes, trim and view-model details—where finite
  shadow-map texel size and depth/normal bias leave contact gaps. Perform a
  short view-space depth march toward each light against scene depth using soft
  per-step occlusion ramps and 2×2 quad-staggered offsets with screen-space
  derivative quad averaging so the forward per-light result stays noise-free
  without a separate screen-space blur pass. Expose march length, occluder
  thickness, step count, strength, edge softness, grazing bias and world-space
  distance fade controls; bypass automatically when `r_rayTracing 1` hardware RT
  shadows are active, handle non-standard projections/subviews and VR stereo
  safely, and degrade cleanly on GLES/Apple GL 2.1. Acceptance:
  `r_contactShadows 0` matches pre-change OpenGL and Vulkan captures
  byte-for-byte (`0` changed pixels); `r_contactShadows 1` demonstrably grounds
  feet, props and trim without shimmering, haloing, or light-edge artifacts
  across scripted camera motion on both backends, stays within declared frame
  budgets (`FPS-01`), passes `r_vkValidation 1` with zero errors, and leaves
  hardware RT shadows unchanged.
- [ ] **REN-20 — P2, implementation: copy-free dual-cube static/dynamic
  point-shadow split.** Extend the cached point-light shadow path on OpenGL and
  Vulkan so that when live moving/animated casters enter a cached static point
  light, the static world remains resident in the cached depth cube without a
  full-cube copy, while only dynamic casters rasterize into a dedicated
  movers-only scratch cube. Combine `min(staticCube, dynCube)` in the point
  receiver shaders (`interaction_shadow_point.frag`,
  `glprogs/shadow_point_interaction.fs`), supporting an optional lower
  resolution tier (1–2 power-of-two drops) for the dynamic movers-only cube
  whose PCF kernel radius and depth bias scale proportionally to its coarser
  texel size so moving shadows stay smooth rather than blocky. Preserve stock
  `LOCAL`/`GLOBAL` `noSelfShadow` ownership semantics, `r_shadowMapPointLayered`
  single-pass Vulkan rendering, translucent moment compatibility, and exact
  rollback to the existing `r_shadowMapPointCompose` copy-and-compose path.
  Acceptance: opt-off rollback matches pre-change OpenGL and Vulkan captures
  byte-for-byte; dual-cube split matches fresh combined point-cube renders on
  moving actors, projectiles and doors (`renderer_shadow_motion_qualification.py`)
  with zero `noSelfShadow` regressions, eliminates per-frame static-cube copies
  during combat/mover scenes, lowers GPU frame time and bandwidth on both
  backends, and passes `r_vkValidation 1` with zero errors.
- [ ] **REN-21 — P2, implementation: per-face point-cube cache invalidation.**
  Track per-face (`0..5`) caster identity tokens/hashes on cached static
  point-light cubes on OpenGL and Vulkan so that on a warm cache miss (for
  example an animated door, mover, or cutout affecting only one or two cube
  faces) only the dirtied face(s) re-render while untouched faces remain valid.
  Coordinate with Vulkan single-pass layered point rendering
  (`r_shadowMapPointLayered`) through a per-face dirty mask or selective face
  submission so partial updates never overwrite clean faces or break layout
  transitions, and compose cleanly with `REN-20` when both are enabled. Preserve
  exact rollback to full 6-face invalidation. Acceptance: opt-off rollback
  matches pre-change behavior byte-for-byte; partial-face cache updates match
  fresh 6-face renders across moving-door and single-quadrant mover fixtures on
  OpenGL and Vulkan, demonstrably cut cached point-cube face renders per warm
  miss in telemetry/counters, and pass `r_vkValidation 1` with zero errors.
- [ ] **REN-22 — P2, implementation: perforated shadow density dithering and
  analytical skin subsurface scattering.** Add two opt-in material-coupled
  lighting and shadow refinements on OpenGL and Vulkan: (1) ordered Bayer or
  `REN-15` blue-noise dithered partial coverage in alpha-tested cutout caster
  passes (`shadow_caster.frag`, `shadow_point_caster.frag`, and OpenGL
  equivalents) gated by a perforated shadow-density control so grates, fences
  and foliage cast tunable partial-opacity shadows through PCF rather than
  harsh binary cutoffs (with `1.0` preserving exact opaque cutout behavior);
  and (2) asset-free analytical skin/flesh subsurface scattering on eligible
  character and organic Strogg materials (both classic and PBR receivers),
  combining per-channel RGB wrapped diffuse (red wrapping furthest past
  `N·L = 0` to eliminate plastic-looking terminators) with warm red-shifted RGB
  shadow penumbra scattering across shadow edges. Acceptance: off defaults
  match pre-change OpenGL and Vulkan captures byte-for-byte (`0` changed
  pixels); perforated density control smoothly scales grate/cutout shadow
  darkness without shimmering across camera motion or leaking onto opaque
  casters; analytical skin SSS softens and warms only eligible skin/organic
  materials without altering inorganic world geometry, blowing out specular
  energy, or breaking `LOCAL`/`GLOBAL` self-shadow rules; zero Vulkan
  validation errors and clean GLES/Apple GL 2.1 fallback.
- [ ] **REN-23 — P2, implementation: G-buffer-backed GTAO and material-aware
  SSR.** Add an opt-in lightweight view-space normal (bump-mapped) and
  roughness/metalness G-buffer pass on OpenGL and Vulkan (merged into the depth
  prepass on Vulkan where supported, with zero allocation when disabled) to
  upgrade both screen-space AO (`REN-10`) and screen-space reflections
  (`REN-06`): (1) feed GTAO real bump-mapped normals, a prefiltered linear
  depth-mip pyramid for cache-friendly long horizon marches, view-space bent
  normal outputs biasing ambient and IBL lookups, and optional temporal history
  accumulation; and (2) upgrade SSR to read per-pixel bump normals and
  roughness/metalness, march at configurable resolution scale (using
  `terminateInvocation` early-out on Vulkan to skip sky, weapon, and rough
  pixels), accumulate temporally, composite Schlick Fresnel × gloss at full
  resolution, and fall back cleanly to baked room cubemap probes on glass and
  reflective surfaces where authored probes are absent). Acceptance: opt-off rollback matches pre-change depth-
  reconstructed SSAO/GTAO and SSR captures byte-for-byte (`0` changed pixels);
  G-buffer GTAO shows finer bump-detail crevice occlusion, fewer flat-facet
  halos, directional bent-normal ambient response, and lower horizon-search GPU
  cost via depth mips; material-aware SSR respects per-pixel roughness/metalness
  and Fresnel without smearing matte surfaces, passes `r_vkValidation 1` with
  zero errors, handles mirrors/subviews/VR stereo safely, and degrades cleanly
  on GLES/Apple GL 2.1.
- [ ] **REN-24 — P2, implementation: environment-aware lit and absorbing raster
  smoke.** Add an opt-in raster lighting and atmospheric blending mode for soft
  smoke, steam, dust and haze particles in the OpenGL and Vulkan soft-particle
  passes (`soft_particle.frag`, `glprogs/soft_particle.fs`) without requiring
  hardware ray tracing. Classify smoke/steam materials conservatively so
  flames, sparks, plasma and emissive FX remain untouched; apply (1) background
  luminance darkness fade so stock self-lit smoke no longer glows uniformly in
  dark corridors, (2) lightweight scene-light sampling/tinting—collapsing nearby
  scene lights at emitter/puff sample points into a compact 6-axis directional
  ambient cube plus dominant prime light so puffs pick up nearby colored lights
  without full per-light interaction passes, and (3) absorbing soot/smoke
  density modulation. Cooperate cleanly with `r_rtLitParticles` when Vulkan RT
  is active so particles are never double-lit, and share emissive vs. absorbing
  classification cleanly with `REN-29` when enabled. Acceptance: master-off `0`
  matches pre-change OpenGL and
  Vulkan soft-particle captures byte-for-byte (`0` changed pixels); smoke and
  steam respond convincingly to dark rooms and colored local lights across
  stock campaign and combat scenes while fire/spark/energy particles stay
  unchanged; `< 0.15 ms` GPU cost at 2560×1440 (`FPS-01`), zero Vulkan
  validation errors, and clean GLES fallback.
- [ ] **REN-25 — P2, implementation: auto-synthesized emissive-surface and
  in-world GUI fill lights.** Add an opt-in renderer pass on OpenGL and Vulkan
  that automatically synthesizes bounded dynamic projected fill lights from
  bright in-world GUI consoles/screens, emissive panels and glowing world/prop
  surfaces (plus optional short-range view-weapon emissive fill) without
  requiring map edits. Expose explicit caps and shaping controls (max fill
  lights per view, radius/reach soft cap, cone spread, falloff, saturation,
  intensity scale and specular toggle), rank candidates by view proximity and
  area visibility, and feed them cleanly through the existing light loop with
  zero allocation or overhead when disabled. Acceptance: off default matches
  pre-change OpenGL and Vulkan captures byte-for-byte (`0` changed pixels);
  emissive consoles, screens and weapon glows cast plausible bounded local fill
  light on adjacent geometry without bleeding through walls, popping across
  portal boundaries, or exceeding `FPS-01` budgets; zero Vulkan validation
  errors and clean multiplayer/demo neutrality.
- [ ] **REN-26 — P2, implementation: physically reactive surface-modifying
  decals.** Add opt-in decal surface-response modifiers on OpenGL and Vulkan so
  combat and environmental decals alter how underlying surfaces react to direct
  light and reflections: wet blood decals impart configurable low roughness,
  Fresnel specular sheen and subtle film-edge normal relief; matte dirt, stain
  and scorch decals roughen glossy surfaces and mask underlying metalness while
  preserving intentional painted-highlight decals. Feed the resulting decal
  retention/surface mask into both direct interaction shading and the `REN-23`
  roughness/metalness G-buffer when SSR is active so reflections break up
  realistically over grime and glint over fresh blood. Acceptance: off defaults
  match pre-change OpenGL and Vulkan decal captures byte-for-byte (`0` changed
  pixels); blood and scorch/grime decals visibly modulate specular and SSR
  response without z-fighting, sorting regressions, or darkening unlit decals;
  zero Vulkan validation errors and clean GLES fallback.
- [ ] **REN-27 — P2, implementation: selectable filmic tone mappers, scotopic
  eye adaptation and 3D color-grading LUTs.** Extend the OpenGL and Vulkan HDR
  tone-mapping and auto-exposure passes (`post_bloom_composite.frag`, `bloom.fs`,
  `HDRExposureCore.h`) with selectable tone-mapping curves—including **AgX**,
  **Khronos PBR Neutral**, Reinhard, and ACES, plus configurable highlight
  knee/desaturation and additive self-illumination overbright headroom—so bright
  saturated plasma, fire and strobe lighting desaturates gracefully without hue
  skew. Add opt-in scotopic low-light cues coupled to adapted eye exposure
  (subtle dark-adaptation color desaturation and low-light film grain) and an
  opt-in CPU-baked 3D-in-2D color-grading strip LUT (3-band shadow, midtone and
  highlight tone curves, black level and blend operators sampled in a single
  trilinear tap) while keeping every curve consistent with `VK-08` HDR10/scRGB
  highlight shoulder expansion. Acceptance: default curve, scotopic-off and
  LUT-off settings match pre-change OpenGL and Vulkan captures byte-for-byte
  (`0` changed pixels); AgX and PBR Neutral preserve hue across saturated HDR
  stress scenes on both backends; scotopic cues and 3D color-grading LUTs respond
  smoothly without flicker or banding across bright-to-dark transitions, stay
  negligible in GPU cost (`< 0.05 ms`), and pass `r_vkValidation 1` with zero
  errors.
- [ ] **REN-28 — P2, implementation: stock-asset auto-PBR classification and
  drop-in sidecar texture maps.** Graduate the research-only
  `r_pbrInferFromLegacyMaterials` path into an opt-in, data-driven PBR upgrade
  path for stock and community assets on OpenGL and Vulkan without requiring
  `.mtr` rewrites: (1) a config-driven material classification table mapping
  stock materials/categories to physically plausible roughness, metalness and
  environment-reflection defaults (with live console/inspector overrides for
  tuning); and (2) automatic sidecar texture discovery next to diffuse maps for
  packed PBR maps (`_orm` = AO/roughness/metalness and `_rmao` =
  roughness/metalness/AO) and baked per-model ambient-occlusion maps (`_ao`,
  applying directional micro-shadow attenuation to direct light alongside
  indirect AO). Keep stock classic shading (`0` default) strictly unchanged and
  preserve explicit authored PBR `.mtr` declarations (`REN-05`) as highest
  precedence. Acceptance: default off matches pre-change OpenGL and Vulkan
  captures byte-for-byte (`0` changed pixels); classified stock scenes and
  drop-in `_orm`/`_rmao`/`_ao` sidecar fixtures render consistently across
  OpenGL and Vulkan (including pure-server asset policy compliance and clean
  cache invalidation on live reload), pass `r_vkValidation 1` with zero errors,
  and degrade cleanly on GLES/Apple GL 2.1.
- [ ] **REN-29 — P2, implementation: screen-tile transparency overdraw capping
  and cross-emitter particle batching.** Add an opt-in screen-tile transparency
  binning and cross-emitter batching path on OpenGL and Vulkan (clean-room
  design inspired by tile-binned transparency ring buffers) to bound worst-case
  smoke, explosion and combat-effects fill-rate spikes on integrated GPUs,
  mobile (`FPS-10`) and dual-eye VR (`VR-04`): globally depth-sort eligible
  transparent/BSE quads across overlapping emitters, split emissive and
  absorbing index streams (cooperating cleanly with `REN-24`), and clip sorted
  quads into a screen-space tile grid with a configurable per-tile triangle ring
  cap that drops the farthest occluded layers before compacting surviving
  vertices. Preserve stock BSE simulation semantics and keep per-segment classic
  drawing (`0` default) strictly unchanged. Acceptance: off default matches
  pre-change OpenGL and Vulkan captures byte-for-byte (`0` changed pixels);
  cross-emitter sorting eliminates overlapping-smoke sort pops across adjacent
  emitters; overdraw capping measurably reduces GPU fill time in dense
  `effects_airdefense1` and Horde combat waves without missing foreground FX,
  stays stereo/subview-safe, and passes `r_vkValidation 1` with zero errors.
- [ ] **REN-30 — P2, implementation: IES photometric light profiles.** Add a
  clean-room, opt-in IESNA LM-63 (1991/1995/2002) photometric light profile
  parser and symmetry-aware bilinear candela projection generator on OpenGL and
  Vulkan so modern PBR and community maps (`REN-05`) can bind real-world
  architectural light falloff/distribution profiles via namespaced material/light
  syntax without modifying stock PK4s. Include bounded malformed-file validation,
  automatic projection image generation into the shared light atlas/cache, and
  optional editor polar wireframe preview (`TOOL-01`). Acceptance: stock maps
  and lights without IES profiles render byte-for-byte identically on OpenGL and
  Vulkan (`0` changed pixels); symmetric, quadrant and asymmetric IES test
  profiles match reference candela projections identically across OpenGL and
  Vulkan (including shadow-mapped lights and `r_rayTracing`), pass native
  parser/fuzz bounds tests on Windows and Linux, honor pure-server rules, and
  pass `r_vkValidation 1` with zero errors.
