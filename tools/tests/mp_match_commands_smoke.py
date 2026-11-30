#!/usr/bin/env python3
"""Two hidden clients play the MP-12 match commands on a casual server, input-free.

A hidden listen host and one remote client, both human, run two scenarios:

team  Team DM. The client locks its own team (g_teamLock 1); the host locks the
      other and the client is kept off it; `players` lists both; a client that
      is not an admin is refused `serverNextMap`; the client logs in as an admin and,
      while playing, locks and unlocks a team, pauses and resumes the match, is
      refused `forcevote` with no vote running, moves itself with `setteam` and
      finally forfeits a side, which ends the match.
duel  Duel. The client calls a Duel timeout and ends it with timein; the host
      falls behind with `kill`; the leading client is refused a forfeit; the
      trailing host forfeits, which ends the match.

Every step reads the host's authoritative state (openq4_reportMPState). Commands
reach each process through a script pump (see mp_duel_queue_smoke.py); nothing
synthesizes input.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import time
from pathlib import Path

from mp_round_remote_smoke import read_log, verify_runtime_is_current, write_script

ROOT = Path(__file__).resolve().parents[2]
ROLES = ("host", "client")
ADMIN_PASSWORD = "match-commands-smoke-admin"


class Run:
    def __init__(self, args, scenario: str):
        self.args, self.scenario = args, scenario
        self.runtime = args.runtime_dir.resolve()
        self.output = args.output_dir.resolve() / scenario
        self.games = {role: self.output / role / "baseoq4" for role in ROLES}
        self.logs = {role: game / "logs/openq4.log" for role, game in self.games.items()}
        self.loops, self.processes, self.streams = {}, {}, []
        self.numbers = {role: 0 for role in ROLES}
        self.operation = 0
        self.deadline = time.monotonic() + args.timeout
        self.checks: list[dict] = []
        for role, game in self.games.items():
            game.mkdir(parents=True, exist_ok=True)
            if self.logs[role].is_file():
                self.logs[role].unlink()
            self.loops[role] = game / "mc_commands.cfg"
            write_script(self.loops[role], ["// waiting"])
            write_script(game / "mc_pump.cfg", ["exec mc_commands.cfg", "waitMsec 250", "vstr oq4_mc_pump"])
            write_script(game / "mc_start.cfg", ['set oq4_mc_cmd_1 "exec mc_step_1.cfg"', 'set oq4_mc_pump "exec mc_pump.cfg"',
                                                 "echo MP_MC_LOADED", "exec mc_pump.cfg"])

    def launch(self, role):
        a = self.args
        team = self.scenario == "team"
        cvars = {
            "win_allowMultipleInstances" if os.name == "nt" else "sys_allowMultipleInstances": "1",
            "fs_basepath": str(a.basepath.resolve()), "fs_savepath": str(self.games[role].parent),
            "fs_devpath": str(self.games[role].parent), "fs_game": "baseoq4", "com_gameMode": "MP",
            "r_fullscreen": "0", "r_borderless": "0", "r_fullscreenDesktop": "0", "r_borderlessDefaultMigrated": "1",
            "r_mode": "-1", "r_customWidth": "640", "r_customHeight": "480", "r_windowWidth": "640", "r_windowHeight": "480",
            "r_hiddenWindow": "1", "in_mouse": "0", "in_joystick": "0", "s_noSound": "1",
            "r_renderApi": a.renderer, "com_maxfps": "60", "r_swapInterval": "0", "logFile": "2",
            "logFileName": "logs/openq4.log", "developer": "1", "ui_autoJoin": "1", "ui_spectate": "Play",
            "ui_name": "Hoster" if role == "host" else "Joiner", "ui_team": "Marine" if role == "host" else "Strogg",
            "net_allowCheats": "1", "com_skipLoadingContinue": "1",
            "g_autoExecAfterMapLoad": "mc_start.cfg", "g_autoExecAfterMapLoadDelayMs": "500",
            "net_port": str(a.port + ROLES.index(role)), "net_ip": "127.0.0.1", "net_enableIPv6": "0",
        }
        if role == "host":
            cvars.update({
                "net_serverDedicated": "0", "net_LANServer": "1", "si_pure": "0", "si_maxPlayers": "4",
                "si_gameType": "Team DM" if team else "Duel", "bot_minPlayers": "0", "g_matchProfile": "casual",
                "si_warmup": "0" if team else "1", "si_useReady": "0", "si_minPlayers": "2", "si_countDown": "4",
                "si_timeLimit": "0", "si_fragLimit": "999", "si_autoBalance": "0", "g_gameReviewPause": "30",
                "si_timeouts": "0" if team else "1", "si_timeoutLength": "10", "g_teamLock": "1",
                "net_serverAdminPassword": ADMIN_PASSWORD, "si_allowVoting": "1", "g_mapRotation": "0",
            })
        command = [str(self.runtime / self.args.executable_name)]
        for key, value in cvars.items():
            command += ["+set", key, value]
        if len(cvars) + 1 > 64:
            raise RuntimeError("engine startup command limit exceeded")
        command += ["+spawnServer", "mp/q4dm1"] if role == "host" else ["+connect", f"127.0.0.1:{a.port}"]
        (self.output / f"{role}-launch.json").write_text(json.dumps(command, indent=2), encoding="utf-8")
        stream = (self.output / f"{role}-console.log").open("w", encoding="utf-8")
        self.streams.append(stream)
        self.processes[role] = subprocess.Popen(command, cwd=self.runtime, stdout=stream, stderr=subprocess.STDOUT)

    def texts(self):
        return {role: read_log(path) for role, path in self.logs.items()}

    def wait(self, label, predicate, timeout=60):
        until = min(self.deadline, time.monotonic() + timeout)
        while time.monotonic() < until:
            texts = self.texts()
            if re.search(r"FATAL ERROR|ERROR:|Unknown command", "\n".join(texts.values())):
                raise RuntimeError(f"engine failure during {label}")
            if any(p.poll() is not None for p in self.processes.values()):
                raise RuntimeError(f"a process ended during {label}")
            if predicate(texts):
                return texts
            time.sleep(0.2)
        raise RuntimeError(f"timeout during {label}")

    def perform(self, role, actions, settle=1500):
        """Run actions on one peer, then report the host's state after a settle time."""
        self.operation += 1
        self.numbers[role] += 1
        number = self.numbers[role]
        begin, end = f"MP_MC_BEGIN_{self.operation}", f"MP_MC_END_{self.operation}"
        write_script(self.games[role] / f"mc_step_{number}.cfg", [
            f'set oq4_mc_cmd_{number} ""', f'set oq4_mc_cmd_{number + 1} "exec mc_step_{number + 1}.cfg"',
            "echo " + begin, *actions, "echo " + end])
        write_script(self.loops[role], [f"vstr oq4_mc_cmd_{number}"])
        texts = self.wait(f"{role} {actions}", lambda t: re.search(r"\n" + end + r"(?:\s|$)", t[role]))
        section = texts[role].split("\n" + begin, 1)[-1].split("\n" + end, 1)[0]
        time.sleep(settle / 1000)
        return section, self.state()

    def state(self):
        self.operation += 1
        self.numbers["host"] += 1
        number = self.numbers["host"]
        marker = f"MP_MC_STATE_{self.operation}"
        write_script(self.games["host"] / f"mc_step_{number}.cfg", [
            f'set oq4_mc_cmd_{number} ""', f'set oq4_mc_cmd_{number + 1} "exec mc_step_{number + 1}.cfg"',
            "echo " + marker, "openq4_reportMPState", "echo " + marker + "_END"])
        write_script(self.loops["host"], [f"vstr oq4_mc_cmd_{number}"])
        texts = self.wait("state", lambda t: re.search(r"\n" + marker + r"_END(?:\s|$)", t["host"]))
        section = texts["host"].split("\n" + marker, 1)[-1].split("\n" + marker + "_END", 1)[0]
        values = {}
        for prefix in ("MP_STATE", "MP_MATCHCMD"):
            line = re.search(r"\n" + prefix + r" ([^\r\n]+)", section)
            if line:
                values.update({key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line[1])})
        players = {}
        for line in re.findall(r"\nMP_PLAYER ([^\r\n]+)", section):
            fields = {key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
            players[fields.get("slot", -1)] = fields
        values["players"] = players
        return values

    def check(self, name, condition, detail):
        self.checks.append({"check": name, "pass": bool(condition), "detail": detail})

    def close(self):
        for role in reversed(ROLES):
            process = self.processes.get(role)
            if process is None or process.poll() is not None:
                continue
            try:
                write_script(self.loops[role], ["quit"])
                process.wait(timeout=15)
            except Exception:
                pass
            if process.poll() is None:
                process.kill()  # Only the process launched by this test.
                process.wait()
        for stream in self.streams:
            stream.close()

    def start(self):
        self.launch("host")
        self.wait("host load", lambda t: "MP_MC_LOADED" in t["host"], 120)
        self.launch("client")
        self.wait("client load", lambda t: "MP_MC_LOADED" in t["client"], 120)

        def live(_):
            state = self.state()
            people = state["players"]
            return state.get("phase") == 3 and len(people) >= 2 and all(p.get("spectating") == 0 for p in people.values())
        until = time.monotonic() + 60
        while not live(None):
            if time.monotonic() > until:
                raise RuntimeError("the match never went live with both players in it")
            time.sleep(1)
        state = self.state()
        self.slot = next(slot for slot in state["players"] if slot != 0)

    def run_team(self):
        state = self.state()
        self.check("live", state["players"][self.slot].get("team") == 1 and state["players"][0].get("team") == 0,
                   state["players"])
        _, state = self.perform("client", ["lock"])
        self.check("player locks own team", state.get("lock_strogg") == 1 and state.get("lock_marine") == 0, state)
        _, state = self.perform("host", ["lock marine"])
        self.check("host locks the other team", state.get("lock_marine") == 1, state)
        section, state = self.perform("client", ["set ui_team Marine"], 2500)
        self.check("a locked team takes nobody", state["players"][self.slot].get("team") == 1
                   and "The Marine team is locked." in self.texts()["client"], state["players"])
        section, _ = self.perform("host", ["players"])
        self.check("players lists both", "2 player(s)" in section and "Joiner" in section and "locked: Marine Strogg" in section, section)
        self.perform("host", ["unlock marine"])
        _, state = self.perform("client", ["unlock"])
        self.check("unlock each team", state.get("lock_marine") == 0 and state.get("lock_strogg") == 0, state)
        self.perform("client", ["serverNextMap"], 2000)
        self.check("not an admin", "You are not logged in as a server admin." in self.texts()["client"], "client log")
        self.perform("client", [f'set net_clientAdminPassword "{ADMIN_PASSWORD}"', "admin"], 3000)
        self.check("admin login", "You are now a server admin." in self.texts()["client"], "client log")
        _, state = self.perform("client", ["lock marine"])
        self.check("playing admin locks a team", state.get("lock_marine") == 1, state)
        _, state = self.perform("client", ["unlock marine"])
        self.check("playing admin unlocks it", state.get("lock_marine") == 0, state)
        _, state = self.perform("client", ["pause"], 2500)
        self.check("playing admin pauses", state.get("pause") == 2, state)
        _, state = self.perform("client", ["timein"], 1500)
        self.check("playing admin resumes", state.get("pause") in (0, 3), state)
        self.wait("resume", lambda _: self.state().get("pause") == 0, 30)
        self.perform("client", ["forcevote yes"], 2000)
        self.check("forcevote needs a vote", re.search(r"Refused: that cannot be done now.|#str_233705", self.texts()["client"]) is not None, "client log")
        before = len(self.texts()["host"])
        _, state = self.perform("client", ["forfeit strogg"], 2500)
        host = self.texts()["host"][before:]
        self.check("admin forfeits a side with both teams playing", state.get("phase") == 5 and
                   ("Match forfeited" in host or "#str_41315" in host), state)
        _, state = self.perform("client", [f"setteam {self.slot} marine"], 2500)
        self.check("admin setteam moves itself", state["players"][self.slot].get("team") == 0, state["players"])
        self.check("admin log", '"event":"match"' in read_log(self.games["host"] / "logs/admin.ndjson"), "admin.ndjson")

    def run_duel(self):
        state = self.state()
        self.check("live", state.get("phase") == 3 and state.get("timeouts_marine") == 1 and state.get("timeouts_strogg") == 1, state)
        _, state = self.perform("client", ["timeout"], 2500)
        self.check("duel timeout", state.get("pause") == 2 and state.get("pause_kind") == 1 and
                   state.get("timeouts_marine", 1) + state.get("timeouts_strogg", 1) == 1, state)
        _, state = self.perform("client", ["timein"], 1500)
        self.wait("resume", lambda _: self.state().get("pause") == 0, 30)
        self.check("duel timein", True, state)
        # the host's own slot: a suicide costs it a frag, so the client leads
        _, state = self.perform("host", ["kill 0"], 3500)
        self.check("the host falls behind", state["players"][0].get("score", 0) < state["players"][self.slot].get("score", 0),
                   state["players"])
        section, state = self.perform("client", ["forfeit"], 2000)
        self.check("the leader may not forfeit", state.get("phase") == 3 and "not ahead" in section, section.strip())
        before = len(self.texts()["host"])
        _, state = self.perform("host", ["forfeit"], 2500)
        host = self.texts()["host"][before:]
        self.check("the trailing player forfeits", state.get("phase") == 5 and ("Match forfeited" in host or "#str_41315" in host), state)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runtime-dir", type=Path, default=ROOT / ".install")
    parser.add_argument("--executable-name", default="openQ4-client_x64.exe" if os.name == "nt" else "openQ4-client_x64")
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp/mp-match-commands-smoke")
    parser.add_argument("--basepath", type=Path, default=Path(r"C:\Program Files (x86)\Steam\steamapps\common\Quake 4"))
    parser.add_argument("--port", type=int, default=28851)
    parser.add_argument("--renderer", default="gl")
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--scenario", choices=("team", "duel", "both"), default="both")
    args = parser.parse_args()
    verify_runtime_is_current(args.runtime_dir.resolve(), args.executable_name)
    if not (args.runtime_dir / args.executable_name).is_file() or not args.basepath.is_dir():
        parser.error("the runtime executable and installed Quake 4 assets are required")
    report = {"status": "pass", "renderer": args.renderer, "scenarios": {}}
    for scenario in (("team", "duel") if args.scenario == "both" else (args.scenario,)):
        run = Run(args, scenario)
        error = ""
        try:
            run.start()
            getattr(run, f"run_{scenario}")()
        except Exception as failure:  # reported, never swallowed
            error = str(failure)
        finally:
            run.close()
        failed = [c for c in run.checks if not c["pass"]]
        report["scenarios"][scenario] = {"error": error, "checks": run.checks, "logs": {r: str(p) for r, p in run.logs.items()}}
        if error or failed:
            report["status"] = "fail"
    out = args.output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    (out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2), flush=True)
    return int(report["status"] != "pass")


if __name__ == "__main__":
    raise SystemExit(main())
