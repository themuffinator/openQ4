#!/usr/bin/env python3
"""REN-17 validation: blue-noise Vogel-disk shadow PCF on OpenGL and Vulkan.

Launches the staged client from .install/ into stock Quake 4 maps with isolated
fs_savepath directories under .tmp/, verifies:
  1. Exact byte-identical rollback when switching back to existing default modes
     (0 changed pixels on both OpenGL and Vulkan).
  2. Point-light Vogel-disk PCF (r_shadowMapPointFilterMode 2) at 5 and 9 taps
     against Fixed (0) and Rotated Poisson (1) on game/airdefense2.
  3. Projected-light Vogel-disk PCF (r_shadowMapFilterMode 3) at 5 and 9 taps
     against Fixed (0), Rotated Poisson (1), and PCSS-lite (2) on game/airdefense1.
  4. Static spatial determinism with TAA off (r_temporalAA 0, 0 changed pixels
     across separate frames) and live temporal rotation with TAA on
     (r_temporalAA 1, verified via rendererTemporalPresentationStatus).
  5. Zero Vulkan validation errors (r_vkValidation 1) and zero GL/shader errors.
  6. Clean GPU frame-time comparison (r_vkValidation 0) via rendererBenchmarkCapture.
  7. Optional labeled side-by-side PNG visual comparison sheets (full + 3x crop).
"""

from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys

try:
    from PIL import Image, ImageDraw
except ImportError:
    Image = None
    ImageDraw = None


ROOT = Path(__file__).resolve().parents[2]

AIRDEFENSE1_VIEW = "10200 -6800 40 0 170 0"

FAILURE_TOKENS = (
    "required shadow resource unavailable",
    "result=render-fail",
    "result=mask-fail",
    "VUID-",
    "Validation Error",
    "Unknown command",
    "screenshot: bad dimensions",
    "tracked texture unit",
    "invalid tracked texture unit",
    "frame geometry ring overflow",
    "self-test FAILED",
    "self-test failed",
    "failed to resume the main rendering scope",
    "GL_INVALID_",
    "shader compile",
    "program link",
)


def arg_value(args: list[str], key: str) -> str | None:
    return args[args.index(key) + 1] if key in args else None


def set_cvar(args: list[str], key: str, value: object) -> None:
    if key in args:
        args[args.index(key) + 1] = str(value)
    else:
        args[:0] = ["+set", key, str(value)]


def load_base_launch_args(map_name: str) -> list[str]:
    configs = json.loads((ROOT / ".vscode/launch.json").read_text(encoding="utf-8"))["configurations"]
    qualified = f"game/{map_name}"
    source = next(
        c for c in configs
        if arg_value(c.get("args", []), "+map") == qualified
        and arg_value(c.get("args", []), "r_renderApi") == "gl"
    )
    return [a.replace("${workspaceFolder}", str(ROOT)) for a in source["args"]]


def run_client(
    binary: Path,
    map_name: str,
    api: str,
    save_dir: Path,
    cfg_lines: list[str],
    *,
    vk_validation: int = 1,
    width: int = 960,
    height: int = 540,
    hidden: bool = True,
    extra_cvars: dict[str, object] | None = None,
    timeout: int = 180,
) -> tuple[int | str, str]:
    save_dir = save_dir.resolve()
    cfg_path = save_dir / "baseoq4" / "ren17.cfg"
    cfg_path.parent.mkdir(parents=True, exist_ok=True)
    cfg_path.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    args = load_base_launch_args(map_name)
    defaults: dict[str, object] = {
        "fs_savepath": save_dir,
        "fs_devpath": save_dir,
        "logFile": 2,
        "logFileName": "logs/ren17.log",
        "r_renderApi": api,
        "r_vkValidation": vk_validation,
        "r_fullscreen": 0,
        "r_fullscreenDesktop": 0,
        "r_borderless": 0,
        "r_borderlessDefaultMigrated": 1,
        "r_mode": -1,
        "r_customWidth": width,
        "r_customHeight": height,
        "r_windowWidth": width,
        "r_windowHeight": height,
        "in_mouse": 0,
        "in_nograb": 1,
        "win_allowMultipleInstances": 1,
        "com_skipLoadingContinue": 1,
        "com_allowConsole": 1,
        "com_maxfps": 120,
        "r_swapInterval": 0,
        "g_stopTime": 0,
        "g_autoScreenshot": 0,
        "g_autoSkipCinematics": 1,
        "r_shadows": 1,
        "r_useShadowMap": 1,
        "r_shadowMapPointLights": 1,
        "r_shadowMapCSM": 1,
        "r_shadowMapCacheCSM": 1,
        "r_shadowMapStaticCache": 1,
        "r_shadowMapMaxUpdatesPerView": 0,
        "r_shadowMapReport": 2,
        "r_rendererGpuTimers": 1,
        "r_multiSamples": 0,
        "r_temporalAA": 0,
        "sv_cheats": 1,
        "g_dynamicLightShadows": 1,
        "s_constantAmplitude": 1,
        # No audio device. The sound-reactive (*_snd) light shaders still
        # render: the emitter returns s_constantAmplitude before it reads
        # any channel, so they hold the same level as with sound on.
        "s_noSound": 1,
    }
    if extra_cvars:
        defaults.update(extra_cvars)
    for key, val in defaults.items():
        set_cvar(args, key, val)
    if hidden:
        set_cvar(args, "r_hiddenWindow", 1)
    args += ["+exec", "ren17.cfg"]

    runtime = binary.resolve().parent
    with (save_dir / "stdout.txt").open("w") as stdout, (save_dir / "stderr.txt").open("w") as stderr:
        proc = subprocess.Popen(
            [str(binary.resolve()), *args],
            cwd=str(runtime),
            stdout=stdout,
            stderr=stderr,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
        try:
            code: int | str = proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            code = "timeout"

    log_path = save_dir / "baseoq4" / "logs" / "ren17.log"
    text = re.sub(r"\^\d", "", log_path.read_text(errors="replace")) if log_path.exists() else ""
    return code, text


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_rgb_image(path: Path):
    if Image is None:
        raise RuntimeError("Pillow is required for image analysis")
    return Image.open(path).convert("RGB")


def diff_images(path_a: Path, path_b: Path) -> dict:
    img_a = load_rgb_image(path_a)
    img_b = load_rgb_image(path_b)
    if img_a.size != img_b.size:
        raise AssertionError(f"Image size mismatch: {path_a.name} {img_a.size} vs {path_b.name} {img_b.size}")
    bytes_a = img_a.tobytes()
    bytes_b = img_b.tobytes()
    total_pixels = img_a.width * img_a.height
    changed = 0
    max_channel_delta = 0
    sum_abs = 0
    min_x, min_y = img_a.width, img_a.height
    max_x, max_y = -1, -1
    w = img_a.width
    for idx in range(total_pixels):
        off = idx * 3
        dr = abs(bytes_a[off] - bytes_b[off])
        dg = abs(bytes_a[off + 1] - bytes_b[off + 1])
        db = abs(bytes_a[off + 2] - bytes_b[off + 2])
        m = max(dr, dg, db)
        if m > 0:
            changed += 1
            if m > max_channel_delta:
                max_channel_delta = m
            sum_abs += dr + dg + db
            x = idx % w
            y = idx // w
            if x < min_x:
                min_x = x
            if x > max_x:
                max_x = x
            if y < min_y:
                min_y = y
            if y > max_y:
                max_y = y
    bbox = [min_x, min_y, max_x, max_y] if changed > 0 else None
    return {
        "changed_pixels": changed,
        "changed_ratio": changed / float(total_pixels),
        "max_channel_delta": max_channel_delta,
        "mean_abs_delta": sum_abs / float(total_pixels * 3),
        "changed_bbox": bbox,
        "sha_match": sha256_file(path_a) == sha256_file(path_b),
    }


def penumbra_banding_metrics(path: Path, ref_path_a: Path, ref_path_b: Path) -> dict:
    """Measure luminance distribution & banding on pixels where shadow filtering differs."""
    img = load_rgb_image(path)
    img_a = load_rgb_image(ref_path_a)
    img_b = load_rgb_image(ref_path_b)
    w, h = img.size
    buf = img.tobytes()
    ba = img_a.tobytes()
    bb = img_b.tobytes()

    # Build mask of shadow-edge pixels where any mode comparison differed by >= 2 levels.
    mask = bytearray(w * h)
    lum = [0.0] * (w * h)
    for i in range(w * h):
        o = i * 3
        lum[i] = 0.299 * buf[o] + 0.587 * buf[o + 1] + 0.114 * buf[o + 2]
        if max(abs(ba[o] - bb[o]), abs(ba[o + 1] - bb[o + 1]), abs(ba[o + 2] - bb[o + 2])) >= 2:
            mask[i] = 1

    # On penumbra pixels, measure:
    # - unique quantized luminance levels in 8x8 local neighborhoods (higher = less flat-step banding)
    # - local 3x3 high-frequency Laplacian roughness (grain metric)
    # - low-frequency 5x5 local mean discrepancy against 3x3 mean (clumping/low-freq noise)
    n_mask = sum(mask)
    if n_mask == 0:
        return {"penumbra_pixels": 0, "laplacian_rms": 0.0, "distinct_levels_per_8x8": 0.0}

    lap_sq_sum = 0.0
    lap_count = 0
    for y in range(1, h - 1):
        row = y * w
        for x in range(1, w - 1):
            idx = row + x
            if not mask[idx]:
                continue
            center = lum[idx]
            avg4 = 0.25 * (lum[idx - 1] + lum[idx + 1] + lum[idx - w] + lum[idx + w])
            diff = center - avg4
            lap_sq_sum += diff * diff
            lap_count += 1

    # Count distinct luminance levels in active 8x8 blocks (step-banding indicator)
    distinct_sum = 0
    block_count = 0
    for by in range(0, h - 7, 8):
        for bx in range(0, w - 7, 8):
            vals = set()
            active = 0
            for dy in range(8):
                base = (by + dy) * w + bx
                for dx in range(8):
                    idx = base + dx
                    if mask[idx]:
                        active += 1
                        vals.add(int(round(lum[idx])))
            if active >= 16:
                distinct_sum += len(vals)
                block_count += 1

    return {
        "penumbra_pixels": n_mask,
        "laplacian_rms": math.sqrt(lap_sq_sum / max(lap_count, 1)),
        "distinct_levels_per_8x8": distinct_sum / float(max(block_count, 1)),
    }


def find_best_crop_box(path_a: Path, path_b: Path, crop_w: int = 240, crop_h: int = 160) -> tuple[int, int, int, int]:
    """Locate the crop window with the densest shadow-edge delta between two modes."""
    img_a = load_rgb_image(path_a)
    img_b = load_rgb_image(path_b)
    w, h = img_a.size
    ba = img_a.tobytes()
    bb = img_b.tobytes()

    # Accumulate per-16x16-tile diff energy to pick the sharpest penumbra region.
    step = 16
    tw = w // step
    th = h // step
    grid = [[0] * tw for _ in range(th)]
    for y in range(h):
        ty = min(y // step, th - 1)
        row = y * w
        for x in range(w):
            tx = min(x // step, tw - 1)
            o = (row + x) * 3
            d = max(abs(ba[o] - bb[o]), abs(ba[o + 1] - bb[o + 1]), abs(ba[o + 2] - bb[o + 2]))
            if d >= 2:
                grid[ty][tx] += d

    cw = max(1, crop_w // step)
    ch = max(1, crop_h // step)
    best_score = -1
    best_tx, best_ty = 0, 0
    for ty in range(max(1, th - ch + 1)):
        for tx in range(max(1, tw - cw + 1)):
            score = 0
            for dy in range(ch):
                score += sum(grid[ty + dy][tx : tx + cw])
            if score > best_score:
                best_score = score
                best_tx, best_ty = tx, ty

    x0 = min(best_tx * step, w - crop_w)
    y0 = min(best_ty * step, h - crop_h)
    return (x0, y0, x0 + crop_w, y0 + crop_h)


def build_comparison_sheet(
    panels: list[tuple[str, Path]],
    out_png: Path,
    crop_box: tuple[int, int, int, int],
    title: str,
) -> None:
    """Create a labeled 2-row comparison PNG: full frame (top) + 3x zoomed crop (bottom)."""
    if Image is None:
        return
    imgs = [load_rgb_image(p) for _, p in panels]
    n = len(imgs)
    full_w, full_h = 480, 270
    crop_w, crop_h = 480, 320
    pad = 10
    header_h = 34
    label_h = 24

    total_w = pad + n * (full_w + pad)
    total_h = header_h + label_h + full_h + pad + label_h + crop_h + pad
    canvas = Image.new("RGB", (total_w, total_h), (18, 20, 24))
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, 10), title, fill=(235, 240, 248))

    cx0, cy0, cx1, cy1 = crop_box
    src_w, src_h = imgs[0].size
    rx0 = int(cx0 * full_w / src_w)
    ry0 = int(cy0 * full_h / src_h)
    rx1 = int(cx1 * full_w / src_w)
    ry1 = int(cy1 * full_h / src_h)

    for i, ((label, _), img) in enumerate(zip(panels, imgs)):
        x = pad + i * (full_w + pad)
        y_top = header_h + label_h
        draw.text((x + 4, header_h + 4), label, fill=(220, 232, 248))
        thumb = img.resize((full_w, full_h), Image.Resampling.BILINEAR)
        canvas.paste(thumb, (x, y_top))
        # Highlight zoomed penumbra region on full frame
        draw.rectangle([x + rx0, y_top + ry0, x + rx1, y_top + ry1], outline=(255, 205, 64), width=2)

        y_bot = y_top + full_h + pad + label_h
        draw.text((x + 4, y_top + full_h + pad + 4), f"3x Zoom ({cx0},{cy0})-({cx1},{cy1})", fill=(255, 215, 110))
        crop = img.crop(crop_box).resize((crop_w, crop_h), Image.Resampling.NEAREST)
        canvas.paste(crop, (x, y_bot))

    out_png.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_png)


def check_log_clean(log_text: str, api: str) -> list[str]:
    failures = []
    expected = f"Renderer API: {api} (module)"
    if expected not in log_text:
        failures.append(f"Expected {expected!r} in log")
    for line in log_text.splitlines():
        if any(tok in line for tok in FAILURE_TOKENS):
            failures.append(line.strip())
    return list(dict.fromkeys(failures))


def parse_gpu_timings(log_text: str) -> dict[str, dict]:
    """Parse labeled OPENQ4_FRAME_TIMING_V1 microsecond markers from the log."""
    results: dict[str, dict] = {}
    current_label = None
    for line in log_text.splitlines():
        m_label = re.match(r"^REN17_BENCH_(\S+)$", line.strip())
        if m_label:
            current_label = m_label.group(1)
            continue
        if current_label and "OPENQ4_FRAME_TIMING_V1" in line:
            vals = dict(re.findall(r"(\w+)=([^\s]+)", line))
            if "gpuP50Us" in vals and "cpuP50Us" in vals:
                results[current_label] = {
                    "cpu_p50_us": int(vals["cpuP50Us"]),
                    "cpu_p95_us": int(vals["cpuP95Us"]),
                    "gpu_samples": int(vals.get("gpuSamples", "0")),
                    "gpu_p50_us": int(vals["gpuP50Us"]),
                    "gpu_p95_us": int(vals["gpuP95Us"]),
                    "gpu_p99_us": int(vals["gpuP99Us"]),
                }
                current_label = None
    return results


def parse_temporal_status(log_text: str) -> dict:
    info: dict = {}
    for line in log_text.splitlines():
        s = line.strip()
        if s.startswith("Temporal resolve:"):
            for key in ("history", "seeded", "capture", "spatial", "fallback"):
                m = re.search(rf"\b{key}=(\d+)", s)
                if m:
                    info[key] = int(m.group(1))
        elif s.startswith("Temporal presentation:"):
            m = re.search(r"taaRequested=(\d+)", s)
            if m:
                info["taaRequested"] = int(m.group(1))
            m2 = re.search(r"timing=(\d+)us", s)
            if m2:
                info["timing_us"] = int(m2.group(1))
    return info


def run_point_suite(binary: Path, api: str, out_dir: Path, showcase_dir: Path | None) -> dict:
    """Validate point-light Vogel-disk (r_shadowMapPointFilterMode 2) on game/airdefense2."""
    save = out_dir / f"point-{api}"
    cfg = [
        "wait 180",
        "god", "notarget", "g_showHud 0", "ui_showGun 0",
        "g_stopTime 1",
        "r_temporalAA 0",
        # 1) Cold default capture (point mode 0, 9 taps, stock radius 1.0)
        "r_shadowMapFilterMode 2",
        "r_shadowMapPointFilterMode 0",
        "r_shadowMapPointFilterTaps 9",
        "r_shadowMapPointFilterRadius 1.0",
        "wait 8",
        "screenshot screenshots/default_before.tga",
        "wait 3",
        # 2) Toggle Vogel-disk on at 9 taps
        "r_shadowMapPointFilterMode 2",
        "wait 6",
        "screenshot screenshots/default_vogel9.tga",
        "wait 3",
        # 3) Roll back to exact cold default
        "r_shadowMapPointFilterMode 0",
        "wait 6",
        "screenshot screenshots/default_after.tga",
        "wait 3",
        # 4) Soft-penumbra comparison (radius 2.25) at 5 taps and 9 taps
        "r_shadowMapPointFilterRadius 2.25",
        "r_shadowMapPointFilterTaps 5",
        "r_shadowMapPointFilterMode 0",
        "wait 5",
        "screenshot screenshots/pt_t5_m0_fixed.tga",
        "wait 3",
        "r_shadowMapPointFilterMode 1",
        "wait 5",
        "screenshot screenshots/pt_t5_m1_poisson.tga",
        "wait 3",
        "r_shadowMapPointFilterMode 2",
        "wait 5",
        "screenshot screenshots/pt_t5_m2_vogel.tga",
        "wait 5",
        "screenshot screenshots/pt_t5_m2_vogel_repeat.tga",
        "wait 3",
        "r_shadowMapPointFilterTaps 9",
        "r_shadowMapPointFilterMode 0",
        "wait 5",
        "screenshot screenshots/pt_t9_m0_fixed.tga",
        "wait 3",
        "r_shadowMapPointFilterMode 1",
        "wait 5",
        "screenshot screenshots/pt_t9_m1_poisson.tga",
        "wait 3",
        "r_shadowMapPointFilterMode 2",
        "wait 5",
        "screenshot screenshots/pt_t9_m2_vogel.tga",
        "wait 3",
        # 5) TAA temporal-rotation run (r_temporalAA 1)
        "r_temporalAA 1",
        "r_shadowMapPointFilterMode 2",
        "r_shadowMapPointFilterTaps 5",
        "wait 40",
        "rendererTemporalPresentationStatus",
        "wait 3",
        "quit",
    ]
    code, log = run_client(binary, "airdefense2", api, save, cfg, vk_validation=1)
    failures = check_log_clean(log, api)
    if code != 0:
        failures.append(f"Non-zero exit: {code}")

    ss = save / "baseoq4" / "screenshots"
    rollback = diff_images(ss / "default_before.tga", ss / "default_after.tga")
    if rollback["changed_pixels"] != 0:
        failures.append(f"Point rollback changed {rollback['changed_pixels']} pixels (expected 0)")

    static_det = diff_images(ss / "pt_t5_m2_vogel.tga", ss / "pt_t5_m2_vogel_repeat.tga")
    if static_det["changed_pixels"] != 0:
        failures.append(f"Point static Vogel non-deterministic with TAA off: {static_det['changed_pixels']} px")

    diff_t5_fixed = diff_images(ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m2_vogel.tga")
    diff_t5_poisson = diff_images(ss / "pt_t5_m1_poisson.tga", ss / "pt_t5_m2_vogel.tga")
    diff_t9_fixed = diff_images(ss / "pt_t9_m0_fixed.tga", ss / "pt_t9_m2_vogel.tga")
    diff_t9_poisson = diff_images(ss / "pt_t9_m1_poisson.tga", ss / "pt_t9_m2_vogel.tga")
    if diff_t5_fixed["changed_pixels"] == 0 or diff_t5_poisson["changed_pixels"] == 0:
        failures.append("Point 5-tap Vogel produced zero delta vs Fixed/Poisson")
    if diff_t9_fixed["changed_pixels"] == 0 or diff_t9_poisson["changed_pixels"] == 0:
        failures.append("Point 9-tap Vogel produced zero delta vs Fixed/Poisson")

    metrics_t5 = {
        "fixed": penumbra_banding_metrics(ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m2_vogel.tga"),
        "poisson": penumbra_banding_metrics(ss / "pt_t5_m1_poisson.tga", ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m2_vogel.tga"),
        "vogel": penumbra_banding_metrics(ss / "pt_t5_m2_vogel.tga", ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m2_vogel.tga"),
    }
    metrics_t9 = {
        "fixed": penumbra_banding_metrics(ss / "pt_t9_m0_fixed.tga", ss / "pt_t9_m0_fixed.tga", ss / "pt_t9_m2_vogel.tga"),
        "poisson": penumbra_banding_metrics(ss / "pt_t9_m1_poisson.tga", ss / "pt_t9_m0_fixed.tga", ss / "pt_t9_m2_vogel.tga"),
        "vogel": penumbra_banding_metrics(ss / "pt_t9_m2_vogel.tga", ss / "pt_t9_m0_fixed.tga", ss / "pt_t9_m2_vogel.tga"),
    }
    taa = parse_temporal_status(log)

    if showcase_dir is not None:
        crop = find_best_crop_box(ss / "pt_t5_m0_fixed.tga", ss / "pt_t5_m2_vogel.tga")
        build_comparison_sheet(
            [
                ("Point Mode 0: Fixed (5 taps)", ss / "pt_t5_m0_fixed.tga"),
                ("Point Mode 1: Rotated Poisson (5 taps)", ss / "pt_t5_m1_poisson.tga"),
                ("Point Mode 2: Blue-Noise Vogel-Disk (5 taps)", ss / "pt_t5_m2_vogel.tga"),
            ],
            showcase_dir / f"ren17_point_5tap_{api}.png",
            crop,
            f"REN-17 Point-Light Shadow PCF (5 taps, radius 2.25) - game/airdefense2 ({api.upper()})",
        )
        build_comparison_sheet(
            [
                ("Point Mode 0: Fixed (9 taps)", ss / "pt_t9_m0_fixed.tga"),
                ("Point Mode 1: Rotated Poisson (9 taps)", ss / "pt_t9_m1_poisson.tga"),
                ("Point Mode 2: Blue-Noise Vogel-Disk (9 taps)", ss / "pt_t9_m2_vogel.tga"),
            ],
            showcase_dir / f"ren17_point_9tap_{api}.png",
            crop,
            f"REN-17 Point-Light Shadow PCF (9 taps, radius 2.25) - game/airdefense2 ({api.upper()})",
        )

    return {
        "api": api,
        "scene": "game/airdefense2 (point-light)",
        "exit": code,
        "failures": failures,
        "rollback": rollback,
        "static_determinism": static_det,
        "diff_t5_fixed": diff_t5_fixed,
        "diff_t5_poisson": diff_t5_poisson,
        "diff_t9_fixed": diff_t9_fixed,
        "diff_t9_poisson": diff_t9_poisson,
        "metrics_t5": metrics_t5,
        "metrics_t9": metrics_t9,
        "taa_status": taa,
    }


def run_projected_suite(binary: Path, api: str, out_dir: Path, showcase_dir: Path | None) -> dict:
    """Validate projected/CSM Vogel-disk (r_shadowMapFilterMode 3) on game/airdefense1."""
    save = out_dir / f"projected-{api}"
    cfg = [
        "wait 180",
        "god", "notarget", "g_showHud 0", "ui_showGun 0",
        "noclip",
        f"setviewpos {AIRDEFENSE1_VIEW}",
        "wait 5",
        "g_stopTime 1",
        "r_temporalAA 0",
        # 1) Cold default capture (mode 2 PCSS, 9 taps)
        "r_shadowMapFilterMode 2",
        "r_shadowMapFilterTaps 9",
        "wait 8",
        "screenshot screenshots/default_before.tga",
        "wait 3",
        # 2) Toggle Vogel-disk on (mode 3)
        "r_shadowMapFilterMode 3",
        "wait 6",
        "screenshot screenshots/default_vogel9.tga",
        "wait 3",
        # 3) Roll back to exact cold default (mode 2)
        "r_shadowMapFilterMode 2",
        "wait 6",
        "screenshot screenshots/default_after.tga",
        "wait 3",
        # 4) Clear soft-edge comparison (distant filter scale 1.0, radius 2.5) at 5 and 9 taps
        "r_shadowMapDistantFilterScale 1.0",
        "r_shadowMapFilterRadius 2.5",
        "r_shadowMapFilterTaps 5",
        "r_shadowMapFilterMode 0",
        "wait 5",
        "screenshot screenshots/proj_t5_m0_fixed.tga",
        "wait 3",
        "r_shadowMapFilterMode 1",
        "wait 5",
        "screenshot screenshots/proj_t5_m1_poisson.tga",
        "wait 3",
        "r_shadowMapFilterMode 3",
        "wait 5",
        "screenshot screenshots/proj_t5_m3_vogel.tga",
        "wait 5",
        "screenshot screenshots/proj_t5_m3_vogel_repeat.tga",
        "wait 3",
        "r_shadowMapFilterTaps 9",
        "r_shadowMapFilterMode 0",
        "wait 5",
        "screenshot screenshots/proj_t9_m0_fixed.tga",
        "wait 3",
        "r_shadowMapFilterMode 1",
        "wait 5",
        "screenshot screenshots/proj_t9_m1_poisson.tga",
        "wait 3",
        "r_shadowMapFilterMode 2",
        "wait 5",
        "screenshot screenshots/proj_t9_m2_pcss.tga",
        "wait 3",
        "r_shadowMapFilterMode 3",
        "wait 5",
        "screenshot screenshots/proj_t9_m3_vogel.tga",
        "wait 3",
        # 5) TAA temporal-rotation run (r_temporalAA 1)
        "r_temporalAA 1",
        "r_shadowMapFilterMode 3",
        "r_shadowMapFilterTaps 5",
        "wait 40",
        "rendererTemporalPresentationStatus",
        "wait 3",
        "quit",
    ]
    code, log = run_client(binary, "airdefense1", api, save, cfg, vk_validation=1)
    failures = check_log_clean(log, api)
    if code != 0:
        failures.append(f"Non-zero exit: {code}")

    ss = save / "baseoq4" / "screenshots"
    rollback = diff_images(ss / "default_before.tga", ss / "default_after.tga")
    if rollback["changed_pixels"] != 0:
        failures.append(f"Projected rollback changed {rollback['changed_pixels']} pixels (expected 0)")

    static_det = diff_images(ss / "proj_t5_m3_vogel.tga", ss / "proj_t5_m3_vogel_repeat.tga")
    if static_det["changed_pixels"] != 0:
        failures.append(f"Projected static Vogel non-deterministic with TAA off: {static_det['changed_pixels']} px")

    diff_t5_fixed = diff_images(ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m3_vogel.tga")
    diff_t5_poisson = diff_images(ss / "proj_t5_m1_poisson.tga", ss / "proj_t5_m3_vogel.tga")
    diff_t9_fixed = diff_images(ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m3_vogel.tga")
    diff_t9_poisson = diff_images(ss / "proj_t9_m1_poisson.tga", ss / "proj_t9_m3_vogel.tga")
    diff_t9_pcss = diff_images(ss / "proj_t9_m2_pcss.tga", ss / "proj_t9_m3_vogel.tga")
    if diff_t5_fixed["changed_pixels"] == 0 or diff_t5_poisson["changed_pixels"] == 0:
        failures.append("Projected 5-tap Vogel produced zero delta vs Fixed/Poisson")
    if diff_t9_fixed["changed_pixels"] == 0 or diff_t9_poisson["changed_pixels"] == 0 or diff_t9_pcss["changed_pixels"] == 0:
        failures.append("Projected 9-tap Vogel produced zero delta vs Fixed/Poisson/PCSS")

    metrics_t5 = {
        "fixed": penumbra_banding_metrics(ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m3_vogel.tga"),
        "poisson": penumbra_banding_metrics(ss / "proj_t5_m1_poisson.tga", ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m3_vogel.tga"),
        "vogel": penumbra_banding_metrics(ss / "proj_t5_m3_vogel.tga", ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m3_vogel.tga"),
    }
    metrics_t9 = {
        "fixed": penumbra_banding_metrics(ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m3_vogel.tga"),
        "poisson": penumbra_banding_metrics(ss / "proj_t9_m1_poisson.tga", ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m3_vogel.tga"),
        "pcss": penumbra_banding_metrics(ss / "proj_t9_m2_pcss.tga", ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m3_vogel.tga"),
        "vogel": penumbra_banding_metrics(ss / "proj_t9_m3_vogel.tga", ss / "proj_t9_m0_fixed.tga", ss / "proj_t9_m3_vogel.tga"),
    }
    taa = parse_temporal_status(log)

    if showcase_dir is not None:
        crop = find_best_crop_box(ss / "proj_t5_m0_fixed.tga", ss / "proj_t5_m3_vogel.tga")
        build_comparison_sheet(
            [
                ("Projected Mode 0: Fixed (5 taps)", ss / "proj_t5_m0_fixed.tga"),
                ("Projected Mode 1: Rotated Poisson (5 taps)", ss / "proj_t5_m1_poisson.tga"),
                ("Projected Mode 3: Blue-Noise Vogel-Disk (5 taps)", ss / "proj_t5_m3_vogel.tga"),
            ],
            showcase_dir / f"ren17_projected_5tap_{api}.png",
            crop,
            f"REN-17 Projected/CSM Shadow PCF (5 taps, radius 2.5) - game/airdefense1 ({api.upper()})",
        )
        build_comparison_sheet(
            [
                ("Projected Mode 0: Fixed (9 taps)", ss / "proj_t9_m0_fixed.tga"),
                ("Projected Mode 1: Rotated Poisson (9 taps)", ss / "proj_t9_m1_poisson.tga"),
                ("Projected Mode 3: Blue-Noise Vogel-Disk (9 taps)", ss / "proj_t9_m3_vogel.tga"),
            ],
            showcase_dir / f"ren17_projected_9tap_{api}.png",
            crop,
            f"REN-17 Projected/CSM Shadow PCF (9 taps, radius 2.5) - game/airdefense1 ({api.upper()})",
        )

    return {
        "api": api,
        "scene": "game/airdefense1 (projected/CSM)",
        "exit": code,
        "failures": failures,
        "rollback": rollback,
        "static_determinism": static_det,
        "diff_t5_fixed": diff_t5_fixed,
        "diff_t5_poisson": diff_t5_poisson,
        "diff_t9_fixed": diff_t9_fixed,
        "diff_t9_poisson": diff_t9_poisson,
        "diff_t9_pcss": diff_t9_pcss,
        "metrics_t5": metrics_t5,
        "metrics_t9": metrics_t9,
        "taa_status": taa,
    }


def run_spotlight_suite(binary: Path, api: str, out_dir: Path, showcase_dir: Path | None) -> dict:
    """Bright indoor spotlight (projected shadow map) comparison on game/airdefense2."""
    save = out_dir / f"spotlight-{api}"
    cfg = [
        "wait 180",
        "god", "notarget", "g_showHud 0", "ui_showGun 0",
        "testFlashlight 1",
        "wait 20",
        "g_stopTime 1",
        "r_temporalAA 0",
        "r_shadowMapProjectedCSM 0",
        "r_shadowMapFilterRadius 3.0",
        "r_shadowMapFilterTaps 5",
        "r_shadowMapFilterMode 0",
        "wait 5",
        "screenshot screenshots/spot_t5_m0_fixed.tga",
        "wait 3",
        "r_shadowMapFilterMode 1",
        "wait 5",
        "screenshot screenshots/spot_t5_m1_poisson.tga",
        "wait 3",
        "r_shadowMapFilterMode 3",
        "wait 5",
        "screenshot screenshots/spot_t5_m3_vogel.tga",
        "wait 3",
        "r_shadowMapFilterTaps 9",
        "r_shadowMapFilterMode 0",
        "wait 5",
        "screenshot screenshots/spot_t9_m0_fixed.tga",
        "wait 3",
        "r_shadowMapFilterMode 1",
        "wait 5",
        "screenshot screenshots/spot_t9_m1_poisson.tga",
        "wait 3",
        "r_shadowMapFilterMode 3",
        "wait 5",
        "screenshot screenshots/spot_t9_m3_vogel.tga",
        "wait 3",
        "quit",
    ]
    code, log = run_client(binary, "airdefense2", api, save, cfg, vk_validation=1)
    failures = check_log_clean(log, api)
    if code != 0:
        failures.append(f"Non-zero exit: {code}")
    ss = save / "baseoq4" / "screenshots"
    diff_t5 = diff_images(ss / "spot_t5_m0_fixed.tga", ss / "spot_t5_m3_vogel.tga")
    diff_t9 = diff_images(ss / "spot_t9_m0_fixed.tga", ss / "spot_t9_m3_vogel.tga")
    if diff_t5["changed_pixels"] == 0 or diff_t9["changed_pixels"] == 0:
        failures.append("Spotlight Vogel-disk produced zero delta vs Fixed")
    if showcase_dir is not None:
        crop = find_best_crop_box(ss / "spot_t5_m0_fixed.tga", ss / "spot_t5_m3_vogel.tga")
        build_comparison_sheet(
            [
                ("Projected Mode 0: Fixed (5 taps)", ss / "spot_t5_m0_fixed.tga"),
                ("Projected Mode 1: Rotated Poisson (5 taps)", ss / "spot_t5_m1_poisson.tga"),
                ("Projected Mode 3: Blue-Noise Vogel-Disk (5 taps)", ss / "spot_t5_m3_vogel.tga"),
            ],
            showcase_dir / f"ren17_spotlight_5tap_{api}.png",
            crop,
            f"REN-17 Projected Spotlight Shadow PCF (5 taps, radius 3.0) - game/airdefense2 ({api.upper()})",
        )
        build_comparison_sheet(
            [
                ("Projected Mode 0: Fixed (9 taps)", ss / "spot_t9_m0_fixed.tga"),
                ("Projected Mode 1: Rotated Poisson (9 taps)", ss / "spot_t9_m1_poisson.tga"),
                ("Projected Mode 3: Blue-Noise Vogel-Disk (9 taps)", ss / "spot_t9_m3_vogel.tga"),
            ],
            showcase_dir / f"ren17_spotlight_9tap_{api}.png",
            crop,
            f"REN-17 Projected Spotlight Shadow PCF (9 taps, radius 3.0) - game/airdefense2 ({api.upper()})",
        )
    return {
        "api": api,
        "scene": "game/airdefense2 (projected spotlight)",
        "exit": code,
        "failures": failures,
        "diff_t5_fixed": diff_t5,
        "diff_t9_fixed": diff_t9,
    }


def run_taa_suite(binary: Path, api: str, out_dir: Path) -> dict:
    """Verify live REN-04 TAA history resolves cleanly with REN-17 temporal blue-noise rotation."""
    save = out_dir / f"taa-{api}"
    cfg = [
        "god", "notarget", "g_showHud 0", "ui_showGun 0",
        "r_temporalAA 1",
        "r_motionBlur 0",
        "r_shadowMapFilterMode 3",
        "r_shadowMapPointFilterMode 2",
        "r_shadowMapFilterTaps 5",
        "r_shadowMapPointFilterTaps 5",
        "wait 90",
        "rendererTemporalPresentationStatus reset",
        "wait 90",
        "rendererTemporalPresentationStatus",
        "wait 3",
        "quit",
    ]
    code, log = run_client(
        binary,
        "airdefense1",
        api,
        save,
        cfg,
        vk_validation=1,
        extra_cvars={"r_temporalAA": 1, "r_multiSamples": 2, "r_motionBlur": 0},
    )
    failures = check_log_clean(log, api)
    if code != 0:
        failures.append(f"Non-zero exit: {code}")
    taa = parse_temporal_status(log)
    if taa.get("history", 0) < 30:
        failures.append(f"Expected live TAA history resolves >= 30, got {taa}")
    if taa.get("fallback", 0) != 0:
        failures.append(f"Expected 0 TAA fallbacks with REN-17 Vogel-disk, got {taa}")
    return {"api": api, "scene": "game/airdefense1 (TAA temporal rotation)", "exit": code, "failures": failures, "taa_status": taa}


def run_perf_suite(binary: Path, api: str, out_dir: Path) -> dict:
    """Measure clean GPU frame time (r_vkValidation 0, r_rendererMetrics 1) for point + projected modes."""
    perf: dict = {"api": api}
    for label, map_name, setup, cases in (
        (
            "point",
            "airdefense2",
            ["wait 120", "god", "notarget", "g_showHud 0", "ui_showGun 0", "g_stopTime 1", "r_temporalAA 0", "r_shadowMapPointFilterRadius 2.0"],
            [
                ("PT_T5_M0_FIXED", ["r_shadowMapPointFilterTaps 5", "r_shadowMapPointFilterMode 0"]),
                ("PT_T5_M1_POISSON", ["r_shadowMapPointFilterTaps 5", "r_shadowMapPointFilterMode 1"]),
                ("PT_T5_M2_VOGEL", ["r_shadowMapPointFilterTaps 5", "r_shadowMapPointFilterMode 2"]),
                ("PT_T9_M0_FIXED", ["r_shadowMapPointFilterTaps 9", "r_shadowMapPointFilterMode 0"]),
                ("PT_T9_M1_POISSON", ["r_shadowMapPointFilterTaps 9", "r_shadowMapPointFilterMode 1"]),
                ("PT_T9_M2_VOGEL", ["r_shadowMapPointFilterTaps 9", "r_shadowMapPointFilterMode 2"]),
            ],
        ),
        (
            "projected",
            "airdefense1",
            ["wait 120", "god", "notarget", "g_showHud 0", "ui_showGun 0", "noclip", f"setviewpos {AIRDEFENSE1_VIEW}", "wait 5", "g_stopTime 1", "r_temporalAA 0", "r_shadowMapDistantFilterScale 1.0", "r_shadowMapFilterRadius 2.5"],
            [
                ("PR_T5_M1_POISSON", ["r_shadowMapFilterTaps 5", "r_shadowMapFilterMode 1"]),
                ("PR_T5_M3_VOGEL", ["r_shadowMapFilterTaps 5", "r_shadowMapFilterMode 3"]),
                ("PR_T9_M1_POISSON", ["r_shadowMapFilterTaps 9", "r_shadowMapFilterMode 1"]),
                ("PR_T9_M2_PCSS", ["r_shadowMapFilterTaps 9", "r_shadowMapFilterMode 2"]),
                ("PR_T9_M3_VOGEL", ["r_shadowMapFilterTaps 9", "r_shadowMapFilterMode 3"]),
            ],
        ),
    ):
        save = out_dir / f"perf-{label}-{api}"
        # Warm up GPU clocks for 250 frames so turbo-boost decay does not skew early modes.
        cfg = list(setup) + ["wait 250", "r_rendererMetrics 0", "wait 2"]
        for name, cmds in cases:
            cfg += cmds + ["wait 20", "r_rendererMetrics 1", "wait 120", f"echo REN17_BENCH_{name}", "rendererBenchmarkCapture", "r_rendererMetrics 0", "wait 4"]
        cfg += ["quit"]
        code, log = run_client(
            binary,
            map_name,
            api,
            save,
            cfg,
            vk_validation=0,
            width=1280,
            height=720,
            extra_cvars={"com_maxfps": 0, "r_rendererMetrics": 0, "r_rendererGpuTimers": 1},
        )
        perf[label] = {"exit": code, "timings": parse_gpu_timings(log)}
    return perf


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apis", nargs="+", choices=("gl", "vulkan"), default=["gl", "vulkan"])
    parser.add_argument("--binary", type=Path, default=ROOT / ".install/openQ4-client_x64.exe")
    parser.add_argument(
        "--output",
        type=Path,
        default=ROOT / ".tmp" / ("ren17-vogel-" + datetime.now().strftime("%Y%m%d-%H%M%S")),
    )
    parser.add_argument("--showcase-dir", type=Path, default=None)
    parser.add_argument("--suites", nargs="+", choices=("point", "projected", "spotlight", "taa", "perf"),
                        default=["point", "projected", "spotlight", "taa", "perf"])
    parser.add_argument("--skip-perf", action="store_true")
    opts = parser.parse_args()

    out_dir = opts.output.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    showcase = opts.showcase_dir.resolve() if opts.showcase_dir else None
    suites = set(opts.suites)
    if opts.skip_perf:
        suites.discard("perf")

    report: dict = {"point": [], "projected": [], "spotlight": [], "taa": [], "perf": []}
    for api in opts.apis:
        if "point" in suites:
            print(f"=== Running REN-17 point-light suite ({api}) ===", flush=True)
            res_pt = run_point_suite(opts.binary, api, out_dir, showcase)
            report["point"].append(res_pt)
            print(json.dumps({
                "api": api, "failures": res_pt["failures"],
                "rollback_px": res_pt["rollback"]["changed_pixels"],
                "static_det_px": res_pt["static_determinism"]["changed_pixels"],
                "t5_vs_fixed_px": res_pt["diff_t5_fixed"]["changed_pixels"],
                "t5_vs_poisson_px": res_pt["diff_t5_poisson"]["changed_pixels"],
                "metrics_t5": res_pt["metrics_t5"],
                "metrics_t9": res_pt["metrics_t9"],
            }, indent=2), flush=True)

        if "projected" in suites:
            print(f"=== Running REN-17 projected/CSM suite ({api}) ===", flush=True)
            res_pr = run_projected_suite(opts.binary, api, out_dir, showcase)
            report["projected"].append(res_pr)
            print(json.dumps({
                "api": api, "failures": res_pr["failures"],
                "rollback_px": res_pr["rollback"]["changed_pixels"],
                "static_det_px": res_pr["static_determinism"]["changed_pixels"],
                "t5_vs_fixed_px": res_pr["diff_t5_fixed"]["changed_pixels"],
                "t5_vs_poisson_px": res_pr["diff_t5_poisson"]["changed_pixels"],
                "t9_vs_pcss_px": res_pr["diff_t9_pcss"]["changed_pixels"],
                "metrics_t5": res_pr["metrics_t5"],
                "metrics_t9": res_pr["metrics_t9"],
            }, indent=2), flush=True)

        if "spotlight" in suites:
            print(f"=== Running REN-17 projected spotlight suite ({api}) ===", flush=True)
            res_sp = run_spotlight_suite(opts.binary, api, out_dir, showcase)
            report["spotlight"].append(res_sp)
            print(json.dumps({
                "api": api, "failures": res_sp["failures"],
                "t5_vs_fixed_px": res_sp["diff_t5_fixed"]["changed_pixels"],
                "t9_vs_fixed_px": res_sp["diff_t9_fixed"]["changed_pixels"],
            }, indent=2), flush=True)

        if "taa" in suites:
            print(f"=== Running REN-17 live TAA temporal-rotation suite ({api}) ===", flush=True)
            res_taa = run_taa_suite(opts.binary, api, out_dir)
            report["taa"].append(res_taa)
            print(json.dumps(res_taa, indent=2), flush=True)

        if "perf" in suites:
            print(f"=== Running REN-17 GPU timing suite ({api}) ===", flush=True)
            res_perf = run_perf_suite(opts.binary, api, out_dir)
            report["perf"].append(res_perf)
            print(json.dumps(res_perf, indent=2), flush=True)

    (out_dir / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    all_failures = [
        f"{item['scene']} [{item['api']}]: {fail}"
        for section in ("point", "projected", "spotlight", "taa")
        for item in report[section]
        for fail in item["failures"]
    ]
    if all_failures:
        print("REN-17 VALIDATION FAILED:", file=sys.stderr)
        for fail in all_failures:
            print(f"  - {fail}", file=sys.stderr)
        return 1
    print(f"REN-17 VALIDATION PASSED — report at {out_dir / 'report.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
