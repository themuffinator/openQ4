# Vulkan Ray Tracing Reference Contract (RT-01)

> **Development status:** This document records the authoritative RT-01 design,
> budget, licence, translation, fidelity, governance, and Settings contract for
> openQ4's Vulkan ray-tracing implementation (`RT-01` through `RT-14`). See
> [roadmap/ray-tracing.md](roadmap/ray-tracing.md) for current checkpoints and
> evidence.

---

## 1. Product Rules & Scope

openQ4's Vulkan ray-tracing system implements two opt-in rendering modes on top
of the Vulkan 1.3 renderer, controlled exclusively by the archived CVar
`r_rayTracing`:

| `r_rayTracing` | Mode | Summary |
| ---: | --- | --- |
| `0` (default) | **Off** | Unchanged rasterized Vulkan renderer. Allocates zero ray-tracing resources, dispatches zero ray-tracing work, and produces byte-identical captures. |
| `1` | **Hybrid** | Rasterized primary visibility and shading augmented by ray-queried shadows, ray-traced ambient occlusion (RTAO), and ray-traced reflections (RTR). |
| `2` | **Path Traced** | Full GPU compute path tracer with direct light from all id Tech 4 light types and derived emissive surfaces, multi-bounce indirect GI, glass/water reflection and refraction, ReSTIR-DI light sampling, SVGF spatiotemporal denoising, and rasterized overlay composition. |

Core invariants:

1. **Zero regression at `r_rayTracing 0`.** Device selection order does not
   change for `r_rayTracing 0`. Devices lacking ray-tracing extensions (such as
   Intel Iris Xe, MoltenVK, or mobile GPUs) continue running the Vulkan renderer
   normally and report ray tracing as unavailable with a specific reason string.
2. **Stock assets only.** All roughness, metalness, emission, translucency,
   cutout, and light parameters are derived from shipped Quake 4 materials,
   light shaders, and textures by deterministic engine rules. Authored PBR
   materials (`pbr { ... }`) retain their authored properties. No per-map
   hand-tuned tables or replacement assets are permitted.
3. **Presentation only.** Ray tracing never modifies simulation, collision,
   entity state, network protocol, pure checks, saves, or demo playback.
4. **Capability-gated and recoverable.** Missing extensions, allocation
   failures, memory budget exhaustion, or runtime errors fall back cleanly to
   the rasterized Vulkan path for that session with one diagnostic warning line.
5. **Faithful to authored lighting (Rule 6).** Every map preserves its authored
   readability and mood within the measured luminance contract in Section 7.

---

## 2. Reference Hardware & Frame-Time / Memory Budgets

### 2.1 Reference Hardware

- **Primary local reference GPU:** NVIDIA GeForce RTX 4060 Laptop GPU (8 GB
  VRAM, Ada Lovelace RT cores, Vulkan 1.4, Windows x64).
- **Non-RT fallback reference GPU:** Intel Iris Xe Graphics (integrated,
  Vulkan 1.3, no RT extensions, Windows x64).
- **Target second-vendor qualification class (RT-07):** AMD Radeon RX 6600+
  (RDNA 2+) or Intel Arc A-series/B-series (8 GB+ VRAM) on Windows x64 and
  Linux x64 (RADV / ANV / NVIDIA proprietary).

### 2.2 Reference Scenes

The RT reference scene suite reuses openQ4's established stock campaign and
multiplayer validation maps:

| Scene | Map | Lighting & Geometry Characteristics |
| --- | --- | --- |
| Air Defense 1 | `game/airdefense1` | Exterior dusk sky, portal sky, large terrain/structures, dynamic weapons, vehicles, particles |
| Air Defense 2 | `game/airdefense2` | Exterior/interior transitions, projected lights, shadow casters |
| Storage 1 | `game/storage1` | Tight interior corridors, strong point/projected lights, emissive fixtures, grates/cutouts |
| Storage 2 | `game/storage2` | Multi-level industrial bay, moving machinery, metallic surfaces |
| Medlabs | `game/medlabs` | Clean bright medical bays, glass panels, glowing monitors/in-world GUIs, stroggification set pieces |
| MCC Landing | `game/mcc_landing` | Ship bay, glossy metallic floors, animated characters, wide area visibility |
| Tram 1 | `game/tram1` | Moving tram vehicle, dynamic moving lights, interior/exterior shafts |
| Q4DM1 | `mp/q4dm1` | Competitive multiplayer arena with bots, glow panels, high-contrast lighting |

### 2.3 Frame-Time Budgets (RTX 4060 Laptop, 8 GB)

All budgets assume the 8 GB reference GPU at 1280×720 (`bordered-window-1280x720-v1`
qualification contract) and 1920×1080 native (or internal 67–75% scale with
TAAU / RT spatial-temporal upscaler):

| Mode | Resolution | GPU Frame Budget (p95 / p99) | CPU Scene-Set Overhead |
| --- | --- | ---: | ---: |
| Mode `0` (Classic Vulkan) | 1280×720 | ≤ 20.0 ms / 28.0 ms (existing contract) | 0.0 ms |
| Mode `1` (Hybrid RT) | 1280×720 | ≤ 16.67 ms / 22.0 ms (60 fps class) | ≤ 2.0 ms |
| Mode `1` (Hybrid RT) | 1920×1080 | ≤ 22.0 ms / 28.0 ms | ≤ 2.0 ms |
| Mode `2` (Path Traced, 1 spp + SVGF + ReSTIR) | 1280×720 | ≤ 25.0 ms / 33.3 ms (30–40+ fps class) | ≤ 2.5 ms |
| Mode `2` (Path Traced, 70% scale + upscale) | 1920×1080 | ≤ 28.0 ms / 36.0 ms | ≤ 2.5 ms |

### 2.4 Device Memory Budget (8 GB Card)

- **Default RT memory ceiling (`r_rtMemoryBudgetMB`):** `256 MiB` total across
  BLAS buffers (post-compaction), TLAS buffers, scratch buffers, persistent RT
  geometry buffers, per-frame dynamic geometry/history buffers, and denoiser /
  reservoir images.
- **Compaction:** All static world and static model BLASes build with
  `VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR` and compact using
  `VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR` once the build
  frame fence completes, typically saving 40–55% of static AS memory.
- **LRU eviction:** Unused cached BLAS entries are retired behind frame fences
  when approaching the budget ceiling. All live counts and bytes are reported in
  `gfxInfo`, `rendererVulkanMemoryInfo`, and `rendererVulkanRTInfo`.

---

## 3. Minimum Vulkan Extensions, Features & Ray-Interface Decision

### 3.1 Ray-Interface Decision: `VK_KHR_ray_query`

openQ4 standardizes both Mode `1` (Hybrid) and Mode `2` (Path Traced) on
**`VK_KHR_ray_query`** executed from fragment shaders (hybrid shadows) and
compute shaders (RTAO, RTR, full path tracer, ReSTIR-DI, SVGF):

- **Single shader execution model:** No Shader Binding Tables (SBT), no
  `VK_KHR_pipeline_library`, no per-material hit-group explosion for Quake 4's
  multi-stage scripted materials.
- **Broad vendor compatibility & performance:** Supported across NVIDIA RTX,
  AMD RDNA 2/3/4, Intel Arc, and Mesa RADV/ANV without SBT indirection overhead.
- **Clean SPIR-V pinning:** Compiles cleanly through `glslangValidator -V
  --target-env vulkan1.3` into committed `src/renderer/Vulkan/shaders/rt_shaders_spv.h`,
  verified by `tools/tests/vk_shader_header_pin.py`.

### 3.2 Required Device Extensions & Features

All RT extensions are **strictly optional** at device admission:

- **Required for RT admission (Mode 1 and Mode 2):**
  - Vulkan 1.3 core baseline (already required by openQ4's Vulkan module)
  - Vulkan 1.2 features:
    - `bufferDeviceAddress` (with `VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT`)
    - `descriptorIndexing` + `runtimeDescriptorArray` +
      `descriptorBindingPartiallyBound` +
      `descriptorBindingSampledImageUpdateAfterBind` +
      `shaderSampledImageArrayNonUniformIndexing`
    - `scalarBlockLayout`
  - Device extensions:
    - `VK_KHR_acceleration_structure` (feature `accelerationStructure`)
    - `VK_KHR_deferred_host_operations`
    - `VK_KHR_ray_query` (feature `rayQuery`)
- **Optional diagnostic/optimization extensions (queried and logged, never required):**
  - `VK_KHR_ray_tracing_maintenance1`
  - `VK_KHR_ray_tracing_position_fetch`
  - `VK_KHR_ray_tracing_pipeline` (reported in diagnostics only)

---

## 4. Clean-Room Licence Review (Rule 5)

All ray-tracing C++ and GLSL code in openQ4 is **original, first-party GPLv3
code** authored directly for openQ4. No third-party proprietary or
incompatible SDKs are linked or vendored:

| Component | Algorithm / Reference | Licence Status |
| --- | --- | --- |
| Acceleration structures, BLAS compaction, scene set | Vulkan KHR specification | First-party GPLv3 |
| Direct light importance sampling (RT-05) | Resampled Importance Sampling / ReSTIR-DI (Bitterli et al., SIGGRAPH 2020) | Clean-room first-party GPLv3 |
| Spatiotemporal denoiser (RT-05) | Spatiotemporal Variance-Guided Filtering / à-trous wavelet (Schied et al., HPG 2017) | Clean-room first-party GPLv3 |
| Microfacet BRDF & GGX VNDF sampling | Heitz (JCGT 2018) / Walter et al. (EGSR 2007) | Clean-room first-party GPLv3 |
| Spatial-temporal upscaler (RT-05) | Edge-directed Lanczos-2 directional reconstruction + contrast-adaptive sharpening, paired with openQ4's existing TAAU | Clean-room first-party GPLv3 |
| Vendor upscalers / denoisers (DLSS, FSR 2/3, XeSS, NRD) | Deferred — not included | Optional future decision |

Architectural comparison lessons were drawn from Quake II RTX's design review
(recorded in `docs/dev/roadmap/ray-tracing.md`) without copying Q2RTX source
files.

---

## 5. Primary Visibility & Pipeline Ownership Decisions

### 5.1 Mode 1 (Hybrid RT — `r_rayTracing 1`)

- **Primary visibility:** Existing rasterized depth fill and interaction/ambient
  passes own primary visibility, preserving 100% parity for decals, model
  overlays, coplanar polygon-offset surfaces, vertex deforms, and view-weapon
  depth hack.
- **Where Hybrid RT replaces vs. adds to raster passes:**
  - **RT Shadows (`r_rtShadows 1`):** Replaces shadow maps and stencil shadow
    volumes for every shadow-casting interaction light by tracing `rayQueryEXT`
    rays inside the RT-shadowed interaction fragment shader (bound on descriptor
    set 7). Lights that disable shadows (`noShadows`) or fail RT admission keep
    their exact raster behavior.
  - **RTAO (`r_rtAO 1`):** Replaces screen-space SSAO/HBAO/GTAO when active,
    writing into the same occlusion field consumed by classic ambient and native
    PBR indirect lighting.
  - **RTR (`r_rtReflections 1`):** Adds energy-conserving ray-traced specular
    reflections on reflective surfaces (derived from specular intensity/material
    surface type or authored PBR metallic/roughness) via a screen-space G-buffer
    built during the view, spatiotemporally denoised and composited prior to
    post-process bloom/tone-mapping.

### 5.2 Mode 2 (Path Traced — `r_rayTracing 2`)

- **Default primary visibility (`r_rtPrimaryRays 0`):** Rasterized G-buffer
  captures exact world position, geometric & shaded world normal, albedo,
  roughness, metalness, emissive radiance, translucent/glass/water flags,
  surface/entity ID, and motion vectors — guaranteeing zero missing decals,
  coplanar overlays, vertex deforms, or view-weapon depth-hack artifacts.
- **Pure primary-ray option (`r_rtPrimaryRays 1`):** Traces camera primary rays
  directly through the TLAS (excluding the view-weapon mask on non-weapon rays)
  for diagnostics, glass refraction verification, and reference accumulation.
- **Raster overlay composition:** Full-screen GUIs/HUD, BSE particles, additive
  sprites/beams, volumetric fog, and `SS_POST_PROCESS` materials composite over
  the path-traced frame using the matching depth buffer.
- **Converged reference mode (`r_rtReferenceAccumulate 1`):** Disables spatial
  denoising and accumulates unbiased multi-frame samples into an RGBA32F
  running-average buffer while the camera is static (resetting automatically on
  camera motion or via the `rtResetAccumulation` console command).

---

## 6. Stock Asset Translation Rules (Rule 2)

### 6.1 Surface Materials (`idMaterial`)

For every surface admitted to the RT material table:

1. **Authored PBR materials (`HasPBR()`):**
   - `albedo` = `albedoMap` (sRGB→linear) × diffuse tint
   - `normal` = `normalMap` decoded per `normalFormat` (`tangentXYZ`,
     `tangentRG`, or `quake4AGB`)
   - `roughness`, `metallic`, `ao` = ORM or separate maps × scalar factors
     (roughness clamped to `[0.045, 1.0]`)
   - `emissive` = `emissiveMap` × evaluated `emissiveColor` registers
2. **Stock Quake 4 interaction materials (`SL_BUMP`, `SL_DIFFUSE`, `SL_SPECULAR`):**
   - `albedo` = first active `SL_DIFFUSE` image × evaluated stage RGBA
   - `normal` = first active `SL_BUMP` image decoded with Quake 4 RXGB/AGB
     (`normal.x = sample.a * 2 - 1`, `normal.y = sample.g * 2 - 1`,
     `normal.z = sqrt(max(0, 1 - x^2 - y^2))` or `sample.b * 2 - 1`)
   - `specular` = first active `SL_SPECULAR` image × evaluated stage RGBA
   - **Derived roughness & metalness (content-free deterministic rule):**
     - `specLum = dot(specColor * avgSpecTex, (0.2126, 0.7152, 0.0722))`
     - Base roughness from specular strength & material surface type:
       - Glass / water / liquid surfaces: `roughness = 0.06`, `IOR = 1.48` (glass) / `1.333` (water)
       - Metal (`SURFTYPE_METAL` or high chromatic specular): classic (non-PBR) stock metal textures author full diffuse albedo, so derived `metallic` is capped to `[0.12, 0.30]` (`0.24` without a specular stage) so `(1 - metallic)` does not crush classic walls in Mode `2`, with `roughness = clamp(0.65 - specLum * 0.45, 0.14, 0.75)`. Authored PBR materials keep their exact `metallic` unmodified.
       - Stone / concrete / flesh / matte: `metallic = 0.0`, `roughness = clamp(0.88 - specLum * 0.45, 0.25, 0.92)`
   - **Hybrid reflection eligibility:** A surface receives RTR when
     `(1.0 - roughness) >= 0.25` OR `metallic >= 0.25` OR `isGlassOrWater` OR
     `isMirror`.
3. **Derived emissive stages:**
   - Active `SL_AMBIENT` stages with additive blend (`GLS_SRCBLEND_ONE` +
     `GLS_DSTBLEND_ONE` or `GLS_SRCBLEND_SRC_ALPHA` + `GLS_DSTBLEND_ONE`),
     unlit bright stages on surfaces without diffuse interaction stages, or
     in-world GUI/video/remote-camera surfaces (`surfaceGuiSpace` /
     `entityGui` / `cinematic`) populate `emissiveTexIdx` and evaluated
     `emissiveColor`.
   - A stage that writes no colour (`maskcolor`, `GLS_COLORMASK`) is never
     emissive. It only writes destination alpha for a later
     `blend GL_DST_ALPHA, GL_ONE` stage, and its `makealpha()` image has white
     RGB. Ambient stages are ordered before a material's diffuse stage, so it
     would otherwise pass as an unlit stage on a surface without diffuse.
     Since 9 December 2026 Mode `2` replays active `maskcolor` + `GL_DST_ALPHA` /
     `GL_ONE_MINUS_DST_ALPHA` overlay stage pairs over the composited color &
     intact depth buffer during pre-fog pass `0` (`vk_GuiExecutor.cpp`), and
     retains pre-fog `MC_TRANSLUCENT` / `DFRM_FLARE` / sprite surfaces skipped
     by the opaque G-buffer, restoring all 171 stock `maskcolor` overlays
     (`*_to_smolder` ember glows, marine helmet visor reflections, grunt glows,
     pickup rings) and `sort far` light flares (`textures/flares/flare_*`)
     with zero white blowout and zero double-counting.
4. **Alpha-tested cutouts & translucency:**
   - Materials with `hasAlphaTest` mark their BLAS geometry non-opaque and set
     `alphaTestThreshold` in `rtMaterialRecord_t` (evaluated via bindless
     texture lookup during `rayQueryProceedEXT`).
   - Translucent materials (`coverage == MC_TRANSLUCENT`, `SS_MEDIUM`..`SS_NEAREST`,
     glass, water) receive instance mask bit `RT_MASK_TRANSLUCENT` (`0x08`) so
     opaque shadow rays bypass them while reflection/path/refraction rays shade
     transmission and Fresnel reflection.
5. **Sky & Portal Sky:**
   - Materials with `IsPortalSky()` or `MF_SKY` / cubemap sky stages contribute
     sky radiance on miss rays (sampled from the active sky cubemap or procedural
     calibrated ambient sky gradient when no cubemap stage is present). Sky
     domes stay out of the BLAS (`VK_RayTracing_MaterialIsSky`, the same test
     as primary visibility below), so a ray that leaves the level misses and
     samples the sky cubemap (`RT_SampleSky`; a `texgen wobblesky` cube counts)
     instead of hitting the dome, and the dome never blocks a shadow ray.
   - Primary visibility (the G-buffer both modes share): a portal sky stays out
     of the G-buffer, and the Mode `2` composite shows the portal-sky view
     captured behind the main view. Sky materials (`VK_RayTracing_MaterialIsSky`:
     the `sky` keyword, or the `texgen skybox` / `texgen wobblesky` cube stage
     stock Quake 4 skies use without that keyword) enter the G-buffer with the
     cleared "no surface" values and keep only their depth, so they still hide
     what lies behind them. The raster draws them as classic does, over the
     composite in Mode `2`. A Mode `2` pixel with no surface and no captured
     portal sky composites the classic black clear.

### 6.2 Lights (`viewLight_t` / `idRenderLightLocal`)

Every active light in the ray-tracing scene set is uploaded to `rtLightRecord_t`:

- **Light types:** Point (`pointLight`), projected (`!pointLight && !parallel`),
  parallel (`parallel`), ambient (`lightShader->IsAmbientLight()`). Fog and blend
  lights stay rasterized in their existing passes (never double-counted as direct
  path-traced emitters).
- **Authored projection & falloff preserved:** Each light record stores its exact
  `lightProject[4]` planes, `falloffTexIdx`, `projectionTexIdx` (bindless),
  evaluated per-frame light stage RGB × `r_lightScale`, bounding `lightRadius`
  and `globalLightOrigin`.
- **Soft shadow emitter radius:** Authored point/projected lights gain a bounded
  virtual emitter radius `r = clamp(minRadius * 0.035, 1.5, 12.0) * r_rtLightRadius`
  (default `r_rtLightRadius 1.0`; `0.0` produces exact crisp point shadows) while
  strictly preserving each light's authored box-bounded falloff so light never
  leaks beyond its authored volume.
- **Sun lights and shadow casters bounded by the light box (RT-07):** classic
  shadows a point or parallel light only from geometry inside the light's own
  box. Stencil volumes come from the surfaces that interact with the light, and
  dmap clips prelight shadows to it. A parallel light comes from
  `origin + normalize(light_center) * 100000`, and many point lights put their
  `light_center` outside their box. On these sun lights a wall, ceiling or cliff
  between the box and the faraway source never darkens the box. Every shadow ray
  toward a point or parallel light therefore stops where it leaves the light's
  box (`RT_LightVolumeShadowTMax` in `rt_common.glsl`). Point lights map the box
  affinely (the `q` row is the constant 1), so the exit is a slab test on the
  `s`, `t` and falloff planes. Hybrid shadow draws carry the same planes in
  their shadow block. A parallel ray no longer stops at a fixed 4096 units: it
  runs to the box exit, so a sun box wider than that (`hangar2`'s
  `light_8020` spans 2432×5088×2608) keeps its far casters. A projected light's
  source is the apex of its convex frustum, and its rays are unchanged. In the
  stock `.map` sources, 50 of the 63 maps have a shadowed light of either kind.
- **Off-screen shadow casters of the view (RT-07):** classic brings an entity
  into the view when it casts a shadow into the view, and a visible world area
  draws only its surfaces inside the view frustum. The ray-tracing scene set used
  to take only the drawn surfaces of these view entities, while its off-screen
  walk skipped them as already instantiated. Overhead rocks, roofs and walls that
  shadow the view from outside the frame, which is where a sun's casters
  usually are, were missing, so sun patches came out larger and hard-edged. At a
  locked `q4dm9` view the overhanging `dm6rockwall1b.lwo` rock wall never
  reached the scene. `R_RayTracing_BuildSceneSet` now adds every view entity's
  undrawn static surfaces, matched against the draw list by entity and geometry.
  An animated entity is added only when the view draws none of its surfaces (a
  shadow-only caster), because a drawn skinned surface can be a per-view copy.
- **Invisible shadow-only brushes (`textures/common/shadow`, `shadow2`) (RT-07, 9 December 2026):**
  25 stock Quake 4 `.proc` maps embed invisible shadow-proxy surfaces
  (`!IsDrawn() && SurfaceCastsShadow()`) in `_area*` to shape shadows around
  structural girders and hoods (e.g. `airdefense2.proc`'s four 45-degree
  overhead girder blockers). `RayTracingScene.cpp` now retains shadow-only
  surfaces, `vk_RayTracing.cpp` tags them `RT_MAT_SHADOW_ONLY` as non-opaque
  BLAS/TLAS candidates, and `rt_common.glsl` rejects them in
  `RT_AlphaTestPasses` (invisible to primary, reflection, GI and RTAO rays)
  while accepting them in `RT_ShadowCandidateHits` (opaque to shadow rays).
- **Off-screen light isolation (RT-07, 9 December 2026):** beyond-view
  `extraLights` and `viewLights` with zero visible interactions are tagged
  `RT_LIGHT_OFFSCREEN` (`vk_RayTracing.cpp`). Primary surface direct lighting
  in `rt_pathtrace.comp` and `rt_restir_di.comp` skips `RT_LIGHT_OFFSCREEN`
  lights so adjacent-room `noshadows=1` lights never leak through solid walls
  or closed visportals, while secondary bounce hits and reflections keep them.

### 6.3 Shadow Flags & Instance Masks

The 8-bit TLAS `instanceCustomIndex` + `mask` maps id Tech 4's exact visibility
and shadow rules:

| Bit | Constant | Geometry Role | Shadow Rays | AO Rays | Primary / Reflection / GI Rays |
| ---: | --- | --- | :---: | :---: | :---: |
| `0x01` | `RT_MASK_WORLD_OPAQUE` | World BSP & static opaque props | Yes | Yes | Yes |
| `0x02` | `RT_MASK_ALPHA_TEST` | Perforated/grate alpha-tested casters | Yes (any-hit) | Yes (any-hit) | Yes (any-hit) |
| `0x04` | `RT_MASK_DYNAMIC_ENTITY` | Moving/skinned entities | Yes* | Yes | Yes |
| `0x08` | `RT_MASK_TRANSLUCENT` | Glass, water, translucent surfaces | No | No | Yes (transmission/reflect) |
| `0x10` | `RT_MASK_PLAYER_BODY` | `suppressSurfaceInViewID == viewId` | Yes | No | Reflections/GI only |
| `0x20` | `RT_MASK_VIEW_WEAPON` | `allowSurfaceInViewID == viewId` / `weaponDepthHack` | No | No | Primary only |
| `0x40` | `RT_MASK_EMISSIVE` | Glow panels, monitors, light fixtures | No (unless solid) | Yes | Yes |
| `0x80` | `RT_MASK_NO_SHADOW` | `noShadows` materials/entities | No | No | Yes |

*For `localInteractions` and `noSelfShadow` receivers, ray queries reject hits
tagged `RT_INST_NO_SELF_SHADOW` (via `RT_SHADOW_SKIP_NOSELF_BIT`) plus the
receiver's own non-world entity ID when applicable; world `_area*` surfaces
never exclude their entire BSP portal area by entity ID so ordinary world walls
still shadow `MF_NOSELFSHADOW` world surfaces.*

### 6.4 Double-Counting Prevention

1. **Emissive fixtures beside authored lights:** During per-frame emitter
   collection, any emissive surface whose world centroid falls within an active
   authored point/projected light's inner volume has its bounce-emitting power
   attenuated (`0.25×` indirect emission weight) while keeping 100% direct
   visible self-illumination on screen — preventing double lighting from a
   lamp mesh plus its companion point light.
2. **Ambient / fill lights vs. indirect bounce:** Ambient lights
   (`IsAmbientLight()`) carry the linear equivalent of the classic ambient
   interaction in both modes: `pow(color * r_lightScale * 0.780, 2.2)`, where
   `0.780` is the response of the quantized constant ambient vector
   (`tr.ambientLightVector`) on an unbumped surface, with `ambientCarry = 1.0`.
   Instead, the map's ambient-to-direct energy ratio lowers `indirectGain`
   (`0.16 - 0.06 * ratio`, clamped `[0.08, 0.20]`), so the traced bounce is
   what yields to the fill light. Until 5 December 2026 Mode `2` scaled ambient
   lights to about a ninth of classic (`0.42` before the `2.2` power, then
   `ambientCarry 0.45`), expecting traced bounce light to make up the rest; at
   the calibrated gain it adds a few percent, so every stock multiplayer map,
   each lit mostly by one map-wide `ambientLight_nofall`, rendered 1.5 EV
   darker than classic (RT-07).
3. **Baked light grids:** Both modes keep the shipped baked light grids
   (`r_useLightGrid 1`), as classic does. Mode `1` draws them through the
   normal raster passes. A Mode `2` view composes them after the path tracer: a
   display-referred frame runs the light-grid pass alone of the pre-fog scene
   effects (`VK_SceneEffects_DrawPathTracedPreFog`), and a linear HDR view
   (`r_pbrLinearScene 1`) draws the prepared baked diffuse of its classic
   receivers in the pre-fog walk. Native PBR receivers keep no grid in Mode
   `2`, because their baked draw carries environment specular the path tracer
   already traces. Mode `2` had treated the grid as superseded by traced
   bounce light, which at the calibrated gain cannot replace it: openQ4 ships
   grids for every stock multiplayer map, worth about 1 EV of classic's
   brightness there.

---

## 7. Rule 6 Luminance Fidelity Measure & Calibration

### 7.1 Metric & Tolerances

At fixed viewpoints with classic exposure (`r_hdrToneMap 0`, `r_brightness 1`,
`r_gamma 1`), compare each RT mode capture `I_rt` against the classic Vulkan
capture `I_classic` (`r_rayTracing 0`):

1. Decode sRGB pixels to linear Rec. 709 luminance:
   `Y(p) = max(0.2126 * R + 0.7152 * G + 0.0722 * B, 1e-4)`
2. Compute **mean log2 luminance** (stops / EV):
   `L_frame = mean(log2(Y(p)))` over the full viewport, and `L_cell(r, c)` over
   each cell of an **8 × 8** screen grid (64 cells).
3. **Acceptance tolerances:**
   - Full-frame delta: `|L_frame(RT) - L_frame(classic)| <= 0.333 EV` (one third
     of a stop).
   - Per-cell delta: `|L_cell(RT) - L_cell(classic)| <= 1.000 EV` (one stop)
     for every cell (any localized exception — such as an accurate ray-traced
     shadow removing a classic shadow-map leak or a mirror reflecting a bright
     corridor — is recorded explicitly with its cause).

### 7.2 Automatic Load-Time / Scene Calibration

At map load (and smoothly updated per scene light set, never from per-map
tables), the renderer inspects the loaded map's authored light entities:
- Computes the median direct light intensity, the ratio of ambient light energy
  to direct light energy, and the total emissive surface area.
- Derives `indirectGain` (`0.16 - 0.06 * ambientRatio`, clamped
  `[0.08, 0.20]`; `r_rtIndirectScale` multiplies it) with a fixed
  `emissiveGain` of `0.08`, so sparse dark maps keep their dramatic shadow
  contrast while bright lit bays stay balanced against classic direct
  lighting. These gains are small: tripling `r_rtIndirectScale` moves a stock
  multiplayer view by about `0.04 EV`, which is why traced bounce light does
  not stand in for ambient lights or baked light grids (section 6.4).

### 7.3 Reference Measurement Protocol

`tools/tests/renderer_vulkan_ray_tracing.py qualify` measures Rule 6 at locked
camera views (RT-07 evidence in section 9.2 has the numbers):

- Each reference scene is one launch of the staged client, hidden, at
  1280×720. It captures `r_rayTracing 0`, `1` and `2` in turn at one view, so
  the three modes render the same frozen scene and ray-tracing scene set, and
  the Mode `0` capture of that launch is the reference. Captures leave out the
  HUD, the view weapon and console notify lines.
- The camera is locked with `noclip`, `notarget` and `setviewpos x y z [yaw]`
  (z at eye height). The harness checks the camera each capture reports
  against the lock, and against the view at the end of the settle.
- A single-player level loads with game time stopped (`com_fixedTic 1`,
  `g_stopTime 1`), runs exactly 1800 tics (30 s) from its spawn with the
  player in god mode, and stops again. The camera then moves and one more tic
  runs, because visibility, and with it the portal sky, follows the camera
  only on a game tic. The level has to run first: map scripts fade the view
  in from black, fade lights in and run intro cinematics, and single-player
  light interactions are generated on the first tic. Freezing a wall-clock
  delay after the first draw froze each launch at a different game time.
  The `airdefense1` views also clear global shader parm 1
  (`script sys.setShaderParm(1, 0)`), which holds the scripted big gun idle.
- A multiplayer level loads with `+spawnServer`, without bots or warmup. The
  lock needs `net_allowCheats 1`, `sv_cheats 1` and `developer 1`
  (`idGameLocal::CheatsOk`). Multiplayer game time cannot stop, so the match
  is paused (`pause`) 60 frames after the lock, once the teleport flash has
  faded.
- The view settles 150 frames before the first capture, and each mode renders
  30, 60 or 90 frames (Mode `0`, `1`, `2`) before its capture. A second
  Mode `0` capture closes the launch and must repeat the first within
  `0.05 EV`, which shows the scene held still. `--repeat N` runs each scene
  N times and fails when a mode's number moves more than `0.05 EV`.

---

## 8. CVar & Settings Contract

### 8.1 Player-Facing CVar & Settings Row

- **`r_rayTracing`** (`CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER`, range
  `0..2`, default `0`):
  - `0` = Off
  - `1` = Hybrid
  - `2` = Path Traced
- Exposed in **Settings → Display → Experimental** (`system.rui`,
  `system_awakening.rui`, and `touch/system.rui`, plus classic `system.gui`)
  using localized `#str_234117`–`#str_234123` entries across all 12 supported
  language tables.
- Presets and Auto-Detect leave `r_rayTracing 0` (explicit player opt-in,
  applied immediately on the next frame via `settings.player.set`).
- When unavailable (OpenGL/GLES backend active, dedicated server, Vulkan GPU
  lacking `VK_KHR_acceleration_structure` + `VK_KHR_ray_query`, or session
  fallback active), the Settings row disables itself and displays the localized
  status note derived from `r_rayTracingAvailable` and `r_rayTracingStatus`.

### 8.2 Developer & Tuning CVars

| CVar | Default | Range | Purpose |
| --- | ---: | --- | --- |
| `r_rtShadows` | `1` | `0..1` | Enable ray-traced shadows in Hybrid mode (`0` falls back to shadow maps/stencil) |
| `r_rtAO` | `1` | `0..1` | Enable ray-traced ambient occlusion in Hybrid mode (`0` falls back to SSAO) |
| `r_rtReflections` | `1` | `0..1` | Enable ray-traced reflections in Hybrid mode (`0` falls back to classic env/probes) |
| `r_rtGI` | `0` | `0..1` | Opt-in Hybrid mode diffuse bounce GI reusing the RTAO ray & world-space radiance cache (RT-10) |
| `r_rtLightGrid` | `1` | `0..1` | Enable 3-cascade GPU spatial light grid culling in ReSTIR-DI, path tracing, and reflections (RT-09) |
| `r_rtIrradianceCache` | `1` | `0..1` | Enable camera-adaptive hashed world-space outgoing radiance cache for multi-bounce GI (RT-10) |
| `r_rtSH1Detail` | `1` | `0..1` | Enable SH1 directional SVGF with full-resolution post-denoise bump-ratio & GGX reshading (RT-10) |
| `r_rtScale` | `1.0` | `0.5..1.0` | Internal RT trace resolution scale reconstructed via Halton-jittered TAAU (`r_rtTAAU > 0`) or joint-bilateral Lanczos-2 (`r_rtTAAU 0`) (RT-11) |
| `r_rtHalfResEffects` | `0` | `0..1` | Trace Hybrid RTAO/RTR/GI at half resolution while keeping raster geometry & RT shadows native (RT-11) |
| `r_rtBounces` | `2` | `1..6` | Maximum indirect bounce depth in Path Traced mode |
| `r_rtSamplesPerPixel` | `1` | `1..16` | Path samples per pixel per frame (Mode 2) |
| `r_rtReSTIR` | `1` | `0..1` | Enable ReSTIR-DI temporal/spatial reservoir light sampling (RT-05) |
| `r_rtDenoise` | `1` | `0..1` | Enable SVGF spatiotemporal variance-guided denoiser (RT-05) |
| `r_rtUpscale` | `1` | `0..1` | Enable GPLv3 edge-directed sharpening (post-TAAU 5-tap RCAS on present when TAAU is active, or spatial Lanczos-2 + CAS when `r_rtTAAU 0`) |
| `r_rtTAAU` | `1` | `0..2` | Clean-room Halton-jittered temporal anti-aliasing upscaler in Mode 2 (`0` = spatial Lanczos-2, `1` = auto TAAU when `r_rtScale < 1.0`, `2` = always TAAU including Native AA at `1.0`) |
| `r_rtLitParticles` | `1` | `0..1` | Enable 3D world-space RT lighting (spatial light grid, Henyey-Greenstein forward scattering, hardware TLAS shadows, ambient lights, and world-space irradiance cache) on alpha-blended translucent BSE smoke/dust particles |
| `r_rtPrimaryRays` | `0` | `0..1` | `0` = raster G-buffer primary visibility, `1` = pure traced primary rays |
| `r_rtReferenceAccumulate` | `0` | `0..1` | Progressive converged reference accumulation (disables spatial blur) |
| `r_rtLightRadius` | `1.0` | `0.0..4.0` | Soft-shadow emitter radius scale (`0.0` = sharp point shadows) |
| `r_rtIndirectScale` | `1.0` | `0.0..3.0` | Multiplier on calibrated indirect GI bounce energy |
| `r_rtEmissiveScale` | `1.0` | `0.0..3.0` | Multiplier on calibrated emissive surface lighting |
| `r_rtSceneRadius` | `2048.0` | `256..8192` | Beyond-view ray-tracing scene radius around camera (world units) |
| `r_rtMaxPortalDepth` | `3` | `0..8` | Portal hops walked beyond the camera area for off-screen RT geometry |
| `r_rtMemoryBudgetMB` | `256` | `32..2048` | Hard device-memory budget for RT acceleration structures and buffers |
| `r_rtDeterministic` | `0` | `0..1` | Deterministic per-frame RNG seed for reproducible captures and render demos |
| `r_rtDebug` | `0` | `0..10` | Debug visualization: `0` off, `1` RT shadows, `2` RTAO, `3` RTR, `4` albedo, `5` world normal, `6` roughness/metallic, `7` emissive, `8` direct light, `9` indirect GI, `10` variance/history |
| `r_rtForceFallback` | `0` | `0..1` | Fault-injection drill: forces RT unavailable and tests clean raster fallback |

Console commands:
- `rendererVulkanRTInfo` — Prints RT capability status, active mode, BLAS/TLAS
  counts, compacted vs. uncompacted memory, scene-set CPU time, and fallback
  diagnostics.
- `rtResetAccumulation` — Clears temporal denoiser / reference accumulation
  history.

---

## 9. Measured Qualification Evidence (Windows x64, 3 December 2026)

Hardware tested: **NVIDIA GeForce RTX 4060 Laptop GPU (8 GB, driver 591.74,
Vulkan 1.4.325)** and **Intel(R) Iris(R) Xe Graphics (non-RT fallback)** on
Windows x64, running staged `.install/openQ4-client_x64.exe` with stock retail
Quake 4 PK4s.

### 9.1 RTX 4060 Laptop Performance (Native Resolution, `r_vkValidation 0`)

Measured after the RT optimization & hardening pass (batched Sync2 barriers,
`TerminateOnFirstHit` shadow fast path, partitioned direct/ambient lights,
off-screen static BLAS caching, per-frame material deduplication, batched
static BLAS & bindless updates, single `gDepth` target, 3×3 à-trous wavelet,
5-tap native CAS, and textured colored emissive area sampling):

| Resolution | Scene | Mode `0` (Classic) | Mode `1` (Hybrid RT) | Mode `2` (Path Traced, 1 spp + ReSTIR-DI + SVGF) |
| --- | --- | ---: | ---: | ---: |
| `1280×720` | `game/airdefense1` | `215.4 FPS` (`4.6 ms` avg / `7 ms` p95) | `98.6 FPS` (`10.1 ms` avg / `19 ms` p95) | `107.6 FPS` (`9.3 ms` avg / `16 ms` p95) |
| `1280×720` | `game/mcc_landing` | `674.7 FPS` (`1.5 ms` avg / `2 ms` p95) | `173.5 FPS` (`5.8 ms` avg / `8 ms` p95) | `141.6 FPS` (`7.1 ms` avg / `9 ms` p95) |
| `1280×720` | `mp/q4dm1` (4 players/bots) | `163.2 FPS` (`6.1 ms` avg / `12 ms` p95) | `109.0 FPS` (`9.2 ms` avg / `10 ms` p95) | `83.4 FPS` (`12.0 ms` avg / `37 ms` p95) |
| `1920×1080` | `game/airdefense1` | `271.7 FPS` (`3.7 ms` avg / `6 ms` p95) | `87.7 FPS` (`11.4 ms` avg / `18 ms` p95) | `68.2 FPS` (`14.7 ms` avg / `18 ms` p95) |
| `1920×1080` | `game/mcc_landing` | `394.2 FPS` (`2.5 ms` avg / `3 ms` p95) | `98.8 FPS` (`10.1 ms` avg / `11 ms` p95) | `68.9 FPS` (`14.5 ms` avg / `17 ms` p95) |
| `1920×1080` | `mp/q4dm1` (4 players/bots) | `187.3 FPS` (`5.3 ms` avg / `11 ms` p95) | `73.1 FPS` (`13.7 ms` avg / `18 ms` p95) | `52.4 FPS` (`19.1 ms` avg / `32 ms` p95) |
| `2560×1440`* | `game/airdefense1` | `178.3 FPS` (`5.6 ms` avg / `8 ms` p95) | `67.2 FPS` (`14.9 ms` avg / `16 ms` p95) | `42.0 FPS` (`23.8 ms` avg / `30 ms` p95) |
| `2560×1440`* | `game/mcc_landing` | `315.4 FPS` (`3.2 ms` avg / `4 ms` p95) | `56.4 FPS` (`17.7 ms` avg / `21 ms` p95) | `46.7 FPS` (`21.4 ms` avg / `22 ms` p95) |
| `2560×1440`* | `mp/q4dm1` (4 players/bots) | `129.5 FPS` (`7.7 ms` avg / `17 ms` p95) | `48.4 FPS` (`20.7 ms` avg / `30 ms` p95) | `34.9 FPS` (`28.6 ms` avg / `32 ms` p95) |

*\*Windowed 1440p on the 2560×1440 150% DPI laptop desktop clamps to a `2538×1312` swapchain.*

Relative to the initial RT landing (`b062e9d9e`), native `1920×1080` performance
improved by **+22.0% to +38.7%** in Hybrid RT (`airdefense1` `71.9 → 87.7 FPS`,
`mcc_landing` `79.5 → 98.8 FPS`, `q4dm1` `52.7 → 73.1 FPS`) and **+21.5% to
+29.1%** in Path Traced mode (`airdefense1` `53.5 → 68.2 FPS`, `mcc_landing`
`56.7 → 68.9 FPS`, `q4dm1` `40.6 → 52.4 FPS`), while `1440p` `mcc_landing`
Path Traced jumped **+37.0%** (`34.1 → 46.7 FPS`) and `720p` `mcc_landing`
Path Traced jumped **+27.6%** (`111.0 → 141.6 FPS`).

### 9.2 Memory, Compaction, Soak & Convergence Telemetry

- **Lazy RT target memory:** Removing the redundant previous-frame `gDepth[1]`
  target (ReSTIR-DI now validates linear camera distance via `moments[prevH].w`)
  reduces RT target VRAM across all resolutions:
  - `1280×720`: Mode `1` `123.05 MiB` (down from `126.56 MiB`), Mode `2` with
    ReSTIR-DI `214.45 MiB` (down from `217.97 MiB`).
  - `1920×1080`: Mode `1` `276.86 MiB` (down from `284.77 MiB`, `-7.91 MiB`),
    Mode `2` `482.52 MiB` (down from `490.43 MiB`, `-7.91 MiB`).
  - `2560×1440` (`2538×1312`): Mode `1` `444.58 MiB`, Mode `2` `774.85 MiB`.
  Static geometry pools occupy `30.0 MiB`; async static BLAS compaction reduces
  static AS memory by ~59–62% and off-screen static BLAS caching cut per-frame
  dynamic BLAS rebuilds by 2.4–3.2× (`mcc_landing` static `13 → 64` / dynamic
  `112 → 47`; `q4dm1` static `143 → 289–299` / dynamic `207 → 64–83`).
- **CPU scene-set & RT prepare time:** Front-end BFS `0.02–0.09 ms`; RT
  `prepare` dropped to `0.33–0.41 ms` on `mcc_landing` (down from `1.77 ms`),
  `0.52–0.84 ms` on `airdefense1`, and `0.56–1.05 ms` on `q4dm1` (down from
  `3.74 ms`), alongside 34–47% fewer per-frame GPU material entries via
  material deduplication.
- **Mode `0` byte-identity:** Verified bit-for-bit identical on static 3D scene
  renders (`game/tram1` 3D viewport pixels 0-diff outside the animated HUD ECG
  strip, plus prior `game/airdefense2`, `mp/q4dm2`, `game/tram1` captures) with
  zero RT GPU allocations; `openq4-vulkan-device-selection` unit test verifies
  RT extension probing does not alter physical device selection order.
- **Direct `r_rtPrimaryRays 1` startup:** Verified direct cold launch and live
  camera move (`setviewpos`) in `game/mcc_landing` with `0` Vulkan validation
  errors and clean modulated primary-ray output.
- **Rule 6 luminance fidelity (frozen-time 1280×720, `r_hdrToneMap 0`):**
  - `game/mcc_landing`: Mode `1` `-0.021 EV`, Mode `2` `-0.192 EV` (both well
    within `±0.333 EV`).
  - `game/airdefense1`: Mode `1` `+0.125 EV` (within `±0.333 EV`), Mode `2`
    within `+0.087 EV` of the `b062e9d9e` baseline (`+0.294 EV` vs classic)
    with full `RF_PORTAL_SKY` sunset backdrop preserved.
  - `game/hub1`: Mode `1` `+0.296 EV`, Mode `2` `+0.651 EV` (near-black
    `meanLog2 = -11.575` drop-pod interior where ~1 LSB bounce light shifts log
    mean).
  - `game/storage2`: Mode `1` `+0.479 EV`, Mode `2` `+2.151 EV` (near-black
    `meanLog2 = -11.089` lift shaft where subtle cyan console bounce illuminates
    previously crushed `0/255` shaft walls).
- **Rule 6 on stock multiplayer maps (5 December 2026, RT-07):** Mode `2` was
  1.7–2.1 EV darker than classic on every stock multiplayer map, which the
  reference scenes missed because they are single-player maps without ambient
  lights or grids, and the multiplayer scene ran random spawns. Locked views
  (`setviewpos` after a 150-frame settle, 1280×720, `r_hdrToneMap 0`):

  | View | Mode `1` before / after | Mode `2` before | Mode `2` after |
  | --- | --- | --- | --- |
  | `mp/q4dm1` `-3336 3760 260 90` | `-0.049` / `-0.048 EV` | `-1.844 EV` | `-0.332 EV` |
  | `mp/q4dm2` `352 -32 68 225` | `-0.064` / `-0.070 EV` | `-2.070 EV` | `-0.516 EV` |
  | `mp/q4dm4` `192 512 68 315` | `-0.045` / `-0.045 EV` | `-1.741 EV` | `-0.340 EV` |

  At the `q4dm1` view classic loses `0.95 EV` without its light grid and a
  further `1.50 EV` without the map-wide ambient light; Mode `2` lost only
  `0.03 EV` to the same removal, and tripling `r_rtIndirectScale` gained
  `0.04 EV`. The grid now adds `+1.04 EV` to Mode `2` there, against
  `+0.95 EV` in classic. Under the Ultra preset (tone-mapped,
  display-referred) Mode `2` reads `-0.253 EV`, and runs with
  `r_vkValidation 1`, including `r_pbrLinearScene 1`, logged no validation
  errors. The single-player reference views are unchanged by construction, as
  none has an ambient light or a grid: `mcc_landing` `-0.222 EV`, `hangar1`
  `-0.023 EV`, `hub1` `+0.302 EV`, and the grid map `airdefense2` `-0.012 EV`
  at their start views. The `airdefense1` (`+1.241 EV`) and `storage2`
  (`+1.749 EV`) readings were not regressions since RT-04 (see "Start-view
  drift" below). The residual on `q4dm2`
  comes from adding light in linear space, while classic adds each light's
  display-referred contribution, which matters most where a map-wide fill
  overlaps direct light. The laboratory linear HDR scene declines every stock
  grid map (baked lighting `reason='resources'` on the first classic
  receiver, in classic too), so its Mode `2` baked-receiver path has not run
  on stock content. Measurement notes: a fresh multiplayer spawn's teleport
  flash brightens the first frames (`+0.76 EV` when spawning in view), a
  multiplayer camera lock needs `net_allowCheats 1` and `developer 1`, and
  repeated Mode `2` launches at one locked `q4dm1` view ranged from `-1.48`
  to `-1.85 EV` before the fix as the scene set alternated between 46 and 48
  lights and 353–365 instances.
- **Single-player camera sweep (5 December 2026, RT-07):** 28 locked views
  picked from a camera sweep for the 0.16.0 comparison plates (14 on
  `airdefense1`, 10 on `mcc_landing`, 4 on `hangar1`), each shot in all
  three modes with the protocol above. Mode `1` stays within ±1/3 EV at 26
  views (the other two read `+0.39` and `+0.40 EV`). Mode `2` is within
  tolerance at only 6 of the 23 views the sky fault below leaves clean:
  `airdefense1` `-0.138`, `-0.034`, `+0.178`, `+0.186` and `+0.314 EV`, and
  `mcc_landing` `+0.276 EV`. The other views range from `-0.447` to
  `+1.628 EV`. Mode `2` lifts near-black regions with traced bounce light
  and dims highlights, so dark interiors read brighter in log luminance
  while their mean pixel value falls, and bright views read darker. The
  start-view calibration points do not represent arbitrary views, which
  the every-map sweep must cover. Five outdoor `mcc_landing` views read
  `+0.57` to `+2.95 EV` because of a separate fault. Where a view shows sky
  but no portal sky was drawn this frame (classic draws no sky at these
  views either), the composite takes the sky backdrop from the uncleared
  1×1 `dummyRead` image in `vk_RayTracingPasses.cpp`, which read as solid
  green here. That fault is fixed (next item).
- **Path Traced sky backdrop (5 December 2026, RT-07):** the 1×1 fallback
  images are now cleared to zero on first use, and the Mode `2` composite is
  told whether a portal sky was captured. Without one, a pixel with no surface
  takes the classic black clear. Fixing it exposed a second sky fault. Stock
  cube-map skies (a `texgen skybox` stage without the `sky` keyword) entered
  the G-buffer as a dim lit surface, and Mode `2` never drew them. They now
  enter it with the cleared "no surface" values and their depth, and the
  raster draws them as classic does (§6.1 item 5). Locked views at 1280×720
  with the protocol above, Mode `2` against classic in the same launch:

  | View | Before | After |
  | --- | --- | --- |
  | `game/recomp` `1800 100 600 -60 90 0` (cube sky) | `-2.647 EV` | `+0.205 EV` |
  | `game/mcc_landing` `6656 2904 452 180` | `+0.257 EV` | `+0.257 EV` |
  | `game/mcc_landing` `6936 2136 468 90` | `-0.603 EV` | `-0.603 EV` |
  | `game/airdefense1` start (portal sky) | `+0.493 EV` | `+0.367 EV` |
  | `game/airdefense1` `9645 -6827 68 0` (portal sky) | `-0.004 EV` | `-0.075 EV` |

  At `recomp` the sky was a flat dark grey before. After the fix, 99.94% of
  its pixels match classic exactly and the rest differ by one level. The
  before shot also showed the placeholder directly: a solid green
  (`6, 235, 4`) wedge where a rock edge leaves no surface, which now reads as
  classic does (about `6, 6, 6`). The placeholder read as black in the other
  before launches, so both `mcc_landing` views read the same before and
  after. The frozen scene at `6936 2136` depends on how long the map takes
  to load. A run under `r_vkValidation 1` loads as slowly as the first
  before launch and reproduces its frame apart from HUD and crosshair
  animation; a faster launch freezes another state, where Mode `2` reads
  `-0.109 EV`.
  Every `mcc_landing` sky pixel is now exactly black in all three modes, as
  in classic. Both `airdefense1` views keep their portal sky, and the start view
  varies by launch. Mode `1` sky pixels no longer receive ray-traced ambient
  occlusion or reflections: `recomp` reads `+0.077` before and `+0.083 EV`
  after, with fewer pixels differing from classic, and the other views
  are unchanged within launch variance. Runs of all five views in all three
  modes under `r_vkValidation 1` logged no validation errors (`recomp` read
  `+0.173 EV` there). That slow launch froze a darker classic frame at the
  `airdefense1` start view, where Mode `2` read `+0.957 EV`: across three
  launches, classic's mean log2 luminance at that view spans 1.2 EV and
  Mode `2`'s 0.6 EV. The cause is the map's scripted big gun (next item).
- **Start-view drift on `airdefense1` and `storage2` (5 December 2026,
  RT-07):** Mode `2` at the `airdefense1` start view read `+0.294 EV` in
  the RT-04 evidence and `+1.241 EV` on 5 December. `storage2` read
  `+2.151 EV`, then `+1.749 EV`. Neither is a code change.

  The `airdefense1` start view is lit by the map script's big gun.
  `maintainBigGun` (`scripts/maps/airdefense1.script`) sets global shader
  parm 1 to the current time every 7–9 s (`sys.wait(7 + sys.random(2))`) and
  clears it 4 s later. Every `lights/airdefense_cannon_flash` light reads
  `airdefense_global_cannon[(time - global1) * 0.25]` from it. The
  harnesses freeze time 800 ms of wall-clock time after the first draw, so
  each launch freezes a different game time, walker pose and gun state.
  Classic's mean log2 luminance at the view ranges from `-8.0` (gun idle)
  to `-6.2` (flash peak). Mode `2` lifts the near-black wall below the
  walker with bounce light, so its lead over classic is largest when the
  gun is idle.

  Pinned protocol: `+set com_fixedTic 1` and
  `+set g_autoExecAfterMapLoadDelayMs 0` on the command line, then
  `wait 48; g_stopTime 1` (the same walker pose in every launch here, though
  frames run during the load can still shift it). Then
  `script sys.setShaderParm(1, 0);` for the gun idle, or
  `script sys.setShaderParm(1, sys.getTime() - 0.4);` for the flash peak,
  with Mode `0` → `2` → `0` captured in one launch (the second Mode `0`
  shot repeats the first exactly). Mode `2` against classic at 1280×720,
  `r_hdrToneMap 0`, one value per launch:

  | Build | Gun idle | Flash peak |
  | --- | --- | --- |
  | `bb84aecdd` (RT-04 evidence, 3 December) | `+1.270`, `+1.331`, `+1.394 EV` | `+0.391`, `+0.409 EV` |
  | `8031c2d1c` (5 December, before the optimisation rounds) | `+1.168`, `+1.190`, `+1.320 EV` | — |
  | `5957dbac4` (5 December) | `+1.213`, `+1.252`, `+1.355 EV` | `+0.374`, `+0.378 EV` |
  | `32cc54021` (sky fix) | `+1.237`, `+1.285 EV` | `+0.375 EV` |

  Classic repeats within `0.18 EV` in each state. RT-04's `+0.294 EV` caught
  the gun firing, and the 5 December `+1.241 EV` caught it idle. With the
  gun idle, the view is outside Rule 6 on every build since RT-04. That is
  Mode `2`'s known lift of near-black regions, not a broken calibration. The
  light-culling change in `25773cb0f` admits one more off-screen light (40
  against 41–42) without moving the result.

  `storage2` start view on `5957dbac4` and `32cc54021`: `+2.114 EV` twice
  with the RT-04 harness protocol (separate launch per mode, 35 frames), and
  `+2.07` to `+2.09 EV` in five pinned paired launches, including
  Mode `0` → `1` → `2` and the Ultra preset. That matches RT-04's
  `+2.151 EV`. The sweep's `+1.749 EV` did not reproduce under the Rule 6
  protocol.

  Measurement notes: unpinned, the `airdefense1` start view ranged from
  `+0.47` to `+0.94 EV` in paired launches on one build, and from `-0.02`
  to `+1.10 EV` with a separate launch per mode, which compares different
  scenes. Freezing time from the command line freezes an empty scene, where
  the then-uncleared placeholder read `+5.15 EV` in one launch. A client
  started by another session holds the single-instance lock and makes a
  launch exit without a log; `win_allowMultipleInstances 1` avoids it.
- **Locked-view reference harness (6 December 2026, RT-07):**
  `renderer_vulkan_ray_tracing.py` now measures every reference scene with
  the protocol of section 7.3. Multiplayer scenes no longer measure a random
  spawn and its teleport flash, and single-player scenes no longer freeze at
  a moment that depends on load time. The single-player start views gave way
  to locked views: the `airdefense1` and `mcc_landing` hall views of the
  0.16.0 plates, and lit rooms on `storage2` and `hub1` in place of their
  near-black lift shaft and drop pod. `--full` adds the `airdefense1` yard
  under the portal sky and lit rooms on `airdefense2` and `tram1`. Two runs of
  the default suite on the staged client (`5957dbac4`, SHA-256 `412985e6…`;
  it predates the sky fix `32cc54021`, and no view below shows sky),
  1280×720, Mode N against Mode `0` of the same launch:

  | Scene | Locked view | Mode `1` | Mode `2` |
  | --- | --- | --- | --- |
  | `mp/q4dm1` | `-3336 3760 260 90` | `-0.039` / `-0.039 EV` | `-0.304` / `-0.305 EV` |
  | `mp/q4dm2` | `352 -32 68 225` | `-0.066` / `-0.062 EV` | `-0.438` / `-0.435 EV` |
  | `mp/q4dm4` | `192 512 68 315` | `-0.043` / `-0.043 EV` | `-0.343` / `-0.339 EV` |
  | `game/airdefense1` | `10616 -2536 68 180` | `+0.153` / `+0.154 EV` | `-0.154` / `-0.144 EV` |
  | `game/mcc_landing` | `7360 960 244 90` | `-0.011` / `-0.014 EV` | `+0.287` / `+0.278 EV` |
  | `game/storage2` | `-1056 -608 -2684 180` | `-0.006` / `-0.006 EV` | `+0.393` / `+0.393 EV` |
  | `game/hub1` | `2368 -8752 -2284 270` | `+0.003` / `+0.003 EV` | `-0.070` / `-0.070 EV` |

  Every number repeats within `0.010 EV`. The closing Mode `0` capture is
  pixel-identical to the first at every single-player view, and within
  `0.004 EV` on the multiplayer views, where game time keeps running under
  the match pause. Between launches classic's mean log2 luminance repeats to
  four decimals at `mcc_landing`, `storage2` and `hub1`, within `0.001 EV`
  at `airdefense1` (3.6% of its pixels differ) and within `0.003 EV` in
  multiplayer. Mode `1` is within Rule 6 at every view. Mode `2` is outside
  it at `q4dm2`, `q4dm4` and `storage2`. Against the 5 December table,
  `q4dm1` and `q4dm2` read `0.03` and `0.08 EV` closer to classic and
  `q4dm4` matches; those captures ran the match unpaused. The
  `airdefense1` hall agrees with the plate measurement (`+0.160` /
  `-0.138 EV`). Under the earlier timing that hall view spread `0.9 EV` in
  classic across launches, and an unpaused multiplayer view moved Mode `2`
  by about `0.07 EV`. One run of the `--full` additions, Mode `1` / Mode `2`:
  `airdefense1` yard (`9645 -6827 68 0`) `+0.004` / `+0.012 EV`,
  `airdefense2` (`1336 2200 68 225`) `+0.432` / `+0.431 EV`, the only view
  where Mode `1` is outside Rule 6, and `tram1` (`13960 -2728 -92 0`)
  `-0.056` / `+0.044 EV`. Measurement notes: frozen at its first tic, a
  single-player level renders an empty scene: no light interactions, a stale
  portal sky, and on `hub1` a view still faded to black. Running only 300
  tics before the freeze caught the `airdefense1` intro cinematic on some
  launches.
- **Burnt wrecks glowing white (6 December 2026, RT-07):** at the
  `airdefense1` start view two busted Strogg bunkers
  (`landing_bunker_busted_01.lwo` and `_02.lwo`) rendered solid white in
  Mode `2` only. They are covered in stock `*_to_smolder` vertex blends
  (`textures/common_walls/wall1_4_to_smolder` and 18 others). Each has a
  `maskcolor` stage, `makealpha(textures/common_misc/smolder_g_alpha)` with
  `inverseVertexColor`, which writes the mask for a following
  `blend GL_DST_ALPHA, GL_ONE` ember glow. openQ4 orders ambient stages
  before the diffuse stage, so the G-buffer and the RT material table both
  met the mask stage first. Its blend bits read as opaque and unlit
  (`GL_ONE, GL_ZERO`, colour writes masked off), and with no diffuse stage
  seen yet both took its white `makealpha()` image as the surface's emission.
  The surfaces were in the G-buffer all along (albedo and normals were
  correct in `r_rtDebug 4` and `5`). In `r_rtDebug 7` they were saturated
  emitters, and the path tracer also sampled them as light sources:
  663 of the view's 1079 emissive triangles. A stage that writes no colour
  is now never emissive, in both classifiers (§6.1 item 3). The start view
  is locked with the §7.3 protocol (1800 tics frozen, big gun idle), all
  three modes in one launch, each compared with classic from the same launch:

  | Measure | Before | After |
  | --- | --- | --- |
  | Mode `2`, centre bunker region | `+1.52 EV` | `-0.02 EV` |
  | Mode `2`, right-edge bunker region | `+1.52 EV` | `+0.20 EV` |
  | Mode `2`, whole frame | `+1.215`, `+1.208 EV` | `+0.838`, `+0.655 EV` |
  | Mode `1`, whole frame | `+0.146`, `+0.147 EV` | `+0.039 EV` |
  | Emissive triangles in the RT scene | `1079` | `416` |

  Part of the gun-idle start-view lead recorded above (`+1.2` to `+1.4 EV`)
  was this light. The rest is Mode `2`'s lift of near-black regions, so the
  view stays outside Rule 6. The portal sky is unchanged: within each launch,
  99.95% of the sky band above the horizon matches classic within two levels
  (99.83% before), and the rest is smoke drawn over the sky. The `recomp`
  cube-sky view (`1800 100 600 -60 90 0`) reads `+0.276 EV`, with every sky
  pixel in the top third matching classic exactly. Runs of both views under
  `r_vkValidation 1`, and the `--full` reference suite, logged no validation
  errors. An A/B on the same tree (one launch each, Mode `1` / Mode `2`,
  without and with the fix) moves the `airdefense1` yard from `+0.003` /
  `+0.024` to `-0.038` / `-0.027 EV`, the `airdefense1` hall from `+0.155` /
  `-0.169` to `+0.152` / `-0.200 EV`, and `tram1` from `-0.056` / `+0.054` to
  `-0.054` / `+0.057 EV`. The yard's RT scene held 442 to 508 emissive
  triangles across these launches, and the suite read it at `-0.045` /
  `-0.106 EV`. The suite's other Mode `2` single-player readings are
  `airdefense1` hall `-0.138`, `mcc_landing` hall `+0.278`, `storage2`
  `+0.393`, `hub1` `-0.070`, `airdefense2` `+0.384` and `tram1` `+0.042 EV`,
  within `0.04 EV` of the table above. The multiplayer views read `q4dm1`
  `-0.367`, `q4dm2` `-0.442` and `q4dm4` `-0.392 EV`. Two further launches
  of the same build read `-0.335` / `-0.298` (`q4dm1`) and `-0.323` /
  `-0.335 EV` (`q4dm4`), so these views move up to `0.07 EV` between
  launches. Away from the start view, Mode `1` moves at most `0.05 EV`. The
  same rule covers stock materials with the same mask pattern, such as
  marine helmets, the grunt head's alternate glow (`parm6`) and pickup rings
  (171 stock materials have a `maskcolor` stage). Those were not captured.
  Classic draws a faint ember glow on surfaces whose vertex colour leaves
  the smoulder exposed. Mode `2` now leaves that glow out instead of
  drawing the mask as white.
- **Cube-sky domes out of the BLAS (6 December 2026, RT-07):** after the sky
  backdrop fix, stock cube-map sky domes still sat in the acceleration
  structure, so a traced ray that left the level hit a dark dome instead of
  sampling the sky. They are now left out, as `MF_SKY` and portal-sky surfaces
  already were, and `RT_SampleSky` also takes a `texgen wobblesky` cube. Most
  stock maps carry such a sky, all three multiplayer reference arenas
  included. The `--full` locked-view suite plus the `recomp` sky view
  (`1800 100 600 -60 90 0`), Rule 6 in EV against classic in the same launch,
  on `8db6f27a6` without and with the change:

  | View | Mode `2` before | Mode `2` after | Mode `1` before | Mode `1` after |
  | --- | --- | --- | --- | --- |
  | `q4dm1` (multiplayer) | `-0.420` | `-0.246` | `-0.039` | `-0.042` |
  | `q4dm2` (multiplayer) | `-0.422` | `-0.447` | `-0.063` | `-0.058` |
  | `q4dm4` (multiplayer) | `-0.390` | `-0.416` | `-0.043` | `-0.044` |
  | `airdefense1` hall | `-0.133` | `-0.138` | `+0.160` | `+0.157` |
  | `mcc_landing` hall | `+0.278` | `+0.284` | `-0.014` | `-0.012` |
  | `storage2` | `+0.393` | `+0.393` | `-0.006` | `-0.006` |
  | `hub1` | `-0.070` | `-0.070` | `+0.003` | `+0.003` |
  | `airdefense1` yard | `-0.048` | `-0.074` | `-0.042` | `-0.036` |
  | `airdefense2` | `+0.444` | `+0.367` | `+0.439` | `+0.402` |
  | `tram1` | `+0.049` | `+0.070` | `-0.055` | `-0.053` |
  | `recomp` sky view | `+0.276` | `+0.157` | `+0.070` | `+0.041` |

  Mode `2` moves toward classic where open sky reaches the view: `q4dm1` by
  `+0.17`, `recomp` by `+0.12` and `airdefense2` by `+0.08 EV`. `q4dm2` and
  `q4dm4` read `0.02`–`0.03 EV` darker, the other views move within
  `0.03 EV`, and the indoor `storage2` and `hub1` views do not move, so no sky
  light reaches interiors (`storage2` is byte-identical in all three modes).
  Mode `2` is within ±1/3 EV at 7 of the 11 views, against 6 before. Each
  build's run logged no validation errors with `r_vkValidation 1`.
- **Shadow-only brushes, exact `noSelfShadow`, destination-alpha glows, pre-fog
  flares, rough-specular bounce scaling & Rule 6 calibration (9 December 2026,
  RT-07):** resolved six systematic Mode 1 / Mode 2 fidelity bugs across the
  scene builder, Vulkan executor, and RT compute/denoiser shaders:
  1. Retained invisible shadow-proxy brushes (`textures/common/shadow`,
     `shadow2`) in `RayTracingScene.cpp` / `vk_RayTracing.cpp` / `rt_common.glsl`
     (`RT_MAT_SHADOW_ONLY`, opaque to shadow rays only); `airdefense2` Mode `1`
     shadows-only dropped from `+0.3582 EV` (`maxCell=3.29`, 9 cells > 1 EV) to
     `-0.0023 EV` (`maxCell=0.2219`, 0 cells > 1 EV, `meanRgbDiff=0.49`).
  2. Aligned id Tech 4 `noSelfShadow` ownership (`RT_SHADOW_SKIP_NOSELF_BIT`) in
     `vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`, `vk_Interactions.cpp`, and
     `rt_common.glsl` so world `_area*` `MF_NOSELFSHADOW` surfaces no longer
     exclude their entire BSP area from self-shadowing while skipping
     `RT_INST_NO_SELF_SHADOW` casters cleanly.
  3. Restored destination-alpha masked overlays (`maskcolor` + `GL_DST_ALPHA` /
     `GL_ONE_MINUS_DST_ALPHA`) and pre-fog `MC_TRANSLUCENT` / `DFRM_FLARE`
     surfaces skipped by the opaque G-buffer during Mode `2` pre-fog pass `0`
     (`vk_GuiExecutor.cpp`, `vk_RayTracingPasses.cpp`, `vk_RayTracing.cpp`),
     restoring glowing `*_to_smolder` bunker embers (`airdefense1` bunker
     close-up: Mode `1` `-0.0005 EV`, Mode `2` `-0.2092 EV`, 0 cells > 1 EV) and
     `sort far` fluorescent light flares (`textures/flares/flare_16` on
     `airdefense2`).
  4. Capped classic non-PBR `SURFTYPE_METAL` derived `metallic` to `[0.12, 0.30]`
     (`0.24` default; authored PBR untouched), calibrated direct-light `effScale`
     to `0.90` with `indirectGain = clamp(0.13 - 0.05 * ambientRatio, 0.07, 0.15)`,
     and tagged off-screen / zero-interaction lights `RT_LIGHT_OFFSCREEN` for
     secondary bounces and reflections only.
  5. Scaled Mode `2` first-bounce specular/sky radiance in `rt_pathtrace.comp`
     by `mix(indirectGain, 1.0, glossWeight)` (matching the existing emissive
     `glossWeight` curve so rough matte walls/ceilings no longer receive
     unattenuated `1.0` specular bounce lifting pitch-black shadows by +3 EV),
     and replaced `rt_denoise_atrous.comp`'s flat `0.04`/`0.06` Mode `2`
     luminance edge-stopping floor with a relative floor
     `max(centerLuma * 0.15, 0.003)` to stop shadow-edge smearing.

  Full 10-scene locked-view Rule 6 sweep (`renderer_vulkan_ray_tracing.py qualify --full`,
  `r_vkValidation 1`, 0 validation errors, pixel-identical closing Mode `0` on
  all 7 single-player views):

  | Scene | Mode `1` before | Mode `1` after | Mode `2` before | Mode `2` after |
  | --- | ---: | ---: | ---: | ---: |
  | `q4dm1` | `-0.042` | **`-0.041`** | `-0.382` | **`-0.163`** (`0` > 1 EV) |
  | `q4dm2` | `-0.058` | **`-0.064`** | `-0.437` | **`-0.366`** |
  | `q4dm4` | `-0.044` | **`-0.032`** | `-0.342` | **`-0.318`** |
  | `airdefense1` hall | `+0.183` | **`+0.040`** (`0` > 1 EV) | `-0.116` | **`-0.156`** |
  | `mcc_landing` hall | `-0.012` | **`-0.004`** | `+0.284` | **`+0.291`** |
  | `storage2` | `-0.215` | **`-0.211`** | `+0.202` | **`+0.101`** |
  | `hub1` | `+0.004` | **`+0.021`** | `-0.066` | **`-0.002`** |
  | `airdefense1_yard` | `-0.014` | **`-0.012`** | `+0.018` | **`-0.060`** |
  | `airdefense2` | `+0.458` | **`+0.143`** | `+0.458` | **`+0.312`** |
  | `tram1` | `-0.074` | **`-0.054`** | `+0.036` | **`-0.004`** |

  Mode `1` now passes Rule 6 (`±1/3 EV`) on **10 of 10** reference views (9/10
  before) and Mode `2` passes on **9 of 10** (6/10 before; `q4dm2` improved from
  `-0.437` to `-0.366 EV`). On `airdefense1` start view (big gun idle), Mode `1`
  reads `+0.045 EV` (`0` cells > 1 EV) and Mode `2` improved from `+0.655..+0.838`
  to `+0.453 EV`. Converged 64-frame reference check on `mcc_landing` under
  `r_vkValidation 1`: `PSNR = 40.67 dB`, `RMSE = 0.00926`, `0` validation errors.
- **Converged 64-frame reference vs. 1-spp denoised Mode `2` (RT-04/RT-05):**
  - `game/mcc_landing`: `PSNR = 42.53 dB`, `RMSE = 0.00747`, `0` validation
    errors (up `+3.36 dB` from `39.17 dB` baseline).
  - `game/airdefense1` (with portal sky): `PSNR = 31.95–34.28 dB`, `0`
    validation errors.
- **5-cycle validation-clean soak (`r_vkValidation 1`):** Both Mode `1`
  (`58.78 s`) and Mode `2` (`79.48 s`) completed `storage1 → airdefense1 →
  medlabs (vid_restart partial) → mcc_landing (live Mode 0/1/2 toggles) →
  tram1` with **0 Vulkan validation errors** and bounded memory.
- **Fallback drills (`r_vkValidation 1`):** Forced fault injection
  (`r_rtForceFallback 1`, Modes `1` & `2`: `status=fallback_active`), Intel
  Iris Xe (`r_vkDevice 2`: `status=no_rt_extensions`), and OpenGL
  (`r_renderApi gl`: `status=requires_vulkan`) all rendered cleanly with
  expected status tokens and zero validation errors.
- **Remaining RT-07 external-hardware & breadth gates:** Linux x64 testing,
  second-vendor RT hardware (AMD RDNA 2+ or Intel Arc), Awakening `q4xbase`
  campaign maps (not installed on the local test machine), and a full
  every-stock-map Rule 6 sweep remain open before promoting out of
  **Experimental**.

---

### 9.3 Post-Bringup Sampling, Caching, Scaling & Soft-Shadow Qualification (RT-08..RT-11, 9 December 2026)

Implemented and verified **RT-08**, **RT-09**, **RT-10**, and **RT-11** across the
clean-room GPLv3 Vulkan RT pipeline (`vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`,
`vk_GuiExecutor.cpp`, `vk_ExecutorHooks.h`, `TemporalPresentation.cpp`,
`RenderSystem_init.cpp`, and all 17 pinned RT SPIR-V shaders in `rt_shaders_spv.h`,
`vk_shader_header_pin: ok`, `performance_cvar_defaults: ok`,
`repository_path_portability: ok`):

- **RT-08 (Motion Vectors, True Geometric Normals, Blue Noise & Temporal Anti-Lag):**
  5-MRT G-buffer (`rt_gbuffer.vert`, `rt_gbuffer_prev.vert`, `rt_gbuffer.frag`) writes
  exact rigid/skinned/`cl_gunfov` view-weapon motion vectors (`RT_FLAG_HAS_MOTION`)
  and octahedral flat-triangle geometric normals (`gMotionGeoN`) with adaptive
  eye-pullback ray-origin biasing (`RT_OffsetRayOrigin`). Replaced white-noise PCG
  sampling with a clean-room Ulichney (1993) 64×64×4 Void-and-Cluster blue-noise
  texture + Cranley-Patterson Roberts R2 sequences (100% repeatable under
  `r_rtDeterministic 1`), paired with a 2-stage 1/3-res bidirectional
  lighting-gradient anti-lag pass (`rt_temporal_grad.comp`) and clustered 3×3
  disocclusion gathering (`rt_denoise_temporal.comp`). Dynamic light toggle test:
  static drift `0.0066 EV`, anti-lag ON `-0.054 EV` (97% converged at frame 4) vs
  OFF `+0.302 EV`.
- **RT-09 (Cascaded GPU Spatial Light Grid, Unbiased Pairwise MIS & Arvo Emitters):**
  Added a 3-cascade camera-centered GPU spatial light grid (`rt_light_grid.comp`,
  `3×16×16×8 = 6,144` cells, 96 subgroup-compacted `4×4×4` macro-bricks, exact
  7-plane frustum culling, top-16 direct lights & top-12 emissives per cell),
  upgraded `rt_restir_di.comp` to Bitterli (2022) Unbiased Pairwise MIS with
  exhaustive small-cell RIS and visibility-aware reuse (eliminating the `+0.53 EV`
  survivorship bias present on 46-light `mp/q4dm1` in the prior `1/M` path;
  `+0.0051 EV` vs 64-frame ground truth), and added Arvo (1995) spherical-triangle
  solid-angle emitter sampling (`RT_SampleSphericalTriangle`).
- **RT-10 (World-Space Outgoing Radiance Cache, SH1 Detail, Specular Parallax & Hybrid GI):**
  Added a 262,144-entry camera-adaptive hashed world-space outgoing radiance cache
  (`rt_irradiance_cache.comp`, fixed-point `1024×` atomic deposits, EMA + relative
  variance resolve, 4-frame cooldown lighting-gradient resets, 30-frame LRU eviction)
  storing Neumann-series bounce-0 `L_o` and serving bounce >= 1 (`airdefense1`
  cache ON vs OFF `deltaEV = +0.0003 EV`, `PSNR = 47.11 dB`; `+1.18 EV` big-gun
  flash reset recovered cleanly in 20 frames at `PSNR = 42.79 dB`). Added SH1
  directional SVGF with full-resolution post-denoise brightness-neutral bump-ratio
  and GGX micro-normal reshading (`q4dm2` `deltaEV = +0.0100 EV`, high-frequency
  detail energy `1.114×`), virtual hit-distance parallax specular reprojection +
  Lagarde (2014) roughness-aware specular occlusion, and opt-in Hybrid diffuse GI
  (`r_rtGI 1`, `mcc_landing` `+0.171 EV` vs classic, `+1 ms` at 1080p, `0` extra
  VRAM when `r_rtGI 0`).
- **RT-11 (Memory Optimization, Sub-Native Scaling, GPU-Fed Animated BLAS & PCSS Soft Shadows):**
  Aliased SVGF à-trous ping-pong onto dead `raw*`/`temp*[prevH]` targets and
  eliminated `reservoirBufs[2]` (reusing dead `reservoirBufs[prevH]` in Stage 1),
  saving **`49.2 MiB` at 720p** (`264.67 → 215.45 MiB <= 256 MiB`) with zero
  precision loss. Wired `r_rtScale` (`0.5..1.0`) and `r_rtHalfResEffects` (`0..1`)
  with joint-bilateral normal/depth edge-stopping Lanczos-2 upscaling
  (`rt_upscale.comp`) and native-resolution Mode `1` composite (`rt_composite.comp`).
  Added `rt_skin_pack.comp` + `VK_Exec_GetGpuSkinnedVertices` to pack GPU-skinned
  `idDrawVert` streams directly into persistent key-matched `MODE_UPDATE_KHR`
  dynamic BLAS refits alongside rigid `DM_CACHED` static BLAS reuse. Upgraded
  `interaction_rt_shadow.frag` (`r_rtLightRadius > 0`) with deterministic 3-probe
  penumbra classification + physical PCSS blocker-adaptive blue-noise disk sampling
  and distance-adaptive mip-filtered soft alpha-tested grate coverage
  (`RT_TraceShadowVisibilitySoft`).

#### RT-08..RT-11 Measured Evidence (Windows x64, RTX 4060 Laptop 8 GB, staged `.install/`)

**1. Full 10-Scene Locked-View Rule 6 Qualification (`r_vkValidation 1`, `0` RT validation errors, `0` changed pixels on all 7 SP closing Mode `0` captures, all 4 fallback drills passing, both 5-cycle soaks `completed=True` with `0` RT validation errors):**

| Scene | Mode `1` (`deltaEV`) | Mode `1` cells > 1 EV | Mode `2` (`deltaEV`) |
| --- | ---: | ---: | ---: |
| `q4dm1` | **`-0.032`** | `0` | **`-0.326`** |
| `q4dm2` | **`-0.048`** | `0` | `-0.506` |
| `q4dm4` | **`-0.031`** | `0` | **`-0.137`** |
| `airdefense1` hall | **`+0.047`** | `0` | **`-0.162`** |
| `mcc_landing` hall | **`+0.006`** | `0` | **`+0.333`** |
| `storage2` | **`-0.107`** | `0` | **`+0.256`** |
| `hub1` | **`+0.055`** | `0` | **`+0.043`** |
| `airdefense1_yard` | **`-0.008`** | `1` | **`-0.058`** |
| `airdefense2` | **`+0.100`** | `1` | **`+0.270`** |
| `tram1` | **`-0.017`** | `0` | **`+0.021`** |

Mode `1` passes Rule 6 (`±1/3 EV`) on **10 of 10** views (`-0.107` to `+0.100 EV`, 8/10 with `0` cells > 1 EV); Mode `2` passes on **9 of 10** views (all 7 single-player views + `q4dm1` and `q4dm4`).

**2. 64-Frame Converged Reference Convergence (1280×720, 1 spp + ReSTIR-DI + SVGF + SH1 + Radiance Cache):**

| Scene | PSNR vs 64f Ref | RMSE vs 64f Ref | Gain vs Pre-RT-08 |
| --- | ---: | ---: | ---: |
| `game/mcc_landing` | **`45.52 dB`** | `0.00530` | `+4.85 dB` (was `40.67 dB`) |
| `game/airdefense1` | **`37.97 dB`** | `0.01263` | `+3.69 dB` (was `34.28 dB`) |
| `mp/q4dm1` (46 lights) | **`43.16 dB`** | `0.00695` | `+7.32 dB` vs pre-grid |

**3. RTX 4060 Laptop Uncapped GPU Frame Time, Memory & GPU-Skinning Benchmarks (`r_vkValidation 0`, `com_maxFps 300`):**

| Resolution | Scene / Configuration | GPU Time | Est. FPS | RT Targets | Prepare CPU |
| --- | --- | ---: | ---: | ---: | ---: |
| `1280×720` | `mcc_landing` Mode `1` Hybrid | `7 ms` | `~142.9` | `131.08 MiB` | `0.40 ms` |
| `1280×720` | `mcc_landing` Mode `2` Path Traced (`r_rtScale 1.0`) | `9 ms` | `~111.1` | **`215.45 MiB`** | `0.45 ms` |
| `1920×1080` | `mcc_landing` Mode `1` Hybrid (full-res) | `14 ms` | `~71.4` | `278.05 MiB` | `0.58 ms` |
| `1920×1080` | `mcc_landing` Mode `1` Hybrid (`r_rtHalfResEffects 1`) | **`7 ms`** | **`~142.9`** | **`95.46 MiB`** | `0.53 ms` |
| `1920×1080` | `mcc_landing` Mode `1` Hybrid (`r_rtGI 1`) | `15 ms` | `~66.7` | `325.51 MiB` | `1.72 ms` |
| `1920×1080` | `mcc_landing` Mode `2` Path Traced (`r_rtScale 1.0`) | `20 ms` | `~50.0` | `467.89 MiB` | `0.36 ms` |
| `1920×1080` | `q4dm1` Mode `2` Path Traced (`r_rtLightGrid 1` / `0`) | `19 ms` | `~52.6` | `467.89 MiB` | `0.49 ms` |
| `2560×1440`* | `mcc_landing` Mode `2` Path Traced (`r_rtScale 0.50`) | **`10 ms`** | **`~100.0`** | **`215.12 MiB`** | `0.34 ms` |
| `2560×1440`* | `q4dm1` Mode `2` Path Traced (`r_rtScale 0.50`) | **`10 ms`** | **`~100.0`** | **`215.12 MiB`** | `1.21 ms` |
| `2560×1440`* | `airdefense1` Mode `2` Path Traced (`r_rtScale 0.50`) | **`11 ms`** | **`~90.9`** | **`215.12 MiB`** | `0.30 ms` |
| `2560×1440`* | `mcc_landing` Mode `2` Path Traced (`r_rtScale 0.67`) | **`16 ms`** | **`~62.5`** | `355.32 MiB` | `0.82 ms` |
| `1280×720` | `q4dm1` + 3 bots + gun Mode `2` (`r_gpuSkinning 1`) | `9 ms` | `~111.1` | `215.45 MiB` | **`0.53 ms`** (`refit=47 rebuild=5 gpuPack=4`) |
| `1280×720` | `q4dm1` + 3 bots + gun Mode `2` (`r_gpuSkinning 0`) | `9 ms` | `~111.1` | `215.45 MiB` | `1.34 ms` (`refit=27 rebuild=63 gpuPack=0`) |

---

### 9.4 Stock Material/Subview Parity, Volumetric/Stereo RT, PBR Linear HDR & Hardening Round (RT-12..RT-14, 9 December 2026)

Implemented, hardened, optimized, and qualified **RT-12** and **RT-13**, recorded the **RT-14** governance decision (§10 below), resolved P0–P2 correctness/synchronization/PBR bugs across the Vulkan RT stack, and added P3 CPU/GPU optimizations across `vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`, `RayTracingScene.cpp`, `vk_ExecutorHooks.h`, `vk_GuiExecutor.cpp`, `vk_Interactions.cpp`, `vk_PostProcess.cpp`, `VolumetricLighting.h`, `tr_light.cpp`, and all 21 pinned RT SPIR-V shaders in `src/renderer/Vulkan/shaders/rt_shaders_spv.h` (`vk_shader_header_pin: ok`, `performance_cvar_defaults: ok`, `repository_path_portability: ok`):

- **RT-12 (Raster-Primary Mode 2 Translucent Glass/Water, 2-Layer Blends, Decals, Live World GUIs & Direct RT Mirrors):**
  - **Translucent glass & water without `r_rtPrimaryRays 1`:** Added a dedicated `rt_gbuffer.frag` translucent-surface pass (`VK_RayTracing_RecordTranslucentOverlay`) that captures stock `MC_TRANSLUCENT` glass, visors, and water surfaces into the Mode `2` G-buffer with refraction IOR (`1.48` glass / `1.333` water), Fresnel reflectance, and tint so `rt_pathtrace.comp` traces refracted transmission and specular reflection rays directly over the opaque scene without enabling `r_rtPrimaryRays 1`. Non-glass/non-water `MC_TRANSLUCENT` BSE particle/smoke/dust cards are excluded from the BLAS so pure primary rays (`r_rtPrimaryRays 1`) never hit floating particle quads.
  - **2-layer vertex-blended stock & PBR materials + opaque/lit decals (`SS_DECAL`):** Extended `rt_gbuffer.vert`, `rt_gbuffer_prev.vert`, `rt_gbuffer.frag`, and `vk_RayTracingPasses.cpp` with secondary diffuse/bump/specular/PBR `blendLayer` binding, vertex-color/inverse-vertex-color weights, height-lerp support, and `SS_DECAL` polygon-offset receiver evaluation. Added dedicated `interaction_rt_shadow_blend.frag` and `interaction_rt_shadow_blend_hdr.frag` shaders (sharing `interaction_rt_shadow.glsl`) so Mode `1` Hybrid RT shadows support 2-layer PBR `blendLayer` terrain and corridors with full linear HDR parity.
  - **Live in-world GUIs, video maps & remote cameras (`DI_REMOTE_RENDER`):** Wired pre-trace offscreen subview/GUI/cinematic capture into the RT bindless texture array (`vk_GuiExecutor.cpp`, `vk_RayTracing.cpp`) so active monitors, interactive terminals, and remote security cameras emit and reflect live frame imagery inside Mode `1` reflections and Mode `2` GI/reflections.
  - **Direct RT mirror routing:** Eligible mirror surfaces (`isMirror`) route directly through single-bounce RT specular reflection rays in Mode `2` (`rt_pathtrace.comp`) and Mode `1` (`rt_reflections.comp`) while preserving mirror recursion safety.
- **RT-13 (RT-Coupled Volumetrics & Per-Eye Isolated Stereo/VR Ray Tracing):**
  - **TLAS ray-query volumetric visibility (`REN-09`, `r_useShadowMap 0`):** Added `volumetric_inject_rt.frag` (sharing `volumetric_inject.glsl`) and bound the active RT TLAS + light/material descriptors in `vk_PostProcess.cpp` / `VolumetricLighting.h` whenever `r_rayTracing > 0`. Froxel volumetric injection now evaluates hardware `rayQueryEXT` shadow visibility directly against the RT TLAS (honoring `RT_LightVolumeShadowTMax`, shadow-only casters, and alpha-tested grates), producing crisp shadowed volumetric light shafts even when `r_useShadowMap 0`. Verified on `game/mcc_landing` with `r_rendererModernQuality 1`, `r_rendererFroxelVolumetrics 1`, `r_useShadowMap 0`, and `r_vkValidation 1`: `0` validation errors and `0.009 EV` luminance parity between Mode `1` (`-4.440`) and Mode `2` (`-4.449`).
  - **Single-TLAS shared per-frame Stereo/VR RT (`VR-02` / `VR-07`):** Indexed RT temporal state (SVGF color/moments/SH1 histories, ReSTIR-DI temporal reservoirs, lighting-gradient buffers, and previous-frame camera/projection matrices) by stereo eye (`eyeIdx = 0..1`) in `vk_RayTracing.h/.cpp` and `vk_RayTracingPasses.cpp`, while building and compacting the TLAS/BLAS and spatial light grid **once per stereo frame** (`sharedFrameSerial`) across left and right eyes. Verified with desktop side-by-side `r_stereo3D 1` in both Mode `1` and Mode `2` (`r_vkValidation 1` 0 errors, zero cross-eye temporal bleed, `182.3 FPS` Hybrid / `138.0 FPS` Path Traced at 720p).
- **Native PBR Linear HDR & Physical BRDF Parity (`game/hangar1` + `openQ4-Remaster` PBR Pack):**
  - Fixed double-linearization of `FMT_SRGBA8` / `TD_PBR_COLOR` textures (`pbr.albedo`, `pbr.blendLayer.albedo`, `pbr.emissive`, which Vulkan hardware already decodes from sRGB to linear) via explicit `RT_MAT_ALBEDO_LINEAR_TEX` (`1u<<15u`) and `RT_MAT_EMIS_LINEAR_TEX` (`1u<<16u`) flags gated on `r_pbrMaterials`, stopped classic glow-stage fallback from overwriting authored `pbr.emissive`, added `RT_EvalBRDFSplitEx(..., isPBR)` matching `pbr_direct.glsl` (linear `NdotL`, `PI` irradiance specular calibration, rough-conductor energy compensation, and preserved metallic first-bounce reflections while leaving stock non-PBR materials 100% unchanged), and added dedicated linear HDR Mode `1` RT shadow shaders (`interaction_rt_shadow_hdr.frag`, `interaction_rt_shadow_blend_hdr.frag`) plus float-target preview parity for `r_pbrLinearScene 1` with both `r_hdrToneMap 1` and `r_hdrToneMap 0`.
  - Verified on `game/hangar1` with 240 BC7 DDS PBR materials and 2-layer `blendLayer` terrain across all 9 matrix combinations (`display-referred`, `linear HDR tone-mapped`, `linear HDR float preview` × Mode `0`/`1`/`2`, `r_vkValidation 1`): **0 Vulkan validation errors**, Mode `1` within `-0.077` to `-0.108 EV` across all three pipelines (`~0.03 EV` parity across display/HDR/preview).
- **Hardening, Synchronization & CPU/GPU Optimization (P0–P3):**
  - Fixed RT pipeline barrier & render-thread (`r_vkRenderThread 1`) synchronization hazards, `rigidStaticReuse` MD5 exclusion (`DM_STATIC` only), Mode `1` single-effect SVGF NaNs (isolated AO-only, Reflections-only, GI-only, and half-res combos), irradiance cache atomic concurrency & hash-table overflow bounds, bindless descriptor generation tracking across `reloadImages` (`0.000 EV` drift), sound-amplitude light lookup via `soundSystem->EmitterForIndex`, and `r_rtPrimaryRays 1` player-body emissive self-intersection (`!isPlayerBody` guard + foreign `allowViewId` skip + BSE card BLAS exclusion).
  - Optimized CPU RT preparation (persistent open-addressed caches, descriptor memoization, hoisted light/material lookups) cutting `prepare` time to **`0.17–0.41 ms`**, and preserved bounce-2 physical albedo energy with recalibrated `indirectGain = clamp(0.095 - 0.035 * ambRatio, 0.065, 0.115)`.

#### RT-12..RT-13 & Hardening Measured Evidence (Windows x64, RTX 4060 Laptop 8 GB, staged `.install/`)

**1. Updated Full 10-Scene Locked-View Rule 6 Qualification (`r_vkValidation 1`, `0` RT validation errors across all 10 scenes, all 4 fallback drills, and both 5-cycle soaks; `0` changed pixels on all 7 SP closing Mode `0` checks):**

| Scene | Mode `1` (`deltaEV`) | Mode `2` (`deltaEV`) | Notes |
| --- | ---: | ---: | --- |
| `q4dm1` | **`-0.032`** | **`-0.324`** | Pass (both modes) |
| `q4dm2` | **`-0.045`** | `-0.494` | Mode `1` pass; Mode `2` residual proven to be Jensen's inequality on classic sRGB additive stacking of 4 overlapping `noshadows=1` point lights + ambient (ReSTIR-DI matches exhaustive multi-light to `0.007 EV`) |
| `q4dm4` | **`-0.030`** | **`-0.135`** | Pass (both modes) |
| `airdefense1` hall | **`+0.044`** | **`-0.120`** | Pass (both modes) |
| `mcc_landing` hall | **`+0.024`** | **`+0.285`** | Pass (both modes) |
| `storage2` | **`-0.148`** | **`+0.133`** | Pass (both modes) |
| `hub1` | **`+0.056`** | **`+0.070`** | Pass (both modes) |
| `airdefense1_yard` | **`+0.060`** | **`+0.018`** | Pass (both modes) |
| `airdefense2` | **`+0.041`** | **`+0.096`** | Pass (both modes; improved from `+0.270 EV`) |
| `tram1` | **`-0.030`** | **`+0.043`** | Pass (both modes) |

Mode `1` passes Rule 6 (`±1/3 EV`) on **10 of 10** reference views (`-0.148` to `+0.060 EV`); Mode `2` passes on **9 of 10** views (all 7 single-player views + `q4dm1` and `q4dm4`). Converged 64-frame reference PSNR: `mcc_landing` **`42.48 dB`** (`RMSE = 0.00752`), `airdefense1` **`36.85 dB`** (`RMSE = 0.01437`). Stress suite verified `0` Vulkan validation errors across `r_vkRenderThread 1` + map transitions, `r_gpuSkinning 1` (`gpuPack=2`, `refit=22`, `rebuild=0`), `r_rtPrimaryRays 1`, all Mode `1` single-effect toggles, `reloadImages`, live `r_rtScale` / `r_rtReSTIR` / `r_rtDenoise` / `r_rtDebug 0..10` / `r_rtForceFallback` toggles, RT-13 volumetrics (`r_useShadowMap 0`), and RT-13 `r_stereo3D 1`.

**2. Uncapped RTX 4060 Laptop `benchmark` Frame Times & Memory (`game/mcc_landing`, `r_vkValidation 0`, `com_maxFps 0`, `r_swapInterval 0`):**

| Resolution | Configuration | Avg ms | p95 / p99 ms | Uncapped FPS | RT Prepare CPU | RT Targets |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `1280×720` | Mode `0` Classic Vulkan | `1.3` | `2 / 3` | `796.2` | `—` | `—` |
| `1280×720` | Mode `1` Hybrid | **`8.5`** | `10 / 12` | **`117.8`** | `0.30 ms` | `131.08 MiB` |
| `1280×720` | Mode `1` Hybrid + RT-13 Volumetrics (`r_useShadowMap 0`) | **`11.7`** | `13 / 13` | **`85.3`** | `0.22 ms` | `131.08 MiB` |
| `1280×720` | Mode `2` Path Traced (`r_rtScale 1.0`) | **`10.9`** | `12 / 13` | **`92.0`** | `0.30 ms` | **`215.45 MiB`** |
| `1280×720` | Mode `2` Path Traced + RT-13 Volumetrics (`r_useShadowMap 0`) | **`14.4`** | `16 / 16` | **`69.2`** | `0.31 ms` | **`215.45 MiB`** |
| `1280×720` | RT-13 Stereo 3D Mode `1` (`r_stereo3D 1`, `r_rtHalfResEffects 1`) | **`5.5`** | `7 / 8` | **`182.3`** | `0.35 ms` | `49.93 MiB` |
| `1280×720` | RT-13 Stereo 3D Mode `2` (`r_stereo3D 1`, `r_rtScale 0.75`) | **`7.2`** | `8 / 10` | **`138.0`** | `0.41 ms` | `130.17 MiB` |
| `1920×1080` | Mode `0` Classic Vulkan | `3.9` | `7 / 7` | `257.5` | `—` | `—` |
| `1920×1080` | Mode `1` Hybrid (full-res) | **`16.1`** | `18 / 19` | **`62.1`** | `0.35 ms` | `278.05 MiB` |
| `1920×1080` | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | **`9.0`** | `10 / 11` | **`111.6`** | `0.31 ms` | `95.46 MiB` |
| `1920×1080` | Mode `1` Hybrid + GI (`r_rtGI 1`) | **`16.8`** | `18 / 19` | **`59.6`** | `0.25 ms` | `325.51 MiB` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 1.0`) | **`22.8`** | `25 / 26` | **`43.8`** | `0.17 ms` | `467.89 MiB` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 0.75`) | **`14.5`** | `16 / 19` | **`68.8`** | `0.38 ms` | `276.02 MiB` |
| `2560×1440`* | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | **`13.6`** | `15 / 16` | **`73.8`** | `0.30 ms` | `145.20 MiB` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.50`) | **`11.5`** | `13 / 13` | **`87.1`** | `0.41 ms` | **`215.12 MiB`** |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.67`) | **`17.7`** | `19 / 19` | **`56.5`** | `0.22 ms` | `355.32 MiB` |

*\*Bordered `2560×1440` desktop window (`3,329 kpix` client area on 1440p monitor).*

---

### 9.5 Deep Audit, Cross-Vendor Spec Compliance, Mathematical Correctness & Optimization Round (9 December 2026)

Completed a full three-track audit across C++ lifecycle/synchronization, GLSL shader math/occupancy, and Vulkan 1.3 cross-vendor spec compliance, resolving every verified P0–P3 issue and re-pinning both `rt_shaders_spv.h` (`21/21` modules verified via `spirv-val --target-env vulkan1.3`, with all 7 pure-compute shaders dropping `RayQueryKHR` and `RuntimeDescriptorArray` capabilities) and `volumetric_shaders_spv.h`:

- **Critical Correctness & Lifecycle Fixes (P0):**
  - **Z-up horizontal floor normal decode (`RT_DecodeGeoN`):** Octahedral encoding maps Quake 4 horizontal floors `(0,0,+1)` to `(0.0, 0.0)`, which previously collided with `dot(octGeo, octGeo) > 1e-6` across all 7 RT consumer shaders and fell back to bumpy shading normals. `rt_gbuffer.frag` and `vk_RayTracingPasses.cpp` now clear sky/uninitialized `gMotionGeoN.zw` to out-of-domain sentinel `(2.0, 2.0)` and all consumers decode via `RT_DecodeGeoN` (`abs <= 1.5`), restoring flat floor ray-biasing, SVGF à-trous edge stopping, disocclusion checks, and SH1 bump recovery.
  - **Uniform quad derivatives in Hybrid RT shadows (`interaction_rt_shadow.glsl`):** Hoisted `cross(dFdx(vWorldPos), dFdy(vWorldPos))`, light frustum/falloff sampling, and classic `dFdx/dFdy` texture gradients into strictly uniform control flow before any per-fragment early exit or `discard`, preserving exact quad derivatives for both classic (`textureGrad`) and native PBR (`EvaluatePBRDirect` specular-AA `dFdx/dFdy`).
  - **Unbiased ReSTIR-DI temporal MIS & visibility (`rt_restir_di.comp`):** Always combines temporal MIS whenever `prevR.sampleData.z > 0.0` (eliminating positive shadow-edge bias halos when `prevR` was occluded), validates current-frame visibility on reused temporal samples so newly occluded/moved lights never ghost, and immediately accepts newly ignited lights (`pId == RT_TEX_INVALID`) with `m_c = 1.0`.
  - **Irradiance cache atomic lock race (`rt_common.glsl`):** `RT_IrradCacheDeposit` now returns immediately on `RT_IRRAD_KEY_LOCKED` (instead of probing `slot + 1` and inserting duplicate keys) and uses `atomicOr(..., 0u)` + `memoryBarrierBuffer()` acquire semantics.
  - **2-face brush glass/water & secondary mirrors (`rt_pathtrace.comp`, `tr_subview.cpp`):** Oriented primary bumped glass normals strictly into the viewer hemisphere before `refract()`, added up to 3 delta refraction/mirror pass-through hops inside the bounce loop (tracking true optical path length for glass `specHitDist` and preserving mirror tint), and suppressed redundant classic mirror subviews when Mode `2` RT owns mirrors while keeping `DI_REMOTE_RENDER`, `DI_REFRACTION_RENDER`, `DI_XRAY_RENDER`, and `portalSky` active.
  - **Hot-reload, readback & target-retirement safety (`vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`, `vk_GuiExecutor.cpp`, `tr_lightrun.cpp`, `ImageManager.cpp`, `Material.cpp`):** Added `vkQueueWaitIdle` before `resumeAfterReadback` calls `VK_RayTracing_BeginFrame(slot)`, deferred RT target/reservoir destruction (`retireCountdown = VK_FRAMES_IN_FLIGHT + 1`) on resize so handles are never destroyed mid-command-buffer, added pre-`vkCmdFillBuffer` barriers on irradiance-cache and reservoir SSBOs, wired `VK_RayTracing_OnWorldChanged()` into `R_ReCreateWorldReferences()` (`reloadModels`), added atomic `R_MaterialDeclGeneration()` invalidating `materialClassCache` on `reloadDecls`, wired `VK_RayTracing_OnImagesReloaded()` into `idImageManager::ReloadImages`, and updated `R_ReloadImages_f` to pass `fileBackedOnly = true` so `reloadImages` no longer wipes RmlUi retained scratch textures into `VK_IMAGE_LAYOUT_UNDEFINED`.
- **Vulkan 1.3 Cross-Vendor Spec Compliance & Limits (`VulkanDevice.h/.cpp`, `vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`):**
  - Removed the unused `scalarBlockLayout` hard gate (enabled opportunistically), probed `VkPhysicalDeviceSubgroupProperties` (`rtSubgroupBallotSupported` gating `rt_light_grid.comp`), probed optional `rtBlueNoiseFormat` (`RGBA16_UNORM -> RGBA16F -> RGBA8_UNORM`) and `rtDepthFormat` (`D32F -> X8_D24 -> D24_S8 -> D32F_S8`) via `vkGetPhysicalDeviceFormatProperties`, verified all required RT attachment/descriptor/compute/AS limits and `rtMaxStorageBufferRange` / `rtMaxInstanceCount` / `rtMaxPrimitiveCount` caps, allocated per-slot aligned AS scratch buffers (`vmaCreateBufferWithAlignment` with `rtMinScratchAlignment`), and packed dynamic `bindlessCapacity` into `rtParams.counts.z` high 16 bits.
- **Shader & Material Fidelity Fixes (P1–P2):**
  - Applied Turquin multiple-scattering energy compensation with exact GGX VNDF `G1(L)` and shadowed-microfacet zeroing in `rt_pathtrace.comp`, aligned physical-unit emissive irradiance-cache deposits/queries across `rt_pathtrace.comp` and `rt_ao.comp` (preventing 10× emissive double-attenuation and `indirectGain^2` compounding), bypassed firefly clamps and cache in `r_rtReferenceAccumulate 1` while extending R2/Phi1 LDS sequences to 24-bit split arithmetic, fixed back-facing bitangent sign and safe hemisphere normal projection in `RT_EvaluateHit` / `rt_gbuffer.frag`, fixed independent Layer 0/1 sRGB linearization for 2-layer blends, honored PBR hits in `rt_ao.comp` and `rt_reflections.comp` (and excluded translucent/player-body instances from Hybrid AO occlusion), decoupled Hybrid RTR/GI à-trous variance from RTAO, preserved Mode `2` sparse specular history/hit-distance, fixed `r_rtDebug 1..10` under `linearTarget` and PBR draws, fixed missed `r_rtPrimaryRays 1` portal-sky backdrop compositing, prevented double-drawn glass/mirrors under `r_rtPrimaryRays 1`, and added AABB exit clipping + fog top-plane half-space culling to `volumetric_inject.glsl`.
- **GPU & CPU Optimizations (P3):**
  - Cut ~36–48 VGPRs inside BVH traversal via lean UV-only vertex/material loads in `RT_AlphaTestPasses`, `RT_AlphaTestCoverage`, and `RT_SampleEmissiveTriRadianceBary`; stripped unused `RayQueryKHR` / `RuntimeDescriptorArray` capabilities from all 7 pure-compute RT shaders; eliminated redundant PBR `bumpMap` fetch, rejected back-facing PBR fragments before ray query, accelerated deep-umbra PCSS rim probes with `TerminateOnFirstHitEXT`, and added `discard` on zero-contribution classic fragments in `interaction_rt_shadow.glsl`; vectorized `rt_skin_pack.comp` to 128-bit `uvec4` loads (16-byte alignment guarded); skipped redundant local light-grid scans in `rt_restir_di.comp` and `rt_pathtrace.comp`; pre-culled faded volumetric fog samples before `ShadowVisibility()`; and eliminated per-frame CPU heap allocations, Mode `0` `_area` checks, stereo Eye 1 front-end/irradiance-resolve duplication, and non-stereo bindless tracking in `RayTracingScene.cpp`, `vk_Interactions.cpp`, and `vk_RayTracing.cpp`.

#### Round-3 Measured Verification & Uncapped RTX 4060 Results (`r_vkValidation 1` / `0`, staged `.install/`)

- **Full 10-scene Rule 6 qualification + 4 fallback drills + both 5-cycle soaks (`r_vkValidation 1`):** `exit 0`, **0 Vulkan validation errors across all 10 scenes, all 4 fallback drills, and both 5-cycle soaks** (including `reloadImages` + `vid_restart partial`), `0` changed pixels on all 7 SP closing Mode `0` captures, Mode `1` **10/10** (`-0.163` to `+0.065 EV`), Mode `2` (`q4dm4 -0.153`, `airdefense1 -0.276`, `mcc_landing +0.240`, `storage2 -0.141`, `hub1 -0.065`, `airdefense1_yard -0.163`, `airdefense2 +0.077`, `tram1 -0.054`, `q4dm1 -0.348`, `q4dm2 -0.579 EV`).
- **Targeted `reloadModels` + `reloadDecls` + `reloadImages` (`r_vkRenderThread 1` + `r_vkValidation 1`), `game/medlabs` RT-12 glass/`r_rtPrimaryRays 1`, `game/hangar1` 9-case PBR matrix (2560×1440 native: `disp` Mode `1` `-0.098 EV`, Mode `2` `+0.030 EV`; `preview` Mode `1` `-0.062 EV`, Mode `2` `+0.238 EV`), and full stress suite (`rt13_volumetrics`, `rt13_stereo3d`, `cvar_and_reload_stress`, `renderthread_and_md5`):** **0 Vulkan validation errors**, `0` fatal errors. Static `game/airdefense1` 64-frame converged reference PSNR: **`32.94 dB`** (`r_rtIrradianceCache 0`) and **`30.39 dB`** (`r_rtPrimaryRays 1` + irradiance cache, `-0.0006` mean RGB delta vs 64-frame reference); `mp/q4dm1` ReSTIR-DI vs 64-frame reference: **`-0.0037 EV` (`32.86 dB` PSNR)**.
- **Uncapped RTX 4060 Laptop `benchmark` (`game/mcc_landing`, `r_vkValidation 0`, `com_maxFps 0`, `r_swapInterval 0`):**

| Resolution | Configuration | Avg ms | p95 / p99 ms | Uncapped FPS | FrontEnd / Prepare CPU | RT Targets |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `1280×720` | Mode `0` Classic Vulkan | `1.5` | `2 / 3` | `680.3` | `—` | `—` |
| `1280×720` | Mode `1` Hybrid | **`7.6`** (`-10.6%`) | `9 / 9` | **`131.9`** (`+12.0%`) | `0.03 / 0.19 ms` | `131.08 MiB` |
| `1280×720` | Mode `1` Hybrid + RT-13 Volumetrics (`r_useShadowMap 0`) | **`11.7`** | `13 / 17` | **`85.3`** | `0.03 / 0.18 ms` | `131.08 MiB` |
| `1280×720` | Mode `2` Path Traced (`r_rtScale 1.0`) | **`11.5`** | `15 / 15` | **`87.2`** | `0.04 / 0.27 ms` | **`215.45 MiB`** |
| `1280×720` | Mode `2` Path Traced + RT-13 Volumetrics (`r_useShadowMap 0`) | **`14.8`** | `17 / 18` | **`67.7`** | `0.04 / 0.30 ms` | **`215.45 MiB`** |
| `1280×720` | RT-13 Stereo 3D Mode `1` (`r_stereo3D 1`, `r_rtHalfResEffects 1`) | **`5.5`** | `8 / 14` | **`183.1`** | `0.03 / 0.18 ms` | `49.93 MiB` |
| `1280×720` | RT-13 Stereo 3D Mode `2` (`r_stereo3D 1`, `r_rtScale 0.75`) | **`7.9`** | `11 / 12` | **`126.5`** | `0.08 / 0.30 ms` | `130.17 MiB` |
| `1920×1080` | Mode `0` Classic Vulkan | `1.9` | `3 / 4` | `538.5` | `—` | `—` |
| `1920×1080` | Mode `1` Hybrid (full-res) | **`15.6`** (`-3.1%`) | `18 / 18` | **`64.2`** (`+3.4%`) | `0.05 / 0.33 ms` | `278.05 MiB` |
| `1920×1080` | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | **`9.2`** | `10 / 12` | **`108.7`** | `0.05 / 0.26 ms` | `95.46 MiB` |
| `1920×1080` | Mode `1` Hybrid + GI (`r_rtGI 1`) | **`16.5`** | `18 / 19` | **`60.6`** | `0.21 / 1.01 ms` | `325.51 MiB` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 1.0`) | **`22.2`** (`-2.6%`) | `23 / 24` | **`45.1`** (`+3.0%`) | `0.05 / 0.34 ms` | `467.89 MiB` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 0.75`) | **`14.3`** (`-1.4%`) | `17 / 18` | **`70.2`** (`+2.0%`) | `0.05 / 0.31 ms` | `276.02 MiB` |
| `2560×1440`* | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | **`14.0`** | `15 / 17` | **`71.6`** | `0.05 / 0.30 ms` | `145.20 MiB` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.50`) | **`12.4`** | `15 / 19` | **`80.4`** | `0.03 / 0.21 ms` | **`215.12 MiB`** |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.67`) | **`17.9`** | `19 / 19` | **`55.9`** | `0.04 / 0.26 ms` | `355.32 MiB` |

---

### 9.6 Spec-Compliance, Render-Thread Snapshot, Shader-Math & GPU/CPU Performance Round (9 December 2026)

Completed a fourth deep correctness, spec-compliance, and GPU/CPU optimization pass across the Vulkan RT stack (`VulkanDevice.cpp`, `VulkanDeviceSelection.cpp`, `VulkanDeviceSelectionTest.cpp`, `RenderSystem.cpp`, `RenderWorld_load.cpp`, `tr_subview.cpp`, `RayTracingScene.h/.cpp`, `vk_Backend.cpp`, `vk_GuiExecutor.cpp`, `vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`, 14 RT/volumetric GLSL shaders, and both pinned SPIR-V headers `rt_shaders_spv.h` and `volumetric_shaders_spv.h`):

- **Vulkan 1.3 Spec, Sync, Lifecycle & Threading Hardening:**
  - **Immutable per-frame render-thread CVar snapshot (`vkRTFrameSnapshot_t`):** Snapshotted all RT CVars and tiled-screenshot state once on the main thread in `VK_Backend_PrepareThreadedFrame()` (`vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`, `vk_GuiExecutor.cpp`) and switched `sharedSceneFrameCount` / `lastCinFrameCount` to `backEnd.frameCount`, eliminating mid-frame CVar tearing under `r_vkRenderThread 1/2`.
  - **Exact descriptor indexing & shared-memory gating:** Required `shaderSampledImageArrayNonUniformIndexing == VK_TRUE` in both `VK_SelectPhysicalDevice` and `VK_SelectProbeDevice` (`VulkanDeviceSelection.cpp` + unit test coverage in `VulkanDeviceSelectionTest.cpp`), checked `lim.maxComputeSharedMemorySize >= 12288u` (`VulkanDevice.cpp`), and gated `vkCtx.scalarBlockLayoutEnabled` on `enableRayTracing && selected.hasScalarBlockLayout`.
  - **Depth-stencil barriers, OOM cleanup, readback drain & world lifecycle:** Replaced `VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL` with `VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL` plus `VK_RT_DepthBarrierAspect(VkFormat)` for `D24_S8` / `D32F_S8` fallbacks; bound `vkCmdSetDepthBias(cmd, 0, 0, 0)` on G-buffer rendering; fixed `VK_RT_DestroyTargets(true)` OOM teardown and deferred-vector `vkDeviceWaitIdle` guards; drained `graphicsQueue` via `vkQueueWaitIdle` in `resumeAfterReadback` whenever RT is active or has pending retirements; added `VK_RayTracing_OnWorldChanged()` to `FreeRenderWorld` and `FreeWorld`; and added immediate static-pool LRU eviction (`VK_RT_EvictStaticPoolForSpace`) on `vmaVirtualAllocate` exhaustion plus exact fixed/per-slot `auxBufferBytes` VRAM tracking.
  - **Runtime ReSTIR/reference & HDR headroom flags:** Passed runtime `useReSTIR` (`0x10000u`) and `refAccum` (`0x20000u`) in `rt_pathtrace.comp` push constants with `reservoirs.items.length()` and `imageSize(accumBuffer).x > 1` guards; preserved `> 1.0` HDR headroom on display-referred `FMT_RGBA16F` scene targets when `r_hdrToneMap 1` or `r_bloom 1` is active (`unclampedDisplayHDR` bit `0x20000u` in `rt_composite.comp`) while keeping SDR `[0, 1]` clamping untouched.
- **Scene, Material, Winding & Shading Correctness:**
  - **Exact 22-bit G-buffer surface metadata (`RT_UnpackSurfaceMeta`):** Packed `matBits4 | (entId16 << 4u) | (entMode << 20u)` losslessly into `RGBA32F` `gWorldPosFlags.w` (`rt_gbuffer.frag`, `rt_common.glsl`), eliminating FP16 `> 2048` entity ID corruption and saving `gEmissiveFlags` fetches in `rt_ao.comp`, `rt_restir_di.comp`, and `rt_reflections.comp`.
  - **Quake 4 CW winding, zero-normal synthesis & deform/mirror/player-body parity:** Fixed `RT_EvaluateHit` front-face sign for Quake 4 CW `(p2 - p0) × (p1 - p0)` with `instDet < 0.0` flip and synthesized outward smooth normals in `VK_RT_PackVertices` when authored vertex normals are zero; aligned `tr_subview.cpp`'s `rtOwnsThisMirror` predicate with `VK_RayTracing_SurfaceOwnedByPathTracer`; skipped coplanar `drawnKeys` deforms (`DFRM_TURB` etc.) and `DFRM_RECTSPRITE`/`DFRM_TUBE` cards in `RayTracingScene.cpp` / `vk_RayTracing.cpp` / `vk_GuiExecutor.cpp`; honored `suppressShadowInViewID`, skipped suppressed non-shadow/translucent player head/teeth attachments from TLAS (fixing `r_rtPrimaryRays 1` player-head self-intersections: `airdefense1` primary-rays PSNR `+3.21 dB` -> `29.85 dB`), reserved up to 64 ambient light slots inside `RT_MAX_LIGHTS`, preserved `[0.0, 1.01]` `alphaTest` thresholds and `SL_AMBIENT` + `SL_DIFFUSE` texture separation, aligned solid `_white` emissives (`eLum > 0.02 || isLiveScreen`), initialized `VK_PBR_PrepareTransparentView` cleanly around Mode `2`, compared `prevProjMatrix` for tiled screenshots/zoom while keeping single-frame `screenshot` reference convergence intact, and fixed fog-pass `stageHasMatrix` falloff-slab clipping in `volumetric_inject.glsl`.
  - **Shader physics & unbiased ReSTIR temporal MIS:** Fixed `rt_restir_di.comp` Stage 0 temporal reuse with geometric sample validation (`ValidateTemporalSampleGeometry`), `c = 1.0` / `capM = 12.0` confidence, and unbiased dead-history retention in the pairwise MIS denominator (eliminating `+0.67 EV` partially-occluded survivorship bias; `airdefense1` Mode `2` jumped to **`35.26 dB` PSNR / `+0.0096 EV`** vs 64-frame unbiased reference); added two-pass 4-slot probe in `RT_IrradCacheDeposit`; applied `(1 - metallic)` diffuse bounce continuation in `rt_pathtrace.comp`; added `VdotH` Fresnel + Smith `G1(L)` + view-weapon skip in `rt_reflections.comp`; and decoupled Mode `2` specular variance from diffuse variance + added mirror-smooth (`roughness < 0.08`, `hitDist > 24`) wide-stride blur skip in `rt_denoise_atrous.comp`.
- **High-Impact GPU & CPU Optimizations:**
  - **Ray-budget & occupancy wins:** Added unbiased **1-shadow-ray RIS** over spatial light-grid cells for both `rt_pathtrace.comp` secondary bounces and `rt_reflections.comp` reflection hits (direct-accumulating `RT_LIGHT_NO_SHADOWS` lights at zero ray cost); skipped redundant primary shadow rays in `rt_pathtrace.comp` when ReSTIR Stage 1 keeps the canonical Stage 0-verified winner (`sampleData.z < 0.0`); reduced ReSTIR Stage 1 spatial taps `3 -> 2` and partitioned visible lights first (`nLights | (nVisLights << 16u)`) in `rt_light_grid.comp`; culled imperceptible (`< 0.2%` gain) rough-dielectric reflection rays before tracing; dropped Hybrid RTAO to 1-SPP blue-noise + Roberts R2 denoised by SVGF; switched all 3 initial PCSS probes in `interaction_rt_shadow.glsl` to `TerminateOnFirstHitEXT` (`RT_TraceShadowBlockerFast`) and early-discarded negligible classic shadow fragments; reused a single `rayQueryEXT` in `RT_TraceShadowVisibilitySoft`; scoped vertex loads (`-24 VGPRs`) and skipped bump/tangent fetches at `mipLod >= 2.5` in `RT_EvaluateHit`; fused `pow(pCol * fCol, 2.2)` with black-texel early-out in `RT_EvalIdTech4Light*`; specialized `pathtracePipeFast1Spp` (`PT_SINGLE_SPP=1`); and moved phase/extinction/fog attenuation above `ShadowVisibility()` with `< 2e-4` step culling, `limit * 4.5` early saturation exit, and interval-adaptive `2..8` blue-noise RT steps in `volumetric_inject.glsl`.
  - **LDS tiling, bandwidth & async GPU overlap:** Specialized `rt_denoise_atrous.comp` (`ATROUS_STEP_MODE` `0/1/2`) with 9 KiB workgroup shared-memory tiles (`10×10` step 1, `12×12` step 2) + early depth/normal rejection; added `10×10` LDS tiling to native 1:1 5-tap CAS in `rt_upscale.comp`; reduced `rt_temporal_grad.comp` Stage 0 from 9 taps to a 5-tap quincunx (`-44%` traffic); added `keyHi == 0u` empty-slot fast-skip in `rt_irradiance_cache.comp`; overlapped `VK_RT_RunLightGridBuild` with G-buffer rasterization and `VK_RT_RunIrradianceCacheResolve` with SVGF (synchronized by a unified frame-start compute barrier covering Stereo Eye `0 -> 1 ->` next frame); and added generation-stamped G-buffer material/descriptor/UBO caching plus `memcpy` 32-bit index upload in C++.

#### Round-4 Measured Verification & Uncapped RTX 4060 Results (`r_vkValidation 1` / `0`, staged `.install/`)

- **SPIR-V & Unit/Contract Validation:** `spirv-val --target-env vulkan1.3` passed **21/21** RT SPIR-V modules (all **8/8** pure-compute shaders verified stripped of `RayQueryKHR` / `RuntimeDescriptorArray`) and **4/4** volumetric SPIR-V modules; `openq4-vulkan-device-selection-test.exe` passed `68` renderer + `38` probe + `25` instance/presentation cases; `vk_shader_header_pin.py`, `roadmap_index_contract.py`, `performance_cvar_defaults.py`, and `repository_path_portability.py` all passed.
- **Full 10-scene Rule 6 qualification + 4 fallback drills + both 5-cycle soaks (`r_vkValidation 1`):** `exit 0`, **0 Vulkan validation errors**, **0 fatal errors**, **0 failures**; `0` changed pixels on all 7 SP closing Mode `0` checks; Mode `1` **10/10** within `±1/3 EV` (`-0.172` to `-0.009 EV`); Mode `2` (`airdefense2 -0.013`, `tram1 -0.083`, `hub1 -0.115`, `airdefense1_yard -0.122`, `q4dm4 -0.148`, `mcc_landing +0.208`, `storage2 -0.231`, `airdefense1 -0.295`, `q4dm1 -0.344`, `q4dm2 -0.504 EV`).
- **Converged 64-frame reference PSNR, PBR Linear HDR, HDR Bloom & Stress Suites (`r_vkValidation 1`, `0` Vulkan errors across every run):**
  - `game/airdefense1` static Mode `2` vs 64-frame unbiased reference: **`35.26 dB` PSNR (`+0.0096 EV`)** default with irradiance cache (`+2.10 dB` over `nocache` `33.16 dB` / `+0.0022 EV`), **`29.85 dB`** pure `r_rtPrimaryRays 1` (`-0.0651 EV`, zero player-head intersections).
  - `game/hangar1` 9-case PBR matrix (`2560×1440`): `disp` Mode `1` `-0.099 EV` / Mode `2` `+0.687 EV`, `linhdr` Mode `1` `-0.137 EV` / Mode `2` `+0.667 EV` (`0.020 EV` display-vs-linear-HDR parity), `preview` Mode `1` `-0.128 EV` / Mode `2` `+0.695 EV`.
  - `mp/q4dm1` `r_hdrToneMap 1 + r_bloom 1` headroom check, `game/medlabs` RT-12 glass/`r_rtPrimaryRays 1`, `reloadModels` + `reloadDecls` + `reloadImages` + live CVar churn under `r_vkRenderThread 1`, and all 4 stress cases (`rt13_volumetrics`, `rt13_stereo3d`, `cvar_and_reload_stress`, `renderthread_and_md5`): **0 Vulkan validation errors**, `0` fatal errors.
- **Uncapped RTX 4060 Laptop `benchmark` (`game/mcc_landing`, `r_vkValidation 0`, `com_maxFps 0`, `r_swapInterval 0`, Round 4 vs Round 3):**

| Resolution | Configuration | Round 3 | Round 4 Avg ms | Round 4 FPS | FPS Gain | Prepare CPU |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `1280×720` | Mode `0` Classic Vulkan | `1.5 ms / 680.3` | `1.4 ms` | `728.3` | `+7.1%` | `—` |
| `1280×720` | Mode `1` Hybrid | `7.6 ms / 131.9` | **`5.6 ms`** | **`179.7`** | **`+36.2%`** | `0.33 ms` |
| `1280×720` | Mode `1` Hybrid + RT-13 Volumetrics (`r_useShadowMap 0`) | `11.7 ms / 85.3` | **`7.9 ms`** | **`126.1`** | **`+47.8%`** | `0.31 ms` |
| `1280×720` | Mode `2` Path Traced (`r_rtScale 1.0`) | `11.5 ms / 87.2` | **`10.3 ms`** | **`96.9`** | **`+11.1%`** | `0.18 ms` |
| `1280×720` | Mode `2` Path Traced + RT-13 Volumetrics (`r_useShadowMap 0`) | `14.8 ms / 67.7` | **`11.7 ms`** | **`85.4`** | **`+26.1%`** | `0.32 ms` |
| `1280×720` | RT-13 Stereo 3D Mode `1` (`r_stereo3D 1`, `r_rtHalfResEffects 1`) | `5.5 ms / 183.1` | **`4.6 ms`** | **`215.4`** | **`+17.6%`** | `0.29 ms` |
| `1280×720` | RT-13 Stereo 3D Mode `2` (`r_stereo3D 1`, `r_rtScale 0.75`) | `7.9 ms / 126.5` | **`7.0 ms`** | **`143.0`** | **`+13.0%`** | `0.35 ms` |
| `1920×1080` | Mode `0` Classic Vulkan | `1.9 ms / 538.5` | `1.6 ms` | `613.8` | `+14.0%` | `—` |
| `1920×1080` | Mode `1` Hybrid (full-res) | `15.6 ms / 64.2` | **`11.8 ms`** | **`85.0`** | **`+32.4%`** | `0.47 ms` |
| `1920×1080` | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | `9.2 ms / 108.7` | **`7.7 ms`** | **`129.9`** | **`+19.5%`** | `0.23 ms` |
| `1920×1080` | Mode `1` Hybrid + GI (`r_rtGI 1`) | `16.5 ms / 60.6` | **`13.2 ms`** | **`76.0`** | **`+25.4%`** | `0.52 ms` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 1.0`) | `22.2 ms / 45.1` | **`21.5 ms`** | **`46.5`** | **`+3.1%`** | `0.39 ms` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 0.75`) | `14.3 ms / 70.2` | **`12.7 ms`** | **`78.6`** | **`+12.0%`** | `0.24 ms` |
| `2560×1440`* | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | `14.0 ms / 71.6` | **`11.8 ms`** | **`85.0`** | **`+18.7%`** | `0.28 ms` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.50`) | `12.4 ms / 80.4` | **`11.3 ms`** | **`88.6`** | **`+10.2%`** | `0.27 ms` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.67`) | `17.9 ms / 55.9` | **`16.6 ms`** | **`60.4`** | **`+8.1%`** | `0.28 ms` |

---

### 9.7 Hardware GPU Phase Profiling, PBR & View-Weapon Parity, Spec-Safety & Path-Tracer Acceleration Round (10 December 2026)

Completed a fifth deep correctness, PBR parity, Vulkan spec-compliance, and GPU optimization pass across the Vulkan RT stack (`VulkanGpuFrameTiming.h/.cpp`, `tr_subview.cpp`, `vk_Interactions.cpp`, `vk_PostProcess.cpp`, `vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`, 16 RT/volumetric GLSL shaders, and both pinned SPIR-V headers `rt_shaders_spv.h` and `volumetric_shaders_spv.h`):

- **Critical Correctness, PBR Parity & Vulkan 1.3 Compliance:**
  - **Cold-start `r_rtPrimaryRays 1` moments clear & toggle safety (`vk_RayTracingPasses.cpp`):** Added `VK_IMAGE_USAGE_TRANSFER_DST_BIT` to `eye.moments[0..1]` (eliminating `VUID-vkCmdClearColorImage-image-00002` when launching directly with `+set r_rtPrimaryRays 1`) and tracked `gbufClearedForPrimaryRays` so runtime `0 -> 1` transitions clear stale G-buffer attachments cleanly.
  - **View-weapon self-shadow fix (`vk_RayTracing.cpp`, `rt_common.glsl`):** Masked out `RT_MASK_PLAYER_BODY` on `weaponDepthHack` / `entityMode == 3u` view-weapon shadow queries (`RT_SHADOW_MASK_SKIP_NOSELF & ~RT_MASK_PLAYER_BODY`), eliminating the `-2.02 EV` pitch-black player-torso shadow across the rear of the view weapon in both Mode `1` (`hangar1` PBR Mode `1` tightened from `-0.137` to **`-0.001 EV`** linear HDR / **`+0.009 EV`** display) and Mode `2`.
  - **Native PBR BRDF, rough-metal, AO & 2-layer blend parity (`vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`, `rt_gbuffer.frag`, `rt_common.glsl`, `rt_pathtrace.comp`):** Matched `pbr_direct.glsl` / `PBRMath.h` height-correlated Smith GGX visibility (`PBRVisibilitySmithGGX`) and directional albedo (`RT_PBRSpecularAlbedo`), scaled PBR rough-metal first-bounce glossy & MIS emissive paths via `smoothMetal` (`hangar1` Mode `2` full-frame linear luminance `linEV = -0.096 EV`, ceiling `+2.02 -> +1.09 EV`, right-wall linear `+0.58 -> +0.34 EV`), packed authored PBR `orm.r` AO into `outEmissiveFlags.a` and applied it to PBR ambient/indirect diffuse, gated PBR classification strictly on `PBR_WORKFLOW_METALLIC_ROUGHNESS`, guarded `diffuseColor` tint overwrite on PBR stages, honored `SVC_INVERSE_MODULATE` on `pbr.blendLayer`, and rejected cubemap / non-`TG_EXPLICIT` `SL_AMBIENT` emitters unless `isLiveScreen` while skipping `outEmissive` on `RT_TEX_INVALID`.
  - **Mandatory Vulkan 1.3 formats, shadow-ring fallback & lifecycle hardening:** Switched `tempGrad[0..1]` from `RGBA16F` to mandatory `VK_FORMAT_R8G8B8A8_UNORM` (`rgba8`, `-50%` footprint, zero `StorageImageExtendedFormats` requirement), increased `RT_SHADOW_DRAW_RING_BYTES` to `4 MiB` with clean per-draw `pipelineUnshadowed` fallback on overflow (`vk_Interactions.cpp`), raised `RT_MAX_COMPACT_QUERIES` to `1024u`, added `vkRTPrepareSlotGuard_t` RAII teardown on early `PrepareView` failure, added `SHADER_STORAGE_READ_BIT` to early light-grid barriers, snapshotted `lightScale` / `rShadows` into `vkRTFrameSnapshot_t` (`vk_PostProcess.cpp`), excluded `DI_XRAY_RENDER` / `DI_REFRACTION_RENDER` from `RT_CLASS_MIRROR` and `tr_subview.cpp` suppression (`r_rayTracing >= 2`), excluded fading decals (`surf->decalColorCache != NULL`) from Mode `2` path-tracer ownership, skipped bind-pose CPU `emissiveTris` on GPU-skinned models, fixed sign-preserving cofactor normal transforms (`rt_gbuffer*.vert`, `interaction_rt_shadow.vert`, `RT_TransformNormal`) and backface bitangent flip (`rt_gbuffer.frag`), fixed `RT_TraceShadowBlockerFast` closest-hit PCSS blocker reporting (omitting `TerminateOnFirstHitEXT` on blocker probes so PCSS receives the true closest occluder distance), fixed axis-aligned ray reciprocal sign preservation in `volumetric_inject.glsl`, fixed `rt_reflections.comp` horizon-shadowed `hitDist`, fixed Lagarde specular occlusion (`roughness * roughness`) in `rt_composite.comp`, fixed linear HDR overshoot/alpha in `rt_upscale.comp`, fixed Mode `2` `stdDevS` floor in `rt_denoise_atrous.comp`, and batched descriptor updates + reported `hotVRAM(dv=.. inst=.. mat=.. lgt=..)` and full fixed/per-slot `auxBufferBytes` in `rendererVulkanRTInfo`.
- **Hardware GPU Phase Instrumentation (`VulkanGpuFrameTiming.h/.cpp`, `vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`):**
  - Widened `VulkanGpuFrameTiming` phase masks from 32-bit `unsigned` to 64-bit `std::uint64_t` and added 11 dedicated RT GPU timestamp phases (`rtPrepare`, `rtGBuffer`, `rtReSTIR0`, `rtReSTIR1`, `rtPathTrace`, `rtAOGI`, `rtRefl`, `rtIrradResolve`, `rtSVGFTemporal`, `rtSVGFAtrous`, `rtCompositeUpscale`) visible in `r_vkGpuPhaseProfile`.
- **High-Impact GPU Optimizations (`+18.9%` FPS on Native 1080p Path Tracing):**
  - **Path tracer & bounce efficiency (`rt_pathtrace.comp`, `rt_common.glsl`, `vk_RayTracingPasses.cpp`):** Added 3rd compute specialization constant `PT_USE_RESTIR` (`pathtracePipeFast1SppReSTIR`), split primary direct vs unified 1-shadow-ray `EvaluateBounceDirectRIS` (folding bounce-0 emissives into the same RIS reservoir with deferred single `RT_EvalBRDFSplitEx` and `RT_TraceShadowVisibilityFast`), queried the irradiance cache *before* `RT_EvaluateHit` via lean `RT_EvaluateHitGeoOnly`, added cone-angle mip scaling + diffuse bounce-0 bump skip (`mip >= 2.5`), and lowered `RT_IRRAD_MAX_DEPOSITS_PER_FRAME` to `256u` with 1/8 warm-voxel thinning and atomic-free `RT_IrradCacheQuery`.
  - **ReSTIR-DI, Hybrid shadows & volumetrics (`rt_restir_di.comp`, `interaction_rt_shadow.glsl`, `volumetric_inject.glsl`, `rt_common.glsl`):** Added lazy `RT_EvalIdTech4LightDirectByIdx` + 3-vertex hemisphere early-out + tiny-solid-angle Arvo bypass (`< 0.005 sr`), Stage 0D `pVis` reuse in Stage 0E, exact symmetric constant-confidence temporal MIS (`temporalCapM = 12.0`), adaptive 1-tap spatial reuse (`c_c >= 6.0`) with zero-ray same-light/same-point fast path (`dot(dPt, dPt) <= 0.25` penumbra guard), Hybrid PCSS `vRim1` short-circuit + hard-shadow angular cutoff (`softRadius < baseDist * 0.004`) + light-gain-scaled fringe culling, and `RT_TraceShadowVisibilityFast` in `volumetric_inject.glsl`, `rt_ao.comp`, and `rt_reflections.comp`.
  - **FP16 LDS SVGF & overlapped irradiance resolve (`rt_denoise_atrous.comp`, `rt_denoise_temporal.comp`, `vk_RayTracingPasses.cpp`):** Packed all 5 à-trous tiles into `5,760 B` FP16 LDS (`uvec2[144]`) with pre-normalized `sNR` and fused `exp()`, added `1,600 B` FP16 LDS 3×3 specular neighborhood clamping + zero-weight bilinear skip in `rt_denoise_temporal.comp` / `rt_composite.comp`, and moved `VK_RT_RunIrradianceCacheResolve` right after composite/upscale with its leading barrier merged into the `atrous -> composite` flush (`0.056 ms` GPU).

#### Round-5 Measured Verification, Per-Pass GPU Profile & Uncapped RTX 4060 Results (`r_vkValidation 1` / `0`, staged `.install/`)

- **SPIR-V, Unit & Contract Validation:** `spirv-val --target-env vulkan1.3` passed **21/21** RT modules (**8/8** pure-compute stripped of `RayQueryKHR` / `RuntimeDescriptorArray` / `ShaderNonUniform` / `StorageImageExtendedFormats`) and **4/4** volumetric modules; `openq4-vulkan-device-selection-test.exe` (`68/38/25`) and all 4 Python contract checks (`vk_shader_header_pin.py`, `roadmap_index_contract.py`, `performance_cvar_defaults.py`, `repository_path_portability.py`) passed.
- **Full 10-scene Rule 6 qualification + 4 fallback drills + both 5-cycle soaks + cold-start `r_rtPrimaryRays 1` + PBR/HDR/Stress (`r_vkValidation 1`):** `exit 0`, **0 Vulkan validation errors**, **0 fatal errors**, **0 failures** across every run; `0` changed pixels on all 7 SP closing Mode `0` checks; Mode `1` **10/10** within `±1/3 EV` (`-0.175` to `-0.009 EV`); Mode `2` (`airdefense2 -0.037`, `hub1 -0.111`, `tram1 -0.115`, `q4dm4 -0.148`, `airdefense1_yard -0.176`, `mcc_landing +0.190`, `storage2 -0.234`, `airdefense1 -0.322`, `q4dm1 -0.346`, `q4dm2 -0.517 EV`). `game/hangar1` 9-case PBR matrix (`2560×1440`, `r_vkValidation 1` 0 errors, `hotVRAM(dv=1 inst=1 mat=1 lgt=1)`): Mode `1` **`+0.009 EV`** display / **`-0.001 EV`** linear HDR / **`-0.020 EV`** float preview; Mode `2` full-frame linear luminance **`-0.096 EV`**. Cold-start `+set r_rtPrimaryRays 1` + live `1 -> 0 -> 1` toggle, `reloadModels`/`reloadDecls`/`reloadImages` under `r_vkRenderThread 1`, `airdefense1` 64-frame reference (`ad1_m2_primary -0.055 EV` / `28.86 dB` PSNR), `medlabs` RT-12 glass, `q4dm1` HDR ToneMap+Bloom, and all 4 RT stress suites passed with **0 Vulkan validation errors**.
- **1080p Hardware `VulkanGpuFrameTiming` (`r_vkGpuPhaseProfile 60`, `game/mcc_landing`, `1920×1080`, RTX 4060 Laptop, `r_vkValidation 0`):**

| GPU Phase | Mode `1` Hybrid | Mode `1` + GI | Mode `2` Full (`1.0×`) | Mode `2` (`0.75×`) |
| --- | ---: | ---: | ---: | ---: |
| `rtPrepare` | `0.147 ms` | `0.147 ms` | `0.152 ms` | `0.148 ms` |
| `rtGBuffer` | `0.370 ms` | `0.370 ms` | `0.369 ms` | `0.206 ms` |
| `worldLights` (Mode `1` RT shadows) | `3.993 ms` | `3.989 ms` | — | — |
| `rtReSTIR0` / `rtReSTIR1` | — | — | `2.517 / 1.432 ms` | `1.441 / 0.801 ms` |
| `rtPathTrace` | — | — | `7.161 ms` | `4.011 ms` |
| `rtAOGI` / `rtRefl` | `1.111 / 0.503 ms` | `2.027 / 0.509 ms` | — | — |
| `rtIrradResolve` | — | `0.057 ms` | `0.056 ms` | `0.062 ms` |
| `rtSVGFTemporal` / `rtSVGFAtrous` | `0.601 / 1.754 ms` | `0.775 / 1.925 ms` | `1.532 / 1.938 ms` | `0.882 / 1.108 ms` |
| `rtCompositeUpscale` | `0.436 ms` | `0.494 ms` | `0.692 ms` | `0.840 ms` |
| **`worldView` GPU Total** | **`9.619 ms`** (`104.0 GPU FPS`) | **`11.003 ms`** (`90.9 GPU FPS`) | **`16.502 ms`** (`60.6 GPU FPS`) | **`10.155 ms`** (`98.5 GPU FPS`) |

- **Uncapped RTX 4060 Laptop `benchmark` (`game/mcc_landing`, `r_vkValidation 0`, `com_maxFps 0`, `r_swapInterval 0`, Round 5 vs Round 4):**

| Resolution | Configuration | Round 4 | Round 5 Avg ms | Round 5 FPS | FPS Delta | Prepare CPU |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `1280×720` | Mode `0` Classic Vulkan | `1.4 ms / 728.3` | `1.1 ms` | `944.1` | `+29.6%` | `—` |
| `1280×720` | Mode `1` Hybrid *(exact PCSS closest blocker)* | `5.6 ms / 179.7` | `6.4 ms` | `156.4` | `-13.0%` | `0.32 ms` |
| `1280×720` | Mode `1` Hybrid + RT-13 Volumetrics (`r_useShadowMap 0`) | `7.9 ms / 126.1` | **`7.6 ms`** | **`131.2`** | **`+4.0%`** | `0.26 ms` |
| `1280×720` | Mode `2` Path Traced (`r_rtScale 1.0`) | `10.3 ms / 96.9` | **`9.8 ms`** | **`102.2`** | **`+5.5%`** | `0.23 ms` |
| `1280×720` | Mode `2` Path Traced + RT-13 Volumetrics (`r_useShadowMap 0`) | `11.7 ms / 85.4` | **`11.2 ms`** | **`89.1`** | **`+4.3%`** | `0.29 ms` |
| `1280×720` | RT-13 Stereo 3D Mode `1` (`r_stereo3D 1`, `r_rtHalfResEffects 1`) | `4.6 ms / 215.4` | **`4.4 ms`** | **`227.3`** | **`+5.5%`** | `0.14 ms` |
| `1280×720` | RT-13 Stereo 3D Mode `2` (`r_stereo3D 1`, `r_rtScale 0.75`) | `7.0 ms / 143.0` | **`6.6 ms`** | **`150.7`** | **`+5.4%`** | `0.31 ms` |
| `1920×1080` | Mode `0` Classic Vulkan | `1.6 ms / 613.8` | `1.8 ms` | `559.4` | `-8.9%` | `—` |
| `1920×1080` | Mode `1` Hybrid (full-res) | `11.8 ms / 85.0` | **`11.1 ms`** | **`90.5`** | **`+6.5%`** | `0.40 ms` |
| `1920×1080` | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | `7.7 ms / 129.9` | `7.9 ms` | `126.1` | `-2.9%` | `0.26 ms` |
| `1920×1080` | Mode `1` Hybrid + GI (`r_rtGI 1`) | `13.2 ms / 76.0` | **`12.4 ms`** | **`80.4`** | **`+5.8%`** | `0.30 ms` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 1.0`) | `21.5 ms / 46.5` | **`18.1 ms`** | **`55.3`** | **`+18.9%`** | `0.43 ms` |
| `1920×1080` | Mode `2` Path Traced (`r_rtScale 0.75`) | `12.7 ms / 78.6` | **`12.0 ms`** | **`83.5`** | **`+6.2%`** | `0.19 ms` |
| `2560×1440`* | Mode `1` Hybrid (`r_rtHalfResEffects 1`) | `11.8 ms / 85.0` | `12.0 ms` | `83.7` | `-1.5%` | `0.21 ms` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.50`) | `11.3 ms / 88.6` | **`10.3 ms`** | **`96.7`** | **`+9.1%`** | `0.31 ms` |
| `2560×1440`* | Mode `2` Path Traced (`r_rtScale 0.67`) | `16.6 ms / 60.4` | **`15.5 ms`** | **`64.6`** | **`+7.0%`** | `0.35 ms` |

---

### 9.8 Sub-Pixel Halton-Jittered RT TAAU & 3D World-Space RT-Lit Translucent Particles (10 December 2026)

Completed a clean-room GPLv3 upgrade adding sub-pixel temporal anti-aliasing upscaling (`r_rtTAAU`) and 3D world-space ray-traced illumination for translucent BSE smoke and dust (`r_rtLitParticles`) across `tr_local.h`, `RenderSystem_init.cpp`, `vk_ExecutorHooks.h`, `vk_GuiExecutor.cpp`, `vk_RayTracing.h/.cpp`, `vk_RayTracingPasses.cpp`, 10 RT GLSL shaders (including new `rt_present_cas.frag`, `soft_particle_rt.vert`, and `soft_particle_rt.frag`), `rt_shaders_spv.h` (24 pinned RT shaders), and `tools/tests/vk_shader_header_pin.py`:

- **Sub-Pixel Halton-Jittered RT TAAU (`r_rtTAAU`, default `1`):**
  - **Per-eye 16-phase Halton (2, 3) sub-pixel jitter & texture LOD bias (`vk_RayTracingPasses.cpp`, `rt_gbuffer*.vert`, `rt_gbuffer.frag`):** Jitters the RT G-buffer projection (`gl_Position.xy += jitterNdc.xy * vCurClip.w`) while keeping `vCurClip` and `vPrevClip` strictly unjittered so `gMotionGeoN.xy` motion vectors remain jitter-free across rigid, skinned, and `cl_gunfov` view-weapon geometry. Applies `log2(traceScale)` negative mip bias (`gb.jitterNdc.z`) during sub-native TAAU G-buffer sampling so Halton sub-pixel phases sample native-resolution mip-0 texels instead of blurred trace-resolution mips.
  - **Jitter-compensated trace-resolution temporal passes (`rt_denoise_temporal.comp`, `rt_restir_di.comp`, `rt_temporal_grad.comp`):** Uploads `jitterInfo = (curJitterPx.xy, prevJitterPx.xy)` in `RTFrameParams` (`464` bytes) and compensates `prevUV` by `(prevJitterUV - curJitterUV)` on motion reprojection and `+ prevJitterUV` on static/virtual-depth fallbacks.
  - **Temporal sub-pixel supersampling & zero-VRAM post-TAAU RCAS (`rt_upscale.comp`, `rt_present_cas.frag`, `vk_GuiExecutor.cpp`):** Extends `rt_upscale.comp` with nearest-depth 3×3 motion dilation, tight native-pixel-footprint Halton sub-pixel splatting (`exp(-6.5 * d²)`, `dNative` hit weighting), 5-tap Catmull-Rom bicubic history resampling, Karis/Lottes tone-mapped YCoCg Salvi variance clipping coupled with motion-gated SVGF disocclusion (`moments.z`) and bidirectional anti-lag (`temporalGrad.r`), and unsharpened ping-pong `eye.taauHistory[0..1]` (`VK_FORMAT_R16G16B16A16_SFLOAT`, lazily allocated per eye and replacing `vkRTPass.upscaleOut` for only `+1` native `RGBA16F` net VRAM, reclaimed immediately when `r_rtTAAU 0` or switching to Mode `1`). Runs 5-tap contrast-adaptive sharpening (`rt_present_cas.frag`) directly during fullscreen presentation (`VK_Exec_DrawFullViewTextureCAS`, falling back cleanly to `VK_Exec_DrawFullViewTexture` during 2-MRT `VK_HDRScene_Accumulating()`). Also tightened `vkRTSnap.tiledScreenshot` so 1×1 window-sized `screenshot` captures preserve exact displayed TAAU/ReSTIR/reference state while genuine multi-tile captures still isolate per-tile state.
- **3D World-Space RT-Lit Translucent BSE Smoke/Dust (`r_rtLitParticles`, default `1`):**
  - **Exact 3D world-space volumetric smoke lighting (`soft_particle_rt.vert`, `soft_particle_rt.frag`, `vk_RayTracing.cpp`, `vk_RayTracingPasses.cpp`, `vk_GuiExecutor.cpp`):** Routes alpha-blended BSE effects (`DSF_BSE_EFFECT`, `GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA`) through `soft_particle_rt` while leaving additive emissives (fire, sparks, plasma) untouched on classic `soft_particle.frag`. Reuses `vkRTPass.shadowInterLayout` (Set 6 96-byte `vkRTLitParticleBlock_t`, Set 7 unified RT scene set with readonly `rtLightGrid` binding 14 and `rtIrradResolved` binding 16 exposed to `FRAGMENT | COMPUTE`, keeping `rtIrradAccum` binding 15 strictly compute-only). Preserves exact soft-particle depth fading when `r_softParticles 1` (and cleanly disables depth fade when `r_softParticles 0`), evaluates up to 8 spatial light-grid lights with normalized Henyey-Greenstein forward scattering (`g = 0.25`) and up to 4 hardware `RT_TraceShadowVisibilityFast` TLAS shadow rays, plus overlapping ambient lights and a 2-direction world-space irradiance cache query (`RT_IrradCacheQuery`), with full Sync2 `COMPUTE -> FRAGMENT` and cross-frame `FRAGMENT -> COMPUTE/TRANSFER` synchronization across both Mode `1` (including shadows-only Mode `1`) and Mode `2`.

#### Round-6 Measured Verification & 1440p RTX 4060 Results (`r_vkValidation 1` / `0`, staged `.install/`)

- **SPIR-V & Contract Validation:** All **24/24** RT SPIR-V modules compiled and passed `spirv-val --target-env vulkan1.3`; `vk_shader_header_pin.py`, `performance_cvar_defaults.py` (`926` cvars, `+2` added), `roadmap_index_contract.py`, and `repository_path_portability.py` all passed.
- **Full Validation Matrix (`r_vkValidation 1`, `0` Vulkan errors across every run):**
  - Live 1440p (`2538×1312`) toggle matrix on `game/airdefense1` (`r_rtTAAU 1 -> 0 -> 2 -> 1`, `r_rtScale 0.50 -> 1.0 -> 0.67`, Mode `1` shadows-only + `r_rtLitParticles 1`, Mode `1` GI + `r_softParticles 0` + `r_rtLitParticles 1`, and Stereo 3D `r_stereo3D 1` + `r_rtScale 0.75` + `r_rtTAAU 1`): **0 Vulkan validation errors**, confirmed `first 3D RT-lit translucent particle stage drew (gfx/effects/smoke/cloud_alpha)`, net TAAU VRAM delta `+25.40 MiB` (`312.57 -> 337.97 MiB`, reclaimed immediately on `r_rtTAAU 0` / Mode `1`).
  - `game/hangar1` PBR Mode `2` (`r_rtScale 0.67`, `r_rtTAAU 1`, `r_rtLitParticles 1`): **0 Vulkan validation errors**, `targets = 212.84 MiB`.
  - **Full 10-scene Rule 6 qualification + 4 fallback drills + both 5-cycle multi-map soaks (`r_vkValidation 1`):** **0 Vulkan validation errors**, **0 fatal errors**, **`0` changed pixels** on all 7 SP closing Mode `0` captures; Mode `1` **10/10** within `±1/3 EV` (`-0.160` to `-0.009 EV`); Mode `2` (`airdefense2 +0.044`, `hub1 -0.069`, `tram1 -0.081`, `storage2 -0.141`, `q4dm4 -0.156`, `mcc_landing +0.224`, `airdefense1_yard -0.242`, `airdefense1 -0.305`, `q4dm1 -0.347`, `q4dm2 -0.513 EV`).
- **Visual Fidelity & Uncapped 1440p RTX 4060 Laptop `benchmark` (`game/airdefense1`, `r_postAA 0`, `r_vkValidation 0`, `com_maxFps 0`, `r_swapInterval 0`):**
  - Static `mp/q4dm1` 1440p (`2538×1312`) `r_rtScale 0.50` center wall vs native 1440p: Halton-jittered `r_rtTAAU 1` reaches **`30.66 dB` PSNR (`RMSE 7.475`)** vs spatial Lanczos-2 `r_rtTAAU 0` **`29.39 dB` (`RMSE 8.653`, `+1.27 dB`)** while eliminating 2×2 staircase aliasing on diagonal geometry and overhead grates.

| Resolution | Path Traced Configuration (`game/airdefense1`) | Avg Frame Time | FPS | vs Native 1440p | RT Targets VRAM |
| --- | --- | ---: | ---: | ---: | ---: |
| `2560×1440`* | `r_rtScale 1.00`, `r_rtTAAU 0` (Native) | `27.3 ms` | `36.6 FPS` | `1.00×` | `838.52 MiB` |
| `2560×1440`* | `r_rtScale 1.00`, `r_rtTAAU 2` (Native AA) | `30.1 ms` | `33.3 FPS` | `0.91×` | `863.93 MiB` |
| `2560×1440`* | `r_rtScale 0.67`, `r_rtTAAU 1` (Quality TAAU + RCAS) | **`16.9 ms`** | **`59.1 FPS`** | **`+61%`** | `477.61 MiB` |
| `2560×1440`* | `r_rtScale 0.50`, `r_rtTAAU 0` (Spatial Lanczos-2) | `13.1 ms` | `76.2 FPS` | `+108%` | `312.57 MiB` |
| `2560×1440`* | `r_rtScale 0.50`, `r_rtTAAU 1` (Performance TAAU + RCAS) | **`13.3 ms`** | **`75.5 FPS`** | **`+106%`** (`+0.2 ms` vs spatial) | `337.97 MiB` |

---

## 10. Governance Decisions: External Denoiser/Upscaler Seam & Opt-In Emissive Authoring (RT-14, 9 December 2026)

Decision recorded under Product Rules 2, 3, 5, and 6 before any implementation work:

### 10.1 Optional External Denoiser / Upscaler Backend Seam (Rule 5)

- **Decision: Keep the clean-room GPLv3 built-in pipeline as the sole default and defer adding any external denoiser/upscaler backend seam until RT-07 cross-vendor qualification closes.**
- **Rationale & Licensing Boundary:**
  - openQ4's built-in GPLv3 SVGF + SH1 detail recovery + 64×64 Void-and-Cluster blue noise + world-space radiance cache + joint-bilateral Lanczos-2/CAS pipeline already clears every RT-01 performance and quality target (`92.0 FPS` @ 720p full-res, `68.8 FPS` @ 1080p `0.75×`, `87.1 FPS` @ 1440p `0.50×`, `42.5–45.5 dB` 64-frame converged PSNR) with zero vendor lock-in and zero binary redistribution complications.
  - Proprietary or source-restricted vendor SDKs (DLSS-RR, Streamline, NRD, XeSS) are incompatible with statically linking into GPLv3 binaries and must never be vendored into `src/` or shipped in default openQ4 release archives.
  - Even for permissively licensed open-source upscalers/denoisers (e.g., MIT/Apache-2.0 FSR 2/3), introducing a second backend before RT-07 finishes Linux x64 and AMD/Intel Arc RT qualification risks fragmenting debugging and letting the clean-room default rot.
- **Conditions for Future Promotion (if reopened after RT-07):**
  1. Strict GPLv3 compatibility (MIT/BSD/Apache-2.0 source subproject or user-supplied runtime-loaded plugin boundary with no proprietary SDK redistributed by openQ4).
  2. Clean, zero-error fallback to the built-in GPLv3 denoiser/upscaler whenever the optional backend is absent, disabled, or fails initialization.
  3. Built-in clean-room path remains the default (`0`) and continues to pass all Rule 6, PSNR, and performance gates independently.
  4. Promoted into a dedicated implementation roadmap item only after RT-07 closes on Linux x64 and a second GPU vendor.

### 10.2 Opt-In Modder / Enthusiast Emissive-Lighting Authoring Mode (Rule 2 & Rule 6)

- **Decision: Defer implementation; permit only as a future strictly opt-in developer/mod authoring feature (`r_rtAuthoringMode 0` default), permanently segregated from stock defaults, pure servers, and Rule 6 qualification.**
- **Rationale & Boundaries:**
  - Rule 2 (*Stock assets only*) and Rule 6 (*Faithful to the authored lighting*) guarantee that openQ4 ships no per-map lighting tables or content overrides and preserves Quake 4's authored look out of the box.
  - Modders and PBR remaster authors (such as `openQ4-Remaster`) already control surface material albedo, roughness, metallic, emissive maps, and 2-layer `blendLayer` shading directly through authored `pbr { ... }` material declarations — which Mode `1` and Mode `2` honor natively without breaking Rule 2 or Rule 6.
  - If live per-map emitter overrides or interactive RT relighting tools are ever promoted to an implementation task, they must obey four non-negotiable gates:
    1. **Strictly off by default (`0`)** and never enabled by any graphics preset or map load.
    2. **Pure-server & competitive isolation (Rule 3):** forcibly disabled on pure multiplayer servers and never permitted to alter gameplay visibility, simulation, demos, or pure checks.
    3. **External mod/user-data only:** override decls live strictly in mod/user save directories and never ship in `baseoq4/` or engine binaries.
    4. **Zero impact on Rule 6:** all stock qualification harnesses continue running exclusively with authoring mode disabled.
