#!/usr/bin/env python3
"""Measure the Vulkan HDR output pass on a hidden window (VK-08).

HDR display output composes each frame exactly as for an SDR swapchain and
encodes the presented image from it in a final pass: SDR white at the
paper-white level, the tone-mapped scene's highlights above it, as HDR10 or
scRGB. A hidden window presents nothing, so with r_hdrOutput 2 the pass runs
into stand-in images whatever the surface lists, and
rendererVulkanHDROutputCapture writes one frame both ways: <name>.pfm, the
presented image decoded to linear Rec. 709 nits, and <name>_sdr.tga, the
composition it was written from.

This harness freezes a stock single-player map and checks, per pixel:
  - below the tone curve's knee the presented frame is the SDR frame;
  - scene highlights follow the shoulder expansion and never exceed the peak;
  - the HUD gains no light of its own;
  - without tone mapping the whole frame presents at SDR levels;
  - scRGB carries the picture HDR10 carries;
  - the calibration strip shows the levels it names;
  - r_brightness and r_gamma reach the frame once;
  - screenshots are byte-identical with HDR output on and off;
  - a device that cannot provide the HDR swapchain's images falls back to SDR.

It measures the output transform, not a display: what an HDR monitor shows of
these values is the owner's review on a physical display.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

import numpy as np

import renderer_gameplay_benchmark as gameplay
import renderer_validation_matrix as matrix

ROOT = Path(__file__).resolve().parents[2]
MAP = "game/airdefense1"
PAPER, PEAK, KNEE = 200.0, 1000.0, 0.5
SIZE = (1280, 720)
CAPTURES = ("a_hud", "a_nohud", "b_notonemap", "c_scrgb", "d_calibration", "d_cal_screen", "e_srgb", "e_mapped")
COMMANDS = [
    "wait 30", "god", "notarget", "g_stopTime 1", "wait 120",
    "echo HDR_OUTPUT_HDR10_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_HDR10_END",
    "rendererVulkanHDROutputCapture screenshots/a_hud.pfm", "wait 10",
    "g_showHud 0", "wait 30", 'screenshot "screenshots/a_static.tga"', "wait 5",
    "rendererVulkanHDROutputCapture screenshots/a_nohud.pfm", "wait 10",
    "r_hdrToneMap 0", "wait 40", "rendererVulkanHDROutputCapture screenshots/b_notonemap.pfm", "wait 10",
    "r_hdrToneMap 1", "r_hdrOutputFormat 2", "wait 40",
    "echo HDR_OUTPUT_SCRGB_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_SCRGB_END",
    "rendererVulkanHDROutputCapture screenshots/c_scrgb.pfm", "wait 10",
    "r_hdrOutputCalibration 1", "wait 10", "rendererVulkanHDROutputCapture screenshots/d_calibration.pfm", "wait 10",
    "r_hdrOutputCalibration 2", "wait 10", "rendererVulkanHDROutputCapture screenshots/d_cal_screen.pfm", "wait 10",
    "r_hdrOutputCalibration 0", "r_hdrOutputSDRCurve 1", "wait 15",
    "rendererVulkanHDROutputCapture screenshots/e_srgb.pfm", "wait 10",
    "r_hdrOutputSDRCurve 0", "r_hdrOutputFormat 0", "r_brightness 1.3", "r_gamma 1.2", "wait 40",
    "rendererVulkanHDROutputCapture screenshots/e_mapped.pfm", "wait 10",
    "r_brightness 1", "r_gamma 1", "r_hdrOutput 0", "wait 40",
    "echo HDR_OUTPUT_OFF_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_OFF_END",
    'screenshot "screenshots/f_sdr.tga"', "wait 5",
    # A device that cannot provide the composition images presents SDR and
    # says why; the request is tried afresh once it changes.
    "r_vkHDROutputFailure 1", "r_hdrOutput 2", "wait 40",
    "echo HDR_OUTPUT_REFUSED_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_REFUSED_END",
    'screenshot "screenshots/g_refused.tga"', "wait 5",
    "r_vkHDROutputFailure 0", "r_hdrOutput 0", "wait 20", "r_hdrOutput 2", "wait 40",
    "echo HDR_OUTPUT_RETRIED_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_RETRIED_END",
    "vid_restart", "wait 30",
    "echo HDR_OUTPUT_RESTARTED_BEGIN", "rendererVulkanHDRInfo", "echo HDR_OUTPUT_RESTARTED_END", "quit",
]


def load_tga(path: Path) -> np.ndarray:
    raw = path.read_bytes()
    width, height, bits, descriptor = struct.unpack_from("<HHBB", raw, 12)
    if raw[2] != 2 or bits not in (24, 32) or (width, height) != SIZE:
        raise ValueError(f"unexpected TGA {width}x{height}x{bits} type {raw[2]}")
    data = np.frombuffer(raw, np.uint8, width * height * (bits // 8), 18 + raw[0]).reshape(height, width, bits // 8)
    rgb = data[:, :, 2::-1].astype(np.float64) / 255.0
    return rgb if descriptor & 0x20 else rgb[::-1]      # top row first


def load_pfm(path: Path) -> np.ndarray:
    header, size, scale, payload = path.read_bytes().split(b"\n", 3)
    width, height = map(int, size.split())
    if header != b"PF" or (width, height) != SIZE or float(scale) >= 0:
        raise ValueError("unexpected PFM header")
    return np.frombuffer(payload, "<f4", width * height * 3).reshape(height, width, 3)[::-1].astype(np.float64)


def sdr_nits(rgb: np.ndarray, piecewise_srgb: bool = False) -> np.ndarray:
    if piecewise_srgb:
        lin = np.where(rgb < 0.04045, rgb / 12.92, np.power((rgb + 0.055) / 1.055, 2.4))
        return lin * PAPER
    return np.power(rgb, 2.2) * PAPER


def gain_of(rgb: np.ndarray, piecewise_srgb: bool = False) -> np.ndarray:
    """The pass's scalar gain for an untouched scene pixel with this tone-mapped value."""
    decode = lambda v: (np.where(v < 0.04045, v / 12.92, np.power((v + 0.055) / 1.055, 2.4))
                        if piecewise_srgb else np.power(v, 2.2))
    knee = float(decode(np.array(KNEE)))
    luminance = decode(rgb.max(axis=2))
    t = np.clip((luminance - knee) / (1 - knee), 0, None)
    extra = (PEAK / PAPER - knee) / (1 - knee) - 1
    expanded = np.where(luminance <= knee, luminance, knee + (luminance - knee) * (1 + extra * t * t))
    return np.where(luminance <= knee, 1.0, expanded / np.maximum(luminance, 1e-9))


def tolerance(nits: np.ndarray) -> np.ndarray:
    # A 10-bit PQ step is under 1% of the value; near black the 8-bit SDR code step dominates.
    return np.maximum(nits.max(axis=2) * 0.03, 0.6)


def code_step(rgb: np.ndarray, gain: np.ndarray) -> np.ndarray:
    # The composition is 8-bit and the reference the pass reads is not: a few
    # code steps of the SDR value, carried through the decode and the gain.
    return PAPER * 2.2 * np.power(np.maximum(rgb.max(axis=2), 1e-3), 1.2) / 255 * gain * 6


def neighbourhood_max(values: np.ndarray) -> np.ndarray:
    padded = np.pad(values, 1, mode="edge")
    return np.max([padded[y:y + values.shape[0], x:x + values.shape[1]] for y in range(3) for x in range(3)], axis=0)


def analyze(shots: Path) -> tuple[list[dict], list[str]]:
    checks, failures = [], []

    def check(name: str, passed: bool, detail: str) -> None:
        checks.append({"name": name, "passed": bool(passed), "detail": detail})
        if not passed:
            failures.append(f"{name}: {detail}")

    pair = lambda name: (load_tga(shots / (name + "_sdr.tga")), load_pfm(shots / (name + ".pfm")))

    # The tone-mapped scene alone, HDR10: every pixel is the expansion of its SDR value.
    n_sdr, n_hdr = pair("a_nohud")
    base, gain = sdr_nits(n_sdr), gain_of(n_sdr)
    # An anti-aliased edge beside a highlight is partly that highlight, and keeps
    # part of its gain; "below the knee" means the pixel and its neighbours. The
    # few left over are edges the post anti-aliasing blended from further away.
    below = neighbourhood_max(n_sdr.max(axis=2)) <= KNEE - 2 / 255
    within = np.abs(n_hdr - base).max(axis=2)[below] <= tolerance(base)[below]
    check("below the knee the presented frame is the SDR frame", below.mean() > 0.3 and within.mean() > 0.9999,
          f"{within.mean() * 100:.4f}% of {int(below.sum())} pixels within tolerance, "
          f"worst {np.abs(n_hdr - base).max(axis=2)[below].max():.1f} nits")
    check("no pixel exceeds the peak", n_hdr.max() <= PEAK * 1.02, f"highest {n_hdr.max():.1f} nits")
    over = n_hdr.max(axis=2) > PAPER * 1.02
    check("tone-mapped highlights use the range above paper white", over.mean() > 0.0005,
          f"{over.mean() * 100:.3f}% of pixels, highest {n_hdr.max():.1f} nits")
    predicted = base * gain[:, :, None]
    follows = np.abs(n_hdr - predicted).max(axis=2) <= np.maximum(predicted.max(axis=2) * 0.04, code_step(n_sdr, gain)) + 1.0
    check("the scene follows the shoulder expansion", follows.mean() > 0.999,
          f"{follows.mean() * 100:.4f}% of pixels")
    check("no pixel falls below its SDR level", ((n_hdr - base).min(axis=2) >= -tolerance(base)).all(),
          f"lowest difference {(n_hdr - base).min():.2f} nits")

    # The HUD: the pixels that differ from the frame without it.
    a_sdr, a_hdr = pair("a_hud")
    a_base = sdr_nits(a_sdr)
    hud = np.abs(a_sdr - n_sdr).max(axis=2) > 6 / 255
    check("the HUD is on screen", hud.sum() > 500, f"{int(hud.sum())} pixels differ from the frame without it")
    # What a HUD pixel shows above its own SDR level may only be what the scene behind it showed.
    a_excess = (a_hdr - a_base).max(axis=2)
    n_excess = np.maximum((n_hdr - base).max(axis=2), 0)
    kept = a_excess[hud] <= n_excess[hud] + tolerance(a_base)[hud] + 1.0
    check("the HUD gains no light of its own", hud.any() and kept.all(),
          f"{kept.mean() * 100:.3f}% of HUD pixels; brightest presented {a_hdr.max(axis=2)[hud].max():.1f} nits")
    outside = np.abs(a_hdr - n_hdr).max(axis=2)[~hud] <= tolerance(n_hdr)[~hud] + 1.0
    check("outside the HUD the frame is the frame without it", outside.mean() > 0.999, f"{outside.mean() * 100:.3f}% of pixels")

    # No tone map: nothing to expand.
    b_sdr, b_hdr = pair("b_notonemap")
    b_within = np.abs(b_hdr - sdr_nits(b_sdr)).max(axis=2) <= tolerance(sdr_nits(b_sdr))
    check("without tone mapping the frame presents at SDR levels", b_hdr.max() <= PAPER * 1.02 and b_within.all(),
          f"highest {b_hdr.max():.1f} nits, {b_within.mean() * 100:.4f}% of pixels at their SDR level")

    # scRGB carries the picture HDR10 carries.
    c_sdr, c_hdr = pair("c_scrgb")
    c_gain = gain_of(c_sdr)
    c_predicted = sdr_nits(c_sdr) * c_gain[:, :, None]
    c_follows = np.abs(c_hdr - c_predicted).max(axis=2) <= np.maximum(c_predicted.max(axis=2) * 0.04, code_step(c_sdr, c_gain)) + 1.0
    check("scRGB follows the same expansion", c_follows.mean() > 0.999 and c_hdr.max() <= PEAK * 1.001,
          f"{c_follows.mean() * 100:.4f}% of pixels, highest {c_hdr.max():.1f} nits")

    # The calibration strip (captured in scRGB): the largest signal around the
    # peak setting, and paper white around mid grey.
    d_hdr = load_pfm(shots / "d_calibration.pfm")
    strip = int(SIZE[1] * 0.24)
    at = lambda u, v: float(d_hdr[int(v * strip), int(u * SIZE[0])].max())
    levels = {"peakField": at(0.05, 0.5), "peakPatch": at(0.25, 0.5), "paperField": at(0.55, 0.5), "paperPatch": at(0.75, 0.5)}
    check("the calibration strip shows the levels it names",
          abs(levels["peakField"] - 10000) < 50 and abs(levels["peakPatch"] - PEAK) < PEAK * 0.02
          and abs(levels["paperField"] - PAPER) < PAPER * 0.02 and abs(levels["paperPatch"] - PAPER * 0.2176) < 2.0,
          ", ".join(f"{key} {value:.1f}" for key, value in levels.items()))
    check("the calibration strip leaves the frame under it alone",
          (np.abs(d_hdr[strip + 4:] - c_hdr[strip + 4:]).max(axis=2) <= tolerance(c_hdr[strip + 4:]) + 1.0).mean() > 0.999,
          f"worst difference {np.abs(d_hdr[strip + 4:] - c_hdr[strip + 4:]).max():.1f} nits")

    # Dedicated calibration screen (r_hdrOutputCalibration 2, scRGB): peak clip,
    # paper white / mid-grey / shadow steps, linear ramp + paper-white tick,
    # constant-hue amber colour ramp, and pure SDR dock below uv.y >= 0.68.
    ds_sdr, ds_hdr = pair("d_cal_screen")
    pix = lambda u, v: ds_hdr[int(v * SIZE[1]), int(u * SIZE[0])]
    s_levels = {
        "peakField": float(pix(0.10, 0.16).max()),
        "peakEmblem": float(pix(0.26, 0.275).max()),
        "paperField": float(pix(0.58, 0.16).max()),
        "midGrey": float(pix(0.74, 0.244).max()),
        "shadow1": float(pix(0.62, 0.38).max()),
        "shadow2": float(pix(0.74, 0.38).max()),
        "shadow3": float(pix(0.86, 0.38).max()),
        "rampHigh": float(pix(0.93, 0.53).max()),
    }
    marker_u = 0.05 + 0.90 * (0.006 + 0.988 * (PAPER / PEAK))
    s_levels["rampTick"] = float(pix(marker_u, 0.53).max())
    amber_u = 0.05 + 0.90 * (0.006 + 0.988 * (0.75 + 0.25 * (0.02 + 0.96 * 0.85)))
    amber = pix(amber_u, 0.60)
    amber_ratio = float(amber[1] / max(amber[0], 1e-6))
    dock_y = int(0.68 * SIZE[1])
    dock_err = np.abs(ds_hdr[dock_y:] - sdr_nits(ds_sdr[dock_y:])).max(axis=2)
    check("the calibration screen shows exact peak, paper, shadow, ramp and hue levels",
          abs(s_levels["peakField"] - 10000) < 50 and abs(s_levels["peakEmblem"] - PEAK) < PEAK * 0.01
          and abs(s_levels["paperField"] - PAPER) < PAPER * 0.01
          and abs(s_levels["midGrey"] - PAPER * 0.2176) < 1.5
          and abs(s_levels["shadow1"] - PAPER * 0.005) < 0.25
          and abs(s_levels["shadow2"] - PAPER * 0.015) < 0.25
          and abs(s_levels["shadow3"] - PAPER * 0.04) < 0.25
          and s_levels["rampHigh"] > 0.95 * PEAK and s_levels["rampTick"] < 0.5
          and amber[0] > 0.7 * PEAK and abs(amber_ratio - 0.60) < 0.01 and amber[2] < 0.5,
          f"peakField={s_levels['peakField']:.0f} emblem={s_levels['peakEmblem']:.0f} paper={s_levels['paperField']:.0f} "
          f"mid={s_levels['midGrey']:.1f} shadows=({s_levels['shadow1']:.2f},{s_levels['shadow2']:.2f},{s_levels['shadow3']:.2f}) "
          f"rampHigh={s_levels['rampHigh']:.0f} tick={s_levels['rampTick']:.1f} amberG/R={amber_ratio:.3f}")
    check("the calibration screen dock stays strictly at SDR levels",
          float(ds_hdr[dock_y:].max()) <= PAPER * 1.005 and (dock_err <= tolerance(sdr_nits(ds_sdr[dock_y:]))).all(),
          f"dock max {float(ds_hdr[dock_y:].max()):.1f} nits, worst SDR diff {float(dock_err.max()):.2f} nits")

    # Piecewise sRGB SDR decode curve (r_hdrOutputSDRCurve 1, scRGB).
    srgb_sdr, srgb_hdr = pair("e_srgb")
    srgb_gain = gain_of(srgb_sdr, piecewise_srgb=True)
    srgb_pred = sdr_nits(srgb_sdr, piecewise_srgb=True) * srgb_gain[:, :, None]
    srgb_ok = np.abs(srgb_hdr - srgb_pred).max(axis=2) <= np.maximum(srgb_pred.max(axis=2) * 0.04, code_step(srgb_sdr, srgb_gain)) + 1.0
    check("piecewise sRGB curve decodes SDR and expands highlights accurately",
          srgb_ok.mean() > 0.999 and srgb_hdr.max() <= PEAK * 1.001,
          f"{srgb_ok.mean() * 100:.4f}% of pixels, highest {srgb_hdr.max():.1f} nits")

    # r_brightness 1.3 and r_gamma 1.2 map the composition once; the gain still comes from the tone curve.
    e_sdr, e_hdr = pair("e_mapped")
    mapped = np.power(np.clip(n_sdr * 1.3, 0, 1), 1 / 1.2)
    drift = np.abs(e_sdr - mapped).max(axis=2) <= 2.5 / 255
    check("the composition carries r_brightness and r_gamma", drift.mean() > 0.995,
          f"{drift.mean() * 100:.3f}% of pixels within two levels of the mapped frame")
    e_predicted = np.minimum(sdr_nits(e_sdr) * gain[:, :, None], PEAK)
    e_follows = np.abs(e_hdr - e_predicted).max(axis=2) <= np.maximum(e_predicted.max(axis=2) * 0.06, code_step(n_sdr, gain) * 2) + 1.5
    check("a mapped frame keeps the tone curve's gain", e_follows.mean() > 0.995, f"{e_follows.mean() * 100:.3f}% of pixels")

    # Captures: the screenshot with HDR output on is the composition, and the screenshot with it off.
    on, off = load_tga(shots / "a_static.tga"), load_tga(shots / "f_sdr.tga")
    check("a screenshot is the SDR composition", np.array_equal(on, n_sdr),
          f"{int((np.abs(on - n_sdr).max(axis=2) > 0).sum())} pixels differ from the capture's composition")
    check("screenshots are the same with HDR output on and off", np.array_equal(on, off),
          f"{int((np.abs(on - off).max(axis=2) > 0).sum())} pixels differ")
    refused = load_tga(shots / "g_refused.tga")
    check("a refused HDR swapchain keeps presenting the SDR frame", np.array_equal(refused, off),
          f"{int((np.abs(refused - off).max(axis=2) > 0).sum())} pixels differ from the SDR screenshot")
    return checks, failures


def output_state(log: str, name: str) -> dict:
    text = log.split(f"HDR_OUTPUT_{name}_BEGIN", 1)[-1].split(f"HDR_OUTPUT_{name}_END", 1)[0]
    state = re.search(r"Vulkan HDR output: requested=(\d) active=(\d) encoding=(\S+) reason=(.*?) format=(\d+) colorSpace=(\d+)", text)
    passes = re.search(r"Vulkan HDR output pass: frames=(\d+) sceneReferenceFrames=(\d+)", text)
    return {"requested": int(state[1]), "active": int(state[2]), "encoding": state[3], "reason": state[4],
            "frames": int(passes[1]) if passes else 0, "sceneReferenceFrames": int(passes[2]) if passes else 0} if state else {}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime-dir", type=Path, default=ROOT / ".install")
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--basepath", type=Path, required=True)
    parser.add_argument("--device", type=str, default=None, help="optional r_vkDevice index (e.g. 0 or 2)")
    args = parser.parse_args()
    runtime = gameplay.validate_runtime_dir(args.runtime_dir, ROOT)
    output, basepath = args.output_dir.resolve(), args.basepath.resolve()
    if not (basepath / "q4base").is_dir() or output == runtime or runtime in output.parents:
        parser.error("installed Quake 4 assets and an evidence directory outside the runtime are required")
    output.mkdir(parents=True, exist_ok=False)
    save = output / "savepath"
    game = save / "baseoq4"
    (game / "screenshots").mkdir(parents=True)
    case_id = "hdr-output"
    settings = {
        "r_renderApi": "vulkan", "r_vkValidation": "1",
        "r_hiddenWindow": "1", "in_mouse": "0", "in_joystick": "0", "s_noSound": "1",
        "r_mode": "-1", "r_windowWidth": str(SIZE[0]), "r_windowHeight": str(SIZE[1]),
        "r_customWidth": str(SIZE[0]), "r_customHeight": str(SIZE[1]), "r_multiSamples": "0",
        "r_swapInterval": "0", "com_maxFps": "60", "ui_autoJoin": "1",
        # The whole path on any machine: a hidden window encodes for the
        # requested format whatever its surface lists.
        "r_hdrOutput": "2", "r_hdrOutputFormat": "0", "r_hdrOutputPeak": str(int(PEAK)),
        "r_hdrOutputPaperWhite": str(int(PAPER)), "r_hdrOutputSDRCurve": "0", "r_hdrOutputCalibration": "0",
        "r_hdrToneMap": "1", "r_hdrSceneTarget": "1", "r_hdrAutoExposure": "0", "r_hdrExposure": "1",
        "r_brightness": "1", "r_gamma": "1", "r_temporalAA": "0", "r_screenFraction": "100",
        "com_skipLoadingContinue": "1", "g_autoSkipCinematics": "1",
        "g_autoExecAfterMapLoad": "hdroutput.cfg", "g_autoExecAfterMapLoadDelayMs": "1000",
        "si_gameType": "singleplayer",
        # A frozen frame must repeat exactly: the view weapon animates on real time.
        "ui_showGun": "0", "g_showHud": "1",
    }
    if args.device is not None:
        settings["r_vkDevice"] = str(args.device)
    launch = matrix.common_args(runtime, case_id, str(basepath), save, False)
    for name, value in settings.items():
        launch += ["+set", name, value]
    launch += ["+map", MAP]
    if sum(s.startswith("+") for s in launch) > matrix.ENGINE_MAX_STARTUP_COMMANDS:
        raise ValueError("HDR output exceeds the engine startup command limit")
    (game / "hdroutput.cfg").write_text("\n".join(COMMANDS) + "\n", encoding="utf-8")
    before = gameplay.collect_runtime_files(runtime)
    exit_code, timeout, elapsed = gameplay.launch_and_wait(matrix.find_client_executable(runtime), launch,
        runtime, output / "stdout.txt", output / "stderr.txt", 420)
    after = gameplay.collect_runtime_files(runtime)
    log_path = matrix.find_log(save, "openq4_validation_" + case_id + ".log")
    log = log_path.read_text(encoding="utf-8", errors="replace") if log_path else ""
    warnings = matrix.count_warning_signatures(log)
    _, failures = matrix.evaluate_checks(log, [
        ["Renderer API: vulkan (module)"], [f"maps/{MAP}.map"],
        ["AutoExecAfterMapLoad: executed hdroutput.cfg"], ["idRenderSystem::Shutdown()"],
        ["Vulkan: validation enabled (VK_LAYER_KHRONOS_validation, debug messenger active)"]], warnings)
    states = {name: output_state(log, name) for name in ("HDR10", "SCRGB", "OFF", "REFUSED", "RETRIED", "RESTARTED")}
    for name, encoding in (("HDR10", "HDR10"), ("SCRGB", "scRGB")):
        state = states[name]
        if not state or state["active"] != 1 or state["encoding"] != encoding or state["sceneReferenceFrames"] < 1:
            failures.append(f"{encoding} output was not active with a scene reference: {state}")
    if not states["OFF"] or states["OFF"]["active"] != 0 or states["OFF"]["encoding"] != "SDR":
        failures.append(f"r_hdrOutput 0 did not return to SDR output: {states['OFF']}")
    refused = states["REFUSED"]
    if not refused or refused["active"] != 0 or refused["reason"] != "the composition images could not be created":
        failures.append(f"a refused HDR swapchain did not fall back to SDR with its reason: {refused}")
    if not states["RETRIED"] or states["RETRIED"]["active"] != 1:
        failures.append(f"a changed request was not tried afresh after a refusal: {states['RETRIED']}")
    if not states["RESTARTED"] or states["RESTARTED"]["active"] != 1 or states["RESTARTED"]["encoding"] != "HDR10":
        failures.append(f"vid_restart did not recover active HDR10 output: {states['RESTARTED']}")
    checks = []
    try:
        for name in CAPTURES:
            if f"Wrote screenshots/{name}.pfm" not in log:
                raise ValueError(f"{name}: no HDR output capture was written")
        checks, measured = analyze(game / "screenshots")
        failures += measured
    except (OSError, ValueError) as exc:
        failures.append(f"invalid engine capture: {exc}")
    if exit_code != 0 or timeout:
        failures.append(f"process failure: exit={exit_code} timeout={timeout}")
    if before != after:
        failures.append("runtime files changed during the run")
    report = {"status": "fail" if failures else "pass", "runtime": str(runtime), "map": MAP,
              "harnessSHA256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
              "paperWhiteNits": PAPER, "peakNits": PEAK, "exitCode": exit_code, "timedOut": timeout,
              "elapsedSeconds": elapsed, "log": str(log_path), "warnings": warnings, "outputStates": states,
              "checks": checks, "failures": failures, "runtimeUnchanged": before == after,
              "scope": "The output transform on a hidden window's stand-in images; not a physical HDR display, "
                       "an HDR swapchain's presentation, or operating-system HDR switching."}
    (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"HDR output: {report['status']}", flush=True)
    for entry in checks:
        print(f"  {'pass' if entry['passed'] else 'FAIL'} {entry['name']}: {entry['detail']}", flush=True)
    for failure in failures:
        print("  " + failure, flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
