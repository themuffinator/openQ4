//----------------------------------------------------------------
// ScorePlums.cpp
//
// openQ4 multiplayer score plums, replicated from Quake III Arena's
// cg_scorePlums / CG_ScorePlum / CG_AddScorePlum.
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "ScorePlums.h"
#include "ObjectiveMarkerLayout.h"
#include "../gamesys/HudPrimitives.h"

/*
===============================================================================

	Presentation constants.

	Taken from Quake III Arena's CG_ScorePlum / CG_AddScorePlum:
	- 4000ms lifetime
	- rises straight upward from +10 to +110 world units (100 units over 4s)
	- holds full opacity for the first 3000ms and fades linearly over the last
	  1000ms (life < 0.25 -> alpha = 4 * life)
	- 16 world units tall (Q3A sprite radius 8), perspective-projected into the
	  640x480 virtual canvas with readable bounds so long-range rail kills stay
	  legible and point-blank kills do not fill the screen

===============================================================================
*/
static const int	PLUM_DURATION			= 4000;		// ms in world
static const float	PLUM_FADE_LIFE			= 0.25f;	// final 25% (1000ms) fades out
static const float	PLUM_BASE_Z_OFFSET		= 10.0f;	// world units above origin at t=0
static const float	PLUM_RISE_DISTANCE		= 100.0f;	// total world units risen over PLUM_DURATION
static const float	PLUM_EYE_Z_BAND			= 20.0f;	// Q3A CG_ScorePlum eye-height nudge band

static const int	PLUM_STACK_WINDOW_MS	= 800;		// ms window to separate stacked kills
static const float	PLUM_STACK_RADIUS_XY	= 28.0f;
static const float	PLUM_STACK_MIN_DZ		= 22.0f;	// minimum vertical world separation
static const float	PLUM_STACK_STEP_Z		= 24.0f;	// world units between stacked plums

static const float	PLUM_WORLD_HEIGHT		= 16.0f;	// Q3A sprite diameter (radius 8)
static const float	PLUM_MIN_HEIGHT			= 11.0f;	// virtual 640x480 pixels
static const float	PLUM_MAX_HEIGHT			= 40.0f;	// virtual 640x480 pixels
static const float	PLUM_CHAR_ASPECT		= 10.0f / 14.0f;
static const float	PLUM_CHAR_ADVANCE		= 0.72f;	// tighter glyph kerning for "+1" / "-1"
static const float	PLUM_SHADOW_RATIO		= 1.0f / 14.0f;
static const float	PLUM_NEAR_CLIP			= 4.0f;

// Q3A's numberShaders were gold HUD digits tinted white for gains and red for
// penalties; tinting Quake 4's white bigchars atlas reproduces the same look
// and separates score plums from damage numbers at a glance.
static const idVec4	colorPlumPositive( 1.0f, 0.85f, 0.20f, 1.0f );
static const idVec4	colorPlumNegative( 1.0f, 0.15f, 0.15f, 1.0f );

/*
================
DrawCenteredPlumText

Draws straight off the console character atlas (16x16 glyph grid), matching
rvDamageNumbers so both overlays stay asset-free and work in stock and
retained HUD paths alike.
================
*/
static void DrawCenteredPlumText( float x, float y, float charWidth, float charHeight,
								  const char *text, const idVec4 &color, const idMaterial *material,
								  rvHudPrimitives &presentation ) {
	const int	length = idStr::Length( text );
	float		cursor;
	int			i;

	if ( length <= 0 || material == NULL ) {
		return;
	}

	const float advance = charWidth * PLUM_CHAR_ADVANCE;
	const float totalWidth = ( length - 1 ) * advance + charWidth;
	cursor = x - totalWidth * 0.5f;
	y -= charHeight * 0.5f;

	for ( i = 0; i < length; i++ ) {
		const int	ch = text[ i ] & 255;
		const float	frow = ( ch >> 4 ) * 0.0625f;
		const float	fcol = ( ch & 15 ) * 0.0625f;

		presentation.Rect( cursor, y, charWidth, charHeight, color, material,
						   idVec4( fcol, frow, fcol + 0.0625f, frow + 0.0625f ), true );
		cursor += advance;
	}
}

/*
================
ScorePlumHud

openQ4 VR: matches DamageNumberHud in HitFeedback.cpp so stereo VR projects
plums through the tracked head onto the compositor HUD quad rather than the
last rendered eye.
================
*/
struct scorePlumHud_t {
	idVec3	origin;
	idMat3	axis;
	float	distance;
	float	width;
	float	offset;
	float	canvasWidth;
};

enum {
	SCOREPLUM_PROJECT_NONE = -1,
	SCOREPLUM_PROJECT_VIEW = 0,
	SCOREPLUM_PROJECT_HUD = 1
};

static int ScorePlumHud( scorePlumHud_t &hud ) {
	idPlayer *viewer = gameLocal.GetLocalPlayer();
	vrFrameState_t vrFrame;
	float trackingYaw;
	if ( viewer == NULL || !viewer->GetVRView( vrFrame, trackingYaw ) || !vrFrame.stereo ) {
		return SCOREPLUM_PROJECT_VIEW;
	}
	if ( !vrFrame.head.valid ) {
		return SCOREPLUM_PROJECT_NONE;
	}
	idVec3 eyeOrigin;
	idMat3 eyeAxis;
	viewer->GetPresentationViewPos( eyeOrigin, eyeAxis );
	eyeOrigin.z += viewer->VRCrouchLift( vrFrame );
	vrPose_t head = vrFrame.head;
	head.origin += VR_HeadOffsetCorrection( vrFrame );
	VR_PoseToWorld( head, eyeOrigin, trackingYaw, hud.origin, hud.axis );
	hud.distance = idMath::ClampFloat( 0.5f, 5.0f, cvarSystem->GetCVarFloat( "vr_hudDistance" ) );
	hud.width = idMath::ClampFloat( 0.3f, 4.0f, cvarSystem->GetCVarFloat( "vr_hudWidth" ) );
	hud.offset = ( vrFrame.aimMode == VR_AIM_HAND && !cvarSystem->GetCVarBool( "vr_hudOnSight" ) )
		? cvarSystem->GetCVarFloat( "vr_hudHeightOffset" ) : 0.0f;
	hud.canvasWidth = SCREEN_HEIGHT * static_cast<float>( renderSystem->GetScreenWidth() ) / static_cast<float>( Max( 1, renderSystem->GetScreenHeight() ) );
	return SCOREPLUM_PROJECT_HUD;
}

/*
================
rvScorePlums::rvScorePlums
================
*/
rvScorePlums::rvScorePlums( void ) {
	charSetMaterial = NULL;
	Clear();
}

/*
================
rvScorePlums::Clear
================
*/
void rvScorePlums::Clear( void ) {
	memset( plums, 0, sizeof( plums ) );
	nextPlum = 0;
}

/*
================
rvScorePlums::Add

Stages one score plum into the client ring buffer.
================
*/
void rvScorePlums::Add( const idVec3 &origin, int score ) {
	scorePlum_t *	plum;
	idVec3			spawnOrigin;
	int				i;

	// Multiplayer only: the unified game module links this in both modes,
	// so every entry point carries its own gate.
	if ( !gameLocal.isMultiplayer || score == 0 || !hud_scorePlums.GetBool() ) {
		return;
	}

	spawnOrigin = origin;

	// Q3A CG_ScorePlum: if the plum spawns within +/-20 units of the viewer's
	// height, start it 20 units lower so it rises smoothly across eye level.
	idPlayer *viewer = gameLocal.GetLocalPlayer();
	if ( viewer != NULL ) {
		const float viewerZ = viewer->GetPhysics()->GetOrigin().z;
		if ( spawnOrigin.z >= viewerZ - PLUM_EYE_Z_BAND &&
			 spawnOrigin.z <= viewerZ + PLUM_EYE_Z_BAND ) {
			spawnOrigin.z -= PLUM_EYE_Z_BAND;
		}
	}

	// Separate simultaneous or rapid plums at nearly the same spot (e.g., splash
	// double-kills) against each active plum's current risen height.
	for ( int pass = 0; pass < 4; pass++ ) {
		bool nudged = false;
		for ( i = 0; i < MAX_PLUMS; i++ ) {
			const scorePlum_t &existing = plums[ i ];
			if ( existing.startTime == 0 ) {
				continue;
			}
			const int age = gameLocal.time - existing.startTime;
			if ( age < 0 || age > PLUM_STACK_WINDOW_MS ) {
				continue;
			}
			const float dx = existing.origin.x - spawnOrigin.x;
			const float dy = existing.origin.y - spawnOrigin.y;
			if ( dx * dx + dy * dy >= PLUM_STACK_RADIUS_XY * PLUM_STACK_RADIUS_XY ) {
				continue;
			}
			const float existingZ = existing.origin.z + ( static_cast<float>( age ) / static_cast<float>( PLUM_DURATION ) ) * PLUM_RISE_DISTANCE;
			if ( idMath::Fabs( existingZ - spawnOrigin.z ) < PLUM_STACK_MIN_DZ ) {
				spawnOrigin.z = existingZ + PLUM_STACK_STEP_Z;
				nudged = true;
			}
		}
		if ( !nudged ) {
			break;
		}
	}

	plum = &plums[ nextPlum ];
	nextPlum = ( nextPlum + 1 ) % MAX_PLUMS;

	// zero is the empty-slot sentinel
	plum->startTime = ( gameLocal.time > 0 ) ? gameLocal.time : 1;
	plum->origin = spawnOrigin;

	if ( score < 0 ) {
		plum->color = colorPlumNegative;
		idStr::snPrintf( plum->text, sizeof( plum->text ), "%d", score );
	} else {
		plum->color = colorPlumPositive;
		idStr::snPrintf( plum->text, sizeof( plum->text ), "+%d", score );
	}
}

/*
================
rvScorePlums::ClientReceive
================
*/
void rvScorePlums::ClientReceive( const idBitMsg &msg ) {
	idVec3	origin;
	int		score;

	origin.x = msg.ReadFloat();
	origin.y = msg.ReadFloat();
	origin.z = msg.ReadFloat();
	score = msg.ReadShort();
	if ( msg.IsReadOverflowed() ||
		 FLOAT_IS_NAN( origin.x ) || FLOAT_IS_INF( origin.x ) ||
		 FLOAT_IS_NAN( origin.y ) || FLOAT_IS_INF( origin.y ) ||
		 FLOAT_IS_NAN( origin.z ) || FLOAT_IS_INF( origin.z ) ) {
		return;
	}

	Add( origin, score );
}

/*
================
rvScorePlums::Draw
================
*/
void rvScorePlums::Draw( const renderView_t *view ) {
	int	i;

	if ( !gameLocal.isMultiplayer || view == NULL || !hud_scorePlums.GetBool() ) {
		return;
	}

	if ( charSetMaterial == NULL ) {
		charSetMaterial = declManager->FindMaterial( "fonts/english/bigchars" );
	}

	scorePlumHud_t hud;
	const int projection = ScorePlumHud( hud );
	if ( projection == SCOREPLUM_PROJECT_NONE ) {
		return;
	}

	const float fovY = idMath::ClampFloat( 10.0f, 170.0f, view->fov_y );
	const float tanHalfFovY = idMath::Tan( DEG2RAD( fovY * 0.5f ) );
	const idVec3 traceOrigin = ( projection == SCOREPLUM_PROJECT_HUD ) ? hud.origin : view->vieworg;

	rvHudPrimitives presentation;

	for ( i = 0; i < MAX_PLUMS; i++ ) {
		scorePlum_t *	plum = &plums[ i ];
		idVec3			worldOrigin;
		idVec3			ndc;
		idVec4			color;
		float			elapsed;
		float			life;
		float			alpha;
		float			forward;
		float			x, y;
		float			charHeight, charWidth;
		trace_t			trace;

		if ( plum->startTime == 0 ) {
			continue;
		}

		elapsed = static_cast<float>( gameLocal.time - plum->startTime );
		if ( elapsed < 0.0f || elapsed >= PLUM_DURATION ) {
			plum->startTime = 0;
			continue;
		}

		// Q3A CG_AddScorePlum: life runs 1.0 -> 0.0; rises +10 -> +110 units
		life = ( PLUM_DURATION - elapsed ) / static_cast<float>( PLUM_DURATION );
		worldOrigin = plum->origin;
		worldOrigin.z += ( PLUM_BASE_Z_OFFSET + PLUM_RISE_DISTANCE ) - life * PLUM_RISE_DISTANCE;

		if ( projection == SCOREPLUM_PROJECT_HUD ) {
			const idVec3 delta = worldOrigin - hud.origin;
			forward = delta * hud.axis[ 0 ];
			if ( forward < PLUM_NEAR_CLIP ) {
				continue;
			}
			objectiveMarker::Placement placement;
			if ( !objectiveMarker::ProjectOnHud( -( delta * hud.axis[ 1 ] ), delta * hud.axis[ 2 ], forward,
					hud.distance, hud.width, hud.offset, hud.canvasWidth, SCREEN_HEIGHT, 0.0f, 0.0f, placement ) || placement.edge ) {
				continue;
			}
			x = placement.x * SCREEN_WIDTH / hud.canvasWidth;
			y = placement.y;
		} else {
			forward = ( worldOrigin - view->vieworg ) * view->viewaxis[ 0 ];
			if ( forward < PLUM_NEAR_CLIP ) {
				continue;
			}

			renderSystem->GlobalToNormalizedDeviceCoordinates( worldOrigin, ndc );
			if ( ndc.x < -1.1f || ndc.x > 1.1f || ndc.y < -1.1f || ndc.y > 1.1f ) {
				continue;
			}
			x = ( ndc.x * 0.5f + 0.5f ) * SCREEN_WIDTH;
			y = ( 0.5f - ndc.y * 0.5f ) * SCREEN_HEIGHT;
		}

		// Match Q3A's world-space sprites: solid walls occlude plums rather than
		// letting them bleed through level geometry.
		idPlayer *viewer = gameLocal.GetLocalPlayer();
		if ( viewer != NULL ) {
			gameLocal.TracePoint( viewer, trace, traceOrigin, worldOrigin, CONTENTS_SOLID, viewer );
			if ( trace.fraction < 1.0f ) {
				continue;
			}
		}

		// Perspective size matching Q3A's 16-unit tall score sprite (radius 8)
		const float denom = Max( 1.0f, 2.0f * forward * ( ( projection == SCOREPLUM_PROJECT_HUD ) ? 0.75f : tanHalfFovY ) );
		charHeight = idMath::ClampFloat( PLUM_MIN_HEIGHT, PLUM_MAX_HEIGHT, ( PLUM_WORLD_HEIGHT / denom ) * SCREEN_HEIGHT );
		charWidth = charHeight * PLUM_CHAR_ASPECT;

		alpha = 1.0f;
		if ( life < PLUM_FADE_LIFE ) {
			alpha = idMath::ClampFloat( 0.0f, 1.0f, life / PLUM_FADE_LIFE );
		}

		const float shadowOffset = Max( 1.0f, charHeight * PLUM_SHADOW_RATIO );
		color.Set( 0.0f, 0.0f, 0.0f, alpha * 0.65f );
		DrawCenteredPlumText( x + shadowOffset, y + shadowOffset,
							  charWidth, charHeight, plum->text, color, charSetMaterial, presentation );

		color = plum->color;
		color.w *= alpha;
		DrawCenteredPlumText( x, y, charWidth, charHeight, plum->text, color, charSetMaterial, presentation );
	}

	presentation.Draw( "native/score-plums" );
}

/*
================
rvScorePlums::ServerSend

Publishes one score plum to the scoring player.  Unreliable by design: purely
cosmetic, and idGameLocal::SendUnreliableMessage forwards automatically to
spectators following the scorer.
================
*/
void rvScorePlums::ServerSend( idPlayer *scorer, const idVec3 &origin, int score ) {
	idBitMsg	msg;
	byte		msgBuf[ MAX_GAME_MESSAGE_SIZE ];

	if ( gameLocal.isClient || !gameLocal.isMultiplayer || scorer == NULL || score == 0 ) {
		return;
	}
	if ( scorer->entityNumber < 0 || scorer->entityNumber >= MAX_CLIENTS ) {
		return;
	}
	if ( gameLocal.mpGame.ScoringSuppressed() ) {
		return;
	}

	const int clampedScore = idMath::ClampInt( -32768, 32767, score );

	msg.Init( msgBuf, sizeof( msgBuf ) );
	msg.BeginWriting();
	msg.WriteByte( GAME_UNRELIABLE_MESSAGE_SCOREPLUM );
	msg.WriteFloat( origin.x );
	msg.WriteFloat( origin.y );
	msg.WriteFloat( origin.z );
	msg.WriteShort( clampedScore );

	gameLocal.SendUnreliableMessage( msg, scorer->entityNumber );

	// SendUnreliableMessage skips the local listen-server host, so stage
	// directly for the host's own view.
	if ( scorer->entityNumber == gameLocal.localClientNum ) {
		gameLocal.mpGame.scorePlums.Add( origin, clampedScore );
	}
}
