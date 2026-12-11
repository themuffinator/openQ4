# Virtual reality

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [OpenXR implementation history](../archive/2026-10-18/plans/2026-10-02-openxr-vr.md),
[player guide](../../user/vr.md) and current
`src/sys/openxr/OpenXRSystem.cpp`.

## VR completion checkpoints

**Estimate: 74%; 4/9 tasks closed.** Credit the OpenGL and Vulkan PC paths,
their fault handling, play spaces and per-eye TAA on the simulated runtime.
Synthetic stereo results do not qualify a headset, its comfort, its frame
budget or standalone Quest; those are the [headset checklist](../vr-headset-qualification.md)
and AND-05.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| VR-01 — Closed (PC scope) | Vulkan (runtime-created device), desktop-independent submission, Wayland EGL and SP world-GUI pointing integrated at render API 32 with VR-06's guarantees; GL/Vulkan SP/MP/menu smokes, the Vulkan fault matrix and Linux Wayland/X11 bindings pass on the simulated runtime. | Quest standalone moved to AND-05 by decision; physical headsets are VR-02. |
| VR-02 — Partial | GL and Vulkan stereo, tracking/input, room scale, play spaces, aiming, haptics, world GUIs, per-eye TAA, comfort controls and (17 November) the player's own body with arms that reach the hands (`vr_body`) provide the testable implementation; the [headset checklist](../vr-headset-qualification.md) is ready to run. 26 November: the first player report from a real headset (Steam Frame, SteamVR, 0.15.0) found play working end to end; its five issues were fixed or answered the same day (adult-sized hands and guns `vr_weaponScale`, HUD below the line of sight, the wheel picked with the weapon-hand stick, controller prompts and a round menu pointer; see release-completion). | Run the checklist on each available PC runtime/headset: combat, refresh/latency, controls, collision, vehicles, HUD/world-GUI readability and recovery; confirm the 26 November fixes and aim accuracy on a headset, and world terminals (untested in that report). 27 November: single-player hand-held shots are cleared from the body's eye with the shot's own clip mask, so a gun pushed through a wall, door, crate or large-shot clip no longer fires from the far side (`openxr_vr_wall_clearance_smoke.py`, failing before the fix); confirm on a headset with checklist 3.20. Directional hit and event haptics (blasts, reload steps, draws, landings; `vr_hapticEvents`) pass `openxr_vr_haptics_smoke.py` in both campaigns; how they feel is checklist 3.21 to 3.25. |
| VR-03 — Closed | STAGE/LOCAL_FLOOR/LOCAL selection with warned fallback, floor-referenced standing height, recentering, calibration and live seated/standing changes pass natively and on the simulated runtime (GL/Vulkan). | Physical body alignment is checklist section 4 (VR-02). |
| VR-04 — Partial | `openxr_vr_stereo_cost.py` records flat/stereo/warm-stereo CPU, build, submit and GPU tails, now at a chosen preset (`--preset quality`); the simulated baselines on this GPU are recorded below. Uploads, dynamic geometry, remote cameras, cached static shadow maps and (8 November) world-GUI quads are shared between the eyes; culling, lights, draws, mirror/reflection/refraction/x-ray maps and dynamic shadow composition stay per eye. `openxr_vr_stereo_share_smoke.py` proves both by work count on OpenGL and Vulkan. | Headset tails against the refresh budgets (checklist 2.2), and sharing work where those tails show a view-independent cost. |
| VR-05 — Closed (approved scope) | Decision: per-eye TAA only. Each eye has its own view identity, history images, motion vectors and resets in the SP game chain and both backends' own temporal scenes; dynamic resolution stays off in VR. SP/MP GL/Vulkan pass the simulated-runtime smoke. | Headset comfort is checklist section 7. Hand presence arrived with the body (VR-02, 17 November); physical-object interaction needs its own design. |
| VR-06 — Closed | Active GL teardown/ownership repair passes native failure cases and simulated-runtime SP/MP gameplay. | Carry guarantees into VR-01 backends; physical controller/headset validation remains VR-02. |
| VR-08 — Partial | 27 November 2026: VR Mode Off/On/Automatic (`vr_enable` 0/1/2; archived 0 and 1 keep their meaning), a side-effect-free stage-one runtime probe (`XR_RUNTIME_JSON`, the Windows registry, the XDG files, the Quest flavor), Automatic's launch-time headset question before the renderer is chosen (OpenGL under `r_renderApi best`), its 20 s settle window, a menu notice for a headset found later (Play in VR, `vr_start`), the title's one-time question when a runtime is installed (`vr_offerAnswered`), `vr_detect` and the `VR_RUNTIME`/`VR_MODE`/`VR_OFFER`/`VR_DETECT` log lines; `openxr_vr_detection_smoke.py` covers no runtime, a runtime without a headset, a headset at launch, one connected later and the once-only question. | Real runtimes (SteamVR, Meta Link, WMR, Monado, Virtual Desktop): their registration read correctly, how each answers `xrGetSystem` with the headset off, asleep or unplugged, and whether Automatic starting SteamVR at launch is acceptable; checklist section 8. |
| VR-09 — Partial | 27 November 2026: the retained interface in VR (`tools/ui/retained_vr.py`, keyed on the shared interface variant `vr`, AND-04.1): VR SETUP (play space, height, recentre, turning, weapon hand, comfort vignette) opened over the title or pause at the first VR entry and from the pause's VR SETUP link and the Virtual Reality tab's Comfort Setup; Game Options opens on Virtual Reality in VR; the desktop-only rows (the flat gun's place and field of view, stereoscopic 3D) leave the page in VR; the Marine, Strogg and Awakening pauses and the Awakening settings pages carry it; menu text at least 1.25x in VR (`ui_retainedVRTextScale`); the game's on-screen keyboard instead of the desktop's whenever VR has the controllers; the desktop mirror shows the menu screen while a menu is up; all 12 languages; `openxr_vr_menu_smoke.py` sets VR SETUP's Turning by pointer before its Laser Sight round. Second round the same day (user: keep players in the 3D world, a minimal menu from the left hand, a clear pointer and hover; Half-Life: Alyx as inspiration, ideas only): menus during play grow out of the off hand on a panel that follows it past a tremor dead zone (`vr_menuAnchor`, `src/framework/VRPanelCore.h`), the world drawn behind every in-game menu; the pause is a bare column of big buttons, no plate, title or ornament (`retained_vr.hand_menu`), each growing and lighting under the pointer; a light beam from the pointing hand (`vrFrameState_t::menuPointer`, game API 66) and a haptic tick per new control; health, armor and ammunition on the off-hand wrist (`vr_hudMode`). The controllers' out-of-the-box binds were checked and left as they are: they press the gamepad's `JOY` keys, bound in default.cfg. Third round the same day (user: wrist ammunition on the armed hand, health and armor on the other, clear text and icons, no HUD by default, the HUD kept as a choice): two wrist displays drawn in each eye (`src/game/VRWristDisplay.cpp`, decisions in `VRWristCore.h` with native tests), the stock HUD and objective notices standing down, Status Display (On Wrists or HUD, `vr_hudMode`) on the Virtual Reality tab and in VR SETUP in all 12 languages; in front of the eyes only captions, damage-direction arcs, the wheel, vehicle HUDs and the multiplayer overlay (the user's choice); captures from `openxr_vr_wrist_smoke.py` in single player, left-handed, the Strogg HUD state, The Awakening and multiplayer. Fourth round the same day (the Half-Life: Alyx study's touch item): in single player a free fingertip presses world screens (one poke one click, `src/framework/VRTouchCore.h`; the drawn off-hand fingertip with `vr_body 2`), the weapon hand's fingertip presses the hand panel, and world screens tick the pointing or touching hand per control (`idUserInterface::HoverControl`); multiplayer keeps its view-based focus, no wire change; `openxr_vr_touch_smoke.py` covers `vr_body` 0/1/2, left-handed, no weapon, the panel and `q4xbase`. | Readability, laser-pointer hit sizes and the desktop mirror judged in a headset; the on-screen keyboard reached by the pointer on a headset; the wrist displays' legibility, placement and comfort (8.13-8.18); the drawn fingertip against a real hand and the contact feel (checklist 3.26, 6.6 to 6.8, 8.19); checklist section 8. |
| VR-07 — Partial | 24 November 2026: desktop stereoscopic 3D (`r_stereo3D`) on OpenGL and Vulkan: side by side (half and full width), top and bottom, red/cyan anaglyph (Dubois) and row interlaced, with depth, convergence and eye swap; SP, MP, menus, the paused menu's backdrop and window-sized screenshots captured in every layout; Settings rows on both interfaces in all 12 languages. | Physical stereo displays (a 3D TV or monitor, side-by-side glasses, a passive interlaced panel, anaglyph glasses); the zero-parallax crosshair; Apple GL and GLES, which decline it. |

## VR task evidence and acceptance

- [x] **VR-01 — P1, integration: review recoverable Vulkan/EGL/Quest changes.**
  Review `archive/worktree-wtq-quest-vr`, especially `0d83c14c4` (Vulkan),
  `f98a1d247` (headset rendering without desktop presentation), `4b5e0c4f9`
  (Wayland/EGL), `65aa9bd88` (Quest) and `9dcd121da` (world-GUI pointing).
  Reconcile selected changes with current renderer APIs, in-tree game code, UI and
  Android packaging rather than replaying the branch wholesale. Gate integration
  on GL/Vulkan test-runtime SP/MP/menu coverage, runtime GPU/device ownership,
  restart/session-loss recovery, validation-clean Vulkan and VR-off parity. Require
  continued headset submission when desktop presentation is unavailable; qualify
  native-Wayland Vulkan/EGL and the appropriate GLX fallback independently.
  Carry VR-06's lifecycle guarantees into each recovered backend/host change.
  Stage-one scope/recovery review is complete in the
  [XR/Android recovery review](../platform-recovery-review.md).
  Complete for the PC scope, 6 November (`f6034967f`, `244cb2457` and the VR-05
  commit): the runtime creates Vulkan's instance and device through
  `XR_KHR_vulkan_enable2` (render API 32), eye images are the executor's output
  per VR target, a frame opens without a desktop swapchain, OpenGL binds through
  EGL on Wayland and GLX on X11, and single-player focus starts at the VR aim.
  VR-06's bounded counts, index checks and deferred retirement cover Vulkan.
  GL and Vulkan (validation on) SP, MP and menu smokes, the play-space and
  per-eye TAA smokes, the Vulkan fault matrix (windowless included) and Linux
  native-Wayland Vulkan/EGL and X11 Vulkan/GLX runs pass on the simulated
  runtime; see the [integration evidence](../platform-recovery-review.md#vulkan-egl-and-world-gui-xr-integration-6-november-2026).
  Quest (`65aa9bd88`) was left to AND-05 by decision and is integrated there
  (12 November). Physical headsets remain VR-02.
  9 November: the review missed two fixes on that branch. The off-axis culling
  planes fix (`ea85bdd7b`) is restored in `3a40f705c`; without it the eyes lost
  near terrain and wreckage on both renderers
  ([evidence](../platform-recovery-review.md#vr-eye-culling-restored-9-november-2026)).
  The seat-turn fix (`383eebfc5`: when a script turns a vehicle in the same
  frame it seats the player, the seat missed that turn, leaving The
  Awakening's m07 speeder bike facing backwards) is restored in `00c2addb7`
  ([evidence](../platform-recovery-review.md#vr-seat-turn-restored-9-november-2026)).
- [ ] **VR-02 — P1, qualification: real headset gameplay and comfort.** Qualify
  available PC runtimes/headsets for refresh pacing, tracking latency, aim/grip,
  handedness, two-hand weapons, haptics, room-scale collision/MP prediction, crouch,
  seated vehicles, zoom, menus/HUD/world GUI and loss/reconnect. Exercise full combat
  and camera transitions. Synthetic stereo/test-runtime success cannot establish
  physical tracking, readable UI or comfort.
  The [headset checklist](../vr-headset-qualification.md) covers every point above
  on both renderers, plus the hardware halves of VR-01 and VR-03 through VR-05.
  10 November: a code audit on the simulated runtime, with no headset, fixed
  defects a headset run would have met at once
  ([release record](../release-completion.md#vr-shots-that-stay-on-the-laser-a-weapon-wheel-that-answers-your-hand-and-a-pause-when-the-headset-comes-off-10-november-2026)):
  a pitch offset between shots and the laser after a load, vehicle exit,
  cutscene or stick click (`BUTTON_VRAIM`, both game modules); levels and
  saves starting turned by earlier snap turns; a weapon wheel the hand could
  not steer under the retained interface; the runtime's recentre applied
  before its change time; no pause when the headset loses focus; zoom that
  snapped; and a mirror that ignored window resizes.
  11 November: six leads that audit verified are fixed
  ([release record](../release-completion.md#vr-room-scale-steps-without-a-stutter-vehicle-saves-that-load-facing-forward-and-damage-numbers-on-their-targets-11-november-2026)):
  the interpolated eye carries the room-scale step the tracking space already
  took (`ShiftTrackingOrigin` reports whether it took it; up to a tic's walk
  of shimmer before, both game modules); a seat restored from a save faces the
  vehicle's eye once VR drives the usercmd again; multiplayer's vignette
  leaves a room-scale step's speed out; multiplayer damage numbers project
  through the HUD layer, not the right eye; a demo recorded in VR writes the
  left eye's views and none of the eyes' 2D; and a checkpoint preview reads
  the left eye, not the desktop mirror. The play-space and multiplayer smokes
  check each one, and each check fails on a build with its fix switched off.
  The audit's last lead is fixed the same day: an OpenGL frame whose
  virtual-screen copy failed, or that reached no target, stayed marked
  presented, so the engine submitted images it never wrote. It now submits no
  layer, as Vulkan; the test runtime's `imageFill:<n>:unbound` fault breaks
  the screen's images for `openxr_lifecycle_runtime.py`, which failed before
  the fix.
  17 November: the player's own body in the headset, and a third audit
  ([release record](../release-completion.md#your-own-body-in-vr-and-a-headset-audit-17-november-2026)).
  `vr_body` (default 2) draws a second render entity of the player model in
  the player's own view only, posed on every draw by `src/framework/VRBody.h`
  in both game modules: the model's rest-pose trunk, scaled to the game's eye
  height, hangs from the neck under the tracked head and turns after the
  head's heading in the tracking space; the legs keep the animation's feet
  and bend to the pelvis; each arm meets the view weapon's own forearm at an
  elbow solved from shoulder to wrist, so the gun keeps Raven's hands, and the
  support hand follows its controller except in the two-handed grip and while
  the weapon is busy. The stock view models and The Awakening's two new ones
  share one arm rig (checked by reading every model's joints; the expansion's
  were not probed in game). The audit, three independent readings of the
  engine, game and renderer sides, led to these fixes: a held gun no longer
  depth-hacked over the world; facing resets and VR's takeover of an untracked
  view face the head, not the weapon hand; frozen views no longer re-anchor
  the world to the hand; turns pivot about the head; input released when the
  runtime stops a session; Valve Index grip bound to its force; recentre from
  the controller, on first focus and at each level, with no standing height
  learned below a metre; head-aimed shots and the water line taken at the
  tracked head; a comfort vignette fixed to the lens under zoom and open
  while paused; the fallback liquid wash drawn into the eyes; motion blur off
  in eye views; per-frame flashlight placement in the hand; and haptics for
  the lightning gun and gauntlet. `vr_bodyAhead` stands the body ahead of the
  player for inspection. Audit leads left open, none blocking the checklist:
  missing buttons on Vive wand, Index and WMR profiles (no flashlight or
  jump on some); the comfort vignette centred on each eye's own axis, which
  canted displays would not fuse; one 100 ms swapchain wait ending the
  session, and any `XR_ERROR_RUNTIME_FAILURE` from an optional call stopping
  VR until `vr_restart` (both pinned by the fault matrix); the third-person
  model's yaw spinning while the gun points near the vertical (mirrors and
  shadows only, now that the body in the eyes has its own heading); the
  projectile launch clearance assuming a muzzle inside the body's box; a
  room-scale catch-up walked in one tic after a pause; multiplayer facing
  resets, which the server sets from the hand's usercmd; no body in vehicle
  seats; and a left-handed hold that uses the model's simpler hands. The
  setting is **Your Body** on the Virtual Reality tab, in all twelve
  language tables, on the stock and the retained pages.
  The same day a second round took those leads
  ([release record](../release-completion.md#vr-controllers-with-fewer-buttons-steadier-sessions-and-the-audits-other-leads-17-november-2026)):
  Index's left trackpad force is the flashlight, and Vive wands and Windows
  Mixed Reality controllers press their touchpads by region
  (`VR_TrackpadRegion`), proven per profile by
  `openxr_vr_controller_profiles_smoke.py` (the test runtime reports a chosen
  profile, `OPENQ4_XR_TEST_PROFILE`); a swapchain wait that times out is made
  again for up to a second; optional calls (haptics, the profile's name,
  refresh rate, performance levels, thread hints) go through `CheckOptional`,
  so a runtime failure there no longer stops VR; the comfort vignette centres
  on the head's forward in both eyes; the third-person model holds its heading
  past 55 degrees of aim pitch (`VR_ModelYawFollow`); a hand-held muzzle and a
  projectile's way are cleared from the hand; a single-player room-scale
  catch-up walks at no more than 5 m/s (`VR_RoomScaleCatchUp`); a multiplayer
  client turns its body onto a facing the server set from the hand
  (`idVRSystem::TurnBody`, game API 60), and the server holds a VR client's
  delta through frozen views as the client does; and an exposed seat shows the
  seat's own pose under the head (`vrBodySeated`). The model heading others
  see still comes from the aim, held near the vertical, not from the head,
  which the server never learns.
  Left-handed hold, 17 November 2026: the view model's own arms now hold a
  gun in the left hand, drawn by an entity of their own as the mirror image
  of the right-handed hold across the gun's upright barrel plane
  (`rvWeapon::GetVRArmsMirror`, `VRBody_MirrorPlacement`); the gun stays as
  modelled and sits in the left hand by the mirrored grip. The earlier
  attempt mirrored partner joints by name, which only the machinegun's rig
  allows: the other rigs hang the left wrist on the gun or number their
  fingers differently, and an offline skinning check stretched their arms up
  to 24 times. A reflected model winds the other way round on screen, which
  the legacy GL passes (`RB_SetSurfaceWinding`, at each surface-space change)
  and the Vulkan per-surface passes (`vkSurfaceWinding_t`) now honour, as the
  modern GL executor did by `negativeScale`; before, both drew such a model
  inside out. `openxr_vr_hold_closeup.py` frames every gun's hold close up,
  right- and left-handed, through the test runtime's new `lens` command, and
  sets each left-handed capture, flipped back, beside the right-handed one.
  Launch clearance, 27 November 2026 (the Half-Life: Alyx study's first
  recommendation, [release record](../release-completion.md#vr-a-gun-pushed-through-a-wall-no-longer-fires-from-the-far-side-27-november-2026)):
  the 17 November clearance traced only what stops bullets, from the tracking
  origin, which is lifted to the standing eye while crouched. One
  `idPlayer::ClearVRShot` now runs every single-player hand-held shot's way
  from the body's eye, which the player's box keeps clear, through the hand
  to the launch point, with the shot's own clip mask
  (`rvWeapon::GetVRShotClipMask`, from `idProjectile::GetClipMask`) and, for
  a projectile, its clip model, and starts a blocked shot 1 unit in front of
  what it met. The aim marker, the tracer's origin and the lightning beam
  follow the same way. `openxr_vr_wall_clearance_smoke.py` shows a rocket
  fired through dispersal's large-shot clip starting beyond it before the fix
  and bursting on it after, against a control shot that bursts on either
  build. Multiplayer keeps its eye-based paths unchanged. The drawn gun still
  passes into geometry: stopping it would part it from the tracked hand and
  the arms from the grip.
  Directional and event haptics, 27 November 2026
  ([release record](../release-completion.md#vr-vibration-that-tells-you-where-and-what-happened-27-november-2026);
  recommendation 4 of the [Half-Life: Alyx study](../vr-half-life-alyx-study.md)):
  a hit pulses the hand on its side whole and the other a quarter, placed by
  the tracked head; a BSE shake segment pulses both hands by its own scale
  and distance attenuation, in multiplayer too; each sound a `reload*`
  animation plays on the view weapon ticks the off hand; a draw pulses the
  weapon hand; a fall past a level jump's landing speed jolts both. Each new
  pulse pairs with a sound or a visual and is headset-only, on new frames
  only (prediction-safe, no wire change); `vr_hapticEvents` scales them,
  console-only, as `vr_menuHaptics` is. `openxr_vr_haptics_smoke.py` checks
  every kind against the test runtime's pulse log in `airdefense1`, and the
  goob gun's draw and reload in The Awakening's first map. Acceptance on
  hardware: checklist 3.21 to 3.25.
  Second Steam Frame player-feedback pass, 8 December 2026
  ([release record](../release-completion.md#vr-player-feedback-fixes-steam-frame-0150-report-8-december-2026)):
  resolved flickering offset double cursors in retained and stock VR menus;
  persisted `previousWeapon` across SP level transitions and added dual-stick
  SP wheel selection; moved the gameplay Weapon Wheel to Weapon-Hand Grip (and
  Steam Frame Off-Hand Bumper) so Off-Hand Grip stays dedicated to Two-Handed
  Grip; added native `XR_VALVE_frame_controller_interaction`
  (`/interaction_profiles/valve/frame_controller_valve`) support; applied
  `vr_weaponPitch` and new `vr_weaponYaw` directly to the controller aim basis
  and menu pointer ray; raised `vr_hudWidth` default to `2.0` m (with one-time
  migration from legacy `1.2` m) and exposed all three sliders on the Virtual
  Reality tab in all 12 languages; added Blaster two-handed pistol-grip support
  (`vr_weaponPistolGrip`, cupping within 22 cm); and replaced misaligned 2D HUD
  `focusBrackets` with world-space stereo 3D `Interactive` brackets in
  `VRWristDisplay.cpp`. Verified on the simulated OpenXR runtime across all 5
  controller profiles (`frame`, `index`, `touch`, `vive`, `wmr`), full VR
  smokes, settings captures and a live `airdefense1` -> `airdefense2`
  transition; physical Steam Frame hardware acceptance remains under VR-02.
  Third Steam Frame player-feedback pass (`#275`), 11 December 2026
  ([release record](../release-completion.md#vr-full-body-arm-wrist-seam-and-forearm-alignment-275-11-december-2026)):
  resolved the full-body (`vr_body 2`) shoulder/elbow arm disconnect and
  right-arm flare caused by meeting the body's upper arm to the view model's
  full shoulder-length forearms (which omit `rt_shldr` and weight the right
  upper arm directly onto `rt_elbo`). The body's own full upper arm and
  armored forearm now solve directly to the view weapon's wrist (`VRBody_ArmElbow`,
  with bounded `1.35x` proportional reach extension and elbow-bend-plane
  alignment), fold only the body's wrist and fingers inside the glove while
  applying bounded pure-axial forearm pronation/supination (`VRBody_FoldHand`),
  and tuck the view weapon's own forearm/shoulder cuff cleanly inside the
  sleeve (`VRBody_FoldViewArm`). Verified on the simulated OpenXR runtime on
  Vulkan (`openxr_vr_smoke.py`, `openxr_vr_touch_smoke.py --quick`,
  `openxr_vr_hold_closeup.py` across Blaster, Machinegun, Shotgun and Nailgun
  right- and left-handed, `openq4-vr-math-core-test`, `openq4-vr-wrist-core-test`,
  and `openxr_vr_contract.check_body`); reporter retest on physical Steam Frame
  hardware (including the `airdefense2` darkness/flashlight symptom matching
  `#259`) remains under VR-02.
- [x] **VR-03 — P2, implementation: standing space and floor calibration.** Define
  LOCAL/STAGE/floor behavior, recentering, seated/standing transitions and safe
  fallback when a runtime lacks stage space. Validate crouch/body alignment and
  room-scale bounds without double-applying physical movement.
  Complete in `b8995be28`: `vr_playSpace` chooses STAGE, then LOCAL_FLOOR, then
  LOCAL (warning when standing play falls back); standing play measures height
  from the floor so a crouched or seated recenter keeps it, `vr_calibrateHeight`
  measures it again, and a change applies between frames. The choice is pure
  math with native tests, and `openxr_vr_playspace_smoke.py` passes on GL and
  Vulkan with the runtime offering every space combination. Physical alignment
  is checklist section 4.
- [ ] **VR-04 — P2, measured optimization: stereo frame cost.** Profile two-eye
  front-end work, shadows, particles, UI and loading on actual hardware. Share
  view-independent work while preserving eye-specific culling/pose/output and
  exactly-once effect servicing. Establish headset-specific CPU/GPU tail budgets.
  Simulated baseline, 6 November (`openxr_vr_stereo_cost.py`, airdefense1, two
  1440x1600 eyes against a 1920x1080 window, unpaced runtime): see the
  [measurement](../platform-recovery-review.md#stereo-frame-cost-vr-04). The
  budgets are the headset's frame interval: 11.1 ms at 90 Hz, 12.5 ms at 80 Hz,
  13.9 ms at 72 Hz, for both the CPU and the GPU p95. This shared desktop is too
  noisy to attribute a sharing change; headset tails (checklist 2.2) decide it.
  8 November, by deterministic work count instead of time
  ([stereo sharing](../platform-recovery-review.md#stereo-work-sharing-8-november-2026)):
  the second eye emits the world-GUI quads the first eye drew instead of
  running each GUI again (`r_vrStereoGuiShare`, default on; half the GUI
  redraws). Mirror, reflection, refraction and x-ray maps now render for each
  eye: they follow the viewer, and the second eye had been showing the first
  eye's capture. Remote cameras still render once per frame. At the Quality
  preset static shadow maps are already reused by both eyes (no fresh
  renders); each eye composes its own dynamic casters, one composition per eye
  in airdefense1, too small to justify sharing it across both backends yet.
  Found on the way and fixed 9 November, OpenGL only and older than this work
  ([fixes](../platform-recovery-review.md#opengl-portal-sky-and-mirror-fixes-9-november-2026)):
  a world GUI vanished wherever the portal sky sat behind it, most of all in
  the eye views, and a mirror render map drew streaks in every view.
- [x] **VR-05 — P3, decision and implementation: per-eye temporal features and
  further interaction.** TAA/dynamic resolution require independent eye histories,
  motion vectors, resets and scale control before enablement. Hand presence and
  physical-object interaction require separate gameplay/comfort designs. Quest
  distribution and device qualification also depend on AND-01 through AND-05.
  Decided 6 November: per-eye TAA only; dynamic resolution stays off in VR, and
  hand presence/physical interaction are not in scope. `r_temporalAA 1` resolves
  each eye from its own history: the eye is mixed into its view identity, and the
  game's history ping-pong, OpenGL's and Vulkan's backend history images,
  velocity/entity history and Vulkan motion vectors keep a slot per eye. Each VR
  target command carries its temporal state to the backend, and Vulkan pairs a
  portal sky with its own eye's main view. Automatic TAA stays off in VR.
  `openxr_vr_temporal_smoke.py` passes SP and MP on GL and Vulkan: every resolve
  keeps history, no per-view resets or fallbacks, parallax and convergence hold,
  and a head turn does not smear. Headset comfort is checklist section 7.
- [x] **VR-06 — P1, implementation and qualification: fault-safe XR ownership.**
  Reproduce the current `Check` → `DestroySession` → `ReleaseImages` teardown
  re-entry risk in `OpenXRSystem.cpp`: session loss can be reported before
  `frameOpen`/acquired flags are cleared. Make destruction idempotent and stop
  frame/input work immediately when its owning session is invalidated. Extend the
  existing test runtime with injected session/instance loss, partial acquisition,
  wait/release failures, malformed image counts/indices, failed swapchain
  creation/resize and tracking invalidation. Require bounded cleanup, no recursion
  or stale-handle calls, balanced image/frame ownership and a recoverable desktop
  path. Ordinary call-order tests and headset happy paths do not close this item.
  Complete for the active desktop OpenGL scope: deferred retirement, bounded
  image validation, idempotent teardown and input cancellation pass 19 native
  production-method cases on Windows/Linux and 28 simulated-runtime SP/MP
  gameplay cases. Original failures, exact package identities, visual captures
  and the 207-test native suite are bound in the
  [recovery evidence](../platform-recovery-review.md#opengl-xr-lifecycle-closure-18-october-2026).
  VR-01 carries these guarantees into other backends; VR-02 retains physical
  headset/controller qualification.
- [ ] **VR-07 — P3, implementation and qualification: stereoscopic 3D without a
  headset.** Present a stereo pair to the window for 3D televisions and
  monitors, side-by-side glasses, passive interlaced panels and anaglyph
  glasses, on both desktop renderers, with the HUD and menus readable in every
  layout. Implemented 24 November 2026
  ([player guide](../../user/stereoscopic-3d.md)): `r_stereo3D` opens each frame
  as a stereo frame of the VR target machinery with no swapchains; the game
  renders its scene chain once per eye (`idPlayerView::StereoView`, eyes from
  `Stereo_BuildEyeView`: parallel axes and frusta shifted to meet at
  `r_stereoConvergence`, as ioquake3's `r_zProj`), the 2D lands on the
  premultiplied screen layer, and the swap composites the three
  (`RB_DesktopStereo_Composite`, `post_stereo.frag`). A capture of the screen
  layer reads the left eye, so the menus' blurred backdrop keeps the scene.
  Checked by window-sized screenshots in airdefense1, q4dm1, the title and the
  paused menu on both renderers, and by the retained and classic Settings
  captures (`capture_retained_screens.py` scenarios `game-stereo` and
  `game-stereo-stock`). Open: qualification on physical stereo displays, a
  crosshair at the target's depth, and the Apple GL 2.1 and GLES renderers,
  which keep a flat frame and say why.

- [ ] **VR-08 — P2, implementation and qualification: headset detection and
  automatic VR.** Find a headset without surprising a desktop player, and let
  VR start by itself or be offered when one is present. Stage one reads which
  OpenXR runtime the loader would load (`XR_RUNTIME_JSON`; Windows
  `HKLM\SOFTWARE\Khronos\OpenXR\1\ActiveRuntime` and `AvailableRuntimes`;
  Linux `active_runtime[.<arch>].json` under `$XDG_CONFIG_HOME`,
  `$XDG_CONFIG_DIRS` and `/etc`; the Quest flavor is always a headset) and never
  creates an instance, since `xrCreateInstance` can start SteamVR. Stage two
  asks that runtime for a headset only when the player allowed it: VR Mode On
  or Automatic, or `vr_detect`. Acceptance: VR Mode is Off / On / Automatic with
  archived values and `+set vr_enable 1` unchanged; Automatic decides before
  the renderer is chosen, so the automatic choice keeps VR on OpenGL, and a
  headset taken later on Vulkan restarts the renderer once; a headset that
  appears mid-session is offered without taking over play; the title asks
  once, and remembers the answer, when a runtime is installed and VR Mode was
  never chosen; every outcome is logged for support; and the test runtime
  proves no runtime, a runtime with no headset, a headset at launch, one
  connected later and the once-only question
  (`openxr_vr_detection_smoke.py`), stage one loading no runtime at all.
  Implemented 27 November 2026 (`src/sys/openxr/OpenXRRuntimeProbe.cpp`,
  `idVRSystemOpenXR::BootDecide`/`StartIfRequested`, `src/framework/Session_vr.cpp`;
  [player guide](../../user/vr.md#vr-mode-and-headset-detection)). Open: every
  real runtime's registration and its answers with the headset off, asleep or
  unplugged, on a PC with that runtime installed (checklist section 8).
- [ ] **VR-09 — P2, implementation and qualification: the VR interface.** A
  retained-interface variant for play in a headset that keeps every function
  players expect. Acceptance: menus readable at headset distance with large
  laser-pointer targets and nothing that needs hover; the Virtual Reality
  settings first, with comfort and handedness a step away; desktop-only rows
  hidden or explained; recentre and seated/standing from the pause menu; text
  entry through the PAD-05 on-screen keyboard by pointer; a short comfort
  setup at the first VR entry that players can reopen; controller prompts
  throughout; the desktop mirror considered; The Awakening's (`q4xbase`)
  screens and weapons covered. Implemented 27 November 2026 on the shared interface
  variant (`view.variant` is `vr`; [contract](../ui/interface-variants.md)): VR
  SETUP, Virtual Reality first, desktop-only rows hidden, the pause's VR SETUP
  link on the Marine, Strogg and Awakening pauses, menu text at least 1.25x
  (`ui_retainedVRTextScale`), the game's on-screen keyboard whenever VR has the
  controllers (the desktop's own would open where no one looks), and a desktop
  mirror that shows the menu screen while a menu is up. The pointer counts as
  a controller for prompts (26 November), and the shared variant's touch reach
  (a press beside a small control reaches it) applies to it once merged.
  Second round, 27 November 2026, on the user's direction (keep VR players in
  the 3D world, with a minimal menu from the left hand, an intuitive pointer
  and widgets that clearly change under it; Half-Life: Alyx as inspiration,
  ideas only). Menus during play grow out of the off hand on a panel that
  stands above it facing the head, follows the hand past a small tremor dead
  zone and lets the world show round it (`vr_menuAnchor`, `vr_menuWidth`,
  `src/framework/VRPanelCore.h` with native tests); the session draws the
  world behind every in-game menu in VR. The pause is a bare column of big
  buttons, with no plate, title or ornament (the user: almost all of it
  functional), that grow by 6% and fill with the hot colour under the
  pointer or focus (`retained_vr.hand_menu`, the Marine, Strogg and
  Awakening pauses). The
  pointing hand draws a light beam to the panel in each eye
  (`vrFrameState_t::menuPointer`, game API 66) and ticks on each new control
  (`RetainedUI_HoverGeneration`, `vr_menuHaptics`). The HUD stands down
  while a menu is up (`vrFrameState_t::menuUp`): it shares the screen image
  the panel shows, and would show through round the buttons. Health, armor and
  ammunition rode on the off-hand wrist, the rest of the HUD before the eyes
  (`vr_hudMode`, two quad layers from the one HUD image), until the third
  round below replaced it. The controllers'
  default binds were checked and need nothing: they press the gamepad's `JOY`
  keys (`idVRSystemOpenXR::SyncInput`), which default.cfg binds; holding
  scores or objectives has no button in play, and objectives are on the
  pause card. Checked on the test runtime by composited eye views
  (`openxr_vr_menu_smoke.py` now points at the hand panel; `--menu-anchor 0`
  keeps the front screen covered). Third round, 27 November 2026, on the
  user's direction (wrist ammunition on the armed hand and health and armor
  on the other, in clear text and icons; then no HUD at all, kept as a
  choice). With Status Display on the wrists (`vr_hudMode 1`, the default)
  each eye draws two small displays over its 3D pass, standing off the
  wrists and turned to the head with no roll
  (`src/game/VRWristDisplay.cpp`): the weapon hand's the weapon's icon, the
  magazine in large figures over the reserve (one count without a magazine
  or in multiplayer, the infinity sign for the blaster and gauntlet), a fill
  and RELOAD or NO AMMO, and the weapon's name after a change; the off
  hand's health and armor with the stock icons and fills, a red pulse below
  a quarter of health, and rows for air, a boss, powerups, a carried flag
  and the latest pickups and objective notices. Text comes from the UI's
  localized shaper (`BuildHudText`), icons from stock HUD materials. They
  dim on the foregrip and fade near the face; left-handed play swaps them;
  the Strogg HUD's colours follow `hud_strogg`. The stock HUD keeps its
  state but is not drawn, and the objective notices go to the wrist unless
  the objectives are open or failed; the engine's band crop and wrist quad
  are gone. What stays in front was the user's call: captions, damage arcs
  round the line of sight (drawn in the eyes), the weapon wheel, vehicle
  and turret HUDs, and the multiplayer score, timer and chat overlay; the
  seven guns with their own ammunition displays repeat their count on the
  wrist. Status Display (On Wrists or HUD) is on the Virtual Reality tab
  and in VR SETUP, in all 12 languages. Decisions in `VRWristCore.h` with
  native tests; captures from `openxr_vr_wrist_smoke.py` (Quake 4 right- and
  left-handed, after the Stroggification, The Awakening, multiplayer).
  Fourth round, 27 November 2026, from the
  Half-Life: Alyx study (`vr-half-life-alyx-study.md`, recommendation 8):
  screens answer a fingertip as well as the laser. In single player a free
  fingertip (the off hand's, or the weapon hand's with no weapon in it)
  within 6 cm of a world screen takes its focus, the focus trace running
  along the screen's normal through the fingertip so the cursor sits under
  it, and clicks once on contact (`src/framework/VRTouchCore.h`: armed only
  from 2 cm out, pressed within 5 mm, released 2 cm back or 8 cm through, a
  120 ms repeat guard; native tests). The fingertip is the drawn support
  hand's (`lft_ndx_2`/`lft_ndx_3`, `rvWeapon::GetVRFingertip`) with
  `vr_body 2`, otherwise 8 cm ahead of the controller. The weapon hand's
  fingertip presses the hand panel (`idVRSystemOpenXR::TouchPanel`, a key
  slot of its own). World screens tick the pointing or touching hand per new
  control and firmly per click (`idUserInterface::HoverControl`, appended
  after the existing slots; `vr_menuHaptics`). Multiplayer keeps its
  view-based world-GUI focus: no wire change. `openxr_vr_touch_smoke.py`
  drives the scripted hands from the game's log and checks rest-without-click,
  one-poke-one-click, the action run, the ticks, `vr_body` 0/1/2, left-handed,
  no weapon, the panel both ways round and Prison's lift call (`q4xbase`;
  the freeze gun's unmeasured hold leaves its touches to the controller point).
  Open: judging text size, hit sizes, the mirror, the keyboard, comfort,
  the hand panel's place, the wrist displays' legibility and placement and
  the fingertip's contact feel in a headset (checklist 3.26, 6.6 to 6.8 and
  section 8, 8.13-8.19).
