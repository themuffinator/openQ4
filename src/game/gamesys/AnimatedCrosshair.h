// Shared SP/MP gameplay presentation. Quake 4 SDK EULA; see src/game/LICENSE.
//
// openQ4 animated crosshair: the weapon's own crosshair design drawn live in
// place of the cursor GUI's still picture.  Each design comes apart into the
// pieces Raven drew it from - arcs, ticks, bars, darts, brackets - and those
// pieces answer the weapon: they assemble as it comes up, kick when it
// fires, close as it charges, wait while it cycles and stand down while it
// reloads.  Hit feedback docks to the design instead of being laid over it.
//
// Vehicles wear crosshairs of their own, drawn from the same strokes: the
// walker's twin-gun rails and rocket pod, the hover tank's artillery sight,
// the speeder bike's chevrons, the turrets' heat rings, the cockpit guns'
// lock box.  Each answers the state its gun has: salvo, recharge, heat, lock,
// a friend under the crosshair, a target out of reach.  A vehicle with a
// cockpit (the walker) projects its design onto the canopy glass: raked
// back, drawn as light on the glass with a faint second reflection, inside
// the pane's corners and under a heading tape; it boots with a scan line as
// the pilot climbs in, jolts with the hits the vehicle takes and dies with
// its electrics.  The aim point itself never leaves the centre.
//
// The Awakening's guns borrow stock pictures in their defs; here they wear
// designs of their own, drawn from strokes as the vehicles' are: the freeze
// gun's ice crystal over its recharging cell, the napalm launcher's segmented
// gear (the patch's napalm crosshair, its chunks become teeth), the core
// cannon's loaded spike between harpoon barbs.  Its gauntlet, whose def names
// the shotgun's picture, gets the gauntlet's design back.
//
// Retained interface only (ui_retained 1): the pieces are windows onto the
// vector reconstructions of the stock crosshairs, which only that renderer
// has.  The stock interface keeps the cursor GUI's picture.

#ifndef __GAME_ANIMATEDCROSSHAIR_H__
#define __GAME_ANIMATEDCROSSHAIR_H__

class rvWeapon;
class rvVehicleWeapon;
class idUserInterface;

/*
===============================================================================

	What the weapon in hand, or the gun of a vehicle, reports on a drawn
	frame.  Presentation only: none of it is saved or sent, and a weapon that
	reports nothing still gets the transitions every design shares.

===============================================================================
*/
struct crosshairSignals_t {
	const char *	design;				// the crosshair material the weapon names
	int				weaponKey;			// identity of the weapon: a change replays the assembly
	bool			raised;				// in hand and able to act, as opposed to switching or hidden
	bool			rising;				// coming up: the design assembles with it, so it is whole when the weapon is ready
	bool			firing;				// trigger held and the weapon answering it
	bool			reloading;
	bool			empty;				// nothing left to fire
	bool			zoomed;
	int				nextAttackTime;		// game time the next shot is allowed; a step forward is a shot
	int				clip;				// rounds loaded, or -1 without a clip
	int				clipSize;
	float			reloadProgress;		// 0..1 where the weapon knows it, or -1
	float			charge;				// 0..1 held charge, or -1 for a weapon that does not charge
	float			spin;				// 0..1 barrel, drum or blade speed
	float			lock;				// 0 nothing, below 1 acquiring, 1 locked
	float			tank;				// 0..1 how full the weapon's own store is (a cell that recharges, fuel canisters), or -1

	// The weapon in hand.  A weapon whose def borrows another weapon's picture
	// (the Awakening's guns do) wears a design of its own, chosen by its def
	// or named outright.  Empty under a custom crosshair: the player's choice
	// is the design on every weapon.
	const char *	weaponClass;		// the weapon's def name
	const char *	weaponDesign;		// its def's "animatedCrosshair": a design named outright, "stock" for its picture, or ""

	// A vehicle's gun.  Each vehicle wears a crosshair of its own, chosen by
	// what the vehicle is and which of its guns this is, or named outright.
	bool			vehicle;
	const char *	vehicleClass;		// the vehicle's classname
	const char *	vehicleAmmo;		// the gun's def_hitscan or def_projectile: one gun of a vehicle from another
	const char *	vehicleDesign;		// a design named outright, "stock" for the gun's own picture, or ""
	float			heat;				// 0..1 barrel heat, or -1 for a gun that does not heat
	bool			overheated;			// venting: it will not fire until it has cooled
	bool			friendly;			// a friend is under the crosshair: hold fire
	bool			outOfRange;			// what is under the crosshair is beyond the gun's reach
	// for a cockpit that projects its crosshair onto the glass
	bool			hasHeading;
	float			heading;			// compass degrees the seat looks, clockwise from north (world +y)
	int				hitTime;			// game time the vehicle last took a hit, 0 never
	bool			stalled;			// the vehicle's electrics are down

					crosshairSignals_t( void ) { Clear(); }
	void			Clear( void ) {
		design = "";
		weaponKey = 0;
		raised = false;
		rising = false;
		firing = false;
		reloading = false;
		empty = false;
		zoomed = false;
		nextAttackTime = 0;
		clip = -1;
		clipSize = 0;
		reloadProgress = -1.0f;
		charge = -1.0f;
		spin = 0.0f;
		lock = 0.0f;
		tank = -1.0f;
		weaponClass = "";
		weaponDesign = "";
		vehicle = false;
		vehicleClass = "";
		vehicleAmmo = "";
		vehicleDesign = "";
		heat = -1.0f;
		overheated = false;
		friendly = false;
		outOfRange = false;
		hasHeading = false;
		heading = 0.0f;
		hitTime = 0;
		stalled = false;
	}
};

class rvAnimatedCrosshair {
public:
	// hud_crosshairAnimated, under the retained interface
	static bool				Enabled( void );

	// map load, respawn: nothing carries over
	static void				Clear( void );

	// game shutdown: drops the testCrosshair overrides, whose pooled strings
	// must not outlive the game on a module that stays mapped
	static void				ReleaseModuleState( void );

	// The color the cursor GUI's combat picture takes.  The animated crosshair
	// draws that picture itself, so the GUI's copy goes transparent while its
	// windows keep deciding when a combat crosshair is the one showing.  A
	// design it does not animate keeps g_crosshairColor.  Looked up from the
	// signals of the weapon in hand or the vehicle's gun, either of which may
	// wear a design of its own in place of its picture.  stockColor is the
	// color the picture takes when it shows; NULL is g_crosshairColor.
	static const char *		CursorColor( const crosshairSignals_t &signals, const char *stockColor = NULL );

	// true once after the option, or the interface it needs, changes
	static bool				ConsumeToggle( void );

	// 2D pass, straight after the cursor GUI's redraw.  One of the two weapons
	// is NULL: on foot the weapon in hand, in a vehicle the gun of the seat.
	static void				Draw( idUserInterface *cursor, const rvWeapon *weapon, const rvVehicleWeapon *vehicleWeapon );

	// forces a state for captures and tuning: testCrosshair
	static void				Test( const idCmdArgs &args );
};

#endif	/* !__GAME_ANIMATEDCROSSHAIR_H__ */
