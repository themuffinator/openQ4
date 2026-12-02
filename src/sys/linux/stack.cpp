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
#include "../../idlib/precompiled.h"

/*
==================
Sys_ShutdownSymbols
==================
*/
void Sys_ShutdownSymbols( void ) {
}

#ifdef ID_BT_STUB

/*
==================
Sys_GetCallStack
==================
*/
void Sys_GetCallStack( address_t *callStack, const int callStackSize ) {
	for ( int i = 0; i < callStackSize; i++ ) {
		callStack[i] = 0;
	}
}

/*
==================
Sys_GetCallStackStr
==================
*/
const char * Sys_GetCallStackStr( const address_t *callStack, const int callStackSize ) {
	return "";
}

/*
==================
Sys_GetCallStackStr
==================
*/
const char * Sys_GetCallStackCurStr( int depth ) {
	return "";
}

/*
==================
Sys_GetCallStackCurAddressStr
==================
*/
const char *	Sys_GetCallStackCurAddressStr( int depth ) {
	return "";
}

#else

#include <execinfo.h>

/*
==================
Sys_GetCallStack
==================
*/
void Sys_GetCallStack( address_t *callStack, const int callStackSize ) {
	if ( callStack == NULL || callStackSize <= 0 ) {
		return;
	}
	int i = backtrace( (void **)callStack, callStackSize );
	if ( i < 0 ) {
		i = 0;
	}
	while ( i < callStackSize ) {
		callStack[i++] = 0;
	}
}

/*
==================
Sys_GetCallStackStr
==================
*/
const char *	Sys_GetCallStackStr( const address_t *callStack, int callStackSize ) {
	static char string[MAX_STRING_CHARS*2];
	char **strings;
	int i;

	string[ 0 ] = '\0';
	if ( callStack == NULL || callStackSize <= 0 ) {
		return string;
	}
	strings = backtrace_symbols( (void **)callStack, callStackSize );
	if ( strings == NULL ) {
		return string;
	}
	size_t used = 0;
	for ( i = 0; i < callStackSize && used + 1 < sizeof( string ); i++ ) {
		const char *line = strings[ i ] != NULL ? strings[ i ] : "<unknown>";
		const int written = idStr::snPrintf( string + used, static_cast<int>( sizeof( string ) - used ), "%s\n", line );
		if ( written <= 0 ) {
			break;
		}
		used += static_cast<size_t>( written );
		if ( used >= sizeof( string ) ) {
			used = sizeof( string ) - 1;
			break;
		}
	}
	free( strings );
	return string;
}


/*
==================
Sys_GetCallStackStr
==================
*/
const char * Sys_GetCallStackCurStr( int depth ) {
	address_t array[ 32 ];
	const int clampedDepth = depth < 0 ? 0 : ( depth > 32 ? 32 : depth );
	if ( clampedDepth == 0 ) {
		return "";
	}

	const int size = backtrace( (void **)array, clampedDepth );
	if ( size <= 0 ) {
		return "";
	}
	return Sys_GetCallStackStr( array, size );
}

/*
==================
Sys_GetCallStackCurAddressStr
==================
*/
const char * Sys_GetCallStackCurAddressStr( int depth ) {
	return Sys_GetCallStackCurStr( depth );
}

#endif
