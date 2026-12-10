# Loading and startup presentation

The startup screen and the level loading screens must keep animating smoothly
while the engine loads and caches. This record describes how openQ4 presents
frames during blocking work, the rules for code that runs inside it, how to
measure it, and what is still open. Roadmap: FPS-07 (hitch catalog), level-load
class.

## Why the screens hitched

Startup (`idCommonLocal::InitGame`) and a level load (`idSessionLocal::ExecuteMapChange`)
run on the main thread, which owns the renderer, the declaration manager and the
interface. Nothing else can present a frame, so a loading screen is drawn only
when the work offers one: the file system every MiB read, every console print,
the image loader after each image, and a few loops. Two separate pacers then
decided whether the offer drew:

- the startup screen's (`InitializationPresentation`) admitted at most 60 Hz,
  and after its 1.4 s entrance reserved four times each frame's cost for
  loading, which held a 7 ms frame to about 28 fps by design;
- the level pacifier admitted at most 60 Hz and backed off to four times the
  last redraw's cost.

Between offers there was nothing to present at all. Measured on the reference
laptop (OpenGL, hidden 1280x720 window, warm caches, Air Defense 1), startup
presented 79 frames in 3.1 s (median gap 30 ms, worst 121 ms) and the level load
203 frames in 9.6 s (median 22 ms, p95 115 ms, worst 2.8 s).

The longest gaps had no offer in them: skipping the opening cinematic in the
settle frames (one `idGameLocal::RunFrame` that runs about 11,600 game frames,
2.8 s), reading the header of every level image before the image loader starts
(0.4-2.2 s), parsing the collision and `.proc` files, model and material
parses, seeking inside compressed model files, the game script compiler, stock
menu parsing at startup, TrueType atlas builds and waits for worker parses.

## How it works now

**One pacer.** `openq4::LoadingFramePacer` (`src/framework/LoadingFramePacer.h`)
paces both the startup screen and the level pacifier. Frames are scheduled on a
deadline cadence, start to start, at the display's refresh rate or its largest
whole divisor of at most 90 Hz (60 Hz presents 60, 144 Hz presents 72, 240 Hz
80), so the animation advances in equal steps. A lower `com_maxfps` is
honoured. The cadence slows by whole refresh periods only while the cost of a
frame (the median of the last five, so one slow present is ignored) would
exceed 40% of the time, and speeds up again only when the cost fits the faster
cadence with a 10% margin, so it cannot alternate between two rates. A frame
that is less than a quarter period late keeps the cadence; a later one
restarts it, so there are never catch-up bursts. The work always
keeps 40% of an interval after every frame. The first frame of each period
(building the screen's view, uploading the levelshot) is not charged. A paced
level-load frame begins with `openQ4_BeginPacedPresentationFrame`, which starts
the presentation clock without the frame limiter's sleep: with `com_maxfps` at
the display rate (a detected preset's cap) the limiter's own schedule used to
sleep on top of the pacer, up to a frame each time.

**Checkpoints.** `idCommon::LoadingCheckpoint()` offers a frame from anywhere:
the engine, the renderer modules and both game modules. It returns at once off
the main thread, outside blocking work, and when no frame is due, so it is
cheap enough for every item of a long loop. Checkpoints sit between items,
where nothing a loading-screen redraw touches is half-built:

| Where | Granularity |
| --- | --- |
| `idDeclManagerLocal::FindType` | after each declaration parse |
| `idGameLocal::SpawnMapEntities` (SP and MP) | each map entity |
| `idGameLocal::RunFrame` cinematic skip (SP and MP) | each skipped game frame |
| `idCompiler::ParseStatement` (SP and MP) | each script statement |
| `idAnimManager::GetAnim` (SP and MP) | each animation loaded |
| `idWindow::FixupParms` | each stock GUI window |
| `idRenderWorldLocal::InitFromMap`, `ParseModel` | each `.proc` model and surface |
| Collision model vertices, edges, polygons | every 256 vertices/edges, each polygon |
| Level image header prediction | each image |
| `idFile_InZip::Seek` | each 32 KiB re-inflated |

Rules for new checkpoints: only on the main thread's own loop, between items;
never while GL or Vulkan state for an item is half set, never inside the
retained interface's document build (its views are not re-entrant), and never
inside font registration (a redraw can register fonts).

**Presenting while waiting.** Where the main thread waits for a worker it keeps
presenting: a retained document parse (`UI_RetainedTakePrefetched`) and a level
image file still being read by the prefetcher (`idLevelImagePrefetch::Settle`).

**Less work.** Three costs that dominated gaps were removed outright, with
identical results:

- *Hit-material maps* (`MT_GetMaterialTypeArray`): every pixel searched every
  material type, twice when no tint matched. Each distinct tint is now searched
  once.
- *Script immediates* (`idCompiler::FindImmediate`): every constant a script
  names searched the whole list of constants. A value-keyed index returns the
  same def (only `GetImmediate` creates immediates, and only when none matches;
  floats are keyed by `==`, NaN and over-long strings are never indexed, and
  freeing any immediate rebuilds the index). The compiled program is
  unchanged: `disasmScript` output for the game scripts and Air Defense 1 is
  byte-identical, and a save written by the previous build loads (the
  program checksum covers every operand's def number).
- *TrueType atlases*: a face's glyphs rasterise on up to seven worker threads
  plus the main thread, merged in index order (`R_TTFForEachGlyphBlock`).

**Continuity.** The startup screen's view stays alive after startup, so the
session's fallback loading screen (shown until the first menu or level) draws
the same view on instead of building a new one in its first frame, and the
animation does not restart.

## From the startup screen to the first loading screen

A launch with a level on the command line (`+map`, as the VS Code launches
use) went from the startup screen to a 240 ms fade to black, then held black,
with the window not answering, while the session unloaded, purged, reloaded
its menus and built the loading screen: 224-352 ms in Air Defense 1, at least
0.4 s in The Awakening's Cryofac, which builds its pause, save and restart
pages then. When a map change starts with no menu and no level up and the
startup view still alive (`startupLoadingHandoff`), it now skips the fade and
keeps presenting the startup view through that work, handing straight to the
loading screen's first frame. A start from the menus now takes the same
hand-off after its fade (next section).
Offers draw the view only where the interface can (`RetainedUI_CanUpdateInitialization`),
and the fallback screen's menu watchdog waits while the hand-off is under way.

With the hand-off now measured to the next period's start: Air Defense 1
presents 14-19 frames from the end of startup to the loading screen, longest gap
23-43 ms, on OpenGL and Vulkan; Cryofac 18-20 frames, longest gap 37-39 ms. A
multiplayer server started the same way still has two gaps of 77-164 ms
where it builds its multiplayer menus (retained document builds, below), with
the startup view on screen instead of black.

## From the menus to the first loading screen

A game started from the menus used to fade the menu to black and hold black
until the loading screen built: the old level's unload and the loading screen's
build in a single-player start, and a whole game-module reload as well when the
start changes module (Create Server, Arena, a campaign started while the menus
run as multiplayer). It now takes the same hand-off. The menu fades to black
(240 ms) and the startup view takes over at once, opening on its own black veil
and fading in (240 ms), then presents until the loading screen's first frame
(`idSessionLocal::FadeToStartView`).

- **In the map change** (a new game, a loaded game, a server joined once its
  map is known): `ExecuteMapChange` fades the menu, hands over and sets
  `startupLoadingHandoff`, so loading offers draw the view through the unload.
  A level change, with no menu up, keeps its fade.
- **Before a module reload** (Create Server, Arena's launch, `StartNewGame`
  switching to `game_sp`): the fade in plays out first, since the reload
  presents nothing while it tears the interface down and the last frame stays
  on screen. The view built again inside the reload's `InitGame` starts past
  its entrance (`RetainedUI_SetInitializationContinues`), so it does not open
  from black a second time, and `Draw` presents it, titled LOADING GAME..., until
  the replayed command's map change hands it to the loading screen.
- **Ending it:** the loading screen's start, any GUI opened (`SetGUI`), a
  message box, the menu coming back (`StartMenu`, as a failed module reload
  does), or five seconds of the view's frames outside a map change with
  nothing following, which returns to the menu.

The state is file-scope in `Session.cpp`, because the session clears its
members across the module reload the start runs through. A connect that is
still reaching its server keeps its dialog, with its abort, and the view
starts only with the map change. Dedicated servers and `ui_retained 0` keep the
held black. Hidden-window captures (`createserverstart`, `campaignstart`,
`arenamatch` with `ui_retainedCaptureLoadFade 1`) show the menu half faded,
black, the view (`loading-start-view`), then the level: Create Server's reload
presents 88 frames of the view over 1.6 s, and a campaign start about 15 frames
through the unload.

## The hand-off into the level

When a single-player load ended, the last loading frame stayed on screen for
200-380 ms before the fade into the level began. Timing each step showed three
parts:

- **The working-set trim (100-130 ms).** Doom 3 raised the process's working
  set for a load and reset it afterwards with `Sys_SetPhysicalWorkMemory( -1,
  -1 )`. Only the reset survived, and on Windows it empties the working set,
  after which the first frames page everything back in. It is gone; the heap
  release earlier in the load already returns what the load freed. This alone
  also took the multiplayer hand-off from about 720 ms to 120-240 ms.
- **The start-of-level autosave (50-120 ms).** Its payload write, flush and
  read-back now run on the checkpoint storage worker and it finishes on a
  later frame ([savegame reliability](savegame-reliability.md#performance-characteristics)).
  The hand-off keeps only the 15-25 ms snapshot.
- **The first frame of play (26-86 ms).** Programs linked and render targets
  made on first use, the driver's first draws and the HUD's first raster.
  `idSessionLocal::WarmFirstGameFrame` draws the player's view once, unseen,
  at the end of a single-player load, the way a save preview draws into a
  capture, and the loading screen draws over it. It costs 10-15 ms behind the
  loading screen, and the first frame of play falls to 8-14 ms. A multiplayer
  load skips it: a client has no snapshot to draw yet
  (`com_loadingWarmFirstFrame 0` turns it off).

`com_loadingFrameTrace` now also reports the first two seconds after each
period ends (`LOADING_HANDOFF`, with its longest gaps). Air Defense 1 on the
reference laptop, warm launches (seven before, three after on each renderer,
the last on a busier machine):

| Hand-off | Before | After |
| --- | ---: | ---: |
| Longest gap, OpenGL | 250-382 ms | 33-45 ms |
| Longest gap, Vulkan | 198-342 ms | 26-50 ms |

The fade into the level and its first frames run at 16.7 ms (p95 18-19 ms).

## Measuring

`com_loadingFrameTrace 1` reports every blocking period when the next frame of
any kind presents:

```
LOADING_FRAMES kind=map msec=6393 frames=363 interval p50=16.7 p95=22.9 p99=32.4 max=57.9 over25=15 over50=2 over100=0 draw p50=0.78 p95=1.73 first=2.1 tail=321.9
LOADING_GAP kind=map msec=57.9 at=+3915
```

`first` is the time to the period's first frame and `tail` the time from its end
to the next frame (the hand-off to the menu or the game). `LOADING_GAP` lists the
twelve longest intervals over 25 ms.

`com_loadingFrameTrace 2` (Windows x64) also samples the main thread's stack
whenever no frame has presented for `com_loadingStallMsec` (default 40 ms),
from a watcher thread that suspends the main thread only to copy its stack and
unwinds the copy afterwards (`src/sys/StallSampler.cpp`). Each stall prints the
call path most of its samples share and its hottest leaves, and
`LOADING_STALL_HOT` ranks the functions inside the most stalled samples across
the whole period. `com_loadingStallFocus <name>` ranks only the samples inside a
function whose name contains `name` (`LOADING_STALL_FOCUS`), and a threshold of
5 ms profiles nearly the whole load, frames included. Symbols come from the
PDBs beside the binaries. The trace cvars are not cheats, so a multiplayer
server spawn keeps them.

Probe recipe: a hidden client from a fixed runtime (`.tmp/runtime/candidate`),
an isolated `fs_savepath`, `com_skipLoadingContinue 1`, `g_autoSkipCinematics 1`,
`g_autoExecAfterMapLoad` with a `quit` cfg, `+map game/airdefense1`. Discard the
first launch of a fresh save path (it runs the first-launch preset, a renderer
restart) and judge only runs on a quiet machine: a busy one stretches every
stall.

## Results

Air Defense 1 and startup on the reference laptop (RTX 4060 Laptop), hidden
1280x720 window, warm caches, three interleaved launches of each build per
renderer, medians, with peer sessions keeping the machine about half busy.
Intervals are between consecutive presents, in milliseconds.

| Screen | Renderer | Build | Frames | Median | p95 | p99 | Worst | Gaps over 50 ms | Duration |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Startup | OpenGL | before | 66 | 25.1 | 65.0 | 75.2 | 94.1 | 12 | 2.02 s |
| Startup | OpenGL | after | 82 | 17.3 | 47.2 | 62.4 | 129.7 | 3 | 1.81 s |
| Startup | Vulkan | before | 67 | 23.3 | 66.9 | 88.4 | 89.8 | 11 | 1.94 s |
| Startup | Vulkan | after | 80 | 22.8 | 47.8 | 67.2 | 78.5 | 3 | 2.14 s |
| Level load | OpenGL | before | 157 | 22.0 | 93.2 | 176.0 | 1645.5 | 16 | 6.48 s |
| Level load | OpenGL | after | 389 | 16.7 | 22.6 | 32.9 | 60.3 | 1 | 6.73 s |
| Level load | Vulkan | before | 156 | 21.1 | 88.6 | 162.4 | 2296.1 | 17 | 7.13 s |
| Level load | Vulkan | after | 386 | 16.7 | 21.6 | 38.4 | 53.9 | 2 | 6.75 s |

The level load now holds the display's 60 Hz throughout on both renderers; the
multi-second freeze in the cinematic skip is gone. The load itself takes as
long as before (6.19 against 6.44 s on OpenGL, 6.84 against 6.46 s on Vulkan,
within run-to-run noise): the extra frames cost about what the removed work
saved. The game scripts compile in 0.40-0.46 s instead of 0.77-0.99 s.

Startup is bounded by the startup view's own cost: about 4.5 ms a frame on
OpenGL and 7.5 ms on Vulkan on the busy machine of the table, which put Vulkan
over 40% of a 60 Hz frame for part of startup. The build as committed (cost
median, 10% speed-up margin, no limiter sleep) was then run four more times,
warm, on a quieter machine: startup took 1.44-1.56 s at a 16.8-17.1 ms median
(p95 30-33 ms) and the level load presented at 16.7 ms (p95 21-22 ms, worst
44-55 ms, at most two gaps over 50 ms) on both renderers. The worst startup
gap left is the first frame's driver warm-up on OpenGL (about 117 ms) and the
retained document builds (Open, below).

A multiplayer listen server's `mp/q4dm1` load presented 230 frames in 4.3 s at a
16.8 ms median; the stock interface (`ui_retained 0`) loads and starts normally.

## Open

- **Building a retained document** (`Runtime::LoadCanonical`, 50-80 ms each at
  startup for the preloaded menus, and the HUD at the player's spawn) cannot be
  split: the interface cannot draw another view while one is half-built.
  Making the build itself cheaper is the lever.
- **One large file or animation** (a big `md5anim`, a cube map's DDS on a cold
  disk) is a single read or parse of 40-60 ms.
- **A multiplayer hand-off** still draws its first frame cold (120-240 ms
  under the held loading screen): a client cannot draw before its first
  snapshot, so it gets no warm-up.
- **Cold program compiles in the warm-up.** The first-frame warm-up moves a
  level's first-use compiles behind the loading screen, where a slow one is
  still a gap: Cryofac's shadow-map program takes 171 ms in the NVIDIA OpenGL
  driver. Compiling programs asynchronously would remove it.
- **The first startup frame** waits about 120 ms in the OpenGL driver.
- **A first launch** restarts the renderer for its detected preset after
  startup, with no frame for about three seconds.
- Vulkan render-thread presentation (REN-07) would let presentation overlap the
  work instead of interleaving with it; it is not part of this change.

## CORE-11, CORE-12 and CORE-13 upload, retained-UI, mip-streaming and LRU pass (10 December 2026)

- **Vulkan persistent staging ring, dedicated transfer queue, async pipeline warmup, RT BLAS load pre-build, full OpenGL shadow binary caching and MP warm-up (`CORE-11`, `64cea09e3`, `b2767c5c1`, closed 10 December 2026).**
  - Replaced per-mip VMA staging allocations and per-mip barriers with a double-buffered persistently mapped staging ring (2 × 32 MiB) and whole-texture multi-mip `UploadWholeImage` (`vk_Image.cpp`, `VulkanDevice.cpp`), cutting SP Vulkan `mediaFinish` from 817 ms to 526 ms (**-35.6%**) and MP Vulkan `mediaFinish` from 626 ms to 298 ms (**-52.4%**).
  - Added optional dedicated Vulkan transfer-queue submission (`r_vkDedicatedTransferQueue`, `VulkanDeviceSelection.*`, `VulkanDevice.*`, `vk_Image.cpp`) using Vulkan 1.3 Synchronization2 queue-family release/acquire ownership transfers. Validated with **0 Vulkan validation errors** on RTX 4060 hardware (`dedicated transfer queue active (family 1 -> graphics family 0)`), unit-tested across 71 `VulkanDeviceSelectionTest` cases (Windows & Linux), and set default `0` (opt-in) after RTX 4060 A/B runs showed graphics-queue uploads are faster during idle-GPU level loads (`81.3–85.6 ms` vs `125.6–129.9 ms`).
  - Added background Vulkan pipeline pre-warming (`r_vkAsyncPipelineWarmup 1`, `vk_GuiExecutor.cpp`) compiling 15 core graphics pipelines into a private secondary `VkPipelineCache` and merging via `vkMergePipelineCaches` on the main thread (**0 Vulkan validation errors** on RTX 4060, Intel Iris Xe, and Linux Mesa `lavapipe`), plus load-time static `.proc` RT BLAS pre-build and compaction (`1587/1587 compacted, 25 batches, 9.85 -> 3.57 MiB` in **198 ms** on RTX 4060, `r_vkValidation 1`: **0 errors**).
  - Extended desktop OpenGL `GL_ARB_get_program_binary` disk caching and `GL_KHR_parallel_shader_compile` async checkpointing (`ModernGLShaderLibrary.*`, `draw_arb2.cpp`) across all 14 modern GL programs and all 7 shadow-map/interaction loaders (`19` `.glbin` files cached), plus MP pre-snapshot `WarmFirstGameFrame`. On RTX 4060 NVIDIA OpenGL 4.6, warm `game/airdefense1` dropped **5,246 -> 3,275 ms (-37.6%, `mediaFinish` `2,456 -> 560 ms`, -77.2%)** and Awakening `game/m08_cryofac` dropped **14,578 -> 3,952 ms (-72.9%, `mediaFinish` `9,442 -> 1,574 ms`, -83.3%, `LOADING_HANDOFF_GAP` max `37.0 ms` vs `171 ms` previously)**; on Linux x64 Mesa OpenGL 4.5, warm `mp/q4dm1` dropped **5,560 -> 3,036 ms (-45.4%, `19` `.glbin`s)**.
  - RTX 4060 `performance_suite.py hitch_firstuse` (quality preset, hidden) locked at **58–60 Hz (`p99 16.7–21.9 ms`)** across all 7 first-use scenarios (`give_all`, `spawn_gladiator`, `spawn_tank`, `explosion`, `first_shot`, `scope_zoom`, `flashlight`) on both Vulkan and OpenGL, with pixel-matching Vulkan & OpenGL captures and passing contract suites (`renderer_image_policy_boundaries.py`, `renderer_render_thread_contract.py`, `renderer_vulkan_static_geometry.py`).
- **Retained-UI shorthand and parsed-document caching (`CORE-12`, `4729f632f`, closed 10 December 2026).**
  Added `InlineProperties::Name::shorthands` expansion caching (`src/ui/retained/Runtime.cpp`) and a bounded 24-entry content-stamped parsed `Document` LRU cache across `InitFromFile` and `UI_RetainedPrefetchDocuments` (`src/ui/UserInterfaceRetained.cpp`), cutting repeat `guis/loading/loading.rui` loads from **28 ms to 2–3 ms** (`openq4-retained-ui-test.exe` and `ui_retained_atlas.py` pass).
- **Opt-in progressive texture mip streaming, unified residency accounting and cross-level LRU retention (`CORE-13`, `3c4871718`, closed 10 December 2026).**
  Added default-off `image_mipStreaming` (`image_mipStreamingEntryMaxSize 256`, `image_mipStreamingFrameMsec 4`, `image_mipStreamingBudgetKBPerFrame 4096`) capping initial blocking image uploads via `idBinaryImage::TrimTopMipsToMaxDimension` and promoting top mips by frustum/portal camera distance while honoring `r_vkTextureMemoryLimit`. Verified across five workloads with 0 errors and `jobsShutdown PASS`:
  - **Stock Windows x64 (`game/airdefense1`):** blocking storage **254.6 -> 105.5 MiB (-58.6%)**, all 339 textures (+149.1 MiB) promoted cleanly on Vulkan (`r_vkValidation 1`: **0 errors**) and OpenGL; `r_vkTextureMemoryLimit 96` held strictly at 105.5 MiB (`budgetSkipped=339`).
  - **HD/PBR texture pack (`E:\Games\openQ4-PBR`, 2,488 files / 380 PBR materials):** blocking dynamic storage **686.0 -> 229.7 MiB (-66.5%, -456.3 MiB saved on entry)**, all 330 textures promoted cleanly (`r_vkValidation 1`: **0 errors** on RTX 4060 & Intel Iris Xe); `r_vkTextureMemoryLimit 256` held strictly at `229.7 MiB <= 256 MiB` (`budgetSkipped=330`, `-456.3 MiB` VRAM saved).
  - **The Awakening (`q4xbase`, `m01_stranarus_trench1`):** blocking storage **293.3 -> 153.6 MiB (-47.6%)**, entry load **10,928 -> 9,088 ms (-16.8%)**, 180 textures (+139.7 MiB) promoted cleanly; `m01 -> m02 -> m01` LRU (`com_levelLoadAssetRetentionMB 128`) cut `m02` **3,846 -> 1,298 ms (-66.2%)** and `m01` revisit **6,101 -> 3,159 ms (-48.2%, `1,464` texture + `83` model LRU hits)**.
  - **Linux x64 (Mesa GL 4.5 & Vulkan `lavapipe`):** `lavapipe` `r_vkValidation 1` + `image_mipStreaming 1` passed with **0 errors**; 8-load client LRU tour (`q4dm1..q4dm4` × 2, `com_levelLoadAssetRetentionMB 128`) cut Lap 2 **10,121 -> 4,511 ms (-55.4%, 2.24×)** at a flat `1,914–1,945` loaded-image plateau (`7,231` cumulative hits, `93.3 MiB` kept, `0` evicted), while `si_pure 1` retained **0.0 MiB**.
  - **Android API 35 GLES emulator (`game/airdefense1`):** blocking dynamic texture storage plunged **1,133.7 -> 408.2 MiB (-64.0%, -725.5 MiB saved on entry)** with 339 textures queued for progressive top-mip promotion, **0 errors**, `jobsShutdown PASS`, and verified capture.
  - Unified texture/model/audio residency accounting (`src/renderer/AssetResidency.h`, `listAssetResidency` feeding `TOOL-06`) and Windows hub↔spoke / 8-load MP LRU retention (`-26.1%`/`-28.6%` SP, `-63.5%` MP lap 2, `0.0 MiB` under `si_pure 1`) pass all contract suites. Steam Deck / physical phone signoff remains under `PLAT-01` / `AND-02`.
