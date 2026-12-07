#!/usr/bin/env python3
"""MP-26 Horde smoke: a headless dedicated server runs a short Horde run with
bot fighters, and optionally a hidden-window client joins to check that it
holds a replica of every monster.

The server runs fully headless (openQ4-ded). The client, when asked for with
--client, is a hidden window because the client executable always opens a
rendering context; it is the only way to exercise the client-side monster
replica, and it takes no input and plays no sound.

Bots join as fighters and hunt the monsters; the run still forces its waves
along with `hordeKillAll` so it ends on time. Evidence comes from
`hordeStatus` lines in both logs. The server's lines also measure the fight:
how often monsters hurt a fighter and how many monster kinds did, which
monsters had no route to their target, and how often a monster stuck running
into a wall was made to choose again.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import time
from pathlib import Path

from mp_round_remote_smoke import verify_runtime_is_current

ROOT = Path(__file__).resolve().parents[2]
EXE = ".exe" if os.name == "nt" else ""
BOT_NAMES = ("Cortez", "Rhodes", "Sledge", "Voss", "Strauss", "Kane", "Morris", "Tetzlaff")
STATUS = re.compile(r"HORDE_STATUS time=(\d+) client=(\d) wave=(\d+) round_state=(\d) alive=(\d+) spawning=(\d) "
                    r"boss=(-?\d+) theme=(\d+)(?: .*?)? entities=(\d+) living=(\d+) champions=(\d+) bosses=(\d+)")


def launch(command, cwd, console_path):
    flags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    console = console_path.open("w", encoding="utf-8")
    return subprocess.Popen(command, cwd=cwd, stdout=console, stderr=subprocess.STDOUT, creationflags=flags), console


def args_for(cvars):
    command = []
    for name, value in cvars.items():
        command += ["+set", name, str(value)]
    return command


COMBAT = re.compile(r"HORDE_STATUS time=\d+ client=0 wave=(\d+) .* nudges=(\d+) moved=(\d+) hits=(\d+) hurt=(\d+) attacker_kinds=(\d+)"
                    r"(?: spawned=(\d+) engaged=(\d+) engage_msec=(\d+))?")


def combat_by_wave(log):
    """The server's per-wave fight counters, taking each wave's last sample
    before the counters reset for the next wave."""
    waves = {}
    for m in COMBAT.finditer(log):
        wave, nudges, moved, hits, hurt, kinds, spawned, engaged, engage_msec = (int(v or 0) for v in m.groups())
        best = waves.get(wave)
        if best is None or hits >= best["hits"]:
            waves[wave] = {"nudges": nudges, "moved": moved, "hits": hits, "hurt": hurt, "attacker_kinds": kinds,
                           "spawned": spawned, "engaged": engaged, "engage_msec": engage_msec}
    return waves


def statuses(log, client):
    return [dict(zip(("time", "client", "wave", "round_state", "alive", "spawning", "boss", "theme",
                      "entities", "living", "champions", "bosses"), map(int, m.groups())))
            for m in STATUS.finditer(log) if int(m.group(2)) == client]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runtime-dir", type=Path, default=ROOT / ".install")
    parser.add_argument("--basepath", type=Path, required=True, help="Quake 4 install holding q4base")
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp/mp-horde-smoke")
    parser.add_argument("--map", dest="map_name", default="mp/q4dm1")
    parser.add_argument("--bots", type=int, default=2)
    parser.add_argument("--waves", type=int, default=3, help="how many waves the run plays")
    parser.add_argument("--start-wave", type=int, default=1,
                        help="si_hordeStartWave: begin the run at a later wave; si_hordeWaves becomes the "
                             "last wave the run reaches")
    parser.add_argument("--wave-seconds", type=int, default=25, help="how long each wave runs before hordeKillAll")
    parser.add_argument("--seed", type=int, default=7)
    parser.add_argument("--port", type=int, default=28981)
    parser.add_argument("--client", action="store_true", help="also join with a hidden-window client")
    parser.add_argument("--awakening-path", type=Path, help="fs_awakeningpath; with it the run is Horde over The Awakening")
    parser.add_argument("--client-without-awakening", action="store_true",
                        help="with --awakening-path: the client lacks The Awakening and must be refused at connect")
    parser.add_argument("--server-set", action="append", default=[], metavar="CVAR=VALUE",
                        help="extra server cvar, e.g. ai_debugActions=* (repeatable)")
    parser.add_argument("--client-set", action="append", default=[], metavar="CVAR=VALUE",
                        help="extra client cvar, e.g. gui_debugScript=4 (repeatable)")
    parser.add_argument("--wave-cmd", action="append", default=[], metavar="COMMAND",
                        help="server console command run every five seconds of each wave, e.g. hordeGiveAll quad (repeatable)")
    parser.add_argument("--client-cmd", action="append", default=[], metavar="COMMAND",
                        help="client console command run before its status loop, e.g. screenshots (repeatable)")
    parser.add_argument("--natural", action="store_true",
                        help="do not call hordeKillAll; let bots naturally clear or lose the run")
    parser.add_argument("--natural-seconds", type=int, default=120,
                        help="max seconds to run under --natural before quitting")
    parser.add_argument("--expect-outcome", choices=("win", "loss"),
                        help="under --natural: assert that the run logged 'Horde: run won' or 'Horde: run lost'")
    parser.add_argument("--timeout", type=int, default=420)
    args = parser.parse_args()

    runtime, output = args.runtime_dir.resolve(), args.output_dir.resolve()
    verify_runtime_is_current(runtime, f"openQ4-ded_x64{EXE}")
    ded, client_exe = runtime / f"openQ4-ded_x64{EXE}", runtime / f"openQ4-client_x64{EXE}"
    if not ded.is_file() or not (args.basepath / "q4base").is_dir():
        parser.error("a staged dedicated server and retail q4base assets are required")
    server_save, client_save = output / "server", output / "client"
    # over The Awakening each peer runs with fs_game q4xbase, so its files live there
    game_dir = "q4xbase" if args.awakening_path else "baseoq4"
    for save in (server_save, client_save):
        for directory in {"baseoq4", game_dir}:
            (save / directory / "logs").mkdir(parents=True, exist_ok=True)

    # the server's script: fighters, then each wave runs a while and is cleared
    # over The Awakening the client reloads into it before it joins; give it time
    lead = 60000 if args.awakening_path else 2000
    # without a client the fighters are all bots, and without si_allowNoHumans a match
    # with no human waits in warmup; the value only reaches the server info when set
    # after the map loads. With a client the match waits for it, as before.
    server_set = [] if args.client else ["si_allowNoHumans=1"]
    if args.start_wave > 1:
        # bots starting deep in a run lose it during the lead-in; given lives the
        # run lasts long enough to measure
        server_set.append("si_hordeLives=9")
    # a --server-set given on the command line still wins
    server_set += args.server_set
    # game cvars given with --server-set are applied again once the game module has registered them
    script = [f'set {pair.partition("=")[0]} "{pair.partition("=")[2]}"' for pair in server_set]
    script += [f"addbot {name} 3 exact" for name in BOT_NAMES[:args.bots]] + [f"waitMsec {lead}", "echo HORDE_SMOKE_BEGIN"]
    if args.natural:
        for _ in range(max(1, args.natural_seconds // 5)):
            script += ["waitMsec 5000", *args.wave_cmd, "hordeStatus monsters"]
    else:
        for _ in range(args.waves):
            for _ in range(max(1, args.wave_seconds // 5)):
                script += ["waitMsec 5000", *args.wave_cmd, "hordeStatus monsters"]
            script += ["hordeKillAll", "waitMsec 9000", "hordeStatus"]
    script += ["waitMsec 3000", "hordeStatus", "echo HORDE_SMOKE_END", "quit"]
    (server_save / game_dir / "horde_smoke.cfg").write_text("\n".join(script) + "\n", encoding="utf-8")

    common = {"fs_basepath": args.basepath.resolve(), "logFile": 2, "logFileName": "logs/openq4.log",
              "developer": 1, "net_ip": "127.0.0.1", "net_LANServer": 1, "si_pure": 0}
    if args.awakening_path:
        common["fs_awakeningpath"] = args.awakening_path.resolve()
    server = {**common, "fs_savepath": server_save, "fs_devpath": server_save, "net_port": args.port,
              "net_serverDedicated": 1, "si_gameType": "Horde",
              "si_hordeWaves": args.start_wave + args.waves - 1, "si_hordeStartWave": args.start_wave,
              "si_hordeAwakening": 1 if args.awakening_path else 0,
              "si_maxPlayers": args.bots + 2, "si_warmup": 0, "si_useReady": 0, "si_roundWarmupDelay": 3,
              "si_roundEndDelay": 2, "si_timeLimit": 0, "g_hordeSeed": args.seed, "bot_enable": 1,
              "bot_minPlayers": 0, "bot_chat": 0, "g_autoExecAfterMapLoad": "horde_smoke.cfg",
              "g_autoExecAfterMapLoadDelayMs": 500}
    for pair in server_set:
        name, _, value = pair.partition("=")
        server[name] = value
    server_cmd = [str(ded)] + args_for(server) + ["+spawnServer", args.map_name]
    (output / "server-launch.json").write_text(json.dumps(server_cmd, indent=2), encoding="utf-8")

    started = time.time()
    server_proc, server_console = launch(server_cmd, runtime, output / "server-console.log")
    client_proc = client_console = None
    try:
        if args.client:
            if not client_exe.is_file():
                parser.error("--client needs the staged client")
            (client_save / game_dir / "horde_client.cfg").write_text(
                "\n".join([*args.client_cmd, "hordeStatus", *(["waitMsec 3000", "hordeStatus"] * 60)]) + "\n", encoding="utf-8")
            client_common = dict(common)
            if args.client_without_awakening:
                client_common.pop("fs_awakeningpath", None)
            client = {**client_common, "fs_savepath": client_save, "fs_devpath": client_save,
                      "win_allowMultipleInstances" if os.name == "nt" else "sys_allowMultipleInstances": 1,
                      "r_hiddenWindow": 1, "r_fullscreen": 0, "r_mode": -1, "r_customWidth": 640,
                      "r_customHeight": 480, "r_renderApi": "gl", "s_noSound": 1, "in_mouse": 0, "in_joystick": 0,
                      "ui_retained": 1, "ui_autoJoin": 1, "ui_spectate": "Play", "ui_name": "HordeClient",
                      "com_skipLoadingContinue": 1, "g_autoExecAfterMapLoad": "horde_client.cfg",
                      "g_autoExecAfterMapLoadDelayMs": 1000}
            for pair in args.client_set:
                name, _, value = pair.partition("=")
                client[name] = value
            # give the server time to build navigation and load before joining
            time.sleep(25)
            client_cmd = [str(client_exe)] + args_for(client) + ["+connect", f"127.0.0.1:{args.port}"]
            (output / "client-launch.json").write_text(json.dumps(client_cmd, indent=2), encoding="utf-8")
            client_proc, client_console = launch(client_cmd, runtime, output / "client-console.log")
        try:
            code = server_proc.wait(timeout=args.timeout)
        except subprocess.TimeoutExpired:
            server_proc.kill()
            server_proc.wait()
            code = -1
    finally:
        if client_proc is not None:
            client_proc.kill()
            client_proc.wait()
            client_console.close()
        server_console.close()

    server_log_path = server_save / game_dir / "logs" / "openq4.log"
    server_log = server_log_path.read_text(encoding="utf-8", errors="replace") if server_log_path.exists() else ""
    client_game_dir = "baseoq4" if args.client_without_awakening else game_dir
    client_log_path = client_save / client_game_dir / "logs" / "openq4.log"
    client_log = client_log_path.read_text(encoding="utf-8", errors="replace") if client_log_path.exists() else ""

    failures = []
    if code != 0 or "HORDE_SMOKE_END" not in server_log:
        failures.append(f"server did not finish its script (exit {code})")
    fatal = r"^.*(?:ERROR:|FATAL:|Unknown command|not valid in multiplayer mode|rvHordeGameState::UnpackState).*$"
    failures += re.findall(fatal, server_log, re.M)
    server_status = statuses(server_log, 0)
    waves = sorted({s["wave"] for s in server_status})
    # a refused client leaves no human to start the run; only the refusal is checked
    if not args.client_without_awakening:
        if not any(s["entities"] > 0 for s in server_status):
            failures.append("the server never fielded a monster")
        if len(waves) < 2 and args.expect_outcome != "loss":
            failures.append(f"the run did not advance past one wave (waves seen: {waves})")
    outcome = "won" if "Horde: run won at wave" in server_log else ("lost" if "Horde: run lost at wave" in server_log else "none")
    if args.expect_outcome == "win" and outcome != "won":
        failures.append(f"expected natural win outcome, observed {outcome!r}")
    elif args.expect_outcome == "loss" and outcome != "lost":
        failures.append(f"expected natural loss outcome, observed {outcome!r}")
    # monsters that are in the fight: shown, running their AI, animating
    monster_lines = re.findall(r"HORDE_MONSTER (.*)", server_log)
    active = [line for line in monster_lines if " hidden=0 " in line and not line.rstrip().endswith("legs=")
              and "move=MOVE_NONE" not in line]
    if not args.client_without_awakening and monster_lines and not active:
        failures.append("no monster ever moved: every one stood hidden, unanimated or without a move command")
    # how the fight went: the monsters must hurt the fighters, and more than one kind of them
    combat = combat_by_wave(server_log)
    # each hit a monster lands, from the server's developer print
    attackers = {}
    for kind in re.findall(r"Horde: (\S+) hurt ", server_log):
        attackers[kind] = attackers.get(kind, 0) + 1
    tactics = {}
    for line in monster_lines:
        m = re.search(r" tac=(\w+)", line)
        if m:
            tactics[m.group(1)] = tactics.get(m.group(1), 0) + 1
    no_route = [line.split()[0] + " " + line.split()[1] for line in monster_lines if " route=0 " in line]
    if not args.client_without_awakening and monster_lines:
        if not any(w["hits"] for w in combat.values()):
            failures.append("no monster ever hurt a fighter")
        elif len(attackers) < 2 and len({l.split()[1] for l in monster_lines}) > 1:
            failures.append(f"only one kind of monster ever hurt a fighter: {sorted(attackers)}")
    # how attacks fared while monsters saw their target: the last tally of each kind
    attack_tally = {}
    for kind, fields in re.findall(r"HORDE_ATTACKS kind=(\w+) (.*)", server_log):
        attack_tally[kind] = {k: int(v) for k, v in (pair.split("=") for pair in fields.split())}
    navigation = re.findall(r"aasEnsure: .*", server_log)
    fielded = re.findall(r"Horde: (\d+) of (\d+) monster types can be fielded", server_log)
    sounds_matches = [int(v) for v in re.findall(r"HORDE_STATUS .*? client=0 .*? sounds=(\d+)", server_log)]
    report = {"map": args.map_name, "awakening": bool(args.awakening_path), "start_wave": args.start_wave, "exit_code": code, "elapsed_seconds": round(time.time() - started, 1),
              "outcome": outcome, "broadcast_sounds": max(sounds_matches, default=0),
              "waves_seen": waves, "navigation": navigation, "fielded": fielded,
              "wave_plans": re.findall(r"Horde: wave \d+, .*", server_log),
              "max_server_monsters": max((s["entities"] for s in server_status), default=0),
              "monster_samples": len(monster_lines), "moving_samples": len(active),
              "combat_by_wave": combat, "hits_by_attacker": attackers, "attack_tally": attack_tally, "tactics": tactics, "no_route_samples": len(no_route),
              "no_route_examples": sorted(set(no_route))[:12]}
    if args.client and args.client_without_awakening:
        # refused before it follows the server: no replica, and the reason logged
        report["client_refused"] = "not installed on this computer" in client_log
        if not report["client_refused"]:
            failures.append("the client without The Awakening was not refused")
        if statuses(client_log, 1):
            failures.append("the client without The Awakening joined the run")
    elif args.client:
        client_status = statuses(client_log, 1)
        failures += [f"client: {line}" for line in re.findall(fatal + r"|^.*ClientReadSnapshot.*$", client_log, re.M)]
        report["max_client_replicas"] = max((s["living"] for s in client_status), default=0)
        report["client_samples"] = len(client_status)
        if not any(s["living"] > 0 for s in client_status):
            failures.append("the client never held a living monster replica")
    report["warnings"] = sorted(set(re.findall(r"^.*WARNING:.*$", server_log, re.M)))[:40]
    report["failures"] = failures
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({**report, "warnings": len(report["warnings"])}, indent=2))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
