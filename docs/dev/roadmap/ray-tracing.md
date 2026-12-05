# Vulkan ray tracing

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [Vulkan device selection](../vulkan-device-selection.md),
[authored programs](../vulkan-material-programs.md), [HDR](../vulkan-hdr.md),
[GPU skinning](../gpu-skinning-modernization.md), [capability matrix](../engine-capability-matrix.md),
`src/renderer/Vulkan/` (`VulkanBringup.cpp`, `vk_Backend.cpp`, `vk_Interactions.cpp`,
`vk_ShadowMap.cpp`, `vk_PostProcess.cpp`) and the Quake II RTX (Q2RTX) renderer as
the external design reference.

Requested 15 November 2026. Quake II RTX showed that a classic id Tech game can be
rendered with real-time ray-traced lighting, shadows, reflections, refraction and
indirect light from its original assets. This work brings that class of rendering
to openQ4's Vulkan renderer: first ray-traced effects on top of the existing
rasterized frame, then a full path-traced mode. The current Vulkan baseline
(Vulkan 1.3 with dynamic rendering, synchronization2, timeline semaphores and
VMA) enables descriptor indexing and buffer device addresses at device creation
but uses neither yet; the
[gap review](#what-quake-ii-rtx-does-and-what-id-tech-4-changes) below lists what
ray tracing still needs. Every item honors six product rules:

1. **Gated behind a CVar.** The archived CVar `r_rayTracing` (`0` off, `1` hybrid
   effects, `2` path tracing; default `0`) is the only switch, with localized
   Settings rows in the retained and stock interfaces. Nothing turns it on
   implicitly: presets leave it at `0` unless RT-07 decides otherwise. Value `0` runs the
   current Vulkan renderer unchanged, with byte-identical captures. OpenGL, GLES,
   dedicated servers and devices without the required extensions are never
   affected; they show the rows as unavailable instead of failing.
2. **Stock assets only.** The ray tracer reads shipped Quake 4 materials, lights,
   models and maps as authored. Emitters, roughness and translucency are derived
   from existing material stages, light shaders and textures by engine rules, not
   from replacement or per-map content. Authored PBR materials keep their
   meaning. Any table of derived material properties ships with the executable.
3. **Presentation only.** Ray tracing never changes simulation, collision,
   network protocol, pure checks, saves or demos. Multiplayer clients may use it
   freely; a server never needs it, and render demos replay identically with it
   on or off apart from the image.
4. **Capability-gated and recoverable.** Ray tracing requires
   `VK_KHR_acceleration_structure` with `VK_KHR_ray_query` (hybrid) and, where
   chosen, `VK_KHR_ray_tracing_pipeline`. Missing extensions, allocation
   failure, device loss or a driver refusal fall back to the rasterized path for
   that session with one log line, following VK-03's bounded admission and
   cleanup rules. Platforms whose drivers lack these extensions (current
   MoltenVK, most Android GPUs) are out of scope until they gain them.
5. **Measured and licensed.** Each mode declares its reference hardware and
   frame-time budget before promotion, using the FPS suite. Q2RTX and any
   NVIDIA, AMD or Intel denoiser, light-sampling or upscaling SDK are reviewed
   file by file for GPLv3 compatibility before code is ported; incompatible code
   is reimplemented from published techniques, and proprietary SDKs stay
   optional decisions. Credits follow the attribution rules.
6. **Faithful to the authored lighting.** Required 22 November 2026. A level
   must read as it does in the classic renderer. Each light's authored color,
   intensity, projection, falloff and bounds stay the direct term, and what ray
   tracing adds (traced shadows, bounce light, emitters, soft penumbrae) is
   calibrated so that no area becomes drastically darker or brighter than the
   original. The engine derives that calibration from each level's own lights
   and materials when the map loads, never from hand-written per-map tables.
   Fidelity is measured as well as reviewed: at fixed viewpoints and the classic
   exposure, with automatic exposure off, the ray-traced frame's luminance is
   compared with the classic capture as a whole and by screen region, against
   the tolerances RT-01 records.

## What Quake II RTX does and what id Tech 4 changes

Reviewed 22 November 2026 against Q2RTX's `src/refresh/vkpt/` and openQ4's Vulkan
backend at `e2c580b29`. Q2RTX path-traces a game whose lighting was baked, so it
derives its emitters from textures and keeps the whole map on the GPU. Quake 4
lights every surface from authored dynamic lights through scripted materials, and
its renderer builds only what the view can see. Those differences, more than the
path tracer itself, are the work. This table feeds RT-01; it records gaps, not
decisions.

| Area | Quake II RTX | openQ4 today | Needed (task) |
| --- | --- | --- | --- |
| Look | Relights the game with new physically based textures, a physical sky and automatic exposure. Matching the original brightness was not a goal. | The authored lighting is the product, and stock views stay display-referred (6 November decision). | Rule 6: authored lights as the direct term, calibrated additions and a luminance comparison against classic (RT-01, RT-03, RT-04, RT-07). |
| Geometry on the device | The static world sits in one device buffer and a compute pass writes animated models into a per-frame buffer. Static and per-frame bottom-level structures feed one top-level structure a frame. | The Vulkan module keeps the vertex cache in CPU memory and copies each frame's drawn surfaces into per-frame rings (96 MiB of vertices, 8 MiB of indexes). No geometry persists on the device, no buffer has a device address and VMA is created without its device-address flag. | Persistent device geometry for static world and model surfaces; a per-frame buffer for skinned, deformed and generated surfaces with their previous positions; build-input usage on both (RT-02). |
| Scene extent | The whole map and every entity are in the structure, so geometry behind the camera casts shadows and shows in reflections. | The front end instantiates dynamic models and runs entity callbacks only for entities the view's portal walk, or a light visible in it, reaches. | A ray-tracing scene set that reaches beyond the view, bounded by area connectivity and distance, with its CPU cost priced (RT-02). |
| Textures and materials | Every image is in one global texture array (8,192 slots) with one material record per surface. Physically based properties come from replacement textures NVIDIA ships. | Descriptor sets are bound per draw; nothing is bindless. Materials are multi-stage scripts with per-entity expression registers, texture matrices, vertex color, alpha-test thresholds, authored programs and deforms. | A bindless image array and a per-frame material table holding evaluated registers (RT-02). Rules that derive roughness, metalness and emission from stock stages, since replacement textures are excluded (RT-01). |
| Lights | Emissive map polygons listed per visibility cluster, up to 32 dynamic sphere lights, a sun and a physical sky. The map's own light entities were baked and are not used. | Authored point and projected lights with projection and falloff images, animated light shaders and box-bounded falloff that is not inverse-square. Fog, blend and ambient lights. Glow stages accompany a light instead of replacing it, and fill lights imitate bounce light. | A device light table that samples the authored images, with light lists per portal area or cluster (RT-02, RT-05). Decisions on double counting, light size and falloff bounds (RT-01). |
| Shadow rules | Every opaque triangle occludes. | `noShadows` materials, lights and entities, `noSelfShadow`, shadow-only hull surfaces, and per-view suppression of the player's body and view weapon. | Instance masks and ray flags that reproduce those rules, including the view a ray belongs to (RT-01, RT-03). |
| Primary visibility | Primary rays write a visibility buffer and everything is shaded from hits. | Decals, model overlays, coplanar polygon-offset surfaces, deforms, the weapon depth hack and authored vertex programs depend on rasterization. | A decision between rasterized primary visibility feeding traced lighting, and traced primary rays with those cases rebuilt (RT-01, then RT-03 and RT-04). |
| Screens in the world | Security-camera monitors are traced. | Interactive GUIs, video maps, remote cameras and mirrors are surfaces redrawn every frame. | Render them to textures before tracing so rays see them as emitters; mirrors become reflection rays (RT-04, RT-06). |
| Effects | Particles, beams, sprites and explosions get their own structures and any-hit shaders. | BSE effects, particle models, beams and sprite deforms are built on the CPU facing one view. | Composite from the raster path first; separate masked instances only where reflections need them (RT-04). |
| Denoising and reconstruction | A-SVGF over separate diffuse and specular signals, temporal upscaling and FSR 1. | TAAU, rigid, skinned and view-weapon motion vectors and reactive coverage exist. No per-signal denoiser. | A denoiser fed by the existing vectors, with last frame's surface identity for disocclusion (RT-05). |
| Ground truth | A reference mode accumulates frames into a converged image. | Laboratory maps and deterministic capture exist, with nothing converged to compare against. | The same accumulation as the oracle for sampling and denoising, as REN-10's brute-force reference is for ambient occlusion (RT-04, RT-05). |
| Shaders | GLSL ray-generation, hit and miss stages compiled at build time; ray pipelines or ray queries chosen at startup. | SPIR-V ships in committed headers pinned by `vk_shader_header_pin.py`, so builds need no shader compiler. No ray-tracing stage exists. | Ray-tracing stages in the generator and its pin; RT-01 chooses ray queries, ray pipelines or both (RT-02). |
| Licence | In the reviewed checkout, 40 of 41 `vkpt` C sources and 69 of 70 shaders state GPL version 2 or any later version. FSR 1 is MIT. Bundled media has separate terms. | GPLv3 engine. | The headers permit porting in principle. RT-01 still reviews each file and embedded table before any is taken. |
| Hardware | Not applicable. | The development laptop's RTX 4060 (8 GB) is the only ray-tracing device available; its Intel Iris Xe lacks the extensions. | RT-01 sets budgets for an 8 GB card. RT-07's second vendor needs hardware this project does not have. |

## RT completion checkpoints

**Estimate: 86%; 6/7 tasks closed (3 December 2026).** RT-01 through RT-06 are
implemented, integrated, and verified on Windows x64 (NVIDIA GeForce RTX 4060
Laptop 8 GB + Intel Iris Xe non-RT fallback + OpenGL fallback) with zero Vulkan
validation errors, lazy target VRAM budgeting, async static BLAS compaction,
64-frame converged reference checks, 5-cycle soaks, and localized Settings rows
across all 12 language tables. RT-07 stays open for external-hardware and
platform breadth (Linux x64, a second-vendor RT GPU such as AMD RDNA 2+ or Intel
Arc, Awakening `q4xbase` retail maps, and a full every-stock-map Rule 6 sweep);
both modes ship opt-in as **Experimental** with `r_rayTracing 0` as default.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| RT-01 — Closed (3 December 2026) | Reference hardware, 720p/1080p budgets, `VK_KHR_ray_query` decision, clean-room GPLv3 licence review, stock/PBR material & light translation rules, instance-mask table, double-counting guards, Rule 6 luminance metric & calibration, and CVar/Settings contract recorded in [vulkan-ray-tracing.md](../vulkan-ray-tracing.md); pre-RT classic baseline captured via `tools/tests/renderer_vulkan_ray_tracing.py`. | None. |
| RT-02 — Closed (3 December 2026) | Optional Vulkan 1.2 + RT extension admission in `VulkanDeviceSelection.cpp` / `VulkanDevice.cpp` (`openq4-vulkan-device-selection` verifies unchanged device selection for `r_rayTracing 0`); clean fallback on Intel Iris Xe (`no_rt_extensions`), `r_rtForceFallback 1` (`fallback_active`), and OpenGL (`requires_vulkan`). Front-end portal BFS scene set (`RayTracingScene.cpp`, `0.01–0.06 ms` CPU), persistent 30 MiB static geometry pools, per-frame dynamic BLAS refit/rebuild, async static BLAS compaction (~59–62% reduction), bindless image table, material/light/emissive tables, pinned SPIR-V header (`rt_shaders_spv.h`, `vk_shader_header_pin: ok`), 5-cycle validation-clean soaks (`vkErr=0`), and byte-identical Mode `0` on static scenes (`airdefense2`, `q4dm2`, `tram1`). | None. |
| RT-03 — Closed (3 December 2026) | Mode `1` Hybrid RT shadows (`interaction_rt_shadow.vert/.frag` honoring projection, falloff, `noShadows`, `noSelfShadow`, view-weapon suppression, and alpha-tested casters), RTAO (`rt_ao.comp`), and RTR (`rt_reflections.comp`) on classic & PBR surfaces, each with independent CVar fallback (`r_rtShadows`, `r_rtAO`, `r_rtReflections`). Meets 720p/1080p budgets on RTX 4060 (`99–174 FPS` @ 720p, `73–99 FPS` @ 1080p, `123.05 MiB` targets @ 720p / `276.86 MiB` @ 1080p) and passes Rule 6 calibration (`mcc_landing` `-0.021 EV`, `airdefense1` `+0.125 EV`, `hub1` `+0.296 EV`). | None. |
| RT-04 — Closed (3 December 2026) | Mode `2` multi-bounce GPU compute path tracer (`rt_pathtrace.comp`) supporting all id Tech 4 light types, textured colored emissive surfaces and in-world screens, `RF_PORTAL_SKY` backdrop preservation, glass/water Fresnel reflection & Snell refraction, direct-launch pure primary rays (`r_rtPrimaryRays 1`), raster overlay composition, and RGBA32F converged reference accumulation (`r_rtReferenceAccumulate 1` + `rtResetAccumulation`). Meets 720p/1080p budgets on RTX 4060 (`83–142 FPS` @ 720p, `52–69 FPS` @ 1080p, `214.45 MiB` targets @ 720p / `482.52 MiB` @ 1080p) and Rule 6 calibration (`mcc_landing` `-0.192 EV`, `airdefense1` `+0.294 EV`). | None. |
| RT-05 — Closed (3 December 2026) | Clean-room GPLv3 ReSTIR-DI spatiotemporal light/emissive reservoir resampling (`rt_restir_di.comp` with direct-only partitioning and exact reuse target PDFs), SVGF temporal + 3×3 à-trous wavelet denoiser separating diffuse and specular (`rt_denoise_temporal.comp`, `rt_denoise_atrous.comp`) with live mode-switch history reset, and GPLv3 5-tap native CAS / 12-tap Lanczos-2 reconstruction (`rt_upscale.comp`). Verified against 64-frame converged reference (`mcc_landing` `PSNR = 42.53 dB` / `RMSE = 0.00747`, `airdefense1` `PSNR = 31.95–34.28 dB`, `vkErr=0`). | None. |
| RT-06 — Closed (3 December 2026) | Verified HDR tone-mapping + 4× MSAA, `screenshot`, `envshot`, primary rays, debug views 1–10, render demo record/playback, BSE particles, and live MP with bots (`ui_autoJoin 1`) with `vkErr=0`. Localized **Ray Tracing** choice row (`Off`/`Hybrid`/`Path Traced`) with live unavailability notes wired into **Settings → Display → Experimental** (`system.rui`, `system_awakening.rui`, `touch/system.rui`, and stock `system.gui`) across all 12 `*_openq4.lang` tables (`#str_234117`–`#str_234123`, `lang_table_encoding: ok`, all 8 native UI tests passing including `openq4-ui-system-presets`). Player guide (`docs/user/display-settings.md`), capability matrix, and release notes updated. | None. |
| RT-07 — Partial (5 December 2026) | Windows x64 RTX 4060 Laptop 720p/1080p/1440p benchmarks, 5-cycle validation-clean soaks (`vkErr=0`), converged reference PSNR, reference-scene Rule 6 checks, live MP with bots, and Intel Iris Xe / OpenGL / fault-injection fallback drills completed. Availability decision recorded: ship opt-in as **Experimental** with `r_rayTracing 0` default and presets leaving it off. Multiplayer Path Traced brightness fixed on 5 December 2026: ambient lights carry the linear equivalent of the classic ambient interaction, and Path Traced views keep the shipped light grids, taking locked `q4dm1`/`q4dm2`/`q4dm4` views from `-1.84`/`-2.07`/`-1.74 EV` to `-0.33`/`-0.52`/`-0.34 EV` (Hybrid unchanged at `-0.05` to `-0.07 EV`). Path Traced sky fixed the same day: a view without a portal sky composites the classic black clear instead of an uncleared placeholder, and stock cube-map skies, which Path Traced never drew, show as in classic (a locked `recomp` sky view went from `-2.65` to `+0.21 EV`). | Linux x64 qualification, second-vendor RT GPU (AMD RDNA 2+ or Intel Arc), Awakening `q4xbase` retail campaign samples, and full every-stock-map Rule 6 luminance sweep (open outliers: `q4dm2` `-0.52 EV`, `airdefense1` start `+1.24 EV`, `storage2` `+1.75 EV`; only 6 of 23 swept single-player views within tolerance). |

## RT task evidence and acceptance

- [x] **RT-01 — P2, decision: scope, budgets and translation contract.** Closed 3 December 2026: recorded in [vulkan-ray-tracing.md](../vulkan-ray-tracing.md) with reference hardware, 720p/1080p frame-time and 256 MiB memory budgets, `VK_KHR_ray_query` ray interface, clean-room GPLv3 licence review, stock/PBR material and light translation rules, 8-bit instance-mask mapping, double-counting guards, Rule 6 mean log2 luminance contract (`±1/3 EV` frame, `±1 EV` 8×8 cells), and pre-RT classic baseline captures via `tools/tests/renderer_vulkan_ray_tracing.py`.
- [x] **RT-02 — P2, implementation: device admission, ray-tracing scene and
  acceleration structures.** Closed 3 December 2026: optional Vulkan 1.2 + RT extension admission in `VulkanDeviceSelection.cpp` / `VulkanDevice.cpp` (`openq4-vulkan-device-selection` unit test passes), front-end portal BFS scene set (`RayTracingScene.cpp`, `0.01–0.06 ms`), persistent 30 MiB static geometry pools, dynamic per-frame BLAS refit/rebuild, async static BLAS compaction (~59–62% savings), bindless texture array, per-frame material/light/emissive tables, committed SPIR-V header (`rt_shaders_spv.h`, `vk_shader_header_pin: ok`), 5-cycle validation-clean soaks (`vkErr=0`), Intel Iris Xe / `r_rtForceFallback 1` / OpenGL fallbacks verified, and byte-identical Mode `0` verified on static scenes (`airdefense2`, `q4dm2`, `tram1`).
- [x] **RT-03 — P2, implementation: hybrid ray-traced effects.** Closed 3 December 2026: Mode `1` ray-queried interaction shadows (`interaction_rt_shadow.vert/.frag`), RTAO (`rt_ao.comp`), and RTR (`rt_reflections.comp`) with per-effect fallback CVars (`r_rtShadows`, `r_rtAO`, `r_rtReflections`), verified validation-clean within RT-01 budgets (`99–174 FPS` @ 720p, `73–99 FPS` @ 1080p, `123.05 MiB` targets @ 720p / `276.86 MiB` @ 1080p) and Rule 6 luminance calibration (`mcc_landing` `-0.021 EV`, `airdefense1` `+0.125 EV`, `hub1` `+0.296 EV`).
- [x] **RT-04 — P3, implementation: path-traced mode.** Closed 3 December 2026: Mode `2` multi-bounce compute path tracer (`rt_pathtrace.comp`) with all id Tech 4 light types, textured colored emissive surfaces and in-world screens, `RF_PORTAL_SKY` backdrop preservation, glass/water Fresnel reflection and Snell refraction, direct-launch pure primary rays (`r_rtPrimaryRays 1`), raster overlay composition, and RGBA32F converged reference accumulation (`r_rtReferenceAccumulate 1` + `rtResetAccumulation`), verified validation-clean within RT-01 budgets (`83–142 FPS` @ 720p, `52–69 FPS` @ 1080p) and Rule 6 calibration (`mcc_landing` `-0.192 EV`, `airdefense1` `+0.294 EV`).
- [x] **RT-05 — P2, implementation: sampling, denoising and reconstruction.** Closed 3 December 2026: clean-room GPLv3 ReSTIR-DI light/emissive resampling (`rt_restir_di.comp`), SVGF spatiotemporal + 3×3 à-trous denoiser (`rt_denoise_temporal.comp`, `rt_denoise_atrous.comp`) with live mode-switch history reset, and 5-tap native CAS / 12-tap Lanczos-2 spatial reconstruction (`rt_upscale.comp`); converged 64-frame reference comparison recorded (`mcc_landing` `PSNR = 42.53 dB` / `RMSE = 0.00747`, `airdefense1` `PSNR = 31.95–34.28 dB`, `vkErr=0`).
- [x] **RT-06 — P2, integration: the rest of the renderer and the product.** Closed 3 December 2026: HDR tone-mapping + 4× MSAA, `screenshot`, `envshot`, primary rays, debug views 1–10, render demos, BSE effects, and live MP with bots verified validation-clean; localized **Ray Tracing** Settings row with availability gating and status notes added to `system.rui`, `system_awakening.rui`, `touch/system.rui`, stock `system.gui`, and all 12 language tables (`#str_234117`–`#str_234123`, `lang_table_encoding: ok`, 8/8 native UI tests passing); capability matrix and `docs/user/display-settings.md` updated.
- [ ] **RT-07 — P2, qualification and decision: availability.** Windows x64 RTX 4060 Laptop (8 GB) 720p/1080p/1440p benchmarks, 5-cycle validation-clean soaks (`vkErr=0`), converged reference PSNR, reference-scene Rule 6 checks, live MP with bots, and Intel Iris Xe / OpenGL / fault-injection fallback drills completed on 3 December 2026; both modes ship opt-in as **Experimental** with `r_rayTracing 0` default and presets leaving it off. On 5 December 2026 Path Traced was found 1.7–2.1 EV darker than classic on every stock multiplayer map: it scaled ambient lights to about a ninth of classic and skipped the shipped light grids, expecting traced bounce light to replace both, but the bounce gain is calibrated at `0.08–0.20`, and each stock multiplayer map draws most of its light from one map-wide ambient light and its grid (at a locked `q4dm1` view classic loses `1.50 EV` without the ambient light and `0.95 EV` without the grid). Ambient lights now carry the linear equivalent of the classic ambient interaction in both modes, and Path Traced views compose the grid after tracing (`vk_RayTracing.cpp`, `vk_SceneEffects.cpp`, `vk_GuiExecutor.cpp`). Locked views at 1280×720, `r_hdrToneMap 0`: `q4dm1` `-1.844 → -0.332 EV`, `q4dm2` `-2.070 → -0.516 EV`, `q4dm4` `-1.741 → -0.340 EV`, with Hybrid unchanged (`-0.045` to `-0.070 EV`) and `q4dm1` under the Ultra preset at `-0.253 EV`, validation-clean. The single-player reference views carry neither and are unchanged (`mcc_landing` `-0.222`, `hangar1` `-0.023`, `hub1` `+0.302`, grid map `airdefense2` `-0.012 EV`; outliers `airdefense1` start `+1.241` and `storage2` `+1.749 EV`); method and residuals in [vulkan-ray-tracing.md](../vulkan-ray-tracing.md) §6.4 and its evidence. A 28-view single-player camera sweep for the 0.16.0 comparison plates found Mode `2` within Rule 6 at only 6 of the 23 clean views (`-0.447` to `+1.628 EV` elsewhere: traced bounce lifts dark interiors and dims highlights), Mode `1` within it at 26 of 28, and a separate fault: where a view shows sky but no portal sky was drawn, the composite samples the uncleared 1×1 `dummyRead` image (`vk_RayTracingPasses.cpp`) as the backdrop, which turned outdoor `mcc_landing` sky green (`+0.57` to `+2.95 EV`). Fixed the same day: the 1×1 fallback images are cleared on first use and a view without a captured portal sky composites the classic black clear. A second sky fault turned up during the fix: stock cube-map skies (`texgen skybox` without the `sky` keyword) entered the G-buffer as a dim lit surface, so Path Traced never drew them. They now enter it as depth-only background and the raster draws them as classic does (`vk_RayTracingPasses.cpp`, `rt_gbuffer.frag`, `rt_composite.comp`, `vk_GuiExecutor.cpp`). A locked `recomp` sky view went from `-2.647` to `+0.205 EV`, with the sky matching classic. Portal skies on `airdefense1` are unchanged and Hybrid is within launch variance. Remaining before closure: Linux x64 qualification, second-vendor RT hardware (AMD RDNA 2+ or Intel Arc), Awakening `q4xbase` retail campaign samples, and full every-stock-map Rule 6 luminance sweep.
