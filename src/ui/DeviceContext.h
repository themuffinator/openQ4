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

#ifndef __DEVICECONTEXT_H__
#define __DEVICECONTEXT_H__

// device context support for gui stuff
//

#include "Rectangle.h"
#include "retained/Hud.h"

const int VIRTUAL_WIDTH = 640;
const int VIRTUAL_HEIGHT = 480;
const int BLINK_DIVISOR = 200;

struct wrapInfo_t;

class idDeviceContext {
public:
	idDeviceContext();
	~idDeviceContext() { }
	
	void				Init();
	void				Shutdown();
	bool				Initialized() { return initialized; }
	void				EnableLocalization();
	void				RegisterIcon( const char *code, const char *shader, int x = -1, int y = -1, int w = -1, int h = -1 );
	void				SizeIcons();

	void				GetTransformInfo(idVec3& origin, idMat3& mat );

	void				SetTransformInfo(const idVec3 &origin, const idMat3 &mat);
	void				DrawMaterial(float x, float y, float w, float h, const idMaterial *mat, const idVec4 &color, float scalex = 1.0, float scaley = 1.0);
	void				DrawRect(float x, float y, float width, float height, float size, const idVec4 &color);
	void				DrawFilledRect(float x, float y, float width, float height, const idVec4 &color);
	int					DrawText(const char *text, float textScale, int textAlign, idVec4 color, idRectangle rectDraw, bool wrap, int cursor = -1, bool calcOnly = false, idList<int> *breaks = NULL, int limit = 0, int adjust = 0, int style = 0, bool chatWindow = false );
	void				DrawMaterialRect( float x, float y, float w, float h, float size, const idMaterial *mat, const idVec4 &color);
	void				DrawStretchPic(float x, float y, float w, float h, float s0, float t0, float s1, float t1, const idMaterial *mat);

	void				DrawMaterialRotated(float x, float y, float w, float h, const idMaterial *mat, const idVec4 &color, float scalex = 1.0, float scaley = 1.0, float angle = 0.0f);
	void				DrawStretchPicRotated(float x, float y, float w, float h, float s0, float t0, float s1, float t1, const idMaterial *mat, float angle = 0.0f);

	int					CharWidth( const char c, float scale, int adjust = 0 );
	int					CharWidthForCodePoint( unsigned int codePoint, float scale, int adjust = 0 );
	int					TextWidth(const char *text, float scale, int limit, int adjust = 0);
	int					TextHeight(const char *text, float scale, int limit, int adjust = 0);
	int					MaxCharHeight(float scale);
	int					MaxCharWidth(float scale);
	bool				GetMaxTextIndex(const char *text, int limit, float textScale, wrapInfo_t &wrapInfo);

	int					FindFont( const char *name );
	void				SetupFonts();
	bool				ReloadFonts();
	// The fonts are rasterised for the display's height. After a display change
	// that did not restart the device, the next use rebuilds them once.
	static void			DisplayChanged();

	idRegion			*GetTextRegion(const char *text, float textScale, idRectangle rectDraw, float xStart, float yStart);

	void				SetSize(float width, float height);
	void				SetAspectCorrection( bool enabled );
	// A settings row lists an action's keys and has the room to name each in
	// full: while this is set, a keyboard keycap grows as wide as its name
	// needs (LEFT SHIFT, RIGHT ALT) instead of squeezing it into the compact
	// width an inline hint keeps.
	void				SetKeyBindingWideLabels( bool wide ) { keyBindingWideLabels = wide; }
	float				GetCanvasAspect() const;
	void				GetVirtualScreenExpansion( float width, float height, float &xExpand, float &yExpand ) const;
	// The expansion an aspect-corrected canvas gets, whatever aspect mode
	// the shared context was last drawn with (a world-surface GUI draws
	// uncorrected). For callers that run outside their own GUI's draw.
	void				GetAspectCorrectedScreenExpansion( float width, float height, float &xExpand, float &yExpand ) const;
	void				GetCinematic16x9Bars( float width, float height, idRectangle &topBar, idRectangle &bottomBar, idRectangle &leftBar, idRectangle &rightBar, idRectangle &visibleArea ) const;

	const idMaterial	*GetScrollBarImage(int index);

	void				DrawCursor(float *x, float *y, float size);
	void				SetCursor(int n);

	void				AdjustCoords(float *x, float *y, float *w, float *h);
	// openQ4: the stock interface's HUD settings (idLegacyHudLayout). A group
	// scales about its screen anchor, both in virtual units, as coordinates
	// leave virtual space: after clipping, so a clip rectangle scales with what
	// it clips. The opacity multiplies every colour's alpha; additive art,
	// which ignores alpha, fades by its colour instead. 1 turns either off.
	void				SetGroupScale( float anchorX, float anchorY, float scale ) { groupX = anchorX; groupY = anchorY; groupScale = scale; }
	void				GetGroupScale( float &anchorX, float &anchorY, float &scale ) const { anchorX = groupX; anchorY = groupY; scale = groupScale; }
	// Text with its key escapes (^ikHH, ^iKHH) written out as the keys' names,
	// for a line that names a key in passing rather than showing its keycap.
	// Returns whether anything changed.
	static bool			PlainKeyNames( const char *text, idStr &plain );
	void				SetDrawOpacity( float opacity ) { drawOpacity = opacity; }
	float				GetDrawOpacity() const { return drawOpacity; }
	void				SetDrawColor(const idVec4& colour, const idMaterial* material = nullptr);
	bool				ClippedCoords(float *x, float *y, float *w, float *h);
	bool				ClippedCoords(float *x, float *y, float *w, float *h, float *s1, float *t1, float *s2, float *t2);

	void				PushClipRect(float x, float y, float w, float h);
	void				PushClipRect(idRectangle r);
	void				PopClipRect();

	void				EnableClipping(bool b) { enableClipping = b; };
	void				SetFont( int num );
	void BeginHudCapture(std::vector<openq4::ui::HudPrimitive>& output) { hudCapture = &output; hudDiscard = false; }
	void BeginHudDiscard() { hudCapture = nullptr; hudDiscard = true; }
	void EndHudCapture() { hudCapture = nullptr; hudDiscard = false; }
	void CaptureLegacyText(const char* text, const char* family, float scale, float width, float height,
		int align, bool clip, std::vector<openq4::ui::HudPrimitive>& output);

	void				SetOverStrike(bool b) { overStrikeMode = b; }

	bool				GetOverStrike() { return overStrikeMode; }

	void				DrawEditCursor(float x, float y, float scale);
	const idMaterial *	GetWhiteImage() const { return whiteImage; }

	enum {
		CURSOR_ARROW,
		CURSOR_HAND,
		CURSOR_COUNT
	};

	enum {
		ALIGN_LEFT,
		ALIGN_CENTER,
		ALIGN_RIGHT
	};

	enum {
		SCROLLBAR_HBACK,
		SCROLLBAR_VBACK,
		SCROLLBAR_THUMB,
		SCROLLBAR_RIGHT,
		SCROLLBAR_LEFT,
		SCROLLBAR_UP,
		SCROLLBAR_DOWN,
		SCROLLBAR_COUNT
	};

	static idVec4 colorPurple;
	static idVec4 colorOrange;
	static idVec4 colorYellow;
	static idVec4 colorGreen;
	static idVec4 colorBlue;
	static idVec4 colorRed;
	static idVec4 colorWhite;
	static idVec4 colorBlack;
	static idVec4 colorNone;

private:
	std::vector<openq4::ui::HudPrimitive>* hudCapture = nullptr;
	idVec4 hudColour = idVec4(1,1,1,1);
	bool hudGlyph = false;
	bool hudDiscard = false;
	float groupX = 0.0f, groupY = 0.0f, groupScale = 1.0f, drawOpacity = 1.0f;
	// The transform origin as the group scale places it.
	idVec3 GroupOrigin() const;
	bool CaptureHud(const idDrawVert* vertices, const idMaterial* material);
	struct embeddedIcon_t {
		char				code[4];
		const idMaterial	*material;
		float				s1;
		float				t1;
		float				s2;
		float				t2;
		float				width;
		float				height;
		// authored sprite rect, kept so the icon can be re-sized once the
		// material's image dimensions become resident
		int					registeredX;
		int					registeredY;
		int					registeredWidth;
		int					registeredHeight;
		bool				sized;

		embeddedIcon_t() :
			material( NULL ),
			s1( 0.0f ),
			t1( 0.0f ),
			s2( 1.0f ),
			t2( 1.0f ),
			width( 0.0f ),
			height( 0.0f ),
			registeredX( -1 ),
			registeredY( -1 ),
			registeredWidth( -1 ),
			registeredHeight( -1 ),
			sized( false ) {
			code[0] = '\0';
		}
	};

	void				CalcVirtualScaleOffset( float width, float height, float &outXScale, float &outYScale, float &outXOffset, float &outYOffset ) const;
	void				RegisterBuiltinIcons();
	void				SizeIcon( embeddedIcon_t &icon );
	bool				FindIcon( const char *code, const embeddedIcon_t **icon );
	float				GetIconDisplayWidth( const embeddedIcon_t &icon, float referenceHeight ) const;
	float				GetKeyBindingIconHeight( float textScale, float heightRatio = 0.99f );
	float				GetKeyBindingIconWidth( int keyNum, float textScale, float heightRatio = 0.99f );
	void				DrawKeyBindingIcon( int keyNum, float x, float baselineY, float textScale, const idVec4 &color, float heightRatio = 0.99f );
	int					DrawText(float x, float y, float scale, idVec4 color, const char *text, float adjust, int limit, int style, int cursor = -1, bool resetEscapes = false, bool suppressBackground = false);
	void				PaintChar(float x,float y,float width,float height,float scale,float	s,float	t,float	s2,float t2,const idMaterial *hShader);
	void				PaintGlyph(float x,float y,float scale,const fontInfo_t *font,const glyphInfo_t *glyph,const idMaterial *hShader);
	void				SetFontByScale( float scale );
	void				EnsureFontsCurrent();
	void				Clear( void );

	const idMaterial	*cursorImages[CURSOR_COUNT];
	const idMaterial	*scrollBarImages[SCROLLBAR_COUNT];
	const idMaterial	*whiteImage;
	fontInfoEx_t		*activeFont;
	fontInfo_t			*useFont;
	bool				useFontIsSmallMarine = false;
	idStr				fontName;
	float				xScale;
	float				yScale;
	float				xOffset;
	float				yOffset;

	float				vidHeight;
	float				vidWidth;

	int					cursor;

	idList<idRectangle>	clipRects;
	idHashTable<embeddedIcon_t> icons;
	
	static idList<fontInfoEx_t> fonts;
	static int			fontsVideoRestartCount;
	static int			fontsCodePageGeneration;
	idStr fontLang;

	bool				enableClipping;

	bool				overStrikeMode;
	idVec4				drawTextColor;
	float				drawTextColorAdjust;
	bool				keyBindingWideLabels;	// a settings row's keycaps take the width their names need

	idMat3				mat;
	idVec3				origin;
	bool				initialized;
	bool				aspectCorrect;

	bool				mbcs;
};

bool UI_FontParity_RunSelfTest( void );

#endif /* !__DEVICECONTEXT_H__ */
