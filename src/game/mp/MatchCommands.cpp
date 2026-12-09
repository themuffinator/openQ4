//----------------------------------------------------------------
// MatchCommands.cpp
//
// openQ4 MP-12 (match commands): the match controls CPMA, Muff Mode and Q4MAX
// give players and operators, on every server. They are thin adapters:
//
// - forfeit, timeout (a Duel seat), lock/unlock and abort are typed match
//   operations (mp/match/MatchOperations.cpp), so the host, a logged-in admin,
//   a referee and the dedicated console all pass the same checks, and a
//   managed match keeps its own rules for them;
// - allready, resetmatch, serverNextMap, setmap, setteam, shuffle and forcevote run
//   on the server for the host and the console, and travel as admin requests
//   (Game_network.cpp, ServerModerationRequest) for a logged-in admin. A
//   managed match refuses them: its rules and teams change through Match
//   Control's proposals and roster.
//
// See docs/user/multiplayer.md (Match commands) and docs/dev/mp-match-commands.md.
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "GameTypes.h"
#include "MapDatabaseHost.h"
#include "Moderation.h"

idCVar g_teamLock( "g_teamLock", "0", CVAR_GAME | CVAR_ARCHIVE | CVAR_INTEGER,
	"who may lock a team on a casual server: 0 = the host, admins, referees and the console; 1 = also any player on a team, for their own team",
	0, 1, idCmdSystem::ArgCompletion_Integer<0, 1> );

// The team locks' chat lines: [ team ][ locked ]
static const char *const casualTeamLockStrings[ TEAM_MAX ][ 2 ] = {
	{ "#str_233702", "#str_233700" },
	{ "#str_233703", "#str_233701" }
};

/*
================
MPMatchCommandSide

A side named on the command line: marine/strogg (or red/blue), a/b for the
Duel seats, or 0/1. -1 when the word names none.
================
*/
static int MPMatchCommandSide( const char *word ) {
	if ( word == NULL || word[ 0 ] == '\0' ) {
		return -1;
	}
	if ( idStr::Icmp( word, "marine" ) == 0 || idStr::Icmp( word, "marines" ) == 0 || idStr::Icmp( word, "a" ) == 0 ||
		idStr::Icmp( word, "red" ) == 0 || idStr::Cmp( word, "0" ) == 0 ) {
		return 0;
	}
	if ( idStr::Icmp( word, "strogg" ) == 0 || idStr::Icmp( word, "b" ) == 0 ||
		idStr::Icmp( word, "blue" ) == 0 || idStr::Cmp( word, "1" ) == 0 ) {
		return 1;
	}
	return -1;
}

static void MPMatchCommandTarget( int side, mpMatchOperationRequest_t &request ) {
	request.hasTeamTarget = true;
	request.teamTarget = side == 0 ? MP_MATCH_TEAM_MARINE : MP_MATCH_TEAM_STROGG;
}

// A player by slot number or by name, as the moderation commands find one.
static int MPMatchCommandFindClient( const char *text ) {
	if ( text == NULL || text[ 0 ] == '\0' ) {
		return -1;
	}
	bool digits = true;
	for ( const char *at = text; *at != '\0'; at++ ) {
		if ( *at < '0' || *at > '9' ) {
			digits = false;
			break;
		}
	}
	if ( digits ) {
		const int clientNum = atoi( text );
		if ( clientNum < 0 || clientNum >= gameLocal.numClients || clientNum >= MAX_CLIENTS ||
			gameLocal.entities[ clientNum ] == NULL || !gameLocal.entities[ clientNum ]->IsType( idPlayer::GetClassType() ) ) {
			return -1;
		}
		return clientNum;
	}
	const idPlayer *player = gameLocal.GetClientByName( text );
	return player != NULL ? player->entityNumber : -1;
}

/*
================
idMultiplayerGame::MPConsoleCompetitionTarget

The Duel seat a console command acts on: the player's own seat on a client or
listen host (from the accepted match view), or the seat the dedicated console
names (a/b, 0/1).
================
*/
bool idMultiplayerGame::MPConsoleCompetitionTarget( const char *seatName, mpMatchOperationRequest_t &request ) {
	int side = -1;
	if ( gameLocal.isClient || gameLocal.isListenServer ) {
		idMultiplayerGame &mp = gameLocal.mpGame;
		if ( gameLocal.isServer ) {
			mp.RefreshLocalClientMatchView();
		}
		if ( mp.clientMatchViewValid ) {
			side = mp.clientMatchView.publicState.recipient.competitionSide;
		}
	} else {
		side = MPMatchCommandSide( seatName );
	}
	if ( side != 0 && side != 1 ) {
		return false;
	}
	MPMatchCommandTarget( side, request );
	return true;
}

/*
================
idMultiplayerGame::CompetitionSideSlot
================
*/
int idMultiplayerGame::CompetitionSideSlot( int side ) const {
	if ( !gameLocal.isServer || gameLocal.gameType != GAME_DUEL || side < 0 || side >= MP_SERIES_SIDE_COUNT ) {
		return -1;
	}
	int slots[ MP_SERIES_SIDE_COUNT ];
	uint64_t connections[ MP_SERIES_SIDE_COUNT ];
	if ( !CollectCompetitionSeriesContestants( slots, connections ) ) {
		return -1;
	}
	for ( int index = 0; index < MP_SERIES_SIDE_COUNT; ++index ) {
		uint32_t generation = 0;
		mpParticipantId participant;
		if ( slots[ index ] >= 0 && slots[ index ] < MAX_CLIENTS &&
			matchSession.GetSlotGeneration( slots[ index ], generation ) &&
			matchSession.ResolveSlotBinding( slots[ index ], generation, participant ) &&
			ResolveCompetitionSide( participant ) == side ) {
			return slots[ index ];
		}
	}
	return -1;
}

/*
================
idMultiplayerGame::CasualLeadingSideMask

The sides that are ahead on a casual server, which may not forfeit: the team
with the higher score, or the Duel seat with more frags. A tie leads nobody.
================
*/
unsigned int idMultiplayerGame::CasualLeadingSideMask( void ) const {
	if ( !gameLocal.isServer || IsManagedMatch() ) {
		return 0;
	}
	idMultiplayerGame *self = const_cast<idMultiplayerGame *>( this );
	int scores[ 2 ] = { 0, 0 };
	if ( gameLocal.IsTeamGame() ) {
		scores[ 0 ] = teamScore[ TEAM_MARINE ];
		scores[ 1 ] = teamScore[ TEAM_STROGG ];
	} else if ( gameLocal.gameType == GAME_DUEL ) {
		for ( int side = 0; side < 2; ++side ) {
			const int slot = CompetitionSideSlot( side );
			if ( slot < 0 ) {
				return 0;
			}
			scores[ side ] = self->GetScore( slot );
		}
	} else {
		return 0;
	}
	if ( scores[ 0 ] == scores[ 1 ] ) {
		return 0;
	}
	return scores[ 0 ] > scores[ 1 ] ? 1u : 2u;
}

/*
================
idMultiplayerGame::AnnounceCasualForfeit

A casual forfeit by command: "Match forfeited" for everyone and the winner in
the centre, the other team or the other Duel seat.
================
*/
void idMultiplayerGame::AnnounceCasualForfeit( int forfeitingSide ) {
	if ( !gameLocal.isServer || forfeitingSide < 0 || forfeitingSide > 1 ) {
		return;
	}
	gameLocal.ServerSendChatMessage( -1, "server", "#str_41315" );
	if ( gameLocal.IsTeamGame() ) {
		CenterPrint( -1, "#str_41316", CPARM_TEAM, 1 - forfeitingSide );
		gameLocal.ServerSendChatMessage( -1, "server",
			va( common->GetLocalizedString( "#str_41316" ), MPLocalizedTeamName( 1 - forfeitingSide ) ) );
		AnnounceTo( -1, AS_MATCH_FORFEIT );
	} else if ( gameLocal.gameType == GAME_DUEL ) {
		const int winningSlot = CompetitionSideSlot( 1 - forfeitingSide );
		if ( winningSlot >= 0 ) {
			CenterPrint( -1, "#str_41313", CPARM_CLIENT, winningSlot );
			gameLocal.ServerSendChatMessage( -1, "server",
				va( common->GetLocalizedString( "#str_41313" ), gameLocal.userInfo[ winningSlot ].GetString( "ui_name" ) ) );
		}
		AnnounceTo( -1, AS_MATCH_FORFEIT );
	}
}

/*
================
idMultiplayerGame::FillCasualMatchCommandContext

What a casual server adds to an operation's context: a player's own team lock
(g_teamLock 1), the logged-in admin's operator grant and the sides that are
ahead. A managed match adds nothing; its roles decide.
================
*/
void idMultiplayerGame::FillCasualMatchCommandContext( int clientNum, mpOperationAdapterContext_t &context ) const {
	if ( IsManagedMatch() ) {
		return;
	}
	context.casualLeadingSideMask = CasualLeadingSideMask();
	uint32_t generation = 0;
	mpParticipantId participant;
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ||
		!matchSession.GetSlotGeneration( clientNum, generation ) ||
		!matchSession.ResolveSlotBinding( clientNum, generation, participant ) ) {
		return;
	}
	const mpMatchParticipantState *state = matchSession.FindParticipant( participant );
	const bool human = state != NULL && state->human;
	context.casualTeamLock = human && gameLocal.IsTeamGame() && g_teamLock.GetInteger() >= 1;
	context.casualOperator = human && IsServerAdmin( clientNum );
}

/*
================
idMultiplayerGame::CasualMatchCommandOperations

The view's half of the above, so a console or the Match Control card learns
what the server will refuse before it asks.
================
*/
mpMatchViewAllowedOperationMask_t idMultiplayerGame::CasualMatchCommandOperations( mpParticipantId participant,
		const mpMatchParticipantState *state, mpMatchViewAllowedOperationMask_t allowed ) const {
	const mpGameState_t phase = matchSession.GetPhase();
	if ( state == NULL || phase < INACTIVE || phase >= STATE_COUNT ) {
		return allowed;
	}
	if ( IsManagedMatch() ) {
		// a managed roster lock stays a lobby decision
		if ( phase == COUNTDOWN || phase == GAMEON || phase == SUDDENDEATH ) {
			allowed &= ~MPMatchViewOperationBit( MP_MATCH_OP_TEAM_LOCK_SET );
		}
		return allowed;
	}
	const mpMatchOperationOpcode_t operatorOpcodes[] = {
		MP_MATCH_OP_TIMEOUT_REQUEST, MP_MATCH_OP_TECH_PAUSE_REQUEST, MP_MATCH_OP_RESUME_REQUEST,
		MP_MATCH_OP_ABORT, MP_MATCH_OP_FORFEIT, MP_MATCH_OP_TEAM_LOCK_SET
	};
	const bool admin = IsServerAdmin( state->slot );
	for ( int index = 0; index < static_cast<int>( sizeof( operatorOpcodes ) / sizeof( operatorOpcodes[ 0 ] ) ); ++index ) {
		const mpMatchOperationOpcode_t opcode = operatorOpcodes[ index ];
		const mpMatchOperationDescriptor_t *descriptor = MPMatchOperationDescriptor( opcode );
		if ( descriptor == NULL || ( descriptor->legalPhaseMask & ( 1u << phase ) ) == 0 ) {
			continue;
		}
		if ( opcode == MP_MATCH_OP_TEAM_LOCK_SET && !gameLocal.IsTeamGame() ) {
			continue;
		}
		if ( admin ) {
			allowed |= MPMatchViewOperationBit( opcode );
		} else if ( opcode == MP_MATCH_OP_TEAM_LOCK_SET && g_teamLock.GetInteger() >= 1 &&
			state->active && state->side >= 0 && state->side < TEAM_MAX ) {
			allowed |= MPMatchViewOperationBit( opcode );
		}
	}
	// a player's own forfeit is refused while their side is ahead; an operator
	// may forfeit the other side, which the view cannot tell apart
	if ( !admin ) {
		const int side = gameLocal.gameType == GAME_DUEL ? ResolveCompetitionSide( participant ) : state->side;
		if ( side >= 0 && side < 2 && ( CasualLeadingSideMask() & ( 1u << side ) ) != 0 ) {
			allowed &= ~MPMatchViewOperationBit( MP_MATCH_OP_FORFEIT );
		}
	}
	return allowed;
}

/*
================
idMultiplayerGame::CasualTeamLocked
================
*/
bool idMultiplayerGame::CasualTeamLocked( int team ) const {
	return team >= 0 && team < TEAM_MAX && casualTeamLocked[ team ] && !IsManagedMatch() &&
		gameLocal.IsTeamGame();
}

/*
================
idMultiplayerGame::CasualTeamLockHolds

Whether a lock keeps this player off that team: a human who is not on it
already. Bots fill by the host's rules, and an operator's setteam moves a
player past the lock (matchTeamApplicationSlot).
================
*/
bool idMultiplayerGame::CasualTeamLockHolds( const idPlayer *player, int team ) const {
	if ( !gameLocal.isServer || player == NULL || !CasualTeamLocked( team ) ) {
		return false;
	}
	const int slot = player->entityNumber;
	if ( slot == matchTeamApplicationSlot || botManager.IsBot( slot ) ) {
		return false;
	}
	// latchedTeam is the team the server last confirmed; a requested switch has
	// already written the new one to team when idPlayer::UserInfoChanged asks
	return player->spectating || player->wantSpectate || player->latchedTeam != team;
}

/*
================
idMultiplayerGame::SetCasualTeamLock
================
*/
bool idMultiplayerGame::SetCasualTeamLock( int team, bool locked ) {
	if ( !gameLocal.isServer || IsManagedMatch() || !gameLocal.IsTeamGame() ||
		team < 0 || team >= TEAM_MAX || casualTeamLocked[ team ] == locked ) {
		return false;
	}
	casualTeamLocked[ team ] = locked;
	gameLocal.ServerSendChatMessage( -1, "server", casualTeamLockStrings[ team ][ locked ? 1 : 0 ] );
	common->Printf( "%s team %s\n", teamNames[ team ], locked ? "locked" : "unlocked" );
	return true;
}

void idMultiplayerGame::ClearCasualTeamLocks( void ) {
	memset( casualTeamLocked, 0, sizeof( casualTeamLocked ) );
}

/*
================
idMultiplayerGame::UpdateCasualTeamLocks

A lock ends with the map, when it is lifted, and when its team has no human
left playing on it, so an emptied team is never closed to everyone.
================
*/
void idMultiplayerGame::UpdateCasualTeamLocks( void ) {
	if ( !gameLocal.isServer || ( !casualTeamLocked[ TEAM_MARINE ] && !casualTeamLocked[ TEAM_STROGG ] ) ) {
		return;
	}
	if ( IsManagedMatch() || !gameLocal.IsTeamGame() ) {
		ClearCasualTeamLocks();
		return;
	}
	bool humans[ TEAM_MAX ] = { false, false };
	for ( int i = 0; i < gameLocal.numClients && i < MAX_CLIENTS; i++ ) {
		const idEntity *entity = gameLocal.entities[ i ];
		if ( entity == NULL || !entity->IsType( idPlayer::GetClassType() ) || botManager.IsBot( i ) ) {
			continue;
		}
		const idPlayer *player = static_cast<const idPlayer *>( entity );
		if ( !player->spectating && !player->wantSpectate && player->team >= 0 && player->team < TEAM_MAX ) {
			humans[ player->team ] = true;
		}
	}
	for ( int team = 0; team < TEAM_MAX; team++ ) {
		if ( casualTeamLocked[ team ] && !humans[ team ] ) {
			SetCasualTeamLock( team, false );
		}
	}
}

/*
================
idMultiplayerGame::ServerForceVote

An operator passes or fails the vote running now, as Muff Mode's forcevote.
A passed vote takes the ordinary two-second delay before it runs.
================
*/
bool idMultiplayerGame::ServerForceVote( bool pass ) {
	if ( !gameLocal.isServer || vote == VOTE_NONE || voteExecTime != 0 ) {
		return false;
	}
	if ( pass ) {
		ClientUpdateVote( VOTE_PASSED, yesVotes, noVotes, currentVoteData );
		voteExecTime = gameLocal.time + 2000;
	} else {
		ClientUpdateVote( VOTE_FAILED, yesVotes, noVotes, currentVoteData );
		vote = VOTE_NONE;
	}
	return true;
}

/*
================
idMultiplayerGame::ServerSetPlayerTeam

An operator puts a player on a team or among the spectators. The change goes
through the player's userinfo as a Match Control team change does, past the
team locks and the automatic balance.
================
*/
bool idMultiplayerGame::ServerSetPlayerTeam( int clientNum, int team ) {
	if ( !gameLocal.isServer || IsManagedMatch() || clientNum < 0 || clientNum >= gameLocal.numClients ||
		clientNum >= MAX_CLIENTS || gameLocal.entities[ clientNum ] == NULL ||
		!gameLocal.entities[ clientNum ]->IsType( idPlayer::GetClassType() ) ) {
		return false;
	}
	if ( team != TEAM_MAX && ( !gameLocal.IsTeamGame() || team < 0 || team >= TEAM_MAX ) ) {
		return false;
	}
	const idPlayer *player = static_cast<const idPlayer *>( gameLocal.entities[ clientNum ] );
	if ( team == TEAM_MAX ? ( player->spectating || player->wantSpectate ) :
		( !player->spectating && !player->wantSpectate && player->team == team ) ) {
		return false;
	}
	idDict updated = gameLocal.userInfo[ clientNum ];
	if ( team == TEAM_MAX ) {
		updated.Set( "ui_spectate", "Spectate" );
	} else {
		updated.Set( "ui_spectate", "Play" );
		updated.Set( "ui_team", teamNames[ team ] );
	}
	const int previousApplication = matchTeamApplicationSlot;
	matchTeamApplicationSlot = clientNum;
	gameLocal.SetUserInfo( clientNum, updated, false );
	matchTeamApplicationSlot = previousApplication;
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, va( "updateUI %d\n", clientNum ) );
	return true;
}

/*
================
idMultiplayerGame::ServerSetMap

An operator changes to a map of the map database, as a passed map vote does.
================
*/
bool idMultiplayerGame::ServerSetMap( const char *map, idStr &detail ) {
	if ( !gameLocal.isServer || IsManagedMatch() || map == NULL || map[ 0 ] == '\0' ) {
		return false;
	}
	const mpMapDatabase &mapDatabase = mpMapHost.Database();
	const mpMapEntry *entry = mapDatabase.Entry( mapDatabase.Find( map ) );
	if ( entry == NULL ) {
		detail = va( "%s (not in the map database)", map );
		return false;
	}
	detail = map;
	cvarSystem->SetCVarString( "si_map", map );
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "serverMapRestart\n" );
	return true;
}

/*
================
idMultiplayerGame::RunOperatorMatchCommand

The server's half of allready, resetmatch, serverNextMap, setmap, setteam, shuffle
and forcevote, for the host, the console and a logged-in admin alike.
================
*/
bool idMultiplayerGame::RunOperatorMatchCommand( int verb, int targetSlot, int value, const char *text, idStr &detail ) {
	if ( !gameLocal.isServer ) {
		return false;
	}
	switch ( verb ) {
		case MP_MOD_ADMIN_ALLREADY:
			if ( gameState == NULL || gameState->GetMPGameState() != WARMUP ||
				gameState->IsWarmupDelayed() ||
				( !IsManagedMatch() && !WarmupRosterQualified() ) ) {
				detail = "(only during ready-up warmup)";
				return false;
			}
			ForceReady();
			return true;
		case MP_MOD_ADMIN_RESETMATCH:
			if ( IsManagedMatch() ) {
				return false;
			}
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "serverMapRestart\n" );
			return true;
		case MP_MOD_ADMIN_NEXTMAP:
			if ( IsManagedMatch() ) {
				return false;
			}
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "serverNextMap\n" );
			return true;
		case MP_MOD_ADMIN_SETMAP:
			return ServerSetMap( text, detail );
		case MP_MOD_ADMIN_SETTEAM: {
			const int team = value == 0 ? TEAM_MARINE : ( value == 1 ? TEAM_STROGG : ( value == 2 ? TEAM_MAX : -1 ) );
			if ( targetSlot >= 0 && targetSlot < MAX_CLIENTS ) {
				detail = va( "%s^0 %s", gameLocal.userInfo[ targetSlot ].GetString( "ui_name" ),
					team == TEAM_MAX ? "spectator" : ( team >= 0 ? teamNames[ team ] : "?" ) );
			}
			return team >= 0 && ServerSetPlayerTeam( targetSlot, team );
		}
		case MP_MOD_ADMIN_SHUFFLE:
			if ( IsManagedMatch() || !gameLocal.IsTeamGame() ) {
				return false;
			}
			ShuffleTeams();
			return true;
		case MP_MOD_ADMIN_FORCEVOTE:
			detail = value != 0 ? "yes" : "no";
			return !IsManagedMatch() && ServerForceVote( value != 0 );
		default:
			return false;
	}
}

/*
================
idMultiplayerGame::ServerAdminMatchCommand

A logged-in admin's match request. A managed match takes none: its roles,
proposals and roster decide there.
================
*/
bool idMultiplayerGame::ServerAdminMatchCommand( int adminClient, int verb, int targetSlot, int value, const char *text, idStr &detail ) {
	if ( !gameLocal.isServer || !IsServerAdmin( adminClient ) || !MPModAdminVerbIsMatch( verb ) ) {
		return false;
	}
	if ( IsManagedMatch() ) {
		detail = "(a managed match: use Match Control)";
		return false;
	}
	return RunOperatorMatchCommand( verb, targetSlot, value, text, detail );
}

/*
================
idMultiplayerGame::Forfeit_f

forfeit: a seated Duel player concedes a match they are not winning. The host,
an admin, a referee or the console names the side: forfeit <marine|strogg> in
a team game, forfeit <a|b> in Duel. A managed team's own forfeit is its side
ballot in Match Control.
================
*/
void idMultiplayerGame::Forfeit_f( const idCmdArgs &args ) {
	if ( !gameLocal.isMultiplayer ) {
		gameLocal.Printf( "forfeit: multiplayer only\n" );
		return;
	}
	mpMatchOperationRequest_t request;
	request.Clear();
	request.opcode = MP_MATCH_OP_FORFEIT;
	const int named = MPMatchCommandSide( args.Argv( 1 ) );
	bool sided = false;
	if ( named >= 0 && ( gameLocal.IsTeamGame() || gameLocal.gameType == GAME_DUEL ) ) {
		MPMatchCommandTarget( named, request );
		sided = true;
	} else if ( args.Argc() < 2 && gameLocal.gameType == GAME_DUEL ) {
		sided = MPConsoleCompetitionTarget( "", request );
	}
	if ( !sided ) {
		gameLocal.Printf( "usage: forfeit                     a seated Duel player concedes a match they are not winning\n"
			"       forfeit <marine|strogg|a|b>  the host, an admin, a referee or the console forfeits a side\n" );
		return;
	}
	if ( !SubmitConsoleMatchOperation( request, "forfeit" ) && named < 0 ) {
		gameLocal.Printf( "forfeit: only a seated Duel player who is not ahead may forfeit, during live play\n" );
	}
}

/*
================
idMultiplayerGame::TeamLock_f

lock / unlock [marine|strogg]: a player locks their own team where the server
allows it (g_teamLock 1); the host, an admin, a referee or the console names
the team. One team a request: a team action has a short cooldown per actor.
================
*/
void idMultiplayerGame::TeamLock_f( const idCmdArgs &args ) {
	const char *command = args.Argv( 0 );
	if ( !gameLocal.isMultiplayer || !gameLocal.IsTeamGame() ) {
		gameLocal.Printf( "%s: team games only\n", command );
		return;
	}
	const bool locked = idStr::Icmp( command, "lock" ) == 0;
	int side = MPMatchCommandSide( args.Argv( 1 ) );
	if ( side < 0 && args.Argc() < 2 && ( gameLocal.isClient || gameLocal.isListenServer ) ) {
		const idPlayer *player = gameLocal.GetLocalPlayer();
		if ( player != NULL && !player->spectating && player->team >= 0 && player->team < TEAM_MAX ) {
			side = player->team;
		}
	}
	if ( side < 0 ) {
		gameLocal.Printf( "usage: %s [marine|strogg]  alone, %ss your own team\n", command, command );
		return;
	}
	mpMatchOperationRequest_t request;
	request.Clear();
	request.opcode = MP_MATCH_OP_TEAM_LOCK_SET;
	MPMatchCommandTarget( side, request );
	request.argumentCount = 1;
	request.arguments[ 0 ].fieldId = MP_MATCH_ARG_ENABLED;
	request.arguments[ 0 ].value.SetBool( locked );
	SubmitConsoleMatchOperation( request, command );
}

/*
================
idMultiplayerGame::Players_f

Who is here: slot, team, playing or watching, ready, and the name. Runs on any
peer from the userinfo and snapshots it already has.
================
*/
void idMultiplayerGame::Players_f( const idCmdArgs &args ) {
	if ( !gameLocal.isMultiplayer ) {
		gameLocal.Printf( "players: multiplayer only\n" );
		return;
	}
	const bool teams = gameLocal.IsTeamGame();
	const bool useReady = gameLocal.serverInfo.GetBool( "si_useReady" );
	gameLocal.Printf( "slot  %-7s %-9s %-6s name\n", teams ? "team" : "", "state", useReady ? "ready" : "" );
	int count = 0;
	for ( int i = 0; i < gameLocal.numClients && i < MAX_CLIENTS; i++ ) {
		const idEntity *entity = gameLocal.entities[ i ];
		if ( entity == NULL || !entity->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *player = static_cast<const idPlayer *>( entity );
		const bool watching = player->spectating || player->wantSpectate;
		const bool ready = gameLocal.isServer
			? ( player->GetReady() || player->forcedReady )
			: ( idStr::Icmp( gameLocal.userInfo[ i ].GetString( "ui_ready" ), "Ready" ) == 0 );
		gameLocal.Printf( "%4d  %-7s %-9s %-6s %s^0\n", i,
			teams && !watching && player->team >= 0 && player->team < TEAM_MAX ? teamNames[ player->team ] : "",
			watching ? "watching" : "playing", useReady && !watching ? ( ready ? "yes" : "no" ) : "",
			gameLocal.userInfo[ i ].GetString( "ui_name" ) );
		count++;
	}
	gameLocal.Printf( "%d player(s)\n", count );
	if ( gameLocal.isServer && teams ) {
		const idMultiplayerGame &mp = gameLocal.mpGame;
		if ( mp.CasualTeamLocked( TEAM_MARINE ) || mp.CasualTeamLocked( TEAM_STROGG ) ) {
			gameLocal.Printf( "locked:%s%s\n", mp.CasualTeamLocked( TEAM_MARINE ) ? " Marine" : "",
				mp.CasualTeamLocked( TEAM_STROGG ) ? " Strogg" : "" );
		}
	}
}

/*
================
idMultiplayerGame::MatchOperator_f

abort, allready, resetmatch, setmap, setteam, shuffle and forcevote, and
serverNextMap typed on a client (idGameLocal::NextMap_f).
abort is a typed operation for every operator; the others run here on the
server (host or console) or go to the server as an admin's request.
================
*/
void idMultiplayerGame::MatchOperator_f( const idCmdArgs &args ) {
	const char *command = args.Argv( 0 );
	if ( !gameLocal.isMultiplayer ) {
		gameLocal.Printf( "%s: multiplayer only\n", command );
		return;
	}
	if ( idStr::Icmp( command, "abort" ) == 0 ) {
		mpMatchOperationRequest_t request;
		request.Clear();
		request.opcode = MP_MATCH_OP_ABORT;
		const char *reason = args.Argc() > 1 ? args.Args( 1 ) : "operator abort";
		request.argumentCount = 1;
		request.arguments[ 0 ].fieldId = MP_MATCH_ARG_REASON;
		if ( !request.arguments[ 0 ].value.SetString( reason ) ) {
			request.arguments[ 0 ].value.SetString( "operator abort" );
		}
		SubmitConsoleMatchOperation( request, command );
		return;
	}

	int verb = MP_MOD_ADMIN_NONE;
	int targetSlot = -1;
	int value = 0;
	idStr text;
	if ( idStr::Icmp( command, "allready" ) == 0 ) {
		verb = MP_MOD_ADMIN_ALLREADY;
	} else if ( idStr::Icmp( command, "resetmatch" ) == 0 ) {
		verb = MP_MOD_ADMIN_RESETMATCH;
	} else if ( idStr::Icmp( command, "serverNextMap" ) == 0 ) {
		verb = MP_MOD_ADMIN_NEXTMAP;
	} else if ( idStr::Icmp( command, "shuffle" ) == 0 ) {
		verb = MP_MOD_ADMIN_SHUFFLE;
	} else if ( idStr::Icmp( command, "setmap" ) == 0 ) {
		if ( args.Argc() != 2 ) {
			gameLocal.Printf( "usage: setmap <map>   a map of the map database ('mapdb list')\n" );
			return;
		}
		verb = MP_MOD_ADMIN_SETMAP;
		text = args.Argv( 1 );
	} else if ( idStr::Icmp( command, "setteam" ) == 0 ) {
		const char *teamWord = args.Argv( 2 );
		value = idStr::Icmp( teamWord, "spectator" ) == 0 || idStr::Icmp( teamWord, "spectate" ) == 0 ||
			idStr::Icmp( teamWord, "spec" ) == 0 || idStr::Icmp( teamWord, "s" ) == 0 ? 2 : MPMatchCommandSide( teamWord );
		targetSlot = MPMatchCommandFindClient( args.Argv( 1 ) );
		if ( args.Argc() != 3 || value < 0 ) {
			gameLocal.Printf( "usage: setteam <slot|name> <marine|strogg|spectator>\n" );
			return;
		}
		if ( targetSlot < 0 ) {
			gameLocal.Printf( "setteam: no connected player matches '%s'\n", args.Argv( 1 ) );
			return;
		}
		verb = MP_MOD_ADMIN_SETTEAM;
	} else if ( idStr::Icmp( command, "forcevote" ) == 0 ) {
		if ( idStr::Icmp( args.Argv( 1 ), "yes" ) == 0 ) {
			value = 1;
		} else if ( idStr::Icmp( args.Argv( 1 ), "no" ) != 0 ) {
			gameLocal.Printf( "usage: forcevote <yes|no>\n" );
			return;
		}
		verb = MP_MOD_ADMIN_FORCEVOTE;
	}
	if ( verb == MP_MOD_ADMIN_NONE ) {
		return;
	}

	if ( gameLocal.isClient ) {
		// the server does this for a logged-in admin (ServerModerationRequest)
		if ( !gameLocal.ClientModerationRequest( verb, targetSlot, value, text.c_str() ) ) {
			gameLocal.Printf( "%s: the request could not be sent\n", command );
			return;
		}
		gameLocal.Printf( "%s: asked the server; an admin's answer appears with the chat (set net_clientAdminPassword, then 'admin', to log in)\n", command );
		return;
	}
	idStr detail;
	const bool done = gameLocal.mpGame.RunOperatorMatchCommand( verb, targetSlot, value, text.c_str(), detail );
	gameLocal.Printf( "%s%s%s: %s\n", command, detail.Length() > 0 ? " " : "", detail.c_str(),
		done ? "done" : "nothing changed" );
}
