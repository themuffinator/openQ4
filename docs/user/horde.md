# Horde

Horde is a co-operative multiplayer mode. Everyone plays on the Marine side
against waves of Quake 4's Strogg that the server sends in. Clear every wave
to win the run. The run is lost when every fighter is out of lives.

Horde is new and still being finished (roadmap task MP-26). Expect rough
edges, especially on maps it has not been tried on.

## Play

Host Horde from **Create Server** by choosing **Horde** as the gametype, or
join a Horde server from the browser. Create Server also sets the number of
waves, the wave a run starts at, the monsters' difficulty and each fighter's
lives. One player is enough to start a run.
Bots join as fighters and hunt the monsters: they spread across packs instead
of all crowding one enemy, peel close threats attacking them, focus-fire
champions and bosses, stop at a safe range once a target is in sight (a bot
with the gauntlet closes in), and break off to fetch health or a better weapon
when needed.

- **Waves & Pacing.** While waiting for players during warmup, a few
  reward-free practice Strogg spawn to warm up on (`g_hordeWarmupCap`). Each
  wave counts down, then monsters arrive in bursts at the map's spawn points
  (or map-authored Horde spawn anchors). Opening waves (1–4) start calm and
  relaxed—small squads of 2–3 arriving at an unhurried cadence under a lower
  simultaneous cap (starting at 6 on wave 1 and climbing steadily each wave to
  `g_hordeMaxAlive` by wave 10)—and hold off Champions, themed surges, and
  wildcards until wave 3–4 so players can settle in before the siege escalates
  smoothly wave by wave toward wave 12 and endless play. Each monster teleports
  in with the flash a Teleport Dropper's pods make, heard only near it, and
  Strogg that have a teleport-in move play it as they arrive. As in MMREX's
  Horde for Quake 2, monsters prefer spots out of the fighters' sight and a
  fair way from them (but within earshot and a short walk), never closer than
  192 units, and a spot where monsters keep dying the moment they arrive is
  used less for a while. Adaptive pacing (`g_hordeAdaptivePacing`) eases spawn
  speed slightly when the team is under heavy pressure and tightens it from
  wave 3 onward when a wave is being cleared comfortably. A wave ends when
  everything it was going to send is dead. While a wave counts down, "Begins
  in" counts under the wave's name. The HUD shows the wave (including
  `WAVE X OF Y` on finite runs), remaining monsters, and your lives left when
  `si_hordeLives > 1`. Boss waves display a top-screen health bar with a smooth
  trailing damage drain and low-health pulse (visible to eliminated spectators
  too), active Wildcard Waves show a persistent HUD badge, active rallies show
  a live kill-progress bar, personal kill streaks show a Momentum tier badge,
  and bosses, champions, and the final remaining monsters display directional
  markers on the HUD.
- **Tactical Radar.** Horde includes a heading-up 45-degree chamfered octagonal
  tactical radar (`hud_hordeRadar`, top-left by default) showing your forward
  field of view, subtle phosphor sweep, concentric 50% range ring, living
  Marine squadmates (green), regular Strogg (orange), Champions (cyan), and
  Bosses (crimson/gold) across the whole arena—even behind walls—with `^`/`v`
  elevation indicators for contacts on upper or lower levels and rim clamping
  for distant threats. Adjust placement (`hud_hordeRadar`: `0` off, `1`
  top-left, `2` top-right, `3` bottom-left), size (`hud_hordeRadarScale`), and
  detection range (`hud_hordeRadarRange`) to taste.
- **Lives & Rallies.** Each wave gives every fighter `si_hordeLives` lives (one
  by default; fighters joining during countdown still receive the full
  allotment). Dying with lives left respawns you beside a safe living squadmate
  (`g_hordeSquadRespawn`, falling back to the spawn farthest from living
  Strogg). Losing your last life puts you out as a spectator until a rally or
  the next wave (with periodic status reminders and a live HUD rally bar
  showing how many kills remain). Earning a rally starts at 12 kills
  (`g_hordeRallyKills`, scaling up with larger squads, later wave tiers, and
  repeated rallies in the same wave; Champions count for 2 kills, and defeating
  a boss completes an active rally at once). Rallies bring back the
  longest-waiting eliminated fighter first (preferring anyone not yet rallied
  this wave, up to `g_hordeRalliesPerWave` per wave) beside a safe living
  squadmate with brief post-spawn protection (`g_hordeRallyProtection`).
  Rallied fighters return battle-scarred at 75% max health
  (`g_hordeRallyHealthFraction`) and 0 armour with at most one modest wave-tier
  backup weapon (`g_hordeRallyLoadout`, skipped under fixed-loadout modifiers),
  so dying stays costly and never becomes a free weapon or ammo farm. If human
  fighters play a run and every human leaves or moves to spectate, the deserted
  bot-only match ends cleanly.
- **Score, Momentum & Drops.** A kill is worth 1, a champion 3 and a boss 10.
  Fighters who score kills and do not die in a wave earn a flawless bonus
  (`g_hordeWaveSurvivalBonus`, 2 by default), shown together with the wave
  clear notice alongside a chat shoutout naming the wave's top slayer. Between
  waves, battered surviving fighters recover a little health
  (`g_hordeInterWaveHeal`, capped at max health, skipped under Vampiric Damage)
  and dry machinegun reserves top back up to 40. Consecutive monster kills
  without dying build kill-streak **Momentum** tiers (`g_hordeStreakStep`, up
  to `g_hordeStreakMaxTier`) that carry over across cleared waves (resetting
  only on death or when a run ends), awarding extra points per kill, higher
  drop rates, and a chance for drops to upgrade to a better tier of health,
  armour, or ammo. Regular drops reflect the killed Strogg's role (ammo,
  armour, or health), respect active match rules (skipping ammo under
  fixed-loadout modifiers, health under Vampiric Damage, and boss powerups when
  `si_powerups 0`), and limit ammo drops to weapons present on the map or
  carried by living fighters (plus machinegun ammo, including after Momentum
  upgrades). Gauntlet melee kills scatter 2–6 armour shards scaled by monster
  point cost (`g_hordeGauntletShards`), champions drop richer supplies, and
  defeated bosses can drop timed powerups (`g_hordeBossPowerupChance`). Newly
  dropped supplies gently glide toward the nearest living fighter who can
  collect them with a clear line of sight (`g_hordeRewardMagnet`) so rewards
  are easy to grab mid-fight. Horde is unranked co-op play (no player rating
  updates and no PvP end-of-match awards reel).
- **Combat, Audio & Modifiers.** Hitmarkers, damage numbers, hit tones, and
  server-side hitscan lag compensation work on Horde monsters just like on
  players, and remote clients hear full monster gunfire, shield loops, pain,
  death, and ambient sounds alongside animation audio. Vampiric Damage
  (`si_vampiricDamage`) and Instagib (`si_instagib`, one-shot regular Strogg
  and heavy hits on champions and bosses) also apply to monsters. Non-weapon
  map pickups respawn more slowly so monster drops matter
  (`g_hordeItemRespawnScale`), timed powerups pause their countdown during
  inter-wave breaks so you do not waste them while waiting for the next wave,
  and pausing a match preserves all active Horde wave, boss, stall, and reward
  timers cleanly. Dynamically split Strogg (such as a Failed Transfer's crawling
  torso) inherit Horde targeting, hit feedback, radar tracking, and end-of-wave
  cleanup. The Horde scoreboard tracks every fighter's score and marks
  eliminated fighters clearly in both the retained and stock HUDs.
  Built-in **Horde** (`preset horde`) and **Horde Endless** (`preset
  hordeendless`) presets are available from Create Server and the server
  console, and custom `presets/*.cfg` files can set `si_horde*` options.
- Fighters cannot hurt each other unless the server turns on team damage
  (`si_teamDamage 1`). Monsters cannot hurt each other either.
- **Monsters come for you.** Every couple of seconds each monster uses a
  role-aware targeting model (`g_hordeTargetModel`) that weighs proximity,
  target spreading across fighters, fighter threat (powerups, heavy weapons,
  streaks), vulnerability (low health or last life), and reachability with
  anti-ping-pong hysteresis, turning sharply on whoever just hurt them and
  sticking to close-range fights. With swarm coordination (`g_hordeSwarmCoord`,
  on by default), crowds also coordinate their movement and firing lines:
  melee Strogg fan out along flanking arcs into surround-ring slots instead of
  queuing in single file, ranged Strogg spread into crossfire angles and
  sidestep when a teammate steps into their line of fire, stationary Strogg
  yield doorways to rushing allies, hybrid melee-ranged Strogg (Grunts,
  Berserkers, Light Hover Tanks) open fire while wrapping around a crowded
  front rank, and spawn bursts prefer under-represented pincer bearings. They
  close in until they can attack, and drop off ledges to get to you. Monsters
  with guns shoot from further than in the campaign and open fire on you from
  the side as they run. They run rather than walk, and they shoot faster and
  harder the closer they are, starting from across the arena. They do not hide
  or hold back the way they do in the campaign. Monsters use jump pads and
  teleporters: one with no way to walk to its fighter heads for the pad or
  teleporter that gets it there soonest, and a teleporter does not deliver it
  while something stands at the exit. A fighter who is out of their reach even
  so is hunted by the monsters that can reach them, and a monster left
  stranded—or a wave that stalls with no combat—is automatically relocated
  back into the fight.

### What a run looks like

- New Strogg types join as the run goes on, and the weakest leave it. Strogg
  Marines and Failed Transfers come from wave 1, Shotgun Marines and Tactical
  Transfers from wave 2, Slimy Transfers, Machinegun Marines and Grunts from
  wave 3, Railgun Tacticals from wave 4, Berserkers and Gunners from wave 5,
  Iron Maidens from wave 6, Gladiators from wave 7, and the Light and Heavy
  Hover Tanks from waves 8 and 9. A type's first wave opens with a few of
  them. The Transfers stop after wave 10, the Strogg Marine after 12 and the
  Shotgun Marine after 14, and the heavier Strogg grow more common each wave:
  by wave 10 Gladiators and Hover Tanks are about a fifth of a wave, from wave
  13 about a third. Over The Awakening its five Strogg join from waves 5 to 11.
- **Champions** wear a glowing quad-damage shell. They are tougher, faster
  (1.15x–1.35x movement and attack speed as waves climb), and hit harder: three
  times their health, and at least 300 plus 10 a wave (that floor stops at
  600). A run has up to two before wave 12, and occasional ones after.
- **Powerups** work on the Strogg as on players: quad damage triples what you
  deal them, and invisibility hides you. A monster cannot see an invisible
  fighter unless it bumps into them, and for a second after they fire it only
  catches glimpses; one that loses its fighter looks for someone else. Active
  powerup timers pause between waves and resume when the next wave begins.
- **Boss waves** come every sixth wave from wave 6. The boss wears a haste
  shell, displays a top-screen health bar and HUD threat marker, and is
  announced as it arrives. Bosses are a shielded Gladiator, the Heavy Hover
  Tank, the Network Guardian and the Makron. Boss selection avoids immediate
  repeats across recent boss waves, checks upfront which boss hulls fit the
  map's navigation, and interleaves regular escorts if a tight arena delays
  boss placement past 6 seconds. Bosses gain +3% health per wave after first
  appearance (up to +50%), scale damage smoothly past wave 12 (up to 1.4x), and
  slowly regenerate health after a 3-second combat damage lull
  (`g_hordeBossRegen`) so passive kiting cannot wear them down for free. A
  fighter who deals more than half of a boss's total damage and lands the
  killing blow earns an extra life for the wave (reviving immediately if downed
  on the killing shot).
- **Themed & Wildcard waves.** Themed waves sometimes send a swarm of light
  Strogg, a melee rush, or a smaller heavy assault. Hosts can also opt into
  bounded **Wildcard Waves** (`g_hordeWildcardChance`, off by default): Clone
  Army (one eligible regular Strogg class floods the wave), Glass Cannon
  (regular Strogg have 0.45× health but deal 1.75× damage), Low Gravity (0.55×
  player gravity, client-predicted), Pinball Night (0.65× player gravity, 3×
  knockback on fighters, and 0.85× regular monster damage), Gauntlet Storm (4×
  Gauntlet damage and 0.65× non-Gauntlet damage against non-boss Strogg; bosses
  remain unaffected), and Get Over Here! (0.85× regular monster damage plus a
  capped pull toward the attacking Strogg on hit).
- A run lasts `si_hordeWaves` waves (12 by default). `si_hordeWaves 0` is an
  endless run that keeps getting harder until the fighters fall.

## Host

Horde runs on the stock deathmatch maps. Monsters need navigation (AAS) for
their size, and Quake 4 shipped none for its multiplayer maps. The first time
a Horde server loads such a map, it builds the navigation and saves it under
your save folder (`baseoq4/maps/`). That load takes about ten seconds longer;
later loads use the saved files. The navigation includes the curved
surfaces and solid scenery that Quake 4's campaign navigation leaves out, so
monsters walk around pillars and arches instead of into them; navigation
built by an older openQ4 is rebuilt once. Set `g_hordeBuildNav 0` to turn this off. A
monster type the map has no navigation for is left out of the run, so nothing
is ever spawned stuck in place. The `aasEnsure` console command builds a map's
navigation ahead of time:

```
aasEnsure mp/q4dm1 aas32 aas48 aas96
```

### Map-authored spawn anchors

Community maps can place optional typed Horde spawn anchors alongside normal
deathmatch spawns: `info_horde_spawn` (ground), `info_horde_flying_spawn`
(flying Strogg), and `info_horde_boss_spawn` (bosses). Supported entity keys:

- `horde_monster` / `horde_boss`: space- or comma-separated monster or boss IDs
  this anchor accepts (empty allows any matching its kind).
- `horde_min_wave` / `horde_max_wave`: optional wave window (`0` = unbounded).
- `horde_weight`: selection weight (default `1`).
- `horde_cooldown`: seconds before reusing this anchor (defaults to
  `g_hordeMapSpawnCooldown`).
- `horde_boss_health_mult` / `horde_boss_damage_mult`: per-anchor boss
  multipliers (`0.25`–`4.0`).

### Settings

| Setting | Default | What it does |
|---|---|---|
| `si_hordeWaves` | `12` | Waves in a run. `0` is endless. |
| `si_hordeStartWave` | `1` | The wave a run begins at, played as that wave always is: a later start brings more and tougher Strogg, and bosses and later types from the start. A finite run never starts past its last wave. |
| `si_hordeDifficulty` | `1` | Monster difficulty: `0` Easy, `1` Normal, `2` Hard, `3` Nightmare. Monster health x0.7, x1, x1.3, x1.6; their damage x0.6, x1, x1.4, x1.8; wave size x0.8, x1, x1.15, x1.3. |
| `si_hordeLives` | `1` | Lives each fighter has per wave. |
| `si_hordeAwakening` | `0` | Run over The Awakening and add its Strogg (see below). |
| `g_hordeMaxAlive` | `24` | Peak simultaneous monster cap reached by wave 10 (early waves ramp up steadily from 6 on wave 1). |
| `g_hordeLateMaxAlive` | `32` | The most the alive cap grows to after wave 12. |
| `g_hordePointsBase`, `g_hordePointsPerWave` | `6`, `5` | A wave's budget: eased gently on waves 1–4 for a calm start, then climbing steadily to wave 12. Each fighter after the first adds 40%. |
| `g_hordeContentPeak` | `12` | After this wave each wave's budget grows more slowly. |
| `g_hordeAdaptivePacing` | `1` | Smoothly adapt spawn cadence, alive cap, and slight next-wave budget to live combat pressure. |
| `g_hordeChampions` | `1` | Allow champions. |
| `g_hordeChampionForce` | `0` | Force a champion on every eligible non-boss, non-wildcard wave (useful for testing). |
| `g_hordeBossWaves` | `1` | Boss waves every sixth wave from wave 6. |
| `g_hordeBossForce` | (empty) | A boss every boss wave uses when it can: `gladiator`, `hovertank`, `guardian`, `makron`, `valkaryne` or `painlord`. |
| `g_hordeThemedWaves` | `1` | Allow themed waves. |
| `g_hordeWildcardChance` | `0.0` | Opt-in chance (`0`–`1`) of a bounded Wildcard modifier wave (`0` = off). |
| `g_hordeWildcardBossWaves` | `0` | Allow Wildcard modifiers to coincide with boss waves. |
| `g_hordeWarmupCap` | `4` | Max reward-free practice monsters alive during warmup (`0` disables). |
| `g_hordeRallyKills` | `12` | Base kills while someone is eliminated to rally a fighter back (scales with squad size, wave tier, and repeated rallies; champions count as 2). `0` turns rallies off. |
| `g_hordeRalliesPerWave` | `1` | Maximum eliminated fighters rallied back in one wave. |
| `g_hordeRallyProtection` | `2.0` | Seconds of damage immunity granted after a rallied fighter spawns in. |
| `g_hordeRallyHealthFraction` | `0.75` | Fraction of max health (`0.25`–`1.0`) a rallied fighter returns with (and 0 armour). |
| `g_hordeRallyLoadout` | `1` | Grant rallied fighters at most one modest, capped wave-tier backup weapon in later waves (skipped under fixed loadouts). |
| `g_hordeSquadRespawn` | `1` | Respawn returning and rallied Horde fighters beside a safe living squadmate when clear space exists (falls back to the safest spawn farthest from Strogg). |
| `g_hordeBossRegen` | `1` | Allow active bosses to slowly regenerate health after a 3-second combat damage lull. |
| `g_hordeRewardMagnet` | `1` | Gently pull newly dropped unobstructed Horde rewards toward the closest living fighter within 360 units. |
| `g_hordeGauntletShards` | `1` | Gauntlet melee kills scatter 2–6 armour shards scaled by monster point cost. |
| `g_hordeInterWaveHeal` | `25` | Health restored to battered surviving fighters between waves, capped at max health (`0` disables, skipped under Vampiric Damage). |
| `g_hordeWaveSurvivalBonus` | `2` | Flawless-wave bonus points (kills with zero deaths). |
| `g_hordeDropChance` | `0.3` | Base chance a regular kill drops an item. |
| `g_hordeDropProfileBias` | `0.85` | Probability a regular drop uses the killed monster's tailored drop profile. |
| `g_hordeChampionDropChance` | `1.0` | Base chance a champion drops a rich reward. |
| `g_hordeBossPowerupChance` | `0.35` | Chance a defeated boss drops a timed powerup instead of rich supplies. |
| `g_hordeItemRespawnScale` | `3.0` | Multiplier on non-weapon map pickup respawn times. |
| `g_hordeStreakStep`, `g_hordeStreakMaxTier` | `5`, `3` | Kills per kill-streak Momentum tier, and maximum tier (`0` disables momentum). |
| `g_hordeStreakScoreBonus` | `1` | Bonus score points per kill per active Momentum tier. |
| `g_hordeStreakDropBonus` | `0.08` | Extra item drop chance per active Momentum tier. |
| `g_hordeStreakUpgradeChance` | `0.20` | Per-tier chance a dropped item upgrades one step up its value ladder. |
| `g_hordeMomentumMessages` | `1` | Show center-print notices when reaching a new Momentum tier. |
| `g_hordeMarkThreshold` | `3` | Show HUD threat markers on remaining monsters once spawning ends and at most this many survive (`0` = bosses only). |
| `hud_hordeRadar` | `1` | Client HUD tactical radar placement (`0` off, `1` top-left, `2` top-right, `3` bottom-left). |
| `hud_hordeRadarScale` | `1.0` | Client HUD tactical radar size multiplier (`0.7`–`1.6`). |
| `hud_hordeRadarRange` | `1400` | Client HUD tactical radar detection range in world units (`600`–`3000`). |
| `g_hordeTargetModel` | `1` | Strategy-driven bounded utility targeting with reachability gating and switch hysteresis (`0` uses the simpler legacy target picker). |
| `g_hordeTargetSpreadWeight` | `512` | Target spreading strength across living fighters. |
| `g_hordeTargetAggression` | `1.0` | Weight multiplier on fighter threat (powerups, weapons, streaks, firing). |
| `g_hordeTargetOpportunism` | `1.0` | Weight multiplier on fighter vulnerability (low health/armour, hurt, last life). |
| `g_hordeSwarmCoord` | `1` | Swarm crowd coordination (surround rings, ranged crossfire, crowd steering and yielding). |
| `g_hordeRouteBudget` | `24` | Max AAS reachability queries per server frame during periodic retargeting. |
| `g_hordeMapSpawnChance`, `g_hordeMapSpawnCooldown` | `0.75`, `3.0` | Probability of using eligible map-authored `info_horde_*` anchors, and default anchor reuse cooldown in seconds. |
| `g_hordeSpawnMinDist` | `384` | Closest a monster spawns to a living fighter. |
| `g_hordeCorpseTime` | `6` | Seconds a corpse stays. |
| `g_hordeStallTime` | `30` | Seconds a monster nobody can see may stand still before it is moved (also feeds the wave-level stall watchdog). |
| `g_hordeRetargetTime` | `6` | Longest a monster goes without choosing its target again (it normally chooses every two seconds). A monster with no fighter it can shoot or reach for six seconds out of sight, or twenty in sight, is moved to where it can. |
| `g_hordeBuildNav` | `1` | Build missing monster navigation while a map loads. |
| `g_hordeSeed` | `0` | Fixes the run's random choices; `0` picks new ones each run. |
| `g_hordeForceRun` | `1` | Monsters run everywhere they have a run animation, instead of walking near their goal or past obstacles. |
| `g_hordeAggressiveRange` | `1500` | Distance from which a monster's attacks come faster and harder as it closes in; `0` keeps each monster's own. |
| `ai_mpComplexThinks` | `6` | Monsters that think in full (look, choose a tactic, decide on an attack) each server frame; the rest only keep moving until their turn. Raise it for sharper monsters at some server cost. |
| `g_hordeDebugDamage` | `0` | Logs every hit on a monster to the console and log: the time, the monster, the attacker and the weapon. |

`hordeStatus` prints the current wave, active wildcard modifier, boss health,
HUD threat marker and radar contact counts, adaptive pacing multiplier, how often monsters have
hurt fighters this wave, and what the first monsters are doing, including
whether each one has a route to its target (`hordeStatus all` lists every one). For
comparing monster changes, `g_hordeTestTarget 1` (a cheat) pins every fighter
at the spawn spot most others can walk to and stops monsters hurting them;
`tools/tests/mp_horde_combat_bench.py` runs Horde that way over several seeds
and reports how much damage the monsters deal, how many of them reach the
target and how fast. `hordeKillAll` ends the current wave
by killing its monsters, which helps when testing a map.

## Horde over The Awakening

With **The Awakening** installed, a host can set `si_hordeAwakening 1` before
starting a Horde server. The server then runs over The Awakening's content.
Its Strogg join the run: the Elite Grunt, the Retch, the Elite Gunner, the
Walker and the Tank. Its Valkaryne and Pain Lord join the boss waves.

Running over The Awakening changes the content every player loads, so **every
player needs The Awakening installed** to join:

- The server browser hides Horde over The Awakening servers from players who
  do not have it, and labels them for players who do.
- A player without The Awakening who connects directly, for example by
  address, is told why and not connected.
- A player who has it follows the server into The Awakening's content, as
  they would follow a server running a mod, and leaves it again on their next
  connection elsewhere.
- A multi-view demo of such a match mounts The Awakening the same way when
  it plays, from **Demos** or `playMVD`. Without The Awakening it is refused
  with that reason.

A host without The Awakening who sets `si_hordeAwakening 1` gets a warning,
and the server runs Horde with Quake 4's Strogg only. Outside Horde,
multiplayer still never runs over The Awakening.
