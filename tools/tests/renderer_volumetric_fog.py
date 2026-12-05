#!/usr/bin/env python3
"""REN-09 runtime qualification of fog volumes in the lit medium.

Opt-in, local and hardware-bound. Stock fog lights thicken the volumetric
medium: lights that reach into a fog volume scatter in it, shadowed by their
own maps, and that light is added after the classic fog pass. The harness
drives the staged client with console commands, setviewpos and spawned stock
entities; no input is synthesized.

Cases:

  fixture  Air Defense 2, the start corridor: a spawned fog volume between the
           camera and a stock door pair, a spawned shadow-casting light behind
           the doors and a small black fog volume beside it. Captured with the
           doors closed and with one leaf open. Requires: the fog volume is
           reported and lights march through it; the black one is reported as
           dark and adds nothing; the frame with fog volumes is nowhere darker
           than without them; the light scattered in the fog is nowhere
           brighter than the same lights unshadowed, the doors shadow it and
           opening them lets more in; r_volumetricFogIntensity 0 equals
           r_volumetricFogVolumes 0 byte for byte; the light limits only ever
           take light away; the leaf-off frame and the master rollback are
           byte-identical.
  stock    Process 1, a view of the map's own fog volumes: they are reported,
           lights march through them and the frame changes, with the same
           exact rollback.

With both backends run, the fixture's pictures must agree between OpenGL and
Vulkan. A JSON report and a Markdown summary go to --output-dir.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import renderer_volumetric_motion as motion  # noqa: E402
from renderer_temporal_stability import luma  # noqa: E402

DEFAULT_OUTPUT = ROOT / ".tmp" / "volumetric-fog-qualification"

LEAF = {"r_rendererFroxelVolumetrics": "1"}
RESET = {"r_rendererFroxelVolumetrics": "0", "r_rendererModernQuality": "1", "r_volumetricDebug": "0",
         "r_volumetricStencilLights": "0", "r_volumetricFogVolumes": "1", "r_volumetricFogIntensity": "1",
         "r_volumetricLightLimit": "0.25", "r_volumetricFillLimit": "0.02", "r_volumetricTotalLimit": "0.35",
         "r_volumetricIntensity": "24"}
NO_FOG = {"r_volumetricFogVolumes": "0"}
# The scattered light alone with the haze itself turned down to nothing: what
# is left over the classic fog is the light scattered in the fog volumes.
# Bloom and the tone curve make differences of two captures inexact, so the
# shadowed and unshadowed pictures are compared directly.
FOG_ONLY = {**LEAF, "r_volumetricIntensity": "0"}
CONFIGS = (
    ("base", {}),
    ("vol", LEAF),
    ("nofog", {**LEAF, **NO_FOG}),
    ("zero", {**LEAF, "r_volumetricFogIntensity": "0"}),
    ("nolimit", {**LEAF, "r_volumetricLightLimit": "0", "r_volumetricFillLimit": "0", "r_volumetricTotalLimit": "0"}),
    ("scatter", {**FOG_ONLY, "r_volumetricDebug": "1"}),
    ("open", {**FOG_ONLY, "r_volumetricDebug": "2"}),
    ("scatter_nofog", {**FOG_ONLY, **NO_FOG, "r_volumetricDebug": "1"}),
    ("masteroff", {**LEAF, "r_rendererModernQuality": "0"}),
    ("masteroff_base", {"r_rendererModernQuality": "0"}),
    ("base_again", {}),
)

# thin enough that a light on its far side still shows through it
FIXTURE_FOG = ('spawn light name volumetric_fog origin "-1000 1420 64" light_radius "260 110 110" '
               'texture lights/fog_generic _color "0.45 0.6 0.75" shaderParm3 2000')
FIXTURE_DARK_FOG = ('spawn light name volumetric_fog_dark origin "-1000 1490 30" light_radius "40 20 14" '
                    'texture lights/fog_generic _color "0 0 0"')
# behind the doors as the camera sees them, dim enough that the unshadowed
# reference does not clip
FIXTURE_LIGHT = ('spawn light name volumetric_light origin "-1000 1150 96" light_radius "520 520 320" '
                 '_color "0.5 0.42 0.3"')
# a caster stays live for a quarter second of real time after it last moved
CASTER_SETTLE = "waitMsec 350"
STOCK_MAP, STOCK_POSE = "game/process1", "-2496 -1500 -150 270 20 0"

# 8-bit levels
TOLERANCE = 3.0
MIN_FOG_EFFECT = 1.0
BACKEND_TOLERANCE = 2.0


def settings(cvars: dict[str, str]) -> list[str]:
    return [f"set {name} {value}" for name, value in {**RESET, **cvars}.items()]


def captures(prefix: str) -> list[str]:
    lines: list[str] = []
    for name, cvars in CONFIGS:
        label = f"{prefix}{name}"
        lines += [*settings(cvars), "wait 30", f"echo VOLUMETRIC_CONFIG {label}", "rendererVolumetricStatus",
                  f"screenshot screenshots/{label}.tga", "wait 3"]
    return lines


def preamble() -> list[str]:
    return ["god", "notarget", "noclip", "set g_showHud 0", "set ui_showGun 0", "set r_temporalAA 0",
            "set r_motionBlur 0", *settings({})]


def fixture_cfg() -> list[str]:
    lines = preamble() + ["g_stopTime 0", f"setviewpos {motion.DOOR_POSE}", *motion.STOCK_DOOR_OPEN,
                          *motion.door_spawns(), FIXTURE_LIGHT, FIXTURE_FOG, FIXTURE_DARK_FOG,
                          "wait 60", f"setviewpos {motion.DOOR_POSE}", "wait 40", "g_stopTime 1", CASTER_SETTLE]
    lines += captures("closed_")
    lines += ["g_stopTime 0", "testDoor shadow_door_left open", "wait 300", f"setviewpos {motion.DOOR_POSE}",
              "wait 40", "g_stopTime 1", "testDoor shadow_door_left", CASTER_SETTLE]
    lines += captures("opened_")
    return lines + ["wait 5", "quit"]


def stock_cfg() -> list[str]:
    return preamble() + [f"setviewpos {STOCK_POSE}", "wait 60", "g_stopTime 1", "wait 60",
                         *captures("stock_"), "wait 5", "quit"]


def load(result: dict, prefix: str, problems: list[str]) -> dict | None:
    images = {name: motion.shot(result, f"{prefix}{name}") for name, _ in CONFIGS}
    missing = [name for name, image in images.items() if image is None]
    if missing:
        problems.append(f"{prefix}: captures missing: {', '.join(missing[:4])}")
        return None
    return {name: image.astype(np.float32) for name, image in images.items()}


def status_of(result: dict, label: str) -> dict:
    return result["configs"].get(label, {}).get("status", {})


def judge_state(result: dict, prefix: str, problems: list[str], dark: bool) -> dict | None:
    """The checks every captured state shares. Returns its metrics."""
    images = load(result, prefix, problems)
    if images is None:
        return None
    vol, nofog = status_of(result, f"{prefix}vol"), status_of(result, f"{prefix}nofog")
    if vol.get("effective") != "1":
        problems.append(f"{prefix}vol: not effective ({vol.get('decline', 'no status')})")
    if int(vol.get("fogVolumes", "0")) < 1 or int(vol.get("fogPasses", "0")) < 1 or vol.get("fogEffective") != "1":
        problems.append(f"{prefix}vol: no light scattered in a fog volume (fogVolumes={vol.get('fogVolumes')} "
                        f"fogPasses={vol.get('fogPasses')} fogEffective={vol.get('fogEffective')})")
    if dark and int(vol.get("fogVolumesDark", "0")) < 1:
        problems.append(f"{prefix}vol: the black fog volume was not reported as dark")
    if nofog.get("fogVolumes") != "0" or nofog.get("fogPasses") != "0" or nofog.get("fogEffective") != "0":
        problems.append(f"{prefix}nofog: fog volumes still reported with r_volumetricFogVolumes 0")

    with_fog, without = luma(images["vol"]), luma(images["nofog"])
    shadowed, unshadowed = luma(images["scatter"]), luma(images["open"])
    fog_scatter = shadowed - luma(images["scatter_nofog"])
    fog_open = unshadowed - luma(images["scatter_nofog"])
    unlimited = luma(images["nolimit"])
    metrics = {
        "fogVolumes": int(vol.get("fogVolumes", "0")), "fogVolumesDark": int(vol.get("fogVolumesDark", "0")),
        "fogPasses": int(vol.get("fogPasses", "0")), "lights": int(vol.get("lights", "0")),
        "shadowMapped": int(vol.get("shadowMapped", "0")),
        "leafEffect": float(np.mean(np.abs(images["vol"] - images["base"]))),
        "fogEffect": float(np.mean(with_fog - without)),
        "fogEffectPeak": float(np.percentile(with_fog - without, 99)),
        "fogDarker": float(np.mean(with_fog < without - TOLERANCE)),
        "fogScatter": float(fog_scatter.mean()), "fogScatterOpen": float(fog_open.mean()),
        "fogLeak": float(np.mean(shadowed > unshadowed + TOLERANCE)),
        "fogShadowed": float(np.mean(unshadowed > shadowed + TOLERANCE)),
        "limitAdds": float(np.mean(with_fog > unlimited + TOLERANCE)),
        "limitTakes": float(np.mean(unlimited - with_fog)),
        "zeroEqualsOff": bool(np.array_equal(images["zero"], images["nofog"])),
        "baseAgainIdentical": bool(np.array_equal(images["base_again"], images["base"])),
        "masterRollbackIdentical": bool(np.array_equal(images["masteroff"], images["masteroff_base"])),
        "volMean": float(with_fog.mean()),
        # for judge_fixture, dropped before the report
        "_fogScatter": fog_scatter,
    }
    if metrics["fogEffect"] < MIN_FOG_EFFECT:
        problems.append(f"{prefix}: the fog volumes add {metrics['fogEffect']:.2f} levels (at least {MIN_FOG_EFFECT})")
    if metrics["fogDarker"] > 0.002:
        problems.append(f"{prefix}: {100 * metrics['fogDarker']:.2f}% of the frame is darker with fog volumes")
    if metrics["fogLeak"] > 0.005:
        problems.append(f"{prefix}: {100 * metrics['fogLeak']:.2f}% of the light scattered in fog is brighter "
                        "shadowed than unshadowed")
    if metrics["limitAdds"] > 0.002:
        problems.append(f"{prefix}: the light limits brighten {100 * metrics['limitAdds']:.2f}% of the frame")
    if not metrics["zeroEqualsOff"]:
        problems.append(f"{prefix}: r_volumetricFogIntensity 0 differs from r_volumetricFogVolumes 0")
    if not metrics["baseAgainIdentical"]:
        problems.append(f"{prefix}: the leaf-off frame differs after the captures")
    if not metrics["masterRollbackIdentical"]:
        problems.append(f"{prefix}: master off with the leaf differs from master off without it")
    return metrics


def judge_fixture(result: dict) -> None:
    problems = result["problems"]
    closed = judge_state(result, "closed_", problems, dark=True)
    opened = judge_state(result, "opened_", problems, dark=True)
    result["metrics"] = {"closed": closed, "opened": opened}
    if closed is None or opened is None:
        return
    # the share of the frame where the open leaf lets more light into the fog
    opened["doorLets"] = float(np.mean(opened["_fogScatter"] > closed["_fogScatter"] + TOLERANCE))
    if closed["shadowMapped"] < 1:
        problems.append("closed: no shadow-mapped light scattered")
    if closed["fogShadowed"] < 0.02:
        problems.append(f"closed: the doors shadow {100 * closed['fogShadowed']:.2f}% of the light scattered in "
                        "the fog (at least 2%)")
    if opened["doorLets"] < 0.01:
        problems.append(f"the open door lets more light into the fog in {100 * opened['doorLets']:.2f}% of the "
                        "frame (at least 1%)")


def judge_stock(result: dict) -> None:
    result["metrics"] = {"stock": judge_state(result, "stock_", result["problems"], dark=False)}


CASES = {"fixture": (motion.DOOR_MAP, fixture_cfg, judge_fixture), "stock": (STOCK_MAP, stock_cfg, judge_stock)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime-dir", type=Path, default=motion.DEFAULT_RUNTIME)
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--backends", default="gl,vk")
    parser.add_argument("--cases", default=",".join(CASES))
    parser.add_argument("--timeout", type=int, default=900)
    parser.add_argument("--set", action="append", default=[], metavar="CVAR=VALUE",
                        help="extra startup cvar, for diagnosis")
    args = parser.parse_args()
    runtime = args.runtime_dir.resolve()
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    # no sound device: lights whose brightness follows a sound hold still
    startup = {"s_noSound": "1", **dict(item.split("=", 1) for item in args.set)}
    report = {"runtime": str(runtime), "runs": [], "backendAgreement": {}}
    lines = ["# Volumetric fog volumes (REN-09)", "",
             "| Backend | State | Fog volumes (dark) | Fog passes | Fog adds, mean / p99 | Scattered in fog, "
             "shadowed / unshadowed | Shadowed share | Leak | Limits take |",
             "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    failed = False
    volumes: dict = {}
    for backend in [name for name in args.backends.split(",") if name]:
        for case in [name for name in args.cases.split(",") if name]:
            map_name, build, judge = CASES[case]
            result = motion.launch(runtime, output, backend, case, map_name, build(), startup, {}, args.timeout)
            judge(result)
            for metrics in (result.get("metrics") or {}).values():
                if metrics:
                    metrics.pop("_fogScatter", None)
            if case == "fixture" and not result["problems"]:
                volumes[backend] = {state: luma(motion.shot(result, f"{state}_vol").astype(np.float32))
                                    - luma(motion.shot(result, f"{state}_nofog").astype(np.float32))
                                    for state in ("closed", "opened")}
            result["shots"] = str(result["shots"])
            result.pop("configs", None)
            result["pass"] = not result["problems"]
            failed |= not result["pass"]
            report["runs"].append(result)
            print(f"{'PASS' if result['pass'] else 'FAIL'} {backend} {case}: "
                  + ("; ".join(result["problems"]) or "ok"), flush=True)
            for state, metrics in (result.get("metrics") or {}).items():
                if not metrics:
                    continue
                line = (f"| {backend} | {state} | {metrics['fogVolumes']} ({metrics['fogVolumesDark']}) | "
                        f"{metrics['fogPasses']} | {metrics['fogEffect']:.2f} / {metrics['fogEffectPeak']:.2f} | "
                        f"{metrics['fogScatter']:.2f} / {metrics['fogScatterOpen']:.2f} | "
                        f"{100 * metrics['fogShadowed']:.1f}% | {100 * metrics['fogLeak']:.2f}% | "
                        f"{metrics['limitTakes']:.2f} |")
                lines.append(line)
                print("  " + line, flush=True)
    if "gl" in volumes and "vk" in volumes:
        for state in ("closed", "opened"):
            difference = float(np.mean(np.abs(volumes["gl"][state] - volumes["vk"][state])))
            report["backendAgreement"][state] = difference
            ok = difference <= BACKEND_TOLERANCE
            failed |= not ok
            line = (f"{'PASS' if ok else 'FAIL'} gl/vk {state}: the fog volumes' light differs by "
                    f"{difference:.2f} levels (at most {BACKEND_TOLERANCE})")
            lines += ["", line]
            print(line, flush=True)
    (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    (output / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"report: {output / 'report.md'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
