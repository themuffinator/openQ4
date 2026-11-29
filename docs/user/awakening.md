# Quake 4: The Awakening on openQ4

> This guide matches openQ4 0.15.0. Anything new in 0.15.0 is marked **New in 0.15.0**. See [release status](release-status.md) for what each download includes.

The Awakening is the Quake 4 expansion Raven Software and Ritual Entertainment never released. Justin Marshall recovered and published its alpha. openQ4 plays its single-player campaign from your own copy of that content, using openQ4's own engine and game code: it never loads the expansion's leaked game DLL, and openQ4 ships none of the expansion's files. Where the alpha left something unfinished, such as the chaingun turret's skin, openQ4 adds its own art instead.

The Awakening is built from unfinished alpha content. All 13 maps load, play and save, from the trenches of Stranarus to the Valkaryne's lair, but complete start-to-finish playthroughs are still being tested, and some sounds, effects, models and voice-over are missing from the content itself (see [Known issues in the alpha](#known-issues-in-the-alpha)).

## Install and play

1. Put the expansion's `q4xbase` folder next to Quake 4's `q4base` folder, or point openQ4 at it with `fs_awakeningpath`. [Campaigns](campaigns.md#install-the-awakening) has the full steps and what to do if the campaign stays unavailable.
2. Open **Single Player → Campaign**, choose **The Awakening**, then **New Game** or **Chapters**.

The Awakening keeps its saves and settings apart from Quake 4's, in the `q4xbase` folder inside openQ4's save folder. Returning to Quake 4, Arena or multiplayer removes the expansion's files, so its changes never leak into them. Multiplayer is not part of this integration and always runs on stock Quake 4 content; a server can still sell by the expansion's buying rules (see [Buying in multiplayer](buying.md)).

The campaign works with openQ4's other features; in VR, for example, you sit in the expansion's turrets and ride its speeder bike.

**New in 0.15.0:** mods can play over The Awakening, and a mod's `mod.json` can tie it to one campaign. See [Mods and The Awakening](campaigns.md#mods-and-the-awakening).

### Saves and updates

You can save and load on every campaign map. The expansion's marines have up to 540 animations, more than openQ4's saves used to allow, so a game saved on the prison level (m04) never loaded; it does now.

Many of the fixes below correct the maps' mission scripts, and a saved game keeps the scripts it was made with. A save made with an older openQ4 version therefore keeps that version's mission flow, and an old save of the opening level (m01) may need a fresh start of the map. Start a map afresh to get its script fixes. Fixes in openQ4's own code, such as AI behaviour and the prison alarm's sound, apply to old saves too.

## What openQ4 rebuilt

Every new monster, weapon and vehicle is rebuilt in openQ4's game code, down to the details the levels rely on:

| Element | Where | What it does |
|---|---|---|
| Fire vents | m01, m01 part 2, m02, m03, m04 | Burn whoever touches them. Only the freeze gun puts them out, dimming their firelight as they shrink. |
| Walker | m01, m01 part 2, m06 invasion | A marine walker on your side; it fights the Strogg with its cannon and rockets. |
| Retch | m01 part 2, m02, m04, m05, m08 | Boosts a Strogg ally's damage or defence with a beam, fires lightning and dodges. |
| Tank | m02, m04, m08, m09 | Railgun, machine gun and shoulder rockets behind armour. Break its launcher to stop the rockets and its chest plate to reach its heart, which takes six times the damage. |
| Pain Lord | m05 | A boss who works a marine-processing machine. Two half-processed marines on his back shield him; he is stunned at two thirds and one third of his health, and enraged when the marines are torn off. If he finishes his third processing, Strauss dies and the mission fails. |
| Valkaryne | m08 (set piece), m09 | Docked on her platform she is untouchable and fires twin-railgun, grenade and death-ray volleys, with a ground shockwave for anyone standing against her; on foot she turns to face you, uses her railguns, grenades, rockets and claws, leaps at you and sidesteps your fire. In both stances she charges for four seconds and looses a blast wave of bolts across her front. |
| Goob gun | m02 on | Its globs burn what they hit and burst into six smaller globs. Its flamethrower mod adds a short-range alternate fire. |
| Freeze gun | player arsenal | Chills enemies until they slow, freezes them solid as they die, and shatters them. Ammo regeneration needs the regeneration powerup. |
| Spike gun | player arsenal | Spikes stick where they land, stay in the enemies they kill and pin the bodies to the wall behind. Its scope mod fires explosive spikes. |
| Turrets | m01, m01 part 2, m04, m05 | Tighten their aim the longer they fire and pause before firing again; security cameras sweep. |
| Speeder bike | m06 invasion, the three m07 races | Hover bike with a gun and a boost on the crouch key. |
| Dropship and MCC cannons | m03, m06 invasion | A pulse cannon that overheats, and a missile launcher whose rockets lock on and home. |
| Scripted battles | m03, m04, m06, m07, m09 | Set pieces name the only enemies each fighter may attack (`onlyTarget`), so scripted battles stay on script. |

- **Enemies.** Elite grunts pull you in with a gravity well, elite gunners spray their fire, and tactical elites throw grenades. The Tank scatters its rockets once its launcher smokes and loses them when either armoured part breaks. Space flyers (m03) climb, dive and bank along their attack runs instead of turning to face you, and the fighters of m03 and m06 bank into their turns.
- **Weapons.** The goob gun's flamethrower shows its flame, and your character holds its pose. Spikes knock bodies back towards the wall they pin them to and keep their orientation in flight.
- **Freeze and support effects.** Frozen enemies resume their shatter countdown after loading. Freeze hits respect boss invulnerability and work on enemies with one health point left. Thawing keeps the Pain Lord's enraged speed, and Retch boosts and ice work together without stacking or cancelling each other.
- **Cockpit targeting.** Missile locks need a visible target in range. A distant enemy near the crosshair no longer blocks a valid closer target, and rockets and target markers aim correctly at large enemies.
- **Vehicles.** The dropship and MCC cannons protect their gunner, recentre when you leave and freeze during m03's scripted ammo jam. The pulse cannon's barrels kick back with every shot and fold away while the missiles are selected; the cannon keeps cooling and the launcher keeps reloading while you use the other weapon. The speeder bike turns, grips and hovers as built: it holds a steady turn, reaches racing speed and keeps itself off walls and tunnel ceilings. The race tracks' rough edges (m07) slow it, with the damage going to its shield. The races are against the clock: if a lockdown gate closes before you get past, the mission fails.
- **Vehicle HUDs.** The dropship guns (m03) show the ship-status panel under the radio display, with its damage, objective markers, attack warnings and an Exit prompt; the same panel appears on your own HUD while you move about the dropship, and its view cone turns with your view. The MCC cannon (m06) shows the MCC's hull, its gauge turning red at a quarter. The speeder bike (m07) shows your speed, the race clock (red in the last ten seconds) and checkpoints; its prompt names your crouch key while a boost is ready, the screen's edges streak as you boost, and its gauges warn when the hull or shields run low. The crosshair also shows when a marine is too busy to talk.
- **Both interfaces.** These HUDs work in the new interface and in the classic one (`ui_retained 0`). The classic interface also lays out your on-foot HUD like the new one, with the gauges, the 13-weapon strip and pickup messages in the same places, and the HUD Size, Opacity and layout settings apply.

## Fixes to the alpha

The alpha's own code or content kept these from working as designed. openQ4 fixes them:

- **The Valkaryne finale (m09).** Her docking script was never run, so she never took her platform: she wandered harmlessly and could be killed before the Makron sphere, skipping the fight built around it. She now docks behind the sphere's shields and fires death-ray volleys, with about two seconds of warning; the arena's pillars give cover. When the sphere dies she undocks and fights on foot, and her death starts the escape. Her sphere phase also starts during her intro.
- **The beach's death-ray turret (m01 part 2)** is meant to bombard the landing, never you. It no longer turns on you when the turrets beside it, a sound or a hit draw its attention.
- **The Pain Lord's head.** His definition makes headshots count double, but it listed his legs over his whole body, so in the alpha every headshot counted as a leg hit (three quarters damage). Headshots now count.
- **The Retch** asks for navigation data that two levels lack (Trianfac and Stranarus Trench part 2), so four of them could never move. They now walk.
- **Fire passages (m01, m02).** Freezing a vent removes its invisible barrier and puts its light out fully. Burning vents let you through while dealing their intended touch damage, and saves restore the right state.
- **Trianfac's generator defence (m02).** Repair bots attach to their own stations, and Tak waits until all six are destroyed before finishing the sabotage. The destroy-generator objective appears before the explosion and completes after it. The extraction dropship finishes landing, and defeating the Tank completes the Nexus objective.
- **Falcon defence (m03).** Both turrets show their own cannon heat, weapon selection and missile status, and keep their aiming reticle visible. The ship diagram matches between the guns and on foot. Repairs restore hull health and clear repaired sections, and the engine repair completes once. Ship state survives switching guns, saving and loading. Missile volleys fire the charge shown on the cockpit display, from one to five rockets, and an empty magazine must reload before firing again. **New in 0.15.0:** each wave ends once you have shot down enough of its ships yourself. Earlier versions never counted your kills, so the waves kept coming until the Falcon was destroyed.
- **The prison (m04).** Reinforcements land in the correct upper or lower cellblock, the maintenance bot uses its own workstations, and the bridge ambush works. Cellblock attackers switch to combat before reaching the marines' occupied cover. The security override completes once, keeping the alarm off and the shutters in place, and destroying the turret-room camera during the ambush no longer starts the door hack early or twice. The hanging camera now appears and scans instead of staying hidden inside the cell door above it. Once triggered, the security alarm sounds a steady siren pulse every few seconds around the security wing, quieter than the alpha's constant full-volume loop, and the computer alarms sound now and then below it; the security console still switches the alert off.
- **The rescue and MCC defence (m05, m06).** Heavy hits no longer skip the Pain Lord's shield stages, destroyed captives disappear consistently, and interrupting his final processing attempt buys time to save Strauss. A rescue objective tracks the fight and completes with victory. Mitchell no longer reappears in the MCC arrival. The cannon defence has a longer opening fighter wave, keeps its flight runs working and stops watching the MCC's hull once the escape begins. Destroyed escape teleporters stop their reinforcements and cannot be restarted, and fast kills in the command room cancel its delayed teleporter. The service-lift lamp travels with its platform, the rescue teleport clears its destination before handing back control, and idle followers give Tak room to reach you for armour repairs. The upper freight panel no longer offers a broken interaction, and several lights, MCC monitors and textures now use assets the content does have.
- **Cryofac (m08) and the finale (m09).** Pressing Cryofac's cooling controls repeatedly cannot restart the cold damage, and squad and animation handoffs complete in both levels.
- **The finale's loose ends (m09, not in 0.15.0).** Boarding the dropship now completes "Escape Cryo Facility", so the campaign no longer ends with its last objective open. Pressing the lift call panel again while the lift is on its way no longer sends the first Strogg back up to jump down again or replays the Valkaryne's lights-out taunt. In the first shaft, the Valkaryne always retreats down the tunnel when you reach her retreat point, even if you took a route that skipped her earlier moves. The exit shaft's explosions run once. The Valkaryne now taunts you through the boss fight with twelve recorded lines the alpha set up and never played, from "You will serve me" to "You see the power of the Strogg", and falls silent when she dies. These apply to levels started fresh; a save keeps the behaviour it was made with.
- **The Valkaryne's docked volleys (m09, not in 0.15.0).** Docked, she no longer fires only her death ray. Her twin-railgun and grenade volleys, animated for her platform but never used, now take turns with it at random, about one in three each. Every volley still aims where you were when it started winding up, so moving keeps you out of it. This applies to saves too.
- **The Valkaryne on foot (m09, not in 0.15.0).** Once you destroy the sphere she now fights the whole time. Before, she often stopped and stood: she could swing only at a target dead ahead and nothing turned her towards you, so standing beside her left her watching, and with her guns blocked, or with you up on the entrance ledge, she had no attack and no reason to move. She now turns to keep you in front of her, shoots when her claws cannot reach you, fires from where she stands when she cannot get closer, and walks to where she can see you. She also sidesteps when you shoot at her, backs away, and leaps at a target just outside her reach: three moves the alpha animated, recorded and timed but never switched on. This applies to saves too.
- **The Valkaryne's shockwave (m09, not in 0.15.0).** Plugged in, she could not hurt anyone standing within 200 units of her, which made the spot beside her the safest in each of her fights. She now answers with the ground shockwave the alpha planned for exactly that and left switched off: a sound, then a burst and a ring that runs out along the floor. Jump the ring, or keep your distance. This applies to saves too.
- **The Valkaryne's blast wave (m09, not in 0.15.0).** The alpha animated a charged attack for her twice over, plugged in and on foot, and left it unfinished: the two animations were never hooked up, and its sound, its bolt effects and its shot count sat unused. She has it now. She gathers for four seconds, then both gun arms kick and a wave of 60 electric bolts sweeps across the 90 degrees ahead of her, low enough to jump. Get behind her or behind a pillar while she charges and it misses entirely. It comes at most once every twenty seconds. Each bolt does 35 damage, and one to three of them reach you depending on how close you stand, so a wave you neither jump nor hide from costs 35 to 105. `ai_valkaryneShots` sets how many bolts. This applies to saves too.
- **The descent and the escape (m09, not in 0.15.0).** In the first shaft the Valkaryne is plugged in and cannot be killed before her part in the level, her legs work as she crosses the shaft, and she no longer twitches from side to side as she goes. "Confront The Valkaryne" is announced on its own before "Protect Navajas". A checkpoint follows Navajas's death, so dying on the second descent no longer replays it; that shaft's exit unlocks when you reach its floor, not only from the pipe above it; and a quick first descent no longer leaves the egg hanging beside its tube. After the boss, Markswell's call starts four seconds sooner and finishes before the arena becomes lethal, starting the escape lift late can no longer set the shaft's explosions off under you, the last checkpoint is taken as the lift arrives instead of seconds before the dropship leaves, and the lift's music stops when the boss's begins. These apply to levels started fresh; a save keeps the behaviour it was made with.
- **Cryofac's last objectives (m08, not in 0.15.0).** "Cryogenic Security Station and Deep Freeze Laboratory" now completes when you shut down the cooling, instead of staying in your objectives for the rest of the level. Once Navajas heads down the ladder at the end, the HUD's exit marker shows you the way out. These apply to levels started fresh; a save keeps the behaviour it was made with.
- **The Valkaryne's ceiling drop (m08, not in 0.15.0).** In the freezer she now hangs from the ceiling itself, where before she floated beneath it. Then, as Darnell falls back, she drops on him and slashes with both claws, using the ambush animation the alpha made for the scene and never played. This applies to levels started fresh; a save keeps the scene it was made with.
- **Cryofac's opening, door seals and ice (m08, not in 0.14.1).** Tak and Navajas start beside their parked speeders instead of inside them, and walk straight to the ice door; Navajas no longer stalls for half a minute against a bike. The seal panels beside the cryodoors no longer react to you, since only Tak can open those doors. Napalm melts the second ice wall wherever it hits the ice; before, only shots near its middle counted.
- **Tak fights back (not in 0.14.1).** Once a scene interrupted one of his armour repairs, Tak could stop fighting for the rest of the level, walking through firefights without firing a shot. Every repair now ends with him back in the fight, and scenes that keep him out of combat still do. A save made while he was already ignoring enemies keeps him that way until the level next sends him into combat, so load an earlier save or restart the level.
- **Tak fights while he comes to repair your armour (not in 0.15.0).** You start each level with no armour, so Tak was nearly always on his way to repair it, and on the way he ignored enemies, trailing you through fights without a shot. He now breaks off when a fight starts near you or the squad and returns for your armour once it is quiet. A repair already under way, or one you asked for, still finishes.
- **Marines wear their own squad's patch (not in 0.15.0).** The squad was renamed from Viper to Falcon late in development, but Dekard, Darnell, Navajas and the rest still wore the real Viper squad's patch, and most marines from other squads wore Rhino's, Kane's squad from Quake 4. Every armoured marine now wears the patch of the squad shown when you aim at them, on the chest and the shoulder. Quake 4 never drew Falcon, Fox or Hades patches, so openQ4 adds its own. As in Quake 4, marines in fatigues, techs and medics wear no squad patch. Marines already in a save keep the patch they had.
- **Lost dialogue plays (not in 0.14.1).** Thirty recorded lines never played: the scripts, maps and sound definitions call most of them by names or folders their recordings do not have, and three scenes stop one line short. The recordings were in the content all along, and openQ4 now plays them:
  - the whole radio backdrop of the MCC cannon defence (m06 invasion): nine calls, from "They're dropping teleporters!" to Panther squad's request for support;
  - on the MCC (m06), the pinned-down marine's first answer to Renner's "What is your position?", where a line left over from Quake 4's own MCC used to play;
  - Navajas's shout of "Strogg!" as Tak sets the bunker charge (m01);
  - in the prison (m04), Tak at the second cellblock door, Darnell's "Above us!" as the gunner drops in, Private Hoff's mumbling, and more to say from Privates Meakim and Pappas when you talk to them;
  - in Cryofac (m08), everything Navajas says as he sets and blows his charges (six lines, from "Here we go. Setting the first charge." to "Detonating!"), his reply to Tak's sightseeing, his alarm as the cryocene floods in, Darnell's and Tak's last cries, and three replies: Tak's "Good question..", his answer when Navajas calls Darnell a good soldier, and Navajas's outburst when Tak dies.
- **The Pain Lord's captives scream (not in 0.14.1).** The three marines in his processing machine (m05) were meant to scream as it takes each of them, but their screams were never recorded, so the scene was silent. openQ4 plays screams the installed games already have: the expansion's own unused take of a screaming marine and two of Quake 4's medical-lab screams, one for each man.
- **Cryofac has its music (not in 0.14.1).** The level's three music cues asked for tracks under the wrong mission number, so it played none: no music at its start, at its mid-level cue or at its exit. It plays the three tracks that were written for it.
- **The Tank and the Retch see from their heads (not in 0.14.1).** Both name an eye joint their models do not have, which left their eyes on the floor between their feet: anything knee-high between you and them hid you. They now see from head height, so low cover no longer blinds them. Their weapons and damage are unchanged.
- **Two effects show (not in 0.14.1).** The opening's dropships (m01) light both thrusters instead of only the left one. The Tank's rockets leave its launcher with a muzzle flash: its rocket attack was copied from Quake 4's Iron Maiden without her flash, so openQ4 gives it hers.
- **The goob gun's burning effect** shows from the first hit; the alpha looked it up in the wrong place.
- **The Strogg chaingun turret you man (Stranarus Trench, the prison)** was never textured: the alpha left it bare grey. openQ4 paints it as a battle-worn Strogg emplacement, with oxblood and field-grey armour, brushed steel, brass fittings, glowing vents and a red sensor lens. Firing it now has the weight of the game's other mounted guns: a heavier muzzle flash that lights the gun, tracers, heavier impacts, ejected casings and smoke after a long burst, with servos whining as it turns. Its rounds land under the crosshair (the alpha fired them parallel to your view from a muzzle well to the side, so close targets were missed), and the zoom button magnifies its view, as the machinegun's does. It has its own HUD, showing your health and armour, since you stand exposed behind the gun, and its barrel heat (see [Deliberate differences from the alpha](#deliberate-differences-from-the-alpha)).
- **The machinegun hits as hard as in Quake 4 again.** The alpha set the chaingun turret's damage by changing the damage your machinegun shares with it, so your machinegun hit for 40 a round instead of 15, more than its zoomed shots (20), and lost its bleeding, flesh-hit sounds and knockback. The machinegun is back to Quake 4's values, and the turret keeps its own 40.

## Deliberate differences from the alpha

openQ4 departs from the alpha in a few places, to improve unfinished scenes, keep your settings or keep the game fair:

- **The Valkaryne has a new voice (not in 0.15.0).** She is a machine, so openQ4 gives her a synthesized, inhuman voice, created for openQ4 rather than copied from the alpha's actor. It covers every line she speaks in Cryofac (m08) and the finale (m09), plus her pain and death cries. Her lines keep their captions and follow the Dialogue Volume setting. For the alpha's recordings, set `g_awakeningValkaryneVoice 0` in the console before starting the map; Cryofac's monitor lines change at once. Her idle breathing is still the alpha's.
- **Darnell has a new voice (not in 0.15.0).** openQ4 gives him an original voice made for openQ4, a loud, cocky veteran's that keeps his tough-guy act, for every one of his lines from the trenches to Cryofac: face to face and over the radio. His lines keep their captions, his mouth moves with the new words, and they follow the Dialogue Volume setting. The rest of the squad keeps the alpha's voices. For his original recordings, set `g_awakeningDarnellVoice 0` in the console before starting the map; radio lines change at once.
- **Strauss has a new voice too (not in 0.15.0).** His 25 lines in the prison, bio-processing and the MCC use an original openQ4 voice: a quick, precise and condescending genius. The two lines he shouts from inside his sealed tube sound muffled, as if through its wall. His lines keep their captions and his mouth follows the new words. In a fight he keeps Quake 4's own recordings for his pain cries and remarks. For the alpha's recordings, set `g_awakeningStraussVoice 0` in the console before starting the map.
- **Tak has a new voice, and radio calls sound like a radio (not in 0.15.0).** All of Tak's lines, from the trenches to Cryofac, use an original openQ4 voice: the squad's bright, quick young technician, awed by everything the Strogg build. His lines keep their captions and his mouth follows the new words. His and Darnell's radio calls now sound like Quake 4's squad radio: narrow and slightly overdriven, with a click and a hiss as the set keys on and off, and Tak's signal breaks up where the story says it does. The other characters' radio calls are still the alpha's dry recordings. For Tak's original recordings, set `g_awakeningTakVoice 0` in the console before starting the map; radio lines change at once.
- **The opening dropship (m01).** openQ4 gives the unfinished opening its own direction. The failed rescue holds a view across the aisle, the warning comes before the fall, Tak cuts the jammed harnesses while the squad exits, and the escape camera waits for the column to clear. Engine, impact, alarm, wind and cutting sounds accompany the lighting change and hull breach. The alpha's own voices and animations still provide the performances, so this is a polish pass on unfinished content. The squad runs onto the ramp in a smooth curve, sits still until the first hit, Markswell walks in, briefs the squad and stumbles into his seat when the ship is hit, has its own names above the seats, keeps its shoulder harnesses after the hull breach (each lifts as its marine stands, and Tak's cutting frees Mitchell's and Dekard's), and takes hold of the rope to rappel. Darnell, Tak and the Atlas fire team are already on the ground as you descend, instead of appearing when you land. **Reduced Flashing** leaves out the added spark bursts. To see the alpha's own direction, set `g_awakeningM01Cinematic 0` in the console before starting the map.
- **The Retch ambush (m01 part 2).** The Atlas survivor finishes briefing the squad before the Retch bursts through the door behind him; the door now opens as it lunges, his scream lands as it grabs him, he stays where he falls, and the scene returns control as soon as Tak and Navajas react instead of holding on the Retch for six seconds. The scene fades in and out, and the Retch then comes for you. `g_awakeningM01Retch 0`, set before starting the map, plays the alpha's version.
- **The speeder races (m07).** Clocks, carried-over time and objectives follow each checkpoint consistently. Finishing clears the countdown and fills the progress display. Missing a gate stops driving and firing during the failure screen, and a late checkpoint cannot turn that failure into a win. The first lockdown plays its radio warning before the clock starts. Bomber attacks clean up correctly, a downed bomber stops its volley and ejects its pilot once, and two broken flyer destruction sequences now work. Leaving or disabling the bike ends its boost but keeps the recharge time.
- **Every level has its own loading screen.** The alpha's loading pictures were development captures: one shows a frame counter, another the gunner's HUD, and m05 and both m06 levels borrowed another map's picture. New in 0.15.0: openQ4 ships a new full-width picture for each of the thirteen campaign levels, used on the loading screen, the pause and save screens and the chapter list. A mod that names its own loading picture keeps it.
- **Your field of view is yours.** The alpha's m03 gun scripts and the speeder bike's boost rewrote your field-of-view setting. openQ4 changes only the view and never touches the setting.
- **Burns merge.** In the alpha one goob shot could light up to eight separate fires on one enemy, about 350 damage. Each enemy now carries one burn, which later hits strengthen up to three times over.
- **The Retch's fallback.** Where a level lacks the Retch's own navigation data, it uses the next size down, which its body fits.
- **The chaingun turret heats up.** The alpha's turret fired at full rate and full accuracy for as long as you held the trigger. Now about five seconds of continuous fire overheats it: it vents steam and will not fire for about two seconds, until it has cooled to 40%. A third of a second off the trigger starts it cooling, and it cools from full in about two seconds, so bursts never overheat it. Cold, it is more accurate than the alpha's gun (2 degrees of spread); as it heats it spreads to the alpha's 5 degrees, and zoomed rounds spread half as much. The HUD shows the heat where your ammunition usually shows and as a bar under the crosshair, red from 75% and while the gun vents, with OVERHEATED. Its damage per round and rate of fire are unchanged, and the prison's scripted gunner never overheats.
- **An overheating pulse cannon says so.** The alpha's overheat signal reached none of the cannon's screens; openQ4 shows their JAMMED warning while it cools, and never clears the scripted ammo jam's warning early.
- **Changes stay in The Awakening.** The ammo-jam lock and banking flight paths apply only in The Awakening; stock Quake 4 vehicles and flight paths are unchanged.
- **Multiplayer-only content stays out.** The vampiric gauntlet mod belongs to the expansion's multiplayer arsenal and has no effect in the campaign.

## Known issues in the alpha

These are holes in the expansion's content itself. The opening scene's new direction reuses installed media, and apart from the chaingun turret's skin and effects and three squad patches, openQ4 does not supply missing performances or replacement art:

- Some voice-over never plays: the expansion's own scripts never load thirteen scripted voice-over files.
- Three scripted lines were never recorded: the screams of the three marines in the Pain Lord's machine (m05). openQ4 plays stand-in screams from the installed content (see above). The opening battle's draft radio traffic (m01) was written but never recorded, and its script runs on no map; openQ4 has it placed in the battle, ready for when it is voiced. Two lines a Cryofac script names (m08) are recorded but were never set up to play; openQ4 keeps the radio silent where the alpha beeped. About 350 recorded lines are played by nothing. Most are earlier takes of lines that do play. The rest have no scene openQ4 can identify, among them radio chatter for the races (m07), whose script for it is switched off and unfinished, so openQ4 leaves them out.
- About 100 sounds, a handful of in-map screens, effects and models, and one teleport-dropper animation are missing from the content.
- A few effects never show because the content refers to parts that do not exist: the force field and shield pieces in the Valkaryne's arena (m09).
- The background harvester in the m07 races is Quake 4's cinematic one, which has no turning animations. openQ4 no longer has it try to turn, which flooded the log and cost it its attacks.
- On the first race map (`m07_race1`) the scripted gunner and fighters have no navigation data, so they stay where they are placed.
- The expansion's code also has a grapple hook, a concussion gun, a gravity-gun turret and a speeder-bike tether, but nothing in its campaign gives or places them, so openQ4 does not implement them. The objective compass is switched off in the expansion's own HUD.

## For modders and testers

Everything below also applies to a mod running over the expansion (not in 0.14.1; see [Mods and The Awakening](campaigns.md#mods-and-the-awakening)).

### How openQ4 loads the content

- **Retail definitions kept.** The expansion ships files with retail's names (`def/debris.def`, `def/ai/persona.def`, `sound/music.sndshd` and others) that would replace retail's whole file. openQ4 also reads the retail file underneath, so the 239 definitions they would hide survive: debris in death effects, marine chatter and the menu music.
- **File formats.** Version 2 collision models (the expansion's model clip hulls), DXT3 textures, textures named `.jpg` that exist only as `.tga` (the Valkaryne's limbs), and music under `sound/music/`, which follows the music volume.
- **Menus and controls.** The menu commands the expansion's interface uses (`GetCVarValue`, `SetCVarValue`, `GetVecCVarValue`) work, and its `_altattack` binding is the alternate-fire button. The expansion's own menus are not used.
- **Ten new script events** for its levels: docking the Valkaryne, the Pain Lord's processing machine, the speeder bike's speed, gravity and boost, and two control-point queries.
- **A quieter log.** Flares in the Valkaryne's lair (m09) are not the single quads the flare effect expects; openQ4 warns once per material instead of hundreds of times a second.

### Keys openQ4 honours in Awakening content

None of these appears in retail Quake 4, so stock behaviour is unchanged.

| Key | On | Effect |
|---|---|---|
| `requestDocking` | Valkaryne | Script function she runs the first time she has an enemy (any namespace). |
| `ignoreplayer` | AI | Never takes the player as an enemy, by any route. |
| `q4xElite` | grunt, gunner | Gravity well (`gravityWellTime`) or spread fire. |
| `grenadedelay` | tactical elites | Milliseconds between offhand grenades (needs a `throw_grenade` animation). |
| `canturn`, `noFaceEnemy` | Strogg flyer | Keep a flyer on its spline's heading. |
| `useMasterPitch`, `useMasterRoll` | bound AI | Climb, dive and bank with the mover it is bound to. |
| `impactEntity` | projectile | The burst it spawns on impact (also read as `def_impactEntity`). |
| `impactForce`, `applyRotation` | projectile | Push on what it hits; keep the launch orientation. |
| `fx_altmuzzleflash`, `useAltFireAnim` | weapon | Alternate-fire muzzle flash and player torso pose. |
| `useGodMode`, `resetOnExit` | vehicle | Protect the gunner; recentre turrets when the gunner leaves. |
| `allowDisableMovement` | vehicle turret | `0` keeps a turret turning while its vehicle's movement is disabled. |
| `playMoveSound` | vehicle turret | `1` loops the part's `snd_move` while it turns, between `moveMinVolume` and `moveMaxVolume` dB by speed. |
| `heatPerShot`, `heatTolerance`, `safeHeatLevel`, `heatCoolDelay`, `heatDissipationPerSecond`, `overheatDissipationPerSecond`, `heatWarnLevel` | `idVehicleTurretGun` | Barrel heat for a player gunner: heat per round, the overheat limit and the level it must cool to, the pause before it cools and how fast it cools, and the HUD's warning fraction. |
| `spreadCold`, `zoomSpreadScale`, `snd_overheat`, `snd_overheatFire`, `snd_overheatRecover`, `fx_overheat` | `idVehicleTurretGun` | The spread of a cold gun (heat opens it to `spread`), the zoomed spread, and the overheat's sounds and venting effect. |
| `convergence` | vehicle weapon | `1` sends rounds from an offset muzzle to the point under the crosshair. |
| `velscale` | `trigger_hurt` | Scales the speed of what it hurts. |
| `traceRelativeDirection` | hover pad | Probe along a direction in the vehicle's frame. |
| `g_splineRollLookahead`, `g_splineRollMultiplier` (settings) | spline movers | How far ahead a mover facing along its spline looks to bank into a turn (500 is five spline points), and how hard it banks (2.0). |

A vehicle also passes script `guiEvent` and `setGuiParm` calls to its HUD as well as its world screens, as the expansion's code did. The pulse cannon moves its vehicle's `pulse_cannon_l` and `pulse_cannon_r` joints; a vehicle without them fires the same, with still barrels.

### openQ4's own additions

openQ4's additions to Awakening content live in its own files, in `baseoq4/pak3.pk4`, and never replace the expansion's:

- While The Awakening is running, any definition lookup of `<name>` first tries `<name>_q4x_openq4`. openQ4's turret weapon (`vehicle_chaingun_weapon_q4x_openq4`) inherits the expansion's, keeps its damage and rate of fire, and adds the effects, heat, zoom and convergence; `damage_machinegun_q4x_openq4` gives the player's machinegun Quake 4's damage back.
- The turret's HUD is `guis/vehicles/turret_hud.gui`. The vehicle's HUD reads the gun's `vehicle_heat`, `vehicle_overheat`, `vehicle_heatwarn` and `vehicle_zoom`.
- Material files named `materials/*_openq4.mtr` that sort ahead of a game's own file (`00_` names) supply the material instead of it; the turret's skin works this way and keeps the expansion's normal maps.
- A marine's squad patch follows the squad its `npc_description` names, in English or as Quake 4's language-table id, once its persona's keys are applied: openQ4 sets `skin` to that squad's skin (`skins/models/characters/marine/<squad>`, or openQ4's `skins/openq4/awakening/marine/falcon`, `fox` and `hades`). It changes only a marine with no skin or a squad skin, so any other skin a mod gives a marine stays.
- Any vehicle weapon can eject casings (`def_ejectBrass`, `joint_view_eject`, `ejectOffset`) and trail `fx_burstSmoke` after a burst of `burstSmokeShots` or more.
- New in 0.15.0: where the content mistypes a dialogue key, a radio sound, a joint or an effect key, openQ4 uses the name it meant; the [mission audit](../dev/awakening-missions.md#silent-names--14-november-2026) lists each one with its evidence. Content that supplies the written name is used as it is, so a mod that fixes the content itself takes over.

### Content errors you may see in the log

- m09's frosty-breath effects name a joint only marines have, and two of its triggers call script functions the developers commented out or never wrote.
- The m08 and m09 developer give lists contain typos.
- m08's first-lab scientists call a script function (`FirstLabCleared`) the map never defines; nothing waits on it.

### Troubleshooting and diagnostics

These help when testing the campaign. The commands need cheats enabled; the settings do not.

| Command or setting | What it does |
|---|---|
| `openq4_testInput <ms> [attack] [zoom] [run] [crouch] [jump] [forward\|back\|right\|left <0-127>] [aim <entity>] [yaw\|pitch <deg/s>] [impulse <n>]` | Holds input on the local player for a stretch of game time, including a gunner's turret aim and weapon choice. |
| `openq4_viewReport` | Prints your view, field of view and god mode. |
| `ai_debugActions <name\|*>` | Prints an AI's actions and attacks, a line whenever its movement, tactics, animations or sight of its enemy change, and the Awakening's docking, boosts, armour breaks and freezing. |
| `damage <entity> <amount> [damage def] [joint]` | Hits an entity, in a chosen joint's damage zone. |
| `g_debugVehicle 1` | Reports the cannons' overheating and missile lock. |
| `g_debugDamage 1` | Reports damage and burns. |
| `g_debugTurretGun 1` | Prints the chaingun turret's heat. |
| `g_awakeningM01Cinematic 0` | Plays the opening dropship scene (m01) with the alpha's own direction. Set it before starting the map. |
| `ai_valkaryneShots <n>` | How many bolts the Valkaryne's blast wave fires (1 to 180, default 60, the alpha's own figure). |
| `g_awakeningValkaryneVoice 0` | Gives the Valkaryne the alpha's recordings instead of openQ4's voice. Set it before starting the map; radio lines follow at once. Saved with your settings. |
| `g_awakeningDarnellVoice 0` | Gives Darnell the alpha's recordings instead of openQ4's voice. Set it before starting the map; radio lines follow at once. Saved with your settings. |
| `g_awakeningStraussVoice 0` | Gives Strauss the alpha's recordings instead of openQ4's voice. Set it before starting the map. Saved with your settings. |
| `g_awakeningTakVoice 0` | Gives Tak the alpha's recordings instead of openQ4's voice. Set it before starting the map; radio lines follow at once. Saved with your settings. |
| `openq4_testSpeak <entity> <dialogue key or sound>` | New in 0.15.0. Has a character speak a dialogue key, or a radio entity play a sound, the way a mission script does, and tells you when the line does not exist. The game itself drops a missing line silently. |
| `aiDumpState [name]` | Prints each AI's state. New in 0.15.0: it also prints the eye height, where the AI's sight checks start. |
| `g_awakeningContentRepairs 0` | New in 0.15.0. Leaves the dialogue, sound and joint names the content mistypes as the alpha has them: the lost lines and Cryofac's music stay silent, the two effects stay missing and the Tank and Retch see from their feet. Set it before starting the map. Cryofac's three added replies belong to its mission script instead (`g_awakeningLateMissions 0`). |

The development record, with the evidence behind each change, is the [support plan](../dev/archive/2026-10-18/plans/q4x-awakening.md); the original gap analysis is the [support audit](../dev/q4x-awakening-support-audit.md).

## Credits

Quake 4: The Awakening was developed by Raven Software and Ritual Entertainment. Justin Marshall recovered and published the expansion. openQ4's support for it is written independently and includes none of its content; the chaingun turret's skin and effects and the Falcon, Fox and Hades squad patches are openQ4's own work.
