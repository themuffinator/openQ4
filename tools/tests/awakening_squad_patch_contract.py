#!/usr/bin/env python3
"""The Awakening's marines wear their own squads' patches (docs/user/awakening.md).

- An armoured marine's two squad patches are its decal_rhino surfaces, swapped
  by a squad skin. Quake 4 draws nine squads; openQ4 draws Falcon (The
  Awakening's squad, which still wore Viper's patch from before its renaming),
  Fox and Hades with tools/assets/awakening_squad_patches.py into pak3.
- Each openQ4 skin swaps both patches for openQ4 decal materials, which blend
  like retail's (double-strength modulate, so their 128 grey is invisible) and
  whose images are 256x256 true-colour TGAs the generator reproduces.
- idEntity::Spawn calls Awakening_ApplySquadPatch after the persona's keys are
  copied (persona_viper sets the Viper skin) and before the skin is parsed.
  It acts only in The Awakening's single player, picks the skin from the
  squad npc_description names (English or the retail language-table id), and
  changes only a marine with no skin or a squad skin.
"""

from __future__ import annotations

import hashlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PAK3 = ROOT / "content" / "baseoq4" / "pak3"
MATERIALS = PAK3 / "materials" / "awakening_squad_patches_openq4.mtr"
SKINS = PAK3 / "skins" / "openq4_awakening_squads.skin"
IMAGES = PAK3 / "models" / "openq4" / "awakening" / "marine"
GENERATOR = ROOT / "tools" / "assets" / "awakening_squad_patches.py"
PATCHES = ROOT / "src" / "game" / "awakening" / "SquadPatches.inl"
ENTITY = ROOT / "src" / "game" / "Entity.cpp"
GAME_LOCAL = ROOT / "src" / "game" / "Game_local.cpp"
SQUADS = ["falcon", "fox", "hades"]
# Quake 4's own squad skins and the language-table ids its maps use for them.
RETAIL = {
    "Viper": "#str_400233", "Eagle": "#str_400266", "Raven": "#str_400230", "Wolf": "#str_400260",
    "Badger": "#str_400207", "Cobra": "#str_400290", "Warthog": "#str_400294", "Kodiak": "#str_400212",
}

failures: list[str] = []


def check(condition: bool, message: str) -> None:
    if not condition:
        failures.append(message)


def main() -> int:
    materials = MATERIALS.read_text(encoding="ascii")
    skins = SKINS.read_text(encoding="ascii")
    for squad in SQUADS:
        body = re.search(rf"skin skins/openq4/awakening/marine/{squad}\s*\{{(.*?)\}}", skins, re.S)
        check(body is not None, f"skin {squad} is not declared")
        if body is None:
            continue
        pairs = dict(line.split() for line in body.group(1).strip().splitlines())
        expected = {
            "models/characters/marine/decal_rhino": f"models/openq4/awakening/marine/decal_{squad}",
            "models/characters/marine/decal_rhino2": f"models/openq4/awakening/marine/decal_{squad}2",
        }
        check(pairs == expected, f"skin {squad} must swap exactly both patches for its own")
        for suffix in ("", "2"):
            name = f"decal_{squad}{suffix}"
            decl = re.search(rf"^models/openq4/awakening/marine/{name}\s*\{{(.*?)^\}}", materials, re.S | re.M)
            check(decl is not None, f"material {name} is not declared")
            if decl is not None:
                text = decl.group(1)
                check("DECAL_MACRO" in text and "translucent" in text, f"{name} must be a translucent decal")
                check("blend GL_DST_COLOR, GL_SRC_COLOR" in text, f"{name} must modulate like retail's patches")
                check(f"map models/openq4/awakening/marine/{name}.tga" in text, f"{name} has no image")
            image = IMAGES / f"{name}.tga"
            data = image.read_bytes() if image.is_file() else b""
            # True-colour (RLE or raw), 256x256, 24 bits.
            check(len(data) > 18 and data[2] in (2, 10) and data[12:16] == bytes([0, 1, 0, 1]) and data[16] == 24,
                  f"{image.name} is not a 256x256 RGB TGA")

    patches = PATCHES.read_text(encoding="utf-8")
    check("gameLocal.isMultiplayer || !FS_AwakeningActive()" in patches, "squad patches must be Awakening single player only")
    for squad in SQUADS:
        check(f'"{squad.capitalize()} Squad",' in patches and f'"skins/openq4/awakening/marine/{squad}"' in patches,
              f"{squad} is missing from the squad table")
    for squad, string_id in RETAIL.items():
        check(re.search(rf'"{squad} Squad",\s*"{string_id}",\s*"skins/models/characters/marine/{squad.lower()}"', patches)
              is not None, f"{squad} is missing from the squad table")
    check(re.search(r'"Rhino Squad",\s*"#str_400214",\s*""', patches) is not None, "Rhino must restore the default patch")
    check('"char_q4x_marine_dekard"' in patches, "Dekard's own class must wear Falcon")
    check("!Awakening_IsSquadSkin( skin )" in patches, "a dressed body must keep its skin")
    check("declManager->FindSkin( patch->skin, false ) == NULL" in patches, "a missing skin must leave the marine alone")

    entity = ENTITY.read_text(encoding="latin-1")
    spawn = entity[entity.index("void idEntity::Spawn( void ) {"):]
    persona = spawn.find("spawnArgs.Copy ( *dict );")
    apply = spawn.find("Awakening_ApplySquadPatch( spawnArgs );")
    parse = spawn.find("gameEdit->ParseSpawnArgsToRenderEntity( &spawnArgs, &renderEntity );")
    check(0 <= persona < apply < parse, "the squad patch must follow the persona and precede the skin's parse")
    repair = spawn.find("Awakening_RepairPersona( spawnArgs );")
    check(0 <= repair < persona, "the persona repair must run before the persona's keys are copied")
    m01 = re.search(r"void Awakening_RepairPersona\( idDict &args \) \{(.*?)\n\}", patches, re.S)
    check(m01 is not None, "Awakening_RepairPersona is not defined in SquadPatches.inl")
    if m01 is not None:
        body = m01.group(1)
        for key in ("gameLocal.isMultiplayer", "FS_AwakeningActive()", '"persona_q4x_darnell_pfc"',
                    '"persona_q4x_navajas_pvt"'):
            check(key in body, f"the persona repair must use {key}")
    for cls in ("m01_navajas", "m01_navajas_unarmed"):
        check(f'"{cls}",' in patches, f"the persona repair must cover {cls}, whose m01 def names Darnell's persona")
    check('#include "awakening/SquadPatches.h"' in entity, "Entity.cpp must include SquadPatches.h")
    check('#include "awakening/SquadPatches.inl"' in GAME_LOCAL.read_text(encoding="latin-1"),
          "Game_local.cpp must compile SquadPatches.inl")

    try:
        import PIL  # noqa: F401
    except ImportError:
        print("awakening_squad_patch_contract: Pillow unavailable, generator reproduction skipped")
    else:
        with tempfile.TemporaryDirectory() as out:
            subprocess.run([sys.executable, str(GENERATOR), "--out", out], check=True)
            for squad in SQUADS:
                for suffix in ("", "2"):
                    name = f"decal_{squad}{suffix}.tga"
                    fresh = hashlib.sha256((Path(out) / name).read_bytes()).hexdigest()
                    committed = hashlib.sha256((IMAGES / name).read_bytes()).hexdigest()
                    check(fresh == committed, f"generator does not reproduce {name}")

    if failures:
        for failure in failures:
            print("FAIL:", failure)
        return 1
    print("awakening_squad_patch_contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
