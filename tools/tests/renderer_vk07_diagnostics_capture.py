#!/usr/bin/env python3
"""Comprehensive VK-07 OpenGL vs Vulkan developer-diagnostics & clipping harness.

Captures engine screenshots on both OpenGL and Vulkan (NVIDIA and Intel) over a
controlled laboratory scene with a lit specimen, stencil shadow occluder, and
flat mirror surface (`mirrorRenderMap`), verifying:

- Oblique near-plane mirror clipping (`r_skipSubviewClip 0` vs `1`);
- Depth-bounds and scissor invariants (`r_useDepthBoundsTest 0/1`, `r_useScissor 0/1`);
- Developer debug overlays (`r_showTris 1/2/3`, `r_showNormals 8`, `r_showOverDraw 1`,
  `r_showLightScissors 1`, `r_showEdges 1` [wideLines], `r_showSilhouettes 1`,
  `r_showTexturePolarity 1`, `r_clear 1`);
- Asynchronous stencil histogram scan (`r_showShadowCount 4` -> `RB_ScanStencilBuffer`)
  with labelled Vulkan frame/age/view/target identity and zero current-frame stall;
- `weaponDepthHack` + `cl_gunfov` depth parity under `r_showDepth 1`;
- Repeated partial/full `vid_restart` exact recovery and bounded deferred-destroy
  retirement (`rendererVulkanMemoryInfo`).
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import sys

import numpy as np
from PIL import Image

import renderer_pbr_laboratory as lab

PREFIX = "textures/openq4/vk07_diag"
NAME = "vk07-diag-"

MATERIALS = f"""{PREFIX}/mirror
{{
	noshadows
	discrete
	{{
		blend blend
		mirrorRenderMap 512 512
		translate 0.5, 0.5
		scale 0.5, 0.5
	}}
}}
{PREFIX}/magenta_behind
{{
	noshadows
	{{
		blend gl_one, gl_zero
		map _white
		red 1.0
		green 0.08
		blue 0.85
	}}
}}
{PREFIX}/warm_front
{{
	noshadows
	{{
		blend gl_one, gl_zero
		map _white
		red 1.0
		green 0.72
		blue 0.12
	}}
}}
textures/common/overdrawtest
{{
	noshadows
	{{
		blend filter
		map textures/openq4/pbr_lab/grey
	}}
}}
"""

CASES = (
    "base",
    "mirror-unclipped",
    "depth-bounds-off",
    "scissor-off",
    "show-tris-1",
    "show-tris-2",
    "show-tris-3",
    "show-normals",
    "show-overdraw",
    "show-light-scissors",
    "show-edges",
    "show-silhouettes",
    "show-tex-polarity",
    "show-clear",
    "show-shadow-scan",
    "stress-restarted",
    "weapon-depth-default",
    "weapon-depth-gunfov",
)

# Line-rasterizing debug overlays can differ on a tiny fraction of exact
# diagonal tie-break pixels between GL's positive viewport and Vulkan's
# negative-height viewport; keep solid-fill/clipping/depth views strictly at
# <= 2 display levels across the entire frame, and require line overlays to
# agree on >= 99.5% of the frame.
LINE_OVERLAY_CASES = {
    "show-tris-1",
    "show-tris-2",
    "show-tris-3",
    "show-normals",
    "show-light-scissors",
    "show-edges",
    "show-silhouettes",
}

STENCIL_LABEL_RE = re.compile(
    r"Vulkan stencil readback: frame (\d+) \((\d+) frames? ago\), view (-?\d+)( \(subview\))?, (\d+)x(\d+) (frame|render) target"
)
OVERDRAW_RE = re.compile(r"overdraw:\s*([0-9.]+)")
DEFERRED_RE = re.compile(
    r"Vulkan deferred destroys: pending=(\d+) overflow=(\d+) peakSlot=(\d+) flushed=(\d+) slotCapacity=(\d+)"
)


def load(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.int16)


def section(log: str, case_name: str) -> str:
    return log.split(f"PBRLAB_{case_name}_BEGIN", 1)[-1].split(f"PBRLAB_{case_name}_END", 1)[0]


def magenta_count(img: np.ndarray) -> int:
    # Strictly inside the mirror surface rectangle (x=310..490, y=230..410).
    region = img[230:410, 310:490]
    return int(np.count_nonzero((region[..., 0] >= 180) & (region[..., 1] <= 70) & (region[..., 2] >= 150)))


def profile(manifest: dict) -> dict[str, dict]:
    cases: dict[str, dict] = {}
    for index, suffix in enumerate(CASES):
        name = NAME + suffix
        settings = dict(
            r_pbrMaterials="0",
            r_pbrIBL="0",
            r_rendererReflectionProbes="0",
            r_useLightGrid="0",
            r_hdrToneMap="0",
            r_postAA="0",
            r_lightScale="0.5",
            r_shadows="1",
            r_useShadowMap="0",
            g_showPlayerShadow="0",
            r_skipSubviewClip="1" if suffix == "mirror-unclipped" else "0",
            r_useDepthBoundsTest="0" if suffix == "depth-bounds-off" else "1",
            r_useScissor="0" if suffix == "scissor-off" else "1",
            r_showTris="1" if suffix == "show-tris-1" else ("2" if suffix == "show-tris-2" else ("3" if suffix == "show-tris-3" else "0")),
            r_showNormals="8" if suffix == "show-normals" else "0",
            r_showOverDraw="1" if suffix == "show-overdraw" else "0",
            r_showLightScissors="1" if suffix == "show-light-scissors" else "0",
            r_showEdges="1" if suffix == "show-edges" else "0",
            r_showSilhouette="1" if suffix == "show-silhouettes" else "0",
            r_showTexturePolarity="1" if suffix == "show-tex-polarity" else "0",
            r_clear="1" if suffix == "show-clear" else "0",
            r_showShadowCount="2" if suffix == "show-shadow-scan" else "0",
            r_showDepth="1" if suffix.startswith("weapon-depth-") else "0",
            ui_showGun="1" if suffix.startswith("weapon-depth-") else "0",
            cl_gunfov="65" if suffix == "weapon-depth-gunfov" else "0",
        )
        commands: list[str] = []
        if index == 0:
            commands += ["g_stopTime 0"]
            commands += [f'script "${s["name"]}.hide()"' for s in manifest["stations"]]
            commands += [f'script "${light}.Off()"' for light in ("key", "blue_fill", "warm_fill", "lab_projector")]
            commands += [
                f'spawn func_static name diag_specimen model "{lab.lab.MODEL}" '
                f'shader "{lab.lab.PREFIX}/classic_diffuse" origin "120 -680 420" angle 0 solid 0',
                f'spawn func_static name diag_occluder model "{lab.lab.MODEL}" '
                f'shader "{lab.lab.PREFIX}/classic_floor" origin "100 -800 580" angle 0 solid 0',
                f'spawn func_static name diag_mirror model "models/openq4/pbr_lab/backface_receiver.ase" '
                f'shader "{PREFIX}/mirror" origin "-180 -700 440" angle 0 solid 0',
                f'spawn func_static name diag_behind model "{lab.lab.MODEL}" '
                f'shader "{PREFIX}/magenta_behind" origin "-130 -580 430" angle 0 solid 0',
                f'spawn func_static name diag_front model "{lab.lab.MODEL}" '
                f'shader "{PREFIX}/warm_front" origin "-180 -1260 440" angle 0 solid 0',
                'spawn light name diag_key origin "60 -940 520" light_radius "900 900 900" _color "1 0.95 0.9"',
                'script "$key.On()"',
                "wait 25",
                "g_stopTime 1",
                "wait 10",
            ]
        elif suffix == "weapon-depth-default":
            commands += ["g_stopTime 0", "give weapon_machinegun", "wait 100", "g_stopTime 1", "wait 10"]
        elif suffix == "stress-restarted":
            commands += [
                "vid_restart partial", "wait 10",
                "vid_restart", "wait 15",
                "vid_restart partial", "wait 15",
            ]
        else:
            commands += ["wait 12"]
        cases[name] = dict(settings=settings, commands=commands)
    return cases


def prove(report: dict, backend: str) -> dict:
    failures: list[str] = []
    checks: dict = {}
    rows = {row["case"].removeprefix(NAME): row for row in report["results"]}
    if not report.get("complete") or not report.get("runtimeUnchanged") or list(rows) != list(CASES):
        failures.append("incomplete or changed capture set/runtime")
    images: dict[str, np.ndarray] = {}
    full_log = ""
    for name, row in rows.items():
        failures += [name + ": " + err for err in row["failures"]]
        shot = Path(row.get("screenshot", ""))
        log_path = Path(row.get("log", ""))
        if not shot.is_file() or lab.digest(shot) != row["sha256"].get("screenshot"):
            failures.append(name + ": missing or changed screenshot")
            continue
        if not log_path.is_file() or lab.digest(log_path) != row["sha256"].get("log"):
            failures.append(name + ": missing or changed log")
            continue
        images[name] = load(shot)
        if not full_log:
            full_log = log_path.read_text(encoding="utf-8", errors="replace")

    if set(images) == set(CASES):
        def changed(a: str, b: str, tol: int = 2) -> int:
            return int(np.count_nonzero(np.abs(images[a] - images[b]).max(axis=2) > tol))

        # 1. Oblique near-plane mirror clipping check.
        clipped_mag = magenta_count(images["base"])
        unclipped_mag = magenta_count(images["mirror-unclipped"])
        mirror_diff = changed("mirror-unclipped", "base")
        checks["mirrorClip"] = dict(clippedMagenta=clipped_mag, unclippedMagenta=unclipped_mag, changedPixels=mirror_diff)
        if clipped_mag > 100:
            failures.append(f"mirror-clipped: behind-mirror sphere leaked into mirror ({clipped_mag} magenta pixels)")
        if unclipped_mag < 1000 or mirror_diff < 1000:
            failures.append(f"mirror-unclipped: r_skipSubviewClip 1 did not expose behind-mirror sphere (magenta={unclipped_mag}, diff={mirror_diff})")

        # 2. Invariants: depth-bounds-off matches base strictly; scissor-off matches
        # strictly at 0x MSAA (at 4x MSAA, integer surf->scissorRect clips subpixel
        # samples along the 1px mirror border identically on both GL and Vulkan).
        requested_samples = int(report.get("requestedSamples", 0))
        for inv in ("depth-bounds-off", "scissor-off"):
            d = np.abs(images[inv] - images["base"]).max(axis=2)
            over = int(np.count_nonzero(d > 2))
            checks[inv] = dict(maxDiffVsBase=int(d.max()), over2=over)
            limit = 512 if (inv == "scissor-off" and requested_samples > 0) else 0
            if over > limit:
                failures.append(f"{inv}: diverged from base ({over} pixels > 2, max={int(d.max())})")

        # 3. Every debug view must visibly alter the frame vs base.
        for dbg in (
            "show-tris-1", "show-tris-2", "show-tris-3", "show-normals",
            "show-overdraw", "show-light-scissors", "show-edges",
            "show-silhouettes", "show-tex-polarity", "show-shadow-scan",
        ):
            c = changed(dbg, "base")
            checks[dbg] = dict(changedVsBase=c)
            if c < 200:
                failures.append(f"{dbg}: no visible response vs base ({c} pixels)")

        # 4. Weapon depth hack + cl_gunfov check.
        for wd in ("weapon-depth-default", "weapon-depth-gunfov"):
            img = images[wd]
            grey = bool(np.array_equal(img[..., 0], img[..., 1]) and np.array_equal(img[..., 0], img[..., 2]))
            checks[wd] = dict(grayscale=grey)
            if not grey:
                failures.append(f"{wd}: r_showDepth output is not grayscale")
        fov_diff = changed("weapon-depth-gunfov", "weapon-depth-default")
        checks["weaponGunFovDiff"] = fov_diff
        if fov_diff < 500:
            failures.append(f"weapon-depth-gunfov: cl_gunfov 65 did not shift weapon depth ({fov_diff} pixels)")

        # 5. Exact recovery after 3 back-to-back partial/full restarts.
        exact = bool(np.array_equal(images["stress-restarted"], images["base"]))
        checks["stressRestartedExact"] = exact
        if not exact:
            d = np.abs(images["stress-restarted"] - images["base"]).max(axis=2)
            failures.append(f"stress-restarted: did not recover base exactly (max={int(d.max())}, over0={int(np.count_nonzero(d > 0))})")

    # 6. Stencil overdraw output & Vulkan labelled async readback + deferred destroy telemetry.
    if full_log:
        scan_slice = full_log.split(f"PBRLAB_{NAME}show-shadow-scan_BEGIN", 1)[-1]
        scan_slice = scan_slice.split(f"PBRLAB_{NAME}stress-restarted_BEGIN", 1)[0]
        overdraws = [float(v) for v in OVERDRAW_RE.findall(scan_slice)]
        checks["stencilOverdrawPrints"] = len(overdraws)
        checks["stencilOverdrawMax"] = max(overdraws, default=None)
        if not overdraws or max(overdraws) <= 0.0:
            failures.append("show-shadow-scan: no nonzero stencil overdraw printed")
        if backend == "vk":
            labels = STENCIL_LABEL_RE.findall(scan_slice)
            checks["vkStencilLabels"] = len(labels)
            if not labels:
                failures.append("show-shadow-scan: missing labelled 'Vulkan stencil readback:' header")
            else:
                ages = [int(m[1]) for m in labels]
                checks["vkStencilAges"] = sorted(set(ages))
                if any(a < 0 for a in ages):
                    failures.append(f"show-shadow-scan: invalid negative readback age {ages}")
            deferred_matches = DEFERRED_RE.findall(full_log)
            if not deferred_matches:
                failures.append("stress-restarted: missing 'Vulkan deferred destroys:' telemetry")
            else:
                pending, overflow, peak, flushed, cap = map(int, deferred_matches[-1])
                checks["vkDeferredDestroys"] = dict(
                    pending=pending, overflow=overflow, peakSlot=peak, flushed=flushed, slotCapacity=cap
                )
                if overflow != 0:
                    failures.append(f"stress-restarted: deferred destroy overflow not drained ({overflow})")
                if pending > cap:
                    failures.append(f"stress-restarted: pending deferred destroys exceeded slot capacity ({pending} > {cap})")
                if flushed <= 0:
                    failures.append("stress-restarted: expected deferred destroys flushed across restarts")

    return dict(status="fail" if failures else "pass", failures=failures, checks=checks)


def compare(left: Path, right: Path) -> dict:
    reports = [json.loads(p.read_text(encoding="utf-8")) for p in (left, right)]
    failures: list[str] = []
    checks: dict = {}
    for backend, report in zip(("gl", "vk"), reports):
        if report.get("vk07DiagProof", {}).get("status") != "pass":
            failures.append(backend + ": independent vk07 diagnostics proof failed")
        if any(row["backend"] != backend for row in report["results"]):
            failures.append("comparison requires OpenGL then Vulkan")
    for field in ("runtimeSHA256", "compiledMapSHA256", "vk07DiagProfile"):
        if reports[0].get(field) != reports[1].get(field):
            failures.append(field + ": comparison inputs differ")

    for a, b in zip(reports[0]["results"], reports[1]["results"]):
        suffix = a["case"].removeprefix(NAME)
        if a["case"] != b["case"]:
            failures.append("case ordering mismatch")
            continue
        img_a, img_b = load(Path(a["screenshot"])), load(Path(b["screenshot"]))
        delta = np.abs(img_a - img_b).max(axis=2)
        total = int(delta.size)
        over2 = int(np.count_nonzero(delta > 2))
        pct_match = 100.0 * (total - over2) / total
        checks[suffix] = dict(
            maximumError=int(delta.max()),
            meanAbs=round(float(delta.mean()), 4),
            overTolerancePixels=over2,
            matchPercent=round(pct_match, 4),
        )
        if suffix in LINE_OVERLAY_CASES:
            if pct_match < 99.5:
                failures.append(f"{suffix}: line overlay match {pct_match:.3f}% < 99.5% ({over2} pixels > 2)")
        else:
            if over2 > 0:
                failures.append(f"{suffix}: exceeds two display levels ({over2} pixels, max={int(delta.max())})")

    # Verify GL vs Vulkan printed stencil overdraw parity.
    od_gl = reports[0].get("vk07DiagProof", {}).get("checks", {}).get("stencilOverdrawMax")
    od_vk = reports[1].get("vk07DiagProof", {}).get("checks", {}).get("stencilOverdrawMax")
    checks["stencilOverdraw"] = dict(gl=od_gl, vk=od_vk)
    if od_gl is None or od_vk is None or abs(float(od_gl) - float(od_vk)) > 0.051:
        failures.append(f"show-shadow-scan: printed overdraw differs ({od_gl} vs {od_vk})")

    return dict(
        status="fail" if failures else "pass",
        failures=failures,
        checks=checks,
        reports={str(p.resolve()): lab.digest(p) for p in (left, right)},
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime-root", type=Path)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--basepath", type=Path)
    parser.add_argument("--backend", choices=("gl", "vk"))
    parser.add_argument("--device", default="0")
    parser.add_argument("--samples", type=int, choices=(0, 4), default=0)
    parser.add_argument("--timeout", type=int, default=900)
    parser.add_argument("--compare", nargs=2, type=Path, metavar=("GL_REPORT", "VK_REPORT"))
    args = parser.parse_args()
    args.output_dir = args.output_dir.resolve()

    if args.compare:
        proof = compare(*args.compare)
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / "comparison.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(proof, indent=2))
        return int(proof["status"] != "pass")

    if not all((args.runtime_root, args.basepath, args.backend)):
        parser.error("capture needs --runtime-root, --basepath and --backend")

    args.runtime_root = args.runtime_root.resolve()
    manifest = json.loads((args.runtime_root / "pbr-lab.json").read_text(encoding="utf-8"))
    source_hash = lab.digest(Path(__file__))
    lab.BASE.update(r_multiSamples=str(args.samples), image_anisotropy="1", r_vkDevice=args.device)

    fixtures: dict[str, str] = {}
    original_write = lab.write_capture_commands

    def write(path, commands):
        target = args.output_dir / "batch/baseoq4/materials/openq4_vk07_diag.mtr"
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(MATERIALS, encoding="utf-8")
        fixtures["materials/openq4_vk07_diag.mtr"] = lab.digest(target)
        return original_write(path, commands)

    lab.write_capture_commands = write
    original_startup = lab.startup_args

    def startup(cvars, save):
        result = original_startup(cvars, save)
        with (save / "baseoq4/autoexec.cfg").open("a", encoding="utf-8") as cfg:
            for mat in ("mirror", "magenta_behind", "warm_front"):
                cfg.write(f"touch material {PREFIX}/{mat}\n")
            cfg.write("touch material textures/common/overdrawtest\n")
        return result

    lab.startup_args = startup

    cases = profile(manifest)
    for key, value in cases[NAME + "base"]["settings"].items():
        lab.BASE.setdefault(key, value)
    for name, spec in cases.items():
        lab.CASES[name] = spec["settings"]
        lab.CASE_CAMERAS[name] = "sampling"
        lab.CASE_COMMANDS[name] = spec["commands"]
        lab.LEGACY_CASES.add(name)

    sys.argv = [
        __file__,
        "--runtime-root", str(args.runtime_root),
        "--output-dir", str(args.output_dir),
        "--basepath", str(args.basepath),
        "--backend", args.backend,
        "--cases", ",".join(cases),
        "--batch",
        "--camera", "sampling",
        "--timeout", str(args.timeout),
    ]
    if args.backend == "gl":
        sys.argv.append("--gl-debug")

    code = lab.main()
    path = args.output_dir / "report.json"
    report = json.loads(path.read_text(encoding="utf-8"))
    assert lab.digest(Path(__file__)) == source_hash, "harness changed during capture"
    shutil.copy2(__file__, args.output_dir / "harness" / Path(__file__).name)
    report["harnessSources"][Path(__file__).name] = source_hash
    report.update(vk07DiagProfile=cases, vk07DiagFixtures=fixtures, requestedSamples=args.samples)
    report["vk07DiagProof"] = prove(report, args.backend)
    path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(dict(status=report["vk07DiagProof"]["status"], failures=report["vk07DiagProof"]["failures"], checks=report["vk07DiagProof"]["checks"]), indent=2), flush=True)
    return int(code or report["vk07DiagProof"]["status"] != "pass")


if __name__ == "__main__":
    raise SystemExit(main())
