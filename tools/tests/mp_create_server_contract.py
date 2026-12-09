#!/usr/bin/env python3
"""Pin the Create Server page after its audit (30 November 2026).

The host sets every server setting players and admins rely on from the page,
not the console: the match type, the start (ready-up share, countdown), round
time, the scoreboard's time, the map vote and announcements after a match,
timeouts, team locks, forfeits, disconnect pauses and the rejoin window,
spectator chat and the caster view, hit feedback and aim assist, the vote
rules, the tick rate, connections per address, the records, the message of
the day and the admin and referee passwords. Each tab opens on a section
heading, every row explains itself in a tooltip, and the ready-up share
defaults to a majority (0.51, as Muff Mode's g_warmup_ready_percentage).
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "ui"))
LANGUAGES = ("english", "german", "french", "italian", "spanish", "brazilian", "czech",
             "hungarian", "polish", "russian", "turkish", "ukrainian")
# The host settings the audit brought onto the page, by CVar.
REQUIRED_SETTINGS = (
    "g_matchProfile", "si_warmupReadyPercentage", "si_countDown", "si_roundTimeLimit", "g_gameReviewPause", "g_mapPick",
    "g_intermissionAnnounce", "si_timeoutLength", "g_teamLock", "si_forfeit", "g_pauseOnDisconnect", "g_reconnectRestore",
    "g_spectatorChat", "g_casterAccess", "g_hitFeedback", "si_aimAssist", "g_votePercent", "g_voteLimit", "si_spectatorVote",
    "si_fps", "net_serverMaxClientsPerAddress", "g_identity", "g_ranking", "g_matchLog",
    # Horde (MP-26), on the page from its game type's commit
    "si_hordeWaves", "si_hordeStartWave", "si_hordeDifficulty", "si_hordeLives", "si_hordeAwakening",
    # and what the page already had, which must stay
    "si_timeouts", "si_spectatorLock", "g_inactivity", "si_itemTimers", "g_mapRotation", "g_mapQueue", "si_warmup",
    "si_useReady", "si_allowVoting", "bot_minPlayers",
    # Server auto-join settings (enabled by default)
    "si_autoJoin", "si_ownerAutoJoin",
)
REQUIRED_TEXTS = ("si_name", "si_motd", "g_password", "net_serverRemoteConsolePassword", "net_serverAdminPassword", "g_refPassword")


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    try:
        import retained_create_server as create
        import retained_tooltips as tooltips
        session = read("src/framework/Session_menu.cpp")
        table = re.search(r"RETAINED_CREATE_SETTINGS\[\] = \{(.*?)\n\};", session, re.S).group(1)
        cvars = set(re.findall(r'\{ "create\w+",\s+"\w+",\s+"(\w+)",', table))
        for cvar in REQUIRED_SETTINGS:
            require(cvar in cvars, f"Create Server sets {cvar}")
        texts = re.search(r"RETAINED_CREATE_TEXTS\[\] = \{(.*?)\n\};", session, re.S).group(1)
        for cvar in REQUIRED_TEXTS:
            require(f'"{cvar}"' in texts, f"Create Server takes {cvar} as text")
        # the match type follows the game type, also when the server starts
        start = session[session.index('if ( !idStr::Icmp( request, "createStart" ) ) {'):][:200]
        require("Session_SyncRetainedCreateProfile();" in start, "a competitive match type takes the started game type's profile")
        require(session.count("Session_SyncRetainedCreateProfile();") >= 3, "and follows each change of game type")
        require('"si_warmupReadyPercentage",	"0.51"' in read("src/game/gamesys/SysCvar.cpp"),
                "the ready-up share defaults to a majority")
        # every tab opens on a heading; every row of a tab is a setting or a heading
        rows = {f"create-{state}" for state, *_ in create.SETTINGS} | {"create-name", "create-mapcycle", "create-motd",
                                                                       "create-banlist"} | \
            {f"create-{state}" for state, *_ in create.PASSWORDS}
        for name, _key, idents in create.CREATE_TABS:
            require(idents[0] in create.HEADINGS, f"{name} opens on a section heading")
            for ident in idents:
                require(ident in rows or ident in create.HEADINGS, f"{name}: {ident} is a row or a heading")
        placed = {ident for _n, _k, idents in create.CREATE_TABS for ident in idents}
        require(rows <= placed, f"every row has a tab: {sorted(rows - placed)}")
        # every row explains itself
        require("createserver" in tooltips.PAGES, "Create Server's rows carry tooltips")
        missing = sorted(ident for ident in rows if ident not in tooltips.TOOLTIPS)
        require(not missing, f"rows without a tooltip: {missing}")
        # Score limit and time limit rows must pair a slider with a text box.
        kinds = {state: kind for state, _verb, _label, kind, *_ in create.SETTINGS}
        for state in ("fraglimit", "capturelimit", "controltime", "timelimit"):
            require(kinds.get(state) == "slider_entry", f"{state} uses a slider with a paired text box")
        # Start Server settings must archive across restarts.
        sys_cvar = read("src/game/gamesys/SysCvar.cpp")
        async_net = read("src/framework/async/AsyncNetwork.cpp")
        require(re.search(r'\bidCVar si_countDown\([^\n]*PC_CVAR_ARCHIVE', sys_cvar), "si_countDown is archived")
        require(re.search(r'\bidCVar si_weaponStay\([^\n]*PC_CVAR_ARCHIVE', sys_cvar), "si_weaponStay is archived")
        require(re.search(r'\bidCVar si_autoJoin\(\s*"si_autoJoin",\s*"1",\s*[^\n]*PC_CVAR_ARCHIVE', sys_cvar),
                "si_autoJoin defaults to 1 and is archived")
        require(re.search(r'\bidCVar si_ownerAutoJoin\(\s*"si_ownerAutoJoin",\s*"1",\s*[^\n]*PC_CVAR_ARCHIVE', sys_cvar),
                "si_ownerAutoJoin defaults to 1 and is archived")
        session_cpp = read("src/framework/Session.cpp")
        require(re.search(r'\{\s*"si_autoJoin",\s*"1",\s*CVAR_BOOL \| CVAR_SERVERINFO\s*\}', session_cpp),
                "Session_DeclareMultiplayerMenuGameCVars defaults si_autoJoin to 1")
        require(re.search(r'\{\s*"si_ownerAutoJoin",\s*"1",\s*CVAR_BOOL \| CVAR_SERVERINFO\s*\}', session_cpp),
                "Session_DeclareMultiplayerMenuGameCVars defaults si_ownerAutoJoin to 1")
        require(re.search(r'\{\s*"si_hordeWaves",\s*"12",\s*CVAR_INTEGER \| CVAR_SERVERINFO\s*\}', session_cpp),
                "Session_DeclareMultiplayerMenuGameCVars declares si_hordeWaves")
        require(re.search(r'\{\s*"si_hordeStartWave",\s*"1",\s*CVAR_INTEGER \| CVAR_SERVERINFO\s*\}', session_cpp),
                "Session_DeclareMultiplayerMenuGameCVars declares si_hordeStartWave")
        require(re.search(r'serverAllowServerMod\([^\n]*CVAR_ARCHIVE', async_net), "net_serverAllowServerMod is archived")
        # the strings the page names, in every language
        keys = set(re.findall(r"#str_(23380\d|23381\d|23382\d|23383\d|23384\d|23385\d|23386\d|23387\d)", read("tools/ui/retained_create_server.py")))
        keys |= {key[5:] for key in tooltips.TOOLTIPS.values() if key.startswith("#str_2339")}
        keys |= {"233993", "233994", "233995", "233996", "233997", "234124", "234125", "234126", "234127"}
        require(len(keys) > 100, f"the page names its new strings ({len(keys)})")
        for language in LANGUAGES:
            lang = read(f"content/baseoq4/pak0/strings/{language}_openq4.lang")
            absent = sorted(key for key in keys if not re.search(rf'^\t"#str_{key}"\t"[^"]+"$', lang, re.M))
            require(not absent, f"{language} lacks {absent[:8]}")
        # the generated page is current with the generator's rows
        document = read("content/baseoq4/pak0/guis/menu/createserver.rui")
        for verb in ("createMatchType", "createReadyShare", "createMotd", "createAdminPassword", "createRefPassword",
                     "createAutoJoin", "createOwnerAutoJoin",
                     "createRevert", "createResetDefaults", "create_reset", "resetModal", "options_scroll"):
            require(f'"{verb}"' in document, f"createserver.rui carries {verb} (regenerate with build_retained_screens.py)")
    except (AssertionError, AttributeError, ValueError) as error:
        print(f"mp_create_server_contract: FAIL: {error}")
        return 1
    print("mp_create_server_contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
