#!/usr/bin/env python3
"""Multi-scene cinematic depth-of-field qualification harness (REN-13).

Validates engine-driven cinematic focus, the per-scene campaign direction table,
explicit sys.setDepthOfField script priority, byte-identical r_depthOfField 0
rollback, and OpenGL/Vulkan parity on stock campaign cinematics.
"""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_RUNTIME = ROOT / ".install"
DEFAULT_OUT = ROOT / ".tmp" / "renderer-cinematic-dof"


def load_rgb(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert("RGB"), dtype=np.int16)


def run_scene(
    runtime: Path,
    out_dir: Path,
    backend: str,
    scene: str,
    map_name: str,
    cfg_lines: list[str],
    timeout: int = 240,
) -> tuple[int, Path, Path]:
    savepath = out_dir / f"{scene}_{backend}"
    base_dir = savepath / "baseoq4"
    base_dir.mkdir(parents=True, exist_ok=True)
    # A capture that fails writes no file and the run still quits cleanly:
    # clear the last run's shots and log so they cannot stand in for this run's.
    shots = base_dir / "screenshots"
    log = base_dir / "logs" / "cindof.log"
    if shots.is_dir() and not shots.is_symlink():
        for stale in shots.glob("*.png"):
            if stale.is_file():
                stale.unlink()
    log.unlink(missing_ok=True)
    cfg_name = f"cindof_{scene}.cfg"
    (base_dir / cfg_name).write_text("\n".join(cfg_lines) + "\n", encoding="ascii")

    exe = runtime / "openQ4-client_x64.exe"
    cmd = [
        str(exe),
        "+set", "fs_savepath", str(savepath),
        "+set", "win_allowMultipleInstances", "1",
        "+set", "r_renderApi", backend,
        "+set", "r_hiddenWindow", "1",
        "+set", "r_fullscreen", "0",
        "+set", "r_mode", "-1",
        "+set", "r_customWidth", "1280",
        "+set", "r_customHeight", "720",
        "+set", "r_multiSamples", "0",
        "+set", "r_temporalAA", "0",
        "+set", "r_hdrToneMap", "0",
        "+set", "r_screenshotFormat", "1",
        "+set", "r_vkValidation", "1" if backend == "vk" else "0",
        "+set", "in_mouse", "0",
        "+set", "in_joystick", "0",
        # Scripts and speech wait for the lengths their sounds report, which
        # s_noSound 1 makes zero and which could move the cinematics off the
        # tics the scene configs wait for: the sound system stays on, mixing
        # into OpenAL Soft's null backend (see env).
        "+set", "s_noSound", "0",
        "+set", "s_volume_dB", "-60",
        "+set", "com_fixedTic", "1",
        "+set", "com_maxfps", "0",
        "+set", "com_hiddenWindowCap", "0",
        "+set", "com_skipLoadingContinue", "1",
        "+set", "g_autoSkipCinematics", "0",
        "+set", "com_performancePreset", "quality",
        "+set", "r_depthOfField", "1",
        "+set", "g_cinematicDof", "1",
        "+set", "g_cinematicDofTable", "1",
        "+set", "g_showHud", "0",
        "+set", "con_noPrint", "1",
        "+set", "ui_autoJoin", "0",
        "+set", "logfile", "2",
        "+set", "logFileName", "logs/cindof.log",
        "+set", "g_autoExecAfterMapLoadDelayMs", "0",
        "+set", "g_autoExecAfterMapLoad", cfg_name,
        "+map", map_name,
    ]
    # no audio device: OpenAL Soft mixes to its null backend and SDL audio is the dummy driver
    env = dict(os.environ, ALSOFT_DRIVERS="null", SDL_AUDIODRIVER="dummy")
    t0 = time.time()
    proc = subprocess.run(cmd, cwd=str(runtime), capture_output=True, text=True, timeout=timeout, env=env)
    elapsed = time.time() - t0
    print(f"[{scene}/{backend}] exit={proc.returncode} elapsed={elapsed:.1f}s")
    return proc.returncode, log, shots


def parse_status_lines(log_text: str) -> list[dict[str, str]]:
    out: list[dict[str, str]] = []
    for line in log_text.splitlines():
        idx = line.find("cinematicDof:")
        if idx < 0:
            continue
        kv: dict[str, str] = {}
        for tok in line[idx + len("cinematicDof:"):].split():
            if "=" in tok:
                k, v = tok.split("=", 1)
                kv[k] = v
        out.append(kv)
    return out


def vk_validation_errors(log_text: str) -> list[str]:
    return [
        l for l in log_text.splitlines()
        if "VUID-" in l or "Validation Error" in l or "Vulkan validation:" in l
    ]


def screenshot_failures(log_text: str) -> list[str]:
    # R_ScreenShot_f and TakeScreenshot report a frame they did not write
    markers = ("TakeScreenshot:", "screenshot: bad dimensions", "screenshot: the window changed")
    return [l for l in log_text.splitlines() if any(marker in l for marker in markers)]


def check_shot(shots: Path, tag: str, expect_effect: bool) -> dict[str, Any]:
    p_on = shots / f"{tag}_on.png"
    p_off = shots / f"{tag}_off.png"
    p_g0 = shots / f"{tag}_gdof0.png"
    if not (p_on.exists() and p_off.exists() and p_g0.exists()):
        raise RuntimeError(f"Missing screenshots for {tag} in {shots}")
    a_on = load_rgb(p_on)
    a_off = load_rgb(p_off)
    a_g0 = load_rgb(p_g0)
    d_eff = np.abs(a_on - a_off)
    d_rb = np.abs(a_off - a_g0)
    res = {
        "mean_delta": float(d_eff.mean()),
        "max_delta": int(d_eff.max()),
        "pct_gt4": float((d_eff.max(axis=2) > 4).mean() * 100.0),
        "rollback_max": int(d_rb.max()),
    }
    if res["rollback_max"] != 0:
        raise AssertionError(f"{tag}: rollback mismatch max={res['rollback_max']}")
    if expect_effect and res["max_delta"] < 12:
        raise AssertionError(f"{tag}: expected visible DoF effect, got max={res['max_delta']}")
    if not expect_effect and res["max_delta"] != 0:
        raise AssertionError(f"{tag}: expected DoF disabled (0 diff), got max={res['max_delta']}")
    return res


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runtime", type=Path, default=DEFAULT_RUNTIME)
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--backends", nargs="+", default=["vk", "gl"])
    args = ap.parse_args()
    args.runtime = args.runtime.resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)

    # Scene 1: game/dispersal opening Tactical Strogg cinematic (starts immediately on load)
    dispersal_cfg = [
        "wait 185",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/disp_rack_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/disp_rack_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/disp_rack_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 3",
        # Verify explicit sys.setDepthOfField script priority over cinematic DoF
        "script sys.setDepthOfField(42, 1.4, 0)",
        "wait 3", "cinematicDofStatus",
        "screenshot screenshots/disp_scripted.png", "wait 2",
        "script sys.clearDepthOfField(0)",
        "wait 3", "cinematicDofStatus",
        "g_stopTime 0", "wait 220",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/disp_mid_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/disp_mid_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/disp_mid_gdof0.png", "wait 2",
        "quit",
    ]

    # Scene 2: game/airdefense1 space/mutilated soldier, motherships, Rhino Squad dropship, and missile chase
    airdefense_cfg = [
        # tic 50 (frame ~20, cut 0): opening starfield -> deep focus on space (sharp space)
        "wait 50",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_space_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_space_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_space_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 2",
        # Advance to mutilated soldier (frame ~350, cut 0) -> soldier sharp, minor out-of-focus on space
        "g_stopTime 0", "wait 860",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_soldier_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_soldier_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_soldier_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 2",
        # Advance to motherships flyby (frame ~1340, cut 0) -> U.S.S. Patton in focus
        "g_stopTime 0", "wait 2560",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_mothership_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_mothership_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_mothership_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 2",
        # Advance to Strauss doorway shot (frame ~2653, cut 16)
        "g_stopTime 0", "wait 3410",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_strauss_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_strauss_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_strauss_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 2",
        # Advance to Voss close-up (frame ~2829, cut 19)
        "g_stopTime 0", "wait 450",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_voss_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_voss_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_voss_gdof0.png", "wait 2",
        "g_cinematicDof 1", "wait 2",
        # Advance to missile chase close-up (frame ~3315, cut 26) -> chased dropship in focus
        "g_stopTime 0", "wait 1240",
        "g_stopTime 1", "wait 4", "cinematicDofStatus",
        "screenshot screenshots/ad_chase_on.png", "wait 2",
        "r_depthOfField 0", "wait 3", "screenshot screenshots/ad_chase_off.png", "wait 2",
        "r_depthOfField 1", "g_cinematicDof 0", "wait 3", "screenshot screenshots/ad_chase_gdof0.png", "wait 2",
        "quit",
    ]

    report: dict[str, Any] = {"backends": {}, "parity": {}}
    shot_dirs: dict[tuple[str, str], Path] = {}

    for backend in args.backends:
        b_rep: dict[str, Any] = {}
        # 1. dispersal
        rc, log_p, shots_p = run_scene(args.runtime, args.out, backend, "dispersal", "game/dispersal", dispersal_cfg)
        if rc != 0:
            raise RuntimeError(f"dispersal/{backend} failed rc={rc}")
        txt = log_p.read_text(errors="ignore")
        v_errs = vk_validation_errors(txt)
        if v_errs:
            raise AssertionError(f"dispersal/{backend} Vulkan validation errors: {v_errs[:3]}")
        shot_errs = screenshot_failures(txt)
        if shot_errs:
            raise AssertionError(f"dispersal/{backend} screenshot failures: {shot_errs[:3]}")
        statuses = parse_status_lines(txt)
        if len(statuses) < 4:
            raise AssertionError(f"dispersal/{backend} expected >=4 status lines, got {len(statuses)}")
        if statuses[1].get("scripted") != "1":
            raise AssertionError(f"dispersal/{backend} expected scripted=1 override, got {statuses[1]}")
        if statuses[2].get("scripted") != "0":
            raise AssertionError(f"dispersal/{backend} expected scripted=0 after clearDepthOfField, got {statuses[2]}")
        disp_rack = check_shot(shots_p, "disp_rack", expect_effect=True)
        disp_mid = check_shot(shots_p, "disp_mid", expect_effect=True)
        b_rep["dispersal"] = {
            "vk_validation_errors": len(v_errs),
            "statuses": statuses,
            "disp_rack": disp_rack,
            "disp_mid": disp_mid,
        }
        shot_dirs[("dispersal", backend)] = shots_p
        print(f"  dispersal/{backend}: rule0={statuses[0].get('rule')} scripted={statuses[1].get('scripted')} rack={disp_rack} mid={disp_mid}")

        # 2. airdefense1
        rc, log_p, shots_p = run_scene(args.runtime, args.out, backend, "airdefense1", "game/airdefense1", airdefense_cfg)
        if rc != 0:
            raise RuntimeError(f"airdefense1/{backend} failed rc={rc}")
        txt = log_p.read_text(errors="ignore")
        v_errs = vk_validation_errors(txt)
        if v_errs:
            raise AssertionError(f"airdefense1/{backend} Vulkan validation errors: {v_errs[:3]}")
        shot_errs = screenshot_failures(txt)
        if shot_errs:
            raise AssertionError(f"airdefense1/{backend} screenshot failures: {shot_errs[:3]}")
        statuses = parse_status_lines(txt)
        if len(statuses) < 6:
            raise AssertionError(f"airdefense1/{backend} expected >=6 status lines, got {len(statuses)}")
        if statuses[0].get("rule") != "airdefense1_intro_space_start" or float(statuses[0].get("focus", "0")) < 4000.0:
            raise AssertionError(f"airdefense1/{backend} expected deep space focus rule at intro start, got {statuses[0]}")
        if statuses[1].get("rule") != "airdefense1_intro_soldier" or not statuses[1].get("subject", "").startswith("ad_intro_parts_1("):
            raise AssertionError(f"airdefense1/{backend} expected mutilated soldier focus rule, got {statuses[1]}")
        if statuses[2].get("rule") != "airdefense1_intro_motherships" or not statuses[2].get("subject", "").startswith("env_destroyer_1("):
            raise AssertionError(f"airdefense1/{backend} expected motherships focus rule, got {statuses[2]}")
        if statuses[5].get("rule") != "airdefense1_intro_chase" or not statuses[5].get("subject", "").startswith("env_dropship_mini_b_1("):
            raise AssertionError(f"airdefense1/{backend} expected missile chase focus rule, got {statuses[5]}")
        ad_space = check_shot(shots_p, "ad_space", expect_effect=False)
        ad_soldier = check_shot(shots_p, "ad_soldier", expect_effect=True)
        ad_mothership = check_shot(shots_p, "ad_mothership", expect_effect=True)
        ad_strauss = check_shot(shots_p, "ad_strauss", expect_effect=True)
        ad_voss = check_shot(shots_p, "ad_voss", expect_effect=True)
        ad_chase = check_shot(shots_p, "ad_chase", expect_effect=True)
        b_rep["airdefense1"] = {
            "vk_validation_errors": len(v_errs),
            "statuses": statuses,
            "ad_space": ad_space,
            "ad_soldier": ad_soldier,
            "ad_mothership": ad_mothership,
            "ad_strauss": ad_strauss,
            "ad_voss": ad_voss,
            "ad_chase": ad_chase,
        }
        shot_dirs[("airdefense1", backend)] = shots_p
        print(
            f"  airdefense1/{backend}: space={ad_space} soldier={ad_soldier} "
            f"mothership={ad_mothership} strauss={ad_strauss} voss={ad_voss} chase={ad_chase}"
        )
        report["backends"][backend] = b_rep

    if "vk" in args.backends and "gl" in args.backends:
        for scene, tag in (
            ("dispersal", "disp_rack"),
            ("dispersal", "disp_mid"),
            ("airdefense1", "ad_space"),
            ("airdefense1", "ad_soldier"),
            ("airdefense1", "ad_mothership"),
            ("airdefense1", "ad_strauss"),
            ("airdefense1", "ad_voss"),
            ("airdefense1", "ad_chase"),
        ):
            a_on = load_rgb(shot_dirs[(scene, "vk")] / f"{tag}_on.png")
            b_on = load_rgb(shot_dirs[(scene, "gl")] / f"{tag}_on.png")
            a_off = load_rgb(shot_dirs[(scene, "vk")] / f"{tag}_off.png")
            b_off = load_rgb(shot_dirs[(scene, "gl")] / f"{tag}_off.png")
            d_on = np.abs(a_on - b_on)
            d_off = np.abs(a_off - b_off)
            d_dof = np.abs((a_on - a_off) - (b_on - b_off))
            p_res = {
                "mean": float(d_on.mean()),
                "p95": float(np.percentile(d_on, 95)),
                "max": int(d_on.max()),
                "off_mean": float(d_off.mean()),
                "dof_delta_mean": float(d_dof.mean()),
                "dof_delta_p95": float(np.percentile(d_dof, 95)),
            }
            report["parity"][tag] = p_res
            print(
                f"  parity {tag}: mean={p_res['mean']:.3f} off_mean={p_res['off_mean']:.3f} "
                f"dof_delta_mean={p_res['dof_delta_mean']:.3f} p95={p_res['p95']:.1f} max={p_res['max']}"
            )
            if p_res["dof_delta_mean"] > 1.5:
                raise AssertionError(f"GL/VK DoF delta parity exceeded threshold on {tag}: {p_res}")
            if p_res["off_mean"] <= 1.5 and p_res["mean"] > 1.5:
                raise AssertionError(f"GL/VK parity exceeded threshold on {tag}: {p_res}")

    out_json = args.out / "report.json"
    out_json.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"renderer_cinematic_dof: PASS ({out_json})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
