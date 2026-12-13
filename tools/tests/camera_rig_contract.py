#!/usr/bin/env python3
"""Camera rigs (src/game/CameraRig.cpp): hand-over, demo speed, lens, key times and cuts.

A camRigPlay during a rig ends that rig under its own name, runs none of its
then-commands and leaves the new rig the demo speed from before the old ramp.
A seek that ends a ramped rig still queues the speed back. A clip orbit's lens
widening never narrows a wide key. camRigHere prints the 4:3 base field of view
keys hold, and rig time while a rig plays. Key times stay within a day, so key
spans fit an int, and a malformed number refuses the rig. A trace that finds no
clip world reads as a clear line, the angle spline reuses the neighbours'
positions, and the rig's cuts mark its view as one. A ramp step that runs
after its rig has ended or been replaced changes nothing, and a cut into a
player's own view marks it as one.
"""

from __future__ import annotations

import math
import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
RIG = "src/game/CameraRig.cpp"
RIG_H = "src/game/CameraRig.h"
KEY_TIME_LIMIT_MS = 86400000


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


def blank_literals(source: str) -> str:
    """The source with comments and string/character literals blanked, offsets kept."""
    out = list(source)
    i = 0
    n = len(source)
    while i < n:
        c = source[i]
        if source.startswith("//", i):
            end = source.find("\n", i)
            end = n if end < 0 else end
            out[i:end] = " " * (end - i)
            i = end
        elif source.startswith("/*", i):
            end = source.find("*/", i + 2)
            end = n if end < 0 else end + 2
            for k in range(i, end):
                if source[k] != "\n":
                    out[k] = " "
            i = end
        elif c in "\"'":
            j = i + 1
            while j < n and source[j] != c:
                j += 2 if source[j] == "\\" else 1
            for k in range(i + 1, min(j, n)):
                out[k] = " "
            i = j + 1
        else:
            i += 1
    return "".join(out)


def function_body(source: str, signature: str, context: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"{context}: missing {signature!r}")
    code = blank_literals(source)
    opening = code.find("{", start + len(signature))
    depth = 0
    for index in range(opening, len(code)):
        if code[index] == "{":
            depth += 1
        elif code[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1 : index]
    raise AssertionError(f"{context}: unterminated body for {signature!r}")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"{context}: missing {needle!r}")


def reject(text: str, needle: str, context: str) -> None:
    if needle in text:
        raise AssertionError(f"{context}: unexpected {needle!r}")


def require_before(text: str, first: str, second: str, context: str) -> None:
    a = text.find(first)
    if a < 0 or text.find(second, a + len(first)) < 0:
        raise AssertionError(f"{context}: expected {first!r} before {second!r}")


def calc_fov(base: float, aspect: float, fixed_horiz: bool) -> tuple[float, float]:
    """idGameLocal::CalcFov: base is a 4:3 horizontal fov, widened for wider screens."""
    half = math.tan(math.radians(base) * 0.5)
    if fixed_horiz:
        return base, math.degrees(2.0 * math.atan(half / aspect))
    fov_y = math.degrees(2.0 * math.atan(half * 0.75))
    if abs(aspect - 4.0 / 3.0) < 0.001:
        return base, fov_y
    fov_x = math.degrees(2.0 * math.atan(aspect * math.tan(math.radians(fov_y) * 0.5)))
    if fov_x < base:
        fov_x = base
        fov_y = math.degrees(2.0 * math.atan(half / aspect))
    return fov_x, fov_y


def key_fov(fov_x: float, fov_y: float, fixed_horiz: bool) -> float:
    """camRigHere: the base fov a key holds, from the view CalcFov made."""
    if fixed_horiz:
        return fov_x
    return min(fov_x, math.degrees(2.0 * math.atan(math.tan(math.radians(fov_y) * 0.5) * (4.0 / 3.0))))


def widened_fov(fov: float, widen: float) -> float:
    """idCameraRig::Evaluate: a clip orbit pulled in widens the lens."""
    if widen <= 1.001:
        return fov
    return min(max(100.0, fov), math.degrees(2.0 * math.atan(math.tan(math.radians(fov) * 0.5) * widen)))


def check_models() -> None:
    for fixed in (False, True):
        for aspect in (1.0, 5.0 / 4.0, 4.0 / 3.0, 16.0 / 10.0, 16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0):
            for base in (5.0, 30.0, 60.0, 90.0, 106.3, 120.0, 150.0):
                fov_x, fov_y = calc_fov(base, aspect, fixed)
                printed = key_fov(fov_x, fov_y, fixed)
                if abs(printed - base) > 1e-3:
                    raise AssertionError(f"camRigHere fov {printed:.4f} for base {base} at aspect {aspect:.3f}")
                again = calc_fov(printed, aspect, fixed)
                if abs(again[0] - fov_x) > 1e-3 or abs(again[1] - fov_y) > 1e-3:
                    raise AssertionError(f"a pasted camRigHere key films a different view at aspect {aspect:.3f}")
    for tenths in range(50, 1501, 25):
        fov = tenths * 0.1
        for widen in (1.0, 1.002, 1.25, 1.5, 2.0, 3.0):
            result = widened_fov(fov, widen)
            if result < fov - 1e-4:
                raise AssertionError(f"clip widening narrows fov {fov} to {result} at widen {widen}")
            if result > max(100.0, fov) + 1e-4:
                raise AssertionError(f"clip widening passes its cap: fov {fov} -> {result} at widen {widen}")
    if abs(widened_fov(120.0, 1.002) - 120.0) > 1e-4:
        raise AssertionError("a 120 degree clip orbit pops narrower as a wall pulls it in")
    if 2 * KEY_TIME_LIMIT_MS > 2**31 - 1:
        raise AssertionError("the span between two in-range key times overflows an int")


def check_source() -> None:
    source = read(RIG)
    header = read(RIG_H)
    context = RIG

    load = function_body(source, "bool idCameraRig::Load( const char *name )", context)
    require(load, "loadedName = path;", f"{context} Load stages the rig's name")
    reject(load, "rigName = path;", f"{context} Load renames a rig that is still playing")

    play = function_body(source, "void idCameraRig::Play( const char *then )", context)
    require_before(play, 'cvarSystem->GetCVarFloat( "mvd_scale" )', "if ( active ) {",
                   f"{context} Play reads the speed before ending a rig")
    require_before(play, "speedBefore = restoreSpeed;", "Stop();",
                   f"{context} a replaced ramp hands on the speed from before it")
    require_before(play, "thenCommand.Clear();", "Stop();", f"{context} a replaced rig hands on nothing")
    require_before(play, "Stop();", "rigName = loadedName;", f"{context} CAMRIG_END keeps the ended rig's name")
    require_before(play, "rigName = loadedName;", "CAMRIG_START", f"{context} CAMRIG_START names the new rig")
    require(play, "restoreSpeed = speedBefore > 0.0f ? speedBefore : 1.0f;", f"{context} Play keeps a positive speed")
    reject(play, 'restoreSpeed = cvarSystem->GetCVarFloat( "mvd_scale" );',
           f"{context} Play reads the speed after the replaced rig's restore was queued")
    require(play, "lastKey = -1;", f"{context} a new rig's first view is a cut")

    stop = function_body(source, "void idCameraRig::Stop( void )", context)
    reject(stop, "GetDemoState()", f"{context} a seek has left DEMO_PLAYING before it ends a ramped rig")
    require_before(stop, "demoSpeed %.3f", "thenCommand", f"{context} the speed comes back before the then-commands")
    require(stop, "lastSpeed = 0.0f;", f"{context} Stop forgets the ramp it put back")
    require(stop, "CMD_EXEC_INSERT", f"{context} the restore runs ahead of queued script")
    require(stop, 'GetCVarFloat( "mvd_scale" ) - restoreSpeed',
            f"{context} a ramp whose queued steps are dropped still gets its speed back")

    shutdown = function_body(source, "void idCameraRig::MapShutdown( void )", context)
    require_before(shutdown, "thenCommand.Clear();", "Stop();", f"{context} a seek or level change hands on nothing")

    helper = function_body(source, "static bool CamRig_ParseKeyTime( idLexer &src, float scale, int &keyTime )", context)
    require_before(helper, "FLOAT_IS_NAN( value )", "idMath::Ftoi( value )",
                   f"{context} a non-finite key time never reaches Ftoi")
    require_before(helper, f"idMath::Fabs( value ) > {KEY_TIME_LIMIT_MS}.0f", "idMath::Ftoi( value )",
                   f"{context} an out-of-range key time never reaches Ftoi")

    parse = function_body(source, "bool idCameraRig::Parse( const char *text, int length, const char *name )", context)
    require(parse, "CamRig_ParseKeyTime( src, 1.0f, key.time )", f"{context} time keys are range-checked")
    require(parse, "CamRig_ParseKeyTime( src, 1000.0f, key.time )", f"{context} seconds keys are range-checked")
    reject(parse, "idMath::Ftoi( src.ParseFloat()", f"{context} an unchecked key time conversion")
    if parse.count("src.HadError()") < 2:
        raise AssertionError(f"{context}: Parse must refuse a rig whose numbers failed to parse")
    require_before(parse, "src.HadError()", "a key needs a time", f"{context} a bad number refuses its key at once")

    evaluate = function_body(source, "void idCameraRig::Evaluate(", context)
    require(evaluate, "keyIndex = i;", f"{context} Evaluate reports the key it rests on")
    require(evaluate, "fov = Min( Max( 100.0f, fov ),", f"{context} clip widening never narrows a wide key")
    reject(evaluate, "fov = Min( 100.0f,", f"{context} clip widening caps a wide key narrower")
    require(evaluate, "KeyAngles( i - 1, p0 )", f"{context} the angle spline reuses the previous key's position")
    require(evaluate, "KeyAngles( j + 1, p3 )", f"{context} the angle spline reuses the next key's position")
    reject(evaluate, "KeyAngles( i - 1, KeyPosition(", f"{context} neighbour positions traced twice a tic")
    reject(evaluate, "KeyAngles( j + 1, KeyPosition(", f"{context} neighbour positions traced twice a tic")

    traces = [m.start() for m in re.finditer(r"trace_t trace;", source)]
    if len(traces) < 3:
        raise AssertionError(f"{context}: expected the rig's three clip traces")
    for start in traces:
        call = source.find("TracePoint(", start)
        if call < 0 or "trace.fraction = 1.0f;" not in source[start:call]:
            line = source.count("\n", 0, start) + 1
            raise AssertionError(f"{context}:{line}: a trace with no clip world leaves fraction unset")

    apply = function_body(source, "bool idCameraRig::Apply( renderView_t *view )", context)
    require_before(apply, "lastCut = lastKey < 0 || key < lastKey;", "lastKey = key;",
                   f"{context} the first view and a backward jump are cuts")
    require(apply, "lastCut = keys[ k ].cut;", f"{context} a jump to or past a cut key is a cut")
    require_before(apply, "if ( povOnly ) {", "view->forceUpdate = lastCut;",
                   f"{context} a cut marks the rig's own view on every call of its tic")
    require_before(apply, "if ( povOnly ) {", "view->vieworg = origin;",
                   f"{context} a player's own view leaves before the rig's view is set")
    pov_branch = apply[apply.find("if ( povOnly ) {"):apply.find("view->vieworg = origin;")]
    require(pov_branch, "view->forceUpdate = true;", f"{context} a cut into a player's own view marks it too")
    require(apply, 'va( "camRigSpeed %d %.3f\\n", camRigPlaySerial, speed )',
            f"{context} a ramp step names the rig that queued it")
    reject(apply, '"demoSpeed %.3f\\n", speed', f"{context} a bare demoSpeed ramp step outlives its rig")
    require_before(play, "Stop();", "camRigPlaySerial++;", f"{context} a replaced rig's queued steps go stale")

    speed_step = function_body(source, "static void CamRig_Speed_f( const idCmdArgs &args )", context)
    require(speed_step, "!gameCameraRig.IsActive()", f"{context} a step after its rig ended changes nothing")
    require(speed_step, "!= camRigPlaySerial", f"{context} a step from a replaced rig changes nothing")
    require(source, 'AddCommand( "camRigSpeed", CamRig_Speed_f,', f"{context} the ramp step command is registered")

    here = function_body(source, "static void CamRig_Here_f( const idCmdArgs &args )", context)
    require(here, "g_fixedHorizFOV.GetBool()", f"{context} camRigHere follows CalcFov's fixed-horizontal mode")
    require(here, "view->fov_y", f"{context} camRigHere recovers the base fov from fov_y")
    require(here, "( 4.0f / 3.0f )", f"{context} camRigHere's base fov is CalcFov's 4:3 reference")
    require(here, "gameCameraRig.RigTime()", f"{context} camRigHere prints rig time while a rig plays")
    reject(here, "angles.roll, view->fov_x );", f"{context} camRigHere prints the screen-widened fov_x")

    for pattern, what in (
        (r"\bidStr\s+loadedName;", "the staged rig name"),
        (r"\bint\s+lastKey;", "the last evaluated key"),
        (r"\bbool\s+lastCut;", "the cut flag"),
        (r"\bint\s+RigTime\( void \) const;", "the rig clock"),
    ):
        if re.search(pattern, header) is None:
            raise AssertionError(f"{RIG_H}: missing {what}")

    validator = read("tools/validation/openq4_validate.py")
    if "camera_rig_contract.py" not in validator:
        raise AssertionError("the validation runner does not run the camera rig contract")


def main() -> int:
    check_models()
    check_source()
    print("camera_rig_contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
