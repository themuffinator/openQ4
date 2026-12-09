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




#include "ConsoleCompletion.h"
#include "CmdCompletionInfo.h"

/*
===============================================================================

	idCmdSystemLocal

===============================================================================
*/

typedef struct commandDef_s {
	struct commandDef_s *	next;
	struct commandDef_s *	hashNext;
	char *					name;
	cmdFunction_t			function;
	argCompletion_t			argCompletion;
	int						flags;
	char *					description;
} commandDef_t;


// openQ4: the line, as typed, of a running command that asked for it (CMD_FL_RAWTEXT). Private,
// because a line sent through rcon can assign a password.
static idCVar cmd_rawText( "cmd_rawText", "", CVAR_SYSTEM | CVAR_NOCHEAT | CVAR_ROM | CVAR_PRIVATE, "the line, as it was typed, of the command now running, for a command that reads it itself; empty otherwise" );

class idCmdSystemLocal : public idCmdSystem {
public:
	virtual void			Init( void );
	virtual void			Shutdown( void );

	virtual void			AddCommand( const char *cmdName, cmdFunction_t function, int flags, const char *description, argCompletion_t argCompletion = NULL );
	virtual void			RemoveCommand( const char *cmdName );
	virtual void			RemoveFlaggedCommands( int flags );

	virtual void			CommandCompletion( void(*callback)( const char *s ) );
	virtual void			ArgCompletion( const char *cmdString, void(*callback)( const char *s ) );

	virtual void			BufferCommandText( cmdExecution_t exec, const char *text );
	virtual void			ExecuteCommandBuffer( void );

	virtual void			ArgCompletion_FolderExtension( const idCmdArgs &args, void(*callback)( const char *s ), const char *folder, int stripFolder, ... );
	virtual void			ArgCompletion_DeclName( const idCmdArgs &args, void(*callback)( const char *s ), int type );

	virtual void			BufferCommandArgs( cmdExecution_t exec, const idCmdArgs &args );

	virtual void			SetupReloadEngine( const idCmdArgs &args );
	virtual void            SetupReloadEngineMenu( const idCmdArgs &args );
	virtual void			SetupReloadGameModule( const idCmdArgs &args );
	virtual bool			PostReloadEngine( void );

	void					SetWait( int numFrames ) { wait = numFrames; }
	void					SetWaitMsec( int numMsec ) { waitMsecEnd = Sys_Milliseconds() + Max( 0, numMsec ); }
	commandDef_t *			GetCommands( void ) const { return commands; }
	bool					GetCommandInfo( const char *cmdName, const char **description, int *flags ) const;
	void					InvalidateCompletionCache( void ) {
		++completionCacheEpoch;
		completionString.Clear();
		completionParms.Clear();
	}

private:
	static const int		MAX_CMD_BUFFER = 0x10000;
	static const int		CMD_HASH_SIZE = 256;

	commandDef_t *			commands;
	commandDef_t *			commandHash[CMD_HASH_SIZE];

	int						wait;
	int						waitMsecEnd;
	int						textLength;
	byte					textBuf[MAX_CMD_BUFFER];

	idStr					completionString;
	idStrList				completionParms;
	unsigned int			completionCacheEpoch;

	// piggybacks on the text buffer, avoids tokenize again and screwing it up
	idList<idCmdArgs>		tokenizedCmds;

	// a command stored to be executed after a reloadEngine and all associated commands have been processed
	idCmdArgs				postReload;

private:
	static int				CommandHashKey( const char *cmdName );
	commandDef_t *			FindCommand( const char *cmdName ) const;
	void					UnlinkCommandFromHash( commandDef_t *cmd );
	void					ExecuteTokenizedString( const idCmdArgs &args );
	bool					WantsRawText( const idCmdArgs &args ) const;
	void					ExecuteWithRawText( const idCmdArgs &args, const char *rawText );
	void					ExecuteCommandText( const char *text );
	void					InsertCommandText( const char *text );
	bool					AppendCommandText( const char *text );

	static void				ListByFlags( const idCmdArgs &args, cmdFlags_t flags );
	static void				List_f( const idCmdArgs &args );
	static void				SystemList_f( const idCmdArgs &args );
	static void				RendererList_f( const idCmdArgs &args );
	static void				SoundList_f( const idCmdArgs &args );
	static void				GameList_f( const idCmdArgs &args );
	static void				ToolList_f( const idCmdArgs &args );
	static void				Exec_f( const idCmdArgs &args );
	static void				Vstr_f( const idCmdArgs &args );
	static void				Echo_f( const idCmdArgs &args );
	static void				Parse_f( const idCmdArgs &args );
	static void				Wait_f( const idCmdArgs &args );
	static void				WaitMsec_f( const idCmdArgs &args );
	static void				PrintMemInfo_f( const idCmdArgs &args );
};

idCmdSystemLocal			cmdSystemLocal;
idCmdSystem *				cmdSystem = &cmdSystemLocal;


/*
============
idCmdSystemLocal::ListByFlags
============
*/
// NOTE: the const wonkyness is required to make msvc happy
template<>
ID_INLINE int idListSortCompare( const commandDef_t * const *a, const commandDef_t * const *b ) {
	return idStr::Icmp( (*a)->name, (*b)->name );
}

void idCmdSystemLocal::ListByFlags( const idCmdArgs &args, cmdFlags_t flags ) {
	int i;
	idStr match;
	const commandDef_t *cmd;
	idList<const commandDef_t *> cmdList;

	if ( args.Argc() > 1 ) {
		match = args.Args( 1, -1 );
		match.Replace( " ", "" );
	} else {
		match = "";
	}

	for ( cmd = cmdSystemLocal.GetCommands(); cmd; cmd = cmd->next ) {
		if ( !( cmd->flags & flags ) ) {
			continue;
		}
		if ( match.Length() && idStr( cmd->name ).Filter( match, false ) == 0 ) {
			continue;
		}

		cmdList.Append( cmd );
	}

	cmdList.Sort();

	for ( i = 0; i < cmdList.Num(); i++ ) {
		cmd = cmdList[i];

		common->Printf( "  %-21s %s\n", cmd->name, cmd->description );
	}

	common->Printf( "%i commands\n", cmdList.Num() );
}

/*
============
idCmdSystemLocal::List_f
============
*/
void idCmdSystemLocal::List_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_ALL );
}

/*
============
idCmdSystemLocal::SystemList_f
============
*/
void idCmdSystemLocal::SystemList_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_SYSTEM );
}

/*
============
idCmdSystemLocal::RendererList_f
============
*/
void idCmdSystemLocal::RendererList_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_RENDERER );
}

/*
============
idCmdSystemLocal::SoundList_f
============
*/
void idCmdSystemLocal::SoundList_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_SOUND );
}

/*
============
idCmdSystemLocal::GameList_f
============
*/
void idCmdSystemLocal::GameList_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_GAME );
}

/*
============
idCmdSystemLocal::ToolList_f
============
*/
void idCmdSystemLocal::ToolList_f( const idCmdArgs &args ) {
	idCmdSystemLocal::ListByFlags( args, CMD_FL_TOOL );
}

/*
===============
idCmdSystemLocal::Exec_f
===============
*/
void idCmdSystemLocal::Exec_f( const idCmdArgs &args ) {
	char *	f;
	int		len;
	idStr	filename;

	if ( args.Argc () != 2 ) {
		common->Printf( "exec <filename> : execute a script file\n" );
		return;
	}

	filename = args.Argv(1);
	filename.DefaultFileExtension( ".cfg" );
	len = fileSystem->ReadFile( filename, reinterpret_cast<void **>(&f), NULL );
	if ( !f ) {
		common->Printf( "couldn't exec %s\n", args.Argv(1) );
		return;
	}
	common->Printf( "execing %s\n", args.Argv(1) );
	
	cmdSystemLocal.BufferCommandText( CMD_EXEC_INSERT, f );

	fileSystem->FreeFile( f );
}

/*
===============
idCmdSystemLocal::Vstr_f

Inserts the current value of a cvar as command text
===============
*/
void idCmdSystemLocal::Vstr_f( const idCmdArgs &args ) {
	const char *v;

	if ( args.Argc () != 2 ) {
		common->Printf( "vstr <variablename> : execute a variable command\n" );
		return;
	}

	idCVar *cvar = cvarSystem->Find( args.Argv( 1 ) );
	if ( cvar != NULL && ( cvar->GetFlags() & CVAR_PRIVATE ) ) {
		common->Printf( "vstr is unavailable for private CVar %s\n", cvar->GetName() );
		return;
	}
	v = cvarSystem->GetCVarString( args.Argv( 1 ) );

	cmdSystemLocal.BufferCommandText( CMD_EXEC_APPEND, va( "%s\n", v ) );
}

static void (*s_vstrArgCompletionCallback)( const char *s ) = NULL;
static const char *s_vstrArgCompletionCommand = NULL;

static void ArgCompletion_VstrCvarNameForward( const char *name ) {
	if ( s_vstrArgCompletionCallback == NULL || s_vstrArgCompletionCommand == NULL ) {
		return;
	}

	s_vstrArgCompletionCallback( va( "%s %s", s_vstrArgCompletionCommand, name ) );
}

static void ArgCompletion_VstrCvarName( const idCmdArgs &args, void(*callback)( const char *s ) ) {
	if ( callback == NULL || args.Argc() < 1 || args.Argc() > 2 ) {
		return;
	}

	void (*const prevCallback)( const char *s ) = s_vstrArgCompletionCallback;
	const char *const prevCommand = s_vstrArgCompletionCommand;
	s_vstrArgCompletionCallback = callback;
	s_vstrArgCompletionCommand = args.Argv( 0 );
	cvarSystem->CommandCompletion( ArgCompletion_VstrCvarNameForward );
	s_vstrArgCompletionCallback = prevCallback;
	s_vstrArgCompletionCommand = prevCommand;
}

/*
===============
idCmdSystemLocal::Echo_f

Just prints the rest of the line to the console
===============
*/
void idCmdSystemLocal::Echo_f( const idCmdArgs &args ) {
	int		i;
	
	for ( i = 1; i < args.Argc(); i++ ) {
		common->Printf( "%s ", args.Argv( i ) );
	}
	common->Printf( "\n" );
}

/*
============
idCmdSystemLocal::Wait_f

Causes execution of the remainder of the command buffer to be delayed until next frame.
============
*/
void idCmdSystemLocal::Wait_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		cmdSystemLocal.SetWait( atoi( args.Argv( 1 ) ) );
	} else {
		cmdSystemLocal.SetWait( 1 );
	}
}

/*
============
idCmdSystemLocal::WaitMsec_f

Causes execution of the remainder of the command buffer to be delayed until a
real-time interval has elapsed. This keeps benchmark scripts independent of the
current presentation rate.
============
*/
void idCmdSystemLocal::WaitMsec_f( const idCmdArgs &args ) {
	if ( args.Argc() == 2 ) {
		cmdSystemLocal.SetWaitMsec( atoi( args.Argv( 1 ) ) );
	} else {
		cmdSystemLocal.SetWaitMsec( 1 );
	}
}

/*
============
idCmdSystemLocal::Parse_f

This just prints out how the rest of the line was parsed, as a debugging tool.
============
*/
void idCmdSystemLocal::Parse_f( const idCmdArgs &args ) {
	int		i;

	for ( i = 0; i < args.Argc(); i++ ) {
		common->Printf( "%i: %s\n", i, args.Argv(i) );
	}
}

static void Flashlight_f( const idCmdArgs &args ) {
	if ( args.Argc() != 1 ) {
		common->Printf( "usage: flashlight\n" );
		return;
	}

	if ( usercmdGen == NULL ) {
		return;
	}

	usercmdGen->TriggerImpulse( IMPULSE_50 );
}

/*
============
idCmdSystemLocal::Init
============
*/
void idCmdSystemLocal::Init( void ) {

	AddCommand( "listCmds", List_f, CMD_FL_SYSTEM, "lists commands" );
	AddCommand( "listSystemCmds", SystemList_f, CMD_FL_SYSTEM, "lists system commands" );
	AddCommand( "listRendererCmds", RendererList_f, CMD_FL_SYSTEM, "lists renderer commands" );
	AddCommand( "listSoundCmds", SoundList_f, CMD_FL_SYSTEM, "lists sound commands" );
	AddCommand( "listGameCmds", GameList_f, CMD_FL_SYSTEM, "lists game commands" );
	AddCommand( "listToolCmds", ToolList_f, CMD_FL_SYSTEM, "lists tool commands" );
	AddCommand( "exec", Exec_f, CMD_FL_SYSTEM, "executes a config file", ArgCompletion_ConfigName );
	AddCommand( "vstr", Vstr_f, CMD_FL_SYSTEM, "inserts the current value of a cvar as command text", ArgCompletion_VstrCvarName );
	AddCommand( "echo", Echo_f, CMD_FL_SYSTEM, "prints text" );
	AddCommand( "parse", Parse_f, CMD_FL_SYSTEM, "prints tokenized string" );
	AddCommand( "wait", Wait_f, CMD_FL_SYSTEM, "delays remaining buffered commands one or more frames" );
	AddCommand( "waitMsec", WaitMsec_f, CMD_FL_SYSTEM, "delays remaining buffered commands by real milliseconds" );
	AddCommand( "flashlight", Flashlight_f, CMD_FL_SYSTEM, "toggles the flashlight" );

	completionString = "*";
	completionCacheEpoch = 0;

	wait = 0;
	waitMsecEnd = 0;
	textLength = 0;
}

/*
============
idCmdSystemLocal::Shutdown
============
*/
void idCmdSystemLocal::Shutdown( void ) {
	commandDef_t *cmd;

	for ( cmd = commands; cmd; cmd = commands ) {
		commands = commands->next;
		Mem_Free( cmd->name );
		Mem_Free( cmd->description );
		delete cmd;
	}
	memset( commandHash, 0, sizeof( commandHash ) );

	completionString.Clear();
	completionParms.Clear();
	tokenizedCmds.Clear();
	postReload.Clear();
}

/*
============
idCmdSystemLocal::CommandHashKey
============
*/
int idCmdSystemLocal::CommandHashKey( const char *cmdName ) {
	int hash = 0;
	for ( int i = 0; cmdName[i] != '\0'; i++ ) {
		const unsigned char ch = static_cast<unsigned char>( cmdName[i] );
		const unsigned char lower = ( ch >= 'A' && ch <= 'Z' ) ? static_cast<unsigned char>( ch + ( 'a' - 'A' ) ) : ch;
		hash += lower * ( i + 119 );
	}
	return ( hash ^ ( hash >> 10 ) ^ ( hash >> 20 ) ) & ( CMD_HASH_SIZE - 1 );
}

/*
============
idCmdSystemLocal::FindCommand
============
*/
commandDef_t *idCmdSystemLocal::FindCommand( const char *cmdName ) const {
	if ( cmdName == NULL || cmdName[0] == '\0' ) {
		return NULL;
	}
	const int bucket = CommandHashKey( cmdName );
	for ( commandDef_t *cmd = commandHash[bucket]; cmd; cmd = cmd->hashNext ) {
		if ( idStr::Icmp( cmdName, cmd->name ) == 0 ) {
			return cmd;
		}
	}
	return NULL;
}

/*
============
idCmdSystemLocal::UnlinkCommandFromHash
============
*/
void idCmdSystemLocal::UnlinkCommandFromHash( commandDef_t *cmd ) {
	const int bucket = CommandHashKey( cmd->name );
	for ( commandDef_t **prev = &commandHash[bucket]; *prev; prev = &(*prev)->hashNext ) {
		if ( *prev == cmd ) {
			*prev = cmd->hashNext;
			cmd->hashNext = NULL;
			return;
		}
	}
}

/*
============
idCmdSystemLocal::AddCommand
============
*/
void idCmdSystemLocal::AddCommand( const char *cmdName, cmdFunction_t function, int flags, const char *description, argCompletion_t argCompletion ) {
	commandDef_t *cmd;

	if ( cmdName == NULL || cmdName[0] == '\0' ) {
		return;
	}
	
	// fail if the command already exists
	const int bucket = CommandHashKey( cmdName );
	for ( cmd = commandHash[bucket]; cmd; cmd = cmd->hashNext ) {
		if ( idStr::Cmp( cmdName, cmd->name ) == 0 ) {
			if ( function != cmd->function ) {
				common->Printf( "idCmdSystemLocal::AddCommand: %s already defined\n", cmdName );
			}
			return;
		}
	}

	cmd = new commandDef_t;
	cmd->name = Mem_CopyString( cmdName );
	cmd->function = function;
	cmd->argCompletion = argCompletion;
	cmd->flags = flags;
	cmd->description = Mem_CopyString( description ? description : "" );
	cmd->next = commands;
	commands = cmd;
	cmd->hashNext = commandHash[bucket];
	commandHash[bucket] = cmd;
}

/*
============
idCmdSystemLocal::RemoveCommand
============
*/
void idCmdSystemLocal::RemoveCommand( const char *cmdName ) {
	commandDef_t *cmd, **last;

	if ( cmdName == NULL || cmdName[0] == '\0' ) {
		return;
	}

	for ( last = &commands, cmd = *last; cmd; cmd = *last ) {
		if ( idStr::Cmp( cmdName, cmd->name ) == 0 ) {
			*last = cmd->next;
			UnlinkCommandFromHash( cmd );
			Mem_Free( cmd->name );
			Mem_Free( cmd->description );
			delete cmd;
			return;
		}
		last = &cmd->next;
	}
}

/*
============
idCmdSystemLocal::RemoveFlaggedCommands
============
*/
void idCmdSystemLocal::RemoveFlaggedCommands( int flags ) {
	commandDef_t *cmd, **last;

	for ( last = &commands, cmd = *last; cmd; cmd = *last ) {
		if ( cmd->flags & flags ) {
			*last = cmd->next;
			UnlinkCommandFromHash( cmd );
			Mem_Free( cmd->name );
			Mem_Free( cmd->description );
			delete cmd;
			continue;
		}
		last = &cmd->next;
	}
}

/*
============
idCmdSystemLocal::CommandCompletion
============
*/
void idCmdSystemLocal::CommandCompletion( void(*callback)( const char *s ) ) {
	commandDef_t *cmd;
	
	for ( cmd = commands; cmd; cmd = cmd->next ) {
		callback( cmd->name );
	}
}

static void Cmd_TokenizeCompletionArgs( const char *cmdString, idCmdArgs &args ) {
	args.Clear();
	if ( cmdString == NULL || cmdString[0] == '\0' ) {
		return;
	}

	const char *p = cmdString;
	bool sawTrailingSpace = false;
	bool inOpenQuote = false;
	char tokenBuf[MAX_STRING_CHARS];

	while ( *p != '\0' ) {
		while ( *p != '\0' && oq4completion::IsAsciiSpace( *p ) ) {
			sawTrailingSpace = true;
			++p;
		}
		if ( *p == '\0' ) {
			break;
		}

		sawTrailingSpace = false;
		size_t len = 0;
		if ( *p == '"' ) {
			++p;
			inOpenQuote = true;
			while ( *p != '\0' && *p != '"' ) {
				if ( len + 1 < sizeof( tokenBuf ) ) {
					tokenBuf[len++] = *p;
				}
				++p;
			}
			if ( *p == '"' ) {
				inOpenQuote = false;
				++p;
			}
		} else {
			while ( *p != '\0' && !oq4completion::IsAsciiSpace( *p ) ) {
				if ( *p == '"' ) {
					++p;
					inOpenQuote = true;
					while ( *p != '\0' && *p != '"' ) {
						if ( len + 1 < sizeof( tokenBuf ) ) {
							tokenBuf[len++] = *p;
						}
						++p;
					}
					if ( *p == '"' ) {
						inOpenQuote = false;
						++p;
					}
				} else {
					if ( len + 1 < sizeof( tokenBuf ) ) {
						tokenBuf[len++] = *p;
					}
					++p;
				}
			}
		}
		tokenBuf[len] = '\0';
		args.AppendArg( tokenBuf );
	}

	// Preserve a trailing space as an empty argument slot so multi-argument
	// completers ("set <cvar> ", "bind <key> ", "mapEdit open ") can
	// distinguish "still typing arg N" from "ready for arg N+1".
	if ( args.Argc() > 0 && !inOpenQuote && sawTrailingSpace ) {
		args.AppendArg( "" );
	}
}

bool idCmdSystemLocal::GetCommandInfo( const char *cmdName, const char **description, int *flags ) const {
	const commandDef_t *cmd = FindCommand( cmdName );
	if ( cmd == NULL ) {
		return false;
	}
	if ( description != NULL ) {
		*description = cmd->description ? cmd->description : "";
	}
	if ( flags != NULL ) {
		*flags = cmd->flags;
	}
	return true;
}

bool Cmd_GetCommandInfo( const char *name, const char **description, int *flags ) {
	return cmdSystemLocal.GetCommandInfo( name, description, flags );
}

void Cmd_InvalidateCompletionCache( void ) {
	cmdSystemLocal.InvalidateCompletionCache();
}

/*
============
idCmdSystemLocal::ArgCompletion
============
*/
void idCmdSystemLocal::ArgCompletion( const char *cmdString, void(*callback)( const char *s ) ) {
	commandDef_t *cmd;
	idCmdArgs args;
	const char *cmdName;

	Cmd_TokenizeCompletionArgs( cmdString, args );
	cmdName = args.Argv( 0 );
	if ( ( cmdName[0] == '/' || cmdName[0] == '\\' ) && cmdName[1] != '\0' ) {
		++cmdName;
	}

	cmd = FindCommand( cmdName );
	if ( cmd != NULL && cmd->argCompletion != NULL ) {
		cmd->argCompletion( args, callback );
	}
}

/*
============
idCmdSystemLocal::ExecuteTokenizedString
============
*/
void idCmdSystemLocal::ExecuteTokenizedString( const idCmdArgs &args ) {	
	commandDef_t *cmd;
	const char *cmdName;
	
	// execute the command line
	if ( !args.Argc() || !args.Argv( 0 )[0] ) {
		return;		// no command, including a quoted empty token
	}

	cmdName = args.Argv( 0 );
	if ( ( cmdName[0] == '/' || cmdName[0] == '\\' ) && cmdName[1] != '\0' ) {
		++cmdName;
	}

	// check registered command functions
	cmd = FindCommand( cmdName );
	if ( cmd != NULL ) {
		if ( ( cmd->flags & (CMD_FL_CHEAT|CMD_FL_TOOL) ) && session && session->IsMultiplayer() && !idAsyncNetwork::AreCheatsEnabled() ) {
			common->Printf( "Command '%s' not valid in multiplayer mode.\n", cmd->name );
			return;
		}
		// perform the action
		if ( cmd->function != NULL ) {
			cmd->function( args );
			return;
		}
	}
	
	// check cvars
	if ( cvarSystem->Command( args ) ) {
		return;
	}

	if ( usercmdGen != NULL ) {
		const int impulse = usercmdGen->ResolveImpulseCommand( cmdName );
		if ( impulse >= 0 ) {
			if ( args.Argc() != 1 ) {
				common->Printf( "Command '%s' does not take arguments.\n", cmdName );
				return;
			}

			usercmdGen->TriggerImpulse( impulse );
			return;
		}
	}

	common->Printf( "Unknown command '%s'\n", cmdName );
}

/*
============
idCmdSystemLocal::ExecuteCommandText

Tokenizes, then executes.
============
*/
void idCmdSystemLocal::ExecuteCommandText( const char *text ) {	
	const idCmdArgs args( text, false );
	ExecuteWithRawText( args, WantsRawText( args ) ? text : NULL );
}

/*
============
idCmdSystemLocal::WantsRawText

True when the command the arguments name asked for its line as typed (CMD_FL_RAWTEXT).
============
*/
bool idCmdSystemLocal::WantsRawText( const idCmdArgs &args ) const {
	if ( !args.Argc() || !args.Argv( 0 )[0] ) {
		return false;
	}
	const char *cmdName = args.Argv( 0 );
	if ( ( cmdName[0] == '/' || cmdName[0] == '\\' ) && cmdName[1] != '\0' ) {
		++cmdName;
	}
	const commandDef_t *cmd = FindCommand( cmdName );
	return cmd != NULL && ( cmd->flags & CMD_FL_RAWTEXT ) != 0;
}

/*
============
idCmdSystemLocal::ExecuteWithRawText

Runs a tokenized command with its line as typed published in cmd_rawText, or just runs it
when rawText is NULL. The cvar is private, so the line (which can assign a password through
rcon) is never shown, and it goes back to what it held however the command ends.
============
*/
void idCmdSystemLocal::ExecuteWithRawText( const idCmdArgs &args, const char *rawText ) {
	if ( rawText == NULL ) {
		ExecuteTokenizedString( args );
		return;
	}
	struct rawTextScope_t {
		idStr previous;
		rawTextScope_t( const char *text ) : previous( cmd_rawText.GetString() ) { cmd_rawText.SetString( text ); }
		~rawTextScope_t() { cmd_rawText.SetString( previous.c_str() ); previous.SecureClear(); }
	} rawTextScope( rawText );
	ExecuteTokenizedString( args );
}

/*
============
idCmdSystemLocal::InsertCommandText

Adds command text immediately after the current command
Adds a \n to the text
============
*/
void idCmdSystemLocal::InsertCommandText( const char *text ) {
	int		len;

	if ( text == NULL ) {
		return;
	}

	len = idLib::SizeToInt( strlen( text ) + 1, "idCmdSystemLocal::InsertCommandText" );
	if ( len + textLength >= (int)sizeof( textBuf ) ) {
		common->Printf( "idCmdSystemLocal::InsertText: buffer overflow\n" );
		return;
	}

	// move the existing command text
	if ( textLength > 0 ) {
		memmove( textBuf + len, textBuf, textLength );
	}

	// copy the new text in
	memcpy( textBuf, text, len - 1 );

	// add a \n
	textBuf[ len - 1 ] = '\n';

	textLength += len;
}

/*
============
idCmdSystemLocal::AppendCommandText

Adds command text at the end of the buffer, does NOT add a final \n
============
*/
bool idCmdSystemLocal::AppendCommandText( const char *text ) {
	int l;

	if ( text == NULL ) {
		return true;
	}
	
	l = idLib::SizeToInt( strlen( text ), "idCmdSystemLocal::AppendCommandText" );

	if ( textLength + l >= (int)sizeof( textBuf ) ) {
		common->Printf( "idCmdSystemLocal::AppendText: buffer overflow\n" );
		return false;
	}
	memcpy( textBuf + textLength, text, l );
	textLength += l;
	return true;
}

/*
============
idCmdSystemLocal::BufferCommandText
============
*/
void idCmdSystemLocal::BufferCommandText( cmdExecution_t exec, const char *text ) {
	switch( exec ) {
		case CMD_EXEC_NOW: {
			ExecuteCommandText( text );
			break;
		}
		case CMD_EXEC_INSERT: {
			InsertCommandText( text );
			break;
		}
		case CMD_EXEC_APPEND: {
			AppendCommandText( text );
			break;
		}
		default: {
			common->FatalError( "idCmdSystemLocal::BufferCommandText: bad exec type" );
		}
	}
}

/*
============
idCmdSystemLocal::BufferCommandArgs
============
*/
void idCmdSystemLocal::BufferCommandArgs( cmdExecution_t exec, const idCmdArgs &args ) {
	switch ( exec ) {
		case CMD_EXEC_NOW: {
			ExecuteTokenizedString( args );
			break;
		}
		case CMD_EXEC_APPEND: {
			if ( AppendCommandText( "_execTokenized\n" ) ) {
				tokenizedCmds.Append( args );
			}
			break;
		}
		default: {
			common->FatalError( "idCmdSystemLocal::BufferCommandArgs: bad exec type" );
		}
	}
}

/*
============
idCmdSystemLocal::ExecuteCommandBuffer
============
*/
// openQ4: a config that execs itself, or a cvar whose vstr runs the same
// vstr without a wait, refilled the buffer as fast as it emptied and hung the
// game for good. No real config comes near this many commands between waits.
static const int CMD_MAX_COMMANDS_PER_EXECUTE = 1 << 16;

void idCmdSystemLocal::ExecuteCommandBuffer( void ) {
	int			i;
	char *		text;
	int			quotes;
	idCmdArgs	args;
	int			executed = 0;

	while( textLength ) {

		if ( waitMsecEnd > 0 ) {
			if ( Sys_Milliseconds() < waitMsecEnd ) {
				// skip out while text still remains in buffer, leaving it for a later frame
				break;
			}
			waitMsecEnd = 0;
		}

		if ( wait )	{
			// skip out while text still remains in buffer, leaving it for next frame
			wait--;
			break;
		}

		if ( ++executed > CMD_MAX_COMMANDS_PER_EXECUTE ) {
			common->Warning( "more than %d commands ran without a wait (an exec or vstr loop?); the rest of the command buffer was dropped",
				CMD_MAX_COMMANDS_PER_EXECUTE );
			memset( textBuf, 0, textLength );
			textLength = 0;
			for ( int pending = 0; pending < tokenizedCmds.Num(); pending++ ) {
				tokenizedCmds[ pending ].ClearSensitive();
			}
			tokenizedCmds.Clear();
			break;
		}

		// find a \n or ; line break
		text = (char *)textBuf;

		quotes = 0;
		for ( i = 0; i < textLength; i++ ) {
			if ( text[i] == '"' ) {
				quotes++;
			}
			if ( !( quotes & 1 ) &&  text[i] == ';' ) {
				break;	// don't break if inside a quoted string
			}
			if ( text[i] == '\n' || text[i] == '\r' ) {
				break;
			}
		}
			
		text[i] = 0;

		bool privateCommand = false;
		if ( !idStr::Cmp( text, "_execTokenized" ) ) {
			if ( tokenizedCmds.Num() == 0 ) {
				common->Warning( "ignored unmatched internal tokenized-command marker" );
				// args is reused across loop iterations.  An unmatched marker must
				// not execute the preceding command a second time.
				args.ClearSensitive();
			} else {
				args = tokenizedCmds[ 0 ];
				for ( int argIndex = 0; argIndex < args.Argc() && !privateCommand; ++argIndex ) {
					privateCommand = cvarSystem != NULL && cvarSystem->IsInitialized() &&
						cvarSystem->CommandContainsPrivateCVar( args.Argv( argIndex ) );
				}
				if ( privateCommand ) {
					tokenizedCmds[ 0 ].ClearSensitive();
				}
				tokenizedCmds.RemoveIndex( 0 );
			}
		} else {
			privateCommand = cvarSystem != NULL && cvarSystem->IsInitialized() &&
				cvarSystem->CommandContainsPrivateCVar( text );
			args.TokenizeString( text, false );
		}
		// a command that reads its own line gets it before the buffer below gives it up
		idStr rawText;
		const bool wantsRawText = WantsRawText( args );
		if ( wantsRawText ) {
			rawText = text;
		}

		// delete the text from the command buffer and move remaining commands down
		// this is necessary because commands (exec) can insert data at the
		// beginning of the text buffer

		const int previousTextLength = textLength;
		if ( i == textLength ) {
			textLength = 0;
		} else {
			i++;
			textLength -= i;
			memmove( text, text+i, textLength );
		}
		// Do not leave consumed command arguments (which can include private
		// CVar assignments) in the unused tail of this long-lived buffer.
		memset( textBuf + textLength, 0, previousTextLength - textLength );

		// execute the command line that we have already tokenized
		ExecuteWithRawText( args, wantsRawText ? rawText.c_str() : NULL );
		rawText.SecureClear();
		if ( privateCommand ) {
			args.ClearSensitive();
			idCmdArgs::ClearArgsScratch();
		}
	}
}

/*
============
idCmdSystemLocal::ArgCompletion_FolderExtension
============
*/
void idCmdSystemLocal::ArgCompletion_FolderExtension( const idCmdArgs &args, void(*callback)( const char *s ), const char *folder, int stripFolder, ... ) {
	int i;
	idStr parm, path, extKey, cacheKey;
	const char *extension;
	va_list argPtr;

	parm = args.Argv( 1 );
	parm.BackSlashesToSlashes();
	parm.ExtractFilePath( path );
	if ( stripFolder || path.Length() == 0 ) {
		path = folder + path;
	}
	path.StripTrailing( '/' );

	va_start( argPtr, stripFolder );
	for ( extension = va_arg( argPtr, const char * ); extension; extension = va_arg( argPtr, const char * ) ) {
		extKey += extension;
		extKey += '|';
	}
	va_end( argPtr );

	cacheKey = va( "%u|%s|%s|%d|%s|%s", completionCacheEpoch, args.Argv( 0 ), folder ? folder : "", stripFolder ? 1 : 0, path.c_str(), extKey.c_str() );

	if ( cacheKey.Icmp( completionString ) != 0 ) {
		idFileList *names;

		completionString = cacheKey;
		completionParms.Clear();

		// list folders
		const int folderLen = ( folder != NULL ) ? idStr::Length( folder ) : 0;
		names = fileSystem->ListFiles( path, "/", true, true );
		for ( i = 0; i < names->GetNumFiles(); i++ ) {
			idStr name = names->GetFile( i );
			if ( stripFolder ) {
				if ( folderLen > 0 && name.Icmpn( folder, folderLen ) == 0 ) {
					name = name.Right( name.Length() - folderLen );
				}
			} else {
				name.StripLeading( "/" );
			}
			name = args.Argv( 0 ) + ( " " + name ) + "/";
			completionParms.Append( name );
		}
		fileSystem->FreeFileList( names );

		// list files
		va_start( argPtr, stripFolder );
		for ( extension = va_arg( argPtr, const char * ); extension; extension = va_arg( argPtr, const char * ) ) {
			names = fileSystem->ListFiles( path, extension, true, true );
			for ( i = 0; i < names->GetNumFiles(); i++ ) {
				idStr name = names->GetFile( i );
				if ( stripFolder ) {
					if ( folderLen > 0 && name.Icmpn( folder, folderLen ) == 0 ) {
						name = name.Right( name.Length() - folderLen );
					}
				} else {
					name.StripLeading( "/" );
				}
				name = args.Argv( 0 ) + ( " " + name );
				completionParms.Append( name );
			}
			fileSystem->FreeFileList( names );
		}
		va_end( argPtr );
	}
	for ( i = 0; i < completionParms.Num(); i++ ) {
		callback( completionParms[i] );
	}
}

/*
============
idCmdSystemLocal::ArgCompletion_DeclName
============
*/
void idCmdSystemLocal::ArgCompletion_DeclName( const idCmdArgs &args, void(*callback)( const char *s ), int type ) {
	int i, num;

	if ( declManager == NULL ) {
		return;
	}
	num = declManager->GetNumDecls( (declType_t)type );
	for ( i = 0; i < num; i++ ) {
		const idDecl *decl = declManager->DeclByIndex( (declType_t)type, i, false );
		if ( decl != NULL ) {
			callback( idStr( args.Argv( 0 ) ) + " " + decl->GetName() );
		}
	}
}

/*
============
idCmdSystemLocal::SetupReloadEngine
============
*/
void idCmdSystemLocal::SetupReloadEngine( const idCmdArgs &args ) {
	BufferCommandText( CMD_EXEC_APPEND, "reloadEngine\n" );
	postReload = args;
}

void idCmdSystemLocal::SetupReloadEngineMenu( const idCmdArgs &args ) {
	BufferCommandText( CMD_EXEC_APPEND, "reloadEngine menu\n" );
	postReload = args;
}

/*
============
idCmdSystemLocal::SetupReloadGameModule
============
*/
void idCmdSystemLocal::SetupReloadGameModule( const idCmdArgs &args ) {
	BufferCommandText( CMD_EXEC_APPEND, "reloadGameModule\n" );
	postReload = args;
}

/*
============
idCmdSystemLocal::PostReloadEngine
============
*/
bool idCmdSystemLocal::PostReloadEngine( void ) {
	if ( !postReload.Argc() ) {
		return false;
	}
	idCmdArgs reloadCommand = postReload;
	postReload.Clear();
	ExecuteTokenizedString( reloadCommand );
	return true;
}
