# Rigid-body and ragdoll physics

> **Development status:** This document describes the current source tree and its evidence, not the contents of the latest available 0.15.0 package. The 0.14.0 release was withdrawn. See [release status](../../user/release-status.md).

Part of the [openQ4 development roadmap](../roadmap.md), which carries the summary and the open-task list. This document holds the full checkpoints, acceptance conditions and evidence; update both together, as [maintaining the roadmap](maintaining.md) describes.

Sources: `src/game/physics/` (`Physics_RigidBody`,
`Physics_AF`, `Clip`), `src/game/AF.cpp`, `src/game/AFEntity.cpp`, the `af_*` and
`rb_*` CVars in `gamesys/SysCvar.cpp`.

Requested 3 November 2026. The legacy simulation integrates rigid bodies with a
plain Euler step and solves articulated figures with an LCP per frame, without
contact persistence, warm starting, island sleeping or continuous collision. The
enhanced mode replaces that with a more stable and more realistic simulation that
is also cheaper to run. Every item honors three product rules:

1. **One option.** A single archived CVar, `g_enhancedPhysics` (default `0`
   until PHYS-06 promotes it), with one localized Settings row, turns the whole
   enhancement on. There are no separate player-facing sub-options; any tuning
   CVars are cheat-protected developer controls. `0` runs the legacy code path
   unchanged: the same code, results and save bytes as before this work, which
   a deterministic replay against the pre-change binary proves.
2. **Highly optimized.** On the declared reference workloads, enhanced mode costs
   no more aggregate physics CPU time than legacy, and its worst frame is no
   worse. Any exception is declared with its bound before promotion, never
   discovered afterwards.
3. **No behavior breakage.** Damage, splash and death pushes deliver the same
   momentum as legacy. Ragdolls must never fly across the map from a light hit,
   explode from interpenetration, jitter at rest or gain energy during contact
   resolution. Scripted set pieces, progression and authored AF/entity defs keep
   working unmodified with stock assets.

## PHYS completion checkpoints

**Estimate: 90%; 3/6 tasks closed (17 November 2026).** PHYS-01, PHYS-04 and
PHYS-05 are closed. The enhanced solver is implemented behind
`g_enhancedPhysics` (default `0`) with its Settings row, telemetry, workloads
and harnesses, and legacy mode still replays the pre-solver binary's workload
digests exactly.

The third round (16 November) ended with the same build passing on Windows
and failing three checks on Linux. The fourth (17 November) found that
neither was the enhanced solver. **The Linux and macOS builds of idlib
compiled approximate square roots and trigonometry (`_FAST_MATH`) where
Windows compiles the exact ones.** A one-unit difference in the last place of
an animation quaternion moved the right knee joint by 5e-7, which flipped the
frame the ragdoll's thigh bone gets at load by a quarter turn, which pointed
the knee's limit sideways against every pose a map stores: placed ragdolls
blew apart at up to 1,600 units/s when a level started, in legacy mode too.
`_FAST_MATH` is now off everywhere and a CI test holds it off. The third
failure, a rocket splash on resting corpses, was the test's staging: each
mode had killed and settled its own corpses, and enhanced ones lay closer to
the blast. The envelope now hits both modes from one saved scene. With both
changes the three Linux checks pass, and the rigid-body stack workloads
produce the same state digests on Linux and Windows in both modes.

**What keeps PHYS-02 and PHYS-03 open is processor time.** With the map's own
ragdolls at rest enhanced costs more than legacy on two of the five
single-player workloads on each platform: 3 % and 24 % on Windows, 65 % and
34 % on Linux (2 to 54 ms over a workload), and less or the same on the
others (75 % less on the sloped stacks). Bounds that would cover the third
round's figures are written into the [physics reference's
budgets](../physics-reference.md#budgets-and-tolerances) as proposed exceptions
for the project owner; they are not accepted, and the Linux ragdoll figure has
since grown past its proposed bound. **The default stays `0`.** The user asked
for the round to be wrapped up before the full Linux pass had been repeated on
the corrected build, so that repeat is open too. Each open point is in the
[physics reference](../physics-reference.md#known-defects-and-what-was-tried);
the evidence is in [its Evidence section](../physics-reference.md#evidence).

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PHYS-01 — Closed (16 November 2026) | Contract recorded: one archived option with a localized Settings row on both interfaces (12 languages), committed at map load, servers publish `si_enhancedPhysics`. Legacy CPU distributions on the reference workloads with a per-frame noise floor, the legacy impulse envelope per damage path, and the budgets and tolerances (pooled stagings, the joint-stretch rule) in the [physics reference](../physics-reference.md). `physics_defects.py` stages all seven defect classes in stock maps in both modes: legacy shows resting jitter (1,767 sleeps and 1,757 wakes on the sloped stacks) and joint stretch (85 units, visible for 42 frames); twitching, sliding corpses, limbs stuck in walls and tunnelling up to 9,000 units/s did not reproduce as legacy defects and are recorded as such. | None. New repros belong to the item whose gate they test. |
| PHYS-02 — Partial | Semi-implicit rigid bodies with persistent warm-started contacts, sleeping after a ten-step quiet window and selective sweeps. Contact gaps come exactly from the collision model's contact features. Friction is calibrated against legacy on flat-floor shoves (three times the authored contact friction); impacts are frictionless and rebound by the body's bouncyness, on a contact the body already had only against fixed geometry. A body that has not moved since it was created rests by the legacy test, so placed pickups stay put (Network 1, Core 2 and Storage 2). Legacy replay identical. Native test: no energy gain, settled stacks, no tunnelling through a 2-unit wall, impacts slide and rebound; no tunnelling in 18 map launches. Blasted and shoved crates and barrels pass every class on the crater and on a flat floor (on Linux too, on the third round's build); shoves of 4,000 to 40,000 on a flat floor end 0.7x to 1.2x as far as legacy's. From 17 November the stack workloads give the same state digests and step counts on Linux and Windows in both modes. CPU with the map's own ragdolls at rest: 75 to 78 % below legacy on the sloped stacks on both platforms (1,667 wakes against 11). Stills of the stacks reviewed side by side. | CPU budget: `sp-flatstacks` costs 24 % (2.8 ms) more than legacy on Windows and 34 % (4.1 ms) on Linux, because legacy rests a placed stack on its first step (164 moving steps against 425 on both platforms); `sp-explosion` costs 3 % (2.2 ms) more on Windows with a first-step frame 0.9 ms worse, and the same as legacy on Linux. Either fix these or have the proposed exceptions accepted. Visible inside the gates: a body knocked loose on the crater's slope travels about half as far as legacy's, and which sloped stack survives a knock differs. A windowed review in motion. |
| PHYS-03 — Partial | Warm-started PGS on the legacy constraint matrix with an exact-LCP fallback (0.6 ms of a 58 ms workload), bounded recovery, quiet-figure sleeping, death-pose velocity inheritance, an energy guard that keeps the figure's momentum, frictionless impacts and no figure bounce (as legacy). Round two: joints pulled apart close by position only through the tree solve, the surface that stops a body joins its contacts, and position-only motion is solved against every contact and swept on its own. Round three: exact contact gaps, so an edge-on-edge contact acts at the ledge and not at the limb's end; bodies a map places inside static geometry are not pushed out of it; a slow body is swept along a two-unit chord every eight steps. All seven defect repros pass on Windows: joints 37 units apart for 22 frames after a Dark Matter splash against legacy's 85 for 42; no joint pierced in 18 corpses killed against a wall; the placed marine lying across a ledge edge sinks 1.0 unit with no joint pierced (7.9 units and two joints before). On Linux, on the build with exact math, the three repros that were repeated pass with Windows's numbers: the placed marine sinks 1.0 unit and stays on its ledge, joints are 33 units apart for 12 frames against legacy's 58 for 28, and the sloped stacks sleep 22 times and wake 11 against 1,768 and 1,757. Windows ragdoll CPU 15 % below legacy on the noise floor. Stills of ragdolls at play distance reviewed side by side. | CPU budget on Linux x64: `sp-ragdolls` costs 65 % (54 ms) more than legacy on the build with exact math. The three staged corpses take 534 moving steps to settle against legacy's 336 there, and 340 against 332 on Windows; why enhanced settles so differently on the two platforms when legacy no longer does is not found. The `mp-frags` bot round cost 24 % more than legacy on Linux before the math fix and was not repeated after it. The other four defect repros were not repeated on Linux after the fix. A windowed review in motion. |
| PHYS-04 — Closed (17 November 2026) | Impulse guard and telemetry. `physics_envelope.py`, both modes hit from one saved scene, passes momentum and all ten hit classes on Strogg marine corpses (rocket and grenade splash median 141 / 110 units, Dark Matter splash 211 / 183, largest 526 / 525) and, each mode from its own start and judged on the bodies the blast reached, on The Awakening's `m01_stranarus_trench2`; crates and barrels pass all nine classes on Air Defense 1's crater and on Hangar Perimeter's flat floor, and six flat-floor shoves; multiplayer player corpses pass ten of eleven classes at three repeats and the eleventh at six (a still-falling class decided by which mode draws a spawn point where the corpse tumbles down the map). `physics_coverage.py` passes all nine cases: Air Defense 1's six hanging lights, Putra's 21 and client debris. `physics_campaign.py`: the 31-stage stock campaign chain completes in both modes on the retail packs (62 of 62 loads, a save and a load on every map, no errors, 1,675 bodies, 11 pierced joints after settling in each mode) and six scripted set pieces match legacy. The three checks that failed on Linux on 16 November pass there on the build with exact math: the placed marine stays on its ledge (sinks 1.0 unit; legacy 0), the rocket splash on resting corpses reads 150 / 125 units at the median and the Dark Matter splash 222 / 293, and Putra's lights stretch 1.3 units against 0.8, as on Windows. | None open. Recorded limits: the debris sample is one piece; vehicles keep the legacy step by design and were exercised only by the chain; the multiplayer scene has to run on an otherwise idle machine and was last run on the third round's build; on Linux only the three failed checks have run since the math fix (PHYS-06). |
| PHYS-05 — Closed (16 November 2026) | `physics_integration.py` passes all seven checks on Windows x64 and Linux x64: saves load across modes both ways and in their own mode; clients follow a listen server's mode both ways; an MVD recorded on an enhanced server plays to its end in enhanced mode on a legacy client; a legacy client follows an enhanced dedicated server. A Linux x64 dedicated server and an AArch64 one under emulation run a seven-bot round in both modes without a renderer and without errors. The campaign chain saves and loads on all 31 stock maps in each mode. `presentation_look_runtime.py` at 240 Hz passes ragdoll, debris and death-camera interpolation in both modes (97-100 % of posed figure frames blended between steps in enhanced, 94-96 % in legacy, on the third round's build); both steps still run once per game tic. The first run found offline MVD playback failing in 0.14.1 (`spawn_entnum 4095 out of range`), fixed in `RegisterEntity`. | None. A physical 240/360 Hz display remains HF-07/HF-08's gate, not this item's. |
| PHYS-06 — Partial | Reference workloads repeated in both modes on Windows x64 (five runs, per-frame noise floor, third round's build) and Linux x64 (three runs, on the build with exact math), with the map's own ragdolls at rest, with CPU distributions, worst frames, step counts and failures recorded; the solver test passes on six x64 and AArch64 builds, and an AArch64 dedicated server ran the bot round in both modes under `qemu-aarch64` (third round). The envelope, defect, coverage, set-piece and campaign harnesses ran on Windows on current sources and the retail packs. The fourth round found and removed the cause of every Linux-only failure (approximate math in the Linux and macOS builds of idlib). Stills of combat, explosions and stacks were reviewed side by side. **Decision, 17 November 2026: `g_enhancedPhysics` stays `0`**, because the CPU budget is missed on two workloads per platform and no windowed review in motion has been made. `0` remains the supported fallback, an upgraded profile keeps its saved choice, and the [capability matrix](../engine-capability-matrix.md), user guide and release notes record the decision. | Repeat the decision once PHYS-02 and PHYS-03 close, and accept or reject the proposed CPU exceptions. In-game, windowed visual checks of combat, explosions and set pieces in motion (every round so far reviewed stills). Repeat the full Linux pass on the build with exact math: only the rested CPU workloads and three targeted checks ran before the round was wrapped up. Re-measure the Windows CPU tables and the campaign walk's timings on current sources (the walk's timings of 17 November were taken on an oversubscribed machine and are not usable). macOS and Android after the math change. ARM64 beyond an emulated dedicated server. |

## PHYS task evidence and acceptance

- [x] **PHYS-01 — P2, investigation and decision: legacy baseline and enhanced
  contract.** Measure legacy rigid-body and AF costs (`af_showTimings`,
  `rb_showTimings`, the CPU sampler) on fixed workloads: a combat-heavy SP scene
  with several ragdolls, an explosion clearing moveables and debris, an MP
  frag-heavy round with bots, and a scripted AF set piece. Inventory reproduced
  legacy defects (resting jitter, limbs stuck in or through walls, tunnelling of
  small fast bodies, joint stretching, sliding corpses, endless twitching) with
  saves or repros. Record the momentum each damage path applies today (direct
  hit, splash, death push, melee, vehicle impact, `g_corpseSink`) as the
  behavior envelope PHYS-04 must keep. Declare the per-workload CPU budgets,
  replay tolerance and the CVar/UI/localization contract. Close when the
  baseline and budgets are recorded in a physics reference doc.
- [ ] **PHYS-02 — P2, implementation: enhanced rigid bodies.** Behind
  `g_enhancedPhysics 1`: a semi-implicit integrator, persistent contact
  manifolds with warm-started impulse solving, rolling/spinning friction,
  stable resting stacks, island-based sleeping with a correct wake on any
  touch, push or script move, and swept collision only for small fast bodies
  that would otherwise tunnel. Share one implementation between the SP and MP
  game trees. Gate on the PHYS-01 rigid-body workloads meeting their CPU
  budgets, no tunnelling in the defect repros and no energy gain in resting or
  stacked cases.
- [ ] **PHYS-03 — P2, implementation: enhanced ragdolls and articulated
  figures.** Behind the same switch: a warm-started iterative constraint solver
  for AFs, stable cone/twist joint limits that cannot explode when violated,
  bounded penetration recovery that removes overlap without adding velocity,
  self-collision where the AF def asks for it, and settling to sleep. At death,
  the ragdoll inherits the animated pose's actual joint velocities instead of
  starting from rest plus an impulse, so bodies fall naturally from their
  motion. Keep reading stock AF defs as authored: masses, limits and contact
  friction keep their meaning, with no replacement assets. Gate on the PHYS-01
  ragdoll workloads meeting their CPU budgets and the defect repros resolved.
- [x] **PHYS-04 — P1 for promotion, qualification: behavior preservation and
  the impulse guard.** Prove enhanced mode keeps the PHYS-01 envelope. Every
  external impulse delivers the same linear momentum as legacy, distributed
  over the bodies it hits by their masses. A per-hit velocity change is
  bounded relative to the struck body's mass and the legacy result. The
  solver may never raise a body's kinetic energy except through a declared
  external force. An executable test drives light hits (machinegun, melee,
  small splash, weak vehicle bumps) into resting and falling corpses and
  fails if any body leaves the legacy displacement envelope. Heavy hits
  (rockets, grenades, Dark Matter Gun, gibbing thresholds) stay within the
  declared tolerance. A runtime telemetry counter records clamps and peak
  body speeds. Cover AI ragdolls, player corpses in MP, hanging and
  constrained bodies, moveables, debris, and Awakening `q4xbase` content.
  Scripted AF set pieces, vehicles and trigger-driven moveables must complete
  their progression in the Q4-02 campaign chain with the switch on.
- [x] **PHYS-05 — P1 for promotion, integration: saves, multiplayer, demos and
  presentation.** Saves load in either mode and survive switching between
  them. Enhanced-only state is either rebuilt on load or written in a
  versioned block that legacy reads ignore, coordinated with Q4-05/Q4-06. In
  multiplayer the server's value governs both networked physics and
  client-local corpses (published in serverinfo), so all peers and MVD
  playback simulate the same mode. A client's own setting never changes
  authoritative results, and changing it takes effect at map load. Active
  ragdoll and debris interpolation (HF) keeps working with the new solver's
  sample cadence. Dedicated servers run the same mode without effect or
  renderer dependencies.
- [ ] **PHYS-06 — P2, qualification and decision: promotion.** Repeat the
  PHYS-01 workloads with the switch on and off on Windows x64 and Linux x64,
  plus one ARM64 preview target, and record CPU distributions, worst frames and
  failures. Run the PHYS-04 envelope tests and in-game, windowed visual checks of
  combat, explosions and set pieces. Decide whether `g_enhancedPhysics`
  defaults to `1` for fresh profiles. Upgraded profiles keep a saved explicit
  choice, and `0` remains a supported fallback. Update the capability matrix
  and release notes with the decision.
