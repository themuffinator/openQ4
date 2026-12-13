#!/usr/bin/env python3
"""Execute the production multiplayer lag-compensation state machine.

tools/tests/native/MpLagCompensationFixture.cpp supplies a mock server - players walking
through a rewind history, a network system reporting each client's prediction lead and
round trip, and user info carrying the advertised remote extrapolation - and the
history, estimate, advertisement and rewind/restore functions are spliced in verbatim
from src/game/Game_local.cpp.

The fixture proves the coupled contract MP-07 asks for: a client in legacy prediction
is rewound by its whole displayed pose age; a client that extrapolates remote players
forward has that extrapolation taken off, so the two corrections never stack; every
client-authored term is bounded by what the server measured; and the history is
invalidated across teleports, respawns, slot reuse and map loads. Horde monsters (MP-26)
are rewound by the whole displayed age, with their combat model and head, a head hit
resolves its monster, and a teleport, a death or a non-Horde match leaves them alone.
A rail that passes through an actor ignores it next, head included, so the actor takes
one hit.

Single-reversal controls then re-run the fixture against mutated production source and
require each one to fail, so the fixture cannot quietly stop checking what it claims.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

FUNCTIONS = (
    "void idGameLocal::ResetMPLagCompensationHistory(",
    "void idGameLocal::CaptureMPLagCompensationFrame(",
    "void idGameLocal::InvalidateMPLagCompensationHistory(",
    "void idGameLocal::InvalidateMPLagCompensationEntity(",
    "bool idGameLocal::SelectMPLagCompensationFrame(",
    "bool idGameLocal::SelectMPLagCompensationMonsterFrame(",
    "void idGameLocal::EstimateMPLagCompensation(",
    "bool idGameLocal::ComputeMPLagCompensationRewind(",
    "int idGameLocal::AdvertisedRemoteExtrapolationTics(",
    "int idGameLocal::RemoteExtrapolationMS(",
    "void idGameLocal::UpdateAdvertisedRemoteExtrapolation(",
    # file-static helpers of the rewind bracket, ahead of their callers
    "static void ShiftActorCombatModel(",
    "static const idEntity *ResolveLagCompTargetEntity(",
    "bool idGameLocal::BeginMPLagCompensation(",
    "void idGameLocal::EndMPLagCompensation(",
    "bool idGameLocal::ResolveMPLagCompensationHit(",
    "idVec3 idGameLocal::MPLagCompensationOffset(",
)

STRUCTS = (
    "struct mpLagCompFrame_t {",
    "struct mpLagCompMonsterSlot_t {",
    "struct mpLagCompRestore_t {",
    "struct mpLagCompEstimate_t {",
)

# HitScan's pass through an actor (capped at maxPenetrations) and where its next trace starts.
PENETRATION = "if ( ent->IsType ( idActor::GetClassType() ) && penetrate > 0.0f && penetrations < maxPenetrations )"
RAIL_CONTINUATION = "start = traceCollisionPoint + dir * 0.5f;"

# Each control reverses one agreement; the fixture must fail on every one.
MUTATIONS = (
    (
        "extrapolation ignored (both corrections stack)",
        "return Min( leadMS, AdvertisedRemoteExtrapolationTics( clientNum ) * GetMSec() );",
        "return 0;",
    ),
    (
        "lead no longer capped by the measured round trip",
        "estimate.poseAgeMS = Max( 0, Min( claim, ceiling ) - estimate.extrapolationMS );",
        "estimate.poseAgeMS = Max( 0, claim - estimate.extrapolationMS );",
    ),
    (
        "advertisement parsed without bounds",
        'if ( !idNumericString::ParseUnsignedBounded( userInfo[ clientNum ].GetString( "net_mpRemoteExtrapolation", "0" ), 64, tics ) ) {',
        'tics = atoi( userInfo[ clientNum ].GetString( "net_mpRemoteExtrapolation", "0" ) ); if ( false ) {',
    ),
    (
        "hit target not returned to the present",
        "restoreState[ i ] = restoreState[ --restoreCount ];",
        "return false;",
    ),
    (
        # the player history's check; the monster history repeats the same line
        "future stamps accepted after a map load",
        "// a stamp ahead of us is stale state from before a map load reset the clock\n"
        "\t\tif ( frame.time > time || frame.time < oldestAcceptableTime ) {",
        "// a stamp ahead of us is stale state from before a map load reset the clock\n"
        "\t\tif ( frame.time < oldestAcceptableTime ) {",
    ),
    (
        "monster rewind takes the players' extrapolation off",
        "const int monsterClaim = estimate.leadMS + GetMSec();",
        "const int monsterClaim = estimate.leadMS + GetMSec() - estimate.extrapolationMS;",
    ),
    (
        "monster combat model left in the present",
        "ShiftActorCombatModel( ai, restore.originalRenderOrigin + shift, rewoundHeadPtr );",
        "(void)rewoundHeadPtr;",
    ),
    (
        "head hit not resolved to its monster",
        "idEntity *master = hit->GetBindMaster();",
        "idEntity *master = NULL;",
    ),
    (
        "teleported monster keeps its samples",
        "void idGameLocal::InvalidateMPLagCompensationEntity( const idEntity *ent ) {\n\tif ( ent == NULL ) {",
        "void idGameLocal::InvalidateMPLagCompensationEntity( const idEntity *ent ) {\n\tif ( true ) {",
    ),
    (
        "monsters recorded outside Horde",
        "if ( !MPGameTypeHasAny( gameType, GTF_HORDE ) ) {",
        "if ( false ) {",
    ),
    (
        # ignoring only the head lets the next trace hit its body: two hits per actor
        "a rail through a head ignores only the head",
        "additionalIgnore = ( actualHitEnt && !actorOwnsPart ) ? actualHitEnt : ent;",
        "additionalIgnore = actualHitEnt ? actualHitEnt : ent;",
    ),
)


def block(source: str, signature: str) -> str:
    """Return one brace-delimited block, from its signature to the matching closing brace."""
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def build_fixture(game_local: str, header: str, gauntlet: str | None = None,
                  lightning: str | None = None) -> str:
    # The history/monster/restore sizes, verbatim: the restore array holds players and monsters.
    enum_start = header.rindex("enum {", 0, header.index("MP_LAGCOMP_HISTORY ="))
    sizes = block(header[enum_start:], "enum {") + ";"
    structs = sizes + "\n" + "\n".join(block(header, signature) + ";" for signature in STRUCTS)
    bodies = "\n".join(block(game_local, signature) for signature in FUNCTIONS)
    harness = (ROOT / "tools/tests/native/MpLagCompensationFixture.cpp").read_text(encoding="utf-8")
    if gauntlet is None:
        gauntlet = (ROOT / "src/game/weapon/WeaponGauntlet.cpp").read_text(encoding="utf-8")
    if lightning is None:
        lightning = (ROOT / "src/game/weapon/WeaponLightningGun.cpp").read_text(encoding="utf-8")
    hitscan = block(game_local, "idEntity* idGameLocal::HitScan(")
    resolution = hitscan[hitscan.index("collisionPoint = tr.c.point"):hitscan.index("// computing the collisionArea")]
    penetration = block(hitscan, PENETRATION)
    return (harness.replace("// PRODUCTION_STRUCTS", structs).replace("// PRODUCTION_FUNCTIONS", bodies)
            .replace("// PRODUCTION_GAUNTLET_RESOLVE", block(gauntlet, "if ( lagCompApplied )"))
            .replace("// PRODUCTION_LIGHTNING_RESOLVE", block(lightning, "if ( lagCompApplied )"))
            .replace("// PRODUCTION_HITSCAN_RESOLVE", resolution)
            .replace("// PRODUCTION_HITSCAN_PENETRATE", penetration))


def compile_and_run(source: str, directory: Path, name: str, compiler: str) -> subprocess.CompletedProcess:
    cpp = directory / f"{name}.cpp"
    exe = directory / (f"{name}.exe" if os.name == "nt" else name)
    cpp.write_text(source, encoding="utf-8")
    command = [compiler, "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-parameter",
               "-Wno-unused-const-variable", "-Wno-unused-function", f"-I{ROOT}", str(cpp), "-o", str(exe)]
    if os.environ.get("MP_MATCH_TEST_SANITIZERS") == "1":
        command += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    subprocess.run(command, cwd=directory, check=True)
    return subprocess.run([str(exe)], cwd=directory, capture_output=True, text=True)


def main() -> None:
    game_local = (ROOT / "src/game/Game_local.cpp").read_text(encoding="utf-8")
    header = (ROOT / "src/game/Game_local.h").read_text(encoding="utf-8")
    compiler = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    if not compiler:
        raise RuntimeError("A C++ compiler is required for the lag compensation fixture")

    output = ROOT / ".tmp"
    output.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mp-lag-compensation-", dir=output) as directory:
        path = Path(directory)
        result = compile_and_run(build_fixture(game_local, header), path, "lagcomp", compiler)
        if result.returncode != 0:
            raise SystemExit(f"mp_lag_compensation_state: FAILED\n{result.stdout}{result.stderr}")

        for index, (label, original, mutated) in enumerate(MUTATIONS):
            if game_local.count(original) != 1:
                raise SystemExit(f"mp_lag_compensation_state: mutation anchor not unique: {label}")
            control = compile_and_run(
                build_fixture(game_local.replace(original, mutated, 1), header), path, f"control{index}", compiler
            )
            if control.returncode == 0:
                raise SystemExit(f"mp_lag_compensation_state: control did not fail: {label}")

        # Execute the real weapon resolution blocks too: restoring physics alone
        # does not put an impact/beam in the present or keep a rail ray straight.
        gauntlet = (ROOT / "src/game/weapon/WeaponGauntlet.cpp").read_text(encoding="utf-8")
        lightning = (ROOT / "src/game/weapon/WeaponLightningGun.cpp").read_text(encoding="utf-8")
        old_restore = "if ( lagCompApplied ) { gameLocal.EndMPLagCompensation( lagCompRestore, lagCompRestoreCount ); }"
        if block(game_local, "idEntity* idGameLocal::HitScan(").count(RAIL_CONTINUATION) != 1:
            raise SystemExit("mp_lag_compensation_state: control anchor not unique: rail continuation moved with the impact")
        controls = (
            ("gauntlet impact left in the past", game_local,
             gauntlet.replace(block(gauntlet, "if ( lagCompApplied )"), old_restore, 1), lightning),
            ("lightning endpoints left in the past", game_local, gauntlet,
             lightning.replace(block(lightning, "if ( lagCompApplied )"), old_restore, 1)),
            ("rail continuation moved with the impact",
             game_local.replace(RAIL_CONTINUATION, "start = collisionPoint + dir * 0.5f;"), gauntlet, lightning),
            ("chain endpoints not translated", game_local.replace(
                "return restoreState[ i ].originalOrigin - restoreState[ i ].rewoundOrigin;", "return vec3_origin;"),
             gauntlet, lightning),
        )
        for index, (label, local, melee, beam) in enumerate(controls):
            control = compile_and_run(build_fixture(local, header, melee, beam), path, f"weapon{index}", compiler)
            if control.returncode == 0:
                raise SystemExit(f"mp_lag_compensation_state: control did not fail: {label}")

    print(f"mp_lag_compensation_state: ok ({len(MUTATIONS) + len(controls)} single-reversal controls fail)")


if __name__ == "__main__":
    main()
