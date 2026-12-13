#!/usr/bin/env python3
"""Extract real monster navigation, path prediction, obstacle avoidance, AAS, FOV,
and aiming implementations into a single include for the native regression test."""
from pathlib import Path
import sys

from async_drop_client_contract import function_body


EXTRACTIONS = (
    ("Winding2D.cpp", ("bool GetAxialBevel(", "void idWinding2D::ExpandForAxialBox(")),
    ("AI_pathing.cpp", ("static bool SegmentIntersectsWinding2D(", "static bool LineIntersectsWall(",
                        "bool idAI::PredictPath(")),
    ("AAS_routing.cpp", ("static ID_INLINE unsigned short SaturatingTravelTime(",)),
    ("AASFile_sample.cpp", ("void idAASFileLocal::PushPointIntoAreaNum(",)),
    ("Actor.cpp", ("bool idActor::CheckFOV(",)),
    ("AI.cpp", ("void idAI::GetPredictedAimDirOffset (",)),
)


def generate(output_path: Path, *input_paths: Path) -> None:
    by_name = {p.name: p for p in input_paths}
    chunks: list[str] = []
    for filename, signatures in EXTRACTIONS:
        src_path = by_name[filename]
        source = src_path.read_text(encoding="utf-8", errors="replace")
        for sig in signatures:
            idx = source.index(sig)
            line = source.count("\n", 0, idx) + 1
            chunks.append(f'#line {line} "{src_path.resolve().as_posix()}"\n')
            chunks.append(function_body(source, sig) + "\n")
    output_path.write_text("".join(chunks), encoding="utf-8")


if __name__ == "__main__":
    generate(Path(sys.argv[1]), *(Path(p) for p in sys.argv[2:]))
