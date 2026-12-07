//----------------------------------------------------------------
// StatWindow.cpp
//
// Copyright 2002-2005 Raven Software
//----------------------------------------------------------------

#include "../../../idlib/precompiled.h"
#pragma hdrstop

#include "../../Game_local.h"

#include "StatWindow.h"
#include "StatManager.h"

// openQ4: how long a stat request is considered outstanding before we're willing to re-send it.
// lastUpdateTime only moves when the reply arrives, so without this a high framerate client
// re-sends the request once per frame for a full round trip.
const int STAT_REQUEST_RESEND_DELAY = 1000;

/*
================
rvStatWindow::rvStatWindow()
================
*/
rvStatWindow::rvStatWindow() {
	statHud = NULL;

	for( int i = 0; i < MAX_CLIENTS; i++ ) {
		lastStatRequestTime[ i ] = -STAT_REQUEST_RESEND_DELAY;
	}
}

/*
================
rvStatWindow::SetupStatWindow()

Sets up a selectable window of current stats
================
*/
void rvStatWindow::SetupStatWindow( idUserInterface* hud, bool useSpectator ) {
	idPlayer* player = gameLocal.GetLocalPlayer();
	assert( player );
	if ( !player ) {
		return;
	}

// mekberg: added
	idList<int> marineScores;
	idList<int> stroggScores;
	
	int selectionIndex = -1;
	int selectionTeam = -1;

	statHud = hud;
	if ( statHud == NULL ) {
		return;
	}

	if( gameLocal.IsTeamGame() ) {
		if( gameLocal.IsFlagGameType() ) {
			statHud->SetStateInt( "ctf_awards", 1 );
		} else {
			statHud->SetStateInt( "ctf_awards", 0 );
		}

		stroggPlayers.Clear();
		marinePlayers.Clear();

		for( int i = 0; i < gameLocal.mpGame.GetNumRankedPlayers(); i++ ) {
			idPlayer* rankedPlayer = gameLocal.mpGame.GetRankedPlayer( i );
			if ( rankedPlayer == NULL ) {
				continue;
			}
			idEntityPtr<idPlayer> rankedPtr;
			rankedPtr = rankedPlayer;
			if( rankedPlayer->team == TEAM_MARINE ) {
				marinePlayers.Append( rankedPtr );
				marineScores.Append( gameLocal.mpGame.GetRankedPlayerScore( i ) );
			} else if ( rankedPlayer->team == TEAM_STROGG ) {
				stroggPlayers.Append( rankedPtr );
				stroggScores.Append( gameLocal.mpGame.GetRankedPlayerScore( i ) );
			}
		}

		for( int i = 0; i < MAX_CLIENTS; i++ ) {
			idPlayer *marinePlayer = ( i < marinePlayers.Num() ) ? marinePlayers[ i ].GetEntity() : NULL;
			if( marinePlayer != NULL ) {
				statHud->SetStateString( va( "team_1_names_item_%d", i ), 
										 va( "%s\t%s\t%s\t%d\t",	( player->IsFriend( marinePlayer ) ? I_FRIEND_ENABLED : I_FRIEND_DISABLED ),
																	( player->IsPlayerMuted( marinePlayer ) ? I_VOICE_DISABLED : I_VOICE_ENABLED ),
																	marinePlayer->GetUserInfo()->GetString( "ui_name"), 
																	marineScores[ i ] ) );

				if( useSpectator ) { 
					if( marinePlayer->entityNumber == player->spectator ) {
						selectionTeam = TEAM_MARINE;
						selectionIndex = i;
					}
				} else {
					if( marinePlayer == player ) {
						selectionTeam = TEAM_MARINE;
						selectionIndex = i;
					}
				}
			} else {
				statHud->SetStateString( va( "team_1_names_item_%d", i ), "" );
			}
		}

		for( int i = 0; i < MAX_CLIENTS; i++ ) {
			idPlayer *stroggPlayer = ( i < stroggPlayers.Num() ) ? stroggPlayers[ i ].GetEntity() : NULL;
			if( stroggPlayer != NULL ) {
				statHud->SetStateString( va( "team_2_names_item_%d", i ), 
					    				 va( "%s\t%s\t%s\t%d\t",	( player->IsFriend( stroggPlayer ) ? I_FRIEND_ENABLED : I_FRIEND_DISABLED ),
																	( player->IsPlayerMuted( stroggPlayer ) ? I_VOICE_DISABLED : I_VOICE_ENABLED ),
																	stroggPlayer->GetUserInfo()->GetString( "ui_name"), 
																	stroggScores[ i ] ) );
				if( useSpectator ) { 
					if( stroggPlayer->entityNumber == player->spectator ) {
						selectionTeam = TEAM_STROGG;
						selectionIndex = i;
					}
				} else {
					if( stroggPlayer == player ) {
						selectionTeam = TEAM_STROGG;
						selectionIndex = i;
					}
				}
			} else {
				statHud->SetStateString( va( "team_2_names_item_%d", i ), "" );
			}
		}

		statHud->SetStateInt ( "num_strogg_players", stroggPlayers.Num() );
		statHud->SetStateInt ( "num_marine_players", marinePlayers.Num() );
	} else {
		statHud->SetStateInt( "ctf_awards", 0 );

		players.Clear();

		for( int i = 0; i < gameLocal.mpGame.GetNumRankedPlayers(); i++ ) {
			idPlayer *rankedPlayer = gameLocal.mpGame.GetRankedPlayer( i );
			if ( rankedPlayer != NULL ) {
				idEntityPtr<idPlayer> rankedPtr;
				rankedPtr = rankedPlayer;
				players.Append( rankedPtr );
			}
		}

		for( int i = 0; i < MAX_CLIENTS; i++ ) {
			idPlayer *dmPlayer = ( i < players.Num() ) ? players[ i ].GetEntity() : NULL;
			if( dmPlayer != NULL ) {
				statHud->SetStateString( va( "dm_names_item_%d", i ), 
					    				 va( "%s\t%s\t%s\t%d\t",	( player->IsFriend( dmPlayer ) ? I_FRIEND_ENABLED : I_FRIEND_DISABLED ),
																	( player->IsPlayerMuted( dmPlayer ) ? I_VOICE_DISABLED : I_VOICE_ENABLED ),
																	dmPlayer->GetUserInfo()->GetString( "ui_name"), 
								
																	gameLocal.mpGame.GetScore( dmPlayer ) ) );
				if( useSpectator ) { 
					if( dmPlayer->entityNumber == player->spectator ) {
						selectionTeam = 0;
						selectionIndex = i;
					}
				} else {
					if( dmPlayer == player ) {
						selectionTeam = 0;
						selectionIndex = i;
					}
				}
			} else {
				statHud->SetStateString( va( "dm_names_item_%d", i ), "" );
			}
		}
		statHud->SetStateInt ( "num_players", players.Num() );
	}

	// spectators
	spectators.Clear();

	for( int i = 0; i < gameLocal.mpGame.GetNumUnrankedPlayers(); i++ ) {
		idPlayer *unrankedPlayer = gameLocal.mpGame.GetUnrankedPlayer( i );
		if ( unrankedPlayer != NULL ) {
			idEntityPtr<idPlayer> specPtr;
			specPtr = unrankedPlayer;
			spectators.Append( specPtr );
		}
	}

	for( int i = 0; i < MAX_CLIENTS; i++ ) {
		idPlayer *specPlayer = ( i < spectators.Num() ) ? spectators[ i ].GetEntity() : NULL;
		if( specPlayer != NULL ) {
			statHud->SetStateString( va( "spec_names_item_%d", i ), 
									 va( "%s\t%s\t%s\t",	( player->IsFriend( specPlayer ) ? I_FRIEND_ENABLED : I_FRIEND_DISABLED ),
															( player->IsPlayerMuted( specPlayer ) ? I_VOICE_DISABLED : I_VOICE_ENABLED ),
															specPlayer->GetUserInfo()->GetString( "ui_name") ) );
			
			if( useSpectator ) { 
				if( specPlayer->entityNumber == player->spectator ) {
					selectionTeam = TEAM_MAX;
					selectionIndex = i;
				}
			} else {
				if( specPlayer == player ) {
					selectionTeam = TEAM_MAX;
					selectionIndex = i;
				}
			}
		} else {
			statHud->SetStateString( va( "spec_names_item_%d", i ), "" );
			
		}
	}

	statHud->SetStateInt( "gametype", gameLocal.gameType );
	idPlayer *localPlayer = gameLocal.GetLocalPlayer();
	statHud->SetStateInt( "playerteam", localPlayer ? localPlayer->team : TEAM_NONE );

	statHud->StateChanged ( gameLocal.time );

	// we shouldn't ever draw a hud unless we're in-game
	if ( selectionIndex >= 0 && selectionTeam >= 0 ) {
		// openQ4: SelectPlayer() finishes with its own StateChanged/Redraw pair, so redrawing
		// here as well drew the whole window twice on every call
		statManager->SelectStatWindow( selectionIndex, selectionTeam );
	} else {
		statHud->Redraw( gameLocal.time );
	}
}

/*
================
rvStatWindow::ClearWindow()

Clears the stat part of the stat window, but not the player lists boxes
================
*/
void rvStatWindow::ClearWindow( void ) {
	if ( statHud == NULL ) {
		return;
	}
	for( int i = 0; i < MAX_WEAPONS; i++ ) {
		statHud->SetStateString( va( "stat_%d_pct", i ), "" );
	}

	for( int i = IGA_INVALID + 1; i < IGA_NUM_AWARDS; i++ ) {
		if ( inGameAwardInfo[ i ].name != NULL ) {
			statHud->SetStateString( inGameAwardInfo[ i ].name, "" );
		}
	}

	// end-game awards
	for( int i = 0; i < EGA_NUM_AWARDS; i++ ) {
		statHud->SetStateInt( va( "eg_award%d", i ), 0 );
		statHud->SetStateString( va( "eg_award%d_text", i ), "" );
	}

	// kills
	statHud->SetStateString( "stat_frags", "" );

	// deaths
	statHud->SetStateString( "stat_deaths", "" );

	// score
	statHud->SetStateString( "stat_score", "" );

	statHud->StateChanged ( gameLocal.time );
	statHud->Redraw( gameLocal.time );
}


/*
================
rvStatWindow::SelectPlayer()

Selects the specified player
================
*/
void rvStatWindow::SelectPlayer( int clientNum ) {
	if( statHud == NULL ) {
		return;
	}

	if( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		ClearWindow();
		return;
	}

	assert( gameLocal.GetLocalPlayer() );

	rvPlayerStat* clientStat = statManager->GetPlayerStat( clientNum );

	if( gameLocal.isClient && ( clientStat == NULL || ( gameLocal.time - clientStat->lastUpdateTime ) > 5000 ) ) {
		RequestStats( clientNum );

		// openQ4: nothing new to paint yet, and deliberately no repaint here - SetupStatWindow()
		// has already pushed its list changes with StateChanged, and idPlayer::DrawHUD redraws
		// the mp hud every frame regardless
		return;
	}

	// openQ4: GetPlayerStat() returns NULL for slots outside playerStats[]
	if( clientStat == NULL ) {
		ClearWindow();
		return;
	}

	// weapon accuracy
	for( int i = 0; i < MAX_WEAPONS; i++ ) {
		int weaponAccuracy = 0;
		if( clientStat->weaponShots[ i ] != 0 ) {
			weaponAccuracy = (int)(((float)clientStat->weaponHits[ i ] / (float)clientStat->weaponShots[ i ]) * 100.0f);
		}
		statHud->SetStateString( va( "stat_%d_pct", i ), va( "%d%%", weaponAccuracy ) );
	}

	int igAwardCount[ IGA_NUM_AWARDS ];
	memset( igAwardCount, 0, sizeof( int ) * IGA_NUM_AWARDS );
	for( int i = 0; i < IGA_NUM_AWARDS; i++ ) {
		igAwardCount[i] = clientStat->inGameAwards[i];
	}

	for( int i = IGA_INVALID + 1; i < IGA_NUM_AWARDS; i++ ) {
		if ( inGameAwardInfo[ i ].name != NULL ) {
			statHud->SetStateString( inGameAwardInfo[ i ].name, va( "%d", igAwardCount[ i ] ) );
		}
	}

	// end-game awards
	for( int i = 0; i < EGA_NUM_AWARDS; i++ ) {
		if( i < clientStat->endGameAwards.Num() ) {
			const int award = clientStat->endGameAwards[ i ];
			if ( award > EGA_INVALID && award < EGA_NUM_AWARDS && endGameAwardInfo[ award ].name != NULL ) {
				statHud->SetStateInt( va( "eg_award%d", i ), 1 );
// RAVEN BEGIN
// rhummer: Localized the award strings..
				statHud->SetStateString( va( "eg_award%d_text", i ), common->GetLocalizedString( endGameAwardInfo[ award ].name ) );
// RAVEN END
			} else {
				statHud->SetStateInt( va( "eg_award%d", i ), 0 );
			}
		} else {
			statHud->SetStateInt( va( "eg_award%d", i), 0 );
		}
	}

	// kills
	statHud->SetStateString( "stat_frags", va( "%d", clientStat->kills ) );

	// deaths
	statHud->SetStateString( "stat_deaths", va( "%d", clientStat->deaths ) );

	// score
	int score = gameLocal.IsTeamGame() ? (gameLocal.mpGame.GetTeamScore( clientNum ) + gameLocal.mpGame.GetScore( clientNum )): gameLocal.mpGame.GetScore( clientNum );
	statHud->SetStateString( "stat_score", va( "%d", score ) );

	idPlayer *localPlayer = gameLocal.GetLocalPlayer();
	if( localPlayer && localPlayer->IsFriend( clientNum ) ) {
		// remove friend label
		statHud->SetStateString( "friend_button", common->GetLocalizedString( "#str_200249" ) );
	} else {
		// add friend label
		statHud->SetStateString( "friend_button", common->GetLocalizedString( "#str_200248" ) );
	}

	if( localPlayer && localPlayer->IsPlayerMuted( clientNum ) ) {
		// unmute label
		statHud->SetStateString( "mute_button", common->GetLocalizedString( "#str_200251" ) );
	} else {
		// mute label
		statHud->SetStateString( "mute_button", common->GetLocalizedString( "#str_200250" ) );
	}

	statHud->StateChanged ( gameLocal.time );
	statHud->Redraw( gameLocal.time );
}

/*
================
rvStatWindow::RequestStats()

Asks the server for a client's stats
================
*/
void rvStatWindow::RequestStats( int clientNum ) {
	if( !gameLocal.isClient || clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return;
	}

	// openQ4: only one request per client may be in flight - the reply is what advances
	// lastUpdateTime, so re-asking every frame just makes the server answer the same
	// question dozens of times.  A negative delta means the level time restarted.
	int requestDelta = gameLocal.time - lastStatRequestTime[ clientNum ];

	if( requestDelta < 0 || requestDelta >= STAT_REQUEST_RESEND_DELAY ) {
		// get new stats
		idBitMsg	outMsg;
		byte		msgBuf[ 128 ];

		lastStatRequestTime[ clientNum ] = gameLocal.time;

		outMsg.Init( msgBuf, sizeof( msgBuf ) );
		outMsg.WriteByte( GAME_RELIABLE_MESSAGE_STAT );
		outMsg.WriteByte( clientNum );
		networkSystem->ClientSendReliableMessage( outMsg );
	}
}

/*
================
rvStatWindow::ClientNumFromSelection()

Parses a selection index and team into a clientNum
================
*/
int rvStatWindow::ResolveSelection( int selectionIndex, int selectionTeam ) const {
	const idList< idEntityPtr<idPlayer> > *list = NULL;

	if( gameLocal.IsTeamGame() ) {
		if( selectionTeam == TEAM_MARINE ) {
			list = &marinePlayers;
		} else if( selectionTeam == TEAM_STROGG ) {
			list = &stroggPlayers;
		} else {
			list = &spectators;
		}
	} else {
		list = ( selectionTeam == TEAM_MAX ) ? &spectators : &players;
	}

	if( selectionIndex < 0 || selectionIndex >= list->Num() ) {
		return -1;
	}

	const idPlayer *player = (*list)[ selectionIndex ].GetEntity();
	return player ? player->entityNumber : -1;
}

/*
================
rvStatWindow::ClientNumFromSelection()

Parses a selection index and team into a clientNum
================
*/
int rvStatWindow::ClientNumFromSelection( int selectionIndex, int selectionTeam ) {
	if ( statHud == NULL ) {
		return -1;
	}
	int clientNum = -1;

	if( gameLocal.IsTeamGame() ) {
		if( selectionTeam == TEAM_MARINE ) {
			if( selectionIndex < 0 || selectionIndex >= marinePlayers.Num() ) {
				gameLocal.Warning( "rvStatManager::SelectPlayerStats() - invalid selection '%d'\n", selectionIndex );
				return -1;
			}
			idPlayer *selected = marinePlayers[ selectionIndex ].GetEntity();
			if ( selected == NULL ) {
				return -1;
			}
			clientNum = selected->entityNumber;
			
			// explicitly set the gui selection if we called in here not from a GUI
			statHud->SetStateInt( "team_1_names_sel_0", selectionIndex );
			statHud->SetStateString( "dm_names_sel_0", "-1" );
			statHud->SetStateString( "spec_names_sel_0", "-1" );
			statHud->SetStateString( "team_2_names_sel_0", "-1" );
		} else if( selectionTeam == TEAM_STROGG ) {
			if( selectionIndex < 0 || selectionIndex >= stroggPlayers.Num() ) {
				gameLocal.Warning( "rvStatManager::SelectPlayerStats() - invalid selection '%d'\n", selectionIndex );
				return -1;
			}
			idPlayer *selected = stroggPlayers[ selectionIndex ].GetEntity();
			if ( selected == NULL ) {
				return -1;
			}
			clientNum = selected->entityNumber;

			// explicitly set the gui selection if we called in here not from a GUI
			statHud->SetStateInt( "team_2_names_sel_0", selectionIndex );
			statHud->SetStateString( "dm_names_sel_0", "-1" );
			statHud->SetStateString( "spec_names_sel_0", "-1" );
			statHud->SetStateString( "team_1_names_sel_0", "-1" );
		} else {
			if( selectionIndex < 0 || selectionIndex >= spectators.Num() ) {
				gameLocal.Warning( "rvStatManager::SelectPlayerStats() - invalid selection '%d'\n", selectionIndex );
				return -1;
			}
			idPlayer *selected = spectators[ selectionIndex ].GetEntity();
			if ( selected == NULL ) {
				return -1;
			}
			clientNum = selected->entityNumber;

			// explicitly set the gui selection if we called in here not from a GUI
			statHud->SetStateInt( "spec_names_sel_0", selectionIndex );
			statHud->SetStateString( "dm_names_sel_0", "-1" );
			statHud->SetStateString( "team_1_names_sel_0", "-1" );
			statHud->SetStateString( "team_2_names_sel_0", "-1" );
		}
	} else {
		if( selectionTeam == TEAM_MAX ) {
			if( selectionIndex < 0 || selectionIndex >= spectators.Num() ) {
				gameLocal.Warning( "rvStatManager::SelectPlayerStats() - invalid selection '%d'\n", selectionIndex );
				return -1;
			}
			idPlayer *selected = spectators[ selectionIndex ].GetEntity();
			if ( selected == NULL ) {
				return -1;
			}
			clientNum = selected->entityNumber;

			// explicitly set the gui selection if we called in here not from a GUI
			statHud->SetStateInt( "spec_names_sel_0", selectionIndex );
			statHud->SetStateString( "dm_names_sel_0", "-1" );
			statHud->SetStateString( "team_1_names_sel_0", "-1" );
			statHud->SetStateString( "team_2_names_sel_0", "-1" );
		} else {
			if( selectionIndex < 0 || selectionIndex >= players.Num() ) {
				gameLocal.Warning( "rvStatManager::SelectPlayerStats() - invalid selection '%d'\n", selectionIndex );
				return -1;
			}
			idPlayer *selected = players[ selectionIndex ].GetEntity();
			if ( selected == NULL ) {
				return -1;
			}
			clientNum = selected->entityNumber;

			// explicitly set the gui selection if we called in here not from a GUI
			statHud->SetStateInt( "dm_names_sel_0", selectionIndex );
			statHud->SetStateString( "spec_names_sel_0", "-1" );
			statHud->SetStateString( "team_1_names_sel_0", "-1" );
			statHud->SetStateString( "team_2_names_sel_0", "-1" );
		}
	}

	return clientNum;
}

/*
================
rvStatWindow::GetSelectedClientNum()

Queries the gui dict to figure out the currently selected selectionIndex/selectionTeam.
Uses the selectionIndex/selectionTeam to return the selected client num.
================
*/
int rvStatWindow::GetSelectedClientNum( int* selectionIndexOut, int* selectionTeamOut ) {
	if( statHud == NULL ) {
		return -1;
	}
	int selectionIndex = -1;
	int selectionTeam = -1;

	// StatWindow update code should assure that only one selection of all these listDefs is is valid
	// Find the valid one
	if( statHud->State().GetInt( "spec_names_sel_0", "-1" ) >= 0 ) {
		selectionIndex = statHud->State().GetInt( "spec_names_sel_0", "-1" );
		selectionTeam = TEAM_MAX;
	}

	if ( statHud->State().GetInt( "dm_names_sel_0", "-1" ) >= 0 ) {
		// if this assert fails, more than one selection is valid
		assert( selectionIndex == -1 && selectionTeam == -1 );

		selectionIndex = statHud->State().GetInt( "dm_names_sel_0", "-1" );
		selectionTeam = 0;
	}

	if ( statHud->State().GetInt( "team_1_names_sel_0", "-1" ) >= 0 ) {
		// if this assert fails, more than one selection is valid
		assert( selectionIndex == -1 && selectionTeam == -1 );

		selectionIndex = statHud->State().GetInt( "team_1_names_sel_0", "-1" );
		selectionTeam = TEAM_MARINE;
	}

	if ( statHud->State().GetInt( "team_2_names_sel_0", "-1" ) >= 0 ) {
		// if this assert fails, more than one selection is valid
		assert( selectionIndex == -1 && selectionTeam == -1 );

		selectionIndex = statHud->State().GetInt( "team_2_names_sel_0", "-1" );
		selectionTeam = TEAM_STROGG;
	}

	// return the selection index & team
	if( selectionIndexOut ) {
		(*selectionIndexOut) = selectionIndex;
	}
	if( selectionTeamOut ) {
		(*selectionTeamOut) = selectionTeam;
	}

	return ClientNumFromSelection( selectionIndex, selectionTeam );
}
