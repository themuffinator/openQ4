# Retail Quake 4 compatibility and campaigns

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: [retail decl audit](../retail-q4-decl-parity-audit.md),
[BSE retail audit](../archive/2026-10-18/quake4-bse-research-and-implementation-plan.md#retail-parity-audit-2026-10-02),
[Awakening history](../archive/2026-10-18/plans/q4x-awakening.md), [save reliability](../savegame-reliability.md),
[save compatibility policy](../savegame-compatibility-policy.md),
[retail asset baseline](../stock-asset-baseline.md).

## Q4 completion checkpoints

**Estimate: 75%; 1/9 tasks closed.** Campaign entry/transition and targeted-state
probes are useful but do not establish full playthroughs. Portable v5 saves now
exist; their optional scope and platform gates remain separate from restoring
historical saves and recovering safely from damage.

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| Q4-01 — Closed | Retail gap ledger, 165-path overlay audit and original-content SP/MP/render controls recorded. | Keep new reports classified; broader progression/effect/network acceptance belongs to its owning tasks. |
| Q4-02 — Partial | All 31 stock stage transitions with start-of-map save/load pass GL/Vulkan; fresh Turbo hangar lift progression passes with failing old-behavior control; 0.16.0 C2 sweep and chain warnings classified (23 kinds, none a defect); tram1b/mcc_1 AAS refusals proven retail content and pinned. | Ordered gameplay between triggers: AI, set pieces, bosses, vehicles, cinematics/terminals and checkpoints on supported paths; classify warnings raised during play. Already-stuck lift saves remain limited. |
| Q4-03 — Partial | Retail normal/tangent and initial-light questions settled; telemetry repaired; stock spark stop/restart/delete/save lifecycle passes both APIs. | Per-effect visual/audio parity, collision/child effects/trails, subviews, high refresh and full save/demo lifecycle. |
| Q4-04 — Partial | Thirteen-map integration; targeted freeze, speeder, boss, corpse-pin, isolation and occupied turret/walker save checks; bounded M01/M02 repairs recorded. | All thirteen ordered playthroughs; complete boss kills, walker repair/unlock/demolition, squad/extraction routes, sustained turret effects and actual Awakening-to-Arena switch. |
| Q4-05 — Partial | Recovery UI and object/handle/reference/animation/AF/event cleanup hardened; corruption/reload and historical-save regressions pass scoped tests. | Broader owning graphs and interruption boundaries across target platforms; maintain valid saves and explicit refusal without inventing header-only recovery. |
| Q4-06 — Partial; optional P3 | Raw inventory and field codecs restored; v5 portable stamp/encoding implemented; Windows/Linux bidirectional stock/Awakening cross-loads pass. | Confirm outstanding CI/Apple codec runs; macOS and another ARM64 runtime cross-load/resave directions; publish player migration guidance with accepted scope. |
| Q4-07 — Partial | Original-writer Windows corpus substantially qualified; v2 stamp reporting repaired; exact HiDef fixture investigated; every campaign map's 0.15.0 saves load (26 November). | Resolve #123 against the reporter's actual GUI/content; other ABIs; recover/reproduce absent stage-two artifacts before claiming independently reviewable acceptance. |
| Q4-08 — Partial | Durable commit/recovery implemented; 56 process-interruption points, locked-file failure and NTFS/ext4/WSL 9p checks recorded. | APFS result, removable/network filesystems and actual power-cut behavior; retain measured CRC/sync costs and last-valid-save preservation. |
| Q4-09 — Partial | Render demo v11: one recording spans levels, save loads, death reloads and restarts as self-contained segments; gameplay-only frames; level loads, continuous timeline and level markers in playback; campaign-aware library and gate; whole retained HUD and in-world screens recorded. Render demo v12 predicts animated-entity joints exactly, a quarter smaller. Render demo v13 records every frame at the played frame rate instead of 30 Hz. Render demo v14 carries the stream in checked, packed blocks with keyframes: 40% of v13's size, files past 2 GiB, seeks in about a second, and playback of what is intact of a cut or damaged file. Windows checks pass with stock and Awakening content: GL recording, GL and Vulkan playback. | Vulkan recording, Linux and macOS, a session that is really hours long, a multiplayer recording in the block container, a listening pass, a smaller exact joint coding (joints are now most of a recording), the masked retained HUD groups that replay unmasked, and local sounds already playing at a segment start. |

Completion substeps must keep three forms of evidence distinct:

1. **Campaign behavior:** ordered progression and actual combat, then targeted
   saves in unique states and campaign/mode isolation. Map loading is only entry.
2. **Save correctness:** original writers and corruption/recovery graphs, then
   portable cross-platform round trips; restamped fixtures are not original writers.
3. **Parity and durability:** matched render-target/audio comparisons and physical
   filesystem/device tests. A successful scripted trigger or process kill does not
   prove a full scene or power-loss outcome.

## Q4 task evidence and acceptance

- [x] **Q4-01 — P0, investigation and qualification: current retail gap ledger.**
  Inventory and reproduce compatibility reports against current binaries and
  installed base PK4s. Distinguish engine defects, absent media, authored-content
  issues and deliberate supported differences. Recheck historical Network2/Recomp/
  Storage1/Q4DM9 lighting findings before calling them current. Keep resolved decl
  and BSE reconstruction work closed. Audit remaining overrides file-by-file and
  replace bootstrap workarounds with engine/game fixes where possible. Separate
  compatibility workarounds from intentional new UI/campaign content; retain the
  original-asset-only baseline and record each overlay used by a qualification.
  Completed: [current ledger and 165-path overlay audit](../retail-baseline-ledger.md),
  both-API four-map controls plus lit Recomp, original-content SP/MP gameplay,
  and retained complete-baseline failures with source/package identities. The
  connecting pure-client timeout belongs to MP-08/Q4-02; unsynchronized lighting
  differences and reports awaiting precise reproductions remain explicitly open.
- [ ] **Q4-02 — P1, qualification: complete stock campaign and mode transitions.**
  Cover progression, scripted triggers, set pieces, AI, vehicles, bosses,
  cinematics/lip-sync, world terminals, checkpoints and saves through full campaigns
  on supported render paths. Test SP/MP and campaign switches with original assets;
  classify expected warnings individually. Map initialization or a single capture
  is insufficient evidence of playable progression.
  Progress, 2 November: a hidden [campaign transition chain](../retail-baseline-ledger.md#campaign-transition-chain-2-november-2026)
  saves, restores and fires each map's own end-level trigger across all 31
  stock stages, airdefense1 to core2's end of game, on OpenGL and Vulkan with
  retail assets.
  It passes after fixing a save that could not be loaded after a level change
  (radio-chatter reference, see Q4-05), and its 96 warning kinds are classified.
  This covers level changes, persistent state and save/restore at map start, not
  the gameplay between triggers; full playthroughs on each render path remain.
  Progress, 4 November: the [fresh Hangar Perimeter lift sequence](../retail-baseline-ledger.md#hangar-perimeter-lift-4-november-2026)
  passes in Turbo mode on OpenGL and Vulkan: all three marines board, the lift
  rises fully and Tech Li leaves scripted control and reaches his exit tether.
  An isolated module with the old Turbo mover behaviour reproduces his idle
  stall at the lift's top. This closes the fresh-sequence check for #184/#198;
  it does not repair already-stuck saves or qualify the full map/campaign.
  Progress, 23 November: the REL-01 sweep's `tram1b` report, AI that "cannot
  path" although `tram1b.aas32` was being loaded, is retail content, not an AI
  defect. The shipped [`tram1b.aas32` and `mcc_1.aas48`](../retail-baseline-ledger.md#stock-aas-refusals-on-tram1b-and-mcc_1-23-november-2026)
  are compiles that kept no navigation areas, and retail 1.4.2 refuses both
  with the same check. The AI that request them are tram occupants or hidden,
  passive stand-ins that never path. The loader and AI warnings now name the
  cause and the file. `stock_aas_availability.py` pins both messages, and
  given the retail packs, also pins the two empty files and their placed
  users. The ledger also classifies the C2 sweep's 21 map-start warning kinds,
  the same on both renderers. It adds two more kinds from REL-01's C2 chain
  rerun on OpenGL, which again passes all 62 loads in order with no errors.
  None is an openQ4 defect. Gameplay between triggers remains unplayed.
- [ ] **Q4-03 — P1, investigation and qualification: remaining BSE/effect parity.**
  Resolve initial-light current-versus-spawn transform and rotated model-particle
  normal/tangent questions from the October audit. Qualify light/sound/decal,
  trails, child effects, collision, stops/deletes, owner changes, subviews,
  high-refresh and demo/save lifecycle. Preserve intentional safety and
  presentation differences; BSE stays in-tree and linked into the client.
  Progress, 2 November: both audit questions are settled from retail
  `Quake4.exe`. Retail `rvModelParticle::Render` (0x101c8d90) and
  `rvPrimBatch::TransformVerts` transform only vertex positions and keep model
  normals and tangents. openQ4 rotated them, a leftover of the ETQW-derived
  source, and now matches retail, pinned by `bse_retail_parity.py`. Lit stages
  rebuild normals and tangents anyway, so only unlit stages that read normals
  can change. Retail `rvLightParticle::InitLight` (0x101bf190) places a new
  light at the effect's original origin and axis plus its current-frame offset,
  but `rvBSE::Service` (0x101b9f80) runs `PresentLight` with the current
  transform in the same call, so the first placement never renders. openQ4's
  current-transform placement matches what retail renders and is kept. The
  runtime qualification list above remains open.
  Progress, 3 November: a hidden effect lifecycle probe on `game/airdefense1`
  (OpenGL) samples `bse_speeds` through save, restore and demo playback. The
  map's ambient effects come back after a load: about 103 active before the
  save, 82 on the first restored frame and 101 six seconds later. The game
  saved and restored right after firing, with no errors. A 16 MB
  render demo recorded over the same scene plays to its end. This is lifecycle
  evidence only. The particle and trace counters stay at 0, firing did not raise
  the active count measurably, and BSE prints no counters during render-demo
  playback. Per-effect behaviour and retail comparison remain open.
  Later on 3 November: the zero counters were traced to missing instrumentation.
  Particle units, collision queries and serviced segments now update
  `bse_speeds`; unmeasured texel coverage is no longer printed as zero.
  The [stock spark lifecycle probe](../retail-baseline-ledger.md#effect-lifecycle-telemetry-3-november-2026)
  passes start, stop, restart, owner deletion and saved-loop restoration on both
  OpenGL and Vulkan, including nonzero particle/trace activity and quiet frames
  after stop/delete. Immediate resaves contain no unresolved references. This is
  scoped lifecycle evidence, not visual/audio parity or the whole list above.
- [ ] **Q4-04 — P1, qualification: Awakening campaign closure.** Play all thirteen
  maps and restore saves during unique weapon/status/vehicle/boss states; qualify
  freeze persistence, damage gates, animation speed, and turret effects. Recheck
  transient corpse pin loss on restore as a bounded limitation. Verify base/Arena/
  MP isolation after restart. Keep the completed classes, gameplay and turret work;
  no expansion MP module or resurrection of obsolete companion-layer architecture.
  M05/M06 encounter work, 4 November: the Pain Lord's shield phases, final
  processing window and cleanup, MCC arrival continuity, and cannon/fighter
  lifecycle are reviewed in the [mission audit](../awakening-m05-m06.md). A second
  pass fixes normal callback cancellation, escape-teleporter shutdown/re-entry
  and the service-lift lamp, with versioned scripts preserving v1 saves. A third
  pass addresses the blocked medic approach, unused freight panel and incomplete
  media references, plus a delayed teleporter activation race in invasion v3;
  v1/v2 script statements remain unchanged.
  Focused encounter and restore evidence belongs there; full traversal remains
  part of this gate.
  Progress, 1 December: the expansion's weapons wear animated crosshairs of
  their own instead of borrowed stock pictures (freeze gun battery cells,
  napalm launcher gear and flamethrower, core cannon spike and scope; the
  gauntlet gets its own design back). Captured hidden and input-free on
  `game/airdefense1` under `q4xbase` from real fire, drain, recharge and
  cycle plus held flame, reload, scope and empty states; per-frame cost at or
  below the spinning hyperblaster's in the same run.
  Progress, 18 November: the menu switch between Quake 4 and The Awakening
  remounts in place (`idCommonLocal::RemountCampaign`) instead of reloading the
  engine; decl fingerprints after a switch match fresh starts in both
  directions, and m01/airdefense1 play after a switch. A switch from a running
  level and MP entry from The Awakening keep the engine reload; Linux and
  macOS runs of the in-place switch, with and without a mod over the
  expansion, remain to qualify here.
  Progress, 2 November: freeze persistence passes one save/restore case. On
  `game/m01_stranarus_trench2` a spawned Strogg marine hit by the freeze gun
  reports "frozen solid" at 5888 ms, the game saves and restores, the marine
  chooses no action afterwards, and it shatters at exactly 9888 ms, the 4000 ms
  shatter delay measured from its saved freeze time (hidden, input-free,
  `fs_awakeningpath` pointing at the Awakening content). Vehicle and boss
  probes need the maps' own entry sequences: the developer `script` command
  cannot be used before saving, because restore recompiles its "console"
  source name and fails, as retail's restore would. The other unique states,
  corpse-pin loss and base/Arena/MP isolation remain to qualify.
  Progress, 3 November (hidden, input-free; saves reloaded in a fresh launch):
  - **Speeder.** `game/m07_race` starts the player on the speeder. A save made
    while driving reloads still on the bike at the saved spot, and driving goes
    on. The race locks the exit.
  - **Valkaryne.** Saved while she is docked and firing her death ray. After
    the reload, destroying the Makron sphere makes her undock, and she attacks
    with railgun and rockets.
  - **Pain Lord.** Saved once the fight is live. After the reload, head hits
    put him in pain and then stun, and both dude zones take damage. The kill
    was not confirmed.
  - **Pinned corpse.** A spike pins a killed Strogg marine on
    `game/m01_stranarus_trench2`, and the save with the pinned corpse loads
    without errors, unpinned as the bounded limitation describes.
  - **Isolation.** In an Awakening run, `q4xbase` is on the search path and 13
    `monster_q4x_*` definitions are loaded. After `campaignSelect quake4 start`
    in the same process, and in fresh base and multiplayer launches, there is
    no `q4xbase` path and no expansion definition.

  Progress, 4 November: the authored prison chaingun and trench walker now
  have repeatable entry through their stock activation path, without input or
  injected scripts. Both pass occupied save/load/resave/reload and a real
  diagnostic shot before and after restore on OpenGL and Vulkan. Seat ownership,
  pose, lock and HUD values survive each fresh process. The turret exits normally;
  the walker keeps the repair sequence's authored exit lock. The probe exposed
  division by zero in invulnerable/unshielded vehicle HUDs, now fixed in both
  game libraries. See [vehicle evidence and limits](../retail-baseline-ledger.md#awakening-vehicle-saves-and-hud-fractions-4-november-2026).
  Walker repair completion, unlock and traversal, sustained turret bursts and
  visual/audio parity remain open; this checks one shot and its engine capture.
  Progress, 9 November (chaingun turret): the expansion's turret file redefined
  `damage_machinegun`, so the player's machinegun hit for 40 without
  `damage_bullet`'s bleeding, sounds or knockback; it is retail's again and the
  turret keeps 40 through its own damage. The turret gained barrel heat
  (`idVehicleTurretGun`: player gunners only, saved), crosshair convergence, a
  zoom, its parts' servo loop and openQ4's turret HUD (Classic
  `turret_hud.gui`, Remastered `remastered_chaingun_turret.rui`: the gunner's
  gauges and the heat). Hidden, input-free M01 and M04 runs measured the heat
  cycle (overheat after 5.3 s of fire, 2.0 s vent), the 40/15/20 damage, one
  hot-gun save/reload and both HUD layouts; a sustained wave defence and
  audio listening remain.
  Arena was covered only as `game_mp` on `baseoq4`, not as a switch from the
  Awakening menu. Full playthroughs remain.
  M01/M02 scrutiny, 4 November: fire volumes now use projectile/touch collision
  while burning and clear it when quenched, including on restore; final freeze
  hits fully dim their lights. M02's repair-bot attachment, generator defence
  gate, objective timing and animation sequencing are corrected under a separate
  saved script identity. Original M02 saves retain the installed program.
  See [mission intent, findings and bounded runtime evidence](../awakening-missions.md).
  Follow-up checkpointed game-input runs cover M01/M02 squad routing, both
  walker demolition defences and courtyard traversal, generator/download
  defence, normal Tank victory, extraction framing and M03's autosave. They
  exposed and verified repairs for restored flame duplication, corpse and
  walker saves, Navajas's stair/courtyard route, Tak's lifting-door approach,
  the repeated boss console and the extraction actor. God mode and ammunition
  refills exclude balance qualification; uninterrupted and other-platform
  campaign playthroughs remain part of this gate.

  **M01 interior dramatic-feedback pass (implemented, 4 November).** Revision 3
  preserves Tak's repair face fill, exact dialogue sequence and 132.912-second
  interior timing. Fresh starts add ducked cabin/wind/rattle layers, positional
  foley, synchronized impact tiers, bounded camera response, damage lighting,
  joint-following tool effects and a completed descent sound transition.
  Original/v2 scripts remain immutable for saves. The localized shake control,
  reduced-flashing treatment and VR motion suppression are implemented.
  The [dropship audit and beat acceptance](../m01-interior-feedback-audit.md#implemented-revision-3-4-november-2026)
  records the ordered plan's delivered scope and limits:

  1. **Audio continuity — implemented and checked.** Full production stereo/HRTF
     recordings trace ownership, ducking and natural score expiry. The user
     auditioned the repair passage and confirmed clear dialogue.
  2. **Coupled impact response — implemented and checked.** Three finite tiers
     compose once after camera sampling; no translation or accumulated offset.
     Shake-off and the VR setting yield zero added motion.
  3. **Damage and close action — implemented and reviewed.** Damage carries across
     sets; tool audio/glow/emission follow both repair intervals. Face lighting
     and squad sightlines remain readable; sparks stay small and mostly below
     the close-up crop.
  4. **Scene qualification — passed within documented scope.** Full GL/Vulkan
     playbacks reach gameplay with identical beat times. Eight phase saves and
     eight fresh-process skip cases pass, as do old-revision restore/resave,
     normal-time repair at a 144 FPS cap, reduced flashing, pause-clock tests
     and the settings control. Concurrent games prevent isolated performance
     qualification; physical speaker/headphone comparisons and headset comfort
     remain wider campaign qualification. Candidate release notes are updated.

  Progress, 4 November: [M03/M04 review](../awakening-missions.md#m03-and-m04-review-4-november-2026)
  repairs the Falcon's shared cockpit screens, false initial lock, missing
  reticle coverage, ship-state routing, hull repair accounting and duplicate
  engine completion. Prison cellblock routing, maintenance-bot references,
  camera initialization and the missing bridge destination are corrected.
  A second pass ties missile volleys to the displayed magazine, exercises
  positive lock/restore transitions and separates reinforcement arrival from
  occupied marine cover. Script checks now report failures in release builds.
  A third pass replaces M04's constant global siren and computer alarm loops
  with quieter, localized reminders, preserving console shutoff and old saves.
  Its pacing revision 2 (17 November) restores a steady siren rhythm after
  playtesting found the reminders too sparse and faint.
  A fourth pass makes the security override one-time and prevents late camera
  destruction from starting an early or duplicate turret-room door hack.
  Fitted camera bounds remove the upper cell door overlap that blocked startup.
  Focused runtime and production-method probes cover these states; complete
  mission playthroughs and the other campaign acceptance gates remain open.

  Progress, 4 November (M07): the three race scripts now use versioned mission
  corrections for late clock callbacks, single stage transitions, time
  carryover, objective ordering, zero-clamped expiry and a completed HUD. Boost
  cancellation respects seat exit, movement disablement and destruction while
  preserving recharge. See the [M07 audit and qualification limits](../awakening-m07.md).
  Bomber cleanup now targets each attack's own assembly; the two missing
  destruction callbacks use the existing authored sequence.
  A second review added v2 terminal-state guards: repeatable progress volumes
  cannot reduce a completed HUD, and failed gates disable vehicle controls and
  reject late completion callbacks. Original and v1 saved script layouts remain
  supported. Pipe machinery repeatability and next-leg HUD reset were checked
  without requiring changes.
  A third review adds v3 bomber ownership and interruption handling: one pilot
  per destroyed flyer, safe paired-shot cancellation, assembly and temporary
  aim cleanup, and completion of mover-waiting attack threads. Existing v1/v2 script
  programs remain unchanged for restore compatibility.
  Full driven traversal and race balance remain open under this item.

  M08/M09 scrutiny, 4 November: versioned mission corrections address the
  cooling-button race/re-entry, squad and cinematic handoffs, repair loops,
  light-taunt ranges and the finale's intro/docking boundary. Revision 2 also
  clears the first-thaw squad bottleneck, corrects Navajas's lower-console
  destination, completes cold-breath setup and prunes exact abandoned callbacks.
  Physical traversal now completes M08 and preserves its inventory through the
  natural M09 handoff; the one-time developer loadout at M08 entry still limits
  campaign balance claims. Second-shaft descent and the following cave tank
  now have physical-route evidence. M09 v3 repairs escort completion, the
  second-shaft Maiden targets and premature stair collapse; docked Valkaryne
  physics preserves its perches. The fresh v3 descent exposed a late beam aim
  lock; committing aim at windup start preserves damage while making the pipe
  crossing evasive. Moving and restored-windup controls survive; a standing
  control dies. Both lower-shaft enemies are now defeated, and natural recovery
  yields 77 HP/50 armour. Fresh/restored stair clearance passes. The physical
  route now clears the factory, both boss phases and timed extraction, boarding
  with 16 HP and reaching the ending after restoring that checkpoint. The shared
  melee path also guards AI-only defender state when attacking the player.
  These checkpointed runs retain the M08 developer-loadout limitation; they do
  not qualify uninterrupted campaign balance. The subsequent focused follow-up
  restores the three optional blast-door controls in M09 v4, serializes M08 v3
  freezer staging after the thaw handoff, and repairs the identified missing media
  using surviving installed assets. Earlier script
  revisions remain reproducible. Full traversal was not repeated; the focused
  follow-up evidence remains in the late-mission audit.
  Original script
  programs remain available to older saves. See the
  [late-mission audit and runtime limits](../awakening-missions.md#m08-cryofac-and-m09-valkaryne--4-november-2026).
  Normal combat, complete traversal and timed extraction remain qualification
  requirements; focused script callbacks do not close this work item.
  Silent names, 14 November: content that names a dialogue key, radio sound or
  joint which does not exist fails without a warning, so the earlier reviews did
  not reach it. Seventeen scripted lines now play the recordings their scripts
  meant, the nine radio calls of the M06 cannon defence among them; the Tank and
  the Retch see from their heads, where they saw from their feet; the Tank's
  rockets flash and the opening dropships light both thrusters. The tables,
  evidence and limits are in the
  [mission audit](../awakening-missions.md#silent-names--14-november-2026). Hidden
  input-free probes measure each correction against `g_awakeningContentRepairs 0`.
  Scene timing with the restored lines and the look of the two effects have not
  been reviewed by ear or eye, and the playthroughs remain.
  A second pass the same day sorted the 376 recorded lines the alpha never plays
  (most are earlier takes of lines that do play) and restored what has a
  provable place: Cryofac's three music cues, which named tracks under the wrong
  mission number, Navajas's six charge-setting lines there, whose sound
  declarations name a folder that does not exist, the radio marine's reply in
  M06's Renner scene, three more replies from M04's Fox marines, and three
  replies in Cryofac through script revision 4. The races' unused chatter has
  no recoverable placement and stays out. See [the second pass](../awakening-missions.md#replies-the-scenes-stop-short-of--14-november-2026).
  Missing voice lines, 16 November: the Pain Lord's three tube marines play
  stand-in screams from installed recordings, and Darnell's undeclared m08 radio
  line no longer beeps (both m08 lines are recorded and still to be restored, as
  are m01's 23 "+use" replies a key slip turns into beeps). m01's 29 draft radio calls (words known, no audio,
  draft script runs nowhere) are placed at the shipped battle's scenes through
  `m01_radio.script`, gated on their content. Open: voicing them (25 anonymous
  squad lines, 3 Markswell), and the 100 draft lines whose scenes the shipped
  maps lack. See the [register](../awakening-missing-voice-lines.md) and the
  [voice generation breakdown](../voice-generation-breakdown.md).
  Character dossier, 28 November: every speaking character's story, fate,
  personality, speech habits and the alpha's measured pitch and pace, as the
  brief for future voice design. See
  [The Awakening's characters](../awakening-characters.md).
  Darnell re-voiced, 28 November (user's request): all 165 of his lines in a
  designed ElevenLabs voice that keeps his tough-guy act, face to face with
  retimed lip sync, by radio and helmet (`g_awakeningDarnellVoice`); probed
  hidden in m04, m07 and m08, measured but not yet listened to. See
  [Darnell re-voiced](../voice-generation-breakdown.md#darnell-re-voiced).
  Strauss re-voiced, 29 November (user's request): his 25 Awakening lines in a
  designed voice, face to face with retimed lip sync, his two tube lines
  muffled as through its wall (`g_awakeningStraussVoice`); his 54 retail
  combat barks stay. Measured, not yet listened to. See
  [Strauss re-voiced](../voice-generation-breakdown.md#strauss-re-voiced).
  Tak re-voiced, 29 November (user's request): all 365 of his lines in a
  designed voice, face to face with retimed lip sync (`g_awakeningTakVoice`).
  Radio effect (user's request, same day): retail Quake 4's radio measured
  from its dry/helmet line pairs and rebuilt as the `radio` preset (band levels
  within 0.3 dB median); Tak's 138 radio lines and Darnell's 35 use it, a line
  played both ways gets an `oq4_<name>_radio` copy. About 140 of the alpha's
  own radio lines (Markswell, Vansen, Navajas, marines) are still dry. Probed
  hidden in m02-m05 and m08; measured, not yet listened to. See
  [Tak re-voiced](../voice-generation-breakdown.md#tak-re-voiced) and
  [Retail Quake 4's radio](../voice-generation-breakdown.md#retail-quake-4s-radio).
  Markswell re-voiced, 29 November (user's request): all 189 of his lines in a
  designed voice (`g_awakeningMarkswellVoice`), 105 through the radio preset,
  including the 50 alpha radio lines that had no effect; about 90 of the
  alpha's radio lines remain dry. Probed hidden in m03, m04, m08 and m09;
  measured, not yet listened to. See
  [Markswell re-voiced](../voice-generation-breakdown.md#markswell-re-voiced).
  Mitchell re-voiced, 29 November (user's request): all 72 of his lines in a
  designed voice (`g_awakeningMitchellVoice`), 11 through the radio preset.
  Probed hidden in m03 and m05, including his death scene's own entity;
  measured, not yet listened to. See
  [Mitchell re-voiced](../voice-generation-breakdown.md#mitchell-re-voiced).
  Navajas re-voiced, 29 November (user's request): all 120 of his lines in a
  designed voice (`g_awakeningNavajasVoice`), steady at stability 1.0 with his
  rage generated at 0.5 (lines may now carry their own voice settings), 22
  through the radio preset. Probed hidden in m01, m03, m04 and m08; measured,
  not yet listened to. See
  [Navajas re-voiced](../voice-generation-breakdown.md#navajas-re-voiced).
  Dekard re-voiced, 29 November (user's request): all 12 of his lines in a
  designed voice (`g_awakeningDekardVoice`), 3 through the radio preset; a line
  the content gives no lip sync gets its own caption and letter-built mouth
  shapes. Probed hidden in m04 and m05; measured, not yet listened to. See
  [Dekard re-voiced](../voice-generation-breakdown.md#dekard-re-voiced).
  The Awakening in English, 29 November (user's request): the re-voiced
  characters' takes and lip sync move to the language pack
  `zpak_english_awakening.pk4` under `sound/vo_english/awakening/`, retail's
  layout, with their declarations in pak3 naming `sound/vo/...`; the pack
  tools, update manifest, release checks and Android accept `zpak_` language
  packs. See
  [The Awakening in English](../content-pack-distribution.md#the-awakening-in-english-29-november-2026).
  Sound audit, 29 November (user's request): every key the game speaks for the
  re-voiced characters resolves to a recorded line; the m01 talk replies (23)
  follow their key slip, Markswell's prison busy reply is his own, and
  Markswell presses Dekard on the m03 cargo fire with a new line. Open: the
  two m08 lines recorded but undeclared need their words. See
  [Every character's sounds, checked](../voice-generation-breakdown.md#every-characters-sounds-checked-29-november-2026).
  m03 gunship chatter, 30 November (user's choice): the battle's unplayed
  launch calls, praise, kill calls and missile nags play on its own state
  (spawner `call` hook, kill counters, waves) from openQ4's m03 script. See
  [The gunship's chatter](../voice-generation-breakdown.md#the-gunships-chatter-m03).
  Mitchell's m05 barks, 30 November (user's request): nine unused callouts as
  retail marines' new-enemy and combat-chatter keys on `$redshirt2`, and
  "Nothing good happens..." and "Check the door." at their scenes in M05
  revision 4; seven earlier drafts of the Strauss scenes stay unplaced. Probed
  in the storage-room fight, both voices, v3 and v4 saves. See
  [Mitchell's combat callouts](../voice-generation-breakdown.md#mitchells-combat-callouts-m05).
  m01 combat barks, 30 November (user's request): 29 unplayed trench lines
  become the squad's combat chatter in both m01 maps, with turret calls and
  Tak's kill line; the rest have no scene and are listed as left out. See
  [The m01 squad's combat barks](../voice-generation-breakdown.md#the-m01-squads-combat-barks).
  Darnell's combat barks, 30 November (user's choice): his persona's retail
  marine 2 set gives way to 11 of his re-voiced takes and 26 new lines in his
  voice while his voice setting is on; his own m02/m04 busy replies are no
  longer overwritten. Markswell and Jacobson keep retail's set. See
  [Darnell's combat barks](../voice-generation-breakdown.md#darnells-combat-barks).
  Markswell's combat barks, 30 November (user's choice): the same table
  (`awakeningPersonaBarks`, now per persona) gives his 11 families two of his
  re-voiced takes and 25 new lines in his voice while his voice setting is on;
  his own m02/m04 busy replies are no longer overwritten. Jacobson keeps
  retail's set. See
  [Markswell's combat barks](../voice-generation-breakdown.md#markswells-combat-barks).
  Meakim re-voiced, 30 November (user's request): Fox squad's Private Meakim's
  7 m04 lines in a designed voice (`g_awakeningMeakimVoice`), all face to
  face; his talk replies, unreachable because he is always busy, become his
  busy replies, and 7 new lines in his voice give him a fourth reply,
  friendly-fire calls and pain sounds (he has no persona; per-map dialogue
  keys). Probed hidden in m04; measured, not yet listened to. See
  [Meakim re-voiced](../voice-generation-breakdown.md#meakim-re-voiced).
  Rose re-voiced, 30 November (user's request, full set): Fox squad's radio
  commander in M04, all 11 lines in a designed voice (`g_awakeningRoseVoice`)
  through the radio preset; his four unplayed lines and six openQ4 originals
  placed by `oq4_m04_v4::roseRadio`. Probed hidden; four test lines heard and
  approved by the user, the rest not yet listened to. See
  [Rose re-voiced](../voice-generation-breakdown.md#rose-re-voiced).
  M09 frost, 21 November (hidden, input-free, Normal, OpenGL): all three
  freezing-fog slabs move on the map's schedule, hurt once they reach head height,
  ignore armour, and respond to their second-stage triggers; crouching clears the
  finale's resting slab. A descent made against it with player movement, the
  other skills and the other platforms remain. See
  [M09 frost hazard](../awakening-missions.md#m09-frost-hazard--21-november-2026).
  M09 revision 5, 28 November: a cross-check of every entity, callback and
  speaker the finale's map and script name found four defects and one gap;
  fresh starts now complete the escape objective on boarding, fire the lift
  call panel's ambush and taunt once, always send the first Valkaryne down
  the tunnel at her retreat trigger, run the shaft explosions once and time
  the second refinery tower on its own part. Docked and mobile boss behaviour
  rechecked unchanged; v4 and v5 saves restore. At the user's request the
  twelve unused Valkaryne taunts play through the boss fight, in the writers'
  order (timing checked without a sound device; not yet heard), and her two
  never-used docked volleys (twin railguns, grenades) share her platform with
  the death ray, one in three each. Her voice is re-made at the user's
  request: original ElevenLabs audio swapped in for all 37 of her lines and
  her pain and death (`g_awakeningValkaryneVoice`; see
  [The Valkaryne re-voiced](../voice-generation-breakdown.md#the-valkaryne-re-voiced)),
  measured but not yet listened to in full. Other unwired content is listed,
  not placed. See
  [M09 revision 5](../awakening-missions.md#m09-revision-5--28-november-2026).
  M09 revision 6, 28 November, after the user reported the mobile Valkaryne
  standing idle: a movement trace found she could not turn towards a visible
  enemy, had no attack inside 400 units off axis or with her guns blocked,
  and fell back to standing when no firing position was in range. She now
  faces her enemy, shoots what her claws cannot reach, closes in or takes a
  vantage, and uses her unused evade, jump back and leap; plugged in, the
  commented-out shockwave covers her 200-unit blind spot. Revision 6 docks
  the first-shaft Valkaryne from the start with a walk loop on her splines
  and repairs eight flow defects from an end-to-end audit (objective
  announcement, egg hand-off, checkpoints, a locked exit, music, the
  post-boss call, the escape lift timeout). v5 and v6 saves restore.
  Measured on hidden, input-free clients only; difficulty is not judged. See
  [M09 revision 6](../awakening-missions.md#m09-revision-6--28-november-2026).
  At the user's request her two undeclared wave clips are now her blast
  wave: declared on her model at load, a four-second charge, then
  `ai_valkaryneShots` (60) stock blaster bolts wearing her unused effects in
  a 90-degree fan, plugged in and on foot, at most every twenty seconds.
  Each bolt does 35 (her shockwave's figure, at the user's choice, as a
  scale on the stock bolt); seen only in captures. See
  [The Valkaryne's blast wave](../awakening-missions.md#the-valkarynes-blast-wave--28-november-2026).
  M08 revision 5, 28 November: the same cross-check of Cryofac found two
  gaps; fresh starts now complete "Cryogenic Security Station and Deep
  Freeze Laboratory" at the cooling shutdown and arm the level's exit marker
  as Navajas goes down the ladder. v4 and v5 saves restore. Objective 4 is
  left open into M09, and the cut gravity-gun objectives and other unwired
  content are listed, not placed. See
  [M08 revision 5](../awakening-missions.md#m08-revision-5--28-november-2026).
  Cryofac revision 6, 28 November, at the user's request: the freezer's
  Valkaryne hangs from the real ceiling and drops on Darnell with her unused
  `cr_idle_land_attack`, then loops `cr_ceiling_idle`. Saves before and
  during the drop restore. Watched only in captures from a console-staged
  scene; its look and pacing remain to judge in play. See
  [Cryofac's ceiling drop](../awakening-missions.md#cryofacs-ceiling-drop--28-november-2026).
  M05 revision 3, 28 November: the same cross-check of the bio-processing
  facility, with scene probes from the descent to the bridge. Fresh starts
  now let Mitchell follow after missing the service lift, play the grunt
  stinger its script had commented out, give Tak's four recorded tracking
  lines to the empty `radioBattle1`, and resolve Toalson's undeclared persona
  to marine 5's. v2 and v3 saves restore. A dead Viper tech was shown not to
  block the bridge; the 36 other unplayed lines are listed, not placed. See
  [M05 revision 3](../awakening-m05-m06.md#m05-revision-3--28-november-2026).
  M04 revision 4, 28 November: the same cross-check of the prison, plus all
  209 scripted and activation animations against their models. Fresh starts
  fail the mission when Tak dies in the turret defence (his death called a
  missing failure item, and the level went on without the tech who opens its
  doors), give the "Locate mainframe control room" objective that the level
  completes but never gave, start Tak's radio reminders through the heat
  exchanger, play Markswell's three recorded urgings and the Viper Mitchell's
  lift warning, release each cellblock's seventh prisoner, and hold the
  prisoners' and tube marines' authored poses (a Doom 3 `on_activate` key no
  Quake 4 code reads). Fresh and original saves restore. Fox Squad's five
  combat calls and the abandoned ending cinematic are listed, not placed. See
  [M04 revision 4](../awakening-missions.md#m04-revision-4--28-november-2026).
  The same key in M05 and M07, 28 November: M05's tube marines already float
  (their script loops the pose). `m07_race1`'s Tak and Darnell, never named by
  their race's script, rode upright; riders bound with `speeder_idle` now
  hold it from waking. See
  [activation poses in M05 and M07](../awakening-missions.md#activation-poses-in-m05-and-m07--28-november-2026).
- [ ] **Q4-05 — P1, decision and implementation: save failure recovery.** Preserve
  approved v2/v3/v4 compatibility readers, the v5 portable reader and corruption
  checks. Explicit recovery after semantic object-restore failure is implemented
  below; broader graph/platform qualification remains. Unknown unstamped/build-1
  payloads fail preflight rather than being guessed; automatic header-only restart
  is intentionally excluded, while recognized build-1 releases retain their
  compatibility readers. Require interruption/corruption fixtures and no destruction
  of valid existing saves. Current partial repair preserves live entity identities
  when rejecting invalid
  saved numbers, duplicate master-table entries and interrupted registrations;
  see [restore identity evidence](../savegame-reliability.md#restore-identity-and-partial-registration).
  [Factory-object lifetime tracking](../savegame-reliability.md#ownership-during-an-interrupted-restore)
  now releases remaining objects after map cleanup and retires attached objects
  already deleted by another owner. Native lifecycle/failure controls and a real
  script-incompatibility/reload probe pass. The subsequent
  [semantic-failure recovery flow](../savegame-reliability.md#recovery-after-semantic-restore-failure)
  unwinds before session teardown, opens the retained Load Game page or classic
  dialog and leaves save files intact. Unknown unstamped formats still fail
  preflight; automatic header-only restart is intentionally excluded.
  [Saved render handles](../savegame-reliability.md#renderer-ownership-during-interrupted-field-reads)
  also stay temporary until the renderer returns a current definition, preventing
  an interrupted read from giving cleanup a foreign handle.
  [Binding/team validation and failed-load teardown](../savegame-reliability.md#binding-graphs-during-failed-restores)
  reject cyclic links, check complete team ordering and discard partial links
  before cleanup. [Typed spawn references](../savegame-reliability.md#typed-spawn-references-during-restore)
  also validate live referenced classes before publishing a saved ID, while
  preserving expired-reference behavior.
  [Mover activation chains](../savegame-reliability.md#mover-activation-chains-during-restore)
  receive equivalent cycle/membership checks and failed-load detachment without
  changing their saved layout. [Throwing factories](../savegame-reliability.md#throwing-object-factories)
  also recover through the staged GL/Vulkan load page and healthy reload.
  [Script-thread ownership](../savegame-reliability.md#script-thread-ownership-during-restore)
  rejects duplicate owners, interpreter mismatches and owned threads that would
  delete themselves; failed-load cleanup detaches temporary owners. Native and
  GL/Vulkan recovery fixtures pass. The
  [weapon-owner investigation and class admission](../savegame-reliability.md#standalone-object-class-admission)
  now reject standalone weapon/physics/helper classes outside the writer's three
  object families before construction. Current GL/Vulkan recovery, 252 native
  checks and v2/v3/v4 historical-reader controls pass. The
  [serialized-GUI boundary](../savegame-reliability.md#serialized-gui-admission-and-optional-menu-fallback)
  now preserves optional menu fallback during loading while rejecting a missing
  GUI required by the save. Windows/Linux native, 259-test Windows suite and
  GL/Vulkan recovery/reload checks pass. Other owning-graph and
  partial-constructor qualification remains open.
  Progress, 2 November: a failed-load teardown audit fixed
  [several restore paths](../savegame-reliability.md#owner-lists-and-physics-links-during-failed-load-teardown)
  in both libraries without changing save bytes. Signal lists are bounded to the
  16 entries `Signal()` copies and hold only resolved functions. Vehicle parts
  and weapons, animator joint modifiers and brittle-fracture decals are appended
  as they are read instead of sized over unset pointers. Restored physics is
  attached to its own entity rather than a saved owner pointer. Restored client
  models and moveables now have list-node owners; without them the client-entity
  think loop could stop after a load and a later save could be misaligned. The audit's other
  reported hazards (unwinding errors, articulated-figure and animator owners,
  vehicle occupants, client-entity binds, raw entity numbers) are listed there
  and remain open. The Q4-02 chain also found that the typed spawn-reference
  check refused saves made after a level change: the static
  [radio-chatter reference](../savegame-reliability.md#typed-spawn-references-during-restore)
  carried the previous map's spawn id into the next. It is now cleared with its
  chatter and restored only when it names one, so those saves load again.
  Progress, 3 November: the audit's [remaining hazards](../savegame-reliability.md#owner-lists-and-physics-links-during-failed-load-teardown)
  are closed without changing save bytes. A refused load no longer runs partly
  restored script or vehicle exit code during teardown, and a full event queue
  no longer raises a second error there. Articulated figures and animators keep
  their restoring entity as owner. Constraint box indexes, vehicle positions,
  client-entity bindings, influence-target entity numbers, burning-joint counts
  and unregistered objects' numbers are checked. Valid saves are unaffected:
  all 11 release fixtures (0.9 to 0.13) restore, and the campaign chain passes
  on OpenGL. Later on 3 November, the identified
  [restore allocation leaks](../savegame-reliability.md#allocations-during-interrupted-restores)
  and the [immediate-resave defect](../savegame-reliability.md#saving-before-the-first-frame-after-a-load)
  were fixed in both libraries without changing save bytes. Embedded physics
  fixups complete inside the restore transaction instead of putting unsaveable
  targets on the event queue. Dictionaries and trace records have scoped owners,
  clip-model replacement is transactional, and partially read clip-model lists
  are safe to destroy. Native read-failure and mutation controls pass on Windows
  and Linux; all 50 Windows save/restore tests pass. On OpenGL and Vulkan the
  immediate resave now reloads into gameplay with zero unresolved references.
  Broader owning-graph/partial-constructor and platform qualification remains open.
  Progress, 4 November: [physics ownership now precedes every embedded field
  read](../savegame-reliability.md#physics-and-vehicle-ownership-at-interrupted-field-boundaries),
  closing the interruption window before the earlier re-attachment. Partial
  contact lists cannot expose unset entity indexes to destruction. Vehicle
  part/weapon allocations remain owned during failed reads, and missing parents
  or invalid seat indexes are refused. Both game libraries pass Windows/Linux
  native fixtures and 24 negative controls; all 52 Windows save/restore tests
  pass. CRC-valid OpenGL/Vulkan interruption probes return to recovery and reload
  the healthy save, and all 11 existing 0.9–0.13 fixtures restore with their input
  files unchanged. Broader owning graphs and other platforms remain open.
  Further progress, 4 November: [actor animation and IK ownership, plus
  interrupted state-call allocations](../savegame-reliability.md#actor-animation-ownership-and-interrupted-state-calls)
  now reject inconsistent owners and missing active resources without publishing
  unsafe state. Inactive IK and saved layouts are preserved. Both libraries pass
  Windows/Linux field-failure fixtures and 18 negative controls per platform;
  the focused Windows suite passes 54/54. Eight CRC-valid corruption cases per
  renderer recover to Load Game on OpenGL/Vulkan and reload a healthy save.
  All 11 existing 0.9–0.13 release fixtures also restore and run gameplay on
  OpenGL. Every input save remains unchanged.
  Broader owning graphs and other platforms remain open.
  Articulated-figure follow-up, 4 November: [required reconstruction and saved
  structure](../savegame-reliability.md#articulated-figure-reconstruction-and-saved-structure)
  now validate figure ownership, loaded/active state, body/joint names and joint
  types in both libraries. Missing required AF resources enter recovery;
  optional inactive setup failures remain valid. Windows/Linux fixtures reject
  16 deliberate regressions per platform; the focused Windows suite passes 58/58.
  Seven CRC-valid damaged-ragdoll cases per renderer recover and permit a healthy
  reload on OpenGL/Vulkan. Healthy body poses survive frozen restore, the resave
  reloads, and all 11 existing 0.9–0.13 fixtures still restore into gameplay.
  This closes the identified AF boundaries, not the broader graph/platform gate.
  Event-queue follow-up, 4 November: [queued callbacks and legacy argument
  ownership](../savegame-reliability.md#event-queues-and-interrupted-legacy-arguments)
  now reject unsupported target callbacks and descending event times, and free
  temporary legacy buffers after interrupted reads. Both game libraries pass
  Windows/Linux read/allocation-failure fixtures and eight negative controls per
  platform; the focused Windows suite passes 60/60. Save layouts are unchanged.
  Seven CRC-valid damaged-event cases per renderer recover to Load Game and
  reload the healthy save on OpenGL/Vulkan, with all input files unchanged.
  All 11 existing 0.9–0.13 fixtures still restore into gameplay. Broader owning
  graphs and other target platforms remain open.
  Legacy-argument follow-up, 4 November: [bounded strings and restored trace
  resources](../savegame-reliability.md#legacy-event-strings-and-trace-resources)
  now prevent unterminated legacy strings and obsolete material/type addresses
  from reaching callbacks or an immediate resave. Both libraries pass native
  Windows/Linux field-failure and lookup-failure fixtures, including 18 negative
  controls per platform. The old raw format falls back to the material's base
  surface type where no per-hit type was recorded; current typed traces retain
  their saved type. Save layouts are unchanged. The focused Windows suite passes
  60/60; three damaged-record cases recover and reload healthy gameplay on each
  of OpenGL/Vulkan. A healthy legacy trace survives immediate resave on OpenGL
  and reload on Vulkan with valid typed material references.
  All 11 existing 0.9–0.13 fixtures still restore into gameplay. The broader
  owning-graph and platform gate remains open.
- [ ] **Q4-06 — P3, design and implementation: portable saves.** Decision,
  3 November 2026: build a portable save format, so that a save written on one
  supported platform loads on the others.
  - **Scope.** Every supported, preview and experimental target is 64-bit
    little-endian: Windows x64 and ARM64, Linux x64 and ARM64, macOS arm64, and
    Android arm64 including Quest. The portable revision is defined for that
    family only; 32-bit and big-endian builds keep refusing it.
  - **Existing saves.** `raw1` saves keep loading, through the current decoders,
    only on the ABI that wrote them.
  - **Out of scope.** Interchange with the proprietary retail game DLLs and their
    saves.

  The [technical contract](../savegame-compatibility-policy.md#portable-revision)
  and the [block inventory](../savegame-reliability.md#remaining-raw-serialization-raw1)
  are the supporting references. The stages run in order, and each closes on its
  own gate:
  1. **Inventory gate.** Restore an in-tree test that finds every native-layout
     read and write in both game trees, the engine GUI save code and script
     storage, and fails on any unclassified addition. The inventory that
     `savegame-reliability.md` described as locked has had no in-tree test since
     the source consolidation. The stage also confirms that the script's
     `intptr_t`-sized slots never carry a live value across a save point.
     Gate: the test runs in CI and assigns every block a class.
     Done, 3 November: `savegame_raw_inventory.py` is in the validation runner
     and both CI workflows; it has not run in CI yet. It finds 23 direct raw
     writes per game tree, not the 22 the old table claimed, and classifies
     every raw save call in both trees and the GUI. It fails on any unlisted,
     missing or recounted call, and on any change to the script type widths.
     Disassembled stock and Awakening scripts hold pointer slots only as
     interpreter-stack address temporaries, none of them live across a
     suspending call; see the [inventory](../savegame-reliability.md#remaining-raw-serialization-raw1).
  2. **Field codecs.**
     - Write each block whose layout is up to the compiler as explicit
       fixed-width little-endian fields.
     - Flag bitfields are written one bit per flag in declaration order, packed
       as before. Trace models, joint modifiers, vehicle path targets and GUI
       interpolators are written field by field.
     - The path targets' entity pointers restore through the typed reference
       check.
     - Padding and stale script pointer slots are written as zero, so the
       encoder is deterministic.

     Gate: golden-byte native tests for each codec pass in CI on Windows MSVC,
     Linux GCC and Clang, macOS arm64 and Linux ARM64 (qemu), with mutation
     controls.
     First slice, 3 November: `src/idlib/SaveCodec.h` fixes the portable field
     order for these:
     - trace models;
     - joint modifiers;
     - articulated-figure pose modifiers;
     - joint quaternions and matrices;
     - interpolators, rebuilt through `Init` so no derived cache is saved;
     - vehicle path targets, with the entity reference left to the caller;
     - flag bitfields;
     - plain int and float arrays.

     Both game modules instantiate the codecs with the production types, so a
     renamed or retyped field breaks the build. `save_codec.py` compares
     golden bytes and requires eight source mutations to fail. It passes
     locally with MSVC, Clang on Windows and Linux, and GCC, and the meson
     test runs it on each CI platform.
     Second slice, 3 November: the blocks whose bytes need not change now go
     through explicit fields, with no version change and existing saves
     restoring unchanged:
     - the seven flag bitfields;
     - the joint, articulated-figure pose and pose-frame arrays;
     - the vehicle joint maps;
     - the hover-dampening angles;
     - the GUI window layout fields.

     All seven flag structs are one-bit `bool` fields. MSVC, GCC and Clang
     pack those identically on little-endian targets, so the plan's 32-bit
     masks gave way to the packed bits saves already hold. Each list must
     follow its declaration (`savegame_raw_inventory.py`), and the codec is
     checked against each compiler's raw layout. Direct raw writes fell from
     23 to 7 per game tree.
     Third slice, 3 November: the PDA minigame fields go through the typed GUI
     encoders, again with unchanged bytes. The script stack is now written with
     its address temporaries zeroed (`idProgram::ZeroPointerLocals`): those
     slots held stale raw pointers that nothing reads after a load. A store
     through a restored slot is now skipped rather than written through
     another process's address. `save_codec.py` also passes, with every
     mutation caught, as aarch64 Linux under qemu. That covers stage 2's
     locally reachable gate. The macOS arm64 run and the CI runs follow once
     the change is pushed.

     Trace models, joint modifiers, path targets and the GUI interpolator
     change bytes, so they move to stage 3 with payload version 5.
  3. **Wire revision.**
     - Payload version 5 carries a portable wire ABI stamp (`le64-portable1`),
       accepted from any family member.
     - The v2 to v4 readers keep their exact `raw1` matching.
     - Any other stamp is refused before map teardown with a localized player
       message.

     Gate: a v5 round trip on each CI platform. All historical fixtures still
     restore (`savegame_restore_matrix.py`). The schema-bump rules, contracts and
     compatibility policy are updated in the same change.
     Implemented, 3 November. Version 5 writes trace models, joint modifiers,
     vehicle path targets and GUI transition interpolators through
     `SaveCodec.h`. Path targets now restore their entity through the typed
     reference check. Saves are stamped `le64-portable1`, which every 64-bit
     little-endian build accepts; a build outside that family would stamp its
     own wire ABI. The v2 to v4 readers keep their raw branches and exact `raw1`
     match. A refused stamp shows a new notice, "made on another platform", in
     all twelve language tables. Direct raw writes fell from 7 to 2 per game
     tree, both script storage. Contracts, inventory, policy and reliability
     documents changed with it.
     Evidence on Windows x64:
     - the historical matrix again restores 14 of 17 saves, refusing the three
       unstamped ones, and six v4 saves from builds 1769 to 1958 restore
       through the retained readers (a seventh holds a script compiled at the
       console, which no build can restore);
     - fresh v5 saves round-trip on six stock maps and with a spawned convoy
       hover;
     - saves restamped `be64-portable1`, set to v4 with the portable stamp, or
       stamped for Windows x86 are refused before teardown, the running map
       carries on, and the unaltered save loads;
     - the restore cleanup and recovery runtime probes pass on a v5 save.

     The changed sources also compile with GCC and Clang. Still open for the
     gate: CI has no game assets, so on the CI platforms only the codec golden
     tests run, and only after a push. The runtime round trip on Linux and
     macOS moves into stage 4, which sets up those runtimes anyway.
  4. **Cross-platform qualification.** Save on one platform, then restore,
     resave and reload on another, on stock and Awakening maps, in both
     directions. Start with Windows x64 and Linux x64 (WSL), then macOS arm64
     through the VM workflow and one ARM64 Linux or Android target.
     Gate: every direction restores into gameplay without errors, its resave
     restores again on the source platform, and both platforms report the same
     object table.
     Windows x64 and Linux x64 qualified, 3 November. `savegame_cross_load.py`
     runs one platform's leg, at fixed tics. Its frozen save records the restore
     before any time passes, and its resave, after 180 tics, travels back. Its
     `--self-test` runs in CI. The Linux side is a WSL Ubuntu release build of
     the same commit, using software GL under Xvfb.

     The first runs found three platform dependences in typed fields, all fixed:
     - The script program checksum covered source lines. Those number
       differently in CRLF and LF checkouts of openQ4's script overrides, so
       every cross-platform load quietly restarted the level. From v5 it covers
       code only.
     - GUI transitions named their target by a byte offset in the window
       class. v5 names it by a field index.
     - Retained GUI snapshots named their document by its source text, line
       endings included. That comparison now ignores CRLF against LF.

     Evidence:
     - Seven stock maps (`airdefense1`, `convoy1`, `convoy2b`, `hangar1`,
       `process1`, `storage1`, `walker`) and four Awakening maps
       (`m01_stranarus_trench1`, `m03_airassault`, `m05_bio`, `m08_cryofac`)
       pass in both directions, without errors.
     - Each resave restores on the source platform.
     - Both platforms' frozen saves of one input list the same object table,
       568 to 3114 objects.
     - The historical matrix still restores all 14 release saves and six v4
       saves from builds 1769 to 1958.

     Still open: macOS arm64 needs an Apple host, and this project has none.
     ARM64 Linux or Android needs hardware, or an emulated GL stack that WSL
     does not have. The stage stays open until one of each has run.
  5. **Release.** Player documentation on moving saves between platforms,
     release notes and the revised platform table. Gate: published with the
     evidence above.

  Q4-06 stays optional (P3) and never blocks shipping a supported configuration.
- [ ] **Q4-07 — P1, qualification: genuine historical save corpus.** Complete the
  historic-binary corpus for 0.6.95, 0.8, 0.10, 0.11 and 0.13 where current evidence
  uses equivalent/restamped fixtures. Qualify the exact HiDef #123 fixture and
  other target ABIs, identifying source executable, architecture and save layout.
  Keep synthetic corruption/layout tests separately labelled; they cannot prove
  compatibility with saves generated by the original binaries.
  Progress, 21 October: the [published-writer corpus](../savegame-reliability.md#original-release-writers-21-october-2026)
  passes current restore/resave/reload for five maps from each requested release
  on Windows x64. Four releases commit their original saves; v0.13.0 rejects its
  own build stamp, so its five completed staged payloads were captured without
  changing the writer or bytes. That original transaction failure remains explicit.
  The exact [#123 retest](../savegame-reliability.md#issue-123) still fails safely:
  the supplied rebuilt map lacks a saved prelight model, and the retail-map
  control reaches a GUI child-identity mismatch. Its writer is fingerprinted
  0.10.0; historical reporter confirmation and corrections to prior assumptions
  are preserved. This current failure and the other target ABIs keep Q4-07 open.
  Progress, 2 November: [no engine path omits](../savegame-reliability.md#issue-123)
  the missing `mon4.gui` leaf. The retail file has no includes or conditionals,
  and both the 0.10.0 and current parsers keep every window. The reporter's log
  searches a loose HiDef folder ahead of the retail paks, so the fixture now
  waits on their copy of `mon4.gui` or a window-by-window comparison of the
  attachment. The cited `.tmp/stage-two/` evidence directories are gone from the
  checkout; their recorded hashes remain.
  Later on 3 November: the historical-matrix stamp parser was corrected for v2,
  which has no wire-ABI string. It had reported object-table bytes as an ABI.
  Bounded v2–v5 parser fixtures now run with its existing CI self-test; this is a
  reporting correction, not a change to historical save admission.
  Progress, 26 November: the official 0.15.0 package's own saves of every
  campaign map, 300 and 3,000 tics in, [restore, resave and replay](../savegame-reliability.md#original-release-writer-0150-26-november-2026)
  in the current build with identical object tables (84 of 84). Five had failed
  since 23 November: the hover tank's retained gun sight had been edited, and a
  retained GUI saved from an earlier revision of its document refused the load.
  Such a GUI is now rebuilt from its saved state.
  Later on 26 November: saves of The Awakening's first level made by any build
  since 0.15.0 restored and then closed the game as play resumed. A light
  switched off in that first frame left stale entries for the renderer's
  interaction table, a fatal error since 4 November; it now leaves the table
  when it goes out. Every campaign level's save from the current build
  [resumes in it](../savegame-reliability.md#resuming-at-a-lights-switch-off-26-november-2026)
  (42 of 42).
- [ ] **Q4-08 — P2, investigation and qualification: save cost and durability.**
  Measure large-save CRC/sync time and fault behavior across target filesystems.
  Directory synchronization is implemented as recorded below; actual power-cut
  behavior and the remaining filesystems still need qualification. Qualify partial
  writes, replace failures, process interruption and preservation of the last valid
  save independently from object-restore recovery in Q4-05.
  Progress, 2 November: the [guarantee](../savegame-reliability.md#durability-guarantee)
  is defined and implemented. Every slot rename is a no-replace,
  write-through (Windows) or directory-synced (Linux, macOS) step, so a reported
  save survives an OS crash or power loss as far as the device acknowledges
  writes, and the commit order holds on disk. Qualification found and fixed a
  recovery defect: a crash while the payload was staged deleted the previous
  save's description. `savegame_durability.py` runs the production commit,
  recovery and CRC against real files, kills 56 child processes across every
  commit step and staging point, and fails a locked old payload on Windows.
  Every case recovers to one whole save on NTFS, Linux ext4 and the WSL 9p
  mount. Measured costs up to the 512 MiB cap are recorded; the durable commit
  adds about 1 ms on NTFS and 7 ms on ext4. Remaining: macOS APFS (the new
  native test runs there in CI), removable and network filesystems, and any
  power-cut test.
- [ ] **Q4-09 — P2, implementation and qualification: campaign demo recording and
  playback.** A render demo recorded in single-player must survive everything a
  campaign does between its levels and replay as the player saw it. Acceptance:
  one recording across level transitions, save loads, death reloads, difficulty
  restarts and quit-to-menu; recording armed at the title so a campaign records
  from its first frame; no menu, pause or loading-screen frames; playback that
  loads each level (with its loading screen), purges the previous level's media,
  keeps one timeline and offers each level start as a marker; a library entry that
  names the campaign, first level, level count and duration, refuses a demo from
  the other campaign before anything is torn down, and marks an interrupted
  recording as playable to its last complete frame; the HUD and in-world screens
  as the player saw them. Qualify on OpenGL and Vulkan, Windows and Linux, with
  stock and Awakening content and a session long enough to measure seek time and
  file size.
  Progress, 7 November 2026: render demo v11 implements the format and both ends
  ([architecture](../multiview-demos.md#campaign-render-demos-v11-7-november-2026)).
  On the staged Windows GL client with stock content, a recording armed at the
  title spanned airdefense1, a change to airdefense2 and a save load back (3
  segments, 745 frames) and replayed all 745 frames; a death through the restart
  menu suspended the recording until the reload; `disconnect` finalized it; a killed
  recording played to its last complete frame; level markers, cross-level seeks,
  the library entry and the cross-campaign refusal behaved as specified; and
  playback frames matched live captures for the HUD values, icons, crosshair and an
  in-world terminal. Vulkan played the same recordings identically (all 745 frames
  of the three-level demo; the HUD capture matched). `campaign_demo_contract.py`
  pins the format and both ends.
  An Awakening recording across a trench1-to-trench2 transition (406 frames) found
  that render demos could not replay a local sound (music, narration, interface)
  at all; the sound reader now resolves that emitter, and the demo played in full
  and was refused in base Quake 4.
  Render demo v12 (7 November 2026) predicts animated entities' joints from the
  joints last recorded for the same handle and stores only the moved joints'
  residuals, exact on every platform and checksummed
  ([joint prediction](../multiview-demos.md#joint-prediction-v12-7-november-2026)).
  Joints had been half of the compressed file. The same scripted airdefense1 to
  airdefense2 clip (500 frames) shrank from 20.4 MB to 15.4 MB (-24.5%, about
  0.92 MB per second); it replayed all 500 frames on GL and Vulkan with every
  record verified, the three-level v11 demo still played in full, and paused
  frames of the two recordings matched in view and pose.
  Render demo v13 (11 November 2026) records at the frame rate the game is played
  at ([frame-rate recording](../multiview-demos.md#frame-rate-recording-v13-11-november-2026)).
  Recording had held the live game to two tics a frame, 30 Hz, and multiplayer
  render demos, which recorded every frame, played back in slow motion. Every
  gameplay frame now carries its own time and playback paces every demo on frame
  times. Hidden-window GL checks: the game kept its 60 Hz (and a 45 Hz) cap while
  recording, both recordings and the v11 and v12 demos replayed every frame,
  recorded action played at real time at 1x, 2x and 0.5x, and a multiplayer
  recording that `main` played at 0.48x speed played at real time. A review
  of the change also found that playback stopped on a joint checksum when an
  animated entity took a freed handle with the same joint count (v12 too);
  playback now starts a fresh joint history at every raw record, and both
  reproductions play in full.
  Render demo v14 (14 November 2026) replaces the single LZW stream with a
  container of checked blocks
  ([block container](../multiview-demos.md#block-container-keyframes-and-large-files-v14-14-november-2026)).
  Each block carries its own checksums and its place on the timeline and is
  packed in two stages, long-range matches against the last 2 MiB and then
  DEFLATE, on a worker thread. An 82-second, two-level recording at 60 frames a
  second is 56.9 MB where the same stream as LZW is 140.0 MB. A keyframe every
  ten seconds gives each level further ways in, which playback in order skips:
  seeks that took 1.7 to 5.1 s by replay take 0.6 to 1.1 s, and none loads a
  level it does not land in. A recording killed mid-flight plays every frame
  that reached the disk and is listed with its length; one flipped bit costs
  the frames up to the next keyframe (83 of 4,913 in the test) instead of the
  rest of the file; a recording ends itself cleanly before the disk fills or
  at a size limit; and a 2.35 GiB test file opens, lists and seeks beyond the
  2 GiB mark, where no demo could be opened before. Effects that playback
  learns of late are now shown in full flow rather than from their opening
  burst. A native test runs the container without the engine (2,264
  truncations, 400 bit flips, hostile payloads), and the v11 to v13 recordings
  still play every frame on OpenGL and Vulkan.
  Remaining: Vulkan recording, Linux and macOS, a session that is really hours
  long (the 2 GiB check used a synthetic file), a multiplayer recording in the
  block container, a listening pass (every run was silent), a smaller exact
  coding of animated entities' joints, which are now most of a recording, the
  retained HUD's masked groups, which replay without their masks, and local
  sounds already playing when a segment starts.
