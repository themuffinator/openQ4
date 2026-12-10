# The road to 1.0

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md). It defines what openQ4 1.0 is, which roadmap tasks must close before it ships, and how release versions are numbered before and after it. It adds no tasks of its own: every task below is defined, and its acceptance recorded, in its category document.

**Status: proposed 29 November 2026; the scope and the open decisions are the project owner's to approve.** Until approved, this gate schedules nothing; the roadmap's priorities stand as written.

## What 1.0 is

**openQ4 1.0 is a complete, supported replacement for Quake 4's executables and game code:** the whole Quake 4 campaign and its multiplayer, played from the player's own installed game, on the first-class platforms, with saves, settings and network play that later 1.x releases keep working.

- **Platforms:** Windows x64 and Linux x64, including Steam Deck, are the 1.0 platforms. macOS, Windows ARM64, Linux ARM64 and Android still ship in 1.0 packages at their current tier (preview or experimental), and do not block it.
- **Default-on features block 1.0; opt-in features do not.** Everything a fresh install turns on must pass its task's acceptance. A feature that is off by default (VR, managed matches, enhanced prediction and lag compensation, enhanced physics, PBR for mods, the level editor) may ship in 1.0 marked *Experimental* or *Preview* in the release notes and its guide, as REL-04 already requires.
- **Formats:** from 1.0, saves, configs and demos written by any 1.x release load in every later 1.x release.
- **Out of scope for 1.0:** everything in [after 1.0](#after-10). Those tasks stay on the roadmap with their priorities; they are 1.x work.

## The 1.0 gate

**0 / 34 gate tasks closed.** A gate task closes 1.0 only to the scope in its row; where the row narrows the task, the rest of the task continues after 1.0.

| Task | Area | Scope for 1.0 |
| --- | --- | --- |
| **Q4-02** | Campaign | The full stock campaign played through, with its transitions and saves, on OpenGL and Vulkan on both 1.0 platforms. |
| **Q4-03** | Campaign | Effect parity across the stock campaign and multiplayer maps. |
| **Q4-05** | Campaign | Save failure recovery: a failed restore is reported and recoverable, never a silent bad state. |
| **Q4-07** | Campaign | The historical save corpus that the 1.x save promise starts from. |
| **MP-08** | Multiplayer | Interoperability between the 1.0 platforms over IPv4 and IPv6, at stock player counts, with reconnect. |
| **MP-18** | Multiplayer | Server administration that works: kick, bans that hold, and flood control. The rest of the task continues after 1.0. |
| **HF-07** | Presentation | Supported frame-rate behavior declared and met at 60 to 240 Hz; 360 Hz stays experimental. |
| **FPS-06** | Presentation | No equal-settings regression against 0.13.2 beyond the gate's declared tolerance, on either renderer. |
| **FPS-07** | Presentation | Every cataloged hitch explained, fixed or bounded by the checked ceiling. |
| **VK-01** | Presentation | Vulkan qualified on NVIDIA, AMD and Intel drivers on Windows and Linux; other drivers fall back to OpenGL. |
| **VK-02** | Presentation | Visible presentation pacing on Vulkan, the default renderer. |
| **VK-04** | Presentation | Stock materials draw on Vulkan as on OpenGL. |
| **VK-05** | Presentation | Stock scene and view combinations under Vulkan's internal HDR. |
| **REN-03** | Presentation | Shadow maps, on by default at Quality and Ultra, at their declared quality and cost. |
| **AUD-01** | Audio | Retail distance semantics. |
| **AUD-02** | Audio | Device loss, hotplug and long sessions on the 1.0 platforms, checked by ear. |
| **AUD-07** | Audio | Dialogue subtitles for the stock campaign. |
| **UI-01** | Interface | The default interface's settings and essential pages complete. See [decision D1](#d1-the-interface). |
| **UI-02** | Interface | Text, input and accessibility in the default interface. |
| **UI-03** | Interface | Player and multiplayer workflows in the default interface. |
| **UI-05** | Interface | The recorded visual policy conflicts resolved. |
| **UI-07** | Interface | The default interface within its frame budgets. |
| **PAD-01** | Controller | The controller in use is the one in charge. |
| **PAD-02** | Controller | Stick aim that reaches full speed and turns quickly. |
| **PAD-05** | Controller | Every text field usable with only a controller, which Steam Deck needs. |
| **PAD-06** | Controller | A complete layout and its settings. |
| **PAD-09** | Controller | Steam Deck's built-in controls and one Xbox and one PlayStation family on real hardware. The other families continue after 1.0. |
| **PLAT-01** | Platforms | Linux x64 and Steam Deck physical signoff. |
| **CORE-07** | Engine | The unified game module in a human session across both modes on the 1.0 platforms. macOS and Android follow their own tiers. |
| **PKG-06** | Packaging | One in-place update between two published releases through the in-game updater (0.15.0 to 0.16.0 is the first chance). |
| **REL-01** | Release | The exact-package matrix for the 1.0 packages. |
| **REL-02** | Release | The human visual, motion, sound and accessibility reviews for those packages. |
| **REL-03** | Release | The lifecycle and failure matrix on real hardware, including OpenGL's handling of a GPU reset. |
| **REL-04** | Release | The promotion record: support tiers, the *Experimental* and *Preview* labels, and [decision D3](#d3-signing). |

## Decisions before the gate is final

### D1. The interface

The retained interface is the default (`ui_retained 1`), so 1.0 ships it, and it is 31% complete with 0 of 317 requirements verified.

- **Option A (proposed):** 1.0 qualifies the retained interface's player-facing screens (UI-01, UI-02, UI-03, UI-05, UI-07). Any screen not yet migrated keeps its stock version. The full corpus migration, the authoring editor, the toolkit and the final cutover (UI-04, UI-06, UI-08, UI-09) continue after 1.0.
- **Option B:** 1.0 waits for the final cutover, adding UI-04, UI-06, UI-08 and UI-09 to the gate.

### D2. The Awakening

The expansion is built from unfinished alpha content.

- **Option A (proposed):** The Awakening ships in 1.0 marked *Preview*; its campaign closure (Q4-04) continues after 1.0.
- **Option B:** Q4-04 joins the gate, and 1.0 waits for all thirteen maps to be qualified.

### D3. Signing

REL-04 accepts either a signed Windows package or a stated decision against signing. Signing needs a code-signing certificate, which the project owner would have to acquire.

## After 1.0

Every other open task, with its current priority. The roadmap keeps scheduling them; they do not block 1.0. Tasks marked with a decision move into the gate if that decision takes option B.

- **Presentation:** HF-08, HF-09, VK-06, VK-07, VK-08, FPS-08, REN-02, REN-05, REN-06, REN-07, REN-09, REN-12, REN-13, REN-15, REN-16, REN-18, REN-19, REN-20, REN-21, REN-22, REN-23, REN-24, REN-25, REN-26, REN-27, REN-28, REN-29, REN-30.
- **Ray tracing:** RT-07.
- **Virtual reality:** VR-02, VR-04, VR-07, VR-08, VR-09.
- **Android and Apple:** AND-02, AND-03, AND-04, AND-05, IOS-01, IOS-02, IOS-03, IOS-04, IOS-05, IOS-06.
- **Interface (D1):** UI-04, UI-06, UI-08, UI-09.
- **Campaign:** Q4-04 (D2), Q4-06, Q4-08, Q4-09.
- **Physics:** PHYS-02, PHYS-03, PHYS-04, PHYS-06.
- **Multiplayer:** MP-01, MP-04, MP-06, MP-07, MP-09, MP-10, MP-11, MP-12, MP-13, MP-14, MP-15, MP-16, MP-17, MP-19, MP-20, MP-21, MP-22, MP-23, MP-24, MP-25, MP-26.
- **Audio:** AUD-03, AUD-04, AUD-05, AUD-06.
- **Controller:** PAD-03, PAD-04, PAD-07, PAD-08, PAD-10.
- **Platforms and packaging:** PLAT-02, PLAT-03, PLAT-04, PLAT-05, PKG-05.
- **Steam:** STEAM-01, STEAM-02, STEAM-03, STEAM-04, STEAM-05, STEAM-06.
- **Engine:** CORE-08, CORE-09, CORE-10, CORE-11, CORE-12, CORE-13, CORE-14, CORE-15, CORE-16, CORE-17.
- **Tools:** TOOL-05, TOOL-06.

## Version numbers

### Before 1.0

- **Every feature release raises the minor number** (0.15.0, 0.16.0, 0.17.0). **A release of fixes only raises the patch number** (0.16.1).
- **A compatibility break always takes a minor release, never a patch,** and its upgrade notes say what breaks: a new network protocol, save format or demo format, a game API change that breaks mods' game modules, or a changed package layout.
- **Releases continue from 0.15.0 in order; the project does not renumber.** 0.9.0 was published in July 2026, so a jump to 0.90 would read as older than it is, and a jump to 1.0 would claim a gate that has not closed.
- **The last 0.x release before 1.0 may be named the 1.0 Preview edition,** once every gate task that needs code is closed and only qualification remains.
- A withdrawn version is never reused; 0.14.0 stays withdrawn.

### From 1.0

- **Major (2.0.0):** saves or configs from an earlier major release stop loading, a 1.0 platform is dropped, or the game API breaks every existing mod.
- **Minor (1.1.0):** new features. It may change the network protocol or the demo format; the upgrade notes then say that both ends must update, and every earlier 1.x demo still plays.
- **Patch (1.0.1):** fixes only, with the same network protocol, save format and demo format as its minor release.

### Version strings and tools

- **Every published version is exactly `MAJOR.MINOR.PATCH`, with no suffix.** The in-game updater shipped in 0.15.0 accepts only that form and reads only GitHub's latest release, so a `1.0.0-rc.1` would fail on every 0.15.0 install. Release candidates stay internal frozen candidates (C1, C2, ...) qualified under [release qualification](../release-qualification.md), or are published as GitHub prereleases, which the updater does not offer.
- **New versions write the patch number without padding** (0.16.0, not 0.16.000). The padded 0.10.000 and 0.14.000 are historical.
- **Editions are names, not numbers.** A minor release may carry one (the Multiplayer Edition); a patch release keeps its minor release's name.
- `tools/build/openq4_release_version.py` chooses a minor or patch bump by the size of the changes when the release workflow runs with `bump_mode` `auto`, and never chooses a major bump. Size is not compatibility: choose the bump this policy requires when dispatching the workflow, and use `auto` only when the policy allows either.

## Maintaining this gate

- When a gate task closes, update the count above with its category document and index line. `tools/tests/roadmap_index_contract.py` fails when the count is wrong, a listed task does not exist, a task is listed twice, or an open roadmap task is neither in the gate nor after 1.0.
- A new task goes after 1.0 unless the project owner puts it in the gate.
- Moving a task into or out of the gate, or changing a row's scope, is the project owner's decision; record the date in the status line above.
