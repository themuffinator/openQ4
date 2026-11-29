# SYSTEM performance presets

SYSTEM uses the same nine performance profiles and hardware-detection policy as
the existing engine commands (seven until Maximum and Low were added; the dated
sections below describe the ladder as it stood on their date). `framework/PerformancePreset` owns the profile
records, their ordered 54 assignments and the read-only detection decision.
No profile and no detection result owns the render scale (`r_screenFraction`)
or the display mode; see "Presets keep native resolution" below.
Common retains its original setters, readback checks, modified flags and rollback;
it publishes the selected profile name only after all other writes succeed.

The retained settings service exposes two typed draft operations:

| Operation | Arguments | Result |
| --- | --- | --- |
| `settings.system.preset` | One string, `name` | Expand Minimum, Low Power, Low, Performance, Balanced, Enhanced, Quality, Ultra or Maximum into the current draft. |
| `settings.system.autodetect` | None | Observe the existing platform/memory signals and expand the selected profile into the current draft. |

These operations validate the entire merged draft. They replace exactly the
54 profile fields and preserve the other 24 catalog fields, including custom
Brightness and Ambient Brightness edits. They do not set CVars, run commands,
restart devices or persist configuration. The complete local Number draft
barrier also applies to these bulk changes.

`SettingsTransaction::EditGenerated` holds the owner and reentrancy guard while
the producer observes capabilities and builds the candidate. Invalid profiles,
unavailable observations, owner closure, attempted nested mutation, failed
validation or a caught allocation failure leave the previous draft intact.
Publication follows successful construction of the caller's result object. This
also covers the allocating result-copy boundary in MSVC's debug standard library.

Detection observes the live renderer snapshot. Hardware/capability constraints
precede platform power hints; CPU ISA is not a GPU performance score. It does
not invent a benchmark or treat memory size as measured frame-rate performance.

The emitter limit now declares its local archive policy at registration, so
lower preset drafts can edit it without relying on a previous legacy preset
command. Refresh rate, sky rendering and generated-image cache preferences
also declare their archive policy. A production-method regression checks the
actual declarations, effective protection and exact configuration selection;
unrelated renderer diagnostics and explicitly protected values stay protected.

The isolated and root standalone suites compile the production model and
transaction and exercise the actual Common, SYSTEM host, service and adapter
method bodies. Golden profiles, detection boundaries, all 54 assignments,
untouched values, reentry, failed allocation, legacy flag/value restoration and
the local draft barrier are covered. Windows and Linux sanitizer runs also
reject compiled behavioral mutations. The separate MSVC debug-library test
targets result storage; it does not claim recovery from termination inside
third-party `noexcept` operations or persistent process-wide memory exhaustion.

The opt-in production page places the selector and Auto-Detect action in a
wrapping band above the existing image/render columns. Their editable vector
parts come from the existing Post AA selector and Back button. All twelve language
tables supply the existing profile labels and Auto-Detect text. The compact
selector places its title and value on one row when they fit and wraps them
when translations need more room. Both controls
require an open, idle editing session without a confirmation, discard dialog
or unfinished local Number edit. Named Auto-Detect events use the same guard.

Popup highlight is transient. Selecting an option sends a typed proposal;
the service's authoritative draft readback precedes acknowledgement. Rejected
proposals preserve the accepted selection. Draft and baseline aliases survive
source-bound resource recreation without replaying an action.

The actual Runtime/RmlUi suite covers all seven profiles and combinations of
locale, wider deterministic glyph metrics, density and resized viewport.
It inspects every popup label, the longest collapsed translation, popup bounds
and focused Auto-Detect reveal. Opening-layout checks also preserve complete
footer targets, flowing status text and room for numeric controls at 200%.
The status and actions share a wrapping footer, while explicit button widths
prevent accidental full-row flex sizing. Buttons retain 44 dp minimum targets
and the visual contract's 18/24 dp action typography. Its counted host does not qualify the actual
engine font, device or settings-service route; gameplay captures provide
separate evidence for those integration boundaries.

Apply was gated at this increment. Since 10 November 2026 a preset or
Auto-Detect drafted on the page applies through the
[combined executor](settings-effect-execution.md#combined-executor): one
journaled attempt that restarts the renderer device and, for a speaker layout
or EFX change, the sound device, as the stock page's `applyPerformancePreset`
and APPLY did. Two settings finish at the next start and the page says so
(`image_ignoreHighQuality`, `s_maxSoundsPerShader`). The checked image and
audio results described in [effect execution](settings-effect-execution.md)
are not part of that executor. The complete page, editor, supported platforms,
all 271 migrations and final product gates remain unaccepted.

## Maximum-quality revision, 27 October 2026

Ultra now requests the maximum stable AA, shadow and post-processing quality;
Quality supplies intermediate costs. The [player guide](../../user/display-settings.md#performance-presets)
records the values and the distinction between quality and artistic controls.
The V3 SYSTEM catalog introduced 74 fields including shadow point resolution, filtering, atlas,
four-cascade policy, object vectors, post sample counts, HDR target policy and
diffuse mip reduction. The authored
page declares matching draft/baseline state. Effect-plan catalog V3 preserves
V1/V2 definitions; old display journals acquire newly added fields from the
current read without claiming ownership of them. Historical effect journals
retain their original catalog requirement.

On 28 October 2026 the user changed the fullscreen airdefense performance goal
to **Quality**, the preset immediately below Ultra, at 2560 x 1440 with the
Remastered HUD. Its 144 FPS cap is disabled for measurement; its graphics
settings are unchanged. The threshold remains **every measured frame <=6.67 ms**.
Earlier Ultra results retain their original workload and do not qualify Quality.
Ultra still selects maximum supported quality. Qualification remains open.

## Preset and detection audit, 28 October 2026

The ladder now separates constrained hardware (Minimum), power saving (Low
Power), modest/handheld graphics (Performance), native classic rendering
(Balanced), affordable modern effects (Enhanced), higher filtering and sampling
(Quality), and explicit maximum settings (Ultra). Enhanced fills the former
Balanced-to-Quality jump without moving Quality away from immediately below
Ultra. Existing profile names and the 55-field transaction footprint stay stable.
The added choice requires no effect-journal schema change: field types and
effect ownership are unchanged. All twelve translations and both menus share
the new ordering.

Enhanced keeps native scale, 2x MSAA and SMAA High, 1024/512 shadow maps, 5-tap
fixed PCF, no cascades, 12 SSAO samples, bloom and HDR tone mapping. Shadow
updates remain unlimited to avoid stale moving shadows. The five-level bloom
pyramid is retained for its spatial extent. Lower profiles reset hidden
filter/sample costs and do not request an unused HDR scene target. Material
normals/specular/skies, soft particles, light grids, authored room reverb and automatic speaker
layout remain available throughout. High-resolution DDS replacements stay
enabled, with low-tier texture ceilings where mip chains permit downsizing.

Renderer feature coverage deliberately excludes experimental PBR/visible-pass
promotion, temporal AA, optional translucent-moment shadows and debug modes.
Exposure, effect strengths, enhanced-material relighting, CRT styling, texture pixel-art filtering, UI size,
display mode and VSync remain independent preferences. Upload pool capacities
are resource budgets, not sliders to maximize. Ultra's supported quality
maxima are still subject to actual format/device resource limits.

The previous detector used host-wide VRAM, grouped ARM64 systems together, and
called `GetCardCaps`, whose implementation returned false unconditionally.
The replacement reads the initialized active renderer. Vulkan supplies its
physical-device class and largest dedicated local heap; integrated heaps never
become dedicated VRAM. OpenGL classifies the active renderer string, reads
dedicated memory only through the active context's NVX extension when present,
and otherwise retains an unknown memory observation. No OS-wide adapter total
or fabricated fallback can promote a hybrid, UMA, virtual or unknown device.
The renderer-module ABI is 28; rebuild/stage matching modules with the engine.

The pure policy covers software/legacy renderers, Pi, Deck, shared/discrete/
virtual/unknown GPUs, invalid memory, CPU-count and drawable-size boundaries.
It considers the actual drawable before render scale, limits automatic selection
to Enhanced, and refuses unavailable observations without mutating settings.
It intentionally needs no GPU model performance database. A safe recommendation
is not a measured optimum: AMD GL drivers without a dedicated-memory query and
unrecognized drivers start at Performance; users can raise it after playing.
Real hardware qualification is separate from simulated platform-policy cases.

### First-launch and constrained-device follow-up

The holistic follow-up keeps the seven-level ladder: Enhanced supplies the
needed intermediate modern-effects tier, while Quality and Ultra remain
explicit, progressively expensive choices. No additional level is needed.
Ultra retains its documented maximum-quality role rather than becoming an
automatic recommendation or a performance promise.

Fresh installations now bootstrap at Minimum until a real renderer exists,
then use the same canonical detection/expansion as Auto-Detect. Detection runs
as soon as the device exists, before the interface, the game library and the
main-menu precache load anything, so their media loads once, under the
detected settings (openPR06 issue #61). The running devices take the preset as
the Settings page applies it ([settings live apply](settings-live-apply.md)):
images reload through `idImageManager::CheckCvars`, the upload stream resizes
itself, and shadow, post-processing and benchmark-budget cvars are read per
frame. 3D views multisample in render targets, so `r_multiSamples` applies
live. `Common_StartupPresetRestartCommands` asks for `vid_restart` only while a
renderer module selection is pending, or when the window itself carries the
samples (OpenGL ES, or desktop OpenGL with `r_glWindowMultisample 1`) and
`r_multiSamples` changed. It asks for `s_restart` only when the speaker layout
or EFX changed. Either runs before startup map commands. Until then every
first launch rebuilt the device, whatever the preset changed. The old frequency-based
four-tier classifier no longer chooses initial settings. `setMachineSpec`
also derives its legacy classification from the shared policy, without
guessing VRAM from system memory. An existing saved config is preserved when
only its detection marker is missing; settings recovery still takes precedence.
An explicitly named first-launch profile is respected. A scoped, allocation-free
assignment capture preserves launch/platform/autoexec overrides even when they
assign the bootstrap's current value. It observes accepted CVar setters before
the unchanged-value early return and ends before detection writes its profile.
The public preset marker remains a valid enum value throughout startup.

Platform hints now restrict a hardware recommendation instead of bypassing
smaller memory budgets. Verified discrete memory of at most 512 MiB selects
Minimum even with a Deck, Pi or low-power hint. Android observations impose a
Performance ceiling, preserving stricter memory/capability limits. ARM64 by
itself still has no effect. GL names now distinguish integrated Radeon R5/R7
Graphics and newer Radeon/Intel integrated families from discrete cards, and
recognize Apple GPU and Tegra UMA names. Missing dedicated-memory reporting
continues to remain unknown.

The Enhanced detection band admits 15360 MiB system RAM and 7680 MiB dedicated
VRAM so small firmware/driver reservations do not demote nominal 16/8 GiB
systems. Raw reported memory is preserved; shared RAM is never substituted.

GLES capability observation also accepts the standard `OpenGL ES GLSL ES`
version prefix: ES 3.x can run translated post shaders; ES 1.00 and desktop
GLSL 1.20 remain ineligible. The production parser is compiled in the policy
regression suite alongside the active-device observer.

### Validation and limits

Evidence is retained under `.tmp/preset-audit/`, summarized in `audit.json`:

- Full Windows build/staging passed. The production profile, Common observer,
  transaction, host and adapter tests passed with allocation-failure and mutation
  controls: `.tmp/performance-presets-dft0kzwh/result.json`.
- The same portable suites passed under Linux ASan/UBSan, including mutation
  controls: `.tmp/performance-presets-87qdhewl/result.json`. Named scenarios cover
  Apple Silicon/UMA, x86 integrated graphics, discrete GPUs, GLES, Pi, Deck,
  software/virtual renderers, unavailable data and memory/CPU/resolution bounds.
- The three Meson preset suites passed, including actual Runtime/RmlUi layouts
  for all seven choices in twelve locales, density/resizing and wider glyphs.
  Menu coverage, frame-rate policy, renderer ABI/settings/timing contracts and
  the unchanged strict airdefense workload contract passed.
- `gl-final/report.json` and `vk-final/report.json` pass all seven presets in
  live `game/airdefense1` gameplay, starting with Ultra and switching down,
  recreating the device for each profile. Engine-render-target captures were
  visually inspected. The window stayed at 1280x720; no native input was used.
  Vulkan validation reported no errors. Runtime identities stayed unchanged.
- NVIDIA RTX 4060 Laptop auto-detection selects Enhanced on both APIs, using
  8188 MiB dedicated GL memory and 7956 MiB Vulkan local memory respectively.
  `vk-integrated-final/report.json` verifies native Intel Iris Xe selects Balanced
  at 1280x720 with dedicated memory reported as zero, not another GPU's VRAM.
- The initial GL sequence and first Vulkan attempt exited with code -1 without
  an engine error/crash report. They remain under `gl/` and `vk/`; isolated serial
  repeats passed. The shared UI audit observed the same unexplained exits.
  `vk-integrated/` was an invalid integrated test: forced index 1 selected a
  Vulkan 1.2 Dozen adapter and correctly fell back to GL. Native Intel is index 2
  in this executable's enumeration. No fallback run is counted as Vulkan proof.

Physical Linux/macOS/Android/ARM64, AMD GPU and handheld qualification was not
performed in this audit. Their policy coverage is simulated, and conservative
defaults remain recommendations rather than measured optima. The separate
2560x1440 fullscreen 150 FPS goal and checkpoint-stall work remain paused/open.
Earlier cleanup was deferred after automatic approval review. The follow-up
uses the user's standing cleanup permission to remove verified disposable
test binaries, caches and the obsolete one-shot wiring helper, while retaining
useful source fixtures, logs, configuration records and accepted engine captures.

### Classic-renderer and saved-config correction

A further review found two gaps in the earlier simulated platform coverage.
Apple's supported GL 2.1 compatibility context has GLSL 1.20: it can draw the
classic material path, but cannot compile the GLSL 1.30 post shaders. The
observer incorrectly classified that optional-effect limitation as weak
hardware, selecting Minimum. It now checks GLSL material support or the complete
ARB vertex/fragment program pair and a 2048-pixel texture limit separately from
modern-effect eligibility. Balanced's classic lighting does not require modern
effects. Capable shared-memory hardware can therefore use Balanced on this
context, subject to the existing RAM, CPU and drawable limits. Missing optional
FBO/post support does not imply poor classic throughput; unsupported effects
still use the renderer's existing fallback and diagnostics.

SDL3 builds now observe system RAM through SDL on Windows, Linux, macOS and
Android. Failed observations remain unknown instead of inheriting platform
fallbacks of 512, 1024 or 2048 MiB. Dedicated GPU memory continues to come only
from the active renderer; shared memory is never relabeled as VRAM.

A live saved-config reproduction also found that an unset `com_machineSpec`
invoked the old `execMachineSpec` recipes during startup, replacing saved AA,
render scale, texture settings and VSync. Startup now repairs the classification
alone. The seven canonical presets, their values, localization and 55-field
transaction footprint remain sufficient and unchanged by this correction.
Quality and Ultra remain explicit choices; no unmeasured platform is promoted.

New evidence belongs under `.tmp/preset-platform-followup/`; the earlier
`.tmp/preset-review/` results below retain their original scope. In particular,
the earlier saved-config test set a valid legacy classification, so it did not
exercise this second missing-marker case. Physical Apple/ARM/mobile validation
is still separate from compiled production-observer tests.

The correction passes the Windows build/stage, all three Meson preset suites,
and Windows plus Linux ASan/UBSan production-model/observer/transaction tests
with 18 rejected mutations each. `saved-before/` reproduces saved MSAA 0 and
scale 67 becoming 2 and 100; `gl-final/` preserves 0 and 67 and passes all seven
profiles. `vk-final/` passes all seven plus fresh first-launch detection, and
`vk-integrated/` selects Balanced on native Intel Iris Xe with zero dedicated
VRAM. All runs are windowed 1280x720 SP gameplay with unchanged runtime hashes;
all fourteen profile captures were visually inspected. These are functional
checks, not timing qualification. `audit.json` records exact reports and limits.
Automatic approval review blocked both bulk cleanup and a single verified
temporary-directory removal without a specific reason beyond "blocked by
policy"; generated caches and test binaries remain beside the retained evidence.

### Drawable workload and legacy-command follow-up

Reviewing 4K/5K UMA cases exposed a gap in tier-only resolution handling:
Performance still rendered at 85%, over six million scene pixels at 4K.
Detection now resolves a copy of the selected immutable profile with an
automatic scene scale and supported post-AA mode. Console Auto-Detect, first
launch and the typed SYSTEM host consume that same resolved record. Named
manual profiles and the 55-field effect/journal footprint are unchanged.

The detector selects the largest existing menu scale at or below the template
(100, 85, 75, 50, 25 or 10 percent) within these scene-pixel ceilings:

| Automatic hardware/profile case | Scene-pixel ceiling |
|---|---:|
| Minimum, including software and limited classic renderers | 960 x 540 |
| Low Power, including Pi/explicit power limits; Android | 1280 x 720 |
| Shared, virtual, unknown or modest discrete memory; Deck | 1920 x 1080 |
| Verified discrete memory above 2 GiB, at least 8 GiB RAM | 2560 x 1440 |
| Verified discrete memory at least 7680 MiB and RAM at least 15360 MiB | 3840 x 2160 |

The first applicable constrained case takes precedence. Missing/invalid
drawable dimensions do not invent a render scale; the existing Performance
tier ceiling still applies. Arithmetic uses 64-bit products through the accepted
32768-per-axis limit. Extreme drawables can exhaust the supported 10% scale
floor; this is a conservative viewport-work recommendation, not a guarantee
about total render-target memory, sustained FPS or hardware power consumption.
The UI/window retain their own resolution. VR eye scale and headset pacing stay
separate. The seven-level ladder needs no extra level for display size.

Post AA is observed separately from classic rendering and full modern effects:
native Vulkan supplies it, while GL requires GLSL programs, GLSL 1.30 and FBOs.
Auto-Detect leaves it off when unavailable without demoting capable classic
rendering. Manual choices retain the renderer's existing capability fallback.

The deprecated four-way `execMachineSpec` recipes have been removed. Its 0..3
choices map to Low Power, Performance, Balanced and Ultra through the same
checked, atomic 55-field application. (Since 10 November 2026 choice 0 maps
to Low, the profile added that day, not to Low Power.) An unset/out-of-range spec or extra
argument is refused without writes. Stock `video recommended` directly invokes
Auto-Detect, and all stock quality commands refresh the full quality GUI even
when their coarse spec marker is unchanged. No old resolution/VSync rewrites,
host-wide VRAM queries or obsolete image CVars remain in that route.
Pre-device `setMachineSpec` classification also uses SDL's real RAM result,
including unknown on failure, instead of the legacy getter's invented fallback.

Validation for this follow-up is recorded under `.tmp/preset-resolution-audit/`.
The final Windows and Linux ASan/UBSan production-policy suites pass all 22
mutation controls with unchanged inputs. All three Meson profile/SYSTEM suites
and the menu source contract pass. A full Windows build/stage passes, followed
by windowed SP first-launch/Auto-Detect and four legacy-command checks on
NVIDIA OpenGL and Vulkan. Both select Enhanced at native 1280x720. Native Intel
Iris Xe Vulkan selects Performance at 75% for a 2400x1280 drawable: post-AA
targets are 1800x960 while the engine capture remains 2400x1280. All three
accepted captures were inspected; runtime identities remain unchanged during
each probe and Vulkan reports no validation errors.

The requested 4K window was constrained by Windows to 2538x1312. Detection
correctly used that actual size and selected 75%, but the harness rejected the
run as 4K evidence. That report is retained separately; 4K/5K and other physical
platforms remain policy-tested, not hardware-qualified. These are functional
checks, not FPS qualification.

The shared stage also exposes unrelated in-progress UI errors: the Multiplayer
page supplies a non-string Button context, and the new air-gauge binding has an
incorrect component count, triggering stock-screen/HUD fallbacks. The latter
was reported to the multiplayer owner; both owners' separate goals are now
paused and these asset errors remain unresolved. A vector wordmark coverage overshoot appears at the Windows-constrained
size. Those warnings are retained in the logs and are not claimed as clean UI
qualification. Earlier full-seven-profile gameplay evidence remains above;
this follow-up does not change the manual profile values.
Automatic approval review again rejected verified temporary cleanup with only
"blocked by policy" as its reason. The exact link-checked targets are recorded
in `cleanup-verified.json`; disposable binaries/caches remain alongside the
useful reports, logs, configurations and engine captures.

### Earlier follow-up validation

The follow-up evidence is under `.tmp/preset-review/`, summarized by `audit.json`.
Windows build/staging, all six selected Meson profile/UI/journal suites and menu,
startup-language and Steam Deck source contracts pass. The Windows production
model/Common/host suite passes 15 mutation controls with intact input hashes
(`.tmp/performance-presets-g1g2t9a1/result.json`); Linux ASan/UBSan passes the same
controls (`.tmp/performance-presets-jspkvmkd/result.json`). Each run includes over
65,000 model/transaction checks, the Android observer branch and bounded nested
CVar assignment capture.

`gl-final/` and `vk-final/` pass all seven profiles in live windowed 1280x720
`game/airdefense1`, with a device restart and engine capture for each profile.
All fourteen profile captures were visually inspected. First launch and explicit
Auto-Detect both select Enhanced on the NVIDIA RTX 4060 Laptop; native Intel Iris
Xe Vulkan selects Balanced with zero dedicated memory (`vk-integrated/`).
Vulkan validation is clean. No mouse/keyboard input was injected or captured.

`startup-overrides/` verifies a first-launch Quality selection from autoexec,
including explicit MSAA 0 and scale 50 assignments equal to the temporary
Minimum values. `saved-config/` verifies a missing spec marker does not trigger
detection over existing Quality/MSAA 0/scale 67 settings. `gl/` retains the
initial failed first-launch report/log: an invalid empty enum marker normalized
to Balanced. The corrected path keeps a valid marker and observes assignments
separately. A transient unrelated UI model-scene link failure and concurrent
source/build changes required reruns; only passing, hash-bound results are
counted. The stock shotgun rigid-body inertia-clamp diagnostic remains unrelated
to presets. These results do not extend physical platform or frame-time coverage
beyond the limits above.

## Rendering backend and device selection, 28 October 2026

The retained SYSTEM performance band now contains backend, device, preset and
Auto-Detect controls together. All twelve language tables cover the new labels,
availability and restart guidance. Long GPU names wrap; incompatible entries
are disabled; a missing saved UUID has an explicit unavailable value. The
active backend/device readout remains separate from the draft. Disabled
controls use the visual contract's 0.40 opacity.

Fresh desktop `r_renderApi best` configurations try Vulkan with OpenGL fallback;
Android keeps GLES. Existing explicit backend choices are preserved. This is
the user-requested high-performance device policy, not a new Vulkan platform
qualification: Linux/macOS Vulkan remains experimental. Native GL/GLES GPU
routing belongs to the OS/driver. Choosing a named device selects Vulkan too;
choosing Auto restores `best` and `r_renderDevice auto` together.
Automatic preserves OpenGL when PC OpenXR is enabled, retaining the current
VR graphics binding. Its saved/CLI enable state is read before renderer boot.
Explicit Vulkan selection remains explicit and cannot provide VR rendering.

Both Vulkan's activation probe and actual surface admission enumerate the full
inventory and rank compatible devices: discrete, integrated, virtual, other,
then CPU. Only discrete GPUs use dedicated local capacity as a tie-breaker;
shared/software heaps cannot outrank discrete hardware. UUID resolves ties
independently of driver enumeration order. Capacity is not a speed benchmark.
After automatic startup creation failure, retries advance through this ranked
list, including candidates at lower original indices. Explicit UUID/index
selection never silently substitutes another Vulkan GPU.

`r_renderDevice` persists the lowercase 32-character Vulkan device UUID.
`r_vkDevice` remains a temporary diagnostic index override and disables menu
GPU selection. Saved/CLI preferences load before the startup probe; the live
device consumes a separate boot snapshot, so `vid_restart` cannot activate an
unapplied GPU preference. `rendererDevices` reports bounded owned inventory
(32 entries), the actual device identity and the automatic preference. The
menu caches inventory per owner and rechecks IDs, names and suitability before
accepting an explicit pick. Hotplug/list drift rejects a stale pick. A live
Vulkan query uses the existing instance; a GL-side query loads only the Vulkan
inventory probe and restores module completion callbacks before unloading it.
The inventory checks core Vulkan requirements; real surface/presentation and
resource admission still run during activation.

Backend/device Apply writes preferences through the existing settings
transaction. Restart is a separate, one-shot action: only a clean owner at the
main menu can use it, after checked config persistence. It consumes the current
process's original API/GPU launch overrides, retires session/UI/game/decl and
renderer owners, then unloads and reactivates the module. The old module cannot
be unloaded from its own renderer stack or an active GUI callback. Window/input
launch options remain intact. Auto-Detect is unavailable while hardware choices
are pending, so it cannot recommend settings for a GPU that has not started.

The SYSTEM catalog is now 76 fields. Effect-plan V4 adds the two engine-restart
preferences without changing V1/V2/V3 definitions. Old display journals migrate
their added fields from the current snapshot without owning them. Renderer ABI
29 appends the owned inventory export; engine and renderer modules must be
replaced together. This work does not bypass the existing complete-preset live
Apply gate described above or accept the whole SYSTEM product/performance gate.

### Selection validation

Evidence is under `.tmp/rendering-selection/`. The Windows build/stage passes.
Native selectors pass 67 renderer, 36 probe and 25 instance/presentation cases,
including hybrid enumeration order, software/shared heaps, capability refusal,
UUID stability/missing IDs, forced overrides, overflow and ranked retries.
The same selector passes Linux ASan/UBSan. Production rendering-settings bodies
pass 162 checks each for desktop and Android branches on Windows and Linux
(sanitized on Linux). Startup lifecycle tests cover config/CLI precedence,
one-shot override consumption, owner teardown and module replacement.
The startup suite also covers OpenXR-enabled/disabled desktop builds, Android
defaults, and the saved/CLI VR-state precedence without starting a VR runtime.

The real settings host, 117 service scenarios, 1,047 display-service checks,
historical journals and all 22 preset fault mutations pass. The actual
SYSTEM/RmlUi layout suite passes 115,299 checks across twelve locales, 40%
glyph-width stress, small windows and increased UI/text size, including long
GPU labels and unavailable-device state. These tests use no native input.

Windowed, hidden SP `game/airdefense1` runs use installed stock assets and the
stable staged runtime. Engine-command captures and hash-bound reports verify:

- `default-final/`: fresh Automatic selects the NVIDIA RTX 4060 Laptop and
  detects Enhanced at 1280 x 720.
- `integrated-final/`: a quoted saved Intel Iris Xe UUID is consumed before
  startup and detects Balanced at 1280 x 720.
- `missing-final/`: an unavailable saved UUID falls back to OpenGL with the
  correct active renderer and a localized unavailable-device notice.
- `menu-reload/`: GL plus conflicting launch API/UUID preferences changes to a
  named NVIDIA GPU through the real menu, Apply and full engine reload.
- `backend-gl/`, `menu-integrated/`, `menu-auto/`: real menu switches from
  Vulkan to GL, GL to named Intel Vulkan, and GL/missing UUID to automatic NVIDIA
  respectively; each reaches gameplay, detects the actual GPU and captures the
  final menu and complete detected-device list. Unsupported translated/software
  Vulkan entries remain visible and disabled. Vulkan validation is clean.
- `accepted/`: the final staged build repeats Automatic selection from GL with
  a conflicting launch UUID after the OpenXR compatibility correction. It
  reaches NVIDIA Vulkan gameplay and retains the final menu/device-list
  captures. `audit.json` indexes all eight passing runtime cases and their
  individual binary hashes; failed earlier cases are not counted as passes.

Initial failed reports are retained as diagnostic history: `default/` exposed
unquoted diagnostic aliases in the harness; `saved-integrated/` exposed an
unquoted manually authored UUID (the engine's saved configs already quote it);
`menu-switch/` exposed the old module surviving reload; `menu-final/` captured
the final UI but its unquoted hyphenated screenshot path was rejected. Passing
runs above supersede those failures. No actual macOS, Android, Linux GPU, AMD,
eGPU hotplug, multi-discrete performance comparison or frame-rate qualification
is claimed; those platform/driver gates remain open.

Unrelated existing findings remain: malformed Remastered marine HUD binding
117 falls back to the stock HUD; the multiplayer page has an invalid
`contextButton` value; stock non-precache and rigid-body diagnostics occur in
the development runtime. Earlier wordmark fractional coverage and Meson/RmlUi
configuration warnings remain outside this change. Detached clean worktrees
`.tmp/wt-hotfix-0133` (67366e2d8, last 23 October) and `.tmp/wt-pr202`
(4ab985d9d, last 26 October) look inactive but retain unmerged commits; review
those commits before authorizing removal. `.tmp/wt-hf` and `.tmp/wt-ui-round`
have local changes and were preserved.

## Hardware-range audit, 10 November 2026

A review of the ladder against the hardware openQ4 supports, from the
[documented minimum](../../user/getting-started.md#system-requirements) to
current high-end PCs and phones, found four gaps. The ladder is now nine
profiles; the 55-field footprint, the SYSTEM catalog and the effect journal are
unchanged, because every value below was already a preset target.

### The bottom of the ladder shed no rendering cost

Minimum and Low Power differed from Performance only in scene scale, texture
size, sound samples and the frame cap. Every rendering feature stayed,
stencil shadows included, so the two profiles for hardware below the minimum
requirements removed no work except pixels. The
documented minimum PC (4 GiB RAM, a 1 GiB GPU) was also sent to Low Power,
whose 30 FPS cap is a battery choice, not a desktop one.

| Profile | Scene | Shadows | Cap | For |
|---|---|---|---:|---|
| Minimum | 50% | none | 30 | Software and limited renderers, 2 GiB systems, 512 MiB GPUs |
| Low Power | 75% | none | 30 | Raspberry Pi, phones with at most 4 GiB, explicit low-power requests |
| **Low** (new) | 75% | stencil | 60 | The documented minimum PC: at most 4 GiB RAM or a 1 GiB GPU |
| Performance | 85% | stencil | 60 | Modest desktops, handhelds, phones |

`r_shadows` was already written by every profile as the constant 1; it is now a
per-profile value (`PerformancePreset::shadows`), and the self-test requires
0 on exactly Minimum and Low Power and a non-decreasing progression. Low takes
Low Power's texture and sound budgets with 2x anisotropy. The stock four-way
quality control maps Low to the new profile, so no stock choice turns shadows
off. A configuration already on Minimum or Low Power keeps its shadows until
the profile is selected again.

### Auto-Detect stopped at Enhanced

A 24 GiB card received the same recommendation as the 8 GiB reference laptop,
and Balanced at 4K. FPS-02 measured that laptop holding Quality at 100 FPS and
Ultra at 75 FPS at 2560x1440, so a card in a larger memory class, which is at
least as fast, now takes the profile above. Each resolution class above 1440p
costs one profile:

| Verified dedicated memory | Up to 1440p | Up to 4K | Above 4K |
|---|---|---|---|
| 8 GiB class (7680 MiB) | Enhanced | Balanced | Performance |
| 12 GiB class (11520 MiB) | Quality | Enhanced | Balanced |
| 16 GiB class (15360 MiB) | Ultra | Quality | Enhanced |
| 24 GiB class (23040 MiB) | Ultra | Ultra | Quality |

Each floor is 15/16 of the nominal size, as the 8 GiB floor already was. The
8 GiB row is the previous behaviour. Quality and Ultra shadow-map every light,
so they also require eight logical CPUs, 15360 MiB of system RAM and the
modern effects. Maximum has no frame-rate target and is still never detected.
Dedicated memory remains a capacity class and not a benchmark: an old
workstation card with a large frame buffer is slower than its class suggests,
and the owner lowers the profile.

### Resolution classes assumed 16:9

Class limits were the exact 16:9 pixel counts, so a 1920x1200 laptop with
shared-memory graphics fell out of the 1080p class into Performance at 85%, and
a 1080p display on a 720p budget rendered 960x540 because 75% missed the
budget by one percent. `PerformancePresetClassPixels(h)` is now 2.25 h^2
(shapes up to 20.25:9): 1920x1200, 2256x1504 at 75%, 2560x1600 and 20:9 phones
sit in the class of their 16:9 sibling, and the next 16:9 class up fits at 75%.
The same classes bound the tier ceilings and the scene budgets. A discrete card
between 2 and 8 GiB at 4K therefore renders a 2880x1620 scene instead of
1920x1080.

### Phones and other power-limited devices

Android kept the Performance ceiling but every phone rendered a 720p-class
scene, which gave the Galaxy S25 (Adreno 830, 2340x1080) a 50% scale although
the AND-02 runs hold 60 FPS there at native resolution with 4x MSAA in five of
six campaign scenes. A phone reporting at least 10240 MiB (the 12 GB class)
now keeps the 1080p class and renders 85%; smaller phones keep the 720p class;
one with at most 4 GiB selects Low Power instead of Low. A detected frame cap
followed the display on every device, which raised a 120 Hz phone and a 90 Hz
handheld from Performance's 60 to the panel rate. A power-limited device
(phone, Steam Deck, Raspberry Pi, explicit request) now keeps the lower of its
profile's cap and the display rate.

### Active-device names

`RendererClassifyGLDevice` compared raw driver strings, so the same GPU
classified differently by driver spelling. It now matches lower-case text with
`(R)`/`(TM)` removed and spaces collapsed, which fixes `AMD Radeon(TM) 780M`
and `Radeon (TM) RX 480 Graphics`, and it recognizes Mesa's
`Intel(R) Xe Graphics`, Radeon 8040S/8050S/8060S, Intel Arc B390/B370
(integrated, unlike the discrete B5xx/B7xx), NVIDIA TITAN, Immortalis and
Xclipse names and the Steam Deck's `AMD Custom GPU`. Vulkan still reports its
own device class and is unaffected.

### Not changed

Shared-memory GPUs have no capacity signal, so Apple Silicon and x86
integrated graphics still share Balanced at the 1080p class; a fast Apple or
AMD integrated GPU starts lower than it could. OpenGL on AMD and Intel
discrete cards still has no dedicated-memory query and starts at Performance;
fresh desktop configurations use Vulkan, which reports it. iOS is not an
integrated target (IOS-03).

### Validation

Evidence is under `.tmp/preset-scrutiny/`.

- `ui_performance_presets.py --mutations` passes: 143,760 model and transaction
  checks, the real SYSTEM host and Common bodies, the Android observer, and 29
  rejected mutations. Seven are new: the shadowless floor, a phone keeping
  shadows, the top tiers without the CPU requirement, a capacity class, a
  resolution step, the power-limited cap and the phone scene budget.
- The three Meson preset suites pass, including the Runtime/RmlUi SYSTEM page
  with nine options in twelve locales. `settings_menu_coverage.py`,
  `presentation_hf_contract.py` and `ui_system_presets.py` pass.
- After a Windows build and stage, `performance_presets_smoke.py` passes on
  Vulkan (`vk/`) and OpenGL (`gl/`): all nine profiles in live windowed
  `game/airdefense1`, Maximum first and then down the ladder with a device
  restart for each, the self-test (`presets=9`), the four stock quality
  commands (Low now applies `low` at 75%), and first-launch plus explicit
  detection, which select Enhanced on the RTX 4060 Laptop on both backends.
  `vk-intel/` selects Balanced on the Intel Iris Xe. The Low Power and Low
  captures were inspected: the trench shadow is absent in the first and present
  in the second.

Limits:

- **What dropping shadows saves is measured on one integrated GPU only.** See
  [the shadow saving](#the-shadow-saving-on-integrated-graphics) below. A
  weaker or tile-based GPU (Raspberry Pi, a phone) may differ and has not run
  it.
- The 12, 16 and 24 GiB recommendations, the phone rules, Raspberry Pi and
  macOS are covered by the model suite only. No such device ran this build.
- Today's shadow-map commits changed what Quality, Ultra and Maximum cost; the
  FPS-02 budgets the capacity table leans on have not been re-measured since.

### The shadow saving on integrated graphics

Measured later on 10 November with `performance_suite.py`, fullscreen 1920x1080
on the Intel Iris Xe through Vulkan (`low+r_vkDevice=2`, a 1440x810 scene, frame
cap and VSync off). Each launch is a ladder of six-second windows: Low, Low
with `r_shadows 0`, Low, Low at 50% scene scale, Low. A toggle is compared with
the mean of the Low windows on either side of it, using the frame time from
`profileFrameWork`.

| Launch (`shadow-ladder-1/`) | Low | No shadows | 50% scene |
|---|---:|---:|---:|
| `combat_airdefense1`, round 1 | 16.4 ms | 13.8 ms (-15.5%) | 13.1 ms (-21.6%) |
| `indoor_hub2`, round 2 | 11.4 ms | 9.8 ms (-14.1%) | 9.1 ms (-19.5%) |
| `combat_airdefense1`, round 2 | 16.4 ms | 14.5 ms (-12.4%) | 14.9 ms (-8.3%) |

Dropping stencil shadows removes 12 to 16 percent of the frame, about what the
step from a 75% to a 50% scene removes (8 to 22 percent). The Low windows of a
launch agree within 4 to 6 percent. That supports the shadowless floor: the two
profiles below the minimum requirements now shed about as much again as their
resolution step, and Low keeps the shadows for a PC that can afford them.
(Low has drawn no shadows since 24 November 2026; see
[Low-end measurements](#low-end-measurements-24-november-2026).)

Only these three launches count. The other three of that run (both
`indoor_storage2` launches and one `indoor_hub2`) lost the foreground and were
held at the 60 Hz background cap, which shows as `bound=presentation-cap` in
the pacing snapshot; their GPU was never saturated, so they price CPU work
only (under 1 ms either way). A second run (`shadow-ladder-2/`) overlapped
another session's build and is not counted. The earlier windowed attempts
(`low-ladder/`, `shadow-cost/`) ran during builds, ranged from 20 to 95 Hz at
identical settings and were discarded. The suite's idle-GPU check reads the
NVIDIA adapter, so on an Intel run read `bound` instead.

## Preset system version and system check, 14 November 2026

### Preset system version

`PerformancePresetSystemVersion()` (`framework/PerformancePreset`) names the
preset system a configuration was tuned against, as `<revision>.<fingerprint>`
(`1.6c792296` when introduced). The fingerprint is an FNV-1a hash that moves by
itself whenever the presets change. It covers every preset's full expansion
(each of the 55 targets and its value, in order) and the detector's complete
answer for a fixed matrix of 9,042 machines (9,036 until the
[ARM-board ceiling](#arm-boards-and-the-low-power-floor-17-november-2026)). The matrix spans every GPU class,
the video and system memory bands on both sides of each threshold, the
resolution classes, CPU concurrency, known and unknown refresh rates, and each
platform ceiling on three common machines. So a new tier, a changed value or a
moved detection threshold all give a new version, and nobody has to remember
to bump it. `PerformancePresetSystemRevision` is the manual part, for a change
the matrix cannot see, such as a new signal read from the live device.

The version is pure: the same on every host, build and word size.
`UiPerformancePresetTest` pins it. That pin is meant to move: update it
together with the preset change, and mention the re-check in the release notes.
`tools/tests/performance_preset_check.py` compiles the model as shipped, with
one preset value changed and with one detection rule changed, and requires a
new version from each change.

### System check

`com_performancePresetCheck` (archived) records the version this configuration
last checked. A plain start opens the system check before the main menu when
the recorded version differs. A plain start means no `+map`, `+connect` or
other startup command: `Common::Init` calls `Session_StartPresetCheck()` in
place of `StartMenu( true )`. The check is never due on a dedicated server,
with tools active, with the renderer skipped, or while a settings recovery
owns the display fields. A first launch's silent detection
(`Common_ApplyStartupPerformancePreset`) already is the check, so it records
the version and a new configuration is not asked. A configuration saved before
this version has no record, so it is asked once.

The check observes the device as Auto-Detect does. It shows the detected
graphics device, video and system memory, CPU threads, and the display size and
refresh rate. Below them, the nine presets form a ladder with the recommended
tier lit and the current one outlined, followed by the recommendation's render
scale and frame cap. It offers three answers:

| Answer | Effect |
| --- | --- |
| Apply recommended (*Continue* when nothing would change) | Applies the detected preset through `Common_ApplyPerformancePreset`, records the device's video memory and the version. If any target moved, it runs `vid_restart` and `s_restart` before the main menu opens. (A first launch restarts only what its running devices cannot take; see above.) |
| Keep current | Records the version; no setting changes. |
| Ask me next time (and Back/Escape) | Records nothing; no setting changes. |

A failed apply rolls back as the command does and records nothing. The main
menu then opens with its usual intro.

`ui_retained 1` presents `guis/menu/presetcheck.rui`, generated by
`tools/ui/retained_preset_check.py` with the other retained screens. It is the
Marine lit field and framing bands with one section 6 modal grown to a
readout. The question grows with the text size, and the readout keeps its size
like plate labels. Portrait views use the dialog's tall scale. The stock
interface, or a retained document that cannot load, presents
`guis/presetcheck.gui`, built from the stock pop-up art and buttons. Both read
the same localized GUI state (`check_*`) and answer with `presetCheckApply`,
`presetCheckKeep` and `presetCheckLater`. The 28 strings (`#str_232000`
through `#str_232027`) are in all twelve tables.

`performancePresetCheck` reports the version, the record and the current
recommendation. `open` shows the check from the front end, `apply`, `keep` and
`later` answer it, and `reset` clears the record so the next start asks again.
Each showing logs one `PRESET_CHECK show` line with the recorded and current
versions, both presets and the number of settings that would change.

## ARM boards and the low-power floor, 17 November 2026

Triage of [#233](https://github.com/themuffinator/openQ4/issues/233) (a
Raspberry Pi 5, correctly detected as `Raspberry Pi host` and given Low Power)
found three gaps around small ARM boards.

### Every ARM board gets a ceiling, not only the Pi

`PerformancePresetSignals::arm64` was captured but never read. Only a Pi was
caught, through its device-tree model or an environment variable. Any other
board with an integrated GPU fell into the shared-memory branch, so a 16 GiB
Rockchip RK3588 board (Mali-G610 under panfrost) got Balanced: native scale,
2x MSAA and a frame cap following the display. An 8 GiB board escaped only
because it reports a little under 8192 MiB.

The detector now applies the handheld ceiling, Performance, to an **ARM
board**: an arm64 desktop Linux host (not Android, which keeps the phone
rules) whose GPU is neither discrete nor Apple's
(`PerformancePresetIsArmBoard`). It reports `ARM board power budget`, and a
board counts as power-limited, so its frame cap stays at Performance's 60 on a
faster display. The scene budget is the integrated 1080p class: 85% at 1080p,
75% at 1440p, 50% at 4K. The Pi's own hint is stricter and still wins.

Two signals make the rule. `linuxHost` is set at compile time on Linux other
than Android. `appleGpu` comes from the active renderer's name
(`RendererIsAppleGpu`: `Apple M…` and `Apple GPU`, which covers macOS GL,
MoltenVK and Mesa's Asahi driver).

**Why a platform rule and not a GPU-name list.** The alternative was to
recognise board GPUs by `GL_RENDERER` (Broadcom V3D, Mali, Adreno, PowerVR,
Vivante) or by Vulkan's driver ID (V3DV, panfrost, turnip). That list fails
open. Mesa renames devices (freedreno reports `FD618`), GL and Vulkan spell
the same GPU differently, and a board openQ4 has never seen would keep
Balanced silently. The platform rule fails closed: every arm64 Linux machine
without a discrete GPU is treated as a board, and the only exemption, Apple
Silicon under Asahi, is one well-known name. The cost is that a fast
non-Apple ARM machine running Linux, such as a Snapdragon X laptop or a
Jetson AGX Orin, starts at Performance. Its owner can raise it; Windows on ARM
is unaffected. The ceiling matches what the hardware is: RK3588's Mali-G610 is
the GPU of mid-range phones, which already get Performance.

ISA alone still ranks nothing: on macOS, Windows or x86 Linux, flipping
`arm64` never changes a recommendation, and the self-test checks that across
every signal combination.

### Low Power and Minimum shed the light grid and automatic temporal AA

On the Pi, Low Power still ran two costs that retail did not have:

- **Light grids** (`r_useLightGrid 1`). The indirect pass is an openQ4
  addition: a full-screen pass with a depth copy on OpenGL, plus the map's
  grid pack (18.6 MiB for `game/airdefense2`) and its atlases in shared
  memory. Minimum and Low Power now set it to 0 and draw retail's lighting.
  This is an existing preset target, so the 55-target footprint, the SYSTEM
  catalog and the effect journal are unchanged. The intent check now
  requires 0 on exactly those two tiers and a non-decreasing progression.
  (The #233 reporter also found that `r_useLightGrid 0` stopped a flicker on
  the Pi's OpenGL driver. That is a driver fault, tracked separately; this
  change was not made for it.)
- **Automatic temporal AA** (`r_temporalAA 2`) switched on for Low Power's
  75% scene. It adds a resolve pass at output resolution, history targets
  and the floating-point scene target it keeps alive. `r_temporalAA` is not
  a preset target, and making it one would need a new SYSTEM catalog
  version, a journal upgrade and regenerated state for one value. The
  presets already own the frame cap, so the automatic mode now stands down
  under a cap of 30 Hz or lower (`TEMPORAL_AUTOMATIC_MIN_CAP_HZ`). Only
  Minimum and Low Power cap at 30, and the self-test pins that. A 30 Hz
  history also takes twice as long to settle after motion. `r_temporalAA 1`
  still forces TAA, and dynamic resolution, which steers its scale through
  TAA, keeps it.

### The Linux VRAM guess is not dedicated memory

On UMA boards the log says `guess failed, using conservative modern VRAM
setting (2048MB VRAM)`. That value comes from `Sys_GetVideoRam`, which
detection never reads: the observer takes only the active renderer's
dedicated memory (0 on the Pi, as its `dedicated VRAM=0` line shows), and
`ui_performance_presets.py` fails if the observer ever asks the host for
VRAM. The 2048 reaches two places. One is the `Video memory:` startup line.
The other is the one-time Linux migration that removes the legacy 256-texel
cap a fabricated 64 MiB guess once caused, which is what that migration is
for. Nothing treats it as a GPU's own memory. No change was needed.

### Version and validation

The preset system version moves from `1.6c792296` to `1.f3cd9be4`. The light
grid values and the new rule both change the fingerprint, and the detection
matrix gains an ARM board and Asahi on each of its three common machines
(9,042 machines). Configurations saved earlier are offered the system check
once.

- `ui_performance_presets.py --mutations`: the model suite (549,949 checks),
  the real SYSTEM host and Common bodies, and the Android observer pass. All
  32 mutations are rejected, three of them new: the board ceiling removed,
  the board's frame cap following the display, and the Apple name ignored.
  New cases cover the #233 Pi 5 (8058 MiB, V3D on GL, 720p: Low Power at
  75%), RK3588 boards at 8, 16 and 32 GiB, an unrecognised board driver,
  Apple Silicon on macOS and Asahi, Windows on ARM, a discrete card in an
  arm64 workstation, and Android. The invariant sweep now includes the Linux
  host and Apple GPU bits (256 flag combinations).
- `performance_preset_check.py` (the pinned version against a compiled
  model), `renderer_temporal_presentation.py`,
  `linux_gui_presentation_defaults.py` and `ui_system_presets.py` pass.
- The Windows debugoptimized build is clean, and the Meson suites
  `openq4-ui-performance-presets`, `openq4-ui-system-presets(-source)` and
  both temporal cores pass under MSVC. `performancePresetSelfTest` in the
  staged client now also checks synthetic machines (a 16 GiB board, a Pi,
  Apple Silicon on Asahi and macOS, Windows on ARM). It passed with
  `presets=9`, and this machine (RTX 4060 Laptop) still detects Enhanced.
- In `game/airdefense1` on Vulkan, Low Power rendered its 75% scene with
  `taaRequested=0` and no temporal resolves. After `com_maxfps 60` the same
  session reported `taaRequested=1` and resolved 119 frames.
- Not run: any ARM board, Pi or Asahi machine. The rule is covered by the
  model suite only. What the light grid and TAA cost on a Pi is not measured.

## Presets keep native resolution, 23 November 2026

The user asked that native resolution be the default and that graphics presets
never change it. The display side already held: `r_mode -2` (desktop native)
and `r_fullscreenDesktop 1` are the defaults, and no profile ever wrote the
display mode, window size or custom size. The scene resolution did not:
Minimum ran at 50%, Low Power and Low at 75% and Performance at 85%, and
detection lowered any tier further to fit a scene pixel budget on a large
drawable (a 4K integrated GPU got Performance at 50%).

- `r_screenFraction` is no longer a preset target. The footprint is 54
  assignments; `PerformancePreset::screenFraction`, the detection's
  `screenFraction` and `scenePixelBudget`, and their self-test intent and
  progression checks are gone. Choosing a preset, Auto-Detect, the first
  launch's detection, the system check and the stock `execMachineSpec`
  choices leave the render scale where the player set it (100 by default).
  The SYSTEM catalog keeps `r_screenFraction` as an ordinary setting, so the
  SYSTEM journal and catalog versions do not change.
- The drawable still chooses the tier: the resolution-class ceilings that
  lower a tier above 1080p (integrated) or 1440p (8 GiB class) are unchanged,
  and `PerformancePresetReason::Resolution` now only names them.
- The system check's detail line drops the render scale: `#str_232020` and
  `#str_232021` now read "Frame rate cap %d" and "No frame rate cap" in all
  twelve languages.
- Migration: `r_screenFractionPresetMigrated` returns a scale below 100 to
  100 once when `com_performancePreset` names a preset, because the old
  presets or detection put it there. It runs on the saved configuration
  before `autoexec.cfg`, so a scale an autoexec sets survives, and a new
  configuration only records the flag. A custom selection is left alone.
- The preset system version moves from `1.46eb190c` to `1.42bd63cb`, so
  configurations saved earlier are offered the system check once.

Validation:

- `openq4-ui-performance-presets` (551,632 checks) and
  `openq4-ui-system-presets` pass under MSVC. The native test now asserts that
  no target is a render-scale, display-mode, window-size or dynamic-resolution
  CVar, and that every detected record expands without `r_screenFraction`.
- `ui_performance_presets.py --mutations`: the real SYSTEM host and Common
  bodies pass and all 30 mutations are rejected (the two scene-budget
  mutations were removed with the budget). `ui_system_settings_host.py`,
  `performance_preset_check.py` (the pin against a compiled model) and
  `lang_table_encoding.py` pass.
- `performance_presets_smoke.py` now reads `r_screenFraction` and `r_mode`
  back after every preset in gameplay and after the stock choices, and
  requires the saved-config migration line.

## Low-end measurements, 24 November 2026

The user reported that the lowest presets did not hold even their own frame cap
and asked that low-end PCs from the past decade be fully supported. Since 23
November every preset draws the 3D scene at native resolution, so the low tiers
now pay for every pixel the old 50-75% scene scales saved.

**Method.** The low-end stand-in is the Intel Iris Xe (96 EU, i7-13700H laptop)
through Vulkan (`r_vkDevice 2`), in a 1920x1080 window, with the timed suite
scenarios. Frame rates on that GPU swung by 20% and more between launches: the
machine was shared with other sessions' builds and test runs, and the Iris Xe
also composes the 240 Hz desktop and other applications. Decisions rest on
measurements that hold up under that: per-pass GPU timestamps
(`r_vkGpuPhaseProfile`) in consecutive windows of one launch, toggle ladders
that compare a window with the base windows either side of it, and runs at the
preset's own frame cap (`com_maxfps` 30 or 60 instead of the suite's uncapped
default) with the old and new recipes interleaved. Scripts and data:
`.tmp/lowend-presets/`.

**Before (Iris Xe, 1920x1080, Vulkan, at the cap).**

| Preset | combat_airdefense1 | outdoor_airdefense1 | indoor_storage2 |
| --- | --- | --- | --- |
| Minimum (30 Hz) | 30.0 fps, work p50 11.8 ms | 30.0 fps, work p50 6.8 ms | 30.0 fps, work p50 4.9 ms |
| Low (60 Hz) | **43.9 fps**, work p50 22.5 ms | **50.8 fps**, work p50 19.3 ms | 60.0 fps, work p50 4.8 ms |

Minimum and Low Power held 30 Hz with room to spare; Low missed 60 Hz in the
open and in combat. On the RTX 4060 Laptop the same Low settings take 5-11 ms of
CPU work a frame, so on the Iris Xe the frame was GPU-bound: the renderer's frame
trace put 18.6 ms on the GPU, with the CPU waiting in the present call.

**Where Low's GPU time went** (combat, consecutive windows of one launch, each
toggle added to the one before):

| Window | GPU frame | Saved |
| --- | --- | --- |
| Low | 17.8 ms | |
| + `r_softParticles 0` | 17.3 ms | 0.5 ms |
| + `r_heatHazeDepthReject 0` | 15.2 ms | 2.0 ms |
| + `r_useLightGrid 0` | 13.3 ms | 1.9 ms |
| + `r_shadows 0` | 9.5 ms | 3.9 ms |
| all restored | 18.8 ms | |

Outdoors the light grid priced at 1.2 ms. The heat-haze saving is an artefact of
that order: it appears only once soft particles are off. With soft particles on,
the default, Low with the heat-haze depth test forced on and off measured 11.9 to
12.0 ms in five alternating windows, so that setting was left alone. In the
frame-rate ladder, Low with `r_shadows 0` ran 60-66 Hz in combat and the effects
scene against 43-50 Hz in the base windows around it.

**Change.** Low draws no shadows and skips the light grid: it is Low Power's
recipe at 60 Hz with 2x anisotropic filtering. Performance is the first tier with
Quake 4's stencil shadows. Stock Low quality (`execMachineSpec` 0) still maps to
Low, so it no longer turns shadows on. The preset system version moves from
`1.ac7c9a1f` to `1.d7f4b595`, so saved configurations are offered the system
check once.

**After (same GPU and window, at the cap).**

| Scene | Low before (old recipe forced) | Low now | Low Power / Minimum now (30 Hz) |
| --- | --- | --- | --- |
| combat_airdefense1 (two rounds) | 49.8 / 50.2 fps, work p50 19.4 ms | 58.9 / 60.1 fps, work p50 9.2-11.4 ms | 30.0 / 30.0 fps |
| effects_airdefense1 | 49.1 fps, work p50 19.8 ms | 59.2-60.0 fps, work p50 8.6-13.9 ms | 30.0 / 30.0 fps |
| outdoor_airdefense1 | 55.4 fps, work p50 17.5 ms | 59.7-60.1 fps, work p50 5.9-6.2 ms | 30.0 / 30.1 fps |
| outdoor_convoy1 | 60.3 fps, work p50 6.4 ms | 60.0 fps, work p50 6.4-7.9 ms | 30.0 / 30.0 fps |
| indoor_storage2 | | 59.9 fps, work p50 6.3 ms | 30.0 / 30.0 fps |
| indoor_hub2 | | 60.0 fps, work p50 6.6 ms | 30.0 / 30.0 fps |

The "before" column was measured interleaved with "Low now", so both saw the same
machine load. Low's median frame work is now 6-11 ms of its 16.7 ms budget on the
Iris Xe.

**Open.** Auto-Detect still recommends Balanced for an integrated GPU with 8 GB
of memory or more at up to 1080p, which a GPU of the Iris Xe class does not hold
at 120 Hz with stencil shadows. That is a detection decision the owner has not
made yet. Engine costs that every tier pays on such GPUs remain: about 2 ms of
Vulkan depth capture (`feedbackDepthCopy`: the depth leaves its attachment layout
for a blit) and a 3-5 ms portal-sky view at 1080p. Combat CPU work on a
decade-old quad-core CPU is not measured here (5-11 ms on the i7-13700H). These
are tracked under FPS-10 in the roadmap. (Settled 29 November: integrated GPUs
are detected as Low, and both costs are gone from the bottom presets; see
[Integrated GPUs start at Low](#integrated-gpus-start-at-low-29-november-2026)
and [Two depth copies](#two-depth-copies-the-low-tiers-no-longer-make-29-november-2026).)

## One shadow ladder and a Custom state, 27 November 2026

The user asked whether presets should hard-set shadow mapping, asked for a
shadow setting with options instead of two switches, and asked that a changed
setting show as custom with a way back to the preset's value.

### What was hard-set

Every preset was already nothing but CVar assignments, but its shadow recipe
was thirteen separate fields of the preset record, and the engine self-test
repeated most of them by preset name. The menu offered only Enable Shadows and
Shadow Maps: the sizes, filters, atlas and cascades that make Enhanced, Quality,
Ultra and Maximum different could be reached only by choosing a whole preset
or from the console. Turning Shadow Maps on by hand on a low tier also kept
that tier's budget of one or two shadow-map updates a view, which leaves
moving shadows stale.

### The ladder

`ShadowQuality` (`framework/PerformancePreset`) is one table of six levels, each
a whole recipe:

| Level | Shadows | Shadow maps | Point lights | Map / cube | Taps | Filter | Atlas | Cascades | Preset |
|---|---|---|---|---|---|---|---:|---|---|
| off | no | | | | | | | | Minimum, Low Power, Low |
| original | stencil | | | | | | | | Performance, Balanced |
| low | yes | spot and parallel lights | stencil | 1024 / 512 | 5 / 5 | fixed | 4096 | none | Enhanced |
| medium | yes | every light | mapped | 2048 / 512 | 9 / 9 | PCSS / fixed | 4096 | sunlight | Quality |
| high | yes | every light | mapped | 4096 / 512 | 13 / 9 | PCSS / fixed | 8192 | sunlight | Ultra |
| ultra | yes | every light | mapped | 4096 / 1024 | 13 / 13 | PCSS / Poisson | 16384 | sunlight and spotlights | Maximum |

A preset names a level (`PerformancePreset::shadowQuality`) and
`ExpandPerformancePreset` writes that level's values. Every preset expands to
exactly the values it did before, so the preset system version stays
`1.d7f4b595` and nobody is offered the system check for this change.
`ShadowQualityFor` reads a level back: off and original by their two switches
alone, a shadow-map level by every value, and -1 for a mix no level names. The
self-test checks the ladder once (ranges, order, round trip) and each tier's
level, in place of the per-tier value lists.

### Which tiers shadow-map

Considered and left as measured. Every light is shadow-mapped only on the top
three tiers (Quality, Ultra, Maximum). Enhanced's low level maps only projected
and parallel lights; FPS-02 measured that as free over stencil and all-stencil
as slightly slower on the tier with the least margin (performance-report.md
11.2 and 11.7), and its budgets are declared against it. With the ladder,
Enhanced with Quake 4's stencil shadows throughout is one field in the preset
table and one menu choice for a player.

### The menu

The retained Display page's EFFECTS tab has one **Shadows** list in place of
Enable Shadows and Shadow Maps: Off, Original, Soft (Low), Soft (Medium),
Soft (High), Soft (Ultra), and a Custom entry that shows and cannot be chosen.
Choosing a level drafts its whole recipe with the update budget unlimited
(`edit.shadow-quality`, a `settings.system.edit`). The settings catalog, the
effect plan and the journal are unchanged: every key was already a catalog
field. The classic page keeps its Shadows row.

### Custom

`com_performancePreset` keeps naming the last chosen preset. On the retained
page, each row a preset fills compares its draft with what that preset writes;
a row that differs shows a reset mark, a small button before its label that
drafts the preset's value back (`reset.<row>`). While any row is marked,
Performance Preset reads Custom, and its own mark resets every row. The
generator (`tools/ui/retained_system.py`) reads both tables from
`PerformancePreset.cpp`, so the page cannot drift from the presets:
`build_retained_screens.py --check` fails when a preset value changes without
the page. Frame Rate Cap is not compared, because detection sets it to the
display's refresh rate.

Limits: a device without post AA is given `r_postAA 0` by Auto-Detect, which
the page shows as a changed Post AA row. The marks compare the rows on the
page; a preset value with no row (texture sizes, sample counts, sound) can
differ without a mark. The stock interface has no marks.

### Not changed, and open

- The ladder of nine presets, their other values and the detection rules.
- FPS-10: Auto-Detect still recommends Balanced for an integrated GPU with
  8 GB or more at up to 1080p. The one integrated GPU measured (Iris Xe) holds
  Low's 60 Hz there and not Performance's stencil shadows, so the measured
  answer for non-Apple integrated graphics above the 720p class is Low; that
  under-serves strong integrated GPUs, which have no capacity signal. Owner's
  decision. (Decided 29 November: Low; see
  [Integrated GPUs start at Low](#integrated-gpus-start-at-low-29-november-2026).)

### Validation

- `openq4-ui-performance-presets` (551,767 checks) passes with the pinned
  version unchanged, and a new section covers the ladder: round trip, custom
  mixes, each tier's level and that a tier writes exactly its level.
  `ui_performance_presets.py` gains three mutations (a level's recipe, a
  tier's level, a custom mix read as a level).
- `openq4-ui-choice-scroll-runtime` covers the preset list's end: End stops on
  Maximum, revealed whole, short of the Custom entry that cannot be chosen.
- `openq4-ui-system-presets` (520,030 checks, twelve languages, 40% wider
  glyphs) drives the real page: the Shadows list reads each level, a changed
  row is followed by its mark and a hidden mark is passed over, the mark's
  event resolves to the preset's values and hands the focus back to its
  row, the preset reads Custom, and a display's frame cap alone does not.
  Its host now answers `ui_tooltips`, which had failed the suite since the
  tooltips landed.
- `ui_system_presets.py` evaluates the page's expressions for all nine
  presets: nothing is marked on a preset as written, each row alone marks
  itself and the preset, and each mark returns exactly what the preset wrote.
- `capture_retained_screens.py --scenario settings-shadows` in a hidden-window
  OpenGL client (RTX 4060 Laptop, fresh configuration, detected Enhanced):
  the list shows six levels and a greyed Custom; Soft (Medium) marks the row
  and Performance Preset reads Custom; Down reaches the mark and Accept
  returns Soft (Low) with the focus on the row; Soft (High) applied reads
  back `r_shadowMapSize 4096`, `r_shadowMapAtlasSize 8192`,
  `r_shadowMapPointLights 1`, `r_shadowMapCSM 1` and an unlimited update
  budget, with `com_performancePreset` still `enhanced`. Evidence:
  `.tmp/presets/capture-gl/`.
- Not run: Vulkan for this page (the page is renderer-independent and the
  preset values did not change), the stock interface beyond its source
  contract, and any frame-rate measurement.

## Soft particles follow the tier (29 November 2026)

Soft particles fade smoke and dust where they meet a wall, by sampling the
scene's depth in the particle's fragment shader. `r_softParticles` is now
`-1` by default, automatic: on from Performance up and off on Minimum, Low
Power and Low, the three presets that set `com_machineSpec 0`. `0` and `1`
force it. No preset target was added: the presets own the tier, so the
55-field footprint, the SYSTEM catalog, the effect journal and the preset
system version are unchanged and nobody is offered the system check again.

Every existing configuration archives `r_softParticles "1"`, the old default,
and the setting never had a menu entry. A saved `1` therefore moves to `-1`
once (`r_softParticlesAutoMigrated`); a saved `0` stays off, and a `1` set
afterwards stays on.

**Measured** on the Intel Iris Xe (Vulkan, 1920x1080, hidden window, Low
preset, the combat wave on `game/airdefense1`): eight alternating windows of
200 frames in one launch, GPU phase timestamps.

| `r_softParticles` | GPU frame | Portal-sky view | Main view |
| --- | ---: | ---: | ---: |
| `1` | 12.4 ms | 4.7 ms | 7.4 ms |
| `-1` (off on Low) | 10.4 ms | 2.8 ms | 7.4 ms |

The 2.0 ms is almost all in the portal-sky view, which drew its own soft
particles and copied its own depth for them. The main view's depth copy
(`feedbackDepthCopy`, 1.8 to 2.0 ms) stays: heat haze still reads depth to
keep nearer geometry out of its refraction. On Vulkan the first soft particle
stage logs once, and at tier 0 it never does; a legacy configuration with `1`
logs the migration once and then draws none, and one with `0` is left alone.

- Not run: OpenGL on the integrated GPU (it lands on the discrete GPU on this
  laptop), a visible window, and the other two bottom presets, which take the
  same path.

## Integrated GPUs start at Low (29 November 2026)

Auto-Detect gave every integrated GPU with 8 GiB of memory or more Balanced at
up to 1080p: stencil shadows, 4x MSAA and a 120 Hz cap. The low-end
measurements above put an Intel Iris Xe at 44 to 50 Hz in combat with stencil
shadows alone, and at 60 Hz only on Low. The owner decided (29 November): a
PC's integrated GPU starts at Low, and Apple Silicon keeps Balanced.

| Machine | Before | Now |
| --- | --- | --- |
| x86 integrated GPU (Intel, AMD), 8 GiB or more | Balanced up to the 1080p class, Performance above | Low at every size |
| Windows on ARM (Snapdragon X) | the same | Low |
| Apple Silicon (macOS, Asahi Linux) | Balanced, Performance above 1080p | unchanged |
| Steam Deck, phones, ARM boards | at most Performance | unchanged |
| Integrated GPU with less than 8 GiB | Performance, Low or Minimum by memory | unchanged |

The CPU's instruction set still ranks nothing: Windows on ARM follows the PC
rule because it is not Apple's GPU and not a Linux board. The Steam Deck,
phones and ARM boards keep their own ceilings, which were decided on their own
evidence; nothing here re-measured them. The reason reported stays "shared-memory
GPU budget". A detected start still presents at the display's refresh rate, so
Low's 60 is its cap only on a 60 Hz panel.

Detection cannot tell a Radeon 890M or an Arc 140V from an Iris Xe: there is
no capacity signal for shared memory and a name list would not keep up. Those
GPUs are two to three times faster and would hold Performance; their owners
raise the preset. The preset system version moves from `1.d7f4b595` to
`1.c4e4c2c5`, so saved configurations are offered the system check once.

- Tests: `tools/tests/ui_performance_presets.py --mutations` (the native
  detection cases, four mutations of the rule) and the in-game
  `performancePresetSelfTest`, which now detects an x86 integrated GPU, Windows
  on ARM and a Steam Deck on any host.
- Not measured: an integrated GPU other than the Iris Xe (96 EU).

## Two depth copies the low tiers no longer make (29 November 2026)

On an integrated GPU a copy of the scene depth is expensive: 1.8 ms of a
1080p frame on the Iris Xe, where the depth has to leave its attachment
layout. With soft particles off on the bottom presets, two passes still made
one each frame, and neither earned it.

**Heat haze.** Heat haze tests its refracted read against the scene depth, so
that it does not smear the weapon in front of it. That test was the last
reader of the main view's depth copy on Minimum, Low Power and Low.
`r_heatHazeDepthReject` is now `-1` by default: on from Performance up; on the
three bottom presets the haze still tests wherever the view has copied the
depth for something else (soft particles forced on, for instance) but makes no
copy of its own, and then draws as Quake 4 shipped it. `0` and `1` force it.
The setting is not archived and has no menu entry, so nothing migrates and no
preset target was added. Both renderers follow it.

**The Vulkan portal-sky mask.** Before a sky box is drawn, the Vulkan renderer
drew the main view's world depth into a second target and copied it, to draw
the sky only where the world leaves it visible
([portal-sky mask](../presentation-owners.md#portal-sky-mask-5-november-2026)).
That copy doubles as the SSAO world depth, and only there does the mask pay.
Measured in the combat wave on `game/airdefense1`, mask on against off, GPU
frame:

| GPU, preset | SSAO | MSAA | Mask on | Mask off |
| --- | --- | ---: | ---: | ---: |
| Iris Xe 1080p, Low | no | 0 | sky view 3.7 ms | sky view 1.2 ms |
| RTX 4060 Laptop 1440p, Performance | no | 0 | 5.89 ms | 5.69 ms |
| RTX 4060 Laptop 1440p, Balanced | no | 4 | 6.10 ms | 5.97 ms |
| RTX 4060 Laptop 1440p, Enhanced | yes | 0 | 6.13 ms | 6.13 ms |
| RTX 4060 Laptop 1440p, Quality | yes | 2 | 6.19 ms | 6.13 ms |
| RTX 4060 Laptop 1440p, Ultra | yes | 4 | 6.80 ms | 7.12 ms |
| RTX 4060 Laptop 1440p, Maximum | yes | 8 | 13.63 ms | 14.66 ms |

`r_vkPortalSkyMask` is now `-1` by default: the mask runs only for a sky whose
main view asks for SSAO. `0` and `1` force it. Enhanced and Quality are within
the spread of their windows either way and keep the mask with the rule; the
presets without SSAO lose a pass that cost them time. The pictures are the
ones the mask's own note already proved equal to the unmasked backdrop.

**Measured** on the Intel Iris Xe (Vulkan, 1920x1080, hidden window with the
frame cap lifted so the GPU stays busy, eight alternating windows of 200
frames in one launch, GPU phase timestamps and the frame rate), both settings
at their old value against both at `-1`:

| Preset, scene | GPU frame before | now | Frame rate before | now |
| --- | ---: | ---: | ---: | ---: |
| Low, combat wave | 9.91 ms | 6.39 ms | 103 fps | 161 fps |
| Low, the same view with nobody in it | 9.87 ms | 6.23 ms | 103 fps | 165 fps |
| Minimum, combat wave | 9.92 ms | 6.29 ms | 102 fps | 162 fps |
| Performance, combat wave | 15.52 ms | 13.94 ms | 61 fps | 68 fps |
| Performance, nobody in view | 14.54 ms | 13.16 ms | 67 fps | 74 fps |

At Low the sky view falls from 2.6 to 0.8 ms and the main view's haze stage
from 2.05 to 0.22 ms; lighting, 3.5 ms, is the largest pass left. Performance
keeps soft particles and its depth copies and gains only the mask. Its 68 fps
in the combat wave leaves no room under a 60 fps cap, which is why integrated
GPUs are detected as Low.

On OpenGL (the Iris Xe selected through the Windows per-application graphics
preference, since OpenGL otherwise starts on the laptop's discrete GPU) Low
runs the combat wave at about 230 fps before and 245 after: only the heat-haze
change applies there.

**A measuring trap.** A hidden window never presents faster than 60 Hz, and
under any cap an integrated GPU with time to spare lowers its clock: every
pass then times longer the less work the frame holds. The first runs of this
change showed lighting 2.5 ms slower once the copies were gone and no gain in
the total, at a held 60 Hz. `com_hiddenWindowCap 0` lifts the hidden-window cap
for a measurement, and with `com_maxfps 0` after the preset the GPU is the
limit; lighting then reads 3.5 ms on both sides. The soft particle figures of
the section above (12.4 to 10.4 ms) were taken in a hidden window at 60 Hz, so
they understate what was saved; the direction stands.

- Tests: `tools/tests/renderer_low_tier_costs.py` (both rules, both
  renderers), `tools/tests/bse_retail_parity.py` (the shared tier test).
- Scripts and data: `.tmp/fps-rem/` (`vk_ab.py`, `final_batch.py`).
- Not run: an integrated GPU other than the Iris Xe; a visible window.
