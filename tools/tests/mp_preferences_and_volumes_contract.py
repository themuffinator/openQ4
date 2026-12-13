#!/usr/bin/env python3
"""Contract checks for Multiplayer Preferences, Player Setup separation,
and independent MP Announcer / MP Ambient volume controls.

Verifies:
1. SSF_MP_ANNOUNCER and SSF_MP_AMBIENT sound shader flags and archived float
   CVars s_announcerVolume and s_mpAmbientVolume (default 1.0, range 0..1).
2. Isolation in idSoundChannel::UpdateVolume: SSF_MP_ANNOUNCER is scaled by
   s_announcerVolume in an else-if branch ahead of SoundIsDialogue (so SP
   s_dialogueVolume does not attenuate MP announcer voices), and SSF_MP_AMBIENT
   is scaled by s_mpAmbientVolume (leaving SP ambience untouched).
3. Runtime sound tagging in MultiplayerGame.cpp, StatManager.cpp, Entity.cpp,
   Light.cpp, and BSE_Segment.cpp.
4. Clean separation of menu concerns:
   - settings/game.rui has no MP-only pickup/opponent/force-model rows.
   - multiplayer.rui Player Setup is a single character-profile editor (Name,
     Clan Tag, Model, Marine Model, Strogg Model, Model Rotation, Rail Color,
     Handicap) with no preference tabs or preference rows.
   - mp_preferences.rui and touch/mp_preferences.rui carry the four MP
     Preferences tabs (Gameplay, Audio, HUD, Appearance), announcer/ambient
     volume sliders, and Weapon Order modal.
   - mp_escape.rui exposes the Audio section (Announcer, Announcer Volume,
     Ambient Volume, Hit Sound) and Preferences hand-off plate.
5. All 12 language tables localize every new MP Preferences / Player Setup key.
6. A 0.15.0 config's g_simpleItems and g_mpFlatOpponentWeapons pair moves to the
   merged g_simpleItems styles once, at startup.
"""

from __future__ import annotations

import json
import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "brazilian", "czech", "english", "french", "german", "hungarian",
    "italian", "polish", "russian", "spanish", "turkish", "ukrainian",
)


def read(relative: str) -> str:
    path = ROOT / relative
    if not path.is_file():
        raise AssertionError(f"missing required file: {relative}")
    return path.read_text(encoding="utf-8", errors="strict").replace("\r\n", "\n")


def require(text: str, token: str, context: str) -> None:
    if token not in text:
        raise AssertionError(f"missing {token!r} in {context}")


def reject(text: str, token: str, context: str) -> None:
    if token in text:
        raise AssertionError(f"unexpected {token!r} in {context}")


def load_rui(relative: str) -> dict:
    raw = read(relative)
    cleaned = re.sub(r"^\s*//.*$", "", raw, flags=re.M)
    return json.loads(cleaned)


def collect_ids(node: dict, out: set[str]) -> None:
    if "id" in node:
        out.add(node["id"])
    for child in node.get("children", ()):
        collect_ids(child, out)


def validate_sound_volumes() -> None:
    sound_h = read("src/sound/sound.h")
    if not re.search(r"SSF_MP_ANNOUNCER\s*=\s*BIT\(\s*27\s*\)", sound_h):
        raise AssertionError("missing SSF_MP_ANNOUNCER = BIT( 27 ) in sound.h")
    if not re.search(r"SSF_MP_AMBIENT\s*=\s*BIT\(\s*28\s*\)", sound_h):
        raise AssertionError("missing SSF_MP_AMBIENT = BIT( 28 ) in sound.h")

    snd_system = read("src/sound/snd_system.cpp")
    for name in ("s_announcerVolume", "s_mpAmbientVolume"):
        match = re.search(
            rf'idCVar\s+{name}\(\s*"{name}",\s*"1",\s*([^,]+),\s*"[^"]*",\s*0\.0f,\s*1\.0f\s*\)',
            snd_system,
        )
        if match is None:
            raise AssertionError(f"{name} must default to 1 with range 0.0f..1.0f in snd_system.cpp")
        flags = match.group(1)
        for flag in ("CVAR_SOUND", "CVAR_ARCHIVE", "CVAR_FLOAT"):
            require(flags, flag, f"{name} flags")

    snd_emitter = read("src/sound/snd_emitter.cpp")
    require(snd_emitter, "extern idCVar s_announcerVolume;", "snd_emitter.cpp")
    require(snd_emitter, "extern idCVar s_mpAmbientVolume;", "snd_emitter.cpp")
    update_start = snd_emitter.index("void idSoundChannel::UpdateVolume(")
    update_end = snd_emitter.index("\n}\n", update_start)
    update_body = snd_emitter[update_start:update_end]
    announcer_pos = update_body.index("SSF_MP_ANNOUNCER")
    dialogue_pos = update_body.index("SoundIsDialogue(")
    if not (0 < announcer_pos < dialogue_pos):
        raise AssertionError("SSF_MP_ANNOUNCER must be evaluated before SoundIsDialogue in UpdateVolume")
    require(update_body, "else if( ( parms.soundShaderFlags & SSF_MP_ANNOUNCER ) != 0 )", "UpdateVolume announcer branch")
    require(update_body[announcer_pos:dialogue_pos], "s_announcerVolume.GetFloat()", "UpdateVolume announcer scaling")
    require(update_body[announcer_pos:dialogue_pos], "\n\telse\n", "UpdateVolume dialogue isolation")
    require(update_body, "SSF_MP_AMBIENT", "UpdateVolume ambient branch")
    require(update_body, "s_mpAmbientVolume.GetFloat()", "UpdateVolume ambient scaling")

    mp_game = read("src/game/MultiplayerGame.cpp")
    require(mp_game, "SSF_NO_CAPTION | SSF_MP_ANNOUNCER", "MultiplayerGame.cpp PlayAnnouncerSounds")

    stat_mgr = read("src/game/mp/stats/StatManager.cpp")
    require(stat_mgr, "SSF_NO_CAPTION | SSF_MP_ANNOUNCER", "StatManager.cpp StartAwardSound")

    entity_cpp = read("src/game/Entity.cpp")
    require(
        entity_cpp,
        "gameLocal.isMultiplayer && ( IsType( idSound::GetClassType() ) || IsType( idLight::GetClassType() ) )",
        "Entity.cpp MP ambient speaker/light tagging",
    )
    require(entity_cpp, "SSF_MP_AMBIENT", "Entity.cpp")

    light_cpp = read("src/game/Light.cpp")
    require(light_cpp, "gameLocal.isMultiplayer ? SSF_MP_AMBIENT : 0", "Light.cpp broken light MP ambient tagging")

    bse_cpp = read("src/bse/BSE_Segment.cpp")
    require(bse_cpp, "game != NULL && game->IsMultiplayer()", "BSE_Segment.cpp MP check")
    require(bse_cpp, "effect->GetAmbient() ? SSF_MP_AMBIENT : 0", "BSE_Segment.cpp MP ambient tagging")


def validate_menu_separation() -> None:
    # 1. Retained Game Options has no MP-only item/opponent/force-model controls.
    game_doc = load_rui("content/baseoq4/pak0/guis/menu/settings/game.rui")
    game_ids: set[str] = set()
    collect_ids(game_doc["root"], game_ids)
    for forbidden in ("game_simpleitems", "game_opponentweapons", "game_forcemodel"):
        if forbidden in game_ids:
            raise AssertionError(f"MP-only control {forbidden!r} must not remain on settings/game.rui")
    if "gameForceModel" in game_doc["actions"]:
        raise AssertionError("gameForceModel action must not remain on settings/game.rui")

    # 2. Player Setup on multiplayer.rui is a clean single-view character editor.
    mp_doc = load_rui("content/baseoq4/pak0/guis/menu/multiplayer.rui")
    mp_ids: set[str] = set()
    collect_ids(mp_doc["root"], mp_ids)
    for required in (
        "preferences", "summary-preferences",
        "setup-name", "setup-clan", "setup-model", "setup-model-marine",
        "setup-model-strogg", "setup-rotation", "setup-rail", "setup-handicap",
        "setup-close", "setup-preview",
    ):
        if required not in mp_ids:
            raise AssertionError(f"missing {required!r} on multiplayer.rui")
    for prefix in ("setup-tab-", "setup-hud-", "setup-opponents-", "setup-teammates-"):
        leaked = sorted(i for i in mp_ids if i.startswith(prefix))
        if leaked:
            raise AssertionError(f"preference widgets leaked into Player Setup: {leaked}")
    for forbidden in ("setup-weaponorder", "setup-identity", "setup-force", "weaponOrderModal"):
        if forbidden in mp_ids:
            raise AssertionError(f"preference widget {forbidden!r} must not remain in multiplayer.rui Player Setup")

    # 3. Multiplayer Preferences (desktop & touch) cover all four tabs, volumes, and moved settings.
    for path in (
        "content/baseoq4/pak0/guis/menu/mp_preferences.rui",
        "content/baseoq4/pak0/guis/menu/touch/mp_preferences.rui",
    ):
        prefs_doc = load_rui(path)
        prefs_ids: set[str] = set()
        collect_ids(prefs_doc["root"], prefs_ids)
        for required in (
            "mpprefs_autojoin", "mpprefs_weaponorder", "mpprefs_announcer",
            "mpprefs_announcervolume", "mpprefs_ambientvolume", "mpprefs_hitsound",
            "mpprefs_scoreplums", "mpprefs_damagenumbers", "mpprefs_horderadar",
            "mpprefs_forcemodel", "mpprefs_forcemarine", "mpprefs_forcestrogg",
            "mpprefs_simpleitems",
            "mpprefs_playershadows", "mpprefs_itemshadows", "weaponOrderModal",
        ):
            if required not in prefs_ids:
                raise AssertionError(f"missing {required!r} in {path}")
        if "mpprefs_opponentweapons" in prefs_ids:
            raise AssertionError(f"mpprefs_opponentweapons must be merged into mpprefs_simpleitems in {path}")

    # 4. In-match Escape card exposes Settings -> Audio and Preferences hand-off.
    esc_doc = load_rui("content/baseoq4/pak0/guis/menu/mp_escape.rui")
    esc_ids: set[str] = set()
    collect_ids(esc_doc["root"], esc_ids)
    for required in (
        "settings-tab-audio", "settings-section-audio",
        "settings-audio-announcer", "settings-audio-announcervolume",
        "settings-audio-mpambientvolume", "settings-audio-hitsound",
        "settings-mpSettingsPreferences", "settings-weaponorder",
    ):
        if required not in esc_ids:
            raise AssertionError(f"missing {required!r} in mp_escape.rui")


def validate_localization() -> None:
    # Gather every #str_234xxx key used by the MP Preferences / Player Setup UI generators.
    sources = "\n".join(
        read(rel)
        for rel in (
            "tools/ui/retained_mp_preferences.py",
            "tools/ui/retained_player_setup.py",
            "tools/ui/retained_mp_page.py",
            "tools/ui/retained_mp_menus.py",
            "tools/ui/retained_tooltips.py",
        )
    )
    keys = sorted(set(re.findall(r"#str_234\d{3}", sources)))
    if len(keys) < 90:
        raise AssertionError(f"expected at least 90 #str_234xxx keys in UI generators, found {len(keys)}")
    for lang in LANGUAGES:
        table = read(f"content/baseoq4/pak0/strings/{lang}_openq4.lang")
        defined = set(re.findall(r'^\s*"(#str_\d+)"\s+"[^"]+"', table, re.M))
        missing = [k for k in keys if k not in defined]
        if missing:
            raise AssertionError(f"{lang}_openq4.lang missing keys: {missing[:10]}")


def validate_simple_items_migration() -> None:
    # 0.15.0's g_simpleItems 3 (the sweep) and its separate g_mpFlatOpponentWeapons
    # move to the merged 0..5 styles once, only for a config that still carries the old cvar.
    common = read("src/framework/Common.cpp")
    start = common.index("static void Common_MigrateLegacySimpleItems( void ) {")
    body = common[start:common.index("\n}\n", start)]
    for token in (
        "g_simpleItemsStylesMigrated.GetBool()",
        'cvarSystem->Find( "g_mpFlatOpponentWeapons" )',
        "( legacyHeldWeapons->GetFlags() & CVAR_STATIC ) == 0",
        '!Common_HasStartupVariable( "g_simpleItems" )',
        "migrated = heldWeapons ? 5 : 4;",
        "} else if ( style == 2 && heldWeapons ) {",
        'cvarSystem->SetCVarInteger( "g_simpleItems", migrated, CVAR_ARCHIVE );',
        "g_simpleItemsStylesMigrated.SetBool( true );",
    ):
        require(body, token, "Common_MigrateLegacySimpleItems")
    calls = common[common.index("\tCommon_MigrateLegacyAutoSwitchDefault();\n"):]
    require(calls[:200], "\tCommon_MigrateLegacySimpleItems();\n", "the startup migrations in Common.cpp")


def main() -> None:
    validate_sound_volumes()
    validate_menu_separation()
    validate_localization()
    validate_simple_items_migration()
    print("mp_preferences_and_volumes_contract: ok")


if __name__ == "__main__":
    main()
