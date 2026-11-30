#!/usr/bin/env python3
"""The names The Awakening's content mistypes resolve to the ones it meant.

The engine fails a missing dialogue key, radio sound or joint without a word:
the line is not spoken, the effect not shown, an actor's eyes stay at its feet.
src/game/awakening/ContentRepairs.inl lists each such name beside the surviving
one (docs/dev/awakening-missions.md, "Silent names").

Always checked, from the sources alone:
- every table row is well formed and names two different things;
- the four call sites, the g_awakeningContentRepairs switch, the aiDumpState eye
  height and the openq4_testSpeak tester are in place, and the single-player
  module is the only one that carries them.

Checked as well when the content is available (--awakening DIR --retail DIR, or
the local defaults): every written name is really absent and every replacement
really present, so a table row cannot rot into a guess:
- the mission script speaks the written key, its speaker lacks it and has the
  replacement, and the replacement's recording is on disk;
- the written radio sound has no declaration, the recorded one has, with its
  sample;
- the written joint is missing from the mesh that names it and the intended
  joint is there;
- no definition supplies the effect key a model's frame commands name, and the
  effect given in its place is the one retail's source of those commands plays;
- a map entity's written sound is missing (or is the retail leftover the row
  says) and the intended one is on disk;
- a speech row's sound declaration asks for a sample that is not on disk, its
  recording and its lip-sync declaration are, and a speaker really holds it;
- each reply the Cryofac script revision adds has one anchor in the installed
  script, directly follows that anchor's line in the writers' own order, and is
  a key its speaker has, with its recording;
- the m01 battle radio (M01Radio.inl, scripts/openq4/awakening/m01_radio.script)
  hooks only scenes the maps call, wraps each scene in the function it hooks,
  and says only draft lines: names the unloaded draft VO script holds, whose
  draft scene calls them over the radio or tags them "Over Radio".
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = "src/game/awakening/ContentRepairs.inl"

# where each written name comes from in the content
DIALOGUE_SCRIPTS = {
    "maps/game/m01_stranarus_trench1": "scripts/maps/m04_stranarus_trench.script",
    "maps/game/m01_stranarus_trench2": "scripts/maps/m04_stranarus_trench.script",
    "maps/game/m04_prison": "maps/game/m04_prison.script",
    "maps/game/m05_bio": "scripts/maps/m05_bio.script",
    "maps/game/m08_cryofac": "maps/game/m08_cryofac.script",
}
# Keys the game itself speaks in a fight, which no script names: new-enemy
# callouts (idAI::AnnounceNewEnemy) and timed chatter (idAI::UpdateChatter).
COMBAT_KEY = re.compile(r"lipsync_(enemy_(default|left|right|back|high)|chatter_combat)\d+")
COMBAT_KEY_READERS = {
    "src/game/ai/AI_Announcements.cpp": ('Speak ( "lipsync_enemy_back", true )', 'Speak ( "lipsync_enemy_left", true )',
                                         'Speak ( "lipsync_enemy_right", true )', 'Speak ( "lipsync_enemy_default", true )'),
    "src/game/ai/AI.cpp": ('chatter		= "lipsync_chatter_combat";', 'spawnArgs.GetFloat ( "chatter_rate_combat", "0" )'),
}
# Keys the game speaks when the player acts on a speaker, which no script names: busy
# replies when talked to (idAI::TalkTo), friendly fire (idAI::AnnounceFriendlyFire) and
# pain (retail's marine pain animations: speak_random lipsync_pain).
REACTION_KEY = re.compile(r"lipsync_(busy_[1-4]|checkfire\d+|pain\d+)")
REACTION_KEY_READERS = {
    "src/game/ai/AI.cpp": ('Speak ( va("lipsync_busy_%d",talkBusyCount) )',),
    "src/game/ai/AI_Announcements.cpp": ('Speak( "lipsync_checkfire", true )',),
    "src/game/anim/Anim_Blend.cpp": ('token == "speak_random"',),
}
# lines recorded only in openQ4's voices: a dialogue row may give one by its alpha name
REVOICED_DECLS = ROOT / "content/baseoq4/pak3/sound"
RADIO_SCRIPTS = ("scripts/maps/m06_mcc_invasion.script", "maps/game/m08_cryofac.script")
# The replies maps/game/m08_cryofac.openq4-v4.script adds: (the line the scene
# already speaks, the speaker of the reply, the reply). LateMissions.inl holds
# the edits; the writers' order comes from scripts/maps/m08_cryo_vo.script.
CRYOFAC_REPLIES = (
    ("nava_whyisplc", "tak", "tak_goodquest"),
    ("nava_sorryserg", "tak", "tak_darnman"),
    ("tak_die", "navajas", "nava_takthatbitch"),
)
# Revision 5 of Cryofac (LateMissions.inl): (the anchor as the installed script
# spells it, a token the edit adds). docs/dev/awakening-missions.md, "M08 revision 5".
M08_SCRIPT = "maps/game/m08_cryofac.script"
M08_MAP = "maps/game/m08_cryofac"
M08_V5_EDITS = (
    ("$freezer_doors2_frame.setShaderParm( 7, 1 );",
     r"if ( $item_objectivecomplete_3 ) { sys.trigger( $item_objectivecomplete_3 ); }"),
    ('aiScriptedAnimWait( $navajas, "cr_ladder_descend", 0, 0 );',
     r"if ( $exit_trigger ) { sys.trigger( $exit_trigger ); }"),
)
# Cryofac revision 6, the ceiling drop: (anchor in the installed script, a
# token its replacement adds, as LateMissions.inl spells it)
M08_V6_EDITS = (
    ("void StartValkaryne()\n{", "valk.bind( $darnell_pos_6 );"),
    ('aiScriptedAnim( $valkaryne, "cr_idle_upside_down", 0, 0 );', "openq4_valkCeilingHang();"),
    ('aiScriptedAnimWait( $darnell, "pain1", 0, 1 );', "thread openq4_valkCeilingDrop();\\n\\tsys.wait( 2.9 );"),
)
# Revision 5 of the finale (LateMissions.inl): each anchor as the C++ string
# literal spells it, and a token its replacement adds.
M09_SCRIPT = "scripts/maps/m09_valkaryne.script"
M09_MAP = "maps/game/m09_valkaryne"
M09_V5_EDITS = (
    (r'"\tPLAYER_ON_DROPSHIP = true;\n"', "thread m10_completeObjective( 2 );"),
    (r'"$steamer_2_part_2.move( DOWN, 60 );\n\t\tsys.waitFor( $steamer_1_part_2 );"',
     r"sys.waitFor( $steamer_2_part_2 );"),
    (r'"void escapeSeqExplosions()\n{"', r"if ( openq4_escapeExplosions ) { return; }"),
    (r'"void valk01_attacks_player()\n{"', r"$mvr_valk01.startSpline( $spline_valk04 );"),
    (r'"void initValk()\n{"', "\tthread openq4_valkTaunts();"),
    (r'"void makSphereDead()\n{"', "openq4_valkQuietUntil = sys.getTime() + 13;"),
    (r'"\tsys.trigger( $valk_speaker_29 );"', r"\topenq4_valkSilence();\n\tsys.trigger( $valk_speaker_29 );"),
)
# the boss fight's taunts: speakers the map sets up and nothing plays
M09_TAUNTS = tuple(f"valk_speaker_{n}" for n in range(15, 27))
# the installed script each anchor must match exactly once (as the loader
# compares it, after the v1-v4 edits, none of which touch these lines)
M09_V5_ANCHORS = (
    "\tPLAYER_ON_DROPSHIP = true;\n",
    "$steamer_2_part_2.move( DOWN, 60 );\n\t\tsys.waitFor( $steamer_1_part_2 );",
    "void escapeSeqExplosions()\n{",
    "void valk01_attacks_player()\n{",
    "void initValk()\n{",
    "void makSphereDead()\n{",
    "\tsys.trigger( $valk_speaker_29 );",
)
# relays the lift call panel fires on every press: (relay, its call)
M09_ONCE_RELAYS = (("trigger_relay_7", "domeRoomJump1"), ("trigger_relay_26", "valktauntThree"))
# Revision 6 of the finale (docs/dev/awakening-missions.md, "M09 revision 6"):
# each anchor as the C++ string literal spells it, and a token its replacement adds.
M09_V6_EDITS = (
    (r'"\t$valkaryne01.becomePassive( 1 );\n\t//aiScriptedAnimLoop( $valkaryne01, \"idle\", 10 );"',
     r"entValkaryne = $valkaryne01;\n\tentValkaryne.docked();"),
    (r'"void valk01_moves()\n{"', 'valk.scriptedAnim( "walk", 8, 1, 0 );'),
    (r'"$mvr_valk01.startSpline( $spline_valk01 );"', "thread openq4_valk01_stride();"),
    (r'"$mvr_valk01.startSpline( $spline_valk04 );"', "thread openq4_valk01_stride();"),
    (r'"p = sys.getEntity( \"obj_project_navajas\" );\n\tif ( p ) { sys.trigger( p ); }"',
     '"thread openq4_escortObjective();"'),
    (r'"void moveIceCubeDown()\n{"', "float openq4_eggParked = 0;"),
    (r'"\t//Move the Valk into the tube\n\t$mover_icecube.bind( $mover_icecube_trackthing );"',
     "while ( !openq4_eggParked && sys.getTime() < 100 )"),
    (r'"void navajasDies()\n{"', '$func_door_95.lock( 0 );'),
    (r'"\tentValkaryne = $valk_attacker01;\n\tentValkaryne.docked();\n}"',
     r"sys.trigger( $SAVEME_BITCH );\n\tthread openq4_shaft2Floor();"),
    (r'"\tsys.trigger( $music_valk_intro );"', r"$music_elevator.Off();"),
    (r'"\t//blow some shit up and stuff\n\tsys.wait( 4 );\n\tthread m10_giveObjective( 2 );\n\tthread markswellIsMrObvious();"',
     r"thread markswellIsMrObvious();\n\t//blow some shit up and stuff\n\tsys.wait( 4 );"),
    (r'"\tsys.wait( 15 );\n\tif( !PLAYER_ON_EXIT_ELEVATOR ) {\n\t\tthread escapeSeqExplosions();"',
     "!$exit_elevator.isMoving()"),
    (r'"\tsys.wait( 2 );\n\tsys.trigger( $SAVEME_BITCH );\n\tsys.waitFor( $mover_4door_5 );"',
     r'"\tsys.wait( 2 );\n\tsys.waitFor( $mover_4door_5 );"'),
    (r'"void esc_elevatorUp()\n{"', r"void esc_elevatorUp()\n{\n\tsys.trigger( $SAVEME_BITCH );"),
)
# the installed script each revision 6 anchor must match exactly once. The
# objective helper's is the installed line; revision 1 rewrites it first.
M09_V6_ANCHORS = (
    "\t$valkaryne01.becomePassive( 1 );\n\t//aiScriptedAnimLoop( $valkaryne01, \"idle\", 10 );",
    "void valk01_moves()\n{",
    "$mvr_valk01.startSpline( $spline_valk01 );",
    "$mvr_valk01.startSpline( $spline_valk02 );",
    "$mvr_valk01.startSpline( $spline_valk03 );",
    "$mvr_valk01.startSpline( $spline_valk04 );",
    "void m10_giveObjective( float n )\n{",
    "\tsys.trigger( $obj_project_navajas );",
    "void moveIceCubeDown()\n{",
    "\t$mover_icecube_trackthing.moveTo( $cube_null_1 );\n\tsys.waitFor( $mover_icecube_trackthing );\n}",
    "\t//Move the Valk into the tube\n\t$mover_icecube.bind( $mover_icecube_trackthing );",
    "void navajasDies()\n{",
    "\tentValkaryne = $valk_attacker01;\n\tentValkaryne.docked();\n}",
    "\tsys.trigger( $music_valk_intro );",
    "\t//blow some shit up and stuff\n\tsys.wait( 4 );\n\tthread m10_giveObjective( 2 );\n\tthread markswellIsMrObvious();",
    "\tsys.wait( 15 );\n\tif( !PLAYER_ON_EXIT_ELEVATOR ) {\n\t\tthread escapeSeqExplosions();",
    "\tsys.wait( 2 );\n\tsys.trigger( $SAVEME_BITCH );\n\tsys.waitFor( $mover_4door_5 );",
    "void esc_elevatorUp()\n{",
)
# Revision 3 of the bio-processing facility (MissionM05M06.inl, awakeningBioV3;
# docs/dev/awakening-m05-m06.md, "Revision 3"): each anchor as the installed
# script spells it, which must match exactly once.
M05_SCRIPT = "scripts/maps/m05_bio.script"
M05_VO_SCRIPT = "scripts/maps/m05_bio_vo.script"
M05_MAP = "maps/game/m05_bio"
M05_V3_ANCHORS = (
    "//sys.trigger( $gruntintro_speaker ); // WHY DON'T YOU WORK",
    '\t\t\taiSpeakWait( $redshirt2, "lipsync_mitch_whatdonestrg" );\n\t\t\t$redshirt2.setLeader( $player1 );\n\t\t}',
    "\tvoid radioBattle1() // elevator -> strauss\n\t{",
)
# Tak's tracking lines radioBattle1 plays, in order
M05_TAK_LINES = ("vo_tak_gotalok", "vo_tak_keepmvcls", "vo_tak_closingin", "vo_tak_straussdsnt")
# Revision 4 (awakeningBioV4): the installed anchor of the storage room's first
# wave, and Mitchell's two lines it and the lift place (the line, the line the
# writers put directly before it, or None).
M05_V4_WAVE_ANCHOR = "\t\tsys.trigger( $relay_alamo_wave_1 );\n\t\t\n\t\tsys.wait( 3 );"
M05_V4_LINES = (("mitch_nothinggd", "mitch_whatdonestrg"), ("mitch_chkdoor", None))
# Revision 4 of the prison (MissionM04.inl; docs/dev/awakening-missions.md,
# "M04 revision 4"): each anchor as the installed script spells it, which must
# match exactly once.
M04_SCRIPT = "maps/game/m04_prison.script"
M04_MAP = "maps/game/m04_prison"
M04_V4_ANCHORS = (
    "\tvoid straussCinematicOver();",
    "\t\tsys.trigger( $cellblock2_prisoner_6 );\n",
    "\t\tsys.trigger( $cellblock3_prisoner_6 );\n",
    '\t\tsys.killthread( "darnellNagHatch" );\n',
    "\tvoid takDies()\n\t{\n\t\tsys.trigger( $item_objectivefailed_3 );\n\t}",
    '\t\taiSpeakWait( $tak, "lipsync_tak_wehavefindcent" );\n',
    "\tvoid controlRoomSeq2()\n\t{",
    '\t\taiSpeakWait( $markswell, "lipsync_marks_getnow" );\n',
    '\t\taiSpeak( $mitchell, "lipsync_mitch_theresome" );',
    "\tvoid main()\n\t{\n",
)
# Markswell's recorded urging, in the order revision 4 plays it
M04_MARKSWELL_LINES = ("lipsync_marks_dekgetgoing", "lipsync_marks_areyouhard", "lipsync_marks_holdposition")
# prisoner poses revision 4 can hold: pose -> the model that has it
M04_POSES = {"waving_down_tram": "model_char_q4x_marine", "ad_wounded_on_knee_loop": "model_char_q4x_marine",
             "med_tube_float": "model_char_marine_naked"}
M01_RADIO = "src/game/awakening/M01Radio.inl"
M01_RADIO_SCRIPT = "content/baseoq4/pak3/scripts/openq4/awakening/m01_radio.script"
M01_DRAFT_SCRIPT = "scripts/maps/m04_stranarus_trench_intro.script"
M01_DRAFT_VO = "scripts/maps/m04_stranarus_trench_vo.script"

JOINT_MODELS = {
    # written joint -> (entityDef or model that names it, the key or command that does)
    "rt_up_lid": ("monster_q4x_tank", "joint_eyeOffset"),
    "jaw": ("monster_q4x_retch", "joint_eyeOffset"),
    "gunBarrelReal": ("model_monster_tank", "fx_rocket_flash"),
    "engine_righ": ("model_q4x_dropship", "fx_thrusters"),
}


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"Required file not found: {path}")
    return path.read_text(encoding="latin-1", errors="replace")


def require(text: str, token: str, context: str) -> None:
    if token not in text:
        raise AssertionError(f"Missing {token!r} in {context}")


# The personas whose retail combat barks awakeningPersonaBarks replaces, and
# the re-voiced speaker each one belongs to.
PERSONA_BARK_VOICES = {"persona_q4x_darnell_pfc": "darnell", "persona_q4x_markswell_lt": "markswell"}


def table(source: str, name: str, width: int) -> list[tuple[str, ...]]:
    start = source.find(f"{name}[] = {{")
    if start < 0:
        raise AssertionError(f"Missing table {name} in {SOURCE}")
    end = source.find("\n};", start)
    body = re.sub(r"//[^\n]*", "", source[start:end])
    rows = [tuple(re.findall(r'"([^"]*)"', row)) for row in re.findall(r"\{([^{}]*)\}", body)]
    if not rows or any(len(row) != width for row in rows):
        raise AssertionError(f"{name}: expected rows of {width} strings, got {rows}")
    return rows


def check_sources() -> dict[str, list[tuple[str, ...]]]:
    source = read(ROOT / SOURCE)
    tables = {
        "dialogue": table(source, "awakeningDialogueKeys", 4),
        "radio": table(source, "awakeningRadioLines", 2),
        "joints": table(source, "awakeningJoints", 2),
        "mirrored": table(source, "awakeningMirroredJoints", 4),
        "effects": table(source, "awakeningEffects", 3),
        "sounds": table(source, "awakeningEntitySounds", 5),
        "speech": table(source, "awakeningSpeech", 5),
    }
    for kind, rows in tables.items():
        seen = set()
        for row in rows:
            written = row[:3] if kind in ("dialogue", "sounds") else row[1:2] if kind == "speech" else row[:1]
            if written in seen:
                raise AssertionError(f"{kind}: {written} is listed twice")
            seen.add(written)
            # a speech row's lip-sync declaration is usually the speech's own name
            names = row[:1] + row[2:] if kind == "speech" and row[1] == row[2] else row
            if len(set(value.lower() for value in names)) != len(names):
                raise AssertionError(f"{kind}: {row} repeats a name")
    for row in tables["dialogue"]:
        if row[0] not in DIALOGUE_SCRIPTS:
            raise AssertionError(f"dialogue: no script is recorded for {row[0]}")
    # combat keys are read by the game, and a speaker given chatter has a rate
    for path, tokens in list(COMBAT_KEY_READERS.items()) + list(REACTION_KEY_READERS.items()):
        for token in tokens:
            require(read(ROOT / path), token, path)
    rates = {(row[0], row[1]) for row in table(source, "awakeningChatterRates", 3)}
    for map_name, entity, key, _ in tables["dialogue"]:
        if key.startswith("lipsync_chatter_combat") and (map_name, entity) not in rates:
            raise AssertionError(f"dialogue: {entity} in {map_name} is given chatter without a rate")
    require(source, 'args.FindKey( "chatter_rate_combat" ) != NULL ||\n\t\t\targs.MatchPrefix( "lipsync_chatter_combat" ) == NULL',
            "a rate only for chatter the speaker has, never over the content's own")
    for written, _ in tables["joints"]:
        if written not in JOINT_MODELS:
            raise AssertionError(f"joints: no model is recorded for {written}")
    for row in tables["mirrored"]:
        if row[0] not in JOINT_MODELS:
            raise AssertionError(f"mirrored: no model is recorded for {row[0]}")

    # Every correction is switched off outside the campaign and by one setting.
    require(source, "return !gameLocal.isMultiplayer && g_awakeningContentRepairs.GetBool() && FS_AwakeningActive();", SOURCE)
    for function in ("Awakening_RestoreDialogueKeys", "Awakening_RecordedLine", "Awakening_IntendedJoint",
                     "Awakening_IntendedEffectJoint", "Awakening_IntendedEffect", "Awakening_PrecacheContentRepairs",
                     "Awakening_CorrectEntitySounds", "Awakening_SpeechNames", "Awakening_UnwrittenLine"):
        body = source[source.find(f"{function}("):]     # its definition comes before any use
        body = body[:body.find("\n}\n")]
        require(body, "Awakening_ContentRepairsActive()", function)
    # A key or sound the content does supply is never replaced.
    require(source, "args.FindKey( line.key ) != NULL", SOURCE)
    # A declaration the engine made up for a missing name does not count as supplied.
    require(source, "return decl != NULL && !decl->IsImplicit() && decl->GetState() != DS_DEFAULTED;", SOURCE)
    require(source, "if ( Awakening_SoundDeclared( line.stale ) || !Awakening_SoundDeclared( line.recorded ) ) {", SOURCE)
    require(source, "( !sound.leftover && Awakening_SoundPlayable( sound.written ) )", SOURCE)
    require(source, "ent->spawnArgs.FindKey( key ) != NULL", SOURCE)

    game_local = read(ROOT / "src/game/Game_local.cpp")
    require(game_local, '#include "awakening/ContentRepairs.inl"', "Game_local.cpp")
    spawn = game_local[game_local.find("void idGameLocal::SpawnMapEntities("):]
    defaults = spawn.find("args.SetDefaults( &(entityDef->dict) );")
    restore = spawn.find("Awakening_RestoreDialogueKeys( args );")
    inhibit = spawn.find("InhibitEntitySpawn( args )")
    if not 0 <= defaults < restore < inhibit:
        raise AssertionError("SpawnMapEntities must restore dialogue keys after the definition's defaults")
    # entity sounds are corrected wherever an entity's media is gathered
    if game_local.count("Awakening_CorrectEntitySounds(") != game_local.count("Awakening_CorrectLateMissionMedia(") or \
            game_local.count("Awakening_CorrectEntitySounds(") != 3:
        raise AssertionError("Game_local.cpp must correct entity sounds at the spawn and at both precache passes")
    # speech is redirected where a line starts, with and without a head
    require(read(ROOT / "src/game/LipSync.cpp"),
            "StartSoundShader( declManager->FindSound( speechSound ? speechSound : lipSync->GetName() )", "StartLipSyncing")
    require(read(ROOT / "src/game/LipSync.cpp"), "lipSync = declManager->FindLipSync( lipSyncName );", "StartLipSyncing")
    require(read(ROOT / "src/game/ai/AI.cpp"),
            "StartSoundShader (declManager->FindSound ( speechSound ? speechSound : lipsync )", "idAI::Speak")
    late = read(ROOT / "src/game/awakening/LateMissions.inl")
    require(late, 'awakeningM08Version4 = "maps/game/m08_cryofac.openq4-v4.script"', "LateMissions.inl")
    require(late, 'awakeningM08Version5 = "maps/game/m08_cryofac.openq4-v5.script"', "LateMissions.inl")
    require(late, 'awakeningM08Version6 = "maps/game/m08_cryofac.openq4-v6.script"', "LateMissions.inl")
    require(late, "return awakeningM08Version6;", "LateMissions.inl")
    require(late, "cryoProgram.Icmp( awakeningM08Version6 ) == 0", "LateMissions.inl")
    require(late, "const bool cryoVersion5 = cryoVersion6 || path.Icmp( awakeningM08Version5 ) == 0;",
            "Cryofac revision 6 builds on revision 5")
    # revision 6: the Valkaryne's ceiling drop in the freezer
    for before, after in M08_V6_EDITS:
        require(late, '{ "%s",' % before.replace('"', '\\"').replace("\n", "\\n"), "LateMissions.inl M08 v6 anchors")
        require(late, after, "LateMissions.inl M08 v6 edits")
    require(late, '!idStr::Cmp( args.GetString( "origin" ), "-1552 -584 -832" )', "the freezer Valkaryne's facing")
    require(late, 'args.Set( "angle", "111" );', "the freezer Valkaryne's facing")
    require(late, "cryoProgram.Icmp( awakeningM08Version4 ) == 0", "LateMissions.inl")
    require(late, "cryoProgram.Icmp( awakeningM08Version5 ) == 0", "LateMissions.inl")
    require(late, "const bool cryoVersion4 = cryoVersion5 || path.Icmp( awakeningM08Version4 ) == 0;",
            "Cryofac revision 5 builds on revision 4")
    for before, after in M08_V5_EDITS:
        require(late, '{ "%s",' % before.replace('"', '\\"'), "LateMissions.inl M08 v5 anchors")
        require(late, after.replace('"', '\\"'), "LateMissions.inl M08 v5 edits")
    for line, speaker, reply in CRYOFAC_REPLIES:
        require(late, f'aiSpeakWait( ${speaker}, \\"lipsync_{reply}\\" );', "LateMissions.inl v4 edits")
    # Cryofac's opening: the squad and Navajas's first mark move out of the
    # parked speeders, only from the recovered map's own placements.
    for name, before, after in (("tak", "-2288 -6432 768", "-2224 -6480 768"),
                                ("navajas", "-2048 -6456 768", "-2096 -6470 768"),
                                ("navajas_intropos_1", "-2120 -6352 768", "-2120 -6408 768")):
        if not re.search(r'\{\s*"%s",\s*"%s",\s*"%s"\s*\}' % (name, before, after), late):
            raise AssertionError(f"LateMissions.inl must move Cryofac's {name} from {before} to {after}")
    # only Tak opens the cryodoors: their seal panels take no input
    require(late, '!idStr::Icmp( args.GetString( "gui" ), "guis/common/strogg/generic_seal.gui" )', "Cryofac seals")
    require(late, 'args.SetBool( "gui_noninteractive", true );', "Cryofac seals")
    require(late, "Awakening_CorrectCryofacEntity( args );", "Awakening_DirectLateMissionEntity")
    # the second ice wall's meshes pass napalm on to its buried damage volume
    details = read(ROOT / "src/game/awakening/LateMissionDetails.inl")
    require(details, 'gameLocal.FindEntity( "door_ice_damage_2" )', "Awakening_StartCryofacDetails")
    require(details, "mesh->SetDamageEntity( volume );", "Awakening_StartCryofacDetails")
    require(details, "Awakening_StartCryofacDetails();", "Awakening_StartLateMissionDetails")
    require(read(ROOT / "src/game/Misc.cpp"),
            'sound = Awakening_RecordedLine( spawnArgs.GetString( "snd_radiochatter", "" ) );', "idFuncRadioChatter")
    # a radio line nothing declares stays silent instead of sounding the missing-sample tone
    require(read(ROOT / "src/game/Misc.cpp"), "if ( Awakening_UnwrittenLine( sound ) ) {", "idFuncRadioChatter")
    require(source, "if ( Awakening_SoundDeclared( sound ) ) {", "Awakening_UnwrittenLine")
    actor = read(ROOT / "src/game/Actor.cpp")
    require(actor, "eyeOffsetJoint = Awakening_IntendedJoint( headAnimator, jointname );", "idActor eye joint")
    require(actor, 'eyeOffsetJoint = Awakening_IntendedJoint( &animator, spawnArgs.GetString( "joint_eyeOffset" ) );',
            "idActor::Restore")
    blend = read(ROOT / "src/game/anim/Anim_Blend.cpp")
    require(blend, "effectJoint = Awakening_IntendedEffectJoint( ent, command.joint->c_str(), effectJointOffset );",
            "FC_FX")
    require(blend, "const idDecl *intendedEffect = Awakening_IntendedEffect( ent, command.string->c_str() );", "FC_FX")
    # the replacement effects load with the map, on a new game and on a restore
    if game_local.count("Awakening_PrecacheContentRepairs();") != 2:
        raise AssertionError("Game_local.cpp must precache the content repairs on map start and on restore")
    # the failure warning must survive for every joint nobody listed
    require(blend, 'idStr error = "Failed to play effect";', "FC_FX")
    commands = read(ROOT / "src/game/gamesys/SysCmds.cpp")
    require(commands, 'cmdSystem->AddCommand( "openq4_testSpeak"', "SysCmds.cpp")
    require(commands, "eyeHeight=%.1f", "aiDumpState")

    # The m01 battle radio: every hook wraps the scene it names, and the script
    # is compiled only for the two trench maps, beside the map's own program.
    radio = read(ROOT / M01_RADIO)
    hooks = re.findall(r'\{\s*"(maps/game/[^"]+)",\s*"([^"]+)",\s*"([^"]+)",\s*"oq4_m01_radio::(\w+)"\s*\}', radio)
    if len(hooks) != 11:
        raise AssertionError(f"{M01_RADIO}: expected 11 scene hooks, found {len(hooks)}")
    placement = read(ROOT / M01_RADIO_SCRIPT)
    for map_name, entity, call, placed in hooks:
        body = re.search(r"void\s+" + placed + r"\s*\(\s*\)\s*\{(.*?)\n\}", placement, re.S)
        if not body:
            raise AssertionError(f"{M01_RADIO_SCRIPT}: no function '{placed}'")
        if not re.search(r"m04_stranarus_trench::" + re.escape(call) + r"\s*\(\s*\)", body.group(1)):
            raise AssertionError(f"{M01_RADIO_SCRIPT}: '{placed}' does not run the scene '{call}'")
    require(radio, 'Awakening_SoundDeclared( "vo_4_2_2_1" )', M01_RADIO)
    require(radio, "anchors != expected", M01_RADIO)
    require(radio, "gameLocal.program.CompileFile( awakeningM01RadioScript );", M01_RADIO)
    require(game_local, '#include "awakening/M01Radio.inl"', "Game_local.cpp")
    require(game_local, "Awakening_DirectM01Radio( args );", "Game_local.cpp")
    tables["m01radio"] = [tuple(hook) for hook in hooks]
    tables["m01lines"] = [(line,) for line in re.findall(r'oq4Radio\(\s*"(vo_4_[0-9_]+)"', placement)]
    if len(tables["m01lines"]) != len(set(tables["m01lines"])):
        raise AssertionError(f"{M01_RADIO_SCRIPT}: a draft line is placed twice")

    # The m01 squad's combat barks: chatter the classes lack, added on the map
    # entity before the re-voice swap, waiting for squadmates and the radio.
    tables["squadbarks"] = table(source, "awakeningSquadBarks", 3)
    tables["squadrates"] = table(source, "awakeningSquadChatterRates", 2)
    start = source.find("awakeningSquadBarks[] = {")
    flags = re.findall(r'\{\s*"[^"]*",\s*"[^"]*",\s*"[^"]*",\s*(true|false)\s*\}', source[start:source.find("\n};", start)])
    if len(flags) != len(tables["squadbarks"]):
        raise AssertionError("awakeningSquadBarks: every row needs its recorded-only-in-openQ4 flag")
    tables["squadbarks"] = [row + (flag,) for row, flag in zip(tables["squadbarks"], flags)]
    if len({row[:3] for row in tables["squadbarks"]}) != len(tables["squadbarks"]):
        raise AssertionError("awakeningSquadBarks: a line is listed twice in one family")
    rated = {row[0] for row in tables["squadrates"]}
    if rated != {row[0] for row in tables["squadbarks"]}:
        raise AssertionError("awakeningSquadChatterRates must rate exactly the classes that bark")
    for classname, family, _, _ in tables["squadbarks"]:
        if family not in ("lipsync_chatter_combat", "lipsync_chatter_turret", "lipsync_victory"):
            raise AssertionError(f"awakeningSquadBarks: {classname} '{family}' is no key family the game speaks")
    body = source[source.find("static void Awakening_AddSquadBarks("):]
    body = body[:body.find("\n}\n")]
    require(body, "Awakening_ContentRepairsActive()", "Awakening_AddSquadBarks")
    require(body, 'args.FindKey( "chatter_rate_combat" ) != NULL', "Awakening_AddSquadBarks")
    require(body, "Awakening_RevoicedSound( bark.line ) == bark.line", "Awakening_AddSquadBarks")
    correct = source[source.find("void Awakening_CorrectEntitySounds("):]
    if not 0 <= correct.find("Awakening_AddSquadBarks( args );") < correct.find("Awakening_SwapRevoicedSounds( args );"):
        raise AssertionError("the squad's barks must be added before the re-voice swap")
    require(source, "if ( idFuncRadioChatter::IsPlaying() ) {", "Awakening_SquadChatter")
    # The squad's combat barks: a persona's retail set, edited before idEntity::Spawn copies it.
    tables["personabarks"] = table(source, "awakeningPersonaBarks", 4)
    groups = [(row[0], row[1]) for row in tables["personabarks"]]
    for kind in (lambda g: g[0], lambda g: g):
        runs = [kind(g) for i, g in enumerate(groups) if i == 0 or kind(g) != kind(groups[i - 1])]
        if len(runs) != len(set(runs)):
            raise AssertionError("awakeningPersonaBarks: each persona's rows, and each of its families' rows, must be together")
    if {row[0] for row in tables["personabarks"]} != set(PERSONA_BARK_VOICES):
        raise AssertionError(f"awakeningPersonaBarks: expected the personas {sorted(PERSONA_BARK_VOICES)}")
    if len({row[3] for row in tables["personabarks"]}) != len(tables["personabarks"]):
        raise AssertionError("awakeningPersonaBarks: a line is listed twice")
    entity = read(ROOT / "src/game/Entity.cpp")
    persona_edit = entity.find("dict = Awakening_PersonaArgs( spawnArgs, *dict, editedPersona );")
    if not 0 <= persona_edit < entity.find("spawnArgs.Copy ( *dict );"):
        raise AssertionError("Entity.cpp must edit the speaker's persona before its keys are copied")
    body = source[source.find("const idDict *Awakening_PersonaArgs("):]
    body = body[:body.find("\n}\n")]
    require(body, "Awakening_PersonaFamilyRevoiced( first )", "Awakening_PersonaArgs")
    require(body, "Awakening_ContentRepairsActive()", "Awakening_PersonaArgs")
    ai = read(ROOT / "src/game/ai/AI.cpp")
    require(ai, "chatter = Awakening_SquadChatter( this, chatter );", "idAI::UpdateChatter")
    restore = ai[ai.find("void idAI::Restore("):]
    require(restore[:restore.find("\n}\n")], 'chatterRateCombat = SEC2MS ( spawnArgs.GetFloat ( "chatter_rate_combat", "0" ) );',
            "idAI::Restore")

    # The finale's revisions 5 and 6 (docs/dev/awakening-missions.md, "M09
    # revision 5" and "M09 revision 6"). Fresh starts compile revision 6; a
    # save keeps the revision it was made with, so revision 5 stays as it is.
    require(late, 'awakeningM09Version5 = "maps/game/m09_valkaryne.openq4-v5.script"', "LateMissions.inl")
    require(late, 'awakeningM09Version6 = "maps/game/m09_valkaryne.openq4-v6.script"', "LateMissions.inl")
    require(late, "gameLocal.program.CompileFile( awakeningM09Version6 );", "Awakening_PrepareLateMission")
    require(late, 'worldArgs.Set( "call", "oq4_m09_v6::main" );', "Awakening_PrepareLateMission")
    require(late, "const bool version4 = version5 || path.Icmp( awakeningM09Version4 ) == 0;",
            "revision 5 builds on revision 4")
    require(late, "const bool version5 = version6 || path.Icmp( awakeningM09Version5 ) == 0;",
            "revision 6 builds on revision 5")
    require(late, 'source.Replace( "namespace oq4_m09_v5", "namespace oq4_m09_v6" );', "revision 6 namespace")
    sixth = late[late.index("sixthFinaleEdits[] = {"):]
    for before, after in M09_V6_EDITS:
        require(sixth, before, "LateMissions.inl v6 anchors")
        require(sixth, after, "LateMissions.inl v6 edits")
    # the helper's body is replaced before the new function, which repeats it, is added
    if sixth.index('"thread openq4_escortObjective();"') > sixth.index("void openq4_escortObjective()"):
        raise AssertionError("LateMissions.inl: revision 6 adds openq4_escortObjective before replacing the helper's body")
    for before, after in M09_V5_EDITS:
        require(late, before, "LateMissions.inl v5 anchors")
        require(late, after, "LateMissions.inl v5 edits")
    require(late, 'args.Set( "call", va( "%sopenq4_valk01_retreat", finaleNamespace ) );', "trigger_once_77")
    require(late, 'const char *finaleNamespace = finaleVersion6 ? "oq4_m09_v6::" :', "revision 6 callbacks")
    for relay, call in M09_ONCE_RELAYS:
        require(late, f'!idStr::Icmp( args.GetString( "name" ), "{relay}" )', "call-panel relays")
        require(late, f'!idStr::Icmp( args.GetString( "call" ), "map_m09::{call}" )', "call-panel relays")
    require(details, 'args.Set( "call", va( "%s::%s", finaleNamespace, panel.callback ) );',
            "seal panels call the compiled revision")
    require(details, 'gameLocal.program.FindFunction( "oq4_m09_v6::main" ) ? "oq4_m09_v6"', "seal panels")
    require(details, 'gameLocal.program.FindFunction( "oq4_m09_v5::main" ) ? "oq4_m09_v5"', "seal panels")

    # The bio-processing facility's revision 3.
    m05 = read(ROOT / "src/game/awakening/MissionM05M06.inl")
    require(m05, "if ( bioVersion3 && !Awakening_CorrectSource( level, awakeningBioV3,", "revision 3 builds on 1 and 2")
    require(m05, 'map.Icmp( "maps/game/m05_bio" ) == 0 ? 4 : map.Icmp( "maps/game/m06_mcc_invasion" ) == 0 ? 3 : 2;',
            "fresh M05 starts compile revision 4, MCC invasion revision 3")
    # Revision 4 builds on 3, and v3 saves still recompile v3.
    require(m05, 'const bool bioVersion4 = file.Icmp( "maps/game/m05_bio.openq4-v4.script" ) == 0;', "MissionM05M06.inl")
    require(m05, 'const bool bioVersion3 = bioVersion4 || file.Icmp( "maps/game/m05_bio.openq4-v3.script" ) == 0;',
            "revision 4 includes revision 3")
    require(m05, "if ( bioVersion4 && !Awakening_CorrectSource( level, awakeningBioV4,", "revision 4 builds on 3")
    require(m05, r'"\t\t\taiSpeak( $redshirt2, \"lipsync_mitch_nothinggd\" );\n\t\t}" }', "Mitchell after the lift")
    require(m05, r'"\t\taiSpeak( $redshirt2, \"lipsync_mitch_chkdoor\" );\n\t\tsys.wait( 2 );" }', "the first wave's door")
    require(m05, '{ "//sys.trigger( $gruntintro_speaker ); // WHY DON\'T YOU WORK", "sys.trigger( $gruntintro_speaker );" }',
            "the grunt stinger")
    require(m05, r'"\t\t\taiSpeakWait( $redshirt2, \"lipsync_mitch_whatdonestrg\" );\n\t\t}\n\t\t$redshirt2.setLeader( $player1 );" }',
            "Mitchell follows after the lift either way")
    for line in M05_TAK_LINES:
        require(m05, f'openq4_takTracksStrauss( \\"{line}\\" );', "radioBattle1")
    require(m05, "$redshirt2.isSpeaking() || $squadx1.isSpeaking() || $squadx2.isSpeaking()", "radioBattle1 waits")
    require(m05, 'args.Set( "def_persona", "persona_marine_5_helmet" );', "Toalson's persona")
    require(m05, 'args.Set( "override_head", args.GetString( "def_head" ) );', "Toalson keeps his helmet")

    # The prison's revision 4.
    m04 = read(ROOT / "src/game/awakening/MissionM04.inl")
    missions = read(ROOT / "src/game/awakening/MissionScripts.inl")
    require(missions, '#include "MissionM04.inl"', "MissionScripts.inl")
    require(missions, "if ( Awakening_LoadM04MissionScript( filename, source ) ) {", "saves recompile revision 4")
    require(missions, "filename = Awakening_M04MissionScriptName( filename );", "fresh M04 starts compile revision 4")
    require(m04, '"maps/game/m04_prison.openq4-v4.script"', "MissionM04.inl")
    for anchor in M04_V4_ANCHORS:
        escaped = anchor.replace("\\", "\\\\").replace('"', '\\"').replace("\t", "\\t").replace("\n", "\\n")
        require(m04, '{ "' + escaped + '"', "revision 4 anchors")
    require(m04, "sys.trigger( $cellblock2_prisoner_7 );", "the seventh prisoners")
    require(m04, "sys.trigger( $cellblock3_prisoner_7 );", "the seventh prisoners")
    require(m04, "thread secRoomNag();", "Tak's radio reminders")
    require(m04, 'failure = sys.spawn( \\"item_objectivefailed\\" );', "Tak's death fails the mission")
    require(m04, 'openq4TakFailTitle = $item_objective_2.getKey( \\"objectivetitle\\" );', "the failure's title")
    require(m04, "sys.trigger( $objective_controlroom );", "the control-room objective")
    for line in M04_MARKSWELL_LINES:
        require(m04, f'aiSpeakWait( $markswell, \\"{line}\\" );', "Markswell's urging")
    require(m04, 'aiSpeak( $mitchell_RS, \\"lipsync_mitch_theresome\\" );', "the lift warning")
    campaign = read(ROOT / "src/game/awakening/CampaignRepairs.inl")
    require(campaign, "\t\tAwakening_RepairPrisonerPose( args );", "chapter 4 repairs the prisoners' poses")
    require(campaign, 'const char *modelName = tube ? "model_char_marine_naked" : "model_char_q4x_marine";', "poses")
    require(campaign, 'args.Set( "classname", "char_marine_naked" );', "the tube marines")
    require(campaign, 'args.Set( "oq4_activatePose", pose );', "poses")
    repairs = read(ROOT / "src/game/awakening/ContentRepairs.inl")
    require(repairs, 'if ( idStr::Icmp( pose, "speeder_idle" ) != 0 || !args.GetString( "bind" )[ 0 ] ) {',
            "only bound riders take the seated pose")
    require(read(ROOT / "src/game/Game_local.cpp"),
            "\t\tAwakening_RestoreDialogueKeys( args );\n\t\tAwakening_RestoreActivationPose( args );",
            "riders' poses are restored after their definition's defaults")
    require(read(ROOT / "src/game/ai/AI_States.cpp"),
            'spawnArgs.GetString ( "oq4_activatePose", "", &triggerAnim ) && *triggerAnim && '
            'HasAnim ( ANIMCHANNEL_TORSO, triggerAnim ) ) {\n\t\tScriptedAnim ( triggerAnim, 4, true, false );',
            "a triggered actor holds its repaired pose")

    # The Awakening is single player only. One game module serves both modes
    # (CORE-07), so every repair runs behind a guard that refuses network play.
    if (ROOT / "src/mpgame").exists():
        raise AssertionError("src/mpgame is retired; the game tree is src/game")
    repairs = read(ROOT / "src/game/awakening/ContentRepairs.inl")
    require(repairs, "static bool Awakening_ContentRepairsActive( void ) {\n"
            "\treturn !gameLocal.isMultiplayer && g_awakeningContentRepairs.GetBool() && FS_AwakeningActive();",
            "the content repairs never run in network play")
    return tables


# ---- the player's content ----------------------------------------------------

def strip_comments(text: str) -> str:
    # One left-to-right pass: a "//****" banner opens no block comment, and
    # comment markers inside strings stay text.
    def keep(match: re.Match) -> str:
        token = match.group(0)
        return token if token.startswith('"') else "\n" * token.count("\n")
    return re.sub(r'//[^\n]*|/\*.*?\*/|"(?:[^"\\\n]|\\.)*"', keep, text, flags=re.S)


def block(text: str, start: int) -> str:
    depth, index = 1, start
    while depth and index < len(text):
        depth += text[index] == "{"
        depth -= text[index] == "}"
        index += 1
    return text[start:index - 1]


class Content:
    def __init__(self, awakening: Path, retail: Path):
        self.roots = (awakening, retail)
        self.awakening = awakening
        self.defs: dict[str, dict[str, str]] = {}
        self.models: dict[str, dict] = {}
        for root in (retail, awakening):        # the expansion's definitions win
            for path in sorted((root / "def").rglob("*.def")):
                text = strip_comments(read(path))
                for match in re.finditer(r"^\s*entityDef\s+(\S+)\s*\{", text, re.M):
                    body = block(text, match.end())
                    self.defs[match.group(1).lower()] = {
                        key.lower(): value for key, value in re.findall(r'"([^"]*)"\s+"([^"]*)"', body)}
                for match in re.finditer(r"^\s*model\s+(\S+)\s*\{", text, re.M):
                    body = block(text, match.end())
                    inherit = re.search(r"^\s*inherit\s+(\S+)", body, re.M)
                    mesh = re.search(r"^\s*mesh\s+(\S+)", body, re.M)
                    self.models[match.group(1).lower()] = {
                        "inherit": inherit.group(1).lower() if inherit else None,
                        "mesh": mesh.group(1).strip('"').replace("\\", "/") if mesh else None,
                        "body": body,
                    }
        self.sounds: dict[str, str] = {}
        for root in self.roots:
            for path in (root / "sound").rglob("*.sndshd"):
                text = strip_comments(read(path))
                for match in re.finditer(r"^\s*sound\s+(\S+)\s*\{", text, re.M):
                    self.sounds.setdefault(match.group(1).lower(), block(text, match.end()))

    def keys(self, name: str, seen: set[str] | None = None) -> dict[str, str]:
        seen = seen if seen is not None else set()
        name = name.lower()
        if name in seen or name not in self.defs:
            return {}
        seen.add(name)
        own = self.defs[name]
        merged: dict[str, str] = {}
        for key in sorted(own, reverse=True):   # every "inherit*" key adds a parent
            if key.startswith("inherit"):
                merged.update(self.keys(own[key], seen))
        merged.update(own)
        return merged

    def map_entity(self, map_name: str, entity: str) -> dict[str, str]:
        text = read(self.awakening / f"{map_name}.map")
        index = text.lower().find(f'"name" "{entity.lower()}"')
        if index < 0:
            raise AssertionError(f"{map_name}: no entity '{entity}'")
        start = text.rfind("\n{", 0, index)
        end = text.find("\n}", index)
        return {key.lower(): value for key, value in re.findall(r'"([^"]*)"\s+"([^"]*)"', text[start:end])}

    def has_sample(self, sound: str) -> bool:
        body = self.sounds.get(sound.lower(), "")
        for sample in re.findall(r"(sound/\S+\.(?:wav|ogg))", body, re.I):
            relative = sample.replace("\\", "/")
            # voice-over lives under the language's folder: sound/vo -> sound/vo_english
            localized = re.sub(r"^sound/vo/", "sound/vo_english/", relative, flags=re.I)
            for root in self.roots:
                for candidate in (relative, localized):
                    path = root / candidate
                    if path.is_file() or path.with_suffix(".ogg").is_file() or path.with_suffix(".wav").is_file():
                        return True
        return False

    def playable(self, sound: str) -> bool:
        """A declared sound with its sample, or a sample named by its path."""
        if "/" not in sound:
            return self.has_sample(sound)
        relative = sound.replace("\\", "/")
        localized = re.sub(r"^sound/vo/", "sound/vo_english/", relative, flags=re.I)
        return any((root / candidate).is_file() for root in self.roots for candidate in (relative, localized))

    def joints(self, model: str) -> list[str]:
        seen = set()
        while model and model not in seen:
            seen.add(model)
            info = self.models.get(model.lower())
            if not info:
                break
            if info["mesh"]:
                for root in (self.awakening, self.roots[1]):
                    path = root / info["mesh"]
                    if path.is_file():
                        body = re.search(r"joints\s*\{(.*?)\n\}", read(path), re.S)
                        return re.findall(r'^\s*"([^"]+)"', body.group(1), re.M) if body else []
                raise AssertionError(f"{model}: mesh {info['mesh']} not found")
            model = info["inherit"]
        raise AssertionError(f"No mesh for model {model}")


def check_m05_revision3(content: "Content") -> None:
    """Each repair still meets the content it was written for."""
    script = read(content.awakening / M05_SCRIPT).replace("\r\n", "\n")
    for anchor in M05_V3_ANCHORS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M05_SCRIPT}: revision 3 anchor {anchor!r} matches {script.count(anchor)} times")
    live = strip_comments(script)
    body = block(script, script.index(M05_V3_ANCHORS[2]) + len(M05_V3_ANCHORS[2]))
    if strip_comments(body).strip():
        raise AssertionError(f"{M05_SCRIPT}: radioBattle1 has a body again; revision 3 would replace it")
    for token in ("thread radioBattle1();", 'sys.killthread( "map_m05::radioBattle1" );',
                  "$redshirt2.setOrigin( $tar_redshirt2_el2_bottom.getOrigin() );"):
        if token not in live:
            raise AssertionError(f"{M05_SCRIPT}: no longer has {token!r}")
    text = read(content.awakening / f"{M05_MAP}.map")
    speaker = content.map_entity(M05_MAP, "gruntintro_speaker")
    if speaker.get("classname") != "speaker" or speaker.get("s_waitfortrigger") != "1":
        raise AssertionError(f"{M05_MAP}: gruntintro_speaker no longer waits for a trigger")
    shader = speaker.get("s_shader", "").lower()
    samples = re.findall(r"^\s*(sound/\S+)", content.sounds.get(shader, ""), re.M)
    if not samples or not any((root / sample).with_suffix(ext).is_file()
                              for root in content.roots for sample in samples for ext in (".ogg", ".wav")):
        raise AssertionError(f"{M05_MAP}: the grunt stinger {shader!r} has no recording")
    if re.search(r'"target\d*" "gruntintro_speaker"', text) or "$gruntintro_speaker" in live:
        raise AssertionError(f"{M05_MAP}: something plays gruntintro_speaker already")
    writers = read(content.awakening / M05_VO_SCRIPT)
    for line in M05_TAK_LINES:
        stem = line[3:]
        if not re.search(r"void\s+VO_" + stem + r"\s*\([^)]*\)\s*\{\s*//Tak:", writers):
            raise AssertionError(f"{M05_VO_SCRIPT}: {stem} is not one of Tak's lines")
        if not content.has_sample(line):
            raise AssertionError(f"{M05_MAP}: {line} has no recording")
        if stem in live or stem in text:
            raise AssertionError(f"{M05_MAP}: something plays {line} already")
    toalson = content.map_entity(M05_MAP, "redshirt1")
    if toalson.get("def_persona") != "persona_marine_5_helmet_tech":
        raise AssertionError(f"{M05_MAP}: redshirt1's persona changed; the repair is obsolete")
    if "persona_marine_5_helmet_tech" in content.defs or "persona_marine_5_helmet" not in content.defs:
        raise AssertionError("persona.def: marine 5's helmeted personas changed")
    if not content.keys(toalson["classname"]).get("def_head"):
        raise AssertionError(f"{toalson['classname']}: no class head for Toalson to keep")
    # revision 4: the wave anchor, and Mitchell's two lines: his in the
    # writers' list and in their order, recorded, keyed on him, and unplayed
    if script.count(M05_V4_WAVE_ANCHOR) != 1:
        raise AssertionError(f"{M05_SCRIPT}: the first wave's anchor matches {script.count(M05_V4_WAVE_ANCHOR)} times")
    going_in = "\tvoid goingIn()\n\t{"
    if "$redshirt2.setLeader( $null_entity );" not in block(script, script.index(going_in) + len(going_in)):
        raise AssertionError(f"{M05_SCRIPT}: Mitchell no longer stays in the storage room for the waves")
    order = [name.lower() for name in re.findall(r"void\s+VO_(\w+)\s*\(", writers)]
    mitchell = content.map_entity(M05_MAP, "redshirt2")
    keys = content.keys(mitchell["classname"])
    keys.update(mitchell)
    for stem, before in M05_V4_LINES:
        if not re.search(r"void\s+VO_" + stem + r"\s*\([^)]*\)\s*\{\s*//Mitchell:", writers):
            raise AssertionError(f"{M05_VO_SCRIPT}: {stem} is not one of Mitchell's lines")
        if before and order.index(stem) != order.index(before) + 1:
            raise AssertionError(f"{M05_VO_SCRIPT}: the writers no longer place {stem} directly after {before}")
        line = keys.get(f"lipsync_{stem}")
        if not line or not content.has_sample(line):
            raise AssertionError(f"{M05_MAP}: redshirt2 cannot speak lipsync_{stem}")
        if stem in live:
            raise AssertionError(f"{M05_SCRIPT}: something plays {stem} already")


def model_anims(content: "Content", model: str) -> set[str]:
    names: set[str] = set()
    seen: set[str] = set()
    model = model.lower()
    while model and model not in seen and model in content.models:
        seen.add(model)
        names.update(name.lower() for name in re.findall(r"^\s*anim\s+(\S+)", content.models[model]["body"], re.M))
        model = content.models[model]["inherit"]
    return names


def check_m04_revision4(content: "Content") -> None:
    """Each repair still meets the content it was written for."""
    script = read(content.awakening / M04_SCRIPT).replace("\r\n", "\n")
    for anchor in M04_V4_ANCHORS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M04_SCRIPT}: revision 4 anchor {anchor!r} matches {script.count(anchor)} times")
    live = strip_comments(script)
    text = read(content.awakening / f"{M04_MAP}.map")

    def triggered(name: str) -> bool:
        return bool(re.search(r'"target\d*" "' + re.escape(name) + '"', text, re.I) or
                    re.search(r"sys\.trigger\(\s*\$" + re.escape(name) + r"\s*\)", live, re.I))

    if '"name" "item_objectivefailed_3"' in text:
        raise AssertionError(f"{M04_MAP}: Tak's failure item exists now; revision 4's is obsolete")
    tak = content.map_entity(M04_MAP, "tak")
    if tak.get("script_death") != "takDies":
        raise AssertionError(f"{M04_MAP}: Tak's death no longer calls takDies")
    if content.map_entity(M04_MAP, "item_objective_2").get("classname") != "item_objective":
        raise AssertionError(f"{M04_MAP}: item_objective_2 is no longer the mission's objective")
    if content.map_entity(M04_MAP, "objective_controlroom").get("classname") != "item_objective" or \
            triggered("objective_controlroom") or not triggered("objectivecomplete_controlroom"):
        raise AssertionError(f"{M04_MAP}: the control-room objective is given, or no longer completed")
    for block_name in ("cellblock2", "cellblock3"):
        seventh = content.map_entity(M04_MAP, f"{block_name}_prisoner_7")
        if seventh.get("hide") != "1" or triggered(f"{block_name}_prisoner_7") or not triggered(f"{block_name}_prisoner_6"):
            raise AssertionError(f"{M04_MAP}: {block_name}_prisoner_7 is released already, or the sixth no longer is")
    if re.search(r"\bthread\s+secRoomNag\b|\bsecRoomNag\s*\(\s*\)\s*;", live) or \
            'sys.killthread( "secRoomNag" );' not in live:
        raise AssertionError(f"{M04_SCRIPT}: something starts secRoomNag, or nothing stops it")
    for line in M04_MARKSWELL_LINES:
        if line in live or line in text:
            raise AssertionError(f"{M04_MAP}: something plays {line} already")
        sound = content.keys("char_marine_npc_markswell_prison1").get(line)
        if not sound or not content.has_sample(sound):
            raise AssertionError(f"{M04_MAP}: Markswell's {line} has no recording")
    if "$mitchell.remove();" not in live or content.map_entity(M04_MAP, "mitchell_RS").get("classname") != \
            content.map_entity(M04_MAP, "mitchell").get("classname"):
        raise AssertionError(f"{M04_MAP}: the lift warning's Mitchell changed")
    stock = model_anims(content, content.keys("char_marine_unarmed").get("model", ""))
    for pose, model in M04_POSES.items():
        if pose not in model_anims(content, model):
            raise AssertionError(f"{model}: no longer has the {pose} pose")
        if pose in stock:
            raise AssertionError(f"char_marine_unarmed: has {pose} itself now; the model repair is obsolete")
    if content.keys("char_q4x_marine_unarmed").get("model", "").lower() != "model_char_q4x_marine":
        raise AssertionError("char_q4x_marine_unarmed: no longer the expansion's model for the unarmed marine")
    posed = re.findall(r'"classname" "char_marine_unarmed"[^}]*?"on_activate" "(\w+)"', text)
    if len([pose for pose in posed if pose in M04_POSES]) < 20:
        raise AssertionError(f"{M04_MAP}: fewer posed prisoners than revision 4 was written for")


def check_m07_riders(content: "Content") -> None:
    """m07_race1's riders name speeder_idle, which nothing else plays on them."""
    for race, riders in (("m07_race1", ("tak", "darnell")), ("m07_race2", ("tak_cine", "darnell_cine", "dekard_cine"))):
        map_name = f"maps/game/{race}"
        for rider in riders:
            args = content.map_entity(map_name, rider)
            if args.get("on_activate") != "speeder_idle" or not args.get("bind"):
                raise AssertionError(f"{map_name}: {rider} no longer rides with speeder_idle")
            model = content.keys(args["classname"]).get("model", "")
            if "speeder_idle" not in model_anims(content, model):
                raise AssertionError(f"{model}: no longer has speeder_idle")
    race1 = strip_comments(read(content.awakening / "maps/game/m07_race1.script"))
    if re.search(r"\$(tak|darnell)\b", race1):
        raise AssertionError("maps/game/m07_race1.script: scripts its riders now; the pose repair may be obsolete")


def check_m09_taunts(content: "Content") -> None:
    """The fight's taunts are global speakers nothing else plays, each recorded."""
    text = read(content.awakening / f"{M09_MAP}.map")
    live = strip_comments(read(content.awakening / M09_SCRIPT))
    for name in M09_TAUNTS:
        speaker = content.map_entity(M09_MAP, name)
        if speaker.get("classname") != "speaker" or speaker.get("s_global") != "1" or speaker.get("s_waitfortrigger") != "1":
            raise AssertionError(f"{M09_MAP}: {name} is not a global speaker waiting for a trigger")
        if re.search(r'"(?!name")[^"]+" "' + re.escape(name) + '"', text, re.I) or re.search(r"\$" + name + r"\b", live):
            raise AssertionError(f"{M09_MAP}: something already plays {name}; the taunts would play twice")
        if not content.has_sample(speaker.get("s_shader", "")):
            raise AssertionError(f"{M09_MAP}: {name}'s {speaker.get('s_shader')} has no recording")


def check_m09_finale(awakening: Path) -> None:
    """Each revision 5 repair still answers the installed finale."""
    script = read(awakening / M09_SCRIPT).replace("\r\n", "\n")
    for anchor in M09_V5_ANCHORS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M09_SCRIPT}: revision 5 anchor {anchor!r} matches {script.count(anchor)} times")
    live = strip_comments(script)
    text = read(awakening / f"{M09_MAP}.map")
    entities = []
    for match in re.finditer(r"^\{\n(.*?)^\}", text, re.S | re.M):
        head = match.group(1).split("\n{", 1)[0]       # an entity's keys precede its brushes
        entities.append({key: value for key, value in re.findall(r'^"([^"]*)" "([^"]*)"$', head, re.M)})
    named = {entity.get("name"): entity for entity in entities if "name" in entity}

    def sources(name: str) -> list[str]:
        return [entity.get("name", "?") for entity in entities
                for key, value in entity.items() if value == name and key != "name"]

    # the escape's completion item matches its objective, and nothing collects it
    given, done = named.get("item_objective_2"), named.get("item_objectivecomplete_2")
    if not given or not done or given.get("objectivetitle") != done.get("objectivetitle"):
        raise AssertionError(f"{M09_MAP}: no completion item for item_objective_2's title")
    if sources("item_objectivecomplete_2") or re.search(r"item_objectivecomplete_2\b", live):
        raise AssertionError(f"{M09_MAP}: item_objectivecomplete_2 is collected already; the repair is obsolete")
    if not re.search(r'sys\.getEntity\(\s*"item_objectivecomplete_"\s*\+\s*m\s*\)', live):
        raise AssertionError(f"{M09_SCRIPT}: m10_completeObjective no longer names item_objectivecomplete_<m>")
    # the call panel's relays repeat; the puzzle's own relays already fire once
    panel = named.get("func_elevator_1_call_1", {})
    for relay, call in M09_ONCE_RELAYS:
        entity = named.get(relay, {})
        if relay not in panel.values() or entity.get("call") != f"map_m09::{call}" or "wait" in entity:
            raise AssertionError(f"{M09_MAP}: {relay} is not the call panel's repeating {call} relay")
    for relay in ("trigger_relay_3", "trigger_relay_4", "trigger_relay_22", "trigger_relay_23"):
        if named.get(relay, {}).get("wait") != "-1":
            raise AssertionError(f"{M09_MAP}: {relay} should fire once")
    # the retreat trigger shares the counter, and its spline is the fourth
    if named.get("trigger_once_77", {}).get("call") != "map_m09::valk01_moves" or "spline_valk04" not in named:
        raise AssertionError(f"{M09_MAP}: trigger_once_77 is not the retreat through spline_valk04")
    # (the second tower's typo is its anchor above) both entry points of the
    # shaft explosions
    for trigger, call in (("trigger_once_44", "escapeSeqExplosions"), ("trigger_once_51", "esc_playerEnteredShaft")):
        if named.get(trigger, {}).get("call") != f"map_m09::{call}":
            raise AssertionError(f"{M09_MAP}: {trigger} no longer calls {call}")
    if not re.search(r"esc_playerEnteredShaft\(\)\s*\{[^}]*thread escapeSeqExplosions\(\);", live, re.S):
        raise AssertionError(f"{M09_SCRIPT}: the shaft timeout no longer starts the explosions")

    # Revision 6.
    for anchor in M09_V6_ANCHORS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M09_SCRIPT}: revision 6 anchor {anchor!r} matches {script.count(anchor)} times")

    def function(name: str) -> str:
        body = re.search(r"\nvoid " + name + r"\(\)\s*\{(.*?)\n\}", live, re.S)
        if not body:
            raise AssertionError(f"{M09_SCRIPT}: no function {name}")
        return body.group(1)

    # the first shaft's Valkaryne rides an unseen mover, passive, and only her
    # attack at the z 672 floor plugs her in
    first = named.get("valkaryne01", {})
    if first.get("classname") != "monster_q4x_valkaryne" or first.get("bind") != "mvr_valk01" or first.get("passive") != "1":
        raise AssertionError(f"{M09_MAP}: valkaryne01 is not the passive Valkaryne bound to mvr_valk01")
    if "docked" in function("main") or "docked" not in function("valk01_attacks_player"):
        raise AssertionError(f"{M09_SCRIPT}: the first Valkaryne is plugged in from the start now; the repair is obsolete")
    if "$mvr_valk01.time( 6 );" not in function("valk01_moves"):
        raise AssertionError(f"{M09_SCRIPT}: her splines no longer take six seconds, her walking pace")
    # one checkpoint entity, the lift's and the boss's music, the escape lift
    if named.get("SAVEME_BITCH", {}).get("classname") != "func_savegame":
        raise AssertionError(f"{M09_MAP}: SAVEME_BITCH is not the checkpoint")
    if "SAVEME_BITCH" in function("navajasDies") or "SAVEME_BITCH" in function("esc_elevatorUp"):
        raise AssertionError(f"{M09_SCRIPT}: a checkpoint revision 6 adds is there already")
    for music in ("music_elevator", "music_valk_intro"):
        if named.get(music, {}).get("classname") != "speaker" or named[music].get("s_global") != "1":
            raise AssertionError(f"{M09_MAP}: {music} is not a global music speaker")
    if "music_elevator" in function("valkIntro"):
        raise AssertionError(f"{M09_SCRIPT}: valkIntro handles the lift's music already")
    if named.get("exit_elevator", {}).get("classname") != "func_elevator" or \
            named.get("trigger_once_52", {}).get("call") != "map_m09::esc_playerRidingElevator":
        raise AssertionError(f"{M09_MAP}: the escape lift or its boarding trigger changed")
    # the second shaft's exit: its door shares a locked team and only the pipe trigger unlocks it
    door, top = named.get("func_door_95", {}), named.get("func_door_171", {})
    if not door.get("team") or door.get("team") != top.get("team") or top.get("locked") != "1" or "locked" in door:
        raise AssertionError(f"{M09_MAP}: func_door_95 is no longer locked through func_door_171's team")
    if named.get("trigger_once_105", {}).get("call") != "map_m09::removeValkAttacker01" or \
            len(re.findall(r"\$func_door_95\.lock\( 0 \)", live)) != 1:
        raise AssertionError(f"{M09_MAP}: the second shaft's exit unlocks from more than the pipe trigger now")
    # both opening objectives arrive together
    if not re.search(r"sys\.trigger\( p \);\s*sys\.trigger\( \$obj_project_navajas \);", function_with_args(live, "m10_giveObjective")):
        raise AssertionError(f"{M09_SCRIPT}: m10_giveObjective no longer gives both objectives at once")


def function_with_args(script: str, name: str) -> str:
    """The body of a script function, whatever its parameter list."""
    body = re.search(r"\nvoid " + name + r"\([^)]*\)\s*\{(.*?)\n\}", script, re.S)
    if not body:
        raise AssertionError(f"no script function {name}")
    return body.group(1)


def map_entities(path: Path) -> dict[str, dict[str, str]]:
    entities = {}
    for match in re.finditer(r"^\{\n(.*?)^\}", read(path), re.S | re.M):
        head = match.group(1).split("\n{", 1)[0]       # an entity's keys precede its brushes
        keys = {key: value for key, value in re.findall(r'^"([^"]*)" "([^"]*)"$', head, re.M)}
        if "name" in keys:
            entities[keys["name"]] = keys
    return entities


def check_m08_cryofac(awakening: Path) -> None:
    """Each Cryofac revision 5 repair still answers the installed level."""
    script = read(awakening / M08_SCRIPT).replace("\r\n", "\n")
    for anchor, _ in M08_V5_EDITS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M08_SCRIPT}: revision 5 anchor {anchor!r} matches {script.count(anchor)} times")
    live = strip_comments(script)
    named = map_entities(awakening / f"{M08_MAP}.map")

    def sources(name: str) -> list[str]:
        # a brush entity's "model" is its own name
        return [entity.get("name", "?") for entity in named.values()
                for key, value in entity.items() if value == name and key not in ("name", "model")]

    # objective 3 is given, and its completion item matches it and is never collected
    given, done = named.get("item_objective_3"), named.get("item_objectivecomplete_3")
    if not given or not done or given.get("objectivetitle") != done.get("objectivetitle"):
        raise AssertionError(f"{M08_MAP}: no completion item for item_objective_3's title")
    if not sources("item_objective_3"):
        raise AssertionError(f"{M08_MAP}: nothing gives item_objective_3")
    if sources("item_objectivecomplete_3") or re.search(r"item_objectivecomplete_3\b", live):
        raise AssertionError(f"{M08_MAP}: item_objectivecomplete_3 is collected already; the repair is obsolete")
    shutdown = re.search(r"void TurnOffFreeze\(\)\s*\{", live)
    if not shutdown or "$freezer_doors2_lock" not in block(live, shutdown.end()):
        raise AssertionError(f"{M08_SCRIPT}: TurnOffFreeze no longer opens the laboratory's exit")
    # the exit alert waits to be armed, and nothing arms it
    trigger = named.get("exit_trigger", {})
    alert = named.get(trigger.get("target", ""), {})
    if trigger.get("triggerFirst") != "1" or alert.get("classname") != "target_exitareaalert":
        raise AssertionError(f"{M08_MAP}: exit_trigger is not an armed-later exit alert")
    if sources("exit_trigger") or re.search(r"\$exit_trigger\b", live):
        raise AssertionError(f"{M08_MAP}: something arms exit_trigger already; the repair is obsolete")
    if not re.search(r"void FinalValkaryne\(\)\s*\{.*?cr_ladder_descend", live, re.S):
        raise AssertionError(f"{M08_SCRIPT}: Navajas no longer goes down the ladder in FinalValkaryne")


def check_m08_ceiling_drop(awakening: Path) -> None:
    """The freezer's Valkaryne still has the drop revision 6 gives her."""
    script = read(awakening / M08_SCRIPT).replace("\r\n", "\n")
    for anchor, _ in M08_V6_EDITS:
        if script.count(anchor) != 1:
            raise AssertionError(f"{M08_SCRIPT}: revision 6 anchor {anchor!r} matches {script.count(anchor)} times")
    live = strip_comments(script)
    for take in ("cr_idle_land_attack", "cr_ceiling_idle"):
        if take in live:
            raise AssertionError(f"{M08_SCRIPT}: {take} is played already; the drop is obsolete")
    named = map_entities(awakening / f"{M08_MAP}.map")
    valk, mark = named.get("valkaryne", {}), named.get("darnell_pos_6", {})
    if valk.get("classname") != "monster_q4x_valkaryne" or valk.get("origin") != "-1552 -584 -832" or "angle" in valk:
        raise AssertionError(f"{M08_MAP}: the freezer Valkaryne is not the recovered placement the repair expects")
    if not mark:
        raise AssertionError(f"{M08_MAP}: no darnell_pos_6 to face and hold her")
    vx, vy, _ = map(float, valk["origin"].split())
    mx, my, _ = map(float, mark["origin"].split())
    yaw = math.degrees(math.atan2(my - vy, mx - vx))
    if round(yaw) != 111:
        raise AssertionError(f"{M08_MAP}: darnell_pos_6 lies at yaw {yaw:.1f} from her, not 111")
    model = read(awakening / "def/ai/monster_q4x_valkaryne.def")
    for take, last in (("cr_idle_land_attack", 193), ("cr_ceiling_idle", 66)):
        body = re.search(r"anim\s+" + take + r"\s+\S+\s*\{(.*?)\}", model, re.S)
        if not body or not re.search(r"frame\s+1\s+disableGravity", body.group(1)) or \
                not re.search(r"frame\s+%d\s+enableGravity" % last, body.group(1)):
            raise AssertionError(f"monster_q4x_valkaryne: {take} no longer lifts her off gravity for its length")


def check_valkaryne_wave(awakening: Path, retail: Path) -> None:
    """The blast wave's pieces are still loose ends in the content."""
    model = read(awakening / "def/ai/monster_q4x_valkaryne.def")
    mesh = read(awakening / "models/monsters/valkaryne/valkaryne.md5mesh")
    joints = int(re.search(r"numJoints (\d+)", mesh).group(1))
    for clip, frames in (("plugin_wave_attack", 131), ("ranged_wave_attack", 167)):
        if not re.search(r"anim\s+" + clip + r"\.ma\s+-dest " + clip, model):
            raise AssertionError(f"monster_q4x_valkaryne: {clip} is no longer in her export block")
        if re.search(r"^\s*anim\s+" + clip + r"\s+models/", model, re.M):
            raise AssertionError(f"monster_q4x_valkaryne: {clip} is declared now; adding it is obsolete")
        head = read(awakening / f"models/monsters/valkaryne/{clip}.md5anim")[:4000]
        if int(re.search(r"numFrames (\d+)", head).group(1)) != frames or \
                int(re.search(r"numJoints (\d+)", head).group(1)) != joints:
            raise AssertionError(f"{clip}.md5anim: not the {frames}-frame clip on her {joints} joints")
    for effect in ("blastwave_fly", "blastwave_impact"):
        if not (awakening / f"effects/monsters/valkaryne/{effect}.fx").is_file():
            raise AssertionError(f"effects/monsters/valkaryne/{effect}.fx is missing")
        used = [path for kind in ("def", "scripts", "maps") for path in (awakening / kind).rglob("*")
                if path.suffix in (".def", ".script") and effect in read(path)]
        if used:
            raise AssertionError(f"{effect}.fx is used by {used[0].name} now; the blast wave may be obsolete")
    if not re.search(r'//\s*"def_projectile"\s+"projectile_blastewave"', model):
        raise AssertionError("monster_q4x_valkaryne: the commented-out blast wave projectile is gone")
    if any("entityDef projectile_blastewave" in read(path) for path in (awakening / "def").rglob("*.def")):
        raise AssertionError("projectile_blastewave is defined now; use it instead of the stock bolt")
    if not re.search(r'"snd_projectilespread"\s+"valkaryne_projectilespread"', model) or \
            not (awakening / "sound/strogg/valkaryne/valkaryne_proj_spread.ogg").is_file():
        raise AssertionError("monster_q4x_valkaryne: the projectile spread recording is gone")
    for joint in ("l_ranged_barrell_top", "r_ranged_barrell_top"):
        if f'"{joint}"' not in mesh:
            raise AssertionError(f"valkaryne.md5mesh: no joint {joint} to fire from")
    if not re.search(r'"aggressiveRange"\s+"1024"', model) or not re.search(r'"action_pluginAttackBig_minRange"\s+"200"', model):
        raise AssertionError("monster_q4x_valkaryne: the wave's range keys changed")
    # its damage: her shockwave's figure over the stock bolt's
    if not re.search(r'"def_valkarye_shockwave_damage"\s+"damage_makron_stomp_damage"', model):
        raise AssertionError("monster_q4x_valkaryne: her shockwave damage key changed")
    makron = read(retail / "def/ai/monster_makron.def")
    base = read(retail / "def/ai/attack_base.def")
    stomp = re.search(r"entityDef damage_makron_stomp_damage\s*\{(.*?)\}", makron, re.S)
    bolt = re.search(r"entityDef projectile_blaster_base\s*\{(.*?)\}", base, re.S)
    stock = re.search(r"entityDef damage_monster_base\s*\{(.*?)\}", base, re.S)
    if not stomp or not re.search(r'"damage"\s+"35"', stomp.group(1)) or not re.search(r'"knockback"\s+"400"', stomp.group(1)):
        raise AssertionError("monster_makron.def: the stomp is no longer 35 damage with a 400 knockback")
    if not bolt or not re.search(r'"def_damage"\s+"damage_monster_base"', bolt.group(1)) or \
            not stock or not re.search(r'"damage"\s+"8"', stock.group(1)):
        raise AssertionError("attack_base.def: the stock blaster bolt no longer does damage_monster_base's 8")


def check_content(tables: dict[str, list[tuple[str, ...]]], awakening: Path, retail: Path) -> None:
    check_valkaryne_wave(awakening, retail)
    check_m08_cryofac(awakening)
    check_m08_ceiling_drop(awakening)
    check_m09_finale(awakening)
    content = Content(awakening, retail)
    check_m05_revision3(content)
    check_m04_revision4(content)
    check_m07_riders(content)
    check_m09_taunts(content)

    for map_name, entity, key, source in tables["dialogue"]:
        script = strip_comments(read(awakening / DIALOGUE_SCRIPTS[map_name]))
        if key.lower().startswith("lipsync_talk_"):
            # a key idAI::TalkTo builds itself: retail spells it this way
            if not re.fullmatch(r"lipsync_talk_(primary|secondary|loop\d+)", key):
                raise AssertionError(f"{map_name}: '{key}' is not a key the game reads")
        elif REACTION_KEY.fullmatch(key):
            # a reply or reaction the game makes: no script may already speak the line
            if source.lower().startswith("vo_") and re.search(r"\"" + re.escape(source) + r"\"", script, re.I):
                raise AssertionError(f"{map_name}: the script already speaks '{source}'; the row would repeat it")
        elif COMBAT_KEY.fullmatch(key):
            # a callout the game makes: the line it gives must be one nothing plays yet
            if re.search(r"\"" + re.escape(source) + r"\"", script, re.I):
                raise AssertionError(f"{map_name}: the script already speaks '{source}'; the row would repeat it")
        elif not re.search(r"aiSpeak\w*\s*\(\s*\$" + re.escape(entity) + r"\s*,\s*\"" + re.escape(key) + r"\"", script, re.I):
            raise AssertionError(f"{map_name}: the script never has ${entity} speak '{key}'")
        args = content.map_entity(map_name, entity)
        keys = content.keys(args.get("classname", ""))
        keys.update(args)
        if key.lower() in keys:
            raise AssertionError(f"{map_name}: ${entity} already has '{key}'; the row is obsolete")
        recorded = keys.get(source.lower()) if source.lower().startswith("lipsync_") else source
        if not recorded:
            raise AssertionError(f"{map_name}: ${entity} has no '{source}' to speak as '{key}'")
        if not content.has_sample(recorded) and not (source.lower().startswith("vo_") and any(
                re.search(r"^sound oq4_" + re.escape(source) + r" \{", path.read_text(encoding="ascii"), re.M | re.I)
                for path in REVOICED_DECLS.glob("openq4_*.sndshd"))):
            raise AssertionError(f"{map_name}: '{recorded}' ({key}) has no recording, alpha or openQ4")

    radio_scripts = "\n".join(strip_comments(read(awakening / path)) for path in RADIO_SCRIPTS)
    for stale, recorded in tables["radio"]:
        if not re.search(r"radioChatterPlay\w*\s*\([^,]+,\s*\"" + re.escape(stale) + r"\"", radio_scripts, re.I):
            raise AssertionError(f"radio: no script plays '{stale}'")
        if stale.lower() in content.sounds:
            raise AssertionError(f"radio: '{stale}' is declared; the row is obsolete")
        if not content.has_sample(recorded):
            raise AssertionError(f"radio: '{recorded}' has no recording")

    for written, intended in tables["joints"]:
        owner, user = JOINT_MODELS[written]
        if owner in content.defs:
            keys = content.keys(owner)
            if keys.get(user.lower(), "").lower() != written.lower():
                raise AssertionError(f"{owner}: \"{user}\" is no longer '{written}'")
            model = keys["model"]
        else:
            model = owner
            if not re.search(re.escape(user) + r"\s+" + re.escape(written) + r"\b", content.models[owner]["body"]):
                raise AssertionError(f"{owner}: no '{user}' frame command on '{written}'")
        joints = {joint.lower() for joint in content.joints(model)}
        if written.lower() in joints:
            raise AssertionError(f"{owner}: the mesh has '{written}'; the row is obsolete")
        if intended.lower() not in joints:
            raise AssertionError(f"{owner}: the mesh has no '{intended}'")

    for model, key, effect in tables["effects"]:
        if not re.search(r"\bfx\s+" + re.escape(key) + r"\b", content.models[model.lower()]["body"]):
            raise AssertionError(f"{model}: no frame command plays '{key}'")
        for name in content.defs:
            keys = content.keys(name)
            if keys.get("model", "").lower() == model.lower() and key.lower() in keys:
                raise AssertionError(f"{name} supplies '{key}'; the row is obsolete")
        if not any((root / effect).is_file() for root in content.roots):
            raise AssertionError(f"{model}: '{effect}' is not in the content")
        # the evidence: retail's Iron Maiden plays this effect from the same frame command
        maiden = content.keys("monster_iron_maiden")
        if maiden.get(key.lower(), "").lower() != effect.lower():
            raise AssertionError(f"retail's Iron Maiden no longer plays '{effect}' as '{key}'")
        if not re.search(r"\bfx\s+" + re.escape(key) + r"\s+gunBarrelReal\b",
                         content.models[maiden["model"].lower()]["body"]):
            raise AssertionError("retail's Iron Maiden no longer plays the flash on gunBarrelReal")

    for map_name, entity, key, written, intended in tables["sounds"]:
        args = content.map_entity(map_name, entity)
        if args.get(key.lower(), "").lower() != written.lower():
            raise AssertionError(f"{map_name}: {entity} \"{key}\" is no longer '{written}'")
        if not content.playable(intended):
            raise AssertionError(f"{map_name}: '{intended}' for {entity} is not in the content")
        if content.playable(written):
            # a leftover: it must be a retail line, and the scene's own line must be the expansion's
            if not re.fullmatch(r"vo_\d+(_\d+)+", written) or intended.lower() not in content.sounds:
                raise AssertionError(f"{map_name}: '{written}' on {entity} plays; the row is obsolete")

    lipsyncs = set()
    for root in content.roots:
        for path in (root / "lipsync").rglob("*.lipsync"):
            lipsyncs.update(name.lower() for name in re.findall(r"^\s*lipsync\s+(\S+)", read(path), re.M | re.I))
    for map_name, speech, lip_sync, declared, sample in tables["speech"]:
        if content.playable(declared):
            raise AssertionError(f"speech: '{declared}' is on disk; the row for '{speech}' is obsolete")
        if content.has_sample(speech):
            raise AssertionError(f"speech: '{speech}' is declared with a sample; the row is obsolete")
        if not content.playable(sample):
            raise AssertionError(f"speech: the recording '{sample}' is not in the content")
        if lip_sync.lower() not in lipsyncs:
            raise AssertionError(f"speech: no lip-sync declaration '{lip_sync}'")
        # some speaker of that map holds the line: a definition key or a map key
        holders = [name for name, keys in content.defs.items() if speech.lower() in (v.lower() for v in keys.values())]
        in_map = f'"{speech.lower()}"' in read(awakening / f"{map_name}.map").lower()
        if not holders and not in_map:
            raise AssertionError(f"speech: nothing in {map_name} speaks '{speech}'")

    vo = read(awakening / "scripts/maps/m08_cryo_vo.script")
    order = [name.lower() for name in re.findall(r"void\s+VO_(\w+)\s*\(", vo)]
    cryofac = strip_comments(read(awakening / "maps/game/m08_cryofac.script"))
    for line, speaker, reply in CRYOFAC_REPLIES:
        if order.index(reply) != order.index(line) + 1:
            raise AssertionError(f"m08: the writers no longer place '{reply}' directly after '{line}'")
        if f'"lipsync_{reply}"' in cryofac:
            raise AssertionError(f"m08: the installed script already speaks '{reply}'; the edit is obsolete")
        args = content.map_entity("maps/game/m08_cryofac", speaker)
        keys = content.keys(args.get("classname", ""))
        keys.update(args)
        recorded = keys.get(f"lipsync_{reply}")
        if not recorded or not content.has_sample(recorded):
            raise AssertionError(f"m08: ${speaker} cannot speak 'lipsync_{reply}'")

    # Each m01 hook names a trigger the map has, still calling its scene, and each
    # placed line is a draft radio line nothing declares or a declared one with
    # its sample (once the audio ships, every placed line must reach a sample).
    for map_name, entity, call, _ in tables["m01radio"]:
        if content.map_entity(map_name, entity).get("call") != call:
            raise AssertionError(f"{map_name}: '{entity}' no longer calls '{call}'")
    draft = read(awakening / M01_DRAFT_SCRIPT)
    vo = read(awakening / M01_DRAFT_VO)
    texts = {name.lower(): text for name, text in re.findall(r"void\s+VO_(\w+)\s*\([^)]*\)\s*\{\s*//([^\n]*)", vo)}
    for (line,) in tables["m01lines"]:
        stem = line.lower()[3:]
        if stem not in texts:
            raise AssertionError(f"m01 radio: '{line}' is not a line of the draft VO script")
        radio_call = re.search(r"^\s*radioChatterPlay\w*\s*\([^,]+,\s*\"" + re.escape(line) + r"\"", draft, re.M | re.I)
        if not radio_call and "over radio" not in texts[stem].lower():
            raise AssertionError(f"m01 radio: '{line}' is neither a draft radio call nor an over-the-radio line")
        if line.lower() in content.sounds and not content.has_sample(line):
            raise AssertionError(f"m01 radio: '{line}' is declared without its sample; it would play the missing-sample tone")

    # Each barking class is the m01 squad's, and still has no chatter of its own;
    # each line is the speaker's own, played by nothing else, and recorded by the
    # alpha unless the row says only openQ4's voice has it.
    trench_def = strip_comments(read(awakening / "def/levels/m01_stranarus_trench.def"))
    # the generated <mission>_vo scripts wrap every line and no map runs them
    scripts = "\n".join(strip_comments(read(path)).lower() for folder in ("scripts", "maps/game")
                        for path in (awakening / folder).rglob("*.script") if not path.stem.endswith("_vo"))
    scripts += "\n".join(strip_comments(read(path)).lower()
                         for path in (ROOT / "content/baseoq4/pak3/scripts").rglob("*.script"))
    revoiced = "\n".join(read(path) for path in (ROOT / "content/baseoq4/pak3/sound").glob("openq4_*.sndshd"))
    for classname, family, line, flag in tables["squadbarks"]:
        if not re.search(r"^\s*entityDef\s+" + re.escape(classname) + r"\s*\{", trench_def, re.M):
            raise AssertionError(f"squad barks: '{classname}' is not a class of m01_stranarus_trench.def")
        keys = content.keys(classname)
        if "chatter_rate_combat" in keys or any(key.startswith(family) for key in keys):
            raise AssertionError(f"squad barks: {classname} has '{family}' keys of its own; the rows are obsolete")
        speaker = {"m01_darnell": "darnell", "m01_tak": "tak", "m01_navajas": "navajas"}[classname]
        persona = content.keys(keys.get("def_persona", ""))
        if any(key.startswith(family) for key in persona) and family != "lipsync_chatter_turret":
            raise AssertionError(f"squad barks: {classname}'s persona already speaks '{family}'")
        if line.lower() not in content.sounds:
            raise AssertionError(f"squad barks: '{line}' is not declared")
        if content.has_sample(line) == (flag == "true"):
            raise AssertionError(f"squad barks: '{line}' is {'' if flag == 'true' else 'not '}recorded by the alpha; fix its flag")
        # the generated _vo definitions key every line as lipsync_<name>; a
        # script speaking that key, or any other key holding the line, plays it
        generated = "lipsync_" + line.lower()[3:]
        holders = {key for keys in content.defs.values() for key, value in keys.items() if value.lower() == line.lower()}
        if f'"{line.lower()}"' in scripts or any(f'"{key}"' in scripts for key in holders) or holders - {generated}:
            raise AssertionError(f"squad barks: something already plays '{line}'")
        if not re.search(r"^sound\s+oq4_" + re.escape(line) + r"\s*\{", revoiced, re.M | re.I):
            raise AssertionError(f"squad barks: '{line}' has no oq4_ declaration in openQ4's voices")
        if f"openq4_{speaker}" not in [path.stem for path in (ROOT / "content/baseoq4/pak3/sound").glob("openq4_*.sndshd")
                                      if re.search(r"^sound\s+oq4_" + re.escape(line) + r"\s*\{", read(path), re.M | re.I)]:
            raise AssertionError(f"squad barks: '{line}' is not {speaker}'s line")
    if "monster_q4x_beach_turret" not in content.defs:
        raise AssertionError("squad barks: the beach turret class the turret calls follow is gone")

    # Each family a speaker's own voice takes over is one his persona gives him in
    # retail's voice, and each of his lines is a dry take in his new voice.
    voice_lines = {l["id"]: l for l in json.loads(read(ROOT / "docs/dev/voice-generation-lines.json"))["lines"]}
    for persona_name, voice in PERSONA_BARK_VOICES.items():
        persona = content.keys(persona_name)
        if not any(value.lower().startswith("vo_9_11_") for value in persona.values()):
            raise AssertionError(f"{voice} barks: {persona_name} no longer inherits retail marine 2's set")
        sound = read(ROOT / f"content/baseoq4/pak3/sound/openq4_{voice}.sndshd")
        for _, family, replaces, line in (row for row in tables["personabarks"] if row[0] == persona_name):
            if not any(key.startswith(f"lipsync_{replaces}") for key in persona):
                raise AssertionError(f"{voice} barks: his persona has no '{replaces}' keys to replace")
            entry = voice_lines.get(line)
            if entry is None or entry["voice"] != voice or entry["preset"] != "human":
                raise AssertionError(f"{voice} barks: '{line}' is not a dry take of his new voice")
            if not re.search(r"^sound\s+oq4_" + re.escape(line) + r"\s*\{", sound, re.M):
                raise AssertionError(f"{voice} barks: '{line}' is not installed")
            if line.lower() not in content.sounds and entry.get("original"):
                raise AssertionError(f"{voice} barks: '{line}' claims an alpha recording the content does not declare")

    for written, counterpart, pair_left, pair_right in tables["mirrored"]:
        owner, user = JOINT_MODELS[written]
        if not re.search(re.escape(user) + r"\s+" + re.escape(written) + r"\b", content.models[owner]["body"]):
            raise AssertionError(f"{owner}: no '{user}' frame command on '{written}'")
        joints = {joint.lower() for joint in content.joints(owner)}
        if written.lower() in joints:
            raise AssertionError(f"{owner}: the mesh has '{written}'; the row is obsolete")
        for joint in (counterpart, pair_left, pair_right):
            if joint.lower() not in joints:
                raise AssertionError(f"{owner}: the mesh has no '{joint}'")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--awakening", type=Path, help="the expansion's q4xbase folder")
    parser.add_argument("--retail", type=Path, help="unpacked Quake 4 q4base content (def, sound, models)")
    parser.add_argument("--require-content", action="store_true", help="fail when the content is not available")
    args = parser.parse_args()

    tables = check_sources()
    awakening = args.awakening or ROOT / ".home" / "q4xbase"
    retail = args.retail or Path(r"E:\_SOURCE\_ASSETS\Q4")
    have = (awakening / "def").is_dir() and (retail / "def").is_dir()
    if have:
        check_content(tables, awakening, retail)
    elif args.require_content:
        raise AssertionError(f"Awakening content not found at {awakening} / {retail}")
    rows = sum(len(rows) for rows in tables.values())
    print(f"awakening_content_repairs: ok ({rows} names, content {'checked' if have else 'not available'})")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print(f"awakening_content_repairs: FAILED: {error}", file=sys.stderr)
        sys.exit(1)
