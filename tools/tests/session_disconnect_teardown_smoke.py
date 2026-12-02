#!/usr/bin/env python3
"""Qualify session disconnect, map-change, and failed-load resource teardown.

Verifies against a staged `.install/` runtime and retail Quake 4 assets that
disconnecting from multiplayer or single-player releases level-owned models,
OpenAL sound samples, animations, and level/gameplay GUIs while keeping menus
responsive, and that same-map reloads, map changes, failed map loads, remote
synced-CVar restoration, `reconnect`, dedicated-server `disconnect` -> re-host,
and server-initiated shutdown with a connected client all behave cleanly.

Usage:
    session_disconnect_teardown_smoke.py --basepath "<Quake 4>" --output-dir .tmp/disconnect-teardown
    session_disconnect_teardown_smoke.py --self-test
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

from mp_round_remote_smoke import read_log, verify_runtime_is_current, write_script

ROOT = Path(__file__).resolve().parents[2]
SUFFIX = ".exe" if os.name == "nt" else ""
COLOR_RE = re.compile(r"\^\d")


def strip_colors(text: str) -> str:
    return COLOR_RE.sub("", text)


def pick_free_udp_port(start: int = 28160, end: int = 28240) -> int:
    for port in range(start, end):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            try:
                sock.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    raise RuntimeError(f"no free UDP port in range {start}-{end}")


def extract_block(text: str, marker: str) -> str:
    clean = strip_colors(text)
    pattern = rf"{re.escape(marker)}[ \t]*\r?\n(.*?){re.escape(marker)}_END\b"
    matches = re.findall(pattern, clean, re.S)
    return matches[-1] if matches else ""


def parse_probe_metrics(block: str) -> dict[str, int | float | str | None]:
    models_m = re.search(r"\b(\d+)\s+loaded models\b", block)
    sounds_loaded_m = re.search(r"^\s*(\d+)\s+total samples loaded\b", block, re.M)
    openal_kib_m = re.search(r"Audio memory:\s+CPU=\d+\s+KiB\s+OpenAL=(\d+)\s+KiB", block)
    anims_m = re.search(r"memory used in\s+(\d+)\s+anims\b", block)
    guis_m = re.search(r"\b(\d+)\s+total Guis\b", block)
    crouch_m = re.search(r'"pm_crouchspeed"\s+is:"([^"]*)"', block)
    cyl_m = re.search(r'"pm_usecylinder"\s+is:"([^"]*)"', block)
    return {
        "models": int(models_m.group(1)) if models_m else None,
        "sounds_loaded": int(sounds_loaded_m.group(1)) if sounds_loaded_m else None,
        "openal_kib": int(openal_kib_m.group(1)) if openal_kib_m else None,
        "anims": int(anims_m.group(1)) if anims_m else None,
        "guis": int(guis_m.group(1)) if guis_m else None,
        "pm_crouchspeed": crouch_m.group(1) if crouch_m else None,
        "pm_usecylinder": cyl_m.group(1) if cyl_m else None,
    }


def parse_between(text: str, start_marker: str, end_marker: str) -> str:
    clean = strip_colors(text)
    pattern = rf"{re.escape(start_marker)}[ \t]*\r?\n(.*?){re.escape(end_marker)}\b"
    matches = re.findall(pattern, clean, re.S)
    return matches[-1] if matches else ""


def evaluate_mp_cycle(log: str) -> dict:
    clean = strip_colors(log)
    m_dm1 = parse_probe_metrics(extract_block(clean, "PROBE_MP_DM1"))
    m_restart = parse_probe_metrics(extract_block(clean, "PROBE_MP_RESTART"))
    m_dm2 = parse_probe_metrics(extract_block(clean, "PROBE_MP_DM2"))
    m_disc1 = parse_probe_metrics(extract_block(clean, "PROBE_MP_DISC1"))
    m_badmap = parse_probe_metrics(extract_block(clean, "PROBE_MP_BADMAP"))
    m_disc2 = parse_probe_metrics(extract_block(clean, "PROBE_MP_DISC2"))

    restart_span = parse_between(clean, "PROBE_MP_DM1_END", "PROBE_MP_RESTART")
    disc1_span = parse_between(clean, "PROBE_MP_DM2_END", "PROBE_MP_DISC1")
    disc2_span = parse_between(clean, "PROBE_MP_REHOST_END", "PROBE_MP_DISC2")

    checks = {
        "dm1_loaded_level_assets": (
            (m_dm1["models"] or 0) > 150
            and (m_dm1["sounds_loaded"] or 0) > 200
            and (m_dm1["openal_kib"] or 0) > 20000
            and (m_dm1["guis"] or 0) >= 35
        ),
        "same_map_restart_fast_no_sound_purge": (
            (m_restart["models"] or 0) > 150
            and "sound samples from earlier levels freed" not in restart_span
        ),
        "different_map_loaded_dm2": (
            "msec to load mp/q4dm2" in clean and (m_dm2["models"] or 0) > 150
        ),
        "disc1_single_map_shutdown": disc1_span.count("Game Map Shutdown") == 1,
        "disc1_ran_release_level_resources": "idSessionLocal::ReleaseLevelResources:" in disc1_span,
        "disc1_released_models": m_disc1["models"] is not None and m_disc1["models"] <= 15,
        "disc1_released_sounds": (
            m_disc1["sounds_loaded"] is not None
            and m_disc1["sounds_loaded"] <= 15
            and m_disc1["openal_kib"] is not None
            and m_disc1["openal_kib"] <= 2048
        ),
        "disc1_released_guis": (
            m_disc1["guis"] is not None
            and m_dm1["guis"] is not None
            and m_disc1["guis"] <= 24
            and m_disc1["guis"] < m_dm1["guis"]
        ),
        "failed_map_recovered_cleanly": (
            (
                "Can't find map maps/nonexistent_disconnect_teardown_test" in clean
                or "couldn't load maps/nonexistent_disconnect_teardown_test" in clean
            )
            and m_badmap["models"] is not None
            and m_badmap["models"] <= 15
            and m_badmap["sounds_loaded"] is not None
            and m_badmap["sounds_loaded"] <= 15
            and m_badmap["guis"] is not None
            and m_badmap["guis"] <= 24
        ),
        "disc2_single_map_shutdown": disc2_span.count("Game Map Shutdown") == 1,
        "disc2_matches_clean_baseline": (
            m_disc2["models"] is not None
            and m_disc2["models"] <= 15
            and m_disc2["sounds_loaded"] is not None
            and m_disc2["sounds_loaded"] <= 15
            and m_disc2["openal_kib"] is not None
            and m_disc2["openal_kib"] <= 2048
            and m_disc2["guis"] is not None
            and m_disc2["guis"] <= 24
        ),
        "no_fatal_errors": "FATAL" not in clean and "Sys_Error" not in clean,
    }
    return {
        "passed": all(checks.values()),
        "checks": checks,
        "metrics": {
            "dm1": m_dm1,
            "restart": m_restart,
            "dm2": m_dm2,
            "disc1": m_disc1,
            "badmap": m_badmap,
            "disc2": m_disc2,
        },
    }


def evaluate_sp_disconnect(log: str) -> dict:
    clean = strip_colors(log)
    m_in = parse_probe_metrics(extract_block(clean, "PROBE_SP_INGAME"))
    m_out = parse_probe_metrics(extract_block(clean, "PROBE_SP_DISC"))
    disc_span = parse_between(clean, "PROBE_SP_INGAME_END", "PROBE_SP_DISC")

    checks = {
        "sp_loaded_level_assets": (
            (m_in["models"] or 0) > 500
            and (m_in["sounds_loaded"] or 0) > 500
            and (m_in["anims"] or 0) > 400
            and (m_in["guis"] or 0) >= 45
        ),
        "sp_single_map_shutdown": disc_span.count("Game Map Shutdown") == 1,
        "sp_ran_release_level_resources": "idSessionLocal::ReleaseLevelResources:" in disc_span,
        "sp_released_models": m_out["models"] is not None and m_out["models"] <= 20,
        "sp_released_sounds": (
            m_out["sounds_loaded"] is not None
            and m_out["sounds_loaded"] <= 15
            and m_out["openal_kib"] is not None
            and m_out["openal_kib"] <= 2048
        ),
        "sp_released_anims": (
            m_out["anims"] is not None
            and m_in["anims"] is not None
            and m_out["anims"] < m_in["anims"] // 3
        ),
        "sp_released_guis": (
            m_out["guis"] is not None
            and m_in["guis"] is not None
            and m_out["guis"] <= 24
            and m_out["guis"] < m_in["guis"]
        ),
        "no_fatal_errors": "FATAL" not in clean and "Sys_Error" not in clean,
    }
    return {
        "passed": all(checks.values()),
        "checks": checks,
        "metrics": {"ingame": m_in, "after_disconnect": m_out},
    }


def evaluate_remote_and_dedicated(client_log: str, ded_log: str, client_cfg: str) -> dict:
    cli = strip_colors(client_log)
    ded = strip_colors(ded_log)

    m_conn1 = parse_probe_metrics(extract_block(cli, "PROBE_CLI_CONN1"))
    m_disc1 = parse_probe_metrics(extract_block(cli, "PROBE_CLI_DISC1"))
    m_reconn = parse_probe_metrics(extract_block(cli, "PROBE_CLI_RECONN"))
    m_srvkill = parse_probe_metrics(extract_block(cli, "PROBE_CLI_SRVKILL"))

    m_ded_up = parse_probe_metrics(extract_block(ded, "PROBE_DED_UP"))
    m_ded_disc = parse_probe_metrics(extract_block(ded, "PROBE_DED_DISC"))
    m_ded_rehost = parse_probe_metrics(extract_block(ded, "PROBE_DED_REHOST"))

    ded_disc_span = parse_between(ded, "PROBE_DED_UP_END", "PROBE_DED_DISC")
    saved_cyl = re.findall(r'^\s*seta\s+pm_usecylinder\s+"?([^"\s]*)"?', client_cfg, re.M | re.I)

    checks = {
        "client_conn1_synced_cvars": (
            m_conn1["pm_crouchspeed"] == "160"
            and m_conn1["pm_usecylinder"] == "8"
            and (m_conn1["models"] or 0) > 150
        ),
        "client_disc1_restored_cvars": (
            m_disc1["pm_crouchspeed"] == "80" and m_disc1["pm_usecylinder"] == "1"
        ),
        "client_disc1_released_resources": (
            m_disc1["models"] is not None
            and m_disc1["models"] <= 15
            and m_disc1["sounds_loaded"] is not None
            and m_disc1["sounds_loaded"] <= 15
            and m_disc1["openal_kib"] is not None
            and m_disc1["openal_kib"] <= 2048
            and m_disc1["guis"] is not None
            and m_disc1["guis"] <= 24
        ),
        "client_reconnect_succeeded": (
            m_reconn["pm_crouchspeed"] == "160"
            and m_reconn["pm_usecylinder"] == "8"
            and (m_reconn["models"] or 0) > 150
        ),
        "client_server_shutdown_restored_cvars": (
            m_srvkill["pm_crouchspeed"] == "80" and m_srvkill["pm_usecylinder"] == "1"
        ),
        "client_server_shutdown_released_resources": (
            m_srvkill["models"] is not None
            and m_srvkill["models"] <= 15
            and m_srvkill["sounds_loaded"] is not None
            and m_srvkill["sounds_loaded"] <= 15
            and m_srvkill["openal_kib"] is not None
            and m_srvkill["openal_kib"] <= 2048
            and m_srvkill["guis"] is not None
            and m_srvkill["guis"] <= 24
        ),
        "client_received_server_shutdown_notice": (
            "Server has shut down" in cli
            or "Server shutting down" in cli
            or "Disconnected from server" in cli
        ),
        "client_config_did_not_persist_server_cvar": not (saved_cyl and saved_cyl[-1] == "8"),
        "ded_loaded_dm1": (m_ded_up["models"] or 0) > 150,
        "ded_single_map_shutdown": ded_disc_span.count("Game Map Shutdown") == 1,
        "ded_released_models": m_ded_disc["models"] is not None and m_ded_disc["models"] <= 10,
        "ded_rehosted_dm2_same_port": (
            "msec to load mp/q4dm2" in ded and (m_ded_rehost["models"] or 0) > 150
        ),
        "no_fatal_errors": (
            "FATAL" not in cli
            and "Sys_Error" not in cli
            and "FATAL" not in ded
            and "Sys_Error" not in ded
        ),
    }
    return {
        "passed": all(checks.values()),
        "checks": checks,
        "metrics": {
            "client_conn1": m_conn1,
            "client_disc1": m_disc1,
            "client_reconn": m_reconn,
            "client_srvkill": m_srvkill,
            "ded_up": m_ded_up,
            "ded_disc": m_ded_disc,
            "ded_rehost": m_ded_rehost,
            "client_saved_pm_usecylinder": saved_cyl,
        },
    }


def probe_commands(marker: str, include_anims: bool = False, include_cvars: bool = False) -> list[str]:
    cmds = [f"echo {marker}", "listModels", "listSounds", "listGuis"]
    if include_anims:
        cmds.append("listAnims")
    if include_cvars:
        cmds.extend(["pm_crouchspeed", "pm_usecylinder"])
    cmds.append(f"echo {marker}_END")
    return cmds


def common_client_cvars(
    assets: Path, home: Path, cache: Path, log_name: str, extra: dict[str, str]
) -> dict[str, str]:
    cvars = {
        "fs_basepath": str(assets),
        "fs_savepath": str(home),
        "fs_homepath": str(home),
        "fs_cachepath": str(cache),
        "logFile": "2",
        "logFileName": log_name,
        "developer": "1",
        "s_noSound": "0",
        "s_muteUnfocused": "0",
        "in_mouse": "0",
        "in_joystick": "0",
        "com_skipLoadingContinue": "1",
        "com_loadingContinueAutoAdvance": "1000",
        "g_autoSkipCinematics": "1",
        "com_skipLogoVideos": "1",
        ("win_allowMultipleInstances" if os.name == "nt" else "sys_allowMultipleInstances"): "1",
        "r_renderApi": "gl",
        "r_fullscreen": "0",
        "r_fullscreenDesktop": "0",
        "r_borderless": "0",
        "r_borderlessDefaultMigrated": "1",
        "r_hiddenWindow": "1",
        "r_mode": "-1",
        "r_customWidth": "640",
        "r_customHeight": "360",
        "r_windowWidth": "640",
        "r_windowHeight": "360",
        "r_swapInterval": "0",
        "ui_retained": "1",
        "net_ip": "127.0.0.1",
    }
    cvars.update(extra)
    return cvars


def launch_process(
    exe: Path, cwd: Path, cvars: dict[str, str], tail_args: list[str], env: dict[str, str], console_log: Path
) -> subprocess.Popen:
    cmd = [str(exe)]
    for k, v in cvars.items():
        cmd.extend(["+set", k, v])
    cmd.extend(tail_args)
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    handle = console_log.open("w", encoding="utf-8", errors="replace")
    proc = subprocess.Popen(
        cmd,
        cwd=cwd,
        stdin=subprocess.DEVNULL,
        stdout=handle,
        stderr=subprocess.STDOUT,
        env=env,
        creationflags=flags,
    )
    proc._console_handle = handle  # type: ignore[attr-defined]
    return proc


def stop_process(proc: subprocess.Popen, wait_sec: float = 5.0) -> int:
    try:
        if proc.poll() is None:
            try:
                proc.wait(timeout=wait_sec)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=10.0)
        return proc.returncode if proc.returncode is not None else -1
    finally:
        handle = getattr(proc, "_console_handle", None)
        if handle is not None:
            handle.close()


def wait_for_log(log_path: Path, needle: str, timeout: float, proc: subprocess.Popen | None = None) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        text = read_log(log_path)
        if needle in strip_colors(text):
            return text
        if proc is not None and proc.poll() is not None:
            return read_log(log_path)
        time.sleep(0.25)
    raise TimeoutError(f"timed out waiting for {needle!r} in {log_path}")


def run_mp_cycle(runtime: Path, assets: Path, output: Path, cache: Path, timeout: int) -> dict:
    home = output / "mp_cycle"
    game = home / "baseoq4"
    game.mkdir(parents=True, exist_ok=True)
    port = pick_free_udp_port(28160, 28200)
    script = [
        *probe_commands("PROBE_MP_DM1"),
        "serverMapRestart",
        "waitMsec 1000",
        *probe_commands("PROBE_MP_RESTART"),
        "set si_map mp/q4dm2",
        "serverMapRestart",
        "waitMsec 1000",
        *probe_commands("PROBE_MP_DM2"),
        "disconnect",
        "waitMsec 500",
        *probe_commands("PROBE_MP_DISC1"),
        "map nonexistent_disconnect_teardown_test",
        "waitMsec 500",
        *probe_commands("PROBE_MP_BADMAP"),
        "set si_gameType DM",
        "set si_map mp/q4dm1",
        "spawnServer mp/q4dm1",
        "waitMsec 1000",
        "echo PROBE_MP_REHOST_END",
        "disconnect",
        "waitMsec 500",
        *probe_commands("PROBE_MP_DISC2"),
        "quit",
    ]
    write_script(game / "mp_cycle.cfg", script)
    cvars = common_client_cvars(
        assets,
        home,
        cache,
        "logs/openq4.log",
        {
            "ui_autoJoin": "1",
            "si_gameType": "DM",
            "si_map": "mp/q4dm1",
            "net_LANServer": "1",
            "net_port": str(port),
            "g_autoExecAfterMapLoad": "mp_cycle.cfg",
            "g_autoExecAfterMapLoadDelayMs": "800",
        },
    )
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", ALSOFT_DRIVERS="null")
    proc = launch_process(
        runtime / f"openQ4-client_x64{SUFFIX}",
        runtime,
        cvars,
        ["+spawnServer", "mp/q4dm1"],
        env,
        home / "console.log",
    )
    rc = stop_process(proc, wait_sec=timeout)
    log = read_log(game / "logs" / "openq4.log")
    result = evaluate_mp_cycle(log)
    result["exitCode"] = rc
    return result


def run_sp_disconnect(runtime: Path, assets: Path, output: Path, cache: Path, timeout: int) -> dict:
    home = output / "sp_disconnect"
    game = home / "baseoq4"
    game.mkdir(parents=True, exist_ok=True)
    script = [
        *probe_commands("PROBE_SP_INGAME", include_anims=True),
        "disconnect",
        "waitMsec 500",
        *probe_commands("PROBE_SP_DISC", include_anims=True),
        "quit",
    ]
    write_script(game / "sp_disc.cfg", script)
    cvars = common_client_cvars(
        assets,
        home,
        cache,
        "logs/openq4.log",
        {
            "ui_autoJoin": "0",
            "si_gameType": "singleplayer",
            "g_autoExecAfterMapLoad": "sp_disc.cfg",
            "g_autoExecAfterMapLoadDelayMs": "800",
        },
    )
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", ALSOFT_DRIVERS="null")
    proc = launch_process(
        runtime / f"openQ4-client_x64{SUFFIX}",
        runtime,
        cvars,
        ["+map", "game/airdefense1"],
        env,
        home / "console.log",
    )
    rc = stop_process(proc, wait_sec=timeout)
    log = read_log(game / "logs" / "openq4.log")
    result = evaluate_sp_disconnect(log)
    result["exitCode"] = rc
    return result


def run_remote_and_dedicated(runtime: Path, assets: Path, output: Path, cache: Path, timeout: int) -> dict:
    ded_home = output / "ded_server"
    ded_game = ded_home / "baseoq4"
    ded_game.mkdir(parents=True, exist_ok=True)
    cli_home = output / "remote_client"
    cli_game = cli_home / "baseoq4"
    cli_game.mkdir(parents=True, exist_ok=True)

    srv_port = pick_free_udp_port(28200, 28240)
    cli_port = pick_free_udp_port(srv_port + 1, 28280)
    rcon_pw = "oq4disc_test_password_01"
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", ALSOFT_DRIVERS="null")

    ded_cvars = {
        "fs_basepath": str(assets),
        "fs_savepath": str(ded_home),
        "fs_homepath": str(ded_home),
        "fs_cachepath": str(cache),
        "logFile": "2",
        "logFileName": "logs/openq4.log",
        "developer": "1",
        "si_gameType": "DM",
        "si_map": "mp/q4dm1",
        "si_pure": "0",
        "net_ip": "127.0.0.1",
        "net_port": str(srv_port),
        "net_LANServer": "1",
        "net_serverRemoteConsolePassword": rcon_pw,
        "pm_crouchspeed": "160",
        "pm_usecylinder": "8",
        ("win_allowMultipleInstances" if os.name == "nt" else "sys_allowMultipleInstances"): "1",
    }
    write_script(ded_game / "ded_probe_up.cfg", probe_commands("PROBE_DED_UP"))
    write_script(ded_game / "ded_shutdown.cfg", [
        "disconnect",
        "waitMsec 200",
        *probe_commands("PROBE_DED_DISC"),
        "set si_map mp/q4dm2",
        "spawnServer mp/q4dm2",
        "waitMsec 300",
        *probe_commands("PROBE_DED_REHOST"),
        "disconnect",
        "quit",
    ])

    ded_log_path = ded_game / "logs" / "openq4.log"
    cli_log_path = cli_game / "logs" / "openq4.log"
    ded_proc = launch_process(
        runtime / f"openQ4-ded_x64{SUFFIX}",
        runtime,
        ded_cvars,
        ["+spawnServer", "mp/q4dm1", "+exec", "ded_probe_up.cfg"],
        env,
        ded_home / "console.log",
    )
    cli_proc = None
    try:
        wait_for_log(ded_log_path, "PROBE_DED_UP_END", timeout=min(timeout, 90), proc=ded_proc)

        # Client connects, checks synced CVars, disconnects (restores CVars & frees memory),
        # reconnects (re-applies synced CVars), triggers server-side `exec ded_shutdown.cfg` via rcon,
        # waits for server-initiated disconnect notice, checks restored CVars & freed memory, then quits.
        write_script(cli_game / "cli_phase1.cfg", [
            *probe_commands("PROBE_CLI_CONN1", include_cvars=True),
            "set g_autoExecAfterMapLoad cli_phase2.cfg",
            "disconnect",
            "waitMsec 500",
            *probe_commands("PROBE_CLI_DISC1", include_cvars=True),
            "reconnect",
        ])
        write_script(cli_game / "cli_phase2.cfg", [
            *probe_commands("PROBE_CLI_RECONN", include_cvars=True),
            f"set net_clientRemoteConsoleAddress 127.0.0.1:{srv_port}",
            f"set net_clientRemoteConsolePassword {rcon_pw}",
            "rcon exec ded_shutdown.cfg",
            "waitMsec 2500",
            *probe_commands("PROBE_CLI_SRVKILL", include_cvars=True),
            "quit",
        ])
        cli_cvars = common_client_cvars(
            assets,
            cli_home,
            cache,
            "logs/openq4.log",
            {
                "ui_autoJoin": "1",
                "si_gameType": "DM",
                "net_port": str(cli_port),
                "pm_crouchspeed": "80",
                "pm_usecylinder": "1",
                "g_autoExecAfterMapLoad": "cli_phase1.cfg",
                "g_autoExecAfterMapLoadDelayMs": "1000",
            },
        )
        cli_proc = launch_process(
            runtime / f"openQ4-client_x64{SUFFIX}",
            runtime,
            cli_cvars,
            ["+connect", f"127.0.0.1:{srv_port}"],
            env,
            cli_home / "console.log",
        )
        cli_rc = stop_process(cli_proc, wait_sec=timeout)
        ded_rc = stop_process(ded_proc, wait_sec=30)
    finally:
        if cli_proc is not None and cli_proc.poll() is None:
            stop_process(cli_proc, wait_sec=2)
        if ded_proc.poll() is None:
            stop_process(ded_proc, wait_sec=2)

    cli_log = read_log(cli_log_path)
    ded_log = read_log(ded_log_path)
    cli_cfg_path = cli_game / "openQ4Config.cfg"
    cli_cfg = cli_cfg_path.read_text(encoding="latin-1", errors="replace") if cli_cfg_path.is_file() else ""
    result = evaluate_remote_and_dedicated(cli_log, ded_log, cli_cfg)
    result["clientExitCode"] = cli_rc
    result["dedExitCode"] = ded_rc
    return result


def synthetic_probe(
    marker: str,
    models: int,
    sounds: int,
    openal_kib: int,
    guis: int,
    anims: int | None = None,
    crouch: str | None = None,
    cyl: str | None = None,
) -> str:
    lines = [
        marker,
        f"{models} loaded models",
        f"  {sounds} total samples loaded",
        f"Audio memory: CPU=0 KiB OpenAL={openal_kib} KiB pending-input<=0 KiB aggregate<={openal_kib} KiB",
        f"  {guis} total Guis ( 3 copies, {guis} unique ), 10.00 total Mbytes",
    ]
    if anims is not None:
        lines.append(f"1000000 memory used in {anims} anims")
    if crouch is not None:
        lines.append(f'"pm_crouchspeed" is:"{crouch}" default:"80"')
    if cyl is not None:
        lines.append(f'"pm_usecylinder" is:"{cyl}" default:"1"')
    lines.append(f"{marker}_END")
    return "\n".join(lines) + "\n"


def self_test() -> int:
    mp_good = (
        synthetic_probe("PROBE_MP_DM1", 296, 553, 55000, 50)
        + "------------ Game Map Shutdown --------------\n"
        + synthetic_probe("PROBE_MP_RESTART", 296, 553, 55000, 50)
        + "  900 msec to load mp/q4dm2\n"
        + synthetic_probe("PROBE_MP_DM2", 253, 510, 48000, 48)
        + "------------ Game Map Shutdown --------------\n"
        + "idSessionLocal::ReleaseLevelResources: completed in 200 msec\n"
        + synthetic_probe("PROBE_MP_DISC1", 7, 5, 33, 19)
        + "Can't find map maps/nonexistent_disconnect_teardown_test.map\n"
        + synthetic_probe("PROBE_MP_BADMAP", 7, 5, 33, 19)
        + "PROBE_MP_REHOST_END\n"
        + "------------ Game Map Shutdown --------------\n"
        + "idSessionLocal::ReleaseLevelResources: completed in 180 msec\n"
        + synthetic_probe("PROBE_MP_DISC2", 7, 5, 33, 19)
    )
    assert evaluate_mp_cycle(mp_good)["passed"], evaluate_mp_cycle(mp_good)
    mp_leaked = mp_good.replace("7 loaded models", "296 loaded models", 1)
    assert not evaluate_mp_cycle(mp_leaked)["passed"]

    sp_good = (
        synthetic_probe("PROBE_SP_INGAME", 1131, 1252, 118000, 69, anims=820)
        + "------------ Game Map Shutdown --------------\n"
        + "idSessionLocal::ReleaseLevelResources: completed in 210 msec\n"
        + synthetic_probe("PROBE_SP_DISC", 11, 5, 33, 19, anims=117)
    )
    assert evaluate_sp_disconnect(sp_good)["passed"], evaluate_sp_disconnect(sp_good)
    sp_double = sp_good.replace(
        "------------ Game Map Shutdown --------------\n",
        "------------ Game Map Shutdown --------------\n------------ Game Map Shutdown --------------\n",
    )
    assert not evaluate_sp_disconnect(sp_double)["passed"]

    cli_good = (
        synthetic_probe("PROBE_CLI_CONN1", 296, 553, 55000, 50, crouch="160", cyl="8")
        + synthetic_probe("PROBE_CLI_DISC1", 7, 5, 33, 19, crouch="80", cyl="1")
        + synthetic_probe("PROBE_CLI_RECONN", 296, 553, 55000, 50, crouch="160", cyl="8")
        + "MessageBox: Disconnected from server - Server has shut down.\n"
        + synthetic_probe("PROBE_CLI_SRVKILL", 7, 5, 33, 19, crouch="80", cyl="1")
    )
    ded_good = (
        synthetic_probe("PROBE_DED_UP", 296, 0, 0, 0)
        + "------------ Game Map Shutdown --------------\n"
        + synthetic_probe("PROBE_DED_DISC", 4, 0, 0, 0)
        + "  120 msec to load mp/q4dm2\n"
        + synthetic_probe("PROBE_DED_REHOST", 253, 0, 0, 0)
    )
    assert evaluate_remote_and_dedicated(cli_good, ded_good, 'seta pm_usecylinder "1"\n')["passed"]
    assert not evaluate_remote_and_dedicated(cli_good, ded_good, 'seta pm_usecylinder "8"\n')["passed"]
    print("session_disconnect_teardown_smoke: self-test passed")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime-dir", type=Path, default=ROOT / ".install")
    parser.add_argument("--basepath", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--timeout", type=int, default=240, help="per-phase timeout in seconds")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    if args.self_test:
        return self_test()
    if not args.basepath or not args.output_dir:
        parser.error("--basepath and --output-dir are required unless --self-test is given")

    runtime = args.runtime_dir.resolve()
    assets = args.basepath.resolve()
    output = args.output_dir.resolve()
    verify_runtime_is_current(runtime)

    if output.exists():
        shutil.rmtree(output)
    output.mkdir(parents=True)
    cache = output / "cache"
    cache.mkdir(parents=True)

    started = time.monotonic()
    mp_res = run_mp_cycle(runtime, assets, output, cache, args.timeout)
    sp_res = run_sp_disconnect(runtime, assets, output, cache, args.timeout)
    rem_res = run_remote_and_dedicated(runtime, assets, output, cache, args.timeout)

    report = {
        "passed": mp_res["passed"] and sp_res["passed"] and rem_res["passed"],
        "seconds": round(time.monotonic() - started, 1),
        "mp_cycle": mp_res,
        "sp_disconnect": sp_res,
        "remote_and_dedicated": rem_res,
    }
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
