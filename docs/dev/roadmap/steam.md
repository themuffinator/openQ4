# Steam integration

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [platform support](../platform-support.md), [Deck QA](../steam-deck-qa.md),
`src/framework/FileSystem.cpp` (Steam library discovery), the MP join screen and
server browser under the retained UI.

Requested 3 November 2026. Many players own Quake 4 on Steam and run openQ4 with
the Steam client open, including on Steam Deck. Today openQ4 uses Steam only to
find the installed game files; it has no Steamworks code. This work makes Steam's
social features work for openQ4 players: friends see what they are playing and
can join them in one click, invites arrive in the game, and the Deck's keyboard,
overlay, screenshots and recordings behave as they do for native Steam games.
Every item honors five product rules:

1. **Seamless when detected, invisible when not.** The integration activates
   only when a running Steam client and the Steam API are found at startup. When
   either is missing, offline or fails to initialize, openQ4 behaves exactly as
   it does today: no error dialog, no missing-library failure, no Steam-only UI
   rows, and a single informational log line. GOG, retail-disc, Android and
   assetless dedicated installs never depend on it.
2. **One option.** An archived CVar (proposed `com_steamIntegration`, default
   `1`, beside the existing `com_steamDeck*` CVars) with one localized Settings
   row turns it all off. Presence privacy is the only sub-option a player sees.
   Dedicated servers never load the Steam API.
3. **No gameplay coupling.** Steam never changes simulation, network protocol,
   pure checks, saves or demos. Callbacks run on the main thread at a fixed point
   in the frame, and a missing or hung Steam client cannot stall a frame.
4. **Privacy first.** Presence never publishes server passwords, rcon details or
   private LAN addresses to anyone except a friend the player explicitly invites.
5. **Contained and portable.** SDL3 stays the platform layer: where SDL3 already
   covers a feature (gamepads, Steam Input, text input), use it. Steam calls live
   only in the platform layer under `src/sys/`; shared engine code and the SP/MP
   game modules see a backend-neutral interface, never Steam types. The build
   uses a Meson feature option that stays off until STEAM-01 allows it, and any
   third-party code follows the vendoring and licence-notice rules in
   [source layout](../source-layout.md). All new text uses `#str_*` entries in every
   language table, and new menus and rows follow the
   [UI visual design](../ui-visual-design.md) in the retained interface, while the
   stock interface keeps working without them.

## STEAM completion checkpoints

**Estimate: 0%; 0/6 tasks closed.** Steam install discovery and the Deck launcher
already exist but are not a Steamworks integration. No bridge implementation is
credited before STEAM-01's decisions.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| STEAM-01 — Decision pending | Identity/licence/distribution questions and feature dependencies specified. | Record permitted app identity, proprietary API boundary and redistribution/platform policy before code lands. |
| STEAM-02 — Not started | Backend-neutral/no-op design requirement specified. | Optional runtime service, initialization/callback/overlay lifecycle, identity and no-Steam parity on supported renderers. |
| STEAM-03 — Not started | Presence states and privacy boundary specified. | Localized state-driven presence, safe joinable-server metadata and friends-list verification on required systems. |
| STEAM-04 — Not started | Existing MP join/rejection flow is the integration target. | Cold/running joins, invites, save confirmation and friends UI; distinct-network success/failure cases and private-password handling. |
| STEAM-05 — Not started | Keyboard, engine-screenshot and recording-marker scope specified. | Connect supported SDL/Steam routes, all text fields, screenshot library tagging and bounded timeline markers; Deck game/desktop verification. |
| STEAM-06 — Not started | Lifecycle/platform matrix specified. | Steam absent/offline/restart, launch origins, renderer/mode/save/demo transitions and long sessions; exact packages, documentation and support promotion. |

## STEAM task evidence and acceptance

- [ ] **STEAM-01 — P2, decision: identity, licensing and distribution.** Settle
  three questions before any code lands. (a) **App identity:** what Steam sees
  openQ4 as: the player's own Quake 4 app (2210, and what that means for launch
  options, overlay attachment and a friend's "Join Game" launching the retail
  executable rather than openQ4), a non-Steam shortcut (overlay only, no API), or
  a dedicated openQ4 app ID. Rich-presence display strings, achievements and
  Steam Cloud need configuration only an app's owner can upload, so the answer
  bounds which later items are possible; record each feature's dependency on it.
  (b) **Licence:** the engine is GPLv3 with the Doom 3 additional terms and
  Steamworks is proprietary. Review whether and how openQ4 may call the Steam API
  (for example a dynamically loaded, separately licensed bridge module behind a
  small openQ4-defined interface, like the renderer modules) and what may be
  redistributed. No Steamworks headers or binaries enter Git or packages until
  this review is recorded. (c) **Distribution:** which packages carry the bridge
  and Steam API library (Windows x64, Linux x64/Deck, macOS arm64; none for
  Android or ARM64 targets without a Steam client), and how the Windows
  installer, AppImage and Flatpak/Steam Runtime cases find it. Exit: a recorded
  decision with the supported feature set per identity option.
- [ ] **STEAM-02 — P2, implementation: optional platform-services layer.** Add an
  engine-side platform-services interface whose default is a no-op, plus the
  Steam implementation chosen under STEAM-01, loaded at runtime only when Steam
  is detected. It owns init/shutdown ordering with SDL3 and the renderers,
  per-frame callback pumping, the local player's Steam identity and persona name
  (offered as the default player name on first run, never overwriting a chosen
  one), and overlay activation: opening the overlay pauses single-player like
  the pause menu and releases mouse capture, and closing it restores both. Game
  modules report presence state (campaign, map, mode, score) through the
  engine's game interface; neither game library calls Steam. Keep
  the interface backend-neutral so another platform (for example Discord
  presence) could implement it later without touching game code. Exit: with
  Steam absent, startup, frame time and logs are unchanged against the pre-change
  binary; with Steam present, the overlay opens over GL and Vulkan in windowed
  and fullscreen modes without input or capture glitches.
- [ ] **STEAM-03 — P2, implementation: rich presence.** Publish what the player
  is doing, updated on state changes rather than every frame: main menu;
  single-player campaign, chapter and map, with Quake 4 and The Awakening named
  separately; SP Arena; multiplayer gametype, map, player count and team or
  score summary; spectating; demo playback; loading. Use the game's localized
  map and mode names. Set a `connect` value only while the player is on a
  joinable, non-password, internet-reachable server, and group teammates with
  Steam's player-group keys. A privacy setting offers full presence, presence
  without join, or none. Exit: each state shows correctly in a friend's Steam
  friends list on Windows, Linux and Deck, and no state publishes a password or
  private address.
- [ ] **STEAM-04 — P2, implementation: friends, invites and joining.** Accept
  joins from every Steam path: "Join Game" in the friends list or overlay while
  openQ4 is running, and launch-time connect arguments when it is not. Route each
  through the existing MP join flow so version, protocol, pure-content, password
  and full-server outcomes show the same localized messages as a manual join. If
  the player is in single-player, confirm first and offer to save. Add **Invite
  friends** to the multiplayer pause menu and scoreboard through Steam's invite
  dialog; a direct invite to a password-protected server carries the password
  only to that friend. Show friends who are playing openQ4, and their servers, in
  the server browser and join screen. Keep openQ4's own UDP networking; Steam
  relay or NAT traversal is OPT-09 scope. Exit: two machines on different
  networks join each other by invite and by friends-list join, both while running
  and from a cold launch, and each failure case reaches its correct message.
- [ ] **STEAM-05 — P2, implementation: Deck and client conveniences.** Show
  Steam's on-screen keyboard (floating where supported) for every text field when
  the player is using a controller, through SDL3's screen-keyboard path where it
  already reaches Steam's keyboard and the Steam API only where it does not:
  player name, chat, console, server password, save names and the server
  browser filter. Add F12 and engine `screenshot`
  captures to the player's Steam screenshot library, tagged with the map name.
  Add Steam game-recording timeline markers for meaningful moments (match start
  and end, frags, deaths, flag captures, chapter and boss starts, Arena rounds)
  using only built-in marker icons, with bounded rates so busy matches do not
  flood the timeline. Exit: Deck game mode and desktop each show the keyboard on
  focus and return the typed text, screenshots appear in the library with their
  tag, and a recorded match shows its markers in order.
- [ ] **STEAM-06 — P2, qualification: detection and lifecycle matrix.** On
  Windows x64, Linux x64 (native and Steam Runtime), Steam Deck game and desktop
  modes, and macOS arm64 where the bridge ships: Steam absent; Steam installed
  but not running; Steam offline mode; Steam exiting or restarting mid-session;
  launched from Steam versus directly; `vid_restart`, renderer switch, map and
  mode changes, SP save/load, demo playback and long sessions. Test SP and MP
  gameplay, not only the main menu, from the restaged `.install/` package with
  the mode-specific launches. Every case starts, plays and shuts down cleanly,
  presence never shows a stale state, and with the integration off or Steam
  absent the build is indistinguishable from one without it. Close with the
  [platform support](../platform-support.md) and
  [capability](../engine-capability-matrix.md) matrices updated, player release
  notes in `releases/`, and a README feature bullet once players can use it.
