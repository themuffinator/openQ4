# Server setup guide

> This guide matches openQ4 0.15.0. Anything new in 0.15.0 is marked **New in 0.15.0**. See [release status](release-status.md) for what each download includes.

> Part of the [multiplayer guide](multiplayer.md), which covers joining, game types and match rules and lists every multiplayer guide.

This guide is for anyone hosting openQ4 multiplayer games, either from the
game's menus while you play or as a dedicated server that runs on its own.
Multiplayer is **experimental**: expect rough edges and changes between
versions.

Everyone on a server must run openQ4, and the same version as the server;
retail Quake 4 clients cannot join. See
[Before you play](multiplayer.md#before-you-play) in the multiplayer guide,
which also covers joining, game types and what players can do in a match.

## Hosting from the game

Open **Multiplayer → Create Server** to host a listen server: you play on it
while it serves the other players. Pick a map on the left; the settings on the
right are in four tabs (switch with Q and E, or a controller's shoulder
buttons), each in titled sections. Rest the pointer on a setting, or move to it
with the keyboard or a controller, and a short note says what it does (turn
these off with **Menu Tooltips** under Settings → Game Options →
Accessibility). Settings that cannot act on the chosen game type dim, and a
setting that depends on another, such as the join password, dims until that
one is on.

After 0.15.0 the page also offers what only the console set before: the match
type, the ready-up share, the countdown, round and timeout lengths, team
locks, the disconnect pause and rejoin window, vote rules, the tick rate, the
message of the day and the admin and referee passwords.

**Match**

- **Game:** the **Game Type**; the **Match Type**, **Casual** or
  **Competitive** (a [managed match](competitive-matches.md) under the game
  type's competitive profile, with its own fixed rules); the game type's
  limits; in the round modes, the **Round Time**; and in Horde, the **Horde
  Waves** (0 runs until everyone falls), **Lives per Wave** and **Horde over
  The Awakening** (see [Horde](#horde)).
- **Players:** **Max Players**, **Min Players**, **Fill With Bots** and **Bot
  Skill** (see [Bots](#bots)).
- **Start:** **Warmup**, **Ready-Up**, **Ready to Start (percent)** (the share
  of players who must be ready, 51 by default, a majority) and the
  **Countdown (seconds)**.
- **After the match:** the **Scoreboard Time**, **Map Rotation** (**Same
  Map**, **In Order**, **Shuffled** or your **Map Cycle Script**), **Map
  Requests** (players queue a map with `mymap`), **Map Vote After the Match**
  (players pick the next of three maps) and **Announce Awards**. See
  [Maps, rotation and the map queue](#maps-rotation-and-the-map-queue).

**Rules**

- **Gameplay:** the **Ruleset** and its grappling hook, **Weapon Stay**,
  **Buying** ([Buying in multiplayer](buying.md)) and **Team Damage**.
- **Teams:** **Auto Balance**, **Shuffle Teams** and **Players Lock Teams**
  (players may lock their own team with `lock`).
- **Ending early:** **Overtime (seconds)**, the **Mercy Lead** and **Forfeit
  Empty Team**.
- **Pauses and returns:** **Timeouts per Side** (each team, or each Duel
  player), the **Timeout Length**, **Pause on Disconnect** and the **Rejoin
  Window** (how long a player who leaves keeps their team and score).
- **Spectators:** **Spectators**, the **Spectator Lock**, **Spectator Chat**,
  **Open Caster View** and **Item Timers**.
- **What players may use:** **Hit Feedback**, **Aim Assist**, the **Highlight
  Limit** and **Forced Models**.

**Modifiers** holds a **Preset**, the modifiers (**Instagib**, **Quad Hog**,
**Vampiric Damage**, **Weapons Frenzy**, a **Weapon Arena** and the
**Powerups** switch) and their tuning: weapon respawn and the self-damage,
knockback and fall-damage scales. See [Modifiers and presets](#modifiers-and-presets).

**Server**

- **Server:** the **Server Name**, the **Message of the Day** players read
  while the map loads, the **Server Type** and **Dedicated**.
- **Access:** **Require Password** and its **Join Password**, **Connections
  per Address** and the **Idle Timeout**.
- **Administration:** the **Remote Console Password**, the **Admin Password**
  ([Admins](server-security.md#admins)), the **Referee Password**
  ([Referee](competitive-matches.md#referee)) and the **Ban List**.
- **Voting:** **Voting**, **Votes Needed to Pass**, **Votes per Player** and
  **Spectators Vote** (see [Vote](multiplayer.md#vote)).
- **Network:** the **Server Tick Rate**, **Upload Rate**, **Pure Server**,
  **Server-Side Mods** and **Voice Chat**.
- **Records:** **Player Identities**, **Rankings** and the **Match Log**.

A few notes on the **Server** tab:

- **Server Type** decides who can join. **Internet** lists the server on the
  master servers and accepts players from anywhere; **LAN** keeps it off the
  master servers and accepts only players on your local network.
- **Dedicated** hosts without playing, as in the original game.
  When the server starts, the game window closes and the openQ4 console window
  takes its place. Type server commands there, such as `spawnServer mp/q4dm2`,
  `kick` and `quit`, and close the window to stop the server. To play on it
  from the same computer, start openQ4 again and join from the server browser.
- The **Admin Password** must be at least 8 characters; the server reads it
  when the map starts and then forgets it, so set it again for each new
  server you start from this page.

## Instagib

**New in 0.15.0.** Instagib works with any game type: Deathmatch, Team Deathmatch, Capture the
Flag, Duel, Clan Arena, Freeze Tag and the rest, and with the
[Classic ruleset](classic-ruleset.md).

- Everyone spawns with a railgun that never runs out, and the gauntlet. Under
  the Classic ruleset, which swaps the gauntlet for the blaster, you get the
  railgun alone; the grappling hook still works if the server allows it.
- Any hit from another player kills at once and gibs the body. Armour saves
  nothing. In Freeze Tag a hit freezes instead.
- Falls do no damage. Lava, pits and other map hazards still kill.
- The map's weapons, ammo, armour, health and powerups don't spawn, and nobody
  drops a weapon. Flags and other objectives stay.
- Buying is off, and team damage still follows the server's **Team Damage**
  setting.

Turn it on with **Instagib** on Create Server's **Modifiers** tab, or with `si_instagib 1` on a dedicated server. The match name shows
it, for example "Instagib Deathmatch". If you change `si_instagib` during a
match, it takes effect at the next map or restart. Run `rescanSI` to restart
the match with the new setting straight away.

## Horde

Horde (`si_gameType Horde`) is co-operative: the players fight waves of
server-spawned Strogg together. One player is enough to start a run. The
first load of a stock map builds the monsters' navigation and saves it, which
takes about ten seconds once. `si_hordeWaves`, `si_hordeLives` and the
`g_horde*` settings shape a run. `si_hordeAwakening 1` adds The Awakening's
Strogg, but then every player needs The Awakening installed to join. See
[Horde](horde.md) for every setting.

## Modifiers and presets

**New in 0.15.0.** A modifier changes the rules of whatever game type you are
playing. Turn them on from Create Server's **Modifiers** tab, with the
settings below, or with the `modifier` command on a
running server. The match name shows what is on, for example "Quad Hog
Deathmatch" or "Deathmatch (Rocket Launcher)", and so do the server browser
and its details card.

| Modifier | Setting | How it plays |
|---|---|---|
| [Instagib](#instagib) | `si_instagib 1` | Railguns only, and one hit kills |
| Quad Hog | `si_quadHog 1` | Deathmatch only. One Quad Damage is in play. Whoever takes it is the Quad Hog and keeps it until they die; it then lies where they fell. Only the hog's frags, and the frag on the hog, score. A quad nobody reaches for 20 seconds moves somewhere else. The map's other powerups don't spawn |
| Vampiric Damage | `si_vampiric 1` | Hurting an enemy heals you by half the health you took, up to 200 (100 under the Classic ruleset). The map's health pickups don't spawn, so damage is the only way to heal. `g_vampiricPercent` changes the share |
| Weapons Frenzy | `si_weaponsFrenzy 1` | Weapons and ammo come back in a quarter of their usual time, and the ammo you carry regenerates |
| Weapon Arena | `si_weaponArena <weapon>` | Everyone carries that one weapon, with ammo that never runs out, and the gauntlet. Weapon and ammo pickups don't spawn; health, armour and powerups stay. The weapons are `machinegun`, `shotgun`, `hyperblaster`, `grenadelauncher`, `nailgun`, `rocketlauncher`, `railgun`, `lightninggun`, `dmg` and `napalmgun`; `none` turns it off |

Some combinations cannot both mean something, and the server settles them
the same way every time:

- Instagib switches off the weapon arena, Quad Hog, Vampiric Damage and
  Weapons Frenzy.
- Quad Hog only applies in Deathmatch.
- Weapons Frenzy stands aside for a weapon arena and for Clan Arena, where
  nobody picks weapons up.
- Buying is off under Instagib and in a weapon arena.

These settings adjust the match without being modifiers of their own:

| Setting | What it does |
|---|---|
| `si_powerups` | `0` removes the map's powerups (**Powerups**). Arena CTF keeps its runes |
| `si_selfDamage` | Damage your own weapons do to you, as a percentage: `100` is normal, `0` makes rocket jumps free (**Self Damage**) |
| `si_knockback` | How hard hits push players, as a percentage (**Knockback**) |
| `si_fallDamage` | Falling damage, as a percentage; `0` turns it off (**Fall Damage**) |
| `si_weaponRespawn` | Seconds before a picked-up weapon comes back; `0` keeps each weapon's own time (**Weapon Respawn**) |

The modifiers and `si_powerups` change which pickups are on the map, so a
change restarts the match. The `modifier` and `weaponArena` commands do that
at once; after setting one directly, such as `si_quadHog 1`, run `rescanSI`.
The percentages and the weapon respawn time need no restart: they apply from
the next map, restart or `rescanSI`.

### Presets

A preset sets a game type, the ruleset, modifiers and limits together. Pick
one with **Preset** on the **Modifiers** tab, or on a running or dedicated
server with `preset <name>`, which applies it and restarts the match.
`listPresets` shows them all.

| Preset | What it sets |
|---|---|
| `standard` | Quake 4's rules: every modifier off and every percentage at 100 |
| `instagib` | Instagib over the current game type |
| `quadhog` | Deathmatch with Quad Hog |
| `vampiric` | Vampiric Damage over the current game type |
| `frenzy` | Weapons Frenzy over the current game type |
| `rocketarena` | Rocket launchers only, no self or fall damage, no powerups |
| `railarena` | Railguns only with normal damage, no powerups |
| `nadefest` | Grenade launchers only, half self damage |
| `classic` | The [Classic ruleset](classic-ruleset.md) over the current game type |
| `instactf` | Capture the Flag with Instagib, first to 8 captures |
| `classicctf` | Capture the Flag under the Classic ruleset with the grappling hook, first to 8 captures |

Every preset starts from `standard`, so choosing one clears whatever the last
one set. `si_preset` shows the preset in force. If you then change one of its
settings by hand, the server clears `si_preset` at the next map or restart and
the menu shows **Custom**; changing a limit such as the frag limit does not.

To add your own, put a text file in a `presets` folder inside `baseoq4`, for
example `baseoq4/presets/friday.cfg`:

```
// Friday night
si_gameType "Team DM"
si_vampiric 1
si_weaponArena lightninggun
si_fragLimit 60
```

Then run `preset friday`. The file name is the preset's name: lower-case
letters, digits, `-` and `_`. A preset file is read as a list of settings and
is never run as a script. It may set the game type, the ruleset and grappling
hook, the modifiers and settings on this page, the limits (`si_fragLimit`,
`si_timeLimit`, `si_captureLimit`, `si_roundLimit`, `si_roundTimeLimit`,
`si_scoreLimit`, `si_tourneyLimit`, `si_controlTime`, `si_overtime`,
`si_mercyLimit`) and `si_teamDamage`, `si_weaponStay`, `si_warmupWeapons`,
`si_isBuyingEnabled` and `si_buyingRules`. A line that names anything else
makes the server refuse the whole preset and change nothing.

Presets and the `modifier` command are refused during a
[managed competitive match](competitive-matches.md), which owns its rules.

## Running a dedicated server

### What you need

- A complete openQ4 package and your original Quake 4 game files (`q4base`).
  The server uses the same game files and game modules as the client.
- A 64-bit machine that matches the package (x64 for most downloads).
- The dedicated server program, `openQ4-ded_x64` (`openQ4-ded_<arch>` on other
  architectures). It needs no graphics card or desktop session.

For light use, a modern 64-bit machine with 2 GB of memory free for the system
and server is enough, plus the disk space listed in the
[Getting Started system requirements](getting-started.md#system-requirements).
For a public server, prefer 4 GB or more, a wired connection and enough upload
bandwidth for the player count you advertise.

Of openQ4's own content packs, a dedicated server needs only
`baseoq4/pak0.pk4`. A server-only install can delete `pak1.pk4` (light grids),
`pak2.pk4` (loading screens), `pak3.pk4` (The Awakening's content) and
`zpak_english_awakening.pk4` (The Awakening's voices) to save
about 830 MB; the server log then
notes that they are missing. Players keep using their own copies on your
server, pure or not, because those packs never enter a server's pure list.

### Start the server

1. Make sure openQ4 can find your Quake 4 game files.
2. Start the dedicated server with a name, map and game type, ending with
   `+spawnServer`:

   ```text
   openQ4-ded_x64 +set net_ip 0.0.0.0 +set net_port 28004 +set si_name "My openQ4 Server" +set si_map mp/q4dm1 +set si_gameType DM +spawnServer
   ```

3. Open the UDP port in your firewall and router; see
   [Firewall and router](#firewall-and-router).

On a computer with a display you can also start the normal game as a
dedicated server, as you could the original game. No game window opens and
the console window runs the server:

```text
openQ4-client_x64 +set net_serverDedicated 1 +set si_map mp/q4dm1 +set si_gameType DM +spawnServer
```

To keep your settings together, put them in a config file in `baseoq4/` and
load it with `+exec yourserver.cfg` before `+spawnServer`. For remote
administration, follow the [server and remote-console security
guide](server-security.md). Never put a remote-console (rcon) password in
launch arguments.

## IPv4 binding and ports

Set the network interface and UDP port before the server starts. These are
console variables (cvars), set with `+set` on the command line or in your
config file.

| Setting | What it controls |
|---|---|
| `net_ip` | The local network address to listen on. The default, `localhost`, listens on every local interface. `0.0.0.0` says the same explicitly; a local address such as `192.168.1.50` listens on that adapter only. |
| `net_port` | The server's UDP port. `0`, the default, tries the default server ports, `28004` to `28007`; `1` to `65535` uses that exact port. |

`net_ip` is an address on the server machine, not the public address your
router reports. Do not put a public internet address here unless that address
really belongs to one of the server's network adapters. If the address you set
cannot be found or used, the server stops with an error instead of quietly
listening everywhere; correct it or use `0.0.0.0`.

With `net_port 0`, check the server console or log for the port it picked
before you set up your firewall or router.

## IPv6

IPv6 is on by default. The server listens for IPv6 on the **same** port as
IPv4, so you publish a single port number and players of either kind reach it
there.

| Setting | What it controls |
|---|---|
| `net_ip6` | The local IPv6 address to listen on. Empty, the default, listens on every interface. |
| `net_enableIPv4` | `1` listens for IPv4, `0` does not. |
| `net_enableIPv6` | `1` listens for IPv6, `0` does not. |
| `net_mcast6addr` | The IPv6 group that answers a LAN scan. The default `ff02::1` reaches every machine on the local link. |
| `net_mcast6iface` | The network interface number used for the IPv6 LAN scan. `0`, the default, scans every link. |

IPv4 stays the baseline. With both enabled, the server refuses to start if it
cannot open the IPv4 port, rather than run a server that IPv4 players cannot
reach. If IPv6 fails, the server carries on with IPv4 only, so a host without
IPv6 works as before. For an IPv6-only server, set `net_enableIPv4 0`; an IPv6
failure then stops startup instead.

Older configs that put an IPv6 address in `net_ip` still work: openQ4 treats
it as the IPv6 address and listens on IPv6 only. Use `net_ip6` for new
configs.

Enter `netIPv6SelfTest` in the server console to check IPv6 before you open
firewall rules. It prints `IPv6 network self-test: passed`, or says it skipped
the network checks when the host has no IPv6.

## Firewall and router

For dependable hosting, use direct IPv4 UDP with the firewall and router rules
below. openQ4 does not route games through a proxy: the legacy `net_socks*` CVars remain visible for configuration compatibility, but openQ4 does not enable or support SOCKS UDP relay, and setting them does not route multiplayer traffic through a SOCKS proxy.

- Allow inbound UDP on the server's `net_port` in the host's firewall. Games
  need no inbound TCP port.
- Behind a router, forward the same external UDP port to the server's local
  IPv4 address and port. Give the server a fixed local address (a DHCP
  reservation or static address) so the rule keeps working.
- For IPv6, allow inbound UDP on the same port for the server's IPv6 address.
  IPv6 usually needs no port forward, only that firewall rule. Publish the
  server's global IPv6 address, not an `fe80::` address, which only works on
  the same local network.
- Test from outside your own network. Some routers cannot connect back to
  their own public address.
- If your provider puts you behind its own address sharing (carrier-grade
  NAT), players may not reach you even with the router set up correctly. Ask
  the provider for a public IPv4 address or a port-forwarding service.

## How players connect

Players on your local network use the server's local address; internet
players use your public address or a host name. Add the port when the server
is not on `28004`. Put an IPv6 address in square brackets when a port follows
it, for example `connect [2001:db8::1]:28004`. Every address form is under
[Connect by address](multiplayer-networking.md#connect-by-address).

## Server settings

| Setting | What it controls |
|---|---|
| `si_name` | Server name shown to players (up to 25 bytes; supports 26-color rainbow escapes and the in-menu color editor) |
| `si_motd` | A message players read on the loading screen. Up to 256 bytes, wrapped to three lines; supports 26-color rainbow escapes and the in-menu color editor |
| `si_map` | Starting map |
| `si_gameType` | Game type. In the console, type `si_gameType ` and press Tab to list them |
| `si_maxPlayers` | Most players allowed (default 12, up to 16) |
| `si_fragLimit` | Frag limit |
| `si_timeLimit` | Time limit in minutes |
| `si_captureLimit` | Score limit for Capture the Flag |
| `si_roundLimit` | Rounds a team must win in a round-based match (**Round Limit**) |
| `si_mercyLimit` | End a team match early once one team leads by this many points; `0` turns it off (**Mercy Lead**) |
| `si_overtime` | Length of each overtime period in seconds; `0` uses Quake 4's sudden death (**Overtime**) |
| `si_ruleset` | `1` plays the [Classic ruleset](classic-ruleset.md), inspired by Quake 2; `0` is Quake 4's (**Ruleset**). It takes effect when the map next loads or restarts (`serverMapRestart`). **New in 0.15.0** |
| `si_classicGrapple` | Under the Classic ruleset, where the grappling hook works: `0` nowhere, `1` flag modes (default), `2` every mode (**Grappling Hook**). **New in 0.15.0** |
| `si_warmup` | Whether matches start with a warmup |
| `si_autoJoin`, `si_ownerAutoJoin` | `si_autoJoin 1` (default) automatically joins connecting players into active play instead of stopping at the welcome screen (**Auto-Join Players** on **Start Server → Match**). `si_ownerAutoJoin 1` (default) applies the same behavior to the listen server host (**Host Auto-Join**). **After 0.15.0** |
| `si_isBuyingEnabled`, `si_buyingRules` | Buying on (`1`) and its rules: `0` Quake 4, `1` The Awakening (**New in 0.15.0**; see [Buying](buying.md)) |
| `si_instagib` | `1` plays any game type as [Instagib](#instagib): railguns only, and one hit kills (**New in 0.15.0**) |
| `si_quadHog`, `si_vampiric`, `si_weaponsFrenzy`, `si_weaponArena`, `si_powerups` | The other [modifiers](#modifiers-and-presets) (**New in 0.15.0**) |
| `si_selfDamage`, `si_knockback`, `si_fallDamage`, `si_weaponRespawn` | Damage and push percentages and the weapon respawn time; see [Modifiers and presets](#modifiers-and-presets) (**New in 0.15.0**) |
| `si_preset` | The [preset](#presets) in force, set by the `preset` command (**New in 0.15.0**) |
| `si_usePass`, `g_password` | `si_usePass 1` admits only players who give the password set in `g_password` |
| `si_mapCycle` | The rotation's maps, in order, separated by semicolons; see [Maps, rotation and the map queue](#maps-rotation-and-the-map-queue) |
| `g_mapRotation` | What follows a match: `0` the same map, `1` the rotation (default), `2` a shuffled rotation, `3` the `g_mapCycle` script (**New in 0.15.0**) |
| `g_mapQueue` | `1` lets players queue maps with `mymap` (default); `0` turns the queue off (**New in 0.15.0**) |
| `g_mapPick` | `1` offers three maps to pick from when a match ends (**New in 0.15.0**) |
| `si_autoAction` | What the server does for every match it runs: `demo` records a multi-view demo, `stats` writes `stats/<match>.json`, e.g. `si_autoAction "demo stats"`. Players see it in the server information. A managed match records itself. **After 0.15.0** |
| `g_intermissionAnnounce` | `1` names the next map while the final scoreboard is up and reads out each player's end-of-match awards; see [Picking the next map](#picking-the-next-map). Off by default. **After 0.15.0** |
| `g_gameReviewReady` | `1` (default) lets players leave the final scoreboard early with Next Game, fire or `ready`: the next game starts when every player has asked, or 10 seconds after the first, never under 5 seconds; `0` always waits `g_gameReviewPause`. **After 0.15.0** |
| `g_mapDatabase` | The file that adjusts the map database, `mapdb.txt` by default (**New in 0.15.0**) |
| `g_mapCycle` | Map cycle script. In 0.14.1 it runs whenever `si_mapCycle` is empty; from 0.15.0 only with `g_mapRotation 3` |
| `si_allowVoting`, `si_voteFlags` | `si_allowVoting 1` lets players call votes; `si_voteFlags` is a bit mask of the votes you forbid (type `si_voteFlags` for the bits) |
| `g_votePercent` | Percentage of the players eligible when a vote starts that must vote yes for it to pass (default 51, a plain majority). **New in 0.15.0** |
| `g_voteLimit` | Most votes one player may call on a map; `0` for no limit. **New in 0.15.0** |
| `si_spectatorVote` | `1` lets spectators call and cast votes. A player who is out for the round or on the scoreboard is not a spectator and can always vote. **New in 0.15.0** |
| `si_timeouts`, `si_timeoutLength` | Team timeouts each side may call in a team match (`0` for none) and how long one lasts, in seconds. See [Timeouts](multiplayer.md#timeouts). **New in 0.15.0**; each Duel seat gets them too after 0.15.0 |
| `g_teamLock` | `1` lets players lock and unlock their own team with `lock` and `unlock`; `0` (the default) leaves team locks to the host, admins, referees and the console. See [Match commands](multiplayer.md#match-commands). **After 0.15.0** |
| `si_spectatorLock` | During live play, `1` keeps spectators, and anyone who connects, from joining the game until it ends and `2` keeps players from leaving it too. **New in 0.15.0** |
| `g_inactivity` | Seconds a playing human may send no input before being moved to spectators (or dropped when `si_spectators` is off); `0` turns it off. **New in 0.15.0** |
| `g_pauseOnDisconnect` | Seconds a live team match pauses when a playing human loses their connection, so they can reconnect; `0` turns it off. One pause a side a match; it ends when the player is back, and a kick or an idle drop does not start one. **New in 0.15.0** |
| `g_matchLog` | `1` keeps a record of every match the server runs (joins, kills, scores, standings) in `logs/match.ndjson`; see [the match log](server-security.md#bans-mutes-and-chat-limits). **After 0.15.0** |
| `g_precachePlayerModels` | `1` (default) loads every player model with a multiplayer map, so a player or bot arriving with a model nobody has used yet does not hitch the match; `0` loads only your own and the defaults, for a machine short of memory. Set on each machine; it is not a server rule. **New in 0.15.0** |

Bot settings are listed under [Bots](#bots).

### What players may see and show

**New in 0.15.0.** `si_itemTimers` chooses who sees item respawn timers (`0` nobody, `1` spectators, `2` everyone),
`si_maxBrightskin` caps brightskins, rimlights and outlines, and `si_forcedModels 0` turns forced player models off.
On **Create Server → Rules** they are **Item Timers**, **Highlight Limit** (Off, Low, Medium or High, which is
no limit) and **Allow Forced Models**.
See [Multiplayer Client Options](multiplayer-client-options.md#for-server-operators).

## Identities, returning players and rankings

> **After 0.15.0.** This describes the development build.

Players' games prove an identity to your server when they join (see
[Your identity](multiplayer.md#your-identity-and-coming-back-after-a-dropped-connection)).
Your server keeps its own random id in `identity_server.txt` in its save
folder; keep that file to keep your players' identities across restarts and
moves.

| Setting | Default | What it does |
|---|---|---|
| `g_identity` | `1` | Ask each player whose game offers one for their identity. `status` shows it and `ban id:<identity>` bans it |
| `g_reconnectRestore` | `300` | Seconds a player who leaves a casual match keeps their team and score for their return, by identity or by the six-letter ghost code the server told them. `0` forgets them at once |
| `g_ranking` | `0` | Keep a local ranking table in `ranking.txt`: an Elo rating for each identity and game type, updated when a casual match ends |

**Rankings.** With `g_ranking 1`, the end of every casual match rates the
players who proved an identity: in team modes each against the other team's
average, in free-for-all modes every player against every other by score. A
player's first twenty rated matches count more (K 48, then 32). Tourney and
matches with fewer than two rated players (one a side in team modes) are not
rated. `rankings [game type]` lists the table, best first. The file is written
whole each time; a file this build cannot read is left as it is and not
updated.

## Run a master server

> **After 0.15.0.** The program is in the source tree; openQ4 does not run one
> for you yet.

A master server is how players' browsers find Internet servers. openQ4
servers announce themselves to the masters in `net_master0` to `net_master4`
when a map starts and every five minutes, unless `net_LANServer 1`.
`tools/master/openq4_master.py` is a master you can run yourself, with nothing
but Python 3.10 or later:

```
python openq4_master.py --port 27650 --json /var/www/openq4/servers.json
```

- It lists a server only once the server answers the master's own challenge,
  so nobody can list an address that is not theirs, and drops one that has not
  announced itself for fifteen minutes.
- It answers both the old list request and the newer one, so players on IPv6
  find IPv6 servers.
- With `--json` it writes the list to a file every minute. Publish that file
  over HTTPS and players can set `net_serverListUrl` to it: their browser then
  lists your servers even when no master answers.
- `--allow-private` lists servers on private and loopback addresses, for a LAN
  or a test. By default only public addresses are listed.

A community master runs at `master.akacross.com:27650`, and `net_masterCustom`
names it by default, so servers announce themselves to it and browsers ask it
for servers with nothing to set. Set `net_masterCustom ""` to leave it out.

Point your servers at your own master with `net_master1 <host>:27650` (they
announce to every master set), and players' browsers ask every master set as
well. `net_master0` stays on Quake 4's own master, which still handles
authorization, and is read-only in the console.

To check it from a game, start openQ4 with `+set net_master1 <host>:27650`, type `NETScan` in the
console (the browser's **Get New List** on the Internet source), then
`listServers` a few seconds later: your server should be in the list.

## Maps, rotation and the map queue

**New in 0.15.0.** openQ4 keeps one list of the multiplayer maps your server
can play: the map database. It finds every installed map by itself, so a map
pack you add needs no listing. The rotation, map votes, the in-game Vote and
Admin pages, the map queue and the pick at the end of a match all read it.

### What follows a match

`g_mapRotation` decides what the server loads when a match ends:

| Value | What happens |
|---|---|
| `0` | The same map again |
| `1` | The next map of the rotation that suits the game type and the number of players (default) |
| `2` | A random map of the rotation that suits them, avoiding the maps played most recently |
| `3` | Quake 4's map cycle script, named by `g_mapCycle` |

Before this, a server with no `si_mapCycle` list ran the map cycle script. If
you depend on your own script, set `g_mapRotation 3`.

A map a player queued comes first, then the map players picked at the end of
the match, then the rotation. `serverNextMap` follows the same order.

### The rotation's order

The server takes the first of these that you have set:

1. `si_mapCycle`, a list such as `"mp/q4dm1;mp/q4dm3;mp/q4ctf1"`.
2. The `rotation` block of `mapdb.txt` (below).
3. Every installed map, in the order `mapdb list` prints.

Maps that cannot play the current game type are passed over. A listed map
that is not installed is left out with a warning, and a map listed twice
takes one place.

### Player bounds

Each map can have a smallest and a largest number of players. The rotation
passes over a map the server is too empty or too full for. Everyone connected
counts, bots included. If no map fits, the rotation carries on in order
rather than stop.

Without anything from you, the tourney arenas (and the `v1` duel cut of a
larger map) take two to four players, and a map with no free-for-all mode,
such as a Capture the Flag map, needs four. Every other map has no bounds. A
map's author can set `minPlayers` and `maxPlayers` in its `mapDef`; your
`mapdb.txt` overrides both.

### mapdb.txt

Put a text file named `mapdb.txt` in the server's `baseoq4` folder to change
what the database holds. `g_mapDatabase` names a different file. For example:

```text
defaults { players 2 12 }

map mp/q4dm1 {
	players 2 8
	set si_fragLimit 30
}
map mp/q4dm11 {
	modes "DM, Team DM"
	vote 0
}
map mp/q4tourney1 { queue 0 rotation 0 }

rotation { mp/q4dm1 mp/q4dm2 mp/q4dm3 mp/q4ctf1 }
```

| Statement | Where | What it does |
|---|---|---|
| `players <least> <most>` | `map`, `defaults` | Player bounds, `0` for no bound |
| `rotation 0` or `1` | `map`, `defaults` | Whether the map takes part when the rotation is every installed map |
| `vote 0` or `1` | `map`, `defaults` | Whether players may call a vote for the map, and whether the pick offers it |
| `queue 0` or `1` | `map`, `defaults` | Whether players may queue the map |
| `modes "<game types>"` | `map` | The game types the map plays, replacing what the map itself says. Use `si_gameType` names, separated by commas |
| `name "<text>"` | `map` | The name shown in the database's own messages |
| `set <setting> <value>` | `map` | A setting applied while this map is played (below) |
| `rotation { ... }` | file | The rotation's maps, in order |

Statements apply in the order you write them, and `defaults` reaches every
installed map, so put it first. `//` starts a comment.

The server reads the file when it starts and at every change of map, so an
edit takes effect at the next map. `mapdb check` reads it at once and reports
without changing anything; `mapdb reload` applies it now. If the file has a
mistake, the console names the line and the server ignores the whole file
until you fix it.

### Settings for one map

A `set` line gives a map its own value for a setting. The server applies it
just before the map loads and puts the old value back when the map ends, so
it never leaks into the next map. If you change the setting by hand while the
map is running, your value stays. Quitting on such a map puts the old values
back before the configuration is saved.

Save `mapdb.txt` and preset files as plain text or UTF-8; a byte order mark,
which some Windows editors add, is ignored.

A map can set game rules: `si_` and `g_` settings such as `si_fragLimit`,
`si_timeLimit` or `si_instagib`. It cannot change the map, the game type, the
rotation, `si_pure`, `si_maxPlayers`, the server's name or any password, and
it cannot set read-only or cheat settings. `mapdb settings` lists each map's
settings and says which ones are refused.

### The map queue

Any player can ask for a map with `mymap <map>`, for example `mymap q4dm3`.
The server plays queued maps in the order they were asked for, before the
rotation continues. Each player has one place in the queue: asking again
replaces their map and keeps the place. `mymap` on its own shows the queue
and `mymap clear` gives the place up. A player who leaves takes their map
out of the queue.

The map must suit the current game type, and it cannot be the map being
played or one another player has already queued. Queued maps ignore the
player bounds: a player asked for them. `g_mapQueue 0` turns the queue off.

### Picking the next map

With `g_mapPick 1`, the server offers three maps in chat when a match ends.
Players choose with `mappick 1`, `mappick 2` or `mappick 3` while the
scoreboard is up, and can change their mind. The most picked map is next; a
tie is settled at random between the leaders, and if nobody picks, the first
map, which is the rotation's own, is played. Give players time with
`g_gameReviewPause` (seconds). Players who choose Next Game can end the scoreboard
sooner; see `g_gameReviewReady`.

The pick is not offered when a map is queued, in Tourney, or when fewer than
two maps can be offered.

**After 0.15.0:** with `g_intermissionAnnounce 1`, the scoreboard that ends a
casual match also names the next map in chat, so players know where they are
going before the map changes, and then reads out each player's awards from the
match (the stats screen's Perfect, Rail Master and the rest), one every two
seconds. A pick, when one is offered, names its own maps instead. Managed
matches and the Arena campaign keep their own flow.

Managed matches and series choose their maps and set their own rules; see
the [competitive matches guide](competitive-matches.md). While one runs, the
queue and the pick are off and a map's `set` lines are not applied.

## Console commands

The identity commands (after 0.15.0): `identity` (your identity on this
server), `identityReset confirm`, `ghost <code>`, `history` (on a player's
game) and `rankings [game type]` (on the server).


| Command | What it does |
|---|---|
| `spawnServer` | Starts the server |
| `disconnect` | Shuts the server down |
| `serverMapRestart` | Restarts the current map |
| `serverNextMap` | Moves to the next map |
| `mapdb` | Lists the map database: `mapdb list`, `rotation`, `queue`, `next`, `settings`, `check`, `reload` (**New in 0.15.0**) |
| `mymap` | Queues a map for the next change, for the player who types it: `mymap <map>`, `mymap`, `mymap clear` (**New in 0.15.0**) |
| `mappick` | Chooses a map of the end-of-match pick: `mappick <1-3>` (**New in 0.15.0**) |
| `kick` | Kicks a player by slot number |
| `gameKick` | Kicks a player by name |
| `status`, `ban`, `unban`, `banlist`, `mute`, `unmute` | See who is connected, ban an address and mute a player; see [Bans, mutes and chat limits](server-security.md#bans-mutes-and-chat-limits). **After 0.15.0** |
| `admin` | Typed by a trusted player: logs them in with the server's admin password so they can kick, mute and ban from their own console. On the server: lists the admins; `admin revoke <slot\|name\|all>` ends a login and `admin off` turns admin logins off. See [Admins](server-security.md#admins). **After 0.15.0** |
| `serverShutdown <match\|now\|time\|cancel>` | Stops the server after telling the players, at the end of the match or after a time; see [Stopping the server](server-security.md#stopping-the-server). **After 0.15.0** |
| `addbot` | Adds one bot, optionally by name and skill |
| `removebot` | Removes one bot, optionally by name |
| `kickbots` | Removes every bot |
| `botlist` | Lists the bots and their characters |
| `callvote <vote> [value]`, `cv` | Calls a vote; `vote yes` or `vote no` casts yours. The votes are listed under [Vote](multiplayer.md#vote). **New in 0.15.0** |
| `timeout [marine\|strogg]` | Calls a team timeout; players call one for their own side, the dedicated console names the side. **New in 0.15.0** |
| `timein`, `unpause` | Ends the running timeout or pause early. **New in 0.15.0** |
| `pause` | Pauses the match with no timeout charged (host, referee or dedicated console); `timein` resumes. **New in 0.15.0** |
| `abort`, `allready`, `forfeit <side>`, `lock <team>`, `unlock <team>`, `setteam <player> <team>`, `shuffle`, `resetmatch`, `setmap <map>`, `forcevote yes\|no` | Run the match: end it without a result, ready everyone, concede for a side, lock a team, move a player, shuffle, restart, change the map, settle a vote. A logged-in admin can type them too. See [Match commands](multiplayer.md#match-commands). **After 0.15.0** |
| `players` | Lists the players with their slot, team and ready state, and the locked teams. **After 0.15.0** |
| `modifier <name> <0\|1>` | Turns `instagib`, `quadhog`, `vampiric` or `frenzy` on or off and restarts the match; alone, it lists them (**New in 0.15.0**) |
| `weaponArena <weapon\|none>` | Starts or ends a [weapon arena](#modifiers-and-presets) and restarts the match (**New in 0.15.0**) |
| `preset <name>` | Applies a [preset](#presets) and restarts the match (**New in 0.15.0**) |
| `listPresets` | Lists the built-in presets and your own (**New in 0.15.0**) |

## Bots

openQ4's bots play any multiplayer map with no per-map setup, so your server
stays busy when it is quiet. Set **Fill With Bots** (`bot_minPlayers`) to the
number of players you want and the server adds bots to reach it, freeing a
slot each time a real player joins. Both bot settings are on Create Server's
**Match** tab, beside the player counts; **Bot Skill** uses the Arena
campaign's names: Training, Rookie, Veteran, Nightmare and Impossible.

Bots run entirely on the server. Players need nothing extra and see them as
ordinary players. Each bot has a name, a play style and its own chat lines. It
answers common phrases from people or other bots, and addressing a bot by name
makes it the one that replies. Team chat stays inside the team, and bots never
set off reply chains. A bot waits a moment before each message, longer for
longer lines, and Quake 4's typing icon shows above it until it sends.

| Setting | What it controls |
|---|---|
| `bot_minPlayers` | Keep the match topped up to this many players with bots (`0` turns bots off) |
| `bot_skill` | Bot difficulty, 1 (harmless) to 5 (unpleasant); default 3 |
| `bot_skillVariance` | Spread bot skill this many levels either side of `bot_skill`, so a match is not all one difficulty |
| `bot_characters` | `1` gives bots named characters with their own play style and voice; `0` uses anonymous bots on the plain skill curve |
| `bot_chat` | Bot chat: `0` silent, `1` normal, `2` chatty |
| `bot_chatCPM` | Bot typing speed in visible characters per minute (default `900`) |
| `bot_grapple` | `1` (default) lets bots use the [Classic ruleset](classic-ruleset.md)'s grappling hook wherever the server allows it; `0` keeps them off it. **New in 0.15.0** |

Bot settings are saved with your configuration, so a value you pick in the
menu or set once in your server config is still there next time. For the full
command list, the character file format and how to add your own characters,
see [Multiplayer bots](../dev/mp-bots.md).

In team games, players give the bots on their side orders in team chat, such
as `everyone defend`; see [Give bots orders](multiplayer.md#give-bots-orders).

## Competitive matches (preview)

Managed competitive matches, with server-run ready checks, tactical timeouts,
match records and automatic multi-view recording, are still in development.
They are not ready for tournaments, and several captain, referee, series and
spectator screens are unfinished. Casual servers are unaffected unless you
choose a competitive profile. See [Competitive matches](competitive-matches.md)
for what works today.

## More information

- [Multiplayer guide](multiplayer.md): joining, game types, match rules,
  voting, spectating and every other multiplayer guide.
- [Server and remote-console security](server-security.md): rcon passwords,
  the in-match Admin page, pure servers and mods.
- [Multiplayer networking](multiplayer-networking.md): connection behaviour,
  prediction and lag compensation.
- openQ4 runs its own engine and game modules, so mods built for the original
  Quake 4 game DLLs do not load.
- [TECHNICAL.md](../../TECHNICAL.md): advanced configuration, file layout and
  search paths.
