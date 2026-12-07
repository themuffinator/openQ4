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




#include "DeviceContext.h"
#include "Window.h"
#include "UserInterfaceLocal.h"
#include "ChoiceWindow.h"

static const int Q4_CHOICE_WINDOW_TEXT_SPACING = 0;

static void AppendChoiceListSegment( idStrList &list, const idStr &segment ) {
	idStr choice = segment;
	choice.Strip( ' ' );
	choice.Strip( '\t' );
	choice.Strip( '\r' );
	choice.Strip( '\n' );
	choice.StripTrailingWhitespace();
	// The stock tables quote their choices ('Off';'2x') and the engine quotes
	// the names it lists itself ("Default Device"), as the retail lexer read
	// them: a choice wholly inside one pair of quotes shows without them.
	const int length = choice.Length();
	if ( length >= 2 && ( choice[0] == '\'' || choice[0] == '"' ) && choice[length - 1] == choice[0] ) {
		const bool escapes = choice[0] == '"';
		idStr bare;
		for ( int i = 1; i < length - 1; i++ ) {
			if ( escapes && choice[i] == '\\' && i + 1 < length - 1 ) {
				i++;
			}
			bare.Append( choice[i] );
		}
		choice = bare;
	}
	if ( choice.Length() > 0 ) {
		choice = common->GetLanguageDict()->GetString( choice.c_str() );
		list.Append( choice );
	}
}

/*
============
ChoiceListQuoteEnd

Where the quoted choice that opens at source[start] closes: at its own quote
mark followed by the separator or the end of the list. Returns -1 when the
mark opens nothing, as an apostrophe that begins a plain word does.
============
*/
static int ChoiceListQuoteEnd( const idStr &source, int start ) {
	const char quote = source[start];
	for ( int i = start + 1; i < source.Length(); i++ ) {
		if ( quote == '"' && source[i] == '\\' ) {
			i++;
			continue;
		}
		if ( source[i] != quote ) {
			continue;
		}
		int next = i + 1;
		while ( next < source.Length() && ( source[next] == ' ' || source[next] == '\t' || source[next] == '\r' || source[next] == '\n' ) ) {
			next++;
		}
		if ( next >= source.Length() || source[next] == ';' ) {
			return i;
		}
	}
	return -1;
}

static void SplitChoiceList( const idStr &source, idStrList &list ) {
	idStr segment;
	bool leading = true;
	for ( int i = 0; i < source.Length(); i++ ) {
		const char ch = source[i];
		if ( ch == ';' ) {
			AppendChoiceListSegment( list, segment );
			segment.Clear();
			leading = true;
			continue;
		}
		if ( leading && ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n' ) {
			leading = false;
			if ( ch == '\'' || ch == '"' ) {
				// a separator inside the quotes belongs to the choice
				const int end = ChoiceListQuoteEnd( source, i );
				if ( end > i ) {
					for ( ; i <= end; i++ ) {
						segment.Append( source[i] );
					}
					i--;
					continue;
				}
			}
		}
		segment.Append( ch );
	}
	AppendChoiceListSegment( list, segment );
}

/*
============
idChoiceWindow::InitVars
============
*/
void idChoiceWindow::InitVars( ) {
	updateStr.Clear();
	if ( cvarStr.Length() ) {
		cvar = cvarSystem->Find( cvarStr );
		if ( !cvar ) {
			common->Warning( "idChoiceWindow::InitVars: gui '%s' window '%s' references undefined cvar '%s'", gui ? gui->GetSourceFile() : "<null>", name.c_str(), cvarStr.c_str() );
			return;
		}
		updateStr.Append( &cvarStr );
	}
	if ( guiStr.Length() ) {
		updateStr.Append( &guiStr );
	}
	if ( gui != NULL ) {
		updateStr.SetGuiInfo( gui->GetStateDict() );
		updateStr.Update();
	}
}

/*
============
idChoiceWindow::CommonInit
============
*/
void idChoiceWindow::CommonInit() {
	currentChoice = 0;
	choiceType = 0;
	cvar = NULL;
	liveUpdate = true;
	choices.Clear();
}

idChoiceWindow::idChoiceWindow(idDeviceContext *d, idUserInterfaceLocal *g) : idWindow(d, g) {
	dc = d;
	gui = g;
	CommonInit();
}

idChoiceWindow::idChoiceWindow(idUserInterfaceLocal *g) : idWindow(g) {
	gui = g;
	CommonInit();
}

idChoiceWindow::~idChoiceWindow() {

}

void idChoiceWindow::RunNamedEvent( const char* eventName ) {
	if ( eventName == NULL ) {
		return;
	}
	idStr event, group;
	
	if ( !idStr::Cmpn( eventName, "cvar read ", 10 ) ) {
		event = eventName;
		group = event.Mid( 10, event.Length() - 10 );
		if ( !group.Cmp( updateGroup ) ) {
			UpdateVars( true, true );
		}
	} else if ( !idStr::Cmpn( eventName, "cvar write ", 11 ) ) {
		event = eventName;
		group = event.Mid( 11, event.Length() - 11 );
		if ( !group.Cmp( updateGroup ) ) {
			UpdateVars( false, true );
		}
	}
}

void idChoiceWindow::UpdateVars( bool read, bool force ) {
	if ( force || liveUpdate ) {
		if ( cvar && cvarStr.NeedsUpdate() ) {
			if ( read ) {
				cvarStr.Set( cvar->GetString() );
			} else {
				cvar->SetString( cvarStr.c_str() );
			}	
		}
		if ( !read && guiStr.NeedsUpdate() ) {
			// A GUI-only string choice carries its declared value just like a
			// CVar-backed choice. Stock dual bindings still expose the numeric
			// selection index to their GUI scripts.
			if ( choiceType != 0 && cvar == NULL ) {
				ValidateChoice();
				guiStr.Set( ( values.Num() > currentChoice ) ? values[ currentChoice ] : choices[ currentChoice ] );
			} else {
				guiStr.Set( va( "%i", currentChoice ) );
			}
		}
	}
}

const char *idChoiceWindow::HandleEvent(const sysEvent_t *event, bool *updateVisuals) {
	if ( event == NULL ) {
		return "";
	}
	int key;
	bool runAction = false;
	bool runAction2 = false;

	if ( event->evType == SE_KEY ) {
		key = event->evValue;

		if ( key == K_RIGHTARROW || key == K_KP_RIGHTARROW || key == K_MOUSE1)  {
			// never affects the state, but we want to execute script handlers anyway
			if ( !event->evValue2 ) {
				RunScript( ON_ACTIONRELEASE );
				return cmd;
			}
			currentChoice++;
			if (currentChoice >= choices.Num()) {
				currentChoice = 0;
			}
			runAction = true;
		}

		if ( key == K_LEFTARROW || key == K_KP_LEFTARROW || key == K_MOUSE2) {
			// never affects the state, but we want to execute script handlers anyway
			if ( !event->evValue2 ) {
				RunScript( ON_ACTIONRELEASE );
				return cmd;
			}
			currentChoice--;
			if (currentChoice < 0) {
				currentChoice = choices.Num() - 1;
			}
			runAction = true;
		}

		if ( !event->evValue2 ) {
			// is a key release with no action catch
			return "";
		}

	} else if ( event->evType == SE_CHAR ) {

		key = event->evValue;

		int potentialChoice = -1;
		if ( key >= 0 && key <= 0xFF ) {
			const int upperKey = toupper( key );
			for ( int i = 0; i < choices.Num(); i++ ) {
				if ( choices[i].Length() > 0 && upperKey == toupper( (unsigned char)choices[i][0] ) ) {
					if ( i < currentChoice && potentialChoice < 0 ) {
						potentialChoice = i;
					} else if ( i > currentChoice ) {
						potentialChoice = -1;
						currentChoice = i;
						break;
					}
				}
			}
		}
		if ( potentialChoice >= 0 ) {
			currentChoice = potentialChoice;
		}

		runAction = true;
		runAction2 = true;

	} else {
		return "";
	}

	if ( runAction ) {
		RunScript( ON_ACTION );
	}

	ValidateChoice();
	if ( choiceType == 0 ) {
		cvarStr.Set( va( "%i", currentChoice ) );
	} else if ( values.Num() > currentChoice ) {
		cvarStr.Set( values[ currentChoice ] );
	} else {
		cvarStr.Set( choices[ currentChoice ] );
	}

	UpdateVars( false );

	if ( runAction2 ) {
		RunScript( ON_ACTIONRELEASE );
	}
	
	return cmd;
}

void idChoiceWindow::ValidateChoice() {
	if ( currentChoice < 0 || currentChoice >= choices.Num() ) {
		currentChoice = 0;
	}
	if ( choices.Num() == 0 ) {
		choices.Append( "No Choices Defined" );
	}
}

void idChoiceWindow::UpdateChoice() {
	if ( !updateStr.Num() ) {
		return;
	}
	UpdateVars( true );	
	updateStr.Update();
	if ( choiceType == 0 ) {
		// ChoiceType 0 stores current as an integer in either cvar or gui
		// If both cvar and gui are defined then cvar wins, but they are both updated
		if ( updateStr[ 0 ]->NeedsUpdate() ) {
			currentChoice = atoi( updateStr[ 0 ]->c_str() );
		}
		ValidateChoice();
	} else {
		// ChoiceType 1 stores the declared value in its CVar or GUI binding.
		const char *currentValue = cvar != NULL ? cvarStr.c_str() : guiStr.c_str();
		int c = ( values.Num() ) ? values.Num() : choices.Num();
		int i;
		for ( i = 0; i < c; i++ ) {
			if ( idStr::Icmp( currentValue, ( values.Num() ) ? values[i] : choices[i] ) == 0 ) {
				break;
			}
		}
		if (i == c) {
			i = 0;
		}
		currentChoice = i;
		ValidateChoice();
	}
}

bool idChoiceWindow::ParseInternalVar(const char *_name, idParser *src) {
	if (idStr::Icmp(_name, "choicetype") == 0) {
		choiceType = src->ParseInt();
		return true;
	}
	if (idStr::Icmp(_name, "currentchoice") == 0) {
		currentChoice = src->ParseInt();
		return true;
	}
	return idWindow::ParseInternalVar(_name, src);
}


idWinVar *idChoiceWindow::GetWinVarByName(const char *_name, bool fixup, drawWin_t** owner) {
	if ( idStr::Icmp( _name, "choices" ) == 0 ) {
		return &choicesStr;
	}
	if ( idStr::Icmp( _name, "values" ) == 0 ) {
		return &choiceVals;
	}
	if ( idStr::Icmp( _name, "cvar" ) == 0 ) {
		return &cvarStr;
	}
	if ( idStr::Icmp( _name, "gui" ) == 0 ) {
		return &guiStr;
	}
	if ( idStr::Icmp( _name, "liveUpdate" ) == 0 ) {
		return &liveUpdate;
	}
	if ( idStr::Icmp( _name, "updateGroup" ) == 0 ) {
		return &updateGroup;
	}
	
	return idWindow::GetWinVarByName(_name, fixup, owner);
}

// update the lists whenever the WinVar have changed
void idChoiceWindow::UpdateChoicesAndVals( void ) {
	bool choicesChanged = false;

	if ( latchedChoices.Icmp( choicesStr ) ) {
		choices.Clear();
		SplitChoiceList( choicesStr, choices );
		latchedChoices = choicesStr.c_str();
		choicesChanged = true;
	}
	if ( !choiceVals.Length() ) {
		if ( values.Num() > 0 || latchedVals.Length() > 0 ) {
			values.Clear();
			latchedVals = "";
		}
	} else if ( latchedVals.Icmp( choiceVals ) || choicesChanged ) {
		idToken token;
		idStr str2;
		idLexer src;
		values.Clear();
		src.FreeSource();
		src.SetFlags( LEXFL_ALLOWPATHNAMES | LEXFL_ALLOWMULTICHARLITERALS | LEXFL_ALLOWBACKSLASHSTRINGCONCAT );
		src.LoadMemory( choiceVals, choiceVals.Length(), "<ChoiceVals>" );
		str2 = "";
		bool negNum = false;
		if ( src.IsLoaded() ) {
			while( src.ReadToken( &token ) ) {
				if (token == "-") {
					negNum = true;
					continue;
				} 
				if (token == ";") {
					if (str2.Length()) {
						str2.StripTrailingWhitespace();
						values.Append( str2 );
						str2 = "";
					}
					continue;
				}
				if ( negNum ) {
					str2 += "-";
					negNum = false;
				}
				str2 += token;
				str2 += " ";
			}
			if ( str2.Length() ) {
				str2.StripTrailingWhitespace();
				values.Append( str2 );
			}
		}
		if ( choices.Num() != values.Num() ) {
			if ( values.Num() < choices.Num() ) {
				for ( int i = values.Num(); i < choices.Num(); i++ ) {
					values.Append( choices[i] );
				}
			} else if ( values.Num() > choices.Num() ) {
				values.SetNum( choices.Num(), false );
			}
		}
		latchedVals = choiceVals.c_str();
	}
}

void idChoiceWindow::PostParse() {
	idWindow::PostParse();
	UpdateChoicesAndVals();

	InitVars();
	UpdateChoice();
	UpdateVars(false);

	flags |= WIN_CANFOCUS;
}

void idChoiceWindow::Draw(int time, float x, float y) {
	if ( dc == NULL || gui == NULL ) {
		return;
	}
	idVec4 color = foreColor;
	const int style = static_cast<int>( textstyle );

	UpdateChoicesAndVals();
	UpdateChoice();

	// FIXME: It'd be really cool if textAlign worked, but a lot of the guis have it set wrong because it used to not work
	textAlign = 0;

	if ( hover && !noEvents && Contains(gui->CursorX(), gui->CursorY()) ) {
		color = hoverColor;
	} else {
		hover = false;
	}
	if ( flags & WIN_FOCUS ) {
		color = hoverColor;
	}

	if (choices.Num() > 0 && currentChoice >= 0 && currentChoice < choices.Num()) {
		dc->DrawText( choices[currentChoice], textScale, textAlign, color, textRect, false, -1, false, NULL, 0, Q4_CHOICE_WINDOW_TEXT_SPACING, style );
	}
}

void idChoiceWindow::Activate( bool activate, idStr &act ) {
	idWindow::Activate( activate, act );
	if ( activate ) {
		// sets the gui state based on the current choice the window contains
		UpdateChoice();
	}
}
