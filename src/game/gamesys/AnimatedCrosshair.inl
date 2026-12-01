// Shared SP/MP gameplay presentation. Quake 4 SDK EULA; see src/game/LICENSE.
//
// openQ4 animated crosshair.  Included once per game tree at the end of
// HitMarker.cpp: the crosshair owns the hit marker's pulse while it is drawn,
// so it reads that pulse where it lives instead of keeping a second one.

/*
===============================================================================

	Units.

	Every design is laid out on the stock 64 texel master, centred on the aim
	point, y down.  The stock art puts its ink on the axes or the diagonals,
	so angles are compass bearings: 0 is up and they run clockwise.

===============================================================================
*/
static const float	XH_MASTER				= 64.0f;
static const float	XH_HALF					= 32.0f;

// deploy and stand-down
static const float	XH_ASSEMBLE_TIME		= 0.26f;	// seconds a raised weapon's design takes to assemble
static const float	XH_COLLAPSE_TIME		= 0.11f;	// stand-down for a context cursor or a lowered weapon
static const float	XH_SWAP_TIME			= 0.07f;	// the old design leaving on a weapon change

// the aim point: what is left of a design while it is folded away
static const float	XH_AIM_TIME				= 0.08f;
static const float	XH_AIM_RADIUS			= 1.15f;

// With the hit marks docked the design keeps the player's color and takes
// only a cast of the hit's; without them the tint is the whole cue.
static const float	XH_DOCKED_TINT			= 0.3f;

// where a hit docks while the design it belongs in is not on screen
static const float	XH_LOOSE_HIT_DOCK		= 9.0f;
static const float	XH_LOOSE_HIT_SCALE		= 0.9f;

// the shot spring: stiff enough to be back before the next round of anything
// slower than the hyperblaster, loose enough to overshoot once
static const float	XH_KICK_FREQUENCY		= 30.0f;	// rad/s
static const float	XH_KICK_DAMPING			= 0.52f;
static const float	XH_KICK_IMPULSE			= 56.0f;	// velocity a shot adds: a kick of about 1 at its peak
static const float	XH_KICK_LIMIT			= 2.2f;

// only weapons that make the player wait show the wait
static const int	XH_CYCLE_MIN_INTERVAL	= 450;

static const float	XH_BUSY_SPEED			= 300.0f;	// degrees a second, reload sweep
static const float	XH_READY_FLASH_TIME		= 0.28f;
static const float	XH_STANDBY_DIM			= 0.45f;	// alpha lost while reloading or empty

// hit marks, in master units at the reference size: the marker's own numbers,
// which are in virtual units against a 32 unit crosshair
static const float	XH_HIT_UNIT				= XH_MASTER / HITMARKER_REFERENCE_CROSSHAIR;

static const idVec4	colorCrosshairAcquire( 0.97f, 0.75f, 0.0f, 1.0f );	// the stock nailgun guide ring
static const idVec4	colorCrosshairLocked( 0.90f, 0.10f, 0.05f, 1.0f );	// the stock lock guide

typedef enum {
	XH_NONE = 0,			// not animated: the cursor GUI keeps its picture
	XH_GENERIC,				// any other stock crosshair, as one piece
	XH_BLASTER,
	XH_MACHINEGUN,
	XH_SHOTGUN,
	XH_GRENADE,
	XH_NAILGUN,
	XH_ROCKET,
	XH_RAILGUN,
	XH_LIGHTNING,
	XH_NAPALM,
	XH_GAUNTLET,
	XH_CANNON,
	// the Awakening's guns: drawn from strokes, as the vehicles' designs are
	XH_FREEZE_GUN,
	XH_NAPALM_LAUNCHER,
	XH_SPIKE_GUN,
	// the vehicles' own: drawn from strokes, with no stock art behind them
	XH_WALKER_MGUN,
	XH_WALKER_ROCKETS,
	XH_TANK_CANNON,
	XH_TANK_MGUN,
	XH_TRAM_GUN,
	XH_FLATBED_GUN,
	XH_SPEEDER_MGUN,
	XH_SPEEDER_CANNON,
	XH_TURRET_CHAINGUN,
	XH_PULSE_CANNON,
	XH_SPACE_MISSILES,
	XH_DESIGN_COUNT
} xhDesign_t;

static const xhDesign_t XH_FIRST_VEHICLE = XH_WALKER_MGUN;

static const xhDesign_t XH_FIRST_STROKE = XH_FREEZE_GUN;

static bool XH_IsVehicleDesign( xhDesign_t design ) {
	return design >= XH_FIRST_VEHICLE && design < XH_DESIGN_COUNT;
}

// drawn from strokes: no stock art to find, and each stroke its own sheath
static bool XH_IsStrokeDesign( xhDesign_t design ) {
	return design >= XH_FIRST_STROKE && design < XH_DESIGN_COUNT;
}

// the freeze gun's cells as they recharge: ice forming
static const idVec4	colorCrosshairFrost( 0.62f, 0.88f, 1.0f, 1.0f );

// The Awakening's cockpit guns keep the expansion's own state colors
static const idVec4	colorCockpitAcquire( 1.0f, 1.0f, 0.0f, 1.0f );
static const idVec4	colorCockpitLocked( 0.25f, 1.0f, 0.25f, 1.0f );
static const idVec4	colorCockpitFriendly( 1.0f, 0.1f, 0.1f, 1.0f );
// barrel heat: amber at the warning, red at the limit
static const idVec4	colorCrosshairWarm( 1.0f, 0.62f, 0.10f, 1.0f );
static const idVec4	colorCrosshairHot( 0.95f, 0.16f, 0.06f, 1.0f );

// the dark sheath under a vehicle design's ink, as the stock art has under its own
static const float	XH_SHEATH				= 0.85f;
static const float	XH_SHEATH_ALPHA			= 0.6f;

// A cockpit's combiner glass.  The pane is raked back so its top is farther
// off; its ink is light on the glass, so it glows, keeps a lighter sheath and
// shows a faint second image from the glass's back face.
static const float	XH_RAKE					= 0.0016f;	// per virtual unit down: the pane's top edge is a seventh again as far
static const float	XH_RAKE_COS				= 0.96f;	// the rake foreshortens the pane's height
static const float	XH_GLOW					= 1.9f;		// how far the light spreads past the stroke
static const float	XH_GLOW_ALPHA			= 0.17f;
static const float	XH_GLASS_SHEATH_ALPHA	= 0.32f;
static const float	XH_GHOST_ALPHA			= 0.14f;
static const idVec2	XH_GHOST_OFFSET( 0.0f, 2.6f );		// the back face's image, below the front's
// The pane in virtual (640x480) units, whatever the crosshair's size: the
// walker's windscreen between its canopy struts and above the cross-bar.
static const float	XH_PANE_HALF_WIDTH		= 84.0f;
static const float	XH_PANE_TOP				= -92.0f;
static const float	XH_PANE_BOTTOM			= 44.0f;
static const float	XH_TAPE_Y				= -80.0f;	// the heading tape along the pane's top
static const float	XH_TAPE_HALF_SPAN		= 45.0f;	// degrees either side of the heading
static const float	XH_TAPE_HALF_WIDTH		= 64.0f;
// the cockpit's own display green, for a player who kept the stock white
static const idVec4	colorCockpitPhosphor( 0.62f, 1.0f, 0.55f, 1.0f );
static const float	XH_BOOT_TIME			= 0.9f;		// seconds from a cold pane to a whole one
static const float	XH_JOLT_TIME			= 0.38f;

/*
================
Where each design keeps its clear space.  The hit marks dock on the diagonals
at hitDock and bloom outward from there, scaled so they stay inside a ring
that surrounds them; the gauge radius carries the reload sweep and the clip
pips; outer is where the design ends, for the kill ring and the lock corners.
================
*/
typedef struct xhStyle_s {
	float	hitDock;		// 0: the design's own pieces are the hit marks
	float	hitScale;
	float	gauge;
	float	outer;
	float	kick;			// how hard a shot lands on this design
	float	symmetry;		// degrees a turning design can coast to and look the same; 0 is 90
	bool	ownLock;		// draws its own lock: no corners laid over it
	bool	cockpit;		// the vehicle has a canopy: the design is projected onto its glass
} xhStyle_t;

static const xhStyle_t xhStyles[ XH_DESIGN_COUNT ] = {
	{  0.0f, 1.00f,  0.0f,  0.0f, 0.0f },	// none
	{ 17.0f, 0.90f, 20.0f, 16.0f, 1.0f },	// generic
	{ 14.5f, 1.00f, 16.5f, 13.0f, 1.0f },	// blaster: marks outside the arcs
	{ 14.5f, 0.80f, 16.0f, 19.0f, 0.8f },	// machinegun: marks between the ticks
	{  9.5f, 0.90f, 11.0f,  7.5f, 1.5f },	// shotgun
	{  5.5f, 0.62f, 13.5f, 22.0f, 1.2f },	// grenade launcher, dark matter gun: marks inside the ring
	{  5.0f, 0.60f, 11.5f, 30.0f, 0.5f },	// nailgun: marks between the brackets
	{  5.0f, 0.55f, 25.5f, 29.0f, 1.3f },	// rocket launcher: marks inside the ring, gauge on the halo
	{  8.5f, 0.85f, 20.0f, 17.5f, 1.4f },	// railgun: marks between the bars
	{  0.0f, 1.00f, 10.0f, 28.0f, 0.6f },	// lightning gun: the darts are the marks
	{  6.0f, 0.60f, 13.5f, 24.5f, 1.0f },	// napalm launcher
	{ 10.5f, 0.85f, 12.5f,  8.5f, 0.6f, 120.0f },	// gauntlet: three teeth
	{  5.0f, 0.60f, 12.5f, 23.0f, 1.5f },	// vehicle cannon
	{ 16.0f, 0.70f,  0.0f, 16.0f, 0.35f },	// freeze gun: marks outside the ring of cells
	{ 10.5f, 0.60f,  0.0f, 25.0f, 1.0f },	// napalm launcher: marks inside the gear
	{  8.0f, 0.80f,  0.0f, 19.0f, 1.4f },	// spike gun: marks off the axes the spike and barbs keep
	{  5.5f, 0.60f,  0.0f, 15.0f, 0.6f, 0.0f, false, true },	// walker machinegun: marks inside the rails
	{  5.5f, 0.55f,  0.0f, 18.0f, 1.2f, 60.0f, true, true },	// walker rocket pod: marks inside the salvo
	{  9.0f, 0.80f,  0.0f, 26.0f, 1.5f },	// hover tank cannon: marks between the bars and the ladder
	{  6.0f, 0.60f,  0.0f, 14.5f, 0.6f, 120.0f },	// hover tank machinegun: marks between the prongs
	{  4.5f, 0.55f,  0.0f, 19.0f, 0.5f, 180.0f },	// tram gun: marks inside the fangs
	{ 10.5f, 0.70f,  0.0f, 18.0f, 0.8f },	// flatbed gun: marks off the diamond's edges
	{  6.0f, 0.65f,  0.0f, 19.0f, 0.6f },	// speeder bike machinegun: marks between the chevrons
	{ 12.5f, 0.80f,  0.0f, 19.0f, 1.3f },	// speeder bike cannon: marks outside the ring
	{  5.0f, 0.60f,  0.0f, 18.0f, 0.6f, 120.0f },	// chaingun turret: marks inside the barrels' ring
	{  5.5f, 0.60f,  0.0f, 22.0f, 0.6f, 90.0f, true },	// pulse cannon: marks inside the corners
	{  8.0f, 0.75f,  0.0f, 26.0f, 1.0f, 90.0f, true }	// space missiles: marks inside the lock box
};

/*
===============================================================================

	Canvas.

	Everything is a parallelogram handed to rvHudPrimitives.  The retained
	renderer rasterises each one with exact pixel coverage: a "_white" quad is
	an antialiased box at any angle, and a quad that names a crosshair
	material draws the window of that design's vector art its texture
	coordinates select, clipped to the quad.  That clip is what lets a piece
	of a stock design move on its own.

===============================================================================
*/
class xhCanvas {
public:
	void				Begin( float size, const idVec4 &tint );
	void				End( void ) { prims.Draw( "native/crosshair" ); }
	int					Quads( void ) const { return prims.Num(); }

	idVec4				Ink( float alpha ) const { return idVec4( tint.x, tint.y, tint.z, tint.w * alpha ); }
	idVec4				Shade( float alpha ) const { return idVec4( 0.0f, 0.0f, 0.0f, tint.w * alpha ); }
	static idVec2		Bearing( float degrees ) { const float a = DEG2RAD( degrees ); return idVec2( idMath::Sin( a ), -idMath::Cos( a ) ); }

	void				Box( const idVec2 &center, const idVec2 &along, float halfLength, float halfWidth, const idVec4 &color );
	void				Line( const idVec2 &from, const idVec2 &to, float width, const idVec4 &color );
	void				Spoke( float bearing, float inner, float outer, float width, const idVec4 &color );
	void				Arc( float radius, float thickness, float from, float to, const idVec4 &color );
	void				Disc( const idVec2 &center, float radius, const idVec4 &color );
	void				Art( const idMaterial *material, float x0, float y0, float x1, float y1,
							 float degrees, float scale, const idVec2 &offset, const idVec4 &color );

	float				pixel;			// master units to one physical pixel

	// A cockpit's combiner glass: the canvas is a pane raked back from the
	// eye, so its top lies farther off than its bottom and every point is
	// drawn through that perspective.  The aim point, the pane's centre, stays
	// where it was.  shift moves the whole pane (a jolt); a box whose centre
	// lies below reveal is not drawn yet (the boot scan).
	float				rake;			// per virtual unit down: how much nearer the pane is
	float				Unit( void ) const { return unit; }	// virtual units to one master unit
	idVec2				shift;
	float				reveal;

private:
	idVec2				ToScreen( const idVec2 &point ) const {
		const idVec2 p = point + shift;
		if ( rake == 0.0f ) {
			return idVec2( HITMARKER_CENTER_X + p.x * unit * xScale, HITMARKER_CENTER_Y + p.y * unit * yScale );
		}
		const float depth = Max( 0.25f, 1.0f - rake * p.y * unit );
		return idVec2( HITMARKER_CENTER_X + p.x * unit * xScale / depth, HITMARKER_CENTER_Y + p.y * XH_RAKE_COS * unit * yScale / depth );
	}

	rvHudPrimitives		prims;
	idVec4				tint;
	float				unit;			// virtual units to one master unit
	float				xScale;
	float				yScale;
	const idMaterial *	white = NULL;
};

/*
================
xhCanvas::Begin
================
*/
void xhCanvas::Begin( float size, const idVec4 &crosshairColor ) {
	tint = crosshairColor;
	unit = size / XH_MASTER;
	HitMarkerAspect( xScale, yScale );

	const float screenHeight = Max( 1.0f, (float)renderSystem->GetScreenHeight() );
	pixel = (float)SCREEN_HEIGHT / ( screenHeight * unit * yScale );

	rake = 0.0f;
	shift.Zero();
	reveal = idMath::INFINITY;

	// Looked up every frame, never kept: the canvas is a function-local static,
	// and where the module stays mapped across a game reload (Apple builds) a
	// kept pointer named a material the reload had freed (found by openQ4-ios).
	white = declManager->FindMaterial( "_white" );
	prims.Clear();
	prims.Reserve( 256 );
}

/*
================
xhCanvas::Box

Never thinner than a physical pixel: the stock's one texel strokes fall below
that at the small sizes and shimmer away.
================
*/
void xhCanvas::Box( const idVec2 &center, const idVec2 &along, float halfLength, float halfWidth, const idVec4 &color ) {
	if ( color.w <= 0.004f || halfLength <= 0.0f || center.y > reveal ) {
		return;
	}
	halfWidth = Max( halfWidth, 0.5f * pixel );

	const idVec2	lengthways = along * halfLength;
	const idVec2	across = idVec2( -along.y, along.x ) * halfWidth;
	idVec2			corners[ 4 ];

	corners[ 0 ] = ToScreen( center - lengthways - across );
	corners[ 1 ] = ToScreen( center + lengthways - across );
	corners[ 2 ] = ToScreen( center + lengthways + across );
	corners[ 3 ] = ToScreen( center - lengthways + across );

	prims.Quad( corners, idVec4( 0.0f, 0.0f, 0.0f, 0.0f ), color, white );
}

/*
================
xhCanvas::Line
================
*/
void xhCanvas::Line( const idVec2 &from, const idVec2 &to, float width, const idVec4 &color ) {
	idVec2 along = to - from;
	const float length = along.Length();
	if ( length < 0.001f ) {
		return;
	}
	along *= 1.0f / length;
	Box( ( from + to ) * 0.5f, along, 0.5f * length, 0.5f * width, color );
}

/*
================
xhCanvas::Spoke

A radial stroke between two radii on a bearing.
================
*/
void xhCanvas::Spoke( float bearing, float inner, float outer, float width, const idVec4 &color ) {
	if ( outer <= inner ) {
		return;
	}
	const idVec2 direction = Bearing( bearing );
	Box( direction * ( 0.5f * ( inner + outer ) ), direction, 0.5f * ( outer - inner ), 0.5f * width, color );
}

/*
================
xhCanvas::Arc

A chain of boxes laid along the circle.  Each one is as long as the chord of
the outer edge, so the outside never shows a notch; the price is a sliver of
overlap on the inside, which only a translucent stroke can show, so those are
cut finer until the sliver is under half a pixel.
================
*/
void xhCanvas::Arc( float radius, float thickness, float from, float to, const idVec4 &color ) {
	const float sweep = to - from;
	if ( color.w <= 0.004f || sweep <= 0.05f || radius <= 0.0f ) {
		return;
	}

	const float radiusPixels = Max( 1.0f, radius / pixel );
	float step = RAD2DEG( 2.0f * idMath::ACos( 1.0f - 0.2f / radiusPixels ) );
	step = idMath::ClampFloat( 5.0f, 30.0f, step );
	if ( color.w < 0.98f ) {
		step = Min( step, 8.0f );
	}

	const int count = Max( 1, (int)idMath::Ceil( sweep / step ) );
	step = sweep / (float)count;

	const float halfLength = ( radius + 0.5f * thickness ) * idMath::Tan( DEG2RAD( 0.5f * step ) );
	for ( int i = 0; i < count; i++ ) {
		const float		middle = from + ( (float)i + 0.5f ) * step;
		const idVec2	direction = Bearing( middle );
		const idVec2	tangent( -direction.y, direction.x );

		Box( direction * radius, tangent, halfLength, 0.5f * thickness, color );
	}
}

/*
================
xhCanvas::Disc

Four boxes across the octagon's opposite edges, or two crossed squares once
it is too small for the difference to show.
================
*/
void xhCanvas::Disc( const idVec2 &center, float radius, const idVec4 &color ) {
	if ( radius <= 0.0f ) {
		return;
	}
	if ( radius < 2.5f * pixel ) {
		radius = Max( radius, 0.75f * pixel );
		Box( center, idVec2( 1.0f, 0.0f ), radius * 0.86f, radius * 0.86f, color );
		Box( center, idVec2( HITMARKER_DIAGONAL, HITMARKER_DIAGONAL ), radius * 0.86f, radius * 0.86f, color );
		return;
	}
	const float edge = radius * 0.41421356f;	// tan( 22.5 )
	for ( int i = 0; i < 4; i++ ) {
		Box( center, Bearing( 45.0f * (float)i ), radius, edge, color );
	}
}

/*
================
xhCanvas::Art

One window of a design's art, turned and scaled about the aim point and then
moved.  The window is in master units from the centre.
================
*/
void xhCanvas::Art( const idMaterial *material, float x0, float y0, float x1, float y1,
					float degrees, float scale, const idVec2 &offset, const idVec4 &color ) {
	if ( material == NULL || color.w <= 0.004f || scale <= 0.0f ) {
		return;
	}

	const float		angle = DEG2RAD( degrees );
	const float		c = idMath::Cos( angle ) * scale;
	const float		s = idMath::Sin( angle ) * scale;
	const idVec2	source[ 4 ] = { idVec2( x0, y0 ), idVec2( x1, y0 ), idVec2( x1, y1 ), idVec2( x0, y1 ) };
	idVec2			corners[ 4 ];

	for ( int i = 0; i < 4; i++ ) {
		corners[ i ] = ToScreen( idVec2( source[ i ].x * c - source[ i ].y * s, source[ i ].x * s + source[ i ].y * c ) + offset );
	}

	prims.Quad( corners, idVec4( ( x0 + XH_HALF ) / XH_MASTER, ( y0 + XH_HALF ) / XH_MASTER,
								 ( x1 + XH_HALF ) / XH_MASTER, ( y1 + XH_HALF ) / XH_MASTER ), color, material );
}

/*
===============================================================================

	State.

	One crosshair on screen, so one record.  The weapon's signals are levels;
	everything the eye follows is this record easing toward them, which is
	what turns a state change into a transition.

===============================================================================
*/
typedef struct xhState_s {
	int					lastTime;			// presentation clock of the last drawn frame
	xhDesign_t			design;				// the design on screen
	const idMaterial *	material;			// its stock art
	int					weaponKey;
	float				deploy;				// 0 folded away .. 1 assembled
	float				aim;				// 0..1 a combat crosshair is the cursor: the aim point is marked

	float				kick;				// the shot spring
	float				kickVelocity;
	int					lastNextAttack;
	int					shotTime;			// game time of the last shot
	float				shotSeconds;		// the same moment on the drawn clock, which is what moves the pieces
	int					shotInterval;		// how long that shot makes the weapon wait
	bool				cycling;
	float				readyFlash;

	float				fire;
	float				reload;
	float				empty;
	float				zoom;
	float				charge;
	float				lastCharge;			// as the weapon last reported it
	float				spin;
	float				lock;
	float				lockFlash;
	float				spinPhase;			// degrees
	float				busyPhase;			// degrees
	int					lastClip;
	float				clipPop;
	float				seconds;			// running clock for the few things that pulse

	// the vehicles' guns
	int					shots;				// counted, so twin guns can take turns
	float				sustain;			// 0..1 how long the trigger has been held through fire: spool and spread
	float				heat;
	bool				hasHeat;
	float				overheat;
	float				friendly;
	float				range;				// 0..1 out of reach

	// a weapon's own store: the freeze gun's cell, the napalm launcher's fuel
	float				tank;
	bool				hasTank;
} xhState_t;

static xhState_t	xhState;
static bool			xhOwnsMarker = false;	// the crosshair drew the hit marker's pulse this frame
static bool			xhWasEnabled = false;
static bool			xhToggled = false;
static idDict		xhTest;					// testCrosshair overrides
static int			xhTestShot = 0;

// testCrosshair profile: what a drawn frame costs on the CPU, the game's
// part and the interface's (DrawHudPrimitives: compile, upload, submit)
typedef struct xhProfile_s {
	int				frames;				// still to measure
	int				measured;
	idList<double>	total;
	idList<double>	submit;
	int				quads;
} xhProfile_t;
static xhProfile_t	xhProfile;

// idList's own comparison subtracts and truncates to int, which leaves a
// list of fractions of a millisecond unsorted
static int XH_CompareMilliseconds( const double *a, const double *b ) {
	return ( *a < *b ) ? -1 : ( ( *a > *b ) ? 1 : 0 );
}

static double XH_Percentile( idList<double> &values, float fraction ) {
	values.Sort( XH_CompareMilliseconds );
	const int index = idMath::ClampInt( 0, values.Num() - 1, (int)idMath::Ceil( fraction * values.Num() ) - 1 );
	return values[ index ];
}

static void XH_ProfileFrame( double total, double submit, int quads ) {
	xhProfile_t &p = xhProfile;
	if ( p.frames <= 0 ) {
		return;
	}
	p.total.Append( total );
	p.submit.Append( submit );
	p.quads += quads;
	p.measured++;
	if ( --p.frames > 0 ) {
		return;
	}
	double sumTotal = 0.0, sumSubmit = 0.0;
	for ( int i = 0; i < p.measured; i++ ) {
		sumTotal += p.total[ i ];
		sumSubmit += p.submit[ i ];
	}
	gameLocal.Printf( "XH_PROFILE frames=%d quads_mean=%.1f total_mean_ms=%.4f total_p50_ms=%.4f total_p95_ms=%.4f total_max_ms=%.4f "
					  "submit_mean_ms=%.4f game_mean_ms=%.4f\n",
					  p.measured, (float)p.quads / p.measured, sumTotal / p.measured,
					  XH_Percentile( p.total, 0.5f ), XH_Percentile( p.total, 0.95f ), XH_Percentile( p.total, 1.0f ),
					  sumSubmit / p.measured, ( sumTotal - sumSubmit ) / p.measured );
	p.total.Clear();
	p.submit.Clear();
	p.measured = 0;
	p.quads = 0;
}

/*
================
Easing
================
*/
static float XH_Approach( float value, float target, float step ) {
	if ( value < target ) {
		return Min( target, value + step );
	}
	return Max( target, value - step );
}

static float XH_EaseOut( float x ) {
	const float r = 1.0f - idMath::ClampFloat( 0.0f, 1.0f, x );
	return 1.0f - r * r * r;
}

static float XH_EaseInOut( float x ) {
	x = idMath::ClampFloat( 0.0f, 1.0f, x );
	return x * x * ( 3.0f - 2.0f * x );
}

// overshoots by about a tenth before it settles: the snap of a part seating
static float XH_EaseBack( float x ) {
	const float r = idMath::ClampFloat( 0.0f, 1.0f, x ) - 1.0f;
	return 1.0f + r * r * ( 2.70158f * r + 1.70158f );
}

static float XH_Lerp( float from, float to, float f ) {
	return from + ( to - from ) * f;
}

static idVec4 XH_Mix( const idVec4 &from, const idVec4 &to, float f ) {
	return idVec4( XH_Lerp( from.x, to.x, f ), XH_Lerp( from.y, to.y, f ), XH_Lerp( from.z, to.z, f ), XH_Lerp( from.w, to.w, f ) );
}

// a repeatable flicker for the lightning gun's darts: no state, no idRandom
static float XH_Flicker( int slot, int time ) {
	unsigned int h = (unsigned int)( time / 33 ) * 2654435761u + (unsigned int)slot * 40503u;
	h ^= h >> 13;
	h *= 2246822519u;
	h ^= h >> 16;
	return ( (float)( h & 0xffff ) / 32767.5f ) - 1.0f;
}

/*
================
XH_ClassifyMaterial
================
*/
static xhDesign_t XH_ClassifyMaterial( const char *name ) {
	static const struct {
		const char *	suffix;
		xhDesign_t		design;
	} known[] = {
		{ "crosshair_blaster",			XH_BLASTER },
		{ "crosshair_machinegun",		XH_MACHINEGUN },
		{ "crosshair_shotgun",			XH_SHOTGUN },
		{ "crosshair_grenadelauncher",	XH_GRENADE },
		{ "crosshair_nailgun",			XH_NAILGUN },
		{ "crosshair_rocketlauncher",	XH_ROCKET },
		{ "crosshair_railgun",			XH_RAILGUN },
		{ "crosshair_lightninggun",		XH_LIGHTNING },
		{ "crosshair_napalm",			XH_NAPALM },
		{ "crosshair_gauntlet",			XH_GAUNTLET },
		{ "vehicle_cannon",				XH_CANNON }
	};
	static const char *folder = "gfx/guis/crosshairs/";

	if ( name == NULL || idStr::Icmpn( name, folder, idStr::Length( folder ) ) != 0 ) {
		// a mod's own picture: the retained renderer has no vector art for it
		return XH_NONE;
	}

	idStr leaf = name + idStr::Length( folder );
	leaf.StripFileExtension();

	for ( int i = 0; i < (int)( sizeof( known ) / sizeof( known[ 0 ] ) ); i++ ) {
		if ( !leaf.Icmp( known[ i ].suffix ) ) {
			return known[ i ].design;
		}
	}
	// The Awakening's lock-on reticule changes its own art with the lock
	if ( !idStr::Icmpn( leaf.c_str(), "aa_space", 8 ) || !idStr::Icmpn( leaf.c_str(), "aa-space", 8 ) ) {
		return XH_NONE;
	}
	if ( !idStr::Icmpn( leaf.c_str(), "crosshair_", 10 ) ) {
		return XH_GENERIC;
	}
	return XH_NONE;
}

/*
================
XH_ClassifyVehicle

The crosshair a vehicle's gun wears.  Stock vehicles borrow the infantry
weapons' pictures, three of them the machinegun's, so the design goes by the
vehicle and by the gun's ammunition, which tells one gun of a vehicle from
another.  A gun's def can name a design outright with "animatedCrosshair",
or "stock" for its own picture.  Anything else keeps its picture's design.
================
*/
static xhDesign_t XH_ClassifyVehicle( const char *vehicleClass, const char *ammo, const char *named ) {
	static const struct {
		const char *	name;
		xhDesign_t		design;
	} names[] = {
		{ "walker_mgun",		XH_WALKER_MGUN },
		{ "walker_rockets",		XH_WALKER_ROCKETS },
		{ "tank_cannon",		XH_TANK_CANNON },
		{ "tank_mgun",			XH_TANK_MGUN },
		{ "tram_gun",			XH_TRAM_GUN },
		{ "flatbed_gun",		XH_FLATBED_GUN },
		{ "speeder_mgun",		XH_SPEEDER_MGUN },
		{ "speeder_cannon",		XH_SPEEDER_CANNON },
		{ "turret_chaingun",	XH_TURRET_CHAINGUN },
		{ "pulse_cannon",		XH_PULSE_CANNON },
		{ "space_missiles",		XH_SPACE_MISSILES }
	};
	// vehicle classname prefix, the gun's hitscan or projectile prefix (NULL: any)
	static const struct {
		const char *	vehicle;
		const char *	ammo;
		xhDesign_t		design;
	} fitted[] = {
		{ "vehicle_walker",					"hitscan_walker_bullet",		XH_WALKER_MGUN },
		{ "vehicle_walker",					"projectile_walker_rocket",		XH_WALKER_ROCKETS },
		{ "vehicle_gev",					"projectile_gev_main",			XH_TANK_CANNON },
		{ "vehicle_gev",					"hitscan_gev_bullet",			XH_TANK_MGUN },
		{ "vehicle_tram",					"hitscan_vehicle_tramgun",		XH_TRAM_GUN },
		{ "vehicle_flatbed",				"hitscan_vehicle_flatbed",		XH_FLATBED_GUN },
		{ "vehicle_speederbike",			"projectile_speederbike_main",	XH_SPEEDER_CANNON },
		{ "vehicle_speederbike",			"hitscan_speederbike_bullet",	XH_SPEEDER_MGUN },
		{ "vehicle_q4x_turret_chaingun",	NULL,							XH_TURRET_CHAINGUN },
		{ "vehicle_turret_chaingun",		NULL,							XH_TURRET_CHAINGUN }
	};

	if ( named != NULL && named[ 0 ] != '\0' ) {
		for ( int i = 0; i < (int)( sizeof( names ) / sizeof( names[ 0 ] ) ); i++ ) {
			if ( !idStr::Icmp( named, names[ i ].name ) ) {
				return names[ i ].design;
			}
		}
		// "stock", or a name this build does not know: the picture's design
		return XH_NONE;
	}
	if ( vehicleClass == NULL || vehicleClass[ 0 ] == '\0' ) {
		return XH_NONE;
	}
	for ( int i = 0; i < (int)( sizeof( fitted ) / sizeof( fitted[ 0 ] ) ); i++ ) {
		if ( idStr::Icmpn( vehicleClass, fitted[ i ].vehicle, idStr::Length( fitted[ i ].vehicle ) ) != 0 ) {
			continue;
		}
		if ( fitted[ i ].ammo == NULL ||
			 ( ammo != NULL && !idStr::Icmpn( ammo, fitted[ i ].ammo, idStr::Length( fitted[ i ].ammo ) ) ) ) {
			return fitted[ i ].design;
		}
	}
	return XH_NONE;
}

/*
================
XH_ClassifyWeapon

The crosshair a weapon in hand wears in place of its picture.  The
Awakening's guns borrow stock pictures (the freeze gun the blaster's, the
napalm launcher the rocket launcher's, the core cannon the grenade launcher's), so
the design goes by the weapon's def; its gauntlet names the shotgun's picture
and gets the gauntlet's design back.  A def can name a design outright with
"animatedCrosshair", or "stock" for its own picture.
================
*/
static xhDesign_t XH_ClassifyWeapon( const char *weaponClass, const char *named ) {
	static const struct {
		const char *	name;
		xhDesign_t		design;
	} names[] = {
		{ "freeze_gun",		XH_FREEZE_GUN },
		{ "napalm_launcher",	XH_NAPALM_LAUNCHER },
		{ "goob_gun",		XH_NAPALM_LAUNCHER },	// its def's name
		{ "spike_gun",		XH_SPIKE_GUN },
		{ "gauntlet",		XH_GAUNTLET }
	};
	// weapon def prefix: the multiplayer defs add "_mp"
	static const struct {
		const char *	weapon;
		xhDesign_t		design;
	} fitted[] = {
		{ "weapon_freezegun",	XH_FREEZE_GUN },
		{ "weapon_goobgun",		XH_NAPALM_LAUNCHER },	// the napalm launcher
		{ "weapon_spikegun",	XH_SPIKE_GUN },
		{ "weapon_gauntlet",	XH_GAUNTLET }
	};

	if ( named != NULL && named[ 0 ] != '\0' ) {
		for ( int i = 0; i < (int)( sizeof( names ) / sizeof( names[ 0 ] ) ); i++ ) {
			if ( !idStr::Icmp( named, names[ i ].name ) ) {
				return names[ i ].design;
			}
		}
		// "stock", or a name this build does not know: the picture's design
		return XH_NONE;
	}
	if ( weaponClass == NULL || weaponClass[ 0 ] == '\0' ) {
		return XH_NONE;
	}
	for ( int i = 0; i < (int)( sizeof( fitted ) / sizeof( fitted[ 0 ] ) ); i++ ) {
		if ( !idStr::Icmpn( weaponClass, fitted[ i ].weapon, idStr::Length( fitted[ i ].weapon ) ) ) {
			return fitted[ i ].design;
		}
	}
	return XH_NONE;
}

/*
================
XH_LookupDesign

The weapon in hand names the same design frame after frame, so the last
answer is kept with what it was asked: the lookup costs a few compares, not
a search.
================
*/
typedef struct xhDesignCache_s {
	idStr				name;
	idStr				weaponClass;
	idStr				weaponDesign;
	idStr				vehicleClass;
	idStr				vehicleAmmo;
	idStr				vehicleDesign;
	bool				vehicle;
	xhDesign_t			design;
	const idMaterial *	material;
	bool				valid;
} xhDesignCache_t;
static xhDesignCache_t xhDesignCache;

static const xhDesignCache_t &XH_LookupDesign( const crosshairSignals_t &signals ) {
	xhDesignCache_t &cache = xhDesignCache;
	const bool vehicle = signals.vehicle;
	const char *name = ( signals.design != NULL ) ? signals.design : "";
	const char *weaponClass = ( !vehicle && signals.weaponClass != NULL ) ? signals.weaponClass : "";
	const char *weaponDesign = ( !vehicle && signals.weaponDesign != NULL ) ? signals.weaponDesign : "";
	const char *vehicleClass = ( vehicle && signals.vehicleClass != NULL ) ? signals.vehicleClass : "";
	const char *vehicleAmmo = ( vehicle && signals.vehicleAmmo != NULL ) ? signals.vehicleAmmo : "";
	const char *vehicleDesign = ( vehicle && signals.vehicleDesign != NULL ) ? signals.vehicleDesign : "";
	if ( !cache.valid || cache.vehicle != vehicle || cache.name.Icmp( name ) != 0 ||
		 cache.weaponClass.Icmp( weaponClass ) != 0 || cache.weaponDesign.Icmp( weaponDesign ) != 0 ||
		 cache.vehicleClass.Icmp( vehicleClass ) != 0 || cache.vehicleAmmo.Icmp( vehicleAmmo ) != 0 ||
		 cache.vehicleDesign.Icmp( vehicleDesign ) != 0 ) {
		cache.name = name;
		cache.vehicle = vehicle;
		cache.weaponClass = weaponClass;
		cache.weaponDesign = weaponDesign;
		cache.vehicleClass = vehicleClass;
		cache.vehicleAmmo = vehicleAmmo;
		cache.vehicleDesign = vehicleDesign;
		cache.design = vehicle ? XH_ClassifyVehicle( vehicleClass, vehicleAmmo, vehicleDesign ) : XH_ClassifyWeapon( weaponClass, weaponDesign );
		if ( cache.design == XH_NONE ) {
			cache.design = XH_ClassifyMaterial( name );
		}
		// the designs drawn from strokes have no art to find
		cache.material = ( cache.design != XH_NONE && !XH_IsStrokeDesign( cache.design ) ) ? declManager->FindMaterial( name ) : NULL;
		cache.valid = true;
	}
	return cache;
}

/*
================
XH_CrosshairColor

g_crosshairColor, parsed again only when its text changes.
================
*/
static const idVec4 &XH_CrosshairColor( void ) {
	static idStr	text;
	static idVec4	color( 1.0f, 1.0f, 1.0f, 1.0f );
	static bool		parsed = false;
	const char *current = g_crosshairColor.GetString();
	if ( !parsed || text.Cmp( current ) != 0 ) {
		text = current;
		color.Set( 1.0f, 1.0f, 1.0f, 1.0f );
		sscanf( current, "%f %f %f %f", &color.x, &color.y, &color.z, &color.w );
		parsed = true;
	}
	return color;
}

/*
===============================================================================

	The frame a design draws from: the eased state, the hit pulse and the
	colors, worked out once.

===============================================================================
*/
typedef struct xhFrame_s {
	float	open;			// deploy, linear
	float	seat;			// deploy with the overshoot of a part seating
	float	slide;			// deploy eased out, for travel
	float	alpha;			// overall
	float	aim;			// the aim point's presence, whatever the design is doing
	float	kick;
	float	fire;
	float	reload;
	float	empty;
	float	standby;		// the larger of reload and empty
	float	zoom;
	float	charge;
	float	spin;
	float	spinPhase;
	float	lock;
	float	lockFlash;
	float	cycle;			// 1 ready .. 0 just fired, for weapons that make the player wait
	float	ready;			// flash as the wait ends
	float	punch;			// hit: a quick squeeze
	float	hitMix;			// hit: how far the ink goes to the hit color
	idVec4	hitColor;
	bool	hitMarks;		// hud_hitMarker: the docked marks as well as the reaction
	bool	kill;
	float	hitExpansion;
	float	hitAlpha;
	int		hitTier;
	float	motion;			// 1, or 0 under reduced motion
	float	pulse;			// 1, or 0 under reduced flashing or reduced motion
	int		time;			// game time
	float	seconds;
	int		shotAge;		// ms since the last shot
	int		shots;			// shots since the design came up
	float	sustain;		// held fire, slowly: the spool and the spread
	float	heat;
	bool	hasHeat;		// the gun reports barrel heat
	float	overheat;
	float	friendly;
	float	range;			// out of reach
	float	tank;			// how full the weapon's own store is
	bool	hasTank;
} xhFrame_t;

static idVec4 XH_Ink( const xhCanvas &canvas, const xhFrame_t &f, float alpha ) {
	idVec4 ink = canvas.Ink( alpha * f.alpha );
	if ( f.hitMix > 0.0f ) {
		const float a = ink.w;
		ink = XH_Mix( ink, f.hitColor, f.hitMix );
		ink.w = a;
	}
	return ink;
}

static idVec4 XH_Shade( const xhCanvas &canvas, const xhFrame_t &f, float alpha ) {
	return canvas.Shade( alpha * f.alpha );
}

/*
===============================================================================

	Designs.

===============================================================================
*/

/*
================
XH_DrawBlaster

Four arcs of a white rim over a dark band, a haloed dot.  The arcs are the
moving part: they sweep into place, jump apart on a shot, and wind shut into
an unbroken ring as the blaster charges.  The hyperblaster turns them with
its barrels.
================
*/
static void XH_DrawBlaster( xhCanvas &canvas, const xhFrame_t &f ) {
	const float charge = XH_EaseInOut( f.charge );
	const float halfGap = idMath::ClampFloat( 0.0f, 40.0f,
		4.8f * ( 1.0f - charge ) + 7.0f * Max( 0.0f, f.kick ) + 9.0f * f.standby );
	const float half = ( 45.0f - halfGap ) * f.slide;
	const float turn = -90.0f * ( 1.0f - f.slide ) + 90.0f * charge + f.spinPhase + 45.0f * XH_EaseInOut( f.standby );
	const float radius = 1.0f + 0.55f * ( 1.0f - f.slide ) + 0.14f * f.kick - 0.12f * charge
						 - 0.10f * f.punch + 0.06f * f.spin + 0.10f * f.standby;

	for ( int i = 0; i < 4; i++ ) {
		const float middle = 45.0f + 90.0f * (float)i + turn;

		canvas.Arc( 9.1f * radius, 3.2f, middle - half, middle + half, XH_Shade( canvas, f, 0.66f ) );
		canvas.Arc( 11.7f * radius, 2.0f, middle - half, middle + half, XH_Ink( canvas, f, 1.0f ) );
	}

	// held at full charge: one thin ring breathing outside the closed arcs
	if ( f.charge > 0.97f ) {
		const float breath = f.pulse * ( 0.5f + 0.5f * idMath::Sin( f.seconds * 12.0f ) );
		canvas.Arc( 13.9f + 0.7f * breath * f.motion, 0.9f, 0.0f, 360.0f, XH_Ink( canvas, f, 0.45f + 0.25f * breath ) );
	}

	canvas.Disc( vec2_origin, 3.0f * f.seat, XH_Shade( canvas, f, 0.45f ) );
	canvas.Disc( vec2_origin, 1.15f * f.seat, XH_Ink( canvas, f, 1.0f ) );
}

/*
================
XH_DrawMachinegun

A ring, four ticks crossing it and a dot.  The ring draws itself in; the
ticks are the bloom, walking out under sustained fire and back as it stops,
and drawing in to the ring when the weapon is sighted.  Out of ammunition
they turn onto the diagonals: an X where the cross was.
================
*/
static void XH_DrawMachinegun( xhCanvas &canvas, const xhFrame_t &f ) {
	const float radius = 1.0f + 0.05f * f.kick - 0.05f * f.punch - 0.16f * f.zoom + 0.06f * f.standby;
	const float sweep = 360.0f * f.slide;

	canvas.Arc( 9.25f * radius, 3.5f, 0.0f, sweep, XH_Shade( canvas, f, 0.79f ) );
	canvas.Arc( 12.0f * radius, 2.0f, 0.0f, sweep, XH_Ink( canvas, f, 1.0f ) );

	const float travel = 3.0f * f.kick + 2.4f * f.fire - 3.5f * f.zoom + 12.0f * ( 1.0f - f.slide );
	const float length = 12.0f * ( 1.0f - 0.45f * f.standby );
	const float turn = 45.0f * XH_EaseInOut( f.empty );

	for ( int i = 0; i < 4; i++ ) {
		canvas.Spoke( 90.0f * (float)i + turn, 7.0f + travel, 7.0f + travel + length, 2.0f, XH_Ink( canvas, f, f.open ) );
	}

	canvas.Disc( vec2_origin, 1.05f * f.seat, XH_Ink( canvas, f, 1.0f ) );
}

/*
================
XH_DrawShotgun

A small ring with a clear centre.  A shot throws it wide and sends a thin
echo out to the edge of the pattern; the pump brings it back.
================
*/
static void XH_DrawShotgun( xhCanvas &canvas, const xhFrame_t &f ) {
	const float radius = f.seat * ( 1.0f + 0.55f * f.kick + 0.12f * f.standby ) - 0.10f * f.punch;

	canvas.Arc( 4.0f * radius, 2.0f, 0.0f, 360.0f, XH_Shade( canvas, f, 0.80f ) );
	canvas.Arc( 6.0f * radius, 2.0f, 0.0f, 360.0f, XH_Ink( canvas, f, 1.0f ) );

	if ( f.shotAge >= 0 && f.shotAge < 380 && f.motion > 0.5f ) {
		const float age = (float)f.shotAge / 380.0f;
		canvas.Arc( 7.5f + 11.0f * XH_EaseOut( age ), 1.0f, 0.0f, 360.0f, XH_Ink( canvas, f, 0.5f * ( 1.0f - age ) * ( 1.0f - age ) ) );
	}
}

/*
================
XH_DrawRocket

A ring over a dark band, four outer ticks, a dot and a faint halo.  The halo
is the stock design's own, put to work: it sweeps round as the launcher
cycles and closes when the next rocket is ready.
================
*/
static void XH_DrawRocket( xhCanvas &canvas, const xhFrame_t &f ) {
	const float radius = 1.0f + 0.05f * f.kick - 0.04f * f.punch + 0.04f * f.standby;
	const float half = 180.0f * f.slide;

	canvas.Arc( 21.2f * radius, 0.9f, -half, half, XH_Shade( canvas, f, 0.45f ) );
	canvas.Arc( 17.0f * radius, 4.0f, -half, half, XH_Shade( canvas, f, 0.78f ) );
	canvas.Arc( 20.0f * radius, 2.0f, -half, half, XH_Ink( canvas, f, 1.0f ) );

	const float travel = 3.0f * f.kick + 10.0f * ( 1.0f - f.slide );
	const float turn = 45.0f * XH_EaseInOut( f.empty );
	for ( int i = 0; i < 4; i++ ) {
		canvas.Spoke( 90.0f * (float)i + turn, 21.0f + travel, 29.0f + travel, 2.0f, XH_Ink( canvas, f, f.open ) );
	}

	if ( f.reload < 0.02f ) {
		if ( f.cycle < 1.0f ) {
			canvas.Arc( 25.5f, 1.1f, 0.0f, 360.0f * f.cycle, XH_Ink( canvas, f, 0.55f ) );
		} else {
			canvas.Arc( 25.5f, 1.1f, 0.0f, 360.0f * f.slide, XH_Ink( canvas, f, 0.14f + 0.5f * f.ready ) );
		}
	}

	canvas.Disc( vec2_origin, 1.05f * f.seat, XH_Ink( canvas, f, 0.7f ) );
}

/*
================
XH_DrawRailgun

Four outlined bars and a small plus.  The shot throws the bars out and the
capacitor draws them back: they are home when the next slug is.
================
*/
static void XH_DrawRailgun( xhCanvas &canvas, const xhFrame_t &f ) {
	const float wait = 1.0f - f.cycle;
	const float travel = 7.0f * wait * idMath::Sqrt( wait ) + 2.5f * f.kick + 14.0f * ( 1.0f - f.slide )
						 - 1.5f * f.punch + 2.0f * f.standby;
	const float inner = 7.0f + travel;
	const float outer = inner + 10.0f + 2.0f * f.ready;
	const float turn = 45.0f * XH_EaseInOut( f.empty ) + 45.0f * XH_EaseInOut( f.zoom );
	const idVec4 ink = XH_Mix( XH_Ink( canvas, f, f.open ), idVec4( 1.0f, 1.0f, 1.0f, f.open * f.alpha ), 0.6f * f.ready );

	for ( int i = 0; i < 4; i++ ) {
		const float bearing = 90.0f * (float)i + turn;

		canvas.Spoke( bearing, 3.0f, inner, 1.0f, XH_Shade( canvas, f, 0.45f * f.open ) );
		canvas.Spoke( bearing, inner - 1.0f, outer + 1.0f, 4.0f, XH_Shade( canvas, f, 0.52f * f.open ) );
		canvas.Spoke( bearing, inner, outer, 2.0f, ink );
	}

	const float arm = 3.0f * f.seat;
	canvas.Box( vec2_origin, idVec2( 1.0f, 0.0f ), arm + 0.9f, 1.9f, XH_Shade( canvas, f, 0.5f ) );
	canvas.Box( vec2_origin, idVec2( 0.0f, 1.0f ), arm + 0.9f, 1.9f, XH_Shade( canvas, f, 0.5f ) );
	canvas.Box( vec2_origin, idVec2( 1.0f, 0.0f ), arm, 1.0f, XH_Ink( canvas, f, 1.0f ) );
	canvas.Box( vec2_origin, idVec2( 0.0f, 1.0f ), arm, 1.0f, XH_Ink( canvas, f, 1.0f ) );
}

/*
================
XH_DrawGauntlet

A dark disc with a bright core.  While the blade turns, three teeth turn
round it.
================
*/
static void XH_DrawGauntlet( xhCanvas &canvas, const xhFrame_t &f ) {
	canvas.Disc( vec2_origin, 8.0f * f.seat, XH_Shade( canvas, f, 0.9f ) );
	canvas.Disc( vec2_origin, 3.0f * f.seat * ( 1.0f + 0.35f * f.punch ), XH_Ink( canvas, f, 0.63f + 0.37f * f.hitMix ) );

	if ( f.spin > 0.01f ) {
		const float radius = 11.5f + 1.5f * f.punch;
		for ( int i = 0; i < 3; i++ ) {
			const float from = f.spinPhase + 120.0f * (float)i;
			canvas.Arc( radius, 1.6f, from, from + 62.0f, XH_Ink( canvas, f, 0.9f * f.spin ) );
		}
	}
}

/*
================
XH_DrawGrenade

The stock art in its four quarters: a quarter of the bevelled ring and a wing
each.  They close in from the corners, break open top from bottom on a shot
like a breech, and stand apart left from right while the next round cycles.
The dark matter gun wears the same design and draws it tight as it charges.
================
*/
static void XH_DrawGrenade( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float wait = 1.0f - f.cycle;
	const float charge = XH_EaseInOut( f.charge );
	const float scale = 1.0f - 0.24f * charge - 0.05f * f.punch;
	const float apart = 3.2f * wait + 4.0f * f.reload + 1.5f * f.empty;
	const float breech = 2.6f * f.kick;
	const float away = 12.0f * ( 1.0f - f.slide );
	const float turn = 32.0f * ( 1.0f - f.slide ) + 45.0f * charge;
	const idVec4 ink = XH_Ink( canvas, f, f.open );

	for ( int i = 0; i < 4; i++ ) {
		const float sx = ( i & 1 ) ? 1.0f : -1.0f;
		const float sy = ( i & 2 ) ? 1.0f : -1.0f;
		const idVec2 offset( sx * ( apart + away * HITMARKER_DIAGONAL ), sy * ( breech + away * HITMARKER_DIAGONAL ) );

		canvas.Art( material, Min( 0.0f, sx * XH_HALF ), Min( 0.0f, sy * XH_HALF ), Max( 0.0f, sx * XH_HALF ), Max( 0.0f, sy * XH_HALF ),
					turn, scale, offset, ink );
	}
}

/*
================
XH_DrawNailgun

The stock art's two brackets.  They draw together as the drum comes up to
speed, tremble at full rate, and clamp shut on a seeker lock, where four
pips mark the lock between them.
================
*/
static void XH_DrawNailgun( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float locked = XH_EaseInOut( idMath::ClampFloat( 0.0f, 1.0f, ( f.lock - 0.5f ) * 2.0f ) );
	const float seeking = ( f.lock > 0.02f && f.lock < 0.98f ) ? 0.8f * idMath::Sin( f.seconds * 18.0f ) * f.motion : 0.0f;
	const float tremble = ( f.spin > 0.6f ) ? 0.35f * ( f.spin - 0.6f ) * 2.5f * idMath::Sin( f.seconds * 190.0f ) * f.motion : 0.0f;
	// never closer than the hooks nearly touching
	const float apart = Max( -6.2f, 11.0f * ( 1.0f - f.slide ) - 4.5f * f.spin - 6.2f * locked + 1.2f * f.kick
									+ 5.0f * f.reload + 2.0f * f.empty - 1.2f * f.punch + seeking + tremble );

	idVec4 ink = XH_Ink( canvas, f, f.open );
	if ( f.lock > 0.02f ) {
		const float a = ink.w;
		ink = XH_Mix( ink, locked > 0.5f ? colorCrosshairLocked : colorCrosshairAcquire, Min( 1.0f, f.lock * 2.0f ) * 0.85f );
		ink.w = a;
	}

	canvas.Art( material, -XH_HALF, -XH_HALF, 0.0f, XH_HALF, 0.0f, 1.0f, idVec2( -apart, 0.0f ), ink );
	canvas.Art( material, 0.0f, -XH_HALF, XH_HALF, XH_HALF, 0.0f, 1.0f, idVec2( apart, 0.0f ), ink );

	if ( locked > 0.02f ) {
		idVec4 pip = colorCrosshairLocked;
		pip.w = f.alpha * locked;
		const float reach = 6.0f + 5.0f * ( 1.0f - locked ) + 2.5f * f.lockFlash;
		for ( int i = 0; i < 4; i++ ) {
			canvas.Spoke( 45.0f + 90.0f * (float)i, reach - 0.6f, reach + 3.6f, 2.6f, canvas.Shade( 0.5f * pip.w ) );
			canvas.Spoke( 45.0f + 90.0f * (float)i, reach, reach + 3.0f, 1.4f, pip );
		}
	}
}

/*
================
XH_DrawLightning

The stock art's four darts, which already sit where a hit marker would.  So
they are the hit marker: the beam draws them in and sets them crackling, and
every hit drives them home in the hit's color.
================
*/
static void XH_DrawLightning( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float wait = 1.0f - f.cycle;
	const float travel = 15.0f * ( 1.0f - f.slide ) - 3.5f * f.fire - 5.0f * f.punch + 9.0f * wait * idMath::Sqrt( wait )
						 + 2.0f * f.kick + 4.0f * f.standby;
	idVec4 ink = canvas.Ink( f.alpha * f.open );
	const float mix = Max( f.hitMix, 0.0f );
	if ( mix > 0.0f ) {
		const float a = ink.w;
		ink = XH_Mix( ink, f.hitColor, Min( 1.0f, mix * 1.15f ) );
		ink.w = a;
	}

	for ( int i = 0; i < 4; i++ ) {
		const float sx = ( i & 1 ) ? 1.0f : -1.0f;
		const float sy = ( i & 2 ) ? 1.0f : -1.0f;
		const float crackle = 0.55f * f.fire * f.motion * XH_Flicker( i, f.time );
		const float distance = ( travel + crackle ) * HITMARKER_DIAGONAL;

		canvas.Art( material, Min( 0.0f, sx * XH_HALF ), Min( 0.0f, sy * XH_HALF ), Max( 0.0f, sx * XH_HALF ), Max( 0.0f, sy * XH_HALF ),
					0.0f, 1.0f, idVec2( sx * distance, sy * distance ), ink );
	}
}

/*
================
XH_DrawCannon

openQ4's heavy shell reticle: four arcs with ticks in their gaps, a dot and
two drop chevrons.  The arcs turn into place and spread on the shot, and the
chevrons fall with the shell and climb back as the breech reloads.
================
*/
static void XH_DrawCannon( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float wait = 1.0f - f.cycle;
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const float spread = ( 2.2f * f.kick + 3.0f * wait * idMath::Sqrt( wait ) + 2.0f * f.standby ) * HITMARKER_DIAGONAL;
	const float turn = 45.0f * ( 1.0f - f.slide );
	const float tick = 8.0f * ( 1.0f - f.slide ) + 3.0f * f.kick;

	for ( int i = 0; i < 4; i++ ) {
		const float sx = ( i & 1 ) ? 1.0f : -1.0f;
		const float sy = ( i & 2 ) ? 1.0f : -1.0f;
		const float lo = 1.3f, hi = 24.0f;

		canvas.Art( material, sx > 0.0f ? lo : -hi, sy > 0.0f ? lo : -hi, sx > 0.0f ? hi : -lo, sy > 0.0f ? hi : -lo,
					turn, 1.0f - 0.04f * f.punch, idVec2( sx * spread, sy * spread ), ink );
	}

	canvas.Art( material, -1.3f, -24.0f, 1.3f, -15.0f, 0.0f, 1.0f, idVec2( 0.0f, -tick ), ink );
	canvas.Art( material, -1.3f, 15.0f, 1.3f, 24.0f, 0.0f, 1.0f, idVec2( 0.0f, tick ), ink );
	canvas.Art( material, -24.0f, -1.3f, -15.0f, 1.3f, 0.0f, 1.0f, idVec2( -tick, 0.0f ), ink );
	canvas.Art( material, 15.0f, -1.3f, 24.0f, 1.3f, 0.0f, 1.0f, idVec2( tick, 0.0f ), ink );

	// the dot stays on the aim point; the chevrons below it carry the drop
	canvas.Art( material, -3.0f, -3.0f, 3.0f, 3.0f, 0.0f, 1.0f, vec2_origin, ink );
	canvas.Art( material, -6.0f, 3.2f, 6.0f, 14.0f, 0.0f, 1.0f, idVec2( 0.0f, 4.0f * f.kick + 5.0f * wait ),
				XH_Ink( canvas, f, f.open * ( 1.0f - 0.6f * wait ) ) );
}

/*
================
XH_DrawWhole

A design drawn as the single piece it is: the simple marks of the custom set.
It settles into place, and swells with the shot the way the stock crosshair
swells with a hit.
================
*/
static void XH_DrawWhole( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float scale = ( 1.0f + 0.4f * ( 1.0f - f.slide ) ) * ( 1.0f + 0.10f * f.kick - 0.06f * f.punch + 0.06f * f.standby );

	canvas.Art( material, -XH_HALF, -XH_HALF, XH_HALF, XH_HALF, 0.0f, scale, vec2_origin, XH_Ink( canvas, f, f.open ) );
}

/*
================
XH_DrawNapalm

The splatter ring is one irregular piece, so it moves as one: the shot throws
it wide and a quarter turn round, and it draws back in and turns home as the
next charge of napalm comes up, so the ring at rest is the launcher ready.
================
*/
static void XH_DrawNapalm( xhCanvas &canvas, const xhFrame_t &f, const idMaterial *material ) {
	const float wait = 1.0f - f.cycle;
	const float spent = wait * idMath::Sqrt( wait );
	const float scale = ( 1.0f + 0.4f * ( 1.0f - f.slide ) )
						* ( 1.0f + 0.10f * f.kick + 0.16f * spent * f.motion - 0.06f * f.punch + 0.06f * f.standby );
	const float turn = -60.0f * ( 1.0f - f.slide ) + 9.0f * f.kick + 90.0f * spent * f.motion;

	canvas.Art( material, -XH_HALF, -XH_HALF, XH_HALF, XH_HALF, turn, scale, vec2_origin,
				XH_Ink( canvas, f, f.open * ( 1.0f - 0.35f * wait ) ) );
}

/*
===============================================================================

	The vehicles' designs.

	Drawn from strokes, with no stock art behind them, so each stroke carries
	its own dark sheath the way the stock art's ink does.  A design is drawn
	twice, sheaths and then ink, so no stroke's sheath falls across another
	stroke's ink where they meet.

===============================================================================
*/
static int xhStrokePass = -1;			// 0 sheaths, 1 ink, -1 both
static bool xhGlass = false;			// drawing on a cockpit's glass: light, not ink
static float xhInkScale = 1.0f;			// the glass's second image is a faint copy

static bool XH_SheathPass( void ) { return xhStrokePass != 1 && xhInkScale >= 1.0f; }
static bool XH_InkPass( void ) { return xhStrokePass != 0; }

static idVec4 XH_Sheath( const idVec4 &ink ) {
	return idVec4( 0.0f, 0.0f, 0.0f, ink.w * ( xhGlass ? XH_GLASS_SHEATH_ALPHA : XH_SHEATH_ALPHA ) );
}

// light on the glass spreads past the stroke in its own color
static idVec4 XH_Glow( const idVec4 &ink ) {
	return idVec4( ink.x, ink.y, ink.z, ink.w * XH_GLOW_ALPHA );
}

static idVec4 XH_InkColor( const idVec4 &ink ) {
	return idVec4( ink.x, ink.y, ink.z, ink.w * xhInkScale );
}

// ink drawn toward a state's color, keeping its alpha
static idVec4 XH_Tint( const idVec4 &ink, const idVec4 &color, float amount ) {
	if ( amount <= 0.0f ) {
		return ink;
	}
	idVec4 mixed = XH_Mix( ink, color, idMath::ClampFloat( 0.0f, 1.0f, amount ) );
	mixed.w = ink.w;
	return mixed;
}

// barrel heat: the player's color while cool, amber past half, red at the limit
static idVec4 XH_HeatInk( const idVec4 &ink, float heat ) {
	if ( heat < 0.8f ) {
		return XH_Tint( ink, colorCrosshairWarm, ( heat - 0.45f ) / 0.35f );
	}
	idVec4 hot = XH_Mix( colorCrosshairWarm, colorCrosshairHot, idMath::ClampFloat( 0.0f, 1.0f, ( heat - 0.8f ) / 0.2f ) );
	hot.w = ink.w;
	return hot;
}

// 1 as a shot leaves, gone after ms
static float XH_ShotFlash( const xhFrame_t &f, int ms ) {
	if ( f.shotAge < 0 || f.shotAge >= ms ) {
		return 0.0f;
	}
	const float left = 1.0f - (float)f.shotAge / (float)ms;
	return left * left;
}

static void XH_Stroke( xhCanvas &canvas, const idVec2 &from, const idVec2 &to, float width, const idVec4 &ink ) {
	idVec2 along = to - from;
	const float length = along.Length();
	if ( length < 0.001f || ink.w <= 0.004f ) {
		return;
	}
	along *= 1.0f / length;
	const idVec2 middle = ( from + to ) * 0.5f;
	if ( XH_SheathPass() ) {
		if ( xhGlass ) {
			canvas.Box( middle, along, 0.5f * length + XH_GLOW, 0.5f * width + XH_GLOW, XH_Glow( ink ) );
		}
		canvas.Box( middle, along, 0.5f * length + XH_SHEATH, 0.5f * width + XH_SHEATH, XH_Sheath( ink ) );
	}
	if ( XH_InkPass() ) {
		canvas.Box( middle, along, 0.5f * length, 0.5f * width, XH_InkColor( ink ) );
	}
}

static void XH_SpokeStroke( xhCanvas &canvas, float bearing, float inner, float outer, float width, const idVec4 &ink ) {
	const idVec2 direction = xhCanvas::Bearing( bearing );
	XH_Stroke( canvas, direction * inner, direction * outer, width, ink );
}

static void XH_ArcStroke( xhCanvas &canvas, float radius, float width, float from, float to, const idVec4 &ink ) {
	if ( ink.w <= 0.004f || to - from <= 0.05f || radius <= 0.0f ) {
		return;
	}
	if ( XH_SheathPass() ) {
		if ( xhGlass ) {
			const float glowPad = RAD2DEG( XH_GLOW / Max( radius, 1.0f ) );
			canvas.Arc( radius, width + 2.0f * XH_GLOW, from - glowPad, to + glowPad, XH_Glow( ink ) );
		}
		const float pad = RAD2DEG( XH_SHEATH / Max( radius, 1.0f ) );
		canvas.Arc( radius, width + 2.0f * XH_SHEATH, from - pad, to + pad, XH_Sheath( ink ) );
	}
	if ( XH_InkPass() ) {
		canvas.Arc( radius, width, from, to, XH_InkColor( ink ) );
	}
}

static void XH_DotStroke( xhCanvas &canvas, const idVec2 &center, float radius, const idVec4 &ink ) {
	if ( ink.w <= 0.004f || radius <= 0.0f ) {
		return;
	}
	if ( XH_SheathPass() ) {
		if ( xhGlass ) {
			canvas.Disc( center, radius + XH_GLOW, XH_Glow( ink ) );
		}
		canvas.Disc( center, radius + XH_SHEATH, XH_Sheath( ink ) );
	}
	if ( XH_InkPass() ) {
		canvas.Disc( center, radius, XH_InkColor( ink ) );
	}
}

// a square stood on its point
static void XH_DiamondStroke( xhCanvas &canvas, const idVec2 &center, float half, const idVec4 &ink ) {
	if ( ink.w <= 0.004f || half <= 0.0f ) {
		return;
	}
	const idVec2 diagonal( HITMARKER_DIAGONAL, HITMARKER_DIAGONAL );
	if ( XH_SheathPass() ) {
		if ( xhGlass ) {
			canvas.Box( center, diagonal, half + XH_GLOW, half + XH_GLOW, XH_Glow( ink ) );
		}
		canvas.Box( center, diagonal, half + XH_SHEATH, half + XH_SHEATH, XH_Sheath( ink ) );
	}
	if ( XH_InkPass() ) {
		canvas.Box( center, diagonal, half, half, XH_InkColor( ink ) );
	}
}

// joined strokes; each segment runs on by half the width so the corners close
static void XH_PathStroke( xhCanvas &canvas, const idVec2 *points, int count, float width, const idVec4 &ink ) {
	for ( int i = 0; i + 1 < count; i++ ) {
		idVec2 along = points[ i + 1 ] - points[ i ];
		const float length = along.Length();
		if ( length < 0.001f ) {
			continue;
		}
		along *= 1.0f / length;
		const idVec2 from = ( i > 0 ) ? points[ i ] - along * ( 0.5f * width ) : points[ i ];
		const idVec2 to = ( i + 2 < count ) ? points[ i + 1 ] + along * ( 0.5f * width ) : points[ i + 1 ];
		XH_Stroke( canvas, from, to, width, ink );
	}
}

// one corner of a box: the point on a diagonal, its arms back along the axes
static void XH_CornerStroke( xhCanvas &canvas, float bearing, float reach, float arm, float width, const idVec4 &ink ) {
	const idVec2 corner = xhCanvas::Bearing( bearing ) * reach;
	const idVec2 horizontal( corner.x > 0.0f ? -1.0f : 1.0f, 0.0f );
	const idVec2 vertical( 0.0f, corner.y > 0.0f ? -1.0f : 1.0f );
	const idVec2 points[ 3 ] = { corner + horizontal * arm, corner, corner + vertical * arm };
	XH_PathStroke( canvas, points, 3, width, ink );
}

// hold fire: a cross over the aim point
static void XH_DrawHoldFire( xhCanvas &canvas, const xhFrame_t &f, float reach ) {
	if ( f.friendly <= 0.02f ) {
		return;
	}
	idVec4 ink = colorCockpitFriendly;
	ink.w = f.alpha * f.open * f.friendly;
	const float r = reach * ( 0.6f + 0.4f * f.friendly );
	XH_SpokeStroke( canvas, 45.0f, -r, r, 1.6f, ink );
	XH_SpokeStroke( canvas, 135.0f, -r, r, 1.6f, ink );
}

// out of reach: a broken ring round the design
static void XH_DrawOutOfRange( xhCanvas &canvas, const xhFrame_t &f, const idVec4 &ink, float radius ) {
	if ( f.range <= 0.02f ) {
		return;
	}
	idVec4 dash = ink;
	dash.w *= 0.45f * f.range;
	for ( int i = 0; i < 12; i++ ) {
		const float middle = 30.0f * (float)i + 15.0f;
		XH_ArcStroke( canvas, radius, 1.0f, middle - 6.0f, middle + 6.0f, dash );
	}
}

/*
================
XH_DrawWalkerMgun

The Strogg walker's twin chainguns: two chamfered rails either side of a
diamond.  The rails come in from the sides; the rail of the barrel that fired
jumps out and lights its tick, so the two guns read in turn, and a long burst
walks both rails out as the spread opens.
================
*/
static void XH_DrawWalkerMgun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const float bloom = 4.0f * f.sustain + 1.2f * f.kick - 0.8f * f.punch + 2.0f * f.standby;
	const float recoil = XH_ShotFlash( f, 140 ) * f.motion;
	const bool leftFired = ( f.shots & 1 ) != 0;

	for ( int side = -1; side <= 1; side += 2 ) {
		const float sx = (float)side;
		const float turn = ( ( side < 0 ) == leftFired ) ? recoil : 0.0f;
		const float x = sx * ( 10.0f + bloom + 2.2f * turn + 14.0f * ( 1.0f - f.slide ) );
		const float chamfer = -sx * 3.0f;
		const idVec2 rail[ 4 ] = { idVec2( x + chamfer, -9.0f ), idVec2( x, -6.0f ), idVec2( x, 6.0f ), idVec2( x + chamfer, 9.0f ) };

		XH_PathStroke( canvas, rail, 4, 2.0f, ink );
		XH_Stroke( canvas, idVec2( x + sx * 2.5f, 0.0f ), idVec2( x + sx * ( 6.0f + 1.5f * turn ), 0.0f ), 1.6f,
				   XH_Ink( canvas, f, f.open * ( 0.55f + 0.45f * turn ) ) );
	}

	XH_DiamondStroke( canvas, vec2_origin, 1.5f * f.seat, ink );
}

/*
================
XH_DrawWalkerRockets

The walker's rocket pod: a ring of six segments, one to a rocket.  A segment
goes dark as its rocket leaves and they light again in order as the pod
reloads.  A lock turns the ring a twelfth round and draws it tight, yellow
while the pod is acquiring and red once it holds, and closes two brackets on
it.
================
*/
static void XH_DrawWalkerRockets( xhCanvas &canvas, const xhFrame_t &f, const crosshairSignals_t &signals ) {
	const int tubes = ( signals.clipSize >= 2 && signals.clipSize <= 12 ) ? signals.clipSize : 6;
	const int loaded = ( signals.clip >= 0 ) ? Min( signals.clip, tubes ) : tubes;
	const float locked = XH_EaseInOut( f.lock );
	const float radius = 15.0f - 2.5f * locked + 1.6f * f.kick - 0.6f * f.punch + 10.0f * ( 1.0f - f.slide );
	const float span = 360.0f / (float)tubes;
	const float half = 0.5f * span - 7.0f;
	const float turn = 0.5f * span * locked - 40.0f * ( 1.0f - f.slide );
	const idVec4 lockColor = ( f.lock > 0.98f ) ? colorCrosshairLocked : colorCrosshairAcquire;
	const idVec4 ink = XH_Tint( XH_Ink( canvas, f, f.open ), lockColor, Min( 1.0f, f.lock * 2.0f ) * 0.85f );
	const idVec4 ghost = XH_Ink( canvas, f, 0.24f * f.open );
	const float refill = ( loaded == 0 && signals.reloadProgress >= 0.0f ) ? idMath::ClampFloat( 0.0f, 1.0f, signals.reloadProgress ) : 0.0f;

	for ( int i = 0; i < tubes; i++ ) {
		const float middle = span * (float)i + turn;
		const float from = middle - half;
		const float to = middle + half;
		const float lit = ( i < loaded ) ? 1.0f : idMath::ClampFloat( 0.0f, 1.0f, refill * (float)tubes - (float)i );
		const float split = from + ( to - from ) * lit;

		XH_ArcStroke( canvas, radius, 2.4f, from, split, ink );
		XH_ArcStroke( canvas, radius, 2.4f, split, to, ghost );
	}

	// the lock's brackets close in from either side
	if ( f.lock > 0.02f ) {
		idVec4 bracket = ink;
		bracket.w *= Min( 1.0f, f.lock * 2.0f );
		const float reach = radius + 4.0f + 6.0f * ( 1.0f - locked ) + 2.0f * f.lockFlash;
		XH_ArcStroke( canvas, reach, 1.6f, 60.0f, 120.0f, bracket );
		XH_ArcStroke( canvas, reach, 1.6f, 240.0f, 300.0f, bracket );
	}

	XH_ArcStroke( canvas, 3.2f * f.seat, 1.3f, 0.0f, 360.0f * f.slide, ink );
	if ( locked > 0.02f ) {
		idVec4 core = ink;
		core.w *= locked;
		XH_DotStroke( canvas, vec2_origin, 1.2f, core );
	}
}

/*
================
XH_DrawTankCannon

The hover tank's cannon: an artillery sight.  Two long bars carry the
recharge, lighting from their outer ends in until the next shell is ready;
the chevron under the aim point drops with the shot and climbs back as the
bars fill, and the range ladder below opens out while the sight is zoomed.
================
*/
static void XH_DrawTankCannon( xhCanvas &canvas, const xhFrame_t &f, const crosshairSignals_t &signals ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const idVec4 ghost = XH_Ink( canvas, f, 0.28f * f.open );
	const idVec4 full = XH_Mix( ink, idVec4( 1.0f, 1.0f, 1.0f, ink.w ), 0.6f * f.ready );
	const float zoom = XH_EaseInOut( f.zoom );
	const float away = 22.0f * ( 1.0f - f.slide );

	float charge = 1.0f;
	if ( f.reload > 0.02f && signals.reloadProgress >= 0.0f ) {
		charge = idMath::ClampFloat( 0.0f, 1.0f, signals.reloadProgress );
	} else if ( f.cycle < 1.0f ) {
		charge = f.cycle;
	}

	const float inner = 8.0f + 2.5f * Max( 0.0f, f.kick ) + away;
	const float outer = inner + 16.0f + 5.0f * zoom;
	const float width = 2.0f - 0.5f * zoom;
	for ( int side = -1; side <= 1; side += 2 ) {
		const float sx = (float)side;
		const float split = outer + ( inner - outer ) * charge;

		XH_Stroke( canvas, idVec2( sx * outer, 0.0f ), idVec2( sx * split, 0.0f ), width, charge >= 1.0f ? full : ink );
		XH_Stroke( canvas, idVec2( sx * split, 0.0f ), idVec2( sx * inner, 0.0f ), width, ghost );
		XH_Stroke( canvas, idVec2( sx * outer, -2.5f ), idVec2( sx * outer, 2.5f ), 1.6f, ink );
	}

	// the post over the aim point, and the chevron under it
	XH_Stroke( canvas, idVec2( 0.0f, -6.0f - 0.5f * away ), idVec2( 0.0f, -11.0f - 0.5f * away ), 1.6f, ink );
	const float drop = 4.0f * Max( 0.0f, f.kick ) + 3.0f * ( 1.0f - charge );
	const idVec2 chevron[ 3 ] = { idVec2( -4.5f, 6.0f + drop ), idVec2( 0.0f, 1.6f + drop ), idVec2( 4.5f, 6.0f + drop ) };
	XH_PathStroke( canvas, chevron, 3, 1.8f, ink );

	// the range ladder: drawn down as the sight assembles, spread wider when zoomed
	const float top = 10.0f + drop;
	const float length = ( 12.0f + 5.0f * zoom ) * f.slide;
	XH_Stroke( canvas, idVec2( 0.0f, top ), idVec2( 0.0f, top + length ), 1.2f, ink );
	static const float rungs[ 3 ] = { 0.25f, 0.6f, 0.95f };
	static const float widths[ 3 ] = { 3.5f, 2.6f, 1.8f };
	for ( int i = 0; i < 3; i++ ) {
		const float y = top + ( 12.0f + 5.0f * zoom ) * rungs[ i ];
		if ( y > top + length ) {
			break;
		}
		const float w = widths[ i ] * ( 1.0f + 0.6f * zoom );
		XH_Stroke( canvas, idVec2( -w, y ), idVec2( w, y ), 1.2f, ink );
	}
}

/*
================
XH_DrawTankMgun

The hover tank's machinegun: three prongs round a dot.  They turn as the gun
keeps firing and open out with its spread.
================
*/
static void XH_DrawTankMgun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const idVec4 faint = XH_Ink( canvas, f, 0.55f * f.open );
	const float bloom = 3.0f * f.sustain + 1.5f * f.kick - 0.7f * f.punch + 2.0f * f.standby + 12.0f * ( 1.0f - f.slide );
	const float turn = f.spinPhase - 60.0f * ( 1.0f - f.slide );

	for ( int i = 0; i < 3; i++ ) {
		const float bearing = 120.0f * (float)i + turn;
		XH_SpokeStroke( canvas, bearing, 5.0f + bloom, 11.0f + bloom, 2.0f, ink );
		XH_ArcStroke( canvas, 12.5f + bloom, 1.2f, bearing + 42.0f, bearing + 78.0f, faint );
	}
	XH_DotStroke( canvas, vec2_origin, 1.1f * f.seat, ink );
}

/*
================
XH_DrawTramGun

The tram's Strogg gun: two fanged jaws round the aim.  The fangs bite in and
chatter at the gun's rate while it fires, and a long burst forces the jaws
apart.
================
*/
static void XH_DrawTramGun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const float gape = 3.0f * f.sustain + 1.0f * f.kick - 0.6f * f.punch + 2.0f * f.standby + 12.0f * ( 1.0f - f.slide );
	const float radius = 12.0f + gape;

	for ( int side = 0; side < 2; side++ ) {
		const float centre = side ? 90.0f : 270.0f;
		XH_ArcStroke( canvas, radius, 2.0f, centre - 68.0f, centre + 68.0f, ink );
		for ( int i = -1; i <= 1; i++ ) {
			const float chatter = 0.9f * f.fire * f.motion * XH_Flicker( side * 3 + i + 1, f.time );
			const float bite = ( i == 0 ? 4.5f : 3.2f ) + 1.5f * f.fire + chatter;
			XH_SpokeStroke( canvas, centre + 34.0f * (float)i, radius - bite, radius - 0.5f, i == 0 ? 1.8f : 1.4f, ink );
		}
	}
	// the jaws' hinges, over and under the aim
	XH_SpokeStroke( canvas, 0.0f, radius + 3.0f, radius + 6.5f, 1.6f, XH_Ink( canvas, f, 0.8f * f.open ) );
	XH_SpokeStroke( canvas, 180.0f, radius + 3.0f, radius + 6.5f, 1.6f, XH_Ink( canvas, f, 0.8f * f.open ) );
	XH_DotStroke( canvas, vec2_origin, 1.05f * f.seat, ink );
}

/*
================
XH_DrawFlatbedGun

The flatbed's pintle gun: a marine diamond broken at its points, with a tick
off each point.  It turns into place, and opens out as the gun's spread does.
================
*/
static void XH_DrawFlatbedGun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const float radius = 11.0f + 3.0f * f.sustain + 1.5f * f.kick - 0.6f * f.punch + 2.0f * f.standby + 10.0f * ( 1.0f - f.slide );
	const float turn = 45.0f * ( 1.0f - f.slide );

	for ( int i = 0; i < 4; i++ ) {
		const idVec2 a = xhCanvas::Bearing( 90.0f * (float)i + turn ) * radius;
		const idVec2 b = xhCanvas::Bearing( 90.0f * (float)( i + 1 ) + turn ) * radius;
		XH_Stroke( canvas, a + ( b - a ) * 0.22f, a + ( b - a ) * 0.78f, 2.0f, ink );
		XH_SpokeStroke( canvas, 90.0f * (float)i + turn, radius + 2.5f, radius + 6.5f, 1.6f, ink );
	}
	XH_DotStroke( canvas, vec2_origin, 1.05f * f.seat, ink );
}

/*
================
XH_DrawSpeederMgun

The speeder bike's guns: two chevrons pointing in at the aim, over a short
horizon.  Each shot snaps the chevrons in; a long burst opens them out and
draws a fainter pair behind them, like a wake.
================
*/
static void XH_DrawSpeederChevrons( xhCanvas &canvas, float apex, float arm, float height, float width, const idVec4 &ink ) {
	for ( int side = -1; side <= 1; side += 2 ) {
		const float sx = (float)side;
		const idVec2 chevron[ 3 ] = { idVec2( sx * ( apex + arm ), -height ), idVec2( sx * apex, 0.0f ), idVec2( sx * ( apex + arm ), height ) };
		XH_PathStroke( canvas, chevron, 3, width, ink );
	}
}

static void XH_DrawSpeederMgun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 ink = XH_Ink( canvas, f, f.open );
	const float spread = 2.5f * f.sustain + 1.2f * f.kick - 0.6f * f.punch + 2.0f * f.standby + 14.0f * ( 1.0f - f.slide );
	const float snap = -1.4f * XH_ShotFlash( f, 90 ) * f.motion;
	const float apex = 9.0f + spread + snap;

	XH_DrawSpeederChevrons( canvas, apex, 4.0f, 4.5f, 2.0f, ink );
	if ( f.sustain > 0.02f ) {
		XH_DrawSpeederChevrons( canvas, apex + 5.0f, 3.5f, 4.0f, 1.4f, XH_Ink( canvas, f, 0.45f * f.sustain * f.open ) );
	}
	XH_Stroke( canvas, idVec2( -4.5f, 7.5f ), idVec2( 4.5f, 7.5f ), 1.4f, XH_Ink( canvas, f, 0.8f * f.open * f.slide ) );
	XH_DotStroke( canvas, vec2_origin, 1.0f * f.seat, ink );
}

/*
================
XH_DrawSpeederCannon

The speeder bike's cannon: a ring between the bike's chevrons.  The shot
throws the ring out and empties it; it draws itself back round as the next
shell comes up, and flashes once when it is ready.
================
*/
static void XH_DrawSpeederCannon( xhCanvas &canvas, const xhFrame_t &f ) {
	const float wait = 1.0f - f.cycle;
	const idVec4 ink = XH_Mix( XH_Ink( canvas, f, f.open ), idVec4( 1.0f, 1.0f, 1.0f, f.open * f.alpha ), 0.6f * f.ready );
	const idVec4 ghost = XH_Ink( canvas, f, 0.22f * f.open );
	const float radius = 9.5f + 2.2f * Max( 0.0f, f.kick ) - 0.6f * f.punch + 1.5f * f.standby + 6.0f * ( 1.0f - f.slide );
	const float sweep = 360.0f * ( ( f.cycle < 1.0f ) ? f.cycle : f.slide );

	XH_ArcStroke( canvas, radius, 2.0f, 0.0f, sweep, ink );
	XH_ArcStroke( canvas, radius, 2.0f, sweep, 360.0f, ghost );
	XH_DrawSpeederChevrons( canvas, radius + 5.0f + 2.0f * f.kick + 3.0f * wait + 10.0f * ( 1.0f - f.slide ), 3.0f, 3.5f, 1.8f, ink );
	XH_SpokeStroke( canvas, 180.0f, radius + 3.0f, radius + 6.5f, 1.6f, ink );
	XH_DotStroke( canvas, vec2_origin, 1.0f * f.seat, ink );
}

/*
================
XH_DrawTurretChaingun

The chaingun turret: three barrel arcs that spin up with the gun, over a
heat gauge that fills under the ring, amber and then red as the barrels warm.
An overheated gun throws its arcs apart and blinks the gauge until it has
vented.
================
*/
static void XH_DrawTurretChaingun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4 base = XH_Ink( canvas, f, f.open * ( 1.0f - 0.45f * f.overheat ) );
	const float radius = 11.0f - 2.0f * XH_EaseInOut( f.zoom ) + 1.0f * f.kick - 0.6f * f.punch + 2.5f * f.overheat + 10.0f * ( 1.0f - f.slide );
	const float half = 40.0f - 18.0f * f.overheat;
	const float turn = f.spinPhase - 60.0f * ( 1.0f - f.slide );

	for ( int i = 0; i < 3; i++ ) {
		const float middle = 120.0f * (float)i + turn;
		XH_ArcStroke( canvas, radius, 2.0f, middle - half, middle + half, base );
	}
	XH_DotStroke( canvas, vec2_origin, 1.05f * f.seat, XH_Ink( canvas, f, f.open ) );

	if ( !f.hasHeat ) {
		return;
	}
	// the gauge, from under the right of the ring round to the left
	const float from = 110.0f, to = 250.0f;
	const float gauge = radius + 5.5f;
	const float split = from + ( to - from ) * idMath::ClampFloat( 0.0f, 1.0f, f.heat );
	idVec4 hot = XH_HeatInk( XH_Ink( canvas, f, f.open ), f.heat );
	if ( f.overheat > 0.02f ) {
		const float blink = f.pulse > 0.5f ? 0.55f + 0.45f * idMath::Cos( f.seconds * 11.0f ) : 1.0f;
		hot = XH_Tint( hot, colorCrosshairHot, f.overheat );
		hot.w *= XH_Lerp( 1.0f, blink, f.overheat );
	}
	XH_ArcStroke( canvas, gauge, 1.6f, from, split, hot );
	XH_ArcStroke( canvas, gauge, 1.6f, split, to, XH_Ink( canvas, f, 0.22f * f.open ) );
	XH_SpokeStroke( canvas, from, gauge - 1.8f, gauge + 1.8f, 1.2f, XH_Ink( canvas, f, 0.7f * f.open ) );
	XH_SpokeStroke( canvas, to, gauge - 1.8f, gauge + 1.8f, 1.2f, XH_Ink( canvas, f, 0.7f * f.open ) );
}

/*
================
XH_DrawPulseCannon

The Awakening's pulse cannon: four corners round a ring, with a heat ladder
either side.  The two barrels' ticks light in turn as they fire; heat climbs
the ladders, amber then red, and an overheat folds the corners back until the
cannon has cooled.  A friend under the crosshair turns it red and crosses the
ring out; a target out of reach opens the corners, fades them and rings them
with dashes.
================
*/
static void XH_DrawPulseCannon( xhCanvas &canvas, const xhFrame_t &f ) {
	const float reach = 13.0f + 1.0f * f.kick - 0.6f * f.punch + 4.0f * f.overheat + 5.0f * f.range + 12.0f * ( 1.0f - f.slide );
	const idVec4 plain = XH_Tint( XH_Ink( canvas, f, f.open * ( 1.0f - 0.45f * f.range ) * ( 1.0f - 0.4f * f.overheat ) ),
								  colorCockpitFriendly, 0.85f * f.friendly );

	for ( int i = 0; i < 4; i++ ) {
		XH_CornerStroke( canvas, 45.0f + 90.0f * (float)i, reach, 5.0f, 1.8f, plain );
	}

	// the barrels take turns
	const float recoil = XH_ShotFlash( f, 120 ) * f.motion;
	const bool leftFired = ( f.shots & 1 ) != 0;
	for ( int side = -1; side <= 1; side += 2 ) {
		const float lit = ( ( side < 0 ) == leftFired ) ? recoil : 0.0f;
		const float sx = (float)side;
		XH_Stroke( canvas, idVec2( sx * ( 6.0f + 1.0f * lit ), 0.0f ), idVec2( sx * ( 9.5f + 1.5f * lit ), 0.0f ), 1.5f,
				   XH_Tint( XH_Ink( canvas, f, f.open * ( 0.6f + 0.4f * lit ) ), colorCockpitFriendly, 0.85f * f.friendly ) );
	}
	XH_ArcStroke( canvas, 3.0f * f.seat, 1.3f, 0.0f, 360.0f * f.slide, plain );
	XH_DrawHoldFire( canvas, f, 6.0f );

	if ( f.hasHeat ) {
		const float x = reach + 5.0f;
		const float split = 8.0f - 16.0f * idMath::ClampFloat( 0.0f, 1.0f, f.heat );
		idVec4 hot = XH_HeatInk( XH_Ink( canvas, f, f.open ), f.heat );
		if ( f.overheat > 0.02f ) {
			const float blink = f.pulse > 0.5f ? 0.55f + 0.45f * idMath::Cos( f.seconds * 11.0f ) : 1.0f;
			hot = XH_Tint( hot, colorCrosshairHot, f.overheat );
			hot.w *= XH_Lerp( 1.0f, blink, f.overheat );
		}
		const idVec4 track = XH_Ink( canvas, f, 0.22f * f.open );
		for ( int side = -1; side <= 1; side += 2 ) {
			const float sx = (float)side;
			XH_Stroke( canvas, idVec2( sx * x, 8.0f ), idVec2( sx * x, split ), 1.6f, hot );
			XH_Stroke( canvas, idVec2( sx * x, split ), idVec2( sx * x, -8.0f ), 1.6f, track );
		}
	}
	XH_DrawOutOfRange( canvas, f, plain, reach + 11.0f );
}

/*
================
XH_DrawSpaceMissiles

The Awakening's missile turret: a lock box.  Its corners close on a target,
blinking yellow while the lock builds, and snap tight in green round a
diamond once it holds.  The pips under it are the magazine: they go dark as
missiles leave and light again as they load.
================
*/
static void XH_DrawSpaceMissiles( xhCanvas &canvas, const xhFrame_t &f, const crosshairSignals_t &signals ) {
	const float acquiring = idMath::ClampFloat( 0.0f, 1.0f, f.lock * 2.0f );
	const float locked = XH_EaseInOut( idMath::ClampFloat( 0.0f, 1.0f, ( f.lock - 0.5f ) * 2.0f ) );
	const float half = 18.0f - 5.0f * acquiring - 4.0f * locked + 5.0f * f.range + 1.2f * f.kick - 0.6f * f.punch + 12.0f * ( 1.0f - f.slide );
	const float blink = ( f.pulse > 0.5f && acquiring > 0.02f && locked < 0.98f ) ? 0.7f + 0.3f * idMath::Cos( f.seconds * 20.0f ) : 1.0f;

	idVec4 ink = XH_Ink( canvas, f, f.open * ( 1.0f - 0.45f * f.range ) );
	ink = XH_Tint( ink, colorCockpitAcquire, 0.85f * acquiring * ( 1.0f - locked ) );
	ink = XH_Tint( ink, colorCockpitLocked, 0.85f * locked );
	ink = XH_Tint( ink, colorCockpitFriendly, 0.85f * f.friendly );
	idVec4 corners = ink;
	corners.w *= blink;

	const float reach = half * idMath::SQRT_TWO;
	for ( int i = 0; i < 4; i++ ) {
		XH_CornerStroke( canvas, 45.0f + 90.0f * (float)i, reach, 6.0f - 1.5f * locked, 2.0f, corners );
	}

	// the aim: an open cross, and a diamond round it once the lock holds
	for ( int i = 0; i < 4; i++ ) {
		XH_SpokeStroke( canvas, 90.0f * (float)i, 1.6f, 1.6f + 2.6f * f.seat, 1.5f, ink );
	}
	if ( locked > 0.02f ) {
		idVec4 diamond = ink;
		diamond.w *= locked;
		const float r = 6.0f + 3.0f * ( 1.0f - locked ) + 2.0f * f.lockFlash;
		for ( int i = 0; i < 4; i++ ) {
			const idVec2 a = xhCanvas::Bearing( 90.0f * (float)i ) * r;
			const idVec2 b = xhCanvas::Bearing( 90.0f * (float)( i + 1 ) ) * r;
			XH_Stroke( canvas, a + ( b - a ) * 0.18f, a + ( b - a ) * 0.82f, 1.4f, diamond );
		}
	}
	XH_DrawHoldFire( canvas, f, 7.0f );

	// the magazine
	if ( signals.clipSize >= 1 && signals.clipSize <= 12 && signals.clip >= 0 ) {
		const float y = half + 5.0f;
		const float pitch = 4.0f;
		const float left = -0.5f * pitch * (float)( signals.clipSize - 1 );
		const float loading = ( signals.reloadProgress >= 0.0f ) ? idMath::ClampFloat( 0.0f, 1.0f, signals.reloadProgress ) : 0.0f;
		for ( int i = 0; i < signals.clipSize; i++ ) {
			float lit = 0.22f;
			if ( i < signals.clip ) {
				lit = 1.0f;
			} else if ( i == signals.clip ) {
				lit = 0.22f + 0.5f * loading;
			}
			const float pop = ( i == signals.clip - 1 ) ? 0.8f * xhState.clipPop : 0.0f;
			XH_Stroke( canvas, idVec2( left + pitch * (float)i, y - pop ), idVec2( left + pitch * (float)i, y + 2.6f ), 1.6f,
					   XH_Ink( canvas, f, f.open * lit ) );
		}
	}
	XH_DrawOutOfRange( canvas, f, ink, reach + 5.0f );
}

/*
===============================================================================

	A cockpit's glass.

	The design goes onto a pane raked back in front of the pilot.  The pane
	powers up as the pilot climbs in: its corners come on, then a scan line
	runs down it and leaves the design and the heading tape behind it.  A hit
	on the vehicle jolts the projection; a stall of its electrics leaves a
	faint, flickering ghost until it restarts, when the pane boots again.

===============================================================================
*/
typedef struct xhCockpit_s {
	bool				active;			// a design was on the glass last frame
	bool				stalled;
	float				bootStart;		// drawn clock when the pane last powered up
} xhCockpit_t;
static xhCockpit_t	xhCockpitState = { false, false, 0.0f };
static int			xhTestJolt = 0;
static bool			xhTestBoot = false;

typedef struct xhCockpitFrame_s {
	float				pane;			// 0..1 the pane's corners coming on
	float				reveal;			// the scan line's height: nothing below it is drawn yet
	float				scan;			// the scan line's own brightness
	float				jolt;			// 1 as a hit lands .. 0
	float				power;			// 1, or the faint flicker of a stalled cockpit
} xhCockpitFrame_t;

static void XH_CockpitFrame( bool glass, const crosshairSignals_t &signals, bool calm, bool steady, float unit, xhCockpitFrame_t &c ) {
	xhCockpit_t &cp = xhCockpitState;
	const float now = xhState.seconds;

	c.pane = 1.0f;
	c.reveal = idMath::INFINITY;
	c.scan = 0.0f;
	c.jolt = 0.0f;
	c.power = 1.0f;
	if ( !glass ) {
		cp.active = false;
		return;
	}
	// climbing in, or the electrics coming back, powers the pane up
	if ( !cp.active || ( cp.stalled && !signals.stalled ) || xhTestBoot ) {
		cp.bootStart = now;
		xhTestBoot = false;
	}
	cp.active = true;
	cp.stalled = signals.stalled;

	const float t = Max( 0.0f, now - cp.bootStart );
	c.pane = idMath::ClampFloat( 0.0f, 1.0f, t / 0.2f );
	const float sweep = ( t - 0.15f ) / ( XH_BOOT_TIME - 0.3f );
	if ( !calm && sweep < 1.0f ) {
		c.reveal = XH_Lerp( XH_PANE_TOP, XH_PANE_BOTTOM, idMath::ClampFloat( 0.0f, 1.0f, sweep ) ) / unit;
		c.scan = ( sweep > 0.0f ) ? 1.0f : 0.0f;
	}

	const int hitTime = Max( signals.hitTime, xhTestJolt );
	const int age = gameLocal.time - hitTime;
	if ( hitTime > 0 && age >= 0 && age < SEC2MS( XH_JOLT_TIME ) ) {
		const float left = 1.0f - (float)age / SEC2MS( XH_JOLT_TIME );
		c.jolt = left * left;
	}

	if ( signals.stalled ) {
		c.power = steady ? 0.15f : 0.12f + 0.1f * XH_Flicker( 3, gameLocal.time );
	}
}

/*
================
XH_DrawCockpitPane

The pane's corners, the boot's scan line, and a heading tape along the top:
a tick every five degrees, longer every fifteen and at the cardinal points,
a diamond over north, and a caret under the heading.
================
*/
static void XH_DrawCockpitPane( xhCanvas &canvas, const xhFrame_t &f, const crosshairSignals_t &signals, const xhCockpitFrame_t &c ) {
	const float v = 1.0f / canvas.Unit();		// one virtual unit in master units
	const float reveal = canvas.reveal;
	canvas.reveal = idMath::INFINITY;

	const idVec4 edge = canvas.Ink( 0.26f * c.pane * c.power );
	for ( int i = 0; i < 4; i++ ) {
		const float sx = ( i & 1 ) ? 1.0f : -1.0f;
		const float sy = ( i & 2 ) ? 1.0f : -1.0f;
		const idVec2 corner( sx * XH_PANE_HALF_WIDTH * v, ( sy > 0.0f ? XH_PANE_BOTTOM : XH_PANE_TOP ) * v );
		const idVec2 points[ 3 ] = { corner - idVec2( sx * 10.0f * v, 0.0f ), corner, corner - idVec2( 0.0f, sy * 7.0f * v ) };
		XH_PathStroke( canvas, points, 3, 0.7f * v, edge );
	}
	if ( c.scan > 0.0f && reveal < XH_PANE_BOTTOM * v ) {
		XH_Stroke( canvas, idVec2( -XH_PANE_HALF_WIDTH * v, reveal ), idVec2( XH_PANE_HALF_WIDTH * v, reveal ), 0.6f * v,
				   canvas.Ink( 0.75f * c.scan * c.power ) );
	}
	canvas.reveal = reveal;

	if ( !signals.hasHeading ) {
		return;
	}
	const float alpha = 0.7f * c.power * c.pane;
	const float y = XH_TAPE_Y * v;
	const float scale = XH_TAPE_HALF_WIDTH * v / XH_TAPE_HALF_SPAN;
	const int first = (int)idMath::Ceil( ( signals.heading - XH_TAPE_HALF_SPAN ) / 5.0f ) * 5;
	for ( int degrees = first; (float)degrees <= signals.heading + XH_TAPE_HALF_SPAN; degrees += 5 ) {
		const float x = ( (float)degrees - signals.heading ) * scale;
		const float edgeFade = 1.0f - idMath::ClampFloat( 0.0f, 1.0f, ( idMath::Fabs( x ) / ( XH_TAPE_HALF_WIDTH * v ) - 0.6f ) / 0.4f );
		const int compass = ( ( degrees % 360 ) + 360 ) % 360;
		const float length = ( ( compass % 90 == 0 ) ? 4.2f : ( ( compass % 15 == 0 ) ? 2.6f : 1.4f ) ) * v;
		const idVec4 ink = canvas.Ink( alpha * edgeFade );
		XH_Stroke( canvas, idVec2( x, y ), idVec2( x, y - length ), 0.6f * v, ink );
		if ( compass == 0 ) {
			XH_DiamondStroke( canvas, idVec2( x, y - length - 2.0f * v ), 0.9f * v, ink );
		}
	}
	const idVec2 caret[ 3 ] = { idVec2( -1.8f * v, y + 3.4f * v ), idVec2( 0.0f, y + 1.2f * v ), idVec2( 1.8f * v, y + 3.4f * v ) };
	XH_PathStroke( canvas, caret, 3, 0.7f * v, canvas.Ink( 0.85f * c.power * c.pane ) );
}

static void XH_DrawVehicle( xhCanvas &canvas, const xhFrame_t &f, xhDesign_t design, const crosshairSignals_t &signals ) {
	switch ( design ) {
		case XH_WALKER_MGUN:		XH_DrawWalkerMgun( canvas, f ); break;
		case XH_WALKER_ROCKETS:		XH_DrawWalkerRockets( canvas, f, signals ); break;
		case XH_TANK_CANNON:		XH_DrawTankCannon( canvas, f, signals ); break;
		case XH_TANK_MGUN:			XH_DrawTankMgun( canvas, f ); break;
		case XH_TRAM_GUN:			XH_DrawTramGun( canvas, f ); break;
		case XH_FLATBED_GUN:		XH_DrawFlatbedGun( canvas, f ); break;
		case XH_SPEEDER_MGUN:		XH_DrawSpeederMgun( canvas, f ); break;
		case XH_SPEEDER_CANNON:		XH_DrawSpeederCannon( canvas, f ); break;
		case XH_TURRET_CHAINGUN:	XH_DrawTurretChaingun( canvas, f ); break;
		case XH_PULSE_CANNON:		XH_DrawPulseCannon( canvas, f ); break;
		case XH_SPACE_MISSILES:		XH_DrawSpaceMissiles( canvas, f, signals ); break;
		default:					break;
	}
}

/*
===============================================================================

	The Awakening's guns.

	The expansion's new weapons borrow stock pictures in their defs, so they
	wear designs of their own here.  Drawn from strokes, as the vehicles'
	designs are, and the same way: every sheath first, then the ink.

===============================================================================
*/

/*
================
XH_DrawFreezeGun

An ice crystal inside a ring of six cells.  The crystal grows its arms as the
gun comes up; held fire pushes its arms out as the bolts spread, and frost
drifts out between them.  The arms come to rest while the spray runs, so
only the frost and the draining cell are drawn anew each frame.  The cells are the battery:
they go dark from the last as the spray drains it, freeze over again one
after another as it recharges, and flash when it is full again.  A flat
battery shatters the crystal at its barbs; it knits back together as the
charge returns.
================
*/
static void XH_DrawFreezeGun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4	ink = XH_Ink( canvas, f, f.open );
	const float		shatter = XH_EaseInOut( f.empty );
	const float		squeeze = 1.0f - 0.08f * f.punch;
	const float		flare = f.sustain;
	const float		turn = -30.0f * ( 1.0f - f.slide );
	const float		root = 2.6f * squeeze * f.slide;
	const float		knee = 6.4f * squeeze * f.slide;
	const float		tip = 10.6f * squeeze * f.slide;
	const float		barb = 2.7f * Max( 0.0f, f.seat );
	const float		barbAngle = DEG2RAD( 40.0f );
	const float		bc = idMath::Cos( barbAngle );
	const float		bs = idMath::Sin( barbAngle );

	for ( int i = 0; i < 6; i++ ) {
		const idVec2	along = xhCanvas::Bearing( turn + 60.0f * (float)i );
		const idVec2	across( -along.y, along.x );
		// broken at the barbs, each outer half drifting off a little askew
		const idVec2	drift = ( along * ( 1.8f + 0.7f * XH_Flicker( i, 0 ) ) + across * ( 0.9f * XH_Flicker( i + 6, 0 ) ) ) * shatter;
		// the spray: each arm pushed out along itself
		const float		push = 1.6f * flare;
		const idVec2	kneePoint = along * ( knee + push );

		if ( shatter > 0.001f ) {
			XH_Stroke( canvas, along * ( root + push ), kneePoint - along * ( 0.5f * shatter ), 1.5f, ink );
			XH_Stroke( canvas, kneePoint + drift, along * ( tip + push ) + drift, 1.5f, ink );
		} else {
			// whole: one stroke, not two
			XH_Stroke( canvas, along * ( root + push ), along * ( tip + push ), 1.5f, ink );
		}
		if ( barb > 0.05f ) {
			const idVec2 base = kneePoint + drift;
			XH_Stroke( canvas, base, base + ( along * bc + across * bs ) * barb, 1.2f, ink );
			XH_Stroke( canvas, base, base + ( along * bc - across * bs ) * barb, 1.2f, ink );
		}
	}

	// frost drifting out between the arms while the spray runs: light on its
	// own, with no sheath, since it never holds still long enough to need one
	if ( f.fire > 0.02f && f.motion > 0.5f && XH_InkPass() ) {
		const idVec4	frost = XH_Tint( ink, colorCrosshairFrost, 0.7f );
		const idVec2	diagonal( HITMARKER_DIAGONAL, HITMARKER_DIAGONAL );
		for ( int i = 0; i < 6; i++ ) {
			const float age = fmodf( f.seconds * 2.4f + 0.37f * (float)i, 1.0f );
			const float size = 0.8f * ( 1.0f - 0.5f * age );
			idVec4 mote = frost;
			mote.w *= 0.85f * f.fire * ( 1.0f - age );
			canvas.Box( xhCanvas::Bearing( turn + 30.0f + 60.0f * (float)i ) * ( 3.5f + 8.0f * age ), diagonal, size, size, mote );
		}
	}

	// the cells: lit in order, the one recharging frosting over as it fills
	const float charge = f.hasTank ? f.tank : 1.0f;
	const float cells = 6.0f * charge;
	const float low = ( f.hasTank && charge > 0.0f && charge < 0.34f ) ? f.pulse * ( 0.5f + 0.5f * idMath::Sin( f.seconds * 9.0f ) ) : 0.0f;
	const float radius = 13.4f * ( 0.7f + 0.3f * f.slide ) * squeeze + 0.7f * f.ready;
	const float half = 21.0f * f.slide;
	idVec4 glass = ink;
	glass.w *= 0.4f;
	for ( int i = 0; i < 6; i++ ) {
		const float middle = 30.0f + 60.0f * (float)i;
		const float from = middle - half;
		const float to = middle + half;
		const float full = idMath::ClampFloat( 0.0f, 1.0f, cells - (float)i );
		const float lit = from + ( to - from ) * full;
		if ( full > 0.0f ) {
			idVec4 cell = ( full < 1.0f ) ? XH_Tint( ink, colorCrosshairFrost, 0.85f ) : ink;
			cell.w *= 1.0f - 0.45f * low;
			XH_ArcStroke( canvas, radius, 1.7f + 0.5f * f.ready, from, lit, cell );
		}
		// an empty cell keeps only its far end, a tick that says where it stops
		if ( full < 1.0f && XH_InkPass() ) {
			canvas.Spoke( to - 1.2f, radius - 1.3f, radius + 1.3f, 1.0f, glass );
		}
	}

	XH_DotStroke( canvas, vec2_origin, 1.1f * Max( 0.0f, f.seat ), ink );
}

/*
================
XH_DrawNapalmLauncher

The Awakening's napalm launcher (its def is weapon_goobgun) wears the napalm
gun's crosshair from the 1.4 patch reinterpreted as a gear: the chunks round
its broken ring become teeth, and the ring breaks into five segments of
three flat facets, a tooth on each.  No Quake emblem inside, no spattered
edges.

The teeth are the fuel: they go out from the last as the clip drains,
leaving stubs, and light again one after another on a reload.  Each shot
clicks the gear a segment round, which lands where it started, and spits
burning drops out of the gaps; the teeth flash when the next charge is
ready.  On the flamethrower (zoomed, with the expansion's flame mod) every
shot clicks it on, so it runs like a motor, the gear draws in and its teeth
flare into flames.  An empty launcher's segments drift apart.

At rest nothing moves, and fuel changes only which teeth are lit, so a
launcher that is not firing is not drawn anew.  A facet is one quad and its
sheath where an arc of the same span is several, which keeps the click,
the one time the whole gear moves, cheap.
================
*/
static const int	XH_NAPALM_SEGMENTS = 5;
static const int	XH_NAPALM_TEETH = 3;		// to a segment
static const float	XH_NAPALM_PITCH = 20.0f;	// degrees between teeth: one to a facet
static const float	XH_NAPALM_HALF = 30.0f;		// a segment's half span: 12 degree gaps

static void XH_DrawNapalmLauncher( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4	ink = XH_Ink( canvas, f, f.open );
	const float		flame = XH_EaseInOut( f.zoom );
	const float		broken = XH_EaseInOut( f.empty );
	const int		teeth = XH_NAPALM_SEGMENTS * XH_NAPALM_TEETH;
	const float		lit = ( f.hasTank ? f.tank : 1.0f ) * (float)teeth;
	const float		chase = (float)( teeth + 2 ) * fmodf( f.seconds * 0.8f, 1.0f );
	// a segment round with each shot: it lands looking the same, and holds still after
	const float		click = ( f.shotAge >= 0 && f.shotAge < 260 ) ? XH_EaseOut( (float)f.shotAge / 260.0f ) : 1.0f;
	const float		turn = 36.0f * ( 1.0f - f.slide ) + 72.0f * click;
	// no swell on the shot: the click carries it, and after the click only the drops move
	const float		scale = ( 1.0f + 0.4f * ( 1.0f - f.slide ) ) * ( 1.0f - 0.05f * f.punch - 0.10f * flame );
	const float		radius = 19.0f * scale;
	const float		half = XH_NAPALM_HALF * f.slide * ( 1.0f - 0.25f * broken );
	const float		apart = 2.5f * broken;
	const idVec4	body = XH_Tint( ink, colorCrosshairWarm, 0.6f * flame );
	idVec4			tooth = XH_Tint( ink, colorCrosshairWarm, 0.8f * flame );
	if ( f.ready > 0.0f ) {
		tooth = XH_Mix( tooth, idVec4( 1.0f, 1.0f, 1.0f, tooth.w ), 0.5f * f.ready );
	}
	idVec4			stub = ink;
	stub.w *= 0.3f;

	for ( int k = 0; k < XH_NAPALM_SEGMENTS; k++ ) {
		const float		middle = turn + 72.0f * (float)k;
		const float		r = radius + apart;
		idVec2			facets[ XH_NAPALM_TEETH + 1 ];
		for ( int e = 0; e <= XH_NAPALM_TEETH; e++ ) {
			facets[ e ] = xhCanvas::Bearing( middle - half + 2.0f * half * (float)e / (float)XH_NAPALM_TEETH ) * r;
		}
		// Each facet runs past an inner vertex by just enough to close the
		// corner's outside (half its width times the tangent of half the
		// bend), where a joined path's overlap would show as a seam while the
		// gear is dimmed.
		const float mitre = 1.3f * idMath::Tan( DEG2RAD( half / (float)XH_NAPALM_TEETH ) );
		for ( int e = 0; e < XH_NAPALM_TEETH; e++ ) {
			idVec2 along = facets[ e + 1 ] - facets[ e ];
			along.Normalize();
			const idVec2 from = ( e > 0 ) ? facets[ e ] - along * mitre : facets[ e ];
			const idVec2 to = ( e + 1 < XH_NAPALM_TEETH ) ? facets[ e + 1 ] + along * mitre : facets[ e + 1 ];
			XH_Stroke( canvas, from, to, 2.6f, body );
		}

		for ( int t = 0; t < XH_NAPALM_TEETH; t++ ) {
			const int	index = k * XH_NAPALM_TEETH + t;
			float		full = idMath::ClampFloat( 0.0f, 1.0f, lit - (float)index );
			if ( f.reload > 0.02f ) {
				full = Max( full, f.reload * idMath::ClampFloat( 0.0f, 1.0f, chase - (float)index ) );
			}
			const float	bearing = middle + XH_NAPALM_PITCH * (float)( t - 1 ) * f.slide;
			// from the facet's outer face, which lies inside the circle at its middle
			const float	root = r * idMath::Cos( DEG2RAD( half / (float)XH_NAPALM_TEETH ) ) + 0.9f;
			if ( full < 0.5f ) {
				// spent: a stub
				XH_SpokeStroke( canvas, bearing, root, root + 1.0f, 3.0f, stub );
				continue;
			}
			// the flamethrower lengthens the teeth into flames, flickering while it fires
			const float	flare = flame * ( 2.2f + 1.2f * f.fire * f.motion * XH_Flicker( index, f.time ) );
			XH_SpokeStroke( canvas, bearing, root, root + 3.4f + 0.6f * f.ready + flare, 3.2f - 0.9f * flame, tooth );
		}
	}

	// burning drops spat out of the gaps
	if ( f.shotAge >= 0 && f.shotAge < 380 && f.motion > 0.5f ) {
		const float	age = (float)f.shotAge / 380.0f;
		const float	out = radius + 2.0f + 9.0f * XH_EaseOut( age );
		idVec4		spit = XH_Tint( ink, XH_Mix( colorCrosshairWarm, colorCrosshairHot, age ), 0.8f );
		spit.w *= 0.9f * ( 1.0f - age ) * ( 1.0f - age );
		for ( int k = 0; k < XH_NAPALM_SEGMENTS; k++ ) {
			const idVec2 at = xhCanvas::Bearing( turn + 36.0f + 72.0f * (float)k ) * out + idVec2( 0.0f, 6.0f * age * age );
			XH_DiamondStroke( canvas, at, 1.1f * ( 1.0f - 0.5f * age ), spit );
		}
	}

	XH_DotStroke( canvas, vec2_origin, Max( 0.0f, f.seat ), ink );
}

/*
================
XH_DrawSpikeGun

The core cannon's loaded spike, poised over the aim point between two
harpoon barbs, with holdover ticks under it for the spike's drop.  The shot
sends the spike down through the aim point and throws the barbs apart; the
next spike slides down out of the dark into its seat as the gun cycles, the
barbs closing in behind it, and seats with a flash.  The scope draws the
barbs out into hairlines with mil ticks and the holdover into a ladder.  Out
of spikes only a ghost of one is left, and the barbs hang.
================
*/
static void XH_DrawSpikeGun( xhCanvas &canvas, const xhFrame_t &f ) {
	const idVec4	ink = XH_Ink( canvas, f, f.open );
	const float		wait = 1.0f - f.cycle;
	const float		scope = XH_EaseInOut( f.zoom );
	const float		empty = XH_EaseInOut( f.empty );

	// the barbs
	const float		apart = 5.0f * wait * idMath::Sqrt( wait ) + 2.2f * f.kick - 1.0f * f.punch + 14.0f * ( 1.0f - f.slide ) + 1.5f * f.standby;
	const float		inner = 6.0f + apart - 1.0f * scope;
	const float		outer = inner + 9.0f + 10.0f * scope;
	const float		hang = DEG2RAD( 20.0f * empty );
	const float		hc = idMath::Cos( hang );
	const float		hs = idMath::Sin( hang );
	const float		hook = 2.4f * ( 1.0f - scope );
	idVec4			tick = ink;
	tick.w *= scope;
	for ( int side = -1; side <= 1; side += 2 ) {
		const float		sx = (float)side;
		const idVec2	along( sx * hc, hs );	// an empty gun's barbs hang at their outer ends
		const idVec2	up( sx * hs, -hc );
		const idVec2	from = along * inner;

		XH_Stroke( canvas, from, along * outer, 1.5f - 0.5f * scope, ink );
		if ( hook > 0.05f ) {
			XH_Stroke( canvas, from, from + along * ( 0.9f * hook ) + up * hook, 1.2f, ink );
		}
		if ( scope > 0.02f ) {
			for ( int k = 1; k <= 3; k++ ) {
				const idVec2	at = along * ( inner + 4.5f * (float)k );
				const float		h = ( k == 2 ) ? 1.6f : 1.0f;
				XH_Stroke( canvas, at - up * h, at + up * h, 0.9f, tick );
			}
		}
	}

	// the spike: it slides down out of the dark as the gun cycles and seats a
	// little short of the aim point; through the scope it draws up small
	const float		scale = 1.0f - 0.4f * scope;
	const float		tipY = -( 4.6f + 16.0f * ( 1.0f - f.slide ) + 13.0f * ( 1.0f - XH_EaseOut( f.cycle ) ) + 2.0f * scope );
	idVec4			spike = XH_Ink( canvas, f, f.open * ( 0.15f + 0.85f * f.cycle ) * ( 1.0f - 0.75f * empty ) );
	if ( f.ready > 0.0f ) {
		spike = XH_Mix( spike, idVec4( 1.0f, 1.0f, 1.0f, spike.w ), 0.55f * f.ready );
	}
	const idVec2	head[ 3 ] = { idVec2( -2.4f * scale, tipY - 5.2f * scale ), idVec2( 0.0f, tipY ), idVec2( 2.4f * scale, tipY - 5.2f * scale ) };
	const idVec2	fins[ 3 ] = { idVec2( -2.0f * scale, tipY - 16.0f * scale ), idVec2( 0.0f, tipY - 13.0f * scale ), idVec2( 2.0f * scale, tipY - 16.0f * scale ) };
	XH_PathStroke( canvas, head, 3, 1.4f, spike );
	XH_Stroke( canvas, idVec2( 0.0f, tipY - 1.0f * scale ), idVec2( 0.0f, tipY - 14.5f * scale ), 1.3f, spike );
	XH_PathStroke( canvas, fins, 3, 1.1f, spike );

	// the spike that left with the shot, streaking down through the aim point
	if ( f.shotAge >= 0 && f.shotAge < 150 && f.motion > 0.5f ) {
		const float	age = (float)f.shotAge / 150.0f;
		const float	y = -4.6f + 26.0f * age;
		idVec4		streak = ink;
		streak.w *= 1.0f - age;
		XH_Stroke( canvas, idVec2( 0.0f, y - 12.0f ), idVec2( 0.0f, y ), 1.3f * ( 1.0f - 0.5f * age ), streak );
	}

	// holdover for the spike's drop: two ticks, a ladder of four through the scope
	const int rungs = ( scope > 0.02f ) ? 4 : 2;
	for ( int k = 0; k < rungs; k++ ) {
		const float	y = 6.5f + 3.6f * (float)k + 1.5f * f.kick + 3.0f * ( 1.0f - f.slide );
		const float	half = ( 2.6f - 0.45f * (float)k ) * ( 1.0f + 0.3f * scope );
		idVec4		rung = ( k < 2 ) ? ink : tick;
		rung.w *= 0.85f;
		XH_Stroke( canvas, idVec2( -half, y ), idVec2( half, y ), 1.1f, rung );
	}

	XH_DotStroke( canvas, vec2_origin, 0.95f * Max( 0.0f, f.seat ), ink );
}

static void XH_DrawStrokeWeapon( xhCanvas &canvas, const xhFrame_t &f, xhDesign_t design ) {
	switch ( design ) {
		case XH_FREEZE_GUN:	XH_DrawFreezeGun( canvas, f ); break;
		case XH_NAPALM_LAUNCHER:	XH_DrawNapalmLauncher( canvas, f ); break;
		case XH_SPIKE_GUN:	XH_DrawSpikeGun( canvas, f ); break;
		default:			break;
	}
}

/*
===============================================================================

	Overlays every design shares.

===============================================================================
*/

/*
================
XH_DrawAimPoint

What a folded design leaves behind: a dot on the aim point for as long as a
combat crosshair is the cursor.  It hands over to the design as that
assembles, so a weapon change never leaves the player without an aim.
================
*/
static void XH_DrawAimPoint( xhCanvas &canvas, const xhFrame_t &f ) {
	const float alpha = f.aim * ( 1.0f - XH_EaseInOut( f.open ) );
	if ( alpha <= 0.004f ) {
		return;
	}
	canvas.Disc( vec2_origin, XH_AIM_RADIUS + 1.3f, canvas.Shade( 0.5f * alpha ) );
	canvas.Disc( vec2_origin, XH_AIM_RADIUS, canvas.Ink( alpha ) );
}

/*
================
XH_DrawGauge

Reloading.  A weapon fed a round at a time shows the rounds: one pip each
round the clip holds, lit as they go in.  Anything else shows a sweep, a
measured one where the weapon knows how far along it is.
================
*/
static void XH_DrawGauge( xhCanvas &canvas, const xhFrame_t &f, const xhStyle_t &style, const crosshairSignals_t &signals ) {
	if ( f.reload <= 0.02f || style.gauge <= 0.0f ) {
		return;
	}

	const float alpha = f.reload * f.open;
	const idVec4 lit = canvas.Ink( 0.95f * alpha );
	const idVec4 dark = canvas.Shade( 0.5f * alpha );

	if ( signals.reloadProgress >= 0.0f ) {
		const float sweep = 360.0f * idMath::ClampFloat( 0.0f, 1.0f, signals.reloadProgress );
		canvas.Arc( style.gauge, 2.4f, 0.0f, sweep, dark );
		canvas.Arc( style.gauge, 1.2f, 0.0f, sweep, lit );
		return;
	}

	if ( signals.clipSize >= 2 && signals.clipSize <= 12 && signals.clip >= 0 ) {
		for ( int i = 0; i < signals.clipSize; i++ ) {
			const float bearing = 360.0f * ( (float)i + 0.5f ) / (float)signals.clipSize;
			const bool loaded = i < signals.clip;
			const float pop = ( i == signals.clip - 1 ) ? 1.6f * xhState.clipPop : 0.0f;

			canvas.Spoke( bearing, style.gauge - 1.7f, style.gauge + 1.7f + pop, 2.8f, dark );
			canvas.Spoke( bearing, style.gauge - 1.1f, style.gauge + 1.1f + pop, 1.6f, loaded ? lit : canvas.Ink( 0.3f * alpha ) );
		}
		return;
	}

	canvas.Arc( style.gauge, 2.4f, xhState.busyPhase, xhState.busyPhase + 110.0f, dark );
	canvas.Arc( style.gauge, 1.2f, xhState.busyPhase, xhState.busyPhase + 110.0f, lit );
	canvas.Arc( style.gauge, 2.4f, xhState.busyPhase + 180.0f, xhState.busyPhase + 290.0f, dark );
	canvas.Arc( style.gauge, 1.2f, xhState.busyPhase + 180.0f, xhState.busyPhase + 290.0f, lit );
}

/*
================
XH_DrawLock

A vehicle gun with a target: four corners close on the design.  The nailgun
shows its lock in its own brackets.
================
*/
static void XH_DrawLock( xhCanvas &canvas, const xhFrame_t &f, const xhStyle_t &style ) {
	if ( f.lock <= 0.02f ) {
		return;
	}

	const float locked = XH_EaseOut( f.lock );
	const float reach = style.outer + 3.0f + 7.0f * ( 1.0f - locked ) + 2.0f * f.lockFlash;
	idVec4 ink = ( f.lock > 0.98f ) ? colorCrosshairLocked : colorCrosshairAcquire;
	ink.w = f.alpha * f.open * Min( 1.0f, f.lock * 2.0f );

	for ( int i = 0; i < 4; i++ ) {
		const idVec2	corner = xhCanvas::Bearing( 45.0f + 90.0f * (float)i ) * reach;
		const idVec2	horizontal( corner.x > 0.0f ? -1.0f : 1.0f, 0.0f );
		const idVec2	vertical( 0.0f, corner.y > 0.0f ? -1.0f : 1.0f );

		canvas.Line( corner, corner + horizontal * 4.5f, 1.4f, ink );
		canvas.Line( corner, corner + vertical * 4.5f, 1.4f, ink );
	}
}

/*
================
XH_DrawHit

The hit marker's pulse, docked.  Same tiers, colors and timing as the marker
it replaces, but placed in the clear space of the design in hand, so it reads
as a part of the crosshair that was waiting there.  A kill also sends one thin
ring out from the design's edge.
================
*/
static void XH_DrawHit( xhCanvas &canvas, const xhFrame_t &f, const xhStyle_t &style ) {
	if ( f.hitAlpha <= 0.0f ) {
		return;
	}

	// A hit is news whatever the crosshair is doing.  The rocket that lands
	// while the next weapon is still coming up must read as clearly as one
	// that lands on an assembled design, so the marks never fade with it.
	idVec4 color = f.hitColor;
	color.w = f.hitAlpha;

	if ( f.kill ) {
		const float reach = style.outer * XH_EaseOut( f.open ) + 2.0f + 9.0f * f.hitExpansion;
		canvas.Arc( reach, 1.3f * ( 1.0f - 0.5f * f.hitExpansion ), 0.0f, 360.0f,
					idVec4( color.x, color.y, color.z, color.w * 0.8f ) );
	}

	if ( !f.hitMarks ) {
		return;
	}

	// With the design away its clear space is gone too: the marks dock round
	// the aim point, and move out to their place as the design assembles.  A
	// design whose own pieces are the marks needs these only while it is away.
	float dock = style.hitDock;
	float dockScale = style.hitScale;
	if ( dock <= 0.0f ) {
		dock = XH_LOOSE_HIT_DOCK;
		dockScale = XH_LOOSE_HIT_SCALE;
		color.w *= 1.0f - f.open;
		if ( color.w <= 0.004f ) {
			return;
		}
	} else {
		const float seated = XH_EaseInOut( f.open );
		dock = XH_Lerp( XH_LOOSE_HIT_DOCK, dock, seated );
		dockScale = XH_Lerp( XH_LOOSE_HIT_SCALE, dockScale, seated );
	}

	const hitMarkerTierStyle_t &tier = hitMarkerTierStyles[ f.hitTier ];
	const float size = dockScale * XH_HIT_UNIT * idMath::ClampFloat( 0.25f, 4.0f, hud_hitMarkerScale.GetFloat() );
	const float inner = dock + HITMARKER_BASE_SPREAD * tier.spreadScale * f.hitExpansion * size;
	const float length = HITMARKER_BASE_LENGTH * tier.lengthScale * ( 1.0f - HITMARKER_LENGTH_TAPER * f.hitExpansion ) * size;
	const float width = HITMARKER_BASE_WIDTH * tier.widthScale * ( 1.0f - HITMARKER_WIDTH_TAPER * f.hitExpansion ) * size;
	const float sheath = HITMARKER_OUTLINE_INFLATE * XH_HIT_UNIT * dockScale;
	const idVec4 outline( 0.0f, 0.0f, 0.0f, color.w * HITMARKER_OUTLINE_ALPHA );

	for ( int i = 0; i < 4; i++ ) {
		const float bearing = 45.0f + 90.0f * (float)i;

		canvas.Spoke( bearing, inner - sheath, inner + length + sheath, width + 2.0f * sheath, outline );
		canvas.Spoke( bearing, inner, inner + length, width, color );
	}
}

/*
===============================================================================

	Update.

===============================================================================
*/

/*
================
XH_ReadSignals

On foot the weapon in hand; in a vehicle the gun of the seat.  testCrosshair
overrides are laid over whatever the weapon reports.
================
*/
static void XH_ReadSignals( const rvWeapon *weapon, const rvVehicleWeapon *vehicleWeapon, crosshairSignals_t &signals ) {
	signals.Clear();
	if ( vehicleWeapon != NULL ) {
		vehicleWeapon->GetCrosshairSignals( signals );
	} else if ( weapon != NULL ) {
		weapon->GetCrosshairSignals( signals );
	}

	if ( xhTest.GetNumKeyVals() == 0 ) {
		return;
	}
	if ( xhTest.FindKey( "design" ) ) {
		signals.design = xhTest.GetString( "design" );
		signals.weaponKey = idStr::Hash( signals.design );
	}
	if ( xhTest.FindKey( "weapon" ) ) {
		signals.weaponDesign = xhTest.GetString( "weapon" );
		signals.weaponKey = idStr::Hash( signals.weaponDesign ) ^ 0x20000;
	}
	if ( xhTest.FindKey( "vehicle" ) ) {
		signals.vehicle = true;
		signals.vehicleDesign = xhTest.GetString( "vehicle" );
		signals.weaponKey = idStr::Hash( signals.vehicleDesign ) ^ 0x10000;
	}
	signals.heat = xhTest.GetFloat( "heat", va( "%f", signals.heat ) );
	signals.overheated = xhTest.GetBool( "overheat", signals.overheated ? "1" : "0" );
	signals.friendly = xhTest.GetBool( "friendly", signals.friendly ? "1" : "0" );
	signals.outOfRange = xhTest.GetBool( "range", signals.outOfRange ? "1" : "0" );
	if ( xhTest.FindKey( "heading" ) ) {
		signals.hasHeading = true;
		signals.heading = idMath::AngleNormalize360( xhTest.GetFloat( "heading" ) );
	}
	signals.stalled = xhTest.GetBool( "stall", signals.stalled ? "1" : "0" );
	signals.raised = xhTest.GetBool( "raised", signals.raised ? "1" : "0" );
	signals.rising = xhTest.GetBool( "rising", signals.rising ? "1" : "0" );
	signals.firing = xhTest.GetBool( "fire", signals.firing ? "1" : "0" );
	signals.reloading = xhTest.GetBool( "reload", signals.reloading ? "1" : "0" );
	signals.empty = xhTest.GetBool( "empty", signals.empty ? "1" : "0" );
	signals.zoomed = xhTest.GetBool( "zoom", signals.zoomed ? "1" : "0" );
	signals.clip = xhTest.GetInt( "clip", va( "%d", signals.clip ) );
	signals.clipSize = xhTest.GetInt( "clipsize", va( "%d", signals.clipSize ) );
	signals.reloadProgress = xhTest.GetFloat( "progress", va( "%f", signals.reloadProgress ) );
	signals.charge = xhTest.GetFloat( "charge", va( "%f", signals.charge ) );
	signals.spin = xhTest.GetFloat( "spin", va( "%f", signals.spin ) );
	signals.lock = xhTest.GetFloat( "lock", va( "%f", signals.lock ) );
	signals.tank = xhTest.GetFloat( "tank", va( "%f", signals.tank ) );
	if ( xhTestShot != 0 ) {
		signals.nextAttackTime = xhTestShot;
	}
}

/*
================
XH_Advance

Eases the record toward the signals by one drawn frame.
================
*/
static void XH_Advance( const crosshairSignals_t &signals, bool shown, xhDesign_t wanted, const idMaterial *material, bool calm, bool steady ) {
	xhState_t &st = xhState;

	const int now = gameLocal.GetPresentationTimeMsec();
	float dt = ( st.lastTime != 0 ) ? (float)( now - st.lastTime ) * 0.001f : 0.0f;
	if ( dt < 0.0f || dt > 0.25f ) {
		// a map load, a demo scrub, a long hitch: start again from where we are
		dt = 0.0f;
	}
	st.lastTime = now;
	st.seconds += dt;

	// The aim point outlives the design: a weapon on its way down or up has
	// no design assembled, and the stock cursor never left the aim unmarked.
	st.aim = XH_Approach( st.aim, shown ? 1.0f : 0.0f, dt / XH_AIM_TIME );

	// deploy.  A different weapon folds the old design away before the new
	// one is let on screen, so two designs are never drawn across each other.
	const bool swapped = ( wanted != st.design || signals.weaponKey != st.weaponKey || material != st.material );
	if ( swapped ) {
		st.deploy = ( st.design == XH_NONE ) ? 0.0f : XH_Approach( st.deploy, 0.0f, dt / XH_SWAP_TIME );
		if ( st.deploy <= 0.0f ) {
			const float seconds = st.seconds;
			const int lastTime = st.lastTime;
			const float aim = st.aim;

			memset( &st, 0, sizeof( st ) );
			st.seconds = seconds;
			st.lastTime = lastTime;
			st.aim = aim;
			st.design = wanted;
			st.material = material;
			st.weaponKey = signals.weaponKey;
			st.lastNextAttack = signals.nextAttackTime;
			st.lastClip = signals.clip;
		}
	} else if ( shown && ( signals.raised || signals.rising ) ) {
		// it starts as the weapon starts up, so it is whole by the first shot
		st.deploy = XH_Approach( st.deploy, 1.0f, dt / XH_ASSEMBLE_TIME );
	} else {
		st.deploy = XH_Approach( st.deploy, 0.0f, dt / XH_COLLAPSE_TIME );
	}

	// shots.  Every weapon steps the time of its next attack forward when it
	// fires and never otherwise while it is raised, so the step is the shot,
	// and its size is how long the weapon will make the player wait.  A
	// vehicle's gun that has fired its last round of a charge starts to
	// recharge on the frame of the shot, so for it the recharge is no bar.
	if ( signals.nextAttackTime > st.lastNextAttack && signals.nextAttackTime > gameLocal.time &&
		 signals.raised && ( !signals.reloading || signals.vehicle ) && !swapped ) {
		st.shotTime = gameLocal.time;
		st.shotSeconds = st.seconds;
		st.shotInterval = signals.nextAttackTime - gameLocal.time;
		st.cycling = ( st.shotInterval >= XH_CYCLE_MIN_INTERVAL );
		st.kickVelocity += XH_KICK_IMPULSE * xhStyles[ st.design ].kick * ( calm ? 0.3f : 1.0f );
		st.shots++;
	}
	st.lastNextAttack = signals.nextAttackTime;

	if ( st.cycling && gameLocal.time >= signals.nextAttackTime ) {
		st.cycling = false;
		st.readyFlash = steady ? 0.0f : 1.0f;
	}
	if ( gameLocal.time < st.shotTime ) {
		// the clock went back under us
		st.shotTime = 0;
		st.cycling = false;
	}

	// the shot spring, stepped finely enough to stay stable through a hitch
	for ( float left = dt; left > 0.0f; left -= 0.004f ) {
		const float h = Min( left, 0.004f );
		st.kickVelocity += ( -XH_KICK_FREQUENCY * XH_KICK_FREQUENCY * st.kick
							 - 2.0f * XH_KICK_DAMPING * XH_KICK_FREQUENCY * st.kickVelocity ) * h;
		st.kick += st.kickVelocity * h;
	}
	st.kick = idMath::ClampFloat( -0.5f, XH_KICK_LIMIT, st.kick );

	st.fire = XH_Approach( st.fire, signals.firing ? 1.0f : 0.0f, dt / ( signals.firing ? 0.08f : 0.25f ) );
	st.empty = XH_Approach( st.empty, signals.empty ? 1.0f : 0.0f, dt / 0.2f );
	st.zoom = XH_Approach( st.zoom, signals.zoomed ? 1.0f : 0.0f, dt / 0.15f );
	// held fire builds slowly and lets go a little faster: a vehicle gun's spool and spread
	st.sustain = XH_Approach( st.sustain, ( signals.firing && !signals.overheated ) ? 1.0f : 0.0f, dt / ( signals.firing ? 1.2f : 0.7f ) );
	// the gauntlet's blade turns for as long as the trigger is held, and a
	// vehicle's rotary gun as it spools
	float spin = signals.spin;
	if ( st.design == XH_GAUNTLET ) {
		spin = signals.firing ? 1.0f : 0.0f;
	} else if ( st.design == XH_TANK_MGUN || st.design == XH_TURRET_CHAINGUN ) {
		spin = st.sustain;
	}
	st.spin = XH_Approach( st.spin, idMath::ClampFloat( 0.0f, 1.0f, spin ), dt / 0.12f );

	// heat, and what is under the crosshair
	st.hasHeat = signals.heat >= 0.0f;
	st.heat = XH_Approach( st.heat, idMath::ClampFloat( 0.0f, 1.0f, signals.heat ), dt / 0.12f );
	const float wasOverheated = st.overheat;
	st.overheat = XH_Approach( st.overheat, signals.overheated ? 1.0f : 0.0f, dt / 0.18f );
	if ( !signals.overheated && wasOverheated >= 1.0f && !steady ) {
		st.readyFlash = 1.0f;
	}
	st.friendly = XH_Approach( st.friendly, signals.friendly ? 1.0f : 0.0f, dt / 0.1f );
	st.range = XH_Approach( st.range, signals.outOfRange ? 1.0f : 0.0f, dt / 0.2f );

	// a weapon's own store: taken as it is when the design comes up, then
	// eased, so a battery recharging in steps fills smoothly.  A store that
	// tops up again flashes, as a reload does.
	if ( signals.tank >= 0.0f ) {
		const float tank = idMath::ClampFloat( 0.0f, 1.0f, signals.tank );
		const float wasTank = st.tank;
		st.tank = st.hasTank ? XH_Approach( st.tank, tank, dt / 0.15f ) : tank;
		if ( st.hasTank && st.tank >= 1.0f && wasTank < 1.0f && !steady ) {
			st.readyFlash = 1.0f;
		}
		st.hasTank = true;
	} else {
		st.hasTank = false;
	}

	const float wasReloading = st.reload;
	st.reload = XH_Approach( st.reload, signals.reloading ? 1.0f : 0.0f, dt / ( signals.reloading ? 0.15f : 0.2f ) );
	if ( !signals.reloading && wasReloading >= 1.0f && !signals.empty && !steady ) {
		st.readyFlash = 1.0f;
	}
	st.readyFlash = XH_Approach( st.readyFlash, 0.0f, dt / XH_READY_FLASH_TIME );
	st.busyPhase = idMath::AngleNormalize360( st.busyPhase + XH_BUSY_SPEED * dt * ( calm ? 0.4f : 1.0f ) );

	if ( signals.clip != st.lastClip ) {
		if ( signals.clip > st.lastClip && signals.reloading ) {
			st.clipPop = 1.0f;
		}
		st.lastClip = signals.clip;
	}
	st.clipPop = XH_Approach( st.clipPop, 0.0f, dt / 0.18f );

	// A charge builds as fast as the weapon builds it and lets go at once.  A
	// held charge that is gone was fired: the weapon stepped its attack time
	// when the trigger went down, so the release is the only sign of the shot.
	const float charge = Max( 0.0f, signals.charge );
	if ( st.lastCharge > 0.2f && charge <= 0.0f && signals.raised && !swapped ) {
		st.shotTime = gameLocal.time;
		st.shotSeconds = st.seconds;
		st.kickVelocity += XH_KICK_IMPULSE * xhStyles[ st.design ].kick * ( 1.0f + st.lastCharge ) * ( calm ? 0.3f : 1.0f );
	}
	st.lastCharge = charge;
	st.charge = XH_Approach( st.charge, idMath::ClampFloat( 0.0f, 1.0f, charge ), dt / ( charge > st.charge ? 0.05f : 0.14f ) );

	const float wasLocked = st.lock;
	st.lock = XH_Approach( st.lock, idMath::ClampFloat( 0.0f, 1.0f, signals.lock ), dt / 0.12f );
	if ( st.lock >= 1.0f && wasLocked < 1.0f && !steady ) {
		st.lockFlash = 1.0f;
	}
	st.lockFlash = XH_Approach( st.lockFlash, 0.0f, dt / 0.22f );

	// Whatever turns keeps turning while its weapon does, then coasts on to
	// the next place the design looks the same, so it never snaps back.
	const float symmetry = ( xhStyles[ st.design ].symmetry > 0.0f ) ? xhStyles[ st.design ].symmetry : 90.0f;
	float speed = XH_IsVehicleDesign( st.design ) ? 200.0f : 300.0f;
	if ( st.design == XH_GAUNTLET ) {
		speed = 620.0f;
	}
	if ( calm ) {
		st.spinPhase = 0.0f;
	} else if ( st.spin > 0.02f ) {
		st.spinPhase = fmodf( st.spinPhase + speed * st.spin * dt, symmetry );
	} else if ( st.spinPhase > 0.0f ) {
		st.spinPhase += Max( 40.0f, speed * 0.25f ) * dt;
		if ( st.spinPhase >= symmetry ) {
			st.spinPhase = 0.0f;
		}
	}
}

/*
================
XH_BuildFrame
================
*/
static void XH_BuildFrame( xhFrame_t &f, bool calm, bool steady ) {
	const xhState_t &st = xhState;

	memset( &f, 0, sizeof( f ) );
	f.motion = calm ? 0.0f : 1.0f;
	f.pulse = steady ? 0.0f : 1.0f;
	f.open = st.deploy;
	// reduced motion: the design fades in where it belongs instead of flying there
	f.slide = calm ? 1.0f : XH_EaseOut( st.deploy );
	f.seat = calm ? 1.0f : XH_EaseBack( st.deploy );
	f.kick = st.kick;
	f.fire = st.fire;
	f.reload = st.reload;
	f.empty = st.empty;
	f.standby = Max( st.reload, st.empty );
	f.zoom = st.zoom;
	f.charge = st.charge;
	f.spin = st.spin;
	f.spinPhase = st.spinPhase;
	f.lock = st.lock;
	f.lockFlash = st.lockFlash;
	f.ready = st.readyFlash;
	f.time = gameLocal.time;
	f.seconds = st.seconds;
	// Since the shot, on the drawn clock: the game's own time moves a tic at a
	// time, and a sweep timed by it steps at the tic rate on a faster display.
	const float sinceShot = Max( 0.0f, st.seconds - st.shotSeconds ) * 1000.0f;
	f.shotAge = ( st.shotTime != 0 ) ? (int)sinceShot : -1;
	f.alpha = ( calm ? st.deploy : 1.0f ) * ( 1.0f - XH_STANDBY_DIM * f.standby );
	f.aim = st.aim;
	f.shots = st.shots;
	f.sustain = st.sustain;
	f.heat = st.heat;
	f.hasHeat = st.hasHeat;
	f.overheat = st.overheat;
	f.friendly = st.friendly;
	f.range = st.range;
	f.tank = st.tank;
	f.hasTank = st.hasTank;

	f.cycle = 1.0f;
	if ( st.cycling && st.shotInterval > 0 ) {
		f.cycle = idMath::ClampFloat( 0.0f, 1.0f, sinceShot / (float)st.shotInterval );
	}

	// the hit marker's pulse
	f.hitColor = colorHitMarker;
	f.hitMarks = hud_hitMarker.GetBool();
	const float life = HitMarkerLifeFraction( gameLocal.time );
	if ( life >= 0.0f ) {
		static const float tierPunch[ HITMARKER_TIER_COUNT ] = { 0.45f, 0.7f, 1.0f, 1.25f };
		const hitMarkerTierStyle_t &tier = hitMarkerTierStyles[ hitMarkerPulse.tier ];
		const float fade = HitMarkerAlpha( life, tier.hold );
		const bool mistake = ( hitMarkerPulse.flags & ( HITMARKER_SELF | HITMARKER_TEAM ) ) != 0;

		HitMarkerColorForFlags( hitMarkerPulse.flags, f.hitColor );
		f.hitTier = hitMarkerPulse.tier;
		f.kill = ( hitMarkerPulse.flags & HITMARKER_KILL ) != 0 && !mistake;
		f.hitExpansion = HitMarkerExpansion( life, hitMarkerPulse.carry );
		f.hitAlpha = tier.alpha * fade * ( mistake ? HITMARKER_MISTAKE_ALPHA : 1.0f );
		f.punch = ( 1.0f - life ) * ( 1.0f - life ) * tierPunch[ hitMarkerPulse.tier ] * ( calm ? 0.3f : 1.0f );
		f.hitMix = fade * tier.alpha * ( cvarSystem->GetCVarBool( "ui_reducedFlashing" ) ? 0.45f : 0.9f );
		// The marks carry the hit when they are docked in the design, so the
		// design keeps the color the player chose for it.  It takes the whole
		// tint where it is the only cue: the marker off, a design whose own
		// pieces are the marks, or the stock recolor asked for by name.
		if ( f.hitMarks && xhStyles[ st.design ].hitDock > 0.0f && !hud_crosshairHitFlash.GetBool() ) {
			f.hitMix *= XH_DOCKED_TINT;
		}
	}
}

/*
================
AnimatedCrosshair_OwnsMarker

Declared ahead of rvHitMarker, which stands aside while this is true.
================
*/
static bool AnimatedCrosshair_OwnsMarker( void ) {
	return xhOwnsMarker && rvAnimatedCrosshair::Enabled();
}

/*
================
rvAnimatedCrosshair::Enabled
================
*/
bool rvAnimatedCrosshair::Enabled( void ) {
	static idCVar *retained = NULL;
	if ( retained == NULL ) {
		retained = cvarSystem->Find( "ui_retained" );
	}
	return hud_crosshairAnimated.GetBool() && retained != NULL && retained->GetBool();
}

/*
================
rvAnimatedCrosshair::Clear
================
*/
void rvAnimatedCrosshair::Clear( void ) {
	memset( &xhState, 0, sizeof( xhState ) );
	xhOwnsMarker = false;
	xhTestShot = 0;
	xhDesignCache.valid = false;
	memset( &xhCockpitState, 0, sizeof( xhCockpitState ) );
	xhTestJolt = 0;
}

/*
================
rvAnimatedCrosshair::ReleaseModuleState
================
*/
void rvAnimatedCrosshair::ReleaseModuleState( void ) {
	Clear();
	xhTest.Clear();
}

/*
================
rvAnimatedCrosshair::CursorColor
================
*/
const char *rvAnimatedCrosshair::CursorColor( const crosshairSignals_t &signals, const char *stockColor ) {
	if ( !Enabled() || XH_LookupDesign( signals ).design == XH_NONE ) {
		return ( stockColor != NULL ) ? stockColor : g_crosshairColor.GetString();
	}
	const idVec4 &color = XH_CrosshairColor();
	return va( "%g %g %g 0", color.x, color.y, color.z );
}

/*
================
rvAnimatedCrosshair::ConsumeToggle
================
*/
bool rvAnimatedCrosshair::ConsumeToggle( void ) {
	const bool enabled = Enabled();
	if ( enabled != xhWasEnabled ) {
		xhWasEnabled = enabled;
		xhToggled = true;
	}
	const bool toggled = xhToggled;
	xhToggled = false;
	return toggled;
}

/*
================
rvAnimatedCrosshair::Draw
================
*/
void rvAnimatedCrosshair::Draw( idUserInterface *cursor, const rvWeapon *weapon, const rvVehicleWeapon *vehicleWeapon ) {
	idTimer totalTimer;
	if ( xhProfile.frames > 0 ) {
		totalTimer.Start();
	}
	xhOwnsMarker = false;
	if ( !Enabled() || cursor == NULL ) {
		if ( xhState.design != XH_NONE ) {
			Clear();
		}
		return;
	}

	crosshairSignals_t signals;
	XH_ReadSignals( weapon, vehicleWeapon, signals );

	const xhDesignCache_t &lookup = XH_LookupDesign( signals );
	const xhDesign_t wanted = lookup.design;
	const idMaterial *material = lookup.material;
	const bool drawable = wanted != XH_NONE && ( material != NULL || XH_IsStrokeDesign( wanted ) );

	// The cursor GUI still decides which cursor is showing: the combat
	// crosshair gives way to the use hand, the talk frame and the rest.
	idStr combat;
	const bool shown = cursor->GetPresentationValue( "crossCombat::visible", combat ) && combat.Icmp( "0" ) != 0;
	// reduced motion fades the design in place; reduced flashing keeps the
	// motion and drops what flashes
	const bool calm = cvarSystem->GetCVarBool( "ui_retainedReducedMotion" );
	const bool steady = calm || cvarSystem->GetCVarBool( "ui_reducedFlashing" );

	XH_Advance( signals, shown && drawable, wanted, material, calm, steady );

	const xhState_t &st = xhState;
	// a cockpit's glass: kept up to date on every frame, drawn or not, so
	// climbing back in boots the pane again
	const bool glass = XH_IsVehicleDesign( st.design ) && xhStyles[ st.design ].cockpit && hud_crosshairCockpit.GetBool();
	const float crosshairSize = (float)idMath::ClampInt( 16, 48, cvarSystem->GetCVarInteger( "g_crosshairSize" ) );
	xhCockpitFrame_t cockpit;
	XH_CockpitFrame( glass, signals, calm, steady, crosshairSize / XH_MASTER, cockpit );
	if ( st.design == XH_NONE ) {
		return;
	}
	// the marker's pulse belongs to the design from here on, assembled or not
	xhOwnsMarker = true;

	xhFrame_t f;
	XH_BuildFrame( f, calm, steady );
	if ( st.deploy <= 0.0f && f.aim <= 0.0f && f.hitAlpha <= 0.0f ) {
		return;
	}

	// one canvas, so its list keeps the storage of the frames before
	static xhCanvas canvas;
	// The glass glows in the cockpit display's green unless the player chose
	// a crosshair color of their own.
	idVec4 tint = XH_CrosshairColor();
	if ( glass && tint.x > 0.99f && tint.y > 0.99f && tint.z > 0.99f ) {
		tint.Set( colorCockpitPhosphor.x, colorCockpitPhosphor.y, colorCockpitPhosphor.z, tint.w );
	}
	canvas.Begin( crosshairSize, tint );

	const xhStyle_t &style = xhStyles[ st.design ];
	if ( glass ) {
		canvas.rake = XH_RAKE;
		const float jolt = cockpit.jolt * f.motion;
		canvas.shift.Set( 1.8f * jolt * XH_Flicker( 7, gameLocal.time ), 0.7f * jolt * XH_Flicker( 9, gameLocal.time ) );
		f.alpha *= cockpit.power * ( 1.0f - 0.3f * cockpit.jolt );
	}
	XH_DrawAimPoint( canvas, f );
	if ( glass ) {
		xhGlass = true;
		for ( xhStrokePass = 0; xhStrokePass < 2; xhStrokePass++ ) {
			XH_DrawCockpitPane( canvas, f, signals, cockpit );
			if ( st.deploy > 0.0f ) {
				canvas.reveal = cockpit.reveal;
				XH_DrawVehicle( canvas, f, st.design, signals );
				canvas.reveal = idMath::INFINITY;
			}
		}
		// the glass's back face shows the design again, faint and a little low;
		// a jolt throws the two apart
		if ( st.deploy > 0.0f ) {
			const idVec2 shift = canvas.shift;
			xhStrokePass = 1;
			xhInkScale = XH_GHOST_ALPHA * ( 1.0f + cockpit.jolt );
			canvas.shift += XH_GHOST_OFFSET * ( 1.0f + 1.5f * cockpit.jolt * f.motion );
			canvas.reveal = cockpit.reveal;
			XH_DrawVehicle( canvas, f, st.design, signals );
			canvas.reveal = idMath::INFINITY;
			canvas.shift = shift;
			xhInkScale = 1.0f;
		}
		xhStrokePass = -1;
		xhGlass = false;
	} else if ( st.deploy > 0.0f && XH_IsVehicleDesign( st.design ) ) {
		for ( xhStrokePass = 0; xhStrokePass < 2; xhStrokePass++ ) {
			XH_DrawVehicle( canvas, f, st.design, signals );
		}
		xhStrokePass = -1;
		if ( !style.ownLock ) {
			XH_DrawLock( canvas, f, style );
		}
	} else if ( st.deploy > 0.0f && XH_IsStrokeDesign( st.design ) ) {
		for ( xhStrokePass = 0; xhStrokePass < 2; xhStrokePass++ ) {
			XH_DrawStrokeWeapon( canvas, f, st.design );
		}
		xhStrokePass = -1;
		XH_DrawGauge( canvas, f, style, signals );
		XH_DrawLock( canvas, f, style );
	} else if ( st.deploy > 0.0f ) {
		switch ( st.design ) {
			case XH_BLASTER:	XH_DrawBlaster( canvas, f ); break;
			case XH_MACHINEGUN:	XH_DrawMachinegun( canvas, f ); break;
			case XH_SHOTGUN:	XH_DrawShotgun( canvas, f ); break;
			case XH_ROCKET:		XH_DrawRocket( canvas, f ); break;
			case XH_RAILGUN:	XH_DrawRailgun( canvas, f ); break;
			case XH_GAUNTLET:	XH_DrawGauntlet( canvas, f ); break;
			case XH_GRENADE:	XH_DrawGrenade( canvas, f, st.material ); break;
			case XH_NAILGUN:	XH_DrawNailgun( canvas, f, st.material ); break;
			case XH_LIGHTNING:	XH_DrawLightning( canvas, f, st.material ); break;
			case XH_CANNON:		XH_DrawCannon( canvas, f, st.material ); break;
			case XH_NAPALM:		XH_DrawNapalm( canvas, f, st.material ); break;
			default:			XH_DrawWhole( canvas, f, st.material ); break;
		}

		XH_DrawGauge( canvas, f, style, signals );
		if ( st.design != XH_NAILGUN ) {
			XH_DrawLock( canvas, f, style );
		}
	}
	XH_DrawHit( canvas, f, style );

	if ( xhProfile.frames <= 0 ) {
		canvas.End();
		return;
	}
	idTimer submitTimer;
	submitTimer.Start();
	canvas.End();
	submitTimer.Stop();
	totalTimer.Stop();
	XH_ProfileFrame( totalTimer.Milliseconds(), submitTimer.Milliseconds(), canvas.Quads() );
}

/*
================
rvAnimatedCrosshair::Test

testCrosshair: holds a design in a state so it can be looked at, tuned and
captured without a weapon in that state.  With no arguments it lets go.
================
*/
void rvAnimatedCrosshair::Test( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		xhTest.Clear();
		xhTestShot = 0;
		gameLocal.Printf( "testCrosshair: released\n"
						  "usage: testCrosshair [design <material>] [raised|rising|fire|reload|empty|zoom 0/1] [clip n] [clipsize n]\n"
						  "       [progress|charge|spin|lock|tank 0..1] [shot <ms>]\n"
						  "       [weapon <freeze_gun|napalm_launcher|spike_gun|gauntlet|stock>]\n"
						  "       [vehicle <walker_mgun|walker_rockets|tank_cannon|tank_mgun|tram_gun|flatbed_gun|speeder_mgun|\n"
						  "                speeder_cannon|turret_chaingun|pulse_cannon|space_missiles>]\n"
						  "       [heat 0..1] [overheat|friendly|range 0/1]\n"
						  "       cockpit glass (hud_crosshairCockpit): [heading <degrees>] [stall 0/1] [boot] [jolt]\n"
						  "       testCrosshair profile [frames]: CPU cost of the drawn frames\n" );
		return;
	}
	if ( !idStr::Icmp( args.Argv( 1 ), "profile" ) ) {
		xhProfile.total.Clear();
		xhProfile.submit.Clear();
		xhProfile.measured = 0;
		xhProfile.quads = 0;
		xhProfile.frames = ( args.Argc() > 2 ) ? idMath::ClampInt( 1, 100000, atoi( args.Argv( 2 ) ) ) : 600;
		gameLocal.Printf( "testCrosshair: profiling the next %d drawn frames\n", xhProfile.frames );
		return;
	}
	for ( int i = 1; i < args.Argc(); i++ ) {
		const char *key = args.Argv( i );
		// the cockpit's glass: power the pane up again, or jolt it as a hit would
		if ( !idStr::Icmp( key, "boot" ) ) {
			xhTestBoot = true;
			continue;
		}
		if ( !idStr::Icmp( key, "jolt" ) ) {
			xhTestJolt = gameLocal.time;
			continue;
		}
		if ( !idStr::Icmp( key, "shot" ) ) {
			const int wait = ( i + 1 < args.Argc() && idStr::IsNumeric( args.Argv( i + 1 ) ) ) ? atoi( args.Argv( ++i ) ) : 100;
			xhTestShot = gameLocal.time + Max( 1, wait );
			continue;
		}
		if ( i + 1 >= args.Argc() ) {
			break;
		}
		xhTest.Set( key, args.Argv( ++i ) );
	}
}
