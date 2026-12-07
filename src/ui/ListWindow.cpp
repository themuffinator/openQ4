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




#include "../framework/Session_local.h"

#include "DeviceContext.h"
#include "Window.h"
#include "UserInterfaceLocal.h"
#include "SliderWindow.h"
#include "ListWindow.h"

// Number of pixels above the text that the rect starts
static const int pixelOffset = 3;

// number of pixels between columns
static const int tabBorder = 4;

// Time in milliseconds between clicks to register as a double-click
static const int doubleClickSpeed = 300;

static const int Q4_LIST_WINDOW_TEXT_SPACING = 0;

// Browser rows contain sanitized network text. Fit complete UTF-8 characters
// to the stock column width and signal omitted text instead of slicing glyphs.
static idStr openQ4_FitBrowserCell( idDeviceContext *dc, const idStr &text, float scale, float width ) {
	if ( dc->TextWidth( text.c_str(), scale, -1, Q4_LIST_WINDOW_TEXT_SPACING ) <= width ) {
		return text;
	}
	const char *ellipsis = "...";
	const float ellipsisWidth = dc->TextWidth( ellipsis, scale, -1, Q4_LIST_WINDOW_TEXT_SPACING );
	if ( ellipsisWidth > width ) {
		return "";
	}
	// Collect UTF-8 codepoint boundary offsets once, then binary-search the
	// longest prefix + ellipsis that fits within width.
	idList<int> boundaries;
	boundaries.Append( 0 );
	const int len = text.Length();
	for ( int i = 1; i < len; ++i ) {
		if ( ( static_cast<unsigned char>( text[i] ) & 0xc0 ) != 0x80 ) {
			boundaries.Append( i );
		}
	}
	int lo = 0;
	int hi = boundaries.Num() - 1;
	idStr best = ellipsis;
	idStr candidate;
	while ( lo <= hi ) {
		const int mid = lo + ( ( hi - lo ) >> 1 );
		candidate.Clear();
		if ( boundaries[mid] > 0 ) {
			candidate.Append( text.c_str(), boundaries[mid] );
		}
		candidate += ellipsis;
		if ( dc->TextWidth( candidate.c_str(), scale, -1, Q4_LIST_WINDOW_TEXT_SPACING ) <= width ) {
			best = candidate;
			lo = mid + 1;
		} else {
			hi = mid - 1;
		}
	}
	return best;
}

static const idMaterial *openQ4_ListMaterial( const char *name ) {
	if ( name == NULL || name[ 0 ] == '\0' ) {
		return NULL;
	}
	const idMaterial *mat = declManager->FindMaterial( name );
	if ( mat ) {
		mat->SetSort( SS_GUI );
	}
	return mat;
}

static int openQ4_ClampListTop( int top, int fit, int itemCount ) {
	if ( fit <= 0 ) {
		fit = 1;
	}
	int maxTop = itemCount - fit;
	if ( maxTop < 0 ) {
		maxTop = 0;
	}
	return idMath::ClampInt( 0, maxTop, top );
}

static int openQ4_EnsureSelectionVisible( int top, int fit, int selection, int itemCount ) {
	top = openQ4_ClampListTop( top, fit, itemCount );
	if ( selection < 0 || selection >= itemCount ) {
		return top;
	}
	if ( fit <= 0 ) {
		fit = 1;
	}
	if ( selection < top ) {
		top = selection;
	} else if ( selection >= top + fit ) {
		top = selection - fit + 1;
	}
	return openQ4_ClampListTop( top, fit, itemCount );
}

static const idMaterial *openQ4_ListMaterialCached( const char *name, idStr &cachedName, const idMaterial *&cachedMat ) {
	if ( name == NULL || name[ 0 ] == '\0' ) {
		cachedName.Clear();
		cachedMat = NULL;
		return NULL;
	}
	if ( cachedMat != NULL && cachedName.Cmp( name ) == 0 ) {
		return cachedMat;
	}
	cachedName = name;
	cachedMat = openQ4_ListMaterial( name );
	return cachedMat;
}

void idListWindow::CommonInit() {
	maxItems = MAX_LIST_ITEMS;
	typed = "";
	typedTime = 0;
	clickTime = 0;
	clickRow = -1;
	currentSel.Clear();
	top = 0;
	sizeBias = 0;
	horizontal = false;
	scroller = new idSliderWindow(dc, gui);
	multipleSel = false;
	cachedFocusMatName.Clear();
	cachedLineMatName.Clear();
	cachedHoverMatName.Clear();
	cachedGreyedMatName.Clear();
	cachedFocusMat = NULL;
	cachedLineMat = NULL;
	cachedHoverMat = NULL;
	cachedGreyedMat = NULL;
	lastHoverRow = -2;
}

idListWindow::idListWindow(idDeviceContext *d, idUserInterfaceLocal *g) : idWindow(d, g) {
	dc = d;
	gui = g;
	CommonInit();
}

idListWindow::idListWindow(idUserInterfaceLocal *g) : idWindow(g) {
	gui = g;
	CommonInit();
}

idListWindow::~idListWindow() {
	if ( scroller != NULL && children.FindIndex( scroller ) < 0 ) {
		delete scroller;
	}
	scroller = NULL;
}

void idListWindow::SetCurrentSel( int sel ) {
	currentSel.Clear();
	currentSel.Append( sel );
}

void idListWindow::ClearSelection( int sel ) {
	int cur = currentSel.FindIndex( sel );
	if ( cur >= 0 ) {
		currentSel.RemoveIndex( cur );
	}
}

void idListWindow::AddCurrentSel( int sel ) {
	currentSel.Append( sel );
}

int idListWindow::GetCurrentSel() {
	return ( currentSel.Num() ) ? currentSel[0] : 0;
}

bool idListWindow::IsSelected( int index ) {
	return ( currentSel.FindIndex( index ) >= 0 );
}

const char *idListWindow::HandleEvent(const sysEvent_t *event, bool *updateVisuals) {
	if ( event == NULL || gui == NULL ) {
		return "";
	}
	float lineHeight = Max( GetMaxCharHeight(), static_cast<float>( itemheight ) );
	if ( lineHeight <= 0.0f ) {
		lineHeight = 1.0f;
	}
	int numVisibleLines = textRect.h / lineHeight;
	if ( numVisibleLines <= 0 ) {
		numVisibleLines = 1;
	}

	int key = event->evValue;
	bool doubleClick = false;

	// Process a click once, before ON_ACTION, so scripts see its new selection.
	// Test double-click identity against the preceding click and selection.
	if ( !noEvents && event->evType == SE_KEY && event->evValue2 && key == K_MOUSE1 && Contains( gui->CursorX(), gui->CursorY() ) ) {
		if ( scroller == NULL || !scroller->Contains( gui->CursorX(), gui->CursorY() ) ) {
			const int cur = static_cast<int>( ( gui->CursorY() - actualY - pixelOffset ) / lineHeight ) + top;
			if ( cur >= 0 && cur < listItems.Num() ) {
				if ( multipleSel && idKeyInput::IsDown( K_CTRL ) ) {
					if ( IsSelected( cur ) ) {
						ClearSelection( cur );
					} else {
						AddCurrentSel( cur );
					}
					clickRow = -1;
				} else {
					doubleClick = clickRow == cur && IsSelected( cur ) && gui->GetTime() >= clickTime &&
						gui->GetTime() - clickTime < doubleClickSpeed;
					SetCurrentSel( cur );
					clickRow = cur;
					clickTime = gui->GetTime();
				}
			} else {
				currentSel.Clear();
				clickRow = -1;
			}

			if ( currentSel.Num() > 0 ) {
				for ( int i = 0; i < currentSel.Num(); i++ ) {
					gui->SetStateInt( va( "%s_sel_%i", listName.c_str(), i ), currentSel[ i ] );
				}
			} else {
				gui->SetStateInt( va( "%s_sel_0", listName.c_str() ), -1 );
			}
			gui->SetStateInt( va( "%s_numsel", listName.c_str() ), currentSel.Num() );
		}
	}

	// need to call this to allow proper focus and capturing on embedded children
	const char *ret = idWindow::HandleEvent(event, updateVisuals);
	if ( noEvents ) {
		return ret;
	}

	if ( event->evType == SE_KEY ) {
		if ( !event->evValue2 ) {
			// We only care about key down, not up
			return ret;
		}

		if ( key == K_MOUSE1 || key == K_MOUSE2 ) {
			// If the user clicked in the scroller, then ignore it
			if ( scroller != NULL && scroller->Contains(gui->CursorX(), gui->CursorY()) ) {
				return ret;
			}
		}

		if ( ( key == K_ENTER || key == K_KP_ENTER ) ) {
			clickRow = -1;
			RunScript( ON_ENTER );
			return cmd;
		}

		if ( key == K_MWHEELUP ) {
			key = K_UPARROW;
		} else if ( key == K_MWHEELDOWN ) {
			key = K_DOWNARROW;
		}

		if ( key == K_MOUSE1) {
			if ( doubleClick ) {
				RunScript( ON_ENTER );
				clickRow = -1;
				return cmd;
			}
		} else if ( key == K_UPARROW || key == K_PGUP || key == K_DOWNARROW || key == K_PGDN ) {
			clickRow = -1;
			int numLines = 1;

			if ( key == K_PGUP || key == K_PGDN ) {
				numLines = numVisibleLines / 2;
			}

			if ( key == K_UPARROW || key == K_PGUP ) {
				numLines = -numLines;
			}

			if ( idKeyInput::IsDown( K_CTRL ) ) {
				top += numLines;
			} else {
				SetCurrentSel( GetCurrentSel() + numLines );
			}
		} else {
			return ret;
		}
	} else if ( event->evType == SE_CHAR ) {
		if ( !idStr::CharIsPrintable(key) ) {
			return ret;
		}
		clickRow = -1;

		if ( gui->GetTime() > typedTime + 1000 ) {
			typed = "";
		}
		typedTime = gui->GetTime();
		typed.Append( key );

		for ( int i=0; i<listItems.Num(); i++ ) {
			if ( idStr::Icmpn( typed, listItems[i], typed.Length() ) == 0 ) {
				SetCurrentSel( i );
				break;
			}
		}

	} else {
		return ret;
	}

	if ( listItems.Num() == 0 ) {
		currentSel.Clear();
	} else if ( GetCurrentSel() < 0 ) {
		SetCurrentSel( 0 );
	}

	if ( listItems.Num() > 0 && GetCurrentSel() >= listItems.Num() ) {
		SetCurrentSel( listItems.Num() - 1 );
	}

	if ( scroller != NULL && scroller->GetHigh() > 0.0f ) {
		if ( !idKeyInput::IsDown( K_CTRL ) ) {
			if ( GetCurrentSel() < top ) {
				top = GetCurrentSel();
			}
			if ( GetCurrentSel() >= top + numVisibleLines ) {
				top = GetCurrentSel() - numVisibleLines + 1;
			}
		}

		int maxTop = listItems.Num() - numVisibleLines;
		if ( maxTop < 0 ) {
			maxTop = 0;
		}
		if ( top > maxTop ) {
			top = maxTop;
		}
		if ( top < 0 ) {
			top = 0;
		}
		scroller->SetValue( static_cast<float>( top ) );
		top = idMath::Ftoi( scroller->GetValue() );
	} else {
		top = 0;
		if ( scroller != NULL ) {
			scroller->SetValue(0.0f);
		}
	}
	const idStr topStateName = va( "%s_top", listName.c_str() );
	gui->SetStateInt( topStateName.c_str(), top );

	if ( currentSel.Num() > 0 ) {
		for ( int i = 0; i < currentSel.Num(); i++ ) {
			gui->SetStateInt( va( "%s_sel_%i", listName.c_str(), i ), currentSel[i] );
		}
	} else {
		gui->SetStateInt( va( "%s_sel_0", listName.c_str() ), -1 );
	}
	gui->SetStateInt( va( "%s_numsel", listName.c_str() ), currentSel.Num() );
	if ( key != K_MOUSE1 ) {
		// Publish keyboard selection before running the action, just as clicks do.
		const sysEvent_t ev = sys->GenerateMouseButtonEvent( 1, true );
		idWindow::HandleEvent(&ev, updateVisuals);
	}

	return ret;
}

void idListWindow::MouseEnter() {
	idWindow::MouseEnter();

	if ( noEvents || gui == NULL ) {
		return;
	}

	idWindow *desktop = gui->GetDesktop();
	if ( desktop == NULL || desktop->GetCaptureChild() != NULL ) {
		return;
	}

	if ( desktop->GetFocusedChild() != this ) {
		desktop->SetFocus( this, false );
	}
}


bool idListWindow::ParseInternalVar(const char *_name, idParser *src) {
	if ( idStr::Icmp( _name, "maxitems" ) == 0 ) {
		maxItems = idMath::ClampInt( 1, 65536, src->ParseInt() );
		return true;
	}
	if (idStr::Icmp(_name, "horizontal") == 0) {
		horizontal = src->ParseBool();
		return true;
	}
	if (idStr::Icmp(_name, "listname") == 0) {
		ParseString(src, listName);
		return true;
	}
	if (idStr::Icmp(_name, "tabstops") == 0) {
		ParseString(src, tabStopStr);
		return true;
	}
	if (idStr::Icmp(_name, "tabaligns") == 0) {
		ParseString(src, tabAlignStr);
		return true;
	}
	if (idStr::Icmp(_name, "multipleSel") == 0) {
		multipleSel = src->ParseBool();
		return true;
	}
	if(idStr::Icmp(_name, "tabvaligns") == 0) {
		ParseString(src, tabVAlignStr);
		return true;
	}
	if(idStr::Icmp(_name, "tabTypes") == 0) {
		ParseString(src, tabTypeStr);
		return true;
	}
	if(idStr::Icmp(_name, "tabTextScales") == 0) {
		ParseString(src, tabTextScaleStr);
		return true;
	}
	if(idStr::Icmp(_name, "tabIconSizes") == 0) {
		ParseString(src, tabIconSizeStr);
		return true;
	}
	if(idStr::Icmp(_name, "tabIconVOffset") == 0) {
		ParseString(src, tabIconVOffsetStr);
		return true;
	}
	
	idStr strName = _name;
	if(idStr::Icmp(strName.Left(4), "mtr_") == 0) {
		idStr matName;
		const idMaterial* mat;

		ParseString(src, matName);
		mat = declManager->FindMaterial(matName);
		if ( mat ) {
			mat->SetImageClassifications( 1 );	// just for resource tracking
			if ( !mat->TestMaterialFlag( MF_DEFAULTED ) ) {
				mat->SetSort(SS_GUI );
			}
		}
		iconMaterials.Set(_name, mat);
		return true;
	}

	return idWindow::ParseInternalVar(_name, src);
}

idWinVar *idListWindow::GetWinVarByName(const char *_name, bool fixup, drawWin_t** owner) {
	return idWindow::GetWinVarByName(_name, fixup, owner);
}

void idListWindow::PostParse() {
	idWindow::PostParse();

	InitScroller(horizontal);

	idList<int> tabStops;
	idList<int> tabAligns;
	if (tabStopStr.Length()) {
		idParser src(tabStopStr, tabStopStr.Length(), "tabstops", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabStops.Append(atoi(tok));
		}
	}
	if (tabAlignStr.Length()) {
		idParser src(tabAlignStr, tabAlignStr.Length(), "tabaligns", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabAligns.Append(atoi(tok));
		}
	}
	idList<int> tabVAligns;
	if (tabVAlignStr.Length()) {
		idParser src(tabVAlignStr, tabVAlignStr.Length(), "tabvaligns", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabVAligns.Append(atoi(tok));
		}
	}

	idList<int> tabTypes;
	if (tabTypeStr.Length()) {
		idParser src(tabTypeStr, tabTypeStr.Length(), "tabtypes", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabTypes.Append(atoi(tok));
		}
	}
	idList<float> tabTextScales;
	if (tabTextScaleStr.Length()) {
		idParser src(tabTextScaleStr, tabTextScaleStr.Length(), "tabtextscales", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabTextScales.Append(atof(tok));
		}
	}
	idList<idVec2> tabSizes;
	if (tabIconSizeStr.Length()) {
		idParser src(tabIconSizeStr, tabIconSizeStr.Length(), "tabiconsizes", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			idVec2 size;
			size.x = atoi(tok);
			
			if (!src.ReadToken(&tok)) {	//","
				break;
			}
			if (!src.ReadToken(&tok)) {
				break;
			}

			size.y = atoi(tok);
			tabSizes.Append(size);
		}
	}

	idList<float> tabIconVOffsets;
	if (tabIconVOffsetStr.Length()) {
		idParser src(tabIconVOffsetStr, tabIconVOffsetStr.Length(), "tabiconvoffsets", LEXFL_NOFATALERRORS | LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS);
		idToken tok;
		while (src.ReadToken(&tok)) {
			if (tok == ",") {
				continue;
			}
			tabIconVOffsets.Append(atof(tok));
		}
	}

	tabInfo.Clear();
	int c = tabStops.Num();
	bool doAligns = (tabAligns.Num() == tabStops.Num());
	for (int i = 0; i < c; i++) {
		idTabRect r;
		r.x = tabStops[i];
		r.w = (i < c - 1) ? tabStops[i+1] - r.x - tabBorder : -1;
		r.align = (doAligns) ? tabAligns[i] : 0;
// jmarshall crash fix
		if(tabVAligns.Num() > 0 && i < tabVAligns.Num()) {
// jmarshall end
			r.valign = tabVAligns[i];
		} else {
			r.valign = 0;
		}
		if(i < tabTypes.Num()) {
			r.type = tabTypes[i];
		} else {
			r.type = TAB_TYPE_TEXT;
		}
		if (tabTextScales.Num() > i) {
			r.textScale = tabTextScales[i];
		} else {
			r.textScale = textScale;
		}
		if(i < tabSizes.Num()) {
			r.iconSize = tabSizes[i];
		} else {
			r.iconSize.Zero();
		}
		if(i < tabIconVOffsets.Num()) {
			r.iconVOffset = tabIconVOffsets[i];
		} else {
			r.iconVOffset = 0;
		}
		tabInfo.Append(r);
	}
	flags |= WIN_CANFOCUS;
}

/*
================
idListWindow::InitScroller

This is the same as in idEditWindow
================
*/
void idListWindow::InitScroller( bool horizontal )
{
	const char *thumbImage = "gfx/guis/scrollbar_thumb";
	const char *barImage = "gfx/guis/scrollbarv";
	const char *scrollerName = "_scrollerWinV";

	if (horizontal) {
		barImage = "gfx/guis/scrollbarh";
		scrollerName = "_scrollerWinH";
	}

	const idMaterial *mat = declManager->FindMaterial( barImage );
	if ( mat != NULL ) {
		mat->SetSort( SS_GUI );
		sizeBias = horizontal ? mat->GetImageHeight() : mat->GetImageWidth();
	} else {
		sizeBias = 0.0f;
	}

	idRectangle scrollRect;
	if (horizontal) {
		scrollRect.x = 0;
		scrollRect.y = (clientRect.h - sizeBias);
		scrollRect.w = clientRect.w;
		scrollRect.h = sizeBias;
	} else {
		scrollRect.x = (clientRect.w - sizeBias);
		scrollRect.y = 0;
		scrollRect.w = sizeBias;
		scrollRect.h = clientRect.h;
	}

	if ( scroller != NULL ) {
		scroller->InitWithDefaults(scrollerName, scrollRect, foreColor, matColor, mat != NULL ? mat->GetName() : barImage, thumbImage, !horizontal, true);
		if ( children.FindIndex( scroller ) < 0 ) {
			InsertChild(scroller, NULL);
		}
		scroller->SetBuddy(this);
	}
}

void idListWindow::Draw(int time, float x, float y) {
	if ( dc == NULL || gui == NULL ) {
		return;
	}
	idVec4 color;
	idStr work;
	int count = listItems.Num();
	idRectangle rect = textRect;
	float scale = textScale;
	float lineHeight = Max( GetMaxCharHeight(), static_cast<float>( itemheight ) );
	if ( lineHeight <= 0.0f ) {
		return;
	}

	const bool isServerList = ( listName.Icmp( "serverlist" ) == 0 );
	const float textHeight = dc->MaxCharHeight( scale );
	const idMaterial *defaultIconMat = NULL;

	float bottom = textRect.Bottom();
	float width = textRect.w;

	if ( scroller != NULL && scroller->GetHigh() > 0.0f ) {
		if ( horizontal ) {
			bottom -= sizeBias;
		} else {
			width -= sizeBias;
			rect.w = width;
		}
	}

	const idMaterial *matFocus = openQ4_ListMaterialCached( backgroundFocus.c_str(), cachedFocusMatName, cachedFocusMat );
	const idMaterial *matLine = openQ4_ListMaterialCached( backgroundLine.c_str(), cachedLineMatName, cachedLineMat );
	const idMaterial *matHover = openQ4_ListMaterialCached( backgroundHover.c_str(), cachedHoverMatName, cachedHoverMat );
	const idMaterial *matGreyed = openQ4_ListMaterialCached( backgroundGreyed.c_str(), cachedGreyedMatName, cachedGreyedMat );
	const bool listContainsCursor = !noEvents && Contains( gui->CursorX(), gui->CursorY() );
	hover = listContainsCursor;
	int hoveredRow = -1;

	for (int i = top; i < count; i++) {
		idRectangle rowRect = rect;
		rowRect.h = lineHeight;
		idRectangle hoverRect = rect;
		hoverRect.y += 1.0f;
		hoverRect.h = lineHeight - 1.0f;
		const bool selected = IsSelected( i );
		const bool rowHovered = listContainsCursor && Contains( hoverRect, gui->CursorX(), gui->CursorY() );
		if ( rowHovered ) {
			hoveredRow = i;
		}

		// The retail order: selection, a greyed row, hover, a highlight fill
		// (the match summary's top three), then the line band.
		const rowTint_t *tint = i < rowTints.Num() ? &rowTints[ i ] : NULL;
		const idMaterial *rowMaterial = NULL;
		bool highlighted = false;
		if ( selected ) {
			rowMaterial = matFocus;
		} else if ( tint != NULL && tint->greyed ) {
			rowMaterial = matGreyed;
		} else if ( rowHovered ) {
			rowMaterial = matHover;
		} else if ( tint != NULL && tint->highlighted ) {
			highlighted = true;
		} else if ( noEvents ) {
			rowMaterial = matGreyed;
		} else {
			rowMaterial = matLine;
		}

		if ( highlighted ) {
			dc->DrawFilledRect( rowRect.x, rowRect.y + pixelOffset, rowRect.w, rowRect.h - pixelOffset, tint->highlight );
		} else if ( rowMaterial != NULL ) {
			dc->DrawMaterial( rowRect.x, rowRect.y + pixelOffset, rowRect.w, rowRect.h, rowMaterial, colorWhite, 1.0f, 1.0f );
		} else if ( selected ) {
			dc->DrawFilledRect( rowRect.x, rowRect.y + pixelOffset, rowRect.w, rowRect.h, borderColor );
			if ( flags & WIN_FOCUS ) {
				idVec4 focusColor = borderColor;
				focusColor.w = 1.0f;
				dc->DrawRect( rowRect.x, rowRect.y + pixelOffset, rowRect.w, rowRect.h, 1.0f, focusColor );
			}
		}

		if ( rowHovered ) {
			color = hoverColor;
		} else {
			color = foreColor;
		}

		rect.y += 1.0f;
		rect.h = lineHeight - 1.0f;

		if ( tabInfo.Num() > 0 ) {
			int start = 0;
			int tab = 0;
			int stop = listItems[i].Find('\t', 0);
			if ( stop < 0 ) {
				stop = listItems[i].Length();
				// Legacy listDefs may reserve a tiny first column as a spacer.
				// When the source item has no tabs, draw into the first usable text column.
				if ( tabInfo.Num() > 1 && tabInfo[0].w <= tabBorder ) {
					tab = 1;
				}
			}
			rect.h = lineHeight + pixelOffset;
			rect.y -= 1.0f;
			while ( start < listItems[i].Length() ) {
				if ( tab >= tabInfo.Num() ) {
					common->Warning( "idListWindow::Draw: gui '%s' window '%s' tabInfo.Num() exceeded", gui->GetSourceFile(), name.c_str() );
					break;
				}
				listItems[i].Mid(start, stop - start, work);

				rect.x = textRect.x + tabInfo[tab].x;
				rect.w = (tabInfo[tab].w == -1) ? width - tabInfo[tab].x : tabInfo[tab].w;
				dc->PushClipRect( rect );

				if ( tabInfo[tab].type == TAB_TYPE_TEXT ) {
					if ( isServerList ) {
						work = openQ4_FitBrowserCell( dc, work, tabInfo[tab].textScale, Max( 0.0f, rect.w - 1.0f ) );
					}
					idRectangle textRect = rect;
					if ( tabInfo[tab].valign == 0 ) {
						textRect.y += ( lineHeight - textHeight ) * 0.5f + 1.0f;
					} else if ( tabInfo[tab].valign == 1 ) {
						textRect.y += pixelOffset;
					} else if ( tabInfo[tab].valign == 2 ) {
						textRect.y += lineHeight - textHeight;
					}
					dc->DrawText( work, tabInfo[tab].textScale, tabInfo[tab].align, color, textRect, false, -1, false, NULL, 0, Q4_LIST_WINDOW_TEXT_SPACING, static_cast<int>( textstyle ) );
				} else if (tabInfo[tab].type == TAB_TYPE_ICON) {
					
					const idMaterial	**hashMat;
					const idMaterial	*iconMat;

					// leaving the icon name empty doesn't draw anything
					if ( work[0] != '\0' ) {

						if ( iconMaterials.Get(work, &hashMat) == false ) {
							if ( defaultIconMat == NULL ) {
								defaultIconMat = declManager->FindMaterial("_default");
							}
							iconMat = defaultIconMat;
						} else {
							iconMat = *hashMat;
						}

						idRectangle iconRect;
						iconRect.x = rect.x;
						iconRect.y = rect.y;
						iconRect.w = tabInfo[tab].iconSize.x;
						iconRect.h = tabInfo[tab].iconSize.y;

						if(tabInfo[tab].align == idDeviceContext::ALIGN_LEFT) {
							iconRect.x = rect.x;
						} else if (tabInfo[tab].align == idDeviceContext::ALIGN_CENTER) {
							iconRect.x = rect.x + rect.w/2.0f - iconRect.w/2.0f;
						} else if (tabInfo[tab].align == idDeviceContext::ALIGN_RIGHT) {
							iconRect.x  = rect.x + rect.w - iconRect.w;
						}

						if(tabInfo[tab].valign == 0) { //Top
							iconRect.y = rect.y + tabInfo[tab].iconVOffset;
						} else if(tabInfo[tab].valign == 1) { //Center
							iconRect.y = rect.y + rect.h/2.0f - iconRect.h/2.0f + tabInfo[tab].iconVOffset;
						} else if(tabInfo[tab].valign == 2) { //Bottom
							iconRect.y = rect.y + rect.h - iconRect.h + tabInfo[tab].iconVOffset;
						}

						dc->DrawMaterial(iconRect.x, iconRect.y, iconRect.w, iconRect.h, iconMat, idVec4(1.0f,1.0f,1.0f,1.0f), 1.0f, 1.0f);

					}
				}

				dc->PopClipRect();

				start = stop + 1;
				stop = listItems[i].Find('\t', start);
				if ( stop < 0 ) {
					stop = listItems[i].Length();
				}
				tab++;
			}
			rect.x = textRect.x;
			rect.w = width;
		} else {
			rect.h = lineHeight + pixelOffset;
			rect.y -= 1.0f;
			idRectangle textRect = rect;
			textRect.y += ( lineHeight - textHeight ) * 0.5f + 1.0f;
			dc->DrawText( listItems[i], scale, 0, color, textRect, false, -1, false, NULL, 0, Q4_LIST_WINDOW_TEXT_SPACING, static_cast<int>( textstyle ) );
		}
		rect.y += lineHeight;
		if ( rect.y > bottom ) {
			break;
		}
	}

	if ( hoveredRow != lastHoverRow ) {
		lastHoverRow = hoveredRow;
		gui->SetStateInt( va( "%s_hover", listName.c_str() ), hoveredRow );
	}
}

void idListWindow::Activate(bool activate, idStr &act) {
	idWindow::Activate(activate, act);

	if ( activate ) {
		UpdateList();
	}
}

void idListWindow::HandleBuddyUpdate(idWindow *buddy) {
	if ( scroller == NULL || gui == NULL ) {
		return;
	}
	float lineHeight = Max( GetMaxCharHeight(), static_cast<float>( itemheight ) );
	if ( lineHeight <= 0.0f ) {
		lineHeight = 1.0f;
	}
	top = scroller->GetValue();
	top = openQ4_ClampListTop( top, textRect.h / lineHeight, listItems.Num() );
	const idStr topStateName = va( "%s_top", listName.c_str() );
	gui->SetStateInt( topStateName.c_str(), top );
}

void idListWindow::UpdateList() {
	if ( gui == NULL ) {
		return;
	}
	idStr str;
	listItems.Clear();
	rowTints.Clear();
	for (int i = 0; i < maxItems; i++) {
		if (gui->State().GetString( va("%s_item_%i", listName.c_str(), i), "", str) ) {
			if ( str.Length() ) {
				listItems.Append(str);
				rowTint_t &tint = rowTints.Alloc();
				tint.highlighted = gui->State().GetVec4( va( "%s_item_%i_highlight", listName.c_str(), i ), "0 0 0 0", tint.highlight );
				tint.greyed = gui->State().GetBool( va( "%s_item_%i_greyed", listName.c_str(), i ) );
			}
		} else {
			break;
		}
	}
	gui->SetStateInt( va( "%s_num", listName.c_str() ), listItems.Num() );

	float lineHeight = Max( GetMaxCharHeight(), static_cast<float>( itemheight ) );
	if ( lineHeight <= 0.0f ) {
		lineHeight = 1.0f;
	}
	int fit = textRect.h / lineHeight;
	if ( scroller != NULL ) {
		if ( fit <= 0 || listItems.Num() <= fit ) {
			scroller->SetRange(0.0f, 0.0f, 1.0f);
		} else {
			scroller->SetRange(0.0f, static_cast<float>( listItems.Num() - fit ), 1.0f);
		}
	}

	SetCurrentSel( gui->State().GetInt( va( "%s_sel_0", listName.c_str() ) ) );

	float value = ( scroller != NULL ) ? scroller->GetValue() : 0.0f;
	const idStr topStateName = va( "%s_top", listName.c_str() );
	int requestedTop = 0;
	const bool hasRequestedTop = gui->State().GetInt( topStateName.c_str(), "0", requestedTop );
	if ( hasRequestedTop ) {
		if ( requestedTop < 0 ) {
			value = static_cast<float>( openQ4_EnsureSelectionVisible( idMath::Ftoi( value ), fit, GetCurrentSel(), listItems.Num() ) );
		} else {
			value = static_cast<float>( requestedTop );
		}
	}
	top = openQ4_ClampListTop( idMath::Ftoi( value ), fit, listItems.Num() );
	if ( scroller != NULL ) {
		scroller->SetValue( static_cast<float>( top ) );
		top = openQ4_ClampListTop( idMath::Ftoi( scroller->GetValue() ), fit, listItems.Num() );
	}
	gui->SetStateInt( topStateName.c_str(), top );

	typedTime = 0;
	clickTime = 0;
	typed = "";
	lastHoverRow = -2;
}

void idListWindow::StateChanged( bool redraw ) {
	UpdateList();
}

