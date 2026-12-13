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

#include "../ArenaCampaign.h"
#include "../Session_local.h"
#include "../Updater.h"
#include "../../sys/NetworkEndpoint.h"
#include "../../sys/URLPolicy.h"

#include <cstdint>

static const int ASYNC_CLIENT_MAX_NETWORK_TIME = idMath::INT_MAX - 65536;
static const int ASYNC_CLIENT_MAX_PREDICTION_MSEC = 60000;

static ID_INLINE int AsyncClient_MaxNetworkGameFrame() {
	const std::int64_t msecNumerator = common->GetUserCmdMsecNumerator();
	const std::int64_t msecDenominator = common->GetUserCmdMsecDenominator();
	const std::int64_t legacyTickMsec = common->GetUserCmdMSec();
	if ( msecNumerator <= 0 || msecDenominator <= 0 || legacyTickMsec <= 0 ) {
		return 0;
	}

	// Both exact-tic and legacy integer-tic conversions are used below. Leave
	// one frame of headroom for GetUserCmdTime( frame + 1 ) as well.
	const std::int64_t exactLimit =
		( static_cast<std::int64_t>( ASYNC_CLIENT_MAX_NETWORK_TIME ) * msecDenominator ) / msecNumerator;
	const std::int64_t legacyLimit =
		static_cast<std::int64_t>( ASYNC_CLIENT_MAX_NETWORK_TIME ) / legacyTickMsec;
	const std::int64_t maximumFrame = ( exactLimit < legacyLimit ? exactLimit : legacyLimit ) - 1;
	return maximumFrame > 0 ? static_cast<int>( maximumFrame ) : 0;
}

static ID_INLINE bool AsyncClient_ValidNetworkTiming( int gameFrame, int gameTime ) {
	if ( gameFrame < 0 || gameFrame > AsyncClient_MaxNetworkGameFrame() ||
		 gameTime < 0 || gameTime > ASYNC_CLIENT_MAX_NETWORK_TIME ) {
		return false;
	}
	// openQ4: a server's game time is its game frame on the tick ladder: one
	// GetUserCmdMSec() a frame as openQ4 labels it, or the exact ladder, which gains
	// under a millisecond a frame on that. The two were only bounded separately, and
	// the client replays every frame from the snapshot's to its own, so a snapshot
	// naming frame 0 beside a current game time made it replay the whole match's
	// frames, each time one came.
	const std::int64_t frameMsec = common->GetUserCmdMSec();
	const std::int64_t earliest = static_cast<std::int64_t>( gameFrame ) * frameMsec;
	const std::int64_t latest = static_cast<std::int64_t>( gameFrame + 1 ) * ( frameMsec + 1 );
	return gameTime >= earliest && gameTime <= latest;
}

static void AsyncClient_StopAfterMalformedSnapshot() {
	// ClientReadSnapshot may already have published timing, entities, or PVS state
	// before a later field proves that the packet is malformed.  Disconnecting the
	// channel alone leaves that partially updated map available to the remainder of
	// the outer frame, so tear down the loaded session immediately.
	arenaCampaign.AbortMatch();
	session->Stop();
	session->StartMenu();
}

/*
==================
AsyncClient_StopAfterProtocolError

openQ4: a message from the server that cannot be read ends the session. These
places used to close the channel alone, which left the loaded map in place with no
connection: the session then ran it as a single-player game, on a client game
holding one user command for all its players, with nothing on screen to say the
server was gone.
==================
*/
static void AsyncClient_StopAfterProtocolError() {
	arenaCampaign.AbortMatch();
	session->Stop();
	session->StartMenu();
}

// openQ4: a message box answers NULL when another is already up or when it is
// closed from outside (idSessionLocal::StopBox), and its first character was read
// regardless.
static ID_INLINE bool AsyncClient_Answered( const char *answer ) {
	return answer != NULL && answer[0] != '\0';
}

static idCVar net_clientSnapshotDropProbe( "net_clientSnapshotDropProbe", "0", CVAR_SYSTEM | CVAR_INTEGER | CVAR_CHEAT,
	"development probe: discard every Nth snapshot, as the channel discards one that arrives after a later one, so a client "
	"can be tested across single missed snapshots; 0 for none; requires cheats", 0, 64 );

/*
==================
AsyncClient_DiscardSnapshotForProbe

openQ4: under jitter the channel drops a snapshot that arrives after a later one, so a
client routinely reads a snapshot across one it missed. This discards every Nth snapshot
before any of it is read, as that loss does; the next snapshot's delta comes from the last
one the client acknowledged, as after a real loss.
==================
*/
static bool AsyncClient_DiscardSnapshotForProbe() {
	static int snapshotsSinceDiscard = 0;
	const int every = net_clientSnapshotDropProbe.GetInteger();
	if ( every < 2 ) {
		snapshotsSinceDiscard = 0;
		return false;
	}
	if ( ++snapshotsSinceDiscard < every ) {
		return false;
	}
	snapshotsSinceDiscard = 0;
	common->Printf( "SNAPSHOT_DROP_PROBE discarded a snapshot\n" );
	return true;
}

static ID_INLINE int AsyncClient_MaxPredictionMsec() {
	return idMath::ClampInt( 0, ASYNC_CLIENT_MAX_PREDICTION_MSEC,
		idAsyncNetwork::clientMaxPrediction.GetInteger() );
}

static ID_INLINE int AsyncClient_NextGameFrameMsec( int gameFrame ) {
	return common->GetUserCmdDeltaMsec( gameFrame + 1 );
}

static ID_INLINE int AsyncClient_ConfiguredPredictionMsec( int gameFrame ) {
	// Preserve the legacy default as "one exact tic" instead of a literal 16 ms.
	if ( idAsyncNetwork::clientPrediction.GetInteger() == 16 ) {
		return Min( AsyncClient_NextGameFrameMsec( gameFrame ), AsyncClient_MaxPredictionMsec() );
	}
	return idMath::ClampInt( 0, AsyncClient_MaxPredictionMsec(),
		idAsyncNetwork::clientPrediction.GetInteger() );
}

// The longest frame the configured target covers without a margin: the target itself,
// plus the tic its median already spans (PredictionMargin.h).
static ID_INLINE int AsyncClient_PredictionCoverMsec( int gameFrame ) {
	return AsyncClient_ConfiguredPredictionMsec( gameFrame ) + AsyncClient_NextGameFrameMsec( gameFrame );
}

// openQ4: commands a user command packet carries. A frame longer than a tic makes
// several commands at once and sends each in its own packet, all in the same
// instant. A link with jitter delivers such a burst in any order, and the server's
// channel discards every packet older than the newest it has taken. With each packet
// carrying only net_clientUsercmdBackup earlier commands, the first commands of a
// burst of more than that were then lost outright, however early they would have
// arrived, and the server repeated the command before them. Each packet of a burst
// now also carries the commands the burst has already sent, so whichever arrives
// first holds the whole burst.
static ID_INLINE int AsyncClient_UsercmdsPerPacket( int backupUsercmds, int sentThisFrame ) {
	const int requested = idMath::ClampInt( 0, MAX_USERCMD_PACKET_COMMANDS - 1, backupUsercmds ) + 1;
	const int burst = requested + ( sentThisFrame > 0 ? sentThisFrame : 0 );
	return burst < MAX_USERCMD_PACKET_COMMANDS ? burst : MAX_USERCMD_PACKET_COMMANDS;
}

static ID_INLINE bool AsyncClient_SameEndpoint( const netadr_t &left, const netadr_t &right ) {
	return left.port == right.port && Sys_CompareNetAdrBase( left, right );
}

static ID_INLINE std::uint32_t AsyncClient_Elapsed( int now, int then ) {
	return static_cast<std::uint32_t>( now ) - static_cast<std::uint32_t>( then );
}

static bool AsyncClient_SecureConnectionId( int &identifier ) {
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

static const int RCON2_CLIENT_TIMEOUT_MSEC = 10000;
static const int RCON2_CLIENT_RESEND_MSEC = 1000;

static bool AsyncClient_IsWindowsDevicePathSegment( const char *segment, int segmentLength ) {
	int stemLength = 0;
	while ( stemLength < segmentLength && segment[ stemLength ] != '.' ) {
		stemLength++;
	}

	if ( stemLength == 3 ) {
		return idStr::Icmpn( segment, "con", 3 ) == 0 ||
			idStr::Icmpn( segment, "prn", 3 ) == 0 ||
			idStr::Icmpn( segment, "aux", 3 ) == 0 ||
			idStr::Icmpn( segment, "nul", 3 ) == 0;
	}

	const bool portPrefix = stemLength >= 4 &&
		( idStr::Icmpn( segment, "com", 3 ) == 0 || idStr::Icmpn( segment, "lpt", 3 ) == 0 );
	if ( !portPrefix ) {
		return false;
	}

	const unsigned char digit = static_cast<unsigned char>( segment[ 3 ] );
	if ( stemLength == 4 ) {
		return ( digit >= '1' && digit <= '9' ) || digit == 0xB9 || digit == 0xB2 || digit == 0xB3;
	}

	return stemLength == 5 && digit == 0xC2 &&
		( static_cast<unsigned char>( segment[ 4 ] ) == 0xB9 ||
		  static_cast<unsigned char>( segment[ 4 ] ) == 0xB2 ||
		  static_cast<unsigned char>( segment[ 4 ] ) == 0xB3 );
}

static bool AsyncClient_IsSafeDownloadPath( const char *path ) {
	if ( path == NULL || path[ 0 ] == '\0' || path[ 0 ] == '/' || path[ 0 ] == '\\' ) {
		return false;
	}

	const char *segmentStart = path;
	for ( const char *scan = path; ; scan++ ) {
		const char c = *scan;
		if ( c == '\\' || c == ':' ) {
			return false;
		}
		if ( c != '\0' && ( static_cast<unsigned char>( c ) < 32 ||
			 c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' ) ) {
			return false;
		}
		if ( c != '/' && c != '\0' ) {
			continue;
		}

		const int segmentLength = static_cast<int>( scan - segmentStart );
		if ( segmentLength == 0 ||
			 ( segmentLength == 1 && segmentStart[ 0 ] == '.' ) ||
			 ( segmentLength == 2 && segmentStart[ 0 ] == '.' && segmentStart[ 1 ] == '.' ) ||
			 segmentStart[ 0 ] == ' ' ||
			 segmentStart[ segmentLength - 1 ] == '.' || segmentStart[ segmentLength - 1 ] == ' ' ) {
			return false;
		}
		if ( AsyncClient_IsWindowsDevicePathSegment( segmentStart, segmentLength ) ) {
			return false;
		}
		if ( c == '\0' ) {
			return segmentLength > 4 && idStr::Icmp( scan - 4, ".pk4" ) == 0;
		}
		segmentStart = scan + 1;
	}
}

static void AsyncClient_CloseBackgroundDownloadFile( backgroundDownload_t &download ) {
	if ( !download.completed.load() ) {
		download.url.status.store( DL_ABORTING );
		while ( !download.completed.load() ) {
			Sys_Sleep( 10 );
		}
	}
	idFile *file = download.f;
	download.f = NULL;
	if ( file != NULL ) {
		fileSystem->CloseFile( file );
	}
}

const int SETUP_CONNECTION_RESEND_TIME	= 1000;
// getInfo requests a challenge answer naming another game directory waits for
// before it is followed without knowing the server's protocol.
const int CONNECT_PROTOCOL_INFO_REQUESTS	= 3;
const int EMPTY_RESEND_TIME				= 500;
const int PREDICTION_FAST_ADJUST		= 4;
// the most UpdateTime gives one frame: a longer stall loses the rest
const int CLIENT_FRAME_CLAMP_MSEC		= 100;
// how long the server must have been silent before a disconnect without the
// connection's key ends the session
const int UNKEYED_DISCONNECT_SILENCE	= 3000;


/*
==================
idAsyncClient::idAsyncClient
==================
*/
idAsyncClient::idAsyncClient( void ) {
	guiNetMenu = NULL;
	resumeReconnectTime = 0;
	hasSavedSyncedCVars = false;
	Clear();
}

bool idAsyncClient::IsActive( void ) const {
	return active || idAsyncNetwork::multiViewDemo.IsPlaying();
}

static idCVar net_resumeReconnect( "net_resumeReconnect", "1", CVAR_SYSTEM | CVAR_BOOL | CVAR_ARCHIVE | CVAR_NOCHEAT,
	"reconnect to the server after the app returns from the background if the connection did not survive" );
static idCVar net_resumeProbe( "net_resumeProbe", "5000", CVAR_SYSTEM | CVAR_INTEGER | CVAR_NOCHEAT,
	"after a return from the background, milliseconds without a packet before reconnecting", 1000, 30000 );

/*
==================
idAsyncClient::ApplicationResumed

ui-visual-design.md 13.6: after a stay in the background multiplayer
reconnects or shows a connection-lost state. The server drops a silent client
after its time-out; waiting out ours meant a frozen game for 40 seconds. A
stay longer than the time-out reconnects at once. After a shorter one the
backlog queued while away is dropped, so only a packet the server sends now
proves the connection; without one in net_resumeProbe ms, reconnect. A failed
reconnect reports the lost connection as any failed connect does.
==================
*/
void idAsyncClient::ApplicationResumed( int suspendedMs ) {
	resumeProbeTime = -1;
	if ( !active || clientState < CS_CONNECTED || !net_resumeReconnect.GetBool() || idAsyncNetwork::server.IsActive()
			|| idAsyncNetwork::multiViewDemo.IsPlaying() ) {
		return;
	}
	// Whatever queued while away is stale, including a disconnect the server
	// sent when it dropped the client.
	ClearPendingPackets();
	if ( suspendedMs >= idAsyncNetwork::clientServerTimeout.GetInteger() * 1000 ) {
		ResumeReconnect( va( "away %d s, beyond the time-out", suspendedMs / 1000 ) );
		return;
	}
	resumeProbeTime = clientTime;
	common->Printf( "Network: back from %d ms in the background; awaiting the server\n", suspendedMs );
}

void idAsyncClient::ResumeReconnect( const char *reason ) {
	resumeProbeTime = -1;
	resumeReconnectTime = Sys_Milliseconds();
	common->Printf( "Network: reconnecting after the background (%s)\n", reason );
	cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "reconnect\n" );
}

// The server that dropped the client can still answer the old channel with a
// disconnect while the new connection is being set up; that must not end the
// reconnect behind a message box. Only before the new connection exists, and
// only briefly after the reconnect began.
bool idAsyncClient::StaleDisconnectAfterResume( void ) const {
	return resumeReconnectTime != 0 && clientState < CS_CONNECTED
		&& Sys_Milliseconds() - resumeReconnectTime < 10000;
}

// True once a reconnect is on its way: the frame stops there.
bool idAsyncClient::CheckResume( void ) {
	if ( resumeProbeTime < 0 ) {
		return false;
	}
	// Strictly later: the first frame back reads the backlog before the session
	// reports the return, at the same client time.
	if ( lastPacketTime > resumeProbeTime ) {
		common->Printf( "Network: the connection survived the background\n" );
		resumeProbeTime = -1;
		return false;
	}
	if ( clientTime - resumeProbeTime < net_resumeProbe.GetInteger() ) {
		return false;
	}
	ResumeReconnect( "no packet since the return" );
	return true;
}

int idAsyncClient::GetLocalClientNum( void ) const {
	// openQ4 MP-22: a recording of a player's own view plays as that player's slot
	return idAsyncNetwork::multiViewDemo.IsPlaying() ? idAsyncNetwork::multiViewDemo.GetPlaybackLocalClient() : clientNum;
}

/*
==================
idAsyncClient::Clear
==================
*/
void idAsyncClient::Clear( void ) {
	active = false;
	realTime = 0;
	clientTime = 0;
	clientId = 0;
	clientDataChecksum = 0;
	clientNum = 0;
	clientState = CS_DISCONNECTED;
	clientPrediction = 0;
	clientPredictTime = 0;
	memset( connectCandidates, 0, sizeof( connectCandidates ) );
	connectCandidateCount = 0;
	connectCandidateIndex = 0;
	connectChallengesSent = 0;
	connectInfoRequests = 0;
	connectProtocolKnown = false;
	connectChallengeDeferred = false;
	deferredServerInfo = false;
	serverId = 0;
	serverChallenge = 0;
	serverMessageSequence = 0;
	lastConnectTime = -9999;
	lastEmptyTime = -9999;
	lastPacketTime = -9999;
	resumeProbeTime = -1;
	lastSnapshotTime = -9999;
	snapshotGameFrame = 0;
	snapshotGameTime = 0;
	snapshotSequence = 0;
	gameInitId = GAME_INIT_ID_INVALID;
	gameFrame = 0;
	gameTimeResidual = 0;
	gameTime = 0;
	predictionMargin.Clear();
	usercmdsSentThisFrame = 0;
	memset( userCmds, 0, sizeof( userCmds ) );
	backgroundDownload.completed = true;
	backgroundDownload.url.expectedSize = 0;
	lastRconTime = 0;
	memset( &lastRconAddress, 0, sizeof( lastRconAddress ) );
	idCrypto::SecureZero( &rcon2Request, sizeof( rcon2Request ) );
	rcon2Request.state = RCON_REPLY_NONE;
	rconVerifyPending = false;
	rconVerifyRefused = false;
	memset( &rconVerifyAddress, 0, sizeof( rconVerifyAddress ) );
	rconVerifyTime = 0;
	lastFrameDelta = 0;

	dlRequest = -1;
	dlCount = -1;
	memset( dlChecksums, 0, sizeof( int ) * MAX_PURE_PAKS );
	currentDlSize = 0;
	totalDlSize = 0;
}

/*
==================
idAsyncClient::RestoreSyncedCVars
==================
*/
void idAsyncClient::RestoreSyncedCVars( void ) {
	if ( !hasSavedSyncedCVars ) {
		return;
	}
	if ( cvarSystem != NULL ) {
		cvarSystem->SetCVarsFromDictByFlags( savedSyncedCVars, CVAR_NETWORKSYNC );
	}
	savedSyncedCVars.Clear();
	hasSavedSyncedCVars = false;
}

/*
==================
idAsyncClient::Shutdown
==================
*/
void idAsyncClient::Shutdown( void ) {
	RestoreSyncedCVars();
	guiNetMenu = NULL;
	backgroundDownload.url.url.Clear();
	dlList.Clear();
}

/*
==================
idAsyncClient::InitPort
==================
*/
bool idAsyncClient::InitPort( void ) {
	// if this is the first time we connect to a server, open the UDP port
	if ( !clientPort.GetPort() ) {
		if ( !clientPort.InitForPort( PORT_ANY ) ) {
			common->Printf( "Couldn't open client network port.\n" );
			return false;
		}
	}
	// maintain it valid between connects and ui manager reloads
	guiNetMenu = uiManager->FindGui( "guis/netmenu.gui", true, false, true );

	return true;
}

/*
==================
idAsyncClient::ClosePort
==================
*/
void idAsyncClient::ClosePort( void ) {
	ClearRemoteConsoleRequest();
	clientPort.Close();
}

/*
==================
idAsyncClient::ClearPendingPackets
==================
*/
void idAsyncClient::ClearPendingPackets( void ) {
	int			size;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	from;

	while( clientPort.GetPacket( from, msgBuf, size, sizeof( msgBuf ) ) ) {
	}
}

/*
==================
idAsyncClient::HandleGuiCommandInternal
==================
*/
const char* idAsyncClient::HandleGuiCommandInternal( const char *cmd ) {
	if ( !idStr::Cmp( cmd, "abort" ) || !idStr::Cmp( cmd, "pure_abort" ) ) {
		common->DPrintf( "connection aborted\n" );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		return "";
	} else {
		common->DWarning( "idAsyncClient::HandleGuiCommand: unknown cmd %s", cmd );
	}
	return NULL;
}

/*
==================
idAsyncClient::HandleGuiCommand
==================
*/
const char* idAsyncClient::HandleGuiCommand( const char *cmd ) {
	return idAsyncNetwork::client.HandleGuiCommandInternal( cmd );
}

/*
==================
idAsyncClient::ConnectToServer
==================
*/
void idAsyncClient::ConnectToServer( const netadr_t adr ) {
	// shutdown any current game. that includes network disconnect
	// A console connect/reconnect can arrive during Arena's pre-server entrance,
	// or replace its loopback client. Release that campaign transaction before
	// Stop dismantles the session so its temporary multiplayer settings cannot
	// survive into the remote connection.
	arenaCampaign.AbortMatch();
	session->Stop();

	if ( !InitPort() ) {
		return;
	}

	if ( cvarSystem->GetCVarBool( "net_serverDedicated" ) ) {
		common->Printf( "Can't connect to a server as dedicated\n" );
		return;
	}

	// trash any currently pending packets
	ClearPendingPackets();
	
	serverAddress = adr;

	// clear the client state
	Clear();

	// A numeric address, a server-list entry or a reconnect is one candidate;
	// ConnectToServer( const char * ) installs a host name's others afterwards.
	connectCandidates[0] = adr;
	connectCandidateCount = 1;
	connectCandidateIndex = 0;
	connectChallengesSent = 0;
	connectInfoRequests = 0;
	connectProtocolKnown = false;
	connectChallengeDeferred = false;

	// Keep the legacy 15-bit wire field but remove the predictable clock seed.
	if ( !AsyncClient_SecureConnectionId( clientId ) ) {
		common->Warning( "OS secure random unavailable; connection attempt cancelled" );
		return;
	}

	// calculate a checksum on some of the essential data used
	clientDataChecksum = declManager->GetChecksum();
	common->DPrintf( "Client decl checksum: 0x%08x\n", static_cast<unsigned int>( clientDataChecksum ) );

	// start challenging the server
	clientState = CS_CHALLENGING;

	active = true;

	guiNetMenu = uiManager->FindGui( "guis/netmenu.gui", true, false, true );
	guiNetMenu->SetStateString( "status", va( common->GetLanguageDict()->GetString( "#str_06749" ), Sys_NetAdrToString( adr ) ) );
	session->SetGUI( guiNetMenu, HandleGuiCommand );
}

/*
==================
idAsyncClient::Reconnect
==================
*/
void idAsyncClient::Reconnect( void ) {
	ConnectToServer( serverAddress );
}

/*
==================
idAsyncClient::ConnectToServer
==================
*/
void idAsyncClient::ConnectToServer( const char *address ) {
	int serverNum;
	netadr_t candidates[MAX_CONNECT_CANDIDATES];
	int candidateCount = 0;

	if ( idStr::IsNumeric( address ) ) {
		serverNum = atoi( address );
		if ( serverNum < 0 || serverNum >= serverList.Num() ) {
			session->MessageBox( MSG_OK, va( common->GetLanguageDict()->GetString( "#str_06733" ), serverNum ), common->GetLanguageDict()->GetString( "#str_06735" ), true );
			return;
		}
		candidates[0] = serverList[ serverNum ].adr;
		candidateCount = 1;
	} else {
		// A host name can carry several A and AAAA records. The first is the one
		// Sys_StringToNetAdr always chose; the others are tried in turn if it
		// never answers (SetupConnection).
		candidateCount = Sys_StringToNetAdrCandidates( address, candidates, MAX_CONNECT_CANDIDATES, true );
		if ( candidateCount <= 0 ) {
			session->MessageBox( MSG_OK, va( common->GetLanguageDict()->GetString( "#str_06734" ), address ), common->GetLanguageDict()->GetString( "#str_06735" ), true );
			return;
		}
	}
	for ( int i = 0; i < candidateCount; i++ ) {
		if ( !candidates[ i ].port ) {
			candidates[ i ].port = PORT_SERVER;
		}
	}

	common->Printf( "\"%s\" resolved to %s\n", address, Sys_NetAdrToString( candidates[ 0 ] ) );
	for ( int i = 1; i < candidateCount; i++ ) {
		common->Printf( "  alternative address %d of %d: %s\n", i + 1, candidateCount, Sys_NetAdrToString( candidates[ i ] ) );
	}

	ConnectToServer( candidates[ 0 ] );
	if ( !active || clientState != CS_CHALLENGING ) {
		return;
	}
	for ( int i = 1; i < candidateCount; i++ ) {
		connectCandidates[ i ] = candidates[ i ];
	}
	connectCandidateCount = candidateCount;
}

/*
==================
idAsyncClient::DisconnectFromServer
==================
*/
void idAsyncClient::DisconnectFromServer( void ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	// openQ4 MP-22: a recording of this player's view ends with the connection
	idAsyncNetwork::multiViewDemo.OnClientGameEnded( "disconnected" );

	// openQ4: the pure lock is taken while still connecting, when the server's
	// pak list arrives. It was only released from a full connection, so an
	// attempt that ended first - a full server, a refusal, a cancelled download
	// or the player backing out - left it on: loose files and every pak the
	// server had not listed stayed hidden in the menus, in single player and
	// on the next server. A pure restart is in CS_PURERESTART by the time it
	// reconnects, and keeps the list it rebuilt.
	if ( clientState == CS_CHALLENGING || clientState == CS_CONNECTING ) {
		fileSystem->ClearPureChecksums();
	}

	if ( clientState >= CS_CONNECTED ) {
		// if we were actually connected, clear the pure list
		fileSystem->ClearPureChecksums();

		if ( game != NULL ) {
			game->ResetRconGuiStatus();
		}

		// send reliable disconnect to server
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteByte( CLIENT_RELIABLE_MESSAGE_DISCONNECT );
		msg.WriteString( "disconnect" );

		// openQ4: a full reliable queue is ordinary backpressure, not a programming
		// error, and here the connection is already being torn down - there is nothing
		// left to salvage by killing the process.  Drop the backlog and carry on.
		if ( !channel.SendReliableMessage( msg ) ) {
			common->Warning( "client->server reliable message queue is full, disconnecting without notifying the server" );
		}

		SendEmptyToServer( true );
		SendEmptyToServer( true );
		SendEmptyToServer( true );
	}

	if ( clientState != CS_PURERESTART ) {
		if ( clientState >= CS_CONNECTED ) {
			// openQ4: leaving a server resets the per-session join choice so the
			// next fresh connection presents the Welcome screen cleanly, whereas
			// map changes on the same server keep ui_joined intact (MMREX).
			cvarSystem->SetCVarBool( "ui_joined", false );
		}
		channel.Shutdown();
		clientState = CS_DISCONNECTED;
	}

	active = false;
	RestoreSyncedCVars();

	// Reset transient per-connection state while preserving serverAddress for reconnect.
	clientPrediction = 0;
	clientPredictTime = 0;
	memset( connectCandidates, 0, sizeof( connectCandidates ) );
	connectCandidateCount = 0;
	connectCandidateIndex = 0;
	connectChallengesSent = 0;
	connectInfoRequests = 0;
	connectProtocolKnown = false;
	connectChallengeDeferred = false;
	deferredServerInfo = false;
	serverId = 0;
	serverChallenge = 0;
	serverMessageSequence = 0;
	resumeProbeTime = -1;
	snapshotGameFrame = 0;
	snapshotGameTime = 0;
	snapshotSequence = 0;
	gameInitId = GAME_INIT_ID_INVALID;
	gameFrame = 0;
	gameTimeResidual = 0;
	gameTime = 0;
	predictionMargin.Clear();
	usercmdsSentThisFrame = 0;
	memset( userCmds, 0, sizeof( userCmds ) );
	AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
	backgroundDownload.completed = true;
	backgroundDownload.url.expectedSize = 0;
	backgroundDownload.url.url.Clear();
	dlList.Clear();
	dlRequest = -1;
	dlCount = -1;
	memset( dlChecksums, 0, sizeof( int ) * MAX_PURE_PAKS );
	currentDlSize = 0;
	totalDlSize = 0;
	guiNetMenu = NULL;
}

/*
==================
idAsyncClient::GetServerInfo
==================
*/
void idAsyncClient::GetServerInfo( const netadr_t adr ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	
	if ( !InitPort() ) {
		return;
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	msg.WriteString( "getInfo" );
	msg.WriteLong( serverList.GetChallenge() );	// challenge

	clientPort.SendPacket( adr, msg.GetData(), msg.GetSize() );	
}

/*
==================
idAsyncClient::GetServerInfo
==================
*/
void idAsyncClient::GetServerInfo( const char *address ) {
	netadr_t	adr;

	if ( address && *address != '\0' ) {
		if ( !Sys_StringToNetAdr( address, &adr, true ) ) {
			common->Printf( "Couldn't get server address for \"%s\"\n", address );
			return;
		}
	} else if ( active ) {
		adr = serverAddress;
	} else if ( idAsyncNetwork::server.IsActive() ) {
		// used to be a Sys_StringToNetAdr( "localhost", &adr, true ); and send a packet over loopback
		// but this breaks with net_ip ( typically, for multi-homed servers )
		idAsyncNetwork::server.PrintLocalServerInfo();
		return;
	} else {
		common->Printf( "no server found\n" );
		return;
	}

	if ( !adr.port ) {
		adr.port = PORT_SERVER;
	}

	GetServerInfo( adr );
}

/*
==================
idAsyncClient::GetLANServers
==================
*/
void idAsyncClient::GetLANServers( void ) {
	int			i;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	broadcastAddress;

	if ( !InitPort() ) {
		return;
	}

	idAsyncNetwork::LANServer.SetBool( true );

	serverList.SetupLANScan();

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	msg.WriteString( "getInfo" );
	msg.WriteLong( serverList.GetChallenge() );

	// Only .type and .port were ever assigned here, leaving the address bytes
	// and the scope id holding stack garbage that the IPv6 sweep below reads.
	memset( &broadcastAddress, 0, sizeof( broadcastAddress ) );
	broadcastAddress.type = NA_BROADCAST;
	for ( i = 0; i < MAX_SERVER_PORTS; i++ ) {
		broadcastAddress.port = PORT_SERVER + i;
		clientPort.SendPacket( broadcastAddress, msg.GetData(), msg.GetSize() );
	}

	// IPv6 has no broadcast address, so the same sweep goes to the link-local
	// discovery group. The platform layer expands one send into one datagram
	// per attached link. Without this an IPv6-only server is permanently
	// invisible to the server browser.
	netadr_t multicastAddress;
	memset( &multicastAddress, 0, sizeof( multicastAddress ) );
	multicastAddress.type = NA_MULTICAST6;
	for ( i = 0; i < MAX_SERVER_PORTS; i++ ) {
		multicastAddress.port = PORT_SERVER + i;
		clientPort.SendPacket( multicastAddress, msg.GetData(), msg.GetSize() );
	}
}

/*
==================
idAsyncClient::GetNETServers
==================
*/
void idAsyncClient::GetNETServers( void ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	idAsyncNetwork::LANServer.SetBool( false );

	// NetScan only clears GUI and results, not the stored list
	serverList.Clear( );
	serverList.NetScan( );
	serverList.StartServers( true );

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	msg.WriteString( "getServers" );
	msg.WriteLong( ASYNC_PROTOCOL_VERSION );
	msg.WriteString( cvarSystem->GetCVarString( "fs_game" ) );
	// The master is asked for every server: the list filters by password,
	// players and the full game type registry itself (idServerScan::IsFiltered),
	// so a filter changed after a scan never needs a new list, and the legacy
	// two-bit fields, which cannot name openQ4's added modes, never withhold a
	// server the list would show.
	msg.WriteBits( 0, 2 );
	msg.WriteBits( 0, 2 );
	msg.WriteBits( 0, 2 );

	// openQ4 MP-19: the HTTPS list as well, where the player has one; the two merge
	serverListFallback.Start( cvarSystem->GetCVarString( "net_serverListUrl" ) );

	// Every configured master, not slot 0 alone: net_master1..4 used to reach
	// only the server's heartbeats, so a player could add a master but never
	// see its list (found by openQ4-ios). IsServerListMaster accepts the
	// replies; duplicate addresses merge in the list.
	for ( int masterIndex = 0; masterIndex < MAX_MASTER_SERVERS; masterIndex++ ) {
		netadr_t adr;
		if ( !idAsyncNetwork::GetMasterAddress( masterIndex, adr ) ) {
			continue;
		}
		clientPort.SendPacket( adr, msg.GetData(), msg.GetSize() );

		// Ask for the address-family tagged list as well. A master that does
		// not implement it simply ignores the request, and the legacy reply
		// above still arrives, so this costs one datagram and never regresses
		// an IPv4-only deployment.
		idBitMsg	extMsg;
		byte		extMsgBuf[MAX_MESSAGE_SIZE];
		extMsg.Init( extMsgBuf, sizeof( extMsgBuf ) );
		extMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
		extMsg.WriteString( "getServersExt" );
		extMsg.WriteLong( ASYNC_PROTOCOL_VERSION );
		extMsg.WriteString( cvarSystem->GetCVarString( "fs_game" ) );
		extMsg.WriteBits( 0, 2 );
		extMsg.WriteBits( 0, 2 );
		extMsg.WriteBits( 0, 2 );
		clientPort.SendPacket( adr, extMsg.GetData(), extMsg.GetSize() );
	}
}

/*
==================
idAsyncClient::ListServers
==================
*/
void idAsyncClient::ListServers( void ) {
	int i;

	for ( i = 0; i < serverList.Num(); i++ ) {
		common->Printf( "%3d: %s %dms (%s)\n", i, serverList[i].serverInfo.GetString( "si_name" ), serverList[ i ].ping, Sys_NetAdrToString( serverList[i].adr ) );
	}
}

/*
==================
idAsyncClient::ClearServers
==================
*/
void idAsyncClient::ClearServers( void ) {
	serverList.Clear();
}

/*
==================
idAsyncClient::RemoteConsole
==================
*/
void idAsyncClient::RemoteConsole( const char *command ) {
	netadr_t	adr;

	// The Admin page's password check is answered to the game whatever
	// becomes of it: by the server's reply, or false when it is refused here
	// or times out (UpdateRemoteConsoleRequest).
	const bool verify = command != NULL && idStr::Icmp( command, "verifyRconPass" ) == 0;
	if ( verify ) {
		rconVerifyPending = true;
		rconVerifyRefused = true;
		rconVerifyTime = realTime;
		memset( &rconVerifyAddress, 0, sizeof( rconVerifyAddress ) );
	}

	if ( !InitPort() ) {
		return;
	}
	if ( command == NULL || command[0] == '\0' || strlen( command ) >= MAX_STRING_CHARS ) {
		common->Printf( "usage: rcon <command> (maximum %d bytes)\n", MAX_STRING_CHARS - 1 );
		return;
	}

	if ( active ) {
		adr = serverAddress;
	} else {
		const char *address = idAsyncNetwork::clientRemoteConsoleAddress.GetString();
		if ( !Sys_StringToNetAdr( address, &adr, true ) ) {
			common->Printf( "Couldn't resolve remote console address \"%s\"\n", address );
			return;
		}
	}
	
	if ( !adr.port ) {
		adr.port = PORT_SERVER;
	}

	ClearRemoteConsoleRequest();
	lastRconAddress = adr;
	lastRconTime = realTime;

	const char *password = idAsyncNetwork::clientRemoteConsolePassword.GetString();
	if ( password[0] == '\0' ) {
		common->Printf( "Set net_clientRemoteConsolePassword before using rcon.\n" );
		ClearRemoteConsoleRequest();
		return;
	}

	if ( idAsyncNetwork::clientUseLegacyRcon.GetBool() ) {
		byte msgBuf[MAX_MESSAGE_SIZE];
		idBitMsg msg;
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
		msg.WriteString( "rcon" );
		msg.WriteString( password );
		msg.WriteString( command );
		rcon2Request.state = RCON_REPLY_LEGACY;
		rcon2Request.address = adr;
		rcon2Request.startTime = realTime;
		common->Warning( "sending legacy rcon password as plaintext because net_clientUseLegacyRcon is enabled" );
		clientPort.SendPacket( adr, msg.GetData(), msg.GetSize() );
		idCrypto::SecureZero( msgBuf, sizeof( msgBuf ) );
		if ( verify ) {
			rconVerifyRefused = false;
			rconVerifyAddress = adr;
		}
		return;
	}

	if ( strlen( password ) < idRcon2::MIN_PASSWORD_BYTES ) {
		common->Printf( "rcon2 requires a password of at least %u bytes.\n",
			static_cast<unsigned int>( idRcon2::MIN_PASSWORD_BYTES ) );
		ClearRemoteConsoleRequest();
		return;
	}

	rcon2Request.state = RCON_REPLY_CHALLENGE;
	rcon2Request.address = adr;
	rcon2Request.startTime = realTime;
	rcon2Request.lastSendTime = realTime;
	idStr::Copynz( rcon2Request.command, command, sizeof( rcon2Request.command ) );
	if ( !Sys_GetSecureRandomBytes( rcon2Request.clientNonce, sizeof( rcon2Request.clientNonce ) ) ) {
		common->Warning( "OS secure random unavailable; rcon2 request cancelled" );
		ClearRemoteConsoleRequest();
		return;
	}
	idRcon2::HashRequest( rcon2Request.command, rcon2Request.requestDigest );
	if ( verify ) {
		rconVerifyRefused = false;
		rconVerifyAddress = adr;
	}
	SendRemoteConsole2Challenge();
}

/*
==================
idAsyncClient::ClearRemoteConsoleRequest
==================
*/
void idAsyncClient::ClearRemoteConsoleRequest( void ) {
	idCrypto::SecureZero( &rcon2Request, sizeof( rcon2Request ) );
	rcon2Request.state = RCON_REPLY_NONE;
	memset( &lastRconAddress, 0, sizeof( lastRconAddress ) );
	lastRconTime = 0;
}

void idAsyncClient::SendRemoteConsole2Challenge( void ) {
	if ( rcon2Request.state != RCON_REPLY_CHALLENGE ) {
		return;
	}
	byte msgBuf[128];
	idBitMsg msg;
	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	msg.WriteString( "rcon2Challenge" );
	msg.WriteByte( idRcon2::PROTOCOL_VERSION );
	msg.WriteData( rcon2Request.clientNonce, sizeof( rcon2Request.clientNonce ) );
	msg.WriteData( rcon2Request.requestDigest, sizeof( rcon2Request.requestDigest ) );
	clientPort.SendPacket( rcon2Request.address, msg.GetData(), msg.GetSize() );
	rcon2Request.lastSendTime = realTime;
	lastRconTime = realTime;
	idCrypto::SecureZero( msgBuf, sizeof( msgBuf ) );
}

void idAsyncClient::SendRemoteConsole2Proof( void ) {
	if ( rcon2Request.state != RCON_REPLY_OUTPUT ) {
		return;
	}
	byte msgBuf[MAX_MESSAGE_SIZE];
	idBitMsg msg;
	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	msg.WriteString( "rcon2" );
	msg.WriteByte( idRcon2::PROTOCOL_VERSION );
	msg.WriteData( rcon2Request.clientNonce, sizeof( rcon2Request.clientNonce ) );
	msg.WriteData( rcon2Request.serverNonce, sizeof( rcon2Request.serverNonce ) );
	msg.WriteString( rcon2Request.command );
	msg.WriteData( rcon2Request.proof, sizeof( rcon2Request.proof ) );
	clientPort.SendPacket( rcon2Request.address, msg.GetData(), msg.GetSize() );
	rcon2Request.lastSendTime = realTime;
	lastRconTime = realTime;
	idCrypto::SecureZero( msgBuf, sizeof( msgBuf ) );
}

void idAsyncClient::UpdateRemoteConsoleRequest( void ) {
	if ( rconVerifyPending && ( rconVerifyRefused ||
		AsyncClient_Elapsed( realTime, rconVerifyTime ) > RCON2_CLIENT_TIMEOUT_MSEC ) ) {
		AnswerRconVerify( false );
	}
	if ( rcon2Request.state == RCON_REPLY_NONE ) {
		return;
	}
	if ( AsyncClient_Elapsed( realTime, rcon2Request.startTime ) > RCON2_CLIENT_TIMEOUT_MSEC ) {
		const bool currentServer = clientState >= CS_CONNECTED && AsyncClient_SameEndpoint( rcon2Request.address, serverAddress );
		// Only a server that never answered the challenge is refusing rcon. Once
		// the proof is sent the server consumes the challenge and sends one
		// completion it never repeats, so losing that packet looks like this;
		// a refused proof revokes through ProcessPrintMessage instead.
		const bool revokeRcon = !rconVerifyPending && rcon2Request.state == RCON_REPLY_CHALLENGE && currentServer;
		common->Printf( "remote console request timed out\n" );
		ClearRemoteConsoleRequest();
		if ( revokeRcon && game != NULL ) {
			game->ProcessRconReturn( false );
		}
		return;
	}
	if ( rcon2Request.state == RCON_REPLY_LEGACY ) {
		return;
	}
	if ( AsyncClient_Elapsed( realTime, rcon2Request.lastSendTime ) < RCON2_CLIENT_RESEND_MSEC ) {
		return;
	}
	if ( rcon2Request.state == RCON_REPLY_CHALLENGE ) {
		SendRemoteConsole2Challenge();
	} else if ( rcon2Request.state == RCON_REPLY_OUTPUT ) {
		SendRemoteConsole2Proof();
	}
}

/*
==================
idAsyncClient::AnswerRconVerify

Quake 4's Admin page asks "rcon verifyRconPass" to check the password it was
given, then waits for the game to hear the answer.
==================
*/
void idAsyncClient::AnswerRconVerify( bool success ) {
	rconVerifyPending = false;
	rconVerifyRefused = false;
	if ( rcon2Request.state != RCON_REPLY_NONE && AsyncClient_SameEndpoint( rcon2Request.address, rconVerifyAddress ) ) {
		ClearRemoteConsoleRequest();
	}
	memset( &rconVerifyAddress, 0, sizeof( rconVerifyAddress ) );
	rconVerifyTime = 0;
	if ( game != NULL ) {
		game->ProcessRconReturn( success );
	}
}

/*
==================
idAsyncClient::ProcessRemoteConsole2ChallengeResponse
==================
*/
void idAsyncClient::ProcessRemoteConsole2ChallengeResponse( const netadr_t from, const idBitMsg &msg ) {
	const int responseBytes = 1 + idRcon2::NONCE_BYTES + idRcon2::NONCE_BYTES +
		idRcon2::SALT_BYTES + 4 + idRcon2::ENDPOINT_BINDING_BYTES + idRcon2::REQUEST_DIGEST_BYTES;
	if ( rcon2Request.state != RCON_REPLY_CHALLENGE ||
		!AsyncClient_SameEndpoint( from, rcon2Request.address ) ||
		msg.GetRemainingData() != responseBytes ||
		msg.ReadByte() != idRcon2::PROTOCOL_VERSION ) {
		return;
	}
	byte clientNonce[idRcon2::NONCE_BYTES];
	byte serverNonce[idRcon2::NONCE_BYTES];
	byte salt[idRcon2::SALT_BYTES];
	byte endpointBinding[idRcon2::ENDPOINT_BINDING_BYTES];
	byte requestDigest[idRcon2::REQUEST_DIGEST_BYTES];
	byte verifier[idRcon2::VERIFIER_BYTES];
	msg.ReadData( clientNonce, sizeof( clientNonce ) );
	msg.ReadData( serverNonce, sizeof( serverNonce ) );
	msg.ReadData( salt, sizeof( salt ) );
	const int iterations = msg.ReadLong();
	msg.ReadData( endpointBinding, sizeof( endpointBinding ) );
	msg.ReadData( requestDigest, sizeof( requestDigest ) );

	const bool responseMatches = iterations == static_cast<int>( idRcon2::PBKDF2_ITERATIONS ) &&
		idCrypto::ConstantTimeEquals( clientNonce, rcon2Request.clientNonce, sizeof( clientNonce ) ) &&
		idCrypto::ConstantTimeEquals( requestDigest, rcon2Request.requestDigest, sizeof( requestDigest ) );
	if ( !responseMatches || !idRcon2::DeriveVerifier(
		idAsyncNetwork::clientRemoteConsolePassword.GetString(), salt, verifier ) ) {
		common->Warning( "invalid rcon2 challenge response" );
		idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
		idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
		idCrypto::SecureZero( salt, sizeof( salt ) );
		idCrypto::SecureZero( endpointBinding, sizeof( endpointBinding ) );
		idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
		idCrypto::SecureZero( verifier, sizeof( verifier ) );
		ClearRemoteConsoleRequest();
		return;
	}

	memcpy( rcon2Request.serverNonce, serverNonce, sizeof( rcon2Request.serverNonce ) );
	idRcon2::ComputeProof( verifier, rcon2Request.clientNonce, serverNonce,
		endpointBinding, rcon2Request.requestDigest, rcon2Request.proof );
	rcon2Request.state = RCON_REPLY_OUTPUT;
	rcon2Request.lastSendTime = realTime;
	SendRemoteConsole2Proof();

	idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
	idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
	idCrypto::SecureZero( salt, sizeof( salt ) );
	idCrypto::SecureZero( endpointBinding, sizeof( endpointBinding ) );
	idCrypto::SecureZero( requestDigest, sizeof( requestDigest ) );
	idCrypto::SecureZero( verifier, sizeof( verifier ) );
}

void idAsyncClient::ProcessRemoteConsole2Complete( const netadr_t from, const idBitMsg &msg ) {
	const int completeBytes = 1 + idRcon2::NONCE_BYTES + idRcon2::NONCE_BYTES;
	if ( rcon2Request.state != RCON_REPLY_OUTPUT ||
		!AsyncClient_SameEndpoint( from, rcon2Request.address ) ||
		msg.GetRemainingData() != completeBytes ||
		msg.ReadByte() != idRcon2::PROTOCOL_VERSION ) {
		return;
	}
	byte clientNonce[idRcon2::NONCE_BYTES];
	byte serverNonce[idRcon2::NONCE_BYTES];
	msg.ReadData( clientNonce, sizeof( clientNonce ) );
	msg.ReadData( serverNonce, sizeof( serverNonce ) );
	const bool matches = idCrypto::ConstantTimeEquals( clientNonce,
		rcon2Request.clientNonce, sizeof( clientNonce ) ) &&
		idCrypto::ConstantTimeEquals( serverNonce, rcon2Request.serverNonce, sizeof( serverNonce ) );
	idCrypto::SecureZero( clientNonce, sizeof( clientNonce ) );
	idCrypto::SecureZero( serverNonce, sizeof( serverNonce ) );
	if ( matches ) {
		ClearRemoteConsoleRequest();
	}
}

/*
==================
idAsyncClient::GetPrediction
==================
*/
int idAsyncClient::GetPrediction( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return -1;
	} else {
		return clientPrediction;
	}
}

/*
==================
idAsyncClient::GetTimeSinceLastPacket
==================
*/
int idAsyncClient::GetTimeSinceLastPacket( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return -1;
	} else {
		return clientTime - lastPacketTime;
	}
}

/*
==================
idAsyncClient::GetOutgoingRate
==================
*/
int idAsyncClient::GetOutgoingRate( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return -1;
	} else {
		return channel.GetOutgoingRate();
	}
}

/*
==================
idAsyncClient::GetIncomingRate
==================
*/
int idAsyncClient::GetIncomingRate( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return -1;
	} else {
		return channel.GetIncomingRate();
	}
}

/*
==================
idAsyncClient::GetOutgoingCompression
==================
*/
float idAsyncClient::GetOutgoingCompression( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return 0.0f;
	} else {
		return channel.GetOutgoingCompression();
	}
}

/*
==================
idAsyncClient::GetIncomingCompression
==================
*/
float idAsyncClient::GetIncomingCompression( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return 0.0f;
	} else {
		return channel.GetIncomingCompression();
	}
}

/*
==================
idAsyncClient::GetIncomingPacketLoss
==================
*/
float idAsyncClient::GetIncomingPacketLoss( void ) const {
	if ( clientState < CS_CONNECTED ) {
		return 0.0f;
	} else {
		return channel.GetIncomingPacketLoss();
	}
}

/*
==================
idAsyncClient::DuplicateUsercmds
==================
*/
void idAsyncClient::DuplicateUsercmds( int frame, int time ) {
	int i, previousIndex, currentIndex;

	previousIndex = ( frame - 1 ) & ( MAX_USERCMD_BACKUP - 1 );
	currentIndex = frame & ( MAX_USERCMD_BACKUP - 1 );

	// duplicate previous user commands if no new commands are available for a client
	for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		idAsyncNetwork::DuplicateUsercmd( userCmds[previousIndex][i], userCmds[currentIndex][i], frame, time );
	}
}

/*
==================
idAsyncClient::SendUserInfoToServer
==================
*/
void idAsyncClient::SendUserInfoToServer( void ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	idDict		info;

	if ( clientState < CS_CONNECTED ) {
		return;
	}

	info = *cvarSystem->MoveCVarsToDict( CVAR_USERINFO );
	
	// send reliable client info to server
	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteByte( CLIENT_RELIABLE_MESSAGE_CLIENTINFO );
	msg.WriteDeltaDict( info, &sessLocal.mapSpawnData.userInfo[ clientNum ] );

	// openQ4: a full reliable queue is backpressure, not a programming error, so it
	// must not bring the whole process down through common->Error.  Warn and take the
	// ordinary disconnect path, the way idAsyncServer::SendReliableMessage drops a
	// client it can no longer talk to.  Unlike the server we deliberately leave the
	// queue intact - see below.
	if ( !channel.SendReliableMessage( msg ) ) {
		common->Warning( "client->server reliable message queue overflowed, disconnecting" );
		// Deliberately NOT ClearReliableMessages(): that re-inits reliableSend to
		// sequence 1 while the server still expects the next sequence after the one
		// it last accepted, so every later message - including the disconnect notice
		// itself - would be silently discarded and the server would hold a ghost slot
		// until the client timeout.  The queue dies with the channel a moment later.
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
		return;
	}

	sessLocal.mapSpawnData.userInfo[clientNum] = info;
}

/*
==================
idAsyncClient::SendEmptyToServer
==================
*/
void idAsyncClient::SendEmptyToServer( bool force, bool mapLoad ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( lastEmptyTime > realTime ) {
		lastEmptyTime = realTime;
	}

	if ( !force && ( realTime - lastEmptyTime < EMPTY_RESEND_TIME ) ) {
		return;
	}

	if ( idAsyncNetwork::verbose.GetInteger() ) {
		common->Printf( "sending empty to server, gameInitId = %d\n", mapLoad ? GAME_INIT_ID_MAP_LOAD : gameInitId );
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( serverMessageSequence );
	msg.WriteLong( mapLoad ? GAME_INIT_ID_MAP_LOAD : gameInitId );
	msg.WriteLong( snapshotSequence );
	msg.WriteByte( CLIENT_UNRELIABLE_MESSAGE_EMPTY );

	channel.SendMessage( clientPort, clientTime, msg );

	while( channel.UnsentFragmentsLeft() ) {
		channel.SendNextFragment( clientPort, clientTime );
	}

	lastEmptyTime = realTime;
}

/*
==================
idAsyncClient::SendPingResponseToServer
==================
*/
void idAsyncClient::SendPingResponseToServer( int time ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
		common->Printf( "sending ping response to server, gameInitId = %d\n", gameInitId );
	}

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( serverMessageSequence );
	msg.WriteLong( gameInitId );
	msg.WriteLong( snapshotSequence );
	msg.WriteByte( CLIENT_UNRELIABLE_MESSAGE_PINGRESPONSE );
	msg.WriteLong( time );

	channel.SendMessage( clientPort, clientTime, msg );
	while( channel.UnsentFragmentsLeft() ) {
		channel.SendNextFragment( clientPort, clientTime );
	}
}

/*
==================
idAsyncClient::SendUsercmdsToServer
==================
*/
void idAsyncClient::SendUsercmdsToServer( void ) {
	int			i, numUsercmds, index;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	usercmd_t *	last;

	if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
		common->Printf( "sending usercmd to server: gameInitId = %d, gameFrame = %d, gameTime = %d\n", gameInitId, gameFrame, gameTime );
	}
	if ( gameFrame < 0 || gameFrame > AsyncClient_MaxNetworkGameFrame() ) {
		common->Warning( "cannot send a user command for invalid game frame %d", gameFrame );
		return;
	}

	// generate user command for this client
	index = gameFrame & ( MAX_USERCMD_BACKUP - 1 );
	userCmds[index][clientNum] = usercmdGen->GetDirectUsercmd();
	userCmds[index][clientNum].gameFrame = gameFrame;
	userCmds[index][clientNum].gameTime = gameTime;
	// openQ4 MP-22: the command a recording of this view replays its prediction with
	idAsyncNetwork::multiViewDemo.CaptureClientUsercmd( userCmds[index][clientNum] );

	// send the user commands to the server
	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.WriteLong( serverMessageSequence );
	msg.WriteLong( gameInitId );
	msg.WriteLong( snapshotSequence );
	msg.WriteByte( CLIENT_UNRELIABLE_MESSAGE_USERCMD );
	msg.WriteShort( clientPrediction );

	const int requestedUsercmds = AsyncClient_UsercmdsPerPacket( idAsyncNetwork::clientUsercmdBackup.GetInteger(),
		usercmdsSentThisFrame );
	numUsercmds = gameFrame >= requestedUsercmds - 1 ? requestedUsercmds : gameFrame + 1;
	usercmdsSentThisFrame++;

	// write the user commands
	msg.WriteLong( gameFrame );
	msg.WriteByte( numUsercmds );
	for ( last = NULL, i = gameFrame - numUsercmds + 1; i <= gameFrame; i++ ) {
		index = i & ( MAX_USERCMD_BACKUP - 1 );
		idAsyncNetwork::WriteUserCmdDelta( msg, userCmds[index][clientNum], last );
		last = &userCmds[index][clientNum];
	}

	channel.SendMessage( clientPort, clientTime, msg );
	while( channel.UnsentFragmentsLeft() ) {
		channel.SendNextFragment( clientPort, clientTime );
	}
}

bool idAsyncClient::SendVoiceMessage( const idBitMsg &payload ) {
	if ( clientState != CS_INGAME || payload.GetSize() <= 0 || payload.GetSize() > 384 ||
		!channel.CanSendUnfragmented( clientTime, 13 + payload.GetSize() ) ) return false;
	byte buffer[397];
	idBitMsg msg;
	msg.Init( buffer, sizeof( buffer ) );
	msg.WriteLong( serverMessageSequence );
	msg.WriteLong( gameInitId );
	msg.WriteLong( snapshotSequence );
	msg.WriteByte( CLIENT_UNRELIABLE_MESSAGE_VOICE );
	msg.WriteData( payload.GetData(), payload.GetSize() );
	const bool sent = channel.SendMessage( clientPort, clientTime, msg ) >= 0;
	// openQ4: the admission test above counts unpacked bytes. When packing grew the
	// message past one fragment the channel split it and kept the rest back, and the
	// next user command then ended the session with "called with unsent fragments
	// left". Every other send here flushes; so does this one.
	while ( channel.UnsentFragmentsLeft() ) {
		channel.SendNextFragment( clientPort, clientTime );
	}
	return sent;
}

/*
==================
idAsyncClient::InitGame
==================
*/
void idAsyncClient::InitGame( int serverGameInitId, int serverGameFrame, int serverGameTime, const idDict &serverSI ) {
	gameInitId = serverGameInitId;
	gameFrame = snapshotGameFrame = serverGameFrame;
	gameTime = snapshotGameTime = serverGameTime;
	gameTimeResidual = 0;
	memset( userCmds, 0, sizeof( userCmds ) );

	for ( int i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {
		sessLocal.mapSpawnData.userInfo[ i ].Clear();
	}

	sessLocal.mapSpawnData.serverInfo = serverSI;
}

/*
==================
idAsyncClient::ProcessUnreliableServerMessage
==================
*/
void idAsyncClient::ProcessUnreliableServerMessage( const idBitMsg &msg ) {
	int i, j, index, id, numDuplicatedUsercmds, aheadOfServer, numUsercmds, delta;
	int serverGameInitId, serverGameFrame, serverGameTime;
	idDict serverSI;
	usercmd_t *last;
	bool pureWait;
	// openQ4 MP-22: where the message starts, after the channel's own header
	const int messageStart = msg.GetReadCount();

	if ( msg.GetRemainingReadBits() < 32 + 8 ) {
		common->Warning( "server sent a truncated unreliable message; disconnecting safely" );
		AsyncClient_StopAfterProtocolError();
		return;
	}
	serverGameInitId = msg.ReadLong();

	id = msg.ReadByte();
	switch( id ) {
		case SERVER_UNRELIABLE_MESSAGE_VOICE: {
			const byte* batch = msg.GetReadData();
			if ( clientState == CS_INGAME && serverGameInitId == gameInitId &&
				oq4voice::ValidBatch( batch, msg.GetRemainingData() ) ) {
				int offset = 1;
				for ( int n = 0; n < batch[0]; ++n ) {
					const int length = batch[offset] | ( int( batch[offset + 1] ) << 8 );
					offset += 2;
					idBitMsg frame;
					frame.Init( batch + offset, length );
					frame.SetSize( length );
					frame.BeginReading();
					game->ClientReceiveVoice( frame );
					offset += length;
				}
			}
			break;
		}
		case SERVER_UNRELIABLE_MESSAGE_EMPTY: {
			if ( idAsyncNetwork::verbose.GetInteger() ) {
				common->Printf( "received empty message from server\n" );
			}
			break;
		}
		case SERVER_UNRELIABLE_MESSAGE_PING: {
			if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
				common->Printf( "received ping message from server\n" );
			}
			if ( msg.GetRemainingReadBits() < 32 ) {
				common->Warning( "server sent a truncated ping; disconnecting safely" );
				AsyncClient_StopAfterProtocolError();
				return;
			}
			SendPingResponseToServer( msg.ReadLong() );
			break;
		}
		case SERVER_UNRELIABLE_MESSAGE_GAMEINIT: {
			if ( msg.GetRemainingReadBits() < 32 + 32 ) {
				common->Warning( "server sent a truncated game-init message; disconnecting safely" );
				AsyncClient_StopAfterProtocolError();
				return;
			}
			serverGameFrame = msg.ReadLong();
			serverGameTime = msg.ReadLong();
			msg.ReadDeltaDict( serverSI, NULL );
			if ( msg.IsReadOverflowed() || !AsyncClient_ValidNetworkTiming( serverGameFrame, serverGameTime ) ) {
				common->Warning( "server sent invalid game-init timing; disconnecting safely" );
				AsyncClient_StopAfterProtocolError();
				return;
			}
			// openQ4 MP-22: a recording of this player's view belongs to one map
			idAsyncNetwork::multiViewDemo.OnClientGameEnded( "the server changed map" );

			// openQ4: the game-init message a deferred connect reply promised
			// completes that connect. Its pure checks passed before the reply, and
			// its roster already names the players, so neither starts again.
			const bool completesConnect = deferredServerInfo;
			deferredServerInfo = false;
			pureWait = !completesConnect && serverSI.GetBool( "si_pure" );

			// openQ4: the loading screen's server card lists the players this
			// map starts with; InitGame below clears their user info.
			if ( !completesConnect ) {
				sessLocal.ClearRetainedLoadingRoster();
				for ( int slot = 0; slot < MAX_ASYNC_CLIENTS; slot++ ) {
					if ( sessLocal.mapSpawnData.userInfo[ slot ].GetNumKeyVals() > 0 ) {
						sessLocal.NoteRetainedLoadingPlayer( sessLocal.mapSpawnData.userInfo[ slot ] );
					}
				}
			}

			InitGame( serverGameInitId, serverGameFrame, serverGameTime, serverSI );

			channel.ResetRate();

			if ( idAsyncNetwork::verbose.GetInteger() ) {
				common->Printf( "received gameinit, gameInitId = %d, gameFrame = %d, gameTime = %d\n", gameInitId, gameFrame, gameTime );
			}

			// mute sound
			soundSystem->SetMute( true );

			// ensure chat icon goes away when the GUI is changed...
			//cvarSystem->SetCVarBool( "ui_chat", false );

			if ( pureWait ) {
				guiNetMenu = uiManager->FindGui( "guis/netmenu.gui", true, false, true );
				session->SetGUI( guiNetMenu, HandleGuiCommand );
				session->MessageBox( MSG_ABORT, common->GetLanguageDict()->GetString ( "#str_04317" ), common->GetLanguageDict()->GetString ( "#str_04318" ), false, "pure_abort" );
			} else {
				// load map
				session->SetGUI( NULL, NULL );
				sessLocal.ExecuteMapChange();
			}

			break;
		}
		case SERVER_UNRELIABLE_MESSAGE_SNAPSHOT: {
			// if the snapshot is from a different game
			// openQ4: or this client has no game yet. After a deferred connect reply it
			// reports no game, by the same id a server could put on a snapshot, and the
			// game then read that snapshot with no map loaded.
			if ( serverGameInitId != gameInitId || gameInitId == GAME_INIT_ID_INVALID ) {
				if ( idAsyncNetwork::verbose.GetInteger() ) {
					common->Printf( "ignoring snapshot with != gameInitId\n" );
				}
				break;
			}
			if ( AsyncClient_DiscardSnapshotForProbe() ) {
				break;
			}

			if ( msg.GetRemainingReadBits() < 32 + 32 + 32 + 8 + 16 + 16 ) {
				common->Warning( "server sent a truncated snapshot header; disconnecting safely" );
				AsyncClient_StopAfterProtocolError();
				return;
			}
			const int receivedSnapshotSequence = msg.ReadLong();
			const int receivedSnapshotGameFrame = msg.ReadLong();
			const int receivedSnapshotGameTime = msg.ReadLong();
			numDuplicatedUsercmds = msg.ReadByte();
			aheadOfServer = msg.ReadShort();
			// openQ4: the least time by which a command arrived before the server needed
			// it since the last snapshot, 32767 for none (idAsyncServer, commandSlack);
			// logged below, not steered by yet
			const int commandSlack = msg.ReadShort();
			if ( msg.IsReadOverflowed() ||
				 !AsyncClient_ValidNetworkTiming( receivedSnapshotGameFrame, receivedSnapshotGameTime ) ) {
				common->Warning( "server sent invalid snapshot timing; disconnecting safely" );
				AsyncClient_StopAfterProtocolError();
				return;
			}
			snapshotSequence = receivedSnapshotSequence;
			snapshotGameFrame = receivedSnapshotGameFrame;
			snapshotGameTime = receivedSnapshotGameTime;

			// read the game snapshot
			if ( !game->ClientReadSnapshot(
					clientNum, snapshotSequence, snapshotGameFrame, snapshotGameTime,
					numDuplicatedUsercmds, aheadOfServer, msg ) ) {
				common->Warning( "server sent malformed snapshot %d; disconnecting safely",
					snapshotSequence );
				AsyncClient_StopAfterMalformedSnapshot();
				return;
			}

			// read user commands of other clients from the snapshot
			last = NULL;
			while ( true ) {
				i = msg.ReadByte();
				if ( msg.IsReadOverflowed() || i > MAX_ASYNC_CLIENTS ) {
					common->Warning( "snapshot %d has an invalid user-command terminator; disconnecting safely",
						snapshotSequence );
					AsyncClient_StopAfterMalformedSnapshot();
					return;
				}
				if ( i == MAX_ASYNC_CLIENTS ) {
					break;
				}
				numUsercmds = msg.ReadByte();
				if ( msg.IsReadOverflowed() || numUsercmds < 1 || numUsercmds > MAX_USERCMD_RELAY ) {
					common->Warning( "snapshot %d contains an invalid user-command count for client %d; disconnecting safely",
						snapshotSequence, i );
					AsyncClient_StopAfterMalformedSnapshot();
					return;
				}
				for ( j = 0; j < numUsercmds; j++ ) {
					index = ( snapshotGameFrame + j ) & ( MAX_USERCMD_BACKUP - 1 );
					if ( !idAsyncNetwork::ReadUserCmdDelta( msg, userCmds[index][i], last ) ) {
						common->Warning( "snapshot %d contains a truncated user command for client %d; disconnecting safely",
							snapshotSequence, i );
						AsyncClient_StopAfterMalformedSnapshot();
						return;
					}
					userCmds[index][i].gameFrame = snapshotGameFrame + j;
					userCmds[index][i].duplicateCount = 0;
					last = &userCmds[index][i];
				}
				// clear all user commands after the ones just read from the snapshot
				for ( j = numUsercmds; j < MAX_USERCMD_BACKUP; j++ ) {
					index = ( snapshotGameFrame + j ) & ( MAX_USERCMD_BACKUP - 1 );
					userCmds[index][i].gameFrame = 0;
					userCmds[index][i].gameTime = 0;
				}
			}

			// if this is the first snapshot after a game init was received
			if ( clientState == CS_CONNECTED ) {
				gameTimeResidual = 0;
				clientState = CS_INGAME;
				assert( !sessLocal.GetActiveMenu( ) );
				if ( idAsyncNetwork::verbose.GetInteger() ) {
					common->Printf( "received first snapshot, gameInitId = %d, gameFrame %d gameTime %d\n", gameInitId, snapshotGameFrame, snapshotGameTime );
				}
			}

			// if the snapshot is newer than the clients current game time
			const int maximumPredictionMsec = AsyncClient_MaxPredictionMsec();
			const int predictedGameTime = gameTime;
			const bool predictionResynced = gameTime < snapshotGameTime || gameTime > snapshotGameTime + maximumPredictionMsec;
			if ( predictionResynced ) {
				gameFrame = snapshotGameFrame;
				gameTime = snapshotGameTime;
				gameTimeResidual = idMath::ClampInt( -maximumPredictionMsec, maximumPredictionMsec, gameTimeResidual );
				clientPredictTime = idMath::ClampInt( -maximumPredictionMsec, maximumPredictionMsec, clientPredictTime );
			}

			// adjust the client prediction time based on the snapshot time
			// openQ4: the original wrote each one-unit step as ( 1 - ( INTSIGNBITSET( x ) << 1 ) ),
			// which is unsigned: 1 or 4294967295, a -1 only once 32-bit arithmetic wraps it back.
			// Widened to 64 bits below, 4294967295 stayed 4294967295, so every time this client was
			// behind its target the catch-up was slammed to -maximumPredictionMsec - full slowdown
			// instead of speeding up - and it ended one frame behind the server with every command
			// late.  Step with signed values instead.
			//
			// openQ4: the target also carries the margin a recent long frame needs
			// (PredictionMargin.h). With the median target alone, a frame longer than about two
			// tics held its commands back until the server had already run the frames they were
			// for, and a client below 30 fps did that on every frame. When the margin grows the
			// target takes the growth at once, so the next long frame finds it in place; a
			// shrinking margin is followed by the one-unit steps.
			const int configuredPredictionMsec = AsyncClient_ConfiguredPredictionMsec( gameFrame );
			const int predictionCoverMsec = AsyncClient_PredictionCoverMsec( gameFrame );
			const int predictionMarginMsec = predictionMargin.Margin( predictionCoverMsec );
			const int predictionMarginRise = predictionMargin.Rise( predictionCoverMsec );
			clientPrediction += predictionMarginRise;
			const int targetPredictionMsec = idMath::ClampInt( configuredPredictionMsec, maximumPredictionMsec,
				configuredPredictionMsec + predictionMarginMsec );
			clientPrediction += ( aheadOfServer < targetPredictionMsec ) ? 1 : -1;
			clientPrediction = idMath::ClampInt( configuredPredictionMsec, maximumPredictionMsec, clientPrediction );
			delta = gameTime - ( snapshotGameTime + clientPrediction );
			const int deltaStep = ( delta < 0 ) ? -1 : 1;
			// openQ4: the client predicts frames while gameTimeResidual + clientPredictTime covers the
			// next one, so only their sum matters, and predicting leaves the residual at about
			// -clientPredictTime. A resync, or a hitch UpdateTime clamps to 100 ms, moves gameTime
			// past both, and the catch-up kept each such step as an offset: under latency every hitch
			// over 100 ms left clientPredictTime that much higher. Once the clamp below held it at
			// maximumPredictionMsec the client could no longer run ahead, and every command it sent
			// reached the server late for good. The server repeated the last one, so its aim stood
			// still, and after MAX_USERCMD_DUPLICATION repeats it dropped the attack. The residual
			// now joins the catch-up, which then holds only the time this client still owes.
			const std::int64_t caughtUpPredictTime = static_cast<std::int64_t>( clientPredictTime ) + gameTimeResidual -
				( delta / PREDICTION_FAST_ADJUST ) - deltaStep;
			gameTimeResidual = 0;
			// openQ4: a resync has just put this client on the snapshot's frame, so all it
			// owes is the target itself. The catch-up above adds a quarter of the target
			// to what was owed before, and after a stall the snapshots that queued up are
			// read in one go, each a resync: every one added its quarter on top of the
			// stalled frame's time with no frame run between. After 300 ms the client
			// predicted 19 frames where 6 were due, sent them all with one sample of the
			// player's input, then ran no frame for 160 ms while the catch-up unwound.
			const std::int64_t adjustedPredictTime = predictionResynced ? static_cast<std::int64_t>( clientPrediction ) :
				caughtUpPredictTime;
			clientPredictTime = adjustedPredictTime < -maximumPredictionMsec ? -maximumPredictionMsec :
				( adjustedPredictTime > maximumPredictionMsec ? maximumPredictionMsec :
					static_cast<int>( adjustedPredictTime ) );

			lastSnapshotTime = clientTime;

			if ( idAsyncNetwork::verbose.GetInteger() == 2 ) {
				// openQ4: with the prediction controller's state, so a lead that does not follow
				// its target can be read from the log: the time this client had predicted to,
				// whether the snapshot forced a resync, the server's view of how early this
				// client's commands arrive, and the target and catch-up the controller now holds.
				common->Printf( "received snapshot, gameInitId = %d, gameFrame = %d, gameTime = %d, snapshotGameTime = %d, "
					"predictedGameTime = %d%s, aheadOfServer = %d, clientPrediction = %d, clientPredictTime = %d, gameTimeResidual = %d, "
					"predictionMargin = %d, commandSlack = %d\n",
					gameInitId, gameFrame, gameTime, snapshotGameTime, predictedGameTime, predictionResynced ? " (resync)" : "",
					aheadOfServer, clientPrediction, clientPredictTime, gameTimeResidual, predictionMarginMsec, commandSlack );
			}
			if ( predictionMarginRise > 0 && idAsyncNetwork::verbose.GetInteger() ) {
				common->Printf( "client prediction margin %d ms after a %d ms frame (game time %d)\n", predictionMarginMsec,
					predictionMargin.PeakMsec(), gameTime );
			}

			if ( numDuplicatedUsercmds && ( idAsyncNetwork::verbose.GetInteger() == 2 ) ) {
				common->Printf( "server duplicated %d user commands before snapshot %d\n", numDuplicatedUsercmds, snapshotGameFrame );
			}
			// openQ4 MP-22: the whole message, and the frame this client went on from
			idAsyncNetwork::multiViewDemo.CaptureClientSnapshot( msg, messageStart, gameFrame );
			break;
		}
		default: {
			common->Printf( "unknown unreliable server message %d\n", id );
			break;
		}
	}
}

/*
==================
idAsyncClient::ProcessReliableMessagePure
==================
*/
void idAsyncClient::ProcessReliableMessagePure( const idBitMsg &msg ) {
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	int			inChecksums[ MAX_PURE_PAKS ];
	int			i;
	int			gamePakChecksum;
	int			serverGameInitId;

	session->SetGUI( NULL, NULL );

	if ( msg.GetRemainingReadBits() < 32 ) {
		common->Warning( "SERVER_RELIABLE_MESSAGE_PURE: truncated pure message; disconnecting safely" );
		AsyncClient_StopAfterProtocolError();
		return;
	}
	serverGameInitId = msg.ReadLong();

	if ( serverGameInitId != gameInitId ) {
		common->DPrintf( "ignoring pure server checksum from an outdated gameInitId (%d)\n", serverGameInitId );
		return;
	}

	if ( !ValidatePureServerChecksums( serverAddress, msg ) ) {
		
		return;
	}

	if ( idAsyncNetwork::verbose.GetInteger() ) {
		common->Printf( "received new pure server info. ExecuteMapChange and report back\n" );
	}

	// it is now ok to load the next map with updated pure checksums
	sessLocal.ExecuteMapChange( true );

	// upon receiving our pure list, the server will send us SCS_INGAME and we'll start getting snapshots
	fileSystem->GetPureServerChecksums( inChecksums, -1, &gamePakChecksum );
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteByte( CLIENT_RELIABLE_MESSAGE_PURE );

	outMsg.WriteLong( gameInitId );

	i = 0;
	while ( inChecksums[ i ] ) {
		outMsg.WriteLong( inChecksums[ i++ ] );
	}
	outMsg.WriteLong( 0 );
	outMsg.WriteLong( gamePakChecksum );

	// openQ4: backpressure, not a programming error - see SendUserInfoToServer.
	if ( !channel.SendReliableMessage( outMsg ) ) {
		common->Warning( "client->server reliable message queue overflowed, disconnecting" );
		// Deliberately NOT ClearReliableMessages(): that re-inits reliableSend to
		// sequence 1 while the server still expects the next sequence after the one
		// it last accepted, so every later message - including the disconnect notice
		// itself - would be silently discarded and the server would hold a ghost slot
		// until the client timeout.  The queue dies with the channel a moment later.
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
	}
}

/*
===============
idAsyncClient::ReadLocalizedServerString
===============
*/
void idAsyncClient::ReadLocalizedServerString( const idBitMsg &msg, char *out, int maxLen ) {
	if ( out == NULL || maxLen <= 0 ) {
		return;
	}
	msg.ReadString( out, maxLen );
	// look up localized string. if the message is not an #str_ format, we'll just get it back unchanged
	const idStr localized = common->GetLanguageDict()->GetString( out );
	idStr::Copynz( out, localized.c_str(), maxLen );
}

/*
==================
idAsyncClient::ProcessReliableServerMessages
==================
*/
void idAsyncClient::ProcessReliableServerMessages( void ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	byte		id;

	msg.Init( msgBuf, sizeof( msgBuf ) );

	// openQ4: and none of the reliable messages queued behind that one
	while ( clientState >= CS_CONNECTED && channel.GetReliableMessage( msg ) ) {
		id = msg.ReadByte();
		if ( msg.IsReadOverflowed() ) {
			common->Warning( "server sent an empty reliable message; disconnecting safely" );
			AsyncClient_StopAfterProtocolError();
			return;
		}
		switch( id ) {
			case SERVER_RELIABLE_MESSAGE_CLIENTINFO: {
				int clientNum;
				clientNum = msg.ReadByte();

				// openQ4: wire value, so it indexes nothing until it is known to be a
				// client slot.  userInfo only has MAX_ASYNC_CLIENTS entries.
				if ( msg.IsReadOverflowed() || clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_CLIENTINFO: bad client number %d, ignored", clientNum );
					AsyncClient_StopAfterProtocolError();
					return;
				}

				idDict &info = sessLocal.mapSpawnData.userInfo[ clientNum ];
				bool haveBase = ( msg.ReadBits( 1 ) != 0 );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_CLIENTINFO: truncated base flag" );
					AsyncClient_StopAfterProtocolError();
					return;
				}

#if ID_CLIENTINFO_TAGS
				int checksum = info.Checksum();
				int srv_checksum = msg.ReadLong();
				if ( checksum != srv_checksum ) {
					common->DPrintf( "SERVER_RELIABLE_MESSAGE_CLIENTINFO %d (haveBase: %s): != checksums srv: 0x%x local: 0x%x\n", clientNum, haveBase ? "true" : "false", checksum, srv_checksum );
					info.Print();
				} else {
					common->DPrintf( "SERVER_RELIABLE_MESSAGE_CLIENTINFO %d (haveBase: %s): checksums ok 0x%x\n", clientNum, haveBase ? "true" : "false", checksum );
				}
#endif

				if ( haveBase ) {
					msg.ReadDeltaDict( info, &info );
				} else {
					msg.ReadDeltaDict( info, NULL );
				}
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_CLIENTINFO: malformed userinfo dictionary" );
					AsyncClient_StopAfterProtocolError();
					return;
				}

				// server forces us to a different userinfo
				if ( clientNum == idAsyncClient::clientNum ) {
					common->DPrintf( "local user info modified by server\n" );
					cvarSystem->SetCVarsFromDictByFlags( info, CVAR_USERINFO );
					cvarSystem->ClearModifiedFlags( CVAR_USERINFO ); // don't emit back
				}
				game->SetUserInfo( clientNum, info, true );
				idAsyncNetwork::multiViewDemo.CaptureClientUserInfo( clientNum, info );
				break;
			}
			case SERVER_RELIABLE_MESSAGE_SYNCEDCVARS: {
				idDict &info = sessLocal.mapSpawnData.syncedCVars;
				msg.ReadDeltaDict( info, &info );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_SYNCEDCVARS: malformed CVar dictionary" );
					AsyncClient_StopAfterProtocolError();
					return;
				}
				if ( !hasSavedSyncedCVars ) {
					const idDict *localSynced = cvarSystem->MoveCVarsToDict( CVAR_NETWORKSYNC );
					if ( localSynced != NULL ) {
						savedSyncedCVars = *localSynced;
						hasSavedSyncedCVars = true;
					}
				}
				cvarSystem->SetCVarsFromDictByFlags( info, CVAR_NETWORKSYNC );
				if ( !idAsyncNetwork::AreCheatsEnabled() ) {
					cvarSystem->ResetFlaggedVariables( CVAR_CHEAT );
				}
				break;
			}
			case SERVER_RELIABLE_MESSAGE_PRINT: {
				char string[MAX_STRING_CHARS];
				msg.ReadString( string, MAX_STRING_CHARS );
				common->Printf( "%s\n", string );
				break;
			}
			case SERVER_RELIABLE_MESSAGE_DISCONNECT: {
				int clientNum;
				char string[MAX_STRING_CHARS];
				clientNum = msg.ReadLong( );
				ReadLocalizedServerString( msg, string, MAX_STRING_CHARS );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_DISCONNECT: truncated disconnect message" );
					AsyncClient_StopAfterProtocolError();
					return;
				}
				// openQ4: wire value - see SERVER_RELIABLE_MESSAGE_CLIENTINFO above.
				if ( clientNum < 0 || clientNum >= MAX_ASYNC_CLIENTS ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_DISCONNECT: bad client number %d, ignored", clientNum );
					break;
				}
				if ( clientNum == idAsyncClient::clientNum ) {
					// Server-directed disconnects bypass the console disconnect command.
					// Restore any Arena transaction before tearing down its listen session.
					arenaCampaign.AbortMatch();
					session->Stop();
					session->MessageBox( MSG_OK, string, common->GetLanguageDict()->GetString ( "#str_04319" ), true );
					session->StartMenu();
				} else {
					common->Printf( "client %d %s\n", clientNum, string );
					idAsyncNetwork::ShowClientDisconnectMessage(
						sessLocal.mapSpawnData.userInfo[ clientNum ].GetString( "ui_name" ), string );
					sessLocal.mapSpawnData.userInfo[ clientNum ].Clear();
					idAsyncNetwork::multiViewDemo.CaptureClientUserInfo( clientNum, sessLocal.mapSpawnData.userInfo[ clientNum ] );
				}
				break;
			}
			case SERVER_RELIABLE_MESSAGE_APPLYSNAPSHOT: {
				int sequence;
				if ( msg.GetRemainingReadBits() < 32 ) {
					common->Warning( "SERVER_RELIABLE_MESSAGE_APPLYSNAPSHOT: truncated snapshot sequence" );
					AsyncClient_StopAfterProtocolError();
					return;
				}
				sequence = msg.ReadLong();
				if ( gameInitId == GAME_INIT_ID_INVALID ) {
					// no game to apply it to (see the snapshot case)
					break;
				}
				if ( !game->ClientApplySnapshot( clientNum, sequence ) ) {
					session->Stop();
					common->Error( "couldn't apply snapshot %d", sequence );
				}
				idAsyncNetwork::multiViewDemo.CaptureClientApplySnapshot( sequence );
				break;
			}
			case SERVER_RELIABLE_MESSAGE_PURE: {
				ProcessReliableMessagePure( msg );
				break;
			}
			case SERVER_RELIABLE_MESSAGE_RELOAD: {
				if ( idAsyncNetwork::verbose.GetBool() ) {
					common->Printf( "got MESSAGE_RELOAD from server\n" );
				}
				// simply reconnect, so that if the server restarts in pure mode we can get the right list and avoid spurious reloads
				cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "reconnect\n" );
				break;
			}
			case SERVER_RELIABLE_MESSAGE_ENTERGAME: {
				if ( gameInitId == GAME_INIT_ID_INVALID ) {
					break;
				}
				SendUserInfoToServer();
				game->SetUserInfo( clientNum, sessLocal.mapSpawnData.userInfo[ clientNum ], true );
				idAsyncNetwork::multiViewDemo.CaptureClientUserInfo( clientNum, sessLocal.mapSpawnData.userInfo[ clientNum ] );
				cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
				break;
			}
			default: {
				// pass reliable message on to game code
				if ( gameInitId != GAME_INIT_ID_INVALID ) {
					idAsyncNetwork::multiViewDemo.CaptureClientReliable( msg );
					game->ClientProcessReliableMessage( clientNum, msg );
				}
				break;
			}
		}
	}
}

/*
==================
idAsyncClient::ProcessChallengeResponseMessage
==================
*/
void idAsyncClient::ProcessChallengeResponseMessage( const netadr_t from, const idBitMsg &msg ) {	
	char serverGame[ MAX_STRING_CHARS ], serverGameBase[ MAX_STRING_CHARS ];

	if ( clientState != CS_CHALLENGING ) {
		common->Printf( "Unwanted challenge response received.\n" );
		return;
	}

	if ( msg.GetRemainingReadBits() < 48 ) {
		common->DPrintf( "Ignoring truncated challenge response from %s\n", Sys_NetAdrToString( from ) );
		return;
	}
	const int incomingChallenge = msg.ReadLong();
	const int incomingServerId = msg.ReadShort();
	msg.ReadString( serverGameBase, MAX_STRING_CHARS );
	msg.ReadString( serverGame, MAX_STRING_CHARS );
	if ( msg.IsReadOverflowed() ) {
		common->DPrintf( "Ignoring truncated challenge response from %s\n", Sys_NetAdrToString( from ) );
		return;
	}
	serverChallenge = incomingChallenge;
	serverId = incomingServerId;

	const bool otherGameDirectory = idStr::Icmp( cvarSystem->GetCVarString( "fs_game_base" ), serverGameBase ) ||
		idStr::Icmp( cvarSystem->GetCVarString( "fs_game" ), serverGame );
	// Do not follow a server into its game directory before its protocol is
	// known. A Quake 4 1.4.x server names q4mp here, which would be refused as
	// a missing mod and hide the real reason (CheckConnectServerProtocol). A
	// server that never answers getInfo is followed after a few tries, as before.
	if ( otherGameDirectory && !connectProtocolKnown && connectInfoRequests < CONNECT_PROTOCOL_INFO_REQUESTS ) {
		common->DPrintf( "%s runs game directory '%s'; waiting for its protocol before following it\n",
			Sys_NetAdrToString( from ), serverGame );
		connectChallengeDeferred = true;
		return;
	}

	// the server is running a different game... we need to reload in the correct fs_game
	// even pure pak checks would fail if we didn't, as there are files we may not even see atm
	// NOTE: we could read the pure list from the server at the same time and set it up for the restart
	// ( if the client can restart directly with the right pak order, then we avoid an extra reloadEngine later.. )
	if ( otherGameDirectory ) {
		// openQ4 MP-26: a Horde server that runs over The Awakening shares its
		// decls, entity numbering and pure packs with every client, so a client
		// without The Awakening cannot follow it. Refuse with the reason, as
		// for a Doom 3 server running an expansion the client lacks.
		if ( ( !idStr::Icmp( serverGameBase, "q4xbase" ) || !idStr::Icmp( serverGame, "q4xbase" ) ) &&
			 !fileSystem->GetAwakeningContentInfo().ready ) {
			const char *reason = common->GetLanguageDict()->GetString( "#str_41424" );
			common->Printf( "%s\n", reason );
			ClearPendingPackets();
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
			session->MessageBox( MSG_OK, reason, common->GetLanguageDict()->GetString( "#str_41425" ), false );
			return;
		}

		// bug #189 - if the server is running ROE and ROE is not locally installed, refuse to connect or we might crash
		if ( !fileSystem->HasD3XP() && ( !idStr::Icmp( serverGameBase, "d3xp" ) || !idStr::Icmp( serverGame, "d3xp" ) ) ) {
			common->Printf( "The server is running an expansion pack that is not installed on this client. Aborting the connection..\n" );
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
			return;
		}

		idStr modReason;
		idModInfo modInfo;
		if ( serverGameBase[ 0 ] &&
			 idStr::Icmp( serverGameBase, BASE_GAMEDIR ) &&
			 !fileSystem->GetModInfo( serverGameBase, modInfo, &modReason ) ) {
			common->Printf( "The server requires base mod '%s', but it is not runnable on this client: %s\n", serverGameBase, modReason.c_str() );
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
			return;
		}
		// The Awakening is not a mod; its readiness is checked above (MP-26)
		if ( serverGame[ 0 ] &&
			 idStr::Icmp( serverGame, BASE_GAMEDIR ) &&
			 idStr::Icmp( serverGame, "q4xbase" ) &&
			 !fileSystem->GetModInfo( serverGame, modInfo, &modReason ) ) {
			common->Printf( "The server requires mod '%s', but it is not runnable on this client: %s\n", serverGame, modReason.c_str() );
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
			return;
		}

		// openQ4 MP-26: following a Horde server over The Awakening; the
		// multiplayer reload keeps it mounted (FS_MultiplayerAwakeningAllowed)
		cvarSystem->SetCVarBool( "net_serverAwakening", !idStr::Icmp( serverGameBase, "q4xbase" ) || !idStr::Icmp( serverGame, "q4xbase" ) );

		common->Printf( "The server is running a different mod (%s-%s). Restarting..\n", serverGameBase, serverGame );
		cvarSystem->SetCVarString( "fs_game_base", serverGameBase );
		cvarSystem->SetCVarString( "fs_game", serverGame );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reloadEngine" );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "reconnect\n" );
		return;
	}

	common->DPrintf( "received connection challenge response from %s\n", Sys_NetAdrToString( from ) );

	// start sending connect packets instead of challenge request packets
	clientState = CS_CONNECTING;
	lastConnectTime = -9999;

	// take this address as the new server address.  This allows
	// a server proxy to hand off connections to multiple servers
	serverAddress = from;
}

/*
==================
AsyncClient_ReadConnectRoster

openQ4: the players already in the game when the server names them after its
server info, and this client joining them, for the loading screen's card. A
server that sends no block, or a malformed one, leaves the roster unknown;
the connection goes on either way.
==================
*/
static void AsyncClient_ReadConnectRoster( const idBitMsg &msg ) {
	if ( msg.GetRemainingReadBits() < 48 || msg.ReadLong() != static_cast<int>( idConnectRoster::TAG ) ) {
		common->DPrintf( "connect roster: none from this server\n" );
		return;
	}
	const int size = msg.ReadShort();
	if ( size <= 0 || size > static_cast<int>( idConnectRoster::MAX_BYTES ) || msg.GetRemainingReadBits() < size * 8 ) {
		common->DPrintf( "connect roster: a %d-byte block does not fit the message\n", size );
		return;
	}
	byte block[ idConnectRoster::MAX_BYTES ];
	idConnectRoster::roster_t roster;
	if ( msg.ReadData( block, size ) != size || msg.IsReadOverflowed() || !idConnectRoster::Decode( block, size, roster ) ) {
		common->DPrintf( "connect roster: a malformed %d-byte block was ignored\n", size );
		return;
	}
	common->DPrintf( "connect roster: %d players and %d connecting\n", roster.count, roster.connecting );
	for ( int i = 0; i < roster.count; i++ ) {
		const idConnectRoster::entry_t &entry = roster.entries[ i ];
		idDict info;
		info.Set( "ui_name", entry.name );
		info.Set( "ui_team", entry.team ? "Strogg" : "Marine" );
		info.Set( "ui_spectate", ( entry.flags & idConnectRoster::FLAG_SPECTATOR ) ? "Spectate" : "Play" );
		sessLocal.NoteRetainedLoadingPlayer( info );
	}
	sessLocal.NoteRetainedLoadingConnecting( roster.connecting );
	sessLocal.NoteRetainedLoadingPlayer( *cvarSystem->MoveCVarsToDict( CVAR_USERINFO ) );
}

/*
==================
idAsyncClient::ProcessConnectResponseMessage
==================
*/
void idAsyncClient::ProcessConnectResponseMessage( const netadr_t from, const idBitMsg &msg ) {
	int serverGameInitId, serverGameFrame, serverGameTime;
	idDict serverSI;

	if ( clientState >= CS_CONNECTED ) {
		common->Printf( "Duplicate connect received.\n" );
		return;
	}
	if ( clientState != CS_CONNECTING ) {
		common->Printf( "Connect response packet while not connecting.\n" );
		return;
	}
	if ( !Sys_CompareNetAdrBase( from, serverAddress ) ) {
		common->Printf( "Connect response from a different server.\n" );
		common->Printf( "%s should have been %s\n", Sys_NetAdrToString( from ), Sys_NetAdrToString( serverAddress ) );
		return;
	}

	if ( msg.GetRemainingReadBits() < 32 + 32 + 32 + 32 ) {
		common->Warning( "server sent a truncated connect response - aborting the connection" );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
		return;
	}
	const int serverClientNum = msg.ReadLong();
	serverGameInitId = msg.ReadLong();
	serverGameFrame = msg.ReadLong();
	serverGameTime = msg.ReadLong();
	msg.ReadDeltaDict( serverSI, NULL );

	// openQ4: this wire value ends up indexing userInfo and userCmds for the whole
	// session, so refuse the connection outright rather than accept a bad slot.
	if ( msg.IsReadOverflowed() || serverClientNum < 0 || serverClientNum >= MAX_ASYNC_CLIENTS ||
		 !AsyncClient_ValidNetworkTiming( serverGameFrame, serverGameTime ) ) {
		common->Warning( "server sent a malformed connect response - aborting the connection" );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
		return;
	}
	common->Printf( "received connect response from %s\n", Sys_NetAdrToString( from ) );
	// Nothing from the last server shows: the card lists the players this
	// server names, or none.
	sessLocal.ClearRetainedLoadingRoster();
	AsyncClient_ReadConnectRoster( msg );

	channel.Init( from, clientId, serverChallenge );
	clientNum = serverClientNum;
	clientState = CS_CONNECTED;
	// openQ4: this is the server's answer, so the time-out counts from it. Left at
	// -9999 until the first channel packet, CheckTimeout never ran for a server
	// that went silent after this reply, and the client waited on it for good.
	lastPacketTime = clientTime > 0 ? clientTime : 1;

	if ( serverGameInitId == GAME_INIT_ID_INVALID ) {
		// openQ4: a deferred reply (OutOfBandReply.h) fits one packet and names
		// no game. The full server info comes in the channel's game-init
		// message, which loads the map; until then this client reports no game,
		// which makes the server send it again if it was lost.
		deferredServerInfo = true;
		gameInitId = GAME_INIT_ID_INVALID;
		common->DPrintf( "connect response deferred the server info to the game-init message\n" );
	} else {
		InitGame( serverGameInitId, serverGameFrame, serverGameTime, serverSI );

		// load map
		session->SetGUI( NULL, NULL );
		sessLocal.ExecuteMapChange();
	}

	const std::uint32_t connectElapsed = AsyncClient_Elapsed( clientTime, lastConnectTime );
	const std::uint32_t maximumPrediction = static_cast<std::uint32_t>( AsyncClient_MaxPredictionMsec() );
	clientPredictTime = clientPrediction = static_cast<int>(
		connectElapsed < maximumPrediction ? connectElapsed : maximumPrediction );
	predictionMargin.Clear();
}

/*
==================
idAsyncClient::ProcessDisconnectMessage
==================
*/
void idAsyncClient::ProcessDisconnectMessage( const netadr_t from, const idBitMsg &msg ) {
	if ( clientState == CS_DISCONNECTED ) {
		common->Printf( "Disconnect packet while not connected.\n" );
		return;
	}
	if ( !AsyncClient_SameEndpoint( from, serverAddress ) ) {
		common->Printf( "Disconnect packet from unknown server.\n" );
		return;
	}
	if ( StaleDisconnectAfterResume() ) {
		common->Printf( "Network: ignoring the dropped connection's disconnect while reconnecting\n" );
		return;
	}
	// openQ4: this message travels outside the channel, so anyone who can put the
	// server's address on a packet could end a session with it. A server that still
	// holds the connection sends its key; one that no longer knows this client (it
	// restarted, or freed the slot) cannot, and by then it has stopped sending channel
	// packets. So without the key the message counts only once the server has been
	// silent for a few seconds.
	if ( clientState >= CS_CONNECTED ) {
		const bool keyed = msg.GetRemainingReadBits() >= 32 && msg.ReadLong() == channel.GetKey();
		if ( !keyed && lastPacketTime > 0 && clientTime - lastPacketTime < UNKEYED_DISCONNECT_SILENCE ) {
			common->Printf( "Network: ignoring a disconnect without this connection's key\n" );
			return;
		}
	}
	arenaCampaign.AbortMatch();
	session->Stop();
	session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_04320" ), NULL, true );
	session->StartMenu();
}

/*
==================
idAsyncClient::ProcessInfoResponseMessage
==================
*/
void idAsyncClient::ProcessInfoResponseMessage( const netadr_t from, const idBitMsg &msg ) {
	int i, protocol, index;
	networkServer_t serverInfo;
	bool verbose = false;

	if ( from.type == NA_LOOPBACK || cvarSystem->GetCVarBool( "developer" ) ) {
		verbose = true;
	}

	serverInfo.clients = 0;
	serverInfo.adr = from;
	serverInfo.challenge = msg.ReadLong();			// challenge
	protocol = msg.ReadLong();
	if ( CheckConnectServerProtocol( from, serverInfo.challenge, protocol ) ) {
		return;
	}
	if ( protocol != ASYNC_PROTOCOL_VERSION ) {
		common->Printf( "server %s ignored - protocol %d.%d, expected %d.%d\n", Sys_NetAdrToString( serverInfo.adr ), protocol >> 16, protocol & 0xffff, ASYNC_PROTOCOL_MAJOR, ASYNC_PROTOCOL_MINOR );
		return;
	}
	msg.ReadDeltaDict( serverInfo.serverInfo, NULL );

	if ( verbose ) {
		common->Printf( "server IP = %s\n", Sys_NetAdrToString( serverInfo.adr ) );
		serverInfo.serverInfo.Print();
	}
	for ( i = msg.ReadByte(); i < MAX_ASYNC_CLIENTS; i = msg.ReadByte() ) {
		if ( serverInfo.clients >= MAX_ASYNC_CLIENTS ) {
			common->Printf( "server %s ignored - too many clients in info response\n", Sys_NetAdrToString( serverInfo.adr ) );
			return;
		}
		serverInfo.pings[ serverInfo.clients ] = msg.ReadShort();
		serverInfo.rate[ serverInfo.clients ] = msg.ReadLong();
		msg.ReadString( serverInfo.nickname[ serverInfo.clients ], MAX_NICKLEN );
		if ( verbose ) {
			common->Printf( "client %2d: %s, ping = %d, rate = %d\n", i, serverInfo.nickname[ serverInfo.clients ], serverInfo.pings[ serverInfo.clients ], serverInfo.rate[ serverInfo.clients ] );
		}
		serverInfo.clients++;
	}
	serverInfo.OSMask = msg.ReadLong();
	if ( msg.IsReadOverflowed() ) {
		common->DPrintf( "server %s ignored - truncated info response\n", Sys_NetAdrToString( from ) );
		return;
	}
	index = serverList.InfoResponse( serverInfo );

	common->Printf( "%d: server %s - protocol %d.%d - %s\n", index, Sys_NetAdrToString( serverInfo.adr ), protocol >> 16, protocol & 0xffff, serverInfo.serverInfo.GetString( "si_name" ) );
}

/*
==================
idAsyncClient::CheckConnectServerProtocol

Handles the answer to the getInfo SetupConnection sends with each challenge.
A server speaking another protocol is refused here, with the reason, before the
connection follows it anywhere. Returns true when the answer was that one.
==================
*/
bool idAsyncClient::CheckConnectServerProtocol( const netadr_t from, int challenge, int protocol ) {
	if ( !active || ( clientState != CS_CHALLENGING && clientState != CS_CONNECTING ) ||
		challenge != clientId || !AsyncClient_SameEndpoint( from, serverAddress ) ) {
		return false;
	}
	if ( protocol == ASYNC_PROTOCOL_VERSION ) {
		connectProtocolKnown = true;
		if ( connectChallengeDeferred ) {
			// Ask again at once rather than at the next resend.
			connectChallengeDeferred = false;
			lastConnectTime = -9999;
		}
		return true;
	}

	common->Printf( "server %s uses protocol %d.%d, expected %d.%d - connection refused\n", Sys_NetAdrToString( from ),
		protocol >> 16, protocol & 0xffff, ASYNC_PROTOCOL_MAJOR, ASYNC_PROTOCOL_MINOR );
	const idStr reason = va( common->GetLanguageDict()->GetString( "#str_231570" ), Sys_NetAdrToString( from ),
		protocol >> 16, protocol & 0xffff, ASYNC_PROTOCOL_MAJOR, ASYNC_PROTOCOL_MINOR );
	ClearPendingPackets();
	cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
	session->MessageBox( MSG_OK, reason.c_str(), common->GetLanguageDict()->GetString( "#str_41561" ), false );
	return true;
}

/*
==================
idAsyncClient::ProcessPrintMessage
==================
*/
void idAsyncClient::ProcessPrintMessage( const netadr_t from, const idBitMsg &msg ) {
	char		raw[ MAX_STRING_CHARS ];
	char		string[ MAX_STRING_CHARS ];
	int			opcode;
	int			game_opcode = ALLOW_YES;
	const char	*retpass;

	opcode = msg.ReadLong();
	if ( opcode == SERVER_PRINT_GAMEDENY ) {
		game_opcode = msg.ReadLong();
	}
	msg.ReadString( raw, sizeof( raw ) );
	// look up localized string. if the message is not an #str_ format, we'll just get it back unchanged
	idStr::Copynz( string, common->GetLanguageDict()->GetString( raw ), sizeof( string ) );
	common->Printf( "%s\n", string );
	if ( opcode == SERVER_PRINT_RCON && game != NULL ) {
		game->ReceiveRemoteConsoleOutput( string );
	}
	// The server's answer to the Admin page's password check: "rcon
	// verified", or the bad password reply, by Doom 3's id from openQ4
	// servers or Quake 4's from retail ones. Also revoke cached remote admin
	// state if the current server rejects any subsequent rcon command.
	if ( opcode != SERVER_PRINT_GAMEDENY ) {
		const bool badPass = idStr::Cmp( raw, "#str_04847" ) == 0 || idStr::Cmp( raw, "#str_104847" ) == 0;
		if ( rconVerifyPending && !rconVerifyRefused && AsyncClient_SameEndpoint( from, rconVerifyAddress ) ) {
			if ( idStr::Cmp( raw, "#str_107250" ) == 0 ) {
				AnswerRconVerify( true );
				return;
			}
			if ( badPass ) {
				AnswerRconVerify( false );
				return;
			}
		} else if ( badPass && ( ( clientState >= CS_CONNECTED && AsyncClient_SameEndpoint( from, serverAddress ) ) ||
			( rcon2Request.state != RCON_REPLY_NONE && AsyncClient_SameEndpoint( from, rcon2Request.address ) ) ) ) {
			ClearRemoteConsoleRequest();
			if ( game != NULL ) {
				game->ProcessRconReturn( false );
			}
		}
	}
	if ( guiNetMenu != NULL ) {
		guiNetMenu->SetStateString( "status", string );
	}
	// openQ4: a server sends a denial or a bad-challenge notice only in answer to a
	// connection request. An out-of-band packet needs nothing but the server's address
	// on it, so past the handshake these are printed and not obeyed: one forged packet
	// used to disconnect an in-game player or open a password prompt over the match,
	// and a late duplicate of an accepted connect made a connected client reconnect.
	if ( opcode == SERVER_PRINT_GAMEDENY && ( clientState == CS_CHALLENGING || clientState == CS_CONNECTING ) ) {
		if ( game_opcode == ALLOW_BADPASS ) {
			retpass = session->MessageBox( MSG_PROMPT, common->GetLanguageDict()->GetString ( "#str_04321" ), string, true, "passprompt_ok" );
			ClearPendingPackets();
			if ( guiNetMenu != NULL ) {
				guiNetMenu->SetStateString( "status",  common->GetLanguageDict()->GetString ( "#str_04322" ));
			}
			if ( retpass ) {
				// #790
				cvarSystem->SetCVarString( "password", "" );
				cvarSystem->SetCVarString( "password", retpass );			
			} else {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
			}
		} else if ( game_opcode == ALLOW_NO ) {
			session->MessageBox( MSG_OK, string, common->GetLanguageDict()->GetString ( "#str_04323" ), true );
			ClearPendingPackets();
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		}
		// ALLOW_NOTYET just keeps running as usual. The GUI has an abort button
	} else if ( opcode == SERVER_PRINT_BADCHALLENGE && clientState == CS_CONNECTING ) {
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reconnect" );
	}
}

/*
==================
idAsyncClient::ProcessServersListMessage
==================
*/
void idAsyncClient::ProcessServersListMessage( const netadr_t from, const idBitMsg &msg ) {
	if ( !idAsyncNetwork::IsServerListMaster( from ) ) {
		common->DPrintf( "received a server list from %s - not a valid master\n", Sys_NetAdrToString( from ) );
		return;
	}
	while ( msg.GetRemaingData() >= 6 ) {
		int a,b,c,d;
		a = msg.ReadByte(); b = msg.ReadByte(); c = msg.ReadByte(); d = msg.ReadByte();
		serverList.AddServer( serverList.Num(), va( "%i.%i.%i.%i:%i", a, b, c, d, msg.ReadUShort() ) );
	}
	if ( msg.GetRemaingData() != 0 ) {
		common->DPrintf( "received a malformed server list from %s - trailing address data ignored\n", Sys_NetAdrToString( from ) );
	}
}

/*
==================
idAsyncClient::ProcessServersListExtMessage

The legacy "servers" reply is an untagged stream of four octet IPv4 records, so
it cannot carry an IPv6 address without desynchronizing every reader. This
extended reply tags each record with the separator convention shared by the
dpmaster family of master servers: '\' introduces a four byte IPv4 record and
'/' a sixteen byte IPv6 record, each followed by a two byte port in network
byte order. Note that idBitMsg::ReadUShort is little-endian, so the port is
assembled from explicit bytes rather than read as a short.
==================
*/
void idAsyncClient::ProcessServersListExtMessage( const netadr_t from, const idBitMsg &msg ) {
	if ( !idAsyncNetwork::IsServerListMaster( from ) ) {
		common->DPrintf( "received an extended server list from %s - not a valid master\n", Sys_NetAdrToString( from ) );
		return;
	}

	bool malformed = false;
	while ( msg.GetRemaingData() > 0 ) {
		const int separator = msg.ReadByte();
		int addressBytes;
		if ( separator == '\\' ) {
			addressBytes = 4;
		} else if ( separator == '/' ) {
			addressBytes = 16;
		} else {
			// dpmaster terminates the payload with "EOT\0\0\0"; anything else
			// here means the stream is no longer record aligned, so stop rather
			// than reinterpret the remainder as addresses.
			malformed = ( separator != 'E' );
			break;
		}

		// The port always follows the address, so a record that does not fit
		// the remaining payload is truncated and must not be read.
		if ( msg.GetRemaingData() < addressBytes + 2 ) {
			malformed = true;
			break;
		}

		netadr_t server;
		memset( &server, 0, sizeof( server ) );
		if ( addressBytes == 4 ) {
			for ( int octet = 0; octet < 4; octet++ ) {
				server.ip[octet] = msg.ReadByte();
			}
			server.type = NA_IP;
		} else {
			for ( int octet = 0; octet < 16; octet++ ) {
				server.ip6[octet] = msg.ReadByte();
			}
			server.type = NA_IP6;
		}
		const int portHigh = msg.ReadByte();
		const int portLow = msg.ReadByte();
		server.port = static_cast<unsigned short>( ( portHigh << 8 ) | portLow );

		// A record with no port cannot be pinged, and the unspecified address
		// is the master's own padding rather than a reachable server.
		if ( server.port == 0 ) {
			continue;
		}
		if ( server.type == NA_IP6 && idNetworkEndpoint::IsIPv6Unspecified( server.ip6 ) ) {
			continue;
		}

		serverList.AddServer( serverList.Num(), Sys_NetAdrToString( server ) );
	}

	if ( malformed ) {
		common->DPrintf( "received a malformed extended server list from %s - trailing address data ignored\n", Sys_NetAdrToString( from ) );
	}
}

/*
==================
idAsyncClient::ProcessAuthKeyMessage
==================
*/
void idAsyncClient::ProcessAuthKeyMessage( const netadr_t from, const idBitMsg &msg ) {
	(void)from;
	(void)msg;
	common->DPrintf( "ignoring legacy authKey message (CD key auth disabled)\n" );
}

/*
==================
idAsyncClient::ProcessVersionMessage
==================
*/
void idAsyncClient::ProcessVersionMessage( const netadr_t from, const idBitMsg &msg ) {
	char ignoredNetworkField[ MAX_STRING_CHARS ];
	(void)from;

	// openQ4 no longer asks a master server for updates (Updater.cpp reads the
	// signed GitHub release manifest instead). Consume the complete legacy
	// payload so a stray reply stays wire compatible, and ignore it: an
	// unauthenticated datagram must never supply instructions or choose what
	// the client downloads, opens, or executes.
	msg.ReadString( ignoredNetworkField, sizeof( ignoredNetworkField ) );
	(void)msg.ReadByte();
	msg.ReadString( ignoredNetworkField, sizeof( ignoredNetworkField ) );
	(void)msg.ReadByte();
	msg.ReadString( ignoredNetworkField, sizeof( ignoredNetworkField ) );
	common->DPrintf( "ignoring a legacy version reply\n" );
}

/*
==================
idAsyncClient::ValidatePureServerChecksums
==================
*/
bool idAsyncClient::ValidatePureServerChecksums( const netadr_t from, const idBitMsg &msg ) {
	int			i, numChecksums, numMissingChecksums;
	int			inChecksums[ MAX_PURE_PAKS ];
	int			inGamePakChecksum;
	int			missingChecksums[ MAX_PURE_PAKS ];
	int			missingGamePakChecksum;
	idBitMsg	dlmsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	// read checksums
	// pak checksums, in a 0-terminated list
	numChecksums = 0;
	do {
		i = msg.ReadLong( );
		if ( msg.IsReadOverflowed() ) {
			common->Warning( "truncated pure pak list from server; ignoring the list" );
			return false;
		}
		// openQ4: a list naming one pak twice passes every check here, asks for
		// a pure restart, and the restart then cannot match the second copy to
		// a pak and ends the client with a fatal error. Refuse the list.
		for ( int j = 0; i != 0 && j < numChecksums; j++ ) {
			if ( inChecksums[ j ] == i ) {
				common->Warning( "server sent pak checksum 0x%x twice in its pure list; ignoring the list", i );
				return false;
			}
		}
		inChecksums[ numChecksums++ ] = i;
		// just to make sure a broken message doesn't crash us
		if ( numChecksums >= MAX_PURE_PAKS ) {
			common->Warning( "MAX_PURE_PAKS ( %d ) exceeded in idAsyncClient::ProcessPureMessage\n", MAX_PURE_PAKS );
			return false;
		}
	} while ( i );
	inChecksums[ numChecksums ] = 0;
	inGamePakChecksum = msg.ReadLong();
	if ( msg.IsReadOverflowed() ) {
		common->Warning( "truncated pure game pak checksum from server; ignoring the list" );
		return false;
	}

	fsPureReply_t reply = fileSystem->SetPureServerChecksums( inChecksums, inGamePakChecksum, missingChecksums, &missingGamePakChecksum );
	// Images drawn from the generated image cache, or from an expanded loading
	// background file an older build left in the save folder, before the lock
	// must not outlive it. The lock already refuses both, so this reload
	// derives cached images from the pure paks and purges such backgrounds; if
	// any cannot be replaced, restart as before. (The session's own wide
	// loading screen is composed in memory and needs nothing here.)
	if ( reply == PURE_OK && fileSystem->TakePureImageCacheEviction() ) {
		if ( renderSystem == NULL || !renderSystem->ReloadGeneratedCacheImages() ) {
			common->Printf( "Cached images could not be reloaded for the pure server; restarting\n" );
			reply = PURE_RESTART;
		}
	}
	switch ( reply ) {
		case PURE_RESTART:
			// need to restart the filesystem with a different pure configuration
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
			// restart with the right FS configuration and get back to the server
			clientState = CS_PURERESTART;	
			fileSystem->SetRestartChecksums( inChecksums, inGamePakChecksum );
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reloadEngine" );
			return false;
		case PURE_MISSING: {

			idStr checksums;

			i = 0;
			while ( missingChecksums[ i ] ) {
				checksums += va( "0x%x ", missingChecksums[ i++ ] );
			}
			numMissingChecksums = i;

			if ( idAsyncNetwork::clientDownload.GetInteger() == 0 ) {
				// never any downloads
				idStr message = va( common->GetLanguageDict()->GetString( "#str_07210" ), Sys_NetAdrToString( from ) );

				if ( numMissingChecksums > 0 ) {
					message += va( common->GetLanguageDict()->GetString( "#str_06751" ), numMissingChecksums, checksums.c_str() );
				}
				if ( missingGamePakChecksum ) {
					message += va( common->GetLanguageDict()->GetString( "#str_06750" ), missingGamePakChecksum );
				}

				common->Printf( "%s", message.c_str() );
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
				session->MessageBox( MSG_OK, message, common->GetLanguageDict()->GetString( "#str_06735" ), true );
			} else {
				if ( clientState >= CS_CONNECTED ) {
					// we are already connected, reconnect to negociate the paks in connectionless mode
					cmdSystem->BufferCommandText( CMD_EXEC_NOW, "reconnect" );
					return false;
				}
				// ask the server to send back download info
				common->DPrintf( "missing %d paks: %s\n", numMissingChecksums + ( missingGamePakChecksum ? 1 : 0 ), checksums.c_str() );
				if ( missingGamePakChecksum ) {
					common->DPrintf( "game code pak: 0x%x\n", missingGamePakChecksum );
				}
				// store the requested downloads
				if ( GetDownloadRequest( missingChecksums, numMissingChecksums, missingGamePakChecksum ) == -1 ) {
					common->Warning( "OS secure random unavailable; download request cancelled" );
					return false;
				}
				// build the download request message
				// NOTE: in a specific function?
				dlmsg.Init( msgBuf, sizeof( msgBuf ) );
				dlmsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
				dlmsg.WriteString( "downloadRequest" );
				dlmsg.WriteLong( serverChallenge );
				dlmsg.WriteShort( clientId );
				// used to make sure the server replies to the same download request
				dlmsg.WriteLong( dlRequest );
				// special case the code pak - if we have a 0 checksum then we don't need to download it
				dlmsg.WriteLong( missingGamePakChecksum );
				// 0-terminated list of missing paks
				i = 0;
				while ( missingChecksums[ i ] ) {
					dlmsg.WriteLong( missingChecksums[ i++ ] );
				}
				dlmsg.WriteLong( 0 );
				clientPort.SendPacket( from, dlmsg.GetData(), dlmsg.GetSize() );
			}

			return false;
		}
		case PURE_NODLL:
			common->Printf( common->GetLanguageDict()->GetString( "#str_07211" ), Sys_NetAdrToString( from ) );
			cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
			return false;
		default:
			return true;
	}
	return true;
}

/*
==================
idAsyncClient::ProcessPureMessage
==================
*/
void idAsyncClient::ProcessPureMessage( const netadr_t from, const idBitMsg &msg ) {
	idBitMsg	outMsg;
	byte		msgBuf[ MAX_MESSAGE_SIZE ];
	int			i;
	int			inChecksums[ MAX_PURE_PAKS ];
	int			gamePakChecksum;

	if ( clientState != CS_CONNECTING ) {
		common->Printf( "clientState != CS_CONNECTING, pure msg ignored\n" );
		return;
	}

	if ( !ValidatePureServerChecksums( from, msg ) ) {
		return;
	}

	fileSystem->GetPureServerChecksums( inChecksums, -1, &gamePakChecksum );
	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
	outMsg.WriteString( "pureClient" );
	outMsg.WriteLong( serverChallenge );
	outMsg.WriteShort( clientId );
	i = 0;
	while ( inChecksums[ i ] ) {
		outMsg.WriteLong( inChecksums[ i++ ] );
	}
	outMsg.WriteLong( 0 );
	outMsg.WriteLong( gamePakChecksum );
	clientPort.SendPacket( from, outMsg.GetData(), outMsg.GetSize() );
}

/*
==================
idAsyncClient::ConnectionlessMessage
==================
*/
void idAsyncClient::ConnectionlessMessage( const netadr_t from, const idBitMsg &msg ) {
	char string[MAX_STRING_CHARS*2];  // M. Quinn - Even Balance - PB packets can go beyond 1024

	msg.ReadString( string, sizeof( string ) );

	// info response from a server, are accepted from any source
	if ( idStr::Icmp( string, "infoResponse" ) == 0 ) {
		ProcessInfoResponseMessage( from, msg );
		return;
	}

	// server lists, from any master the list query asked
	if ( idStr::Icmp( string, "servers" ) == 0 || idStr::Icmp( string, "serversExt" ) == 0 ) {
		if ( idAsyncNetwork::IsServerListMaster( from ) ) {
			if ( idStr::Icmp( string, "servers" ) == 0 ) {
				ProcessServersListMessage( from, msg );
			} else {
				// extended, address-family tagged server list
				ProcessServersListExtMessage( from, msg );
			}
			return;
		}
	}

	// from the authorizing master (slot 0) only:
	if ( Sys_CompareNetAdrBase( from, idAsyncNetwork::GetMasterAddress( ) ) ) {
		if ( idStr::Icmp( string, "authKey" ) == 0 ) {
			ProcessAuthKeyMessage( from, msg );
			return;
		}

		if ( idStr::Icmp( string, "newVersion" ) == 0 ) {
			ProcessVersionMessage( from, msg );
			return;
		}
	}

	const bool fromCurrentServer = active && AsyncClient_SameEndpoint( from, serverAddress );
	const bool fromPendingRcon = rcon2Request.state != RCON_REPLY_NONE &&
		AsyncClient_Elapsed( realTime, rcon2Request.startTime ) <= RCON2_CLIENT_TIMEOUT_MSEC &&
		AsyncClient_SameEndpoint( from, rcon2Request.address );
	const bool fromPendingRconOutput = fromPendingRcon &&
		( rcon2Request.state == RCON_REPLY_OUTPUT || rcon2Request.state == RCON_REPLY_LEGACY );

	// Remote-console opcodes have their own exact-endpoint capability. A
	// pending rcon request must not authorize this endpoint to inject game
	// control messages, and the game server must not manufacture rcon replies
	// when no matching request is pending.
	if ( idStr::Icmp( string, "rcon2ChallengeResponse" ) == 0 ) {
		if ( !fromPendingRcon ) {
			common->DPrintf( "got rcon2 challenge response from bad source: %s\n", Sys_NetAdrToString( from ) );
			return;
		}
		ProcessRemoteConsole2ChallengeResponse( from, msg );
		return;
	}
	if ( idStr::Icmp( string, "rcon2Complete" ) == 0 ) {
		if ( !fromPendingRcon ) {
			common->DPrintf( "got rcon2 completion from bad source: %s\n", Sys_NetAdrToString( from ) );
			return;
		}
		ProcessRemoteConsole2Complete( from, msg );
		return;
	}
	if ( idStr::Icmp( string, "print" ) == 0 ) {
		// A challenge request has not authorized an output window yet. Secure
		// rcon2 opens it only after the proof is sent; legacy mode keeps its
		// explicitly insecure bounded window for compatibility. Ordinary game
		// prints remain tied to the exact current-server endpoint.
		if ( !fromCurrentServer && !fromPendingRconOutput ) {
			common->DPrintf( "got print from bad source: %s\n", Sys_NetAdrToString( from ) );
			return;
		}
		if ( msg.GetRemainingReadBits() < 32 ) {
			common->DPrintf( "got truncated print from %s\n", Sys_NetAdrToString( from ) );
			return;
		}
		ProcessPrintMessage( from, msg );
		return;
	}

	// Everything below is game-session control and therefore requires the
	// exact current server endpoint. Merely owning an rcon reply window is not
	// sufficient authority.
	if ( !fromCurrentServer ) {
		common->DPrintf( "got game control message '%s' from bad source: %s\n", string, Sys_NetAdrToString( from ) );
		return;
	}

	// challenge response from the server we are connecting to
	if ( idStr::Icmp( string, "challengeResponse" ) == 0 ) {
		ProcessChallengeResponseMessage( from, msg );
		return;
	}

	// connect response from the server we are connecting to
	if ( idStr::Icmp( string, "connectResponse" ) == 0 ) {
		ProcessConnectResponseMessage( from, msg );
		return;
	}

	// a disconnect message from the server, which will happen if the server
	// dropped the connection but is still getting packets from this client
	if ( idStr::Icmp( string, "disconnect" ) == 0 ) {
		ProcessDisconnectMessage( from, msg );
		return;
	}

	// server pure list
	if ( idStr::Icmp( string, "pureServer" ) == 0 ) {
		ProcessPureMessage( from, msg );
		return;
	}

	if ( idStr::Icmp( string, "downloadInfo" ) == 0 ) {
		ProcessDownloadInfoMessage( from, msg );
		return;
	}

	common->DPrintf( "ignored message from %s: %s\n", Sys_NetAdrToString( from ), string );
}

/*
=================
idAsyncClient::ProcessMessage
=================
*/
void idAsyncClient::ProcessMessage( const netadr_t from, idBitMsg &msg ) {
	int id;

	id = msg.ReadShort();

	// check for a connectionless packet
	if ( id == CONNECTIONLESS_MESSAGE_ID ) {
		ConnectionlessMessage( from, msg );
		return;
	}

	if ( clientState < CS_CONNECTED ) {
		return;		// can't be a valid sequenced packet
	}

	if ( msg.GetRemaingData() < 4 ) {
		common->DPrintf( "%s: tiny packet\n", Sys_NetAdrToString( from ) );
		return;
	}

	// is this a packet from the server
	if ( !Sys_CompareNetAdrBase( from, channel.GetRemoteAddress() ) || id != serverId ) {
		common->DPrintf( "%s: sequenced server packet without connection\n", Sys_NetAdrToString( from ) );
		return;
	}

	if ( !channel.Process( from, clientTime, msg, serverMessageSequence ) ) {
		return;		// out of order, duplicated, fragment, etc.
	}

	lastPacketTime = clientTime;
	ProcessReliableServerMessages();
	// openQ4: a reliable message can end the connection - a disconnect, or
	// one this client refuses - and that shuts the channel down. The packet's
	// unreliable part was processed all the same: a ping then answered through
	// the dead channel's compressor, and a snapshot was read into a game whose
	// map had just been shut down.
	if ( clientState < CS_CONNECTED ) {
		return;
	}
	ProcessUnreliableServerMessage( msg );
}

/*
==================
idAsyncClient::SetupConnection
==================
*/
void idAsyncClient::SetupConnection( void ) {
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientTime - lastConnectTime < SETUP_CONNECTION_RESEND_TIME ) {
		return;
	}

	if ( clientState == CS_CHALLENGING ) {
		// A host name's next address gets its turn once this one has let
		// CONNECT_CHALLENGES_PER_CANDIDATE challenges go unanswered. The first
		// answer wins, wherever it comes from (ProcessChallengeResponseMessage).
		idNetworkEndpoint::connectFailover_t failover;
		failover.count = connectCandidateCount;
		failover.index = connectCandidateIndex;
		failover.sent = connectChallengesSent;
		if ( idNetworkEndpoint::FailoverBeforeChallenge( failover ) ) {
			common->Printf( "no answer from %s after %d challenges; trying %s (address %d of %d)\n",
				Sys_NetAdrToString( serverAddress ), idNetworkEndpoint::CONNECT_CHALLENGES_PER_CANDIDATE,
				Sys_NetAdrToString( connectCandidates[ failover.index ] ), failover.index + 1, failover.count );
			serverAddress = connectCandidates[ failover.index ];
			if ( guiNetMenu != NULL ) {
				guiNetMenu->SetStateString( "status", va( common->GetLanguageDict()->GetString( "#str_06749" ), Sys_NetAdrToString( serverAddress ) ) );
			}
			connectInfoRequests = 0;
			connectProtocolKnown = false;
			connectChallengeDeferred = false;
		}
		connectCandidateIndex = failover.index;
		connectChallengesSent = failover.sent;

		// Ask for the server's info ahead of the challenge, so its protocol is
		// normally known by the time the challenge answer arrives. The reply
		// echoes clientId, which marks it as this request's.
		if ( !connectProtocolKnown ) {
			msg.Init( msgBuf, sizeof( msgBuf ) );
			msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
			msg.WriteString( "getInfo" );
			msg.WriteLong( clientId );
			clientPort.SendPacket( serverAddress, msg.GetData(), msg.GetSize() );
			connectInfoRequests++;
		}

		common->Printf( "sending challenge to %s\n", Sys_NetAdrToString( serverAddress ) );
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
		msg.WriteString( "challenge" );
		msg.WriteLong( clientId );
		clientPort.SendPacket( serverAddress, msg.GetData(), msg.GetSize() );
	} else if ( clientState == CS_CONNECTING ) {
		common->DPrintf( "sending authenticated connect request to %s\n", Sys_NetAdrToString( serverAddress ) );
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteShort( CONNECTIONLESS_MESSAGE_ID );
		msg.WriteString( "connect" );
		msg.WriteLong( ASYNC_PROTOCOL_VERSION );
#if ID_FAKE_PURE
		// fake win32 OS - might need to adapt depending on the case
		msg.WriteShort( 0 );
#else
		msg.WriteShort( BUILD_OS_ID );
#endif
		msg.WriteLong( clientDataChecksum );
		msg.WriteLong( serverChallenge );
		msg.WriteShort( clientId );
		msg.WriteLong( cvarSystem->GetCVarInteger( "net_clientMaxRate" ) );
		msg.WriteString( cvarSystem->GetCVarString( "com_guid" ) );
		msg.WriteString( cvarSystem->GetCVarString( "password" ), -1 );
		// do not make the protocol depend on PB
		msg.WriteShort( 0 );
		// openQ4: what this client can take (OutOfBandReply.h); servers that do
		// not know the tag stop reading before it.
		msg.WriteLong( idOutOfBandReply::CAPABILITY_TAG );
		msg.WriteLong( idOutOfBandReply::CAPABILITIES );
		clientPort.SendPacket( serverAddress, msg.GetData(), msg.GetSize() );
		
		if ( idAsyncNetwork::LANServer.GetBool() ) {
			common->Printf( "net_LANServer is set, connecting in LAN mode\n" );
		}
	} else {
		return;
	}

	lastConnectTime = clientTime;
}

/*
==================
idAsyncClient::SendReliableGameMessage
==================
*/
void idAsyncClient::SendReliableGameMessage( const idBitMsg &msg ) {
	if ( idAsyncNetwork::multiViewDemo.IsPlaying() ) {
		return;
	}
	idBitMsg	outMsg;
	byte		msgBuf[MAX_MESSAGE_SIZE];

	if ( clientState < CS_INGAME || msg.GetSize() < 0 || msg.GetSize() > MAX_MESSAGE_SIZE - 1 ) {
		return;
	}

	outMsg.Init( msgBuf, sizeof( msgBuf ) );
	outMsg.WriteByte( CLIENT_RELIABLE_MESSAGE_GAME );
	outMsg.WriteData( msg.GetData(), msg.GetSize() );
	// openQ4: backpressure, not a programming error - see SendUserInfoToServer.  The
	// disconnect is buffered rather than immediate because this runs from game code.
	if ( !channel.SendReliableMessage( outMsg ) ) {
		common->Warning( "client->server reliable message queue overflowed, disconnecting" );
		// Deliberately NOT ClearReliableMessages(): that re-inits reliableSend to
		// sequence 1 while the server still expects the next sequence after the one
		// it last accepted, so every later message - including the disconnect notice
		// itself - would be silently discarded and the server would hold a ghost slot
		// until the client timeout.  The queue dies with the channel a moment later.
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "disconnect\n" );
	}
}

/*
==================
idAsyncClient::Idle
==================
*/
void idAsyncClient::Idle( void ) {
	// also need to read mouse for the connecting guis
	usercmdGen->GetDirectUsercmd();

	SendEmptyToServer();
}

/*
==================
idAsyncClient::UpdateTime
==================
*/
int idAsyncClient::UpdateTime( int clamp ) {
	int time, msec;

	time = Sys_Milliseconds();
	msec = idMath::ClampInt( 0, clamp, time - realTime );
	realTime = time;
	clientTime += msec;
	return msec;
}

/*
==================
idAsyncClient::RunFrame
==================
*/
void idAsyncClient::RunFrame( bool allowBlocking ) {
	int			msec, size;
	bool		newPacket;
	idBitMsg	msg;
	byte		msgBuf[MAX_MESSAGE_SIZE];
	netadr_t	from;

	msec = UpdateTime( CLIENT_FRAME_CLAMP_MSEC );

	// openQ4: the commands that fell due during the frame just ended are made only now, so a
	// frame longer than the target covers sends them late; PredictionMargin.h turns such
	// frames into a margin, which the snapshots read below add to the target.
	if ( !idAsyncNetwork::clientPredictionMargin.GetBool() ) {
		predictionMargin.Clear();
	} else if ( clientState == CS_INGAME ) {
		predictionMargin.Frame( clientTime, msec, CLIENT_FRAME_CLAMP_MSEC, AsyncClient_PredictionCoverMsec( gameFrame ) );
	}

	if ( !clientPort.GetPort() ) {
		return;
	}
	UpdateRemoteConsoleRequest();

	// handle ongoing pk4 downloads and patch downloads
	HandleDownloads();

	gameTimeResidual += msec;

	// spin in place processing incoming packets until enough time lapsed to run a new game frame
	do {

		do {
			const int nextGameFrameMsec = AsyncClient_NextGameFrameMsec( gameFrame );
			const int packetTimeout = allowBlocking ? ( nextGameFrameMsec - ( gameTimeResidual + clientPredictTime ) - 1 ) : -1;

			// Foreground high-refresh netplay polls instead of blocking so presentation can
			// continue between the authoritative 60 Hz client/server game frames.
			newPacket = clientPort.GetPacketBlocking( from, msgBuf, size, sizeof( msgBuf ), packetTimeout );
			if ( newPacket ) {
				msg.Init( msgBuf, sizeof( msgBuf ) );
				msg.SetSize( size );
				msg.BeginReading();
				ProcessMessage( from, msg );
			}

			msec = UpdateTime( CLIENT_FRAME_CLAMP_MSEC );
			gameTimeResidual += msec;

		} while( newPacket );

		if ( !allowBlocking ) {
			break;
		}

	} while( gameTimeResidual + clientPredictTime < AsyncClient_NextGameFrameMsec( gameFrame ) );

	// update server list
	serverList.RunFrame();
	// openQ4 MP-19: what the HTTPS server list named, once it has arrived
	{
		std::vector<std::string> listed;
		std::string listUrl, listError;
		if ( serverListFallback.Poll( listed, listUrl, listError ) ) {
			if ( !listError.empty() ) {
				common->Printf( "server list: %s: %s\n", listUrl.c_str(), listError.c_str() );
			} else {
				for ( size_t i = 0; i < listed.size(); i++ ) {
					serverList.AddServer( serverList.Num(), listed[ i ].c_str() );
				}
				common->Printf( "server list: %d server(s) from %s\n", static_cast<int>( listed.size() ), listUrl.c_str() );
			}
		}
	}

	if ( clientState == CS_DISCONNECTED ) {
		usercmdGen->GetDirectUsercmd();
		gameTimeResidual = AsyncClient_NextGameFrameMsec( gameFrame ) - 1;
		clientPredictTime = 0;
		return;
	}

	if ( clientState == CS_PURERESTART ) {
		clientState = CS_DISCONNECTED;
		Reconnect();
		gameTimeResidual = AsyncClient_NextGameFrameMsec( gameFrame ) - 1;
		clientPredictTime = 0;
		return;
	}

	// if not connected setup a connection
	if ( clientState < CS_CONNECTED ) {
		// also need to read mouse for the connecting guis
		usercmdGen->GetDirectUsercmd();
		SetupConnection();
		gameTimeResidual = AsyncClient_NextGameFrameMsec( gameFrame ) - 1;
		clientPredictTime = 0;
		return;
	}

	if ( CheckResume() || CheckTimeout() ) {
		return;
	}

	// if not yet in the game send empty messages to keep data flowing through the channel
	if ( clientState < CS_INGAME ) {
		Idle();
		gameTimeResidual = 0;
		return;
	}

	// check for user info changes
	if ( cvarSystem->GetModifiedFlags() & CVAR_USERINFO ) {
		game->ThrottleUserInfo( );
		SendUserInfoToServer( );
		game->SetUserInfo( clientNum, sessLocal.mapSpawnData.userInfo[ clientNum ], true );
		idAsyncNetwork::multiViewDemo.CaptureClientUserInfo( clientNum, sessLocal.mapSpawnData.userInfo[ clientNum ] );
		cvarSystem->ClearModifiedFlags( CVAR_USERINFO );
	}

	// Quake 4 services client work once per presentation frame, including
	// reliable referee challenges and UI updates, even without a prediction tic.
	game->ClientRun();

	if ( gameTimeResidual + clientPredictTime >= AsyncClient_NextGameFrameMsec( gameFrame ) ) {
		lastFrameDelta = 0;
	}

	// generate user commands for the predicted time
	usercmdsSentThisFrame = 0;
	while ( gameTimeResidual + clientPredictTime >= AsyncClient_NextGameFrameMsec( gameFrame ) ) {
		const int nextGameFrameMsec = AsyncClient_NextGameFrameMsec( gameFrame );

		// send the user commands of this client to the server
		SendUsercmdsToServer();

		// update time
		gameFrame++;
		// openQ4: keep the client's game clock on the same ladder the game itself
		// uses (see idAsyncServer::RunFrame) so replicated timestamps compare
		// against a clock that means the same thing on both ends.
		gameTime = gameFrame * common->GetUserCmdMSec();
		gameTimeResidual -= nextGameFrameMsec;

		// run from the snapshot up to the local game frame
		while ( snapshotGameFrame < gameFrame ) {

			lastFrameDelta++;

			// duplicate usercmds for clients if no new ones are available
			DuplicateUsercmds( snapshotGameFrame, snapshotGameTime );

			// indicate the last prediction frame before a render
			bool lastPredictFrame = ( snapshotGameFrame + 1 >= gameFrame && gameTimeResidual + clientPredictTime < AsyncClient_NextGameFrameMsec( gameFrame ) );

			// run client prediction
			gameReturn_t ret = game->ClientPrediction( clientNum, userCmds[ snapshotGameFrame & ( MAX_USERCMD_BACKUP - 1 ) ], lastPredictFrame );

			idAsyncNetwork::ExecuteSessionCommand( ret.sessionCommand );

			snapshotGameFrame++;
			snapshotGameTime = snapshotGameFrame * common->GetUserCmdMSec();
		}
	}

	// openQ4: a snapshot read on a frame with no tic due. A client polls its socket on
	// every rendered frame, and a snapshot puts the game on the server's frame: the
	// game clock steps back by the whole prediction lead and every entity, the local
	// player included, sits where the server had it. The replay above runs only when a
	// tic falls due, so above 60 fps most snapshots (about 58% at 144 fps) left that
	// state to be drawn for a frame or two: the presentation clock re-anchored on the
	// backward step and again after the next tic, and camera interpolation switched
	// off for those frames. Replay to the client's frame now; these frames were due
	// for replay at the next tic anyway, so the work only moves.
	while ( snapshotGameFrame < gameFrame ) {

		lastFrameDelta++;

		// duplicate usercmds for clients if no new ones are available
		DuplicateUsercmds( snapshotGameFrame, snapshotGameTime );

		// the last of them is the frame the render shows
		const bool lastReplayFrame = ( snapshotGameFrame + 1 >= gameFrame );

		gameReturn_t ret = game->ClientPrediction( clientNum, userCmds[ snapshotGameFrame & ( MAX_USERCMD_BACKUP - 1 ) ], lastReplayFrame );

		idAsyncNetwork::ExecuteSessionCommand( ret.sessionCommand );

		snapshotGameFrame++;
		snapshotGameTime = snapshotGameFrame * common->GetUserCmdMSec();
	}
	game->ClientEndFrame();
}

/*
==================
idAsyncClient::PacifierUpdate
==================
*/
void idAsyncClient::PacifierUpdate( void ) {
	if ( idAsyncNetwork::multiViewDemo.IsPlaying() ) {
		return;
	}
	if ( !IsActive() ) {
		return;
	}
	realTime = Sys_Milliseconds();
	SendEmptyToServer( false, true );
}

/*
==================
idAsyncClient::SendVersionCheck
==================
*/
void idAsyncClient::SendVersionCheck( bool fromMenu ) {
	// The Quake 4 master-server query never knew about openQ4 releases and
	// reported "up to date" whenever id's server stayed silent (#227). The
	// updater checks the signed manifest of the latest GitHub release.
	Updater_Check( fromMenu );
}

/*
==================
idAsyncClient::HandleDownloads
==================
*/
void idAsyncClient::HandleDownloads( void ) {

	if ( backgroundDownload.completed ) {
		// only enter these if the download slot is free
		if ( dlList.Num() ) {

			int numPaks = dlList.Num();
			int pakCount = 1;
			int progress_start, progress_end;
			currentDlSize = 0;

			do {

				if ( dlList[ 0 ].url[ 0 ] == '\0' ) {
					// ignore empty files
					dlList.RemoveIndex( 0 );
					continue;
				}
				common->Printf( "start download for %s\n", dlList[ 0 ].url.c_str() );

				idFile_Permanent *f = static_cast< idFile_Permanent *>( fileSystem->MakeTemporaryFile( ) );
				if ( !f ) {
					common->Warning( "could not create temporary file" );
					dlList.Clear();
					return;
				}

				backgroundDownload.completed = false;
				backgroundDownload.opcode = DLTYPE_URL;
				backgroundDownload.f = f;
				backgroundDownload.url.status = DL_WAIT;
				backgroundDownload.url.expectedSize = dlList[ 0 ].size;
				backgroundDownload.url.dlnow = 0;
				backgroundDownload.url.dltotal = 0;
				backgroundDownload.url.url = dlList[ 0 ].url;
				fileSystem->BackgroundDownload( &backgroundDownload );
				idStr dltitle;
				// "Downloading %s"
				const char *downloadFormat = common->GetLanguageDict()->GetString( "#str_07213" );
				const char *downloadPlaceholder = strstr( downloadFormat, "%s" );
				if ( downloadPlaceholder != NULL ) {
					dltitle.Append( downloadFormat, static_cast<int>( downloadPlaceholder - downloadFormat ) );
					dltitle += dlList[ 0 ].filename;
					dltitle += downloadPlaceholder + 2;
				} else {
					dltitle = downloadFormat;
					dltitle += " ";
					dltitle += dlList[ 0 ].filename;
				}
				if ( numPaks > 1 ) {
					dltitle += va( " (%d/%d)", pakCount, numPaks );
				}
				if ( totalDlSize ) {
					progress_start = (int)( (float)currentDlSize * 100.0f / (float)totalDlSize );
					progress_end = (int)( (float)( currentDlSize + dlList[ 0 ].size ) * 100.0f / (float)totalDlSize );
				} else {
					progress_start = 0;
					progress_end = 100;
				}
				session->DownloadProgressBox( &backgroundDownload, dltitle, progress_start, progress_end );
				if ( dlList.Num() == 0 ) {
					AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
					return;
				}
				if ( backgroundDownload.url.status == DL_DONE ) {				
					idFile		*saveas;
					const int	CHUNK_SIZE = 1024 * 1024;
					byte		*buf;
					int			remainlen;
					int			readlen;
					int			retlen;
					int			checksum;

					common->Printf( "file downloaded\n" );
					idStr finalPath = cvarSystem->GetCVarString( "fs_savepath" );
					finalPath.AppendPath( dlList[ 0 ].filename );
					idFile *existingDestination = fileSystem->OpenExplicitFileRead( finalPath );
					if ( existingDestination ) {
						fileSystem->CloseFile( existingDestination );
						common->Warning( "refusing to replace existing download destination '%s'", finalPath.c_str() );
						AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
						dlList.Clear();
						session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07215" ), common->GetLanguageDict()->GetString( "#str_07216" ), true );
						return;
					}
					fileSystem->CreateOSPath( finalPath );
					// do the final copy ourselves so we do by small chunks in case the file is big
					saveas = fileSystem->OpenExplicitFileWrite( finalPath );
					if ( !saveas ) {
						common->Warning( "could not open download destination '%s'", finalPath.c_str() );
						AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
						dlList.Clear();
						session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07215" ), common->GetLanguageDict()->GetString( "#str_07216" ), true );
						return;
					}
					buf = (byte*)Mem_Alloc( CHUNK_SIZE );
					if ( !buf ) {
						common->Warning( "could not allocate copy buffer for download '%s'", finalPath.c_str() );
						AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
						fileSystem->CloseFile( saveas );
						fileSystem->RemoveExplicitFile( finalPath );
						dlList.Clear();
						session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07215" ), common->GetLanguageDict()->GetString( "#str_07216" ), true );
						return;
					}
					f->Seek( 0, FS_SEEK_END );
					remainlen = f->Tell();
					f->Seek( 0, FS_SEEK_SET );
					bool copyFailed = remainlen < 0;
					while ( !copyFailed && remainlen > 0 ) {
						readlen = Min( remainlen, CHUNK_SIZE );
						retlen = f->Read( buf, readlen );
						if ( retlen != readlen ) {
							common->Warning( "short read %d of %d while saving download '%s'", retlen, readlen, finalPath.c_str() );
							copyFailed = true;
							break;
						}
						retlen = saveas->Write( buf, readlen );
						if ( retlen != readlen ) {
							common->Warning( "short write %d of %d while saving download '%s'", retlen, readlen, finalPath.c_str() );
							copyFailed = true;
							break;
						}
						remainlen -= readlen;
					}
					AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
					fileSystem->CloseFile( saveas );
					Mem_Free( buf );
					if ( copyFailed ) {
						fileSystem->RemoveExplicitFile( finalPath );
						dlList.Clear();
						session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07215" ), common->GetLanguageDict()->GetString( "#str_07216" ), true );
						return;
					}
					common->Printf( "saved as %s\n", finalPath.c_str() );
					
					// verify the checksum before mounting the pk4 on searchPaths
					checksum = FS_AddVerifiedZipFile( dlList[ 0 ].filename, dlList[ 0 ].checksum );

					// verify the checksum to be what the server says
					if ( !checksum || checksum != dlList[ 0 ].checksum ) {
						// "pak is corrupted ( checksum 0x%x, expected 0x%x )"
						session->MessageBox( MSG_OK, va( common->GetLanguageDict()->GetString( "#str_07214" ) , checksum, dlList[0].checksum ), "Download failed", true );
						fileSystem->RemoveExplicitFile( finalPath );
						dlList.Clear();
						return;
					}

					currentDlSize += dlList[ 0 ].size;
					
				} else {
					common->Warning( "download failed: %s", dlList[ 0 ].url.c_str() );
					if ( backgroundDownload.url.dlerror[ 0 ] ) {
						common->Warning( "curl error: %s", backgroundDownload.url.dlerror );
					}
					AsyncClient_CloseBackgroundDownloadFile( backgroundDownload );
					// "The download failed or was cancelled"
					// "Download failed"
					session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07215" ), common->GetLanguageDict()->GetString( "#str_07216" ), true );
					dlList.Clear();
					return;
				}

				pakCount++;
				dlList.RemoveIndex( 0 );			
			} while ( dlList.Num() );
			
			// all downloads successful - do the dew
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "reconnect\n" );
		}
	}
}

/*
===============
idAsyncClient::SendAuthCheck
===============
*/
bool idAsyncClient::SendAuthCheck( const char *cdkey, const char *xpkey ) {
	(void)cdkey;
	(void)xpkey;
	return false;
}

/*
===============
idAsyncClient::CheckTimeout
===============
*/
bool idAsyncClient::CheckTimeout( void ) {
	const int64 timeoutMsec = static_cast<int64>( Max( 1, idAsyncNetwork::clientServerTimeout.GetInteger() ) ) * 1000;
	if ( lastPacketTime > 0 && ( static_cast<int64>( clientTime ) - static_cast<int64>( lastPacketTime ) > timeoutMsec ) ) {
		session->StopBox();
		session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString ( "#str_04328" ), common->GetLanguageDict()->GetString ( "#str_04329" ), true );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		return true;
	}
	return false;
}

/*
===============
idAsyncClient::ProcessDownloadInfoMessage
===============
*/
void idAsyncClient::ProcessDownloadInfoMessage( const netadr_t from, const idBitMsg &msg ) {
	char			buf[ MAX_STRING_CHARS ];
	if ( msg.GetRemainingReadBits() < 40 ) {
		common->Warning( "truncated download info header from server, ignored" );
		return;
	}
	int				srvDlRequest = msg.ReadLong();
	int				infoType = msg.ReadByte();
	int				pakDl;
	int				pakIndex;
	
	pakDlEntry_t	entry;
	bool			gotAllFiles = true;
	idStr			sizeStr;
	bool			gotGame = false;

	if ( dlRequest == -1 || srvDlRequest != dlRequest ) {
		common->Warning( "bad download id from server, ignored" );
		return;
	}
	// mark the dlRequest as dead now whatever how we process it
	dlRequest = -1;

	if ( infoType == SERVER_DL_REDIRECT ) {
		msg.ReadString( buf, MAX_STRING_CHARS );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		if ( !idURLPolicy::IsAllowedHTTPURL( buf ) ) {
			common->Warning( "server supplied an invalid download information URL; request ignored" );
			return;
		}
		// "You are missing required pak files to connect to this server.\nThe server gave a web page though:\n%s\nDo you want to go there now?"
		// "Missing required files"
		if ( AsyncClient_Answered( session->MessageBox( MSG_YESNO, va( common->GetLanguageDict()->GetString( "#str_07217" ), buf ),
								  common->GetLanguageDict()->GetString( "#str_07218" ), true, "yes" ) ) ) {
			sys->OpenURL( buf, true );
		}
	} else if ( infoType == SERVER_DL_LIST ) {
		// Copy the pending request metadata before disconnecting because
		// disconnect invokes Clear(), which resets dlCount and dlChecksums.
		const int requestedDlCount = dlCount;
		int requestedChecksums[ MAX_PURE_PAKS ];
		memcpy( requestedChecksums, dlChecksums, sizeof( requestedChecksums ) );
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		if ( dlList.Num() ) {
			common->Warning( "tried to process a download list while already busy downloading things" );
			return;
		}
		if ( requestedDlCount < 0 || requestedDlCount > MAX_PURE_PAKS ) {
			common->Warning( "bad download count %d from pending request", requestedDlCount );
			return;
		}
		// read the URLs, check against what we requested, prompt for download
		pakIndex = -1;
		totalDlSize = 0;
		do {
			pakIndex++;
			pakDl = msg.ReadByte();
			if ( msg.IsReadOverflowed() ) {
				common->Warning( "truncated download info message from server; download list ignored" );
				dlList.Clear();
				return;
			}
			if ( pakDl != SERVER_PAK_END && pakIndex >= requestedDlCount ) {
				common->Warning( "server sent more download entries than requested" );
				dlList.Clear();
				return;
			}
			if ( pakDl == SERVER_PAK_YES ) {
				if ( requestedChecksums[ pakIndex ] == 0 ) {
					common->Warning( "server offered an unsolicited download entry at index %d; download list ignored", pakIndex );
					dlList.Clear();
					return;
				}
				if ( pakIndex == 0 ) {
					gotGame = true;
				}
				msg.ReadString( buf, MAX_STRING_CHARS );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "truncated download filename from server; download list ignored" );
					dlList.Clear();
					return;
				}
				if ( !AsyncClient_IsSafeDownloadPath( buf ) ) {
					common->Warning( "server sent unsafe download path '%s'; download list ignored", buf );
					dlList.Clear();
					return;
				}
				entry.filename = buf;
				msg.ReadString( buf, MAX_STRING_CHARS );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "truncated download URL from server; download list ignored" );
					dlList.Clear();
					return;
				}
				if ( !idURLPolicy::IsAllowedHTTPURL( buf ) ) {
					common->Warning( "server supplied a package URL outside the bounded HTTP/HTTPS policy; download list ignored" );
					dlList.Clear();
					return;
				}
				entry.url = buf;
				entry.size = msg.ReadLong();
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "truncated download size from server; download list ignored" );
					dlList.Clear();
					return;
				}
				if ( entry.size <= 0 || totalDlSize > idMath::INT_MAX - entry.size ) {
					common->Warning( "server sent invalid download size %d for '%s'; download list ignored", entry.size, entry.filename.c_str() );
					dlList.Clear();
					return;
				}
				// checksums are not transmitted, we read them from the dl request we sent
				entry.checksum = requestedChecksums[ pakIndex ];
				totalDlSize += entry.size;
				dlList.Append( entry );
				common->Printf( "download %s from %s ( 0x%x )\n", entry.filename.c_str(), entry.url.c_str(), entry.checksum );
			} else if ( pakDl == SERVER_PAK_NO ) {
				msg.ReadString( buf, MAX_STRING_CHARS );
				if ( msg.IsReadOverflowed() ) {
					common->Warning( "truncated download info entry from server; download list ignored" );
					dlList.Clear();
					return;
				}
				entry.filename = buf;
				entry.url = "";
				entry.size = 0;
				entry.checksum = 0;
				dlList.Append( entry );
				// first pak is game pak, only fail it if we actually requested it
				if ( pakIndex != 0 || requestedChecksums[ 0 ] != 0 ) {
					common->Printf( "no download offered for %s ( 0x%x )\n", entry.filename.c_str(), requestedChecksums[ pakIndex ] );
					gotAllFiles = false;
				}
			} else if ( pakDl != SERVER_PAK_END ) {
				common->Warning( "server sent invalid download entry type %d", pakDl );
				dlList.Clear();
				return;
			}			
		} while ( pakDl != SERVER_PAK_END );
		if ( dlList.Num() < requestedDlCount ) {
			common->Printf( "%d files were ignored by the server\n", requestedDlCount - dlList.Num() );
			gotAllFiles = false;
		}
		sizeStr.BestUnit( "%.2f", totalDlSize, MEASURE_SIZE );
		if ( totalDlSize == 0 ) {
			// was no downloadable stuff for us
			// "Can't connect to the pure server: no downloads offered"
			// "Missing required files"
			dlList.Clear();
			session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07219" ), common->GetLanguageDict()->GetString( "#str_07218" ), true );
			return;
		}
		bool asked = false;
		if ( gotGame ) {
			asked = true;
			// "You need to download game code to connect to this server. Are you sure? You should only answer yes if you trust the server administrators."
			// "Missing game binaries"
			if ( !AsyncClient_Answered( session->MessageBox( MSG_YESNO, common->GetLanguageDict()->GetString( "#str_07220" ), common->GetLanguageDict()->GetString( "#str_07221" ), true, "yes" ) ) ) {
				dlList.Clear();
				return;
			}
		}
		if ( !gotAllFiles ) {
			asked = true;
			// "The server only offers to download some of the files required to connect ( %s ). Download anyway?"
			// "Missing required files"
			if ( !AsyncClient_Answered( session->MessageBox( MSG_YESNO, va( common->GetLanguageDict()->GetString( "#str_07222" ), sizeStr.c_str() ),
									   common->GetLanguageDict()->GetString( "#str_07218" ), true, "yes" ) ) ) {
				dlList.Clear();
				return;
			}
		}
		if ( !asked && idAsyncNetwork::clientDownload.GetInteger() == 1 ) {
			// "You need to download some files to connect to this server ( %s ), proceed?"
			// "Missing required files"
			if ( !AsyncClient_Answered( session->MessageBox( MSG_YESNO, va( common->GetLanguageDict()->GetString( "#str_07224" ), sizeStr.c_str() ),
									   common->GetLanguageDict()->GetString( "#str_07218" ), true, "yes" ) ) ) {
				dlList.Clear();
				return;
			}
		}
	} else {
		cmdSystem->BufferCommandText( CMD_EXEC_NOW, "disconnect" );
		// "You are missing some files to connect to this server, and the server doesn't provide downloads."
		// "Missing required files"
		session->MessageBox( MSG_OK, common->GetLanguageDict()->GetString( "#str_07223" ), common->GetLanguageDict()->GetString( "#str_07218" ), true );
	}
}

/*
===============
idAsyncClient::GetDownloadRequest
===============
*/
int idAsyncClient::GetDownloadRequest( const int checksums[ MAX_PURE_PAKS ], int count, int gamePakChecksum ) {
	const int storedChecksumCount = idMath::ClampInt( 0, MAX_PURE_PAKS - 1, count );
	assert( count == storedChecksumCount );
	assert( !checksums[ storedChecksumCount ] ); // 0-terminated
	if ( count != storedChecksumCount ) {
		common->Warning( "download request checksum count %d exceeds storage capacity %d", count, storedChecksumCount );
	}
	if ( count != storedChecksumCount || memcmp( dlChecksums + 1, checksums, sizeof( int ) * storedChecksumCount ) || gamePakChecksum != dlChecksums[ 0 ] ) {
		memset( dlChecksums, 0, sizeof( dlChecksums ) );
		dlChecksums[ 0 ] = gamePakChecksum;
		memcpy( dlChecksums + 1, checksums, sizeof( int ) * storedChecksumCount );

		std::uint32_t secureRequest = 0;
		if ( !Sys_GetSecureRandomBytes( &secureRequest, sizeof( secureRequest ) ) ) {
			memset( dlChecksums, 0, sizeof( dlChecksums ) );
			dlRequest = -1;
			dlCount = -1;
			return -1;
		}
		if ( secureRequest == static_cast<std::uint32_t>( -1 ) ) {
			secureRequest = 0;
		}
		dlRequest = static_cast<int>( secureRequest );
		dlCount = storedChecksumCount + 1;
		return dlRequest;
	}
	// this is the same dlRequest, we haven't heard from the server. keep the same id
	return dlRequest;
}
