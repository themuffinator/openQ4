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




#include "Session_local.h"
#include "ConsoleCompletion.h"
#include "ConsoleInput.h"
#include "ConsolePresentation.h"
#include "DiagnosticSafeArea.h"
#include "NativeInputPublications.h"
#include "../sys/KeyEventMetadata.h"
#include "../ui/PointerCursor.h"
#ifndef ID_DEDICATED
#include "../ui/UserInterfaceRetained.h"
#endif
#include <string>
#include <unordered_map>
#include <vector>

void SCR_DrawTextLeftAlign( float &y, const char *text, ... ) id_attribute((format(printf,2,3)));
void SCR_DrawTextRightAlign( float &y, const char *text, ... ) id_attribute((format(printf,2,3)));

#define	NUM_CON_TIMES			4
#define	CON_TEXTSIZE			0x30000
#define CON_DEFAULT_LINE_WIDTH	78
#define CON_MIN_LINE_WIDTH		8
#define CON_LINE_STRIDE			256
#define	CON_MAX_TOTAL_LINES		(CON_TEXTSIZE / CON_LINE_STRIDE)
#define CON_HISTORY_MAX_CHARS	(CON_TEXTSIZE * 8)
// openQ4: the history is trimmed back to CON_HISTORY_MAX_CHARS once it has run
// this far past it, and its buffer is reserved to hold that plus one long line
#define CON_HISTORY_TRIM_SLACK	(CON_HISTORY_MAX_CHARS / 8)
#define CON_HISTORY_RESERVE		(CON_HISTORY_MAX_CHARS + CON_HISTORY_TRIM_SLACK + 4096)
#define CON_SCROLLBAR_BASE_WIDTH		2.0f
#define CON_SCROLLBAR_HOVER_GROW		3.0f
#define CON_SCROLLBAR_HIT_PAD			5.0f
#define CON_SCROLLBAR_SIDE_PAD			2.0f
#define CON_SCROLLBAR_MIN_THUMB			18.0f
#define CON_SCROLLBAR_LERP_SPEED		12.0f
#define CON_SELECTION_ALPHA				0.35f
#define CON_COMPLETION_MAX_MATCHES		oq4completion::MAX_MATCHES
#define CON_COMPLETION_MAX_FUZZY_MATCHES	oq4completion::MAX_FUZZY_MATCHES
#define CON_COMPLETION_MAX_VISIBLE		8
#define CON_TEXT_DRAG_THRESHOLD			4.0f

#define	COMMAND_HISTORY			64
static const char *kConsoleHistoryFileName = "consolehistory.dat";

static const idVec4 kConsoleBorderColor( 0.9411765f, 0.6196079f, 0.0509804f, 1.0f ); // #f09e0d
static const idVec4 kConsoleVersionColor( 0.4509804f, 0.4509804f, 0.4509804f, 1.0f ); // #737373
static const idVec4 kConsoleBackgroundColor( 0.0f, 0.0f, 0.0f, 1.0f );
static const idVec4 kConsolePopupTextColor( 1.0f, 1.0f, 1.0f, 0.95f );
static const idVec4 kConsolePopupValueColor( 0.96862745f, 0.85882353f, 0.6117647f, 0.8f );
static const idVec4 kConsoleSelectionColor( 0.9411765f, 0.6196079f, 0.0509804f, CON_SELECTION_ALPHA );

// the console will query the cvar and command systems for
// command completion information

enum consoleFocus_t {
	CON_FOCUS_INPUT,
	CON_FOCUS_LOG
};

class idConsoleLocal : public idConsole {
public:
	virtual	void		Init( void );
	virtual void		Shutdown( void );
	virtual	void		LoadGraphics( void );
	virtual	bool		ProcessEvent( const sysEvent_t *event, bool forceAccept );
	virtual	bool		Active( void );
	bool NativeInputBlocked() const noexcept { return keyCatching; }
	virtual	void		ClearNotifyLines( void );
	virtual	void		Close( void );
	virtual void		SetProcFileOutOfDate( bool state );
	virtual void		SetAASFileOutOfDate( bool state );
	virtual	void		SetMousePosition( float x, float y );
	void				OpenForInput( bool reduced );
	virtual	void		Print( const char *text );
	virtual	void		Draw( bool forceFullScreen );

	void				Dump( const char *toFile );
	void				Clear();
	void				UpdateLayoutMetrics( bool force = false );

	int					GetLineWidth( void ) const { return lineWidth; }

	// openQ4 (PAD-05): the on-screen keyboard typing into the console.
	int					KeyboardPreference( void ) const { return keyboardPreference; }
	void				SetKeyboard( bool shown, float top ) { keyboardShown = shown; keyboardTop = top; }
	void				KeyboardKey( int key, int character );
	void				PointerPosition( float &px, float &py ) { EnsureMouseInitialized(); px = mouseX; py = mouseY; }
	void				ToggleFromCommand( void ) {
		if ( keyCatching ) {
			CloseFromInput();
		} else if ( session == NULL || !session->IsMainMenuIntroPlaying() ) {
			OpenForInput( false );
		}
	}
	float				GetSmallCharWidth( void ) const { return smallCharWidth; }
	float				GetBigCharWidth( void ) const { return bigCharWidth; }

	//============================

	const idMaterial *	charSetShader;

private:
	bool				InputKeyDownEvent( int key );
	bool				MouseKeyEvent( int key, bool down );
	void				MouseMoveEvent( int dx, int dy );
	void				KeyDownEvent( int key );

	void				Linefeed();

	void				ClampDisplay( void );
	void				UpdateFrameTime( void );
	void				UpdateCaretBlink( void );
	void				CloseFromInput( void );
	void				RecallHistoryLine( int line );
	void				UpdateDisplayLine( void );
	float				GetOpenFraction( bool reduced ) const;
	int					GetFooterRows( void ) const;
	int					GetLogRowCount( void ) const;
	bool				GetScrollRange( int &minDisplay, int &maxDisplay, int *filled = NULL ) const;
	void				GetConsoleRect( float &x, float &y, float &w, float &h ) const;
	bool				IsPointInConsoleRect( float x, float y ) const;
	void				GetLogAreaRect( float &x, float &y, float &w, float &h ) const;
	bool				GetInputAreaRect( float &x, float &y, float &w, float &h ) const;
	void				GetInputDrawInfo( int &prestep, int &drawLen ) const;
	int					GetInputCursorFromMouse( void ) const;
	bool				GetLogPositionFromMouse( int &line, int &column ) const;
	void				EnsureMouseInitialized( void );
	void				UpdateScrollbarHoverValue( float &hoverFrac, bool dragging, bool hot ) const;
	void				GetScrollbarFrameGeometry( float areaX, float areaW, float areaY, float areaH, float hoverFrac,
							float &trackX, float &trackY, float &trackW, float &trackH, float *hitX = NULL, float *hitW = NULL ) const;
	void				GetScrollbarThumbGeometry( float trackY, float trackH, int visibleCount, int filled, float displayFrac,
							float &thumbY, float &thumbH ) const;
	bool				GetScrollbarGeometry( float hoverFrac, float &trackX, float &trackY, float &trackW, float &trackH,
							float &thumbY, float &thumbH, float *hitX = NULL, float *hitW = NULL ) const;
	bool				GetCompletionPopupGeometry( float &popupX, float &popupY, float &popupW, float &popupH,
							int &first, int &visibleCount );
	bool				IsPointInCompletionPopup( float x, float y );
	bool				GetCompletionScrollbarGeometry( float hoverFrac, float &trackX, float &trackY, float &trackW, float &trackH,
							float &thumbY, float &thumbH, float *hitX = NULL, float *hitW = NULL );
	bool				GetCompletionSelectionFromMouse( int &selection );
	void				SetScrollbarDisplayFraction( float frac );
	void				UpdateScrollbarDrag( void );
	void				SetCompletionScrollFraction( float frac );
	void				UpdateCompletionScrollbarDrag( void );
	void				UpdateScrollbarHover( void );
	void				UpdateCompletionScrollbarHover( void );

	void				ClearInputSelection( void );
	bool				HasInputSelection( void ) const;
	void				GetInputSelectionRange( int &start, int &end ) const;
	void				DeleteInputRange( int start, int end );
	void				DeleteInputSelection( void );
	int					SeekWordCursor( int cursor, int direction ) const;
	void				SetInputCursor( int cursor, bool keepSelection );
	void				SelectAllInput( void );
	void				InsertInputChar( int ch );
	int					BuildInputSelectionText( char *buffer, int bufferSize ) const;
	void				CopyInputSelection( void ) const;
	void				CutInputSelection( void );
	void				PasteClipboardToInput( void );
	void				InsertInputTextAt( const char *text, int cursor );

	int					CompareLogPosition( int line1, int column1, int line2, int column2 ) const;
	void				ClampLogPosition( int &line, int &column ) const;
	void				ClearLogSelection( void );
	bool				HasLogSelection( void ) const;
	void				GetLogSelectionRange( int &startLine, int &startColumn, int &endLine, int &endColumn ) const;
	void				SetLogCursor( int line, int column, bool keepSelection );
	int					BuildLogSelectionText( char *buffer, int bufferSize ) const;
	void				SelectAllLog( void );
	void				CopyLogSelection( void ) const;
	void				CopySelection( void ) const;
	void				ScrollToLogCursor( void );
	void				MoveLogCursorByChars( int delta, bool keepSelection );
	void				MoveLogCursorByLines( int delta, bool keepSelection );
	void				MoveLogCursorToBoundary( bool toStart, bool wholeLog, bool keepSelection );
	bool				HandleLogSelectionKey( int key );
	bool				IsInputSelectionHit( int cursor ) const;
	bool				IsLogSelectionHit( int line, int column ) const;

	void				ClearTextDragState( void );
	bool				BeginTextDrag( bool fromInput );
	void				UpdateTextDragTarget( void );
	void				FinishTextDrag( void );

	void				InvalidateCompletionState( void );
	void				RebuildCompletionState( void );
	void				DismissCompletionPopup( void );
	bool				CompletionPopupEnabled( void ) const;
	bool				HasActiveCompletionPopup( void ) const;
	int					GetCompletionVisibleCount( void ) const;
	void				ClampCompletionScroll( bool keepSelectionVisible );
	void				MoveCompletionSelection( int delta );
	void				RefreshCompletionState( void );
	int					MeasureCompletionPopupChars( void ) const;
	void				ApplySelectedCompletion( int direction );
	bool				EnterAcceptsCompletion( void );
	bool				IsCurrentSegmentCompletionMatch( const char *match ) const;
	bool				ShouldHideMatchedCompletionPopup( void ) const;
	bool				GetCompletionCvarInfo( const char *match, char *value, int valueSize, bool *modified ) const;
	bool				ExtractCompletionCandidateToken( const char *candidateLine, char *token, int tokenSize ) const;
	void				ResolveCompletionReplacementRange( const char *fullSegment, int fullLen, int relativeCursor, int segmentStart,
							int &replaceOffset, int &replaceLength, int &replaceArgIndex, bool &firstArg ) const;
	int					FindCompletionSegmentBoundary( int cursor, bool findStart ) const;
	void				GetCompletionSegment( int cursor, int &segmentStart, int &segmentEnd ) const;
public:
	bool				CollectCompletionMatch( const char *match );
	void				SortCompletionMatches( void );
private:

	void				PageUp();
	void				PageDown();
	void				Top();
	void				Bottom();
	int					GetScrollStep( int lines = -1 ) const;

	void				DrawSolidRect( float x, float y, float w, float h, const idVec4 &color, float alphaScale = 1.0f ) const;
	void				DrawScrollbarVisual( float trackX, float trackY, float trackW, float trackH,
							float thumbY, float thumbH, float hoverFrac, float alphaScale, const idVec4 &lineColor ) const;
	void				DrawInputSelection( float x, float y, int prestep, int drawLen ) const;
	void				DrawLogSelectionRow( int line, float y ) const;
	void				DrawInputText( float x, float y, bool showCursor ) const;
	void				DrawInputDropCursor( float x, float y ) const;
	void				DrawCompletionPopup( void );
	void				DrawScrollbar( void );
	void				DrawMouseCursor( void );
	void				DrawInput();
	void				DrawNotify();
	void				DrawSolidConsole( float frac );

	// openQ4: the retained presentation (guis/console.rui, ConsolePresentation.h).
	struct retainedLayout_t {
		bool			valid;				// the boxes below come from a laid-out panel
		float			dpX, dpY;			// virtual units per dp
		float			panel[4], log[4], row0[4], input[4], keys[4], scroll[4], comp[4], compScroll[4];
		float			logAdvance, inputAdvance;	// a column of the log's and the edit line's fonts
	};
	bool				RetainedPresentation( void );
	bool				DrawRetained( float open, bool forced );
	void				PublishRetained( float open, bool forced );
	void				PublishRetainedRuns( const char *prefix, const std::string &utf8, const int *colours, int count );
	void				ReadRetainedLayout( void );
	bool				GetRetainedRect( const float *box, float &x, float &y, float &w, float &h ) const;
	int					RetainedLineText( int line, std::string &utf8, int *colours ) const;
	bool				RetainedCarets( const char *node, const std::string &text, std::vector<float> &carets ) const;
	int					RetainedLogColumn( int line, float x ) const;
	int					RetainedInputColumn( float x ) const;
	int					InputWidthInChars( void ) const;
#ifndef ID_DEDICATED
	void				PublishString( const char *name, const char *value );
	void				PublishNumber( const char *name, float value );
	void				PublishBool( const char *name, bool value );
#endif

	void				SetDisplayFraction( float frac );
	void				UpdateDisplayFraction( void );
	short *				LinePtr( int line );
	const short *		LinePtr( int line ) const;
	void				PrintToBuffer( const char *txt, bool markNotifyTime );
	void				RebuildBufferFromHistory( void );
	void				LoadCommandHistory( void );
	void				SaveCommandHistory( void );

	//============================

	bool				keyCatching;
	bool				procFileOutOfDate;
	bool				aasFileOutOfDate;

	short				text[CON_TEXTSIZE];
	int					current;		// line where next message will be printed
	int					x;				// offset in current line for next print
	int					display;		// bottom of console displays this line
	float				displayLine;	// smoothed display row for scrollback
	double				frameClock;		// Sys_GetClockTicks at the last Draw
	float				frameSeconds;	// wall time since the Draw before it
	double				caretClock;		// seconds since the edit line last changed
	int					caretCursor;	// the edit line as the caret blink last saw it
	int					caretLength;
	int					caretAnchor;
	bool				caretOverstrike;

	float				displayFrac;	// approaches finalFrac at scr_conspeed
	float				finalFrac;		// 0.0 to 1.0 lines of console to display
	int					fracTime;		// time of last displayFrac update

	int					vislines;		// in scanlines

	int					times[NUM_CON_TIMES];	// cls.realtime time the line was generated
									// for transparent notify lines
	idVec4				color;

	idEditField			historyEditLines[COMMAND_HISTORY];

	int					nextHistoryLine;// the last line in the history buffer, not masked
	int					historyLine;	// the line being displayed from history buffer
									// will be <= nextHistoryLine
	bool				commandHistoryLoaded;
	idEditField			historyDraft;	// the line being typed, kept while history is browsed
	int					completionRebuildHold;	// > 0 while a paste or drop inserts its characters

	idEditField			consoleField;
	int					inputSelectionAnchor;
	int					logSelectionAnchorLine;
	int					logSelectionAnchorColumn;
	int					logSelectionLine;
	int					logSelectionColumn;
	float				mouseX;
	float				mouseY;
	float				scrollbarHover;
	float				scrollbarDragOffset;
	float				completionScrollbarHover;
	float				completionScrollbarDragOffset;
	int					completionCount;
	int					completionSelection;
	int					completionScroll;
	int					completionSegmentStart;
	int					completionSegmentEnd;
	int					completionReplaceArgIndex;
	int					completionReplaceOffset;
	int					completionReplaceLength;
	int					completionSnapshotCursor;
	int					completionPopupChars;	// widest row, measured when the list is rebuilt
	bool				completionAppendSpace;
	bool				completionPrependSlash;
	bool				completionPopupVisible;
	bool				completionSnapshotValid;
	bool				mouseInitialized;
	bool				scrollbarDragging;
	bool				completionScrollbarDragging;
	bool				inputSelecting;
	bool				logSelecting;
	bool				textDragPending;
	bool				textDragging;
	bool				textDragFromInput;
	bool				textDragTargetInput;
	int					textDragSourceStart;
	int					textDragSourceEnd;
	int					textDragDropCursor;
	int					textDragTextLength;
	float				textDragStartMouseX;
	float				textDragStartMouseY;
	consoleFocus_t		focus;
	char				completionSnapshotBuffer[MAX_EDIT_LINE];
	char				completionMatches[CON_COMPLETION_MAX_MATCHES][MAX_EDIT_LINE];
	oq4completion::CandidateIndex<CON_COMPLETION_MAX_MATCHES>	completionMatchIndex;
	char				textDragText[MAX_EDIT_LINE];

	int					lineWidth;
	float				smallCharWidth;
	float				bigCharWidth;
	idStr				printHistory;
	char				completionFuzzyNeedle[MAX_EDIT_LINE];

	static idCVar		con_speed;
	static idCVar		con_height;
	static idCVar		con_notifyTime;
	static idCVar		con_noPrint;
	static idCVar		con_scrollSmooth;
	static idCVar		con_scrollSmoothSpeed;
	static idCVar		con_completionPopup;
	static idCVar		con_scrollLines;
	static idCVar		con_retained;

	idUserInterface *	retainedGui;		// guis/console.rui, NULL until the console first draws with it
	bool				retainedUnavailable;	// it is missing or failed: the classic console for the session
	bool				retainedDrawn;		// the panel drew last frame: the pointer uses its layout
	bool				retainedPending;	// state published since the last StateChanged
	bool				retainedNotify;		// notify lines show
	retainedLayout_t	retainedLayout;
	std::unordered_map<std::string, std::string>	retainedState;	// what was last published, by state name
	int					keyboardPreference;	// the keyboard key: -1 hidden, 0 as the input asks, 1 shown
	bool				keyboardShown;		// the on-screen keyboard types into the console
	float				keyboardTop;		// its panel's top, in dp on the 720 dp canvas
	bool				keysHot;			// the pointer is over the keyboard key

	const idMaterial *	whiteShader;
	const idMaterial *	consoleShader;
};

static idConsoleLocal localConsole;
idConsole	*console = &localConsole;

idCVar idConsoleLocal::con_speed( "con_speed", "3", CVAR_SYSTEM, "speed at which the console moves up and down" );
idCVar idConsoleLocal::con_height( "con_height", "0.5", CVAR_FLOAT | CVAR_SYSTEM | CVAR_ARCHIVE,
	"maximum open height fraction for the console", 0.1f, 1.0f );
idCVar idConsoleLocal::con_notifyTime( "con_notifyTime", "3", CVAR_SYSTEM, "time messages are displayed onscreen when console is pulled up" );
#ifdef DEBUG
idCVar idConsoleLocal::con_noPrint( "con_noPrint", "0", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "print on the console but not onscreen when console is pulled up" );
#else
idCVar idConsoleLocal::con_noPrint( "con_noPrint", "1", CVAR_BOOL|CVAR_SYSTEM|CVAR_NOCHEAT, "print on the console but not onscreen when console is pulled up" );
#endif
idCVar idConsoleLocal::con_scrollSmooth( "con_scrollSmooth", "1", CVAR_BOOL | CVAR_SYSTEM | CVAR_ARCHIVE, "smoothly animate console scrollback movements" );
idCVar idConsoleLocal::con_scrollSmoothSpeed( "con_scrollSmoothSpeed", "24", CVAR_FLOAT | CVAR_SYSTEM | CVAR_ARCHIVE, "slowest speed of the scrollback smoothing, in lines per second; longer jumps move faster", 1.0f, 96.0f );
idCVar idConsoleLocal::con_completionPopup( "con_completionPopup", "1", CVAR_BOOL | CVAR_SYSTEM | CVAR_ARCHIVE, "show the live console completion popup while typing" );
idCVar idConsoleLocal::con_scrollLines( "con_scrollLines", "6", CVAR_INTEGER | CVAR_SYSTEM | CVAR_ARCHIVE, "mouse wheel / page scroll step in console lines", 1.0f, 64.0f );
idCVar idConsoleLocal::con_retained( "con_retained", "1", CVAR_BOOL | CVAR_SYSTEM | CVAR_ARCHIVE,
	"draw the console with the retained interface (guis/console.rui) while ui_retained is on; 0 draws the classic character console" );
static idCVar in_ignoreConsoleKey( "in_ignoreConsoleKey", "0", CVAR_BOOL | CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT,
	"ignore the layout console key (~ / ^) so it does not toggle the console and can be bound or typed; Shift+Esc still toggles the console" );

static bool Console_EventHasShift( const sysEvent_t *event ) {
	if ( event != NULL && event->evPtrLength > 0 ) {
		openq4::KeyEventMetadata metadata;
		if ( openq4::DecodeKeyEventMetadata( event->evPtr, static_cast<size_t>( event->evPtrLength ), metadata ) ) {
			return metadata.shift;
		}
	}
	return idKeyInput::IsDown( K_SHIFT );
}

static float Con_GetConsoleXScale( void ) {
	const float baseAspect = 4.0f / 3.0f;
	float xScale = 1.0f;
	// module-only clients publish renderSystem at first boot; early startup
	// prints land before that and use the neutral scale
	if ( renderSystem == NULL ) {
		return xScale;
	}
	const int screenWidth = renderSystem->GetScreenWidth();
	const int screenHeight = renderSystem->GetScreenHeight();

	if ( screenWidth > 0 && screenHeight > 0 ) {
		const float aspect = static_cast<float>( screenWidth ) / static_cast<float>( screenHeight );
		if ( aspect > 0.0f ) {
			// Keep glyph proportions stable for any aspect ratio, including narrow/tall displays.
			xScale = baseAspect / aspect;
		}
	}

	return idMath::ClampFloat( 0.25f, 8.0f, xScale );
}

short *idConsoleLocal::LinePtr( int line ) {
	return text + ( line % CON_MAX_TOTAL_LINES ) * CON_LINE_STRIDE;
}

const short *idConsoleLocal::LinePtr( int line ) const {
	return text + ( line % CON_MAX_TOTAL_LINES ) * CON_LINE_STRIDE;
}

void idConsoleLocal::UpdateLayoutMetrics( bool force ) {
	const int oldLineWidth = lineWidth;
	const float xScale = Con_GetConsoleXScale();
	const float maxSmallCharWidth = SCREEN_WIDTH / static_cast<float>( CON_MIN_LINE_WIDTH + 2 );
	const float maxBigCharWidth = maxSmallCharWidth * ( static_cast<float>( BIGCHAR_WIDTH ) / static_cast<float>( SMALLCHAR_WIDTH ) );
	const float newSmallCharWidth = idMath::ClampFloat( 1.0f, maxSmallCharWidth, SMALLCHAR_WIDTH * xScale );
	const float newBigCharWidth = idMath::ClampFloat( 2.0f, maxBigCharWidth, BIGCHAR_WIDTH * xScale );
	int computedWidth = idMath::FtoiFast( SCREEN_WIDTH / newSmallCharWidth ) - 2;
	// openQ4: the retained panel wraps the log at its own width, in its font
	if ( retainedLayout.valid && retainedLayout.logAdvance > 0.0f ) {
		computedWidth = idMath::FtoiFast( retainedLayout.log[2] / retainedLayout.logAdvance );
	}
	const int newLineWidth = idMath::ClampInt( CON_MIN_LINE_WIDTH, CON_LINE_STRIDE - 1, computedWidth );

	if ( !force &&
		lineWidth == newLineWidth &&
		consoleField.GetWidthInChars() == InputWidthInChars() &&
		idMath::Fabs( smallCharWidth - newSmallCharWidth ) < 0.001f &&
		idMath::Fabs( bigCharWidth - newBigCharWidth ) < 0.001f ) {
		return;
	}

	lineWidth = newLineWidth;
	smallCharWidth = newSmallCharWidth;
	bigCharWidth = newBigCharWidth;

	consoleField.SetWidthInChars( InputWidthInChars() );
	for ( int i = 0; i < COMMAND_HISTORY; ++i ) {
		historyEditLines[i].SetWidthInChars( lineWidth );
	}

	if ( x >= lineWidth ) {
		x = lineWidth - 1;
	}

	if ( current - display >= CON_MAX_TOTAL_LINES ) {
		display = current - CON_MAX_TOTAL_LINES + 1;
	}

	if ( oldLineWidth > 0 && oldLineWidth != lineWidth && printHistory.Length() > 0 ) {
		RebuildBufferFromHistory();
	}
}

struct consoleCompletionCandidate_t {
	char	match[MAX_EDIT_LINE];
	int		category;
	int		primary;
	int		secondary;
	int		tertiary;
};

struct consoleFuzzyCompletionState_t {
	char						needle[MAX_EDIT_LINE];
	int							argIndex;
	int							count;
	consoleCompletionCandidate_t	matches[CON_COMPLETION_MAX_FUZZY_MATCHES];
};

static void Con_LightenColor( const idVec4 &color, float amount, idVec4 &outColor ) {
	const float clampedAmount = idMath::ClampFloat( 0.0f, 1.0f, amount );

	for ( int i = 0; i < 3; ++i ) {
		outColor[i] = color[i] + ( 1.0f - color[i] ) * clampedAmount;
	}
	outColor[3] = color[3];
}

static int Con_CompletionLower( int ch ) {
	return tolower( static_cast<unsigned char>( ch ) );
}

static bool Con_IsCompletionWordChar( int ch ) {
	ch = static_cast<unsigned char>( ch );
	return ( ( ch >= 'a' && ch <= 'z' ) ||
		( ch >= 'A' && ch <= 'Z' ) ||
		( ch >= '0' && ch <= '9' ) );
}

static bool Con_IsCompletionBoundary( const char *match, int index ) {
	if ( index <= 0 ) {
		return true;
	}

	return !Con_IsCompletionWordChar( match[index - 1] );
}

static bool Con_FindSubstringCompletion( const char *match, const char *needle, int *outPos, bool *outBoundary ) {
	const int needleLen = idLib::SizeToInt( strlen( needle ), "Con_FindSubstringCompletion" );
	int bestPos = -1;
	bool bestBoundary = false;

	if ( needleLen < 2 ) {
		return false;
	}

	for ( int i = 0; match[i] != '\0'; ++i ) {
		if ( idStr::Icmpn( match + i, needle, needleLen ) != 0 ) {
			continue;
		}

		const bool boundary = Con_IsCompletionBoundary( match, i );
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

	if ( outPos != NULL ) {
		*outPos = bestPos;
	}
	if ( outBoundary != NULL ) {
		*outBoundary = bestBoundary;
	}
	return true;
}

static bool Con_FindSubsequenceCompletion( const char *match, const char *needle, int *outStart, int *outGapScore, bool *outBoundary ) {
	int start = -1;
	int previous = -1;
	int gapScore = 0;
	int needleIndex = 0;

	if ( needle[0] == '\0' || needle[1] == '\0' ) {
		return false;
	}

	for ( int i = 0; match[i] != '\0' && needle[needleIndex] != '\0'; ++i ) {
		if ( Con_CompletionLower( match[i] ) != Con_CompletionLower( needle[needleIndex] ) ) {
			continue;
		}

		if ( start < 0 ) {
			start = i;
		}
		if ( previous >= 0 ) {
			gapScore += i - previous - 1;
		}
		previous = i;
		++needleIndex;
	}

	if ( needle[needleIndex] != '\0' ) {
		return false;
	}

	if ( outStart != NULL ) {
		*outStart = start;
	}
	if ( outGapScore != NULL ) {
		*outGapScore = gapScore;
	}
	if ( outBoundary != NULL ) {
		*outBoundary = Con_IsCompletionBoundary( match, start );
	}
	return true;
}

static int Con_BoundedCompletionDistance( const char *needle, int needleLen, const char *candidate, int candidateLen, int maxDistance ) {
	int prevPrev[MAX_EDIT_LINE + 1];
	int prev[MAX_EDIT_LINE + 1];
	int curr[MAX_EDIT_LINE + 1];

	if ( needleLen < 1 || candidateLen < 1 || needleLen > MAX_EDIT_LINE || candidateLen > MAX_EDIT_LINE ) {
		return maxDistance + 1;
	}

	if ( idMath::Abs( needleLen - candidateLen ) > maxDistance ) {
		return maxDistance + 1;
	}

	for ( int j = 0; j <= candidateLen; ++j ) {
		prevPrev[j] = j;
		prev[j] = j;
	}

	for ( int i = 1; i <= needleLen; ++i ) {
		int rowMin;

		curr[0] = i;
		rowMin = curr[0];

		for ( int j = 1; j <= candidateLen; ++j ) {
			const int cost = ( Con_CompletionLower( needle[i - 1] ) == Con_CompletionLower( candidate[j - 1] ) ) ? 0 : 1;
			int best = prev[j] + 1;

			if ( curr[j - 1] + 1 < best ) {
				best = curr[j - 1] + 1;
			}
			if ( prev[j - 1] + cost < best ) {
				best = prev[j - 1] + cost;
			}
			if ( i > 1 && j > 1 &&
				Con_CompletionLower( needle[i - 1] ) == Con_CompletionLower( candidate[j - 2] ) &&
				Con_CompletionLower( needle[i - 2] ) == Con_CompletionLower( candidate[j - 1] ) &&
				prevPrev[j - 2] + 1 < best ) {
				best = prevPrev[j - 2] + 1;
			}

			curr[j] = best;
			if ( best < rowMin ) {
				rowMin = best;
			}
		}

		if ( rowMin > maxDistance ) {
			return maxDistance + 1;
		}

		memcpy( prevPrev, prev, ( candidateLen + 1 ) * sizeof( prevPrev[0] ) );
		memcpy( prev, curr, ( candidateLen + 1 ) * sizeof( prev[0] ) );
	}

	return prev[candidateLen];
}

static int Con_GetMaxCompletionDistance( int needleLen ) {
	if ( needleLen <= 3 ) {
		return 1;
	}
	if ( needleLen <= 6 ) {
		return 2;
	}
	return 3;
}

static int Con_FindBestCompletionDistance( const char *match, const char *needle, int maxDistance, int *outStart, bool *outBoundary ) {
	const int needleLen = idLib::SizeToInt( strlen( needle ), "Con_FindBestCompletionDistance" );
	const int matchLen = idLib::SizeToInt( strlen( match ), "Con_FindBestCompletionDistance" );
	const int minWindowLen = Max( 1, needleLen - maxDistance );
	const int maxWindowLen = needleLen + maxDistance;
	int bestDistance = maxDistance + 1;
	int bestStart = -1;
	bool bestBoundary = false;

	if ( needleLen < 3 || matchLen < 1 ) {
		return -1;
	}

	for ( int start = 0; start < matchLen; ++start ) {
		if ( bestDistance == 0 && bestBoundary ) {
			break;
		}
		const int candidateMaxLen = matchLen - start;
		const bool boundary = Con_IsCompletionBoundary( match, start );
		if ( bestDistance == 0 && !boundary ) {
			continue;
		}

		for ( int windowLen = minWindowLen; windowLen <= maxWindowLen && windowLen <= candidateMaxLen; ++windowLen ) {
			int limit = maxDistance;
			if ( bestDistance <= maxDistance ) {
				limit = ( boundary && !bestBoundary ) ? bestDistance : ( bestDistance - 1 );
			}
			if ( limit < 0 ) {
				break;
			}
			const int distance = Con_BoundedCompletionDistance( needle, needleLen, match + start, windowLen, limit );
			if ( distance > limit ) {
				continue;
			}

			if ( distance < bestDistance ||
				( distance == bestDistance && boundary && !bestBoundary ) ||
				( distance == bestDistance && boundary == bestBoundary && start < bestStart ) ) {
				bestDistance = distance;
				bestStart = start;
				bestBoundary = boundary;
				if ( bestDistance == 0 && bestBoundary ) {
					break;
				}
			}
		}
	}

	if ( bestDistance > maxDistance ) {
		return -1;
	}

	if ( outStart != NULL ) {
		*outStart = bestStart;
	}
	if ( outBoundary != NULL ) {
		*outBoundary = bestBoundary;
	}
	return bestDistance;
}

static bool Con_BuildFuzzyCompletionMatch( const char *match, const char *needle, consoleCompletionCandidate_t &outCandidate ) {
	int pos;
	int start;
	int metric;
	bool boundary;

	if ( match == NULL || match[0] == '\0' || needle == NULL || needle[0] == '\0' ) {
		return false;
	}

	idStr::Copynz( outCandidate.match, match, sizeof( outCandidate.match ) );
	outCandidate.secondary = idLib::SizeToInt( strlen( match ), "Con_BuildFuzzyCompletionMatch" );
	outCandidate.tertiary = 0;

	if ( Con_FindSubstringCompletion( match, needle, &pos, &boundary ) ) {
		outCandidate.category = boundary ? 0 : 1;
		outCandidate.primary = pos;
		outCandidate.tertiary = pos;
		return true;
	}

	if ( Con_FindSubsequenceCompletion( match, needle, &start, &metric, &boundary ) ) {
		outCandidate.category = boundary ? 2 : 3;
		outCandidate.primary = metric;
		outCandidate.tertiary = start;
		return true;
	}

	const int maxDistance = Con_GetMaxCompletionDistance(
		idLib::SizeToInt( strlen( needle ), "Con_BuildFuzzyCompletionMatch" ) );
	metric = Con_FindBestCompletionDistance( match, needle, maxDistance, &start, &boundary );
	if ( metric >= 0 ) {
		outCandidate.category = boundary ? 4 : 5;
		outCandidate.primary = metric;
		outCandidate.tertiary = start;
		return true;
	}

	return false;
}

static int Con_CompareFuzzyCompletionMatches( const void *lhs, const void *rhs ) {
	const consoleCompletionCandidate_t &a = *reinterpret_cast<const consoleCompletionCandidate_t *>( lhs );
	const consoleCompletionCandidate_t &b = *reinterpret_cast<const consoleCompletionCandidate_t *>( rhs );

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
	return idStr::Icmp( a.match, b.match );
}

/*
================
Con_ExtractCompletionCandidateToken

Candidate lines hold a whole command, such as "com_maxfps 120"; the popup shows
and inserts only the token at argIndex. A command token loses its leading slash.
================
*/
static bool Con_ExtractCompletionCandidateToken( const char *candidateLine, int argIndex, char *token, int tokenSize ) {
	idCmdArgs args;
	const char *candidateToken;

	if ( token != NULL && tokenSize > 0 ) {
		token[0] = '\0';
	}

	if ( candidateLine == NULL || candidateLine[0] == '\0' || token == NULL || tokenSize <= 0 ) {
		return false;
	}

	args.TokenizeString( candidateLine, false );
	if ( args.Argc() <= 0 ) {
		return false;
	}

	if ( argIndex >= 0 && argIndex < args.Argc() ) {
		candidateToken = args.Argv( argIndex );
	} else if ( args.Argc() == 1 ) {
		candidateToken = args.Argv( 0 );
	} else {
		return false;
	}

	if ( candidateToken == NULL || candidateToken[0] == '\0' ) {
		return false;
	}

	if ( argIndex == 0 && ( candidateToken[0] == '\\' || candidateToken[0] == '/' ) ) {
		++candidateToken;
	}

	if ( candidateToken[0] == '\0' ) {
		return false;
	}

	idStr::Copynz( token, candidateToken, tokenSize );
	return true;
}

static bool Con_CollectCompletionMatchCallback( const char *match, void *context ) {
	return reinterpret_cast<idConsoleLocal *>( context )->CollectCompletionMatch( match );
}

static bool Con_CollectFuzzyCompletionMatchCallback( const char *match, void *context ) {
	consoleFuzzyCompletionState_t *state = reinterpret_cast<consoleFuzzyCompletionState_t *>( context );
	consoleCompletionCandidate_t candidate;
	char token[MAX_EDIT_LINE];

	if ( state == NULL ) {
		return true;
	}

	// Argument candidates are whole lines. Score and keep only the argument
	// being completed, as the prefix path does; a suggestion holding the whole
	// line would put the command in place of the token a second time.
	if ( state->argIndex > 0 ) {
		if ( !Con_ExtractCompletionCandidateToken( match, state->argIndex, token, sizeof( token ) ) ) {
			return true;
		}
		match = token;
	}

	if ( !Con_BuildFuzzyCompletionMatch( match, state->needle, candidate ) ) {
		return true;
	}

	for ( int i = 0; i < state->count; ++i ) {
		if ( idStr::Icmp( state->matches[i].match, candidate.match ) != 0 ) {
			continue;
		}

		if ( Con_CompareFuzzyCompletionMatches( &candidate, &state->matches[i] ) < 0 ) {
			state->matches[i] = candidate;
		}
		return true;
	}

	if ( state->count < CON_COMPLETION_MAX_FUZZY_MATCHES ) {
		state->matches[state->count++] = candidate;
		return true;
	}

	int worst = 0;
	for ( int i = 1; i < state->count; ++i ) {
		if ( Con_CompareFuzzyCompletionMatches( &state->matches[worst], &state->matches[i] ) < 0 ) {
			worst = i;
		}
	}

	if ( Con_CompareFuzzyCompletionMatches( &candidate, &state->matches[worst] ) < 0 ) {
		state->matches[worst] = candidate;
	}

	return true;
}

/*
================
Con_ConsoleCellForCodePoint

The console sheet is 256 cells indexed by codepage byte, not by code point - see
R_BuildConsoleFontAtlas for why that stayed. Text reaching the console is UTF-8,
so a code point has to be mapped onto a cell of whichever codepage the sheet was
last built for; the sheet is rebuilt whenever that changes, so a Russian session
gets Cyrillic cells and a Polish one gets Polish cells.

Returns false for a character the active codepage cannot express. Callers draw a
question mark for those rather than nothing: a silently dropped character in a
console line reads as a bug in whatever printed it.
================
*/
static bool Con_ConsoleCellForCodePoint( unsigned int codePoint, int &cell ) {
	unsigned char mapped = 0;
	if ( LangDict_ByteForCodePoint( codePoint, mapped ) ) {
		cell = mapped;
		return true;
	}

	const char *fold = LangDict_AsciiFoldForCodePoint( codePoint );
	if ( fold != NULL && fold[0] != '\0' ) {
		cell = (unsigned char)fold[0];
		return true;
	}
	return false;
}

void idConsoleLocal::PrintToBuffer( const char *txt, bool markNotifyTime ) {
	int c, l;
	int color = idStr::ColorIndex( C_COLOR_CONSOLE );
	const int width = lineWidth;

	while ( ( c = *(const unsigned char *)txt ) != 0 ) {
		short *line = LinePtr( current );

		bool resetToDefault = false;
		const int colorEscapeLength = idStr::ColorEscapeLength( txt, NULL, &resetToDefault );
		if ( colorEscapeLength > 0 ) {
			if ( resetToDefault ) {
				color = idStr::ColorIndex( C_COLOR_CONSOLE );
			} else if ( colorEscapeLength == 2 ) {
				color = idStr::ColorIndex( *( txt + 1 ) );
			}
			txt += colorEscapeLength;
			continue;
		}

		// One cell per character. A buffer cell has eight bits for the character
		// and eight for the colour, which is no room for a code point, so what
		// goes in is the console sheet's cell index - see
		// Con_ConsoleCellForCodePoint. Doing the mapping here rather than at draw
		// time is what keeps the column arithmetic below honest: a two-byte
		// Cyrillic letter takes one column, and word wrap counts columns.
		unsigned int codePoint = 0;
		const int codePointBytes = Max( 1, LangDict_NextCodePoint( txt, UTF8_MAX_BYTES, codePoint ) );
		int cell = '?';
		Con_ConsoleCellForCodePoint( codePoint, cell );

		// if we are about to print a new word, check to see if we should wrap
		// to the new line
		if ( c > ' ' && ( x == 0 || ( line[x - 1] & 0xff ) <= ' ' ) ) {
			// count word length, in columns rather than bytes
			const char *scan = txt;
			for ( l = 0; l < width; l++ ) {
				unsigned int scanned = 0;
				const int scannedBytes = LangDict_NextCodePoint( scan, UTF8_MAX_BYTES, scanned );
				// Unsigned: a plain char is signed here, so every byte of a
				// multi-byte sequence would compare below a space and end the
				// word on its first character.
				if ( scannedBytes <= 0 || scanned <= (unsigned int)' ' ) {
					break;
				}
				scan += scannedBytes;
			}

			// word wrap
			if ( l != width && ( x + l >= width ) ) {
				Linefeed();
				line = LinePtr( current );
			}
		}

		txt += codePointBytes;

		switch ( c ) {
			case '\n':
				Linefeed();
				break;
			case '\t':
				do {
					line[x] = ( color << 8 ) | ' ';
					x++;
					if ( x >= width ) {
						Linefeed();
						line = LinePtr( current );
					}
				} while ( x & 3 );
				break;
			case '\r':
				x = 0;
				break;
			default:	// display character and advance
				line[x] = ( color << 8 ) | cell;
				x++;
				if ( x >= width ) {
					Linefeed();
				}
				break;
		}
	}

	if ( markNotifyTime && current >= 0 ) {
		times[current % NUM_CON_TIMES] = common->GetPresentationTime();
	}
}

void idConsoleLocal::RebuildBufferFromHistory( void ) {
	const int scrollback = idMath::ClampInt( 0, CON_MAX_TOTAL_LINES - 1, current - display );
	const short blankCell = ( idStr::ColorIndex( C_COLOR_CONSOLE ) << 8 ) | ' ';

	for ( int i = 0; i < CON_TEXTSIZE; ++i ) {
		text[i] = blankCell;
	}

	current = 0;
	x = 0;
	display = 0;

	if ( printHistory.Length() > 0 ) {
		PrintToBuffer( printHistory.c_str(), false );
	}

	if ( scrollback > 0 ) {
		display = current - scrollback;
		if ( display < 0 ) {
			display = 0;
		}
		if ( current - display >= CON_MAX_TOTAL_LINES ) {
			display = current - CON_MAX_TOTAL_LINES + 1;
		}
	} else {
		display = current;
	}

	ClearNotifyLines();
	if ( current >= 0 ) {
		times[current % NUM_CON_TIMES] = common->GetPresentationTime();
	}
}

static void Con_DrawSizedChar( float x, float y, float charWidth, float charHeight, int ch, const idMaterial *material ) {
	int row, col;
	float frow, fcol;
	float size;

	ch &= 255;
	if ( ch == ' ' ) {
		return;
	}

	row = ch >> 4;
	col = ch & 15;
	frow = row * 0.0625f;
	fcol = col * 0.0625f;
	size = 0.0625f;

	renderSystem->DrawStretchPic( x, y, charWidth, charHeight, fcol, frow, fcol + size, frow + size, material );
}

static void Con_DrawSizedCodePoint( float x, float y, float charWidth, float charHeight, unsigned int codePoint, const idMaterial *material ) {
	int cell = '?';
	Con_ConsoleCellForCodePoint( codePoint, cell );
	Con_DrawSizedChar( x, y, charWidth, charHeight, cell, material );
}

static void Con_DrawSmallChar( float x, float y, int ch ) {
	Con_DrawSizedChar( x, y, localConsole.GetSmallCharWidth(), SMALLCHAR_HEIGHT, ch, localConsole.charSetShader );
}

static void Con_DrawSizedStringExt( float x, float y, float charWidth, float charHeight, const char *string, const idVec4 &setColor, bool forceColor ) {
	idVec4 color;
	const unsigned char *s;
	float xx;

	s = reinterpret_cast<const unsigned char *>( string );
	xx = x;
	renderSystem->SetColor( setColor );

	while ( *s ) {
		idVec4 parsedColor;
		bool resetToDefault = false;
		const int colorEscapeLength = idStr::ColorEscapeLength( reinterpret_cast<const char *>( s ), &parsedColor, &resetToDefault );
		if ( colorEscapeLength > 0 ) {
			if ( !forceColor ) {
				if ( resetToDefault ) {
					renderSystem->SetColor( setColor );
				} else {
					color = parsedColor;
					color[3] = setColor[3];
					renderSystem->SetColor( color );
				}
			}
			s += colorEscapeLength;
			continue;
		}

		// One cell per character, not per byte: the console is fixed pitch, so a
		// two-byte Cyrillic letter still occupies exactly one cell.
		unsigned int codePoint = 0;
		const int used = LangDict_NextCodePoint( reinterpret_cast<const char *>( s ), UTF8_MAX_BYTES, codePoint );
		Con_DrawSizedCodePoint( xx, y, charWidth, charHeight, codePoint, localConsole.charSetShader );
		xx += charWidth;
		s += Max( 1, used );
	}

	renderSystem->SetColor( colorWhite );
}

static void Con_DrawSmallStringExt( float x, float y, const char *string, const idVec4 &setColor, bool forceColor ) {
	Con_DrawSizedStringExt( x, y, localConsole.GetSmallCharWidth(), SMALLCHAR_HEIGHT, string, setColor, forceColor );
}

/*
=============================================================================

	Misc stats

=============================================================================
*/

static const float SCR_DIAGNOSTIC_TEXT_SCALE = 0.5f;

#if defined( __APPLE__ )
#include <TargetConditionals.h>
#endif
#if defined( __APPLE__ ) && defined( TARGET_OS_IPHONE ) && TARGET_OS_IPHONE
#define CON_DIAGNOSTIC_DEFAULT_MOBILE "1"
#else
#define CON_DIAGNOSTIC_DEFAULT_MOBILE "0"
#endif

static idCVar con_fpsCompact( "con_fpsCompact", CON_DIAGNOSTIC_DEFAULT_MOBILE, CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,
	"draw the FPS counter as a bare number without the 'fps' suffix" );
static idCVar con_diagnosticCorner( "con_diagnosticCorner", CON_DIAGNOSTIC_DEFAULT_MOBILE, CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,
	"place the FPS and diagnostic overlays in the top-left safe-area corner instead of top-right" );

static openq4::DiagnosticSafeArea SCR_GetDiagnosticSafeArea( void ) {
	return openq4::ComputeDiagnosticSafeArea(
		engineWindowState.vidWidth, engineWindowState.vidHeight,
		engineWindowState.uiViewportX, engineWindowState.uiViewportY,
		engineWindowState.uiViewportWidth, engineWindowState.uiViewportHeight,
		engineWindowState.safeAreaLeft, engineWindowState.safeAreaTop,
		engineWindowState.safeAreaRight, engineWindowState.safeAreaBottom,
		con_diagnosticCorner.GetBool(), con_fpsCompact.GetBool() );
}

static float SCR_DiagnosticTextTopPadding() {
	return 2.0f * SCR_DIAGNOSTIC_TEXT_SCALE;
}

static float SCR_DiagnosticLineAdvance( float charHeight ) {
	return charHeight + 4.0f * SCR_DIAGNOSTIC_TEXT_SCALE;
}

/*
==================
SCR_DrawTextLeftAlign
==================
*/
void SCR_DrawTextLeftAlign( float &y, const char *text, ... ) {
	char string[MAX_STRING_CHARS];
	va_list argptr;
	va_start( argptr, text );
	idStr::vsnPrintf( string, sizeof( string ), text, argptr );
	va_end( argptr );
	Con_DrawSmallStringExt( 0.0f, y + 2.0f, string, colorWhite, true );
	y += SMALLCHAR_HEIGHT + 4;
}

/*
==================
SCR_DrawTextRightAlign
==================
*/
void SCR_DrawTextRightAlign( float &y, const char *text, ... ) {
	char string[MAX_STRING_CHARS];
	va_list argptr;
	va_start( argptr, text );
	int i = idStr::vsnPrintf( string, sizeof( string ), text, argptr );
	va_end( argptr );
	const float charWidth = localConsole.GetSmallCharWidth() * SCR_DIAGNOSTIC_TEXT_SCALE;
	const float charHeight = SMALLCHAR_HEIGHT * SCR_DIAGNOSTIC_TEXT_SCALE;
	const openq4::DiagnosticSafeArea safe = SCR_GetDiagnosticSafeArea();
	if ( safe.leftAligned ) {
		Con_DrawSizedStringExt( safe.left, y + safe.top + SCR_DiagnosticTextTopPadding(), charWidth, charHeight, string, colorWhite, true );
	} else {
		const float rightEdge = SCREEN_WIDTH - safe.right - charWidth * 0.5f;
		Con_DrawSizedStringExt( rightEdge - i * charWidth, y + safe.top + SCR_DiagnosticTextTopPadding(), charWidth, charHeight, string, colorWhite, true );
	}
	y += SCR_DiagnosticLineAdvance( charHeight );
}




/*
==================
SCR_DrawFPS

Counts drawn frames against the wall clock and refreshes the displayed
value at a fixed interval. Quake 3 recomputed a 4-frame average every
frame, but its millisecond timer quantized frame times so the readout
held still; with a high resolution clock that average changes every
frame, so the display is throttled explicitly instead.
==================
*/
#define	FPS_UPDATE_INTERVAL_MS	250.0
float SCR_DrawFPS( float y ) {
	static double	windowStart;
	static int		windowFrames;
	static int		fps = -1;

	const double clockTicksPerSecond = Sys_ClockTicksPerSecond();
	const float charWidth = localConsole.GetBigCharWidth() * SCR_DIAGNOSTIC_TEXT_SCALE;
	const float charHeight = BIGCHAR_HEIGHT * SCR_DIAGNOSTIC_TEXT_SCALE;
	if ( clockTicksPerSecond <= 0.0 ) {
		return y + SCR_DiagnosticLineAdvance( charHeight );
	}

	// don't use serverTime, because that will be drifting to
	// correct for internet lag changes, timescales, timedemos, etc
	const double t = Sys_GetClockTicks();
	if ( windowStart <= 0.0 || t < windowStart ) {
		windowStart = t;
		windowFrames = 0;
		return y + SCR_DiagnosticLineAdvance( charHeight );
	}

	windowFrames++;

	const double elapsedMs = ( t - windowStart ) * 1000.0 / clockTicksPerSecond;
	if ( elapsedMs >= FPS_UPDATE_INTERVAL_MS ) {
		fps = idMath::FtoiFast( ( windowFrames * 1000.0 / elapsedMs ) + 0.5 );
		windowStart = t;
		windowFrames = 0;
	}

	if ( fps >= 0 ) {
		const openq4::DiagnosticSafeArea safe = SCR_GetDiagnosticSafeArea();
		const char *s = safe.compactFps ? va( "%i", fps ) : va( "%ifps", fps );
		const float w = strlen( s ) * charWidth;
		const float x = safe.leftAligned ? safe.left : ( SCREEN_WIDTH - safe.right - charWidth * 0.5f - w );

		Con_DrawSizedStringExt( x, y + safe.top + SCR_DiagnosticTextTopPadding(), charWidth, charHeight, s, colorWhite, true );
	}

	return y + SCR_DiagnosticLineAdvance( charHeight );
}

/*
==================
SCR_DrawMemoryUsage
==================
*/
float SCR_DrawMemoryUsage( float y ) {
	memoryStats_t allocs, frees;

	// Reports what is still held: allocations minus frees, summed over the
	// engine and every loaded module (each links its own idlib, so each keeps
	// its own counters). Printed in MB because a loaded map runs to well over a
	// million kB, unreadable as one number and enough to overflow a 32-bit sum.
	Mem_GetProcessStats( allocs );
	SCR_DrawTextRightAlign( y, "live allocations: %d blocks, %.1f MB",
		allocs.num, allocs.totalSize / ( 1024.0 * 1024.0 ) );

	Mem_GetFrameStats( allocs, frees );
	SCR_DrawTextRightAlign( y, "frame alloc: %d, %.0f kB  frame free: %d, %.0f kB",
		allocs.num, allocs.totalSize / 1024.0, frees.num, frees.totalSize / 1024.0 );

	Mem_ClearFrameStats();

	return y;
}

static const char *SCR_FramePacingBoundLabel( openq4FramePacingBound_t boundMode ) {
	switch ( boundMode ) {
		case OPENQ4_FRAME_BOUND_SIMULATION:
			return "simulation";
		case OPENQ4_FRAME_BOUND_VSYNC:
			return "vsync";
		case OPENQ4_FRAME_BOUND_PRESENTATION_CAP:
			return "presentation-cap";
		case OPENQ4_FRAME_BOUND_UNCAPPED:
			return "frame-work";
		default:
			return "collecting";
	}
}

float openQ4_GetPresentationThrottleLatenessP95( void );

float SCR_DrawFramePacing( float y ) {
	const openq4FramePacingStats_t &stats = sessLocal.GetFramePacingStats();

	if ( !stats.valid ) {
		SCR_DrawTextRightAlign( y, "frame pacing: collecting samples" );
		return y;
	}

	if ( stats.presentationCap > 0 ) {
		SCR_DrawTextRightAlign(
			y,
			"frame pacing = %s (%s, r_swapInterval=%d, com_maxfps=%d)",
			SCR_FramePacingBoundLabel( stats.boundMode ),
			stats.multiplayer ? "MP" : "SP",
			stats.swapInterval,
			stats.presentationCap );
	} else {
		SCR_DrawTextRightAlign(
			y,
			"frame pacing = %s (%s, r_swapInterval=%d)",
			SCR_FramePacingBoundLabel( stats.boundMode ),
			stats.multiplayer ? "MP" : "SP",
			stats.swapInterval );
	}

	SCR_DrawTextRightAlign(
		y,
		"present avg = %.2f ms (%.1f Hz), last = %.2f ms, async avg = %.2f ms (%.1f Hz)",
		stats.avgFrameMsec,
		stats.avgFrameHz,
		stats.lastFrameMsec,
		stats.asyncStats.avgDeltaMsec,
		stats.asyncStats.avgHz );

	// Since framePacingReset, at 50 us resolution: enough to judge the 240 Hz
	// budget (PresentationPacing.h), which only a visible foreground window on
	// the reference machine qualifies.
	const float p50 = Session_GetFramePacingPercentileMsec( stats, 50 );
	const float p95 = Session_GetFramePacingPercentileMsec( stats, 95 );
	const float p99 = Session_GetFramePacingPercentileMsec( stats, 99 );
	SCR_DrawTextRightAlign(
		y,
		"interval p50/p95/p99/max = %.2f/%.2f/%.2f/%.2f ms, display %.1f Hz, limiter late p95 = %.3f ms",
		p50, p95, p99, stats.maxFrameMsec, stats.refreshHz, openQ4_GetPresentationThrottleLatenessP95() );
	const openq4::FramePacingBudget budget = openq4::JudgeFramePacingBudget( stats.presentationCap, p95, p99 );
	if ( budget != openq4::FramePacingBudget::NotDeclared ) {
		SCR_DrawTextRightAlign(
			y,
			"%d Hz budget p95 <= %.2f, p99 <= %.2f ms: %s",
			openq4::SUPPORTED_PRESENTATION_CAP,
			openq4::SUPPORTED_CAP_P95_BUDGET_MSEC,
			openq4::SUPPORTED_CAP_P99_BUDGET_MSEC,
			budget == openq4::FramePacingBudget::Met ? "met" : "missed" );
	}
	SCR_DrawTextRightAlign(
		y,
		"async jitter = %.2f ms, min/max = %d/%d ms, async work = %.2f ms",
		stats.asyncStats.avgJitterMsec,
		stats.asyncStats.minDeltaMsec,
		stats.asyncStats.maxDeltaMsec,
		stats.asyncStats.avgTimeConsumedMsec );
	SCR_DrawTextRightAlign(
		y,
		"tic delta/frame avg = %.2f (last %d), game tics/frame avg = %.2f (last %d)",
		stats.avgTicsPerFrame,
		stats.lastTicDelta,
		stats.avgGameTicsPerFrame,
		stats.lastGameTics );
	SCR_DrawTextRightAlign(
		y,
		"wait req = %d ms, actual = %d ms, overshoot avg = %.2f ms, wake jitter avg = %.2f ms",
		stats.lastRequestedWaitMsec,
		stats.lastWaitMsec,
		stats.avgWaitOvershootMsec,
		stats.avgWakeJitterMsec );

	return y;
}

/*
==================
SCR_DrawAsyncStats
==================
*/
float SCR_DrawAsyncStats( float y ) {
	int i, outgoingRate, incomingRate;
	float outgoingCompression, incomingCompression;

	if ( idAsyncNetwork::server.IsActive() ) {

		SCR_DrawTextRightAlign( y, "server delay = %d msec", idAsyncNetwork::server.GetDelay() );
		SCR_DrawTextRightAlign( y, "total outgoing rate = %d KB/s", idAsyncNetwork::server.GetOutgoingRate() >> 10 );
		SCR_DrawTextRightAlign( y, "total incoming rate = %d KB/s", idAsyncNetwork::server.GetIncomingRate() >> 10 );

		for ( i = 0; i < MAX_ASYNC_CLIENTS; i++ ) {

			outgoingRate = idAsyncNetwork::server.GetClientOutgoingRate( i );
			incomingRate = idAsyncNetwork::server.GetClientIncomingRate( i );
			outgoingCompression = idAsyncNetwork::server.GetClientOutgoingCompression( i );
			incomingCompression = idAsyncNetwork::server.GetClientIncomingCompression( i );

			if ( outgoingRate != -1 && incomingRate != -1 ) {
				SCR_DrawTextRightAlign( y, "client %d: out rate = %d B/s (% -2.1f%%), in rate = %d B/s (% -2.1f%%)",
											i, outgoingRate, outgoingCompression, incomingRate, incomingCompression );
			}
		}

		idStr msg;
		idAsyncNetwork::server.GetAsyncStatsAvgMsg( msg );
		SCR_DrawTextRightAlign( y, "%s", msg.c_str() );

	} else if ( idAsyncNetwork::client.IsActive() ) {

		outgoingRate = idAsyncNetwork::client.GetOutgoingRate();
		incomingRate = idAsyncNetwork::client.GetIncomingRate();
		outgoingCompression = idAsyncNetwork::client.GetOutgoingCompression();
		incomingCompression = idAsyncNetwork::client.GetIncomingCompression();

		if ( outgoingRate != -1 && incomingRate != -1 ) {
			SCR_DrawTextRightAlign( y, "out rate = %d B/s (% -2.1f%%), in rate = %d B/s (% -2.1f%%)",
										outgoingRate, outgoingCompression, incomingRate, incomingCompression );
		}

		SCR_DrawTextRightAlign( y, "packet loss = %d%%, client prediction = %d",
									(int)idAsyncNetwork::client.GetIncomingPacketLoss(), idAsyncNetwork::client.GetPrediction() );

		SCR_DrawTextRightAlign( y, "predicted frames: %d", idAsyncNetwork::client.GetPredictedFrames() );

	}

	return y;
}

/*
==================
SCR_DrawSoundDecoders
==================
*/
float SCR_DrawSoundDecoders( float y ) {
	return 0;
}

//=========================================================================

/*
==============
Con_Clear_f
==============
*/
static void Con_Clear_f( const idCmdArgs &args ) {
	localConsole.Clear();
}

// com_latencyFlash (UsercmdGen.cpp): true once for each press of the attack
// button, taken by the first frame drawn after it; Arm stands in for a press.
bool Usercmd_ConsumeLatencyFlash( void );
void Usercmd_ArmLatencyFlash( void );
void Usercmd_NoteLatencyFlashDrawn( void );

static idCVar com_latencyFlash( "com_latencyFlash", "0", CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT,
	"click-to-photon latency aid: draw a white bar down the left edge on the first frame drawn after the attack button goes down, for sensors such as NVIDIA LDAT and OSLTT" );

/*
==============
Con_LatencyFlashTest_f
==============
*/
static void Con_LatencyFlashTest_f( const idCmdArgs &args ) {
	Usercmd_ArmLatencyFlash();
}

/*
==============
Con_PointerTest_f

Opens the console and puts its pointer at a point of the 640x480 screen, as
the mouse would, without device input, so captures can show the pointer.
==============
*/
static void Con_PointerTest_f( const idCmdArgs &args ) {
	if ( args.Argc() != 3 ) {
		common->Printf( "usage: conPointerTest <x> <y>\n" );
		return;
	}
	if ( !localConsole.Active() ) {
		localConsole.OpenForInput( false );
	}
	localConsole.SetMousePosition( static_cast<float>( atof( args.Argv( 1 ) ) ), static_cast<float>( atof( args.Argv( 2 ) ) ) );
}

/*
==============
Con_Dump_f
==============
*/
/*
==================
Con_Toggle_f

openQ4: opens or closes the console as its key does, for a controller button,
a touch control or a headset's binding: there is no console key to reach
without a keyboard.
==================
*/
static void Con_Toggle_f( const idCmdArgs &args ) {
	localConsole.ToggleFromCommand();
}

static void Con_Dump_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "usage: conDump <filename>\n" );
		return;
	}

	idStr fileName = args.Argv(1);
	fileName.DefaultFileExtension(".txt");

	common->Printf( "Dumped console text to %s.\n", fileName.c_str() );

	localConsole.Dump( fileName.c_str() );
}

/*
==============
idConsoleLocal::Init
==============
*/
void idConsoleLocal::Init( void ) {
	int		i;

	openq4::NativeInputBeforeInputBlockerChange();

	keyCatching = false;
	procFileOutOfDate = false;
	aasFileOutOfDate = false;

	frameClock = 0.0;
	frameSeconds = 0.0f;
	caretClock = 0.0;
	caretCursor = 0;
	caretLength = 0;
	caretAnchor = -1;
	caretOverstrike = false;
	completionRebuildHold = 0;
	historyDraft.Clear();
	lineWidth = CON_DEFAULT_LINE_WIDTH;
	smallCharWidth = SMALLCHAR_WIDTH;
	bigCharWidth = BIGCHAR_WIDTH;
	displayLine = 0.0f;
	printHistory.Clear();

	consoleField.Clear();
	inputSelectionAnchor = -1;
	logSelectionAnchorLine = 0;
	logSelectionAnchorColumn = 0;
	logSelectionLine = 0;
	logSelectionColumn = 0;
	mouseX = 0.0f;
	mouseY = 0.0f;
	scrollbarHover = 0.0f;
	scrollbarDragOffset = 0.0f;
	completionScrollbarHover = 0.0f;
	completionScrollbarDragOffset = 0.0f;
	completionCount = 0;
	completionSelection = 0;
	completionScroll = 0;
	completionSegmentStart = 0;
	completionSegmentEnd = 0;
	completionReplaceArgIndex = 0;
	completionReplaceOffset = 0;
	completionReplaceLength = 0;
	completionSnapshotCursor = 0;
	completionPopupChars = 0;
	completionAppendSpace = false;
	completionPrependSlash = false;
	completionPopupVisible = false;
	completionSnapshotValid = false;
	completionMatchIndex.Clear();
	mouseInitialized = false;
	scrollbarDragging = false;
	completionScrollbarDragging = false;
	inputSelecting = false;
	logSelecting = false;
	textDragPending = false;
	textDragging = false;
	textDragFromInput = false;
	textDragTargetInput = false;
	textDragSourceStart = 0;
	textDragSourceEnd = 0;
	textDragDropCursor = 0;
	textDragTextLength = 0;
	textDragStartMouseX = 0.0f;
	textDragStartMouseY = 0.0f;
	focus = CON_FOCUS_INPUT;
	completionSnapshotBuffer[0] = '\0';
	textDragText[0] = '\0';
	completionFuzzyNeedle[0] = '\0';
	whiteShader = NULL;
	consoleShader = NULL;
	retainedGui = NULL;
	retainedUnavailable = false;
	retainedDrawn = false;
	retainedPending = false;
	retainedNotify = false;
	memset( &retainedLayout, 0, sizeof( retainedLayout ) );
	retainedState.clear();
	keyboardPreference = 0;
	keyboardShown = false;
	keyboardTop = 0.0f;
	keysHot = false;
	nextHistoryLine = 0;
	historyLine = 0;
	commandHistoryLoaded = false;

	for ( i = 0 ; i < COMMAND_HISTORY ; i++ ) {
		historyEditLines[i].Clear();
	}
	UpdateLayoutMetrics( true );
	LoadCommandHistory();

	cmdSystem->AddCommand( "clear", Con_Clear_f, CMD_FL_SYSTEM, "clears the console" );
	cmdSystem->AddCommand( "conDump", Con_Dump_f, CMD_FL_SYSTEM, "dumps the console text to a file" );
	cmdSystem->AddCommand( "toggleConsole", Con_Toggle_f, CMD_FL_SYSTEM, "opens or closes the console, as its key does (bind it to a controller button)" );
	cmdSystem->AddCommand( "latencyFlashTest", Con_LatencyFlashTest_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "arms com_latencyFlash as an attack press would, without device input" );
	cmdSystem->AddCommand( "conPointerTest", Con_PointerTest_f, CMD_FL_SYSTEM | CMD_FL_CHEAT, "opens the console with its pointer at x y of the 640x480 screen, without device input" );
}

/*
==============
idConsoleLocal::Shutdown
==============
*/
void idConsoleLocal::Shutdown( void ) {
	SaveCommandHistory();
	// the interface's manager owns the document's view and goes with it
	retainedGui = NULL;
	retainedDrawn = false;
	cmdSystem->RemoveCommand( "clear" );
	cmdSystem->RemoveCommand( "conDump" );
	cmdSystem->RemoveCommand( "toggleConsole" );
}

/*
==============
LoadGraphics

Can't be combined with init, because init happens before
the renderSystem is initialized
==============
*/
void idConsoleLocal::LoadGraphics() {
	// A new game (an engine reload: entering The Awakening, a mod, or a
	// server's content) brings a new interface manager, and the panel the
	// console held went with the old one. Load the document again rather than
	// taking the lost panel for a failed one and drawing the classic console
	// for the rest of the session.
	retainedGui = NULL;
	retainedUnavailable = false;
	retainedDrawn = false;
	retainedPending = false;
	retainedState.clear();
	if ( retainedLayout.valid ) {
		retainedLayout.valid = false;
	}
// jmarshall
	charSetShader = declManager->FindMaterial( "fonts/english/bigchars" );
// jmarshall end
	whiteShader = declManager->FindMaterial( "_white" );
	consoleShader = declManager->FindMaterial( "console" );
	if ( charSetShader != NULL ) {
		charSetShader->SetSort( SS_GUI );
	}
	if ( whiteShader != NULL ) {
		whiteShader->SetSort( SS_GUI );
	}
	if ( consoleShader != NULL ) {
		consoleShader->SetSort( SS_GUI );
	}
	UpdateLayoutMetrics( true );
}

/*
================
idConsoleLocal::Active
================
*/
bool openq4::Console_BlocksNativeInput() noexcept { return localConsole.NativeInputBlocked(); }

bool	idConsoleLocal::Active( void ) {
	return keyCatching;
}

/*
================
idConsoleLocal::ClearNotifyLines
================
*/
void	idConsoleLocal::ClearNotifyLines() {
	int		i;

	for ( i = 0 ; i < NUM_CON_TIMES ; i++ ) {
		times[i] = 0;
	}
}

/*
================
idConsoleLocal::Close
================
*/
void	idConsoleLocal::Close() {
	openq4::NativeInputBeforeInputBlockerChange();
	keyCatching = false;
	SetDisplayFraction( 0 );
	displayFrac = 0;	// don't scroll to that point, go immediately
	displayLine = static_cast<float>( display );
	mouseInitialized = false;
	scrollbarDragging = false;
	completionScrollbarDragging = false;
	inputSelecting = false;
	logSelecting = false;
	focus = CON_FOCUS_INPUT;
	ClearInputSelection();
	ClearLogSelection();
	ClearTextDragState();
	InvalidateCompletionState();
	ClearNotifyLines();
	retainedDrawn = false;
	keyboardPreference = 0;
	keysHot = false;
}

/*
================
idConsoleLocal::SetProcFileOutOfDate
================
*/
void idConsoleLocal::SetProcFileOutOfDate( bool state ) {
	procFileOutOfDate = state;
}

/*
================
idConsoleLocal::SetAASFileOutOfDate
================
*/
void idConsoleLocal::SetAASFileOutOfDate( bool state ) {
	aasFileOutOfDate = state;
}

/*
================
idConsoleLocal::SetMousePosition
================
*/
void idConsoleLocal::SetMousePosition( float x, float y ) {
	mouseX = x;
	mouseY = y;
	mouseInitialized = true;
}

/*
==============
idConsoleLocal::OpenForInput

Opens the console as its key does, taking the keyboard and the mouse.
==============
*/
void idConsoleLocal::OpenForInput( bool reduced ) {
	consoleField.Clear();
	historyLine = nextHistoryLine;
	historyDraft.Clear();
	caretClock = 0.0;
	openq4::NativeInputBeforeInputBlockerChange();
	keyCatching = true;
	focus = CON_FOCUS_INPUT;
	keyboardPreference = 0;
	mouseInitialized = false;
	scrollbarDragging = false;
	completionScrollbarDragging = false;
	ClearInputSelection();
	ClearLogSelection();
	ClearTextDragState();
	InvalidateCompletionState();
	SetDisplayFraction( GetOpenFraction( reduced ) );
	cvarSystem->SetCVarBool( "ui_chat", true );
	Sys_GrabMouseCursor( false );
}

/*
==============
idConsoleLocal::CloseFromInput

Puts the console away as its key does, handing the mouse back to the game.
==============
*/
void idConsoleLocal::CloseFromInput( void ) {
	Close();
	Sys_GrabMouseCursor( true );
	cvarSystem->SetCVarBool( "ui_chat", false );
}

/*
================
idConsoleLocal::Clear
================
*/
void idConsoleLocal::Clear() {
	int		i;

	for ( i = 0 ; i < CON_TEXTSIZE ; i++ ) {
		text[i] = (idStr::ColorIndex(C_COLOR_CYAN)<<8) | ' ';
	}
	printHistory.Clear();
	ClearInputSelection();
	ClearLogSelection();
	ClearTextDragState();
	InvalidateCompletionState();

	Bottom();		// go to end
	displayLine = static_cast<float>( display );
}

/*
================
idConsoleLocal::Dump

Save the console contents out to a file
================
*/
void idConsoleLocal::Dump( const char *fileName ) {
	int		l, x, i;
	short *	line;
	idFile *f;
	idList<char> buffer;
	const int width = lineWidth;
	buffer.SetNum( width + 3 );

	f = fileSystem->OpenFileWrite( fileName );
	if ( !f ) {
		common->Warning( "couldn't open %s", fileName );
		return;
	}

	// skip empty lines
	l = current - CON_MAX_TOTAL_LINES + 1;
	if ( l < 0 ) {
		l = 0;
	}
	for ( ; l <= current ; l++ )
	{
		line = LinePtr( l );
		for ( x = 0; x < width; x++ )
			if ( ( line[x] & 0xff ) > ' ' )
				break;
		if ( x != width )
			break;
	}

	// write the remaining lines
	for ( ; l <= current; l++ ) {
		line = LinePtr( l );
		for( i = 0; i < width; i++ ) {
			buffer[i] = static_cast<char>( line[i] & 0xff );
		}
		for ( x = width - 1; x >= 0; x-- ) {
			if ( buffer[x] <= ' ' ) {
				buffer[x] = 0;
			} else {
				break;
			}
		}
		buffer[x+1] = '\r';
		buffer[x+2] = '\n';
		buffer[x+3] = 0;
		f->Write( buffer.Ptr(), idLib::SizeToInt( strlen( buffer.Ptr() ), "idConsoleLocal::Dump" ) );
	}

	fileSystem->CloseFile( f );
}

/*
================
idConsoleLocal::LoadCommandHistory
================
*/
void idConsoleLocal::LoadCommandHistory( void ) {
	if ( commandHistoryLoaded ) {
		return;
	}
	if ( fileSystem == NULL || !fileSystem->IsInitialized() ) {
		return;
	}
	commandHistoryLoaded = true;

	const char *fileBuffer = NULL;
	const int fileLength = fileSystem->ReadFile( kConsoleHistoryFileName, ( void ** )&fileBuffer );
	if ( fileLength < 0 || fileBuffer == NULL ) {
		return;
	}
	if ( fileLength == 0 ) {
		fileSystem->FreeFile( ( void * )fileBuffer );
		return;
	}

	bool removedPrivateCommand = false;
	int lineStart = 0;
	for ( int i = 0; i <= fileLength; ++i ) {
		const bool atEnd = ( i == fileLength );
		if ( atEnd && lineStart >= fileLength ) {
			break;
		}
		if ( !atEnd && fileBuffer[i] != '\n' ) {
			continue;
		}

		int lineLength = i - lineStart;
		if ( lineLength > 0 && fileBuffer[lineStart + lineLength - 1] == '\r' ) {
			lineLength--;
		}

		idStr line;
		if ( lineLength > 0 ) {
			line.Append( fileBuffer + lineStart, lineLength );
		}
		if ( cvarSystem != NULL && cvarSystem->CommandContainsPrivateCVar( line.c_str() ) ) {
			// Older builds persisted the complete command line, including values
			// assigned to secret CVars. Purge those entries instead of bringing a
			// credential back into live history (or writing it out again).
			removedPrivateCommand = true;
			lineStart = i + 1;
			continue;
		}
		// Older builds also recorded blank lines and every repeat of a command.
		if ( !oq4console::ShouldRecordHistoryLine( line.c_str(), nextHistoryLine > 0 ?
				historyEditLines[( nextHistoryLine - 1 ) % COMMAND_HISTORY].GetBuffer() : NULL ) ) {
			lineStart = i + 1;
			continue;
		}

		historyEditLines[nextHistoryLine % COMMAND_HISTORY].SetBuffer( line.c_str() );
		nextHistoryLine++;
		lineStart = i + 1;
	}

	historyLine = nextHistoryLine;
	if ( removedPrivateCommand && fileLength > 0 ) {
		// The old history buffer can contain the credential that was just
		// purged from disk. Scrub it before returning the allocation.
		memset( const_cast<char *>( fileBuffer ), 0, fileLength );
	}
	fileSystem->FreeFile( ( void * )fileBuffer );
	if ( removedPrivateCommand ) {
		SaveCommandHistory();
	}
}

/*
================
idConsoleLocal::SaveCommandHistory
================
*/
void idConsoleLocal::SaveCommandHistory( void ) {
	if ( fileSystem == NULL || !fileSystem->IsInitialized() ) {
		return;
	}

	idFile *historyFile = fileSystem->OpenFileWrite( kConsoleHistoryFileName, "fs_savepath" );
	if ( historyFile == NULL ) {
		return;
	}

	const int historyCount = Min( nextHistoryLine, COMMAND_HISTORY );
	const int startLine = nextHistoryLine - historyCount;

	for ( int i = 0; i < historyCount; ++i ) {
		const char *line = historyEditLines[( startLine + i ) % COMMAND_HISTORY].GetBuffer();
		if ( line[0] != '\0' ) {
			historyFile->Write( line, idLib::SizeToInt( strlen( line ), "idConsoleLocal::SaveCommandHistory" ) );
		}
		historyFile->Write( "\n", 1 );
	}

	fileSystem->CloseFile( historyFile );
}

/*
================
idConsoleLocal::ClampDisplay
================
*/
void idConsoleLocal::ClampDisplay( void ) {
	if ( display > current ) {
		display = current;
	}
	if ( display < 0 ) {
		display = 0;
	}
	if ( current - display >= CON_MAX_TOTAL_LINES ) {
		display = current - CON_MAX_TOTAL_LINES + 1;
	}
	if ( display < 0 ) {
		display = 0;
	}
}

/*
================
idConsoleLocal::UpdateDisplayLine
================
*/
void idConsoleLocal::UpdateDisplayLine( void ) {
	const float target = static_cast<float>( display );

	if ( !con_scrollSmooth.GetBool() ) {
		displayLine = target;
		return;
	}

	if ( displayLine < 0.0f || displayLine > current + GetLogRowCount() + 1 ) {
		displayLine = target;
		return;
	}

	// openQ4: the smoothed row used to close on the target at a constant
	// con_scrollSmoothSpeed, so a long jump kept the view travelling for as long
	// as the distance took: seconds after a held Page Up was released, and half
	// a minute across a full scrollback. The speed is now the floor of an
	// approach that settles any jump in a fraction of a second.
	displayLine = oq4console::SmoothScrollAdvance( displayLine, target, frameSeconds, con_scrollSmoothSpeed.GetFloat() );
}

/*
================
idConsoleLocal::UpdateFrameTime

Wall time between console frames, for the scrollback, scrollbar and caret
animations. The millisecond event clock read zero for a frame above 1000 Hz,
which the scrollback took as "do not animate".
================
*/
void idConsoleLocal::UpdateFrameTime( void ) {
	const double ticksPerSecond = Sys_ClockTicksPerSecond();
	const double now = Sys_GetClockTicks();

	frameSeconds = 0.0f;
	if ( ticksPerSecond > 0.0 && frameClock > 0.0 && now > frameClock ) {
		frameSeconds = static_cast<float>( ( now - frameClock ) / ticksPerSecond );
	}
	frameClock = now;
}

/*
================
idConsoleLocal::UpdateCaretBlink

Restarts the caret's blink, in its visible half, whenever the edit line, the
caret or the selection changed since the last frame.
================
*/
void idConsoleLocal::UpdateCaretBlink( void ) {
	const int cursor = consoleField.GetCursor();
	const int length = consoleField.GetLength();
	const bool overstrike = idKeyInput::GetOverstrikeMode();

	if ( cursor != caretCursor || length != caretLength || inputSelectionAnchor != caretAnchor || overstrike != caretOverstrike ) {
		caretCursor = cursor;
		caretLength = length;
		caretAnchor = inputSelectionAnchor;
		caretOverstrike = overstrike;
		caretClock = 0.0;
		return;
	}
	caretClock += frameSeconds;
}

/*
================
idConsoleLocal::GetOpenFraction
================
*/
float idConsoleLocal::GetOpenFraction( bool reduced ) const {
	const float maxFrac = con_height.GetFloat();
	return reduced ? Min( 0.2f, maxFrac ) : maxFrac;
}

/*
================
idConsoleLocal::GetFooterRows
================
*/
int idConsoleLocal::GetFooterRows( void ) const {
	return 2;
}

/*
================
idConsoleLocal::GetLogRowCount
================
*/
int idConsoleLocal::GetLogRowCount( void ) const {
	if ( retainedDrawn ) {
		return Max( 1, idMath::FtoiFast( retainedLayout.log[3] / retainedLayout.row0[3] ) );
	}
	int rows = vislines / SMALLCHAR_HEIGHT - GetFooterRows() + 1;
	if ( rows < 1 ) {
		rows = 1;
	}
	return rows;
}

/*
================
idConsoleLocal::GetScrollRange
================
*/
bool idConsoleLocal::GetScrollRange( int &minDisplay, int &maxDisplay, int *filled ) const {
	const int totalLines = ( current >= CON_MAX_TOTAL_LINES ) ? CON_MAX_TOTAL_LINES : current + 1;
	if ( filled != NULL ) {
		*filled = totalLines;
	}

	if ( totalLines <= GetLogRowCount() ) {
		minDisplay = current;
		maxDisplay = current;
		return false;
	}

	maxDisplay = current;
	minDisplay = current - totalLines + GetLogRowCount();
	return true;
}

/*
================
idConsoleLocal::GetConsoleRect
================
*/
void idConsoleLocal::GetConsoleRect( float &x, float &y, float &w, float &h ) const {
	// the retained panel: the view's width, down to its foot
	if ( GetRetainedRect( retainedLayout.panel, x, y, w, h ) ) {
		h += y;
		x = 0.0f;
		y = 0.0f;
		w = SCREEN_WIDTH;
		return;
	}
	x = 0.0f;
	y = 0.0f;
	w = SCREEN_WIDTH;
	h = static_cast<float>( vislines );
	if ( h <= 0.0f ) {
		h = SCREEN_HEIGHT * displayFrac;
		if ( keyCatching && finalFrac > 0.0f && h < SCREEN_HEIGHT * finalFrac ) {
			h = SCREEN_HEIGHT * finalFrac;
		}
		if ( h > SCREEN_HEIGHT ) {
			h = SCREEN_HEIGHT;
		}
	}
}

/*
================
idConsoleLocal::GetLogAreaRect
================
*/
void idConsoleLocal::GetLogAreaRect( float &x, float &y, float &w, float &h ) const {
	if ( GetRetainedRect( retainedLayout.log, x, y, w, h ) ) {
		return;
	}
	float consoleX, consoleY, consoleW, consoleH;
	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );

	const int rows = GetLogRowCount();
	const float logBottom = consoleY + consoleH - SMALLCHAR_HEIGHT * GetFooterRows();
	float logTop = logBottom - rows * SMALLCHAR_HEIGHT;
	if ( logTop < consoleY ) {
		logTop = consoleY;
	}

	x = consoleX;
	y = logTop;
	w = consoleW;
	h = logBottom - logTop;
}

/*
================
idConsoleLocal::GetInputAreaRect
================
*/
bool idConsoleLocal::GetInputAreaRect( float &x, float &y, float &w, float &h ) const {
	if ( retainedDrawn ) {
		return GetRetainedRect( retainedLayout.input, x, y, w, h );
	}
	float consoleX, consoleY, consoleW, consoleH;
	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );

	if ( consoleW <= 0.0f || consoleH <= SMALLCHAR_HEIGHT * GetFooterRows() ) {
		return false;
	}

	x = consoleX + 2.0f * smallCharWidth;
	y = consoleY + consoleH - SMALLCHAR_HEIGHT * GetFooterRows();
	w = consoleW - 3.0f * smallCharWidth;
	h = SMALLCHAR_HEIGHT;
	return true;
}

/*
================
idConsoleLocal::GetInputDrawInfo
================
*/
void idConsoleLocal::GetInputDrawInfo( int &prestep, int &drawLen ) const {
	const int count = Max( 1, consoleField.GetWidthInChars() - 1 );
	const int len = consoleField.GetLength();
	int start = consoleField.GetScroll();

	if ( len <= count ) {
		start = 0;
	} else if ( start + count > len ) {
		start = len - count;
		if ( start < 0 ) {
			start = 0;
		}
	}

	drawLen = count;
	if ( start + drawLen > len ) {
		drawLen = len - start;
	}
	if ( drawLen < 0 ) {
		drawLen = 0;
	}

	prestep = start;
}

/*
================
idConsoleLocal::GetInputCursorFromMouse
================
*/
int idConsoleLocal::GetInputCursorFromMouse( void ) const {
	float inputX, inputY, inputW, inputH;
	if ( !GetInputAreaRect( inputX, inputY, inputW, inputH ) ) {
		return consoleField.GetCursor();
	}

	if ( retainedDrawn ) {
		return RetainedInputColumn( mouseX );
	}

	int prestep, drawLen;
	GetInputDrawInfo( prestep, drawLen );
	int cursor = prestep + idMath::FtoiFast( ( mouseX - inputX ) / smallCharWidth + 0.5f );
	if ( mouseX <= inputX ) {
		cursor = prestep;
	}
	cursor = idMath::ClampInt( 0, consoleField.GetLength(), cursor );
	return cursor;
}

/*
================
idConsoleLocal::GetLogPositionFromMouse
================
*/
bool idConsoleLocal::GetLogPositionFromMouse( int &line, int &column ) const {
	float logX, logY, logW, logH;
	GetLogAreaRect( logX, logY, logW, logH );
	if ( mouseX < logX || mouseX > logX + logW || mouseY < logY || mouseY > logY + logH ) {
		return false;
	}

	// openQ4: the retained panel's rows ride the smoothed scroll under their
	// places, the newest at the foot, and a column is found among the carets
	// of the text the panel set
	if ( retainedDrawn ) {
		int rowLine = idMath::FtoiFast( displayLine );
		if ( static_cast<float>( rowLine ) < displayLine ) {
			++rowLine;
		}
		const float rowH = retainedLayout.row0[3];
		const float foot = retainedLayout.log[1] + retainedLayout.log[3] + ( rowLine - displayLine ) * rowH;
		const int slot = Max( 0, idMath::FtoiFast( ( foot - mouseY ) / rowH ) );
		line = rowLine - slot;
		column = RetainedLogColumn( line, mouseX );
		ClampLogPosition( line, column );
		return true;
	}

	const int rows = GetLogRowCount();
	int rowIndex = idMath::FtoiFast( ( mouseY - logY ) / SMALLCHAR_HEIGHT );
	rowIndex = idMath::ClampInt( 0, rows - 1, rowIndex );

	if ( display != current && rows > 1 && rowIndex == rows - 1 ) {
		rowIndex = rows - 2;
	}

	line = display - ( rows - 1 - rowIndex );
	column = idMath::FtoiFast( ( mouseX - smallCharWidth ) / smallCharWidth );
	ClampLogPosition( line, column );
	return true;
}

/*
================
idConsoleLocal::EnsureMouseInitialized
================
*/
void idConsoleLocal::EnsureMouseInitialized( void ) {
	float consoleX, consoleY, consoleW, consoleH;
	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );

	if ( !mouseInitialized ) {
		mouseX = consoleX + consoleW - 12.0f;
		mouseY = consoleY + ( consoleH > 1.0f ? consoleH * 0.5f : SCREEN_HEIGHT * 0.25f );
		mouseInitialized = true;
	}
}

/*
================
idConsoleLocal::UpdateScrollbarHoverValue
================
*/
void idConsoleLocal::UpdateScrollbarHoverValue( float &hoverFrac, bool dragging, bool hot ) const {
	// openQ4: timed, not a fixed step per frame, which grew the bar in 20 ms at
	// 240 Hz and 80 ms at 60 Hz
	hoverFrac = oq4console::HoverAdvance( hoverFrac, dragging || hot, frameSeconds, CON_SCROLLBAR_LERP_SPEED );
}

/*
================
idConsoleLocal::GetScrollbarFrameGeometry
================
*/
void idConsoleLocal::GetScrollbarFrameGeometry( float areaX, float areaW, float areaY, float areaH, float hoverFrac, float &trackX, float &trackY, float &trackW, float &trackH, float *hitX, float *hitW ) const {
	const float maxWidth = CON_SCROLLBAR_BASE_WIDTH + CON_SCROLLBAR_HOVER_GROW;
	const float width = CON_SCROLLBAR_BASE_WIDTH + CON_SCROLLBAR_HOVER_GROW * hoverFrac;

	trackX = areaX + areaW - CON_SCROLLBAR_SIDE_PAD - width;
	trackY = areaY;
	trackW = width;
	trackH = areaH;

	if ( hitX != NULL ) {
		*hitX = areaX + areaW - CON_SCROLLBAR_SIDE_PAD - maxWidth - CON_SCROLLBAR_HIT_PAD;
	}
	if ( hitW != NULL ) {
		*hitW = maxWidth + CON_SCROLLBAR_HIT_PAD * 2.0f;
	}
}

/*
================
idConsoleLocal::GetScrollbarThumbGeometry
================
*/
void idConsoleLocal::GetScrollbarThumbGeometry( float trackY, float trackH, int visibleCount, int filled, float displayFrac, float &thumbY, float &thumbH ) const {
	float height = trackH;

	if ( filled > 0 && visibleCount > 0 ) {
		height = trackH * ( static_cast<float>( visibleCount ) / static_cast<float>( filled ) );
		height = idMath::ClampFloat( CON_SCROLLBAR_MIN_THUMB, trackH, height );
	}

	thumbH = height;
	if ( trackH <= height ) {
		thumbY = trackY;
	} else {
		thumbY = trackY + ( trackH - height ) * idMath::ClampFloat( 0.0f, 1.0f, displayFrac );
	}
}

/*
================
idConsoleLocal::GetScrollbarGeometry
================
*/
bool idConsoleLocal::GetScrollbarGeometry( float hoverFrac, float &trackX, float &trackY, float &trackW, float &trackH, float &thumbY, float &thumbH, float *hitX, float *hitW ) const {
	float consoleX, consoleY, consoleW, consoleH;
	float logX, logY, logW, logH;
	int minDisplay, maxDisplay, filled;

	if ( !GetScrollRange( minDisplay, maxDisplay, &filled ) ) {
		return false;
	}

	// openQ4: the retained panel's bar, at its lane's trailing side as drawn
	if ( retainedDrawn ) {
		float laneX, laneW;
		if ( !GetRetainedRect( retainedLayout.scroll, laneX, trackY, laneW, trackH ) ) {
			return false;
		}
		const float right = laneX + laneW;
		trackW = ( CON_SCROLLBAR_BASE_WIDTH + CON_SCROLLBAR_HOVER_GROW * hoverFrac ) * retainedLayout.dpX;
		trackX = right - trackW;
		if ( hitX != NULL ) {
			*hitX = laneX - CON_SCROLLBAR_HIT_PAD * retainedLayout.dpX;
		}
		if ( hitW != NULL ) {
			*hitW = laneW + 2.0f * CON_SCROLLBAR_HIT_PAD * retainedLayout.dpX;
		}
		float top, size;
		const float position = ( maxDisplay <= minDisplay ) ? 1.0f : ( displayLine - minDisplay ) / static_cast<float>( maxDisplay - minDisplay );
		oq4console::ThumbPercent( GetLogRowCount(), filled, position, 6.0f, top, size );
		thumbY = trackY + trackH * top / 100.0f;
		thumbH = trackH * size / 100.0f;
		return true;
	}

	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );
	if ( consoleW <= 0.0f || consoleH <= SMALLCHAR_HEIGHT * 4.0f ) {
		return false;
	}

	GetLogAreaRect( logX, logY, logW, logH );
	if ( logH <= 0.0f ) {
		return false;
	}

	GetScrollbarFrameGeometry( consoleX, consoleW, logY, logH, hoverFrac, trackX, trackY, trackW, trackH, hitX, hitW );

	const float displayFracValue = ( maxDisplay <= minDisplay ) ? 1.0f :
		( displayLine - minDisplay ) / static_cast<float>( maxDisplay - minDisplay );
	GetScrollbarThumbGeometry( logY, logH, GetLogRowCount(), filled, displayFracValue, thumbY, thumbH );
	return true;
}

/*
================
idConsoleLocal::SetScrollbarDisplayFraction
================
*/
void idConsoleLocal::SetScrollbarDisplayFraction( float frac ) {
	int minDisplay, maxDisplay;
	if ( !GetScrollRange( minDisplay, maxDisplay ) ) {
		return;
	}

	frac = idMath::ClampFloat( 0.0f, 1.0f, frac );
	if ( maxDisplay <= minDisplay ) {
		display = maxDisplay;
	} else {
		display = minDisplay + idMath::FtoiFast( frac * ( maxDisplay - minDisplay ) + 0.5f );
	}
	ClampDisplay();
	displayLine = static_cast<float>( display );
}

/*
================
idConsoleLocal::UpdateScrollbarDrag
================
*/
void idConsoleLocal::UpdateScrollbarDrag( void ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;

	if ( !scrollbarDragging || !idKeyInput::IsDown( K_MOUSE1 ) ) {
		return;
	}

	if ( !GetScrollbarGeometry( scrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH ) ) {
		scrollbarDragging = false;
		return;
	}

	if ( trackH <= thumbH ) {
		SetScrollbarDisplayFraction( 1.0f );
		return;
	}

	const float frac = ( mouseY - scrollbarDragOffset - trackY ) / ( trackH - thumbH );
	SetScrollbarDisplayFraction( frac );
}

/*
================
idConsoleLocal::UpdateScrollbarHover
================
*/
void idConsoleLocal::UpdateScrollbarHover( void ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;
	float hitX, hitW;
	bool hot = false;

	if ( !idKeyInput::IsDown( K_MOUSE1 ) ) {
		scrollbarDragging = false;
	}

	EnsureMouseInitialized();

	if ( GetScrollbarGeometry( scrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH, &hitX, &hitW ) ) {
		if ( scrollbarDragging ||
			( mouseX >= hitX && mouseX <= hitX + hitW && mouseY >= trackY && mouseY <= trackY + trackH ) ) {
			hot = true;
		}
	}

	UpdateScrollbarHoverValue( scrollbarHover, scrollbarDragging, hot );
	UpdateScrollbarDrag();
}

/*
================
idConsoleLocal::ClearInputSelection
================
*/
void idConsoleLocal::ClearInputSelection( void ) {
	inputSelectionAnchor = -1;
	inputSelecting = false;
}

/*
================
idConsoleLocal::HasInputSelection
================
*/
bool idConsoleLocal::HasInputSelection( void ) const {
	return inputSelectionAnchor >= 0 && inputSelectionAnchor != consoleField.GetCursor();
}

/*
================
idConsoleLocal::GetInputSelectionRange
================
*/
void idConsoleLocal::GetInputSelectionRange( int &start, int &end ) const {
	if ( !HasInputSelection() ) {
		start = consoleField.GetCursor();
		end = consoleField.GetCursor();
		return;
	}

	if ( inputSelectionAnchor < consoleField.GetCursor() ) {
		start = inputSelectionAnchor;
		end = consoleField.GetCursor();
	} else {
		start = consoleField.GetCursor();
		end = inputSelectionAnchor;
	}
}

/*
================
idConsoleLocal::DeleteInputRange
================
*/
void idConsoleLocal::DeleteInputRange( int start, int end ) {
	char *buffer = consoleField.GetBuffer();
	const int len = consoleField.GetLength();

	start = idMath::ClampInt( 0, len, start );
	end = idMath::ClampInt( 0, len, end );
	if ( end <= start ) {
		consoleField.SetCursor( start );
		ClearInputSelection();
		return;
	}

	memmove( buffer + start, buffer + end, len + 1 - end );
	consoleField.SetCursor( start );
	consoleField.ClampCursorAndScroll();
	ClearInputSelection();
	focus = CON_FOCUS_INPUT;
	ClearLogSelection();
	RebuildCompletionState();
}

/*
================
idConsoleLocal::DeleteInputSelection
================
*/
void idConsoleLocal::DeleteInputSelection( void ) {
	if ( !HasInputSelection() ) {
		return;
	}

	int start, end;
	GetInputSelectionRange( start, end );
	DeleteInputRange( start, end );
}

/*
================
idConsoleLocal::SeekWordCursor
================
*/
int idConsoleLocal::SeekWordCursor( int cursor, int direction ) const {
	const char *buffer = consoleField.GetBuffer();
	const int len = consoleField.GetLength();

	if ( direction > 0 ) {
		while ( cursor < len && buffer[cursor] == ' ' ) {
			++cursor;
		}
		while ( cursor < len && buffer[cursor] != ' ' ) {
			++cursor;
		}
		while ( cursor < len && buffer[cursor] == ' ' ) {
			++cursor;
		}
	} else {
		while ( cursor > 0 && buffer[cursor - 1] == ' ' ) {
			--cursor;
		}
		while ( cursor > 0 && buffer[cursor - 1] != ' ' ) {
			--cursor;
		}
	}

	return cursor;
}

/*
================
idConsoleLocal::SetInputCursor
================
*/
void idConsoleLocal::SetInputCursor( int cursor, bool keepSelection ) {
	const int oldCursor = consoleField.GetCursor();
	cursor = idMath::ClampInt( 0, consoleField.GetLength(), cursor );

	if ( keepSelection ) {
		if ( inputSelectionAnchor < 0 ) {
			inputSelectionAnchor = oldCursor;
		}
	} else {
		ClearInputSelection();
	}

	consoleField.SetCursor( cursor );
	consoleField.ClampCursorAndScroll();
	focus = CON_FOCUS_INPUT;
	ClearLogSelection();
	RebuildCompletionState();
}

/*
================
idConsoleLocal::SelectAllInput
================
*/
void idConsoleLocal::SelectAllInput( void ) {
	focus = CON_FOCUS_INPUT;
	inputSelectionAnchor = 0;
	consoleField.SetCursor( consoleField.GetLength() );
	consoleField.ClampCursorAndScroll();
	ClearLogSelection();
	RebuildCompletionState();
}

/*
================
idConsoleLocal::InsertInputChar
================
*/
void idConsoleLocal::InsertInputChar( int ch ) {
	char *buffer = consoleField.GetBuffer();
	int cursor = consoleField.GetCursor();

	if ( ch < ' ' ) {
		return;
	}

	DeleteInputSelection();
	cursor = consoleField.GetCursor();
	// openQ4: measure after the selection is gone. With the length from before,
	// overstriking a selection that reached the end of the line left the new
	// character unterminated and the deleted tail came back, and inserting over
	// a full selected line was refused as if the line were still full.
	const int len = consoleField.GetLength();

	if ( idKeyInput::GetOverstrikeMode() ) {
		if ( cursor >= MAX_EDIT_LINE - 2 ) {
			return;
		}
		buffer[cursor] = static_cast<char>( ch );
		++cursor;
		if ( cursor > len ) {
			buffer[cursor] = '\0';
		}
	} else {
		if ( len >= MAX_EDIT_LINE - 2 ) {
			return;
		}
		memmove( buffer + cursor + 1, buffer + cursor, len + 1 - cursor );
		buffer[cursor] = static_cast<char>( ch );
		++cursor;
	}

	consoleField.SetCursor( cursor );
	consoleField.ClampCursorAndScroll();
	ClearInputSelection();
	focus = CON_FOCUS_INPUT;
	ClearLogSelection();
	RebuildCompletionState();
}

/*
================
idConsoleLocal::BuildInputSelectionText
================
*/
int idConsoleLocal::BuildInputSelectionText( char *buffer, int bufferSize ) const {
	if ( buffer == NULL || bufferSize < 1 || !HasInputSelection() ) {
		return 0;
	}

	int start, end;
	GetInputSelectionRange( start, end );
	int length = end - start;
	if ( length <= 0 ) {
		buffer[0] = '\0';
		return 0;
	}

	length = Min( length, bufferSize - 1 );
	memcpy( buffer, consoleField.GetBuffer() + start, length );
	buffer[length] = '\0';
	return length;
}

/*
================
idConsoleLocal::CopyInputSelection
================
*/
void idConsoleLocal::CopyInputSelection( void ) const {
	char text[MAX_EDIT_LINE];
	if ( BuildInputSelectionText( text, sizeof( text ) ) > 0 ) {
		Sys_SetClipboardData( text );
	}
}

/*
================
idConsoleLocal::CutInputSelection
================
*/
void idConsoleLocal::CutInputSelection( void ) {
	if ( !HasInputSelection() ) {
		return;
	}
	CopyInputSelection();
	DeleteInputSelection();
}

/*
================
idConsoleLocal::PasteClipboardToInput
================
*/
void idConsoleLocal::PasteClipboardToInput( void ) {
	char *text = Sys_GetClipboardData();
	if ( text == NULL ) {
		return;
	}

	// openQ4: pasted as a drop is, so a tab or line break between two words
	// becomes a space where it used to join them
	DeleteInputSelection();
	InsertInputTextAt( text, consoleField.GetCursor() );

	// the clipboard can hold a credential on its way into a private CVar
	memset( text, 0, strlen( text ) );
	Mem_Free( text );
}

/*
================
idConsoleLocal::InsertInputTextAt
================
*/
void idConsoleLocal::InsertInputTextAt( const char *text, int cursor ) {
	bool lastWasConvertedSpace = false;

	SetInputCursor( cursor, false );
	if ( text == NULL || text[0] == '\0' ) {
		return;
	}

	// openQ4: one completion query for the whole text. Each inserted character
	// used to run its own, tens of milliseconds apiece over a large name family,
	// so a pasted line stalled the frame.
	completionRebuildHold++;
	for ( int i = 0; text[i] != '\0'; ++i ) {
		// unsigned: plain char is signed off Windows, where every byte of
		// non-ASCII text would compare below ' ' and be dropped
		int ch = static_cast<unsigned char>( text[i] );
		if ( ch == '\r' || ch == '\n' || ch == '\t' ) {
			if ( lastWasConvertedSpace ) {
				continue;
			}
			ch = ' ';
			lastWasConvertedSpace = true;
		} else {
			lastWasConvertedSpace = false;
			if ( ch < ' ' ) {
				continue;
			}
		}

		InsertInputChar( ch );
	}
	completionRebuildHold--;
	RebuildCompletionState();
}

/*
================
idConsoleLocal::CompareLogPosition
================
*/
int idConsoleLocal::CompareLogPosition( int line1, int column1, int line2, int column2 ) const {
	if ( line1 < line2 ) {
		return -1;
	}
	if ( line1 > line2 ) {
		return 1;
	}
	if ( column1 < column2 ) {
		return -1;
	}
	if ( column1 > column2 ) {
		return 1;
	}
	return 0;
}

/*
================
idConsoleLocal::ClampLogPosition
================
*/
void idConsoleLocal::ClampLogPosition( int &line, int &column ) const {
	const int oldestLine = Max( 0, current - CON_MAX_TOTAL_LINES + 1 );
	line = idMath::ClampInt( oldestLine, current, line );
	column = idMath::ClampInt( 0, lineWidth, column );
}

/*
================
idConsoleLocal::ClearLogSelection
================
*/
void idConsoleLocal::ClearLogSelection( void ) {
	logSelectionAnchorLine = logSelectionLine;
	logSelectionAnchorColumn = logSelectionColumn;
	logSelecting = false;
}

/*
================
idConsoleLocal::HasLogSelection
================
*/
bool idConsoleLocal::HasLogSelection( void ) const {
	return CompareLogPosition( logSelectionAnchorLine, logSelectionAnchorColumn, logSelectionLine, logSelectionColumn ) != 0;
}

/*
================
idConsoleLocal::GetLogSelectionRange
================
*/
void idConsoleLocal::GetLogSelectionRange( int &startLine, int &startColumn, int &endLine, int &endColumn ) const {
	if ( CompareLogPosition( logSelectionAnchorLine, logSelectionAnchorColumn, logSelectionLine, logSelectionColumn ) <= 0 ) {
		startLine = logSelectionAnchorLine;
		startColumn = logSelectionAnchorColumn;
		endLine = logSelectionLine;
		endColumn = logSelectionColumn;
	} else {
		startLine = logSelectionLine;
		startColumn = logSelectionColumn;
		endLine = logSelectionAnchorLine;
		endColumn = logSelectionAnchorColumn;
	}
}

/*
================
idConsoleLocal::SetLogCursor
================
*/
void idConsoleLocal::SetLogCursor( int line, int column, bool keepSelection ) {
	ClampLogPosition( line, column );

	if ( !keepSelection ) {
		logSelectionAnchorLine = line;
		logSelectionAnchorColumn = column;
	}

	logSelectionLine = line;
	logSelectionColumn = column;
	focus = CON_FOCUS_LOG;
	ClearInputSelection();
	InvalidateCompletionState();
}

/*
================
idConsoleLocal::BuildLogSelectionText
================
*/
int idConsoleLocal::BuildLogSelectionText( char *buffer, int bufferSize ) const {
	if ( buffer == NULL || bufferSize < 1 || !HasLogSelection() ) {
		return 0;
	}

	int startLine, startColumn, endLine, endColumn;
	GetLogSelectionRange( startLine, startColumn, endLine, endColumn );
	int length = 0;

	for ( int line = startLine; line <= endLine; ++line ) {
		const short *lineText = LinePtr( line );
		int segmentStart = ( line == startLine ) ? startColumn : 0;
		int segmentEnd = ( line == endLine ) ? endColumn : lineWidth;
		segmentStart = idMath::ClampInt( 0, lineWidth, segmentStart );
		segmentEnd = idMath::ClampInt( segmentStart, lineWidth, segmentEnd );

		int copyEnd = segmentEnd;
		while ( copyEnd > segmentStart && ( lineText[copyEnd - 1] & 0xff ) == ' ' ) {
			--copyEnd;
		}

		for ( int i = segmentStart; i < copyEnd && length < bufferSize - 1; ++i ) {
			buffer[length++] = static_cast<char>( lineText[i] & 0xff );
		}
		if ( line < endLine && length < bufferSize - 1 ) {
			buffer[length++] = '\n';
		}
	}

	buffer[length] = '\0';
	return length;
}

/*
================
idConsoleLocal::SelectAllLog
================
*/
void idConsoleLocal::SelectAllLog( void ) {
	focus = CON_FOCUS_LOG;
	ClearInputSelection();
	logSelectionAnchorLine = Max( 0, current - CON_MAX_TOTAL_LINES + 1 );
	logSelectionAnchorColumn = 0;
	logSelectionLine = current;
	logSelectionColumn = lineWidth;
	InvalidateCompletionState();
}

/*
================
idConsoleLocal::CopyLogSelection
================
*/
void idConsoleLocal::CopyLogSelection( void ) const {
	if ( !HasLogSelection() ) {
		return;
	}

	int startLine, startColumn, endLine, endColumn;
	GetLogSelectionRange( startLine, startColumn, endLine, endColumn );
	idList<char> text;
	text.SetNum( ( endLine - startLine + 1 ) * ( lineWidth + 1 ) + 1 );
	const int length = BuildLogSelectionText( text.Ptr(), text.Num() );
	text[length] = '\0';
	Sys_SetClipboardData( text.Ptr() );
}

/*
================
idConsoleLocal::CopySelection
================
*/
void idConsoleLocal::CopySelection( void ) const {
	if ( HasInputSelection() ) {
		CopyInputSelection();
	} else if ( HasLogSelection() ) {
		CopyLogSelection();
	}
}

/*
================
idConsoleLocal::ScrollToLogCursor
================
*/
void idConsoleLocal::ScrollToLogCursor( void ) {
	const int rows = GetLogRowCount();
	const int topLine = display - ( rows - 1 );

	if ( logSelectionLine > display ) {
		display = logSelectionLine;
	} else if ( logSelectionLine < topLine ) {
		display = logSelectionLine + rows - 1;
	}

	ClampDisplay();
	displayLine = static_cast<float>( display );
}

/*
================
idConsoleLocal::MoveLogCursorByChars
================
*/
void idConsoleLocal::MoveLogCursorByChars( int delta, bool keepSelection ) {
	int line = logSelectionLine;
	int column = logSelectionColumn;
	const int oldestLine = Max( 0, current - CON_MAX_TOTAL_LINES + 1 );

	while ( delta < 0 ) {
		if ( column > 0 ) {
			--column;
		} else if ( line > oldestLine ) {
			--line;
			column = lineWidth;
		}
		++delta;
	}

	while ( delta > 0 ) {
		if ( column < lineWidth ) {
			++column;
		} else if ( line < current ) {
			++line;
			column = 0;
		}
		--delta;
	}

	SetLogCursor( line, column, keepSelection );
	ScrollToLogCursor();
}

/*
================
idConsoleLocal::MoveLogCursorByLines
================
*/
void idConsoleLocal::MoveLogCursorByLines( int delta, bool keepSelection ) {
	SetLogCursor( logSelectionLine + delta, logSelectionColumn, keepSelection );
	ScrollToLogCursor();
}

/*
================
idConsoleLocal::MoveLogCursorToBoundary
================
*/
void idConsoleLocal::MoveLogCursorToBoundary( bool toStart, bool wholeLog, bool keepSelection ) {
	int line = logSelectionLine;
	int column = logSelectionColumn;

	if ( wholeLog ) {
		line = toStart ? Max( 0, current - CON_MAX_TOTAL_LINES + 1 ) : current;
		column = toStart ? 0 : lineWidth;
	} else {
		column = toStart ? 0 : lineWidth;
	}

	SetLogCursor( line, column, keepSelection );
	ScrollToLogCursor();
}

/*
================
idConsoleLocal::HandleLogSelectionKey
================
*/
bool idConsoleLocal::HandleLogSelectionKey( int key ) {
	if ( focus != CON_FOCUS_LOG || !idKeyInput::IsDown( K_CTRL ) || !idKeyInput::IsDown( K_SHIFT ) ) {
		return false;
	}

	switch ( key ) {
		case K_LEFTARROW:
			MoveLogCursorByChars( -1, true );
			return true;
		case K_RIGHTARROW:
			MoveLogCursorByChars( 1, true );
			return true;
		case K_UPARROW:
		case K_KP_UPARROW:
			MoveLogCursorByLines( -1, true );
			return true;
		case K_DOWNARROW:
		case K_KP_DOWNARROW:
			MoveLogCursorByLines( 1, true );
			return true;
		case K_PGUP:
			MoveLogCursorByLines( -GetScrollStep( 0 ), true );
			return true;
		case K_PGDN:
			MoveLogCursorByLines( GetScrollStep( 0 ), true );
			return true;
		case K_HOME:
			MoveLogCursorToBoundary( true, true, true );
			return true;
		case K_END:
			MoveLogCursorToBoundary( false, true, true );
			return true;
		default:
			return false;
	}
}

/*
================
idConsoleLocal::IsInputSelectionHit
================
*/
bool idConsoleLocal::IsInputSelectionHit( int cursor ) const {
	if ( !HasInputSelection() ) {
		return false;
	}

	int start, end;
	GetInputSelectionRange( start, end );
	return cursor >= start && cursor <= end;
}

/*
================
idConsoleLocal::IsLogSelectionHit
================
*/
bool idConsoleLocal::IsLogSelectionHit( int line, int column ) const {
	if ( !HasLogSelection() ) {
		return false;
	}

	int startLine, startColumn, endLine, endColumn;
	GetLogSelectionRange( startLine, startColumn, endLine, endColumn );
	return CompareLogPosition( line, column, startLine, startColumn ) >= 0 &&
		CompareLogPosition( line, column, endLine, endColumn ) <= 0;
}

/*
================
idConsoleLocal::ClearTextDragState
================
*/
void idConsoleLocal::ClearTextDragState( void ) {
	textDragPending = false;
	textDragging = false;
	textDragFromInput = false;
	textDragTargetInput = false;
	textDragSourceStart = 0;
	textDragSourceEnd = 0;
	textDragDropCursor = consoleField.GetCursor();
	textDragTextLength = 0;
	textDragText[0] = '\0';
}

/*
================
idConsoleLocal::BeginTextDrag
================
*/
bool idConsoleLocal::BeginTextDrag( bool fromInput ) {
	textDragTextLength = fromInput ? BuildInputSelectionText( textDragText, sizeof( textDragText ) ) :
		BuildLogSelectionText( textDragText, sizeof( textDragText ) );

	if ( textDragTextLength < 1 ) {
		ClearTextDragState();
		return false;
	}

	textDragging = true;
	textDragPending = false;
	textDragFromInput = fromInput;
	textDragTargetInput = false;
	inputSelecting = false;
	logSelecting = false;
	return true;
}

/*
================
idConsoleLocal::UpdateTextDragTarget
================
*/
void idConsoleLocal::UpdateTextDragTarget( void ) {
	float inputX, inputY, inputW, inputH;
	if ( !textDragging ) {
		return;
	}

	if ( GetInputAreaRect( inputX, inputY, inputW, inputH ) &&
		mouseX >= inputX && mouseX <= inputX + inputW &&
		mouseY >= inputY && mouseY <= inputY + inputH ) {
		textDragTargetInput = true;
		textDragDropCursor = GetInputCursorFromMouse();
	} else {
		textDragTargetInput = false;
	}
}

/*
================
idConsoleLocal::FinishTextDrag
================
*/
void idConsoleLocal::FinishTextDrag( void ) {
	if ( !textDragging ) {
		return;
	}

	if ( textDragTargetInput && textDragTextLength > 0 ) {
		int dropCursor = textDragDropCursor;

		if ( textDragFromInput ) {
			if ( dropCursor > textDragSourceStart && dropCursor < textDragSourceEnd ) {
				ClearTextDragState();
				return;
			}

			if ( dropCursor > textDragSourceStart ) {
				dropCursor -= textDragSourceEnd - textDragSourceStart;
			}

			DeleteInputRange( textDragSourceStart, textDragSourceEnd );
		}

		InsertInputTextAt( textDragText, dropCursor );
	}

	ClearTextDragState();
}

/*
================
idConsoleLocal::CompletionPopupEnabled
================
*/
bool idConsoleLocal::CompletionPopupEnabled( void ) const {
	return con_completionPopup.GetBool();
}

/*
================
idConsoleLocal::InvalidateCompletionState
================
*/
void idConsoleLocal::InvalidateCompletionState( void ) {
	completionCount = 0;
	completionSelection = 0;
	completionScroll = 0;
	completionSegmentStart = 0;
	completionSegmentEnd = 0;
	completionReplaceArgIndex = 0;
	completionReplaceOffset = 0;
	completionReplaceLength = 0;
	completionPopupChars = 0;
	completionAppendSpace = false;
	completionPrependSlash = false;
	completionPopupVisible = false;
	completionSnapshotValid = false;
	completionSnapshotCursor = 0;
	completionScrollbarDragging = false;
	completionScrollbarHover = 0.0f;
	completionScrollbarDragOffset = 0.0f;
	completionSnapshotBuffer[0] = '\0';
	completionFuzzyNeedle[0] = '\0';
}

/*
================
idConsoleLocal::RebuildCompletionState
================
*/
void idConsoleLocal::RebuildCompletionState( void ) {
	// Keep the popup model current for rapid input events instead of waiting
	// for the next draw pass to rebuild completion candidates.
	InvalidateCompletionState();
	if ( completionRebuildHold > 0 ) {
		return;
	}
	RefreshCompletionState();
}

/*
================
idConsoleLocal::DismissCompletionPopup
================
*/
void idConsoleLocal::DismissCompletionPopup( void ) {
	completionPopupVisible = false;
	completionScroll = 0;
	completionSnapshotValid = true;
	completionSnapshotCursor = consoleField.GetCursor();
	idStr::Copynz( completionSnapshotBuffer, consoleField.GetBuffer(), sizeof( completionSnapshotBuffer ) );
}

/*
================
idConsoleLocal::HasActiveCompletionPopup
================
*/
bool idConsoleLocal::HasActiveCompletionPopup( void ) const {
	return CompletionPopupEnabled() && completionPopupVisible && focus == CON_FOCUS_INPUT && !textDragging && completionCount > 0;
}

/*
================
idConsoleLocal::GetCompletionVisibleCount
================
*/
int idConsoleLocal::GetCompletionVisibleCount( void ) const {
	return idMath::ClampInt( 0, CON_COMPLETION_MAX_VISIBLE, completionCount );
}

/*
================
idConsoleLocal::ClampCompletionScroll
================
*/
void idConsoleLocal::ClampCompletionScroll( bool keepSelectionVisible ) {
	const int visibleCount = GetCompletionVisibleCount();
	int maxScroll = completionCount - visibleCount;
	if ( maxScroll < 0 ) {
		maxScroll = 0;
	}

	completionScroll = idMath::ClampInt( 0, maxScroll, completionScroll );
	if ( !keepSelectionVisible || visibleCount < 1 || completionCount < 1 ) {
		return;
	}

	completionSelection = idMath::ClampInt( 0, completionCount - 1, completionSelection );
	if ( completionSelection < completionScroll ) {
		completionScroll = completionSelection;
	} else if ( completionSelection >= completionScroll + visibleCount ) {
		completionScroll = completionSelection - visibleCount + 1;
	}
	completionScroll = idMath::ClampInt( 0, maxScroll, completionScroll );
}

/*
================
idConsoleLocal::MoveCompletionSelection
================
*/
void idConsoleLocal::MoveCompletionSelection( int delta ) {
	if ( completionCount < 1 || delta == 0 ) {
		return;
	}

	if ( delta < 0 ) {
		completionSelection = ( completionSelection + completionCount - 1 ) % completionCount;
	} else {
		completionSelection = ( completionSelection + 1 ) % completionCount;
	}
	ClampCompletionScroll( true );
}

/*
================
idConsoleLocal::CollectCompletionMatch
================
*/
bool idConsoleLocal::CollectCompletionMatch( const char *match ) {
	char token[MAX_EDIT_LINE];

	if ( match == NULL || match[0] == '\0' ) {
		return true;
	}

	if ( !ExtractCompletionCandidateToken( match, token, sizeof( token ) ) ) {
		return true;
	}

	// Only candidates that start with the typed text arrive here, so the cap is
	// reached only while a large domain is barely narrowed, such as the first
	// digit of a 0..60000 value.
	return completionMatchIndex.Add( completionMatches, completionCount, token );
}

static int Con_CompareCompletionStrings( const void *lhs, const void *rhs ) {
	return idStr::Icmp( reinterpret_cast<const char *>( lhs ), reinterpret_cast<const char *>( rhs ) );
}

/*
================
idConsoleLocal::SortCompletionMatches
================
*/
void idConsoleLocal::SortCompletionMatches( void ) {
	qsort( completionMatches, completionCount, sizeof( completionMatches[0] ), Con_CompareCompletionStrings );
}

/*
================
idConsoleLocal::GetCompletionSegment
================
*/
void idConsoleLocal::GetCompletionSegment( int cursor, int &segmentStart, int &segmentEnd ) const {
	const char *buffer = consoleField.GetBuffer();
	const int len = consoleField.GetLength();

	cursor = idMath::ClampInt( 0, len, cursor );
	segmentStart = 0;
	segmentEnd = len;

	for ( int i = 0; i < cursor; ++i ) {
		if ( buffer[i] == ';' ) {
			segmentStart = i + 1;
		}
	}
	for ( int i = cursor; i < len; ++i ) {
		if ( buffer[i] == ';' ) {
			segmentEnd = i;
			break;
		}
	}
}

/*
================
idConsoleLocal::FindCompletionSegmentBoundary
================
*/
int idConsoleLocal::FindCompletionSegmentBoundary( int cursor, bool findStart ) const {
	int segmentStart, segmentEnd;
	GetCompletionSegment( cursor, segmentStart, segmentEnd );
	return findStart ? segmentStart : segmentEnd;
}

/*
================
idConsoleLocal::IsCurrentSegmentCompletionMatch
================
*/
bool idConsoleLocal::IsCurrentSegmentCompletionMatch( const char *match ) const {
	if ( match == NULL || match[0] == '\0' ) {
		return false;
	}

	const int matchLen = static_cast<int>( strlen( match ) );
	if ( matchLen != completionReplaceLength || completionReplaceOffset < 0 ) {
		return false;
	}

	const int bufferLen = consoleField.GetLength();
	if ( completionReplaceOffset + completionReplaceLength > bufferLen ) {
		return false;
	}

	return idStr::Icmpn( consoleField.GetBuffer() + completionReplaceOffset, match, matchLen ) == 0;
}

/*
================
idConsoleLocal::ShouldHideMatchedCompletionPopup
================
*/
bool idConsoleLocal::ShouldHideMatchedCompletionPopup( void ) const {
	char currentToken[MAX_EDIT_LINE];
	bool hasExactMatch = false;
	bool hasExtendedMatch = false;

	if ( completionCount < 1 || completionReplaceLength <= 0 || completionReplaceOffset < 0 ) {
		return false;
	}

	const int cursor = consoleField.GetCursor();
	if ( cursor != completionReplaceOffset + completionReplaceLength ) {
		return false;
	}

	const char *buffer = consoleField.GetBuffer();
	const int bufferLen = consoleField.GetLength();
	if ( completionReplaceOffset + completionReplaceLength > bufferLen ) {
		return false;
	}

	const char next = buffer[cursor];
	if ( next != '\0' && next > ' ' && next != ';' ) {
		return false;
	}

	const int tokenLen = idMath::ClampInt( 0, MAX_EDIT_LINE - 1, completionReplaceLength );
	memcpy( currentToken, buffer + completionReplaceOffset, tokenLen );
	currentToken[tokenLen] = '\0';

	for ( int i = 0; i < completionCount; ++i ) {
		const char *match = completionMatches[i];
		const int matchLen = static_cast<int>( strlen( match ) );

		if ( idStr::Icmp( match, currentToken ) == 0 ) {
			hasExactMatch = true;
			continue;
		}

		if ( matchLen > tokenLen && idStr::Icmpn( match, currentToken, tokenLen ) == 0 ) {
			hasExtendedMatch = true;
			break;
		}
	}

	return hasExactMatch && !hasExtendedMatch;
}

/*
================
idConsoleLocal::ResolveCompletionReplacementRange
================
*/
void idConsoleLocal::ResolveCompletionReplacementRange( const char *fullSegment, int fullLen, int relativeCursor, int segmentStart,
	int &replaceOffset, int &replaceLength, int &replaceArgIndex, bool &firstArg ) const {
	idLexer lexer;
	idToken token;
	int argIndex = 0;

	replaceOffset = segmentStart + idMath::ClampInt( 0, fullLen, relativeCursor );
	replaceLength = 0;
	replaceArgIndex = 0;
	firstArg = true;

	if ( fullSegment == NULL || fullLen <= 0 ) {
		return;
	}

	relativeCursor = idMath::ClampInt( 0, fullLen, relativeCursor );

	lexer.SetFlags( LEXFL_NOERRORS | LEXFL_NOWARNINGS | LEXFL_NOSTRINGCONCAT |
		LEXFL_ALLOWPATHNAMES | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWIPADDRESSES );
	lexer.LoadMemory( fullSegment, fullLen, "idConsoleLocal::ResolveCompletionReplacementRange" );

	while ( lexer.ReadToken( &token ) ) {
		const int tokenStart = idMath::ClampInt( 0, fullLen, lexer.GetLastWhiteSpaceEnd() );
		const int tokenEnd = idMath::ClampInt( tokenStart, fullLen, lexer.GetFileOffset() );

		if ( relativeCursor <= tokenStart ) {
			replaceOffset = segmentStart + relativeCursor;
			replaceLength = 0;
			replaceArgIndex = argIndex;
			firstArg = ( argIndex == 0 );
			return;
		}

		if ( relativeCursor > tokenEnd ) {
			++argIndex;
			continue;
		}

		replaceOffset = segmentStart + tokenStart;
		replaceLength = tokenEnd - tokenStart;
		replaceArgIndex = argIndex;
		firstArg = ( argIndex == 0 );

		if ( firstArg && replaceLength > 0 ) {
			const char firstChar = fullSegment[tokenStart];
			if ( firstChar == '\\' || firstChar == '/' ) {
				++replaceOffset;
				--replaceLength;
			}
		}
		return;
	}

	replaceArgIndex = argIndex;
	firstArg = ( argIndex == 0 );
}

/*
================
idConsoleLocal::GetCompletionCvarInfo
================
*/
bool idConsoleLocal::GetCompletionCvarInfo( const char *match, char *value, int valueSize, bool *modified ) const {
	if ( modified != NULL ) {
		*modified = false;
	}
	if ( value != NULL && valueSize > 0 ) {
		value[0] = '\0';
	}
	if ( match == NULL || match[0] == '\0' ) {
		return false;
	}

	idCVar *cvar = cvarSystem->Find( match );
	if ( cvar == NULL ) {
		return false;
	}

	if ( modified != NULL ) {
		*modified = cvar->IsModified();
	}
	if ( value != NULL && valueSize > 0 ) {
		// Completion candidates are populated from the full CVar-name list, so a
		// partial prefix can reach this path before the edit-field private-command
		// guard sees the complete name. Never let the popup turn completion into a
		// private-value query.
		const char *cvarValue = ( cvar->GetFlags() & CVAR_PRIVATE ) ?
			"<redacted>" : cvar->GetString();
		idStr::Copynz( value, ( cvarValue != NULL && cvarValue[0] != '\0' ) ? cvarValue : "\"\"", valueSize );
	}
	return true;
}

/*
================
idConsoleLocal::ExtractCompletionCandidateToken
================
*/
bool idConsoleLocal::ExtractCompletionCandidateToken( const char *candidateLine, char *token, int tokenSize ) const {
	return Con_ExtractCompletionCandidateToken( candidateLine, completionReplaceArgIndex, token, tokenSize );
}

/*
================
idConsoleLocal::RefreshCompletionState
================
*/
void idConsoleLocal::RefreshCompletionState( void ) {
	char prefixBuffer[MAX_EDIT_LINE];
	char fullSegment[MAX_EDIT_LINE];
	char currentToken[MAX_EDIT_LINE];
	char previousMatch[MAX_EDIT_LINE];
	bool appendSpace = false;
	bool usedFuzzyMatches = false;
	const char *buffer = consoleField.GetBuffer();
	const int cursor = consoleField.GetCursor();
	const int len = consoleField.GetLength();
	bool firstArg = false;

	if ( focus != CON_FOCUS_INPUT || textDragging ) {
		completionCount = 0;
		completionSelection = 0;
		completionScroll = 0;
		completionReplaceArgIndex = 0;
		completionReplaceOffset = cursor;
		completionReplaceLength = 0;
		completionAppendSpace = false;
		completionPrependSlash = false;
		completionPopupVisible = false;
		completionSnapshotValid = true;
		completionSnapshotCursor = cursor;
		idStr::Copynz( completionSnapshotBuffer, buffer, sizeof( completionSnapshotBuffer ) );
		return;
	}

	if ( completionSnapshotValid &&
		completionSnapshotCursor == cursor &&
		idStr::Icmp( completionSnapshotBuffer, buffer ) == 0 ) {
		return;
	}

	if ( completionCount > 0 && completionSelection >= 0 && completionSelection < completionCount ) {
		idStr::Copynz( previousMatch, completionMatches[completionSelection], sizeof( previousMatch ) );
	} else {
		previousMatch[0] = '\0';
	}

	completionCount = 0;
	completionSelection = 0;
	completionScroll = 0;
	completionReplaceArgIndex = 0;
	completionReplaceOffset = cursor;
	completionReplaceLength = 0;
	completionAppendSpace = false;
	completionPrependSlash = false;

	GetCompletionSegment( cursor, completionSegmentStart, completionSegmentEnd );
	const int prefixLength = idMath::ClampInt( 0, MAX_EDIT_LINE - 1, cursor - completionSegmentStart );
	memcpy( prefixBuffer, buffer + completionSegmentStart, prefixLength );
	prefixBuffer[prefixLength] = '\0';

	const int fullSegmentLength = idMath::ClampInt( 0, MAX_EDIT_LINE - 1, completionSegmentEnd - completionSegmentStart );
	memcpy( fullSegment, buffer + completionSegmentStart, fullSegmentLength );
	fullSegment[fullSegmentLength] = '\0';

	ResolveCompletionReplacementRange( fullSegment, fullSegmentLength, cursor - completionSegmentStart, completionSegmentStart,
		completionReplaceOffset, completionReplaceLength, completionReplaceArgIndex, firstArg );

	if ( completionReplaceLength > 0 &&
		completionReplaceOffset >= 0 &&
		completionReplaceOffset + completionReplaceLength <= len ) {
		const int tokenLength = idMath::ClampInt( 0, MAX_EDIT_LINE - 1, completionReplaceLength );
		memcpy( currentToken, buffer + completionReplaceOffset, tokenLength );
		currentToken[tokenLength] = '\0';
	} else {
		currentToken[0] = '\0';
	}

	completionMatchIndex.Clear();
	idEditField::QueryCompletionMatches( prefixBuffer, &appendSpace, Con_CollectCompletionMatchCallback, this );

	if ( completionCount < 1 && oq4completion::AllowsFuzzyFallback( completionReplaceArgIndex, currentToken ) ) {
		consoleFuzzyCompletionState_t fuzzyState;

		completionCount = 0;
		fuzzyState.argIndex = completionReplaceArgIndex;
		fuzzyState.count = 0;
		idStr::Copynz( completionFuzzyNeedle, currentToken, sizeof( completionFuzzyNeedle ) );
		idStr::Copynz( fuzzyState.needle, completionFuzzyNeedle, sizeof( fuzzyState.needle ) );
		idEditField::QueryCompletionCandidates( prefixBuffer, Con_CollectFuzzyCompletionMatchCallback, &fuzzyState );

		if ( fuzzyState.count > 0 ) {
			qsort( fuzzyState.matches, fuzzyState.count, sizeof( fuzzyState.matches[0] ), Con_CompareFuzzyCompletionMatches );
			completionCount = Min( fuzzyState.count, CON_COMPLETION_MAX_MATCHES );
			for ( int i = 0; i < completionCount; ++i ) {
				idStr::Copynz( completionMatches[i], fuzzyState.matches[i].match, sizeof( completionMatches[i] ) );
			}
			appendSpace = ( completionCount == 1 );
			usedFuzzyMatches = true;
		} else {
			completionCount = 0;
		}
	}

	if ( completionCount < 1 ) {
		completionReplaceArgIndex = 0;
		completionReplaceOffset = cursor;
		completionReplaceLength = 0;
		completionAppendSpace = false;
		completionPrependSlash = false;
		completionPopupVisible = false;
		completionScroll = 0;
		completionSnapshotValid = true;
		completionSnapshotCursor = cursor;
		idStr::Copynz( completionSnapshotBuffer, buffer, sizeof( completionSnapshotBuffer ) );
		return;
	}

	completionAppendSpace = appendSpace;
	completionPrependSlash = ( completionSegmentStart == 0 && firstArg &&
		completionReplaceOffset == 0 && buffer[0] != '\\' && buffer[0] != '/' );
	if ( !usedFuzzyMatches ) {
		SortCompletionMatches();
	}

	if ( previousMatch[0] != '\0' ) {
		for ( int i = 0; i < completionCount; ++i ) {
			if ( idStr::Icmp( completionMatches[i], previousMatch ) == 0 ) {
				completionSelection = i;
				break;
			}
		}
	}

	if ( completionReplaceLength > 0 ) {
		for ( int i = 0; i < completionCount; ++i ) {
			if ( static_cast<int>( strlen( completionMatches[i] ) ) == completionReplaceLength &&
				idStr::Icmpn( buffer + completionReplaceOffset, completionMatches[i], completionReplaceLength ) == 0 ) {
				completionSelection = i;
				break;
			}
		}
	}

	if ( ShouldHideMatchedCompletionPopup() ) {
		completionCount = 0;
		completionSelection = 0;
		completionScroll = 0;
		completionReplaceArgIndex = 0;
		completionReplaceOffset = cursor;
		completionReplaceLength = 0;
		completionAppendSpace = false;
		completionPopupVisible = false;
		completionPrependSlash = false;
		completionSnapshotValid = true;
		completionSnapshotCursor = cursor;
		idStr::Copynz( completionSnapshotBuffer, buffer, sizeof( completionSnapshotBuffer ) );
		return;
	}

	completionAppendSpace = ( completionCount == 1 );
	completionPopupChars = MeasureCompletionPopupChars();
	ClampCompletionScroll( true );
	completionPopupVisible = true;
	completionSnapshotValid = true;
	completionSnapshotCursor = cursor;
	idStr::Copynz( completionSnapshotBuffer, buffer, sizeof( completionSnapshotBuffer ) );
}

/*
================
idConsoleLocal::MeasureCompletionPopupChars

Width in characters of the widest popup row, CVar value included. Measured once
per rebuilt list: the popup geometry is queried several times a frame, and a
whole name family can be a thousand rows.
================
*/
int idConsoleLocal::MeasureCompletionPopupChars( void ) const {
	int longest = 0;

	for ( int i = 0; i < completionCount; ++i ) {
		char cvarValue[MAX_EDIT_LINE];
		bool modified;
		size_t matchLength = strlen( completionMatches[i] );
		if ( GetCompletionCvarInfo( completionMatches[i], cvarValue, sizeof( cvarValue ), &modified ) ) {
			matchLength += 3 + strlen( cvarValue );
		}
		const int matchLen = idLib::SizeToInt( matchLength, "idConsoleLocal::MeasureCompletionPopupChars" );
		if ( matchLen > longest ) {
			longest = matchLen;
		}
	}
	return longest;
}

/*
================
idConsoleLocal::ApplySelectedCompletion
================
*/
void idConsoleLocal::ApplySelectedCompletion( int direction ) {
	char completedBuffer[MAX_EDIT_LINE];
	if ( !CompletionPopupEnabled() ) {
		consoleField.AutoComplete();
		InvalidateCompletionState();
		return;
	}

	RefreshCompletionState();
	if ( completionCount < 1 ) {
		consoleField.AutoComplete();
		InvalidateCompletionState();
		return;
	}

	if ( direction < 0 ) {
		if ( !IsCurrentSegmentCompletionMatch( completionMatches[completionSelection] ) ) {
			completionSelection = completionCount - 1;
		} else if ( completionCount > 1 ) {
			completionSelection = ( completionSelection + completionCount - 1 ) % completionCount;
		}
	} else if ( direction > 0 && IsCurrentSegmentCompletionMatch( completionMatches[completionSelection] ) && completionCount > 1 ) {
		completionSelection = ( completionSelection + 1 ) % completionCount;
	}

	const char *selectedMatch = completionMatches[completionSelection];
	const char *buffer = consoleField.GetBuffer();
	const int matchLen = static_cast<int>( strlen( selectedMatch ) );
	const int len = consoleField.GetLength();
	int replaceOffset = completionReplaceOffset;
	int replaceLength = completionReplaceLength;
	int suffixOffset = replaceOffset + replaceLength;
	int outLen = 0;

	if ( replaceOffset < 0 ) {
		replaceOffset = 0;
	} else if ( replaceOffset > len ) {
		replaceOffset = len;
	}
	if ( replaceLength < 0 ) {
		replaceLength = 0;
	}
	suffixOffset = replaceOffset + replaceLength;
	if ( suffixOffset > len ) {
		suffixOffset = len;
	}

	bool addSpace = false;
	const char next = buffer[suffixOffset];
	if ( completionAppendSpace && ( next == '\0' || next == ';' || next > ' ' ) ) {
		addSpace = true;
	}

	if ( completionPrependSlash && outLen < MAX_EDIT_LINE - 1 ) {
		completedBuffer[outLen++] = '/';
	}

	int copyLen = Min( replaceOffset, MAX_EDIT_LINE - 1 - outLen );
	if ( copyLen > 0 ) {
		memcpy( completedBuffer + outLen, buffer, copyLen );
		outLen += copyLen;
	}

	copyLen = Min( matchLen, MAX_EDIT_LINE - 1 - outLen );
	if ( copyLen > 0 ) {
		memcpy( completedBuffer + outLen, selectedMatch, copyLen );
		outLen += copyLen;
	}
	if ( addSpace && outLen < MAX_EDIT_LINE - 1 ) {
		completedBuffer[outLen++] = ' ';
	}

	copyLen = Min( len - suffixOffset, MAX_EDIT_LINE - 1 - outLen );
	if ( copyLen > 0 ) {
		memcpy( completedBuffer + outLen, buffer + suffixOffset, copyLen );
		outLen += copyLen;
	}
	completedBuffer[outLen] = '\0';

	consoleField.SetBuffer( completedBuffer );
	consoleField.SetCursor( ( completionPrependSlash ? 1 : 0 ) + replaceOffset + matchLen + ( addSpace ? 1 : 0 ) );
	consoleField.ClampCursorAndScroll();
	ClearInputSelection();
	focus = CON_FOCUS_INPUT;
	ClearLogSelection();
	InvalidateCompletionState();
}

/*
================
idConsoleLocal::EnterAcceptsCompletion

Enter takes the highlighted popup entry only when that changes the line. When
the highlighted entry already is the token under the cursor, as "60" is after
typing "com_maxfps 60" while 600-609 are still listed, there is nothing left to
complete and Enter runs the line, as it does with the popup closed.
================
*/
bool idConsoleLocal::EnterAcceptsCompletion( void ) {
	if ( !HasActiveCompletionPopup() ) {
		return false;
	}

	RefreshCompletionState();
	if ( !HasActiveCompletionPopup() || completionSelection < 0 || completionSelection >= completionCount ) {
		return false;
	}
	return !IsCurrentSegmentCompletionMatch( completionMatches[completionSelection] );
}

/*
================
idConsoleLocal::GetCompletionPopupGeometry
================
*/
bool idConsoleLocal::GetCompletionPopupGeometry( float &popupX, float &popupY, float &popupW, float &popupH, int &first, int &visibleCount ) {
	if ( !CompletionPopupEnabled() ) {
		completionPopupVisible = false;
		return false;
	}

	RefreshCompletionState();
	if ( completionCount < 1 || textDragging || focus != CON_FOCUS_INPUT ) {
		completionPopupVisible = false;
		return false;
	}

	completionPopupVisible = true;
	visibleCount = GetCompletionVisibleCount();
	ClampCompletionScroll( false );
	first = completionScroll;

	// openQ4: the retained panel's card, as it was laid out
	if ( retainedDrawn ) {
		if ( !GetRetainedRect( retainedLayout.comp, popupX, popupY, popupW, popupH ) ) {
			popupX = popupY = popupW = popupH = 0.0f;
		}
		return true;
	}

	int longest = Max( 8, completionPopupChars );

	float consoleX, consoleY, consoleW, consoleH;
	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );
	const int maxChars = Max( 8, idMath::FtoiFast( ( consoleW - 6.0f * smallCharWidth ) / smallCharWidth ) );
	longest = Min( longest, maxChars );

	float scrollbarReserve = 0.0f;
	if ( completionCount > visibleCount ) {
		scrollbarReserve = CON_SCROLLBAR_BASE_WIDTH + CON_SCROLLBAR_HOVER_GROW + CON_SCROLLBAR_SIDE_PAD * 2.0f + 1.0f;
	}

	popupW = ( longest + 2 ) * smallCharWidth + scrollbarReserve;
	popupH = visibleCount * SMALLCHAR_HEIGHT + 4.0f;
	popupX = 2.0f * smallCharWidth;
	if ( popupX + popupW > consoleX + consoleW - smallCharWidth ) {
		popupX = consoleX + consoleW - popupW - smallCharWidth;
	}
	if ( popupX < consoleX + smallCharWidth ) {
		popupX = consoleX + smallCharWidth;
	}

	popupY = vislines - SMALLCHAR_HEIGHT * GetFooterRows() - popupH - 4.0f;
	if ( popupY < 0.0f ) {
		popupY = 0.0f;
	}
	return true;
}

/*
================
idConsoleLocal::IsPointInCompletionPopup
================
*/
bool idConsoleLocal::IsPointInCompletionPopup( float x, float y ) {
	float popupX, popupY, popupW, popupH;
	int first, visibleCount;

	if ( !GetCompletionPopupGeometry( popupX, popupY, popupW, popupH, first, visibleCount ) ) {
		return false;
	}

	return x >= popupX && x <= popupX + popupW && y >= popupY && y <= popupY + popupH;
}

/*
================
idConsoleLocal::GetCompletionScrollbarGeometry
================
*/
bool idConsoleLocal::GetCompletionScrollbarGeometry( float hoverFrac, float &trackX, float &trackY, float &trackW, float &trackH, float &thumbY, float &thumbH, float *hitX, float *hitW ) {
	float popupX, popupY, popupW, popupH;
	int first, visibleCount;

	if ( !GetCompletionPopupGeometry( popupX, popupY, popupW, popupH, first, visibleCount ) ) {
		return false;
	}
	if ( completionCount <= visibleCount || visibleCount < 1 ) {
		return false;
	}

	if ( retainedDrawn ) {
		float laneX, laneW;
		if ( !GetRetainedRect( retainedLayout.compScroll, laneX, trackY, laneW, trackH ) ) {
			return false;
		}
		const float right = laneX + laneW;
		trackW = ( CON_SCROLLBAR_BASE_WIDTH + CON_SCROLLBAR_HOVER_GROW * hoverFrac ) * retainedLayout.dpX;
		trackX = right - trackW;
		if ( hitX != NULL ) {
			*hitX = laneX - CON_SCROLLBAR_HIT_PAD * retainedLayout.dpX;
		}
		if ( hitW != NULL ) {
			*hitW = laneW + 2.0f * CON_SCROLLBAR_HIT_PAD * retainedLayout.dpX;
		}
		float top, size;
		const int maxScroll = completionCount - visibleCount;
		oq4console::ThumbPercent( visibleCount, completionCount, maxScroll > 0 ? static_cast<float>( first ) / maxScroll : 0.0f, 12.0f, top, size );
		thumbY = trackY + trackH * top / 100.0f;
		thumbH = trackH * size / 100.0f;
		return true;
	}

	const float contentY = popupY + 2.0f;
	const float contentH = visibleCount * SMALLCHAR_HEIGHT;
	GetScrollbarFrameGeometry( popupX + 1.0f, popupW - 2.0f, contentY, contentH, hoverFrac, trackX, trackY, trackW, trackH, hitX, hitW );

	const int maxScroll = completionCount - visibleCount;
	const float displayFracValue = ( maxScroll <= 0 ) ? 0.0f : static_cast<float>( first ) / static_cast<float>( maxScroll );
	GetScrollbarThumbGeometry( contentY, contentH, visibleCount, completionCount, displayFracValue, thumbY, thumbH );
	return true;
}

/*
================
idConsoleLocal::GetCompletionSelectionFromMouse
================
*/
bool idConsoleLocal::GetCompletionSelectionFromMouse( int &selection ) {
	float popupX, popupY, popupW, popupH;
	int first, visibleCount;

	if ( !GetCompletionPopupGeometry( popupX, popupY, popupW, popupH, first, visibleCount ) ) {
		return false;
	}
	if ( retainedDrawn ) {
		const float rowsTop = popupY + oq4console::RETAINED_COMPLETION_PAD * retainedLayout.dpY;
		const float rowH = oq4console::RETAINED_COMPLETION_ROW_HEIGHT * retainedLayout.dpY;
		if ( rowH <= 0.0f || mouseX < popupX || mouseX > popupX + popupW || mouseY < rowsTop || mouseY >= rowsTop + visibleCount * rowH ) {
			return false;
		}
		const int row = idMath::FtoiFast( ( mouseY - rowsTop ) / rowH );
		if ( row < 0 || row >= visibleCount ) {
			return false;
		}
		selection = first + row;
		return true;
	}
	if ( mouseX < popupX || mouseX > popupX + popupW || mouseY < popupY + 2.0f || mouseY >= popupY + 2.0f + visibleCount * SMALLCHAR_HEIGHT ) {
		return false;
	}

	const int rowIndex = idMath::FtoiFast( ( mouseY - ( popupY + 2.0f ) ) / SMALLCHAR_HEIGHT );
	if ( rowIndex < 0 || rowIndex >= visibleCount ) {
		return false;
	}

	selection = first + rowIndex;
	return true;
}

/*
================
idConsoleLocal::SetCompletionScrollFraction
================
*/
void idConsoleLocal::SetCompletionScrollFraction( float frac ) {
	const int visibleCount = GetCompletionVisibleCount();
	const int maxScroll = completionCount - visibleCount;
	if ( maxScroll <= 0 ) {
		completionScroll = 0;
		return;
	}

	completionScroll = idMath::FtoiFast( idMath::ClampFloat( 0.0f, 1.0f, frac ) * maxScroll + 0.5f );
	ClampCompletionScroll( false );
}

/*
================
idConsoleLocal::UpdateCompletionScrollbarDrag
================
*/
void idConsoleLocal::UpdateCompletionScrollbarDrag( void ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;

	if ( !completionScrollbarDragging || !idKeyInput::IsDown( K_MOUSE1 ) ) {
		return;
	}

	if ( !GetCompletionScrollbarGeometry( completionScrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH ) ) {
		completionScrollbarDragging = false;
		return;
	}

	if ( trackH <= thumbH ) {
		completionScroll = 0;
		return;
	}

	const float frac = ( mouseY - completionScrollbarDragOffset - trackY ) / ( trackH - thumbH );
	SetCompletionScrollFraction( frac );
}

/*
================
idConsoleLocal::UpdateCompletionScrollbarHover
================
*/
void idConsoleLocal::UpdateCompletionScrollbarHover( void ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;
	float hitX, hitW;
	bool hot = false;

	if ( !idKeyInput::IsDown( K_MOUSE1 ) ) {
		completionScrollbarDragging = false;
	}

	EnsureMouseInitialized();

	if ( GetCompletionScrollbarGeometry( completionScrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH, &hitX, &hitW ) ) {
		if ( completionScrollbarDragging ||
			( mouseX >= hitX && mouseX <= hitX + hitW && mouseY >= trackY && mouseY <= trackY + trackH ) ) {
			hot = true;
		}
	}

	UpdateScrollbarHoverValue( completionScrollbarHover, completionScrollbarDragging, hot );
	UpdateCompletionScrollbarDrag();
}

/*
================
idConsoleLocal::GetScrollStep
================
*/
int idConsoleLocal::GetScrollStep( int lines ) const {
	if ( lines > 0 ) {
		return lines;
	}

	const int maxLines = Max( 1, GetLogRowCount() - 1 );
	if ( lines == 0 ) {
		return maxLines;
	}

	int step = con_scrollLines.GetInteger();
	if ( step < 1 ) {
		step = 1;
	}
	if ( step > maxLines ) {
		step = maxLines;
	}
	return step;
}

/*
================
idConsoleLocal::PageUp
================
*/
void idConsoleLocal::PageUp( void ) {
	display -= GetScrollStep();
	ClampDisplay();
}

/*
================
idConsoleLocal::PageDown
================
*/
void idConsoleLocal::PageDown( void ) {
	display += GetScrollStep();
	ClampDisplay();
}

/*
================
idConsoleLocal::Top
================
*/
void idConsoleLocal::Top( void ) {
	display = 0;
	ClampDisplay();
}

/*
================
idConsoleLocal::Bottom
================
*/
void idConsoleLocal::Bottom( void ) {
	display = current;
	ClampDisplay();
}


/*
=============================================================================

CONSOLE LINE EDITING

==============================================================================
*/

/*
====================
idConsoleLocal::InputKeyDownEvent
====================
*/
bool idConsoleLocal::InputKeyDownEvent( int key ) {
	const int lowerKey = ( key >= 0 && key < 128 ) ? tolower( key ) : key;

	if ( HandleLogSelectionKey( key ) ) {
		return true;
	}

	// openQ4: the popup takes the arrows, the page keys and Enter. Home and End
	// stay with the edit line: the popup shows for nearly every half-typed
	// command, and while it took them too the caret could not be sent to either
	// end of the line, nor the line selected from the caret with Shift.
	if ( HasActiveCompletionPopup() ) {
		switch ( key ) {
			case K_UPARROW:
			case K_KP_UPARROW:
				MoveCompletionSelection( -1 );
				return true;
			case K_DOWNARROW:
			case K_KP_DOWNARROW:
				MoveCompletionSelection( 1 );
				return true;
			// openQ4: the wheel works on what the pointer is over. It used to
			// walk the popup wherever the pointer was, so the log could not be
			// scrolled while a completion list was showing, which is whenever a
			// command is half typed. Over the list it stops at the ends: wrapping
			// is for the arrow keys, a wheel that rolls past the top should not
			// land on the last entry.
			case K_MWHEELUP:
			case K_MWHEELDOWN:
				if ( !IsPointInCompletionPopup( mouseX, mouseY ) ) {
					break;
				}
				completionSelection = idMath::ClampInt( 0, completionCount - 1,
					completionSelection + ( key == K_MWHEELUP ? -1 : 1 ) );
				ClampCompletionScroll( true );
				return true;
			case K_PGUP:
				completionSelection = Max( 0, completionSelection - CON_COMPLETION_MAX_VISIBLE );
				ClampCompletionScroll( true );
				return true;
			case K_PGDN:
				completionSelection = Min( completionCount - 1, completionSelection + CON_COMPLETION_MAX_VISIBLE );
				ClampCompletionScroll( true );
				return true;
			case K_ENTER:
			case K_KP_ENTER:
				if ( EnterAcceptsCompletion() ) {
					ApplySelectedCompletion( 0 );
					DismissCompletionPopup();
					return true;
				}
				break;
			default:
				break;
		}

		if ( idKeyInput::IsDown( K_CTRL ) ) {
			if ( lowerKey == 'p' ) {
				MoveCompletionSelection( -1 );
				return true;
			}
			if ( lowerKey == 'n' ) {
				MoveCompletionSelection( 1 );
				return true;
			}
		}
	}

	if ( idKeyInput::IsDown( K_CTRL ) ) {
		switch ( lowerKey ) {
			case 'a':
				if ( focus == CON_FOCUS_LOG ) {
					SelectAllLog();
				} else {
					SelectAllInput();
				}
				return true;
			case 'c':
				CopySelection();
				return true;
			case 'v':
				PasteClipboardToInput();
				return true;
			case 'x':
				CutInputSelection();
				return true;
			default:
				break;
		}
	}

	if ( key == K_INS || key == K_KP_INS ) {
		if ( idKeyInput::IsDown( K_SHIFT ) ) {
			PasteClipboardToInput();
		} else {
			idKeyInput::SetOverstrikeMode( !idKeyInput::GetOverstrikeMode() );
		}
		return true;
	}

	if ( key == K_TAB ) {
		ApplySelectedCompletion( idKeyInput::IsDown( K_SHIFT ) ? -1 : 1 );
		return true;
	}

	switch ( key ) {
		case K_BACKSPACE:
			if ( HasInputSelection() ) {
				DeleteInputSelection();
			} else if ( consoleField.GetCursor() > 0 ) {
				DeleteInputRange( consoleField.GetCursor() - 1, consoleField.GetCursor() );
			}
			return true;
		case K_DEL:
			if ( HasInputSelection() ) {
				DeleteInputSelection();
			} else if ( consoleField.GetCursor() < consoleField.GetLength() ) {
				DeleteInputRange( consoleField.GetCursor(), consoleField.GetCursor() + 1 );
			}
			return true;
		case K_LEFTARROW:
			if ( idKeyInput::IsDown( K_SHIFT ) ) {
				SetInputCursor( idKeyInput::IsDown( K_CTRL ) ? SeekWordCursor( consoleField.GetCursor(), -1 ) : consoleField.GetCursor() - 1, true );
			} else if ( HasInputSelection() ) {
				int start, end;
				GetInputSelectionRange( start, end );
				SetInputCursor( start, false );
			} else {
				SetInputCursor( idKeyInput::IsDown( K_CTRL ) ? SeekWordCursor( consoleField.GetCursor(), -1 ) : consoleField.GetCursor() - 1, false );
			}
			return true;
		case K_RIGHTARROW:
			if ( idKeyInput::IsDown( K_SHIFT ) ) {
				SetInputCursor( idKeyInput::IsDown( K_CTRL ) ? SeekWordCursor( consoleField.GetCursor(), 1 ) : consoleField.GetCursor() + 1, true );
			} else if ( HasInputSelection() ) {
				int start, end;
				GetInputSelectionRange( start, end );
				SetInputCursor( end, false );
			} else {
				SetInputCursor( idKeyInput::IsDown( K_CTRL ) ? SeekWordCursor( consoleField.GetCursor(), 1 ) : consoleField.GetCursor() + 1, false );
			}
			return true;
		case K_HOME:
			SetInputCursor( 0, idKeyInput::IsDown( K_SHIFT ) );
			return true;
		case K_END:
			SetInputCursor( consoleField.GetLength(), idKeyInput::IsDown( K_SHIFT ) );
			return true;
		default:
			return false;
	}
}

/*
====================
idConsoleLocal::MouseMoveEvent
====================
*/
void idConsoleLocal::MouseMoveEvent( int dx, int dy ) {
	int line, column;

	EnsureMouseInitialized();
	mouseX += dx;
	mouseY += dy;

	if ( scrollbarDragging ) {
		UpdateScrollbarDrag();
		return;
	}
	if ( completionScrollbarDragging ) {
		UpdateCompletionScrollbarDrag();
		return;
	}

	if ( textDragPending && idKeyInput::IsDown( K_MOUSE1 ) ) {
		const float moveX = idMath::Fabs( mouseX - textDragStartMouseX );
		const float moveY = idMath::Fabs( mouseY - textDragStartMouseY );
		if ( moveX >= CON_TEXT_DRAG_THRESHOLD || moveY >= CON_TEXT_DRAG_THRESHOLD ) {
			BeginTextDrag( textDragFromInput );
		}
	}

	if ( textDragging ) {
		UpdateTextDragTarget();
		return;
	}

	if ( inputSelecting && idKeyInput::IsDown( K_MOUSE1 ) ) {
		SetInputCursor( GetInputCursorFromMouse(), true );
	}
	if ( logSelecting && idKeyInput::IsDown( K_MOUSE1 ) && GetLogPositionFromMouse( line, column ) ) {
		SetLogCursor( line, column, true );
	}

	UpdateScrollbarDrag();
}

/*
====================
idConsoleLocal::MouseKeyEvent
====================
*/
bool idConsoleLocal::MouseKeyEvent( int key, bool down ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;
	float hitX, hitW;
	float inputX, inputY, inputW, inputH;
	bool dismissedCompletionPopup;
	bool popupActive;
	int completionHit;
	int line, column;

	if ( !down ) {
		if ( key == K_MOUSE1 ) {
			scrollbarDragging = false;
			completionScrollbarDragging = false;
			inputSelecting = false;
			logSelecting = false;
			if ( textDragging ) {
				FinishTextDrag();
			} else if ( textDragPending ) {
				if ( textDragFromInput ) {
					SetInputCursor( GetInputCursorFromMouse(), false );
				} else if ( GetLogPositionFromMouse( line, column ) ) {
					SetLogCursor( line, column, false );
				}
				ClearTextDragState();
			}
		}
		return key >= K_MOUSE1 && key <= K_MOUSE8;
	}

	if ( key < K_MOUSE1 || key > K_MOUSE8 ) {
		return false;
	}

	EnsureMouseInitialized();
	dismissedCompletionPopup = false;
	popupActive = HasActiveCompletionPopup();

	if ( key == K_MOUSE1 && !IsPointInConsoleRect( mouseX, mouseY ) ) {
		CloseFromInput();
		return true;
	}

	// openQ4 (PAD-05): the retained panel's keyboard key shows or hides the
	// on-screen keyboard
	float keysX, keysY, keysW, keysH;
	if ( key == K_MOUSE1 && GetRetainedRect( retainedLayout.keys, keysX, keysY, keysW, keysH ) &&
		mouseX >= keysX && mouseX <= keysX + keysW && mouseY >= keysY && mouseY <= keysY + keysH ) {
		keyboardPreference = keyboardShown ? -1 : 1;
		return true;
	}

	if ( key == K_MOUSE1 && popupActive && !IsPointInCompletionPopup( mouseX, mouseY ) ) {
		DismissCompletionPopup();
		dismissedCompletionPopup = true;
		popupActive = false;
	}

	if ( key == K_MOUSE1 && popupActive &&
		GetCompletionScrollbarGeometry( completionScrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH, &hitX, &hitW ) &&
		mouseX >= hitX && mouseX <= hitX + hitW && mouseY >= trackY && mouseY <= trackY + trackH ) {
		ClearTextDragState();
		scrollbarDragging = false;
		completionScrollbarDragging = true;
		inputSelecting = false;
		logSelecting = false;
		completionScrollbarDragOffset = ( mouseY >= thumbY && mouseY <= thumbY + thumbH ) ? ( mouseY - thumbY ) : ( thumbH * 0.5f );
		UpdateCompletionScrollbarDrag();
		return true;
	}

	if ( key == K_MOUSE1 && popupActive && GetCompletionSelectionFromMouse( completionHit ) ) {
		ClearTextDragState();
		scrollbarDragging = false;
		completionScrollbarDragging = false;
		inputSelecting = false;
		logSelecting = false;
		completionSelection = completionHit;
		ApplySelectedCompletion( 0 );
		DismissCompletionPopup();
		return true;
	}

	if ( key == K_MOUSE1 &&
		GetScrollbarGeometry( scrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH, &hitX, &hitW ) &&
		mouseX >= hitX && mouseX <= hitX + hitW && mouseY >= trackY && mouseY <= trackY + trackH ) {
		ClearTextDragState();
		scrollbarDragging = true;
		inputSelecting = false;
		logSelecting = false;
		scrollbarDragOffset = ( mouseY >= thumbY && mouseY <= thumbY + thumbH ) ? ( mouseY - thumbY ) : ( thumbH * 0.5f );
		UpdateScrollbarDrag();
		if ( dismissedCompletionPopup ) {
			DismissCompletionPopup();
		}
		return true;
	}

	if ( key == K_MOUSE1 && GetInputAreaRect( inputX, inputY, inputW, inputH ) &&
		mouseY >= inputY && mouseY <= inputY + inputH && mouseX >= 0.0f && mouseX <= SCREEN_WIDTH ) {
		const int inputCursor = GetInputCursorFromMouse();

		if ( !idKeyInput::IsDown( K_SHIFT ) && IsInputSelectionHit( inputCursor ) ) {
			GetInputSelectionRange( textDragSourceStart, textDragSourceEnd );
			textDragPending = true;
			textDragFromInput = true;
			textDragStartMouseX = mouseX;
			textDragStartMouseY = mouseY;
			inputSelecting = false;
			logSelecting = false;
			focus = CON_FOCUS_INPUT;
			if ( dismissedCompletionPopup ) {
				DismissCompletionPopup();
			}
			return true;
		}

		ClearTextDragState();
		SetInputCursor( inputCursor, idKeyInput::IsDown( K_SHIFT ) );
		if ( !idKeyInput::IsDown( K_SHIFT ) ) {
			ClearLogSelection();
		}
		inputSelecting = true;
		logSelecting = false;
		if ( dismissedCompletionPopup ) {
			DismissCompletionPopup();
		}
		return true;
	}

	if ( key == K_MOUSE1 && GetLogPositionFromMouse( line, column ) ) {
		if ( !idKeyInput::IsDown( K_SHIFT ) && IsLogSelectionHit( line, column ) ) {
			textDragPending = true;
			textDragFromInput = false;
			textDragStartMouseX = mouseX;
			textDragStartMouseY = mouseY;
			inputSelecting = false;
			logSelecting = false;
			if ( dismissedCompletionPopup ) {
				DismissCompletionPopup();
			}
			return true;
		}

		ClearTextDragState();
		ClearInputSelection();
		SetLogCursor( line, column, idKeyInput::IsDown( K_SHIFT ) && focus == CON_FOCUS_LOG );
		inputSelecting = false;
		logSelecting = true;
		if ( dismissedCompletionPopup ) {
			DismissCompletionPopup();
		}
		return true;
	}

	if ( dismissedCompletionPopup ) {
		DismissCompletionPopup();
	}
	return true;
}

/*
====================
KeyDownEvent

Handles history and console scrollback
====================
*/
void idConsoleLocal::KeyDownEvent( int key ) {
	if ( !commandHistoryLoaded ) {
		LoadCommandHistory();
	}

	if ( key >= K_F1 && key <= K_F12 ) {
		idKeyInput::ExecKeyBinding( key );
		return;
	}

	if ( key == 'l' && idKeyInput::IsDown( K_CTRL ) ) {
		Clear();
		return;
	}

	// openQ4: Escape puts away what is open, innermost first: the completion
	// list, then the console. The session used to take it before the console
	// saw it, which in a game closed the console and opened the menu in one
	// press, and over a menu did nothing at all.
	if ( key == K_ESCAPE ) {
		if ( HasActiveCompletionPopup() ) {
			DismissCompletionPopup();
		} else {
			CloseFromInput();
		}
		return;
	}

	// openQ4: Ctrl+Home and Ctrl+End reach the ends of the scrollback. They
	// were tested after the edit line had already taken Home and End, so they
	// never ran. With Shift they still extend a selection.
	if ( ( key == K_HOME || key == K_END ) && idKeyInput::IsDown( K_CTRL ) && !idKeyInput::IsDown( K_SHIFT ) ) {
		if ( key == K_HOME ) {
			Top();
		} else {
			Bottom();
		}
		return;
	}

	if ( key == K_ENTER || key == K_KP_ENTER ) {
		if ( EnterAcceptsCompletion() ) {
			ApplySelectedCompletion( 0 );
			DismissCompletionPopup();
			return;
		}

		// openQ4: a command's output prints at the end of the log, so running
		// one from a scrolled-back view returns there instead of leaving the
		// answer out of sight
		Bottom();

		const bool privateCommand = cvarSystem != NULL &&
			cvarSystem->CommandContainsPrivateCVar( consoleField.GetBuffer() );
		if ( privateCommand ) {
			common->Printf( "]<private command redacted>\n" );
		} else {
			common->Printf( "]%s\n", consoleField.GetBuffer() );
		}
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, consoleField.GetBuffer() );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "\n" );

		if ( !privateCommand && oq4console::ShouldRecordHistoryLine( consoleField.GetBuffer(), nextHistoryLine > 0 ?
				historyEditLines[( nextHistoryLine - 1 ) % COMMAND_HISTORY].GetBuffer() : NULL ) ) {
			historyEditLines[nextHistoryLine % COMMAND_HISTORY] = consoleField;
			nextHistoryLine++;
			SaveCommandHistory();
		}
		historyLine = nextHistoryLine;
		historyDraft.Clear();

		consoleField.Clear();
		consoleField.SetWidthInChars( InputWidthInChars() );
		ClearInputSelection();
		ClearLogSelection();
		focus = CON_FOCUS_INPUT;
		RebuildCompletionState();

		session->UpdateScreen();
		return;
	}

	if ( InputKeyDownEvent( key ) ) {
		return;
	}

	if ( ( key == K_UPARROW ) ||
		 ( ( tolower( key ) == 'p' ) && idKeyInput::IsDown( K_CTRL ) ) ) {
		RecallHistoryLine( oq4console::HistoryOlder( historyLine, nextHistoryLine, COMMAND_HISTORY ) );
		return;
	}

	if ( ( key == K_DOWNARROW ) ||
		 ( ( tolower( key ) == 'n' ) && idKeyInput::IsDown( K_CTRL ) ) ) {
		RecallHistoryLine( oq4console::HistoryNewer( historyLine, nextHistoryLine ) );
		return;
	}

	// openQ4: one step per key event. A held key repeats through the system's
	// own key repeat, which arrives here as further key-down events, like every
	// other key of the edit line. The engine used to add its own repeat on top,
	// from 200 ms after the press and once per drawn frame: at 240 Hz that was
	// 1440 lines a second until the system's repeat took over, enough to cross
	// the whole scrollback in a short hold. It also ran with the console
	// closed, so Page Up held in a game scrolled the hidden log away from its
	// end.
	if ( key == K_PGUP || key == K_MWHEELUP ) {
		PageUp();
		return;
	}
	if ( key == K_PGDN || key == K_MWHEELDOWN ) {
		PageDown();
		return;
	}

	consoleField.KeyDownEvent( key );
	RebuildCompletionState();
}

/*
==============
idConsoleLocal::RecallHistoryLine

Puts a history line, or at nextHistoryLine the line that was being typed, in the
edit field. The typed line is kept when browsing starts: stepping back down
used to show slot nextHistoryLine of the ring, which is blank only until the
history has wrapped and from then on holds the oldest command.
==============
*/
void idConsoleLocal::RecallHistoryLine( int line ) {
	if ( line == historyLine ) {
		return;
	}

	if ( historyLine == nextHistoryLine ) {
		historyDraft = consoleField;
	}
	historyLine = line;

	if ( historyLine == nextHistoryLine ) {
		consoleField = historyDraft;
	} else {
		consoleField = historyEditLines[historyLine % COMMAND_HISTORY];
		consoleField.SetCursor( consoleField.GetLength() );
	}
	consoleField.SetWidthInChars( InputWidthInChars() );
	consoleField.ClampCursorAndScroll();
	ClearInputSelection();
	ClearLogSelection();
	focus = CON_FOCUS_INPUT;
	RebuildCompletionState();
}

/*
==============
SetDisplayFraction

Causes the console to start opening the desired amount.
==============
*/
void idConsoleLocal::SetDisplayFraction( float frac ) {
	finalFrac = frac;
	fracTime = common->GetPresentationTime();
}

/*
==============
UpdateDisplayFraction

Scrolls the console up or down based on conspeed
==============
*/
void idConsoleLocal::UpdateDisplayFraction( void ) {
	if ( con_speed.GetFloat() <= 0.1f ) {
		fracTime = common->GetPresentationTime();
		displayFrac = finalFrac;
		return;
	}

	// scroll towards the destination height
	if ( finalFrac < displayFrac ) {
		displayFrac -= con_speed.GetFloat() * ( common->GetPresentationTime() - fracTime ) * 0.001f;
		if ( finalFrac > displayFrac ) {
			displayFrac = finalFrac;
		}
		fracTime = common->GetPresentationTime();
	} else if ( finalFrac > displayFrac ) {
		displayFrac += con_speed.GetFloat() * ( common->GetPresentationTime() - fracTime ) * 0.001f;
		if ( finalFrac < displayFrac ) {
			displayFrac = finalFrac;
		}
		fracTime = common->GetPresentationTime();
	}
}

/*
==============
ProcessEvent
==============
*/
bool	idConsoleLocal::ProcessEvent( const sysEvent_t *event, bool forceAccept ) {
	const bool layoutConsoleKey = event->evType == SE_KEY && !in_ignoreConsoleKey.GetBool() && openq4::Console_IsConsoleKey( event->evValue );
	const bool shiftEscape = event->evType == SE_KEY && event->evValue == K_ESCAPE && Console_EventHasShift( event );
	bool consoleKey = layoutConsoleKey || shiftEscape;

	if ( session != NULL && session->IsMainMenuIntroPlaying() ) {
		if ( keyCatching ) {
			Close();
			Sys_GrabMouseCursor( false );
			cvarSystem->SetCVarBool( "ui_chat", false );
		}
		return consoleKey;
	}

	// When disabled, keep the legacy retail requirement to hold Ctrl+Alt while
	// pressing the layout console key; Shift+Esc stays available on every layout.
	if ( !keyCatching && layoutConsoleKey && !shiftEscape && !con_allowConsole.GetBool() ) {
		if ( !idKeyInput::IsDown( K_CTRL ) || !idKeyInput::IsDown( K_ALT ) ) {
			consoleKey = false;
		}
	}

	// we always catch the console key event
	if ( !forceAccept && consoleKey ) {
		// ignore up events
		if ( event->evValue2 == 0 ) {
			return true;
		}

		consoleField.ClearAutoComplete();

		// a down event will toggle the destination lines
		if ( keyCatching ) {
			CloseFromInput();
		} else {
			// Holding Shift with the layout console key keeps the reduced-open behavior;
			// Shift+Esc opens at normal console height.
			OpenForInput( !shiftEscape && idKeyInput::IsDown( K_SHIFT ) );
		}
		return true;
	}

	// if we aren't key catching, dump all the other events
	if ( !forceAccept && !keyCatching ) {
		return false;
	}

	// handle key and character events
	if ( event->evType == SE_CHAR ) {
		// never send the console key as a character unless the layout console key is ignored
		if ( in_ignoreConsoleKey.GetBool() ||
			( event->evValue != Sys_GetConsoleKey( false ) && event->evValue != Sys_GetConsoleKey( true ) ) ) {
			InsertInputChar( event->evValue );
		}
		return true;
	}

	if ( event->evType == SE_MOUSE ) {
		MouseMoveEvent( event->evValue, event->evValue2 );
		return true;
	}

	if ( event->evType == SE_KEY ) {
		if ( event->evValue >= K_MOUSE1 && event->evValue <= K_MOUSE8 ) {
			return MouseKeyEvent( event->evValue, event->evValue2 != 0 );
		}

		if ( event->evValue2 == 0 ) {
			return true;
		}

		// A console that is forced to take events, as the editor's is, has
		// nothing to close and no game to hand the mouse back to.
		if ( forceAccept && event->evValue == K_ESCAPE ) {
			return true;
		}

		KeyDownEvent( event->evValue );
		return true;
	}

	// we don't handle things like mouse, joystick, and network packets
	return false;
}

/*
==============================================================================

PRINTING

==============================================================================
*/

/*
===============
Linefeed
===============
*/
void idConsoleLocal::Linefeed() {
	int		i;
	short *	line;

	// mark time for transparent overlay
	if ( current >= 0 ) {
		times[current % NUM_CON_TIMES] = common->GetPresentationTime();
	}

	x = 0;
	if ( display == current ) {
		display++;
		displayLine = static_cast<float>( display );
	}
	current++;
	if ( current - display >= CON_MAX_TOTAL_LINES ) {
		display = current - CON_MAX_TOTAL_LINES + 1;
		displayLine = static_cast<float>( display );
	}
	line = LinePtr( current );
	for ( i = 0; i < CON_LINE_STRIDE; i++ ) {
		line[i] = (idStr::ColorIndex(C_COLOR_CONSOLE)<<8) | ' ';
	}
}


/*
================
Print

Handles cursor positioning, line wrapping, etc
================
*/
void idConsoleLocal::Print( const char *txt ) {
#ifdef ID_ALLOW_TOOLS
	RadiantPrint( txt );

	if( com_editors & EDITOR_MATERIAL ) {
		MaterialEditorPrintConsole(txt);
	}
#endif

	if ( txt == NULL || txt[0] == '\0' ) {
		return;
	}

	UpdateLayoutMetrics();
	// openQ4: idStr grows 32 bytes at a time and copies itself whenever it does,
	// so nearly every line printed used to copy the whole history - 1.5 MB once
	// it was full, and three times that for the trim below, which also ran on
	// every line. Reserve the buffer once and trim in place a slack's worth at a
	// time; the replay only ever needs the tail, so what it rebuilds is the same.
	if ( printHistory.Allocated() < CON_HISTORY_RESERVE ) {
		printHistory.ReAllocate( CON_HISTORY_RESERVE, true );
	}
	printHistory.Append( txt );
	if ( printHistory.Length() > CON_HISTORY_MAX_CHARS + CON_HISTORY_TRIM_SLACK ) {
		const int drop = printHistory.Length() - CON_HISTORY_MAX_CHARS;
		memmove( &printHistory[0], &printHistory[drop], CON_HISTORY_MAX_CHARS + 1 );
		printHistory.CapLength( CON_HISTORY_MAX_CHARS );
	}

	PrintToBuffer( txt, true );
}


/*
==============================================================================

RETAINED PRESENTATION (openQ4)

The console is drawn by guis/console.rui while con_retained and ui_retained
are on and the document loads. The console keeps its model and its input;
each frame it is down it publishes what shows, the document lays it out, and
the boxes it laid out and the carets of the text it set come back for the
pointer: ConsolePresentation.h holds the rules between the two. The classic
character console stays for con_retained 0, the stock interface, a build or
an install without the document, a document that fails, and the editors.

==============================================================================
*/

static const char *const RETAINED_CONSOLE_GUI = "guis/console.rui";

#ifndef ID_DEDICATED
/*
================
Con_RetainedColour

A console cell's colour as the document's 0xRRGGBB number. The console's own
colour, which the classic console draws in its orange, is the panel's light
text; black, which cannot show on the panel, is a dark grey.
================
*/
static int Con_RetainedColour( int index ) {
	if ( index == idStr::ColorIndex( C_COLOR_CONSOLE ) ) {
		return 0xDCD6C4;
	}
	if ( index == idStr::ColorIndex( C_COLOR_BLACK ) || index == 0 ) {
		return 0x5C5C5C;
	}
	const idVec4 &colour = idStr::ColorForIndex( index );
	return oq4console::PackColour( colour[0], colour[1], colour[2] );
}
#endif

/*
================
Con_AppendCellUtf8

A console cell or edit-line byte, a character of the active code page, as UTF-8.
================
*/
static void Con_AppendCellUtf8( std::string &out, int cell ) {
	unsigned int codePoint = LangDict_UnicodeForByte( cell & 0xff );
	if ( codePoint == 0 || codePoint < ' ' ) {
		codePoint = '?';
	}
	if ( codePoint < 0x80 ) {
		out += static_cast<char>( codePoint );
	} else if ( codePoint < 0x800 ) {
		out += static_cast<char>( 0xC0 | ( codePoint >> 6 ) );
		out += static_cast<char>( 0x80 | ( codePoint & 0x3F ) );
	} else {
		out += static_cast<char>( 0xE0 | ( codePoint >> 12 ) );
		out += static_cast<char>( 0x80 | ( ( codePoint >> 6 ) & 0x3F ) );
		out += static_cast<char>( 0x80 | ( codePoint & 0x3F ) );
	}
}

/*
================
idConsoleLocal::RetainedPresentation

Whether the retained panel presents the console this frame, loading the
document the first time. A document that is missing, fails to load or stops
drawing hands the console back to the classic drawing for the session.
================
*/
bool idConsoleLocal::RetainedPresentation( void ) {
#ifdef ID_DEDICATED
	return false;
#else
	const bool wanted = con_retained.GetBool() && cvarSystem->GetCVarBool( "ui_retained" ) && !com_editorActive &&
		uiManager != NULL && fileSystem != NULL && renderSystem != NULL;
	if ( !wanted || retainedUnavailable ) {
		if ( retainedLayout.valid ) {
			// back to the classic console: its own line width again
			retainedLayout.valid = false;
			retainedDrawn = false;
			UpdateLayoutMetrics();
		}
		return false;
	}
	if ( retainedGui != NULL && UI_RetainedViewFailed( retainedGui ) ) {
		common->Warning( "console: '%s' stopped drawing; the classic console presents instead", RETAINED_CONSOLE_GUI );
		retainedGui = NULL;
		retainedUnavailable = true;
		return RetainedPresentation();
	}
	if ( retainedGui == NULL ) {
		if ( fileSystem->ReadFile( RETAINED_CONSOLE_GUI, NULL, NULL ) <= 0 ) {
			retainedUnavailable = true;
			return false;
		}
		retainedGui = uiManager->FindGui( RETAINED_CONSOLE_GUI, true, false, true );
		if ( retainedGui == NULL ) {
			common->Warning( "console: '%s' could not be loaded; the classic console presents instead", RETAINED_CONSOLE_GUI );
			retainedUnavailable = true;
			return false;
		}
		// The console takes its own input and draws its own pointer.
		retainedGui->SetInteractive( false );
		retainedState.clear();
		retainedPending = false;
	}
	return true;
#endif
}

#ifndef ID_DEDICATED
void idConsoleLocal::PublishString( const char *name, const char *value ) {
	std::string &last = retainedState[name];
	const std::string next = std::string( "s" ) + value;
	if ( last == next ) {
		return;
	}
	last = next;
	retainedGui->SetStateString( name, value );
	retainedPending = true;
}

void idConsoleLocal::PublishNumber( const char *name, float value ) {
	if ( !( value == value ) ) {
		value = 0.0f;
	}
	char text[32];
	idStr::snPrintf( text, sizeof( text ), "n%.3f", value );
	std::string &last = retainedState[name];
	if ( last == text ) {
		return;
	}
	last = text;
	retainedGui->SetStateFloat( name, value );
	retainedPending = true;
}

void idConsoleLocal::PublishBool( const char *name, bool value ) {
	std::string &last = retainedState[name];
	const char *next = value ? "b1" : "b0";
	if ( last == next ) {
		return;
	}
	last = next;
	retainedGui->SetStateBool( name, value );
	retainedPending = true;
}
#endif

/*
================
idConsoleLocal::RetainedLineText

A log line as the document sets it: its cells to the last that is not a space,
as UTF-8, and each cell's colour. A space takes the colour before it, so it
never starts a run of its own.
================
*/
int idConsoleLocal::RetainedLineText( int line, std::string &utf8, int *colours ) const {
	utf8.clear();
	if ( line < 0 || line > current || current - line >= CON_MAX_TOTAL_LINES ) {
		return 0;
	}
	const short *cells = LinePtr( line );
	int count = lineWidth;
	while ( count > 0 && ( cells[count - 1] & 0xff ) == ' ' ) {
		--count;
	}
	int colour = count > 0 ? ( cells[0] >> 8 ) & 0xff : 0;
	for ( int i = 0; i < count; ++i ) {
		const int cell = cells[i] & 0xff;
		if ( cell != ' ' ) {
			colour = ( cells[i] >> 8 ) & 0xff;
		}
		if ( colours != NULL ) {
			colours[i] = colour;
		}
		Con_AppendCellUtf8( utf8, cell );
	}
	return count;
}

/*
================
idConsoleLocal::RetainedCarets

The carets of `text` in a measuring node's font, in virtual units from the
text's start. False while the document has not laid out.
================
*/
bool idConsoleLocal::RetainedCarets( const char *node, const std::string &text, std::vector<float> &carets ) const {
#ifdef ID_DEDICATED
	return false;
#else
	return retainedGui != NULL && UI_RetainedTextCarets( retainedGui, node, text.c_str(), carets ) && !carets.empty();
#endif
}

/*
================
idConsoleLocal::RetainedLogColumn

The column of log line `line` a pointer at virtual `x` is over.
================
*/
int idConsoleLocal::RetainedLogColumn( int line, float x ) const {
	std::string text;
	const int count = RetainedLineText( line, text, NULL );
	std::vector<float> carets;
	const float local = x - retainedLayout.log[0];
	if ( count <= 0 || !RetainedCarets( "con-measure", text, carets ) ) {
		return idMath::ClampInt( 0, lineWidth, idMath::FtoiFast( local / retainedLayout.logAdvance + 0.5f ) );
	}
	return oq4console::NearestCaret( carets.data(), static_cast<int>( carets.size() ), local, retainedLayout.logAdvance, lineWidth );
}

/*
================
idConsoleLocal::RetainedInputColumn

The edit line's cursor position a pointer at virtual `x` is over.
================
*/
int idConsoleLocal::RetainedInputColumn( float x ) const {
	int prestep, drawLen;
	GetInputDrawInfo( prestep, drawLen );
	const char *buffer = consoleField.GetBuffer();
	std::string text;
	for ( int i = 0; i < drawLen; ++i ) {
		Con_AppendCellUtf8( text, static_cast<unsigned char>( buffer[prestep + i] ) );
	}
	const float local = x - retainedLayout.input[0];
	std::vector<float> carets;
	int column;
	if ( drawLen > 0 && RetainedCarets( "con-in-measure", text, carets ) ) {
		column = oq4console::NearestCaret( carets.data(), static_cast<int>( carets.size() ), local, retainedLayout.inputAdvance, drawLen );
	} else {
		column = idMath::FtoiFast( local / retainedLayout.inputAdvance + 0.5f );
	}
	return idMath::ClampInt( 0, consoleField.GetLength(), prestep + idMath::ClampInt( 0, drawLen, column ) );
}

/*
================
idConsoleLocal::InputWidthInChars

How many characters the edit line shows: the field's width in the retained
panel, the line's in the classic console.
================
*/
int idConsoleLocal::InputWidthInChars( void ) const {
	if ( retainedLayout.valid && retainedLayout.inputAdvance > 0.0f ) {
		return idMath::ClampInt( CON_MIN_LINE_WIDTH, MAX_EDIT_LINE - 2,
			idMath::FtoiFast( retainedLayout.input[2] / retainedLayout.inputAdvance ) );
	}
	return lineWidth;
}

/*
================
idConsoleLocal::ReadRetainedLayout

The boxes the document laid out last frame, in virtual units, and its fonts'
column advances. The ruler (100 dp square) gives the units per dp.
================
*/
void idConsoleLocal::ReadRetainedLayout( void ) {
#ifndef ID_DEDICATED
	retainedLayout_t layout = retainedLayout;
	float ruler[4];
	const auto rect = [this]( const char *node, float *out ) {
		return UI_RetainedNodeRect( retainedGui, node, out[0], out[1], out[2], out[3] ) && out[2] >= 0.0f && out[3] >= 0.0f;
	};
	if ( !rect( "con-ruler", ruler ) || ruler[2] <= 0.0f || ruler[3] <= 0.0f ||
		!rect( "con-panel", layout.panel ) || !rect( "con-log", layout.log ) || !rect( "con-row-0", layout.row0 ) ||
		!rect( "con-in-view", layout.input ) || !rect( "con-keys", layout.keys ) || !rect( "con-scroll", layout.scroll ) ||
		layout.row0[3] <= 0.0f ) {
		return;
	}
	layout.dpX = ruler[2] / oq4console::RETAINED_RULER;
	layout.dpY = ruler[3] / oq4console::RETAINED_RULER;
	if ( !rect( "con-comp", layout.comp ) ) {
		memset( layout.comp, 0, sizeof( layout.comp ) );
	}
	if ( !rect( "con-comp-scroll", layout.compScroll ) ) {
		memset( layout.compScroll, 0, sizeof( layout.compScroll ) );
	}
	static const std::string sample( "0000000000" );
	std::vector<float> carets;
	if ( RetainedCarets( "con-measure", sample, carets ) && carets.size() == 11 && carets[10] > carets[0] ) {
		layout.logAdvance = ( carets[10] - carets[0] ) / 10.0f;
	}
	if ( RetainedCarets( "con-in-measure", sample, carets ) && carets.size() == 11 && carets[10] > carets[0] ) {
		layout.inputAdvance = ( carets[10] - carets[0] ) / 10.0f;
	}
	if ( layout.logAdvance <= 0.0f || layout.inputAdvance <= 0.0f ) {
		return;
	}
	const bool widthChanged = !retainedLayout.valid ||
		idMath::Fabs( layout.log[2] - retainedLayout.log[2] ) > 0.01f || idMath::Fabs( layout.logAdvance - retainedLayout.logAdvance ) > 0.0001f ||
		idMath::Fabs( layout.input[2] - retainedLayout.input[2] ) > 0.01f || idMath::Fabs( layout.inputAdvance - retainedLayout.inputAdvance ) > 0.0001f;
	layout.valid = true;
	retainedLayout = layout;
	if ( widthChanged ) {
		UpdateLayoutMetrics();
	}
#endif
}

/*
================
idConsoleLocal::PublishRetainedRun

A row's text and colours as the document's runs: `<prefix>s<j>` and `<prefix>c<j>`.
================
*/
void idConsoleLocal::PublishRetainedRuns( const char *prefix, const std::string &utf8, const int *colours, int count ) {
#ifndef ID_DEDICATED
	int starts[oq4console::RETAINED_SEGMENTS];
	int runColours[oq4console::RETAINED_SEGMENTS];
	const int runs = oq4console::SplitSegments( colours, count, oq4console::RETAINED_SEGMENTS, starts, runColours );
	// The cells are one scalar value apiece; find each run's bytes.
	std::vector<size_t> offsets;
	offsets.reserve( count + 1 );
	for ( size_t i = 0; i < utf8.size(); ++i ) {
		if ( ( static_cast<unsigned char>( utf8[i] ) & 0xC0 ) != 0x80 ) {
			offsets.push_back( i );
		}
	}
	offsets.push_back( utf8.size() );
	for ( int j = 0; j < oq4console::RETAINED_SEGMENTS; ++j ) {
		std::string run;
		int colour = 0xDCD6C4;
		if ( j < runs && static_cast<size_t>( starts[j] ) < offsets.size() ) {
			const int end = j + 1 < runs ? starts[j + 1] : count;
			const size_t from = offsets[starts[j]];
			const size_t to = offsets[Min( end, static_cast<int>( offsets.size() ) - 1 )];
			run = utf8.substr( from, to - from );
			colour = Con_RetainedColour( runColours[j] );
		}
		PublishString( va( "%ss%d", prefix, j ), run.c_str() );
		PublishNumber( va( "%sc%d", prefix, j ), static_cast<float>( colour ) );
	}
#endif
}

/*
================
idConsoleLocal::PublishRetained

What the panel shows this frame. `open` is the share of the panel's height
in view (0 away, 1 fully down).
================
*/
void idConsoleLocal::PublishRetained( float open, bool forced ) {
#ifndef ID_DEDICATED
	const bool shown = open > 0.0f;
	PublishBool( "con.open", shown );
	PublishString( "con.version", OPENQ4_PRODUCT_VERSION );

	// The notify lines, at the view's head while the console is up.
	const int notifyTime = idMath::FtoiFast( con_notifyTime.GetFloat() * 1000.0f );
	int notifySlot = 0;
	std::string text;
	int colours[CON_LINE_STRIDE];
	if ( !shown && !con_noPrint.GetBool() ) {
		for ( int i = current - NUM_CON_TIMES + 1; i <= current; ++i ) {
			if ( i < 0 ) {
				continue;
			}
			const int time = times[i % NUM_CON_TIMES];
			if ( time == 0 || common->GetPresentationTime() - time > notifyTime ) {
				continue;
			}
			const int count = RetainedLineText( i, text, colours );
			PublishBool( va( "con.n%don", notifySlot ), count > 0 );
			PublishRetainedRuns( va( "con.n%d", notifySlot ), text, colours, count );
			++notifySlot;
		}
	}
	retainedNotify = notifySlot > 0;
	for ( ; notifySlot < oq4console::RETAINED_NOTIFY_ROWS; ++notifySlot ) {
		PublishBool( va( "con.n%don", notifySlot ), false );
	}
	if ( !shown ) {
		return;
	}

	// The panel: as far down as the console opens, no further than the
	// on-screen keyboard's top while it docks under the console.
	const float limit = keyboardShown && keyboardTop > 0.0f ? keyboardTop - 8.0f : 0.0f;
	const float height = forced ? oq4console::RETAINED_CANVAS_HEIGHT : oq4console::PanelHeight( Max( finalFrac, displayFrac ), limit );
	PublishNumber( "con.panelH", height );
	PublishNumber( "con.top", forced ? 0.0f : -height * ( 1.0f - idMath::ClampFloat( 0.0f, 1.0f, open ) ) );

	// The log, from the foot up: slot 0 the line ceil(displayLine), the rows
	// riding the smoothed scroll's fraction of a row under their places.
	int rowLine = idMath::FtoiFast( displayLine );
	if ( static_cast<float>( rowLine ) < displayLine ) {
		++rowLine;
	}
	PublishNumber( "con.scroll", ( rowLine - displayLine ) * oq4console::RETAINED_ROW_HEIGHT );
	// Only the rows wholly in the log's box: the panel draws text past a box's
	// clip, so a row over the title band must not be published at all.
	int slots = oq4console::RETAINED_ROWS;
	if ( retainedLayout.valid ) {
		const float rowH = retainedLayout.row0[3];
		slots = Min( slots, idMath::FtoiFast( ( retainedLayout.log[3] + ( rowLine - displayLine ) * rowH ) / rowH ) );
	}
	int startLine = 0, startColumn = 0, endLine = -1, endColumn = 0;
	const bool selection = HasLogSelection();
	if ( selection ) {
		GetLogSelectionRange( startLine, startColumn, endLine, endColumn );
	}
	std::vector<float> carets;
	for ( int slot = 0; slot < oq4console::RETAINED_ROWS; ++slot ) {
		const int line = rowLine - slot;
		const int count = slot < slots ? RetainedLineText( line, text, colours ) : 0;
		if ( slot >= slots ) {
			text.clear();
		}
		PublishRetainedRuns( va( "con.r%d", slot ), text, colours, count );
		float selLeft = 0.0f, selWidth = 0.0f;
		if ( selection && slot < slots && line >= startLine && line <= endLine && retainedLayout.valid ) {
			const int from = line == startLine ? startColumn : 0;
			const int to = line == endLine ? endColumn : lineWidth;
			if ( to > from ) {
				const bool measured = count > 0 && RetainedCarets( "con-measure", text, carets );
				const float *caretData = measured ? carets.data() : NULL;
				const int caretCount = measured ? static_cast<int>( carets.size() ) : 1;
				const float zero = 0.0f;
				const float left = oq4console::CaretAt( measured ? caretData : &zero, caretCount, from, retainedLayout.logAdvance );
				const float right = oq4console::CaretAt( measured ? caretData : &zero, caretCount, to, retainedLayout.logAdvance );
				selLeft = left / retainedLayout.dpX;
				selWidth = Max( 0.0f, right - left ) / retainedLayout.dpX;
			}
		}
		PublishNumber( va( "con.r%dsl", slot ), selLeft );
		PublishNumber( va( "con.r%dsw", slot ), selWidth );
	}

	// The scrollbar, and the lines under a scrolled-back view.
	int minDisplay, maxDisplay, filled;
	const bool scrollable = GetScrollRange( minDisplay, maxDisplay, &filled );
	PublishBool( "con.lsshown", scrollable );
	if ( scrollable ) {
		float top, size;
		const float position = maxDisplay <= minDisplay ? 1.0f : ( displayLine - minDisplay ) / static_cast<float>( maxDisplay - minDisplay );
		oq4console::ThumbPercent( GetLogRowCount(), filled, position, 6.0f, top, size );
		PublishNumber( "con.lstop", top );
		PublishNumber( "con.lssize", size );
		PublishNumber( "con.lshover", scrollbarHover );
	}
	PublishNumber( "con.below", static_cast<float>( Max( 0, current - display ) ) );

	// The edit line: its visible slice, as the text before the selection, the
	// selection and the text after it, and the caret at its end that holds it.
	int prestep, drawLen;
	GetInputDrawInfo( prestep, drawLen );
	const char *buffer = consoleField.GetBuffer();
	const int sliceEnd = prestep + drawLen;
	int selStart = consoleField.GetCursor(), selEnd = consoleField.GetCursor();
	if ( HasInputSelection() ) {
		GetInputSelectionRange( selStart, selEnd );
	}
	const bool dropping = textDragging && textDragTargetInput;
	if ( dropping ) {
		selStart = selEnd = textDragDropCursor;
	}
	selStart = idMath::ClampInt( prestep, sliceEnd, selStart );
	selEnd = idMath::ClampInt( prestep, sliceEnd, selEnd );
	std::string before, selected, after;
	for ( int i = prestep; i < sliceEnd; ++i ) {
		Con_AppendCellUtf8( i < selStart ? before : i < selEnd ? selected : after, static_cast<unsigned char>( buffer[i] ) );
	}
	PublishString( "con.inBefore", before.c_str() );
	PublishString( "con.inSel", selected.c_str() );
	PublishString( "con.inAfter", after.c_str() );
	const bool caretAtStart = selStart == selEnd || consoleField.GetCursor() <= selStart;
	PublishBool( "con.caretStart", caretAtStart );
	PublishBool( "con.caretEnd", !caretAtStart );
	PublishBool( "con.caretOn", dropping || ( keyCatching && focus == CON_FOCUS_INPUT && oq4console::CaretVisible( caretClock ) ) );
	PublishBool( "con.overstrike", idKeyInput::GetOverstrikeMode() && !dropping );
	PublishBool( "con.focusInput", focus == CON_FOCUS_INPUT );
	PublishBool( "con.keys", keyboardShown );
	PublishBool( "con.keysHot", keysHot );

	// The completion card.
	float popupX, popupY, popupW, popupH;
	int first = 0, visibleCount = 0;
	const bool popup = GetCompletionPopupGeometry( popupX, popupY, popupW, popupH, first, visibleCount );
	PublishBool( "con.comp", popup );
	if ( popup ) {
		const float advance = retainedLayout.valid ? retainedLayout.logAdvance / retainedLayout.dpX : 1514.0f / 2048.0f * 13.0f;
		const bool bar = completionCount > visibleCount;
		float width = ( Max( 8, completionPopupChars ) + 2 ) * advance + 24.0f + ( bar ? 10.0f : 0.0f );
		if ( retainedLayout.valid && retainedLayout.dpX > 0.0f ) {
			width = Min( width, retainedLayout.panel[2] / retainedLayout.dpX - 60.0f );
		}
		PublishNumber( "con.compW", Max( 120.0f, width ) );
		PublishNumber( "con.compH", visibleCount * oq4console::RETAINED_COMPLETION_ROW_HEIGHT + 2.0f * oq4console::RETAINED_COMPLETION_PAD );
		PublishNumber( "con.compSel", static_cast<float>( completionSelection >= first && completionSelection < first + visibleCount ?
			completionSelection - first : -1 ) );
		for ( int i = 0; i < oq4console::RETAINED_COMPLETION_ROWS; ++i ) {
			char value[MAX_EDIT_LINE];
			bool modified = false;
			const char *name = i < visibleCount ? completionMatches[first + i] : "";
			const bool cvar = i < visibleCount && GetCompletionCvarInfo( name, value, sizeof( value ), &modified );
			std::string nameText, valueText;
			for ( const char *p = name; *p; ++p ) {
				Con_AppendCellUtf8( nameText, static_cast<unsigned char>( *p ) );
			}
			if ( cvar ) {
				for ( const char *p = value; *p; ++p ) {
					Con_AppendCellUtf8( valueText, static_cast<unsigned char>( *p ) );
				}
			}
			PublishString( va( "con.cm%dn", i ), nameText.c_str() );
			PublishString( va( "con.cm%dv", i ), valueText.c_str() );
			PublishBool( va( "con.cm%dm", i ), modified );
		}
		PublishBool( "con.csshown", bar );
		if ( bar ) {
			float top, size;
			const int maxScroll = completionCount - visibleCount;
			oq4console::ThumbPercent( visibleCount, completionCount, maxScroll > 0 ? static_cast<float>( first ) / maxScroll : 0.0f,
				12.0f, top, size );
			PublishNumber( "con.cstop", top );
			PublishNumber( "con.cssize", size );
			PublishNumber( "con.cshover", completionScrollbarHover );
		}
	}
#endif
}

/*
================
idConsoleLocal::DrawRetained

Publishes, draws and reads the layout back. False when nothing was drawn.
================
*/
bool idConsoleLocal::DrawRetained( float open, bool forced ) {
#ifdef ID_DEDICATED
	return false;
#else
	if ( retainedGui == NULL ) {
		return false;
	}
	if ( open > 0.0f ) {
		vislines = idMath::FtoiFast( SCREEN_HEIGHT * open );
		UpdateScrollbarHover();
		UpdateCompletionScrollbarHover();
		float keysX, keysY, keysW, keysH;
		keysHot = GetRetainedRect( retainedLayout.keys, keysX, keysY, keysW, keysH ) &&
			mouseX >= keysX && mouseX <= keysX + keysW && mouseY >= keysY && mouseY <= keysY + keysH;
	}
	PublishRetained( open, forced );
	const int time = common->GetPresentationTime();
	if ( retainedPending ) {
		retainedGui->StateChanged( time );
		retainedPending = false;
	}
	retainedDrawn = false;
	if ( open <= 0.0f && !retainedNotify ) {
		return true;
	}
	retainedGui->Redraw( time );
	if ( open > 0.0f ) {
		ReadRetainedLayout();
		retainedDrawn = retainedLayout.valid;
	}
	return true;
#endif
}

/*
================
idConsoleLocal::GetRetainedRect

A box of the last frame's layout, clipped to the virtual screen. False while
the panel did not draw.
================
*/
bool idConsoleLocal::GetRetainedRect( const float *box, float &x, float &y, float &w, float &h ) const {
	if ( !retainedDrawn || box == NULL ) {
		return false;
	}
	x = box[0];
	y = box[1];
	w = box[2];
	h = box[3];
	if ( y < 0.0f ) {
		h += y;
		y = 0.0f;
	}
	if ( y + h > SCREEN_HEIGHT ) {
		h = SCREEN_HEIGHT - y;
	}
	return w > 0.0f && h > 0.0f;
}

/*
================
idConsoleLocal::KeyboardKey

A key of the on-screen keyboard while it types into the console: the calls a
real keyboard's events end in.
================
*/
void idConsoleLocal::KeyboardKey( int key, int character ) {
	if ( !keyCatching ) {
		return;
	}
	switch ( key ) {
		case openq4::CON_OSK_TYPE: {
			unsigned char byte = 0;
			if ( character >= ' ' && character < 0x80 ) {
				byte = static_cast<unsigned char>( character );
			} else if ( !LangDict_ByteForCodePoint( static_cast<unsigned int>( character ), byte ) ) {
				return;
			}
			InsertInputChar( byte );
			break;
		}
		case openq4::CON_OSK_BACKSPACE:	KeyDownEvent( K_BACKSPACE ); break;
		case openq4::CON_OSK_LEFT:		KeyDownEvent( K_LEFTARROW ); break;
		case openq4::CON_OSK_RIGHT:		KeyDownEvent( K_RIGHTARROW ); break;
		case openq4::CON_OSK_ENTER:		KeyDownEvent( K_ENTER ); break;
		case openq4::CON_OSK_ESCAPE:	KeyDownEvent( K_ESCAPE ); break;
		case openq4::CON_OSK_COMPLETE:	KeyDownEvent( K_TAB ); break;
		// The arrows walk the completion list while it shows, as on a keyboard.
		case openq4::CON_OSK_OLDER:		KeyDownEvent( K_UPARROW ); break;
		case openq4::CON_OSK_NEWER:		KeyDownEvent( K_DOWNARROW ); break;
		case openq4::CON_OSK_PAGE_UP:	PageUp(); break;
		case openq4::CON_OSK_PAGE_DOWN:	PageDown(); break;
		default: break;
	}
}

int openq4::Console_KeyboardPreference() { return localConsole.KeyboardPreference(); }
void openq4::Console_SetKeyboard( bool shown, float panelTop ) { localConsole.SetKeyboard( shown, panelTop ); }
void openq4::Console_KeyboardKey( int key, int character ) { localConsole.KeyboardKey( key, character ); }
void openq4::Console_PointerPosition( float &x, float &y ) { localConsole.PointerPosition( x, y ); }
bool openq4::Console_IgnoreConsoleKey( void ) { return in_ignoreConsoleKey.GetBool(); }
bool openq4::Console_IsConsoleKey( int key ) {
	return key == Sys_GetConsoleKey( false ) || key == Sys_GetConsoleKey( true ) || key == K_SC_GRAVE;
}


/*
==============================================================================

DRAWING

==============================================================================
*/


void idConsoleLocal::DrawSolidRect( float x, float y, float w, float h, const idVec4 &color, float alphaScale ) const {
	if ( w <= 0.0f || h <= 0.0f ) {
		return;
	}

	renderSystem->SetColor4( color[0], color[1], color[2], color[3] * alphaScale );
	renderSystem->DrawStretchPic( x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, whiteShader );
}

void idConsoleLocal::DrawScrollbarVisual( float trackX, float trackY, float trackW, float trackH, float thumbY, float thumbH, float hoverFrac, float alphaScale, const idVec4 &lineColor ) const {
	idVec4 trackColor;
	idVec4 thumbColor;

	trackColor = lineColor;
	trackColor[3] = 0.14f + hoverFrac * 0.08f;
	Con_LightenColor( lineColor, 0.18f + hoverFrac * 0.3f, thumbColor );
	thumbColor[3] = 0.6f + hoverFrac * 0.2f;

	DrawSolidRect( trackX, trackY, trackW, trackH, trackColor, alphaScale );
	DrawSolidRect( trackX, thumbY, trackW, thumbH, thumbColor, alphaScale );
}

void idConsoleLocal::DrawInputSelection( float x, float y, int prestep, int drawLen ) const {
	if ( !HasInputSelection() ) {
		return;
	}

	int start, end;
	GetInputSelectionRange( start, end );
	const int visibleStart = Max( start, prestep );
	const int visibleEnd = Min( end, prestep + drawLen );
	if ( visibleEnd <= visibleStart ) {
		return;
	}

	DrawSolidRect( x + ( visibleStart - prestep ) * smallCharWidth, y,
		( visibleEnd - visibleStart ) * smallCharWidth, SMALLCHAR_HEIGHT, kConsoleSelectionColor );
}

void idConsoleLocal::DrawLogSelectionRow( int line, float y ) const {
	if ( !HasLogSelection() ) {
		return;
	}

	int startLine, startColumn, endLine, endColumn;
	GetLogSelectionRange( startLine, startColumn, endLine, endColumn );
	if ( line < startLine || line > endLine ) {
		return;
	}

	const int segmentStart = ( line == startLine ) ? startColumn : 0;
	const int segmentEnd = ( line == endLine ) ? endColumn : lineWidth;
	if ( segmentEnd <= segmentStart ) {
		return;
	}

	DrawSolidRect( ( segmentStart + 1 ) * smallCharWidth, y,
		( segmentEnd - segmentStart ) * smallCharWidth, SMALLCHAR_HEIGHT, kConsoleSelectionColor );
}

void idConsoleLocal::DrawInputText( float x, float y, bool showCursor ) const {
	const char *buffer = consoleField.GetBuffer();
	int prestep, drawLen;
	GetInputDrawInfo( prestep, drawLen );
	const int safeDrawLen = Max( 0, Min( drawLen, MAX_EDIT_LINE - 1 ) );
	char visible[MAX_EDIT_LINE];

	memcpy( visible, buffer + prestep, safeDrawLen );
	visible[safeDrawLen] = '\0';

	DrawInputSelection( x, y, prestep, safeDrawLen );
	Con_DrawSmallStringExt( x, y, visible, colorWhite, false );

	// openQ4: the blink restarts whenever the line or the caret changes. Timed
	// off the tic counter alone, the caret was hidden half the time it had just
	// been moved.
	if ( !showCursor || !oq4console::CaretVisible( caretClock ) ) {
		return;
	}

	const int cursorChar = idKeyInput::GetOverstrikeMode() ? 11 : 10;
	Con_DrawSmallChar( x + ( consoleField.GetCursor() - prestep ) * smallCharWidth, y, cursorChar );
}

void idConsoleLocal::DrawInputDropCursor( float x, float y ) const {
	if ( !textDragging || !textDragTargetInput ) {
		return;
	}

	int prestep, drawLen;
	GetInputDrawInfo( prestep, drawLen );
	int dropCursor = textDragDropCursor;
	dropCursor = idMath::ClampInt( prestep, prestep + drawLen, dropCursor );

	idVec4 accent = kConsoleBorderColor;
	accent[3] = 0.9f;
	DrawSolidRect( x + ( dropCursor - prestep ) * smallCharWidth, y, 2.0f, SMALLCHAR_HEIGHT, accent );
}

void idConsoleLocal::DrawCompletionPopup( void ) {
	float popupX, popupY, popupW, popupH;
	int first, visibleCount;

	if ( !GetCompletionPopupGeometry( popupX, popupY, popupW, popupH, first, visibleCount ) ) {
		return;
	}

	float trackX = 0.0f, trackY = 0.0f, trackW = 0.0f, trackH = 0.0f;
	float thumbY = 0.0f, thumbH = 0.0f;
	const bool hasScrollbar = GetCompletionScrollbarGeometry( completionScrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH );
	const float textStartX = popupX + smallCharWidth;
	const float textRightX = hasScrollbar ? ( trackX - CON_SCROLLBAR_SIDE_PAD ) : ( popupX + popupW - smallCharWidth );
	const float rowWidth = Max( 1.0f, textRightX - ( popupX + 1.0f ) );
	const int maxDrawChars = Max( 1, idMath::FtoiFast( ( textRightX - textStartX ) / smallCharWidth ) );

	idVec4 popupBorder;
	idVec4 popupBackground = kConsoleBackgroundColor;
	idVec4 selectionColor = kConsoleSelectionColor;
	Con_LightenColor( kConsoleBorderColor, 0.25f, popupBorder );
	popupBorder[3] = 0.7f;
	popupBackground[3] = 0.92f;
	selectionColor[3] = 0.85f;

	DrawSolidRect( popupX, popupY, popupW, popupH, popupBackground );
	DrawSolidRect( popupX, popupY, popupW, 1.0f, popupBorder );
	DrawSolidRect( popupX, popupY + popupH - 1.0f, popupW, 1.0f, popupBorder );
	DrawSolidRect( popupX, popupY, 1.0f, popupH, popupBorder );
	DrawSolidRect( popupX + popupW - 1.0f, popupY, 1.0f, popupH, popupBorder );

	for ( int i = 0; i < visibleCount; ++i ) {
		const char *match = completionMatches[first + i];
		const float rowY = popupY + 2.0f + i * SMALLCHAR_HEIGHT;
		char cvarValue[MAX_EDIT_LINE];
		bool modified = false;
		const bool isCvar = GetCompletionCvarInfo( match, cvarValue, sizeof( cvarValue ), &modified );
		int nameChars = Min( static_cast<int>( strlen( match ) ), maxDrawChars );
		int valueChars = 0;
		float valueX = textRightX;

		if ( isCvar && maxDrawChars > 6 ) {
			valueChars = Min( static_cast<int>( strlen( cvarValue ) ), maxDrawChars - 4 );
			valueX = textRightX - valueChars * smallCharWidth;
			nameChars = Min( nameChars, Max( 1, maxDrawChars - valueChars - 3 ) );
		}

		if ( first + i == completionSelection ) {
			DrawSolidRect( popupX + 1.0f, rowY, rowWidth, SMALLCHAR_HEIGHT, selectionColor );
		}

		renderSystem->SetColor( kConsolePopupTextColor );
		for ( int j = 0; j < nameChars; ++j ) {
			Con_DrawSmallChar( textStartX + j * smallCharWidth, rowY, match[j] );
		}

		if ( valueChars > 0 ) {
			const idVec4 &valueColor = modified ? kConsoleBorderColor : kConsolePopupValueColor;
			renderSystem->SetColor( valueColor );
			Con_DrawSmallChar( valueX - 3.0f * smallCharWidth, rowY, ' ' );
			Con_DrawSmallChar( valueX - 2.0f * smallCharWidth, rowY, '=' );
			Con_DrawSmallChar( valueX - 1.0f * smallCharWidth, rowY, ' ' );
			for ( int j = 0; j < valueChars; ++j ) {
				Con_DrawSmallChar( valueX + j * smallCharWidth, rowY, cvarValue[j] );
			}
		}
	}

	if ( hasScrollbar ) {
		DrawScrollbarVisual( trackX, trackY, trackW, trackH, thumbY, thumbH, completionScrollbarHover, 1.0f, kConsoleBorderColor );
	}
}

void idConsoleLocal::DrawScrollbar( void ) {
	float trackX, trackY, trackW, trackH;
	float thumbY, thumbH;
	if ( !GetScrollbarGeometry( scrollbarHover, trackX, trackY, trackW, trackH, thumbY, thumbH ) ) {
		return;
	}
	DrawScrollbarVisual( trackX, trackY, trackW, trackH, thumbY, thumbH, scrollbarHover, 1.0f, kConsoleBorderColor );
}

void idConsoleLocal::DrawMouseCursor( void ) {
	if ( !keyCatching ) {
		return;
	}

	EnsureMouseInitialized();

	// The menus' pointer, its hotspot at the point clicks use, in the UI
	// viewport the console's mouse maps to and at the console text's scale.
	// Over the edit line, where a click places the caret, or while a selection
	// that started there is under way, it is the I-beam.
	float inputX, inputY, inputW, inputH;
	const bool overInput = inputSelecting || ( GetInputAreaRect( inputX, inputY, inputW, inputH ) &&
		mouseY >= inputY && mouseY <= inputY + inputH && mouseX >= 0.0f && mouseX <= SCREEN_WIDTH );
	float width = static_cast<float>( engineWindowState.uiViewportWidth );
	float height = static_cast<float>( engineWindowState.uiViewportHeight );
	if ( width <= 0.0f || height <= 0.0f ) {
		width = static_cast<float>( renderSystem->GetScreenWidth() );
		height = static_cast<float>( renderSystem->GetScreenHeight() );
	}
	const bool oldViewport = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( true );
	UI_DrawPointerCursor( overInput ? POINTER_TEXT : POINTER_ARROW,
		mouseX * width / SCREEN_WIDTH, mouseY * height / SCREEN_HEIGHT,
		width, height, height / SCREEN_HEIGHT );
	renderSystem->FlushGui();
	renderSystem->SetUseUIViewportFor2D( oldViewport );
}

/*
================
DrawInput

Draw the editline after a ] prompt
================
*/
void idConsoleLocal::DrawInput() {
	const float y = static_cast<float>( vislines - ( SMALLCHAR_HEIGHT * GetFooterRows() ) );

	renderSystem->SetColor( kConsoleBorderColor );
	Con_DrawSmallChar( 1.0f * smallCharWidth, y, ']' );
	DrawInputText( 2.0f * smallCharWidth, y, true );
	DrawInputDropCursor( 2.0f * smallCharWidth, y );
	DrawCompletionPopup();
}


/*
================
DrawNotify

Draws the last few lines of output transparently over the game top
================
*/
void idConsoleLocal::DrawNotify() {
	int		x, v;
	short	*text_p;
	int		i;
	int		time;
	int		currentColor;
	const int width = lineWidth;
	const float charWidth = smallCharWidth;

	if ( con_noPrint.GetBool() ) {
		return;
	}

	currentColor = idStr::ColorIndex( C_COLOR_CONSOLE );
	renderSystem->SetColor( kConsoleBorderColor );

	v = 0;
	for ( i = current-NUM_CON_TIMES+1; i <= current; i++ ) {
		if ( i < 0 ) {
			continue;
		}
		time = times[i % NUM_CON_TIMES];
		if ( time == 0 ) {
			continue;
		}
		time = common->GetPresentationTime() - time;
		if ( time > con_notifyTime.GetFloat() * 1000 ) {
			continue;
		}
		text_p = LinePtr( i );
		
		for ( x = 0; x < width; x++ ) {
			if ( ( text_p[x] & 0xff ) == ' ' ) {
				continue;
			}
			const int cellColor = ( text_p[x] >> 8 ) & 0xff;
			if ( cellColor != currentColor ) {
				currentColor = cellColor;
				if ( currentColor == idStr::ColorIndex( C_COLOR_CONSOLE ) ) {
					renderSystem->SetColor( kConsoleBorderColor );
				} else {
					renderSystem->SetColor( idStr::ColorForIndex( currentColor ) );
				}
			}
			Con_DrawSmallChar( ( x + 1 ) * charWidth, static_cast<float>( v ), text_p[x] & 0xff );
		}

		v += SMALLCHAR_HEIGHT;
	}

	renderSystem->SetColor( colorWhite );
}

/*
================
DrawSolidConsole

Draws the console with the solid background
================
*/
void idConsoleLocal::DrawSolidConsole( float frac ) {
	int				i, x;
	int				rows;
	short			*text_p;
	int				row;
	int				lines;
	int				currentColor;
	float			y;
	float			drawY;
	float			markerY;
	const int width = lineWidth;
	const float charWidth = smallCharWidth;

	lines = idMath::FtoiFast( SCREEN_HEIGHT * frac );
	if ( lines <= 0 ) {
		return;
	}
	if ( lines > SCREEN_HEIGHT ) {
		lines = SCREEN_HEIGHT;
	}

	// draw the background
	y = frac * SCREEN_HEIGHT - 2;
	if ( y < 1.0f ) {
		y = 0.0f;
	} else {
		renderSystem->SetColor( kConsoleBackgroundColor );
		renderSystem->DrawStretchPic( 0, 0, SCREEN_WIDTH, y, 0, 0, 1, 1, whiteShader );
	}

	renderSystem->SetColor( kConsoleBorderColor );
	renderSystem->DrawStretchPic( 0, y, SCREEN_WIDTH, 2, 0, 0, 1, 1, whiteShader );
	renderSystem->SetColor( colorWhite );

	// openQ4: the version sits half a row below the edit line, at its right
	// end, and a long command used to be drawn through it. It steps aside once
	// the typed text, its caret included, reaches it.
	idStr version = OPENQ4_PRODUCT_VERSION;
	int inputPrestep, inputDrawLen;
	GetInputDrawInfo( inputPrestep, inputDrawLen );
	if ( ( 2 + inputDrawLen + 2 ) * charWidth <= SCREEN_WIDTH - version.Length() * charWidth ) {
		renderSystem->SetColor( kConsoleVersionColor );
		for ( i = 0; i < version.Length(); ++i ) {
			Con_DrawSmallChar( SCREEN_WIDTH - ( version.Length() - i ) * charWidth,
				lines - ( SMALLCHAR_HEIGHT + SMALLCHAR_HEIGHT / 2.0f ), version[i] );
		}
	}

	// draw the text
	vislines = lines;
	UpdateScrollbarHover();
	UpdateCompletionScrollbarHover();
	rows = GetLogRowCount();
	markerY = lines - ( SMALLCHAR_HEIGHT * ( GetFooterRows() + 1 ) );
	drawY = markerY;
	row = idMath::FtoiFast( displayLine );
	if ( static_cast<float>( row ) < displayLine ) {
		++row;
	}
	drawY += ( row - displayLine ) * SMALLCHAR_HEIGHT;

	// draw from the bottom up
	if ( display != current ) {
		// draw arrows to show the buffer is backscrolled
		renderSystem->SetColor( kConsoleBorderColor );
		for ( x = 0; x < width; x += 4 ) {
			Con_DrawSmallChar( ( x + 1 ) * charWidth, markerY, '^' );
		}
		drawY -= SMALLCHAR_HEIGHT;
		--row;
	}

	currentColor = idStr::ColorIndex( C_COLOR_CONSOLE );
	renderSystem->SetColor( kConsoleBorderColor );

	for ( i = 0; i <= rows; i++, drawY -= SMALLCHAR_HEIGHT, row-- ) {
		if ( row < 0 ) {
			break;
		}
		if ( current - row >= CON_MAX_TOTAL_LINES ) {
			continue;
		}

		text_p = LinePtr( row );
		DrawLogSelectionRow( row, drawY );

		for ( x = 0; x < width; x++ ) {
			if ( ( text_p[x] & 0xff ) == ' ' ) {
				continue;
			}

			const int cellColor = ( text_p[x] >> 8 ) & 0xff;
			if ( cellColor != currentColor ) {
				currentColor = cellColor;
				if ( currentColor == idStr::ColorIndex( C_COLOR_CONSOLE ) ) {
					renderSystem->SetColor( kConsoleBorderColor );
				} else {
					renderSystem->SetColor( idStr::ColorForIndex( currentColor ) );
				}
			}
			Con_DrawSmallChar( ( x + 1 ) * charWidth, drawY, text_p[x] & 0xff );
		}
	}

	DrawInput();
	DrawScrollbar();

	renderSystem->SetColor( colorWhite );
}


/*
==============
Draw

ForceFullScreen is used by the editor
==============
*/
void	idConsoleLocal::Draw( bool forceFullScreen ) {
	float y = 0.0f;

	if ( !charSetShader ) {
		return;
	}

	UpdateLayoutMetrics();

	if ( forceFullScreen ) {
		// if we are forced full screen because of a disconnect, 
		// we want the console closed when we go back to a session state
		Close();
		// we are however catching keyboard input
		openq4::NativeInputBeforeInputBlockerChange();
		keyCatching = true;
	}

	UpdateFrameTime();
	UpdateDisplayFraction();
	UpdateDisplayLine();
	UpdateCaretBlink();

	// openQ4: the retained panel, or the classic console where it cannot draw
	const float open = forceFullScreen ? 1.0f : displayFrac <= 0.0f ? 0.0f :
		finalFrac > 0.0f ? Min( 1.0f, displayFrac / finalFrac ) : 1.0f;
	if ( !RetainedPresentation() || !DrawRetained( open, forceFullScreen ) ) {
		retainedDrawn = false;
		if ( forceFullScreen ) {
			DrawSolidConsole( 1.0f );
		} else if ( displayFrac ) {
			DrawSolidConsole( displayFrac );
		} else {
			// only draw the notify lines if the developer cvar is set,
			// or we are a debug build
			if ( !con_noPrint.GetBool() ) {
				DrawNotify();
			}
		}
	}

	const int showFPSMode = com_showFPS.GetInteger();
	if ( showFPSMode == 2 || ( showFPSMode > 0 && sessLocal.IsMapSpawned() && !sessLocal.IsGUIActive() ) ) {
		y = SCR_DrawFPS( 0 );
	}

	if ( com_showFramePacing.GetInteger() > 0 ) {
		y = SCR_DrawFramePacing( y );
	}

	if ( com_showMemoryUsage.GetBool() ) {
		y = SCR_DrawMemoryUsage( y );
	}

	if ( com_showAsyncStats.GetBool() ) {
		y = SCR_DrawAsyncStats( y );
	}

	if ( com_showSoundDecoders.GetBool() ) {
		y = SCR_DrawSoundDecoders( y );
	}

	if ( procFileOutOfDate ) {
		SCR_DrawTextRightAlign( y, "PROC" );
	}

	if ( !idAsyncNetwork::client.IsActive() && !idAsyncNetwork::server.IsActive() && aasFileOutOfDate ) {
		SCR_DrawTextRightAlign( y, "AAS" );
	}

	// Taken every frame, so turning the flash on never shows a stale press.
	if ( Usercmd_ConsumeLatencyFlash() && com_latencyFlash.GetBool() ) {
		DrawSolidRect( 0.0f, 0.0f, SCREEN_WIDTH * 0.1f, SCREEN_HEIGHT, colorWhite, 1.0f );
		Usercmd_NoteLatencyFlashDrawn();
		if ( com_developer.GetBool() ) {
			common->Printf( "latencyFlash: drawn at %d ms\n", Sys_Milliseconds() );
		}
	}

	if ( keyCatching && ( forceFullScreen || displayFrac > 0.0f ) ) {
		renderSystem->FlushGui();
		DrawMouseCursor();
	}
}

/*
================
idConsoleLocal::IsPointInConsoleRect
================
*/
bool idConsoleLocal::IsPointInConsoleRect( float x, float y ) const {
	float consoleX, consoleY, consoleW, consoleH;
	GetConsoleRect( consoleX, consoleY, consoleW, consoleH );
	return x >= consoleX && x <= consoleX + consoleW && y >= consoleY && y <= consoleY + consoleH;
}
