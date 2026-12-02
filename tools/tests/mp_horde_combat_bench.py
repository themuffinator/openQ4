#!/usr/bin/env python3
"""MP-26 Horde combat benchmark: how well the monsters fight, measured against
a still target so that runs can be compared.

The ordinary Horde smoke (mp_horde_smoke.py) fights with bots, and where they
stand and how fast they kill swings its combat totals by a factor of two from
one run to the next. This benchmark runs the smoke with no bots and with
g_hordeTestTarget on: the one fighter (the smoke's hidden-window client) is
pinned at the spawn spot most other spawns can walk to and cannot be hurt, so
every monster of every wave comes for the same target and lives until the
wave is cleared with hordeKillAll.

Each variant (a named set of server cvars) runs once per seed; the report
gives each measure's mean and spread over the seeds:

- dps: damage the monsters dealt per second of live wave
- hits_per_s: hits they landed per second of live wave
- engaged: the share of spawned monsters that hurt the target at least once
- engage_s: mean seconds from a monster's arrival to its first hit

    python tools/tests/mp_horde_combat_bench.py --basepath <Quake 4> \\
        --variant current --variant walk:g_hordeForceRun=0

The server runs headless; the client is a hidden window that takes no input
and plays no sound (see mp_horde_smoke.py). Needs cheats on the server, which
the benchmark sets (g_hordeTestTarget is a cheat).
"""
from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SMOKE = ROOT / "tools" / "tests" / "mp_horde_smoke.py"


def parse_variant(text: str) -> tuple[str, list[str]]:
    name, _, cvars = text.partition(":")
    return name, [pair for pair in cvars.split(",") if pair]


def run_one(args, name: str, cvars: list[str], seed: int, port: int) -> dict:
    output = args.output_dir / f"{name}-{seed}"
    command = [sys.executable, str(SMOKE), "--basepath", str(args.basepath), "--output-dir", str(output),
               "--map", args.map_name, "--bots", "0", "--waves", str(args.waves),
               "--wave-seconds", str(args.wave_seconds), "--seed", str(seed), "--port", str(port), "--client",
               "--server-set", "net_allowCheats=1", "--server-set", "g_hordeTestTarget=1"]
    if args.runtime_dir:
        command += ["--runtime-dir", str(args.runtime_dir)]
    if args.awakening_path:
        command += ["--awakening-path", str(args.awakening_path)]
    for pair in cvars:
        command += ["--server-set", pair]
    log = output.with_suffix(".txt")
    output.parent.mkdir(parents=True, exist_ok=True)
    with log.open("w", encoding="utf-8") as console:
        code = subprocess.call(command, stdout=console, stderr=subprocess.STDOUT, cwd=ROOT)
    report_path = output / "report.json"
    if not report_path.exists():
        return {"variant": name, "seed": seed, "error": f"no report (exit {code})"}
    report = json.loads(report_path.read_text(encoding="utf-8"))
    # the live waves only: wave 0 is the warm-up, and the last sample after the
    # run repeats the final wave
    waves = {int(k): v for k, v in report.get("combat_by_wave", {}).items() if int(k) > 0}
    live_seconds = max(1, len(waves)) * args.wave_seconds
    hurt = sum(w["hurt"] for w in waves.values())
    hits = sum(w["hits"] for w in waves.values())
    spawned = sum(w.get("spawned", 0) for w in waves.values())
    engaged = sum(w.get("engaged", 0) for w in waves.values())
    engage_ms = sum(w.get("engage_msec", 0) * w.get("engaged", 0) for w in waves.values())
    return {"variant": name, "seed": seed, "exit": code, "waves": len(waves),
            "dps": hurt / live_seconds, "hits_per_s": hits / live_seconds,
            "engaged": engaged / spawned if spawned else 0.0,
            "engage_s": engage_ms / engaged / 1000.0 if engaged else 0.0,
            "spawned": spawned, "hits_by_attacker": report.get("hits_by_attacker", {}),
            "failures": report.get("failures", [])}


def summarize(runs: list[dict]) -> dict:
    out = {}
    for key in ("dps", "hits_per_s", "engaged", "engage_s"):
        values = [r[key] for r in runs if key in r]
        if values:
            out[key] = {"mean": statistics.fmean(values),
                        "spread": statistics.stdev(values) if len(values) > 1 else 0.0}
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--basepath", type=Path, required=True, help="Quake 4 install holding q4base")
    parser.add_argument("--map", dest="map_name", default="mp/q4dm4")
    parser.add_argument("--awakening-path", type=Path)
    parser.add_argument("--seeds", type=int, nargs="+", default=[7, 11, 13])
    parser.add_argument("--waves", type=int, default=4)
    parser.add_argument("--wave-seconds", type=int, default=40)
    parser.add_argument("--variant", action="append", default=[], metavar="NAME[:CVAR=VALUE,...]",
                        help="a named set of server cvars; repeatable (default: one variant, 'current')")
    parser.add_argument("--parallel", type=int, default=2, help="runs at once, each on its own port")
    parser.add_argument("--port", type=int, default=28990)
    parser.add_argument("--runtime-dir", type=Path, help="optional runtime directory passed through to mp_horde_smoke.py")
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp/mp-horde-combat-bench")
    args = parser.parse_args()
    args.output_dir = args.output_dir.resolve()
    variants = [parse_variant(v) for v in (args.variant or ["current"])]

    jobs = [(name, cvars, seed) for name, cvars in variants for seed in args.seeds]
    with ThreadPoolExecutor(max_workers=max(1, args.parallel)) as pool:
        futures = [pool.submit(run_one, args, name, cvars, seed, args.port + (i % max(1, args.parallel)) * 2)
                   for i, (name, cvars, seed) in enumerate(jobs)]
        runs = [f.result() for f in futures]

    summary = {}
    for name, cvars in variants:
        mine = [r for r in runs if r["variant"] == name and "error" not in r]
        summary[name] = {"cvars": cvars, "runs": len(mine), **summarize(mine)}
    result = {"map": args.map_name, "awakening": bool(args.awakening_path), "seeds": args.seeds,
              "waves": args.waves, "wave_seconds": args.wave_seconds, "summary": summary, "runs": runs}
    args.output_dir.mkdir(parents=True, exist_ok=True)
    (args.output_dir / "bench.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")

    print(f"{'variant':<16}{'dps':>16}{'hits/s':>14}{'engaged':>14}{'engage s':>14}")
    for name, s in summary.items():
        def cell(key, fmt):
            v = s.get(key)
            return f"{format(v['mean'], fmt)} +-{format(v['spread'], fmt)}" if v else "-"
        print(f"{name:<16}{cell('dps', '.1f'):>16}{cell('hits_per_s', '.2f'):>14}{cell('engaged', '.2f'):>14}{cell('engage_s', '.1f'):>14}")
    errors = [r for r in runs if "error" in r]
    for r in errors:
        print(f"{r['variant']} seed {r['seed']}: {r['error']}")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
