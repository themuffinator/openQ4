#!/usr/bin/env python3
"""Contract checks for the multiplayer Quake III Arena score plums feature.

Verifies:
1. `hud_scorePlums` defaults to enabled ("1") with CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
   and is seeded for menus (Session.cpp), retained settings (UserInterfaceRetained.cpp),
   and Player Setup / in-match HUD menus (retained_player_setup.py).
2. Multiplayer-only gating on every entry point (Add, Draw, ServerSend) and the
   idPlayerView draw call site, plus warmup/countdown ScoringSuppressed() gating.
3. Wire symmetry for GAME_UNRELIABLE_MESSAGE_SCOREPLUM between ServerSend and ClientReceive.
"""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
MP_CVARS = ROOT / "src/game/gamesys/SysCvar.cpp"
MP_CVARS_HEADER = ROOT / "src/game/gamesys/SysCvar.h"
SCOREPLUMS = ROOT / "src/game/mp/ScorePlums.cpp"
PLAYERVIEW = ROOT / "src/game/PlayerView.cpp"
GAME_LOCAL = ROOT / "src/game/Game_local.h"
GAME_NETWORK = ROOT / "src/game/Game_network.cpp"
SESSION = ROOT / "src/framework/Session.cpp"
UI_RETAINED = ROOT / "src/ui/UserInterfaceRetained.cpp"
PLAYER_SETUP = ROOT / "tools/ui/retained_player_setup.py"
MP_PREFERENCES = ROOT / "tools/ui/retained_mp_preferences.py"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"required source file not found: {path}")
    return path.read_text(encoding="utf-8", errors="strict")


def require(text: str, token: str, context: str) -> None:
    if token not in text:
        raise AssertionError(f"missing {token!r} in {context}")


def body(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise AssertionError(f"missing {signature!r}")
    end = text.find("\n}", start)
    if end < 0:
        raise AssertionError(f"could not delimit {signature!r}")
    return text[start:end]


def validate_defaults(cvars: str, header: str) -> None:
    declaration = re.search(
        r'idCVar\s+hud_scorePlums\(\s*"hud_scorePlums",\s*"(?P<default>[^"]*)",\s*'
        r'(?P<flags>[^,]+),\s*"(?P<help>[^"]*)"\s*\)',
        cvars,
    )
    if declaration is None:
        raise AssertionError("could not parse the hud_scorePlums declaration")

    if declaration.group("default") != "1":
        raise AssertionError(
            f'hud_scorePlums must ship enabled by default ("1"); found {declaration.group("default")!r}'
        )

    flags = declaration.group("flags")
    for flag in ("CVAR_GAME", "CVAR_ARCHIVE", "CVAR_BOOL"):
        if flag not in flags:
            raise AssertionError(f"hud_scorePlums must carry {flag}")

    require(header, "extern idCVar\thud_scorePlums;", "SysCvar.h")


def validate_multiplayer_gates(scoreplums: str, playerview: str) -> None:
    for signature, context in (
        ("void rvScorePlums::Add(", "rvScorePlums::Add"),
        ("void rvScorePlums::Draw(", "rvScorePlums::Draw"),
        ("void rvScorePlums::ServerSend(", "rvScorePlums::ServerSend"),
    ):
        require(body(scoreplums, signature), "gameLocal.isMultiplayer", context)

    require(
        body(scoreplums, "void rvScorePlums::ServerSend("),
        "gameLocal.mpGame.ScoringSuppressed()",
        "rvScorePlums::ServerSend warmup suppression",
    )

    call = playerview.find("scorePlums.Draw( view )")
    if call < 0:
        raise AssertionError("missing the scorePlums.Draw call in idPlayerView")
    if "gameLocal.isMultiplayer" not in playerview[max(0, call - 400):call]:
        raise AssertionError(
            "the scorePlums.Draw call in idPlayerView must sit under a "
            "gameLocal.isMultiplayer guard"
        )


def validate_wire_symmetry(scoreplums: str, game_local: str, game_network: str) -> None:
    enum = game_local[game_local.index("GAME_UNRELIABLE_MESSAGE_EVENT,"):]
    enum = enum[:enum.index("};")]
    names = re.findall(r"GAME_UNRELIABLE_MESSAGE_\w+", enum)
    if names[-3:] != ["GAME_UNRELIABLE_MESSAGE_ITEMTIMERS", "GAME_UNRELIABLE_MESSAGE_SCOREPLUM",
                      "GAME_UNRELIABLE_MESSAGE_COUNT"]:
        raise AssertionError(f"GAME_UNRELIABLE_MESSAGE_SCOREPLUM must be appended after ITEMTIMERS: {names}")
    require(game_network, "case GAME_UNRELIABLE_MESSAGE_SCOREPLUM:", "Game_network.cpp")
    require(game_network, "mpGame.scorePlums.ClientReceive( msg );", "Game_network.cpp")

    send = body(scoreplums, "void rvScorePlums::ServerSend(")
    receive = body(scoreplums, "void rvScorePlums::ClientReceive(")

    written = re.findall(r"msg\.Write(Float|Short|Byte)\(", send)
    if not written or written[0] != "Byte":
        raise AssertionError("SCOREPLUM must begin with the message type byte")
    written = written[1:]

    read_fields = re.findall(r"msg\.Read(Float|Short|Byte)\(", receive)
    if written != read_fields:
        raise AssertionError(
            "SCOREPLUM write and read field orders disagree.\n"
            f"  written: {written}\n  read:    {read_fields}"
        )
    if written != ["Float", "Float", "Float", "Short"]:
        raise AssertionError(f"unexpected SCOREPLUM payload shape: {written}")


def validate_menu_wiring() -> None:
    require(read(SESSION), '"hud_scorePlums"', "Session.cpp menuGameCVars")
    require(read(UI_RETAINED), '{"hud_scorePlums",{1}}', "UserInterfaceRetained.cpp")
    require(read(PLAYER_SETUP), '("hud_scorePlums", "#str_233998", "toggle", None)', "retained_player_setup.py")
    require(read(MP_PREFERENCES), 'toggle("mpprefs_scoreplums", "#str_233998", "hud_scorePlums")', "retained_mp_preferences.py")


def main() -> None:
    validate_defaults(read(MP_CVARS), read(MP_CVARS_HEADER))
    validate_multiplayer_gates(read(SCOREPLUMS), read(PLAYERVIEW))
    validate_wire_symmetry(read(SCOREPLUMS), read(GAME_LOCAL), read(GAME_NETWORK))
    validate_menu_wiring()
    print("mp_score_plums_contract: ok")


if __name__ == "__main__":
    main()
