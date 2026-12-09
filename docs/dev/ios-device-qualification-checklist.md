# Apple Device Qualification Checklist (IOS-05)

> **Status:** Physical Apple hardware qualification for integrated openQ4 builds is **open** under [roadmap/ios.md](roadmap/ios.md). External `openQ4-ios` user reports provide historical background only and do not qualify the integrated openQ4 tree.

## Purpose

openQ4 does not maintain local iPhone, iPad, or Apple Vision Pro test hardware. Contributor hardware reports qualify **IOS-05** only when they are machine-bound to the exact integrated openQ4 commit and package hashes and verified with `tools/apple/validate_ios_qualification_report.py`.

## Required Hardware Matrix

At least one complete passing report is required for each device class before promoting iOS/iPadOS or visionOS support tiers:

1. `iphone` — iPhone running iOS 16.0 or newer (ProMotion 120 Hz coverage strongly encouraged)
2. `ipad-60hz` — 60 Hz iPad running iPadOS 16.0 or newer
3. `ipad-promotion` — ProMotion 120 Hz iPad Pro running iPadOS 16.0 or newer
4. `vision-pro` — Apple Vision Pro running visionOS 2.5 or newer

Simulator runs (`isSimulator: true`) are rejected by the validator.

## Test Matrix

Every report must record pass status and concrete observations for:

| Check ID | Scope | What to Verify |
| --- | --- | --- |
| `sp_campaign` | All | Boot with retail 1.4.2 `q4base`, load `game/airdefense1` and `game/airdefense2`, play through combat, confirm clean lighting/HUD/audio. |
| `awakening_sp` | All | Load Awakening SP (`q4xbase`) with user-supplied assets and verify SP-only content loads cleanly. |
| `arena_mode` | All | Switch into Arena / `game_mp` mode and back to SP in the same process (`reloadGameModule`), verifying clean module reset. |
| `save_load_local` | All | Create a savegame, kill/relaunch app, and reload cleanly with zero corruption. |
| `portable_save_crossload` | All | Copy a portable v5 save between Windows/Linux/Android and Apple `Documents/baseoq4/savegames/` and verify load in both directions. |
| `mp_desktop_peer` | All | Join a desktop openQ4 listen/dedicated server (`mp/q4dm1`), spawn, play, and disconnect cleanly. |
| `controller_input` | All | Play with an MFi/DualSense/Xbox controller across menus, gameplay, and weapon wheel. |
| `controller_rumble` | All | Verify gameplay weapon/damage rumble and sound-driven shake rumble restart cleanly after backgrounding. |
| `audio_interruption` | All | Trigger Siri / phone call / AirPods disconnect & reconnect; confirm smooth audio ducking and recovery without muting archived `s_volume`. |
| `background_resume` | All | Background app for >= 30 seconds and return; confirm rendering resumes without swapchain deadlock. |
| `thermal_jetsam_soak` | All | Play >= 20 minutes continuously; check `apple_blackbox.log` for Jetsam warnings, thermal state transitions, and stable frame pacing. |
| `touch_controls` | iOS / iPadOS | Floating left stick, right drag-to-look (independent of mouse sensitivity), fire/jump/crouch/zoom/reload/weapons, and in-world GUI screen tap (`Sys_SetTouchScreenTap`). |
| `gyro_aim` | iOS / iPadOS | Enable Gyro Aim in Settings, verify smooth pitch/yaw response, invert-Y, and zero camera spin after resume. |
| `vision_window_2d` | Vision Pro | Launch in 2D window, verify uniform aspect lock, ornament controls, and `openq4://` deep links. |
| `vision_stereo_3d_panel` | Vision Pro | Enter 3D panel mode; verify parked 480 pt blackout card ("Playing in 3D"), world-locked stereo parallax, zero-parallax HUD, and clean exit back to 2D. |
| `vision_foveation` | Vision Pro | Inspect `Documents/oq4-3d-fidelity.log` and confirm eye-tracked foveation rate map active without right-eye fisheye distortion. |
| `vision_spatial_audio_front` | Vision Pro | Confirm game audio anchors to the 3D panel front stage rather than the parked 2D card, and returns to automatic on exit. |
| `vision_3d_to_arena_swap` | Vision Pro | Start an Arena match while in 3D mode; confirm `Com_DeferTeardownWhile3D` exits 3D cleanly before Vulkan teardown with no freeze or crash. |

## Validation Command

```bash
python3 tools/apple/validate_ios_qualification_report.py path/to/report.json
```

Use the `.manifest.json` emitted by `tools/build/package_apple_ipa.py` to copy exact `commit`, `ipaSha256`, and `gameModuleSha256` fields into the report.
