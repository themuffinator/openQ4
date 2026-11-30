# Controller experience

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [input settings](../../user/input-settings.md), [Steam Deck guide](../../user/steam-deck.md),
[Deck QA](../steam-deck-qa.md), [input key matrix](../input-key-matrix.md),
[input routing](../ui/input-routing.md), `src/sys/sdl3/sdl3_backend.cpp`,
`src/framework/UsercmdGen.cpp`, `src/sys/sys_local.cpp` (rumble mixing) and
`content/baseoq4/pak0/default.cfg`.

Reviewed 21 November 2026 from the point of view of a player who uses only a
controller. The SDL3 layer is broad: HIDAPI drivers for Xbox, PlayStation,
Switch, Steam and Deck controllers, a stable `JOY1`-`JOY32` button mapping,
hotplug, a radial dead zone with move and look curves, Southpaw, trigger
hysteresis, the retained menus' full controller navigation, per-family button
prompts with Confirm/Back swapping, the weapon and quick-chat wheels, motor
rumble with strength and low-battery caps, gyro and touchpad input, the Steam
Deck profile and a "Controller disconnected" notice in the menus. What it lacks
is mostly what makes a pad feel first-class in a modern shooter: the right
controller taking charge, stick aim that reaches full speed and turns quickly,
assistance, gyro that does not borrow the mouse settings, typing without a
keyboard, a complete default layout and setup tools, and evidence from real
controllers. Every item honors five rules:

1. **Mouse and keyboard unchanged.** Nothing here changes mouse or keyboard
   input, their settings or their bindings.
2. **Existing profiles keep their feel.** New defaults reach fresh profiles
   only. Archived values and binds are never rewritten except by an explicit
   preset, reset or a migration that recognizes untouched shipped values.
3. **One look path.** The usercmd and the HF-03 late-look presentation use one
   stick and gyro transform, so the drawn view never disagrees with the aim.
4. **Contained and localized.** SDL3 stays the platform layer and game modules
   see input only through usercmds and the engine interface. New text uses
   `#str_*` entries in every language table; new rows follow the
   [UI visual design](../ui-visual-design.md) and the settings-row checklist, and
   appear in the stock menus wherever those already have the setting's page.
5. **Asset-free tests first.** SDL3 virtual joysticks (`SDL_AttachVirtualJoystick`,
   with sensors and touchpads) drive contracts and gameplay harnesses without
   hardware; physical acceptance is PAD-09 and is never inferred from them.

## PAD completion checkpoints

**Estimate: 75%; 0/10 tasks closed.** The 22 November 2026 increment built
PAD-01 through PAD-08 and qualified each with a native test and a
virtual-controller run in the client
([technical contract](../controller-experience.md),
[release record](../release-completion.md#controllers-the-one-in-your-hands-aim-in-degrees-gyro-layouts-and-haptics-22-november-2026)).
No task is closed: each still owes evidence only a person or a multiplayer
session can give, and PAD-10 is a decision.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PAD-01 — Partial | Every controller open with the active one chosen by use, release on handover, a saved device choice, pause on loss in single-player, the multiplayer HUD notice and the two battery notices; `ControllerRoster` policy test and the `handover`, `pause` and `battery` virtual-controller runs pass. | A multiplayer capture of the HUD notice; a symbol for the battery notices; the stock-menu device row; physical runs under PAD-09. |
| PAD-02 — Partial | Per-stick inner and outer dead zones with an axial option, speeds in degrees per second, turn boost, walk-independent turning, three presets with Custom, and one transform for the usercmd and the late look; existing profiles carried over; measured 157, 90 and 357 degrees per second in the `turnrate` run. | The feel review on two controller families, which decides the fresh-profile preset; stock-menu rows. |
| PAD-03 — Partial | [Decision recorded](../controller-experience.md#pad-03-aim-assistance); slowdown and follow for sticks only in the campaign and Arena, world-screen steadying, the server cap `si_aimAssist` and no assistance under competitive rulesets; policy test and the `assist` run pass (allies ignored, 0.45 and 0.75 on a live enemy, nothing when Off). | Campaign and Arena feel runs, which decide the default (Off for now); the cap shown in the server details and browser; a multiplayer run of the cap; follow measured against a moving target. |
| PAD-04 — Partial | Gyro in its own units with no mouse setting touching it, Yaw, Roll and Player Space, hold-still and at-rest calibration stored per controller, activation with the ratchet, tightening and smoothing, the menu pointer and rows; math test and the `gyro` run pass (90 degrees for a quarter turn whatever the mouse settings). | The direction check and review on DualSense, Switch Pro and Deck; stock-menu rows. |
| PAD-05 — Partial | Retained text and number fields show openQ4's own on-screen keyboard (`guis/menu/keyboard.rui`) when their edit opens by controller or touch and SDL reports no system keyboard (`ui_onScreenKeyboard`): five layers covering every shipped language's letters, shift, caret arrows, DELETE, SPACE and DONE, each also on a controller button drawn on its key, operable by controller, pointer and touch; the panel stands clear of the field. Evidence: `openq4-on-screen-keyboard` (layouts), `openq4-ui-on-screen-keyboard` (document), `controller_runtime.py --scenario keyboard` (a save named with a capital, an accented and a Cyrillic letter, and saved by DONE). 29 November 2026: the console takes it too, with a row of console keys (complete, history, page) and `toggleConsole` to open it from a button; the console itself is now a retained panel ([console presentation](../console-presentation.md)); evidence `openq4-console-presentation`, `openq4-ui-console`, `console_presentation_contract.py` and a hidden-window probe typing, completing and running a command on Vulkan and OpenGL. | The harness's other two cases (a player name, a password-protected local server); device buttons and touch on the keys, the console's included; captures in each language; Deck game mode still showing Steam's keyboard; field defaults that save typing (recent server addresses); the stock chat line, which stays keyboard-only; UI register acceptance (WID-022 and INP-012 are partial). |
| PAD-06 — Partial | Context buttons for votes, Ready, Spectate, chat, team chat, the buy menu, voice chat and quick save and load, with prompts; four layouts with Custom; Reset Controller and Reset Keyboard and Mouse; rows for Toggle Crouch, Always Run and Move Curve; the View button follows its binding in play; D-pad right is next weapon for fresh profiles (decided 30 November 2026, VR paging follows the binding); the `layout` run passes. | Hints on the held scoreboard for its buttons; multiplayer harness runs of the vote and match buttons; Toggle Run and hold-or-toggle zoom rows; stock-menu rows. |
| PAD-07 — Partial | Settings > Controls > Controller > Test Controller opens CONTROLLER TEST: both sticks with their dead zones and outer limits drawn, trigger travel against Trigger Press, the buttons lit in the active family's glyphs, the gyro's trace and calibration state, name, power and battery, a rumble test that runs each motor present in turn, and a Steam Input line. A family's first connection raises two notices naming Prompt Style and Swap Confirm and Back. Evidence: `openq4-ui-retained-controls`; `controller_runtime.py --scenario testpanel` (a virtual DualSense's stick, trigger and button reaching the panel, the four motors in order). | Captures of each family's glyph set and of each language; the Steam Input line with Steam running; UI register rows beyond the interface record; a physical controller. Back closes the panel, so it cannot be shown held. |
| PAD-08 — Partial | Trigger motors on the firing trigger, DualSense trigger feel by weapon, the light for team or health, player lights, side-biased hits, a switch for each and capability gating; the `feedback` run passes on virtual DualSense and Xbox pads. | The #244 reporter's retest; physical DualSense and Xbox review under PAD-09; stock-menu rows. |
| PAD-09 — Partial | The [controller qualification checklist](../controller-qualification.md) is written; no physical controller run is recorded. | One checklist run per family and platform through menus, SP and MP play. |
| PAD-10 — Not started (optional) | A [recommendation](../controller-experience.md#pad-10-recommendation-not-yet-decided) is recorded; nothing is decided or built. | Decide flick stick, co-pilot and HD haptics before any implementation. |

## PAD task evidence and acceptance

- [ ] **PAD-01 — P1, implementation: the controller in your hands is the one in
  charge.** Today `SDL3_OpenFirstController` opens the first gamepad, and a
  gamepad that connects while one is open is ignored until the first is
  removed; only a plain joystick yields to a new gamepad. A Steam Deck with an
  external pad, a wired and a Bluetooth pad, or a remapper (Steam Input,
  DS4Windows, reWASD) presenting a virtual pad beside the physical one can leave
  the wrong device active, so the player's presses do nothing or the prompts
  show the wrong buttons, and turning `in_joystick` off and on is the only way
  out. Deliver: open every gamepad and make the active one the last to press a
  button or move a stick past its dead zone; prompts, the glyph family,
  Confirm/Back, rumble, gyro, touchpad and battery follow it, and the outgoing
  device's held buttons and axes release on handover. Add an archived device
  choice (Automatic, or a saved device chosen from the connected list) as a
  Controller row, and list every device in `listControllers` with the active
  one marked. This device layer is the one MP-25's seats build on, not a
  second implementation. When the active controller goes away during
  single-player gameplay and no other controller takes over, open the pause
  menu with the existing notice; reconnecting never resumes play by itself.
  In multiplayer, show the notice on the HUD and do not pause. Show one notice
  when the active controller's battery reaches the low-battery threshold
  (SDL's battery events) and another when it starts charging. Gates: a virtual
  joystick contract with two pads (connect, use-to-switch, release on handover,
  loss of the inactive and the active pad, reconnect keeping the choice); an SP
  gameplay harness pausing on loss; an MP HUD notice capture; a battery notice
  from the virtual device's power state; physical runs under PAD-09.
  24 November 2026: use moves charge only from a controller that has been put
  down (holding nothing, unused for a second), and a device that moves with
  the one that just took charge is marked its twin, so a remapper's virtual
  pad beside the physical one no longer hands charge over on every stick
  event; gate: the `twins` runtime scenario (79 handovers and a 30% slower
  turn before, none and the single-pad rate after).
- [ ] **PAD-02 — P1, implementation: stick aim that reaches full speed and
  turns quickly.** Today both sticks share one radial inner dead zone (`0.18`)
  with no outer dead zone, so a worn stick that never reports full deflection
  never reaches full speed. One look sensitivity covers both axes. Full-stick
  turning is `in_yawspeed` × Look Sensitivity × the run scale, about 158°/s with
  defaults and always-run, and clicking the stick to walk drops it to about
  105°/s because the run state (`in_anglespeedkey`) scales stick turning as it
  does the keyboard turn keys. Without turn acceleration a 180° turn takes more
  than a second. Deliver: inner and outer dead zones per stick (radial, with an
  axial option for movement); horizontal and vertical look speed shown in
  degrees per second; an optional turn boost that adds yaw after the stick
  holds near full deflection for a short ramp, off while zoomed; stick turning
  independent of walk and run (the keyboard turn keys keep retail scaling); and
  response presets (Classic, today's values; Precise; Dynamic) that set curve,
  dead zones and boost together and show Custom after any edit. Zoom scaling
  (`pm_zoomedSlow`) and the wheels' routing stay. `JoystickMove` and the late-look
  path in `UsercmdGen.cpp` repeat the same look arithmetic today; replace both
  with one function. Classic stays for existing profiles; whether fresh profiles
  get another preset is decided after a human feel review. Gates: asset-free
  transform tests (dead zones, outer clamp, boost ramp, walk independence,
  late look equal to the usercmd); a virtual-joystick turn-rate measurement in
  SP gameplay; a feel review on two controller families.
- [ ] **PAD-03 — P1, decision and implementation: aim assistance for
  controllers.** Raven's Xbox assistance (`pm_AimAssist*`: a target frustum,
  turn slowdown over an enemy and a muzzle bend) compiles only under
  `_XENON`/`_XBOX`, so PC controller players have none, while the archived
  `pm_AimAssist` (default `2`) does nothing. Decide first: reuse or replace that
  code; which forms (slowdown near a target, light pull while the stick moves,
  never a snap to the target); which inputs receive it (sticks; gyro off by
  default; never the mouse); how the input source reaches the game so saves,
  demos and the server see the same decision (a usercmd flag is a protocol and
  demo change under MP-08 and MP-21); and the multiplayer policy. Deliver in
  single-player and SP Arena: Off, Low, Standard and High on the Controller
  tab; applied to live enemies in range and in sight, never allies, corpses or
  scripted actors; and slowdown over interactive world-GUI controls while the
  crosshair is the cursor, for Quake 4's terminals and lift panels. In
  multiplayer: a server setting (off, or allowed up to a cap), off in the
  competitive rulesets, shown in the server details and the browser, and
  unaffected bots. Gates: the recorded decision; game-side contracts (no effect
  from mouse or gyro, strength bounds, nothing through walls); campaign and
  Arena runs with a controller harness; the server cap replicated and enforced;
  existing demos playing back unchanged.
- [ ] **PAD-04 — P2, implementation: gyro aiming on its own terms.** Today gyro
  motion becomes mouse counts and joins the mouse path, so Mouse Sensitivity,
  Mouse CPI, Smooth Mouse, View Filter and mouse acceleration all change gyro
  aim. It reads one sensor axis for turning (local yaw, which feels wrong when
  the controller is tilted), has no calibration for controllers SDL does not
  calibrate, and cannot be paused (ratchet) or limited to zooming. Inversion and
  axes are console-only, and gyro does not move the menu pointer. Deliver: gyro
  input into the shared look transform with its own sensitivity in real-world
  terms (degrees of view per degree of turn, optionally separate vertically),
  independent of every mouse setting; Yaw, Roll and Player Space turning; a
  hold-still calibration stored per controller, with slow bias correction at
  rest; activation choices (always; off while a bound button is held, or on
  only while held; while zoomed) and a `_gyro` binding; small-motion smoothing
  and tightening below a threshold; rows for all of it; and an optional gyro
  menu pointer. Migrate the Deck profile's values to the new units only where
  they are still the shipped ones. Gates: sensor traces replayed through SDL
  virtual sensors giving the expected view change while the mouse settings vary;
  calibration removing an injected bias; activation and ratchet tests; review on
  DualSense, Switch Pro and Deck.
- [ ] **PAD-05 — P1, implementation: typing with only a controller.** Text
  fields (save names, player name, chat, the server address, password and
  filter, Create Server's name, the console) take text only from a keyboard or
  a system keyboard where SDL shows one: Deck game mode through Steam, Android
  and touch tablets. A desktop player on a couch, or any non-Steam install,
  cannot name a save or join a password-protected server. STEAM-05 covers
  Steam's keyboard and waits on STEAM-01. Deliver: a retained on-screen keyboard
  (vector art to the UI specification, controller and touch operation, layouts
  covering every shipped language's characters, shift, accents and symbols,
  with face-button shortcuts for backspace and space), shown when a text field
  takes focus by controller and `SDL_HasScreenKeyboardSupport` reports no
  system keyboard; and field defaults that save typing (a prefilled save name,
  recent server addresses). STEAM-05 later prefers Steam's keyboard where it
  reaches it. The stock interface either uses the same keyboard or is
  documented as keyboard-only. Gates: UI register rows; a harness naming a
  save, setting a player name and joining a password-protected local server
  with controller events only; captures in each shipped language; Deck game
  mode still showing Steam's keyboard.
  - [x] The console (29 November 2026). The keyboard types into the console's
    edit line while it is down, docked under a retained console panel, with a
    row of console keys: COMPLETE (Tab, the left stick's press), the previous
    and next history line (the right stick's press recalls the previous one)
    and a page of the log up and down; DONE runs the line and Back is Escape.
    It shows under `ui_onScreenKeyboard`'s rule, or by the panel's keyboard
    key, and `toggleConsole` opens the console from a bound button. Evidence:
    `openq4-console-presentation`, `openq4-ui-console`,
    `openq4-ui-on-screen-keyboard` (the console row),
    `console_presentation_contract.py`, and `.tmp/console-ui/probe.py`
    (hidden window, Vulkan 1600x900 and OpenGL 1280x720: the keyboard shows
    for the console, types `g_sk`, completes to `g_skill`, runs it, pages the
    log and closes with Back). Not yet driven by a real controller, touch
    screen or headset. See [console presentation](../console-presentation.md).
- [ ] **PAD-06 — P1, implementation: a complete layout and settings.** Today the
  default controller layout gives multiplayer Vote Yes and No, Ready, chat, team
  chat, voice chat, the buy menu, spectating and quick save and load no button
  (they sit on `F1`-`F9`, `T`, `Y` and `B`), so the vote notice and Ready prompt
  name keys a pad player cannot press. Scores and objectives take three inputs
  (View, D-pad up and the touchpad), and D-pad right selects the previous weapon.
  Toggle Crouch, Toggle Run, Always Run, Move Curve and the gyro inversion and
  axes are console settings only, and Load Defaults resets keyboard and
  controller bindings together. Deliver: context actions that put those
  commands on the controller without spending buttons permanently (for example
  the D-pad votes while a vote is open, Ready and Spectate on the held
  scoreboard, and voice chat on a free input in multiplayer), with prompts
  naming those buttons; a decision on D-pad weapon direction for fresh
  profiles; layout presets on the Controller tab (Classic, today's layout, and
  at least one bumper-jump and one one-handed accessibility layout), applied
  only when chosen; Reset Controller and Reset Keyboard and Mouse beside Load
  Defaults; and rows for the console-only settings above, with hold or toggle
  choices for zoom, crouch and run. Gates: fresh-profile binding contracts;
  existing configs left untouched; votes, Ready, buying, chat and quick
  save/load reached with controller events in SP and MP harnesses; localized
  rows in every shipped language.
- [ ] **PAD-07 — P2, implementation: controller setup and test panel.** Add a
  Test panel to Controls > Controller: both sticks with their dead zones and
  outer limits drawn, trigger travel against Trigger Press, buttons lit as the
  active family's glyphs, the gyro trace and calibration state, a rumble test
  for each motor present, battery and connection, matching the Android setup's
  live look-speed test. The first connection of a controller family shows a
  one-time notice naming Prompt Style and Swap Confirm and Back. When SDL
  reports a Steam Input virtual pad (`SDL_GetGamepadSteamHandle`) and the gyro
  or touchpad is not reaching the game, say so and point to the Steam Deck
  guide. Gates: UI register rows; virtual-joystick state reaching the panel;
  captures of each family's glyph set.
- [ ] **PAD-08 — P2, implementation: haptics and lights.** Motor rumble comes
  from screen-shaking sounds plus, in the development tree, per-shot pulses,
  the lightning gun and gauntlet hum and damage thumps (#244), mixed in
  `sys_local.cpp` under the Rumble, strength and low-battery settings. Add, where
  SDL reports the capability: Xbox trigger motors (`SDL_RumbleGamepadTriggers`)
  for firing; DualSense adaptive trigger resistance per weapon through
  `SDL_SendGamepadEffect`; lightbar or LED colour (team colour in multiplayer,
  a health or fixed colour in single-player, `SDL_SetGamepadLED`); player-number
  LEDs (`SDL_SetGamepadPlayerIndex`, shared with MP-25's seats); and left/right
  motor balance from the direction of damage. Each has its own switch under the
  existing Rumble master; menus, pause, suspend and loss stop everything.
  Gates: capability-gated contracts (devices without the feature unchanged); a
  virtual device receiving the expected calls; the #244 reporter's retest on an
  Elite Series 2; physical DualSense and Xbox review under PAD-09.
- [ ] **PAD-09 — P1, qualification: controller families on real hardware.**
  Write one controller checklist in `docs/dev/` that UI-02, the platform signoffs,
  AND-02 and the multiplayer human checks cite instead of repeating. Families:
  Xbox Series and One (USB, Bluetooth, wireless adapter) and Elite paddles,
  DualShock 4, DualSense and Edge, Switch Pro and a Joy-Con pair, a generic
  XInput pad, Steam Deck controls, a Steam Input virtual pad and one flight
  stick on the raw-joystick path. Platforms: Windows x64, Linux x64, Deck game
  and desktop modes, and the macOS preview. For each: detection, hotplug and
  handover, prompts and Confirm/Back, menus with `ui_retained 1` and `0`,
  rumble, triggers and lights, gyro and touchpad, and battery; then SP play
  through combat, a hovertank and a walker section, world terminals, the weapon
  wheel and naming a save, an MP match with voting, Ready, chat, buying and the
  quick-chat wheel, and SP Arena. Bind each record to its build per GOV-03.
  Close when each first-class platform has a recorded pass for the Xbox,
  PlayStation and Nintendo or Deck families and every failure links to an
  issue or task.
- [ ] **PAD-10 — P3, decision: advanced and assistive input.** Decide whether to
  offer flick stick (the right stick points the view's direction, then turns
  with rotation), co-pilot play (two controllers driving one player, for
  assisted play) and HD haptics on DualSense and Switch controllers, each with
  its dependencies on PAD-02, PAD-04 and PAD-08. No implementation is credited
  before the decision.
