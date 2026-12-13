#!/usr/bin/env python3
"""Vulkan ray-tracing qualification, luminance fidelity, soak and benchmark harness (RT-01..RT-07).

Drives the staged .install/openQ4-client_x64 executable in hidden-window mode
with isolated savepaths under .tmp/ so Windows Firewall permissions remain
reusable and every capture is reproducible.

Rule 6 compares each ray-tracing mode with classic at a locked camera view.
Every reference scene is one launch: once the map is up the harness turns on
noclip and notarget, moves the camera with setviewpos, settles 150 frames and
captures r_rayTracing 0, 1 and 2 in turn, so the three modes render the same
view from the same ray-tracing scene set. Separate launches per mode do not
compare like with like: a multiplayer launch spawns at a random point, the
spawn's teleport flash brightens the first frames, and the ray-tracing scene
set differs from launch to launch. Single-player levels run a fixed number of
game tics from their spawn and freeze, so every launch captures the same
state; multiplayer, where game time cannot stop, pauses the match instead.
The harness checks the reported camera against the locked view and holds
every capture to it.

  baseline  classic (r_rayTracing 0) captures at the reference views, kept as
            a cross-build reference for Mode 0 byte identity.
  qualify   the Rule 6 captures, plus optional fallback drills, soaks and the
            performance benchmark. --repeat 2 runs every scene twice and fails
            when a mode's Rule 6 number moves more than --repeat-tolerance.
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

# viewpos is the setviewpos argument list, "x y z [yaw]" or "x y z pitch yaw
# roll", with z at eye height; None keeps the view the map spawns. setup lists
# console commands run once the level is frozen at the view.
#
# airdefense1's script fires the big gun on a random 7-9 s timer: it sets
# global shader parm 1 to the time for 4 s, and every
# lights/airdefense_cannon_flash light reads it. Clearing it holds the gun
# idle, so a capture does not depend on where the timer stands.
AIRDEFENSE1_GUN_IDLE = ["script sys.setShaderParm(1, 0)"]

REFERENCE_SCENES = [
    # Locked multiplayer views from the 5 December 2026 Path Traced darkness fix
    # (RT-07). Stock multiplayer maps draw most of their light from a map-wide
    # ambient light and a light grid, which the single-player scenes lack.
    {"id": "q4dm1", "map": "mp/q4dm1", "mp": True, "viewpos": "-3336 3760 260 90"},
    {"id": "q4dm2", "map": "mp/q4dm2", "mp": True, "viewpos": "352 -32 68 225"},
    {"id": "q4dm4", "map": "mp/q4dm4", "mp": True, "viewpos": "192 512 68 315"},
    # The airdefense1 and mcc_landing hall views of the 0.16.0 comparison
    # plates. The storage2 and hub1 views replace their start views (a lift
    # shaft and a drop pod, both near black, whose state depended on how long
    # the map took to load); none of these views touches a trigger.
    {"id": "airdefense1", "map": "game/airdefense1", "mp": False, "viewpos": "10616 -2536 68 180",
     "setup": AIRDEFENSE1_GUN_IDLE},
    {"id": "mcc_landing", "map": "game/mcc_landing", "mp": False, "viewpos": "7360 960 244 90"},
    {"id": "storage2", "map": "game/storage2", "mp": False, "viewpos": "-1056 -608 -2684 180"},
    {"id": "hub1", "map": "game/hub1", "mp": False, "viewpos": "2368 -8752 -2284 270"},
]

FULL_REFERENCE_SCENES = REFERENCE_SCENES + [
    # The airdefense1 yard under the portal sky (a 0.16.0 plate view), and lit
    # airdefense2 and tram1 rooms. They replace the airdefense1 start view of
    # the RT-03 and RT-04 calibration, which the big gun lights.
    {"id": "airdefense1_yard", "map": "game/airdefense1", "mp": False, "viewpos": "9645 -6827 68 0",
     "setup": AIRDEFENSE1_GUN_IDLE},
    {"id": "airdefense2", "map": "game/airdefense2", "mp": False, "viewpos": "1336 2200 68 225"},
    {"id": "tram1", "map": "game/tram1", "mp": False, "viewpos": "13960 -2728 -92 0"},
]

# The performance benchmark keeps its four original scenes at their spawn views.
BENCHMARK_SCENE_IDS = ("q4dm1", "airdefense1", "mcc_landing", "storage2")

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

# Frames from the camera lock to the first capture: they outlast the spawn and
# setviewpos teleport flashes.
SETTLE_FRAMES = 150
# Frames each mode renders before its capture. Path Traced resets its denoiser
# history when the mode changes, and its temporal accumulation needs the most.
MODE_WAIT_FRAMES = {0: 30, 1: 60, 2: 90}
CAPTURE_MODES = (0, 1, 2)

# How closely the reported camera must match a locked view. setviewpos drops a
# single-player camera onto a floor up to 16 units below the requested origin.
VIEW_ORIGIN_TOLERANCE = 2.0
VIEW_HEIGHT_TOLERANCE = 24.0
VIEW_ANGLE_TOLERANCE = 1.0
# How far the camera may move between the settle and any capture.
VIEW_HOLD_TOLERANCE = 0.5
REPEAT_TOLERANCE_EV = 0.05

# The Rule 6 protocol (vulkan-ray-tracing.md section 7.1), with the shadow maps
# of the RT-01 classic baseline and a fixed ray-tracing random seed.
RULE6_PROTOCOL_CVARS = {
    "r_hdrToneMap": "0",
    "r_hdrAutoExposure": "0",
    "r_brightness": "1",
    "r_gamma": "1",
    "r_ssao": "0",
    "r_useShadowMap": "1",
    "r_rtDeterministic": "1",
}

# What a Rule 6 capture leaves out: the HUD, the view weapon, which keeps
# moving in multiplayer where game time runs, and console notify lines, which
# would differ between the modes' captures.
LOCKED_CAPTURE_CVARS = {
    "g_showHud": "0",
    "ui_showGun": "0",
    "con_noPrint": "1",
    # The launch starts in classic; the capture config switches the modes.
    "r_rayTracing": "0",
}

# Single player freezes the level at the same game time on every launch: the
# map loads with game time stopped, then runs exactly SP_RUN_TICS tics (one per
# frame with com_fixedTic 1) and stops again. Freezing after a wall-clock delay
# caught animated lights at a different phase on each launch and moved classic
# captures by up to 0.9 EV. The level has to run first: map scripts fade the
# view in from black (hub1 takes 8 s), fade lights in and play intro
# cinematics, and single-player light interactions are generated on the first
# game tic. 30 s of game time covers the reference maps' openings. The player
# runs it in god mode, unseen and without clipping, so nothing moves it.
SP_RUN_TICS = 1800
SP_FREEZE_CVARS = {
    "com_fixedTic": "1",
    "g_stopTime": "1",
}

# A multiplayer camera lock needs cheats (idGameLocal::CheatsOk) and no bots,
# which would cross the view. With si_warmup 0 the match starts, and its map
# restart respawns the player, before the capture config runs (it keeps the
# 800 ms delay). Multiplayer refuses com_fixedTic and g_stopTime, so game time
# follows the wall clock; the match pause holds entities, items and effects
# instead, once the setviewpos teleport flash has faded.
MP_LOCK_CVARS = {
    "net_allowCheats": "1",
    "sv_cheats": "1",
    "si_warmup": "0",
    # Account for the 2-second MP pre-warmup settling delay (2badccf48) so the
    # match enters live state before the autoexec locks the camera.
    "g_autoExecAfterMapLoadDelayMs": "2800",
}
MP_PAUSE_AFTER_FRAMES = 60

SETTLE_MARKER = "RT_HARNESS_SETTLED"
CAPTURE_MARKER = "RT_HARNESS_CAPTURE"
DONE_MARKER = "RT_HARNESS_DONE"

VIEW_LINE_RE = re.compile(
    r"origin: \((-?[\d.]+) (-?[\d.]+) (-?[\d.]+)\) angles: \((-?[\d.]+) (-?[\d.]+) (-?[\d.]+)\)"
)
RT_STATUS_RE = re.compile(r"Vulkan RT: available=(\d+) requested=(\d+) active=(\d+) status=(\S+)")
RT_SCENE_RE = re.compile(
    r"Vulkan RT: scene instances=(\d+) materials=(\d+) lights=(\d+) emissiveTris=(\d+)"
)
GAME_MODULE_RE = re.compile(r"Selected game module: logical='(\w+)'")
DEVICE_RE = re.compile(r"Vulkan selected device: (.+)$")
DRIVER_RE = re.compile(r"Vulkan: driver '([^']*)' '([^']*)'")
MODULE_SUFFIXES = (".dll", ".so", ".dylib")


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
        "meanSrgb": float(rgb.astype(np.float64).mean()),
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


def changed_pixels(path_a: Path, path_b: Path) -> int:
    """Pixels whose RGB differs between two captures; -1 when the sizes differ."""
    with Image.open(path_a) as a, Image.open(path_b) as b:
        ra = np.asarray(a.convert("RGB"))
        rb = np.asarray(b.convert("RGB"))
    if ra.shape != rb.shape:
        return -1
    return int(np.any(ra != rb, axis=2).sum())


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
    mp_bots: bool = True,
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
        # Without it a client started by someone else holds the single-instance
        # lock, and this launch quits at once with code 0 and no log.
        "+set", "win_allowMultipleInstances", "1",
    ]
    if mp:
        # A multiplayer map loads only through +spawnServer, which selects the
        # game_mp mode of the unified game module.
        cmd += ["+set", "si_gameType", "DM"]
        if mp_bots:
            cmd += ["+set", "si_minPlayers", "2", "+set", "bot_enable", "1"]
        else:
            cmd += ["+set", "si_minPlayers", "1", "+set", "bot_enable", "0"]
    for k, v in cvars.items():
        cmd += ["+set", k, v]
    cmd += ["+spawnServer" if mp else "+devmap", map_name]

    t0 = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=str(runtime.parent),
        # A hidden test client never reads stdin.
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=timeout,
        creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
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


def runtime_identity(runtime: Path) -> dict[str, str]:
    """SHA-256 prefixes of the client, its Vulkan renderer module and the game module.

    Other sessions re-stage .install; differing values between launches mean a
    report mixes builds.
    """
    files = {"client": runtime}
    for key, folder, prefix in (
        ("rendererVk", runtime.parent, "renderer-vk_"),
        ("game", runtime.parent / "baseoq4", "game_"),
    ):
        for candidate in sorted(folder.glob(prefix + "*")):
            if candidate.suffix.lower() in MODULE_SUFFIXES:
                files[key] = candidate
                break
    return {key: sha256_file(path)[:16] for key, path in files.items() if path.is_file()}


def capture_name(scene_id: str, mode: int) -> str:
    return f"{scene_id}_rt{mode}.tga"


def closing_capture_name(scene_id: str) -> str:
    return f"{scene_id}_rt0_end.tga"


def parse_viewpos(viewpos: str) -> dict[str, list[float]]:
    parts = [float(p) for p in viewpos.split()]
    if len(parts) == 4:
        angles = [0.0, parts[3], 0.0]
    elif len(parts) == 6:
        angles = parts[3:6]
    elif len(parts) == 3:
        angles = [0.0, 0.0, 0.0]
    else:
        raise ValueError(f"setviewpos takes x y z [yaw] or x y z pitch yaw roll, not {viewpos!r}")
    return {"origin": parts[:3], "angles": angles}


def angle_delta(a: float, b: float) -> float:
    return abs((a - b + 180.0) % 360.0 - 180.0)


def view_mismatch(
    expected: dict[str, list[float]],
    measured: dict[str, list[float]],
    origin_tolerance: float,
    height_tolerance: float,
    angle_tolerance: float,
) -> str | None:
    dx = abs(expected["origin"][0] - measured["origin"][0])
    dy = abs(expected["origin"][1] - measured["origin"][1])
    dz = abs(expected["origin"][2] - measured["origin"][2])
    if dx > origin_tolerance or dy > origin_tolerance or dz > height_tolerance:
        return f"origin {measured['origin']} is not {expected['origin']}"
    for axis, name in enumerate(("pitch", "yaw", "roll")):
        if angle_delta(expected["angles"][axis], measured["angles"][axis]) > angle_tolerance:
            return f"{name} {measured['angles'][axis]} is not {expected['angles'][axis]}"
    return None


def parse_capture_log(log_text: str) -> dict[str, Any]:
    """Read the build, device, game module, settled view and per-mode capture facts."""
    lines = log_text.splitlines()
    parsed: dict[str, Any] = {
        "build": lines[0].split(" ", 1)[1].strip() if lines and lines[0].startswith("openQ4 ") else None,
        "device": None,
        "driver": None,
        "gameModule": None,
        "settledView": None,
        "captures": {},
        "completed": False,
    }
    section: str | int | None = None
    for line in lines:
        text = line.strip()
        match = GAME_MODULE_RE.search(text)
        if match:
            parsed["gameModule"] = match.group(1)
            continue
        match = DEVICE_RE.search(text)
        if match:
            parsed["device"] = match.group(1).strip()
            continue
        match = DRIVER_RE.search(text)
        if match:
            parsed["driver"] = f"{match.group(1)} {match.group(2)}"
            continue
        if text.startswith(SETTLE_MARKER):
            section = "settle"
            continue
        if text.startswith(CAPTURE_MARKER):
            fields = text.split()
            section = None
            if len(fields) > 1:
                section = int(fields[1]) if fields[1].isdigit() else fields[1] if fields[1] == "end" else None
            if section is not None:
                parsed["captures"][section] = {
                    "view": None,
                    "rtStatus": None,
                    "rtScene": None,
                    "screenshotWritten": False,
                }
            continue
        if text.startswith(DONE_MARKER):
            parsed["completed"] = True
            section = None
            continue
        if section is None:
            continue
        match = VIEW_LINE_RE.search(text)
        if match:
            values = [float(g) for g in match.groups()]
            view = {"origin": values[:3], "angles": values[3:]}
            if section == "settle":
                if parsed["settledView"] is None:
                    parsed["settledView"] = view
            elif parsed["captures"][section]["view"] is None:
                parsed["captures"][section]["view"] = view
            continue
        if section == "settle":
            continue
        capture = parsed["captures"][section]
        match = RT_STATUS_RE.search(text)
        if match:
            capture["rtStatus"] = {
                "available": int(match.group(1)),
                "requested": int(match.group(2)),
                "active": int(match.group(3)),
                "status": match.group(4),
            }
            continue
        match = RT_SCENE_RE.search(text)
        if match:
            capture["rtScene"] = {
                "instances": int(match.group(1)),
                "materials": int(match.group(2)),
                "lights": int(match.group(3)),
                "emissiveTris": int(match.group(4)),
            }
            continue
        if text.startswith("Wrote screenshots/"):
            capture["screenshotWritten"] = True
    return parsed


def capture_cfg(
    scene_id: str,
    viewpos: str | None,
    modes: list[int],
    settle_frames: int,
    reference_frames: int = 0,
    mp: bool = False,
    setup: list[str] | None = None,
) -> list[str]:
    lines: list[str] = []
    if mp:
        if viewpos:
            # Multiplayer cheats need developer 1 besides net_allowCheats 1
            # (idGameLocal::CheatsOk). noclip also keeps setviewpos from
            # telefragging.
            lines += ["developer 1", "noclip", "notarget", f"setviewpos {viewpos}", "developer 0"]
        lines += setup or []
        before_pause = min(MP_PAUSE_AFTER_FRAMES, settle_frames)
        lines += [f"wait {before_pause}", "pause", f"wait {settle_frames - before_pause}"]
    else:
        # Run the level for SP_RUN_TICS tics from its spawn (SP_FREEZE_CVARS),
        # then stop it again.
        lines += ["god", "notarget", "noclip", "g_stopTime 0", f"wait {SP_RUN_TICS}", "g_stopTime 1"]
        if viewpos:
            # Visibility, and with it the portal sky, follows the camera only
            # on a game tic: run one at the locked view.
            lines += [f"setviewpos {viewpos}", "g_stopTime 0", "wait 1", "g_stopTime 1"]
        lines += setup or []
        lines.append(f"wait {settle_frames}")
    lines += [f"echo {SETTLE_MARKER}", "viewpos"]

    def capture(marker: str, shot: str) -> list[str]:
        return [
            f"echo {CAPTURE_MARKER} {marker}",
            "viewpos",
            "rendererVulkanRTInfo",
            "rendererVulkanMemoryInfo",
            f'screenshot "screenshots/{shot}"',
            "wait 5",
        ]

    for mode in modes:
        accumulate = mode == 2 and reference_frames > 0
        if accumulate:
            lines.append("r_rtReferenceAccumulate 1")
        lines.append(f"r_rayTracing {mode}")
        if accumulate:
            lines.append("rtResetAccumulation")
        lines.append(f"wait {reference_frames if accumulate else MODE_WAIT_FRAMES[mode]}")
        lines += capture(str(mode), capture_name(scene_id, mode))
    if 0 in modes and len(modes) > 1:
        # Classic again: it should repeat the first capture, which shows the
        # scene held still while the other modes rendered.
        if reference_frames > 0 and 2 in modes:
            lines.append("r_rtReferenceAccumulate 0")
        lines += ["r_rayTracing 0", f"wait {MODE_WAIT_FRAMES[0]}"]
        lines += capture("end", closing_capture_name(scene_id))
    lines += [f"echo {DONE_MARKER}", "quit"]
    return lines


def prune_run_dir(run_dir: Path) -> None:
    """Drop the run's generated caches; its config, log and screenshots stay."""
    generated = run_dir / "savepath" / "baseoq4" / "generated"
    if generated.is_dir() and not generated.is_symlink() and run_dir.resolve() in generated.resolve().parents:
        shutil.rmtree(generated, ignore_errors=True)


def capture_scene(
    args: argparse.Namespace,
    scene: dict[str, Any],
    modes: list[int],
    out_dir: Path,
    label: str,
    validation: bool,
    reference_frames: int = 0,
) -> dict[str, Any]:
    """Capture the given modes of one scene in one launch at its locked or spawn view."""
    runtime = Path(args.runtime)
    sid = scene["id"]
    viewpos = scene.get("viewpos")
    cfg = capture_cfg(sid, viewpos, modes, args.settle_frames, reference_frames, scene["mp"], scene.get("setup"))
    extra = dict(RULE6_PROTOCOL_CVARS)
    extra.update(LOCKED_CAPTURE_CVARS)
    extra.update(MP_LOCK_CVARS if scene["mp"] else SP_FREEZE_CVARS)
    identity = runtime_identity(runtime)
    run_dir = out_dir / "runs" / label
    res = run_client(
        runtime,
        Path(args.basepath),
        run_dir,
        scene["map"],
        scene["mp"],
        cfg,
        extra_cvars=extra,
        validation=validation,
        timeout=args.timeout,
        mp_bots=False,
    )
    parsed = parse_capture_log(res["logText"])
    entry: dict[str, Any] = {
        "label": label,
        "returncode": res["returncode"],
        "elapsedSec": res["elapsedSec"],
        "build": parsed["build"],
        "device": parsed["device"],
        "driver": parsed["driver"],
        "gameModule": parsed["gameModule"],
        "binaries": identity,
        "settledView": parsed["settledView"],
        "vkValidationErrors": res["vkValidationErrors"],
        "fatalErrors": res["fatalErrors"],
        "logPath": res["logPath"],
        "modes": {},
        "problems": [],
    }
    problems: list[str] = entry["problems"]
    if res["returncode"] != 0:
        problems.append(f"exit code {res['returncode']}")
    if res["vkValidationErrors"]:
        problems.append(f"{len(res['vkValidationErrors'])} Vulkan validation errors")
    if res["fatalErrors"]:
        problems.append("fatal error in the log")
    if not parsed["completed"]:
        problems.append("the capture config did not finish")
    expected_module = "game_mp" if scene["mp"] else "game_sp"
    if parsed["gameModule"] != expected_module:
        problems.append(f"game module {parsed['gameModule']} is not {expected_module}")

    settled = parsed["settledView"]
    if settled is None:
        problems.append("no view reported after the settle")
    elif viewpos:
        mismatch = view_mismatch(
            parse_viewpos(viewpos), settled, VIEW_ORIGIN_TOLERANCE, VIEW_HEIGHT_TOLERANCE, VIEW_ANGLE_TOLERANCE
        )
        if mismatch:
            problems.append(f"view lock failed: {mismatch}")

    classic_stats: dict[str, Any] | None = None
    shots_dir = Path(res["screenshotsDir"])
    for mode in modes:
        capture = parsed["captures"].get(mode)
        shot = shots_dir / capture_name(sid, mode)
        mode_entry: dict[str, Any] = {
            "view": capture["view"] if capture else None,
            "rtStatus": capture["rtStatus"] if capture else None,
            "rtScene": capture["rtScene"] if capture else None,
        }
        entry["modes"][f"mode{mode}"] = mode_entry
        if capture is None or not shot.is_file():
            problems.append(f"mode {mode}: no screenshot")
            continue
        status = capture["rtStatus"]
        if status is None or status["active"] != mode:
            problems.append(f"mode {mode}: ray tracing active={status['active'] if status else '?'}")
        if capture["view"] is None:
            problems.append(f"mode {mode}: no view reported")
        elif settled is not None:
            moved = view_mismatch(
                settled, capture["view"], VIEW_HOLD_TOLERANCE, VIEW_HOLD_TOLERANCE, VIEW_HOLD_TOLERANCE
            )
            if moved:
                problems.append(f"mode {mode}: camera moved after the settle ({moved})")
        stats = image_luminance_stats(shot)
        png = out_dir / f"{label}_rt{mode}.png"
        with Image.open(shot) as im:
            im.convert("RGB").save(png)
        mode_entry["stats"] = stats
        mode_entry["png"] = str(png)
        if mode == 0:
            classic_stats = stats
        elif classic_stats is not None:
            mode_entry["comparisonVsClassic"] = compare_luminance(classic_stats, stats)

    if 0 in modes and len(modes) > 1:
        closing = parsed["captures"].get("end")
        end_shot = shots_dir / closing_capture_name(sid)
        if closing is None or not end_shot.is_file():
            problems.append("closing classic capture: no screenshot")
        else:
            status = closing["rtStatus"]
            if status is None or status["active"] != 0:
                problems.append(f"closing classic capture: ray tracing active={status['active'] if status else '?'}")
            if closing["view"] is not None and settled is not None:
                moved = view_mismatch(
                    settled, closing["view"], VIEW_HOLD_TOLERANCE, VIEW_HOLD_TOLERANCE, VIEW_HOLD_TOLERANCE
                )
                if moved:
                    problems.append(f"closing classic capture: camera moved after the settle ({moved})")
            end_stats = image_luminance_stats(end_shot)
            # A missing first classic shot is already a problem; keep the run.
            start_shot = shots_dir / capture_name(sid, 0)
            closing_entry: dict[str, Any] = {
                "stats": end_stats,
                "changedPixels": changed_pixels(start_shot, end_shot) if start_shot.is_file() else None,
            }
            if classic_stats is not None:
                drift = end_stats["frameMeanLog2"] - classic_stats["frameMeanLog2"]
                closing_entry["driftEV"] = round(drift, 4)
                # A scene that moves this much while the modes render leaves
                # their Rule 6 numbers no better than the repeat tolerance.
                if abs(drift) > REPEAT_TOLERANCE_EV:
                    problems.append(f"classic moved {drift:+.3f} EV while the other modes rendered")
            entry["closingClassic"] = closing_entry
    prune_run_dir(run_dir)
    return entry


def selected_scenes(args: argparse.Namespace) -> list[dict[str, Any]]:
    if getattr(args, "scenes", None):
        by_id = {scene["id"]: scene for scene in FULL_REFERENCE_SCENES}
        unknown = [sid for sid in args.scenes.split(",") if sid not in by_id]
        if unknown:
            raise SystemExit(f"unknown scene ids: {', '.join(unknown)} (known: {', '.join(by_id)})")
        return [by_id[sid] for sid in args.scenes.split(",")]
    return FULL_REFERENCE_SCENES if args.full else REFERENCE_SCENES


def describe_view(scene: dict[str, Any], entry: dict[str, Any]) -> str:
    if scene.get("viewpos"):
        return f"locked {scene['viewpos']}"
    view = entry.get("settledView")
    if not view:
        return "spawn view (not reported)"
    o, a = view["origin"], view["angles"]
    return f"spawn {o[0]:.0f} {o[1]:.0f} {o[2]:.0f} {a[0]:.1f} {a[1]:.1f} {a[2]:.1f}"


def cmd_baseline(args: argparse.Namespace) -> int:
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    results: dict[str, Any] = {}
    failures: list[str] = []

    for scene in selected_scenes(args):
        sid = scene["id"]
        print(f"[baseline] capturing {sid} ({scene['map']})...", flush=True)
        entry = capture_scene(args, scene, [0], out_dir, sid, validation=not args.no_validation)
        if entry["problems"]:
            failures.append(f"{sid}: {'; '.join(entry['problems'])}")
            continue
        stats = dict(entry["modes"]["mode0"]["stats"])
        tga = out_dir / capture_name(sid, 0)
        shutil.copy2(Path(entry["logPath"]).parents[1] / "screenshots" / capture_name(sid, 0), tga)
        stats.update({
            "map": scene["map"],
            "viewpos": scene.get("viewpos"),
            "settledView": entry["settledView"],
            "build": entry["build"],
            "binaries": entry["binaries"],
            "tga": str(tga),
            "png": entry["modes"]["mode0"]["png"],
        })
        results[sid] = stats
        print(
            f"  ok: {describe_view(scene, entry)} sha256={stats['sha256'][:12]} "
            f"meanLog2={stats['frameMeanLog2']:.3f} std={stats['stdSrgb']:.1f}",
            flush=True,
        )

    manifest = {
        "schemaVersion": 2,
        "runtime": str(args.runtime),
        "width": WIDTH,
        "height": HEIGHT,
        "settleFrames": args.settle_frames,
        "scenes": results,
        "failures": failures,
    }
    (out_dir / "baseline_manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    if failures:
        print("BASELINE FAILURES:", failures, file=sys.stderr)
        return 1
    print(f"Baseline complete: {len(results)} scenes saved to {out_dir}")
    return 0


def summarize_repeats(runs: list[dict[str, Any]], modes: list[int]) -> dict[str, Any]:
    summary: dict[str, Any] = {}
    classic = [r["modes"]["mode0"]["stats"]["frameMeanLog2"] for r in runs if "stats" in r["modes"].get("mode0", {})]
    if classic:
        summary["mode0"] = {
            "meanLog2": [round(v, 4) for v in classic],
            "spreadEV": round(max(classic) - min(classic), 4),
        }
    for mode in modes:
        if mode == 0:
            continue
        deltas = [
            r["modes"][f"mode{mode}"]["comparisonVsClassic"]["frameDeltaEV"]
            for r in runs
            if "comparisonVsClassic" in r["modes"].get(f"mode{mode}", {})
        ]
        if deltas:
            summary[f"mode{mode}"] = {
                "frameDeltaEV": deltas,
                "meanDeltaEV": round(sum(deltas) / len(deltas), 4),
                "spreadEV": round(max(deltas) - min(deltas), 4),
                "withinThirdStop": all(abs(d) <= FRAME_TOLERANCE_EV for d in deltas),
            }
    drifts = [r["closingClassic"]["driftEV"] for r in runs if "driftEV" in r.get("closingClassic", {})]
    if drifts:
        summary["closingClassicDriftEV"] = drifts
    return summary


def cmd_qualify(args: argparse.Namespace) -> int:
    out_dir = Path(args.output_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    baseline_manifest = None
    if args.baseline_dir:
        bm_path = Path(args.baseline_dir) / "baseline_manifest.json"
        if bm_path.exists():
            baseline_manifest = json.loads(bm_path.read_text(encoding="utf-8"))
            if baseline_manifest.get("schemaVersion", 1) < 2:
                print(f"[qualify] ignoring {bm_path}: it predates locked views", flush=True)
                baseline_manifest = None

    scenes = selected_scenes(args)
    # Mode 0 is always captured first: it is the in-launch Rule 6 reference.
    requested_modes = sorted({int(m) for m in args.modes.split(",")})
    if any(m not in CAPTURE_MODES for m in requested_modes):
        raise SystemExit(f"--modes takes values from {CAPTURE_MODES}")
    modes = sorted(set(requested_modes) | {0})
    report: dict[str, Any] = {
        "schemaVersion": 2,
        "protocol": {
            "width": WIDTH,
            "height": HEIGHT,
            "settleFrames": args.settle_frames,
            "modeWaitFrames": {str(k): v for k, v in MODE_WAIT_FRAMES.items()},
            "referenceFrames": args.reference_frames,
            "cvars": {**RULE6_PROTOCOL_CVARS, **LOCKED_CAPTURE_CVARS},
            "singlePlayerCvars": SP_FREEZE_CVARS,
            "singlePlayerRunTics": SP_RUN_TICS,
            "multiplayerCvars": MP_LOCK_CVARS,
            "multiplayerPauseAfterFrames": MP_PAUSE_AFTER_FRAMES,
            "validation": not args.no_validation,
            "repeat": args.repeat,
        },
        "runtime": str(args.runtime),
        "scenes": {},
        "checks": {},
        "failures": [],
    }
    binaries_seen: set[str] = set()

    for scene in scenes:
        sid = scene["id"]
        runs: list[dict[str, Any]] = []
        for run in range(args.repeat):
            label = sid if args.repeat == 1 else f"{sid}_run{run + 1}"
            print(f"[qualify] {label} ({scene['map']}) modes={','.join(map(str, modes))}...", flush=True)
            entry = capture_scene(
                args, scene, modes, out_dir, label,
                validation=not args.no_validation,
                reference_frames=args.reference_frames,
            )
            binaries_seen.add(json.dumps(entry["binaries"], sort_keys=True))
            for problem in entry["problems"]:
                report["failures"].append(f"{label}: {problem}")
            for line in capture_summary_lines(entry):
                print(f"  {line}", flush=True)
            runs.append(entry)
        scene_report: dict[str, Any] = {
            "map": scene["map"],
            "mp": scene["mp"],
            "viewpos": scene.get("viewpos"),
            "setup": scene.get("setup", []),
            "view": describe_view(scene, runs[0]),
            "runs": runs,
        }
        if args.repeat > 1:
            repeat_summary = summarize_repeats(runs, modes)
            scene_report["repeatability"] = repeat_summary
            for key, value in repeat_summary.items():
                if key.startswith("mode") and key != "mode0" and value["spreadEV"] > args.repeat_tolerance:
                    report["failures"].append(
                        f"{sid} {key}: Rule 6 moved {value['spreadEV']:.3f} EV between runs "
                        f"(tolerance {args.repeat_tolerance:.3f})"
                    )
        if baseline_manifest is not None:
            base = baseline_manifest["scenes"].get(sid)
            mode0 = runs[0]["modes"].get("mode0", {})
            if base is not None and base.get("viewpos") == scene.get("viewpos") and "stats" in mode0:
                scene_report["baselineComparison"] = compare_luminance(base, mode0["stats"])
        report["scenes"][sid] = scene_report

    if len(binaries_seen) > 1:
        report["failures"].append("the staged runtime changed during the run; the scenes mix builds")

    # Fallback drills: forced fallback, Intel Iris Xe non-RT GPU, and OpenGL backend
    if args.check_fallback:
        for label, extra, expected_tokens in [
            ("forced_fallback_mode1", {"r_rayTracing": "1", "r_rtForceFallback": "1"}, ["available=0", "active=0", "status=fallback_active"]),
            ("forced_fallback_mode2", {"r_rayTracing": "2", "r_rtForceFallback": "1"}, ["available=0", "active=0", "status=fallback_active"]),
            ("intel_non_rt_gpu", {"r_rayTracing": "1", "r_vkDevice": "2"}, ["available=0", "active=0", "status=no_rt_extensions"]),
            ("opengl_backend", {"r_renderApi": "gl", "r_rayTracing": "1"}, ['"r_rayTracingAvailable" is:"0"', '"r_rayTracingStatus" is:"requires_vulkan"']),
        ]:
            print(f"[qualify] fallback drill: {label}...", flush=True)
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
            print(f"[qualify] 5-cycle soak mode={mode}...", flush=True)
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
                timeout=360,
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
        by_id = {scene["id"]: scene for scene in FULL_REFERENCE_SCENES}
        for sid in BENCHMARK_SCENE_IDS:
            scene = by_id[sid]
            bench_results[sid] = {}
            for mode in (0, 1, 2):
                print(f"[benchmark] {sid} mode={mode}...", flush=True)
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

    report["rule6Summary"] = rule6_summary(report, modes)
    (out_dir / "rt_qualification_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print_rule6_table(report, modes)
    if args.strict_rule6:
        for item in report["rule6Summary"]["outsideTolerance"]:
            report["failures"].append(f"Rule 6: {item}")
    if report["failures"]:
        print("QUALIFICATION FAILURES:", report["failures"], file=sys.stderr)
        return 1
    print(f"Qualification complete: {out_dir / 'rt_qualification_report.json'}")
    return 0


def capture_summary_lines(entry: dict[str, Any]) -> list[str]:
    """One console line per captured mode."""
    out = []
    for key, mode_entry in entry["modes"].items():
        stats = mode_entry.get("stats")
        if stats is None:
            continue
        scene = mode_entry.get("rtScene")
        scene_text = (
            f" instances={scene['instances']} lights={scene['lights']}" if scene else ""
        )
        cmp = mode_entry.get("comparisonVsClassic")
        cmp_text = (
            f" deltaEV={cmp['frameDeltaEV']:+.3f} maxCellEV={cmp['maxCellAbsDeltaEV']:.3f}"
            f" cells>1EV={cmp['cellsOverOneStop']}"
            if cmp else ""
        )
        out.append(f"{key}: meanLog2={stats['frameMeanLog2']:.3f}{cmp_text}{scene_text}")
    closing = entry.get("closingClassic")
    if closing:
        drift = closing.get("driftEV")
        drift_text = f" driftEV={drift:+.4f}" if drift is not None else ""
        out.append(f"mode0 again: meanLog2={closing['stats']['frameMeanLog2']:.3f}{drift_text}"
                   f" changedPixels={closing['changedPixels']}")
    if entry["problems"]:
        out.append("problems: " + "; ".join(entry["problems"]))
    return out


def rule6_summary(report: dict[str, Any], modes: list[int]) -> dict[str, Any]:
    outside: list[str] = []
    checked = 0
    for sid, scene_report in report["scenes"].items():
        for run in scene_report["runs"]:
            for mode in modes:
                if mode == 0:
                    continue
                cmp = run["modes"].get(f"mode{mode}", {}).get("comparisonVsClassic")
                if cmp is None:
                    continue
                checked += 1
                if not cmp["frameWithinThirdStop"]:
                    outside.append(f"{run['label']} mode {mode} {cmp['frameDeltaEV']:+.3f} EV")
    return {"checked": checked, "outsideTolerance": outside}


def print_rule6_table(report: dict[str, Any], modes: list[int]) -> None:
    rt_modes = [m for m in modes if m != 0]
    if not report["scenes"] or not rt_modes:
        return
    print("\nRule 6 (mean log2 luminance, ray-traced minus classic, same launch):")
    header = f"  {'scene':<18} {'view':<44}" + "".join(f" {'mode ' + str(m):>18}" for m in rt_modes)
    print(header)
    for sid, scene_report in report["scenes"].items():
        cells = []
        for mode in rt_modes:
            values = [
                run["modes"].get(f"mode{mode}", {}).get("comparisonVsClassic", {}).get("frameDeltaEV")
                for run in scene_report["runs"]
            ]
            text = " / ".join("n/a" if v is None else f"{v:+.3f}" for v in values)
            cells.append(f" {text:>18}")
        print(f"  {sid:<18} {scene_report['view']:<44}" + "".join(cells))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    def add_capture_options(p: argparse.ArgumentParser) -> None:
        p.add_argument("--runtime", default=str(DEFAULT_RUNTIME))
        p.add_argument("--basepath", default=str(DEFAULT_BASEPATH))
        p.add_argument("--full", action="store_true", help="add the extra start-view scenes")
        p.add_argument("--scenes", default="", help="comma-separated scene ids (overrides --full)")
        p.add_argument("--no-validation", action="store_true")
        p.add_argument("--settle-frames", type=int, default=SETTLE_FRAMES)
        p.add_argument("--timeout", type=int, default=300, help="seconds per launch")

    p_base = sub.add_parser("baseline")
    add_capture_options(p_base)
    p_base.add_argument("--output-dir", default=str(ROOT / ".tmp" / "rt-baseline"))

    p_qual = sub.add_parser("qualify")
    add_capture_options(p_qual)
    p_qual.add_argument("--baseline-dir", default=str(ROOT / ".tmp" / "rt-baseline"))
    p_qual.add_argument("--output-dir", default=str(ROOT / ".tmp" / "rt-qualify"))
    p_qual.add_argument("--modes", default="0,1,2", help="modes to capture; mode 0 is always captured")
    p_qual.add_argument("--repeat", type=int, default=1, help="launches per scene")
    p_qual.add_argument("--repeat-tolerance", type=float, default=REPEAT_TOLERANCE_EV)
    p_qual.add_argument("--strict-rule6", action="store_true", help="fail on frames outside +/-1/3 EV")
    p_qual.add_argument("--check-fallback", action="store_true")
    p_qual.add_argument("--soak", action="store_true")
    p_qual.add_argument("--benchmark", action="store_true")
    p_qual.add_argument("--reference-frames", type=int, default=0)

    args = parser.parse_args()
    if args.command == "baseline":
        return cmd_baseline(args)
    if args.repeat < 1:
        parser.error("--repeat must be at least 1")
    return cmd_qualify(args)


if __name__ == "__main__":
    raise SystemExit(main())
