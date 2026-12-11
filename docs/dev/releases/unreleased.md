# openQ4 development change record

**Everything recorded here up to 11 November 2026 shipped in
[0.14.1](v0.14.1.md), and everything up to 21 November 2026 in
[0.15.0](v0.15.0.md)**, whose notes are the player-facing summaries of this
material. This file is kept as the detailed record and collects later
development changes for the next release's curation, with no version or
release date promised. See [release status](../../user/release-status.md) and
the [development roadmap](../roadmap.md) for current scope.

## Highlights

- **Complete mobile and touch menu overhaul (`AND-04`).** Every retained menu
  screen now has a dedicated physical-dp touch layout in Quake 4's Marine,
  Strogg and *The Awakening* styles — from Title, Mods, Updates and Pause
  Objectives through Load/Save, Chapters, Arena Campaign, Demos, Credits,
  on-screen keyboard, Multiplayer with 3D Player Setup, Join Game, Create
  Server and all in-match multiplayer menus (Welcome, Escape, Buy and Match
  Summary) — adapting cleanly from 360 dp portrait phones to landscape phones
  and tablets without clipping or horizontal overflow. Touch interaction adds
  finger drag and fling scrolling inside dropdown choice lists, vertical-scroll
  vs. slider disambiguation, 500 ms long-press tooltip pinning and family-aware
  prefetching; Display hides desktop-only window and resolution rows on phones
  and tablets, Controls leads with **Touch / On-Screen Controls** and hides
  keyboard/mouse-only rows and binding tabs until a keyboard, mouse or
  controller connects, and loading screens prompt **Tap to continue** in all 12
  languages.

- **VR usability, Steam Frame controllers, Blaster two-handed grip and 3D interact brackets.**
  Based on Steam Frame playtest feedback: adds native `XR_VALVE_frame_controller_interaction`
  support (full right A/B/X/Y + Menu, left four-way D-pad + View, and bumpers
  instead of collapsed Touch fallback); moves the weapon wheel to the
  weapon-hand grip (with off-hand grip dedicated to two-handed rifle foregrip
  and new **two-handed Blaster pistol grip**); preserves `previousWeapon` across
  campaign level loads and accepts either thumbstick on the single-player weapon
  wheel; fixes the flickering double-cursor in VR menus (suppresses OS desktop
  mouse sync/motion and hides the flat stock arrow cursor on menu GUIs while VR
  owns the pointer); exposes **Weapon Aim Pitch** (`vr_weaponPitch`, now tilting
  shots, laser sight, world-GUI rays and the weapon together), **Weapon Aim
  Yaw** (`vr_weaponYaw`), and **VR HUD Size** (`vr_hudWidth`, enlarged from
  `1.2` m to `2.0` m with one-time migration) on the Virtual Reality settings
  tab in all 12 languages; replaces the misaligned flat 2D HUD terminal
  brackets with per-eye **3D world-space "INTERACT" brackets** projected onto
  the focused terminal itself; magnetically docks the health/armor wrist
  display cleanly above the weapon/ammo block with smooth spring clip/unclip
  motion whenever the hands come close together (such as the Blaster's
  two-handed pistol grip); fixes the full-body (`vr_body 2`) VR arm seam so
  both arms run continuously from your shoulders through elbows and armored
  forearms into the gloved hands without detached/flared sleeves (`#275`); and
  adds analytic sub-pixel edge antialiasing across VR wrist displays, world
  brackets, hit arcs, pointers, and laser beams under a unified `ui_antialias`
  control (on by default).

- **Co-op Horde Mode (`MP-26`).** Quake 4's Strogg army enters multiplayer in a
  12-wave or endless co-operative survival mode (solo with bots or co-op with
  friends), featuring flanking swarm AI (`g_hordeSwarmCoord`), jump-pad and
  teleporter pathing, auto-built arena AAS navigation, an octagonal heading-up
  **Tactical Radar** (`hud_hordeRadar`), Quad-shelled **Champions**, 6 opt-in
  **Wildcard Waves**, kill-streak **Momentum** & magnetic drops, **Gauntlet**
  armour shards, earned **Squad Rallies**, 4 Strogg bosses (Gladiator, Heavy
  Hover Tank, Network Guardian, Makron), and **Horde over The Awakening**
  (`si_hordeAwakening 1`) adding the expansion's Strogg plus **Valkaryne** and
  **Pain Lord** bosses. See the [Horde guide](../../user/horde.md).

- **Experimental Vulkan hardware ray tracing (`Hybrid` and `Path Traced`).**
  Opt-in **Ray Tracing** (`r_rayTracing`: Off, Hybrid, Path Traced) under
  **Settings → Display → Experimental** adds hardware ray-queried shadows, RTAO
  and specular reflections (**Hybrid**) or a clean-room GPLv3 multi-bounce GPU
  path tracer with ReSTIR-DI light sampling, SVGF denoising, glass/water
  refraction and automatic Rule 6 lighting calibration (**Path Traced**) using
  stock Quake 4 assets only. Off by default with clean automatic fallback on
  non-RT GPUs and OpenGL; qualified on Windows x64 NVIDIA RTX while welcoming
  AMD RDNA 2+, Intel Arc and Linux x64 reports.

- **Experimental Character Mesh Detail (`REN-14`).** Opt-in
  **Character Mesh Detail** (`r_md5Subdivision`: Off, Medium [4×], High [16×])
  under **Settings → Display → Experimental** refines MD5 character silhouettes
  with seam-safe welded normals and crease preservation without replacement
  assets or any effect on gameplay, saves or hit detection.

- **Major heavy-combat and Awakening M01 performance gains (`FPS-08`).** Four
  CPU and GPU optimization rounds eliminate redundant depth/color copy passes,
  gather 4×4 point-shadow blocks, add hardware depth bounds for light
  interactions, default Vulkan SSAO to deferred normal reconstruction
  (`r_vkSSAODeferredNormal 1`), streamline SSE2 skinning/decal culling and
  clip-sector queries, and remove per-frame OpenGL driver stalls — lifting
  `airdefense1` heavy combat by +29% to +52% on the Vulkan presets and by up
  to +28% on OpenGL (measured against the 4 December tree, not 0.15.0), and
  bringing *The Awakening*'s `m01` outdoor battle from 57.5 to 91–103 fps on
  OpenGL and from 84.8 to 99–102 fps on Vulkan, with frozen-frame pixel parity.

- **Ten newly voiced Awakening characters, animated weapon crosshairs and sticky
  Goob Gun globs.** Ten principal *The Awakening* roles (Valkaryne, Darnell,
  Strauss, Tak, Markswell, Mitchell, Navajas, Dekard, Meakim and Lt. Rose) now
  ship with newly designed English voices, retimed lip-sync and retail-matched
  radio filtering in new `pak3.pk4` and `zpak_english_awakening.pk4` packs,
  alongside bespoke animated crosshairs for the Freeze Gun, Napalm Launcher,
  Core Cannon, Gauntlet and every vehicle (including Walker canopy-glass
  projection), burning Goob Gun globs that stick to enemies, the Bio-Processing
  wave-2 crash fix (`#266`), and Valkaryne's on-foot boss fight and blast wave.

- **Multiplayer Preferences, Score Plums, match polish, acrobatic bots and clean
  memory teardown.** Multiplayer client options move to a dedicated 4-tab
  **Multiplayer → Preferences** menu with independent **Announcer Volume**
  (`s_announcerVolume`) and **MP Ambient Volume** (`s_mpAmbientVolume`) sliders
  and a focused 3D **Player Setup**; matches gain Quake Live-style countdowns
  and `FIGHT!`, persistent timeout banners, `Next Game` early review ready-up,
  Quake III-style floating **Score Plums** (`hud_scorePlums`), graphical
  ready-up chips, antialiased powerup rings, and Start Server Auto-Join by
  default; bots now strafe-jump, crouch-slide, swim and Classic double-jump
  with refined character profiles and SP-faithful chat banks, and (5 December)
  lead their rockets, sidestep grenade and napalm clouds, play the CTF, DeadZone,
  Freeze Tag, Quad Hog and Horde objectives better and pick weapons and pickups
  by personality, at lower CPU cost; multiplayer advances
  to **network protocol 2.43** for clean 0.16.0 peer isolation while preserving
  `2.42`, `2.41` and retail `2.85` demo playback; and disconnecting
  or changing maps cleanly unloads level assets from memory alongside four
  multi-subsystem hardening rounds and native two-layer vertex-color PBR
  blending.

- **A new multiplayer announcer that calls the whole match.** openQ4 has its
  own announcer, a deep, commanding voice that says everything Quake 4's did
  and much that it left silent: the round number, match point and the final
  round, round wins and losses, overtime, forfeits, timeouts and pauses, who
  controls the DeadZone, One Flag CTF's flag, Freeze Tag freezes and thaws,
  the Quad Hog, the last thirty and ten seconds, countdown lead-ins, 8
  randomized Horde wave-start lines, every Horde wildcard/boss/rally callout,
  First Frag, the 10-frag Rampage medal, and every power-up. A tied team match
  is now called a draw instead of telling one side it won, and spectators hear
  which team scored or won. Prefer the original voice? Pick **Quake 4** under
  **Announcer** on **Multiplayer → Preferences → Audio**.

- **A modern console you can use with a controller.** The console now drops
  down as a clean, translucent panel in the style of the new menus, with sharp
  scalable text in colour, a proper scrollbar, a completion list that shows
  each setting's value and a count of new lines while you scroll back. Bind
  `toggleConsole` to a controller button and it opens without a keyboard; an
  on-screen keyboard appears under it with keys to complete, recall earlier
  commands and scroll, and touch screens and VR headsets can use it as well.
  `con_retained 0` brings back the classic console. See
  [the console with a controller](../../user/input-settings.md#the-console-with-a-controller-touch-or-a-headset).

- **New effects one click away.** A new **Experimental** tab in Settings >
  Display turns on openQ4's newest rendering effects without the console:
  volumetric lighting whose beams stop at shadows, screen-space reflections
  and bounced light, dynamic resolution that keeps the frame rate up when
  your graphics card is busy, and GPU skinning. They are off by default, take
  effect as soon as you tick them, and the presets leave them alone. See
  [Experimental features](../../user/display-settings.md#experimental-features).

- **HDR on Vulkan, as a preview.** With an HDR display and HDR turned on in
  your operating system, **HDR Output** in Settings > Display > Screen shows
  the game in HDR: menus and the HUD keep their normal brightness while
  bright lights, fire and sky in the 3D scene get brighter (with **HDR
  Tonemap** on). Set your display's peak brightness and the brightness of
  white with the two rows beside it and the built-in calibration pattern.
  It is off by default and has been checked by measurement, not yet on a
  physical HDR display. Screenshots and videos are unchanged. See
  [Display settings](../../user/display-settings.md#hdr-displays).

- **A scoreline worth watching.** The Competitive HUD layout now puts the
  score across the top in Duel, Tourney and team games: big scores either side
  of the clock, and each side's players beside them by their initials, with
  ammunition, health and armour bars, and a skull while they are down.
  Spectators see both sides at a glance without the old side lists, the item
  timers show each powerup and armour with where it lies and how close it is
  to returning, and kill feed lines slide in with a quick glint.

- **The weapon wheel focuses like a camera.** While the wheel is open, your
  weapon stays raised and it and everything close by stay sharp while the
  distance falls softly out of focus, instead of the whole screen blurring,
  and the crosshair gets out of the way. **Depth of Field** in Settings >
  Display > Effects turns it on or off (on from the Enhanced preset up), and
  map scripts can now use it to pull focus in cutscenes. For screenshots and videos there is a full depth-of-field camera
  too, with autofocus, aperture, bokeh shape and more, kept to the console as
  a cheat. See [Depth of Field for Screenshots and Video](../../user/depth-of-field.md).

- **Native resolution, always.** The game starts at your display's native
  resolution with the 3D scene at full size, and no graphics preset or
  Auto-Detect ever changes your resolution or resolution scale again. The
  lower presets save their performance with lighter effects, shadows and
  textures instead of a blurrier picture; **Resolution Scale** stays yours to
  lower if you want more speed.

- **Record video of your games.** Bind **Record Video** in Settings >
  Controls > Other (or type `recordVideo` in the console) and openQ4 saves an
  MP4 of what you see and hear, ready to upload. In single-player the video
  stays perfectly smooth even if your computer struggles to keep up; format
  (MP4, MKV, WebM, MOV, AVI, GIF), quality, frame rate, resolution, sound and
  timing are under Video Capture in Settings > Game Options. See
  [Record Video](../../user/video-capture.md).

- **Film your matches like a cinematographer.** Camera rigs (`camRigPlay`)
  play a scripted camera while you watch a multi-view demo or play single
  player: crane shots, orbits round a player, a pull-out from a player's
  eyes to over their shoulder, telephoto tracking and monster close-ups, with
  depth of field that follows the subject and cameras that keep clear of
  walls. Video of a multi-view demo now records one demo step per frame, so
  every move is smooth. See [Camera Rigs](../../user/camera-rig.md).

- **VR finds your headset, and the menus fit the headset.** VR Mode now
  has Off, On and **Automatic**: Automatic starts in VR when your headset
  answers at launch and otherwise plays on the desktop, offering a headset you
  switch on later rather than taking over. If a VR runtime is installed and
  you never chose, the title asks once. In the headset, **VR SETUP** (seated
  or standing, your height, recentre, turning, weapon hand, comfort vignette)
  opens the first time and stays on the pause menu, Settings opens on Virtual
  Reality, desktop-only settings step aside, menu text is larger, and typing
  uses the in-game keyboard. Off never touches your VR software. During play
  the menu grows out of your off hand on a panel, with the level still around
  you: a light beam points from your other hand, buttons grow and light up
  under it and your hand ticks as you move between them. The controllers now
  tell you which side a hit came from and buzz with nearby blasts, each
  reload step, a drawn weapon and a hard landing, always alongside a sound or
  a sight (`vr_hapticEvents` turns those down without touching shots and
  hits). See the [VR guide](../../user/vr.md#vr-mode-and-headset-detection).
- **No HUD in your way in VR.** Health and armor show on your off-hand wrist
  and ammunition on your weapon hand's, in clear figures beside the HUD's own
  icons, turned towards you like a watch: the magazine and what you carry,
  the infinity sign for the blaster, amber when low, red with RELOAD when
  empty, and a red pulse when your health runs low. Only captions, hit
  arrows, the weapon wheel, vehicle HUDs and multiplayer's scores and chat
  stay in front of your eyes. **Status Display** on the Virtual Reality tab
  and in VR SETUP brings the classic HUD back. See the
  [VR guide](../../user/vr.md#health-and-ammunition-on-your-wrists).
- **Play in 3D without a headset.** Turn on **Stereoscopic 3D** in Settings >
  Game Options > Virtual Reality and the game draws a view for each eye: side
  by side or top and bottom for 3D televisions and monitors, full-resolution
  side by side for video glasses, interlaced for passive 3D displays, or a
  red/cyan anaglyph for paper glasses. The HUD and menus stay readable at the
  screen's depth, and Stereo Depth and Convergence tune how far the world
  stands out. See [Stereoscopic 3D](../../user/stereoscopic-3d.md).

- **Sharper textures at lower resolution scales, and on Vulkan with NVIDIA
  cards.** When the game draws the 3D scene below your screen's resolution
  and upscales it, the world's textures now keep more of their detail: 16-18%
  more at 50% scale. On NVIDIA graphics cards the Vulkan renderer used to
  draw angled textures a little softer than OpenGL did; it now matches.
  `image_lodbias` is a new sharpness setting of your own, off by default.

- **Controllers, reworked.** Every connected controller is ready, and the one
  you pick up takes over. Stick aim is set in degrees per second with a dead
  zone for each stick, an optional turn boost and three response presets;
  gyro aim has its own settings and a calibrate button; and optional aim
  assist for sticks is off unless you turn it on (servers decide in
  multiplayer). Votes, Ready, chat, buying and quick save have buttons, with
  Bumper Jumper and one-handed layouts to choose from. Triggers, a
  DualSense's trigger resistance and the controller's light join in where the
  controller has them. A **Test Controller** panel shows what the game sees
  from your sticks, triggers, buttons and gyro, and selecting a text field
  with a controller brings up an on-screen keyboard with every letter the
  game's languages use. Your current dead zone and sensitivity carry over, so
  nothing changes until you change it. See
  [Input Settings](../../user/input-settings.md#controllers). No physical
  controller has been through the [hardware checklist](../controller-qualification.md)
  yet, and the new menu text is machine-translated outside English.

- **Startup and loading screens that never stutter.** Both screens now
  animate at your display's refresh rate, in even steps, for the whole time the
  game starts or a level loads, instead of about 25 frames a second on average
  with pauses of up to three seconds. The game's scripts compile in about half
  the time and fonts are drawn on every processor core, so the extra frames
  cost nothing: startup and loads take as long as before. The level now fades
  in the moment its loading screen ends, without the old pause, and starting
  straight into a level no longer shows a black screen between the startup
  screen and the loading screen.

- **The Awakening pauses in its own frozen style.** While you play the
  expansion's campaign with the new interface, the pause menu, its Save,
  Load and Restart Level pages and the settings pages it opens wear The
  Awakening's look: black, horned frames
  after the Valkaryne, rimed in glacial light, with frost creeping over them
  and snow drifting behind the menu. The frames close in as the menu opens and
  glide smoothly to each page and back, and the control you are on glows in a
  reactor-orange lens. Quake 4's campaign keeps the Marine menus, and a
  stroggified player keeps the Strogg pause.

- **Buy your gear by Quake 4's or The Awakening's rules.** A server's
  **Buying** option (Create Server, the vote and the admin page) now chooses
  between the retail buy menu and the expansion's, completed on the stock
  game: its prices and rewards, the Dark Matter Gun, FC Armor Regen and weapon
  mods such as bouncing hyperblaster bolts and burst-fire homing rockets. The
  new interface's buy menu is a card like the other multiplayer menus, with
  tabs, icons, prices and a reason for anything you cannot buy yet. Mods stay
  on your weapon after you die, and Capture the Flag servers with buying on
  start their matches again. See [Buying in multiplayer](../../user/buying.md).

- **Run a match the way CPMA, Muff Mode and Q4MAX players expect.** Lock your
  team with `lock` where the server allows it, `forfeit` a Duel you are not
  winning, take timeouts in Duel, and list everyone with `players`. Server
  admins can now run a casual match from their own console while they play:
  pause it, end it, ready everyone, move or shuffle players, lock a team,
  change the map and settle a vote. See
  [Match commands](../../user/multiplayer.md#match-commands).

- **Host every server setting from Create Server.** The page now offers what
  only the console could set: Casual or Competitive matches, the share of
  players who must be ready to start (a majority by default), the countdown,
  round and timeout lengths, team locks, vote rules, the tick rate, a message
  of the day and the admin and referee passwords. Each tab is in titled
  sections, and every setting explains itself when you rest on it. See
  [Hosting from the game](../../user/server-setup.md#hosting-from-the-game).

- **Build levels in the experimental editor.** `editorExperimental` now edits
  brushes and patches as well as entities: move, turn and scale them in new
  top, front and side views or in 3D, on a grid and with texture lock, draw new
  brushes, group, layer and duplicate them, save and insert prefabs, and rename
  entities without breaking their links. Panels dock where you want them, each
  map remembers its cameras, and the inspector knows each property's type.
  **Build** compiles the saved map in the background, links every compiler
  warning to the brush or entity it names, and replaces your playable files
  only when the whole compile succeeds; **Play** opens the result in its own
  window with a private profile. See the
  [level editor guide](../../user/level-editor.md).

- **Vehicle, fly, shot and item clips work as Quake 4 intended.** openQ4 read
  the names in Quake 4's collision files literally, but Quake 4 wrote several of
  them one slot off. The Convoy and Walker levels' vehicle clips, and the shot
  clips in campaign maps and in multiplayer maps such as `q4dm4`, `q4dm6`,
  `q4ctf5` and `q4ctf7`, now block what they were built to block.

- **Recompiled maps keep their AI tactics.** `dmap` and `runAAS` now place the
  cover, lean and corner positions Quake 4's enemies use to take cover and
  fire around walls, matching 98.8% of the positions in the shipped maps.
  `runAASTactical` adds them to an existing map's navigation. Compiling a map
  with heavily subdivided curves is also far faster.

- **Find the moments that matter in multi-view demos.** Recordings now mark
  kills, flag captures, score and round changes, timeouts and powerups, and
  server operators can add notes with `mvdMark`. Jump between them with the
  new **Prev Marker** and **Next Marker** buttons or `demoMarker`, let
  **Auto-Track** follow the killer or the action, and rewind long matches
  quickly: a keyframe every ten seconds means a seek replays at most ten
  seconds instead of the whole match. Players who join mid-recording keep their
  names. See the [demos guide](../../user/multiview-demos.md).

- **Choose your renderer and GPU in System settings.** The retained menu groups
  backend and device selection with quality presets and Auto-Detect, shows the
  active renderer, and offers a checked restart after applying a change. Choosing
  a GPU selects Vulkan automatically. Fresh desktop configurations prefer a
  compatible high-performance GPU through Vulkan, with OpenGL fallback; existing
  saved backend choices are preserved, Android keeps OpenGL ES, and Automatic
  keeps OpenGL for PC OpenXR. GPU choices
  survive changes in driver enumeration order. Replace engine and renderer
  modules together. Vulkan remains experimental on Linux and macOS.

- **More useful graphics presets and hardware detection.** Enhanced fills the
  gap between Balanced and Quality with lighter modern shadows and effects.
  Auto-Detect uses the active GPU, distinguishes shared memory, and accounts for
  resolution and CPU capacity. Unknown hardware gets a conservative starting
  point. High-end cards start on Quality (12 GB) or Ultra (16 GB) at up to
  1440p and one preset lower at 4K; Maximum remains a manual choice. Reapply a
  preset to adopt the revised values, and replace engine and renderer modules
  together.
  A new **Low** preset suits PCs at the minimum requirements: the original
  shadows at 60 FPS with a reduced scene size. **Minimum** and **Low Power**
  now draw no shadows, for software renderers, small boards, low-memory phones
  and battery saving.
  Fresh installations now use that same detector after the GPU initializes;
  existing saved settings and launch overrides are preserved. Android gets a
  conservative mobile limit, and platform hints no longer override a smaller
  verified memory budget. Phones, Steam Deck and Raspberry Pi keep their
  preset's frame cap on a faster display, and 16:10 laptop panels are treated
  like their 16:9 siblings.
  Capable Macs using Apple's compatibility renderer are no longer forced to
  Minimum because modern post effects are unavailable. An unset legacy quality
  marker no longer resets saved graphics settings at startup.
  On high-resolution displays, Auto-Detect picks a lighter preset rather than
  lowering the resolution, and leaves unsupported post AA off. Stock quality controls now use the same presets and preserve your
  display mode and VSync preference.

- **Less wasted Vulkan rendering work.** High-resolution shadow maps avoid clearing
  unused atlas space and repeating shared opaque caster draws. PCSS shadows
  also avoid copying large shared depth blocks, and post-processing avoids
  unnecessary image transitions and copies while preserving graphics quality.
  Shadow passes also avoid clearing and storing unused stencil data.
- Vulkan also clears stale rendering state during video restart, preventing a
  crash when diagnostic rendering runs before the next normal view.

- **Shorter checkpoint pauses.** Game-state buffering, reuse of unchanged script checksums
  and dictionary data prepared between saves,
  deferred thumbnails and background storage, including thumbnail persistence,
  reduce the saving interruption while preserving existing
  save files and recovery checks. Loading or quitting waits for a pending save
  to finish, and the saved message appears only after it commits. A short pause
  can still occur while game state is captured. Developer launches also avoid
  unnecessary logging during recovery checks. Replace the engine, renderer
  and game modules together.

- **Ultra now selects maximum graphics quality.** It requests the highest
  supported MSAA, SMAA Ultra, maximum shadow resolution and filtering, and
  higher-quality ambient occlusion and motion blur, with bloom and tone mapping
  enabled. Quality provides an intermediate step. Reapply your preset to adopt
  the new values; native resolution and DDS replacement packs remain supported.
  Four stabilized cascades use an expanded shadow atlas to retain maximum
  resolution without dropping a required shadow pass. Motion blur also works
  in areas with portal skies, which previously cleared its camera history.

- **Motion blur that works with temporal AA and looks the same at any frame
  rate.** Motion blur used to switch itself off silently whenever temporal AA
  was active, including automatic upscaling and dynamic resolution; it now
  blurs on both renderers. Your weapon no longer smears when you turn, and
  characters blur with their animation as well as their movement. The blur
  length now follows how fast things move, so 144 Hz and uncapped play look
  like 60 Hz play; `r_motionBlurShutterMsec 0` restores the old frame-rate-
  dependent length. Cinematic cuts start a fresh blur, and screenshots keep
  it. Replace the engine, renderer modules and `pak0.pk4` together. See
  [display settings](../../user/display-settings.md#motion-blur).

- **Find multiplayer objectives at a glance.** Flag bases, Arena CTF assault
  points and DeadZone zones now have compact HUD symbols with distance and
  directions when they are outside your view. The icons show flag availability,
  zone control and artifact requirements without additional text. Markers dim
  near your crosshair and stay clear of scoreboards. Use
  `seta hud_objectiveMarkers 0` to turn them off. Update the engine and game
  modules together. In VR, markers follow your head on the stereo HUD and
  respect its size and position. VR remains experimental; real-headset
  readability and comfort have not yet been qualified.

- **Faster gameplay HUD.** The ECG uses its original installed artwork with
  the same scrolling and health colours, reducing the new HUD's rendering
  cost. Radio and voice-chat displays use the original bitmap waveform and
  animation, and stop under Reduced Motion. Cached artwork, fewer mask passes
  and less repeated state/layout work further reduce HUD overhead. Crosshairs
  reuse unchanged drawing, and fading text reuses its drawing without changing
  glyph overlap or colour. HUD fades also avoid repeated styling and unnecessary
  layout updates. If a new
  HUD frame cannot render, the stock HUD takes over immediately.

- **Familiar status readouts.** Ammo, health and armor in the new HUD regain
  the legacy TTF positioning, spacing and scale. The centered gauges also
  match the original background tones, saturation, soft shading and armor
  dividers. Ammo panels use the original
  side-on weapon images. Legacy HUD scripts continue running while the new
  HUD supplies the layout and drawing.

- **A clearer opening dropship scene in The Awakening.** A wider rescue shot
  shows the reach and fall, the squad reacts to incoming fire, and Tak works
  on the jammed harnesses while the others evacuate. The escape camera waits
  for the aisle to clear. Engine trouble, exposed wind, cutting sounds and a
  clearer lighting change support the action. Restart m01 after updating;
  saves made with an earlier revision of this scene script may need a fresh
  map start. The campaign remains unfinished alpha content.

- **The Remastered HUD.** The gameplay HUD now follows your screen: the status
  bar centers on the bottom edge, the radio keeps to the top-right corner, and
  multiplayer shows a compact kill feed, standing, timer and chat. Vehicles get
  a centered status bar with an Exit prompt naming your jump key, the
  air-defence cannon keeps its amber lens and adds the radio display, The
  Awakening's dropship guns show the ship's status panel, its MCC cannon the
  MCC's hull and its speeder bike the race clock with a boost prompt, the
  flatbed and tram show their own gauges, objectives list every task with the completed
  ones below and each notice closes on its own, and the scoreboard is a card
  like the new multiplayer menus, with your place, ping bars and a Tourney
  bracket. The end-of-match summary is the same card: the result, the
  standings with everyone's best weapons, the chat with a message field you
  can type into, and its Statistics and Scoreboard tabs. After a multiplayer death, a Respawn
  prompt names your attack key once you can return. With a controller, every
  HUD prompt shows its button the way your controller labels it: A or ✕, LB or
  L1, the d-pad's arm. With Reduced Motion on, HUD warnings hold steady instead
  of pulsing. Spectators see name tags
  over the players in view of the free camera and step back through the
  players they follow with the weapon-cycle keys. The new **HUD** section of
  Settings > Game Options switches between Remastered, a Minimal HUD of health,
  armor, ammunition and the crosshair, a Competitive multiplayer HUD and the
  original Classic positions, and sets the HUD's size, width, safe area and
  opacity, and whether damage direction, pickup messages and the weapon strip
  appear; Toggle Objectives opens and closes the objectives with one press
  instead of holding the scores button. Reduced Flashing, in every layout, keeps
  the damage indicator and the vehicle hit glow at 40% at most and softens the
  white flash of teleporters and spawns. Competitive puts both sides' scores, the timer,
  the flags and your connection quality in one bar at the top, lists your
  team's health, armor and weapons at the left edge (both teams while you
  spectate) and enlarges the status bar. Typing a chat message now opens a
  matching entry field under the recent messages, with the channel, a cursor
  that keeps your text in view, the characters you have left near the limit
  and the Send, Channel and Cancel keys.

- **The new UI reaches the rest of the gameplay HUD.** Crosshairs, objectives,
  radio, powerups, boss and vehicle displays, multiplayer scores, chat and
  match summaries now use the new renderer and vector artwork. Awakening's
  vehicle overlays are covered too, and the Strogg implant activation in
  Medical Labs now lights its gold hexagon field across wide and portrait
  screens instead of a 4:3 box. Hit markers, damage numbers and the
  optional movement display also use the new renderer. Stock UI remains
  available with `ui_retained 0`.

- **Crosshairs that come alive.** In the new interface each weapon's original
  Quake 4 crosshair now answers the weapon instead of sitting still. It
  assembles as the weapon comes up and
  kicks with every shot; the blaster's arcs wind shut into a ring as it
  charges, the railgun's bars come home as it recharges, the rocket launcher's
  halo sweeps round until the next rocket is ready, and the shotgun counts its
  shells back in. Hits land inside the design instead of over it, a dot holds
  your aim while you change weapons, and vehicle guns get the same treatment.
  It is on by default; `Settings -> Game Options -> HUD -> Animated Crosshair`
  switches back to the still crosshair, which the classic interface always
  uses. See [Animated Crosshair](../../user/gameplay-settings.md#animated-crosshair).

- **A sharper gameplay status bar.** The new interface now centers vector ammo,
  health and armor gauges in campaign and multiplayer, with a Strogg variant
  after Kane's transformation. Values stay aligned as armor comes and goes,
  and the bar fits wide and portrait displays. `ui_hudScale` adjusts its size;
  `ui_hudSafeInset` moves it inward. Stock UI remains available with `ui_retained 0`.

- **Modern weapon wheels in campaign and multiplayer.** The new UI uses vector Marine/Strogg wheels with live ammo, fixed weapon positions and smooth scene soft focus that keeps the wheel and HUD crisp. The wheel keeps its familiar right-side placement; change **Wheel offset** beside wheel sensitivity in Game settings, or use `ui_weaponWheelOffset 0` to center it. Multiplayer keeps running at normal speed.
- Classic HUD gauges regain their beveled fills, armor cells and clipped Marine/Strogg traces, and stay on the centered 4:3 canvas. Its directional damage glow and missile chevron have their own shapes. Boss and timed notices use separate rows. Ammo gains highlight only the value that increased.
- **A weapon strip that moves with you.** In the new interface the weapon strip opens and closes with quick, subtle motion, its ring glides to the weapon you pick, and a tick marks your quick-switch weapon. Choosing a weapon you don't carry or that is empty shakes the ring red. After Kane's transformation the Strogg strip tunes in like a neural link, its ring stretches and pulses, and refusals glitch. Reduced Motion keeps it to short fades. Replace both game modules.
- Weapon wheels now use distinct Marine transmission and Strogg translation effects, reserve bands and accurate Awakening symbols. Controller selection follows the stick directly; Escape or the controller's B/Circle button cancels without also opening a menu or firing a bound action.
- Tourney keeps its arena instructions visible, names the current round, shows infinity during arena sudden death, and uses translucent banners that respect Reduced Motion. Clan Arena shows its timer throughout the round. Respawn prompts show the remaining delay, vote prompts use your controller's buttons, and live match details fold into a compact card. Warm-up shows a compact ready count, and wrapped chat stays within eight lines even when you are not typing.
- Strogg gauges keep their moving grain across the full fill, with a steady texture under Reduced Motion.
- **Quick chat in multiplayer.** Hold **D-pad Down** on a controller, or **V** on the keyboard, for a wheel of eight phrases such as *Attack!*, *Need backup!* and *Good game!*, then release over one to send it. In team games it goes to your team; press zoom while the wheel is open to send to everyone instead. Bind or rebind it under Settings > Controls > Weapons > **Quick Chat**. See [Quick chat](../../user/multiplayer-chat.md#quick-chat).

- **Radio graphics follow the dialogue.** Incoming transmission graphs now show
  the playing line's audio, including pauses between words. Classic retains
  its original animation.
- **A more consistent new interface.** Startup now uses the animated vector
  initialization screen. It opens with a quick zoom as its gears wind into
  place, then keeps turning smoothly while the game loads, and each loading
  step slides in instead of flickering. Slower systems still give most of
  the time to loading. Reduced Motion keeps it still.
  Campaign difficulty and Turbo options open on a
  fourth menu level with matching breadcrumbs and smooth Back transitions.
  The Settings hub includes a confirmation before restoring defaults and
  returns to the correct Marine or Strogg pause screen.
- **Settings pages that match the menus.** In the new interface, Controls,
  Game Options and Audio open as pages of the Settings menu, with the same
  frame, breadcrumbs and transitions as Multiplayer's pages, instead of
  full-screen panels. Long pages are split into tabs (switch with Q and E,
  the shoulder buttons or a click), and no page uses more than two columns.
  Game Options' tabs replace its Section list. Display is a page of the new
  interface too: Graphics, Screen and Image Quality tabs, with Apply Changes
  and the Keep or Revert countdown. A performance preset or Auto-Detect
  chosen there applies with Apply Changes. At larger text sizes the settings rows now grow with the text
  (switching to one scrolling column), and the button prompts at the bottom
  of every menu stay on screen.
- **Larger text across the menus.** With a larger text size (up to 200 %),
  the main menu, the pause menu and the Settings, Single Player, Campaign and
  Multiplayer menus in the new interface now keep everything readable and on
  screen: descriptions, the main menu's hint line, the pause menu's mission
  details and confirmation messages grow and make room for themselves, while
  menu buttons, titles and the button prompts keep their size so the layout
  stays intact. The lists of saves, demos, servers and maps now grow their
  rows with the text too, so names stay whole in their rows (a name too long
  for its column ends in "…"), and the selected save's or demo's details
  stand one under another above a smaller picture. The remaining pages
  follow too: in Create Server, Player Setup and the server search each
  setting's value moves under its label so nothing is cut off, and the
  difficulty pages, chapters, Mods list, objectives, server browser
  details, Arena and Credits grow their text while their buttons stay put.
- **Player Setup on tall screens.** On a portrait screen the player setup
  fields now span the screen at a readable size with your character shown
  large underneath, instead of everything squeezed into the top third.
- **Menus on tall screens.** On a portrait or rotated screen, the main menu,
  the pause menu and the Settings, Single Player, Campaign and Multiplayer
  menus in the new interface now fill the height: their buttons are larger
  and the description, hint line or mission details stand underneath instead
  of the whole menu shrinking into a strip.
- **Saves, demos and servers on tall screens.** On a portrait or rotated
  screen, Load Game, Save Game, Demos, Create Server and Join Game in the new
  interface now stack into one column at a readable size: the selected save,
  demo or map with its picture and buttons on top, then a long scrolling
  list whose entries take two lines, and larger buttons and dialogs. Restart
  Level, the campaign difficulty choice, the Arena pause menu, the restart
  screen and the credits fill the height the same way. The Arena campaign's
  page shows the tiers with their briefing and progress, then the matches
  with the difficulty and START MATCH, the chosen match's picture and details
  beside them, all larger. The main and pause menus, Settings, Single Player,
  Campaign and Multiplayer take this layout on any portrait screen that has
  room for it, so a nearly square window or an unfolded foldable no longer
  shows the menu in a strip between empty bands.
- **Join Game picture.** Before you choose a server, Join Game's picture
  frame shows the Quake 4 art instead of an empty black box.
- **Demos under Multiplayer.** In the new interface, DEMOS is now a section of
  the Multiplayer menu: it opens your recordings one level deeper, with the
  same breadcrumb and transitions as Join Game and Create Server, and Back
  returns to it. The title screen's bottom links are now Mods, Updates,
  Credits and Exit. Player Setup, also on the Multiplayer menu, edits your
  name, clan tag, model and rail colour in place beside a turning preview of
  your player, and each change applies at once.
- **Spectate from the server list.** In the new interface, Join Game has a
  **Spectate** button under Join Server that joins the selected server as a
  spectator. With a controller, press the left stick to spectate and the
  right stick to add or remove the server from your favorites; the stick
  symbols show beside the two buttons.
- **Menus explain their sections.** In the new interface, the Single Player,
  Campaign, Multiplayer and Settings menus describe the section you point at
  or select beside the list, with a picture where one fits: the level of your
  latest save for Campaign, the next Arena match, the campaign's first level
  for New Game, the furthest level you have reached for Chapters, and the map
  Create Server will host.
- **Campaign: New Game and Chapters.** In the new interface, Single Player →
  Campaign now has you choose Quake 4 or The Awakening (the one you are
  playing is already chosen), then **New Game** for the difficulty and Turbo
  Mode, or **Chapters** to restart from any level you have reached, each on a
  page of its own with Back returning to where you were. The classic menus
  keep everything on the campaign page.
- **Right stick in the menus.** With a controller in the new interface, the
  right stick scrolls the pause menu's objectives, the multiplayer scoreboard
  and player list, and long confirmation messages without moving your
  selection, and in Player Setup it turns the preview of your player, with
  the Model rotation slider following.
- **Menus on a touchscreen.** On a touchscreen (a phone, a tablet or the
  Steam Deck's screen), you can drag the lists of saves, demos, servers,
  chapters and settings with your finger, and a flicked list keeps going and
  glows at its top or bottom when you reach the end; sliding your finger no
  longer presses the button where you let go; a swipe across the settings or
  multiplayer tabs changes tab; holding your finger on a server in Join Game
  shows its details; and the menus no longer show a mouse cursor or leave a
  button lit where you touched.
- **Menus and HUD clear of the notch and system bars.** On a phone or tablet
  whose screen has a camera cutout, rounded corners or status and gesture
  bars, the new menus keep their titles, buttons, lists and prompts clear of
  them, while their backgrounds still fill the whole screen. The Remastered
  and Minimal HUDs keep their readouts clear of them too, while scopes and
  other full-screen effects still cover the whole screen; your Safe Area
  Inset still applies where it reaches further.
- **Clearer list selection.** The selected save, demo, server or map in the
  new interface's lists no longer doubles its orange highlight under the
  pointer, so its name stays readable.
- **Settings on tall screens, and exact values.** On a portrait or rotated
  screen, Controls, Game Options and Audio in the new interface now use the
  height: their rows stand in one larger, scrolling column instead of
  shrinking. Mouse sensitivity, CPI, acceleration, gyro and touchpad
  sensitivity and the weapon's field of view and position also take a typed
  value, and a value outside the allowed range says what that range is.
- **A sharp menu pointer, with a text cursor.** The new interface's pointer is
  a smooth redraw of Quake 4's shaded arrow that stays crisp at any
  resolution, and over a text or number field it becomes a matching I-beam.
  It stays on screen whenever you use the mouse or keyboard in a menu and
  hides only while a controller is driving the menus. The console uses the
  same pointer, with the I-beam over its command line.
- Player previews apply separate head skins and keep attachments aligned when
  their position changes.
- **Clearer focus and cinematic transitions.** All three scopes keep the aim
  area sharp while softly defocusing the surroundings. The MCC treatment
  opening regains focus gradually. Kane's crash awakening in Air Defense
  Trenches now has soft eyelid shading and a hesitant return to focus, following
  the original wake-ups and blackouts. Death briefly loses focus, drains colour
  and darkens gradually at the edges while keeping the HUD readable. Reduced
  Motion and Reduced Flashing suppress the transient accents. Level changes
  fade briefly to black before loading.
- **Smoother menus and wider loading screens.** Moving the pointer across the
  new main menu keeps its scenery motion without stuttering the vector frame.
  Loading objectives and progress now use the left and right screen edges,
  including ultrawide and portrait windows.
- **Vector weapon scopes.** The new interface includes machinegun, railgun and
  nailgun scopes with live compass, ammo and lock feedback. Optics keep their
  shape while their surrounding effects cover wide and tall screens.
- **Flesh sounds like flesh.** Bullets now use monsters' original flesh and
  armour maps when selecting impact effects and sounds, correcting metal hits
  on exposed flesh while keeping metallic impacts on armour.

- **Choose your story campaign.** Single Player → Campaign offers Quake 4 and enables The Awakening when its single-player content is installed. The campaigns keep separate saves and settings; returning to Quake 4, Arena or multiplayer removes expansion overrides.
- **One source checkout.** Engine and SDK game sources now build together in openQ4. Developers no longer need the two companion repositories. The engine retains its GPL terms; game sources retain the SDK EULA.

- **Vulkan renderer supported on Windows.** The Vulkan renderer is now a
  stable alternative to OpenGL on Windows instead of an experiment: it draws
  the stock campaign and multiplayer with OpenGL's effects, recovers on its own from graphics driver
  resets, and has been tested on NVIDIA and Intel graphics across every stock
  single-player map and 20 multiplayer maps. Saved OpenGL choices stay, and
  new desktop installs start on it through Automatic, with OpenGL as the
  fallback. Vulkan stays experimental on Linux and macOS. See
  [Renderer Backend](../../user/display-settings.md#renderer-backend-automatic-selection-vulkan-stable-on-windows).
- **Cleaner outdoor shadows.** Shadow mapping removes repeating terrain lines in Sandstorm and restores terrain brightness and debris shadows in Air Defense 1's opening, on OpenGL and Vulkan. Keep cascaded shadow maps enabled for distant outdoor lighting.
- Railings and other objects first seen at a distance now regain their mapped shadows as you approach, fixing missing entrance shadows in Air Defense 1.
- **Shadow maps come on with the top presets.** Choosing **Quality** or **Ultra** in Settings > System now turns shadow maps on. Shadows from projected lights, such as the flashlight, stay sharp where an object touches a surface and soften with distance. Lower presets keep Quake 4's original shadows.
- **Sharper, smoother image at lower render scales.** When you set the 3D scene below your screen's resolution with **Resolution Scale**, temporal anti-aliasing now rebuilds it at full resolution instead of stretching it. Edges stay smooth and fine detail returns. It also tracks animated characters and your weapon exactly while they move, so they no longer shimmer or lose their anti-aliasing. At native resolution nothing changes unless you turn it on with `r_temporalAA 1`. See [Temporal AA](../../user/temporal-presentation.md).
- **Physically based materials for mods.** Maps and mods can now ship PBR materials that render by default on OpenGL and Vulkan, beside the stock surfaces. Their metalness, roughness and ambient occlusion shape how every light (shadows included), the map's ambient light and its baked light grids fall on them. Glow maps shine on their own, and SSAO darkens only their bounced light. Reflection probes can follow a room's walls and be captured in the game. Stock content has no PBR materials and looks exactly as before. See the [PBR materials guide](../../user/pbr-materials.md).
- **Smarter multiplayer bots you can give orders to.** Bots plan safer routes around jump pads, ledges and hazardous floors, recover when knocked off their route, and make running jumps across gaps. They hear gunfire and footsteps, time armour and weapon respawns, back off from fights they can't win and go hunting while they have quad damage. In team games you can give the bots on your side orders in team chat, such as `kane defend`, `everyone follow me` or `sorg hold here`, and they answer in character. Navigation and decision-making also use less processor time. See [Giving bots orders](../../user/multiplayer.md#give-bots-orders).
- Bots account for their health and armour before taking drops or jump pads, and check the ground beyond a touchdown before continuing. Running jumps check their current position and momentum against the player's collision shape, and bots avoid walking through jump pads that have no safe landing route.
- **German menus and gameplay text are now available.** Choose **Deutsch** in Settings > Game Options > Language for translated settings, objectives, terminals, Arena Campaign, demos and multiplayer controls.
- **Five more languages: Brazilian Portuguese, Czech, Hungarian, Turkish and Ukrainian.** Choose **Português (Brasil)**, **Čeština**, **Magyar**, **Türkçe** or **Українська** in Settings > Game Options > Language. Each translates the same menus, settings, objectives, terminals, Arena Campaign, demos and multiplayer messages as German. On its first launch openQ4 picks your system language. See the [languages guide](../../user/languages.md).
- **Play in VR (experimental).** With a PC VR headset and SteamVR, Meta Quest Link or Monado, on the OpenGL or Vulkan renderer, enter `vr_enable 1` and `vr_restart` to play the campaign or multiplayer in stereo at your headset's resolution. Look around with your head, aim and shoot with a motion controller while a laser dot shows where your shots land and the controllers vibrate as you fire and take hits, and point at menus to click them; each gun sits full size in your hand, gripped where its own model holds it and pointing along the laser, and you can steady it by holding the foregrip with your other hand; the HUD floats in view, and menus, loading screens and cinematics appear on a floating screen. You can walk around your room and your character steps with you, in multiplayer too, and crouching in your room crouches your character; play standing or seated, with your height measured from the floor or from where you recentered. Snap turning, a comfort vignette that darkens the edges of your view while the stick moves or turns you, and other comfort settings are on by default. See the [VR guide](../../user/vr.md).
- **Cleaner, more complete text.** The scalable fonts now draw symbols Quake 4's fonts never had, such as ½, ², º, ± and the non-breaking space, instead of question marks. Accents no longer run into capital letters in terminal and console text, and every accented letter keeps Quake 4's own lettering. Console text has clean edges instead of stepped ones, and no longer shows the German **ß** as **á**.
- **Effects closer to the original.** Particle effects now spawn, move, fade and draw as they do in the original Quake 4. Electrical arcs regain their bright, forked look. Steam and smoke placed in maps are already flowing when you first see them. Long-running effects no longer slow down or fade early.
- **Rooms sound the way Quake 4's level designers set them up.** Every map's rooms, corridors and outdoor areas get their own reverb again, as the original game did with EAX sound hardware: a tiled washroom rings, a hangar booms, and a firefight in the hall next door sounds like that hall, coming from its doorway. Closed doors muffle the sounds behind them, radio chatter stays dry, and voice-over sits back in the mix. Until now openQ4 played no reverb at all. It is on by default (`s_useEAXReverb`) wherever OpenAL Soft is in use; see [Room Reverb](../../user/gameplay-settings.md#room-reverb).
- **Play your mods over The Awakening.** A mod now stays loaded when you choose The Awakening, and its files apply on top of the expansion's: load it from **Mods** and pick the campaign, or launch with `+set fs_game mymod +set fs_game_base q4xbase`. Mod authors can add `"campaign": "awakening"` (or `"quake4"`) to `mod.json` so their mod always plays over the right campaign. A mod used with both campaigns keeps one folder; Load Game lists only the campaign you are playing. Until now choosing either campaign unloaded your mod, and The Awakening ignored `fs_game_base q4xbase`. See [Mods and The Awakening](../../user/campaigns.md#mods-and-the-awakening).
- **Radio chatter and squad banter have subtitles.** About three in ten campaign lines had no transcript in the installed game, among them most radio transmissions. They now show the line as written in the game's own script, and marines heard over the helmet radio show the same text as face to face. What is left, screams, laughter and pain sounds, shows **[untranscribed speech]** after the speaker's name instead of nothing; turn it off with **Settings > Audio > Untranscribed Speech**. **Speaker Names** now shows who is talking, not only the radio label. Captions also stay up long enough to read after a line ends, and mods can correct or translate captions with caption packs. See [Dialogue subtitles](../../user/gameplay-settings.md#dialogue-subtitles).

## Upgrade Notes

- **Multiplayer has a new announcer voice by default.** To keep Quake 4's
  original announcer, open Multiplayer, then Player Setup, and on the HUD tab
  set **Announcer** to **Quake 4** (or `g_announcer 0` in the console).

- **3D headphone audio (HRTF) is now off unless you choose it.** If you had
  **Headphone HRTF** on Auto, which was the default, it is moved to Off once. To
  have it back, open Settings, then Audio, and set **Headphone HRTF** to **On**
  or **Auto**. VR is not affected: the game uses it by itself while you wear
  the headset, unless you turn **Headset 3D Audio** off on the Virtual Reality
  tab of Game Options.

- **Low** no longer draws shadows, so it holds its 60 FPS cap on low-end
  graphics. Select Low again (or accept the system check's recommendation) to
  adopt it. If your PC can afford them, turn **Shadows** back on or choose
  **Performance**, the first preset with Quake 4's original shadows.

- **PCs with only integrated graphics are now recommended Low** instead of
  Balanced, which chips of the Intel Iris Xe class could not hold. The game
  offers its system check once on the next start; a preset you chose yourself
  stays until you accept the new one. If your integrated graphics are fast (a
  recent Radeon or Arc), choose **Performance** or **Balanced** yourself. Apple
  Silicon, the Steam Deck, phones and ARM boards are recommended what they were.

- If an earlier preset lowered your resolution scale (Performance 85%, Low and
  Low Power 75%, Minimum 50%, or less from Auto-Detect on a large display),
  the first start returns it to 100% once. A scale you set in `autoexec.cfg`,
  or after that start, is kept. Because the presets changed, the system check
  offers its recommendation again before the main menu.

- Multiplayer-only settings that earlier versions lost (field of view, HUD
  options such as item timers or damage numbers, Create Server options) do not
  come back by themselves: set them once more and they now stay set.
- Servers and players must run the same build for buying: the player state now
  carries weapon mods, and the buying vote names Off, Quake 4 or The Awakening.
  Replace the engine and both game modules together.
- If you compiled a map with an earlier openQ4 `dmap` and it uses vehicle, fly,
  shot or item clip brushes, compile it again so its collision file records
  them correctly.
- Multi-view demos recorded by this build use MVD 1.3. Earlier openQ4 builds
  that play 1.2 demos still play them, without markers, keyframes or late
  joiners' names. Replace the engine and both game modules together (game API
  58).
- New campaign saves use format 4 to preserve frozen enemies, Retch buffs and
  animation speeds. Supported format 3 saves still load on the same platform;
  an enemy saved as solid ice gets a fresh four-second shatter countdown.
  Keep your old slots if you plan to return to an earlier openQ4 version:
  those builds cannot read new format 4 saves.

- Install matching engine and `baseoq4` SP/MP modules together. Awakening uses the same SP module; older `q4xbase` DLLs are ignored. Supply expansion assets separately, following the [campaign guide](../../user/campaigns.md). Awakening remains unfinished alpha content, and its multiplayer changes are excluded.
- The repository and package include a component licensing notice and the original SDK EULA. Source consolidation does not relicense SDK-derived code or establish new distribution permission.

- The preview macOS packages target Apple Silicon/arm64. Intel Mac packages are not published, and Rosetta is not supported. macOS uses a Metal bridge around the OpenGL renderer, not a native Metal renderer. The legacy native backend (`platform_backend=native`) remains comparison-only diagnostic infrastructure, not a release backend. Qualification remains tracked in [docs/dev/macos-signoff-evidence.md](../macos-signoff-evidence.md).

- Replace the engine, renderer modules and both SP/MP game modules together.
- Quick chat's default controls, D-pad Down and V, apply to new configurations, where D-pad Down no longer centers the view (clicking the right stick still does). Existing configurations keep their bindings: bind **Quick Chat** under Settings > Controls > Weapons.
  The integrated UI and renderer interfaces require matching modules;
  older modules are rejected.

- The retained title, pause and loading screens are enabled by default
  (`ui_retained 1`). Set `ui_retained 0` to use the stock screens; your saved
  preference is kept. The experimental SYSTEM page and multiplayer menu card
  remain opt-in. The full interface and visual editor replacement is unfinished.

- Presets apply only when you choose one, so an existing **Quality** or **Ultra**
  setup gains shadow maps after you select the preset again. Shadow filtering
  you never changed moves to the new softer default once; a filter you chose
  yourself is kept.

- Temporal anti-aliasing now defaults to automatic (`r_temporalAA 2`), which
  only acts below native resolution. A profile saved by an earlier version moves
  to it once; set `r_temporalAA 0` afterwards to keep the plain upscale, and
  that choice is kept.

- PBR materials are now on by default, and a profile saved by an earlier
  version switches them on once. To keep a mod's classic look, set
  `r_pbrMaterials 0` after the first launch; that choice is kept.

- A profile saved by an earlier version that asked for 5.1 surround moves to
  the new **Auto** speaker layout once, which still gives a 5.1 system its 5.1.
  A saved stereo choice is kept. Radio chatter and distance falloff move to the
  original game's values once.

- Room reverb now stays on in every performance preset. A profile on the
  Minimum, Low Power or Performance preset with reverb off has it switched back
  on once.

- Update the complete openQ4 package, including its bundled data. German text also works with English retail assets.
- For German campaign voices and subtitles, install the complete retail German language pack and restart the game. Numbered language patches alone do not contain the complete dialogue; English dialogue remains the fallback when German assets are absent.
- Brazilian Portuguese, Czech, Hungarian, Turkish and Ukrainian are text-only. Quake 4 never had voice packs for them, so characters speak English.
- VR works on the OpenGL or the Vulkan renderer with an OpenXR runtime that supports it, such as SteamVR, Meta Quest Link or Monado. Windows Mixed Reality headsets work through SteamVR. On Vulkan, turning VR on the first time restarts the renderer once so the runtime can pick your headset's GPU. On a Linux Wayland desktop, use Vulkan, or OpenGL with a runtime that supports it there (Monado does; with SteamVR start openQ4 with `OPENQ4_FORCE_X11=1`). VR is new and has not yet been confirmed on headset hardware, so please report how it runs on yours. It is off unless you turn it on.
- Czech, Hungarian, Turkish and Ukrainian always use openQ4's scalable fonts. They ignore `r_useTrueTypeFonts 0`, because Quake 4's original bitmap fonts lack their letters. Chat and the console cannot yet type Cyrillic letters, or the Czech, Hungarian and Turkish letters outside the Western European set.

## Change Log

- **JPEG screenshots and compact savegame thumbnails.** **Settings → Game
  Options → General → Screenshot Format** now offers **JPG**
  (`r_screenshotFormat 2`) alongside **TGA** (`0`, default) and **PNG** (`1`),
  making 1440p and 4K screenshots roughly 8× smaller than PNG for easy sharing.
  Adjust screenshot quality with `r_screenshotJpgQuality` (1–100, default 90),
  or save an individual shot as JPEG anytime with `screenshot <name>.jpg` (or
  `.jpeg`). Savegame thumbnails are now also saved as compact low-quality
  JPEGs (~5 KB instead of 300 KB TGA) while continuing to display existing TGA
  thumbnails from earlier saves.

- **Quake III Arena–style score plums in multiplayer.** Whenever you earn or
  lose points during a live match—frags, flag captures, returns and carrier
  bonuses, assault points, Clan Arena points, Freeze Tag thaws, Horde kills, or
  penalties—the point delta floats upward from where it happened over four
  seconds and fades out, visible only to you and spectators following your view.
  Enabled by default (`hud_scorePlums 1`) and toggleable under **Score Plums**
  on **Multiplayer → Player Setup → HUD** and in-match **Settings → HUD**.

- **Horde co-op wave mode feels sharper, fairer, and more readable.**
  Opening waves now start calm and relaxed—smaller squads arriving at an
  unhurried pace under a gently climbing simultaneous enemy cap—before
  building steady, unmistakable momentum wave by wave through wave 12 and into
  endless play. A new heading-up octagonal **Tactical Radar** (`hud_hordeRadar`)
  tracks Strogg, Champions, Bosses, and Marine squadmates across the arena with
  height indicators (`^`/`v`), rim clamping for distant threats, and adjustable
  corner placement, scale, and range. Boss waves display a dedicated health bar
  at the top of the screen with smooth trailing damage drain, a low-health
  pulse, and visibility for eliminated spectators, while active Wildcard Waves,
  rally kill progress, and personal Momentum tiers show live HUD badges and
  bosses, champions, and the last remaining monsters show directional threat
  markers. Remote players now hear full monster gunfire, shield hums, pain,
  death, and ambient audio alongside animation sounds. Hitmarkers, hit tones,
  damage numbers, Vampiric Damage, Instagib, and server-side hitscan lag
  compensation now work on Horde monsters just like on players, and the Horde
  scoreboard now displays all fighters and marks who is eliminated. Champions
  move and attack faster as waves climb, consecutive kills without dying build
  kill-streak Momentum tiers that boost score and upgrade monster-profiled item
  drops (filtered to weapons available on the map or in squad inventories, with
  bosses able to drop powerups), Gauntlet melee kills scatter bonus armour
  shards, nearby unobstructed drops gently glide toward the closest living
  fighter, wave clears name the top slayer without blanking flawless bonuses,
  battered survivors recover some health and base ammo between waves, active
  powerups pause between waves, and non-weapon pickups respawn more slowly so
  drops matter. Boss waves deploy reliably—including the Wave 6 Gladiator—
  interleave escorts if a tight arena delays boss placement, slowly regenerate
  health after a brief combat lull to prevent passive kiting, and award an
  extra life to any fighter who deals more than half of a boss's damage and
  lands the killing blow. Rallies now stay earned and tense: kill targets scale
  with squad size, wave tier, and repeated rallies (with Champions counting
  double and boss kills completing an active rally), returning the
  longest-waiting fallen fighter beside a safe living squadmate with brief
  post-spawn protection, battle-scarred comeback health, and at most one modest
  backup weapon so dying never turns into a free weapon farm. Pacing adapts
  smoothly to live combat pressure, monsters coordinate flanks and spread out
  intelligently across fighters, co-op bots spread across packs and focus
  bosses, warmup spawns practice monsters, stray split-monster fragments clean
  up across waves, deserted bot-only runs end cleanly once every human leaves,
  Horde stays unranked without PvP ratings or awards reels, built-in **Horde**
  and **Horde Endless** presets are available in Create Server and the console,
  and hosts can opt into six Wildcard Wave modifiers (`g_hordeWildcardChance`)
  or place typed spawn anchors in community maps. See
  [Horde](../../user/horde.md).
- **A new multiplayer announcer.** An original openQ4 voice records the
  whole announcer set and voices events Quake 4 left silent or told with the
  wrong line: round numbers, match point, round and match results for players
  and spectators, overtime, forfeit, mercy rule, abort, timeouts and pauses,
  CTF for spectators, One Flag CTF's neutral flag, DeadZone control, Freeze
  Tag, the Quad Hog, the CTF power-ups and adrenaline, the last thirty and
  ten seconds, limits, telefrags, coin tosses and team shuffles. In Horde it
  calls each wave, the final wave, bosses by name, cleared waves and your
  last life, and everyone hears Victory or Defeat at the end instead of
  "You win" for the top scorer alone. The awards use it too. A tied team
  match no longer tells the Strogg they won.
  **Announcer** on Player Setup's HUD tab (`g_announcer`) switches back to
  Quake 4's, which plays exactly what it did before.
- **The Awakening's grenade launcher upgrade no longer hurts you from afar.**
  The upgraded launcher's wide blast hurt you even when the grenade went off
  far away: a burst 450 units off cost about 40 health. Your own blast now
  hurts you only up close, as in the expansion's original code, while enemies
  still feel its full reach.
- **The console is redrawn in the new interface's style, and works without a
  keyboard.** It drops down as a panel with scalable Profont text, coloured
  output, a thin scrollbar, a completion list with each setting's value (in
  orange where it differs from the default), a count of the lines below a
  scrolled-back view and a framed command line. Its keys and mouse editing,
  selection and scrolling are the console's own, unchanged. `toggleConsole`
  opens it from any bound button, and the
  on-screen keyboard types into it, with keys for completion, history and
  scrolling, on a controller, a touch screen or in a headset. `con_retained 0`
  draws the classic console, which also stays in use with the stock interface
  (`ui_retained 0`).
- **The Walker moves straight on a controller.** On Construction Zone, pushing
  the left stick forward with a slight sideways tilt used to snap the Walker
  into full-speed diagonal strafing, making it veer left and right until the
  stick sat dead centre. Walker movement, thruster vehicles and spline vehicles
  now scale smoothly with analog stick travel, and minor vertical stick wander
  while strafing sideways no longer bumps the Walker into forward or backward
  walk cycles. Keyboard controls behave identically to before.
- **D-pad right now selects the next weapon.** On a controller, D-pad right
  steps to the next weapon and D-pad left to the previous one, the way most
  games do it. This is the default for new players and after **Reset
  Controller**; if you already play with a controller your buttons stay as they
  were and the Layout row shows Custom, so choose **Classic** to switch. In VR,
  pushing the weapon-hand stick up still selects the next weapon either way.
- **Centre View works online, and the default keys cover every weapon.**
  Centre View (`End`, or clicking the right stick) now levels your view in
  multiplayer too, easing it back as Quake 4 did; before, it snapped back at
  once on a server. In The Awakening, `=` and `Backspace` select the goob gun
  and the freeze gun, which had no key. The keypad Enter key no longer prints
  "Unknown command". These are the defaults for new players and for **Reset
  Keyboard and Mouse**; your own bindings are left as they are.
- **Enhanced Physics behaves more like real objects, and costs less.** With
  the optional **Enhanced Physics** setting on, crates and barrels now tumble
  when a blast throws them instead of sliding upright, a light object hit by a
  heavy one no longer shoots off, a stack that is bumped from below stays a
  stack, and bodies come to rest sooner. In testing it now takes no more
  processor time than the original simulation in any of the measured scenes on
  Windows and Linux, and about half as much where crates and barrels pile up. A body
  with a limb caught under another body no longer shows a stretched joint
  when it is nudged. The option is still off by default while its last checks are
  finished and until it has been reviewed in play.
- **Buying by The Awakening's rules is safer and clearer.** Buying FC Armor
  Regen no longer ends the match with an error on the standard Quake 4 game
  files. As the expansion named it, it now strengthens your team's flag
  carrier, whose armour builds past its maximum for 30 seconds, and it is sold
  only in Capture the Flag. Holding a DeadZone zone no longer lets your credits
  pass the server's limit. The `buy` console command now lists what a server
  sells, with prices, says why you cannot buy something, and accepts the
  expansion's own name for the nailgun mod. See
  [Buying in multiplayer](../../user/buying.md).
- **A copy you build from a source archive can save and load.** If you build
  openQ4 from a downloaded source archive (GitHub's "Download ZIP") instead of
  a git clone, saving and loading did not work. Both now do. Release packages
  and builds from a git clone were never affected.
- **The Awakening's pause and settings menus run smoothly at high
  resolutions.** At 2560x1440 they drew at 16 to 29 frames a second, because
  their frost, snow and glowing frame edges were drawn with costly smoothing
  on every pixel row; they now hold your full frame rate, as Quake 4's menus
  do, and look the same. At some window sizes (2560x1440 among them) a
  frame's glowing edge, or the title menu's wordmark halo, could also vanish;
  they now always draw.
- **The first launch gets to the menu several seconds sooner**, from openPR06,
  thanks to danperisse-hue's report. It used to start the renderer, load the
  interface, then shut everything down and start again with the detected
  graphics preset. Now it detects the preset as soon as the renderer is up and
  loads everything once (in testing, ready 5.2 s sooner on OpenGL and 8 s
  sooner on Vulkan). Only an OpenGL window that carries its own antialiasing
  samples still restarts when the preset changes them. On every start the
  menu music's loudness track, which lip sync and sound-driven effects read,
  is worked out in the background instead of holding up the menu.
- **Quicker loads and a menu that appears without a stall**, from openPR06,
  thanks to danperisse-hue. A sound or model read back and forth inside a pack
  is inflated once instead of again at each seek (openPR06 measured first
  visits of six maps 26% faster and revisits 11.5% faster). With the
  level-load cache on, animation caches are written in the background (28%
  off a first visit there). The game no longer rewrites its configuration file
  at every launch, which held the screen for up to half a second as the menu
  appeared. On Linux, level loads no longer probe every loose folder in every
  letter case (about five times faster in openPR06), memory stays lower from
  map to map, and the crash-report folder is created on a first run.
- Weapons, creatures, voices and ambience sound clearer. Most Quake 4 sounds are
  recorded at 22 kHz, and the filter that converts them to your sound device's
  rate was too short: it removed most of what they have above 6 kHz, which made
  them dull, as if heavily compressed. A longer filter keeps it, still without
  adding distortion. Nothing to change.
- **Original Game Sound** in Settings, Audio gives the original game's sound
  instead: it repeats samples to bring 22 kHz sounds up to the mixing rate, as
  Quake 4's own mixer did, which adds a bright, gritty edge the recordings do
  not have. Those sounds take twice the sound memory.
- **Headphone HRTF** no longer switches itself on when your system says the
  output is headphones, which many laptop and front-panel outputs do whatever
  is plugged in. It thinned the bass of every sound in the world beside your
  own weapon and the music. It is a choice in Settings, Audio: Off (default),
  On, or Auto for the old behaviour.
- In VR, sounds are placed around your head whatever that desktop choice is:
  the game turns 3D headphone audio on while it presents to a headset and back
  to your choice afterwards, without interrupting the sound.
- The **Low** preset holds its 60 FPS cap on low-end graphics again. Since the
  presets stopped lowering the resolution, Low drew every pixel and fell to
  44-55 FPS in battles and open areas on an Intel Iris Xe at 1080p. It now
  leaves out shadows and the baked indirect light, as Low Power and Minimum
  do, and stays at 60 FPS in every tested scene there with time to spare.
  **Performance** is now the first preset with Quake 4's original shadows. The
  classic menu's Low quality uses the same preset. Because the presets
  changed, the game offers its graphics system check once more on the next
  start.
- **Minimum**, **Low Power** and **Low** run about 55% faster on integrated
  graphics with Vulkan (103 to 161 frames a second in a heavy fight on an Intel
  Iris Xe at 1080p, with the frame cap off), which leaves slower chips room
  under the 60 FPS cap. On those presets heat haze can again bend the weapon
  in front of it, as in the original game; Performance and higher keep the
  fix. Outdoor maps also draw slightly faster on Vulkan at Performance and
  Balanced.
- Zooming in with the machine gun, nailgun or railgun, and crewing the
  air-defence cannon, cost far less: their scope pictures are drawn once and
  reused instead of being redrawn every frame (the railgun scope went from
  about 4 ms a frame to under 1 ms in testing). The weapon and quick-chat
  wheels and the HUD artwork load faster, their files a quarter of the size.
- The Competitive HUD layout has a scoreline across the top in Duel, Tourney
  and team games: large scores either side of the timer and, further out, up
  to four players a side named by their initials, with a bar for the
  ammunition of the weapon in hand (in its colour) and health and armour bars
  where you may see them (your own side, or both sides when you spectate), and
  a skull while they are dead. It replaces the team lists at the screen's
  edges, and lists where your team mates stand under their tiles (Team
  Locations). Deathmatch keeps the leader, the runner-up and the timer at the
  top left. Item timers in every layout now show each item's symbol, where it lies
  and a line filling as it respawns, and kill feed lines arrive with a quick
  slide and glint and glide up as older lines leave. See
  [Spectate](../../user/multiplayer.md#spectate) and
  [Item timers](../../user/multiplayer-client-options.md#item-timers).
- `recordVideo` records what you play, with its sound, to a video file:
  an MP4 at your window's resolution and 60 frames a second by default,
  smooth even when your computer is busy. MKV, WebM, MOV and GIF use FFmpeg
  if you have it, and an AVI needs nothing at all. `aviGame` and `aviDemo`
  now record video too. Settings > Game Options has a Video Capture section
  for its format, quality, frame rate, resolution, sound and timing, and
  Settings > Controls > Other has a Record Video key. See
  [Record Video](../../user/video-capture.md).
- Stereoscopic 3D without a headset (`r_stereo3D`) on OpenGL and Vulkan:
  side by side (half and full resolution), top and bottom, red/cyan anaglyph
  and row interlaced, with Stereo Depth (`r_stereoSeparation`), Stereo
  Convergence (`r_stereoConvergence`) and Swap Eyes (`r_stereoSwapEyes`) in
  Settings > Game Options > Virtual Reality and in the classic Game Options'
  new last section. Single-player, multiplayer, cutscenes and menus all show
  in the chosen layout, and window-sized screenshots capture it. See
  [Stereoscopic 3D](../../user/stereoscopic-3d.md).
- The weapon wheel uses a depth of field focused on your weapon and the
  world within about three metres, keeps your weapon raised (single player
  used to put it away) and hides the crosshair while it is open;
  where post-processing is off it keeps the old soft blur. For promotional
  shots, `r_dof` and its settings (cheats, no menu entry) add a thin-lens
  camera with autofocus, f-stop, focal length, focus range, round or bladed
  bokeh and a focus view, on OpenGL and Vulkan. See
  [Depth of Field for Screenshots and Video](../../user/depth-of-field.md).
- Your weapon holds still while the weapon wheel is open, and while quick
  chat is open in multiplayer. If you had been turning just before, it used
  to swing back and forth through that turn about once a second until the
  wheel closed.
- The weapon wheel shows where your mouse points as a dot, which stays inside
  the wheel: pushing past the edge slides it round the rim instead of
  wandering off. While the wheel is open, the weapon keys, the mouse wheel,
  `[` / `]` and the D-pad choose on it (next and previous step to the
  weapons you have) and releasing switches, instead of changing weapon behind
  the wheel. Quick chat shows the same dot. See
  [Keyboard and mouse](../../user/input-settings.md#keyboard-and-mouse).
- The classic interface's weapon wheel draws its shaded segments, inner ring
  and the arrow pointing at your choice again; only the spokes, icons and
  text had been showing.
- **Depth of Field** (Settings > Display > Effects, `r_depthOfField`) turns
  the game's own depth of field on or off: the weapon wheel's focus,
  focus on the in-world screen you are using (the screen stays sharp, the
  room behind it softens) and scripted cutscene focus. Enhanced, Quality, Ultra and Maximum turn it on.
  Because the presets changed, the game offers its graphics system check once
  more on the next start.
- Map and mod scripts can drive depth of field with `sys.setDepthOfField`,
  `sys.setDepthOfFieldFocus` (follows a character), `sys.setDepthOfFieldLens`
  and `sys.clearDepthOfField`, with smooth focus pulls, kept in saved games;
  Quake 4's own scripts and existing saves are unaffected. See
  [scripted depth of field](../../user/depth-of-field.md#for-map-and-mod-authors-scripted-depth-of-field).
- Classic multiplayer ruleset corrections: quad damage is four times, seeking
  nails lose Quake 4's splash, the expansion maps' napalm launcher respawns in
  30 seconds, Scout carriers take no armour, health from Regeneration drains
  after it ends, rockets keep their range, and the CTF defence and assist
  bonuses follow Threewave CTF. See
  [Classic Multiplayer Ruleset](../../user/classic-ruleset.md).
- Render demos recorded with the original Quake 4 (`recordDemo`) now play:
  from **Demos**, where they are listed as **Retail Quake 4 render demo** with
  their level, or with `playDemo`. They show the recorded view, HUD, screens,
  effects and sound with your openQ4 graphics settings, and need the same
  Quake 4 game files as the recording. Retail `.netdemo` files are still not
  playable. See
  [What each format can do](../../user/multiview-demos.md#what-each-format-can-do).
- Demo playback lists the players to follow by name, steps back a frame,
  and `demoExport` writes a demo as pictures; the library shows who played and
  a picture from each recording, and `demoFind` searches it.
- `demoExport` also writes the demo's sound, a WAV file exactly as long as the
  pictures, in your sound device's rate and speaker layout. Nothing plays
  through your speakers while it runs. See
  [Export a demo as pictures](../../user/multiview-demos.md#export-a-demo-as-pictures).
- `ui_autoAction "demo ss stats"` records every match you play, screenshots the
  result and writes its stats; servers can do the same with `si_autoAction`.
  `timeDemo name.mvd` benchmarks a multi-view demo. See
  [Record every match automatically](../../user/multiview-demos.md#record-every-match-automatically).
- You can record your own view of a match on any server you join: `record
  match_name`, then `stopRecord`. The recording appears in **Demos** and plays
  back from your point of view. See
  [Record your view on any server](../../user/multiview-demos.md#record-your-view-on-any-server).
- Server hosts can have the end-of-match scoreboard name the next map and
  read out each player's awards (`g_intermissionAnnounce 1`; off by default).
  See [Picking the next map](../../user/server-setup.md#picking-the-next-map).
- Linux packages are also offered as `.tar.gz`, with exactly the same files as
  the `.tar.xz`, for sites that do not take xz archives such as ModDB.
- Server hosts can run their own master server (`tools/master/openq4_master.py`),
  and the server browser can also read an HTTPS server list such a master
  publishes (`net_serverListUrl`). Both are off until you set them up. See
  [Run a master server](../../user/server-setup.md#run-a-master-server).
- The Windows symbols download now includes the OpenGL and Vulkan renderer
  modules and the updater, so crash reports from them can be read.
- Servers recognise a returning player. Your game proves to each server that
  you are the same player as before, with a key kept only on your computer and
  different for every server; leave a casual match and return within five
  minutes and your team and score come back (`ghost <code>` does it without an
  identity). Bans also cover the player's identity, `status` shows it, a
  server may keep a local ranking table (`g_ranking 1`, `rankings`), and your
  game keeps your match history (`history`). Turn it off with Player Setup's
  **Player Identity**. See
  [Your identity](../../user/multiplayer.md#your-identity-and-coming-back-after-a-dropped-connection).
- Multiplayer-only settings are kept between sessions. Field of view, the
  HUD's damage numbers, speedometer, input display, item timers, hit sound and
  other multiplayer options, and the Create Server bot and server options, were
  dropped from the config whenever it was saved before a match had loaded the
  multiplayer module, and came back at their defaults. A new profile's
  multiplayer character is the default marine instead of the Failed Transfer
  monster.
- Players can vote on more of the match. `callvote quadhog 1`, `vampiric`,
  `frenzy` and `modifier <name> 0|1` turn a modifier on or off, `callvote arena
  rocketlauncher` (or `none`) plays a single-weapon arena, `callvote preset
  <name>` applies a preset, and `callvote spectatorchat 1` lets spectators talk
  to the players. The in-match **Vote** page offers each of them, and **Mute
  Instead of Kicking** turns its player vote into a mute. Each restarts the
  match where the rules change, and a server can forbid each with
  `si_voteFlags` (bits 21 to 24). See [Vote](../../user/multiplayer.md#vote).
- The Admin page's **Ban** takes a length (10 minutes to permanent) and a
  reason, and its ban list shows each ban's reason and time left. See
  [The in-match Admin page](../../user/server-security.md#bans-mutes-and-chat-limits).
- Vulkan spends less GPU time on scenes with smoke, heat haze or SSAO when MSAA is
  on: each copy of the scene depth those effects read costs about a quarter of
  what it did (about 1 ms a frame outdoors at 8x on the reference laptop, less at
  4x). The picture is unchanged.
- Server hosts can ban, mute and stop a server properly. `ban` keeps an address
  or a range of addresses out for a set time or for good, where a ban used to
  keep nobody out. `mute`, or the players' own `callvote mute`, silences a
  player's text chat without removing them, and chat flooding silences itself
  for ten seconds. `serverShutdown match` tells the players, waits for the
  match to end and then stops the server. Every such action is recorded in
  `logs/admin.ndjson`, and `g_matchLog 1` keeps a record of every match in
  `logs/match.ndjson`. A host can also name admins: players who log in with
  a second password (`net_serverAdminPassword`, then `admin`) and can kick, mute and
  give short bans from their own game, without the rcon password. See
  [bans, mutes and chat limits](../../user/server-security.md#bans-mutes-and-chat-limits).
- The referee password (`g_refPassword`) is no longer saved in the console
  history or written to the server's log. If you typed it at a console in an
  earlier build, the old line is removed from the history file the next time
  the game starts; consider changing the password anyway.
- Server moderation was audited and tightened. Ban and mute commands act on
  exactly what you type (IPv6 addresses need no brackets, and a reason may
  begin with a digit); an IPv6 player is banned, muted and counted by their
  `/64`; a ban list the server cannot read is left untouched instead of
  being replaced; a muted player keeps their name and clan tag; admins stay
  logged in across map changes, and the host can list them and end their
  logins with `admin`, `admin revoke` and `admin off`.
- When openQ4 stops with an error on Windows, it now saves the message and
  the startup log to `fatal.log` in the `baseoq4\logs` folder of your save
  folder, and the error window says where. Attach that file to a report: until
  now nothing was written unless logging had been turned on beforehand.
- The Strogg HUD draws without offscreen passes. The moving static on its ammo,
  health and armor gauges is one fixed panel with a scrolling texture instead of
  ten sliding tiles, so the HUD no longer renders each gauge through three
  offscreen targets a frame or rebuilds itself every frame after the conversion.
  It looks and moves as before.
- The startup and loading screens animate at the display's refresh rate (or
  half or a third of it on high-refresh displays, at most 90 frames a second)
  throughout startup and level loads. Loading Air Defense 1 used to present a
  frame every 22 ms (median) with pauses of up to 2.3 s; it now presents one
  every 16.7 ms, the longest gap about 60 ms. The game's scripts compile in
  about half the time, font atlases are rasterised on all cores, and building
  the impact material maps no longer searches every material for every pixel.
  Saved games and compiled scripts are unchanged. The pause between the
  loading screen and the level (200-380 ms in single player, about 720 ms in
  multiplayer) is down to about 50 ms at most in single player and
  120-240 ms in multiplayer: the game no longer empties its memory working set
  after a load, the level's opening autosave is written in the background
  (`com_saveGameAutosaveOnWorker`), and the level's first view is drawn once,
  unseen, before the loading screen hands over (`com_loadingWarmFirstFrame`).
  `com_loadingFrameTrace 1`
  reports how smoothly each load presented; see
  [loading presentation](../loading-presentation.md).
- **Not in 0.14.1:** the experimental volumetric lighting
  (`r_rendererFroxelVolumetrics 1`) is now lit by the lights in view instead
  of a fixed glow. Each lamp, spotlight and the sun lights the haze with its
  own colour and shape, and with shadow maps on (the Quality and Ultra
  presets) its beams stop at whatever casts its shadows. Glass, smoke, fire and
  other see-through effects now sit in front of the haze. It works on OpenGL
  and Vulkan, stays off by default and changes nothing while off. New settings
  tune its brightness, sunlight, resolution and the lights with stencil
  shadows; `rendererVolumetricStatus` reports what it drew. See
  [advanced screen-space lighting](../../user/advanced-screen-space-lighting.md#volumetric-lighting).
- **Not in 0.15.0:** with the experimental volumetric lighting on, the fog
  patches in Quake 4's levels now catch the light. A lamp shining into mist
  glows in it and casts its shafts and shadows through it, in the fog's own
  colour, while the fog itself looks as it always did. Rooms no longer wash
  out either: each light's haze levels off instead of piling up, and
  shadowless fill lights add only a faint lift, so the milky wall some large
  rooms turned into is gone and the beams stay. `r_volumetricLightLimit`,
  `r_volumetricFillLimit`, `r_volumetricFogVolumes` and
  `r_volumetricFogIntensity` tune or undo it.
- Changing texture quality no longer freezes the game. Lowering or raising
  texture detail on the Display page, with a Performance Preset or from the
  console used to reload every texture in one pause of 4 to 7 seconds in Air
  Defense 1, menus and fonts included. Only the textures the change affects
  reload now (318 of 1,942 for a normal-map change), a few each frame while you
  keep playing or browsing the menu, and the interface is never reloaded by
  it. A change made while a level loads also reaches the textures the load
  kept, such as the interface and your own models, which used to keep the old
  setting until the renderer restarted. `image_reloadFrameMsec 0` brings back
  the single pause. Textures decoded from their sources (precompressed textures
  off, or textures built from several images) are decoded and compressed on
  two background threads, with exactly the same result; `image_reloadWorkers 0`
  keeps that work on the main thread.
- The player guides and the package README are rewritten in plain language
  and corrected against 0.14.1. Menu paths name the new interface's tabs,
  several wrong defaults and menu routes are fixed, anything newer than 0.14.1
  is marked **Not in 0.14.1**, and Getting Started explains how to capture a
  log file for a bug report.
- A new [multiplayer guide](../../user/multiplayer.md) is the place to start
  for online play: joining, bot matches, hosting, the game types, the in-match
  menu, match rules, spectating, voting and bot orders, with a list of every
  multiplayer guide by task. Each topic now lives in one guide.
- The game no longer crashes when it cannot write its log file. With logging
  on (`logFile 1` or `2`), a failed write to the log, for example on a full or
  disconnected drive, made openQ4 report the failure into the same log, fail
  again and repeat until it crashed with a stack overflow; one report caught
  it right after an Awakening level finished loading. Logging now stops for
  the rest of the session with one console message, and the game carries on.
- A level can no longer end with "cannot load collision model" during heavy
  effects. When a burst of effects filled the game's table of client-side
  effects and debris, a piece of debris that did not fit stopped the level
  with a fatal error; the second trench battle in Air Defense Trenches could
  trigger it. The piece is now skipped. This affects single-player and
  multiplayer game modules; replace both.
- On Linux, a long single-player session no longer grows the game's memory use
  with every level change. Memory the game had already freed stayed reserved,
  about 60 MB per level, so a session that visited many levels could use
  gigabytes more than it needed. It is now returned after each level loads,
  which takes a few hundredths of a second.
- Dedicated servers change maps faster: they no longer read every texture of
  the next map in the background only to discard it, about a quarter of each
  map load on stock multiplayer maps.
- Compiling a map with heavily subdivided patches, such as a reworked
  Air Defense 1 that previously took days, now finishes in minutes. Stock maps
  compile faster too, to identical output.
- A navigation file with damaged tactical data loads without those positions
  and a warning, instead of letting AI read past the end of the data.
- Temporal anti-aliasing no longer makes the 3D view tremble. With nothing
  moving, the whole picture used to shift by a fraction of a pixel every
  frame, at native resolution (`r_temporalAA 1`) and in the automatic
  upscaling the lower presets use. It now holds still, and is sharper too,
  because the same fault blurred it slightly every frame. Characters standing
  still also keep their smooth edges. Nothing to change.
- On Vulkan, temporal AA keeps working while a mirror, security-camera screen
  or refraction effect is in view; it used to switch off for those frames.
  Mirrors are also drawn without temporal AA's sub-pixel jitter.
- On Vulkan, a display that stops accepting frames no longer stalls the game
  for about half a minute per frame.
- Vulkan screenshots now show froxel fog, screen-space reflections and
  screen-space GI as displayed.
- Authored reflection probes (experimental, off by default) no longer hitch
  the game when they first come into view. Each probe is prepared in the
  background and appears a fraction of a second later; screenshots wait for
  it. `r_pbrProbeAsyncPrefilter 0` restores the old behaviour.
- A long multiplayer chat message with an icon in it no longer repeats the
  icon at the start of the next line when it wraps.
- On a first launch that starts a map from the command line or a shortcut
  (for example `+devmap`), the game goes straight to the map instead of
  sometimes opening the main menu first. The menu used to win on a slow first
  frame and loaded player models and crosshairs late.
- Demos recorded on servers without cheats can be paused, slowed and sped up
  again, and the playback timeline follows the position. Playback took over
  the server's cheat setting, which locked those controls.
- The bundled libraries are updated to their latest releases. SDL 3.4.18
  adds support for the Flydigi Apex 6 controller, stops the Keychron Q6
  System Control from appearing as a gamepad, and fixes a startup crash on
  PCs with a broken EZFRD64.DLL installed. The OpenXR loader 1.1.65 copes
  better with broken API-layer registry entries on Windows. The Vulkan
  headers and memory allocator, the shader compiler and the JSON parser
  are current too. Replace the whole package as usual.
- The experimental Android build now uses OpenAL Soft 1.25.2, the same audio
  library release as the desktop packages, built with the current Android
  NDK (r30).
- Experimental Android: you can now play holding the phone upright. Choose
  **Landscape and portrait** under **Screen orientation** on the Interface
  setup page; the game then turns with the device (unless Android's rotation
  lock is on) and keeps your match running. Upright, the touch controls gather
  in the band below the view, with movement on the left and fire, weapon,
  jump, crouch, zoom and reload on the right, and the Remastered HUD's
  readouts sit just above them. Landscape stays the default and is now held
  reliably: the engine's window could previously ask Android for every
  orientation.
- Multiplayer bots on Linux and macOS no longer risk a crash when a player
  slot is empty. The bot code checked for a missing player in a way those
  systems' compilers are allowed to skip.
- For modders: the `printEntityDef` console command now prints the entity
  definition's keys and values, not just where it was defined.
- For modders and server hosts: a mod with an incomplete `mod.json` is now
  ignored cleanly. The game runs normal openQ4 instead of falling back to
  retail-only content with missing text and menus. A server in that state
  also accepts players who don't have the mod.
- Connecting to a retail Quake 4 1.4.2 server now says why it cannot work:
  **Network protocol mismatch**, with both protocol versions. openQ4 used to
  stop with a misleading message about a missing `q4mp` mod. Retail players
  who try an openQ4 server are now told `server uses protocol 2.41` instead of
  waiting for an answer that never came.
- The LAN server list finds IPv6-only servers hosted on Windows. Those servers
  never heard the IPv6 scan, so only IPv4 or a typed address could reach them.

- The menu pointer reaches every edge of the screen again. Moving the mouse
  while a menu screen was still opening, or out past the edge of the window,
  could leave the pointer stopping short of the far edges until you swept it
  hard against the opposite side; it now catches up with the mouse on its
  next move.

- The Awakening's freeze gun now works on one-health enemies and respects boss
  invulnerability. Saving preserves frozen enemies and their shatter timer;
  thawing keeps the Pain Lord's enraged speed. Retch buffs survive chilling
  without duplicating or erasing ice effects.
- Cockpit missiles lock onto visible enemies within range, and distant targets
  no longer block closer valid ones. Rockets and markers use the intended aim
  points on large enemies. The Goob gun and Napalm Gun report their ammo-ready
  state correctly.

- openQ4 starts more than a second faster. It used to read the whole of its
  800 MB content pack at every launch to check that the pack was intact. It
  now remembers a pack that passed the check and reads it again only after the
  file changes, so a missing or modified pack is still refused. The first
  launch after installing or updating checks the packs as before. To check
  them at every launch, start openQ4 with `+set fs_cacheVerifiedPaks 0`.

- The multiplayer menu's Admin page now accepts the server's remote-console
  password: Accept checks it with the server and opens the admin controls
  instead of waiting with no answer. A wrong password returns to Join Team,
  as in Quake 4, and the Admin console now shows the server's replies. See
  [Server and Remote-Console Security](../../user/server-security.md#the-in-match-admin-page).

- Create Server's **Server Type** and **Dedicated** settings now take effect,
  as in the original game. **LAN** keeps your server off the Internet master
  servers and admits only players on your network. **Dedicated** hosts without
  you playing: the game window closes and the console window runs the server
  until you close it, and you can start openQ4 again to join it. See the
  [Server Setup Guide](../../user/server-setup.md#hosting-from-the-game).

- You can also start openQ4 as a dedicated server without opening the game,
  as you could the original: add `+set net_serverDedicated 1` to its command
  line, with `+spawnServer` to start serving at once. The console window runs
  the server, as with **Dedicated**.

- A server you host keeps the network address and port you set with
  `net_ip`, `net_ip6` and `net_port`. Starting a match reset them, so the next
  server you hosted, or a server reloading for an addon map, listened on every
  network interface and the default port.

- The classic end-of-match summary (with the retained menus off) marks your
  row with the orange corner marker, on its Scoreboard tab too, and tints the
  top three deathmatch players blue, red and yellow again, as the original game
  did. Its prompt names the key that takes you back on the device you last
  used, and Arena One Flag CTF, Clan Arena, Freeze Tag and Red Rover matches now
  fill its Scoreboard and Statistics tabs. The classic scoreboard greys out
  eliminated Tourney players again.

- On a full server the scoreboard no longer runs past its footer: hold it and
  scroll with the mouse wheel, your weapon-change buttons or the right stick,
  and a count shows how many players are further down. Weapon changes while
  you hold it work as before when everyone fits.

- **Your own body in VR.** Look down in the headset and you see a chest, legs
  and feet standing where you stand, and arms that run from your shoulders to
  your hands. Your body turns with your torso rather than your gun, and your
  knees bend when you duck or crouch. Your weapon hand stays on the gun's
  grip; your other hand follows its controller and goes back to the gun for
  the two-handed grip and for reloads. **Your Body** on the Virtual Reality
  settings tab chooses With Arms, Legs and Torso, or Off (`vr_body`). See the
  [VR guide](../../user/vr.md#your-body). It has only been checked on
  openQ4's simulated headset so far.

- VR: a gun in your hand is now hidden by whatever your hand is behind, such
  as a door frame, instead of being drawn over everything.

- VR: hold the weapon-hand stick in for a second to recentre, without a
  keyboard. openQ4 also recentres the first time your headset hands it the
  controllers and at the start of each level, and no longer learns your
  standing height from a headset that is still lying on the desk.

- VR: a level, a loaded save or a teleporter now leaves you facing the way
  the game intends. They used to point your gun that way instead, so a gun
  held at your side could start you facing a wall. A cinematic no longer
  leaves the world turned by however far your hand moved while it played.

- VR: snap and smooth turns pivot about your head, so a turn no longer slides
  your view sideways when you stand off centre.

- VR, Valve Index: weapons no longer switch, and the weapon wheel no longer
  opens, from simply holding the controllers; the grip now takes a squeeze.

- VR: when you aim with your head, shots leave from where your head is, so you
  can shoot over cover you have ducked behind. The comfort vignette stays in
  view while you zoom and no longer stays dark through a pause, the lightning
  gun and the gauntlet vibrate in your hand, the flashlight follows the gun
  smoothly at high refresh rates, and in single player the laser dot stays as
  a pointer while your weapon is put away.

- VR: the controllers no longer stay "held" if the headset's software stops
  the session in the same moment it takes them away, which could leave you
  running or firing.

- VR now runs on the Vulkan renderer too. The OpenXR runtime creates the
  renderer's device on the GPU your headset uses, and the headset keeps
  rendering while the desktop window is minimized or covered. On a Linux
  Wayland desktop, OpenGL VR binds through EGL where the runtime supports it.

- Standing and seated VR play spaces (**Play Space** in the Virtual Reality
  tab, `vr_playSpace`). Standing play measures your height from the floor, so
  recentering while you crouch or sit no longer shifts your standing height;
  `vr_calibrateHeight` measures it again. Seated play measures from where you
  recentered, as before. Automatic picks standing when your headset knows the
  floor.

- In single player, door panels, lift calls and other screens in the world
  answer the VR weapon hand where it points, with their cursor where the laser
  meets them.

- Temporal anti-aliasing in VR: set `r_temporalAA 1` and each eye smooths its
  edges from its own previous frames, in single player and multiplayer, on
  OpenGL and Vulkan. A fast head turn starts afresh instead of smearing. The
  automatic setting still leaves it off in VR.

- On Vulkan, the sky and distant scenery behind a level (its portal sky) no
  longer go missing from the left eye in VR.

- The tabs at the top of the settings pages respond to the mouse and the VR
  pointer again; clicking one used to do nothing. In VR, the weapon-hand and
  off-hand grips also step between tabs.

- VR settings have their own section in Settings > Game Options, so you can
  switch VR on and set aiming, turning, movement, the laser sight,
  vibration, the two-handed grip, the comfort vignette and physical
  crouching from the menu,
  including by pointing at it in the headset.

- The Section selector at the top of Game Options and the display settings
  now works with the mouse: clicking it used to snap back without moving.

- New experimental OpenXR VR mode for Windows and Linux. Each eye renders with
  the headset's own lens projection, and controllers use the gamepad bindings,
  so rebinding works as usual. A laser dot (`vr_aimLaser`, with an optional
  beam) marks where controller-aimed shots land, at the target's real depth,
  and the controllers vibrate on each shot and hit (`vr_hapticStrength`).
  Each weapon is held by its own grip at full size with its barrel along the
  controller's aim; `vr_weaponOffsetX/Y/Z` and `vr_weaponPitch` now default to
  0 and only fine-tune that hold. Squeezing the off-hand grip on the gun's
  foregrip holds it in both hands (`vr_twoHanded`); anywhere else that grip
  still opens the weapon wheel. A comfort vignette (`vr_comfortVignette`)
  darkens the edges of each eye during stick movement and smooth turning,
  never for real steps about the room. Zooming a scoped weapon magnifies the
  view by the scope's own amount, with the laser dot as the crosshair.
  Crouching in your room crouches your character (`vr_physicalCrouch`)
  without lowering your view twice. In single player the hovertank, the
  walker and the mounted guns surround you in stereo too
  (`vr_vehicleStereo`): you sit where the turret turns, it turns where you
  look, and the trigger fires. Scripted rides, from the tram's rear gun to
  the drop pods, carry you in stereo as well, with the horizon kept level.
  In menus the weapon-hand controller points and clicks. Temporal anti-aliasing and dynamic resolution switch off while VR
  presents. `vr_status`, `vr_recenter` and `vr_restart` help with setup, and the
  desktop window mirrors the left eye by default.

- Headless and hidden-window launches no longer display the startup splash screen.

- Hidden-window Vulkan runs (`r_hiddenWindow 1`), such as automated
  screenshot captures, no longer slow to about a frame a second while the
  display is off or the PC is in standby. They now render offscreen at an even
  frame rate. Visible windows are unchanged.

- Temporal anti-aliasing was reworked. Animated characters and your weapon are
  now tracked exactly, like doors and lifts already were, so they keep their
  anti-aliasing while they move. Smoke, sparks, screens and mirrors only affect the pixels
  they cover, where before one visible effect could switch history off for the
  whole view. Edges are steadier, old frames are resampled more sharply, and
  `r_temporalAASharpness` (0.5) sharpens the final image. `r_temporalAA 2`, the
  new default, uses it only to upscale scenes rendered below native resolution.

- The experimental GPU skinning (`r_gpuSkinning 1`) now saves the CPU work it
  replaces on Vulkan, instead of also deriving every animated model's normals on
  the CPU. Effects that inflate a GPU-skinned model, such as power-up shells, now
  expand along its real surface. It stays off by default: Quake 4's own models
  are light enough that the CPU skins them in a few microseconds per frame.

- On Vulkan, the driver's compiled pipelines are now saved before every map
  load, not only when you quit, so a crash no longer discards what earlier maps
  compiled. `gfxInfo` reports how many pipelines were created and how long they
  took.

- Maps load faster on Windows: about 9% faster for Air Defense 1 on the test
  machine (14.3 s to 13.0 s). Looking up a file no longer tries to open it in
  every empty mod and install folder first, which happened about 60,000 times
  per load, and checking whether an image is up to date no longer opens it
  inside its pk4.

- Maps load faster again, on every platform: about 15% faster for Air Defense
  1 with OpenGL on the test machine (12.4 s to 10.6 s), and about 3 s faster
  with Vulkan. openQ4 fingerprints every texture it loads, and now does it with
  the processor's SHA instructions, which every AMD Ryzen, Intel Core
  processors from the 11th generation on and every Apple Silicon Mac have.
  Other processors get a faster fallback too.

- With OpenGL, maps load about 7% faster still: each compressed texture is now
  set up on the graphics card once instead of being sent to the driver twice.

- Maps load about 2 seconds faster again on the test machine (Air Defense 1),
  with OpenGL and Vulkan: while one texture uploads, openQ4 now unpacks and
  checks the next ones on other processor cores. `image_prefetchLevelImages 0`
  switches this off.

- A map no longer fails just as it finishes loading, sending you back to the
  menu with "UnCrop: currentRenderCrop < 1". It happened only now and then,
  mostly with `developer 1` or `fs_debug 1` set, such as while baking light grids.

- Local builds correctly refresh engine/game interfaces after in-tree source
  updates, preventing incompatible modules from surviving an incremental build.

- Existing baked map lighting remains compatible with the updated image loader.
  Older generated texture caches are rebuilt automatically when needed.

- Light grids baked with `bakeLightGrids` now come out right at any window
  size. Before, only a 640x480 window baked correctly: in any other window each
  probe recorded a magnified corner of its surroundings, so its baked indirect
  light could come from the wrong direction. Re-bake maps you baked yourself to
  pick up the fix.

- Baking light grids no longer runs out of memory on large maps such as Air
  Defense Trenches: memory used to grow with every probe face the bake
  captured. Re-baking a map that already ships a light grid now builds every
  bounce, and the pack it writes, from the new bake instead of the bundled
  grid, and the bake says when the bundled copy will still load first.

- Maps whose curved surfaces use fine explicit subdivision no longer compile
  into millions of invisible triangles. The map compiler kept splitting
  zero-width slivers, which made a modified Hub 2 too large to load
  ([#181](https://github.com/themuffinator/openQ4/issues/181)); it now builds
  in about two minutes and plays. Recompile affected maps.

- Very detailed surfaces in custom maps and models now keep their whole
  shadow outline. The renderer used to stop at 65,536 shadow edges per surface
  and drop the rest, so such surfaces could cast broken stencil shadows. No
  stock map or model came near that limit.

- With the experimental `com_levelLoadModernization 1`, map and model caches
  now come out the same on every load and match a load from the original files.
  Caches from earlier versions are rebuilt the first time each map loads.

- The experimental SYSTEM page adds precise window and custom fullscreen sizes.
  Invalid values stay editable, and unsupported display combinations cannot be
  applied. Enlarged labels and validation messages keep the focused value
  visible. Window resizing uses Keep/Revert confirmation.

- The experimental modern SYSTEM page adds fullscreen, borderless, fullscreen
  policy and MSAA controls with Apply/Keep/Revert confirmation. MSAA changes
  through this page currently require an OpenGL backend.
  Slow video reloads now receive their full presentation wait before
  confirmation or recovery can time out.

- Enlarged SYSTEM brightness and ambient-light fields keep their full numeric
  values visible when focused. Slider tracks stay centered beside the values.

- Text in the experimental modern UI now rasterizes at its displayed size,
  improving enlarged text and fractional UI scaling. Cached glyphs stay stable
  across views and rebuild after language or video changes.

- The experimental modern UI supports larger text independently of its framing.
  Set `ui_retainedTextScale` from `1` to `2`; the default is `1`. SYSTEM fields
  and dialogs grow with text, long messages scroll while actions stay visible,
  and translated dropdowns remeasure after widening. Changing status messages
  keep the active control visible while preserving deliberate scrolling.
  SYSTEM offers UI scale (75–200%), text size (100–200%) and Reset UI sizes.
  Apply saves both preferences; Discard keeps their previous values. Large sizes
  fit the window to keep reset and essential actions reachable.

- Modern SYSTEM settings show the correct localized status and error messages,
  including Ready, unsaved changes and pending confirmation.

- The experimental modern UI now respects transparent cutouts when selecting
  controls and scrolling panels. Fully masked panels no longer retain keyboard
  focus; partly transparent controls and drags started in visible regions remain
  usable.

- Improved Vulkan startup on systems with multiple GPUs: automatic
  selection now skips adapters missing required rendering or presentation
  capabilities. The preliminary startup check handles changing device lists
  and preserves explicit GPU choices when the chosen adapter is unavailable.
- Vulkan now starts on your next compatible GPU when the first one fails to
  create its device or resources, instead of dropping back to OpenGL. A GPU you
  chose with `r_vkDevice` is still never swapped for another one.
- Vulkan screenshots and environment captures no longer save a blank, cleared
  or garbled image when a capture fails or the window changes size mid-capture;
  the game reports the failure and writes nothing.
- Mods with many ARB material programs no longer stop the game on Vulkan
  when the program table fills; the extra effects are skipped with a warning.
  Custom shader effects that cannot run are now reported once with the reason,
  and live shader editing no longer runs out of room after many edits.
- Vulkan timing traces now help distinguish rendering work from waits when
  diagnosing stutters. Performance qualification remains in progress.
- Storage1 performance tests now distinguish the opening sequence from a
  settled gameplay view, helping avoid misleading renderer comparisons.
- Improved point-light shadow-edge consistency in Vulkan at
  native rendering resolution. Broader shadow compatibility remains in testing.
- Vulkan can now render an initial subset of custom GLSL material
  effects, including texture sampling, material colors, vertex movement and
  per-light effects with stencil shadows. Supported effects can also override
  stock shader names. Broader shader compatibility and complete rendering
  qualification remain in development.
- Material authors can reload supported GLSL effects with `reloadGLSLprograms`
  on OpenGL and Vulkan, including after repairing a broken shader. The existing
  `reloadARBprograms` command now reloads GLSL material effects too.
- On OpenGL, materials that use the same GLSL effect now share one compiled
  program instead of compiling a copy each as they first come into view (a
  level whose 300 materials use one effect now compiles it once, not 300
  times). A draw also skips re-sending effect settings that are unchanged since
  the last draw with that program.
  `listGLSLPrograms` lists the shared programs; `r_glslSharePrograms 0` and
  `r_glslSkipRedundantUniforms 0` restore the old behaviour for comparison.
- The Vulkan renderer now carries on when the graphics driver resets during
  play: the renderer restarts itself (up to three times per session) instead of
  leaving a frozen window. A lost window surface is rebuilt in place, a display
  change that removes your chosen vsync mode no longer stops presentation, and
  changing shadow quality mid-game is safe.
- The Vulkan renderer runs mods' ARB assembly material effects, matching
  OpenGL, and custom GLSL effects that sample rendered textures now draw them
  the right way up. Vulkan also gains `r_showShadows`, `r_enhancedMaterials`,
  and the sharpened and nearest-neighbour `r_resolutionScaleMode` upscales, and
  its `benchmark` timings now include the GPU's work, as OpenGL's do.
- The Vulkan renderer now draws OpenGL's colored translucent shadows
  (`r_shadowMapTranslucentMoments 1`), so glass-like and other blended
  surfaces tint the light that passes through them.
- Fixed Vulkan MSAA on GPUs that cannot move their sample
  positions, such as Intel integrated graphics: they now keep their own
  standard pattern instead of relying on a feature they lack.
- Fixed Vulkan shadow maps with MSAA reading the wrong image when an object
  moves through a light whose shadow is cached. Graphics-driver validation
  reported this as an error.
- On Vulkan, Brightness (`r_brightness`) and `r_gamma` now change the picture
  by the same amount as on OpenGL, across gameplay, the HUD, menus and
  screenshots.
- `r_resolutionScaleMode 2` (sharpened) and `3` (nearest-neighbour, a crisp
  pixelated look) now change the picture in the single-player campaign whenever
  Resolution Scale is below 100%, on OpenGL and Vulkan, with or without MSAA and
  SMAA and while the weapon wheel blurs the scene. Before, the campaign always
  used mode `1`'s smooth upscale whatever the setting. OpenGL multiplayer gains
  mode `3` as well.
- Fixed missing surface normals and tangents in ordinary OpenGL custom GLSL
  stages, which could make direction-dependent effects appear flat.
- Characters and weapons converted by the opt-in `r_convertMD5toMD5R` now
  animate, light and cast shadows like the original models on OpenGL, instead
  of drawing as black shapes with no shadows. Earlier conversions are rebuilt
  automatically the first time they load.
- Turning on the opt-in `r_convertStaticToMD5R` no longer crashes OpenGL as
  soon as the map appears, and converted props no longer light their
  two-sided surfaces twice. Converted static models now look like the
  originals on OpenGL and Vulkan.
- Vulkan now keeps explicitly selected linear/nearest texture filtering stable
  across image reloads. Custom lighting also retains solid surface coverage
  when it uses the standard vertex transform.
- Fixed an OpenGL texture-binding conflict between material rendering and
  projected shadow maps.
- Fixed large, wrong shadows on walls and ceilings lit by projected lights,
  such as the flashlight, in the experimental OpenGL PBR preview with shadow
  maps on. Since the softer shadow filter became the default, the preview
  spread these shadows so widely that surfaces nothing blocked turned dark.
- On OpenGL, shadows from projected lights no longer shift slightly when a
  light's shadow map is redrawn, and the shadow cache keeps room for more
  lights.
- Walls and floors lit at a shallow angle by a projected light, such as the
  flashlight, no longer show speckled shadow "acne" with shadow maps on (the
  **Quality** and **Ultra** presets), on OpenGL and Vulkan. Shadows still meet
  the objects that cast them.
- Added an experimental level editor. Run `editorExperimental` to edit Quake 4
  maps: brushes, patches and entities in 3D and top, front and side views,
  with docked panels, typed properties, validation, layers, groups, prefabs,
  sandboxed builds and play tests. Brushes and patches keep their exact source
  text until you change them. The legacy Radiant editor and its command are
  retained for legacy tool builds. Update the bundled data along with the
  engine to receive the editor interface and its translations.
- Compiling a map that leaks no longer aborts with "Couldn't open ... .lin"
  when the map's folder does not exist beside the engine; the leak trail is
  written beside the compiled map.
- Fixed vertically flipped Vulkan scenes when presenting a reduced-resolution
  render texture through an ordinary material, including PBR with bloom and HDR.
- Fixed upside-down Vulkan gameplay with SMAA enabled, including PBR scenes.
  Graphics diagnostics also recognize Vulkan's native SMAA support correctly.
- Fixed color-edge artifacts from multisample rounding when Vulkan combines
  8x MSAA with SMAA.
- Fixed over-bright classic Vulkan materials and cutouts that became opaque
  with large color values. HDR vertex-color brightness and PBR emission retain
  their intended range.
- Imported ASE models with vertex colors now have consistent opacity instead
  of depending on an unset alpha value, on both OpenGL and Vulkan.
- Fixed skipped Vulkan rendering immediately after reloading large texture sets.
- Vulkan multisample edges now follow OpenGL's standard sampling convention on
  supported GPUs, including HDR scenes. Other GPUs retain their native MSAA.
- Fixed dark multisample edges around bright materials in eligible Vulkan PBR
  previews with HDR tone mapping off, while preserving classic material colors.
- Fixed darkening during multisample resolve in supersampled Vulkan PBR previews, including
  bright materials with 8x MSAA and SMAA.
- OpenGL PBR previews now preserve authored fog and blend lights with HDR tone
  mapping off, including material diagnostic views and transparent surfaces.
- Supersampled OpenGL PBR scenes now retain the requested MSAA. Repeated
  resolution changes no longer exhaust the render-target cache and make PBR
  fall back to classic rendering.
- Reduced-resolution and supersampled OpenGL PBR scenes now use consistent
  lighting and post-processing sizes, matching the tested Vulkan HDR scenes.
- OpenGL HDR now preserves bright emission and faint transparent colors through
  the game's scene buffers, including with MSAA. Update the bundled game modules
  together with the renderer to receive this fix.

- Improved the experimental OpenGL PBR preview with filtered reflections, diffuse environment lighting, stable material colors and highlights, HDR tone mapping, current moving shadows and working MSAA cutout coverage.
- Rough PBR metals now keep their full brightness instead of losing up to two
  thirds of their reflected light. PBR ambient occlusion now also darkens
  authored ambient lights. Smooth surfaces seen head-on keep their
  reflections, bright occluded colors no longer turn muddy, and reflections a
  normal map would bend below the surface fade out. This applies on OpenGL and
  Vulkan.
- PBR materials now match the brightness of the map's own lighting. A PBR
  surface under a classic light shows the brightness the level designer
  balanced, where it previously showed about a fifth of it, and several lights
  add up exactly as they do on classic surfaces. With HDR tone mapping on, PBR
  surfaces now share the classic tone curve, so turning PBR on never changes
  how stock surfaces look. The former linear PBR scene, which presented the
  whole view through the PBR filmic curve, is now the developer setting
  `r_pbrLinearScene`. This applies on OpenGL and Vulkan.
- PBR materials now render on the default OpenGL renderer in ordinary
  gameplay. Each PBR surface is drawn by the regular light loop with every
  light's own shadows, where previously the whole frame had to qualify for an
  experimental path that any weapon, stock material, ambient light or stencil
  shadow ruled out. Translucent PBR materials blend through their alpha as on
  Vulkan. `r_glPBR 0` returns OpenGL to the classic stages.
- Normal-mapped PBR surfaces no longer show black pixels along their edges,
  on OpenGL and Vulkan.
- PBR surfaces now take their indirect light from the map. A level's ambient
  lights reach PBR reflections as well as diffuse light, so metals reflect a
  room's ambient light instead of turning black, and PBR surfaces no longer
  glow in dark interiors from a built-in studio sky (now the developer setting
  `r_pbrAnalyticEnvironment`). Maps with a baked light grid now light PBR
  surfaces with it on both OpenGL and Vulkan, so metals no longer pick up the
  grid's diffuse glow. Material AO darkens all of this indirect light.
- PBR materials are now on by default, so maps and mods that ship them render
  them without any setup. Stock content has no PBR materials and looks exactly
  as before; a frame without one does no PBR work at all. A profile saved with
  the old default switches PBR on once; set `r_pbrMaterials 0` to keep a
  mod's classic look. Authored reflection probes stay opt-in
  (`r_rendererReflectionProbes 1`).
- With SSAO on, PBR surfaces now darken only their bounced light in corners
  and crevices: direct light and highlights stay bright, and SSAO no longer
  doubles the darkening a material's own AO already describes. Classic
  surfaces look exactly as before. This applies on OpenGL and Vulkan.
- On OpenGL, PBR materials on models converted with the opt-in
  `r_convertMD5toMD5R` now render as PBR, as they already did on Vulkan,
  instead of falling back to their classic stages.
- Reflection probes can now be boxes. Add `boxParallax` to a probe's
  `openQ4SpecularProbe` block, and its reflections line up with the room's
  walls as you move, instead of sliding along with you. A box probe can be
  longer along one axis than another.
- Mappers can capture reflection probes in the game: `bakeReflectionProbes`
  renders every probe of the loaded map from where it stands, saves the
  faces its `cubeMap` names to your save folder and shows the result at
  once. Ship the saved faces with your map. See the
  [PBR materials guide](../../user/pbr-materials.md).
- `envshot` now captures the whole view at every window size; outside
  640x480 it used to save a cropped corner.
- With the experimental modern visible renderer, SSAO now also darkens only
  the bounced light of PBR surfaces.
- On a Mac's OpenGL renderer, which cannot run the PBR shaders, PBR
  materials now keep their classic look instead of rendering without their
  bounced light and printing shader errors.
- PBR materials have now been checked on Intel graphics and with Linux's Mesa
  software renderers as well as on NVIDIA, on both OpenGL and Vulkan.
- Repeated console `script` commands now execute correctly instead of silently skipping commands after the first.
- GPU-skinned models now remain visible when animation is paused and retain correct culling bounds after deformation, preventing disappearing or clipped meshes.
- The stock HUD now remains visible over experimental PBR scenes and keeps its colors when scene exposure changes. Environment lighting also stays active when the last direct light is switched off.
- Fog and blend lights now compose with eligible HDR PBR scenes, preserving reflections, emissive materials and transparency. Unsupported scenes keep the compatibility renderer.
- Eligible HDR PBR materials now receive baked area lighting with correct metallic and occlusion response while retaining their reflections. Existing light-grid assets remain compatible.
- Simple classic bump, diffuse and specular materials can now share eligible HDR PBR scenes while preserving their authored lighting. Unsupported combinations retain the compatibility renderer.
- Fixed a crash when returning to shadowed classic rendering after a video restart and window resize. Renderer diagnostics now report native MSAA correctly when a modern frame falls back.
- Switching shadows off now restores experimental PBR lighting consistently, including after a video restart.
- Experimental Vulkan rendering now survives a screenshot immediately followed by a window resize/restart, and multiplayer scenes honor 4x MSAA through HDR and temporal-AA toggles.
- `screenshot linear` now exports eligible Vulkan HDR scenes (developer setting `r_pbrLinearScene 1`) for material debugging, preserving bright lighting before exposure and tone mapping. Unavailable scenes are rejected instead of producing an old capture.
- Modders can inspect individual RGBA8 render textures with `screenshot image`
  on OpenGL and Vulkan, helping locate material and post-processing problems
  without changing the displayed scene.
- Scalable HUD, menu and console fonts now retain their glyphs when images are reloaded, including across video restarts on Vulkan and OpenGL.
- Experimental Vulkan temporal AA now tracks eligible moving rigid objects using their previous transforms. Unsupported geometry continues to reject temporal history conservatively.
- Optional HDR tone mapping now retains detail in bright textures. Vulkan also preserves the sky's colors and cloud detail when exposure changes, matching OpenGL's treatment of the backdrop.
- Experimental Vulkan PBR direct lighting now supports scalar and separate-map materials and all supported normal-map encodings, with tested point/projected shadows and safe classic fallback for unsupported materials.
- Matching Vulkan PBR cutouts preserve their holes and multisample coverage. Emissive materials now glow consistently without direct lights, retain faint channels at extreme brightness, and avoid being added again for every light. Experimental Vulkan also draws see-through PBR materials itself now, blending them in the right order with the lighting they receive; a shadow-casting light over a see-through surface keeps the compatibility path.
- Fixed missing coverage on strongly minified Vulkan PBR cutout textures by using the material's own albedo for its depth mask. Broader multisample edge differences remain under investigation.
- Fixed unintended holes in fully opaque Vulkan PBR texels when a material's
  alpha cutoff is exactly 1.0. Image reloads and video restarts preserve the fix.
- Reduced Vulkan PBR cutout edge differences by correcting offscreen framebuffer
  orientation through depth sampling and presentation. Some filtered edges and
  baked-lighting comparisons still differ.
- Fixed a bright edge artifact in Vulkan PBR previews at 125% resolution with
  8x MSAA, without changing the scene's intended brightness.
- Experimental Vulkan PBR now supports filtered environment reflections and diffuse lighting, including on see-through materials when direct lights are off. Authored reflection probes have passed local LDR checks with and without MSAA, and the default light-grid setting now preserves environment lighting on maps without baked grids. Broader material and hardware qualification remain in progress. Vulkan remains opt-in.
- Eligible Vulkan HDR scenes now receive baked area lighting with metallic and occlusion response while keeping their reflections. Image reloads and video restarts restore that lighting.
- See-through Vulkan PBR materials now keep consistent opacity when a light covers only part of them. Objects using the same model also keep their own lighting instead of borrowing another object's highlights.
- Crowded see-through Vulkan PBR scenes now fall back consistently when their temporary draw capacity is exceeded, avoiding mixed lighting and transparency paths.
- See-through Vulkan PBR materials now retain their lighting when fog is present.
- See-through Vulkan PBR scenes now recover consistently when rendering resources cannot be prepared, preserving classic lighting and opacity until native rendering is ready again.
- Ambient lights now respect Vulkan PBR metallic materials and transparent opacity, preventing the extra diffuse glow caused by classic lighting being added to those surfaces.
- Eligible Vulkan PBR scenes now retain correct HDR brightness through fog and transparency, including with 4x MSAA. Bloom and automatic exposure use the same linear lighting, and exposure history resets when a scene changes rendering paths. Broader material, baked-lighting and post-effect combinations remain experimental.
- Vulkan PBR material views now show albedo, normals, metallic, roughness, occlusion and ownership without requiring a direct light. Emissive materials keep their glow view, and transparent diagnostics retain their opacity. Broader diagnostic qualification continues.
- Improved Vulkan texture-upload reliability: malformed regions are rejected safely, and the smallest compressed cubemap mips upload at their correct size.
- Reloading images now preserves render-target dimensions and formats, fixing a black scene after image reload with MSAA enabled. Vulkan PBR cutout edges also use footprint-filtered alpha coverage.
- Native Vulkan PBR now filters narrow specular highlights using surface curvature and normal-map variation. Constant shading normals and fully rough materials keep their original appearance.
- Improved bot recovery from stalled routes and stopped bots pursuing pickups they no longer need. Collecting their own item no longer triggers a stolen-item reaction.
- Bots no longer walk across jump pads or into teleporters by accident, stop at the edge of a drop, or keep heading for a corner on a floor they have been knocked off. They know every place a jump pad can land them and steer in the air like a player to get there, including the ledge beside a launch shaft. They also leave alone the pads that would only bounce them in place, and hop onto a ledge they cannot step up instead of pushing against it. Route failures fell from about one search in ten to about one in fifty on q4dm5, and getting stuck from about fifteen times a minute to two.
- Bots plan each move on a navigation map that knows about kill volumes, lava, crushers and trapdoors, running jumps across gaps, and long drops with their fall damage. They choose goals by the real route length, so a bot directly above an item no longer counts it as close.
- Bots check the complete flight and touchdown before choosing a jump, rejecting narrow lower ledges that their running momentum would carry them past.
- Bots hear weapons, footsteps and pickups, learn when the items they see taken come back, break off fights they are losing, pick up a real weapon first when they only have the machinegun, buy gear in buying modes, and dodge rockets fired from any direction. A bot in a firefight no longer abandons the flag it was heading for.
- In team games, team chat gives your bots orders: follow, defend, hold here, attack, or dismissed. Ordered bots answer in team chat, and their team-mates share the remaining roles around them.
- Bot decisions cost far less: goal choices search a few hundred places instead of a third of the map, and bots no longer count other players as walls when they plan.
- Stopped bot-only network message queues filling during combat, eliminating repeated overflow warnings and unnecessary visibility work. Spectators following bots and demo recordings still receive combat feedback; unreliable broadcasts now reach their intended human recipients.
- Bots now use their last sighting when choosing a weapon for a hidden enemy, and stop adjusting combat movement to that enemy's unseen position. Projectile threat detection includes explosion reach, including resting grenades.
- Joining a team from the multiplayer menu's Match Control now moves you to that team. When Auto Balance Teams refuses because that team has too many players, Match Control says so, instead of reporting the change as made while you stayed on your old team.
- Added complete German translations for bundled menu and gameplay text, with umlauts and sharp s supported by the existing fonts.
- Changing language now refreshes cached menu labels immediately and keeps the menu visible.
- The language you choose in Settings is kept when your game data comes from a GOG installer. Extracted GOG data can include a `q4base/autoexec.cfg` that switched the game back to French at every launch; it now sets only the first launch's language. Thanks to tomkidd for finding the cause.
- Improved Vulkan render-target compatibility: cube faces, depth-only targets and multiple color buffers now render and capture correctly, including resizing and multisample resolves. Heavy render-target resizing also avoids releasing images before the GPU has finished with them.
- If Vulkan cannot create its window, surface, swapchain or startup resources, openQ4 now continues with OpenGL in the same launch. Your Vulkan preference is kept for the next launch, and the log retains the recovery reason.
- Looping effect sounds, such as crackling electrical arcs, no longer play an extra copy each time you load a saved game.
- Bullet impacts, ricochets and explosions play their full range of sounds again, as in the original game, instead of repeating the same one every time. Thanks to Emile Belanger for finding this.
- Headphones and stereo speakers no longer get a 5.1 mix folded down to two channels. openQ4 now follows your audio device's own speaker layout, so headphones get stereo with OpenAL Soft's 3D headphone audio where the system reports headphones, and 5.1 or 7.1 systems get all their channels. **Surround Speakers** in the Audio settings now offers **Auto**, **Off** and **On**.
- Radio chatter plays at the original game's level instead of noticeably quieter, and world sounds fade with distance as they did in the original game instead of dropping away sooner.
- Sounds right next to you surround you instead of snapping from ear to ear as you turn, and your own footsteps, weapons and the announcer play evenly instead of from straight ahead.
- Music and other stereo sounds keep their full width and level with 3D headphone audio on, instead of being narrowed and turned down by it.
- Turning **Headphone HRTF** off now works. Unplugging a headset or switching audio devices keeps music and ambience playing, with your speaker and HRTF settings intact.
- Cleaner high frequencies, because most of Quake 4's sounds are recorded at 22 kHz and are now upsampled with a sinc filter. Loud firefights compress instead of clipping, and distant sounds lose a little treble, as the original game's room presets specify.
- Explosions and heavy machinery shake the camera at their intended strength and distance, fixing excessive shaking in Air Defense. Controller rumble follows each sound's loudness.
- Sounds that maps set louder than normal play at their intended volume again, and voice lines from map speakers sit at the original game's level instead of 3.7 dB louder.
- Fixed sounds occasionally playing silently after a scripted fade elsewhere in the level, dialogue being cut off while the weapon wheel slows time (music now keeps its tempo there), dialogue carrying on aloud while the game is in the background, sounds that play everywhere cutting out far from their source, and footsteps repeating the same step twice in a row.
- Levels load faster: sounds now decode on background threads while the rest of the level loads, cutting the sound share of loading Air Defense from about a second to about a quarter of that.
- Sound memory no longer grows with every level you play: sounds a new level does not use are freed, so two levels in a row hold about 120 MB instead of 230 MB, and sounds load without an extra copy.
- A damaged sound file is reported in the log instead of playing a beep, ending the game or playing as noise.
- In The Awakening's first mission, aiming at Navajas no longer names him
  "PFC Darnell", and he no longer wears Darnell's face.
- The Awakening's speeder bike now handles as the expansion intended. It reaches
  racing speed instead of crawling, a held turn stays steady instead of spinning
  faster and faster, the bike stops turning as soon as you let go, and it holds
  itself off walls and tunnel ceilings. Games saved on the bike pick up the fix
  when you load them.
- The Awakening's final battle plays as designed. The Valkaryne docks behind the
  Makron sphere's shields and fires death-ray volleys you can take cover from,
  then fights you on foot once you destroy the sphere.
- The Awakening's enemies fight as designed. The beach's death-ray turret no
  longer shoots at you, Pain Lord headshots count, elite grunts pull you in with
  a gravity well, elite gunners spray their fire, tactical elites throw grenades,
  and the Retches on two levels that never moved now walk.
- The Awakening's goob gun throws its burst of globs and shows its flamethrower
  flash, and its burns stack only up to a limit. The dropship and MCC cannons
  protect their gunner, freeze during the scripted ammo jam and recentre when you
  leave, and the race track's rough edges slow your bike.
- The Awakening's race clock now counts down on your speeder bike's display, the
  bike's dashboard shows your speed, and the MCC's health shows on the MCC
  cannon's. Strogg fighters bank into their turns, the cannons' pulse barrels
  kick back with every shot and fold away while you use the missiles (which keep
  reloading meanwhile), and the crosshair shows when a marine is too busy to
  talk. See [The Awakening on openQ4](../../user/awakening.md) for everything
  openQ4 changes in the campaign.
- Effects and materials that name a table the game never shipped now run at full strength, as in the original game. This restores full-size blood bursts.
- Overlapping see-through effects now draw farthest first, as in the original game.
- Napalm impacts now match the original game, which places part of the flame column far from the impact.
- Modders can again use `bseStats` and `bseLog` to list effect statistics and how often each effect has played.
- A config file that runs itself, or a `vstr` that runs itself without a `wait`, no longer freezes the game. openQ4 stops after 65,536 commands in a row and says so in the console.
- If your settings cannot be saved, for example because the drive is full or read-only, openQ4 warns once and tries again every few seconds instead of on every frame.
- Damaged or hand-edited bot navigation (`.aas`) files, map export blocks, materials and menu scripts that loop on themselves are now refused with a warning instead of crashing or hanging the game.
- The Vulkan renderer no longer starts drawing a frame into an image the display may still be showing, which could cause rare flicker or tearing on some drivers.
- A brush model that meets its room along only one face, such as a pane or a floor built into the surrounding wall, is now drawn. It used to be left out of every room, so it was invisible though it still blocked you. From openPR06, thanks to Zekken01.
