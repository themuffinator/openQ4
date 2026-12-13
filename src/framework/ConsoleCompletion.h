// Copyright (C) 2026 DarkMatter Productions
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef __CONSOLE_COMPLETION_H__
#define __CONSOLE_COMPLETION_H__

#include <cstddef>
#include <cstdint>
#include <cstring>

/*
===============================================================================

	Console completion matching, tokenization, ranking and presentation rules.

	Argument completion offers whole command lines, such as "com_maxfps 120",
	and the console popup keeps the argument under the cursor from each. These
	rules decide how command lines split into segments and tokens, which lines
	survive the typed text, how the popup stores, sorts and ranks survivors
	(both prefix and fuzzy), how completions are formatted for insertion, and
	what inline ghost text or match highlights to draw.

	They use no idlib types, so tools/tests/native/ConsoleCompletionTest.cpp
	drives this exact production code directly.

===============================================================================
*/

namespace oq4completion {

// Prefix matches the popup keeps. Candidates reach the popup only after the
// typed text has narrowed them, so the cap bites only on huge argument domains
// such as <0,60000>. Sized with comfortable headroom above the largest single
// first-letter name group (r* is ~850+ names and growing), and pinned by
// tools/tests/console_completion_contract.py.
constexpr int MAX_MATCHES = 2048;

// Fuzzy suggestions are ranked best first, so a short list is enough.
constexpr int MAX_FUZZY_MATCHES = 64;

// Upper bound on line length mirrored from idEditField's MAX_EDIT_LINE for
// fixed stack scratch buffers inside pure helpers.
constexpr int MAX_COMPLETION_LINE = 256;

// Maximum visible characters for CVar values in completion popup rows before
// truncating with an ellipsis so a long path CVar cannot swallow the card.
constexpr int MAX_POPUP_VALUE_CHARS = 36;

// ASCII case folding, as idStr::Icmp and idStr::Icmpn apply it.
inline int FoldCase( int ch ) {
	ch &= 0xff;
	return ( ch >= 'A' && ch <= 'Z' ) ? ch + ( 'a' - 'A' ) : ch;
}

inline bool IsAsciiSpace( int ch ) {
	return static_cast<unsigned char>( ch ) <= ' ';
}

inline bool IsAsciiAlphaNum( int ch ) {
	const unsigned char c = static_cast<unsigned char>( ch );
	return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' );
}

inline bool IsAsciiLower( int ch ) {
	const unsigned char c = static_cast<unsigned char>( ch );
	return c >= 'a' && c <= 'z';
}

inline bool IsAsciiUpper( int ch ) {
	const unsigned char c = static_cast<unsigned char>( ch );
	return c >= 'A' && c <= 'Z';
}

inline bool IsWordBoundary( const char *text, int index ) {
	if ( text == nullptr || index <= 0 ) {
		return true;
	}
	const unsigned char prev = static_cast<unsigned char>( text[index - 1] );
	const unsigned char curr = static_cast<unsigned char>( text[index] );
	if ( !IsAsciiAlphaNum( prev ) ) {
		return true;
	}
	// camelCase boundary: "show|Tris", "render|Api", "dev|Map".
	if ( IsAsciiLower( prev ) && IsAsciiUpper( curr ) ) {
		return true;
	}
	// Acronym-to-word boundary: "GL|Tier", "VK|Device", "FPS|Limit".
	if ( IsAsciiUpper( prev ) && IsAsciiUpper( curr ) && text[index + 1] != '\0' && IsAsciiLower( text[index + 1] ) ) {
		return true;
	}
	return false;
}

/*
====================
FindCommandSegment

Finds the [segmentStart, segmentEnd) slice of `buffer` containing `cursor`,
splitting only on unquoted ';' (matching idCmdSystemLocal::ExecuteCommandBuffer).
====================
*/
inline void FindCommandSegment( const char *buffer, int len, int cursor, int &segmentStart, int &segmentEnd ) {
	if ( buffer == nullptr || len <= 0 ) {
		segmentStart = 0;
		segmentEnd = 0;
		return;
	}
	if ( cursor < 0 ) {
		cursor = 0;
	} else if ( cursor > len ) {
		cursor = len;
	}

	segmentStart = 0;
	segmentEnd = len;
	bool inQuotes = false;

	for ( int i = 0; i < len; ++i ) {
		if ( buffer[i] == '"' ) {
			inQuotes = !inQuotes;
			continue;
		}
		if ( !inQuotes && buffer[i] == ';' ) {
			if ( i < cursor ) {
				segmentStart = i + 1;
			} else {
				segmentEnd = i;
				break;
			}
		}
	}
}

/*
====================
FindLastCommandSegment

Returns a pointer into `cmd` right after the last unquoted ';', or `cmd` if
there is none.
====================
*/
inline const char *FindLastCommandSegment( const char *cmd ) {
	if ( cmd == nullptr ) {
		return "";
	}
	const char *segmentStart = cmd;
	bool inQuotes = false;
	for ( const char *scan = cmd; *scan != '\0'; ++scan ) {
		if ( *scan == '"' ) {
			inQuotes = !inQuotes;
		} else if ( !inQuotes && *scan == ';' ) {
			segmentStart = scan + 1;
		}
	}
	return segmentStart;
}

/*
====================
ReplacementRange

Describes the token under the cursor inside a single command segment:
  offset / length         - byte range in the full edit buffer to replace
                            (includes outer quotes if quoted, excludes a
                            leading '/' or '\' on the command token)
  tokenStart / tokenLength - byte range of the unquoted / unprefixed text used
                            for matching (excludes outer quotes and leading '*')
  argIndex                - 0-based whitespace/quote token index in the segment
  firstArg                - argIndex == 0
  quoted                  - token began with '"'
  wildcard                - token began with '*' followed by >= 2 characters
====================
*/
struct ReplacementRange {
	int		offset = 0;
	int		length = 0;
	int		argIndex = 0;
	int		tokenStart = 0;
	int		tokenLength = 0;
	bool	firstArg = true;
	bool	quoted = false;
	bool	wildcard = false;
};

/*
====================
ResolveReplacementRange

Tokenizes `fullSegment` using command-line whitespace and quote rules rather
than the C-expression script lexer, so hyphenated values ("gl-module"),
negative numbers ("-1"), paths with digits ("1v1-arena"), and quoted values
("\"Team DM\"") stay single tokens.
====================
*/
inline void ResolveReplacementRange( const char *fullSegment, int fullLen, int relativeCursor, int segmentStart, ReplacementRange &out ) {
	out = ReplacementRange{};
	if ( fullSegment == nullptr || fullLen <= 0 ) {
		out.offset = segmentStart;
		out.tokenStart = segmentStart;
		return;
	}

	if ( relativeCursor < 0 ) {
		relativeCursor = 0;
	} else if ( relativeCursor > fullLen ) {
		relativeCursor = fullLen;
	}

	out.offset = segmentStart + relativeCursor;
	out.tokenStart = segmentStart + relativeCursor;

	int pos = 0;
	int argIndex = 0;

	while ( pos < fullLen ) {
		while ( pos < fullLen && IsAsciiSpace( fullSegment[pos] ) ) {
			++pos;
		}
		if ( pos >= fullLen ) {
			break;
		}

		const int rawStart = pos;
		bool quoted = false;
		int innerStart = pos;
		int innerEnd = pos;

		if ( fullSegment[pos] == '"' ) {
			quoted = true;
			++pos;
			innerStart = pos;
			while ( pos < fullLen && fullSegment[pos] != '"' ) {
				++pos;
			}
			innerEnd = pos;
			if ( pos < fullLen && fullSegment[pos] == '"' ) {
				++pos;
			}
		} else {
			while ( pos < fullLen && !IsAsciiSpace( fullSegment[pos] ) ) {
				if ( fullSegment[pos] == '"' ) {
					++pos;
					while ( pos < fullLen && fullSegment[pos] != '"' ) {
						++pos;
					}
					if ( pos < fullLen && fullSegment[pos] == '"' ) {
						++pos;
					}
				} else {
					++pos;
				}
			}
			innerEnd = pos;
		}

		const int rawEnd = pos;

		if ( relativeCursor <= rawStart ) {
			out.offset = segmentStart + relativeCursor;
			out.length = 0;
			out.argIndex = argIndex;
			out.firstArg = ( argIndex == 0 );
			out.tokenStart = out.offset;
			out.tokenLength = 0;
			return;
		}

		if ( relativeCursor > rawEnd ) {
			++argIndex;
			continue;
		}

		out.offset = segmentStart + rawStart;
		out.length = rawEnd - rawStart;
		out.argIndex = argIndex;
		out.firstArg = ( argIndex == 0 );
		out.quoted = quoted;
		out.tokenStart = segmentStart + innerStart;
		out.tokenLength = innerEnd - innerStart;

		if ( out.firstArg && !quoted && out.length > 0 ) {
			const char firstChar = fullSegment[rawStart];
			if ( firstChar == '\\' || firstChar == '/' ) {
				++out.offset;
				--out.length;
				++out.tokenStart;
				--out.tokenLength;
			}
		}

		// Explicit substring search with "*needle" when at least 2 search
		// characters follow '*'. Bare "*" stays literal (e.g. "bind *").
		if ( !quoted && out.tokenLength >= 3 && fullSegment[out.tokenStart - segmentStart] == '*' ) {
			out.wildcard = true;
			++out.tokenStart;
			--out.tokenLength;
		}
		return;
	}

	out.offset = segmentStart + relativeCursor;
	out.length = 0;
	out.argIndex = argIndex;
	out.firstArg = ( argIndex == 0 );
	out.tokenStart = out.offset;
	out.tokenLength = 0;
}

/*
====================
CountSegmentTokens

Counts whitespace/quote tokens in `segment` and reports whether `segment` ends
with unquoted whitespace (meaning a new argument position has begun).
====================
*/
inline int CountSegmentTokens( const char *segment, bool *outTrailingSpace = nullptr ) {
	if ( outTrailingSpace != nullptr ) {
		*outTrailingSpace = false;
	}
	if ( segment == nullptr || segment[0] == '\0' ) {
		return 0;
	}

	int count = 0;
	int pos = 0;
	bool inQuotes = false;
	bool sawTrailingSpace = false;

	while ( segment[pos] != '\0' ) {
		while ( segment[pos] != '\0' && IsAsciiSpace( segment[pos] ) ) {
			sawTrailingSpace = true;
			++pos;
		}
		if ( segment[pos] == '\0' ) {
			break;
		}

		sawTrailingSpace = false;
		++count;
		if ( segment[pos] == '"' ) {
			inQuotes = true;
			++pos;
			while ( segment[pos] != '\0' && segment[pos] != '"' ) {
				++pos;
			}
			if ( segment[pos] == '"' ) {
				inQuotes = false;
				++pos;
			}
		} else {
			while ( segment[pos] != '\0' && !IsAsciiSpace( segment[pos] ) ) {
				if ( segment[pos] == '"' ) {
					inQuotes = !inQuotes;
					++pos;
					while ( segment[pos] != '\0' && segment[pos] != '"' ) {
						++pos;
					}
					if ( segment[pos] == '"' ) {
						inQuotes = !inQuotes;
						++pos;
					}
				} else {
					++pos;
				}
			}
		}
	}

	if ( outTrailingSpace != nullptr ) {
		*outTrailingSpace = ( count > 0 && !inQuotes && sawTrailingSpace );
	}
	return count;
}

/*
====================
ExtractCandidateToken

Extracts token `argIndex` from a completion candidate line (such as
"com_maxfps 120", "r_renderApi gl-module", "si_gameType Team DM", or
"mapEdit open game/airdefense1.map") using whitespace/quote rules rather than
the script lexer. When `wholeRemainder` is true (single-value CVar completion),
everything from `argIndex` through the last non-whitespace character is kept as
one value so multi-word values like "Team DM" and "Arena One Flag CTF" stay
intact.
====================
*/
inline bool ExtractCandidateToken( const char *candidateLine, int argIndex, bool wholeRemainder, char *token, std::size_t tokenSize ) {
	if ( token != nullptr && tokenSize > 0 ) {
		token[0] = '\0';
	}
	if ( candidateLine == nullptr || candidateLine[0] == '\0' || token == nullptr || tokenSize <= 1 ) {
		return false;
	}

	const char *p = candidateLine;
	int currentArg = 0;

	while ( *p != '\0' ) {
		while ( *p != '\0' && IsAsciiSpace( *p ) ) {
			++p;
		}
		if ( *p == '\0' ) {
			break;
		}

		if ( currentArg == argIndex ) {
			const char *start = p;
			const char *end = p;

			if ( wholeRemainder ) {
				while ( *end != '\0' ) {
					++end;
				}
				while ( end > start && IsAsciiSpace( *( end - 1 ) ) ) {
					--end;
				}
				if ( end - start >= 2 && *start == '"' && *( end - 1 ) == '"' ) {
					++start;
					--end;
				}
			} else if ( *start == '"' ) {
				++start;
				end = start;
				while ( *end != '\0' && *end != '"' ) {
					++end;
				}
			} else {
				while ( *end != '\0' && !IsAsciiSpace( *end ) ) {
					++end;
				}
			}

			if ( argIndex == 0 && start < end && ( *start == '\\' || *start == '/' ) ) {
				++start;
			}
			if ( end <= start ) {
				return false;
			}

			std::size_t copyLen = static_cast<std::size_t>( end - start );
			if ( copyLen >= tokenSize ) {
				copyLen = tokenSize - 1;
			}
			std::memcpy( token, start, copyLen );
			token[copyLen] = '\0';
			return copyLen > 0;
		}

		// Skip this token.
		if ( *p == '"' ) {
			++p;
			while ( *p != '\0' && *p != '"' ) {
				++p;
			}
			if ( *p == '"' ) {
				++p;
			}
		} else {
			while ( *p != '\0' && !IsAsciiSpace( *p ) ) {
				++p;
			}
		}
		++currentArg;
	}

	return false;
}

/*
====================
SkipCommandToken

Returns what follows token 0 of `segment`, the command name, under the
whitespace/quote rules ExtractCandidateToken uses: " 60" for "com_maxf 60",
" " for "com_maxf " and "" for "com_maxf".
====================
*/
inline const char *SkipCommandToken( const char *segment ) {
	if ( segment == nullptr ) {
		return "";
	}
	const char *p = segment;
	while ( *p != '\0' && IsAsciiSpace( *p ) ) {
		++p;
	}
	if ( *p == '"' ) {
		++p;
		while ( *p != '\0' && *p != '"' ) {
			++p;
		}
		if ( *p == '"' ) {
			++p;
		}
	} else {
		while ( *p != '\0' && !IsAsciiSpace( *p ) ) {
			++p;
		}
	}
	return p;
}

/*
====================
BuildArgumentLinePrefix

Writes the text every argument candidate line has to start with, given the
command segment up to the cursor with any leading '/' already removed.

Candidate lines are "<command> <value>" with one space between, so each run of
whitespace collapses to a single space. A trailing run is kept as one space
because it means the next argument has begun: "com_maxfps " keeps every value.
Double quotes are stripped so quoted user input such as `si_gameType "Team`
still matches unquoted producer streams ("si_gameType Team DM"). Everything
else is copied verbatim so hyphenated values ("gl-module") stay intact.
====================
*/
inline void BuildArgumentLinePrefix( const char *segment, char *out, std::size_t outSize ) {
	std::size_t length = 0;
	bool pendingSpace = false;

	if ( out == nullptr || outSize == 0 ) {
		return;
	}

	for ( const char *scan = ( segment != nullptr ) ? segment : ""; *scan != '\0'; ++scan ) {
		if ( *scan == '"' ) {
			continue;
		}
		if ( IsAsciiSpace( *scan ) ) {
			pendingSpace = ( length > 0 );
			continue;
		}
		if ( length + ( pendingSpace ? 2 : 1 ) >= outSize ) {
			break;
		}
		if ( pendingSpace ) {
			out[length++] = ' ';
			pendingSpace = false;
		}
		out[length++] = *scan;
	}
	if ( pendingSpace && length + 1 < outSize ) {
		out[length++] = ' ';
	}
	out[length] = '\0';
}

// True for a token that reads as a number: an optional sign, an optional
// leading point, then a digit. "5000", "-1", ".5" and "1e3" all qualify.
inline bool LooksNumeric( const char *token ) {
	if ( token == nullptr ) {
		return false;
	}
	if ( *token == '+' || *token == '-' ) {
		++token;
	}
	if ( *token == '.' ) {
		++token;
	}
	return *token >= '0' && *token <= '9';
}

/*
====================
AllowsFuzzyFallback

Whether a token that no candidate starts with may be offered fuzzy suggestions
instead. Names may: com_maxpfs is a slip for com_maxfps, and a misspelled map
or decl argument is the same kind of slip. Numeric argument values and numeric
CVar domains may not: 5000 and 500 are one edit apart and a factor of ten
apart, and running edit-distance across <0,60000> on a non-numeric typo stalls
the frame while producing no useful suggestion.
====================
*/
inline bool AllowsFuzzyFallback( int argIndex, const char *token ) {
	if ( token == nullptr || token[0] == '\0' || token[1] == '\0' ) {
		return false;
	}
	return argIndex <= 0 || !LooksNumeric( token );
}

inline bool AllowsFuzzyFallback( int argIndex, const char *token, bool numericDomain ) {
	if ( argIndex > 0 && numericDomain ) {
		return false;
	}
	return AllowsFuzzyFallback( argIndex, token );
}

/*
====================
IsDirectoryCandidate / ShouldAppendSpaceAfterCompletion / FormatCompletionInsertion
====================
*/
inline bool IsDirectoryCandidate( const char *candidate ) {
	if ( candidate == nullptr || candidate[0] == '\0' ) {
		return false;
	}
	const std::size_t len = std::strlen( candidate );
	return candidate[len - 1] == '/' || candidate[len - 1] == '\\';
}

inline bool CandidateNeedsQuotes( const char *candidate ) {
	if ( candidate == nullptr ) {
		return false;
	}
	for ( const char *p = candidate; *p != '\0'; ++p ) {
		if ( IsAsciiSpace( *p ) || *p == ';' ) {
			return true;
		}
	}
	return false;
}

inline int FormatCompletionInsertion( const char *candidate, bool forceQuotes, char *out, std::size_t outSize ) {
	if ( out == nullptr || outSize == 0 ) {
		return 0;
	}
	if ( candidate == nullptr || candidate[0] == '\0' ) {
		out[0] = '\0';
		return 0;
	}

	const bool quote = forceQuotes || CandidateNeedsQuotes( candidate );
	std::size_t pos = 0;

	if ( quote && pos + 1 < outSize ) {
		out[pos++] = '"';
	}
	const std::size_t reserveEnd = quote ? 1 : 0;
	for ( const char *p = candidate; *p != '\0' && pos + 1 + reserveEnd < outSize; ++p ) {
		out[pos++] = *p;
	}
	if ( quote && pos + 1 < outSize ) {
		out[pos++] = '"';
	}
	out[pos] = '\0';
	return static_cast<int>( pos );
}

inline bool ShouldAppendSpaceAfterCompletion( const char *candidate, char nextChar ) {
	if ( candidate == nullptr || candidate[0] == '\0' ) {
		return false;
	}
	if ( IsDirectoryCandidate( candidate ) ) {
		return false;
	}
	if ( nextChar != '\0' && ( IsAsciiSpace( nextChar ) || nextChar == ';' ) ) {
		return false;
	}
	return true;
}

/*
====================
ParseStrictInteger

Parses a canonical base-10 integer (optional leading '-', digits only, no
leading zeros except "0") for natural numeric sorting of completion lists.
====================
*/
inline bool ParseStrictInteger( const char *text, long long &outValue ) {
	if ( text == nullptr || text[0] == '\0' ) {
		return false;
	}
	const char *p = text;
	bool negative = false;
	if ( *p == '-' ) {
		negative = true;
		++p;
	}
	if ( *p < '0' || *p > '9' ) {
		return false;
	}
	if ( *p == '0' && p[1] != '\0' ) {
		return false;
	}
	unsigned long long acc = 0;
	int digits = 0;
	while ( *p != '\0' ) {
		if ( *p < '0' || *p > '9' || digits >= 18 ) {
			return false;
		}
		acc = acc * 10u + static_cast<unsigned long long>( *p - '0' );
		++digits;
		++p;
	}
	outValue = negative ? -static_cast<long long>( acc ) : static_cast<long long>( acc );
	return true;
}

/*
====================
CompareCandidates

Natural ordering for prefix completion lists:
  1. Directory entries (trailing '/') sort before files.
  2. Canonical integers sort before other entries, and numerically among
     themselves (-1, 0, 2, 4, 8, 16; 6, 60, 61, 600) instead of ASCII
     lexicographically (0, 16, 2, 4, 8).
  3. Everything else sorts case-insensitively by FoldCase, then by byte.
The order is total, as qsort requires: a mixed list sorts as "2", "10", "1x"
whatever order it was gathered in, where comparing integers numerically and
everything else as text would cycle ("2" < "10" < "1x" < "2").
====================
*/
inline int CompareCandidates( const char *a, const char *b ) {
	if ( a == nullptr ) {
		a = "";
	}
	if ( b == nullptr ) {
		b = "";
	}

	const bool aDir = IsDirectoryCandidate( a );
	const bool bDir = IsDirectoryCandidate( b );
	if ( aDir != bDir ) {
		return aDir ? -1 : 1;
	}

	long long aInt = 0;
	long long bInt = 0;
	const bool aIsInt = ParseStrictInteger( a, aInt );
	const bool bIsInt = ParseStrictInteger( b, bInt );
	if ( aIsInt != bIsInt ) {
		return aIsInt ? -1 : 1;
	}
	if ( aIsInt && aInt != bInt ) {
		return ( aInt < bInt ) ? -1 : 1;
	}

	const unsigned char *pa = reinterpret_cast<const unsigned char *>( a );
	const unsigned char *pb = reinterpret_cast<const unsigned char *>( b );
	while ( *pa != '\0' && *pb != '\0' ) {
		const int ca = FoldCase( *pa );
		const int cb = FoldCase( *pb );
		if ( ca != cb ) {
			return ca - cb;
		}
		++pa;
		++pb;
	}
	if ( *pa != *pb ) {
		return ( *pa == '\0' ) ? -1 : 1;
	}
	pa = reinterpret_cast<const unsigned char *>( a );
	pb = reinterpret_cast<const unsigned char *>( b );
	while ( *pa != '\0' && *pa == *pb ) {
		++pa;
		++pb;
	}
	return static_cast<int>( *pa ) - static_cast<int>( *pb );
}

/*
====================
ComputeCommonPrefix

Writes the case-insensitive longest common prefix of `entries[0..count-1]`
using the spelling of `entries[0]`.
====================
*/
template<std::size_t Width>
inline int ComputeCommonPrefix( const char ( *entries )[Width], int count, char *out, std::size_t outSize ) {
	if ( out == nullptr || outSize == 0 ) {
		return 0;
	}
	out[0] = '\0';
	if ( entries == nullptr || count <= 0 ) {
		return 0;
	}

	std::size_t prefixLen = std::strlen( entries[0] );
	if ( prefixLen >= outSize ) {
		prefixLen = outSize - 1;
	}

	for ( int i = 1; i < count && prefixLen > 0; ++i ) {
		std::size_t j = 0;
		while ( j < prefixLen && entries[i][j] != '\0' &&
			FoldCase( entries[0][j] ) == FoldCase( entries[i][j] ) ) {
			++j;
		}
		prefixLen = j;
	}

	std::memcpy( out, entries[0], prefixLen );
	out[prefixLen] = '\0';
	return static_cast<int>( prefixLen );
}

/*
====================
ComputeGhostSuffix

Returns the inline ghost text to display immediately after the caret when the
cursor sits at the end of the edit line with an active completion highlight.
====================
*/
inline int ComputeGhostSuffix( const char *typedToken, const char *selectedMatch, bool cursorAtLineEnd,
	bool hasSelection, bool wrappedInQuotes, char *out, std::size_t outSize ) {
	if ( out == nullptr || outSize == 0 ) {
		return 0;
	}
	out[0] = '\0';

	if ( !cursorAtLineEnd || hasSelection || selectedMatch == nullptr || selectedMatch[0] == '\0' ) {
		return 0;
	}
	if ( typedToken == nullptr ) {
		typedToken = "";
	}

	const std::size_t typedLen = std::strlen( typedToken );
	const std::size_t matchLen = std::strlen( selectedMatch );
	if ( typedLen >= matchLen ) {
		return 0;
	}

	for ( std::size_t i = 0; i < typedLen; ++i ) {
		if ( FoldCase( typedToken[i] ) != FoldCase( selectedMatch[i] ) ) {
			return 0;
		}
	}

	const bool needsQuotes = CandidateNeedsQuotes( selectedMatch );
	if ( needsQuotes && !wrappedInQuotes && typedLen > 0 ) {
		// Inserting quotes would also wrap before the already-typed text.
		return 0;
	}

	std::size_t pos = 0;
	if ( needsQuotes && !wrappedInQuotes && typedLen == 0 ) {
		if ( pos + 1 < outSize ) {
			out[pos++] = '"';
		}
	}
	const std::size_t reserveClose = ( needsQuotes || wrappedInQuotes ) ? 1 : 0;
	for ( std::size_t i = typedLen; i < matchLen && pos + 1 + reserveClose < outSize; ++i ) {
		out[pos++] = selectedMatch[i];
	}
	if ( ( needsQuotes || wrappedInQuotes ) && pos + 1 < outSize ) {
		out[pos++] = '"';
	}
	out[pos] = '\0';
	return static_cast<int>( pos );
}

/*
====================
Fuzzy scoring & match highlighting

Ranking categories (lower is better):
  0: Exact prefix match (reached in explicit "*needle" wildcard mode)
  1: Word-boundary / camelCase substring match ("fps" -> "com_showFPS", "tris" -> "r_showTris")
  2: Non-boundary substring match ("xfp" -> "com_maxfps")
  3: Tight word-boundary / acronym subsequence ("cmf" -> "com_maxfps", "rst" -> "r_showTris")
  4: Boundary-anchored Damerau-Levenshtein typo ("com_maxpfs" -> "com_maxfps", "r_showtir" -> "r_showTris")
  5: Looser bounded subsequence
  6: Non-boundary Damerau-Levenshtein typo
====================
*/
struct FuzzyScore {
	int	category = 99;
	int	primary = 0;
	int	secondary = 0;
	int	tertiary = 0;
	int	highlightStart = 0;
	int	highlightLength = 0;
};

inline bool FindSubstringMatch( const char *match, const char *needle, int &outPos, bool &outBoundary ) {
	const int needleLen = static_cast<int>( std::strlen( needle ) );
	int bestPos = -1;
	bool bestBoundary = false;

	if ( needleLen < 1 ) {
		return false;
	}

	for ( int i = 0; match[i] != '\0'; ++i ) {
		int k = 0;
		while ( k < needleLen && match[i + k] != '\0' &&
			FoldCase( match[i + k] ) == FoldCase( needle[k] ) ) {
			++k;
		}
		if ( k < needleLen ) {
			continue;
		}

		const bool boundary = IsWordBoundary( match, i );
		if ( bestPos < 0 || ( boundary && !bestBoundary ) || ( boundary == bestBoundary && i < bestPos ) ) {
			bestPos = i;
			bestBoundary = boundary;
			if ( bestPos == 0 ) {
				break;
			}
		}
	}

	if ( bestPos < 0 ) {
		return false;
	}
	outPos = bestPos;
	outBoundary = bestBoundary;
	return true;
}

inline bool FindSubsequenceMatch( const char *match, const char *needle, int &outStart, int &outEnd,
	int &outGapScore, bool &outBoundaryAligned ) {
	const int needleLen = static_cast<int>( std::strlen( needle ) );
	const int matchLen = static_cast<int>( std::strlen( match ) );
	if ( needleLen < 2 || matchLen < needleLen ) {
		return false;
	}

	// Pass 1: every non-contiguous jump must land on a word/camelCase boundary
	// (matches "r_tris" -> "r_showTris", "rst" -> "r_showTris", "r_api" -> "r_renderApi").
	auto runPass = [&]( bool requireBoundaryJumps ) -> bool {
		int start = -1;
		int prev = -1;
		int gapScore = 0;
		int ni = 0;

		for ( int i = 0; i < matchLen && ni < needleLen; ++i ) {
			if ( FoldCase( match[i] ) != FoldCase( needle[ni] ) ) {
				continue;
			}
			const bool contiguous = ( prev >= 0 && i == prev + 1 );
			const bool atBoundary = IsWordBoundary( match, i );
			if ( requireBoundaryJumps && !contiguous && !atBoundary ) {
				continue;
			}
			if ( start < 0 ) {
				start = i;
			}
			if ( prev >= 0 ) {
				gapScore += ( i - prev - 1 );
			}
			prev = i;
			++ni;
		}

		if ( ni != needleLen ) {
			return false;
		}
		outStart = start;
		outEnd = prev + 1;
		outGapScore = gapScore;
		outBoundaryAligned = requireBoundaryJumps;
		return true;
	};

	if ( runPass( true ) ) {
		return true;
	}
	return runPass( false );
}

inline int MaxFuzzyEditDistance( int needleLen ) {
	if ( needleLen <= 3 ) {
		return 1;
	}
	if ( needleLen <= 6 ) {
		return 2;
	}
	return 3;
}

/*
====================
FindSemiGlobalEditDistance

Single-pass semi-global optimal string alignment (Damerau-Levenshtein) with an
O(M + N) ASCII character-mask lower-bound filter. Computes the best edit
distance between `needle` and any contiguous slice of `match` in O(N * M).
====================
*/
inline int FindSemiGlobalEditDistance( const char *match, const char *needle, int maxDistance,
	int &outStart, int &outEnd, bool &outBoundary ) {
	const int needleLen = static_cast<int>( std::strlen( needle ) );
	const int matchLen = static_cast<int>( std::strlen( match ) );

	if ( needleLen < 3 || matchLen < 1 || needleLen > MAX_COMPLETION_LINE || matchLen > MAX_COMPLETION_LINE ) {
		return -1;
	}

	// Fast ASCII presence lower bound: every folded needle character missing
	// from `match` requires at least one deletion or substitution.
	std::uint64_t maskLo = 0;
	std::uint64_t maskHi = 0;
	for ( int j = 0; j < matchLen; ++j ) {
		const unsigned int ch = static_cast<unsigned int>( FoldCase( match[j] ) );
		if ( ch < 64u ) {
			maskLo |= ( std::uint64_t( 1 ) << ch );
		} else if ( ch < 128u ) {
			maskHi |= ( std::uint64_t( 1 ) << ( ch - 64u ) );
		}
	}
	int missing = 0;
	for ( int i = 0; i < needleLen; ++i ) {
		const unsigned int ch = static_cast<unsigned int>( FoldCase( needle[i] ) );
		bool present = true;
		if ( ch < 64u ) {
			present = ( maskLo & ( std::uint64_t( 1 ) << ch ) ) != 0;
		} else if ( ch < 128u ) {
			present = ( maskHi & ( std::uint64_t( 1 ) << ( ch - 64u ) ) ) != 0;
		}
		if ( !present && ++missing > maxDistance ) {
			return -1;
		}
	}

	int prevPrev[MAX_COMPLETION_LINE + 1];
	int prev[MAX_COMPLETION_LINE + 1];
	int curr[MAX_COMPLETION_LINE + 1];
	int prevPrevStart[MAX_COMPLETION_LINE + 1];
	int prevStart[MAX_COMPLETION_LINE + 1];
	int currStart[MAX_COMPLETION_LINE + 1];

	for ( int j = 0; j <= matchLen; ++j ) {
		prevPrev[j] = 0;
		prev[j] = 0;
		prevPrevStart[j] = j;
		prevStart[j] = j;
	}

	auto betterStart = [&]( int candidateStart, int bestStart ) {
		const bool candB = IsWordBoundary( match, candidateStart );
		const bool bestB = IsWordBoundary( match, bestStart );
		if ( candB != bestB ) {
			return candB;
		}
		return candidateStart < bestStart;
	};

	for ( int i = 1; i <= needleLen; ++i ) {
		const int ni = FoldCase( needle[i - 1] );
		const int niPrev = ( i > 1 ) ? FoldCase( needle[i - 2] ) : 0;

		curr[0] = i;
		currStart[0] = 0;
		int rowMin = i;

		for ( int j = 1; j <= matchLen; ++j ) {
			const int mj = FoldCase( match[j - 1] );
			const int subCost = ( ni == mj ) ? 0 : 1;

			// Substitution / exact match
			int best = prev[j - 1] + subCost;
			int bestS = prevStart[j - 1];

			// Deletion from needle
			const int delCost = prev[j] + 1;
			if ( delCost < best || ( delCost == best && betterStart( prevStart[j], bestS ) ) ) {
				best = delCost;
				bestS = prevStart[j];
			}

			// Insertion into needle
			const int insCost = curr[j - 1] + 1;
			if ( insCost < best || ( insCost == best && betterStart( currStart[j - 1], bestS ) ) ) {
				best = insCost;
				bestS = currStart[j - 1];
			}

			// Adjacent transposition (Damerau-Levenshtein)
			if ( i > 1 && j > 1 && ni == FoldCase( match[j - 2] ) && niPrev == mj ) {
				const int transCost = prevPrev[j - 2] + 1;
				if ( transCost < best || ( transCost == best && betterStart( prevPrevStart[j - 2], bestS ) ) ) {
					best = transCost;
					bestS = prevPrevStart[j - 2];
				}
			}

			curr[j] = best;
			currStart[j] = bestS;
			if ( best < rowMin ) {
				rowMin = best;
			}
		}

		if ( rowMin > maxDistance ) {
			return -1;
		}

		const std::size_t rowBytes = static_cast<std::size_t>( matchLen + 1 ) * sizeof( int );
		std::memcpy( prevPrev, prev, rowBytes );
		std::memcpy( prev, curr, rowBytes );
		std::memcpy( prevPrevStart, prevStart, rowBytes );
		std::memcpy( prevStart, currStart, rowBytes );
	}

	int bestDist = maxDistance + 1;
	int bestStart = -1;
	int bestEnd = 0;
	bool bestBoundary = false;

	for ( int j = 1; j <= matchLen; ++j ) {
		const int dist = prev[j];
		if ( dist > maxDistance ) {
			continue;
		}
		const int start = prevStart[j];
		if ( j <= start ) {
			continue;
		}
		const bool boundary = IsWordBoundary( match, start );
		if ( dist < bestDist ||
			( dist == bestDist && boundary && !bestBoundary ) ||
			( dist == bestDist && boundary == bestBoundary && start < bestStart ) ) {
			bestDist = dist;
			bestStart = start;
			bestEnd = j;
			bestBoundary = boundary;
		}
	}

	if ( bestDist > maxDistance || bestStart < 0 ) {
		return -1;
	}
	outStart = bestStart;
	outEnd = bestEnd;
	outBoundary = bestBoundary;
	return bestDist;
}

inline bool ScoreFuzzyCandidate( const char *match, const char *needle, FuzzyScore &out ) {
	if ( match == nullptr || match[0] == '\0' || needle == nullptr || needle[0] == '\0' ) {
		return false;
	}

	const int needleLen = static_cast<int>( std::strlen( needle ) );
	const int matchLen = static_cast<int>( std::strlen( match ) );
	out = FuzzyScore{};
	out.secondary = matchLen;

	int pos = 0;
	bool boundary = false;
	if ( FindSubstringMatch( match, needle, pos, boundary ) ) {
		if ( pos == 0 ) {
			out.category = 0;
		} else {
			out.category = boundary ? 1 : 2;
		}
		out.primary = pos;
		out.tertiary = pos;
		out.highlightStart = pos;
		out.highlightLength = needleLen;
		return true;
	}

	int subStart = 0;
	int subEnd = 0;
	int gapScore = 0;
	bool boundaryAligned = false;
	const bool hasSubseq = FindSubsequenceMatch( match, needle, subStart, subEnd, gapScore, boundaryAligned );

	if ( hasSubseq && boundaryAligned ) {
		out.category = 3;
		out.primary = gapScore;
		out.tertiary = subStart;
		out.highlightStart = subStart;
		out.highlightLength = subEnd - subStart;
		return true;
	}

	const int maxDistance = MaxFuzzyEditDistance( needleLen );
	int editStart = 0;
	int editEnd = 0;
	bool editBoundary = false;
	const int distance = FindSemiGlobalEditDistance( match, needle, maxDistance, editStart, editEnd, editBoundary );
	if ( distance >= 0 && editBoundary ) {
		out.category = 4;
		out.primary = distance;
		out.tertiary = editStart;
		out.highlightStart = editStart;
		out.highlightLength = editEnd - editStart;
		return true;
	}

	if ( hasSubseq && gapScore <= needleLen * 3 ) {
		out.category = 5;
		out.primary = gapScore;
		out.tertiary = subStart;
		out.highlightStart = subStart;
		out.highlightLength = subEnd - subStart;
		return true;
	}

	if ( distance >= 0 ) {
		out.category = 6;
		out.primary = distance;
		out.tertiary = editStart;
		out.highlightStart = editStart;
		out.highlightLength = editEnd - editStart;
		return true;
	}

	return false;
}

inline int CompareFuzzyScores( const FuzzyScore &a, const char *aText, const FuzzyScore &b, const char *bText ) {
	if ( a.category != b.category ) {
		return a.category - b.category;
	}
	if ( a.primary != b.primary ) {
		return a.primary - b.primary;
	}
	if ( a.secondary != b.secondary ) {
		return a.secondary - b.secondary;
	}
	if ( a.tertiary != b.tertiary ) {
		return a.tertiary - b.tertiary;
	}
	return CompareCandidates( aText, bText );
}

/*
====================
FindMatchHighlightSpan

Computes the [outStart, outStart + outLength) highlight span of `needle` inside
`candidate` for visual match highlighting in the popup.
====================
*/
inline bool FindMatchHighlightSpan( const char *candidate, const char *needle, bool isFuzzy, int &outStart, int &outLength ) {
	outStart = 0;
	outLength = 0;
	if ( candidate == nullptr || candidate[0] == '\0' || needle == nullptr || needle[0] == '\0' ) {
		return false;
	}

	const int needleLen = static_cast<int>( std::strlen( needle ) );
	const int candLen = static_cast<int>( std::strlen( candidate ) );

	if ( !isFuzzy ) {
		if ( needleLen <= candLen ) {
			bool prefix = true;
			for ( int i = 0; i < needleLen; ++i ) {
				if ( FoldCase( candidate[i] ) != FoldCase( needle[i] ) ) {
					prefix = false;
					break;
				}
			}
			if ( prefix ) {
				outStart = 0;
				outLength = needleLen;
				return true;
			}
		}
	}

	int pos = 0;
	bool boundary = false;
	if ( FindSubstringMatch( candidate, needle, pos, boundary ) ) {
		outStart = pos;
		outLength = needleLen;
		return true;
	}

	FuzzyScore score;
	if ( ScoreFuzzyCandidate( candidate, needle, score ) && score.highlightLength > 0 ) {
		outStart = score.highlightStart;
		outLength = score.highlightLength;
		if ( outStart < 0 ) {
			outStart = 0;
		}
		if ( outStart + outLength > candLen ) {
			outLength = candLen - outStart;
		}
		return outLength > 0;
	}
	return false;
}

/*
====================
TruncateUtf8Ellipsis

Copies `src` into `out` keeping at most `maxChars` Unicode scalar values,
appending "..." when truncated without ever splitting a UTF-8 sequence.
====================
*/
inline int TruncateUtf8Ellipsis( const char *src, int maxChars, char *out, std::size_t outSize ) {
	if ( out == nullptr || outSize == 0 ) {
		return 0;
	}
	out[0] = '\0';
	if ( src == nullptr || src[0] == '\0' || maxChars <= 0 ) {
		return 0;
	}

	// Count total scalar values first.
	int totalChars = 0;
	for ( const unsigned char *p = reinterpret_cast<const unsigned char *>( src ); *p != '\0'; ++p ) {
		if ( ( *p & 0xC0u ) != 0x80u ) {
			++totalChars;
		}
	}

	const bool truncate = ( totalChars > maxChars );
	const int keepChars = truncate ? ( maxChars > 3 ? maxChars - 3 : 0 ) : totalChars;
	const std::size_t reserve = truncate ? 3u : 0u;

	std::size_t outLen = 0;
	int kept = 0;
	const unsigned char *p = reinterpret_cast<const unsigned char *>( src );
	while ( *p != '\0' && kept < keepChars ) {
		std::size_t charBytes = 1;
		if ( ( *p & 0x80u ) == 0x00u ) {
			charBytes = 1;
		} else if ( ( *p & 0xE0u ) == 0xC0u ) {
			charBytes = 2;
		} else if ( ( *p & 0xF0u ) == 0xE0u ) {
			charBytes = 3;
		} else if ( ( *p & 0xF8u ) == 0xF0u ) {
			charBytes = 4;
		}
		// Ensure the full multi-byte sequence exists before NUL.
		std::size_t actualBytes = 1;
		while ( actualBytes < charBytes && p[actualBytes] != '\0' && ( p[actualBytes] & 0xC0u ) == 0x80u ) {
			++actualBytes;
		}
		if ( outLen + actualBytes + reserve >= outSize ) {
			break;
		}
		std::memcpy( out + outLen, p, actualBytes );
		outLen += actualBytes;
		p += actualBytes;
		++kept;
	}

	if ( truncate ) {
		for ( int i = 0; i < 3 && outLen + 1 < outSize; ++i ) {
			out[outLen++] = '.';
		}
	}
	out[outLen] = '\0';
	return static_cast<int>( outLen );
}

/*
====================
CandidateIndex

Case-insensitive de-duplication for the popup's fixed array of candidates. One
value can arrive more than once: a command and a CVar can share a name, and
different lines can share the token being completed. A linear scan per insert
made collecting a whole family such as r_ quadratic, so the index is an open
addressed table twice the capacity, which keeps each insert constant time on
average.
====================
*/
constexpr int CandidateTableSize( int capacity ) {
	int size = 1;
	while ( size < capacity * 2 ) {
		size <<= 1;
	}
	return size;
}

template<int Capacity>
class CandidateIndex {
public:
	void Clear( void ) {
		std::memset( slots, 0, sizeof( slots ) );
	}

	// Appends token to entries[count] unless an equal token is already there,
	// cutting it to Width - 1 characters. Returns false only when a new token
	// arrives with all Capacity entries in use, which tells the caller to stop
	// collecting.
	template<std::size_t Width>
	bool Add( char ( *entries )[Width], int &count, const char *token ) {
		const std::size_t length = BoundedLength( token, Width - 1 );
		unsigned int slot = Hash( token, length ) & ( TableSize - 1 );

		while ( slots[slot] != 0 ) {
			const char *entry = entries[slots[slot] - 1];
			if ( EqualPrefix( entry, token, length ) && entry[length] == '\0' ) {
				return true;
			}
			slot = ( slot + 1 ) & ( TableSize - 1 );
		}

		if ( count >= Capacity ) {
			return false;
		}

		std::memcpy( entries[count], token, length );
		entries[count][length] = '\0';
		++count;
		slots[slot] = count;
		return true;
	}

private:
	static std::size_t BoundedLength( const char *text, std::size_t limit ) {
		std::size_t length = 0;
		while ( length < limit && text[length] != '\0' ) {
			++length;
		}
		return length;
	}

	static unsigned int Hash( const char *text, std::size_t length ) {
		unsigned int hash = 2166136261u;
		for ( std::size_t i = 0; i < length; ++i ) {
			hash ^= static_cast<unsigned int>( FoldCase( text[i] ) );
			hash *= 16777619u;
		}
		return hash;
	}

	static bool EqualPrefix( const char *entry, const char *token, std::size_t length ) {
		for ( std::size_t i = 0; i < length; ++i ) {
			if ( FoldCase( entry[i] ) != FoldCase( token[i] ) ) {
				return false;
			}
		}
		return true;
	}

	static constexpr int TableSize = CandidateTableSize( Capacity );

	int slots[TableSize];	// entry index + 1, 0 for an empty slot
};

}	// namespace oq4completion

#endif /* !__CONSOLE_COMPLETION_H__ */
