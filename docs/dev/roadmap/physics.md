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

**Estimate: 90%; 2/6 tasks closed (29 November 2026).** PHYS-01 and PHYS-05
are closed. The enhanced solver is implemented behind `g_enhancedPhysics`
(default `0`) with its Settings row, telemetry, workloads and harnesses, and
legacy mode still replays the workload digests of the build before each round
exactly.

**The fifth round (29 November) audited the solver itself and corrected it.**
Earlier rounds had tuned behaviour on top of errors in the enhanced step: a
rigid body lost five sixths of its spin on every step, a body struck by a
heavier one could leave with several times the energy that hit it, the bottom
of a stack had no friction, a crate could sink into the one it stood on (the
flat-floor stacks had never been read by position), and a ragdoll limb lying
on a joint limit kept its whole figure awake. Each was confirmed in a trace
and fixed; the list, the traces and the measurements are in the
[physics reference](../physics-reference.md#fifth-round-an-audit-of-the-solver-29-november).

**Processor time is no longer what keeps the work open.** With the map's own
ragdolls at rest, enhanced now costs no more than legacy in total on any of
the five single-player workloads on Windows x64 (the same on the ragdolls, 16
to 56 % less on the other four) or on Linux x64 (5 % less on the ragdolls,
which cost 65 % more after the fourth round, and 15 to 55 % less on the
others). What is left of the budget is the worst-frame rule: the frame in
which a workload's bodies take their first step is 0.14 and 0.28 ms above
legacy's on two workloads on Windows and 0.03 and 0.08 ms on two on Linux.

**What is open.** The light-hit class that failed after the round (a weak
bump on a resting corpse with a limb under another corpse) passes: the
follow-up fixed what showed (a knee pulled 12 units apart for half a second:
a kept contact with another entity that can move now follows it), and on 30
November 2026 the project owner widened the light classes' speed bound for
what was left (one body at 70 units/s six frames after the bump, legacy 31,
no joint visibly apart). PHYS-04 still needs the multiplayer and Awakening
scenes repeated on the round's solver. The worst-frame rule above. A person's review in motion:
side-by-side clips of four scenes were recorded for it. The default decision.
**The default stays `0`.** Each open point is in the
[physics reference](../physics-reference.md#known-defects-and-what-was-tried).

| Task / state | Completed points and evidence | Remaining completion subpoints |
| --- | --- | --- |
| PHYS-01 — Closed (16 November 2026) | Contract recorded: one archived option with a localized Settings row on both interfaces (12 languages), committed at map load, servers publish `si_enhancedPhysics`. Legacy CPU distributions on the reference workloads with a per-frame noise floor, the legacy impulse envelope per damage path, and the budgets and tolerances (pooled stagings, the joint-stretch rule) in the [physics reference](../physics-reference.md). `physics_defects.py` stages all seven defect classes in stock maps in both modes: legacy shows resting jitter (1,767 sleeps and 1,757 wakes on the sloped stacks) and joint stretch (85 units, visible for 42 frames); twitching, sliding corpses, limbs stuck in walls and tunnelling up to 9,000 units/s did not reproduce as legacy defects and are recorded as such. | None. New repros belong to the item whose gate they test. |
| PHYS-02 — Partial | Semi-implicit rigid bodies with persistent warm-started contacts, sleeping after a ten-step quiet window and selective sweeps. Contact gaps come exactly from the collision model's contact features. Friction is calibrated against legacy on flat-floor shoves (three times the authored contact friction); impacts are frictionless and rebound by the body's bouncyness, on a contact the body already had only against fixed geometry. A body that has not moved since it was created rests by the legacy test, so placed pickups stay put (Network 1, Core 2 and Storage 2). Legacy replay identical. Native test: no energy gain, settled stacks, no tunnelling through a 2-unit wall, impacts slide and rebound; no tunnelling in 18 map launches. Blasted and shoved crates and barrels pass every class on the crater and on a flat floor (on Linux too, on the third round's build); shoves of 4,000 to 40,000 on a flat floor end 0.7x to 1.2x as far as legacy's. From 17 November the stack workloads give the same state digests and step counts on Linux and Windows in both modes. CPU with the map's own ragdolls at rest: 75 to 78 % below legacy on the sloped stacks on both platforms (1,667 wakes against 11). Stills of the stacks reviewed side by side. Fifth round (29 November): bodies keep their spin; a contact with a body that can give way is a two-body row and one with a backed body passes the load on; a load is not an impact; loaded kept contacts do not expire and overlap is pushed out to a small gap, so the flat-floor stacks stand where legacy's do (new `standing-stacks` repro); a contact is never left to neither body; quiet islands rest early; a turn is swept only when the turned pose is blocked. Every crate and barrel envelope class passes on the crater and on the flat floor (shoves 0.82x to 1.36x of legacy's travel), all eight defect repros pass on Windows and Linux, and the stack workloads count the same steps on both. CPU totals, Windows floors: `sp-explosion` 43.6 ms against 98.2, `sp-stacks` 62.7 against 114.6, `sp-flatstacks` 7.0 against 11.0, `sp-setpiece` 8.0 against 9.6. |  Worst frame: `sp-explosion` 1.97 ms against 1.70 and `sp-stacks` 0.83 against 0.69 on Windows, the frame in which the staged bodies take their first step; fix it or have an exception of 0.3 ms accepted. Visible inside the gates: a bumped stack on the crater's slope topples where legacy's stands, and a body knocked loose there travels about half as far as legacy's at the median after a rocket splash. A person's review in motion (clips recorded). |
| PHYS-03 — Partial | Warm-started PGS on the legacy constraint matrix with an exact-LCP fallback (0.6 ms of a 58 ms workload), bounded recovery, quiet-figure sleeping, death-pose velocity inheritance, an energy guard that keeps the figure's momentum, frictionless impacts and no figure bounce (as legacy). Round two: joints pulled apart close by position only through the tree solve, the surface that stops a body joins its contacts, and position-only motion is solved against every contact and swept on its own. Round three: exact contact gaps, so an edge-on-edge contact acts at the ledge and not at the limb's end; bodies a map places inside static geometry are not pushed out of it; a slow body is swept along a two-unit chord every eight steps. All seven defect repros pass on Windows: joints 37 units apart for 22 frames after a Dark Matter splash against legacy's 85 for 42; no joint pierced in 18 corpses killed against a wall; the placed marine lying across a ledge edge sinks 1.0 unit with no joint pierced (7.9 units and two joints before). On Linux, on the build with exact math, the three repros that were repeated pass with Windows's numbers: the placed marine sinks 1.0 unit and stays on its ledge, joints are 33 units apart for 12 frames against legacy's 58 for 28, and the sloped stacks sleep 22 times and wake 11 against 1,768 and 1,757. Windows ragdoll CPU 15 % below legacy on the noise floor. Stills of ragdolls at play distance reviewed side by side. Fifth round (29 November): a figure is quiet when no body of it has gone anywhere between poses ten steps apart (a limb chattering on a joint limit no longer keeps it awake: 190 steps to rest where it took 268), at quiet speeds of 8 units/s and 0.4 rad/s; loaded kept contacts do not expire; a failed exact solve keeps the iterative result; the energy guard stands aside while a master moves the figure; the impulse guard counts a body's hits over the frame; a result that is not finite puts the figure to rest. All eight defect repros and all nine coverage cases pass on Windows and Linux; ragdoll CPU on the floor is 68.5 ms against legacy's 68.9 on Windows (387 figure steps against 333) and 74.8 against 78.6 on Linux (423 against 382). |  A corpse still creeps at 3 to 5 units/s for a few seconds while limbs lie on joint limits (position-only recovery is not resisted by friction). A limb wedged in a corner of static geometry can be stopped by the same surface step after step for up to two seconds, with a joint 20 to 25 units apart (seen on Linux after a Dark Matter splash in two discarded builds of the 29 November follow-up; the fault is older than the follow-up and nothing prevents it). The bumped corpse's fastest body still moves at 70 units/s against legacy's 31 (inside the bound the project owner widened on 30 November 2026; its stretched joint is fixed: a kept contact with another entity that can move now follows it). A person's review in motion (clips recorded). |
| PHYS-04 — Partial (closed 17 November 2026, reopened 29 November 2026) | Impulse guard and telemetry. `physics_envelope.py`, both modes hit from one saved scene, passes momentum and all ten hit classes on Strogg marine corpses (rocket and grenade splash median 141 / 110 units, Dark Matter splash 211 / 183, largest 526 / 525) and, each mode from its own start and judged on the bodies the blast reached, on The Awakening's `m01_stranarus_trench2`; crates and barrels pass all nine classes on Air Defense 1's crater and on Hangar Perimeter's flat floor, and six flat-floor shoves; multiplayer player corpses pass ten of eleven classes at three repeats and the eleventh at six (a still-falling class decided by which mode draws a spawn point where the corpse tumbles down the map). `physics_coverage.py` passes all nine cases: Air Defense 1's six hanging lights, Putra's 21 and client debris. `physics_campaign.py`: the 31-stage stock campaign chain completes in both modes on the retail packs (62 of 62 loads, a save and a load on every map, no errors, 1,675 bodies, 11 pierced joints after settling in each mode) and six scripted set pieces match legacy. The three checks that failed on Linux on 16 November pass there on the build with exact math: the placed marine stays on its ledge (sinks 1.0 unit; legacy 0), the rocket splash on resting corpses reads 150 / 125 units at the median and the Dark Matter splash 222 / 293, and Putra's lights stretch 1.3 units against 0.8, as on Windows. Fifth round (29 November), on current sources and the corrected solver: momentum and nine of ten hit classes pass on Strogg marine corpses (rocket and grenade splash median 166 units against legacy's 139, Dark Matter 212 against 196), every crate and barrel class passes on the crater and the flat floor, and all nine coverage cases and all seven integration checks pass. Follow-up (29 November): the stretched joint of `vehicle-bump` is fixed (a corpse's lower leg lay under another corpse and had no contact row against it once the first stop woke that corpse; a kept contact with another entity that can move now follows it): 5 units against legacy's 7 and never visibly apart, where it was 12 units for 26 frames. Every other class reads as before the follow-up (rocket and grenade splash median 166 units against 139, Dark Matter 212 against 196), because contacts with the world, static entities and a figure's own bodies are unchanged. The Strogg envelope, the defect repros, the coverage cases, the integration checks and the campaign chain were repeated on that build on Windows, and on Linux x64 from the common start, where all eleven envelope classes pass. |  Repeat the multiplayer and Awakening scenes on the fifth round's solver; they last ran on the fourth round's. `vehicle-bump` passes since 30 November 2026: the project owner widened the light classes' speed bound from legacy's peak x 1.25 + 24 units/s to + 40 for the one body that moves at 70 units/s six frames after the bump (legacy 31; the exact solver and 100 iterations both leave 56, and neither is affordable or clean, see the [follow-up](../physics-reference.md#follow-up-a-limb-under-another-body)). |
| PHYS-05 — Closed (16 November 2026) | `physics_integration.py` passes all seven checks on Windows x64 and Linux x64: saves load across modes both ways and in their own mode; clients follow a listen server's mode both ways; an MVD recorded on an enhanced server plays to its end in enhanced mode on a legacy client; a legacy client follows an enhanced dedicated server. A Linux x64 dedicated server and an AArch64 one under emulation run a seven-bot round in both modes without a renderer and without errors. The campaign chain saves and loads on all 31 stock maps in each mode. `presentation_look_runtime.py` at 240 Hz passes ragdoll, debris and death-camera interpolation in both modes (97-100 % of posed figure frames blended between steps in enhanced, 94-96 % in legacy, on the third round's build); both steps still run once per game tic. The first run found offline MVD playback failing in 0.14.1 (`spawn_entnum 4095 out of range`), fixed in `RegisterEntity`. | None. A physical 240/360 Hz display remains HF-07/HF-08's gate, not this item's. |
| PHYS-06 — Partial | Reference workloads repeated in both modes on Windows x64 (five runs, per-frame noise floor, third round's build) and Linux x64 (three runs, on the build with exact math), with the map's own ragdolls at rest, with CPU distributions, worst frames, step counts and failures recorded; the solver test passes on six x64 and AArch64 builds, and an AArch64 dedicated server ran the bot round in both modes under `qemu-aarch64` (third round). The envelope, defect, coverage, set-piece and campaign harnesses ran on Windows on current sources and the retail packs. The fourth round found and removed the cause of every Linux-only failure (approximate math in the Linux and macOS builds of idlib). Stills of combat, explosions and stacks were reviewed side by side. **Decision, 17 November 2026: `g_enhancedPhysics` stays `0`**, because the CPU budget is missed on two workloads per platform and no windowed review in motion has been made. `0` remains the supported fallback, an upgraded profile keeps its saved choice, and the [capability matrix](../engine-capability-matrix.md), user guide and release notes record the decision. Fifth round (29 November): the Windows CPU tables were re-measured on current sources (five runs, floors) and the Linux x64 pass was repeated on the corrected solver: defects, coverage, envelope, integration and the CPU workloads. The 31-stage stock campaign chain completes in both modes on the retail packs (62 of 62 loads, a save and a load on every map, no errors, 1,675 bodies, 11 pierced joints after settling in each mode; 263 ms of physics over the walk against legacy's 1,299) and four scripted set pieces match legacy. Side-by-side `recordVideo` clips of four staged scenes in both modes were recorded for the review in motion and read frame by frame. **Decision, 29 November 2026: `g_enhancedPhysics` stays `0`**, because one envelope class fails, the worst-frame rule is missed on two workloads and the review in motion is the project owner's to make. |  The project owner's review of the recorded clips or of play, and the default decision after PHYS-02, PHYS-03 and PHYS-04 close. Accept or reject the 0.3 ms worst-frame exception. macOS and Android after the math change. ARM64 beyond an emulated dedicated server. |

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
- [ ] **PHYS-04 — P1 for promotion, qualification: behavior preservation and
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
