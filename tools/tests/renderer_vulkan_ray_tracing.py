#!/usr/bin/env python3
"""Vulkan ray-tracing qualification, luminance fidelity, soak and benchmark harness (RT-01..RT-07).

Drives the staged .install/openQ4-client_x64 executable in hidden-window mode
with isolated savepaths under .tmp/ so Windows Firewall permissions remain
reusable and every capture is reproducible.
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
from PIL import Image

SCRIPT_PATH = Path(__file__).resolve()
ROOT = SCRIPT_PATH.parents[2]
DEFAULT_RUNTIME = ROOT / ".install" / ("openQ4-client_x64.exe" if os.name == "nt" else "openQ4-client_x64")
DEFAULT_BASEPATH = Path(r"E:\SteamLibrary\steamapps\common\Quake 4")

REFERENCE_SCENES = [
    {"id": "q4dm1", "map": "mp/q4dm1", "mp": True},
    {"id": "airdefense1", "map": "game/airdefense1", "mp": False},
    {"id": "mcc_landing", "map": "game/mcc_landing", "mp": False},
    {"id": "storage2", "map": "game/storage2", "mp": False},
    {"id": "hub1", "map": "game/hub1", "mp": False},
]

FULL_REFERENCE_SCENES = REFERENCE_SCENES + [
    {"id": "airdefense2", "map": "game/airdefense2", "mp": False},
    {"id": "q4dm2", "map": "mp/q4dm2", "mp": True},
    {"id": "tram1", "map": "game/tram1", "mp": False},
]

SOAK_RING = [
    "game/storage1",
    "game/airdefense1",
    "game/medlabs",
    "game/mcc_landing",
    "game/tram1",
]

WIDTH = 1280
HEIGHT = 720
FRAME_TOLERANCE_EV = 0.333333
CELL_TOLERANCE_EV = 1.0


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def srgb_to_linear(arr: np.ndarray) -> np.ndarray:
    x = np.clip(arr.astype(np.float64) / 255.0, 0.0, 1.0)
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def image_luminance_stats(path: Path) -> dict[str, Any]:
    with Image.open(path) as img:
        rgb = np.asarray(img.convert("RGB"))
    h, w, _ = rgb.shape
    lin = srgb_to_linear(rgb)
    luma = np.maximum(0.2126 * lin[:, :, 0] + 0.7152 * lin[:, :, 1] + 0.0722 * lin[:, :, 2], 1e-4)
    log2_luma = np.log2(luma)
    frame_mean = float(log2_luma.mean())
    std_srgb = float(rgb.astype(np.float64).std())
    grid: list[list[float]] = []
    for r in range(8):
        y0 = (r * h) // 8
        y1 = ((r + 1) * h) // 8
        row_vals: list[float] = []
        for c in range(8):
            x0 = (c * w) // 8
            x1 = ((c + 1) * w) // 8
            row_vals.append(float(log2_luma[y0:y1, x0:x1].mean()))
        grid.append(row_vals)
    return {
        "width": w,
        "height": h,
        "sha256": sha256_file(path),
        "frameMeanLog2": frame_mean,
        "stdSrgb": std_srgb,
        "grid8x8": grid,
    }


def compare_luminance(classic: dict[str, Any], candidate: dict[str, Any]) -> dict[str, Any]:
    frame_delta = candidate["frameMeanLog2"] - classic["frameMeanLog2"]
    max_cell_abs = 0.0
    cells_over_1ev: list[dict[str, Any]] = []
    for r in range(8):
        for c in range(8):
            d = candidate["grid8x8"][r][c] - classic["grid8x8"][r][c]
            ad = abs(d)
            if ad > max_cell_abs:
                max_cell_abs = ad
            if ad > CELL_TOLERANCE_EV:
                cells_over_1ev.append({"row": r, "col": c, "deltaEV": round(d, 4)})
    return {
        "frameDeltaEV": round(frame_delta, 4),
        "frameWithinThirdStop": abs(frame_delta) <= FRAME_TOLERANCE_EV,
        "maxCellAbsDeltaEV": round(max_cell_abs, 4),
        "cellsOverOneStop": len(cells_over_1ev),
        "cellExceptions": cells_over_1ev,
        "byteIdentical": classic["sha256"] == candidate["sha256"],
    }


def compare_images_psnr(ref_path: Path, test_path: Path) -> dict[str, float]:
    with Image.open(ref_path) as a, Image.open(test_path) as b:
        ra = np.asarray(a.convert("RGB"), dtype=np.float64)
        rb = np.asarray(b.convert("RGB"), dtype=np.float64)
    diff = ra - rb
    mse = float(np.mean(diff * diff))
    rmse = math.sqrt(mse)
    psnr = 99.0 if mse < 1e-12 else float(20.0 * math.log10(255.0 / rmse))
    return {"rmse": round(rmse, 3), "psnrDb": round(psnr, 2)}


def common_cvars(cfg_name: str, validation: bool, extra: dict[str, str] | None = None) -> dict[str, str]:
    cvars = {
        "r_renderApi": "vulkan",
        "r_vkValidation": "1" if validation else "0",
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
        "com_maxFps": "120",
        "com_skipLoadingContinue": "1",
        "g_autoSkipCinematics": "1",
        "g_autoExecAfterMapLoad": cfg_name,
        "g_autoExecAfterMapLoadDelayMs": "800",
        "net_serverDedicated": "0",
        "ui_autoJoin": "1",
        "net_ip": "127.0.0.1",
        "net_enableIPv6": "0",
        "net_LANServer": "1",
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
    map_name: str,
    mp: bool,
    cfg_lines: list[str],
    extra_cvars: dict[str, str] | None = None,
    validation: bool = True,
    timeout: int = 120,
    extra_cfgs: dict[str, list[str]] | None = None,
) -> dict[str, Any]:
    if run_dir.exists():
        shutil.rmtree(run_dir)
    savepath = run_dir / "savepath"
    gamepath = savepath / "baseoq4"
    (gamepath / "screenshots").mkdir(parents=True, exist_ok=True)
    (gamepath / "logs").mkdir(parents=True, exist_ok=True)
    cfg_name = "rt_test.cfg"
    (gamepath / cfg_name).write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")
    if extra_cfgs:
        for name, lines in extra_cfgs.items():
            (gamepath / name).write_text("\n".join(lines) + "\n", encoding="utf-8")

    cvars = common_cvars(cfg_name, validation, extra_cvars)
    cmd = [
        str(runtime),
        "+set", "fs_basepath", str(basepath),
        "+set", "fs_cdpath", str(runtime.parent),
        "+set", "fs_savepath", str(savepath),
        "+set", "fs_game", "baseoq4",
        "+set", "si_pure", "0",
    ]
    if mp:
        cmd += ["+set", "si_gameType", "DM", "+set", "si_minPlayers", "2", "+set", "bot_enable", "1"]
    for k, v in cvars.items():
        cmd += ["+set", k, v]
    cmd += ["+spawnServer" if mp else "+devmap", map_name]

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
    fatal_errors = [
        line.strip()
        for line in log_text.splitlines()
        if "********************" in line or "Sys_Error" in line or "FatalError" in line
    ]
    return {
        "returncode": proc.returncode,
        "elapsedSec": round(elapsed, 2),
        "logPath": str(log_path),
        "screenshotsDir": str(gamepath / "screenshots"),
        "vkValidationErrors": vk_errors,
        "fatalErrors": fatal_errors,
        "logText": log_text,
    }


def cmd_baseline(args: argparse.Namespace) -> int:
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    scenes = FULL_REFERENCE_SCENES if args.full else REFERENCE_SCENES
    results: dict[str, Any] = {}
    failures: list[str] = []

    for scene in scenes:
        sid = scene["id"]
        print(f"[baseline] capturing {sid} ({scene['map']})...")
        shot_name = f"{sid}_classic.tga"
        cfg = [
            "com_fixedTic 1",
            "g_stopTime 1",
            "wait 20",
            "gfxInfo",
            f'screenshot "screenshots/{shot_name}"',
            "wait 5",
            "quit",
        ]
        run_dir = out_dir / "runs" / sid
        res = run_client(
            Path(args.runtime),
            Path(args.basepath),
            run_dir,
            scene["map"],
            scene["mp"],
            cfg,
            extra_cvars={"r_useShadowMap": "1", "r_ssao": "0"},
            validation=not args.no_validation,
        )
        shot_src = Path(res["screenshotsDir"]) / shot_name
        if res["returncode"] != 0 or not shot_src.exists() or res["vkValidationErrors"] or res["fatalErrors"]:
            failures.append(f"{sid}: rc={res['returncode']} shot={shot_src.exists()} vkErr={len(res['vkValidationErrors'])}")
            continue
        shot_dst = out_dir / shot_name
        shutil.copy2(shot_src, shot_dst)
        png_dst = out_dir / f"{sid}_classic.png"
        with Image.open(shot_dst) as im:
            im.save(png_dst)
        stats = image_luminance_stats(shot_dst)
        stats["map"] = scene["map"]
        stats["tga"] = str(shot_dst)
        stats["png"] = str(png_dst)
        results[sid] = stats
        print(f"  ok: sha256={stats['sha256'][:12]} meanLog2={stats['frameMeanLog2']:.3f} std={stats['stdSrgb']:.1f}")

    manifest = {
        "schemaVersion": 1,
        "runtime": str(args.runtime),
        "width": WIDTH,
        "height": HEIGHT,
        "scenes": results,
        "failures": failures,
    }
    (out_dir / "baseline_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    if failures:
        print("BASELINE FAILURES:", failures, file=sys.stderr)
        return 1
    print(f"Baseline complete: {len(results)} scenes saved to {out_dir}")
    return 0


def cmd_qualify(args: argparse.Namespace) -> int:
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    baseline_manifest = None
    if args.baseline_dir:
        bm_path = Path(args.baseline_dir) / "baseline_manifest.json"
        if bm_path.exists():
            baseline_manifest = json.loads(bm_path.read_text(encoding="utf-8"))

    scenes = FULL_REFERENCE_SCENES if args.full else REFERENCE_SCENES
    report: dict[str, Any] = {"scenes": {}, "checks": {}, "failures": []}

    modes = [int(m) for m in args.modes.split(",")]
    for scene in scenes:
        sid = scene["id"]
        report["scenes"][sid] = {}
        classic_stats = baseline_manifest["scenes"].get(sid) if baseline_manifest else None
        for mode in modes:
            print(f"[qualify] {sid} mode={mode}...")
            shot_name = f"{sid}_rt{mode}.tga"
            wait_frames = 35 if mode == 2 else 20
            cfg = [
                "com_fixedTic 1",
                "g_stopTime 1",
                f"wait {wait_frames}",
                "rendererVulkanRTInfo",
                "rendererVulkanMemoryInfo",
                f'screenshot "screenshots/{shot_name}"',
                "wait 5",
                "quit",
            ]
            extra = {
                "r_useShadowMap": "1",
                "r_ssao": "0",
                "r_rayTracing": str(mode),
                "r_rtDeterministic": "1",
            }
            if mode == 2 and args.reference_frames > 0:
                extra["r_rtReferenceAccumulate"] = "1"
                cfg[2] = f"wait {args.reference_frames}"
            run_dir = out_dir / "runs" / f"{sid}_rt{mode}"
            res = run_client(
                Path(args.runtime),
                Path(args.basepath),
                run_dir,
                scene["map"],
                scene["mp"],
                cfg,
                extra_cvars=extra,
                validation=not args.no_validation,
                timeout=180,
            )
            shot_src = Path(res["screenshotsDir"]) / shot_name
            entry: dict[str, Any] = {
                "returncode": res["returncode"],
                "elapsedSec": res["elapsedSec"],
                "vkValidationErrors": res["vkValidationErrors"],
                "fatalErrors": res["fatalErrors"],
                "logPath": res["logPath"],
            }
            for line in res["logText"].splitlines():
                if "Vulkan RT:" in line:
                    entry.setdefault("rtLogLines", []).append(line.strip())
            if res["returncode"] != 0 or not shot_src.exists() or res["vkValidationErrors"] or res["fatalErrors"]:
                report["failures"].append(
                    f"{sid} mode={mode}: rc={res['returncode']} shot={shot_src.exists()} vkErr={len(res['vkValidationErrors'])}"
                )
            else:
                shot_dst = out_dir / shot_name
                shutil.copy2(shot_src, shot_dst)
                png_dst = out_dir / f"{sid}_rt{mode}.png"
                with Image.open(shot_dst) as im:
                    im.save(png_dst)
                stats = image_luminance_stats(shot_dst)
                entry["stats"] = stats
                entry["png"] = str(png_dst)
                if mode == 0 and classic_stats is None:
                    classic_stats = stats
                if classic_stats is not None:
                    cmp = compare_luminance(classic_stats, stats)
                    entry["comparisonVsClassic"] = cmp
                    if mode == 0 and not cmp["byteIdentical"]:
                        report["failures"].append(f"{sid} mode=0: NOT byte-identical to pre-RT baseline!")
                    print(
                        f"  mode={mode}: meanLog2={stats['frameMeanLog2']:.3f} "
                        f"deltaEV={cmp['frameDeltaEV']:+.3f} maxCellEV={cmp['maxCellAbsDeltaEV']:.3f} "
                        f"cells>1EV={cmp['cellsOverOneStop']} byteSame={cmp['byteIdentical']}"
                    )
            report["scenes"][sid][f"mode{mode}"] = entry

    # Fallback drills: forced fallback, Intel Iris Xe non-RT GPU, and OpenGL backend
    if args.check_fallback:
        for label, extra, expected_tokens in [
            ("forced_fallback_mode1", {"r_rayTracing": "1", "r_rtForceFallback": "1"}, ["available=0", "active=0", "status=fallback_active"]),
            ("forced_fallback_mode2", {"r_rayTracing": "2", "r_rtForceFallback": "1"}, ["available=0", "active=0", "status=fallback_active"]),
            ("intel_non_rt_gpu", {"r_rayTracing": "1", "r_vkDevice": "2"}, ["available=0", "active=0", "status=no_rt_extensions"]),
            ("opengl_backend", {"r_renderApi": "gl", "r_rayTracing": "1"}, ['"r_rayTracingAvailable" is:"0"', '"r_rayTracingStatus" is:"requires_vulkan"']),
        ]:
            print(f"[qualify] fallback drill: {label}...")
            cfg = [
                "com_fixedTic 1",
                "g_stopTime 1",
                "wait 15",
                "r_rayTracingAvailable",
                "r_rayTracingStatus",
            ]
            if extra.get("r_renderApi", "vulkan") == "vulkan":
                cfg.append("rendererVulkanRTInfo")
            cfg += [
                f'screenshot "screenshots/{label}.tga"',
                "wait 5",
                "quit",
            ]
            res = run_client(
                Path(args.runtime),
                Path(args.basepath),
                out_dir / "runs" / label,
                "game/storage1",
                False,
                cfg,
                extra_cvars=extra,
                validation=(not args.no_validation) and extra.get("r_renderApi", "vulkan") == "vulkan",
            )
            shot = Path(res["screenshotsDir"]) / f"{label}.tga"
            missing_tokens = [tok for tok in expected_tokens if tok not in res["logText"]]
            ok = (
                res["returncode"] == 0
                and shot.exists()
                and not res["vkValidationErrors"]
                and not res["fatalErrors"]
                and not missing_tokens
            )
            report["checks"][label] = {
                "ok": ok,
                "returncode": res["returncode"],
                "vkValidationErrors": res["vkValidationErrors"],
                "missingTokens": missing_tokens,
                "rtLines": [
                    l.strip()
                    for l in res["logText"].splitlines()
                    if "Vulkan RT:" in l or "ray tracing" in l.lower() or "r_rayTracing" in l or "selected device:" in l.lower()
                ][:14],
            }
            if not ok:
                report["failures"].append(f"fallback {label} failed (missing={missing_tokens})")

    # 5-cycle soak across maps + vid_restart + reloadImages
    if args.soak:
        for mode in (1, 2):
            print(f"[qualify] 5-cycle soak mode={mode}...")
            cfgs: dict[str, list[str]] = {}
            steps = SOAK_RING
            for idx, m in enumerate(steps):
                nxt = f"soak_{idx + 1}.cfg"
                lines = [
                    "wait 20",
                    f'echo "RT_SOAK_STEP_{idx}_{m}"',
                    "rendererVulkanRTInfo",
                    "rendererVulkanMemoryInfo",
                ]
                if idx == 1:
                    lines += ["reloadImages", "wait 15"]
                if idx == 2:
                    lines += ["vid_restart partial", "wait 25"]
                if idx + 1 < len(steps):
                    lines += [f"g_autoExecAfterMapLoad {nxt}", f"devmap {steps[idx + 1]}"]
                else:
                    lines += ["echo RT_SOAK_COMPLETE", "quit"]
                cfgs[f"soak_{idx}.cfg"] = lines
            res = run_client(
                Path(args.runtime),
                Path(args.basepath),
                out_dir / "runs" / f"soak_mode{mode}",
                steps[0],
                False,
                cfgs["soak_0.cfg"],
                extra_cvars={"r_rayTracing": str(mode), "r_rtDeterministic": "1"},
                validation=not args.no_validation,
                timeout=240,
                extra_cfgs={k: v for k, v in cfgs.items() if k != "soak_0.cfg"},
            )
            completed = "RT_SOAK_COMPLETE" in res["logText"]
            ok = completed and res["returncode"] == 0 and not res["vkValidationErrors"] and not res["fatalErrors"]
            report["checks"][f"soak_mode{mode}"] = {
                "ok": ok,
                "completed": completed,
                "elapsedSec": res["elapsedSec"],
                "vkValidationErrors": res["vkValidationErrors"],
                "fatalErrors": res["fatalErrors"],
                "logPath": res["logPath"],
            }
            if not ok:
                report["failures"].append(f"soak mode={mode} failed (completed={completed}, vkErr={len(res['vkValidationErrors'])})")

    # Performance benchmark (validation off)
    if args.benchmark:
        bench_results: dict[str, Any] = {}
        for scene in scenes[:4]:
            sid = scene["id"]
            bench_results[sid] = {}
            for mode in (0, 1, 2):
                print(f"[benchmark] {sid} mode={mode}...")
                cfg = [
                    "wait 40",
                    "benchmark",
                    "rendererVulkanRTInfo",
                    "wait 5",
                    "quit",
                ]
                res = run_client(
                    Path(args.runtime),
                    Path(args.basepath),
                    out_dir / "runs" / f"bench_{sid}_rt{mode}",
                    scene["map"],
                    scene["mp"],
                    cfg,
                    extra_cvars={"r_rayTracing": str(mode), "r_useShadowMap": "1", "com_maxFps": "0"},
                    validation=False,
                    timeout=180,
                )
                fps_lines = [l.strip() for l in res["logText"].splitlines() if "fps" in l.lower() or "msec" in l.lower() or "Vulkan RT:" in l]
                bench_results[sid][f"mode{mode}"] = {
                    "returncode": res["returncode"],
                    "lines": fps_lines[-20:],
                }
        report["benchmark"] = bench_results

    (out_dir / "rt_qualification_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if report["failures"]:
        print("QUALIFICATION FAILURES:", report["failures"], file=sys.stderr)
        return 1
    print(f"Qualification complete: {out_dir / 'rt_qualification_report.json'}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    p_base = sub.add_parser("baseline")
    p_base.add_argument("--runtime", default=str(DEFAULT_RUNTIME))
    p_base.add_argument("--basepath", default=str(DEFAULT_BASEPATH))
    p_base.add_argument("--output-dir", default=str(ROOT / ".tmp" / "rt-baseline"))
    p_base.add_argument("--full", action="store_true")
    p_base.add_argument("--no-validation", action="store_true")

    p_qual = sub.add_parser("qualify")
    p_qual.add_argument("--runtime", default=str(DEFAULT_RUNTIME))
    p_qual.add_argument("--basepath", default=str(DEFAULT_BASEPATH))
    p_qual.add_argument("--baseline-dir", default=str(ROOT / ".tmp" / "rt-baseline"))
    p_qual.add_argument("--output-dir", default=str(ROOT / ".tmp" / "rt-qualify"))
    p_qual.add_argument("--modes", default="0,1,2")
    p_qual.add_argument("--full", action="store_true")
    p_qual.add_argument("--no-validation", action="store_true")
    p_qual.add_argument("--check-fallback", action="store_true")
    p_qual.add_argument("--soak", action="store_true")
    p_qual.add_argument("--benchmark", action="store_true")
    p_qual.add_argument("--reference-frames", type=int, default=0)

    args = parser.parse_args()
    if args.command == "baseline":
        return cmd_baseline(args)
    return cmd_qualify(args)


if __name__ == "__main__":
    raise SystemExit(main())
