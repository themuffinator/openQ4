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




#include "../idlib/PrivateCommand.h"
#include "ConsoleCompletion.h"
#include "NativeInputPublications.h"
#include "RemoteCVarPolicy.h"
#include "CVarCompletionSnapshot.h"
#include "CVarDefaults.h"
#include "CVarAssignmentCapture.h"
#ifndef ID_DEDICATED
#include "../renderer/RendererModule.h"
#endif

idCVar * idCVar::staticVars = NULL;

/*
===============================================================================

	idInternalCVar

===============================================================================
*/

class idInternalCVar : public idCVar {
	friend class idCVarSystemLocal;
	friend class idCVarCompletionSnapshot;
	friend bool CVar_ReadDefault(const char* name, idStr& output);
public:
							idInternalCVar( void );
							idInternalCVar( const char *newName, const char *newValue, int newFlags );
							idInternalCVar( const idCVar *cvar );
	virtual					~idInternalCVar( void );

	const char **			CopyValueStrings( const char **strings );
	void					Update( const idCVar *cvar );
	void					UpdateValue( void );
	void					UpdateCheat( void );
	void					Set( const char *newValue, bool force, bool fromServer );
	void					Reset( void );

private:
	idStr					nameString;				// name
	idStr					resetString;			// resetting will change to this value
	idStr					valueString;			// value
	idStr					descriptionString;		// description

	virtual void			InternalSetString( const char *newValue );
	virtual void			InternalServerSetString( const char *newValue );
	virtual void			InternalSetBool( const bool newValue );
	virtual void			InternalSetInteger( const int newValue );
	virtual void			InternalSetFloat( const float newValue );
};

static void (*s_cvarNameArgCompletionCallback)( const char *s ) = NULL;
static const char *s_cvarNameArgCompletionPrefix = NULL;
static void (*s_cvarValueArgCompletionCallback)( const char *s ) = NULL;
static const char *s_cvarValueArgCompletionPrefix = NULL;

static void CVarNameArgCompletionForward( const char *name ) {
	if ( s_cvarNameArgCompletionCallback == NULL || s_cvarNameArgCompletionPrefix == NULL ) {
		return;
	}

	s_cvarNameArgCompletionCallback( va( "%s %s", s_cvarNameArgCompletionPrefix, name ) );
}

static void CVarValueArgCompletionForward( const char *candidateLine ) {
	if ( s_cvarValueArgCompletionCallback == NULL || s_cvarValueArgCompletionPrefix == NULL || candidateLine == NULL ) {
		return;
	}

	// Candidate lines from a CVar's own value completer arrive as
	// "<cvarName> <value>"; swap the leading CVar name for "<setCmd> <cvarName>".
	const char *p = candidateLine;
	while ( *p != '\0' && oq4completion::IsAsciiSpace( *p ) ) {
		++p;
	}
	while ( *p != '\0' && !oq4completion::IsAsciiSpace( *p ) ) {
		++p;
	}
	while ( *p != '\0' && oq4completion::IsAsciiSpace( *p ) ) {
		++p;
	}
	if ( *p == '\0' ) {
		return;
	}

	s_cvarValueArgCompletionCallback( va( "%s %s", s_cvarValueArgCompletionPrefix, p ) );
}

static void ArgCompletion_CvarName( const idCmdArgs &args, void(*callback)( const char *s ) ) {
	if ( callback == NULL || args.Argc() < 1 ) {
		return;
	}

	const char *cmd = args.Argv( 0 );
	if ( args.Argc() <= 2 ) {
		void (*const prevCallback)( const char *s ) = s_cvarNameArgCompletionCallback;
		const char *const prevPrefix = s_cvarNameArgCompletionPrefix;
		s_cvarNameArgCompletionCallback = callback;
		s_cvarNameArgCompletionPrefix = cmd;
		cvarSystem->CommandCompletion( CVarNameArgCompletionForward );
		s_cvarNameArgCompletionCallback = prevCallback;
		s_cvarNameArgCompletionPrefix = prevPrefix;
		return;
	}

	// reset takes only a CVar name; set/seta/sets/setu/sett/toggle complete
	// the named CVar's values starting at argument 2.
	if ( idStr::Icmp( cmd, "reset" ) == 0 ) {
		return;
	}

	const bool isToggle = ( idStr::Icmp( cmd, "toggle" ) == 0 );
	const char *cvarName = args.Argv( 1 );
	idCVar *target = cvarSystem->Find( cvarName );
	if ( target == NULL || ( target->GetFlags() & ( CVAR_PRIVATE | CVAR_ROM ) ) != 0 ) {
		return;
	}

	idStr prefix = cmd;
	prefix += " ";
	prefix += cvarName;
	idStr forwardCmd = target->GetName();
	forwardCmd += " ";

	if ( isToggle ) {
		for ( int i = 2; i < args.Argc() - 1; ++i ) {
			prefix += " ";
			prefix += args.Argv( i );
		}
		forwardCmd += args.Argv( args.Argc() - 1 );
	} else {
		for ( int i = 2; i < args.Argc(); ++i ) {
			if ( i > 2 ) {
				forwardCmd += " ";
			}
			forwardCmd += args.Argv( i );
		}
	}

	void (*const prevCallback)( const char *s ) = s_cvarValueArgCompletionCallback;
	const char *const prevPrefix = s_cvarValueArgCompletionPrefix;
	s_cvarValueArgCompletionCallback = callback;
	s_cvarValueArgCompletionPrefix = prefix.c_str();
	cvarSystem->ArgCompletion( forwardCmd.c_str(), CVarValueArgCompletionForward );
	s_cvarValueArgCompletionCallback = prevCallback;
	s_cvarValueArgCompletionPrefix = prevPrefix;
}

static void ArgCompletion_ListCvars( const idCmdArgs &args, void(*callback)( const char *s ) ) {
	if ( callback == NULL || args.Argc() < 1 ) {
		return;
	}

	const char *cmd = args.Argv( 0 );
	if ( args.Argc() <= 2 ) {
		callback( va( "%s -help", cmd ) );
		callback( va( "%s -type", cmd ) );
		callback( va( "%s -flags", cmd ) );

		void (*const prevCallback)( const char *s ) = s_cvarNameArgCompletionCallback;
		const char *const prevPrefix = s_cvarNameArgCompletionPrefix;
		s_cvarNameArgCompletionCallback = callback;
		s_cvarNameArgCompletionPrefix = cmd;
		cvarSystem->CommandCompletion( CVarNameArgCompletionForward );
		s_cvarNameArgCompletionCallback = prevCallback;
		s_cvarNameArgCompletionPrefix = prevPrefix;
		return;
	}

	if ( args.Argc() == 3 &&
		( idStr::Icmp( args.Argv( 1 ), "-help" ) == 0 ||
		  idStr::Icmp( args.Argv( 1 ), "-type" ) == 0 ||
		  idStr::Icmp( args.Argv( 1 ), "-flags" ) == 0 ) ) {
		idStr prefix = cmd;
		prefix += " ";
		prefix += args.Argv( 1 );

		void (*const prevCallback)( const char *s ) = s_cvarNameArgCompletionCallback;
		const char *const prevPrefix = s_cvarNameArgCompletionPrefix;
		s_cvarNameArgCompletionCallback = callback;
		s_cvarNameArgCompletionPrefix = prefix.c_str();
		cvarSystem->CommandCompletion( CVarNameArgCompletionForward );
		s_cvarNameArgCompletionCallback = prevCallback;
		s_cvarNameArgCompletionPrefix = prevPrefix;
	}
}

static void CVar_AssignString( idStr &target, const char *newValue, bool privateValue ) {
	if ( newValue == NULL ) {
		newValue = "";
	}
	if ( !privateValue ) {
		target = newValue;
		return;
	}

	// newValue can point into target (or another long-lived CVar string), so
	// preserve it before clearing the complete current allocation.
	idStr replacement( newValue );
	target.SecureClear();
	target = replacement;
	replacement.SecureClear();
}

/*
============
idInternalCVar::idInternalCVar
============
*/
idInternalCVar::idInternalCVar( void ) {
	flags = 0;
	valueStrings = NULL;
}

/*
============
idInternalCVar::idInternalCVar
============
*/
idInternalCVar::idInternalCVar( const char *newName, const char *newValue, int newFlags ) {
	nameString = newName;
	name = nameString.c_str();
	CVar_AssignString( valueString, newValue, ( newFlags & CVAR_PRIVATE ) != 0 );
	value = valueString.c_str();
	CVar_AssignString( resetString, newValue, ( newFlags & CVAR_PRIVATE ) != 0 );
	descriptionString = "";
	description = descriptionString.c_str();
	flags = ( newFlags & ~CVAR_STATIC ) | CVAR_MODIFIED;
	valueMin = 1;
	valueMax = -1;
	valueStrings = NULL;
	valueCompletion = 0;
	UpdateValue();
	UpdateCheat();
	internalVar = this;
}

/*
============
idInternalCVar::idInternalCVar
============
*/
idInternalCVar::idInternalCVar( const idCVar *cvar ) {
	nameString = cvar->GetName();
	name = nameString.c_str();
	CVar_AssignString( valueString, cvar->GetString(), ( cvar->GetFlags() & CVAR_PRIVATE ) != 0 );
	value = valueString.c_str();
	CVar_AssignString( resetString, cvar->GetString(), ( cvar->GetFlags() & CVAR_PRIVATE ) != 0 );
	descriptionString = cvar->GetDescription();
	description = descriptionString.c_str();
	flags = cvar->GetFlags() | CVAR_MODIFIED;
	valueMin = cvar->GetMinValue();
	valueMax = cvar->GetMaxValue();
	valueStrings = CopyValueStrings( cvar->GetValueStrings() );
	valueCompletion = cvar->GetValueCompletion();
	UpdateValue();
	UpdateCheat();
	internalVar = this;
}

/*
============
idInternalCVar::~idInternalCVar
============
*/
idInternalCVar::~idInternalCVar( void ) {
	if ( flags & CVAR_PRIVATE ) {
		valueString.SecureClear();
		resetString.SecureClear();
	}
	Mem_Free( valueStrings );
	valueStrings = NULL;
}


/*
============
idInternalCVar::CopyValueStrings
============
*/
const char **idInternalCVar::CopyValueStrings( const char **strings ) {
	int i, stringCount;
	size_t totalLength;
	size_t allocationSize;
	const char **ptr;
	char *str;

	if ( !strings ) {
		return NULL;
	}

	totalLength = 0;
	for ( stringCount = 0; strings[stringCount] != NULL; stringCount++ ) {
		const size_t stringLength = idStr::Length( strings[stringCount] ) + 1;

		if ( totalLength > static_cast<size_t>( idMath::INT_MAX ) - stringLength ) {
			common->FatalError( "idInternalCVar::CopyValueStrings: value string table too large" );
		}
		totalLength += stringLength;
	}

	allocationSize = ( (size_t)stringCount + 1 ) * sizeof( char * );
	if ( allocationSize > static_cast<size_t>( idMath::INT_MAX ) - totalLength ) {
		common->FatalError( "idInternalCVar::CopyValueStrings: value string table too large" );
	}
	allocationSize += totalLength;

	ptr = (const char **) Mem_Alloc( allocationSize );
	str = (char *) (((byte *)ptr) + ( (size_t)stringCount + 1 ) * sizeof( char * ) );

	for ( i = 0; i < stringCount; i++ ) {
		const size_t stringLength = idStr::Length( strings[i] ) + 1;

		ptr[i] = str;
		memcpy( str, strings[i], stringLength );
		str += stringLength;
	}
	ptr[i] = NULL;

	return ptr;
}

/*
============
idInternalCVar::Update
============
*/
void idInternalCVar::Update( const idCVar *cvar ) {
	if (nameString.Icmp("com_asyncInput") == 0) openq4::NativeInputBeforeInputBlockerChange();
	const bool privateValue = ( ( flags | cvar->GetFlags() ) & CVAR_PRIVATE ) != 0;

	// if this is a statically declared variable
	if ( cvar->GetFlags() & CVAR_STATIC ) {

		if ( flags & CVAR_STATIC ) {

			// the code has more than one static declaration of the same variable, make sure they have the same properties
			if ( resetString.Icmp( cvar->GetString() ) != 0 ) {
				common->Warning( "CVar '%s' declared multiple times with different initial value", nameString.c_str() );
			}
			if ( ( flags & (CVAR_BOOL|CVAR_INTEGER|CVAR_FLOAT) ) != ( cvar->GetFlags() & (CVAR_BOOL|CVAR_INTEGER|CVAR_FLOAT) ) ) {
				common->Warning( "CVar '%s' declared multiple times with different type", nameString.c_str() );
			}
			if ( valueMin != cvar->GetMinValue() || valueMax != cvar->GetMaxValue() ) {
				common->Warning( "CVar '%s' declared multiple times with different minimum/maximum", nameString.c_str() );
			}

		}

		// the code is now specifying a variable that the user already set a value for, take the new value as the reset value
		CVar_AssignString( resetString, cvar->GetString(), privateValue );
		descriptionString = cvar->GetDescription();
		description = descriptionString.c_str();
		valueMin = cvar->GetMinValue();
		valueMax = cvar->GetMaxValue();
		Mem_Free( valueStrings );
		valueStrings = CopyValueStrings( cvar->GetValueStrings() );
		valueCompletion = cvar->GetValueCompletion();
		const int priorArchiveFlag = flags & CVAR_ARCHIVE;
		flags |= cvar->GetFlags();
		UpdateValue();
		// The value is the one the user already set, so a cvar the
		// configuration already archives has nothing new to write. Flag
		// archive only when the declaration makes the cvar archived, as when
		// a "set" value meets a CVAR_ARCHIVE declaration. Flagging it for
		// every archived cvar of a module loaded after the config rewrote
		// the config file on every launch.
		cvarSystem->SetModifiedFlags( cvar->GetFlags() & ~priorArchiveFlag );
	} else {
		flags |= cvar->GetFlags();
	}

	UpdateCheat();

	// only allow one non-empty reset string without a warning
	if ( resetString.Length() == 0 ) {
		CVar_AssignString( resetString, cvar->GetString(), privateValue );
	} else if ( cvar->GetString()[0] && resetString.Cmp( cvar->GetString() ) != 0 ) {
		if ( privateValue ) {
			common->Warning( "private cvar \"%s\" was declared with conflicting initial values\n", nameString.c_str() );
		} else {
			common->Warning( "cvar \"%s\" given initial values: \"%s\" and \"%s\"\n", nameString.c_str(), resetString.c_str(), cvar->GetString() );
		}
	}
}

/*
============
idInternalCVar::UpdateValue
============
*/
void idInternalCVar::UpdateValue( void ) {
	bool clamped = false;

	if ( flags & CVAR_BOOL ) {
		integerValue = ( atoi( value ) != 0 );
		floatValue = integerValue;
		if ( idStr::Icmp( value, "0" ) != 0 && idStr::Icmp( value, "1" ) != 0 ) {
			valueString = idStr( (bool)( integerValue != 0 ) );
			value = valueString.c_str();
		}
	} else if ( flags & CVAR_INTEGER ) {
		integerValue = (int)atoi( value );
		if ( valueMin < valueMax ) {
			if ( integerValue < valueMin ) {
				integerValue = (int)valueMin;
				clamped = true;
			} else if ( integerValue > valueMax ) {
				integerValue = (int)valueMax;
				clamped = true;
			}
		}
		if ( clamped || !idStr::IsNumeric( value ) || idStr::FindChar( value, '.' ) != -1 ) {
			valueString = idStr( integerValue );
			value = valueString.c_str();
		}
		floatValue = (float)integerValue;
	} else if ( flags & CVAR_FLOAT ) {
		floatValue = (float)atof( value );
		if ( valueMin < valueMax ) {
			if ( floatValue < valueMin ) {
				floatValue = valueMin;
				clamped = true;
			} else if ( floatValue > valueMax ) {
				floatValue = valueMax;
				clamped = true;
			}
		}
		if ( clamped || !idStr::IsNumeric( value ) ) {
			valueString = idStr( floatValue );
			value = valueString.c_str();
		}
		integerValue = (int)floatValue;
	} else {
		if ( valueStrings && valueStrings[0] ) {
			integerValue = 0;
			for ( int i = 0; valueStrings[i]; i++ ) {
				if ( valueString.Icmp( valueStrings[i] ) == 0 ) {
					integerValue = i;
					break;
				}
			}
			valueString = valueStrings[integerValue];
			value = valueString.c_str();
			floatValue = (float)integerValue;
		} else if ( valueString.Length() < 32 ) {
			floatValue = (float)atof( value );
			integerValue = (int)floatValue;
		} else {
			floatValue = 0.0f;
			integerValue = 0;
		}
	}
}

/*
============
idInternalCVar::UpdateCheat
============
*/
void idInternalCVar::UpdateCheat( void ) {
	// all variables are considered cheats except for a few types
	if ( flags & ( CVAR_NOCHEAT | CVAR_INIT | CVAR_ROM | CVAR_ARCHIVE | CVAR_USERINFO | CVAR_SERVERINFO | CVAR_NETWORKSYNC ) ) {
		flags &= ~CVAR_CHEAT;
	} else {
		flags |= CVAR_CHEAT;
	}
}

/*
============
idInternalCVar::Set
============
*/
void idInternalCVar::Set( const char *newValue, bool force, bool fromServer ) {
	if ( session && session->IsMultiplayer() && !fromServer ) {
#ifndef ID_TYPEINFO
		if ( ( flags & CVAR_NETWORKSYNC ) && idAsyncNetwork::client.IsActive() ) {
			common->Printf( "%s is a synced over the network and cannot be changed on a multiplayer client.\n", nameString.c_str() );
#if ID_ALLOW_CHEATS
			common->Printf( "ID_ALLOW_CHEATS override!\n" );
#else				
			return;
#endif
		}
#endif
		if ( ( flags & CVAR_CHEAT ) && !idAsyncNetwork::AreCheatsEnabled() ) {
			common->Printf( "%s cannot be changed in multiplayer.\n", nameString.c_str() );
#if ID_ALLOW_CHEATS
			common->Printf( "ID_ALLOW_CHEATS override!\n" );
#else				
			return;
#endif
		}	
	}

	if ( !newValue ) {
		newValue = resetString.c_str();
	}

	if ( !force ) {
		if ( flags & CVAR_ROM ) {
			common->Printf( "%s is read only.\n", nameString.c_str() );
			return;
		}

		if ( flags & CVAR_INIT ) {
			common->Printf( "%s is write protected.\n", nameString.c_str() );
			return;
		}
	}

	openq4::CVarAssignmentCapture::Record( nameString.c_str() );
	const bool unchanged = ( flags & CVAR_CASE_SENSITIVE ) ?
		valueString.Cmp( newValue ) == 0 : valueString.Icmp( newValue ) == 0;
	if ( unchanged ) {
		return;
	}

	if (nameString.Icmp("com_asyncInput") == 0) openq4::NativeInputBeforeInputBlockerChange();
#ifndef ID_DEDICATED
	if ( flags & CVAR_RENDERER ) R_RendererModule_SyncConfiguration();
#endif
	CVar_AssignString( valueString, newValue, ( flags & CVAR_PRIVATE ) != 0 );
	value = valueString.c_str();
	UpdateValue();

	SetModified();
	cvarSystem->SetModifiedFlags( flags );
}

/*
============
idInternalCVar::Reset
============
*/
void idInternalCVar::Reset( void ) {
#ifndef ID_DEDICATED
	if ( ( flags & CVAR_RENDERER ) && valueString.Cmp( resetString.c_str() ) != 0 ) R_RendererModule_SyncConfiguration();
#endif
	if (nameString.Icmp("com_asyncInput") == 0 && valueString.Cmp(resetString.c_str()) != 0)
		openq4::NativeInputBeforeInputBlockerChange();
	CVar_AssignString( valueString, resetString.c_str(), ( flags & CVAR_PRIVATE ) != 0 );
	value = valueString.c_str();
	UpdateValue();
}

/*
============
idInternalCVar::InternalSetString
============
*/
void idInternalCVar::InternalSetString( const char *newValue ) {
	Set( newValue, true, false );
}

/*
===============
idInternalCVar::InternalServerSetString
===============
*/
void idInternalCVar::InternalServerSetString( const char *newValue ) {
	Set( newValue, true, true );
}

/*
============
idInternalCVar::InternalSetBool
============
*/
void idInternalCVar::InternalSetBool( const bool newValue ) {
	Set( idStr( newValue ), true, false );
}

/*
============
idInternalCVar::InternalSetInteger
============
*/
void idInternalCVar::InternalSetInteger( const int newValue ) {
	Set( idStr( newValue ), true, false );
}

/*
============
idInternalCVar::InternalSetFloat
============
*/
void idInternalCVar::InternalSetFloat( const float newValue ) {
	Set( idStr( newValue ), true, false );
}


/*
===============================================================================

	idCVarSystemLocal

===============================================================================
*/

class idCVarSystemLocal : public idCVarSystem {
public:
							idCVarSystemLocal( void );

	virtual					~idCVarSystemLocal( void ) {}

	virtual void			Init( void );
	virtual void			Shutdown( void );
	virtual bool			IsInitialized( void ) const;

	virtual void			Register( idCVar *cvar );

	virtual idCVar *		Find( const char *name );

	virtual void			SetCVarString( const char *name, const char *value, int flags = 0 );
	virtual void			SetCVarBool( const char *name, const bool value, int flags = 0 );
	virtual void			SetCVarInteger( const char *name, const int value, int flags = 0 );
	virtual void			SetCVarFloat( const char *name, const float value, int flags = 0 );

	virtual const char *	GetCVarString( const char *name ) const;
	virtual bool			GetCVarBool( const char *name ) const;
	virtual int				GetCVarInteger( const char *name ) const;
	virtual float			GetCVarFloat( const char *name ) const;

	virtual bool			Command( const idCmdArgs &args );

	virtual void			CommandCompletion( void(*callback)( const char *s ) );
	virtual void			ArgCompletion( const char *cmdString, void(*callback)( const char *s ) );

	virtual void			SetModifiedFlags( int flags );
	virtual int				GetModifiedFlags( void ) const;
	virtual void			ClearModifiedFlags( int flags );

	virtual void			ResetFlaggedVariables( int flags );
	virtual void			RemoveFlaggedAutoCompletion( int flags );
	virtual void			WriteFlaggedVariables( int flags, const char *setCmd, idFile *f ) const;

	virtual const idDict *	MoveCVarsToDict( int flags ) const;
	virtual void			SetCVarsFromDict( const idDict &dict );
	virtual bool			SetCVarsFromDictByFlags( const idDict &dict, int requiredFlag );
	virtual bool			CommandContainsPrivateCVar( const char *commandText ) const;

	void					RegisterInternal( idCVar *cvar );
	idInternalCVar *		FindInternal( const char *name ) const;
	void					SetInternal( const char *name, const char *value, int flags );
	void					TrackPrivateCVar( idInternalCVar *cvar );
	void					WriteFlaggedVariablesFiltered( int flags, const char *setCmd, idFile *f,
								bool ( *overrideFn )( const char *name, const char *liveValue, idStr &outValue, void *userData ),
								void *userData ) const;

private:
	friend class idCVarCompletionSnapshot;

	bool					initialized;
	idList<idInternalCVar*>	cvars;
	idList<idInternalCVar*>	privateCVars;
	idHashIndex				cvarHash;
	int						modifiedFlags;
							// use a static dictionary to MoveCVarsToDict can be used from game
	static idDict			moveCVarsToDict;


private:
	static void				Toggle_f( const idCmdArgs &args );
	static void				Set_f( const idCmdArgs &args );
	static void				SetS_f( const idCmdArgs &args );
	static void				SetU_f( const idCmdArgs &args );
	static void				SetT_f( const idCmdArgs &args );
	static void				SetA_f( const idCmdArgs &args );
	static void				Reset_f( const idCmdArgs &args );
	static void				ListByFlags( const idCmdArgs &args, cvarFlags_t flags );
	static void				List_f( const idCmdArgs &args );
	static void				Restart_f( const idCmdArgs &args );
};

idCVarSystemLocal			localCVarSystem;
idCVarSystem *				cvarSystem = &localCVarSystem;

idDict						idCVarSystemLocal::moveCVarsToDict;

bool CVar_ReadDefault(const char* name, idStr& output) {
	if (name == NULL || name[0] == '\0') return false;
	const idInternalCVar* variable = localCVarSystem.FindInternal(name);
	if (variable == NULL || (variable->GetFlags() & CVAR_PRIVATE) != 0) return false;
	output = variable->resetString;
	return true;
}

#define NUM_COLUMNS				77		// 78 - 1
#define NUM_NAME_CHARS			33
#define NUM_DESCRIPTION_CHARS	( NUM_COLUMNS - NUM_NAME_CHARS )
#define FORMAT_STRING			"%-32s "

const char *CreateColumn( const char *text, int columnWidth, const char *indent, idStr &string ) {
	int i, lastLine;

	string.Clear();
	for ( lastLine = i = 0; text[i] != '\0'; i++ ) {
		if ( i - lastLine >= columnWidth || text[i] == '\n' ) {
			const int breakLimit = i;
			while ( i > lastLine && text[i] > ' ' && text[i] != '/' && text[i] != ',' && text[i] != '\\' ) {
				i--;
			}
			if ( i == lastLine && text[i] != '\n' ) {
				// Single word exceeds columnWidth; hard-break so we make forward progress.
				i = breakLimit;
				while ( lastLine < i ) {
					string.Append( text[lastLine++] );
				}
				string.Append( indent );
				i--;
				continue;
			}
			while ( lastLine < i ) {
				string.Append( text[lastLine++] );
			}
			string.Append( indent );
			lastLine++;
		}
	}
	while ( lastLine < i ) {
		string.Append( text[lastLine++] );
	}
	return string.c_str();
}

/*
============
idCVarSystemLocal::FindInternal
============
*/
idInternalCVar *idCVarSystemLocal::FindInternal( const char *name ) const {
	if ( name == NULL || name[0] == '\0' ) {
		return NULL;
	}
	int hash = cvarHash.GenerateKey( name, false );
	for ( int i = cvarHash.First( hash ); i != -1; i = cvarHash.Next( i ) ) {
		if ( cvars[i]->nameString.Icmp( name ) == 0 ) {
			return cvars[i];
		}
	}
	return NULL;
}

/*
============
idCVarSystemLocal::TrackPrivateCVar
============
*/
void idCVarSystemLocal::TrackPrivateCVar( idInternalCVar *cvar ) {
	if ( cvar != NULL && ( cvar->GetFlags() & CVAR_PRIVATE ) != 0 ) {
		privateCVars.AddUnique( cvar );
	}
}

/*
============
idCVarSystemLocal::SetInternal
============
*/
void idCVarSystemLocal::SetInternal( const char *name, const char *value, int flags ) {
	int hash;
	idInternalCVar *internal;

	if ( name == NULL || name[0] == '\0' ) {
		return;
	}

	internal = FindInternal( name );

	if ( internal ) {
		const int addedFlags = ( flags & ~CVAR_STATIC ) & ~internal->flags;
		internal->flags |= flags & ~CVAR_STATIC;
		TrackPrivateCVar( internal );
		internal->InternalSetString( value );
		if ( addedFlags & CVAR_ARCHIVE ) {
			SetModifiedFlags( CVAR_ARCHIVE );
		}
		internal->UpdateCheat();
	} else {
		internal = new idInternalCVar( name, value, flags );
		hash = cvarHash.GenerateKey( internal->nameString.c_str(), false );
		cvarHash.Add( hash, cvars.Append( internal ) );
		TrackPrivateCVar( internal );
		SetModifiedFlags( internal->GetFlags() );
	}
}

/*
============
idCVarSystemLocal::idCVarSystemLocal
============
*/
idCVarSystemLocal::idCVarSystemLocal( void ) {
	initialized = false;
	modifiedFlags = 0;
}

/*
============
idCVarSystemLocal::Init
============
*/
void idCVarSystemLocal::Init( void ) {

	modifiedFlags = 0;

	cmdSystem->AddCommand( "toggle", Toggle_f, CMD_FL_SYSTEM, "toggles a cvar", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "set", Set_f, CMD_FL_SYSTEM, "sets a cvar", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "sets", SetS_f, CMD_FL_SYSTEM, "sets a cvar and flags it as server info", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "setu", SetU_f, CMD_FL_SYSTEM, "sets a cvar and flags it as user info", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "sett", SetT_f, CMD_FL_SYSTEM, "sets a cvar and flags it as tool", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "seta", SetA_f, CMD_FL_SYSTEM, "sets a cvar and flags it as archive", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "reset", Reset_f, CMD_FL_SYSTEM, "resets a cvar", ArgCompletion_CvarName );
	cmdSystem->AddCommand( "listCvars", List_f, CMD_FL_SYSTEM, "lists cvars", ArgCompletion_ListCvars );
	cmdSystem->AddCommand( "cvar_restart", Restart_f, CMD_FL_SYSTEM, "restart the cvar system" );

	initialized = true;
}

/*
============
idCVarSystemLocal::Shutdown
============
*/
void idCVarSystemLocal::Shutdown( void ) {
	privateCVars.Clear();
	cvars.DeleteContents( true );
	cvarHash.Free();
	moveCVarsToDict.Clear();
	initialized = false;
}

/*
============
idCVarSystemLocal::IsInitialized
============
*/
bool idCVarSystemLocal::IsInitialized( void ) const {
	return initialized;
}

/*
============
idCVarSystemLocal::Register
============
*/
void idCVarSystemLocal::Register( idCVar *cvar ) {
	int hash;
	idInternalCVar *internal;

	if ( cvar == NULL ) {
		return;
	}

	cvar->SetInternalVar( cvar );

	internal = FindInternal( cvar->GetName() );

	if ( internal ) {
		internal->Update( cvar );
	} else {
		internal = new idInternalCVar( cvar );
		hash = cvarHash.GenerateKey( internal->nameString.c_str(), false );
		cvarHash.Add( hash, cvars.Append( internal ) );
	}

	TrackPrivateCVar( internal );
	cvar->SetInternalVar( internal );
}

/*
============
idCVarSystemLocal::Find
============
*/
idCVar *idCVarSystemLocal::Find( const char *name ) {
	return FindInternal( name );
}

/*
============
idCVarSystemLocal::SetCVarString
============
*/
void idCVarSystemLocal::SetCVarString( const char *name, const char *value, int flags ) {
	SetInternal( name, value, flags );
}

/*
============
idCVarSystemLocal::SetCVarBool
============
*/
void idCVarSystemLocal::SetCVarBool( const char *name, const bool value, int flags ) {
	SetInternal( name, idStr( value ), flags );
}

/*
============
idCVarSystemLocal::SetCVarInteger
============
*/
void idCVarSystemLocal::SetCVarInteger( const char *name, const int value, int flags ) {
	SetInternal( name, idStr( value ), flags );
}

/*
============
idCVarSystemLocal::SetCVarFloat
============
*/
void idCVarSystemLocal::SetCVarFloat( const char *name, const float value, int flags ) {
	SetInternal( name, idStr( value ), flags );
}

/*
============
idCVarSystemLocal::GetCVarString
============
*/
const char *idCVarSystemLocal::GetCVarString( const char *name ) const {
	idInternalCVar *internal = FindInternal( name );
	if ( internal ) {
		return internal->GetString();
	}
	return "";
}

/*
============
idCVarSystemLocal::GetCVarBool
============
*/
bool idCVarSystemLocal::GetCVarBool( const char *name ) const {
	idInternalCVar *internal = FindInternal( name );
	if ( internal ) {
		return internal->GetBool();
	}
	return false;
}

/*
============
idCVarSystemLocal::GetCVarInteger
============
*/
int idCVarSystemLocal::GetCVarInteger( const char *name ) const {
	idInternalCVar *internal = FindInternal( name );
	if ( internal ) {
		return internal->GetInteger();
	}
	return 0;
}

/*
============
idCVarSystemLocal::GetCVarFloat
============
*/
float idCVarSystemLocal::GetCVarFloat( const char *name ) const {
	idInternalCVar *internal = FindInternal( name );
	if ( internal ) {
		return internal->GetFloat();
	}
	return 0.0f;
}

/*
============
idCVarSystemLocal::CommandContainsPrivateCVar

Scan the full, possibly semicolon-separated input instead of trusting argv(0).
The case-insensitive private name must be bounded by non-cvar characters. Also
inspect the expanded tokens: otherwise `set $target secret`, where target names
a private CVar, reaches the private assignment after raw echo/history/journaling.
============
*/
bool idCVarSystemLocal::CommandContainsPrivateCVar( const char *commandText ) const {
	if ( commandText == NULL || commandText[0] == '\0' ) {
		return false;
	}
	// openQ4 MP-18: a password typed after "admin" by mistake names no cvar, and is as private
	if ( idPrivateCommand::NamesAdminPassword( commandText ) ) {
		return true;
	}
	const int numPrivate = privateCVars.Num();
	if ( numPrivate == 0 ) {
		return false;
	}
	// A private name that is not a bounded token in commandText still reaches the
	// tokens through '$' expansion, or when the tokenizer splits a number from the
	// name that follows it ("9net_serverAdminPassword secret" runs as "9", the
	// private name and the value).
	const std::size_t commandBytes = std::strlen( commandText );
	bool scanTokens = std::memchr( commandText, '$', commandBytes ) != NULL;
	for ( int index = 0; index < numPrivate; ++index ) {
		const idInternalCVar *cvar = privateCVars[ index ];
		if ( idPrivateCommand::MatchCaseInsensitiveToken(
			commandText, commandBytes, cvar->GetName(), scanTokens ? NULL : &scanTokens ) ) {
			return true;
		}
	}
	if ( !scanTokens ) {
		return false;
	}

	idCmdArgs expandedArgs;
	expandedArgs.TokenizeString( commandText, false );
	bool containsPrivateCVar = false;
	for ( int argIndex = 0; argIndex < expandedArgs.Argc() && !containsPrivateCVar; ++argIndex ) {
		for ( int cvarIndex = 0; cvarIndex < numPrivate; ++cvarIndex ) {
			const idInternalCVar *cvar = privateCVars[ cvarIndex ];
			if ( idPrivateCommand::ContainsBoundedCaseInsensitiveToken(
					expandedArgs.Argv( argIndex ), cvar->GetName() ) ) {
				containsPrivateCVar = true;
				break;
			}
		}
	}
	// Token expansion may have copied the assignment value into this temporary.
	expandedArgs.ClearSensitive();
	return containsPrivateCVar;
}

/*
============
idCVarSystemLocal::Command
============
*/
bool idCVarSystemLocal::Command( const idCmdArgs &args ) {
	idInternalCVar *internal;
	const char *name;

	name = args.Argv( 0 );
	if ( ( name[0] == '/' || name[0] == '\\' ) && name[1] != '\0' ) {
		++name;
	}

	internal = FindInternal( name );

	if ( internal == NULL ) {
		return false;
	}

	if ( args.Argc() == 1 ) {
		// print the variable
		const char *value = ( internal->GetFlags() & CVAR_PRIVATE ) ? "<redacted>" : internal->valueString.c_str();
		const char *defaultValue = ( internal->GetFlags() & CVAR_PRIVATE ) ? "<redacted>" : internal->resetString.c_str();
		common->Printf( "\"%s\" is:\"%s\"" S_COLOR_WHITE " default:\"%s\"\n",
					internal->nameString.c_str(), value, defaultValue );
		if ( idStr::Length( internal->GetDescription() ) > 0 ) {
			common->Printf( S_COLOR_WHITE "%s\n", internal->GetDescription() );
		}
	} else {
		// set the value
		internal->Set( args.Args(), false, false );
		if ( internal->GetFlags() & CVAR_PRIVATE ) {
			idCmdArgs::ClearArgsScratch();
		}
	}
	return true;
}

/*
============
idCVarSystemLocal::CommandCompletion
============
*/
void idCVarSystemLocal::CommandCompletion( void(*callback)( const char *s ) ) {
	for( int i = 0; i < cvars.Num(); i++ ) {
		callback( cvars[i]->GetName() );
	}
}

/*
============
CVar_TokenizeCompletionArgs
============
*/
static void CVar_TokenizeCompletionArgs( const char *cmdString, idCmdArgs &args ) {
	args.Clear();
	if ( cmdString == NULL || cmdString[0] == '\0' ) {
		return;
	}

	const char *p = cmdString;
	char tokenBuf[MAX_STRING_CHARS];
	while ( *p != '\0' ) {
		while ( *p != '\0' && oq4completion::IsAsciiSpace( *p ) ) {
			++p;
		}
		if ( *p == '\0' ) {
			break;
		}
		size_t len = 0;
		if ( *p == '"' ) {
			++p;
			while ( *p != '\0' && *p != '"' ) {
				if ( len + 1 < sizeof( tokenBuf ) ) {
					tokenBuf[len++] = *p;
				}
				++p;
			}
			if ( *p == '"' ) {
				++p;
			}
		} else {
			while ( *p != '\0' && !oq4completion::IsAsciiSpace( *p ) ) {
				if ( len + 1 < sizeof( tokenBuf ) ) {
					tokenBuf[len++] = *p;
				}
				++p;
			}
		}
		tokenBuf[len] = '\0';
		args.AppendArg( tokenBuf );
	}
}

/*
============
idCVarSystemLocal::ArgCompletion
============
*/
void idCVarSystemLocal::ArgCompletion( const char *cmdString, void(*callback)( const char *s ) ) {
	idCmdArgs args;
	const char *cmdName;

	CVar_TokenizeCompletionArgs( cmdString, args );
	cmdName = args.Argv( 0 );
	if ( ( cmdName[0] == '/' || cmdName[0] == '\\' ) && cmdName[1] != '\0' ) {
		++cmdName;
	}

	idInternalCVar *internal = FindInternal( cmdName );
	if ( internal == NULL || ( internal->GetFlags() & ( CVAR_PRIVATE | CVAR_ROM ) ) != 0 ) {
		return;
	}

	if ( internal->valueCompletion != NULL ) {
		internal->valueCompletion( args, callback );
		return;
	}

	// Automatically offer valid values for CVars declared with valueStrings,
	// CVAR_BOOL, or a bounded integer range even when an explicit
	// valueCompletion callback was not supplied.
	if ( internal->valueStrings != NULL && internal->valueStrings[0] != NULL ) {
		for ( int i = 0; internal->valueStrings[i] != NULL; ++i ) {
			callback( va( "%s %s", args.Argv( 0 ), internal->valueStrings[i] ) );
		}
		return;
	}

	if ( ( internal->GetFlags() & CVAR_BOOL ) != 0 ) {
		callback( va( "%s 0", args.Argv( 0 ) ) );
		callback( va( "%s 1", args.Argv( 0 ) ) );
		return;
	}

	// The bounds must fit int for the casts to be defined, and the span is taken in
	// 64 bits so a range wider than int cannot wrap to a short one.
	if ( ( internal->GetFlags() & CVAR_INTEGER ) != 0 && internal->valueMin < internal->valueMax &&
		internal->valueMin >= -2147483648.0f && internal->valueMax < 2147483648.0f ) {
		const int minVal = static_cast<int>( internal->valueMin );
		const int maxVal = static_cast<int>( internal->valueMax );
		if ( static_cast<long long>( maxVal ) - minVal <= 256 ) {
			for ( int value = minVal; value <= maxVal; ++value ) {
				callback( va( "%s %d", args.Argv( 0 ), value ) );
			}
		}
	}
}

/*
============
idCVarSystemLocal::SetModifiedFlags
============
*/
void idCVarSystemLocal::SetModifiedFlags( int flags ) {
	modifiedFlags |= flags;
}

/*
============
idCVarSystemLocal::GetModifiedFlags
============
*/
int idCVarSystemLocal::GetModifiedFlags( void ) const {
	return modifiedFlags;
}

/*
============
idCVarSystemLocal::ClearModifiedFlags
============
*/
void idCVarSystemLocal::ClearModifiedFlags( int flags ) {
	modifiedFlags &= ~flags;
}

/*
============
idCVarSystemLocal::ResetFlaggedVariables
============
*/
void idCVarSystemLocal::ResetFlaggedVariables( int flags ) {
	for( int i = 0; i < cvars.Num(); i++ ) {
		idInternalCVar *cvar = cvars[i];
		if ( cvar->GetFlags() & flags ) {
			cvar->Set( NULL, true, true );
		}
	}
}

/*
============
idCVarSystemLocal::RemoveFlaggedAutoCompletion
============
*/
void idCVarSystemLocal::RemoveFlaggedAutoCompletion( int flags ) {
	for( int i = 0; i < cvars.Num(); i++ ) {
		idInternalCVar *cvar = cvars[i];
		if ( cvar->GetFlags() & flags ) {
			cvar->valueCompletion = NULL;
		}
	}
}

/*
============
idCVarSystemLocal::WriteFlaggedVariables

Appends lines containing "set variable value" for all variables
with the "flags" flag set to true.
============
*/
void idCVarSystemLocal::WriteFlaggedVariables( int flags, const char *setCmd, idFile *f ) const {
	for( int i = 0; i < cvars.Num(); i++ ) {
		idInternalCVar *cvar = cvars[i];
		if ( ( cvar->GetFlags() & flags ) && !( cvar->GetFlags() & CVAR_PRIVATE ) ) {
			f->Printf( "%s %s \"%s\"\n", setCmd, cvar->GetName(), cvar->GetString() );
		}
	}
}

typedef bool ( *cvarWriteOverrideFn_t )( const char *name, const char *liveValue, idStr &outValue, void *userData );

void idCVarSystemLocal::WriteFlaggedVariablesFiltered( int flags, const char *setCmd, idFile *f, cvarWriteOverrideFn_t overrideFn, void *userData ) const {
	if ( f == NULL ) {
		return;
	}
	if ( overrideFn == NULL ) {
		WriteFlaggedVariables( flags, setCmd, f );
		return;
	}
	for ( int i = 0; i < cvars.Num(); ++i ) {
		idInternalCVar *cvar = cvars[i];
		if ( ( cvar->GetFlags() & flags ) && !( cvar->GetFlags() & CVAR_PRIVATE ) ) {
			idStr valueToWrite;
			if ( overrideFn( cvar->GetName(), cvar->GetString(), valueToWrite, userData ) ) {
				f->Printf( "%s %s \"%s\"\n", setCmd, cvar->GetName(), valueToWrite.c_str() );
			}
		}
	}
}

void CVar_WriteFlaggedVariablesFiltered( int flags, const char *setCmd, idFile *f, cvarWriteOverrideFn_t overrideFn, void *userData ) {
	localCVarSystem.WriteFlaggedVariablesFiltered( flags, setCmd, f, overrideFn, userData );
}

/*
============
idCVarSystemLocal::MoveCVarsToDict
============
*/
const idDict* idCVarSystemLocal::MoveCVarsToDict( int flags ) const {
	moveCVarsToDict.Clear();
	for( int i = 0; i < cvars.Num(); i++ ) {
		idCVar *cvar = cvars[i];
		if ( ( cvar->GetFlags() & flags ) && !( cvar->GetFlags() & CVAR_PRIVATE ) ) {
			moveCVarsToDict.Set( cvar->GetName(), cvar->GetString() );
		}
	}
	return &moveCVarsToDict;
}

/*
============
idCVarSystemLocal::SetCVarsFromDict
============
*/
void idCVarSystemLocal::SetCVarsFromDict( const idDict &dict ) {
	// Retain the historical API for local/legacy callers, but never let it
	// force-set PRIVATE variables or anything outside the three legacy network
	// dictionary classes. New protocol consumers must use
	// SetCVarsFromDictByFlags so one wire opcode cannot borrow another class's
	// authority.
	idInternalCVar *internal;

	for( int i = 0; i < dict.GetNumKeyVals(); i++ ) {
		const idKeyValue *kv = dict.GetKeyVal( i );
		internal = FindInternal( kv->GetKey() );
		if ( internal &&
			 ( internal->GetFlags() & ( CVAR_USERINFO | CVAR_SERVERINFO | CVAR_NETWORKSYNC ) ) != 0 &&
			 !( internal->GetFlags() & CVAR_PRIVATE ) ) {
			internal->InternalServerSetString( kv->GetValue() );
		}
	}
}

/*
============
idCVarSystemLocal::SetCVarsFromDictByFlags

Apply a dictionary under one explicit network authority.  Requiring a single
known flag prevents a userinfo packet from setting network-sync/server-info
state (or vice versa), while the private check is defense in depth for any
future CVar that is accidentally declared with both flag classes.
============
*/
bool idCVarSystemLocal::SetCVarsFromDictByFlags( const idDict &dict, int requiredFlag ) {
	const int allowedRemoteFlags = CVAR_USERINFO | CVAR_SERVERINFO | CVAR_NETWORKSYNC;
	if ( !idRemoteCVarPolicy::IsSingleAllowedAuthority( requiredFlag, allowedRemoteFlags ) ) {
		common->Warning( "SetCVarsFromDictByFlags: invalid remote CVar authority 0x%x", requiredFlag );
		return false;
	}

	for ( int i = 0; i < dict.GetNumKeyVals(); ++i ) {
		const idKeyValue *kv = dict.GetKeyVal( i );
		idInternalCVar *internal = FindInternal( kv->GetKey() );
		if ( internal == NULL || !idRemoteCVarPolicy::CanApply( internal->GetFlags(),
			 requiredFlag, allowedRemoteFlags, CVAR_PRIVATE ) ) {
			continue;
		}
		internal->InternalServerSetString( kv->GetValue() );
	}
	return true;
}

/*
============
idCVarSystemLocal::Toggle_f
============
*/
void idCVarSystemLocal::Toggle_f( const idCmdArgs &args ) {
	int argc, i;
	float current, set;
	const char *text;

	argc = args.Argc();
	if ( argc < 2 ) {
		common->Printf ("usage:\n"
			"   toggle <variable>  - toggles between 0 and 1\n"
			"   toggle <variable> <value> - toggles between 0 and <value>\n"
			"   toggle <variable> [string 1] [string 2]...[string n] - cycles through all strings\n");
		return;
	}

	idInternalCVar *cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );

	if ( cvar == NULL ) {
		common->Warning( "Toggle_f: cvar \"%s\" not found", args.Argv( 1 ) );
		return;
	}
	if ( cvar->GetFlags() & CVAR_PRIVATE ) {
		common->Printf( "toggle is unavailable for private CVar %s\n", cvar->GetName() );
		return;
	}

	if ( argc > 3 ) {
		// cycle through multiple values
		text = cvar->GetString();
		for( i = 2; i < argc; i++ ) {
			if ( !idStr::Icmp( text, args.Argv( i ) ) ) {
				// point to next value
				i++;
				break;
			}
		}
		if ( i >= argc ) {
			i = 2;
		}

		common->Printf( "set %s = %s\n", args.Argv(1), args.Argv( i ) );
		cvar->Set( va("%s", args.Argv( i ) ), false, false );
	} else {
		// toggle between 0 and 1
		current = cvar->GetFloat();
		if ( argc == 3 ) {
			set = atof( args.Argv( 2 ) );
		} else {
			set = 1.0f;
		}
		if ( current == 0.0f ) {
			current = set;
		} else {
			current = 0.0f;
		}
		common->Printf( "set %s = %f\n", args.Argv(1), current );
		cvar->Set( idStr( current ), false, false );
	}
}

/*
============
idCVarSystemLocal::Set_f
============
*/
void idCVarSystemLocal::Set_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 || !args.Argv( 1 )[ 0 ] ) {
		common->Printf( "usage: set <variable> <value>\n" );
		return;
	}

	const char *name = args.Argv( 1 );
	const char *str = args.Args( 2, args.Argc() - 1 );
	idInternalCVar *cvar = localCVarSystem.FindInternal( name );
	if ( cvar != NULL ) {
		// Enforce CVAR_ROM / CVAR_INIT / CVAR_CHEAT / CVAR_NETWORKSYNC on console/script set,
		// while allowing harmless no-op re-assignments (e.g., startup config or re-run +set).
		// An archived CVar passes ROM/INIT, as every set did in retail: its saved seta
		// line restores engine-owned state (the Create Server rate, jobs_*). Set still
		// applies the multiplayer CHEAT / NETWORKSYNC checks.
		const bool restoreArchived = ( cvar->GetFlags() & CVAR_ARCHIVE ) != 0;
		const bool unchanged = ( cvar->GetFlags() & CVAR_CASE_SENSITIVE ) ?
			idStr::Cmp( cvar->GetString(), str ) == 0 : idStr::Icmp( cvar->GetString(), str ) == 0;
		if ( unchanged ) {
			// Still an assignment, as Set records it: first-launch preset detection
			// keeps a config value that equals the bootstrap one.
			openq4::CVarAssignmentCapture::Record( cvar->GetName() );
		} else {
			cvar->Set( str, restoreArchived, false );
		}
	} else {
		localCVarSystem.SetCVarString( name, str );
		cvar = localCVarSystem.FindInternal( name );
	}
	if ( cvar != NULL && ( cvar->GetFlags() & CVAR_PRIVATE ) ) {
		idCmdArgs::ClearArgsScratch();
	}
}

/*
============
idCVarSystemLocal::SetS_f
============
*/
void idCVarSystemLocal::SetS_f( const idCmdArgs &args ) {
	idInternalCVar *cvar;

	Set_f( args );
	if ( args.Argc() < 2 || !args.Argv( 1 )[ 0 ] ) {
		return;
	}
	cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );
	if ( !cvar ) {
		return;
	}
	if ( !( cvar->GetFlags() & CVAR_STATIC ) ) {
		cvar->flags |= CVAR_SERVERINFO | CVAR_ARCHIVE;
	}
}

/*
============
idCVarSystemLocal::SetU_f
============
*/
void idCVarSystemLocal::SetU_f( const idCmdArgs &args ) {
	idInternalCVar *cvar;

	Set_f( args );
	if ( args.Argc() < 2 || !args.Argv( 1 )[ 0 ] ) {
		return;
	}
	cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );
	if ( !cvar ) {
		return;
	}
	if ( !( cvar->GetFlags() & CVAR_STATIC ) ) {
		cvar->flags |= CVAR_USERINFO | CVAR_ARCHIVE;
	}
}

/*
============
idCVarSystemLocal::SetT_f
============
*/
void idCVarSystemLocal::SetT_f( const idCmdArgs &args ) {
	idInternalCVar *cvar;

	Set_f( args );
	if ( args.Argc() < 2 || !args.Argv( 1 )[ 0 ] ) {
		return;
	}
	cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );
	if ( !cvar ) {
		return;
	}
	if ( !( cvar->GetFlags() & CVAR_STATIC ) ) {
		cvar->flags |= CVAR_TOOL;
	}
}

/*
============
idCVarSystemLocal::SetA_f
============
*/
void idCVarSystemLocal::SetA_f( const idCmdArgs &args ) {
	idInternalCVar *cvar;

	Set_f( args );
	if ( args.Argc() < 2 || !args.Argv( 1 )[ 0 ] ) {
		return;
	}
	cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );
	if ( !cvar ) {
		return;
	}

	// id left the archive flag off "during development" so obsolete cvars would
	// stop being saved ("enable this for ship, so mods can store extra data").
	// openQ4 ships two game modules, and only one is loaded at a time: a
	// config's settings for the other one (the multiplayer HUD, field of view,
	// bot and server options while game_sp runs) exist only as these console
	// cvars until that module registers them. Without the flag the next config
	// write dropped every one of them. Keep a cvar that no code has declared
	// archived; a module's static declaration merges its own flags on top.
	if ( !( cvar->GetFlags() & CVAR_STATIC ) ) {
		cvar->flags |= CVAR_ARCHIVE;
	}
}

/*
============
idCVarSystemLocal::Reset_f
============
*/
void idCVarSystemLocal::Reset_f( const idCmdArgs &args ) {
	idInternalCVar *cvar;

	if ( args.Argc() != 2 ) {
		common->Printf ("usage: reset <variable>\n");
		return;
	}
	cvar = localCVarSystem.FindInternal( args.Argv( 1 ) );
	if ( !cvar ) {
		return;
	}

	cvar->Reset();
}

/*
============
idCVarSystemLocal::ListByFlags
============
*/
// NOTE: the const wonkyness is required to make msvc happy
template<>
ID_INLINE int idListSortCompare( const idInternalCVar * const *a, const idInternalCVar * const *b ) {
	return idStr::Icmp( (*a)->GetName(), (*b)->GetName() );
}

void idCVarSystemLocal::ListByFlags( const idCmdArgs &args, cvarFlags_t flags ) {
	int i, argNum;
	idStr match, indent, string;
	const idInternalCVar *cvar;
	idList<const idInternalCVar *>cvarList;

	enum {
		SHOW_VALUE,
		SHOW_DESCRIPTION,
		SHOW_TYPE,
		SHOW_FLAGS
	} show;

	argNum = 1;
	show = SHOW_VALUE;

	if ( idStr::Icmp( args.Argv( argNum ), "-" ) == 0 || idStr::Icmp( args.Argv( argNum ), "/" ) == 0 ) {
		if ( idStr::Icmp( args.Argv( argNum + 1 ), "help" ) == 0 || idStr::Icmp( args.Argv( argNum + 1 ), "?" ) == 0 ) {
			argNum = 3;
			show = SHOW_DESCRIPTION;
		} else if ( idStr::Icmp( args.Argv( argNum + 1 ), "type" ) == 0 || idStr::Icmp( args.Argv( argNum + 1 ), "range" ) == 0 ) {
			argNum = 3;
			show = SHOW_TYPE;
		} else if ( idStr::Icmp( args.Argv( argNum + 1 ), "flags" ) == 0 ) {
			argNum = 3;
			show = SHOW_FLAGS;
		}
	}

	if ( args.Argc() > argNum ) {
		match = args.Args( argNum, -1 );
		match.Replace( " ", "" );
	} else {
		match = "";
	}

	for ( i = 0; i < localCVarSystem.cvars.Num(); i++ ) {
		cvar = localCVarSystem.cvars[i];

		if ( !( cvar->GetFlags() & flags ) ) {
			continue;
		}

		if ( match.Length() && !cvar->nameString.Filter( match, false ) ) {
			continue;
		}

		cvarList.Append( cvar );
	}

	cvarList.Sort();

	switch( show ) {
		case SHOW_VALUE: {
			for ( i = 0; i < cvarList.Num(); i++ ) {
				cvar = cvarList[i];
				const char *value = ( cvar->GetFlags() & CVAR_PRIVATE ) ? "<redacted>" : cvar->valueString.c_str();
				common->Printf( FORMAT_STRING S_COLOR_WHITE "\"%s\"\n", cvar->nameString.c_str(), value );
			}
			break;
		}
		case SHOW_DESCRIPTION: {
			indent.Fill( ' ', NUM_NAME_CHARS );
			indent.Insert( "\n", 0 );

			for ( i = 0; i < cvarList.Num(); i++ ) {
				cvar = cvarList[i];
				common->Printf( FORMAT_STRING S_COLOR_WHITE "%s\n", cvar->nameString.c_str(), CreateColumn( cvar->GetDescription(), NUM_DESCRIPTION_CHARS, indent, string ) );
			}
			break;
		}
		case SHOW_TYPE: {
			for ( i = 0; i < cvarList.Num(); i++ ) {
				cvar = cvarList[i];
				if ( cvar->GetFlags() & CVAR_BOOL ) {
					common->Printf( FORMAT_STRING S_COLOR_CYAN "bool\n", cvar->GetName() );
				} else if ( cvar->GetFlags() & CVAR_INTEGER ) {
					if ( cvar->GetMinValue() < cvar->GetMaxValue() ) {
						common->Printf( FORMAT_STRING S_COLOR_GREEN "int " S_COLOR_WHITE "[%d, %d]\n", cvar->GetName(), (int) cvar->GetMinValue(), (int) cvar->GetMaxValue() );
					} else {
						common->Printf( FORMAT_STRING S_COLOR_GREEN "int\n", cvar->GetName() );
					}
				} else if ( cvar->GetFlags() & CVAR_FLOAT ) {
					if ( cvar->GetMinValue() < cvar->GetMaxValue() ) {
						common->Printf( FORMAT_STRING S_COLOR_RED "float " S_COLOR_WHITE "[%s, %s]\n", cvar->GetName(), idStr( cvar->GetMinValue() ).c_str(), idStr( cvar->GetMaxValue() ).c_str() );
					} else {
						common->Printf( FORMAT_STRING S_COLOR_RED "float\n", cvar->GetName() );
					}
				} else if ( cvar->GetValueStrings() ) {
					common->Printf( FORMAT_STRING S_COLOR_WHITE "string " S_COLOR_WHITE "[", cvar->GetName() );
					for ( int j = 0; cvar->GetValueStrings()[j] != NULL; j++ ) {
						if ( j ) {
							common->Printf( S_COLOR_WHITE ", %s", cvar->GetValueStrings()[j] );
						} else {
							common->Printf( S_COLOR_WHITE "%s", cvar->GetValueStrings()[j] );
						}
					}
					common->Printf( S_COLOR_WHITE "]\n" );
				} else {
					common->Printf( FORMAT_STRING S_COLOR_WHITE "string\n", cvar->GetName() );
				}
			}
			break;
		}
		case SHOW_FLAGS: {
			for ( i = 0; i < cvarList.Num(); i++ ) {
				cvar = cvarList[i];
				common->Printf( FORMAT_STRING, cvar->GetName() );
				string = "";
				if ( cvar->GetFlags() & CVAR_BOOL ) {
					string += S_COLOR_CYAN "B ";
				} else if ( cvar->GetFlags() & CVAR_INTEGER ) {
					string += S_COLOR_GREEN "I ";
				} else if ( cvar->GetFlags() & CVAR_FLOAT ) {
					string += S_COLOR_RED "F ";
				} else {
					string += S_COLOR_WHITE "S ";
				}
				if ( cvar->GetFlags() & CVAR_SYSTEM ) {
					string += S_COLOR_WHITE "SYS  ";
				} else if ( cvar->GetFlags() & CVAR_RENDERER ) {
					string += S_COLOR_WHITE "RNDR ";
				} else if ( cvar->GetFlags() & CVAR_SOUND ) {
					string += S_COLOR_WHITE "SND  ";
				} else if ( cvar->GetFlags() & CVAR_GUI ) {
					string += S_COLOR_WHITE "GUI  ";
				} else if ( cvar->GetFlags() & CVAR_GAME ) {
					string += S_COLOR_WHITE "GAME ";
				} else if ( cvar->GetFlags() & CVAR_TOOL ) {
					string += S_COLOR_WHITE "TOOL ";
				} else {
					string += S_COLOR_WHITE "     ";
				}
				string += ( cvar->GetFlags() & CVAR_USERINFO ) ?	"UI "	: "   ";
				string += ( cvar->GetFlags() & CVAR_SERVERINFO ) ?	"SI "	: "   ";
				string += ( cvar->GetFlags() & CVAR_STATIC ) ?		"ST "	: "   ";
				string += ( cvar->GetFlags() & CVAR_CHEAT ) ?		"CH "	: "   ";
				string += ( cvar->GetFlags() & CVAR_INIT ) ?		"IN "	: "   ";
				string += ( cvar->GetFlags() & CVAR_ROM ) ?			"RO "	: "   ";
				string += ( cvar->GetFlags() & CVAR_ARCHIVE ) ?		"AR "	: "   ";
				string += ( cvar->GetFlags() & CVAR_MODIFIED ) ?	"MO "	: "   ";
				string += "\n";
				common->Printf( "%s", string.c_str() );
			}
			break;
		}
	}

	common->Printf( "\n%i cvars listed\n\n", cvarList.Num() );
	common->Printf(	"listCvar [search string]          = list cvar values\n"
				"listCvar -help [search string]    = list cvar descriptions\n"
				"listCvar -type [search string]    = list cvar types\n"
				"listCvar -flags [search string]   = list cvar flags\n" );
}

/*
============
idCVarSystemLocal::List_f
============
*/
void idCVarSystemLocal::List_f( const idCmdArgs &args ) {
	ListByFlags( args, CVAR_ALL );
}

/*
============
idCVarSystemLocal::Restart_f
============
*/
void idCVarSystemLocal::Restart_f( const idCmdArgs &args ) {
	int i, hash;
	idInternalCVar *cvar;

	for ( i = 0; i < localCVarSystem.cvars.Num(); i++ ) {
		cvar = localCVarSystem.cvars[i];

		// don't mess with rom values
		if ( cvar->flags & ( CVAR_ROM | CVAR_INIT ) ) {
			continue;
		}

		// throw out any variables the user created
		if ( !( cvar->flags & CVAR_STATIC ) ) {
			hash = localCVarSystem.cvarHash.GenerateKey( cvar->nameString, false );
			localCVarSystem.privateCVars.Remove( cvar );
			delete cvar;
			localCVarSystem.cvars.RemoveIndex( i );
			localCVarSystem.cvarHash.RemoveIndex( hash, i );
			i--;
			continue;
		}

		cvar->Reset();
	}
}

/*
===============================================================================

	idCVarCompletionSnapshot

===============================================================================
*/

/*
============
CVarCompletionSnapshot_Key

Internal cvars live until the cvar system shuts down, and cvar_restart only
frees the ones no code declared, which never have a completion, so a cvar's
address identifies it for as long as a snapshot is kept.
============
*/
static int CVarCompletionSnapshot_Key( const idCVar *cvar ) {
	return static_cast<int>( ( reinterpret_cast<uintptr_t>( cvar ) >> 4 ) & 0x7fffffff );
}

/*
============
idCVarCompletionSnapshot::Capture
============
*/
void idCVarCompletionSnapshot::Capture( void ) {
	Clear();
	captured = true;
	for ( int i = 0; i < localCVarSystem.cvars.Num(); i++ ) {
		const idInternalCVar *cvar = localCVarSystem.cvars[i];
		if ( cvar->valueCompletion == NULL ) {
			continue;
		}
		savedCompletion_t entry;
		entry.cvar = cvar;
		entry.completion = cvar->valueCompletion;
		savedHash.Add( CVarCompletionSnapshot_Key( cvar ), saved.Append( entry ) );
	}
}

/*
============
idCVarCompletionSnapshot::Restore

Reads the callback pointers without calling them, so it is safe after the
binary they point into is gone.
============
*/
int idCVarCompletionSnapshot::Restore( void ) const {
	if ( !captured ) {
		return 0;
	}
	int numChanged = 0;
	for ( int i = 0; i < localCVarSystem.cvars.Num(); i++ ) {
		idInternalCVar *cvar = localCVarSystem.cvars[i];
		argCompletion_t completion = NULL;
		for ( int j = savedHash.First( CVarCompletionSnapshot_Key( cvar ) ); j != -1; j = savedHash.Next( j ) ) {
			if ( saved[j].cvar == cvar ) {
				completion = saved[j].completion;
				break;
			}
		}
		if ( cvar->valueCompletion != completion ) {
			cvar->valueCompletion = completion;
			numChanged++;
		}
	}
	return numChanged;
}

/*
============
idCVarCompletionSnapshot::Clear
============
*/
void idCVarCompletionSnapshot::Clear( void ) {
	saved.Clear();
	savedHash.Free();
	captured = false;
}
