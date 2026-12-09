/*
===========================================================================

openQ4 console presentation native tests

Copyright (C) 2026 DarkMatter Productions
SPDX-License-Identifier: GPL-3.0-or-later

Drives src/framework/ConsolePresentation.h: how the pull-down console's rows
become the retained panel's coloured runs, how a click finds a column among
the carets the panel's font gives, the scrollbar thumb and how far the panel
drops beside the on-screen keyboard. tools/tests/console_presentation_contract.py
pins that idConsoleLocal and guis/console.rui are wired to these rules.

===========================================================================
*/

#include "src/framework/ConsolePresentation.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace console = oq4console;

static int failures = 0;

static void Expect( const bool condition, const std::string &label ) {
	if ( !condition ) {
		std::fprintf( stderr, "console presentation failed: %s\n", label.c_str() );
		failures++;
	}
}

static bool Near( float a, float b, float tolerance = 0.001f ) {
	return std::fabs( a - b ) <= tolerance;
}

static void TestSegments() {
	int starts[console::RETAINED_SEGMENTS] = {};
	int colours[console::RETAINED_SEGMENTS] = {};
	Expect( console::SplitSegments( nullptr, 5, 4, starts, colours ) == 0, "no cells, no runs" );
	const int empty[1] = { 7 };
	Expect( console::SplitSegments( empty, 0, 4, starts, colours ) == 0, "an empty row has no runs" );

	const int plain[6] = { 10, 10, 10, 10, 10, 10 };
	Expect( console::SplitSegments( plain, 6, 4, starts, colours ) == 1 && starts[0] == 0 && colours[0] == 10,
		"a one-colour row is one run from its first cell" );

	// "^1WARNING: ^7text ^3value" as cells: three runs.
	const int three[9] = { 1, 1, 1, 7, 7, 7, 3, 3, 3 };
	Expect( console::SplitSegments( three, 9, 4, starts, colours ) == 3 && starts[0] == 0 && starts[1] == 3 && starts[2] == 6 &&
		colours[0] == 1 && colours[1] == 7 && colours[2] == 3, "each colour change starts a run" );

	// More changes than runs: the last run takes the rest of the row.
	const int many[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
	const int runs = console::SplitSegments( many, 8, 4, starts, colours );
	Expect( runs == 4 && starts[3] == 3 && colours[3] == 4, "past the runs a row has, the last run keeps the rest in its colour" );

	// A colour that comes back starts another run; one cell can be a run.
	const int back[5] = { 1, 2, 1, 1, 1 };
	Expect( console::SplitSegments( back, 5, 4, starts, colours ) == 3 && starts[1] == 1 && starts[2] == 2,
		"a colour that returns is a run of its own" );
}

static void TestCarets() {
	// Profont's columns at 9.61 dp, with a wide '%' at column 2.
	const std::vector<float> carets = { 0.0f, 9.61f, 19.22f, 32.86f, 42.47f };
	const int count = static_cast<int>( carets.size() );
	const float advance = 9.61f;
	Expect( console::NearestCaret( carets.data(), count, -5.0f, advance, 80 ) == 0, "left of the text is its start" );
	Expect( console::NearestCaret( carets.data(), count, 4.0f, advance, 80 ) == 0, "short of a column's middle stays before it" );
	Expect( console::NearestCaret( carets.data(), count, 4.805f, advance, 80 ) == 1, "a column's middle goes to the later caret" );
	Expect( console::NearestCaret( carets.data(), count, 25.0f, advance, 80 ) == 2, "inside the wide character, its first half" );
	Expect( console::NearestCaret( carets.data(), count, 27.0f, advance, 80 ) == 3, "and its second half" );
	Expect( console::NearestCaret( carets.data(), count, 42.47f, advance, 80 ) == 4, "the text's end" );
	Expect( console::NearestCaret( carets.data(), count, 42.47f + 3.4f * advance, advance, 80 ) == 7,
		"past the text the columns go on at the font's advance" );
	Expect( console::NearestCaret( carets.data(), count, 10000.0f, advance, 80 ) == 80, "up to the row's end" );
	Expect( console::NearestCaret( carets.data(), count, 10000.0f, 0.0f, 80 ) == 4, "with no advance, the text's end" );
	Expect( console::NearestCaret( nullptr, 0, 10.0f, advance, 80 ) == 0, "no carets, the start" );

	Expect( Near( console::CaretAt( carets.data(), count, 0, advance ), 0.0f ), "column 0 starts at the run" );
	Expect( Near( console::CaretAt( carets.data(), count, 3, advance ), 32.86f ), "a column inside the text starts at its caret" );
	Expect( Near( console::CaretAt( carets.data(), count, 6, advance ), 42.47f + 2 * advance ), "past the text, at the advance" );
	// Every column's start hit-tests back to that column.
	for ( int column = 0; column < 12; ++column ) {
		const float x = console::CaretAt( carets.data(), count, column, advance );
		Expect( console::NearestCaret( carets.data(), count, x + 0.01f, advance, 80 ) == column,
			"a click at a column's start is that column" );
	}
}

static void TestThumb() {
	float top = -1.0f, size = -1.0f;
	console::ThumbPercent( 20, 10, 0.5f, 6.0f, top, size );
	Expect( Near( top, 0.0f ) && Near( size, 100.0f ), "a list that fits fills its track" );
	console::ThumbPercent( 20, 100, 0.0f, 6.0f, top, size );
	Expect( Near( top, 0.0f ) && Near( size, 20.0f ), "the thumb is the share in view, at the head" );
	console::ThumbPercent( 20, 100, 1.0f, 6.0f, top, size );
	Expect( Near( top, 80.0f ) && Near( size, 20.0f ), "and at the foot it reaches the track's end" );
	console::ThumbPercent( 20, 100, 0.5f, 6.0f, top, size );
	Expect( Near( top, 40.0f ), "halfway, halfway down the free track" );
	console::ThumbPercent( 10, 768, 1.0f, 6.0f, top, size );
	Expect( Near( size, 6.0f ) && Near( top, 94.0f ), "a long scrollback keeps the least thumb" );
	console::ThumbPercent( 20, 100, 7.0f, 6.0f, top, size );
	Expect( Near( top, 80.0f ), "a position past the foot is the foot" );
	console::ThumbPercent( 20, 100, -1.0f, 6.0f, top, size );
	Expect( Near( top, 0.0f ), "and before the head, the head" );
}

static void TestPanel() {
	Expect( Near( console::PanelHeight( 0.5f, 0.0f ), 360.0f ), "con_height 0.5 drops the panel half the view" );
	Expect( Near( console::PanelHeight( 1.0f, 0.0f ), 720.0f ), "a full console fills the view" );
	Expect( Near( console::PanelHeight( 0.8f, 420.0f ), 420.0f ), "the on-screen keyboard's top stops it" );
	Expect( Near( console::PanelHeight( 0.3f, 420.0f ), 216.0f ), "a shorter console is left as it is" );
	Expect( Near( console::PanelHeight( 0.05f, 0.0f ), console::RETAINED_MIN_PANEL ), "the edit line and a row always show" );
	Expect( Near( console::PanelHeight( 3.0f, 0.0f ), 720.0f ), "never past the view" );
}

static void TestColours() {
	Expect( console::PackColour( 1.0f, 0.0f, 0.0f ) == 0xFF0000, "red packs as 0xFF0000" );
	Expect( console::PackColour( 0.2f, 0.6f, 1.0f ) == 0x3399FF, "the console's blue" );
	Expect( console::PackColour( -1.0f, 2.0f, 0.5f ) == 0x00FF80, "channels clamp, and round" );
	// The document unpacks it as floor(c / 65536), floor(c / 256) mod 256, c mod 256.
	const int packed = console::PackColour( 0.94f, 0.62f, 0.05f );
	const int red = packed / 65536, green = ( packed / 256 ) - red * 256, blue = packed - ( packed / 256 ) * 256;
	Expect( red == 240 && green == 158 && blue == 13, "and the document's arithmetic takes it apart again" );
	Expect( static_cast<float>( 0xFFFFFF ) == 16777215.0f, "every packed colour is exact in a float state" );
}

static void TestLogRows() {
	Expect( console::LogRowLine( 10.0f ) == 10, "integer displayLine keeps that row at the foot" );
	Expect( console::LogRowLine( 10.01f ) == 11 && console::LogRowLine( 10.99f ) == 11,
		"fractional displayLine puts ceil(displayLine) at the foot" );

	// 17.25 rows tall: only 17 whole rows are published; a 0.75-row smooth-scroll
	// shift lowers the stack so an 18th row fits wholly inside the log box.
	Expect( console::VisibleLogSlots( 276.0f, 16.0f, 0.0f, console::RETAINED_ROWS ) == 17,
		"a partial row at the top of the log is not published" );
	Expect( console::VisibleLogSlots( 276.0f, 16.0f, 0.75f, console::RETAINED_ROWS ) == 18,
		"a smooth-scroll shift brings the next whole row inside the log" );
	Expect( console::VisibleLogSlots( 2000.0f, 16.0f, 0.0f, console::RETAINED_ROWS ) == console::RETAINED_ROWS,
		"visible slots cap at the document's row count" );
	Expect( console::VisibleLogSlots( 276.0f, 0.0f, 0.0f, console::RETAINED_ROWS ) == 0,
		"zero row height publishes no rows" );

	// Foot at 200, rowH = 16, slots 0..9. Upper half of slot 0 (y = 185, 0.94 rows
	// above foot) must stay slot 0 rather than rounding up to slot 1.
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 199.9f, 0, 9 ) == 0, "just above the foot is slot 0" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 185.0f, 0, 9 ) == 0, "upper half of slot 0 stays in slot 0" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 183.9f, 0, 9 ) == 1, "crossing into slot 1 selects slot 1" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 40.0f, 0, 9 ) == 9, "top edge clamps to the highest drawn slot" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 10.0f, 0, 9 ) == 9, "dragging above the log clamps to top slot" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 250.0f, 0, 9 ) == 0, "dragging below the log clamps to foot slot" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.0f, 195.0f, 1, 9 ) == 1, "backscroll marker row clamps to minSlot 1" );

	// Smooth scroll: displayLine = 49.25 -> rowLine = 50, scrollOffset = 0.75.
	// Row 50 (slot 0) spans [196, 212]; row 49 (slot 1) spans [180, 196].
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.75f, 198.0f, 0, 9 ) == 0, "smooth-scrolled foot row hit-tests slot 0" );
	Expect( console::LogSlotFromY( 200.0f, 16.0f, 0.75f, 194.0f, 0, 9 ) == 1, "smooth-scrolled row above hit-tests slot 1" );
}

static void TestCompletionCard() {
	// 8 rows + 2*4 pad = 168 dp without footer; + 22 dp = 190 dp with footer.
	Expect( Near( console::CompletionCardHeight( 8, false ), 168.0f ), "8 completion rows without footer" );
	Expect( Near( console::CompletionCardHeight( 8, true ), 190.0f ), "8 completion rows with metadata footer" );
	Expect( Near( console::CompletionCardHeight( 0, true ), 0.0f ), "zero rows collapses the completion card" );

	// Full height console (360 - 78 = 282 dp available) fits all 8 rows plus footer.
	Expect( console::MaxVisibleCompletionRows( 282.0f, true, 8 ) == 8, "normal panel fits all 8 rows with footer" );
	// Reduced height console (con_height 0.2 -> 144 - 78 = 66 dp available):
	// 2 rows without footer (48 dp) or 1 row with footer (50 dp), never overflowing.
	Expect( console::MaxVisibleCompletionRows( 66.0f, false, 8 ) == 2, "reduced panel fits 2 rows without footer" );
	Expect( console::MaxVisibleCompletionRows( 66.0f, true, 8 ) == 1, "reduced panel fits 1 row with footer" );
	Expect( console::MaxVisibleCompletionRows( 18.0f, false, 8 ) == 0, "tiny panel reports zero rows cleanly" );
}

int main() {
	TestSegments();
	TestCarets();
	TestThumb();
	TestPanel();
	TestColours();
	TestLogRows();
	TestCompletionCard();
	if ( failures != 0 ) {
		std::fprintf( stderr, "console presentation: %d failure(s)\n", failures );
		return 1;
	}
	std::printf( "console presentation: all checks passed\n" );
	return 0;
}
