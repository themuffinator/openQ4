# Installing and Playing openQ4 on iPhone and iPad

> **Status:** iOS and iPadOS support is in-tree and under active qualification (not yet published as a signed official release). See [platform support](../dev/platform-support.md) and [roadmap/ios.md](../dev/roadmap/ios.md).

## Distribution Policy

openQ4's game module remains governed by the **Quake 4 SDK EULA**, which restricts distribution to free, non-commercial builds. Official Apple mobile builds are therefore built as **sideloadable IPA packages** (for SideStore, AltStore, or local Xcode deployment) and are not submitted to the App Store. openQ4 never bundles retail Quake 4 assets.

## Requirements

- An iPhone or iPad running **iOS / iPadOS 16.0 or newer** (arm64, Metal).
- Your own retail copy of **Quake 4 patched to 1.4.2** (Steam and GOG editions include 1.4.2 by default).
- At least **3.5 GB** of free storage for importing `q4base`.

## Importing Your Retail Quake 4 Data

1. Install and launch **openQ4**. On first launch, the onboarding screen appears.
2. Either:
   - Tap **Choose Quake 4 Folder** and select your Quake 4 installation folder or `q4base` folder (from iCloud Drive, Files, or a connected USB drive); or
   - Copy your `q4base` folder directly into **On My iPhone / iPad → openQ4** using the **Files** app, then tap **I Added Files — Check Again**.
3. openQ4 verifies that all 22 retail 1.4.2 archives (`pak001.pk4` through `pak022.pk4`) are present, automatically lowercases Windows-sourced uppercase filenames for iOS's case-sensitive filesystem, and stages imports atomically so an interrupted copy never corrupts `Documents/q4base`.
4. Tap **Start openQ4**.

## Controls and Settings

- **Touch Controls:** Floating left movement stick (centered wherever your thumb lands), right drag-to-look in absolute view degrees, action buttons (Fire, Jump, Crouch, Zoom, Reload, Weapons), and direct tap interaction on in-world computer terminals.
- **Gyro Aim:** Enable **Gyro Aim** in the gear (**Settings**) sheet for CoreMotion pitch/yaw fine aiming.
- **Game Controllers:** Pair any MFi, DualSense, Xbox, or Switch controller via iOS Bluetooth settings. Touch gameplay controls hide automatically while a controller is active (override with **Always Show Touch Controls** in Settings).
- **Audio:** openQ4 integrates with `AVAudioSession`, gently ducking game volume for Siri/navigation and recovering cleanly after calls or AirPods route changes without overwriting your saved `s_volume`.

## Data-Only Mods

iOS forbids executing unsigned third-party binaries from `Documents/`. Data-only `.pk4` mods (maps, textures, audio, scripts) are supported:

1. Place the mod folder (containing `.pk4` files and optionally `mod.json`) under **Files → On My iPhone/iPad → openQ4**.
2. Open **Settings → Mods → Active Mod**, pick the mod, and restart openQ4.
3. Mods containing `.dll`, `.so`, `.dylib`, or `.framework` binaries are flagged and blocked automatically.

## Deep Links and Siri Shortcuts

openQ4 registers the `openq4://` URL scheme and three iOS 16+ App Intents (available in Shortcuts and Spotlight):

- `openq4://` — Launch openQ4
- `openq4://continue` — Load your newest savegame
- `openq4://map/<mapname>` — Load a map (for example `openq4://map/mp/q4dm1`)
- `openq4://connect/<host[:port]>` — Connect directly to a multiplayer server
- `openq4://mod/<moddir>` — Select a validated data-only mod for the next launch
