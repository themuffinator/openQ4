#!/usr/bin/env python3
"""Monster combat keeps the stock game's pacing, aim and reactions.

This contract checks:

* idAI::State_Wait_Action reads actionSkipTime before CheckPainActions, whose
  pain action starts through PerformAction and so resets actionSkipTime; a
  pain interruption then moves the action timers forward by the interrupted
  action's skip time, never back;
* idAI::AttackRanged keeps the direction GetAimDir writes when no trajectory is
  clear (its lead and ballistic arc included) and aims at the target's bounds
  centre only when GetAimDir wrote no direction;
* idAI::ReactToShotAt leaves combat.tacticalFlinches alone, so the cover rule
  that counts close calls stays dormant, as in the stock game;
* rvAIManager::ReactToPlayerAttack rejects a shot early only outside a sphere
  that contains the whole expanded reaction box, corners included;
* rvAASFindGoalForAttack keeps each area's first verdict in an area-indexed
  table: a revisited area gets that verdict again, so FindNearestGoal labels
  its flood as before, but the area's goals are collected only once;
* a teleport dropper's spawner outlives the dropper's death and goes with the
  corpse, so pods already thrown still deliver; a dropper stopped with both
  cannon sides blocked forces a tactical update from Think, at most once a
  second and never while an attack find runs, and never from FilterTactical.
"""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
AI = ROOT / "src" / "game" / "ai"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"Required source file not found: {path}")
    return path.read_text(encoding="latin-1")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"Missing {signature}")
    depth = 0
    for index in range(source.index("{", start), len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"Unbalanced body for {signature}")


def require(text: str, tokens: tuple[str, ...], context: str) -> None:
    for token in tokens:
        if token not in text:
            raise AssertionError(f"{context} lacks {token!r}")


def check_pain_skip() -> None:
    states = strip_comments(read(AI / "AI_States.cpp"))
    wait = body(states, "stateResult_t idAI::State_Wait_Action ( const stateParms_t& parms )")
    saved = wait.find("const int skipTime = actionSkipTime;")
    pain = wait.find("CheckPainActions ( )")
    if saved < 0 or pain < 0 or saved > pain:
        raise AssertionError("State_Wait_Action must read actionSkipTime before CheckPainActions resets it")
    branch = wait[pain:wait.index("return SRESULT_DONE;", pain)]
    require(branch, ("if ( skipTime > actionTime )", "actionTime = skipTime;", "actionTimerPain.Reset ( actionTime );"),
            "the State_Wait_Action pain branch")
    if "actionSkipTime" in branch:
        raise AssertionError("the pain branch must use the skip time read before the pain action started")


def check_ranged_aim(ai: str) -> None:
    ranged = body(ai, "idProjectile* idAI::AttackRanged (")
    start = ranged.find("dir.Zero();")
    fallback = ranged.find("dir = target->GetPhysics()->GetAbsBounds().GetCenter() - muzzleOrigin;")
    if start < 0 or fallback < 0 or start > fallback:
        raise AssertionError("idAI::AttackRanged must clear dir before GetAimDir and fall back afterwards")
    aim = re.sub(r"\s+", " ", ranged[start:fallback])
    if "GetAimDir(" not in aim or "attack_predict ) && dir.LengthSqr() < 1e-4f ) {" not in aim:
        raise AssertionError("idAI::AttackRanged must keep GetAimDir's direction and fall back only when it wrote none")


def check_shot_reactions(ai: str) -> None:
    if "tacticalFlinches" in body(ai, "void idAI::ReactToShotAt ("):
        raise AssertionError("idAI::ReactToShotAt must not count tacticalFlinches; the stock game never did")
    manager = strip_comments(read(AI / "AI_Manager.cpp"))
    react = body(manager, "void rvAIManager::ReactToPlayerAttack (")
    require(react, (
        "const idBounds expandedBounds = absBounds.Expand( expandSize );",
        "const float hitRadius = expandedBounds.GetRadius( absBounds.GetCenter() );",
        "expandedBounds.LineIntersection (",
    ), "rvAIManager::ReactToPlayerAttack")


def check_attack_find() -> None:
    header = read(AI / "AAS_Find.h")
    attack = header[header.index("class rvAASFindGoalForAttack"):]
    attack = attack[:attack.index("};")]
    require(attack, ("idList<byte>\t\tareaVerdicts;", "bool\t\t\t\tareaRevisited;"), "rvAASFindGoalForAttack")
    if "seenAreas" in attack:
        raise AssertionError("rvAASFindGoalForAttack must not search a list of seen areas")
    find = strip_comments(read(AI / "AAS_Find.cpp"))
    init = body(find, "void rvAASFindGoalForAttack::Init ( void )")
    reset = init.find("areaVerdicts.SetNum( 0, false );")
    early = init.find("return;")
    if reset < 0 or (early >= 0 and reset > early):
        raise AssertionError("rvAASFindGoalForAttack::Init must forget the verdicts of an earlier search first")
    test_area = body(find, "bool rvAASFindGoalForAttack::TestArea(")
    require(test_area, (
        "areaRevisited = false;",
        "areaVerdicts.SetNum( file->GetNumAreas(), false );",
        "areaRevisited = true;",
        "return areaVerdicts[areaNum] == ATTACK_AREA_PASSED;",
        "areaVerdicts[areaNum] = passed ? ATTACK_AREA_PASSED : ATTACK_AREA_FAILED;",
    ), "rvAASFindGoalForAttack::TestArea")
    if "FindIndex" in test_area:
        raise AssertionError("rvAASFindGoalForAttack::TestArea must look areas up by number, not search a list")
    # A revisit returns the stored verdict; only a first test reaches the range and PVS checks.
    if test_area.index("areaRevisited = true;") > test_area.index("gameLocal.pvs.GetPVSAreas("):
        raise AssertionError("a revisited area must take its stored verdict before the range and PVS tests")
    test_point = body(find, "bool rvAASFindGoalForAttack::TestPoint (")
    revisit = test_point.find("if ( areaRevisited ) {")
    if revisit < 0 or revisit > test_point.index("cachedGoals.Alloc ( );"):
        raise AssertionError("rvAASFindGoalForAttack::TestPoint must collect a revisited area's goals only once")


def check_teleport_dropper() -> None:
    dropper = strip_comments(read(AI / "Monster_TeleportDropper.cpp"))
    if "OnDeath" in dropper:
        raise AssertionError("a teleport dropper's death must leave its spawner, so pods already thrown deliver")
    require(body(dropper, "rvMonsterTeleportDropper::~rvMonsterTeleportDropper ( void )"),
            ("spawner.GetEntity()->PostEventMS( &EV_Remove, 0 );",), "the teleport dropper destructor")
    think = re.sub(r"\s+", " ", body(dropper, "void rvMonsterTeleportDropper::Think ( void )"))
    require(think, (
        "leftSideBlocked && rightSideBlocked && move.fl.done && !aifl.action",
        "!aasFind",
        "combat.tacticalUpdateTime && gameLocal.time - combat.tacticalUpdateTime >= 1000",
        "ForceTacticalUpdate();",
    ), "rvMonsterTeleportDropper::Think")
    filter_tactical = body(dropper, "int rvMonsterTeleportDropper::FilterTactical ( int availableTactical )")
    if "ForceTacticalUpdate" in filter_tactical:
        raise AssertionError("FilterTactical runs on every update; forcing from it restarts the attack find each frame")
    require(filter_tactical, ("availableTactical |= AITACTICAL_RANGED_BIT;",), "rvMonsterTeleportDropper::FilterTactical")


def main() -> None:
    ai = strip_comments(read(AI / "AI.cpp"))
    check_pain_skip()
    check_ranged_aim(ai)
    check_shot_reactions(ai)
    check_attack_find()
    check_teleport_dropper()
    print("ai_combat_parity_contract: ok")


if __name__ == "__main__":
    main()
