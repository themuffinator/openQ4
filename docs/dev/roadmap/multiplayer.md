# Multiplayer bots Arena and demos

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [competitive closure audit](../competitive-match-reference-audit.md),
[bot implementation](../mp-bots.md), [Arena ceremony](../arena-campaign-ceremony.md),
[demo architecture](../multiview-demos.md), [MVD qualification](../mvd-qualification-2026-09-07.md),
[liquid implementation history](../archive/2026-10-18/plans/2026-08-07-liquid-support.md),
[human qualification checklists](../mp-human-qualification.md).

Current delivery scope, 28 October: the user deferred real WAN and
cross-architecture peer qualification for now. MP-07/MP-08 retain those gates for
future support qualification; local implementation, simulation and current-host
checks continue. This deferral does not promote prediction/rewind defaults or
claim peer combinations that have not been tested.

Human gates, 5 November: the owner chose to run, in person, the gates that need
a person or physical hardware. These are keyboard/controller workflows, Arena pause
and audio endpoints, real swimming and effects by eye, weapon visuals, physical
networks and bot difficulty. They follow the
[human qualification checklists](../mp-human-qualification.md), because automated
fixtures never synthesize input. Each such gate stays open until its checklist
result is recorded.

Reference comparison, 15 November: the multiplayer offering was compared with
Quake II Rerelease and Muff Mode, CPMA and Q4MAX
([record](../competitive-match-reference-audit.md#reference-comparison-against-quake-ii-rerelease-muff-mode-cpma-and-q4max-15-november-2026)). MP-12 through MP-20 take the
gaps in features and play experience; MP-21 through MP-24 take the demo
format's standardization, backward compatibility, robustness and storage
efficiency. They add scope. They close nothing and reopen nothing that MP-01
through MP-11 recorded, and casual servers keep their current behaviour until
an option is turned on.

## MP completion checkpoints

**Estimate: 55%; 3/26 tasks closed.** The eleven original tasks stand where
they were (80% against their own scope); the 15 November comparison added
thirteen items that are mostly unstarted, MP-25 (splitscreen, added the
same day, with a staged plan since 21 November) is not started, and MP-26
(Horde, added the same day) has a playable first slice since 30 November. Most shipped systems work and have
substantial local evidence. MP-02's final long-match/catalog safety checks pass, with its timing
contention caveat accepted for closeout; controlled timing remains unqualified.
Simulated networking does not close physical peers. The 28 October
WAN/cross-architecture deferral remains in effect and does not promote
prediction/rewind defaults.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| MP-01 — Partial | Roster/identity/vote fixes; eight live edge scenarios, failed-map retry, writer fault controls, live team-forfeit side ballots and post-commit map-load release pass scoped checks; side ballots pass on OpenGL and Vulkan. | Physical keyboard/controller flows ([checklist](../mp-human-qualification.md#mp-01-competitive-match-control-by-hand)) and other platforms. |
| MP-02 — Closed with accepted timing caveat | Final `f6aa481e6` four-map long matches and all 33 catalog variants pass death/duration checks with zero navigation deaths after strict policy-2 assessment; targeted recovery, traffic and Windows/Linux controls pass. | CTF3 timing meets numerical limits but SP contention invalidates controlled qualification; no uncontended repeat was completed. Owner accepted this caveat for closeout; failed report retained, other maps/platforms unqualified. |
| MP-03 — Closed | Trench jumps and debug-pool defects fixed; route-cost, collision, graph/cache and ladder/lift subjects have recorded dispositions. | Custom lifts remain unsupported; final safety evidence and the accepted timing-contention caveat are recorded under completed MP-02. |
| MP-04 — Partial | Arena audio pause/result persistence, in-place restart and ceremony disconnect/quit preservation checked. | Physical navigation and endpoint loss/return ([checklist](../mp-human-qualification.md#mp-04-arena-by-hand)); retain failure-path and UI/audio dependencies. |
| MP-05 — Closed at selected scope | Seek repairs, quota/retention policy and MVD 1.3 markers/keyframes/late-join identity/autotracking pass selected runtime checks. | Reverse scrub, timedemo, AVI, thumbnails and named list remain deferred; 1.3 Vulkan/Linux/macOS playback breadth belongs to release qualification. |
| MP-06 — Partial | Static-liquid compiler output, bot swimming, remote air/HUD/demo state, muffle and projectile crossings checked; player swimming, climbing out, drowning and the wade sound pass under `in_movementProbe` on OpenGL and Vulkan after the floor-slide and lava/slime haze fixes. | Real keys/controller, hearing the sounds and a by-eye pass at play distance ([checklist](../mp-human-qualification.md#mp-06-swimming-and-liquid-effects-by-eye)); swimming as a remote client (prediction) is unexercised. Captured splash/bubble presentation passes after the slime/lava splash fix. Swimming monsters, new animations and moving volumes remain deferred. |
| MP-07 — Partial | Coupled pose-age/rewind, signed timing controller, impairment simulation and weapon geometry fixes tested; the firing player's own hit-scan shots are predicted on the fire frame and pass loopback, impaired and Vulkan captures; the weapon for a new life raises with the server's, so a burst held through a respawn stays on the server's frames, also when jitter drops the snapshot before or after the respawn; the server's aim stays with the client's after a client stall (one HUD artwork parse a level, HUD views built at spawn, a controller that recovers from hitches); long client frames no longer make commands late (a prediction margin from the client's frame times, whole bursts per packet); a snapshot read between tics is replayed before it is drawn and a resync starts from the target (14 November audit); defaults remain off. | By-eye pass with real input, teleporters and a moving gauntlet target ([checklist](../mp-human-qualification.md#mp-07-weapon-visuals-under-prediction)); remote weapon play passes from spectator captures after the casual follow fix; real WAN and default promotion only when selected and qualified. |
| MP-08 — Partial | Local IPv4/IPv6 pure/discovery/reconnect/content checks, family fallback and fragment repair pass; Windows/Linux peer evidence exists. A 12-player match holds over a simulated 1280-byte path on IPv4 and IPv6, and over IPv6 even when the path drops IP fragments (connection replies fit one packet). The 14 November audit fixed the channel, server, client and replication defects that need no new network format, and protocol 2.42 (15 November) made the ones that did: keyed channel packets, a hit-confirm counter, 16-bit velocity and direction fields, one fragment size for both families (1,132 bytes) and a command-slack report; 2.41 demos still play. | Physical MTU/multi-record DNS, a real NAT64 or fragment-dropping IPv4 path, cross-machine load and the elevated retail-binary run ([checklist](../mp-human-qualification.md#mp-08-real-network-conditions)); deferred WAN/other-architecture peers; the snapshot base still travels by reliable message. No interoperability claim. |
| MP-09 — Partial | Aim/turn/trigger fixes and five-level combat ladder measured over a round robin. | People verify skill 1 accessibility and skill 5 difficulty/fairness ([checklist](../mp-human-qualification.md#mp-09-bot-difficulty-against-people)); retune from that evidence. |
| MP-10 — Partial | Buying offers Quake 4's or The Awakening's rules as one server option; the catalog, prices, awards, mods (networked and carried over a death) and the retained buy card pass contract, native and gate checks and OpenGL and Vulkan gameplay captures, including a remote client; CTF buying matches start again. | Play with real keys and a controller and judge the four mods in play by eye; UI register acceptance for FLOW-010 and a visual-spec record of the card. |
| MP-11 — Partial | Classic ruleset (`si_ruleset 1`): definition overlay, blaster start, tiered armour, Quake 2 health and mega health, Quake 2 weapon/ammo numbers, stair double jump, Threewave CTF scoring and the grappling hook, with Create Server and Controls rows; host, bot and predicted remote-client runs pass. Bots use the hook as a route shortcut; the hook rides movers and lets go on teleport. | Real-input play (hook feel, double jump on stairs, weapon balance on the stock maps), Classic pickup names. |
| MP-12 — Partial | `callvote`/`cv`/`vote` with eleven new vote words, `g_votePercent`, `g_voteLimit` and `si_spectatorVote`; casual team timeouts (`si_timeouts`, `timeout`/`timein`) and a console `pause`; `si_spectatorLock`, `g_inactivity` and `g_pauseOnDisconnect`; contract, electorate harness and a hidden listen-server smoke pass on OpenGL. 20 November: the in-match Vote page offers the casual votes (next map, random map, round limit, overtime, ruleset, Instagib, ready all, coin toss) and Create Server sets the timeouts, the spectator lock and the idle timeout. | Vulkan, dedicated (beyond the intermission) and real-input runs; the Match Control card's casual lock toggle by eye. Team locks, `forfeit`, Duel timeouts, the admin's match commands and `players` landed 30 November ([record](../mp-match-commands.md)). The `mute`, `modifier`, `preset`, `arena` and `spectatorchat` votes and their Vote page rows landed 23 November, and the intermission's next-map announcement and awards reel (`g_intermissionAnnounce`, off by default) the same day; Next Game, the review's early exit (`g_gameReviewReady`), 30 November. |
| MP-13 — Partial | One map database in the game module (`mapdb.txt` over discovered mapDefs): player bounds, modes, per-map settings applied at load and reverted after; the rotation, the player queue (`mymap`), the end-of-match pick (`mappick`), `si_nextMap`; votes, the Vote and Admin pages, the series pool, `PickMap` and the server card read it. Contract, core harness and a dedicated-server smoke with bots pass. | Create Server's catalogue and levelshot list (engine side, still its own mapDef filter) and its map-cycle field; a retained page for the queue and the pick (Create Server sets `g_mapRotation` and `g_mapQueue` since 20 November); a browser map filter; play by people; other platforms. |
| MP-14 — Partial | One modifier layer latched with the game type on every peer: Instagib, Quad Hog, Vampiric Damage, Weapons Frenzy, ten single-weapon arenas, a powerup switch, self-damage, knockback and fall-damage percentages and a weapon respawn time; eleven built-in presets and server-authored `presets/<name>.cfg` behind an allow list; Create Server's Modifiers tab, the match title, the loading card and the browser's rows and details card show them; contract and scripted bot and remote-client runs pass. | Match-rules fields so a managed match's digest records them (the `modifier`, `arena` and `preset` votes landed 23 November); Last Man Standing; a hog marker; Vulkan, dedicated-server and real-input passes for each modifier, and the percentages in play; the UI register's record of the Modifiers tab and its caption size. |
| MP-15 — Partial | Crosshair options, hit marker and damage numbers, brightskins/outlines/rimlights, forced models, lagometer, speed and input displays, four layouts, awards. Landed 15 November: chat tokens (`#h #a #w #l #n`) expanded on the sender, with place names taken from the map's own landmarks; hit sounds by damage (`hud_hitSound`, two tone sets made from Quake 4's own hit sounds, armour variant kept); a weapon preference order (`ui_weaponOrder`) for pickups and the empty-weapon fallback; ammunition beside the crosshair and a crosshair-name option; team info sent to team mates, so the Competitive team list is right across the map and names where each player is; a server item-timer policy (`si_itemTimers`: nobody, spectators, everyone) enforced where the list is sent, with the timer list and the time of day in all four layouts; `si_maxBrightskin` and `si_forcedModels`. The cores have a native test, the wiring is pinned, and a two-client smoke passes on OpenGL and Vulkan. Landed 17 November: smart weapon switching after WORR's (`ui_autoSwitch` 0 never, 1 always, 2 smart and the default, with a one-time move of profiles on the old default `1`; core `MPSmartSwitchAllows` in `mp/WeaponOrder.h`, natively tested), a three-way Auto Weapon Switch row in both interfaces, a Last Weapon Controls row (`_impulse51`, now live in single player too) and Quake Live-informed default keys (`G` last weapon, `Mouse4` grappling hook). | A person judging smart switching in a live match; A person judging hit tones and tokens in play; (menu rows landed 20 November: the HUD options on Player Setup's HUD tab and the in-match Settings page's HUD section, Weapon Order's dialog on both PLAYER pages, and Item Timers, Highlight Limit and Allow Forced Models on Create Server); UI-11 register rows and visual-spec text for crosshair ammunition and team locations (the timer list's, with symbols, places and progress, landed 23 November as `FLOW-074`); 4:3 captures; a team list outside the Competitive layout and in the stock interface; the empty-weapon fallback in a live match; team info and held-timer states in demo playback; cosmetic limits beyond the player's own game module; editor placement (UI-06). The frag line and match clock were already Quake 4's. |
| MP-16 — Partial | Follow by slot or name with a named list; live auto-follow in five modes (killer, action, leader, powerup, flag) with manual override; first-person, third-person and chase follow views and a death camera; a free-camera speed setting; a casual caster view (`g_casterAccess`, `caster on`) with both sides' vitals; a typed live event stream on servers and clients (`g_matchEventStream`) with a sample overlay; a notice when spectator chat is kept from players. Casual spectators are neutral, a broadcaster who joins the game loses the role, and follow requests are no longer lost between frames. Three contracts and a two-client live smoke pass on OpenGL and Vulkan. Landed 23 November: Competitive's scoreline for Duel, Tourney and the team modes (large scores beside the timer and each side's roster of up to four players with weapon, health and armour where the viewer may see them, both sides for a spectator, and a skull for the dead; deathmatch keeps the standing and timer top-leading), and item timers with symbols, places and respawn progress over a spectator's trailing list (visual spec 1.47, register revision 27: `FLOW-073` supersedes `FLOW-058`, `FLOW-074`, both pending); native checks, the client-options smoke's respawn-length check and Duel and Team DM spectator captures at 16:9 and 4:3. Revised the same day on review: tiles name players by initials with a weapon-colored ammunition bar (team info now carries ammunition, also to spectators on casual servers), the side team lists are gone, and kill feed lines slide in and glide up (visual spec 1.48, register revision 28: `FLOW-075`, `FLOW-076`); team mates' places list under their tiles (visual spec 1.49, register revision 29: `FLOW-077`). | Human judgement of the scoreline while casting, captures at 21:9 and 9:16, and the rosters in MVD playback; the named list as a menu page (UI-11; Spectator Speed and Follow View are menu rows since 20 November); the three new camera modes in MVD playback; play by people with real input; other platforms; multi-POV and delay stay OPT-04. |
| MP-17 — Partial | Decision (user, 23 November): an identity on by default, one Ed25519 key per server derived from a seed kept on the player's computer. A one-time challenge bound to the server's id, the slot and the connection; `status` shows it; identity bans beside address bans (`ban id:`), applied on proof; a casual leaver's team and score kept for `g_reconnectRestore` seconds and given back by identity or by `ghost <code>`; a local ranking table (`g_ranking`, Elo K 48 then 32); the player's own history (`history`); `identityReset`; Player Setup's Player Identity. RFC 8032 vectors, a native core test, a contract and a dedicated-server smoke pass on Windows. | The awards reel and a `stats` command with accuracy; casual exports in the managed schema-v2 JSON with a summary and a catalogue; Duel queue places and round inventories on return; Tourney ratings; a reviewer's pass over the key protocol; Steam identity (STEAM-02); other platforms; nothing uploaded. |
| MP-18 — Partial | rcon2, the Admin page's kick/ban/switch, PBKDF2 referee, voice mute, `si_motd`. 22 November: bans by address and range with an expiry and a reason (`ban`, `unban`, `banlist`, a text `banlist.txt` that takes over Quake 4's binary one; the Admin page's Ban now bans), a text mute that follows the address (`mute`, `unmute`), the chat flood window (`g_chatFlood*`), the name policy (`g_reservedNames`), `net_serverMaxClientsPerAddress`, `status` with addresses and the NDJSON admin log; then the `mute` vote (`callvote mute`, `g_voteMuteMinutes`), graceful shutdown (`serverShutdown match|now|time|cancel`) and the engine's own `kick` in the log; then the match log (`g_matchLog`, the live event stream's events appended to `logs/match.ndjson`) and an atomic write of `banlist.txt`; then the admin role (`net_serverAdminPassword`, `admin`: the referee's challenge and response with a second password, then kick, mute and capped bans of connected players from the admin's own console, `g_adminMaxBanMinutes`); then an audit that fixed what two independent reviews found (commands read their line as typed, an unreadable ban list is never written over, IPv6 `/64` for bans, mutes and the limit, engine-accurate name rules, the host's `admin list|revoke|off`). The core and the ban file reader have native tests, the commands and call sites are pinned, and a dedicated-server smoke passes on Windows over loopback ([record](../mp-moderation.md)). | A menu for admins who log in with `admin`; Linux, macOS, IPv6 and a real remote address. A ban's length and reason on the Admin page and the Vote page's mute row landed 23 November. |
| MP-19 — Partial | Browser with favourites, filters, find player and tiles; LAN scan. 23 November: an openQ4 master program (`tools/master/openq4_master.py`: challenge-verified heartbeats, the legacy and the extended list, a JSON list for HTTPS) and the browser's HTTPS fallback (`net_serverListUrl`, merged with the master's list); the user chose to keep id's master as the default and the list address empty until the project's hosts are chosen. | A discovery service the project controls with a list fallback, recent servers, region sorting; a fresh install on each platform finds a server. |
| MP-20 — Not started | Stock Quake 4 physics; Classic double jump and hook; `pm_jumpheight`, `pm_slidevelocity` and `pm_powerslide` synced. | Retail 1.4.2 movement parity evidence on the stock maps at 30, 60 and 90 tics; an optional ProMode-style movement ruleset the bots use. |
| MP-21 — Partial | Render v14 block container with keyframes, 64-bit files and `compressDemo`; MVD 1.3 records with CRCs and readers for 1.0 to 1.2; the update policy. | One container for every stream, `demoConvert`, the format registry, per-version golden fixtures, byte-identical cross-platform reads in CI. |
| MP-22 — Partial | Server MVDs with markers, keyframes and auto-tracking; render demos record the local view; a deck with pause, speed, step, seek and follow. 23 November: a player records their own view on any server (`record`, `stopRecord`) as a client-view MVD and plays it back as that player; `demoExport` writes PNG pictures and a WAV sound track; `recordVideo`, `aviGame` and `aviDemo` record MP4/MKV/WebM/MOV/AVI/GIF video with sound; retail Quake 4 render `.demo` files and Quake 4 1.4.2 `.ndmo85` network demos play. | Client-side recording on any server, autoaction, named list, reverse scrub, `timeDemo` for MVD, video and image export, thumbnails and metadata; the retail-demo decision. |
| MP-23 — Partial | The render container packs its stream 4.78:1; joints are predicted (v12). | MVD compression and field encodings, 2D/sound/effect encodings, `demoStats`, budgets and targets met byte-exact. |
| MP-24 — Partial | Native codec flips, truncations and hostile payloads; MVD cut points and recovery; damaged render files play on. | One fuzz corpus for every reader; MVD worker-thread, 64-bit and hours-long recordings; cheats-off, under-load, Vulkan/Linux/macOS/ARM64 recording and playback; cross-platform determinism; a listening check. |
| MP-25 — Not started; staged plan 21 November | Survey: the server already runs networkless local clients (bots through `InitLocalClient`), and `Draw( clientNum )` and `renderView_t`'s viewport rectangle exist. One human local client, one command generator, one open gamepad, one listener and one active GUI; `src/mpgame/` asks who is local on about 730 lines; whole-target post passes; temporal history slotted only for VR eyes. | Decisions D1-D6 (remote transport, seat identity, stock-interface policy, listener model, keyboard seat, automated seats); then the stages: seats and input, listen-server seats, split views, HUD and menus, audio, remote servers, spectating and demos, cost and qualification. |
| MP-26 — Partial (first slice, 30 November) | `GAME_HORDE` (`si_gameType Horde`, all fighters on the Marine side, not a team mode) on the round machine: waves count down, go live and end cleared or lost; lives per wave (`si_hordeLives`, including countdown joins), squad-side respawn (`g_hordeSquadRespawn`, fallback farthest from Strogg), earned escalating FIFO rallies (`g_hordeRallyKills` base 12 scaling with squad size, wave tier, and repeated rallies; Champions count 2, boss kill completes active rally; post-spawn `g_hordeRallyProtection`, battle-scarred `g_hordeRallyHealthFraction` 0.75 + 0 armor + single capped wave-tier backup weapon via `g_hordeRallyLoadout`), desertion defeat when all human fighters leave a human-joined run, finite (`si_hordeWaves`) and endless runs, kill/champion/boss scores (with co-op death scoring so Strogg kills never subtract suicide points and `si_teamDamage` teamkills penalize the teamkiller), Boss >50% damage carry extra life (`#str_41469`), cross-wave kill-streak momentum tiers, modifier- and map-weapon-filtered monster-profiled drops, Gauntlet melee armor shard bursts (`g_hordeGauntletShards`), consumer-aware unobstructed drop reward magnet (`g_hordeRewardMagnet`), boss powerup drops, combined wave-clear + flawless bonus + wave top slayer shoutout, inter-wave breather recovery (`g_hordeInterWaveHeal`), powerup pause, match-pause timestamp shifting (`ShiftMatchTime`), slower non-weapon item respawns (`g_hordeItemRespawnScale`), unranked/no-awards-reel gating, split-monster adoption (`RegisterAuxiliaryMonster` for `monster_failed_transfer_torso`) & corpse clean-up, escalating stall relocation, warmup practice monsters (`g_hordeWarmupCap`), and strategy-driven targeting with reachability gating and switch hysteresis (`g_hordeTargetModel`) plus swarm coordination (`g_hordeSwarmCoord`). The asset-free director (`src/game/mp/HordeDirector.h`): calm opening waves (1–4 eased in budget, burst size, cadence, and simultaneous alive cap ramping from 6 to 24 by wave 10, with adaptive speedup capped `<= 1.0` on waves 1–2 and champions/wildcards held until waves 3–4) building steady wave-to-wave momentum to wave 12 (`66` base pts) and late taper, fighter and map scaling, live adaptive pacing (`g_hordeAdaptivePacing`) with bursts, an alive cap bounded by the measured MP-08 snapshot model (`src/game/mp/HordeSnapshot.h`: `65B` full / `21B` moving delta / `32` worst-case 3-fragment cap), unlocks with featured first spawns, roster variety, champions (quad shell, health, damage, and 1.15x–1.35x speed), three themes, opt-in bounded Wildcard Waves (`g_hordeWildcardChance`: single-source `WildcardInfo()` table for Clone Army, Glass Cannon, Low Gravity, Pinball Night, Gauntlet Storm [bosses exempt], Get Over Here! with client-predicted low gravity), scheduled boss waves every sixth wave from four stock profiles (`monster_gladiator`, `monster_big_hh_tank`, `monster_network_guardian`, `monster_makron_jr`) with `idAI` spawnclass validation, repeat-window avoidance, damage scaling, 3s-lull health regeneration (`g_hordeBossRegen`), boss spawn-slot interleaving (6s exclusive -> escort interleave -> 30s/8 abandon), and regular spawn-failure relief ladder (12s/8 relaxed -> 60s/30 forfeit); contracts `openq4-horde-director`, `openq4-horde-swarm`, `openq4-horde-snapshot`, and `openq4-horde-radar`. Monsters on the wire (`ai/AI_Network.cpp`): pose, health, life state, marker and four animation channels; client replicas validate finite snapshot poses, snap pose before ragdolling newly-entering corpses, ease, replay animations, run presentational frame commands, start/stop local `snd_ambient`/`SND_CHANNEL_HEART` loops, receive rate-limited server broadcast weapon/shield/pain/death sounds without duplicating frame commands, and ragdoll locally; server-side hitscan lag compensation rewinds up to 64 active Horde monsters (physics + `combatModel`/`renderEntity`). Presentation & Presets: native 45-degree chamfered octagonal Tactical Radar (`src/game/mp/HordeRadar.h`, `MSG_HORDE_RADAR` 4-byte packed non-PVS contact stream at 4 Hz, double-precision sweep angle + fast-turn `RadarBeamCrossed`, heading-up FOV cone, phosphor sweep, concentric range ring, boss/champion/Strogg/Marine squadmate blips with `^`/`v` elevation carats, octagonal rim clamping, chamfered range footer pill with full bottom-left `hud_hordeRadar 3` clearance, configurable `hud_hordeRadar`/`Scale`/`Range`), Boss Health Bar (continuous smooth trailing damage drain, low-HP pulse, spectator visibility), active Wildcard pill, live Rally progress bar, personal Momentum tier badge, and 3D-projected threat markers (bosses, champions immediately, and final monsters) in `ObjectiveMarkers.cpp`, hitmarkers/damage numbers/tones, Vampiric and Instagib support, `WAVE X OF Y` + lives HUD line, working stock + remastered Horde scoreboards (including stock eliminated greying) and co-op `VICTORY - N waves survived` / `DEFEATED` retained summary banner (`MSG_HORDE_OUTCOME`), and built-in MP-14 presets (`horde`, `hordeendless` + `si_horde*` preset keys, synced to Create Server). Navigation & anchors: `aasEnsure` compiles missing aas32/48/96 into the save path while a Horde server loads; static-geometry upfront boss hull-fit catalog & pad/teleporter link checks, hazard-rejecting spawn placement, and optional map-authored spawn anchors (`info_horde_spawn`, `info_horde_flying_spawn`, `info_horde_boss_spawn`). The Awakening: `si_hordeAwakening` runs the server over q4xbase and adds five Strogg and two bosses; clients without it are hidden by the browser and refused at connect, clients with it follow (`net_serverAwakening`), running with fs_game q4xbase as its campaign does; the filesystem allows that in multiplayer only for this case. Evidence: `openq4-horde-director`, `openq4-horde-swarm`, `openq4-horde-snapshot` (`full=65B, idle=7B, move=21B, trans=32B, steady32=2076B, burst32=3380B, cap=32`), `openq4-horde-radar`, `openq4-objective-marker-layout`, `mp_match_polish_contract`, `mp_create_server_contract`, and `competitive_match_localization` all pass; `mp_horde_smoke.py --client` passes three waves on `mp/q4dm1` (zero errors), live Wave 6 Gladiator & Heavy Hover Tank boss + Wildcard + multi-life squad respawn + rally smoke (`boss_hp=3850` unaffected by Glass Cannon, `VICTORY - 6 WAVES SURVIVED` co-op summary with non-negative scores, 12 client replicas, zero failures), Boss + Wildcard + Champion rotation across `mp/q4dm1`–`q4dm3`, plus natural `--natural --client` bot runs without `hordeKillAll` winning a finite 2-wave run on `mp/q4dm1` and rotating cleanly to `mp/q4dm2` (233 broadcast sounds, 60 client samples, 0 nudges) and losing an endless Nightmare wave-10 run on `mp/q4dm4`->`q4dm5` (44 client samples, 16 replicas); `mp_horde_combat_bench.py` passes 4/4 runs comparing `g_hordeTargetModel 1` vs `0` and swarm coordination A/B benchmarks raise DPS +28.8% on `mp/q4dm4` and +36.7% on `mp/q4dm1`; over The Awakening (`--awakening-path`) both peers mount it, 19 of 19 types are fielded and two waves pass; a client without it (`--client-without-awakening`) is refused with the localized reason. Multi-view demos of it (7 December) mount The Awakening on playback from the recording's server info (`PrepareRecordedCampaign`) and are refused with a localized reason without it; headless `playMVD` and Demos-menu probes of `dm1_awak_w8` play on a plain client. | Awakening ammo fix (7 December): Horde over The Awakening stopped about 25 s into a run with `Unknown ammo type 'ammo_napalmgun'` on every map once bots weighed their weapons (all three trailer takes, from waves 6, 8 and 18). The bots' weapon cache (`BotWeaponSlotCache`, `Bot.cpp`, since 5 December) looked up the ammo of every weapon it knows, the napalm gun included; The Awakening's player has no napalm slot and its `ammo_types` gives index 11 to the spike gun, yet Quake 4's `weapon_napalmgun` def still resolves. The cache now resolves only the weapons the player def carries. Over The Awakening, the 1.4 patch's napalm gun and napalm ammo on `q4dz1`-`q4dz4` are placed as The Awakening's goob gun and goob ammo (`OpenQ4_SubstituteAwakeningPickup`, `SpawnMapEntities`, before the def lookup so server and clients spawn the same entity); its own `q4xdm*` maps shadow the patch maps of those names and already carry the goob gun. As a fallback, any other weapon or ammo pickup whose ammo the game's `ammo_types` does not declare is left out at spawn (`InhibitEntitySpawn`, `rvWeapon::IsAmmoTypeDeclared`). Stock Quake 4 declares every ammo it hands out and keeps every pickup unchanged. `mp_horde_smoke.py` gains `--start-wave` (with `si_hordeLives 9`) and, without `--client`, sets `si_allowNoHumans` after the map loads: bot-only runs had waited in warmup since 2 December. Evidence: over The Awakening from wave 8, `mp/q4dm1`-`q4dm6`, `q4dm9` and `q4dm11` pass waves 8 and 9 with zero errors (19 of 19 types fielded); `q4dz1` loads with its two napalm guns and two napalm ammo packs placed as goob gun and goob ammo (533 spawned, 15 inhibited, the same as stock, which places no substitute) and no error, though Horde's match rules refuse the DeadZone map so its run stays in warmup; stock `q4dm4` from wave 8 passes. `q4dm7`, `q4dm8` and `q4dm10` are still unmeasured: `aasEnsure` crashes compiling their aas96 (heap corruption, also on the unmodified build and without The Awakening). Open: the bots' weapon table has no entries for The Awakening's spike, goob and freeze guns. Twelfth round (3 December, robustness & refinement audit): unified all Wildcard runtime hooks (`HordeDirector.h`, `Horde.cpp`) onto `WildcardInfo()` (`nonGauntletMult=0.65f` for Gauntlet Storm with bosses explicitly exempt, Pinball Night `0.65x` gravity / `3.0x` knockback / `0.85x` damage, Glass Cannon `0.45x` HP / `1.75x` damage, Get Over Here `0.85x` damage + living-victim guard) and re-enabled `UpdateGravity()` in `idPlayer::LocalClientPredictionThink` so remote clients predict Low Gravity and Pinball Night accurately; fixed co-op Horde death scoring in `idMultiplayerGame::PlayerDeath` (Strogg monster kills with `killer == NULL` no longer subtract `-1` suicide score/plum, and `si_teamDamage 1` friendly-fire kills penalize `-1` instead of awarding `+1`) and added replicated `MSG_HORDE_OUTCOME` so `PublishRetainedSummary` shows localized `VICTORY - N waves survived` / `DEFEATED - every fighter has fallen` instead of FFA `<player> WINS!`; added `rvHordeGameState::ShiftMatchTime` to shift all director/boss/monster/client/spot/anchor/magnet timers cleanly across match pauses; adopted dynamically split Failed Transfer torsos via `HordeRegisterAuxiliaryMonster` / `RegisterAuxiliaryMonster` (`Monster_FailedTransfer.cpp`, `Horde.cpp`) so split torsos inherit targeting, hit feedback, scaling, radar tracking, and end-of-wave cleanup; hardened `BuildBossPlacementCatalog` and `BuildLinks` against players/bots blocking spots via `HORDE_STATIC_MASK`, rejected lava/slime hazards and steep side-step drops in `FindReachingSpawnPoint`, added map-anchor pincer spread + relaxed fallback, preserved cross-wave Momentum kill streaks, fixed mid-wave joiner FIFO rally stamping and sealed-slot life clearing, added active-wave human desertion check in `CheckRoundEnd`, fixed symmetric heavy/boss target load comparison, melee ledge-bait sticky-close, `SetHordeLastAttacker` on non-pain hits, and `RecoverStalls` full state reset; made drops & reward magnet modifier- and consumer-aware (`DropIsHealth`, `DropAllowedForAmmoMask` fixed-loadout `0u` + Vampiric `allowHealth=false`, `HordePlayerCanUseDrop`, `PickupInhibited`), hardened `idAI::ReadFromSnapshot` (finite pose validation, pose snap before ragdoll on PVS entry, `SND_CHANNEL_HEART` stop) and `SendInitialState`/`PackState`/`UnpackState` overflow & bounds safety; fixed stock DM scoreboard eliminated greying (`MultiplayerGame.cpp`), smooth continuous Boss Health Bar damage-drain trail, double-precision radar sweep + fast-turn `RadarBeamCrossed`, and bottom-left `hud_hordeRadar 3` footer pill clearance (`HordeRadar.h`, `ObjectiveMarkers.cpp`). Verified: 5/5 native tests pass (expanded `openq4-horde-director` + `openq4-horde-radar` plus `openq4-horde-swarm`, `openq4-horde-snapshot`, `openq4-objective-marker-layout`), `mp_match_polish_contract` and `mp_create_server_contract` pass, and live Vulkan client smokes pass on `mp/q4dm1` (3-wave client smoke 0 failures; Wave 6 Gladiator/Hovertank Boss + Wildcard smoke 0 failures; natural 2-wave client+bot win `outcome=won`, 233 sounds, 60 client samples, 0 nudges, clean rotation to `mp/q4dm2`) with 1280×720 HUD + Summary captures visually verified. Eleventh round (2 December, rally & MMREX parity audit): overhauled rallying (`HordeDirector.h`, `Horde.h`, `Horde.cpp`, `MultiplayerGame.cpp`, `Player.cpp`) so comebacks stay earned and challenging — raised base `g_hordeRallyKills` 10->12 scaled by squad size (`+2`/fighter past 2), wave tier (`+1`/4 waves), and repeated rallies (`+50%` each), Champions grant 2 credit, boss kills complete an active rally, FIFO longest-waiting queue preferring un-rallied fighters (`eliminatedAtTime`, `ralliedCountThisWave`), safe living-squadmate respawn (`g_hordeSquadRespawn`, fallback farthest from Strogg), post-spawn `g_hordeRallyProtection`, and battle-scarred return at `g_hordeRallyHealthFraction` (`0.75` max HP, 0 armor) with at most one modest capped wave-tier backup weapon (`g_hordeRallyLoadout`); added MMREX parity systems — Boss >50% damage carry extra life (`BossDamageEarnsLife`, `#str_41469` across all 12 languages), 3s-lull 1 Hz Boss health regeneration (`g_hordeBossRegen`, `BossRegenRate`), unobstructed 5s supply Reward Magnet (`g_hordeRewardMagnet`), Gauntlet melee 2–6 armor shard pinata (`g_hordeGauntletShards`, `GauntletShardCount`), map-weapon-filtered ammo drops & ammo-safe Momentum upgrades (`BuildMapWeaponAmmoMask`, `LiveAmmoMask`, `DropAllowedForAmmoMask`), countdown-join `si_hordeLives` grant, human-desertion defeat, boss spawn-slot interleaving (`BossHoldsSpawnSlot` 6s exclusive -> alternating escorts -> 30s/8 abandon) & regular spawn-failure relief ladder (`SpawnReliefForStall` 12s/8 relaxed -> 60s/30 forfeit), and unconditional untracked split-monster cleanup in `RemoveMonsters`; fixed pre-existing Wave 6 Gladiator boss defect (`monster_gladiator_shield` `idAFAttachment` -> `monster_gladiator` `rvMonsterGladiator`) and added `HordeDictIsAI` `idAI` spawnclass validation in `ComputeAvailability`. Verified: 5/5 native tests pass (`openq4-objective-marker-layout`, `openq4-horde-director`, `openq4-horde-swarm`, `openq4-horde-snapshot`, `openq4-horde-radar`); live smokes pass on `mp/q4dm1` (3-wave client smoke, Wave 6 Gladiator boss + Wildcard + live boss regen `3753 -> 3808 -> 3850` + dynamic `rally=1/9` with 14 client replicas, and natural 2-wave multi-life victory `outcome=won` with 185 broadcast sounds and 44 client samples, all 0 failures). Tenth round (2 December): wave pacing overhaul (`HordeDirector.h`, `Horde.cpp`) making waves 1–4 genuinely calm and relaxed (`WaveOpeningBudgetScale`, `AliveCap` ramping 6->24 by wave 10, `WavePacingScale` 2.15x->0.88x, `WaveBurstCount` 2->6, `WaveFirstSpawnDelay` 1400ms->500ms, adaptive speedup capped `<= 1.0` on waves 1–2, champions/wildcards held until waves 3–4) before building steady momentum to wave 12 (`66` base pts); elegant 45-degree chamfered octagonal Tactical Radar (`HordeRadar.h`, `MSG_HORDE_RADAR` 32-bit packed 4 Hz replication across warmup and waves, `ObjectiveMarkers.cpp`, `#str_41468` across all 12 languages, `hud_hordeRadar`/`Scale`/`Range`, `radar=` in `hordeStatus`, native `openq4-horde-radar` contract); Failed Transfer split-def precaching (`monster_failed_transfer_torso`/`legs`). Verified: 5/5 native tests pass (`openq4-objective-marker-layout`, `openq4-horde-director`, `openq4-horde-swarm`, `openq4-horde-snapshot`, `openq4-horde-radar`); live smokes on `mp/q4dm1`–`q4dm3` pass with calm Wave 1–3 progression (`11/22/37 pts`, `cap 6/8/10`), live server+client `radar=3..16` replication, 1280×720 HUD captures visually verified clean below the `WAVE` bar with Boss/Wildcard/Radar overlays, and natural 2-wave client+bot finite win (`outcome=won`, 230 broadcast sounds, 47 client samples, 0 failures). Ninth round (2 December): rate-limited server AI sound broadcasting outside animation frame commands (`inFrameCommandPresentation` guard, 4 per-channel buckets + death bypass + `StopSound` for Gladiator shields) and replica local `snd_ambient` lifecycle + duplicate-pain suppression in `idAI::ClientReceiveEvent`; real-time replicated `MSG_HORDE_RALLY` and `MSG_HORDE_STREAK` driving native 45-degree chamfered Wildcard pill, Rally progress bar, personal Momentum badge, immediate Champion markers, and Boss Bar trailing damage drain + low-HP pulse + spectator visibility (6 localized strings across all 12 languages); combined wave-clear + flawless banner, `Wave top slayer` chat shoutout, inter-wave breather recovery (`g_hordeInterWaveHeal`), late-wave rallied fighter weapon kit (`g_hordeRallyLoadout`), and MP-26 unranked/no-PvP-awards-reel gating (`IdentityHost.cpp`, `MultiplayerGame.cpp`, `StatManager.cpp`); MP-14 built-in `horde` and `hordeendless` presets + `si_horde*` allow-list synced across `Presets.cpp`, `Session_menu.cpp`, `retained_create_server.py`, and `createserver.rui`; shared `HordeSnapshot.h` and native `openq4-horde-snapshot` contract deriving the 32-monster alive cap from MP-08's 1,132-byte fragment budget; `mp_horde_smoke.py --natural` passing natural finite-win (`mp/q4dm1`) and endless-loss (`mp/q4dm4`) runs with remote client replicas. Eighth round (2 December, MMREX-inspired): server-side hitscan lag compensation for up to 64 Horde monsters (physics + `combatModel`/`renderEntity`, attachment `GetBindMaster()`, teleport invalidation); hitmarkers/hit tones/damage numbers, Vampiric Damage and Instagib on monsters; stock + remastered Horde scoreboard fix (eliminated flag); native Boss Health Bar and 3D threat markers (boss/champion/final monsters, 12 localized strings across all 12 languages); champion animation/movement speed scaling (`SetPlaybackRateScale` up to `4.0f`, `hordeSpeedScale`); boss damage scaling, repeat-window history, and upfront boss hull-fit catalog; live adaptive pacing (`g_hordeAdaptivePacing`); strategy-driven bounded utility targeting with reachability gating, unreachable memory, sticky close-range and hysteresis (`g_hordeTargetModel`); opt-in Wildcard Waves (6 modifiers, `g_hordeWildcardChance`); kill-streak momentum tiers + monster-profiled drops + boss powerup drops + inter-wave powerup pause + `g_hordeItemRespawnScale`; fair round-robin rallies with spawn protection, eliminated-only kill counting and 20s spectator reminders; escalating wave-level stall watchdog; reward-free warmup monsters (`g_hordeWarmupCap`); map-authored `info_horde_spawn`/`flying`/`boss` anchors via read-only `GetMapFile()`; co-op bot target spreading and boss/champion focus (`Bot.cpp`). Seventh round (30 November): invisibility hides fighters from monsters (Q2 rerelease rule; still target 1007 -> 335 hits), no campaign g_skill in MP monsters, champion floor +10/wave capped 600, boss +3%/wave capped +50%, roster ramp (chaff retires, heavies +0.14-0.15/wave), hordeGiveAll, smoke --wave-cmd. Sixth round (30 November): jump pad/teleporter links (pad arcs swept with the hull; one-hop routing; teleport without telefrag), MMREX spawn picker (far/heard/unseen tiers, 2048 score, 0.08 finalists, heat), SSF_LOCAL_ONLY for MP effect sounds, si_hordeDifficulty and si_hordeStartWave with Create Server rows; bench engaged 0.82, first hit 9.4 s. AI manager on for MP servers (30 November): retail rvAIManager::IsActive was false in MP, so the simple-think rotation and blocked-reach expiry never ran; bench engaged 0.33 -> 0.80, dps 38.8 -> 74.6. Horde monsters skip MarkReachBlocked. Combat benchmark (30 November): mp_horde_combat_bench.py with g_hordeTestTarget (pinned, unhurt fighter, no bots), per-wave spawned/engaged/engage_msec; q4dm4 engaged 0.32 +-0.01, dps 40.8 +-7.6 (aggression off 27.1, force-run off 36.9). Fifth round (30 November): Teleport Dropper arrival (teleport2.fx broadcast + teleport-in trigger anim activated at once), g_hordeForceRun, g_hordeAggressiveRange; smoke spread exceeds their effect. Fourth round (30 November): nearest-walk spawns, faster stranded moves, 1.5x ranged reach, 200-degree FOV, HORDE_ATTACKS tally (q4dm4: fighter damage 632 -> 1756). Third playtest (30 November): Horde owns every monster's target (shoot-or-reach cost, spread, threat), navigation builds in patches and solid func_static (rebuilt once via a .aasensure record), HUD wave line singular/separator and a QL "Begins in" count under the centre notice, `g_hordeDebugDamage`. Monsters fight since 30 November (second playtest): they close in, never hide, drop off ledges, track and pick the fighter they can reach, spawn and are moved where they can reach one, drop stuck moves and do not hurt each other; `hordeStatus` and the smoke measure hits, attacker kinds and routes (q4dm4: monsters moving in 332 of 423 samples, four kinds hurting fighters). Bots hunt monsters since 30 November (a BOTGOAL_MONSTER route to the nearest, a stand-off hold, shots at those in view; bot regression fixture case); still open: the single-player-map decision; measured frame-time and live wire bandwidth record at the 32-monster alive cap; MVD and client demo records and MP-24 fixtures for Horde; Vulkan, Linux and the Awakening path end to end; human play checklist. |

Completion substeps:

- **Safety and skill:** retain MP-02's final safety evidence and accepted timing
  caveat; qualify human combat under MP-09.
- **Player workflows:** exercise real match/Arena/liquid controls and visual/audio
  outcomes, including interruption and slot reuse, rather than only command paths.
- **Peer breadth:** retain current local results; reopen deferred WAN/architecture
  qualification only within selected scope and preserve explicit unsupported cases.
- **Reference parity:** land the casual match flow, map pools, modifiers, HUD
  options, live spectating, identity, moderation and discovery items in their
  dependency order; each keeps casual defaults unchanged until enabled.
- **Demo format:** one container and its registry first, then client recording
  and compression, with the robustness fixtures carried through every change.

## MP task evidence and acceptance

- [ ] **MP-01 — P1, qualification: competitive framework release closure.** Exercise
  roster invitations/substitution/bench/disconnect, replacement identity and slot
  reuse, ballots/stale operations, pool/veto/load-failure rollback, countdown/ready/
  round edges and duplicate timeout charging. Qualify role-filtered item timers,
  invalidated follow targets, journal/MVD interruption/capacity and all live roles'
  localized keyboard/controller workflows. Keep captain spectator invitations
  fail-closed and record remaining exact runtime scenarios from the current audit.
  Progress, 18 October: current staged GL role/follow and roster/reconnect runs
  pass, including replacement identity isolation. The [audit evidence](../competitive-match-reference-audit.md#stage-two-current-runtime-rerun-2026-10-18)
  retains their precise scope; the remaining release checks are still open.
  Progress, 23 October: a review fixed three pipeline defects. Passed
  ballots kept the session revision their proposer saw, so any ready change
  or connection during the vote voided them; execution now revalidates
  against the current session, with once-only acknowledgement owned by the
  adapter. Veto turns are held to the series side the view shows, and a
  spectator's follow latches the target's spawn identity. Extended asset-free
  contracts fail against each reverted fix; all 52 asset-free `mp_match_*`
  contracts pass. [Details](../competitive-match-reference-audit.md#proposal-revalidation-veto-side-and-follow-identity-2026-10-23).
  The live runtime scenarios above remain open.
  Progress, 3 November: the eight live scenarios from that review now pass on
  one staged OpenGL build of `1e1f3e88a`, with reports bound to its binary
  hashes. The new `mp_match_edges_smoke.py` covers captain substitution both
  ways and timed invitation expiry. It also covers countdown cancellation by an
  unready player and by a captain's disconnect, once-only charging of duplicate
  and simultaneous timeouts, and a passed global abort ballot that executes
  after a mid-vote session change. Follow targets are released on disconnect
  and not inherited on slot reuse, and an invited spectator is refused cameras.
  `mp_series_smoke.py --missing-map-retry` rolls a failed series map load back
  to READY twice, then plays the retry. No product defect surfaced. Side
  proposals cannot be qualified: every Match Control creation template is
  global by contract, so no shipped surface creates a side ballot
  ([evidence and limits](../competitive-match-reference-audit.md#live-closure-scenarios-2026-11-03)).
  Physical keyboard/controller workflows, side ballots, the post-commit
  map-load limit and the rest of the release order remain open.
  Follow-through, 3 November: the [artifact adapter fault-injection fixture](../competitive-match-reference-audit.md#artifact-adapter-failure-boundaries-3-november-2026)
  executes all three production writers at every short-write failure boundary
  of a 257-byte payload, their capacity edges, failed sync/open/promotion/cleanup
  and invalid input. Twelve reversal controls fail. This qualifies adapter
  handling, not physical disk exhaustion, power loss or process interruption;
  the live and physical-workflow gates remain open.
  Progress, 5 November: side ballots and the post-commit map-load limit are
  closed ([evidence](../competitive-match-reference-audit.md#side-ballots-and-post-commit-map-load-release-2026-11-05)).
  The owner chose a targeted template: **Forfeit | Side** is a team forfeit
  vote. Its scope and target are always the recipient's own side. The server
  accepts it only from an active member of that side while forfeit is legal,
  and a passed ballot runs the ordinary forfeit. `mp_match_side_ballot_smoke.py`
  passes live with three humans. Only Strogg sees the Strogg ballot, the
  captain's NO fails it, and a later YES ends the match as a Strogg forfeit won
  by Marine. A committed series map that never starts a session, after a load
  failure past the preflight or on recovery onto another map, is now released
  as an aborted, artifact-free attempt that Advance replays. Before this, every
  later session refused to bind. `mp_series_smoke.py --broken-map-retry` passes
  the whole path live. Five native reversal controls fail, and all 53 asset-free
  `mp_match_*` contracts pass. Remaining: the physical keyboard/controller
  workflows in the [human checklist](../mp-human-qualification.md#mp-01-competitive-match-control-by-hand),
  and other renderers and platforms.
  Follow-through, 5 November: the side-ballot smoke also passes on Vulkan. Both
  ballots and the Strogg forfeit won by Marine match the OpenGL run, with clean
  exits ([evidence](../competitive-match-reference-audit.md#side-ballots-and-post-commit-map-load-release-2026-11-05)).
  Other platforms and the physical workflows remain.
- [x] **MP-02 — P1, qualification and targeted fixes: bot traversal safety.** Rerun
  staged q4dm8/q4ctf3/q4ctf5/q4dz3 after the exact-state jump/unroutable-pad fixes,
  then the complete declared-map sweep including warmup (currently 33 variants).
  Separate enemy impulses from
  navigation/control failures and retain strict world-death gates. Qualify route
  generation/think budgets, objectives and real combat; source tests do not close
  the previously failing runtime safety sweep.
  **Closed, 4 November 2026, with the timing-contention caveat accepted by the
  project owner.** The archived `f6aa481e6` runtime passes all four long-match
  and all 33 catalog death/duration gates: 710 kills, 1,103 traversals, eight
  strict policy-2 impulse exclusions and zero navigation world deaths. All 24
  targeted hit cases, ten recovery cases, two-bot pad traffic and thirty native
  reversal controls on Windows/Linux pass. The fix is landed in main, with its
  build, staging and four CTF3 recovery checks also passing.
  The six-bot CTF3 timing run on Windows x64/OpenGL meets the selected numerical
  limits: 0.791 ms mean / 4.25 ms worst-window p95 / 744 ms navigation generation
  against 4 / 8 / 1,000 ms. **Controlled timing remains unqualified:** two SP
  processes overlapped the run, and no uncontended repeat was completed. The
  owner accepted this limitation for MP-02 closeout; the original failed report
  and contention monitor remain unchanged. These measurements do not qualify
  other maps or platforms. See the [closeout evidence](../mp-bots.md#unpressed-ramp-flights-and-consumed-walking-routes-4-november-2026).
  **Historical investigation and qualification record:** the open-gate statements
  below describe earlier stages and are superseded by this closeout.
  Qualification correction: [exact armour and timer audit](../mp-bots.md#exact-armour-and-timer-qualification-4-november-2026)
  finds that earlier causal replays omitted armour. Their exclusions below are
  historical, not final safety evidence. Policy version 2 restores post-hit and
  pre-hit armour and rejects incomplete logs. Both DM8 pad poses and the CTF5
  pad catch now pass isolated recovery; the ground-slide timer is corrected.
  The rocket-slide controller now passes its isolated runtime check. CTF7's
  low-health drop reproduces a lethal overshoot onto a lower neighbouring floor;
  the edge guard now prices that actual floor before permitting departure.
  Both CTF7 poses now pass isolated runtime checks. Audit logging and replay
  also preserve actual pre/post knockback timers, including refused timer
  resets. The `9a70f7b68` four-map long sweep has 15 raw deaths, 14 exact-state
  impulse exclusions and one recoverable DM8 rocket landing; DM8 also misses
  the minimum simulated duration. Recovery now distinguishes a hull-edge
  landing with a surviving brake from a momentary touch followed by a fatal
  slide. The `189c4b4a9` repeat meets all four duration gates but exposes two
  further CTF3 deaths. One reproduces a pad collision when a climb hop loses
  its approach reservation; the reservation now survives that hop. The other
  departure, renewed final-build long/catalog runs and controlled timing remain
  open. The `04e637ae0` repeat qualifies CTF3 directly and all six DM8 deaths
  under the exact-state impulse policy, but retains two CTF5 navigation deaths.
  One reproduces a ramp contact falsely accepted as a landing; recovery now
  requires actual grounding after the clipped collision frame, and its runtime
  replay survives. Off-route movement now guards its final command against
  unplanned transports; two fatal CTF5 reconstructions and four nearby approach
  checks survive. Live recovery also forecasts current player hulls, fixing a
  reproducible DM8 body deflection. The original moving-player sequences and
  older CTF3 missed-pad departure are not exact reproductions. CTF5/DeadZone
  repeats clear their duration shortfalls without waiving the original failed
  reports. The archived `04e637ae0` stage now qualifies all four duration-selected
  long runs and all 33 catalog variants under strict causal assessment. The
  subsequent ramp, off-route and player-contact corrections still need renewed
  long-match, complete-catalog and controlled-timing qualification.
  The `5bd8dff11` repeat meets all four long-run duration gates and leaves two
  unresolved deaths after exact-state replay; its 33-variant catalog clears
  death/duration assessment. [Wall-arrested recovery and settled braking](../mp-bots.md#wall-arrested-landings-and-settled-braking-4-november-2026)
  fix the CTF5 controller's rejected safe coast and a delayed ground-brake
  oscillation exposed by the replay. That brake artifact requires fresh
  final-stage qualification rather than carrying old exclusions forward.
  The DM8 enemy-rocket/self-splash sequence and controlled timing remain open.
  The `51517896f` repeat passes all 33 catalog death/duration gates and all
  eighteen hit, ten recovery and two-bot traffic checks. Its long runs meet
  every duration gate but retain one recoverable CTF5 low-health descent.
  The next correction forecasts a steered approach to a known catch pad
  followed by the normal pad coast; renewed runtime qualification is required.
  Verified fixes through that stage are landed in the main checkout at
  `79df4b6bc`; MP-02 remains open.
  The `26f2bcd64` pad-approach correction passes nineteen hit cases, ten
  recovery cases, pad traffic and all 33 catalog death/duration gates (463
  kills, 627 traversals, one strict impulse exclusion). Its four long runs
  meet every duration gate with 285 kills and 520 traversals, but retain one
  CTF5 climbing-hop failure after seven strict exclusions. The bot first
  recovers from the rail hit, then jumps against its remaining momentum.
  Ordinary climbs now use the momentum-aware dodge proof and held input;
  the reproduced pending-hop fall survives. Renewed full-runtime and controlled
  timing qualification remain required.
  The correction is landed in the main checkout at `1417cda59`, whose ten
  CTF5 positive cases also pass.
  The `f57364857` stage passes all four long-match death/duration gates with
  six strict impulse exclusions, all 21 positive hit cases, ten recovery cases
  and pad traffic. Its complete catalog retains one CTF3 ramp departure after
  two exclusions. [Unpressed ramp-flight recovery](../mp-bots.md#unpressed-ramp-flights-and-consumed-walking-routes-4-november-2026)
  addresses ascent, a consumed walking route and an intended pad that has not
  launched the bot; thirty native reversal controls pass on Windows/Linux.
  Full runtime qualification of that correction and controlled timing remain
  required. The climbing-hop fix is landed in main at `4768b7d61`.
  The `f6aa481e6` ramp correction now passes all four long-match and all 33
  catalog death/duration gates: 710 kills, 1,103 completed traversals, eight
  strict policy-2 impulse exclusions and zero navigation world deaths. All
  24 targeted hit cases, ten established recovery cases, pad traffic and thirty
  Windows/Linux native reversal controls pass. Two positive ramp observations
  extend to eighteen seconds; their original incomplete terminal results remain
  preserved, and causal exclusion criteria are unchanged. The fix is landed
  in main at `26460c802`, whose build, stage and four CTF3 recovery cases pass.
  Controlled timing remains separate; source/runtime evidence is recorded in
  the [ramp-flight qualification](../mp-bots.md#unpressed-ramp-flights-and-consumed-walking-routes-4-november-2026).
  The renewed CTF3 timing attempt has zero world deaths and meets the selected
  4 ms mean / 8 ms p95 / 1,000 ms generation limits (0.791 / 4.25 / 744 ms),
  but mandatory contention detection fails because two separate SP processes
  overlap it. This initially left MP-02 open for a quiet-host timing repeat.
  The closeout above accepts that outstanding qualification caveat; the
  original failed report is preserved.
  The identical-stage `9a70f7b68` catalog's two CTF5 deaths pass
  exact-state causal exclusion, leaving zero navigation deaths and four
  duration failures; those duration failures are not waived.
  Follow-through, 4 November: the [hit-to-movement correction](../mp-bots.md#hit-to-movement-handoff-4-november-2026)
  fixes all three previously recorded long-match hit states. The renewed
  `84dde9c6d` long runs pass CTF3/DZ3 directly and CTF5 after strict causal
  exclusion, but expose two further DM8 failures. Airborne self-blast admission
  and glancing-contact prediction are corrected next; renewed final-build
  long matches, the full catalog and controlled timing remain required.
  The `c65041464` stage passes all four targeted hit cases and ten established
  recovery cases. CTF3/DZ3 again pass directly, and all three CTF5 deaths pass
  strict causal exclusion. DM8 retains two recoverable failures: a coast that
  could safely catch a second pad, and a rocket slide requiring earlier input.
  The bounded pad-catch proof and the slide investigation continue under the
  same acceptance gates; the new catalog sweep is not final-build qualification.
  Follow-through, 4 November: the [terminal-state audit](../mp-bots.md#terminal-state-long-match-audit-4-november-2026)
  completes the earlier impulse requalification: DM8 retains one navigation
  death and CTF5 two, with three and two proven enemy-impulse exclusions.
  [Earlier steering and marginal-contact recovery](../mp-bots.md#earlier-knockback-control-and-marginal-landings-4-november-2026)
  repair two additional isolated poses. Sixteen Windows/Linux native reversal
  controls pass. Ten real-physics recovery outcomes pass their explicit positive
  criteria, including a settled CTF5 recovery and a DM8 recovery followed by two
  completed traversals. Their strict original report remains preserved; neither
  positive-only criterion weakens death exclusions. The second CTF5 departure,
  current long-match/catalog safety and controlled timing still need closure.
  The subsequent [four-map audit](../mp-bots.md#moving-crusher-and-self-blast-safety-4-november-2026)
  passes the death gate on CTF3/DZ3 and retains six DM8/four CTF5 world deaths.
  It exposes two further gaps: the graph approved the future floor of CTF5's
  moving crusher, and self-splash health trades omitted the shooter's trajectory.
  The crusher's full travel envelope is now refused, with native reversal tests
  and before/after stock-map probes; self-splash checks the knockback slide/flight.
  The [renewed catalog and four-map assessment](../mp-bots.md#complete-catalog-and-renewed-long-matches-4-november-2026)
  on `ee6207834` qualifies all 33 catalog variants' death/duration gates with one
  strictly proven impulse exclusion. Its 156 stalls include 80 on CTF6, which
  prompted a targeted walking-rim correction: stopped bots can creep onto
  continuously supported ground. Its original pose and ten recovery cases pass;
  a two-minute CTF6 repeat has 11 kills, 52 traversals and no world deaths, with
  26 stalls still recorded. The four earlier long matches retain
  one unexcluded DM8 death and one unexcluded CTF5 death after complete causal
  replays; their full later departures remain unisolated. Shared-host runs do
  not qualify controlled timing. A separate [single-host timing reference](../mp-bots.md#single-host-timing-reference-4-november-2026)
  on the final main stage passes selected CTF3 limits (0.986 ms mean think,
  5 ms worst-window p95, 784 ms navigation generation), with no competing
  runtimes/compilers. Its independent safety report retains one unexcluded world
  death: three fixed-input replays and the controller survive, so the full
  match's later departure remains unisolated.
  Other maps/platforms, remaining departures and the full sweep after the
  final rim correction keep MP-02 open.
  Follow-through, 3 November: [knockback slide and replay corrections](../mp-bots.md#knockback-slide-and-replay-corrections-3-november-2026)
  fix two isolated DM8 failures: route steering spoiled a survivable ground
  slide, and full reverse commands oscillated on a landing rim. Exact-origin
  prediction, a bounded slide proof, retained coasting and scaled edge braking
  pass six real-physics replay outcomes and Windows/Linux native controls.
  The replay checker now requires alive/grounded terminal state and exact trial
  markers; old first-touch impulse exclusions need requalification. The strict
  long-match, catalog and controlled-timing gates remain open.
  Progress, 18 October: [four-map rerun](../mp-bots.md#current-four-map-rerun-18-october-2026)
  passes CTF3/DZ3 but retains DM8/CTF5 world-death failures following logged combat
  impulses. The subsequent [33-map sweep](../mp-bots.md#current-complete-catalog-sweep-18-october-2026)
  passes 32 maps but retains a DM8 world death following an enemy impulse. The
  gate stays open, including recovery steering and controlled timing evidence.
  Progress, 21 October: a [sloped-floor support correction](../mp-bots.md#sloped-floor-support-correction-21-october-2026)
  fixes false edge braking caused by the support box/full-player height difference.
  Windows/Linux fixtures, isolated failing controls and original CTF6 geometry
  checks pass. A 60-second CTF6 bot run has no world deaths or traversal timeouts;
  remaining stalls and the renewed four-map sweep's DM8/CTF5 world deaths keep
  the wider gate open. A subsequent [live-origin correction](../mp-bots.md#live-jump-origin-correction-21-october-2026)
  resolves the isolated DM8 air-step false approval: the proof had started one
  unit above the actual player and incorrectly removed horizontal momentum.
  Native regression controls and the original-map replay pass; the broader DM8
  rerun still has a world death, so its remaining cause and the full gate stay open.
  The ensuing [pad-flight investigation](../mp-bots.md#jump-pad-impulse-recovery-21-october-2026)
  reproduces that separate post-hit overshoot. Supported touchdown/runout checks
  and immediate braking at an exhausted route now pass the isolated replay and
  Windows/Linux regression controls. The wider map/catalog and timing gates remain
  open; the failed intermediate touchdown-only fix is retained as evidence.
  The [renewed 33-variant sweep](../mp-bots.md#renewed-catalog-sweep-21-october-2026)
  passes 31 variants and retains CTF5/q4xdm13 failures. The isolated
  [q4xdm13 dodge repair](../mp-bots.md#dodge-landing-runout-21-october-2026)
  now reserves supported ground for touchdown momentum; Windows/Linux native
  controls and the original-map replay pass. CTF5 impact diagnosis, current
  match/catalog reruns and the broader acceptance gates remain open.
  The [CTF5 pad reservation correction](../mp-bots.md#early-pad-reservation-21-october-2026)
  brakes before multiple nearby walking corners can carry a bot into a busy
  pad. Windows/Linux regression controls pass. A full-duration repeat retains
  two separate world deaths (low-health landing and post-rocket fall), so the
  strict map/catalog safety gate remains open.
  The [repeated-contact correction](../mp-bots.md#repeated-pad-contact-and-landing-health-21-october-2026)
  models successive force-brush pushes and rechecks low-health approaches before
  the final walking corner. Native controls and the isolated landing-damage
  replay pass. The next full-duration match retains four deaths after unintended
  pad entries or combat impulses; recovery and strict catalog gates stay open.
  Progress, 22 October: the [pad corridor, unplanned-pad and knocked-fall work](../mp-bots.md#pad-corridors-unplanned-pads-and-knocked-falls-22-october-2026)
  reserves shared pad corridors between bots, keeps momentum off pads a route
  did not choose, checks whole pad chains against landing health and brakes or
  steers falls a strong knock caused. The user's impulse-exclusion policy is now
  `mp_bot_audit.py --classify-impulses`: a death counts unless an enemy impulse
  precedes it, its replay falls under every fixed air input, and the moment
  without the impulse lands; 22 asset-free controls pin the rule. Windows/Linux
  native regressions and 21 single-reversal controls pass. The final build's
  q4ctf3 and q4dz3 and four catalog reruns have no deaths, but q4ctf5 keeps one
  and q4dm8 three navigation deaths (a recoverable rail fall the air choice
  missed, a tap on an already-falling bot, a fail-closed replay, an unexplained
  jump-down), and the 33-variant catalog passed 29 variants on the previous
  build with peers saturating the CPU. Remaining: those navigation causes,
  team-mate splash knockback, replay-bot replacement, one uncontended
  33-variant sweep on one build, and controlled think/route budgets.
  Follow-through: [air recovery and replay isolation](../mp-bots.md#air-recovery-and-replay-isolation-22-october-2026)
  repair the missed CTF5 heading and bot replacement. The controller and both
  known recoverable headings land alive with fresh pickups per trial; all 21
  DM8 Sledge trials arm, and its surviving controller keeps that death classified
  as navigation. Independent DM8 jump-down and team-knockback causes remain open.
  The subsequent [single-build 33-variant sweep](../mp-bots.md#single-build-complete-catalog-22-october-2026)
  passes every map with 215 combat kills, zero world deaths including warmup,
  zero traversal timeouts and no exclusions. Every map exceeds 40 simulated
  seconds. This closes the outstanding catalog rerun; 17 stuck events, 12 goal
  give-ups, earlier long-match failures and unratified timing tails keep the
  wider MP-02/MP-03 gates open.
  Progress, 23 October: the team-knockback cause is addressed. A bot now
  refuses a splash shot whose predicted push (RadiusDamage falloff, the
  multiplayer push direction, `knockback_team` and `g_knockback`) would
  throw a team-mate onto ground that does not hold them, with team damage on
  or off; source pins tie the prediction to the game's own formulas.
  Seven 90-second six-bot audits on this build (q4ctf5 to q4ctf8, q4dz3,
  q4xtourney1 and the liquid lab) pass the world-death gate; q4ctf5's one
  death was an enemy rocket push, which the audit classifies and excludes. The
  audits also caught a railgun hit on a team-mate standing behind an enemy:
  the multiplayer railgun penetrates players, so bots now trace its whole line
  and hold fire when a team-mate is on it ([audit results](../mp-bots.md#team-knock-guard-and-trench-rims-23-october-2026)).
  The DM8 jump-down cause, controlled timing and the strict long-match gate
  remain open.
  Progress, 24 October: three 140-second q4dm8 audits on this build
  (`bot_debug 3`) record 83 kills and eight world deaths, every one an enemy
  push the replay classifies and excludes, with no navigation deaths. The
  jump-down did not recur in 419 simulated seconds, so its cause stays
  unestablished ([audit results](../mp-bots.md#q4dm8-recurrence-audits-24-october-2026)).
  Progress, 26 October: four bot navigation fixes a Codex round made on 23
  October landed: inward rim landings after knockback, unsafe dodges handed to
  air recovery, planned drops that override the edge brake only on a proven
  landing, and pursuit progress on refreshed routes, plus a knockback classifier
  that looks past the last hit. Their CTF5 drop and rim replays pass, and
  120-second six-bot audits on q4ctf5 and q4dm8 record no world deaths, stuck
  events, give-ups or traversal timeouts
  ([rim landings, dodges, drops and pursuit](../mp-bots.md#rim-landings-dodges-drops-and-pursuit-progress-26-october-2026)).
  The strict long-match gate and controlled timing remain open.
  Progress, 28 October: a bounded quarter-millisecond histogram adds conservative
  p50/p95/p99 ceilings to `bot_profile`, with native boundary/reset/overflow
  coverage. The audit can enforce explicit mean, p95 and generation budgets and
  reject runs overlapping other runtimes or compilers. A five-minute six-bot DM8
  run records 284.928 simulated seconds, 56 combat kills, one navigation world
  death and one stuck event. Its 2.192 ms mean passes the selected 4 ms reference
  budget; a 12 ms worst-window p95 exceeds 8 ms, and competing processes invalidate
  controlled timing. No failure is waived. The unhit fall near `(601, 685, 314)`
  is being isolated from the retained pre-departure states; the gate stays open.
  The [unpressed-WALK investigation](../mp-bots.md#unpressed-walk-falls-and-timing-evidence-28-october-2026)
  reproduces a diagonal rim fall from one retained pose. Air recovery now admits
  descending unpressed WALK falls with a proven-unsafe coast, preserving planned
  departures and safe arcs. Native boundary/reversal tests pass; both failing
  diagonal cases now land alive and all four direct-approach controls survive.
  This isolates and repairs a defect without claiming the original match's exact
  cause. Current long-match/catalog and controlled timing gates remain open.
- [x] **MP-03 — P2, implementation and qualification: broader bot navigation.**
  Audit custom-map ladders/lifts, shallow trenches, route-cost approximations,
  pad/player collisions, graph limits, optional caching and debug growth. Extend
  only demonstrated gaps; bots and personality/chat/roster systems already exist.
  Progress, 23 October: [audit results](../mp-bots.md#known-limits). Multiplayer
  player physics has no ladders (retail behaviour), so no ladder link is
  needed; lifts remain unmodelled and no stock map routes through one. The
  gap-jump scan now also links a trench's far rim (`GapJumpClear` still
  proves the arc). All 33 catalog variants still build; 24 gain 271
  trench-rim jumps (q4ctf7 75), and audits on the three most affected maps
  record no world deaths. The listen-server `bot_debugNav` line pool
  no longer fills, because the server frame clears debug lines as single
  player does. Graph limits are unchanged and documented; caching remains a
  non-goal while generation stays lazy.
  Completed, 3 November: the last two audit subjects are recorded limits, not
  defects. Role allocation compares landmark route-cost lower bounds, and a pad
  landing is flown without other players in the way; off-route recovery
  re-routes from wherever a bot lands ([known limits](../mp-bots.md#known-limits)).
  Every audited subject now has a recorded outcome, and the only demonstrated
  gaps (trench rims, the debug-line pool) are fixed. Lifts in custom maps stay
  unmodelled; long-match qualification and the accepted timing-contention
  caveat are recorded under the completed MP-02 item.
- [ ] **MP-04 — P1, implementation and qualification: Arena completion.** Resolve
  world-pause versus continuing sound, restart/map-navigation cost and physical
  pause navigation. Capture victory/defeat/draw ledgers, progression and ceremony
  through save/reload and failure paths; an aborted-launch ledger is not completion
  evidence. Coordinate with UI-03, HF-01 and AUD-02.
  Progress, 18 October: [Arena sound ownership and result evidence](../arena-campaign-ceremony.md#current-pause-and-result-evidence-18-october-2026)
  closes the continuing game-audio clock gap. Native ownership tests and final
  GL/Vulkan gameplay runs pass pause/resume, victory/defeat/draw and persisted
  best-result ordering. The [19 October headphone check](../arena-campaign-ceremony.md#headphone-pause-and-resume-19-october-2026)
  also passes two audible pause/resume cycles. Restart/navigation cost, physical
  controls, endpoint loss/return and remaining failure-path coverage keep MP-04 open.
  Progress, 24 October: Restart match now resets the live match in place
  through an authorized `serverMapRestart`. The bots keep their client slots,
  so nothing is removed and added again, and the introductions start within
  0.3 s instead of after a map and navigation reload. A short roster, a missing
  server or a due result falls back to the fresh-server relaunch. Six no-input
  runs cover the card and the stock menu, warmup, Team DM, Clan Arena, the
  fallback and a recorded result after a restart
  ([in-place restart](../arena-campaign-ceremony.md#in-place-restart-24-october-2026)).
  Physical controls, endpoint loss/return and remaining failure-path coverage
  keep MP-04 open.
  Later on 24 October: a failure path lost decided results. Leaving the match
  or quitting the game during the end-of-match ceremony recorded nothing, since
  the result is handed over only after the ceremony. game_mp now publishes the
  decided result while the handoff waits, and a disconnect, quit or error drop
  records it; a disconnect also reports it. Two no-input runs keep a win's
  progress and best result through a disconnect and through a quit
  ([evidence](../arena-campaign-ceremony.md#leaving-during-the-ceremony-24-october-2026)).
  Physical controls and endpoint loss/return remain.
- [x] **MP-05 — P1, investigation and implementation: demo reliability and
  operator workflow.** Reproduce the recorded Red Rover seek/debris distortion
  using the original recording. Define retention/quota/download/partial recovery
  and structured markers; complete named/previous follow, autotracking, independent
  keyframes and desired reverse-scrub/timedemo/AVI/thumbnail scope. Preserve approved
  formats and explicit retail-stream rejection. Test partial writes, repeated
  seeking, pause/restart/round changes and transient geometry; reuse competition's
  existing auto-record lifecycle rather than duplicating it.
  Scope decision, 28 October: the user selected the core recording/playback
  workflow, structured markers, autotracking and independent keyframes. Reverse
  scrubbing, timedemo, AVI export and generated thumbnails are deferred and do
  not block this selected delivery scope.
  Progress, 23 October: `mvdRecover` salvages an interrupted `.mvd.part`
  into a new demo, never modifying the source. An executable fixture runs the
  production reader, writer and recovery at all 2,032 cut points of a
  synthetic recording, plus corrupt-record, stale-index and damaged-header
  cases, with failing controls. Demo follow gains previous, slot and name
  targets, the overlay names the followed player, and `mvdStatus` reports an
  active recording and the last result. The runtime probe also found that
  every MVD recorded with two or more players since 27 September was refused
  at playback: The Awakening's powerups widened the start-state powerup mask
  to 18 bits while the engine validator assumed 16. Both readers now detect
  the recorded width (16 or 18). A start-state fixture covers one to six
  players at both widths with failing controls. A runtime probe killed a
  three-bot recording mid-write; `mvdRecover` kept 201 snapshots, stopping at
  a truncated record. The recovered demo played to its clean end, and next,
  previous, name and free follow all selected the expected players
  (`.tmp/mp-round/runtime/mvd/`). Retention,
  markers, keyframes, reverse scrub, AVI, thumbnails and the original Red Rover
  reproduction remain open.
  Progress, 24 October: the original Red Rover recording behind the seek/debris
  finding (`rr-managed-isolated/host/baseoq4/demos/q4dm1.mvd`) no longer exists,
  so that reproduction needs a new recording. Retention and markers need design
  decisions first: automatic recordings are linked from competitive series
  evidence, so pruning them would break those links, and structured markers need
  a new MVD record type and a game-to-engine event interface.
  Later on 24 October: a new Red Rover recording reproduces the seek/debris
  finding. A seek replays records without running frames, so gibs and debris
  spawned during it stayed frozen where they spawned, often at the death camera.
  Seeks now drop them (the engine publishes `mvd_seeking`). On a fixed grid of
  14 seeks, six left 9 to 18 frozen chunks before the fix and none after
  ([evidence](../multiview-demos.md#red-rover-seek-debris-24-october-2026)). The
  missing first-person weapon after a paused seek, keyframes, reverse scrub,
  AVI, thumbnails, retention and markers remain open.
  Progress, 28 October: snapshot weapon initialization now honours its pending
  catch-up before clearing it. Previously a paused seek recreated a weapon at
  the start of its raise animation, below the view, although a model definition
  existed. The executable regression rejects the old initialization and preserves
  ordinary spawns, absent model snapshots and once-only catch-up. Seven exact-time
  forward/backward paused seeks pass on GL and Vulkan with the retained Red Rover
  recording; inspected engine captures show the weapon again. See the
  [dated qualification](../multiview-demos.md#paused-seek-weapon-catch-up-28-october-2026).
  Broader operator, keyframe and export scope remains open.
  The same day's [retention/quota policy](../multiview-demos.md#library-retention-and-quota-28-october-2026)
  preserves recordings and journal links until explicit archival/deletion. The
  optional `mvd_libraryQuotaMB` counts nested complete/partial recordings and
  freezes the remaining budget at admission; it never prunes. Native failure
  tests and staged GL refusal/cap/recovery/playback pass, with existing files
  unchanged. Downloads remain explicitly outside standard builds. Structured
  markers, autotracking, independent keyframes and export scope remain open.
  Completed, 2 November: [MVD 1.3](../multiview-demos.md#mvd-13-qualification-2-november-2026)
  adds only optional records, so 1.2 readers still play it. The server records
  structured markers (phase, round, pause, team score, kill, flag, powerup and
  `mvdMark` operator notes) and every user-info broadcast, so players who join
  mid-recording keep their names. Keyframes every `mvd_keyframeInterval` seconds
  hold map state, network info and the recorder's full delta baseline;
  backward and long forward seeks restore the nearest one and replay at most ten
  seconds, with replay from the start as the fallback. `mvdMarker`/`demoMarker`
  and the playback deck step through markers; killer and action auto-tracking
  (`demoAutoTrack`, optional team filter) end when a camera is chosen by hand.
  Runtime checks on listen and dedicated recordings match full replay at seven
  keyframe-seek targets (state, players, entities, living poses), walk the
  markers, follow a late joiner by name and auto-track kills. The dedicated run
  found that a demo from a cheat-free server could never be paused or slowed
  (`mvd_paused`, `mvd_scale` and `demo_uiSeek` counted as cheats); those
  viewer-side cvars are now `CVAR_NOCHEAT`. Native fixtures carry 15 and 6
  single-reversal controls. This closes the selected scope; reverse scrubbing,
  timedemo, AVI export, thumbnails and a named player list stay deferred, and
  Vulkan, Linux and macOS playback of 1.3 recordings were not run.
- [ ] **MP-06 — P2, implementation and qualification: liquid extensions.** Verify
  splash/bubble/wade effects, underwater view/muffle, projectiles, buoyancy and bot
  behavior within the selected static-liquid scope. The AAS liquid flag was repaired
  on 28 October and actual compiler output now includes checked swim/water-jump
  links; the earlier assumption that water-jump generation already worked was
  disproved. Player/bot swimming and replicated air are selected; swimming monsters,
  authored swim animations and moving volumes are deferred as recorded below.
  Preserve mapper guidance against duplicate hurt damage.
  Scope decision, 28 October: the user selected completion of static liquids,
  player/bot swimming and replicated air readouts. Swimming monsters, new swim
  animations and moving liquid volumes are deferred; they do not block this
  selected delivery scope.
  Progress, 23 October: a client drained its local air reservoir once per
  prediction replay pass, N+1 times the server's rate under an N-frame lead;
  it now steps once per game frame. `s_soundWorlds` reports the underwater
  muffle. The audit found the AAS compiler never emits waterjump data
  (`AREA_LIQUID` is never set) and no consumer routes water. A six-bot audit
  of the liquid lab had no deaths but 20 stuck reports: bots surfaced whenever
  their eyes were under water, so a route onto a pool floor left them treading
  water above it. Swimming bots now dive for an underwater route corner while
  they have more than half their air; the rerun records no stuck reports and
  28 completed traversals instead of 8 ([details](../mp-bots.md#team-knock-guard-and-trench-rims-23-october-2026)).
  At that checkpoint bot swimming, ragdoll buoyancy and an air HUD remained scope
  questions. The later selection admits player/bot swimming and replicated air;
  this older note does not reopen those decisions or establish new buoyancy scope.
  Progress, 28 October: the AAS compiler now sets `AREA_LIQUID` from the emitted
  water contents. Swim links already used contents, while the water-jump builder
  required the missing flag. An executable production-area fixture covers wet/dry,
  floor/no-floor, reused and empty nodes and rejects the old compiler. Actual
  compiled-water-map/consumer qualification and broader liquid presentation remain
  open; this does not add swimming AI, animations or moving volumes.
  Follow-through: the [actual dedicated compiler](../liquid-qualification.md)
  emits 26 swim and 16 water-jump links in the partitioned liquid-lab fixture;
  all nine serialized water areas carry `AREA_LIQUID`. The independently copied
  fixed compiler runtime preserves its hashes and writes outside `.install/`.
  This closes the compiler-output check; routing/movement consumers and wider
  liquid presentation remain open, and stock nonswimming AAS defaults stay intact.
  Progress, 2 November: [replicated air and bot swimming](../liquid-qualification.md#replicated-air-and-bot-swimming-2-november-2026)
  are qualified on Windows/GL. `mp_liquid_air_smoke.py` passes: a remote
  observer receives the host's air as it drains and recovers, the underwater
  muffle switches, and paused demo seeks restore air on the followed HUD (100,
  56, 100, 56). The harness called a nonexistent HUD probe and bound every
  interface; it now uses `ui_hudTest` and loopback. A 90-second six-bot
  liquid-lab audit simulates 82 s with 53 kills, no world deaths and one stuck
  event. Multiplayer bots navigate by their runtime mesh and swimming monsters
  are deferred, so no AAS swim consumer is in the selected scope. Remaining:
  player-controlled swimming (real input only), projectiles crossing liquids,
  and splash, bubble and wade presentation checked by eye.
  Progress, 3 November: projectiles crossing liquids are qualified on the
  server. `g_debugLiquid` now logs each crossing, and a 120-second six-bot
  liquid-lab audit recorded 58 hyperblaster and rocket crossings of water,
  lava and slime. Shots fired under water leave the pool, shots fired into it
  carry on to impacts below the surface, and every crossing plays the splash
  at the boundary ([evidence](../liquid-qualification.md#projectile-liquid-crossings-3-november-2026)).
  Remaining: player-controlled swimming (real input only), and splash, bubble
  and wade presentation checked by eye.
  Follow-through, 3 November: the [current GL regression](../liquid-qualification.md#current-mp-regression-run-3-november-2026)
  passes remote air replication and four paused MVD seeks with matching air/HUD
  values of 100, 56, 100 and 56. The engine capture shows the underwater view
  and AIR gauge. This does not close physical swimming or the remaining effects
  presentation checks.
  Progress, 5 November: [splash and bubble presentation](../liquid-qualification.md#splash-and-bubble-presentation-by-eye-5-november-2026)
  is checked from engine captures, using `mp_liquid_effects_capture.py` with
  effect logging. The water splash and head bubble trail play and the splash
  shows. The slime and lava splashes played but could not be seen: the shared
  definition used a flat surface quad and a drip-sized effect. They now use
  player-scale stock effects (`pipesplash`, `wastesplash`), and both show
  in the rebuilt package. Wading has no visual effect, only its moving sound.
  Remaining: swimming under player control, wade sound and a by-eye pass at
  play distance ([checklist](../mp-human-qualification.md#mp-06-swimming-and-liquid-effects-by-eye)).
  Progress, 12 November: [swimming under player movement and the wade sound](../liquid-qualification.md#swimming-wading-and-drowning-under-player-movement-12-november-2026)
  are qualified on OpenGL and Vulkan without input. The cheat-gated
  `in_movementProbe` holds movement buttons inside the usercmd generator, and
  `mp_liquid_swim_probe.py` takes a listen host into all five liquid-lab pools:
  it dives, moves in all four directions on the floor, surfaces, climbs out at
  the far edge, drowns and recovers its air in the deep pool, and wades with
  five logged `player_sounds_water_wade` footsteps. The run found two defects,
  both fixed. A swimmer resting on a pool floor with crouch held slid at about
  40 units a second, because the inherited underwater slope rule gave the
  downward push to any leftover drift; it now keeps speed only for wishes that
  run along the floor (60 units of drift in 1.5 s becomes 0 to 2.4). Under lava
  the underwater haze was teal and under slime grey-purple, because in-scattering
  put back the absorbed colours; both renderers now put back the liquid's own
  colour. A six-bot liquid-lab audit has no world deaths and no stuck reports.
  Remaining: the [human checklist](../mp-human-qualification.md#mp-06-swimming-and-liquid-effects-by-eye)
  (real keys and controller, hearing the sounds, a by-eye pass at play distance)
  and swimming as a remote client: the harness cannot place one at a pool without
  input, so client prediction while swimming is unexercised.
- [ ] **MP-07 — P1, implementation and qualification: coupled prediction and
  rewind.** In `src/game/gamesys/SysCvar.cpp` both enhanced prediction and lag
  compensation default off. Preserve the coupled displayed-pose-age and rewind
  contract implemented below with HF-01/HF-05; bound untrusted client claims
  and prevent double correction.
  Keep promotion separate from implementation. Qualify actual remote peers under
  delay, jitter, loss, reordering and duplicate commands, including teleport,
  respawn, slot reuse, pause and spectator changes. Cover hitscan, lightning and
  melee plus same-fire-frame presentation; restore present-world state before
  damage/effects and preserve authoritative replay. Extend existing lag-compensation
  contracts with executable state/peer tests and correct the networking guide.
  Progress, 23 October: the coupled contract is implemented. Each client
  advertises its remote extrapolation in user info
  (`net_mpRemoteExtrapolation`, read-only and derived every frame, so a
  server echo cannot change what the client simulates). The server rewinds by
  the displayed pose age: min(lead + one frame, round trip + slack), less
  min(lead, the advertised tics). Client claims can only shorten a rewind.
  `lagCompStatus` and the client's `net_mpPredictDebug` pose age expose both
  sides. An executable fixture covers the estimate, advertisement, history
  across teleport/respawn/slot reuse/map reset/pause and the rewind/restore
  bracket, with five failing controls. The networking guide now replaces the
  presets that enabled both corrections. A two-process loopback probe with
  `net_forceLatency 60` (`.tmp/mp-round/runtime/lagcomp/`) shows the
  advertisement switching 0, 16, 0 and 4 as the client changed modes. Rewinds
  were 0 enhanced, 198 legacy (the round-trip ceiling) and 134 with a 4-tic
  cap, and client pose ages were 0, 48 and 0 ms. The same probe found the
  client's reported prediction target rising about 1 ms per snapshot to its
  1000 ms cap, on plain loopback too, while its realized replay chain stayed
  at 0-3 tics. `net_verbose 2` now logs the controller's state per snapshot,
  and GL and Vulkan reruns traced it to a client regression from 19 August
  (42e765882): the catch-up step `( 1 - ( INTSIGNBITSET( delta ) << 1 ) )` is
  unsigned, and once the sum was widened to 64 bits a client behind its target
  was slammed to full slowdown instead of speeding up. It then ran one frame
  behind every snapshot, resyncing each time, and the server duplicated its
  late commands (45 ms late on loopback, 109 ms with 60 ms of forced latency).
  The steps are now signed. A fixture runs the production snapshot-timing
  block in a closed client/server loop at 0, 30 and 75 ms one way: it settles
  with no resyncs or late commands, and four controls, including the
  regression, fail. The GL rerun with the fix (`.tmp/mp-round/runtime/gl3/`)
  has no resyncs. On plain loopback the client leads by 48 ms, its commands
  arrive about 15 ms early and the target holds at 41 ms. With 60 ms of forced
  latency it settles near 170 ms (round trip 150), and duplicated commands
  appear only while it adapts to the sudden change. The server's estimates
  now follow the real lead: legacy rewinds 56 and 182-185 ms, enhanced 16 ms,
  and 120-124 ms with a 4-tic cap. Defaults stay off; real peers under
  jitter, loss and reordering remain open.
  Progress, 24 October: [simulated network conditions](../mp-network-qualification.md)
  now cover delay, jitter (with the reordering it causes), loss and duplication on
  Windows and POSIX, seeded for repeatable runs (`net_forceJitter`,
  `net_forceDuplicate`, `net_forceSeed`, `netImpairment`). They replace a
  Windows-only lag queue that dropped datagrams over 1,400 bytes, so a client
  could not connect with `net_forceLatency` set. Native cases and a wiring
  contract carry eleven failing controls. Loopback probes with three bots in
  both prediction modes step through clean, 50 ms, 50 ms with 0-40 ms jitter,
  10% loss, 20% duplication and combined conditions: no resyncs in any phase,
  the client's lead follows the round trip, the server duplicates a command in
  at most six snapshots a phase, and rewinds follow the real lead (legacy up to
  the 200 ms cap, enhanced 0-16 ms). A client connecting with 80 ms, jitter,
  10% loss and 5% duplication already set joins on its first challenge. Real
  WAN peers and the defaults decision remain open.
  Later on 24 October: the simulation adds a bottleneck (`net_forceRate`,
  `net_forceQueue`) and burst loss (`net_forceDropBurst`), and `netImpairment`
  reports the data rate. Bursts of about five losses at 10% held with no
  resyncs, at a 32 ms higher lead than single losses
  ([congestion evidence](../mp-network-qualification.md#congestion-rate-control-and-burst-loss-24-october-2026)).
  Progress, 26 October: a positive `net_mpLagCompBiasMS` no longer rewinds a
  bot, a listen host or an unmeasured slot by the bias alone; the rewind now
  returns before the bias when the lead or the measured round trip is missing.
  The state fixture adds three bias-20 cases. A Codex round found this on
  23 October in its own copy of the code.
  Progress, 28 October: `lagCompStatus` now applies the same measured-connection
  prerequisite as the rewind path, so positive bias cannot report a fictitious
  rewind for a bot, listen host or unmeasured slot. The state and wiring checks
  pass; enhanced prediction and compensation remain off by default.
  Progress, 3 November: [weapon geometry fixtures](../mp-network-qualification.md#weapon-hit-geometry-and-fragment-ordering-3-november-2026)
  found and fixed stale gauntlet/lightning effect endpoints and a penetrating
  rail ray shifted by impact translation. Contacts and chain directions now
  follow present targets, while rail continuation retains the historical ray.
  The executable state fixture includes the production weapon resolution blocks
  and rejects nine reversals. Remote weapon-play and same-fire-frame visual
  qualification remain open, and defaults are unchanged.
  Progress, 5 November: [remote weapon play](../mp-network-qualification.md#remote-weapon-play-and-live-spectator-follows-5-november-2026)
  is checked from a loopback spectator's captures with `mp_remote_weapon_capture.py`.
  A followed bot's lightning beam runs from the drawn gun to its target, and the
  impact, damage numbers and hit marker sit on the target. The run found and
  fixed a casual-match defect: during live play the server refused every bot as
  a follow target, because participation was synchronized only in warmup and
  countdown. Casual sessions now mirror participation in every phase, and the
  follow contract pins this with a failing reversal. Remaining: the firing
  player's same-fire-frame view, impaired and WAN peers
  ([checklist](../mp-human-qualification.md#mp-07-weapon-visuals-under-prediction)).
  Progress, 12 November: [the firing player's own shots](../mp-network-qualification.md#the-firing-players-own-shots-under-prediction-12-november-2026)
  are drawn on the predicted frame that fires them (`net_mpPredictHitscan`,
  default on). Before, the client drew its machinegun, shotgun and railgun
  shots from the server's copy, a round trip late and from where the server had
  the gun. Over loopback at a 220-degree-a-second turn that was 12 degrees off
  the aim (median, machinegun sweep), and 54 degrees with 80 ms ±20 latency.
  `rvWeapon::Attack` now runs `rvWeapon::Hitscan` on the newest predicted frame
  with no damage. `idGameLocal::HitScan` takes an effects mode, so the server's
  copy adds only impacts on actors. A one-second note ring pairs copies with
  predictions, and multiplayer spread is seeded by shooter and game time.
  `mp_firing_view_capture.py` passes on OpenGL loopback, impaired and Vulkan,
  with the old behaviour as baseline. Every server shot outside the respawn
  burst was predicted on its own frame, with the same seed and direction. No
  copy was drawn twice, and every prediction starts at the drawn gun. After a
  respawn nothing is drawn from the old position. The respawn burst ran a
  frame or more out of phase with the server, because the client's new weapon
  was caught up straight to ready while the server's raised (fixed 13
  November, below). `mp_predicted_hitscan_state.py` runs the note ring
  and seed natively with 14 failing controls. Remaining: teleporters, a moving
  gauntlet target and the by-eye pass with a real mouse, WAN peers, and the
  defaults decision for enhanced prediction and lag compensation.
  Progress, 13 November: [the weapon for a new life](../mp-network-qualification.md#the-weapon-for-a-new-life-raises-with-the-servers-13-november-2026)
  raises with the server's. The client's respawn branch and its switch to
  spectating reset the snapshot sequence in `Init()`. The next snapshot read
  as a state hitch and caught the new weapon up to ready, which `UpdateWeapon`
  has honoured since the 28 October seek fix. Both now keep the sequence.
  A respawn, or new weapon entities, catch up only across a genuine hitch.
  Otherwise the new weapon raises from the server's raise frame. That frame is
  read from whether the snapshot carries the server's weapon and from the
  spawn's knockback clock. On loopback and at 80 ms ±20, every server shot in
  the respawn and rejoin bursts was predicted on its own frame. Each new
  life's raise matched the server's frame for frame, and nothing was predicted
  after a respawn that the server did not fire.
  A native fixture spliced from production adds 19 failing controls to
  `mp_predicted_hitscan_state.py`. `mp_firing_view_capture.py` gained a
  rejoin step. It holds the respawn and rejoin bursts to same-frame matching,
  and it fails a new life's raise that is caught up or off the server's frame.
  Later on 13 November: [the server's aim after a client stall](../mp-network-qualification.md#the-servers-aim-after-a-client-stall-13-november-2026)
  no longer drifts. Two rejoin bursts under 80 ms ±20 had drifted because the
  client's frame stalled about 200 ms at its first hit on a bot. Every retained
  HUD, the first damage number's included, parsed the 8.4 MB HUD artwork again
  on its first draw. A client sends no commands while its frame stalls, so the
  server repeated its last one: its aim stood still, and after 25 repeats it
  dropped the attack. The artwork now parses once a level, on a worker. The
  local player builds its crosshair, hit marker and damage number views as it
  spawns. Deliberate stalls then exposed a second defect. Each hitch over
  100 ms under latency left the prediction controller's catch-up higher until
  its clamp held it. From then on every command reached the server late, and
  the server never fired again. The frame residual now joins the catch-up.
  `mp_firing_view_capture.py` holds the rejoin's directions under latency too,
  adds a hitch step before the respawn and fails a HUD view built mid-burst.
  `mp_client_prediction_state.py` adds a hitch loop and two failing controls,
  and `ui_hud_catalog_state.py` executes the catalog and the spawn precache
  with 20 failing controls. Every rejoin burst in four impaired runs and on
  loopback fell on the server's frames with its directions. Open: a respawn
  snapshot that follows a snapshot jitter dropped still catches the new
  weapon up, and a long client frame can still make a command late (both
  fixed later the same day, below), so the impaired harness did not pass
  dependably then.
  Later on 13 November: [commands stay on time through long client frames](../mp-network-qualification.md#commands-on-time-through-long-client-frames-13-november-2026).
  The controller steps its target to the median of the server's
  `aheadOfServer` report, which covers a client frame of about two tics. A
  longer frame held its commands back until the server had run their frames,
  and a client below 30 fps did that on every frame. Measured in the fixture
  over 80 ms ±20, lateness starts at frames about 20 ms longer than a tic and
  reaches 0.7 late commands per long frame at 56 ms and 3.0 at 96 ms.
  Decision: a client-side margin from the client's own frame times
  (`src/framework/async/PredictionMargin.h`, `net_clientPredictionMargin`,
  default 1). The target gains the longest recent frame less the two tics the
  median covers. Each long frame holds its own length for 10 s and then decays
  at 4 ms a second, so one spike at a join does not hold a large margin while
  milder long frames continue. A frame cut by the 100 ms `UpdateTime` clamp is
  a hitch and is left out. The cost is extra server-side wait equal to the
  margin while it lasts, for example 24 ms after 56 ms frames and 44 ms after
  76 ms frames. Smooth clients pay nothing. Tracking the server's worst
  `aheadOfServer` dips was rejected. Those samples sit on a 16 ms lattice
  33 ms apart, so a floor that caught tails also added 13-16 ms to every clean
  connection in the model, and it needed windup protection. A second defect
  lost commands outright: a long frame's burst of one-command packets
  reorders on a jittery link, and the channel discards the older ones. Each
  packet of a burst now carries the whole burst. The server counts the frames
  it runs on a repeated command (`com_showAsyncStats`), and
  `mp_firing_view_capture.py` reports them (`late_commands`), the shooter's
  frame-time tail and the margin's rises. `mp_client_prediction_state.py` adds
  long-frame, slow-client, spike, random-tail and cost loops, a measurement
  table and six failing controls (12 in all). Six interleaved impaired runs,
  four with the margin and two without, all passed with every server shot on
  the client's frame and direction. Long frames left 7 late frames over 253
  frames of 36 ms or more with the margin. Without it they left 42 over 303,
  counting two margin-off runs on intermediate builds. The ones left are each
  first long frame of a new length and stalls past the clamp.
  Later on 13 November: [a respawn read across a dropped snapshot](../mp-network-qualification.md#a-respawn-read-across-a-dropped-snapshot-13-november-2026)
  raises with the server's. Under 80 ms ±20 the shooter's channel loses a
  snapshot whenever one client frame reads two at once and the jitter swaps
  them: 6-16 single losses a minute on a quiet machine (0.3-0.9% of
  snapshots), nearly one in ten on a busy one. Across such a loss the
  spawn's knockback now places the server's raise, when the last snapshot
  read is at most 96 ms old and so the knockback must be the spawn's; a
  longer loss still catches up. The snapshot after a respawn names the
  weapon `Init()` cleared, and read across a loss that no longer counts as a
  missed weapon swap. `net_clientSnapshotDropProbe` (development) discards
  every Nth snapshot, and `mp_firing_view_capture.py --drop-respawn-snapshot`
  uses it to put every respawn behind one; every run now counts the
  channel's losses. In four probe runs and two natural runs at 80 ms ±20,
  five on a quiet machine kept every respawn and rejoin shot on the server's
  frames with its directions, each raise exact; the control with the old rule
  caught the weapon up (9 of 34 respawn shots on the frame). The sixth run,
  on a busy machine, raised exactly but lost shots to stale commands, the long
  client frame problem fixed in the same round (above). `mp_predicted_hitscan_state.py`
  fails 42 single-reversal controls (nine new).
- [ ] **MP-08 — P1, qualification and decision: network and content interoperability.**
  Qualify real cross-platform/architecture peers over IPv4 and IPv6, fragmentation/
  MTU/rate limits, congestion, high player counts, discovery and reconnect. Preserve
  the bounded multi-address/family failover sequence implemented
  below; qualify real multi-record DNS separately. Exercise ordered pure assets,
  content-only mods and explicit trusted
  local code-module admission. Keep the same-platform pure compatibility token
  distinct from cryptographic module verification or anti-cheat; standard builds
  do not enable direct asset downloading. Document clear rejection of unsupported
  protocols: retail 2.85 interoperability is a separate future scope decision,
  not a version-number change to openQ4 2.42 or a prerequisite for retail assets.
  Progress, 18 October: fixed command-argument ownership during list growth and
  reload replay, which dropped the baseline client's `connect` command. The
  [retail ledger](../retail-baseline-ledger.md#stage-two-connection-regression)
  records a passing four-role stock baseline, 185 native checks and a failing
  shallow-copy control. The broader peer/architecture/interoperability gate
  remains open. The player [networking guide](../../user/multiplayer-networking.md#ipv6-connections)
  now explicitly documents single-address DNS selection and the numeric-address
  workaround when the chosen endpoint is unreachable.
  October 22: published 0.13.0 and the voice-enabled candidate explicitly refuse
  each other in both directions: missing packages with pure checking, declaration
  checksum mismatch without it. The four scenarios produce no unknown voice
  messages, but no mixed-release peer joins or transmits; they do not qualify
  mixed-release voice. Capability-gating regression checks pass separately.
  [Exact compatibility scope](../audio-voice-evidence.md#mixed-release-voice-check-22-october-2026).
  The [cross-platform peer evidence](../retail-baseline-ledger.md#cross-platform-pure-peers-18-october-2026)
  adds passing Windows-client/Linux-server IPv4 and scoped IPv6 pure joins and
  successive reconnects. Canonical ZIP metadata fixes otherwise identical
  host-built PK4s failing package identity. WAN impairment, concurrent load,
  discovery, other architectures and the remaining content cases stay open.
  October 23: hostname connections now try up to eight resolved addresses:
  the historical first choice, then alternating families, with three
  unanswered challenges each. A runtime probe joined an IPv6-only loopback
  server through `localhost`: after three unanswered challenges to
  127.0.0.1 the client moved to `[::1]` and entered the game. Native ordering
  and failover tests cover the shared helper. The networking guide documents
  the sequence. Real multi-record DNS, WAN impairment and concurrent load
  remain open.
  Progress, 24 October: simulated WAN conditions now exist on every platform
  (see MP-07). With 20 bots on a dedicated server, one remote client holds
  16-17 ms frames and a steady 140-148 ms prediction target under 50 ms
  latency, 10% loss and 20% duplication, with no deferred snapshots or
  overflowing messages. Earlier resync bursts traced to CPU starvation on the
  shared machine; a client that cannot hold 60 Hz still falls behind toward the
  1 s cap ([evidence](../mp-network-qualification.md#high-player-count-24-october-2026)).
  Real WAN peers, load across machines and discovery remain open.
  Later on 24 October: congestion and rate limits on a simulated bottleneck. A
  three-bot match needs about 6 KB/s downstream; links with spare capacity add
  only queueing. A 6 KB/s link congests and feeds itself: the server offers
  1.7 times the demand, snapshots fall 28% and the lead reaches 224 ms. A
  client connecting with `net_clientMaxRate 5000` removes the congestion (no
  drops, 160 ms lead) at the cost of snapshot rate
  ([evidence](../mp-network-qualification.md#congestion-rate-control-and-burst-loss-24-october-2026)).
  Whether the server should adapt its rate on its own is a design decision;
  the networking guide tells players to lower `net_clientMaxRate`.
  Progress, 3 November: the checks one machine can qualify pass, and three
  defects are fixed
  ([evidence](../mp-network-qualification.md#discovery-reconnects-content-and-retail-refusal-3-november-2026)).
  A LAN scan lists a pure dedicated server over IPv4 loopback and over this
  host's own scoped link-local IPv6 address. The client then joins it three
  times in a row, through the scan, by endpoint and by `reconnect`, in the same
  slot. IPv6 loopback has no link to scan and joins by endpoint. Windows
  servers never heard IPv6 scans: Windows delivers `ff02::1` only to sockets
  that joined it, and they now do. Ordered pure content, content-only mods and
  trusted local modules pass eight scenarios. A matching client joins, a
  missing or altered package is refused, modules in the save path or a PK4 are
  ignored, and a mod's module loads only with `net_serverAllowServerMod 1`. An
  incomplete `mod.json` now falls back to the openQ4 game, not retail-only
  content. The retail `Quake4Ded.exe` (2.85) is left out of the scan and
  refused for its protocol before openQ4 follows it into `q4mp`; it used to be
  refused as a missing mod. A 1.4.2 client's challenge, reproduced from
  `Quake4.exe`, is now answered with `server uses protocol 2.41` instead of
  silence. The pure token stays a same-platform compatibility check, not
  cryptographic module verification or anti-cheat. Real WAN, cross-machine and
  other-architecture peers, real multi-record DNS and the retail client binary
  itself remain open; the user deferred the peer gates on 28 October.
  Follow-through, 3 November: [fragment assembly qualification](../mp-network-qualification.md#weapon-hit-geometry-and-fragment-ordering-3-november-2026)
  fixes delayed older packets discarding a newer message prefix, refuses
  fragments larger than the family's limit, and assembles aligned fragments in
  any order with bounded storage. The impaired IPv6 run exposed a reliable-queue
  overflow when same-message reordering discarded fragments; its failed report
  is retained. Production send/reassembly fixtures
  cover both families through 16 KiB, interleaving, missing/out-of-order packets,
  duplicates, exact-multiple terminators and malformed headers, with eight failing
  reversal controls. This does not qualify physical path MTUs or deferred peers.
  The final staged Windows build passes three pure joins each on IPv4 and IPv6
  loopback under seeded delay/jitter/loss/duplication (221 and 275 received client
  fragments), with unchanged runtime hashes and clean exits. The 59 broader
  match/network contracts pass. Real WAN, physical MTU and architecture gates
  retain their previous scope and deferrals.
  Progress, 5 November: the retail-client check now runs the real binary on
  request. `mp_retail_protocol_smoke.py --retail-client-binary` starts the
  installed `Quake4.exe` windowed and loopback-bound, connects it to the openQ4
  server and requires the protocol refusal in its own log. The Steam 1.4.2
  executable demands elevation (WinError 740) and the harness never elevates,
  so the check is step 8.4 of the [human checklist](../mp-human-qualification.md#mp-08-real-network-conditions),
  run from an elevated prompt. The default run passes again on the current
  stage. The retail 2.85 server is refused for its protocol and never joined,
  and the openQ4 server answers a 1.4.2 challenge with `server uses protocol 2.41`.
  Decision, 9 November: openQ4's generated caches are never trusted on a pure
  server, because a cache entry's source stamp is public pak metadata and its
  pixels are bound to nothing. Reading the image cache before connecting no
  longer restarts the engine, though; the client reloads those images once the
  lock is in place (render API 33). A first pure join on `mp/q4dm1` now reaches
  gameplay in 7–10 s instead of 50–58 s
  ([decision and evidence](../mp-network-qualification.md#generated-image-cache-on-pure-servers-9-november-2026)).
  The level-load caches of the experimental `com_levelLoadModernization 1`
  follow the same rule: none is read while pure, and models, worlds, collision
  and animations decoded from them before the lock are derived again at the
  next level load
  ([evidence](../mp-network-qualification.md#level-load-caches-on-pure-servers-9-november-2026)).
  The session's expanded loading background for windows that are not 4:3 is
  now composed in memory from VFS reads the lock admits and never saved, so
  pure clients show it too and a widescreen client that loaded a map first no
  longer restarts on its pure connect; files older builds saved are still
  purged at the lock
  ([evidence](../mp-network-qualification.md#expanded-loading-backgrounds-on-pure-servers-9-november-2026)).
  Progress, 13 November: checklist row 8.1's match runs on one machine over a
  simulated 1280-byte path (`net_forceMTU`, `mp_path_mtu_soak.py`). With the
  path carrying IP fragments, a 12-player q4ctf1 CTF match on a pure dedicated
  server holds for five minutes on IPv4 and IPv6 with no overflow, drop or
  disconnect. Inside the match IPv6 stays within 1,232 bytes, but over a path
  that drops IP fragments neither family can join: the `infoResponse` asked
  for before the challenge and the `connectResponse` carry the whole
  server-info dictionary, about 1.8 KB, outside the fragmenting channel.
  A message that packing grew past a fragment now leaves in fragments instead
  of one oversized datagram
  ([evidence](../mp-network-qualification.md#a-1280-byte-path-mtu-13-november-2026)).
  Decision and follow-through, same day: the user chose to shrink the replies.
  The info reply keeps the browser's keys and players and fills the rest to
  1,232 bytes; a client that names the new connect capability gets a connect
  reply with only the loading keys and a trimmed roster, and the full server
  info follows in the channel's game-init message, sent again if lost. Older
  builds on either end get the old replies. Over a fragment-dropping 1280 path
  the IPv6 match now joins and holds five minutes with nothing over 1,232
  bytes; IPv4 still cannot, because its channel fragments are 1,300 bytes
  ([evidence](../mp-network-qualification.md#connection-replies-that-fit-one-packet-13-november-2026)).
  The physical-MTU row stays open.
  Progress, 14 November: [netcode audit](../mp-network-qualification.md#netcode-audit-14-november-2026).
  A read of the channel, server, client, replication and prediction code,
  each finding re-read against the source before it was changed. Fixed with
  no change to the network format: a snapshot read between tics was drawn
  without being replayed; a stall's queued snapshots wound the catch-up up;
  unreadable server data left the map running with no connection; a client in
  the game could be begun twice; user info and reliable game messages had no
  budget; snapshots were paced on a millisecond boundary and fragments left one
  a frame; a full reliable queue wedged the channel; entity ids broke after
  524,288 spawns on one map load; broadcast sounds were aged against the
  predicted clock; one missed snapshot hid a death or a hit. The three MP-07
  branches of 13 November are merged with it. `network_channel_backlog_state.py`
  executes the channel with six failing controls, and `network_security.py`
  pins the rest. Measured on loopback: interpolated frames 50.2 to 60.0 a
  second on a 60 fps client behind 40 ms, snapshots from a 24-30 mix to 30 a
  second; the reconnect smoke, the 12-player fragmenting-path soak and the
  impaired firing-view capture pass.
  Progress, 15 November: the user chose one new network format for them, and
  [protocol 2.42](../mp-network-qualification.md#network-protocol-242-15-november-2026)
  makes them: a keyed tag in every channel packet, a hit-confirm counter in
  place of the one-snapshot bit, 16-bit velocity for other players with the
  exact value for the owner, a 48-bit projectile launch direction, one-byte
  snapshot tags, a command-slack report in the snapshot header (logged, not
  steered by yet) and one fragment size for both address families. Older
  openQ4 builds are refused like retail; 2.41 multiview demos still play.
  Still open as decisions: predicting jump pads for the local player, a
  per-address connection limit, a private salt for the hit-scan spread,
  carrying the snapshot base in the unreliable snapshot header (decoupling
  delta base advancement from reliable-queue stalls), and per-peer adaptive
  snapshot throttling on WAN ping spikes/saturation (comparing outgoing server
  rate against client-reported received rate in `AsyncServer.cpp`).
  Progress, 17 November: [multiplayer audit](../mp-audit-2026-11-17.md#engine-network-layer).
  Six fixes with no change to the network format: the 2.42 packet tag is
  written unsigned (every tag with its top bit set logged a value-overflow
  warning); an out-of-band bad-challenge notice or denial is obeyed only
  during the handshake that draws it (one forged packet, or a late duplicate
  `connect`, used to end an in-game session); `auth` and runt packets print
  nothing outside developer mode; an rcon lockout is carried across a map
  change instead of lasting the new map's length; a master lookup that failed
  is tried again at each forced heartbeat instead of being reported as a
  success; an oversize datagram no longer ends the frame's packet drain.
  The network contracts pass with the changed lines. Left open: the global
  challenge budget and IPv6 per-source keying, rcon limiter eviction, a
  staged join burst, dropping a client that sends malformed packets, and
  names containing byte 0xFF.
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): all six closed.
  By the owner's decision a `connect` that proves its challenge is no longer
  charged to the reply budget, and rate limits key an IPv6 source on its /64.
  An rcon entry holding failures is never evicted (a new source is refused
  while every entry holds some), and its windows survive a map change. A join
  sends the other clients' user info as the joiner's reliable queue frees
  room. Eight unreadable packets in ten seconds drop a client, silently
  unless `net_channelShowDrop` is set. Byte 255 is sent as `.`. Covered by
  `network_security.py` and the channel fixtures; not run against a hostile
  client or a full server.
- [ ] **MP-09 — P1, implementation and qualification: bot combat strength.**
  Each skill level fights as [its description](../mp-bots.md#what-each-skill-level-feels-like)
  says, and skill 5 threatens a strong player. Gates: on the plain skill curve,
  `mp_bot_skill_ladder.py` shows every level beating the one below it on cross
  kills and damage, with skill 1 still beatable. Then play against people
  confirms skill 5 is hard but beatable by movement.
  Progress, 1 November: skill 5 was easy because the aim had no anticipation.
  It trailed a steady runner by 26 units, off the hull, and the turn trailed
  anything crossing the view by 0.22 s. The tight cone then held the trigger,
  so skill 5 dealt about skill 1's damage. A new `aimAnticipation` trait, a
  slew that pursues the aim point, a relative hold-fire gate and long bursts at
  skills 4-5 fix it. Skill 5 against skill 1 went from 216 to 446 damage per
  bot-minute and from 7:3 to 17:5 cross kills; 5 beats 3 (20:9) and 3 beats 1
  (17:5) ([evidence](../mp-bots.md#combat-strength-1-november-2026)).
  Later on 1 November: a five-level round robin (22 matches, 6,362 kills)
  found skill 2 too far above skill 1 (steps 99, 56, 57, 60). Skill 2's row
  now sits 60% of the way from skill 1's, giving 83 ± 11, 72 ± 14, 57 ± 9 and
  60 ± 10, consistent with even spacing ([evidence](../mp-bots.md#skill-levels-1-november-2026)).
  Remaining: play against people, and retuning the curve from what that shows.
- [ ] **MP-10 — P2, implementation and qualification: buying rules and the
  buy card.** A buying server sells by Quake 4's rules or The Awakening's as
  one option (Create Server, vote, admin), and the buy menu presents in the new
  interface's in-match card construction ([reference](../mp-buying.md)). Gates:
  `mp_buying_rules_contract.py`, `openq4-ui-retained-buy`, the retained gate's
  buy-card case and `capture_buy_menu.py` on OpenGL and Vulkan, with a remote
  client building the modded weapon from the snapshot; then real keyboard and
  controller purchases and the mods judged in play.
  Progress, 13 November: the expansion's buy menu was a prototype (prices in
  its labels, two mods with no def, items that need its content). Its catalog
  now lives in `buyCatalog` with retail's items priced by the content, its
  prices and cash awards in code, four mods the base content defines, the Dark
  Matter Gun and FC Armor Regen. Mods travel in the player snapshot, survive a
  buying mode's death and never give a clipless weapon a reload. The match
  rules' buying mask now covers the four CTF modes, which had kept a buying
  CTF match in warmup. Remaining: hands-on play and the UI register's FLOW-010
  acceptance with a visual-spec record of the card's detail-column reasons.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#gameplay)): a buy
  from a bind or the buy card is no longer lost on a remote client (it went
  through the event path that drops outside a new frame); the Chain Lightning
  Mod chains in multiplayer, to opponents in play and never to its owner or
  team mates; FC Armor Regen no longer ends with a burst of lost armour; the
  Ammo Regen rune leaves a weapon arena's unlimited ammunition alone. None of
  these was run in play. Still open: the Bounce Shot and Burst Fire
  projectiles are single-player definitions with no physics sync, so a remote
  client draws them flying straight; and Classic armour bought at 100 points
  costs credits for nothing.
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): both closed.
  `projectile_hyperblaster_bounce1_mp` and `projectile_rocket_homing_mp` send
  their physics with the weapons' multiplayer tuning, and a Classic armour
  purchase that would add nothing is refused before it is charged (bots value
  Classic armour by what it adds, MP-11). A remote-client capture of each mod
  is still owed.
  Progress, 30 November ([reference](../mp-buying.md#no-expansion-content)):
  buying no longer reaches for expansion content. Stock content has no
  `powerup_fc_armor_regen`, and the HUD's lookup fell back to type 17 and ended
  the match with an error once a team bought FC Armor Regen; multiplayer now
  takes a missing powerup def as none, with a stock icon. FC Armor Regen works
  on the flag carrier, as the expansion named it, and is sold only in Capture
  the Flag; DeadZone control credits respect the ceiling; `buy` lists what is
  sold and says why a purchase is refused. A hidden-window listen server on
  stock content bought FC Armor Regen without error and raised only the flag
  carrier's armour; not yet played by a person.
- [ ] **MP-11 — P2, implementation and qualification: Classic multiplayer ruleset.**
  A Quake 2 inspired ruleset over the stock maps and weapons
  ([player guide](../../user/classic-ruleset.md)), selected by `si_ruleset` and
  latched at map load on server and clients. Weapon, ammo and item numbers are
  an overlay on the shipped entity definitions (`src/mpgame/mp/ClassicRules.cpp`),
  applied before anything spawns and reverted when the map unloads, so no
  replacement content ships and the stock ruleset is untouched. The armour
  tier, hook state and double-jump window ride the snapshot only on Classic
  maps; the hook's pull runs in the player physics so the owner predicts it.
  Gates: a person plays Classic DM and CTF with real input, judges the hook,
  the stair double jump and the weapon balance on the stock maps, and the
  findings are folded back into the overlay.
  Progress, 13 November: implemented and checked on Windows/Vulkan with a
  listen server, bots and a connected client: overlay applied on both ends,
  blaster spawns, Quake 2 armour conversion, mega health drain, hook pull on
  the host and a predicted remote client, Create Server Rules tab. Remaining:
  real-input play, bot hook use, Classic pickup names and an armour-tier HUD tint.
  Progress, 14 November: the multiplayer armour icon takes the tier's colour
  (green jacket, yellow combat, red body) on the Remastered and stock HUDs;
  `guis/hud.gui` keeps its earlier layout as save revision `hud_r4`, and The
  Awakening's generated HUD leaves the tint out. Remaining: real-input play,
  bot hook use and Classic pickup names.
  Progress, 14 November (hook): bots take hook shortcuts (`rvBot::UpdateHook`,
  `hookUse` trait, `bot_grapple`): a corner further along the route in sight,
  well short of the route in a straight line or a climb, with a world bite over
  it that the body can follow; two or three pulls a minute with four skill-5 bots
  on q4dm1, landing over the corner. The hook anchors to movers, lets go on
  teleport, flies by a function of the throw so every end draws it smoothly,
  and has stock throw/bite/reel/release sounds. The overlay now rebuilds the
  engine's entityDef dictionaries through the engine's own `FreeData`/`Parse`;
  editing them with game-module `idDict` code had corrupted the engine's string
  pool, and the client crashed on quit after every Classic map.
  `mp_classic_grapple_contract.py` pins all of it. Remaining: real-input play
  and Classic pickup names.
  Progress, 14 November (bot hook): one bite search for any landing (a ceiling
  over it, points above it, points just past it); fall rescues back over the
  last floor or a nearby corner when the navmesh proves a fall into nothing or
  128+ units down unsafe; a stalled route tries the hook on its nearest corners;
  carriers and withdrawing bots may turn from a fight to throw; a pull that
  arrived allows the next after 0.3 s; `hookUse` scaled by style; `bot_debugNav 2`
  draws the plan; `mp_bot_audit.py` counts hook events and `--min-hook-pulls`
  gates them. Six skill-4 bots, 120 s: q4dm1 (all modes) 8 and 6 pulls, no misses,
  no world deaths; q4ctf1 26 pulls (2 rescues, 1 unstick). q4ctf5's open
  walkways give the hook nothing to hold, so it planned two rescues and made
  no pulls there.
  Progress, 23 November (ruleset audit): every overlay row checked against the
  stock definitions and Quake 2's and Threewave CTF's values. Fixed: zoomed
  seeking nails kept a 25-point splash; the expansion napalm launcher
  respawned every 5 s; slower rockets died at 3,900 units (fuse 12); quad was
  Quake 4's 3x, now Quake 2's 4x; tiered armour ignored Scout; Regeneration's
  overheal never drained once Classic disabled the stock decay; flag defence
  followed the moving flag pointer instead of the base flag; the capturer got
  no assists; a capture left the "hurt the carrier" marks standing.
  `mp_classic_grapple_contract.py` pins them. Live: a Classic CTF bot match on
  q4ctf1 applied all 156 values with none missing and played without an MP
  module fault, but only in warmup, so the CTF awards were not exercised live.
  Kept as deliberate deviations: Quake 4's linear splash falloff (Quake 2's
  stays stronger further out), flag defence needs sight and 400 units (Threewave
  took either), and the zoomed machinegun keeps 10 damage at 5 shots a second.
  Remaining: real-input play, a CTF capture on a live server, and Classic
  pickup names.

- [ ] **MP-12 — P1, implementation: casual match flow and voting parity.** Bring
  to every server what exists today only inside a managed match, or not at all,
  measured against Muff Mode, CPMA and Q4MAX
  ([comparison](../competitive-match-reference-audit.md#reference-comparison-against-quake-ii-rerelease-muff-mode-cpma-and-q4max-15-november-2026)).
  Team timeouts and a technical pause on casual Duel, Team DM, CTF and round
  servers through the managed `MatchTime()` primitive, with a per-side budget
  and a resume countdown; captain and operator team locks; a spectator lock
  (`g_spectatorLock`); pause on a player's disconnect (`g_pauseOnDisconnect`);
  an inactivity policy that warns, moves to spectators and then drops, and
  never fires in a paused match; an intermission that shows the final
  scoreboard, an awards reel and the next map before the cycle advances; and a
  forfeit from the console. One vote surface with the names Quake players type
  (`callvote`/`cv`): `map`, `nextmap`, `restart`, `gametype`, `ruleset`,
  `modifier`, `preset`, `timelimit`, `scorelimit`, `roundlimit`, `overtime`,
  `shuffle`, `balance`, `cointoss`, `random`, `kick`, `mute`, `readyall` and
  `timeout`, each a typed operation through the managed pipeline's validation,
  with a pass percentage, a per-map vote limit, a spectator-vote policy and the
  existing cooldown, each disableable from `si_voteFlags`. Casual behaviour is
  unchanged until a server turns an option on. Gates: asset-free contracts for
  every new operation and vote, a live smoke with three humans on OpenGL and
  Vulkan (timeout, pause on disconnect, inactivity, intermission, each vote),
  the Create Server and Match Control rows localized in every language, and the
  [competitive matches guide](../../user/competitive-matches.md) and
  [server setup guide](../../user/server-setup.md) updated.
  Progress, 15 November: the first implementation round. Votes: `callvote`,
  `cv` and `vote yes|no` reach the inherited packed vote, which gains
  `nextmap`, `shuffle`, `balance`, `scorelimit` (the limit the mode scores
  by), `roundlimit`, `ruleset q4|classic`, `instagib`, `overtime`,
  `cointoss`, `random` (a map that supports the mode, drawn when the vote
  passes) and `readyall` (only in a warmup that waits for ready players);
  the flag word is a long on all three vote messages. `g_votePercent` (51,
  the inherited majority) decides the pass, and a vote fails as soon as the
  undecided could not carry it; `g_voteLimit` caps a connection's calls per
  map; `si_spectatorVote` admits spectators, never bots. Timeouts: the
  rules core no longer confines a timeout budget to managed matches, the
  casual import takes `si_timeouts`/`si_timeoutLength` in team modes, an
  active human on a side may call and end its own timeout through the
  typed operation path (`timeout`, `timein`), the host, a referee or the
  dedicated console may `pause`, a casual server announces the pause and
  the resumption in the centre of the screen, and clients now move their
  HUD clock origin with a frozen frame, which managed pauses needed too.
  Policies, all off by default: `si_spectatorLock` (1 keeps spectators out
  of live play, 2 keeps players in), `g_inactivity` (warn at half time, then
  spectators, or a drop when the server has none; bots and paused play
  never count) and `g_pauseOnDisconnect` (a technical pause with an expiry
  when a playing human leaves a live team match; the abort check runs when
  it ends). `mp_casual_match_flow_contract.py` pins all of it, the vote
  security and electorate contracts and the player-targets fixture follow
  the wider flag word, and `mp_casual_flow_smoke.py` plays it on a hidden
  listen server: on 15 November (OpenGL, q4dm1, two paused bots) it passed all eleven checkpoints: a coin-toss vote, a team timeout that expired into the resume countdown and back to play, a second ended early by `timein`, a refused third with the server reason printed at the console, a `roundlimit 5` vote once the cooldown (game time, which the pauses hold) had passed, `si_spectatorLock 2` holding the host in play, and `g_inactivity` moving it to spectators, which ended the match as abandoned with no human left. Deferred to the next round: casual team locks
  (locks are lobby-only and casual servers have no captains), the console
  forfeit (it needs a side-consent transport), the intermission awards reel
  and next-map announcement, the `mute` vote's row on the Vote page (the vote
  itself landed with MP-18 on 22 November) and the
  `modifier`/`preset`/`arena` votes (MP-14's layer) and MP-16's
  `spectatorchat` vote (`si_voteFlags` bits from 20 are reserved for them), Duel
  casual timeouts, and Vulkan, dedicated, remote-client and real-input runs.
  Progress, 30 November: Next Game. The end-of-match review ends early once
  its players want to move on, as a fire press left a Quake II or III
  intermission: a fresh fire press, the summary card's Next Game (its back
  verb, formerly Return to game; the fire key over the card too) or `ready`
  marks a human ready, announced in chat; the review ends when all are, or
  10 s after the first, never under 5 s (Tourney 10 s), and bots have no say.
  The card's request travels as the one-byte ready message, which the server
  reads as Next Game during GAMEREVIEW only, so the wire format is unchanged.
  `g_gameReviewReady 0` restores the fixed `g_gameReviewPause`; the Arena
  campaign keeps its ceremony. A hidden listen-server probe moved on at the
  five-second mark; the retained summary checks cover the prompt. Open: a
  dedicated server with several humans and real input.
  Progress, 23 November: the intermission. With `g_intermissionAnnounce 1` (off
  by default) a casual server's final scoreboard names the next map in chat,
  the map the rotation will load (`ServerPredictNext`), and the change does
  not name it again; a pick, when offered, names its own maps instead. The
  awards reel then reads out the stat manager's end-of-match awards, one
  award a player a round, one line every two seconds, each localized by the
  client; managed matches and the Arena campaign are left alone.
  `mp_casual_match_flow_contract.py` and `mp_map_database_contract.py` pin it,
  and `mp_map_rotation_smoke.py` plays it on a pure dedicated server with two
  bots and a hidden client: quiet until turned on, the next map named once
  during the scoreboard and loaded, each award read out reaching the client.
  The scoreboard itself stays Quake 4's; a reel on the scoreboard GUI is open.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#match-flow-votes-and-pauses)):
  nine defects fixed. The idle drop no longer deletes a player inside its own
  think; a casual server keeps a limit changed by a vote, at the console or
  by hosting again (the rules import laid the first values back at every map
  start), and a joining client's own settings are left alone; a player who is
  eliminated or on the scoreboard can vote; `si_spectatorLock` holds someone
  who connects with `ui_autoJoin`; `g_pauseOnDisconnect` is one pause a side
  a match, ends when the player is back, lets them back in under the lock and
  ignores kicks and idle drops; the stock vote menu obeys `g_voteLimit` and
  the next-map switch. The idle drop, the kept limit and the client's
  settings were [run](../mp-audit-2026-11-17.md#checked); the electorate, the
  lock and the disconnect pause are covered by their contracts only.
  Progress, 23 November: the votes MP-14 and MP-16 waited for. `callvote modifier <name> 0|1` (or the modifier's own name: `quadhog 1`), `arena <weapon|none>`, `preset <name>` and `spectatorchat 0|1` are bits 21 to 24 (`VOTEFLAG_MODIFIER`, `_SPECTATORCHAT`, `_PRESET`, `_ARENA`, `NUM_VOTES` 25), each with its payload after the MP-12 fields only when its flag is set, so a vote without them is laid out as before. The server checks each through the layer's own rules (Quad Hog only where the ballot leaves Deathmatch; a preset the server has whose game type a map plays, alone in its ballot) and refuses one that changes nothing; a passed modifier or arena restarts the match through `CheckModifierChange`, a preset as the `preset` command does. `g_spectatorChat` is in the server info so every Vote page knows its value. The retained Vote page offers Quad Hog (in Deathmatch), Vampiric Damage, Weapons Frenzy, a weapon arena, a built-in preset, spectator chat and **Mute Instead of Kicking** for the player chosen (the mute vote's row). `mp_vote_extensions_smoke.py` passes on a hidden OpenGL listen server: three refused calls start no vote, then Quad Hog, a rocket arena, spectator chat and the standard preset each pass and apply.
  Progress, 30 November: the match controls a command-by-command check against
  CPMA, Muff Mode and Q4MAX still found missing
  ([record](../mp-match-commands.md)). Team locks on casual servers in every
  phase (`lock`/`unlock`, a player's own team under `g_teamLock 1`, either
  team for an operator; an emptied team and a new map unlock), `forfeit` for
  a Duel seat that is not ahead or by an operator for a side, Duel timeouts
  from `si_timeouts`, and the operator commands `abort`, `allready`,
  `setteam`, `shuffle`, `resetmatch`, `serverNextMap`, `setmap` and `forcevote` for
  the host, the console and a logged-in admin, who now runs a casual match
  while playing as well as watching; `players` lists everyone. The typed
  commands use the existing operations with three narrow casual grants in the
  operation context; the others are appended admin request values a 0.15.0
  server refuses. `mp_match_commands_contract.py`, new native moderation checks
  and `mp_match_commands_smoke.py` (hidden listen host and a remote client,
  Team DM and Duel) pass on OpenGL.
  Progress, 30 November (Create Server): the host sets every one of these
  policies, and the match type, the ready-up share, the countdown, round time,
  vote rules, tick rate, message of the day and admin and referee passwords,
  from Create Server, in titled sections with a tooltip on every row
  ([record](../ui/create-server-audit.md)).
- [ ] **MP-13 — P2, implementation: map pools, rotation and the player queue.**
  Replace the `si_mapCycle` string and `mapcycle.scriptcfg` with one structured
  map database (Muff Mode `mapdb.json`, CPMA `map_cfgdir`): for each stock or
  installed map, the modes it supports, its player-count bounds and an optional
  per-map configuration applied at load and reverted at unload; maps discovered
  rather than listed. A rotation that respects the bounds and the current
  player count; a player queue (`mymap`, one entry a player, consumed at the
  next change); an end-of-match pick from three candidates or a next-map vote;
  and the series pool, the Create Server catalogue, the Vote and Admin pages,
  the browser filters and the bots' map checks read the same database. Gates:
  a contract that every menu, filter and vote enumerates the database and
  nothing else; a dedicated-server rotation smoke over bounds, queue and pick
  with bots; the [server setup guide](../../user/server-setup.md) updated.
  Progress, 15 November: the database and everything in the game module that
  lists maps. `mpMapDatabase` (`src/mpgame/mp/MapDatabase.*`) is a bounded core
  with no engine dependency: entries discovered from mapDefs (none listed),
  gametype masks, player bounds (a mapDef's `minPlayers`/`maxPlayers`, else
  two to four for tourney arenas and four or more for maps with no
  free-for-all mode), rotation/vote/queue flags and up to sixteen settings a
  map. The server's `mapdb.txt` (`g_mapDatabase`) overrides them and may list
  the rotation; a file with an error is refused whole, by line. The rotation
  (`g_mapRotation`: stay, in order, shuffled, or the legacy `g_mapCycle`
  script) passes over maps outside their bounds and ignores the bounds rather
  than stall; `si_mapCycle` remains the rotation's list. The queue (`mymap`,
  one entry a player, `g_mapQueue`) is played first, then the end-of-match
  pick from three candidates (`mappick`, `g_mapPick`), then the rotation. The
  engine asks the game before it reads the server info for a map change
  (`idGame::ValidateServerSettings`, unused until now), so a map's settings
  are in force from its first frame and the previous map's are back; a map
  may not set the map, gametype, pool, purity, slots, name or a password. A
  casual session imports its rules from the settings once and mirrors them
  back at every map start, which overwrote a map's own frag limit in the
  first live run; the database now has that import repeated whenever it
  changed a setting (`InvalidateCasualRulesImport`), and managed matches take
  no per-map settings. The
  server publishes `si_nextMap` and `si_mapPick`. Map votes (both forms), the
  retained Vote and Admin pages, the stock map lists, the implicit series
  pool, `PickMap`, the server card's next map and rotation and
  `MultiplayerResolveMapDecl` read the database; nothing in `src/mpgame`
  enumerates map decls outside it except the developer levelshot helper.
  `GAME_RELIABLE_MESSAGE_MAPDB` carries the two player requests, flood-gated
  to one a second. `mp_map_database_contract.py` pins all of it and executes
  the core alone (tokens, bounds, rotation, shuffle, queue, pick, nineteen
  malformed override files, a full database); `mp_map_rotation_smoke.py`
  runs a pure dedicated server with two bots and one client through bounds,
  per-map settings, a refused vote, the queue and the pick (44 checks, pass
  on Windows x64)
  ([release record](../release-completion.md#one-list-of-maps-a-rotation-that-fits-the-server-a-map-queue-and-a-pick-15-november-2026)).
  Bots have no per-map list to convert: the navmesh is built from collision
  on any map. Remaining: the Create Server catalogue, its levelshot list and
  its map-cycle field are engine code with their own mapDef filter
  (`Session_menu.cpp`), and the gametype table they would need lives in the
  game module; the queue and the pick are chat and console only, with no
  retained page and no row in the UI register; the server card's wording in
  the hash-bound menus specification still says `si_mapCycle`; the browser
  has no map filter to convert; shuffle and the legacy script mode are
  covered by the core harness and by reading, not by a live run; nobody has
  played it, and only Windows x64 has run the smoke.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#rulesets-the-map-database-presets-and-buying)):
  the rotation, the prediction and the pick use the game type set for the
  next map; a player who was a client and then hosts gets their `mapdb.txt`
  on the first map; map votes ask the database, so a `modes` override counts;
  the shuffle's recent window follows the rotation's size; a queued map is
  not taken twice by a slow frame; a quit puts a map's own settings back
  before the configuration is saved; a byte order mark no longer fails the
  file. Covered by the map database contract, not by a run. Open: the
  database's publish still does a full `rescanSI`, and `ServerAdvance` is not
  gated for managed matches.
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): both closed. The
  database publishes its two keys with the new engine command `publishSI`,
  and a managed match stays on its map at the end of its review instead of
  having the rotation rewrite `si_map`. `mp_map_rotation_smoke.py` passes on
  the build, the client reading the next map and the pick from the server info.
- [ ] **MP-14 — P2, decision and implementation: rulesets, modifiers and presets.**
  Muff Mode layers Instagib, Quad Hog, Vampiric Damage, Weapons Frenzy and
  NadeFest over any mode and names 58 presets; CPMA composes modes from
  `modes/*.cfg`. openQ4 has `si_instagib` over any mode, `si_ruleset` (stock or
  Classic) and eight managed profiles. Define one modifier layer in the rules
  core, each modifier a replicated flag with its own HUD and browser label:
  Quad Hog (one quad, the carrier scores), Vampiric Damage, Weapons Frenzy
  (fast respawns and regenerating ammo), a single-weapon arena family built
  from Quake 4's own weapons, a Last Man Standing round mode on the Clan Arena
  state, and self-damage, knockback and fall-damage scales with weapon-respawn
  and powerup switches. Named presets (`si_preset`: a compiled table plus
  `presets/<name>.cfg`) set gametype, ruleset, modifiers and limits atomically
  at a match boundary, votable and selectable in Create Server. OPT-05 kept
  factories and rulesets outside scope; MP-11 has since shipped a ruleset, so
  this item records the decision in its place. Overload, Harvester, Domination
  and Attack & Defend stay reserved under OPT-05. Gates: each modifier has a
  contract, a bot run and a predicted remote-client run on OpenGL and Vulkan;
  presets round-trip through vote, Create Server and `si_matchRules`; the
  browser and join card show the active modifiers; a person plays each
  modifier once with real input.
  Progress, 15 November: the layer, the scales and the presets are built
  ([reference](../mp-modifiers.md), [player guide](../../user/server-setup.md#modifiers-and-presets)).
  Decision recorded there: modifiers are rows of one table latched in
  `idMultiplayerGame::SetGameType` on every peer, never game types, and a
  preset is allow-listed typed data that is parsed and never executed.
  Instagib moved into the layer unchanged. New: Quad Hog (Deathmatch, one
  server-spawned quad, only frags by or on its carrier score), Vampiric
  Damage, Weapons Frenzy, ten weapon arenas, `si_powerups`, `si_selfDamage`,
  `si_knockback`, `si_fallDamage`, `si_weaponRespawn`, `si_preset` with eleven
  built-in presets and `presets/<name>.cfg`, the `modifier`, `weaponArena`,
  `preset` and `listPresets` commands, `si_modifiers` for the browser, and
  Create Server's Modifiers tab in twelve languages.
  Evidence (Windows, OpenGL, hidden listen servers on stock maps with skill-4
  bots, `mp_modifiers_smoke.py`): Quad Hog on `mp/q4dm1` spawned two quads, bots
  took the quad five times, once from where the hog fell, and a quad nobody
  reached was taken back after 20 s; of 23 frags the 12 by or on the hog scored,
  and the final scores add up to those 12. Vampiric Team Deathmatch: 130 hits
  healed their attacker for 975 health in all, none across a team, the highest
  health was 166 of the 200 cap, and the map had no health pickup.
  `preset rocketarena` restarted the match with all four players holding the
  rocket launcher and gauntlet with unlimited ammo, no weapon, ammo or powerup
  pickups and the stock health and armour; `si_instagib 1` set by hand cleared
  `si_preset`; `preset standard` brought the stock pickups back; under Weapons
  Frenzy an idle player's machinegun ammo went from 100 to 300; a preset file
  with a forbidden setting was refused whole with its line number, and
  `presets/friday.cfg` loaded as "Vampiric Team Deathmatch (Lightning Gun)".
  `preset instactf` on `mp/q4ctf1` kept both flags, left no pickups and held its
  capture limit of 8 through the restart. A second client joining a Vampiric
  rocket arena without powerups, and one joining Quad Hog, latched the same
  modifiers and title as the host, populated the same pickups, saw every
  player's loadout and saw the Quad Damage on the hog; neither log reported an
  entity disagreement. `mp_modifiers_contract.py` runs the shipped
  `Modifiers.cpp` and `Presets.cpp` against doubles (the resolve rules, token
  round trips over every combination, preset drift, preset files and the
  commands), and `server_browser_contract.py` reads a modified server's reply,
  hostile text included. In a capture of Create Server the Modifiers tab dimmed Quad Hog outside
  Deathmatch; choosing Rocket Arena set `si_preset`, the arena, `si_powerups 0`
  and both percentages and dimmed Weapons Frenzy, and Standard put them back;
  the native retained-screens test passes its multiplayer pages with the tab's
  checks. Not exercised in play: the three
  percentages and `si_weaponRespawn` (contract only), Vulkan, a dedicated
  server, the browser against a live modified server, and real input.
  Remaining: `callvote modifier` and `callvote preset` (MP-12 owns the vote
  surface and builds on this item's validators); match-rules fields for the
  ruleset, modifiers and scales, so presets round-trip through
  `si_matchRules`; Last Man Standing on the Clan Arena state; a scoreboard
  marker for the hog; the Modifiers tab's caption size and its UI register
  record; Vulkan and dedicated-server runs, the percentages in play, and a
  person playing each modifier with real input.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#rulesets-the-map-database-presets-and-buying)):
  changing `si_ruleset` on a running map (a passed ruleset vote, `preset
  classic`) hung the server in a restart loop; it now loads the map again
  once, which was run. A preset whose game type the map cannot play moves to
  a map that can, or is refused when none is installed.
  Progress, 23 November: votes through MP-12's `callvote`: `modifier <name> 0|1`
  (or the modifier's name), `arena <weapon|none>` and `preset <name>`, checked by
  this layer's validators and restarting the match as the console commands do,
  with Vote page rows for the three modifiers, the arena and the built-in
  presets (MP-12 has the round's record).
- [ ] **MP-15 — P2, implementation: competitive HUD and client options.** CPMA's
  SuperHUD, Q4MAX's HUD scripts and Muff Mode's client commands set the
  expectation. openQ4 already has crosshair size, colour, custom art, animation
  and hit flash, the hit marker and damage numbers under `g_hitFeedback`,
  brightskins with outlines and rimlights, forced models, the lagometer, the
  speed and input displays, four HUD layouts and the stock awards. Add: chat
  tokens expanded on the sender (`#h`, `#a`, `#w`, `#l`, `#n`: health, armour,
  weapon and ammo, location, nearby teammates); hit sounds by damage bucket
  from a selectable set, with the armour variant kept; a weapon preference
  order for auto-switch and empty-weapon fallback; the ammo count beside the
  crosshair; the target's name and status under the crosshair for teammates; a
  team overlay with location names and the weapon carried (the Competitive
  layout shows health and armour only); a server item-timer policy with a
  third state that lets players see the timers; a frag line and match/local
  clocks; and a cosmetic-parity policy for what a server may restrict
  (brightskin intensity, forced models), enforced where the snapshot is
  written. Element placement goes through the retained HUD and its editor
  (UI-06), not a second scripting format. Gates: every element in the
  Remastered, Minimal, Competitive and Classic layouts with register rows under
  UI-11, captures on OpenGL and Vulkan at 4:3 and 16:9, localization, and a
  person judging hit sounds and tokens in play.
  *State, 15 November 2026:* the game side of every item above is in, with
  the timer list, crosshair ammunition and time of day drawn in all four
  layouts and team locations in the Competitive list
  ([player guide](../../user/multiplayer-client-options.md),
  [record](../release-completion.md#chat-tokens-hit-tones-a-weapon-order-item-timers-and-team-locations-mp-15-15-november-2026)).
  Cosmetic limits are applied by each client's game module on the server's
  instruction: a snapshot carries nothing cosmetic to withhold, so the
  item-timer list and team info are what is enforced where the message is
  written. The frag line and the match clock were already stock. Still open:
  the human judgement, menu rows, register rows and spec text, 4:3 captures,
  a team list outside Competitive, and editor placement under UI-06.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#client-options-chat-and-spectating)):
  item timers clear with the restart in place at a match's start and at each
  round; `say_team` tokens are not expanded when the line will go to
  everyone; a long `say` is cut instead of ending the client; a player cannot
  be named `server`; the team list gives an eliminated player their own team
  only. Contracts only; not run.
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): item timers build
  their list once a send.
  Announcer, 30 November ([voice breakdown](../voice-generation-breakdown.md#the-multiplayer-announcer)):
  a new openQ4 announcer, an original ElevenLabs-designed voice, records all
  213 lines (round and wave numbers as a word and a number clip): the stock set and every event Quake 4 left silent or
  mis-voiced. `g_announcer` (1, the default; 0 Quake 4's) is a choice on
  Player Setup's HUD tab. Wired: round numbers, match point and final round,
  round results with spectator lines, last one standing and one enemy left,
  timed overtime, team match results (a tie no longer tells the Strogg they
  won), forfeit, mercy rule, abort, timeouts, pauses and resumption, CTF
  calls for spectators, One Flag CTF's neutral flag, DeadZone control, Freeze
  Tag, Quad Hog, the CTF power-ups, adrenaline, FC armour regeneration, the
  last thirty and ten seconds, limits, telefrags, coin tosses, shuffles and
  the award voices. With Quake 4's announcer chosen every cue plays what it
  did before. Horde (MP-26) is voiced too: waves, final wave, wave kinds,
  bosses, wave cleared, lives and rallies, and Victory or Defeat for everyone
  at the end. Verified in a hidden Clan Arena match with each announcer and a
  hidden three-wave Horde run.
  Recorded, not wired yet: mode and award names (no intro or reel plays them),
  warmup, waiting for players, one capture left, vote for the next map,
  series results, Duel queue calls, a bye, a round's time running out,
  team regeneration and Red Rover's side switch. Open: a person listening to
  every line in play, and 4:3 captures of the new row.
- [ ] **MP-16 — P2, implementation: live spectating and casting.** Give live
  spectators what MVD playback already has: follow by name from a named list,
  auto-follow of the killer, the leader, a powerup carrier or a flag carrier
  with manual override, first- and third-person follow views and a chase camera
  (also offered as the death camera), and a free-camera speed setting; a
  casual broadcaster role (both teams' vitals and timers) without a managed
  profile; a typed live event stream (the match journal's events as they
  happen) for overlay tools; and a votable spectator chat policy
  (`g_spectatorChat`, mute spectators). Multi-POV live views, delayed
  broadcast and relay transport remain OPT-04 decisions. Gates: recipient
  filtering holds for every new camera (byte-level checks as in MP-01), a live
  smoke on OpenGL and Vulkan, the event stream consumed by a sample overlay in
  `tools/`, and the [competitive matches guide](../../user/competitive-matches.md)
  updated.
  Progress, 15 November: everything but the vote. *Follow:* `follow <name>`
  resolves a name to a slot on the client (the wire still carries slot and
  spawn id), `followlist` prints the list, and `follow auto <mode>` asks the
  server to move the camera. The server keeps one chooser per spectator
  (`mpDemoAutoTrack`, now shared with MVD playback and extended with leader,
  powerup and flag modes) and offers it only players `CanSpectatorFollow`
  allows that spectator that frame, so auto-follow reaches nobody a manual
  choice could not; a manual choice, attack or jump hands the camera back.
  *Views:* `g_spectatorFollowView` (first, third, chase), `g_chaseCameraRange`
  and `g_chaseCameraHeight`, and `g_deathCamera`, are presentation on the
  client: a following spectator's snapshot is built from the followed
  player's position whichever view draws it. `ui_spectatorSpeed` (25 to 300
  percent) travels in userinfo so the predicted free camera and the server's
  agree. *Caster:* with `g_casterAccess 1` outside a managed match a
  spectator takes the broadcaster's audience with `caster on`
  (`ServerRequestCasterRole`, the operator path's own target rule); it is
  withdrawn when the policy goes off, a managed match begins, the caster
  joins the game or the slot changes hands. It adds no disclosure rule: the
  grant is `MPMatchDisclosureBuildGrant`'s broadcaster branch, without item
  timing outside managed matches (casual spectators, casters included, get
  item timers from MP-15's `si_itemTimers`). The client shows the disclosed
  team-vital rows in the match
  panel. *Stream:* `g_matchEventStream 1` writes one JSON object a line to
  `match-events/live.ndjson` ([reference](../mp-live-event-stream.md)); the match
  journal is managed-only and has no kill, flag or score events, so the
  stream is built from scoreboard state on whichever end writes it, and
  `tools/overlay/match_overlay.py` consumes it. *Chat:* a spectator whose
  all-chat is kept from players (`g_spectatorChat 0`, live play) is told so,
  once a minute at most. Three defects found on the way are fixed: a casual
  spectator carried the side of their last `ui_team`, so in team modes they
  could follow only that team; a broadcaster who joined a casual game stayed
  an inactive broadcaster in the session and kept both sides' vitals while
  playing; and a follow request made between frames was dropped whenever
  the last prediction pass was a re-run (`idEntity::ClientSendRequestEvent`).
  Evidence: `mp_match_spectator_follow_contract.py` (production follow,
  auto-follow and caster request paths against the real disclosure policy),
  `mp_spectator_casting_contract.py` (grant and every withdrawal against the
  real session, eight failing controls), `mp_live_event_stream_contract.py`
  (schema, overlay replay, ten failing controls), `mvd_navigation_contract.py`
  (the new modes), and `mp_spectator_casting_smoke.py`: a host, three bots
  and a remote spectator in a live Team DM match, read from both ends, on
  OpenGL and Vulkan. Recipient filtering is checked on the wire there: the
  remote client's accepted match view holds no vitals before the grant, four
  after it and none after withdrawal, and every camera it holds is one the
  server reports as allowed. Remaining: the `spectatorchat` vote, which
  waits for MP-12's vote set (bit 22 is reserved for it); a caster HUD panel
  and a menu page for the named list under UI-11 (the vitals reuse the
  managed context panel's rows); the three new modes in MVD playback's
  `demo_autoTrack`; real-input play; other platforms.
  Progress, 17 November ([audit](../mp-audit-2026-11-17.md#client-options-chat-and-spectating)):
  an eliminated team member is no longer sent every opponent's position and
  vitals, and can follow their own team mates (they could follow nobody); a
  free camera with nobody to follow stays where it is instead of jumping to a
  spawn point; team chat reaches the whole team and spectator-only chat only
  those who chose to watch. Contracts only; the spectator smoke was not
  re-run. Open: the chase and death cameras' clip trace.
  Second round, 17 November ([second round](../mp-audit-2026-11-17.md#second-round)): the chase and death
  cameras clip their raised focus before pulling back, so a low ceiling no
  longer holds the camera inside it. Not yet looked at by eye.
  Progress, 23 November: the `spectatorchat` vote, on bit 22 as reserved, with a
  Spectator Chat row on the Vote page; `g_spectatorChat` is now in the server
  info so clients know its value (MP-12 has the round's record).
- [ ] **MP-17 — P1, decision and implementation: player identity, persistence
  and ranking.** `com_guid` is read-only and never written, so GUID bans do
  nothing and no feature can recognise a returning player; the archived plan
  rejected counterfeit identity from names or addresses. Decide and build an
  opt-in identity: a client-generated key pair whose public key signs a server
  challenge, no account and no network service, optionally bound to a Steam
  identity under STEAM-02; the server stores a hash and a player can reset the
  key. On it: reconnect restoration on every server (team, score, seat, Duel
  queue place and, in round modes, the round's inventory; Muff Mode restores by
  social id and offers `ghost <code>` as the fallback); working bans (MP-18); a
  local player profile with match history; a per-gametype skill rating (Muff
  Mode uses Elo with K 48 for a player's first 20 rated matches, then 32); an
  awards reel and a `stats` command with accuracy at the end of any match;
  casual-server match exports in the managed schema-v2 JSON plus a readable
  summary and a catalogue; and an opt-in local ranking table on the server.
  Nothing is uploaded. Gates: the key protocol reviewed against replay and
  slot-reuse (the MP-01 identity guards), rating fixtures against a known
  sequence, reconnect smokes across every mode, privacy notes in the
  [server security guide](../../user/server-security.md).
  Progress, 23 November: the decision and the first round. The user chose an
  identity that is on unless the player turns it off (Player Setup's Player
  Identity, `ui_identity`, which travels in userinfo), in place of this item's
  "opt-in": each player's game keeps a random seed in `identity.key` and
  derives a separate Ed25519 key for each server from it and the server's own
  id (`identity_server.txt`), so servers cannot link a player across them.
  Signing joins the updater's verifier in `src/idlib/Ed25519.*` (RFC 8032's
  vectors in `tools/tests/native/Ed25519SignTest.cpp`). The server sends a
  challenge (its id and a fresh nonce) only to a game whose userinfo offers an
  identity, so a 0.15.0 client never sees the message; the proof signs the
  domain, the server's id, the nonce, the slot and the connection's number,
  and one answer spends the challenge whatever it says. The fingerprint
  (sixteen hex digits) is in `status`. Bans by identity share `banlist.txt`
  (`ban identity <fingerprint> ...` lines, which an older build keeps
  untouched), `ban id:`/`unban id:` take them, and banning a connected player
  bans their range and their identity. A casual leaver's team and score are
  kept for `g_reconnectRestore` seconds (300) and given back by identity, or
  by the ghost code the server tells a player without one; Tourney keeps no
  places. `g_ranking 1` keeps `ranking.txt`: Elo by game type, team modes
  against the other team's average, free-for-all pairwise by score, K 48 for
  the first 20 rated matches then 32. Each player's game appends its matches
  to `profile/history.ndjson` (`history`). `mp_identity.py` runs both native
  tests and pins the wiring; `mp_identity_smoke.py` qualifies it on a pure
  dedicated server with three hidden clients. Open: the awards reel and
  `stats`, casual exports, Duel queue places and round inventories, Tourney
  ratings, an independent review of the protocol, Steam identity and other
  platforms.
- [ ] **MP-18 — P1, implementation: server administration and moderation.**
  openQ4 has rcon2, the Admin page's kick, ban and team switch, the PBKDF2
  referee, voice mute and `si_motd`; its bans are keyed to a GUID that is never
  sent, and there is no address ban, text mute, flood control, inactivity
  policy or admin log. Add: bans by identity (MP-17) and by address with prefix
  lengths for IPv4 and IPv6, with expiry and reasons, migrating `banlist.txt`;
  text-chat mute by slot and by vote; chat and command flood protection; the
  per-address connection cap left open by the netcode audit; a name policy
  (reserved names, length, control characters, a name already in use by a
  connected player); a kick/ban log and an NDJSON match log for casual
  servers; an admin role between referee and rcon for a listen host or a
  trusted admin (Muff Mode `admin <password>`), using the match pipeline's
  capabilities and never the file system; graceful shutdown (announce, finish
  the match, stop); and `status` output that shows identity and address.
  Gates: `network_security.py` pins the caps and policies, an asset-free
  contract per command, a dedicated smoke over ban, mute, flood and shutdown,
  and the [server security guide](../../user/server-security.md) updated.
  Progress, 22 November 2026: address and range bans with expiry and
  reasons, the `banlist.txt` migration, the text mute by slot (kept by
  address across a reconnect), the chat flood window, the per-address
  connection limit (off by default, as the audit's decision stood), the name
  policy, the kick/ban log and `status` with addresses are implemented;
  `network_security.py` pins the caps, `mp_moderation.py` is the asset-free
  contract for each command, `mp_moderation_smoke.py` covers ban, mute, flood
  and the limit on a pure dedicated server (Windows, loopback), and the
  guide is updated ([record](../mp-moderation.md)). The same day: the mute vote
  (the kick vote's target plus one flag, so the packed vote's layout is
  unchanged), graceful shutdown (`serverShutdown`: announce, finish the
  match or wait out a time, say goodbye, stop) with its smoke, and the
  engine's own `kick` in the log through `net_serverLastDrop`, without a new
  game-interface slot. Then the NDJSON match log (`g_matchLog`: the live
  event stream's typed events appended on a server, one format for both)
  and `banlist.txt` written through a staged file and one atomic replace.
  Then the admin role, on the user's decision of what an admin may do: a
  second password (`net_serverAdminPassword`) through the referee's challenge and
  response, answered by its own authentication service; the grant belongs to
  the connection and lasts one map; a logged-in admin's `gameKick`, `mute`,
  `unmute` and `ban` travel as one typed request for a connected player, the
  ban cut to `g_adminMaxBanMinutes`; lifting bans, addresses, ranges and
  shutdown stay with the console and rcon; an admin who is watching is a
  referee as well. `mp_moderation_smoke.py` covers it with a second loopback
  address (104 checks). The admin passwords and the referee's
  `g_refPassword` are private cvars declared in the engine, so none of them
  reaches the console history or the log whichever game module is loaded.
  An audit the same day (two independent reviews and a pass of the author's;
  [record](../mp-moderation.md#audit-22-november-2026)) fixed what it found:
  the commands read their line as typed, because the console's lexer could
  ban a different IPv6 range than the one typed; a ban list the server
  cannot read is never written over; IPv6 players are banned, muted and
  counted by their `/64`; names are read with the engine's own escape rules;
  a mute holds the name; `serverShutdown match` covers every map load; an
  admin's login lasts for the connection, and the host can list, revoke and
  turn off admin logins. `mp_moderation_smoke.py` passes 133 checks.
  Still open: identity bans and identity in `status` (MP-17), command flood
  beyond the engine's existing reliable-message budget, the menu rows for a
  ban's reason and for the mute vote, a menu for admins, and other platforms
  (IPv6 included).
  Progress, 23 November: the Admin page's Ban has a **Ban Length** (10 minutes,
  an hour, a day, a week or permanent, the default) and a **Ban Reason** (none
  or one of five, recorded in the ban list and the admin log in plain words),
  and its ban list a details column with each ban's reason and time left. A
  remote rcon admin's Ban carries them to a server that advertises
  `si_uiTargetProtocol` 3 (`serverAdminTarget ban <slot> <identity> <seconds>
  <reason>`); an older server gets the old form. The Vote page's **Mute Instead
  of Kicking** is the mute vote's row (MP-12). Still open: a menu for admins who
  log in with `admin`, identity bans (MP-17) and other platforms.
  Progress, 23 November (MP-17): bans by identity and an identity in `status`.
- [ ] **MP-19 — P1, decision and implementation: server discovery.** `net_master0`
  defaults to id's `q4master.idsoftware.com:27650`; the name resolves today,
  but no openQ4 evidence shows it listing openQ4 servers and the project does
  not control it. Decide and provide a discovery path the project controls: an
  openQ4 master (heartbeat and query protocol documented, IPv4 and IPv6,
  several masters, operator-run instances) with an HTTPS server-list fallback
  the browser can read; the browser adds recent servers, region/ping sorting
  and persistence; friends and recent-player lists stay local. Steam lobbies
  remain STEAM/OPT-09. Gates: a fresh install on Windows, Linux and macOS lists
  a test server from the Internet source; a master outage falls back and says
  so; `server-setup.md` and `multiplayer-networking.md` updated.
  Progress, 23 November: the decision and the program. The user chose to
  keep `net_master0` at id's master and ship `net_serverListUrl` empty until
  the project's hosts are chosen. `tools/master/openq4_master.py` is a
  standard-library master: a heartbeat is answered by `getInfo` with a
  random challenge and listed only when the `infoResponse` echoes it;
  `getServers` gets six-byte IPv4 records and `getServersExt` dpmaster-style
  IPv4 and IPv6 records, each filtered by protocol and game; per-address
  rate limits; `--json` writes the list a web server publishes. The browser
  reads such a list over HTTPS on a worker thread at each Internet refresh
  (`src/framework/async/ServerListFallback.*`, the reader in
  `ServerListParse.h`) and merges it with the master's. `master_protocol.py`
  plays both sides of the protocol against the program and
  `mp_server_discovery.py` runs the reader's native test and pins the wiring.
  `NETScan` runs the browser's Internet search from the console, and
  `mp_master_smoke.py` qualifies the whole path on loopback on Windows: the
  program, a staged dedicated server's heartbeat and challenge answer, the
  JSON list, and a hidden client's `NETScan` listing the server once with its
  name and ping. Open: the hosts and their deployment, the HTTPS list against
  a real certificate, recent servers and region/ping sorting in the browser,
  the master's outage notice in the browser, and a fresh install on each
  platform finding a server from the Internet source.
- [ ] **MP-20 — P1, qualification and implementation: movement parity and a
  ProMode-style option.** Qualify openQ4's player movement against retail 1.4.2
  on the stock multiplayer maps (strafe jumps, crouch slides, ramp and jump-pad
  flights, stairs and the known trick jumps), frame-exact at `si_fps 30` and
  bounded at 60 and 90 with HF-01's clocks, through `in_movementProbe` scripts
  and the retail binary on the same inputs
  (the [retail baseline ledger](../retail-baseline-ledger.md) records the retail runs). Then an optional
  movement ruleset in the MP-14 layer: air control, double jumps everywhere,
  ramp-jump boost, faster weapon switches and an armour-system choice (CPMA's
  CPM lineage), as `pm_` server cvars the bots read (MP-09). Gates: a recorded
  parity table per map and tick rate with any divergence named and fixed or
  accepted; the option's physics predicted on a remote client without
  corrections; a person plays both rulesets with real input.
- [ ] **MP-21 — P1, decision and implementation: one demo container and a
  compatibility registry.** Two streams, two containers today: MVD 1.3 writes
  CRC-checked records with no compression and its own index and keyframe
  directory; render demos v14 write the `OQ4B` block container (long-range
  matches and DEFLATE, a CRC per block, a timeline from headers alone, 64-bit
  files; [design](../multiview-demos.md#block-container-keyframes-and-large-files-v14-14-november-2026)).
  Standardize on the block container for every stream (MVD, render and
  MP-22's client network demo) with one header, trailer, timeline and keyframe
  directory; one `demoConvert` that turns any readable historical file into the
  current container without changing its playback, replacing `compressDemo`;
  and one format registry document listing every version a release has
  written with its reader status. Backward compatibility: every version a
  shipped release wrote keeps its reader and golden fixtures (complete,
  interrupted, truncated, corrupt, unknown optional, unknown required, older
  and newer minor), forward compatibility by optional records, and the
  [update policy](../multiview-demos.md#update-policy) as written; MVD 1.0 to 1.3
  stay readable. Cross-platform byte-identical reads of every fixture on
  Windows, Linux, macOS and ARM64 in CI. MP-05 stays closed at its selected
  scope. Gates: the registry, the fixtures in `tools/tests`, the converter
  round-tripping each fixture, and a play-through of a converted file of each
  kind on OpenGL and Vulkan.
- [ ] **MP-22 — P1, implementation: the player's demo workflow.** A player who
  is not hosting cannot record a match today; only the server writes an MVD,
  and a render demo keeps the local view at ten times the size. Add
  client-side recording on any server: a network demo (received snapshots and
  the player's own commands) in the MP-21 container, started by `record`, by
  autoaction (`ui_autoAction demo ss stats`, driven by the countdown-to-live
  edge, stopped at the result) or by a server's `si_autoAction`, named by
  `MPBuildMatchBasename`; playback from the recorded point of view with the
  same deck as MVD and follow of what the recording carried. Complete the
  deck: a named player list, reverse scrubbing from keyframes, frame-accurate
  stepping, `timeDemo` for MVD and network demos (benchmark and determinism
  checks the FPS items can use), video and image export (a PNG sequence with
  WAV, optional pipe to an external encoder) in place of the unfinished AVI
  path, generated thumbnails and library metadata (players, map, mode, result,
  markers; searchable), and a content-mismatch message that names the pak.
  Retail `.demo` and `.netdemo` files stay Legacy unless a reader is decided
  here. Gates: a client records on a cheats-off dedicated server and plays it
  back on OpenGL and Vulkan, the deck features each have a fixture, export
  verified frame-exact against captures, and the
  [demos guide](../../user/multiview-demos.md) updated.
  Progress, 23 November: client-side recording. `record` (and `recordNetDemo`,
  `recordMVD`) on a server the player joined writes a client-view MVD: the
  header requires a new feature bit, the start state is the game module's
  client network info behind the engine's last snapshot, frame and commands in
  flight, and the stream holds every snapshot message, applied snapshot, game
  reliable and user-info change the client gave its game, with the player's
  own commands, on a monotonic real-time clock. Playback runs the game as the
  recorder's client and repeats its prediction with those commands; the start
  state is validated end to end first, follow and free camera are refused,
  seeking replays from the start, and the library and deck offer the controls
  that apply ([format](../multiview-demos.md#client-view-recordings-mp-22-23-november-2026)).
  `mp_client_demo.py` pins the wiring and `mp_client_demo_smoke.py` records on
  a cheats-off pure dedicated server with bots and plays the file back.
  Progress, 23 November (second round): autoaction (`ui_autoAction`,
  `si_autoAction`: demo, ss, stats, named by `MPBuildMatchBasename`), keyframes
  and `mvdRecover` for client recordings, `timeDemo` for any MVD (one tic a
  frame, uncapped, `MVD_TIMEDEMO` report), and a content refusal that names
  the pack that differs from the recording's. The retail-demo decision (user,
  23 November): build readers for both retail `.demo` and `.netdemo`.
  `mp_autoaction.py` runs the basename's native test and pins the wiring;
  `mp_autoaction_smoke.py` qualifies both sides on a cheats-off dedicated
  server; `mp_client_demo_smoke.py` adds a keyframe seek, a timedemo, a
  recovery and a refusal.
  Progress, 23 November (third round): the deck's player list (**Players**,
  `demoPlayers`), frame steps back through keyframes (**Step back**,
  `demoStep -1`) with exact tics both ways, `demoExport` as a PNG sequence,
  markers in client recordings, a summary of names in every recording, the
  library's player and recorder details with `demoFind`, and generated
  thumbnails; both smokes check each.
  Progress, 23 November (fourth round): `demoExport` writes the sound track,
  `exports/<demo>/<demo>.wav`, from an `ALC_SOFT_loopback` mixer the sound
  system restarts onto for the export at the playback device's rate and
  layout. Each picture mixes exactly its step on a sound clock that follows the
  export, the steps add up to `pictures * 1000 / fps`, and the playback device
  opens again at the end ([sound in exports](../multiview-demos.md#client-view-recordings-mp-22-23-november-2026)).
  `SoundCaptureTest` covers the arithmetic and the WAV header;
  `mp_client_demo_smoke.py` checks the file's format, length and level and
  the device's return. No optional pipe to an external encoder: the
  [demos guide](../../user/multiview-demos.md#export-a-demo-as-pictures) gives
  the `ffmpeg` line instead.
  Progress, 23 November (fifth round): video capture
  ([guide](../../user/video-capture.md)). `recordVideo`/`stopVideo`/`toggleVideo`
  record the presented frame (HUD, menus, console) with the game's sound, and
  `aviGame`/`aviDemo` now produce video instead of the commented-out TGA
  path. The renderer reads every presented frame back through a four-buffer
  asynchronous ring beside the save preview (render API 37: GL pixel-pack
  buffers, Vulkan host buffers retired with their frame slot), so no frame
  waits for its read. Sound comes from the same loopback mixer the export
  uses, rendered from the main thread each frame and also played to the
  speakers through SDL3. Offline recordings run whole tics per video frame
  (the game slows instead of the video stuttering, and `com_videoFixedStep`
  pins the presentation fraction to the tic's pose); online they follow the
  clock and repeat late frames. Encoders: Media Foundation H.264/HEVC + AAC MP4
  on Windows (loaded at run time for N editions), FFmpeg through SDL3's process
  API for MKV/WebM/MOV/GIF and other codecs, with GPU encoders used only after
  a test encode passes, and a built-in OpenDML Motion JPEG AVI writer that
  needs nothing. Windows checks, decoded with FFmpeg 7.1: MF MP4 on OpenGL and
  Vulkan (stock `airdefense1` cinematic, `storage1` gameplay), FFmpeg MKV with
  NVENC in real time (300 of 301 frames distinct), libvpx WebM + Opus, GIF,
  built-in AVI (300 distinct frames, PCM, no decode errors) and `aviGame`
  (30 fps, 200 distinct frames), each with audible sound. Open: a multiplayer recording, `aviDemo` of a render demo,
  Linux and macOS (FFmpeg or AVI there), long recordings past the AVI segment
  limit, a settings-menu page, and `demoExport` straight to video.
  Progress, 23 November (retail render demos): retail Quake 4 1.4.2 render
  `.demo` files play from the library (listed as **Retail Quake 4 render
  demo** with their level) and with `playDemo` and `timeDemo`, with pause,
  speed, step both ways and replay-based seek
  ([format and reader](../multiview-demos.md#retail-quake-4-render-demos-mp-22-23-november-2026)).
  The layout was read from the retail executable's writers: byte tokens, GUI
  window trees and live effect state inside entity and effect records, bounds
  written maximum first. Every count, index and length is bounded; a damaged
  file stops with a warning. A step back now lands on the previous frame of any
  render demo on a frame timeline. `retail_render_demo_contract.py` builds,
  cuts and corrupts a retail-layout stream; `retail_render_demo_smoke.py`
  records a fixture with retail Quake 4 (console scripts only), plays it in all
  four compression schemes on OpenGL and Vulkan, matches openQ4's frames with
  retail's own `aviDemo` captures (nine cameras, mean luma difference 2-4 of
  255 against 11-16 to every other camera), and plays sixteen cut or corrupted
  copies without a crash or fatal error.
  Progress, 23 November (retail network demos): the reader. Quake 4
  1.4.2 writes `.ndmo85` (version 12, protocol 2.85; the layout was read from
  the 1.4.2 executable) and ships two, a client and a server recording, which
  serve as fixtures without running the retail game. Every outer length is
  checked before anything reads it; the 1.4.2 channel (fragments, zero-run
  coding, reliable queue) turns the packets into events, written in memory as
  client-view or server-view MVD records marked protocol 2.85, and the MVD
  player plays them with its deck (seek by replay, follow and free camera for
  a server recording), the library and `playNetDemo`/`playNetTimeDemo`/
  `timeDemo`. The game module reads 2.85 in the 1.4.2 layouts (the 2.41 layout
  plus gates on what openQ4 added), retail's delta-base reads, and the
  recording's decl numbering, rebuilt from Quake 4's own paks in parse order
  and identical to what the retail dedicated server lists for entity
  definitions, effects, sounds, materials and skins
  ([format](../multiview-demos.md#retail-quake-4-142-network-demos-mp-22-23-november-2026)).
  `retail_netdemo_contract.py` reads both demos with an independent reader and
  pins the source; `mp_retail_netdemo_smoke.py` plays both to their ends,
  times one, refuses every damaged copy without a fatal error and compares the
  numbering with `Quake4Ded.exe`. Demos from releases before 1.4.2
  (`.netdemo`, other layouts and protocols) and recordings at another
  `si_fps` are refused with the reason.
  Open: `.netdemo` files from before 1.4.2 and recordings at another `si_fps`,
  network demos on Vulkan, Linux and macOS runs, export verified frame-exact
  against captures, and a person watching a recording and listening to an
  export.
  Progress, 7 December (filming): camera rigs ([guide](../../user/camera-rig.md),
  `camRigPlay`/`camRigStop`/`camRigHere`/`camRigScene`) script the view of a
  multi-view demo or single-player session: orbits, pov pull-outs, tracking,
  depth of field, easing, cuts and wall-aware orbits. `recordVideo` of MVD
  playback is now frame-exact under fixed timing, back-to-back recordings
  queue, and MVD playback allows cheat-protected camera settings. Evidence:
  11 rig shots of a Horde MVD filmed headless at 60 fps with frame counts
  matching rig lengths. Open: rigs exercised in single player, and a recorded
  sound track under a rig.
- [ ] **MP-23 — P2, measured optimization: demo storage efficiency.** MVD is
  written uncompressed; the render container reaches 4.78:1 on its stream and
  the v12 joint predictor cut 24.5%. Budgets first: MVD bytes a minute for a
  12-player CTF match and a Duel, render demo MB/s at 60 frames a second on a
  busy and a quiet level, with a `demoStats` command and hierarchical
  per-entity-class / per-field snapshot delta logging reporting the split by
  record category and field (also reusable for live `MP-26` wire-budget
  audits). Then MVD through the block codec; field encodings in the
  snapshot (varint and zigzag deltas against the baseline as v12 does for
  joints, packed PVS words); keyframe cost held under 2% of the file; render
  demo 2D, sound and effect encodings (28%, 21% and 13% of the uncompressed
  stream); window and anchor tuning; ratios compared with xz as the ceiling;
  and the recording thread's CPU per block held so that recording adds no
  measurable frame time (HF-02's budget). Targets: MVD at least 3:1 against
  today's 1.3 bytes, render demos at most 0.5 MB/s on the busy level at 60
  frames a second, both byte-exact against uncompressed playback. Gates: the
  measurements recorded in [multiview demos](../multiview-demos.md), the native
  codec test extended to each encoding, and `compressDemo`/`demoConvert`
  reproducing the ratios on the fixtures.
  Noted 17 November: MVD snapshots are paced in milliseconds against the
  16 ms game clock, which gives 15 a second where the default asks for 20.
  Matching the request makes recordings about a third larger, so it is a
  decision for this item ([audit](../mp-audit-2026-11-17.md#engine-network-layer)).
  Decided 17 November: record the 20 a second asked for. Snapshots are paced
  on the frames' real times; recordings grow by about a third
  ([second round](../mp-audit-2026-11-17.md#second-round)).
- [ ] **MP-24 — P1, qualification: demo robustness and platform breadth.** The
  render container has native coverage of 416 header flips, 2,264 truncations
  and hostile payloads; MVD has 2,032 cut points through `mvdRecover` and a
  CRC per record. Close the gaps with one fuzz and mutation harness for every
  reader (both containers, every record type, hostile lengths, duplicate and
  out-of-order records, directories that lie about offsets) under time and
  memory bounds: playback never crashes or fatals, always reports the offset,
  and keeps a hostile-file corpus under `tools/tests`. Give MVD what render
  demos have: worker-thread writing with at most half a second lost to a
  crash, 64-bit files past 2 GiB (revisit the 1,024 MB default), and a real
  hours-long recording of each kind. Qualify recording and playback on a
  cheats-off dedicated server, under CPU load with no frame-time hitch
  (measured), on Vulkan, Linux, macOS and ARM64 for both kinds, the same file
  played on two platforms giving identical state checksums (the float-text and
  FP-flag traps), and a person listening to a recorded demo once. Gates: the
  harness in CI, the recordings and checksums recorded in
  [multiview demos](../multiview-demos.md), and the platform rows in the
  [capability matrix](../engine-capability-matrix.md).
- [ ] **MP-25 — P2, implementation: multiplayer splitscreen for up to four
  local players.** Multiplayer only; the single-player game, the Awakening
  campaign and SP Arena gain no local players. Deliver a splitscreen that
  plays as well as a single view, on a listen server, against bots, and
  joining a remote or dedicated server.

  **Where the source stands (survey, 21 November 2026).** Each point names
  the single-view assumption a stage below removes.
  - **Server:** `idAsyncServer` already runs clients that have no network
    connection. Bots enter through `InitLocalClient( clientNum, true )` on an
    `NA_BOT` channel and take commands from `ServerSetBotUserCommand`; the one
    human local client (`localClientNum`) takes
    `usercmdGen->GetDirectUsercmd()` in `LocalClientInput`. A second human on
    a listen server is that bot path fed by a seat's own command source, so
    it needs no protocol change.
  - **Game module:** `idGame::Draw( clientNum )` and
    `idMultiplayerGame::Draw( clientNum )` already draw for a named client,
    but the multiplayer code (then `src/mpgame/`, merged into `src/game/` on
    24 November) asks who is local on nearly 580 lines through
    `GetLocalPlayer()` and on 156 through `localClientNum` (62 in
    `MultiplayerGame.cpp`, 28 in `Player.cpp`). Those lines cover HUD
    updates, private sounds, the view weapon, hit feedback, item timers, team
    info and prediction.
  - **Remote client:** `idAsyncClient` holds one `clientNum`, one channel and
    one prediction (`ClientPrediction( clientNum, ... )`). Each snapshot
    carries one player's private state, built from that player's PVS.
  - **Input:** one `idUsercmdGen`, one key-binding table and global
    `in_*`/`m_*`/`joy_*` settings. The SDL3 backend keeps one open gamepad,
    and PAD-01 opens every pad.
  - **Renderer:** `renderView_t` already carries an `x, y, width, height`
    viewport. Temporal history already has slots (`temporalHistorySlot`: 0,
    or 1 for a VR right eye, VR-05). The post chain runs whole-target passes
    (`RB_BeginFullscreenPostProcessPass`). Resolution scale, dynamic
    resolution, auto-exposure and HF-03's late look each keep one view's
    state.
  - **Sound and menus:** the game places one listener per frame, and its
    `listenerId` (entity number + 1) also gates `SCHANNEL_PRIVATE` sounds.
    The session holds one active GUI (`guiActive`).

  **Decisions, settled and recorded before stage 2 starts:**
  - **D1, remote transport.** Recommended: one connection carries every
    seat. The server sends one snapshot built from the union of the seats'
    PVS, with a private block per seat, and each client packet carries every
    seat's commands. This is a protocol bump with an MP-21 registry entry.
    The alternative is one connection per seat. It needs no protocol change,
    but the client would hold several snapshot streams of one world at
    different frames. Price four seats against MP-08's packet budget either
    way.
  - **D2, seat identity.** Each seat is a full server client slot with its
    own client number, user info, name, model, team and score. Seats count
    against the server's player limit, and per-address limits count them
    correctly. A server option refuses or caps guests. A guest's identity and
    stats follow MP-17.
  - **D3, interface.** Recommended: splitscreen runs on the retained
    interface only, and the stock interface refuses it with a localized
    notice. The alternative is a scaled stock HUD per viewport, accepted only
    if a measured capture shows it readable.
  - **D4, audio.** Recommended: for each emitter, the nearest seat's listener
    sets spatialization and gain, so shared world sounds never double. The
    alternative is summed listeners with gain limits.
  - **D5, keyboard and mouse.** Keyboard and mouse together form one seat.
    Steam Deck's built-in controls are one seat.
  - **D6, automated seats.** Automated runs drive extra seats with bots and
    cheat-gated, seat-addressed in-engine probes in the manner of
    `in_movementProbe`. They never synthesize device input.

  **Stages.** Each stage closes on its own exit evidence. Stages 1 to 5
  deliver listen-server splitscreen without a protocol change; stage 6 adds
  remote servers.
  1. **Seats and input.** A seat table maps each seat to its device, profile
     and client number. It uses PAD-01's every-pad layer (SDL3 instance ids),
     with a press-a-button-to-join lobby that binds a device to a seat.
     Hot-plug and reconnect keep the seat. Each seat has its own command
     source (one `idUsercmdGen` state per seat). Bindings, sensitivity,
     inversion, aim assist and rumble become per-seat profile namespaces over
     the global settings. Guest profiles are saved with the host's, and
     PAD-08's player LEDs show the seat. Exit: an asset-free contract for
     assignment, hot-plug, reconnect and profile namespaces, and two virtual
     pads in PAD-01's harness bound to two seats.
  2. **Listen-server seats.** Extra seats join as local clients through the
     bot path, and `LocalClientInput` fills each seat's command. Classify
     every `GetLocalPlayer()` and `localClientNum` use in the multiplayer code as
     per seat (view, HUD, private sounds, view weapon, hit feedback), any
     local seat, or host only. Route the per-seat uses through a current-seat
     context that `Draw` and the HUD set. Scoreboards, votes, chat and team
     balance treat each seat as a player. Exit: a game-module contract over
     the classified call sites, and two to four seats playing against bots
     on a listen server. A debug seat switch shows each seat full screen in
     turn.
  3. **Split views.** Layouts are viewport rectangles, each with its own safe
     area: full, two-way (horizontal or vertical, chosen by aspect and
     resolution), three-way and a four-way grid. Field of view is corrected
     for each viewport's aspect. Each seat has one render view with its own
     subviews (mirrors, remote cameras), view weapon, view effects, and
     damage and death views. Post passes stay inside the seat's rectangle on
     OpenGL and Vulkan. Temporal history, motion vectors, auto-exposure and
     dynamic resolution are kept per seat, by widening the history slot to
     seat times eye. Late look runs per seat or is off in splitscreen.
     Culling, shadow and light caches are shared across seats where it is
     safe. Exit: a native test of per-viewport views and confined post
     passes, captures of each layout at 16:9, 21:9 and 4:3 on both backends,
     and each seat's image matching its full-screen capture within a stated
     tolerance.
  4. **HUD, menus and text.** The retained HUD is laid out per viewport at a
     readable minimum scale: crosshair, ammunition, chat, centerprints, kill
     feed, hit markers, item timers, and the follow and spectator panels. A
     pause or settings menu belongs to the seat that opened it, while the
     other seats keep playing. Each seat enters chat through PAD-05's
     on-screen keyboard. The scoreboard and intermission are shared, and
     notices go to their seat. Every new label is localized, and D3's
     interface policy applies. Exit: UI register rows, captures for each
     layout, and passing retained-document validators.
  5. **Audio.** D4's multi-listener model (`listeners[N]` in `idSoundWorld` for
     per-seat spatialization and attenuation) with per-seat private channels for
     the announcer, hit tones and pickups. Voice chat is routed per seat. Exit:
     a native test of listener choice and gain, and a listening check in the
     human checklist entry.
  6. **Remote and dedicated servers.** D1's transport with per-seat
     prediction, rewind (MP-07) and private snapshot state, plus D2's guest
     caps and identity. Exit: clients with two to four seats join a dedicated
     server under MP-08's simulated impairment, with bandwidth recorded
     against the budget. Single-seat clients and older demos are unaffected.
  7. **Spectating and demos.** A seat can spectate or follow while the others
     play. MVD and MP-22 client demos record each seat and play back one
     viewport or the whole layout, with MP-24 fixtures for any new record.
  8. **Cost and qualification.** Record per-layout frame-time budgets against
     FPS-01 on the reference machine. Choose per-layout resolution scale and
     effect presets so four seats hold the refresh class FPS-02 sets for the
     active tier, measured, not assumed. Run on Windows, Linux and Steam
     Deck. People play each layout with real controllers through a
     [human qualification checklist](../mp-human-qualification.md) entry.
     Publish a splitscreen player guide in `docs/user/` and release notes.
  Close MP-25 when every stage exit holds on one build. That build must pass
  two-, three- and four-seat smokes against bots on a listen server and
  joining a dedicated server, on OpenGL and Vulkan.
- [ ] **MP-26 — P2, implementation: Horde, a co-operative wave mode against
  Quake 4's Strogg.** Reference: Muff Mode's Horde for the Quake II Rerelease
  (MMREX, `DarkMatter-Productions/MuffMode`: `mm_horde*`, the
  configuration reference's Horde sections, the level design guide's spawn
  anchors and `horde-nav-format-design.md`), adapted to Quake 4 rather than
  copied. Today the game module's multiplayer mode has Quake 4's AI, AAS and
  monster classes (`src/game/ai/`, registered in `Class.cpp`), but `idAI` and
  `idActor` write no snapshot state, so a client never sees a monster, and no
  multiplayer mode spawns one. Deliver Horde as a new multiplayer mode in
  `game_mp`, not a single-player co-op path:
  - **Monsters on the wire:** decide and implement how a monster reaches a
    client (snapshot state for position, animation, health, attachments,
    effects and death; ragdolls and gibs as client-side presentation; monster
    projectiles through the existing projectile path), within MP-08's packet
    budget and a protocol bump that keeps older demos playable. Derive the
    live-monster cap from a measured snapshot cost instead of a guess (Muff
    Mode caps its alive count to keep client buffers from overflowing); evaluate
    optional second-stage LZW compression over zero-RLE wire payloads only if
    measured burst bandwidth at the cap requires extra headroom, and leverage
    `CORE-15`/`CORE-16` (SIMD `BlendJoints`, jobified pose/BSE emission and
    deferred AI visibility caching) to keep the 32-monster alive cap inside
    frame-time budgets. Monsters need lag compensation for hit-scan (MP-07's
    rewind) and stay out of client prediction.
  - **Wave director:** a point budget per wave that grows, then tapers past a
    content peak; scaling by fighter count and map size; spawn pacing with
    bursts and rests; an alive cap; unlock waves for each Strogg type with
    featured first spawns; roster variety that widens over the run;
    champions (health, damage and speed multipliers with a visible marker);
    themed waves; scheduled boss waves from named profiles (Quake 4's large
    Strogg: Gladiator, Heavy Hover Tank, Harvester, Network Guardian and the
    like, chosen for what fits a multiplayer arena); optional wildcard waves
    that reuse MP-14's modifier layer where they overlap; finite runs set by
    the round limit and an endless run.
  - **Where monsters come from:** typed spawn anchors (`info_horde_spawn`,
    flying and boss variants) with wave range, weight, cooldown and an
    optional class key, a minimum distance from fighters, and fallbacks to
    player spawns; a decision, made here with a measured check, on whether
    single-player maps can host Horde (their monster placements reused as
    anchors, as Muff Mode does) or Horde stays on multiplayer maps and
    community maps. Every map the mode lists has the AAS sizes its roster
    needs; a map without them is refused or limited to the types it can
    path, never run with monsters stuck in place.
  - **AI for a crowd of players:** target choice spread across fighters
    (load, threat, finishability and reachability), periodic retargeting,
    pursuit that does not give up when sight is lost, stall recovery that
    retargets and then relocates a stranded monster, medics and other
    support roles kept, and per-frame budgets for path and reachability
    queries.
  - **Players, lives and rewards:** lives per wave, eliminated players
    spectating until a rally (kills earn a team mate back with brief
    protection) or the next wave; defeat when every fighter is down or the
    server empties; drops from kills with richer drops from champions and
    bosses; kill-streak momentum and a flawless-wave bonus; slower non-weapon
    item respawns; powerup timers paused between waves; bots (MP-09) as
    fighters that target monsters and survive waves.
  - **Presentation and hosting:** a wave and remaining-monster readout and
    end-of-wave notices in the retained HUD and the stock HUD, a marker on
    the last few monsters, a Horde scoreboard and intermission, the mode in
    Create Server with its options, localized strings for every new label,
    and announcer lines. Horde is unranked (no MP-17 rating, no awards reel)
    and gets its own MP-13 map-database entries and an MP-14 preset; the
    managed competitive pipeline does not offer it.
  - **Demos:** MVD and MP-22 client demos record and play back waves,
    monsters and bosses, with MP-24 fixtures for the new records.
  Gates: an asset-free contract for the director (budgets, unlocks, scaling,
  boss schedule, endless taper) with fixed seeds; a native test of monster
  snapshot encoding and the alive cap against MP-08's budget; a dedicated
  smoke where bots clear a finite run and lose an endless one on two stock
  maps, with a remote client seeing every monster, on OpenGL and Vulkan; a
  measured frame-time and bandwidth record at the alive cap; MVD playback of
  a boss wave; Windows and Linux runs; people playing a run together with
  real input through a [human qualification checklist](../mp-human-qualification.md)
  entry; and a Horde section in a player guide and the server setup guide.
