// Shared SP/MP VR presentation. Quake 4 SDK EULA; see src/game/LICENSE.
#include "../idlib/precompiled.h"
#pragma hdrstop

#include "Game_local.h"
#include "VRWristDisplay.h"
#include "VRWristCore.h"

/*
===============================================================================

	Wrist displays: see VRWristDisplay.h.

	Each display is laid out once per frame on a panel 200 units wide, y
	down, from rectangles, polygons, stock HUD icons and glyphs the UI's
	text shaper returns (uiManager->BuildHudText, the HUD's Lowpixel face at
	its largest size). The panel then stands in the world at its wrist,
	vr_wristWidth metres wide, turned to the head with no roll, and each eye
	projects its corners onto its own 640x480 canvas, the way the aim marker
	is drawn: the pair fuses at the wrist's depth. The 2D pass culls by
	winding, so every triangle is put into the order it keeps.

===============================================================================
*/

namespace {

const float PANEL_WIDTH = 200.0f;		// panel units across
const float PAD = 8.0f;
const float CHAMFER = 12.0f;			// the 45-degree cut of the plate's upper leading corner
const float RIM_WIDTH = 1.5f;			// plate border rim thickness in panel units
const float DOCK_GAP = 4.0f;			// crisp seam gap (panel units) between docked vitals and ammo blocks
const float DOCK_ARC_LIFT = 14.0f;		// subtle mid-flight vertical arc (panel units) when clipping/unclipping
const float AA_HALF_PIX = 0.55f;		// analytic edge-AA ramp half-width in output eye pixels
// where a display stands: back from the grip toward the wrist, then off it
const float WRIST_BACK = 0.08f;			// metres
const float WEAPON_WRIST_LIFT = -0.04f;	// below the weapon hand's wrist, under the line of gun
const float OFF_WRIST_LIFT = 0.05f;		// above the off hand's, as a watch
const float HOLDING_DIM = 0.3f;			// the off hand's while it holds a rifle foregrip (undocked)
const int WEAPON_NAME_MSEC = 2500;
const idVec4 GUN_ICON_UV( 0.10f, 0.0f, 0.92f, 1.0f );
const int PICKUP_MSEC = 4000;
const int OBJECTIVE_MSEC = 6000;
const int NOTICE_FADE_MSEC = 400;
const int HIT_MSEC = 900;
// damage direction: arcs on a ring round the line of sight
const float HIT_RING = 0.23f;			// tangent of the ring's angular radius, about 13 degrees
const float HIT_BAND = 0.028f;			// its thickness, as a tangent
const float HIT_ARC = DEG2RAD( 44.0f );
const float HIT_DISTANCE = 1.5f;		// metres: where the arcs fuse

struct palette_t {
	idVec4	readout, icon, fill, track, low, warn, plate;
};

// docs/dev/ui-visual-design.md section 2, the Marine and Strogg HUD families
const palette_t marinePalette = {
	idVec4( 0.867f, 0.922f, 0.765f, 1.0f ),		// #DDEBC3
	idVec4( 0.659f, 0.639f, 0.376f, 0.95f ),	// #A8A360, stronger than the HUD's 60% for the distance
	idVec4( 0.702f, 0.816f, 0.431f, 0.85f ),	// #B3D06E
	idVec4( 0.702f, 0.816f, 0.431f, 0.20f ),
	idVec4( 1.0f, 0.298f, 0.0f, 1.0f ),			// #FF4C00
	idVec4( 0.890f, 0.678f, 0.212f, 1.0f ),		// #E3AD36
	idVec4( 0.0f, 0.0f, 0.0f, 0.62f ),
};
const palette_t stroggPalette = {
	idVec4( 0.988f, 1.0f, 0.784f, 1.0f ),		// #FCFFC8
	idVec4( 1.0f, 0.8f, 0.0f, 0.95f ),			// #FFCC00
	idVec4( 1.0f, 0.565f, 0.0f, 0.85f ),		// #FF9000
	idVec4( 1.0f, 0.565f, 0.0f, 0.20f ),
	idVec4( 1.0f, 0.298f, 0.0f, 1.0f ),
	idVec4( 0.890f, 0.678f, 0.212f, 1.0f ),
	idVec4( 0.0f, 0.0f, 0.0f, 0.62f ),
};

idVec4 WithAlpha( const idVec4 &color, float alpha ) {
	return idVec4( color.x, color.y, color.z, color.w * alpha );
}

// A shaped line of text, kept while the same text is asked for again.
struct shapedText_t {
	idStr						text;
	idList<uiHudPrimitive_t>	glyphs;
	float						left, right;
	int							used;
};

const int TEXT_CACHE = 24;
const float TEXT_SCALE = 1.0f;			// the face's largest glyph set
const float TEXT_BOX_W = 1600.0f;
const float TEXT_BOX_H = 160.0f;

class idWristText {
public:
	idWristText() : capTop( 0.0f ), baseline( 0.0f ), measured( false ), clock( 0 ) {}

	void Reset() {
		for ( int i = 0; i < TEXT_CACHE; i++ ) {
			cache[i].text.Clear();
			cache[i].glyphs.Clear();
		}
		measured = false;
	}

	// The glyphs of text, left aligned at x (align 0), centred (1) or right
	// aligned (2), the figures' cap height cap with their baseline at
	// baseline, squeezed to fit width when one is given.
	void Draw( idList<uiHudPrimitive_t> &out, const char *text, float x, float baseLine, float cap, int align, const idVec4 &color,
			float width = 0.0f ) {
		if ( text == NULL || !text[0] || !Measure() ) {
			return;
		}
		const shapedText_t *shaped = Shape( text );
		if ( shaped == NULL || shaped->glyphs.Num() == 0 ) {
			return;
		}
		float scale = cap / ( baseline - capTop );
		const float inkWidth = ( shaped->right - shaped->left ) * scale;
		float xScale = scale;
		if ( width > 0.0f && inkWidth > width ) {
			xScale *= width / inkWidth;
		}
		const float drawn = ( shaped->right - shaped->left ) * xScale;
		const float left = align == 0 ? x : ( align == 1 ? x - drawn * 0.5f : x - drawn );
		for ( int i = 0; i < shaped->glyphs.Num(); i++ ) {
			uiHudPrimitive_t item = shaped->glyphs[i];
			for ( int n = 0; n < 4; n++ ) {
				item.points[n].x = left + ( item.points[n].x - shaped->left ) * xScale;
				item.points[n].y = baseLine + ( item.points[n].y - baseline ) * scale;
			}
			item.color = color;
			out.Append( item );
		}
	}

	// The drawn width of text at a cap height.
	float Width( const char *text, float cap ) {
		if ( text == NULL || !text[0] || !Measure() ) {
			return 0.0f;
		}
		const shapedText_t *shaped = Shape( text );
		return shaped == NULL ? 0.0f : ( shaped->right - shaped->left ) * cap / ( baseline - capTop );
	}

private:
	// The figures' cap top and baseline, from a zero shaped as every line is.
	bool Measure() {
		if ( measured ) {
			return true;
		}
		idList<uiHudPrimitive_t> zero;
		uiManager->BuildHudText( "0", TEXT_SCALE, TEXT_BOX_W, TEXT_BOX_H, zero );
		if ( zero.Num() == 0 ) {
			return false;
		}
		float top = idMath::INFINITY, bottom = -idMath::INFINITY;
		for ( int i = 0; i < zero.Num(); i++ ) {
			for ( int n = 0; n < 4; n++ ) {
				top = Min( top, zero[i].points[n].y );
				bottom = Max( bottom, zero[i].points[n].y );
			}
		}
		if ( bottom - top < 1.0f ) {
			return false;
		}
		// the glyph quad of a zero holds its ink with a little margin; the
		// quad's own extent is what every other glyph is placed by, so it is
		// the reference for the cap and the baseline alike
		capTop = top;
		baseline = bottom;
		measured = true;
		return true;
	}

	const shapedText_t *Shape( const char *text ) {
		clock++;
		int oldest = 0;
		for ( int i = 0; i < TEXT_CACHE; i++ ) {
			if ( cache[i].text.Length() && cache[i].text == text ) {
				cache[i].used = clock;
				return &cache[i];
			}
			if ( cache[i].used < cache[oldest].used ) {
				oldest = i;
			}
		}
		shapedText_t &slot = cache[oldest];
		slot.text = text;
		slot.used = clock;
		uiManager->BuildHudText( text, TEXT_SCALE, TEXT_BOX_W, TEXT_BOX_H, slot.glyphs );
		slot.left = idMath::INFINITY;
		slot.right = -idMath::INFINITY;
		for ( int i = 0; i < slot.glyphs.Num(); i++ ) {
			for ( int n = 0; n < 4; n++ ) {
				slot.left = Min( slot.left, slot.glyphs[i].points[n].x );
				slot.right = Max( slot.right, slot.glyphs[i].points[n].x );
			}
		}
		if ( slot.glyphs.Num() == 0 ) {
			slot.left = slot.right = 0.0f;
		}
		return &slot;
	}

	shapedText_t	cache[TEXT_CACHE];
	float			capTop, baseline;
	bool			measured;
	int				clock;
};

// One panel: its primitives in panel units, its backing plate, then where it stands.
struct wristPanel_t {
	idList<uiHudPrimitive_t>	items;
	float						height;
	bool						visible;
	float						alpha;
	idVec3						centre;
	idVec3						right, up;		// world, units per panel unit
	bool						hasPlate;
	float						plateChamfer;
	idVec4						plateColor;
	idVec4						rimColor;
	float						dockSeamStrength;	// 0..1: coupler ticks + seam alignment on top edge
	idVec4						dockSeamColor;		// bright magnetic lock gleam color
};

// Premultiplied byte vertex colour for _retainedSolid (gl_one, gl_one_minus_src_alpha).
inline void SetPremulColor( idDrawVert &v, const idVec4 &color, float alpha ) {
	const float a = idMath::ClampFloat( 0.0f, 1.0f, alpha );
	v.color[0] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, color.x * a ) * 255.0f + 0.5f );
	v.color[1] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, color.y * a ) * 255.0f + 0.5f );
	v.color[2] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, color.z * a ) * 255.0f + 0.5f );
	v.color[3] = static_cast<byte>( a * 255.0f + 0.5f );
	v.color2[0] = v.color2[1] = v.color2[2] = v.color2[3] = 255;
}

// Batched analytic sub-pixel edge-AA builder in eye output pixel space, mapped
// back to the 640x480 2D canvas and drawn with _retainedSolid.
struct aaMeshBuilder_t {
	idList<idDrawVert>	verts;
	idList<glIndex_t>	indices;
	float				toCanX;
	float				toCanY;

	void Begin( float pixelW, float pixelH ) {
		verts.SetNum( 0, false );
		indices.SetNum( 0, false );
		toCanX = static_cast<float>( SCREEN_WIDTH ) / Max( 1.0f, pixelW );
		toCanY = static_cast<float>( SCREEN_HEIGHT ) / Max( 1.0f, pixelH );
	}

	int AddVertex( const idVec2 &pix, const idVec4 &color, float alpha ) {
		const int idx = verts.Num();
		idDrawVert &v = verts.Alloc();
		v.Clear();
		v.xyz.Set( pix.x * toCanX, pix.y * toCanY, 0.0f );
		v.normal.Set( 0.0f, 0.0f, 1.0f );
		v.tangents[0].Set( 1.0f, 0.0f, 0.0f );
		v.tangents[1].Set( 0.0f, 1.0f, 0.0f );
		SetPremulColor( v, color, alpha );
		return idx;
	}

	void AddTri( int a, int b, int c ) {
		indices.Append( static_cast<glIndex_t>( a ) );
		indices.Append( static_cast<glIndex_t>( b ) );
		indices.Append( static_cast<glIndex_t>( c ) );
	}

	void AddQuad( int a, int b, int c, int d ) {
		AddTri( a, b, c );
		AddTri( a, c, d );
	}

	// Convex polygon (3..8 vertices in output pixels) with symmetric ~1.1 px
	// analytic edge-AA fringe and coverage-preserving thin-shape support.
	void AppendPolygon( const idVec2 *rawPts, int rawCount, const idVec4 &color ) {
		if ( rawCount < 3 || rawCount > 8 || color.w <= 0.001f ) {
			return;
		}
		// Deduplicate collapsed consecutive vertices (e.g. morphed chamfer -> 0).
		idVec2 pts[8];
		int n = 0;
		for ( int i = 0; i < rawCount; i++ ) {
			const idVec2 &p = rawPts[i];
			if ( n == 0 || ( p - pts[n - 1] ).LengthSqr() > 1.0e-5f ) {
				pts[n++] = p;
			}
		}
		while ( n > 2 && ( pts[n - 1] - pts[0] ).LengthSqr() <= 1.0e-5f ) {
			n--;
		}
		if ( n < 3 ) {
			return;
		}
		// Ensure clockwise winding in y-down pixel space so (e.y, -e.x) points outward.
		float area2 = 0.0f;
		for ( int i = 0; i < n; i++ ) {
			const idVec2 &a = pts[i];
			const idVec2 &b = pts[( i + 1 ) % n];
			area2 += a.x * b.y - b.x * a.y;
		}
		if ( idMath::Fabs( area2 ) < 1.0e-4f ) {
			return;
		}
		if ( area2 < 0.0f ) {
			for ( int i = 0; i < n / 2; i++ ) {
				const idVec2 tmp = pts[i];
				pts[i] = pts[n - 1 - i];
				pts[n - 1 - i] = tmp;
			}
		}
		idVec2 normals[8];
		idVec2 centroid( 0.0f, 0.0f );
		for ( int i = 0; i < n; i++ ) {
			centroid += pts[i];
			const idVec2 e = pts[( i + 1 ) % n] - pts[i];
			idVec2 out( e.y, -e.x );
			if ( out.Normalize() <= 1.0e-6f ) {
				return;
			}
			normals[i] = out;
		}
		centroid /= static_cast<float>( n );
		float minDist = idMath::INFINITY;
		for ( int i = 0; i < n; i++ ) {
			const float d = ( pts[i] - centroid ) * normals[i];
			if ( d < minDist ) {
				minDist = d;
			}
		}
		if ( !( minDist > 1.0e-4f ) ) {
			return;
		}
		idVec2 miters[8];
		for ( int i = 0; i < n; i++ ) {
			const idVec2 &n0 = normals[( i + n - 1 ) % n];
			const idVec2 &n1 = normals[i];
			const float denom = 1.0f + n0 * n1;
			idVec2 m = denom > 0.25f ? ( n0 + n1 ) / denom : n1;
			const float len = m.Length();
			if ( len > 2.0f ) {
				m *= ( 2.0f / len );
			}
			miters[i] = m;
		}
		float innerInset = AA_HALF_PIX;
		const float outerExpand = AA_HALF_PIX;
		float coreAlpha = color.w;
		if ( minDist < AA_HALF_PIX ) {
			innerInset = minDist;
			coreAlpha = color.w * idMath::ClampFloat( 0.0f, 1.0f, minDist / AA_HALF_PIX );
		}
		int innerIdx[8];
		int outerIdx[8];
		for ( int i = 0; i < n; i++ ) {
			innerIdx[i] = AddVertex( pts[i] - miters[i] * innerInset, color, coreAlpha );
			outerIdx[i] = AddVertex( pts[i] + miters[i] * outerExpand, color, 0.0f );
		}
		for ( int i = 1; i < n - 1; i++ ) {
			AddTri( innerIdx[0], innerIdx[i], innerIdx[i + 1] );
		}
		for ( int i = 0; i < n; i++ ) {
			const int j = ( i + 1 ) % n;
			AddQuad( innerIdx[i], outerIdx[i], outerIdx[j], innerIdx[j] );
		}
	}

	// Continuous mitered open polyline ribbon (2..6 stations in output pixels)
	// with zero internal joint seams and smooth analytic AA on both edges and ends.
	void AppendStroke( const idVec2 *rawPts, int rawCount, float widthPix, const idVec4 &color ) {
		if ( rawCount < 2 || rawCount > 6 || widthPix <= 0.01f || color.w <= 0.001f ) {
			return;
		}
		idVec2 pts[6];
		int n = 0;
		for ( int i = 0; i < rawCount; i++ ) {
			if ( n == 0 || ( rawPts[i] - pts[n - 1] ).LengthSqr() > 1.0e-5f ) {
				pts[n++] = rawPts[i];
			}
		}
		if ( n < 2 ) {
			return;
		}
		idVec2 tangents[5];
		idVec2 normals[5];
		for ( int i = 0; i < n - 1; i++ ) {
			idVec2 t = pts[i + 1] - pts[i];
			if ( t.Normalize() <= 1.0e-6f ) {
				return;
			}
			tangents[i] = t;
			normals[i].Set( t.y, -t.x );
		}
		const float halfW = widthPix * 0.5f;
		float coreHalf, outerHalf, coreAlpha;
		if ( halfW >= AA_HALF_PIX ) {
			coreHalf = halfW - AA_HALF_PIX;
			outerHalf = halfW + AA_HALF_PIX;
			coreAlpha = color.w;
		} else {
			coreHalf = 0.0f;
			outerHalf = AA_HALF_PIX + halfW * 0.5f;
			coreAlpha = color.w * idMath::ClampFloat( 0.0f, 1.0f, halfW / AA_HALF_PIX );
		}
		int v[6][4];
		idVec2 miterAt[6];
		for ( int i = 0; i < n; i++ ) {
			idVec2 m;
			if ( i == 0 ) {
				m = normals[0];
			} else if ( i == n - 1 ) {
				m = normals[n - 2];
			} else {
				const float denom = 1.0f + normals[i - 1] * normals[i];
				m = denom > 0.25f ? ( normals[i - 1] + normals[i] ) / denom : normals[i];
				const float len = m.Length();
				if ( len > 2.0f ) {
					m *= ( 2.0f / len );
				}
			}
			miterAt[i] = m;
			v[i][0] = AddVertex( pts[i] - m * outerHalf, color, 0.0f );
			v[i][1] = AddVertex( pts[i] - m * coreHalf, color, coreAlpha );
			v[i][2] = AddVertex( pts[i] + m * coreHalf, color, coreAlpha );
			v[i][3] = AddVertex( pts[i] + m * outerHalf, color, 0.0f );
		}
		for ( int i = 0; i < n - 1; i++ ) {
			AddQuad( v[i][0], v[i][1], v[i + 1][1], v[i + 1][0] );
			AddQuad( v[i][1], v[i][2], v[i + 1][2], v[i + 1][1] );
			AddQuad( v[i][2], v[i][3], v[i + 1][3], v[i + 1][2] );
		}
		// Soft end caps (0.55 px feather along start/end tangents).
		const idVec2 startCap = pts[0] - tangents[0] * AA_HALF_PIX;
		const int sc0 = AddVertex( startCap - miterAt[0] * outerHalf, color, 0.0f );
		const int sc1 = AddVertex( startCap - miterAt[0] * coreHalf, color, 0.0f );
		const int sc2 = AddVertex( startCap + miterAt[0] * coreHalf, color, 0.0f );
		const int sc3 = AddVertex( startCap + miterAt[0] * outerHalf, color, 0.0f );
		AddQuad( sc0, sc1, v[0][1], v[0][0] );
		AddQuad( sc1, sc2, v[0][2], v[0][1] );
		AddQuad( sc2, sc3, v[0][3], v[0][2] );

		const idVec2 endCap = pts[n - 1] + tangents[n - 2] * AA_HALF_PIX;
		const int ec0 = AddVertex( endCap - miterAt[n - 1] * outerHalf, color, 0.0f );
		const int ec1 = AddVertex( endCap - miterAt[n - 1] * coreHalf, color, 0.0f );
		const int ec2 = AddVertex( endCap + miterAt[n - 1] * coreHalf, color, 0.0f );
		const int ec3 = AddVertex( endCap + miterAt[n - 1] * outerHalf, color, 0.0f );
		AddQuad( v[n - 1][0], v[n - 1][1], ec1, ec0 );
		AddQuad( v[n - 1][1], v[n - 1][2], ec2, ec1 );
		AddQuad( v[n - 1][2], v[n - 1][3], ec3, ec2 );
	}

	void Flush( const idMaterial *retainedSolid ) {
		if ( verts.Num() == 0 || indices.Num() == 0 || retainedSolid == NULL ) {
			verts.SetNum( 0, false );
			indices.SetNum( 0, false );
			return;
		}
		renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
		renderSystem->DrawStretchPic( verts.Ptr(), indices.Ptr(), verts.Num(), indices.Num(), retainedSolid, false );
		verts.SetNum( 0, false );
		indices.SetNum( 0, false );
	}
};

struct notice_t {
	idStr				text;
	idStr				label;		// a heading before the text (objectives)
	const idMaterial *	icon;
	int					start;
	int					life;
};

class idVRWristDisplay {
public:
	idVRWristDisplay() : guiPass( false ), bracketZoomScale( 1.0f ), lastWeapon( -1 ), weaponChanged( 0 ), lastTime( 0 ),
		dockLastMsec( 0 ), dockPrevBothVisible( false ), dockLogged( false ),
		showHit( false ), hitAlpha( 0.0f ),
		white( NULL ), retainedSolid( NULL ), healthIcon( NULL ), armorIcon( NULL ), infinityIcon( NULL ), flagIcon( NULL ),
		hudMode( NULL ), wristWidth( NULL ), damageCvar( NULL ), reducedFlashing( NULL ), reducedMotion( NULL ),
		uiAntialias( NULL ), vrDebug( NULL ) {
		bracketPanel.visible = false;
		bracketPanel.hasPlate = false;
		VRWrist_ResetDock( dockState );
	}

	bool						guiPass;

	void Prepare( const vrWristStatus_t &status, const vrFrameState_t &frame, const idVec3 &eyeOrigin, float trackingYaw,
			bool show, bool damageDirection );
	void PrepareBrackets( const vrInteractBrackets_t &brackets, float zoomScale );
	void DrawEye( const renderView_t &lens );
	void NotePickup( const char *text, const char *icon );
	void NoteObjective( const char *title, bool complete );
	bool Selected();

private:
	void Precache();
	void ResetState();
	bool UseAntialias() const;
	void LayoutWeapon( const vrWristStatus_t &status, const palette_t &palette, wristPanel_t &panel );
	void LayoutVitals( const vrWristStatus_t &status, const palette_t &palette, wristPanel_t &panel, bool &lowHealthOut, float &pulseOut );
	void Rect( wristPanel_t &panel, float x, float y, float w, float h, const idVec4 &color );
	void Icon( wristPanel_t &panel, const idMaterial *material, float x, float y, float w, float h, const idVec4 &color,
			const idVec4 &uv = idVec4( 0.0f, 0.0f, 1.0f, 1.0f ) );
	void Bar( wristPanel_t &panel, float x, float y, float w, float h, float fraction, const palette_t &palette, const idVec4 &fill );
	void Place( wristPanel_t &panel, const idVec3 &grip, const idMat3 &axis, float lift, const idVec3 &head, const idVec3 &headUp,
			float unitsPerMetre );
	void Notice( wristPanel_t &panel, const notice_t &notice, float y, const palette_t &palette, float alpha );
	void DrawPanel( const renderView_t &lens, const wristPanel_t &panel );
	void DrawHitArcs( const renderView_t &lens );

	wristPanel_t				panels[2];		// weapon hand, off hand
	wristPanel_t				bracketPanel;	// world-space interact brackets on a focused GUI surface
	float						bracketZoomScale;
	idWristText					text;
	notice_t					notices[2];		// the newest first
	int							lastWeapon;
	int							weaponChanged;
	int							lastTime;
	vrWristDockState_t			dockState;
	int							dockLastMsec;
	bool						dockPrevBothVisible;
	bool						dockLogged;
	aaMeshBuilder_t				aaBuilder;
	// the damage-direction arcs, in the head's frame
	bool						showHit;
	float						hitAlpha;
	float						hitAngle;		// round the ring from the top, clockwise as seen
	idVec3						headOrigin;
	idMat3						headAxis;
	float						hitDistance;
	const idMaterial *			white;
	const idMaterial *			retainedSolid;
	const idMaterial *			healthIcon;
	const idMaterial *			armorIcon;
	const idMaterial *			infinityIcon;
	const idMaterial *			flagIcon;
	idCVar *					hudMode;
	idCVar *					wristWidth;
	idCVar *					damageCvar;
	idCVar *					reducedFlashing;
	idCVar *					reducedMotion;
	idCVar *					uiAntialias;
	idCVar *					vrDebug;
};

idVRWristDisplay wristDisplay;

void idVRWristDisplay::ResetState() {
	for ( int i = 0; i < 2; i++ ) {
		notices[i].text.Clear();
		notices[i].label.Clear();
		notices[i].icon = NULL;
		notices[i].start = 0;
		notices[i].life = 0;
	}
	lastWeapon = -1;
	weaponChanged = 0;
	VRWrist_ResetDock( dockState );
	dockLastMsec = 0;
	dockPrevBothVisible = false;
	dockLogged = false;
}

bool idVRWristDisplay::UseAntialias() const {
	return retainedSolid != NULL && ( uiAntialias == NULL || uiAntialias->GetBool() );
}

void idVRWristDisplay::Precache() {
	// a level load purges declarations; a material pointer from before it
	// may name another one now
	if ( white == NULL || white != declManager->FindMaterial( "_white" ) ) {
		white = declManager->FindMaterial( "_white" );
		retainedSolid = declManager->FindMaterial( "_retainedSolid" );
		healthIcon = declManager->FindMaterial( "gfx/guis/hud/icons/item_health" );
		armorIcon = declManager->FindMaterial( "gfx/guis/hud/icons/item_armor" );
		infinityIcon = declManager->FindMaterial( "gfx/guis/hud/icons/icon_infinity" );
		flagIcon = declManager->FindMaterial( "gfx/guis/hud/ctf_flag" );
		const idMaterial *icons[] = { healthIcon, armorIcon, infinityIcon, flagIcon };
		for ( int i = 0; i < 4; i++ ) {
			if ( icons[i] != NULL ) {
				icons[i]->SetSort( SS_GUI );
			}
		}
		text.Reset();
		ResetState();
	}
	if ( hudMode == NULL ) {
		hudMode = cvarSystem->Find( "vr_hudMode" );
		wristWidth = cvarSystem->Find( "vr_wristWidth" );
		damageCvar = cvarSystem->Find( "ui_hudDamageDirection" );
		reducedFlashing = cvarSystem->Find( "ui_reducedFlashing" );
		reducedMotion = cvarSystem->Find( "ui_retainedReducedMotion" );
		uiAntialias = cvarSystem->Find( "ui_antialias" );
		vrDebug = cvarSystem->Find( "vr_debug" );
	}
}

bool idVRWristDisplay::Selected() {
	Precache();
	return hudMode != NULL && hudMode->GetInteger() == 1;
}

void idVRWristDisplay::NotePickup( const char *pickup, const char *icon ) {
	if ( pickup == NULL || !pickup[0] ) {
		return;
	}
	const int now = gameLocal.time;
	// the same item again while its line still shows only restarts it
	if ( notices[0].label.Length() == 0 && notices[0].text == pickup && now - notices[0].start < notices[0].life ) {
		notices[0].start = now;
		return;
	}
	notices[1] = notices[0];
	notices[0].text = pickup;
	notices[0].label.Clear();
	notices[0].icon = icon != NULL && icon[0] ? declManager->FindMaterial( icon, false ) : NULL;
	notices[0].start = now;
	notices[0].life = PICKUP_MSEC;
}

void idVRWristDisplay::NoteObjective( const char *title, bool complete ) {
	notices[1] = notices[0];
	notices[0].text = title != NULL ? title : "";
	notices[0].label = common->GetLocalizedString( complete ? "#str_233564" : "#str_233563" );
	notices[0].icon = NULL;
	notices[0].start = gameLocal.time;
	notices[0].life = OBJECTIVE_MSEC;
}

void idVRWristDisplay::Rect( wristPanel_t &panel, float x, float y, float w, float h, const idVec4 &color ) {
	if ( w <= 0.0f || h <= 0.0f || color.w <= 0.0f ) {
		return;
	}
	uiHudPrimitive_t item;
	item.points[0].Set( x, y );
	item.points[1].Set( x + w, y );
	item.points[2].Set( x + w, y + h );
	item.points[3].Set( x, y + h );
	item.uv.Set( 0.0f, 0.0f, 1.0f, 1.0f );
	item.color = color;
	item.material = white;
	item.glyph = false;
	panel.items.Append( item );
}

// A stock icon, or the window uv of it, fitted into a box by its own
// aspect, centred.
void idVRWristDisplay::Icon( wristPanel_t &panel, const idMaterial *material, float x, float y, float w, float h, const idVec4 &color,
		const idVec4 &uv ) {
	if ( material == NULL ) {
		return;
	}
	const float iw = static_cast<float>( Max( 1, material->GetImageWidth() ) ) * ( uv.z - uv.x );
	const float ih = static_cast<float>( Max( 1, material->GetImageHeight() ) ) * ( uv.w - uv.y );
	float dw = w, dh = w * ih / iw;
	if ( dh > h ) {
		dh = h;
		dw = h * iw / ih;
	}
	uiHudPrimitive_t item;
	const float left = x + ( w - dw ) * 0.5f, top = y + ( h - dh ) * 0.5f;
	item.points[0].Set( left, top );
	item.points[1].Set( left + dw, top );
	item.points[2].Set( left + dw, top + dh );
	item.points[3].Set( left, top + dh );
	item.uv = uv;
	item.color = color;
	item.material = material;
	item.glyph = false;
	panel.items.Append( item );
}

void idVRWristDisplay::Bar( wristPanel_t &panel, float x, float y, float w, float h, float fraction, const palette_t &palette,
		const idVec4 &fill ) {
	fraction = idMath::ClampFloat( 0.0f, 1.0f, fraction );
	Rect( panel, x, y, w, h, palette.track );
	Rect( panel, x, y, w * fraction, h, fill );
}

void idVRWristDisplay::LayoutWeapon( const vrWristStatus_t &status, const palette_t &palette, wristPanel_t &panel ) {
	panel.items.SetNum( 0, false );
	float y = PAD;
	const int now = gameLocal.time;
	const bool calm = reducedFlashing != NULL && reducedFlashing->GetBool();
	// the weapon's name for a moment after a change
	if ( weaponChanged && now - weaponChanged < WEAPON_NAME_MSEC && status.weaponName.Length() ) {
		const float fade = idMath::ClampFloat( 0.0f, 1.0f, ( WEAPON_NAME_MSEC - ( now - weaponChanged ) ) / static_cast<float>( NOTICE_FADE_MSEC ) );
		text.Draw( panel.items, status.weaponName.c_str(), PAD, y + 13.0f, 13.0f, 0, WithAlpha( palette.readout, fade ), PANEL_WIDTH - 2.0f * PAD );
		y += 20.0f;
	}
	const float top = y;
	// the stock gun pictures (gun_*, 256x64, The Awakening's too) draw the gun
	// right-aligned between a ninth and 0.91 of their width: the window holds
	// the longest, the shotgun, and the rest stand at its right
	Icon( panel, status.weaponIcon, PAD, top + 8.0f, 94.0f, 40.0f, WithAlpha( palette.readout, 0.85f ), GUN_ICON_UV );

	const float right = PANEL_WIDTH - PAD;
	const vrWristAmmo_t ammo = VRWrist_Ammo( status.infinite, status.usesClip, status.clip, status.clipSize, status.total, status.maxAmmo );
	const idVec4 figure = ammo.tone == VR_WRIST_TONE_LOW ? palette.low : ( ammo.tone == VR_WRIST_TONE_WARN ? palette.warn : palette.readout );
	if ( status.infinite ) {
		Icon( panel, infinityIcon, 112.0f, top + 8.0f, 80.0f, 44.0f, palette.readout );
	} else if ( status.usesClip ) {
		text.Draw( panel.items, va( "%d", Max( 0, status.clip ) ), right, top + 38.0f, 36.0f, 2, figure, 88.0f );
		text.Draw( panel.items, va( "%d", Max( 0, status.reserve ) ), right, top + 60.0f, 15.0f, 2, palette.readout, 88.0f );
	} else {
		text.Draw( panel.items, va( "%d", Max( 0, status.total ) ), right, top + 44.0f, 36.0f, 2, figure, 88.0f );
	}
	y = top + 66.0f;
	Bar( panel, PAD, y, PANEL_WIDTH - 2.0f * PAD, 6.0f, ammo.fill, palette,
		ammo.tone == VR_WRIST_TONE_NORMAL ? palette.fill : WithAlpha( figure, 0.85f ) );
	y += 6.0f;
	if ( ammo.label != VR_WRIST_LABEL_NONE ) {
		// RELOAD or NO AMMO, pulsing at 2 Hz (steady under reduced flashing)
		const float pulse = calm ? 0.9f : ( 0.65f + 0.35f * idMath::Cos( MS2SEC( now ) * idMath::TWO_PI * 2.0f ) );
		const bool none = ammo.label == VR_WRIST_LABEL_NO_AMMO;
		text.Draw( panel.items, common->GetLocalizedString( none ? "#str_233566" : "#str_233565" ), PANEL_WIDTH * 0.5f, y + 19.0f, 14.0f, 1,
			WithAlpha( none ? palette.low : palette.warn, pulse ), PANEL_WIDTH - 2.0f * PAD );
		y += 22.0f;
	}
	panel.height = y + PAD;
}

void idVRWristDisplay::Notice( wristPanel_t &panel, const notice_t &notice, float y, const palette_t &palette, float alpha ) {
	float x = PAD;
	if ( notice.icon != NULL ) {
		Icon( panel, notice.icon, x, y, 22.0f, 18.0f, WithAlpha( palette.icon, alpha ) );
		x += 26.0f;
	}
	if ( notice.label.Length() ) {
		text.Draw( panel.items, notice.label.c_str(), x, y + 12.0f, 11.0f, 0, WithAlpha( palette.warn, alpha ), PANEL_WIDTH - PAD - x );
		y += 16.0f;
	}
	text.Draw( panel.items, notice.text.c_str(), x, y + 14.0f, 12.0f, 0, WithAlpha( palette.readout, alpha ), PANEL_WIDTH - PAD - x );
}

void idVRWristDisplay::LayoutVitals( const vrWristStatus_t &status, const palette_t &palette, wristPanel_t &panel,
		bool &lowHealthOut, float &pulseOut ) {
	panel.items.SetNum( 0, false );
	const int now = gameLocal.time;
	const bool calm = reducedFlashing != NULL && reducedFlashing->GetBool();
	const float half = ( PANEL_WIDTH - 3.0f * PAD ) * 0.5f;
	const float top = PAD;
	// health, low under a quarter of its maximum: red, pulsing at 2 Hz (steady under reduced flashing)
	const bool low = VRWrist_LowHealth( status.health, status.maxHealth );
	const float pulse = calm ? 0.6f : ( 0.5f + 0.5f * idMath::Cos( MS2SEC( now ) * idMath::TWO_PI * 2.0f ) );
	lowHealthOut = low;
	pulseOut = pulse;
	const idVec4 healthColor = low ? palette.low : palette.readout;
	const idVec4 healthIcon_ = low ? palette.low : palette.icon;
	Icon( panel, healthIcon, PAD, top + 3.0f, 30.0f, 30.0f, healthIcon_ );
	text.Draw( panel.items, va( "%d", Max( 0, status.health ) ), PAD + 34.0f, top + 34.0f, 30.0f, 0, healthColor, half - 34.0f );
	Bar( panel, PAD, top + 42.0f, half, 6.0f, static_cast<float>( status.health ) / Max( 1, status.maxHealth ), palette,
		low ? palette.low : palette.fill );
	// armor
	const float ax = PAD * 2.0f + half;
	Icon( panel, armorIcon, ax, top + 3.0f, 30.0f, 30.0f, palette.icon );
	text.Draw( panel.items, va( "%d", Max( 0, status.armor ) ), ax + 34.0f, top + 34.0f, 30.0f, 0, palette.readout, half - 34.0f );
	Bar( panel, ax, top + 42.0f, half, 6.0f, static_cast<float>( status.armor ) / Max( 1, status.maxArmor ), palette, palette.fill );
	float y = top + 54.0f;

	// air under water
	if ( status.air < 100 ) {
		y += 4.0f;
		const idVec4 color = status.air <= 25 ? palette.low : palette.readout;
		text.Draw( panel.items, common->GetLocalizedString( "#str_231326" ), PAD, y + 12.0f, 11.0f, 0, color, 46.0f );
		Bar( panel, PAD + 52.0f, y + 4.0f, PANEL_WIDTH - 2.0f * PAD - 52.0f, 6.0f, status.air / 100.0f, palette,
			status.air <= 25 ? palette.low : palette.fill );
		y += 16.0f;
	}
	// a boss's health
	if ( status.boss >= 0.0f ) {
		y += 4.0f;
		text.Draw( panel.items, common->GetLocalizedString( "#str_233567" ), PAD, y + 12.0f, 11.0f, 0, palette.warn, 46.0f );
		Bar( panel, PAD + 52.0f, y + 4.0f, PANEL_WIDTH - 2.0f * PAD - 52.0f, 6.0f, status.boss, palette, WithAlpha( palette.low, 0.85f ) );
		y += 16.0f;
	}
	// powerups and a carried flag
	if ( status.powerups > 0 || status.flag ) {
		y += 4.0f;
		float x = PAD;
		if ( status.flag ) {
			Icon( panel, flagIcon, x, y, 22.0f, 20.0f, WithAlpha( palette.warn, 0.6f + 0.4f * pulse ) );
			x += 28.0f;
		}
		for ( int i = 0; i < status.powerups && i < VR_WRIST_MAX_POWERUPS; i++ ) {
			const char *seconds = status.powerupSeconds[i] >= 0 ? va( "%d", status.powerupSeconds[i] ) : NULL;
			const float secondsWidth = seconds != NULL ? text.Width( seconds, 12.0f ) + 6.0f : 0.0f;
			const float itemWidth = 22.0f + secondsWidth;
			if ( x > PAD && x + itemWidth > PANEL_WIDTH - PAD ) {
				x = PAD;
				y += 22.0f;
			}
			Icon( panel, status.powerupIcon[i], x, y, 20.0f, 20.0f, colorWhite );
			x += 22.0f;
			if ( seconds != NULL ) {
				text.Draw( panel.items, seconds, x, y + 15.0f, 12.0f, 0, palette.readout );
				x += secondsWidth;
			}
			x += 4.0f;
		}
		y += 22.0f;
	}
	// the newest notices, the newest nearest the figures
	for ( int i = 0; i < 2; i++ ) {
		const notice_t &notice = notices[i];
		const int age = now - notice.start;
		if ( notice.text.Length() == 0 || age < 0 || age >= notice.life ) {
			continue;
		}
		const float alpha = idMath::ClampFloat( 0.0f, 1.0f, ( notice.life - age ) / static_cast<float>( NOTICE_FADE_MSEC ) );
		y += 4.0f;
		Notice( panel, notice, y, palette, alpha );
		y += notice.label.Length() ? 36.0f : 20.0f;
	}
	panel.height = y + PAD;
}

// The panel at a wrist: back from the grip along the controller, off it by
// lift, square to the line from the head and upright as the head is held, so
// it reads level wherever it is in view and however the wrist turns.
void idVRWristDisplay::Place( wristPanel_t &panel, const idVec3 &grip, const idMat3 &axis, float lift, const idVec3 &head,
		const idVec3 &headUp, float unitsPerMetre ) {
	panel.centre = grip - axis[0] * ( WRIST_BACK * unitsPerMetre ) + idVec3( 0.0f, 0.0f, lift * unitsPerMetre );
	idVec3 forward = panel.centre - head;
	const float distance = forward.Normalize();
	if ( !( distance >= 1.0e-4f ) ) {
		panel.alpha = 0.0f;
		return;
	}
	idVec3 up = headUp - forward * ( headUp * forward );
	if ( up.Normalize() < 1.0e-3f ) {
		up = idVec3( 0.0f, 0.0f, 1.0f ) - forward * forward.z;
		if ( up.Normalize() < 1.0e-3f ) {
			up = idVec3( 1.0f, 0.0f, 0.0f ) - forward * forward.x;
			up.Normalize();
		}
	}
	idVec3 right = forward.Cross( up );
	right.Normalize();
	up = right.Cross( forward );
	up.Normalize();
	const float width = idMath::ClampFloat( 0.06f, 0.2f, wristWidth != NULL ? wristWidth->GetFloat() : 0.11f );
	const float scale = width * unitsPerMetre / PANEL_WIDTH;
	panel.right = right * scale;
	panel.up = up * scale;
	const float metres = distance / Max( 1.0f, unitsPerMetre );
	panel.alpha = VRWrist_NearFade( metres );
}

void idVRWristDisplay::Prepare( const vrWristStatus_t &status, const vrFrameState_t &frame, const idVec3 &eyeOrigin, float trackingYaw,
		bool show, bool damageDirection ) {
	Precache();
	const int now = gameLocal.time;
	// a new level, or a load, starts its clock again
	if ( now < lastTime ) {
		ResetState();
	}
	lastTime = now;

	panels[0].visible = panels[1].visible = false;
	showHit = false;
	if ( !frame.head.valid ) {
		return;
	}
	const idVec3 correction = VR_HeadOffsetCorrection( frame );
	vrPose_t head = frame.head;
	head.origin += correction;
	VR_PoseToWorld( head, eyeOrigin, trackingYaw, headOrigin, headAxis );
	const float unitsPerMetre = frame.unitsPerMetre > 0.0f ? frame.unitsPerMetre : 40.0f;

	// the damage direction round the line of sight
	if ( damageDirection && status.valid && status.hitTime != 0 && ( damageCvar == NULL || damageCvar->GetBool() ) ) {
		const int age = now - status.hitTime;
		if ( age >= 0 && age < HIT_MSEC ) {
			// toward whoever hit: against the hit's travel, in the head's frame
			const idVec3 toward = -status.hitDirection;
			const float ahead = toward * headAxis[0];
			const float left = toward * headAxis[1];
			if ( idMath::Fabs( ahead ) + idMath::Fabs( left ) > 1.0e-4f ) {
				showHit = true;
				hitAngle = VRWrist_HitAngle( ahead, left );
				hitAlpha = VRWrist_HitAlpha( age, HIT_MSEC, reducedFlashing != NULL && reducedFlashing->GetBool() );
				hitDistance = HIT_DISTANCE * unitsPerMetre;
			}
		}
	}

	if ( !status.valid ) {
		lastWeapon = -1;
		weaponChanged = 0;
		return;
	}
	if ( !show ) {
		return;
	}
	if ( status.hasWeapon && status.weaponIndex != lastWeapon ) {
		// the first weapon of a life shows no name: nothing changed
		weaponChanged = lastWeapon >= 0 ? now : 0;
		lastWeapon = status.weaponIndex;
	}

	const palette_t &palette = status.strogg ? stroggPalette : marinePalette;
	const int weaponHand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const int offHand = weaponHand == VR_HAND_LEFT ? VR_HAND_RIGHT : VR_HAND_LEFT;
	bool lowHealth = false;
	float healthPulse = 0.0f;
	float naturalOffAlpha = 0.0f;
	for ( int side = 0; side < 2; side++ ) {
		wristPanel_t &panel = panels[side];
		panel.hasPlate = false;
		panel.plateChamfer = CHAMFER;
		panel.dockSeamStrength = 0.0f;
		panel.dockSeamColor = vec4_zero;
		const int hand = side == 0 ? weaponHand : offHand;
		const vrPose_t &tracked = frame.grip[hand].valid ? frame.grip[hand] : frame.aim[hand];
		if ( !tracked.valid || !frame.aim[hand].valid ) {
			continue;
		}
		if ( side == 0 && !status.hasWeapon ) {
			continue;
		}
		vrPose_t aim = frame.aim[hand];
		aim.origin += correction;
		vrPose_t grip = tracked;
		grip.origin += correction;
		idVec3 aimOrigin, gripOrigin;
		idMat3 aimAxis, gripAxis;
		VR_PoseToWorld( aim, eyeOrigin, trackingYaw, aimOrigin, aimAxis );
		VR_PoseToWorld( grip, eyeOrigin, trackingYaw, gripOrigin, gripAxis );
		Place( panel, gripOrigin, aimAxis, side == 0 ? WEAPON_WRIST_LIFT : OFF_WRIST_LIFT, headOrigin, headAxis[2], unitsPerMetre );
		// the off hand on a rifle foregrip puts its wrist under the line of fire
		if ( side == 1 && frame.twoHanded ) {
			panel.alpha *= HOLDING_DIM;
		}
		if ( side == 1 ) {
			naturalOffAlpha = panel.alpha;
		}
		if ( panel.alpha <= 0.01f ) {
			continue;
		}
		if ( side == 0 ) {
			LayoutWeapon( status, palette, panel );
		} else {
			LayoutVitals( status, palette, panel, lowHealth, healthPulse );
		}
		panel.visible = panel.items.Num() > 0;
	}

	// Magnetic docking: when both wrist panels come close enough to crowd or
	// overlap (such as cupping the Blaster's pistol grip or bringing both wrists
	// together), glide the vitals block up onto the top rail of the ammo block
	// in its exact plane with a smooth damped-spring motion.
	const bool bothVisible = panels[0].visible && panels[1].visible;
	const float panelWidthM = idMath::ClampFloat( 0.06f, 0.2f, wristWidth != NULL ? wristWidth->GetFloat() : 0.11f );
	bool targetDocked = false;
	if ( bothVisible ) {
		const float invUnitsPerM = 1.0f / Max( 1.0f, unitsPerMetre );
		const idVec3 delta = panels[1].centre - panels[0].centre;
		const float distM = delta.Length() * invUnitsPerM;
		idVec3 wRight = panels[0].right;
		idVec3 wUp = panels[0].up;
		const float scaleUnitsPerPanel = wRight.Normalize();
		wUp.Normalize();
		idVec3 wForward = wUp.Cross( wRight );
		wForward.Normalize();
		const float viewHorizM = ( delta * wRight ) * invUnitsPerM;
		const float viewVertM = ( delta * wUp ) * invUnitsPerM;
		const float viewDepthM = ( delta * wForward ) * invUnitsPerM;
		const float combinedHeightM = ( panels[0].height + panels[1].height ) * scaleUnitsPerPanel * invUnitsPerM;
		const bool pistolTwoHanded = frame.twoHanded && status.pistolGrip;
		targetDocked = VRWrist_ShouldDock( true, dockState.docked, pistolTwoHanded,
			distM, viewHorizM, viewVertM, viewDepthM, panelWidthM, combinedHeightM );
	}
	const int realNow = Sys_Milliseconds();
	const int realElapsed = dockLastMsec > 0 ? ( realNow - dockLastMsec ) : -1;
	dockLastMsec = realNow;
	const bool calmMotion = reducedMotion != NULL && reducedMotion->GetBool();
	const bool calmFlash = reducedFlashing != NULL && reducedFlashing->GetBool();
	if ( !bothVisible ) {
		VRWrist_ResetDock( dockState );
		dockPrevBothVisible = false;
	} else if ( !dockPrevBothVisible || realElapsed < 0 || realElapsed > 250 ) {
		// First visible frame after pause/load/occlusion: seat cleanly without flying in from stale coordinates.
		VRWrist_ResetDock( dockState );
		dockState.docked = targetDocked;
		dockState.pos = targetDocked ? 1.0f : 0.0f;
		dockPrevBothVisible = true;
	} else {
		VRWrist_StepDock( dockState, targetDocked, static_cast<float>( realElapsed ) * 0.001f, calmMotion, calmFlash );
		dockPrevBothVisible = true;
	}
	if ( vrDebug != NULL && vrDebug->GetInteger() >= 1 && dockState.docked != dockLogged ) {
		dockLogged = dockState.docked;
		common->Printf( "VR wrist HUD: %s\n", dockLogged ? "docked above weapon display" : "undocked to off-hand wrist" );
	}

	const float dockClamped = idMath::ClampFloat( 0.0f, 1.0f, dockState.pos );
	if ( bothVisible && dockState.pos > 0.0005f ) {
		const idVec3 dockedCentre = panels[0].centre + panels[0].up * ( ( panels[0].height + panels[1].height ) * 0.5f + DOCK_GAP );
		const idVec3 arcOffset = panels[0].up * ( DOCK_ARC_LIFT * dockState.arc );
		// Allow subtle spring settle pos (up to 1.03) along centre while clamping orientation and style.
		panels[1].centre = panels[1].centre + ( dockedCentre - panels[1].centre ) * dockState.pos + arcOffset;

		// Smoothly align the vitals plate plane with the weapon-hand plate, re-orthonormalized so it never skews mid-flight.
		idVec3 natRight = panels[1].right;
		idVec3 natUp = panels[1].up;
		const float scale = natRight.Normalize();
		natUp.Normalize();
		idVec3 dstRight = panels[0].right;
		idVec3 dstUp = panels[0].up;
		dstRight.Normalize();
		dstUp.Normalize();
		idVec3 blendedUp = natUp + ( dstUp - natUp ) * dockClamped;
		if ( blendedUp.Normalize() < 1.0e-4f ) {
			blendedUp = dstUp;
		}
		idVec3 blendedRight = natRight + ( dstRight - natRight ) * dockClamped;
		blendedRight -= blendedUp * ( blendedRight * blendedUp );
		if ( blendedRight.Normalize() < 1.0e-4f ) {
			blendedRight = dstRight;
		}
		panels[1].right = blendedRight * scale;
		panels[1].up = blendedUp * scale;
		// Docked above the ammo block, the vitals stay bright and crisp rather than foregrip-dimmed.
		panels[1].alpha = naturalOffAlpha + ( panels[0].alpha - naturalOffAlpha ) * dockClamped;
	}

	// Configure backing plates & unified docked styling after heights and docking blend settle.
	if ( panels[0].visible ) {
		panels[0].hasPlate = true;
		// Morph the bottom ammo block's top-left chamfer cleanly to 0 as vitals clips onto its top rail.
		panels[0].plateChamfer = CHAMFER * ( 1.0f - dockClamped );
		panels[0].plateColor = palette.plate;
		panels[0].rimColor = WithAlpha( palette.icon, 0.5f );
		panels[0].dockSeamStrength = dockClamped;
		if ( dockState.seamFlash > 0.005f ) {
			panels[0].dockSeamColor = WithAlpha( palette.readout, 0.85f * dockState.seamFlash );
		} else {
			panels[0].dockSeamColor = vec4_zero;
		}
	}
	if ( panels[1].visible ) {
		panels[1].hasPlate = true;
		panels[1].plateChamfer = CHAMFER;
		idVec4 plate = palette.plate;
		idVec4 rim = WithAlpha( palette.icon, 0.5f );
		if ( lowHealth ) {
			plate.x = 0.35f * healthPulse;
			rim = WithAlpha( palette.low, 0.4f + 0.6f * healthPulse );
		}
		panels[1].plateColor = plate;
		panels[1].rimColor = rim;
	}
}

void idVRWristDisplay::PrepareBrackets( const vrInteractBrackets_t &brackets, float zoomScale ) {
	bracketPanel.items.SetNum( 0, false );
	bracketPanel.visible = false;
	bracketZoomScale = ( zoomScale > 0.01f && zoomScale < 1.0f ) ? zoomScale : 1.0f;
	if ( !brackets.valid || brackets.alpha <= 0.01f || !( brackets.width > 0.5f ) || !( brackets.height > 0.5f ) ) {
		return;
	}
	Precache();
	if ( white == NULL ) {
		return;
	}
	const float pad = idMath::ClampFloat( 0.8f, 2.5f, Min( brackets.width, brackets.height ) * 0.06f );
	const float totalW = brackets.width + pad * 2.0f;
	const float totalH = brackets.height + pad * 2.0f;
	const float unitScale = totalW / PANEL_WIDTH;
	const float boxH = totalH / unitScale;
	const float cap = idMath::ClampFloat( 10.0f, 22.0f, boxH * 0.14f );
	const float labelSpace = cap * 1.7f;
	const float thickness = idMath::ClampFloat( 2.8f, 5.5f, Min( PANEL_WIDTH, boxH ) * 0.025f );
	const float prong = idMath::ClampFloat( 10.0f, 24.0f, Min( PANEL_WIDTH, boxH ) * 0.11f );
	// Match stock hud.gui Marine bracket green (0.686, 0.870, 0.564) and Strogg amber
	const idVec4 color = brackets.strogg ? idVec4( 1.0f, 0.65f, 0.15f, 1.0f ) : idVec4( 0.686f, 0.870f, 0.564f, 1.0f );
	const idVec4 backing( 0.0f, 0.0f, 0.0f, 0.55f );

	bracketPanel.height = labelSpace + boxH;
	bracketPanel.alpha = idMath::ClampFloat( 0.0f, 1.0f, brackets.alpha );
	bracketPanel.right = brackets.right * unitScale;
	bracketPanel.up = brackets.up * unitScale;
	bracketPanel.centre = brackets.centre + brackets.up * ( labelSpace * 0.5f * unitScale );
	bracketPanel.hasPlate = false;
	bracketPanel.dockSeamStrength = 0.0f;
	bracketPanel.dockSeamColor = vec4_zero;

	// Left bracket '['
	Rect( bracketPanel, 0.0f, labelSpace, thickness, boxH, color );
	Rect( bracketPanel, thickness, labelSpace, prong, thickness, color );
	Rect( bracketPanel, thickness, labelSpace + boxH - thickness, prong, thickness, color );
	// Right bracket ']'
	Rect( bracketPanel, PANEL_WIDTH - thickness, labelSpace, thickness, boxH, color );
	Rect( bracketPanel, PANEL_WIDTH - thickness - prong, labelSpace, prong, thickness, color );
	Rect( bracketPanel, PANEL_WIDTH - thickness - prong, labelSpace + boxH - thickness, prong, thickness, color );

	const char *label = common->GetLocalizedString( "#str_200277" );
	if ( label != NULL && label[0] != '\0' ) {
		const float maxLabelW = PANEL_WIDTH * 1.4f;
		const float textW = Min( maxLabelW, text.Width( label, cap ) );
		if ( textW > 1.0f ) {
			Rect( bracketPanel, PANEL_WIDTH * 0.5f - textW * 0.5f - 6.0f, labelSpace - cap * 1.35f, textW + 12.0f, cap * 1.35f, backing );
		}
		text.Draw( bracketPanel.items, label, PANEL_WIDTH * 0.5f, labelSpace - cap * 0.25f, cap, 1, color, maxLabelW );
	}
	bracketPanel.visible = bracketPanel.items.Num() > 0;
}

// Draws a triangle in the order the 2D pass keeps: clockwise on the canvas,
// whose y runs down (counter-clockwise in the eye's tangent space).
void DrawKeptTri( const idVec2 &a, const idVec2 &b, const idVec2 &c, const idVec2 &ta, const idVec2 &tb, const idVec2 &tc,
		const idMaterial *material ) {
	const float cross = ( b.x - a.x ) * ( c.y - a.y ) - ( b.y - a.y ) * ( c.x - a.x );
	if ( cross > 0.0f ) {
		renderSystem->DrawStretchTri( a, c, b, ta, tc, tb, material );
	} else {
		renderSystem->DrawStretchTri( a, b, c, ta, tb, tc, material );
	}
}

bool EyePoint( const renderView_t &lens, const idVec3 &point, idVec2 &canvas ) {
	const vrEyeTangent_t tangent = VR_EyeTangent( lens, point );
	if ( !tangent.inFront ) {
		return false;
	}
	canvas = VR_EyeCanvasPoint( lens, tangent.x, tangent.y );
	return true;
}

void idVRWristDisplay::DrawPanel( const renderView_t &lens, const wristPanel_t &panel ) {
	const float spanX = lens.fovTanRight - lens.fovTanLeft;
	const float spanY = lens.fovTanUp - lens.fovTanDown;
	if ( !( spanX > 1.0e-5f ) || !( spanY > 1.0e-5f ) ) {
		return;
	}
	const float pixelW = static_cast<float>( Max( 1, renderSystem->GetScreenWidth() ) );
	const float pixelH = static_cast<float>( Max( 1, renderSystem->GetScreenHeight() ) );
	const float toPixX = pixelW / static_cast<float>( SCREEN_WIDTH );
	const float toPixY = pixelH / static_cast<float>( SCREEN_HEIGHT );
	const float invSpanX = SCREEN_WIDTH / spanX;
	const float invSpanY = SCREEN_HEIGHT / spanY;
	auto project = [&]( const idVec3 &point, idVec2 &canvas ) -> bool {
		const idVec3 delta = point - lens.vieworg;
		const float depth = delta * lens.viewaxis[0];
		if ( depth <= 1.0e-3f ) {
			return false;
		}
		const float invDepth = 1.0f / depth;
		const float tx = -( delta * lens.viewaxis[1] ) * invDepth;
		const float ty = ( delta * lens.viewaxis[2] ) * invDepth;
		canvas.x = ( tx - lens.fovTanLeft ) * invSpanX;
		canvas.y = ( lens.fovTanUp - ty ) * invSpanY;
		return true;
	};
	const idVec3 origin = panel.centre - panel.right * ( PANEL_WIDTH * 0.5f ) + panel.up * ( panel.height * 0.5f );
	auto projectPanel = [&]( float px, float py, idVec2 &canvas ) -> bool {
		return project( origin + panel.right * px - panel.up * py, canvas );
	};
	auto projectPanelPix = [&]( float px, float py, idVec2 &pix ) -> bool {
		idVec2 c;
		if ( !projectPanel( px, py, c ) ) {
			return false;
		}
		pix.Set( c.x * toPixX, c.y * toPixY );
		return true;
	};
	const idVec3 corners[4] = {
		origin,
		origin + panel.right * PANEL_WIDTH,
		origin + panel.right * PANEL_WIDTH - panel.up * panel.height,
		origin - panel.up * panel.height
	};
	int inFrontCount = 0;
	float minX = idMath::INFINITY, maxX = -idMath::INFINITY;
	float minY = idMath::INFINITY, maxY = -idMath::INFINITY;
	for ( int c = 0; c < 4; c++ ) {
		idVec2 pt;
		if ( project( corners[c], pt ) ) {
			inFrontCount++;
			minX = Min( minX, pt.x );
			maxX = Max( maxX, pt.x );
			minY = Min( minY, pt.y );
			maxY = Max( maxY, pt.y );
		}
	}
	if ( inFrontCount == 0 || ( inFrontCount == 4 && ( maxX < 0.0f || minX > SCREEN_WIDTH || maxY < 0.0f || minY > SCREEN_HEIGHT ) ) ) {
		return;
	}

	const bool useAA = UseAntialias();
	if ( useAA ) {
		aaBuilder.Begin( pixelW, pixelH );
	}

	// Seamless 5-gon (or 4-gon when bottom docked chamfer closes to 0) backing plate
	// plus continuous mitered border rim and magnetic dock coupler accents.
	if ( panel.hasPlate && panel.alpha > 0.0f ) {
		const float w = PANEL_WIDTH;
		const float h = panel.height;
		const float c = idMath::ClampFloat( 0.0f, CHAMFER, panel.plateChamfer );
		const bool chamfered = c > 0.25f;
		const idVec4 plateCol = WithAlpha( panel.plateColor, panel.alpha );
		const idVec4 rimCol = WithAlpha( panel.rimColor, panel.alpha );

		idVec2 platePix[5];
		int plateCount = 0;
		bool plateOk = false;
		if ( chamfered ) {
			plateCount = 5;
			plateOk = projectPanelPix( c, 0.0f, platePix[0] )
				&& projectPanelPix( w, 0.0f, platePix[1] )
				&& projectPanelPix( w, h, platePix[2] )
				&& projectPanelPix( 0.0f, h, platePix[3] )
				&& projectPanelPix( 0.0f, c, platePix[4] );
		} else {
			plateCount = 4;
			plateOk = projectPanelPix( 0.0f, 0.0f, platePix[0] )
				&& projectPanelPix( w, 0.0f, platePix[1] )
				&& projectPanelPix( w, h, platePix[2] )
				&& projectPanelPix( 0.0f, h, platePix[3] );
		}
		if ( plateOk ) {
			if ( useAA ) {
				aaBuilder.AppendPolygon( platePix, plateCount, plateCol );
			} else {
				const float toCanX = static_cast<float>( SCREEN_WIDTH ) / pixelW;
				const float toCanY = static_cast<float>( SCREEN_HEIGHT ) / pixelH;
				idVec2 plateCan[5];
				for ( int i = 0; i < plateCount; i++ ) {
					plateCan[i].Set( platePix[i].x * toCanX, platePix[i].y * toCanY );
				}
				renderSystem->SetColor4( plateCol.x, plateCol.y, plateCol.z, plateCol.w );
				for ( int i = 1; i < plateCount - 1; i++ ) {
					DrawKeptTri( plateCan[0], plateCan[i], plateCan[i + 1], vec2_origin, vec2_origin, vec2_origin, white );
				}
			}
		}

		// Continuous mitered border rim along left -> 45-degree chamfer -> top edge.
		const float halfT = RIM_WIDTH * 0.5f;
		const float miterOff = halfT * 0.41421356f;	// halfT * (sqrt(2) - 1)
		idVec2 rimPix[4];
		int rimCount = 0;
		bool rimOk = false;
		if ( chamfered ) {
			rimCount = 4;
			rimOk = projectPanelPix( halfT, h, rimPix[0] )
				&& projectPanelPix( halfT, c + miterOff, rimPix[1] )
				&& projectPanelPix( c + miterOff, halfT, rimPix[2] )
				&& projectPanelPix( w, halfT, rimPix[3] );
		} else {
			rimCount = 3;
			rimOk = projectPanelPix( halfT, h, rimPix[0] )
				&& projectPanelPix( halfT, halfT, rimPix[1] )
				&& projectPanelPix( w, halfT, rimPix[2] );
		}
		// Estimate exact pixel thickness of RIM_WIDTH on this eye target.
		idVec2 p0, p1;
		float rimWidthPix = 1.5f;
		if ( projectPanelPix( 0.0f, 0.0f, p0 ) && projectPanelPix( RIM_WIDTH, 0.0f, p1 ) ) {
			rimWidthPix = Max( 0.75f, ( p1 - p0 ).Length() );
		}
		if ( rimOk ) {
			if ( useAA ) {
				aaBuilder.AppendStroke( rimPix, rimCount, rimWidthPix, rimCol );
			} else {
				const float toCanX = static_cast<float>( SCREEN_WIDTH ) / pixelW;
				const float toCanY = static_cast<float>( SCREEN_HEIGHT ) / pixelH;
				renderSystem->SetColor4( rimCol.x, rimCol.y, rimCol.z, rimCol.w );
				const float hw = rimWidthPix * 0.5f;
				for ( int s = 0; s < rimCount - 1; s++ ) {
					idVec2 d = rimPix[s + 1] - rimPix[s];
					if ( d.Normalize() <= 1.0e-5f ) {
						continue;
					}
					const idVec2 n( d.y * hw, -d.x * hw );
					const idVec2 a( ( rimPix[s].x - n.x ) * toCanX, ( rimPix[s].y - n.y ) * toCanY );
					const idVec2 b( ( rimPix[s].x + n.x ) * toCanX, ( rimPix[s].y + n.y ) * toCanY );
					const idVec2 c2( ( rimPix[s + 1].x + n.x ) * toCanX, ( rimPix[s + 1].y + n.y ) * toCanY );
					const idVec2 d2( ( rimPix[s + 1].x - n.x ) * toCanX, ( rimPix[s + 1].y - n.y ) * toCanY );
					DrawKeptTri( a, b, c2, vec2_origin, vec2_origin, vec2_origin, white );
					DrawKeptTri( a, c2, d2, vec2_origin, vec2_origin, vec2_origin, white );
				}
			}
		}

		// Continuous left-edge magnetic coupler bridging the 4-unit gap so the top
		// and bottom blocks share one unbroken leading border, plus a brief luminous
		// gleam along the horizontal seam right as the modules lock.
		if ( panel.dockSeamStrength > 0.05f ) {
			const float couplerAlpha = panel.dockSeamStrength * panel.dockSeamStrength;
			const idVec4 couplerCol = WithAlpha( panel.rimColor, panel.alpha * couplerAlpha );
			const float tickGap = DOCK_GAP;
			idVec2 couplerPix[2];
			if ( projectPanelPix( halfT, -tickGap, couplerPix[0] )
					&& projectPanelPix( halfT, halfT, couplerPix[1] ) ) {
				if ( useAA ) {
					aaBuilder.AppendStroke( couplerPix, 2, rimWidthPix, couplerCol );
				} else {
					const float toCanX = static_cast<float>( SCREEN_WIDTH ) / pixelW;
					const float toCanY = static_cast<float>( SCREEN_HEIGHT ) / pixelH;
					const float hw = rimWidthPix * 0.5f;
					idVec2 d = couplerPix[1] - couplerPix[0];
					if ( d.Normalize() > 1.0e-5f ) {
						const idVec2 n( d.y * hw, -d.x * hw );
						const idVec2 a( ( couplerPix[0].x - n.x ) * toCanX, ( couplerPix[0].y - n.y ) * toCanY );
						const idVec2 b( ( couplerPix[0].x + n.x ) * toCanX, ( couplerPix[0].y + n.y ) * toCanY );
						const idVec2 c2( ( couplerPix[1].x + n.x ) * toCanX, ( couplerPix[1].y + n.y ) * toCanY );
						const idVec2 d2( ( couplerPix[1].x - n.x ) * toCanX, ( couplerPix[1].y - n.y ) * toCanY );
						renderSystem->SetColor4( couplerCol.x, couplerCol.y, couplerCol.z, couplerCol.w );
						DrawKeptTri( a, b, c2, vec2_origin, vec2_origin, vec2_origin, white );
						DrawKeptTri( a, c2, d2, vec2_origin, vec2_origin, vec2_origin, white );
					}
				}
			}
			if ( panel.dockSeamColor.w > 0.005f ) {
				const idVec4 gleamCol = WithAlpha( panel.dockSeamColor, panel.alpha );
				idVec2 gleamPix[2];
				if ( projectPanelPix( halfT, -tickGap * 0.5f, gleamPix[0] )
						&& projectPanelPix( w, -tickGap * 0.5f, gleamPix[1] ) ) {
					if ( useAA ) {
						aaBuilder.AppendStroke( gleamPix, 2, Max( 1.25f, rimWidthPix * 1.35f ), gleamCol );
					}
				}
			}
		}
	}

	for ( int i = 0; i < panel.items.Num(); i++ ) {
		const uiHudPrimitive_t &item = panel.items[i];
		if ( item.material == NULL || item.color.w * panel.alpha <= 0.0f ) {
			continue;
		}
		idVec2 canvas[4];
		bool inFront = true;
		for ( int n = 0; n < 4 && inFront; n++ ) {
			inFront = project( origin + panel.right * item.points[n].x - panel.up * item.points[n].y, canvas[n] );
		}
		if ( !inFront ) {
			continue;
		}
		if ( useAA && item.material == white ) {
			idVec2 pix[4];
			for ( int n = 0; n < 4; n++ ) {
				pix[n].Set( canvas[n].x * toPixX, canvas[n].y * toPixY );
			}
			aaBuilder.AppendPolygon( pix, 4, WithAlpha( item.color, panel.alpha ) );
			continue;
		}
		if ( useAA ) {
			aaBuilder.Flush( retainedSolid );
		}
		const idVec2 uv[4] = { idVec2( item.uv.x, item.uv.y ), idVec2( item.uv.z, item.uv.y ), idVec2( item.uv.z, item.uv.w ),
			idVec2( item.uv.x, item.uv.w ) };
		renderSystem->SetColor4( item.color.x, item.color.y, item.color.z, item.color.w * panel.alpha );
		DrawKeptTri( canvas[0], canvas[3], canvas[2], uv[0], uv[3], uv[2], item.material );
		DrawKeptTri( canvas[0], canvas[2], canvas[1], uv[0], uv[2], uv[1], item.material );
	}
	if ( useAA ) {
		aaBuilder.Flush( retainedSolid );
	}
}

// Arcs on a ring about 13 degrees round where the head looks, on the side
// the hit came from: ahead at the top, behind at the bottom.
void idVRWristDisplay::DrawHitArcs( const renderView_t &lens ) {
	const int segments = 8;
	const idVec3 ahead = headOrigin + headAxis[0] * hitDistance;
	const idVec3 right = -headAxis[1] * hitDistance;
	const idVec3 up = headAxis[2] * hitDistance;
	const float inner = HIT_RING, outer = HIT_RING + HIT_BAND;
	const bool useAA = UseAntialias();
	if ( useAA ) {
		const float pixelW = static_cast<float>( Max( 1, renderSystem->GetScreenWidth() ) );
		const float pixelH = static_cast<float>( Max( 1, renderSystem->GetScreenHeight() ) );
		const float toPixX = pixelW / static_cast<float>( SCREEN_WIDTH );
		const float toPixY = pixelH / static_cast<float>( SCREEN_HEIGHT );
		aaBuilder.Begin( pixelW, pixelH );
		const idVec4 hitRgb( 1.0f, 0.24f, 0.08f, 1.0f );
		// Continuous arched ribbon: soft inner/outer radial AA fringes with zero seams between segments.
		int prevVerts[4] = { -1, -1, -1, -1 };
		bool prevShown = false;
		for ( int i = 0; i <= segments; i++ ) {
			const float along = static_cast<float>( i ) / segments;
			const float angle = hitAngle + ( along - 0.5f ) * HIT_ARC;
			float s, c;
			idMath::SinCos( angle, s, c );
			idVec2 nearCan, farCan;
			const bool shown = EyePoint( lens, ahead + right * ( s * inner ) + up * ( c * inner ), nearCan ) &&
				EyePoint( lens, ahead + right * ( s * outer ) + up * ( c * outer ), farCan );
			if ( !shown ) {
				prevShown = false;
				continue;
			}
			const idVec2 nearPix( nearCan.x * toPixX, nearCan.y * toPixY );
			const idVec2 farPix( farCan.x * toPixX, farCan.y * toPixY );
			idVec2 radial = farPix - nearPix;
			const float thickness = radial.Normalize();
			if ( thickness <= 1.0e-3f ) {
				prevShown = false;
				continue;
			}
			const float inset = Min( AA_HALF_PIX, thickness * 0.45f );
			// Smooth taper to 0 at both ends of the arc, brightest at the middle.
			const float endTaper = idMath::Sin( idMath::PI * along );
			const float stationAlpha = hitAlpha * endTaper;
			int cur[4];
			cur[0] = aaBuilder.AddVertex( nearPix - radial * AA_HALF_PIX, hitRgb, 0.0f );
			cur[1] = aaBuilder.AddVertex( nearPix + radial * inset, hitRgb, stationAlpha );
			cur[2] = aaBuilder.AddVertex( farPix - radial * inset, hitRgb, stationAlpha );
			cur[3] = aaBuilder.AddVertex( farPix + radial * AA_HALF_PIX, hitRgb, 0.0f );
			if ( prevShown ) {
				aaBuilder.AddQuad( prevVerts[0], prevVerts[1], cur[1], cur[0] );
				aaBuilder.AddQuad( prevVerts[1], prevVerts[2], cur[2], cur[1] );
				aaBuilder.AddQuad( prevVerts[2], prevVerts[3], cur[3], cur[2] );
			}
			for ( int k = 0; k < 4; k++ ) {
				prevVerts[k] = cur[k];
			}
			prevShown = true;
		}
		aaBuilder.Flush( retainedSolid );
		return;
	}
	idVec2 previousInner, previousOuter;
	bool previous = false;
	for ( int i = 0; i <= segments; i++ ) {
		const float along = static_cast<float>( i ) / segments;
		const float angle = hitAngle + ( along - 0.5f ) * HIT_ARC;
		float s, c;
		idMath::SinCos( angle, s, c );
		idVec2 nearPoint, farPoint;
		const bool shown = EyePoint( lens, ahead + right * ( s * inner ) + up * ( c * inner ), nearPoint ) &&
			EyePoint( lens, ahead + right * ( s * outer ) + up * ( c * outer ), farPoint );
		if ( shown && previous ) {
			// brightest at the arc's middle
			const float middle = 1.0f - idMath::Fabs( ( static_cast<float>( i ) - 0.5f ) / segments - 0.5f ) * 1.4f;
			renderSystem->SetColor4( 1.0f, 0.24f, 0.08f, hitAlpha * middle );
			DrawKeptTri( previousInner, previousOuter, farPoint, vec2_origin, vec2_origin, vec2_origin, white );
			DrawKeptTri( previousInner, farPoint, nearPoint, vec2_origin, vec2_origin, vec2_origin, white );
		}
		previousInner = nearPoint;
		previousOuter = farPoint;
		previous = shown;
	}
}

void idVRWristDisplay::DrawEye( const renderView_t &lens ) {
	if ( !lens.asymmetricFov || white == NULL || ( !panels[0].visible && !panels[1].visible && !showHit && !bracketPanel.visible ) ) {
		return;
	}
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );
	if ( bracketPanel.visible ) {
		renderView_t worldView = lens;
		if ( bracketZoomScale < 1.0f ) {
			worldView.fovTanLeft *= bracketZoomScale;
			worldView.fovTanRight *= bracketZoomScale;
			worldView.fovTanUp *= bracketZoomScale;
			worldView.fovTanDown *= bracketZoomScale;
		}
		DrawPanel( worldView, bracketPanel );
	}
	for ( int side = 0; side < 2; side++ ) {
		if ( panels[side].visible ) {
			DrawPanel( lens, panels[side] );
		}
	}
	if ( showHit ) {
		DrawHitArcs( lens );
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

}	// namespace

bool VRWrist_HudOnWrists( void ) {
	return wristDisplay.guiPass;
}

void VRWrist_SetGuiPass( bool wrists ) {
	wristDisplay.guiPass = wrists;
}

bool VRWrist_Selected( void ) {
	return wristDisplay.Selected();
}

void VRWrist_NotePickup( const char *text, const char *icon ) {
	wristDisplay.NotePickup( text, icon );
}

void VRWrist_NoteObjective( const char *title, bool complete ) {
	wristDisplay.NoteObjective( title, complete );
}

void VRWrist_Prepare( const vrWristStatus_t &status, const vrFrameState_t &frame, const idVec3 &eyeOrigin, float trackingYaw,
		bool show, bool damageDirection ) {
	wristDisplay.Prepare( status, frame, eyeOrigin, trackingYaw, show, damageDirection );
}

void VRWrist_PrepareBrackets( const vrInteractBrackets_t &brackets, float zoomScale ) {
	wristDisplay.PrepareBrackets( brackets, zoomScale );
}

void VRWrist_DrawEye( const renderView_s &lens ) {
	wristDisplay.DrawEye( lens );
}
