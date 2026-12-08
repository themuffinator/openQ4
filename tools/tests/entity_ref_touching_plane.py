#!/usr/bin/env python3
"""An entity whose box only touches an area BSP plane is placed on both sides
of it.

R_CreateEntityRefs places an entity in the portal areas its oriented box
reaches, through idRenderWorldLocal::PushPolytopeIntoTree_r. The walk sent a
box to one side of a node's plane when the box's distance from the plane,
less or plus its radius, was >= 0 or <= 0: a box that only touched the plane
went to its own side alone. A brush model built inside world solid with one
face flush on an area's boundary reaches that area only through the face, so
it was placed in no area and never drawn, though it still collided. Doom 3's
d3dm4 has such a floor (nkd_func_static_441), and PREY's Feeding Tower B
(func_static_9250, a glass pane) and Harvester B (func_static_6252) have one
each. Found and fixed by Zekken01 in openPR06 (pull request #84).

The tests are now > 0 and < 0. This script checks the source, then runs the
walk's side choice, as the source has it, on boxes flush with a plane from
either side and for either orientation of the plane.
"""
from __future__ import annotations

import operator
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

OPS = {">=": operator.ge, ">": operator.gt, "<=": operator.le, "<": operator.lt}


def read(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def strip_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    return re.sub(r"//[^\n]*", "", source)


def body(source: str, signature: str) -> str | None:
    start = source.find(signature)
    if start < 0:
        return None
    open_brace = source.find("{", start)
    depth = 0
    for i in range(open_brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[open_brace:i + 1]
    return None


def sides(front_op, back_op, center: float, extent: float, normal: float, dist: float) -> set[str]:
    """The children PushPolytopeIntoTree_r walks for a box on an axial plane.

    The plane is normal * z + dist; the box spans center +- extent on z.
    """
    distance = center * normal + dist
    radius = abs(normal) * extent
    if front_op(distance - radius, 0.0):
        return {"front"}
    if back_op(distance + radius, 0.0):
        return {"back"}
    return {"front", "back"}


def main() -> int:
    failures = []

    walk = body(strip_comments(read("src/renderer/RenderWorld.cpp")),
                "void idRenderWorldLocal::PushPolytopeIntoTree_r(")
    if walk is None:
        print("FAILED: RenderWorld.cpp has no idRenderWorldLocal::PushPolytopeIntoTree_r")
        return 1

    front = re.search(r"if\s*\(\s*distance\s*-\s*radius\s*(>=|>)\s*0(?:\.0)?f?\s*\)", walk)
    back = re.search(r"if\s*\(\s*distance\s*\+\s*radius\s*(<=|<)\s*0(?:\.0)?f?\s*\)", walk)
    if front is None or back is None:
        print("FAILED: PushPolytopeIntoTree_r no longer tests distance - radius and distance + radius against 0")
        return 1
    front_op, back_op = OPS[front.group(1)], OPS[back.group(1)]

    # d3dm4's floor: a box from z -192 to -128 in world solid, under an area
    # whose boundary is z = -128. Either orientation of the plane must reach
    # the area's side.
    flush_cases = [
        # (normal, dist, side the area is on)
        (1.0, 128.0, "front"),    # z + 128: front is above
        (-1.0, -128.0, "back"),   # -z - 128: back is above
    ]
    for normal, dist, area_side in flush_cases:
        got = sides(front_op, back_op, -160.0, 32.0, normal, dist)
        if area_side not in got:
            failures.append(f"a box flush below the plane {normal:+g}z{dist:+g} goes only {sorted(got)}; "
                            f"its area is on the {area_side} side")

    # A box clear of the plane still goes to its own side only.
    for normal, dist in ((1.0, 128.0), (-1.0, -128.0)):
        got = sides(front_op, back_op, -170.0, 32.0, normal, dist)
        own = "front" if (-170.0 * normal + dist) > 0 else "back"
        if got != {own}:
            failures.append(f"a box clear of the plane {normal:+g}z{dist:+g} goes {sorted(got)}, not {own} alone")

    # A box across the plane goes both ways.
    got = sides(front_op, back_op, -128.0, 32.0, 1.0, 128.0)
    if got != {"front", "back"}:
        failures.append(f"a box across the plane goes {sorted(got)}")

    if failures:
        for failure in failures:
            print(f"FAILED: {failure}")
        return 1
    print("entity_ref_touching_plane: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
