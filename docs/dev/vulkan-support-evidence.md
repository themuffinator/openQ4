# Vulkan qualification evidence

Roadmap VK-01 owns additional hardware/platform qualification; VK-02 owns
visible presentation pacing. Windows x64 NVIDIA/Intel support does not qualify
AMD, Linux hardware or MoltenVK. Software Vulkan results remain regression
coverage. This document describes the existing runner, not a support promotion.

`tools/tests/renderer_vulkan_qualification.py` runs the staged package against
the installed retail assets. It records the engine's source/version identity,
package hashes before and after testing, GPU/driver identity, loaded PK4
checksums, launch commands, logs and engine-generated captures. A dirty or
unresolvable engine version, changed package, missing capture, unexpected
renderer warning or incomplete run fails the report. Run `self-test` to check
the parser and synthetic controls without starting the game.

| Suite | Evidence | Limit |
| --- | --- | --- |
| `sp-sweep` | Opening gameplay views on all 29 stock SP maps; warnings compared with GL | Does not play each campaign through |
| `mp-sweep` | Stock MP bot matches, loopback only; warnings compared with GL | Does not establish WAN/cross-machine parity |
| `soak` | Repeated map tours, a video restart, process and Vulkan heap growth | Duration and selected map ring remain part of the result |
| `benchmark` | Repeated synchronous render timings, validation disabled | Device-idle benchmark, not display pacing or input latency |

All four suites use hidden, windowed, input-disabled runs. **Hidden Vulkan
renders offscreen.** Their report's `settings.evidenceScope` explicitly excludes
display latency and automatic support promotion. Device/preset variations may
use `--config`, but it cannot override the runner's window, input, filesystem,
logging or validation invariants. Visible VK-02 runs must retain actual
presentation timing separately, with the workload, foreground conditions,
adapter route, power state and unchanged acceptance budgets.

Example (PowerShell, from the repository root):

```powershell
python tools/tests/renderer_vulkan_qualification.py run --suite sp-sweep `
  --runtime-dir .install --output-dir .tmp/vk-qualification/sp `
  --basepath 'E:\SteamLibrary\steamapps\common\Quake 4' `
  --config vk=vulkan --config gl=gl
```

`--maps` limits a run and must remain visible in the evidence; a subset is not
the full sweep. `--resume` reuses intact passing runs only with the same runtime
and settings. Keep failed reports as evidence; do not loosen image or timing
thresholds to turn them into passes. Platform sign-off also requires VK-01's
recovery, resize, captures, long-session and final-package budget checks, plus
the material/HDR/capture contracts linked from the roadmap.

## Post-VK-04..VK-08 Windows x64 re-qualification and WSL2 llvmpipe regression (11 December 2026)

Re-qualified Windows x64 Vulkan on a clean `debugoptimized` package of commit
`7479b0f3` (`0.15.0-dev+g7479b0f3`, `dirty=False`, `harnessMatches=True`,
static CRT verified) across NVIDIA GeForce RTX 4060 Laptop GPU (`591.74`,
Vulkan `1.4.325`), Intel Iris Xe Graphics (`101.5590`, Vulkan `1.3.284`), and
OpenGL as warning/budget reference. Evidence is retained under `.tmp/vk-gates/`.

### Exact-package `benchmark` (`60/60` pass, `12/12` scenes within `20 / 28 ms` budget)

| Map (`1280x720`, 5 repeats each) | NVIDIA VK median avg / p95 / p99 (ms) | Intel VK median avg / p95 / p99 (ms) | OpenGL ref median avg / p95 / p99 (ms) |
| --- | ---: | ---: | ---: |
| `game/airdefense1` | `4.9 / 8 / 11` | `5.7 / 8 / 10` | `4.9 / 7 / 8` |
| `game/storage2` | `4.1 / 7 / 8` | `4.5 / 8 / 9` | `3.9 / 6 / 9` |
| `game/medlabs` | `4.7 / 8 / 9` | `3.5 / 5 / 7` | `4.1 / 7 / 8` |
| `game/hub1` | `2.9 / 6 / 7` | `4.1 / 6 / 8` | `3.1 / 5 / 7` |

*(Two repeat-0 runs in the initial invocation were externally terminated with
`0xFFFFFFFF` during concurrent workspace activity and passed cleanly under
`--resume`; all 60 runs and package hashes passed with `0` failures.)*

### Recovery, stress drills, soak, and full SP/MP sweeps (`r_vkValidation 1`)

- **Same-process startup recovery gameplay** (`tools/tests/renderer_vulkan_recovery_gameplay.py`):
  `8/8` pass (`window`, `surface`, `swapchain`, `resources` across SP `game/airdefense1`
  and MP `mp/q4dm1`, `runtime unchanged=True`).
- **Live Vulkan swapchain stress drills** (`r_vkHiddenWindowPresent 1`, `r_vkValidation 1`):
  `2/2` pass on NVIDIA RTX 4060 (`143.5 s`) and Intel Iris Xe (`114.3 s`), exercising
  simulated surface loss (`r_vkPresentationFailureTest 2`), withheld-image bounded
  `VK_TIMEOUT` (`r_vkPresentationFailureTest 3`), simulated device-loss automatic
  `vid_restart` recovery (`r_vkPresentationFailureTest 1`), multi-step resize
  (`960x600`, `1600x900`, `1280x720`), and `r_vkTextureMemoryLimit 64` with `8/8`
  non-blank exact-dimension captures per adapter and `0` validation messages.
- **Two-cycle eight-map `soak` with mid-run `vid_restart`** (`--cycles 2 --frames-per-stop 1200`):
  `3/3` pass (`16/16` stops each, `0` validation messages): process memory growth
  `1.050x` on NVIDIA (`616.3 s`), `1.096x` on Intel (`465.1 s`), and `1.067x` on
  OpenGL (`584.2 s`).
- **Full 29-map `sp-sweep` (`87` runs) & 20-map `mp-sweep` (`60` runs)**:
  `0` Vulkan validation messages across all `98` Vulkan runs (`60/60` MP runs
  pass; `84/87` SP runs pass at the 120-frame default settle, with only
  `game/mcc_2` catching its scripted wake-up fade across all three configs
  including OpenGL). Unpinned first-launch auto-detection picked `low`
  (`image_downSize=1`, `#__0200d6f753400`) on Intel vs `enhanced` (`#__0200`) on
  NVIDIA/OpenGL for the same missing stock textures; pinning
  `com_performancePreset=balanced` on all three configs passed `15/15` SP
  (`medlabs`, `storage2`, `process1`, `process2`, and settled `mcc_2` at 360
  frames) and `15/15` MP (`q4dm1`, `q4dm6`, `q4tourney1`, `q4ctf1`, `q4ctf8`)
  with `0` warning differences vs OpenGL and `0` validation messages.

### Linux x64 software Vulkan regression (WSL2 Ubuntu `Mesa 25.2.8 llvmpipe`)

Built clean `7479b0f3` natively on Linux x64 (GCC `13.3.0`, `openQ4-client_x64`,
`renderer-vk_x64.so`, `renderer-gl_x64.so`, `game_x64.so`). All five native C++
Vulkan contract tests (`renderer_display_presentation.py`,
`renderer_vulkan_probe_safety.py`, `renderer_vulkan_vk07_contract.py`,
`renderer_vulkan_vk08_contract.py`, `vk_display_color_mapping.py`) passed, and
live runs on `llvmpipe (LLVM 20.1.2, 256 bits)` (`Mesa 25.2.8`, Vulkan `1.4.318`,
`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`) passed both SP
`game/airdefense1` with live `vid_restart` (`368.1 s`, pre- and post-restart
captures drawn) and MP `mp/q4dm1` with bots (`68.3 s`, capture drawn) under
`VK_LAYER_KHRONOS_validation` with `0` validation messages (`vk01-wsl-llvmpipe-clean`).
Per VK-01 policy, software Vulkan is regression evidence only and does not
promote physical Linux GPU support or change `r_renderApi best`.
