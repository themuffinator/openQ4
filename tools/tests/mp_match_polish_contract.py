#!/usr/bin/env python3
"""Contract checks for Quake Live-grade multiplayer match progression and polish."""

from __future__ import annotations

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "brazilian",
    "czech",
    "english",
    "french",
    "german",
    "hungarian",
    "italian",
    "polish",
    "russian",
    "spanish",
    "turkish",
    "ukrainian",
)
NEW_STRING_IDS = (
    "#str_41325",
    "#str_41326",
    "#str_41327",
    "#str_41328",
    "#str_41329",
    "#str_41341",
    "#str_41342",
    "#str_41343",
    "#str_41478",
    "#str_41479",
    "#str_41480",
    "#str_41481",
    "#str_41482",
    "#str_41483",
    "#str_41484",
    "#str_41485",
    "#str_41486",
    "#str_41487",
    "#str_41488",
    "#str_41489",
)
FORMAT_SPEC_RE = re.compile(r"%(?:[-+0 #]*\d*(?:\.\d+)?[hlL]*)([diuoxXfFeEgGaAcspn%])")
ENTRY_RE = re.compile(r'^\s*"(?P<id>#str_\d+)"\s+"(?P<value>.*)"\s*$')
CENTERPRINT_RE = re.compile(r"CenterPrint\s*\(([^;]+)\);", re.S)


def read(relative: str) -> str:
    path = ROOT / relative
    if not path.is_file():
        raise AssertionError(f"Required file not found: {path}")
    return path.read_text(encoding="utf-8", errors="strict")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start < 0:
        raise AssertionError(f"Missing function signature: {signature}")
    opening = source.find("{", start)
    if opening < 0:
        raise AssertionError(f"Missing body for: {signature}")
    depth = 0
    for idx in range(opening, len(source)):
        if source[idx] == "{":
            depth += 1
        elif source[idx] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1 : idx]
    raise AssertionError(f"Unterminated function body: {signature}")


def require(cond: bool, message: str) -> None:
    if not cond:
        raise AssertionError(message)


def check_centerprint_localization_formats() -> None:
    tables: dict[str, dict[str, str]] = {}
    for lang in LANGUAGES:
        values: dict[str, str] = {}
        for line in read(f"content/baseoq4/pak0/strings/{lang}_openq4.lang").splitlines():
            match = ENTRY_RE.match(line)
            if match:
                values[match.group("id")] = match.group("value")
        tables[lang] = values

    english = tables["english"]

    # Every CenterPrint string ID defined in *_openq4.lang receives pre-formatted
    # const char * arguments from MPFormatCenterPrintParm, so only %s is safe.
    used_ids: set[str] = set()
    for path in sorted((ROOT / "src/game").rglob("*.cpp")):
        text = path.read_text(encoding="utf-8", errors="ignore")
        for match in CENTERPRINT_RE.finditer(text):
            sid_match = re.search(r'"(#str_\d+)"', match.group(1))
            if sid_match:
                used_ids.add(sid_match.group(1))

    for sid in sorted(used_ids):
        for lang, values in tables.items():
            if sid not in values:
                continue
            specs = [s for s in FORMAT_SPEC_RE.findall(values[sid]) if s != "%"]
            bad = [s for s in specs if s != "s"]
            require(
                not bad,
                f"{lang}_openq4.lang {sid} uses non-%s specifier(s) {bad} in CenterPrint string: {values[sid]!r}",
            )

    for sid in NEW_STRING_IDS:
        require(sid in english and bool(english[sid].strip()), f"english_openq4.lang missing {sid}")
        eng_specs = [s for s in FORMAT_SPEC_RE.findall(english[sid]) if s != "%"]
        for lang, values in tables.items():
            require(sid in values and bool(values[sid].strip()), f"{lang}_openq4.lang missing {sid}")
            lang_specs = [s for s in FORMAT_SPEC_RE.findall(values[sid]) if s != "%"]
            require(
                lang_specs == eng_specs,
                f"{lang}_openq4.lang {sid} format specs {lang_specs} != English {eng_specs}",
            )


def check_match_state_and_center_text() -> None:
    mp = read("src/game/MultiplayerGame.cpp")
    state = read("src/game/mp/GameState.cpp")
    player = read("src/game/Player.cpp")

    banner = function_body(mp, "idStr idMultiplayerGame::BuildCountdownBanner(")
    require('"#str_41342"' in banner and "LocalizeGametype()" in banner, "countdown banner formats Duel vs. or localized gametype")

    changed = function_body(state, "void rvGameState::GameStateChanged(")
    require("BuildCountdownBanner().c_str(), true" in changed, "COUNTDOWN uses match title banner instead of Warmup")
    require("if ( nextStateTime > gameLocal.time )" in changed, "zero-length countdown does not queue Prepare to Fight")
    require("FlushMatchPhaseAnnouncerSounds( WARMUP );" in changed, "WARMUP flushes aborted countdown announcer cues")
    require("FlushMatchPhaseAnnouncerSounds( GAMEON );" in changed, "GAMEON flushes stale countdown cues before Fight!")
    require('"#str_41332"' in changed, "GAMEON flashes FIGHT! center text for standard modes")
    require("player->GUIMainNotice( common->GetLocalizedString( \"#str_104287\" ) );" in changed, "SUDDENDEATH uses validated player pointer")
    require(
        "overtimeCount != previousGameState->overtimeCount" in changed
        and "overtimeAccumulatedMsec != previousGameState->overtimeAccumulatedMsec" in changed,
        "remote clients reschedule time announcements on overtime extensions",
    )

    game_time = function_body(mp, "const char *idMultiplayerGame::GameTime(")
    require("s = ( ms + 999 ) / 1000;" in game_time, "countdown HUD clock uses ceiling seconds (no 6s flash on 5s countdown)")

    common_run = function_body(mp, "void idMultiplayerGame::CommonRun(")
    require("AS_ONE_CAPTURE_LEFT" in common_run, "CTF modes announce one capture left")
    require("!ScoringSuppressed()" in common_run, "rank notices do not clobber warmup/countdown banners")

    death = function_body(mp, "void idMultiplayerGame::PlayerDeath(")
    require("dead->GUIMainNotice( common->GetLocalizedString( \"#str_104420\" ) );" in death, "listen-server CTF drop uses GUIMainNotice")

    give_powerup = function_body(player, "bool idPlayer::GivePowerUp(")
    require("GUIMainNotice( common->GetLocalizedString( \"#str_104419\" ) );" in give_powerup, "CTF pickup routes through GUIMainNotice")
    require("allowFlagNotice" in give_powerup, "CTF/DeadZone pickup notices stay suppressed outside live play")

    update_hud = function_body(mp, "void idMultiplayerGame::UpdateHud(")
    require(
        "if ( !( localPlayer->spectating && localPlayer->wantSpectate ) ) {\n\t\t\t\tAllPlayersReady( &spectateText1 );" in update_hud,
        "spectator follow prompts are not clobbered by warmup ready text",
    )

    all_ready = function_body(mp, "bool idMultiplayerGame::AllPlayersReady(")
    require("const int missing = minClients - numClients;" in all_ready, "accurate player shortfall pluralization")
    require('"#str_41329"' in all_ready and '"#str_41343"' in all_ready, "Duel queue players see queue status instead of ready prompt")
    require('"#str_41324"' in all_ready and '"#str_41318"' in all_ready, "non-readying viewers see neutral waiting status")

    pause = function_body(mp, "void idMultiplayerGame::AnnounceCasualPauseTransitions(")
    require("announcedResumeSecond" in pause and "pause.resumeDeadline" in pause, "resume countdown tracks live remaining seconds from resumeDeadline")
    require("AS_GENERAL_THREE" in pause and "AS_GENERAL_TWO" in pause and "AS_GENERAL_ONE" in pause, "resume countdown voices 3-2-1")
    require('CenterPrint( -1, "#str_42771", true );' in pause, "pause banner persists while frozen")
    require('CenterPrint( -1, "#str_42772", CPARM_INT, resumeSeconds, true );' in pause, "resume countdown updates persistent notice")
    require('CenterPrint( -1, "#str_42773", false );' in pause, "Time in! clears persistence and fades cleanly")

    rebase = function_body(mp, "void idMultiplayerGame::RebaseCompetitivePauseFrame(")
    require("const bool matchClockCue =" in rebase and "AS_GENERAL_ONE_MINUTE" in rebase, "MP pause only shifts match-clock warnings so pause/timeout/3-2-1 audio plays immediately")


def check_overtime_deadzone_rounds_and_audio() -> None:
    mp = read("src/game/MultiplayerGame.cpp")
    state = read("src/game/mp/GameState.cpp")
    rounds = read("src/game/mp/RoundGameState.cpp")
    modes = read("src/game/mp/RoundModes.cpp")
    horde = read("src/game/mp/Horde.cpp")
    mapdb = read("src/game/mp/MapDatabaseHost.cpp")

    start_ot = function_body(state, "bool rvGameState::StartOvertime(")
    require('"#str_41327"' in start_ot, "overtime announces added seconds in chat")

    base_run = function_body(state, "void rvGameState::Run(")
    require("GetOvertimeRespawnDelay()" in base_run and '"#str_41328"' in base_run, "overtime announces escalating respawn delay")

    dz_run = function_body(state, "void riDZGameState::Run(")
    require("MercyLimitHit()" in dz_run and "AnnounceMercyRule(" in dz_run, "DeadZone supports mercy rule")
    require("if ( StartOvertime() )" in dz_run, "DeadZone supports overtime before sudden death")

    tourney_changed = function_body(state, "void rvTourneyGameState::GameStateChanged(")
    require("AS_TOURNEY_BYE" in tourney_changed, "Tourney announces bye rounds")
    require('localPlayer->GUIMainNotice( common->GetLocalizedString( "#str_41332" ) );' in tourney_changed, "Tourney arena start replaces vs banner with FIGHT!")
    require("thisArena.GetNextStateTime()" in tourney_changed, "Tourney warmup audio uses authoritative arena deadline")

    round_changed = function_body(rounds, "void rvRoundGameState::GameStateChanged(")
    require('"#str_41325"' in round_changed and '"#str_41326"' in round_changed, "Round countdown center text reflects Match Point and Final Round")
    require("RemoveAnnouncerSound( AS_MATCH_POINT );" in round_changed and "RemoveAnnouncerSound( AS_ROUND_FINAL );" in round_changed, "Round countdown flushes prior round cues")

    round_run = function_body(rounds, "void rvRoundGameState::Run(")
    require("AS_ROUND_TIMES_UP" in round_run and '"#str_41341"' in round_run, "Round timeout announces time's up")

    ca_end = function_body(modes, "void rvClanArenaGameState::RoundEnd(")
    require("CountTeamHealth( winningTeam )" in ca_end and '"#str_41338"' in ca_end, "Clan Arena reports remaining winning team health")

    horde_changed = function_body(horde, "void rvHordeGameState::GameStateChanged(")
    require("RemoveAnnouncerSound( AS_HORDE_WAVE_CLEARED );" in horde_changed, "Horde flushes prior wave cues on next wave countdown")

    schedule_time = function_body(mp, "void idMultiplayerGame::ScheduleTimeAnnouncements(")
    require("effectiveLength > 60000" in schedule_time, "time warnings follow effective match length including overtime")

    duel_announce = function_body(mp, "void idMultiplayerGame::UpdateDuelQueueAnnouncements(")
    require("AS_NEW_CHALLENGER" in duel_announce and "AS_UP_NEXT" in duel_announce, "Duel queue voices challenger and up-next cues")

    offer_pick = function_body(mapdb, "bool mpMapDatabaseHost::ServerOfferPick(")
    require("AS_VOTE_NEXT_MAP" in offer_pick, "End-of-match map pick announces AS_VOTE_NEXT_MAP")

    # Casual DM/Duel summary audio must not tell spectators "You lose" or tied players "You win".
    summary_start = mp.index("} else if ( currentMenu == 3 ) {")
    summary_end = mp.index("} else if ( currentMenu == 4 ) {", summary_start)
    summary_block = mp[summary_start:summary_end]
    require(
        "if ( ScoreIsTied() ) {\n\t\t\t\t\tScheduleAnnouncerSound( AS_MATCH_DRAWN, gameLocal.time );" in summary_block
        and "!( player->spectating && player->wantSpectate ) && IsRankedParticipant( player )" in summary_block,
        "DM/Duel end-of-match audio handles ties as draws and avoids telling spectators You Lose",
    )

    # New countdown lead-in cues ("begins in...", "Play resumes in", "Prepare your team"),
    # Horde wave-start assortment + wildcards/momentum/extra-life/rally, first frag, and 10-frag Rampage medal.
    changed = function_body(state, "void rvGameState::GameStateChanged(")
    require("AS_MATCH_BEGINS_IN" in changed and "AS_PREPARE_YOUR_TEAM" in changed, "match countdown uses Match begins in and Prepare your team")
    require("AS_OVERTIME_RESPAWN" in base_run, "overtime respawn delay escalation announces AS_OVERTIME_RESPAWN")
    require("AS_ROUND_BEGINS_IN" in round_changed and "AS_BEGINS_IN" in round_changed, "round countdown uses Round begins in / Begins in")
    require("AS_WAVE_BEGINS_IN" in horde_changed and "AS_HORDE_FIGHT" in horde_changed, "Horde uses Wave begins in and randomized AS_HORDE_FIGHT")
    require("AS_ROUND_FIGHT" not in horde_changed, "Horde RS_ACTIVE replaces generic Fight! with AS_HORDE_FIGHT")

    horde_announce = function_body(horde, "void rvHordeGameState::AnnounceWave(")
    for wildcard_cue in (
        "AS_HORDE_WILDCARD_CLONE_ARMY",
        "AS_HORDE_WILDCARD_GLASS_CANNON",
        "AS_HORDE_WILDCARD_LOW_GRAVITY",
        "AS_HORDE_WILDCARD_PINBALL_NIGHT",
        "AS_HORDE_WILDCARD_GAUNTLET_STORM",
        "AS_HORDE_WILDCARD_GET_OVER_HERE",
    ):
        require(wildcard_cue in horde_announce, f"Horde AnnounceWave voices {wildcard_cue}")

    horde_killed = function_body(horde, "void rvHordeGameState::MonsterKilled(")
    require("AS_HORDE_MOMENTUM" in horde_killed and "AS_HORDE_EXTRA_LIFE" in horde_killed, "Horde voices momentum tier-ups and boss extra life")
    horde_rally = function_body(horde, "void rvHordeGameState::Rally(")
    require("AS_HORDE_TEAMMATE_RALLIED" in horde_rally, "Horde voices squadmate rally notification")

    pause = function_body(mp, "void idMultiplayerGame::AnnounceCasualPauseTransitions(")
    require("AS_PLAY_RESUMES_IN" in pause, "pause resume countdown voices Play resumes in")
    death = function_body(mp, "void idMultiplayerGame::PlayerDeath(")
    require("AS_FIRST_FRAG" in death, "live PvP match voices First frag!")

    stat_hdr = read("src/game/mp/stats/StatManager.h")
    stat_evt = read("src/game/mp/stats/StatEvent.cpp")
    stat_mgr = read("src/game/mp/stats/StatManager.cpp")
    require("RAMPAGE_STREAK_STEP = 10" in stat_hdr, "Rampage medal triggers every 10 player frags without dying")
    kill_reg = function_body(stat_evt, "void rvStatKill::RegisterInGame(")
    death_reg = function_body(stat_evt, "void rvStatDeath::RegisterInGame(")
    require(
        "rvStatManager::IncrementKillStreak( playerClientNum )" in kill_reg
        and "RAMPAGE_STREAK_STEP" in kill_reg
        and "GiveInGameAward( IGA_RAMPAGE, playerClientNum )" in kill_reg,
        "rvStatKill awards IGA_RAMPAGE on 10 player frags without dying",
    )
    require("rvStatManager::ResetKillStreak( playerClientNum );" in death_reg, "rvStatDeath resets Rampage streak on death")
    recv_iga = function_body(stat_mgr, "void rvStatManager::ReceiveInGameAward(")
    require("award == IGA_RAMPAGE" in recv_iga, "ReceiveInGameAward broadcasts Rampage announcer cue in the arena")

    # MMREX-inspired non-combative countdowns and match qualifying gates.
    weapons_locked = function_body(state, "bool rvGameState::WeaponsLocked(")
    require("currentState == COUNTDOWN" in weapons_locked, "pre-match COUNTDOWN locks weapons")
    pickups_disabled = function_body(state, "bool rvGameState::PickupsDisabled(")
    require("currentState == COUNTDOWN" in pickups_disabled, "pre-match COUNTDOWN disables world pickups")
    player = read("src/game/Player.cpp")
    dmg = function_body(player, "void idPlayer::Damage(")
    require("CombatDisabled()" in dmg, "non-combative countdown blocks player damage")
    item = read("src/game/Item.cpp")
    pickup = function_body(item, "bool idItem::Pickup(")
    require("PickupsDisabled()" in pickup, "non-combative countdown blocks item pickups")
    qual = function_body(mp, "void idMultiplayerGame::UpdateMatchCountdownQualification(")
    require(
        "TeamsImbalancedForMatchStart( team )" in qual
        and 'CancelMatchCountdown( "#str_41481", true )' in qual
        and 'CancelMatchCountdown( "#str_41482", true )' in qual
        and 'CancelMatchCountdown( "#str_41483" )' in qual,
        "countdown qualification clears ready flags on team imbalance/roster shortfall and preserves them on unready",
    )

    # MMREX-style match state progression: initial settling delay only when warmup
    # is active (never relocating players after a delay when si_warmup 0), ready-up
    # gated on qualified rosters, empty-server reset, and quiet bot joins.
    arm_delay = function_body(state, "void rvGameState::ArmInitialDelay(")
    require(
        "INITIAL_WARMUP_DELAY_MSEC" in arm_delay
        and "nextState = WARMUP;" in arm_delay
        and '!gameLocal.serverInfo.GetBool( "si_warmup" )' in arm_delay,
        "ArmInitialDelay encodes the pre-warmup delay only when warmup (or Tourney) is active",
    )
    require(
        base_run.count("ArmInitialDelay();") >= 3
        and "if ( IsWarmupDelayed() ) {" in base_run
        and "WarmupRosterQualified()" in base_run
        and "ClearAllReadyFlags();" in base_run,
        "rvGameState::Run arms initial delay on start/restart/empty-warmup and clears ready flags in unqualified warmup",
    )
    clear_ready = function_body(mp, "void idMultiplayerGame::ClearAllReadyFlags(")
    require(
        "player->SetReady( false );" in clear_ready and "player->forcedReady = false;" in clear_ready,
        "ClearAllReadyFlags clears player ready and forcedReady flags",
    )
    map_restart = function_body(mp, "void idMultiplayerGame::MapRestart(")
    require(
        "gameState->ArmInitialDelay();" in map_restart and "ClearAllReadyFlags();" in map_restart,
        "MapRestart clears stale ready flags and arms the initial settling delay",
    )
    spawn_to_point = function_body(player, "void idPlayer::SpawnToPoint(")
    require(
        'gameLocal.serverInfo.GetBool( "si_warmupWeapons" )' in spawn_to_point
        and 'gameLocal.serverInfo.GetBool( "si_warmup" )' in spawn_to_point,
        "SpawnToPoint does not hand out warmup weapons when si_warmup is disabled",
    )
    userinfo_changed = function_body(player, "bool idPlayer::UserInfoChanged(")
    require(
        "IsHumanParticipant( this )" in userinfo_changed
        and "IsWarmupDelayed()" in userinfo_changed
        and "WarmupRosterQualified()" in userinfo_changed,
        "UserInfoChanged suppresses bot ready chat spam and blocks ready-up during delay or unqualified warmup",
    )
    horde_run = function_body(horde, "void rvHordeGameState::Run(")
    require("if ( !IsWarmupDelayed() ) {\n\t\t\tRunWarmup();" in horde_run,
            "Horde holds warmup monster spawning until the initial settling delay finishes")

    # Round 3 match-state progression refinements: zero-length countdown audio/banner
    # gating, ready-flag hygiene across GAMEON/abort/spectate/team-switch/shuffle/Duel,
    # clean score reset on fresh WARMUP, live casual warmup cvar reconciliation,
    # si_allowNoHumans preservation in CheckAbortGame, and casual Red Rover warmup rebalance.
    changed_cd = changed[changed.index("} else if( currentState == COUNTDOWN ) {"):changed.index("} else if( currentState == GAMEON ) {")]
    require(
        "if ( nextStateTime > gameLocal.time ) {\n\t\t\t\t\tplayer->GUIMainNotice( gameLocal.mpGame.BuildCountdownBanner().c_str(), true );" in changed_cd,
        "zero-length si_warmup 0 pass-through does not flicker the countdown banner",
    )
    require(
        changed_cd.index("AS_GENERAL_THREE") < changed_cd.index("} else if ( !gameLocal.IsRoundGameType() ) {"),
        "countdown 3-2-1 cues stay inside the timed countdown branch",
    )
    new_state = function_body(state, "bool rvGameState::NewState(")
    warmup_case = new_state[new_state.index("case WARMUP:"):new_state.index("case COUNTDOWN:")]
    gameon_case = new_state[new_state.index("case GAMEON:"):new_state.index("case GAMEREVIEW:")]
    require(
        "if ( currentState != COUNTDOWN )" in warmup_case
        and "SetPlayerScore( p, 0 );" in warmup_case
        and "ClearAllReadyFlags();" in warmup_case,
        "fresh WARMUP resets previous-match individual scores, leaders, and ready flags",
    )
    require(
        "gameLocal.mpGame.ClearAllReadyFlags();" in gameon_case,
        "GAMEON clears all player ready flags on match start",
    )
    spectate_state = function_body(state, "void rvGameState::Spectate(")
    require(
        "player->SetReady( false );" in spectate_state and "player->forcedReady = false;" in spectate_state,
        "rvGameState::Spectate clears ready flags when entering spectator mode",
    )
    require(
        "if ( wantSpectate && ( ready || forcedReady || readyUserInfo ) )" in userinfo_changed,
        "UserInfoChanged clears ready state when switching to spectate",
    )
    switch_team = function_body(mp, "void idMultiplayerGame::SwitchToTeam(")
    require(
        "gameState->GetMPGameState() == WARMUP ||\n\t\t\tgameState->GetMPGameState() == COUNTDOWN" in switch_team
        and 'SetCVarString( "ui_ready", "Not Ready" )' in switch_team,
        "SwitchToTeam clears ready state and host ui_ready during both WARMUP and COUNTDOWN",
    )
    shuffle_teams = function_body(mp, "void idMultiplayerGame::ShuffleTeams(")
    require("ClearAllReadyFlags();" in shuffle_teams, "ShuffleTeams clears stale ready flags during warmup/countdown")
    force_ready = function_body(mp, "void idMultiplayerGame::ForceReady(")
    require(
        "gameState->IsWarmupDelayed() || !WarmupRosterQualified()" in force_ready
        and "!CanPlay( p ) || !MPIsHumanMatchParticipant( p )" in force_ready
        and "SynchronizeAllMatchParticipants();" in force_ready,
        "casual ForceReady gates on qualified non-delayed warmup and targets active humans only",
    )
    check_abort = function_body(mp, "void idMultiplayerGame::CheckAbortGame( mpParticipantId")
    require(
        'gameLocal.serverInfo.GetBool( "si_allowNoHumans" )' in check_abort
        and "ClearAllReadyFlags();" in check_abort
        and '"#str_41482"' in check_abort,
        "CheckAbortGame respects si_allowNoHumans and cleans up cancelled countdowns",
    )
    sync_warmup = function_body(mp, "void idMultiplayerGame::SyncCasualWarmupSettings(")
    require(
        'CancelMatchCountdown( "#str_41486", true );' in sync_warmup
        and "ConfigureMatchSessionFromCompetitiveRules();" in sync_warmup
        and "publishSI" in sync_warmup,
        "SyncCasualWarmupSettings reconciles live warmup/countdown cvars and cancels timed countdowns cleanly",
    )
    # publishSI puts back every serverinfo key it does not name, so a recommit
    # names the keys the rules mirror rewrites. The readiness keys stay out:
    # their mirror writes the derived policy, not the operator's setting.
    recommit = sync_warmup.find("if ( InitializeCompetitiveRules() ) {")
    published = (
        sync_warmup[recommit:sync_warmup.find("ConfigureMatchSessionFromCompetitiveRules();", recommit)].partition(
            "publishKeys.Append("
        )[2]
        if recommit >= 0
        else ""
    )
    require(
        '" si_warmup si_countDown si_minPlayers si_teamSizeMin si_teamForcePresent si_matchRules" );' in published
        and "si_useReady" not in published
        and "si_warmupReadyPercentage" not in published,
        "SyncCasualWarmupSettings publishes the serverinfo keys the rules mirror rewrites",
    )
    require(
        "cancelledCountdown && request.opcode == MP_MATCH_OP_ABORT" in mp
        and '"#str_41485"' in mp,
        "explicit MP_MATCH_OP_ABORT during COUNTDOWN clears ready flags and announces cancellation",
    )
    match_cmds = read("src/game/mp/MatchCommands.cpp")
    match_op = function_body(match_cmds, "void idMultiplayerGame::MatchOperator_f(")
    require(
        "MP_MATCH_OP_ABORT" in match_op and "MP_MATCH_ARG_REASON" in match_op,
        "console abort command supplies the required MP_MATCH_ARG_REASON argument",
    )
    rr_new_state = function_body(modes, "bool rvRedRoverGameState::NewState(")
    require(
        "total > 1 && ( !team[ TEAM_MARINE ] || !team[ TEAM_STROGG ] )" in rr_new_state
        and "PrepareNextRound();" in rr_new_state,
        "casual Red Rover rebalances absorbed warmup rosters into two teams",
    )

    # Quake Live-aligned center printing: single broadcast CenterPrint channel for
    # countdown cancellations (never hijacking host-only fragNotice), safe listen-host
    # formatting via MPFormatLocalizedTemplate, Sentence-case warmup strings, no sticky
    # "Warmup" pinned into mainNotice, and steady 2-line warmup HUD yielding to active
    # centerprints without the 900 ms warm-breathe strobe.
    broadcast_cancel = function_body(mp, "void idMultiplayerGame::BroadcastCountdownCancelled(")
    require(
        "gameState->SendState( serverReliableSender.To( -1 ) );" in broadcast_cancel
        and "CenterPrint( -1, reasonToken, false );" in broadcast_cancel
        and broadcast_cancel.index("SendState") < broadcast_cancel.index("CenterPrint"),
        "BroadcastCountdownCancelled flushes WARMUP state before broadcasting transient CenterPrint",
    )
    cancel_cd = function_body(mp, "void idMultiplayerGame::CancelMatchCountdown(")
    require("BroadcastCountdownCancelled(" in cancel_cd and "GUIFragNotice" not in cancel_cd,
            "CancelMatchCountdown broadcasts via CenterPrint instead of host-only GUIFragNotice")
    reconcile = function_body(mp, "void idMultiplayerGame::ReconcileGameplayPhaseAfterMatchMutation(")
    require("BroadcastCountdownCancelled(" in reconcile and "GUIFragNotice" not in reconcile,
            "ReconcileGameplayPhaseAfterMatchMutation broadcasts via CenterPrint instead of GUIFragNotice")
    require("GUIFragNotice" not in check_abort and "BroadcastCountdownCancelled(" in check_abort,
            "CheckAbortGame broadcasts countdown cancellation via CenterPrint")
    center_print = function_body(
        mp,
        "void idMultiplayerGame::CenterPrint( int to, const char *strId, centerPrintParm_t type1, int parm1, centerPrintParm_t type2, int parm2, bool persist )",
    )
    require(
        "MPFormatLocalizedTemplate(" in center_print,
        "listen-host CenterPrint formats localized templates safely identically to ReceiveCenterPrint",
    )
    warmup_qual = function_body(mp, "bool idMultiplayerGame::WarmupRosterQualified(")
    all_ready = function_body(mp, "bool idMultiplayerGame::AllPlayersReady(")
    for fn_name, body in (("WarmupRosterQualified", warmup_qual), ("AllPlayersReady", all_ready)):
        require(
            '"#str_41487"' in body and '"#str_41488"' in body and '"#str_41489"' in body
            and '"#str_107674"' not in body and '"#str_107732"' not in body and '"#str_107675"' not in body,
            f"{fn_name} uses Sentence-case openQ4 warmup strings instead of ALL-CAPS stock strings",
        )
    changed_warmup = changed[changed.index("if( currentState == WARMUP ) {"):changed.index("} else if( currentState == COUNTDOWN ) {")]
    require(
        '"#str_107706"' not in changed_warmup and '"#str_107706"' not in changed,
        "GameStateChanged does not pin sticky Warmup into mainNotice",
    )
    update_hud = function_body(mp, "void idMultiplayerGame::UpdateHud(")
    require(
        '_mphud->SetStateString( "oq4_warmup_title", warmupTitle );' in update_hud,
        "UpdateHud publishes oq4_warmup_title for the two-line warmup HUD",
    )
    hud_mp = read("tools/ui/remastered_hud_mp.py")
    require(
        "warm-title" in hud_mp
        and "NOT(main_shown)" in hud_mp
        and "warm-breathe" not in hud_mp
        and 'doc.bind("center.top", "center", "top"' in hud_mp,
        "remastered_hud_mp.py renders steady 2-line warmup yielding to active centerprints and adapts center.top",
    )
    duel = read("src/game/mp/Duel.cpp")
    duel_promote = function_body(duel, "void rvDuelGameState::PromoteFromQueue(")
    duel_prefer = function_body(duel, "void rvDuelGameState::PreferHumanContenders(")
    require(
        "SetReady( false );" in duel_promote and "SetReady( false );" in duel_prefer,
        "Duel contender seat promotion and human preference clear stale ready flags",
    )
    dismiss = function_body(mp, "void idMultiplayerGame::DismissStatSummary(")
    require(
        "currentMenu == 3" in dismiss and "dismissMenuPending = true;" in dismiss,
        "DismissStatSummary closes an open post-match summary GUI cleanly",
    )
    require(
        changed.count("DismissStatSummary();") >= 3,
        "WARMUP, COUNTDOWN, and GAMEON dismiss any open post-match summary overlay",
    )


def check_horde_run_start_and_monster_recovery() -> None:
    horde = read("src/game/mp/Horde.cpp")

    # The boss arena analysis is map-load work: a run start reuses it unless
    # The Awakening was switched on or off since.
    new_state = function_body(horde, "bool rvHordeGameState::NewState(")
    availability = function_body(horde, "void rvHordeGameState::ComputeAvailability(")
    require(
        "if ( !availabilityReady || availabilityAwakening != HordeAwakeningEnabled() ) {" in new_state
        and "BuildBossPlacementCatalog" not in new_state
        and "availabilityAwakening = awakening;" in availability,
        "Horde run start reuses the map-load roster and boss arena catalog",
    )

    # idPlayer::Think refreshes aasLocation only in single player.
    require(
        "->GetAASLocation(" not in horde,
        "Horde never reads idPlayer::GetAASLocation, which multiplayer leaves at the spawn-time area",
    )

    # HORDE_STRANDED_* count retarget checks HORDE_TRACK_MSEC apart, whatever g_hordeRetargetTime is.
    update = function_body(horde, "void rvHordeGameState::UpdateMonsters(")
    require(
        "record.strandedTicks > 0 ? Min( HORDE_TRACK_MSEC, basePeriod ) : basePeriod" in update,
        "Horde re-checks a monster that looks stranded every HORDE_TRACK_MSEC",
    )

    # The 2 s recovery throttle runs before the per-fighter line-of-sight traces.
    recover = function_body(horde, "void rvHordeGameState::RecoverStalls(")
    throttle = recover.find("gameLocal.time - record.lastRecoveryAttemptTime < 2000")
    sight = recover.find("if ( anyFighterSees( monster ) && record.strandedTicks < HORDE_STRANDED_ANYWHERE )")
    require(0 <= throttle < sight, "Horde RecoverStalls throttles recovery before tracing fighter line of sight")

    # noClient leaves a teleporter to monsters, and anyTouch overrides noTouch (idTrigger_Multi::Spawn).
    links = function_body(horde, "void rvHordeGameState::BuildLinks(")
    require(
        '"noClient"' not in links
        and 'GetBool( "noTouch" ) && !ent->spawnArgs.GetBool( "anyTouch" )' in links,
        "Horde links monster-only teleporters and follows idTrigger_Multi's touch-key order",
    )


def main() -> None:
    check_centerprint_localization_formats()
    check_match_state_and_center_text()
    check_overtime_deadzone_rounds_and_audio()
    check_horde_run_start_and_monster_recovery()
    print("mp_match_polish_contract: PASS")


if __name__ == "__main__":
    main()
