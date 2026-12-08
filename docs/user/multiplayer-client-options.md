# Multiplayer Client Options

> This guide matches openQ4 0.15.0. Anything new in 0.15.0 is marked **New in 0.15.0**. See [release status](release-status.md) for what each download includes.

> Part of the [multiplayer guide](multiplayer.md), which covers joining, game types and match rules and lists every multiplayer guide.

**New in 0.15.0.** These options change what you see, hear and say in a
multiplayer match, and two of them let a server decide what its players may
show each other. None of them changes the rules of the game. Each has its own
setting, and each works in the Remastered, Minimal, Competitive and Classic HUD
layouts unless it says otherwise.

Configure your multiplayer preferences in the menus under **Multiplayer →
Preferences** (organized into **Gameplay**, **Audio**, **HUD**, and **Appearance**),
or during a match from the Escape menu's **Settings** tab (**Player**,
**Appearance**, **HUD**, **Audio**, and the **Preferences** button for the full
page). Character profile settings (**Name**, **Clan Tag**, **Model**, **Marine
Model**, **Strogg Model**, **Model Rotation**, **Rail Color**, and **Handicap**)
live in **Multiplayer → Player Setup**. Every setting here can also be typed in
the console (`~`) or placed in your `autoexec.cfg`, and is saved with your
profile.

## Chat tokens

Write a token in a chat line and it is replaced with your own status as the
line is sent. Everyone reads the result, whatever version they run.

| Token | Becomes | Example |
| --- | --- | --- |
| `#h` | Your health | `87` |
| `#a` | Your armour | `50` |
| `#w` | Your weapon and its ammunition | `Railgun (12)` |
| `#l` | Where you are | `Quad Damage` |
| `#n` | Team mates near you | `Ada, Bo` |

`say_team need help at #l, #h/#a` sends "need help at Quad Damage, 87/50".

- Tokens work in `say` and `say_team`, in the chat box and in a key binding:
  `bind f "say_team #w at #l"`.
- Type `##` for a plain `#`. A `#` that is not one of the five tokens, or that
  starts a longer word such as `#help`, is left as you typed it.
- A token with nothing to report becomes `-`. When you are dead, `#h` says so.
  A spectator's line is sent unchanged.
- `#n` names up to three living team mates within sight and about 20 metres.
  With none it says "nobody".

### Where "where you are" comes from

Quake 4's multiplayer maps have no named areas, so a place is named after the
nearest landmark on the map: a weapon, a powerup, mega health, armour or a
flag. A custom map that places `info_location` entities is named by them
instead. `listLocations` in the console prints a map's landmarks and the name
of the spot you are standing on.

## The announcer

**Announcer** (`g_announcer`) chooses whose voice calls the match.

| Value | Announcer |
| --- | --- |
| `1` | openQ4's (default): everything Quake 4's says, plus round numbers, match point, round and match results, overtime, forfeits, timeouts and pauses, DeadZone control, One Flag CTF's flag, Freeze Tag, the Quad Hog, the last thirty and ten seconds and every power-up |
| `0` | Quake 4's original announcer, saying exactly what it always has |

As a spectator, openQ4's announcer tells you which team scored, took a flag
or won. A tied team match is called a draw with either announcer.

## Multiplayer audio levels

Two dedicated volume sliders on **Multiplayer → Preferences → Audio** (and in-match
**Settings → Audio**) let you balance multiplayer audio without affecting the
single-player campaign:

| Setting | Default | What it scales |
| --- | --- | --- |
| `s_announcerVolume` | `1.0` | Multiplayer announcer callouts and medal/award voices (`0` to `1`, displayed as `0%`–`100%`). Independent of campaign Dialogue Volume (`s_dialogueVolume`). |
| `s_mpAmbientVolume` | `1.0` | Multiplayer map ambient loops, light hums, and ambient particle effects (`0` to `1`, displayed as `0%`–`100%`). Single-player ambience is unaffected. |

## Score plums

**Score Plums** (`hud_scorePlums`, on by default) replicates Quake III Arena's
floating score indicators in multiplayer. Whenever you earn or lose points in a
live match—frags, carrier kills, flag captures, returns and assists, assault
points, Clan Arena damage points, Freeze Tag thaws, Horde kills, or penalties—the
point delta (`+1`, `+3`, `+5`, `-1`, and so on) floats upward from the spot where
the points were scored over four seconds and fades out over the last second.

- Only you (and spectators following your view) see your score plums.
- Score plums are hidden during warmup and countdown unless the server turns on
  `si_warmupScoring 1`.
- Turn them off on **Multiplayer → Preferences → HUD**, in-match **Settings → HUD**,
  or with `hud_scorePlums 0`.

## Hit sounds by damage

`hud_hitSound` chooses the sound you hear when you hit an opponent.

| Value | Sound |
| --- | --- |
| `0` | None |
| `1` | Quake 4's hit sound (default) |
| `2` | Four tones that fall as the damage grows: the lowest tone is the hardest hit |
| `3` | Four tones that rise as the damage grows |

The four bands are 1 to 25 damage, 26 to 50, 51 to 75 and anything above. The
tones are Quake 4's own hit sound at four pitches, and a hit on armour keeps
its own armour sound in every set.

The tones need the server to report how much each hit was worth, which is the
default (`g_hitFeedback 2`). On a server that withholds amounts, and for the
rare hit whose report is lost on the way, you hear Quake 4's sound instead.
Hits on team mates and on yourself stay silent.

## Weapon preference order

`ui_weaponOrder` lists the weapons you would rather hold, best first. In the
menus, **Weapon Order** opens a list of the weapons by rank: turn on **Use
Weapon Order**, pick a weapon, then pick the place it goes (pick it again to
put it back), or press **Reset** for the default order. Turning it off leaves
the setting blank. In the console:

```
seta ui_weaponOrder "rg rl lg hb ng gl sg mg"
```

- **Picking up a weapon** switches to it only when you rank it above the one in
  your hands. A weapon you did not list is never switched to. This needs
  `ui_autoSwitch` on. With `ui_autoSwitch 2` (Smart, the default) the pickup
  must also be one Smart allows: it takes over only from the gauntlet, the
  machinegun or an empty weapon. Set `ui_autoSwitch 1` to let your order alone
  decide. See [Weapon switching](gameplay-settings.md#weapon-switching).
- **Running out of ammunition** switches to the best ranked weapon you carry
  that still has some. When none of your listed weapons qualifies, Quake 4
  picks as it always has.

Name a weapon by its short name (`railgun`), its definition (`weapon_railgun`),
its slot number or one of these: `rg` railgun, `rl` rocket launcher, `lg`
lightning gun, `gl` grenade launcher, `hb` hyperblaster, `ng` nailgun, `nap`
napalm gun, `sg` shotgun, `mg` machine gun, `bfg` dark matter gun, `g`
gauntlet, `bl` blaster. Separate them with spaces or commas. Leave the setting
empty to leave the choice to `ui_autoSwitch` alone.

The server makes both choices, so the order works on any openQ4 server from
this version on. Buying always switches to what you bought.

## Crosshair

| Setting | Default | What it does |
| --- | --- | --- |
| `hud_crosshairAmmo` | `0` | `1` shows the ammunition of the weapon in hand just right of the crosshair. It turns red when the weapon is low. |
| `hud_crosshairNames` | `1` | Names the player under your crosshair: `0` nobody, `1` everyone, `2` team mates only. A team mate also shows health and armour. |

## Team info

The server sends you your own team's positions, health, armour and ammunition
twice a second, so the Competitive scoreline stays accurate for team mates on
the far side of the map. Opponents are never sent to players. On a casual
server someone who chose to spectate is sent every player, so both sides'
ammunition bars and vitals stay current; a managed match keeps its own rules.

With the Competitive layout, the place each team mate stands is listed under
your team's player tiles on the scoreline, beside their initials (a spectator
sees both teams'). `hud_teamLocations 0` hides the places.

## Item timers

A server chooses who may see when the powerups, mega health and armour come
back, with `si_itemTimers`:

| Value | Who sees the timers |
| --- | --- |
| `0` | Nobody |
| `1` | Spectators only (default) |
| `2` | Everyone, players included |

When you are allowed to see them, up to six timers appear at the right edge of
the screen, the items a match turns on first. Each shows the item's symbol and
where it lies on the map, so two armours are easy to tell apart. An item that
is there reads in green; one that is gone shows the time until it returns, its
symbol dimmed, with a line underneath that fills in the item's colour as the
respawn runs. A timer shows `--` while a Classic mega health is still held by
the player who took it.

`hud_itemTimers 0` hides the timers on your screen. The server sends the list
only to the people it allows, so a player on a spectators-only server has
nothing to reveal. Managed competitive matches keep their own rules about
timers; see [Competitive Matches](competitive-matches.md).

## Time of day

`hud_localClock 1` shows your computer's time at the right edge of the screen
in 24-hour form, `2` in 12-hour form, `0` (the default) hides it. The match
clock is unchanged.

## 26-color rainbow text, railgun colors, and the color editor

**After 0.15.0.** openQ4 replaces Quake 4's original 7-color rail picker and
text palette with Quake Live's full 26-color rainbow palette: 24 spectral hues
spaced every 15 degrees (`^a` red through `^x` crimson), pure white (`^y`), and
gray (`^z`), alongside `^0` (reset to default) and existing `^1`–`^9`/`^cDDD`
codes for backwards compatibility.

- **Railgun color (`ui_hitscanTint`):** Drag or step the 26-stop rainbow color
  slider (paired with a live current-color preview block) on **Multiplayer →
  Player Setup** and the in-match **Settings → Player** tab, or pick from the
  26 rainbow swatches in the classic menus. In the console, `ui_hitscanTint`
  accepts either `"H S V"` values (default `"120 1 1"`) or Quake Live swatch
  numbers `1`–`26`.
- **In-menu text color editor:** Editing **Player Name** (`ui_name`, max 23
  bytes), **Clan Tag** (`ui_clan`, max 12 bytes), **Server Name** (`si_name`,
  max 25 bytes), or **Server MOTD** (`si_motd`, max 256 bytes) in the retained
  menus hides raw caret escape symbols and opens a color editor popover right
  beside the field:
  - Click or drag across characters (or double-click a word / click **ALL**) to
    select text, then click any swatch to paint the selection while keeping it
    selected for rapid auditioning.
  - With no selection active, clicking a swatch sets the active typing color
    for the next characters you type.
  - **GRADIENT** smoothly sweeps colors across your selection (or whole text)
    while automatically adapting to the field's byte limit; clicking it again
    cycles through curated Quake color ramps, or blends between two distinct
    endpoint hues you painted.
  - **DEFAULT** resets the selection or typing brush to the default color, and
    **CLEAR** strips all color escapes.
  - Live byte-budget telemetry (`used/max` and hover projections) shows the
    exact optimized byte count and automatically disables swatches that would
    exceed the setting's byte limit.
  - Keyboard shortcuts while editing: `Alt+Left`/`Alt+Right` cycles swatches,
    `Alt+0` resets to default, `Alt+G` applies a gradient, `Alt+Backspace`
    clears colors, `Ctrl+Z`/`Ctrl+Y` undoes or redoes, and pasting color-coded
    text (`^a...^z`) imports colors automatically.

## What a server may restrict

Brightskins, rimlights, outlines and forced models change how other players
look on your screen only. A server can limit them for everyone who plays on
it, with **Highlight Limit** and **Allow Forced Models** on **Create Server →
Rules** or these settings:

| Server setting | Default | Effect |
| --- | --- | --- |
| `si_maxBrightskin` | `1` | The strongest brightskin, rimlight and outline a player may put on other players, from `0` (none) to `1` (no limit). |
| `si_forcedModels` | `1` | `0` draws every player with the model they chose: `g_forceModel`, `g_forceMarineModel` and `g_forceStroggModel` are ignored. |

Your own settings are kept and apply again on a server without the limit.
Spectators are not limited. These limits are applied by each player's game, on
the server's instruction; the server does not send different data to different
players for them.

## For server operators

| Setting | Default | Notes |
| --- | --- | --- |
| `si_itemTimers` | `1` | Takes effect at once. Send `rescanSI` so the browser shows it. |
| `si_maxBrightskin` | `1` | Send `rescanSI` after changing it on a running server. |
| `si_forcedModels` | `1` | Send `rescanSI` after changing it on a running server. |
| `g_hitFeedback` | `2` | `2` lets players use hit tones and damage numbers; `1` confirms hits without amounts; `0` sends no hit feedback. |

See [Server Setup](server-setup.md) for where server settings live.
