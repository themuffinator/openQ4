# Installing and Playing openQ4 on Apple Vision Pro (visionOS)

> **Status:** visionOS support is in-tree and under active qualification (not yet published as a signed official release). See [platform support](../dev/platform-support.md) and [roadmap/ios.md](../dev/roadmap/ios.md).

## Overview

openQ4 on Apple Vision Pro runs as a single app with two presentation modes:

1. **2D Window Mode:** Standard resizable visionOS window locked to uniform aspect scaling, suitable for menus, onboarding, settings, and flat gameplay.
2. **World-Locked Stereoscopic 3D Panel:** Mixed-reality `ImmersiveSpace` powered by CompositorServices and ARKit world tracking. openQ4 renders left and right eye views at full decoupled panel resolution (1920×1080 to 2880×1620) onto a world-locked cinema-scale floating screen with eye-tracked foveation, anisotropic mipmapped filtering, perceptual surroundings dimming, and front-anchored spatial audio.

The head pose positions the floating 3D screen in your room — **head tracking never hijacks the game camera**; aiming stays under your controller.

## Requirements

- **Apple Vision Pro** running **visionOS 2.5 or newer**.
- A paired Bluetooth game controller (DualSense, Xbox, or MFi) — primary gameplay input on visionOS.
- Your own retail copy of **Quake 4 (1.4.2)** imported via the first-run Files picker or **Files → On My Apple Vision Pro → openQ4 → q4base**.

## Entering and Exiting 3D Mode

1. Wait for openQ4 to finish booting; the bottom window ornament appears with **3D** and the gear (**Settings**) icon.
2. Pinch **3D** to enter stereoscopic panel mode:
   - openQ4 switches the Vulkan renderer to decoupled external stereo panel targets (`r_stereoExternalPanel 1`),
   - parks the 2D window to a compact 480 pt black card displaying **Playing in 3D** *before* opening the `ImmersiveSpace` so the compositor layer is never disrupted by a live window resize, and
   - anchors spatial audio to the front sound stage (`.headTracked(.large, .front)`).
3. To leave 3D mode, pinch **Exit** on the parked card's ornament (or press the Digital Crown). openQ4 stops the compositor thread, dismisses the `ImmersiveSpace`, restores your 2D window size, and resumes 2D rendering cleanly.

## Declared 3D Mode Interaction Limits

- **In-game menus and the Settings sheet:** While the stereoscopic 3D panel is active, the floating panel is display-only for gaze/pinch UI clicks. Use your **controller** to navigate in-game menus, or pinch the **Settings (gear)** button on the parked 2D card's ornament to open the UIKit settings sheet.
- **Switching to Arena / Multiplayer from 3D:** Switching game modules (`reloadGameModule`) automatically exits 3D mode first (`Com_DeferTeardownWhile3D`) before tearing down and rebuilding the Vulkan device, preventing stale-image stalls.
- **Data-only mods only:** As on iOS, unsigned third-party native binaries (`.dylib`/`.dll`/`.so`) cannot be loaded from `Documents/`.

## Fidelity Diagnostics

Every time you enter 3D mode, openQ4 writes a supersampling and foveation summary to **`Documents/oq4-3d-fidelity.log`** (readable via the Files app), reporting logical drawable size, per-eye render resolution, panel angular footprint, and supersample ratio.
