#!/usr/bin/env python3
"""REN-18 validation: adaptive shadow-map resolution tiers & VRAM auto-budgeting.

Tests both OpenGL and Vulkan (with r_vkValidation 1 for correctness/stability and
r_vkValidation 0 for clean timing) against the staged .install/ client:
  1. Exact byte-identical opt-off rollback (0 changed pixels) in a frozen scene
     after toggling r_shadowMapAdaptiveResolution / r_shadowMapAutoBudget /
     r_shadowMapDistanceFade on and back off (OpenGL and Vulkan).
  2. Light-dense stock maps (game/storage2, game/airdefense1, game/hub1,
     game/hub2) plus a stress room of 18 spawned near, mid and far point lights
     in game/airdefense2:
       - Verifies mixed power-of-two point-cube tiers (128 / 256 / 512) and less
         resident shadow VRAM (vramMB / resident=MB) than uniform tiers in the
         stress room. Records the tiers, the VRAM reduction and the near-light
         crop difference (sharpness) for every scene.
       - Verifies zero Vulkan validation errors, zero GL errors, zero render/mask
         failures, and zero cube-pool exhaustion.
  3. Continuous camera sweep (pure rotation + continuous translation):
       - Verifies rotation-invariant angular coverage (at most 2 tier
         transitions during pure rotation) and hysteresis-damped translation
         (at most 2 tier transitions per point light: out and back).
  4. Constrained-VRAM auto-budget mode (r_shadowMapAutoBudget 1):
       - Verifies dual-watermark pressure activation under a constrained ceiling
         (r_shadowMapAutoBudgetMegs + Vulkan r_vkTextureMemoryLimit) and zero
         pool exhaustion. Records the farthest-light downscaling (tiers).
         Evictions are not checked: the OpenGL cache counter also counts lights
         out of view.
  5. Optional smooth distance fade (r_shadowMapDistanceFade 1), recorded; the
     exact rollback of item 1 runs after it.
  6. Records the multi-light shadow update cost (r_vkValidation 0).
  7. Labeled PNG visual showcase sheets (Uniform vs Adaptive vs Constrained
     Auto-Budget vs 10x amplified diff + 3x near-light sharpness crop).
"""

from __future__ import annotations

import argparse
from datetime import datetime
import hashlib
import json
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
    "point shadow ownership allocation failed",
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
    qualified = f"game/{map_name}" if "/" not in map_name else map_name
    source = next(
        (
            c for c in configs
            if arg_value(c.get("args", []), "+map") == qualified
            and arg_value(c.get("args", []), "r_renderApi") == "gl"
        ),
        None,
    )
    if source is None:
        source = next(
            c for c in configs
            if arg_value(c.get("args", []), "+map") == "game/airdefense1"
            and arg_value(c.get("args", []), "r_renderApi") == "gl"
        )
        args = [a.replace("${workspaceFolder}", str(ROOT)) for a in source["args"]]
        idx = args.index("+map")
        args[idx + 1] = qualified
        return args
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
    cfg_path = save_dir / "baseoq4" / "ren18.cfg"
    cfg_path.parent.mkdir(parents=True, exist_ok=True)
    cfg_path.write_text("\n".join(cfg_lines) + "\n", encoding="utf-8")

    args = load_base_launch_args(map_name)
    defaults: dict[str, object] = {
        "fs_savepath": save_dir,
        "fs_devpath": save_dir,
        "logFile": 2,
        "logFileName": "logs/ren18.log",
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
        "r_shadowMapPointSize": 512,
        "r_shadowMapSize": 2048,
        "r_shadowMapReport": 1,
        "r_shadowMapReportInterval": 1,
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
        "r_shadowMapAdaptiveResolution": 0,
        "r_shadowMapAutoBudget": 0,
        "r_shadowMapAutoBudgetMegs": 0,
        "r_shadowMapDistanceFade": 0,
    }
    if extra_cvars:
        defaults.update(extra_cvars)
    for key, val in defaults.items():
        set_cvar(args, key, val)
    if hidden:
        set_cvar(args, "r_hiddenWindow", 1)
    args += ["+exec", "ren18.cfg"]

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

    log_path = save_dir / "baseoq4" / "logs" / "ren18.log"
    text = re.sub(r"\^\d", "", log_path.read_text(errors="replace")) if log_path.exists() else ""
    return code, text


def assert_clean_log(log_text: str, label: str) -> None:
    hits = []
    for tok in FAILURE_TOKENS:
        if tok in log_text:
            for line in log_text.splitlines():
                if tok in line:
                    hits.append(f"{tok}: {line.strip()[:220]}")
                    break
    if hits:
        raise AssertionError(f"[{label}] failure tokens in log:\n  " + "\n  ".join(hits))


def parse_cache_samples(log_text: str, api: str) -> list[dict]:
    samples: list[dict] = []
    if api == "gl":
        rx = re.compile(
            r"SM cache: hit=(\d+) miss=(\d+) reuse=(\d+) budgetReuse=(\d+) evict=(\d+) "
            r"expired=(\d+) hysteresis=(\d+) projected=(\d+)/(\d+) point=(\d+)/(\d+) "
            r"projectedCells=(\d+)/(\d+) pointColorCube=(\d+) vramMB=([0-9.]+)"
        )
        for m in rx.finditer(log_text):
            samples.append({
                "hit": int(m.group(1)),
                "miss": int(m.group(2)),
                "evict": int(m.group(5)),
                "point_slots": int(m.group(10)),
                "point_limit": int(m.group(11)),
                "vram_mb": float(m.group(15)),
            })
    else:
        rx = re.compile(
            r"Vulkan shadow cache: view=(\w+) exact=(\d+)/(\d+) projected/point "
            r"fresh=(\d+)/(\d+) composed=(\d+) inPlace=(\d+) fallback=(\d+) budget "
            r"\((\d+) admission\)/(\d+) subview tiles=(\d+)/(\d+) pointFaces=(\d+) "
            r"resident=([0-9.]+)MB slots=(\d+)/(\d+) projected (\d+)/(\d+) point "
            r"projectedTiles=([0-9.]+)/([0-9.]+) scratchCubes=(\d+)/(\d+) "
            r"casterFaces=(\d+)/(\d+) culled/tested casterDraws=(\d+) casterIndexes=(\d+) "
            r"cubeScopes=(\d+) cpuMs=([0-9.]+)/([0-9.]+) prepare/render"
        )
        for m in rx.finditer(log_text):
            if m.group(1) != "main":
                continue
            samples.append({
                "exact_point": int(m.group(3)),
                "fresh_point": int(m.group(5)),
                "composed": int(m.group(6)),
                "point_faces": int(m.group(13)),
                "vram_mb": float(m.group(14)),
                "point_slots": int(m.group(17)),
                "point_limit": int(m.group(18)),
                "scratch_cubes": int(m.group(21)),
                "scratch_limit": int(m.group(22)),
                "cpu_prepare_ms": float(m.group(28)),
                "cpu_render_ms": float(m.group(29)),
            })
    return samples


def parse_adaptive_samples(log_text: str, api: str) -> list[dict]:
    prefix = "SM adaptive:" if api == "gl" else "Vulkan shadow adaptive:"
    rx = re.compile(
        re.escape(prefix)
        + r" enabled=(\d+) autoBudget=(\d+) pointTiers\(128=(\d+) 256=(\d+) 512=(\d+) 1024=(\d+) 2048=(\d+)\) "
        r"transitions=(\d+) faded=(\d+) occupancy=([0-9.]+)% pressure=([0-9.]+) budgetMB=(\d+)"
    )
    # Vulkan prints this line after every view's cache line, subviews included,
    # all from the main view's stats. Keep the main view's, as parse_cache_samples
    # does, so a frame with subviews is counted once; OpenGL reports main views only.
    view_marker = "Vulkan shadow cache: view="
    out: list[dict] = []
    for m in rx.finditer(log_text):
        if api != "gl":
            view_at = log_text.rfind(view_marker, 0, m.start())
            if view_at >= 0 and not log_text.startswith("main ", view_at + len(view_marker)):
                continue
        out.append({
            "enabled": int(m.group(1)),
            "auto_budget": int(m.group(2)),
            "t128": int(m.group(3)),
            "t256": int(m.group(4)),
            "t512": int(m.group(5)),
            "t1024": int(m.group(6)),
            "t2048": int(m.group(7)),
            "transitions": int(m.group(8)),
            "faded": int(m.group(9)),
            "occupancy_pct": float(m.group(10)),
            "pressure": float(m.group(11)),
            "budget_mb": int(m.group(12)),
        })
    return out


def parse_frame_timings(log_text: str) -> list[dict]:
    out: list[dict] = []
    for line in log_text.splitlines():
        if "OPENQ4_FRAME_TIMING_V1" not in line:
            continue
        kv = dict(re.findall(r"(\w+)=([0-9.eE+-]+)", line))
        if kv:
            out.append({k: float(v) for k, v in kv.items()})
    return out


def parse_shadow_update_timings(log_text: str, api: str) -> dict:
    """Parse GPU and CPU shadow-map pass timings from steady-state report lines."""
    import statistics

    _, _, after = log_text.partition("REN18_TIMING_START")
    text = after if after else log_text
    gpu_ms: list[float] = []
    cpu_ms: list[float] = []
    if api == "gl":
        rx = re.compile(
            r"SM timings: cpu\(map=([0-9.]+) .*?gpuQuery\(map=([0-9.]+)/(\d+)"
        )
        for m in rx.finditer(text):
            if int(m.group(3)) >= 8:
                cpu_ms.append(float(m.group(1)))
                gpu_ms.append(float(m.group(2)))
    else:
        rx_gpu = re.compile(
            r"Vulkan shadow timings: gpuQuery=([0-9.]+)/(\d+).*?map=([0-9.]+)/(\d+)"
        )
        rx_cpu = re.compile(
            r"Vulkan shadow cache: view=main .*?fresh=\d+/(\d+) .*?cpuMs=([0-9.]+)/([0-9.]+)"
        )
        for m in rx_gpu.finditer(text):
            if int(m.group(4)) >= 1:
                gpu_ms.append(float(m.group(3)))
        for m in rx_cpu.finditer(text):
            if int(m.group(1)) >= 1:
                cpu_ms.append(float(m.group(3)))

    def summarize(vals: list[float]) -> dict | None:
        if not vals:
            return None
        steady = vals[min(3, len(vals) // 4):]
        return {
            "samples": len(steady),
            "median_ms": round(statistics.median(steady), 3),
            "mean_ms": round(statistics.mean(steady), 3),
            "min_ms": round(min(steady), 3),
            "max_ms": round(max(steady), 3),
        }

    return {
        "shadow_gpu_map": summarize(gpu_ms),
        "shadow_cpu_render": summarize(cpu_ms),
    }


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_rgb(path: Path):
    if Image is None:
        raise RuntimeError("Pillow is required for image analysis")
    return Image.open(path).convert("RGB")


def diff_images(path_a: Path, path_b: Path, region: tuple[int, int, int, int] | None = None) -> dict:
    img_a = load_rgb(path_a)
    img_b = load_rgb(path_b)
    if img_a.size != img_b.size:
        raise AssertionError(f"Image size mismatch: {path_a} {img_a.size} vs {path_b} {img_b.size}")
    if region is not None:
        img_a = img_a.crop(region)
        img_b = img_b.crop(region)
    ba = img_a.tobytes()
    bb = img_b.tobytes()
    total = img_a.width * img_a.height
    changed = 0
    max_delta = 0
    sum_abs = 0
    for i in range(total):
        o = i * 3
        dr = abs(ba[o] - bb[o])
        dg = abs(ba[o + 1] - bb[o + 1])
        db = abs(ba[o + 2] - bb[o + 2])
        m = max(dr, dg, db)
        if m > 0:
            changed += 1
            if m > max_delta:
                max_delta = m
            sum_abs += dr + dg + db
    return {
        "changed_pixels": changed,
        "changed_ratio": changed / float(max(1, total)),
        "max_channel_delta": max_delta,
        "mean_abs_delta": sum_abs / float(max(1, total * 3)),
        "sha_match": (region is None and sha256_file(path_a) == sha256_file(path_b)),
    }


def make_amplified_diff(path_a: Path, path_b: Path, gain: int = 10):
    img_a = load_rgb(path_a)
    img_b = load_rgb(path_b)
    ba = img_a.tobytes()
    bb = img_b.tobytes()
    out = bytearray(len(ba))
    for i in range(0, len(ba), 3):
        dr = min(255, abs(ba[i] - bb[i]) * gain)
        dg = min(255, abs(ba[i + 1] - bb[i + 1]) * gain)
        db = min(255, abs(ba[i + 2] - bb[i + 2]) * gain)
        mag = max(dr, dg, db)
        out[i] = min(255, mag)
        out[i + 1] = min(255, int((dr + dg) * 0.45))
        out[i + 2] = min(255, int(db * 0.6))
    return Image.frombytes("RGB", img_a.size, bytes(out))


def build_showcase_sheet(
    out_path: Path,
    title: str,
    subtitle: str,
    panels: list[tuple[str, Path | object]],
    near_crop_box: tuple[int, int, int, int] | None = None,
) -> None:
    if Image is None:
        return
    loaded = []
    for label, src in panels:
        img = load_rgb(src) if isinstance(src, Path) else src
        loaded.append((label, img))
    w, h = loaded[0][1].size
    cols = len(loaded)
    header_h = 54
    label_h = 26
    pad = 12
    crop_row_h = (int(h * 0.55) + label_h + pad) if near_crop_box is not None else 0
    sheet_w = pad + cols * (w + pad)
    sheet_h = header_h + label_h + h + pad + crop_row_h + pad

    sheet = Image.new("RGB", (sheet_w, sheet_h), (18, 20, 26))
    draw = ImageDraw.Draw(sheet)
    draw.rectangle([0, 0, sheet_w, header_h], fill=(28, 32, 42))
    draw.text((16, 10), title, fill=(240, 245, 255))
    draw.text((16, 30), subtitle, fill=(170, 195, 225))

    for i, (label, img) in enumerate(loaded):
        x = pad + i * (w + pad)
        y = header_h + label_h
        draw.rectangle([x, header_h, x + w, y], fill=(34, 40, 52))
        draw.text((x + 8, header_h + 6), label, fill=(230, 236, 248))
        sheet.paste(img, (x, y))
        if near_crop_box is not None:
            cx0, cy0, cx1, cy1 = near_crop_box
            draw.rectangle([x + cx0, y + cy0, x + cx1, y + cy1], outline=(0, 235, 160), width=2)

    if near_crop_box is not None:
        crop_y = header_h + label_h + h + pad
        crop_h = int(h * 0.55)
        for i, (label, img) in enumerate(loaded):
            x = pad + i * (w + pad)
            draw.rectangle([x, crop_y, x + w, crop_y + label_h], fill=(30, 44, 42))
            draw.text((x + 8, crop_y + 6), f"Near-light zoom: {label}", fill=(170, 250, 220))
            crop = img.crop(near_crop_box).resize((w, crop_h), Image.Resampling.NEAREST)
            sheet.paste(crop, (x, crop_y + label_h))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path)


def run_frozen_scene_compare(
    binary: Path,
    api: str,
    scene_id: str,
    map_name: str,
    view_pos: str | None,
    work_root: Path,
    showcase_dir: Path | None,
    *,
    extra_setup_cmds: list[str] | None = None,
    do_rollback: bool = False,
    do_autobudget: bool = False,
    do_fade: bool = False,
    vk_validation: int = 1,
    near_crop_box: tuple[int, int, int, int] = (280, 200, 620, 440),
    expect_adaptive_gain: bool = False,
) -> dict:
    """Compare Uniform vs Adaptive vs Constrained Auto-Budget in a frozen scene.

    Uses a single frozen session for exact pixel diffing (uniform vs adaptive vs
    fade vs byte-identical rollback), plus clean cold launches for uniform,
    adaptive, and constrained auto-budget so resident VRAM measurements have zero
    cross-phase cache carryover. expect_adaptive_gain requires the cold adaptive
    run to mix at least two tiers and to hold less VRAM than the uniform run.
    """
    tag = f"{api}_{scene_id}"
    base_setup = [
        "god",
        "notarget",
        "ui_showGun 0",
        "g_showHud 0",
        "noclip",
        "wait 20",
    ]
    if view_pos:
        base_setup.append(f"setviewpos {view_pos}")
    if extra_setup_cmds:
        base_setup.extend(extra_setup_cmds)
    base_setup += [
        "wait 3",
        "g_stopTime 1",
        "wait 25",
    ]

    # 1. Single frozen session for exact pixel comparison & opt-off rollback
    cfg_frozen = list(base_setup) + [
        f"screenshot screenshots/{tag}_uniform.tga",
        "wait 4",
        'echo "REN18_PHASE_ADAPTIVE_START"',
        "r_shadowMapAdaptiveResolution 1",
        "wait 25",
        f"screenshot screenshots/{tag}_adaptive.tga",
        "wait 4",
    ]
    if do_autobudget:
        cfg_frozen += [
            'echo "REN18_PHASE_AUTOBUDGET_START"',
            "r_shadowMapAutoBudget 1",
            "r_shadowMapAutoBudgetMegs 128",
            "wait 35",
            f"screenshot screenshots/{tag}_autobudget.tga",
            "wait 4",
        ]
    if do_fade:
        cfg_frozen += [
            'echo "REN18_PHASE_FADE_START"',
            "r_shadowMapAutoBudget 0",
            "r_shadowMapAutoBudgetMegs 0",
            "r_shadowMapDistanceFade 1",
            "wait 20",
            f"screenshot screenshots/{tag}_fade.tga",
            "wait 4",
        ]
    if do_rollback:
        cfg_frozen += [
            'echo "REN18_PHASE_ROLLBACK_START"',
            "r_shadowMapAdaptiveResolution 0",
            "r_shadowMapAutoBudget 0",
            "r_shadowMapAutoBudgetMegs 0",
            "r_shadowMapDistanceFade 0",
            "wait 30",
            f"screenshot screenshots/{tag}_rollback.tga",
            "wait 4",
        ]
    cfg_frozen.append("quit")

    frozen_dir = work_root / f"{tag}_frozen"
    code_f, log_f = run_client(binary, map_name, api, frozen_dir, cfg_frozen, vk_validation=vk_validation)
    if code_f != 0:
        raise AssertionError(f"[{tag}_frozen] exit={code_f}")
    assert_clean_log(log_f, f"{tag}_frozen")

    shots_dir = frozen_dir / "baseoq4" / "screenshots"
    uniform_shot = shots_dir / f"{tag}_uniform.tga"
    adaptive_shot = shots_dir / f"{tag}_adaptive.tga"
    diff_ua = diff_images(uniform_shot, adaptive_shot)
    near_diff_ua = diff_images(uniform_shot, adaptive_shot, region=near_crop_box)

    # 2. Cold Uniform VRAM run (clean cache from frame 0)
    cfg_cold = list(base_setup) + ["wait 15", "quit"]
    code_u, log_u = run_client(
        binary, map_name, api, work_root / f"{tag}_cold_uniform", cfg_cold,
        vk_validation=vk_validation,
        extra_cvars={"r_shadowMapAdaptiveResolution": 0, "r_shadowMapAutoBudget": 0},
    )
    if code_u != 0:
        raise AssertionError(f"[{tag}_cold_uniform] exit={code_u}")
    assert_clean_log(log_u, f"{tag}_cold_uniform")
    cache_u = parse_cache_samples(log_u, api)
    if not cache_u:
        raise AssertionError(f"[{tag}_cold_uniform] no cache report lines")
    vram_u = cache_u[-1]["vram_mb"]

    # 3. Cold Adaptive VRAM run (clean cache from frame 0)
    code_a, log_a = run_client(
        binary, map_name, api, work_root / f"{tag}_cold_adaptive", cfg_cold,
        vk_validation=vk_validation,
        extra_cvars={"r_shadowMapAdaptiveResolution": 1, "r_shadowMapAutoBudget": 0},
    )
    if code_a != 0:
        raise AssertionError(f"[{tag}_cold_adaptive] exit={code_a}")
    assert_clean_log(log_a, f"{tag}_cold_adaptive")
    cache_a = parse_cache_samples(log_a, api)
    adapt_a = parse_adaptive_samples(log_a, api)
    if not cache_a or not adapt_a:
        raise AssertionError(f"[{tag}_cold_adaptive] missing cache/adaptive report lines")
    vram_a = cache_a[-1]["vram_mb"]
    steady_adapt = adapt_a[-1]
    if expect_adaptive_gain:
        tiers = {size: steady_adapt[f"t{size}"] for size in (128, 256, 512, 1024, 2048)}
        if sum(1 for count in tiers.values() if count > 0) < 2 or vram_a >= vram_u:
            raise AssertionError(
                f"[{tag}] adaptive tiers did not mix or reduce VRAM: tiers={tiers} "
                f"uniform={vram_u}MB adaptive={vram_a}MB"
            )

    result = {
        "api": api,
        "scene": scene_id,
        "map": map_name,
        "uniform_vram_mb": vram_u,
        "adaptive_vram_mb": vram_a,
        "vram_delta_mb": round(vram_u - vram_a, 2),
        "vram_reduction_pct": round(((vram_u - vram_a) / vram_u) * 100.0, 2) if vram_u > 0 else 0.0,
        "uniform_point_slots": cache_u[-1]["point_slots"],
        "adaptive_point_slots": cache_a[-1]["point_slots"],
        "adaptive_tiers": {
            "128": steady_adapt["t128"],
            "256": steady_adapt["t256"],
            "512": steady_adapt["t512"],
            "1024": steady_adapt["t1024"],
        },
        "uniform_vs_adaptive_diff": diff_ua,
        "near_crop_diff": near_diff_ua,
    }

    if do_rollback:
        rollback_shot = shots_dir / f"{tag}_rollback.tga"
        rb_diff = diff_images(uniform_shot, rollback_shot)
        result["rollback_diff"] = rb_diff
        if rb_diff["changed_pixels"] != 0:
            raise AssertionError(
                f"[{tag}] opt-off rollback NOT byte-identical: changed_pixels={rb_diff['changed_pixels']} "
                f"max_delta={rb_diff['max_channel_delta']}"
            )

    if do_fade:
        fade_shot = shots_dir / f"{tag}_fade.tga"
        result["fade_diff"] = diff_images(adaptive_shot, fade_shot)

    if do_autobudget:
        ab_cvars: dict[str, object] = {
            "r_shadowMapAdaptiveResolution": 1,
            "r_shadowMapAutoBudget": 1,
            "r_shadowMapAutoBudgetMegs": 128,
        }
        if api == "vulkan":
            ab_cvars["r_vkTextureMemoryLimit"] = 256
        code_ab, log_ab = run_client(
            binary, map_name, api, work_root / f"{tag}_cold_autobudget",
            list(base_setup) + ["wait 35", "quit"],
            vk_validation=vk_validation, extra_cvars=ab_cvars,
        )
        if code_ab != 0:
            raise AssertionError(f"[{tag}_cold_autobudget] exit={code_ab}")
        assert_clean_log(log_ab, f"{tag}_cold_autobudget")
        cache_ab = parse_cache_samples(log_ab, api)
        adapt_ab = parse_adaptive_samples(log_ab, api)
        if not cache_ab or not adapt_ab:
            raise AssertionError(f"[{tag}_cold_autobudget] missing cache/adaptive report lines")
        peak_pressure = max(s["pressure"] for s in adapt_ab)
        peak_occ = max(s["occupancy_pct"] for s in adapt_ab)
        last_ab = adapt_ab[-1]
        if peak_pressure <= 0.0:
            raise AssertionError(f"[{tag}_cold_autobudget] expected VRAM pressure > 0 under constrained ceiling, got {last_ab}")
        autobudget_shot = shots_dir / f"{tag}_autobudget.tga"
        result["autobudget"] = {
            "vram_mb": cache_ab[-1]["vram_mb"],
            "peak_occupancy_pct": peak_occ,
            "peak_pressure": peak_pressure,
            "budget_mb": last_ab["budget_mb"],
            "tiers": {
                "128": last_ab["t128"],
                "256": last_ab["t256"],
                "512": last_ab["t512"],
            },
            "diff_vs_uniform": diff_images(uniform_shot, autobudget_shot),
        }
        if showcase_dir is not None:
            diff_vis = make_amplified_diff(uniform_shot, adaptive_shot, gain=10)
            build_showcase_sheet(
                showcase_dir / f"ren18_{scene_id}_{api}.png",
                f"REN-18 Adaptive Shadow Resolution & Auto-Budget - {scene_id} ({api.upper()})",
                (
                    f"Uniform 512: {vram_u:.1f} MiB  |  Adaptive: {vram_a:.1f} MiB "
                    f"({result['vram_reduction_pct']:+.1f}% VRAM, tiers 128={steady_adapt['t128']} "
                    f"256={steady_adapt['t256']} 512={steady_adapt['t512']})  |  "
                    f"Auto-Budget: {cache_ab[-1]['vram_mb']:.1f} MiB "
                    f"(occ={peak_occ:.0f}%, pressure={peak_pressure:.2f}, budgetMB={last_ab['budget_mb']})"
                ),
                [
                    (f"Uniform 512 ({vram_u:.1f} MiB)", uniform_shot),
                    (f"Adaptive Tiers ({vram_a:.1f} MiB)", adaptive_shot),
                    (f"Constrained Auto-Budget ({cache_ab[-1]['vram_mb']:.1f} MiB)", autobudget_shot),
                    ("10x Amplified Diff (Uniform vs Adaptive)", diff_vis),
                ],
                near_crop_box=near_crop_box,
            )
    elif showcase_dir is not None:
        diff_vis = make_amplified_diff(uniform_shot, adaptive_shot, gain=10)
        build_showcase_sheet(
            showcase_dir / f"ren18_{scene_id}_{api}.png",
            f"REN-18 Adaptive Shadow Resolution Tiers - {scene_id} ({api.upper()})",
            (
                f"Uniform 512: {vram_u:.1f} MiB  |  Adaptive: {vram_a:.1f} MiB "
                f"({result['vram_reduction_pct']:+.1f}% VRAM, tiers 128={steady_adapt['t128']} "
                f"256={steady_adapt['t256']} 512={steady_adapt['t512']})"
            ),
            [
                (f"Uniform 512 ({vram_u:.1f} MiB)", uniform_shot),
                (f"Adaptive Tiers ({vram_a:.1f} MiB)", adaptive_shot),
                ("10x Amplified Diff (Uniform vs Adaptive)", diff_vis),
            ],
            near_crop_box=near_crop_box,
        )
    return result


def dense_stress_light_commands() -> list[str]:
    """Spawn 18 mixed-radius/distance point lights inside airdefense2 room (1336 2200 68 225)."""
    cmds: list[str] = []
    # Camera is at (1336, 2200, 68) looking SW (yaw=225 -> direction (-0.707, -0.707, 0))
    # 2 near large hero lights right ahead of the camera (stay 512!)
    cmds.append('testPointLight 520 origin "1220 2080 120" _color "0.35 0.30 0.25"')
    cmds.append('testPointLight 480 origin "1140 2140 110" _color "0.28 0.32 0.38"')
    # 6 mid-range medium lights (adapt to 256)
    for i in range(6):
        x = 960 - i * 45
        y = 1900 - (i % 3) * 75
        cmds.append(f'testPointLight 240 origin "{x} {y} 110" _color "0.14 0.16 0.18"')
    # 10 small wall/distant fixtures (adapt to 128)
    for i in range(10):
        x = 760 - (i % 5) * 60
        y = 1720 - (i // 5) * 90
        cmds.append(f'testPointLight 150 origin "{x} {y} 100" _color "0.12 0.10 0.08"')
    return cmds


def run_camera_sweep(binary: Path, api: str, map_name: str, base_xyz: tuple[float, float, float], work_root: Path) -> dict:
    """Continuous yaw rotation + forward/back sweep verifying bounded tier transitions in both phases."""
    tag = f"{api}_{map_name}_sweep"
    bx, by, bz = base_xyz
    cfg = [
        "god",
        "notarget",
        "ui_showGun 0",
        "g_showHud 0",
        "noclip",
        "wait 20",
        f"setviewpos {bx:.1f} {by:.1f} {bz:.1f} 0 180 0",
        "wait 20",
        "g_stopTime 1",
        "wait 15",
        'echo "REN18_SWEEP_ROTATION_START"',
    ]
    # Phase A: Pure 180-degree rotation in place (30 steps x 2 frames = 60 frames)
    for step in range(30):
        yaw = 180.0 + step * 6.0
        cfg.append(f"setviewpos {bx:.1f} {by:.1f} {bz:.1f} 0 {yaw:.1f} 0")
        cfg.append("wait 2")
    cfg.append('echo "REN18_SWEEP_ROTATION_END"')
    # Phase B: Continuous forward/back translation (40 steps x 2 frames = 80 frames)
    for step in range(40):
        d = 12.0 * (step if step < 20 else (40 - step))
        cfg.append(f"setviewpos {bx - d:.1f} {by:.1f} {bz:.1f} 0 180 0")
        cfg.append("wait 2")
    cfg.append("quit")

    code, log = run_client(
        binary, map_name, api, work_root / tag, cfg,
        vk_validation=1,
        extra_cvars={
            "r_shadowMapAdaptiveResolution": 1,
            "r_shadowMapAutoBudget": 1,
        },
    )
    if code != 0:
        raise AssertionError(f"[{tag}] exit={code}")
    assert_clean_log(log, tag)
    _, _, after_start = log.partition("REN18_SWEEP_ROTATION_START")
    rot_part, _, trans_part = after_start.partition("REN18_SWEEP_ROTATION_END")
    rot_samples = parse_adaptive_samples(rot_part, api)
    trans_samples = parse_adaptive_samples(trans_part, api)
    if not rot_samples or not trans_samples:
        raise AssertionError(
            f"[{tag}] missing adaptive report lines: rotation={len(rot_samples)} translation={len(trans_samples)}"
        )
    rot_transitions = sum(s["transitions"] for s in rot_samples)
    trans_transitions = sum(s["transitions"] for s in trans_samples)
    max_per_frame_trans = max((s["transitions"] for s in trans_samples), default=0)
    if rot_transitions > 2:
        raise AssertionError(f"[{tag}] unexpected tier transitions during pure rotation: {rot_transitions}")
    # The translation runs out and back once, so a light may step down and up
    # one tier each. More means tiers flip faster than the hysteresis allows.
    trans_lights = max(sum(s[f"t{size}"] for size in (128, 256, 512, 1024, 2048)) for s in trans_samples)
    if trans_transitions > 2 * trans_lights:
        raise AssertionError(
            f"[{tag}] tier thrash during translation: {trans_transitions} transitions "
            f"for {trans_lights} point lights (max {max_per_frame_trans} in one frame)"
        )
    return {
        "api": api,
        "map": map_name,
        "rotation_samples": len(rot_samples),
        "rotation_transitions": rot_transitions,
        "translation_samples": len(trans_samples),
        "translation_transitions": trans_transitions,
        "max_transitions_per_frame": max_per_frame_trans,
    }


def run_timing_compare(
    binary: Path,
    api: str,
    scene_id: str,
    map_name: str,
    view_pos: str,
    work_root: Path,
    extra_setup_cmds: list[str] | None = None,
) -> dict:
    """Clean single-session A-B-A GPU/CPU timing at com_maxfps 0 (locked P0 clock)."""
    tag = f"{api}_{scene_id}_timing_aba"
    cfg = [
        "god",
        "notarget",
        "ui_showGun 0",
        "g_showHud 0",
        "noclip",
        "wait 20",
        f"setviewpos {view_pos}",
    ]
    if extra_setup_cmds:
        cfg.extend(extra_setup_cmds)
    cfg += [
        "wait 3",
        "g_stopTime 1",
        "r_shadowMapStaticCache 0",
        # Warm up GPU clocks to steady P0 boost before sampling.
        "r_shadowMapAdaptiveResolution 0",
        "wait 60",
        'echo "REN18_TIMING_A1_START"',
        "r_rendererMetrics 1",
        "wait 110",
        "rendererBenchmarkCapture",
        "r_rendererMetrics 0",
        'echo "REN18_TIMING_A1_END"',
        "r_shadowMapAdaptiveResolution 1",
        "wait 40",
        'echo "REN18_TIMING_B_START"',
        "r_rendererMetrics 1",
        "wait 110",
        "rendererBenchmarkCapture",
        "r_rendererMetrics 0",
        'echo "REN18_TIMING_B_END"',
        "r_shadowMapAdaptiveResolution 0",
        "wait 40",
        'echo "REN18_TIMING_A2_START"',
        "r_rendererMetrics 1",
        "wait 110",
        "rendererBenchmarkCapture",
        "r_rendererMetrics 0",
        'echo "REN18_TIMING_A2_END"',
        "wait 4",
        "quit",
    ]
    code, log = run_client(
        binary, map_name, api, work_root / tag, cfg,
        vk_validation=0,
        width=1280,
        height=720,
        extra_cvars={
            "com_maxfps": 0,
            "r_shadowMapAdaptiveResolution": 0,
            "r_shadowMapReport": 1,
            "r_shadowMapReportInterval": 5,
        },
    )
    if code != 0:
        raise AssertionError(f"[{tag}] exit={code}")
    assert_clean_log(log, tag)

    def extract_slice(start_tok: str, end_tok: str) -> dict:
        _, _, after = log.partition(start_tok)
        seg, _, _ = after.partition(end_tok)
        timings = parse_frame_timings(seg)
        shadow = parse_shadow_update_timings("REN18_TIMING_START\n" + seg, api)
        cache = parse_cache_samples(seg, api)
        return {
            "timing": timings[-1] if timings else None,
            "shadow_timings": shadow,
            "vram_mb": cache[-1]["vram_mb"] if cache else 0.0,
        }

    return {
        "api": api,
        "scene": scene_id,
        "uniform_a1": extract_slice("REN18_TIMING_A1_START", "REN18_TIMING_A1_END"),
        "adaptive_b": extract_slice("REN18_TIMING_B_START", "REN18_TIMING_B_END"),
        "uniform_a2": extract_slice("REN18_TIMING_A2_START", "REN18_TIMING_A2_END"),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=ROOT / ".install" / "openQ4-client_x64.exe")
    parser.add_argument("--apis", nargs="+", default=["gl", "vulkan"], choices=("gl", "vulkan"))
    parser.add_argument("--work-dir", type=Path, default=ROOT / ".tmp" / "ren18_validation")
    parser.add_argument("--showcase-dir", type=Path, default=None)
    parser.add_argument("--skip-timing", action="store_true")
    parser.add_argument(
        "--phases",
        nargs="+",
        default=["storage2", "stress_room", "airdefense1", "hub1", "hub2", "sweep", "timing"],
        choices=("storage2", "stress_room", "airdefense1", "hub1", "hub2", "sweep", "timing"),
    )
    args = parser.parse_args()

    if not args.binary.is_file():
        print(f"Missing binary: {args.binary}", file=sys.stderr)
        return 1

    report_path = args.work_dir / "ren18_report.json"
    if report_path.is_file() and set(args.phases) != {"storage2", "stress_room", "airdefense1", "hub1", "hub2", "sweep", "timing"}:
        report = json.loads(report_path.read_text(encoding="utf-8"))
        report["timestamp"] = datetime.now().isoformat()
    else:
        report = {
            "timestamp": datetime.now().isoformat(),
            "binary": str(args.binary),
            "apis": {},
        }

    phases = set(args.phases)
    for api in args.apis:
        print(f"\n=== REN-18 Validation ({api.upper()}) ===")
        api_res: dict = report.get("apis", {}).get(api, {})

        # 1. storage2: light-dense warehouse - rollback + adaptive + constrained auto-budget + fade + showcase
        if "storage2" in phases:
            print("  [1/7] game/storage2 (rollback + adaptive + constrained auto-budget + fade)...")
            api_res["storage2"] = run_frozen_scene_compare(
                args.binary, api, "storage2", "storage2", "-1056 -608 -2684 0 180 0",
                args.work_dir, args.showcase_dir,
                do_rollback=True, do_autobudget=True, do_fade=True, vk_validation=1,
                near_crop_box=(300, 200, 640, 440),
            )
            s2 = api_res["storage2"]
            print(
                f"        uniform={s2['uniform_vram_mb']:.1f}MB adaptive={s2['adaptive_vram_mb']:.1f}MB "
                f"({s2['vram_reduction_pct']:+.1f}%) tiers={s2['adaptive_tiers']} "
                f"rollback_px={s2['rollback_diff']['changed_pixels']} "
                f"autobudget={s2['autobudget']['vram_mb']:.1f}MB pressure={s2['autobudget']['peak_pressure']:.2f}"
            )

        # 2. airdefense2 + 18 spawned mixed-radius/distance point lights (dense stress room)
        if "stress_room" in phases:
            print("  [2/7] game/airdefense2 dense multi-light stress room (18 extra point lights)...")
            api_res["stress_room"] = run_frozen_scene_compare(
                args.binary, api, "stress_room", "airdefense2", "1336 2200 68 0 225 0",
                args.work_dir, args.showcase_dir,
                extra_setup_cmds=dense_stress_light_commands(),
                do_rollback=True, do_autobudget=True, do_fade=False, vk_validation=1,
                near_crop_box=(260, 210, 620, 460), expect_adaptive_gain=True,
            )
            sr = api_res["stress_room"]
            print(
                f"        uniform={sr['uniform_vram_mb']:.1f}MB adaptive={sr['adaptive_vram_mb']:.1f}MB "
                f"({sr['vram_reduction_pct']:+.1f}%) tiers={sr['adaptive_tiers']} "
                f"rollback_px={sr['rollback_diff']['changed_pixels']} "
                f"autobudget={sr['autobudget']['vram_mb']:.1f}MB pressure={sr['autobudget']['peak_pressure']:.2f}"
            )

        # 3. airdefense1: outdoor CSM + interior point lights + showcase
        if "airdefense1" in phases:
            print("  [3/7] game/airdefense1 (mixed CSM + point lights)...")
            api_res["airdefense1"] = run_frozen_scene_compare(
                args.binary, api, "airdefense1", "airdefense1", "10616 -2536 68 0 180 0",
                args.work_dir, args.showcase_dir,
                do_rollback=False, do_autobudget=False, do_fade=False, vk_validation=1,
                near_crop_box=(300, 180, 640, 420),
            )
            ad1 = api_res["airdefense1"]
            print(
                f"        uniform={ad1['uniform_vram_mb']:.1f}MB adaptive={ad1['adaptive_vram_mb']:.1f}MB "
                f"({ad1['vram_reduction_pct']:+.1f}%) tiers={ad1['adaptive_tiers']}"
            )

        # 4. hub1: Strogg hub hall + showcase
        if "hub1" in phases:
            print("  [4/7] game/hub1 (Strogg hub hall)...")
            api_res["hub1"] = run_frozen_scene_compare(
                args.binary, api, "hub1", "hub1", "2368 -8752 -2284 0 270 0",
                args.work_dir, args.showcase_dir,
                do_rollback=False, do_autobudget=False, do_fade=False, vk_validation=1,
                near_crop_box=(280, 180, 640, 420),
            )
            h1 = api_res["hub1"]
            print(
                f"        uniform={h1['uniform_vram_mb']:.1f}MB adaptive={h1['adaptive_vram_mb']:.1f}MB "
                f"({h1['vram_reduction_pct']:+.1f}%) tiers={h1['adaptive_tiers']}"
            )

        # 5. hub2: Strogg hub2 chamber + showcase
        if "hub2" in phases:
            print("  [5/7] game/hub2 (Strogg hub2 chamber)...")
            api_res["hub2"] = run_frozen_scene_compare(
                args.binary, api, "hub2", "hub2", "3568 -5780 -296 0 0 0",
                args.work_dir, args.showcase_dir,
                do_rollback=False, do_autobudget=False, do_fade=False, vk_validation=1,
                near_crop_box=(280, 180, 640, 420),
            )
            h2 = api_res["hub2"]
            print(
                f"        uniform={h2['uniform_vram_mb']:.1f}MB adaptive={h2['adaptive_vram_mb']:.1f}MB "
                f"({h2['vram_reduction_pct']:+.1f}%) tiers={h2['adaptive_tiers']}"
            )

        # 6. Continuous camera sweep stability in storage2 (r_vkValidation 1)
        if "sweep" in phases:
            print("  [6/7] game/storage2 continuous camera sweep (rotation + translation hysteresis)...")
            api_res["sweep_storage2"] = run_camera_sweep(
                args.binary, api, "storage2", (-1056.0, -608.0, -2684.0), args.work_dir
            )
            sw = api_res["sweep_storage2"]
            print(
                f"        rot_transitions={sw['rotation_transitions']} "
                f"trans_transitions={sw['translation_transitions']} "
                f"max_per_frame={sw['max_transitions_per_frame']}"
            )

        # 7. Clean multi-light shadow update timing on dense stress room (A-B-A, com_maxfps 0, r_vkValidation 0)
        if "timing" in phases and not args.skip_timing:
            print("  [7/7] dense stress room multi-light shadow update cost (A-B-A, com_maxfps 0)...")
            api_res["timing_stress"] = run_timing_compare(
                args.binary, api, "stress_room", "airdefense2", "1336 2200 68 0 225 0",
                args.work_dir, extra_setup_cmds=dense_stress_light_commands(),
            )
            ts = api_res["timing_stress"]
            print(
                f"        A1 uniform:  frame={ts['uniform_a1']['timing']} shadow={ts['uniform_a1']['shadow_timings']}\n"
                f"        B  adaptive: frame={ts['adaptive_b']['timing']} shadow={ts['adaptive_b']['shadow_timings']}\n"
                f"        A2 uniform:  frame={ts['uniform_a2']['timing']} shadow={ts['uniform_a2']['shadow_timings']}"
            )

        report["apis"][api] = api_res

    args.work_dir.mkdir(parents=True, exist_ok=True)
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"\nWrote REN-18 report to {report_path}")
    print("renderer_shadow_adaptive_tiers: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
