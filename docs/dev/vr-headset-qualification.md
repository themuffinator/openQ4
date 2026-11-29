# VR headset qualification checklist

These are the VR gates that need a person wearing a headset: all of VR-02, and
the hardware halves of VR-01, VR-03, VR-04 and VR-05. Automated fixtures may
never synthesize controller, keyboard or mouse input, and the OpenXR test
runtime cannot show whether tracking feels right, text is readable or a frame
is comfortable. Everything those items can establish without a headset has
simulated-runtime evidence; see
[the roadmap](roadmap/virtual-reality.md#vr-task-evidence-and-acceptance) and the
[XR integration evidence](platform-recovery-review.md#vulkan-egl-and-world-gui-xr-integration-6-november-2026).

Each table names what to do and what counts as a pass. Record one line per
step: pass, fail (with what you saw) or not run, plus the headset, the
OpenXR runtime and its version, and the GPU. Quest standalone is not covered
here: it waits on the AND-05 distribution decision.

## Common setup

- Stage the current build into `.install/` and launch it from there:
  `tools/build/meson_setup.ps1 install -C builddir --no-rebuild --skip-subprojects`.
- Note the build banner at the top of the log (`<version>-dev+g<sha>`) so the
  result binds to a build. The log is `<fs_savepath>\baseoq4\logs\openq4.log`
  (`.home\baseoq4\logs\openq4.log` with the VS Code launches).
- Launch with `+set vr_debug 1` so the log records session, space and focus
  decisions. `vr_status` prints the session, render API, eye size, play space
  and refresh rate.
- Run every section twice: once with `r_renderApi gl` and once with
  `r_renderApi vulkan`. Each runtime available counts separately: SteamVR,
  Meta Quest Link (or Air Link), Monado on Linux, and a Windows Mixed Reality
  headset through SteamVR.
- On Linux, run once on an X11 session and once on a native Wayland session
  (Vulkan, and OpenGL where the runtime binds EGL); with SteamVR on Wayland,
  OpenGL needs `OPENQ4_FORCE_X11=1`.
- Single-player steps use `game/airdefense1` unless they say otherwise;
  multiplayer steps host `mp/q4dm1` with `+set si_gameType DM +spawnServer mp/q4dm1`
  and join it from a second, flat client.

## 1. Session, submission and recovery (VR-01, VR-06)

| # | Do this | Pass when |
| --- | --- | --- |
| 1.1 | Set **VR Mode** to Enabled in Settings > Game Options > Virtual Reality. | The headset shows the floating menu screen within a few seconds; on Vulkan the renderer restarts once, then stays. |
| 1.2 | Start a map, then minimize the desktop window, cover it with another window, and restore it. | The headset never stops or stutters; the desktop mirror resumes when restored. |
| 1.3 | Quit the runtime (SteamVR: close it) during gameplay; start it again; enter `vr_restart`. | The game carries on in the desktop window, then returns to the headset with the controllers working. |
| 1.4 | Take the headset off until the runtime idles it, then put it back on. Repeat by opening the runtime's own menu (SteamVR dashboard, Meta menu) and closing it. | Rendering pauses and resumes; no stuck movement or fire. In single player the pause menu is up when you return and Resume continues; in multiplayer the match carries on. |
| 1.5 | Run `vid_restart` during VR gameplay. | VR resumes without a restart of the game; `vr_status` shows a running session. |
| 1.6 | Set **VR Mode** to Disabled, then back to Enabled. | Desktop play is unchanged while off; VR returns when on. |
| 1.7 | Step aside, turn, and use the headset's own recenter (for example hold the Meta button). | You end up at the origin facing forward in one clean step: no jump, slide or second correction a moment later. |
| 1.8 | Resize and maximize the desktop window during VR gameplay, then set **VR Mode** to Disabled. | The mirror fills the window at each size; the flat view afterwards fits the window. |
| 1.9 | Load the runtime with another application or a heavy desktop task while in VR gameplay, so the compositor stalls for a moment. | The session survives a short stall (the console may say a swapchain image was waited for again); only a stall of more than a second returns VR to the desktop. |

## 2. Refresh, latency and frame cost (VR-02, VR-04)

| # | Do this | Pass when |
| --- | --- | --- |
| 2.1 | In the runtime's performance overlay, watch frame timing in the airdefense1 battle and in a dark indoor map (`game/hangar1`). | Frames hold the headset's refresh rate (90, 80 or 72 Hz) with no repeating reprojection in ordinary play. Note any sustained drops and where. |
| 2.2 | Run `python tools/tests/openxr_vr_stereo_cost.py --basepath <Quake 4> --system-runtime --render-api gl`, then `--render-api vulkan`, with the headset on. Repeat both with `--preset quality` (shadow maps on). | Report the printed stereo CPU and GPU p95/p99 against the budget for the headset's rate: 11.1 ms at 90 Hz, 12.5 ms at 80 Hz, 13.9 ms at 72 Hz. Attach all four `report.json` files. |
| 2.3 | Turn your head quickly left and right while looking at a doorway edge. | The world stays fixed in space; no lag, swim or judder. |

## 3. Aim, hands and weapons (VR-02)

| # | Do this | Pass when |
| --- | --- | --- |
| 3.1 | With **Aim** set to Controller, aim at targets near and far and fire. | Shots land on the laser dot at every distance. |
| 3.2 | Switch **Weapon Hand** to left, repeat 3.1, switch back. | The gun, laser and fire button follow the chosen hand. |
| 3.3 | Hold the foregrip of a two-handed weapon (machine gun, rocket launcher) with the off hand. | The gun steadies along both hands; releasing returns to one-handed aim without a jump. |
| 3.4 | Fire, take damage and pick up items. | Each produces controller vibration, scaled by `vr_hapticStrength`. |
| 3.5 | Zoom with a scoped weapon. | Each eye magnifies by the weapon's own zoom; the dot marks the aim. |
| 3.6 | Cycle every weapon, including the Awakening weapons in `q4xbase`. | Every gun sits in the hand at full size, gripped where its own model holds it. |
| 3.7 | Aim at a mark with the controller tilted well down, then in turn: click the weapon-hand stick, load a quick save, leave a vehicle, and sit through a cutscene. Fire at the mark after each. In multiplayer, repeat after a respawn and a teleporter. | Shots keep landing on the laser dot; it never ends up a fixed angle above or below them. |
| 3.8 | Squeeze the off-hand grip away from the gun, turn the weapon hand towards a weapon on the wheel and let go. | The wheel highlights the weapon you point towards and switches to it. |
| 3.9 | Hold the gun close to your chest, at arm's length, overhead and across your body. Watch the weapon arm. | A forearm and an upper arm join your shoulder to the hand on the grip at every reach, bending at the elbow; no gap, kink or stray second forearm. |
| 3.10 | Move the off hand about freely, then squeeze its grip on the foregrip, release, and reload. | The off hand follows its controller; it goes to the gun for the two-handed grip and for the reload, and comes back without a snap. |
| 3.11 | Cycle every weapon, including the Awakening weapons in `q4xbase`, looking at both arms. | Every gun keeps both arms attached; a gun whose model has no arms of its own shows the character's own hands instead. |
| 3.12 | Switch **Weapon Hand** to left and look at both hands. | The character's own (simpler) hands hold the gun and follow the right controller; no modelled right hand sits on a left arm. |
| 3.13 | Put the gun hand behind a door frame, a crate and a wall corner. | The gun is hidden by what the hand is behind, at the depth both eyes agree on. |
| 3.14 | On Valve Index controllers, hold both controllers normally without squeezing. | No weapon switch, no weapon wheel and no two-handed grip until you squeeze. |
| 3.15 | On Valve Index controllers, squeeze the left trackpad firmly, then rest a thumb on it without pressing. | The firm squeeze toggles the flashlight; a resting thumb does nothing. |
| 3.16 | On HTC Vive wands, press each trackpad up, down, left, right and in the middle; then rest a thumb on the right pad without pressing. | Right: up crouches, down jumps, left and right turn, the middle recentres when held. Left: up toggles the flashlight, down reloads, the middle runs. A resting thumb on the right pad neither turns nor changes weapon; the left pad walks as before. |
| 3.17 | On Windows Mixed Reality controllers, press each touchpad in its upper and lower half; click both thumbsticks. | Upper half: crouch (right), flashlight (left). Lower half: jump (right), reload (left). The thumbstick clicks keep their own actions. |
| 3.18 | With a mirror or your shadow in view, point the gun straight up, then straight down, rolling your wrist. | Your character in the mirror or shadow keeps facing one way; it no longer spins on the spot. |
| 3.19 | Set **Weapon Hand** to Left. Hold each gun close to your face, turn it, and let go of it with the right hand and take hold again. | A left hand grips each gun as the right hand did, the right hand supports it and follows its controller when free; no arm is dark, see-through or inside out, and the gun's displays read the right way round. |
| 3.20 | Single player. Push the gun hand through a wall, a closed door and a crate, by reaching out and by stepping up to it in room scale, and fire the machine gun, the shotgun, the lightning gun and the gauntlet. Then stand back a little, reach through again and fire one rocket. Repeat while physically crouched under something low, and once in multiplayer. | The laser dot sits on the near face of what the gun went into. Bullets, pellets and the beam strike that face, the tracer starts on your side, and nothing beyond is hit. The rocket bursts on that face and its blast reaches you. Multiplayer shots still leave the eye and land on the dot. |
| 3.21 | Let an enemy hit you from your left, your right and straight ahead; then turn your head well to one side and take a hit from where your body faces. | The hand on the hit's side vibrates clearly more than the other, judged from where your head faces; a hit from ahead shakes both alike. Note whether the difference is easy to feel. |
| 3.22 | Fire a rocket at a wall a few metres away, then at one far off; stand near an exploding barrel; in `game/airdefense1` watch the battle's explosions. | Each nearby blast rumbles both hands with its screen shake and sound, softer the farther it is; distant ones do not. Note whether any blast feels too strong or misses. |
| 3.23 | Reload the machine gun, shotgun, nailgun, hyperblaster and rocket launcher, and in `q4xbase` the goob gun. | The off hand ticks with each reload sound (magazine out, magazine in, bolt, each shell), in time with it. A gun whose reload makes no sound (the spike gun) stays still. |
| 3.24 | Switch weapons several times, then drop off a ledge of about two metres, a bigger fall, and jump on level ground. | The weapon hand feels each gun come up; both hands jolt on landing, harder for the bigger fall; an ordinary jump stays still. |
| 3.25 | Set `vr_hapticEvents 0` and repeat 3.22 to 3.24, then fire and take a hit. | Blasts, reloads, draws and landings stop; shots and hits still vibrate. Set it back to 1. |
| 3.26 | With **Your Body** on With Arms, hold the off hand out with its index finger pointing, and watch where the drawn fingertip is against your own. Repeat left-handed. | The drawn index fingertip is within about 2 cm of where your real fingertip is, in both hands; note the offset in the report if not. |

## 4. Body, space and movement (VR-02, VR-03)

| # | Do this | Pass when |
| --- | --- | --- |
| 4.1 | Set **Play Space** to Standing; stand, crouch in the room, sit on a chair, stand again. | Your character's eye height follows yours from the floor; crouching in the room crouches the character; sitting does not lower the standing height after a recenter. |
| 4.2 | Recenter (`vr_recenter`) while crouched in Standing. | Standing up again puts you at your standing height, not above it. |
| 4.3 | Set **Play Space** to Seated, sit, recenter. | The view sits at the character's eye height wherever you recentered. |
| 4.4 | Run `vr_calibrateHeight` standing, then compare with your real height. | The measured height (in the log) is within a few centimetres of yours. |
| 4.5 | With room scale on, walk into a wall and around a crate. | The character stops at the wall; walking around the crate does not drift the view from the body. |
| 4.6 | Walk with the stick (both **Walk Direction** settings), snap-turn and smooth-turn. | Movement follows the chosen direction; turning is comfortable; the comfort vignette darkens only while the stick moves or turns you. |
| 4.7 | In multiplayer, walk in the room and around the arena with a flat client watching. | The flat client sees you move once (no doubled movement) and your own view does not correct back. |
| 4.8 | With room scale on, take a few slow steps about the room, in single player and in multiplayer, watching a nearby edge. | The view glides with your head while the character follows: no shimmer or step back each moment, and in multiplayer the comfort vignette stays open. |
| 4.9 | Look down at yourself standing, then at your feet. | A chest, belt, legs and feet stand under you at your own size, feet on the floor where yours are; looking down does not show the inside of the collar. |
| 4.10 | Glance left and right, then turn your whole body, then walk with the stick while looking sideways. | The body stays put for a glance, comes round when you turn, and faces the way you walk; it never follows the gun hand. |
| 4.11 | Bend your knees slowly into a full crouch and stand again. | The knees bend with you and the feet stay planted; the chest never rises into view or sinks through the floor. |
| 4.12 | Stand 30 cm to one side of where you recentred and snap-turn several times; repeat with smooth turning. | The world turns about your head: no sideways slide with each turn. |
| 4.13 | Start VR with the headset lying on the desk, then put it on and hold the weapon-hand stick in for a second. | The view is at your character's height and facing forwards after the hold (the controllers buzz); `vr_standingHeight` did not take a height from the desk. |
| 4.14 | With the gun hanging at your side pointing well off to one side, start a level, load a save and step through a teleporter. | You face the way the level intends each time, whatever the hand does. |

## 5. Vehicles, cinematics and transitions (VR-02)

| # | Do this | Pass when |
| --- | --- | --- |
| 5.1 | Ride the hover tank in `game/convoy1` and the walker in `game/walker`, aiming with the head. | The seated view is stable, the HUD hangs on the line of sight, and the vehicle aims where you look. |
| 5.2 | Watch a cinematic and a loading screen. | They play on the floating screen at a comfortable distance. |
| 5.3 | Die, respawn, and load a save. | Each transition is free of flashes or a view stuck at the wrong height. |
| 5.4 | Snap-turn several times, then finish a level, and separately load a save. | The next level starts facing the way its start faces, and the save loads facing the way it was saved, not turned by the earlier snap turns. |
| 5.5 | Save in the walker's seat facing somewhere other than straight ahead, load the save, and look around. | The view loads facing the way you saved, along the walker's sights; nothing swings round after the load. |
| 5.6 | Climb onto an open gun (airdefense1's anti-aircraft gun) and look down and around. | Your character stands at the controls under you, hands on the handles, at your height; no body sits inside the walker or the hovertank. |
| 5.7 | In multiplayer on someone else's server, with the gun hanging well off to one side, respawn and go through a teleporter. | You face the way the spawn point or teleporter sends you, whatever the hand does. |

## 6. Menus, HUD and screens in the world (VR-01, VR-02)

| # | Do this | Pass when |
| --- | --- | --- |
| 6.1 | Point at every main-menu item and every Settings tab and row, and pull the trigger. | Every one is reachable and responds; the weapon-hand and off-hand grips step between tabs. |
| 6.2 | Read the HUD (Status Display set to HUD), objective text and a terminal screen; the wrist displays are 8.13-8.18. | Text is sharp and readable at the default HUD distance and width. |
| 6.3 | In single player, point the weapon hand at a door panel and a lift call screen and pull the trigger. | The cursor sits where the laser meets the screen and the screen responds. |
| 6.4 | In multiplayer, look at the objective markers in CTF (`mp/q4ctf1`). | Markers sit at HUD depth, follow your head and stay inside the HUD. |
| 6.5 | In multiplayer, hit another player (or `testHudOverlays`) and watch the damage number. | The number rises from the player you hit, not below or beside them. |
| 6.6 | In single player, press a door panel and a lift call with the off hand's fingertip (airdefense2 has a lift call by its first lift). Then rest the fingertip a few centimetres from the screen for ten seconds. | The cursor follows the fingertip once it is a few centimetres away; one poke is one click with a firm tick; resting near the screen, holding still or with a natural tremor, clicks nothing. Note whether the contact point feels early or late. |
| 6.7 | Repeat 6.6 with **Your Body** on Legs and Torso, with **Weapon Hand** set to Left, and with no weapon in hand (the weapon hand then presses). In The Awakening (`q4xbase`), press a lift call in Prison with the blaster in hand, then with the freeze gun. | Every case presses where the fingertip meets the screen; with the body's arms off, and with the freeze gun (whose support hand stays on the gun), the press point is a little ahead of the controller. |
| 6.8 | Sweep the laser, then the fingertip, across a screen with several buttons (a terminal with choices). | The hand ticks lightly once per new button and not while the cursor stays on one; a click or a press ticks more firmly. `vr_menuHaptics 0` stops the ticks. |

## 7. Temporal anti-aliasing by eye (VR-05)

| # | Do this | Pass when |
| --- | --- | --- |
| 7.1 | Set `r_temporalAA 1`, look at railings and distant edges, standing still. | Edges settle in both eyes with no shimmer and no ghosting between the eyes. |
| 7.2 | Turn your head fast, and strafe past a fence. | No smearing trails or double images; detail returns within a moment. |
| 7.3 | Set `r_temporalAA 0`. | The image is unchanged apart from edges, with no flashes when switching. |

## 8. Detection, VR Mode and the VR menus (VR-08, VR-09)

Run the first four with each runtime you have (SteamVR, Meta Quest Link,
Windows Mixed Reality, Monado, Virtual Desktop), and note the runtime and
version in the report. The log's `VR_RUNTIME`, `VR_MODE`, `VR_OFFER` and
`VR_DETECT` lines say what openQ4 found and decided.

| # | Do this | Pass when |
| --- | --- | --- |
| 8.1 | With VR Mode off and the runtime not running, start openQ4. | The runtime does not start (no SteamVR window); the log names the runtime (`VR_RUNTIME source=registry` or `active_runtime.json`). On a profile that never chose, the title asks once whether to play in VR by itself. |
| 8.2 | Answer **Yes** with the headset connected and awake. | VR starts at once, VR SETUP opens over the title, and the next launch starts in VR. |
| 8.3 | Set VR Mode to Automatic, switch the headset off (or unplug it), and start openQ4. | The game plays on the desktop within about 20 seconds (`VR_MODE decision=desktop`); note whether the runtime opened its own window or complained. |
| 8.4 | With Automatic on the desktop, switch the headset on mid-game, open the pause menu and choose **Play in VR** on the notice. | Play never switches by itself; **VR headset found** shows in the menus and Play in VR starts VR (on Vulkan after one renderer restart). |
| 8.5 | Press **Look for Headset** on the Virtual Reality tab with the headset off, then on. | The notices say no headset answered, then that one was found. |
| 8.6 | In VR, open the pause menu: VR SETUP, Measure My Height (standing), Recentre View, Turning, Weapon Hand, Comfort Vignette, DONE. | Every row is reachable with the laser and changes what it says; height and recentre take effect where you stand. |
| 8.7 | Read Settings, Game Options and the pause menu in the headset; click small controls (tab strip, list arrows, sliders). | Text reads comfortably at the floating screen's distance (larger than on the desktop); small targets are easy to hit without hunting. |
| 8.8 | Type a player name or server address in the headset. | The game's on-screen keyboard opens on the floating screen and the laser types on it; no keyboard opens on the desktop. |
| 8.9 | With `vr_mirror 1`, open and close menus while someone watches the desktop. | The desktop shows the menu while one is up and the left eye in play. |
| 8.10 | Repeat 8.6 in The Awakening (`q4xbase`). | VR SETUP opens in the Awakening's pause style and works the same. |
| 8.11 | In play, press the menu button with your off hand held naturally, then move and steady that hand. | The menu grows out of the off hand onto a panel facing you, the level still around it; it follows a moved hand and stays still while you hold steady; the pointer's beam and dot are easy to put on a button. |
| 8.12 | Rest the pointer on each pause button and on settings rows. | The button under it grows and lights up at once and the hand ticks once per new control; nothing depends on hovering to appear. |
| 8.13 | Glance at each wrist in a fight, with Status Display on the wrists (`vr_hudMode 1`, the default). | The off-hand wrist's health and armor figures and the weapon wrist's magazine and reserve read at a glance at arm's length, without squinting or bringing the hand closer; the icons are recognisable; nothing hangs in front of your eyes but captions, hit arcs, the weapon wheel, vehicle HUDs and the multiplayer overlay. |
| 8.14 | Turn each wrist toward your eyes and away, raise and lower the arms, and hold the gun two-handed and aim down its sights. | Each display stays upright and facing you however the wrist turns; the weapon wrist's sits below the line of the gun; the support hand's dims on the foregrip; neither covers the sights, and one brought close to the face fades away rather than filling the view. |
| 8.15 | Fire the machinegun dry, reload, switch to the blaster, drop below 25 health, and take hits from either side and behind. | The magazine figure turns amber, then red with RELOAD; the blaster shows the infinity sign; the low-health red pulse is noticeable at the edge of vision; the red arcs round the middle of the view point to each hit. Comfortable, not distracting. |
| 8.16 | Pick up armor and get a new objective; take on a boss (Makron, Network Guardian). | The pickup and objective lines appear on the off-hand wrist and are noticed in time; the boss's bar shows there while the fight lasts. |
| 8.17 | Repeat 8.13 left-handed, after Kane is Stroggified (Strogg colours), in The Awakening and in a multiplayer match. | The wrists swap; the Strogg colours read as well as the Marine ones; the multiplayer score, timer and chat stay in front and readable. |
| 8.18 | Set Status Display to HUD (Virtual Reality tab and VR SETUP). | The whole HUD hangs in front of you again and the wrists are bare; set back, the wrists return. |
| 8.19 | Open the pause from the off hand and press RESUME, then another button, with the weapon hand's fingertip instead of the trigger; rest the fingertip just in front of a button for a few seconds first. Repeat left-handed. | The pointer follows the fingertip near the panel; a poke presses the button under it once, with a firm tick; resting in front presses nothing. |
