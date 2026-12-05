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

#ifndef __ASYNCSERVER_H__
#define __ASYNCSERVER_H__
#include "VoiceTransport.h"

/*
===============================================================================

  Network Server for asynchronous networking.

===============================================================================
*/

// MAX_CHALLENGES is made large to prevent a denial of service attack that could cycle
// all of them out before legitimate users connected
const int MAX_CHALLENGES				= 1024;

// if we don't hear from authorize server, assume it is down
const int AUTHORIZE_TIMEOUT				= 5000;

// states for the server's authorization process
typedef enum {
	CDK_WAIT = 0,	// we are waiting for a confirm/deny from auth
					// this is subject to timeout if we don't hear from auth
					// or a permanent wait if auth said so
	CDK_OK,
	CDK_ONLYLAN,
	CDK_PUREWAIT,
	CDK_PUREOK,
	CDK_MAXSTATES
} authState_t;

// states from the auth server, while the client is in CDK_WAIT
typedef enum {
	AUTH_NONE = 0,	// no reply yet
	AUTH_OK,		// this client is good
	AUTH_WAIT,		// legacy auth state (unused in openQ4)
	AUTH_DENY,		// denied - don't send me anything about this client anymore
	AUTH_MAXSTATES
} authReply_t;

// message from auth to be forwarded back to the client
// some are locally hardcoded to save space, auth has the possibility to send a custom reply
typedef enum {
	AUTH_REPLY_WAITING = 0,	// waiting on an initial reply from auth
	AUTH_REPLY_UNKNOWN,		// client unknown to auth
	AUTH_REPLY_DENIED,		// access denied
	AUTH_REPLY_PRINT,		// custom message
	AUTH_REPLY_SRVWAIT,		// auth server replied and tells us he's working on it
	AUTH_REPLY_MAXSTATES
} authReplyMsg_t;

typedef struct challenge_s {
	bool				valid;			// entry contains an issued, unexpired challenge
	netadr_t			address;		// client address
	int					clientId;		// client identification
	int					challenge;		// challenge code
	int					time;			// time the challenge was created
	int					pingTime;		// time the challenge response was sent to client
	bool				connected;		// true if the client is connected
	authState_t			authState;		// local state regarding the client
	authReply_t			authReply;		// cd key check replies
	authReplyMsg_t		authReplyMsg;	// default auth messages
	idStr				authReplyPrint;	// custom msg
	char				guid[12];		// guid
	int					OS;
} challenge_t;

const int MAX_RCON2_CHALLENGES = 64;
const int MAX_RCON_RATE_LIMITS = 64;
const int MAX_OOB_RATE_LIMITS = 128;

typedef struct rcon2Challenge_s {
	bool				active;
	netadr_t			address;
	int					createdTime;
	int					lastResponseTime;
	byte				clientNonce[ 16 ];
	byte				serverNonce[ 16 ];
	byte				endpointBinding[ 16 ];
	byte				requestDigest[ 32 ];
} rcon2Challenge_t;

typedef struct rconRateLimit_s {
	bool				active;
	netadr_t			address;
	int					challengeWindowStart;
	int					lastChallengeTime;
	int					challengeCount;
	int					failureWindowStart;
	int					failureCount;
	int					blockedUntil;
} rconRateLimit_t;

typedef struct oobRateLimit_s {
	bool				active;
	netadr_t			address;
	int					windowStart;
	int					infoResponses;
	int					challengeResponses;
} oobRateLimit_t;

typedef enum {
	SCS_FREE,			// can be reused for a new connection
	SCS_ZOMBIE,			// client has been disconnected, but don't reuse connection for a couple seconds
	SCS_PUREWAIT,		// client needs to update it's pure checksums before we can go further
	SCS_CONNECTED,		// client is connected
	SCS_INGAME			// client is in the game
} serverClientState_t;

typedef struct serverClient_s {
	int					OS;
	int					clientId;
	serverClientState_t	clientState;
	int					clientPrediction;
	int					clientAheadTime;
	int					clientRate;
	int					clientPing;

	int					gameInitSequence;
	int					gameFrame;
	int					gameTime;
	// openQ4: the connect reply left the server info to the game-init message
	// (OutOfBandReply.h); the client passed the pure checks before connecting.
	bool				deferredServerInfo;
	// openQ4: the game has begun this client since it connected; it begins once.
	bool				gameBegun;
	// the least time, in milliseconds, by which a command of this client's arrived before
	// the server needed it since the last snapshot (COMMAND_SLACK_NONE for none)
	int					commandSlack;
	int					lastGameInitTime;		// when the last game-init message left
	// allowances for what a client may make the server send on or run
	// (CLIENT_USERINFO_BUDGET_BYTES, CLIENT_GAME_MESSAGE_BURST)
	int					userInfoBudget;
	int					userInfoBudgetTime;
	int					gameMessageBudget;
	int					gameMessageBudgetTime;
	int					gameMessagesDiscarded;
	// openQ4: packets carrying this client's tag that could not be read, counted
	// over CLIENT_MALFORMED_WINDOW_MSEC (CLIENT_MALFORMED_MAX drops the client)
	int					malformedCount;
	int					malformedWindowStart;
	// openQ4: the other clients whose user info this client has still to be sent,
	// one bit a slot: a join sends what its reliable queue can take a frame
	unsigned int		pendingUserInfo;

	idMsgChannel		channel;
	int					lastConnectTime;
	int					lastEmptyTime;
	int					lastPingTime;
	int					lastSnapshotTime;
	int					lastSnapshotGameFrame;	// game frame of the previous snapshot sent to this client
	int					lastPacketTime;
	int					lastInputTime;
	int					snapshotSequence;
	int					acknowledgeSnapshotSequence;
	int					numDuplicatedUsercmds;
	// openQ4: what a client actually receives, as opposed to what
	// net_serverSnapshotDelay asks for.  The channel's token bucket refuses a send
	// until the previous packet has been paid for at net_serverMaxClientRate, so a
	// snapshot larger than rate/snapshotHz silently pushes the real update rate
	// below the configured one - and every replicated effect, event and projectile
	// update rides the snapshot.  com_showAsyncStats reports these.
	int					statsSnapshotsSent;
	int					statsSnapshotBytes;
	int					statsSendsRefusedByRate;
	// openQ4: frames run on a repeated command because this client's own had not
	// come, and the first frame of the run in progress (-1 for none).
	int					statsLateUsercmds;
	int					lateUsercmdsFrom;
	oq4voice::Mailbox	voiceMailbox;

	char				guid[12];  // Even Balance - M. Quinn

} serverClient_t;


class idAsyncServer {
public:
						idAsyncServer();

	bool				InitPort( void );
	void				ClosePort( void );
	void				Spawn( void );
	void				Kill( void );
	void				ExecuteMapChange( void );

	int					GetPort( void ) const;
	netadr_t			GetBoundAdr( void ) const;
	bool				IsActive( void ) const { return active; }
	int					GetDelay( void ) const { return gameTimeResidual; }
	int					GetOutgoingRate( void ) const;
	int					GetIncomingRate( void ) const;
	bool				IsClientInGame( int clientNum ) const;
	int					GetClientPing( int clientNum ) const;
	int					GetClientPrediction( int clientNum ) const;
	int					GetClientTimeSinceLastPacket( int clientNum ) const;
	int					GetClientTimeSinceLastInput( int clientNum ) const;
	int					GetClientOutgoingRate( int clientNum ) const;
	int					GetClientIncomingRate( int clientNum ) const;
	float				GetClientOutgoingCompression( int clientNum ) const;
	float				GetClientIncomingCompression( int clientNum ) const;
	float				GetClientIncomingPacketLoss( int clientNum ) const;
	int					GetNumClients( void ) const;
	// the endpoint of a remote client as text; false and "" for a free slot or the local client
	bool				CopyClientAddress( int clientNum, char *out, int outSize ) const;
	int					GetNumIdleClients( void ) const;
	int					GetLocalClientNum( void ) const { return localClientNum; }
	int					GetGameFrame( void ) const { return gameFrame; }
	int					GetGameTime( void ) const { return gameTime; }

	void				RunFrame( bool allowBlocking = true );
	void				ProcessConnectionLessMessages( bool loadingOnly = false );
	void				RemoteConsoleOutput( const char *string );
	void				SendReliableGameMessage( int clientNum, const idBitMsg &msg, bool captureDemo = true );
	void				SendReliableGameMessageExcluding( int clientNum, const idBitMsg &msg, bool captureDemo = true );
	void				LocalClientSendReliableMessage( const idBitMsg &msg );
	bool				LocalClientSendVoiceMessage( const idBitMsg &msg );
	bool				SendVoiceMessage( int clientNum, const idBitMsg &msg );
	void				FlushVoiceMessages();

	void				MasterHeartbeat( bool force = false );
	void				DropClient( int clientNum, const char *reason );

	void				PacifierUpdate( void );

	void				UpdateUI( int clientNum );

	void				UpdateAsyncStatsAvg( void );
	void				GetAsyncStatsAvgMsg( idStr &msg );

	void				PrintLocalServerInfo( void );

// jmarshall
	int					AllocOpenClientSlotForAI(const char* botName, int maxPlayersOnServer);
	int 				ServerSetBotUserCommand(int clientNum, int frameNum, const usercmd_t& cmd);
// jmarshall end

private:
	bool				active;						// true if server is active
	int					realTime;					// absolute time

	int					serverTime;					// local server time
	idPort				serverPort;					// UDP port
	int					serverId;					// server identification
	int					serverDataChecksum;			// checksum of the data used by the server
	int					localClientNum;				// local client on listen server

	challenge_t			challenges[MAX_CHALLENGES];	// to prevent invalid IPs from connecting
	rcon2Challenge_t	rcon2Challenges[MAX_RCON2_CHALLENGES];
	rconRateLimit_t	rconRateLimits[MAX_RCON_RATE_LIMITS];
	oobRateLimit_t		oobRateLimits[MAX_OOB_RATE_LIMITS];
	serverClient_t		clients[MAX_ASYNC_CLIENTS];	// clients
	usercmd_t			userCmds[MAX_USERCMD_BACKUP][MAX_ASYNC_CLIENTS];

	int					gameInitId;					// game initialization identification
	int					gameFrame;					// local game frame
	int					gameTime;					// local game time
	int					gameTimeResidual;			// left over time from previous frame

	netadr_t			rconAddress;
	
	int					nextHeartbeatTime;
	int					nextAsyncStatsTime;

	bool				serverReloadingEngine;		// flip-flop to not loop over when net_serverReloadEngine is on

	bool				noRconOutput;				// for default rcon response when command is silent
	bool				rconCommandExecuted;		// the remote console packet in hand ran a command
	bool				rcon2VerifierInitialized;
	bool				rcon2VerifierValid;
	byte				rcon2Salt[16];
	byte				rcon2Verifier[32];
	int				oobWindowStart;
	int				oobInfoResponses;
	int				oobChallengeResponses;

	int					lastAuthTime;				// global for auth server timeout

	// track the max outgoing rate over the last few secs to watch for spikes
	// dependent on net_serverSnapshotDelay. 50ms, for a 3 seconds backlog -> 60 samples
	static const int	stats_numsamples = 60;
	int					stats_outrate[ stats_numsamples ];
	int					stats_current;
	int					stats_average_sum;
	int					stats_max;
	int					stats_max_index;

	void				PrintOOB( const netadr_t to, int opcode, const char *string );
	void				DuplicateUsercmds( int frame, int time );
	void				CountLateUsercmds( int frame );
	void				ClearClient( int clientNum );
	void				InitClient( int clientNum, int clientId, int clientRate );
// jmarshall
	void				InitLocalClient( int clientNum, bool isBot );
// jmarshall end
	void				BeginLocalClient( void );
	void				LocalClientInput( void );
	void				CheckClientTimeouts( void );
	void				SendPrintBroadcast( const char *string );
	void				SendPrintToClient( int clientNum, const char *string );
	void				SendUserInfoBroadcast( int userInfoNum, const idDict &info, bool sendToAll = false );
	void				SendUserInfoToClient( int clientNum, int userInfoNum, const idDict &info );
	void				SendPendingUserInfo( int clientNum, int reserveBytes );
	void				NoteMalformedPacket( int clientNum );
	void				SendSyncedCvarsBroadcast( const idDict &cvars );
	void				SendSyncedCvarsToClient( int clientNum, const idDict &cvars );
	void				SendApplySnapshotToClient( int clientNum, int sequence );
	bool				SendEmptyToClient( int clientNum, bool force = false );
	bool				SendPingToClient( int clientNum );
	void				SendGameInitToClient( int clientNum );
	bool				SendSnapshotToClient( int clientNum );
	void				ProcessUnreliableClientMessage( int clientNum, const idBitMsg &msg );
	void				ProcessReliableClientMessages( int clientNum );
	void				ProcessChallengeMessage( const netadr_t from, const idBitMsg &msg );
	void				ProcessConnectMessage( const netadr_t from, const idBitMsg &msg );
	void				ProcessRemoteConsoleMessage( const netadr_t from, const idBitMsg &msg );
	void				ProcessRemoteConsole2ChallengeMessage( const netadr_t from, const idBitMsg &msg );
	void				ProcessRemoteConsole2Message( const netadr_t from, const idBitMsg &msg );
	void				ProcessGetInfoMessage( const netadr_t from, const idBitMsg &msg );
	bool				ConnectionlessMessage( const netadr_t from, const idBitMsg &msg, bool loadingOnly = false );
	bool				ProcessMessage( const netadr_t from, idBitMsg &msg );
	void				ProcessAuthMessage( const idBitMsg &msg );
	bool				SendPureServerMessage( const netadr_t to, int OS );										// returns false if no pure paks on the list
	void				ProcessPureMessage( const netadr_t from, const idBitMsg &msg );
	int					ValidateChallenge( const netadr_t from, int challenge, int clientId );	// returns -1 if validate failed
	bool				AllowConnectionlessResponse( const netadr_t from, bool infoResponse );
	bool				RefreshRcon2Verifier( void );
	bool				RconLimitIsPenalised( const rconRateLimit_t &limit ) const;
	int					RconRateSlot( const netadr_t from, bool allocate );
	bool				AllowRconChallenge( const netadr_t from );
	bool				AllowRconProofAttempt( const netadr_t from );
	void				RecordRconFailure( const netadr_t from );
	void				ClearRconSecurityState( bool clearRateLimits );
	void				ExecuteRemoteConsoleCommand( const netadr_t from, const char *command, bool authenticated );
	void				SendRemoteConsole2Complete( const netadr_t to, const byte clientNonce[16], const byte serverNonce[16] );
	bool				SendReliablePureToClient( int clientNum );
	void				ProcessReliablePure( int clientNum, const idBitMsg &msg );
	bool				VerifyChecksumMessage( int clientNum, const netadr_t *from, const idBitMsg &msg, idStr &reply, int OS ); // if from is NULL, clientNum is used for error messages
	void				SendReliableMessage( int clientNum, const idBitMsg &msg );				// checks for overflow and disconnects the faulty client
	int					UpdateTime( int clamp );
	void				SendEnterGameToClient( int clientNum );
	void				ProcessDownloadRequestMessage( const netadr_t from, const idBitMsg &msg );
};

#endif /* !__ASYNCSERVER_H__ */
