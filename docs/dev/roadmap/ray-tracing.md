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

**Estimate: 0%; 0/7 tasks closed (22 November 2026).** Scope and a gap review
only; no ray-tracing code exists. The Vulkan 1.3 device baseline, motion vectors,
TAAU, HDR scene targets and GPU skinning compute paths are existing dependencies,
not credited RT progress.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| RT-01 — Decision pending | Product rules, mode CVar and capability gate proposed. Gap review against Q2RTX and the Vulkan backend recorded (22 November). | Reference hardware and budgets, Q2RTX/SDK licence review, material/light translation rules, the primary-visibility, double-counting and ray-interface decisions, rule 6's luminance measure, tolerances and load-time calibration, Settings contract and reference scenes. |
| RT-02 — Not started | Vulkan 1.3 baseline with VMA exists; descriptor indexing and buffer device addresses are enabled but unused. | Extension admission and fallback; persistent device geometry, a bindless image array, material and light tables and a scene set beyond the view; BLAS/TLAS for world, entities, skinned and deformed surfaces; memory budgets and lifetime across map change, restart and device loss. |
| RT-03 — Not started | Shadow maps, stencil shadows and SSAO provide the rasterized references. | Ray-traced shadows for interaction lights, ambient occlusion and reflections on the raster frame, each with its own fallback. |
| RT-04 — Not started | Specified only. | Path-traced mode: id Tech 4 lights and derived emitters, sky, indirect bounces, translucency, water and glass, in-world screens as textures, raster overlays for GUIs, particles and the view weapon, and a converged reference mode. |
| RT-05 — Not started | TAAU, motion vectors and reactive coverage exist. | Light sampling, temporal and spatial denoising checked against the converged reference, reconstruction with TAAU and dynamic resolution, and an open upscaler. |
| RT-06 — Not started | Specified only. | Captures, HDR, subviews and mirrors, VR stereo, render demos, BSE, MP and the Settings UI in all language tables. |
| RT-07 — Not started | Specified only. | Budgets on reference hardware from at least two vendors, the luminance comparison on every stock map, image review against classic, SP/Awakening/MP coverage, Linux, soaks and the availability decision. |

## RT task evidence and acceptance

- [ ] **RT-01 — P2, decision: scope, budgets and translation contract.** Choose
  the reference ray-tracing hardware (at least one NVIDIA RTX device and one AMD
  RDNA 2 or later or Intel Arc device), the reference SP and MP scenes and the
  frame-time budget for each mode at declared resolutions. Record the minimum
  extension and feature set. Review Q2RTX and every candidate SDK for licence
  compatibility and record what may be ported, what must be reimplemented and
  the credits owed. Define the rules that translate stock content: interaction
  stages (diffuse, bump, specular) to a physically based approximation, light
  shaders with projection and falloff images, fog and blend lights, `noShadows`
  and suppression flags, alpha-tested and translucent stages, additive and glow
  stages as emitters, and the sky. Decide what the
  [gap review](#what-quake-ii-rtx-does-and-what-id-tech-4-changes) leaves open:
  rasterized or traced primary visibility; ray queries, ray pipelines or both;
  how a glow surface and the light beside it, and fill and ambient lights, avoid
  double counting once bounce light is traced; whether lights gain a size for
  soft shadows while keeping their authored bounds; and how shadow flags and
  per-view suppression map to instance masks. Budgets assume the 8 GB reference
  card. Define rule 6's fidelity measure: the reference viewpoints for each map,
  the statistic (proposed: mean log luminance of the frame and of each cell of
  an 8 by 8 grid), the tolerances (proposed: the frame within a third of a stop
  and every cell within one stop of classic, each exception recorded with its
  cause) and the load-time calibration that keeps bounce light and emitters
  inside them. Define the CVar and Settings contract and
  where hybrid effects replace rather than add to raster ones. Close when the
  contract is recorded in a ray-tracing reference doc and the reference scenes
  have classic captures.
- [ ] **RT-02 — P2, implementation: device admission, ray-tracing scene and
  acceleration structures.** Admit the RT-01 extensions without changing device
  choice for `r_rayTracing 0`, and fall back cleanly when any step fails. Keep
  static world and model geometry in persistent device buffers with device
  addresses, and write skinned, deformed and generated surfaces, with their
  previous positions, to a per-frame buffer. Publish every loaded image through
  one bindless array, and each frame a material table of evaluated registers and
  a light table. Build a scene set that reaches beyond the view, bounded by area
  connectivity and distance, which instantiates off-screen dynamic models
  without changing game state. Ray-tracing shader stages join the committed
  SPIR-V headers and their pin. Build bottom-level
  structures for the world (per area or per model), static and moving entities,
  skinned meshes (reusing the GPU skinning compute output, or CPU-skinned
  vertices when it refuses) and deformed or animated surfaces, with refit or
  rebuild chosen per surface, and a top-level structure per view. Bound memory
  with compaction and budgets reported through VK-06's resource counters.
  Structures survive or rebuild correctly across map change, `vid_restart`,
  renderer reload and device loss. Gate: the stock maps build without failures
  or leaks across a five-cycle soak, the scene set's CPU time and device memory
  are reported per map, and `r_rayTracing 0` captures stay byte-identical.
- [ ] **RT-03 — P2, implementation: hybrid ray-traced effects.** In mode `1`,
  using ray queries from the rasterized frame: ray-traced shadows for
  interaction lights that honor light projection, falloff, shadow flags,
  per-view suppression of the player's body and view weapon, and alpha-tested
  casters; ray-traced ambient occlusion; and reflections on
  surfaces the RT-01 rules mark reflective, including authored PBR materials.
  Each effect has a developer CVar and falls back to its raster equivalent.
  Gate: the reference scenes show no missing, detached or light-leaking shadows
  against the classic reference, view-weapon and subview cases included, within
  the RT-01 budget, and every reference viewpoint stays inside the RT-01
  luminance tolerances.
- [ ] **RT-04 — P3, implementation: path-traced mode.** In mode `2`, replace
  rasterized lighting with a path tracer in the manner of Q2RTX: primary
  visibility, direct light from every id Tech 4 light type and from derived
  emissive surfaces, sky and environment light, a bounded number of indirect
  bounces, and refraction and reflection through glass, water and other
  translucent materials. Material expressions, scrolling and animated stages
  and remote-camera textures evaluate as in the raster path. Interactive GUIs,
  video maps and remote cameras render to textures before tracing, so they
  light the scene and show in reflections. Full-screen GUIs, BSE
  particles, decals, the view weapon's depth hack and post effects that the
  path tracer cannot own are composited from the raster path with correct
  depth. A reference mode accumulates frames into a converged image for
  comparison. Gate: every stock SP and MP map renders without missing surfaces,
  black materials or uncovered pixels on the reference hardware, the
  reference mode converges on the reference scenes, and every reference
  viewpoint stays inside the RT-01 luminance tolerances.
- [ ] **RT-05 — P2, implementation: sampling, denoising and reconstruction.**
  Importance sampling for many lights and emitters (for example a ReSTIR-style
  reservoir scheme), a temporal and spatial denoiser that separates direct,
  indirect and specular signals, and reconstruction through the existing TAAU,
  motion vectors and dynamic resolution. Provide at least one upscaler with a
  GPLv3-compatible licence; vendor upscalers remain optional decisions. Gate:
  the reference scenes meet the RT-01 budget without visible smearing, ghosting
  on moving actors and the view weapon, or fireflies, in windowed review at play
  speed, and the denoised image's difference from RT-04's converged reference is
  recorded for each scene.
- [ ] **RT-06 — P2, integration: the rest of the renderer and the product.**
  Screenshots, `envshot`, tiled and multisampled captures (VK-07), HDR output
  and exposure (VK-05, VK-08), mirrors and remote cameras, VR stereo with per-eye cost
  (VR-01), render demos and capture determinism, BSE effects, light-grid packs
  and multiplayer views work in each mode or fall back explicitly. Settings rows
  follow the [UI visual design](../ui-visual-design.md), use `#str_*` entries in
  every language table and report why a mode is unavailable. The capability
  matrix and player documentation describe the modes and their requirements.
- [ ] **RT-07 — P2, qualification and decision: availability.** On the RT-01
  reference hardware, under Windows x64 and Linux x64, run the FPS suite, the
  reference scenes, stock SP progression samples including Awakening `q4xbase`,
  MP with bots, and a long-session soak in each mode. Run the rule 6 luminance
  comparison on every stock map and review images against classic at play
  speed. Decide whether each mode is offered as experimental or
  supported, and whether any preset enables mode `1`; `0` stays the default and
  a supported fallback. Update the capability matrix, platform support and
  release notes with the decision.
