#!/usr/bin/env python3
"""Contract checks for openQ4 sand/terrain weapon hit and explosion dust/dirt effects."""

from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
PAK0 = ROOT / "content" / "baseoq4" / "pak0"
TERRAIN_DEF = PAK0 / "def" / "terrain_effects_openq4.def"
TERRAIN_FX_DIR = PAK0 / "effects"

REQUIRED_WEAPON_MAPPINGS = (
    "fx_terrain_effects/weapons/machinegun/impact_concrete",
    "fx_terrain_effects/weapons/machinegun/impact_default",
    "fx_terrain_effects/weapons/machinegun/impact_default_mp",
    "fx_terrain_effects/weapons/shotgun/impact_concrete",
    "fx_terrain_effects/weapons/shotgun/impact_default",
    "fx_terrain_effects/weapons/shotgun/impact_default_mp",
    "fx_terrain_effects/weapons/nailgun/impact_concrete",
    "fx_terrain_effects/weapons/nailgun/impact_default",
    "fx_terrain_effects/weapons/nailgun/impact_default_mp",
    "fx_terrain_effects/weapons/railgun/impact_concrete",
    "fx_terrain_effects/weapons/railgun/impact_default",
    "fx_terrain_effects/weapons/railgun/impact_default_mp",
    "fx_terrain_effects/weapons/blaster/impact_default",
    "fx_terrain_effects/weapons/blaster/charged/impact_default",
    "fx_terrain_effects/weapons/hyperblaster/impact_concrete",
    "fx_terrain_effects/weapons/hyperblaster/impact_default",
    "fx_terrain_effects/weapons/hyperblaster/impact_default_mp",
    "fx_terrain_effects/weapons/lightninggun/impact",
    "fx_terrain_effects/weapons/lightninggun/impact_mp",
    "fx_terrain_effects/weapons/gauntlet/impact",
    "fx_terrain_effects/weapons/rocketlauncher/impact_concrete",
    "fx_terrain_effects/weapons/rocketlauncher/impact",
    "fx_terrain_effects/weapons/rocketlauncher/detonate",
    "fx_terrain_effects/weapons/rocketlauncher/impact_mp",
    "fx_terrain_effects/weapons/rocketlauncher/detonate_mp",
    "fx_terrain_effects/weapons/grenadelauncher/impact_concrete",
    "fx_terrain_effects/weapons/grenadelauncher/impact",
    "fx_terrain_effects/weapons/grenadelauncher/detonate",
    "fx_terrain_effects/weapons/grenadelauncher/impact_mp",
    "fx_terrain_effects/weapons/grenadelauncher/detonate_mp",
    "fx_terrain_effects/weapons/napalmgun/impact",
    "fx_terrain_effects/weapons/napalmgun/detonate",
    "fx_terrain_effects/weapons/dmg/impact_default",
    "fx_terrain_effects/weapons/dmg/impact_default_mp",
    "fx_terrain_effects/moveables/barrel/explode",
    "fx_terrain_effects/explosions/barrel",
)

# Retail Quake 4 declared a few dirt/sand assets in .mtr/.sndshd whose backing files
# never shipped in retail PK4s. Guard against regressing onto them.
FORBIDDEN_UNSHIPPED_REFS = (
    "effects_bulletimpact_dirt",
    "effects_bulletimpact_dirt_shotgun",
    "gfx/effects/particles_shapes/sand",
)


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def parse_terrain_def(path: pathlib.Path) -> dict[str, str]:
    raw = strip_comments(path.read_text(encoding="utf-8"))
    match = re.search(r"entityDef\s+terrain_effects_openq4\s*\{(.*?)\}", raw, flags=re.DOTALL)
    assert match is not None, f"Missing entityDef terrain_effects_openq4 in {path}"
    body = match.group(1)
    pairs = re.findall(r'"([^"]+)"\s+"([^"]*)"', body)
    assert pairs, f"No key/value pairs found in terrain_effects_openq4 ({path})"
    mapping: dict[str, str] = {}
    for key, val in pairs:
        assert key not in mapping, f"Duplicate key {key!r} in {path}"
        assert key.startswith("fx_terrain_"), f"Key {key!r} must start with 'fx_terrain_' for CacheDictionaryMedia precaching"
        assert val.endswith(".fx"), f"Mapped value {val!r} for {key!r} must end with .fx"
        mapping[key] = val
    return mapping


def check_fx_file(fx_path: pathlib.Path) -> None:
    raw = fx_path.read_text(encoding="utf-8")
    cleaned = strip_comments(raw)

    # Balanced braces
    depth = 0
    for ch in cleaned:
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            assert depth >= 0, f"Unbalanced closing brace in {fx_path}"
    assert depth == 0, f"Unclosed brace in {fx_path} (depth={depth})"

    rel = fx_path.relative_to(PAK0).as_posix()
    expected_decl = rel[:-3]  # strip .fx
    header = re.search(r"^\s*effect\s+(\S+)\s*\{", cleaned, flags=re.MULTILINE)
    assert header is not None, f"Missing 'effect <name> {{' header in {fx_path}"
    assert header.group(1) == expected_decl, (
        f"Effect decl name mismatch in {fx_path}: got {header.group(1)!r}, expected {expected_decl!r}"
    )

    # Must contain at least one spawner or emitter
    assert re.search(r"\b(spawner|emitter)\s+\"", cleaned), f"No spawner/emitter stages in {fx_path}"

    # Must not reference unshipped retail sound/texture assets
    lower = cleaned.lower()
    for forbidden in FORBIDDEN_UNSHIPPED_REFS:
        assert forbidden.lower() not in lower, f"{fx_path} references unshipped retail asset {forbidden!r}"


def check_cpp_wiring() -> None:
    checks = {
        ROOT / "src/game/TerrainEffects.h": ("G_IsSandOrTerrainSurfaceName", "G_ResolveTerrainEffectVariant", "G_ProbeGroundTerrainSurface", "G_PrecacheTerrainEffects"),
        ROOT / "src/game/TerrainEffects.cpp": ("terrain_effects_openq4", "textures/rock/", "textures/terminal/", "G_IsExplicitLooseTerrainTypeName"),
        ROOT / "src/game/Game_local.cpp": ("G_ResolveTerrainEffectVariant", "G_IsExplicitLooseTerrainTypeName", "tr.c.materialType, tr.c.material"),
        ROOT / "src/game/Projectile.cpp": ("G_ProbeGroundTerrainSurface", "tr.c.materialType, tr.c.material"),
        ROOT / "src/game/weapon/WeaponGauntlet.cpp": ("G_IsSandOrTerrainSurface", "tr.c.materialType, tr.c.material"),
        ROOT / "src/game/weapon/WeaponLightningGun.cpp": ("impactMaterialType, impactMaterial", "impactEffectDecl"),
        ROOT / "src/game/Moveable.cpp": ("G_ProbeGroundTerrainSurface", "groundMatType, groundMat"),
        ROOT / "src/game/Misc.cpp": ("G_ProbeGroundTerrainSurface", "groundMatType, groundMat"),
        ROOT / "src/game/Player.cpp": ("G_PrecacheTerrainEffects()",),
    }
    for path, tokens in checks.items():
        text = path.read_text(encoding="utf-8")
        for token in tokens:
            assert token in text, f"Expected wiring token {token!r} in {path}"


def main() -> int:
    assert TERRAIN_DEF.is_file(), f"Missing {TERRAIN_DEF}"
    assert TERRAIN_FX_DIR.is_dir(), f"Missing {TERRAIN_FX_DIR}"

    mapping = parse_terrain_def(TERRAIN_DEF)

    for key in REQUIRED_WEAPON_MAPPINGS:
        assert key in mapping, f"Missing required terrain mapping key {key!r} in {TERRAIN_DEF}"

    referenced_files: set[pathlib.Path] = set()
    for key, rel_fx in mapping.items():
        fx_path = PAK0 / rel_fx
        assert fx_path.is_file(), f"Mapping {key!r} points to missing file {fx_path}"
        referenced_files.add(fx_path.resolve())

    all_fx_files = sorted(TERRAIN_FX_DIR.glob("openq4_terrain_*.fx"))
    assert all_fx_files, f"No .fx files found in {TERRAIN_FX_DIR}"

    for fx_path in all_fx_files:
        assert fx_path.resolve() in referenced_files, f"Orphaned terrain effect file {fx_path} not mapped in {TERRAIN_DEF}"
        check_fx_file(fx_path)

    check_cpp_wiring()
    print(f"terrain effects contract: {len(all_fx_files)} dust/dirt FX files and {len(mapping)} mappings verified")
    return 0


if __name__ == "__main__":
    sys.exit(main())
