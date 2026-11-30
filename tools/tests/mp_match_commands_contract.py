#!/usr/bin/env python3
# Quake 4 SDK EULA applies to the game sources this test reads.
"""Pin the match commands of roadmap MP-12 (CPMA, Muff Mode and Q4MAX parity).

Players forfeit a Duel they are not winning, take Duel timeouts and lock their
own team where the server allows it; the host, a logged-in admin and the
console run the match: abort, allready, resetmatch, serverNextMap, setmap, setteam,
shuffle, forcevote, team locks, pauses and a side's forfeit. The typed pieces
go through the one match-operation pipeline; the others are bounded admin
requests. A managed match keeps its own roles, proposals and roster.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = ("english", "german", "french", "italian", "spanish", "brazilian", "czech",
             "hungarian", "polish", "russian", "turkish", "ukrainian")
STRING_IDS = tuple(f"#str_{value}" for value in range(233700, 233706))


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace:index + 1]
    raise AssertionError(f"unbalanced body for {signature}")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def check_operation_core() -> None:
    header = read("src/game/mp/match/MatchOperations.h")
    core = read("src/game/mp/match/MatchOperations.cpp")
    protocol = read("src/game/mp/match/MatchProtocol.cpp")
    for field in ("bool casualTeamLock;", "bool casualOperator;", "unsigned int casualLeadingSideMask;"):
        require(field in header, f"the adapter context carries {field}")
    for reset in ("casualTeamLock = false;", "casualOperator = false;", "casualLeadingSideMask = 0;"):
        require(reset in core, f"the context starts with {reset}")
    operator = function_body(core, "static bool IsCasualOperatorOpcode")
    for opcode in ("TIMEOUT_REQUEST", "TECH_PAUSE_REQUEST", "RESUME_REQUEST", "ABORT", "FORFEIT", "TEAM_LOCK_SET"):
        require(f"MP_MATCH_OP_{opcode}" in operator, f"a casual admin runs {opcode}")
    for opcode in ("RULES_", "PROPOSAL_", "ROSTER_", "SERIES_", "ROLE_ASSIGN", "FORCE_READY", "BROADCASTER_SET"):
        require(f"MP_MATCH_OP_{opcode}" not in operator, f"a casual admin never reaches {opcode}: managed matches own them")
    authorized = function_body(core, "static bool IsAuthorized")
    lock = authorized[authorized.index("context.casualTeamLock"):]
    lock = lock[: lock.index("return true;")]
    require("principal.actorState->active" in lock and "IsPlayableSide( principal.actorState->side )" in lock
            and "MP_MATCH_OP_TEAM_LOCK_SET" in lock and "MP_MATCH_OP_FORFEIT" not in lock,
            "a player's casual grant covers their own side's lock and nothing else")
    require("context.casualOperator && IsCasualOperatorOpcode( request.opcode )" in authorized, "the casual admin grant is bounded")
    own = function_body(core, "static bool IsOwnSideOrAuthority")
    require("context.casualOperator" in own, "the casual admin acts on either side")
    forfeit = core[core.index("case MP_MATCH_OP_FORFEIT:"):]
    forfeit = forfeit[: forfeit.index("case MP_MATCH_OP_ABORT:")]
    require("context.casualLeadingSideMask & ( 1u << principal.targetSide )" in forfeit
            and "MP_OPERATION_REASON_NOT_AUTHORIZED" in forfeit, "a side that is ahead cannot forfeit")
    require(re.search(r'MP_MATCH_OP_TEAM_LOCK_SET, "team_lock_set",[^\n]*\n\s*MP_MATCH_PROTOCOL_CAP_TEAM_LOCK, PHASE_INTERACTIVE,', protocol)
            is not None, "a team lock is legal in live phases at the protocol gate")


def check_game_adapter() -> None:
    game = read("src/game/MultiplayerGame.cpp")
    header = read("src/game/MultiplayerGame.h")
    commands = read("src/game/mp/MatchCommands.cpp")
    duel = read("src/game/mp/Duel.cpp")
    require("bool			casualTeamLocked[ TEAM_MAX ];" in header, "the casual locks live in the game")
    require("memset( casualTeamLocked, 0, sizeof( casualTeamLocked ) );" in function_body(game, "void idMultiplayerGame::Clear()"),
            "a map starts with no team locked")
    context = function_body(game, "void idMultiplayerGame::BuildMatchOperationContext")
    require("FillCasualMatchCommandContext( clientNum, context );" in context, "every operation context asks the casual policy")
    allowed = function_body(game, "mpMatchViewAllowedOperationMask_t idMultiplayerGame::AllowedMatchOperationsFor")
    require("return CasualMatchCommandOperations( participant, state, allowed );" in allowed, "the view follows the casual policy")
    fill = function_body(commands, "void idMultiplayerGame::FillCasualMatchCommandContext")
    require(fill.index("if ( IsManagedMatch() ) {") < fill.index("casualOperator"), "a managed match adds no casual grant")
    require("IsServerAdmin( clientNum )" in fill and "g_teamLock.GetInteger() >= 1" in fill, "the grants follow the admin login and g_teamLock")
    require(re.search(r'idCVar g_teamLock\( "g_teamLock", "0",', commands) is not None, "players may not lock teams by default")
    continuation = game[game.index("if ( kind == MP_OPERATION_CONTINUATION_TEAM_LOCK ) {"):]
    continuation = continuation[: continuation.index("matchTeams.SetSideLocked(")]
    require("if ( !IsManagedMatch() ) {" in continuation and "SetCasualTeamLock( execution.continuation.side," in continuation,
            "a casual lock is the game's own, a managed one stays the roster's")
    holds = function_body(commands, "bool idMultiplayerGame::CasualTeamLockHolds")
    require("botManager.IsBot( slot )" in holds and "matchTeamApplicationSlot" in holds, "bots and an operator's setteam pass a lock")
    update = function_body(commands, "void idMultiplayerGame::UpdateCasualTeamLocks")
    require("SetCasualTeamLock( team, false );" in update, "an emptied team unlocks")
    require("UpdateCasualTeamLocks();" in game, "the locks are checked each frame")
    admin = function_body(commands, "bool idMultiplayerGame::ServerAdminMatchCommand")
    require(admin.index("IsManagedMatch()") < admin.index("RunOperatorMatchCommand("), "a managed match refuses an admin's match request")
    vote = function_body(commands, "bool idMultiplayerGame::ServerForceVote")
    require("voteExecTime = gameLocal.time + 2000;" in vote and "vote = VOTE_NONE;" in vote, "forcevote passes with the usual delay or fails")
    # Duel: timeouts for each seat, the forfeit retires its player
    imported = function_body(game, "bool idMultiplayerGame::InitializeCompetitiveRules")
    require("gameLocal.gameType == GAME_DUEL;	// openQ4 MP-12: each Duel seat gets the budget" in imported, "casual Duel imports si_timeouts")
    timeout = function_body(game, "void idMultiplayerGame::Timeout_f")
    require("MPConsoleCompetitionTarget( args.Argv( 1 ), request )" in timeout, "timeout names a Duel seat")
    resolve = function_body(game, "bool idMultiplayerGame::ResolveManagedDuelForfeitParticipants")
    require("!IsManagedMatch()" not in resolve, "a casual Duel forfeit resolves its seats")
    record = function_body(game, "void idMultiplayerGame::RecordManagedDuelResult")
    require("( !IsManagedMatch() && reason != MP_MATCH_TRANSITION_FORFEIT )" in record, "a casual Duel records only its forfeiter")
    rotate = function_body(duel, "void rvDuelGameState::RotateLoser")
    require(rotate.index("forfeitingContender >= 0 && ( forfeitingContender == contenders[ 0 ]") <
            rotate.index("GetScore( first ) == gameLocal.mpGame.GetScore( second )"), "a casual forfeit retires its player before the score decides")
    mirror = function_body(game, "void idMultiplayerGame::ApplyMatchOperationLegacyMirror")
    require("request.opcode == MP_MATCH_OP_FORFEIT && !IsManagedMatch()" in mirror and "AnnounceCasualForfeit( forfeitingSide );" in mirror,
            "a casual forfeit by command is announced where the command is mirrored")
    effects = function_body(game, "bool idMultiplayerGame::ApplyCommittedMatchPhaseEffects")
    require("AnnounceCasualForfeit" not in effects, "a forfeit by a side emptying keeps its own single announcement")
    submit = function_body(game, "bool idMultiplayerGame::SubmitConsoleMatchOperation")
    require('"#str_233704"' in submit, "other commands' refusals do not name si_timeouts")


def check_admin_requests() -> None:
    moderation = read("src/game/mp/Moderation.h")
    network = read("src/game/Game_network.cpp")
    verbs = moderation[moderation.index("MP_MOD_ADMIN_NONE,"):moderation.index("MP_MOD_ADMIN_VERB_COUNT")]
    order = re.findall(r"(MP_MOD_ADMIN_[A-Z]+),", verbs)
    require(order == ["MP_MOD_ADMIN_NONE", "MP_MOD_ADMIN_KICK", "MP_MOD_ADMIN_MUTE", "MP_MOD_ADMIN_UNMUTE", "MP_MOD_ADMIN_BAN",
                      "MP_MOD_ADMIN_LOGOUT", "MP_MOD_ADMIN_ALLREADY", "MP_MOD_ADMIN_RESETMATCH", "MP_MOD_ADMIN_NEXTMAP",
                      "MP_MOD_ADMIN_SETMAP", "MP_MOD_ADMIN_SETTEAM", "MP_MOD_ADMIN_SHUFFLE", "MP_MOD_ADMIN_FORCEVOTE"],
            f"admin request values are appended, never renumbered: {order}")
    check = function_body(moderation, "inline mpModAdminResult_t MPModAdminCheck")
    require("MPModAdminVerbIsMatch( verb ) && !MPModAdminVerbHasTarget( verb )" in check, "a match request without a player passes to the game")
    server = function_body(network, "void idGameLocal::ServerModerationRequest")
    require(server.index("if ( !mpGame.IsServerAdmin( clientNum ) ) {") < server.index("mpGame.ServerAdminMatchCommand("),
            "only a logged-in admin's match request runs")
    require('ModerationLogClient( "match", "admin",' in server, "an admin's match request is in the admin log")


def check_commands_and_strings() -> None:
    cmds = read("src/game/gamesys/SysCmds.cpp")
    for name, handler in (("forfeit", "Forfeit_f"), ("lock", "TeamLock_f"), ("unlock", "TeamLock_f"), ("players", "Players_f"),
                          ("abort", "MatchOperator_f"), ("resetmatch", "MatchOperator_f"),
                          ("setmap", "MatchOperator_f"), ("setteam", "MatchOperator_f"), ("shuffle", "MatchOperator_f"),
                          ("forcevote", "MatchOperator_f"), ("allready", "MatchOperator_f")):
        require(re.search(rf'AddCommand\( "{name}",\s*idMultiplayerGame::{handler},', cmds) is not None, f"{name} is registered")
    require('MP_MATCHCMD lock_marine=%d lock_strogg=%d' in cmds, "the state report shows the locks")
    # Command lookup ignores case: a game command must never take an engine
    # command's name (the game's nextmap once replaced the engine's nextMap,
    # which a server runs for its own map changes).
    engine = set()
    for path in (ROOT / "src/framework").rglob("*.cpp"):
        engine |= {name.lower() for name in re.findall(r'AddCommand\(\s*"(\w+)"', path.read_text(encoding="utf-8", errors="replace"))}
    game = {name.lower() for name in re.findall(r'AddCommand\(\s*"(\w+)"', cmds)}
    added = {"forfeit", "lock", "unlock", "players", "abort", "resetmatch", "setmap", "setteam", "shuffle", "forcevote", "allready"}
    require("nextmap" in engine and not (added & engine), f"match commands shadow engine commands: {sorted(added & engine)}")
    require(not re.search(r'AddCommand\(\s*"nextmap"', cmds), "the game registers no nextmap: it would shadow the engine's nextMap")
    forward = read("src/game/Game_local.cpp")
    forward = forward[forward.index("void idGameLocal::NextMap_f( const idCmdArgs &args ) {"):][:900]
    require("idMultiplayerGame::MatchOperator_f( args );" in forward, "serverNextMap on a client is an admin's request")
    for language in LANGUAGES:
        table = read(f"content/baseoq4/pak0/strings/{language}_openq4.lang")
        for string in STRING_IDS:
            require(re.search(rf'^\t"{string}"\t"[^"]+"$', table, re.MULTILINE) is not None, f"{language} carries {string}")
        require(re.search(r'^\t"#str_42774"\t"[^"]+"$', table, re.MULTILINE) is not None, f"{language} keeps #str_42774")


def main() -> int:
    try:
        check_operation_core()
        check_game_adapter()
        check_admin_requests()
        check_commands_and_strings()
    except (AssertionError, ValueError) as error:
        print(f"mp_match_commands_contract: FAIL: {error}")
        return 1
    print("mp_match_commands_contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
