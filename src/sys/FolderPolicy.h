/*
===========================================================================

openQ4 user folder and capture path policy helpers.
Copyright (C) 2026 DarkMatter Productions

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __FOLDER_POLICY_H__
#define __FOLDER_POLICY_H__

#include <cstddef>

namespace openq4 {
namespace folder_policy {

inline size_t StringLength( const char *s ) {
	if ( s == NULL ) {
		return 0;
	}
	size_t n = 0;
	while ( s[n] != '\0' ) {
		++n;
	}
	return n;
}

inline bool AppendChar( char *out, const size_t outSize, size_t &pos, const char c ) {
	if ( out == NULL || pos + 1u >= outSize ) {
		return false;
	}
	out[pos++] = c;
	out[pos] = '\0';
	return true;
}

inline bool AppendCString( char *out, const size_t outSize, size_t &pos, const char *s ) {
	if ( s == NULL ) {
		return true;
	}
	for ( ; *s != '\0'; ++s ) {
		if ( !AppendChar( out, outSize, pos, *s ) ) {
			return false;
		}
	}
	return true;
}

inline bool AppendUnsignedPadded( char *out, const size_t outSize, size_t &pos, const int value, const int minDigits ) {
	unsigned int v = value < 0 ? 0u : static_cast<unsigned int>( value );
	char rev[16];
	int count = 0;
	do {
		rev[count++] = static_cast<char>( '0' + ( v % 10u ) );
		v /= 10u;
	} while ( v > 0u && count < 16 );
	while ( count < minDigits && count < 16 ) {
		rev[count++] = '0';
	}
	while ( count > 0 ) {
		if ( !AppendChar( out, outSize, pos, rev[--count] ) ) {
			return false;
		}
	}
	return true;
}

// Bounded OS path limit matching idURLPolicy so no platform launcher or path
// parser performs unbounded scans.
static const size_t MAX_OS_PATH_BYTES = 4096;

enum class CapturePathMode {
	System = 0,		// OS Pictures/Videos folder (or portable user/<kind>, or savepath under explicit CLI fs_savepath)
	SavePath,		// <fs_savepath>/<gamedir>/screenshots or videos
	Custom,			// User-chosen absolute OS directory
	Invalid			// Rejected configuration value; callers fall back safely to SavePath
};

inline char ASCIILower( const char c ) {
	return ( c >= 'A' && c <= 'Z' ) ? static_cast<char>( c + ( 'a' - 'A' ) ) : c;
}

inline bool ASCIIEqualsIgnoreCase( const char *a, const char *b ) {
	if ( a == NULL || b == NULL ) {
		return false;
	}
	while ( *a != '\0' && *b != '\0' ) {
		if ( ASCIILower( *a ) != ASCIILower( *b ) ) {
			return false;
		}
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

inline bool IsASCIIAlpha( const char c ) {
	return ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' );
}

inline bool IsASCIIAlphaNumeric( const char c ) {
	return IsASCIIAlpha( c ) || ( c >= '0' && c <= '9' );
}

inline bool IsWindowsReservedStem( const char *begin, const char *end ) {
	if ( begin == NULL || end == NULL || end <= begin ) {
		return false;
	}
	// Trim at the first dot, matching Windows device-name rules ("CON.txt").
	const char *dot = begin;
	while ( dot != end && *dot != '.' ) {
		++dot;
	}
	const size_t len = static_cast<size_t>( dot - begin );
	if ( len < 3 || len > 4 ) {
		return false;
	}
	char lowered[5] = {};
	for ( size_t i = 0; i < len; ++i ) {
		lowered[i] = ASCIILower( begin[i] );
	}
	if ( len == 3 ) {
		return ASCIIEqualsIgnoreCase( lowered, "con" ) ||
			ASCIIEqualsIgnoreCase( lowered, "prn" ) ||
			ASCIIEqualsIgnoreCase( lowered, "aux" ) ||
			ASCIIEqualsIgnoreCase( lowered, "nul" );
	}
	if ( ( ( lowered[0] == 'c' && lowered[1] == 'o' && lowered[2] == 'm' ) ||
		   ( lowered[0] == 'l' && lowered[1] == 'p' && lowered[2] == 't' ) ) &&
		lowered[3] >= '1' && lowered[3] <= '9' ) {
		return true;
	}
	return false;
}

inline bool IsInvalidWindowsPathChar( const char c ) {
	switch ( c ) {
		case '<':
		case '>':
		case ':':
		case '"':
		case '|':
		case '?':
		case '*':
			return true;
		default:
			return false;
	}
}

// Fail-closed validation for an absolute OS path (directory or file) before it
// is passed to a file manager opener or used as a custom capture destination.
inline bool IsSafeAbsoluteNativeOSPath( const char *path, const bool windowsPlatform ) {
	if ( path == NULL || path[0] == '\0' ) {
		return false;
	}

	size_t length = 0;
	while ( length < MAX_OS_PATH_BYTES && path[length] != '\0' ) {
		const unsigned char ch = static_cast<unsigned char>( path[length] );
		if ( ch < 0x20u || ch == 0x7Fu ) {
			return false;
		}
		++length;
	}
	if ( length == 0 || length >= MAX_OS_PATH_BYTES ) {
		return false;
	}

	size_t scanOffset = 0;
	if ( windowsPlatform ) {
		const bool drivePath = length >= 3 && IsASCIIAlpha( path[0] ) && path[1] == ':' &&
			( path[2] == '\\' || path[2] == '/' );
		const bool uncPath = length >= 5 &&
			( ( path[0] == '\\' && path[1] == '\\' ) || ( path[0] == '/' && path[1] == '/' ) );
		if ( drivePath ) {
			scanOffset = 3;
		} else if ( uncPath ) {
			// Reject Win32 device namespace prefixes (\\.\ or \\?\) and require \\server\share.
			if ( path[2] == '.' || path[2] == '?' || path[2] == '\\' || path[2] == '/' ) {
				return false;
			}
			size_t sep = 2;
			while ( sep < length && path[sep] != '\\' && path[sep] != '/' ) {
				if ( IsInvalidWindowsPathChar( path[sep] ) ) {
					return false;
				}
				++sep;
			}
			if ( sep == 2 || sep + 1 >= length ) {
				return false;
			}
			size_t shareEnd = sep + 1;
			while ( shareEnd < length && path[shareEnd] != '\\' && path[shareEnd] != '/' ) {
				if ( IsInvalidWindowsPathChar( path[shareEnd] ) ) {
					return false;
				}
				++shareEnd;
			}
			if ( shareEnd == sep + 1 ) {
				return false;
			}
			scanOffset = shareEnd;
			if ( scanOffset < length ) {
				++scanOffset;
			}
		} else {
			return false;
		}
	} else {
		if ( path[0] != '/' ) {
			return false;
		}
		// Reject URL schemes or accidental UNC-like double leading slash on POSIX.
		if ( length >= 2 && path[1] == '/' ) {
			return false;
		}
		scanOffset = 1;
	}

	const char *cursor = path + scanOffset;
	const char *const end = path + length;
	while ( cursor < end ) {
		// Skip consecutive separators only if trailing (allow trailing slash on dirs).
		if ( *cursor == '/' || ( windowsPlatform && *cursor == '\\' ) ) {
			++cursor;
			if ( cursor == end ) {
				break;
			}
			// Reject embedded empty segments ("//").
			return false;
		}
		const char *segStart = cursor;
		while ( cursor < end && *cursor != '/' && !( windowsPlatform && *cursor == '\\' ) ) {
			if ( windowsPlatform && IsInvalidWindowsPathChar( *cursor ) ) {
				return false;
			}
			++cursor;
		}
		const size_t segLen = static_cast<size_t>( cursor - segStart );
		if ( segLen == 0 ) {
			return false;
		}
		if ( ( segLen == 1 && segStart[0] == '.' ) ||
			( segLen == 2 && segStart[0] == '.' && segStart[1] == '.' ) ) {
			return false;
		}
		if ( windowsPlatform ) {
			if ( segStart[segLen - 1] == ' ' || segStart[segLen - 1] == '.' ) {
				return false;
			}
			if ( IsWindowsReservedStem( segStart, cursor ) ) {
				return false;
			}
		}
		if ( cursor < end ) {
			++cursor;
		}
	}

	return true;
}

inline bool IsSafeAbsoluteOSPath( const char *path ) {
#if defined( _WIN32 ) || defined( WIN32 )
	return IsSafeAbsoluteNativeOSPath( path, true );
#else
	return IsSafeAbsoluteNativeOSPath( path, false );
#endif
}

inline CapturePathMode ParseCapturePathMode( const char *value, const bool windowsPlatform ) {
	if ( value == NULL ) {
		return CapturePathMode::System;
	}
	// Trim leading/trailing ASCII spaces.
	while ( *value == ' ' || *value == '\t' ) {
		++value;
	}
	size_t len = StringLength( value );
	while ( len > 0 && ( value[len - 1] == ' ' || value[len - 1] == '\t' ) ) {
		--len;
	}
	if ( len == 0 ) {
		return CapturePathMode::System;
	}
	if ( len >= MAX_OS_PATH_BYTES ) {
		return CapturePathMode::Invalid;
	}
	char trimmed[MAX_OS_PATH_BYTES];
	for ( size_t i = 0; i < len; ++i ) {
		trimmed[i] = value[i];
	}
	trimmed[len] = '\0';

	if ( ASCIIEqualsIgnoreCase( trimmed, "system" ) || ASCIIEqualsIgnoreCase( trimmed, "auto" ) ) {
		return CapturePathMode::System;
	}
	if ( ASCIIEqualsIgnoreCase( trimmed, "savepath" ) ) {
		return CapturePathMode::SavePath;
	}
	if ( IsSafeAbsoluteNativeOSPath( trimmed, windowsPlatform ) ) {
		return CapturePathMode::Custom;
	}
	return CapturePathMode::Invalid;
}

inline CapturePathMode ParseCapturePathMode( const char *value ) {
#if defined( _WIN32 ) || defined( WIN32 )
	return ParseCapturePathMode( value, true );
#else
	return ParseCapturePathMode( value, false );
#endif
}

// Returns true when candidate equals root or lies strictly beneath root, after
// normalizing separators and stripping trailing slashes.
inline bool IsPathWithinRoot( const char *candidate, const char *root, const bool caseInsensitive ) {
	if ( candidate == NULL || root == NULL || candidate[0] == '\0' || root[0] == '\0' ) {
		return false;
	}
	size_t candLen = StringLength( candidate );
	size_t rootLen = StringLength( root );
	while ( candLen > 1 && ( candidate[candLen - 1] == '/' || candidate[candLen - 1] == '\\' ) ) {
		if ( candLen == 3 && candidate[1] == ':' ) {
			break;
		}
		--candLen;
	}
	while ( rootLen > 1 && ( root[rootLen - 1] == '/' || root[rootLen - 1] == '\\' ) ) {
		if ( rootLen == 3 && root[1] == ':' ) {
			break;
		}
		--rootLen;
	}
	if ( candLen < rootLen ) {
		return false;
	}
	for ( size_t i = 0; i < rootLen; ++i ) {
		char a = candidate[i] == '\\' ? '/' : candidate[i];
		char b = root[i] == '\\' ? '/' : root[i];
		if ( caseInsensitive ) {
			a = ASCIILower( a );
			b = ASCIILower( b );
		}
		if ( a != b ) {
			return false;
		}
	}
	if ( candLen == rootLen ) {
		return true;
	}
	if ( rootLen > 0 && ( root[rootLen - 1] == '/' || root[rootLen - 1] == '\\' ) ) {
		return true;
	}
	return candidate[rootLen] == '/' || candidate[rootLen] == '\\';
}

inline bool AppendNativePath( const char *base, const char *leaf, const bool windowsPlatform, char *out, const size_t outSize ) {
	if ( base == NULL || base[0] == '\0' || leaf == NULL || leaf[0] == '\0' || out == NULL || outSize == 0 ) {
		if ( out != NULL && outSize > 0 ) {
			out[0] = '\0';
		}
		return false;
	}
	const char sep = windowsPlatform ? '\\' : '/';
	size_t baseLen = StringLength( base );
	while ( baseLen > 1 && ( base[baseLen - 1] == '/' || base[baseLen - 1] == '\\' ) ) {
		if ( windowsPlatform && baseLen == 3 && base[1] == ':' ) {
			break;
		}
		--baseLen;
	}
	const char *leafStart = leaf;
	while ( *leafStart == '/' || *leafStart == '\\' ) {
		++leafStart;
	}
	const size_t leafLen = StringLength( leafStart );
	if ( leafLen == 0 ) {
		out[0] = '\0';
		return false;
	}
	const bool baseEndsWithSep = baseLen > 0 && ( base[baseLen - 1] == '/' || base[baseLen - 1] == '\\' );
	const size_t total = baseLen + ( baseEndsWithSep ? 0u : 1u ) + leafLen;
	if ( total + 1u > outSize ) {
		out[0] = '\0';
		return false;
	}
	for ( size_t i = 0; i < baseLen; ++i ) {
		const char ch = base[i];
		out[i] = ( ch == '/' || ch == '\\' ) ? sep : ch;
	}
	size_t pos = baseLen;
	if ( !baseEndsWithSep ) {
		out[pos++] = sep;
	}
	for ( size_t i = 0; i < leafLen; ++i ) {
		const char ch = leafStart[i];
		out[pos++] = ( ch == '/' || ch == '\\' ) ? sep : ch;
	}
	out[pos] = '\0';
	return true;
}

// Extracts a clean filename segment from a map path ("maps/game/airdefense1.map"
// -> "airdefense1") or mod/campaign identifier.
inline bool SanitizeCaptureSegment( const char *raw, char *out, const size_t outSize ) {
	if ( out == NULL || outSize == 0 ) {
		return false;
	}
	out[0] = '\0';
	if ( raw == NULL || raw[0] == '\0' ) {
		return false;
	}

	// Take the last path component so "maps/game/airdefense1.map" -> "airdefense1.map".
	const char *lastSlash = raw;
	for ( const char *p = raw; *p != '\0'; ++p ) {
		if ( *p == '/' || *p == '\\' ) {
			lastSlash = p + 1;
		}
	}

	// Strip a trailing ".map" (or any extension) if present.
	const char *end = lastSlash + StringLength( lastSlash );
	const char *dot = end;
	for ( const char *p = end; p > lastSlash; --p ) {
		if ( *( p - 1 ) == '.' ) {
			dot = p - 1;
			break;
		}
	}
	if ( dot > lastSlash ) {
		end = dot;
	}

	size_t outPos = 0;
	bool lastWasSep = false;
	const size_t maxChars = ( outSize - 1u ) < 48u ? ( outSize - 1u ) : 48u;
	for ( const char *p = lastSlash; p < end && outPos < maxChars; ++p ) {
		const char c = *p;
		if ( IsASCIIAlphaNumeric( c ) ) {
			out[outPos++] = ASCIILower( c );
			lastWasSep = false;
		} else if ( ( c == '_' || c == '-' || c == ' ' ) && outPos > 0 && !lastWasSep ) {
			out[outPos++] = ( c == '-' ) ? '-' : '_';
			lastWasSep = true;
		}
	}
	while ( outPos > 0 && ( out[outPos - 1] == '_' || out[outPos - 1] == '-' ) ) {
		--outPos;
	}
	out[outPos] = '\0';
	if ( outPos == 0 || IsWindowsReservedStem( out, out + outPos ) ) {
		out[0] = '\0';
		return false;
	}
	return true;
}

// Formats a human-readable timestamped capture filename such as:
//   "airdefense1_20261211-143015.png"
//   "awakening_m01_20261211-143015.png"
//   "menu_20261211-143015_2.png"
inline bool FormatCaptureFilename(
	const char *prefix,
	const char *mapName,
	const int year,
	const int month,
	const int day,
	const int hour,
	const int minute,
	const int second,
	const int collisionIndex,
	const char *extension,
	char *out,
	const size_t outSize ) {
	if ( out == NULL || outSize == 0 || extension == NULL || extension[0] == '\0' ) {
		if ( out != NULL && outSize > 0 ) {
			out[0] = '\0';
		}
		return false;
	}
	const char *ext = extension[0] == '.' ? ( extension + 1 ) : extension;
	if ( ext[0] == '\0' ) {
		out[0] = '\0';
		return false;
	}

	char cleanPrefix[64] = {};
	char cleanMap[64] = {};
	const bool hasPrefix = SanitizeCaptureSegment( prefix, cleanPrefix, sizeof( cleanPrefix ) );
	const bool hasMap = SanitizeCaptureSegment( mapName, cleanMap, sizeof( cleanMap ) );

	size_t pos = 0;
	out[0] = '\0';
	bool ok = true;
	if ( hasPrefix && hasMap ) {
		ok = AppendCString( out, outSize, pos, cleanPrefix ) &&
			AppendChar( out, outSize, pos, '_' ) &&
			AppendCString( out, outSize, pos, cleanMap );
	} else if ( hasMap ) {
		ok = AppendCString( out, outSize, pos, cleanMap );
	} else if ( hasPrefix ) {
		ok = AppendCString( out, outSize, pos, cleanPrefix ) &&
			AppendCString( out, outSize, pos, "_menu" );
	} else {
		ok = AppendCString( out, outSize, pos, "openq4" );
	}

	ok = ok &&
		AppendChar( out, outSize, pos, '_' ) &&
		AppendUnsignedPadded( out, outSize, pos, year, 4 ) &&
		AppendUnsignedPadded( out, outSize, pos, month, 2 ) &&
		AppendUnsignedPadded( out, outSize, pos, day, 2 ) &&
		AppendChar( out, outSize, pos, '-' ) &&
		AppendUnsignedPadded( out, outSize, pos, hour, 2 ) &&
		AppendUnsignedPadded( out, outSize, pos, minute, 2 ) &&
		AppendUnsignedPadded( out, outSize, pos, second, 2 );

	if ( ok && collisionIndex > 1 ) {
		ok = AppendChar( out, outSize, pos, '_' ) &&
			AppendUnsignedPadded( out, outSize, pos, collisionIndex, 1 );
	}

	ok = ok &&
		AppendChar( out, outSize, pos, '.' ) &&
		AppendCString( out, outSize, pos, ext );

	if ( !ok ) {
		out[0] = '\0';
		return false;
	}
	return true;
}

} // namespace folder_policy
} // namespace openq4

#endif /* !__FOLDER_POLICY_H__ */
