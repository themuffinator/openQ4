#!/usr/bin/env python3
"""Runtime qualification, visual showcase, and performance benchmark harness for REN-14
(shape-preserving Phong mesh refinement for animated MD5 characters).

Drives the staged .install/openQ4-client_x64 executable in hidden-window mode
with isolated savepaths under .tmp/ so Windows Firewall permissions remain
reusable and every test/capture is reproducible across OpenGL and Vulkan.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image, ImageDraw, ImageFont

SCRIPT_PATH = Path(__file__).resolve()
ROOT = SCRIPT_PATH.parents[2]
DEFAULT_RUNTIME = ROOT / ".install" / ("openQ4-client_x64.exe" if os.name == "nt" else "openQ4-client_x64")
DEFAULT_BASEPATH = Path(r"E:\SteamLibrary\steamapps\common\Quake 4")

WIDTH = 1280
HEIGHT = 720


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def image_diff_stats(path_a: Path, path_b: Path) -> dict[str, Any]:
    with Image.open(path_a) as ia, Image.open(path_b) as ib:
        a = np.asarray(ia.convert("RGB"), dtype=np.int16)
        b = np.asarray(ib.convert("RGB"), dtype=np.int16)
    diff = np.abs(a - b)
    max_diff = int(diff.max())
    mean_diff = float(diff.mean())
    changed_px = int(np.count_nonzero(diff.max(axis=2) > 0))
    total_px = int(a.shape[0] * a.shape[1])
    return {
        "byteIdentical": sha256_file(path_a) == sha256_file(path_b),
        "pixelIdentical": max_diff == 0,
        "maxAbsDiff": max_diff,
        "meanAbsDiff": round(mean_diff, 4),
        "changedPixels": changed_px,
        "changedPct": round(100.0 * changed_px / max(1, total_px), 3),
    }


def common_cvars(backend: str, cfg_name: str, extra: dict[str, str] | None = None) -> dict[str, str]:
    cvars = {
        "r_renderApi": backend,
        "r_vkValidation": "1" if backend == "vulkan" else "0",
        "r_hiddenWindow": "1",
        "r_fullscreen": "0",
        "r_borderless": "0",
        "r_borderlessDefaultMigrated": "1",
        "in_mouse": "0",
        "in_joystick": "0",
        "s_noSound": "1",
        "r_mode": "-1",
        "r_windowWidth": str(WIDTH),
        "r_windowHeight": str(HEIGHT),
        "r_customWidth": str(WIDTH),
        "r_customHeight": str(HEIGHT),
        "r_swapInterval": "0",
        "r_hdrToneMap": "0",
        "r_brightness": "1",
        "r_gamma": "1",
        "r_multiSamples": "0",
        "r_postAAMode": "0",
        "com_maxFps": "0",
        "com_skipLoadingContinue": "1",
        "g_autoSkipCinematics": "1",
        "g_autoExecAfterMapLoad": cfg_name,
        "g_autoExecAfterMapLoadDelayMs": "500",
        "net_serverDedicated": "0",
        "logFile": "2",
        "logFileName": "logs/openq4.log",
    }
    if extra:
        cvars.update(extra)
    return cvars


def run_client(
    runtime: Path,
    basepath: Path,
    run_dir: Path,
    backend: str,
    map_name: str | None,
    cfg_lines: list[str],
    extra_cvars: dict[str, str] | None = None,
    timeout: int = 180,
) -> dict[str, Any]:
    if run_dir.exists():
        shutil.rmtree(run_dir)
    savepath = run_dir / "savepath"
    gamepath = savepath / "baseoq4"
    (gamepath / "screenshots").mkdir(parents=True, exist_ok=True)
    (gamepath / "logs").mkdir(parents=True, exist_ok=True)

    cfg_name = "ren14_run.cfg"
    (gamepath / cfg_name).write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    cvars = common_cvars(backend, cfg_name, extra_cvars)
    if map_name is None:
        cvars.pop("g_autoExecAfterMapLoad", None)
        cvars.pop("g_autoExecAfterMapLoadDelayMs", None)

    cmd = [
        str(runtime),
        "+set", "fs_basepath", str(basepath),
        "+set", "fs_cdpath", str(runtime.parent),
        "+set", "fs_savepath", str(savepath),
        "+set", "fs_game", "baseoq4",
        "+set", "si_pure", "0",
    ]
    for k, v in cvars.items():
        cmd += ["+set", k, v]
    if map_name is not None:
        cmd += ["+devmap", map_name]
    else:
        cmd += ["+exec", cfg_name]

    t0 = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=str(runtime.parent),
        capture_output=True,
        text=True,
        timeout=timeout,
    )
    elapsed = time.monotonic() - t0
    log_path = gamepath / "logs" / "openq4.log"
    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""

    vk_errors = [
        line.strip()
        for line in log_text.splitlines()
        if ("VALIDATION" in line.upper() and "ERROR" in line.upper())
        or "VUID-" in line
        or "vkCreateDevice failed" in line
        or "VK_ERROR_DEVICE_LOST" in line
    ]
    bounds_warnings = [
        line.strip()
        for line in log_text.splitlines()
        if "r_checkBounds" in line or "bad bounds" in line.lower() or "out of bounds" in line.lower()
    ]
    ring_overflows = [
        line.strip()
        for line in log_text.splitlines()
        if "ring overflow" in line.lower() or "stencil shadow volume submission incomplete" in line.lower()
    ]
    fatal_errors = [
        line.strip()
        for line in log_text.splitlines()
        if "********************" in line or "Sys_Error" in line or "FatalError" in line
    ]
    return {
        "returncode": proc.returncode,
        "elapsedSec": round(elapsed, 2),
        "logPath": str(log_path),
        "screenshotsDir": gamepath / "screenshots",
        "vkValidationErrors": vk_errors,
        "boundsWarnings": bounds_warnings,
        "ringOverflows": ring_overflows,
        "fatalErrors": fatal_errors,
        "logText": log_text,
    }


def parse_refinement_status(log_text: str) -> list[dict[str, Any]]:
    pattern = re.compile(
        r"MD5 character mesh refinement: level=(\d+) \((\w+)\) scope=(\w+) "
        r"creaseAngle=([\d.]+) strength=([\d.]+) loadedMd5=(\d+) "
        r"refinedModels=(\d+) refinedMeshes=(\d+) patches=(\d+) "
        r"verts=(\d+)->(\d+) tris=(\d+)->(\d+) maxDisp=([\d.]+)"
    )
    out = []
    for m in pattern.finditer(log_text):
        out.append({
            "level": int(m.group(1)),
            "label": m.group(2),
            "scope": m.group(3),
            "creaseAngle": float(m.group(4)),
            "strength": float(m.group(5)),
            "loadedMd5": int(m.group(6)),
            "refinedModels": int(m.group(7)),
            "refinedMeshes": int(m.group(8)),
            "patches": int(m.group(9)),
            "baseVerts": int(m.group(10)),
            "refinedVerts": int(m.group(11)),
            "baseTris": int(m.group(12)),
            "refinedTris": int(m.group(13)),
            "maxDisp": float(m.group(14)),
        })
    return out


def parse_gpu_skinning_stats(log_text: str) -> list[dict[str, Any]]:
    main_re = re.compile(
        r"GPU skinning: enabled=(\d+) generation=(\d+) packed=(\d+) exact=(\d+) "
        r"attempts=(\d+) admitted=(\d+) prepared=(\d+) cpuSkinVerts=(\d+) cpuSkinUs=(\d+) "
        r"positionOnlyVerts=(\d+) positionOnlyUs=(\d+) preparedVertices=(\d+)"
    )
    fb_re = re.compile(
        r"GPU skinning fallbacks: disabled=(\d+) backendUnavailable=(\d+) "
        r"missingBindPose=(\d+) missingSkinVertices=(\d+) vertexCount=(\d+) "
        r"residualWeights=(\d+) jointCount=(\d+) jointIndex=(\d+) malformedWeights=(\d+) "
        r"skinScale=(\d+) unsupportedMaterial=(\d+) unsupportedPass=(\d+) "
        r"stencilVolume=(\d+) decalOverlay=(\d+) paletteAllocation=(\d+) stalePalette=(\d+)"
    )
    mains = list(main_re.finditer(log_text))
    fbs = list(fb_re.finditer(log_text))
    out = []
    for idx, m in enumerate(mains):
        rec: dict[str, Any] = {
            "enabled": int(m.group(1)),
            "packed": int(m.group(3)),
            "exact": int(m.group(4)),
            "attempts": int(m.group(5)),
            "admitted": int(m.group(6)),
            "prepared": int(m.group(7)),
            "cpuSkinVerts": int(m.group(8)),
            "cpuSkinUs": int(m.group(9)),
            "positionOnlyVerts": int(m.group(10)),
            "positionOnlyUs": int(m.group(11)),
            "preparedVertices": int(m.group(12)),
        }
        if idx < len(fbs):
            fb = fbs[idx]
            rec["fallbacks"] = {
                "disabled": int(fb.group(1)),
                "backendUnavailable": int(fb.group(2)),
                "residualWeights": int(fb.group(6)),
                "malformedWeights": int(fb.group(9)),
                "stencilVolume": int(fb.group(13)),
                "decalOverlay": int(fb.group(14)),
            }
        out.append(rec)
    return out


def parse_benchmark_markers(log_text: str) -> list[dict[str, Any]]:
    # Matches RendererBenchmarks_PrintLatestCapture / RendererBenchmarks_PrintTimingMarker output.
    res = []
    for line in log_text.splitlines():
        if "Benchmark[" in line or "TimingMarker" in line or "cpuMs=" in line or "gpuMs=" in line:
            res.append(line.strip())
    return res


def run_rollback_and_invariance(runtime: Path, basepath: Path, out_dir: Path, backend: str) -> dict[str, Any]:
    """Verifies byte-identical L0 output, live 0->1->2->0 rollback, bounds/trace invariance, and decals/overlays."""
    print(f"[rollback+invariance:{backend}] running...")
    bdir = out_dir / "rollback" / backend
    bdir.mkdir(parents=True, exist_ok=True)

    # Common deterministic scene in mp/q4dm1:
    # Spawn Marine (with shoulder patches), Grunt, Gladiator, Gunner, and Fatigues Marine (NO SURF_COLLISION!)
    # frozen immediately on frame 1 so animation pose is 100% deterministic across launches.
    spawn_setup = [
        "god",
        "notarget",
        "ui_showGun 0",
        "g_showHud 0",
        "r_checkBounds 1",
        "noclip",
        'spawn char_marine name ren_marine def_head char_marinehead_kane origin "-4480 5280 0" angle 90',
        'spawn monster_grunt name ren_grunt origin "-4410 5280 0" angle 90',
        'spawn monster_gladiator name ren_glad origin "-4335 5280 0" angle 90',
        'spawn monster_gunner name ren_gunner origin "-4260 5280 0" angle 90',
        'spawn char_marine_fatigues name ren_fatigues def_head char_marinehead_kane origin "-4550 5280 0" angle 90',
        'spawn light name ren_key origin "-4390 5400 120" light_radius "520 520 360" _color "1 0.97 0.92" noshadows 0',
        "setviewpos -4445 5385 56 4 270 0",
        "wait 4",
        "g_stopTime 1",
        "wait 4",
    ]

    # Trace + bounds probe script against BOTH a SURF_COLLISION monster (ren_grunt)
    # and a non-SURF_COLLISION character (ren_fatigues) using sys.tracePoint with
    # MASK_SHOT_RENDERMODEL = CONTENTS_SOLID(1) | CONTENTS_RENDERMODEL(2048) = 2049.
    def trace_script(tag: str) -> list[str]:
        return [
            f"echo REN14_PROBE {tag} grunt_mins",
            'script "sys.println( $ren_grunt.getMins() );"',
            f"echo REN14_PROBE {tag} grunt_maxs",
            'script "sys.println( $ren_grunt.getMaxs() );"',
            f"echo REN14_PROBE {tag} fatigues_mins",
            'script "sys.println( $ren_fatigues.getMins() );"',
            f"echo REN14_PROBE {tag} fatigues_maxs",
            'script "sys.println( $ren_fatigues.getMaxs() );"',
            f"echo REN14_PROBE {tag} grunt_chest",
            'script "sys.tracePoint( \'-4410 5360 44\', \'-4410 5220 44\', 2049, $player1 ); sys.println( sys.getTraceEndPos() );"',
            f"echo REN14_PROBE {tag} grunt_head",
            'script "sys.tracePoint( \'-4410 5360 62\', \'-4410 5220 62\', 2049, $player1 ); sys.println( sys.getTraceEndPos() );"',
            f"echo REN14_PROBE {tag} fatigues_chest",
            'script "sys.tracePoint( \'-4550 5360 44\', \'-4550 5220 44\', 2049, $player1 ); sys.println( sys.getTraceEndPos() );"',
            f"echo REN14_PROBE {tag} fatigues_head",
            'script "sys.tracePoint( \'-4550 5360 64\', \'-4550 5220 64\', 2049, $player1 ); sys.println( sys.getTraceEndPos() );"',
        ]

    # Launch 0 (seed): create one frozen savegame ren14_ref so Launch 1 (cold L0) and
    # Launch 2 (live 0->1->2->0) both start from the exact same game tick, joint poses,
    # and light state with +set g_stopTime 1 on the command line (zero tick drift).
    cfg_seed = spawn_setup + [
        "saveGame ren14_ref",
        "wait 4",
        "quit",
    ]
    res_seed = run_client(
        runtime, basepath, bdir / "seed", backend, "mp/q4dm1", cfg_seed,
        extra_cvars={"r_md5Subdivision": "0", "r_useShadowMap": "0", "g_autoExecAfterMapLoadDelayMs": "200"},
    )
    save_src = bdir / "seed" / "savepath" / "baseoq4" / "savegames"

    def run_from_save(subdir: str, cfg_lines: list[str]) -> dict[str, Any]:
        run_d = bdir / subdir
        if run_d.exists():
            shutil.rmtree(run_d)
        savepath = run_d / "savepath"
        gamepath = savepath / "baseoq4"
        (gamepath / "screenshots").mkdir(parents=True, exist_ok=True)
        (gamepath / "logs").mkdir(parents=True, exist_ok=True)
        if save_src.exists():
            shutil.copytree(save_src, gamepath / "savegames")
        (gamepath / "ren14_run.cfg").write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")
        cvars = common_cvars(
            backend, "ren14_run.cfg",
            {"r_md5Subdivision": "0", "r_useShadowMap": "0", "g_stopTime": "1", "g_autoExecAfterMapLoadDelayMs": "200"},
        )
        cmd = [
            str(runtime),
            "+set", "fs_basepath", str(basepath),
            "+set", "fs_cdpath", str(runtime.parent),
            "+set", "fs_savepath", str(savepath),
            "+set", "fs_game", "baseoq4",
            "+set", "si_pure", "0",
        ]
        for k, v in cvars.items():
            cmd += ["+set", k, v]
        cmd += ["+loadGame", "ren14_ref"]
        proc = subprocess.run(cmd, cwd=str(runtime.parent), capture_output=True, text=True, timeout=180)
        log_path = gamepath / "logs" / "openq4.log"
        log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
        return {
            "returncode": proc.returncode,
            "screenshotsDir": gamepath / "screenshots",
            "vkValidationErrors": [
                l.strip() for l in log_text.splitlines()
                if ("VALIDATION" in l.upper() and "ERROR" in l.upper()) or "VUID-" in l or "VK_ERROR_DEVICE_LOST" in l
            ],
            "boundsWarnings": [
                l.strip() for l in log_text.splitlines()
                if "r_checkBounds" in l or "bad bounds" in l.lower() or "out of bounds" in l.lower()
            ],
            "ringOverflows": [
                l.strip() for l in log_text.splitlines()
                if "ring overflow" in l.lower() or "stencil shadow volume submission incomplete" in l.lower()
            ],
            "fatalErrors": [
                l.strip() for l in log_text.splitlines()
                if "********************" in l or "Sys_Error" in l or "FatalError" in l
            ],
            "logText": log_text,
        }

    cfg_off = [
        "g_stopTime 1",
        "g_showHud 0",
        "ui_showGun 0",
        "r_checkBounds 1",
        "wait 6",
        "rendererMd5RefinementStatus",
        *trace_script("off_cold"),
        "screenshot screenshots/off_cold.png",
        "quit",
    ]
    res_off = run_from_save("cold_off", cfg_off)

    cfg_toggle = [
        "g_stopTime 1",
        "g_showHud 0",
        "ui_showGun 0",
        "r_checkBounds 1",
        "wait 6",
        "rendererMd5RefinementStatus",
        *trace_script("L0_before"),
        "screenshot screenshots/toggle_l0_before.png",
        "set r_md5Subdivision 1",
        "wait 10",
        "rendererMd5RefinementStatus verbose",
        *trace_script("L1"),
        "screenshot screenshots/toggle_l1.png",
        "set r_md5Subdivision 2",
        "wait 10",
        "rendererMd5RefinementStatus verbose",
        *trace_script("L2"),
        "screenshot screenshots/toggle_l2.png",
        "set r_md5Subdivision 0",
        "wait 10",
        "rendererMd5RefinementStatus",
        *trace_script("L0_after"),
        "screenshot screenshots/toggle_l0_after.png",
        "quit",
    ]
    res_toggle = run_from_save("live_toggle", cfg_toggle)
    _ = res_seed

    shots_off = res_off["screenshotsDir"]
    shots_tog = res_toggle["screenshotsDir"]
    p_cold = shots_off / "off_cold.png"
    p_l0a = shots_tog / "toggle_l0_before.png"
    p_l1 = shots_tog / "toggle_l1.png"
    p_l2 = shots_tog / "toggle_l2.png"
    p_l0b = shots_tog / "toggle_l0_after.png"

    cold_vs_before = image_diff_stats(p_cold, p_l0a)
    before_vs_after = image_diff_stats(p_l0a, p_l0b)
    l0_vs_l1 = image_diff_stats(p_l0a, p_l1)
    l0_vs_l2 = image_diff_stats(p_l0a, p_l2)

    # Parse REN14_PROBE markers and the printed value on the next line
    def extract_probes(log_text: str) -> dict[str, dict[str, str]]:
        probes: dict[str, dict[str, str]] = {}
        lines = log_text.splitlines()
        for i, line in enumerate(lines):
            m = re.search(r"REN14_PROBE\s+(\S+)\s+(\S+)", line)
            if m and i + 1 < len(lines):
                tag, key = m.group(1), m.group(2)
                val = lines[i + 1].strip()
                if val and not val.startswith("Error:"):
                    probes.setdefault(tag, {})[key] = val
        return probes

    probes = extract_probes(res_toggle["logText"])
    ref_probe = probes.get("L0_before", {})
    trace_invariance_ok = (len(ref_probe) == 8) and all(
        probes.get(t) == ref_probe for t in ("L1", "L2", "L0_after")
    )

    statuses = parse_refinement_status(res_toggle["logText"])
    failures: list[str] = []
    if res_off["returncode"] != 0 or res_toggle["returncode"] != 0:
        failures.append(f"non-zero exit: off={res_off['returncode']} toggle={res_toggle['returncode']}")
    if res_off["vkValidationErrors"] or res_toggle["vkValidationErrors"]:
        failures.append(f"Vulkan validation errors: {res_off['vkValidationErrors'] + res_toggle['vkValidationErrors']}")
    if res_off["fatalErrors"] or res_toggle["fatalErrors"]:
        failures.append(f"fatal errors: {res_off['fatalErrors'] + res_toggle['fatalErrors']}")
    if res_off["boundsWarnings"] or res_toggle["boundsWarnings"]:
        failures.append(f"bounds warnings: {res_off['boundsWarnings'] + res_toggle['boundsWarnings']}")
    if not cold_vs_before["byteIdentical"]:
        failures.append(f"cold L0 vs live L0_before not byte-identical: {cold_vs_before}")
    if not before_vs_after["byteIdentical"]:
        failures.append(f"L0_before vs L0_after (after 0->1->2->0) not byte-identical: {before_vs_after}")
    if l0_vs_l1["changedPixels"] == 0 or l0_vs_l2["changedPixels"] == 0:
        failures.append(f"refined levels produced zero visible delta: L1={l0_vs_l1}, L2={l0_vs_l2}")
    if not trace_invariance_ok:
        failures.append(f"bounds/trace invariance mismatch across levels: {probes}")

    return {
        "backend": backend,
        "status": "pass" if not failures else "fail",
        "failures": failures,
        "coldVsBefore": cold_vs_before,
        "beforeVsAfterRollback": before_vs_after,
        "l0VsL1": l0_vs_l1,
        "l0VsL2": l0_vs_l2,
        "traceInvarianceOk": trace_invariance_ok,
        "probes": probes,
        "refinementStatuses": statuses,
        "ringOverflows": res_toggle["ringOverflows"],
    }


def run_showcase(runtime: Path, basepath: Path, out_dir: Path, backend: str) -> dict[str, Any]:
    """Captures clean, isolated close-ups of Marine, Grunt, Gladiator, Gunner, and Sentry at L0/L1/L2,
    wireframe overlays, stencil & shadow-map comparisons, and live wound overlay / damage invariance."""
    print(f"[showcase:{backend}] capturing close-up character suite...")
    sdir = out_dir / "showcase" / backend
    sdir.mkdir(parents=True, exist_ok=True)

    # Each character is spawned solo at (-4440, 5260, 0) facing north (+Y, yaw 90)
    # with a bright key light at (-4405, 5355, 108) casting crisp shadow onto the wall behind them,
    # plus a subtle cool rim/fill light at (-4490, 5330, 82).
    subjects = [
        {
            "id": "marine",
            "classname": "char_marine",
            "cam": "-4440 5304 59 5 270 0",  # tight head + shoulders + Rhino decal patch
            "cam_shadow": "-4405 5358 46 8 242 0",  # 3/4 view showing body + cast wall shadow
            "angle": 90,
        },
        {
            "id": "grunt",
            "classname": "monster_grunt",
            "cam": "-4440 5320 52 8 270 0",  # tight skull dome + shoulder + organic arms
            "cam_shadow": "-4400 5368 48 8 240 0",
            "angle": 90,
        },
        {
            "id": "gladiator",
            "classname": "monster_gladiator",
            "cam": "-4440 5332 66 8 270 0",  # tight head + collar + railgun + mechanical armor
            "cam_shadow": "-4392 5392 54 8 238 0",
            "angle": 90,
        },
        {
            "id": "gunner",
            "classname": "monster_gunner",
            "cam": "-4440 5320 56 7 270 0",  # heavily mechanical Strogg armor + head + limbs
            "cam_shadow": "-4398 5376 50 8 240 0",
            "angle": 90,
        },
        {
            "id": "sentry",
            "classname": "monster_sentry",
            "cam": "-4440 5322 60 5 270 0",  # hovering mechanical drone + curved dome/glass
            "cam_shadow": None,
            "angle": 90,
        },
    ]

    cfg = [
        "god",
        "notarget",
        "ui_showGun 0",
        "g_showHud 0",
        "r_checkBounds 1",
        "noclip",
        'spawn light name ren_key origin "-4395 5365 112" light_radius "380 380 300" _color "0.58 0.56 0.54" noshadows 0',
        'spawn light name ren_fill origin "-4505 5340 85" light_radius "260 260 220" _color "0.24 0.30 0.38" noshadows 1',
    ]

    for subj in subjects:
        sid = subj["id"]
        extra_spawn = " def_head char_marinehead_kane" if sid == "marine" else ""
        cfg += [
            "g_stopTime 0",
            "set r_useShadowMap 0",
            "set r_md5Subdivision 0",
            "set r_showTris 0",
            f'spawn {subj["classname"]} name cur_subj{extra_spawn} origin "-4440 5260 0" angle {subj["angle"]}',
            f'setviewpos {subj["cam"]}',
            "wait 4",
            "g_stopTime 1",
            "wait 4",
            f"screenshot screenshots/{sid}_l0.png",
            "set r_showTris 2",
            "wait 3",
            f"screenshot screenshots/{sid}_l0_wire.png",
            "set r_showTris 0",
            "set r_md5Subdivision 1",
            "wait 8",
            f"screenshot screenshots/{sid}_l1.png",
            "set r_md5Subdivision 2",
            "wait 8",
            f"screenshot screenshots/{sid}_l2.png",
            "set r_showTris 2",
            "wait 3",
            f"screenshot screenshots/{sid}_l2_wire.png",
            "set r_showTris 0",
        ]
        # Shadow-map & stencil-shadow 3/4 view for marine, grunt, gladiator, gunner
        if subj["cam_shadow"]:
            cfg += [
                "g_stopTime 0",
                f'setviewpos {subj["cam_shadow"]}',
                "wait 3",
                "g_stopTime 1",
                "wait 3",
                "set r_useShadowMap 0",
                "set r_md5Subdivision 0",
                "wait 6",
                f"screenshot screenshots/{sid}_stencil_l0.png",
                "set r_md5Subdivision 2",
                "wait 6",
                f"screenshot screenshots/{sid}_stencil_l2.png",
                "set r_useShadowMap 1",
                "set r_shadowMapSize 1024",
                "set r_md5Subdivision 0",
                "wait 6",
                f"screenshot screenshots/{sid}_smap_l0.png",
                "set r_md5Subdivision 2",
                "wait 6",
                f"screenshot screenshots/{sid}_smap_l2.png",
            ]
        cfg += [
            "g_stopTime 0",
            'script "$cur_subj.remove();"',
            "wait 4",
        ]

    # Wound overlay + projectile hit-detection verification on a refined Strogg Grunt:
    # Launch real stock blaster projectiles from the player's eye into dmg_grunt at L0 and L2
    # using openq4_launchTestProjectile, verifying identical hit-detection damage and
    # capturing the resulting idRenderModelOverlay wound/scorch marks conforming to L2.
    for lvl in (0, 2):
        cfg += [
            "g_stopTime 0",
            "set r_useShadowMap 1",
            f"set r_md5Subdivision {lvl}",
            "set g_debugDamage 1",
            "set r_skipOverlays 0",
            "set r_skipDecals 0",
            'spawn monster_grunt name dmg_grunt origin "-4440 5260 0" angle 90',
            "setviewpos -4440 5328 52 6 270 0",
            "wait 6",
            f"echo REN14_DMG L{lvl} hp_before",
            'script "sys.println( $dmg_grunt.getHealth() );"',
            f"openq4_launchTestProjectile projectile_blaster_charged proj_a_{lvl} dmg_grunt",
            "wait 4",
            f"openq4_launchTestProjectile projectile_blaster_charged proj_b_{lvl} dmg_grunt",
            "wait 12",
            f"echo REN14_DMG L{lvl} hp_after",
            'script "sys.println( $dmg_grunt.getHealth() );"',
            "g_stopTime 1",
            "wait 4",
            f"screenshot screenshots/grunt_overlay_l{lvl}.png",
            "g_stopTime 0",
            'script "$dmg_grunt.remove();"',
            "wait 6",
        ]

    cfg += [
        "rendererMd5RefinementStatus verbose",
        "gfxInfo",
        "quit",
    ]

    res = run_client(
        runtime, basepath, sdir / "run", backend, "mp/q4dm1", cfg,
        extra_cvars={"r_md5Subdivision": "0", "r_useShadowMap": "0"},
        timeout=240,
    )

    shots = res["screenshotsDir"]
    deltas: dict[str, Any] = {}
    for subj in subjects:
        sid = subj["id"]
        p0 = shots / f"{sid}_l0.png"
        p1 = shots / f"{sid}_l1.png"
        p2 = shots / f"{sid}_l2.png"
        if p0.exists() and p1.exists() and p2.exists():
            deltas[sid] = {
                "l0_vs_l1": image_diff_stats(p0, p1),
                "l0_vs_l2": image_diff_stats(p0, p2),
            }
            if subj["cam_shadow"]:
                ps0 = shots / f"{sid}_stencil_l0.png"
                ps2 = shots / f"{sid}_stencil_l2.png"
                pm0 = shots / f"{sid}_smap_l0.png"
                pm2 = shots / f"{sid}_smap_l2.png"
                if ps0.exists() and ps2.exists():
                    deltas[sid]["stencil_l0_vs_l2"] = image_diff_stats(ps0, ps2)
                if pm0.exists() and pm2.exists():
                    deltas[sid]["smap_l0_vs_l2"] = image_diff_stats(pm0, pm2)

    dmg_vals: dict[str, str] = {}
    log_lines = res["logText"].splitlines()
    for i, l in enumerate(log_lines):
        m = re.search(r"REN14_DMG\s+(L\d+)\s+(hp_\w+)", l)
        if m and i + 1 < len(log_lines):
            val = log_lines[i + 1].strip()
            if val and not val.startswith("Error:"):
                dmg_vals[f"{m.group(1)}_{m.group(2)}"] = val

    dmg_match = (
        dmg_vals.get("L0_hp_before") is not None
        and dmg_vals.get("L0_hp_before") == dmg_vals.get("L2_hp_before")
        and dmg_vals.get("L0_hp_after") == dmg_vals.get("L2_hp_after")
        and dmg_vals.get("L0_hp_after") != dmg_vals.get("L0_hp_before")
    )

    # Copy all screenshots to sdir/captures for easy review & composite generation.
    cap_dir = sdir / "captures"
    if cap_dir.exists():
        shutil.rmtree(cap_dir)
    shutil.copytree(shots, cap_dir)

    failures: list[str] = []
    if res["returncode"] != 0:
        failures.append(f"non-zero exit: {res['returncode']}")
    if res["vkValidationErrors"]:
        failures.append(f"Vulkan validation errors: {res['vkValidationErrors']}")
    if res["fatalErrors"]:
        failures.append(f"fatal errors: {res['fatalErrors']}")
    if res["boundsWarnings"]:
        failures.append(f"bounds warnings: {res['boundsWarnings']}")
    for sid, d in deltas.items():
        if d["l0_vs_l2"]["changedPixels"] == 0:
            failures.append(f"{sid}: zero pixel delta at L2")
    if not dmg_match:
        failures.append(f"weapon damage invariance check failed: {dmg_vals}")

    return {
        "backend": backend,
        "status": "pass" if not failures else "fail",
        "failures": failures,
        "capturesDir": str(cap_dir),
        "deltas": deltas,
        "damageCheck": {"matched": dmg_match, "values": dmg_vals},
        "gpuSkinning": parse_gpu_skinning_stats(res["logText"]),
        "refinementStatuses": parse_refinement_status(res["logText"]),
    }


def run_benchmark(runtime: Path, basepath: Path, out_dir: Path, backend: str) -> dict[str, Any]:
    """Benchmarks skinning and shadow cost per level (0, 1, 2) with r_gpuSkinning 0/1
    and r_useShadowMap 0/1 (stencil vs shadow maps) on an actively animating 6-character squad."""
    print(f"[benchmark:{backend}] running 12-case matrix (level 0/1/2 x gpuSkin 0/1 x shadow 0/1)...")
    bdir = out_dir / "benchmark" / backend
    bdir.mkdir(parents=True, exist_ok=True)

    rows: list[dict[str, Any]] = []
    failures: list[str] = []

    for shadow_map in (0, 1):
        for gpu_skin in (0, 1):
            for level in (0, 1, 2):
                case_id = f"smap{shadow_map}_gskin{gpu_skin}_l{level}"
                cfg = [
                    "god",
                    "notarget",
                    "ui_showGun 0",
                    "g_showHud 0",
                    "noclip",
                    # 6 live animating stock characters in view of 2 shadow-casting lights
                    'spawn char_marine name b_m1 origin "-4520 5260 0" angle 90',
                    'spawn char_marine_medic name b_m2 origin "-4470 5260 0" angle 90',
                    'spawn monster_grunt name b_g1 origin "-4420 5260 0" angle 90',
                    'spawn monster_grunt name b_g2 origin "-4370 5260 0" angle 90',
                    'spawn monster_gladiator name b_gl origin "-4310 5260 0" angle 90',
                    'spawn monster_gunner name b_gn origin "-4250 5260 0" angle 90',
                    'spawn light name b_key1 origin "-4420 5410 120" light_radius "600 600 380" _color "1 0.96 0.90" noshadows 0',
                    'spawn light name b_key2 origin "-4320 5380 110" light_radius "500 500 340" _color "0.75 0.85 1.0" noshadows 0',
                    "setviewpos -4390 5460 72 8 270 0",
                    # Warm up caches / rings for 60 frames
                    "wait 60",
                    "echo === BENCH_START ===",
                    "gfxInfo",
                    "wait 180",
                    "echo === BENCH_END ===",
                    "rendererMd5RefinementStatus",
                    "gfxInfo",
                    "rendererBenchmarkCapture",
                    "quit",
                ]
                extra = {
                    "r_md5Subdivision": str(level),
                    "r_gpuSkinning": str(gpu_skin),
                    "r_useShadowMap": str(shadow_map),
                    "r_shadowMapSize": "1024",
                    "r_vkValidation": "0",
                    "r_rendererGpuTimers": "1",
                    "r_rendererMetrics": "1",
                    "com_maxFps": "0",
                }
                res = run_client(
                    runtime, basepath, bdir / case_id, backend, "mp/q4dm1", cfg,
                    extra_cvars=extra, timeout=180,
                )
                log = res["logText"]
                gstats = parse_gpu_skinning_stats(log)
                rstats = parse_refinement_status(log)

                cpu_skin_us_delta = 0
                cpu_skin_verts_delta = 0
                prepared_verts_delta = 0
                residual_fb = 0
                if len(gstats) >= 2:
                    cpu_skin_us_delta = gstats[-1]["cpuSkinUs"] - gstats[0]["cpuSkinUs"]
                    cpu_skin_verts_delta = gstats[-1]["cpuSkinVerts"] - gstats[0]["cpuSkinVerts"]
                    prepared_verts_delta = gstats[-1]["preparedVertices"] - gstats[0]["preparedVertices"]
                    residual_fb = gstats[-1].get("fallbacks", {}).get("residualWeights", 0)

                # Extract exact OPENQ4_FRAME_TIMING_V1 percentiles from rendererBenchmarkCapture
                cpu_ms = None
                cpu_p95_ms = None
                gpu_ms = None
                gpu_p95_ms = None
                m_v1 = re.search(
                    r"OPENQ4_FRAME_TIMING_V1\s+.*?"
                    r"cpuP50Us=(\d+)\s+cpuP95Us=(\d+)\s+cpuP99Us=\d+\s+"
                    r"gpuAvailable=(\d+)\s+gpuSamples=(\d+)\s+gpuP50Us=(-?\d+)\s+gpuP95Us=(-?\d+)",
                    log,
                )
                if m_v1:
                    cpu_ms = round(int(m_v1.group(1)) / 1000.0, 3)
                    cpu_p95_ms = round(int(m_v1.group(2)) / 1000.0, 3)
                    if int(m_v1.group(3)) == 1 and int(m_v1.group(5)) >= 0:
                        gpu_ms = round(int(m_v1.group(5)) / 1000.0, 3)
                        gpu_p95_ms = round(int(m_v1.group(6)) / 1000.0, 3)

                row = {
                    "case": case_id,
                    "backend": backend,
                    "shadowMap": shadow_map,
                    "gpuSkinning": gpu_skin,
                    "level": level,
                    "elapsedSec": res["elapsedSec"],
                    "cpuSkinUsPerFrame": round(cpu_skin_us_delta / 180.0, 1),
                    "cpuSkinVertsPerFrame": round(cpu_skin_verts_delta / 180.0, 1),
                    "gpuPreparedVertsPerFrame": round(prepared_verts_delta / 180.0, 1),
                    "residualWeightFallbacks": residual_fb,
                    "cpuP50Ms": cpu_ms,
                    "cpuP95Ms": cpu_p95_ms,
                    "gpuP50Ms": gpu_ms,
                    "gpuP95Ms": gpu_p95_ms,
                    "refinedTris": rstats[-1]["refinedTris"] if rstats else 0,
                    "baseTris": rstats[-1]["baseTris"] if rstats else 0,
                    "vkErrors": len(res["vkValidationErrors"]),
                    "ringOverflows": len(res["ringOverflows"]),
                }
                rows.append(row)
                print(
                    f"  {case_id:18s}: cpuSkin={row['cpuSkinUsPerFrame']:7.1f} us/f  "
                    f"gpuSkinVerts={row['gpuPreparedVertsPerFrame']:9.0f}/f  "
                    f"cpuP50={str(row['cpuP50Ms']):>7s}ms  gpuP50={str(row['gpuP50Ms']):>7s}ms  "
                    f"resFB={residual_fb}  vkErr={row['vkErrors']}"
                )
                if res["returncode"] != 0 or res["vkValidationErrors"] or res["fatalErrors"]:
                    failures.append(f"{case_id}: exit={res['returncode']} vkErr={len(res['vkValidationErrors'])}")
                if gpu_skin == 1 and residual_fb > 0:
                    failures.append(f"{case_id}: unexpected residualWeights GPU skinning fallbacks ({residual_fb})")

    return {
        "backend": backend,
        "status": "pass" if not failures else "fail",
        "failures": failures,
        "rows": rows,
    }


def run_ui_capture(runtime: Path, basepath: Path, out_dir: Path, backend: str) -> dict[str, Any]:
    """Captures Settings -> Display -> Experimental showing Character Mesh Detail and verifies live UI control."""
    print(f"[ui:{backend}] capturing Settings -> Display -> Experimental...")
    udir = out_dir / "ui" / backend
    udir.mkdir(parents=True, exist_ok=True)

    cfg = [
        "openq4_assertMenuActivation 10000",
        "waitMsec 1200",
        "GuiEvent fromMp_toSystem",
        "waitMsec 1800",
        "openq4_retainedGui event tab_experimental",
        "waitMsec 600",
        "r_md5Subdivision",
        "openq4_retainedGui focus settings_md5_subdivision",
        "waitMsec 1000",
        "screenshot screenshots/ui_experimental_off.png",
        # Open choice popup, move down to Medium (1), accept
        "openq4_retainedGui menu accept 1",
        "openq4_retainedGui menu accept 0",
        "waitMsec 350",
        "openq4_retainedGui menu down 1",
        "openq4_retainedGui menu down 0",
        "waitMsec 350",
        "openq4_retainedGui menu accept 1",
        "openq4_retainedGui menu accept 0",
        "waitMsec 500",
        "r_md5Subdivision",
        "openq4_retainedGui focus settings_md5_subdivision",
        "waitMsec 900",
        "screenshot screenshots/ui_experimental_medium.png",
        # Open choice popup, move down to High (2), accept
        "openq4_retainedGui menu accept 1",
        "openq4_retainedGui menu accept 0",
        "waitMsec 350",
        "openq4_retainedGui menu down 1",
        "openq4_retainedGui menu down 0",
        "waitMsec 350",
        "openq4_retainedGui menu accept 1",
        "openq4_retainedGui menu accept 0",
        "waitMsec 500",
        "r_md5Subdivision",
        "openq4_retainedGui focus settings_md5_subdivision",
        "waitMsec 900",
        "screenshot screenshots/ui_experimental_high.png",
        "rendererMd5RefinementStatus",
        "quit",
    ]
    res = run_client(
        runtime, basepath, udir / "run", backend, "game/mcc_landing", cfg,
        extra_cvars={"r_md5Subdivision": "0", "ui_retained": "1"},
        timeout=120,
    )
    vals = re.findall(r'"r_md5Subdivision"\s+is:"(\d+)"', res["logText"])
    cap_dir = udir / "captures"
    if cap_dir.exists():
        shutil.rmtree(cap_dir)
    shutil.copytree(res["screenshotsDir"], cap_dir)

    failures: list[str] = []
    if res["returncode"] != 0:
        failures.append(f"non-zero exit: {res['returncode']}")
    if res["vkValidationErrors"]:
        failures.append(f"Vulkan validation errors: {res['vkValidationErrors']}")
    if vals != ["0", "1", "2"]:
        failures.append(f"expected r_md5Subdivision progression ['0', '1', '2'], got {vals}")

    return {
        "backend": backend,
        "status": "pass" if not failures else "fail",
        "failures": failures,
        "cvarProgression": vals,
        "capturesDir": str(cap_dir),
    }


def build_comparison_sheet(cap_dir: Path, out_path: Path, title: str, pairs: list[tuple[str, str, str]]) -> None:
    """Builds a clean side-by-side comparison montage PNG with crisp labels."""
    tile_w, tile_h = 620, 420
    pad = 16
    header_h = 48
    label_h = 30
    cols = 3
    rows = len(pairs)
    W = pad + cols * (tile_w + pad)
    H = header_h + pad + rows * (tile_h + label_h + pad)

    canvas = Image.new("RGB", (W, H), (18, 20, 24))
    draw = ImageDraw.Draw(canvas)
    try:
        font_title = ImageFont.truetype("C:/Windows/Fonts/segoeui.ttf", 22)
        font_lbl = ImageFont.truetype("C:/Windows/Fonts/segoeuib.ttf", 15)
    except Exception:
        font_title = ImageFont.load_default()
        font_lbl = ImageFont.load_default()

    draw.text((pad, 12), title, fill=(235, 240, 248), font=font_title)

    for r, (name, l0_file, l2_file) in enumerate(pairs):
        y = header_h + pad + r * (tile_h + label_h + pad)
        wire_file = l2_file.replace("_l2.png", "_l2_wire.png")
        items = [
            (f"{name} — Off (r_md5Subdivision 0)", cap_dir / l0_file),
            (f"{name} — High (r_md5Subdivision 2)", cap_dir / l2_file),
            (f"{name} — High Wireframe (L2)", cap_dir / wire_file),
        ]
        for c, (lbl, path) in enumerate(items):
            x = pad + c * (tile_w + pad)
            if path.exists():
                with Image.open(path) as im:
                    # Center-crop around subject for tight inspection
                    iw, ih = im.size
                    cw, ch = int(iw * 0.72), int(ih * 0.88)
                    x0 = (iw - cw) // 2
                    y0 = (ih - ch) // 2
                    cropped = im.crop((x0, y0, x0 + cw, y0 + ch)).resize((tile_w, tile_h), Image.Resampling.LANCZOS)
                    canvas.paste(cropped, (x, y))
            draw.rectangle((x, y + tile_h, x + tile_w, y + tile_h + label_h), fill=(28, 32, 38))
            draw.text((x + 10, y + tile_h + 6), lbl, fill=(220, 228, 238), font=font_lbl)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path)


def main() -> int:
    parser = argparse.ArgumentParser(description="REN-14 MD5 character mesh refinement validation and benchmark harness.")
    parser.add_argument("--runtime", type=Path, default=DEFAULT_RUNTIME)
    parser.add_argument("--basepath", type=Path, default=DEFAULT_BASEPATH)
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp" / "ren14_validation")
    parser.add_argument("--backends", nargs="+", default=["gl", "vulkan"], choices=["gl", "vulkan"])
    parser.add_argument("--mode", default="all", choices=["all", "rollback", "showcase", "benchmark", "ui"])
    args = parser.parse_args()

    out_dir = args.output_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    report: dict[str, Any] = {"runtime": str(args.runtime), "backends": args.backends, "results": {}}
    overall_ok = True

    for backend in args.backends:
        b_rep: dict[str, Any] = {}
        if args.mode in ("all", "rollback"):
            r = run_rollback_and_invariance(args.runtime, args.basepath, out_dir, backend)
            b_rep["rollback"] = r
            if r["status"] != "pass":
                overall_ok = False
        if args.mode in ("all", "showcase"):
            r = run_showcase(args.runtime, args.basepath, out_dir, backend)
            b_rep["showcase"] = r
            if r["status"] != "pass":
                overall_ok = False
            else:
                cap_dir = Path(r["capturesDir"])
                build_comparison_sheet(
                    cap_dir,
                    out_dir / f"ren14_comparison_{backend}.png",
                    f"REN-14 Character Mesh Refinement — {backend.upper()} Close-Up Comparison",
                    [
                        ("Marine", "marine_l0.png", "marine_l2.png"),
                        ("Strogg Grunt", "grunt_l0.png", "grunt_l2.png"),
                        ("Gladiator", "gladiator_l0.png", "gladiator_l2.png"),
                        ("Gunner", "gunner_l0.png", "gunner_l2.png"),
                    ],
                )
        if args.mode in ("all", "ui"):
            r = run_ui_capture(args.runtime, args.basepath, out_dir, backend)
            b_rep["ui"] = r
            if r["status"] != "pass":
                overall_ok = False
        if args.mode in ("all", "benchmark"):
            r = run_benchmark(args.runtime, args.basepath, out_dir, backend)
            b_rep["benchmark"] = r
            if r["status"] != "pass":
                overall_ok = False
        report["results"][backend] = b_rep

    report["status"] = "pass" if overall_ok else "fail"
    report_path = out_dir / f"ren14_report_{args.mode}.json"
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"\nReport written to {report_path} (status={report['status']})")
    if not overall_ok:
        for b, br in report["results"].items():
            for sec, sr in br.items():
                if sr.get("status") != "pass":
                    print(f"FAIL [{b}/{sec}]: {sr.get('failures')}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
