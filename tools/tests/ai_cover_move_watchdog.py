#!/usr/bin/env python3
"""A move to cover must give up a cover point the AI cannot physically reach.

Stock idAI ends MOVE_TO_COVER only within AI_COVER_MINRANGE / 2 (2 units) of
the point, and its BlockedFailSafe body is commented out. Some cover features
sit in space the AAS treats as open but the collision model does not: in The
Awakening's M08 Cryofac, chamfered pillar trims stop a marine's box 7-8 units
short of two features, and Tak and Navajas walked in place against them for
6-18 seconds, out of sight of the enemy, while the 5 second cover re-check
chose the same feature again.

This contract checks:

* idAI::MoveToCover skips a feature where the AI's box, shrunk by the move's
  2 unit arrival range and lifted off the floor by a step, does not fit at the
  pushed cover point, tests that afresh each time (a mover may be what blocks
  it), and otherwise keeps the best feature;
* ai_coverMoveTimeout exists with its 1.5 second default, and 0 disables it;
* idAI::AnimMove counts stalled time only while moving to cover, unscripted
  and outside actions, and measures it in thinking time, not wall-clock time;
* a stalled AI already within AI_COVER_MINRANGE of the feature simply stops
  (it is behind cover); otherwise it rejects the feature, releases the
  reservation before StopMove (rvAITactical::OnStopMoving dereferences the
  reserved feature when the AI counts as behind cover), invalidates the cover
  and forces a tactical update;
* StartMove restarts the count;
* the tactical sensor's searches skip rejected features, and neither the
  watchdog nor the rejections are saved, so the save format is unchanged.
"""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
AI = ROOT / "src" / "game" / "ai"
GAMESYS = ROOT / "src" / "game" / "gamesys"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"Required source file not found: {path}")
    return path.read_text(encoding="latin-1")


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


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def require(text: str, tokens: tuple[str, ...], context: str) -> None:
    for token in tokens:
        if token not in text:
            raise AssertionError(f"{context} lacks {token!r}")


def main() -> None:
    cvars = read(GAMESYS / "SysCvar.cpp")
    if not re.search(r'idCVar ai_coverMoveTimeout\(\s*"ai_coverMoveTimeout",\s*"1\.5"', cvars):
        raise AssertionError("ai_coverMoveTimeout is not defined with its 1.5 second default")
    if "extern idCVar\tai_coverMoveTimeout;" not in read(GAMESYS / "SysCvar.h"):
        raise AssertionError("ai_coverMoveTimeout is not declared")

    move_cpp = read(AI / "AI_Move.cpp")
    move_h = read(AI / "AI_Move.h")
    for member in ("idVec3\t\t\t\t\tcoverProgressOrigin;", "int\t\t\t\t\t\tcoverStallTime;"):
        if member not in move_h:
            raise AssertionError(f"idMoveState lacks {member.split()[-1]}")

    anim = strip_comments(body(move_cpp, "void idAI::AnimMove( void )"))
    watchdog_start = anim.find("ai_coverMoveTimeout.GetFloat()")
    if watchdog_start < 0:
        raise AssertionError("idAI::AnimMove does not run the cover-move watchdog")
    watchdog = anim[watchdog_start:anim.index("move.fl.onGround = physicsObj.OnGround();", watchdog_start)]
    require(watchdog, (
        "coverTimeoutSec > 0.0f",
        "move.moveCommand == MOVE_TO_COVER",
        "move.fl.moving",
        "!aifl.scripted",
        "aifl.action",
        "Square( AI_COVER_STALL_RADIUS )",
        "move.coverStallTime += gameLocal.msec",
        "SEC2MS( coverTimeoutSec )",
        "DistanceTo2d( aasSensor->ReservedOrigin() ) < AI_COVER_MINRANGE",
        "StopMove( MOVE_STATUS_DONE );",
        "aasSensor->Reject( stuck, AI_COVER_REJECT_TIME );",
        "combat.coverValidTime = 0;",
        "OnCoverInvalidated();",
        "ForceTacticalUpdate();",
        "StopMove( MOVE_STATUS_DEST_UNREACHABLE );",
    ), "cover-move watchdog")
    give_up = watchdog[watchdog.index("aasSensor->Reject("):]
    if give_up.index("aasSensor->Reserve( NULL );") > give_up.index("StopMove( MOVE_STATUS_DEST_UNREACHABLE );"):
        raise AssertionError("the watchdog must release the reservation before StopMove")
    if "gameLocal.time -" in watchdog or "gameLocal.GetTime() -" in watchdog:
        raise AssertionError("the watchdog must count thinking time, so dormancy never reads as a stall")

    cover = strip_comments(body(move_cpp, "bool idAI::MoveToCover( float minRange, float maxRange, aiTactical_t coverType )"))
    require(cover, (
        "const float coverRange = AI_COVER_MINRANGE / 2.0f;",
        "coverFit[0].x += coverRange;",
        "coverFit[1].y -= coverRange;",
        "coverFit[0].z += physicsObj.GetMaxStepHeight ( );",
        "physicsObj.GetClipMask ( ) & ~CONTENTS_BODY",
        "gameLocal.TraceBounds ( this, fitTrace, org, org, coverFit, coverFitMask, this )",
        "StartMove ( MOVE_TO_COVER, org, areaNum, enemy.ent, feature, AI_COVER_MINRANGE / 2.0f )",
    ), "idAI::MoveToCover fit test")
    # The fit test must run on the point the move will actually seek, after it
    # is pushed into its area, and must leave the best fitting feature first.
    if cover.index("aas->PushPointIntoAreaNum( areaNum, org );") > cover.index("gameLocal.TraceBounds"):
        raise AssertionError("idAI::MoveToCover must test the fit at the pushed cover point")
    fit = cover[cover.index("gameLocal.TraceBounds"):cover.index("if ( !feature )")]
    if "continue;" not in fit or "break;" not in fit:
        raise AssertionError("idAI::MoveToCover must skip a feature that does not fit and stop at the first that does")
    # A mover (Cryofac's ice wall) can be what blocks a feature, so a failed
    # fit must not keep the feature out of later searches.
    if "Reject" in fit:
        raise AssertionError("idAI::MoveToCover must test the fit afresh, not reject the feature")

    start = strip_comments(body(move_cpp, "bool idAI::StartMove ( aiMoveCommand_t command"))
    require(start, ("move.coverStallTime\t\t\t= 0;",), "idAI::StartMove")

    for signature in ("void idMoveState::Save( idSaveGame *savefile ) const",
                      "void idMoveState::Restore( idRestoreGame *savefile )"):
        if "cover" in strip_comments(body(move_cpp, signature)):
            raise AssertionError(f"{signature} serializes watchdog state; it must stay out of the save")

    sensor = read(AI / "AAS_tactical.cpp")
    if "virtual void\t\t\tReject(aasFeature_t* f, int durationMs) = 0;" not in read(AI / "AAS_tactical.h"):
        raise AssertionError("rvAASTacticalSensor does not expose Reject")
    search = strip_comments(body(sensor, "void rvAASTacticalSensorLocal::Search()"))
    # Search runs the cheap feature filters, then the AAS walk test, then the owner
    # distance test; a rejected feature must be skipped ahead of all of them.
    rejected = search.find("if (IsRejected(featurePtr))")
    for test in ("if (!TestValidExceptOwnerDistance(featurePtr, straightDistanceToFeature))",
                 "aas->WalkPathValid(areaNumOwner, mFromOwner.mOrigin, sr.mAreaNum, featureOrigin,"):
        tested = search.find(test)
        if rejected < 0 or tested < 0 or rejected > tested:
            raise AssertionError("tactical searches must skip rejected features before testing them")
    reject = strip_comments(body(sensor, "void rvAASTacticalSensorLocal::Reject(aasFeature_t* f, int durationMs)"))
    require(reject, ("gameLocal.GetTime() + durationMs", "% MAX_REJECTED"), "rvAASTacticalSensorLocal::Reject")
    save = strip_comments(body(sensor, "void\trvAASTacticalSensorLocal::Save(idSaveGame *savefile)"))
    restore = strip_comments(body(sensor, "void\trvAASTacticalSensorLocal::Restore(idRestoreGame *savefile)"))
    if "Reject" in save or "Reject" in restore.replace("ClearRejected();", ""):
        raise AssertionError("rejected features must stay out of the save")
    if "ClearRejected();" not in restore:
        raise AssertionError("Restore must clear rejected features")

    print("ai_cover_move_watchdog: ok")


if __name__ == "__main__":
    main()
