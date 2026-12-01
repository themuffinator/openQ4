#include "../../Game_local.h"
#include "../../Weapon.h"
#include "../../weapon/WeaponNapalmGun.h"

/*
===============================================================================

	WeaponGoobGun

	The expansion's Goob Gun is openQ4's napalm gun under the name the
	expansion's weapon defs use (weaponclass "WeaponGoobGun"): the same
	five-cylinder launcher with the same states. What sets it apart lives in its
	defs, whose projectiles leave burning goo (impactEntity) and whose damage
	sets targets alight through the FireDOTEntity their damage defs spawn.

===============================================================================
*/

class WeaponGoobGun : public WeaponNapalmGun {
public:
	CLASS_PROTOTYPE( WeaponGoobGun );

	virtual void			GetCrosshairDetail( crosshairSignals_t &signals ) const;
};

CLASS_DECLARATION( WeaponNapalmGun, WeaponGoobGun )
END_CLASS

/*
================
WeaponGoobGun::GetCrosshairDetail

openQ4: see rvWeapon::GetCrosshairSignals.  The crosshair's gear teeth are
the fuel: the clip, as the view model's canisters show it, or without a clip
(multiplayer) the ammunition against what the gun can carry.
================
*/
void WeaponGoobGun::GetCrosshairDetail( crosshairSignals_t &signals ) const {
	const int clipSize = ClipSize();
	const int capacity = ( clipSize > 0 ) ? clipSize : GetMaxAmmo();
	const int left = ( clipSize > 0 ) ? AmmoInClip() : AmmoAvailable();
	signals.tank = ( capacity > 0 ) ? idMath::ClampFloat( 0.0f, 1.0f, (float)left / (float)capacity ) : -1.0f;
}
