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
#include "BindWindow.h"

static const int Q4_BIND_WINDOW_TEXT_SPACING = 0;

void idBindWindow::CommonInit() {
	bindName = "";
	waitingOnKey = false;
}

idBindWindow::idBindWindow(idDeviceContext *d, idUserInterfaceLocal *g) : idWindow(d, g) {
	dc = d;
	gui = g;
	CommonInit();
}

idBindWindow::idBindWindow(idUserInterfaceLocal *g) : idWindow(g) {
	gui = g;
	CommonInit();
}

idBindWindow::~idBindWindow() {
	if ( gui != NULL ) {
		gui->ClearBindHandler( this );
	}
}


const char *idBindWindow::HandleEvent(const sysEvent_t *event, bool *updateVisuals) {
	static char ret[ 256 ];
	
	if ( event == NULL || !(event->evType == SE_KEY && event->evValue2) ) {
		return "";
	}

	int key = event->evValue;

	if (waitingOnKey) {
		waitingOnKey = false;
		if (key == K_ESCAPE || key == K_JOY7 || key == K_JOY8) {
			// Escape/Start/Back cancel capture.  Clearing a binding by trying to
			// leave the capture state is surprising and made accidental data loss
			// much too easy.
			if ( updateVisuals != NULL ) {
				*updateVisuals = true;
			}
			return "";
		} else if (key == K_BACKSPACE || key == K_DEL) {
			idStr::snPrintf( ret, sizeof( ret ), "clearbind \"%s\"", bindName.GetName());
		} else {
			idStr::snPrintf( ret, sizeof( ret ), "bind %i \"%s\"", key, bindName.GetName());
		}
		return ret;
	} else {
		if (key == K_MOUSE1 || key == K_ENTER || key == K_KP_ENTER) {
			waitingOnKey = true;
			if ( gui != NULL ) {
				gui->SetBindHandler(this);
			}
			return "";
		} else if (key == K_BACKSPACE || key == K_DEL || key == K_JOY6) {
			// The focused-row clear action mirrors the keyboard Delete action and
			// gives controllers a dedicated west-face-button action without making
			// that button unavailable while capture itself is active.
			idStr::snPrintf( ret, sizeof( ret ), "clearbind \"%s\"", bindName.GetName());
			if ( updateVisuals != NULL ) {
				*updateVisuals = true;
			}
			return ret;
		}
	}

	return "";
}

idWinVar *idBindWindow::GetWinVarByName(const char *_name, bool fixup, drawWin_t** owner) {
	if ( _name == NULL ) {
		return NULL;
	}
	if (idStr::Icmp(_name, "bind") == 0) {
		return &bindName;
	}

	return idWindow::GetWinVarByName(_name, fixup,owner);
}

void idBindWindow::PostParse() {
	idWindow::PostParse();
	if ( gui != NULL ) {
		bindName.SetGuiInfo( gui->GetStateDict(), bindName );
		bindName.Update();
	}
	//bindName = state.GetString("bind");
	flags |= (WIN_HOLDCAPTURE | WIN_CANFOCUS);
}

void idBindWindow::Draw(int time, float x, float y) {
	if ( dc == NULL || gui == NULL ) {
		return;
	}
	idVec4 color = foreColor;
	const int style = static_cast<int>( textstyle );

	idStr str;
	if ( waitingOnKey ) {
		str = common->GetLocalizedString( "#str_07000" );
	} else if ( bindName.Length() ) {
		str = bindName.c_str();
	} else {
		str = common->GetLocalizedString( "#str_07001" );
	}

	if ( waitingOnKey || ( hover && !noEvents && Contains(gui->CursorX(), gui->CursorY()) ) ) {
		color = hoverColor;
	} else {
		hover = false;
	}

	// The menu presents a broader binding list than compact gameplay prompts, so
	// fit its bounded graphical summary into the stock 149x17/18 rows.  Common
	// configurations stay at authored size; denser sets scale only as far as
	// remains comfortably legible.
	// A row names each key in full: a long name widens its keycap here, where
	// an inline hint squeezes it.
	dc->SetKeyBindingWideLabels( true );
	float drawScale = textScale;
	if ( !waitingOnKey && ( str.Find( "^ik" ) >= 0 || str.Find( "^ij" ) >= 0 ) ) {
		const int naturalWidth = dc->TextWidth( str, drawScale, -1, Q4_BIND_WINDOW_TEXT_SPACING );
		if ( naturalWidth > textRect.w && naturalWidth > 0 ) {
			drawScale = Max( textScale * 0.72f, textScale * textRect.w / static_cast<float>( naturalWidth ) );
		}
	}
	dc->DrawText( str, drawScale, textAlign, color, textRect, false, -1, false, NULL, 0, Q4_BIND_WINDOW_TEXT_SPACING, style );
	dc->SetKeyBindingWideLabels( false );
}

void idBindWindow::Activate( bool activate, idStr &act ) {
	idWindow::Activate( activate, act );
	bindName.Update();
}
