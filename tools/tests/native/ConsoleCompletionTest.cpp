/*
===========================================================================

openQ4 console completion native tests

Copyright (C) 2026 DarkMatter Productions
SPDX-License-Identifier: GPL-3.0-or-later

Drives src/framework/ConsoleCompletion.h with the candidate streams the command
and CVar systems produce. The popup pipeline around it is modelled here:
idEditField::QueryCompletionMatches offers each candidate line that starts with
the typed prefix, idConsoleLocal::CollectCompletionMatch keeps the token being
completed, and Enter runs the line once the highlighted entry already is the
typed token. tools/tests/console_completion_contract.py pins that the engine
wires those steps to the functions tested here.

===========================================================================
*/

#include "src/framework/ConsoleCompletion.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace completion = oq4completion;

static const std::size_t EDIT_LINE = 256;	// MAX_EDIT_LINE

static int failures = 0;

static void Expect( const bool condition, const std::string &label ) {
	if ( !condition ) {
		std::fprintf( stderr, "console completion failed: %s\n", label.c_str() );
		failures++;
	}
}

using Lines = std::vector<std::string>;

// idCmdSystem::ArgCompletion_Integer<min,max>: every value, ascending.
static Lines IntegerLines( const char *command, int minimum, int maximum ) {
	Lines lines;
	lines.reserve( static_cast<std::size_t>( maximum - minimum + 1 ) );
	for ( int value = minimum; value <= maximum; ++value ) {
		lines.push_back( std::string( command ) + " " + std::to_string( value ) );
	}
	return lines;
}

// ArgCompletion_String, a folder listing, or CVar names offered as arguments.
static Lines ValueLines( const char *command, const std::vector<std::string> &values ) {
	Lines lines;
	for ( const std::string &value : values ) {
		lines.push_back( std::string( command ) + " " + value );
	}
	return lines;
}

static std::string Prefix( const char *segment, std::size_t outSize = EDIT_LINE ) {
	std::vector<char> out( outSize + 1, '#' );
	completion::BuildArgumentLinePrefix( segment, out.data(), outSize );
	Expect( out[outSize] == '#', std::string( "prefix of \"" ) + ( segment ? segment : "(null)" ) + "\" stays inside its buffer" );
	return std::string( out.data() );
}

static bool HasPrefix( const std::string &text, const std::string &prefix ) {
	if ( prefix.size() > text.size() ) {
		return false;
	}
	for ( std::size_t i = 0; i < prefix.size(); ++i ) {
		if ( completion::FoldCase( text[i] ) != completion::FoldCase( prefix[i] ) ) {
			return false;
		}
	}
	return true;
}

static bool Equal( const std::string &a, const std::string &b ) {
	return a.size() == b.size() && HasPrefix( a, b );
}

static std::vector<std::string> Split( const std::string &text ) {
	std::vector<std::string> fields;
	std::string field;
	for ( const char ch : text ) {
		if ( static_cast<unsigned char>( ch ) <= ' ' ) {
			if ( !field.empty() ) {
				fields.push_back( field );
				field.clear();
			}
		} else {
			field += ch;
		}
	}
	if ( !field.empty() ) {
		fields.push_back( field );
	}
	return fields;
}

struct Popup {
	char matches[completion::MAX_MATCHES][EDIT_LINE];
	int count = 0;
	completion::CandidateIndex<completion::MAX_MATCHES> index;
};

struct Outcome {
	std::vector<std::string> shown;		// sorted, as the popup lists them
	bool popup = false;					// the list is visible
	bool enterRuns = false;				// Enter runs the typed line
	bool fuzzy = false;					// nothing matched; typo suggestions allowed
};

/*
Completes `line`, typed up to the cursor, against `producer`. `wholeToken` is
the whole token under the cursor, which differs from the typed text only when
the cursor sits inside it. Command names use the name itself as the prefix;
arguments use the whole typed line, as QueryCompletionInternal does.

Tokens split at whitespace here, where the engine uses idCmdArgs. The two agree
for the numbers, names and paths completed below; the lexer also splits at
punctuation, so hyphenated values are only checked at the prefix level.
*/
static Outcome Complete( const std::string &line, const Lines &producer, const std::string *wholeToken = nullptr ) {
	static std::unique_ptr<Popup> popup( new Popup );
	Outcome outcome;

	const std::vector<std::string> fields = Split( line );
	const bool trailingSpace = !line.empty() && static_cast<unsigned char>( line.back() ) <= ' ';
	const bool completingArguments = fields.size() > 1 || trailingSpace;
	const int argIndex = static_cast<int>( fields.size() ) - ( trailingSpace ? 0 : 1 );
	const std::string typed = trailingSpace || fields.empty() ? std::string() : fields.back();
	const std::string token = wholeToken != nullptr ? *wholeToken : typed;
	const std::string prefix = completingArguments ? Prefix( line.c_str() ) : typed;

	popup->count = 0;
	popup->index.Clear();
	for ( const std::string &candidate : producer ) {
		if ( !HasPrefix( candidate, prefix ) ) {
			continue;
		}
		const std::vector<std::string> candidateFields = Split( candidate );
		if ( argIndex >= static_cast<int>( candidateFields.size() ) ) {
			continue;
		}
		if ( !popup->index.Add( popup->matches, popup->count, candidateFields[static_cast<std::size_t>( argIndex )].c_str() ) ) {
			break;	// FindMatches stops calling back once the collector is full
		}
	}

	if ( popup->count < 1 ) {
		outcome.fuzzy = completion::AllowsFuzzyFallback( argIndex, token.c_str() );
		outcome.enterRuns = !outcome.fuzzy;
		return outcome;
	}

	for ( int i = 0; i < popup->count; ++i ) {
		outcome.shown.push_back( popup->matches[i] );
	}
	std::sort( outcome.shown.begin(), outcome.shown.end(), []( const std::string &a, const std::string &b ) {
		const std::size_t length = std::min( a.size(), b.size() );
		for ( std::size_t i = 0; i < length; ++i ) {
			const int ca = completion::FoldCase( a[i] );
			const int cb = completion::FoldCase( b[i] );
			if ( ca != cb ) {
				return ca < cb;
			}
		}
		return a.size() < b.size();
	} );

	int exact = -1;
	bool extended = false;
	for ( int i = 0; i < static_cast<int>( outcome.shown.size() ); ++i ) {
		const std::string &match = outcome.shown[static_cast<std::size_t>( i )];
		if ( Equal( match, token ) ) {
			exact = i;
		} else if ( match.size() > token.size() && HasPrefix( match, token ) ) {
			extended = true;
		}
	}

	const bool cursorAtTokenEnd = ( wholeToken == nullptr );
	const bool hidden = cursorAtTokenEnd && !token.empty() && exact >= 0 && !extended;
	const int selection = exact >= 0 ? exact : 0;
	outcome.popup = !hidden;
	outcome.enterRuns = hidden || Equal( outcome.shown[static_cast<std::size_t>( selection )], token );
	return outcome;
}

static bool AllStartWith( const Outcome &outcome, const std::string &prefix ) {
	for ( const std::string &match : outcome.shown ) {
		if ( !HasPrefix( match, prefix ) ) {
			return false;
		}
	}
	return true;
}

static bool Shows( const Outcome &outcome, const std::string &value ) {
	return std::find( outcome.shown.begin(), outcome.shown.end(), value ) != outcome.shown.end();
}

static void TestPrefixBuilder() {
	Expect( Prefix( "com_maxfps 12" ) == "com_maxfps 12", "a typed argument is kept" );
	Expect( Prefix( "com_maxfps \t  12" ) == "com_maxfps 12", "whitespace runs collapse to one space" );
	Expect( Prefix( "com_maxfps " ) == "com_maxfps ", "a started argument keeps its space" );
	Expect( Prefix( "com_maxfps    " ) == "com_maxfps ", "a trailing run keeps one space" );
	Expect( Prefix( "  com_maxfps 12  " ) == "com_maxfps 12 ", "leading whitespace is dropped" );
	Expect( Prefix( "r_renderApi gl-mod" ) == "r_renderApi gl-mod", "punctuation inside an argument is kept" );
	Expect( Prefix( "map game/air" ) == "map game/air", "paths are kept" );
	Expect( Prefix( "say caf\xc3\xa9" ) == "say caf\xc3\xa9", "UTF-8 bytes are not whitespace" );
	Expect( Prefix( "com_maxfps 12", 8 ) == "com_max", "a short buffer truncates the prefix" );
	Expect( Prefix( "com_maxfps 12", 11 ) == "com_maxfps", "truncation never leaves a dangling space" );
	Expect( Prefix( "com_maxfps 12", 1 ).empty(), "a one-byte buffer holds only the terminator" );
	Expect( Prefix( nullptr ).empty(), "a missing segment yields an empty prefix" );
}

static void TestWideIntegerDomain() {
	// com_loadingContinueAutoAdvance, ArgCompletion_Integer<0,60000>.
	const Lines lines = IntegerLines( "com_loadingContinueAutoAdvance", 0, 60000 );

	Outcome typed = Complete( "com_loadingContinueAutoAdvance 30000", lines );
	Expect( typed.shown.size() == 1 && typed.shown[0] == "30000", "a typed value outside the first 1024 is found" );
	Expect( !typed.popup && typed.enterRuns, "an exact value closes the popup and Enter runs the line" );

	// The regression: an empty prefix offered every value, the collector filled
	// with the first ones, and the typed value was never among them.
	Popup *unfiltered = new Popup;
	unfiltered->index.Clear();
	for ( const std::string &candidate : lines ) {
		if ( !unfiltered->index.Add( unfiltered->matches, unfiltered->count, Split( candidate )[1].c_str() ) ) {
			break;
		}
	}
	bool unfilteredHasValue = false;
	for ( int i = 0; i < unfiltered->count; ++i ) {
		unfilteredHasValue |= std::strcmp( unfiltered->matches[i], "30000" ) == 0;
	}
	Expect( unfiltered->count == completion::MAX_MATCHES && !unfilteredHasValue,
		"an unfiltered stream fills the cap before reaching the typed value" );
	delete unfiltered;

	Outcome digit = Complete( "com_loadingContinueAutoAdvance 3", lines );
	Expect( static_cast<int>( digit.shown.size() ) == completion::MAX_MATCHES, "a barely narrowed domain fills the cap" );
	Expect( AllStartWith( digit, "3" ), "every kept value starts with the typed digit" );
	Expect( Shows( digit, "3" ) && digit.popup && digit.enterRuns, "the typed value itself is kept and Enter still runs" );

	Outcome started = Complete( "com_loadingContinueAutoAdvance ", lines );
	Expect( static_cast<int>( started.shown.size() ) == completion::MAX_MATCHES && Shows( started, "0" ) && Shows( started, "1023" ),
		"a started argument lists the first values" );
	Expect( started.popup && !started.enterRuns, "with nothing typed, Enter takes the highlighted value" );

	const std::string wholeToken = "120";
	Outcome inside = Complete( "com_loadingContinueAutoAdvance 1", lines, &wholeToken );
	Expect( Shows( inside, "120" ) && inside.popup && inside.enterRuns,
		"with the cursor inside a typed value, Enter runs the line" );

	Outcome outOfRange = Complete( "com_loadingContinueAutoAdvance 60001", lines );
	Expect( outOfRange.shown.empty() && !outOfRange.fuzzy && outOfRange.enterRuns,
		"an out-of-range value gets no suggestions and Enter runs it" );

	Outcome padded = Complete( "com_loadingContinueAutoAdvance 007", lines );
	Expect( padded.shown.empty() && !padded.fuzzy, "a zero-padded value is not fuzzy-corrected" );
}

static void TestFrameCap() {
	// com_maxfps, ArgCompletion_Integer<0,1000>.
	const Lines lines = IntegerLines( "com_maxfps", 0, 1000 );

	Outcome sixty = Complete( "com_maxfps 60", lines );
	Expect( sixty.shown.size() == 11 && sixty.shown.front() == "60" && sixty.shown.back() == "609",
		"60 lists itself and 600-609" );
	Expect( sixty.popup && sixty.enterRuns, "Enter runs 60 although longer values are listed" );

	Outcome oneTwenty = Complete( "com_maxfps 120", lines );
	Expect( oneTwenty.shown.size() == 1 && !oneTwenty.popup && oneTwenty.enterRuns, "120 is exact and closes the popup" );

	Outcome thousand = Complete( "com_maxfps 1000", lines );
	Expect( thousand.shown.size() == 1 && thousand.enterRuns, "the top of the range is exact" );

	Outcome zero = Complete( "com_maxfps 0", lines );
	Expect( zero.shown.size() == 1 && zero.shown[0] == "0" && !zero.popup, "0 lists only itself" );

	Outcome spaced = Complete( "com_maxfps     12", lines );
	Expect( spaced.shown.size() == 11 && AllStartWith( spaced, "12" ), "extra spaces before the value do not matter" );

	Outcome tooHigh = Complete( "com_maxfps 5000", lines );
	Expect( tooHigh.shown.empty() && !tooHigh.fuzzy && tooHigh.enterRuns,
		"5000 is not replaced by a near miss such as 500" );

	Outcome secondArgument = Complete( "com_maxfps 60 ", lines );
	Expect( secondArgument.shown.empty() && secondArgument.enterRuns, "no candidates are offered for a second argument" );
}

static void TestNameFamilies() {
	std::vector<std::string> names;
	for ( int i = 0; i < 480; ++i ) {
		char name[32];
		std::snprintf( name, sizeof( name ), "r_family%03d", i );
		names.push_back( name );
	}
	names.push_back( "r_renderer" );
	for ( int i = 0; i < 46; ++i ) {
		char name[32];
		std::snprintf( name, sizeof( name ), "r_renderer%02d", i );
		names.push_back( name );
	}
	for ( int i = 0; i < 190; ++i ) {
		char name[32];
		std::snprintf( name, sizeof( name ), "g_family%03d", i );
		names.push_back( name );
	}
	names.push_back( "com_maxfps" );
	names.push_back( "COM_MAXFPS" );	// a command and a CVar sharing a name

	Outcome family = Complete( "r_", names );
	Expect( family.shown.size() == 527, "every r_ name is listed" );
	Expect( family.popup, "a family prefix shows the popup" );

	Outcome exact = Complete( "R_RENDERER", names );
	Expect( exact.shown.size() == 47 && exact.popup && exact.enterRuns,
		"an exact name that heads a family runs on Enter" );

	Outcome partial = Complete( "r_rendere", names );
	Expect( partial.popup && !partial.enterRuns, "a partial name takes the highlighted completion" );

	Outcome shared = Complete( "com_max", names );
	Expect( shared.shown.size() == 1, "names that differ only in case are listed once" );

	Outcome typo = Complete( "com_maxpfs", names );
	Expect( typo.shown.empty() && typo.fuzzy, "a misspelled name still gets fuzzy suggestions" );

	Outcome digits = Complete( "12", names );
	Expect( digits.fuzzy, "command names keep their fuzzy fallback whatever they look like" );

	// set, seta, toggle and reset complete CVar names as their argument.
	Outcome set = Complete( "set r_", ValueLines( "set", names ) );
	Expect( set.shown.size() == 527, "CVar-name arguments list the whole family too" );
}

static void TestFolderCompletion() {
	// ArgCompletion_MapName strips maps/ and lists one folder level at a time.
	const Lines root = ValueLines( "map", { "game/", "mp/", "testmaps/", "sandbox.map" } );
	const Lines game = ValueLines( "map", { "game/airdefense1.map", "game/airdefense2.map", "game/hangar1.map" } );

	Outcome started = Complete( "map ", root );
	Expect( started.shown.size() == 4, "a started map argument lists the root" );

	Outcome folder = Complete( "map ga", root );
	Expect( folder.shown.size() == 1 && folder.shown[0] == "game/" && !folder.enterRuns,
		"a folder completes from its first letters" );

	Outcome files = Complete( "map game/air", game );
	Expect( files.shown.size() == 2 && AllStartWith( files, "game/air" ), "files narrow inside a folder" );

	Outcome all = Complete( "map game/", game );
	Expect( all.shown.size() == 3, "an opened folder lists every entry" );

	Outcome chosen = Complete( "map game/airdefense1.map", game );
	Expect( !chosen.popup && chosen.enterRuns, "a complete file name runs on Enter" );

	Outcome typo = Complete( "map game/airdefens1", game );
	Expect( typo.shown.empty() && typo.fuzzy, "a misspelled map name keeps its fuzzy fallback" );

	// ArgCompletion_ModelName keeps its models/ folder in each candidate.
	Outcome unrooted = Complete( "testmodel mon", ValueLines( "testmodel", { "models/monsters/", "models/weapons/" } ) );
	Expect( unrooted.shown.empty() && unrooted.fuzzy, "a path missing its root folder falls back to fuzzy suggestions" );
}

static void TestHyphenatedValues() {
	// r_renderApi, ArgCompletion_String<r_renderApiArgs>.
	const Lines lines = ValueLines( "r_renderApi", { "best", "gl", "vulkan", "gl-module" } );
	const std::string prefix = Prefix( "r_renderApi gl-mod" );

	int survivors = 0;
	for ( const std::string &candidate : lines ) {
		survivors += HasPrefix( candidate, prefix ) ? 1 : 0;
	}
	Expect( survivors == 1, "a hyphenated value survives its own prefix" );

	// Re-joining lexer tokens would put spaces around the hyphen.
	Expect( !HasPrefix( "r_renderApi gl-module", "r_renderApi gl - mod" ), "a re-joined token list would match nothing" );

	const std::string glPrefix = Prefix( "r_renderApi gl" );
	survivors = 0;
	for ( const std::string &candidate : lines ) {
		survivors += HasPrefix( candidate, glPrefix ) ? 1 : 0;
	}
	Expect( survivors == 2, "gl keeps both gl and gl-module" );
}

static void TestCandidateIndex() {
	Popup *popup = new Popup;
	popup->index.Clear();

	char name[32];
	for ( int i = 0; i < completion::MAX_MATCHES; ++i ) {
		std::snprintf( name, sizeof( name ), "cvar%04d", i );
		Expect( popup->index.Add( popup->matches, popup->count, name ), "a new name is accepted below the cap" );
	}
	Expect( popup->count == completion::MAX_MATCHES, "the array fills to the cap" );
	Expect( !popup->index.Add( popup->matches, popup->count, "one_more" ), "a new name at the cap stops collection" );
	Expect( popup->index.Add( popup->matches, popup->count, "CVAR0512" ), "a duplicate at the cap does not stop collection" );
	Expect( popup->count == completion::MAX_MATCHES, "neither changes the count" );

	bool allFound = true;
	for ( int i = 0; i < completion::MAX_MATCHES; ++i ) {
		std::snprintf( name, sizeof( name ), "Cvar%04d", i );
		const int before = popup->count;
		allFound &= popup->index.Add( popup->matches, popup->count, name ) && popup->count == before;
	}
	Expect( allFound, "every stored name is found again, case folded" );
	Expect( std::strcmp( popup->matches[512], "cvar0512" ) == 0, "the first spelling is kept" );

	popup->index.Clear();
	popup->count = 0;
	Expect( popup->index.Add( popup->matches, popup->count, "cvar0000" ) && popup->count == 1, "a cleared index starts over" );

	const std::string longToken( 300, 'x' );
	Expect( popup->index.Add( popup->matches, popup->count, longToken.c_str() ), "a long token is accepted" );
	Expect( popup->index.Add( popup->matches, popup->count, longToken.c_str() ) && popup->count == 2,
		"a long token is de-duplicated after truncation" );
	Expect( std::strlen( popup->matches[1] ) == EDIT_LINE - 1, "a long token is cut to the row width" );
	delete popup;
}

static void TestFuzzyGate() {
	Expect( completion::AllowsFuzzyFallback( 0, "com_maxpfs" ), "names may be fuzzy matched" );
	Expect( completion::AllowsFuzzyFallback( 0, "5000" ), "the name position ignores digits" );
	Expect( completion::AllowsFuzzyFallback( 1, "airdefens1" ), "name-like arguments may be fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 1, "5000" ), "integers are never fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 2, "-5" ), "negative values are never fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 1, ".5" ), "fractions are never fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 1, "+3.25" ), "signed decimals are never fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 1, "1e3" ), "exponents are never fuzzy matched" );
	Expect( !completion::AllowsFuzzyFallback( 1, "a" ), "one character is too short to correct" );
	Expect( !completion::AllowsFuzzyFallback( 0, "" ), "an empty token has nothing to correct" );
	Expect( !completion::AllowsFuzzyFallback( 1, nullptr ), "a missing token has nothing to correct" );
	Expect( completion::LooksNumeric( "-.5" ) && !completion::LooksNumeric( "-" ) && !completion::LooksNumeric( "x1" ),
		"numbers are recognised by their leading digit" );
	Expect( !completion::AllowsFuzzyFallback( 1, "abc", true ),
		"numeric-domain CVar argument suppresses fuzzy fallback for non-numeric tokens too" );
	Expect( completion::AllowsFuzzyFallback( 0, "com_maxpfs", true ),
		"command name position ignores numeric-domain flag" );
}

static void TestSegmentAndReplacementRange() {
	// Quote-aware ';' command segmentation.
	int segStart = 0, segEnd = 0;
	const char *quoted = "say \"hello; world\"; r_show";
	const int quotedLen = static_cast<int>( std::strlen( quoted ) );
	completion::FindCommandSegment( quoted, quotedLen, 8, segStart, segEnd );
	Expect( segStart == 0 && segEnd == 18, "semicolon inside quotes does not split segment" );
	completion::FindCommandSegment( quoted, quotedLen, quotedLen, segStart, segEnd );
	Expect( segStart == 19 && segEnd == quotedLen, "segment after unquoted semicolon starts cleanly" );
	Expect( completion::FindLastCommandSegment( quoted ) == quoted + 19,
		"FindLastCommandSegment skips semicolons inside quotes" );

	// Hyphenated argument keeps a single replacement span.
	completion::ReplacementRange r;
	const char *hyph = "r_renderApi gl-mod";
	completion::ResolveReplacementRange( hyph, static_cast<int>( std::strlen( hyph ) ),
		static_cast<int>( std::strlen( hyph ) ), 0, r );
	Expect( r.argIndex == 1 && !r.firstArg && r.offset == 12 && r.length == 6 && !r.quoted && !r.wildcard,
		"hyphenated value gl-mod is a single replacement token" );

	// Negative integer argument stays one token.
	const char *neg = "r_mode -1";
	completion::ResolveReplacementRange( neg, static_cast<int>( std::strlen( neg ) ),
		static_cast<int>( std::strlen( neg ) ), 0, r );
	Expect( r.argIndex == 1 && r.offset == 7 && r.length == 2 && r.tokenStart == 7 && r.tokenLength == 2,
		"negative integer -1 is one replacement token" );

	// Quoted multi-word argument replaces full quoted span and exposes unquoted inner token.
	const char *mw = "si_gameType \"Team DM\"";
	completion::ResolveReplacementRange( mw, static_cast<int>( std::strlen( mw ) ),
		static_cast<int>( std::strlen( mw ) ) - 1, 0, r );
	Expect( r.argIndex == 1 && r.quoted && r.offset == 12 && r.length == 9 && r.tokenStart == 13 && r.tokenLength == 7,
		"quoted multi-word token keeps full span for replacement and inner text for matching" );

	// Unclosed quote while typing multi-word value.
	const char *openQuote = "si_gameType \"Arena O";
	completion::ResolveReplacementRange( openQuote, static_cast<int>( std::strlen( openQuote ) ),
		static_cast<int>( std::strlen( openQuote ) ), 0, r );
	Expect( r.argIndex == 1 && r.quoted && r.offset == 12 && r.length == 8 && r.tokenStart == 13 && r.tokenLength == 7,
		"unclosed quoted argument resolves inner token cleanly" );
	Expect( Prefix( openQuote ) == "si_gameType Arena O",
		"BuildArgumentLinePrefix strips quote marks so quoted input matches unquoted producers" );

	// Wildcard '*needle' triggers wildcard mode when len >= 3, while bare '*' stays literal (bind *).
	const char *wild = "*fps";
	completion::ResolveReplacementRange( wild, 4, 4, 0, r );
	Expect( r.wildcard && r.offset == 0 && r.length == 4 && r.tokenStart == 1 && r.tokenLength == 3,
		"*fps activates wildcard search with needle 'fps'" );
	const char *bindStar = "bind *";
	completion::ResolveReplacementRange( bindStar, 6, 6, 0, r );
	Expect( !r.wildcard && r.argIndex == 1 && r.tokenStart == 5 && r.tokenLength == 1,
		"bare '*' in 'bind *' stays a literal token" );

	// Multi-word candidate extraction.
	char tok[EDIT_LINE];
	Expect( completion::ExtractCandidateToken( "si_gameType Arena One Flag CTF", 1, true, tok, sizeof( tok ) ) &&
		std::strcmp( tok, "Arena One Flag CTF" ) == 0,
		"wholeRemainder extracts full multi-word CVar value" );
	Expect( completion::ExtractCandidateToken( "r_renderApi gl-module", 1, false, tok, sizeof( tok ) ) &&
		std::strcmp( tok, "gl-module" ) == 0,
		"whitespace tokenizer preserves hyphenated candidate value" );
	Expect( completion::ExtractCandidateToken( "set r_renderApi vulkan", 2, false, tok, sizeof( tok ) ) &&
		std::strcmp( tok, "vulkan" ) == 0,
		"multi-argument token extraction extracts arg 2 cleanly" );

	// Tab with no argument match completes the command name and keeps what follows it.
	Expect( std::strcmp( completion::SkipCommandToken( "com_maxf 60" ), " 60" ) == 0 &&
		std::strcmp( completion::SkipCommandToken( "com_maxf " ), " " ) == 0 &&
		std::strcmp( completion::SkipCommandToken( "com_maxf" ), "" ) == 0,
		"SkipCommandToken keeps the typed arguments after the command name" );
	Expect( std::strcmp( completion::SkipCommandToken( " com_maxf  60 1" ), "  60 1" ) == 0 &&
		std::strcmp( completion::SkipCommandToken( "\"com_maxf\" 60" ), " 60" ) == 0 &&
		std::strcmp( completion::SkipCommandToken( nullptr ), "" ) == 0,
		"SkipCommandToken skips leading space and a quoted command name as ExtractCandidateToken does" );
}

static void TestInsertionSortingAndGhost() {
	char buf[EDIT_LINE];

	// Directory and quoting insertion rules.
	Expect( completion::IsDirectoryCandidate( "game/" ) && !completion::IsDirectoryCandidate( "game/airdefense1" ),
		"trailing slash identifies directory candidates" );
	Expect( !completion::ShouldAppendSpaceAfterCompletion( "game/", '\0' ),
		"directories never append a trailing space" );
	Expect( completion::ShouldAppendSpaceAfterCompletion( "r_showTris", '\0' ),
		"non-directory candidates append a space at end of line" );
	Expect( !completion::ShouldAppendSpaceAfterCompletion( "r_showTris", ' ' ),
		"do not double-insert a space before existing whitespace" );
	Expect( !completion::ShouldAppendSpaceAfterCompletion( "r_showTris", ';' ),
		"do not append space before semicolon" );
	Expect( completion::CandidateNeedsQuotes( "Team DM" ) && !completion::CandidateNeedsQuotes( "gl-module" ),
		"whitespace requires quotes while hyphens do not" );
	Expect( completion::FormatCompletionInsertion( "Team DM", false, buf, sizeof( buf ) ) == 9 &&
		std::strcmp( buf, "\"Team DM\"" ) == 0,
		"multi-word values wrap cleanly in double quotes" );
	Expect( completion::FormatCompletionInsertion( "gl-module", false, buf, sizeof( buf ) ) == 9 &&
		std::strcmp( buf, "gl-module" ) == 0,
		"plain hyphenated values insert without quotes" );

	// Natural sorting: directories first, integers numerically, strings case-insensitively.
	Expect( completion::CompareCandidates( "game/", "airdefense1" ) < 0,
		"directories sort before files" );
	Expect( completion::CompareCandidates( "-1", "0" ) < 0 &&
		completion::CompareCandidates( "2", "10" ) < 0 &&
		completion::CompareCandidates( "10", "100" ) < 0,
		"integer candidates sort in natural numerical order" );
	Expect( completion::CompareCandidates( "com_maxfps", "r_showTris" ) < 0,
		"non-numeric candidates sort case-insensitively" );

	// Longest common prefix.
	char items[3][EDIT_LINE] = { "com_videoFPS", "com_videoFormat", "com_videoQuality" };
	Expect( completion::ComputeCommonPrefix( items, 3, buf, sizeof( buf ) ) == 9 &&
		std::strcmp( buf, "com_video" ) == 0,
		"ComputeCommonPrefix returns longest case-insensitive shared prefix" );

	// Inline ghost text suffix.
	Expect( completion::ComputeGhostSuffix( "r_showt", "r_showTris", true, false, false, buf, sizeof( buf ) ) == 3 &&
		std::strcmp( buf, "ris" ) == 0,
		"ghost suffix shows remaining characters after typed prefix" );
	Expect( completion::ComputeGhostSuffix( "r_showt", "r_showTris", false, false, false, buf, sizeof( buf ) ) == 0,
		"ghost suffix hides when cursor is not at end of line" );
	Expect( completion::ComputeGhostSuffix( "r_showt", "r_showTris", true, true, false, buf, sizeof( buf ) ) == 0,
		"ghost suffix hides while input text is selected" );
	Expect( completion::ComputeGhostSuffix( "", "Team DM", true, false, false, buf, sizeof( buf ) ) == 9 &&
		std::strcmp( buf, "\"Team DM\"" ) == 0,
		"ghost suffix quotes empty-prefix multi-word value" );
	Expect( completion::ComputeGhostSuffix( "Team", "Team DM", true, false, true, buf, sizeof( buf ) ) == 4 &&
		std::strcmp( buf, " DM\"" ) == 0,
		"ghost suffix closes open quote for multi-word value" );
}

// Console.cpp sorts its fixed-width candidate rows through this qsort comparator.
static int CompareCandidateRows( const void *lhs, const void *rhs ) {
	return completion::CompareCandidates( static_cast<const char *>( lhs ), static_cast<const char *>( rhs ) );
}

static int Sign( const int value ) {
	return ( value > 0 ) - ( value < 0 );
}

static void TestCandidateOrderIsTotal() {
	// Integers compared as numbers and everything else as text would cycle
	// ("2" < "10" < "1x" < "2"), leaving the result to the gathering order.
	const char *const mixed[3] = { "1x", "10", "2" };
	int order[3] = { 0, 1, 2 };
	bool identical = true;
	do {
		char rows[3][EDIT_LINE];
		for ( int i = 0; i < 3; ++i ) {
			std::snprintf( rows[i], sizeof( rows[i] ), "%s", mixed[order[i]] );
		}
		std::qsort( rows, 3, sizeof( rows[0] ), CompareCandidateRows );
		identical = identical && std::strcmp( rows[0], "2" ) == 0 && std::strcmp( rows[1], "10" ) == 0 &&
			std::strcmp( rows[2], "1x" ) == 0;
	} while ( std::next_permutation( order, order + 3 ) );
	Expect( identical, "a mixed list sorts as 2, 10, 1x whatever order it was gathered in" );

	// qsort needs a consistent order: antisymmetric, transitive, and zero only for the same text.
	static const char *const sample[] = {
		"", "-1", "-0", "0", "2", "8", "10", "16", "100", "007", "1x", "16x9", "16:9", "-1.5", "+x", "2d",
		"auto", "Auto", "AUTO", "com_maxfps", "r_showTris", "game/", "Game/", "maps/", "1/", "a", "B",
	};
	const int count = static_cast<int>( sizeof( sample ) / sizeof( sample[0] ) );
	bool total = true;
	for ( int i = 0; i < count; ++i ) {
		for ( int j = 0; j < count; ++j ) {
			const int ij = Sign( completion::CompareCandidates( sample[i], sample[j] ) );
			total = total && ij == -Sign( completion::CompareCandidates( sample[j], sample[i] ) ) &&
				( ij == 0 ) == ( i == j );
			for ( int k = 0; k < count && ij < 0; ++k ) {
				if ( completion::CompareCandidates( sample[j], sample[k] ) < 0 ) {
					total = total && completion::CompareCandidates( sample[i], sample[k] ) < 0;
				}
			}
		}
	}
	Expect( total, "CompareCandidates is a total order over mixed integers, text and directories" );
	Expect( completion::CompareCandidates( "16", "16x9" ) < 0 && completion::CompareCandidates( "100", "-1.5" ) < 0 &&
		completion::CompareCandidates( "600", "auto" ) < 0,
		"integers sort before the text entries of the same list" );
}

static void TestFuzzyScoringHighlightAndUtf8() {
	// Word boundaries recognize underscores, hyphens, slashes, and camelCase transitions.
	Expect( completion::IsWordBoundary( "r_showTris", 0 ) &&
		completion::IsWordBoundary( "r_showTris", 2 ) &&
		completion::IsWordBoundary( "r_showTris", 6 ) &&
		!completion::IsWordBoundary( "r_showTris", 3 ),
		"camelCase and underscore boundaries are recognized" );
	Expect( completion::IsWordBoundary( "r_renderGLTier", 8 ) &&
		completion::IsWordBoundary( "r_renderGLTier", 10 ),
		"acronym transitions (GL|Tier) are recognized as word boundaries" );

	// Substring at camelCase boundary beats non-boundary match.
	completion::FuzzyScore sTris, sOther;
	Expect( completion::ScoreFuzzyCandidate( "r_showTris", "tris", sTris ) && sTris.category == 1,
		"camelCase substring 'tris' -> 'r_showTris' scores as boundary substring (cat 1)" );
	Expect( completion::ScoreFuzzyCandidate( "r_renderApi", "api", sOther ) && sOther.category == 1,
		"camelCase substring 'api' -> 'r_renderApi' scores as boundary substring (cat 1)" );

	// Transposition typo beats unrelated loose subsequence!
	completion::FuzzyScore sTypo, sLoose;
	Expect( completion::ScoreFuzzyCandidate( "r_showTris", "r_showtir", sTypo ),
		"r_showtir fuzzy-matches r_showTris" );
	const bool looseMatched = completion::ScoreFuzzyCandidate( "r_showLightInteractions", "r_showtir", sLoose );
	Expect( !looseMatched || completion::CompareFuzzyScores( sTypo, "r_showTris", sLoose, "r_showLightInteractions" ) < 0,
		"r_showtir ranks r_showTris ahead of r_showLightInteractions" );

	completion::FuzzyScore sFps;
	Expect( completion::ScoreFuzzyCandidate( "com_maxfps", "com_maxpfs", sFps ) && sFps.category <= 4,
		"com_maxpfs recovers com_maxfps via Damerau-Levenshtein transposition" );

	// Acronym / boundary subsequence ("rst" -> "r_showTris", "r_tris" -> "r_showTris").
	completion::FuzzyScore sAcronym;
	Expect( completion::ScoreFuzzyCandidate( "r_showTris", "rst", sAcronym ) && sAcronym.category == 3,
		"boundary-aligned acronym 'rst' matches 'r_showTris' at category 3" );

	// Highlight span resolution.
	int hlStart = 0, hlLen = 0;
	Expect( completion::FindMatchHighlightSpan( "r_showTris", "r_show", false, hlStart, hlLen ) &&
		hlStart == 0 && hlLen == 6,
		"prefix highlight spans leading typed characters" );
	Expect( completion::FindMatchHighlightSpan( "r_showTris", "tris", true, hlStart, hlLen ) &&
		hlStart == 6 && hlLen == 4,
		"fuzzy substring highlight pinpoints camelCase segment" );

	// UTF-8 safe truncation with ASCII ellipsis.
	char trunc[EDIT_LINE];
	Expect( completion::TruncateUtf8Ellipsis( "short", 10, trunc, sizeof( trunc ) ) == 5 &&
		std::strcmp( trunc, "short" ) == 0,
		"short strings are never truncated" );
	Expect( completion::TruncateUtf8Ellipsis( "caf\xc3\xa9_qu\xc3\xa9ry", 7, trunc, sizeof( trunc ) ) > 0 &&
		std::strcmp( trunc, "caf\xc3\xa9..." ) == 0,
		"UTF-8 truncation preserves complete multi-byte codepoints before ellipsis" );
}

int main() {
	TestPrefixBuilder();
	TestWideIntegerDomain();
	TestFrameCap();
	TestNameFamilies();
	TestFolderCompletion();
	TestHyphenatedValues();
	TestCandidateIndex();
	TestFuzzyGate();
	TestSegmentAndReplacementRange();
	TestInsertionSortingAndGhost();
	TestCandidateOrderIsTotal();
	TestFuzzyScoringHighlightAndUtf8();

	if ( failures != 0 ) {
		std::fprintf( stderr, "console completion: %d failure(s)\n", failures );
		return 1;
	}
	std::printf( "Console completion: argument narrowing, cap, de-duplication, Enter and fuzzy gating passed\n" );
	return 0;
}
