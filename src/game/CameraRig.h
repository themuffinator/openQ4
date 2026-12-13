//----------------------------------------------------------------
// CameraRig.h
//
// openQ4: the camera rig, a keyframed presentation camera for filming
// multi-view demos, client demos and levels.
//
// A rig is a text file, cameras/<name>.camrig, of keys at times after the rig
// starts. Each key places the camera at a point or in an orbit around a player
// or entity, aims it with angles, at a point or at a tracked target, and sets
// the lens: field of view, focus, aperture and focal length. Between keys the
// camera follows a centripetal Catmull-Rom spline, with optional easing, cuts,
// a handheld wobble and demo speed ramps. While a rig plays it replaces the
// view the player view would draw: no view weapon, no screen effects, every
// body visible, and the sound listener moves with it.
//
// Rig time is game time, so a fixed-rate video capture of a demo
// (com_videoTiming fixed) films the same frames on every run.
// See docs/user/camera-rig.md.
//----------------------------------------------------------------

#ifndef __GAME_CAMERARIG_H__
#define __GAME_CAMERARIG_H__

class idCameraRig {
public:
	enum { MAX_KEYS = 256 };
	enum rigEase_t { EASE_LINEAR, EASE_IN, EASE_OUT, EASE_INOUT };
	enum rigFocus_t { FOCUS_OFF, FOCUS_DISTANCE, FOCUS_TARGET, FOCUS_AUTO };

	struct rigKey_t {
		int			time;			// milliseconds after the rig starts
		int			ease;			// rigEase_t of the move that leaves this key
		bool		cut;			// jump to this key instead of moving into it
		idVec3		origin;			// the camera, unless it orbits
		idStr		orbit;			// target the camera circles; empty: origin
		idStr		pov;			// player whose own first-person view this key shows
		float		orbitRadius;
		float		orbitHeight;	// above the target's centre
		float		orbitYaw;		// degrees around the target
		bool		orbitLocal;		// yaw counts from the target's own facing
		bool		clip;			// an orbit keeps clear of walls: swings round, pulls in, widens the lens
		idAngles	angles;			// the aim, unless it looks at something
		bool		lookAtPoint;
		idVec3		lookAt;
		idStr		track;			// target the camera aims at; empty: none
		float		aimHeight;		// above the tracked target's centre
		float		roll;
		float		fov;
		int			focus;			// rigFocus_t
		float		focusDistance;
		float		fStop;
		float		focalLength;	// millimetres; 0 = from the field of view
		float		speed;			// demo speed; 0 = leave it alone
		float		shake;			// handheld wobble, degrees
	};

				idCameraRig( void );

	bool		IsActive( void ) const { return active; }
	// True while a playing rig shows a player's own first-person view (a
	// stretch between `pov` keys of that player), as set by the last Apply.
	bool		ShowsPlayerView( void ) const { return active && lastPovOnly; }
	// Milliseconds since the playing rig started, the clock its keys count on.
	int			RigTime( void ) const;
	// Replaces a computed player view while a rig plays. True when it did; a
	// player's own view it leaves (a pov stretch) still gets the rig's cuts.
	bool		Apply( renderView_t *view );
	bool		Load( const char *name );
	void		Play( const char *thenCommand );
	void		Stop( void );
	void		MapShutdown( void );

	static void	RegisterCommands( void );

private:
	bool		Parse( const char *text, int length, const char *name );
	bool		ResolveTarget( const char *name, const idVec3 &nearPoint, idVec3 &point, float &facing,
					const idEntity **entity = NULL, int *lock = NULL ) const;
	idVec3		KeyPosition( int index );
	bool		KeyAimPoint( int index, idVec3 &point );
	bool		KeyPov( int index, idVec3 &eye, idAngles &angles );
	idAngles	KeyAngles( int index, const idVec3 &position );
	void		Evaluate( int rigTime, idVec3 &origin, idAngles &angles, float &fov, float &focusDistance,
					int &focus, float &fStop, float &focalLength, float &speed, bool &povOnly, int &keyIndex );
	void		ApplyLens( bool on, float focusDistance, int focus, float fStop, float focalLength );
	void		RestoreLens( void );

	idList<rigKey_t>	keys;
	idStr		rigName;
	idStr		loadedName;		// the rig Load read, named once Play has ended any rig before it
	idStr		thenCommand;
	bool		hold;			// keep the last view after the last key
	bool		active;
	int			startTime;
	int			lastEffectsTime;
	float		lastSpeed;
	float		restoreSpeed;
	bool		lensSaved;
	idStr		savedLens[5];
	idVec3		lastPoints[2][MAX_KEYS];	// last known target points, per key (position, aim)
	int			lockedTargets[2][MAX_KEYS];	// spawn ids a class: target settled on, per key
	idVec3		lastOrigin;
	idMat3		lastAxis;
	float		lastFov;
	bool		lastPovOnly;
	int			lastKey;		// the key the last evaluation rested on or left; -1 before the first
	bool		lastCut;		// that evaluation's view is an authored cut (the rig's first view, or a cut key)
	float		orbitSwing[MAX_KEYS];		// degrees a clipped orbit swung round to a clear side
	int			orbitSwingTime[MAX_KEYS];	// game time of that swing; -1 before the first look
	float		clipScale[MAX_KEYS];		// asked-for / kept orbit distance, which widens the lens
	idVec3		orbitCenter[MAX_KEYS];		// where each orbit's subject last stood
	bool		orbitCentered[MAX_KEYS];
	float		orbitClearance[MAX_KEYS];	// how far out an orbit keeps from its subject's centre
	idVec3		lastPovEye[MAX_KEYS];
	idAngles	lastPovAngles[MAX_KEYS];
};

extern idCameraRig gameCameraRig;

#endif /* !__GAME_CAMERARIG_H__ */
