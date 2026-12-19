/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 GPL Source Code (?Doom 3 Source Code?).  

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/




#include "AsyncNetwork.h"
#include "ConnectRoster.h"
#include "OutOfBandReply.h"
#include "Rcon2Protocol.h"

#include "../Session_local.h"
#include "../../sys/NetworkEndpoint.h"

#include <cstdint>

static ID_INLINE int AsyncServer_NextGameFrameMsec( int gameFrame ) {
	return common->GetUserCmdDeltaMsec( gameFrame + 1 );
}

const int MIN_RECONNECT_TIME			= 2000;
const int EMPTY_RESEND_TIME				= 500;
const int PING_RESEND_TIME				= 500;
const int NOINPUT_IDLE_TIME				= 30000;

const int HEARTBEAT_MSEC				= 5*60*1000;

// An empty dedicated server blocks on the socket for this long instead of
// simulating at the game tic rate. Packets still wake the wait immediately.
const int DEDICATED_IDLE_PACKET_MSEC	= 100;

const int CONNECTION_CHALLENGE_TIMEOUT_MSEC = 30000;
const int RCON2_CHALLENGE_TIMEOUT_MSEC = 10000;
const int RCON2_RESEND_MIN_MSEC = 500;
const int RCON2_RATE_WINDOW_MSEC = 10000;
const int RCON2_RATE_MAX_CHALLENGES = 5;
const int RCON2_FAILURE_WINDOW_MSEC = 60000;
const int RCON2_FAILURE_MAX_ATTEMPTS = 5;
const int RCON2_FAILURE_BLOCK_MSEC = 30000;
const int OOB_RATE_WINDOW_MSEC = 1000;
const int OOB_INFO_MAX_PER_SOURCE = 16;
const int OOB_CHALLENGE_MAX_PER_SOURCE = 4;
const int OOB_INFO_MAX_GLOBAL = 512;
const int OOB_CHALLENGE_MAX_GLOBAL = 256;
// A Quake 4 1.4.x client (protocol 2.85) follows the client id in its challenge
// request with one byte: whether it is itself a dedicated server.
const int RETAIL_CHALLENGE_REQUEST_BYTES = 5;

static ID_INLINE bool AsyncServer_SameEndpoint( const netadr_t &left, const netadr_t &right ) {
	return left.port == right.port && Sys_CompareNetAdrBase( left, right );
}

// openQ4: the source a rate limit counts. An IPv6 host is given a whole /64 and can
// answer from any address in it, so the limits key on the prefix. IPv4 and a
// link-local neighbour keep their whole address: every host on a link shares the
// link-local prefix.
static ID_INLINE bool AsyncServer_SameRateSource( const netadr_t &left, const netadr_t &right ) {
	if ( left.type == NA_IP6 && right.type == NA_IP6 ) {
		const bool linkLocal = left.ip6[ 0 ] == 0xfe && ( left.ip6[ 1 ] & 0xc0 ) == 0x80;
		if ( linkLocal ) {
			return Sys_CompareNetAdrBase( left, right );
		}
		return idNetworkEndpoint::IPv6PrefixMatches( left.ip6, right.ip6, 64 );
	}
	return Sys_CompareNetAdrBase( left, right );
}

static ID_INLINE std::uint32_t AsyncServer_Elapsed( int now, int then ) {
	return static_cast<std::uint32_t>( now ) - static_cast<std::uint32_t>( then );
}

static ID_INLINE bool AsyncServer_TimeBefore( int now, int future ) {
	return static_cast<std::int32_t>( static_cast<std::uint32_t>( now ) -
		static_cast<std::uint32_t>( future ) ) < 0;
}

static bool AsyncServer_SecureConnectionId( int &identifier ) {
	std::uint32_t randomValue = 0;
	if ( !Sys_GetSecureRandomBytes( &randomValue, sizeof( randomValue ) ) ) {
		return false;
	}
	identifier = static_cast<int>( randomValue & CONNECTIONLESS_MESSAGE_ID_MASK );
	if ( identifier == CONNECTIONLESS_MESSAGE_ID_MASK ) {
		identifier = 0;
	}
	return true;
}

static void AsyncServer_ClearChallenge( challenge_t &challenge ) {
	challenge.valid = false;
	memset( &challenge.address, 0, sizeof( challenge.address ) );
	challenge.clientId = 0;
	challenge.challenge = 0;
	challenge.time = 0;
	challenge.pingTime = 0;
	challenge.connected = false;
	challenge.authState = CDK_WAIT;
	challenge.authReply = AUTH_NONE;
	challenge.authReplyMsg = AUTH_REPLY_WAITING;
	challenge.authReplyPrint.Clear();
	challenge.guid[ 0 ] = '\0';
	challenge.OS = 0;
}

static void AsyncServer_ClearChallenges( challenge_t challenges[ MAX_CHALLENGES ] ) {
	for ( int index = 0; index < MAX_CHALLENGES; ++index ) {
		AsyncServer_ClearChallenge( challenges[ index ] );
	}
}

// openQ4: ceiling on the user info a client may hold on the server. Deltas add
// keys without limit otherwise, every change is rebroadcast to everyone, and a
// dictionary that no longer fits one message is a fatal overflow the next time
// the server writes it out whole. The game declares 32 user info cvars.
const int CLIENT_USERINFO_MAX_KEYS		= 128;
const int CLIENT_USERINFO_MAX_BYTES		= 2048;

// openQ4: what a client may spend on user info changes. Every change is sent on to
// every other client as a reliable message, so five 4 KB changes in one packet filled
// each of their 16 KiB reliable queues and the server dropped them all, not the
// sender. A change costs its size; the allowance refills over time, a whole user
// info still fits it at once, and a client that overspends is the one dropped. The
// game's own throttle (ThrottleUserInfo) only binds an unmodified client.
const int CLIENT_USERINFO_BUDGET_BYTES	= 2 * CLIENT_USERINFO_MAX_BYTES;
const int CLIENT_USERINFO_BUDGET_RATE	= 1024;		// bytes a second

// openQ4: reliable game messages a client may send (ready, match requests, stats,
// kill, drop weapon, chat): thousands fit one packet, each runs game code, several
// print a console line and some are sent on to every client. An unmodified client
// sends a handful a second; past the allowance they are discarded.
const int CLIENT_GAME_MESSAGE_BURST		= 120;
const int CLIENT_GAME_MESSAGE_RATE		= 60;		// messages a second

// openQ4: what a joining client's reliable queue keeps free while the other clients'
// user info is sent to it (SendPendingUserInfo): room for the synced cvars, the
// enter-game message and the game's first messages, which follow at once, and
// for the chat and changes of a busy server after that.
const int JOIN_USERINFO_RESERVE_BYTES	= 6144;
const int PENDING_USERINFO_RESERVE_BYTES	= 2048;

// openQ4: unreadable packets carrying a client's tag (NoteMalformedPacket)
const int CLIENT_MALFORMED_MAX			= 8;
const int CLIENT_MALFORMED_WINDOW_MSEC	= 10000;

// openQ4: how long the rest of a fragmented message may run ahead of the rate
// (idMsgChannel::ReadyToSendFragment): 50 ms of the default 128,000 bytes a second
// lets a snapshot of up to four fragments leave in the frame it was taken.
const int SERVER_FRAGMENT_BURST_MSEC	= 50;

// the least time between two game-init messages to one client
const int GAME_INIT_RESEND_TIME			= 250;

// openQ4: a snapshot's report of how early commands arrived (serverClient_t::commandSlack):
// the value when none came since the last snapshot, and the range it is held to
const int COMMAND_SLACK_NONE			= 32767;
const int COMMAND_SLACK_LIMIT			= 30000;

static bool AsyncServer_UserInfoWithinLimits( const idDict &info ) {
	const int numKeyVals = info.GetNumKeyVals();
	if ( numKeyVals > CLIENT_USERINFO_MAX_KEYS ) {
		return false;
	}
	int bytes = 0;
	for ( int i = 0; i < numKeyVals; i++ ) {
		const idKeyValue *keyValue = info.GetKeyVal( i );
		bytes += keyValue->GetKey().Length() + keyValue->GetValue().Length() + 2;
	}
	return bytes <= CLIENT_USERINFO_MAX_BYTES;
}

/*
==================
AsyncServer_SendFragmentBurst

openQ4: sends what the rate allows of the message under way, not one fragment a
frame (idMsgChannel::ReadyToSendFragment).
==================
*/
static void AsyncServer_SendFragmentBurst( idMsgChannel &channel, idPort &port, const int time ) {
	while ( channel.UnsentFragmentsLeft() && channel.ReadyToSendFragment( time, SERVER_FRAGMENT_BURST_MSEC ) ) {
		channel.SendNextFragment( port, time );
	}
}

/*
==================
AsyncServer_SnapshotFrameInterval

openQ4: net_serverSnapshotDelay in game frames. The delay used to be compared with
elapsed milliseconds, and its default of 33 sits exactly on two 60 Hz frames (33 or
34 ms by the frame ladder). A pass that came a millisecond early read 32 and put the
snapshot off a frame, so clients got a mix of 33 and 50 ms intervals; on a listen
server, which tests on every rendered frame, a snapshot could also leave up to a
frame after the game frame it reports.
==================
*/
static int AsyncServer_SnapshotFrameInterval() {
	const float frameMsec = common->GetUserCmdMsecFloat();
	if ( frameMsec <= 0.0f ) {
		return 1;
	}
	const int frames = static_cast<int>( idAsyncNetwork::serverSnapshotDelay.GetInteger() / frameMsec + 0.5f );
	return idMath::ClampInt( 1, 1000, frames );
}

// openQ4: below this much room in the message channel there is no point building
// a snapshot - the channel would refuse it and the game would have already
// consumed the client's unreliable message queue writing it.
const int MIN_SNAPSHOT_SEND_SIZE		= 1024;

// must be kept in sync with authReplyMsg_t
const char* authReplyMsg[] = {
	//	"Waiting for authorization",
	"#str_07204",
	//	"Client unknown to auth",
	"#str_07205",
	//	"Access denied - CD Key in use",
	"#str_07206",
	//	"Auth custom message", // placeholder - we propagate a message from the master
	"#str_07207",
	//	"Authorize Server - Waiting for client"
	"#str_07208"
};

const char* authReplyStr[] = {
	"AUTH_NONE",
	"AUTH_OK",
	"AUTH_WAIT",
	"AUTH_DENY"
};

/*
==================
idAsyncServer::idAsyncServer
==================
*/
idAsyncServer::idAsyncServer( void ) {
	int i;

	active = false;
	realTime = 0;
	serverTime = 0;
	serverId = 0;
	serverDataChecksum = 0;
	localClientNum = -1;
	gameInitId = 0;
	gameFrame = 0;
	gameTime = 0;
	gameTimeResidual = 0;
	AsyncServer_ClearChallenges( challenges );
	memset( rcon2Challenges, 0, sizeof( rcon2Challenges ) );
	memset( rconRateLimits, 0, sizeof( rconRateLimits ) );
	memset( oobRateLimits, 0, sizeof( oobRateLimits ) );
	memset( userCmds, 0, sizeof( userCmds ) );
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		ClearClient( i );
	}
	serverReloadingEngine = false;
	nextHeartbeatTime = 0;
	nextAsyncStatsTime = 0;
	noRconOutput = true;
	rconCommandExecuted = false;
	rcon2VerifierInitialized = false;
	rcon2VerifierValid = false;
	memset( rcon2Salt, 0, sizeof( rcon2Salt ) );
	memset( rcon2Verifier, 0, sizeof( rcon2Verifier ) );
	oobWindowStart = 0;
	oobInfoResponses = 0;
	oobChallengeResponses = 0;
	lastAuthTime = 0;

	memset( stats_outrate, 0, sizeof( stats_outrate ) );
	stats_current = 0;
	stats_average_sum = 0;
	stats_max = 0;
	stats_max_index = 0;
}

/*
==================
idAsyncServer::InitPort
==================
*/
bool idAsyncServer::InitPort( void ) {
	int lastPort;
	const int configuredPort = cvarSystem->GetCVarInteger( "net_port" );
	if ( configuredPort < 0 || configuredPort > 65535 ) {
		common->Printf( "Invalid net_port %d; expected 0 (automatic) or 1..65535\n", configuredPort );
		return false;
	}

	// if this is the first time we have spawned a server, open the UDP port
	if ( !serverPort.GetPort() ) {
		if ( configuredPort != 0 ) {
			if ( !serverPort.InitForPort( configuredPort ) ) {
				common->Printf( "Unable to open server on port %d (net_port)\n", configuredPort );
				return false;
			}
		} else {
			// scan for multiple ports, in case other servers are running on this IP already
			for ( lastPort = 0; lastPort < NUM_SERVER_PORTS; lastPort++ ) {
				if ( serverPort.InitForPort( PORT_SERVER + lastPort ) ) {
					break;
				}
			}
			if ( lastPort >= NUM_SERVER_PORTS ) {
				common->Printf( "Unable to open server network port.\n" );
				return false;
			}
		}
	}

	return true;
}

/*
==================
idAsyncServer::ClosePort
==================
*/
void idAsyncServer::ClosePort( void ) {
	int i;

	serverPort.Close();
	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		challenges[ i ].authReplyPrint.Clear();
	}
	ClearRconSecurityState( true );
}

/*
==================
idAsyncServer::Spawn
==================
*/
void idAsyncServer::Spawn( void ) {
	int			i, size;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	from;

	// shutdown any current game, keeping a held black wipe: a menu that faded
	// out to start this server stays black into the map change
	sessLocal.StopPreservingWipe();

	if ( active ) {
		return;
	}

	if ( !InitPort() ) {
		return;
	}

	// trash any currently pending packets
	while( serverPort.GetPacket( from, msgBuf, size, sizeof( msgBuf ) ) ) {
	}

	// reset cheats cvars
	if ( !idAsyncNetwork::AreCheatsEnabled() ) {
		cvarSystem->ResetFlaggedVariables( CVAR_CHEAT );
	}

	AsyncServer_ClearChallenges( challenges );
	memset( rcon2Challenges, 0, sizeof( rcon2Challenges ) );
	memset( rconRateLimits, 0, sizeof( rconRateLimits ) );
	memset( oobRateLimits, 0, sizeof( oobRateLimits ) );
	oobWindowStart = serverTime;
	oobInfoResponses = 0;
	oobChallengeResponses = 0;
	memset( userCmds, 0, sizeof( userCmds ) );
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		ClearClient( i );
	}

	common->Printf( "Server spawned on port %i.\n", serverPort.GetPort() );

	// calculate a checksum on some of the essential data used
	serverDataChecksum = declManager->GetChecksum();
	common->DPrintf( "Server decl checksum: 0x%08x\n", static_cast<unsigned int>( serverDataChecksum ) );

	// A server id is only a short wire correlation value, not an authentication
	// secret, but making it unpredictable closes an unnecessary spoofing aid.
	if ( !AsyncServer_SecureConnectionId( serverId ) ) {
		common->Warning( "OS secure random unavailable; refusing to spawn network server" );
		serverPort.Close();
		return;
	}

	active = true;
	// openQ4 MP-18: a new server, not a new map: what the game module scheduled for the last one
	// (serverShutdown) is not this one's
	idAsyncNetwork::serverRunId.SetInteger( idAsyncNetwork::serverRunId.GetInteger() + 1 );
	RefreshRcon2Verifier();

	nextHeartbeatTime = 0;
	nextAsyncStatsTime = 0;

	ExecuteMapChange();
}

/*
==================
idAsyncServer::Kill
==================
*/
void idAsyncServer::Kill( void ) {
	int i, j;

	if ( !active ) {
		return;
	}

	// If Kill was invoked directly (e.g., Common::Quit), let session->Stop()
	// orchestrate the single ordered teardown: unload/seal the map while the
	// roster is still intact, then re-enter Kill to notify remote clients and
	// release server network state.
	if ( session != NULL && !sessLocal.IsInStop() ) {
		session->Stop();
		return;
	}

	// Notify connected remote clients that the server is shutting down without
	// calling game->ServerClientDisconnect on an already shut-down map.
	bool hasRemoteZombies = false;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[ i ];
		if ( client.clientState <= SCS_ZOMBIE ) {
			continue;
		}
		const serverClientState_t priorState = client.clientState;
		client.clientState = SCS_ZOMBIE;
		client.pendingUserInfo = 0;
		if ( priorState >= SCS_PUREWAIT && i != localClientNum &&
			 client.channel.GetRemoteAddress().type != NA_BOT ) {
			idBitMsg	msg;
			byte		msgBuf[MAX_MESSAGE_SIZE];
			msg.Init( msgBuf, sizeof( msgBuf ) );
			msg.WriteByte( SERVER_RELIABLE_MESSAGE_DISCONNECT );
			msg.WriteLong( i );
			msg.WriteString( "#str_07135" );
			if ( !client.channel.SendReliableMessage( msg ) ) {
				// Reliable queue was full: tell the client out-of-band with its
				// connection key so it does not hang until server timeout.
				const netadr_t to = client.channel.GetRemoteAddress();
				idBitMsg	outMsg;
				byte		oobBuf[ 64 ];
				PrintOOB( to, SERVER_PRINT_MISC, "#str_07135" );
				outMsg.Init( oobBuf, sizeof( oobBuf ) );
				outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
				outMsg.WriteString( "disconnect" );
				outMsg.WriteLong( client.channel.GetKey() );
				serverPort.SendPacket( to, outMsg.GetData(), outMsg.GetSize() );
				client.channel.ClearReliableMessages();
				client.channel.SendReliableMessage( msg );
			}
			hasRemoteZombies = true;
		}
	}

	// Flush disconnect packets / remaining fragments only when remote clients
	// actually need them.
	if ( hasRemoteZombies ) {
		for ( j = 0; j < 4; j++ ) {
			for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
				if ( clients[i].clientState == SCS_ZOMBIE &&
					 i != localClientNum &&
					 clients[i].channel.GetRemoteAddress().type != NA_BOT ) {
					if ( clients[i].channel.UnsentFragmentsLeft() ) {
						clients[i].channel.SendNextFragment( serverPort, serverTime );
					} else {
						SendEmptyToClient( i, true );
					}
				}
			}
			Sys_Sleep( 10 );
		}
	}

	// Release all client slots, channels, challenges, and transient server state.
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		ClearClient( i );
	}
	AsyncServer_ClearChallenges( challenges );
	memset( userCmds, 0, sizeof( userCmds ) );
	localClientNum = -1;
	gameInitId = GAME_INIT_ID_INVALID;
	serverId = 0;
	serverReloadingEngine = false;
	nextHeartbeatTime = 0;
	nextAsyncStatsTime = 0;

	// reset any pureness and invalidate in-flight pre-map-change pure challenges
	fileSystem->ClearPureChecksums();
	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		if ( challenges[i].valid && challenges[i].authState == CDK_PUREWAIT ) {
			challenges[i].valid = false;
			challenges[i].authState = CDK_WAIT;
		}
	}

	active = false;
	ClearRconSecurityState( true );

	// Dedicated servers keep their UDP port open so remote rcon can restart
	// them; listen servers release the socket when returning to the menu.
	if ( !sessLocal.IsDedicatedServer() ) {
		// openQ4: shutting down a listen server clears the per-session join choice
		// so the next fresh server starts cleanly; map changes keep ui_joined intact.
		cvarSystem->SetCVarBool( "ui_joined", false );
		ClosePort();
	}
}

/*
==================
AsyncServer_WriteConnectRoster

openQ4: the players in the game, bots included, and how many are still
connecting, for a joining client's loading screen. The block follows a tag
and its length after the connect response's server info, where a client that
does not know it stops reading.
==================
*/
static void AsyncServer_WriteConnectRoster( idBitMsg &msg, const serverClient_t *clients, int joiner, int budget = -1 ) {
	idConnectRoster::roster_t roster;
	memset( &roster, 0, sizeof( roster ) );
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( i == joiner ) {
			continue;
		}
		if ( clients[ i ].clientState == SCS_INGAME ) {
			const idDict &info = sessLocal.mapSpawnData.userInfo[ i ];
			idConnectRoster::entry_t &entry = roster.entries[ roster.count++ ];
			entry.slot = static_cast<std::uint8_t>( i );
			entry.flags = ( clients[ i ].channel.GetRemoteAddress().type == NA_BOT ? idConnectRoster::FLAG_BOT : 0 ) |
				( !idStr::Icmp( info.GetString( "ui_spectate" ), "Spectate" ) ? idConnectRoster::FLAG_SPECTATOR : 0 );
			entry.team = !idStr::Icmp( info.GetString( "ui_team" ), "Strogg" ) ? 1 : 0;
			// A name cut inside a character is dropped by the client's sanitizer.
			idStr::Copynz( entry.name, info.GetString( "ui_name" ), sizeof( entry.name ) );
		} else if ( clients[ i ].clientState >= SCS_PUREWAIT ) {
			roster.connecting++;
		}
	}
	byte block[ idConnectRoster::MAX_BYTES ];
	// A reply held to a packet budget lists the players that fit, in slot order.
	const int limit = budget >= 0 ? budget - msg.GetSize() - 6 : static_cast<int>( sizeof( block ) );
	const int size = limit > 0 ? static_cast<int>( idConnectRoster::EncodeWithin( roster, block, sizeof( block ),
		static_cast<std::size_t>( limit ) ) ) : 0;
	if ( size > 0 && msg.GetRemainingSpace() >= size + 6 ) {
		msg.WriteLong( static_cast<int>( idConnectRoster::TAG ) );
		msg.WriteShort( size );
		msg.WriteData( block, size );
		common->DPrintf( "connect roster: %d players and %d connecting in %d bytes\n", roster.count, roster.connecting, size );
	} else {
		common->DPrintf( "connect roster: not sent (%d bytes, %d free)\n", size, msg.GetRemainingSpace() );
	}
}

/*
==================
AsyncServer_WriteFittedDict

openQ4: writes the server-info keys a connectionless reply can carry within
budget bytes for the whole datagram, tailBytes of which follow the dictionary
(OutOfBandReply.h). The required keys are always written, the rest in order
while they fit. Returns how many keys were left out.
==================
*/
static int AsyncServer_WriteFittedDict( idBitMsg &msg, const idDict &dict, const char *const *required, int requiredCount,
		bool requiredOnly, int tailBytes ) {
	const int count = dict.GetNumKeyVals();
	idList<const char *> keys;
	idList<const char *> values;
	idList<bool> keep;
	keys.SetNum( count );
	values.SetNum( count );
	keep.SetNum( count );
	for ( int i = 0; i < count; i++ ) {
		keys[i] = dict.GetKeyVal( i )->GetKey().c_str();
		values[i] = dict.GetKeyVal( i )->GetValue().c_str();
	}
	const int budget = requiredOnly ? 0 : idOutOfBandReply::BUDGET_BYTES - msg.GetSize() - tailBytes;
	if ( count > 0 ) {
		idOutOfBandReply::ChooseKeys( keys.Ptr(), values.Ptr(), count, required, requiredCount, budget, keep.Ptr() );
	}
	idDict fitted;
	int omitted = 0;
	for ( int i = 0; i < count; i++ ) {
		if ( keep[i] ) {
			fitted.Set( keys[i], values[i] );
		} else {
			omitted++;
		}
	}
	msg.WriteDeltaDict( fitted, NULL );
	return omitted;
}

/*
==================
idAsyncServer::ExecuteMapChange
==================
*/
void idAsyncServer::ExecuteMapChange( void ) {
	int			i;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	idStr		mapName;
	findFile_t	ff;
	bool		addonReload = false;
	//char		bestGameType[ MAX_STRING_CHARS ];

	assert( active );
	idAsyncNetwork::multiViewDemo.OnServerMapChange();

	// reset any pureness and invalidate in-flight pre-map-change pure challenges
	fileSystem->ClearPureChecksums();
	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		if ( challenges[i].valid && challenges[i].authState == CDK_PUREWAIT ) {
			challenges[i].valid = false;
			challenges[i].authState = CDK_WAIT;
		}
	}

	// make sure the map/gametype combo is good
	//game->GetBestGameType( cvarSystem->GetCVarString("si_map"), cvarSystem->GetCVarString("si_gametype"), bestGameType );
	//cvarSystem->SetCVarString("si_gametype", bestGameType );

	// openQ4: the game settles the settings of the map about to load before the
	// server info is read from them: its map database gives the previous map's
	// settings back and applies this map's (MP-13).
	if ( game != NULL ) {
		game->ValidateServerSettings( cvarSystem->GetCVarString( "si_map" ), cvarSystem->GetCVarString( "si_gameType" ) );
	}

	// initialize map settings
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, "rescanSI" );

	mapName = "maps/";
	mapName += sessLocal.mapSpawnData.serverInfo.GetString( "si_map" );
	mapName.SetFileExtension( ".map" );
	ff = fileSystem->FindFile( mapName, !serverReloadingEngine );
	switch( ff ) {
	case FIND_NO:
		common->Printf( "Can't find map %s\n", mapName.c_str() );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
		return;
	case FIND_ADDON:
		// NOTE: we have no problem with addon dependencies here because if the map is in
		// an addon pack that's already on search list, then all it's deps are assumed to be on search as well
		common->Printf( "map %s is in an addon pak - reloading\n", mapName.c_str() );
		addonReload = true;
		break;
	default:
		break;
	}

	// if we are asked to do a full reload, the strategy is completely different
	if ( !serverReloadingEngine && ( addonReload || idAsyncNetwork::serverReloadEngine.GetInteger() != 0 ) ) {
		if ( idAsyncNetwork::serverReloadEngine.GetInteger() != 0 ) {
			common->Printf( "net_serverReloadEngine enabled - doing a full reload\n" );
		}
		// tell the clients to reconnect
		// FIXME: shouldn't they wait for the new pure list, then reload?
		// in a lot of cases this is going to trigger two reloadEngines for the clients
		// one to restart, the other one to set paks right ( with addon for instance )
		// can fix by reconnecting without reloading and waiting for the server to tell..
		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			if ( clients[ i ].clientState >= SCS_PUREWAIT && i != localClientNum ) {
				msg.Init( msgBuf, sizeof( msgBuf ) );
				msg.WriteByte( SERVER_RELIABLE_MESSAGE_RELOAD );
				SendReliableMessage( i, msg );
				clients[ i ].clientState = SCS_ZOMBIE; // so we don't bother sending a disconnect
			}
		}
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reloadEngine" );
		serverReloadingEngine = true; // don't get caught in endless loop
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "spawnServer\n" );
		// decrease feature
		if ( idAsyncNetwork::serverReloadEngine.GetInteger() > 0 ) {
			idAsyncNetwork::serverReloadEngine.SetInteger( idAsyncNetwork::serverReloadEngine.GetInteger() - 1 );
		}
		return;
	}
	serverReloadingEngine = false;

	// openQ4: an rcon lockout is a server time and the clock restarts here. A lockout
	// set late in a long map lasted until the new map's clock reached the old value,
	// twenty minutes where thirty seconds were meant. Carry over what is left of it.
	// The windows that count failures and challenges are rebased the same way;
	// they used to lapse at every change, so a map change reset the counts.
	for ( int index = 0; index < MAX_RCON_RATE_LIMITS; ++index ) {
		rconRateLimit_t &limit = rconRateLimits[ index ];
		if ( !limit.active ) {
			continue;
		}
		if ( limit.blockedUntil != 0 ) {
			if ( AsyncServer_TimeBefore( serverTime, limit.blockedUntil ) ) {
				limit.blockedUntil = Max( 1, static_cast<int>( AsyncServer_Elapsed( limit.blockedUntil, serverTime ) ) );
			} else {
				limit.blockedUntil = 0;
			}
		}
		limit.challengeWindowStart = -static_cast<int>( AsyncServer_Elapsed( serverTime, limit.challengeWindowStart ) );
		limit.lastChallengeTime = -static_cast<int>( AsyncServer_Elapsed( serverTime, limit.lastChallengeTime ) );
		limit.failureWindowStart = -static_cast<int>( AsyncServer_Elapsed( serverTime, limit.failureWindowStart ) );
	}
	serverTime = 0;
	// openQ4: server time restarts here; the stats report waited out the whole of
	// the previous map's time before it printed again.
	nextAsyncStatsTime = 0;

	// initialize game id and time
	gameInitId ^= Sys_Milliseconds();	// NOTE: make sure the gameInitId is always a positive number because negative numbers have special meaning
	gameFrame = 0;
	gameTime = 0;
	gameTimeResidual = 0;
	memset( userCmds, 0, sizeof( userCmds ) );

	if ( idAsyncNetwork::serverDedicated.GetInteger() == 0 ) {
		InitLocalClient( 0, false );
	} else {
		localClientNum = -1;
	}

	// openQ4: a bot has no remote end to announce itself on the new map, and
	// InitClient below wipes the user info that carries its name, so both are
	// remembered here and restored once the map is up.
	bool	botClient[MAX_ASYNC_CLIENTS];
	idStr	botClientName[MAX_ASYNC_CLIENTS];

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		botClient[i] = ( clients[i].clientState >= SCS_PUREWAIT &&
						 clients[i].channel.GetRemoteAddress().type == NA_BOT );
		if ( botClient[i] ) {
			botClientName[i] = sessLocal.mapSpawnData.userInfo[i].GetString( "ui_name" );
		}
	}

	// openQ4: the loading screen's server card lists the players the new map
	// starts with (bots included), and those still connecting; InitClient
	// below wipes their user info.
	sessLocal.ClearRetainedLoadingRoster();
	int retainedConnecting = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( i == localClientNum || clients[i].clientState == SCS_INGAME ) {
			sessLocal.NoteRetainedLoadingPlayer( sessLocal.mapSpawnData.userInfo[i] );
		} else if ( clients[i].clientState >= SCS_PUREWAIT ) {
			retainedConnecting++;
		}
	}
	sessLocal.NoteRetainedLoadingConnecting( retainedConnecting );
	if ( strlen( sessLocal.mapSpawnData.serverInfo.GetString( "si_motd" ) ) > 256 ) {
		common->Warning( "si_motd is longer than 256 bytes; the loading screen shows the first 256" );
	}

	// re-initialize all connected clients for the new map
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_PUREWAIT && i != localClientNum ) {

			InitClient( i, clients[i].clientId, clients[i].clientRate );

			SendGameInitToClient( i );

			if ( sessLocal.mapSpawnData.serverInfo.GetBool( "si_pure" ) ) {
				clients[ i ].clientState = SCS_PUREWAIT;
			}
		}
	}

	// setup the game pak checksums
	// since this is not dependant on si_pure we catch anything bad before loading map
	if ( sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) ) {
		if ( !fileSystem->UpdateGamePakChecksums( ) ) {
			session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_04337" ), common->GetLanguageDict()->GetString ( "#str_04338" ), true );
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
			return;
		}
	}

	// load map
	sessLocal.ExecuteMapChange();

	if ( localClientNum >= 0 ) {
		BeginLocalClient();
	} else {
		game->SetLocalClient( -1 );
	}

	// openQ4: put the bots back into the game.  A remote client does this for
	// itself with CLIENT_RELIABLE_MESSAGE_INGAME once it has the new map.
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( !botClient[i] ) {
			continue;
		}

		idDict botSpawnArgs;

		clients[i].clientState = SCS_INGAME;
		botSpawnArgs.Set( "ui_name", botClientName[i].c_str() );

		game->ServerClientBegin( i, true, botClientName[i].c_str() );
		SendUserInfoBroadcast( i, botSpawnArgs, true );
	}

	if ( sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) ) {
		// lock down the pak list
		fileSystem->UpdatePureServerChecksums( );
		// tell the clients so they can work out their pure lists
		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			if ( clients[ i ].clientState == SCS_PUREWAIT ) {
				if ( !SendReliablePureToClient( i ) ) {
					// Never promote a client when the server cannot prove the
					// prerequisites for its own pure policy.
					DropClient( i, "#str_04337" );
				}
			}
		}
	}

	// serverTime gets reset, force a heartbeat so timings restart
	MasterHeartbeat( true );
}

/*
==================
idAsyncServer::GetPort
==================
*/
int idAsyncServer::GetPort( void ) const {
	return serverPort.GetPort();
}

/*
===============
idAsyncServer::GetBoundAdr
===============
*/
netadr_t idAsyncServer::GetBoundAdr( void ) const {
	return serverPort.GetAdr();
}

/*
==================
idAsyncServer::GetOutgoingRate
==================
*/
int idAsyncServer::GetOutgoingRate( void ) const {
	int i, rate;

	rate = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		const serverClient_t &client = clients[i];

		if ( client.clientState >= SCS_CONNECTED ) {
			rate += client.channel.GetOutgoingRate();
		}
	}
	return rate;
}

/*
==================
idAsyncServer::GetIncomingRate
==================
*/
int idAsyncServer::GetIncomingRate( void ) const {
	int i, rate;

	rate = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		const serverClient_t &client = clients[i];

		if ( client.clientState >= SCS_CONNECTED ) {
			rate += client.channel.GetIncomingRate();
		}
	}
	return rate;
}

/*
==================
idAsyncServer::IsClientInGame
==================
*/
bool idAsyncServer::IsClientInGame( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return false;
	}
	return ( clients[clientNum].clientState >= SCS_INGAME );
}

/*
==================
idAsyncServer::GetClientPing
==================
*/
int idAsyncServer::GetClientPing( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 99999;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 99999;
	} else {
		return client.clientPing;
	}
}

/*
==================
idAsyncServer::GetClientPrediction
==================
*/
int idAsyncServer::GetClientPrediction( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 99999;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 99999;
	} else {
		return client.clientPrediction;
	}
}

/*
==================
idAsyncServer::GetClientTimeSinceLastPacket
==================
*/
int idAsyncServer::GetClientTimeSinceLastPacket( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 99999;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 99999;
	} else {
		return serverTime - client.lastPacketTime;
	}
}

/*
==================
idAsyncServer::GetClientTimeSinceLastInput
==================
*/
int idAsyncServer::GetClientTimeSinceLastInput( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 99999;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 99999;
	} else {
		return serverTime - client.lastInputTime;
	}
}

/*
==================
idAsyncServer::GetClientOutgoingRate
==================
*/
int idAsyncServer::GetClientOutgoingRate( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return -1;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return -1;
	} else {
		return client.channel.GetOutgoingRate();
	}
}

/*
==================
idAsyncServer::GetClientIncomingRate
==================
*/
int idAsyncServer::GetClientIncomingRate( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return -1;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return -1;
	} else {
		return client.channel.GetIncomingRate();
	}
}

/*
==================
idAsyncServer::GetClientOutgoingCompression
==================
*/
float idAsyncServer::GetClientOutgoingCompression( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 0.0f;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 0.0f;
	} else {
		return client.channel.GetOutgoingCompression();
	}
}

/*
==================
idAsyncServer::GetClientIncomingCompression
==================
*/
float idAsyncServer::GetClientIncomingCompression( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 0.0f;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 0.0f;
	} else {
		return client.channel.GetIncomingCompression();
	}
}

/*
==================
idAsyncServer::GetClientIncomingPacketLoss
==================
*/
float idAsyncServer::GetClientIncomingPacketLoss( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return 0.0f;
	}
	const serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return 0.0f;
	} else {
		return client.channel.GetIncomingPacketLoss();
	}
}

/*
==================
AsyncServer_SameSubscriber

openQ4 MP-18: whether two addresses belong to one subscriber, for
net_serverMaxClientsPerAddress. A home connection is given a whole IPv6 /64
and a device picks new addresses inside it at will, so IPv6 is compared by its
first 64 bits. Link-local and IPv4-mapped addresses, and IPv4, are compared
whole. The game module's bans and mutes take the same view (mp/Moderation.h,
MPModPlayerPrefixBits).
==================
*/
static bool AsyncServer_SameSubscriber( const netadr_t &a, const netadr_t &b ) {
	if ( a.type == NA_IP6 && b.type == NA_IP6 ) {
		static const unsigned char mappedPrefix[ 12 ] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
		const bool linkLocal = a.ip6[ 0 ] == 0xfe && ( a.ip6[ 1 ] & 0xc0 ) == 0x80;
		const bool mapped = memcmp( a.ip6, mappedPrefix, sizeof( mappedPrefix ) ) == 0;
		if ( !linkLocal && !mapped ) {
			return memcmp( a.ip6, b.ip6, 8 ) == 0;
		}
	}
	return Sys_CompareNetAdrBase( a, b );
}

/*
==================
idAsyncServer::CopyClientAddress
==================
*/
bool idAsyncServer::CopyClientAddress( int clientNum, char *out, int outSize ) const {
	if ( out == NULL || outSize <= 0 ) {
		return false;
	}
	out[ 0 ] = '\0';
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS || clientNum == localClientNum ||
		clients[ clientNum ].clientState == SCS_FREE ) {
		return false;
	}
	idStr::Copynz( out, Sys_NetAdrToString( clients[ clientNum ].channel.GetRemoteAddress() ), outSize );
	return true;
}

/*
==================
idAsyncServer::GetNumClients
==================
*/
int idAsyncServer::GetNumClients( void ) const {
	int ret = 0;
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[ i ].clientState >= SCS_CONNECTED ) {
			ret++;
		}
	}
	return ret;
}

/*
==================
idAsyncServer::GetNumIdleClients
==================
*/
int idAsyncServer::GetNumIdleClients( void ) const {
	int ret = 0;
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[ i ].clientState >= SCS_CONNECTED ) {
			// A bot supplies a user command every server frame, but it does so
			// by writing the game's own array rather than by sending a packet,
			// and receiving a packet is the only thing that refreshes
			// lastInputTime.  Ageing a bot out as idle would flip si_idleServer
			// on any server kept populated by bot_minPlayers, and the server
			// browser filters idle servers out by default - so the setting whose
			// entire purpose is to stop a server looking empty would be what
			// removed it from the list.
			if ( clients[ i ].channel.GetRemoteAddress().type == NA_BOT ) {
				continue;
			}
			if ( serverTime - clients[ i ].lastInputTime > NOINPUT_IDLE_TIME ) {
				ret++;
			}
		}
	}
	return ret;
}

/*
==================
idAsyncServer::DuplicateUsercmds
==================
*/
void idAsyncServer::DuplicateUsercmds( int frame, int time ) {
	int i, previousIndex, currentIndex;

	previousIndex = ( frame - 1 ) & ( MAX_USERCMD_BACKUP - 1 );
	currentIndex = frame & ( MAX_USERCMD_BACKUP - 1 );

	// duplicate previous user commands if no new commands are available for a client
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState == SCS_FREE ) {
			continue;
		}

		if ( idAsyncNetwork::DuplicateUsercmd( userCmds[previousIndex][i], userCmds[currentIndex][i], frame, time ) ) {
			clients[i].numDuplicatedUsercmds++;
		}
	}
}

/*
==================
idAsyncServer::CountLateUsercmds

openQ4: numDuplicatedUsercmds also counts a command copied ahead of a frame and then
overwritten when the real one arrives in time. This counts only the frames about to
run on a copy: the frames a client's command reached too late for, when the server
repeated its last one and a shot fired then took the old aim. com_showAsyncStats
reports each run of them, with the game time of its frames, and the count per second.
==================
*/
void idAsyncServer::CountLateUsercmds( int frame ) {
	const bool counting = com_showAsyncStats.GetBool();
	const usercmd_t *frameCmds = userCmds[frame & ( MAX_USERCMD_BACKUP - 1 )];
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];
		if ( !counting || client.clientState != SCS_INGAME || i == localClientNum ||
			 client.channel.GetRemoteAddress().type == NA_BOT ) {
			client.lateUsercmdsFrom = -1;
			continue;
		}
		if ( frameCmds[i].duplicateCount > 0 ) {
			client.statsLateUsercmds++;
			if ( client.lateUsercmdsFrom < 0 ) {
				client.lateUsercmdsFrom = frame;
			}
			continue;
		}
		if ( client.lateUsercmdsFrom >= 0 ) {
			common->Printf( "client %d: frames %d-%d (game time %d-%d) ran on a repeated command\n", i,
				client.lateUsercmdsFrom, frame - 1, client.lateUsercmdsFrom * common->GetUserCmdMSec(),
				( frame - 1 ) * common->GetUserCmdMSec() );
		}
		client.lateUsercmdsFrom = -1;
	}
}

/*
==================
idAsyncServer::ClearClient
==================
*/
void idAsyncServer::ClearClient( int clientNum ) {
	serverClient_t &client = clients[clientNum];
	client.voiceMailbox.Clear();
	client.clientId = 0;
	client.clientState = SCS_FREE;
	client.clientPrediction = 0;
	client.clientAheadTime = 0;
	client.clientRate = 0;
	client.clientPing = 0;
	client.gameInitSequence = 0;
	client.gameFrame = 0;
	client.gameTime = 0;
	client.deferredServerInfo = false;
	client.gameBegun = false;
	client.commandSlack = COMMAND_SLACK_NONE;
	client.lastGameInitTime = 0;
	client.userInfoBudget = CLIENT_USERINFO_BUDGET_BYTES;
	client.userInfoBudgetTime = 0;
	client.gameMessageBudget = CLIENT_GAME_MESSAGE_BURST;
	client.gameMessageBudgetTime = 0;
	client.gameMessagesDiscarded = 0;
	client.malformedCount = 0;
	client.malformedWindowStart = 0;
	client.pendingUserInfo = 0;
	client.channel.Shutdown();
	client.lastConnectTime = 0;
	client.lastEmptyTime = 0;
	client.lastPingTime = 0;
	client.lastSnapshotTime = 0;
	client.lastSnapshotGameFrame = 0;
	client.lastPacketTime = 0;
	client.lastInputTime = 0;
	client.snapshotSequence = 0;
	client.acknowledgeSnapshotSequence = 0;
	client.numDuplicatedUsercmds = 0;
	client.statsSnapshotsSent = 0;
	client.statsSnapshotBytes = 0;
	client.statsSendsRefusedByRate = 0;
	client.statsLateUsercmds = 0;
	client.lateUsercmdsFrom = -1;
}

/*
==================
idAsyncServer::InitClient
==================
*/
void idAsyncServer::InitClient( int clientNum, int clientId, int clientRate ) {
	int i;

	// clear the user info
	sessLocal.mapSpawnData.userInfo[ clientNum ].Clear();	// always start with a clean base

	// clear the server client
	serverClient_t &client = clients[clientNum];
	client.voiceMailbox.Clear();
	client.clientId = clientId;
	client.clientState = SCS_CONNECTED;
	client.clientPrediction = 0;
	client.clientAheadTime = 0;
	client.gameInitSequence = -1;
	client.gameFrame = 0;
	client.gameTime = 0;
	client.deferredServerInfo = false;
	client.gameBegun = false;
	client.commandSlack = COMMAND_SLACK_NONE;
	client.lastGameInitTime = serverTime - GAME_INIT_RESEND_TIME;
	client.userInfoBudget = CLIENT_USERINFO_BUDGET_BYTES;
	client.userInfoBudgetTime = serverTime;
	client.gameMessageBudget = CLIENT_GAME_MESSAGE_BURST;
	client.gameMessageBudgetTime = serverTime;
	client.gameMessagesDiscarded = 0;
	client.malformedCount = 0;
	client.malformedWindowStart = serverTime;
	client.pendingUserInfo = 0;
	client.channel.ResetRate();
	// openQ4: the rate comes off the wire. A negative one became the channel's rate
	// as it stood and held that client to about a packet a second.
	if ( clientRate < 0 ) {
		clientRate = 0;
	}
	client.clientRate = clientRate ? clientRate : idAsyncNetwork::serverMaxClientRate.GetInteger();
	client.channel.SetMaxOutgoingRate( Min( idAsyncNetwork::serverMaxClientRate.GetInteger(), client.clientRate ) );
	client.clientPing = 0;
	client.lastConnectTime = serverTime;
	client.lastEmptyTime = serverTime;
	client.lastPingTime = serverTime;
	client.lastSnapshotTime = serverTime;
	// openQ4: gameFrame restarts at 0 on a map change, so a frame number carried over
	// from the previous map would sit in the future and suppress everything the game
	// gates on it until the new map caught up.
	client.lastSnapshotGameFrame = gameFrame;
	client.lastPacketTime = serverTime;
	client.lastInputTime = serverTime;
	client.acknowledgeSnapshotSequence = 0;
	client.numDuplicatedUsercmds = 0;
	client.statsLateUsercmds = 0;
	client.lateUsercmdsFrom = -1;

	// clear the user commands
	for ( i = 0; i < MAX_USERCMD_BACKUP; i++ ) {
		memset( &userCmds[i][clientNum], 0, sizeof( userCmds[i][clientNum] ) );
	}

	// let the game know a player connected
	game->ServerClientConnect( clientNum, client.guid );
}

/*
==================
idAsyncServer::InitLocalClient
==================
*/
void idAsyncServer::InitLocalClient( int clientNum, bool isBot ) {
	netadr_t badAddress;

	InitClient( clientNum, 0, 0 );
	memset( &badAddress, 0, sizeof( badAddress ) );
// jmarshall
	if (isBot)
	{
		badAddress.type = NA_BOT;
	}
	else
	{
		badAddress.type = NA_BAD;
		localClientNum = clientNum;
	}
// jmarshall end
	clients[clientNum].channel.Init( badAddress, serverId );
	clients[clientNum].clientState = SCS_INGAME;
	sessLocal.mapSpawnData.userInfo[clientNum] = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
}

/*
==================
idAsyncServer::BeginLocalClient
==================
*/
void idAsyncServer::BeginLocalClient( void ) {
	game->SetLocalClient( localClientNum );
	game->SetUserInfo( localClientNum, sessLocal.mapSpawnData.userInfo[localClientNum], false );
	game->ServerClientBegin( localClientNum, false, NULL );
}

/*
==================
idAsyncServer::LocalClientInput
==================
*/
void idAsyncServer::LocalClientInput( void ) {
	int index;

	if ( localClientNum < 0 ) {
		return;
	}

	index = gameFrame & ( MAX_USERCMD_BACKUP - 1 );
	userCmds[index][localClientNum] = usercmdGen->GetDirectUsercmd();
	userCmds[index][localClientNum].gameFrame = gameFrame;
	userCmds[index][localClientNum].gameTime = gameTime;
	if ( idAsyncNetwork::UsercmdInputChanged( userCmds[( gameFrame - 1 ) & ( MAX_USERCMD_BACKUP - 1 )][localClientNum], userCmds[index][localClientNum] ) ) {
		clients[localClientNum].lastInputTime = serverTime;
	}
	clients[localClientNum].gameFrame = gameFrame;
	clients[localClientNum].gameTime = gameTime;
	clients[localClientNum].lastPacketTime = serverTime;
}

/*
==================
idAsyncServer::NoteMalformedPacket

openQ4: a packet carrying a client's tag that cannot be read. Each used to print
a line and the client was never dropped. Only the client, or someone who guessed
its 16-bit tag, can send one, so a short run of them drops the client, and a lone
one does not hand a guesser a way to kick a player.
==================
*/
void idAsyncServer::NoteMalformedPacket( int clientNum ) {
	serverClient_t &client = clients[ clientNum ];
	if ( client.clientState <= SCS_ZOMBIE ) {
		return;
	}
	if ( client.malformedCount == 0 ||
		AsyncServer_Elapsed( serverTime, client.malformedWindowStart ) >= CLIENT_MALFORMED_WINDOW_MSEC ) {
		client.malformedWindowStart = serverTime;
		client.malformedCount = 0;
	}
	client.malformedCount++;
	if ( client.malformedCount >= CLIENT_MALFORMED_MAX ) {
		common->Printf( "client %d sent %d unreadable packets in %d seconds\n", clientNum,
			client.malformedCount, CLIENT_MALFORMED_WINDOW_MSEC / 1000 );
		DropClient( clientNum, "#str_07138" );
	}
}

/*
==================
idAsyncServer::DropClient
==================
*/
void idAsyncServer::DropClient( int clientNum, const char *reason ) {
	int			i;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	// openQ4: this is reachable from console commands and from the game, so validate
	// before the array access rather than trusting every caller to have done it.
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		common->DWarning( "idAsyncServer::DropClient: client %d out of range", clientNum );
		return;
	}

	serverClient_t &client = clients[clientNum];

	if ( client.clientState <= SCS_ZOMBIE ) {
		return;
	}

	// Claim the transition before any reliable send or game callback. Either can
	// discover another failed queue and recursively request a drop; the zombie
	// state makes every slot's teardown an exactly-once operation.
	const serverClientState_t priorState = client.clientState;
	client.clientState = SCS_ZOMBIE;
	client.pendingUserInfo = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		clients[ i ].pendingUserInfo &= ~( 1u << clientNum );
	}

	if ( priorState >= SCS_PUREWAIT && clientNum != localClientNum ) {
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteByte( SERVER_RELIABLE_MESSAGE_DISCONNECT );
		msg.WriteLong( clientNum );
		msg.WriteString( reason );
		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			// clientNum so SCS_PUREWAIT client gets it's own disconnect msg
			if ( i == clientNum || clients[i].clientState >= SCS_CONNECTED ) {
				SendReliableMessage( i, msg );
			}
		}
	}

	// openQ4 MP-18: the game's disconnect call carries no reason. Publish it first,
	// so the game's admin log can tell a kick typed at the console from a lost
	// connection without a change to the game interface.
	idAsyncNetwork::serverLastDrop.SetString( va( "%d %s", clientNum, reason ) );

	reason = common->GetLanguageDict()->GetString( reason );
	common->Printf( "client %d %s\n", clientNum, reason );
	idAsyncNetwork::ShowClientDisconnectMessage(
		sessLocal.mapSpawnData.userInfo[ clientNum ].GetString( "ui_name" ), reason );

	// remove the player from the game
	game->ServerClientDisconnect( clientNum );
}

/*
==================
idAsyncServer::SendReliableMessage
==================
*/
void idAsyncServer::SendReliableMessage( int clientNum, const idBitMsg &msg ) {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS || clientNum == localClientNum ) {
		return;
	}
// jmarshall
	if (clients[clientNum].channel.GetRemoteAddress().type == NA_BOT)
		return;
// jmarshall end

	if ( !clients[ clientNum ].channel.SendReliableMessage( msg ) ) {
		// openQ4: the queue is cleared to make room for the disconnect message, which
		// restarts its numbering, and a client that had already taken reliable
		// messages waits for a later number: it never read the message, sat frozen
		// until the slot was freed and then got a disconnect with no reason. Tell it
		// outside the channel as well.
		if ( clients[ clientNum ].clientState > SCS_ZOMBIE ) {
			const netadr_t to = clients[ clientNum ].channel.GetRemoteAddress();
			idBitMsg	outMsg;
			byte		msgBuf[ 64 ];

			PrintOOB( to, SERVER_PRINT_MISC, "#str_07136" );
			outMsg.Init( msgBuf, sizeof( msgBuf ) );
			outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
			outMsg.WriteString( "disconnect" );
			// the connection's key: a client honours this at once only with it
			// (idAsyncClient::ProcessDisconnectMessage)
			outMsg.WriteLong( clients[ clientNum ].channel.GetKey() );
			serverPort.SendPacket( to, outMsg.GetData(), outMsg.GetSize() );
		}
		clients[ clientNum ].channel.ClearReliableMessages();
		DropClient( clientNum, "#str_07136" );
	}
}

/*
==================
idAsyncServer::CheckClientTimeouts
==================
*/
void idAsyncServer::CheckClientTimeouts( void ) {
	int i, zombieTimeout, clientTimeout;

	zombieTimeout = serverTime - idAsyncNetwork::serverZombieTimeout.GetInteger() * 1000;
	clientTimeout = serverTime - idAsyncNetwork::serverClientTimeout.GetInteger() * 1000;

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];

		if ( i == localClientNum ) {
			continue;
		}

// jmarshall
		if (client.channel.GetRemoteAddress().type == NA_BOT)
		{
			// openQ4: a bot never sends a packet, so lastPacketTime is frozen
			// and the zombie timeout below can never fire for it.  Without this
			// every removed bot would hold its client slot for the rest of the
			// map and the server would eventually run out of slots.
			if ( client.clientState == SCS_ZOMBIE ) {
				client.channel.Shutdown();
				client.clientState = SCS_FREE;
			}
			continue;
		}
// jmarshall end

		if ( client.lastPacketTime > serverTime ) {
			client.lastPacketTime = serverTime;
			continue;
		}

		if ( client.clientState == SCS_ZOMBIE && client.lastPacketTime < zombieTimeout ) {
			client.channel.Shutdown();
			client.clientState = SCS_FREE;
			continue;
		}

		if ( client.clientState >= SCS_PUREWAIT && client.lastPacketTime < clientTimeout ) {
			DropClient( i, "#str_07137" );
			continue;
		}
	}
}

/*
==================
idAsyncServer::SendPrintBroadcast
==================
*/
void idAsyncServer::SendPrintBroadcast( const char *string ) {
	int			i;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_PRINT );
	msg.WriteString( string );

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_CONNECTED ) {
			SendReliableMessage( i, msg );
		}
	}
}

/*
==================
idAsyncServer::SendPrintToClient
==================
*/
void idAsyncServer::SendPrintToClient( int clientNum, const char *string ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return;
	}

	serverClient_t &client = clients[clientNum];

	if ( client.clientState < SCS_CONNECTED ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_PRINT );
	msg.WriteString( string );

	SendReliableMessage( clientNum, msg );
}

/*
==================
idAsyncServer::SendUserInfoBroadcast
==================
*/
void idAsyncServer::SendUserInfoBroadcast( int userInfoNum, const idDict &info, bool sendToAll ) {
	idBitMsg		msg;
	byte			msgBuf[MAX_MESSAGE_SIZE];
	const idDict	*gameInfo;
	bool			gameModifiedInfo;

	if ( userInfoNum < 0 || userInfoNum >= MAX_ASYNC_CLIENTS ) {
		common->Warning( "idAsyncServer::SendUserInfoBroadcast: userInfoNum %d out of range\n", userInfoNum );
		return;
	}

	gameInfo = game->SetUserInfo( userInfoNum, info, false );
	if ( gameInfo ) {
		gameModifiedInfo = true;
	} else {
		gameModifiedInfo = false;
		gameInfo = &info;
	}

	if ( userInfoNum == localClientNum ) {
		common->DPrintf( "local user info modified by server\n" );
		cvarSystem->SetCVarsFromDictByFlags( *gameInfo, CVAR_USERINFO );
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO ); // don't emit back
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_CLIENTINFO );
	msg.WriteByte( userInfoNum );
	if ( gameModifiedInfo || sendToAll ) {
		msg.WriteBits( 0, 1 );
	} else {
		msg.WriteBits( 1, 1 );
	}

#if ID_CLIENTINFO_TAGS
	msg.WriteLong( sessLocal.mapSpawnData.userInfo[userInfoNum].Checksum() );
	common->DPrintf( "broadcast for client %d: 0x%x\n", userInfoNum, sessLocal.mapSpawnData.userInfo[userInfoNum].Checksum() );
	sessLocal.mapSpawnData.userInfo[userInfoNum].Print();
#endif

	if ( gameModifiedInfo || sendToAll ) {
		msg.WriteDeltaDict( *gameInfo, NULL );
	} else {
		msg.WriteDeltaDict( *gameInfo, &sessLocal.mapSpawnData.userInfo[userInfoNum] );
	}

	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_CONNECTED && ( sendToAll || i != userInfoNum || gameModifiedInfo ) ) {
			// openQ4: a client still waiting for this user info gets it whole, as it
			// is then, and has no copy a delta could apply to
			if ( clients[i].pendingUserInfo & ( 1u << userInfoNum ) ) {
				continue;
			}
			SendReliableMessage( i, msg );
		}
	}

	sessLocal.mapSpawnData.userInfo[userInfoNum] = *gameInfo;
	idAsyncNetwork::multiViewDemo.CaptureUserInfo( userInfoNum, *gameInfo );
}

/*
==================
idAsyncServer::UpdateUI
if the game modifies userInfo, it will call this through command system
we then need to get the info from the game, and broadcast to clients
( using DeltaDict and our current mapSpawnData as a base )
==================
*/
void idAsyncServer::UpdateUI( int clientNum ) {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		common->Warning( "idAsyncServer::UpdateUI: clientNum %d out of range\n", clientNum );
		return;
	}
	const idDict	*info = game->GetUserInfo( clientNum );

	if ( !info ) {
		common->Warning( "idAsyncServer::UpdateUI: no info from game\n" );
		return;
	}

	SendUserInfoBroadcast( clientNum, *info, true );
}

/*
==================
idAsyncServer::SendUserInfoToClient
==================
*/
void idAsyncServer::SendUserInfoToClient( int clientNum, int userInfoNum, const idDict &info ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS || clients[clientNum].clientState < SCS_CONNECTED ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_CLIENTINFO );
	msg.WriteByte( userInfoNum );
	msg.WriteBits( 0, 1 );

#if ID_CLIENTINFO_TAGS
	msg.WriteLong( 0 );
	common->DPrintf( "user info %d to client %d: NULL base\n", userInfoNum, clientNum );
#endif

	msg.WriteDeltaDict( info, NULL );

	SendReliableMessage( clientNum, msg );
}

/*
==================
idAsyncServer::SendPendingUserInfo

openQ4: sends a client the other clients' user info it is still owed, while its
reliable queue keeps reserveBytes free. The rest waits for a later frame.
==================
*/
void idAsyncServer::SendPendingUserInfo( int clientNum, int reserveBytes ) {
	serverClient_t &client = clients[ clientNum ];
	if ( client.clientState < SCS_CONNECTED || clientNum == localClientNum ||
		client.channel.GetRemoteAddress().type == NA_BOT ) {
		client.pendingUserInfo = 0;
		return;
	}

	for ( int i = 0; i < MAX_ASYNC_CLIENTS && client.pendingUserInfo != 0; i++ ) {
		const unsigned int bit = 1u << i;
		if ( ( client.pendingUserInfo & bit ) == 0 ) {
			continue;
		}
		if ( clients[ i ].clientState < SCS_CONNECTED ) {
			client.pendingUserInfo &= ~bit;
			continue;
		}

		idBitMsg	msg;
		byte		msgBuf[ MAX_MESSAGE_SIZE ];
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteByte( SERVER_RELIABLE_MESSAGE_CLIENTINFO );
		msg.WriteByte( i );
		msg.WriteBits( 0, 1 );
#if ID_CLIENTINFO_TAGS
		msg.WriteLong( 0 );
#endif
		msg.WriteDeltaDict( sessLocal.mapSpawnData.userInfo[ i ], NULL );

		if ( client.channel.GetReliableSpaceLeft() < msg.GetSize() + 8 + reserveBytes ) {
			return;
		}
		client.pendingUserInfo &= ~bit;
		SendReliableMessage( clientNum, msg );
		if ( client.clientState < SCS_CONNECTED ) {
			return;
		}
	}
}

/*
==================
idAsyncServer::SendSyncedCvarsBroadcast
==================
*/
void idAsyncServer::SendSyncedCvarsBroadcast( const idDict &cvars ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	int			i;

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_SYNCEDCVARS );
	msg.WriteDeltaDict( cvars, &sessLocal.mapSpawnData.syncedCVars );

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_CONNECTED ) {
			SendReliableMessage( i, msg );
		}
	}

	sessLocal.mapSpawnData.syncedCVars = cvars;
}

/*
==================
idAsyncServer::SendSyncedCvarsToClient
==================
*/
void idAsyncServer::SendSyncedCvarsToClient( int clientNum, const idDict &cvars ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS || clients[clientNum].clientState < SCS_CONNECTED ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_SYNCEDCVARS );
	msg.WriteDeltaDict( cvars, NULL );

	SendReliableMessage( clientNum, msg );
}

/*
==================
idAsyncServer::SendApplySnapshotToClient
==================
*/
void idAsyncServer::SendApplySnapshotToClient( int clientNum, int sequence ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_APPLYSNAPSHOT );
	msg.WriteLong( sequence );

	SendReliableMessage( clientNum, msg );
}

/*
==================
idAsyncServer::SendEmptyToClient
==================
*/
bool idAsyncServer::SendEmptyToClient( int clientNum, bool force ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	serverClient_t &client = clients[clientNum];

	if ( client.lastEmptyTime > realTime ) {
		client.lastEmptyTime = realTime;
	}

	if ( !force && ( realTime - client.lastEmptyTime < EMPTY_RESEND_TIME ) ) {
		return false;
	}

	if ( idAsyncNetwork::verbose.GetInteger() ) {
		common->Printf( "sending empty to client %d: gameInitId = %d, gameFrame = %d, gameTime = %d\n", clientNum, gameInitId, gameFrame, gameTime );
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( gameInitId );
	msg.WriteByte( SERVER_UNRELIABLE_MESSAGE_EMPTY );

	client.channel.SendMessage( serverPort, serverTime, msg );

	client.lastEmptyTime = realTime;

	return true;
}

bool idAsyncServer::LocalClientSendVoiceMessage( const idBitMsg &msg ) {
	if ( localClientNum < 0 || localClientNum >= MAX_ASYNC_CLIENTS ||
		clients[localClientNum].clientState != SCS_INGAME || msg.GetSize() <= 0 || msg.GetSize() > 384 ) return false;
	msg.BeginReading();
	game->ServerReceiveVoice( localClientNum, msg );
	return true;
}

bool idAsyncServer::SendVoiceMessage( int clientNum, const idBitMsg &payload ) {
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS || payload.GetSize() <= 0 || payload.GetSize() > 384 ) return false;
	serverClient_t& client = clients[clientNum];
	if ( client.clientState != SCS_INGAME ) return false;
	if ( clientNum == localClientNum ) {
		payload.BeginReading();
		game->ClientReceiveVoice( payload );
		return true;
	}
	return client.voiceMailbox.Push( payload.GetData(), payload.GetSize(), uint32_t( Sys_Milliseconds() ) );
}

void idAsyncServer::FlushVoiceMessages() {
	uint32_t now = 0;
	bool haveNow = false;
	for ( int i = 0; i < MAX_ASYNC_CLIENTS; ++i ) {
		serverClient_t& client = clients[i];
		if ( client.clientState != SCS_INGAME ) { client.voiceMailbox.Clear(); continue; }
		if ( client.voiceMailbox.Empty() ) continue;
		const int maxVoiceBytes = client.channel.GetMaxUnfragmentedPayload() - 5;
		if ( maxVoiceBytes < 4 ) { client.voiceMailbox.Clear(); continue; }
		if ( !haveNow ) {
			now = uint32_t( Sys_Milliseconds() );
			haveNow = true;
		}
		byte frames[oq4voice::MaxBatch], buffer[oq4voice::MaxBatch + 5];
		const int length = client.voiceMailbox.Take( frames, now, maxVoiceBytes );
		// Snapshots have already had their turn. A maximum 20 ms rate burst
		// permits media beside this frame's snapshot, never ahead of it.
		if ( !length || !client.channel.CanSendUnfragmented( serverTime, length + 5, 20 ) ) continue;
		idBitMsg msg;
		msg.Init( buffer, sizeof( buffer ) );
		msg.WriteLong( gameInitId );
		msg.WriteByte( SERVER_UNRELIABLE_MESSAGE_VOICE );
		msg.WriteData( frames, length );
		client.channel.SendMessage( serverPort, serverTime, msg );
	}
}

/*
==================
idAsyncServer::SendPingToClient
==================
*/
bool idAsyncServer::SendPingToClient( int clientNum ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	serverClient_t &client = clients[clientNum];

	if ( client.lastPingTime > realTime ) {
		client.lastPingTime = realTime;
	}

	if ( realTime - client.lastPingTime < PING_RESEND_TIME ) {
		return false;
	}

	if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
		common->Printf( "pinging client %d: gameInitId = %d, gameFrame = %d, gameTime = %d\n", clientNum, gameInitId, gameFrame, gameTime );
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( gameInitId );
	msg.WriteByte( SERVER_UNRELIABLE_MESSAGE_PING );
	msg.WriteLong( realTime );

	client.channel.SendMessage( serverPort, serverTime, msg );

	client.lastPingTime = realTime;

	return true;
}

/*
==================
idAsyncServer::SendGameInitToClient
==================
*/
void idAsyncServer::SendGameInitToClient( int clientNum ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( idAsyncNetwork::verbose.GetInteger() ) {
		common->Printf( "sending gameinit to client %d: gameInitId = %d, gameFrame = %d, gameTime = %d\n", clientNum, gameInitId, gameFrame, gameTime );
	}

	serverClient_t &client = clients[clientNum];

	// clear the unsent fragments. might flood winsock but that's ok
	while( client.channel.UnsentFragmentsLeft() ) {
		client.channel.SendNextFragment( serverPort, serverTime );
	}			

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( gameInitId );
	msg.WriteByte( SERVER_UNRELIABLE_MESSAGE_GAMEINIT );
	msg.WriteLong( gameFrame );
	msg.WriteLong( gameTime );
	msg.WriteDeltaDict( sessLocal.mapSpawnData.serverInfo, NULL );
	client.gameInitSequence = client.channel.SendMessage( serverPort, serverTime, msg );
	client.lastGameInitTime = serverTime;
}

/*
==================
idAsyncServer::SendSnapshotToClient
==================
*/
bool idAsyncServer::SendSnapshotToClient( int clientNum ) {
	int			i, j, index, numUsercmds;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	usercmd_t *	last;
	// openQ4: the game fills this dword-packed - one bit per client, ( n >> 5 ) / ( n & 31 ) -
	// and only writes ( numPVSClients + 31 ) >> 5 dwords.  It used to be sized and read as if
	// it were byte-packed, so clients 8 and up were gated on dwords the game never touched.
	dword		clientInPVS[( MAX_ASYNC_CLIENTS + 31 ) >> 5];

	serverClient_t &client = clients[clientNum];

	// openQ4: paced in game frames (AsyncServer_SnapshotFrameInterval). A frame number
	// from before a restart reads as due.
	const int framesSinceSnapshot = gameFrame - client.lastSnapshotGameFrame;
	if ( framesSinceSnapshot >= 0 && framesSinceSnapshot < AsyncServer_SnapshotFrameInterval() ) {
		return false;
	}

	if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
		common->Printf( "sending snapshot to client %d: gameInitId = %d, gameFrame = %d, gameTime = %d\n", clientNum, gameInitId, gameFrame, gameTime );
	}

	// openQ4: building a snapshot is destructive - game->ServerWriteSnapshot below
	// serialises this client's queued unreliable messages (hitscans, effects) and
	// then clears the queue, and it advances the client's delta baseline.  If the
	// pending reliable backlog has already eaten the packet budget, the channel
	// refuses the send and all of that is thrown away silently.  Find out first,
	// and leave the queue alone so the batch rides the next snapshot instead.
	if ( client.channel.GetMaxSendMessageSize() < MIN_SNAPSHOT_SEND_SIZE ) {
		if ( idAsyncNetwork::verbose.GetInteger() ) {
			common->Printf( "client %d: reliable backlog leaves no room for a snapshot, deferring\n", clientNum );
		}
		return false;
	}

	// How far the client is ahead of the server minus the packet delay. The
	// client-reported time is untrusted, so keep every intermediate widened.
	const std::int64_t clientAheadTime = static_cast<std::int64_t>( client.gameTime ) -
		static_cast<std::int64_t>( gameTime ) - static_cast<std::int64_t>( gameTimeResidual );
	client.clientAheadTime = clientAheadTime < idMath::INT_MIN ? idMath::INT_MIN :
		( clientAheadTime > idMath::INT_MAX ? idMath::INT_MAX : static_cast<int>( clientAheadTime ) );

	// write the snapshot
	msg.Init( msgBuf, sizeof( msgBuf ) );
	// openQ4: a snapshot carries the game's whole queued unreliable batch as well
	// as every entity state, and idBitMsg's default answer to running out of room
	// is common->FatalError - so the busiest moment of a match could take the
	// server down outright.  Let it overflow, then find out below and drop that one
	// snapshot instead.  The overflow itself is reported by CheckOverflow.
	msg.SetAllowOverflow( true );
	msg.WriteLong( gameInitId );
	msg.WriteByte( SERVER_UNRELIABLE_MESSAGE_SNAPSHOT );
	msg.WriteLong( client.snapshotSequence );
	msg.WriteLong( gameFrame );
	msg.WriteLong( gameTime );
	msg.WriteByte( idMath::ClampChar( client.numDuplicatedUsercmds ) );
	msg.WriteShort( idMath::ClampShort( client.clientAheadTime ) );
	// openQ4: how early this client's commands arrived (commandSlack), protocol 2.42
	msg.WriteShort( client.commandSlack );
	client.commandSlack = COMMAND_SLACK_NONE;

	// write the game snapshot
	// openQ4: the game only fills the dwords it needs, so start from a known state rather
	// than whatever happened to be on the stack.  lastSnapshotGameFrame used to be a
	// literal 0, which made every "did this happen since your last snapshot" test in the
	// game true forever - the hit confirm bit latched on and the client retriggered the
	// hit feedback on every single snapshot for the rest of the life.
	memset( clientInPVS, 0, sizeof( clientInPVS ) );
	game->ServerWriteSnapshot( clientNum, client.snapshotSequence, msg, clientInPVS, MAX_ASYNC_CLIENTS, client.lastSnapshotGameFrame );

	// write the latest user commands from the other clients in the PVS to the snapshot
	for ( last = NULL, i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];

		if ( client.clientState == SCS_FREE || i == clientNum ) {
			continue;
		}

		// if the client is not in the PVS
		if ( !( clientInPVS[i >> 5] & ( 1u << ( i & 31 ) ) ) ) {
			continue;
		}

		int maxRelay = idMath::ClampInt( 1, MAX_USERCMD_RELAY, idAsyncNetwork::serverMaxUsercmdRelay.GetInteger() );

		// Max( 1, to always send at least one cmd, which we know we have because we call DuplicateUsercmds in RunFrame
		numUsercmds = Max( 1, Min( client.gameFrame, gameFrame + maxRelay ) - gameFrame );
		msg.WriteByte( i );
		msg.WriteByte( numUsercmds );
		for ( j = 0; j < numUsercmds; j++ ) {
			index = ( gameFrame + j ) & ( MAX_USERCMD_BACKUP - 1 );
			idAsyncNetwork::WriteUserCmdDelta( msg, userCmds[index][i], last );
			last = &userCmds[index][i];
		}
	}
	msg.WriteByte( MAX_ASYNC_CLIENTS );

	// openQ4: an overflowed idBitMsg has already rewound its own write cursor, so
	// what is in the buffer is a mixture of the head and the tail of the snapshot.
	// Sending it would hand the client an undecodable snapshot and disconnect it.
	if ( msg.IsOverflowed() ) {
		common->DWarning( "client %d: snapshot %d overflowed the message buffer and was dropped",
						  clientNum, client.snapshotSequence );
		client.lastSnapshotTime = serverTime;
		client.lastSnapshotGameFrame = gameFrame;
		client.snapshotSequence++;
		client.numDuplicatedUsercmds = 0;
		return true;
	}

	// openQ4: a refused send used to look exactly like a successful one.  The
	// snapshot and its unreliable batch are gone either way at this point, but say
	// so rather than leaving a client quietly starved of entity and effect updates.
	if ( client.channel.SendMessage( serverPort, serverTime, msg ) == -1 ) {
		common->DWarning( "client %d: snapshot %d dropped, %d bytes did not fit the channel",
						  clientNum, client.snapshotSequence, msg.GetSize() );
	} else {
		client.statsSnapshotsSent++;
		client.statsSnapshotBytes += msg.GetSize();
	}

	client.lastSnapshotTime = serverTime;
	client.lastSnapshotGameFrame = gameFrame;
	client.snapshotSequence++;
	client.numDuplicatedUsercmds = 0;

	return true;
}

/*
==================
idAsyncServer::ProcessUnreliableClientMessage
==================
*/
void idAsyncServer::ProcessUnreliableClientMessage( int clientNum, const idBitMsg &msg ) {
	int i, id, acknowledgeSequence, clientGameInitId, clientGameFrame, numUsercmds, index;
	usercmd_t *last;

	serverClient_t &client = clients[clientNum];

	if ( client.clientState == SCS_ZOMBIE ) {
		return;
	}
	if ( msg.GetRemainingReadBits() < 64 ) {
		DropClient( clientNum, "#str_07138" );
		return;
	}

	acknowledgeSequence = msg.ReadLong();
	clientGameInitId = msg.ReadLong();

	// while loading a map the client may send empty messages to keep the connection alive
	if ( clientGameInitId == GAME_INIT_ID_MAP_LOAD ) {
		if ( idAsyncNetwork::verbose.GetInteger() ) {			
			common->Printf( "ignore unreliable msg from client %d, gameInitId == ID_MAP_LOAD\n", clientNum );
		}
		return;
	}

	// check if the client is in the right game
	if ( clientGameInitId != gameInitId ) {
		if ( acknowledgeSequence > client.gameInitSequence ) {
			// openQ4: a map change puts every client back to SCS_CONNECTED before it
			// sends the new game-init, so a client the game already holds never
			// reports another game. One that did was set back to SCS_CONNECTED here,
			// and its next ordinary packet began it again: ServerClientBegin spawned
			// a second player over the first, which stayed in the world thinking on
			// the same commands, once for every repeat.
			if ( client.clientState == SCS_INGAME || client.gameBegun ) {
				common->Printf( "client %d reports another game while in this one\n", clientNum );
				DropClient( clientNum, "#str_07138" );
				return;
			}
			// the acknowledgement is the client's word, so pace the resends
			if ( serverTime >= client.lastGameInitTime && serverTime - client.lastGameInitTime < GAME_INIT_RESEND_TIME ) {
				return;
			}

			// the client is connected but not in the right game
			client.clientState = SCS_CONNECTED;

			// send game init to client
			SendGameInitToClient( clientNum );

			// openQ4: a client still waiting for the server info its deferred
			// connect reply left out lost that game-init message. It passed the
			// pure checks before connecting, so it only needs the message again.
			if ( client.deferredServerInfo ) {
				return;
			}

			if ( sessLocal.mapSpawnData.serverInfo.GetBool( "si_pure" ) ) {
				client.clientState = SCS_PUREWAIT;
				if ( !SendReliablePureToClient( clientNum ) ) {
					DropClient( clientNum, "#str_04337" );
					return;
				}
			}
		} else if ( idAsyncNetwork::verbose.GetInteger() ) {
			common->Printf( "ignore unreliable msg from client %d, wrong gameInit, old sequence\n", clientNum );
		}
		return;
	}
	if ( msg.GetRemainingReadBits() < 32 + 8 ) {
		DropClient( clientNum, "#str_07138" );
		return;
	}

	client.acknowledgeSnapshotSequence = msg.ReadLong();

	if ( client.clientState == SCS_CONNECTED ) {

		// openQ4: the game begins a client once for each connect (see the wrong-game
		// branch above; a pure message from a client in the game led here as well)
		if ( client.gameBegun ) {
			common->Printf( "client %d asks to enter a game it is already in\n", clientNum );
			DropClient( clientNum, "#str_07138" );
			return;
		}

		// the client is in the right game
		client.clientState = SCS_INGAME;
		client.deferredServerInfo = false;

		// send the user info of other clients
		// openQ4: all of it went into the reliable queue in this frame. Thirty-one
		// user infos near the 2 KiB limit are four times the 16 KiB queue, and an
		// overflow drops the joiner. What the queue can take goes now; the rest
		// follows as acknowledgements free room (RunFrame), each copy current
		// when it leaves.
		client.pendingUserInfo = 0;
		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			if ( clients[i].clientState >= SCS_CONNECTED && i != clientNum ) {
				client.pendingUserInfo |= 1u << i;
			}
		}
		SendPendingUserInfo( clientNum, JOIN_USERINFO_RESERVE_BYTES );

		// send synchronized cvars to client
		SendSyncedCvarsToClient( clientNum, sessLocal.mapSpawnData.syncedCVars );

		SendEnterGameToClient( clientNum );

		// openQ4: any of the sends above drops the client when its reliable queue
		// overflows, and the game was then told to begin a player it had just been
		// told to disconnect; that player stayed until the slot was used again.
		if ( client.clientState != SCS_INGAME ) {
			return;
		}

		// get the client running in the game
		client.gameBegun = true;
		game->ServerClientBegin( clientNum, false, NULL );

		// write any reliable messages to initialize the client game state
		game->ServerWriteInitialReliableMessages( clientNum );
	} else if ( client.clientState == SCS_INGAME ) {

		// apply the last snapshot the client received
		if ( game->ServerApplySnapshot( clientNum, client.acknowledgeSnapshotSequence ) ) {
			SendApplySnapshotToClient( clientNum, client.acknowledgeSnapshotSequence );
		}
	}

	// process the unreliable message
	id = msg.ReadByte();
	switch( id ) {
		case CLIENT_UNRELIABLE_MESSAGE_VOICE: {
			if ( client.clientState == SCS_INGAME && msg.GetRemainingData() > 0 && msg.GetRemainingData() <= 384 ) {
				game->ServerReceiveVoice( clientNum, msg );
			}
			break;
		}
		case CLIENT_UNRELIABLE_MESSAGE_EMPTY: {
			if ( idAsyncNetwork::verbose.GetInteger() ) {
				common->Printf( "received empty message for client %d\n", clientNum );
			}
			break;
		}
		case CLIENT_UNRELIABLE_MESSAGE_PINGRESPONSE: {
			if ( msg.GetRemainingReadBits() < 32 ) {
				DropClient( clientNum, "#str_07138" );
				return;
			}
			const int echoedPingTime = msg.ReadLong();
			if ( echoedPingTime != client.lastPingTime ) {
				break;
			}
			client.clientPing = static_cast<int>( Min( AsyncServer_Elapsed( realTime, echoedPingTime ), 32767u ) );
			break;
		}
		case CLIENT_UNRELIABLE_MESSAGE_USERCMD: {

			if ( msg.GetRemainingReadBits() < 16 + 32 + 8 ) {
				DropClient( clientNum, "#str_07138" );
				return;
			}
			client.clientPrediction = msg.ReadShort();

			// read user commands
			clientGameFrame = msg.ReadLong();
			numUsercmds = msg.ReadByte();
			if ( numUsercmds < 1 || numUsercmds > MAX_USERCMD_PACKET_COMMANDS ||
				 clientGameFrame < numUsercmds - 1 ) {
				DropClient( clientNum, "#str_07138" );
				return;
			}
			if ( static_cast<int64>( clientGameFrame ) > static_cast<int64>( gameFrame ) + MAX_USERCMD_BACKUP ) {
				// A synchronous world reset can stall the server while a remote
				// client keeps predicting. Ignore commands outside our ring window;
				// the next snapshot resynchronizes the client without a disconnect.
				// Never decode them into the authoritative command history.
				return;
			}

			const int firstClientGameFrame = clientGameFrame - numUsercmds + 1;
			if ( static_cast<int64>( firstClientGameFrame ) <= static_cast<int64>( gameFrame ) - MAX_USERCMD_BACKUP ) {
				// Reject ancient usercmd packets older than the ring history so they
				// cannot alias current/future slots or rewind client.gameFrame.
				return;
			}
			last = NULL;
			for ( int commandIndex = 0; commandIndex < numUsercmds; commandIndex++ ) {
				i = firstClientGameFrame + commandIndex;
				index = i & ( MAX_USERCMD_BACKUP - 1 );
				if ( !idAsyncNetwork::ReadUserCmdDelta( msg, userCmds[index][clientNum], last ) ) {
					DropClient( clientNum, "#str_07138" );
					return;
				}
				userCmds[index][clientNum].gameFrame = i;
				// openQ4: gameTime is authored by the client and reaches the game unchecked, where
				// anything that measures a command's age against the server clock becomes a dial
				// the client can turn.  An honest client sends exactly this value, so overwriting
				// it costs nothing and closes the hole permanently.  Staleness detection is
				// unaffected: a slot that was never received still holds a stamp from a whole
				// backup window ago.
				userCmds[index][clientNum].gameTime = i * common->GetUserCmdMSec();
				userCmds[index][clientNum].duplicateCount = 0;
				if ( idAsyncNetwork::UsercmdInputChanged( userCmds[( i - 1 ) & ( MAX_USERCMD_BACKUP - 1 )][clientNum], userCmds[index][clientNum] ) ) {
					client.lastInputTime = serverTime;
				}
				last = &userCmds[index][clientNum];
			}

			if ( last ) {
				client.gameFrame = last->gameFrame;
				client.gameTime = last->gameTime;

				// openQ4: how long before the server needs it the newest command arrived,
				// in milliseconds, at the moment it arrived; the least since the last
				// snapshot goes out with the next one. clientAheadTime above is taken when
				// a snapshot is built, right after a game frame on a dedicated server, so
				// it only ever reads whole frames, and the client holds two frames of cover
				// against that (PredictionMargin.h). This is the figure a client needs to
				// hold less; nothing steers by it yet.
				const std::int64_t slack = static_cast<std::int64_t>( client.gameTime ) -
					static_cast<std::int64_t>( gameTime ) - static_cast<std::int64_t>( gameTimeResidual );
				const int clamped = slack < -COMMAND_SLACK_LIMIT ? -COMMAND_SLACK_LIMIT :
					( slack > COMMAND_SLACK_LIMIT ? COMMAND_SLACK_LIMIT : static_cast<int>( slack ) );
				if ( client.commandSlack == COMMAND_SLACK_NONE || clamped < client.commandSlack ) {
					client.commandSlack = clamped;
				}
			}

			if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
				common->Printf( "received user command for client %d, gameInitId = %d, gameFrame, %d gameTime %d\n", clientNum, clientGameInitId, client.gameFrame, client.gameTime );
			}
			break;
		}
		default: {
			if ( idAsyncNetwork::verbose.GetBool() ) {
				common->Printf( "unknown unreliable message %d from client %d\n", id, clientNum );
			}
			NoteMalformedPacket( clientNum );
			break;
		}
	}
}

/*
==================
idAsyncServer::ProcessReliableClientMessages
==================
*/
void idAsyncServer::ProcessReliableClientMessages( int clientNum ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	byte		id;

	serverClient_t &client = clients[clientNum];

	msg.Init( msgBuf, sizeof( msgBuf ) );

	// openQ4: stop once the client has been dropped. A disconnect, a failed pure
	// check or the game kicking the sender left the rest of the packet's
	// reliable messages running against the dead slot: a trailing pure message
	// put the zombie back to SCS_CONNECTED, so the same packet's unreliable part began
	// a client the game had just disconnected, and trailing user info was
	// broadcast for it.
	while ( client.clientState > SCS_ZOMBIE && client.channel.GetReliableMessage( msg ) ) {
		id = msg.ReadByte();
		if ( msg.IsReadOverflowed() ) {
			DropClient( clientNum, "#str_07138" );
			return;
		}
		switch( id ) {
			case CLIENT_RELIABLE_MESSAGE_CLIENTINFO: {
				idDict info;
				msg.ReadDeltaDict( info, &sessLocal.mapSpawnData.userInfo[clientNum] );
				if ( msg.IsReadOverflowed() ) {
					DropClient( clientNum, "#str_07138" );
					return;
				}
				if ( !AsyncServer_UserInfoWithinLimits( info ) ) {
					common->Printf( "client %d sent oversized user info (%d keys)\n", clientNum, info.GetNumKeyVals() );
					DropClient( clientNum, "#str_07138" );
					return;
				}
				// openQ4: see CLIENT_USERINFO_BUDGET_BYTES
				{
					const int elapsed = idMath::ClampInt( 0, 60000, serverTime - client.userInfoBudgetTime );
					client.userInfoBudgetTime = serverTime;
					client.userInfoBudget = Min( CLIENT_USERINFO_BUDGET_BYTES,
						client.userInfoBudget + elapsed * CLIENT_USERINFO_BUDGET_RATE / 1000 );
					client.userInfoBudget -= msg.GetSize();
					if ( client.userInfoBudget < 0 ) {
						common->Printf( "client %d changes its user info too fast\n", clientNum );
						DropClient( clientNum, "#str_07138" );
						return;
					}
				}
				SendUserInfoBroadcast( clientNum, info );
				break;
			}
			case CLIENT_RELIABLE_MESSAGE_PRINT: {
				// openQ4: no client sends this. It printed whatever a client supplied to
				// the server console and log, about two thousand lines a packet.
				break;
			}
			case CLIENT_RELIABLE_MESSAGE_DISCONNECT: {
				DropClient( clientNum, "#str_07138" );
				break;
			}
			case CLIENT_RELIABLE_MESSAGE_PURE: {
				// we get this message once the client has successfully updated it's pure list
				ProcessReliablePure( clientNum, msg );
				break;
			}
			default: {
				// openQ4: see CLIENT_GAME_MESSAGE_BURST
				{
					const int elapsed = idMath::ClampInt( 0, 60000, serverTime - client.gameMessageBudgetTime );
					const int earned = elapsed * CLIENT_GAME_MESSAGE_RATE / 1000;
					if ( earned > 0 ) {
						client.gameMessageBudgetTime = serverTime;
						client.gameMessageBudget = Min( CLIENT_GAME_MESSAGE_BURST, client.gameMessageBudget + earned );
					}
					if ( client.gameMessageBudget <= 0 ) {
						if ( ( client.gameMessagesDiscarded++ & 1023 ) == 0 ) {
							common->Printf( "client %d sends reliable game messages too fast; discarding them\n", clientNum );
						}
						break;
					}
					client.gameMessageBudget--;
				}
				// pass reliable message on to game code
				game->ServerProcessReliableMessage( clientNum, msg );
				break;
			}
		}
	}
}

/*
==================
idAsyncServer::ProcessAuthMessage
==================
*/
void idAsyncServer::ProcessAuthMessage( const idBitMsg &msg ) {
	netadr_t		client_from;
	char			client_guid[ 12 ], string[ MAX_STRING_CHARS ];
	int				i, clientId;
	authReply_t		reply;
	authReplyMsg_t	replyMsg = AUTH_REPLY_WAITING;
	idStr			replyPrintMsg;
	
	reply = (authReply_t)msg.ReadByte();
	if ( reply <= 0 || reply >= AUTH_MAXSTATES ) {
		common->DPrintf( "auth: invalid reply %d\n", reply );
		return;
	}
	clientId = msg.ReadShort( );
	msg.ReadNetadr( &client_from );
	msg.ReadString( client_guid, sizeof( client_guid ) );
	if ( reply != AUTH_OK ) {		
		replyMsg = (authReplyMsg_t)msg.ReadByte();
		if ( replyMsg <= 0 || replyMsg >= AUTH_REPLY_MAXSTATES ) {
			common->DPrintf( "auth: invalid reply msg %d\n", replyMsg );
			return;
		}
		if ( replyMsg == AUTH_REPLY_PRINT ) {
			msg.ReadString( string, MAX_STRING_CHARS );
			replyPrintMsg = string;
		}
	}
	if ( msg.IsReadOverflowed() ) {
		common->DPrintf( "auth: truncated auth message\n" );
		return;
	}

	lastAuthTime = serverTime;

	// no message parsing below
	
	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		if ( challenges[ i ].valid && !challenges[i].connected &&
			challenges[ i ].clientId == clientId ) {
			// return if something is wrong
			// break if we have found a valid auth
			if ( !strlen( challenges[ i ].guid ) ) {
				common->DPrintf( "auth: client %s has no guid yet\n", Sys_NetAdrToString( challenges[ i ].address ) );
				return;
			}
			if ( idStr::Cmp( challenges[ i ].guid, client_guid ) ) {
				common->DPrintf( "auth: client %s %s not matched, auth server says guid %s\n", Sys_NetAdrToString( challenges[ i ].address ), challenges[i].guid, client_guid );
				return;
			}
			if ( !Sys_CompareNetAdrBase( client_from, challenges[i].address ) ) {
				// let auth work when server and master don't see the same IP
				common->DPrintf( "auth: matched guid '%s' for != IPs %s and %s\n", client_guid, Sys_NetAdrToString( client_from ), Sys_NetAdrToString( challenges[i].address ) );
			}
			break;
		}
	}
	if ( i >= MAX_CHALLENGES ) {
		common->DPrintf( "auth: failed client lookup %s %s\n", Sys_NetAdrToString( client_from ), client_guid );
		return;
	}

	if ( challenges[ i ].authState != CDK_WAIT ) {
		common->DWarning( "auth: challenge for %s has authState %d instead of CDK_WAIT", Sys_NetAdrToString( challenges[ i ].address ), challenges[ i ].authState );
		return;
	}
	
	idStr::snPrintf( challenges[ i ].guid, sizeof( challenges[ i ].guid ), "%s", client_guid );
	if ( reply == AUTH_OK ) {
		challenges[ i ].authState = CDK_OK;
		common->Printf( "client %s %s is authed\n", Sys_NetAdrToString( client_from ), client_guid );
	} else {
		const char *msg;
		if ( replyMsg != AUTH_REPLY_PRINT ) {
			msg = authReplyMsg[ replyMsg ];
		} else {
			msg = replyPrintMsg.c_str();
		}
		// maybe localize it
		const char *l_msg = common->GetLanguageDict()->GetString( msg );
		common->DPrintf( "auth: client %s %s - %s %s\n", Sys_NetAdrToString( client_from ), client_guid, authReplyStr[ reply ], l_msg );
		challenges[ i ].authReply = reply;
		challenges[ i ].authReplyMsg = replyMsg;
		challenges[ i ].authReplyPrint = replyPrintMsg;
	}
}

/*
==================
idAsyncServer::AllowConnectionlessResponse

Bound the two unauthenticated replies that can amplify a spoofed UDP request.
LAN browser traffic gets enough per-source headroom to probe every legacy
server port in one pass, while the global budget also limits distributed
reflection traffic.
==================
*/
bool idAsyncServer::AllowConnectionlessResponse( const netadr_t from, bool infoResponse ) {
	if ( AsyncServer_Elapsed( serverTime, oobWindowStart ) >= OOB_RATE_WINDOW_MSEC ) {
		oobWindowStart = serverTime;
		oobInfoResponses = 0;
		oobChallengeResponses = 0;
	}

	int slot = -1;
	int oldest = 0;
	std::uint32_t oldestAge = 0;
	for ( int index = 0; index < MAX_OOB_RATE_LIMITS; ++index ) {
		if ( oobRateLimits[ index ].active &&
			AsyncServer_SameRateSource( from, oobRateLimits[ index ].address ) ) {
			slot = index;
			break;
		}
		if ( !oobRateLimits[ index ].active ) {
			oldest = index;
			oldestAge = static_cast<std::uint32_t>( -1 );
		} else {
			const std::uint32_t age = AsyncServer_Elapsed( serverTime,
				oobRateLimits[ index ].windowStart );
			if ( oldestAge != static_cast<std::uint32_t>( -1 ) && age > oldestAge ) {
				oldest = index;
				oldestAge = age;
			}
		}
	}
	if ( slot < 0 ) {
		slot = oldest;
		memset( &oobRateLimits[ slot ], 0, sizeof( oobRateLimits[ slot ] ) );
		oobRateLimits[ slot ].active = true;
		oobRateLimits[ slot ].address = from;
		oobRateLimits[ slot ].windowStart = serverTime;
	}

	oobRateLimit_t &source = oobRateLimits[ slot ];
	if ( AsyncServer_Elapsed( serverTime, source.windowStart ) >= OOB_RATE_WINDOW_MSEC ) {
		source.windowStart = serverTime;
		source.infoResponses = 0;
		source.challengeResponses = 0;
	}

	if ( infoResponse ) {
		const int sourceLimit = Sys_IsLANAddress( from ) ? OOB_INFO_MAX_PER_SOURCE * 2 : OOB_INFO_MAX_PER_SOURCE;
		if ( source.infoResponses >= sourceLimit || oobInfoResponses >= OOB_INFO_MAX_GLOBAL ) {
			return false;
		}
		source.infoResponses++;
		oobInfoResponses++;
	} else {
		if ( source.challengeResponses >= OOB_CHALLENGE_MAX_PER_SOURCE ||
			oobChallengeResponses >= OOB_CHALLENGE_MAX_GLOBAL ) {
			return false;
		}
		source.challengeResponses++;
		oobChallengeResponses++;
	}
	return true;
}

/*
==================
idAsyncServer::ClearRconSecurityState
==================
*/
void idAsyncServer::ClearRconSecurityState( bool clearRateLimits ) {
	idCrypto::SecureZero( rcon2Challenges, sizeof( rcon2Challenges ) );
	idCrypto::SecureZero( rcon2Salt, sizeof( rcon2Salt ) );
	idCrypto::SecureZero( rcon2Verifier, sizeof( rcon2Verifier ) );
	rcon2VerifierInitialized = false;
	rcon2VerifierValid = false;
	if ( clearRateLimits ) {
		idCrypto::SecureZero( rconRateLimits, sizeof( rconRateLimits ) );
	}
}

/*
==================
idAsyncServer::RefreshRcon2Verifier

The expensive password KDF runs once per configured password, never once per
untrusted request. Changing the password invalidates every outstanding proof.
==================
*/
bool idAsyncServer::RefreshRcon2Verifier( void ) {
	if ( rcon2VerifierInitialized && !idAsyncNetwork::serverRemoteConsolePassword.IsModified() ) {
		return rcon2VerifierValid;
	}

	idCrypto::SecureZero( rcon2Challenges, sizeof( rcon2Challenges ) );
	idCrypto::SecureZero( rcon2Salt, sizeof( rcon2Salt ) );
	idCrypto::SecureZero( rcon2Verifier, sizeof( rcon2Verifier ) );
	rcon2VerifierInitialized = true;
	rcon2VerifierValid = false;
	idAsyncNetwork::serverRemoteConsolePassword.ClearModified();

	const char *password = idAsyncNetwork::serverRemoteConsolePassword.GetString();
	const size_t passwordBytes = strlen( password );
	if ( passwordBytes == 0 ) {
		return false;
	}
	if ( passwordBytes < idRcon2::MIN_PASSWORD_BYTES ) {
		common->Warning( "rcon2 is disabled: net_serverRemoteConsolePassword must contain at least %u bytes",
			static_cast<unsigned int>( idRcon2::MIN_PASSWORD_BYTES ) );
		return false;
	}
	if ( !Sys_GetSecureRandomBytes( rcon2Salt, sizeof( rcon2Salt ) ) ) {
		common->Warning( "rcon2 is disabled: OS secure random is unavailable" );
		return false;
	}
	if ( !idRcon2::DeriveVerifier( password, rcon2Salt, rcon2Verifier ) ) {
		idCrypto::SecureZero( rcon2Salt, sizeof( rcon2Salt ) );
		common->Warning( "rcon2 verifier derivation failed" );
		return false;
	}
	rcon2VerifierValid = true;
	return true;
}

/*
==================
idAsyncServer::RconLimitIsPenalised
==================
*/
bool idAsyncServer::RconLimitIsPenalised( const rconRateLimit_t &limit ) const {
	if ( limit.blockedUntil != 0 && AsyncServer_TimeBefore( serverTime, limit.blockedUntil ) ) {
		return true;
	}
	return limit.failureCount > 0 &&
		AsyncServer_Elapsed( serverTime, limit.failureWindowStart ) < RCON2_FAILURE_WINDOW_MSEC;
}

/*
==================
idAsyncServer::RconRateSlot

openQ4: the source's rate entry, made when allocate is set. An entry holding
failures or a lockout is never handed to another source. Evicting one between a
challenge and its proof, by asking for challenges from enough other sources,
meant failed proofs were never counted. When every entry carries failures, a new
source is refused (-1) until one of them runs out.
==================
*/
int idAsyncServer::RconRateSlot( const netadr_t from, bool allocate ) {
	int victim = -1;
	bool victimFree = false;
	std::uint32_t victimAge = 0;
	for ( int index = 0; index < MAX_RCON_RATE_LIMITS; ++index ) {
		const rconRateLimit_t &limit = rconRateLimits[ index ];
		if ( limit.active && AsyncServer_SameRateSource( from, limit.address ) ) {
			return index;
		}
		if ( victimFree ) {
			continue;
		}
		if ( !limit.active ) {
			victim = index;
			victimFree = true;
			continue;
		}
		if ( RconLimitIsPenalised( limit ) ) {
			continue;
		}
		const std::uint32_t age = AsyncServer_Elapsed( serverTime, limit.lastChallengeTime );
		if ( victim < 0 || age > victimAge ) {
			victim = index;
			victimAge = age;
		}
	}
	if ( !allocate || victim < 0 ) {
		return -1;
	}
	rconRateLimit_t &limit = rconRateLimits[ victim ];
	memset( &limit, 0, sizeof( limit ) );
	limit.active = true;
	limit.address = from;
	limit.challengeWindowStart = serverTime;
	limit.lastChallengeTime = serverTime;
	limit.failureWindowStart = serverTime;
	return victim;
}

/*
==================
idAsyncServer::AllowRconChallenge
==================
*/
bool idAsyncServer::AllowRconChallenge( const netadr_t from ) {
	const int slot = RconRateSlot( from, true );
	if ( slot < 0 ) {
		return false;
	}

	rconRateLimit_t &limit = rconRateLimits[ slot ];
	if ( limit.blockedUntil != 0 ) {
		if ( AsyncServer_TimeBefore( serverTime, limit.blockedUntil ) ) {
			return false;
		}
		limit.blockedUntil = 0;
	}
	if ( limit.challengeCount > 0 &&
		AsyncServer_Elapsed( serverTime, limit.lastChallengeTime ) < RCON2_RESEND_MIN_MSEC ) {
		return false;
	}
	if ( AsyncServer_Elapsed( serverTime, limit.challengeWindowStart ) >= RCON2_RATE_WINDOW_MSEC ) {
		limit.challengeWindowStart = serverTime;
		limit.challengeCount = 0;
	}
	if ( limit.challengeCount >= RCON2_RATE_MAX_CHALLENGES ) {
		return false;
	}
	limit.lastChallengeTime = serverTime;
	limit.challengeCount++;
	return true;
}

bool idAsyncServer::AllowRconProofAttempt( const netadr_t from ) {
	// A proof whose failure could not be counted is not tried.
	const int slot = RconRateSlot( from, true );
	if ( slot < 0 ) {
		return false;
	}
	rconRateLimit_t &limit = rconRateLimits[ slot ];
	if ( limit.blockedUntil == 0 ) {
		return true;
	}
	if ( AsyncServer_TimeBefore( serverTime, limit.blockedUntil ) ) {
		return false;
	}
	limit.blockedUntil = 0;
	return true;
}

void idAsyncServer::RecordRconFailure( const netadr_t from ) {
	const int slot = RconRateSlot( from, true );
	if ( slot < 0 ) {
		return;
	}
	rconRateLimit_t &limit = rconRateLimits[ slot ];
	if ( AsyncServer_Elapsed( serverTime, limit.failureWindowStart ) >= RCON2_FAILURE_WINDOW_MSEC ) {
		limit.failureWindowStart = serverTime;
		limit.failureCount = 0;
	}
	limit.failureCount++;
	if ( limit.failureCount >= RCON2_FAILURE_MAX_ATTEMPTS ) {
		limit.blockedUntil = static_cast<int>( static_cast<std::uint32_t>( serverTime ) +
			static_cast<std::uint32_t>( RCON2_FAILURE_BLOCK_MSEC ) );
		for ( int challengeIndex = 0; challengeIndex < MAX_RCON2_CHALLENGES; ++challengeIndex ) {
			if ( rcon2Challenges[ challengeIndex ].active &&
				AsyncServer_SameRateSource( from, rcon2Challenges[ challengeIndex ].address ) ) {
				idCrypto::SecureZero( &rcon2Challenges[ challengeIndex ],
					sizeof( rcon2Challenges[ challengeIndex ] ) );
			}
		}
	}
}

/*
==================
idAsyncServer::ProcessChallengeMessage
==================
*/
void idAsyncServer::ProcessChallengeMessage( const netadr_t from, const idBitMsg &msg ) {
	int			i, clientId, oldest;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	// A retail client would only be refused for its protocol at the connect
	// step, and it never gets there: without an answer to its challenge it
	// waits until the player gives up. Its challenge layout already identifies
	// it, so refuse it now with the print it shows in its connect dialog.
	if ( msg.GetRemainingData() == RETAIL_CHALLENGE_REQUEST_BYTES ) {
		if ( AllowConnectionlessResponse( from, false ) ) {
			common->DPrintf( "challenge from %s has the Quake 4 1.4.x layout; refusing its protocol\n", Sys_NetAdrToString( from ) );
			PrintOOB( from, SERVER_PRINT_BADPROTOCOL, va( "server uses protocol %d.%d\n", ASYNC_PROTOCOL_MAJOR, ASYNC_PROTOCOL_MINOR ) );
		}
		return;
	}
	if ( msg.GetRemainingData() != 4 ) {
		return;
	}
	clientId = msg.ReadLong();

	oldest = 0;
	bool foundFree = false;
	std::uint32_t oldestAge = 0;

	// see if we already have a challenge for this ip
	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		if ( challenges[ i ].valid &&
			AsyncServer_Elapsed( serverTime, challenges[ i ].time ) > CONNECTION_CHALLENGE_TIMEOUT_MSEC ) {
			AsyncServer_ClearChallenge( challenges[ i ] );
		}
		if ( challenges[i].valid && !challenges[i].connected &&
			AsyncServer_SameEndpoint( from, challenges[i].address ) &&
			clientId == challenges[i].clientId ) {
			break;
		}
		if ( !challenges[ i ].valid ) {
			if ( !foundFree ) {
				oldest = i;
				foundFree = true;
			}
		} else if ( !foundFree ) {
			const std::uint32_t age = AsyncServer_Elapsed( serverTime, challenges[ i ].time );
			if ( age > oldestAge ) {
				oldestAge = age;
				oldest = i;
			}
		}
	}

	if ( !AllowConnectionlessResponse( from, false ) ) {
		return;
	}

	if ( i >= MAX_CHALLENGES ) {
		// this is the first time this client has asked for a challenge
		i = oldest;
		std::uint32_t secureChallenge = 0;
		if ( !Sys_GetSecureRandomBytes( &secureChallenge, sizeof( secureChallenge ) ) ) {
			common->Warning( "OS secure random unavailable; connection challenge not issued" );
			return;
		}
		if ( secureChallenge == 0 ) {
			secureChallenge = 1;
		}
		AsyncServer_ClearChallenge( challenges[ i ] );
		challenges[i].valid = true;
		challenges[i].address = from;
		challenges[i].clientId = clientId;
		challenges[i].challenge = static_cast<int>( secureChallenge );
		challenges[i].time = serverTime;
		challenges[i].pingTime = serverTime;
		challenges[i].connected = false;
		challenges[i].authState = CDK_WAIT;
		challenges[i].authReply = AUTH_NONE;
		challenges[i].authReplyMsg = AUTH_REPLY_WAITING;
		challenges[i].authReplyPrint = "";
		challenges[i].guid[0] = '\0';
	}
	common->DPrintf( "sending connection challenge to %s\n", Sys_NetAdrToString( from ) );

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "challengeResponse" );
	outMsg.WriteLong( challenges[i].challenge );
	outMsg.WriteShort( serverId );
	outMsg.WriteString( cvarSystem->GetCVarString( "fs_game_base" ) );
	outMsg.WriteString( cvarSystem->GetCVarString( "fs_game" ) );

	serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );

	if ( Sys_IsLANAddress( from ) ) {
		challenges[i].authState = CDK_OK;
	} else {
		if ( idAsyncNetwork::LANServer.GetBool() ) {
			common->Printf( "net_LANServer is enabled. Client %s is not a LAN address, will be rejected\n", Sys_NetAdrToString( from ) );
			challenges[ i ].authState = CDK_ONLYLAN;
		} else {
			challenges[ i ].authState = CDK_OK;
		}
	}
}

/*
==================
idAsyncServer::SendPureServerMessage
==================
*/
bool idAsyncServer::SendPureServerMessage( const netadr_t to, int OS ) {
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	int			serverChecksums[ MAX_PURE_PAKS ];
	int			gamePakChecksum;
	int			i;

	fileSystem->GetPureServerChecksums( serverChecksums, OS, &gamePakChecksum );
	if ( !serverChecksums[ 0 ] || !gamePakChecksum ) {
		// happens if you run fully expanded assets with si_pure 1
		common->Warning( "pure server has no referenced pak files or compatible game module" );
		return false;
	}
	common->DPrintf( "client %s: sending pure pak list\n", Sys_NetAdrToString( to ) );

	// send our list of required paks
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "pureServer" );

	i = 0;
	while ( serverChecksums[ i ] ) {
		outMsg.WriteLong( serverChecksums[ i++ ] );
	}
	outMsg.WriteLong( 0 );

	// write the pak checksum for game code
	outMsg.WriteLong( gamePakChecksum );

	serverPort.SendPacket( to, outMsg.GetData(), outMsg.GetSize() );
	return true;
}

/*
==================
idAsyncServer::SendReliablePureToClient
==================
*/
bool idAsyncServer::SendReliablePureToClient( int clientNum ) {
	idBitMsg	msg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	int			serverChecksums[ MAX_PURE_PAKS ];
	int			i;
	int			gamePakChecksum;

	fileSystem->GetPureServerChecksums( serverChecksums, clients[ clientNum ].OS, &gamePakChecksum );
	if ( !serverChecksums[ 0 ] || !gamePakChecksum ) {
		// happens if you run fully expanded assets with si_pure 1
		common->Warning( "pure server has no referenced pak files or compatible game module" );
		return false;
	}

	common->DPrintf( "client %d: sending pure pak list (reliable channel) @ gameInitId %d\n", clientNum, gameInitId );

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_PURE );

	msg.WriteLong( gameInitId );

	i = 0;
	while ( serverChecksums[ i ] ) {
		msg.WriteLong( serverChecksums[ i++ ] );
	}
	msg.WriteLong( 0 );
	msg.WriteLong( gamePakChecksum );

	SendReliableMessage( clientNum, msg );

	return true;
}

/*
==================
idAsyncServer::ValidateChallenge
==================
*/
int idAsyncServer::ValidateChallenge( const netadr_t from, int challenge, int clientId ) {
	int i;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		const serverClient_t &client = clients[i];

		if ( client.clientState == SCS_FREE ) {
			continue;
		}
		if ( Sys_CompareNetAdrBase( from, client.channel.GetRemoteAddress() ) &&
					( clientId == client.clientId || from.port == client.channel.GetRemoteAddress().port ) ) {
			if ( AsyncServer_Elapsed( serverTime, client.lastConnectTime ) < MIN_RECONNECT_TIME ) {
				common->Printf( "%s: reconnect rejected : too soon\n", Sys_NetAdrToString( from ) );
				return -1;
			}
			break;
		}
	}

	for ( i = 0; i < MAX_CHALLENGES; i++ ) {
		if ( challenges[ i ].valid &&
			AsyncServer_Elapsed( serverTime, challenges[ i ].time ) > CONNECTION_CHALLENGE_TIMEOUT_MSEC ) {
			AsyncServer_ClearChallenge( challenges[ i ] );
			continue;
		}
		if ( challenges[ i ].valid && !challenges[ i ].connected &&
			AsyncServer_Elapsed( serverTime, challenges[ i ].time ) <= CONNECTION_CHALLENGE_TIMEOUT_MSEC &&
			AsyncServer_SameEndpoint( from, challenges[i].address ) &&
			clientId == challenges[ i ].clientId ) {
			if ( challenge == challenges[i].challenge ) {
				break;
			}
		}
	}
	if ( i == MAX_CHALLENGES ) {
		if ( AllowConnectionlessResponse( from, false ) ) {
			PrintOOB( from, SERVER_PRINT_BADCHALLENGE, "#str_04840" );
		}
		return -1;
	}
	return i;
}

/*
==================
idAsyncServer::ProcessConnectMessage
==================
*/
void idAsyncServer::ProcessConnectMessage( const netadr_t from, const idBitMsg &msg ) {
	int			clientNum, protocol, clientDataChecksum, challenge, clientId, ping, clientRate;
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	char		guid[ 12 ];
	char		password[ 17 ];
	int			i, ichallenge, islot, OS, numClients;

	// Parse the complete fixed header before deciding whether to reply. All
	// response paths below require the endpoint-bound challenge first, which
	// prevents malformed or spoofed connect packets from becoming reflectors.
	const int fixedHeaderBytes = 4 + 2 + 4 + 4 + 2 + 4;
	if ( msg.GetRemainingData() < fixedHeaderBytes ) {
		return;
	}
	protocol = msg.ReadLong();
	OS = msg.ReadShort();
	clientDataChecksum = msg.ReadLong();
	challenge = msg.ReadLong();
	clientId = msg.ReadShort();
	clientRate = msg.ReadLong();
	if ( OS < 0 || OS >= MAX_GAME_OS ) {
		common->DPrintf( "connect from %s rejected: invalid OS %d\n", Sys_NetAdrToString( from ), OS );
		return;
	}
	if ( sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) ) {
		const int osMask = fileSystem->GetOSMask();
		if ( osMask < 0 || ( static_cast<unsigned int>( osMask ) & ( 1u << OS ) ) == 0 ) {
			common->DPrintf( "connect from %s rejected: unsupported pure OS %d\n", Sys_NetAdrToString( from ), OS );
			return;
		}
	}

	// openQ4: a connect that proves its challenge is not charged to the reply
	// budget. It came from the address the challenge was sent to, so it cannot be
	// a reflection, and charging it let a flood of spoofed challenge requests,
	// or of challenges from the client's own address, turn real players away.
	// ValidateChallenge charges the failures.
	if ( ( ichallenge = ValidateChallenge( from, challenge, clientId ) ) == -1 ) {
		return;
	}

	// check the protocol version only after the request proves possession of
	// the challenge issued to this exact endpoint.
	if ( protocol != ASYNC_PROTOCOL_VERSION ) {
		PrintOOB( from, SERVER_PRINT_BADPROTOCOL, va( "server uses protocol %d.%d\n", ASYNC_PROTOCOL_MAJOR, ASYNC_PROTOCOL_MINOR ) );
		return;
	}

	// check the client data - only for non pure servers
	if ( !sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) && clientDataChecksum != serverDataChecksum ) {
		common->DPrintf( "Decl checksum mismatch from %s: client=0x%08x server=0x%08x (non-pure)\n",
			Sys_NetAdrToString( from ), static_cast<unsigned int>( clientDataChecksum ),
			static_cast<unsigned int>( serverDataChecksum ) );
		PrintOOB( from, SERVER_PRINT_MISC, "#str_04842" );
		return;
	}

	msg.ReadString( guid, sizeof( guid ) );
	if ( msg.IsReadOverflowed() ) {
		common->DPrintf( "connect from %s rejected: truncated GUID\n", Sys_NetAdrToString( from ) );
		return;
	}
	challenges[ ichallenge ].OS = OS;

	switch ( challenges[ ichallenge ].authState ) {
		case CDK_PUREWAIT:
			if ( !SendPureServerMessage( from, OS ) ) {
				common->DPrintf( "client %s: pure challenge resend failed; rejecting connection\n",
					Sys_NetAdrToString( from ) );
				PrintOOB( from, SERVER_PRINT_MISC, "#str_04337" );
				AsyncServer_ClearChallenge( challenges[ ichallenge ] );
			}
			return;
		case CDK_ONLYLAN:
			common->DPrintf( "%s: not a lan client\n", Sys_NetAdrToString( from ) );
			PrintOOB( from, SERVER_PRINT_MISC, "#str_04843" );
			return;
		default:
			break;
	}

	numClients = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[ i ];
		if ( client.clientState >= SCS_PUREWAIT ) {
			numClients++;
		}
	}

	// openQ4 MP-18: net_serverMaxClientsPerAddress. Without it one address can
	// hold every slot. Players behind one router share an address, so the cap
	// is the operator's number and 0 (the default) leaves it off. The slot this
	// connect would take over is the same connection, not another one.
	const int perAddressLimit = idAsyncNetwork::serverMaxClientsPerAddress.GetInteger();
	if ( perAddressLimit > 0 ) {
		int sameAddress = 0;
		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
			const serverClient_t &client = clients[ i ];
			const netadr_t held = client.channel.GetRemoteAddress();
			if ( client.clientState < SCS_PUREWAIT || !AsyncServer_SameSubscriber( from, held ) ) {
				continue;
			}
			// The same client coming back holds the very address, with its id or its port. Neither
			// alone is enough within an IPv6 /64: the id is the client's own choice of 16 bits, and
			// two machines of one household use the same port by default.
			if ( Sys_CompareNetAdrBase( from, held ) && ( clientId == client.clientId || from.port == held.port ) ) {
				continue;
			}
			sameAddress++;
		}
		if ( sameAddress >= perAddressLimit ) {
			common->DPrintf( "connect from %s refused: %d clients already hold this address (net_serverMaxClientsPerAddress %d)\n",
				Sys_NetAdrToString( from ), sameAddress, perAddressLimit );
			PrintOOB( from, SERVER_PRINT_MISC, "#str_232640" );
			return;
		}
	}

	// game may be passworded, client banned by IP or GUID
	// if authState == CDK_PUREOK, the check was already performed once before entering pure checks
	// but meanwhile, the max players may have been reached
	msg.ReadString( password, sizeof( password ) );
	if ( msg.IsReadOverflowed() ) {
		idCrypto::SecureZero( password, sizeof( password ) );
		common->DPrintf( "connect from %s rejected: truncated password\n", Sys_NetAdrToString( from ) );
		return;
	}
	// openQ4: after the field no server reads (it once carried PunkBuster's
	// state), a client may name what it can take (OutOfBandReply.h).
	int capabilities = 0;
	if ( msg.GetRemainingData() >= 2 + 8 ) {
		msg.ReadShort();
		if ( msg.ReadLong() == idOutOfBandReply::CAPABILITY_TAG ) {
			capabilities = msg.ReadLong() & idOutOfBandReply::CAPABILITIES;
		}
	}
	char reason[MAX_STRING_CHARS];
	allowReply_t reply = game->ServerAllowClient(clientId, numClients, Sys_NetAdrToString( from ), guid, password, password, reason );
	idCrypto::SecureZero( password, sizeof( password ) );
	if ( reply != ALLOW_YES ) {
		common->DPrintf( "game denied connection for %s\n", Sys_NetAdrToString( from ) );

		// SERVER_PRINT_GAMEDENY passes the game opcode through. Don't use PrintOOB
		outMsg.Init( msgBuf, sizeof( msgBuf ) );
		outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
		outMsg.WriteString( "print" );
		outMsg.WriteLong( SERVER_PRINT_GAMEDENY );
		outMsg.WriteLong( reply );
		outMsg.WriteString( reason );
		serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );

		return;
	}

	// enter pure checks if necessary
	if ( sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) && challenges[ ichallenge ].authState != CDK_PUREOK ) {
		if ( !SendPureServerMessage( from, OS ) ) {
			common->DPrintf( "client %s: pure challenge could not be issued; rejecting connection\n",
				Sys_NetAdrToString( from ) );
			PrintOOB( from, SERVER_PRINT_MISC, "#str_04337" );
			AsyncServer_ClearChallenge( challenges[ ichallenge ] );
			return;
		}
		challenges[ ichallenge ].authState = CDK_PUREWAIT;
		return;
	}

	// push back decl checksum here when running pure. just an additional safe check
	if ( sessLocal.mapSpawnData.serverInfo.GetInt( "si_pure" ) && clientDataChecksum != serverDataChecksum ) {
		common->DPrintf( "Decl checksum mismatch from %s: client=0x%08x server=0x%08x (pure)\n",
			Sys_NetAdrToString( from ), static_cast<unsigned int>( clientDataChecksum ),
			static_cast<unsigned int>( serverDataChecksum ) );
		PrintOOB( from, SERVER_PRINT_MISC, "#str_04844" );
		return;
	}

	const std::uint32_t pingElapsed = AsyncServer_Elapsed( serverTime, challenges[ ichallenge ].pingTime );
	ping = pingElapsed > static_cast<std::uint32_t>( idMath::INT_MAX ) ? idMath::INT_MAX :
		static_cast<int>( pingElapsed );
	common->Printf( "challenge from %s connecting with %d ping\n", Sys_NetAdrToString( from ), ping );
	challenges[ ichallenge ].connected = true;

	// find a slot for the client
	for ( islot = 0; islot < 3; islot++ ) {
		for ( clientNum = 0; clientNum < MAX_ASYNC_CLIENTS; clientNum++ ) {
			serverClient_t &client = clients[ clientNum ];

			if ( islot == 0 ) {
				// if this slot uses the same IP and port
				if ( Sys_CompareNetAdrBase( from, client.channel.GetRemoteAddress() ) &&
						( clientId == client.clientId || from.port == client.channel.GetRemoteAddress().port ) ) {
					break;
				}
			} else if ( islot == 1 ) {
				// if this client is not connected and the slot uses the same IP
				if ( client.clientState >= SCS_PUREWAIT ) {
					continue;
				}
				if ( Sys_CompareNetAdrBase( from, client.channel.GetRemoteAddress() ) ) {
					break;
				}
			} else if ( islot == 2 ) {
				// if this slot is free
				if ( client.clientState == SCS_FREE ) {
					break;
				}
			}
		}

		if ( clientNum < MAX_ASYNC_CLIENTS ) {
			// openQ4: a connect from the address of a client still in its slot (a
			// reconnect whose disconnect was lost) took the slot over without the
			// game hearing that the old client left. Its snapshot bases stayed, so
			// the first snapshot was a delta against states the new client never
			// had and ended its session as malformed, and the old player was never
			// removed from the match.
			if ( clients[ clientNum ].clientState >= SCS_PUREWAIT ) {
				DropClient( clientNum, "#str_07138" );
			}
			// initialize
			clients[ clientNum ].channel.Init( from, serverId, challenge );
			clients[ clientNum ].OS = OS;
			idStr::Copynz( clients[ clientNum ].guid, guid, sizeof( clients[ clientNum ].guid ) );
			break;
		}
	}

	// if no free spots available
	if ( clientNum >= MAX_ASYNC_CLIENTS ) {
		PrintOOB( from, SERVER_PRINT_MISC, "#str_04845" );
		return;
	}

	// openQ4: a client that can take it gets a reply that fits one packet on a
	// 1280-byte path (OutOfBandReply.h): no game-init id, so it loads nothing
	// yet, the keys its loading screen names and the roster that fits. The full
	// server info follows at once in the channel's game-init message.
	const bool deferred = ( capabilities & idOutOfBandReply::CAPABILITY_DEFERRED_SERVERINFO ) != 0;
	common->Printf( "sending connect response to %s\n", Sys_NetAdrToString( from ) );
	if ( deferred ) {
		common->DPrintf( "connect response to %s defers the server info to the game-init message\n", Sys_NetAdrToString( from ) );
	}

	// send connect response message
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "connectResponse" );
	outMsg.WriteLong( clientNum );
	outMsg.WriteLong( deferred ? GAME_INIT_ID_INVALID : gameInitId );
	outMsg.WriteLong( gameFrame );
	outMsg.WriteLong( gameTime );
	if ( deferred ) {
		AsyncServer_WriteFittedDict( outMsg, sessLocal.mapSpawnData.serverInfo, idOutOfBandReply::LOADING_KEYS,
			idOutOfBandReply::LOADING_KEY_COUNT, true, 0 );
		AsyncServer_WriteConnectRoster( outMsg, clients, clientNum, idOutOfBandReply::BUDGET_BYTES );
	} else {
		outMsg.WriteDeltaDict( sessLocal.mapSpawnData.serverInfo, NULL );
		AsyncServer_WriteConnectRoster( outMsg, clients, clientNum );
	}

	serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );

	InitClient( clientNum, clientId, clientRate );

	clients[clientNum].gameInitSequence = 1;
	clients[clientNum].snapshotSequence = 1;
	if ( deferred ) {
		// The game-init message is unreliable; while the client still reports
		// no game, ProcessUnreliableClientMessage sends it again.
		clients[clientNum].deferredServerInfo = true;
		SendGameInitToClient( clientNum );
	}

	// clear the challenge struct so a reconnect from this client IP starts clean
	AsyncServer_ClearChallenge( challenges[ ichallenge ] );
}

/*
==================
idAsyncServer::VerifyChecksumMessage
==================
*/
bool idAsyncServer::VerifyChecksumMessage( int clientNum, const netadr_t *from, const idBitMsg &msg, idStr &reply, int OS ) {
	int		i, numChecksums;
	int		checksums[ MAX_PURE_PAKS ];
	int		gamePakChecksum;
	int		serverChecksums[ MAX_PURE_PAKS ];
	int		serverGamePakChecksum;

	// pak checksums, in a 0-terminated list
	memset( checksums, 0, sizeof( checksums ) );
	numChecksums = 0;
	do {
		i = msg.ReadLong( );
		if ( msg.IsReadOverflowed() ) {
			common->DPrintf( "client %s: truncated pure checksum message\n", from ? Sys_NetAdrToString( *from ) : va( "%d", clientNum ) );
			reply = "#str_07144";
			return false;
		}
		checksums[ numChecksums++ ] = i;
		// just to make sure a broken client doesn't crash us
		if ( numChecksums >= MAX_PURE_PAKS ) {
			common->Warning( "MAX_PURE_PAKS ( %d ) exceeded in idAsyncServer::ProcessPureMessage\n", MAX_PURE_PAKS );
			reply = "#str_07144";
			return false;
		}
	} while ( i );
	numChecksums--;

	// code pak checksum
	gamePakChecksum = msg.ReadLong( );
	if ( msg.IsReadOverflowed() ) {
		common->DPrintf( "client %s: truncated game pak checksum in pure message\n", from ? Sys_NetAdrToString( *from ) : va( "%d", clientNum ) );
		reply = "#str_07145";
		return false;
	}

	fileSystem->GetPureServerChecksums( serverChecksums, OS, &serverGamePakChecksum );
	assert( serverChecksums[ 0 ] );

	// compare the lists
	if ( serverGamePakChecksum != gamePakChecksum ) {
		common->Printf( "client %s: invalid game code pak ( 0x%x )\n", from ? Sys_NetAdrToString( *from ) : va( "%d", clientNum ), gamePakChecksum );
		reply = "#str_07145";
		return false;
	}
	for ( i = 0; i < MAX_PURE_PAKS && serverChecksums[ i ] != 0; i++ ) {
		if ( checksums[ i ] != serverChecksums[ i ] ) {
			common->DPrintf( "client %s: pak missing ( 0x%x )\n", from ? Sys_NetAdrToString( *from ) : va( "%d", clientNum ), serverChecksums[ i ] );
			reply = va( "pak missing ( 0x%x )\n", serverChecksums[ i ] );
			return false;
		}
	}
	if ( i < MAX_PURE_PAKS && checksums[ i ] != 0 ) {
		common->DPrintf( "client %s: extra pak file referenced ( 0x%x )\n", from ? Sys_NetAdrToString( *from ) : va( "%d", clientNum ), checksums[ i ] );
		reply = va( "extra pak file referenced ( 0x%x )\n", checksums[ i ] );
		return false;
	}
	return true;
}

/*
==================
idAsyncServer::ProcessPureMessage
==================
*/
void idAsyncServer::ProcessPureMessage( const netadr_t from, const idBitMsg &msg ) {
	int		iclient, challenge, clientId;
	idStr	reply;

	if ( msg.GetRemainingReadBits() < 48 ) {
		return;
	}
	challenge = msg.ReadLong();
	clientId = msg.ReadShort();

	if ( ( iclient = ValidateChallenge( from, challenge, clientId ) ) == -1 ) {
		return;
	}

	if ( challenges[ iclient ].authState != CDK_PUREWAIT ) {
		common->DPrintf( "client %s: got pure message, not in CDK_PUREWAIT\n", Sys_NetAdrToString( from ) );
		return;
	}

	if ( !VerifyChecksumMessage( iclient, &from, msg, reply, challenges[ iclient ].OS ) ) {
		if ( AllowConnectionlessResponse( from, false ) ) {
			PrintOOB( from, SERVER_PRINT_MISC, reply );
		}
		return;
	}

	common->DPrintf( "client %s: passed pure checks\n", Sys_NetAdrToString( from ) );
	challenges[ iclient ].authState = CDK_PUREOK; // next connect message will get the client through completely
}

/*
==================
idAsyncServer::ProcessReliablePure
==================
*/
void idAsyncServer::ProcessReliablePure( int clientNum, const idBitMsg &msg ) {
	idStr		reply;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	int			clientGameInitId;

	if ( msg.GetRemainingReadBits() < 32 ) {
		DropClient( clientNum, "#str_07144" );
		return;
	}
	clientGameInitId = msg.ReadLong();
	if ( clientGameInitId != gameInitId ) {
		common->DPrintf( "client %d: ignoring reliable pure from an old gameInit (%d)\n", clientNum, clientGameInitId );
		return;
	}

	if ( clients[ clientNum ].clientState != SCS_PUREWAIT ) {
		// should not happen unless something is very wrong. still, don't let this crash us, just get rid of the client
		common->DPrintf( "client %d: got reliable pure while != SCS_PUREWAIT, sending a reload\n", clientNum );
		outMsg.Init( msgBuf, sizeof( msgBuf ) );
		outMsg.WriteByte( SERVER_RELIABLE_MESSAGE_RELOAD );
		SendReliableMessage( clientNum, outMsg );
		// openQ4: a client the game holds must leave it first; asleep in SCS_CONNECTED
		// its next ordinary packet began it a second time.
		if ( clients[ clientNum ].clientState == SCS_INGAME || clients[ clientNum ].gameBegun ) {
			DropClient( clientNum, "#str_07138" );
			return;
		}
		// go back to SCS_CONNECTED to sleep on the client until it goes away for a reconnect
		clients[ clientNum ].clientState = SCS_CONNECTED;
		return;
	}

	if ( !VerifyChecksumMessage( clientNum, NULL, msg, reply, clients[ clientNum ].OS ) ) {
		DropClient( clientNum, reply );
		return;
	}
	common->DPrintf( "client %d: passed pure checks (reliable channel)\n", clientNum );
	clients[ clientNum ].clientState = SCS_CONNECTED;
}

/*
==================
idAsyncServer::RemoteConsoleOutput
==================
*/
void idAsyncServer::RemoteConsoleOutput( const char *string ) {
	noRconOutput = false;
	PrintOOB( rconAddress, SERVER_PRINT_RCON, string );
}

/*
==================
RConRedirect
==================
*/
void RConRedirect( const char *string ) {
	idAsyncNetwork::server.RemoteConsoleOutput( string );
}

/*
==================
idAsyncServer::ExecuteRemoteConsoleCommand
==================
*/
void idAsyncServer::ExecuteRemoteConsoleCommand( const netadr_t from, const char *command, bool authenticated ) {
	byte		msgBuf[952];

	// Quake 4's Admin page sends this to check the password it was given.
	// Reaching here means the password was accepted, so answer with the
	// stock "rcon verified" string, which the client hands to the game,
	// and run nothing.
	if ( idStr::Icmp( command, "verifyRconPass" ) == 0 ) {
		common->Printf( "%s remote console password check accepted from %s\n",
			authenticated ? "authenticated" : "legacy plaintext", Sys_NetAdrToString( from ) );
		PrintOOB( from, SERVER_PRINT_RCON, "#str_107250" );
		return;
	}

	common->Printf( "%s remote console command accepted from %s\n",
		authenticated ? "authenticated" : "legacy plaintext", Sys_NetAdrToString( from ) );

	rconAddress = from;
	noRconOutput = true;
	rconCommandExecuted = true;
	// openQ4 MP-18: while the command runs, the game module's admin log can say that it
	// came by rcon and from where. Cleared however the command ends.
	struct rconSource_t {
		rconSource_t( const netadr_t &address ) { idAsyncNetwork::serverRconFrom.SetString( Sys_NetAdrToString( address ) ); }
		~rconSource_t() { idAsyncNetwork::serverRconFrom.SetString( "" ); }
	} rconSource( from );
	struct rconRedirect_t {
		rconRedirect_t( char *buf, int size, void (*flush)( const char * ) ) { common->BeginRedirect( buf, size, flush ); }
		~rconRedirect_t() { common->EndRedirect(); }
	};
	{
		// Ending the redirect sends what the command printed, so it ends before
		// the check below.
		rconRedirect_t rconRedirect( (char *)msgBuf, sizeof( msgBuf ), RConRedirect );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, command );
	}

	if ( noRconOutput ) {
		PrintOOB( rconAddress, SERVER_PRINT_RCON, "#str_04848" );
	}
}

/*
==================
idAsyncServer::SendRemoteConsole2Complete
==================
*/
void idAsyncServer::SendRemoteConsole2Complete( const netadr_t to,
		const byte clientNonce[16], const byte serverNonce[16] ) {
	byte msgBuf[128];
	idBitMsg outMsg;
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "rcon2Complete" );
	outMsg.WriteByte( idRcon2::PROTOCOL_VERSION );
	outMsg.WriteData( clientNonce, idRcon2::NONCE_BYTES );
	outMsg.WriteData( serverNonce, idRcon2::NONCE_BYTES );
	serverPort.SendPacket( to, outMsg.GetData(), outMsg.GetSize() );
}

/*
==================
idAsyncServer::ProcessRemoteConsoleMessage

Quake 4's original packet sends the password verbatim. It remains available
only as an explicit two-sided compatibility escape hatch and is still bounded
and constant-time checked.
==================
*/
void idAsyncServer::ProcessRemoteConsoleMessage( const netadr_t from, const idBitMsg &msg ) {
	char suppliedPassword[MAX_STRING_CHARS] = {};
	char command[MAX_STRING_CHARS] = {};
	if ( !idAsyncNetwork::serverAllowLegacyRcon.GetBool() ||
		idAsyncNetwork::serverRemoteConsolePassword.GetString()[0] == '\0' ) {
		return;
	}
	if ( !AllowRconChallenge( from ) || !AllowConnectionlessResponse( from, false ) ) {
		return;
	}
	msg.ReadString( suppliedPassword, sizeof( suppliedPassword ) );
	msg.ReadString( command, sizeof( command ) );
	if ( msg.GetRemainingData() != 0 || command[0] == '\0' ) {
		idCrypto::SecureZero( suppliedPassword, sizeof( suppliedPassword ) );
		idCrypto::SecureZero( command, sizeof( command ) );
		return;
	}

	const char *configuredPassword = idAsyncNetwork::serverRemoteConsolePassword.GetString();
	const size_t suppliedBytes = strlen( suppliedPassword );
	const size_t configuredBytes = strlen( configuredPassword );
	const bool passwordMatches = suppliedBytes == configuredBytes &&
		idCrypto::ConstantTimeEquals( suppliedPassword, configuredPassword, configuredBytes );
	if ( !passwordMatches ) {
		RecordRconFailure( from );
		PrintOOB( from, SERVER_PRINT_MISC, "#str_04847" );
		idCrypto::SecureZero( suppliedPassword, sizeof( suppliedPassword ) );
		idCrypto::SecureZero( command, sizeof( command ) );
		return;
	}

	idCrypto::SecureZero( suppliedPassword, sizeof( suppliedPassword ) );
	ExecuteRemoteConsoleCommand( from, command, false );
	idCrypto::SecureZero( command, sizeof( command ) );
}

/*
==================
idAsyncServer::ProcessRemoteConsole2ChallengeMessage
==================
*/
void idAsyncServer::ProcessRemoteConsole2ChallengeMessage( const netadr_t from, const idBitMsg &msg ) {
	const int requestBytes = 1 + idRcon2::NONCE_BYTES + idRcon2::REQUEST_DIGEST_BYTES;
	if ( msg.GetRemainingData() != requestBytes || !RefreshRcon2Verifier() ) {
		return;
	}
	const int nowTime = active ? serverTime : Sys_Milliseconds();
	if ( msg.ReadByte() != idRcon2::PROTOCOL_VERSION ) {
		return;
	}
	byte clientNonce[idRcon2::NONCE_BYTES];
	byte requestDigest[idRcon2::REQUEST_DIGEST_BYTES];
	msg.ReadData( clientNonce, sizeof( clientNonce ) );
	msg.ReadData( requestDigest, sizeof( requestDigest ) );

	int slot = -1;
	int oldest = 0;
	std::uint32_t oldestAge = 0;
	for ( int index = 0; index < MAX_RCON2_CHALLENGES; ++index ) {
		rcon2Challenge_t &candidate = rcon2Challenges[ index ];
		if ( candidate.active &&
			AsyncServer_Elapsed( nowTime, candidate.createdTime ) > RCON2_CHALLENGE_TIMEOUT_MSEC ) {
			idCrypto::SecureZero( &candidate, sizeof( candidate ) );
		}
		if ( candidate.active && AsyncServer_SameEndpoint( from, candidate.address ) &&
			idCrypto::ConstantTimeEquals( clientNonce, candidate.clientNonce, sizeof( clientNonce ) ) &&
			idCrypto::ConstantTimeEquals( requestDigest, candidate.requestDigest, sizeof( requestDigest ) ) ) {
			slot = index;
			break;
		}
		if ( !candidate.active ) {
			oldest = index;
			oldestAge = static_cast<std::uint32_t>( -1 );
		} else {
			const std::uint32_t age = AsyncServer_Elapsed( nowTime, candidate.createdTime );
			if ( oldestAge != static_cast<std::uint32_t>( -1 ) && age > oldestAge ) {
				oldest = index;
				oldestAge = age;
			}
		}
	}
	if ( !AllowRconChallenge( from ) || !AllowConnectionlessResponse( from, false ) ) {
		idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
		idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
		return;
	}
	if ( slot < 0 ) {
		slot = oldest;
		rcon2Challenge_t &issued = rcon2Challenges[ slot ];
		idCrypto::SecureZero( &issued, sizeof( issued ) );
		byte randomValues[idRcon2::NONCE_BYTES + idRcon2::ENDPOINT_BINDING_BYTES];
		if ( !Sys_GetSecureRandomBytes( randomValues, sizeof( randomValues ) ) ) {
			common->Warning( "OS secure random unavailable; rcon2 challenge not issued" );
			idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
			idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
			return;
		}
		issued.active = true;
		issued.address = from;
		issued.createdTime = nowTime;
		memcpy( issued.clientNonce, clientNonce, sizeof( issued.clientNonce ) );
		memcpy( issued.serverNonce, randomValues, sizeof( issued.serverNonce ) );
		memcpy( issued.endpointBinding, randomValues + sizeof( issued.serverNonce ),
			sizeof( issued.endpointBinding ) );
		memcpy( issued.requestDigest, requestDigest, sizeof( issued.requestDigest ) );
		idCrypto::SecureZero( randomValues, sizeof( randomValues ) );
	}

	rcon2Challenge_t &issued = rcon2Challenges[ slot ];
	issued.lastResponseTime = nowTime;
	byte msgBuf[192];
	idBitMsg outMsg;
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "rcon2ChallengeResponse" );
	outMsg.WriteByte( idRcon2::PROTOCOL_VERSION );
	outMsg.WriteData( issued.clientNonce, sizeof( issued.clientNonce ) );
	outMsg.WriteData( issued.serverNonce, sizeof( issued.serverNonce ) );
	outMsg.WriteData( rcon2Salt, sizeof( rcon2Salt ) );
	outMsg.WriteLong( static_cast<int>( idRcon2::PBKDF2_ITERATIONS ) );
	outMsg.WriteData( issued.endpointBinding, sizeof( issued.endpointBinding ) );
	outMsg.WriteData( issued.requestDigest, sizeof( issued.requestDigest ) );
	serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
	idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
	idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
}

/*
==================
idAsyncServer::ProcessRemoteConsole2Message
==================
*/
void idAsyncServer::ProcessRemoteConsole2Message( const netadr_t from, const idBitMsg &msg ) {
	const int fixedPrefixBytes = 1 + idRcon2::NONCE_BYTES + idRcon2::NONCE_BYTES;
	if ( msg.GetRemainingData() < fixedPrefixBytes + 1 + static_cast<int>( idRcon2::PROOF_BYTES ) ||
		!RefreshRcon2Verifier() || !AllowRconProofAttempt( from ) ) {
		return;
	}
	const int nowTime = active ? serverTime : Sys_Milliseconds();
	if ( msg.ReadByte() != idRcon2::PROTOCOL_VERSION ) {
		return;
	}
	byte clientNonce[idRcon2::NONCE_BYTES];
	byte serverNonce[idRcon2::NONCE_BYTES];
	msg.ReadData( clientNonce, sizeof( clientNonce ) );
	msg.ReadData( serverNonce, sizeof( serverNonce ) );

	int slot = -1;
	for ( int index = 0; index < MAX_RCON2_CHALLENGES; ++index ) {
		const rcon2Challenge_t &candidate = rcon2Challenges[ index ];
		if ( candidate.active &&
			AsyncServer_Elapsed( nowTime, candidate.createdTime ) <= RCON2_CHALLENGE_TIMEOUT_MSEC &&
			AsyncServer_SameEndpoint( from, candidate.address ) &&
			idCrypto::ConstantTimeEquals( clientNonce, candidate.clientNonce, sizeof( clientNonce ) ) &&
			idCrypto::ConstantTimeEquals( serverNonce, candidate.serverNonce, sizeof( serverNonce ) ) ) {
			slot = index;
			break;
		}
	}
	if ( slot < 0 ) {
		idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
		idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
		return;
	}

	rcon2Challenge_t issued = rcon2Challenges[ slot ];
	// Consume before parsing or checking the proof: malformed, failed, and
	// successful attempts are all one-shot and cannot be replayed.
	idCrypto::SecureZero( &rcon2Challenges[ slot ], sizeof( rcon2Challenges[ slot ] ) );
	char command[MAX_STRING_CHARS] = {};
	msg.ReadString( command, sizeof( command ) );
	if ( command[0] == '\0' || msg.GetRemainingData() != idRcon2::PROOF_BYTES ) {
		RecordRconFailure( from );
		idCrypto::SecureZero( command, sizeof( command ) );
		idCrypto::SecureZero( &issued, sizeof( issued ) );
		idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
		idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
		return;
	}
	byte suppliedProof[idRcon2::PROOF_BYTES];
	byte expectedProof[idRcon2::PROOF_BYTES];
	byte requestDigest[idRcon2::REQUEST_DIGEST_BYTES];
	msg.ReadData( suppliedProof, sizeof( suppliedProof ) );
	idRcon2::HashRequest( command, requestDigest );
	idRcon2::ComputeProof( rcon2Verifier, issued.clientNonce, issued.serverNonce,
		issued.endpointBinding, issued.requestDigest, expectedProof );
	const bool requestMatches = idCrypto::ConstantTimeEquals( requestDigest,
		issued.requestDigest, sizeof( requestDigest ) );
	const bool proofMatches = idCrypto::ConstantTimeEquals( suppliedProof,
		expectedProof, sizeof( suppliedProof ) );

	if ( !requestMatches || !proofMatches ) {
		RecordRconFailure( from );
		PrintOOB( from, SERVER_PRINT_MISC, "#str_04847" );
	} else {
		const int slot = RconRateSlot( from, false );
		if ( slot >= 0 ) {
			rconRateLimits[ slot ].failureCount = 0;
			rconRateLimits[ slot ].failureWindowStart = serverTime;
		}
		ExecuteRemoteConsoleCommand( from, command, true );
	}
	SendRemoteConsole2Complete( from, issued.clientNonce, issued.serverNonce );

	idCrypto::SecureZero( command, sizeof( command ) );
	idCrypto::SecureZero( suppliedProof, sizeof( suppliedProof ) );
	idCrypto::SecureZero( expectedProof, sizeof( expectedProof ) );
	idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
	idCrypto::SecureZero( &issued, sizeof( issued ) );
	idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
	idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
}

/*
==================
idAsyncServer::ProcessGetInfoMessage
==================
*/
void idAsyncServer::ProcessGetInfoMessage( const netadr_t from, const idBitMsg &msg ) {
	int			i, challenge;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( !IsActive() ) {
		return;
	}
	if ( msg.GetRemainingData() != 4 || !AllowConnectionlessResponse( from, true ) ) {
		return;
	}

	common->DPrintf( "Sending info response to %s\n", Sys_NetAdrToString( from ) );

	challenge = msg.ReadLong();

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "infoResponse" );
	outMsg.WriteLong( challenge );
	outMsg.WriteLong( ASYNC_PROTOCOL_VERSION );

	// openQ4: the reply must fit one packet on a 1280-byte path
	// (OutOfBandReply.h). The browser's keys and the player list come first:
	// names are cut only if those alone would not fit, and the other keys fill
	// what is left.
	const idDict &serverInfo = sessLocal.mapSpawnData.serverInfo;
	int requiredDictBytes = idOutOfBandReply::DICT_END_BYTES;
	for ( i = 0; i < serverInfo.GetNumKeyVals(); i++ ) {
		const idKeyValue *kv = serverInfo.GetKeyVal( i );
		if ( idOutOfBandReply::InList( kv->GetKey().c_str(), idOutOfBandReply::BROWSER_KEYS, idOutOfBandReply::BROWSER_KEY_COUNT ) ) {
			requiredDictBytes += idOutOfBandReply::PairBytes( kv->GetKey().c_str(), kv->GetValue().c_str() );
		}
	}
	int playerSlots[ MAX_ASYNC_CLIENTS ];
	int nameBytes[ MAX_ASYNC_CLIENTS ];
	int players = 0;
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_CONNECTED ) {
			playerSlots[ players ] = i;
			nameBytes[ players ] = idStr::Length( sessLocal.mapSpawnData.userInfo[i].GetString( "ui_name", "Player" ) );
			players++;
		}
	}
	const int osMaskBytes = 4;
	const int nameLimit = idOutOfBandReply::NameLimit( nameBytes, players,
		idOutOfBandReply::BUDGET_BYTES - outMsg.GetSize() - requiredDictBytes - osMaskBytes );
	int playerListBytes = 1;
	for ( i = 0; i < players; i++ ) {
		playerListBytes += 8 + ( nameLimit >= 0 && nameBytes[i] > nameLimit ? nameLimit : nameBytes[i] );
	}
	const int omitted = AsyncServer_WriteFittedDict( outMsg, serverInfo, idOutOfBandReply::BROWSER_KEYS,
		idOutOfBandReply::BROWSER_KEY_COUNT, false, playerListBytes + osMaskBytes );
	if ( omitted > 0 || nameLimit >= 0 ) {
		common->DPrintf( "info response to %s: %d server-info keys left out, names cut to %d bytes\n",
			Sys_NetAdrToString( from ), omitted, nameLimit );
	}

	for ( int player = 0; player < players; player++ ) {
		serverClient_t &client = clients[ playerSlots[ player ] ];
		outMsg.WriteByte( playerSlots[ player ] );
		outMsg.WriteShort( client.clientPing );
		outMsg.WriteLong( client.channel.GetMaxOutgoingRate() );
		outMsg.WriteString( sessLocal.mapSpawnData.userInfo[ playerSlots[ player ] ].GetString( "ui_name", "Player" ),
			nameLimit >= 0 ? nameLimit + 1 : -1 );
	}
	outMsg.WriteByte( MAX_ASYNC_CLIENTS );
	outMsg.WriteLong( fileSystem->GetOSMask() );

	serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
}

/*
===============
idAsyncServer::PrintLocalServerInfo
see (client) "getInfo" -> (server) "infoResponse" -> (client)ProcessGetInfoMessage
===============
*/
void idAsyncServer::PrintLocalServerInfo( void ) {
	int i;

	common->Printf( "server '%s' IP = %s\nprotocol %d.%d OS mask 0x%x\n", 
					sessLocal.mapSpawnData.serverInfo.GetString( "si_name" ),
					Sys_NetAdrToString( serverPort.GetAdr() ),
					ASYNC_PROTOCOL_MAJOR,
					ASYNC_PROTOCOL_MINOR,
					fileSystem->GetOSMask() );
	sessLocal.mapSpawnData.serverInfo.Print();
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];
		if ( client.clientState < SCS_CONNECTED ) {
			continue;
		}
		common->Printf( "client %2d: %s, ping = %d, rate = %d\n", i,
						sessLocal.mapSpawnData.userInfo[i].GetString( "ui_name", "Player" ),
						client.clientPing, client.channel.GetMaxOutgoingRate() );
	}
}

/*
==================
idAsyncServer::ConnectionlessMessage
==================
*/
bool idAsyncServer::ConnectionlessMessage( const netadr_t from, const idBitMsg &msg, bool loadingOnly ) {
	char		string[MAX_STRING_CHARS*2];  // M. Quinn - Even Balance - PB Packets need more than 1024

	msg.ReadString( string, sizeof( string ) );

	// info request
	if ( idStr::Icmp( string, "getInfo" ) == 0 ) {
		ProcessGetInfoMessage( from, msg );
		return false;
	}

	// During ExecuteMapChange pacifier pumps, refuse state-mutating packets
	// (rcon, connect, pureClient, downloadRequest, auth) to prevent re-entrancy
	// into world teardown/init.
	if ( loadingOnly ) {
		return false;
	}

	// remote console
	// openQ4: the frame ends early only when a command ran. Every rcon packet used to
	// end it, accepted or not, so a stream of refused ones kept the server from
	// reaching its game frames.
	if ( idStr::Icmp( string, "rcon" ) == 0 ) {
		rconCommandExecuted = false;
		ProcessRemoteConsoleMessage( from, msg );
		return rconCommandExecuted;
	}
	if ( idStr::Icmp( string, "rcon2Challenge" ) == 0 ) {
		ProcessRemoteConsole2ChallengeMessage( from, msg );
		return false;
	}
	if ( idStr::Icmp( string, "rcon2" ) == 0 ) {
		rconCommandExecuted = false;
		ProcessRemoteConsole2Message( from, msg );
		return rconCommandExecuted;
	}

	if ( !active ) {
		if ( AllowConnectionlessResponse( from, false ) ) {
			PrintOOB( from, SERVER_PRINT_MISC, "#str_04849" );
		}
		return false;
	}

	// challenge from a client
	if ( idStr::Icmp( string, "challenge" ) == 0 ) {
		ProcessChallengeMessage( from, msg );
		return false;
	}

	// connect from a client
	if ( idStr::Icmp( string, "connect" ) == 0 ) {
		ProcessConnectMessage( from, msg );
		return false;
	}

	// pure mesasge from a client
	if ( idStr::Icmp( string, "pureClient" ) == 0 ) {
		ProcessPureMessage( from, msg );
		return false;
	}

	// download request
	if ( idStr::Icmp( string, "downloadRequest" ) == 0 ) {		
		ProcessDownloadRequestMessage( from, msg );
	}
	
	// auth server
	if ( idStr::Icmp( string, "auth" ) == 0 ) {
		// openQ4: developer prints. Anyone can send this packet, and a line a packet
		// on the console and in the log file is a flood.
		if ( !Sys_CompareNetAdrBase( from, idAsyncNetwork::GetMasterAddress() ) ) {
			common->DPrintf( "auth: bad source %s\n", Sys_NetAdrToString( from ) );
			return false;
		}
		if ( idAsyncNetwork::LANServer.GetBool() ) {
			common->DPrintf( "auth message from master. net_LANServer is enabled, ignored.\n" );
		}
		ProcessAuthMessage( msg );
		return false;
	}

	return false;
}

/*
==================
idAsyncServer::ProcessMessage
==================
*/
bool idAsyncServer::ProcessMessage( const netadr_t from, idBitMsg &msg ) {
	int			i, id, sequence;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	id = msg.ReadShort();

	// check for a connectionless message
	if ( id == CONNECTIONLESS_MESSAGE_ID ) {
		return ConnectionlessMessage( from, msg );
	}

	if ( msg.GetRemaingData() < 4 ) {
		common->DPrintf( "%s: tiny packet\n", Sys_NetAdrToString( from ) );
		return false;
	}

	// find out which client the message is from
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];

		if ( client.clientState == SCS_FREE ) {
			continue;
		}

		// This does not compare the UDP port, because some address translating
		// routers will change that at arbitrary times.
		if ( !Sys_CompareNetAdrBase( from, client.channel.GetRemoteAddress() ) || id != client.clientId ) {
			continue;
		}

		// make sure it is a valid, in sequence packet
		if ( !client.channel.Process( from, serverTime, msg, sequence ) ) {
			if ( client.channel.LastPacketMalformed() ) {
				NoteMalformedPacket( i );
			}
			return false;		// out of order, duplicated, fragment, etc.
		}

		// zombie clients still need to do the channel processing to make sure they don't
		// need to retransmit the final reliable message, but they don't do any other processing
		if ( client.clientState == SCS_ZOMBIE ) {
			return false;
		}

		client.lastPacketTime = serverTime;

		ProcessReliableClientMessages( i );
		ProcessUnreliableClientMessage( i, msg );

		return false;
	}
	
	// if we received a sequenced packet from an address we don't recognize,
	// send an out of band disconnect packet to it. This is still a pre-auth
	// response, so share the global/per-source control budget used by the
	// connectionless admission paths.
	if ( !AllowConnectionlessResponse( from, false ) ) {
		return false;
	}
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "disconnect" );
	serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );

	return false;
}

/*
==================
idAsyncServer::SendReliableGameMessage
==================
*/
void idAsyncServer::SendReliableGameMessage( int clientNum, const idBitMsg &msg, bool captureDemo ) {
	int			i;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( msg.GetSize() < 0 || msg.GetSize() > MAX_MESSAGE_SIZE - 1 ) {
		common->Warning( "idAsyncServer::SendReliableGameMessage: invalid message size %d", msg.GetSize() );
		return;
	}

	if ( captureDemo && idAsyncNetwork::multiViewDemo.IsRecording() ) {
		const int routeClient = clientNum >= MAX_ASYNC_CLIENTS ? -1 : clientNum;
		idAsyncNetwork::multiViewDemo.CaptureReliableMessage( msg, DEMO_RECORD_CLIENTNUM, routeClient );
	}

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteByte( SERVER_RELIABLE_MESSAGE_GAME );
	outMsg.WriteData( msg.GetData(), msg.GetSize() );

	// openQ4: only a negative clientNum means "everyone".  A clientNum at or past
	// the end of the client array is the game's server-demo pseudo client
	// (idGameLocal passes MAX_CLIENTS for it from ServerSendInstanceReliableMessage*
	// whenever the owner is in instance 0, i.e. every non-tourney match).  This
	// engine records no server demos, so that message has nowhere to go - and
	// falling through to the broadcast below delivered every instance-scoped
	// event a second time to every client, including the one the caller had just
	// asked to exclude.
	if ( clientNum >= 0 ) {
		if ( clientNum < MAX_ASYNC_CLIENTS && clients[clientNum].clientState == SCS_INGAME ) {
			SendReliableMessage( clientNum, outMsg );
		}
		return;
	}

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState != SCS_INGAME ) {
			continue;
		}
		SendReliableMessage( i, outMsg );
	}
}

/*
==================
idAsyncServer::LocalClientSendReliableMessageExcluding
==================
*/
void idAsyncServer::SendReliableGameMessageExcluding( int clientNum, const idBitMsg &msg, bool captureDemo ) {
	int			i;
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( msg.GetSize() < 0 || msg.GetSize() > MAX_MESSAGE_SIZE - 1 ) {
		common->Warning( "idAsyncServer::SendReliableGameMessageExcluding: invalid message size %d", msg.GetSize() );
		return;
	}

	if ( captureDemo && idAsyncNetwork::multiViewDemo.IsRecording() ) {
		idAsyncNetwork::multiViewDemo.CaptureReliableMessage( msg, DEMO_RECORD_EXCLUDE, clientNum );
	}

	//assert( clientNum >= 0 && clientNum < MAX_ASYNC_CLIENTS );

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteByte( SERVER_RELIABLE_MESSAGE_GAME );
	outMsg.WriteData( msg.GetData(), msg.GetSize() );

	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( i == clientNum ) {
			continue;
		}
		if ( clients[i].clientState != SCS_INGAME ) {
			continue;
		}
		SendReliableMessage( i, outMsg );
	}	
}

/*
==================
idAsyncServer::LocalClientSendReliableMessage
==================
*/
void idAsyncServer::LocalClientSendReliableMessage( const idBitMsg &msg ) {
	if ( localClientNum < 0 ) {
		common->Printf( "LocalClientSendReliableMessage: no local client\n" );
		return;
	}
	game->ServerProcessReliableMessage( localClientNum, msg );
}

/*
==================
idAsyncServer::ProcessConnectionLessMessages
==================
*/
void idAsyncServer::ProcessConnectionLessMessages( bool loadingOnly ) {
	int			size, id;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	from;

	if ( !serverPort.GetPort() ) {
		return;
	}

	while( serverPort.GetPacket( from, msgBuf, size, sizeof( msgBuf ) ) ) {
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.SetSize( size );
		msg.BeginReading();
		id = msg.ReadShort();
		if ( id == CONNECTIONLESS_MESSAGE_ID ) {
			ConnectionlessMessage( from, msg, loadingOnly );
		}
	}
}

/*
==================
idAsyncServer::UpdateTime
==================
*/
int idAsyncServer::UpdateTime( int clamp ) {
	int time, msec;

	time = Sys_Milliseconds();
	msec = idMath::ClampInt( 0, clamp, time - realTime );
	realTime = time;
	serverTime += msec;
	return msec;
}

/*
==================
idAsyncServer::RunFrame
==================
*/
void idAsyncServer::RunFrame( bool allowBlocking ) {
	int			i, msec, size;
	bool		newPacket;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	from;
	int			outgoingRate, incomingRate;
	float		outgoingCompression, incomingCompression;

	msec = UpdateTime( 100 );

	if ( !serverPort.GetPort() ) {
		return;
	}

	if ( !active ) {
		ProcessConnectionLessMessages();
		return;
	}
	
	gameTimeResidual += msec;

	// spin in place processing incoming packets until enough time lapsed to run a new game frame
	do {

		do {
			const int nextGameFrameMsec = AsyncServer_NextGameFrameMsec( gameFrame );
			// Nobody is connected: wait on the socket instead of waking every
			// game tic to simulate an empty map. A query or a join wakes this
			// immediately. Occupied servers keep the tic-rate timeout.
			const bool emptyDedicated = idAsyncNetwork::serverDedicated.GetInteger() != 0 && GetNumClients() == 0;
			const int packetTimeout = !allowBlocking ? -1
				: ( emptyDedicated ? DEDICATED_IDLE_PACKET_MSEC : ( nextGameFrameMsec - gameTimeResidual - 1 ) );

			// Foreground listen-server play polls instead of blocking so the render loop can
			// present repeated-state frames between authoritative server game ticks.
			newPacket = serverPort.GetPacketBlocking( from, msgBuf, size, sizeof( msgBuf ), packetTimeout );

			// openQ4: read the clock before the packet is handled. A dedicated server
			// waits in GetPacketBlocking, and the time it handled the packet with was
			// from before the wait: a ping reply read up to a frame short, which also
			// lowers what lag compensation allows that client.
			msec = UpdateTime( 100 );
			gameTimeResidual += msec;

			if ( newPacket ) {
				msg.Init( msgBuf, sizeof( msgBuf ) );
				msg.SetSize( size );
				msg.BeginReading();
				if ( ProcessMessage( from, msg ) ) {
					return;	// return because rcon was used
				}
			}

		} while( newPacket );

		if ( !allowBlocking ) {
			break;
		}

	} while( !( idAsyncNetwork::serverDedicated.GetInteger() != 0 && GetNumClients() == 0 )
		&& gameTimeResidual < AsyncServer_NextGameFrameMsec( gameFrame ) );

	// send heart beat to master servers
	MasterHeartbeat();

	// check for clients that timed out
	CheckClientTimeouts();

	if ( idAsyncNetwork::idleServer.GetBool() == ( !GetNumClients() || GetNumIdleClients() != GetNumClients()  ) ) {
		idAsyncNetwork::idleServer.SetBool( !idAsyncNetwork::idleServer.GetBool() );
		// the need to propagate right away, only this
		sessLocal.mapSpawnData.serverInfo.Set( "si_idleServer", idAsyncNetwork::idleServer.GetString() );
		game->SetServerInfo( sessLocal.mapSpawnData.serverInfo );
	}

	// make sure the time doesn't wrap
	if ( serverTime > 0x70000000 ) {
		ExecuteMapChange();
		return;
	}

	// check for synchronized cvar changes
	if ( cvarSystem->GetModifiedFlags() & CVAR_NETWORKSYNC ) {
		idDict newCvars;
		newCvars = *cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );
		SendSyncedCvarsBroadcast( newCvars );
		cvarSystem->ClearModifiedFlags( CVAR_NETWORKSYNC );
	}

	// check for user info changes of the local client
	if ( cvarSystem->GetModifiedFlags() & CVAR_USERINFO ) {
		if ( localClientNum >= 0 ) {
			idDict newInfo;
			game->ThrottleUserInfo( );
			newInfo = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
			SendUserInfoBroadcast( localClientNum, newInfo );
		}
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	}

	// An empty dedicated server keeps the loaded map but does not simulate it.
	// serverTime still advances for heartbeats and timeouts. Game time does not,
	// and the residual piled up while polling is dropped so the next player does
	// not fast-forward every thinker that sat idle. Bots count as clients.
	if ( idAsyncNetwork::serverDedicated.GetInteger() != 0 && GetNumClients() == 0 ) {
		gameTimeResidual = 0;
	}

	// advance the server game
	while( gameTimeResidual >= AsyncServer_NextGameFrameMsec( gameFrame ) ) {
		const int nextGameFrameMsec = AsyncServer_NextGameFrameMsec( gameFrame );

		// sample input for the local client
		LocalClientInput();

		// duplicate usercmds for clients if no new ones are available
		DuplicateUsercmds( gameFrame, gameTime );
		CountLateUsercmds( gameFrame );

		// advance game
		gameReturn_t ret = game->RunFrame( userCmds[gameFrame & ( MAX_USERCMD_BACKUP - 1 ) ], 0, true, gameFrame );

		idAsyncNetwork::ExecuteSessionCommand( ret.sessionCommand );

		// update time
		gameFrame++;
		// openQ4: this stamp is handed to the game in every snapshot header and is
		// then compared against timestamps the game produced itself - projectile
		// launch times, entity event times - so it has to advance exactly the way
		// idGameLocal advances gameLocal.time, which is one GetUserCmdMSec() per
		// frame.  GetUserCmdTime()'s exact 1000/Hz ladder is 16.667ms at 60Hz
		// against the game's 16, and that 0.667ms a frame compounds into 40ms for
		// every second of map time.  Frame pacing still uses the exact ladder
		// (nextGameFrameMsec below); only the label the game sees changes.
		gameTime = gameFrame * common->GetUserCmdMSec();
		gameTimeResidual -= nextGameFrameMsec;
	}

	// duplicate usercmds so there is always at least one available to send with snapshots
	DuplicateUsercmds( gameFrame, gameTime );

	// send snapshots to connected clients
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		serverClient_t &client = clients[i];

		if ( client.clientState == SCS_FREE || i == localClientNum ) {
			continue;
		}

// jmarshall - Don't send update packets to bots.
		if (client.channel.GetRemoteAddress().type == NA_BOT)
			continue;
// jmarshall end

		// modify maximum rate if necesary
		if ( idAsyncNetwork::serverMaxClientRate.IsModified() ) {
			client.channel.SetMaxOutgoingRate( Min( client.clientRate, idAsyncNetwork::serverMaxClientRate.GetInteger() ) );
		}

		// send additional message fragments if the last message was too large to send at once
		if ( client.channel.UnsentFragmentsLeft() ) {
			AsyncServer_SendFragmentBurst( client.channel, serverPort, serverTime );
			continue;
		}

		// openQ4: the rest of a join's user info, as the queue frees room
		if ( client.pendingUserInfo != 0 ) {
			SendPendingUserInfo( i, PENDING_USERINFO_RESERVE_BYTES );
			if ( client.clientState <= SCS_ZOMBIE ) {
				continue;
			}
		}

		// if the channel is not yet ready to send new data
		if ( !client.channel.ReadyToSend( serverTime ) ) {
			if ( client.clientState == SCS_INGAME &&
				 gameFrame - client.lastSnapshotGameFrame >= AsyncServer_SnapshotFrameInterval() ) {
				// a snapshot was due and the rate limiter took it
				client.statsSendsRefusedByRate++;
			}
			continue;
		}

		if ( client.clientState == SCS_INGAME ) {
			// openQ4: a ping only went out in a pass with no snapshot due, so with a
			// snapshot every frame (net_serverSnapshotDelay 16 or less) none did: the
			// ping stayed at 0 and lag compensation, which is capped by it, never
			// rewound for that server's clients. An overdue ping takes the pass.
			if ( realTime - client.lastPingTime >= 2 * PING_RESEND_TIME && client.lastPingTime <= realTime ) {
				SendPingToClient( i );
			} else if ( !SendSnapshotToClient( i ) ) {
				SendPingToClient( i );
			}
		} else {
			SendEmptyToClient( i );
		}

		// the rest of a fragmented message follows at once while the rate allows
		AsyncServer_SendFragmentBurst( client.channel, serverPort, serverTime );
	}

	FlushVoiceMessages();
	if ( com_showAsyncStats.GetBool() ) {

		UpdateAsyncStatsAvg();

		// openQ4: this used to be dedicated-only, which meant the one number that
		// explains "clients stop getting effects when it gets busy" - the update
		// rate a client is actually served, against the rate that was asked for -
		// could not be read on the listen server most testing happens on.
		const bool statsDue = serverTime >= nextAsyncStatsTime;
		if ( statsDue ) {
			for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
				serverClient_t &statsClient = clients[i];
				if ( statsClient.clientState != SCS_INGAME || i == localClientNum ) {
					continue;
				}
				if ( statsClient.statsSnapshotsSent > 0 || statsClient.statsSendsRefusedByRate > 0 ) {
					common->Printf( "client %d: %d snapshots/s (asked %d), avg %d bytes, %d refused by rate, cap %d B/s, "
									"%d late commands\n",
									i, statsClient.statsSnapshotsSent,
									1000 / Max( 1, idAsyncNetwork::serverSnapshotDelay.GetInteger() ),
									statsClient.statsSnapshotsSent > 0 ?
										statsClient.statsSnapshotBytes / statsClient.statsSnapshotsSent : 0,
									statsClient.statsSendsRefusedByRate,
									statsClient.channel.GetMaxOutgoingRate(), statsClient.statsLateUsercmds );
				}
				statsClient.statsSnapshotsSent = 0;
				statsClient.statsSnapshotBytes = 0;
				statsClient.statsSendsRefusedByRate = 0;
				statsClient.statsLateUsercmds = 0;
			}
		}

		// dedicated will verbose to console
		if ( idAsyncNetwork::serverDedicated.GetBool() && statsDue ) {
			common->Printf( "delay = %d msec, total outgoing rate = %d KB/s, total incoming rate = %d KB/s\n", GetDelay(), 
							GetOutgoingRate() >> 10, GetIncomingRate() >> 10 );

			for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {

				outgoingRate = GetClientOutgoingRate( i );
				incomingRate = GetClientIncomingRate( i );
				outgoingCompression = GetClientOutgoingCompression( i );
				incomingCompression = GetClientIncomingCompression( i );

				if ( outgoingRate != -1 && incomingRate != -1 ) {
					common->Printf( "client %d: out rate = %d B/s (% -2.1f%%), in rate = %d B/s (% -2.1f%%)\n",
									i, outgoingRate, outgoingCompression, incomingRate, incomingCompression );
				}
			}

			idStr msg;
			GetAsyncStatsAvgMsg( msg );
			common->Printf( "%s\n", msg.c_str() );
		}

		if ( statsDue ) {
			nextAsyncStatsTime = serverTime + 1000;
		}
	}

	idAsyncNetwork::serverMaxClientRate.ClearModified();
}

/*
==================
idAsyncServer::PacifierUpdate
==================
*/
void idAsyncServer::PacifierUpdate( void ) {
	int i;

	if ( !IsActive() ) {
		return;
	}
	realTime = Sys_Milliseconds();
	ProcessConnectionLessMessages( true );
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		if ( clients[i].clientState >= SCS_PUREWAIT ) {
			if ( clients[i].channel.UnsentFragmentsLeft() ) {
				clients[i].channel.SendNextFragment( serverPort, serverTime );
			} else {
				SendEmptyToClient( i );
			}
		}
	}
}

/*
==================
idAsyncServer::PrintOOB
==================
*/
void idAsyncServer::PrintOOB( const netadr_t to, int opcode, const char *string ) {
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "print" );
	outMsg.WriteLong( opcode );
	outMsg.WriteString( string );
	serverPort.SendPacket( to, outMsg.GetData(), outMsg.GetSize() );
}

/*
==================
idAsyncServer::MasterHeartbeat
==================
*/
void idAsyncServer::MasterHeartbeat( bool force ) {
	if ( idAsyncNetwork::LANServer.GetBool() ) {
		if ( force ) {
			common->Printf( "net_LANServer is enabled. Not sending heartbeats\n" );
		}
		return;
	}
	if ( force ) {
		nextHeartbeatTime = 0;
		// openQ4: a forced heartbeat comes with a map start or from the console, where
		// a slow lookup does not show. Try again the masters that did not resolve.
		idAsyncNetwork::RetryMasterAddresses();
	}
	// not yet
	if ( serverTime < nextHeartbeatTime ) {
		return;
	}
	nextHeartbeatTime = serverTime + HEARTBEAT_MSEC;
	for ( int i = 0 ; i < MAX_MASTER_SERVERS ; i++ ) {
		netadr_t adr;
		if ( idAsyncNetwork::GetMasterAddress( i, adr ) ) {
			common->Printf( "Sending heartbeat to %s\n", Sys_NetAdrToString( adr ) );
			idBitMsg outMsg;
			byte msgBuf[ MAX_MESSAGE_SIZE ];
			outMsg.Init( msgBuf, sizeof( msgBuf ) );
			outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
			outMsg.WriteString( "heartbeat" );
			serverPort.SendPacket( adr, outMsg.GetData(), outMsg.GetSize() );
		}
	}
}

/*
===============
idAsyncServer::SendEnterGameToClient
===============
*/
void idAsyncServer::SendEnterGameToClient( int clientNum ) {
	idBitMsg	msg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];

	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( SERVER_RELIABLE_MESSAGE_ENTERGAME );
	SendReliableMessage( clientNum, msg );
}

/*
===============
idAsyncServer::UpdateAsyncStatsAvg
===============
*/
void idAsyncServer::UpdateAsyncStatsAvg( void ) {
	stats_average_sum -= stats_outrate[ stats_current ];
	stats_outrate[ stats_current ] = idAsyncNetwork::server.GetOutgoingRate();
	if ( stats_outrate[ stats_current ] > stats_max ) {
		stats_max = stats_outrate[ stats_current ];
		stats_max_index = stats_current;
	} else if ( stats_current == stats_max_index ) {
		// find the new max
		int i;
		stats_max = 0;
		for ( i = 0; i < stats_numsamples ; i++ ) {
			if ( stats_outrate[ i ] > stats_max ) {
				stats_max = stats_outrate[ i ];
				stats_max_index = i;
			}
		}
	}
	stats_average_sum += stats_outrate[ stats_current ];
	stats_current++; stats_current %= stats_numsamples;
}

/*
===============
idAsyncServer::GetAsyncStatsAvgMsg
===============
*/
void idAsyncServer::GetAsyncStatsAvgMsg( idStr &msg ) {
	msg = va( "avrg out: %d B/s - max %d B/s ( over %d ms )", stats_average_sum / stats_numsamples, stats_max, idAsyncNetwork::serverSnapshotDelay.GetInteger() * stats_numsamples );
}

/*
===============
idAsyncServer::ProcessDownloadRequestMessage
===============
*/
void idAsyncServer::ProcessDownloadRequestMessage( const netadr_t from, const idBitMsg &msg ) {
	int			challenge, clientId, iclient, numPaks, i;
	int			dlGamePak;
	int			dlPakChecksum;
	int			dlSize[ MAX_PURE_PAKS ] = {};	// sizes; slot 0 is intentionally empty when no game pak is requested
	idStrList	pakNames;					// relative path
	idStrList	pakURLs;					// game URLs
	char		pakbuf[ MAX_STRING_CHARS ];
	idStr		paklist;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	byte		tmpBuf[ MAX_MESSAGE_SIZE ];
	idBitMsg	outMsg, tmpMsg;
	int			dlRequest;
	int			voidSlots = 0;				// to count and verbose the right number of paks requested for downloads

	if ( msg.GetRemainingReadBits() < 80 ) {
		return;
	}
	challenge = msg.ReadLong();
	clientId = msg.ReadShort();
	dlRequest = msg.ReadLong();

	if ( ( iclient = ValidateChallenge( from, challenge, clientId ) ) == -1 ) {
		return;
	}

	if ( challenges[ iclient ].authState != CDK_PUREWAIT ) {
		common->DPrintf( "client %s: got download request message, not in CDK_PUREWAIT\n", Sys_NetAdrToString( from ) );
		return;
	}
	if ( !AllowConnectionlessResponse( from, false ) ) {
		return;
	}
	
	// the first token of the pak names list passed to the game will be empty if no game pak is requested
	dlGamePak = msg.ReadLong();
	if ( dlGamePak ) {
		if ( !( dlSize[ 0 ] = fileSystem->ValidateDownloadPakForChecksum( dlGamePak, pakbuf, true ) ) ) {
			common->Warning( "client requested unknown game pak 0x%x", dlGamePak );
			pakbuf[ 0 ] = '\0';
			voidSlots++;
		}
	} else {
		pakbuf[ 0 ] = '\0';
		voidSlots++;
	}
	pakNames.Append( pakbuf );
	numPaks = 1;

	// read the checksums, build path names and pass that to the game code
	dlPakChecksum = msg.ReadLong();
	while ( dlPakChecksum && !msg.IsReadOverflowed() ) {
		if ( numPaks >= MAX_PURE_PAKS ) {
			common->Warning( "client requested too many download paks" );
			return;
		}
		if ( !( dlSize[ numPaks ] = fileSystem->ValidateDownloadPakForChecksum( dlPakChecksum, pakbuf, false ) ) ) {
			// we pass an empty token to the game so our list doesn't get offset
			common->Warning( "client requested an unknown pak 0x%x", dlPakChecksum );
			pakbuf[ 0 ] = '\0';
			voidSlots++;
		}
		pakNames.Append( pakbuf );
		numPaks++;
		dlPakChecksum = msg.ReadLong();
	}
	if ( msg.IsReadOverflowed() ) {
		common->Warning( "client download request message truncated" );
		return;
	}

	for ( i = 0; i < pakNames.Num(); i++ ) {
		if ( i > 0 ) {
			paklist += ";";
		}
		paklist += pakNames[ i ].c_str();
	}

	// read the message and pass it to the game code
	common->DPrintf( "got download request for %d paks - %s\n", numPaks - voidSlots, paklist.c_str() );

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "downloadInfo" );
	outMsg.WriteLong( dlRequest );
	if ( !game->DownloadRequest( Sys_NetAdrToString( from ), challenges[ iclient ].guid, paklist.c_str(), pakbuf ) ) {
		common->DPrintf( "game: no downloads\n" );
		outMsg.WriteByte( SERVER_DL_NONE );
		serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
		return;
	}

	char *token, *next;
	int type = 0;

	token = pakbuf;
	next = strchr( token, ';' );
	while ( token ) {
		if ( next ) {
			*next = '\0';
		}
		
		if ( type == 0 ) {
			type = atoi( token );
		} else if ( type == SERVER_DL_REDIRECT ) {
			common->DPrintf( "download request: redirect to URL %s\n", token );
			outMsg.WriteByte( SERVER_DL_REDIRECT );
			outMsg.WriteString( token );
			serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
			return;
		} else if ( type == SERVER_DL_LIST ) {
			pakURLs.Append( token );
		} else {
			common->DPrintf( "wrong op type %d\n", type );
			next = token = NULL;
		}
		
		if ( next ) {
			token = next + 1;
			next = strchr( token, ';' );
		} else {
			token = NULL;
		}
	}

	if ( type == SERVER_DL_LIST ) {
		if ( pakURLs.Num() > pakNames.Num() ) {
			common->Warning( "game returned %d download URLs for only %d requested paks", pakURLs.Num(), pakNames.Num() );
			outMsg.WriteByte( SERVER_DL_NONE );
			serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
			return;
		}
		int totalDlSize = 0;
		int numActualPaks = 0;
		
		// put the answer packet together
		outMsg.WriteByte( SERVER_DL_LIST );			
		
		tmpMsg.Init( tmpBuf, MAX_MESSAGE_SIZE );

		for ( i = 0; i < pakURLs.Num(); i++ ) {
			tmpMsg.BeginWriting();
			if ( dlSize[ i ] <= 0 || !pakURLs[ i ].Length() || totalDlSize > idMath::INT_MAX - dlSize[ i ] ) {
				if ( dlSize[ i ] > 0 && pakURLs[ i ].Length() && totalDlSize > idMath::INT_MAX - dlSize[ i ] ) {
					common->Warning( "download response exceeds the supported total size; omitting '%s'", pakNames[ i ].c_str() );
				}
				// still send the relative path so the client knows what it missed
				tmpMsg.WriteByte( SERVER_PAK_NO );
				tmpMsg.WriteString( pakNames[ i ] );
			} else {
				totalDlSize += dlSize[ i ];
				numActualPaks++;
				tmpMsg.WriteByte( SERVER_PAK_YES );
				tmpMsg.WriteString( pakNames[ i ] );
				tmpMsg.WriteString( pakURLs[ i ] );
				tmpMsg.WriteLong( dlSize[ i ] );
			}
			
			// keep last 5 bytes for an 'end of message' - SERVER_PAK_END and the totalDlSize long
			if ( outMsg.GetRemainingSpace() - tmpMsg.GetSize() > 5 ) {
				outMsg.WriteData( tmpMsg.GetData(), tmpMsg.GetSize() );
			} else {
				outMsg.WriteByte( SERVER_PAK_END );
				break;
			}
		}
		if ( i == pakURLs.Num() ) {
			// put a closure even if size not exceeded
			outMsg.WriteByte( SERVER_PAK_END );
		}
		common->DPrintf( "download request: download %d paks, %d bytes\n", numActualPaks, totalDlSize );

		serverPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
	}
}

// jmarshall
/*
===============
idAsyncServer::ServerSetBotUserCommand
===============
*/
int idAsyncServer::ServerSetBotUserCommand(int clientNum, int frameNum, const usercmd_t& cmd) {
	(void)frameNum;
	if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
		return -1;
	}
	usercmd_t realcmd;

	// Ensure this client is a bot.
	if (clients[clientNum].channel.GetRemoteAddress().type != NA_BOT)
		return -1;

	realcmd = cmd;
	realcmd.gameTime = gameTime;
	realcmd.duplicateCount = 0;

	int index = gameFrame & (MAX_USERCMD_BACKUP - 1);
	userCmds[index][clientNum] = realcmd;

	return 1;
}

/*
===============
idAsyncServer::AllocOpenClientSlotForAI
===============
*/
int idAsyncServer::AllocOpenClientSlotForAI(const char* botName, int maxPlayersOnServer) {
	int numActivePlayers = 0;
	int botClientId = -1;
	idDict spawnArgs;

	// Check to see how many active players we have.
	for (int i = 0; i < MAX_ASYNC_CLIENTS; i++)
	{
		if (clients[i].clientState >= SCS_PUREWAIT)
		{
			numActivePlayers++;
		}
	}

	if (numActivePlayers >= maxPlayersOnServer) {
		common->Warning("idAsyncServer::AllocateClientSlotForBot: No open slots for bot\n");
		return -1;
	}

	// Find a free slot for the bot.
	for (int i = 0; i < MAX_ASYNC_CLIENTS; i++)
	{
		if (clients[i].clientState == SCS_FREE)
		{
			botClientId = i;
			break;
		}
	}

	if (botClientId == -1)
	{
		common->Warning("idAsyncServer::AllocateClientSlotForBot: Invalid client number\n");
		return -1;
	}

	idAsyncServer::InitLocalClient(botClientId, true);

	// Set all the spawn args for the new bot.
	spawnArgs.Set("ui_name", botName);

	// Init the new client, and broadcast it to the rest of the players.
	game->ServerClientBegin(botClientId, true, botName);
	idAsyncServer::SendUserInfoBroadcast(botClientId, spawnArgs, true);

	// openQ4: hand back the slot that was actually allocated.  The game side
	// needs it to drive this bot's user commands, and it used to get a bare 1.
	return botClientId;
}
// jmarshall end
