#!/usr/bin/env python3
"""Execute the production triangle-surface release against tracking allocators.

A light interaction surface built by R_CreateLightTris borrows the verts of its
ambient surface through a counted reference, and the ambient indexes and sil
edges when it uses them whole. The deferred drains free ambient surfaces and
their light tris in whatever order the frame lists hold them, and an ambient
surface can be drained a batch before its last light tris. Every block must
still be released exactly once, by its owner: an owner freed under its light
tris keeps every array they draw from until the last of them is released, and
no light tris may read its ambient surface after that surface is released.

tools/tests/native/TriSurfOwnershipTest.cpp splices in the production
R_ReferenceStaticTriSurfVerts, R_ReferenceStaticTriSurfIndexes and
R_ReallyFreeStaticTriSurf (src/rendergeo/RenderGeometryTriSurf.cpp) and
R_FreeDeferredTriSurfs (src/renderer/tr_main.cpp). Two seeded regressions
must fail the same scenarios, so the fixture keeps the power to see the
defects it guards against.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tools/tests/native/TriSurfOwnershipTest.cpp"
TRISURF = ROOT / "src/rendergeo/RenderGeometryTriSurf.cpp"
TR_MAIN = ROOT / "src/renderer/tr_main.cpp"

# Each regression replaces one production statement in R_ReallyFreeStaticTriSurf.
REGRESSIONS = (
    ("an owner under counted referrers is released at once",
     "if ( tri->referenceCount > 0 ) {", "if ( tri->referenceCount < 0 ) {"),
    ("the last referrer releases its owner while it still compares against it",
     "releaseOwner = owner;", "R_ReallyFreeStaticTriSurf( owner );"),
)


def definition(source: str, signature: str, context: str) -> str:
    start = source.find(signature)
    if start < 0 or source.find(signature, start + 1) >= 0:
        raise AssertionError(f"{context}: expected one definition starting {signature!r}")
    depth = 0
    for index in range(source.index("{", start), len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"{context}: unbalanced body for {signature!r}")


def production() -> dict[str, str]:
    trisurf = TRISURF.read_text(encoding="utf-8")
    tr_main = TR_MAIN.read_text(encoding="utf-8")
    return {
        "// @PRODUCTION_REFERENCE@": "\n\n".join((
            definition(trisurf, "void R_ReferenceStaticTriSurfVerts(", str(TRISURF)),
            definition(trisurf, "void R_ReferenceStaticTriSurfIndexes(", str(TRISURF)),
        )),
        "// @PRODUCTION_FREE@": definition(trisurf, "void R_ReallyFreeStaticTriSurf(", str(TRISURF)),
        "// @PRODUCTION_DRAIN@": definition(tr_main, "void R_FreeDeferredTriSurfs(", str(TR_MAIN)),
    }


def build_and_run(compiler: str, folder: Path, name: str, methods: dict[str, str]) -> subprocess.CompletedProcess:
    program = FIXTURE.read_text(encoding="utf-8")
    for marker, text in methods.items():
        if program.count(marker) != 1:
            raise AssertionError(f"{FIXTURE}: expected one {marker}")
        program = program.replace(marker, text)
    source = folder / f"{name}.cpp"
    binary = folder / (f"{name}.exe" if os.name == "nt" else name)
    source.write_text(program, encoding="utf-8")
    env = {**os.environ, "TMP": str(folder), "TEMP": str(folder), "TMPDIR": str(folder)}
    built = subprocess.run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)],
                           cwd=folder, env=env, capture_output=True, text=True)
    if built.returncode != 0:
        raise AssertionError(f"{name}: the fixture no longer compiles against the production functions:\n"
                             f"{built.stdout}{built.stderr}")
    return subprocess.run([str(binary)], cwd=folder, env=env, capture_output=True, text=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scratch", type=Path, default=ROOT / ".tmp",
                        help="parent directory for the disposable build folder")
    args = parser.parse_args()
    compiler = next((path for name in ("clang++", "g++", "c++") if (path := shutil.which(name))), None)
    if compiler is None:
        raise RuntimeError("a C++ compiler is required")
    methods = production()
    args.scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="renderer-trisurf-ownership-", dir=args.scratch) as directory:
        folder = Path(directory)
        ran = build_and_run(compiler, folder, "ownership", methods)
        print(ran.stdout + ran.stderr, end="")
        if ran.returncode != 0 or "scenarios passed" not in ran.stdout:
            raise AssertionError("the production triangle-surface release breaks its ownership contract")
        for index, (regression, statement, replacement) in enumerate(REGRESSIONS):
            seeded = dict(methods)
            free = seeded["// @PRODUCTION_FREE@"]
            if free.count(statement) != 1:
                raise AssertionError(f"R_ReallyFreeStaticTriSurf: expected one {statement!r} to seed a regression")
            seeded["// @PRODUCTION_FREE@"] = free.replace(statement, replacement)
            ran = build_and_run(compiler, folder, f"regression{index}", seeded)
            if ran.returncode == 0 or "FAIL " not in ran.stdout:
                raise AssertionError(f"the fixture no longer detects a seeded regression: {regression}\n"
                                     f"{ran.stdout}{ran.stderr}")
            print(f"seeded regression detected: {regression}")
    print("renderer_trisurf_ownership: ok")


if __name__ == "__main__":
    main()
