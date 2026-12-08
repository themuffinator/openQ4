# Interface variants

Updated 8 December 2026 (introduced 27 November 2026). The retained interface
(`ui_retained 1`) resolves one **interface variant** at run time: `desktop`,
`touch` or `vr`. A document keeps one layout per screen and adapts it with
variant conditions, or, where a screen's layout genuinely differs (every
settings page, save/load screen, multiplayer page, credits, message box and
on-screen keyboard), loads a dedicated variant document beside it. The stock
interface is unaffected and stays the fallback. Design context:
[visual specification](../ui-visual-design.md) sections 13.2 (viewing profiles),
13.4 (modality) and 13.6 (touch).

## Resolution

`src/ui/retained/InterfaceVariant.h` is engine-free and resolves two values
from a set of signals.

**Device class** (`ui_interfaceDeviceClass`, read-only): `headset` while the VR
session presents; `couch` for the couch platform profile, a television or
Android TV; `handheld` for the `steamdeck` profile or its host signal; on an
Android or iOS/iPadOS build, `tablet` when SDL's `SDL_IsTablet` says so or the
window's shorter side is at least 600 dp, otherwise `phone`; anything else is a
`desk`, touchscreen or not.

**Variant** (`ui_interfaceVariantActive`, read-only), under
`ui_interfaceVariant auto`:

1. `vr` while the VR session presents (`idVRSystem::IsActive`). Nothing else
   resolves `vr`; headset detection and the VR layouts belong to the VR work.
2. Otherwise the pointer the player used last, as section 13.4's modality: a
   finger takes `touch`, a mouse or trackpad takes `desktop`.
3. Before either has been used, the device's own: `touch` on a phone, tablet
   or handheld, `desktop` elsewhere.

`ui_interfaceVariant` (archived; `auto`, `desktop`, `touch` or `vr`) forces a
variant. Forcing `vr` lays the documents out for VR without starting a headset,
which is meant for testing.

## Signals

All signals come through SDL3 (`Sys_SDL_InterfaceSignals` in
`src/sys/sdl3/sdl3_backend.cpp`); there is no new platform dependency.

| Signal | Source |
| --- | --- |
| Mobile build | `SDL_PLATFORM_ANDROID` or `SDL_PLATFORM_IOS` |
| Tablet, television | `SDL_IsTablet`, `SDL_IsTV` |
| Touchscreen | `SDL_GetTouchDevices` with `SDL_TOUCH_DEVICE_DIRECT`, or a finger |
| Keyboard | `SDL_HasKeyboard`, or a key outside the system's (Back, volume, media) while no text field holds the on-screen keyboard |
| Mouse | `SDL_HasMouse`, or a mouse that moved; touch and pen emulation never count |
| Gamepad | `SDL_HasGamepad`, or an active controller input event |
| Pointer used last | a finger down; a mouse that moved 6 px past a finger's lead, pressed or scrolled; a mouse attached |
| Window size | the window's shorter side in dp (pixels over the display scale) |
| Platform profile | `com_platformProfile` (`steamdeck`, `couch`) |
| VR session | `vrSystem->IsActive()` |

SDL on Android reports no keyboards or mice, so there a keyboard or mouse
counts once it is used. Attaching a mouse (`SDL_EVENT_MOUSE_ADDED`) takes the
desktop presentation at once; the last mouse leaving gives it back to the
device. A keyboard's arrival changes `keyboard`, not the variant.

## Live changes

Every `RetainedUI_DefaultViewport` and every query re-resolves, so a headset
starting or stopping, a device attaching and a change of pointer apply in the
next frame. A change between `desktop` and `touch` waits while a finger or
mouse button is down, so a layout never moves under a press: a desktop
touchscreen's first tap completes on the layout it landed on, and the touch
layout follows. VR starting or stopping and a forced change apply at once.
The console prints each change:

```
Interface variant: touch (phone device, touch pointer, keyboard no, mouse no, request auto)
```

## Engine query

`src/ui/RetainedUI.h`:

- `RetainedUI_InterfaceVariant()` and `RetainedUI_InterfaceDeviceClass()`;
- `RetainedUI_InterfaceKeyboard()`, `RetainedUI_InterfaceMouse()` and
  `RetainedUI_InterfaceGamepad()`.

A dedicated server answers `desktop`, `desk`, keyboard/mouse true and gamepad
false.

## Document sources

The runtime's `Viewport` carries `variant`, `device`, `keyboard`, `mouse` and
`gamepad`, and documents read them through view sources, declared like
`view.aspect`:

| View source | State type | Value |
| --- | --- | --- |
| `variant` | string (initial `""`) | `desktop`, `touch` or `vr` |
| `device` | string (initial `""`) | `desk`, `couch`, `handheld`, `phone`, `tablet` or `headset` |
| `keyboard` | boolean | a keyboard is attached or was used |
| `mouse` | boolean | a mouse is attached or was used |
| `gamepad` | boolean | a controller is attached or was used |
| `physical` | number | the physical dp (the platform's density-independent pixel) one document dp spans |
| `target` | number | the document dp a 48 physical dp touch target spans in the touch variant; 0 in the others |

The compiler refuses a source of the wrong type, and the application can
neither read back nor write a view source. `tools/ui/build_retained_screens.py`
has the authoring helpers: `variant_source`, `variant_is(doc, "touch", "vr")`,
`touch_variant`, `device_is`, `keyboard_present`, `mouse_present`,
`gamepad_present`, `physical_density` and `touch_target` (the `target` source).

## Touch reach and interaction

Section 13.6 asks for hit regions of at least 48 dp. For a finger, and for any
pointer in the touch or VR variant, a press that lands on no control reaches
the nearest control whose box, grown to 48 physical dp about its centre
(`48 × Viewport::displayScale` pixels), holds the point. Between close
neighbours the nearer box wins, a control already that large reaches no
further, an open list keeps the finger, and controls a modal blocks are never
reached. A mouse on the desktop keeps exact hits. The VR laser pointer gets the
same reach.

In `src/ui/retained/Runtime.cpp` and `Interaction.cpp`, touch input also handles
three mobile-specific cases:

- **Choice-popup drag and fling:** open dropdown choice lists accept direct
  finger dragging and momentum fling scrolling, matching ordinary scroll lists.
- **Slider vs. vertical-scroll disambiguation:** when a finger starts on a
  horizontal slider inside a scrollable page, an initial vertical drag hands
  off cleanly to page scrolling instead of sliding the value, while a horizontal
  drag locks onto the slider.
- **Long-press tooltip pinning:** holding a finger for 500 ms on a setting row
  pins its tooltip without activating the control; tapping anywhere dismisses
  the pinned tooltip.

## The touch variant

**Why the menus need it.** Every desktop menu lays out on a 720 dp canvas
that spans the view's safe height (960 dp wide below 4:3), so a document dp is
not the platform's dp. On a phone in landscape (2340x1080 at density 2.625) a
document dp spans only 0.57 physical dp, and in portrait 0.43: a 36 dp row is
15 physical dp tall and 17 dp text reads at about 7 dp. Growing those
compositions cannot fix a portrait phone, so the touch variant lays out every
screen in **the device's own physical dp**, adapting cleanly from 360 dp
portrait phones to landscape phones and tablets while preserving Quake 4's
military-instrument visual identity across the Marine, Strogg and Awakening
families:

- **Buttons and plates** (`retained_touch.button`) are open 45-degree chamfered
  plates with the `◥` corner marker (at least 48–56 dp tall, up to 440 dp wide
  in single-column hubs, 16 dp inside the safe area), with 16 dp Marine labels
  that wrap cleanly. Hover, focus and press light the plate and turn the label
  and marker amber/orange; chosen options keep an orange outline.
- **Cards and dialogs** (`touch_card_frame`, `touch_dialog`) use section 6's
  asymmetric chamfered card framing with subtle corner ticks, below-title rules
  and theme-matched Marine, Strogg and Awakening palettes; modals and notices
  size to fit 360 dp viewports (`with_tooltips(..., touch=True)` at 320 dp max
  width with border-box sizing, `with_notices(..., touch=True)` at 328 dp).
- **Text** is 16 dp for labels and values, 17 dp for dialog messages and 20 dp
  for titles, times the player's text size. Prompt bars and desktop breadcrumbs
  step aside; Back is always a dedicated touch button in the header or rail,
  while context/mission cards and campaign wordmarks keep screens grounded.

Every retained screen is covered in the touch variant:

| Screen | Touch layout |
| --- | --- |
| Title (with Mods and Updates overlays), Pauses (Marine, Strogg, Awakening, with Objectives overlay and Mission card), Single Player, Campaigns, Campaign Difficulty, SETTINGS (Marine, Awakening), Restart after death, Restart Level (Marine, Strogg, Awakening), Arena Pause | Menu-level touch layout added to the screen's own document (`touch_menu`, `touch_dialog`, `_touch_mods_dialog`, `_touch_objectives_overlay`): each control twins the composition's control (same label, action, visibility and enabled bindings) and mirrors `depart` opacity transitions, sized through `view.physical` so every target stays in true device dp. |
| Preset Check and Message Box | Dedicated touch documents `guis/menu/touch/presetcheck.rui` and `guis/menu/touch/msgbox.rui` using themed chamfered cards, large action buttons and identical state/verb bindings. |
| GAME OPTIONS, CONTROLS, AUDIO, DISPLAY (Marine and Awakening) and Multiplayer Preferences | Dedicated touch documents `guis/menu/touch/{game,controls,audio,system}[_awakening].rui` and `guis/menu/touch/mp_preferences.rui`, built by the shared settings modules at 368 × 56 dp rows (`touch_geometry`) with 46 dp chamfered choice popups (`TOUCH_CHOICE_POPUP`). A 64 dp header holds Back and the title; categories appear as large buttons and open a scrolling list (1 column on portrait phones, 2-up grid on landscape/tablet). DISPLAY keeps its draft footer (`APPLY CHANGES` and status notice) and 44 dp `Reset to Preset` strips. |
| Load Game and Save Game (Marine, Strogg, Awakening) | Dedicated touch documents `guis/menu/touch/{loadgame,savegame}[_strogg|_awakening].rui` with campaign/auto/quick filters, selected-save preview card, scrolling save list and large load/save/delete actions. |
| Chapters, Arena Campaign, Demos, Credits | Dedicated touch documents `guis/menu/touch/{chapters,arena,demos,credits}.rui`: full chapter list and levelshot preview, Arena tier/match/difficulty picker with briefing and launch card, Demos browser/playback actions, and physical-dp Credits header over the animated credits canvas. |
| Multiplayer hub (with 3D Player Setup), Join Game, Create Server | Dedicated touch documents `guis/menu/touch/{multiplayer,joingame,createserver}.rui`: Multiplayer hub plus live 3D Player Setup (player model card, rotation, name/clan/model/rail color), Join Game browser with filters, details card and centered 3-button sticky footer (`JOIN`, `SPECTATE`, `ADD TO FAVORITES`), and full tabbed Create Server (`SERVER`, `MAPS`, `MATCH`, `RULES`, `LIMITS`, `VOTES`, `ADMIN`) with touch-sized tooltips and wrapped validation notices. |
| In-match Multiplayer (Welcome, Escape, Buy, Summary) | Dedicated touch documents `guis/menu/touch/{mp_welcome,mp_escape,mp_buy,mp_summary}.rui`: full tabbed welcome/join/spectate card, 8-tab in-match escape menu (`TEAM`, `PLAYERS`, `VOTE`, `MATCH`, `SETTINGS`, `VOICE`, `SERVER`, `ADMIN`) with live chat, player roster, vote/admin flows and weapon-order modal, tabbed buy menu with prices/reasons, and end-of-match summary with standings, stats and chat. |
| On-screen keyboard | Dedicated touch document `guis/menu/touch/keyboard.rui` laid out in 1:1 physical dp with large finger-friendly key rows while preserving the `"osk-panel"` node contract. |
| Loading screen | `guis/loading/loading.rui` displays localized `TAP TO CONTINUE` (`#str_233410` in all 12 languages) when `view.variant == "touch"`. |

The adapter (`UserInterfaceRetained.cpp`) resolves variant documents through
`UI_RetainedVariantPath`: in the touch variant it checks
`guis/menu/touch/<exact>.rui` first (preserving `_awakening` and `_strogg`
family documents), then falls back to `guis/menu/touch/<base>.rui` before the
logical desktop path. Prefetching (`UI_RetainedPrefetchDocuments`,
`DropPrefetched`, `UI_RetainedPrefetchReady`, `UI_RetainedPrefetched`) uses the
same resolver so touch menus prefetch cleanly with zero duplicate desktop loads,
and live desktop/touch swaps preserve session state and settings drafts under
the same logical name. A touch document has no 720 dp canvas: its dp is the
device's, and its text sizes divide out the device class's starting text size
(`RetainedUI_DeviceTextDefault`), so a phone's 150 % reads as 100 % there and a
larger choice still grows it.

**Also in the variant:**

- **Reach** (above) gives every small control a 48 dp hit region where its
  neighbours leave room.
- **DISPLAY fits mobile devices** (`retained_system.py`). On `phone` and
  `tablet` devices, desktop-only display rows (`Window Mode`, `Window Width`,
  `Window Height`, `Display Mode`, `Custom Width`, `Custom Height`,
  `Refresh Rate`, the display-mode section heading and their touch `-unit`
  wrappers) hide cleanly so `V-Sync` takes first focus and sits beside
  `Frame Rate Cap` with no blank slot in landscape 2-up grids.
- **CONTROLS fits the devices** (`retained_controls.py`). In the touch variant,
  device categories (`TOUCH`/`MOUSE`, `CONTROLLER`, `AIM`) come first;
  `ON-SCREEN CONTROLS` (`Show in Play`, `Layout Preset`, `Control Size`,
  `Look Sensitivity`, `Touch Layout`) leads the category where the session
  reports built-in touch controls (`controls.touchLayout`, Android), and with
  no mouse the tab and header read `TOUCH` (Turkish keeps its `MOUSE` label).
  Mouse-only rows (`Invert Mouse`, `MOUSE INPUT`, `ACCELERATION`, `Freelook`)
  step aside while `view.mouse` is false; keyboard-only actions (`Reset
  Keyboard`) step aside while `view.keyboard` is false; and key-binding
  categories hide when neither `view.keyboard` nor `view.gamepad` is true,
  reappearing live as soon as a keyboard or controller connects.
- **Text size by device class.** A fresh Android install starts
  `ui_retainedTextScale` at 1.5 on a phone and 1.25 on a tablet
  (`SDL_IsTablet`), set before the saved configuration runs, as a platform
  profile's defaults are, so a saved choice and Android's interface setup
  keep the player's size. The touch layouts divide it back out. Android setup's
  Automatic text resolves to the same base times the system font scale (phone
  150 %, tablet 125 %, rounded to 5 %, at most 200 %). The Steam Deck profile
  starts text at 125 %.
- **Settings rows grow toward the target** in the desktop settings pages
  (`retained_settings_rows.py`), by `min(2, max(1, target / 36))`, when a
  desktop document renders under the touch variant. Desktop documents are
  unchanged: every growth binding gives its authored value outside the touch
  variant (`check_text_bindings`).
- **Text entry** keeps the existing path: the platform's input method where
  the session provides one (Android), otherwise the touch/controller on-screen
  keyboard (`guis/menu/touch/keyboard.rui`), which a touch or controller press
  opens.

The document schema allows 16,384 bindings (was 8,192): CONTROLS, the
largest page, holds about 8,200.

**Testing on a desktop.** `ui_interfaceVariant touch` forces the layout,
`ui_retainedDensity` stands in for a phone's display scale (2.625 for a 2340x1080
phone; 1.3125 for a half-size capture), `ui_retainedSafeArea "l t r b"` for its
cutout and gesture bar, `ui_interfaceTestDevices none phone` (or `keyboard`,
`mouse`, `gamepad`, `tablet`) for the input devices and device class the
documents see. A harness sets `controls.touchLayout` with
`openq4_retainedGui state`.

## Qualification

- `openq4-ui-scrollbar-runtime` and `openq4-ui-choice-scroll-runtime` cover the
  resolver (device classes, pointer lead, VR, requests, parsing), tracker latch,
  every view source including `view.gamepad`, live variant changes, 48 dp touch
  reach at 1 and 2.625 display density, touch choice-popup drag and fling,
  slider vs. vertical-scroll disambiguation, and 500 ms touch long-press tooltip
  pinning.
- `openq4-ui-retained-touch` (`tools/tests/native/UiRetainedScreensTest.cpp
  --touch`) validates all 29 dedicated touch `.rui` documents across Marine,
  Strogg and Awakening families, menu-level touch overlays (`title`, `pause`
  objectives, `depart` opacity), mobile `SCREEN` hiding and zero-gap landscape
  2-up pairing, mobile `CONTROLS` `TOUCH` layout and `view.gamepad`-gated
  bindings, and `loading.rui` `TAP TO CONTINUE` across 360 dp portrait phone
  (`472×1024`, density `1.3125`, safe area `0 36 0 24`), landscape phone
  (`1170×540`, safe area `36 0 36 16`), tablet (`1280×800`, density `1.5`) and
  200 % text scale.
- `ui_retained_resource_lifecycle.py` and the full retained UI native suite
  (`--controls`, `--game`, `--audio`, `--settings`, `--menus`, `--pause`,
  `--loading-hud`, `openq4-ui-on-screen-keyboard`, `openq4-retained-ui`,
  `openq4-ui-value-runtime`) pass alongside all Python UI contracts.
- Live OpenGL desktop captures verified portrait phone (360 dp), landscape
  phone, tablet, single-player in-game (Pause, Objectives, Save Game) and
  multiplayer in-game (Welcome, Escape, Escape Settings) with zero horizontal
  overflow or clipping.
- The Android JVM/JNI setup tests cover Automatic text. Physical phones and
  tablets, Bluetooth keyboards/mice/controllers on Android, desktop
  touchscreens, Steam Deck and headsets remain physical-device qualification
  under AND-04.6.
