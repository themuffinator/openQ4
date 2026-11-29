#!/usr/bin/env python3
"""openQ4 performance suite: repeatable frame-time benchmarks on stock Quake 4 maps.

The suite launches a staged openQ4 runtime (a release package or `.install`), plays
scripted scenarios on the retail single-player maps and records the time of every
frame. Nothing is driven by keyboard or mouse: every scenario is a console script
executed through `g_autoExecAfterMapLoad`, so a run plays back identically on any
build that has the same commands (0.13.2 and later). Each launch is one scenario;
pass 1 of a launch is the cold pass (first use of shaders, models, sounds and GUIs
after the map loaded) and later passes are warm.

Per pass it records
  - the engine's own frame-pacing snapshot (`framePacingReset`/`framePacingSnapshot`),
  - a per-frame trace from `profileFrameWork <n> <csv>` (builds that have it),
  - the system load during the window (CPU %, GPU utilisation/clock/temperature),
and per launch the level-load time, the effective settings and the renderer identity.

    python tools/tests/performance_suite.py list
    python tools/tests/performance_suite.py run --output .tmp/perf-suite/<name> \
        --config head=.tmp/stock-runtime/perf-head:gl:own-ultra \
        --config v0132=.tmp/stock-runtime/perf-0132:gl:own-ultra \
        --scenarios core --rounds 3 --passes 2
    python tools/tests/performance_suite.py report --runs .tmp/perf-suite/<name> --out .tmp/perf-suite/<name>/report

Budgets (FPS-01): the reference runs measure each tier on both backends (`own-ultra`, `own-quality`,
`own-enhanced`), `budgets` declares the warm mean and p99 per scenario, backend and tier with the gate
limits, and `check` gates a candidate run against that file (exit 1 on a regression):

    python tools/tests/performance_suite.py budgets --runs <gl run> <vk run> --machine "<name>" \
        --out docs/dev/performance-budgets.json --markdown <dir>/budgets.md
    python tools/tests/performance_suite.py check --budgets docs/dev/performance-budgets.json --runs <candidate runs>

Release gate (FPS-09): `gate` is run, report and check in one command on the staged `.install` (the timed
scenarios, three rounds of two passes, the build's own Ultra, Quality and Enhanced presets, OpenGL and Vulkan)
and writes the gate record a release commits beside its notes. `--check-only --runs` gates runs that already
exist, `--verify-record` checks a committed record without a GPU (the release workflow's step), and `self-test`
exercises budgets, check and the gate on synthetic runs without launching anything:

    python tools/tests/performance_suite.py gate --release X.Y.Z
    python tools/tests/performance_suite.py gate --check-only --runs <gl run> <vk run> --release X.Y.Z
    python tools/tests/performance_suite.py gate --verify-record docs/dev/releases/vX.Y.Z.performance.json --version X.Y.Z
    python tools/tests/performance_suite.py self-test

Beyond the plain matrix: `--toggle LABEL=cmd;cmd` turns a launch into a feature ladder
(base0, toggle, base1, toggle ...; the report prices every toggle against its neighbouring
base windows), `--attribution` adds renderer metrics, GPU timers and the benchmark capture
to each pass, `--cpu-sample N` records N seconds of main-thread stacks with the runtime's
own directories as the symbol path, and settings profiles pin a build to its own preset or
to another release's cvars (`eq-0132-ultra`). A launch whose GPU stays idle while frames are
logged did not hold the foreground fullscreen window and rendered nothing; the run waits
before every launch, repeats such a launch (`--max-retries`) and the report flags or drops
(`--drop-suspect`) any that remain.

Runs are visible fullscreen windows at the requested size; use --windowed/--hidden only
for smoke tests of the scripts (hidden windows are capped at 60 Hz by design).
"""

from __future__ import annotations

import argparse
import contextlib
import csv
import datetime as dt
import hashlib
import json
import math
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_BASEPATH_CANDIDATES = (
    Path(r"E:\SteamLibrary\steamapps\common\Quake 4"),
    Path(r"C:\Program Files (x86)\Steam\steamapps\common\Quake 4"),
)
CLIENT_EXE = "openQ4-client_x64.exe"
CONFIG_FILE = "openQ4Config.cfg"
GAME_DIR = "baseoq4"


# ----------------------------------------------------------------------------
# Scenarios
# ----------------------------------------------------------------------------

@dataclass(frozen=True)
class Scenario:
    id: str
    map: str
    category: str                      # core | additional | hitch | transition
    purpose: str
    area: str
    setup: tuple[str, ...] = ()        # once per launch, after the map is live
    pass_setup: tuple[str, ...] = ()   # before every pass
    motion: tuple[str, ...] = ()       # commands during the measured window (waits are padded to the duration)
    settle_ms: int = 2500              # wait between pass setup and the measured window
    teardown: tuple[str, ...] = ()     # after every pass
    passes: int | None = None          # override the run-wide pass count
    events: tuple[tuple[str, tuple[str, ...]], ...] = ()   # hitch scenarios: named first-use events
    transition_map: str = ""           # transition scenarios: map loaded after the pass
    head_only_events: tuple[str, ...] = ()


def _ring(center: tuple[float, float, float], radius: float, count: int, start_deg: float = 0.0) -> list[tuple[float, float, float]]:
    points = []
    for i in range(count):
        a = math.radians(start_deg + 360.0 * i / count)
        points.append((center[0] + radius * math.cos(a), center[1] + radius * math.sin(a), center[2]))
    return points


def _spawn(classname: str, name: str, origin: tuple[float, float, float], angle: float = 0.0) -> str:
    return f'spawn {classname} name {name} origin "{origin[0]:.0f} {origin[1]:.0f} {origin[2]:.0f}" angle {angle:.0f}'


AD1_SPAWN = (10324.0, -6964.0, -36.0)
# Open battlefield west of the landing zone, below the bunker wall where the map's own marines
# and strogg fight (ground is at z 0..16; spawns start slightly above it).
AD1_ARENA = (9400.0, -6700.0, 24.0)
AD1_ARENA_VIEW = "setviewpos 9400 -6700 72 0 90 0"


def _combat_wave(tag: str) -> tuple[str, ...]:
    """A mixed strogg/marine wave around the Air Defense 1 landing zone."""
    lines: list[str] = []
    strogg = ["monster_strogg_marine", "monster_strogg_marine_mgun", "monster_strogg_marine_sgun", "monster_grunt",
              "monster_strogg_marine", "monster_strogg_marine_mgun", "monster_gunner", "monster_strogg_marine_sgun"]
    marines = ["char_marine", "char_marine_hyperblaster", "char_marine", "char_marine_shotgun", "char_marine", "char_marine_hyperblaster"]
    for i, (cls, pos) in enumerate(zip(strogg, _ring(AD1_ARENA, 520.0, len(strogg), 10.0))):
        lines.append(_spawn(cls, f"{tag}_s{i}", pos, 180.0 + 360.0 * i / len(strogg)))
    for i, (cls, pos) in enumerate(zip(marines, _ring(AD1_ARENA, 300.0, len(marines), 40.0))):
        lines.append(_spawn(cls, f"{tag}_m{i}", pos, 360.0 * i / len(marines)))
    lines.append(_spawn("monster_lt_tank", f"{tag}_t0", (AD1_ARENA[0] + 760.0, AD1_ARENA[1] - 120.0, AD1_ARENA[2]), 180.0))
    lines.append(_spawn("monster_gladiator", f"{tag}_g0", (AD1_ARENA[0] - 700.0, AD1_ARENA[1] + 260.0, AD1_ARENA[2]), 0.0))
    return tuple(lines)


def _effects_wave(tag: str) -> tuple[str, ...]:
    lines: list[str] = []
    for i, pos in enumerate(_ring(AD1_ARENA, 360.0, 12, 15.0)):
        lines.append(_spawn("moveable_barrel_exploding1", f"{tag}_b{i}", pos))
    for i, pos in enumerate(_ring(AD1_ARENA, 620.0, 4, 45.0)):
        lines.append(_spawn("monster_gunner", f"{tag}_gn{i}", pos, 180.0 + 90.0 * i))
    for i, pos in enumerate(_ring(AD1_ARENA, 640.0, 2, 0.0)):
        lines.append(_spawn("monster_lt_tank", f"{tag}_lt{i}", pos, 180.0 * i))
    for i, pos in enumerate(_ring(AD1_ARENA, 260.0, 4, 0.0)):
        lines.append(_spawn("char_marine_hyperblaster", f"{tag}_hm{i}", pos, 90.0 * i))
    return tuple(lines)


def _effects_motion(tag: str) -> tuple[str, ...]:
    """Sweep while blowing a barrel every 2.5 s (explosion light, debris, smoke)."""
    lines = ["benchmarkViewSweep 720 {duration}"]
    for i in range(12):
        lines += ["waitMsec 2400", f"damage {tag}_b{i} 1000"]
    return tuple(lines)


def _remove_names(spawn_lines: tuple[str, ...]) -> tuple[str, ...]:
    """`remove <name>` for every entity a spawn list creates (console remove acts immediately)."""
    names = [m.group(1) for line in spawn_lines for m in [re.search(r"name (\S+)", line)] if m]
    return tuple(f"remove {name}" for name in names)


SCENARIOS: dict[str, Scenario] = {}


def _register(s: Scenario) -> None:
    SCENARIOS[s.id] = s


_register(Scenario(
    id="outdoor_airdefense1", map="game/airdefense1", category="core",
    purpose="outdoor portal sky with long views across the Air Defense valley, scripted opening battle, BSE smoke and fires",
    area="raised vantage above the landing zone (spawn +456 units), two full turns",
    setup=("god", "notarget", "noclip"),
    pass_setup=("setviewpos 10324 -6964 420 12 0 0",),
    motion=("benchmarkViewSweep 720 {duration}",),
))
_register(Scenario(
    id="outdoor_convoy1", map="game/convoy1", category="core",
    purpose="outdoor portal sky over the convoy canyon: the longest sight lines in the campaign, terrain, vehicles and distant refinery",
    area="canyon vantage above the start of the convoy road (spawn +460 units), two full turns",
    setup=("god", "notarget", "noclip"),
    pass_setup=("setviewpos -20115 56796 700 12 0 0",),
    motion=("benchmarkViewSweep 720 {duration}",),
))
_register(Scenario(
    id="combat_airdefense1", map="game/airdefense1", category="core",
    purpose="many AI fighting at once: a spawned wave of 8 strogg, 6 marines, a light tank and a gladiator around the player, with weapon fire, projectiles, ragdolls and damage effects",
    area="Air Defense 1 battlefield north-west of the landing zone at eye height, two full turns while the wave fights",
    setup=("god", "notarget", "noclip"),
    pass_setup=("killMonsters", "killRagdolls", "killMoveables", "wait 10", AD1_ARENA_VIEW) + _combat_wave("pw{pass}"),
    motion=("benchmarkViewSweep 720 {duration}",),
    teardown=_remove_names(_combat_wave("pw{pass}")),
    settle_ms=1500,
))
_register(Scenario(
    id="effects_airdefense1", map="game/airdefense1", category="core",
    purpose="effect-heavy: twelve exploding barrels detonated during the window, gunner grenades, light-tank rockets and hyperblaster fire, dynamic lights and shadows, debris, smoke, plus the preset's post-processing",
    area="Air Defense 1 battlefield at eye height, two full turns with an explosion every 2.4 s",
    setup=("god", "notarget", "noclip"),
    pass_setup=("killMonsters", "killRagdolls", "killMoveables", "wait 10", AD1_ARENA_VIEW) + _effects_wave("pe{pass}"),
    motion=_effects_motion("pe{pass}"),
    teardown=_remove_names(_effects_wave("pe{pass}")),
    settle_ms=1500,
))
_register(Scenario(
    id="indoor_storage2", map="game/storage2", category="additional",
    purpose="tight indoor Strogg deck with dense local lights and stencil/shadow-map shadows; the map where the equal-settings regression was first measured",
    area="Storage 2 upper deck by the tactical squad spawn (-656 1264), two full turns",
    setup=("god", "notarget", "noclip"),
    pass_setup=("setviewpos -656 1264 -2688 0 0 0",),
    motion=("benchmarkViewSweep 720 {duration}",),
))
_register(Scenario(
    id="indoor_hub2", map="game/hub2", category="additional",
    purpose="large multi-level indoor hall with the densest shadow-casting light cluster of the campaign (55 shadowing lights within 700 units)",
    area="Nexus Hub 2 processing hall at the sentry spawn (3568 -5780), two full turns",
    setup=("god", "notarget", "noclip"),
    pass_setup=("setviewpos 3568 -5780 -296 0 0 0",),
    motion=("benchmarkViewSweep 720 {duration}",),
))
_register(Scenario(
    id="vehicle_walker", map="game/walker", category="additional",
    purpose="vehicle section: the player pilots the walker mech through its scripted outdoor assault (vehicle physics, cockpit, weapons, many enemies)",
    area="Walker level from the mech bay, two full turns from inside the vehicle",
    setup=("god", "notarget", "wait 30", 'script "$player1.enterVehicle( $playerWalker );"', "wait 60"),
    motion=("benchmarkViewSweep 720 {duration}",),
    passes=1,
))
_register(Scenario(
    id="transition_ad1_ad2", map="game/airdefense1", category="transition",
    purpose="level transition cost: load Air Defense 2 from inside Air Defense 1 and time the map change",
    area="map change airdefense1 -> airdefense2",
    setup=("god", "notarget"),
    motion=("waitMsec 3000",),
    settle_ms=500,
    passes=1,
    transition_map="game/airdefense2",
))
_register(Scenario(
    id="hitch_firstuse", map="game/airdefense1", category="hitch",
    purpose="first-use hitches: each event runs once after the map is live while every frame is recorded; the frame that absorbs the first use shows as the spike",
    area="Air Defense 1 battlefield, static view",
    setup=("god", "notarget", "noclip", AD1_ARENA_VIEW),
    events=(
        ("give_all", ("give all",)),
        ("spawn_gladiator", (_spawn("monster_gladiator", "hg0", (AD1_ARENA[0], AD1_ARENA[1] + 400.0, AD1_ARENA[2])),)),
        ("spawn_tank", (_spawn("monster_lt_tank", "ht0", (AD1_ARENA[0] + 300.0, AD1_ARENA[1] + 500.0, AD1_ARENA[2])),)),
        ("explosion", (_spawn("moveable_barrel_exploding1", "hb0", (AD1_ARENA[0] - 100.0, AD1_ARENA[1] + 250.0, AD1_ARENA[2])), "waitMsec 400", "damage hb0 1000")),
        ("first_shot", ("in_presentationViewProbeAttack 1", "waitMsec 250", "in_presentationViewProbeAttack 0")),
        ("scope_zoom", ("give weapon_railgun", "waitMsec 400", "testWeaponScope 1", "waitMsec 1200", "testWeaponScope 0")),
        ("flashlight", ("testFlashlight",)),
    ),
    head_only_events=("first_shot", "scope_zoom", "flashlight"),
    passes=1,
))

CORE_SET = ("outdoor_airdefense1", "outdoor_convoy1", "combat_airdefense1", "effects_airdefense1")
ALL_TIMED = CORE_SET + ("indoor_storage2", "indoor_hub2", "vehicle_walker")


# ----------------------------------------------------------------------------
# Settings profiles
# ----------------------------------------------------------------------------

@dataclass(frozen=True)
class Settings:
    name: str
    preset: str | None              # applyPerformancePreset argument, None = the build's first-launch choice
    overrides: tuple[tuple[str, str], ...] = ()
    description: str = ""


# Values of the 0.13.2 Ultra preset for targets the current Ultra sets differently, so the
# current build can be measured at the settings the 0.13.2 Ultra preset produced.
EQ_0132_ULTRA = (
    ("r_multiSamples", "8"), ("r_postAA", "1"), ("r_temporalAA", "0"),
    ("r_useShadowMap", "0"), ("r_shadowMapSize", "2048"), ("r_shadowMapPointSize", "512"), ("r_shadowMapAtlasSize", "4096"),
    ("r_shadowMapCSM", "0"), ("r_shadowMapFilterMode", "0"), ("r_shadowMapFilterRadius", "0.75"), ("r_shadowMapFilterTaps", "9"),
    ("r_shadowMapPointFilterMode", "0"), ("r_shadowMapPointFilterTaps", "9"),
    ("r_bloom", "0"), ("r_ssao", "0"), ("r_ssaoSamples", "20"), ("r_hdrToneMap", "0"),
    ("r_motionBlur", "0"), ("r_motionBlurSamples", "8"), ("r_pbrMaterials", "0"), ("r_portalsDistanceCull", "1"),
    ("s_numberOfSpeakers", "6"), ("s_quadraticFalloff", "1"), ("s_radioChatterFraction", "0.5"),
)

SETTINGS: dict[str, Settings] = {
    "own-ultra": Settings("own-ultra", "ultra", (), "the build's own Ultra preset, frame cap and vsync off"),
    "own-quality": Settings("own-quality", "quality", (), "the build's own Quality preset, frame cap and vsync off"),
    "own-enhanced": Settings("own-enhanced", "enhanced", (), "the build's own Enhanced preset, frame cap and vsync off"),
    "own-default": Settings("own-default", None, (), "whatever the build applies on a first launch (auto-detected preset), frame cap and vsync off"),
    "eq-0132-ultra": Settings("eq-0132-ultra", "ultra", EQ_0132_ULTRA, "Ultra preset, then every cvar whose effective value differs from the 0.13.2 Ultra configuration (listCvars diff, 24 values) forced to the 0.13.2 value"),
    # 0.13.2 drew no heat-haze depth test, and its Vulkan backend no soft particles: both read a copy of the scene depth.
    # Re-checked 29 November 2026: no other cvar the two builds share differs at eq-0132-ultra in a way that reaches the
    # renderer (shadow-map sizes differ with shadow maps off; r_softParticles 1 against -1 is on at Ultra either way).
    "eq-0132-ultra-work": Settings("eq-0132-ultra-work", "ultra", EQ_0132_ULTRA + (("r_softParticles", "0"), ("r_heatHazeDepthReject", "0")),
                                   "eq-0132-ultra, and the two depth-reading effects off that 0.13.2 did not draw on Vulkan: equal work, not only equal settings"),
    "own-ultra-msaa4": Settings("own-ultra-msaa4", "ultra", (("r_multiSamples", "4"),), "Ultra preset with 4x MSAA (MSAA needs a restart, so it cannot be an in-launch toggle)"),
    "own-ultra-msaa0": Settings("own-ultra-msaa0", "ultra", (("r_multiSamples", "0"),), "Ultra preset without MSAA"),
    "own-ultra-nopost": Settings("own-ultra-nopost", "ultra", (("r_ssao", "0"), ("r_bloom", "0"), ("r_hdrToneMap", "0"), ("r_motionBlur", "0"), ("r_postAA", "1")), "Ultra preset with the screen-space post chain off (SMAA medium kept), shadow maps and the preset's MSAA kept"),
    "own-ultra-msaa8": Settings("own-ultra-msaa8", "ultra", (("r_multiSamples", "8"),), "Ultra preset with 8x MSAA, the 0.13.2 Ultra sample count (a GPU with GL_MAX_SAMPLES 32 renders the preset's 16)"),
}


@dataclass
class RunConfig:
    label: str
    runtime: Path
    api: str                 # gl | vk
    settings: Settings
    savepath: Path = field(default=Path())
    exe_sha256: str = ""
    has_frame_logger: bool = False
    has_head_cheats: bool = False
    cvars: dict[str, str] = field(default_factory=dict)


# ----------------------------------------------------------------------------
# Launching
# ----------------------------------------------------------------------------

def default_basepath() -> str:
    env = os.environ.get("OPENQ4_QUAKE4_BASEPATH")
    if env:
        return env
    for candidate in DEFAULT_BASEPATH_CANDIDATES:
        if (candidate / "q4base").is_dir():
            return str(candidate)
    return ""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def common_sets(cfg: RunConfig, log_name: str, width: int, height: int, fullscreen: bool, hidden: bool,
                basepath: str, extra: Iterable[tuple[str, str]] = ()) -> list[str]:
    sets: list[tuple[str, str]] = [
        ("win_allowMultipleInstances", "1"),
        ("logFile", "2"), ("logFileName", f"logs/{log_name}"), ("developer", "1"),
        ("com_timestampPrints", "2"),
        ("com_skipLoadingContinue", "1"), ("com_loadingContinueAutoAdvance", "1"),
        ("g_autoSkipCinematics", "1"), ("com_skipLogoVideos", "1"), ("g_autoScreenshot", "0"),
        ("com_showFPS", "0"), ("in_mouse", "0"), ("s_muteUnfocused", "0"),
        ("r_swapInterval", "0"), ("com_maxfps", "0"),
        ("r_renderApi", "vulkan" if cfg.api == "vk" else "gl"),
        ("r_fullscreen", "1" if fullscreen else "0"), ("r_mode", "-1"),
        ("r_customWidth", str(width)), ("r_customHeight", str(height)),
        ("r_windowWidth", str(width)), ("r_windowHeight", str(height)),
        ("r_fullscreenDesktop", "0"), ("r_borderless", "0"), ("r_borderlessDefaultMigrated", "1"),
        ("fs_savepath", str(cfg.savepath)), ("fs_devpath", str(cfg.savepath)), ("fs_game", GAME_DIR),
    ]
    if hidden:
        sets.append(("r_hiddenWindow", "1"))
    if basepath:
        sets.append(("fs_basepath", basepath))
    sets.extend(extra)
    args: list[str] = []
    for name, value in sets:
        args += ["+set", name, value]
    return args


LAUNCH_SETTLE_S = 3.0
SUSPECT_RETRY_SETTLE_S = 10.0


def launch(cfg: RunConfig, args: list[str], timeout_s: float, sampler: "LoadSampler | None" = None,
           on_start: "Any" = None) -> dict[str, Any]:
    """Starts the client and waits for it to exit. Every launch first waits LAUNCH_SETTLE_S: an exclusive-fullscreen
    client created while the desktop is still restoring from the previous one can miss the foreground, and a client
    that is not the foreground fullscreen window renders nothing (see launch_suspect)."""
    exe = cfg.runtime / CLIENT_EXE
    time.sleep(LAUNCH_SETTLE_S)
    started = time.time()
    proc = subprocess.Popen([str(exe), *args], cwd=str(cfg.runtime), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if sampler:
        sampler.start()
    if on_start:
        on_start(proc)
    timed_out = False
    try:
        proc.wait(timeout=timeout_s)
    except subprocess.TimeoutExpired:
        timed_out = True
        proc.kill()
        proc.wait(timeout=30)
    finally:
        if sampler:
            sampler.stop()
    return {"exit_code": proc.returncode, "timed_out": timed_out, "wall_s": round(time.time() - started, 1),
            "command": [str(exe), *args]}


class LoadSampler:
    """Samples system CPU and GPU load once a second while a launch runs.

    The GPU figures come from one streaming `nvidia-smi -lms 1000` process per launch: a separate
    query per sample took 2-5 s under a fullscreen client and timed out, losing every GPU figure."""

    GPU_QUERY = "--query-gpu=utilization.gpu,clocks.sm,temperature.gpu,power.draw,memory.used"

    def __init__(self) -> None:
        self.samples: list[dict[str, Any]] = []
        self.gpu_samples: list[dict[str, Any]] = []
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._gpu_thread: threading.Thread | None = None
        self._gpu_proc: subprocess.Popen[str] | None = None
        self._nvidia = shutil.which("nvidia-smi")
        try:
            import psutil  # noqa: F401
            self._psutil = True
        except ImportError:
            self._psutil = False

    def start(self) -> None:
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()
        if self._nvidia:
            try:
                self._gpu_proc = subprocess.Popen([self._nvidia, self.GPU_QUERY, "--format=csv,noheader,nounits", "-lms", "1000"],
                                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            except OSError:
                self._gpu_proc = None
            if self._gpu_proc is not None:
                self._gpu_thread = threading.Thread(target=self._read_gpu, daemon=True)
                self._gpu_thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._gpu_proc is not None:
            self._gpu_proc.terminate()
            try:
                self._gpu_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._gpu_proc.kill()
        if self._thread:
            self._thread.join(timeout=5)
        if self._gpu_thread:
            self._gpu_thread.join(timeout=5)

    def _run(self) -> None:
        while not self._stop.is_set():
            sample: dict[str, Any] = {"t": time.time()}
            if self._psutil:
                import psutil  # type: ignore
                sample["cpu"] = psutil.cpu_percent(interval=1.0)
            else:
                time.sleep(1.0)
            self.samples.append(sample)

    def _read_gpu(self) -> None:
        assert self._gpu_proc is not None and self._gpu_proc.stdout is not None
        for line in self._gpu_proc.stdout:
            parts = [p.strip() for p in line.split(",")]
            if len(parts) < 4:
                continue
            sample = {"t": time.time(), "gpu": _num(parts[0]), "gpu_mhz": _num(parts[1]), "gpu_c": _num(parts[2]), "gpu_w": _num(parts[3])}
            if len(parts) >= 5:
                sample["gpu_mem"] = _num(parts[4])
            self.gpu_samples.append(sample)

    def summary(self, start: float | None = None, end: float | None = None) -> dict[str, Any]:
        def within(rows: list[dict[str, Any]]) -> list[dict[str, Any]]:
            return [s for s in rows if (start is None or s["t"] >= start) and (end is None or s["t"] <= end)]
        cpu_rows, gpu_rows = within(self.samples), within(self.gpu_samples)
        result: dict[str, Any] = {"samples": len(cpu_rows), "gpu_samples": len(gpu_rows)}
        for rows, keys in ((cpu_rows, ("cpu",)), (gpu_rows, ("gpu", "gpu_mhz", "gpu_c", "gpu_w", "gpu_mem"))):
            for key in keys:
                values = [r[key] for r in rows if isinstance(r.get(key), (int, float))]
                if values:
                    result[key + "_mean"] = round(statistics.fmean(values), 1)
                    result[key + "_max"] = round(max(values), 1)
        return result


def _num(text: str) -> float | None:
    try:
        return float(text)
    except ValueError:
        return None


# ----------------------------------------------------------------------------
# Config launch: apply the preset once per config and archive it
# ----------------------------------------------------------------------------

def ensure_config(cfg: RunConfig, basepath: str, width: int, height: int, fullscreen: bool, hidden: bool, out_dir: Path, force: bool) -> dict[str, Any]:
    game_dir = cfg.savepath / GAME_DIR
    game_dir.mkdir(parents=True, exist_ok=True)
    marker = game_dir / "perf_suite_config.json"
    if marker.exists() and not force:
        return json.loads(marker.read_text(encoding="utf-8"))
    settings_cfg = game_dir / "perf_settings.cfg"
    settings_cfg.write_text("".join(f"set {name} {value}\n" for name, value in cfg.settings.overrides) or "// no overrides\n", encoding="ascii")
    args = common_sets(cfg, "perf_config.log", width, height, fullscreen, hidden, basepath)
    if cfg.settings.preset:
        args += ["+applyPerformancePreset", cfg.settings.preset]
    args += ["+exec", "perf_settings.cfg", "+listCvars", "+writeConfig", CONFIG_FILE, "+wait", "90", "+quit"]
    result = launch(cfg, args, timeout_s=240)
    log = game_dir / "logs" / "perf_config.log"
    text = log.read_text(encoding="latin-1", errors="replace") if log.exists() else ""
    cvars = parse_listcvars(text)
    info = {
        "label": cfg.label, "settings": cfg.settings.name, "preset": cfg.settings.preset,
        "overrides": list(cfg.settings.overrides), "launch": result,
        "version": text.splitlines()[0].strip() if text else "",
        "config_written": (game_dir / CONFIG_FILE).exists(),
        "cvars": cvars,
    }
    marker.write_text(json.dumps(info, indent=1), encoding="utf-8")
    if log.exists():
        shutil.copy2(log, out_dir / f"{cfg.label}_config.log")
    return info


KEY_CVARS = (
    "com_performancePreset", "com_machineSpec", "com_videoRam", "com_maxfps", "r_swapInterval", "r_renderApi", "r_multiSamples", "r_postAA",
    "r_temporalAA", "r_screenFraction", "image_anisotropy", "r_useShadowMap", "r_shadowMapSize", "r_shadowMapPointSize",
    "r_shadowMapFilterMode", "r_shadowMapFilterTaps", "r_shadowMapCSM", "r_shadowMapAtlasSize", "r_bloom", "r_bloomMipCount",
    "r_ssao", "r_ssaoSamples", "r_ssaoResolution", "r_ssaoMethod", "r_hdrToneMap", "r_hdrSceneTarget", "r_motionBlur", "r_motionBlurSamples",
    "r_useLightGrid", "r_pbrMaterials", "r_portalsDistanceCull", "g_presentationInterpolation", "ui_retained", "ui_hudLayout",
    "r_vkRenderThread", "r_rendererModernVisible", "r_rendererForwardPlus", "s_useEAXReverb", "s_numberOfSpeakers",
    "r_fullscreen", "r_mode", "r_customWidth", "r_customHeight", "image_downSize", "image_usePrecompressedTextures",
    "com_preciseFrameWait", "s_asyncSampleDecode", "s_asyncStreamDecode", "image_prefetchLevelImages",
)

# listCvars prints `name<spaces>^7"value"`; com_timestampPrints adds a `[msec]` prefix.
LISTCVARS_RE = re.compile(r"^(?:\[\d+\])?\s*([A-Za-z_][A-Za-z0-9_]*)\s+(?:\^\d)?\"([^\"]*)\"\s*$", re.MULTILINE)


def parse_listcvars(text: str) -> dict[str, str]:
    cvars: dict[str, str] = {}
    for match in LISTCVARS_RE.finditer(text):
        cvars.setdefault(match.group(1), match.group(2))
    return cvars


# ----------------------------------------------------------------------------
# Measurement launch
# ----------------------------------------------------------------------------

def toggle_ladder(toggles: list[tuple[str, list[str]]], base_cvars: dict[str, str]) -> list[tuple[str, list[str]]]:
    """base0, toggle A, base1, toggle B, base2 ...; every base window restores the toggled cvars."""
    ladder: list[tuple[str, list[str]]] = [("base0", [])]
    for index, (label, commands) in enumerate(toggles):
        ladder.append((label, commands))
        restore = []
        for command in commands:
            name = command.split()[0]
            if name in base_cvars:
                restore.append(f"{name} {base_cvars[name]}")
        ladder.append((f"base{index + 1}", restore))
    return ladder


def build_scenario_cfg(scenario: Scenario, passes: int, duration_ms: int, attribution: bool, api: str, shots: bool, head_build: bool,
                       toggles: list[tuple[str, list[str]]] | None = None, base_cvars: dict[str, str] | None = None) -> list[str]:
    lines: list[str] = [f"echo PERF_LAUNCH_BEGIN {scenario.id}", "gfxInfo"]
    lines += list(scenario.setup)
    lines.append("wait 30")
    pass_count = scenario.passes or passes
    if toggles:
        for label, commands in toggle_ladder(toggles, base_cvars or {}):
            csv_name = f"diagnostics/{scenario.id}_{label}.csv"
            lines.append(f"echo PERF_PASS_SETUP {scenario.id} {label}")
            lines += [line.replace("{pass}", label) for line in scenario.pass_setup]
            lines += commands
            lines.append(f"waitMsec {scenario.settle_ms}")
            lines += ["framePacingReset", f"profileFrameWork 60000 {csv_name}", f"echo PERF_PASS_BEGIN {scenario.id} {label}"]
            motion = [line.replace("{pass}", label).replace("{duration}", str(duration_ms)) for line in scenario.motion]
            waited = sum(int(m.split()[1]) for m in motion if m.startswith("waitMsec "))
            motion.append(f"waitMsec {max(duration_ms + 1000 - waited, 500)}")
            lines += motion
            lines += ["profileFrameWork 0", f"framePacingSnapshot {scenario.id}_{label}", f"echo PERF_PASS_END {scenario.id} {label}"]
            lines += [line.replace("{pass}", label) for line in scenario.teardown]
        lines += [f"echo PERF_LAUNCH_END {scenario.id}", "listCvars", "wait 10", "quit"]
        return lines
    if scenario.events:
        for name, commands in scenario.events:
            if name in scenario.head_only_events and not head_build:
                continue
            csv_name = f"diagnostics/{scenario.id}_{name}.csv"
            lines += [f"echo PERF_EVENT_SETUP {name}", "waitMsec 1500", "framePacingReset", f"profileFrameWork 60000 {csv_name}",
                      "waitMsec 600", f"echo PERF_EVENT_FIRE {name}", *commands, "waitMsec 2500", "profileFrameWork 0",
                      f"framePacingSnapshot {scenario.id}_{name}", f"echo PERF_EVENT_END {name}"]
    else:
        for index in range(1, pass_count + 1):
            csv_name = f"diagnostics/{scenario.id}_p{index}.csv"
            lines.append(f"echo PERF_PASS_SETUP {scenario.id} {index}")
            lines += [line.replace("{pass}", str(index)) for line in scenario.pass_setup]
            lines.append(f"waitMsec {scenario.settle_ms}")
            if attribution:
                lines += ["r_rendererMetrics 1", "r_rendererGpuTimers 1"]
                if api == "vk":
                    lines.append("r_vkGpuPhaseProfile 1")
            lines += ["framePacingReset", f"profileFrameWork 60000 {csv_name}", f"echo PERF_PASS_BEGIN {scenario.id} {index}"]
            motion = [line.replace("{pass}", str(index)).replace("{duration}", str(duration_ms)) for line in scenario.motion]
            waited = sum(int(m.split()[1]) for m in motion if m.startswith("waitMsec "))
            motion.append(f"waitMsec {max(duration_ms + 1000 - waited, 500)}")
            lines += motion
            lines += ["profileFrameWork 0", f"framePacingSnapshot {scenario.id}_p{index}", f"echo PERF_PASS_END {scenario.id} {index}"]
            if attribution:
                lines += [f"rendererBenchmarkCapture diagnostics/{scenario.id}_p{index}_bench.csv", "r_rendererMetrics 0", "r_rendererGpuTimers 0"]
            if shots:
                lines += [f'screenshot "screenshots/perf/{scenario.id}_p{index}.tga"', "wait 3"]
            lines += [line.replace("{pass}", str(index)) for line in scenario.teardown]
    if scenario.transition_map:
        lines += [f"echo PERF_TRANSITION_BEGIN {scenario.transition_map}", f"map {scenario.transition_map}", "wait 60",
                  f"echo PERF_TRANSITION_END {scenario.transition_map}"]
    lines += [f"echo PERF_LAUNCH_END {scenario.id}", "listCvars", "wait 10", "quit"]
    return lines


def write_scenario_cfgs(game_dir: Path, cfg_name: str, lines: list[str], limit: int = 24576) -> list[Path]:
    """Write the scenario script as a chain of exec-linked files, each well below the console buffer.

    `exec` inserts a whole file into idCmdSystem's 64 KB text buffer at once; a long toggle ladder on
    the effects scene (every window spawns and removes 22 entities) is 73 KB as one file and was
    refused with "InsertText: buffer overflow". Files split only at window boundaries."""
    chunks: list[list[str]] = [[]]
    size = 0
    for line in lines:
        starts_window = line.startswith("echo PERF_PASS_SETUP") or line.startswith("echo PERF_EVENT_SETUP")
        if starts_window and size > limit and chunks[-1]:
            chunks.append([])
            size = 0
        chunks[-1].append(line)
        size += len(line) + 1
    stem = cfg_name[:-4] if cfg_name.endswith(".cfg") else cfg_name
    names = [cfg_name] + [f"{stem}_{index}.cfg" for index in range(1, len(chunks))]
    for stale in game_dir.glob(f"{stem}_*.cfg"):
        stale.unlink()
    paths: list[Path] = []
    for index, (name, chunk) in enumerate(zip(names, chunks)):
        body = chunk + ([f"exec {names[index + 1]}"] if index + 1 < len(names) else [])
        target = game_dir / name
        target.write_text("\n".join(body) + "\n", encoding="ascii")
        paths.append(target)
    return paths


class CpuStackSampler:
    """Runs tools/debug/cpu_sampler.py against the client once the first measured pass begins.

    `marker` is a regular expression matched against the log; `echo` prints every argument as its own
    token and com_timestampPrints prefixes each with [msec], so a literal marker never matches."""

    def __init__(self, log_path: Path, out_json: Path, seconds: float, marker: str,
                 symbol_dirs: "list[Path] | None" = None) -> None:
        self.log_path, self.out_json, self.seconds, self.marker = log_path, out_json, seconds, re.compile(marker)
        # The runtime's own directories go first on the sampler's symbol path: a staged module's embedded PDB path
        # names the build directory, whose PDB may since have been relinked (same GUID, new age) and then resolves
        # to exports only.
        self.symbol_dirs = [Path(d) for d in (symbol_dirs or [])]
        self.result: dict[str, Any] = {}
        self._thread: threading.Thread | None = None

    def __call__(self, proc: subprocess.Popen) -> None:
        self._thread = threading.Thread(target=self._run, args=(proc,), daemon=True)
        self._thread.start()

    def _run(self, proc: subprocess.Popen) -> None:
        deadline = time.time() + 240
        while time.time() < deadline and proc.poll() is None:
            if self.log_path.exists():
                try:
                    if self.marker.search(self.log_path.read_text(encoding="latin-1", errors="replace")):
                        break
                except OSError:
                    pass
            time.sleep(0.5)
        else:
            self.result = {"error": "measured pass never started"}
            return
        time.sleep(1.0)
        sampler = REPO_ROOT / "tools" / "debug" / "cpu_sampler.py"
        cmd = [sys.executable, str(sampler), "record", str(proc.pid), str(self.seconds), str(self.out_json), "--hz", "150"]
        env = dict(os.environ)
        if self.symbol_dirs:
            inherited = [p for p in env.get("_NT_SYMBOL_PATH", "").split(";") if p]
            env["_NT_SYMBOL_PATH"] = ";".join([str(d.resolve()) for d in self.symbol_dirs] + inherited)
        started = time.time()
        run = subprocess.run(cmd, capture_output=True, text=True, cwd=str(REPO_ROOT), env=env)
        self.result = {"seconds": self.seconds, "exit_code": run.returncode, "wall_s": round(time.time() - started, 1),
                       "stderr": run.stderr[-600:], "json": str(self.out_json)}
        if run.returncode == 0 and self.out_json.exists():
            report = subprocess.run([sys.executable, str(sampler), "report", str(self.out_json), "--top", "60"],
                                    capture_output=True, text=True, cwd=str(REPO_ROOT))
            self.out_json.with_suffix(".report.txt").write_text(report.stdout + report.stderr, encoding="utf-8")

    def wait(self) -> dict[str, Any]:
        if self._thread:
            self._thread.join(timeout=self.seconds + 120)
        return self.result


def run_measurement(cfg: RunConfig, scenario: Scenario, round_index: int, passes: int, duration_ms: int, basepath: str,
                    width: int, height: int, fullscreen: bool, hidden: bool, attribution: bool, shots: bool,
                    out_dir: Path, head_build: bool, cpu_sample_s: float = 0.0,
                    toggles: list[tuple[str, list[str]]] | None = None) -> dict[str, Any]:
    game_dir = cfg.savepath / GAME_DIR
    game_dir.mkdir(parents=True, exist_ok=True)
    name = f"{scenario.id}_r{round_index}"
    cfg_name = f"perf_{scenario.id}.cfg"
    lines = build_scenario_cfg(scenario, passes, duration_ms, attribution, cfg.api, shots, head_build, toggles, cfg.cvars)
    write_scenario_cfgs(game_dir, cfg_name, lines)
    for stale in (game_dir / "diagnostics").glob(f"{scenario.id}_*.csv"):
        stale.unlink()
    extra = list(cfg.settings.overrides) + [("g_autoExecAfterMapLoad", cfg_name), ("g_autoExecAfterMapLoadDelayMs", "1000")]
    args = common_sets(cfg, f"{name}.log", width, height, fullscreen, hidden, basepath, extra)
    args += ["+map", scenario.map]
    pass_count = (2 * len(toggles) + 1) if toggles else (scenario.passes or passes)
    # A window lasts as long as its scripted motion when that is longer than the requested duration
    # (the effects scene's twelve explosions take 29 s), so the timeout follows the longer of the two.
    scripted_ms = sum(int(m.split()[1]) for m in scenario.motion if m.startswith("waitMsec "))
    window_s = max(duration_ms, scripted_ms) / 1000.0 + scenario.settle_ms / 1000.0
    budget = 180 + pass_count * (window_s + 25) + (len(scenario.events) * 6 if scenario.events else 0) + (90 if scenario.transition_map else 0)
    sampler = LoadSampler()
    launch_dir = out_dir / cfg.label / scenario.id / f"round{round_index}"
    launch_dir.mkdir(parents=True, exist_ok=True)
    log = game_dir / "logs" / f"{name}.log"
    stack_sampler = None
    if cpu_sample_s > 0:
        marker = rf"PERF_PASS_BEGIN\s+(?:\[\d+\])?{re.escape(scenario.id)}\s+(?:\[\d+\])?1\b" if not scenario.events else r"PERF_EVENT_SETUP"
        stack_sampler = CpuStackSampler(log, launch_dir / "cpu_samples.json", min(cpu_sample_s, duration_ms / 1000.0 - 3), marker,
                                        [cfg.runtime, cfg.runtime / GAME_DIR])
    result = launch(cfg, args, timeout_s=budget, sampler=sampler, on_start=stack_sampler)
    if stack_sampler:
        result["cpu_sampler"] = stack_sampler.wait()
    text = log.read_text(encoding="latin-1", errors="replace") if log.exists() else ""
    if log.exists():
        shutil.copy2(log, launch_dir / "openq4.log")
    csvs: dict[str, str] = {}
    for produced in sorted((game_dir / "diagnostics").glob(f"{scenario.id}_*.csv")):
        target = launch_dir / produced.name
        shutil.move(str(produced), str(target))
        csvs[produced.stem[len(scenario.id) + 1:]] = str(target)
    for shot in sorted((game_dir / "screenshots" / "perf").glob(f"{scenario.id}_*.tga")) if shots else []:
        shutil.move(str(shot), str(launch_dir / shot.name))
    cvars = parse_listcvars(text)
    if cvars:
        (launch_dir / "cvars.txt").write_text("".join(f"{k} {v}\n" for k, v in sorted(cvars.items())), encoding="utf-8")
    record = {
        "label": cfg.label, "runtime": str(cfg.runtime), "exe_sha256": cfg.exe_sha256, "api": cfg.api,
        "key_cvars": {k: cvars.get(k) for k in KEY_CVARS if k in cvars},
        "settings": cfg.settings.name, "scenario": scenario.id, "map": scenario.map, "round": round_index,
        "version": text.splitlines()[0].strip() if text else "", "launch": result,
        "parsed": parse_log(text, scenario),
        "csv": csvs,
        "load": sampler.summary(),
        "timestamp": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
    }
    (launch_dir / "result.json").write_text(json.dumps(record, indent=1), encoding="utf-8")
    return record


SNAPSHOT_RE = re.compile(
    r"Frame pacing snapshot(?:\s+(?P<label>[^(]*?))?\s*\((?P<mode>\w+)\): bound=(?P<bound>[^,]+), samples=(?P<samples>\d+), "
    r"present=(?P<present>[\d.]+) ms \((?P<hz>[\d.]+) Hz\), p50=(?P<p50>[\d.]+) ms, p95=(?P<p95>[\d.]+) ms, "
    r"p99=(?P<p99>[\d.]+) ms, max=(?P<max>[\d.]+) ms")
LOAD_RE = re.compile(r"(\d+) msec to load ([^\s]+)")
MODE_RE = re.compile(r"MODE:\s*([^,\r\n]+),\s*(\d+)\s+x\s+(\d+)\s+(windowed|borderless|fullscreen)", re.IGNORECASE)
SWEEP_RE = re.compile(r"benchmarkViewSweep: complete, ([\d.]+) degrees over (\d+) ms")
RENDERER_RE = re.compile(r"(GL_RENDERER:.*|Vulkan: driver .*|GL_VERSION:.*|Vulkan: selected .*)")
PHASE_RE = re.compile(r"Frame work phase=(\w+) samples=(\d+) mean_ms=([\d.]+) p95_ms=([\d.]+) p99_ms=([\d.]+) max_ms=([\d.]+)")
# `echo` prints every argument as its own token and com_timestampPrints prefixes each token with [msec].
MARKER_RE = re.compile(r"PERF_(PASS|EVENT)_(SETUP|BEGIN|END|FIRE)\s+(?:\[\d+\])?([A-Za-z0-9_]+)(?:\s+(?:\[\d+\])?([A-Za-z0-9_]+))?")


def window_key(match: "re.Match[str]") -> str:
    """The trace key of a marker: p<n> for numbered passes, the label for toggle windows, the name for events."""
    if match.group(1) == "EVENT":
        return match.group(3)
    label = match.group(4) or ""
    return f"p{label}" if label.isdigit() else label


def pass_order(launch_dir: Path) -> dict[str, int]:
    """Position of every measured window in its launch, from the log (toggle ladders are not alphabetical)."""
    log = launch_dir / "openq4.log"
    if not log.exists():
        return {}
    order: dict[str, int] = {}
    for m in MARKER_RE.finditer(log.read_text(encoding="latin-1", errors="replace")):
        if m.group(2) == "BEGIN" or (m.group(1) == "EVENT" and m.group(2) == "FIRE"):
            order.setdefault(window_key(m), len(order))
    return order


def top_warnings(lines: list[str], limit: int = 8) -> list[list[Any]]:
    counts: dict[str, int] = {}
    for line in lines:
        if "WARNING:" in line:
            key = re.sub(r"^\[\d+\]", "", line).strip()
            key = re.sub(r"\d+", "#", key)[:140]
            counts[key] = counts.get(key, 0) + 1
    return [[n, k] for k, n in sorted(counts.items(), key=lambda kv: -kv[1])[:limit]]


def parse_log(text: str, scenario: Scenario) -> dict[str, Any]:
    snapshots = []
    for m in SNAPSHOT_RE.finditer(text):
        entry = {k: (float(v) if k in ("present", "hz", "p50", "p95", "p99", "max") else v) for k, v in m.groupdict().items() if v is not None}
        entry["samples"] = int(m.group("samples"))
        snapshots.append(entry)
    loads = [{"msec": int(a), "what": b} for a, b in LOAD_RE.findall(text)]
    mode = MODE_RE.search(text)
    lines = text.splitlines()
    pass_markers = {}
    for i, line in enumerate(lines):
        m = MARKER_RE.search(line)
        if m:
            pass_markers.setdefault(window_key(m), {})[m.group(2).lower()] = i
    late_loads = {}
    for key, marks in pass_markers.items():
        if "begin" in marks and "end" in marks:
            segment = lines[marks["begin"]:marks["end"]]
            late_loads[key] = sum(1 for l in segment if "non pre-cached" in l or "Loading non" in l)
    return {
        "snapshots": snapshots,
        "loads": loads,
        "mode": {"r_mode": mode.group(1).strip(), "width": int(mode.group(2)), "height": int(mode.group(3)), "kind": mode.group(4).lower()} if mode else None,
        "sweeps": [{"degrees": float(a), "ms": int(b)} for a, b in SWEEP_RE.findall(text)],
        "renderer": [m.group(1).strip() for m in RENDERER_RE.finditer(text)][:6],
        "frame_work_phases": [{"phase": p, "samples": int(n), "mean": float(a), "p95": float(b), "p99": float(c), "max": float(d)} for p, n, a, b, c, d in PHASE_RE.findall(text)],
        "late_loads_per_window": late_loads,
        "warnings": sum(1 for l in lines if "WARNING:" in l),
        "warnings_top": top_warnings(lines),
        "errors": [l.strip()[:200] for l in lines if "ERROR:" in l or "FATAL" in l][:20],
        "level_load_lines": [l.strip()[:200] for l in lines if "Map load phases" in l or "Map media phases" in l or "Game media" in l][:12],
    }


# ----------------------------------------------------------------------------
# Frame-time statistics
# ----------------------------------------------------------------------------

def read_frame_intervals(path: Path) -> tuple[list[float], list[dict[str, float]]]:
    rows: list[dict[str, float]] = []
    with path.open(newline="") as handle:
        for row in csv.DictReader(handle):
            try:
                rows.append({k: float(v) for k, v in row.items()})
            except (TypeError, ValueError):
                continue
    intervals: list[float] = []
    for a, b in zip(rows, rows[1:]):
        if "startMs" in a and "startMs" in b and b["startMs"] > a["startMs"]:
            intervals.append(b["startMs"] - a["startMs"])
        else:
            intervals.append(a.get("totalMs", 0.0) + a.get("gapMs", 0.0))
    return intervals, rows


def percentile(sorted_values: list[float], fraction: float) -> float:
    if not sorted_values:
        return float("nan")
    index = min(len(sorted_values) - 1, max(0, int(math.ceil(len(sorted_values) * fraction)) - 1))
    return sorted_values[index]


def frame_stats(intervals: list[float], rows: list[dict[str, float]] | None = None) -> dict[str, float]:
    if len(intervals) < 2:
        return {}
    ordered = sorted(intervals)
    mean = statistics.fmean(intervals)
    if mean <= 0.0:
        return {}
    median = ordered[len(ordered) // 2]
    slowest_1pct = ordered[max(1, int(len(ordered) * 0.01)) * -1:]
    slowest_01pct = ordered[max(1, int(len(ordered) * 0.001)) * -1:]
    hitches = [i for i in intervals if i > 2.0 * median]
    stats = {
        "frames": len(intervals),
        "seconds": round(sum(intervals) / 1000.0, 2),
        "mean_ms": round(mean, 3), "fps_avg": round(1000.0 / mean, 1),
        "median_ms": round(median, 3),
        "p95_ms": round(percentile(ordered, 0.95), 3),
        "p99_ms": round(percentile(ordered, 0.99), 3), "fps_1pct_low": round(1000.0 / percentile(ordered, 0.99), 1),
        "p999_ms": round(percentile(ordered, 0.999), 3), "fps_01pct_low": round(1000.0 / percentile(ordered, 0.999), 1),
        "fps_1pct_low_avg": round(1000.0 / statistics.fmean(slowest_1pct), 1),
        "fps_01pct_low_avg": round(1000.0 / statistics.fmean(slowest_01pct), 1),
        "max_ms": round(ordered[-1], 3),
        "stdev_ms": round(statistics.pstdev(intervals), 3),
        "cv_pct": round(100.0 * statistics.pstdev(intervals) / mean, 1),
        "hitch_frames": len(hitches),
        "hitch_ms_total": round(sum(hitches), 1),
    }
    if rows:
        # Mean main-thread phase split of the frame (the profileFrameWork columns): the game tic and
        # presentation run in `session`, the renderer front end, backend and swap in `draw`.
        for column, name in (("sessionMs", "session_ms"), ("drawMs", "draw_ms"), ("waitMs", "wait_ms"), ("eventsMs", "events_ms")):
            values = [r[column] for r in rows if column in r]
            if values:
                stats[name] = round(statistics.fmean(values), 3)
    return stats


def hitch_list(intervals: list[float], rows: list[dict[str, float]], limit: int = 50) -> list[dict[str, float]]:
    if len(intervals) < 2:
        return []
    median = sorted(intervals)[len(intervals) // 2]
    t = 0.0
    hitches = []
    for i, interval in enumerate(intervals):
        if interval > 2.0 * median:
            entry = {"t_s": round(t / 1000.0, 3), "ms": round(interval, 2), "frame": int(rows[i].get("frame", i))}
            for key in ("gapMs", "waitMs", "eventsMs", "configurationMs", "commandsMs", "sessionMs", "drawMs", "tailMs"):
                if key in rows[i]:
                    entry[key] = round(rows[i][key], 2)
            hitches.append(entry)
        t += interval
    hitches.sort(key=lambda h: -h["ms"])
    return hitches[:limit]


# ----------------------------------------------------------------------------
# Commands
# ----------------------------------------------------------------------------

def parse_config_arg(text: str) -> RunConfig:
    label, _, rest = text.partition("=")
    if not rest:
        raise SystemExit(f"--config needs LABEL=RUNTIME:API:SETTINGS, got {text!r}")
    parts = rest.rsplit(":", 2)
    if len(parts) != 3:
        raise SystemExit(f"--config needs LABEL=RUNTIME:API:SETTINGS, got {text!r}")
    runtime, api, settings = parts
    if api not in ("gl", "vk"):
        raise SystemExit(f"api must be gl or vk in {text!r}")
    profile = settings_from_spec(settings)
    path = Path(runtime)
    if not path.is_absolute():
        path = (REPO_ROOT / path).resolve()
    if not (path / CLIENT_EXE).is_file():
        raise SystemExit(f"runtime {path} has no {CLIENT_EXE}")
    return RunConfig(label=label, runtime=path, api=api, settings=profile)


SETTINGS_SPEC_PRESET_RE = re.compile(r"[a-z][a-z0-9]*")
SETTINGS_SPEC_CVAR_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
SETTINGS_SPEC_VALUE_RE = re.compile(r"[-A-Za-z0-9_.]+")


def settings_from_spec(spec: str) -> Settings:
    """A named profile, or an ad-hoc `<preset>[+cvar=value...]` recipe (e.g. `quality+r_multiSamples=2`)
    for screening preset candidates without a rebuild; the preset is applied, then the overrides."""
    if spec in SETTINGS:
        return SETTINGS[spec]
    preset, *pairs = spec.split("+")
    if not SETTINGS_SPEC_PRESET_RE.fullmatch(preset):
        raise SystemExit(f"unknown settings profile {spec!r}; choose from {', '.join(SETTINGS)} or <preset>[+cvar=value...]")
    overrides: list[tuple[str, str]] = []
    for pair in pairs:
        name, sep, value = pair.partition("=")
        if not sep or not SETTINGS_SPEC_CVAR_RE.fullmatch(name) or not SETTINGS_SPEC_VALUE_RE.fullmatch(value):
            raise SystemExit(f"settings spec {spec!r}: {pair!r} is not cvar=value")
        overrides.append((name, value))
    described = f"the build's {preset} preset" + (f" with {len(overrides)} overrides" if overrides else "")
    return Settings(spec, preset, tuple(overrides), described + ", frame cap and vsync off")


def select_scenarios(spec: str) -> list[Scenario]:
    if spec == "core":
        ids = list(CORE_SET)
    elif spec == "timed":
        ids = list(ALL_TIMED)
    elif spec == "all":
        ids = list(SCENARIOS)
    else:
        ids = [s.strip() for s in spec.split(",") if s.strip()]
    missing = [i for i in ids if i not in SCENARIOS]
    if missing:
        raise SystemExit(f"unknown scenarios: {missing}; known: {', '.join(SCENARIOS)}")
    return [SCENARIOS[i] for i in ids]


def cmd_list(_: argparse.Namespace) -> int:
    print("Scenarios:")
    for s in SCENARIOS.values():
        print(f"  {s.id:22s} [{s.category:10s}] {s.map:18s} {s.purpose}")
        print(f"  {'':22s} area: {s.area}")
    print("\nSettings profiles:")
    for s in SETTINGS.values():
        print(f"  {s.name:16s} preset={s.preset!s:8s} overrides={len(s.overrides):2d}  {s.description}")
    return 0


def cmd_run(args: argparse.Namespace) -> int:
    configs = [parse_config_arg(c) for c in args.config]
    scenarios = select_scenarios(args.scenarios)
    out_dir = Path(args.output) if args.output else REPO_ROOT / ".tmp" / "perf-suite" / dt.datetime.now().strftime("%Y%m%d-%H%M%S")
    out_dir = out_dir if out_dir.is_absolute() else (REPO_ROOT / out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    basepath = args.basepath if args.basepath is not None else default_basepath()
    width, height = args.width, args.height
    fullscreen = not args.windowed and not args.hidden
    for cfg in configs:
        cfg.savepath = out_dir / cfg.label / "save"
        cfg.exe_sha256 = sha256_file(cfg.runtime / CLIENT_EXE)
        cfg.has_frame_logger = b"profileFrameWork" in (cfg.runtime / CLIENT_EXE).read_bytes()
        cfg.has_head_cheats = is_head_build(cfg)
    plan = {
        "created": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
        "configs": [{"label": c.label, "runtime": str(c.runtime), "api": c.api, "settings": c.settings.name, "exe_sha256": c.exe_sha256,
                     "frame_logger": c.has_frame_logger, "head_cheats": c.has_head_cheats} for c in configs],
        "scenarios": [s.id for s in scenarios], "rounds": args.rounds, "passes": args.passes, "duration_ms": args.duration_ms,
        "display": {"width": width, "height": height, "fullscreen": fullscreen, "hidden": args.hidden},
        "basepath": basepath, "attribution": args.attribution, "host": host_identity(),
    }
    (out_dir / "plan.json").write_text(json.dumps(plan, indent=1), encoding="utf-8")
    if args.dry_run:
        for s in scenarios:
            print(f"--- {s.id} cfg ---")
            print("\n".join(build_scenario_cfg(s, args.passes, args.duration_ms, args.attribution, configs[0].api, args.shots, True,
                                                parse_toggles(args.toggle), {})))
        return 0
    summary_path = out_dir / "summary.jsonl"
    toggles = parse_toggles(args.toggle)
    for cfg in configs:
        info = ensure_config(cfg, basepath, width, height, fullscreen, args.hidden, out_dir, args.reconfigure)
        cfg.cvars = info.get("cvars", {})
        print(f"[config] {cfg.label}: {info.get('version')!r} preset={info.get('preset')} config_written={info.get('config_written')} cvars={len(cfg.cvars)}", flush=True)
    for round_index in range(1, args.rounds + 1):
        for scenario in scenarios:
            for cfg in configs:
                record = run_measurement(cfg, scenario, round_index, args.passes, args.duration_ms, basepath, width, height,
                                         fullscreen, args.hidden, args.attribution, args.shots, out_dir, cfg.has_head_cheats,
                                         args.cpu_sample, toggles)
                retries = 0
                while launch_suspect(record) and retries < args.max_retries:
                    # The launch did not render (see launch_suspect): keep its files aside and launch it again.
                    retries += 1
                    launch_dir = out_dir / cfg.label / scenario.id / f"round{round_index}"
                    quarantine = launch_dir.with_name(f"round{round_index}_suspect{retries}")
                    if quarantine.exists():
                        shutil.rmtree(quarantine)
                    shutil.move(str(launch_dir), str(quarantine))
                    record["quarantine"] = str(quarantine)
                    with (out_dir / "suspects.jsonl").open("a", encoding="utf-8") as handle:
                        handle.write(json.dumps(record) + "\n")
                    print(f"[retry {retries}/{args.max_retries}] {scenario.id} {cfg.label} r{round_index}: {launch_suspect(record)}", flush=True)
                    time.sleep(SUSPECT_RETRY_SETTLE_S)
                    record = run_measurement(cfg, scenario, round_index, args.passes, args.duration_ms, basepath, width, height,
                                             fullscreen, args.hidden, args.attribution, args.shots, out_dir, cfg.has_head_cheats,
                                             args.cpu_sample, toggles)
                record["retries"] = retries
                with summary_path.open("a", encoding="utf-8") as handle:
                    handle.write(json.dumps(record) + "\n")
                snaps = record["parsed"]["snapshots"]
                brief = " | ".join(f"{s.get('label', '?')}: {s['hz']:.0f} Hz p99 {s['p99']:.1f}" for s in snaps) or "no snapshot"
                flags = (" TIMEOUT" if record["launch"]["timed_out"] else "") + (f" RETRIED x{retries}" if retries else "") \
                    + (" SUSPECT" if launch_suspect(record) else "")
                print(f"[r{round_index}] {scenario.id:22s} {cfg.label:12s} {brief} (wall {record['launch']['wall_s']}s){flags}", flush=True)
    print(f"done: {out_dir}")
    return 0


def parse_toggles(items: list[str]) -> list[tuple[str, list[str]]]:
    """--toggle LABEL=cmd1;cmd2 -> [(label, [cmd1, cmd2])]; labels must be console-safe (no '-')."""
    toggles = []
    for item in items:
        label, _, rest = item.partition("=")
        if not rest or not re.fullmatch(r"[A-Za-z0-9_]+", label):
            raise SystemExit(f"--toggle needs LABEL=cmd1;cmd2 with an alphanumeric label, got {item!r}")
        toggles.append((label, [c.strip() for c in rest.split(";") if c.strip()]))
    return toggles


def is_head_build(cfg: RunConfig) -> bool:
    """True when the runtime's game module has the HEAD-only hitch triggers."""
    dll = cfg.runtime / GAME_DIR / "game_x64.dll"
    if not dll.is_file():
        return False
    data = dll.read_bytes()
    return b"testWeaponScope" in data


def host_identity() -> dict[str, Any]:
    info: dict[str, Any] = {"platform": sys.platform, "python": sys.version.split()[0]}
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=name,driver_version,memory.total", "--format=csv,noheader"],
                             capture_output=True, text=True, timeout=10).stdout.strip()
        info["gpu"] = out
    except Exception:
        pass
    if os.name == "nt":
        try:
            out = subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                                  "(Get-CimInstance Win32_Processor).Name; (Get-CimInstance Win32_OperatingSystem).Version; "
                                  "[math]::Round((Get-CimInstance Win32_PhysicalMemory | Measure-Object Capacity -Sum).Sum/1GB)"],
                                 capture_output=True, text=True, timeout=30).stdout.split("\n")
            parts = [p.strip() for p in out if p.strip()]
            if len(parts) >= 3:
                info.update({"cpu": parts[0], "os": parts[1], "ram_gb": parts[2]})
        except Exception:
            pass
    return info


# ----------------------------------------------------------------------------
# Report
# ----------------------------------------------------------------------------

def load_records(run_dirs: list[Path], name: str = "summary.jsonl") -> list[dict[str, Any]]:
    """The run's launch records; `suspects.jsonl` holds the launches the run retried (files under round<N>_suspect<k>)."""
    records = []
    for run_dir in run_dirs:
        summary = run_dir / name
        if summary.exists():
            for line in summary.read_text(encoding="utf-8").splitlines():
                if line.strip():
                    rec = json.loads(line)
                    rec["_run_dir"] = str(run_dir)
                    records.append(rec)
    return records


def analyse(records: list[dict[str, Any]]) -> list[dict[str, Any]]:
    rows = []
    for rec in records:
        order: dict[str, int] | None = None
        for key, path in rec.get("csv", {}).items():
            p = Path(path)
            if not p.exists() or key.endswith("_bench"):
                continue
            intervals, raw = read_frame_intervals(p)
            stats = frame_stats(intervals, raw)
            if not stats:
                continue
            if order is None:
                order = pass_order(p.parent)
            snapshot = next((s for s in rec["parsed"]["snapshots"] if s.get("label", "").endswith(key)), None)
            rows.append({
                "label": rec["label"], "api": rec["api"], "settings": rec["settings"], "scenario": rec["scenario"],
                "round": rec["round"], "pass": key, "cold": key in ("p1",) or key.startswith("p1_") or rec["scenario"].startswith("hitch"),
                "order": order.get(key, 999), "exe": rec.get("exe_sha256", ""),
                "stats": stats, "snapshot": snapshot, "hitches": hitch_list(intervals, raw), "csv": path,
                "load": rec.get("load", {}), "version": rec.get("version", ""),
            })
    return rows


def aggregate(rows: list[dict[str, Any]]) -> dict[tuple[str, str, str, str], dict[str, Any]]:
    groups: dict[tuple[str, str, str, str], list[dict[str, Any]]] = {}
    for row in rows:
        kind = "cold" if row["cold"] else ("warm" if re.fullmatch(r"p\d+", row["pass"]) else row["pass"])
        groups.setdefault((row["scenario"], row["label"], row["api"], kind), []).append(row)
    result = {}
    for key, members in groups.items():
        def med(name: str) -> float:
            return round(statistics.median(m["stats"][name] for m in members), 2)
        result[key] = {
            "passes": len(members), "fps_avg": med("fps_avg"), "fps_1pct_low": med("fps_1pct_low"), "fps_01pct_low": med("fps_01pct_low"),
            "p99_ms": med("p99_ms"), "p999_ms": med("p999_ms"), "max_ms": round(max(m["stats"]["max_ms"] for m in members), 2),
            "mean_ms": med("mean_ms"), "stdev_ms": med("stdev_ms"), "cv_pct": med("cv_pct"),
            "hitch_frames": round(statistics.median(m["stats"]["hitch_frames"] for m in members), 1),
            "session_ms": round(statistics.median(m["stats"].get("session_ms", 0.0) for m in members), 3),
            "draw_ms": round(statistics.median(m["stats"].get("draw_ms", 0.0) for m in members), 3),
            "spread_fps_avg": [round(min(m["stats"]["fps_avg"] for m in members), 1), round(max(m["stats"]["fps_avg"] for m in members), 1)],
            "cpu_mean": statistics.median([m["load"].get("cpu_mean", 0.0) for m in members]) if members else 0.0,
            "gpu_mean": statistics.median([m["load"]["gpu_mean"] for m in members if "gpu_mean" in m["load"]] or [0.0]),
            "gpu_mem_max": max([m["load"]["gpu_mem_max"] for m in members if "gpu_mem_max" in m["load"]] or [0.0]),
            "exe": members[0]["exe"], "settings": members[0]["settings"],
        }
    return result


def comparison_lines(groups: dict[tuple[str, str, str, str], dict[str, Any]], baseline: str | None,
                     target_avg: float, target_low: float) -> list[str]:
    """Per scenario, API and pass kind: every build against the baseline build, the settings/code split and target factors."""
    labels = sorted({k[1] for k in groups})
    if not labels:
        return []
    base = baseline or next((l for l in labels if l.startswith("v0132")), labels[0])
    exe_of = {k[1]: g["exe"] for k, g in groups.items()}
    settings_of = {k[1]: g["settings"] for k, g in groups.items()}
    lines = ["## Build comparison", "",
             f"Deltas are against `{base}`. Avg fps = 1000 / mean frame time, 1% low = 1000 / p99, 0.1% low = 1000 / p99.9, "
             f"each the median over the passes of the group; worst = the longest frame of any pass. The last column is the "
             f"speed-up the build still needs for {target_avg:.0f} fps average / {target_low:.0f} fps 1% low.", ""]
    for api in sorted({k[2] for k in groups}):
        for scenario in sorted({k[0] for k in groups if k[2] == api}):
            for kind in ("cold", "warm"):
                cells = {l: groups[(scenario, l, api, kind)] for l in labels if (scenario, l, api, kind) in groups}
                if not cells:
                    continue
                b = cells.get(base)
                lines += [f"### {scenario} / {api} / {kind}", "",
                          "| build | passes | avg fps | 1% low | 0.1% low | mean ms | session ms | draw ms | p99 ms | worst ms | stdev ms | CV % | CPU % | GPU % | VRAM MiB | avg vs base | 1% low vs base | needs |",
                          "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
                for label, g in cells.items():
                    d_avg = d_low = ""
                    if b and label != base and b["fps_avg"] and b["fps_1pct_low"]:
                        d_avg = f"{100.0 * (g['fps_avg'] / b['fps_avg'] - 1):+.1f}%"
                        d_low = f"{100.0 * (g['fps_1pct_low'] / b['fps_1pct_low'] - 1):+.1f}%"
                    need = f"x{target_avg / g['fps_avg']:.2f} / x{target_low / g['fps_1pct_low']:.2f}" if g["fps_avg"] and g["fps_1pct_low"] else ""
                    vram = f"{g['gpu_mem_max']:.0f}" if g.get("gpu_mem_max") else "-"
                    gpu = f"{g['gpu_mean']:.0f}" if g.get("gpu_mean") else "-"
                    lines.append(f"| {label} | {g['passes']} | {g['fps_avg']:.1f} ({g['spread_fps_avg'][0]:.0f}-{g['spread_fps_avg'][1]:.0f}) | {g['fps_1pct_low']:.1f} | {g['fps_01pct_low']:.1f} | "
                                 f"{g['mean_ms']:.2f} | {g['session_ms']:.2f} | {g['draw_ms']:.2f} | {g['p99_ms']:.2f} | {g['max_ms']:.1f} | {g['stdev_ms']:.2f} | {g['cv_pct']:.1f} | {g['cpu_mean']:.0f} | {gpu} | {vram} | {d_avg} | {d_low} | {need} |")
                lines.append("")
                if b:
                    # A build measured at the baseline's settings (eq-*) isolates its code from its own preset.
                    for eq_label, eq in cells.items():
                        if eq_label == base or not settings_of.get(eq_label, "").startswith("eq-"):
                            continue
                        own = next((l for l, h in cells.items() if l not in (base, eq_label) and exe_of.get(l) == exe_of.get(eq_label)
                                    and settings_of.get(l) == settings_of.get(base)), None)
                        code = eq["mean_ms"] - b["mean_ms"]
                        phases = f" Phase split of the code share: session {eq['session_ms'] - b['session_ms']:+.2f} ms, draw {eq['draw_ms'] - b['draw_ms']:+.2f} ms."
                        if own:
                            o = cells[own]
                            lines.append(f"Gap `{own}` - `{base}`: {o['mean_ms'] - b['mean_ms']:+.2f} ms/frame = settings {o['mean_ms'] - eq['mean_ms']:+.2f} ms "
                                         f"(`{own}` - `{eq_label}`) + code {code:+.2f} ms (`{eq_label}` - `{base}`, {100.0 * code / b['mean_ms']:+.1f}%)." + phases)
                        else:
                            lines.append(f"Code share `{eq_label}` - `{base}`: {code:+.2f} ms/frame ({100.0 * code / b['mean_ms']:+.1f}%)." + phases)
                        lines.append("")
    return lines


def ladder_lines(rows: list[dict[str, Any]]) -> list[str]:
    """Feature ladders: each toggle window against the mean of its neighbouring base windows in the same launch."""
    windows = [r for r in rows if not re.fullmatch(r"p\d+", r["pass"]) and not r["scenario"].startswith("hitch")]
    if not windows:
        return []
    launches: dict[tuple[str, str, str, int], list[dict[str, Any]]] = {}
    for r in windows:
        launches.setdefault((r["api"], r["scenario"], r["label"], r["round"]), []).append(r)
    lines = ["## Feature ladders (one launch, windows in order; each toggle against the mean of its neighbouring base windows)", ""]
    for key in sorted(launches):
        seq = sorted(launches[key], key=lambda r: r["order"])
        bases = [r for r in seq if r["pass"].startswith("base")]
        lines += [f"### {key[1]} / {key[0]} / {key[2]} round {key[3]}", "",
                  "base windows (mean ms): " + ", ".join(f"{r['pass']} {r['stats']['mean_ms']:.2f}" for r in bases), "",
                  "| window | mean ms | session ms | draw ms | avg fps | 1% low | p99 ms | worst ms | delta ms vs bases | delta % | fps gain |",
                  "|---|---|---|---|---|---|---|---|---|---|---|"]
        for r in seq:
            s = r["stats"]
            if r["pass"].startswith("base"):
                continue
            before = [b for b in bases if b["order"] < r["order"]]
            after = [b for b in bases if b["order"] > r["order"]]
            neighbours = ([before[-1]] if before else []) + ([after[0]] if after else [])
            if neighbours:
                ref = statistics.fmean(n["stats"]["mean_ms"] for n in neighbours)
                delta = s["mean_ms"] - ref
                gain = 1000.0 / s["mean_ms"] - 1000.0 / ref
                lines.append(f"| {r['pass']} | {s['mean_ms']:.2f} | {s.get('session_ms', 0.0):.2f} | {s.get('draw_ms', 0.0):.2f} | {s['fps_avg']:.1f} | {s['fps_1pct_low']:.1f} | {s['p99_ms']:.2f} | {s['max_ms']:.1f} | {delta:+.2f} | {100.0 * delta / ref:+.1f}% | {gain:+.1f} |")
            else:
                lines.append(f"| {r['pass']} | {s['mean_ms']:.2f} | {s.get('session_ms', 0.0):.2f} | {s.get('draw_ms', 0.0):.2f} | {s['fps_avg']:.1f} | {s['fps_1pct_low']:.1f} | {s['p99_ms']:.2f} | {s['max_ms']:.1f} | | | |")
        lines.append("")
    return lines


IDLE_GPU_PERCENT = 20.0


def launch_suspect(rec: dict[str, Any]) -> str:
    """Why a launch's figures should not be trusted, or an empty string. A measured launch whose GPU stayed idle
    (mean utilization below IDLE_GPU_PERCENT over at least 30 samples) was not the foreground fullscreen window:
    the engine then draws nothing and the present paces the frame at roughly 45 Hz, whatever the settings."""
    ld = rec.get("load", {})
    gpu = ld.get("gpu_mean")
    if "r_hiddenWindow" in rec.get("launch", {}).get("command", []):
        return ""  # a hidden window presents at 60 Hz with little GPU load by design
    if isinstance(gpu, (int, float)) and ld.get("gpu_samples", 0) >= 30 and gpu < IDLE_GPU_PERCENT and rec.get("csv"):
        return f"GPU idle ({gpu:.0f}% mean): the client was not the foreground fullscreen window; frames are present pacing, not rendering"
    return ""


def warning_lines(records: list[dict[str, Any]], dropped: list[dict[str, Any]] | None = None,
                  retried: list[dict[str, Any]] | None = None) -> list[str]:
    suspects = [(rec, launch_suspect(rec)) for rec in records]
    suspects = [(rec, why) for rec, why in suspects if why]
    if not suspects and not dropped and not retried:
        return []

    def item(rec: dict[str, Any]) -> str:
        return f"- `{rec['label']}` {rec['api']} {rec['scenario']} round {rec['round']}: {launch_suspect(rec)}."

    lines = ["## Warnings", ""]
    if suspects:
        lines += ["Launches whose figures appear in the tables below but should not be trusted:", ""]
        lines += [item(rec) for rec, _ in suspects] + [""]
    if dropped:
        lines += ["Launches left out of this report (`--drop-suspect`):", ""] + [item(rec) for rec in dropped] + [""]
    if retried:
        lines += ["Launches the run repeated (the first attempt's files are under `round<N>_suspect<k>`):", ""]
        lines += [item(rec) for rec in retried] + [""]
    return lines


def launch_load_lines(records: list[dict[str, Any]]) -> list[str]:
    lines = ["## Launch load (system CPU and GPU sampled once a second over the whole launch)", "",
             "| build | api | scenario | round | wall s | exit | CPU % mean/max | GPU % mean/max | GPU MHz mean | GPU C max | GPU W mean | VRAM MiB max | note |",
             "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for rec in records:
        ld = rec.get("load", {})
        launch = rec.get("launch", {})
        exit_text = f"{launch.get('exit_code')}{' TIMEOUT' if launch.get('timed_out') else ''}"

        def f(key: str, fmt: str = "{:.0f}") -> str:
            return fmt.format(ld[key]) if isinstance(ld.get(key), (int, float)) else "-"

        lines.append(f"| {rec['label']} | {rec['api']} | {rec['scenario']} | {rec['round']} | {launch.get('wall_s', '')} | {exit_text} | "
                     f"{f('cpu_mean')}/{f('cpu_max')} | {f('gpu_mean')}/{f('gpu_max')} | {f('gpu_mhz_mean')} | {f('gpu_c_max')} | {f('gpu_w_mean')} | {f('gpu_mem_max')} | {launch_suspect(rec)} |")
    lines.append("")
    return lines


METRICS_SUMMARY_RE = re.compile(
    r"rendererMetrics summary tier=(?P<tier>\S+) fe=(?P<fe>\d+)ms visibility=(?P<visibility>\d+)ms packet=(?P<packet>\d+)ms "
    r"graph=(?P<graph>\d+)ms submit=(?P<submit>\d+)ms be=(?P<be>\d+)ms present=(?P<present>\d+)ms gpu=(?P<gpu>\S+) "
    r"views=(?P<views>\d+) ents=(?P<ents>\d+) lights=(?P<lights>\d+) draws=(?P<draws>\d+)")


def attribution_lines(records: list[dict[str, Any]]) -> list[str]:
    """Renderer attribution of the --attribution launches: the 256-frame benchmark capture written after each pass
    (CPU front end / submit / backend / present and the delayed whole-frame GPU time per frame) and the periodic
    `rendererMetrics summary` lines of the launch."""
    bench_rows: list[str] = []
    metric_rows: list[str] = []
    for rec in records:
        for key, path in sorted(rec.get("csv", {}).items()):
            if not key.endswith("_bench") or not Path(path).exists():
                continue
            with Path(path).open(newline="") as handle:
                rows = [r for r in csv.DictReader(handle)]
            if not rows:
                continue

            def med(column: str, scale: float = 1.0, valid: str | None = None) -> str:
                values = []
                for r in rows:
                    if valid and r.get(valid, "0") != "1":
                        continue
                    try:
                        values.append(float(r[column]) * scale)
                    except (KeyError, ValueError):
                        pass
                return f"{statistics.median(values):.2f}" if values else "-"
            gpu_valid = sum(1 for r in rows if r.get("gpuValid") == "1")
            bench_rows.append(f"| {rec['label']} | {rec['api']} | {rec['scenario']} | {rec['round']} | {key[:-6]} | {len(rows)} | {med('cpuUs', 0.001)} | "
                              f"{med('frontEndMs')} | {med('submitMs')} | {med('backendMs')} | {med('presentMs')} | {med('swapUs', 0.001)} | "
                              f"{med('frameFenceWaitUs', 0.001)} | {med('gpuUs', 0.001, 'gpuValid')} ({gpu_valid}) |")
        launch_dir = next((Path(p).parent for p in rec.get("csv", {}).values()), None)
        log = launch_dir / "openq4.log" if launch_dir else None
        if log and log.exists():
            found = [m.groupdict() for m in METRICS_SUMMARY_RE.finditer(log.read_text(encoding="latin-1", errors="replace"))]
            if found:
                def m(name: str) -> str:
                    return f"{statistics.median(int(f[name]) for f in found):.0f}"
                gpu = [f["gpu"] for f in found if f["gpu"].endswith("ms")]
                gpu_text = f"{statistics.median(int(g[:-2]) for g in gpu):.0f}" if gpu else "-"
                metric_rows.append(f"| {rec['label']} | {rec['api']} | {rec['scenario']} | {rec['round']} | {len(found)} | {found[0]['tier']} | {m('fe')} | {m('visibility')} | "
                                   f"{m('packet')} | {m('graph')} | {m('submit')} | {m('be')} | {m('present')} | {gpu_text} | {m('views')} | {m('ents')} | {m('lights')} | {m('draws')} |")
    lines: list[str] = []
    if bench_rows:
        lines += ["## Renderer attribution: benchmark capture (median of the 256 retained frames after each pass, ms)", "",
                  "| build | api | scenario | round | pass | frames | cpu frame | front end | submit | backend | present | swap | fence wait | gpu (valid frames) |",
                  "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|", *bench_rows, ""]
    if metric_rows:
        lines += ["## Renderer attribution: rendererMetrics summaries (median over the launch, integer ms)", "",
                  "| build | api | scenario | round | summaries | tier | fe | visibility | packet | graph | submit | be | present | gpu | views | ents | lights | draws |",
                  "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|", *metric_rows, ""]
    return lines


def snapshot_lines(records: list[dict[str, Any]], baseline: str | None) -> list[str]:
    """Engine pacing snapshots per pass (`framePacingSnapshot`: present interval mean and Hz, integer-ms percentiles):
    the only timing on builds without the frame logger, and a cross-check on the others. Groups by scenario, build,
    API and pass kind; deltas against the baseline build."""
    groups: dict[tuple[str, str, str, str], list[dict[str, Any]]] = {}
    for rec in records:
        for snap in rec["parsed"].get("snapshots", []):
            label = snap.get("label", "")
            window = label.rsplit("_", 1)[-1] if "_" in label else label
            kind = "cold" if window == "p1" else ("warm" if re.fullmatch(r"p\d+", window) else window)
            groups.setdefault((rec["scenario"], rec["label"], rec["api"], kind), []).append(snap)
    if not groups:
        return []
    labels = sorted({k[1] for k in groups})
    base = baseline or next((l for l in labels if l.startswith("v0132")), labels[0])
    lines = ["## Pacing snapshot comparison (engine `framePacingSnapshot`; present = mean frame interval)", "",
             f"Deltas against `{base}`. Builds without the frame logger (the 0.13.2 release binary, unpatched bisection commits) have only these figures; percentiles are integer milliseconds there.", "",
             "| scenario | api | kind | build | passes | present ms | Hz | p50 ms | p95 ms | p99 ms | max ms | present vs base | Hz vs base |",
             "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for scenario in sorted({k[0] for k in groups}):
        for api in sorted({k[2] for k in groups if k[0] == scenario}):
            for kind in sorted({k[3] for k in groups if k[0] == scenario and k[2] == api}, key=lambda k: (k not in ("cold", "warm"), k)):
                cells = {l: groups[(scenario, l, api, kind)] for l in labels if (scenario, l, api, kind) in groups}
                b = cells.get(base)

                def med(snaps: list[dict[str, Any]], key: str) -> float:
                    return statistics.median(s[key] for s in snaps if isinstance(s.get(key), (int, float)))
                for label, snaps in cells.items():
                    present, hz = med(snaps, "present"), med(snaps, "hz")
                    d_present = d_hz = ""
                    if b and label != base:
                        bp, bh = med(b, "present"), med(b, "hz")
                        d_present = f"{present - bp:+.2f} ({100.0 * (present / bp - 1):+.1f}%)" if bp else ""
                        d_hz = f"{100.0 * (hz / bh - 1):+.1f}%" if bh else ""
                    lines.append(f"| {scenario} | {api} | {kind} | {label} | {len(snaps)} | {present:.2f} | {hz:.1f} | {med(snaps, 'p50'):.1f} | {med(snaps, 'p95'):.1f} | "
                                 f"{med(snaps, 'p99'):.1f} | {max(s['max'] for s in snaps):.1f} | {d_present} | {d_hz} |")
    lines.append("")
    return lines


def write_svg(path: Path, series: list[tuple[str, list[float]]], title: str, y_max: float | None = None) -> None:
    width, height, left, bottom, top, right = 960, 320, 60, 40, 30, 20
    plot_w, plot_h = width - left - right, height - top - bottom
    all_values = [v for _, values in series for v in values]
    if not all_values:
        return
    y_max = y_max or min(max(all_values), max(sorted(all_values)[int(len(all_values) * 0.999)] * 1.5, 1.0))
    x_max = max(len(values) for _, values in series)
    colours = ["#1f77b4", "#d62728", "#2ca02c", "#ff7f0e", "#9467bd", "#8c564b"]
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" font-family="sans-serif" font-size="12">',
             f'<rect width="{width}" height="{height}" fill="white"/>',
             f'<text x="{left}" y="18" font-size="14">{title}</text>']
    for i in range(6):
        y = top + plot_h - plot_h * i / 5
        value = y_max * i / 5
        parts.append(f'<line x1="{left}" y1="{y:.1f}" x2="{left + plot_w}" y2="{y:.1f}" stroke="#ddd"/>')
        parts.append(f'<text x="{left - 6}" y="{y + 4:.1f}" text-anchor="end">{value:.1f}</text>')
    parts.append(f'<text x="{left - 46}" y="{top + plot_h / 2:.0f}" transform="rotate(-90 {left - 46} {top + plot_h / 2:.0f})" text-anchor="middle">frame time (ms)</text>')
    parts.append(f'<text x="{left + plot_w / 2:.0f}" y="{height - 8}" text-anchor="middle">frame index</text>')
    for colour, (name, values) in zip(colours, series):
        if not values:
            continue
        step = max(1, len(values) // 2400)
        points = []
        for i in range(0, len(values), step):
            chunk = values[i:i + step]
            v = max(chunk)
            x = left + plot_w * i / max(1, x_max - 1)
            y = top + plot_h - plot_h * min(v, y_max) / y_max
            points.append(f"{x:.1f},{y:.1f}")
        parts.append(f'<polyline fill="none" stroke="{colour}" stroke-width="1" points="{" ".join(points)}"/>')
    legend_y = top + 4
    for colour, (name, _) in zip(colours, series):
        parts.append(f'<rect x="{left + plot_w - 240}" y="{legend_y - 9}" width="12" height="12" fill="{colour}"/>')
        parts.append(f'<text x="{left + plot_w - 222}" y="{legend_y + 1}">{name}</text>')
        legend_y += 16
    parts.append("</svg>")
    path.write_text("\n".join(parts), encoding="utf-8")


def cmd_report(args: argparse.Namespace) -> int:
    run_dirs = [Path(r) if Path(r).is_absolute() else REPO_ROOT / r for r in args.runs]
    out = Path(args.out) if Path(args.out).is_absolute() else REPO_ROOT / args.out
    out.mkdir(parents=True, exist_ok=True)
    records = load_records(run_dirs)
    retried = load_records(run_dirs, "suspects.jsonl")
    dropped = [rec for rec in records if launch_suspect(rec)] if args.drop_suspect else []
    if dropped:
        records = [rec for rec in records if not launch_suspect(rec)]
    rows = analyse(records)
    groups = aggregate(rows)
    (out / "passes.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")
    (out / "aggregate.json").write_text(json.dumps({"|".join(k): v for k, v in groups.items()}, indent=1), encoding="utf-8")
    lines = ["# Performance suite results", ""]
    lines += warning_lines(records, dropped, retried)
    scenarios = sorted({k[0] for k in groups})
    for scenario in scenarios:
        lines += [f"## {scenario}", "", "| build | api | pass | passes | avg fps | 1% low | 0.1% low | p99 ms | worst ms | stdev ms | CV % | hitch frames | CPU % | GPU % | VRAM MiB |", "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
        for key in sorted(k for k in groups if k[0] == scenario):
            g = groups[key]
            vram = f"{g['gpu_mem_max']:.0f}" if g.get("gpu_mem_max") else "-"
            gpu = f"{g['gpu_mean']:.0f}" if g.get("gpu_mean") else "-"
            lines.append(f"| {key[1]} | {key[2]} | {key[3]} | {g['passes']} | {g['fps_avg']:.0f} ({g['spread_fps_avg'][0]:.0f}-{g['spread_fps_avg'][1]:.0f}) | {g['fps_1pct_low']:.0f} | {g['fps_01pct_low']:.0f} | {g['p99_ms']:.2f} | {g['max_ms']:.1f} | {g['stdev_ms']:.2f} | {g['cv_pct']:.1f} | {g['hitch_frames']:.0f} | {g['cpu_mean']:.0f} | {gpu} | {vram} |")
        lines.append("")
        series = []
        for label in sorted({k[1] for k in groups if k[0] == scenario}):
            for api in sorted({k[2] for k in groups if k[0] == scenario and k[1] == label}):
                candidates = [r for r in rows if r["scenario"] == scenario and r["label"] == label and r["api"] == api and not r["cold"]] or \
                             [r for r in rows if r["scenario"] == scenario and r["label"] == label and r["api"] == api]
                if candidates:
                    pick = sorted(candidates, key=lambda r: r["stats"]["fps_avg"])[len(candidates) // 2]
                    intervals, _ = read_frame_intervals(Path(pick["csv"]))
                    series.append((f"{label}/{api} r{pick['round']} {pick['pass']}", intervals))
        if series:
            svg = out / f"{scenario}.svg"
            write_svg(svg, series, f"{scenario}: frame time per frame (median warm pass per build)")
            lines += [f"![{scenario}]({svg.name})", ""]
    hitch_rows = [(r, h) for r in rows for h in r["hitches"][:10]]
    hitch_rows.sort(key=lambda rh: -rh[1]["ms"])
    lines += ["## Longest frames (frames above twice the pass median)", "", "| ms | build | api | scenario | pass | round | t (s) | frame | phase split |", "|---|---|---|---|---|---|---|---|---|"]
    for r, h in hitch_rows[:60]:
        split = ", ".join(f"{k[:-2]} {h[k]:.1f}" for k in ("waitMs", "eventsMs", "commandsMs", "sessionMs", "drawMs", "tailMs") if k in h and h[k] >= 0.5)
        lines.append(f"| {h['ms']:.1f} | {r['label']} | {r['api']} | {r['scenario']} | {r['pass']} | {r['round']} | {h['t_s']:.2f} | {h['frame']} | {split} |")
    event_rows = [r for r in rows if r["scenario"].startswith("hitch")]
    if event_rows:
        lines += ["## First-use events (hitch scenario)", "", "| build | api | event | round | median ms | max ms | max at (s) | frames > 2x median | phase split of the max |", "|---|---|---|---|---|---|---|---|---|"]
        for r in sorted(event_rows, key=lambda r: (r["scenario"], r["pass"], r["label"], r["api"], r["round"])):
            top = r["hitches"][0] if r["hitches"] else None
            split = ", ".join(f"{k[:-2]} {top[k]:.1f}" for k in ("waitMs", "eventsMs", "commandsMs", "sessionMs", "drawMs", "tailMs") if top and k in top and top[k] >= 0.5) if top else ""
            lines.append(f"| {r['label']} | {r['api']} | {r['pass']} | {r['round']} | {r['stats']['median_ms']:.2f} | {r['stats']['max_ms']:.1f} | {top['t_s'] if top else ''} | {r['stats']['hitch_frames']} | {split} |")
        lines.append("")
    load_rows: dict[tuple[str, str, str], dict[str, list[int]]] = {}
    for rec in records:
        for item in rec["parsed"]["loads"]:
            if item["what"].startswith("game/") or item["what"].startswith("maps/"):
                key = (rec["label"], rec["api"], item["what"])
                load_rows.setdefault(key, {"cold": [], "warm": []})["cold" if rec["round"] == 1 else "warm"].append(item["msec"])
    if load_rows:
        lines += ["## Level loads (msec to load, engine timer)", "", "| build | api | map | cold (round 1) | warm (later rounds, median) | warm samples |", "|---|---|---|---|---|---|"]
        for key in sorted(load_rows):
            v = load_rows[key]
            cold = ", ".join(str(x) for x in v["cold"]) or "-"
            warm = f"{statistics.median(v['warm']):.0f}" if v["warm"] else "-"
            lines.append(f"| {key[0]} | {key[1]} | {key[2]} | {cold} | {warm} | {len(v['warm'])} |")
        lines.append("")
    lines += comparison_lines(groups, args.baseline, args.target_avg, args.target_low)
    lines += ladder_lines(rows)
    lines += attribution_lines(records)
    lines += snapshot_lines(records, args.baseline)
    lines += launch_load_lines(records)
    (out / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"report: {out / 'summary.md'} ({len(rows)} passes, {len(groups)} groups)")
    return 0


# ----------------------------------------------------------------------------
# Budgets
# ----------------------------------------------------------------------------

BUDGET_SCHEMA = 1
BUDGET_TOLERANCE_MEAN = 0.05   # a candidate fails when its warm mean frame time exceeds the budget by more than this
BUDGET_TOLERANCE_P99 = 0.10    # ... or its p99 frame time by more than this
TIER_ORDER = ("ultra", "quality", "enhanced", "balanced", "low", "lowpower", "minimum")


def settings_tier(settings_name: str) -> str:
    """The preset tier a settings profile measures: own-ultra -> ultra; profiles with overrides keep their own name."""
    try:
        profile = settings_from_spec(settings_name)
    except SystemExit:
        return settings_name
    if profile.preset and not profile.overrides:
        return profile.preset
    return settings_name


def budget_measurements(rows: list[dict[str, Any]]) -> dict[tuple[str, str, str], dict[str, Any]]:
    """Per (scenario, api, tier): the warm group of the aggregate (median over passes of the per-pass mean and p99), or
    the cold group for scenarios that measure one pass per launch (the walker)."""
    candidates: dict[tuple[str, str, str], list[tuple[str, str, dict[str, Any]]]] = {}
    for (scenario, label, api, kind), g in sorted(aggregate(rows).items()):
        if kind in ("warm", "cold"):
            candidates.setdefault((scenario, api, settings_tier(g["settings"])), []).append((label, kind, g))
    result: dict[tuple[str, str, str], dict[str, Any]] = {}
    for key, found in candidates.items():
        scenario, api = key[0], key[1]
        kind = "warm" if any(k == "warm" for _, k, _ in found) else "cold"
        chosen = [(label, g) for label, k, g in found if k == kind]
        if len(chosen) > 1:
            raise SystemExit(f"{scenario} / {api} / {key[2]} is measured by several builds ({', '.join(l for l, _ in chosen)}); "
                             "give budgets and checks one build per backend and tier")
        label, g = chosen[0]
        result[key] = {"scenario": scenario, "api": api, "tier": key[2], "settings": g["settings"], "label": label,
                       "pass_kind": kind, "passes": g["passes"], "mean_ms": g["mean_ms"], "p99_ms": g["p99_ms"],
                       "fps_avg": g["fps_avg"], "fps_1pct_low": g["fps_1pct_low"], "spread_fps_avg": g["spread_fps_avg"],
                       "max_ms": g["max_ms"], "gpu_mean": g["gpu_mean"], "exe": g["exe"]}
    return result


def select_labels(records: list[dict[str, Any]], labels: list[str]) -> list[dict[str, Any]]:
    if not labels:
        return records
    unknown = set(labels) - {rec["label"] for rec in records}
    if unknown:
        raise SystemExit(f"no launches for labels {sorted(unknown)}")
    return [rec for rec in records if rec["label"] in labels]


def _repo_relative(path: Path) -> str:
    try:
        return path.resolve().relative_to(REPO_ROOT).as_posix()
    except ValueError:
        return str(path)


def _tier_rank(tier: str) -> tuple[int, str]:
    return (TIER_ORDER.index(tier) if tier in TIER_ORDER else len(TIER_ORDER), tier)


def budget_markdown(doc: dict[str, Any]) -> list[str]:
    """One table per tier: every scenario's OpenGL and Vulkan budget (warm mean and p99) and the gate limits."""
    entries = doc["budgets"]
    apis = sorted({e["api"] for e in entries})
    lines = []
    for tier in sorted({e["tier"] for e in entries}, key=_tier_rank):
        header = "| Scenario | " + " | ".join(f"{api} mean ms (fps) | {api} p99 ms (1% low) | {api} gate mean / p99 ms" for api in apis) + " |"
        lines += [f"#### {tier}", "", header, "|---|" + "---:|---:|---:|" * len(apis)]
        for scenario in [s for s in ALL_TIMED if any(e["scenario"] == s and e["tier"] == tier for e in entries)] + \
                sorted({e["scenario"] for e in entries if e["tier"] == tier and e["scenario"] not in ALL_TIMED}):
            cells = []
            for api in apis:
                e = next((e for e in entries if e["scenario"] == scenario and e["api"] == api and e["tier"] == tier), None)
                if e is None:
                    cells += ["-", "-", "-"]
                    continue
                mark = "" if e["pass_kind"] == "warm" else " (single pass)"
                cells += [f"{e['mean_ms']:.2f} ({e['fps_avg']:.0f}){mark}", f"{e['p99_ms']:.2f} ({e['fps_1pct_low']:.0f})",
                          f"{e['limit_mean_ms']:.2f} / {e['limit_p99_ms']:.2f}"]
            lines.append(f"| {scenario} | " + " | ".join(cells) + " |")
        lines.append("")
    return lines


# Blocks of the budget file that are declared by hand; `budgets` carries them over.
HAND_DECLARED_BUDGET_BLOCKS = ("frameRateTargets", "shadowMapShare", "hitchCeilings")


def cmd_budgets(args: argparse.Namespace) -> int:
    """Declare per-scenario budgets from accepted reference runs: the warm mean and p99 frame time of every scenario,
    backend and tier, with the gate limits `check` applies to a candidate."""
    run_dirs = [Path(r) if Path(r).is_absolute() else REPO_ROOT / r for r in args.runs]
    records = select_labels(load_records(run_dirs), args.labels)
    suspects = [rec for rec in records if launch_suspect(rec)]
    if suspects and not args.drop_suspect:
        for rec in suspects:
            print(f"suspect launch: {rec['label']} {rec['api']} {rec['scenario']} round {rec['round']}: {launch_suspect(rec)}")
        raise SystemExit("refusing to declare budgets from launches that did not render; re-run them or pass --drop-suspect")
    records = [rec for rec in records if not launch_suspect(rec)]
    measured = budget_measurements(analyse(records))
    if not measured:
        raise SystemExit("no frame traces in the given runs")
    plans = [json.loads((d / "plan.json").read_text(encoding="utf-8")) for d in run_dirs if (d / "plan.json").exists()]
    hosts = {json.dumps(p.get("host", {}), sort_keys=True) for p in plans}
    displays = {json.dumps(p.get("display", {}), sort_keys=True) for p in plans}
    if len(hosts) > 1 or len(displays) > 1:
        raise SystemExit("the runs come from different machines or display modes; budgets are declared for one reference machine")
    exes = sorted({e["exe"] for e in measured.values()})
    versions = sorted({rec.get("version", "") for rec in records if rec.get("version")})
    entries = []
    for e in sorted(measured.values(), key=lambda e: (_tier_rank(e["tier"]), e["scenario"], e["api"])):
        entries.append({**e, "limit_mean_ms": round(e["mean_ms"] * (1.0 + args.tolerance_mean), 3),
                        "limit_p99_ms": round(e["p99_ms"] * (1.0 + args.tolerance_p99), 3)})
    doc = {
        "schema": BUDGET_SCHEMA,
        "declared": dt.date.today().isoformat(),
        "machine": {"name": args.machine, **(plans[0].get("host", {}) if plans else {})},
        "display": plans[0].get("display", {}) if plans else {},
        "build": {"exe_sha256": exes, "version": versions},
        "runs": [_repo_relative(d) for d in run_dirs],
        "tolerance": {"mean": args.tolerance_mean, "p99": args.tolerance_p99},
        "method": "warm passes (pass 2 onward; the walker scene measures one pass per launch), median over launches of each pass's "
                  "mean and p99 frame interval from profileFrameWork; a candidate fails when its mean exceeds limit_mean_ms or its "
                  "p99 exceeds limit_p99_ms",
        "budgets": entries,
    }
    out = Path(args.out) if Path(args.out).is_absolute() else REPO_ROOT / args.out
    out.parent.mkdir(parents=True, exist_ok=True)
    # HF-07's frame-rate targets and FPS-03's shadow-map share live in the same
    # file but are declared by hand, not measured here: keep them across a
    # re-declaration.
    if out.exists():
        with contextlib.suppress(ValueError, OSError):
            previous = json.loads(out.read_text(encoding="utf-8"))
            for block in HAND_DECLARED_BUDGET_BLOCKS:
                if block in previous:
                    doc[block] = previous[block]
    out.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    md = budget_markdown(doc)
    if args.markdown:
        md_path = Path(args.markdown) if Path(args.markdown).is_absolute() else REPO_ROOT / args.markdown
        md_path.write_text("\n".join(md) + "\n", encoding="utf-8")
    print("\n".join(md))
    print(f"budgets: {out} ({len(entries)} entries from {len(records)} launches)")
    return 0


def check_budgets(doc: dict[str, Any], measured: dict[tuple[str, str, str], dict[str, Any]]) -> list[dict[str, Any]]:
    """Every budget entry against the candidate's measurement of the same scenario, backend and tier."""
    results = []
    for b in doc["budgets"]:
        m = measured.get((b["scenario"], b["api"], b["tier"]))
        if m is None:
            results.append({**b, "status": "not measured"})
            continue
        over_mean = m["mean_ms"] > b["limit_mean_ms"]
        over_p99 = m["p99_ms"] > b["limit_p99_ms"]
        status = "fail" if over_mean or over_p99 else "pass"
        results.append({**b, "status": status, "candidate_mean_ms": m["mean_ms"], "candidate_p99_ms": m["p99_ms"],
                        "delta_mean_pct": round(100.0 * (m["mean_ms"] / b["mean_ms"] - 1.0), 1),
                        "delta_p99_pct": round(100.0 * (m["p99_ms"] / b["p99_ms"] - 1.0), 1),
                        "over": [name for name, flag in (("mean", over_mean), ("p99", over_p99)) if flag]})
    return results


def load_budgets(budget_path: Path) -> dict[str, Any]:
    doc = json.loads(budget_path.read_text(encoding="utf-8"))
    if doc.get("schema") != BUDGET_SCHEMA:
        raise SystemExit(f"{budget_path}: budget schema {doc.get('schema')!r}, expected {BUDGET_SCHEMA}")
    return doc


def evaluate_budgets(doc: dict[str, Any], run_dirs: list[Path], labels: list[str]) -> dict[str, Any]:
    """A candidate's runs against a budget file: one verdict row per budget entry, the notes about a machine or
    display that differs from the reference, and the launches used and left out (a launch that did not render)."""
    selected = select_labels(load_records(run_dirs), labels)
    records = [rec for rec in selected if not launch_suspect(rec)]
    results = check_budgets(doc, budget_measurements(analyse(records)))
    plans = [json.loads((d / "plan.json").read_text(encoding="utf-8")) for d in run_dirs if (d / "plan.json").exists()]
    reference = {k: v for k, v in doc.get("machine", {}).items() if k in ("gpu", "cpu")}
    notes = []
    for plan in plans:
        host = {k: v for k, v in plan.get("host", {}).items() if k in ("gpu", "cpu")}
        note = f"candidate ran on {host}, the budgets were declared on {reference}: the gate only applies on the reference machine"
        if reference and host and host != reference and note not in notes:
            notes.append(note)
        note = f"candidate display {plan.get('display')} differs from the budgets' {doc.get('display')}"
        if doc.get("display") and plan.get("display") and plan["display"] != doc["display"] and note not in notes:
            notes.append(note)
    return {"results": results, "notes": notes, "plans": plans, "records": records,
            "suspects": [rec for rec in selected if launch_suspect(rec)]}


def check_table(results: list[dict[str, Any]]) -> list[str]:
    lines = ["| tier | scenario | api | budget mean / p99 ms | candidate mean / p99 ms | delta mean / p99 | status |", "|---|---|---|---|---|---|---|"]
    for r in results:
        if "candidate_mean_ms" not in r:
            lines.append(f"| {r['tier']} | {r['scenario']} | {r['api']} | {r['mean_ms']:.2f} / {r['p99_ms']:.2f} | - | - | {r['status']} |")
        else:
            lines.append(f"| {r['tier']} | {r['scenario']} | {r['api']} | {r['mean_ms']:.2f} / {r['p99_ms']:.2f} | {r['candidate_mean_ms']:.2f} / {r['candidate_p99_ms']:.2f} | "
                         f"{r['delta_mean_pct']:+.1f}% / {r['delta_p99_pct']:+.1f}% | {r['status']}{' (' + ', '.join(r['over']) + ')' if r.get('over') else ''} |")
    return lines


def evaluate_hitch_ceilings(doc: dict[str, Any], run_dirs: list[Path]) -> list[dict[str, Any]]:
    """The hitch scenario's first-use events against the budget file's hand-declared `hitchCeilings` block (FPS-07).

    An event's figure is the longest frame of its window, as the frame's own work (its time less the frame limiter's
    wait), over every launch found. `events` maps a gated event to its ceiling in milliseconds; `exempt` names events
    that are recorded and never fail (loads a developer command triggers, which play does not)."""
    block = doc.get("hitchCeilings") or {}
    ceilings: dict[str, float] = {name: float(value) for name, value in (block.get("events") or {}).items()}
    exempt = set((block.get("exempt") or {}).keys())
    longest: dict[tuple[str, str, str, str], list[float]] = {}
    for run_dir in run_dirs:
        for trace in sorted(run_dir.rglob("hitch_firstuse_*.csv")):
            event = trace.stem[len("hitch_firstuse_"):]
            relative = trace.relative_to(run_dir).parts
            label = relative[0] if len(relative) >= 4 else ""
            api = ""
            result = trace.parent / "result.json"
            if result.is_file():
                with contextlib.suppress(ValueError, OSError):
                    api = str(json.loads(result.read_text(encoding="utf-8")).get("api", ""))
            _, rows = read_frame_intervals(trace)
            work = [row.get("totalMs", 0.0) - row.get("waitMs", 0.0) for row in rows]
            if work:
                longest.setdefault((run_dir.name, label, api, event), []).append(max(work))
    results = []
    for (run, label, api, event), values in sorted(longest.items()):
        ceiling = ceilings.get(event)
        worst = max(values)
        if event in exempt:
            status = "exempt"
        elif ceiling is None:
            status = "no ceiling"
        else:
            status = "pass" if worst <= ceiling else "fail"
        results.append({"run": run, "label": label, "api": api, "event": event, "launches": len(values),
                        "longest_ms": round(worst, 2), "ceiling_ms": ceiling, "status": status})
    return results


def cmd_hitch(args: argparse.Namespace) -> int:
    """Check hitch_firstuse runs against the declared ceilings; exit 1 when a gated event's longest frame exceeds its ceiling,
    when a gated event was not measured, or when an event has no ceiling and is not exempt."""
    budget_path = Path(args.budgets) if Path(args.budgets).is_absolute() else REPO_ROOT / args.budgets
    doc = json.loads(budget_path.read_text(encoding="utf-8"))
    if not doc.get("hitchCeilings"):
        print(f"{budget_path} declares no hitchCeilings")
        return 2
    run_dirs = [Path(r) if Path(r).is_absolute() else REPO_ROOT / r for r in args.runs]
    results = evaluate_hitch_ceilings(doc, run_dirs)
    lines = ["| run | build | api | event | launches | longest frame ms | ceiling ms | status |", "|---|---|---|---|---|---|---|---|"]
    for r in results:
        ceiling = "-" if r["ceiling_ms"] is None else f"{r['ceiling_ms']:.0f}"
        lines.append(f"| {r['run']} | {r['label']} | {r['api']} | {r['event']} | {r['launches']} | {r['longest_ms']:.1f} | {ceiling} | {r['status']} |")
    print("\n".join(lines))
    measured = {r["event"] for r in results}
    missing = sorted(set((doc["hitchCeilings"].get("events") or {}).keys()) - measured)
    failed = [r for r in results if r["status"] in ("fail", "no ceiling")]
    print(f"\nhitch: {sum(1 for r in results if r['status'] == 'pass')} pass, {len(failed)} fail, "
          f"{sum(1 for r in results if r['status'] == 'exempt')} exempt" + (f"; not measured: {', '.join(missing)}" if missing else ""))
    if args.out:
        out = Path(args.out) if Path(args.out).is_absolute() else REPO_ROOT / args.out
        out.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 1 if failed or missing else 0


def cmd_check(args: argparse.Namespace) -> int:
    """Gate a candidate run against declared budgets; exit 1 when any measured entry exceeds its limits."""
    budget_path = Path(args.budgets) if Path(args.budgets).is_absolute() else REPO_ROOT / args.budgets
    doc = load_budgets(budget_path)
    run_dirs = [Path(r) if Path(r).is_absolute() else REPO_ROOT / r for r in args.runs]
    evaluated = evaluate_budgets(doc, run_dirs, args.labels)
    results, notes = evaluated["results"], evaluated["notes"]
    lines = check_table(results)
    failed = [r for r in results if r["status"] == "fail"]
    missing = [r for r in results if r["status"] == "not measured"]
    summary = f"{len(results) - len(failed) - len(missing)} pass, {len(failed)} fail, {len(missing)} not measured"
    text = "\n".join(["# Performance budget check", "", f"Budgets: `{_repo_relative(budget_path)}` (declared {doc.get('declared')}). {summary}.", ""]
                     + [f"- {n}" for n in notes] + ([""] if notes else []) + lines) + "\n"
    if args.out:
        out = Path(args.out) if Path(args.out).is_absolute() else REPO_ROOT / args.out
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding="utf-8")
    print(text)
    if args.require_all and missing:
        return 1
    return 1 if failed else 0


# ----------------------------------------------------------------------------
# Release gate (FPS-09)
# ----------------------------------------------------------------------------

GATE_SCHEMA = 1
GATE_KIND = "openq4-performance-gate"
GATE_BACKENDS = ("gl", "vk")
GATE_TIERS = ("ultra", "quality", "enhanced")
GATE_BUDGETS = "docs/dev/performance-budgets.json"
GATE_RUNTIME = ".install"
RELEASE_NOTES_DIR = "docs/dev/releases"
VERSION_COMMIT_RE = re.compile(r"\+g([0-9a-f]{7,40})")


def _absolute(text: str) -> Path:
    path = Path(text)
    return path if path.is_absolute() else REPO_ROOT / path


def _comma_list(text: str) -> list[str]:
    return [item.strip() for item in text.split(",") if item.strip()]


def release_record_path(version: str) -> Path:
    """Where a release's gate record is committed, beside its curated notes."""
    return REPO_ROOT / RELEASE_NOTES_DIR / f"v{version.lstrip('v')}.performance.json"


def budgets_digest(doc: dict[str, Any]) -> str:
    """SHA-256 of what the gate compares a candidate with: the schema, the tolerances and the budget entries, as
    canonical JSON. Line endings, layout and the hand-declared `frameRateTargets` block do not change it."""
    payload = {"schema": doc.get("schema"), "tolerance": doc.get("tolerance"), "budgets": doc.get("budgets")}
    return hashlib.sha256(json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")).hexdigest()


def same_machine(host: dict[str, Any], reference: dict[str, Any]) -> bool:
    """True when a run's host is the machine the budgets were declared on: the same GPU model and CPU. The GPU
    line also carries the driver version and memory, which a driver update changes on the same machine."""
    def model(info: dict[str, Any]) -> tuple[str, str]:
        return str(info.get("gpu", "")).split(",")[0].strip(), str(info.get("cpu", "")).strip()
    return bool(model(reference)[0]) and model(host) == model(reference)


def gate_scope(args: argparse.Namespace) -> dict[str, Any]:
    backends, tiers = _comma_list(args.backends), _comma_list(args.tiers)
    unknown = [b for b in backends if b not in GATE_BACKENDS]
    if unknown or not backends:
        raise SystemExit(f"--backends takes {', '.join(GATE_BACKENDS)}; got {args.backends!r}")
    unknown = [t for t in tiers if f"own-{t}" not in SETTINGS]
    if unknown or not tiers:
        known = ", ".join(name[4:] for name in SETTINGS if name.startswith("own-"))
        raise SystemExit(f"--tiers takes preset tiers with an own-<tier> settings profile ({known}); got {args.tiers!r}")
    return {"backends": backends, "tiers": tiers, "scenarios": [s.id for s in select_scenarios(args.scenarios)]}


def gate_rows(results: list[dict[str, Any]], scope: dict[str, Any]) -> list[dict[str, Any]]:
    """The check's verdict rows as the record keeps them. A budget outside the gate's scope (a narrowed
    rehearsal) is marked so and takes no part in the verdict."""
    rows = []
    for r in results:
        inside = r["api"] in scope["backends"] and r["tier"] in scope["tiers"] and r["scenario"] in scope["scenarios"]
        row = {"tier": r["tier"], "scenario": r["scenario"], "api": r["api"], "pass_kind": r.get("pass_kind", ""),
               "budget_mean_ms": r["mean_ms"], "budget_p99_ms": r["p99_ms"],
               "limit_mean_ms": r["limit_mean_ms"], "limit_p99_ms": r["limit_p99_ms"],
               "status": r["status"] if inside else "out of scope"}
        if "candidate_mean_ms" in r:
            row.update({"mean_ms": r["candidate_mean_ms"], "p99_ms": r["candidate_p99_ms"],
                        "delta_mean_pct": r["delta_mean_pct"], "delta_p99_pct": r["delta_p99_pct"], "over": r["over"]})
        rows.append(row)
    return rows


def git_checkout_state() -> dict[str, Any]:
    """The commit of this checkout and whether it has uncommitted changes, when git can say."""
    try:
        commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=str(REPO_ROOT), capture_output=True, text=True, timeout=30)
        status = subprocess.run(["git", "status", "--porcelain", "--untracked-files=no"], cwd=str(REPO_ROOT),
                                capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError):
        return {}
    if commit.returncode != 0:
        return {}
    return {"commit": commit.stdout.strip(), "dirty": bool(status.stdout.strip()) if status.returncode == 0 else None}


def gate_record(args: argparse.Namespace, scope: dict[str, Any], budget_path: Path, doc: dict[str, Any],
                evaluated: dict[str, Any], run_dirs: list[Path], report_dir: Path) -> dict[str, Any]:
    rows = gate_rows(evaluated["results"], scope)
    counted = [row for row in rows if row["status"] != "out of scope"]
    summary = {status.replace(" ", "_"): sum(1 for row in rows if row["status"] == status)
               for status in ("pass", "fail", "not measured", "out of scope")}
    passed = bool(counted) and all(row["status"] == "pass" for row in counted)
    plans, records = evaluated["plans"], evaluated["records"]
    host = plans[0].get("host", {}) if plans else {}
    reference = doc.get("machine", {})
    on_reference = bool(plans) and all(same_machine(plan.get("host", {}), reference) for plan in plans)
    name = args.machine or (reference.get("name", "") if on_reference else "") or platform.node()
    versions = sorted({rec.get("version", "") for rec in records if rec.get("version")})
    notes = list(evaluated["notes"])
    if not on_reference:
        notes.append("the runs are not from the machine the budgets were declared on; a release needs the reference machine")
    return {
        "schema": GATE_SCHEMA,
        "kind": GATE_KIND,
        "release": args.release.lstrip("v") if args.release else None,
        "date": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
        "result": "pass" if passed else "fail",
        # Complete: every budget in the file was measured, so nothing was narrowed away or missing.
        "complete": all(row["status"] in ("pass", "fail") for row in rows),
        "summary": summary,
        "scope": {**scope,
                  "rounds": sorted({plan.get("rounds") for plan in plans if plan.get("rounds") is not None}),
                  "passes": sorted({plan.get("passes") for plan in plans if plan.get("passes") is not None})},
        "suite": {"script": "tools/tests/performance_suite.py", "record_schema": GATE_SCHEMA, "budget_schema": BUDGET_SCHEMA},
        "budgets": {"file": _repo_relative(budget_path), "sha256": budgets_digest(doc), "declared": doc.get("declared"),
                    "entries": len(doc.get("budgets", [])), "tolerance": doc.get("tolerance", {})},
        "machine": {"name": name, "reference": on_reference, **{k: v for k, v in host.items() if k in ("gpu", "cpu", "os", "ram_gb")}},
        "display": plans[0].get("display", {}) if plans else {},
        "build": {"version": versions,
                  "commit": sorted({m.group(1) for version in versions for m in [VERSION_COMMIT_RE.search(version)] if m}),
                  "exe_sha256": sorted({rec.get("exe_sha256", "") for rec in records if rec.get("exe_sha256")}),
                  "runtime": sorted({_repo_relative(Path(rec["runtime"])) for rec in records if rec.get("runtime")})},
        "checkout": git_checkout_state(),
        "launches": {"used": len(records), "not_rendered": len(evaluated["suspects"])},
        "runs": [_repo_relative(d) for d in run_dirs],
        "report": _repo_relative(report_dir),
        "notes": notes,
        "rows": rows,
    }


def gate_markdown(record: dict[str, Any]) -> list[str]:
    """The record as a page: the verdict, what was tested and on what, and one row per budget."""
    summary, build, machine, scope = record["summary"], record["build"], record["machine"], record["scope"]
    release = f" for {record['release']}" if record.get("release") else ""
    verdict = record["result"].upper() + ("" if record["complete"] else " (partial: not every budget was in scope or measured)")
    lines = [
        f"# Performance gate{release}: {verdict}", "",
        f"- **Result:** {summary['pass']} pass, {summary['fail']} fail, {summary['not_measured']} not measured, "
        f"{summary['out_of_scope']} out of scope.",
        f"- **Date:** {record['date']}.",
        f"- **Budgets:** `{record['budgets']['file']}` (declared {record['budgets']['declared']}, {record['budgets']['entries']} entries, "
        f"SHA-256 `{record['budgets']['sha256']}`).",
        f"- **Scope:** backends {', '.join(scope['backends'])}; tiers {', '.join(scope['tiers'])}; {len(scope['scenarios'])} scenarios; "
        f"rounds {', '.join(str(n) for n in scope['rounds']) or '-'}; passes {', '.join(str(n) for n in scope['passes']) or '-'}.",
        f"- **Machine:** {machine.get('name') or '-'}{'' if machine.get('reference') else ' (not the reference machine)'}"
        f"{'; ' + machine['gpu'] if machine.get('gpu') else ''}{'; ' + machine['cpu'] if machine.get('cpu') else ''}.",
        f"- **Build:** {'; '.join(build['version']) or '-'}; client SHA-256 {', '.join(f'`{sha}`' for sha in build['exe_sha256']) or '-'}.",
        f"- **Launches:** {record['launches']['used']} used, {record['launches']['not_rendered']} left out because they did not render.",
        f"- **Runs:** {', '.join(f'`{run}`' for run in record['runs'])}; report `{record['report']}`.",
    ]
    lines += [f"- **Note:** {note}" for note in record.get("notes", [])]
    display = [{**row, "mean_ms": row["budget_mean_ms"], "p99_ms": row["budget_p99_ms"],
                **({"candidate_mean_ms": row["mean_ms"], "candidate_p99_ms": row["p99_ms"]} if "mean_ms" in row else {})}
               for row in record["rows"]]
    return lines + [""] + check_table(display)


def write_gate_record(record: dict[str, Any], record_path: Path, markdown_path: Path) -> None:
    for path in (record_path, markdown_path):
        path.parent.mkdir(parents=True, exist_ok=True)
    with record_path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(json.dumps(record, indent=1) + "\n")
    with markdown_path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(gate_markdown(record)) + "\n")


def gate_markdown_path(args: argparse.Namespace, record_path: Path, out_dir: Path) -> Path:
    if args.markdown:
        return _absolute(args.markdown)
    # Beside the record, except in the curated release notes' directory: the macOS wording checks read every
    # v*.md there as release notes, and the record alone is what a release commits.
    if record_path.parent.resolve() == (REPO_ROOT / RELEASE_NOTES_DIR).resolve():
        return out_dir / "gate.md"
    return record_path.with_suffix(".md")


def verify_gate_record(record: dict[str, Any], doc: dict[str, Any], version: str) -> list[str]:
    """Why a committed gate record does not qualify a release, or an empty list. The verdict is worked out again
    from the record's rows against the committed budgets rather than read from its `result`."""
    problems = []
    if record.get("kind") != GATE_KIND or record.get("schema") != GATE_SCHEMA:
        return [f"not a performance gate record of schema {GATE_SCHEMA}"]
    if version and (record.get("release") or "") != version.lstrip("v"):
        problems.append(f"the record is for release {record.get('release')!r}, not {version.lstrip('v')!r}")
    if record.get("result") != "pass":
        problems.append(f"the gate result is {record.get('result')!r}")
    if not record.get("complete"):
        problems.append("the gate was partial: not every budget was in scope and measured")
    if record.get("budgets", {}).get("sha256") != budgets_digest(doc):
        problems.append("the budgets changed after the gate ran (the record's budgets SHA-256 is not that of the committed file); run the gate again")
    if not record.get("machine", {}).get("reference"):
        problems.append("the gate did not run on the reference machine")
    if not record.get("build", {}).get("exe_sha256"):
        problems.append("the record names no tested build")
    rows = {(row.get("tier"), row.get("scenario"), row.get("api")): row for row in record.get("rows", [])}
    for b in doc.get("budgets", []):
        row = rows.get((b["tier"], b["scenario"], b["api"]))
        where = f"{b['tier']} / {b['scenario']} / {b['api']}"
        if row is None or "mean_ms" not in row or row.get("status") in ("not measured", "out of scope"):
            problems.append(f"{where}: not measured")
        elif row.get("status") != "pass" or row["mean_ms"] > b["limit_mean_ms"] or row["p99_ms"] > b["limit_p99_ms"]:
            problems.append(f"{where}: {row['mean_ms']:.2f} / {row['p99_ms']:.2f} ms against limits "
                            f"{b['limit_mean_ms']:.2f} / {b['limit_p99_ms']:.2f} ms")
    passing = [row for row in record.get("rows", []) if row.get("status") == "pass"]
    for kind, required, key in (("backend", GATE_BACKENDS, "api"), ("tier", GATE_TIERS, "tier")):
        for item in required:
            if not any(row.get(key) == item for row in passing):
                problems.append(f"no passing budget for {kind} {item}")
    return problems


def cmd_gate_verify(args: argparse.Namespace) -> int:
    """Check a committed gate record for a release (no GPU, no launch): the release workflow's step."""
    record_path = _absolute(args.verify_record)
    doc = load_budgets(_absolute(args.budgets))
    lines: list[str]
    if not record_path.is_file():
        problems = [f"`{_repo_relative(record_path)}` does not exist: the performance gate has not been recorded for this release"]
        lines = ["# Performance gate: no record", ""]
    else:
        try:
            record = json.loads(record_path.read_text(encoding="utf-8"))
        except ValueError as error:
            record = {}
            problems = [f"`{_repo_relative(record_path)}` is not JSON: {error}"]
            lines = ["# Performance gate: unreadable record", ""]
        else:
            problems = verify_gate_record(record, doc, args.version)
            lines = gate_markdown(record) + [""] if record.get("kind") == GATE_KIND and "rows" in record else ["# Performance gate", ""]
    if problems:
        lines += ["**The record does not qualify this release:**", ""] + [f"- {problem}" for problem in problems]
    else:
        lines += [f"**The record qualifies {args.version or 'the release'}:** every budget passed on the reference machine "
                  "against the committed budgets."]
    text = "\n".join(lines) + "\n"
    print(text)
    if args.summary:
        with Path(args.summary).open("a", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
    return 1 if problems else 0


def gate_run(args: argparse.Namespace, scope: dict[str, Any], out_dir: Path) -> list[Path]:
    """Measure the scope on the staged runtime: one run directory per backend, the tiers interleaved inside it,
    labelled by tier as the reference runs are. Returns the run directories."""
    runtime = _absolute(args.runtime)
    if not (runtime / CLIENT_EXE).is_file():
        raise SystemExit(f"runtime {runtime} has no {CLIENT_EXE}; stage the build or pass --runtime")
    stale = ""
    try:
        # A stage is compared with the build beside it. A runtime named explicitly (a frozen release candidate,
        # a release package) is somebody's deliberate choice of bytes, which the record identifies by hash; it
        # only has to be a build the suite can drive.
        from mp_round_remote_smoke import verify_runtime_has_unified_game_module, verify_runtime_is_current
        if runtime.name == GATE_RUNTIME:
            verify_runtime_is_current(runtime, CLIENT_EXE)
        else:
            verify_runtime_has_unified_game_module(runtime)
    except SystemExit as error:
        stale = str(error).replace("--runtime-dir", "--runtime")
    if stale and not args.dry_run:
        raise SystemExit(stale)
    parser = build_parser()
    run_dirs = []
    launches = 0
    for backend in scope["backends"]:
        run_dir = out_dir / backend
        if (run_dir / "summary.jsonl").exists():
            raise SystemExit(f"{run_dir} already holds a run; gate it with --check-only --runs, or choose another --output")
        argv = ["run", "--output", str(run_dir), "--scenarios", ",".join(scope["scenarios"]),
                "--rounds", str(args.rounds), "--passes", str(args.passes), "--duration-ms", str(args.duration_ms),
                "--width", str(args.width), "--height", str(args.height), "--max-retries", str(args.max_retries)]
        for tier in scope["tiers"]:
            argv += ["--config", f"{tier}={runtime}:{backend}:own-{tier}"]
        if args.basepath is not None:
            argv += ["--basepath", args.basepath]
        # One launch per tier applies its preset and archives the configuration; the rest are measured.
        count = len(scope["tiers"]) * (1 + args.rounds * len(scope["scenarios"]))
        launches += count
        print(f"[gate] {backend}: {len(scope['tiers'])} tiers x ({len(scope['scenarios'])} scenarios x {args.rounds} rounds + 1 preset launch) "
              f"= {count} launches -> {run_dir}", flush=True)
        if args.dry_run:
            # The run's own dry run: it resolves the configs and writes the plan and every scenario script, and
            # launches nothing.
            run_dir.mkdir(parents=True, exist_ok=True)
            with (run_dir / "dry-run.txt").open("w", encoding="utf-8") as handle, contextlib.redirect_stdout(handle):
                cmd_run(parser.parse_args(argv + ["--dry-run"]))
        else:
            cmd_run(parser.parse_args(argv))
        run_dirs.append(run_dir)
    if args.dry_run:
        print(f"[gate] dry run: {launches} launches planned, none started; scenario scripts in <run>/dry-run.txt")
        if stale:
            print(f"[gate] a real run would stop here:\n{stale}")
    return run_dirs


def cmd_gate(args: argparse.Namespace) -> int:
    """The release gate in one command: run the suite on the staged runtime, report, check against the budgets,
    and write the gate record (JSON and Markdown). Exit 0 only when every budget in scope was measured and passed."""
    if args.verify_record:
        return cmd_gate_verify(args)
    if args.check_only != bool(args.runs):
        raise SystemExit("--check-only takes the existing run directories with --runs, and --runs needs --check-only")
    scope = gate_scope(args)
    budget_path = _absolute(args.budgets)
    doc = load_budgets(budget_path)
    out_dir = _absolute(args.output) if args.output else REPO_ROOT / ".tmp" / "perf-suite" / ("gate-" + dt.datetime.now().strftime("%Y%m%d-%H%M%S"))
    if args.check_only:
        run_dirs = [_absolute(r) for r in args.runs]
        missing = [str(d) for d in run_dirs if not (d / "summary.jsonl").is_file()]
        if missing:
            raise SystemExit(f"not run directories (no summary.jsonl): {', '.join(missing)}")
    else:
        run_dirs = gate_run(args, scope, out_dir)
        if args.dry_run:
            return 0
    out_dir.mkdir(parents=True, exist_ok=True)
    report_dir = out_dir / "report"
    cmd_report(build_parser().parse_args(["report", "--runs", *[str(d) for d in run_dirs], "--out", str(report_dir)]))
    evaluated = evaluate_budgets(doc, run_dirs, args.labels)
    record = gate_record(args, scope, budget_path, doc, evaluated, run_dirs, report_dir)
    record_path = _absolute(args.record) if args.record else (release_record_path(args.release) if args.release else out_dir / "gate.json")
    markdown_path = gate_markdown_path(args, record_path, out_dir)
    write_gate_record(record, record_path, markdown_path)
    print("\n".join(gate_markdown(record)))
    print(f"\ngate: {record['result'].upper()}{'' if record['complete'] else ' (partial)'}; record {record_path}, table {markdown_path}")
    return 0 if record["result"] == "pass" else 1


# ----------------------------------------------------------------------------
# Self-test (no GPU, no launch)
# ----------------------------------------------------------------------------

SELF_TEST_HOST = {"platform": "self-test", "python": "3", "gpu": "Self-Test GPU, 1.00, 8192 MiB", "cpu": "Self-Test CPU"}
SELF_TEST_DISPLAY = {"width": 2560, "height": 1440, "fullscreen": True, "hidden": False}


def write_synthetic_run(run_dir: Path, api: str, tiers: Iterable[str], scenarios: Iterable[str], rounds: int = 2,
                        scale: Any = None, host: dict[str, Any] | None = None, gpu_mean: float = 90.0) -> None:
    """A run directory shaped like `run` writes one, with frame traces instead of launches. Every pass is 400
    frames at a base interval that depends on the tier and scenario, five of them four times as long (so the p99
    is the slow frame); `scale(tier, scenario, api)` returns the factors applied to the base and to the tail."""
    run_dir.mkdir(parents=True, exist_ok=True)
    tiers, scenarios = list(tiers), list(scenarios)
    plan = {"created": "2031-01-01T00:00:00+00:00",
            "configs": [{"label": t, "runtime": "synthetic", "api": api, "settings": f"own-{t}", "exe_sha256": "5e1f" * 16} for t in tiers],
            "scenarios": scenarios, "rounds": rounds, "passes": 2, "duration_ms": 30000, "display": SELF_TEST_DISPLAY,
            "basepath": "", "attribution": False, "host": host or SELF_TEST_HOST}
    (run_dir / "plan.json").write_text(json.dumps(plan, indent=1), encoding="utf-8")
    with (run_dir / "summary.jsonl").open("w", encoding="utf-8") as summary:
        for tier_index, tier in enumerate(tiers):
            for scenario_index, scenario in enumerate(scenarios):
                base = 4.0 + 2.0 * tier_index + 0.5 * scenario_index + (0.25 if api == "gl" else 0.0)
                mean_scale, tail_scale = scale(tier, scenario, api) if scale else (1.0, 1.0)
                for round_index in range(1, rounds + 1):
                    launch_dir = run_dir / tier / scenario / f"round{round_index}"
                    launch_dir.mkdir(parents=True, exist_ok=True)
                    csvs = {}
                    for pass_index in range(1, (SCENARIOS[scenario].passes or 2) + 1):
                        interval = base * mean_scale * (1.2 if pass_index == 1 and SCENARIOS[scenario].passes != 1 else 1.0)
                        t, text = 0.0, ["frame,startMs,totalMs,sessionMs,drawMs"]
                        for frame in range(401):
                            step = interval * 4.0 * tail_scale if frame % 80 == 40 else interval
                            text.append(f"{frame},{t:.4f},{step:.4f},{step * 0.4:.4f},{step * 0.5:.4f}")
                            t += step
                        target = launch_dir / f"{scenario}_p{pass_index}.csv"
                        target.write_text("\n".join(text) + "\n", encoding="ascii")
                        csvs[f"p{pass_index}"] = str(target)
                    summary.write(json.dumps({
                        "label": tier, "runtime": "synthetic", "exe_sha256": "5e1f" * 16, "api": api, "key_cvars": {},
                        "settings": f"own-{tier}", "scenario": scenario, "map": SCENARIOS[scenario].map, "round": round_index,
                        "version": "openQ4 9.9.9-selftest+g0123abc", "launch": {"exit_code": 0, "timed_out": False, "wall_s": 1.0, "command": []},
                        "parsed": {"snapshots": [], "loads": []}, "csv": csvs,
                        "load": {"samples": 60, "gpu_samples": 60, "cpu_mean": 20.0, "gpu_mean": gpu_mean},
                        "timestamp": "2031-01-01T00:00:00+00:00", "retries": 0}) + "\n")


def cmd_self_test(_: argparse.Namespace) -> int:
    """Exercise budgets, check and the release gate on synthetic runs, and the gate's run plan with a stand-in
    runtime. Nothing is launched: `launch` is replaced by a function that fails the test if it is reached."""
    import tempfile

    def expect(condition: bool, message: str) -> None:
        if not condition:
            raise AssertionError(message)

    def call(*argv: str) -> tuple[int, str]:
        import io
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            try:
                code = main(list(argv))
            except SystemExit as error:
                code, text = 2, str(error)
                return code, buffer.getvalue() + text
        return code, buffer.getvalue()

    def no_launch(*_args: Any, **_kwargs: Any) -> dict[str, Any]:
        raise AssertionError("the self-test reached a client launch")

    global launch, host_identity, git_checkout_state
    saved = launch, host_identity, git_checkout_state
    launch, host_identity = no_launch, lambda: dict(SELF_TEST_HOST)
    git_checkout_state = lambda: {"commit": "0123abc" + "0" * 33, "dirty": False}
    scratch = REPO_ROOT / ".tmp"
    scratch.mkdir(exist_ok=True)
    try:
        with tempfile.TemporaryDirectory(prefix="performance-suite-self-test-", dir=scratch) as directory:
            root = Path(directory)
            # Four of the seven timed scenes keep the test short: two the cases below single out, and the walker,
            # whose single pass per launch is budgeted on its cold pass.
            scenarios = ["outdoor_airdefense1", "outdoor_convoy1", "indoor_hub2", "vehicle_walker"]
            entries = len(scenarios) * len(GATE_BACKENDS) * len(GATE_TIERS)

            def runs(name: str, **kwargs: Any) -> list[str]:
                for api in GATE_BACKENDS:
                    write_synthetic_run(root / name / api, api, GATE_TIERS, scenarios, **kwargs)
                return [str(root / name / api) for api in GATE_BACKENDS]

            # Budgets declared from reference runs, and those runs checked against their own budgets.
            reference = runs("reference")
            budgets = root / "budgets.json"
            code, _ = call("budgets", "--runs", *reference, "--machine", "self-test reference", "--out", str(budgets))
            doc = json.loads(budgets.read_text(encoding="utf-8"))
            expect(code == 0 and len(doc["budgets"]) == entries, "budgets declares one entry per scenario, tier and backend")
            walker = next(b for b in doc["budgets"] if b["scenario"] == "vehicle_walker")
            expect(walker["pass_kind"] == "cold" and doc["budgets"][0]["pass_kind"] == "warm", "single-pass scenarios are budgeted on their cold pass")
            code, text = call("check", "--budgets", str(budgets), "--runs", *reference, "--require-all")
            expect(code == 0 and f"{len(doc['budgets'])} pass, 0 fail, 0 not measured" in text, f"the reference passes its own budgets: {text[:300]}")

            def gate(name: str, run_dirs: list[str], *extra: str) -> tuple[int, dict[str, Any], str]:
                record = root / name / "gate.json"
                code, text = call("gate", "--check-only", "--runs", *run_dirs, "--budgets", str(budgets),
                                  "--output", str(root / name / "out"), "--record", str(record), *extra)
                return code, (json.loads(record.read_text(encoding="utf-8")) if record.is_file() else {}), text

            def verify(name: str, version: str = "9.9.9", budget_file: Path = budgets) -> tuple[int, str]:
                return call("gate", "--verify-record", str(root / name / "gate.json"), "--version", version, "--budgets", str(budget_file))

            # A candidate inside the tolerances passes, and its record qualifies the release it names.
            code, record, text = gate("pass", runs("candidate", rounds=1, scale=lambda *_: (1.04, 1.05)), "--release", "9.9.9")
            expect(code == 0 and record["result"] == "pass" and record["complete"], f"a candidate inside the tolerances passes: {text[-400:]}")
            expect(record["summary"] == {"pass": entries, "fail": 0, "not_measured": 0, "out_of_scope": 0}, f"summary {record['summary']}")
            expect(record["kind"] == GATE_KIND and record["release"] == "9.9.9" and record["machine"]["reference"]
                   and record["machine"]["name"] == "self-test reference", "the record names the release and the reference machine")
            build = record["build"]
            expect(build["version"] == ["openQ4 9.9.9-selftest+g0123abc"] and build["commit"] == ["0123abc"]
                   and build["exe_sha256"] == ["5e1f" * 16] and len(build["runtime"]) == 1, f"build identity {build}")
            expect(record["checkout"] == {"commit": "0123abc" + "0" * 33, "dirty": False} and record["launches"] == {"used": entries, "not_rendered": 0},
                   "the record names the checkout and the launches")
            expect(record["budgets"]["sha256"] == budgets_digest(doc) and record["scope"]["backends"] == ["gl", "vk"]
                   and record["scope"]["tiers"] == list(GATE_TIERS) and record["scope"]["rounds"] == [1], "the record names budgets and scope")
            expect(len(record["rows"]) == entries and all(row["status"] == "pass" and 3.0 < row["delta_mean_pct"] < 5.0
                                                     and 8.0 < row["delta_p99_pct"] < 10.0 for row in record["rows"]),
                   "one verdict row per budget")
            expect((root / "pass" / "out" / "report" / "summary.md").is_file() and (root / "pass" / "out" / "report" / "aggregate.json").is_file(),
                   "the gate writes the report")
            table = (root / "pass" / "gate.md").read_text(encoding="utf-8")
            expect(table.startswith("# Performance gate for 9.9.9: PASS\n") and table.count("| pass |") == entries, "the Markdown table sits beside the record")
            expect(b"\r" not in (root / "pass" / "gate.json").read_bytes(), "the record is LF text")
            code, text = verify("pass")
            expect(code == 0 and "qualifies 9.9.9" in text, f"the passing record verifies: {text[-400:]}")
            code, text = verify("pass", version="9.9.10")
            expect(code == 1 and "not '9.9.10'" in text, "a record for another release does not verify")
            code, text = call("gate", "--verify-record", str(root / "absent.json"), "--version", "9.9.9", "--budgets", str(budgets))
            expect(code == 1 and "does not exist" in text, "a missing record does not verify")

            # The record's budgets digest ignores layout and the hand-declared targets, and follows the budgets.
            relaid = root / "budgets-relaid.json"
            relaid.write_bytes(json.dumps({**doc, "frameRateTargets": {"note": "declared by hand"}}, indent=4).replace("\n", "\r\n").encode("utf-8"))
            expect(verify("pass", budget_file=relaid)[0] == 0, "line endings, layout and frameRateTargets do not change the digest")
            tightened = root / "budgets-tightened.json"
            tightened.write_text(json.dumps({**doc, "budgets": [{**b, "limit_mean_ms": b["mean_ms"]} for b in doc["budgets"]]}), encoding="utf-8")
            code, text = verify("pass", budget_file=tightened)
            expect(code == 1 and "budgets changed after the gate ran" in text and "against limits" in text,
                   "a record made against other budgets does not verify")

            # A summary file (the workflow's job summary) receives the same page.
            summary = root / "summary.md"
            call("gate", "--verify-record", str(root / "pass" / "gate.json"), "--version", "9.9.9", "--budgets", str(budgets), "--summary", str(summary))
            expect("# Performance gate for 9.9.9: PASS" in summary.read_text(encoding="utf-8"), "--summary appends the page")

            # Mean over its 5 % tolerance in one scene fails that row only, and the record does not verify.
            slow = lambda tier, scenario, api: (1.06, 1.0) if (tier, scenario, api) == ("quality", "indoor_hub2", "vk") else (1.0, 1.0)
            code, record, _ = gate("mean", runs("mean-regressed", rounds=1, scale=slow), "--release", "9.9.9")
            failed = [row for row in record["rows"] if row["status"] == "fail"]
            expect(code == 1 and record["result"] == "fail" and len(failed) == 1 and failed[0]["over"] == ["mean"]
                   and (failed[0]["tier"], failed[0]["scenario"], failed[0]["api"]) == ("quality", "indoor_hub2", "vk"),
                   f"a 6 % slower scene fails its row: {failed}")
            code, text = verify("mean")
            expect(code == 1 and "quality / indoor_hub2 / vk" in text, "a failing record does not verify")

            # A p99 over its 10 % tolerance fails on p99 alone; one inside it passes.
            tail = lambda tier, scenario, api: (1.0, 1.12) if scenario == "outdoor_convoy1" and api == "gl" else (1.0, 1.08)
            code, record, _ = gate("tail", runs("tail-regressed", rounds=1, scale=tail))
            failed = [row for row in record["rows"] if row["status"] == "fail"]
            expect(code == 1 and len(failed) == 3 and all(row["over"] == ["p99"] and row["scenario"] == "outdoor_convoy1" for row in failed),
                   f"a 12 % longer tail fails on p99 only: {failed}")

            # A narrowed rehearsal gates only its scope: it can pass, but it is partial and qualifies no release.
            code, record, _ = gate("narrow", [str(root / "candidate" / "gl")], "--backends", "gl", "--tiers", "quality", "--release", "9.9.9")
            expect(code == 0 and record["result"] == "pass" and not record["complete"]
                   and record["summary"] == {"pass": len(scenarios), "fail": 0, "not_measured": 0, "out_of_scope": entries - len(scenarios)}, f"narrowed scope: {record.get('summary')}")
            code, text = verify("narrow")
            expect(code == 1 and "partial" in text and "no passing budget for backend vk" in text and "no passing budget for tier ultra" in text,
                   "a rehearsal's record does not verify")

            # A scenario in scope that produced no trace fails the gate.
            write_synthetic_run(root / "short" / "gl", "gl", GATE_TIERS, scenarios[:-1], rounds=1)
            write_synthetic_run(root / "short" / "vk", "vk", GATE_TIERS, scenarios, rounds=1)
            code, record, _ = gate("missing", [str(root / "short" / "gl"), str(root / "short" / "vk")])
            expect(code == 1 and record["result"] == "fail" and record["summary"]["not_measured"] == 3, "an unmeasured budget in scope fails the gate")

            # A launch that did not render is left out; with nothing else measuring its scene, the gate fails.
            write_synthetic_run(root / "idle" / "gl", "gl", GATE_TIERS, scenarios, rounds=1, gpu_mean=3.0)
            code, record, _ = gate("idle", [str(root / "idle" / "gl"), str(root / "candidate" / "vk")])
            expect(code == 1 and record["launches"]["not_rendered"] == entries // 2 and record["summary"]["not_measured"] == entries // 2,
                   f"idle-GPU launches are not evidence: {record.get('launches')}")

            # Runs from another machine can pass the budgets, but the record says so and qualifies no release.
            other = {**SELF_TEST_HOST, "gpu": "Other GPU, 2.00, 4096 MiB"}
            for api in GATE_BACKENDS:
                write_synthetic_run(root / "elsewhere" / api, api, GATE_TIERS, scenarios, rounds=1, host=other)
            code, record, _ = gate("elsewhere", [str(root / "elsewhere" / api) for api in GATE_BACKENDS], "--release", "9.9.9")
            expect(code == 0 and not record["machine"]["reference"], "another machine is recorded as such")
            code, text = verify("elsewhere")
            expect(code == 1 and "reference machine" in text, "a record from another machine does not verify")
            newer_driver = {**SELF_TEST_HOST, "gpu": "Self-Test GPU, 2.50, 8192 MiB"}
            expect(same_machine(newer_driver, doc["machine"]) and not same_machine(other, doc["machine"]), "a driver update is the same machine")

            # A release's record goes beside its notes; its table stays out of the notes' directory.
            expect(release_record_path("v9.9.9") == REPO_ROOT / RELEASE_NOTES_DIR / "v9.9.9.performance.json", "release record path")
            namespace = argparse.Namespace(markdown="")
            expect(gate_markdown_path(namespace, release_record_path("9.9.9"), root / "out") == root / "out" / "gate.md"
                   and gate_markdown_path(namespace, root / "x" / "gate.json", root / "out") == root / "x" / "gate.md",
                   "the Markdown table goes beside the record, except among the curated release notes")

            # Usage errors.
            expect(call("gate", "--check-only", "--budgets", str(budgets))[0] == 2, "--check-only needs --runs")
            expect(call("gate", "--runs", *reference, "--budgets", str(budgets))[0] == 2, "--runs needs --check-only")
            expect(call("gate", "--check-only", "--runs", *reference, "--budgets", str(budgets), "--backends", "dx")[0] == 2, "unknown backend")
            expect(call("gate", "--check-only", "--runs", str(root / "nowhere"), "--budgets", str(budgets))[0] == 2, "a missing run directory")

            # The measuring path up to the first launch: the gate builds the same `run` the reference runs used.
            runtime = root / "runtime"
            (runtime / GAME_DIR).mkdir(parents=True)
            (runtime / CLIENT_EXE).write_bytes(b"stand-in client with profileFrameWork")
            (runtime / GAME_DIR / "game_x64.dll").write_bytes(b"stand-in game module")
            code, text = call("gate", "--dry-run", "--runtime", str(runtime), "--output", str(root / "plan"), "--budgets", str(budgets), "--basepath", "")
            expect(code == 0 and "132 launches planned, none started" in text, f"the default gate plans 2 x 3 x (1 + 3 x 7) launches: {text[-600:]}")
            for api in GATE_BACKENDS:
                plan = json.loads((root / "plan" / api / "plan.json").read_text(encoding="utf-8"))
                expect([(c["label"], c["api"], c["settings"]) for c in plan["configs"]] == [(t, api, f"own-{t}") for t in GATE_TIERS]
                       and plan["scenarios"] == list(ALL_TIMED) and plan["rounds"] == 3 and plan["passes"] == 2
                       and plan["display"] == SELF_TEST_DISPLAY, f"{api} run plan: {plan}")
                expect("PERF_PASS_BEGIN" in (root / "plan" / api / "dry-run.txt").read_text(encoding="utf-8"), "the scenario scripts are kept")
            code, text = call("gate", "--dry-run", "--runtime", str(runtime), "--output", str(root / "plan-narrow"), "--budgets", str(budgets),
                              "--basepath", "", "--backends", "vk", "--tiers", "quality", "--scenarios", "core", "--rounds", "1", "--passes", "1")
            expect(code == 0 and "5 launches planned" in text, f"a narrowed rehearsal plans 1 x (1 + 1 x 4) launches: {text[-300:]}")
            (root / "plan" / "gl" / "summary.jsonl").write_text("", encoding="utf-8")
            code, text = call("gate", "--dry-run", "--runtime", str(runtime), "--output", str(root / "plan"), "--budgets", str(budgets), "--basepath", "")
            expect(code == 2 and "already holds a run" in text, "the gate does not append to an existing run")
            code, text = call("gate", "--runtime", str(root / "no-runtime"), "--output", str(root / "plan2"), "--budgets", str(budgets))
            expect(code == 2 and CLIENT_EXE in text, "a runtime without a client is refused before anything runs")
        with tempfile.TemporaryDirectory(prefix="openq4-perf-hitch-") as hitch_tmp:
            hitch_root = Path(hitch_tmp)
            launch_dir = hitch_root / "run" / "ultra" / "hitch_firstuse" / "round1"
            launch_dir.mkdir(parents=True)
            (launch_dir / "result.json").write_text(json.dumps({"api": "vk"}), encoding="utf-8")

            def write_event(name: str, longest: float) -> None:
                rows = ["frame,totalMs,gapMs,waitMs,eventsMs,configurationMs,commandsMs,sessionMs,drawMs,tailMs,startMs"]
                for index, total in enumerate([16.7, 16.7, longest + 10.0, 16.7]):
                    rows.append(f"{index},{total},0,10.0,0,0,0,1,{total - 11.0},0,{index * 16.7}")
                (launch_dir / f"hitch_firstuse_{name}.csv").write_text("\n".join(rows) + "\n", encoding="utf-8")

            write_event("explosion", 12.0)
            write_event("first_shot", 40.0)
            write_event("spawn_tank", 150.0)
            declared = {"hitchCeilings": {"events": {"explosion": 33.0, "first_shot": 33.0}, "exempt": {"spawn_tank": "developer command"}}}
            rows = {r["event"]: r for r in evaluate_hitch_ceilings(declared, [hitch_root / "run"])}
            expect(rows["explosion"]["status"] == "pass" and rows["explosion"]["longest_ms"] == 12.0, "a first-use event under its ceiling passes, measured as work")
            expect(rows["first_shot"]["status"] == "fail", "a first-use event over its ceiling fails")
            expect(rows["spawn_tank"]["status"] == "exempt" and rows["explosion"]["api"] == "vk", "an exempt event is recorded and never fails")
            declared["hitchCeilings"]["events"].pop("first_shot")
            rows = {r["event"]: r for r in evaluate_hitch_ceilings(declared, [hitch_root / "run"])}
            expect(rows["first_shot"]["status"] == "no ceiling", "an event with no ceiling is reported, not passed")
    finally:
        launch, host_identity, git_checkout_state = saved
    print("performance_suite: self-test ok (budgets, check, hitch ceilings, gate record, record verification, run plan)")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("list", help="list scenarios and settings profiles").set_defaults(func=cmd_list)
    run = sub.add_parser("run", help="run the suite")
    run.add_argument("--config", action="append", required=True, metavar="LABEL=RUNTIME:API:SETTINGS", help="a build under test; repeat to interleave builds")
    run.add_argument("--scenarios", default="core", help="core | timed | all | comma-separated ids")
    run.add_argument("--rounds", type=int, default=3, help="launches per scenario and config (each launch is one cold pass plus warm passes)")
    run.add_argument("--passes", type=int, default=2, help="measured passes per launch")
    run.add_argument("--duration-ms", type=int, default=30000, help="measured window per pass")
    run.add_argument("--width", type=int, default=2560)
    run.add_argument("--height", type=int, default=1440)
    run.add_argument("--windowed", action="store_true", help="bordered window instead of fullscreen (smoke tests)")
    run.add_argument("--hidden", action="store_true", help="hidden window (script smoke tests only; capped at 60 Hz)")
    run.add_argument("--basepath", default=None, help="Quake 4 install path (default: Steam discovery)")
    run.add_argument("--output", default="", help="output directory (default .tmp/perf-suite/<timestamp>)")
    run.add_argument("--attribution", action="store_true", help="also record renderer metrics, GPU timers and the 256-frame benchmark capture (adds overhead)")
    run.add_argument("--shots", action="store_true", help="screenshot the view at the end of every pass")
    run.add_argument("--cpu-sample", type=float, default=0.0, metavar="SECONDS", help="sample the client's CPU stacks for this long during pass 1 (tools/debug/cpu_sampler.py; needs the runtime's PDBs)")
    run.add_argument("--toggle", action="append", default=[], metavar="LABEL=cmd;cmd", help="feature-cost ladder: one launch per scenario with windows base0, LABEL, base1, ... where each base window restores the toggled cvars; --duration-ms is the window length")
    run.add_argument("--reconfigure", action="store_true", help="redo the preset/config launch even if the save path already has one")
    run.add_argument("--dry-run", action="store_true", help="print the generated scenario scripts and exit")
    run.add_argument("--max-retries", type=int, default=1,
                     help="launch a measurement again when its GPU stayed idle (the client missed the foreground), at most this often")
    run.set_defaults(func=cmd_run)
    report = sub.add_parser("report", help="aggregate frame-time traces into tables and plots")
    report.add_argument("--runs", nargs="+", required=True, help="run output directories")
    report.add_argument("--out", required=True, help="report directory")
    report.add_argument("--baseline", default=None, help="label the comparison is measured against (default: the first label starting with v0132)")
    report.add_argument("--target-avg", type=float, default=220.0, help="average fps target for the headroom column")
    report.add_argument("--target-low", type=float, default=180.0, help="1%% low fps target for the headroom column")
    report.add_argument("--drop-suspect", action="store_true",
                        help="leave launches whose GPU stayed idle out of the tables (they are listed under Warnings)")
    report.set_defaults(func=cmd_report)
    budgets = sub.add_parser("budgets", help="declare per-scenario budgets (warm mean and p99 per backend and tier) from reference runs")
    budgets.add_argument("--runs", nargs="+", required=True, help="accepted reference run directories (one machine, one display mode)")
    budgets.add_argument("--out", required=True, help="budget file to write (JSON)")
    budgets.add_argument("--markdown", default="", help="also write the budget tables as Markdown")
    budgets.add_argument("--machine", required=True, help="name of the reference machine the budgets apply to")
    budgets.add_argument("--tolerance-mean", type=float, default=BUDGET_TOLERANCE_MEAN, help="allowed growth of the warm mean frame time (fraction)")
    budgets.add_argument("--tolerance-p99", type=float, default=BUDGET_TOLERANCE_P99, help="allowed growth of the p99 frame time (fraction)")
    budgets.add_argument("--drop-suspect", action="store_true", help="leave launches whose GPU stayed idle out instead of refusing")
    budgets.add_argument("--labels", nargs="+", default=[], help="only the launches of these build labels")
    budgets.set_defaults(func=cmd_budgets)
    check = sub.add_parser("check", help="gate a candidate run against declared budgets (exit 1 on a regression)")
    check.add_argument("--budgets", required=True, help="budget file written by `budgets`")
    check.add_argument("--runs", nargs="+", required=True, help="candidate run directories")
    check.add_argument("--out", default="", help="also write the verdict as Markdown")
    check.add_argument("--require-all", action="store_true", help="also fail when a budget entry was not measured")
    check.add_argument("--labels", nargs="+", default=[], help="only the launches of these build labels")
    check.set_defaults(func=cmd_check)
    hitch = sub.add_parser("hitch", help="check hitch_firstuse runs against the declared first-use ceilings (exit 1 on a hitch over its ceiling)")
    hitch.add_argument("--budgets", default=GATE_BUDGETS, help="budget file with a hitchCeilings block (default: the committed budgets)")
    hitch.add_argument("--runs", nargs="+", required=True, help="run directories that hold hitch_firstuse launches")
    hitch.add_argument("--out", default="", help="also write the table as Markdown")
    hitch.set_defaults(func=cmd_hitch)
    gate = sub.add_parser("gate", help="the release gate: run, report and check in one command, and write the gate record",
                          description="Run the timed scenarios at the build's own Ultra, Quality and Enhanced presets on OpenGL and Vulkan, "
                                      "report them and check them against the budgets, then write the gate record (JSON) and its table "
                                      "(Markdown). Exit 0 only when every budget in scope was measured and passed. The measuring run "
                                      "opens visible fullscreen windows for hours on the reference machine; --check-only and "
                                      "--verify-record launch nothing.")
    gate.add_argument("--release", default="", metavar="X.Y.Z", help=f"the release being gated; the record then defaults to {RELEASE_NOTES_DIR}/vX.Y.Z.performance.json")
    gate.add_argument("--record", default="", help="gate record to write (JSON; default <output>/gate.json, or the release's path with --release)")
    gate.add_argument("--markdown", default="", help="the record's table (default: beside the record with .md; <output>/gate.md for a release's record)")
    gate.add_argument("--output", default="", help="directory for the runs (<output>/gl, <output>/vk) and the report (default .tmp/perf-suite/gate-<timestamp>)")
    gate.add_argument("--runtime", default=GATE_RUNTIME, help="staged runtime to measure (default: the staged .install)")
    gate.add_argument("--budgets", default=GATE_BUDGETS, help="budget file (default: the committed budgets)")
    gate.add_argument("--backends", default=",".join(GATE_BACKENDS), help="comma-separated backends, to narrow a rehearsal (default gl,vk)")
    gate.add_argument("--tiers", default=",".join(GATE_TIERS), help="comma-separated preset tiers, to narrow a rehearsal (default ultra,quality,enhanced)")
    gate.add_argument("--scenarios", default="timed", help="core | timed | all | comma-separated ids (default timed)")
    gate.add_argument("--rounds", type=int, default=3, help="launches per scenario, tier and backend")
    gate.add_argument("--passes", type=int, default=2, help="measured passes per launch")
    gate.add_argument("--duration-ms", type=int, default=30000, help="measured window per pass")
    gate.add_argument("--width", type=int, default=2560)
    gate.add_argument("--height", type=int, default=1440)
    gate.add_argument("--basepath", default=None, help="Quake 4 install path (default: Steam discovery)")
    gate.add_argument("--max-retries", type=int, default=1, help="repeat a launch whose GPU stayed idle at most this often")
    gate.add_argument("--machine", default="", help="name of the machine in the record (default: the budgets' reference name when the host matches it)")
    gate.add_argument("--labels", nargs="+", default=[], help="only the launches of these build labels (runs that hold other builds too)")
    gate.add_argument("--check-only", action="store_true", help="measure nothing: gate the existing runs given with --runs")
    gate.add_argument("--runs", nargs="+", default=[], help="with --check-only: existing run directories")
    gate.add_argument("--dry-run", action="store_true", help="plan the measuring run and write its scenario scripts; launch nothing")
    gate.add_argument("--verify-record", default="", metavar="RECORD", help="check a committed gate record for a release and exit; no GPU, no launch")
    gate.add_argument("--version", default="", metavar="X.Y.Z", help="with --verify-record: the release the record must name")
    gate.add_argument("--summary", default="", help="with --verify-record: also append the page to this file (the workflow's job summary)")
    gate.set_defaults(func=cmd_gate)
    sub.add_parser("self-test", help="exercise budgets, check and the gate on synthetic runs; no GPU, no launch").set_defaults(func=cmd_self_test)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
