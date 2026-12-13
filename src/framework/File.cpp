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




#include "Unzip.h"

#if defined( _WIN32 )
#include <io.h>
#else
#include <unistd.h>
#endif

#define	MAX_PRINT_MSG		4096

/*
=================
FS_WriteFloatString
=================
*/
static void FS_AppendFloatString( char *buf, int bufSize, int &index, const char *fmt, ... ) {
	va_list argPtr;
	int written;

	if ( index < 0 || index >= bufSize ) {
		common->Error( "FS_WriteFloatString: output overflow" );
	}

	va_start( argPtr, fmt );
	written = idStr::vsnPrintf( buf + index, bufSize - index, fmt, argPtr );
	va_end( argPtr );

	if ( written < 0 ) {
		common->Error( "FS_WriteFloatString: output overflow" );
	}

	index += written;
}

int FS_WriteFloatString( char *buf, int bufSize, const char *fmt, va_list argPtr ) {
	int i;
	unsigned int u;
	double f;
	char *str;
	int index;
	idStr tmp, format;

	if ( buf == NULL || bufSize <= 0 ) {
		common->Error( "FS_WriteFloatString: invalid output buffer" );
	}
	if ( fmt == NULL ) {
		common->Error( "FS_WriteFloatString: invalid format string" );
	}

	index = 0;
	buf[0] = '\0';

	while( *fmt ) {
		switch( *fmt ) {
			case '%':
				format = "";
				format += *fmt++;
				while ( (*fmt >= '0' && *fmt <= '9') ||
						*fmt == '.' || *fmt == '-' || *fmt == '+' || *fmt == '#') {
					format += *fmt++;
				}
				format += *fmt;
				switch( *fmt ) {
					case 'f':
					case 'e':
					case 'E':
					case 'g':
					case 'G':
						f = va_arg( argPtr, double );
						if ( format.Length() <= 2 ) {
							char tmpBuffer[512];

							// high precision floating point number without trailing zeros
							idStr::snPrintf( tmpBuffer, sizeof( tmpBuffer ), "%1.10f", f );
							tmp = tmpBuffer;
							tmp.StripTrailing( '0' );
							tmp.StripTrailing( '.' );
							FS_AppendFloatString( buf, bufSize, index, "%s", tmp.c_str() );
						}
						else {
							FS_AppendFloatString( buf, bufSize, index, format.c_str(), f );
						}
						break;
					case 'd':
					case 'i':
						i = va_arg( argPtr, int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), i );
						break;
					case 'u':
						u = va_arg( argPtr, unsigned int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), u );
						break;
					case 'o':
						u = va_arg( argPtr, unsigned int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), u );
						break;
					case 'x':
						u = va_arg( argPtr, unsigned int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), u );
						break;
					case 'X':
						u = va_arg( argPtr, unsigned int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), u );
						break;
					case 'c':
						i = va_arg( argPtr, int );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), (char) i );
						break;
					case 's':
						str = va_arg( argPtr, char * );
						FS_AppendFloatString( buf, bufSize, index, format.c_str(), str ? str : "" );
						break;
					case '%':
						FS_AppendFloatString( buf, bufSize, index, format.c_str() );
						break;
					default:
						common->Error( "FS_WriteFloatString: invalid format %s", format.c_str() );
						break;
				}
				if ( *fmt == '\0' ) {
					break;
				}
				fmt++;
				break;
			case '\\':
				fmt++;
				if ( *fmt == '\0' ) {
					common->Error( "FS_WriteFloatString: trailing escape character" );
					break;
				}
				switch( *fmt ) {
					case 't':
						FS_AppendFloatString( buf, bufSize, index, "\t" );
						break;
					case 'v':
						FS_AppendFloatString( buf, bufSize, index, "\v" );
						break;
					case 'n':
						FS_AppendFloatString( buf, bufSize, index, "\n" );
						break;
					case '\\':
						FS_AppendFloatString( buf, bufSize, index, "\\" );
						break;
					default:
						common->Error( "FS_WriteFloatString: unknown escape character \'%c\'", *fmt );
						break;
				}
				fmt++;
				break;
			default:
				FS_AppendFloatString( buf, bufSize, index, "%c", *fmt );
				fmt++;
				break;
		}
	}

	return index;
}

/*
=================================================================================

idFile

=================================================================================
*/

/*
=================
idFile::GetName
=================
*/
const char *idFile::GetName( void ) {
	return "";
}

/*
=================
idFile::GetFullPath
=================
*/
const char *idFile::GetFullPath( void ) {
	return "";
}

/*
=================
idFile::Read
=================
*/
int idFile::Read( void *buffer, int len ) {
	common->FatalError( "idFile::Read: cannot read from idFile" );
	return 0;
}

/*
=================
idFile::Write
=================
*/
int idFile::Write( const void *buffer, int len ) {
	common->FatalError( "idFile::Write: cannot write to idFile" );
	return 0;
}

/*
=================
idFile::Length
=================
*/
int idFile::Length( void ) {
	return 0;
}

/*
=================
idFile::Timestamp
=================
*/
ID_TIME_T idFile::Timestamp( void ) {
	return 0;
}

/*
=================
idFile::Tell
=================
*/
int idFile::Tell( void ) {
	return 0;
}

/*
=================
idFile::ForceFlush
=================
*/
void idFile::ForceFlush( void ) {
}

/*
=================
idFile::Flush
=================
*/
void idFile::Flush( void ) {
}

/*
=================
idFile::Sync
=================
*/
bool idFile::Sync( void ) {
	Flush();
	return true;
}

/*
=================
idFile::Seek
=================
*/
int idFile::Seek( long offset, fsOrigin_t origin ) {
	return -1;
}

/*
=================
idFile::Rewind
=================
*/
void idFile::Rewind( void ) {
	Seek( 0, FS_SEEK_SET );
}

/*
=================
idFile::Printf
=================
*/
int idFile::Printf( const char *fmt, ... ) {
	char buf[MAX_PRINT_MSG];
	int length;
	va_list argptr;

	va_start( argptr, fmt );
	length = idStr::vsnPrintf( buf, MAX_PRINT_MSG-1, fmt, argptr );
	va_end( argptr );

	// so notepad formats the lines correctly
  	idStr	work( buf );
 	work.Replace( "\n", "\r\n" );
  
  	return Write( work.c_str(), work.Length() );
}

/*
=================
idFile::VPrintf
=================
*/
int idFile::VPrintf( const char *fmt, va_list args ) {
	char buf[MAX_PRINT_MSG];
	int length;

	length = idStr::vsnPrintf( buf, MAX_PRINT_MSG-1, fmt, args );
	if ( length < 0 ) {
		buf[MAX_PRINT_MSG - 1] = '\0';
		length = idStr::Length( buf );
	}
	return Write( buf, length );
}

/*
=================
idFile::WriteFloatString
=================
*/
int idFile::WriteFloatString( const char *fmt, ... ) {
	char buf[MAX_PRINT_MSG];
	int len;
	va_list argPtr;

	va_start( argPtr, fmt );
	len = FS_WriteFloatString( buf, sizeof( buf ), fmt, argPtr );
	va_end( argPtr );

	return Write( buf, len );
}

/*
 =================
 idFile::ReadInt
 =================
 */
int idFile::ReadInt( int &value ) {
	int result = Read( &value, sizeof( value ) );
	value = LittleLong(value);
	return result;
}

/*
 =================
 idFile::ReadUnsignedInt
 =================
 */
int idFile::ReadUnsignedInt( unsigned int &value ) {
	int result = Read( &value, sizeof( value ) );
	value = LittleLong(value);
	return result;
}

/*
 =================
 idFile::ReadShort
 =================
 */
int idFile::ReadShort( short &value ) {
	int result = Read( &value, sizeof( value ) );
	value = LittleShort(value);
	return result;
}

/*
 =================
 idFile::ReadUnsignedShort
 =================
 */
int idFile::ReadUnsignedShort( unsigned short &value ) {
	int result = Read( &value, sizeof( value ) );
	value = LittleShort(value);
	return result;
}

/*
 =================
 idFile::ReadChar
 =================
 */
int idFile::ReadChar( char &value ) {
	return Read( &value, sizeof( value ) );
}

/*
 =================
 idFile::ReadUnsignedChar
 =================
 */
int idFile::ReadUnsignedChar( unsigned char &value ) {
	return Read( &value, sizeof( value ) );
}

/*
 =================
 idFile::ReadFloat
 =================
 */
int idFile::ReadFloat( float &value ) {
	int result = Read( &value, sizeof( value ) );
	value = LittleFloat(value);
	return result;
}

/*
 =================
 idFile::ReadBool
 =================
 */
int idFile::ReadBool( bool &value ) {
	unsigned char c;
	int result = ReadUnsignedChar( c );
	value = c ? true : false;
	return result;
}

/*
 =================
 idFile::ReadString
 =================
 */
int idFile::ReadString( idStr &string ) {
	int len;
	int result = 0;
	
	if ( ReadInt( len ) != sizeof( len ) || len < 0 ) {
		string.Clear();
		return 0;
	}

	const int fileLength = Length();
	const int fileTell = Tell();
	if ( fileLength > 0 && fileTell >= 0 && len > fileLength - fileTell ) {
		string.Clear();
		return 0;
	}

	if ( len == 0 ) {
		string.Clear();
		return 0;
	}

	// Read large or unknown-length strings in bounded chunks so a crafted
	// header length on a stream without a known Length() (e.g. demo/network
	// streams) cannot force a gigabyte upfront allocation before EOF.
	const int kChunkLimit = 65536;
	if ( len <= kChunkLimit || ( fileLength > 0 && fileTell >= 0 ) ) {
		string.Fill( ' ', len );
		result = Read( &string[ 0 ], len );
		if ( result != len ) {
			string.Clear();
		}
		return result;
	}

	string.Clear();
	byte chunk[kChunkLimit];
	int remaining = len;
	while ( remaining > 0 ) {
		const int toRead = Min( remaining, kChunkLimit );
		const int got = Read( chunk, toRead );
		if ( got != toRead ) {
			string.Clear();
			return result + Max( got, 0 );
		}
		string.Append( reinterpret_cast<const char *>( chunk ), got );
		result += got;
		remaining -= got;
	}
	return result;
}

/*
 =================
 idFile::ReadVec2
 =================
 */
int idFile::ReadVec2( idVec2 &vec ) {
	int result = Read( &vec, sizeof( vec ) );
	LittleRevBytes( &vec, sizeof(float), sizeof(vec)/sizeof(float) );
	return result;
}

/*
 =================
 idFile::ReadVec3
 =================
 */
int idFile::ReadVec3( idVec3 &vec ) {
	int result = Read( &vec, sizeof( vec ) );
	LittleRevBytes( &vec, sizeof(float), sizeof(vec)/sizeof(float) );
	return result;
}

/*
 =================
 idFile::ReadVec4
 =================
 */
int idFile::ReadVec4( idVec4 &vec ) {
	int result = Read( &vec, sizeof( vec ) );
	LittleRevBytes( &vec, sizeof(float), sizeof(vec)/sizeof(float) );
	return result;
}

/*
 =================
 idFile::ReadVec5
 =================
 */
int idFile::ReadVec5(idVec5& vec) {
	int result = Read(&vec, sizeof(vec));
	LittleRevBytes(&vec, sizeof(float), sizeof(vec) / sizeof(float));
	return result;
}

/*
 =================
 idFile::ReadVec6
 =================
 */
int idFile::ReadVec6( idVec6 &vec ) {
	int result = Read( &vec, sizeof( vec ) );
	LittleRevBytes( &vec, sizeof(float), sizeof(vec)/sizeof(float) );
	return result;
}

/*
 =================
 idFile::ReadMat3
 =================
 */
int idFile::ReadMat3( idMat3 &mat ) {
	int result = Read( &mat, sizeof( mat ) );
	LittleRevBytes( &mat, sizeof(float), sizeof(mat)/sizeof(float) );
	return result;
}

/*
 =================
 idFile::WriteInt
 =================
 */
int idFile::WriteInt( const int value ) {
	int v = LittleLong(value);
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteUnsignedInt
 =================
 */
int idFile::WriteUnsignedInt( const unsigned int value ) {
	unsigned int v = LittleLong(value);
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteShort
 =================
 */
int idFile::WriteShort( const short value ) {
	short v = LittleShort(value);
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteUnsignedShort
 =================
 */
int idFile::WriteUnsignedShort( const unsigned short value ) {
	unsigned short v = LittleShort(value);
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteChar
 =================
 */
int idFile::WriteChar( const char value ) {
	return Write( &value, sizeof( value ) );
}

/*
 =================
 idFile::WriteUnsignedChar
 =================
 */
int idFile::WriteUnsignedChar( const unsigned char value ) {
	return Write( &value, sizeof( value ) );
}

/*
 =================
 idFile::WriteFloat
 =================
 */
int idFile::WriteFloat( const float value ) {
	float v = LittleFloat(value);
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteBool
 =================
 */
int idFile::WriteBool( const bool value ) {
	unsigned char c = value;
	return WriteUnsignedChar( c );
}

/*
 =================
 idFile::WriteString
 =================
 */
int idFile::WriteString( const char *value ) {
	int len;

	if ( value == NULL ) {
		value = "";
	}
	
	len = idLib::SizeToInt( strlen( value ), "idFile::WriteString" );
	WriteInt( len );
    return Write( value, len );
}

/*
 =================
 idFile::WriteVec2
 =================
 */
int idFile::WriteVec2( const idVec2 &vec ) {
	idVec2 v = vec;
	LittleRevBytes( &v, sizeof(float), sizeof(v)/sizeof(float) );
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteVec3
 =================
 */
int idFile::WriteVec3( const idVec3 &vec ) {
	idVec3 v = vec;
	LittleRevBytes( &v, sizeof(float), sizeof(v)/sizeof(float) );
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteVec4
 =================
 */
int idFile::WriteVec4( const idVec4 &vec ) {
	idVec4 v = vec;
	LittleRevBytes( &v, sizeof(float), sizeof(v)/sizeof(float) );
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteVec5
 =================
 */
int idFile::WriteVec5(const idVec5& vec) {
	idVec5 v = vec;
	LittleRevBytes(&v, sizeof(float), sizeof(v) / sizeof(float));
	return Write(&v, sizeof(v));
}

/*
 =================
 idFile::WriteVec6
 =================
 */
int idFile::WriteVec6( const idVec6 &vec ) {
	idVec6 v = vec;
	LittleRevBytes( &v, sizeof(float), sizeof(v)/sizeof(float) );
	return Write( &v, sizeof( v ) );
}

/*
 =================
 idFile::WriteMat3
 =================
 */
int idFile::WriteMat3( const idMat3 &mat ) {
	idMat3 v = mat;
	LittleRevBytes(&v, sizeof(float), sizeof(v)/sizeof(float) );
	return Write( &v, sizeof( v ) );
}

/*
=================================================================================

idFile_Memory

=================================================================================
*/


/*
=================
idFile_Memory::idFile_Memory
=================
*/
idFile_Memory::idFile_Memory( void ) {
	name = "*unknown*";
	maxSize = 0;
	fileSize = 0;
	allocated = 0;
	granularity = 16384;

	mode = ( 1 << FS_WRITE );
	filePtr = NULL;
	curPtr = NULL;
}

/*
=================
idFile_Memory::idFile_Memory
=================
*/
idFile_Memory::idFile_Memory( const char *name ) {
	this->name = name;
	maxSize = 0;
	fileSize = 0;
	allocated = 0;
	granularity = 16384;

	mode = ( 1 << FS_WRITE );
	filePtr = NULL;
	curPtr = NULL;
}

/*
=================
idFile_Memory::idFile_Memory
=================
*/
idFile_Memory::idFile_Memory( const char *name, char *data, int length ) {
	this->name = name ? name : "";
	if ( data == NULL || length <= 0 ) {
		data = NULL;
		length = 0;
	}
	maxSize = length;
	fileSize = 0;
	allocated = length;
	granularity = 16384;

	mode = ( 1 << FS_WRITE );
	filePtr = data;
	curPtr = data;
}

/*
=================
idFile_Memory::idFile_Memory
=================
*/
idFile_Memory::idFile_Memory( const char *name, const char *data, int length ) {
	this->name = name ? name : "";
	if ( data == NULL || length < 0 ) {
		data = "";
		length = 0;
	}
	maxSize = 0;
	fileSize = length;
	allocated = 0;
	granularity = 16384;

	mode = ( 1 << FS_READ );
	filePtr = const_cast<char *>(data);
	curPtr = const_cast<char *>(data);
}

/*
=================
idFile_Memory::~idFile_Memory
=================
*/
idFile_Memory::~idFile_Memory( void ) {
	if ( filePtr && allocated > 0 && maxSize == 0 ) {
		Mem_Free( filePtr );
	}
}

/*
=================
idFile_Memory::Read
=================
*/
int idFile_Memory::Read( void *buffer, int len ) {

	if ( !( mode & ( 1 << FS_READ ) ) ) {
		common->FatalError( "idFile_Memory::Read: %s not opened in read mode", name.c_str() );
		return 0;
	}
	if ( len <= 0 || buffer == NULL || curPtr == NULL || filePtr == NULL ) {
		return 0;
	}

	// Bound the count before forming a pointer, including requests near INT_MAX.
	len = Min( len, fileSize - static_cast<int>( curPtr - filePtr ) );
	if ( len <= 0 ) {
		return 0;
	}
	memcpy( buffer, curPtr, len );
	curPtr += len;
	return len;
}

/*
=================
idFile_Memory::Write
=================
*/
int idFile_Memory::Write( const void *buffer, int len ) {

	if ( !( mode & ( 1 << FS_WRITE ) ) ) {
		common->FatalError( "idFile_Memory::Write: %s not opened in write mode", name.c_str() );
		return 0;
	}
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}

	const int curOffset = filePtr != NULL ? static_cast<int>( curPtr - filePtr ) : 0;
	if ( len > idMath::INT_MAX - 1 - curOffset ) {
		common->Error( "idFile_Memory::Write: file size overflow for %s", name.c_str() );
		return 0;
	}
	const int endOffset = curOffset + len;
	const int required = endOffset + 1; // keep room for the trailing terminator
	if ( maxSize != 0 && required > maxSize ) {
		common->Error( "idFile_Memory::Write: exceeded maximum size %d", maxSize );
		return 0;
	}

	// A caller may append or overwrite with a slice of this file's own buffer.
	// Retain its offset across reallocation, and reject slices outside storage.
	int sourceOffset = -1;
	const uintptr_t sourceAddress = reinterpret_cast<uintptr_t>( buffer );
	const uintptr_t dataAddress = reinterpret_cast<uintptr_t>( filePtr );
	if ( filePtr != NULL && sourceAddress >= dataAddress &&
			sourceAddress - dataAddress < static_cast<uintptr_t>( allocated ) ) {
		sourceOffset = static_cast<int>( sourceAddress - dataAddress );
		if ( len > allocated - sourceOffset ) {
			common->Error( "idFile_Memory::Write: source exceeds buffer for %s", name.c_str() );
			return 0;
		}
	}

	if ( required > allocated ) {
		// Geometric growth amortizes repeated small writes. Round only when the
		// padding fits, so the signed file-size limit cannot wrap the allocation.
		int newAllocated = Max( required, allocated + Min( allocated / 2, idMath::INT_MAX - allocated ) );
		const int quantum = Max( 1, granularity );
		const int remainder = newAllocated % quantum;
		if ( remainder != 0 && quantum - remainder <= idMath::INT_MAX - newAllocated ) {
			newAllocated += quantum - remainder;
		}
		char *newPtr = (char *) Mem_Alloc( newAllocated );
		const int copySize = sourceOffset >= 0 ? Max( fileSize, sourceOffset + len ) : fileSize;
		if ( copySize > 0 ) {
			memcpy( newPtr, filePtr, copySize );
		}
		allocated = newAllocated;
		curPtr = newPtr + curOffset;
		if ( filePtr ) {
			Mem_Free( filePtr );
		}
		filePtr = newPtr;
	}
	if ( sourceOffset >= 0 ) {
		memmove( curPtr, filePtr + sourceOffset, len );
	} else {
		memcpy( curPtr, buffer, len );
	}
	curPtr += len;
	fileSize = Max( fileSize, endOffset );
	filePtr[ fileSize ] = 0; // len + 1
	return len;
}

/*
=================
idFile_Memory::Length
=================
*/
int idFile_Memory::Length( void ) {
	return fileSize;
}

/*
=================
idFile_Memory::Timestamp
=================
*/
ID_TIME_T idFile_Memory::Timestamp( void ) {
	return 0;
}

/*
=================
idFile_Memory::Tell
=================
*/
int idFile_Memory::Tell( void ) {
	if ( curPtr == NULL || filePtr == NULL ) {
		return 0;
	}
	return ( curPtr - filePtr );
}

/*
=================
idFile_Memory::ForceFlush
=================
*/
void idFile_Memory::ForceFlush( void ) {
}

/*
=================
idFile_Memory::Flush
=================
*/
void idFile_Memory::Flush( void ) {
}

/*
=================
idFile_Memory::Seek

  returns zero on success and -1 on failure
=================
*/
int idFile_Memory::Seek( long offset, fsOrigin_t origin ) {
	// Validate using bounded integers before forming a pointer. In particular,
	// do not add LONG_MAX or negate LONG_MIN on platforms with 64-bit long.
	long lower, upper;
	int baseOffset;
	switch( origin ) {
		case FS_SEEK_CUR: {
			baseOffset = filePtr != NULL ? static_cast<int>( curPtr - filePtr ) : 0;
			lower = -static_cast<long>( baseOffset );
			upper = fileSize - baseOffset;
			break;
		}
		case FS_SEEK_END: {
			baseOffset = fileSize;
			lower = 0;
			upper = fileSize;
			break;
		}
		case FS_SEEK_SET: {
			baseOffset = 0;
			lower = 0;
			upper = fileSize;
			break;
		}
		default: {
			common->FatalError( "idFile_Memory::Seek: bad origin for %s\n", name.c_str() );
			return -1;
		}
	}
	const bool outOfRange = offset < lower || offset > upper;
	const long clampedOffset = Max( lower, Min( upper, offset ) );
	// Preserve the memory-file convention: positive END offsets seek backward.
	const int target = origin == FS_SEEK_END ? baseOffset - static_cast<int>( clampedOffset ) :
		baseOffset + static_cast<int>( clampedOffset );
	curPtr = filePtr != NULL ? filePtr + target : NULL;
	return outOfRange ? -1 : 0;
}

/*
=================
idFile_Memory::MakeReadOnly
=================
*/
void idFile_Memory::MakeReadOnly( void ) {
	mode = ( 1 << FS_READ );
	Rewind();
}

/*
=================
idFile_Memory::Clear
=================
*/
void idFile_Memory::Clear( bool freeMemory ) {
	fileSize = 0;
	granularity = 16384;
	if ( freeMemory ) {
		if ( allocated > 0 && maxSize == 0 ) {
			Mem_Free( filePtr );
		}
		allocated = 0;
		maxSize = 0;
		filePtr = NULL;
		curPtr = NULL;
	} else {
		curPtr = filePtr;
		if ( filePtr != NULL && ( mode & ( 1 << FS_WRITE ) ) ) {
			filePtr[0] = 0;
		}
	}
}

/*
=================
idFile_Memory::SetData
=================
*/
void idFile_Memory::SetData( const char *data, int length ) {
	if ( data == NULL || length < 0 ) {
		data = "";
		length = 0;
	}
	if ( filePtr != NULL && allocated > 0 && maxSize == 0 ) {
		const uintptr_t sourceAddress = reinterpret_cast<uintptr_t>( data );
		const uintptr_t dataAddress = reinterpret_cast<uintptr_t>( filePtr );
		if ( sourceAddress >= dataAddress && sourceAddress - dataAddress < static_cast<uintptr_t>( allocated ) ) {
			const int sourceOffset = static_cast<int>( sourceAddress - dataAddress );
			if ( length > allocated - sourceOffset ) {
				common->Error( "idFile_Memory::SetData: source exceeds buffer for %s", name.c_str() );
				return;
			}
			// Retain ownership when turning our own buffer (or a slice) read-only.
			memmove( filePtr, data, length );
			fileSize = length;
			curPtr = filePtr;
			mode = ( 1 << FS_READ );
			granularity = 16384;
			return;
		}
		Mem_Free( filePtr );
	}
	maxSize = 0;
	fileSize = length;
	allocated = 0;
	granularity = 16384;

	mode = ( 1 << FS_READ );
	filePtr = const_cast<char *>(data);
	curPtr = const_cast<char *>(data);
}


/*
=================================================================================

idFile_BitMsg

=================================================================================
*/

/*
=================
idFile_BitMsg::idFile_BitMsg
=================
*/
idFile_BitMsg::idFile_BitMsg( idBitMsg &msg ) {
	name = "*unknown*";
	mode = ( 1 << FS_WRITE );
	this->msg = &msg;
}

/*
=================
idFile_BitMsg::idFile_BitMsg
=================
*/
idFile_BitMsg::idFile_BitMsg( const idBitMsg &msg ) {
	name = "*unknown*";
	mode = ( 1 << FS_READ );
	this->msg = const_cast<idBitMsg *>(&msg);
}

/*
=================
idFile_BitMsg::~idFile_BitMsg
=================
*/
idFile_BitMsg::~idFile_BitMsg( void ) {
}

/*
=================
idFile_BitMsg::Read
=================
*/
int idFile_BitMsg::Read( void *buffer, int len ) {

	if ( !( mode & ( 1 << FS_READ ) ) ) {
		common->FatalError( "idFile_BitMsg::Read: %s not opened in read mode", name.c_str() );
		return 0;
	}
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}

	return msg->ReadData( buffer, len );
}

/*
=================
idFile_BitMsg::Write
=================
*/
int idFile_BitMsg::Write( const void *buffer, int len ) {

	if ( !( mode & ( 1 << FS_WRITE ) ) ) {
		common->FatalError( "idFile_Memory::Write: %s not opened in write mode", name.c_str() );
		return 0;
	}
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}

	msg->WriteData( buffer, len );
	return len;
}

/*
=================
idFile_BitMsg::Length
=================
*/
int idFile_BitMsg::Length( void ) {
	return msg->GetSize();
}

/*
=================
idFile_BitMsg::Timestamp
=================
*/
ID_TIME_T idFile_BitMsg::Timestamp( void ) {
	return 0;
}

/*
=================
idFile_BitMsg::Tell
=================
*/
int idFile_BitMsg::Tell( void ) {
	if ( mode & ( 1 << FS_READ ) ) {
		return msg->GetReadCount();
	} else {
		return msg->GetSize();
	}
}

/*
=================
idFile_BitMsg::ForceFlush
=================
*/
void idFile_BitMsg::ForceFlush( void ) {
}

/*
=================
idFile_BitMsg::Flush
=================
*/
void idFile_BitMsg::Flush( void ) {
}

/*
=================
idFile_BitMsg::Seek

  returns zero on success and -1 on failure
=================
*/
int idFile_BitMsg::Seek( long offset, fsOrigin_t origin ) {
	return -1;
}


/*
=================================================================================

idFile_Permanent

=================================================================================
*/

/*
=================
idFile_Permanent::idFile_Permanent
=================
*/
idFile_Permanent::idFile_Permanent( void ) {
	name = "invalid";
	o = NULL;
	mode = 0;
	fileSize = 0;
	handleSync = false;
}

/*
=================
idFile_Permanent::~idFile_Permanent
=================
*/
idFile_Permanent::~idFile_Permanent( void ) {
	if ( o ) {
		fclose( o );
	}
}

/*
=================
idFile_Permanent::Read

Properly handles partial reads
=================
*/
int idFile_Permanent::Read( void *buffer, int len ) {
	int		block, remaining;
	int		read;
	byte *	buf;
	int		tries;
	static const int readChunkBytes = 64 * 1024;

	if ( !(mode & ( 1 << FS_READ ) ) ) {
		common->FatalError( "idFile_Permanent::Read: %s not opened in read mode", name.c_str() );
		return 0;
	}

	if ( !o ) {
		return 0;
	}
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}

	buf = (byte *)buffer;

	remaining = len;
	tries = 0;
	while( remaining ) {
		block = Min( remaining, readChunkBytes );
		read = idLib::SizeToInt( fread( buf, 1, block, o ), "idFile_Permanent::Read" );
		if ( read == 0 ) {
			// we might have been trying to read from a CD, which
			// sometimes returns a 0 read on windows
			if ( !tries ) {
				tries = 1;
			}
			else {
				return len-remaining;
			}
		}

		if ( read == -1 ) {
			common->FatalError( "idFile_Permanent::Read: -1 bytes read from %s", name.c_str() );
		}

		remaining -= read;
		buf += read;
		fileSystem->AddToReadCount( read );
	}

	return len;
}

/*
=================
idFile_Permanent::Write

Properly handles partial writes
=================
*/
int idFile_Permanent::Write( const void *buffer, int len ) {
	int		block, remaining;
	int		written;
	byte *	buf;
	int		tries;

	if ( !( mode & ( 1 << FS_WRITE ) ) ) {
		common->FatalError( "idFile_Permanent::Write: %s not opened in write mode", name.c_str() );
		return 0;
	}

	if ( !o ) {
		return 0;
	}
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}

	buf = (byte *)buffer;

	remaining = len;
	tries = 0;
	while( remaining ) {
		block = remaining;
		written = idLib::SizeToInt( fwrite( buf, 1, block, o ), "idFile_Permanent::Write" );
		if ( written == 0 ) {
			if ( !tries ) {
				tries = 1;
			}
			else {
				common->Printf( "idFile_Permanent::Write: 0 bytes written to %s\n", name.c_str() );
				const long curPos = ftell( o );
				if ( curPos > fileSize ) {
					fileSize = static_cast<int>( curPos );
				}
				return len - remaining;
			}
		}

		if ( written == -1 ) {
			common->Printf( "idFile_Permanent::Write: -1 bytes written to %s\n", name.c_str() );
			const long curPos = ftell( o );
			if ( curPos > fileSize ) {
				fileSize = static_cast<int>( curPos );
			}
			return len - remaining;
		}

		remaining -= written;
		buf += written;
	}
	const long endPos = ftell( o );
	if ( endPos >= 0 ) {
		if ( endPos > fileSize ) {
			fileSize = static_cast<int>( endPos );
		}
	} else {
		fileSize += len;
	}
	if ( handleSync ) {
		fflush( o );
	}
	return len;
}

/*
=================
idFile_Permanent::ForceFlush
=================
*/
void idFile_Permanent::ForceFlush( void ) {
	if ( o != NULL ) {
		setvbuf( o, NULL, _IONBF, 0 );
	}
}

/*
=================
idFile_Permanent::Flush
=================
*/
void idFile_Permanent::Flush( void ) {
	if ( o != NULL ) {
		fflush( o );
	}
}

/*
=================
idFile_Permanent::Sync
=================
*/
bool idFile_Permanent::Sync( void ) {
	if ( o == NULL ) {
		return false;
	}
	if ( fflush( o ) != 0 ) {
		return false;
	}
	if ( !( mode & ( 1 << FS_WRITE ) ) ) {
		return true;
	}
#if defined( _WIN32 )
	return _commit( _fileno( o ) ) == 0;
#else
	return fsync( fileno( o ) ) == 0;
#endif
}

/*
=================
idFile_Permanent::Tell
=================
*/
int idFile_Permanent::Tell( void ) {
	if ( o == NULL ) {
		return -1;
	}
	return ftell( o );
}

/*
================
idFile_Permanent::Length
================
*/
int idFile_Permanent::Length( void ) {
	return fileSize;
}

/*
================
idFile_Permanent::Timestamp
================
*/
ID_TIME_T idFile_Permanent::Timestamp( void ) {
	if ( o == NULL ) {
		return 0;
	}
	return Sys_FileTimeStamp( o );
}

/*
=================
idFile_Permanent::Seek

  returns zero on success and -1 on failure
=================
*/
int idFile_Permanent::Seek( long offset, fsOrigin_t origin ) {
	int _origin;

	if ( o == NULL ) {
		return -1;
	}

	switch( origin ) {
		case FS_SEEK_CUR: {
			_origin = SEEK_CUR;
			break;
		}
		case FS_SEEK_END: {
			_origin = SEEK_END;
			break;
		}
		case FS_SEEK_SET: {
			_origin = SEEK_SET;
			break;
		}
		default: {
			_origin = SEEK_CUR;
			common->FatalError( "idFile_Permanent::Seek: bad origin for %s\n", name.c_str() );
			break;
		}
	}

	return fseek( o, offset, _origin );
}


/*
=================================================================================

idFile_InZip

=================================================================================
*/

/*
=================
idFile_InZip::idFile_InZip
=================
*/
idFile_InZip::idFile_InZip( void ) {
	name = "invalid";
	zipFilePos = 0;
	fileSize = 0;
	containerChecksum = 0;
	contentCrc = 0;
	memset( &z, 0, sizeof( z ) );
	seekCache = NULL;
	seekCacheFilled = 0;
	seekCachePos = 0;
}

/*
=================
idFile_InZip::~idFile_InZip
=================
*/
idFile_InZip::~idFile_InZip( void ) {
	Mem_Free( seekCache );
	unzCloseCurrentFile( z );
	unzClose( z );
}

/*
=================
idFile_InZip::Read

Properly handles partial reads
=================
*/
int idFile_InZip::Read( void *buffer, int len ) {
	static const int readChunkBytes = 512 * 1024;
	if ( len <= 0 || buffer == NULL ) {
		return 0;
	}
	byte *buf = static_cast<byte *>( buffer );
	int totalRead = 0;

	if ( seekCache != NULL ) {
		const int want = Min( len, fileSize - seekCachePos );
		if ( want <= 0 ) {
			return 0;
		}
		FillSeekCache( seekCachePos + want );
		const int got = Min( want, seekCacheFilled - seekCachePos );
		if ( got <= 0 ) {
			return -1;
		}
		memcpy( buf, seekCache + seekCachePos, got );
		seekCachePos += got;
		fileSystem->AddToReadCount( got );
		return got;
	}

	while ( totalRead < len ) {
		const int block = Min( len - totalRead, readChunkBytes );
		const int l = unzReadCurrentFile( z, buf + totalRead, block );

		if ( l <= 0 ) {
			// Preserve error behavior for the first failed read.
			if ( totalRead == 0 ) {
				return l;
			}
			break;
		}

		totalRead += l;
		fileSystem->AddToReadCount( l );

		if ( l < block ) {
			break;
		}
	}

	return totalRead;
}

/*
=================
idFile_InZip::Write
=================
*/
int idFile_InZip::Write( const void *buffer, int len ) {
	common->FatalError( "idFile_InZip::Write: cannot write to the zipped file %s", name.c_str() );
	return 0;
}

/*
=================
idFile_InZip::ForceFlush
=================
*/
void idFile_InZip::ForceFlush( void ) {
	common->FatalError( "idFile_InZip::ForceFlush: cannot flush the zipped file %s", name.c_str() );
}

/*
=================
idFile_InZip::Flush
=================
*/
void idFile_InZip::Flush( void ) {
	common->FatalError( "idFile_InZip::Flush: cannot flush the zipped file %s", name.c_str() );
}

/*
=================
idFile_InZip::Tell
=================
*/
int idFile_InZip::Tell( void ) {
	if ( seekCache != NULL ) {
		return seekCachePos;
	}
	return static_cast<int>( unztell64( z ) );
}

/*
================
idFile_InZip::Length
================
*/
int idFile_InZip::Length( void ) {
	return fileSize;
}

/*
================
idFile_InZip::Timestamp
================
*/
ID_TIME_T idFile_InZip::Timestamp( void ) {
	return 0;
}

/*
================
idFile_InZip::ContentStamp

Matches the length-only ReadFile probe, which answers from the same
central-directory entry without opening the member.
================
*/
ID_TIME_T idFile_InZip::ContentStamp( void ) {
	return FS_PakMemberContentStamp( contentCrc, fileSize );
}

/*
================
idFile_InZip::IsMemoryMapped

A member reopened from a mapped pack reads the mapping and holds no OS file
handle. With fs_mmapPacks 0, on a 32-bit build, or when the mapping failed,
it holds its own handle on the pack until it is closed.
================
*/
bool idFile_InZip::IsMemoryMapped( void ) const {
	return z != NULL && unzIsMemoryMapped( z );
}

#define ZIP_SEEK_BUF_SIZE	(1<<15)
#define ZIP_SEEK_CACHE_MAX_BYTES	( 32 << 20 )
#define ZIP_SEEK_CACHE_STEP_BYTES	( 64 << 10 )

/*
=================
idFile_InZip::BeginSeekCache

A deflated member can only be read forward, so a seek used to reopen it
and inflate everything up to the target again. A wave file's chunk scan
and a model's chunk reader seek back and forth, which inflated most of
the file twice or more. From the first seek on, a member that fits keeps
what it inflates and serves reads and seeks from memory.
=================
*/
bool idFile_InZip::BeginSeekCache( void ) {
	if ( seekCache != NULL ) {
		return true;
	}
	if ( fileSize <= 0 || fileSize > ZIP_SEEK_CACHE_MAX_BYTES ) {
		return false;
	}
	byte *cache = static_cast<byte *>( Mem_Alloc( fileSize ) );
	if ( cache == NULL ) {
		return false;
	}
	if ( unzSetCurrentFileInfoPosition( z, zipFilePos ) != UNZ_OK ||
		unzOpenCurrentFile( z ) != UNZ_OK ) {
		Mem_Free( cache );
		return false;
	}
	seekCache = cache;
	seekCacheFilled = 0;
	seekCachePos = 0;
	return true;
}

/*
=================
idFile_InZip::FillSeekCache

Inflates on into the cache until it holds [0, end). Small reads round up to
a step so a chunk reader does not call into the inflater for every field.
=================
*/
bool idFile_InZip::FillSeekCache( int end ) {
	end = Min( fileSize, Max( end, Min( seekCacheFilled + ZIP_SEEK_CACHE_STEP_BYTES, fileSize ) ) );
	while ( seekCacheFilled < end ) {
		const int block = Min( end - seekCacheFilled, ZIP_SEEK_CACHE_STEP_BYTES );
		const int l = unzReadCurrentFile( z, seekCache + seekCacheFilled, block );
		if ( l <= 0 ) {
			return false;
		}
		seekCacheFilled += l;
		if ( l == ZIP_SEEK_CACHE_STEP_BYTES ) {
			common->LoadingCheckpoint();
		}
	}
	return true;
}

/*
=================
idFile_InZip::Seek

  returns zero on success and -1 on failure
=================
*/
int idFile_InZip::Seek( long offset, fsOrigin_t origin ) {
	int res, i;
	char *buf;

	long target;
	switch( origin ) {
		case FS_SEEK_CUR: {
			const int cur = Tell();
			target = cur >= 0 ? static_cast<long>( cur ) + offset : -1;
			break;
		}
		case FS_SEEK_SET: target = offset; break;
		case FS_SEEK_END: target = fileSize - offset; break;
		default: target = -1; break;
	}
	if ( seekCache != NULL ) {
		if ( target < 0 || target > fileSize ) {
			return -1;
		}
		seekCachePos = static_cast<int>( target );
		return 0;
	}
	if ( target >= 0 && target <= fileSize ) {
		if ( target == static_cast<long>( unztell64( z ) ) ) {
			return 0;
		}
		if ( BeginSeekCache() ) {
			seekCachePos = static_cast<int>( target );
			return 0;
		}
	}

	switch( origin ) {
		case FS_SEEK_END: {
			offset = fileSize - offset;
			if ( offset < 0 ) {
				return -1;
			}
		}
		case FS_SEEK_SET: {
			// set the file position in the zip file (also sets the current file info)
			if ( unzSetCurrentFileInfoPosition( z, zipFilePos ) != UNZ_OK ||
				unzOpenCurrentFile( z ) != UNZ_OK ) {
				return -1;
			}
			if ( offset < 0 ) {
				return -1;
			}
			if ( offset <= 0 ) {
				return 0;
			}
		}
		case FS_SEEK_CUR: {
			if ( offset < 0 || offset > fileSize ) {
				return -1;
			}
			buf = (char *) _alloca16( ZIP_SEEK_BUF_SIZE );
			for ( i = 0; i < ( offset - ZIP_SEEK_BUF_SIZE ); i += ZIP_SEEK_BUF_SIZE ) {
				res = unzReadCurrentFile( z, buf, ZIP_SEEK_BUF_SIZE );
				if ( res < ZIP_SEEK_BUF_SIZE ) {
					return -1;
				}
				// A seek inflates everything before the target again, which
				// for a model's later chunks is most of a large file.
				common->LoadingCheckpoint();
			}
			const int tailRead = unzReadCurrentFile( z, buf, static_cast<unsigned>( offset - i ) );
			if ( tailRead < 0 ) {
				return -1;
			}
			res = i + tailRead;
			return ( res == offset ) ? 0 : -1;
		}
		default: {
			common->FatalError( "idFile_InZip::Seek: bad origin for %s\n", name.c_str() );
			break;
		}
	}
	return -1;
}
