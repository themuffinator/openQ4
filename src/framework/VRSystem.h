// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#ifndef __VRSYSTEM_H__
#define __VRSYSTEM_H__

/*
===============================================================================

	Virtual reality presentation and input.

	The engine owns the OpenXR session (src/sys/openxr) and brackets every
	presented screen update with BeginFrame/EndFrame. The renderer module
	presents into the session's swapchains (idRenderSystem::SetVRFrame and
	SetVRRenderTarget), and the game modules read the tracked poses below to
	build one view per eye. Builds without OpenXR, and dedicated servers, run
	the null implementation, which never activates.

	Everything here crosses the game-module boundary, so it stays POD apart
	from the idVec3/idMat3 members renderView_t already carries.
	See docs/dev/archive/2026-10-18/plans/2026-10-02-openxr-vr.md.

===============================================================================
*/

#include "VRMathCore.h"

const int VR_NUM_EYES = 2;
const int VR_NUM_HANDS = 2;

typedef enum {
	VR_HAND_LEFT = 0,
	VR_HAND_RIGHT = 1
} vrHand_t;

typedef enum {
	VR_AIM_HEAD = 0,		// gaze aim: the usercmd follows the head
	VR_AIM_HAND = 1			// the weapon hand's controller aims
} vrAimMode_t;

// What marks the weapon hand's aim (vr_aimLaser).
typedef enum {
	VR_AIM_LASER_OFF = 0,
	VR_AIM_LASER_DOT = 1,	// a dot where the shot lands
	VR_AIM_LASER_BEAM = 2	// the dot and a beam from the weapon hand
} vrAimLaser_t;

// A tracked pose relative to the recentred tracking origin, in engine axes
// (forward, left, up) and game units. The origin is where the player's eye
// sits when the head is at the recentre position.
typedef struct vrPose_s {
	bool					valid;
	idVec3					origin;
	idMat3					axis;		// rows: forward, left, up (renderView_t::viewaxis layout)
} vrPose_t;

// One eye: its pose and the half-angle tangents of its off-axis frustum
// (left and down negative), exactly as rendered and submitted.
typedef struct vrEyeView_s {
	vrPose_t				pose;
	float					tanLeft, tanRight, tanUp, tanDown;
} vrEyeView_t;

typedef struct vrFrameState_s {
	int						frameNumber;	// counts XR frames opened by the engine
	bool					active;			// a session is presenting to a headset this frame
	bool					stereo;			// eye targets exist: render the first-person 3D pass per eye
	bool					focused;		// the runtime routes controller input to openQ4
	vrPose_t				head;
	vrEyeView_t				eyes[VR_NUM_EYES];
	vrPose_t				grip[VR_NUM_HANDS];	// where the hand holds the controller
	vrPose_t				aim[VR_NUM_HANDS];	// the controller's pointing ray (+X forward)

	// The body's yaw in usercmd angle space. The world yaw of the tracking
	// space is bodyYaw + the player's deltaViewAngles yaw.
	float					bodyYaw;

	int						aimMode;		// vrAimMode_t
	int						weaponHand;		// vrHand_t
	float					unitsPerMetre;
	float					headOffsetLimit;	// horizontal head travel from the body, units

	// fine-tuning of the held view weapon, in the weapon hand's aim axes
	// (units, degrees); VR_WeaponTransform holds it by the model's own grip
	idVec3					weaponOffset;
	float					weaponPitch;

	int						aimLaser;		// vrAimLaser_t
	bool					roomScale;		// the body walks after the head (vr_roomScale)
	bool					twoHanded;		// the off hand holds the gun's foregrip (vr_twoHanded)
	int						body;			// vrBody_t: the player's own body in the eyes (vr_body)

	// A menu during play takes the weapon hand as its pointer (VR-09): each eye
	// draws a beam from that hand to where it meets the menu, in tracking space
	// as aim, in place of the gun's laser and dot.
	bool					menuPointer;	// a menu is up and the weapon hand points at its panel or screen
	bool					menuPointerHit;	// the beam ends on the menu, at menuPointerEnd
	idVec3					menuPointerEnd;	// tracking space, units
	bool					menuUp;			// a session menu is up: the HUD stands down, as the menu shares its image
} vrFrameState_t;

// What the usercmd generator applies for one tic while VR drives input.
typedef struct vrUsercmdInput_s {
	float					aimYaw;			// absolute usercmd yaw, degrees (body yaw + local aim)
	float					aimPitch;		// usercmd pitch, degrees (positive looks down)
	float					forward;		// locomotion, -1..1, in the aim frame
	float					right;
	bool					crouch;			// the tracked head crouched (vr_physicalCrouch)
} vrUsercmdInput_t;

class idVRSystem {
public:
	virtual					~idVRSystem( void ) {}

	// Registers commands; makes no OpenXR call.
	virtual void			Init( void ) = 0;
	virtual void			Shutdown( void ) = 0;

	// The renderer has a live device (after InitOpenGL and every vid_restart).
	// Starts a session when vr_enable is set.
	virtual void			RendererStarted( void ) = 0;
	// The renderer is about to destroy its device: the session and its
	// swapchains are torn down first.
	virtual void			RendererStopping( void ) = 0;

	// Bracket one presented screen update. While a session runs, BeginFrame
	// waits on the headset's frame timing, so it is also the frame pacer.
	virtual void			BeginFrame( void ) = 0;
	virtual void			EndFrame( void ) = 0;

	// True while the headset paces frames: com_maxfps and window vsync stand down.
	virtual bool			IsPacing( void ) const = 0;
	// True while a session presents.
	virtual bool			IsActive( void ) const = 0;

	// Pose and presentation state for the screen update in progress.
	virtual void			GetFrameState( vrFrameState_t &state ) const = 0;

	// Called by the usercmd generator (possibly on the async tic thread).
	// otherYawDelta is the yaw the mouse, keys or a gamepad turned this tic;
	// it turns the body. Returns false while VR does not drive input.
	virtual bool			GetUsercmdInput( float otherYawDelta, float currentYaw, vrUsercmdInput_t &input ) = 0;

	// Menus: marks where the controller points on the virtual screen. Called
	// once all 2D drawing is queued, before the renderer's EndFrame.
	virtual void			DrawMenuPointer( void ) = 0;

	// Haptics: vibrates one controller (vrHand_t) at a strength of 0..1,
	// scaled by vr_hapticStrength, for durationMsec. Nothing happens without
	// a focused session.
	virtual void			Vibrate( int hand, float amplitude, int durationMsec ) = 0;

	// Room scale: the body walked after the head by this horizontal distance
	// in tracking space (engine axes, game units). The tracking origin moves
	// with it, so every pose read afterwards is that much nearer the origin.
	// True when it moved: in multiplayer only a room-scale walk's tics move it.
	virtual bool			ShiftTrackingOrigin( const idVec3 &trackingDelta ) = 0;

	// Turns the tracking space, and the usercmd yaw with it, by yawDegrees
	// about the head (game API 60): a multiplayer client turns the head onto
	// a facing the server set from the weapon hand's usercmd.
	virtual void			TurnBody( float yawDegrees ) = 0;
};

extern idVRSystem *			vrSystem;

// True while a session presents and the runtime routes controller input to
// openQ4. Menus then take that input whether or not the desktop window, which
// the player cannot see, holds focus (engine only).
bool						VR_HasInputFocus( void );

/*
===============================================================================

	Placing tracked poses in the world (both game modules).

	The tracking origin sits at the player's eye and faces trackingYaw, the
	world yaw of the tracking space: vrFrameState_t::bodyYaw plus the
	player's deltaViewAngles yaw (the same mapping that turns usercmd angles
	into view angles). A tracked pose then lands at
	eyeOrigin + pose.origin * yaw, with axis pose.axis * yaw.

===============================================================================
*/

// The heading of a tracked pose in its own space, in degrees: where a head or
// a body faces, steady even while it points at the floor (VR_HeadingDegrees).
ID_INLINE float VR_PoseHeading( const vrPose_t &pose ) {
	return VR_HeadingDegrees( VR_Vec3( pose.axis[0].x, pose.axis[0].y, pose.axis[0].z ), VR_Vec3( pose.axis[2].x, pose.axis[2].y, pose.axis[2].z ) );
}

ID_INLINE idMat3 VR_TrackingAxis( float trackingYaw ) {
	return idAngles( 0.0f, trackingYaw, 0.0f ).ToMat3();
}

ID_INLINE void VR_PoseToWorld( const vrPose_t &pose, const idVec3 &eyeOrigin, float trackingYaw, idVec3 &origin, idMat3 &axis ) {
	const idMat3 tracking = VR_TrackingAxis( trackingYaw );
	origin = eyeOrigin + pose.origin * tracking;
	axis = pose.axis * tracking;
}

// Horizontal head travel past the limit is cancelled, so leaning walks the
// camera no further than the body's edge; height changes always pass.
ID_INLINE idVec3 VR_HeadOffsetCorrection( const vrFrameState_t &frame ) {
	if ( !frame.head.valid || frame.headOffsetLimit < 0.0f ) {
		return vec3_origin;
	}
	const idVec3 &head = frame.head.origin;
	const float radius = idMath::Sqrt( head.x * head.x + head.y * head.y );
	if ( radius <= frame.headOffsetLimit || radius <= 0.0f ) {
		return vec3_origin;
	}
	const float scale = ( radius - frame.headOffsetLimit ) / radius;
	return idVec3( -head.x * scale, -head.y * scale, 0.0f );
}

// One eye of the headset as a render view: the tracked eye pose placed in
// the world, and its off-axis frustum, with fov_x/fov_y the enclosing field
// of view for anything that only estimates.
ID_INLINE void VR_BuildEyeView( const vrFrameState_t &frame, int eye, const idVec3 &eyeOrigin, float trackingYaw, renderView_t &view ) {
	const vrEyeView_t &eyeView = frame.eyes[eye];
	vrPose_t pose = eyeView.pose;
	pose.origin += VR_HeadOffsetCorrection( frame );
	VR_PoseToWorld( pose, eyeOrigin, trackingYaw, view.vieworg, view.viewaxis );
	view.asymmetricFov = true;
	view.fovTanLeft = eyeView.tanLeft;
	view.fovTanRight = eyeView.tanRight;
	view.fovTanUp = eyeView.tanUp;
	view.fovTanDown = eyeView.tanDown;
	const float halfX = Max( idMath::Fabs( eyeView.tanLeft ), idMath::Fabs( eyeView.tanRight ) );
	const float halfY = Max( idMath::Fabs( eyeView.tanUp ), idMath::Fabs( eyeView.tanDown ) );
	view.fov_x = RAD2DEG( 2.0f * idMath::ATan( halfX ) );
	view.fov_y = RAD2DEG( 2.0f * idMath::ATan( halfY ) );
}

/*
===============================================================================

	Desktop stereoscopic 3D (r_stereo3D), both game modules.

	Without a headset the renderer can still present a stereo pair to the
	window: side by side, top and bottom, anaglyph or row interlaced. It then
	opens every frame as a stereo frame (SetVRRenderTarget accepts eyes 0
	and 1), and the game renders its first-person 3D pass once per eye, as it
	does for a headset, with each eye built from the flat view below.

	The eyes keep the view's axes and stand separation units apart along its
	left axis. Each frustum is shifted towards the other eye so that both see
	the same rectangle at convergence units ahead: that plane shows on the
	screen's surface, nearer things in front of it and farther ones behind.

===============================================================================
*/

const float STEREO_MIN_CONVERGENCE = 8.0f;

ID_INLINE void Stereo_BuildEyeView( int eye, float separation, float convergence, renderView_t &view ) {
	separation = idMath::ClampFloat( 0.0f, 32.0f, separation );
	convergence = Max( convergence, STEREO_MIN_CONVERGENCE );
	float left, right, up, down;
	if ( view.asymmetricFov ) {
		left = view.fovTanLeft;
		right = view.fovTanRight;
		up = view.fovTanUp;
		down = view.fovTanDown;
	} else {
		right = idMath::Tan( DEG2RAD( view.fov_x * 0.5f ) );
		up = idMath::Tan( DEG2RAD( view.fov_y * 0.5f ) );
		left = -right;
		down = -up;
	}
	// the left eye (0) stands on the view's left, so its frustum turns right
	const float half = 0.5f * separation;
	const float side = eye == 0 ? 1.0f : -1.0f;
	// never so far that the frustum stops enclosing its own axis
	const float shift = side * Min( half / convergence, 0.9f * Max( 0.0f, Min( -left, right ) ) );
	view.vieworg += view.viewaxis[1] * ( side * half );
	view.asymmetricFov = true;
	view.fovTanLeft = left + shift;
	view.fovTanRight = right + shift;
	view.fovTanUp = up;
	view.fovTanDown = down;
	const float halfX = Max( idMath::Fabs( view.fovTanLeft ), idMath::Fabs( view.fovTanRight ) );
	view.fov_x = RAD2DEG( 2.0f * idMath::ATan( halfX ) );
}

// The view weapon held in the weapon hand at true scale. barrel is the
// direction the model's barrel points and grip the point its hand holds, both
// in model space: the barrel turns onto the hand's aim, by the shortest turn,
// and the grip point lands on the hand's grip pose. The view-weapon offsets
// and pitch then fine-tune the hold in the aim axes.
ID_INLINE bool VR_WeaponTransform( const vrFrameState_t &frame, const idVec3 &eyeOrigin, float trackingYaw,
		const idVec3 &barrel, const idVec3 &grip, idVec3 &origin, idMat3 &axis ) {
	const int hand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	if ( !frame.aim[hand].valid ) {
		return false;
	}
	const idVec3 correction = VR_HeadOffsetCorrection( frame );
	vrPose_t pose = frame.aim[hand];
	pose.origin += correction;
	idVec3 aimOrigin;
	idMat3 aimAxis;
	VR_PoseToWorld( pose, eyeOrigin, trackingYaw, aimOrigin, aimAxis );

	// the palm is at the grip pose; without one, at the aim's origin
	idVec3 holdOrigin = aimOrigin;
	if ( frame.grip[hand].valid ) {
		pose = frame.grip[hand];
		pose.origin += correction;
		idMat3 gripAxis;
		VR_PoseToWorld( pose, eyeOrigin, trackingYaw, holdOrigin, gripAxis );
	}

	const idMat3 held = idAngles( frame.weaponPitch, 0.0f, 0.0f ).ToMat3() * aimAxis;
	vrVec3_t turn[3];
	VR_RotationBetween( VR_Vec3( barrel.x, barrel.y, barrel.z ), VR_Vec3( 1.0f, 0.0f, 0.0f ), turn );
	const idMat3 align( turn[0].x, turn[0].y, turn[0].z, turn[1].x, turn[1].y, turn[1].z, turn[2].x, turn[2].y, turn[2].z );
	axis = align * held;
	origin = holdOrigin + frame.weaponOffset * held - grip * axis;
	return true;
}

/*
===============================================================================

	The aim marker (vr_aimLaser), drawn into each eye.

	The game module that fires the shot traces its path once per frame. Each
	eye then draws the marker at its own projection of the hit point, so the
	pair fuses at the target's depth instead of at a fixed distance. It is 2D
	over the eye's finished 3D pass, which the trace makes safe: the shot's
	path ends at the first surface, so nothing should hide the dot from the
	weapon. When nearer geometry hides it from the head, it dims instead.

===============================================================================
*/

typedef struct vrAimMarker_s {
	idVec3					muzzle;		// where a beam leaves: the drawn weapon's muzzle
	idVec3					target;		// where the shot lands, or the end of its range
	bool					hit;		// a surface stops the shot within range
	bool					hidden;		// nearer geometry hides the target from the head
} vrAimMarker_t;

const float VR_AIM_RANGE = 8192.0f;

// A world point as seen from an eye view: tangents of the view axis.
ID_INLINE vrEyeTangent_t VR_EyeTangent( const renderView_t &view, const idVec3 &point ) {
	const idVec3 offset = point - view.vieworg;
	return VR_EyeTangentOf( VR_Vec3( offset * view.viewaxis[0], offset * view.viewaxis[1], offset * view.viewaxis[2] ) );
}

// Eye tangents on the 640x480 canvas an eye target's 2D pass stretches over
// the eye's whole image.
ID_INLINE idVec2 VR_EyeCanvasPoint( const renderView_t &view, float tangentX, float tangentY ) {
	vrFovTangents_t fov;
	fov.left = view.fovTanLeft;
	fov.right = view.fovTanRight;
	fov.up = view.fovTanUp;
	fov.down = view.fovTanDown;
	float u, v;
	VR_TangentToImage( fov, tangentX, tangentY, u, v );
	return idVec2( u * SCREEN_WIDTH, v * SCREEN_HEIGHT );
}

ID_INLINE const idMaterial *VR_EyeAntialiasMaterial( void ) {
	if ( declManager == NULL || ( cvarSystem != NULL && !cvarSystem->GetCVarBool( "ui_antialias" ) ) ) {
		return NULL;
	}
	return declManager->FindMaterial( "_retainedSolid" );
}

ID_INLINE void VR_SetPremulDrawVert( idDrawVert &v, float x, float y, float r, float g, float b, float a ) {
	v.Clear();
	v.xyz.Set( x, y, 0.0f );
	v.normal.Set( 0.0f, 0.0f, 1.0f );
	v.tangents[0].Set( 1.0f, 0.0f, 0.0f );
	v.tangents[1].Set( 0.0f, 1.0f, 0.0f );
	const float ca = idMath::ClampFloat( 0.0f, 1.0f, a );
	v.color[0] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, r * ca ) * 255.0f + 0.5f );
	v.color[1] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, g * ca ) * 255.0f + 0.5f );
	v.color[2] = static_cast<byte>( idMath::ClampFloat( 0.0f, 1.0f, b * ca ) * 255.0f + 0.5f );
	v.color[3] = static_cast<byte>( ca * 255.0f + 0.5f );
	v.color2[0] = v.color2[1] = v.color2[2] = v.color2[3] = 255;
}

// Antialiased disc in eye canvas space using _retainedSolid (premultiplied
// radial fringe ~0.9 eye pixels wide).
ID_INLINE void VR_DrawEyeDiscAA( const renderView_t &view, float tangentX, float tangentY, float radius,
		float r, float g, float b, float a, const idMaterial *retainedSolid ) {
	const float spanX = view.fovTanRight - view.fovTanLeft;
	const float spanY = view.fovTanUp - view.fovTanDown;
	if ( !( spanX > 1e-6f ) || !( spanY > 1e-6f ) || retainedSolid == NULL ) {
		return;
	}
	const int segments = 24;
	static bool discReady = false;
	static float discCos[segments + 1];
	static float discSin[segments + 1];
	if ( !discReady ) {
		for ( int i = 0; i <= segments; i++ ) {
			idMath::SinCos( idMath::TWO_PI * static_cast<float>( i ) / static_cast<float>( segments ), discSin[i], discCos[i] );
		}
		discReady = true;
	}
	const float scaleX = static_cast<float>( SCREEN_WIDTH ) / spanX;
	const float scaleY = static_cast<float>( SCREEN_HEIGHT ) / spanY;
	const float cx = ( tangentX - view.fovTanLeft ) * scaleX;
	const float cy = ( view.fovTanUp - tangentY ) * scaleY;
	const float rx = radius * scaleX;
	const float ry = radius * scaleY;
	const float halfPixX = 0.45f * static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( Max( 1, renderSystem->GetScreenWidth() ) );
	const float halfPixY = 0.45f * static_cast<float>( SCREEN_HEIGHT ) / static_cast<float>( Max( 1, renderSystem->GetScreenHeight() ) );
	const float inRx = Max( 0.0f, rx - halfPixX );
	const float inRy = Max( 0.0f, ry - halfPixY );
	const float outRx = rx + halfPixX;
	const float outRy = ry + halfPixY;

	idDrawVert verts[1 + 2 * ( segments + 1 )];
	glIndex_t indices[segments * 9];
	VR_SetPremulDrawVert( verts[0], cx, cy, r, g, b, a );
	const int baseIn = 1;
	const int baseOut = 1 + ( segments + 1 );
	for ( int i = 0; i <= segments; i++ ) {
		VR_SetPremulDrawVert( verts[baseIn + i], cx + inRx * discCos[i], cy - inRy * discSin[i], r, g, b, a );
		VR_SetPremulDrawVert( verts[baseOut + i], cx + outRx * discCos[i], cy - outRy * discSin[i], r, g, b, 0.0f );
	}
	int iCount = 0;
	for ( int i = 0; i < segments; i++ ) {
		indices[iCount++] = 0;
		indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
		indices[iCount++] = static_cast<glIndex_t>( baseIn + i + 1 );
		indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
		indices[iCount++] = static_cast<glIndex_t>( baseOut + i );
		indices[iCount++] = static_cast<glIndex_t>( baseOut + i + 1 );
		indices[iCount++] = static_cast<glIndex_t>( baseIn + i );
		indices[iCount++] = static_cast<glIndex_t>( baseOut + i + 1 );
		indices[iCount++] = static_cast<glIndex_t>( baseIn + i + 1 );
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->DrawStretchPic( verts, indices, 1 + 2 * ( segments + 1 ), iCount, retainedSolid, false );
}

// Soft-edged beam quad in eye canvas space using _retainedSolid (transverse AA
// fringe ~1.1 eye pixels wide so diagonal beams never stair-step).
ID_INLINE void VR_DrawEyeBeamQuadAA( const renderView_t &view, const vrEyeTangent_t &a, const vrEyeTangent_t &b,
		float halfA, float halfB, float r, float g, float bl, float alpha, const idMaterial *retainedSolid ) {
	const float spanX = view.fovTanRight - view.fovTanLeft;
	const float spanY = view.fovTanUp - view.fovTanDown;
	if ( !( spanX > 1e-6f ) || !( spanY > 1e-6f ) || retainedSolid == NULL ) {
		return;
	}
	const float pixelW = static_cast<float>( Max( 1, renderSystem->GetScreenWidth() ) );
	const float pixelH = static_cast<float>( Max( 1, renderSystem->GetScreenHeight() ) );
	const float toPixX = pixelW / static_cast<float>( SCREEN_WIDTH );
	const float toPixY = pixelH / static_cast<float>( SCREEN_HEIGHT );
	const float toCanX = static_cast<float>( SCREEN_WIDTH ) / pixelW;
	const float toCanY = static_cast<float>( SCREEN_HEIGHT ) / pixelH;
	const idVec2 canA = VR_EyeCanvasPoint( view, a.x, a.y );
	const idVec2 canB = VR_EyeCanvasPoint( view, b.x, b.y );
	const idVec2 pixA( canA.x * toPixX, canA.y * toPixY );
	const idVec2 pixB( canB.x * toPixX, canB.y * toPixY );
	idVec2 dir = pixB - pixA;
	if ( dir.Normalize() <= 1e-4f ) {
		return;
	}
	const idVec2 across( dir.y, -dir.x );
	const float pixPerTan = 0.5f * ( pixelW / spanX + pixelH / spanY );
	const float aaHalf = 0.60f;
	const float hwA = halfA * pixPerTan;
	const float hwB = halfB * pixPerTan;
	const float coreA = Max( 0.0f, hwA - aaHalf );
	const float coreB = Max( 0.0f, hwB - aaHalf );
	const float outA = hwA + aaHalf;
	const float outB = hwB + aaHalf;
	const float alphaA = hwA < aaHalf ? alpha * idMath::ClampFloat( 0.0f, 1.0f, hwA / aaHalf ) : alpha;
	const float alphaB = hwB < aaHalf ? alpha * idMath::ClampFloat( 0.0f, 1.0f, hwB / aaHalf ) : alpha;

	idDrawVert verts[8];
	const idVec2 pA[4] = { pixA - across * outA, pixA - across * coreA, pixA + across * coreA, pixA + across * outA };
	const idVec2 pB[4] = { pixB - across * outB, pixB - across * coreB, pixB + across * coreB, pixB + across * outB };
	const float alA[4] = { 0.0f, alphaA, alphaA, 0.0f };
	const float alB[4] = { 0.0f, alphaB, alphaB, 0.0f };
	for ( int k = 0; k < 4; k++ ) {
		VR_SetPremulDrawVert( verts[k], pA[k].x * toCanX, pA[k].y * toCanY, r, g, bl, alA[k] );
		VR_SetPremulDrawVert( verts[4 + k], pB[k].x * toCanX, pB[k].y * toCanY, r, g, bl, alB[k] );
	}
	const glIndex_t indices[18] = {
		0, 1, 5, 0, 5, 4,
		1, 2, 6, 1, 6, 5,
		2, 3, 7, 2, 7, 6
	};
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->DrawStretchPic( verts, indices, 8, 18, retainedSolid, false );
}

// A disc of a fixed angular radius (as a tangent), so it looks the same size
// at any range, round in the eye however the canvas stretches.
ID_INLINE void VR_DrawEyeDisc( const renderView_t &view, float tangentX, float tangentY, float radius, const idMaterial *material ) {
	const float spanX = view.fovTanRight - view.fovTanLeft;
	const float spanY = view.fovTanUp - view.fovTanDown;
	if ( !( spanX > 1e-6f ) || !( spanY > 1e-6f ) ) {
		return;
	}
	const int segments = 16;
	static bool discReady = false;
	static float discCos[segments + 1];
	static float discSin[segments + 1];
	if ( !discReady ) {
		for ( int i = 0; i <= segments; i++ ) {
			idMath::SinCos( idMath::TWO_PI * static_cast<float>( i ) / static_cast<float>( segments ), discSin[i], discCos[i] );
		}
		discReady = true;
	}
	const float scaleX = static_cast<float>( SCREEN_WIDTH ) / spanX;
	const float scaleY = static_cast<float>( SCREEN_HEIGHT ) / spanY;
	const float cx = ( tangentX - view.fovTanLeft ) * scaleX;
	const float cy = ( view.fovTanUp - tangentY ) * scaleY;
	const float rx = radius * scaleX;
	const float ry = radius * scaleY;
	const idVec2 centre( cx, cy );
	idVec2 previous( cx + rx, cy );
	for ( int i = 1; i <= segments; i++ ) {
		const idVec2 next( cx + rx * discCos[i], cy - ry * discSin[i] );
		renderSystem->DrawStretchTri( centre, previous, next, vec2_origin, vec2_origin, vec2_origin, material );
		previous = next;
	}
}

// The beam leaves the muzzle, fades in, and fades out again within a few
// metres: it shows the line of fire without striping the scene. Its quads
// narrow with depth like a thin rod would.
ID_INLINE void VR_DrawAimBeam( const renderView_t &view, const vrAimMarker_t &marker, const idMaterial *material ) {
	const float clearOfWeapon = 0.5f;			// units out of the muzzle
	const float fullStrength = 6.0f;
	const float radius = 0.12f;					// units, about 3 mm
	const float minimumHalfWidth = 0.0008f;		// tangent: about a pixel at typical headset density
	const int segments = 12;
	idVec3 direction = marker.target - marker.muzzle;
	const float length = direction.Normalize();
	const float fadeEnd = Min( length, 160.0f );
	if ( fadeEnd <= fullStrength ) {
		return;
	}
	const idMaterial *const retainedSolid = VR_EyeAntialiasMaterial();
	for ( int i = 0; i < segments; i++ ) {
		const float nearDistance = clearOfWeapon + ( fadeEnd - clearOfWeapon ) * static_cast<float>( i ) / static_cast<float>( segments );
		const float farDistance = clearOfWeapon + ( fadeEnd - clearOfWeapon ) * static_cast<float>( i + 1 ) / static_cast<float>( segments );
		const float middle = 0.5f * ( nearDistance + farDistance );
		const float fadeIn = idMath::ClampFloat( 0.0f, 1.0f, ( middle - clearOfWeapon ) / ( fullStrength - clearOfWeapon ) );
		const float fadeOut = idMath::ClampFloat( 0.0f, 1.0f, ( fadeEnd - middle ) / ( fadeEnd - fullStrength ) );
		const float alpha = 0.55f * fadeIn * fadeOut;
		const vrEyeTangent_t a = VR_EyeTangent( view, marker.muzzle + direction * nearDistance );
		const vrEyeTangent_t b = VR_EyeTangent( view, marker.muzzle + direction * farDistance );
		if ( alpha <= 0.0f || !a.inFront || !b.inFront ) {
			continue;
		}
		const float halfA = Max( radius / a.depth, minimumHalfWidth );
		const float halfB = Max( radius / b.depth, minimumHalfWidth );
		if ( retainedSolid != NULL ) {
			VR_DrawEyeBeamQuadAA( view, a, b, halfA, halfB, 1.0f, 0.15f, 0.1f, alpha, retainedSolid );
			continue;
		}
		idVec2 along( b.x - a.x, b.y - a.y );
		if ( along.Normalize() <= 0.0f ) {
			continue;
		}
		const idVec2 across( -along.y, along.x );
		const idVec2 a0 = VR_EyeCanvasPoint( view, a.x + across.x * halfA, a.y + across.y * halfA );
		const idVec2 a1 = VR_EyeCanvasPoint( view, a.x - across.x * halfA, a.y - across.y * halfA );
		const idVec2 b0 = VR_EyeCanvasPoint( view, b.x + across.x * halfB, b.y + across.y * halfB );
		const idVec2 b1 = VR_EyeCanvasPoint( view, b.x - across.x * halfB, b.y - across.y * halfB );
		// the 2D pass culls by winding: keep the disc's (counter-clockwise in tangent space)
		renderSystem->SetColor4( 1.0f, 0.15f, 0.1f, alpha );
		renderSystem->DrawStretchTri( a0, b1, b0, vec2_origin, vec2_origin, vec2_origin, material );
		renderSystem->DrawStretchTri( a0, a1, b1, vec2_origin, vec2_origin, vec2_origin, material );
	}
}

// The menu pointer's beam (VR-09): a thin light ray from the hand to where it
// meets the menu, brightest at the menu, with a glowing tip there; a ray that
// meets nothing shows a short faint stub, so the hand still reads as a
// pointer. Called between an eye's 3D pass and its fade, with "_white".
ID_INLINE void VR_DrawPointerBeam( const renderView_t &view, const idVec3 &hand, const idVec3 &forward, const idVec3 &end, bool hit,
	const idMaterial *material ) {
	if ( material == NULL || !view.asymmetricFov ) {
		return;
	}
	const float clearOfHand = 1.0f;				// units out of the controller
	const float radius = 0.06f;					// units, about 1.5 mm
	const float minimumHalfWidth = 0.0007f;		// tangent: about a pixel
	const int segments = 8;
	idVec3 direction = hit ? end - hand : forward;
	float length = direction.Normalize();
	if ( !hit ) {
		length = 18.0f;							// about half a metre
	}
	if ( length <= clearOfHand ) {
		return;
	}
	const idMaterial *const retainedSolid = VR_EyeAntialiasMaterial();
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );
	for ( int i = 0; i < segments; i++ ) {
		const float nearDistance = clearOfHand + ( length - clearOfHand ) * static_cast<float>( i ) / static_cast<float>( segments );
		const float farDistance = clearOfHand + ( length - clearOfHand ) * static_cast<float>( i + 1 ) / static_cast<float>( segments );
		const float along = ( static_cast<float>( i ) + 0.5f ) / static_cast<float>( segments );
		// fades in out of the hand; on the menu it brightens towards the tip,
		// pointing at nothing it fades away again
		const float alpha = hit ? 0.25f + 0.55f * along : 0.35f * ( 1.0f - along );
		const vrEyeTangent_t a = VR_EyeTangent( view, hand + direction * nearDistance );
		const vrEyeTangent_t b = VR_EyeTangent( view, hand + direction * farDistance );
		if ( !a.inFront || !b.inFront ) {
			continue;
		}
		const float halfA = Max( radius / a.depth, minimumHalfWidth );
		const float halfB = Max( radius / b.depth, minimumHalfWidth );
		if ( retainedSolid != NULL ) {
			VR_DrawEyeBeamQuadAA( view, a, b, halfA, halfB, 0.8f, 0.92f, 1.0f, alpha, retainedSolid );
			continue;
		}
		idVec2 step( b.x - a.x, b.y - a.y );
		if ( step.Normalize() <= 0.0f ) {
			continue;
		}
		const idVec2 across( -step.y, step.x );
		const idVec2 a0 = VR_EyeCanvasPoint( view, a.x + across.x * halfA, a.y + across.y * halfA );
		const idVec2 a1 = VR_EyeCanvasPoint( view, a.x - across.x * halfA, a.y - across.y * halfA );
		const idVec2 b0 = VR_EyeCanvasPoint( view, b.x + across.x * halfB, b.y + across.y * halfB );
		const idVec2 b1 = VR_EyeCanvasPoint( view, b.x - across.x * halfB, b.y - across.y * halfB );
		renderSystem->SetColor4( 0.8f, 0.92f, 1.0f, alpha );
		renderSystem->DrawStretchTri( a0, b1, b0, vec2_origin, vec2_origin, vec2_origin, material );
		renderSystem->DrawStretchTri( a0, a1, b1, vec2_origin, vec2_origin, vec2_origin, material );
	}
	if ( hit ) {
		const vrEyeTangent_t tip = VR_EyeTangent( view, end );
		if ( tip.inFront ) {
			if ( retainedSolid != NULL ) {
				VR_DrawEyeDiscAA( view, tip.x, tip.y, 0.0060f, 0.8f, 0.92f, 1.0f, 0.35f, retainedSolid );
			} else {
				renderSystem->SetColor4( 0.8f, 0.92f, 1.0f, 0.35f );
				VR_DrawEyeDisc( view, tip.x, tip.y, 0.0060f, material );
			}
		}
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

// Called between an eye's 3D pass and its fade, with the "_white" material.
ID_INLINE void VR_DrawAimMarker( const renderView_t &view, const vrAimMarker_t &marker, int laser, const idMaterial *material ) {
	if ( laser == VR_AIM_LASER_OFF || material == NULL || !view.asymmetricFov ) {
		return;
	}
	const idMaterial *const retainedSolid = VR_EyeAntialiasMaterial();
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );
	if ( laser == VR_AIM_LASER_BEAM ) {
		VR_DrawAimBeam( view, marker, material );
	}
	const vrEyeTangent_t spot = VR_EyeTangent( view, marker.target );
	if ( spot.inFront ) {
		// dimmer when the head can't see the target, or the shot meets nothing
		const float alpha = marker.hidden ? 0.35f : ( marker.hit ? 1.0f : 0.6f );
		if ( retainedSolid != NULL ) {
			VR_DrawEyeDiscAA( view, spot.x, spot.y, 0.0080f, 0.0f, 0.0f, 0.0f, 0.5f * alpha, retainedSolid );
			VR_DrawEyeDiscAA( view, spot.x, spot.y, 0.0050f, 1.0f, 0.15f, 0.1f, alpha, retainedSolid );
			VR_DrawEyeDiscAA( view, spot.x, spot.y, 0.0020f, 1.0f, 0.8f, 0.7f, alpha, retainedSolid );
		} else {
			renderSystem->SetColor4( 0.0f, 0.0f, 0.0f, 0.5f * alpha );
			VR_DrawEyeDisc( view, spot.x, spot.y, 0.0080f, material );
			renderSystem->SetColor4( 1.0f, 0.15f, 0.1f, alpha );
			VR_DrawEyeDisc( view, spot.x, spot.y, 0.0050f, material );
			renderSystem->SetColor4( 1.0f, 0.8f, 0.7f, alpha );
			VR_DrawEyeDisc( view, spot.x, spot.y, 0.0020f, material );
		}
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

/*
===============================================================================

	The comfort vignette (vr_comfortVignette), drawn into each eye.

	While the stick moves the player or turns them smoothly, each eye darkens
	towards its edges, where the eye notices motion the body does not feel,
	around a clear centre where the head looks (forward, a world direction):
	the same direction in both eyes, so the pair fuses at infinity even on a
	headset whose displays are canted outwards, where each eye's own axis
	points somewhere else. strength is 0..1: at 1 the clear centre narrows to
	60 degrees across and the edge goes black.

===============================================================================
*/
ID_INLINE void VR_DrawComfortVignette( const renderView_t &view, const idVec3 &forward, float strength, const idMaterial *material ) {
	if ( material == NULL || !view.asymmetricFov || !( strength > 0.01f ) ) {
		return;
	}
	const float spanX = view.fovTanRight - view.fovTanLeft;
	const float spanY = view.fovTanUp - view.fovTanDown;
	if ( !( spanX > 1e-6f ) || !( spanY > 1e-6f ) ) {
		return;
	}
	strength = Min( strength, 1.0f );
	// the head's forward in this eye's tangents: 0, 0 for an eye looking where
	// the head does
	const vrEyeTangent_t centre = VR_EyeTangent( view, view.vieworg + forward * 1024.0f );
	const float cx = centre.inFront ? centre.x : 0.0f;
	const float cy = centre.inFront ? centre.y : 0.0f;
	// tangents of the angle off the eye's axis: where the darkening starts, how
	// far it ramps, and an outer edge beyond any lens's corner
	const float clear = idMath::Tan( DEG2RAD( 58.0f - 28.0f * strength ) );
	const float ramp = 0.5f;
	const float outside = 6.0f;
	const int rings = 24;
	const int segments = 32;
	static bool unitReady = false;
	static float unitCos[segments + 1];
	static float unitSin[segments + 1];
	if ( !unitReady ) {
		for ( int i = 0; i <= segments; i++ ) {
			idMath::SinCos( idMath::TWO_PI * static_cast<float>( i ) / static_cast<float>( segments ), unitSin[i], unitCos[i] );
		}
		unitReady = true;
	}
	const float scaleX = static_cast<float>( SCREEN_WIDTH ) / spanX;
	const float scaleY = static_cast<float>( SCREEN_HEIGHT ) / spanY;
	const float baseX = ( cx - view.fovTanLeft ) * scaleX;
	const float baseY = ( view.fovTanUp - cy ) * scaleY;
	const bool previousUIViewportMode = renderSystem->GetUseUIViewportFor2D();
	renderSystem->SetUseUIViewportFor2D( false );
	idVec2 ringVerts[2][segments + 1];
	int cur = 0;
	for ( int i = 0; i <= segments; i++ ) {
		ringVerts[cur][i].Set( baseX + clear * scaleX * unitCos[i], baseY - clear * scaleY * unitSin[i] );
	}
	for ( int ring = 0; ring <= rings; ring++ ) {
		const float outer = ring < rings ? clear + ramp * static_cast<float>( ring + 1 ) / static_cast<float>( rings ) : outside;
		const int nxt = 1 - cur;
		const float ox = outer * scaleX;
		const float oy = outer * scaleY;
		for ( int i = 0; i <= segments; i++ ) {
			ringVerts[nxt][i].Set( baseX + ox * unitCos[i], baseY - oy * unitSin[i] );
		}
		// a smoothstep ramp in fine rings, so bright skies show no bands
		const float t = ( static_cast<float>( ring ) + 0.5f ) / static_cast<float>( rings );
		const float alpha = ring < rings ? strength * t * t * ( 3.0f - 2.0f * t ) : strength;
		renderSystem->SetColor4( 0.0f, 0.0f, 0.0f, alpha );
		for ( int i = 0; i < segments; i++ ) {
			// counter-clockwise in tangent space, which the 2D pass keeps
			const idVec2 &a = ringVerts[cur][i];
			const idVec2 &b = ringVerts[nxt][i];
			const idVec2 &c = ringVerts[nxt][i + 1];
			const idVec2 &d = ringVerts[cur][i + 1];
			renderSystem->DrawStretchTri( a, b, c, vec2_origin, vec2_origin, vec2_origin, material );
			renderSystem->DrawStretchTri( a, c, d, vec2_origin, vec2_origin, vec2_origin, material );
		}
		cur = nxt;
	}
	renderSystem->SetColor4( 1.0f, 1.0f, 1.0f, 1.0f );
	renderSystem->SetUseUIViewportFor2D( previousUIViewportMode );
}

#include "VRBody.h"

#endif /* !__VRSYSTEM_H__ */
