#!/usr/bin/env python3
"""The voice-generation line list stays usable by tools/assets/elevenlabs_voice.py.

Always checked, from the repository alone:
- docs/dev/voice-generation-lines.json is schema 2: every line has its group,
  id, voice, text, tier and notes, and ids are unique within a group;
- each voice profile fits Voice Design's limits (description at most 500
  characters, preview text 100 to 1000) and names its models;
- the Valkaryne group has her 37 lines and 6 optional sound effects, each line
  with a preset the tool processes, a hive flag and a target under openQ4's own
  folders, and the effects have durations the sound-effect API accepts;
- the Darnell group has his 191 lines (26 of them openQ4 combat barks), dry or through retail Quake 4's radio,
  under openQ4's own folder, each installed with its declaration and a lip-sync declaration whose
  mouth shapes are well formed, and his setting is wired like hers;
- the Strauss group has his 25 Awakening lines, dry or heard through his
  transport tube, installed and wired the same way (his combat barks stay
  retail Quake 4's and are not listed);
- the Tak group has his 365 lines, dry or through the radio as each one plays,
  installed and wired the same way; a line both spoken and played by radio has
  a radio copy, oq4_<name>_radio, with its own caption, which the radio prefers;
- the Markswell group has his 189 lines and 26 openQ4 original lines (his cold-cannon reminder and 25
  combat barks), dry or through the radio as each one
  plays, installed and wired the same way, the Mitchell group his 72, and the
  Navajas group his 120 (steady, with looser lines for his rage), and the
  Dekard group his 12;
- the Meakim group has his 7 recorded m04 lines and 7 openQ4 original lines (a fourth busy reply,
  friendly-fire calls, pain), all dry, installed and wired the same way, and the game gives
  sq2_marine_2 each new line by its own key;
- the Rose group has his 11 lines and six openQ4 originals, all through the
  radio (he is never placed), captioned without mouth shapes, and the M04
  script that places the lines the alpha never played names every one of them;
- the radio preset carries retail's measured curve, drive and keys;
- docs/dev/voice-generation-breakdown.md lists the same Valkaryne, Darnell,
  Strauss and Tak entries;
- the tool reads its key from ELEVENLABS_API_KEY, never prints it, and knows
  every preset the list uses.

Checked as well when the Awakening content is available (--awakening DIR or
.home/q4xbase): each Valkaryne line's original recording is on disk.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LINES = ROOT / "docs/dev/voice-generation-lines.json"
DOC = ROOT / "docs/dev/voice-generation-breakdown.md"
TOOL = ROOT / "tools/assets/elevenlabs_voice.py"
# retail's layout: declarations (pak3) name sound/vo/...; the English takes and lip
# sync are in the English language pack, under sound/vo_english/...
PACK = ROOT / "content/baseoq4/pak3"
VOICE_PACK = ROOT / "content/baseoq4/zpak_english_awakening"
SHADERS = PACK / "sound/openq4_valkaryne.sndshd"
CAPTIONS = VOICE_PACK / "lipsync/openq4_valkaryne.lipsync"
PACKS_TABLE = ROOT / "tools/build/content_packs.json"


ANNOUNCER_SHADERS = ROOT / "content/baseoq4/pak0/sound/openq4_announcer.sndshd"
ANNOUNCER_TAKES = ROOT / "content/baseoq4/pak0/sound/vo_english"
GAME_SOURCE = ROOT / "src/game/MultiplayerGame.cpp"


def check_announcer(data: dict) -> None:
    """The openQ4 multiplayer announcer: every line installed in pak0 as 44.1 kHz
    mono Ogg Vorbis and declared as oq4_<shader>, and every cue the game's table
    names (announcerSoundInfo[]) declared, so no event plays nothing by accident."""
    lines = [l for l in data["lines"] if l["voice"] == "announcer"]
    profile = data.get("voices", {}).get("announcer", {})
    if len(lines) < 244 or profile.get("install") != "announcer" or profile.get("cvar") != "g_announcer":
        fail(f"announcer: expected at least 244 lines and an announcer profile installed by g_announcer, found {len(lines)}")
    # round and wave numbers are a word and a number clip, never combined clips
    ids = {l["id"] for l in lines}
    if not {"round", "wave", *(f"number_{n}" for n in range(1, 21))} <= ids or any(
            re.fullmatch(r"(round|horde_wave)_\d+", i) for i in ids):
        fail("announcer: round and wave numbers must be 'Round'/'Wave' and number_1..number_20 clips")
    if not ANNOUNCER_SHADERS.is_file():
        fail(f"{ANNOUNCER_SHADERS.relative_to(ROOT)}: not installed (run elevenlabs_voice.py install --voice announcer)")
    shaders = ANNOUNCER_SHADERS.read_text(encoding="ascii")
    declared = dict(re.findall(r"^sound (\S+) \{(.*?)^\}", shaders, re.M | re.S))
    shader_members: dict[str, list[str]] = {}
    for line in lines:
        shader_members.setdefault(line["shader"], []).append(line["target"])
        body = declared.get(f"oq4_{line['shader']}")
        if body is None or line["target"] not in body or "global" not in body:
            fail(f"announcer {line['id']}: oq4_{line['shader']} must be declared, global, with its take")
        take = ANNOUNCER_TAKES / line["target"][len("sound/vo/"):]
        if not line["target"].startswith("sound/vo/mp_openq4/") or not take.is_file():
            fail(f"announcer {line['id']}: its take must be installed under pak0's sound/vo_english/mp_openq4/")
        if ogg_vorbis_format(take) != (44100, 1):
            fail(f"announcer {take.name}: the game's voice format is 44.1 kHz mono Ogg Vorbis")
    for shader, targets in shader_members.items():
        if len(targets) > 1 and "no_dups" not in declared.get(f"oq4_{shader}", ""):
            fail(f"announcer oq4_{shader}: multi-take shaders must set no_dups for non-repeating random selection")
    if len(shader_members.get("announce_horde_fight", [])) < 8:
        fail("announcer oq4_announce_horde_fight: expected an assortment of at least 8 Horde wave-start lines")
    source = GAME_SOURCE.read_text(encoding="latin-1")
    table = source[source.index("idMultiplayerGame::announcerSoundInfo[] = {"):]
    table = table[:table.index("};")]
    cues = ([f"oq4_{name}" for name in re.findall(r'AS_STOCK\( "([a-z0-9_]+)" \)', table)] +
            [f"oq4_{name}" for name in re.findall(r'AS_STOCK_AS\( "[^"]+", "([a-z0-9_]+)" \)', table)] +
            [f"oq4_announce_{name}" for name in re.findall(r'AS_OQ4\( "([a-z0-9_]+)",', table)])
    missing = sorted(set(cues) - set(declared))
    if len(cues) < 192 or missing:
        fail(f"{GAME_SOURCE.name}: announcer cues without an openQ4 line: {missing[:8]}")


def pack_path(target: str) -> Path:
    """Where a declared sample is installed: sound/vo/ in the language pack's sound/vo_english/."""
    if target.startswith("sound/vo/"):
        return VOICE_PACK / "sound/vo_english" / target[len("sound/vo/"):]
    return PACK / target
REPAIRS = ROOT / "src/game/awakening/ContentRepairs.inl"
VALK = "Awakening Valkaryne re-voiced"
DARN = "Awakening Darnell re-voiced"
STRAUSS = "Awakening Strauss re-voiced"
TAK = "Awakening Tak re-voiced"
MARKS = "Awakening Markswell re-voiced"
MITCH = "Awakening Mitchell re-voiced"
NAVA = "Awakening Navajas re-voiced"
DEK = "Awakening Dekard re-voiced"
MEAK = "Awakening Meakim re-voiced"
# Meakim's keys in m04 (ContentRepairs.inl awakeningDialogueKeys): his talk replies as busy replies, then
# openQ4's lines in his voice
MEAK_KEYS = (("lipsync_busy_1", "lipsync_talk_primary"), ("lipsync_busy_2", "lipsync_talk_secondary"),
             ("lipsync_busy_3", "lipsync_talk_loop_1"), ("lipsync_busy_4", "vo_fox2_enjoyview"),
             ("lipsync_checkfire1", "vo_fox2_watchfire"), ("lipsync_checkfire2", "vo_fox2_lookasquib"),
             ("lipsync_checkfire3", "vo_fox2_threehours"), ("lipsync_pain1", "vo_fox2_pain1"),
             ("lipsync_pain2", "vo_fox2_pain2"), ("lipsync_pain3", "vo_fox2_pain3"))
ROSE = "Awakening Rose re-voiced"
ROSE_SCRIPT = ROOT / "content/baseoq4/pak3/scripts/openq4/awakening/m04_prison_v4.script"
VISEME = re.compile(r"^(?:<[a-z0-9]+>|(?:[A-Z]{2}|[a-z])\d{1,2}[a-z])$")


def fail(message: str) -> None:
    raise AssertionError(message)


def ogg_vorbis_format(path: Path) -> tuple[int, int] | None:
    """(sample rate, channels) from an Ogg Vorbis file's identification header."""
    data = path.read_bytes()[:4096]
    if data[:4] != b"OggS":
        return None
    start = 27 + data[26]           # the first page's header and segment table
    if data[start:start + 7] != b"\x01vorbis":
        return None
    channels = data[start + 11]
    rate = int.from_bytes(data[start + 12:start + 16], "little")
    return rate, channels


def check_installed_voice(valk: list[dict], voice: str = "valkaryne", face: bool = True) -> None:
    """The installed voice in pak0 and the game's swap (ContentRepairs.inl)."""
    shaders_path = PACK / f"sound/openq4_{voice}.sndshd"
    captions_path = VOICE_PACK / f"lipsync/openq4_{voice}.lipsync"
    installed = [l for l in valk if l.get("install")]
    shaders: dict[str, list[str]] = {}
    for line in installed:
        shaders.setdefault(line["shader"], []).append(line["target"])
        take = pack_path(line["target"])
        if not take.is_file():
            fail(f"{take.relative_to(ROOT)}: not installed (run elevenlabs_voice.py install)")
        if take.suffix != ".ogg":
            fail(f"{take.name}: openQ4's voices install as Ogg Vorbis, as retail's do")
        if ogg_vorbis_format(take) != (44100, 1):
            fail(f"{take.name}: the game's voice format is 44.1 kHz mono Ogg Vorbis")
    declared = shaders_path.read_text(encoding="ascii")
    for shader, targets in shaders.items():
        body = re.search(r"^sound oq4_" + re.escape(shader) + r" \{(.*?)^\}", declared, re.M | re.S)
        if not body or sorted(re.findall(r"sound/\S+\.ogg", body.group(1))) != sorted(targets):
            fail(f"{shaders_path.name}: oq4_{shader} does not declare exactly its installed takes")
    captions = captions_path.read_text(encoding="ascii")
    for line in installed:
        if line.get("kind") == "sfx":
            continue
        if voice == "valkaryne" or not face:
            # heard, never seen speaking: a caption alone
            if f"lipSync subtitle/oq4_{line['shader']}\n" not in captions:
                fail(f"{captions_path.name}: no caption for oq4_{line['shader']}")
            continue
        # face to face: one declaration gives the caption and the mouth shapes
        body = re.search(r"^lipSync oq4_" + re.escape(line["shader"]) + r"\n\{(.*?)^\}", captions, re.M | re.S)
        shapes = re.search(r'visemes\t"english"\t"([^"]*)"', body.group(1)) if body else None
        if not body or not re.search(r'\btext\t+"[^"]+"', body.group(1)) or not shapes:
            fail(f"{captions_path.name}: oq4_{line['shader']} needs its caption and visemes")
        if not all(VISEME.match(token) for token in shapes.group(1).split()):
            fail(f"{captions_path.name}: oq4_{line['shader']} has a malformed viseme")
    repairs = REPAIRS.read_text(encoding="utf-8")
    if voice != "valkaryne":
        setting = f"g_awakening{voice.capitalize()}Voice"
        if f'{setting}( "{setting}", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL' not in repairs:
            fail(f"{REPAIRS.name}: {setting} must default to openQ4's voice and be saved")
        if f'"openq4_{voice}.sndshd",\t&{setting}' not in repairs:
            fail(f"{REPAIRS.name}: openq4_{voice}.sndshd must answer to {setting}")
        entity = repairs[repairs.find("void Awakening_CorrectEntitySounds("):]
        speech = repairs[repairs.find("bool Awakening_SpeechNames("):]
        radio = repairs[repairs.find("const char *Awakening_RecordedLine("):]
        if entity.find("Awakening_SwapRevoicedSounds( args );") > entity.find("Awakening_ContentRepairsActive()"):
            fail(f"{REPAIRS.name}: re-voiced keys must swap before the content-repair gate")
        if speech.find("Awakening_RevoicedSound( speech );") > speech.find("Awakening_ContentRepairsActive()"):
            fail(f"{REPAIRS.name}: re-voiced speech must swap before the content-repair gate")
        radio = radio[:radio.find("\n}\n")]
        if "return Awakening_RevoicedRadio( line.recorded );" not in radio or "\t\treturn line.recorded;" in radio:
            fail(f"{REPAIRS.name}: re-voiced radio lines must swap after the radio repairs, to their radio copies")
        if 'va( "%s_radio", revoiced )' not in repairs or "Awakening_RevoicedSound(" in radio:
            fail(f"{REPAIRS.name}: the radio must play a line's oq4_<name>_radio copy when it has one")
        captions = (VOICE_PACK / f"lipsync/openq4_{voice}.lipsync").read_text(encoding="ascii")
        declared = (PACK / f"sound/openq4_{voice}.sndshd").read_text(encoding="ascii")
        for line in valk:
            if not line.get("radio_copy"):
                continue
            copy = Path(line["target"]).with_name(Path(line["target"]).stem + "_radio.ogg").as_posix()
            body = re.search(r"^sound oq4_" + re.escape(line["shader"]) + r"_radio \{(.*?)^\}", declared, re.M | re.S)
            if not body or re.findall(r"sound/\S+\.ogg", body.group(1)) != [copy] or not pack_path(copy).is_file():
                fail(f"{line['id']}: its radio copy must be installed and declared as oq4_{line['shader']}_radio")
            if f"lipSync subtitle/oq4_{line['shader']}_radio\n" not in captions:
                fail(f"{line['id']}: its radio copy needs a caption")
        return
    if 'g_awakeningValkaryneVoice( "g_awakeningValkaryneVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL' not in repairs:
        fail(f"{REPAIRS.name}: the voice setting must default to openQ4's voice and be saved")
    entity = repairs[repairs.find("void Awakening_CorrectEntitySounds("):]
    radio = repairs[repairs.find("const char *Awakening_RecordedLine("):]
    # the swap must not depend on the content-repair switch
    if entity.find("Awakening_SwapValkaryneSounds( args );") > entity.find("Awakening_ContentRepairsActive()"):
        fail(f"{REPAIRS.name}: speakers and her keys must swap before the content-repair gate")
    if radio.find("Awakening_ValkaryneSound( sound );") > radio.find("Awakening_ContentRepairsActive()"):
        fail(f"{REPAIRS.name}: radio lines must swap before the content-repair gate")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--awakening", type=Path, help="the expansion's q4xbase folder")
    args = parser.parse_args()

    data = json.loads(LINES.read_text(encoding="utf-8"))
    if data.get("schema") != 2:
        fail(f"{LINES.name}: expected schema 2")
    seen: set[tuple[str, str]] = set()
    for line in data["lines"]:
        for field in ("group", "id", "voice", "text", "tier", "notes"):
            if not isinstance(line.get(field), str):
                fail(f"{LINES.name}: {line.get('id')} has no {field}")
        key = (line["group"], line["id"])
        if key in seen:
            fail(f"{LINES.name}: {line['id']} appears twice in {line['group']}")
        seen.add(key)

    for name, profile in data.get("voices", {}).items():
        if not 1 <= len(profile.get("description", "")) <= 500:
            fail(f"voice {name}: the description must be 1-500 characters (Voice Design)")
        if not 100 <= len(profile.get("preview_text", "")) <= 1000:
            fail(f"voice {name}: the preview text must be 100-1000 characters")
        for field in ("design_model", "tts_model", "sfx_model"):
            if not profile.get(field):
                fail(f"voice {name}: no {field}")

    valk = [l for l in data["lines"] if l["group"] == VALK]
    speech = [l for l in valk if l.get("kind") != "sfx"]
    effects = [l for l in valk if l.get("kind") == "sfx"]
    if len(speech) != 37 or len(effects) != 6:
        fail(f"{VALK}: expected 37 lines and 6 sound effects, found {len(speech)} and {len(effects)}")
    if "valkaryne" not in data.get("voices", {}):
        fail("no valkaryne voice profile")
    for line in speech:
        if line["preset"] not in ("nexus", "monitor") or not isinstance(line.get("hive"), bool):
            fail(f"{line['id']}: preset must be nexus or monitor, with a hive flag")
        # sound/vo_<name>/ is the engine's dialogue path (captions, Dialogue
        # Volume) that its sound/vo/ language remap leaves alone
        if not line["target"].startswith("sound/vo/awakening/valkaryne/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/valkaryne/")
        if line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: speech replaces its own shader")
        if not line["id"].startswith("vo_valk_") or not line.get("original"):
            fail(f"{line['id']}: not one of her recorded lines")
    for line in effects:
        if not 0.5 <= float(line.get("duration_seconds", 0)) <= 30 or line.get("preset") != "creature":
            fail(f"{line['id']}: a sound effect needs 0.5-30 s and the creature preset")
        if not line["target"].startswith("sound/openq4/valkaryne/"):
            fail(f"{line['id']}: target outside openQ4's own folder")
        if line.get("shader") not in ("valkaryne_idle", "valkaryne_pain", "valkaryne_death"):
            fail(f"{line['id']}: not one of her creature shaders")

    doc = DOC.read_text(encoding="utf-8")
    table = doc[doc.find("#### " + VALK):]
    table = table[:table.find("\n#### ", 5)] if "\n#### " in table[5:] else table
    listed = re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)
    if listed != [l["id"] for l in valk]:
        fail(f"{DOC.name}: the {VALK} table does not list the JSON's entries in order")

    tool = TOOL.read_text(encoding="utf-8")
    if 'os.environ.get("ELEVENLABS_API_KEY")' not in tool or re.search(r"print\([^)]*\bkey\b", tool):
        fail(f"{TOOL.name}: the key must come from ELEVENLABS_API_KEY and never be printed")
    for preset in {l["preset"] for l in valk}:
        if preset != "nexus" and f'preset == "{preset}"' not in tool:
            fail(f"{TOOL.name}: no processing for preset {preset}")

    check_installed_voice(valk)

    packs = {pack["name"]: pack for pack in json.loads(PACKS_TABLE.read_text(encoding="utf-8"))["packs"]}
    language = packs.get("zpak_english_awakening.pk4")
    if not language or language.get("source") != "content/baseoq4/zpak_english_awakening" or not language.get("client_only"):
        fail(f"{PACKS_TABLE.name}: the Awakening's English voices are the client-only zpak_english_awakening.pk4")
    for voice in sorted({l["voice"].split(" ")[0] for l in data["lines"] if l.get("install")}):
        if f"lipsync/openq4_{voice}.lipsync" not in language.get("required_files", []) or \
                f"sound/openq4_{voice}.sndshd" not in packs["pak3.pk4"].get("required_files", []):
            fail(f"{PACKS_TABLE.name}: {voice}'s declarations belong in pak3, its lip sync in the language pack")
    if any((PACK / "sound").glob("vo*/**/*.ogg")):
        fail("pak3 must not carry voice takes: they are the language pack's")

    darn = [l for l in data["lines"] if l["group"] == DARN]
    if len(darn) != 191 or "darnell" not in data.get("voices", {}):
        fail(f"{DARN}: expected his 191 lines and a darnell voice profile, found {len(darn)}")
    if not data["voices"]["darnell"].get("visemes"):
        fail("voice darnell: he speaks face to face, so his profile needs visemes")
    for line in darn:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Darnell line is dry or radio and replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/darnell/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/darnell/")
    for preset in ("human", "radio"):
        if f'preset == "{preset}"' not in tool and f'"{preset}"' not in tool:
            fail(f"{TOOL.name}: no processing for preset {preset}")
    table = doc[doc.find("#### " + DARN):]
    if re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(darn)] != [l["id"] for l in darn]:
        fail(f"{DOC.name}: the {DARN} table does not list the JSON's entries in order")
    check_installed_voice(darn, "darnell")

    strauss = [l for l in data["lines"] if l["group"] == STRAUSS]
    if len(strauss) != 25 or not data.get("voices", {}).get("strauss", {}).get("visemes"):
        fail(f"{STRAUSS}: expected his 25 lines and a strauss profile with visemes, found {len(strauss)}")
    for line in strauss:
        if line["preset"] not in ("human", "tube") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Strauss line is dry or in his tube and replaces its own shader")
        if not line["id"].startswith("vo_strauss_") or not line["target"].startswith("sound/vo/awakening/strauss/"):
            fail(f"{line['id']}: speech must be his own and live under sound/vo/awakening/strauss/")
    table = doc[doc.find("#### " + STRAUSS):]
    if doc.find("#### " + STRAUSS) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(strauss)] != [l["id"] for l in strauss]:
        fail(f"{DOC.name}: the {STRAUSS} table does not list the JSON's entries in order")
    check_installed_voice(strauss, "strauss")

    tak = [l for l in data["lines"] if l["group"] == TAK]
    if len(tak) != 365 or not data.get("voices", {}).get("tak", {}).get("visemes"):
        fail(f"{TAK}: expected his 365 lines and a tak profile with visemes, found {len(tak)}")
    for line in tak:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Tak line is dry or radio and replaces its own shader")
        if line.get("radio_copy") and line["preset"] != "human":
            fail(f"{line['id']}: a radio copy belongs to a line spoken face to face")
        if not line["target"].startswith("sound/vo/awakening/tak/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/tak/")
        for index, seconds in line.get("static", []):
            if index < 0 or not 0.1 <= seconds <= 2.0:
                fail(f"{line['id']}: a static point is a word index and 0.1-2 s")
    if sum(l["preset"] == "radio" for l in tak) < 100 or not any(l.get("radio_copy") for l in tak):
        fail(f"{TAK}: his radio lines (m02-m05, m07) must go through the radio")
    table = doc[doc.find("#### " + TAK):]
    if doc.find("#### " + TAK) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(tak)] != [l["id"] for l in tak]:
        fail(f"{DOC.name}: the {TAK} table does not list the JSON's entries in order")
    check_installed_voice(tak, "tak")

    marks = [l for l in data["lines"] if l["group"] == MARKS]
    if len(marks) != 215 or not data.get("voices", {}).get("markswell", {}).get("visemes"):
        fail(f"{MARKS}: expected his 189 lines, openQ4's cold-cannon reminder and 25 combat barks (215) and a markswell profile with visemes, found {len(marks)}")
    for line in marks:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Markswell line is dry or radio and replaces its own shader")
        # the alpha misspells some of his names (vo_makrs_, vo_mairs_): the declaration's speaker tag says whose
        if not line["target"].startswith("sound/vo/awakening/markswell/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/markswell/")
    if sum(l["preset"] == "radio" for l in marks) < 69:
        fail(f"{MARKS}: every line a radio plays (69) must go through the radio")
    table = doc[doc.find("#### " + MARKS):]
    if doc.find("#### " + MARKS) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(marks)] != [l["id"] for l in marks]:
        fail(f"{DOC.name}: the {MARKS} table does not list the JSON's entries in order")
    check_installed_voice(marks, "markswell")

    mitch = [l for l in data["lines"] if l["group"] == MITCH]
    if len(mitch) != 72 or not data.get("voices", {}).get("mitchell", {}).get("visemes"):
        fail(f"{MITCH}: expected his 72 lines and a mitchell profile with visemes, found {len(mitch)}")
    for line in mitch:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Mitchell line is dry or radio and replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/mitchell/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/mitchell/")
    if sum(l["preset"] == "radio" for l in mitch) < 10:
        fail(f"{MITCH}: every line a radio plays (10) must go through the radio")
    table = doc[doc.find("#### " + MITCH):]
    if doc.find("#### " + MITCH) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(mitch)] != [l["id"] for l in mitch]:
        fail(f"{DOC.name}: the {MITCH} table does not list the JSON's entries in order")
    check_installed_voice(mitch, "mitchell")

    nava = [l for l in data["lines"] if l["group"] == NAVA]
    if len(nava) != 120 or not data.get("voices", {}).get("navajas", {}).get("visemes"):
        fail(f"{NAVA}: expected his 120 lines and a navajas profile with visemes, found {len(nava)}")
    for line in nava:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Navajas line is dry or radio and replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/navajas/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/navajas/")
        if set(line.get("voice_settings", {})) - {"stability"}:
            fail(f"{line['id']}: a line may only loosen the profile's stability")
    if sum(l["preset"] == "radio" for l in nava) < 19 or not any(l.get("voice_settings") for l in nava):
        fail(f"{NAVA}: every line a radio plays (19) goes through the radio, and his rage is generated looser")
    if '**l.get("voice_settings", {})' not in tool:
        fail(f"{TOOL.name}: speak must apply a line's own voice settings over the profile's")
    table = doc[doc.find("#### " + NAVA):]
    if doc.find("#### " + NAVA) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(nava)] != [l["id"] for l in nava]:
        fail(f"{DOC.name}: the {NAVA} table does not list the JSON's entries in order")
    check_installed_voice(nava, "navajas")

    dek = [l for l in data["lines"] if l["group"] == DEK]
    if len(dek) != 12 or not data.get("voices", {}).get("dekard", {}).get("visemes"):
        fail(f"{DEK}: expected his 12 lines and a dekard profile with visemes, found {len(dek)}")
    for line in dek:
        if line["preset"] not in ("human", "radio") or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Dekard line is dry or radio and replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/dekard/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/dekard/")
    if sum(l["preset"] == "radio" for l in dek) != 3:
        fail(f"{DEK}: his three m02 radio calls go through the radio, his wrist-com lines stay dry")
    table = doc[doc.find("#### " + DEK):]
    if doc.find("#### " + DEK) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(dek)] != [l["id"] for l in dek]:
        fail(f"{DOC.name}: the {DEK} table does not list the JSON's entries in order")
    check_installed_voice(dek, "dekard")

    meak = [l for l in data["lines"] if l["group"] == MEAK]
    if len(meak) != 14 or not data.get("voices", {}).get("meakim", {}).get("visemes"):
        fail(f"{MEAK}: expected his 14 lines and a meakim profile with visemes, found {len(meak)}")
    for line in meak:
        if line["preset"] != "human" or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: a Meakim line is dry (all face to face) and replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/meakim/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/meakim/")
    originals = [l for l in meak if l.get("original") == ""]
    if len(originals) != 7 or any(not l.get("like") or l.get("reference_seconds") for l in originals):
        fail(f"{MEAK}: his 7 openQ4 lines have no original, no reference length, and borrow a line's distances")
    repairs = REPAIRS.read_text(encoding="utf-8")
    for key, source in MEAK_KEYS:
        if not re.search(r'"maps/game/m04_prison",\s+"sq2_marine_2",\s+"' + key + r'",\s+"' + source + '"', repairs):
            fail(f"{REPAIRS.name}: Meakim (sq2_marine_2) must speak {source} as {key}")
    if "Awakening_RevoicedSound( line.source );" not in repairs:
        fail(f"{REPAIRS.name}: a dialogue key's declared line must take its speaker's voice, so a line only "
             "openQ4's voice recorded joins only while it speaks")
    table = doc[doc.find("#### " + MEAK):]
    if doc.find("#### " + MEAK) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(meak)] != [l["id"] for l in meak]:
        fail(f"{DOC.name}: the {MEAK} table does not list the JSON's entries in order")
    check_installed_voice(meak, "meakim")
    rose = [l for l in data["lines"] if l["group"] == ROSE]
    originals = [l for l in rose if l.get("like")]
    if len(rose) != 17 or len(originals) != 6 or data.get("voices", {}).get("rose", {}).get("visemes") is not False:
        fail(f"{ROSE}: expected his 11 lines, six originals and a rose profile without visemes, found {len(rose)}")
    for line in rose:
        if line["preset"] != "radio" or line.get("shader") != line["id"] or line.get("install") is not True:
            fail(f"{line['id']}: Rose is only heard by radio; each line replaces its own shader")
        if not line["target"].startswith("sound/vo/awakening/rose/"):
            fail(f"{line['id']}: speech must live under sound/vo/awakening/rose/")
    for line in originals:
        if line.get("original") or line.get("reference_seconds") is not None or "openQ4 original line" not in line["notes"]:
            fail(f"{line['id']}: an openQ4 original has no alpha recording and says so")
    script = ROSE_SCRIPT.read_text(encoding="utf-8")
    placed = set(re.findall(r'radioChatterPlay\( \$prison1_radiochatter, "(vo_fox1_[a-z]+)" \)', script))
    unplayed = {l["id"] for l in rose if "the alpha plays it nowhere" in l["notes"]}
    if len(unplayed) != 4 or placed != unplayed | {l["id"] for l in originals}:
        fail(f"{ROSE_SCRIPT.name}: must play his four unplayed lines and his six originals, found {sorted(placed)}")
    table = doc[doc.find("#### " + ROSE):]
    if doc.find("#### " + ROSE) < 0 or re.findall(r"^\| `([a-z0-9_]+)` \|", table, re.M)[:len(rose)] != [l["id"] for l in rose]:
        fail(f"{DOC.name}: the {ROSE} table does not list the JSON's entries in order")
    check_installed_voice(rose, "rose", face=False)
    check_announcer(data)
    # retail Quake 4's radio, as measured: curve, drive, post-drive correction and keys
    for name in ("RADIO_CURVE = (", "RADIO_POST = (", "RADIO_DRIVE = ", "KEY_UP = ", "KEY_DOWN = ", "def radio_level("):
        if name not in tool:
            fail(f"{TOOL.name}: the radio preset needs {name.strip(' =(')}")

    awakening = args.awakening or ROOT / ".home" / "q4xbase"
    have = (awakening / "sound").is_dir()
    if have:
        for line in speech + [l for l in darn + strauss + tak + marks + mitch + nava + dek + meak + rose if l.get("reference_seconds")]:
            if not (awakening / line["original"]).is_file():
                fail(f"{line['id']}: original {line['original']} not found")
    print(f"voice_generation_lines: ok ({len(data['lines'])} lines, {len(data.get('voices', {}))} voice profiles, "
          f"content {'checked' if have else 'not available'})")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except AssertionError as error:
        print(f"voice_generation_lines: FAILED: {error}")
        sys.exit(1)
