// RAVEN BEGIN
// bdube: note that this file is no longer merged with Doom3 updates
//
// MERGE_DATE 09/30/2004

#include "../idlib/precompiled.h"
#pragma hdrstop

#include "Game_local.h"
#include "gamesys/HudPrimitives.h"
#include "VRWristDisplay.h"

#include "ai/AI.h"
#include "ai/AI_Manager.h"
#include "Weapon.h"
#include "Projectile.h"
#include "vehicle/Vehicle.h"
#include "client/ClientModel.h"
#include "ai/AAS_tactical.h"
#include "bots/Bot.h"
#include "Healing_Station.h"
#include "ai/AI_Medic.h"

// The image an objective's screenshot names (Game_local.cpp).
idStr Game_RetainedObjectiveShot( const char *shot );

static void ResetOpenQ4TestInput( void );

// RAVEN BEGIN
// nrausch: support for turning the weapon change ui on and off
#ifdef _XENON
#include "../ui/Window.h"

// nrausch: support for direct button input
#include "../sys/xenon/xen_input.h"
#endif
// RAVEN END

idCVar net_predictionErrorDecay( "net_predictionErrorDecay", "112", CVAR_FLOAT | CVAR_GAME | CVAR_NOCHEAT, "time in milliseconds it takes to fade away prediction errors", 0.0f, 200.0f );
idCVar net_showPredictionError( "net_showPredictionError", "-1", CVAR_INTEGER | CVAR_GAME | CVAR_NOCHEAT, "show prediction errors for the given client", -1, MAX_CLIENTS );
idCVar cl_player_outline_enemy( "cl_player_outline_enemy", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "enemy player outline strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_outline_team( "cl_player_outline_team", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "teammate player outline strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_outline_width( "cl_player_outline_width", "2.0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "multiplayer player outline width in screen pixels", 0.5f, 6.0f );
idCVar cl_player_rimlight_enemy( "cl_player_rimlight_enemy", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "enemy player rimlight strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_rimlight_team( "cl_player_rimlight_team", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "teammate player rimlight strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_visibility_enemy_color( "cl_player_visibility_enemy_color", "1 0.12 0.05", CVAR_GAME | CVAR_ARCHIVE, "enemy player outline and rimlight color as RGB floats" );
idCVar cl_player_visibility_team_color( "cl_player_visibility_team_color", "0.1 0.85 0.25", CVAR_GAME | CVAR_ARCHIVE, "teammate player outline and rimlight color as RGB floats" );
idCVar cl_player_brightskin_enemy( "cl_player_brightskin_enemy", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "enemy player brightskin strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_brightskin_team( "cl_player_brightskin_team", "0", CVAR_FLOAT | CVAR_GAME | CVAR_ARCHIVE, "teammate player brightskin strength in multiplayer", 0.0f, 1.0f );
idCVar cl_player_brightskin_enemy_color( "cl_player_brightskin_enemy_color", "1 0.05 0.02", CVAR_GAME | CVAR_ARCHIVE, "enemy player brightskin color as RGB floats" );
idCVar cl_player_brightskin_team_color( "cl_player_brightskin_team_color", "0.05 1 0.22", CVAR_GAME | CVAR_ARCHIVE, "teammate player brightskin color as RGB floats" );
idCVar g_showPlayerVisibilityEffects( "g_showPlayerVisibilityEffects", "0", CVAR_GAME | CVAR_BOOL, "log which players receive the outline / rimlight / brightskin overlays and why the rest do not" );


/*
===============================================================================

	Player control.
	This object handles all player movement and world interaction.

===============================================================================
*/

#ifdef _XENON
bool g_ObjectiveSystemOpen = false;
#endif

// distance between ladder rungs (actually is half that distance, but this sounds better)
const int LADDER_RUNG_DISTANCE = 32;

// amount of health per dose from the health station
const int HEALTH_PER_DOSE = 10;

// time before a weapon dropped to the floor disappears
const int WEAPON_DROP_TIME = 20 * 1000;

// time before a next or prev weapon switch happens
const int	WEAPON_SWITCH_DELAY		= 150;

const float	PLAYER_ITEM_DROP_SPEED	= 100.0f;

// how many units to raise spectator above default view height so it's in the head of someone
const int SPECTATE_RAISE = 25;

// openQ4: the knockback a fresh spawn starts (SpawnToPoint).  Its physics runs it down a
// frame at a time from the spawn's own frame, so a client reads from what is left how many
// frames ago the server placed the player (ReadFromSnapshot).
const int SPAWN_KNOCKBACK_MSEC = 100;
// openQ4: the longest gap in a player's snapshots that still shows a death or a hit it
// hid (idPlayer::ReadFromSnapshot): four snapshots at the default 33 ms
const int FEEDBACK_HITCH_MSEC = 150;
// openQ4: the hit count a player's snapshots carry (idPlayer::WritePlayerStateToSnapshot),
// and the longest pause in reading it across which a moved count still sounds a hit
const int HIT_FEEDBACK_COUNT_BITS = 4;
const int HIT_FEEDBACK_COUNT_MASK = ( 1 << HIT_FEEDBACK_COUNT_BITS ) - 1;
const int HIT_FEEDBACK_RESUME_MSEC = 500;

const int	HEALTH_PULSE		= 1000;			// Regen rate and heal leak rate (for health > 100)
const int	ARMOR_PULSE			= 1000;			// armor ticking down due to being higher than maxarmor

// openQ4: where an Instagib kill leaves the body, well past the gib threshold (health < -20)
const int	INSTAGIB_GIB_HEALTH	= -100;

// Quake 4: The Awakening's powerups
const int	ADRENALINE_HEALTH_BOOST	= 400;		// health Adrenaline lends, taken back over its time
const int	ADRENALINE_HEALTH_FLOOR	= 100;		// Adrenaline ends when the payback reaches this
const int	FC_ARMOR_REGEN_PULSE	= 500;
const int	FC_ARMOR_REGEN_STEP		= 5;
const int	FC_ARMOR_REGEN_OVER_MAX	= 100;		// how far past max armor FC Armor Regen builds
const int	FC_ARMOR_REGEN_WIRE_MAX	= 255;		// the player snapshot carries armor in a byte
const int	AMMO_REGEN_PULSE	= 1000;			// ammo regen in Arena CTF
const int	POWERUP_BLINKS		= 5;			// Number of times the powerup wear off sound plays
const int	POWERUP_BLINK_TIME	= 1000;			// Time between powerup wear off sounds
const float MIN_BOB_SPEED		= 5.0f;			// minimum speed to bob and play run/walk animations at
const int	MAX_RESPAWN_TIME	= 10000;
const int	RAGDOLL_DEATH_TIME	= 3000;
#ifdef _XENON
	const int	RAGDOLL_DEATH_TIME_XEN_SP	= 1000;
	const int	MAX_RESPAWN_TIME_XEN_SP	= 3000;
#endif
const int	CORPSE_SINK_TIME_MS	= 1500;
const float	CORPSE_SINK_DISTANCE = 16.0f;
const int	STEPUP_TIME			= 200;
const int	MAX_INVENTORY_ITEMS = 20;

const int	ARENA_POWERUP_MASK = ( 1 << POWERUP_AMMOREGEN ) | ( 1 << POWERUP_GUARD ) | ( 1 << POWERUP_DOUBLER ) | ( 1 << POWERUP_SCOUT );

static int Player_GetCorpseRemoveDelayMS( void ) {
	const float overrideDelay = gameLocal.IsMultiplayerMode() ? g_corpseRemoveDelayMP.GetFloat() : g_corpseRemoveDelaySP.GetFloat();

	if ( overrideDelay < 0.0f ) {
		return -1;
	}
	if ( overrideDelay > 0.0f ) {
		return SEC2MS( overrideDelay );
	}

	// Corpse Time's default (0): twice the stock one second before the death skin starts.
	return 2000;
}

static int Player_GetCorpseSinkMode( void ) {
	return idMath::ClampInt( 0, 2, g_corpseSink.GetInteger() );
}

static bool Player_UseCorpseSink( void ) {
	return Player_GetCorpseSinkMode() != 0;
}

static bool Player_UseCorpseSinkNoRagdoll( void ) {
	return Player_GetCorpseSinkMode() >= 2;
}

/*
================
Player_ServerVisibilityLimit

openQ4 (MP-15): the strongest brightskin, rimlight or outline the server lets a
player put on another player. Read from the server info, so every client of a
server draws under the same limit.
================
*/
static float Player_ServerVisibilityLimit( void ) {
	if ( !gameLocal.isMultiplayer ) {
		return 1.0f;
	}
	return idMath::ClampFloat( 0.0f, 1.0f, gameLocal.serverInfo.GetFloat( "si_maxBrightskin", "1" ) );
}

static float Player_ClampedVisibilityCVar( const idCVar &cvar ) {
	return idMath::ClampFloat( 0.0f, 1.0f, cvar.GetFloat() );
}

// Identifies the answer the overlay decision reached, so a steady state prints one
// line instead of one per frame. An id rather than the message text, because the
// applied case varies along several axes and enumerating a literal per combination
// stopped scaling the moment spectating and through-world joined the set.
enum playerVisibilityReason_t {
	PVR_NONE = 0,
	PVR_NOT_MULTIPLAYER,
	PVR_HIDDEN,
	PVR_SPECTATING,
	PVR_DEAD,
	PVR_NO_VIEWER,
	PVR_IS_VIEWER,
	PVR_VIEWER_DEAD,
	PVR_OTHER_INSTANCE,
	PVR_NO_STRENGTH,
	PVR_APPLIED,

	PVR_APPLIED_TEAM_COLOR	= 1 << 8,
	PVR_APPLIED_SPECTATING	= 1 << 9,
	PVR_APPLIED_HEAD		= 1 << 10,
	PVR_APPLIED_WEAPON		= 1 << 11,
	PVR_APPLIED_THROUGH		= 1 << 12
};

/*
================
Player_ReportVisibilityEffects

Says what happened to one player's overlays, once per change of answer. The last
answer is forgotten while the diagnostic is off - otherwise turning it on to ask
why a player has no overlay is met with silence, because that same answer was
already printed the last time it was on.
================
*/
static void Player_ReportVisibilityEffects( const int clientNum, const int reasonId, const char *reason ) {
	static int lastReason[MAX_CLIENTS] = { PVR_NONE };

	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return;
	}
	if ( !g_showPlayerVisibilityEffects.GetBool() ) {
		lastReason[clientNum] = PVR_NONE;
		return;
	}
	if ( reasonId == lastReason[clientNum] ) {
		return;
	}
	lastReason[clientNum] = reasonId;

	const char *name = gameLocal.userInfo[clientNum].GetString( "ui_name" );
	gameLocal.Printf( "player visibility: client %d '%s'%s %s\n",
		clientNum,
		( name != NULL && name[0] != '\0' ) ? name : "?",
		botManager.IsBot( clientNum ) ? " (bot)" : "",
		reason );
}

/*
================
Player_VisibilityReference

The player whose side the overlays are judged from.

A live viewer is its own reference. A spectator following someone borrows that
player's side, which is what makes team colours mean the same thing to the
spectator as to the player being followed. Free flight has no side at all, and
that is a state the colour choice has to answer for rather than a reason to skip:
a free spectator is exactly who most needs to see everyone.
================
*/
static idPlayer *Player_VisibilityReference( idPlayer *localViewer, bool &spectatorView ) {
	// A participant in a spectator camera (eliminated, benched) keeps its own
	// side's view: only someone who chose to watch sees everyone.
	spectatorView = localViewer->spectating && localViewer->wantSpectate;
	if ( !spectatorView ) {
		return localViewer;
	}

	if ( localViewer->spectator >= 0 && localViewer->spectator != localViewer->entityNumber ) {
		idPlayer *followed = gameLocal.GetClientByNum( localViewer->spectator );
		if ( followed != NULL && !followed->spectating ) {
			return followed;
		}
	}

	return NULL;
}

/*
================
Player_VisibilityUsesTeamColor

Which of the two visibility colours a player takes.

With a reference player it is the ordinary question - ally or opponent. Free
flight has no side, so in a team game the two colours become the two teams, keyed
on the team index so the assignment holds for a whole match instead of shifting
with whoever happens to be on screen. Outside a team game there are no sides and
everyone reads as an opponent, which is the same single colour a player sees.
================
*/
static bool Player_VisibilityUsesTeamColor( const idPlayer *reference, const idPlayer *subject ) {
	if ( !gameLocal.IsTeamGame() ) {
		return false;
	}
	if ( reference != NULL ) {
		return reference->team == subject->team;
	}

	return subject->team == TEAM_MARINE;
}

/*
================
Player_VisibilityStrength

A spectator is watching the whole match, so what it sees must not depend on which
of a player's two side-specific cvars happens to be set: either one being above
zero shows everybody. A live viewer keeps the exact cvar for the side it is
looking at.
================
*/
static float Player_VisibilityStrength( const bool spectatorView, const bool teamColor,
		const idCVar &teamCVar, const idCVar &enemyCVar ) {
	const float teamValue = Player_ClampedVisibilityCVar( teamCVar );
	const float enemyValue = Player_ClampedVisibilityCVar( enemyCVar );

	if ( spectatorView ) {
		return Max( teamValue, enemyValue );
	}

	// openQ4 (MP-15): a server may cap how strongly its players mark each other
	// (si_maxBrightskin). Someone watching is not playing and keeps their own setting.
	return Min( teamColor ? teamValue : enemyValue, Player_ServerVisibilityLimit() );
}

static bool Player_ParseVisibilityColor( const char *text, idVec3 &color ) {
	if ( text == NULL || text[0] == '\0' ) {
		return false;
	}

	float values[3];
	const char *scan = text;
	for ( int i = 0; i < 3; i++ ) {
		while ( *scan == ' ' || *scan == '\t' || *scan == ',' ) {
			scan++;
		}
		if ( *scan == '\0' ) {
			return false;
		}

		char *end = NULL;
		values[i] = static_cast<float>( strtod( scan, &end ) );
		if ( end == scan ) {
			return false;
		}
		scan = end;
	}

	color.Set(
		idMath::ClampFloat( 0.0f, 1.0f, values[0] ),
		idMath::ClampFloat( 0.0f, 1.0f, values[1] ),
		idMath::ClampFloat( 0.0f, 1.0f, values[2] ) );
	return true;
}

static idVec4 Player_VisibilityColor( const bool teammate, const float alpha ) {
	idVec3 color;
	color.Set( teammate ? 0.1f : 1.0f, teammate ? 0.85f : 0.12f, teammate ? 0.25f : 0.05f );
	Player_ParseVisibilityColor( teammate ? cl_player_visibility_team_color.GetString() : cl_player_visibility_enemy_color.GetString(), color );

	idVec4 result;
	result.Set( color.x, color.y, color.z, idMath::ClampFloat( 0.0f, 1.0f, alpha ) );
	return result;
}

static idVec4 Player_BrightSkinColor( const bool teammate, const float alpha ) {
	idVec3 color;
	color.Set( teammate ? 0.05f : 1.0f, teammate ? 1.0f : 0.05f, teammate ? 0.22f : 0.02f );
	Player_ParseVisibilityColor( teammate ? cl_player_brightskin_team_color.GetString() : cl_player_brightskin_enemy_color.GetString(), color );

	idVec4 result;
	result.Set( color.x, color.y, color.z, idMath::ClampFloat( 0.0f, 1.0f, alpha ) );
	return result;
}

static const char *Player_ForcedModelCVarString( const idCVar &cvar ) {
	const char *model = cvar.GetString();
	if ( model == NULL || model[0] == '\0' || idStr::Icmp( model, "_disabled" ) == 0 ) {
		return "";
	}
	// openQ4 (MP-15): a server may ask that every player is drawn as they chose to be
	if ( gameLocal.isMultiplayer && !gameLocal.serverInfo.GetBool( "si_forcedModels", "1" ) ) {
		return "";
	}

	return model;
}

static void Player_ClearVisibilityEffects( renderEntity_t *renderEnt ) {
	if ( renderEnt == NULL ) {
		return;
	}

	renderEnt->outlineColor.Zero();
	renderEnt->rimlightColor.Zero();
	renderEnt->brightSkinColor.Zero();
	renderEnt->outlineWidth = 0.0f;
	renderEnt->outlineFlags = 0;
}

static void Player_SetVisibilityEffects( renderEntity_t *renderEnt, const idVec4 &outlineColor, const float outlineWidth, const int outlineFlags, const idVec4 &rimlightColor, const idVec4 &brightSkinColor ) {
	if ( renderEnt == NULL ) {
		return;
	}

	renderEnt->outlineColor = outlineColor;
	renderEnt->rimlightColor = rimlightColor;
	renderEnt->brightSkinColor = brightSkinColor;
	renderEnt->outlineWidth = outlineWidth;
	renderEnt->outlineFlags = outlineFlags;
}

//const idEventDef EV_Player_HideDatabaseEntry ( "<hidedatabaseentry>", NULL );
const idEventDef EV_Player_ZoomIn ( "<zoomin>" );
const idEventDef EV_Player_ZoomOut ( "<zoomout>" );

const idEventDef EV_Player_GetButtons( "getButtons", NULL, 'd' );
const idEventDef EV_Player_GetMove( "getMove", NULL, 'v' );
const idEventDef EV_Player_GetViewAngles( "getViewAngles", NULL, 'v' );
const idEventDef EV_Player_SetViewAngles( "setViewAngles", "v" );
const idEventDef EV_Player_StopFxFov( "stopFxFov" );
const idEventDef EV_Player_EnableWeapon( "enableWeapon" );
const idEventDef EV_Player_DisableWeapon( "disableWeapon" );
const idEventDef EV_Player_GetCurrentWeapon( "getCurrentWeapon", NULL, 's' );
const idEventDef EV_Player_GetPreviousWeapon( "getPreviousWeapon", NULL, 's' );
const idEventDef EV_Player_SelectWeapon( "selectWeapon", "s" );
const idEventDef EV_Player_GetWeaponEntity( "getWeaponEntity", NULL, 'e' );
const idEventDef EV_Player_ExitTeleporter( "exitTeleporter" );
const idEventDef EV_Player_HideTip( "hideTip" );
const idEventDef EV_Player_LevelTrigger( "levelTrigger" );
const idEventDef EV_SpectatorTouch( "spectatorTouch", "et" );
const idEventDef EV_Player_GetViewPos("getViewPos", NULL, 'v');
const idEventDef EV_Player_FinishHearingLoss ( "<finishHearingLoss>", "f" );
const idEventDef EV_Player_GetAmmoData( "getAmmoData", "s", 'v');
const idEventDef EV_Player_RefillAmmo( "refillAmmo" );
const idEventDef EV_Player_SetExtraProjPassEntity( "setExtraProjPassEntity", "E" );
const idEventDef EV_Player_SetArmor( "setArmor", "f" );
const idEventDef EV_Player_DamageEffect( "damageEffect", "sE" );
const idEventDef EV_Player_AllowFallDamage( "allowFallDamage", "d" );

// mekberg: allow enabling/disabling of objectives
const idEventDef EV_Player_EnableObjectives( "enableObjectives" );
const idEventDef EV_Player_DisableObjectives( "disableObjectives" );

// mekberg: don't suppress showing of new objectives anymore
const idEventDef EV_Player_AllowNewObjectives( "<allownewobjectives>" );

// RAVEN END

static float Player_CalcAspectAgnosticZoomFov( float zoomFov ) {
	// Weapon zoom defs are authored against the 4:3 gameplay FOV baseline.
	// Convert to the active aspect so scoped horizontal magnification stays consistent.
	const float clampedZoomFov = idMath::ClampFloat( 1.0f, 179.0f, zoomFov );
	const float referenceAspect = 4.0f / 3.0f;
	const float currentAspect = idMath::ClampFloat( 0.1f, 10.0f, gameLocal.GetScreenAspectRatio() );

	if ( idMath::Fabs( currentAspect - referenceAspect ) < 0.001f ) {
		return clampedZoomFov;
	}

	const float halfZoomFov = DEG2RAD( clampedZoomFov * 0.5f );
	const float aspectScale = referenceAspect / currentAspect;
	const float adjustedHalfFov = idMath::ATan( idMath::Tan( halfZoomFov ) * aspectScale );

	return idMath::ClampFloat( 1.0f, 179.0f, RAD2DEG( adjustedHalfFov ) * 2.0f );
}

static float Player_CalcZoomFraction( float currentFov, float defaultFov, float zoomFov ) {
	const float zoomDelta = defaultFov - zoomFov;
	if ( idMath::Fabs( zoomDelta ) <= idMath::FLOAT_EPSILON ) {
		return 1.0f;
	}

	return idMath::ClampFloat( 0.0f, 1.0f, ( currentFov - zoomFov ) / zoomDelta );
}

CLASS_DECLARATION( idActor, idPlayer )
//	EVENT( EV_Player_HideDatabaseEntry,		idPlayer::Event_HideDatabaseEntry )
	EVENT( EV_Player_ZoomIn,				idPlayer::Event_ZoomIn )
	EVENT( EV_Player_ZoomOut,				idPlayer::Event_ZoomOut )
	EVENT( EV_Player_GetButtons,			idPlayer::Event_GetButtons )
	EVENT( EV_Player_GetMove,				idPlayer::Event_GetMove )
	EVENT( EV_Player_GetViewAngles,			idPlayer::Event_GetViewAngles )
	EVENT( EV_Player_SetViewAngles,			idPlayer::Event_SetViewAngles )
	EVENT( EV_Player_StopFxFov,				idPlayer::Event_StopFxFov )
	EVENT( EV_Player_EnableWeapon,			idPlayer::Event_EnableWeapon )
	EVENT( EV_Player_DisableWeapon,			idPlayer::Event_DisableWeapon )
	EVENT( EV_Player_GetCurrentWeapon,		idPlayer::Event_GetCurrentWeapon )
	EVENT( EV_Player_GetPreviousWeapon,		idPlayer::Event_GetPreviousWeapon )
	EVENT( EV_Player_SelectWeapon,			idPlayer::Event_SelectWeapon )
	EVENT( EV_Player_GetWeaponEntity,		idPlayer::Event_GetWeaponEntity )
	EVENT( EV_Player_ExitTeleporter,		idPlayer::Event_ExitTeleporter )
	EVENT( EV_Player_HideTip,				idPlayer::Event_HideTip )
	EVENT( EV_Player_LevelTrigger,			idPlayer::Event_LevelTrigger )
	EVENT( EV_Player_GetViewPos,			idPlayer::Event_GetViewPos )
	EVENT( EV_Player_FinishHearingLoss,		idPlayer::Event_FinishHearingLoss )
	EVENT( EV_Player_GetAmmoData,			idPlayer::Event_GetAmmoData )
	EVENT( EV_Player_RefillAmmo,			idPlayer::Event_RefillAmmo )
	EVENT( EV_Player_AllowFallDamage,		idPlayer::Event_AllowFallDamage )


// mekberg: allow enabling/disabling of objectives
	EVENT ( EV_Player_EnableObjectives,		idPlayer::Event_EnableObjectives )
	EVENT ( EV_Player_DisableObjectives,	idPlayer::Event_DisableObjectives )

// mekberg: don't suppress showing of new objectives anymore
	EVENT ( EV_Player_AllowNewObjectives,	idPlayer::Event_AllowNewObjectives )
// RAVEN END
	
	EVENT( AI_EnableTarget,					idPlayer::Event_EnableTarget )
	EVENT( AI_DisableTarget,				idPlayer::Event_DisableTarget )

	EVENT( EV_ApplyImpulse,					idPlayer::Event_ApplyImpulse )

// RAVEN BEGIN
// mekberg: sethealth on player.
	EVENT( AI_SetHealth,					idPlayer::Event_SetHealth )
//MCG: setArmor
	EVENT( EV_Player_SetArmor,				idPlayer::Event_SetArmor )
// RAVEN END;
	EVENT( EV_Player_SetExtraProjPassEntity,idPlayer::Event_SetExtraProjPassEntity )
//MCG: direct damage
	EVENT( EV_Player_DamageEffect,			idPlayer::Event_DamageEffect )
END_CLASS

// RAVEN BEGIN
// asalmon: Xenon weapon combo system
#ifdef _XENON
nextWeaponCombo_t weaponComboChart[12] = {
	// up, down, left, right
	{1,3,2,4},	 // 0: empty slot (select none)
	{10,0,1,1},
	{2,2,5,0},
	{0,7,3,3},
	{4,4,0,9},
	{5,5,6,2},
	{6,6,6,5},
	{3,7,7,7},
	{8,8,9,8},
	{9,9,4,8},
	{10,1,10,10},
	{0,0,0,0} 
};
#endif
// RAVEN END

#include "gamesys/WeaponWheelLegacy.inl"
#include "gamesys/WeaponWheel.inl"
#include "QuickChat.inl"
#include "gamesys/RetainedStatusBar.inl"

const idVec4 marineHitscanTint( 0.69f, 1.0f, 0.4f, 1.0f );
const idVec4 stroggHitscanTint( 1.0f, 0.5f, 0.0f, 1.0f );
const idVec4 defaultHitscanTint( 0.4f, 1.0f, 0.4f, 1.0f );

/*
==============
idInventory::Clear
==============
*/
void idInventory::Clear( void ) {
	maxHealth			= 0;
	weapons				= 0;
	carryOverWeapons	= 0;
	powerups			= 0;
	armor				= 0;
	armorTier			= 0;
	maxarmor			= 0;
	secretAreasDiscovered = 0;

	memset( ammo, 0, sizeof( ammo ) );

	ClearPowerUps();

	memset( weaponMods, 0, sizeof(weaponMods) );

	// set to -1 so that the gun knows to have a full clip the first time we get it and at the start of the level
	memset( clip, -1, sizeof( clip ) );
	
	items.DeleteContents( true );
	pdas.Clear();
	videos.Clear();

	levelTriggers.Clear();

	nextItemPickup = 0;
	nextItemNum = 1;
	onePickupTime = 0;
	objectiveNames.Clear();
	completedObjectives.Clear();

 	ammoPredictTime = 0;
 	lastGiveTime = 0;

	memset(	ammoRegenStep, -1, sizeof( int ) * MAX_WEAPONS );
	memset( ammoIndices, -1, sizeof( int ) * MAX_WEAPONS );
	memset( startingAmmo, -1, sizeof( int ) * MAX_WEAPONS );
	memset( ammoRegenTime, -1, sizeof( int ) * MAX_WEAPONS );
}

/*
==============
idInventory::GivePowerUp
==============
*/
void idInventory::GivePowerUp( idPlayer *player, int powerup, int msec ) {
	powerups |= 1 << powerup;
	powerupEndTime[ powerup ] = msec == -1 ? -1 : (gameLocal.time + msec);
}

/*
==============
idInventory::ClearPowerUps
==============
*/
void idInventory::ClearPowerUps( void ) {
	int i;
	for ( i = 0; i < POWERUP_MAX; i++ ) {
		powerupEndTime[ i ] = 0;
	}
	powerups = 0;
}

void idInventory::ShiftMatchTime( int deltaMsec ) {
	if ( deltaMsec <= 0 ) {
		return;
	}
	const int maxInt = 0x7fffffff;
#define SHIFT_INVENTORY_TIME( value ) \
	do { if ( ( value ) > 0 ) { ( value ) = ( value ) > maxInt - deltaMsec ? maxInt : ( value ) + deltaMsec; } } while ( 0 )
	for ( int index = 0; index < POWERUP_MAX; ++index ) {
		SHIFT_INVENTORY_TIME( powerupEndTime[ index ] );
	}
	for ( int index = 0; index < MAX_WEAPONS; ++index ) {
		SHIFT_INVENTORY_TIME( ammoRegenTime[ index ] );
	}
	SHIFT_INVENTORY_TIME( ammoPredictTime );
	SHIFT_INVENTORY_TIME( lastGiveTime );
	SHIFT_INVENTORY_TIME( nextItemPickup );
	SHIFT_INVENTORY_TIME( onePickupTime );
#undef SHIFT_INVENTORY_TIME
}

/*
==============
idInventory::GetPersistantData
==============
*/
void idInventory::GetPersistantData( idDict &dict ) {
	int		i;
	int		num;
	idDict	*item;
	idStr	key;
	const idKeyValue *kv;
	const char *name;

	// armor
	dict.SetInt( "armor", armor );

	// ammo
	for( i = 0; i < MAX_AMMOTYPES; i++ ) {
		name = rvWeapon::GetAmmoNameForIndex( i );
		if ( name ) {
			dict.SetInt( name, ammo[ i ] );
		}
	}

	// items
	num = 0;
	for( i = 0; i < items.Num(); i++ ) {
		item = items[ i ];

		// copy all keys with "inv_"
		kv = item->MatchPrefix( "inv_" );
		if ( kv ) {
			while( kv ) {
				sprintf( key, "item_%i %s", num, kv->GetKey().c_str() );
				dict.Set( key, kv->GetValue() );
				kv = item->MatchPrefix( "inv_", kv );
			}
			num++;
		}
	}
	dict.SetInt( "items", num );

	// weapons
	dict.SetInt( "weapon_bits", weapons );

	// weapon mods
	for ( i = 0; i < MAX_WEAPONS; i++ ) {
		dict.SetInt( va( "weapon_mods_%i", i ), weaponMods[ i ] );
	}

	dict.SetInt( "levelTriggers", levelTriggers.Num() );
	for ( i = 0; i < levelTriggers.Num(); i++ ) {
		sprintf( key, "levelTrigger_Level_%i", i );
		dict.Set( key, levelTriggers[i].levelName );
		sprintf( key, "levelTrigger_Trigger_%i", i );
		dict.Set( key, levelTriggers[i].triggerName );
	}
}

/*
==============
idInventory::RestoreInventory
==============
*/
void idInventory::RestoreInventory( idPlayer *owner, const idDict &dict ) {
	int			i;
	int			num;
	idDict		*item;
	idStr		key;
	idStr		itemname;
	const idKeyValue *kv;
	const char	*name;

	//We might not need to clear it out.
	//Clear();

	// health/armor
	maxHealth		= dict.GetInt( "maxhealth", "100" );
	armor			= dict.GetInt( "armor", "50" );
	armorTier		= 0;
	maxarmor		= dict.GetInt( "maxarmor", "100" );

	// ammo
	for( i = 0; i < MAX_AMMOTYPES; i++ ) {
		name = rvWeapon::GetAmmoNameForIndex ( i );
		if ( name ) {
			ammo[ i ] = dict.GetInt( name );
		}
	}

	// items
	num = dict.GetInt( "items" );
	items.SetNum( num );
	for( i = 0; i < num; i++ ) {
		item = new idDict();
		items[ i ] = item;
		sprintf( itemname, "item_%i ", i );
		kv = dict.MatchPrefix( itemname );
		while( kv ) {
			key = kv->GetKey();
			key.Strip( itemname );
			item->Set( key, kv->GetValue() );
			kv = dict.MatchPrefix( itemname, kv );
		}
	}

	// weapons are stored as a number for persistant data, but as strings in the entityDef
	weapons	= dict.GetInt( "weapon_bits", "0" );

// RAVEN BEGIN
// mekberg: removed nightmare weapon check.
	Give( owner, dict, "weapon", dict.GetString( "weapon" ), NULL, false );
// RAVEN END

	// weapon mods
	for ( i = 0; i < MAX_WEAPONS; i++ ) {
		weaponMods[ i ] = dict.GetInt( va( "weapon_mods_%i", i ) );
	}
	// forcefully invalidate the weapon
	owner->GiveWeaponMods( 0 );

	num = dict.GetInt( "levelTriggers" );
	for ( i = 0; i < num; i++ ) {
		sprintf( itemname, "levelTrigger_Level_%i", i );
		idLevelTriggerInfo lti;
		lti.levelName = dict.GetString( itemname );
		sprintf( itemname, "levelTrigger_Trigger_%i", i );
		lti.triggerName = dict.GetString( itemname );
		levelTriggers.Append( lti );
	}

}

/*
==============
idInventory::Save
==============
*/
void idInventory::Save( idSaveGame *savefile ) const {
	int i;

	savefile->WriteInt( maxHealth );
	savefile->WriteInt( weapons );
	savefile->WriteInt( powerups );
	savefile->WriteInt( armor );
	savefile->WriteInt( maxarmor );

	for( i = 0; i < MAX_AMMO; i++ ) {
		savefile->WriteInt( ammo[ i ] );
	}

	for( i = 0; i < MAX_WEAPONS; i++ ) {
		savefile->WriteInt( clip[ i ] );
		savefile->WriteInt( weaponMods[i] );
	}

	for( i = 0; i < POWERUP_SAVED_COUNT; i++ ) {
		savefile->WriteInt( powerupEndTime[ i ] );
	}

	savefile->WriteInt( ammoPredictTime );
 	savefile->WriteInt( lastGiveTime );

	// Save Items
	savefile->WriteInt( items.Num() );
	for( i = 0; i < items.Num(); i++ ) {
		savefile->WriteDict( items[ i ] );
	}

	// TOSAVE: idStrList				pdas;
	// TOSAVE: idStrList				pdaSecurity;
	// TOSAVE: idStrList				videos;

	// Save level triggers
	savefile->WriteInt( levelTriggers.Num() );
	for ( i = 0; i < levelTriggers.Num(); i++ ) {
		savefile->WriteString( levelTriggers[i].levelName );
		savefile->WriteString( levelTriggers[i].triggerName );
	}

	savefile->WriteInt( nextItemPickup );
	savefile->WriteInt( nextItemNum );
	savefile->WriteInt( onePickupTime );

	// Save pick up item names
	savefile->WriteInt( pickupItemNames.Num() );
	for( i = 0; i < pickupItemNames.Num(); i++ ) {
		savefile->WriteString( pickupItemNames[ i ].name );
		savefile->WriteString( pickupItemNames[ i ].icon );
	}

	// Save objectives
	savefile->WriteInt( objectiveNames.Num() );
	for( i = 0; i < objectiveNames.Num(); i++ ) {
		savefile->WriteString( objectiveNames[i].screenshot );
		savefile->WriteString( objectiveNames[i].text );
		savefile->WriteString( objectiveNames[i].title );
	}
/*
	// Save database
	savefile->WriteInt ( database.Num() );
	for ( i = 0; i < database.Num(); i ++ ) {
		savefile->WriteString ( database[i].title );
		savefile->WriteString ( database[i].text );
		savefile->WriteString ( database[i].image );
		savefile->WriteString ( database[i].filter );
	}
*/
	savefile->WriteInt( secretAreasDiscovered );

	savefile->WriteSyncId();
}

/*
==============
idInventory::Restore
==============
*/
void idInventory::Restore( idRestoreGame *savefile ) {
	int i, num;

	savefile->ReadInt( maxHealth );
	savefile->ReadInt( weapons );
	savefile->ReadInt( powerups );
	savefile->ReadInt( armor );
	savefile->ReadInt( maxarmor );

	for( i = 0; i < MAX_AMMO; i++ ) {
		savefile->ReadInt( ammo[ i ] );
	}

	for( i = 0; i < MAX_WEAPONS; i++ ) {
		savefile->ReadInt( clip[ i ] );
		savefile->ReadInt( weaponMods[i] );
	}

	for( i = 0; i < POWERUP_SAVED_COUNT; i++ ) {
		savefile->ReadInt( powerupEndTime[ i ] );
	}
	for( ; i < POWERUP_MAX; i++ ) {
		powerupEndTime[ i ] = 0;
	}

	savefile->ReadInt( ammoPredictTime );
 	savefile->ReadInt( lastGiveTime );

	// Load Items
	savefile->ReadInt( num );
	if ( num < 0 || num > MAX_SAVEGAME_INVENTORY_ITEMS ) {
		savefile->Error( "idInventory::Restore: invalid item count %d", num );
	}
	for( i = 0; i < num; i++ ) {
		std::unique_ptr<idDict> itemdict( new idDict );

		savefile->ReadDict( itemdict.get() );
		items.Append( itemdict.get() );
		itemdict.release();
	}

	// TORESTORE: idStrList				pdas;
	// TORESTORE: idStrList				pdaSecurity;
	// TORESTORE: idStrList				videos;

	// Load level triggers
	savefile->ReadInt( num );
	if ( num < 0 || num > MAX_SAVEGAME_LEVEL_TRIGGERS ) {
		savefile->Error( "idInventory::Restore: invalid level trigger count %d", num );
	}
	for ( i = 0; i < num; i++ ) {
		idLevelTriggerInfo lti;
		savefile->ReadString( lti.levelName );
		savefile->ReadString( lti.triggerName );
		levelTriggers.Append( lti );
	}

	savefile->ReadInt( nextItemPickup );
	savefile->ReadInt( nextItemNum );
	savefile->ReadInt( onePickupTime );
	
	// Load pickup items
	savefile->ReadInt( num );
	if ( num < 0 || num > MAX_SAVEGAME_PICKUP_ITEMS ) {
		savefile->Error( "idInventory::Restore: invalid pickup item count %d", num );
	}
	for ( i = 0; i < num; i++ ) {
		idItemInfo itemInfo;
		savefile->ReadString( itemInfo.name );
		savefile->ReadString( itemInfo.icon );
		pickupItemNames.Append( itemInfo );
	}

	// Load objectives
	savefile->ReadInt( num );
	if ( num < 0 || num > MAX_SAVEGAME_OBJECTIVES ) {
		savefile->Error( "idInventory::Restore: invalid objective count %d", num );
	}
	for( i = 0; i < num; i++ ) {
		idObjectiveInfo obj;
		savefile->ReadString( obj.screenshot );
		savefile->ReadString( obj.text );
		savefile->ReadString( obj.title );
		objectiveNames.Append( obj );
	}
/*
	// Load database
	savefile->ReadInt ( num );
	for ( i = 0; i < num; i++ ) {
		rvDatabaseEntry entry;
		savefile->ReadString ( entry.title );
		savefile->ReadString ( entry.text );
		savefile->ReadString ( entry.image );
		savefile->ReadString ( entry.filter );
		database.Append ( entry );
	}
*/
	savefile->ReadInt( secretAreasDiscovered );

	savefile->ReadSyncId( "idInventory::Restore" );
}

/*
==============
idInventory::AmmoIndexForAmmoClass
==============
*/
int idInventory::AmmoIndexForAmmoClass( const char *ammo_classname ) const {
	return rvWeapon::GetAmmoIndexForName( ammo_classname );
}

/*
==============
idInventory::MaxAmmoForAmmoClass
==============
*/
int idInventory::MaxAmmoForAmmoClass( idPlayer *owner, const char *ammo_classname ) const {
	return owner->spawnArgs.GetInt( va( "max_%s", ammo_classname ), "0" );
}

/*
==============
idInventory::AmmoIndexForWeaponClass
==============
*/
int idInventory::AmmoIndexForWeaponClass( const char *weapon_classname, int *ammoRequired ) {
	const idDeclEntityDef *decl = gameLocal.FindEntityDef( weapon_classname, false );
	if ( !decl ) {
		gameLocal.Error( "Unknown weapon in decl '%s'", weapon_classname );
	}
	if ( ammoRequired ) {
		*ammoRequired = decl->dict.GetInt( "ammoRequired" );
	}
	return AmmoIndexForAmmoClass( decl->dict.GetString( "ammoType" ) );
}

/*
==============
idInventory::AmmoClassForWeaponClass
==============
*/
const char * idInventory::AmmoClassForWeaponClass( const char *weapon_classname ) {
	const idDeclEntityDef *decl = gameLocal.FindEntityDef( weapon_classname, false );
	if ( !decl ) {
		gameLocal.Error( "Unknown weapon in decl '%s'", weapon_classname );
	}

	return decl->dict.GetString( "ammoType" );
}

// RAVEN BEGIN
// mekberg: if the player can pick up ammo at this time
/*
==============
idInventory::DetermineAmmoAvailability
==============
*/
bool idInventory::DetermineAmmoAvailability( idPlayer* owner, const char *ammoName, int ammoIndex, int ammoAmount, int ammoMax ) {
	const idDeclEntityDef *weaponDecl = NULL;
	const idDict*	weaponDict	= NULL;
	const char*		mod			= NULL;
	const idDict*	modDict		= NULL;
	int				weaponIndex	= -1;
	int				clipSize	= 0;	
	int				modClipSize	= 0;	
	int				difference	= 0;
	idStr			realAmmoName( ammoName );

	// Early out
	if ( ammo[ ammoIndex ] == ammoMax ) {
		return false;
	}

	// Make sure the clip info is updated.
	// openQ4: there is no current weapon while a pickup is forcing a switch -
	// GiveWeaponMod sets it to -1 for the weapon in hand - and this then wrote
	// clip[-1], the last slot of the ammo table before it.
	const int clipWeapon = owner->GetCurrentWeapon( );
	if ( owner->weapon && clipWeapon >= 0 && clipWeapon < MAX_WEAPONS ) {
		clip[ clipWeapon ] = owner->weapon->AmmoInClip( );
	}

	 if ( !idStr::Icmpn( ammoName, "start_ammo_", 11 ) ) {
		realAmmoName.StripLeading( "start_" );
	}
	
	// Find the entityDef for the weapon that uses this ammo.
	for ( int i = 0; i < MAX_WEAPONS; i++ ) {

		if ( ! ( weapons & ( 1 << i ) ) ) {
			continue;
		}

		weaponDecl = owner->GetWeaponDef( i );

		if ( !weaponDecl ) {
			continue;
		}

		if ( !idStr::Icmp ( weaponDecl->dict.GetString( "ammoType" ), realAmmoName.c_str() ) ) {
			weaponDict = &( weaponDecl->dict );
			weaponIndex = i;
			break;
		}
	}

	// If we didn't find one.
	if ( weaponIndex == -1 ) {
		// If we are picking up ammo and we aren't currently full.
		if ( ammoAmount && ammo[ ammoIndex ] != ammoMax ) {
			ammo[ ammoIndex ] += ammoAmount;
			if ( ammo[ ammoIndex ] > ammoMax ) {
				ammo[ ammoIndex ] = ammoMax;
			}
			return true;
		}		
		return false;
	}

	clipSize = weaponDict->GetInt( "clipSize", "0" );

	// Find the weaponmods for this weapon and see if we have any clipsize mods.
	for ( int m = 0; m < MAX_WEAPONMODS; m ++ ) {		
		if ( ! ( weaponMods[ weaponIndex ] & ( 1 << m ) ) ) {
			continue;
		}

		mod = weaponDict->GetString ( va ( "def_mod%d" , m + 1 ) );
		if ( !mod || !*mod ) {
			break;
		}

		modDict = gameLocal.FindEntityDefDict ( mod, false );
		modClipSize = modDict->GetInt( "clipSize", "0" );

		if ( modClipSize > clipSize ) {
			clipSize = modClipSize;
		}					
	}
	
	// Don't bother with these checks if we don't have a clipsize
	if ( clipSize ) {
		difference = ( ammoMax - clipSize ) - ( ammo[ ammoIndex ] - clip[ weaponIndex ] );

		if (  difference  ) {
			if ( ammoAmount  > difference ) {			
				ammo[ ammoIndex ] += difference;
			} else {
				ammo[ ammoIndex ] += ammoAmount;
			}
			return true;
		} else {
			return false;
		}
	} else if ( ( ammo[ ammoIndex ] + ammoAmount ) > ammoMax ) {
		ammo[ ammoIndex ] = ammoMax;
	} else {
		ammo[ ammoIndex ] += ammoAmount;
	}	
	return true;
}
// RAVEN END


/*
==============
idInventory::AmmoIndexForWeaponIndex
==============
*/
int	idInventory::AmmoIndexForWeaponIndex( int weaponIndex ) {
	if( ammoIndices[ weaponIndex ] == -1 ) {
		const idDict* playerDict = gameLocal.FindEntityDefDict( "player_marine", false );
		if( !playerDict ) {
			gameLocal.Error( "idInventory::AmmoIndexForWeaponIndex() - Can't find player def\n" );
			return -1;
		}

		ammoIndices[ weaponIndex ] = AmmoIndexForWeaponClass( playerDict->GetString( va( "def_weapon%d", weaponIndex ) ) );
	}

	return ammoIndices[ weaponIndex ];
}

/*
==============
idInventory::StartingAmmoForWeaponIndex
==============
*/
int idInventory::StartingAmmoForWeaponIndex( int weaponIndex ) {
	if( startingAmmo[ weaponIndex ] == -1 ) {
		const idDict* playerDict = gameLocal.FindEntityDefDict( "player_marine", false );
		if( !playerDict ) {
			gameLocal.Error( "idInventory::StartingAmmoForWeaponIndex() - Can't find player def\n" );
			return -1;
		}

		const idDict* weaponDict = gameLocal.FindEntityDefDict( playerDict->GetString( va( "def_weapon%d", weaponIndex ) ), false );
		if( !weaponDict ) {
			gameLocal.Warning( "idInventory::StartingAmmoForWeaponIndex() - Unknown weapon '%d'\n", weaponIndex );
			return -1;
		}

		const idKeyValue* kv = weaponDict->MatchPrefix( "inv_start_ammo" );
		if( kv == NULL ) {
			startingAmmo[ weaponIndex ] = 1;
		} else {
			startingAmmo[ weaponIndex ] = atoi( kv->GetValue() );
			kv = weaponDict->MatchPrefix( "inv_start_ammo", kv );
			if( kv != NULL ) {
				gameLocal.Error( "idInventory::StartingAmmoForWeaponIndex() - Weapon dict for player's def_weapon%d has multiple inv_start_ammo entries\n", weaponIndex );
				return -1;
			}
		}
	}

	return startingAmmo[ weaponIndex ];
}

/*
==============
idInventory::AmmoRegenStepForWeaponIndex
==============
*/
int	idInventory::AmmoRegenStepForWeaponIndex( int weaponIndex ) {
	if( ammoRegenStep[ weaponIndex ] == -1 ) {
		const idDict* playerDict = gameLocal.FindEntityDefDict( "player_marine", false );
		if( !playerDict ) {
			gameLocal.Error( "idInventory::AmmoRegenStepForWeaponIndex() - Can't find player def\n" );
			return -1;
		}

		const idDict* weaponDict = gameLocal.FindEntityDefDict( playerDict->GetString( va( "def_weapon%d", weaponIndex ) ), false );
		if( !weaponDict ) {
			gameLocal.Warning( "idInventory::AmmoRegenStepForWeaponIndex() - Unknown weapon '%d'\n", weaponIndex );
			return -1;
		}

		ammoRegenStep[ weaponIndex ] = weaponDict->GetInt( "ammoRegenStep", "1" );
	}

	return ammoRegenStep[ weaponIndex ];
}

/*
==============
idInventory::AmmoRegenTimeForAmmoIndex
==============
*/
int	idInventory::AmmoRegenTimeForWeaponIndex( int weaponIndex ) {
	if ( ammoRegenTime[ weaponIndex ] == -1 ) {
		const idDict* playerDict = gameLocal.FindEntityDefDict( "player_marine", false );
		if( !playerDict ) {
			gameLocal.Error( "idInventory::AmmoRegenTimeForWeaponIndex() - Can't find player def\n" );
			return -1;
		}

		const idDict* weaponDict = gameLocal.FindEntityDefDict( playerDict->GetString( va( "def_weapon%d", weaponIndex ) ), false );
		if( !weaponDict ) {
			gameLocal.Warning( "idInventory::AmmoRegenTimeForWeaponIndex() - Unknown weapon '%d'\n", weaponIndex );
			return -1;
		}

		ammoRegenTime[ weaponIndex ] = weaponDict->GetInt( "ammoRegenTime", "1" );
	}

	return ammoRegenTime[ weaponIndex ];
}


/*
==============
idInventory::Give
If checkOnly is true, check only for possibility of adding to inventory, don't actually add
==============
*/
bool idInventory::Give( idPlayer *owner, const idDict &spawnArgs, const char *statname, const char *value, int *idealWeapon, bool updateHud, bool dropped, bool checkOnly ) {
	int						i;
	const char				*pos;
	const char				*end;
	int						len;
	idStr					weaponString;
	int						max;
	int						amount;

	if ( owner->IsFakeClient() ) {
		return false;
	}

	if ( !idStr::Icmpn( statname, "ammo_", 5 ) ) {
		i = AmmoIndexForAmmoClass( statname );
		max = MaxAmmoForAmmoClass( owner, statname );
		amount = atoi( value );

// RAVEN BEGIN
// mekberg: check max ammo vs clipsize when picking up ammo
		if ( !gameLocal.IsMultiplayer ( ) ) {
			return DetermineAmmoAvailability ( owner, statname, i, amount, max );	
		} else if ( ammo[ i ] >= max ) {
			return false;
		}

		if ( amount && !checkOnly ) {			
			ammo[ i ] += amount;
			if ( ( max > 0 ) && ( ammo[ i ] > max ) ) {
				ammo[ i ] = max;
			}
		}
// RAVEN END
	} else if ( !idStr::Icmpn( statname, "start_ammo_", 11 ) ) {
		// starting ammo gives only if current ammo is below it
		idStr ammoname( statname );
		ammoname.StripLeading( "start_" );
		i = AmmoIndexForAmmoClass( ammoname.c_str() );
		max = MaxAmmoForAmmoClass( owner, ammoname.c_str() );
		amount = atoi( value );

// RAVEN BEGIN
// mekberg: check max ammo vs clipsize when picking up ammo
		if ( !gameLocal.IsMultiplayer ( ) ) {
			return DetermineAmmoAvailability ( owner, statname, i, amount, max );
		} else if ( amount ) {	
			if ( ammo[ i ] >= amount ) {
				amount = 1;
			} else {
				amount = amount - ammo[ i ];
			}
		}

		if ( amount && !checkOnly ) {			
			ammo[ i ] += amount;
			if ( ( max > 0 ) && ( ammo[ i ] > max ) ) {
				ammo[ i ] = max;
			}
		}
// RAVEN END
	} else if ( !idStr::Icmp( statname, "armor" ) ) {
		if ( armor >= maxarmor * 2 ) {
			return false;
		}
	} else 	if ( !idStr::Icmp( statname, "health" ) ) {
		if ( owner->health >= maxHealth ) {
			return false;
		}
	} else if ( idStr::FindText( statname, "inclip_" ) == 0 ) {
		i = owner->SlotForWeapon ( statname + 7 );
		if ( i != -1 && !checkOnly ) {
			// set, don't add. not going over the clip size limit.
			clip[ i ] = atoi( value );
		}
	} else if ( !idStr::Icmp( statname, "quad" ) && !checkOnly ) {
		GivePowerUp( owner, POWERUP_QUADDAMAGE, SEC2MS( atof( value ) ) );
	} else if ( !idStr::Icmp( statname, "regen" ) && !checkOnly ) {
		GivePowerUp( owner, POWERUP_REGENERATION, SEC2MS( atof( value ) ) );
	} else if ( !idStr::Icmp( statname, "haste" ) && !checkOnly ) {
		GivePowerUp( owner, POWERUP_HASTE, SEC2MS( atof( value ) ) );
	} else if( !idStr::Icmp( statname, "ammoregen" ) && !checkOnly ) {
		GivePowerUp( owner, POWERUP_AMMOREGEN, -1 );
	} else if ( !idStr::Icmp( statname, "weapon" ) ) {
		bool tookWeapon = false;
 		for( pos = value; pos != NULL; pos = end ) {
			end = strchr( pos, ',' );
			if ( end ) {
				len = end - pos;
				end++;
			} else {
				len = idLib::SizeToInt( strlen( pos ), "idInventory::Give" );
			}

			idStr weaponName( pos, 0, len );

			// find the number of the matching weapon names
			i = owner->SlotForWeapon ( weaponName );
			if ( i == -1 ) {
				gameLocal.Warning( "Unknown weapon '%s'", weaponName.c_str() );
				return false;
			}

 			if ( gameLocal.isMultiplayer 
				&& ( weapons & ( 1 << i ) ) ) {
				//already have this weapon
				if ( !dropped ) {
					//a placed weapon item
					if ( gameLocal.IsWeaponsStayOn() ) {
						//don't pick up weapons at all if you already have them...
						continue;
					}
				}
				// don't pickup "no ammo" weapon types twice
 				// not for singleplayer.. there is only one case in the game where you can get a no ammo
 				// weapon when you might already have it, in that case it is more consistent to pick it up
				// cache the media for this weapon
				const idDict* dict;
				dict = &owner->GetWeaponDef ( i )->dict;
				if ( dict && !dict->GetInt( "ammoRequired" ) ) {
					continue;
				}
			}

 			if ( !gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) || ( weaponName == "weapon_fists" ) ) {
 				if ( ( weapons & ( 1 << i ) ) == 0 || gameLocal.isMultiplayer ) {
					// openQ4: ui_autoSwitch (Smart by default) and ui_weaponOrder decide
					// whether a pickup takes over the weapon in hand. Buying always switches.
					if ( idealWeapon && !checkOnly &&
						 ( ( gameLocal.isMultiplayer && gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() ) ||
						   owner->AutoSwitchOnPickup( *idealWeapon, i ) ) )
					{
						// client prediction should not get here
						assert( !gameLocal.isClient );
 						*idealWeapon = i;
 					}
 					if ( owner->hud && updateHud && lastGiveTime + 1000 < gameLocal.time && !checkOnly ) {
 						owner->hud->SetStateInt( "newWeapon", i );
 						owner->hud->HandleNamedEvent( "newWeapon" );
 						lastGiveTime = gameLocal.time;
 					}
					if ( !checkOnly ) {
 						weapons |= ( 1 << i );
					}
 					tookWeapon = true;
 				}
  			}
		}
		return tookWeapon;
	} else if ( !idStr::Icmp( statname, "item" ) || !idStr::Icmp( statname, "icon" ) || !idStr::Icmp( statname, "name" ) ) {
		// ignore these as they're handled elsewhere
		return false;
	} else {
		// unknown item
		gameLocal.Warning( "Unknown stat '%s' added to player's inventory", statname );
		return false;
	}

	return true;
}

/*
===============
idInventoy::Drop
===============
*/
void idInventory::Drop( const idDict &spawnArgs, const char *weapon_classname, int weapon_index ) {
	// remove the weapon bit
	// also remove the ammo associated with the weapon as we pushed it in the item
	assert( weapon_index != -1 || weapon_classname );
	if ( weapon_index == -1 ) {
		for( weapon_index = 0; weapon_index < MAX_WEAPONS; weapon_index++ ) {
			if ( !idStr::Icmp( weapon_classname, spawnArgs.GetString( va( "def_weapon%d", weapon_index ) ) ) ) {
				break;
			}
		}

		if ( weapon_index >= MAX_WEAPONS ) {
			gameLocal.Error( "Unknown weapon '%s'", weapon_classname );
		}
	} else if ( !weapon_classname ) {
		weapon_classname = spawnArgs.GetString( va( "def_weapon%d", weapon_index ) );
	}
	weapons &= ( 0xffffffff ^ ( 1 << weapon_index ) );
	int ammo_i = AmmoIndexForWeaponClass( weapon_classname, NULL );
	if ( ammo_i ) {
		clip[ weapon_index ] = -1;
		ammo[ ammo_i ] = 0;
	}

	weaponMods[weapon_index] = 0;
}

/*
===============
idInventory::HasAmmo
===============
*/
int idInventory::HasAmmo( int index, int amount ) {
	if ( ( index == 0 ) || !amount ) {
		// always allow weapons that don't use ammo to fire
		return -1;
	}

	// check if we have infinite ammo
	if ( ammo[ index ] < 0 ) {
		return -1;
	}

	// return how many shots we can fire
	return ammo[ index ] / amount;
}

/*
===============
idInventory::HasAmmo
===============
*/
int idInventory::HasAmmo( const char *weapon_classname ) {
	int ammoRequired;
	int index;
	index = AmmoIndexForWeaponClass( weapon_classname, &ammoRequired );
	return HasAmmo( index, ammoRequired );
}

/*
===============
idInventory::UseAmmo
===============
*/
bool idInventory::UseAmmo( int index, int amount ) {
	if ( !HasAmmo( index, amount ) ) {
		return false;
	}

	// take an ammo away if not infinite
	if ( ammo[ index ] >= 0 ) {
		ammo[ index ] -= amount;
 		ammoPredictTime = gameLocal.time; // mp client: we predict this. mark time so we're not confused by snapshots
	}

	return true;
}

/*
==============
idPlayer::idPlayer
==============
*/
idPlayer::idPlayer() {
	InitWeaponWheel();
	InitQuickChat();
	InitStatusBar();
	memset( &usercmd, 0, sizeof( usercmd ) );
	vrButtonCrouch = false;
	vrHitPulseTime = 0;
	vrVehicleDeltaYaw = 0.0f;
	vrVehicleYaw = 0.0f;
	vrVehicleYawValid = false;
	vrVehicleSeatPending = false;
	vrPresentationCamera = false;

	vrRoomScaleOrigin.Zero();
	vrRoomScaleOriginValid = false;
	vrRoomScaleStep.Zero();
	vrRoomScaleStepTime = -1;
	memset( &vrBodyRig, 0, sizeof( vrBodyRig ) );
	vrBodyRigModel = NULL;
	vrBodyRest = NULL;
	vrBodyJoints = NULL;
	vrBodyDefHandle = -1;
	vrBodyYaw = 0.0f;
	vrBodyYawTime = -1;
	vrBodyPosed = false;
	vrBodyMode = VR_BODY_OFF;
	vrBodySeated = false;
	VR_TouchReset( vrTouch );
	vrTouchHand = -1;
	vrTouchUI = NULL;
	screenTap = openq4::screentouch::Tap();
	vrHoverUI = NULL;
	vrHoverControl = 0;
	vrModelYaw = 0.0f;
	vrModelYawValid = false;
	unarmedArmsModel = NULL;
	unarmedArmsValid = false;
	for ( int i = 0; i < 4; i++ ) {
		unarmedArmJoints[ i ] = INVALID_JOINT;
		unarmedArmTurns[ i ].Set( 0.0f, 0.0f, 0.0f, 1.0f );
	}
	unarmedArmsWeight = 0.0f;
	unarmedArmsLeaveWeight = 0.0f;
	unarmedWorldModelHidden = false;
	unarmedIdleRestartTime = -1;
	vrSnapshotDeltaYaw = 0.0f;
	vrSnapshotDeltaYawValid = false;
	vrBodyScale = 1.0f;
	vrBodyOrigin.Zero();
	vrBodyAxis.Identity();
	for ( int vrHand = 0; vrHand < VR_NUM_HANDS; vrHand++ ) {
		vrBodyViewArm[ vrHand ] = false;
		vrBodyElbow[ vrHand ].Zero();
		vrBodyWrist[ vrHand ].Zero();
		vrBodyWristForward[ vrHand ].Zero();
		vrBodyWristUp[ vrHand ].Zero();
	}

	alreadyDidTeamAnnouncerSound = false;

	doInitWeapon			= false;
	noclip					= false;
	godmode					= false;
	undying					= g_forceUndying.GetBool() ? !gameLocal.isMultiplayer : false;

	spawnAnglesSet			= false;
	spawnAngles				= ang_zero;
	viewAngles				= ang_zero;
	deltaViewAngles			= ang_zero;
	cmdAngles				= ang_zero;

	demoViewAngleTime		= 0;
	demoViewAngles			= ang_zero;

	oldButtons				= 0;
	buttonMask				= 0;
	oldFlags				= 0;

	lastHitTime				= 0;
	lastWeaponFireTime		= 0;
	lastHitFrame			= 0;
	lastHitArmor			= false;
	hitFeedbackCount		= 0;
	netHitFeedbackCount		= -1;
	netHitFeedbackTime		= 0;
	lastSavingThrowTime		= 0;

	weapon					= NULL;

	hud						= NULL;
	powerupHudCleared		= NULL;
	mphud					= NULL;
	objectiveSystem			= NULL;
	objectiveSystemOpen		= false;
	showNewObjectives		= false;
#ifdef _XENON
	g_ObjectiveSystemOpen	= false;
#endif
	objectiveButtonReleased = false;
	cinematicHud			= NULL;

	overlayHud				= NULL;
	overlayHudTime			= 0;

	lastDmgTime				= 0;
	deathClearContentsTime	= 0;
	corpseSinkStartTime		= 0;
	nextHealthPulse			= 0;
	adrenalineHealthDrain	= 0;
	classicMegaDecayTime	= 0;
	classicHookState		= CLASSIC_HOOK_NONE;
	classicHookOrigin.Zero();
	classicHookStart.Zero();
	classicHookDir.Zero();
	classicHookFireTime		= 0;
	classicHookReleaseTime	= 0;
	classicHookAnchor		= NULL;
	classicHookAnchorLocal.Zero();
	classicHookReelSound	= false;
	memset( &classicHookCable, 0, sizeof( classicHookCable ) );
	classicHookCableHandle	= -1;
	memset( &classicHookHead, 0, sizeof( classicHookHead ) );
	classicHookHeadHandle	= -1;

	scoreBoardOpen			= false;
	forceScoreBoard			= false;
	forceScoreBoardTime		= 0;
	forceRespawn			= false;
// RITUAL BEGIN
// squirrel: added DeadZone multiplayer mode
	allowedToRespawn		= true;
// squirrel: Mode-agnostic buymenus
	inBuyZone				= false;
	inBuyZonePrev			= false;
// RITUAL END
	spectating				= false;
	spectator				= 0;
	forcedReady				= false;
	wantSpectate			= false;
	initialJoinPending		= false;
	initialJoinSpectateApplied = false;
	initialJoinMenuPending	= false;

	lastHitToggle			= false;
	lastArmorHit			= false;

	minRespawnTime			= 0;
	maxRespawnTime			= 0;

	warmupArsenalRestoreWeapons = 0;
	warmupArsenalGranted	= false;

	hitFeedbackVictim		= NULL;
	hitFeedbackWeapon		= -1;
	hitFeedbackDamage		= 0;
	hitFeedbackFlags		= 0;

	firstPersonViewOrigin	= vec3_zero;
	firstPersonViewAxis		= mat3_identity;
	ResetPresentationViewState();

	hipJoint				= INVALID_JOINT;
	chestJoint				= INVALID_JOINT;
 	headJoint				= INVALID_JOINT;
	neckLeanJoint			= INVALID_JOINT;

	bobFoot					= 0;
	bobFrac					= 0.0f;
	bobfracsin				= 0.0f;
	bobCycle				= 0;
	xyspeed					= 0.0f;
	stepUpTime				= 0;
	stepUpDelta				= 0.0f;
	idealLegsYaw			= 0.0f;
	legsYaw					= 0.0f;
 	legsForward				= true;
	oldViewYaw				= 0.0f;
	viewBobAngles			= ang_zero;
	viewBob					= vec3_zero;
	landChange				= 0;
	landTime				= 0;

// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
	carryOverCurrentWeapon	= -1;
// RITUAL END
	currentWeapon			= -1;
	idealWeapon				= -1;
	previousWeapon			= -1;
	weaponSwitchTime		=  0;
	weaponEnabled			= true;
 	showWeaponViewModel		= true;
	oldInventoryWeapons		= 0;

// RAVEN BEGIN
// mekberg: allow disabling of objectives during non-cinematic time periods
	objectivesEnabled = true;
// RAVEN END

	skin					= NULL;
	weaponViewSkin			= NULL;
	headSkin				= NULL;
	powerUpSkin				= NULL;

	numProjectilesFired		= 0;
	numProjectileHits		= 0;

	airless					= false;
	airTics					= 0;
	lastAirDamage			= 0;

// openQ4 BEGIN
	previousWaterLevel		= WATERLEVEL_NONE;
	previousWaterType		= 0;
	nextLiquidSurfaceSoundTime = 0;
	nextLiquidDamageTime	= 0;
	drownDamage				= 1;
// openQ4 END

	gibDeath				= false;
	gibsLaunched			= false;
	gibDir					= vec3_zero;

	centerView.Init( 0, 0, 0, 0 );
	fxFov					= false;
	viewSweepActive			= false;
	viewSweepStartTime		= 0;
	viewSweepDurationMS		= 0;
	viewSweepDegrees		= 0.0f;
	viewSweepStartYaw		= 0.0f;
	viewSweepPitch			= 0.0f;

	influenceFov			= 0;
	influenceActive			= 0;
	influenceRadius			= 0.0f;
	influenceEntity			= NULL;
	influenceMaterial		= NULL;
 	influenceSkin			= NULL;

	privateCameraView		= NULL;

	memset( loggedViewAngles, 0, sizeof( loggedViewAngles ) );
	memset( loggedAccel, 0, sizeof( loggedAccel ) );
	currentLoggedAccel	= 0;

	focusTime				= 0;
	focusUI					= NULL;
	focusEnt				= NULL;
	focusType				= FOCUS_NONE;
	focusBrackets			= NULL;
	focusBracketsTime		= 0;
	focusBracketsEnt		= NULL;
	focusBracketsGuiId		= 0;
	targetFriendly			= false;

	talkingNPC				= NULL;

	cursor					= NULL;
 	talkCursor				= 0;
	
	oldMouseX				= 0;
	oldMouseY				= 0;

	lastDamageDef			= 0;
	lastDamageDir			= vec3_zero;
	hudHitDirTime			= 0;
	lastDamageLocation		= 0;

	predictedFrame			= 0;
	remotePredictedTics		= 0;
	remoteChainResimulatedTics = 0;
	predictedOrigin			= vec3_zero;
	predictedAngles			= ang_zero;
	predictedUpdated		= false;
	predictionOriginError	= vec3_zero;
	predictionAnglesError	= ang_zero;
	predictionErrorTime		= 0;

	fl.networkSync			= true;

	latchedTeam				= -1;
	hudTeam					= -1;
 	doingDeathSkin			= false;
 	weaponGone				= false;
 	useInitialSpawns		= false;
	lastSpectateTeleport	= 0;
	hiddenWeapon			= false;
	tipUp					= false;
	objectiveUp				= false;
 	teleportEntity			= NULL;
	teleportKiller			= -1;
	lastKiller				= NULL;
	deathFocusKiller		= NULL;
	deathFocusStartTime		= -1;
	deathFocusLastUpdateTime = -1;
	deathFocusTarget.Zero();
	deathFocusDofTarget.Zero();
	deathFocusAngles.Zero();
	deathFocusHasTarget		= false;
	deathFocusAnglesInit	= false;

 	respawning				= false;
 	ready					= false;
	readyUserInfo			= false;
 	leader					= false;
 	lastSpectateChange		= 0;
	spectatorFollowSlot		= -1;
	spectatorFollowSpawnId	= 0;
	spectatorAutoFollow		= MP_AUTOTRACK_OFF;
	spectatorSpeedScale		= 1.0f;
	lastArenaChange			= 0;
 	lastTeleFX				= -9999;

 	weaponCatchup			= false;
	netWeaponRaiseTime		= -1;
	startupLoadoutDepth		= 0;
 	lastSnapshotSequence	= 0;
	lastSnapshotTime		= 0;
 
 	aimClientNum			= -1;
	MPWeaponOrderClear( weaponOrder );
	weaponOrderParsed		= false;
 
 	spawnedTime				= 0;
 
 	isTelefragged			= false;
	isLagged				= false;
 	isChatting				= false;

	intentDir.Zero();
	aasSensor = rvAASTacticalSensor::CREATE_SENSOR(this);

// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
	ResetCash();
// RITUAL END

	cachedScriptFovOffset	= spawnArgs.GetFloat( "openq4_scriptFovOffset", "0" );
	lastPresentedScopeGui	= NULL;
	lastPresentedScopeYaw	= 0.0f;
	zoomFov.Init ( 0, 0, DefaultFov(), DefaultFov() );
	zoomed					= false;
	
	memset ( cachedWeaponDefs, 0, sizeof(cachedWeaponDefs) );
	memset ( cachedPowerupDefs, 0, sizeof(cachedPowerupDefs) );

	lastImpulsePlayer = NULL;
	lastImpulseTime = gameLocal.time;

	weaponChangeIconsUp = false;

	reloadModel = false;
	modelDecl = NULL;

	disableHud = false;

	mutedPlayers = 0;
	friendPlayers = 0;
	memset( mutedPlayerIdentities, 0, sizeof( mutedPlayerIdentities ) );
	memset( friendPlayerIdentities, 0, sizeof( friendPlayerIdentities ) );
	connectTime = 0;
	rank = -1;
	arena = 0;
	emote = PE_NONE;

	memset( nextAmmoRegenPulse, 0, sizeof( int ) * MAX_AMMO );

	spectator = 0;

	quadOverlay = NULL;
	hasteOverlay = NULL;
	regenerationOverlay = NULL;
	invisibilityOverlay = NULL;
	powerUpOverlay = NULL;

	tourneyStatus = PTS_UNKNOWN;
	
	vsMsgState = false;

	deathSkinTime = 0;
	corpseSinkStartTime = 0;

	jumpDuringHitch = false;

	lastPickupTime = 0;

	int	i;
	for ( i = 0; i < MAX_CONCURRENT_VOICES; i++ ) {
		voiceDest[i] = -1;
		voiceDestTimes[i] = 0;
	}

	itemCosts = NULL;

	teamHealthRegen		= NULL;
	teamHealthRegenPending	= false;
	teamAmmoRegen			= NULL;
	teamAmmoRegenPending	= false;
	teamDoubler			= NULL;		
	teamDoublerPending		= false;

	leanVelocity = vec3_zero;
	leanMaxSpeed = 0.0f;
	leanBlendRatio = 0.0f;
	leanMaxLateralAngle = 0.0f;
	leanMaxForwardAngle = 0.0f;
	leanHeadRatio = 0.0f;
	leanHipRatio = 0.0f;

	ignoreOnGroundUntilFrame = 0;
	prevOnGround = true;
	clientIdealWeaponPredictFrame = -1;
	serverReceiveEvent = false;
}

/*
==============
idPlayer::SetShowHud
==============
*/
void idPlayer::SetShowHud( bool showHud )	{
	disableHud = !showHud;
}

/*
==============
idPlayer::SetShowHud
==============
*/
bool idPlayer::GetShowHud( void )	{
	return !disableHud;
}

/*
==============
idPlayer::SetWeapon
==============
*/
void idPlayer::SetWeapon( int weaponIndex ) {
	if ( weapon && weaponIndex == currentWeapon ) {
		return;
	}
	
	const float prevFov = zoomed ? CalcFov( true ) : 0.0f;

	// Clear the weapon entity
	delete weapon;
	weapon = NULL;
	lastPresentedScopeGui = NULL;

	if ( currentWeapon >= 0 ) {
		previousWeapon	= currentWeapon;
	} else if ( previousWeapon == weaponIndex ) {
		previousWeapon	= -1;
	}
	currentWeapon	= weaponIndex;
	weaponGone		= false;		

	if ( weaponIndex < 0 ) {
		weaponGone = true;
		return;
	}
	
	animPrefix = spawnArgs.GetString( va( "def_weapon%d", currentWeapon ) );

	idTypeInfo*	typeInfo;
	weaponDef = GetWeaponDef( currentWeapon );
	if ( !weaponDef ) {
		gameLocal.Error( "Weapon definition not found for weapon %d", currentWeapon ) ;
	}
	typeInfo = idClass::GetClass( weaponDef->dict.GetString( "weaponclass", "rvWeapon" ) );
	if ( !typeInfo || !typeInfo->IsType( rvWeapon::GetClassType() ) ) {
		gameLocal.Error( "Invalid weapon class '%s' specified for weapon '%s'", animPrefix.c_str(), weaponDef->dict.GetString ( "weaponclass", "rvWeapon" ) );
	}
	weapon = static_cast<rvWeapon*>( typeInfo->CreateInstance() );
	weapon->Init( this, weaponDef, currentWeapon, isStrogg );
	weapon->CallSpawn( );

	if ( zoomed ) {
		zoomFov.Init ( gameLocal.time, 100, prevFov, DefaultFov() );
		zoomed = false;
	}				

	UpdateHudWeapon();

	// Remove the "weapon_" from the anim prefect for the player world anims
	animPrefix.Strip( "weapon_" );
	
	// Make sure weapon is hidden
	if ( !weaponEnabled ) {
		Event_DisableWeapon();
	}
}

/*
==============
idPlayer::BeginStartupLoadout
==============
*/
void idPlayer::BeginStartupLoadout( void ) {
	startupLoadoutDepth++;
}

/*
==============
idPlayer::EndStartupLoadout
==============
*/
void idPlayer::EndStartupLoadout( void ) {
	if ( startupLoadoutDepth > 0 ) {
		startupLoadoutDepth--;
	} else {
		startupLoadoutDepth = 0;
	}
}

/*
==============
idPlayer::IsApplyingStartupLoadout
==============
*/
bool idPlayer::IsApplyingStartupLoadout( void ) const {
	return startupLoadoutDepth > 0;
}

/*
==============
idPlayer::SetCurrentWeaponReady
==============
*/
void idPlayer::SetCurrentWeaponReady( void ) {
	if ( spectating || hiddenWeapon || health <= 0 || idealWeapon < 0 ) {
		return;
	}

	if ( !weapon || idealWeapon != currentWeapon ) {
		SetWeapon( idealWeapon );
	}

	if ( !weapon ) {
		return;
	}

	weaponGone = false;
	weaponCatchup = false;
	weapon->SetReadyState();
	SetAnimState( ANIMCHANNEL_TORSO, "Torso_Idle", 0 );
	UpdateHudWeapon();
}
 
/*
==============
idPlayer::SetupWeaponEntity
==============
*/
void idPlayer::SetupWeaponEntity( void ) {
	int						w;
	const char				*weap;
	const idDeclEntityDef	*decl;
	idEntity				*spawn;
	
	// don't setup weapons for spectators
	if ( gameLocal.isClient || (weaponViewModel && weaponWorldModel) || spectating ) {
		return;
	}

	idDict					args;
	
	if ( !weaponViewModel ) {
		// setup the view model
// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
		decl = static_cast< const idDeclEntityDef * >( declManager->FindType( DECL_ENTITYDEF, "player_viewweapon", false, false ) );
		if ( !decl ) {
			gameLocal.Error( "entityDef not found: player_viewweapon" );
		}
		args.Set( "name", va( "%s_weapon", name.c_str() ) );
		args.SetInt( "instance", instance );
		args.Set( "classname", decl->GetName() );
		spawn = NULL;
		gameLocal.SpawnEntityDef( args, &spawn );
		if ( !spawn ) {
			gameLocal.Error( "idPlayer::SetupWeaponEntity: failed to spawn weaponViewModel" );
		}
		weaponViewModel = static_cast<rvViewWeapon*>(spawn);
		weaponViewModel->SetName( va("%s_weapon", name.c_str() ) );
		weaponViewModel->SetInstance( instance );
	}
	
			
	if ( !weaponWorldModel ) {
		// setup the world model
		decl = static_cast< const idDeclEntityDef * >( declManager->FindType( DECL_ENTITYDEF, "player_animatedentity", false, false ) );
		if ( !decl ) {
			gameLocal.Error( "entityDef not found: player_animatedentity" );
		}
		args.Set( "name", va( "%s_weapon_world", name.c_str() ) );
		args.SetInt( "instance", instance );
		args.Set( "classname", decl->GetName() );
		spawn = NULL;
		gameLocal.SpawnEntityDef( args, &spawn );
		if ( !spawn ) {
			gameLocal.Error( "idPlayer::SetupWeaponEntity: failed to spawn weaponWorldModel" );
		}
		weaponWorldModel = static_cast<idAnimatedEntity*>(spawn);
		weaponWorldModel->fl.networkSync = true;
		weaponWorldModel->SetName ( va("%s_weapon_world", name.c_str() ) );
		weaponWorldModel->SetInstance( instance );
	}
	
	currentWeapon = -1;

	weaponWorldModel->fl.persistAcrossInstances = true;
	weaponViewModel->fl.persistAcrossInstances = true;

 	for( w = 0; w < MAX_WEAPONS; w++ ) {
 		weap = spawnArgs.GetString( va( "def_weapon%d", w ) );
 		if ( weap && *weap ) {
 			rvWeapon::CacheWeapon( weap );
 		}
 	}
}

/*
==============
idPlayer::Init
==============
*/
void idPlayer::Init( void ) {
	ResetWeaponWheel( true );
	ResetQuickChat();
	const char			*value;
	const idDict		*userInfo = GetUserInfo();

	if ( gameLocal.isMultiplayer ) {
		Hide();
	}
	if ( entityNumber == gameLocal.localClientNum ) {
		ResetOpenQ4TestInput();
	}
	
	noclip					= false;
	godmode					= false;
	godmodeDamage			= 0;
	inactivityLastInputTime	= gameLocal.time;
	inactivityWarned		= false;
	undying					= g_forceUndying.GetBool() ? !gameLocal.isMultiplayer : false;

	oldButtons				= 0;
	oldFlags				= 0;

	currentWeapon			= -1;
	idealWeapon				= -1;
	previousWeapon			= -1;
	weaponSwitchTime		= 0;
	weaponEnabled			= true;
	startupLoadoutDepth		= 0;
 	showWeaponViewModel		= userInfo ? userInfo->GetBool( "ui_showGun" ) : cvarSystem->GetCVarBool( "ui_showGun" );
	oldInventoryWeapons		= 0;

	lastHitFrame			= 0;
	lastHitArmor			= false;
	netHitFeedbackCount		= -1;
	// openQ4: never carry a live hit marker across a respawn
	rvHitMarker::Clear();

	lastDmgTime				= 0;
	
	bobCycle				= 0;
	bobFrac					= 0.0f;
	landChange				= 0;
	landTime				= 0;
	zoomFov.Init( 0, 0, 0, 0 );
	zoomed					= false;
	centerView.Init( 0, 0, 0, 0 );
	fxFov					= false;
	cachedScriptFovOffset	= 0.0f;
	lastPresentedScopeGui	= NULL;
	lastPresentedScopeYaw	= 0.0f;
	viewSweepActive			= false;
	viewSweepStartTime		= 0;
	viewSweepDurationMS		= 0;
	viewSweepDegrees		= 0.0f;
	viewSweepStartYaw		= 0.0f;
	viewSweepPitch			= 0.0f;

	influenceFov			= 0;
	influenceActive			= 0;
	influenceRadius			= 0.0f;
	influenceEntity			= NULL;
	influenceMaterial		= NULL;
 	influenceSkin			= NULL;

	currentLoggedAccel		= 0;

	focusTime				= 0;
	focusUI					= NULL;
	focusEnt				= NULL;
	focusType				= FOCUS_NONE;
	focusBrackets			= NULL;
	focusBracketsTime		= 0;
	focusBracketsEnt		= NULL;
	focusBracketsGuiId		= 0;
	
	talkingNPC				= NULL;
 	talkCursor				= 0;

	lightningEffects		= 0;
	lightningNextTime		= 0;

	modelName				= idStr();

	// Remove any hearing loss that may be set up from the last map
	soundSystem->FadeSoundClasses( SOUNDWORLD_GAME, 0, 0.0f, 0 );
	
	// remove any damage effects
	playerView.ClearEffects();

	// damage values
	fl.takedamage			= true;
	ClearPain();

	// restore persistent data
	RestorePersistantInfo();

	// openQ4: a new life starts with no mega health draining and the hook in.
	classicMegaDecayTime = 0;
	ResetClassicHook( false );

	bobCycle	= 0;

	SetupWeaponEntity( );
	currentWeapon = -1;
	previousWeapon = -1;
	// openQ4: preserve the player's last-selected weapon across level transitions
	// so quick-swap and weapon-wheel tap continue working on the next map.
	if ( !gameLocal.isMultiplayer ) {
		const int savedPrev = spawnArgs.GetInt( "previous_weapon", "-1" );
		if ( savedPrev >= 0 && savedPrev < MAX_WEAPONS && ( inventory.weapons & ( 1 << savedPrev ) ) != 0 && savedPrev != idealWeapon ) {
			previousWeapon = savedPrev;
		}
	}
	
	// Flashlight is a single-player mechanic.
	flashlightOn	  = gameLocal.IsMultiplayerMode() && !gameLocal.isMultiplayer;

	idealLegsYaw = 0.0f;
	legsYaw = 0.0f;
	legsForward = true;
	oldViewYaw = 0.0f;

	leanVelocity = vec3_zero;

	ignoreOnGroundUntilFrame = 0;
	prevOnGround = true;

	vehicleCameraDist = 0.0f;

	SetPMCVars();

	// air always initialized to maximum too
	airTics = pm_airTics.GetFloat();
	airReadout.Reset( gameLocal.time );
	airPublishClock.Reset();
	airless = false;

// openQ4 BEGIN
	previousWaterLevel = WATERLEVEL_NONE;
	previousWaterType = 0;
	nextLiquidSurfaceSoundTime = 0;
	// A short grace period: the settle frames at the end of a map load run the player's think, and
	// hurting the player there happens before the level is really playable.
	nextLiquidDamageTime = gameLocal.time + 1000;
	drownDamage = 1;
// openQ4 END

	gibDeath = false;
	gibsLaunched = false;
	gibDir.Zero();

	// set the gravity
	physicsObj.SetGravity( gameLocal.GetCurrentGravity(this) );

	// start out standing
	SetEyeHeight( pm_normalviewheight.GetFloat() );

	stepUpTime = 0;
	stepUpDelta = 0.0f;
	viewBobAngles.Zero();
	viewBob.Zero();

	if ( gameLocal.isMultiplayer && gameLocal.IsTeamGame() ) {
		value = spawnArgs.GetString( va( "model_%s", team ? "strogg" : "marine" ), NULL );
	} else {
		value = spawnArgs.GetString( "model" );
	}

	if ( gameLocal.isMultiplayer ) {
		UpdateModelSetup( true );
	} else {
		if ( value && ( *value != 0 ) ) {
			SetModel( value );
		}
		// check head
		if( idStr::Icmp( head ? head->spawnArgs.GetString( "classname", "" ) : "", spawnArgs.GetString( "def_head", "" ) ) ) {
			SetupHead();
		}
	}

	if ( cursor ) {
 		cursor->SetStateInt( "talkcursor", 0 );
		cursor->HandleNamedEvent( "showCrossCombat" );
	}

	if ( !gameLocal.isMultiplayer ) {
		if ( g_testDeath.GetBool() && skin ) {
			SetSkin( skin );
			renderEntity.shaderParms[6] = 0.0f;
		} else if ( spawnArgs.GetString( "spawn_skin", NULL, &value ) ) {
			skin = declManager->FindSkin( value );
			SetSkin( skin );
			renderEntity.shaderParms[6] = 0.0f;
		}
	} else {
		SetSkin( skin );
		if( clientHead ) {
			clientHead->SetSkin( headSkin );
			if( clientHead->GetModelDefHandle() > 0) {
				gameRenderWorld->RemoveDecals( clientHead->GetModelDefHandle() );
			}
		}

		if( weaponViewModel ) {
			weaponViewModel->SetSkin( weaponViewSkin );
		}
	}

 	value = spawnArgs.GetString( "joint_hips", "" );
 	hipJoint = animator.GetJointHandle( value );
 	if ( hipJoint == INVALID_JOINT ) {
 		gameLocal.Error( "Joint '%s' not found for 'joint_hips' on '%s'", value, name.c_str() );
 	}
 
 	value = spawnArgs.GetString( "joint_chest", "" );
 	chestJoint = animator.GetJointHandle( value );
 	if ( chestJoint == INVALID_JOINT ) {
 		gameLocal.Error( "Joint '%s' not found for 'joint_chest' on '%s'", value, name.c_str() );
 	}
 
 	value = spawnArgs.GetString( "joint_head", "" );
 	headJoint = animator.GetJointHandle( value );
 	if ( headJoint == INVALID_JOINT ) {
 		gameLocal.Error( "Joint '%s' not found for 'joint_head' on '%s'", value, name.c_str() );
 	}

	if ( gameLocal.isMultiplayer ) {
		value = spawnArgs.GetString( "joint_neckLean", "neckcontrol" );
		neckLeanJoint = animator.GetJointHandle( value );
		if ( neckLeanJoint == INVALID_JOINT ) {
			gameLocal.Error( "Joint '%s' not found for 'joint_neck' on '%s'", value, name.c_str() );
		}

		// read player lean properties
		spawnArgs.GetFloat( "lean_maxSpeed", "500", leanMaxSpeed );
		spawnArgs.GetFloat( "lean_blendRatio", "0.9", leanBlendRatio );
		spawnArgs.GetFloat( "lean_maxLateralAngle", "30", leanMaxLateralAngle );
		spawnArgs.GetFloat( "lean_maxForwardAngle", "50", leanMaxForwardAngle );
		spawnArgs.GetFloat( "lean_headRatio", "-0.5", leanHeadRatio );
		spawnArgs.GetFloat( "lean_hipRatio", "0.5", leanHipRatio );

	}
	// initialize the script variables
	memset( &pfl, 0, sizeof( pfl ) );
	pfl.onGround = true;
	pfl.noFallingDamage = false;

	// Start in idle
	SetAnimState( ANIMCHANNEL_TORSO, "Torso_Idle", 0 );
	SetAnimState( ANIMCHANNEL_LEGS, "Legs_Idle", 0 );
	
	forceScoreBoard		= false;
	forceScoreBoardTime = 0;
	forcedReady			= false;

	privateCameraView	= NULL;

	lastSpectateChange	= 0;
	spectatorFollowSlot	= -1;
	spectatorFollowSpawnId = 0;
	spectatorAutoFollow	= MP_AUTOTRACK_OFF;
	spectatorAutoTrack.Reset();
	lastArenaChange		= 0;
 	lastTeleFX			= -9999;

	hiddenWeapon		= false;
	tipUp				= false;
	objectiveUp			= false;
 	teleportEntity		= NULL;
	lastKiller			= NULL;
	ResetDeathKillerFocus();
	teleportKiller		= -1;
 	leader				= false;

 	SetPrivateCameraView( NULL );
 
 	lastSnapshotSequence	= 0;
	netWeaponRaiseTime		= -1;
 
	if ( !gameLocal.isMultiplayer ) {
		// in MP we set isStrogg in UpdateModelSetup()
		isStrogg = spawnArgs.GetBool ( "strogg", "0" );
	}

 
 	aimClientNum		= -1;
	if ( mphud ) {
		mphud->HandleNamedEvent( "aim_fade" );
	}

 	isChatting = false;

	SetInitialHud();

	emote = PE_NONE;

	powerupEffectTime   = 0;
	powerupEffect		= NULL;
	powerupEffectType	= 0;
	hasteEffect			= NULL;
	flagEffect			= NULL;
	arenaEffect			= NULL;

	quadOverlay			= declManager->FindMaterial( spawnArgs.GetString( "mtr_quaddamage_overlay" ), false );
	hasteOverlay		= declManager->FindMaterial( spawnArgs.GetString( "mtr_haste_overlay" ), false );
	regenerationOverlay = declManager->FindMaterial( spawnArgs.GetString( "mtr_regeneration_overlay" ), false );
	invisibilityOverlay = declManager->FindMaterial( spawnArgs.GetString( "mtr_invisibility_overlay" ), false );
	powerUpOverlay		= NULL;

	if ( gameLocal.isMultiplayer && IsLocalClient() ) {
		if ( (gameLocal.mpGame.GetGameState()->GetMPGameState() != WARMUP) && gameLocal.mpGame.GetGameState()->GetMPGameState() != SUDDENDEATH ){
			if( gameLocal.gameType != GAME_TOURNEY || ((rvTourneyGameState*)(gameLocal.mpGame.GetGameState()))->GetArena( arena ).GetState() != AS_WARMUP && ((rvTourneyGameState*)(gameLocal.mpGame.GetGameState()))->GetArena( arena ).GetState() != AS_SUDDEN_DEATH )  {
				// don't clear notices while in warmup modes or sudden death
				GUIMainNotice( "" );
				GUIFragNotice( "" );
			}
		}

		if ( (gameLocal.mpGame.GetGameState()->GetMPGameState() == WARMUP) && vsMsgState ) {
			GUIMainNotice( "" );
			GUIFragNotice( "" );
		}
	}
	
	deathSkinTime		= 0;
	corpseSinkStartTime	= 0;
	deathStateHitch		= false;
	jumpDuringHitch = false;

	lastPickupTime = 0;

	if ( teamHealthRegenPending ) {
		assert( teamHealthRegen == NULL );
		teamHealthRegenPending = false;
		teamHealthRegen = PlayEffect( "fx_guard", renderEntity.origin, renderEntity.axis, true );
	}
	if ( teamAmmoRegenPending ) {
		assert( teamAmmoRegen == NULL );
		teamAmmoRegenPending = false;
		teamAmmoRegen = PlayEffect( "fx_ammoregen", renderEntity.origin, renderEntity.axis, true );
	}
	if ( teamDoublerPending ) {
		assert( teamDoubler == NULL );
		teamDoublerPending = false;
		teamDoubler = PlayEffect( "fx_doubler", renderEntity.origin, renderEntity.axis, true );
	}
	
	clientIdealWeaponPredictFrame = -1;
	serverReceiveEvent = false;
}

/*
===============
idPlayer::ProjectHeadOverlay
===============
*/
void idPlayer::ProjectHeadOverlay( const idVec3 &point, const idVec3 &dir, float size, const char *decal ) {

	if( clientHead ) {
		clientHead.GetEntity()->ProjectOverlay( point, dir, size, decal );
	}
}

/*
===============
idPlayer::GetCursorGUI
===============
*/
idUserInterface* idPlayer::GetCursorGUI( void ) {
	idStr temp;

	assert( !gameLocal.isMultiplayer || IsLocalClient() );
	if ( cursor ) {
		return cursor;
	}
	if ( spawnArgs.GetString( "cursor", "", temp ) ) {
		cursor = uiManager->FindGui( temp, true, gameLocal.isMultiplayer, gameLocal.isMultiplayer );
	}
	return cursor;
}

/*
==============
Player_ShouldServerAutoJoin

openQ4: MMREX auto-join policy on the server.  Bots always auto-join; humans
auto-join when they opted in via ui_autoJoin, or when the server requests
si_autoJoin or disallows spectators (si_spectators 0).  In the server-driven
case the listen server host honors si_ownerAutoJoin (default 1), matching
MuffMode's g_owner_auto_join.
==============
*/
static bool Player_ShouldServerAutoJoin( const idPlayer *player, const idDict *userInfo ) {
	if ( player == NULL ) {
		return false;
	}
	if ( player->IsFakeClient() || ( !gameLocal.isClient && botManager.IsBot( player->entityNumber ) ) ) {
		return true;
	}
	if ( userInfo != NULL && userInfo->GetBool( "ui_autoJoin", "0" ) ) {
		return true;
	}
	const bool serverAutoJoin = gameLocal.serverInfo.GetBool( "si_autoJoin", "0" ) ||
		!gameLocal.serverInfo.GetBool( "si_spectators", "1" );
	if ( !serverAutoJoin ) {
		return false;
	}
	const bool isListenHost = !gameLocal.isClient && gameLocal.isListenServer &&
		player->entityNumber == gameLocal.localClientNum;
	if ( isListenHost && !gameLocal.serverInfo.GetBool( "si_ownerAutoJoin", "1" ) ) {
		return false;
	}
	return true;
}

/*
==============
Player_ShouldLocalClientAutoJoin

openQ4: client-side counterpart of Player_ShouldServerAutoJoin used to suppress
the initial Welcome menu when client or server auto-join applies.
==============
*/
static bool Player_ShouldLocalClientAutoJoin( void ) {
	if ( cvarSystem->GetCVarBool( "ui_autoJoin" ) ) {
		return true;
	}
	const bool serverAutoJoin = gameLocal.serverInfo.GetBool( "si_autoJoin", "0" ) ||
		!gameLocal.serverInfo.GetBool( "si_spectators", "1" );
	if ( !serverAutoJoin ) {
		return false;
	}
	if ( gameLocal.isListenServer && !gameLocal.serverInfo.GetBool( "si_ownerAutoJoin", "1" ) ) {
		return false;
	}
	return true;
}

/*
==============
idPlayer::Spawn

Prepare any resources used by the player.
==============
*/
void idPlayer::Spawn( void ) {
	idStr		temp;
	idBounds	bounds;
	bool		startupLoadoutApplied = false;

	if ( entityNumber >= MAX_CLIENTS && !IsFakeClient() ) {
		gameLocal.Error( "entityNum > MAX_CLIENTS for player.  Player may only be spawned with a client." );
	}

	// allow thinking during cinematics
	cinematic = true;

	if ( gameLocal.isMultiplayer ) {
		// always start in spectating state waiting to be spawned in
		// do this before SetClipModel to get the right bounding box
		spectating = true;
		idDict *userInfo = GetUserInfo();
		// openQ4 (MMREX): preserve a player's established join choice across map
		// changes so finishing a match and loading the next map never kicks
		// active players back to spectator or re-opens the Welcome menu.
		const bool alreadyJoinedServer = !gameLocal.isClient && userInfo != NULL && userInfo->GetBool( "ui_joined", "0" );
		const bool alreadyJoinedLocal = IsLocalClient() && cvarSystem->GetCVarBool( "ui_joined" );
		const bool autoJoinLocal = IsLocalClient() && Player_ShouldLocalClientAutoJoin();
		initialJoinPending = !gameLocal.isClient && !IsFakeClient() && !alreadyJoinedServer;
		initialJoinSpectateApplied = alreadyJoinedServer;
		initialJoinMenuPending = IsLocalClient() && !alreadyJoinedLocal && !autoJoinLocal;
		if ( initialJoinPending ) {
			const bool autoJoin = Player_ShouldServerAutoJoin( this, userInfo );
			if ( autoJoin ) {
				userInfo->SetBool( "ui_joined", true );
				userInfo->Set( "ui_spectate", "Play" );
				if ( gameLocal.IsTeamGame() && !botManager.IsBot( entityNumber ) &&
					!IsFakeClient() && !gameLocal.mpGame.IsArenaCampaignMatch() ) {
					const int picked = gameLocal.mpGame.AutoJoinTeam();
					userInfo->Set( "ui_team", picked == TEAM_STROGG ? "Strogg" : "Marine" );
				}
			} else if ( userInfo->GetNumKeyVals() > 0 ) {
				userInfo->SetBool( "ui_joined", false );
				userInfo->Set( "ui_spectate", "Spectate" );
				wantSpectate = true;
			} else {
				wantSpectate = true;
			}
		} else if ( alreadyJoinedServer ) {
			const bool spec = ( idStr::Icmp( userInfo->GetString( "ui_spectate" ), "Spectate" ) == 0 );
			wantSpectate = spec;
			if ( !spec ) {
				forceRespawn = true;
			}
		}
		if ( initialJoinMenuPending ) {
			cvarSystem->SetCVarBool( "ui_joined", false );
			cvarSystem->SetCVarString( "ui_spectate", "Spectate" );
		} else if ( IsLocalClient() && !alreadyJoinedLocal && autoJoinLocal ) {
			cvarSystem->SetCVarBool( "ui_joined", true );
			cvarSystem->SetCVarString( "ui_spectate", "Play" );
		}
	} else {
		initialJoinPending = false;
		initialJoinSpectateApplied = false;
		initialJoinMenuPending = false;
	}

	// set our collision model
	physicsObj.SetSelf( this );
	SetClipModel( );
	physicsObj.SetMass( spawnArgs.GetFloat( "mass", "100" ) );
	physicsObj.SetContents( CONTENTS_BODY | (use_combat_bbox?CONTENTS_SOLID:0) );
	physicsObj.SetClipMask( MASK_PLAYERSOLID );
	SetPhysics( &physicsObj );
	InitAASLocation();
	
	skin = renderEntity.customSkin;

	// only the local player needs guis
	// for server netdemos that have no local player, we use demo_* guis in idGameLocal
	if ( !gameLocal.isMultiplayer || IsLocalClient() ) {
		
		// load HUD
		hud = NULL;
		mphud = NULL;
 		
		overlayHud = NULL;
		overlayHudTime = 0;
		
		objectiveSystem = NULL;

		if ( spawnArgs.GetString( "hud", "", temp ) ) {
			hud = uiManager->FindGui( temp, true, false, true );
		} else {
			gameLocal.Warning( "idPlayer::Spawn() - No hud for player." );
		}

		if ( gameLocal.isMultiplayer ) {
			if ( spawnArgs.GetString( "mphud", "", temp ) ) {
				mphud = uiManager->FindGui( temp, true, false, true );
			} else {
				gameLocal.Warning( "idPlayer::Spawn() - No MP hud overlay while in MP.");
			}
		}

		if ( hud ) {
			hud->Activate( true, gameLocal.time );
		}

		if ( mphud ) {
			mphud->Activate( true, gameLocal.time );
		}

		// load cursor
		GetCursorGUI();
		if ( cursor ) {
			cursor->Activate( true, gameLocal.time );
		}
		
		// Load 

		if ( spawnArgs.GetString ( "cinematicHud", "", temp ) ) {
			cinematicHud = uiManager->FindGui( temp, true, false, true );
		}

		if ( !gameLocal.isMultiplayer ) {
			objectiveSystem = uiManager->FindGui( spawnArgs.GetString( "wristcomm", "guis/wristcomm.gui" ), true, false, true );
			objectiveSystemOpen = false;
#ifdef _XENON
			g_ObjectiveSystemOpen = objectiveSystemOpen;
#endif
		}

		// clear votes
		// if we want to display current votes that were started before a player was connected
		// but are still being voted on, this should check the current vote and update the gui appropriately
		gameLocal.mpGame.ClearVote( entityNumber );
	}

	// openQ4: never carry a live hit marker across a spawn
	rvHitMarker::Clear();

	// load the armor sound feedback
	declManager->FindSound( "player_sounds_hitArmor" );

	animator.RemoveOriginOffset( true );

	// initialize user info related settings
	// on server, we wait for the userinfo broadcast, as this controls when the player is initially spawned in game
	// ocassionally, a race condition may mark a client in-game before he is spawned, if this is the case, parse the userinfo here
	if ( (gameLocal.isClient || IsLocalClient() ) || (gameLocal.isServer && gameLocal.mpGame.IsInGame( entityNumber ) ) ) {
		UserInfoChanged();
	}

	// create combat collision hull for exact collision detection
	SetCombatModel();

	// init the damage effects
	playerView.SetPlayerEntity( this );

	// supress model in non-player views, but allow it in mirrors and remote views
	renderEntity.suppressSurfaceInViewID = entityNumber+1;

	// don't project shadow on self or weapon
	renderEntity.noSelfShadow = true;

	if( gameLocal.isMultiplayer ) {
		if( clientHead ) {
			clientHead->GetRenderEntity()->suppressSurfaceInViewID = entityNumber + 1;
			clientHead->GetRenderEntity()->noSelfShadow = true;
		}
	} else {
		idAFAttachment *headEnt = head.GetEntity();
		if ( headEnt ) {
			headEnt->GetRenderEntity()->suppressSurfaceInViewID = entityNumber+1;
			headEnt->GetRenderEntity()->noSelfShadow = true;
		}
	}

	if ( gameLocal.isMultiplayer ) {
		Init();
 		Hide();	// properly hidden if starting as a spectator

		// Normally idPlayer::Move() gets called to set the contents to 0, but we don't call
		// move on players not in our snap, so we need to set it manually here.
		bool inOtherInstance = gameLocal.isClient && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() != instance;
		if( inOtherInstance ) {
			physicsObj.SetContents( 0 );
			physicsObj.SetMovementType( PM_SPECTATOR );
			physicsObj.SetClipMask( MASK_DEADSOLID );
		}

		if ( !gameLocal.isClient ) {
			// set yourself ready to spawn. idMultiplayerGame will decide when/if appropriate and call SpawnFromSpawnSpot
			SetupWeaponEntity( );
			SpawnFromSpawnSpot( );
			spectator = entityNumber;
			forceRespawn = true;
			if ( wantSpectate ) {
				SetSpectateOrigin();
			}
			assert( spectating );
		}
	} else {
 		SetupWeaponEntity( );
		SpawnFromSpawnSpot( );
	}

	// trigger playtesting item gives, if we didn't get here from a previous level
	// the devmap key will be set on the first devmap, but cleared on any level
	// transitions
	if ( !gameLocal.isMultiplayer && gameLocal.serverInfo.FindKey( "devmap" ) ) {
		// fire a trigger with the name "devmap"
		idEntity *ent = gameLocal.FindEntity( "devmap" );
		if ( ent ) {
			BeginStartupLoadout();
			ent->ActivateTargets( this );
			EndStartupLoadout();
			startupLoadoutApplied = true;
		}
	}
	
	if ( gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) ) {
		hiddenWeapon = true;
		if ( weapon ) {
			weapon->LowerWeapon();
		}
		idealWeapon = SlotForWeapon( "weapon_blaster" ); 
		Event_DisableWeapon();
	} else {
		hiddenWeapon = false;
	}

	if ( startupLoadoutApplied ) {
		SetCurrentWeaponReady();
	}
	
	if ( hud ) {
		UpdateHudWeapon( );
		hud->StateChanged( gameLocal.time );
	}

	tipUp = false;
	objectiveUp = false;

	aiManager.AddTeammate( this );

	if ( inventory.levelTriggers.Num() ) {
		PostEventMS( &EV_Player_LevelTrigger, 0 );
	}

	// ddynerman: defaults for these values are the single player fall deltas
	fatalFallDelta = spawnArgs.GetFloat("fatal_fall_delta", "65");
	hardFallDelta = spawnArgs.GetFloat("hard_fall_delta", "45");
	softFallDelta = spawnArgs.GetFloat("soft_fall_delta", "30");
	noFallDelta = spawnArgs.GetFloat("no_fall_delta", "7");

	// precache decls
	PrecacheSpawnDecls();

	gibSkin = declManager->FindSkin( spawnArgs.GetString( "skin_gibskin" ) );

	// Skil levels
	dynamicProtectionScale = 1.0f;
	if ( !gameLocal.isMultiplayer ) {
		if ( g_skill.GetInteger() < 2 ) {
			if ( health < 25 ) {
				health = 25;
			}
		} else {
			//g_armorProtection.SetFloat( ( g_skill.GetInteger() < 2 ) ? 0.4f : 0.2f );
		}
	}
	
	// Powerup joints?
	if ( spawnArgs.GetString ( "powerup_effect_joints", "", temp ) ) {
		animator.GetJointList ( temp, powerupEffectJoints );
	}

	// RAVEN BEGIN
	// mekberg: allow disabling of objectives during non-cinematic time periods
	objectivesEnabled = true;

	// mekberg: new objectives are suppressed until this event is processed
	PostEventMS( &EV_Player_AllowNewObjectives, 5000 );
	tourneyStatus = PTS_UNKNOWN;

	predictionOriginError	= vec3_zero;
	predictionAnglesError	= ang_zero;

	// zero out view angles when we spawn ourselves in MP - the server will send down
	// the correct ones (only zero if our input is still zero'd)
	if( gameLocal.isClient && IsLocalClient() && usercmd.angles[ 0 ] == 0 && usercmd.angles[ 1 ] == 0 && usercmd.angles[ 2 ] == 0 ) {
		deltaViewAngles = ang_zero;
	}
//RITUAL BEGIN
	carryOverCurrentWeapon = currentWeapon;
	inventory.carryOverWeapons = 0;
//RITUAL END

	// The local player's retained gameplay documents load now, inside the
	// level load, so their first use builds nothing.
	PrecacheWeaponWheelGui();
	if ( gameLocal.isMultiplayer ) {
		PrecacheQuickChatGui();
	}
	PrecacheHudPresentation();
}

/*
==============
idPlayer::PrecacheHudPresentation

The crosshair, hit marker and damage numbers the game draws itself
(rvHudPrimitives) each draw through a retained view of the HUD artwork. A view
built on its first draw held that frame, so the first damage number of a match
stalled the client mid-fight. A client sends the server no commands while a
frame stalls: the server's copy of its aim stood still while it turned, and
after MAX_USERCMD_DUPLICATION repeated commands the server let go of the
attack. The local player builds the views as it spawns, inside the level load
on a listen server (a joining client spawns with its first snapshot). They
last until the next level load, through respawns and spectating.
==============
*/
void idPlayer::PrecacheHudPresentation( void ) {
	if ( gameLocal.localClientNum < 0 || entityNumber != gameLocal.localClientNum ) return;
	if ( !cvarSystem->GetCVarBool( "ui_retained" ) ) return;
	// The animated crosshair draws the hit marker itself.
	if ( rvAnimatedCrosshair::Enabled() ) {
		uiManager->PrecacheHudPrimitives( "native/crosshair" );
	} else if ( hud_hitMarker.GetBool() ) {
		uiManager->PrecacheHudPrimitives( "native/hit-marker" );
	}
	if ( gameLocal.isMultiplayer ) {
		if ( hud_damageNumbers.GetInteger() > DAMAGENUMBERS_OFF ) {
			uiManager->PrecacheHudPrimitives( "native/damage-numbers" );
		}
		if ( hud_scorePlums.GetBool() ) {
			uiManager->PrecacheHudPrimitives( "native/score-plums" );
		}
	}
}

/*
==============
idPlayer::~idPlayer()

Release any resources used by the player.
==============
*/
idPlayer::~idPlayer() {
	FreeVRBody();
	if ( vrBodyRest != NULL ) {
		Mem_Free16( vrBodyRest );
	}
	if ( vrBodyJoints != NULL ) {
		Mem_Free16( vrBodyJoints );
	}
	FreeClassicHookPresentation();
	FreeWeaponWheelGui();
	FreeQuickChatGui();
	FreeStatusBar();
	if( gameLocal.mpGame.GetGameState() ) {
		gameLocal.mpGame.GetGameState()->ClientDisconnect( this );
	}

	delete weaponViewModel;
	delete weaponWorldModel;
	delete weapon;
	delete aasSensor;
	
	SetPhysics( NULL );
}

/*
===========
idPlayer::Save
===========
*/
void idPlayer::Save( idSaveGame *savefile ) const {
	int i;
	int packedFlags;

	savefile->WriteUsercmd( usercmd );

	playerView.Save( savefile );

	savefile->WriteBool( noclip );
	savefile->WriteBool( godmode );
	savefile->WriteInt ( godmodeDamage );	
	savefile->WriteBool( undying );

	// don't save spawnAnglesSet, since we'll have to reset them after loading the savegame
	savefile->WriteAngles( spawnAngles );
	savefile->WriteAngles( viewAngles );
	savefile->WriteAngles( cmdAngles );

	savefile->WriteInt( buttonMask );
	savefile->WriteInt( oldButtons );
 	savefile->WriteInt( oldFlags );

	savefile->WriteInt( lastHitTime );
 	savefile->WriteInt( 0 );
	savefile->WriteInt( lastSavingThrowTime );

	// idBoolFields don't need to be saved, just re-linked in Restore
	packedFlags = 0;
	packedFlags |= pfl.forward ? BIT( 0 ) : 0;
	packedFlags |= pfl.backward ? BIT( 1 ) : 0;
	packedFlags |= pfl.strafeLeft ? BIT( 2 ) : 0;
	packedFlags |= pfl.strafeRight ? BIT( 3 ) : 0;
	packedFlags |= pfl.attackHeld ? BIT( 4 ) : 0;
	packedFlags |= pfl.weaponFired ? BIT( 5 ) : 0;
	packedFlags |= pfl.jump ? BIT( 6 ) : 0;
	packedFlags |= pfl.crouch ? BIT( 7 ) : 0;
	packedFlags |= pfl.onGround ? BIT( 8 ) : 0;
	packedFlags |= pfl.onLadder ? BIT( 9 ) : 0;
	packedFlags |= pfl.dead ? BIT( 10 ) : 0;
	packedFlags |= pfl.run ? BIT( 11 ) : 0;
	packedFlags |= pfl.pain ? BIT( 12 ) : 0;
	packedFlags |= pfl.hardLanding ? BIT( 13 ) : 0;
	packedFlags |= pfl.softLanding ? BIT( 14 ) : 0;
	packedFlags |= pfl.reload ? BIT( 15 ) : 0;
	packedFlags |= pfl.teleport ? BIT( 16 ) : 0;
	packedFlags |= pfl.turnLeft ? BIT( 17 ) : 0;
	packedFlags |= pfl.turnRight ? BIT( 18 ) : 0;
	packedFlags |= pfl.hearingLoss ? BIT( 19 ) : 0;
	packedFlags |= pfl.objectiveFailed ? BIT( 20 ) : 0;
	packedFlags |= pfl.noFallingDamage ? BIT( 21 ) : 0;
	savefile->WriteInt( packedFlags );

	inventory.Save( savefile );
	
	//weapon->Save( savefile );								// Don't save this

	weaponViewModel.Save( savefile );
	weaponWorldModel.Save ( savefile );
	// weaponDef restore = weaponDef = GetWeaponDef ( currentWeapon );

 	savefile->WriteUserInterface( hud, false );
//	savefile->WriteUserInterface( mphud, false );			// Don't save MP stuff
 	savefile->WriteUserInterface( objectiveSystem, false );
	savefile->WriteUserInterface( cinematicHud, false );
	savefile->WriteBool( objectiveSystemOpen );
	savefile->WriteBool( disableHud );

	savefile->WriteInt( lastDmgTime );
	savefile->WriteInt( deathClearContentsTime );
	savefile->WriteInt( corpseSinkStartTime );
 	savefile->WriteBool( doingDeathSkin );
 	savefile->WriteInt( nextHealthPulse );
 	savefile->WriteInt( nextArmorPulse );
 	savefile->WriteBool( hiddenWeapon );

//	savefile->WriteInt( spectator );						// Don't save MP stuff

//	savefile->WriteBool( scoreBoardOpen );					// Don't save MP stuff
//	savefile->WriteBool( tourneyBracketsOpen );				// Don't save MP stuff
//	savefile->WriteBool( forceScoreBoard );					// Don't save MP stuff
//	savefile->WriteBool( forceRespawn );					// Don't save MP stuff

//	savefile->WriteBool( spectating );						// Don't save MP stuff
//	savefile->WriteBool( lastHitToggle );					// Don't save MP stuff
//	savefile->WriteBool( forcedReady );						// Don't save MP stuff
//	savefile->WriteBool( wantSpectate );					// Don't save MP stuff

// 	savefile->WriteBool( weaponGone );						// Don't save MP stuff
// 	savefile->WriteBool( useInitialSpawns );				// Don't save MP stuff
// 	savefile->WriteBool( isLagged );						// Don't save MP stuff
// 	savefile->WriteBool( isChatting );						// Don't save MP stuff

// 	savefile->WriteInt( lastSpectateTeleport );				// Don't save MP stuff
// 	savefile->WriteInt( latchedTeam );						// Don't save MP stuff
// 	savefile->WriteInt( spawnedTime );						// Don't save MP stuff

//	teleportEntity.Save( savefile );						// Don't save MP stuff
// 	savefile->WriteInt( teleportKiller );					// Don't save MP stuff

	savefile->WriteInt( minRespawnTime );
	savefile->WriteInt( maxRespawnTime );

	savefile->WriteVec3( firstPersonViewOrigin );
	savefile->WriteMat3( firstPersonViewAxis );

	// don't bother saving dragEntity or aasSensor since it's a dev tool
	savefile->WriteVec3( intentDir );

	savefile->WriteFloat ( vehicleCameraDist );

	savefile->WriteJoint( hipJoint );
	savefile->WriteJoint( chestJoint );
 	savefile->WriteJoint( headJoint );

	savefile->WriteStaticObject( physicsObj );

 	savefile->WriteInt( aasLocation.Num() );
 	for( i = 0; i < aasLocation.Num(); i++ ) {
 		savefile->WriteInt( aasLocation[ i ].areaNum );
 		savefile->WriteVec3( aasLocation[ i ].pos );
 	}

	savefile->WriteString( modelName );	// cnicholson: Added unsaved var
	// TOSAVE: const idDict*			modelDict
    
	savefile->WriteInt( bobFoot );
	savefile->WriteFloat( bobFrac );
	savefile->WriteFloat( bobfracsin );
	savefile->WriteInt( bobCycle );
	savefile->WriteFloat( xyspeed );
	savefile->WriteInt( stepUpTime );
	savefile->WriteFloat( stepUpDelta );
	savefile->WriteFloat( idealLegsYaw );
	savefile->WriteFloat( legsYaw );
 	savefile->WriteBool( legsForward );
	savefile->WriteFloat( oldViewYaw );
	savefile->WriteAngles( viewBobAngles );
	savefile->WriteVec3( viewBob );
	savefile->WriteInt( landChange );
	savefile->WriteInt( landTime );

	savefile->WriteFloat( fatalFallDelta );
	savefile->WriteFloat( hardFallDelta );
	savefile->WriteFloat( softFallDelta );
	savefile->WriteFloat( noFallDelta );

	savefile->WriteInt( currentWeapon );
	savefile->WriteInt( idealWeapon );
	savefile->WriteInt( previousWeapon );
 	savefile->WriteInt( weaponSwitchTime );
	savefile->WriteBool( weaponEnabled );

	savefile->WriteBool ( flashlightOn);
	savefile->WriteBool ( zoomed );

	savefile->WriteBool( reloadModel );

	savefile->WriteSkin( skin );
	savefile->WriteSkin( powerUpSkin );
	savefile->WriteSkin( gibSkin );

	savefile->WriteInt( numProjectilesFired );
	savefile->WriteInt( numProjectileHits );

 	savefile->WriteBool( airless );
	savefile->WriteInt( airTics );
	savefile->WriteInt( lastAirDamage );

// openQ4 BEGIN
	savefile->WriteInt( (int)previousWaterLevel );
	savefile->WriteInt( previousWaterType );
	savefile->WriteInt( nextLiquidSurfaceSoundTime );
	savefile->WriteInt( nextLiquidDamageTime );
	savefile->WriteInt( drownDamage );
// openQ4 END

	savefile->WriteBool( gibDeath );
	savefile->WriteBool( gibsLaunched );
	savefile->WriteVec3( gibDir );

	savefile->WriteBool( isStrogg );

	savefile->WriteInterpolate( zoomFov );
	savefile->WriteInterpolate( centerView );
 	savefile->WriteBool( fxFov );

	savefile->WriteFloat( influenceFov );
	savefile->WriteInt( influenceActive );
	savefile->WriteObject( influenceEntity );
	savefile->WriteMaterial( influenceMaterial );
	savefile->WriteFloat( influenceRadius );
 	savefile->WriteSkin( influenceSkin );

	savefile->WriteObject( privateCameraView );

	for( i = 0; i < NUM_LOGGED_VIEW_ANGLES; i++ ) {
		savefile->WriteAngles( loggedViewAngles[ i ] );
	}
	for( i = 0; i < NUM_LOGGED_ACCELS; i++ ) {
		savefile->WriteInt( loggedAccel[ i ].time );
		savefile->WriteVec3( loggedAccel[ i ].dir );
	}
	savefile->WriteInt( currentLoggedAccel );

	savefile->WriteUserInterface( focusUI, false );
	savefile->WriteInt( focusTime );
	savefile->WriteInt ( focusType );
	focusEnt.Save ( savefile );
	savefile->WriteUserInterface( focusBrackets, false );
	savefile->WriteInt( focusBracketsTime );

 	talkingNPC.Save( savefile );

	extraProjPassEntity.Save( savefile );

	savefile->WriteInt( talkCursor );
	savefile->WriteUserInterface( cursor, false );

	savefile->WriteUserInterface( overlayHud, false );
	savefile->WriteInt ( overlayHudTime );

	savefile->WriteBool( targetFriendly );

	savefile->WriteInt( oldMouseX );
	savefile->WriteInt( oldMouseY );

 	savefile->WriteBool( tipUp );
 	savefile->WriteBool( objectiveUp );

	savefile->WriteFloat( dynamicProtectionScale );
	savefile->WriteInt( lastDamageDef );
	savefile->WriteVec3( lastDamageDir );
	savefile->WriteInt( lastDamageLocation );

	savefile->WriteInt( predictedFrame );
	savefile->WriteVec3( predictedOrigin );
	savefile->WriteAngles( predictedAngles );
	savefile->WriteBool( predictedUpdated );
	savefile->WriteVec3( predictionOriginError );
	savefile->WriteAngles( predictionAnglesError );
	savefile->WriteInt( predictionErrorTime );

//	savefile->WriteBool( ready );					// Don't save MP stuff
// 	savefile->WriteBool( respawning );				// Don't save MP stuff
// 	savefile->WriteBool( leader );					// Don't save MP stuff
// 	savefile->WriteBool( weaponCatchup );			// Don't save MP stuff
//	savefile->WriteBool( isTelefragged );			// Don't save MP stuff

//	savefile->WriteInt( lastSpectateChange );		// Don't save MP stuff
// 	savefile->WriteInt( lastTeleFX );				// Don't save MP stuff
//	savefile->WriteInt( lastSnapshotSequence );		// Don't save MP stuff

//	savefile->WriteInt( aimClientNum );				// Don't save MP stuff

//	lastImpulsePlayer->Save( savefile );			// Don't save MP stuff

//	savefile->WriteInt( arena );					// Don't save MP stuff

//	savefile->WriteInt( connectTime );				// Don't save MP stuff
//	savefile->WriteInt( mutedPlayers );				// Don't save MP stuff
//	savefile->WriteInt( friendPlayers );			// Don't save MP stuff

//	savefile->WriteInt( rank );						// Don't save MP stuff

	savefile->WriteInt( lastImpulseTime );
	bossEnemy.Save( savefile );						// cnicholson: Added unsaved var

	// TOSAVE: const idDeclEntityDef*	cachedWeaponDefs [ MAX_WEAPONS ];	// cnicholson: Save these?
	// TOSAVE: const idDeclEntityDef*	cachedPowerupDefs [ POWERUP_MAX ];

	savefile->WriteBool( weaponChangeIconsUp );		// cnicholson: Added unsaved var

	// mekberg: added
	savefile->WriteBool( showNewObjectives );
	savefile->WriteBool( objectivesEnabled );

	savefile->WriteBool( flagCanFire );
	
	// TOSAVE: const idDeclEntityDef*	cachedWeaponDefs [ MAX_WEAPONS ];	// cnicholson: Save these?
	// TOSAVE: const idDeclEntityDef*	cachedPowerupDefs [ POWERUP_MAX ];

#ifndef _XENON
 	if ( hud ) {
		// Save notifications mutate the HUD after its payload was written.
		savefile->InvalidateUserInterface( hud );
		hud->SetStateString( "message", common->GetLocalizedString( "#str_102916" ) );
		hud->HandleNamedEvent( "Message" );
 	}
#endif
}

/*
===========
idPlayer::Restore
===========
*/
void idPlayer::Restore( idRestoreGame *savefile ) {
	FreeStatusBar();
	int	  i;
	int   num;
	int   packedFlags;

	savefile->ReadUsercmd( usercmd );

	playerView.Restore( savefile );

	savefile->ReadBool( noclip );
	savefile->ReadBool( godmode );
	savefile->ReadInt ( godmodeDamage );	
	savefile->ReadBool( undying );

	savefile->ReadAngles( spawnAngles );
	savefile->ReadAngles( viewAngles );
	savefile->ReadAngles( cmdAngles );

 	memset( usercmd.angles, 0, sizeof( usercmd.angles ) );
	// openQ4 VR: with its angles cleared the saved command aims nothing, tracked or not
	usercmd.buttons &= ~BUTTON_VRAIM;
	SetViewAngles( viewAngles );
	spawnAnglesSet = true;
	// openQ4 VR: a restored seat faces the vehicle's eye, as boarding does
	// (FaceVRVehicleSeat). Its facing was never saved, and deltaViewAngles in a
	// vehicle carries the bind master's turns, which are no facing at all; a
	// load takes the headset's body yaw again from the first usercmd, so the
	// seat waits for that (UpdateVRVehicleFrame)
	vrVehicleDeltaYaw = deltaViewAngles.yaw;
	vrVehicleYawValid = false;
	vrVehicleSeatPending = true;
	vrRoomScaleStepTime = -1;

	savefile->ReadInt( buttonMask );
 	savefile->ReadInt( oldButtons );
 	savefile->ReadInt( oldFlags );

 	usercmd.flags = 0;
 	oldFlags = 0;
	if ( entityNumber == gameLocal.localClientNum ) {
		ResetOpenQ4TestInput();
	}

	savefile->ReadInt( lastHitTime );
	int foo;
 	savefile->ReadInt( foo );
	savefile->ReadInt( lastSavingThrowTime );

	if ( savefile->GetOpenQ4SaveGameCompatibilityVersion() >= OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION ) {
		savefile->ReadInt( packedFlags );
		pfl.forward = ( packedFlags & BIT( 0 ) ) != 0;
		pfl.backward = ( packedFlags & BIT( 1 ) ) != 0;
		pfl.strafeLeft = ( packedFlags & BIT( 2 ) ) != 0;
		pfl.strafeRight = ( packedFlags & BIT( 3 ) ) != 0;
		pfl.attackHeld = ( packedFlags & BIT( 4 ) ) != 0;
		pfl.weaponFired = ( packedFlags & BIT( 5 ) ) != 0;
		pfl.jump = ( packedFlags & BIT( 6 ) ) != 0;
		pfl.crouch = ( packedFlags & BIT( 7 ) ) != 0;
		pfl.onGround = ( packedFlags & BIT( 8 ) ) != 0;
		pfl.onLadder = ( packedFlags & BIT( 9 ) ) != 0;
		pfl.dead = ( packedFlags & BIT( 10 ) ) != 0;
		pfl.run = ( packedFlags & BIT( 11 ) ) != 0;
		pfl.pain = ( packedFlags & BIT( 12 ) ) != 0;
		pfl.hardLanding = ( packedFlags & BIT( 13 ) ) != 0;
		pfl.softLanding = ( packedFlags & BIT( 14 ) ) != 0;
		pfl.reload = ( packedFlags & BIT( 15 ) ) != 0;
		pfl.teleport = ( packedFlags & BIT( 16 ) ) != 0;
		pfl.turnLeft = ( packedFlags & BIT( 17 ) ) != 0;
		pfl.turnRight = ( packedFlags & BIT( 18 ) ) != 0;
		pfl.hearingLoss = ( packedFlags & BIT( 19 ) ) != 0;
		pfl.objectiveFailed = ( packedFlags & BIT( 20 ) ) != 0;
		pfl.noFallingDamage = ( packedFlags & BIT( 21 ) ) != 0;
	} else {
		savefile->Read( &pfl, sizeof( pfl ) );
	}

	inventory.Restore( savefile );
	// openQ4: the objectives completed on this map, which the inventory does
	// not save: CompleteObjective keeps their titles among spawnArgs.
	for ( int done = 0; ; done++ ) {
		const idKeyValue *title = spawnArgs.FindKey( va( "openq4_objectiveDone%d", done ) );
		if ( title == NULL ) {
			break;
		}
		idObjectiveInfo completed;
		completed.title = title->GetValue();
		inventory.completedObjectives.Append( completed );
	}

	assert( !weapon );

	weaponViewModel.Restore( savefile );	
	weaponWorldModel.Restore( savefile );	

 	savefile->ReadUserInterface( hud, &spawnArgs );	
	assert( !mphud );									// Don't save MP stuff
	savefile->ReadUserInterface( objectiveSystem, &spawnArgs );
	savefile->ReadUserInterface( cinematicHud, &spawnArgs );
	savefile->ReadBool( objectiveSystemOpen );

#ifdef _XENON
	g_ObjectiveSystemOpen = objectiveSystemOpen;
#endif

	objectiveButtonReleased = false;
	savefile->ReadBool( disableHud );					// cnicholson: Added unrestored var

	savefile->ReadInt( lastDmgTime );
	savefile->ReadInt( deathClearContentsTime );
	savefile->ReadInt( corpseSinkStartTime );
 	savefile->ReadBool( doingDeathSkin );
 	savefile->ReadInt( nextHealthPulse );
 	savefile->ReadInt( nextArmorPulse );
 	savefile->ReadBool( hiddenWeapon );

	assert( !spectator );								// Don't save MP stuff

	assert( !scoreBoardOpen );							// Don't save MP stuff
	assert( !forceScoreBoard );							// Don't save MP stuff
	assert( !forceRespawn );							// Don't save MP stuff

	assert( !spectating );								// Don't save MP stuff
	assert( !lastHitToggle );							// Don't save MP stuff
	assert( !forcedReady );								// Don't save MP stuff
	assert( !wantSpectate );							// Don't save MP stuff

 	assert( !weaponGone );								// Don't save MP stuff
 	assert( !useInitialSpawns );						// Don't save MP stuff
 	assert( !isLagged );								// Don't save MP stuff
 	assert( !isChatting );								// Don't save MP stuff

	assert( !lastSpectateTeleport );					// Don't save MP stuff
 	assert( latchedTeam == -1 );						// Don't save MP stuff
 	assert( !spawnedTime );								// Don't save MP stuff

	assert( !teleportEntity );							// Don't save MP stuff
 	assert( teleportKiller == -1 );						// Don't save MP stuff

	savefile->ReadInt( minRespawnTime );
	savefile->ReadInt( maxRespawnTime );

	savefile->ReadVec3( firstPersonViewOrigin );
	savefile->ReadMat3( firstPersonViewAxis );
	ResetPresentationViewState();

	// don't bother restoring dragEntity since it's a dev tool
 	dragEntity.Clear();
	savefile->ReadVec3( intentDir );

	savefile->ReadFloat ( vehicleCameraDist );

	savefile->ReadJoint( hipJoint );
	savefile->ReadJoint( chestJoint );
 	savefile->ReadJoint( headJoint );

	savefile->ReadPhysicsObject( physicsObj, this );
 	RestorePhysics( &physicsObj );

 	savefile->ReadInt( num );
	if ( num < 0 || num > MAX_SAVEGAME_AAS_LOCATIONS ) {
		savefile->Error( "idPlayer::Restore: invalid AAS location count %d", num );
	}
 	aasLocation.SetGranularity( 1 );
 	aasLocation.SetNum( num );
 	for( i = 0; i < num; i++ ) {
 		savefile->ReadInt( aasLocation[ i ].areaNum );
 		savefile->ReadVec3( aasLocation[ i ].pos );
 	}

	savefile->ReadString( modelName );	// cnicholson: Added unrestored var
	// TORESTORE: const idDict*			modelDict

	savefile->ReadInt( bobFoot );
	savefile->ReadFloat( bobFrac );
	savefile->ReadFloat( bobfracsin );
	savefile->ReadInt( bobCycle );
	savefile->ReadFloat( xyspeed );
	savefile->ReadInt( stepUpTime );
	savefile->ReadFloat( stepUpDelta );
	savefile->ReadFloat( idealLegsYaw );
	savefile->ReadFloat( legsYaw );
 	savefile->ReadBool( legsForward );
	savefile->ReadFloat( oldViewYaw );
	savefile->ReadAngles( viewBobAngles );
	savefile->ReadVec3( viewBob );
	savefile->ReadInt( landChange );
	savefile->ReadInt( landTime );

	savefile->ReadFloat( fatalFallDelta );
	savefile->ReadFloat( hardFallDelta );
	savefile->ReadFloat( softFallDelta );
	savefile->ReadFloat( noFallDelta );

	savefile->ReadInt( currentWeapon );
	savefile->ReadInt( idealWeapon );
	savefile->ReadInt( previousWeapon );
 	savefile->ReadInt( weaponSwitchTime );
	savefile->ReadBool( weaponEnabled );

	savefile->ReadBool ( flashlightOn );
	savefile->ReadBool ( zoomed );

	savefile->ReadBool ( reloadModel );

	savefile->ReadSkin( skin );
	savefile->ReadSkin( powerUpSkin );
	savefile->ReadSkin( gibSkin );

	savefile->ReadInt( numProjectilesFired );
	savefile->ReadInt( numProjectileHits );

 	savefile->ReadBool( airless );
	savefile->ReadInt( airTics );
	savefile->ReadInt( lastAirDamage );

// openQ4 BEGIN
	// Liquid support arrived with v3; a v2 payload keeps the spawned defaults.
	nextLiquidSurfaceSoundTime = 0;
	if ( savefile->GetOpenQ4SaveGameCompatibilityVersion() >= OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION ) {
		savefile->ReadInt( (int &)previousWaterLevel );
		savefile->ReadInt( previousWaterType );
		nextLiquidSurfaceSoundTime = 0;
		if ( savefile->HasOpenQ4PlayerLiquidSoundSaveField() ) {
			savefile->ReadInt( nextLiquidSurfaceSoundTime );
		}
		savefile->ReadInt( nextLiquidDamageTime );
		savefile->ReadInt( drownDamage );
	}
// openQ4 END

	savefile->ReadBool( gibDeath );
	savefile->ReadBool( gibsLaunched );
	savefile->ReadVec3( gibDir );

	savefile->ReadBool( isStrogg );

	savefile->ReadInterpolate( zoomFov );
	zoomed = false;
	cachedScriptFovOffset = spawnArgs.GetFloat( "openq4_scriptFovOffset", "0" );
	lastPresentedScopeGui = NULL;
	lastPresentedScopeYaw = 0.0f;
	zoomFov.Init( 0, 0, DefaultFov(), DefaultFov() );
	savefile->ReadInterpolate( centerView );
	savefile->ReadBool( fxFov );

	savefile->ReadFloat( influenceFov );
	savefile->ReadInt( influenceActive );
	savefile->ReadObject( influenceEntity );
	savefile->ReadMaterial( influenceMaterial );
	savefile->ReadFloat( influenceRadius );
	savefile->ReadSkin( influenceSkin );

	savefile->ReadObject( privateCameraView );

	for( i = 0; i < NUM_LOGGED_VIEW_ANGLES; i++ ) {
		savefile->ReadAngles( loggedViewAngles[ i ] );
	}
	for( i = 0; i < NUM_LOGGED_ACCELS; i++ ) {
		savefile->ReadInt( loggedAccel[ i ].time );
		savefile->ReadVec3( loggedAccel[ i ].dir );
	}
	savefile->ReadInt( currentLoggedAccel );

	savefile->ReadUserInterface( focusUI, &spawnArgs ),
	savefile->ReadInt( focusTime );
	savefile->ReadInt( (int&)focusType );
	focusEnt.Restore ( savefile );
	savefile->ReadUserInterface( focusBrackets, &spawnArgs );
	savefile->ReadInt( focusBracketsTime );
	
	talkingNPC.Restore( savefile );

	extraProjPassEntity.Restore( savefile );

	savefile->ReadInt( talkCursor );
 	savefile->ReadUserInterface( cursor, &spawnArgs );

	savefile->ReadUserInterface( overlayHud, &spawnArgs );		// cnicholson: Added unrestored var
	savefile->ReadInt ( overlayHudTime );			// cnicholson: Added unrestored var

	savefile->ReadBool( targetFriendly );

	savefile->ReadInt( oldMouseX );
	savefile->ReadInt( oldMouseY );
	ResetWeaponWheel( true );
	weaponWheelLastMouseX = oldMouseX;
	weaponWheelLastMouseY = oldMouseY;

 	savefile->ReadBool( tipUp );
 	savefile->ReadBool( objectiveUp );

	savefile->ReadFloat( dynamicProtectionScale );	// cnicholson: Added unrestored var
	savefile->ReadInt( lastDamageDef );
	savefile->ReadVec3( lastDamageDir );
	savefile->ReadInt( lastDamageLocation );

	savefile->ReadInt( predictedFrame );
	savefile->ReadVec3( predictedOrigin );
	savefile->ReadAngles( predictedAngles );
	savefile->ReadBool( predictedUpdated );
	savefile->ReadVec3( predictionOriginError );
	savefile->ReadAngles( predictionAnglesError );
	savefile->ReadInt( predictionErrorTime );

	assert( !ready );								// Don't save MP stuff
 	assert( !respawning );							// Don't save MP stuff
 	assert( !leader );								// Don't save MP stuff
 	assert( !weaponCatchup );						// Don't save MP stuff
	assert( !isTelefragged );						// Don't save MP stuff

	assert( !lastSpectateChange );					// Don't save MP stuff
 	assert( lastTeleFX == -9999 );					// Don't save MP stuff
 	assert( !lastSnapshotSequence );				// Don't save MP stuff

 	assert( aimClientNum == -1 );					// Don't save MP stuff

	assert( !lastImpulsePlayer );					// Don't save MP stuff

	assert( !arena );								// Don't save MP stuff

	assert( !connectTime );							// Don't save MP stuff
	assert( !mutedPlayers );						// Don't save MP stuff
	assert( !friendPlayers );						// Don't save MP stuff

	assert( rank == -1 );							// Don't save MP stuff

	savefile->ReadInt( lastImpulseTime );
	bossEnemy.Restore( savefile );					// cnicholson: Added unrestored var

	// TORESTORE: const idDeclEntityDef*	cachedWeaponDefs [ MAX_WEAPONS ];	// cnicholson: Save these?
	// TORESTORE: const idDeclEntityDef*	cachedPowerupDefs [ POWERUP_MAX ];

	savefile->ReadBool( weaponChangeIconsUp );		// cnicholson: Added unrestored var

// mekberg: added
	savefile->ReadBool( showNewObjectives );
	savefile->ReadBool( objectivesEnabled );

	savefile->ReadBool( flagCanFire );

	// set the pm_ cvars
	const idKeyValue	*kv;
	kv = spawnArgs.MatchPrefix( "pm_", NULL );
	while( kv ) {
		cvarSystem->SetCVarString( kv->GetKey(), kv->GetValue() );
		kv = spawnArgs.MatchPrefix( "pm_", kv );
	}

	// Loading a game on easy mode ensures you alwasy have 20% health when you load
	i = spawnArgs.GetInt ( va("minRestoreHealth%d", g_skill.GetInteger ( ) ) );
	if ( health < i ) {
		health = i;
	}

	//if there's hearing loss, make sure we post a finishing event
	if( pfl.hearingLoss )	{
		Event_FinishHearingLoss( 3.0f );
	} else {
		Event_FinishHearingLoss( 0.05f );
	}
	// create combat collision hull for exact collision detection
	SetCombatModel();	

// RAVEN BEGIN
// mekberg: Grab from user info.
 	showWeaponViewModel = GetUserInfo()->GetBool( "ui_showGun" );

	// precache decls
	declManager->FindType( DECL_ENTITYDEF, "damage_fatalfall", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_hardfall", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_softfall", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_noair", false, false );
// openQ4 BEGIN
	declManager->FindType( DECL_ENTITYDEF, "damage_openq4_drown", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_openq4_lava", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_openq4_slime", false, false );
	declManager->FindType( DECL_ENTITYDEF, "liquid_openq4", false, false );
	G_PrecacheTerrainEffects();
// openQ4 END
	declManager->FindType( DECL_ENTITYDEF, "damage_suicide", false, false );
	declManager->FindType( DECL_ENTITYDEF, "damage_telefrag", false, false );
	declManager->FindType( DECL_ENTITYDEF, "dmg_shellshock", false, false );
	declManager->FindType( DECL_ENTITYDEF, "dmg_shellshock_nohl", false, false );
// RAVEN END
}

/*
===============
idPlayer::PrepareForRestart
================
*/
void idPlayer::PrepareForRestart( void ) {
	ClearPowerUps();
	Spectate( true );

	forceRespawn = true;
// RITUAL BEGIN
// squirrel: added DeadZone multiplayer mode
	allowedToRespawn = true;
// RITUAL END
	
	// we will be restarting program, clear the client entities from program-related things first
	ShutdownThreads();

	// the sound world is going to be cleared, don't keep references to emitters
	FreeSoundEmitter( false );
}

/*
===============
idPlayer::Restart
================
*/
void idPlayer::Restart( void ) {
	idActor::Restart();

	// client needs to setup the animation script object again
	if ( gameLocal.isClient ) {
		// clear the existing model to force a reload
		Init();
		if ( !spectating ) {
			Show();
		}
	} else {
		// choose a random spot and prepare the point of view in case player is left spectating
		assert( spectating );
		SpawnFromSpawnSpot();
		if ( wantSpectate ) {
			SetSpectateOrigin();
		}
	}

	lastKiller = NULL;
	ResetDeathKillerFocus();
	// openQ4: a hit staged by a projectile or splash lands after this player's own
	// think and is published on the next one.  If a restart happens in that window
	// the plum would be positioned from the victim's NEW location, so drop it.
	FlushHitFeedbackState();
	useInitialSpawns = true;
}

/*
===============
idPlayer::ServerSpectate
================
*/
/*
================
idPlayer::RevokeWarmupArsenal

Hands back the loadout the player had before warmup armed them. Called when the
match goes live: nothing else takes those weapons away, because MP respawns do
not clear inventory.weapons.
================
*/
void idPlayer::RevokeWarmupArsenal( void ) {
	if ( !warmupArsenalGranted ) {
		return;
	}
	inventory.weapons = warmupArsenalRestoreWeapons;
	warmupArsenalRestoreWeapons = 0;
	warmupArsenalGranted = false;
	memset( inventory.clip, -1, sizeof( inventory.clip ) );
	CacheWeapons();
	// The warmup weapon may no longer be held, so make sure something valid is
	// in hand rather than leaving the view model on a revoked slot.
	if ( currentWeapon >= 0 && ( inventory.weapons & ( 1 << currentWeapon ) ) == 0 ) {
		NextBestWeapon();
	}
}

void idPlayer::ServerSpectate( bool spectate ) {
	assert( !gameLocal.isClient );

	if ( spectating != spectate ) {
		// if we select spectating on the client 
		// mekberg: drop and clear powerups from the player.
		DropPowerups();
		ClearPowerUps();
 		Spectate( spectate );
		gameLocal.mpGame.GetGameState()->Spectate( this );
   		if ( spectate ) {
			rvStatManager::ResetKillStreak( entityNumber );
  			SetSpectateOrigin( );
 		} 
	}
	if ( !spectate ) {
		SpawnFromSpawnSpot( );
	}
}

/*
===========
idPlayer::SelectSpawnPoint

Find a spawn point marked, otherwise use normal spawn selection.
============
*/
bool idPlayer::SelectSpawnPoint( idVec3 &origin, idAngles &angles ) {
	idEntity *spot;
	idStr skin;

	// openQ4 MP-26: mid-wave Horde respawns (rallies and multi-life spawns)
	// place the fighter beside a safe squadmate or at the safest spawn farthest
	// from living Strogg, after MMREX's MM_Horde_RespawnBesideSquad.
	if ( gameLocal.isMultiplayer && gameLocal.isServer && !spectating && !wantSpectate &&
		 MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) &&
		 gameLocal.mpGame.HordeSelectRespawnPoint( this, origin, angles ) ) {
		return true;
	}

	spot = gameLocal.SelectSpawnPoint( this );

	// no spot, try again next frame
	if( !spot ) {
		forceRespawn = true;
		return false;
	}

	// set the player skin from the spawn location
	if ( spot->spawnArgs.GetString( "skin", NULL, skin ) ) {
		spawnArgs.Set( "spawn_skin", skin );
	}

	if ( spot->spawnArgs.GetString( "spawn_model", NULL ) ) {
		spawnArgs.Set( "model", spot->spawnArgs.GetString( "spawn_model", NULL ) );
	}

	if ( spot->spawnArgs.GetString( "def_head", NULL ) ) {
		spawnArgs.Set( "def_head", spot->spawnArgs.GetString( "def_head", NULL ) );
	}

	// activate the spawn locations targets
	spot->PostEventMS( &EV_ActivateTargets, 0, this );

	origin = spot->GetPhysics()->GetOrigin();
	origin[2] += 4.0f + CM_BOX_EPSILON;		// move up to make sure the player is at least an epsilon above the floor
	angles = spot->GetPhysics()->GetAxis().ToAngles();

	return true;
}

/*
===========
idPlayer::SpawnFromSpawnSpot

Chooses a spawn location and spawns the player
============
*/
void idPlayer::SpawnFromSpawnSpot( void ) {
	idVec3		spawn_origin;
	idAngles	spawn_angles;
	
	if( !SelectSpawnPoint( spawn_origin, spawn_angles ) ) {
		forceRespawn = true;
		return;
	}
	SpawnToPoint( spawn_origin, spawn_angles );
}

/*
===========
idPlayer::SpawnToPoint

Called every time a client is placed fresh in the world:
after the first ClientBegin, and after each respawn
Initializes all non-persistant parts of playerState

when called here with spectating set to true, just place yourself and init
============
*/
void idPlayer::SpawnToPoint( const idVec3 &spawn_origin, const idAngles &spawn_angles ) {
	idVec3 spec_origin;

	assert( !gameLocal.isClient || IsFakeClient() );

// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
	// openQ4: Init() clears the weapon mods; the ones bought for a weapon the
	// buying mode carries over come back with it below.
	int carriedWeaponMods[ MAX_WEAPONS ];
	memcpy( carriedWeaponMods, inventory.weaponMods, sizeof( carriedWeaponMods ) );
	if ( gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() ) {
		// Record previous weapons for later restoration
		inventory.carryOverWeapons &= ~CARRYOVER_WEAPONS_MASK;
		inventory.carryOverWeapons |= inventory.weapons;
	}
// RITUAL END

	respawning = true;

	Init();

	// openQ4: a respawn teleports the player, so every position the lag
	// compensation recorded for them is now a lie about where they can be shot.
	if ( gameLocal.isServer ) {
		gameLocal.InvalidateMPLagCompensationHistory( entityNumber );
		if ( net_mpHitscanDebug.GetBool() && !spectating ) {
			// The weapon for this life is made and raised on this frame (MP_WEAPON
			// raise); a client raises its own from that time.
			gameLocal.Printf( "MP_WEAPON respawn client=0 owner=%d local=%d time=%d\n", entityNumber,
				entityNumber == gameLocal.localClientNum ? 1 : 0, gameLocal.time );
		}
	}

	// Force players to use bounding boxes when in multiplayer
	if ( gameLocal.isMultiplayer ) {
		use_combat_bbox = true;

		// Make sure the combat model is unlinked
		if ( combatModel ) {
			combatModel->Unlink( );
		}
	}

	// Any health over max health will tick down
	if ( health > inventory.maxHealth ) {
		nextHealthPulse = gameLocal.time + HEALTH_PULSE;
	}
	
	if ( inventory.armor > inventory.maxarmor ) {
		nextArmorPulse = gameLocal.time + ARMOR_PULSE;
	}		

	fl.noknockback = false;
	// stop any ragdolls being used
	StopRagdoll();
	// set back the player physics
	SetPhysics( &physicsObj );
	physicsObj.SetClipModelAxis();
	physicsObj.EnableClip();
	if ( !spectating ) {
		SetCombatContents( true );
	}

	physicsObj.SetLinearVelocity( vec3_origin );

	// setup our initial view
	if ( !spectating ) {
		SetOrigin( spawn_origin );
// RAVEN BEGIN
// abahr: taking into account gravity
		SetAxis( spawn_angles.ToMat3() );
// RAVEN END
	} else {
		spec_origin = spawn_origin;
		spec_origin[ 2 ] += pm_normalheight.GetFloat();
		spec_origin[ 2 ] += SPECTATE_RAISE;
		SetOrigin( spec_origin );
	}

	// if this is the first spawn of the map, we don't have a usercmd yet,
	// so the delta angles won't be correct.  This will be fixed on the first think.
	viewAngles = ang_zero;
	SetDeltaViewAngles( ang_zero );
	SetViewAngles( spawn_angles );
	spawnAngles = spawn_angles;
	spawnAnglesSet = false;

 	legsForward = true;
	legsYaw = 0.0f;
	idealLegsYaw = 0.0f;
	oldViewYaw = viewAngles.yaw;
	leanVelocity = vec3_zero;

	if ( spectating ) {
		Hide();
	} else {
		Show();
	}

	if ( gameLocal.isMultiplayer ) {
		if ( !spectating ) {
 			// we may be called twice in a row in some situations. avoid a double fx and 'fly to the roof'
 			if ( lastTeleFX < gameLocal.time - 1000 ) {
				// currentThinkingEntity not set here (called out of Run())
				idEntity* thinker = gameLocal.currentThinkingEntity;
				gameLocal.currentThinkingEntity = this;
				gameLocal.PlayEffect( spawnArgs, "fx_spawn", renderEntity.origin, idVec3(0,0,1).ToMat3(), false, vec3_origin, true );
				lastTeleFX = gameLocal.time;
				gameLocal.currentThinkingEntity = thinker;
 			}
		}
//RAVEN BEGIN
//asalmon: Clear the respwan message
		if ( mphud ) {
					mphud->SetStateInt( "respawnNotice", 0 );
		}
//RAVEN END
		pfl.teleport = true;
	} else {
		pfl.teleport = false;
	}

	// kill anything at the new position
	if ( !spectating ) {
		physicsObj.SetClipMask( MASK_PLAYERSOLID ); // the clip mask is usually maintained in Move(), but KillBox requires it
// RAVEN BEGIN
// abahr: this is killing the tram car when spawning in.  Ooooops!
		if( gameLocal.isMultiplayer ) {
			gameLocal.KillBox( this );
		}
// RAVEN END
	}

	// don't allow full run speed for a bit
	physicsObj.SetKnockBack( SPAWN_KNOCKBACK_MSEC );

	// set our respawn time and buttons so that if we're killed we don't respawn immediately
	minRespawnTime = gameLocal.time;
	maxRespawnTime = gameLocal.time;
	if ( !spectating ) {
		forceRespawn = false;
	}

	privateCameraView = NULL;

// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
	if( gameLocal.isMultiplayer && gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() )
	{
		// restore previous weapons
		inventory.weapons |= inventory.carryOverWeapons & CARRYOVER_WEAPONS_MASK;
		for( int weaponIndex = 0; weaponIndex < MAX_WEAPONS; weaponIndex++ )
		{
			if( inventory.weapons & ( 1 << weaponIndex ) )
			{
				int ammoIndex	= inventory.AmmoIndexForWeaponIndex( weaponIndex );
				inventory.ammo[ ammoIndex ] = inventory.StartingAmmoForWeaponIndex( weaponIndex );
			}
			// openQ4: and the mods bought for a carried weapon
			if ( inventory.carryOverWeapons & ( 1 << weaponIndex ) )
			{
				inventory.weaponMods[ weaponIndex ] |= carriedWeaponMods[ weaponIndex ];
			}
		}

		/// Restore armor purchased while dead
		if( inventory.carryOverWeapons & CARRYOVER_FLAG_ARMOR_LIGHT )
		{
			inventory.carryOverWeapons &= ~CARRYOVER_FLAG_ARMOR_LIGHT;
			GiveItem( "item_armor_small" );
		}

		if( inventory.carryOverWeapons & CARRYOVER_FLAG_ARMOR_HEAVY )
		{
			inventory.carryOverWeapons &= ~CARRYOVER_FLAG_ARMOR_HEAVY;
			GiveItem( "item_armor_large" );
		}

		if( inventory.carryOverWeapons & CARRYOVER_FLAG_AMMO )
		{
			inventory.carryOverWeapons &= ~CARRYOVER_FLAG_AMMO;
			GiveItem( "ammorefill" );
		}

		// Reactivate team powerups
		gameLocal.mpGame.SetUpdateForTeamPowerups(team);
		UpdateTeamPowerups();
	}
// RITUAL END

// openQ4 BEGIN
	// A fixed loadout - Instagib's railgun, a weapon arena's weapon - replaces
	// every other loadout, warmup's included: the match is fought with exactly
	// this from the first spawn to the last.
	const char *fixedWeapon = gameLocal.isMultiplayer ? gameLocal.mpGame.FixedLoadoutWeapon() : NULL;
	const bool fixedLoadout = ( fixedWeapon != NULL );
	const bool instagib = gameLocal.isMultiplayer && gameLocal.mpGame.IsInstagib();
	if ( fixedLoadout && !spectating ) {
		GiveFixedLoadout( fixedWeapon );
	}

	// Warmup is for warming up: Quake Live hands out the full arsenal so the
	// pre-match period is practice rather than a race for the rocket launcher.
	if ( gameLocal.isMultiplayer && !spectating && !fixedLoadout && gameLocal.serverInfo.GetBool( "si_warmupWeapons" ) &&
		( gameLocal.serverInfo.GetBool( "si_warmup" ) || gameLocal.gameType == GAME_TOURNEY ) ) {
		mpGameState_t mpState = gameLocal.mpGame.GetGameState()->GetMPGameState();

		if ( mpState == WARMUP || mpState == COUNTDOWN ) {
			// Only what the map actually contains: warmup is practice for the
			// fight that follows, and a weapon that is not on the map is not
			// part of it.
			//
			// Remember the loadout underneath so it can be handed back when the
			// match goes live. Nothing clears inventory.weapons on an MP respawn
			// (idInventory::Clear is not called there), so without this the
			// warmup arsenal simply stays for the whole match.
			if ( !warmupArsenalGranted ) {
				warmupArsenalRestoreWeapons = inventory.weapons;
				warmupArsenalGranted = true;
			}
			// Refill magazines too so warmup spawns never inherit part-empty clips
			// from a prior life, and give practice armor during WARMUP (not COUNTDOWN).
			memset( inventory.clip, -1, sizeof( inventory.clip ) );
			inventory.weapons |= gameLocal.mpGame.GetMapWeaponMask();
			CacheWeapons();
			GiveStuffToPlayer( this, "ammo", "" );
			if ( mpState == WARMUP && !instagib && !MPGameTypeHasAny( gameLocal.gameType, GTF_FULLARSENAL ) ) {
				const int warmupArmor = Min( 100, inventory.maxarmor );
				if ( inventory.armor < warmupArmor ) {
					inventory.armor = warmupArmor;
				}
			}
		}
	}

	// Clan Arena is fought on a fixed loadout: everyone starts every round on
	// exactly equal terms, which is what makes it a fight rather than a map
	// control game.  Granting it here rather than on the round-live edge means a
	// player is armed from the moment they exist - through the countdown, after
	// a mid-round join, and after a thaw - instead of being handed the arsenal
	// at "FIGHT" with a blaster already in their hands.
	if ( gameLocal.isMultiplayer && !spectating && !instagib &&
		 MPGameTypeHasAny( gameLocal.gameType, GTF_FULLARSENAL ) ) {
		// Magazines too. Init() preserves inventory.clip across a respawn, so
		// without this a player carries last round's part-empty magazines into
		// a mode whose whole point is that every round starts identical - and
		// bots, which are built fresh, would get full ones.
		// A weapon arena played over such a mode keeps its one weapon and
		// still gets the mode's armour and health.
		if ( !fixedLoadout ) {
			memset( inventory.clip, -1, sizeof( inventory.clip ) );
			GiveStuffToPlayer( this, "weapons", "" );
			GiveStuffToPlayer( this, "ammo", "" );
		}
		GiveStuffToPlayer( this, "armor", "" );
		GiveStuffToPlayer( this, "health", "" );
	}
// openQ4 END

	BecomeActive( TH_THINK );

	// run a client frame to drop exactly to the floor,
	// initialize animations and other things
	Think();

 	respawning			= false;
 	isTelefragged		= false;
 	isLagged			= false;
 	isChatting			= false;

	lastImpulsePlayer = NULL;
	lastImpulseTime = 0;

// openQ4 BEGIN
	SpawnLiquidTestVolume();

	// A bot moved here by a round or match restart never passes through the
	// dead frame that resets its route, enemy memory and aim, so tell it that
	// this is a new life.
	if ( gameLocal.isServer && gameLocal.isMultiplayer ) {
		botManager.OnPlayerRespawned( entityNumber );
	}
// openQ4 END
}

/*
===============
idPlayer::GiveFixedLoadout

openQ4: one weapon that never runs out, and the gauntlet as the one other way
to kill: Instagib's railgun, or a weapon arena's weapon
(idMultiplayerGame::FixedLoadoutWeapon). Runs on every spawn, on the server
and on each client alike, and replaces whatever Init() handed out from the
player def.
===============
*/
void idPlayer::GiveFixedLoadout( const char *weaponDef ) {
	const int fixed = SlotForWeapon( weaponDef );
	const int gauntlet = SlotForWeapon( "weapon_gauntlet" );
	if ( fixed < 0 ) {
		gameLocal.Warning( "idPlayer::GiveFixedLoadout: '%s' has no %s slot", spawnArgs.GetString( "classname" ), weaponDef );
		return;
	}

	inventory.weapons = ( 1 << fixed ) | ( gauntlet >= 0 ? ( 1 << gauntlet ) : 0 );
	// A negative count is unlimited: HasAmmo always answers it, UseAmmo never
	// spends it, and the snapshot carries -1 as a value of its own.
	inventory.ammo[ inventory.AmmoIndexForWeaponIndex( fixed ) ] = -1;
	inventory.clip[ fixed ] = -1;
	CacheWeapons();
	idealWeapon = fixed;
}

/*
===============
idPlayer::SavePersistantInfo

Saves any inventory and player stats when changing levels.
===============
*/
void idPlayer::SavePersistantInfo( void ) {
	if ( IsFakeClient() ) {
		return;
	}

	idDict &playerInfo = gameLocal.persistentPlayerInfo[entityNumber];

	playerInfo.Clear();
	inventory.GetPersistantData( playerInfo );
	playerInfo.SetInt( "health", health );
	playerInfo.SetInt( "current_weapon", currentWeapon );
	playerInfo.SetInt( "previous_weapon", previousWeapon );
	// openQ4: the run's play time and difficulty, which every save header
	// carries to the menus. A run whose play time is unknown stays unknown.
	const int played = PlaySeconds();
	if ( played >= 0 ) {
		playerInfo.SetInt( "openq4_playSeconds", played );
	}
	playerInfo.SetInt( "openq4_skill", g_skill.GetInteger() );
}

/*
===============
idPlayer::RestorePersistantInfo

Restores any inventory and player stats when changing levels.
===============
*/
void idPlayer::RestorePersistantInfo( void ) {
	if ( IsFakeClient() ) {
		return;
	}

 	if ( gameLocal.isMultiplayer ) {
 		gameLocal.persistentPlayerInfo[entityNumber].Clear();
 	}
 
	// openQ4: the run's play time as the player first entered this map. A
	// player who enters again (playerModel) keeps it, since the persistent
	// info may hold a later save's snapshot by then; a new game starts at zero.
	const idDict &persistent = gameLocal.persistentPlayerInfo[entityNumber];
	const idStr arrived = spawnArgs.GetString( "openq4_playSeconds" );
	spawnArgs.Copy( persistent );
	if ( arrived.Length() > 0 ) {
		spawnArgs.Set( "openq4_playSeconds", arrived );
	} else if ( !gameLocal.isMultiplayer && persistent.GetNumKeyVals() == 0 ) {
		spawnArgs.SetInt( "openq4_playSeconds", 0 );
	}

	inventory.RestoreInventory( this, spawnArgs );
 	health = spawnArgs.GetInt( "health", "100" );
 	if ( !gameLocal.isClient ) {
 		idealWeapon = spawnArgs.GetInt( "current_weapon", "0" );
 	}
}

/*
===============
idPlayer::PlaySeconds

openQ4: the run's play time in seconds, from the first map of a new game:
the time the persistent info carried into this map plus the time in it.
-1 when a save from an earlier build began the run, as it records none.
===============
*/
int idPlayer::PlaySeconds( void ) const {
	const idKeyValue *carried = spawnArgs.FindKey( "openq4_playSeconds" );
	if ( carried == NULL ) {
		return -1;
	}
	return Max( 0, atoi( carried->GetValue() ) ) + gameLocal.time / 1000;
}

/*
================
idPlayer::GetUserInfo
================
*/
idDict *idPlayer::GetUserInfo( void ) {
	if ( IsFakeClient() ) {
		return NULL;
	}
	return &gameLocal.userInfo[ entityNumber ];
}

/*
==============
idPlayer::UpdateModelSetup
Updates the player's model setup.  Model setups are read from the player def, and contain
information about the player's model, the player's head model, a skin, and a team for the
composite model.
==============
*/
void idPlayer::UpdateModelSetup( bool forceReload ) {
	const idDict* dict;
	const char* uiKeyName = NULL;
	const char* defaultModel = NULL;
	const char* newModelName = NULL;

	if( !gameLocal.isMultiplayer || spectating ) {
		return;
	}

	if( gameLocal.IsTeamGame() ) {
		defaultModel = spawnArgs.GetString( va( "def_default_model_%s", idMultiplayerGame::teamNames[ team ] ), NULL );

		if( Player_ForcedModelCVarString( g_forceMarineModel )[ 0 ] && team == TEAM_MARINE ) {
			newModelName = Player_ForcedModelCVarString( g_forceMarineModel );
		} else if( Player_ForcedModelCVarString( g_forceStroggModel )[ 0 ] && team == TEAM_STROGG ) {
			newModelName = Player_ForcedModelCVarString( g_forceStroggModel );
		} else {
			uiKeyName = va( "ui_model_%s", idMultiplayerGame::teamNames[ team ] );
			newModelName = GetUserInfo() ? GetUserInfo()->GetString( uiKeyName ) : "";
		}
	} else {
		defaultModel = spawnArgs.GetString( "def_default_model" );

		if( Player_ForcedModelCVarString( g_forceModel )[ 0 ] ) {
			newModelName = Player_ForcedModelCVarString( g_forceModel );
		} else {
			uiKeyName = "ui_model";
			newModelName = GetUserInfo() ? GetUserInfo()->GetString( uiKeyName ) : "";
		}	
	}

	if( !idStr::Icmp( newModelName, "" ) ) {
		newModelName = defaultModel;
	}

	// model hasn't changed
	if( !modelName.Icmp( newModelName ) && !forceReload ) {
		return;
	}

	rvDeclPlayerModel* model = (rvDeclPlayerModel*)declManager->FindType( DECL_PLAYER_MODEL, newModelName, false );

	// validate that the model they've selected is OK for this team game
	if( gameLocal.IsTeamGame() && model ) {
		if( idStr::Icmp( model->team, idMultiplayerGame::teamNames[ team ] ) ) {
			gameLocal.Warning( "idPlayer::UpdateModelSetup() - Player %d (%s) set to model %s which is restricted to team %s (Player team: %s)\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "?", newModelName, model->team.c_str(), idMultiplayerGame::teamNames[ team ] );
			if( uiKeyName ) {
				cvarSystem->SetCVarBool( uiKeyName, "" );
			}

			dict = NULL;
		}
	} 

	// check to see if the user-specified ui_model/ui_model_strogg/ui_model_marine is valid
	if( !model ) {
		newModelName = defaultModel;

		model = (rvDeclPlayerModel*)declManager->FindType( DECL_PLAYER_MODEL, newModelName, false );
		if( !model ) {
			gameLocal.Error( "idPlayer::UpdateModelSetup() - Can't find default model (%s)\n", defaultModel );
		} else {
			// If it's not valid, set the cvar to the default model
			if( uiKeyName && GetUserInfo() ) {
				GetUserInfo()->Set( uiKeyName, defaultModel );

				if( IsLocalClient() ) {
					cvarSystem->SetCVarString( uiKeyName, defaultModel );
				}

				if( gameLocal.isServer ) {
					cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "updateUI %d\n", entityNumber ) );
					return;
				}
			}

		}
	}

	modelName = newModelName;
	modelDecl = model;

	reloadModel = true;

	// if we have a strogg model, set the strogg flag here
	isStrogg = false;
	if( modelDecl && !modelDecl->team.Icmp( "strogg" ) ) {
		isStrogg = true;
	}
	
	if (gameLocal.isClient || gameLocal.isListenServer)
		UpdateSounds(modelDecl);
}

void idPlayer::UpdateSounds(const rvDeclPlayerModel *modelDecl)
{
	// reset to the player.def sounds just in case we're switching from a model 
	// which defines sounds back to one that doesnt
	const idDict* playerDict = gameLocal.FindEntityDefDict( "player_marine", false );
	const idKeyValue *kv = playerDict->MatchPrefix( "snd_", NULL );
	while (kv) 
	{
		spawnArgs.Set(kv->GetKey().c_str(), kv->GetValue().c_str());
		kv = playerDict->MatchPrefix( "snd_", kv );
	}

	spawnArgs.Copy(modelDecl->sounds);
}

/*
==============
idPlayer::BalanceTeam
==============
*/
bool idPlayer::BalanceTeam( void ) {
	assert( !IsFakeClient() );

	int			i, balanceTeam, teamCount[2];
	idEntity	*ent;

	teamCount[ 0 ] = teamCount[ 1 ] = 0;
	for( i = 0; i < gameLocal.numClients; i++ ) {
		ent = gameLocal.entities[ i ];
		if ( ent && ent->IsType( idPlayer::Type ) && gameLocal.mpGame.IsInGame( i ) ) {
			if ( !static_cast< idPlayer * >( ent )->spectating ) {
				teamCount[ static_cast< idPlayer * >( ent )->team ]++;
			}
		}
	}
	
	balanceTeam = -1;
	if ( teamCount[ 0 ] < teamCount[ 1 ] ) {
		balanceTeam = 0;
	} else if ( teamCount[ 0 ] > teamCount[ 1 ] ) {
		balanceTeam = 1;
	}
	
	if ( balanceTeam != -1 && team != balanceTeam && teamCount[ balanceTeam ]+1 != teamCount[ !balanceTeam ] ) {
		common->DPrintf( "team balance: forcing player %d to %s team\n", entityNumber, balanceTeam ? "strogg" : "marine" );
		team = balanceTeam;
		GetUserInfo()->Set( "ui_team", team ? "Strogg" : "Marine" );
		return true;
	}
	return false;
}

void HSVtoRGB( float &r, float &g, float &b, float h, float s, float v ) {
	int i;
	float f, p, q, t;

	h = idMath::ClampFloat( 0.0f, 360.0f, h );
	s = idMath::ClampFloat( 0.0f, 1.0f, s );
	v = idMath::ClampFloat( 0.75f, 1.0f, v );

	if( s == 0 ) {
		// achromatic (grey)
		r = g = b = v;
		return;
	}

	h /= 60;			// sector 0 to 5
	i = floor( h );
	f = h - i;			// factorial part of h
	p = v * ( 1 - s );
	q = v * ( 1 - s * f );
	t = v * ( 1 - s * ( 1 - f ) );

	switch( i ) {
		case 0:
			r = v;
			g = t;
			b = p;
			break;

		case 1:
			r = q;
			g = v;
			b = p;
			break;

		case 2:
			r = p;
			g = v;
			b = t;
			break;
			
		case 3:
			r = p;
			g = q;
			b = v;
			break;

		case 4:
			r = t;
			g = p;
			b = v;
			break;

		default:		// case 5:
			r = v;
			g = p;
			b = q;
			break;
	}
}

/*
==============
idPlayer::UserInfoChanged
==============
*/
bool idPlayer::UserInfoChanged( void ) {
 	idDict	*userInfo;
 	bool	modifiedInfo;
	bool	spec;
	bool	newready;
	bool	initialJoinSpectate;
	bool	managedMatch;

	if ( IsFakeClient() ) {
		showWeaponViewModel = cvarSystem->GetCVarBool( "ui_showGun" );
		spectatorSpeedScale = idMath::ClampFloat( 0.25f, 3.0f, ui_spectatorSpeed.GetInteger() * 0.01f );
		wantSpectate = true;
		spectator = this->entityNumber;
		return false;
	}
 
 	userInfo = GetUserInfo();
 	showWeaponViewModel = userInfo->GetBool( "ui_showGun" );
	// openQ4: clamped here on both ends, so the predicted free camera and the
	// server's agree whatever a client puts in its userinfo
	spectatorSpeedScale = idMath::ClampFloat( 0.25f, 3.0f, userInfo->GetInt( "ui_spectatorSpeed", "100" ) * 0.01f );

	if ( !gameLocal.isMultiplayer ) {
		handicap = 1.0f;
		return false;
	}

	// UserInfoChanged is also called directly by spawn and restart paths.  Keep
	// managed participation reconciliation here so no ingress can bypass the
	// authoritative roster/team transaction layer.
	modifiedInfo = gameLocal.isServer &&
		gameLocal.mpGame.ServerReconcileManagedUserInfo( entityNumber, *userInfo );
	managedMatch = gameLocal.mpGame.IsManagedMatch();
	initialJoinSpectate = false;

	// update/apply handicap
	handicap = userInfo->GetInt( "ui_handicap", "100" ) / 100.0f;
	if ( handicap <= 0.0f || handicap >= 1.0f ) {
		handicap = 1.0f;
	}

	if( PowerUpActive( POWERUP_GUARD ) ) {
		inventory.maxHealth = 200;
		inventory.maxarmor = 200;
	} else {
		inventory.maxHealth = spawnArgs.GetInt( "maxhealth", "100" );
		inventory.maxarmor = spawnArgs.GetInt( "maxarmor", "100" );
	}

	spec = ( idStr::Icmp( userInfo->GetString( "ui_spectate" ), "Spectate" ) == 0 );
	// openQ4: someone whose first join is decided by this call (see the lock below).
	// Players carrying ui_joined == 1 from the previous map are already established.
	const bool alreadyJoined = userInfo->GetBool( "ui_joined", "0" );
	const bool arriving = !gameLocal.isClient && initialJoinPending && !alreadyJoined && !botManager.IsBot( entityNumber );
	if ( !gameLocal.isClient && initialJoinPending ) {
		if ( gameLocal.isServer && managedMatch ) {
			// Managed userinfo has already been reconciled through the authoritative
			// join/queue/roster evaluator.  Do not overwrite that accepted result
			// with the stock initial-join menu default afterward.
			// The listen host spawns before the session enters warmup. Keep its
			// one-shot auto-join intent pending while admission is unavailable;
			// the server retries it through the same evaluator on the next frame.
			if ( gameLocal.mpGame.GetMatchSession().GetPhase() != INACTIVE &&
				userInfo->FindKey( "ui_autoJoin" ) != NULL ) {
				initialJoinPending = false;
				initialJoinSpectateApplied = true;
				initialJoinMenuPending = false;
				if ( !userInfo->GetBool( "ui_joined", "0" ) ) {
					userInfo->SetBool( "ui_joined", true );
					modifiedInfo = true;
				}
				if ( IsLocalClient() ) {
					cvarSystem->SetCVarBool( "ui_joined", true );
					cvarSystem->SetCVarString( "ui_spectate", spec ? "Spectate" : "Play" );
				}
				// Spawn can invoke this directly, and an outer userinfo broadcast
				// may still hold the pre-admission dictionary. Publish the final
				// one-shot decision after that caller has completed its broadcast.
				// Insert it so a looping config cannot starve the publication.
				cmdSystem->BufferCommandText( CMD_EXEC_INSERT,
					va( "updateUI %d\n", entityNumber ) );
			}
		} else if ( alreadyJoined ) {
			initialJoinPending = false;
			initialJoinSpectateApplied = true;
			initialJoinMenuPending = false;
		} else if ( Player_ShouldServerAutoJoin( this, userInfo ) ) {
			initialJoinPending = false;
			initialJoinSpectateApplied = true;
			initialJoinMenuPending = false;
			if ( !userInfo->GetBool( "ui_joined", "0" ) ) {
				userInfo->SetBool( "ui_joined", true );
				modifiedInfo |= true;
			}
			if ( IsLocalClient() ) {
				cvarSystem->SetCVarBool( "ui_joined", true );
			}
			if ( gameLocal.IsTeamGame() && !botManager.IsBot( entityNumber ) &&
				!IsFakeClient() && !gameLocal.mpGame.IsArenaCampaignMatch() ) {
				const char *pickedTeam = gameLocal.mpGame.AutoJoinTeam() == TEAM_STROGG ? "Strogg" : "Marine";
				if ( idStr::Icmp( userInfo->GetString( "ui_team" ), pickedTeam ) != 0 ) {
					userInfo->Set( "ui_team", pickedTeam );
					if ( IsLocalClient() ) {
						cvarSystem->SetCVarString( "ui_team", pickedTeam );
					}
					modifiedInfo |= true;
				}
			}
			if ( spec ) {
				userInfo->Set( "ui_spectate", "Play" );
				if ( IsLocalClient() ) {
					cvarSystem->SetCVarString( "ui_spectate", "Play" );
				}
				modifiedInfo |= true;
				spec = false;
				if ( spectating ) {
					forceRespawn = true;
				}
			}
		} else if ( !alreadyJoined ) {
			initialJoinSpectateApplied = true;
			initialJoinSpectate = true;
			if ( !spec ) {
				userInfo->Set( "ui_spectate", "Spectate" );
				if ( IsLocalClient() ) {
					cvarSystem->SetCVarString( "ui_spectate", "Spectate" );
				}
				modifiedInfo |= true;
				spec = true;
			}
		} else {
			initialJoinPending = false;
		}
	}

	if ( managedMatch ) {
		// The managed-session adapter has already reduced ui_spectate to the
		// authoritative participation intent.  Legacy spectator policy must not
		// force a denied join back into play or prevent a permitted withdrawal.
		if ( spec != wantSpectate && !spec ) {
			forceRespawn = true;
		}
		wantSpectate = spec;
	} else if ( initialJoinSpectate ) {
		wantSpectate = true;
		if ( spectating ) {
			SetSpectateOrigin();
		}
	} else if ( gameLocal.serverInfo.GetBool( "si_spectators" ) ) {
 		// never let spectators go back to game while sudden death is on;
 		// openQ4 MP-12: si_spectatorLock holds the roster through live play too
 		// (1: spectators wait for the match to end, 2: players stay in as well)
 		const mpGameState_t liveState = gameLocal.mpGame.GetGameState()->GetMPGameState();
 		const bool livePlay = liveState == GAMEON || liveState == SUDDENDEATH;
 		const int spectatorLock = gameLocal.serverInfo.GetInt( "si_spectatorLock" );
 		// A client that connects with ui_autoJoin has never been in play and its
 		// wantSpectate is still false, so the lock, which asked only about
 		// spectators coming back, let it straight into a live match or a sudden
 		// death: a locked-out spectator had only to reconnect. Bots fill by their
 		// own rules. The side a disconnect pause is held for may take its player
 		// back (idMultiplayerGame::DisconnectPauseAdmits).
 		const bool joiningPlay = !spec && ( wantSpectate == true || arriving );
 		const bool heldOpen = livePlay && gameLocal.mpGame.DisconnectPauseAdmits( userInfo->GetString( "ui_team" ) );
 		// openQ4 MP-12 (match commands): a locked team takes nobody new, in any phase
 		const int requestedTeam = idStr::Icmp( userInfo->GetString( "ui_team" ), "Strogg" ) == 0 ? TEAM_STROGG : TEAM_MARINE;
 		const bool teamLocked = joiningPlay && gameLocal.IsTeamGame() && !heldOpen &&
 			gameLocal.mpGame.CasualTeamLockHolds( this, requestedTeam );
 		if ( teamLocked ) {
 			userInfo->Set( "ui_spectate", "Spectate" );
 			modifiedInfo |= true;
 			wantSpectate = true;
 			if ( gameLocal.isServer ) {
 				gameLocal.ServerSendChatMessage( entityNumber, "server", requestedTeam == TEAM_STROGG ? "#str_233701" : "#str_233700" );
 			}
 		} else if ( ( liveState == SUDDENDEATH || ( livePlay && spectatorLock >= 1 ) ) && joiningPlay && !heldOpen ) {
 			userInfo->Set( "ui_spectate", "Spectate" );
 			modifiedInfo |= true;
 			wantSpectate = true;
 			if ( arriving && gameLocal.isServer ) {
 				// the client asked for nothing it could be answered for: say why it is watching
 				gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42776" );
 			}
 		} else if ( livePlay && spectatorLock >= 2 && spec && !wantSpectate ) {
 			userInfo->Set( "ui_spectate", "Play" );
 			modifiedInfo |= true;
 		} else {
 			if ( spec != wantSpectate && !spec ) {
 				// returning from spectate, set forceRespawn so we don't get stuck in spectate forever
 				forceRespawn = true;
 			}
 			wantSpectate = spec;
   		}
	} else {
 		if ( spec ) {
 			userInfo->Set( "ui_spectate", "Play" );
 			modifiedInfo |= true;
 		} else if ( spectating ) {  
 			// allow player to leaving spectator mode if they were in it when it was disallowed
 			forceRespawn = true;
 		}
		wantSpectate = false;
	}

	// openQ4: leaving active play to spectate withdraws any ready state so a
	// player who returns to play later does not arrive pre-readied.
	if ( wantSpectate && ( ready || forcedReady || readyUserInfo ) ) {
		ready = false;
		forcedReady = false;
		readyUserInfo = false;
		if ( IsLocalClient() ) {
			gameLocal.mpGame.ClearLocalReadyUI();
		}
	}

	if ( gameLocal.serverInfo.GetBool( "si_useReady" ) ) {
		newready = ( idStr::Icmp( userInfo->GetString( "ui_ready" ), "Ready" ) == 0 );
		// openQ4: only act on a real change in the userinfo string.  A resend
		// carrying a stale ui_ready must not undo a ready set by the reliable
		// ready message, which is not subject to the userinfo throttle.
		// Bots are not ready-up voters (MP_RULE_BOTS_CAN_READY = false) and
		// ready-up is closed during the initial settling delay or unqualified
		// warmup (MMREX ReadyConditions).
		if ( newready != readyUserInfo ) {
			readyUserInfo = newready;
			rvGameState *mpState = gameLocal.mpGame.GetGameState();
			const bool warmupActive = mpState != NULL && mpState->GetMPGameState() == WARMUP &&
				!mpState->IsWarmupDelayed() &&
				( gameLocal.serverInfo.GetBool( "si_warmup" ) || gameLocal.gameType == GAME_TOURNEY );
			const bool isHuman = gameLocal.mpGame.IsHumanParticipant( this );
			const bool readyAllowed = isHuman && ( !newready || gameLocal.mpGame.IsManagedMatch() ||
				( warmupActive && gameLocal.mpGame.WarmupRosterQualified() ) );
			if ( readyAllowed ) {
				if ( ready != newready && warmupActive && !wantSpectate ) {
					gameLocal.mpGame.AddChatLine( common->GetLocalizedString( "#str_107180" ), userInfo->GetString( "ui_name" ), newready ? common->GetLocalizedString( "#str_104300" ) : common->GetLocalizedString( "#str_104301" ) );
				}
				ready = newready;
			}
		}
	}

	int newTeam = ( idStr::Icmp( userInfo->GetString( "ui_team" ), "Strogg" ) == 0 );
	// openQ4 MP-26: every Horde fighter is a Marine; the Strogg are the monsters
	if ( MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
		newTeam = TEAM_MARINE;
		team = TEAM_MARINE;
		latchedTeam = TEAM_MARINE;
	}

	if( hud && gameLocal.IsTeamGame() ) {
		hud->HandleNamedEvent( (team ? "setTeam_strogg" : "setTeam_marine") );
	} else if( hud ) {
		hud->HandleNamedEvent( "setTeam_marine" );
	}

	if ( gameLocal.IsTeamGame() && newTeam != latchedTeam ) {
		team = newTeam;

		if ( gameLocal.isServer && !wantSpectate && gameLocal.mpGame.CasualTeamLockHolds( this, newTeam ) ) {
			// openQ4 MP-12 (match commands): a player in the game stays off a locked team
			userInfo->Set( "ui_team", gameLocal.mpGame.teamNames[ latchedTeam ] );
			if ( IsLocalClient() ) {
				cvarSystem->SetCVarString( "ui_team", gameLocal.mpGame.teamNames[ latchedTeam ] );
			}
			modifiedInfo = true;
			gameLocal.ServerSendChatMessage( entityNumber, "server", newTeam == TEAM_STROGG ? "#str_233701" : "#str_233700" );
			team = latchedTeam;
		} else if ( gameLocal.isServer ) {
			int verifyTeam = gameLocal.mpGame.VerifyTeamSwitch( newTeam, this );
			if( verifyTeam != newTeam ) {
				if( verifyTeam == TEAM_MARINE || verifyTeam == TEAM_STROGG ) {
					userInfo->Set( "ui_team", gameLocal.mpGame.teamNames[ verifyTeam ] );
					if( IsLocalClient() ) {
						cvarSystem->SetCVarString( "ui_team", gameLocal.mpGame.teamNames[ verifyTeam ] );
					}
					modifiedInfo = true;
					team = verifyTeam;
				}
			}
		}

		// if still OK to change
		if( team != latchedTeam ) {
			if( gameLocal.isServer ) {
				gameLocal.mpGame.SwitchToTeam( entityNumber, latchedTeam, team );						
			}

			SetInitialHud();
			if( mphud ) {
				mphud->SetStateInt( "playerteam", team );
				mphud->HandleNamedEvent( "TeamChange" );
			}

			if( IsLocalClient() ) {
				alreadyDidTeamAnnouncerSound = true;
				// the client might set its team to a value before the server corrects for team balance
				gameLocal.mpGame.RemoveAnnouncerSound( AS_TEAM_JOIN_MARINE );
				gameLocal.mpGame.RemoveAnnouncerSound( AS_TEAM_JOIN_STROGG );
				
				if ( !wantSpectate ) {				
					if( team == TEAM_STROGG ) {
						gameLocal.mpGame.ScheduleAnnouncerSound( AS_TEAM_JOIN_STROGG, gameLocal.time + 500 );
					} else if( team == TEAM_MARINE ) {
						gameLocal.mpGame.ScheduleAnnouncerSound( AS_TEAM_JOIN_MARINE, gameLocal.time + 500 );
					}
				}
			}

			// ATVI DevTrack #13224 - update on each team change
			iconManager->UpdateTeamIcons();

			latchedTeam = team;
		}
	}

	//if ( !gameLocal.isClient && gameLocal.serverInfo.GetBool( "si_autoBalance" ) && gameLocal.IsTeamGame() ) {
	//	bool teamsBalanced = BalanceTeam();
 	//	modifiedInfo |= teamsBalanced;
	//}

	UpdateModelSetup();

	if( (gameLocal.isServer && gameLocal.mpGame.IsInGame( entityNumber )) || (gameLocal.isClient && IsLocalClient() ) ) {
 		isChatting = userInfo->GetBool( "ui_chat", "0" );
 		if ( isChatting && pfl.dead ) {
 			// if dead, always force chat icon off.
 			isChatting = false;
 			userInfo->SetBool( "ui_chat", false );
 			modifiedInfo |= true;
		}
	}

	// grab hitscan tint (supports both "H S V" and QL 1..26 rainbow index)
	const char *rawTint = userInfo->GetString( "ui_hitscanTint", "120 1 1" );
	const int qlTintIndex = idStr::ParseQLRailColorNumber( rawTint );
	if ( qlTintIndex >= 0 ) {
		rawTint = idStr::RainbowRailTint( qlTintIndex );
	}
	hitscanTint.Set( 120.0f, 1.0f, 1.0f, 1.0f );
	if ( rawTint != NULL && rawTint[ 0 ] != '\0' ) {
		sscanf( rawTint, "%f %f %f %f", &hitscanTint.x, &hitscanTint.y, &hitscanTint.z, &hitscanTint.w );
	}
	HSVtoRGB( hitscanTint.x, hitscanTint.y, hitscanTint.z, hitscanTint.x, hitscanTint.y, hitscanTint.z );
	// force alpha to 1
	hitscanTint.w = 1.0f;

	return modifiedInfo;
}
   
/*
===============
idPlayer::UpdateHudAmmo
===============
*/
void idPlayer::UpdateHudAmmo( idUserInterface *_hud ) {
	int inclip;
	int ammoamount;

	assert( weapon );
	assert( _hud );

	inclip		= weapon->AmmoInClip();
	ammoamount	= weapon->AmmoAvailable();

	if ( ammoamount < 0 ) {
		// show infinite ammo
		_hud->SetStateString( "player_ammo", "-1" );
		_hud->SetStateString( "player_totalammo", "-1" );
		_hud->SetStateFloat ( "player_ammopct", 1.0f );
	} else if ( weapon->ClipSize ( ) && !gameLocal.isMultiplayer ) {
		_hud->SetStateInt ( "player_clip_size", weapon->ClipSize() );
		_hud->SetStateFloat ( "player_ammopct", (float)inclip / (float)weapon->ClipSize ( ) );
		if ( weapon->ClipSize ( )==1) {
			_hud->SetStateInt ( "player_totalammo", ammoamount );
		}
		else {
			_hud->SetStateInt ( "player_totalammo", ammoamount - inclip );
		}
		_hud->SetStateInt ( "player_ammo", inclip );
	} else {
		_hud->SetStateFloat ( "player_ammopct", (float)ammoamount / (float)weapon->maxAmmo );
		_hud->SetStateInt ( "player_totalammo", ammoamount );
		_hud->SetStateInt ( "player_ammo", -1 );
	} 
	
	_hud->SetStateBool( "player_ammo_empty", ( ammoamount == 0 ) );
}

/*
===============
idPlayer::UpdateHudStats
===============
*/
void idPlayer::UpdateHudStats( idUserInterface *_hud ) {
	int temp;
	
	assert ( _hud );
	if ( gameLocal.isMultiplayer ) {
		_hud->SetStateInt( "player_air", GetAirReadoutPercent() );
	}

	// openQ4: compare what the HUD shows. Against the raw value, a gibbed
	// player (health below -100) re-sent updateHealth and a bogus delta every
	// frame until the respawn.
	// A Remastered layout reads 0 for the dead, as the retained HUD does;
	// Classic keeps the stock readout, negative down to -100.
	const int shownHealth = _hud->GetStateBool( "oq4_hudRemastered" ) ? Max( 0, health ) : ( health < -100 ? -100 : health );
	temp = _hud->State().GetInt ( "player_health", "-1" );
	if ( temp != shownHealth ) {		
		_hud->SetStateInt   ( "player_healthDelta", temp == -1 ? 0 : (temp - shownHealth) );
		_hud->SetStateInt	( "player_health", shownHealth );
		_hud->SetStateFloat	( "player_healthpct", idMath::ClampFloat ( 0.0f, 1.0f, (float)health / (float)inventory.maxHealth ) );
		_hud->HandleNamedEvent ( "updateHealth" );
	}
		
	temp = _hud->State().GetInt ( "player_armor", "-1" );
	if ( temp != inventory.armor ) {
		_hud->SetStateInt ( "player_armorDelta", temp == -1 ? 0 : (temp - inventory.armor) );
		_hud->SetStateInt ( "player_armor", inventory.armor );
		_hud->SetStateFloat	( "player_armorpct", idMath::ClampFloat ( 0.0f, 1.0f, (float)inventory.armor / (float)inventory.maxarmor ) );
		_hud->HandleNamedEvent ( "updateArmor" );
	}

	if ( gameLocal.isMultiplayer ) {
		// openQ4: the Classic ruleset's armour tier (classicArmorTier_t) colours the HUD's
		// armour icon green, yellow or red; 0 keeps the stock icon (Quake 4 rules, no armour).
		const int armorTier = gameLocal.IsClassicRuleset() ? rvClassicRules::EffectiveArmorTier( inventory.armorTier, inventory.armor ) : 0;
		if ( _hud->State().GetInt( "player_armorTier", "-1" ) != armorTier ) {
			_hud->SetStateInt( "player_armorTier", armorTier );
		}
	
	}
	// Boss bar
	if ( _hud->State().GetInt ( "boss_health", "-1" ) != (bossEnemy ? bossEnemy->health : -1) ) {
		if ( !bossEnemy || bossEnemy->health <= 0 ) {
			bossEnemy = NULL;
			_hud->SetStateInt ( "boss_health", -1 );
			_hud->HandleNamedEvent ( "hideBossBar" );			
 			_hud->HandleNamedEvent ( "hideBossShieldBar" ); // grrr, for boss buddy..but maybe other bosses will have shields?
		} else {			
			_hud->SetStateInt ( "boss_health", bossEnemy->health );
			_hud->HandleNamedEvent ( "updateBossBar" );
		}
	}
		
	// god mode information
	_hud->SetStateString( "player_god", va( "%i", (godmode && g_showGodDamage.GetBool()) ) );
	_hud->SetStateString( "player_god_damage", va( "%i", godmodeDamage ) );

	// Update the hit direction. openQ4: only while the indicator shows (it
	// fades within 600 ms of the hit). Written every frame, the angle changed
	// with every turn of the view, so the HUD's state never rested and both
	// HUDs re-evaluated on every frame the player looked around.
	if ( hudHitDirTime != 0 && gameLocal.time >= hudHitDirTime && gameLocal.time - hudHitDirTime < 1000 ) {
		idVec3 localDir;
		viewAxis.ProjectVector( lastDamageDir, localDir );
		_hud->SetStateFloat( "hitdir", localDir.ToAngles()[YAW] + 180.0f );
	}

	//_hud->HandleNamedEvent( "updateArmorHealthAir" );

	if ( weapon ) {
		UpdateHudAmmo( _hud );
	}
	
	if ( gameLocal.isMultiplayer ) {
		UpdateHudPowerUps( _hud );

		if ( hud_showSpeed.GetBool() ) {
			idVec3 velocity = physicsObj.GetLinearVelocity();
			velocity[2] = 0;
			_hud->SetStateString("player_speed", va("%d ups", (int)velocity.Length()));
		}

		if (hud_showInput.GetBool())
			DrawInput();

	}
	_hud->StateChanged( gameLocal.time );
}

void idPlayer::DrawInput()
{
	rvHudPrimitives presentation;
	static idVec4 cachedHighlightColor( 1.0f, 0.0f, 0.0f, 0.8f );
	static bool highlightColorValid = false;
	if ( !highlightColorValid || hud_inputColor.IsModified() ) {
		cachedHighlightColor.Set( 1.0f, 0.0f, 0.0f, 0.8f );
		sscanf( hud_inputColor.GetString(), "%f %f %f", &cachedHighlightColor.x, &cachedHighlightColor.y, &cachedHighlightColor.z );
		hud_inputColor.ClearModified();
		highlightColorValid = true;
	}
	const idVec4 &highlightColor = cachedHighlightColor;

	const idVec4 normalColor(1.0f, 1.0f, 1.0f, 0.8f);

	static idVec2 cachedInputPos( 500.0f, 90.0f );
	static bool inputPosValid = false;
	if ( !inputPosValid || hud_inputPosition.IsModified() ) {
		cachedInputPos.Set( 500.0f, 90.0f );
		sscanf( hud_inputPosition.GetString(), "%f %f", &cachedInputPos.x, &cachedInputPos.y );
		hud_inputPosition.ClearModified();
		inputPosValid = true;
	}
	const idVec2 &inputPos = cachedInputPos;

	static const idDeclManager *cachedDeclManager = NULL;
	static const idMaterial *centerMaterial = NULL;
	static const idMaterial *forwardMaterial = NULL;
	static const idMaterial *backMaterial = NULL;
	static const idMaterial *leftMaterial = NULL;
	static const idMaterial *rightMaterial = NULL;
	static const idMaterial *upMaterial = NULL;
	static const idMaterial *downMaterial = NULL;
	if ( cachedDeclManager != declManager ) {
		cachedDeclManager = declManager;
		centerMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_center");
		forwardMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_forward");
		backMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_back");
		leftMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_moveleft");
		rightMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_moveright");
		upMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_moveup");
		downMaterial = declManager->FindMaterial("gfx/guis/showinput/hud_showinput_movedown");
	}

	presentation.Rect(inputPos.x + 10, inputPos.y + 10, 10.0f, 10.0f, normalColor, centerMaterial);
	presentation.Rect(inputPos.x + 10, inputPos.y, 10.0f, 10.0f, (usercmd.forwardmove == 127) ? highlightColor : normalColor, forwardMaterial);
	presentation.Rect(inputPos.x + 10, inputPos.y + 20, 10.0f, 10.0f, (usercmd.forwardmove == -127) ? highlightColor : normalColor, backMaterial);
	presentation.Rect(inputPos.x, inputPos.y + 10, 10.0f, 10.0f, (usercmd.rightmove == -127) ? highlightColor : normalColor, leftMaterial);
	presentation.Rect(inputPos.x + 20, inputPos.y + 10, 10.0f, 10.0f, (usercmd.rightmove == 127) ? highlightColor : normalColor, rightMaterial);
	presentation.Rect(inputPos.x + 36, inputPos.y, 14.0f, 14.0f, physicsObj.IsJumping() ? highlightColor : normalColor, upMaterial);
	presentation.Rect(inputPos.x + 36, inputPos.y + 17, 14.0f, 14.0f, physicsObj.IsCrouching() ? highlightColor : normalColor, downMaterial);
	presentation.Draw("native/movement-input");
}

/*
===============
idPlayer::UpdateHudWeapon
===============
*/
void idPlayer::UpdateHudWeapon( int displayWeapon ) {
	
	if ( ( displayWeapon < -1 ) || ( displayWeapon >= MAX_WEAPONS ) ) {
		common->DPrintf( "displayweapon was out of range" );
		return;
	}
	
	int index = 0;
	int idealIndex = 0;
	idUserInterface * hud = idPlayer::hud;
	idUserInterface * mphud = idPlayer::mphud;
	idUserInterface * cursor = idPlayer::cursor;

	idPlayer *p = gameLocal.GetLocalPlayer();
	if ( p && p->spectating && p->spectator == entityNumber ) {
		hud = p->hud;
		mphud = p->mphud;
		cursor = p->cursor;
	}

	if ( !hud || !weapon ) {
		return;
	}

	for ( int i = 0; i < MAX_WEAPONS; i++ ) {
		const char *weapnum = va( "weapon%d", i );
		int weapstate = 0;
		if ( ( inventory.weapons & ( 1 << i ) ) && spawnArgs.GetBool( va( "weapon%d_cycle", i ) ) ) {
			hud->SetStateBool( weapnum, true );
			const char *weap = spawnArgs.GetString( va( "def_weapon%d", i ) );
			if ( weap && *weap ) {
				weapstate++;

				if ( idealWeapon == i ) {
					idealIndex = index;
				}

				const char *weaponIcon = GetWeaponDef ( i )->dict.GetString ( "inv_icon" );
				
				hud->SetStateInt	( va( "weapon%d_index", i ), index++ );
				hud->SetStateString ( va( "weapon%d_icon", i ), weaponIcon );
				hud->SetStateInt	( va( "weapon%d_ammo", i ), inventory.ammo[ inventory.AmmoIndexForWeaponClass( weap ) ] );
			}
		} else {
			hud->SetStateBool( weapnum, false );
		}				
	}

	hud->SetStateInt( "weaponcount", index );

	const idMaterial *material = declManager->FindMaterial( weapon->GetIcon() );
	if ( material ) {
		material->SetSort( SS_GUI );
	}			

	material = declManager->FindMaterial( weapon->spawnArgs.GetString( "inv_icon" ) );

	hud->SetStateString( "weapicon", weapon->GetIcon() );
	hud->SetStateString( "ammoIcon", weapon->spawnArgs.GetString( "inv_icon" ) );
 	hud->SetStateInt( "player_weapon", currentWeapon );
	hud->SetStateInt( "player_lastweapon", previousWeapon );
	int hud_idealWeapon = ( displayWeapon != -1 ) ? displayWeapon : idealWeapon;
	// The HUD state is case-insensitive; each library's own spelling keeps its
	// saves' HUD state byte for byte.
	hud->SetStateInt( gameLocal.isMultiplayer ? "player_idealWeapon" : "player_idealweapon", hud_idealWeapon );
	// unused in q4mp hud.gui; the single-player HUDs read it
	if ( !gameLocal.isMultiplayer ) {
		hud->SetStateInt( "player_idealIndex", idealIndex );
	}

	// Weapon name for weapon selection
	const idDeclEntityDef* w = GetWeaponDef( ( displayWeapon != -1 ) ? displayWeapon : idealWeapon );
	if ( w ) {
		idStr langToken = w->dict.GetString( "inv_name" );
		hud->SetStateString( "weaponname", common->GetLocalizedString( langToken ) );
	}

	UpdateHudAmmo( hud );
 			
 	if ( cursor ) {
 		weapon->UpdateCrosshairGUI( cursor );

		// mekberg: force a redraw so ON_INIT gets called and doesn't stomp all over
		//			the color values we set in weaponChange.
		cursor->Redraw( gameLocal.time );
		cursor->HandleNamedEvent( "weaponChange" );
	}

	hud->HandleNamedEvent( "weaponChange" );
	hud->StateChanged( gameLocal.time ); 			
	weaponChangeIconsUp = true;
}

void idPlayer::UpdateHudPowerUps( idUserInterface *_hud ) {
	assert( _hud );
	
	int i, index;

	// openQ4: what the last update showed.
	const bool carried = _hud->GetStateInt( "powerup_flag_visible" ) != 0;
	// The stock clearPowerups event is not sent: every slot and the flag are
	// written below, shown or hidden. Sent every frame, it ran the script's six
	// writes, flipped each live slot to 0 and back to 1 (so the HUD's state
	// never rested and the Remastered document re-evaluated every frame a
	// powerup was held), and dropped the GUI's evaluated-state cache.

	bool flag = false;
	for ( i = 0, index = 0; i < POWERUP_MAX; i++ ) {
		// Do we have this powerup?
		if ( !(inventory.powerups & ( 1 << i ) ) ) {
			continue;
		}

		if ( inventory.powerupEndTime[i] > gameLocal.time || inventory.powerupEndTime[i] == -1 ) {
			// If there is still time remaining on the powerup then update the hud
			// for flags, set the powerup_flag_* variables, which give us a special pulsing flag display
			if( i == POWERUP_CTF_MARINEFLAG || i == POWERUP_CTF_STROGGFLAG || i == POWERUP_CTF_ONEFLAG ) {
				_hud->SetStateInt( "powerup_flag_visible", 1 );
				flag = true;
			} else if ( index < 5 ) {
				_hud->SetStateString ( va("powerup%d_icon", index ), GetPowerupIcon( i ) );
				_hud->SetStateString ( va("powerup%d_time", index ), inventory.powerupEndTime[i] == -1 ? "" : va( "%d" , (int)MS2SEC(inventory.powerupEndTime[i] - gameLocal.time) + 1 ) );
				_hud->SetStateInt ( va( "powerup%d_visible", index ), 1 );
				// openQ4: the Remastered countdown ring's remaining share, in 60ths
				const int duration = GetPowerupDuration( i );
				_hud->SetStateFloat( va( "oq4_powerup%d_left", index ), inventory.powerupEndTime[i] == -1 || duration <= 0 ? 1.0f :
					idMath::ClampFloat( 0.0f, 1.0f, ceilf( 60.0f * (float)( inventory.powerupEndTime[i] - gameLocal.time ) / (float)duration ) / 60.0f ) );
				index++;
			}

			continue;
		}
	}
	// openQ4: the slots past the last powerup, and the flag, hide explicitly;
	// the Remastered HUD never sees the stock script's clearPowerups writes.
	for ( ; index < 5; index++ ) {
		_hud->SetStateInt( va( "powerup%d_visible", index ), 0 );
	}
	if ( !flag ) {
		_hud->SetStateInt( "powerup_flag_visible", 0 );
	}
	// The Remastered carried flag beats only while it shows.
	if ( flag != carried ) {
		_hud->HandleNamedEvent( "oq4_carriedFlag" );
	}
}

/*
===============
idPlayer::WeaponKeyRefused

openQ4: whether a weapon key would leave the choice unchanged because the
weapon is missing or out of ammunition (SelectWeapon's own refusals).
===============
*/
bool idPlayer::WeaponKeyRefused( int num ) {
	if ( num < 0 || num >= MAX_WEAPONS ) {
		return false;
	}
	const char *weap = spawnArgs.GetString( va( "def_weapon%d", num ) );
	if ( !weap[ 0 ] || !( inventory.weapons & ( 1 << num ) ) ) {
		return true;
	}
	return !inventory.HasAmmo( weap ) && !spawnArgs.GetBool( va( "weapon%d_allowempty", num ) );
}

/*
===============
idPlayer::RefuseWeaponSelection

openQ4: tells the HUD that a weapon key changed nothing, so the Remastered
weapon strip can show the refusal. `num` is the weapon asked for, or -1 when
there was nothing else to cycle to. The stock HUD has no such event.
===============
*/
void idPlayer::RefuseWeaponSelection( int num ) {
	if ( !hud || entityNumber != gameLocal.localClientNum ) {
		return;
	}
	if ( !weaponEnabled || spectating || hiddenWeapon || gameLocal.inCinematic || health <= 0 || !inventory.weapons ) {
		return;
	}
	if ( gameLocal.world && gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) ) {
		return;
	}
	// An empty weapon's slot shows why: publish its ammunition as it is now.
	if ( num >= 0 && num < MAX_WEAPONS && ( inventory.weapons & ( 1 << num ) ) ) {
		const char *weap = spawnArgs.GetString( va( "def_weapon%d", num ) );
		if ( weap[ 0 ] ) {
			hud->SetStateInt( va( "weapon%d_ammo", num ), inventory.ammo[ inventory.AmmoIndexForWeaponClass( weap ) ] );
		}
	}
	hud->SetStateInt( "weapon_refused", num );
	hud->HandleNamedEvent( "weaponRefused" );
	hud->StateChanged( gameLocal.time );
	// Firing closes the strip, as after a change.
	weaponChangeIconsUp = true;
}

/*
===============
idPlayer::StartRadioChatter
===============
*/
void idPlayer::StartRadioChatter ( void ) {
	if ( hud ) {
		hud->HandleNamedEvent( "radioChatterUp" );
	}
	if ( vehicleController.IsDriving ( ) ) {
		vehicleController.StartRadioChatter ( );
	}
}

/*
===============
idPlayer::StopRadioChatter
===============
*/
void idPlayer::StopRadioChatter ( void ) {
	if ( hud ) {
		hud->HandleNamedEvent( "radioChatterDown" );
	}
	if ( vehicleController.IsDriving( ) ) {
		vehicleController.StopRadioChatter( );
	}
}

/*
===============
idPlayer::DrawShadow
===============
*/
void idPlayer::DrawShadow( renderEntity_t *headRenderEnt ) {
	if ( gameLocal.isMultiplayer && g_skipPlayerShadowsMP.GetBool() ) {
		// Disable all player shadows for the local client
		renderEntity.suppressShadowInViewID	= gameLocal.localClientNum+1;
 		if ( headRenderEnt ) {
 			headRenderEnt->suppressShadowInViewID = gameLocal.localClientNum+1;
   		}
	} else if ( gameLocal.isMultiplayer || g_showPlayerShadow.GetBool() || pm_thirdPerson.GetBool() ) {
		// Show all player shadows
		renderEntity.suppressShadowInViewID	= 0;
 		if ( headRenderEnt ) {
			headRenderEnt->suppressShadowInViewID = 0;
		}
	} else {
		// Only show player shadows for other clients
		renderEntity.suppressShadowInViewID	= entityNumber+1;
 		if ( headRenderEnt ) {
 			headRenderEnt->suppressShadowInViewID = entityNumber+1;
		}
	}
}

/*
================
idPlayer::UpdateMultiplayerVisibilityEffects
================
*/
void idPlayer::UpdateMultiplayerVisibilityEffects( renderEntity_t *headRenderEnt ) {
	renderEntity_t *weaponRenderEnt = NULL;
	if ( weaponWorldModel ) {
		weaponRenderEnt = weaponWorldModel->GetRenderEntity();
	}

	Player_ClearVisibilityEffects( &renderEntity );
	Player_ClearVisibilityEffects( headRenderEnt );
	Player_ClearVisibilityEffects( weaponRenderEnt );
	if ( weaponRenderEnt != NULL ) {
		weaponRenderEnt->flatDiffuseFlags = 0;
	}

	if ( !gameLocal.isMultiplayer ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_NOT_MULTIPLAYER, "skipped: not a multiplayer game" );
		return;
	}
	if ( IsHidden() || fl.hidden ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_HIDDEN, "skipped: body is hidden" );
		return;
	}
	if ( spectating ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_SPECTATING, "skipped: spectating, so there is no body to mark" );
		return;
	}
	if ( health <= 0 ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_DEAD, "skipped: dead" );
		return;
	}

	idPlayer *localViewer = gameLocal.GetLocalPlayer();
	if ( localViewer == NULL ) {
		const int demoFollowClient = gameLocal.GetDemoFollowClient();
		if ( demoFollowClient >= 0 ) {
			localViewer = gameLocal.GetClientByNum( demoFollowClient );
		}
	}
	if ( localViewer == NULL ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_NO_VIEWER,
			"skipped: no local viewer (dedicated server or demo with no follow)" );
		return;
	}

	bool spectatorView = false;
	idPlayer *reference = Player_VisibilityReference( localViewer, spectatorView );

	if ( reference == this ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_IS_VIEWER, "skipped: this is the viewer" );
		return;
	}
	// A live viewer has to be alive to be shown anything. A spectator always is -
	// free flight has no reference player to be alive or dead in the first place.
	if ( !spectatorView && reference->health <= 0 ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_VIEWER_DEAD, "skipped: viewer is dead" );
		return;
	}
	// Instances partition a match into separate games. A spectator belongs to one
	// even while flying free, so the test falls back to its own.
	const idPlayer *instanceOwner = ( reference != NULL ) ? reference : localViewer;
	if ( instanceOwner->GetInstance() != instance ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_OTHER_INSTANCE, "skipped: viewer is in another instance" );
		return;
	}

	const bool teamColor = Player_VisibilityUsesTeamColor( reference, this );
	if ( idItem::UsesFlatOpponentWeapons() && !teamColor && weaponRenderEnt != NULL &&
		weaponRenderEnt->flatDiffuseColor.w > 0.0f ) {
		weaponRenderEnt->flatDiffuseFlags = REF_FLAT_DIFFUSE;
	}

	const float outlineStrength = Player_VisibilityStrength( spectatorView, teamColor,
		cl_player_outline_team, cl_player_outline_enemy );
	const float rimlightStrength = Player_VisibilityStrength( spectatorView, teamColor,
		cl_player_rimlight_team, cl_player_rimlight_enemy );
	const float brightSkinStrength = Player_VisibilityStrength( spectatorView, teamColor,
		cl_player_brightskin_team, cl_player_brightskin_enemy );
	if ( outlineStrength <= 0.0f && rimlightStrength <= 0.0f && brightSkinStrength <= 0.0f ) {
		Player_ReportVisibilityEffects( entityNumber, PVR_NO_STRENGTH, "skipped: every strength cvar that applies is zero" );
		return;
	}

	idVec4 outlineColor;
	idVec4 rimlightColor;
	idVec4 brightSkinColor;
	outlineColor.Zero();
	rimlightColor.Zero();
	brightSkinColor.Zero();

	if ( outlineStrength > 0.0f ) {
		outlineColor = Player_VisibilityColor( teamColor, outlineStrength );
	}
	if ( rimlightStrength > 0.0f ) {
		rimlightColor = Player_VisibilityColor( teamColor, rimlightStrength );
	}
	if ( brightSkinStrength > 0.0f ) {
		brightSkinColor = Player_BrightSkinColor( teamColor, brightSkinStrength );
	}

	// An ally, and everyone once you are spectating, gets a ring wherever they are:
	// both are cases where knowing where people stand is the whole point, and
	// neither leaks anything the viewer is not entitled to. An opponent seen by a
	// live player stays depth tested and bounded by what they can actually see.
	//
	// THROUGH_WORLD carries NODEPTH with it - the renderer draws that implication
	// itself - but both are set here so the flags read as what was asked for.
	const bool throughWorld = teamColor || spectatorView;
	const int outlineFlags = throughWorld ? ( REF_OUTLINE_NODEPTH | REF_OUTLINE_THROUGH_WORLD ) : 0;
	const float outlineWidth = idMath::ClampFloat( 0.5f, 6.0f, cl_player_outline_width.GetFloat() );

	Player_SetVisibilityEffects( &renderEntity, outlineColor, outlineWidth, outlineFlags, rimlightColor, brightSkinColor );
	Player_SetVisibilityEffects( headRenderEnt, outlineColor, outlineWidth, outlineFlags, rimlightColor, brightSkinColor );
	Player_SetVisibilityEffects( weaponRenderEnt, outlineColor, outlineWidth, outlineFlags, rimlightColor, brightSkinColor );

	// Body, head and world weapon are three separate render entities, and a missing
	// one is the likeliest reason an overlay looks like it only half applied.
	const int reasonId = PVR_APPLIED
		| ( teamColor ? PVR_APPLIED_TEAM_COLOR : 0 )
		| ( spectatorView ? PVR_APPLIED_SPECTATING : 0 )
		| ( headRenderEnt != NULL ? PVR_APPLIED_HEAD : 0 )
		| ( weaponRenderEnt != NULL ? PVR_APPLIED_WEAPON : 0 )
		| ( throughWorld ? PVR_APPLIED_THROUGH : 0 );
	Player_ReportVisibilityEffects( entityNumber, reasonId, va( "applied as %s%s (body%s%s)%s",
		teamColor ? "team" : "opponent",
		spectatorView ? ", spectating" : "",
		headRenderEnt != NULL ? " + head" : ", no head",
		weaponRenderEnt != NULL ? " + world weapon" : ", no world weapon",
		throughWorld ? ", outline through the world" : "" ) );
}

/*
===============
idPlayer::UpdateZoomGuiViewState
===============
*/
void idPlayer::UpdateZoomGuiViewState( void ) {
	if ( !zoomed && !g_debugYawHud.GetBool() ) {
		return;
	}

	idUserInterface *activeZoomGui = NULL;
	if ( vehicleController.IsDriving() ) {
		rvVehicle *vehicle = vehicleController.GetVehicle();
		rvVehiclePosition *position = vehicle ? vehicle->GetPosition( vehicleController.GetPosition() ) : NULL;
		rvVehicleWeapon *vehicleWeapon = position ? position->GetActiveWeapon() : NULL;
		activeZoomGui = vehicleWeapon ? vehicleWeapon->GetZoomGui() : NULL;
	} else if ( weapon != NULL ) {
		activeZoomGui = weapon->GetZoomGui();
	}
	if ( activeZoomGui == NULL ) {
		return;
	}

	// Scope markings are presentation state. At refresh rates above the game
	// tick, use the interpolated camera that is actually being drawn instead of
	// the weapon's last authoritative simulation axis.
	const idMat3 &presentedViewAxis = renderView != NULL ? renderView->viewaxis : firstPersonViewAxis;
	const float presentedYaw = presentedViewAxis.ToAngles().yaw;
	if ( activeZoomGui == lastPresentedScopeGui && presentedYaw == lastPresentedScopeYaw ) {
		return;
	}
	lastPresentedScopeGui = activeZoomGui;
	lastPresentedScopeYaw = presentedYaw;
	activeZoomGui->SetStateFloat( "playerYaw", presentedYaw );
	activeZoomGui->StateChanged( gameLocal.time );
}

/*
===============
Player_RefreshCrosshairGUI

openQ4: the crosshair cvars reach the cursor GUI through
rvWeapon::UpdateCrosshairGUI, which runs on a weapon change or a respawn. Stock
re-ran it on a g_crosshairColor change on the Xbox 360 only, so on PC a new
color or custom crosshair waited for the next weapon change. This applies one
on the frame after it is made, on every platform and for any viewed cursor.
Each drawn frame tests three modified flags; the cursor is touched only when
one is set. Call it after the cursor's redraw: the first redraw runs the
GUI's onInit, which resets the combat windows to white.
===============
*/
static void Player_RefreshCrosshairGUI( idUserInterface *cursor, const rvWeapon *weapon, bool driving ) {
	if ( !g_crosshairColor.IsModified() && !g_crosshairCustom.IsModified() && !g_crosshairCustomFile.IsModified() ) {
		return;
	}
	// A vehicle's cursor takes its weapon's art and g_crosshairColor every
	// frame, and leaving the vehicle restores the on-foot art from the cvars.
	if ( !driving ) {
		if ( weapon == NULL ) {
			return;
		}
		weapon->UpdateCrosshairGUI( cursor );
	}
	// the combat windows copy gui::crossColor into their matcolor on this event
	cursor->HandleNamedEvent( "weaponChange" );
	g_crosshairColor.ClearModified();
	g_crosshairCustom.ClearModified();
	g_crosshairCustomFile.ClearModified();
}

/*
===============
idPlayer::DrawHUD
===============
*/
void idPlayer::DrawHUD( idUserInterface *_hud ) {
#ifdef __ANDROID__
	if ( this == gameLocal.GetLocalPlayer() ) {
		cvarSystem->SetCVarBool( "ui_touchCanReload", weapon && !spectating && weapon->ClipSize() > 0 );
		cvarSystem->SetCVarBool( "ui_touchCanZoom", weapon && !spectating && weapon->GetZoomFov() > 0 );
	}
#endif
	idUserInterface * cursor = idPlayer::cursor;
	if ( _hud ) {
		_hud->SetStateInt( "radio_audio_emitter", GetSoundEmitter() );
		_hud->SetStateInt( "radio_audio_channel", SND_CHANNEL_RADIO );
	}
 
	if ( gameLocal.GetLocalPlayer() ) {
		if ( team != gameLocal.GetLocalPlayer()->hudTeam && _hud ) {
			_hud->HandleNamedEvent( (team ? "setTeam_strogg" : "setTeam_marine") );	
			gameLocal.GetLocalPlayer()->hudTeam = team;
		}
	}

	// if updating the hud of a followed client
	idPlayer *p = gameLocal.GetLocalPlayer();
	if ( p && p != this && p->spectating && p->spectator == entityNumber ) {
		cursor = p->GetCursorGUI();
		if ( cursor ) {
			cursor->HandleNamedEvent( "showCrossCombat" );
		}
	}		

	if ( disableHud || influenceActive != INFLUENCE_NONE || privateCameraView || !_hud || !g_showHud.GetBool() ) {
		return;
	}

	{
		enum yawDebugField_t {
			YAWDBG_VIEW = 0,
			YAWDBG_CMD,
			YAWDBG_USERCMD,
			YAWDBG_DELTA,
			YAWDBG_PREDICTED,
			YAWDBG_VIEWBOB,
			YAWDBG_VIEWOFFSET,
			YAWDBG_COMBINED,
			YAWDBG_VIEWAXIS,
			YAWDBG_FIRSTPERSON,
			YAWDBG_RENDERVIEW,
			YAWDBG_SCOPEGUI,
			YAWDBG_GRAVITYAXIS,
			YAWDBG_COUNT
		};

		static bool yawDebugVisible = false;
		static int yawDebugEntity = -1;
		static float yawDebugPrev[YAWDBG_COUNT] = { 0.0f };

		if ( g_debugYawHud.GetBool() ) {
			float yawCurrent[YAWDBG_COUNT];
			yawCurrent[YAWDBG_VIEW] = idMath::AngleNormalize180( viewAngles.yaw );
			yawCurrent[YAWDBG_CMD] = idMath::AngleNormalize180( cmdAngles.yaw );
			yawCurrent[YAWDBG_USERCMD] = idMath::AngleNormalize180( SHORT2ANGLE( usercmd.angles[YAW] ) );
			yawCurrent[YAWDBG_DELTA] = idMath::AngleNormalize180( deltaViewAngles[YAW] );
			yawCurrent[YAWDBG_PREDICTED] = idMath::AngleNormalize180( predictedAngles.yaw );
			yawCurrent[YAWDBG_VIEWBOB] = idMath::AngleNormalize180( viewBobAngles.yaw );
			yawCurrent[YAWDBG_VIEWOFFSET] = idMath::AngleNormalize180( playerView.AngleOffset().yaw );
			yawCurrent[YAWDBG_COMBINED] = idMath::AngleNormalize180( ( viewAngles + viewBobAngles + playerView.AngleOffset() ).yaw );
			yawCurrent[YAWDBG_VIEWAXIS] = idMath::AngleNormalize180( viewAxis[0].ToYaw() );
			yawCurrent[YAWDBG_FIRSTPERSON] = idMath::AngleNormalize180( firstPersonViewAxis.ToAngles().yaw );

			const bool hasRenderView = ( renderView != NULL );
			yawCurrent[YAWDBG_RENDERVIEW] = hasRenderView ? idMath::AngleNormalize180( renderView->viewaxis.ToAngles().yaw ) : 0.0f;

			const bool hasScopeGui = ( weapon != NULL && weapon->GetZoomGui() != NULL );
			yawCurrent[YAWDBG_SCOPEGUI] = hasScopeGui ? idMath::AngleNormalize180( weapon->GetZoomGui()->State().GetFloat( "playerYaw" ) ) : 0.0f;
			yawCurrent[YAWDBG_GRAVITYAXIS] = idMath::AngleNormalize180( physicsObj.GetGravityAxis()[0].ToYaw() );

			const bool yawDebugReset = !yawDebugVisible || yawDebugEntity != entityNumber;
			if ( yawDebugReset ) {
				for ( int i = 0; i < YAWDBG_COUNT; ++i ) {
					yawDebugPrev[i] = yawCurrent[i];
				}
			}

			idStr yawDebugText;
			yawDebugText += va( "YawDbg t:%d zoom:%d pmz:%d\n",
								gameLocal.time,
								zoomed ? 1 : 0,
								pm_isZoomed.GetInteger() );
			yawDebugText += va( "view %7.3f (%+7.3f) cmd %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_VIEW], idMath::AngleDelta( yawCurrent[YAWDBG_VIEW], yawDebugPrev[YAWDBG_VIEW] ),
								yawCurrent[YAWDBG_CMD], idMath::AngleDelta( yawCurrent[YAWDBG_CMD], yawDebugPrev[YAWDBG_CMD] ) );
			yawDebugText += va( "raw  %7.3f (%+7.3f) dlt %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_USERCMD], idMath::AngleDelta( yawCurrent[YAWDBG_USERCMD], yawDebugPrev[YAWDBG_USERCMD] ),
								yawCurrent[YAWDBG_DELTA], idMath::AngleDelta( yawCurrent[YAWDBG_DELTA], yawDebugPrev[YAWDBG_DELTA] ) );
			yawDebugText += va( "prd  %7.3f (%+7.3f) bob %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_PREDICTED], idMath::AngleDelta( yawCurrent[YAWDBG_PREDICTED], yawDebugPrev[YAWDBG_PREDICTED] ),
								yawCurrent[YAWDBG_VIEWBOB], idMath::AngleDelta( yawCurrent[YAWDBG_VIEWBOB], yawDebugPrev[YAWDBG_VIEWBOB] ) );
			yawDebugText += va( "off  %7.3f (%+7.3f) cmb %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_VIEWOFFSET], idMath::AngleDelta( yawCurrent[YAWDBG_VIEWOFFSET], yawDebugPrev[YAWDBG_VIEWOFFSET] ),
								yawCurrent[YAWDBG_COMBINED], idMath::AngleDelta( yawCurrent[YAWDBG_COMBINED], yawDebugPrev[YAWDBG_COMBINED] ) );
			yawDebugText += va( "vax  %7.3f (%+7.3f) fpa %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_VIEWAXIS], idMath::AngleDelta( yawCurrent[YAWDBG_VIEWAXIS], yawDebugPrev[YAWDBG_VIEWAXIS] ),
								yawCurrent[YAWDBG_FIRSTPERSON], idMath::AngleDelta( yawCurrent[YAWDBG_FIRSTPERSON], yawDebugPrev[YAWDBG_FIRSTPERSON] ) );
			yawDebugText += va( "rva  %7.3f (%+7.3f) gui %7.3f (%+7.3f)\n",
								yawCurrent[YAWDBG_RENDERVIEW], idMath::AngleDelta( yawCurrent[YAWDBG_RENDERVIEW], yawDebugPrev[YAWDBG_RENDERVIEW] ),
								yawCurrent[YAWDBG_SCOPEGUI], idMath::AngleDelta( yawCurrent[YAWDBG_SCOPEGUI], yawDebugPrev[YAWDBG_SCOPEGUI] ) );
			yawDebugText += va( "grav %7.3f (%+7.3f) rv? %d gui? %d weap %s",
								yawCurrent[YAWDBG_GRAVITYAXIS], idMath::AngleDelta( yawCurrent[YAWDBG_GRAVITYAXIS], yawDebugPrev[YAWDBG_GRAVITYAXIS] ),
								hasRenderView ? 1 : 0,
								hasScopeGui ? 1 : 0,
								weapon ? weapon->GetClassname() : "<none>" );

			_hud->SetStateString( "viewcomments", yawDebugText.c_str() );
			_hud->HandleNamedEvent( "showViewComments" );

			for ( int i = 0; i < YAWDBG_COUNT; ++i ) {
				yawDebugPrev[i] = yawCurrent[i];
			}
			yawDebugVisible = true;
			yawDebugEntity = entityNumber;
		} else if ( yawDebugVisible ) {
			_hud->SetStateString( "viewcomments", "" );
			_hud->HandleNamedEvent( "hideViewComments" );
			yawDebugVisible = false;
			yawDebugEntity = -1;
		}
	}

	if ( objectiveSystemOpen ) {
		if ( !GuiActive() ) {
			// showing weapon zoom gui when objectives are open because that's the way I'z told to make it werkz
			// openQ4 VR: the scope picture is head-locked on the HUD, so it would
			// point where the head looks; while a controller aims, the laser dot
			// in the magnified eyes is the reticle
			if ( weapon && weapon->GetZoomGui() && zoomed && !IsVRHandAiming() ) {
				weapon->GetZoomGui()->Redraw( gameLocal.time );
			}
		}
		return;
	}

	if ( gameLocal.isMultiplayer ) {
	_hud->SetStateBool( "mp", true );
	} else {
		_hud->SetStateBool( "mp", false );
	}

	// Draw the cinematic hud when in a cinematic
	if ( gameLocal.GetCamera() ) {
		if ( cinematicHud && ( !gameLocal.isMultiplayer || !(gameLocal.editors & EDITOR_MODVIEW) ) ) {
			cinematicHud->Redraw( gameLocal.time );
		}
		return;
	}
	
	// Let the vehicle draw the hud instead
	if ( vehicleController.IsDriving( ) ) {
		if ( !gameDebug.IsHudActive( DBGHUD_ANY ) ) {
			vehicleController.DrawHUD( );
			if ( cursor && health > 0 && weaponWheelBlend <= 0.01f ) {			
				// mekberg: adjustable crosshair size.
				static const idCVarSystem *cachedCrossSys = NULL;
				static idCVar *cvCrossSize = NULL;
				if ( cachedCrossSys != cvarSystem && cvarSystem != NULL ) {
					cachedCrossSys = cvarSystem;
					cvCrossSize = cvarSystem->Find( "g_crosshairSize" );
				}
				const int rawCrossSize = cvCrossSize ? cvCrossSize->GetInteger() : cvarSystem->GetCVarInteger( "g_crosshairSize" );
				const int crossSize = rawCrossSize - rawCrossSize % 8;
				if ( crossSize != rawCrossSize ) {
					if ( cvCrossSize ) {
						cvCrossSize->SetInteger( crossSize );
					} else {
						cvarSystem->SetCVarInteger( "g_crosshairSize", crossSize );
					}
				}
				cursor->SetStateInt( "g_crosshairSize", crossSize );
				cursor->SetStateBool( "vehiclecursor", true );

				vehicleController.UpdateCursorGUI( cursor );
				cursor->Redraw( gameLocal.time );
				if ( rvAnimatedCrosshair::ConsumeToggle() ) {
					g_crosshairColor.SetModified();
				}
				Player_RefreshCrosshairGUI( cursor, weapon, true );
				// openQ4: the gun of the seat, drawn live in place of its picture
				rvVehicle *crosshairVehicle = vehicleController.GetVehicle();
				rvVehiclePosition *crosshairSeat = crosshairVehicle != NULL ? crosshairVehicle->GetPosition( vehicleController.GetPosition() ) : NULL;
				rvAnimatedCrosshair::Draw( cursor, NULL, crosshairSeat != NULL ? crosshairSeat->GetActiveWeapon() : NULL );
			}
		}
		_hud = GetHud();
		// Boss bar
		if ( _hud && _hud->State().GetInt( "boss_health", "-1" ) != (bossEnemy ? bossEnemy->health : -1) ) {
			if ( !bossEnemy || bossEnemy->health <= 0 ) {
				bossEnemy = NULL;
				_hud->SetStateInt( "boss_health", -1 );
				_hud->HandleNamedEvent( "hideBossBar" );			
 				_hud->HandleNamedEvent( "hideBossShieldBar" ); // grrr, for boss buddy..but maybe other bosses will have shields?
			} else {			
				_hud->SetStateInt( "boss_health", bossEnemy->health );
				_hud->HandleNamedEvent( "updateBossBar" );
			}
		}
		return;
	}
	
	if ( cursor ) {
		cursor->SetStateBool( "vehiclecursor", false );
	}
	
	// FIXME: this is temp to allow the sound meter to show up in the hud
	// it should be commented out before shipping but the code can remain
	// for mod developers to enable for the same functionality
	{
		static const idCVarSystem *cachedSoundMeterSys = NULL;
		static idCVar *cvShowLevelMeter = NULL;
		if ( cachedSoundMeterSys != cvarSystem && cvarSystem != NULL ) {
			cachedSoundMeterSys = cvarSystem;
			cvShowLevelMeter = cvarSystem->Find( "s_showLevelMeter" );
		}
		_hud->SetStateInt( "s_debug", cvShowLevelMeter ? cvShowLevelMeter->GetInteger() : cvarSystem->GetCVarInteger( "s_showLevelMeter" ) );
	}

	// openQ4: an Arena presentation shot is a camera, not the player's eyes. The
	// crosshair, the zoom and the status bar would sit over the cinematic card;
	// the mphud below still draws, because it carries the letterbox and cards.
	const bool arenaPresentation = gameLocal.isMultiplayer &&
		gameLocal.mpGame.ArenaCampaignPresentationActive();

	// don't draw main hud in spectator (only mphud)
	if ( !spectating && !arenaPresentation && !gameDebug.IsHudActive( DBGHUD_ANY ) ) {
		// weapon targeting crosshair; a third-person, chase or death camera is
		// not the weapon's line of sight, so it gets neither crosshair nor scope
		if ( !GuiActive() && FollowCameraMode() == FOLLOW_CAMERA_FIRST ) {
			// openQ4 VR: the scope picture is head-locked on the HUD, so it would
			// point where the head looks; while a controller aims, the laser dot
			// in the magnified eyes is the reticle
			if ( weapon && weapon->GetZoomGui() && zoomed && !IsVRHandAiming() ) {
				weapon->GetZoomGui()->Redraw( gameLocal.time );
			}
			// openQ4 VR: the weapon hand aims, so a screen-centre crosshair would lie.
			// The weapon wheel hides it, as it does over a vehicle's.
			if ( cursor && health > 0 && !IsVRHandAiming() && weaponWheelBlend <= 0.01f ) {
				// Pass the current weapon to the cursor gui for custom crosshairs
				static const idCVarSystem *cachedFootCrossSys = NULL;
				static idCVar *cvFootCrossSize = NULL;
				if ( cachedFootCrossSys != cvarSystem && cvarSystem != NULL ) {
					cachedFootCrossSys = cvarSystem;
					cvFootCrossSize = cvarSystem->Find( "g_crosshairSize" );
				}
				const int rawCrossSize = cvFootCrossSize ? cvFootCrossSize->GetInteger() : cvarSystem->GetCVarInteger( "g_crosshairSize" );
				const int crossSize = rawCrossSize - rawCrossSize % 8;
				if ( crossSize != rawCrossSize ) {
					if ( cvFootCrossSize ) {
						cvFootCrossSize->SetInteger( crossSize );
					} else {
						cvarSystem->SetCVarInteger( "g_crosshairSize", crossSize );
					}
				}
				cursor->SetStateInt( "g_crosshairSize", crossSize );
				cursor->Redraw( gameLocal.time );
				// openQ4: switching the animated crosshair hands the combat picture
				// over, or back, through the same refresh as a color change
				if ( rvAnimatedCrosshair::ConsumeToggle() ) {
					g_crosshairColor.SetModified();
				}
				Player_RefreshCrosshairGUI( cursor, weapon, false );

				// openQ4: the weapon's design drawn live in place of the cursor's
				// picture; it takes the hit marker's pulse with it
				rvAnimatedCrosshair::Draw( cursor, weapon, NULL );

				// openQ4: over the crosshair, and under the crosshair's own
				// gating - no marker in a gui, a vehicle, or while dead
				rvHitMarker::Draw();
			}
		}	

		UpdateHudStats( _hud );

		// openQ4: The Awakening's HUD turns its ship panel's view cone (m03, on
		// foot) by the view's yaw, which its game code wrote here; retail's HUD
		// does not read it, and writing a changing yaw every render frame defeats
		// ui_retainedHudStateCache on retail SP HUDs.
		if ( !gameLocal.isMultiplayer && FS_AwakeningActive() ) {
			float playerYaw = ( renderView != NULL ? renderView->viewaxis : firstPersonViewAxis ).ToAngles().yaw;
			vrFrameState_t vrFrame;
			float vrTrackingYaw = 0.0f;
			if ( GetVRView( vrFrame, vrTrackingYaw ) && vrFrame.head.valid ) {
				playerYaw = idMath::AngleNormalize360( vrTrackingYaw + VR_PoseHeading( vrFrame.head ) );
			}
			_hud->SetStateFloat( "playerYaw", playerYaw );
		}
		// Project against the actual presentation camera, after the scene and
		// below HUD panels and wheels. DrawHUD owns cinematic/GUI/vehicle gates.
		gameLocal.mpGame.objectiveMarkers.Draw( this, _hud, GetRenderView() );

		if ( focusBrackets ) {
			if ( vrSystem != NULL && vrSystem->IsActive() ) {
				// openQ4 VR: interact brackets render in 3D world space per eye
				// (GetVRInteractBrackets) rather than on the floating 2D HUD.
				focusBrackets->SetStateBool( "2d_calc", false );
			} else if ( focusBrackets->State().GetBool( "2d_calc" ) ) {
				// If 2d_calc is still true then the gui didnt render so we can abandon it
				focusBrackets->SetStateBool( "2d_calc", false );
				focusBrackets = NULL;
				focusBracketsTime = 0;
				focusBracketsEnt = NULL;
				focusBracketsGuiId = 0;
				_hud->HandleNamedEvent( "hideBrackets" );
			} else {
				_hud->SetStateString( "bracket_left", focusBrackets->State().GetString( "2d_min_x" ) );
				_hud->SetStateString( "bracket_top", focusBrackets->State().GetString( "2d_min_y" ) );
				_hud->SetStateFloat( "bracket_width", focusBrackets->State().GetFloat( "2d_max_x" ) - focusBrackets->State().GetFloat( "2d_min_x" ) );
				_hud->SetStateFloat( "bracket_height", focusBrackets->State().GetFloat( "2d_max_y" ) - focusBrackets->State().GetFloat( "2d_min_y" ) );
				// TODO: Find a way to get bracket text from gui to hud
			}
		}		
		// openQ4 VR: with the status on the wrists (vr_hudMode 1) the stock HUD
		// keeps its state but is not drawn; the weapon wheel still is (VR-09)
		if ( !VRWrist_HudOnWrists() ) {
			DrawHudWithStatusBar( _hud );
		}
		if ( !gameLocal.isMultiplayer ) {
			DrawWeaponWheel();
		}
	}

	if ( gameLocal.isMultiplayer ) {
		idUserInterface* _mphud = mphud;
		if ( gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer() != this ) {
			// if we're spectating someone else, use our local hud
			_mphud = gameLocal.GetLocalPlayer()->mphud;
		}
		if ( _mphud ) {
			gameLocal.mpGame.UpdateHud( _mphud );
			_mphud->Redraw( gameLocal.time );
		}
		
		if ( overlayHud && overlayHudTime > gameLocal.time && overlayHudTime != 0 ) {
			// openQ4: nothing over an Arena presentation shot but its own cards.
			if ( !arenaPresentation ) {
				overlayHud->Redraw( gameLocal.time );
			}
		} else {
			overlayHud = NULL;
			overlayHudTime = 0;
		}
	}
	if ( gameLocal.isMultiplayer ) {
		DrawWeaponWheel();
		// The local player's quick-chat wheel, also while following another player.
		if ( gameLocal.GetLocalPlayer() ) {
			gameLocal.GetLocalPlayer()->DrawQuickChat();
		}
	}
}

/*
===============
idPlayer::EnterCinematic
===============
*/
void idPlayer::EnterCinematic( void ) {
	Hide();

// RAVEN BEGIN
// jnewquist: Cinematics are letterboxed, this auto-fixes on widescreens
	g_fixedHorizFOV.SetBool(true);
// RAVEN END

   	if ( hud ) {
   		hud->HandleNamedEvent( "radioChatterDown" );
   	}
   	
   	cinematicHud = NULL;
   	
	// See if camera has custom cinematic gui
   	if ( gameLocal.GetCamera ( ) ) {
   		const char* guiCinematic;
   		guiCinematic = gameLocal.GetCamera()->spawnArgs.GetString ( "guiCinematic", "" );
   		if ( *guiCinematic ) {
			cinematicHud = uiManager->FindGui( guiCinematic, true, false, true );   		
		}
	}

	// Load default cinematic gui?
	if ( !cinematicHud ) {	
		const char* temp;
		if ( spawnArgs.GetString ( "cinematicHud", "", &temp ) ) {
			cinematicHud = uiManager->FindGui( temp, true, false, true );
		}
	}
	
   	// Have the cinematic hud start
   	if ( cinematicHud ) {	
   		cinematicHud->Activate ( true, gameLocal.time );
   		cinematicHud->HandleNamedEvent ( "cinematicStart" );
		if ( !gameLocal.isMultiplayer ) {
			cinematicHud->HandleNamedEvent ( "showLetterbox" );
		}
// RAVEN BEGIN
// jnewquist: Option to adjust vertical fov instead of horizontal for non 4:3 modes
		if ( gameLocal.GetScreenAspectRatio() > ( 4.0f / 3.0f ) ) {
			cinematicHud->HandleNamedEvent ( "hideLetterbox" );
		}
// RAVEN END
   	}
   	
   	physicsObj.SetLinearVelocity( vec3_origin );
   	
 	if ( weaponEnabled && weapon ) {
		//this preSave kills all effects and sounds that we don't need lingering around.
   		weapon->PreSave();
		weapon->EnterCinematic();
   	}

	// Reset state flags   
	memset( &pfl, 0, sizeof(pfl) );
	pfl.onGround = true;
	pfl.dead	 = (health <= 0);
}
   
/*
===============
idPlayer::ExitCinematic
===============
*/
void idPlayer::ExitCinematic( void ) {
  	Show();
   
// RAVEN BEGIN
// jnewquist: Cinematics are letterboxed, this auto-fixes on widescreens
	g_fixedHorizFOV.SetBool(false);
// RAVEN END

 	if ( weaponEnabled && weapon ) {
		//and this will restore them!
		weapon->PostSave();
   		weapon->ExitCinematic();
   	}
   
   	SetAnimState( ANIMCHANNEL_TORSO, "Torso_Idle", 0 );
	SetAnimState( ANIMCHANNEL_LEGS, "Legs_Idle", 0 );

   	UpdateState();
}

/*
===============
idPlayer::SkipCinematic
===============
*/
bool idPlayer::SkipCinematic( void ) {
	StartSound( "snd_skipcinematic", SND_CHANNEL_ANY, 0, false, NULL );
	return gameLocal.SkipCinematic();
}
   
/*
=====================
idPlayer::UpdateConditions
=====================
*/
void idPlayer::UpdateConditions( void ) {
	idVec3	velocity;
	float	fallspeed;
	float	forwardspeed;
	float	sidespeed;

	// minus the push velocity to avoid playing the walking animation and sounds when riding a mover
	velocity = physicsObj.GetLinearVelocity() - physicsObj.GetPushedLinearVelocity();
	fallspeed = velocity * physicsObj.GetGravityNormal();

 	if ( influenceActive ) {
 		pfl.forward		= false;
 		pfl.backward	= false;
 		pfl.strafeLeft	= false;
 		pfl.strafeRight	= false;
	} else if ( gameLocal.time - lastDmgTime < 500 ) {
		forwardspeed	= velocity * viewAxis[ 0 ];
		sidespeed		= velocity * viewAxis[ 1 ];
		pfl.forward		= pfl.onGround && ( forwardspeed > 20.01f );
		pfl.backward	= pfl.onGround && ( forwardspeed < -20.01f );
		pfl.strafeLeft	= pfl.onGround && ( sidespeed > 20.01f );
		pfl.strafeRight	= pfl.onGround && ( sidespeed < -20.01f );
 	} else if ( xyspeed > MIN_BOB_SPEED ) {
		pfl.forward		= pfl.onGround && ( usercmd.forwardmove > 0 );
		pfl.backward	= pfl.onGround && ( usercmd.forwardmove < 0 );
		pfl.strafeLeft	= pfl.onGround && ( usercmd.rightmove < 0 );
		pfl.strafeRight	= pfl.onGround && ( usercmd.rightmove > 0 );
 	} else {
 		pfl.forward		= false;
 		pfl.backward	= false;
 		pfl.strafeLeft	= false;
 		pfl.strafeRight	= false;
   	}

	pfl.run		= 1;
 	pfl.dead	= ( health <= 0 );
}

/*
==================
idPlayer::WeaponFireFeedback

Called when a weapon fires, generates head twitches, etc
==================
*/
void idPlayer::WeaponFireFeedback( const idDict *weaponDef ) {
	// force a blink
	blink_time = 0;

	lastWeaponFireTime = gameLocal.time;

	// play the fire animation
	pfl.weaponFired = true;

	// Bias the intent direction more heavily due to firing
	BiasIntentDir( viewAxis[0]*100.0f, 1.0f );

	// update view feedback
	playerView.WeaponFireFeedback( weaponDef );
}

/*
===============
idPlayer::StopFiring
===============
*/
void idPlayer::StopFiring( void ) {
	pfl.attackHeld	= false;
	pfl.weaponFired = false;
	pfl.reload		= false;
	if ( weapon ) {
		weapon->EndAttack();
	}
}

/*
===============
idPlayer::FireWeapon
===============
*/
void idPlayer::FireWeapon( void ) {
	idMat3 axis;
	idVec3 muzzle;

	if ( gameLocal.GetIsFrozen() && gameLocal.gameType == GAME_DEADZONE ) {
		return;
	}
	if ( privateCameraView ) {
		return;
	}

	if ( g_editEntityMode.GetInteger() ) {
		GetViewPos( muzzle, axis );
		gameLocal.editEntities->SelectEntity( muzzle, axis[0], this );	
		return;
	}

	// openQ4: a weapon may not start an attack while it is being swapped out.
	//
	// Both client think paths strip BUTTON_ATTACK for the whole of a weapon change
	// (idPlayer::LocalClientPredictionThink and idPlayer::NonLocalClientPredictionThink),
	// so no client ever animates a shot during that window.  idPlayer::Think does not,
	// which left the authoritative simulation firing the outgoing weapon while every
	// client showed it holstering.  Weapon_Combat calls PutAway() and then FireWeapon()
	// in the same frame, so the outgoing weapon could even be told to begin a fresh
	// attack after it had been told to lower - the shotgun re-enters "Fire" from its own
	// fire loop without re-testing wsfl.lowerWeapon, and spends another shell nobody saw.
	// This is unmissable with the pickup auto-switch, which opens the window with no
	// input from the player at all: run over a weapon with the trigger held and the
	// server fires shots the shooter never sees.
	//
	// Raven patched exactly this for the lightning gun only (NoFireWhileSwitching), and
	// their comment - "consistent with the visual feedback clients are getting" - is the
	// argument for applying it to every weapon.  It is also what Q3/QL do: no firing
	// during a weapon change.
	const bool noFireWhileSwitching =
		( gameLocal.isMultiplayer && idealWeapon != currentWeapon && weapon->NoFireWhileSwitching() );

	if ( noFireWhileSwitching ) {
		// Answered before the IsReloading() branch below on purpose: CancelReload()
		// raises wsfl.attack, which would restart the fire cycle of a weapon that is
		// already lowering.
		StopFiring();
	} else if ( !hiddenWeapon && weapon->IsReady() ) {
		if ( weapon->AmmoInClip() || weapon->AmmoAvailable() ) {
			pfl.attackHeld = true;
			weapon->BeginAttack();
		} else {
			pfl.attackHeld = false;
			pfl.weaponFired = false;
			StopFiring();
			NextBestWeapon();
		}
	}
	// If reloading when fire is hit cancel the reload
	else if ( weapon->IsReloading() ) {
		weapon->CancelReload();
	}

	if ( hud && weaponChangeIconsUp ) {
		hud->HandleNamedEvent( "weaponFire" );
		// nrausch: objectiveSystem does not necessarily exist (in mp it doesn't)
		if ( objectiveSystem ) {
			objectiveSystem->HandleNamedEvent( "weaponFire" );
		}
		weaponChangeIconsUp = false;
	}
}

/*
===============
idPlayer::CacheWeapons
===============
*/
void idPlayer::CacheWeapons( void ) {
	idStr	weap;
	int		w;

	// check if we have any weapons
	if ( !inventory.weapons ) {
		return;
	}
	
	for( w = 0; w < MAX_WEAPONS; w++ ) {
		if ( inventory.weapons & ( 1 << w ) ) {
			if ( !GetWeaponDef ( w ) ) {
				inventory.weapons &= ~( 1 << w );
			} else {
				rvWeapon::CacheWeapon( spawnArgs.GetString( va( "def_weapon%d", w ) ) );
			}		
		}
	}
}

/*
===============
idPlayer::Give
===============
*/
bool idPlayer::Give( const char *statname, const char *value, bool dropped, bool updateHud ) {
	int amount;

	if ( pfl.dead ) {
		return false;
	}

	if ( IsInVehicle ( ) ) {
		vehicleController.Give ( statname, value );
	}

	int boundaryHealth = inventory.maxHealth;
	int boundaryArmor = inventory.maxarmor;
	if( PowerUpActive( POWERUP_GUARD ) ) {
		boundaryHealth = inventory.maxHealth / 2;
		boundaryArmor = inventory.maxarmor / 2;
	}
	if( PowerUpActive( POWERUP_SCOUT ) ) {
		boundaryArmor = 0;
	}
	if ( gameLocal.isMultiplayer ) {
		//In MP, you can get twice your max from pickups
		boundaryArmor *= 2;
	}

	if ( !idStr::Icmp( statname, "health" ) ) {
		if ( health >= boundaryHealth ) {
			return false;
		}
 		amount = atoi( value );
 		if ( amount ) {
 			health += amount;
 			if ( health > boundaryHealth ) {
 				health = boundaryHealth;
 			}
		}
	} else if ( !idStr::Icmp( statname, "bonushealth" ) && gameLocal.IsClassicRuleset() ) {
		// openQ4: Classic stimpacks stack past the limit and never drain
		if ( health >= CLASSIC_HEALTH_CAP ) {
			return false;
		}
		health = Min( health + atoi( value ), CLASSIC_HEALTH_CAP );
	} else if ( !idStr::Icmp( statname, "megahealth" ) ) {
		// openQ4: Classic mega health; idItem::Pickup starts the drain and holds the respawn
		if ( health >= CLASSIC_HEALTH_CAP ) {
			return false;
		}
		health = Min( health + atoi( value ), CLASSIC_HEALTH_CAP );
	} else if ( !idStr::Icmp( statname, "armor_tier" ) ) {
		// openQ4: Classic tiered armour. Scout trades armour for speed, so its
		// carrier takes none, as the stock armour above (boundaryArmor 0) and the
		// buy menu already refuse it.
		if ( PowerUpActive( POWERUP_SCOUT ) || !rvClassicRules::GiveArmor( this, value ) ) {
			return false;
		}
	} else if ( !idStr::Icmp( statname, "bonushealth" ) ) {
		// allow health over max health
		if ( health >= boundaryHealth * 2 ) {
			return false;
		}
		amount = atoi( value );
 		if ( amount ) {
 			health += amount;
 			if ( health > boundaryHealth * 2 ) {
 				health = boundaryHealth * 2;
 			}
		}
		nextHealthPulse = gameLocal.time + HEALTH_PULSE;
	} else if ( !idStr::Icmp( statname, "armor" ) ) {
		if ( inventory.armor >= boundaryArmor ) {
			return false;
		}
		amount = atoi( value );

		inventory.armor += amount;
		if ( inventory.armor > boundaryArmor ) {
			 inventory.armor = boundaryArmor;
		}
		nextArmorPulse = gameLocal.time + ARMOR_PULSE;
	} else if ( !idStr::Icmp( statname, "air" ) ) {
		if ( airTics >= pm_airTics.GetInteger() ) {
			return false;
		}
		airTics += atoi( value ) / 100.0 * pm_airTics.GetInteger();
		if ( airTics > pm_airTics.GetInteger() ) {
			airTics = pm_airTics.GetInteger();
		}
	} else if ( !idStr::Icmp ( statname, "weaponmod" ) ) {
		if( !idStr::Icmp( value, "all" ) ) {
			for( int i = 0; i < MAX_WEAPONS; i++ ) {
				if ( inventory.weapons & ( 1 << i ) ) {
					GiveWeaponMods( i, 0xFFFFFFFF );
				}
			}
		} else {
			const char* pos = value;

			while( pos != NULL ) {
				const char* end = strchr( pos, ',' );
				int			len;
				if ( end ) {
					len = end - pos;
					end++;
				} else {
					len = idLib::SizeToInt( strlen( pos ), "idPlayer::Give" );
				}

				idStr weaponMod ( pos, 0, len );
				GiveWeaponMod ( weaponMod );

				pos = end;
			}
		}
	} else {
		return inventory.Give( this, spawnArgs, statname, value, &idealWeapon, updateHud, dropped );
	}
	return true;
}

/*
===============
idPlayer::GiveItem

Returns false if the item shouldn't be picked up
===============
*/
bool idPlayer::GiveItem( idItem *item, bool updateHud ) {
	int					i;
	const idKeyValue	*arg;
	idDict				attr;
	bool				gave;
	
	bool dropped = item->spawnArgs.GetBool( "dropped" );

	if ( gameLocal.isMultiplayer && spectating ) {
		return false;
	}

	item->GetAttributes( attr );

	if( gameLocal.isServer || !gameLocal.isMultiplayer ) {
		gave = false;
		bool skipWeaponKey = false;
		bool skipRestOfKeys = false;
		if ( gameLocal.IsMultiplayer() ) {
			dropped = item->spawnArgs.GetBool( "dropped" );
			if ( item->spawnArgs.FindKey( "weaponclass" ) ) {
				//this is really fucking lame, but
				//this is the only way we know we're trying
				//to pick up a weapon before we blindly start
				//processesing the attribute arguments in
				//whatever order they're in below.  We need
				//to not process any at all if we're not allowed
				//to pick up the weapon in the first place!
				arg = attr.FindKey( "weapon" );
				if ( arg ) {
					skipWeaponKey = true;
					if ( Give( arg->GetKey(), arg->GetValue(), dropped, updateHud ) ) {
						gave = true;
					} else if ( !dropped//not a dropped weapon
						&& gameLocal.IsWeaponsStayOn() ) {
						//if failed to give weapon, don't give anything else with the weapon
						skipRestOfKeys = true;
					}
				}
			}
		}
		if ( !skipRestOfKeys ) {
			for( i = 0; i < attr.GetNumKeyVals(); i++ ) {
				arg = attr.GetKeyVal( i );
				if ( skipWeaponKey && arg->GetKey() == "weapon" ) {
					//already processed this above
					continue;
				}
				if ( Give( arg->GetKey(), arg->GetValue(), dropped, updateHud ) ) {
					gave = true;
				}
			}
		}

		// hack - powerups call into this code to let them give stuff based on inv_ keywords
		// for powerups that don't have any ammo/etc to give to the player, we still want to
		// display the inv_name on the hud
		// since idItemPowerup::GiveToPlayer() handles whether or not a player gets a powerup,
		// we can override gave here for powerups
		if ( !gave && !item->IsType( idItemPowerup::GetClassType() ) ) {
			return false;
		}
	} else {
		gave = true;
	}

	arg = item->spawnArgs.MatchPrefix( "inv_ammo_", NULL );
	if ( updateHud && arg && hud ) {
		hud->HandleNamedEvent( "ammoPulse" );
	}
	arg = item->spawnArgs.MatchPrefix( "inv_health", NULL );
	if ( updateHud && arg && hud ) {
		hud->HandleNamedEvent( "healthPulse" );
	}
	arg = item->spawnArgs.MatchPrefix( "inv_weapon", NULL );
	if ( updateHud && arg && hud ) {
		// We need to update the weapon hud manually, but not
		// the armor/ammo/health because they are updated every
		// frame no matter what
		if ( gameLocal.isMultiplayer ) {
			UpdateHudWeapon();
		} else {
			//so weapon mods highlight the correct weapon when received
			int weapon = SlotForWeapon( arg->GetValue() );
			UpdateHudWeapon( weapon );
		}
		hud->HandleNamedEvent( "weaponPulse" );
	}
	arg = item->spawnArgs.MatchPrefix( "inv_armor", NULL );
	if ( updateHud && arg && hud ) {
		hud->HandleNamedEvent( "armorPulse" );
	}
	
//	GiveDatabaseEntry ( &item->spawnArgs );
	
	// Show the item pickup on the hud
	if ( updateHud && hud ) {
		idStr langToken = item->spawnArgs.GetString( "inv_name" );
		hud->SetStateString ( "itemtext", common->GetLocalizedString( langToken ) );
		hud->SetStateString ( "itemicon", item->spawnArgs.GetString( "inv_icon" ) );
		hud->HandleNamedEvent ( "itemPickup" );
		if ( this == gameLocal.GetLocalPlayer() ) {
			VRWrist_NotePickup( common->GetLocalizedString( langToken ), item->spawnArgs.GetString( "inv_icon" ) );
		}
	}
//RITUAL BEGIN
	if ( updateHud && gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() )
		gameLocal.mpGame.RedrawLocalBuyMenu();
//RITUAL END

	return gave;
}

/*
===============
idPlayer::HiddenFromMonsters

openQ4 MP-26: invisibility hides a fighter from Horde's monsters as it does a
player from Quake 2's (rerelease): they cannot see an invisible fighter at
all, except when it bumps into one, and for a second after it fires it only
flickers into their sight (a 35% chance each time one looks, as the
rerelease's fading alpha gives).
===============
*/
bool idPlayer::HiddenFromMonsters( const idVec3 &viewer ) const {
	if ( !PowerUpActive( POWERUP_INVISIBILITY ) ) {
		return false;
	}
	// bumping into it: close side by side (viewer is a monster's eyes)
	idVec3 offset = GetPhysics()->GetOrigin() - viewer;
	const float rise = idMath::Fabs( offset.z );
	offset.z = 0.0f;
	if ( offset.LengthSqr() <= Square( 96.0f ) && rise <= 128.0f ) {
		return false;
	}
	if ( lastWeaponFireTime && gameLocal.time - lastWeaponFireTime < 1000 ) {
		return gameLocal.random.RandomFloat() >= 0.35f;
	}
	return true;
}

/*
===============
idPlayer::PowerUpModifier
===============
*/
float idPlayer::PowerUpModifier( int type ) {
	float mod = 1.0f;

	if ( PowerUpActive( POWERUP_QUADDAMAGE ) ) {
		switch( type ) {
			// openQ4: the Classic ruleset's quad damage is Quake 2's, four times
			case PMOD_PROJECTILE_DAMAGE: {
				mod *= gameLocal.IsClassicRuleset() ? 4.0f : 3.0f;
				break;
			}
			case PMOD_MELEE_DAMAGE: {
				mod *= gameLocal.IsClassicRuleset() ? 4.0f : 3.0f;
				break;
			}
			case PMOD_PROJECTILE_DEATHPUSH: {
				mod *= 2.0f;
				break;
			}
		}
	}

	if ( PowerUpActive( POWERUP_HASTE ) ) {
		switch ( type ) {
			case PMOD_SPEED:	
				mod *= 1.3f;
				break;

			case PMOD_FIRERATE:
				mod *= 0.7f;
				break;
		}
	}

	// Arena CTF powerups
	if( PowerUpActive( POWERUP_AMMOREGEN ) ) {
		switch( type ) {
			case PMOD_FIRERATE: {
				mod *= 0.7f;
				break;
			}
		}
	}

	if( PowerUpActive( POWERUP_DOUBLER ) ) {
		switch( type ) {
			case PMOD_PROJECTILE_DAMAGE: {
				mod *= 2.0f;
				break;
			}
			case PMOD_MELEE_DAMAGE: {
				mod *= 2.0f;
				break;
			}
		}
	}

//RITUAL BEGIN
	if( PowerUpActive( POWERUP_TEAM_DAMAGE_MOD ) ) {
		switch( type ) {
			case PMOD_PROJECTILE_DAMAGE: {
				mod *= 1.75f;
				break;
			}
			case PMOD_MELEE_DAMAGE: {
				mod *= 1.75f;
				break;
			}
			case PMOD_FIRERATE: {
				mod *= 0.80f;
				break;
			}
		}
	}
//RITUAL END	
	if( PowerUpActive( POWERUP_SCOUT ) ) {
		switch( type ) {
			case PMOD_FIRERATE: {
				mod *= (2.0f / 3.0f);
				break;
			}
			case PMOD_SPEED: {	
				mod *= 1.5f;
				break;
			}
		}
	}

	return mod;
}

/*
===============
idPlayer::PowerUpActive
===============
*/
bool idPlayer::PowerUpActive( int powerup ) const {
	return ( inventory.powerups & ( 1 << powerup ) ) != 0;
}

/*
===============
idPlayer::StartPowerUpEffect
===============
*/
void idPlayer::StartPowerUpEffect( int powerup ) {

	switch( powerup ) {
		case POWERUP_CTF_MARINEFLAG: {
			AddClientModel( "mp_ctf_flag_pole" );
			AddClientModel( "mp_ctf_marine_flag_world" );
			flagEffect = PlayEffect( "fx_ctf_marine_flag_world", animator.GetJointHandle( spawnArgs.GetString( "flagEffectJoint" ) ), spawnArgs.GetVector( "flagEffectOrigin" ), physicsObj.GetAxis(), true );
			break;
		}

		case POWERUP_CTF_STROGGFLAG: {
			AddClientModel( "mp_ctf_flag_pole" );
			AddClientModel( "mp_ctf_strogg_flag_world" );
			flagEffect = PlayEffect( "fx_ctf_strogg_flag_world", animator.GetJointHandle( spawnArgs.GetString( "flagEffectJoint" ) ), spawnArgs.GetVector( "flagEffectOrigin" ), physicsObj.GetAxis(), true );
			break;
		}

		case POWERUP_CTF_ONEFLAG: {
			AddClientModel( "mp_ctf_one_flag" );
			break;
		}
		case POWERUP_DEADZONE: {
			PlayEffect( "fx_deadzone", animator.GetJointHandle( "origin" ), true );		
			break;
		}
		case POWERUP_QUADDAMAGE: {
			powerUpOverlay = quadOverlay;

			StopEffect( "fx_regeneration" );
			PlayEffect( "fx_quaddamage", animator.GetJointHandle( "chest" ), true );			
			StartSound( "snd_quaddamage_idle", SND_CHANNEL_POWERUP_IDLE, 0, false, NULL );

			// Spawn quad effect
			powerupEffect = gameLocal.GetEffect( spawnArgs, "fx_quaddamage_crawl" );
			powerupEffectTime = gameLocal.time;
			powerupEffectType = POWERUP_QUADDAMAGE;

			break;
		}

		case POWERUP_REGENERATION: {

			// when buy mode is enabled, we use the guard effect for team powerup regen ( more readable than everyone going red )
			if ( gameLocal.IsTeamPowerups() ) {
				// don't setup the powerup on dead bodies, it will float up where the body is invisible and the orientation will be messed up
				if ( teamHealthRegen == NULL ) {
					if ( health <= 0 ) {
						// we can't start it now, it will be floating where the hidden dead body is
						teamHealthRegenPending = true;
					} else {
						teamHealthRegen = PlayEffect( "fx_guard", renderEntity.origin, renderEntity.axis, true );
					}
				}
			} else {
				powerUpOverlay = regenerationOverlay;

				StopEffect( "fx_quaddamage" );
				PlayEffect( "fx_regeneration", animator.GetJointHandle( "chest" ), true );

				// Spawn regen effect
				powerupEffect = gameLocal.GetEffect( spawnArgs, "fx_regeneration" );			
				powerupEffectTime = gameLocal.time;
				powerupEffectType = POWERUP_REGENERATION;
			}

			break;
		}

		case POWERUP_HASTE: {
			powerUpOverlay = hasteOverlay;

			hasteEffect = PlayEffect( "fx_haste", GetPhysics()->GetOrigin(), GetPhysics()->GetAxis(), true );
			break;
		}
		
		case POWERUP_INVISIBILITY: {
			powerUpOverlay = invisibilityOverlay;

			powerUpSkin = declManager->FindSkin( spawnArgs.GetString( "skin_invisibility" ), false );
			break;
		}

		case POWERUP_GUARD: {
			if ( arenaEffect != NULL ) {
				// don't accumulate. clear whatever was there
				arenaEffect->Stop( true );
			}
			arenaEffect = PlayEffect( "fx_guard", physicsObj.GetOrigin(), physicsObj.GetAxis(), true );
			break;
		}
		
		case POWERUP_SCOUT: {
			if ( arenaEffect != NULL ) {
				// don't accumulate. clear whatever was there
				arenaEffect->Stop( true );
			}
			arenaEffect = PlayEffect( "fx_scout", physicsObj.GetOrigin(), physicsObj.GetAxis(), true );
			break;
		}
		
		case POWERUP_AMMOREGEN: {
			if ( gameLocal.IsTeamPowerups() ) {
				if ( teamAmmoRegen == NULL ) {
					if ( health <= 0 ) {
						teamAmmoRegenPending = true;
					} else {
						teamAmmoRegen = PlayEffect( "fx_ammoregen", renderEntity.origin, renderEntity.axis, true );
					}
				}
			} else {
				assert( health > 0 );
				if ( arenaEffect != NULL ) {
					// don't accumulate. clear whatever was there
					arenaEffect->Stop( true );
				}
				arenaEffect = PlayEffect( "fx_ammoregen", renderEntity.origin, renderEntity.axis, true );
			}
			break;
		}
		
		case POWERUP_TEAM_DAMAGE_MOD: {
			assert( gameLocal.IsTeamPowerups() );
			if ( teamDoubler == NULL ) {
				if ( health <= 0 ) {
					teamDoublerPending = true;
				} else {
					teamDoubler = PlayEffect( "fx_doubler", renderEntity.origin, renderEntity.axis, true );				
				}
			}
			break;
		}

		case POWERUP_DOUBLER: {
			assert( health > 0 );
			if ( arenaEffect != NULL ) {
				// don't accumulate. clear whatever was there
				arenaEffect->Stop( true );
			}
			arenaEffect = PlayEffect( "fx_doubler", renderEntity.origin, renderEntity.axis, true );
			break;
		}
	}
}

/*
===============
idPlayer::StopPowerUpEffect
===============
*/
void idPlayer::StopPowerUpEffect( int powerup ) {
	//if the player doesn't have quad, regen, haste or invisibility remaining on him, remove the power up overlay.
	if ( !( 
		(inventory.powerups & ( 1 << POWERUP_QUADDAMAGE ) ) || 
		(inventory.powerups & ( 1 << POWERUP_REGENERATION ) ) || 
		(inventory.powerups & ( 1 << POWERUP_HASTE ) ) || 
		(inventory.powerups & ( 1 << POWERUP_INVISIBILITY ) ) 
		) )	{
		powerUpOverlay = NULL;
		if ( !gameLocal.isMultiplayer ) {
			// single player stops the idle hum together with the overlay
			StopSound( SND_CHANNEL_POWERUP_IDLE, false );
		}
	}

	// only quad has a hum, clear it even when other powerups might mean leaving the overlay on
	if ( gameLocal.isMultiplayer && ( inventory.powerups & ( 1 << POWERUP_QUADDAMAGE ) ) == 0 ) {
		StopSound( SND_CHANNEL_POWERUP_IDLE, false );
	}

	switch( powerup ) {
		case POWERUP_QUADDAMAGE: {
			powerupEffect = NULL;
			powerupEffectTime = 0;
			powerupEffectType = 0;

			StopEffect( "fx_quaddamage" );
			break;
		}
		case POWERUP_REGENERATION: {
			if ( gameLocal.IsTeamPowerups() ) {
				teamHealthRegenPending = false;
				StopEffect( "fx_guard" );
			} else {
				powerupEffect = NULL;
				powerupEffectTime = 0;
				powerupEffectType = 0;

				StopEffect( "fx_regeneration" );
			}
			break;
		}
		case POWERUP_HASTE: {
			StopEffect( "fx_haste" );
			break;
		}
		case POWERUP_INVISIBILITY: {
			powerUpSkin = NULL;
			break;
		}
		case POWERUP_CTF_STROGGFLAG: {
			RemoveClientModel( "mp_ctf_flag_pole" );
			RemoveClientModel( "mp_ctf_strogg_flag_world" );
			StopEffect( "fx_ctf_strogg_flag_world" );
			break;
		}
		case POWERUP_CTF_MARINEFLAG: {
			RemoveClientModel( "mp_ctf_flag_pole" );
			RemoveClientModel( "mp_ctf_marine_flag_world" );
			StopEffect( "fx_ctf_marine_flag_world" );
			break;
		}
		case POWERUP_CTF_ONEFLAG: {
			RemoveClientModel ( "mp_ctf_one_flag" );
			break;
		}
	  case POWERUP_DEADZONE: {
			StopEffect( "fx_deadzone" );
			break;
		}
		case POWERUP_SCOUT: {
			StopEffect( "fx_scout" );
			break;
		}
		case POWERUP_GUARD: {
			StopEffect( "fx_guard" );
			break;
		}
		case POWERUP_TEAM_DAMAGE_MOD:
			teamDoublerPending = false;
			// fallthrough
		case POWERUP_DOUBLER: {
			StopEffect( "fx_doubler" );
			break;
		}
		case POWERUP_AMMOREGEN: {
			teamAmmoRegenPending = false;
			StopEffect( "fx_ammoregen" );
			break;
		}
	}
}

/*
===============
idPlayer::GivePowerUp
passiveEffectsOnly - GivePowerup() is used to restore effects on stale players coming
back into snapshot.  We don't want to announce powerups in this case 
(just re-start effects)
===============
*/
bool idPlayer::GivePowerUp( int powerup, int time, bool team ) {
	if ( powerup < 0 || powerup >= POWERUP_MAX ) {
		gameLocal.Warning( "Player given power up %i\n which is out of range", powerup );
		return false;
	}

	if ( gameLocal.isServer ) {
		idBitMsg	msg;
		byte		msgBuf[MAX_EVENT_PARAM_SIZE];

		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteShort( powerup );
		msg.WriteBits( 1, 1 );
		// team flag only needed for POWERUP_AMMOREGEN
		msg.WriteBits( team, 1 );
		ServerSendEvent( EVENT_POWERUP, &msg, false, -1 );
	}

	inventory.GivePowerUp( this, powerup, time );

	// only start client effects in the same instance
	// play all stuff in instance 0 for server netdemo - atm other instances are not recorded
	bool playClientEffects = ( ( gameLocal.IsServerDemoPlaying() && instance == 0 ) ||
							   ( gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() == instance ) );

	const mpGameState_t powerupMatchState = gameLocal.isMultiplayer && gameLocal.mpGame.GetGameState() != NULL
		? gameLocal.mpGame.GetGameState()->GetMPGameState() : INACTIVE;
	const bool allowFlagNotice = ( powerupMatchState == GAMEON || powerupMatchState == SUDDENDEATH );

	switch( powerup ) {
		case POWERUP_CTF_MARINEFLAG: {
			// shouchard:  added notice for picking up the flag
			if ( playClientEffects && allowFlagNotice && this == gameLocal.GetLocalPlayer() ) {
				GUIMainNotice( common->GetLocalizedString( "#str_104419" ) );
			}
			UpdateTeamPowerups();
			break;
		}

		case POWERUP_CTF_STROGGFLAG: {
			// shouchard:  added notice for picking up the flag
			if ( playClientEffects && allowFlagNotice && this == gameLocal.GetLocalPlayer() ) {
				GUIMainNotice( common->GetLocalizedString( "#str_104419" ) );
			}
			UpdateTeamPowerups();
			break;
		}

		case POWERUP_CTF_ONEFLAG: {
			// shouchard:  added notice for picking up the flag
			if ( playClientEffects && allowFlagNotice && this == gameLocal.GetLocalPlayer() ) {
				GUIMainNotice( common->GetLocalizedString( "#str_104419" ) );
			}
			UpdateTeamPowerups();
			break;
		}
		
		case POWERUP_QUADDAMAGE: {		
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_QUAD_DAMAGE, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			break;
		}

		case POWERUP_REGENERATION: {
			nextHealthPulse = gameLocal.time + HEALTH_PULSE;

			// Have to test for this because buying the team regeneration powerup will cause
			// this to get hit multiple times as the server distributes the powerups to the clients.
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_REGENERATION, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
		case POWERUP_HASTE: {
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_HASTE, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			break;
		}
		case POWERUP_INVISIBILITY: {
			gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_INVISIBILITY, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			break;
		}
		case POWERUP_GUARD: {
			nextHealthPulse = gameLocal.time + HEALTH_PULSE;
			inventory.maxHealth = 200;
			inventory.maxarmor = 200;
			// openQ4: the CTF power-ups were never announced; the openQ4 announcer names them
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_GUARD, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}

			break;
		}
		case POWERUP_SCOUT: {
			inventory.armor = 0;
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_SCOUT, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}

			break;
		}
		case POWERUP_DOUBLER: {
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_DOUBLER, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
		case POWERUP_AMMOREGEN: {
			if ( team && gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_TEAM_AMMOREGEN, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			} else if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_AMMOREGEN, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
		case POWERUP_TEAM_DAMAGE_MOD: {
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_TEAM_DOUBLER, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
		case POWERUP_ADRENALINE: {
			// lends ADRENALINE_HEALTH_BOOST health at once, less the first pulse's
			// share; UpdatePowerUps takes it back over the powerup's time
			nextHealthPulse = gameLocal.time + HEALTH_PULSE;
			if ( gameLocal.isServer ) {
				adrenalineHealthDrain = ADRENALINE_HEALTH_BOOST / Max( 1, time / 1000 );
				health += ADRENALINE_HEALTH_BOOST - adrenalineHealthDrain;
			}
			if ( gameLocal.GetLocalPlayer() == this ) {
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_ADRENALINE, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
		case POWERUP_FC_ARMOR_REGEN: {
			nextArmorPulse = gameLocal.time + FC_ARMOR_REGEN_PULSE;
			if ( gameLocal.GetLocalPlayer() == this ) {
				// openQ4: its own line (Quake 4's announcer still says "Regeneration")
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_GENERAL_ARMOR_REGEN, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
//RITUAL BEGIN
		case POWERUP_DEADZONE: {
			if ( playClientEffects && this == gameLocal.GetLocalPlayer() ) {
				if ( allowFlagNotice ) {
					GUIMainNotice( common->GetLocalizedString( "#str_122000" ) ); // Squirrel@Ritual - Localized for 1.2 Patch
				}
				gameLocal.mpGame.ScheduleAnnouncerSound( AS_DZ_GET_TO_ZONE, gameLocal.time, gameLocal.gameType == GAME_TOURNEY ? GetInstance() : -1 );
			}
			break;
		}
//RITUAL END
	}

	// only start effects if in our instances and snapshot
	if ( playClientEffects && !fl.networkStale ) {
		StartPowerUpEffect( powerup );
	}

	return true;
}

/*
==============
idPlayer::ClearPowerup
==============
*/
void idPlayer::ClearPowerup( int i ) {
	// openQ4: EVENT_POWERUP passes a short straight off the wire here.
	if ( i < 0 || i >= POWERUP_MAX ) {
		return;
	}
	if ( gameLocal.isServer ) {
		idBitMsg	msg;
		byte		msgBuf[MAX_EVENT_PARAM_SIZE];

		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.WriteShort( i );
		msg.WriteBits( 0, 1 );
		ServerSendEvent( EVENT_POWERUP, &msg, false, -1 );
	}

 	inventory.powerups &= ~( 1 << i );
	inventory.powerupEndTime[ i ] = 0;

	// openQ4: Classic drains only mega health, so the health Regeneration builds
	// past the limit (up to twice it) stayed for good once the powerup ran out.
	// It drains the way mega health's does, a point a second down to the limit.
	if ( i == POWERUP_REGENERATION && gameLocal.isServer && gameLocal.IsClassicRuleset() &&
		 health > inventory.maxHealth && !ClassicMegaHealthActive() ) {
		classicMegaDecayTime = gameLocal.time + CLASSIC_MEGA_DECAY_PULSE;
	}

	//if the player doesn't have quad, regen, haste or invisibility remaining on him, remove the power up overlay.
	if ( !( 
			(inventory.powerups & ( 1 << POWERUP_TEAM_DAMAGE_MOD ) ) ||
			(inventory.powerups & ( 1 << POWERUP_QUADDAMAGE ) ) || 
			(inventory.powerups & ( 1 << POWERUP_REGENERATION ) ) || 
			(inventory.powerups & ( 1 << POWERUP_HASTE ) ) || 
			(inventory.powerups & ( 1 << POWERUP_INVISIBILITY ) ) ||
			(inventory.powerups & ( 1 << POWERUP_DEADZONE ) ) 
		) )	{
		powerUpOverlay = NULL;
		if ( !gameLocal.isMultiplayer ) {
			// single player stops the idle hum together with the overlay
			StopSound( SND_CHANNEL_POWERUP_IDLE, false );
		}
	}

	// only quad has a hum, clear it even when other powerups might mean leaving the overlay on
	if ( gameLocal.isMultiplayer && ( inventory.powerups & ( 1 << POWERUP_QUADDAMAGE ) ) == 0 ) {
		StopSound( SND_CHANNEL_POWERUP_IDLE, false );
	}

	StopPowerUpEffect( i );
}

/*
==============
idPlayer::GetArenaPowerupString
==============
*/
const char* idPlayer::GetArenaPowerupString ( void ) {
	if ( PowerUpActive( POWERUP_SCOUT ) ) {
		return "^isct";
	} else if ( PowerUpActive( POWERUP_GUARD ) ) {
		return "^igrd";
	} else if ( PowerUpActive( POWERUP_DOUBLER ) ) {
		return "^idbl";
	} else if ( PowerUpActive( POWERUP_AMMOREGEN ) ) {
		return "^irgn";
	} else {
		return "^ixxx";
	}
}

/*
==============
idPlayer::UpdatePowerUps
==============
*/
void idPlayer::UpdatePowerUps( void ) {
	int i;
	int index = 0;
	int wearoff = -1;
	bool playWearoffSound = false;
	// single player draws its powerup slots here; multiplayer in UpdateHudPowerUps
	idUserInterface *hud = NULL;
	idUserInterface *pulseHud = NULL;
	
	idPlayer *p = gameLocal.GetLocalPlayer();
	if ( gameLocal.isMultiplayer ) {
		if ( !p ) {
			if ( gameLocal.GetDemoState() == DEMO_PLAYING && gameLocal.IsServerDemo() && gameLocal.GetDemoFollowClient() == entityNumber ) {
				pulseHud = gameLocal.GetDemoHud();
			}
		} else if ( p->spectating && p->spectator == entityNumber || !p->spectating && p->entityNumber == entityNumber ) {
			playWearoffSound = true;
			pulseHud = p->hud;
		}
	} else {
		hud = idPlayer::hud;
		if ( !p ) {
			// server netdemo
			if ( gameLocal.GetDemoState() == DEMO_PLAYING && gameLocal.IsServerDemo() && gameLocal.GetDemoFollowClient() == entityNumber ) {
				hud = gameLocal.GetDemoHud();
			}
		} else if ( p->spectating && p->spectator == entityNumber ) {
			// if updating the hud of a followed client
			assert( p->hud && p->mphud );
			hud = p->hud;
		}
		pulseHud = hud;

		// openQ4: the stock script only hides the powerup slots. With nothing owned
		// now and nothing shown on this hud since its last clear, it changes nothing,
		// so it runs once rather than every tic.
		if ( hud && ( inventory.powerups != 0 || hud != powerupHudCleared ) ) {
			hud->HandleNamedEvent( "clearPowerups" );
			powerupHudCleared = inventory.powerups != 0 ? NULL : hud;
		}
		playWearoffSound = ( hud != NULL );
	}

	// openQ4 MP-26: pause active timed powerups between Horde waves so inter-wave
	// celebration and countdown neither drain nor exploit them (after MMREX)
	const bool hordePaused = gameLocal.isMultiplayer && gameLocal.mpGame.HordePowerupsPaused();
	if ( hordePaused && gameLocal.isServer && gameLocal.msec > 0 ) {
		const int maxTime = 0x7fffffff;
		for ( i = 0; i < POWERUP_MAX; i++ ) {
			if ( !( inventory.powerups & ( 1 << i ) ) ) {
				continue;
			}
			if ( inventory.powerupEndTime[ i ] > gameLocal.time ) {
				inventory.powerupEndTime[ i ] = inventory.powerupEndTime[ i ] > maxTime - gameLocal.msec
					? maxTime : inventory.powerupEndTime[ i ] + gameLocal.msec;
			}
		}
		if ( nextHealthPulse > 0 && nextHealthPulse < maxTime - gameLocal.msec ) {
			nextHealthPulse += gameLocal.msec;
		}
	}

	for ( i = 0; i < POWERUP_MAX; i++ ) {
		// Do we have this powerup?
		if ( !(inventory.powerups & ( 1 << i ) ) ) {
			continue;
		}
			
		if ( inventory.powerupEndTime[i] > gameLocal.time || inventory.powerupEndTime[i] == -1 ) {
			// If there is still time remaining on the powerup then update the hud		
			if ( playWearoffSound ) {
				// Play the wearoff sound for the powerup that is closest to wearing off
				if ( ( wearoff == -1 || inventory.powerupEndTime[i] < inventory.powerupEndTime[wearoff] ) && inventory.powerupEndTime[i] != -1 ) {
					wearoff = i;
				}
			}

			if ( hud ) {
				// for flags, set the powerup_flag_* variables, which give us a special pulsing flag display
				if( i == POWERUP_CTF_MARINEFLAG || i == POWERUP_CTF_STROGGFLAG || i == POWERUP_CTF_ONEFLAG ) {
					hud->SetStateInt( "powerup_flag_visible", 1 );
				} else {
					hud->SetStateString ( va("powerup%d_icon", index ), GetPowerupIcon( i ) );
					hud->SetStateString ( va("powerup%d_time", index ), inventory.powerupEndTime[i] == -1 ? "" : va( "%d" , (int)MS2SEC(inventory.powerupEndTime[i] - gameLocal.time) + 1 ) );
					hud->SetStateInt ( va( "powerup%d_visible", index ), 1 );
					index++;
				}
			}
			continue;
		} else if ( inventory.powerupEndTime[ i ] != -1 && gameLocal.isServer ) {
			// This particular powerup needs to respawn in a special way.
			if ( i == POWERUP_DEADZONE ) {
				gameLocal.mpGame.GetGameState()->SpawnDeadZonePowerup();
			}
			// Powerup time has run out so take it away from the player
			ClearPowerup( i );
		}
	}

	// PLay wear off sound?
	if ( gameLocal.isNewFrame && wearoff != -1 ) {
		if ( (inventory.powerupEndTime[wearoff] - gameLocal.time) < POWERUP_BLINKS * POWERUP_BLINK_TIME ) {
			if ( (inventory.powerupEndTime[wearoff] - gameLocal.time) / POWERUP_BLINK_TIME != ( inventory.powerupEndTime[wearoff] - gameLocal.previousTime ) / POWERUP_BLINK_TIME ) {
				StartSound ( "snd_powerup_wearoff", SND_CHANNEL_POWERUP, 0, false, NULL );
			}
		}
	}

	// Reneration regnerates faster when less than maxHealth and can regenerate up to maxHealth * 2
	if ( !hordePaused && gameLocal.time > nextHealthPulse ) {
// RITUAL BEGIN
// squirrel: health regen only applies if you have positive health
		if( health > 0 ) {
			// Adrenaline takes back what it lent, a share each pulse while health is
			// at max or above; it ends when health falls below max or the payback
			// reaches ADRENALINE_HEALTH_FLOOR
			if ( gameLocal.isServer && PowerUpActive( POWERUP_ADRENALINE ) ) {
				bool keepAdrenaline = false;
				if ( health >= inventory.maxHealth ) {
					health -= adrenalineHealthDrain;
					nextHealthPulse = gameLocal.time + HEALTH_PULSE;
					keepAdrenaline = ( health >= ADRENALINE_HEALTH_FLOOR );
					if ( !keepAdrenaline ) {
						health = ADRENALINE_HEALTH_FLOOR;
					}
				}
				if ( !keepAdrenaline ) {
					ClearPowerup( POWERUP_ADRENALINE );
				}
			}

			if ( PowerUpActive ( POWERUP_REGENERATION ) || PowerUpActive ( POWERUP_GUARD ) ) {
				int healthBoundary = inventory.maxHealth; // health will regen faster under this value, slower above
				int healthTic = 15;

				if( PowerUpActive ( POWERUP_GUARD ) ) {
					// guard max health == 200, so set the boundary back to 100
					healthBoundary = inventory.maxHealth / 2;
					if( PowerUpActive (POWERUP_REGENERATION) ) {
						healthTic = 30;
					}
				}

				bool regeneratedHealth = false;
				if ( health < healthBoundary ) {
					// only actually give health on the server
					if( gameLocal.isServer ) {
						health += healthTic;
						if ( health > (healthBoundary * 1.1f) ) {
							health = healthBoundary * 1.1f;
						}
					}
					StartSound ( "snd_powerup_regen", SND_CHANNEL_POWERUP, 0, false, NULL );
					nextHealthPulse = gameLocal.time + HEALTH_PULSE;
					regeneratedHealth = true;
				} else if ( health < (healthBoundary * 2) ) {
					if( gameLocal.isServer ) {
						health += healthTic / 3;
						if ( health > (healthBoundary * 2) ) {
							health = healthBoundary * 2;
						}
					}
					StartSound ( "snd_powerup_regen", SND_CHANNEL_POWERUP, 0, false, NULL );
					nextHealthPulse = gameLocal.time + HEALTH_PULSE;
					regeneratedHealth = true;
				}
				if ( regeneratedHealth && pulseHud && PowerUpActive( POWERUP_REGENERATION ) ) {
					pulseHud->HandleNamedEvent( "oq4_regenPulse" );
				}
			// Health above max technically isnt a powerup but functions as one so handle it here
			// openQ4: under the Classic ruleset only mega health drains (UpdateClassicMegaHealth)
			} else if ( health > inventory.maxHealth && gameLocal.isServer && !gameLocal.IsClassicRuleset() ) { 
				nextHealthPulse = gameLocal.time + HEALTH_PULSE;
				health--;
			}
		}
// RITUAL END
	}

	// Regenerate ammo
	if( gameLocal.isServer && PowerUpActive( POWERUP_AMMOREGEN ) ) {
		for( int i = 0; i < MAX_WEAPONS; i++ ) {
			if( inventory.weapons & ( 1 << i ) ) {
				int ammoIndex	= inventory.AmmoIndexForWeaponIndex( i );
				int max			= inventory.StartingAmmoForWeaponIndex( i );

				// only regen ammo if lower than starting
				// openQ4: and not unlimited. A fixed loadout's ammunition is -1, which is
				// lower than any start: the Ammo Regen rune in a weapon arena counted it
				// up from there and left the carrier with none.
				if( gameLocal.time > nextAmmoRegenPulse[ ammoIndex ] && inventory.ammo[ ammoIndex ] >= 0 &&
					inventory.ammo[ ammoIndex ] < max ) {
					int step		= inventory.AmmoRegenStepForWeaponIndex( i );
					int time		= inventory.AmmoRegenTimeForWeaponIndex( i );

					if( inventory.ammo[ ammoIndex ] < max ) {
						inventory.ammo[ ammoIndex ] += step;
					}
					if( inventory.ammo[ ammoIndex ] >= max ) {
						inventory.ammo[ ammoIndex ] = max;
					}

					nextAmmoRegenPulse[ ammoIndex ] = gameLocal.time + time;
				}	
			}
		}
	} else if ( !gameLocal.isClient && !gameLocal.isMultiplayer ) {
		// openQ4: The Awakening's freeze gun runs on a battery that recharges
		// by itself, held or holstered, at its def's ammoRegenStep per
		// ammoRegenTime up to its starting charge. Firing holds the next pulse
		// back (rvWeaponFreezeGun), so a sustained spray still drains it;
		// pickups can top it up past the recharge limit.
		for ( int i = 0; i < MAX_WEAPONS; i++ ) {
			if ( !( inventory.weapons & ( 1 << i ) ) ) {
				continue;
			}
			const idDeclEntityDef *weaponDef = GetWeaponDef( i );
			if ( weaponDef == NULL || idStr::Icmp( weaponDef->dict.GetString( "weaponclass" ), "rvWeaponFreezeGun" ) ) {
				continue;
			}
			const int ammoIndex = inventory.AmmoIndexForWeaponIndex( i );
			const int max = inventory.StartingAmmoForWeaponIndex( i );
			if ( ammoIndex < 0 || ammoIndex >= MAX_AMMO || inventory.ammo[ ammoIndex ] < 0 || inventory.ammo[ ammoIndex ] >= max ) {
				continue;
			}
			if ( gameLocal.time > nextAmmoRegenPulse[ ammoIndex ] ) {
				inventory.ammo[ ammoIndex ] = idMath::ClampInt( 0, max, inventory.ammo[ ammoIndex ] + inventory.AmmoRegenStepForWeaponIndex( i ) );
				nextAmmoRegenPulse[ ammoIndex ] = gameLocal.time + inventory.AmmoRegenTimeForWeaponIndex( i );
			}
		}
	}

	// openQ4: Weapons Frenzy brings carried ammo back, a twentieth of the type's
	// limit a second. Unlimited ammo (a negative count) is left alone.
	if ( gameLocal.isServer && gameLocal.isMultiplayer && health > 0 && !spectating &&
		 gameLocal.mpGame.HasModifier( MPMOD_FRENZY ) ) {
		for ( int i = 0; i < MAX_WEAPONS; i++ ) {
			if ( !( inventory.weapons & ( 1 << i ) ) ) {
				continue;
			}
			const int ammoIndex = inventory.AmmoIndexForWeaponIndex( i );
			if ( ammoIndex <= 0 || ammoIndex >= MAX_AMMO || inventory.ammo[ ammoIndex ] < 0 ||
				 gameLocal.time <= nextAmmoRegenPulse[ ammoIndex ] ) {
				continue;
			}
			const int limit = inventory.MaxAmmoForAmmoClass( this, rvWeapon::GetAmmoNameForIndex( ammoIndex ) );
			if ( inventory.ammo[ ammoIndex ] < limit ) {
				inventory.ammo[ ammoIndex ] = Min( inventory.ammo[ ammoIndex ] + Max( 1, limit / MP_FRENZY_REGEN_DIVISOR ), limit );
			}
			nextAmmoRegenPulse[ ammoIndex ] = gameLocal.time + MP_FRENZY_REGEN_PULSE_MS;
		}
	}

	// Tick armor down if greater than max armor. FC Armor Regen builds it up
	// instead, FC_ARMOR_REGEN_STEP a pulse, to FC_ARMOR_REGEN_OVER_MAX past max.
	// openQ4: on the team's flag carrier only. The Awakening's buy menu sold it
	// as "Flag Carrier Armor Regen", at a fifth of what its whole-team specials
	// cost; the whole team holds it, and whoever carries the flag regenerates.
	if ( !gameLocal.isClient && gameLocal.time > nextArmorPulse ) {
		if ( PowerUpActive( POWERUP_FC_ARMOR_REGEN ) && IsFlagCarrier() ) {
			const int armorCap = Min( inventory.maxarmor + FC_ARMOR_REGEN_OVER_MAX, FC_ARMOR_REGEN_WIRE_MAX );
			if ( inventory.armor < armorCap ) {
				inventory.armor = Min( inventory.armor + FC_ARMOR_REGEN_STEP, armorCap );
			}
			// openQ4: the clock runs for the whole powerup. Left to stand while the
			// armour sat at its cap, it was up to twenty seconds stale when the
			// powerup ran out, and the decay below then took a point a frame until
			// it caught up: twenty armour gone in a third of a second.
			nextArmorPulse = gameLocal.time + FC_ARMOR_REGEN_PULSE;
		} else if ( inventory.armor > inventory.maxarmor && !gameLocal.IsClassicRuleset() ) {
			// openQ4: Classic armour keeps its points; each tier has its own limit
			nextArmorPulse += ARMOR_PULSE;
			inventory.armor--;
		}
	}

	// openQ4: Classic mega health drain
	if ( gameLocal.isServer && gameLocal.IsClassicRuleset() ) {
		UpdateClassicMegaHealth();
	}
		
	// Assign the powerup skin as long as we are alive
 	if ( health > 0 ) {
 		if ( powerUpSkin ) {
 			renderEntity.customSkin = powerUpSkin;
			if( clientHead ) {
				clientHead->SetSkin( powerUpSkin );
			}

			if( weaponWorldModel ) {
				weaponWorldModel->SetSkin( powerUpSkin );
			}

			if( weaponViewModel ) {
				weaponViewModel->SetSkin( powerUpSkin );
			}
 		} else {
 			renderEntity.customSkin = skin;

			if( clientHead ) {
				clientHead->SetSkin( headSkin );
			}

			if( weaponViewModel ) {
				weaponViewModel->SetSkin( weaponViewSkin );
			}
 		}

		if( weaponViewModel ) {
			weaponViewModel->SetOverlayShader( powerUpOverlay );
		}

		if( clientHead ) {
			clientHead->GetRenderEntity()->overlayShader = powerUpOverlay;
		}

		if( weaponWorldModel ) {
			weaponWorldModel->GetRenderEntity()->overlayShader = powerUpOverlay;
		}

		renderEntity.overlayShader = powerUpOverlay;
	} else {
		renderEntity.overlayShader = NULL;
		powerUpOverlay = NULL;

		if( clientHead ) {
			clientHead->GetRenderEntity()->overlayShader = NULL;
		}

		if ( renderEntity.customSkin != gibSkin ) {
			if ( influenceSkin ) {
				renderEntity.customSkin = influenceSkin;
			} else {
				renderEntity.customSkin = skin;
			}
		}
	}

	// Spawn quad effect
	if( PowerUpActive( powerupEffectType ) && powerupEffect && gameLocal.time >= powerupEffectTime  ) {
		rvClientCrawlEffect* effect = new rvClientCrawlEffect( powerupEffect, this, 100, &powerupEffectJoints );
		effect->Play ( gameLocal.time, false );					
		effect->GetRenderEffect()->suppressSurfaceInViewID = entityNumber+1;
		powerupEffectTime = gameLocal.time + 400;
	}
	
	// Attenuate haste effect
	if ( hasteEffect ) {
		hasteEffect->Attenuate( idMath::ClampFloat( 0.0f, 1.0f, physicsObj.GetLinearVelocity().LengthSqr() / Square(100.0f) ) );
	}

	if ( flagEffect ) {
		flagEffect->Attenuate( idMath::ClampFloat( 0.0f, 1.0f, physicsObj.GetLinearVelocity().LengthSqr() / Square(100.0f) ) );
	}

	if( arenaEffect ) {
		arenaEffect->SetOrigin( vec3_zero );
	}
}

/*
===============
idPlayer::ClearPowerUps
===============
*/
void idPlayer::ClearPowerUps( void ) {
	int i;
 	for ( i = 0; i < POWERUP_MAX; i++ ) {
 		if ( PowerUpActive( i ) ) {
   			ClearPowerup( i );
   		}
   	}

	inventory.ClearPowerUps();
}

/*
===============
idPlayer::GiveWeaponMods
===============
*/
bool idPlayer::GiveWeaponMods( int mods ) {
	if ( currentWeapon >= 0 && currentWeapon < MAX_WEAPONS ) {
		inventory.weaponMods[currentWeapon] |= mods;
	}
	currentWeapon = -1;
	
	return true;
}

/*
===============
idPlayer::GiveWeaponMods
===============
*/
bool idPlayer::GiveWeaponMods( int weapon, int mods ) {
	if ( weapon < 0 || weapon >= MAX_WEAPONS ) {
		return false;
	}
	inventory.weaponMods[weapon] |= mods;
	currentWeapon = -1;

	return true;
}

/*
==============
idPlayer::GiveWeaponMod
==============
*/
void idPlayer::GiveWeaponMod ( const char* weaponmod ) {
	const idDict* modDict;
	const idDict* weaponDict;
	const char*	  weaponClass;
	int			  m;
	int			  weaponIndex;

	// Grab the weapon mod dictionary
	modDict = gameLocal.FindEntityDefDict ( weaponmod, false );
	if ( !modDict ) {
		gameLocal.Warning ( "Invalid weapon modification def specified '%s'", weaponmod );
		return;
	}
		
	// Get the weapon it modifies
	weaponClass = modDict->GetString ( "weapon" );
	weaponDict  = gameLocal.FindEntityDefDict ( weaponClass, false );
	if ( !weaponDict ) {
		gameLocal.Warning ( "Invalid weapon classname '%s' specified on weapon modification '%s'", weaponClass, weaponmod );
		return;
	}
	
	weaponIndex = SlotForWeapon ( weaponClass );
	if ( weaponIndex < 0 || weaponIndex >= MAX_WEAPONS ) {
		gameLocal.Warning ( "Weapon classname '%s' specified on weapon modification '%s' has no player slot", weaponClass, weaponmod );
		return;
	}

	// Find the index of the weapon mod
	for ( m = 0; m < MAX_WEAPONMODS; m ++ ) {		
		const char* mod;
		mod = weaponDict->GetString ( va("def_mod%d",m+1) );
		if ( !mod || !*mod ) {
			break;
		}

		if ( !idStr::Icmp ( weaponmod, mod ) ) {
			if ( !(inventory.weaponMods[weaponIndex] & (1<<m)) ) {
				inventory.weaponMods[weaponIndex] |= (1<<m);
				// If the players current weapon is the modified one then we need
				// to force the weapon to switch so the mods dont just appear on it
				if ( currentWeapon == weaponIndex ) {
					currentWeapon = -1;
				}
			}
			return;
		}
	}
}

/*
===============
idPlayer::GiveInventoryItem
===============
*/
bool idPlayer::GiveInventoryItem( idDict *item, bool updateHud ) {
	if ( gameLocal.isMultiplayer && spectating ) {
		return false;
	}

// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
	RV_PUSH_HEAP_MEM(this);
// RAVEN END
	inventory.items.Append( new idDict( *item ) );
// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
	RV_POP_HEAP();
// RAVEN END

	if ( updateHud && hud ) {
		const char *itemName = common->GetLocalizedString( item->GetString( "inv_name" ) );
		hud->SetStateString ( "itemtext", itemName );
		hud->SetStateString ( "itemicon", item->GetString( "inv_icon" ) );
		hud->HandleNamedEvent ( "itemPickup" );
		if ( this == gameLocal.GetLocalPlayer() ) {
			VRWrist_NotePickup( itemName, item->GetString( "inv_icon" ) );
		}
	}
	
	return true;
}

/*
==============
idPlayer::UpdateObjectiveInfo
==============
 */
void idPlayer::UpdateObjectiveInfo( void ) {
	if ( objectiveSystem == NULL ) {
		return;
	}
	objectiveSystem->SetStateString( "objective1", "" );
	objectiveSystem->SetStateString( "objective2", "" );
	objectiveSystem->SetStateString( "objective3", "" );

// RAVEN BEGIN
// mekberg: swap objective positions to allow for stack-like appearance.
	int objectiveCount = inventory.objectiveNames.Num();
	for ( int i = 0; i < inventory.objectiveNames.Num(); i++, objectiveCount-- ) {
		objectiveSystem->SetStateString( va( "objective%i", objectiveCount ), "1" );
		objectiveSystem->SetStateString( va( "objectivetitle%i", objectiveCount ), inventory.objectiveNames[i].title.c_str() );
		objectiveSystem->SetStateString( va( "objectivetext%i", objectiveCount), inventory.objectiveNames[i].text.c_str() );
		objectiveSystem->SetStateInt( va( "objectiveLength%i", objectiveCount), inventory.objectiveNames[i].text.Length() );
		objectiveSystem->SetStateString( va( "objectiveshot%i", objectiveCount), inventory.objectiveNames[i].screenshot.c_str() );
	}
	objectiveSystem->SetStateBool( "noObjective", !objectiveCount );
// RAVEN END

	// openQ4: the Remastered display lists every objective newest first, then
	// the completed ones newest first, and opens scrolled to the top.
	const int remasteredRows = 8;
	const int active = inventory.objectiveNames.Num();
	const int shown = Min( active, remasteredRows );
	objectiveSystem->SetStateInt( "oq4_obj_count", shown );
	for ( int i = 0; i < shown; i++ ) {
		const idObjectiveInfo &objective = inventory.objectiveNames[ active - 1 - i ];
		objectiveSystem->SetStateString( va( "oq4_obj%d_title", i ), objective.title.c_str() );
		objectiveSystem->SetStateString( va( "oq4_obj%d_text", i ), objective.text.c_str() );
		objectiveSystem->SetStateString( va( "oq4_obj%d_shot", i ), Game_RetainedObjectiveShot( objective.screenshot ).c_str() );
	}
	const int completed = inventory.completedObjectives.Num();
	const int listed = Min( completed, remasteredRows );
	objectiveSystem->SetStateInt( "oq4_done_count", listed );
	for ( int i = 0; i < listed; i++ ) {
		objectiveSystem->SetStateString( va( "oq4_done%d", i ), inventory.completedObjectives[ completed - 1 - i ].title.c_str() );
	}
	objectiveSystem->SetStateInt( "oq4_obj_scroll", 0 );
	// With the toggle, the Remastered display names the control that closes it.
	objectiveSystem->SetStateBool( "oq4_obj_toggle", g_objectivesToggle.GetBool() );
	idStr scoresKeys = common->KeysFromBinding( "_impulse19" );
	if ( scoresKeys.IsEmpty() ) {
		scoresKeys = common->KeysFromBinding( "_showScores" );
	}
	objectiveSystem->SetStateString( "oq4_key_scores", scoresKeys.c_str() );

	objectiveSystem->StateChanged( gameLocal.time );
}

/*
==============
idPlayer::ScrollObjectives

openQ4: while the Remastered objectives display is open and holds more than
its three-entry view, the weapon-cycle controls scroll it instead.
==============
*/
bool idPlayer::ScrollObjectives( int delta ) {
	if ( !objectiveSystemOpen || objectiveSystem == NULL || gameLocal.isMultiplayer ||
		!cvarSystem->GetCVarBool( "ui_retained" ) || cvarSystem->GetCVarInteger( "ui_hudLayout" ) == 0 ) {
		return false;
	}
	const int items = Min( inventory.objectiveNames.Num(), 8 ) + ( inventory.completedObjectives.Num() > 0 ? 1 : 0 );
	if ( items <= 3 ) {
		return false;
	}
	const int scroll = idMath::ClampInt( 0, items - 3, objectiveSystem->GetStateInt( "oq4_obj_scroll", "0" ) + delta );
	objectiveSystem->SetStateInt( "oq4_obj_scroll", scroll );
	return true;
}

/*
===============
idPlayer::GiveObjective
===============
*/
void idPlayer::GiveObjective( const char *title, const char *text, const char *screenshot ) {
	idObjectiveInfo info;
// RAVEN BEGIN
	info.title = common->GetLocalizedString( title );
	info.text = common->GetLocalizedString( text );
// RAVEN END
	info.screenshot = screenshot;
	inventory.objectiveNames.Append( info );
	if ( objectiveSystem ) {
		// openQ4: the Remastered notice keeps this objective's title and
		// screenshot, which a completion arriving meanwhile cannot overwrite.
		objectiveSystem->SetStateString( "oq4_new_title", info.title.c_str() );
		objectiveSystem->SetStateString( "oq4_new_shot", Game_RetainedObjectiveShot( screenshot ).c_str() );
	}
	if ( showNewObjectives ) {
		ShowObjective( "newObjective" );
		VRWrist_NoteObjective( info.title.c_str(), false );
	}
	if ( objectiveSystem ) {
		if ( objectiveSystemOpen ) {
			objectiveSystemOpen = false;
			ToggleObjectives ( );
#ifdef _XENON
			g_ObjectiveSystemOpen = objectiveSystemOpen;
#endif
		}
	}
}

/*
===============
idPlayer::CompleteObjective
===============
*/
void idPlayer::CompleteObjective( const char *title ) {
// RAVEN BEGIN
	title = common->GetLocalizedString( title );
// RAVEN END
	int c = inventory.objectiveNames.Num();
	for ( int i = 0;  i < c; i++ ) {
		if ( idStr::Icmp(inventory.objectiveNames[i].title, title) == 0 ) {
			// openQ4: the retained pause screen lists it as completed, and a
			// save keeps its title among spawnArgs (idPlayer::Restore).
			spawnArgs.Set( va( "openq4_objectiveDone%d", inventory.completedObjectives.Num() ), inventory.objectiveNames[i].title );
			inventory.completedObjectives.Append( inventory.objectiveNames[i] );
			inventory.objectiveNames.RemoveIndex( i );
			break;
		}
	}
	// openQ4: the Remastered notice keeps this title. ShowObjective sends the
	// event once; the stock sent it twice and so played its click twice.
	if ( objectiveSystem ) {
		objectiveSystem->SetStateString( "oq4_done_title", title );
	}
	ShowObjective( "newObjectiveComplete" );
	VRWrist_NoteObjective( title, true );

	if ( objectiveSystemOpen ) {
		objectiveSystemOpen = false;
		ToggleObjectives ( );
#ifdef _XENON
		g_ObjectiveSystemOpen = objectiveSystemOpen;
#endif
	}
}

/*
===============
idPlayer::FailObjective
===============
*/
void idPlayer::FailObjective ( const char* title ) {
// RAVEN BEGIN
	title = common->GetLocalizedString( title );

// mekberg: prevent save games if objective failed.
	gameLocal.sessionCommand = "objectiveFailed ";
	gameLocal.sessionCommand += title;
// RAVEN END
	if ( objectiveSystem ) {
		objectiveSystem->SetStateString( "oq4_failed_title", title );
	}
	HideObjective ( );
	if ( objectiveSystem ) {
		objectiveSystem->HandleNamedEvent( "objectiveFailed" );
	}
	if( IsInVehicle() )	{
		 vehicleController.GetVehicle()->EjectAllDrivers(); 
	}
	fl.takedamage = true;
	pfl.objectiveFailed = true;
#ifdef _XENON
	playerView.Fade( colorBlack, MAX_RESPAWN_TIME_XEN_SP );
	minRespawnTime = gameLocal.time + RAGDOLL_DEATH_TIME_XEN_SP;
	maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME_XEN_SP;
#else
	playerView.Fade( colorBlack, 12000 );
	minRespawnTime = gameLocal.time + RAGDOLL_DEATH_TIME;
	maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
#endif
}

/*
===============
idPlayer::FindInventoryItem
===============
*/
idDict *idPlayer::FindInventoryItem( const char *name ) {
	for ( int i = 0; i < inventory.items.Num(); i++ ) {
		const char *iname = inventory.items[i]->GetString( "inv_name" );
		if ( iname && *iname ) {
			if ( idStr::Icmp( name, iname ) == 0 ) {
				return inventory.items[i];
			}
		}
	}
	return NULL;
}

/*
===============
idPlayer::RemoveInventoryItem
===============
*/
void idPlayer::RemoveInventoryItem( const char *name ) {
	idDict *item = FindInventoryItem(name);
	if ( item ) {
		RemoveInventoryItem( item );
	}
}

/*
===============
idPlayer::RemoveInventoryItem
===============
*/
void idPlayer::RemoveInventoryItem( idDict *item ) {
	inventory.items.Remove( item );
	delete item;
}

/*
===============
idPlayer::GiveItem
===============
*/
void idPlayer::GiveItem( const char *itemname ) {
	idDict	args;

	args.Set( "classname", itemname );
	args.Set( "owner", name.c_str() );
	args.Set( "givenToPlayer", va( "%d", entityNumber ) );

	if ( gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() ) {
		// check if this is a weapon
		if( !idStr::Icmpn( itemname, "weapon_", 7 ) ) {
			int weaponIndex = SlotForWeapon( itemname );
			if( weaponIndex >= 0 && weaponIndex < MAX_WEAPONS )
			{
				int weaponIndexBit = ( 1 << weaponIndex );
				inventory.weapons |= weaponIndexBit;
				inventory.carryOverWeapons |= weaponIndexBit;
				carryOverCurrentWeapon = weaponIndex;
			}
		}

		// if the player is dead, credit him with this armor or ammo purchase
		if ( health <= 0 ) {
			if( !idStr::Icmp( itemname, "item_armor_small" ) ) {
				inventory.carryOverWeapons |= CARRYOVER_FLAG_ARMOR_LIGHT;
			} else if( !idStr::Icmp( itemname, "item_armor_large" ) ) {
				inventory.carryOverWeapons |= CARRYOVER_FLAG_ARMOR_HEAVY;
			} else if( !idStr::Icmp( itemname, "ammorefill" ) ) {
				inventory.carryOverWeapons |= CARRYOVER_FLAG_AMMO;
			}
		} else {
			if ( !idStr::Icmp( itemname, "ammorefill" ) ) {
				int i;
				for ( i = 0 ; i < MAX_AMMOTYPES; i++ ) {
					int a = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( rvWeapon::GetAmmoNameForIndex( i ), 0 );
					inventory.ammo[i] += a; 
					if ( inventory.ammo[i] > inventory.MaxAmmoForAmmoClass( this, rvWeapon::GetAmmoNameForIndex(i) ) ) {
						inventory.ammo[i] = inventory.MaxAmmoForAmmoClass( this, rvWeapon::GetAmmoNameForIndex(i) );
					}
				}
			}
		}
	}

	// spawn the item if the player is alive
	if ( health > 0 && idStr::Icmp( itemname, "ammorefill" ) ) {
		gameLocal.SpawnEntityDef( args );
	}

}

/*
==================
idPlayer::SlotForWeapon
==================
*/
int idPlayer::SlotForWeapon( const char *weaponName ) {
	int i;

	for( i = 0; i < MAX_WEAPONS; i++ ) {
		const char *weap = spawnArgs.GetString( va( "def_weapon%d", i ) );
		if ( !idStr::Cmp( weap, weaponName ) ) {
			return i;
		}
	}

	// not found
	return -1;
}

/*
===============
idPlayer::Reload
===============
*/
void idPlayer::Reload( void ) {
 	if ( gameLocal.isClient || spectating || gameLocal.inCinematic || influenceActive || !weapon ) {
 		return;
 	}

	weapon->Reload();
}

#ifdef _XENON
/*
===============
idPlayer::ScheduleWeaponSwitch
===============
*/
void idPlayer::ScheduleWeaponSwitch(int weapon)
{
	CancelEvents(&EV_Player_SelectWeapon);
	hud->SetStateInt("player_selectedWeapon", weapon-1);
	hud->HandleNamedEvent( "weaponSelect" );
	
	// nrausch: support for turning the weapon change ui on and off
	hud->SetPresentationValue( "p_weapswitch::visible", "0", false );

	if ( weapon > 0 ) {
		const char *weap = spawnArgs.GetString( va( "def_weapon%d", weapon-1 ) );
		PostEventSec(&EV_Player_SelectWeapon, 0.25f, weap);
	}
}
#endif

/*
===============
idPlayer::ShowCrosshair
===============
*/
void idPlayer::ShowCrosshair( void ) {
	if ( !weaponEnabled ) {
		return;
	}

	if ( cursor ) {
		cursor->HandleNamedEvent( "showCrossCombat" );
	}
	UpdateHudWeapon();
}

/*
===============
idPlayer::HideCrosshair
===============
*/
void idPlayer::HideCrosshair( void ) {
	if ( cursor ) {
		cursor->HandleNamedEvent( "crossHide" );
	}
}

/*
===============
idPlayer::LastWeapon
===============
*/
void idPlayer::LastWeapon( void ) {
	// Dont bother if previousWeapon is invalid or the player is spectating
	if ( spectating || previousWeapon < 0 )	{
		return;
	}
	
	// Do we have the weapon still?
	if ( !(inventory.weapons & ( 1 << previousWeapon ) ) ) {
		return;
	}
	
	// openQ4: single player goes through SelectWeapon, which refuses while weapons are disabled, in a
	// cinematic or when the last weapon is out of ammunition, as a weapon key does.
	if ( gameLocal.isMultiplayer ) {
		idealWeapon = previousWeapon;
	} else {
		SelectWeapon( previousWeapon, false );
	}
}

/*
===============
idPlayer::GetWeaponOrder

openQ4 (MP-15): the player's ui_weaponOrder, parsed against this player's own
weapon slots and kept until the text changes. A bot and single player have
none, which leaves every decision to Quake 4's rules.
===============
*/
const mpWeaponOrder_t &idPlayer::GetWeaponOrder( void ) {
	const idDict *userInfo = ( gameLocal.isMultiplayer && !IsFakeClient() ) ? GetUserInfo() : NULL;
	const char *text = userInfo ? userInfo->GetString( "ui_weaponOrder" ) : "";
	if ( !weaponOrderParsed || weaponOrderText.Cmp( text ) != 0 ) {
		const char *names[ MAX_WEAPONS ];
		for ( int slot = 0; slot < MAX_WEAPONS; slot++ ) {
			names[ slot ] = spawnArgs.GetString( va( "def_weapon%d", slot ) );
		}
		MPWeaponOrderParse( text, names, MAX_WEAPONS, weaponOrder );
		weaponOrderText = text;
		weaponOrderParsed = true;
	}
	return weaponOrder;
}

/*
===============
idPlayer::SmartSwitchRole

openQ4: how smart switching treats the weapon in a slot (mp/WeaponOrder.h).
===============
*/
int idPlayer::SmartSwitchRole( int slot ) {
	const char *weap = ( slot >= 0 && slot < MAX_WEAPONS ) ? spawnArgs.GetString( va( "def_weapon%d", slot ) ) : "";
	if ( !weap[ 0 ] ) {
		return MP_SWITCH_ROLE_ARMED;
	}
	int ammoRequired = 0;
	const int ammoIndex = inventory.AmmoIndexForWeaponClass( weap, &ammoRequired );
	return MPSmartSwitchRole( weap, ammoIndex != 0 && ammoRequired != 0 );
}

/*
===============
idPlayer::AutoSwitchOnPickup

openQ4: whether picking up the weapon in slot picked takes the player off held,
the weapon in hand or being raised. ui_autoSwitch 0 never switches and 1 always
does, as Quake 4's switch did; 2, Smart and openQ4's default, lets a pickup take
over only from the gauntlet, the machinegun or an empty weapon. A ui_weaponOrder
then lets the switch through only upward in the player's order (MP-15).
===============
*/
bool idPlayer::AutoSwitchOnPickup( int held, int picked ) {
	const idDict *userInfo = GetUserInfo();
	const int mode = userInfo ? userInfo->GetInt( "ui_autoSwitch" ) : MP_AUTO_SWITCH_NEVER;
	if ( mode <= MP_AUTO_SWITCH_NEVER ) {
		return false;
	}
	if ( !gameLocal.isMultiplayer ) {
		return true;
	}
	if ( mode >= MP_AUTO_SWITCH_SMART ) {
		const bool heldOwned = held >= 0 && held < MAX_WEAPONS && ( inventory.weapons & ( 1 << held ) ) != 0;
		const char *heldWeapon = heldOwned ? spawnArgs.GetString( va( "def_weapon%d", held ) ) : "";
		const bool heldUsable = heldWeapon[ 0 ] != '\0' && inventory.HasAmmo( heldWeapon ) != 0;
		if ( !MPSmartSwitchAllows( heldUsable, heldUsable ? SmartSwitchRole( held ) : MP_SWITCH_ROLE_ARMED,
								   SmartSwitchRole( picked ) ) ) {
			return false;
		}
	}
	const mpWeaponOrder_t &order = GetWeaponOrder();
	return !MPWeaponOrderActive( order ) || MPWeaponOrderSwitchOnPickup( order, held, picked );
}

/*
===============
idPlayer::NextBestWeapon
===============
*/
void idPlayer::NextBestWeapon( void ) {
	const char *weap;
	int w = MAX_WEAPONS;

 	if ( gameLocal.isClient || !weaponEnabled ) {
 		return;
 	}
 
	// openQ4 (MP-15): the best weapon the player's own order names that still has
	// ammunition; Quake 4's choice below when the order names none of them.
	const mpWeaponOrder_t &order = GetWeaponOrder();
	if ( MPWeaponOrderActive( order ) ) {
		unsigned int usable = 0;
		for ( int slot = 0; slot < MAX_WEAPONS; slot++ ) {
			weap = spawnArgs.GetString( va( "def_weapon%d", slot ) );
			if ( weap[ 0 ] && ( inventory.weapons & ( 1 << slot ) ) != 0 && inventory.HasAmmo( weap ) ) {
				usable |= 1u << slot;
			}
		}
		const int ranked = MPWeaponOrderBest( order, usable );
		if ( ranked >= 0 ) {
			idealWeapon = ranked;
			weaponSwitchTime = gameLocal.time + WEAPON_SWITCH_DELAY;
			UpdateHudWeapon();
			return;
		}
	}

 	while ( w > 0 ) {
		w--;
		weap = spawnArgs.GetString( va( "def_weapon%d", w ) );
 		if ( !weap[ 0 ] || ( ( inventory.weapons & ( 1 << w ) ) == 0 ) || ( !inventory.HasAmmo( weap ) ) ) {
			continue;
		}
		if ( !spawnArgs.GetBool( va( "weapon%d_best", w ) ) ) {
			continue;
		}
		break;
	}
	idealWeapon = w;
	weaponSwitchTime = gameLocal.time + WEAPON_SWITCH_DELAY;
	UpdateHudWeapon();
}

/*
===============
idPlayer::NextWeapon
===============
*/
void idPlayer::NextWeapon( void ) {
	const char *weap;
	int w;

 	if ( !weaponEnabled || spectating || hiddenWeapon || gameLocal.inCinematic || gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) || health < 0 ) {
 		return;
 	}
 
	// check if we have any weapons
	if ( !inventory.weapons ) {
		return;
	}

	if ( gameLocal.isClient ) {
		if ( !net_clientPredictWeaponSwitch.GetBool() ) {
			return;
		}
		if ( entityNumber != gameLocal.localClientNum ) {
			return;
		}
	} else {
		// if we are processing a GAME_RELIABLE_MESSAGE_EVENT, then the impulse has been predicted on the client,
		// who now expects a ACK back to know when it's ok to read snapshot data again
		// if the weapon change below fails (weapon not present), we still send back a ACK just in case the client decided it had a weapon
		CheckAckReply();
	}
	
	w = idealWeapon;
	while ( 1 ) {
		w++;
		if ( w >= MAX_WEAPONS ) {
			w = 0;
		} 
 		weap = spawnArgs.GetString( va( "def_weapon%d", w ) );
		if ( !spawnArgs.GetBool( va( "weapon%d_cycle", w ) ) ) {
			continue;
		}
		if ( !weap[ 0 ] ) {
			continue;
		}
		if ( ( inventory.weapons & ( 1 << w ) ) == 0 ) {
			continue;
		}
		if ( inventory.HasAmmo( weap ) ) {
			break;
		}
	}

	// single player keeps Raven's SP rule: never cycle back onto the weapon in hand
	if ( w != idealWeapon && ( gameLocal.isMultiplayer || w != currentWeapon ) ) {

		if ( gameLocal.isClient && entityNumber == gameLocal.localClientNum ) {
			// only if we are actually predicting a weapon change because if the server doesn't reply
			// we'll be stuck with a bad weapon
			clientIdealWeaponPredictFrame = gameLocal.framenum;
		}

		idealWeapon = w;
		weaponSwitchTime = gameLocal.time + WEAPON_SWITCH_DELAY;
		UpdateHudWeapon();
	}
}

/*
===============
idPlayer::PrevWeapon
===============
*/
void idPlayer::PrevWeapon( void ) {
	const char *weap;
	int w;

 	if ( !weaponEnabled || spectating || hiddenWeapon || gameLocal.inCinematic || gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) || health < 0 ) {
 		return;
 	}
 
	// check if we have any weapons
	if ( !inventory.weapons ) {
		return;
	}

 	if ( gameLocal.isClient ) {
		if ( !net_clientPredictWeaponSwitch.GetBool() ) {
			return;
		}
		if ( entityNumber != gameLocal.localClientNum ) {
			return;
		}
	} else {
		// if we are processing a GAME_RELIABLE_MESSAGE_EVENT, then the impulse has been predicted on the client,
		// who now expects a ACK back to know when it's ok to read snapshot data again
		CheckAckReply();
	}

	w = idealWeapon;
	while( 1 ) {
		w--;
		if ( w < 0 ) {
			w = MAX_WEAPONS - 1;
		}
 		weap = spawnArgs.GetString( va( "def_weapon%d", w ) );
		if ( !spawnArgs.GetBool( va( "weapon%d_cycle", w ) ) ) {
			continue;
		}
		if ( !weap[ 0 ] ) {
			continue;
		}
		if ( ( inventory.weapons & ( 1 << w ) ) == 0 ) {
			continue;
		}
		if ( inventory.HasAmmo( weap ) ) {
			break;
		}
	}

	// single player keeps Raven's SP rule: never cycle back onto the weapon in hand
	if ( w != idealWeapon && ( gameLocal.isMultiplayer || w != currentWeapon ) ) {

		if ( gameLocal.isClient && entityNumber == gameLocal.localClientNum ) {
			// only if we are actually predicting a weapon change because if the server doesn't reply
			// we'll be stuck with a bad weapon
			clientIdealWeaponPredictFrame = gameLocal.framenum;
		}

		idealWeapon = w;
		weaponSwitchTime = gameLocal.time + WEAPON_SWITCH_DELAY;
		UpdateHudWeapon();
	}
}

/*
===============
idPlayer::SelectWeapon
===============
*/
void idPlayer::SelectWeapon( const char *weapon_name ) {
	Event_SelectWeapon( weapon_name );
}

/*
===============
idPlayer::SelectWeapon
===============
*/
void idPlayer::SelectWeapon( int num, bool force ) {
	const char *weap;

 	if ( !weaponEnabled || spectating || gameLocal.inCinematic || health < 0 ) {
		return;
	}

	if ( ( num < 0 ) || ( num >= MAX_WEAPONS ) ) {
		return;
	}

	if ( gameLocal.isClient ) {
		if ( !net_clientPredictWeaponSwitch.GetBool() ) {
			return;
		}
		if ( entityNumber != gameLocal.localClientNum ) {
 			return;
		}
	} else {
		// if we are processing a GAME_RELIABLE_MESSAGE_EVENT, then the impulse has been predicted on the client,
		// who now expects a ACK back to know when it's ok to read snapshot data again
		// if the weapon change below fails (weapon not present), we still send back a ACK just in case the client decided it had a weapon
		CheckAckReply();
	}

 	weap = spawnArgs.GetString( va( "def_weapon%d", num ) );
	if ( !weap[ 0 ] ) {
		gameLocal.Warning( "Invalid weapon def_weapon%d\n", num );
		return;
	}

	// cycle in-between weapons
	// if a weapon_def has a "def_weapon_swap" keyvalue pointing to another 
	// weapon, hitting that impulse twice will cycle to the target swap. 
	if ( num == currentWeapon ) {
		const idDict* weapDict = gameLocal.FindEntityDefDict( weap, false );

		if ( weapDict == NULL ) {
			gameLocal.Warning( "Invalid weapon entity %s\n", weap );
			return;
		}

		const char* destWeapon = weapDict->GetString( "def_weapon_swap", NULL );

		if ( destWeapon != NULL ) {
			int swapNum = SlotForWeapon( destWeapon );
			if( swapNum == -1 ) {
				gameLocal.Warning( "Swap weapon for %s (%s) is invalid", weap, destWeapon );
			} else {
				num = swapNum;
			}
		} 
	} 

	if ( force || ( inventory.weapons & ( 1 << num ) ) ) {
 		if ( !inventory.HasAmmo( weap ) && !spawnArgs.GetBool( va( "weapon%d_allowempty", num ) ) ) {
 			return;
 		}

		if ( gameLocal.isClient && entityNumber == gameLocal.localClientNum ) {
			// only if we are actually predicting a weapon change because if the server doesn't reply
			// we'll be stuck with a bad weapon
			clientIdealWeaponPredictFrame = gameLocal.framenum;
		}

		if ( ( previousWeapon >= 0 ) && ( idealWeapon == num ) && ( spawnArgs.GetBool( va( "weapon%d_toggle", num ) ) ) ) {
			assert( !gameLocal.isMultiplayer ); // I'm assuming this does not happen in MP
 			weap = spawnArgs.GetString( va( "def_weapon%d", previousWeapon ) );
 			if ( !inventory.HasAmmo( weap ) && !spawnArgs.GetBool( va( "weapon%d_allowempty", previousWeapon ) ) ) {
 				return;
 			}
			idealWeapon = previousWeapon;
		} else {
			idealWeapon = num;
		}
		UpdateHudWeapon();
	}
}

/*
=================
idPlayer::DropItem
=================
*/
idEntity* idPlayer::DropItem( const char* itemClass, const idDict& customArgs, const idVec3& velocity ) const {
	idDict		args;
	idEntity*	ent;
	args.Set( "classname", itemClass );
	args.Set( "origin", GetPhysics()->GetAbsBounds().GetCenter().ToString ( ) );
	args.Set( "dropped", "1" );
	args.SetFloat ( "angle", 360.0f * gameLocal.random.RandomFloat ( ) );
	args.Copy ( customArgs );
	gameLocal.SpawnEntityDef ( args, &ent );
	if ( !ent ) {
		return NULL;
	}
	
	// If a velocity was given then just use that, otherwise randomly throw it around
	if ( velocity != vec3_origin ) {
		ent->GetPhysics()->SetLinearVelocity ( velocity );
	} else {
		idVec3 vel;
		float  ang;
		ang = idMath::TWO_PI * gameLocal.random.RandomFloat();
		vel[0] = PLAYER_ITEM_DROP_SPEED * idMath::Cos ( ang );
		vel[1] = PLAYER_ITEM_DROP_SPEED * idMath::Sin ( ang );
		vel[2] = PLAYER_ITEM_DROP_SPEED * 2;
		ent->GetPhysics()->SetLinearVelocity ( vel );
	}
	return ent;
}

/*
=================
idPlayer::DropPowerups
=================
*/
void idPlayer::DropPowerups( void ) {
	int			i;
	idEntity*	item;

	assert( !gameLocal.isClient );

	for ( i = 0; i < POWERUP_MAX; i++ ) {
		if ( !(inventory.powerups & ( 1 << i )) ) {
			continue;
		}		
		
		// These powerups aren't dropped
		if ( ( i >= POWERUP_TEAM_AMMO_REGEN && i <= POWERUP_TEAM_DAMAGE_MOD ) || i == POWERUP_FC_ARMOR_REGEN )
			continue;

		// Don't drop this either with buying enabled.
		if ( i == POWERUP_REGENERATION && gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() )
			continue;

		/// Don't drop arena rune powerups in non-Arena modes
		if( gameLocal.gameType != GAME_ARENA_CTF )
		{
			if( i == POWERUP_AMMOREGEN || 
				i == POWERUP_GUARD || 
				i == POWERUP_DOUBLER || 
				i == POWERUP_SCOUT )
			{
				continue;
			}
		}

		const idDeclEntityDef* def;
		def = GetPowerupDef ( i );
		if ( !def ) {
			continue;
		}

		if( def->dict.GetBool( "nodrop" ) ) {
			continue;
		}

		idDict args;		
		args.SetFloat ( "time", inventory.powerupEndTime[i] == -1 ? -1 : MS2SEC(inventory.powerupEndTime[i]-gameLocal.time) );
		args.SetInt( "instance", GetInstance() );
		item = DropItem ( def->dict.GetString ( "classname" ), args );
		if ( !item ) {
			gameLocal.Warning ( "Player %d failed to drop powerup '%s'", entityNumber, def->dict.GetString ( "classname" ) );
			return;
		}	
	}	
}

/*
=================
idPlayer::ResetFlag
=================
*/
idEntity* idPlayer::ResetFlag ( const char* itemClass, const idDict& customArgs ) const {
	idDict		args;
	idEntity*	ent;
	args.Set( "classname", itemClass );
	args.Set( "origin", GetPhysics()->GetAbsBounds().GetCenter().ToString ( ) );
	args.Set( "dropped", "1" );
	args.Set( "reset", "1" );
	args.Copy ( customArgs );
	gameLocal.SpawnEntityDef ( args, &ent );
	if ( !ent ) {
		return NULL;
	}
	
	return ent;
}

/*
=================
idPlayer::RespawnFlags
=================
*/
void idPlayer::RespawnFlags ( void ) {
	int			i;
	idEntity*	item;

	assert( !gameLocal.isClient );

	for ( i = POWERUP_CTF_MARINEFLAG; i < POWERUP_CTF_ONEFLAG; i++ ) {
		if ( !(inventory.powerups & ( 1 << i )) ) {
			continue;
		}		
		
		const idDeclEntityDef* def;
		def = GetPowerupDef ( i );
		if ( !def ) {
			continue;
		}

		idDict args;		
		args.SetFloat ( "time", inventory.powerupEndTime[i] == -1 ? -1 : MS2SEC(inventory.powerupEndTime[i]-gameLocal.time) );			
		item = ResetFlag ( def->dict.GetString ( "classname" ), args );
		if ( !item ) {
			gameLocal.Warning ( "Player %d failed to drop powerup '%s'", entityNumber, def->dict.GetString ( "classname" ) );
			return;
		}	
	}	
}

/*
=================
DropWeapon
=================
*/
void idPlayer::DropWeapon( void ) {
	idEntity*	item;
	idDict		args;
	const char*	itemClass;

	assert( !gameLocal.isClient );

	if( !gameLocal.isMultiplayer ) {
		return;
	}

// RITUAL BEGIN
// squirrel: don't drop weapons in Buying modes unless "always drop" is on
	if( gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() && !gameLocal.serverInfo.GetBool( "si_dropWeaponsInBuyingModes" ) ) {
		return;
	}
// RITUAL END

	// openQ4: a fixed-loadout mode has nothing to scavenge for. Everyone spawns
	// with the whole arsenal and full ammo, so a dropped weapon can only ever be
	// an ammo resupply - which turns an equal-terms round into a corpse-camping
	// game and is exactly what the fixed loadout exists to prevent.
	// Instagib and the weapon arenas likewise: a dropped copy of the one weapon
	// everybody carries would be a pickup nobody needs.
	if ( gameLocal.isMultiplayer &&
		 ( MPGameTypeHasAny( gameLocal.gameType, GTF_FULLARSENAL ) || gameLocal.mpGame.HasFixedLoadout() ) ) {
		return;
	}

 	if ( spectating || weaponGone || !weapon ) {
		return;
	}

	// Make sure the weapon is droppable	
	itemClass = weapon->spawnArgs.GetString ( "def_dropItem" );
	if ( !itemClass || !*itemClass ) {
		return;
	}
		
	// If still alive then the weapon is being thrown so start it a bit in front of the player
	
	// copy over the instance
	args.SetInt( "instance", GetInstance() );

	if ( health > 0 ) {		
		idVec3 forward;
		idVec3 up;
		viewAngles.ToVectors( &forward, NULL, &up );
		args.SetBool( "triggerFirst", true );
		item = DropItem ( itemClass, args, 250.0f*forward + 150.0f*up );
	} else {
		item = DropItem ( itemClass, args );
	}
	
	// Drop the weapon
	if ( !item ) {
		gameLocal.Warning ( "Player %d failed to drop weapon '%s'", entityNumber, weapon->spawnArgs.GetString ( "def_dropItem" ) );
		return;
	}

	// Since this weapon was dropped, replace any starting ammo values with real ammo values
	const idKeyValue* keyval = item->spawnArgs.MatchPrefix( "inv_start_ammo_" );
	idDict newArgs;
	while( keyval ) {
		newArgs.Set( va( "inv_ammo_%s", keyval->GetKey().Right( keyval->GetKey().Length() - 15 ).c_str() ), keyval->GetValue().c_str() );
		item->spawnArgs.Set( keyval->GetKey(), "" );
		keyval = item->spawnArgs.MatchPrefix( "inv_start_ammo_", keyval );
	}

	item->spawnArgs.SetDefaults( &newArgs );

	// Set the appropriate mods on the dropped item
	int		i;
	int		mods;
	idStr	out;
	mods = weapon->GetMods ( );
	for ( i = 0; i < MAX_WEAPONMODS; i ++ ) {
		if ( mods & (1<<i) ) {
			if ( out.Length() ) {
				out += ",";
			}
			out += weapon->spawnArgs.GetString ( va("def_mod%d", i+1) );
		}
	} 
	if ( out.Length() ) {	
		item->spawnArgs.Set ( "inv_weaponmod", out );
	}

	// Make sure the weapon removes itself over time.
	item->PostEventMS ( &EV_Remove, WEAPON_DROP_TIME );

	// Delay aquire since the weapon is being thrown
	if ( health > 0 ) {		
		item->PostEventMS ( &EV_Activate, 500, item );
		inventory.Drop( spawnArgs, item->spawnArgs.GetString( "inv_weapon" ), -1 );
		NextWeapon();
	}
}

/*
===============
idPlayer::ActiveGui
===============
*/
idUserInterface *idPlayer::ActiveGui( void ) {
#ifdef _XENON
	if ( objectiveSystemOpen ) {
		return 0;
	}
#endif
	return focusUI;
}

/*
===============
idPlayer::Weapon_Combat
===============
*/
void idPlayer::Weapon_Combat( void ) {
	// multiplayer: the weapon and quick-chat wheels stop the weapon before anything else
	if ( gameLocal.isMultiplayer && ( weaponWheelActive || ( usercmd.buttons & ( BUTTON_WEAPONWHEEL | BUTTON_QUICKCHAT ) ) != 0 ) ) {
		pfl.weaponFired = false; pfl.attackHeld = false;
		if ( weapon ) weapon->EndAttack();
		return;
	}
	
 	if ( influenceActive || !weaponEnabled || gameLocal.inCinematic || privateCameraView ) {
		return;
	}

	// The weapon stays raised under the wheel, as in multiplayer: the wheel's
	// depth of field focuses on it. It only stops firing. (Single player; the
	// multiplayer test above has already returned for an open wheel.)
	if ( weaponWheelActive ) {
		pfl.weaponFired = false;
		pfl.attackHeld = false;
		if ( weapon ) {
			weapon->EndAttack();
		}
		return;
	}

	if ( weapon ) {
		weapon->RaiseWeapon();

 		if ( weapon->IsReloading() ) {
 			if ( !pfl.reload ) {
 				pfl.reload = true;
 				SetAnimState ( ANIMCHANNEL_TORSO, "Torso_Reload", 4 );
 				UpdateState();
			}
 		} else {
 			pfl.reload = false;
 		}
	}

	if ( idealWeapon != currentWeapon ) {
 		if ( !weapon || weaponCatchup ) {
 			assert( gameLocal.isClient );
   			weaponGone = false;
   			SetWeapon( idealWeapon );

			weapon->NetCatchup();
			
			SetAnimState( ANIMCHANNEL_TORSO, "Torso_Idle", 0 );
			SetAnimState( ANIMCHANNEL_LEGS, "Legs_Idle", 0 );
			UpdateState();
		} else {
 			if ( weapon->IsReady() || weapon->IsReloading() ) {
 				weapon->PutAway();
 			}
 
 			if ( weapon->IsHolstered() && weaponViewModel ) {
				assert( idealWeapon >= 0 );
				assert( idealWeapon < MAX_WEAPONS );

				SetWeapon( idealWeapon );

				weapon->Raise();
			}
		}
	} else {
		weaponGone = false;
 		if ( weapon->IsHolstered() ) {
 			if ( !weapon->AmmoAvailable() ) {
 				// weapons can switch automatically if they have no more ammo
 				NextBestWeapon();
 			} else {
 				weapon->Raise();

				SetAnimState ( ANIMCHANNEL_TORSO, "Torso_RaiseWeapon", 3 );
   			}
   		}
	} 

	weaponCatchup = false;

	// check for attack
	pfl.weaponFired = false;
 	if ( !influenceActive ) {
 		if ( ( usercmd.buttons & BUTTON_ATTACK ) && !weaponGone ) {
 			FireWeapon();
 		} else if ( oldButtons & BUTTON_ATTACK ) {
 			pfl.attackHeld = false;
 			weapon->EndAttack();
 		}
 	}

	if ( gameLocal.isMultiplayer && spectating ) {
		UpdateHudWeapon();
	}

	// update our ammo clip in our inventory
	if ( gameLocal.GetLocalPlayer() == this && ( currentWeapon >= 0 ) && ( currentWeapon < MAX_WEAPONS ) ) {
		inventory.clip[ currentWeapon ] = weapon->AmmoInClip();
 		if ( hud && ( currentWeapon == idealWeapon ) ) {
 			UpdateHudAmmo( hud );
		}
	}
}

/*
===============
idPlayer::Weapon_Vehicle
===============
*/
void idPlayer::Weapon_Vehicle( void ) {
	StopFiring();
	weapon->LowerWeapon();

	if ( ( usercmd.buttons & BUTTON_ATTACK ) && !( oldButtons & BUTTON_ATTACK ) ) {
		ProcessEvent ( &AI_EnterVehicle, focusEnt.GetEntity() );
		
		ClearFocus ( );
	}
}

/*
===============
idPlayer::Weapon_Usable
===============
*/
void idPlayer::Weapon_Usable( void ) {
	StopFiring();
	weapon->LowerWeapon();

	if ( ( usercmd.buttons & BUTTON_ATTACK ) && !( oldButtons & BUTTON_ATTACK ) ) {
		focusEnt->ProcessEvent ( &EV_Activate, this  );

		ClearFocus ( );
	}
}

/*
===============
idPlayer::Weapon_NPC
===============
*/
void idPlayer::Weapon_NPC( void ) {

	flagCanFire = false;

	if ( idealWeapon != currentWeapon ) {
		Weapon_Combat();
	}

	if ( currentWeapon )	{
		StopFiring();
	}

	if ( !focusEnt || focusEnt->health <= 0 ) {
		ClearFocus ( );
		return;
	}

	if ( talkCursor && ( usercmd.buttons & BUTTON_ATTACK ) && !( oldButtons & BUTTON_ATTACK ) ) {
		buttonMask |= BUTTON_ATTACK;
		if ( !talkingNPC ) {
			idAI *focusAI = static_cast<idAI*>(focusEnt.GetEntity());
			if ( focusAI ) {
				focusAI->TalkTo( this );
				talkingNPC = focusAI;
			}
		}
	} else if ( currentWeapon == SlotForWeapon ( "weapon_blaster" ) ) {
		Weapon_Combat();
	}
}


/*
===============
idPlayer::LowerWeapon
===============
*/
void idPlayer::LowerWeapon( void ) {
	if ( weapon && !weapon->IsHidden() ) {
		weapon->LowerWeapon();
	}
}

/*
===============
idPlayer::RaiseWeapon
===============
*/
void idPlayer::RaiseWeapon( void ) {
	if ( weapon && weapon->IsHidden() ) {
		weapon->RaiseWeapon();
	}
}

/*
===============
idPlayer::WeaponLoweringCallback
===============
*/
void idPlayer::WeaponLoweringCallback( void ) {
	SetAnimState ( ANIMCHANNEL_TORSO, "Torso_LowerWeapon", 3 );
	UpdateState();
}

/*
===============
idPlayer::WeaponRisingCallback
===============
*/
void idPlayer::WeaponRisingCallback( void ) {
	SetAnimState ( ANIMCHANNEL_TORSO, "Torso_RaiseWeapon", 2 );
	UpdateState();
}

/*
===============
idPlayer::Weapon_GUI
===============
*/
void idPlayer::Weapon_GUI( void ) {

	flagCanFire = false;

	if ( !objectiveSystemOpen ) {
		if ( idealWeapon != currentWeapon ) {
			Weapon_Combat();
		}
		StopFiring();
		weapon->LowerWeapon();
	}

	// disable click prediction for the GUIs. handy to check the state sync does the right thing
	if ( gameLocal.isClient && !net_clientPredictGUI.GetBool() ) {
		return;
	}

	if ( ( oldButtons ^ usercmd.buttons ) & BUTTON_ATTACK ) {
		sysEvent_t ev;
 		const char *command = NULL;
		bool updateVisuals = false;

		idUserInterface *ui = ActiveGui();
		if ( ui ) {
			// openQ4 VR (single player): a click on a world screen gives the
			// pointing hand a firmer tick than its hovers (UpdateVRGuiHover)
			vrFrameState_t frame;
			float trackingYaw;
			if ( !gameLocal.isMultiplayer && ( usercmd.buttons & BUTTON_ATTACK ) != 0 && ui == focusUI && vrSystem != NULL
					&& GetVRView( frame, trackingYaw ) && cvarSystem->GetCVarBool( "vr_menuHaptics" ) ) {
				vrSystem->Vibrate( frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT, 0.5f, 25 );
			}
 			ev = sys->GenerateMouseButtonEvent( 1, ( usercmd.buttons & BUTTON_ATTACK ) != 0 );
			command = ui->HandleEvent( &ev, gameLocal.time, &updateVisuals );
			if ( updateVisuals && focusEnt && ui == focusUI ) {
				focusEnt->UpdateVisuals();
			}
		}
		if ( gameLocal.isClient ) {
			// we predict enough, but don't want to execute commands
			return;
		}
		if ( focusEnt ) {
			HandleGuiCommands( focusEnt, command );
		} else {
			HandleGuiCommands( this, command );
		}
	}
}

/*
===============
idPlayer::UpdateWeapon
===============
*/
void idPlayer::UpdateWeapon( void ) {
	if ( health <= 0 ) {
		return;
	}

	assert( !spectating );

	// clients need to wait till the weapon and it's world model entity
	// are present and synchronized ( weapon.worldModel idEntityPtr to idAnimatedEntity )
	if ( gameLocal.isClient && (!weaponViewModel || !weaponWorldModel) ) {
		return;
	}

	// always make sure the weapon is correctly setup before accessing it
	if ( !weapon ) {
		if ( idealWeapon != -1 ) {
			SetWeapon( idealWeapon );
			// A snapshot can replace the weapon while a demo seek skips its
			// animation frames. Honour that catch-up request before clearing it,
			// just as Weapon_Combat does for an existing weapon. Otherwise the
			// first paused frame starts a fresh raise animation below the view.
			// A weapon for a new life the client saw begin raises with the
			// server's instead (netWeaponRaiseTime, set in ReadFromSnapshot).
			if ( weaponCatchup ) {
				weapon->NetCatchup();
			} else if ( netWeaponRaiseTime >= 0 ) {
				weapon->SetNetRaiseStartTime( netWeaponRaiseTime );
			}
			netWeaponRaiseTime = -1;
			weaponCatchup = false;
			assert( weapon );
		} else {
			return;
		}
	}
	
	
	if ( hiddenWeapon && tipUp && usercmd.buttons & BUTTON_ATTACK ) {
		HideTip();
	}

	// Make sure the weapon is in a settled state before preventing thinking due
	// to drag entity.  This way things like hitting reload, zoom, etc, wont crash
	if ( g_dragEntity.GetInteger() ) {
		StopFiring();
		flagCanFire = false;
		if ( weapon ) {
 			weapon->LowerWeapon();
 		}
 		dragEntity.Update( this );
		return;
	} else if ( focusType == FOCUS_CHARACTER) {
		flagCanFire = false;
		Weapon_NPC();
	} else if ( focusType == FOCUS_VEHICLE ) {
		flagCanFire = false;
		Weapon_Vehicle();
	} else if ( focusType == FOCUS_USABLE || focusType == FOCUS_USABLE_VEHICLE ) {
		flagCanFire = false;
		Weapon_Usable();
	} else if ( ActiveGui() ) {
		flagCanFire = false;
		Weapon_GUI();
	} else if ( !hiddenWeapon ) { /* no pda yet || ( ( weapon_pda >= 0 ) && ( idealWeapon == weapon_pda ) ) ) { */
		flagCanFire = true;
		Weapon_Combat();
	}	

	// Range finder for debugging
	if ( g_showRange.GetBool ( ) ) {
		idVec3	start;
		idVec3	end;
		trace_t	tr;
		
		start = GetEyePosition();
		end = start + viewAngles.ToForward() * 50000.0f;
		gameLocal.TracePoint( this, tr, start, end, MASK_SHOT_BOUNDINGBOX, this );

		idVec3 forward;
		idVec3 right;
		idVec3 up;		
		viewAngles.ToVectors ( &forward, &right, &up );
		gameRenderWorld->DrawText( va( "%d qu", ( int )( tr.endpos - start ).Length() ), start + forward * 100.0f + right * 25.0f, .2f, colorCyan, viewAxis );
		gameRenderWorld->DrawText( va( "%d m", ( int )( tr.endpos - start ).Length() ), start + forward * 100.0f + right * 25.0f - up * 6.0f, .2f, colorCyan, viewAxis );
		gameRenderWorld->DrawText( va( "%d 2d", ( int )DistanceTo2d( tr.endpos ) ), start + forward * 100.0f + right * 25.0f - up * 12.0f, .2f, colorCyan, viewAxis );
	}

	if ( weapon ) {
		if ( hiddenWeapon ) {
			weapon->LowerWeapon();
		}

		// update weapon state, particles, dlights, etc
		weaponViewModel->PresentWeapon( showWeaponViewModel );
	}
}

/*
===============
idPlayer::SpectateFreeFly
===============
*/
void idPlayer::SpectateFreeFly( bool force ) {
	idPlayer	*player;
	idVec3		newOrig;
	idVec3		spawn_origin;
	idAngles	spawn_angles;

	player = gameLocal.GetClientByNum( spectator );
	if ( force || gameLocal.time > lastSpectateChange ) {
		spectator = entityNumber;
		if ( player && player != this && !player->spectating && !player->IsInTeleport() ) {
			newOrig = player->GetPhysics()->GetOrigin();
			if ( player->physicsObj.IsCrouching() ) {
				newOrig[ 2 ] += pm_crouchviewheight.GetFloat();
			} else {
				newOrig[ 2 ] += pm_normalviewheight.GetFloat();
			}
			newOrig[ 2 ] += SPECTATE_RAISE;
			idBounds b = idBounds( vec3_origin ).Expand( pm_spectatebbox.GetFloat() * 0.5f );
			idVec3 start = player->GetPhysics()->GetOrigin();
			start[2] += pm_spectatebbox.GetFloat() * 0.5f;
			trace_t t;
			// assuming spectate bbox is inside stand or crouch box
// RAVEN BEGIN
// ddynerman: multiple clip worlds
			gameLocal.TraceBounds( player, t, start, newOrig, b, MASK_PLAYERSOLID, player );
// RAVEN END
			newOrig.Lerp( start, newOrig, t.fraction );
			SetOrigin( newOrig );
			idAngles angle = player->viewAngles;
			angle[ 2 ] = 0;
			SetViewAngles( angle );
		} else {	
			if( !SelectSpawnPoint( spawn_origin, spawn_angles ) ) {
				return;
			}
			spawn_origin[ 2 ] += pm_normalviewheight.GetFloat();
			spawn_origin[ 2 ] += SPECTATE_RAISE;
			SetOrigin( spawn_origin );
			SetViewAngles( spawn_angles );
		}
		lastSpectateChange = gameLocal.time + 500;
	}
}

/*
===============
idPlayer::SpectateCycle
===============
*/
void idPlayer::SpectateCycle( int direction ) {
	if ( gameLocal.time > lastSpectateChange ) {
		lastSpectateChange = gameLocal.time + 500;
		CycleSpectatorFollow( direction );
	}
}

static idPlayer *SpectatorFollowClient( int slot ) {
	// GetClientByNum deliberately maps an out-of-range index back to slot zero;
	// command targets need exact slot/type validation instead of that fallback.
	if ( slot < 0 || slot >= MAX_CLIENTS || slot >= gameLocal.numClients ||
		gameLocal.entities[slot] == NULL || !gameLocal.entities[slot]->IsType( idPlayer::GetClassType() ) ) {
		return NULL;
	}
	idPlayer *player = static_cast<idPlayer *>( gameLocal.entities[slot] );
	return player->IsFakeClient() ? NULL : player;
}

bool idPlayer::CycleSpectatorFollow( int direction ) {
	if ( direction != 1 && direction != -1 ) {
		return false;
	}
	const int count = Min( gameLocal.numClients, MAX_CLIENTS );
	const int start = spectator >= 0 && spectator < count ? spectator : ( direction > 0 ? -1 : 0 );
	for ( int attempt = 1; attempt <= count; ++attempt ) {
		const int candidateSlot = ( start + direction * attempt + count ) % count;
		idPlayer *candidate = SpectatorFollowClient( candidateSlot );
		if ( candidate == NULL || candidate->spectating ||
			!gameLocal.mpGame.CanSpectatorFollow( entityNumber, candidateSlot ) ) {
			continue;
		}
		// Attack and console cycling share this fresh authorization check.
		spectator = candidateSlot;
		candidate->UpdateHudWeapon( candidate->currentWeapon );
		return true;
	}
	// Nobody to follow. Release a followed player; a camera that is already free
	// stays where it is. SpectateFreeFly with no one followed puts the camera on
	// a spawn point, so every attack press alone on a server was a teleport.
	if ( spectator != entityNumber ) {
		SpectateFreeFly( true );
	}
	return false;
}

void idPlayer::RequestSpectatorFollow( spectatorFollow_t operation, int targetSlot ) {
	if ( !gameLocal.isMultiplayer || gameLocal.GetLocalPlayer() != this ||
		gameLocal.GetDemoState() != DEMO_NONE || gameLocal.isRepeater ||
		entityNumber < 0 || entityNumber >= MAX_CLIENTS || IsFakeClient() || !spectating ) {
		common->Printf( "%s\n", common->GetLocalizedString( "#str_42881" ) );
		return;
	}
	int targetSpawnId = 0;
	if ( operation == SPECTATOR_FOLLOW_PLAYER ) {
		idPlayer *target = SpectatorFollowClient( targetSlot );
		if ( target == NULL ) {
			common->Printf( "%s\n", common->GetLocalizedString( "#str_42882" ) );
			return;
		}
		targetSpawnId = gameLocal.GetSpawnId( target );
	} else if ( operation == SPECTATOR_FOLLOW_AUTO &&
		( targetSlot < MP_AUTOTRACK_OFF || targetSlot >= MP_AUTOTRACK_MODE_COUNT ) ) {
		common->Printf( "%s\n", common->GetLocalizedString( "#str_232206" ) );
		return;
	} else if ( operation == SPECTATOR_FOLLOW_CASTER && targetSlot != 0 && targetSlot != 1 ) {
		common->Printf( "%s\n", common->GetLocalizedString( "#str_232214" ) );
		return;
	}
	if ( gameLocal.isServer ) {
		ServerSpectatorFollow( operation, targetSlot, targetSpawnId );
	} else if ( gameLocal.isClient ) {
		idBitMsg request;
		byte buffer[6];
		request.Init( buffer, sizeof( buffer ) );
		request.BeginWriting();
		request.WriteByte( operation );
		request.WriteByte( targetSlot + 1 );
		request.WriteLong( targetSpawnId );
		// The existing event envelope proves this player's current spawn and
		// sender ownership before dispatch. Target identity is checked again.
		// A request, not a simulated event: it must not be lost to the frame
		// re-run test (idEntity::ClientSendRequestEvent).
		ClientSendRequestEvent( EVENT_SPECTATOR_FOLLOW, &request );
	}
}

void idPlayer::ServerSpectatorFollow( int operation, int targetSlot, int targetSpawnId ) {
	if ( !gameLocal.isServer || !gameLocal.isMultiplayer || gameLocal.isRepeater ||
		SpectatorFollowClient( entityNumber ) != this || botManager.IsBot( entityNumber ) ||
		!gameLocal.mpGame.IsInGame( entityNumber ) ||
		operation < SPECTATOR_FOLLOW_NEXT || operation > SPECTATOR_FOLLOW_CASTER ||
		( operation < SPECTATOR_FOLLOW_PLAYER && ( targetSlot != -1 || targetSpawnId != 0 ) ) ||
		( operation == SPECTATOR_FOLLOW_PLAYER && ( targetSlot < 0 || targetSlot >= MAX_CLIENTS ) ) ||
		( operation == SPECTATOR_FOLLOW_AUTO && ( targetSlot < MP_AUTOTRACK_OFF ||
			targetSlot >= MP_AUTOTRACK_MODE_COUNT || targetSpawnId != 0 ) ) ||
		( operation == SPECTATOR_FOLLOW_CASTER && ( ( targetSlot != 0 && targetSlot != 1 ) || targetSpawnId != 0 ) ) ) {
		return;
	}
	// Rate-limit rejected requests as well as successful camera changes.
	if ( gameLocal.time <= lastSpectateChange ) {
		return;
	}
	lastSpectateChange = gameLocal.time + 500;
	if ( !spectating ) {
		gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42881", "" );
		return;
	}
	if ( operation == SPECTATOR_FOLLOW_CASTER ) {
		// a view right, not a camera: it moves nothing and leaves auto-follow alone
		const char *notice = gameLocal.mpGame.ServerRequestCasterRole( entityNumber, targetSlot != 0 );
		if ( notice != NULL ) {
			gameLocal.ServerSendChatMessage( entityNumber, "server", notice, "" );
		}
		return;
	}
	if ( operation == SPECTATOR_FOLLOW_AUTO ) {
		SetSpectatorAutoFollow( targetSlot );
		return;
	}
	// A camera chosen by hand takes it back from auto-follow.
	if ( spectatorAutoFollow != MP_AUTOTRACK_OFF ) {
		SetSpectatorAutoFollow( MP_AUTOTRACK_OFF );
	}
	if ( operation == SPECTATOR_FOLLOW_FREE ) {
		// already free: stay put (see CycleSpectatorFollow)
		if ( spectator != entityNumber ) {
			SpectateFreeFly( true );
		}
		gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42884", "" );
		return;
	}
	if ( operation == SPECTATOR_FOLLOW_NEXT || operation == SPECTATOR_FOLLOW_PREV ) {
		if ( gameLocal.gameType == GAME_TOURNEY ) {
			// Keep the bracket order, arena transitions and existing cooldown.
			rvTourneyGameState *tourney = static_cast<rvTourneyGameState *>( gameLocal.mpGame.GetGameState() );
			if ( operation == SPECTATOR_FOLLOW_NEXT ) {
				tourney->SpectateCycleNext( this );
			} else {
				tourney->SpectateCyclePrev( this );
			}
		} else {
			CycleSpectatorFollow( operation == SPECTATOR_FOLLOW_NEXT ? 1 : -1 );
		}
		if ( spectator == entityNumber ) {
			gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42883", "" );
		}
		return;
	}
	idPlayer *target = SpectatorFollowClient( targetSlot );
	if ( target == NULL || gameLocal.GetSpawnId( target ) != targetSpawnId ||
		!gameLocal.mpGame.CanSpectatorFollow( entityNumber, targetSlot ) ) {
		gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42882", "" );
		return;
	}
	if ( gameLocal.gameType == GAME_TOURNEY ) {
		const int arena = target->GetArena();
		rvTourneyGameState *tourney = static_cast<rvTourneyGameState *>( gameLocal.mpGame.GetGameState() );
		if ( arena < 0 || arena >= MAX_ARENAS ||
			tourney->GetArena( arena ).GetState() == AS_INACTIVE || tourney->GetArena( arena ).GetState() == AS_DONE ||
			( tourney->GetArenaPlayers( arena )[0] != target && tourney->GetArenaPlayers( arena )[1] != target ) ||
			( arena != GetArena() && gameLocal.time <= lastArenaChange ) ) {
			gameLocal.ServerSendChatMessage( entityNumber, "server", "#str_42882", "" );
			return;
		}
		if ( arena != GetArena() ) {
			JoinInstance( arena );
			lastArenaChange = gameLocal.time + 2000;
		}
	}
	spectator = targetSlot;
	target->UpdateHudWeapon( target->currentWeapon );
}

/*
===============
idPlayer::SetSpectatorAutoFollow

openQ4: the mode is the spectator's own request; the server answers with the
mode it now runs so the client needs no replicated state to show it.
===============
*/
void idPlayer::SetSpectatorAutoFollow( int mode ) {
	static const char *const notices[ MP_AUTOTRACK_MODE_COUNT ] = {
		"#str_232200", "#str_232201", "#str_232202", "#str_232203", "#str_232204", "#str_232205"
	};
	if ( mode < MP_AUTOTRACK_OFF || mode >= MP_AUTOTRACK_MODE_COUNT ) {
		return;
	}
	if ( mode != spectatorAutoFollow ) {
		spectatorAutoTrack.Reset();
	}
	spectatorAutoFollow = mode;
	gameLocal.ServerSendChatMessage( entityNumber, "server", notices[ mode ], "" );
}

/*
===============
idPlayer::UpdateSpectatorAutoFollow

openQ4: moves an auto-following spectator's camera. Every candidate passes the
same fresh CanSpectatorFollow check as a camera chosen by hand, so auto-follow
can never reach a player this spectator may not watch. Attack and jump are the
camera's own controls and hand it back.
===============
*/
void idPlayer::UpdateSpectatorAutoFollow( void ) {
	if ( spectatorAutoFollow == MP_AUTOTRACK_OFF ) {
		return;
	}
	if ( ( usercmd.buttons & BUTTON_ATTACK ) != 0 || usercmd.upmove > 0 ) {
		SetSpectatorAutoFollow( MP_AUTOTRACK_OFF );
		return;
	}
	mpAutoTrackPlayer players[ MP_AUTOTRACK_CLIENTS ];
	for ( int slot = 0; slot < MAX_CLIENTS && slot < MP_AUTOTRACK_CLIENTS; ++slot ) {
		idPlayer *candidate = SpectatorFollowClient( slot );
		if ( candidate == NULL || candidate == this ||
			!gameLocal.mpGame.CanSpectatorFollow( entityNumber, slot ) ) {
			continue;
		}
		// Tourney cameras change arena only by the bracket controls.
		if ( gameLocal.gameType == GAME_TOURNEY && candidate->GetArena() != GetArena() ) {
			continue;
		}
		gameLocal.FillAutoTrackPlayer( candidate, slot, players[ slot ] );
	}
	const int followed = spectator != entityNumber ? spectator : -1;
	const int target = spectatorAutoTrack.Choose( spectatorAutoFollow, -1, followed, players, gameLocal.time );
	if ( target < 0 || target == followed ) {
		return;
	}
	idPlayer *chosen = SpectatorFollowClient( target );
	if ( chosen == NULL ) {
		return;
	}
	spectator = target;
	chosen->UpdateHudWeapon( chosen->currentWeapon );
}

/*
===============
idPlayer::NoteSpectatorAutoFollowKill
===============
*/
void idPlayer::NoteSpectatorAutoFollowKill( int attackerSlot, int victimSlot ) {
	for ( int slot = 0; slot < MAX_CLIENTS; ++slot ) {
		idPlayer *observer = SpectatorFollowClient( slot );
		if ( observer == NULL || !observer->spectating ) {
			continue;
		}
		// Every spectator's chooser remembers kills, so a mode switched on
		// later already knows who has been fighting.
		observer->spectatorAutoTrack.NoteKill( attackerSlot, victimSlot,
			observer->spectator != slot ? observer->spectator : -1, gameLocal.time );
	}
}

/*
===============
idPlayer::UpdateSpectating
===============
*/
void idPlayer::UpdateSpectating( void ) {
	assert( spectating );
	assert( !gameLocal.isClient || IsFakeClient() );
	assert( IsHidden() );
	idPlayer *player;
	if ( !gameLocal.isMultiplayer ) {
		return;
	}
	player = gameLocal.GetClientByNum( spectator );
	// Latch the followed entity the first frame a slot is followed. A different
	// entity in the same slot later is a disconnect and a new connection, even
	// if no frame ever saw the slot empty.
	if ( player != NULL && player != this ) {
		const int spawnId = gameLocal.GetSpawnId( player );
		if ( spectatorFollowSlot != spectator ) {
			spectatorFollowSlot = spectator;
			spectatorFollowSpawnId = spawnId;
		} else if ( spectatorFollowSpawnId != spawnId ) {
			player = NULL;
		}
	} else {
		spectatorFollowSlot = -1;
		spectatorFollowSpawnId = 0;
	}
	if ( !player || ( player->spectating && player != this ) ) {
		SpectateFreeFly( true );
	} else if ( player != this && !gameLocal.mpGame.CanSpectatorFollow(
		entityNumber, player->entityNumber ) ) {
		// Revalidate continuously so a countdown, role change, disconnect or
		// slot-generation change revokes an already selected POV immediately.
		SpectateFreeFly( true );
	} else if ( usercmd.upmove > 0 && player && player != this ) {
		// following someone and hit jump? release.
		SpectateFreeFly( false );
	} else if ( usercmd.buttons & BUTTON_ATTACK && gameLocal.gameType != GAME_TOURNEY ) {
		// tourney mode uses seperate cycling
		SpectateCycle();
	}
	if ( gameLocal.isServer ) {
		UpdateSpectatorAutoFollow();
	}
}

/*
===============
idPlayer::HandleSingleGuiCommand
===============
*/
bool idPlayer::HandleSingleGuiCommand( idEntity *entityGui, idLexer *src ) {
	idToken token;

	if ( !src->ReadToken( &token ) ) {
		return false;
	}

	if ( token == ";" ) {
		return false;
	}

	if ( token.Icmp( "addhealth" ) == 0 ) {
		if ( entityGui && health < 100 ) {
			int _health = entityGui->spawnArgs.GetInt( "gui_parm1" );
			int amt = ( _health >= HEALTH_PER_DOSE ) ? HEALTH_PER_DOSE : _health;
			_health -= amt;
			entityGui->spawnArgs.SetInt( "gui_parm1", _health );
			if ( entityGui->GetRenderEntity() && entityGui->GetRenderEntity()->gui[ 0 ] ) {
				entityGui->GetRenderEntity()->gui[ 0 ]->SetStateInt( "gui_parm1", _health );
			}
			health += amt;
			if ( health > 100 ) {
				health = 100;
			}
		}
		return true;
	}

	if ( token.Icmp( "ready" ) == 0 ) {
		PerformImpulse( IMPULSE_17 );
		return true;
	}

	if ( token.Icmp( "heal" ) == 0 && 
		entityGui->IsType( rvHealingStation::GetClassType() ) &&
		src->ReadToken( &token ) )
	{
		rvHealingStation * station = static_cast< rvHealingStation * >( entityGui );

		if ( token.Icmp( "begin" ) == 0 ) {
			station->BeginHealing( this );
		} else if ( token.Icmp( "end" ) == 0 ) {
			station->EndHealing( );
		} else {
			return false;
		}
		return true;
	}

	src->UnreadToken( &token );
	return false;
}

/*
==============
idPlayer::Collide
==============
*/
bool idPlayer::Collide( const trace_t &collision, const idVec3 &velocity ) {
	idEntity *other;
	other = gameLocal.entities[ collision.c.entityNum ];

	// allow client-side prediction of item collisions for simple client effects
	if ( gameLocal.isClient && !other->IsType( idItem::GetClassType() ) ) {
		return false;
	}


	if ( other ) {
		other->Signal( SIG_TOUCH );
		if ( !spectating ) {
			if ( other->RespondsTo( EV_Touch ) ) {
				other->ProcessEvent( &EV_Touch, this, &collision );
			}
		} else {
			if ( other->RespondsTo( EV_SpectatorTouch ) ) {
				other->ProcessEvent( &EV_SpectatorTouch, this, &collision );
			}
		}
	}
	return false;
}

/*
================
idPlayer::UpdateLocation

Searches nearby locations 
================
*/
 void idPlayer::UpdateLocation( void ) {
   	if ( hud ) {
 		idLocationEntity *locationEntity = gameLocal.LocationForPoint( GetEyePosition() );
 		if ( locationEntity ) {
 			hud->SetStateString( "location", locationEntity->GetLocation() );
 		} else {
// RAVEN BEGIN
// rjohnson: temp fix until id corrects slow downs created from constant string lookup
// 			hud->SetStateString( "location", common->GetLocalizedString( "#str_102911" ) );
 			hud->SetStateString( "location", "Unidentified" );
// RAVEN END
 		}
   	}
}

/*
================
Player_HasInteractiveGui
================
*/
static bool Player_HasInteractiveGui( const renderEntity_t *renderEntity ) {
	if ( renderEntity == NULL ) {
		return false;
	}

	for ( int guiIndex = 0; guiIndex < MAX_RENDERENTITY_GUI; guiIndex++ ) {
		if ( renderEntity->gui[ guiIndex ] != NULL && renderEntity->gui[ guiIndex ]->IsInteractive() ) {
			return true;
		}
	}

	return false;
}

/*
================
idPlayer::UpdateFocus

Searches nearby entities for interactive guis, possibly making one of them
the focus and sending it a mouse move event
================
*/
void idPlayer::UpdateFocus( void ) {
	
	// These only need to be updated at the last tic
	if ( !gameLocal.isLastPredictFrame ) {
		return;
	}
	// Bots never use interactive world GUIs, crosshairs, or focus brackets.
	if ( gameLocal.isMultiplayer && botManager.IsBot( entityNumber ) ) {
		return;
	}
	
	idClipModel*		clipModelList[ MAX_GENTITIES ];
	idClipModel*		clip;
	int					listedClipModels;
	idEntity*			ent;
	idUserInterface*	oldBrackets;
	int					oldTalkCursor;
	int					i;
	int					j;
	idVec3				start;
	idVec3				end;
	trace_t				renderTrace, bboxTrace, allTrace;
	guiPoint_t			pt;

// RAVEN BEGIN
	// mekberg: removed check to see if attack was held.
// RAVEN END

	// No focus during cinimatics
	if ( gameLocal.inCinematic ) {
		return;
	}

	// Focus has a limited time, make sure it hasnt expired
	if ( focusTime && gameLocal.time > focusTime ) {
		ClearFocus ( );
	}

 	if ( spectating ) {
 		return;
  	}

	if ( g_perfTest_noPlayerFocus.GetBool() ) {
		return;
	}

#ifndef _XENON
	// openQ4: pm_isZoomed is this process's look-sensitivity scale. Every player's
	// Think wrote it, so on a listen server the host's mouse slowed whenever the
	// player who thought last was scoped, and the host's own scope was undone by
	// anyone who was not.
	if ( IsLocalClient() ) {
		const int zoomedSlow = zoomed ? pm_zoomedSlow.GetInteger() : 0;
		if ( pm_isZoomed.GetInteger() != zoomedSlow ) {
			pm_isZoomed.SetInteger( zoomedSlow );
		}
	}
#endif

#ifdef _XENON
	if ( cursor ) {
		if ( weapon ) {
			cursor->SetStateInt( "autoaim", weapon->AllowAutoAim() ? 1 : 0 );
		} else {
			cursor->SetStateInt( "autoaim", 0 );
		}
	}
#endif
	
	// Kill the focus brackets when their time has elapsed
	oldBrackets = focusBrackets;	
	if ( focusBracketsTime && gameLocal.time > focusBracketsTime ) {
		focusBrackets = NULL;
		focusBracketsEnt = NULL;
		focusBracketsGuiId = 0;
	}

	oldTalkCursor = talkCursor;
	talkCursor = 0;
	start = GetEyePosition();
	if ( !gameLocal.isMultiplayer ) {
		// openQ4 VR: the weapon hand points at world GUIs, characters and usable
		// things from where it aims, so a GUI's cursor lands where the laser does
		// rather than a forearm away from it (single player; multiplayer keeps the
		// eye, which the server can trace). Aimed by the head, they answer the
		// tracked head, where the crosshair is drawn from.
		if ( !GetVRAimOrigin( start ) ) {
			GetVRHeadOrigin( start );
		}
	}
	end = start + viewAngles.ToForward() * 768.0f;
	// openQ4 VR (single player): a free fingertip near a world screen takes
	// its focus from the laser, along a short ray through the fingertip that
	// puts the cursor under it (FindVRTouch); UpdateVRTouchPress clicks it
	idVec3 touchStart;
	idVec3 touchEnd;
	float touchDistance = 0.0f;
	int touchHand = -1;
	idEntity *touchScreen = NULL;
	const bool touching = !gameLocal.isMultiplayer && FindVRTouch( touchStart, touchEnd, touchDistance, touchHand, touchScreen );
	// openQ4 (single player): a tap on a touch screen's free area focuses
	// through the tapped point instead of the crosshair, and its press clicks
	// the world screen it finds (UpdateScreenTapPress); a VR fingertip comes first
	const bool screenTapping = !touching && !gameLocal.isMultiplayer && AimScreenTap( start, end );
	// a GUI focus that outlives its ray (FOCUS_GUI_TIME) is not the tap's
	bool focusedGuiThisTic = false;

 	// player identification -> names to the hud
 	if ( gameLocal.isMultiplayer && IsLocalClient() ) {
		trace_t trace;
 		idVec3 end = start + viewAngles.ToForward() * 768.0f;
		gameLocal.TracePoint( this, trace, start, end, MASK_SHOT_BOUNDINGBOX, this );
		// no aim text if player is invisible
		// openQ4 (MP-15): hud_crosshairNames 0 names nobody, 2 only team mates
		bool aimNamed = ( trace.fraction < 1.0f ) && ( trace.c.entityNum < MAX_CLIENTS ) && ( !((idPlayer*)gameLocal.entities[ trace.c.entityNum ])->PowerUpActive( POWERUP_INVISIBILITY ) );
		if ( aimNamed && hud_crosshairNames.GetInteger() != 1 ) {
			const idPlayer *aimed = static_cast< const idPlayer * >( gameLocal.entities[ trace.c.entityNum ] );
			aimNamed = hud_crosshairNames.GetInteger() == 2 && gameLocal.IsTeamGame() && aimed->team == team;
		}
 		if ( aimNamed ) {
			const char* teammateHealth = "";
			idPlayer* p = static_cast<idPlayer*>(gameLocal.entities[ trace.c.entityNum ]);			
			
			if( trace.c.entityNum != aimClientNum ) {
				if( mphud ) {		
					mphud->SetStateString( "aim_text", va( "%s\n%s", gameLocal.userInfo[ trace.c.entityNum ].GetString( "ui_name" ), gameLocal.userInfo[ trace.c.entityNum ].GetString( "ui_clan" ) ) );
					if( gameLocal.IsTeamGame() ) {
						mphud->SetStateInt( "aim_player_team", p->team );
	
						if( p->team == team ) {
							teammateHealth = va( "^iteh %d / ^itea %d", p->health, p->inventory.armor );
						}

						// when looking at a friendly, color the crosshair
						if( cursor ) {
							if( p->team == team ) {
								cursor->HandleNamedEvent( "targetFriendly" );
							} else {
								cursor->HandleNamedEvent( "clearTarget" );
							}
						}
					}
					
					mphud->SetStateString( "aim_teammate_health", teammateHealth );
					

					mphud->HandleNamedEvent( "aim_text" );
					aimClientNum = trace.c.entityNum;
				}	
			} else {
				// update health
				if( gameLocal.IsTeamGame() && p->team == team ) {
					teammateHealth = va( "^iteh %d / ^itea %d", p->health, p->inventory.armor );
				}

				mphud->SetStateString( "aim_teammate_health", teammateHealth );
			}
		} else {
			if( mphud && aimClientNum != -1 ) {
				mphud->HandleNamedEvent( "aim_fade" );
				aimClientNum = -1;
			}
			if( cursor ) {
				cursor->HandleNamedEvent( "clearTarget" );
			}
		}
 	}
 
#ifdef _XENON

		bboxTrace.fraction = -1;
		
		bestEnemy = NULL;
		if ( gameLocal.isMultiplayer ) {
			
			if ( !weapon || !weapon->AllowAutoAim() ) {
				usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
				if ( cursor ) {
					cursor->SetStateInt("enemyFocus", 0);
				}
				return;
			}
			
			idEntity *ent = NULL;
			idActor *actor = NULL;
			bool inside;
			bool showDebug = cvarSystem->GetCVarBool("pm_showAimAssist");
			float bDist = cvarSystem->GetCVarInteger("pm_AimAssistDistance");
			float dist;
			idFrustum aimArea;
			float dNear, dFar, size;
			renderView_t *rv = GetRenderView();
			float fovY, fovX;
			// field of view
 			gameLocal.CalcFov( CalcFov( true ), fovX, fovY );
			
		
			dNear = cvarSystem->GetCVarFloat( "r_znear" );
			dFar = cvarSystem->GetCVarInteger("pm_AimAssistDistance");
			
#ifndef _FINAL
			if ( cvarSystem->GetCVarInteger("pm_AimAssistTest") != 0 ) {
				size = dFar * idMath::Tan( DEG2RAD( fovY * 0.5f ) ) * pm_AimAssistFOV.GetFloat()/100.0;
			} else 
#endif
			{
				size = dFar * idMath::Tan( DEG2RAD( fovY * 0.5f ) ) * weapon->GetAutoAimFOV()/100.0;
			}		
			
			aimArea.SetOrigin( GetEyePosition() );
			aimArea.SetAxis( viewAngles.ToMat3() );
			aimArea.SetSize( dNear, dFar, size, size );
		

			if ( showDebug ) {
				gameRenderWorld->DebugFrustum(colorRed, aimArea, false, 20);
			}

			idLinkList<idEntity> *entities = &gameLocal.snapshotEntities;
			if ( gameLocal.isServer ) {
				entities = &gameLocal.spawnedEntities;
			}
			ent = entities->Next();
			while ( ent != NULL ) {

				bool isOk = true;
									
				if ( !ent->IsType(idPlayer::GetClassType()) ) {
					isOk = false;
				} else if ( gameLocal.IsTeamGame() && ((idPlayer*)ent)->team == team ) {
					isOk = false;
				} else if ( ((idPlayer*)ent)->instance != instance ) {
					isOk = false;
				} else if ( ((idPlayer*)ent)->spectating ) {
					isOk = false;
				} else if ( !idStr::Icmp(name.c_str(),ent->name.c_str()) ) {
					isOk = false;
				} else if ( ent->health <= 0 ) {
					isOk = false;
				}

				if ( !isOk ) {
					if ( gameLocal.isServer ) {
						ent = ent->spawnNode.Next();
					} else {
						ent = ent->snapshotNode.Next();
					}
					continue;
				}
				
				const idBounds &bounds = ent->GetPhysics()->GetAbsBounds();
				if ( showDebug ) {
					gameRenderWorld->DebugBounds(colorGreen, bounds, vec3_origin, 20);
				}
				inside = aimArea.IntersectsBounds(bounds);
				if ( inside ) {
					dist = bounds.ShortestDistance(GetEyePosition());
					if ( bDist > dist ) {
						if ( bboxTrace.fraction == -1 ) {
							gameLocal.TracePoint( this, bboxTrace, start, end, MASK_SHOT_BOUNDINGBOX, this );
						}
						if ( ( bboxTrace.fraction < 1.0f ) && ( bboxTrace.c.entityNum != ent->entityNumber ) ) {
							idVec3 v = end - start;
							if ( ((v.Length() * bboxTrace.fraction) + 5.0f) >= dist ) {
								// close enough to the bbox
								bDist = dist;
								bestEnemy = (idActor *)ent;
							}
						} else {
							// Didn't hit anything, so this must be in view
							bDist = dist;
							bestEnemy = (idActor *)ent;
						}
					}
				}					

				if ( gameLocal.isServer ) {
					ent = ent->spawnNode.Next();
				} else {
					ent = ent->snapshotNode.Next();
				}
			}
			
			if ( !gameLocal.isMultiplayer || (gameLocal.isMultiplayer && IsLocalClient() ) ) {
				if ( bestEnemy ) {
					if ( cursor ) {
						cursor->SetStateInt("enemyFocus", 1);
						idVec3 altEnd = bestEnemy->GetPhysics()->GetOrigin();
						altEnd[2]+=35.0f; // origin is always below the monster's feet for whatever reason, so aim at this
						trace_t trace;
					
						gameLocal.TracePoint( this, trace, start, altEnd, MASK_SHOT_BOUNDINGBOX, this );
						if ( ( trace.fraction < 1.0f ) && ( trace.c.entityNum == bestEnemy->entityNumber ) ) {
							int slow = pm_AimAssistSlow.GetInteger();
							usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : slow );
						} else {
							usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
						}
					} else {
						usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
						if ( cursor ) {
							cursor->SetStateInt("enemyFocus", 0);
						}
					}
				} else {
					usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
					if ( cursor ) {
						cursor->SetStateInt("enemyFocus", 0);
					}
				}
			}
			return;
		}

#endif

	if ( touching ) {
		start = touchStart;
		end = touchEnd;
	}

	idBounds bounds( start );
	bounds.AddPoint( end );
	if ( touching ) {
		// the short ray can be thinner than a screen's clip model is found by
		// (FindVRTouch looks in a box round the fingertip); the traces keep to the ray
		bounds.ExpandSelf( 4.0f );
	}
	
	listedClipModels = gameLocal.ClipModelsTouchingBounds( this, bounds, -1, clipModelList, MAX_GENTITIES );

	// dluetscher: added optimization to eliminate redundant traces
	renderTrace.fraction = -1;
	bboxTrace.fraction = -1;
	allTrace.fraction = -1;
	
	// no pretense at sorting here, just assume that there will only be one active
	// gui within range along the trace
	bool wasTargetFriendly = targetFriendly;
	targetFriendly = false;
	for ( i = 0; i < listedClipModels; i++ ) {
		clip = clipModelList[ i ];
		ent = clip->GetEntity();
//RITUAL BEGIN
//singlis: if ent is null, continue;
		if(ent == NULL || ent->IsHidden()) {
			continue;
		}
//RITUAL END

		float focusLength = (ent->GetPhysics()->GetOrigin() - start).LengthFast() - ent->GetPhysics()->GetBounds().GetRadius();
		//  SP only
		//	basically what was happening was that heads, which are an idAFAttachment, were being used for the focusLength
		//	calculations, but that generates a different focus length than the body would (when you scan the crosshair back 
		//	and forth between the head and body).  This ends up looking like a bug when you are right at the threshold where
		//	the body will display the name and rank, but doesn't when you pitch up to aim at the head.  Hence, using the body
		//	for this special case.
		if ( !gameLocal.isMultiplayer && ent->IsType( idAFAttachment::GetClassType() )) {
			idEntity *body = static_cast<idAFAttachment *>( ent )->GetBody();
			if ( body && body->IsType( idAI::GetClassType()) ) 	{
				focusLength = (body->GetPhysics()->GetOrigin() - start).LengthFast() - body->GetPhysics()->GetBounds().GetRadius();
			}
		}
		
		bool isAI = ent->IsType( idAI::GetClassType() );
		bool isFriendly = false;
		
		if ( isAI ) {
			isFriendly = (static_cast<idAI *>( ent )->team == team);
		}
		
		//change crosshair color if over a friendly
		if ( !gameLocal.isMultiplayer 
			&& focusType == FOCUS_NONE 
			&& !g_crosshairCharInfoFar.GetBool() ) {
			if ( focusLength < 512 ) {
				bool newTargetFriendly = false;
				if ( isAI && isFriendly ) {
					newTargetFriendly = true;
				} else if ( ent->IsType( idAFAttachment::GetClassType() ) ) {
					idEntity *body = static_cast<idAFAttachment *>( ent )->GetBody();
					if ( body && body->IsType( idAI::GetClassType() ) && ( static_cast<idAI *>( body )->team == team ) ) {
						newTargetFriendly = true;
					}
				}
				if ( newTargetFriendly ) {
				
					// dluetscher: added optimization to eliminate redundant traces
					if ( renderTrace.fraction == -1 ) {
						gameLocal.TracePoint( this, renderTrace, start, end, MASK_SHOT_RENDERMODEL, this );
					}
					if ( ( renderTrace.fraction < 1.0f ) && ( renderTrace.c.entityNum == ent->entityNumber ) ) {
						targetFriendly = true;
						if( cursor && !wasTargetFriendly ) {
							cursor->HandleNamedEvent( "showCrossBuddy" );
						}
					}
				}
			}
		}

// RAVEN BEGIN

#ifdef _XENON
		if ( doAimAssist ) {
			if ( isAI && !isFriendly && (ent->health > 0) ) {
				
				if ( idStr::Icmp( name.c_str(),ent->name.c_str() ) != 0 ) {
				
					const idBounds &bounds = ent->GetPhysics()->GetAbsBounds();
					//if ( showDebug ) {
						//gameRenderWorld->DebugBounds(colorGreen, bounds, vec3_origin, 20);
					//}
					bool inside = aimArea.IntersectsBounds(bounds);
					
					if ( inside ) {
						dist = bounds.ShortestDistance(GetEyePosition());
						if ( bDist > dist ) {
							if ( bboxTrace.fraction == -1 ) {
								gameLocal.TracePoint( this, bboxTrace, start, end, MASK_SHOT_BOUNDINGBOX, this );
							}
							if ( ( bboxTrace.fraction < 1.0f ) && ( bboxTrace.c.entityNum != ent->entityNumber ) ) {
								idVec3 v = end - start;
								if ( ((v.Length() * bboxTrace.fraction) + 5.0f) >= dist ) {
									// close enough to the bbox
									bDist = dist;
									bestEnemy = (idActor *)ent;
								}
							} else {
								// Didn't hit anything, so this must be in view
								bDist = dist;
								bestEnemy = (idActor *)ent;
							}
						}
					}					
				}
			}
		}
#endif

// mekberg: allowFocus removed
		if ( focusLength < (g_crosshairCharInfoFar.GetBool()?256.0f:80.0f) ) {
// RAVEN END
			if ( ent->IsType( idAFAttachment::GetClassType() ) ) {
				idEntity *body = static_cast<idAFAttachment *>( ent )->GetBody();
				if ( body && body->IsType( idAI::GetClassType() ) && ( static_cast<idAI *>( body )->GetTalkState() >= TALK_OK ) ) {

					// dluetscher: added optimization to eliminate redundant traces
					if ( renderTrace.fraction == -1 ) {
						gameLocal.TracePoint( this, renderTrace, start, end, MASK_SHOT_RENDERMODEL, this );
					}
					if ( ( renderTrace.fraction < 1.0f ) && ( renderTrace.c.entityNum == ent->entityNumber ) ) {
						SetFocus ( FOCUS_CHARACTER, FOCUS_TIME, body, NULL );
						if ( focusLength < 80.0f ) {
							talkCursor = 1;
						}
						break;
					}
				}
				continue;
			}

			if ( isAI ) {
 				if ( static_cast<idAI *>( ent )->GetTalkState() >= TALK_OK ) {

					// dluetscher: added optimization to eliminate redundant traces
					if ( renderTrace.fraction == -1 ) {
						gameLocal.TracePoint( this, renderTrace, start, end, MASK_SHOT_RENDERMODEL, this );
					}
					if ( ( renderTrace.fraction < 1.0f ) && ( renderTrace.c.entityNum == ent->entityNumber ) ) {
						SetFocus ( FOCUS_CHARACTER, FOCUS_TIME, ent, NULL );
						if ( focusLength < 80.0f ) {
							talkCursor = 1;
						}
						break;
					}
				}
				continue;
			}
		}

		if ( focusLength < 80.0f ) {
			if ( ent->IsType( rvVehicle::GetClassType() ) ) {
				rvVehicle* vehicle = static_cast<rvVehicle*>(ent);
					// dluetscher: added optimization to eliminate redundant traces
				if ( bboxTrace.fraction == -1 ) {
					gameLocal.TracePoint( this, bboxTrace, start, end, MASK_SHOT_BOUNDINGBOX, this );
				}
				if ( ( bboxTrace.fraction < 1.0f ) && ( bboxTrace.c.entityNum == ent->entityNumber ) && ((end - start).Length() * bboxTrace.fraction < vehicle->FocusLength()) ) {
					//jshepard: locked or unusable vehicles
					if ( !vehicle->IsLocked() && vehicle->HasOpenPositions() ) {
						SetFocus ( FOCUS_VEHICLE, FOCUS_TIME, ent, NULL );
					} else {
						SetFocus ( FOCUS_LOCKED_VEHICLE, FOCUS_TIME, ent, NULL );
					}
					break;
				}
			} 

			//jshepard: unusable vehicle
			if( ent->spawnArgs.GetBool( "unusableVehicle", "0" ) ) {
				if ( allTrace.fraction == -1.f ) {
					gameLocal.TracePoint( this, allTrace, start, end, MASK_ALL, this );
				}
				if ( ( allTrace.fraction < 1.0f ) && ( allTrace.c.entityNum == ent->entityNumber ) ) {
					SetFocus ( FOCUS_LOCKED_VEHICLE, FOCUS_TIME, ent, NULL );
					break;
				}
			}
			// Usable entities are last
			if ( ent->fl.usable ) {
			//jshepard: fake vehicles
				if ( allTrace.fraction == -1.f ) {
					gameLocal.TracePoint( this, allTrace, start, end, MASK_ALL, this );
				}
				if ( ( allTrace.fraction < 1.0f ) && ( allTrace.c.entityNum == ent->entityNumber ) ) {
					if( ent->spawnArgs.GetBool("crosshair_vehicle"))	{
						SetFocus ( FOCUS_USABLE_VEHICLE, FOCUS_TIME, ent, NULL );
					}	else	{
						SetFocus ( FOCUS_USABLE, FOCUS_TIME, ent, NULL );
					}
					break;
				}
			}
		}

		if ( !Player_HasInteractiveGui( ent->GetRenderEntity() ) ) {
			continue;
		}

		if ( ent->spawnArgs.GetBool( "inv_item" ) ) {
			// don't allow guis on pickup items focus
			continue;
		}

		pt = gameRenderWorld->GuiTrace( ent->GetModelDefHandle(), start, end );
		if ( pt.x != -1 ) {
			idUserInterface*	ui = NULL;			
			renderEntity_t*		focusGUIrenderEntity;
			
			focusGUIrenderEntity = ent->GetRenderEntity();
			if ( !focusGUIrenderEntity ) {
				continue;
			}

			if ( pt.guiId >= 1 && pt.guiId <= MAX_RENDERENTITY_GUI ) {
				ui = focusGUIrenderEntity->gui[ pt.guiId-1 ];
			}
			
			if ( ui == NULL || !ui->IsInteractive ( ) ) {
				continue;
			}

			// All focused guis get brackets
			focusBrackets = ui;
			focusBracketsEnt = ent;
			focusBracketsGuiId = pt.guiId;

			const float guiFocusLength = ( end - start ).LengthFast() * pt.fraction;

			// Any GUI that is too far away will just get bracket focus so the player can still shoot 
			// but still see which guis are interractive
			if ( guiFocusLength > 300.0f ) {
				ClearFocus ( );
				break;
			} else if ( guiFocusLength > 80.0f ) {
				ClearFocus ( );
				focusType = FOCUS_BRACKETS;
#ifdef _XENON
				// Hide the "press whatever" text
				hud->SetStateInt( "GUIIsNotUsingDPad", 3 );
				hud->SetStateInt( "hideInteractive", 1 );
#endif
				break;
			}

			// If this is the first time this gui was activated then set up some things
			if ( focusEnt != ent ) {
				const idKeyValue* kv;
				
				// new activation
				// going to see if we have anything in inventory a gui might be interested in
				// need to enumerate inventory items
				ui->SetStateInt( "inv_count", inventory.items.Num() );
				for ( j = 0; j < inventory.items.Num(); j++ ) {
					idDict *item = inventory.items[ j ];
					const char *iname = item->GetString( "inv_name" );
					iname = common->GetLocalizedString( iname );

					const char *iicon = item->GetString( "inv_icon" );
					const char *itext = item->GetString( "inv_text" );

					ui->SetStateString( va( "inv_name_%i", j), iname );
					ui->SetStateString( va( "inv_icon_%i", j), iicon );
					ui->SetStateString( va( "inv_text_%i", j), itext );
					kv = item->MatchPrefix("inv_id", NULL);
					if ( kv ) {
						ui->SetStateString( va( "inv_id_%i", j ), kv->GetValue() );
					}
					ui->SetStateInt( iname, 1 );
				}

				for( j = 0; j < inventory.pdaSecurity.Num(); j++ ) {
					const char *p = inventory.pdaSecurity[ j ];

					if ( p && *p ) {
						ui->SetStateInt( p, 1 );
					}
				}

				ui->SetStateString( "player_health", va("%i", health ) );
				ui->SetStateString( "player_armor", va( "%i%%", inventory.armor ) );
				if ( !gameLocal.isMultiplayer ) {
					if ( vrSystem != NULL && vrSystem->IsActive() && cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
						const idVec3 hit = start + ( end - start ) * pt.fraction;
						gameLocal.Printf( "VR GUI focus %s at %.2f %.2f, world %.2f %.2f %.2f\n", ent->GetName(), pt.x, pt.y, hit.x, hit.y, hit.z );
					}
				}

				kv = ent->spawnArgs.MatchPrefix( "gui_", NULL );
				while ( kv ) {
					ui->SetStateString( kv->GetKey(), common->GetLocalizedString( kv->GetValue() ) );
					kv = ent->spawnArgs.MatchPrefix( "gui_", kv );
				}
			}

			// clamp the mouse to the corner
			const char*	command;
			sysEvent_t	ev;
 			ev = sys->GenerateMouseMoveEvent( -2000, -2000 );
			command = ui->HandleEvent( &ev, gameLocal.time );
  			HandleGuiCommands( ent, command );

			// move to an absolute position
 			ev = sys->GenerateMouseMoveEvent( pt.x * SCREEN_WIDTH, pt.y * SCREEN_HEIGHT );
			command = ui->HandleEvent( &ev, gameLocal.time );
 			HandleGuiCommands( ent, command );
			
#ifdef _XENON
			int usepad = 0;
			if ( focusUI ) {
				idStr value;
				if ( ui->GetPresentationValue( "dpadGUI", value ) ) {
					usepad = atoi( value.c_str() );
				}
			}
			hud->SetStateInt( "GUIIsNotUsingDPad", (usepad) ? 0 : 1 );
			hud->SetStateInt( "hideInteractive", 0 );
#endif

			focusGuiPoint = start + ( end - start ) * pt.fraction;
			SetFocus ( FOCUS_GUI, FOCUS_GUI_TIME, ent, ui );
			focusedGuiThisTic = true;
			break;
		}
	}

	if ( !gameLocal.isMultiplayer ) {
		UpdateScreenTapPress( screenTapping && focusedGuiThisTic && focusType == FOCUS_GUI && focusUI != NULL );
	}

	if ( !gameLocal.isMultiplayer ) {
		// openQ4 VR: the fingertip presses the screen it focused; the hand
		// pointing at or touching a world screen feels each control it crosses
		const bool touched = touching && focusType == FOCUS_GUI && focusUI != NULL && focusEnt.GetEntity() == touchScreen;
		UpdateVRTouchPress( touched, touchDistance, touchHand );
		vrFrameState_t frame;
		float trackingYaw;
		const int pointingHand = GetVRView( frame, trackingYaw ) && frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
		UpdateVRGuiHover( focusType == FOCUS_GUI ? focusUI : NULL, touched ? touchHand : pointingHand );
	}

#ifdef _XENON
	if ( !gameLocal.isMultiplayer || (gameLocal.isMultiplayer && IsLocalClient() ) ) {
		
		if ( !weapon || !weapon->AllowAutoAim() ) {
			if ( cursor ) {
				cursor->SetStateInt("enemyFocus", 0);
			}
			usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
		} else {		
		
			if ( bestEnemy && doAimAssist ) {
				if ( cursor ) {
					cursor->SetStateInt("enemyFocus", 1);
				}
				trace_t trace;
				idVec3 altEnd = bestEnemy->GetPhysics()->GetOrigin();
				altEnd[2]+=35.0f; // origin is always below the monster's feet for whatever reason, so aim at this
				gameLocal.TracePoint( this, trace, start, altEnd, MASK_SHOT_BOUNDINGBOX, this );
				if ( ( trace.fraction < 1.0f ) && ( trace.c.entityNum == bestEnemy->entityNumber ) ) {
					int slow = pm_AimAssistSlow.GetInteger();
					usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : slow );
				} else {
					usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
				}
			} else {
				usercmdGen->SetSlowJoystick( zoomed ? pm_zoomedSlow.GetInteger() : 100 );
				if ( cursor ) {
					cursor->SetStateInt("enemyFocus", 0);
				}
			}
		}
	}
#endif

	if ( !gameLocal.isMultiplayer || (gameLocal.isMultiplayer && IsLocalClient() ) ) {
		if ( wasTargetFriendly && !targetFriendly && focusType == FOCUS_NONE ) {
			if ( cursor ) {
				cursor->HandleNamedEvent ( WeaponIsEnabled() ? "showCrossCombat" : "crossHide" );
			}
		}
	}

	// Update the focus brackets within the hud (or keep timing for 3D VR brackets)
	if ( focusBrackets && hud ) {
		const bool vrActive = vrSystem != NULL && vrSystem->IsActive();
		if ( focusType == FOCUS_BRACKETS || focusType == FOCUS_GUI ) {
			if ( !vrActive && ( !oldBrackets || focusBracketsTime ) ) {
				hud->HandleNamedEvent ( "showBrackets" );			
			}
			focusBracketsTime = 0;
		} else {
			if ( focusBracketsTime == 0 ) {
				if ( !vrActive ) {
					hud->HandleNamedEvent ( "fadeBrackets" );
				}
				focusBracketsTime = gameLocal.time + 2000;
			}
		}
		if ( vrActive ) {
			hud->HandleNamedEvent( "hideBrackets" );
			focusBrackets->SetStateBool( "2d_calc", false );
		} else {
			focusBrackets->SetStateBool ( "2d_calc", true );
		}
	}	

 	if ( cursor && ( oldTalkCursor != talkCursor ) ) {
 		cursor->SetStateInt( "talkcursor", talkCursor );
 	}
 
}

/*
================
idPlayer::ClearFocus
================
*/
void idPlayer::ClearFocus ( void ) {
	SetFocus ( FOCUS_NONE, 0, NULL, NULL );
}

void idPlayer::UpdateFocusCharacter( idEntity* newEnt ) {
	if ( !cursor ) {
		return;
	}
	// Handle character interaction
	cursor->SetStateString( "npc", common->GetLocalizedString(newEnt->spawnArgs.GetString( "npc_name", "Joe" )) );
	cursor->SetStateString( "npcdesc", common->GetLocalizedString(newEnt->spawnArgs.GetString( "npc_description", "" )) );
	if ( newEnt->IsType( rvAIMedic::GetClassType() ) ) {
		if ( ((rvAIMedic*)newEnt)->isTech ) {
			cursor->SetStateInt( "npc_medictech", 2 );
		} else {
			cursor->SetStateInt( "npc_medictech", 1 );
		}
	} else {
		cursor->SetStateInt( "npc_medictech", 0 );
	}
	// openQ4: The Awakening's cursor shows a "wait" talk crosshair while the
	// character's talk state is TALK_WAIT, which its game code passed here;
	// retail's cursor does not read it
	cursor->SetStateInt( "npc_talkstate", newEnt->IsType( idAI::GetClassType() ) ? static_cast<idAI *>( newEnt )->GetTalkState() : TALK_NEVER );
}
/*
================
idPlayer::SetFocus
================
*/
void idPlayer::SetFocus ( playerFocus_t newType, int _focusTime, idEntity* newEnt, idUserInterface* newUI ) {
	const char* command;

	// Handle transitions from one user interface to another or to none
	if ( newUI != focusUI ) {
		if ( focusUI ) {		
			command = focusUI->Activate( false, gameLocal.time );
			HandleGuiCommands( focusEnt, command );
			StartSound( "snd_guiexit", SND_CHANNEL_ANY, 0, false, NULL );
		}			
		if ( newUI ) {
			command = newUI->Activate( true, gameLocal.time );
			HandleGuiCommands( newEnt, command );
			StartSound( "snd_guienter", SND_CHANNEL_ANY, 0, false, NULL );

			// Hide the weapon when a gui is being used
			/*
			if ( weapon ) {
				weapon->Hide();				
			}
			*/
		}/*
		 else if ( weapon ) {
			// Show the weapon since it was hidden when a gui first got focus
			weapon->Show();
		}		
		*/
	}

	//jshepard: the medic/tech crosshair won't update unless handleNamedEvent is called. I moved this outside
	//of the switch below because the focus type is the same when moving directly from marine to marine, but the
	//medic/tech status may change.
	if ( newType == FOCUS_CHARACTER ) {
		if ( newEnt != focusEnt ) {
			UpdateFocusCharacter( newEnt );
			cursor->HandleNamedEvent ( "showCrossTalk" );
		}
	}
	// Show the appropriate cursor for the current focus type
	if ( cursor && ( focusType != newType ) ) {
		switch ( newType ) {
			case FOCUS_VEHICLE:
			case FOCUS_USABLE_VEHICLE:
				cursor->HandleNamedEvent ( "showCrossVehicle" );
				break;
			case FOCUS_LOCKED_VEHICLE:
				cursor->HandleNamedEvent ( "showCrossVehicleLocked" );
				break;
			case FOCUS_USABLE:
				cursor->HandleNamedEvent ( "showCrossUsable" );
				break;
			case FOCUS_GUI:
				cursor->HandleNamedEvent ( "showCrossGui" );
				break;
			case FOCUS_CHARACTER:
				if ( newEnt != focusEnt ) {
					UpdateFocusCharacter( newEnt );
				}
				cursor->HandleNamedEvent ( "showCrossTalk" );
				break;
			default:
				// Make sure the weapon is shown in the default state
// RAVEN BEGIN
// abahr: don't do this if weapons are disabled
				cursor->HandleNamedEvent ( WeaponIsEnabled() ? "showCrossCombat" : "crossHide" );
// RAVEN END
				break;
		}
	}


	focusType = newType;
	focusEnt  = newEnt;
	focusUI	  = newUI;
	
	if ( focusType == FOCUS_NONE ) {
		focusTime = 0;
	} else {
		focusTime = gameLocal.time + _focusTime;
	}
}

/*
=================
idPlayer::CrashLand

Check for hard landings that generate sound events
=================
*/
void idPlayer::CrashLand( const idVec3 &oldOrigin, const idVec3 &oldVelocity ) {
	idVec3		origin, velocity;
	idVec3		gravityVector, gravityNormal;
	float		delta;
	float		dist;
	float		vel, acc;
	float		t;
	float		a, b, c, den;
	waterLevel_t waterLevel;
 	bool		noDamage;

	pfl.softLanding = false;
	pfl.hardLanding = false;

	// if the player is not on the ground
	if ( !physicsObj.HasGroundContacts() ) {
		return;
	}

	gravityNormal = physicsObj.GetGravityNormal();

	// if the player wasn't going down
	if ( ( oldVelocity * -gravityNormal ) >= 0.0f ) {
		return;
	}

	waterLevel = physicsObj.GetWaterLevel();

	// never take falling damage if completely underwater
	if ( waterLevel == WATERLEVEL_HEAD ) {
		return;
	}

	// no falling damage if touching a nodamage surface
 	noDamage = false;
	for ( int i = 0; i < physicsObj.GetNumContacts(); i++ ) {
		const contactInfo_t &contact = physicsObj.GetContact( i );
		if ( contact.material->GetSurfaceFlags() & SURF_NODAMAGE ) {
 			noDamage = true;
 			break;
		}
	}

	// openQ4: in Instagib only another player can hurt you; the landing still
	// shows, but costs nothing. A pit's trigger_hurt is world damage and still kills.
	if ( gameLocal.isMultiplayer && gameLocal.mpGame.IsInstagib() ) {
		noDamage = true;
	}

	// openQ4: si_fallDamage scales what a landing costs; at 0 it costs nothing.
	const float fallDamageScale = rvMPModifiers::FallDamageScale();
	if ( fallDamageScale <= 0.0f ) {
		noDamage = true;
	}

	//jshepard: no falling damage if falling damage is disabled
	if( pfl.noFallingDamage )	{
		return;
	}

	origin = GetPhysics()->GetOrigin();
	gravityVector = physicsObj.GetGravity();

	// calculate the exact velocity on landing
	dist = ( origin - oldOrigin ) * -gravityNormal;
	vel = oldVelocity * -gravityNormal;
	acc = -gravityVector.Length();

	a = acc / 2.0f;
	b = vel;
	c = -dist;

	den = b * b - 4.0f * a * c;
	if ( den < 0 ) {
		return;
	}
	t = ( -b - idMath::Sqrt( den ) ) / ( 2.0f * a );

	delta = vel + t * acc;
	delta = delta * delta * 0.0001;

	// reduce falling damage if there is standing water
	if ( waterLevel == WATERLEVEL_WAIST ) {
		delta *= 0.25f;
	}
	if ( waterLevel == WATERLEVEL_FEET ) {
		delta *= 0.5f;
	}

	if ( delta < 1.0f ) {
		return;
	}

	// Some bug in the player movement code causes double fall damage on the 2nd frame in certain situations, 
	// so hack around this.  Basically, if the next frame's velocity is going to be great enough to cause damage,
	// don't do the damage this frame. This feels a lot safer than messing with things that could break player 
	// movement in worse ways.
	if ( gameLocal.isMultiplayer ) {
		
		float vel2 = GetPhysics()->GetLinearVelocity() * -gravityNormal;

		a = acc / 2.0f;
		b = vel2;
		c = -dist;

		den = b * b - 4.0f * a * c;
		if ( den < 0 ) {
			return;
		}
		t = ( -b - idMath::Sqrt( den ) ) / ( 2.0f * a );

		float delta2 = vel2 + t * acc;
		delta2 = delta2 * delta2 * 0.0001;
		
		if ( delta2 > softFallDelta ) {
			return;
		}
	}
	

	// ddynerman: moved height delta selection to player def
	if ( delta > fatalFallDelta && fatalFallDelta > 0.0f ) {
		pfl.hardLanding = true;
		landChange = -32;
		landTime = gameLocal.time;
 		if ( !noDamage ) {
 			pain_debounce_time = gameLocal.time + pain_delay + 1;  // ignore pain since we'll play our landing anim
 			Damage( NULL, NULL, idVec3( 0, 0, -1 ), "damage_fatalfall", fallDamageScale, 0 );
 		}
	} else if ( delta > hardFallDelta && hardFallDelta > 0.0f ) {
		pfl.hardLanding = true;
		landChange	= -24;
		landTime	= gameLocal.time;
 		if ( !noDamage ) {
 			pain_debounce_time = gameLocal.time + pain_delay + 1;  // ignore pain since we'll play our landing anim
 			Damage( NULL, NULL, idVec3( 0, 0, -1 ), "damage_hardfall", fallDamageScale, 0 );
 		}
	} else if ( delta > softFallDelta && softFallDelta > 0.0f ) {
		pfl.softLanding = true;
 		landChange	= -16;
 		landTime	= gameLocal.time;
 		if ( !noDamage ) {
 			pain_debounce_time = gameLocal.time + pain_delay + 1;  // ignore pain since we'll play our landing anim
 			Damage( NULL, NULL, idVec3( 0, 0, -1 ), "damage_softfall", fallDamageScale, 0 );
		}
	} else if ( delta > noFallDelta && noFallDelta > 0.0f ) {
		pfl.softLanding = true;
		landChange	= -8;
		landTime	= gameLocal.time;
	}

	// ddynerman: sometimes the actual landing animation is pre-empted by another animation (i.e. sliding, moving forward)
	// so we play the landing sound here instead of relying on the anim
	if( pfl.hardLanding ) {
		StartSound ( "snd_land_hard", SND_CHANNEL_ANY, 0, false, NULL );		
		StartSound ( "snd_land_hard_pain", SND_CHANNEL_ANY, 0, false, NULL );	
	} else if ( pfl.softLanding ) {
		// todo - 2 different landing sounds for variety?
		StartSound ( "snd_land_soft", SND_CHANNEL_ANY, 0, false, NULL );				 
	}

	// openQ4 VR: a fall that dips the view and plays its landing sound above
	// jolts both hands, harder the faster the fall. Landing a jump on level
	// ground (as fast as it took off) stays still, or every hop would buzz.
	const float jumpDelta = 2.0f * gravityVector.Length() * pm_jumpheight.GetFloat() * 0.0001f;
	if ( ( pfl.hardLanding || pfl.softLanding ) && delta > jumpDelta * 1.2f ) {
		const float floor = Max( noFallDelta, jumpDelta * 1.2f );
		const float top = hardFallDelta > floor ? hardFallDelta : floor + 1.0f;
		const float fall = idMath::ClampFloat( 0.0f, 1.0f, ( delta - floor ) / ( top - floor ) );
		VREventPulse( true, true, 0.3f + 0.7f * fall, 80, "landing" );
	}
}

/*
===============
idPlayer::BobCycle
===============
*/
void idPlayer::BobCycle( const idVec3 &pushVelocity ) {
	float		bobmove;
	int			old, deltaTime;
	idVec3		vel, gravityDir, velocity;
	idMat3		viewaxis;
	float		bob;
	float		delta;
	float		speed;
	float		f;


	//
	// calculate speed and cycle to be used for
	// all cyclic walking effects
	//
	velocity = physicsObj.GetLinearVelocity() - pushVelocity;

	if ( noclip ) {
		velocity.Zero ( );
	}
   
	gravityDir = physicsObj.GetGravityNormal();
	vel = velocity - ( velocity * gravityDir ) * gravityDir;
	xyspeed = vel.LengthFast();
	
	if ( !physicsObj.HasGroundContacts() || influenceActive == INFLUENCE_LEVEL2 || ( gameLocal.isMultiplayer && spectating ) ) {
		// airborne
		bobCycle = 0;
		bobFoot = 0;
		bobfracsin = 0;
 	} else if ( ( !usercmd.forwardmove && !usercmd.rightmove ) || ( xyspeed <= MIN_BOB_SPEED ) ) {
 		// start at beginning of cycle again
 		bobCycle = 0;
 		bobFoot = 0;
 		bobfracsin = 0;
	} else {
		if ( physicsObj.IsCrouching() ) {
			bobmove = pm_crouchbob.GetFloat();
			// ducked characters never play footsteps
		} else {
			// vary the bobbing based on the speed of the player
			bobmove = pm_walkbob.GetFloat() * ( 1.0f - bobFrac ) + pm_runbob.GetFloat() * bobFrac;
		}

		// check for footstep / splash sounds
		old = bobCycle;
		bobCycle = (int)( old + bobmove * gameLocal.GetMSec() ) & 255;
		bobFoot = ( bobCycle & 128 ) >> 7;
		bobfracsin = idMath::Fabs( idMath::Sin( ( bobCycle & 127 ) / 127.0 * idMath::PI ) );
	}

	// calculate angles for view bobbing
	viewBobAngles.Zero();

	// no view bob at all in MP while zoomed in
	if( gameLocal.isMultiplayer && IsZoomed() ) {
		bobCycle = 0;
		bobFoot = 0;
		bobfracsin = 0;	
		return;
	}

	viewaxis = viewAngles.ToMat3() * physicsObj.GetGravityAxis();

	// add angles based on velocity
	delta = velocity * viewaxis[0];
	viewBobAngles.pitch += delta * pm_runpitch.GetFloat();
	
	delta = velocity * viewaxis[1];
	viewBobAngles.roll -= delta * pm_runroll.GetFloat();

	// add angles based on bob
	// make sure the bob is visible even at low speeds
	speed = xyspeed > 200 ? xyspeed : 200;

	delta = bobfracsin * pm_bobpitch.GetFloat() * speed;
	if ( physicsObj.IsCrouching() ) {
		delta *= 3;		// crouching
	}
	viewBobAngles.pitch += delta;
	delta = bobfracsin * pm_bobroll.GetFloat() * speed;
	if ( physicsObj.IsCrouching() ) {
		delta *= 3;		// crouching accentuates roll
	}
	if ( bobFoot & 1 ) {
		delta = -delta;
	}
	viewBobAngles.roll += delta;

	// calculate position for view bobbing
	viewBob.Zero();

	if ( physicsObj.HasSteppedUp() ) {

		// check for stepping up before a previous step is completed
		deltaTime = gameLocal.time - stepUpTime;
		if ( deltaTime < STEPUP_TIME ) {
			stepUpDelta = stepUpDelta * ( STEPUP_TIME - deltaTime ) / STEPUP_TIME + physicsObj.GetStepUp();
		} else {
			stepUpDelta = physicsObj.GetStepUp();
		}
		if ( stepUpDelta > 2.0f * pm_stepsize.GetFloat() ) {
			stepUpDelta = 2.0f * pm_stepsize.GetFloat();
		}
		stepUpTime = gameLocal.time;
	}

	idVec3 gravity = physicsObj.GetGravityNormal();

	// if the player stepped up recently
	deltaTime = gameLocal.time - stepUpTime;
	if ( deltaTime < STEPUP_TIME ) {
		viewBob += gravity * ( stepUpDelta * ( STEPUP_TIME - deltaTime ) / STEPUP_TIME );
	}

	// add bob height after any movement smoothing
	bob = bobfracsin * xyspeed * pm_bobup.GetFloat();
	if ( bob > 6 ) {
		bob = 6;
	}
// RAVEN BEGIN
// abahr: added gravity
	viewBob += bob * -gravityDir;
// RAVEN END

	// add fall height
	delta = gameLocal.time - landTime;
	if ( delta < LAND_DEFLECT_TIME ) {
		f = delta / LAND_DEFLECT_TIME;
		viewBob -= gravity * ( landChange * f );
	} else if ( delta < LAND_DEFLECT_TIME + LAND_RETURN_TIME ) {
		delta -= LAND_DEFLECT_TIME;
		f = 1.0 - ( delta / LAND_RETURN_TIME );
		viewBob -= gravity * ( landChange * f );
	}	
}

/*
================
idPlayer::UpdateDeltaViewAngles
================
*/
void idPlayer::UpdateDeltaViewAngles( const idAngles &angles ) {
	// set the delta angle
	idAngles delta;
	for( int i = 0; i < 3; i++ ) {
		delta[ i ] = angles[ i ] - SHORT2ANGLE( usercmd.angles[ i ] );
	}
	// openQ4 VR: a tracked aim's pitch is the controller's (or the head's) own.
	// An offset on it would send every shot off the line the laser draws, and
	// nothing the player does with a hand could take it out again.
	if ( ( usercmd.buttons & BUTTON_VRAIM ) != 0 ) {
		delta.pitch = 0.0f;
		delta.roll = 0.0f;
	}
	SetDeltaViewAngles( delta );
}

/*
================
idPlayer::SetViewAngles
================
*/
void idPlayer::SetViewAngles( const idAngles &angles ) {
	UpdateDeltaViewAngles(angles);
	viewAngles = angles;
	// a new facing: the model takes it at once, wherever the gun points
	vrModelYawValid = false;
	// openQ4 VR: a facing is the head's. The usercmd turns with the weapon hand,
	// so the facing above points the gun where the player was meant to look,
	// wherever the hand happens to hang: a teleporter could leave the player
	// facing a wall with the gun at their side. Turn the tracking space by the
	// angle between hand and head as well, and the head faces there. A client
	// does not own its delta: it turns its body when the server's facing
	// arrives instead (ReadFromSnapshot).
	float handFromHead;
	if ( !gameLocal.isClient && ( usercmd.buttons & BUTTON_VRAIM ) != 0 && GetVRHandFromHead( handFromHead ) ) {
		idAngles delta = deltaViewAngles;
		delta.yaw = idMath::AngleNormalize180( delta.yaw + handFromHead );
		SetDeltaViewAngles( delta );
		viewAngles.yaw = idMath::AngleNormalize180( viewAngles.yaw + handFromHead );
	}
}

/*
================
idPlayer::StartBenchmarkViewSweep

Begins a deterministic, game-time driven yaw pan from the current view.
Automated performance captures use this instead of synthesized mouse input,
so the same sweep is reproduced regardless of host frame rate.
==============
*/
void idPlayer::StartBenchmarkViewSweep( float degrees, int durationMS ) {
	if ( durationMS <= 0 ) {
		StopBenchmarkViewSweep();
		return;
	}

	viewSweepActive			= true;
	viewSweepStartTime		= gameLocal.time;
	viewSweepDurationMS		= durationMS;
	viewSweepDegrees		= degrees;
	viewSweepStartYaw		= viewAngles.yaw;
	viewSweepPitch			= viewAngles.pitch;
}

/*
==============
idPlayer::StopBenchmarkViewSweep
==============
*/
void idPlayer::StopBenchmarkViewSweep( void ) {
	viewSweepActive			= false;
	viewSweepDurationMS		= 0;
}

/*
==============
idPlayer::UpdateBenchmarkViewSweep

Drives the sweep from game time so the pan covers the requested arc at a
constant angular rate.  Returns true while the sweep owns the view angles.
==============
*/
bool idPlayer::UpdateBenchmarkViewSweep( void ) {
	if ( !viewSweepActive ) {
		return false;
	}

	if ( viewSweepDurationMS <= 0 ) {
		StopBenchmarkViewSweep();
		return false;
	}

	const int elapsed = gameLocal.time - viewSweepStartTime;
	float fraction = (float)elapsed / (float)viewSweepDurationMS;
	if ( fraction <= 0.0f ) {
		fraction = 0.0f;
	} else if ( fraction >= 1.0f ) {
		fraction = 1.0f;
		viewSweepActive = false;
		// Report the arc that was actually walked so an automated capture can
		// prove the camera really panned instead of trusting the request.
		gameLocal.Printf( "benchmarkViewSweep: complete, %.1f degrees over %d ms, yaw %.1f -> %.1f\n", 
			viewSweepDegrees, viewSweepDurationMS, idMath::AngleNormalize180( viewSweepStartYaw ),
			idMath::AngleNormalize180( viewSweepStartYaw + viewSweepDegrees ) );
	}

	viewAngles.yaw = idMath::AngleNormalize180( viewSweepStartYaw + ( viewSweepDegrees * fraction ) );
	viewAngles.pitch = viewSweepPitch;
	viewAngles.roll = 0.0f;
	return true;
}

/*
================
idPlayer::GetVRHandFromHead

openQ4 VR: how far the weapon hand's aim is turned from the head's heading,
degrees, for the local player aiming with a tracked hand.
================
*/
bool idPlayer::GetVRHandFromHead( float &handFromHead ) const {
	handFromHead = 0.0f;
	if ( vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this ) {
		return false;
	}
	vrFrameState_t frame;
	vrSystem->GetFrameState( frame );
	const vrPose_t &aim = frame.aim[ frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT ];
	if ( !frame.active || frame.aimMode != VR_AIM_HAND || !frame.head.valid || !aim.valid ) {
		return false;
	}
	handFromHead = idMath::AngleNormalize180( aim.axis[0].ToYaw() - VR_PoseHeading( frame.head ) );
	return true;
}

/*
================
idPlayer::UpdateViewAngles
================
*/
void idPlayer::UpdateViewAngles( void ) {
	// openQ4 VR: a headset's view is where the head is. Holding the view still
	// against a tracked weapon hand would turn the tracked world by however far
	// the hand moved meanwhile, so a frozen view leaves the delta as it is. The
	// server knows a VR client by its usercmd; the server's delta is the one
	// every client takes (ReadFromSnapshot), so it must decide the same way.
	// Single player asks the headset alone, and only its open weapon wheel holds
	// the view (the weapon hand moves the wheel's cursor).
	const bool vrHeadset = vrSystem != NULL && vrSystem->IsActive() && gameLocal.GetLocalPlayer() == this;
	const bool vrTrackedAim = gameLocal.isMultiplayer ? ( ( usercmd.buttons & BUTTON_VRAIM ) != 0 || vrHeadset ) : vrHeadset;
	const bool wheelHoldsView = gameLocal.isMultiplayer ?
		( ( weaponWheelActive || ( usercmd.buttons & ( BUTTON_WEAPONWHEEL | BUTTON_QUICKCHAT ) ) != 0 ) && !spectating && health > 0 ) :
		weaponWheelActive;
	if ( wheelHoldsView && !vrTrackedAim ) {
		UpdateDeltaViewAngles( viewAngles );
		// The gun's turning sway reads this ring by frame number. A held view
		// that skipped it left the slots of the last 64 tics in place, and the
		// raised gun under the wheel shook through that old turning history.
		loggedViewAngles[ gameLocal.framenum & (NUM_LOGGED_VIEW_ANGLES-1) ] = viewAngles;
		return;
	}
	int i;
	idAngles delta;

	const bool arenaFreeLook =
		gameLocal.isMultiplayer && gameLocal.mpGame.ArenaCampaignAllowsFreeLook();
	if ( gameLocal.isMultiplayer && gameLocal.mpGame.ArenaCampaignLocksPlayers() && !arenaFreeLook ) {
		// The Arena entrance and spawn-in freeze facing as well as movement.
		// Keep input deltas current so returning to gameplay cannot snap the view.
		if ( !vrTrackedAim ) {
			UpdateDeltaViewAngles( viewAngles );
		}
		loggedViewAngles[ gameLocal.framenum & (NUM_LOGGED_VIEW_ANGLES-1) ] = viewAngles;
		return;
	}

	if ( !noclip && ( gameLocal.inCinematic || privateCameraView || gameLocal.GetCamera() || influenceActive == INFLUENCE_LEVEL2 ) ) {
		// no view changes at all, but we still want to update the deltas or else when
		// we get out of this mode, our view will snap to a kind of random angle
		if ( !vrTrackedAim ) {
			UpdateDeltaViewAngles( viewAngles );
		}
		loggedViewAngles[ gameLocal.framenum & (NUM_LOGGED_VIEW_ANGLES-1) ] = viewAngles;
		return;
	}

	// if dead - except in the Arena tableau, whose orbit is steered by look input
	// whether or not the player survived the final frag. On a defeat they
	// usually did not, and the death view's fixed angles froze the orbit.
	if ( health <= 0 && !arenaFreeLook ) {
		if ( pm_thirdPersonDeath.GetBool() ) {
			viewAngles.roll = 0.0f;
			viewAngles.pitch = 30.0f;
		} else {
			viewAngles.roll = 40.0f;
			viewAngles.pitch = -15.0f;
		}
		return;
	}

	// openQ4 VR: no pitch offset rides on a tracked aim (UpdateDeltaViewAngles).
	// A spawn, a loaded save, a teleport or a pusher may have left one before
	// this command carried the flag.
	const bool vrAim = ( usercmd.buttons & BUTTON_VRAIM ) != 0;
	if ( vrAim ) {
		deltaViewAngles.pitch = 0.0f;
		deltaViewAngles.roll = 0.0f;
	}
	for ( i = 0; i < 3; i++ ) {
		cmdAngles[i] = SHORT2ANGLE( usercmd.angles[i] );
		if ( influenceActive == INFLUENCE_LEVEL3 ) {
			viewAngles[i] += idMath::ClampFloat( -1.0f, 1.0f, idMath::AngleDelta( idMath::AngleNormalize180( SHORT2ANGLE( usercmd.angles[i]) + deltaViewAngles[i] ) , viewAngles[i] ) );
		} else {
			viewAngles[i] = idMath::AngleNormalize180( SHORT2ANGLE( usercmd.angles[i] ) + deltaViewAngles[i] );
		}
	}
	// centring the view levels a mouse's pitch; a hand's is wherever the hand is
	if ( !vrAim && !centerView.IsDone( gameLocal.time ) ) {
		viewAngles.pitch = centerView.GetCurrentValue( gameLocal.time );
	}

	// clamp the pitch
	if ( noclip ) {
		if ( viewAngles.pitch > 89.0f ) {
			// don't let the player look down more than 89 degrees while noclipping
			viewAngles.pitch = 89.0f;
		} else if ( viewAngles.pitch < -89.0f ) {
			// don't let the player look up more than 89 degrees while noclipping
			viewAngles.pitch = -89.0f;
		}
	} else {
		if ( viewAngles.pitch > pm_maxviewpitch.GetFloat() ) {
			// don't let the player look down enough to see the shadow of his (non-existant) feet
			viewAngles.pitch = pm_maxviewpitch.GetFloat();
		} else if ( viewAngles.pitch < pm_minviewpitch.GetFloat() ) {
			// don't let the player look up more than 89 degrees
			viewAngles.pitch = pm_minviewpitch.GetFloat();
		}
	}

	UpdateBenchmarkViewSweep();

	UpdateDeltaViewAngles( viewAngles );

	// The Arena final tableau lets the player orbit the frozen victor, so look
	// input still integrates above -- but the bodies stay exactly where the match
	// ended. Turning the model here would spin the victor on the spot while the
	// camera circled it.
	// openQ4 VR: under a tracked aim the model holds its heading while the gun
	// points near straight up or down, where the hand's yaw is only its roll
	// (VR_ModelYawFollow); the server and every client turn it alike
	float modelYaw = viewAngles.yaw;
	if ( vrAim && vrModelYawValid ) {
		modelYaw = VR_ModelYawFollow( vrModelYaw, viewAngles.yaw, viewAngles.pitch );
	}
	if ( !arenaFreeLook ) {
		// orient the model towards the direction we're looking
		SetAngles( idAngles( 0, modelYaw, 0 ) );
		vrModelYaw = modelYaw;
		vrModelYawValid = vrAim;
	}

	// save in the log for analyzing weapon angle offsets
	loggedViewAngles[ gameLocal.framenum & (NUM_LOGGED_VIEW_ANGLES-1) ] = viewAngles;
}

// openQ4 BEGIN
/*
==============
GetLiquidPresentationDict

Every liquid sound and effect is keyed off one def so a mod can retarget the whole set without
touching code. A missing def, or a missing key inside it, is not an error - that part of the
presentation is simply silent, which keeps the system working against stock Quake 4 assets.
==============
*/
static const idDict *GetLiquidPresentationDict( void ) {
	return gameLocal.FindEntityDefDict( "liquid_openq4", false );
}

/*
==============
LiquidTypeSuffix

Maps content bits to the name used in the presentation keys, e.g. "fx_splash_lava".
==============
*/
static const char *LiquidTypeSuffix( int waterType ) {
	if ( waterType & CONTENTS_LAVA ) {
		return "lava";
	}
	if ( waterType & CONTENTS_SLIME ) {
		return "slime";
	}
	return "water";
}

/*
==============
idPlayer::PlayLiquidSound

Thin wrappers over the shared liquid presentation, which monsters use as well.
==============
*/
void idPlayer::PlayLiquidSound( const char *key, const s_channelType channel ) {
	gameLocal.PlayLiquidSoundOn( this, key, channel );
}

/*
==============
idPlayer::PlayLiquidEffect
==============
*/
void idPlayer::PlayLiquidEffect( const char *key, const idVec3 &origin ) {
	gameLocal.PlayLiquidEffectAt( key, origin );
}

/*
==============
idPlayer::SpawnLiquidTestVolume

Dev aid. No Quake 4 map contains a liquid volume - nothing in the retail data declares liquid
contents at all - so g_liquidTestVolume drops one around the player as they spawn, which is the
only way to exercise any of this in a stock map. Set it to water, slime or lava; empty disables it.
==============
*/
void idPlayer::SpawnLiquidTestVolume( void ) {
	const char *liquid = g_liquidTestVolume.GetString();
	if ( !liquid || !liquid[0] || gameLocal.isClient ) {
		return;
	}

	const float half = g_liquidTestVolumeSize.GetFloat() * 0.5f;
	const idVec3 origin = GetPhysics()->GetOrigin();

	idDict dict;
	dict.Set( "classname", "func_liquid_openq4" );
	dict.Set( "liquid", liquid );
	dict.Set( "origin", origin.ToString() );
	dict.Set( "mins", idVec3( -half, -half, -half ).ToString() );
	dict.Set( "maxs", idVec3(  half,  half,  half ).ToString() );

	idEntity *volume = NULL;
	if ( gameLocal.SpawnEntityDef( dict, &volume ) && volume ) {
		gameLocal.Printf( "liquid: test volume '%s' %g units spawned at %s\n",
					   liquid, half * 2.0f, origin.ToString() );
	} else {
		gameLocal.Warning( "g_liquidTestVolume: failed to spawn a '%s' volume", liquid );
	}
}

/*
==============
idPlayer::SetLiquidBubbles

A looping bubble trail from the head while the player is under. Quake 2 does this for a submerged
player; Quake 3 dropped it. Bound to the head joint so it follows the swimmer.
==============
*/
void idPlayer::SetLiquidBubbles( bool active, const char *liquid ) {
	const idDict *liquidDict = GetLiquidPresentationDict();
	if ( !liquidDict ) {
		return;
	}

	const idDecl *effect = gameLocal.GetEffect( *liquidDict, va( "fx_bubbles_%s", liquid ) );
	if ( !effect ) {
		return;
	}

	if ( !active ) {
		StopEffect( effect );
		return;
	}

	// not every player model has a head joint; fall back to the body origin rather than binding
	// the trail to an invalid joint
	const jointHandle_t head = animator.GetJointHandle( "head" );
	if ( head != INVALID_JOINT ) {
		PlayEffect( effect, head, vec3_origin, mat3_identity, true, vec3_origin, true );
	} else {
		PlayEffect( effect, GetEyePosition(), GetPhysics()->GetAxis(), true, vec3_origin, true );
	}
}

/*
==============
idPlayer::UpdateLiquid

Quake 3's PM_WaterEvents, plus the sizzle half of P_WorldEffects. Drowning is not here: it lives in
UpdateAir, which owns the air reservoir shared with vacuum areas.
==============
*/
void idPlayer::UpdateLiquid( void ) {
	if ( noclip || spectating ) {
		if ( previousWaterLevel == WATERLEVEL_HEAD ) {
			SetLiquidBubbles( false, LiquidTypeSuffix( previousWaterType ) );
		}
		previousWaterLevel = WATERLEVEL_NONE;
		previousWaterType = 0;
		nextLiquidSurfaceSoundTime = 0;
		return;
	}

	// a client only runs full movement for the player it predicts, so remote players would never
	// appear to enter the water. The server decides the events and broadcasts them instead.
	if ( gameLocal.isClient ) {
		return;
	}

	// idPlayer::SpawnToPoint runs a Think while the map is still spawning, so a player who starts
	// inside a liquid would splash and burn before the level has finished loading - and damaging
	// the player at that point wedges the load. Track the level, emit nothing, and let the first
	// real frame own the events.
	if ( gameLocal.GameState() != GAMESTATE_ACTIVE ) {
		previousWaterLevel = physicsObj.GetWaterLevel();
		previousWaterType = physicsObj.GetWaterType();
		nextLiquidDamageTime = gameLocal.time + g_liquidDamageInterval.GetInteger();
		return;
	}

	const waterLevel_t waterLevel = physicsObj.GetWaterLevel();
	const int waterType = physicsObj.GetWaterType();

	// on the way out the player has already left the volume, so the sound has to be chosen from
	// what they were standing in a moment ago
	const char *enteredLiquid = LiquidTypeSuffix( waterType );
	const char *leftLiquid = LiquidTypeSuffix( previousWaterType );

	// the splash belongs at the surface the player crossed, not at their feet
	const idBounds &bounds = GetPhysics()->GetBounds();
	idVec3 splashOrigin = GetPhysics()->GetOrigin();
	splashOrigin.z += ( bounds[1].z - bounds[0].z ) * 0.5f;

	static const int LIQUID_SURFACE_SOUND_DEBOUNCE_MSEC = 600;
	if ( previousWaterLevel == WATERLEVEL_NONE && waterLevel != WATERLEVEL_NONE ) {
		if ( gameLocal.time >= nextLiquidSurfaceSoundTime ) {
			PlayLiquidSound( va( "snd_enter_%s", enteredLiquid ), SND_CHANNEL_BODY );
			nextLiquidSurfaceSoundTime = gameLocal.time + LIQUID_SURFACE_SOUND_DEBOUNCE_MSEC;
		}
		PlayLiquidEffect( va( "fx_splash_%s", enteredLiquid ), splashOrigin );
	} else if ( previousWaterLevel != WATERLEVEL_NONE && waterLevel == WATERLEVEL_NONE ) {
		if ( gameLocal.time >= nextLiquidSurfaceSoundTime ) {
			PlayLiquidSound( va( "snd_leave_%s", leftLiquid ), SND_CHANNEL_BODY );
			nextLiquidSurfaceSoundTime = gameLocal.time + LIQUID_SURFACE_SOUND_DEBOUNCE_MSEC;
		}
		PlayLiquidEffect( va( "fx_splash_%s", leftLiquid ), splashOrigin );
	}

	if ( previousWaterLevel != WATERLEVEL_HEAD && waterLevel == WATERLEVEL_HEAD ) {
		PlayLiquidSound( va( "snd_under_%s", enteredLiquid ), SND_CHANNEL_BODY );
		SetLiquidBubbles( true, enteredLiquid );
	} else if ( previousWaterLevel == WATERLEVEL_HEAD && waterLevel != WATERLEVEL_HEAD ) {
		PlayLiquidSound( va( "snd_clear_%s", leftLiquid ), SND_CHANNEL_BODY );
		SetLiquidBubbles( false, leftLiquid );
	}

	if ( g_debugLiquid.GetBool() && ( waterLevel != previousWaterLevel || waterType != previousWaterType ) ) {
		gameLocal.Printf( "liquid: level %d -> %d, type 0x%x (%s), air %d/%d\n",
					   (int)previousWaterLevel, (int)waterLevel, waterType,
					   gameLocal.LiquidTypeName( waterType ), airTics, pm_airTics.GetInteger() );
	}

	previousWaterLevel = waterLevel;
	previousWaterType = waterType;

	// lava and slime burn at any depth, scaled by how much of the player is submerged, exactly as
	// Quake 3's "30 * waterlevel" and "10 * waterlevel" do
	if ( waterLevel == WATERLEVEL_NONE || health <= 0 ) {
		return;
	}
	if ( !( waterType & ( CONTENTS_LAVA | CONTENTS_SLIME ) ) ) {
		return;
	}
	if ( gameLocal.time < nextLiquidDamageTime ) {
		return;
	}
	nextLiquidDamageTime = gameLocal.time + g_liquidDamageInterval.GetInteger();

	if ( g_debugLiquid.GetBool() ) {
		gameLocal.Printf( "liquid: burn tick in %s at level %d, health %d\n",
					   gameLocal.LiquidTypeName( waterType ), (int)waterLevel, health );
	}

	if ( waterType & CONTENTS_LAVA ) {
		Damage( NULL, NULL, vec3_origin, "damage_openq4_lava", (float)waterLevel, INVALID_JOINT );
	}
	if ( waterType & CONTENTS_SLIME ) {
		Damage( NULL, NULL, vec3_origin, "damage_openq4_slime", (float)waterLevel, INVALID_JOINT );
	}
}
// openQ4 END

/*
==============
idPlayer::UpdateAir
==============
*/
void idPlayer::UpdateAir( void ) {

	if ( health <= 0 ) {
		return;
	}

	// see if the player is connected to the info_vacuum
	bool	newAirless = false;

	if ( gameLocal.vacuumAreaNum != -1 ) {
		int	num = GetNumPVSAreas();
		if ( num > 0 ) {
			int		areaNum;

			// if the player box spans multiple areas, get the area from the origin point instead,
			// otherwise a rotating player box may poke into an outside area
			if ( num == 1 ) {
				const int	*pvsAreas = GetPVSAreas();
				areaNum = pvsAreas[0];
			} else {
				areaNum = gameRenderWorld->PointInArea( this->GetPhysics()->GetOrigin() );
			}
			newAirless = gameRenderWorld->AreasAreConnected( gameLocal.vacuumAreaNum, areaNum, PS_BLOCK_AIR );
		}
	}

// openQ4 BEGIN
	// A submerged head is just another way to be out of air, so drowning reuses the vacuum air
	// reservoir along with its HUD readout and its sounds. Underwater the reservoir drains faster,
	// so a full bar is pm_waterAir frames of swimming but still pm_air frames of vacuum.
	const bool drowning = ( physicsObj.GetWaterLevel() == WATERLEVEL_HEAD ) && !noclip && !spectating;
	int airDrain = 1;

	if ( drowning ) {
		// Drain the whole reservoir over pm_waterAir frames. A plain division truncates - with the
		// stock 1800 and 720 it gives 2 instead of 2.5, and twelve seconds of air becomes fifteen -
		// so spread the remainder across frames the way Bresenham spreads a line, which needs no
		// saved carry.
		const int waterAir = pm_waterAirTics.GetInteger() > 0 ? pm_waterAirTics.GetInteger() : 1;
		const int fullAir = pm_airTics.GetInteger() > 0 ? pm_airTics.GetInteger() : 1;
		const int remainder = fullAir % waterAir;

		airDrain = fullAir / waterAir;
		if ( remainder && ( ( gameLocal.framenum * remainder ) % waterAir ) < remainder ) {
			airDrain++;
		}
		if ( airDrain < 1 ) {
			airDrain = 1;
		}
		newAirless = true;
	}

	if ( g_debugLiquid.GetBool() && drowning && ( gameLocal.framenum % 60 ) == 0 ) {
		gameLocal.Printf( "liquid: submerged, air %d/%d draining %d per frame, health %d, speed %.1f\n",
					   airTics, pm_airTics.GetInteger(), airDrain, health,
					   GetPhysics()->GetLinearVelocity().Length() );
	}
// openQ4 END

	if ( newAirless ) {
		if ( !airless ) {
 			StartSound( "snd_decompress", SND_CHANNEL_ANY, SSF_GLOBAL, false, NULL );
 			StartSound( "snd_noAir", SND_CHANNEL_BODY2, 0, false, NULL );
			if ( hud ) {
				hud->HandleNamedEvent( "noAir" );
			}
		}
		airTics -= airDrain;
		if ( airTics < 0 ) {
			airTics = 0;
// openQ4 BEGIN
			// Drowning has its own damage def and Quake 3's rising ramp: it starts at the def's
			// own damage and climbs by that much each second until it reaches g_drownDamageMax.
			if ( drowning ) {
				if ( !gameLocal.isClient && gameLocal.time > lastAirDamage + 1000 ) {
					const idDict *drownDef = gameLocal.FindEntityDefDict( "damage_openq4_drown", false );
					const float baseDamage = drownDef ? drownDef->GetFloat( "damage", "2" ) : 2.0f;
					float wantedDamage = baseDamage * drownDamage;
					if ( wantedDamage > g_drownDamageMax.GetFloat() ) {
						wantedDamage = g_drownDamageMax.GetFloat();
					}

					if ( g_debugLiquid.GetBool() ) {
						gameLocal.Printf( "liquid: drowning for %g, health %d\n", wantedDamage, health );
					}

					PlayLiquidSound( "snd_drown", SND_CHANNEL_VOICE );
					Damage( NULL, NULL, vec3_origin, "damage_openq4_drown",
							baseDamage > 0.0f ? wantedDamage / baseDamage : 1.0f, 0 );

					drownDamage++;
					lastAirDamage = gameLocal.time;
				}
			} else {
// openQ4 END
			// check for damage
			const idDict *damageDef = gameLocal.FindEntityDefDict( "damage_noair", false );
			int dmgTiming = 1000 * ((damageDef) ? damageDef->GetFloat( "delay", "3.0" ) : 3.0f );
			if ( gameLocal.time > lastAirDamage + dmgTiming ) {
				Damage( NULL, NULL, vec3_origin, "damage_noair", 1.0f, 0 );
				lastAirDamage = gameLocal.time;
			}
// openQ4 BEGIN
			}
// openQ4 END
		}

	} else {
		if ( airless ) {
 			StartSound( "snd_recompress", SND_CHANNEL_ANY, SSF_GLOBAL, false, NULL );
 			StopSound( SND_CHANNEL_BODY2, false );
			if ( hud ) {
				hud->HandleNamedEvent( "Air" );
			}
		}
		airTics+=2;	// regain twice as fast as lose
		if ( airTics > pm_airTics.GetInteger() ) {
			airTics = pm_airTics.GetInteger();
		}
// openQ4 BEGIN
		// surfacing resets the drowning ramp
		drownDamage = 1;
// openQ4 END
	}

	airless = newAirless;
	if ( gameLocal.isServer && gameLocal.isNewFrame &&
		airPublishClock.Admit( gameLocal.time, MPAirPercent( airTics, pm_airTics.GetInteger() ) ) ) {
		byte bytes[32];
		idBitMsg message;
		message.Init( bytes, sizeof( bytes ) );
		WriteAirReadoutMessage( message, false );
		gameLocal.SendUnreliableMessage( message, -1 );
	}

	if ( hud ) {
		hud->SetStateInt( "player_air", GetAirReadoutPercent() );
	}
}

int idPlayer::GetAirReadoutPercent( void ) const {
	return gameLocal.isClient && airReadout.percent >= 0 ? airReadout.percent :
		MPAirPercent( airTics, pm_airTics.GetInteger() );
}

// Use the existing length-delimited entity-event envelope. This optional HUD
// state changes no snapshot layout, demo format or gameplay air reservoir.
void idPlayer::WriteAirReadoutMessage( idBitMsg &msg, bool reliable ) const {
	msg.BeginWriting();
	if ( reliable ) {
		msg.WriteByte( GAME_RELIABLE_MESSAGE_EVENT );
	} else {
		msg.WriteByte( GAME_UNRELIABLE_MESSAGE_EVENT );
	}
	msg.WriteBits( gameLocal.GetSpawnId( this ), 32 );
	msg.WriteByte( EVENT_AIR_READOUT );
	if ( reliable ) {
		msg.WriteLong( gameLocal.time );
		msg.WriteBits( 5, idMath::BitsForInteger( MAX_EVENT_PARAM_SIZE ) );
	}
	msg.WriteLong( gameLocal.time );
	msg.WriteByte( MPAirPercent( airTics, pm_airTics.GetInteger() ) );
}

// RAVEN BEGIN
// abahr
/*
==============
idPlayer::UpdateGravity
==============
*/
void idPlayer::UpdateGravity( void ) {
	idVec3 grav = gameLocal.GetCurrentGravity( this );
	if ( gameLocal.isMultiplayer ) {
		grav *= gameLocal.mpGame.HordePlayerGravityScale();
	}
	GetPhysics()->SetGravity( grav );
}
// RAVEN END

/*
==============
idPlayer::ToggleObjectives
==============
*/
void idPlayer::ToggleObjectives ( void ) {
// RAVEN BEGIN
// mekberg: allow disabling of objectives.
	if ( objectiveSystem == NULL || !objectivesEnabled ) {
		return;
	}
// RAVEN END

	if ( !objectiveSystemOpen ) {
		int j, c = inventory.items.Num();
		objectiveSystem->SetStateInt( "inv_count", c );
		for ( j = 0; j < c; j++ ) {
			idDict *item = inventory.items[j];
			if ( !item->GetBool( "inv_pda" ) ) {
				const char *iname = item->GetString( "inv_name" );
				iname = common->GetLocalizedString( iname );

				const char *iicon = item->GetString( "inv_icon" );
				const char *itext = item->GetString( "inv_text" );
				objectiveSystem->SetStateString( va( "inv_name_%i", j ), iname );
				objectiveSystem->SetStateString( va( "inv_icon_%i", j ), iicon );
				objectiveSystem->SetStateString( va( "inv_text_%i", j ), itext );
				const idKeyValue *kv = item->MatchPrefix( "inv_id", NULL );
				if ( kv ) {
					objectiveSystem->SetStateString( va( "inv_id_%i", j ), kv->GetValue() );
				}
			}
		}

		for ( j = 0; j < MAX_WEAPONS; j++ ) {
			const char *weapnum = va( "def_weapon%d", j );
			int weapstate = 0;
			if ( inventory.weapons & ( 1 << j ) ) {
				const char *weap = spawnArgs.GetString( weapnum );
				if ( weap && *weap ) {
					weapstate++;
				}
			}
			objectiveSystem->SetStateInt( weapnum, weapstate );
		}

		UpdateObjectiveInfo();
		objectiveSystem->Activate( true, gameLocal.time );
		objectiveSystem->HandleNamedEvent( "wristcommShow" );
	} else {
		objectiveSystem->Activate( false, gameLocal.time );
		objectiveSystem->HandleNamedEvent( "wristcommHide" );
	}
	objectiveSystemOpen ^= 1;
}

/*
==============
idPlayer::ToggleScoreboard
==============
*/
void idPlayer::ToggleScoreboard( void ) {
	scoreBoardOpen ^= 1;
}

/*
==============
idPlayer::Spectate
==============
*/
void idPlayer::Spectate( bool spectate, bool force ) {
 	idBitMsg	msg;
 	byte		msgBuf[MAX_EVENT_PARAM_SIZE];
 
 	// track invisible player bug
 	// all hiding and showing should be performed through Spectate calls
 	// except for the private camera view, which is used for teleports
	// ok for players in other instances to be hidden
	assert( force || ( teleportEntity.GetEntity() != NULL ) || ( IsHidden() || !spectating ) || ( IsHidden() && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() != instance ) );

	if ( spectating == spectate && !force ) {
		return;
	}

	bool inOtherInstance = gameLocal.isClient && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() != instance;

	spectating = spectate;

	// don't do any smoothing with this snapshot
	predictedFrame = gameLocal.framenum;
	remotePredictedTics = 0;
 
 	if ( gameLocal.isServer ) {
 		msg.Init( msgBuf, sizeof( msgBuf ) );
 		msg.WriteBits( spectating, 1 );
 		ServerSendEvent( EVENT_SPECTATE, &msg, false, -1 );
 	}
 
	// on the client, we'll get spectate messages about clients in other instances - always assume they are spectating
	if ( spectating || inOtherInstance ) {
		// join the spectators
		delete clientHead;
		clientHead = NULL;

		ClearPowerUps();
		spectator = this->entityNumber;
		const unsigned int latchSnapshotSequence = lastSnapshotSequence;
		Init();
		// openQ4: as on a respawn (ReadFromSnapshot), Init() must not start the snapshot
		// sequence over: the next snapshot would read as a state hitch, and its change of
		// weapon would leave a catch-up request standing until the player joins again,
		// which then caught the weapon for that life straight up to ready.
		lastSnapshotSequence = latchSnapshotSequence;
		weaponCatchup = false;
		StopRagdoll();
		SetPhysics( &physicsObj );
		common->DPrintf( "idPlayer::Spectate() - Disabling clip for %d '%s' - spectate: %d force: %d\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "?", spectate, force );
		physicsObj.DisableClip();
		Hide();
		Event_DisableWeapon();

		// remove the weapon
		delete weapon;
		weapon = NULL;
		if ( !gameLocal.isClient ) {
			delete weaponViewModel;
			weaponViewModel = NULL;
			delete weaponWorldModel;
			weaponWorldModel = NULL;
		}
	} else {
		// put everything back together again
		UpdateModelSetup( true );
		currentWeapon = -1;	// to make sure the def will be loaded if necessary
		Show();
		Event_EnableWeapon();
	}

	SetClipModel( inOtherInstance );

	if ( inOtherInstance ) {
		// Normally idPlayer::Move() gets called to set the contents to 0, but we don't call
		// move on players not in our snap, so we need to set it manually here.
		physicsObj.SetContents( 0 );
		physicsObj.SetMovementType( PM_SPECTATOR );
		physicsObj.SetClipMask( MASK_DEADSOLID );
	}
}

/*
==============
idPlayer::SetClipModel
==============
*/
void idPlayer::SetClipModel( bool forceSpectatorBBox ) {
	idBounds bounds;

	common->DPrintf( "idPlayer::SetClipModel() - Called on %d '%s' forceSpectatorBBox = %d spectate = %d instance = %d local instance = %d\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "", forceSpectatorBBox, spectating, instance, gameLocal.GetLocalPlayer() ? gameLocal.GetLocalPlayer()->GetInstance() : -1 );
	if ( spectating || forceSpectatorBBox ) {
 		bounds = idBounds( vec3_origin ).Expand( pm_spectatebbox.GetFloat() * 0.5f );
	} else {
		bounds[0].Set( -pm_bboxwidth.GetFloat() * 0.5f, -pm_bboxwidth.GetFloat() * 0.5f, 0 );
		bounds[1].Set( pm_bboxwidth.GetFloat() * 0.5f, pm_bboxwidth.GetFloat() * 0.5f, pm_normalheight.GetFloat() );
	}
	// the origin of the clip model needs to be set before calling SetClipModel
	// otherwise our physics object's current origin value gets reset to 0
	idClipModel *newClip;
// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
	RV_PUSH_HEAP_MEM_AUTO(p0,this);
// RAVEN END

	if ( gameLocal.isMultiplayer ) {
		// < 0: don't use alternate alignment, > 0: use alternate alignment (faces aligned with axes for even-sided cylinders)
		// 0: use AABB; 1: use 8-sided cylinder; 3+: use custom number of sides for cylinder
		int sides = pm_usecylinder.GetInteger();
		bool alt_align = (sides > 0);
		sides = idMath::Abs( sides );

		if ( sides >= 1 ) {
			if ( sides < 3 ) {
				sides = 8;
			}
			idTraceModel trm( bounds, sides, alt_align );
	//		trm.findWalkSurfaces = true;
			newClip = new idClipModel( trm, NULL );
		} else {
			idTraceModel trm( bounds );
	//		trm.findWalkSurfaces = true;
			newClip	= new idClipModel( trm, NULL );
		}
	} else if ( pm_usecylinder.GetBool() ) {
		newClip = new idClipModel( idTraceModel( bounds, 8 ), declManager->FindMaterial( "textures/flesh_boundingbox" ) );
	} else {
		newClip = new idClipModel( idTraceModel( bounds ), declManager->FindMaterial( "textures/flesh_boundingbox" ) );
	}

	newClip->Translate( physicsObj.PlayerGetOrigin() );
	physicsObj.SetClipModel( newClip, 1.0f );
}

/*
==============
idPlayer::EnterVehicle
==============
*/
bool idPlayer::EnterVehicle( idEntity* vehicle ) {
	// openQ4 VR: the seat keeps its own facing, since binding to the vehicle
	// rewrites deltaViewAngles from the bind joint, which a seat never uses
	const float facing = deltaViewAngles.yaw;
	if ( !idActor::EnterVehicle ( vehicle ) ) {
		return false;
	}
	if ( !gameLocal.isMultiplayer ) {
		vrVehicleDeltaYaw = facing;
		vrVehicleYawValid = false;
		vrVehicleSeatPending = false;
		const rvVehicle *entered = vehicleController.GetVehicle();
		const rvVehiclePosition *seat = entered != NULL ? entered->GetPosition( vehicleController.GetPosition() ) : NULL;
		vrFrameState_t vrFrame;
		float vrTrackingYaw;
		if ( seat != NULL && GetVRView( vrFrame, vrTrackingYaw ) ) {
			FaceVRVehicleSeat( entered, seat, vrFrame );
			if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
				gameLocal.Printf( "VR vehicle %s: %s\n", entered->GetClassname(),
					seat->TurretAlignsVehicle() ? "steers after its turret, the view stays put" : "its turns carry the view" );
			}
		}
	}
	
// RAVEN BEGIN
// jshepard: safety first
	if( weapon)	{
	  	weapon->Hide();
	}

// abahr:
	//HideCrosshair();
// RAVEN END
  	
  	return true;
}

/*
==============
idPlayer::ExitVehicle
==============
*/
bool idPlayer::ExitVehicle ( bool force ) {
	if ( !idActor::ExitVehicle ( force ) ) {
		return false;
	}
	vrVehicleYawValid = false;
	vrVehicleSeatPending = false;
	
	SetViewAngles( viewAxis[0].ToAngles() );
	if ( !gameLocal.isMultiplayer ) {
		// openQ4 VR: stepping out keeps the world where the seat had it, rather
		// than turning it to the exit's facing
		if ( vrSystem != NULL && vrSystem->IsActive() && gameLocal.GetLocalPlayer() == this ) {
			deltaViewAngles.yaw = vrVehicleDeltaYaw;
			viewAngles.yaw = idMath::AngleNormalize180( SHORT2ANGLE( usercmd.angles[ YAW ] ) + vrVehicleDeltaYaw );
		}
	}

// RAVEN BEGIN
// jshepard: had this crash on me more than once :(
	if(weapon)	{
		weapon->Show();
	}
// abahr: Would like to call something more specific
	ShowCrosshair();
// RAVEN END
	
	return true;
}


// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus

/*
==============
GetItemCost

The item's price under the server's buying rules (mp/Buying.cpp).
==============
*/
int idPlayer::GetItemCost( const char* itemName ) {
	return gameLocal.mpGame.mpBuyingManager.GetItemPrice( itemName );
}

/*
==============
GetItemBuyImpulse

A buy travels from client to server as the item's impulse (buyCatalog).
==============
*/
int GetItemBuyImpulse( const char* itemName )
{
	const buyCatalogItem_t *entry = MP_FindBuyCatalogItem( itemName );
	return entry != NULL ? entry->impulse : 0;
}

/*
==============
GetBuyItemForImpulse
==============
*/
static const char* GetBuyItemForImpulse( int impulse )
{
	const buyCatalogItem_t *entry = MP_FindBuyCatalogItemForImpulse( impulse );
	return entry != NULL ? entry->item : NULL;
}


bool idPlayer::CanBuyItem( const char* itemName )
{
	itemBuyStatus_t buyStatus = ItemBuyStatus( itemName );
	return( buyStatus == IBS_CAN_BUY );
}


/*
================
Player_ClassicArmorPurchaseAddsArmor

openQ4: under the Classic ruleset an armour item is a tier (inv_armor_tier), and
one that adds nothing to what the player wears is not picked up. A purchase
was charged all the same: 100 combat armour bought combat armour for nothing.
Always true outside Classic.
================
*/
static bool Player_ClassicArmorPurchaseAddsArmor( const idPlayer *player, const char *itemName ) {
	if ( !gameLocal.IsClassicRuleset() ) {
		return true;
	}
	const idDict *itemDict = gameLocal.FindEntityDefDict( itemName, false );
	const char *tier = itemDict != NULL ? itemDict->GetString( "inv_armor_tier", "" ) : "";
	if ( tier[ 0 ] == '\0' ) {
		return true;
	}
	int newTier;
	int newArmor;
	return rvClassicRules::ArmorAfterPickup( player->inventory.armorTier, player->inventory.armor, tier, newTier, newArmor );
}

itemBuyStatus_t idPlayer::ItemBuyStatus( const char* itemName )
{
	idStr itemNameStr = itemName;

	// only what the server's buying rules sell and the content defines
	if ( !gameLocal.mpGame.mpBuyingManager.IsItemSold( itemName ) )
	{
		return IBS_NOT_ALLOWED;
	}

	if( !idStr::Cmpn( itemName, "wpmod_", 6 ) )
	{
		// a weapon mod only for a weapon the player carries, and only once
		const idDict* modDict = gameLocal.FindEntityDefDict( itemName, false );
		const char* weaponClass = modDict ? modDict->GetString( "weapon" ) : "";
		const idDict* weaponDict = gameLocal.FindEntityDefDict( weaponClass, false );
		const int weaponIndex = weaponDict ? SlotForWeapon( weaponClass ) : -1;
		if ( weaponIndex < 0 || weaponIndex >= MAX_WEAPONS || !( inventory.weapons & ( 1 << weaponIndex ) ) )
			return IBS_NOT_ALLOWED;

		for ( int m = 0; m < MAX_WEAPONMODS; m++ ) {
			if ( !idStr::Icmp( weaponDict->GetString( va( "def_mod%d", m + 1 ) ), itemName ) ) {
				if ( inventory.weaponMods[ weaponIndex ] & ( 1 << m ) )
					return IBS_ALREADY_HAVE;
				break;
			}
		}
	}
	else if( itemNameStr == "item_armor_small" )
	{
		if( !Player_ClassicArmorPurchaseAddsArmor( this, itemName ) )
			return IBS_ALREADY_HAVE;

		if( !gameLocal.IsClassicRuleset() && inventory.armor >= 190 )
			return IBS_ALREADY_HAVE;

		if( inventory.carryOverWeapons & CARRYOVER_FLAG_ARMOR_LIGHT )
			return IBS_ALREADY_HAVE;

		if( PowerUpActive( POWERUP_SCOUT ) )
			return IBS_NOT_ALLOWED;
	}
	else if( itemNameStr == "item_armor_large" )
	{
		if( !Player_ClassicArmorPurchaseAddsArmor( this, itemName ) )
			return IBS_ALREADY_HAVE;

		if( !gameLocal.IsClassicRuleset() && inventory.armor >= 190 )
			return IBS_ALREADY_HAVE;

		if( inventory.carryOverWeapons & CARRYOVER_FLAG_ARMOR_HEAVY )
			return IBS_ALREADY_HAVE;

		if( PowerUpActive( POWERUP_SCOUT ) )
			return IBS_NOT_ALLOWED;
	}
	else if( itemNameStr == "ammorefill" )
	{
		if( inventory.carryOverWeapons & CARRYOVER_FLAG_AMMO )
			return IBS_ALREADY_HAVE;

		// If we are full of ammo for all weapons, you can't buy the ammo refill anymore.
		bool fullAmmo = true;
		for ( int i = 0 ; i < MAX_AMMOTYPES; i++ )
		{
			if ( inventory.ammo[i] != inventory.MaxAmmoForAmmoClass( this, rvWeapon::GetAmmoNameForIndex(i) ) )
				fullAmmo = false;
		}
		if ( fullAmmo )
			return IBS_NOT_ALLOWED;
	}

	if ( gameLocal.gameType == GAME_DM || gameLocal.gameType == GAME_TOURNEY || gameLocal.gameType == GAME_ARENA_CTF || gameLocal.gameType == GAME_1F_CTF || gameLocal.gameType == GAME_ARENA_1F_CTF ) {
		if ( itemNameStr == "ammo_regen" )
			return IBS_NOT_ALLOWED;
		if ( itemNameStr == "health_regen" )
			return IBS_NOT_ALLOWED;
		if ( itemNameStr == "damage_boost" )
			return IBS_NOT_ALLOWED;
		if ( itemNameStr == "fc_armor_regen" )
			return IBS_NOT_ALLOWED;
	}
	// openQ4: FC Armor Regen works on a flag carrier; Team DM and DeadZone have
	// no flag, so it bought nothing there.
	if ( itemNameStr == "fc_armor_regen" && gameLocal.gameType != GAME_CTF )
		return IBS_NOT_ALLOWED;

	if ( CanSelectWeapon(itemName) != -1 )
		return IBS_ALREADY_HAVE;

	int cost = GetItemCost(itemName);
	if ( cost > (int)buyMenuCash )
	{
		return IBS_CANNOT_AFFORD;
	}

	return IBS_CAN_BUY;
}

/*
==============
idPlayer::UpdateTeamPowerups
==============
*/
void idPlayer::UpdateTeamPowerups( bool isBuying ) {
	for ( int i=0; i<MAX_TEAM_POWERUPS; i++ )
	{
		// If the powerup needs updating...
		if ( gameLocal.mpGame.teamPowerups[team][i].powerup != 0 && gameLocal.mpGame.teamPowerups[team][i].update )
		{
			int powerup = gameLocal.mpGame.teamPowerups[team][i].powerup;
			int time = gameLocal.mpGame.teamPowerups[team][i].time;

			// Go through all the clients and update the status of this powerup.
			for( int j = 0; j < gameLocal.numClients; j++ ) {
				idEntity* ent = gameLocal.entities[ j ];

				if ( !ent )
					continue;

				if ( !ent->IsType( idPlayer::Type ) )
					continue;

				idPlayer* player = static_cast< idPlayer * >( ent );

				// Not my teammate
				if ( player->team != team )
					continue;
			
				// when a teammate respawns while a powerup is active, we don't want to go through other players which already have the powerup
				// otherwise they'll get multiple VO announces
				// ignore this when setting up powerups after a buying impulse, it only means someone is buying before expiration
				if ( !isBuying && ( ( player->inventory.powerups & ( 1 << powerup ) ) != 0 ) ) {
					continue;
				}

				player->GivePowerUp( powerup, time, true );
			}

			gameLocal.mpGame.teamPowerups[team][i].update = false;
		}
	}
}


/*
==============
idPlayer::AttemptToBuyTeamPowerup
==============
*/
bool idPlayer::AttemptToBuyTeamPowerup( const char* itemName )
{
	idStr itemNameStr = itemName;

	if ( itemNameStr == "ammo_regen" ) {
		gameLocal.mpGame.AddTeamPowerup(POWERUP_AMMOREGEN, SEC2MS(30), team);
		UpdateTeamPowerups( true );
		return true;
	}
	else if ( itemNameStr == "health_regen" ) {
		gameLocal.mpGame.AddTeamPowerup(POWERUP_REGENERATION, SEC2MS(30), team);
		UpdateTeamPowerups( true );
		return true;
	}
	else if ( itemNameStr == "damage_boost" ) {
		gameLocal.mpGame.AddTeamPowerup(POWERUP_TEAM_DAMAGE_MOD, SEC2MS(30), team);
		UpdateTeamPowerups( true );
		return true;
	}
	else if ( itemNameStr == "fc_armor_regen" ) {
		gameLocal.mpGame.AddTeamPowerup(POWERUP_FC_ARMOR_REGEN, SEC2MS(30), team);
		UpdateTeamPowerups( true );
		return true;
	}

	return false;
}

/*
==============
idPlayer::AttemptToBuyItem
==============
*/
bool idPlayer::AttemptToBuyItem( const char* itemName )
{
	assert( !IsFakeClient() );

	if ( gameLocal.isClient ) {
		return false;
	}

	if( !itemName ) {
		return false;
	}

	// openQ4: the authoritative gate.  Clients test CanBuy before sending the
	// buy impulse, but the server never did, so a raw impulse bought armour or
	// weapons in modes and at moments where buying is off.
	if ( !CanBuy() ) {
		return false;
	}

	int itemCost = GetItemCost( itemName );

	/// Check if the player is allowed to buy this item
	if( !CanBuyItem( itemName ) )
	{
		return false;
	}

	const char* playerName = GetUserInfo()->GetString( "ui_name" );
	common->DPrintf( "Player %s about to buy item %s; player has %d (%g) credits, cost is %d\n", playerName, itemName, (int)buyMenuCash, buyMenuCash, itemCost );

	buyMenuCash -= (float)itemCost;

	common->DPrintf( "Player %s just bought item %s; player now has %d (%g) credits, cost was %d\n", playerName, itemName, (int)buyMenuCash, buyMenuCash, itemCost );


	// Team-based effects
	idStr itemNameStr = itemName;

	if ( itemNameStr == "ammo_regen" || itemNameStr == "health_regen" || itemNameStr == "damage_boost" || itemNameStr == "fc_armor_regen" ) {
		const bool bought = AttemptToBuyTeamPowerup(itemName);
		// openQ4: the credits changed here too; a listen server's own menu
		// otherwise kept the old balance until something else redrew it
		gameLocal.mpGame.RedrawLocalBuyMenu();
		return bought;
	}

	GiveStuffToPlayer( this, itemName, NULL );
	gameLocal.mpGame.RedrawLocalBuyMenu();
	return true;
}

bool idPlayer::CanBuy( void ) {
	bool ret = gameLocal.mpGame.IsBuyingAllowedRightNow();
	if ( !ret ) {
		return false;
	}
	return !spectating;
}


void idPlayer::GenerateImpulseForBuyAttempt( const char* itemName ) {
	if ( !CanBuy() )
		return;

	int itemBuyImpulse = GetItemBuyImpulse( itemName );
	if ( itemBuyImpulse == 0 ) {
		// not an item the buy menu sells; impulse 0 would select weapon 0
		return;
	}
	if ( gameLocal.isClient ) {
		// openQ4: a buy comes from a bind or a menu button, between frames, and is
		// made once. PerformImpulse sends through ClientSendEvent, which drops an
		// event whenever the last prediction pass was a re-run, so the purchase
		// was lost at random with nothing said. Nothing else in PerformImpulse
		// acts on a buy impulse on a client: the server does the buying.
		idBitMsg	msg;
		byte		msgBuf[MAX_EVENT_PARAM_SIZE];
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.BeginWriting();
		msg.WriteBits( itemBuyImpulse, IMPULSE_NUMBER_OF_BITS );
		ClientSendRequestEvent( EVENT_IMPULSE, &msg );
		return;
	}
	PerformImpulse( itemBuyImpulse );
}
// RITUAL END


/*
==============
idPlayer::PerformImpulse
==============
*/
void idPlayer::PerformImpulse( int impulse ) {

	// openQ4: the weapon controls choose on an open weapon wheel, and nothing
	// goes to the server until its release equips the choice.
	if ( HandleWeaponWheelImpulse( impulse ) ) {
		return;
	}

	if ( gameLocal.isClient ) {
		idBitMsg	msg;
		byte		msgBuf[MAX_EVENT_PARAM_SIZE];

 		assert( IsLocalClient() );
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.BeginWriting();
		msg.WriteBits( impulse, IMPULSE_NUMBER_OF_BITS );
		ClientSendEvent( EVENT_IMPULSE, &msg );
	}

	if ( impulse >= IMPULSE_0 && impulse <= IMPULSE_12 ) {
		const bool refused = WeaponKeyRefused( impulse );
		SelectWeapon( impulse, false );
		if ( refused ) {
			RefuseWeaponSelection( impulse );
		}
		return;
	}

	switch( impulse ) {
		case IMPULSE_13: {
			Reload();
			break;
		}
		case IMPULSE_14: {
			if ( ScrollObjectives( 1 ) ) {
				break;
			}
			{
				const int asked = idealWeapon;
				NextWeapon();
				if ( idealWeapon == asked && ( !gameLocal.isClient || net_clientPredictWeaponSwitch.GetBool() ) ) {
					RefuseWeaponSelection( -1 );
				}
			}
			if( gameLocal.isServer && spectating && gameLocal.gameType == GAME_TOURNEY ) {	
				((rvTourneyGameState*)gameLocal.mpGame.GetGameState())->SpectateCycleNext( this );
			} else if ( gameLocal.isServer && spectating && spectator != entityNumber ) {
				// openQ4: a following spectator steps through the players with the
				// weapon-cycle controls, next and previous, as Tourney's do.
				SpectateCycle( 1 );
			}
			break;
		}
		case IMPULSE_15: {
			if ( ScrollObjectives( -1 ) ) {
				break;
			}
			{
				const int asked = idealWeapon;
				PrevWeapon();
				if ( idealWeapon == asked && ( !gameLocal.isClient || net_clientPredictWeaponSwitch.GetBool() ) ) {
					RefuseWeaponSelection( -1 );
				}
			}
			if( gameLocal.isServer && spectating && gameLocal.gameType == GAME_TOURNEY ) {	
				((rvTourneyGameState*)gameLocal.mpGame.GetGameState())->SpectateCyclePrev( this );
			} else if ( gameLocal.isServer && spectating && spectator != entityNumber ) {
				SpectateCycle( -1 );
			}
			break;
		}
		case IMPULSE_17: {
 			if ( gameLocal.isClient || entityNumber == gameLocal.localClientNum ) {
 				gameLocal.mpGame.ToggleReady( );
			}
			break;
		}
		case IMPULSE_18: {
			centerView.Init(gameLocal.time, 200, viewAngles.pitch, 0);
			break;
		}
		case IMPULSE_19: {
/*		
			// when we're not in single player, IMPULSE_19 is used for showScores
			// otherwise it does IMPULSE_12 (PDA)
			if ( !gameLocal.isMultiplayer ) {
				if ( !objectiveSystemOpen ) {
					if ( weapon ) {
						weapon->Hide ();
					}
				}
				ToggleMap();
			}
*/
			break;
		}
		case IMPULSE_20: {
 			if ( gameLocal.isClient || entityNumber == gameLocal.localClientNum ) {
 				gameLocal.mpGame.ToggleTeam( );
			}
			break;
		}
		case IMPULSE_21: {
			if( gameLocal.isServer && gameLocal.gameType == GAME_TOURNEY ) {
				// only allow a client to join the waiting arena if they are not currently assigned to an arena

				// removed waiting arena functionality for now
				/*rvTourneyArena& arena = ((rvTourneyGameState*)gameLocal.mpGame.GetGameState())->GetArena( GetArena() );

				if( this != arena.GetPlayers()[ 0 ] && this != arena.GetPlayers()[ 1 ] ) {
					if( instance == MAX_ARENAS && !spectating ) {
						ServerSpectate( true );
						JoinInstance( ((rvTourneyGameState*)gameLocal.mpGame.GetGameState())->GetNextActiveArena( 0 ) );
					} else if( spectating ) {
						JoinInstance( MAX_ARENAS );
						ServerSpectate( false );
					}
				}*/
			}
			break;
		}
		case IMPULSE_22: {
 			if ( gameLocal.isClient || entityNumber == gameLocal.localClientNum ) {
 				gameLocal.mpGame.ToggleSpectate( );
   			}
   			break;
   		}
				
		case IMPULSE_28: {
 			if ( gameLocal.isClient || entityNumber == gameLocal.localClientNum ) {
 				gameLocal.mpGame.CastVote( gameLocal.localClientNum, true );
   			}
   			break;
   		}
   		case IMPULSE_29: {
 			if ( gameLocal.isClient || entityNumber == gameLocal.localClientNum ) {
				gameLocal.mpGame.CastVote( gameLocal.localClientNum, false );
   			}
   			break;
   		}
		case IMPULSE_40: {
			idFuncRadioChatter::RepeatLast();
			break;
		}

		default: {
			// the buy menu's impulses (buyCatalog in mp/Buying.cpp)
			const char *buyItem = GetBuyItemForImpulse( impulse );
			if ( buyItem != NULL ) {
				AttemptToBuyItem( buyItem );
			}
			break;
		}

		case IMPULSE_50: {
			// Flashlight is single-player only.
			if ( !gameLocal.isMultiplayer ) {
				ToggleFlashlight ( );
			}
			break;
		}

 		case IMPULSE_51: {
 			LastWeapon();
 			break;
 		}
	} 

//RAVEN BEGIN
//asalmon: route d-pad input to the active gui.
#ifdef _XBOX
	if (ui && ev.evValue != 0 && !objectiveSystemOpen ) {
		command = ui->HandleEvent( &ev, gameLocal.time, &updateVisuals );
		if ( updateVisuals && focusEnt && ui == focusUI ) {
			focusEnt->UpdateVisuals();
		}

		if ( gameLocal.isClient ) {
			// we predict enough, but don't want to execute commands
			return;
		} 
		if ( focusEnt ) {
			HandleGuiCommands( focusEnt, command );
		} else {
			HandleGuiCommands( this, command );
		}
	}
#endif
//RAVEN END
}
   
/*
==============
idPlayer::HandleESC
==============
*/
bool idPlayer::HandleESC( void ) {
	if ( gameLocal.IsMultiplayerMode() ) {
		const bool radialOpen = weaponWheelActive || weaponWheelBlend > 0.0f || quickChatActive || quickChatBlend > 0.0f;
		ResetWeaponWheel( !radialOpen );
		ResetQuickChat( !radialOpen );
		if ( radialOpen ) return true;
	} else if ( weaponWheelActive || weaponWheelBlend > 0.0f ) {
		// single player: an open wheel closes; otherwise the reset waits for the end (no reset in a cinematic)
		ResetWeaponWheel( false );
		return true;
	}

// jdischler: Straight from the top, cinematic skipping on xenon is OFFICIALLY OUT.  Too many problems with it and not enough time to properly address them.
#ifndef _XENON
	if ( gameLocal.inCinematic ) {
		if ( !gameLocal.IsMultiplayerMode() ) {
			if ( gameLocal.time < gameLocal.cinematicSkipTime ) {
				// ignore skip input briefly when a cinematic starts
				return true;
			}
		}
		return SkipCinematic();
	}
#endif
	if ( !gameLocal.IsMultiplayerMode() ) {
		ResetWeaponWheel( true );
	}
	return false;
}
 
/*
==============
idPlayer::HandleObjectiveInput
==============
*/
void idPlayer::HandleObjectiveInput() {
#ifdef _XENON
	if ( gameLocal.inCinematic ) {
		return;
	}
	if ( !objectiveButtonReleased ) {
		if ( ( usercmd.buttons &	BUTTON_SCORES ) == 0 ) {
			objectiveButtonReleased = true;
		}
	} else {
		if ( ( usercmd.buttons & BUTTON_SCORES ) != 0 ) {
			ToggleObjectives ( );
			g_ObjectiveSystemOpen = objectiveSystemOpen;
			objectiveButtonReleased = false;
		}
	}
#else
	// openQ4: with g_objectivesToggle (Settings > Game Options > HUD > Toggle
	// Objectives) each press of the scores button opens or closes the display,
	// as the Xbox 360 edition's did; otherwise it shows while the button is held.
	if ( g_objectivesToggle.GetBool() ) {
		if ( gameLocal.inCinematic ) {
			if ( objectiveSystemOpen ) {
				ToggleObjectives ( );
			}
			objectiveButtonReleased = false;
		} else if ( !objectiveButtonReleased ) {
			if ( ( usercmd.buttons & BUTTON_SCORES ) == 0 ) {
				objectiveButtonReleased = true;
			}
		} else if ( ( usercmd.buttons & BUTTON_SCORES ) != 0 ) {
			ToggleObjectives ( );
			objectiveButtonReleased = false;
		}
		return;
	}
	if ( ( usercmd.buttons & BUTTON_SCORES ) != 0 && !objectiveSystemOpen && !gameLocal.inCinematic ) {
		ToggleObjectives ( );
	} else if ( ( usercmd.buttons & BUTTON_SCORES ) == 0 && objectiveSystemOpen ) {
		ToggleObjectives ( );
	} else if ( objectiveSystemOpen && gameLocal.inCinematic ) {
		ToggleObjectives ( );
	}
#endif
}

/*
==============
idPlayer::EvaluateControls
==============
*/
void idPlayer::EvaluateControls( void ) {
	// check for respawning
	if ( pfl.dead || pfl.objectiveFailed ) {
// RITUAL BEGIN
// squirrel: added DeadZone multiplayer mode
		if( allowedToRespawn ) {
		if ( ( gameLocal.time > minRespawnTime ) && ( usercmd.buttons & BUTTON_ATTACK ) ) {
			forceRespawn = true;
		} else if ( gameLocal.time > maxRespawnTime ) {
			forceRespawn = true;
		}
	}
		else
		{
			Spectate(true);
		}
// RITUAL END
	}

	// in MP, idMultiplayerGame decides spawns
	if ( forceRespawn && !gameLocal.isMultiplayer && !g_testDeath.GetBool() ) {
		// in single player, we let the session handle restarting the level or loading a game
		gameLocal.sessionCommand = "died";
	}

	// openQ4: impulses are very much used in multiplayer. default.cfg binds
	// reload, next/previous weapon and the direct weapon slots to _impulse*, and
	// PerformImpulse carries its own client path for exactly this case. The
	// assert this replaces was a stale Raven "is this reachable?" marker and it
	// fired on every reload and every mouse-wheel weapon change.
	if ( ( usercmd.flags & UCF_IMPULSE_SEQUENCE ) != ( oldFlags & UCF_IMPULSE_SEQUENCE ) )  {
		PerformImpulse( usercmd.impulse );
	}

	if ( forceScoreBoard && forceScoreBoardTime && gameLocal.time > forceScoreBoardTime ) {
		forceScoreBoardTime = 0;
		forceScoreBoard = false;
	}
	scoreBoardOpen		= ( ( usercmd.buttons & BUTTON_SCORES ) != 0 || forceScoreBoard );

	UpdateWeaponWheel();
	oldFlags = usercmd.flags;

	AdjustSpeed();

	// update the viewangles
	UpdateViewAngles();
}

/*
==============
idPlayer::AdjustSpeed
==============
*/
// openQ4 BEGIN
/*
==============
idPlayer::OpenQ4_SwimSpeed

Swimming is its own gait rather than a fraction of whatever the player was doing on land.

Quake 3 swims at 160 units a second - its 320 run speed times pm_swimScale 0.5 - and openQ4 runs at
160, so matching Quake 3 means the two happen to be the same number here. That is a consequence of
Quake 4's slower footspeed, not a coincidence worth hiding: pm_swimSpeed states the target directly
in units so it can be read against Q3 without doing arithmetic first.

Multiplayer and a stroggified player get pm_swimSpeedFast instead - the strogg body is the campaign's
own "you are faster now" moment, and multiplayer has always wanted more pace than the campaign.
==============
*/
float idPlayer::OpenQ4_SwimSpeed( void ) {
	float speed = ( gameLocal.isMultiplayer || isStrogg )
				? pm_swimSpeedFast.GetFloat()
				: pm_swimSpeed.GetFloat();

	// carry the same modifiers the running speed gets, so haste still helps in water
	speed *= PowerUpModifier( PMOD_SPEED );

	if ( influenceActive == INFLUENCE_LEVEL3 ) {
		speed *= 0.33f;
	}
	if ( OpenQ4_TurboModeActive() ) {
		speed *= OPENQ4_TURBO_MOVE_SCALE;
	}

	return speed;
}
// openQ4 END

void idPlayer::AdjustSpeed( void ) {
	float speed;

	if ( spectating ) {
		speed = pm_spectatespeed.GetFloat() * spectatorSpeedScale;
		bobFrac = 0.0f;
	} else if ( noclip ) {
		speed = pm_noclipspeed.GetFloat();
		bobFrac = 0.0f;
 	} else if ( !physicsObj.OnLadder() && ( usercmd.buttons & BUTTON_RUN ) && ( usercmd.forwardmove || usercmd.rightmove ) && ( usercmd.upmove >= 0 ) ) {
		bobFrac = 1.0f;
		speed = pm_speed.GetFloat();
	} else {
		speed = pm_walkspeed.GetFloat();
		bobFrac = 0.0f;
	}

	speed *= PowerUpModifier(PMOD_SPEED);

	if ( influenceActive == INFLUENCE_LEVEL3 ) {
		speed *= 0.33f;
	}

	float crouchSpeed = pm_crouchspeed.GetFloat();
	if ( OpenQ4_TurboModeActive() ) {
		speed *= OPENQ4_TURBO_MOVE_SCALE;
		crouchSpeed *= OPENQ4_TURBO_MOVE_SCALE;
	}

	physicsObj.SetSpeed( speed, crouchSpeed );

// openQ4 BEGIN
	physicsObj.SetSwimSpeed( OpenQ4_SwimSpeed() );
// openQ4 END
}

/*
==============
idPlayer::AdjustBodyAngles
==============
*/
void idPlayer::AdjustBodyAngles( void ) {
	idMat3		lookAxis;
	idMat3		legsAxis;
	bool		blend;
	float		diff;
	float		upBlend;
	float		forwardBlend;
	float		downBlend;

	if ( health < 0 ) {
		return;
	}

	blend = true;

	if ( !physicsObj.HasGroundContacts() ) {
		idealLegsYaw = 0.0f;
		legsForward = true;
	} else if ( usercmd.forwardmove < 0 ) {
		idealLegsYaw = idMath::AngleNormalize180( idVec3( -usercmd.forwardmove, usercmd.rightmove, 0.0f ).ToYaw() );
		legsForward = false;
	} else if ( usercmd.forwardmove > 0 ) {
		idealLegsYaw = idMath::AngleNormalize180( idVec3( usercmd.forwardmove, -usercmd.rightmove, 0.0f ).ToYaw() );
		legsForward = true;
	} else if ( ( usercmd.rightmove != 0 ) && physicsObj.IsCrouching() ) {
		if ( !legsForward ) {
			idealLegsYaw = idMath::AngleNormalize180( idVec3( idMath::Abs( usercmd.rightmove ), usercmd.rightmove, 0.0f ).ToYaw() );
		} else {
			idealLegsYaw = idMath::AngleNormalize180( idVec3( idMath::Abs( usercmd.rightmove ), -usercmd.rightmove, 0.0f ).ToYaw() );
		}
	} else if ( usercmd.rightmove != 0 ) {
		idealLegsYaw = 0.0f;
		legsForward = true;
	} else {
		legsForward = true;
		diff = idMath::Fabs( idealLegsYaw - legsYaw );
		idealLegsYaw = idealLegsYaw - idMath::AngleNormalize180( viewAngles.yaw - oldViewYaw );
		if ( diff < 0.1f ) {
			legsYaw = idealLegsYaw;
			blend = false;
		}
	}

	if ( !physicsObj.IsCrouching() ) {
		legsForward = true;
	}

	oldViewYaw = viewAngles.yaw;

	pfl.turnLeft = false;
	pfl.turnRight = false;
	if ( idealLegsYaw < -45.0f ) {
		idealLegsYaw = 0;
		pfl.turnRight = true;
		blend = true;
	} else if ( idealLegsYaw > 45.0f ) {
		idealLegsYaw = 0;
		pfl.turnLeft = true;
		blend = true;
	}

	if ( blend ) {
		legsYaw = legsYaw * 0.9f + idealLegsYaw * 0.1f;
	}
	legsAxis = idAngles( 0.0f, legsYaw, 0.0f ).ToMat3();
	animator.SetJointAxis( hipJoint, JOINTMOD_WORLD, legsAxis );

	// ==============================================================================================
	// leaning - orient parts of the body towards the movement direction
	// we control the chest, neck and hip orientations

	float leanGunCorrection = 0.0f;
	// (multiplayer only: single player keeps the stock upright body)
	if ( gameLocal.isMultiplayer && g_playerLean.GetFloat() != 0.0f ) {

		idVec3 velocity = physicsObj.GetLinearVelocity();
		velocity.z = 0.0f;

		// clamp and scale max speed to unit velocity
		float horizSpeed = velocity.Normalize();
		if ( horizSpeed > leanMaxSpeed ) {
			horizSpeed = leanMaxSpeed;
		}
		velocity *= horizSpeed / leanMaxSpeed;
		// now express this velocity in the view's axis base 
		velocity *= viewAxis.Transpose();

		// blend
		leanVelocity = velocity * leanBlendRatio + leanVelocity * ( 1.0f - leanBlendRatio );

		// build the rotation
		float t = fabs( leanVelocity.x ) + fabs( leanVelocity.y );
		if ( t > 1e-3f ) {
			float maxAngle = ( leanMaxForwardAngle * fabs( leanVelocity.x ) + leanMaxLateralAngle * fabs( leanVelocity.y ) ) / t;
			maxAngle *= g_playerLean.GetFloat();

			idVec3 rotate;
			rotate.Cross( leanVelocity, idVec3( 0.0f, 0.0f, 1.0f ) );
			float chestAngle = maxAngle * rotate.Normalize(); // doing the blend on the vectors, but idRotation wants a normalized rotation
			idRotation chestRotate( vec3_origin, rotate, chestAngle );
			animator.SetJointAxis( chestJoint, JOINTMOD_WORLD, chestRotate.ToMat3() );

			// extract a rotation angle in the forward plane, this is used to compensate the gun later
			idVec3 p( 1.0f, 0.0f, 0.0f );
			chestRotate.RotatePoint( p );
			leanGunCorrection = RAD2DEG( idMath::ATan( p.z, p.x ) );

			float headAngle = chestAngle * leanHeadRatio;
			idRotation neckRotate( vec3_origin, rotate, headAngle );
			animator.SetJointAxis( neckLeanJoint, JOINTMOD_WORLD, neckRotate.ToMat3() );

			float hipAngle = chestAngle * leanHipRatio;
			idRotation hipRotate( vec3_origin, rotate, hipAngle );
			animator.SetJointAxis( hipJoint, JOINTMOD_WORLD, hipRotate.ToMat3() );
		} else {
			leanVelocity = vec3_origin;
			leanGunCorrection = 0.0f;
		}
	}

	// ==============================================================================================
	// calculate the blending between down, straight, and up. account for the chest lean

	float leanFrac = gameLocal.isMultiplayer ? idMath::ClampFloat( -1.0f, 1.0f, ( viewAngles.pitch + leanGunCorrection ) / 90.0f ) : viewAngles.pitch / 90.0f;
	if ( leanFrac > 0.0f ) {
		downBlend		= leanFrac;
		forwardBlend	= 1.0f - leanFrac;
		upBlend			= 0.0f;
	} else {
		downBlend		= 0.0f;
		forwardBlend	= 1.0f + leanFrac;
		upBlend			= -leanFrac;
	}

    animator.CurrentAnim( ANIMCHANNEL_TORSO )->SetSyncedAnimWeight( 0, downBlend );
	animator.CurrentAnim( ANIMCHANNEL_TORSO )->SetSyncedAnimWeight( 1, forwardBlend );
	animator.CurrentAnim( ANIMCHANNEL_TORSO )->SetSyncedAnimWeight( 2, upBlend );

	animator.CurrentAnim( ANIMCHANNEL_LEGS )->SetSyncedAnimWeight( 0, downBlend );
	animator.CurrentAnim( ANIMCHANNEL_LEGS )->SetSyncedAnimWeight( 1, forwardBlend );
	animator.CurrentAnim( ANIMCHANNEL_LEGS )->SetSyncedAnimWeight( 2, upBlend );
}

/*
==============
idPlayer::InitAASLocation
==============
*/
void idPlayer::InitAASLocation( void ) {
	int		i;
	int		num;
	idVec3	size;
	idBounds bounds;
	idAAS	*aas;
	idVec3	origin;

	GetFloorPos( 64.0f, origin );

	num = gameLocal.NumAAS();
	aasLocation.SetGranularity( 1 );
	aasLocation.SetNum( num );	
	for( i = 0; i < aasLocation.Num(); i++ ) {
		aasLocation[ i ].areaNum = 0;
		aasLocation[ i ].pos = origin;
		aas = gameLocal.GetAAS( i );
		if ( aas && aas->GetSettings() ) {
			size = aas->GetSettings()->boundingBoxes[0][1];
			bounds[0] = -size;
			size.z = 32.0f;
			bounds[1] = size;

			aasLocation[ i ].areaNum = aas->PointReachableAreaNum( origin, bounds, AREA_REACHABLE_WALK );
		}
	}
}

/*
==============
idPlayer::SetAASLocation
==============
*/
void idPlayer::SetAASLocation( void ) {
	int		i;
	int		areaNum;
	idVec3	size;
	idBounds bounds;
	idAAS	*aas;
	idVec3	origin;

	if ( !GetFloorPos( 64.0f, origin ) ) {
		return;
	}
	
	for( i = 0; i < aasLocation.Num(); i++ ) {
		aas = gameLocal.GetAAS( i );
		if ( !aas ) {
			continue;
		}

		size = aas->GetSettings()->boundingBoxes[0][1];
		bounds[0] = -size;
		size.z = 32.0f;
		bounds[1] = size;

		areaNum = aas->PointReachableAreaNum( origin, bounds, AREA_REACHABLE_WALK );
		if ( areaNum ) {
			aasLocation[ i ].pos = origin;
			aasLocation[ i ].areaNum = areaNum;
		}
	}
}

/*
==============
idPlayer::GetAASLocation
==============
*/
void idPlayer::GetAASLocation( idAAS *aas, idVec3 &pos, int &areaNum ) const {
	int i;

	if ( aas != NULL ) {
		for( i = 0; i < aasLocation.Num(); i++ ) {
			if ( aas == gameLocal.GetAAS( i ) ) {
				areaNum = aasLocation[ i ].areaNum;
				pos = aasLocation[ i ].pos;
				return;
			}
		}
	}

	areaNum = 0;
	pos = physicsObj.GetOrigin();
}

/*
==============
idPlayer::UpdateEyeHeight
==============
*/
void idPlayer::UpdateEyeHeight( bool snap ) {
	float newEyeOffset;
	if ( spectating ) {
		newEyeOffset = 0.0f;
	} else if ( health <= 0 ) {
		newEyeOffset = pm_deadviewheight.GetFloat();
	} else if ( physicsObj.IsCrouching() ) {
		newEyeOffset = pm_crouchviewheight.GetFloat();
	} else if ( IsInVehicle() ) {
		newEyeOffset = 0.0f;
	} else {
		newEyeOffset = pm_normalviewheight.GetFloat();
	}

	if ( EyeHeight() != newEyeOffset ) {
		if ( spectating || snap ) {
			SetEyeHeight( newEyeOffset );
		} else {
			// smooth out duck height changes
			SetEyeHeight( EyeHeight() * pm_crouchrate.GetFloat() + newEyeOffset * ( 1.0f - pm_crouchrate.GetFloat() ) );
		}
	}
}

/*
==============
idPlayer::Move
==============
*/
void idPlayer::Move( void ) {
	idVec3 oldOrigin;
	idVec3 oldVelocity;
	idVec3 pushVelocity;

	// save old origin and velocity for crashlanding
	oldOrigin = physicsObj.GetOrigin();
	oldVelocity = physicsObj.GetLinearVelocity();
	pushVelocity = physicsObj.GetPushedLinearVelocity();

	// set physics variables
	physicsObj.SetMaxStepHeight( pm_stepsize.GetFloat() );
	physicsObj.SetMaxJumpHeight( pm_jumpheight.GetFloat() );

	if ( noclip ) {
		physicsObj.SetContents( 0 );
		physicsObj.SetMovementType( PM_NOCLIP );
	} else if ( spectating || ( gameLocal.isClient && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() != instance ) ) {
		physicsObj.SetContents( 0 );
		physicsObj.SetMovementType( PM_SPECTATOR );
	} else if ( gameLocal.isMultiplayer && gameLocal.mpGame.ArenaCampaignLocksPlayers() ) {
		physicsObj.SetContents( health <= 0
			? CONTENTS_CORPSE | CONTENTS_MONSTERCLIP
			: CONTENTS_BODY | ( use_combat_bbox ? CONTENTS_SOLID : 0 ) );
		// PM_FREEZE returns from MovePlayer before gravity and before the ground
		// trace, so freezing a player who is still falling suspends them in
		// mid-air in a falling pose - which is exactly what the match-start shot
		// circles. Let gravity finish first and only hold them once they have
		// landed; the zeroed input below is what actually stops them acting.
		physicsObj.SetMovementType( physicsObj.OnGround() ? PM_FREEZE : PM_NORMAL );
	} else if ( health <= 0 ) {
		physicsObj.SetContents( CONTENTS_CORPSE | CONTENTS_MONSTERCLIP );
		physicsObj.SetMovementType( PM_DEAD );
 	} else if ( gameLocal.inCinematic || pfl.objectiveFailed || gameLocal.GetCamera() || privateCameraView || ( influenceActive == INFLUENCE_LEVEL2 ) ) {
		physicsObj.SetContents( CONTENTS_BODY | (use_combat_bbox?CONTENTS_SOLID:0) );
		physicsObj.SetMovementType( PM_FREEZE );
	} else {
		physicsObj.SetContents( CONTENTS_BODY | (use_combat_bbox?CONTENTS_SOLID:0) );
		physicsObj.SetMovementType( PM_NORMAL );
	}

	if ( spectating || ( gameLocal.isClient && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() != instance ) ) {
		physicsObj.SetClipMask( MASK_DEADSOLID );
	} else if ( health <= 0 ) {
		physicsObj.SetClipMask( MASK_DEADSOLID );
	} else {
		physicsObj.SetClipMask( MASK_PLAYERSOLID );
	}

	physicsObj.SetDebugLevel( g_debugMove.GetBool() );
	if ( gameLocal.isMultiplayer && gameLocal.mpGame.ArenaCampaignLocksPlayers() ) {
		// The Arena presentations let gravity settle a player who is still in the
		// air, so movement is stopped here instead of by PM_FREEZE. Feed the
		// physics a neutral command: they fall, land and stand, but cannot walk,
		// jump or crouch out of the shot. Facing comes from the latched view
		// angles so the body does not turn either.
		usercmd_t held;
		memset( &held, 0, sizeof( held ) );
		held.angles[0] = usercmd.angles[0];
		held.angles[1] = usercmd.angles[1];
		held.angles[2] = usercmd.angles[2];
		physicsObj.SetPlayerInput( held, viewAngles );
	} else {
		physicsObj.SetPlayerInput( usercmd, viewAngles );
	}

	// FIXME: physics gets disabled somehow
	BecomeActive( TH_PHYSICS );
	
	// If the player is dead then only run physics on new
	// frames since articulated figures are not synchronized over the network
	if ( health <= 0 ) {
		if ( gameLocal.isNewFrame ) {
			DeathPush();
			RunPhysics();
		}
	} else { 
		RunPhysics();
	}

 	// update our last valid AAS location for the AI
	if ( !gameLocal.isMultiplayer ) {
		SetAASLocation(); 
	}

	UpdateEyeHeight( false );

	if ( noclip || gameLocal.inCinematic || ( influenceActive == INFLUENCE_LEVEL2 ) ) {
		pfl.crouch		= false;
 		pfl.onGround	= ( influenceActive == INFLUENCE_LEVEL2 );
		pfl.onLadder	= false;
		pfl.jump		= false;
	} else {
		pfl.crouch		= physicsObj.IsCrouching();
		pfl.onGround	= gameLocal.isMultiplayer ? physicsObj.OnGround() : physicsObj.HasGroundContacts();
		pfl.onLadder	= physicsObj.OnLadder();
		pfl.jump		= physicsObj.HasJumped();

 		// check if we're standing on top of a monster and give a push if we are
 		idEntity *groundEnt = physicsObj.GetGroundEntity();
 		if ( groundEnt && groundEnt->IsType( idAI::GetClassType() ) ) {
 			idVec3 vel = physicsObj.GetLinearVelocity();
 			if ( vel.ToVec2().LengthSqr() < 0.1f ) {
 				vel.ToVec2() = physicsObj.GetOrigin().ToVec2() - groundEnt->GetPhysics()->GetAbsBounds().GetCenter().ToVec2();
 				vel.ToVec2().NormalizeFast();
 				vel.ToVec2() *= pm_speed.GetFloat();
 			} else {
 				// give em a push in the direction they're going
 				vel *= 1.1f;
 			}
 			physicsObj.SetLinearVelocity( vel );
 		}
	}

	if ( pfl.jump ) {
		loggedAccel_t	*acc = &loggedAccel[currentLoggedAccel&(NUM_LOGGED_ACCELS-1)];
		currentLoggedAccel++;
		acc->time = gameLocal.time;
		acc->dir[2] = 200;
		acc->dir[0] = acc->dir[1] = 0;
		if ( gameLocal.isMultiplayer ) {

			// PMF_JUMP can get stuck when dead, which causes some bad spamming
			// a cleaner fix would be to make sure PMF_JUMP gets cleared, but this close to release, that will do
			// (the AF becomes the active physics object, so physics don't run on idPlayer_Physics and that flag never gets cleared)
			if ( health > 0 ) {
				// don't use the sound broadcasting facility in StartSound, we only need unreliable, and we need to filter for local client prediction
				if ( gameLocal.isServer || IsLocalClient() ) {
					StartSound( "snd_jump", (s_channelType)FC_SOUND, 0, false, NULL );
				}

				if ( gameLocal.isServer ) {
					idBitMsg	msg;
					byte		msgBuf[ MAX_GAME_MESSAGE_SIZE ];
					msg.Init( msgBuf, sizeof( msgBuf ) );
					msg.WriteByte( GAME_UNRELIABLE_MESSAGE_EVENT );
					msg.WriteBits( gameLocal.GetSpawnId( this ), 32 );
					msg.WriteByte( EVENT_JUMP );
					gameLocal.SendUnreliableMessagePVS( msg, this, gameRenderWorld->PointInArea( physicsObj.GetOrigin() ) );
				}
			}
		}
	}

	if ( pfl.onLadder ) {
		int old_rung = oldOrigin.z / LADDER_RUNG_DISTANCE;
 		int new_rung = physicsObj.GetOrigin().z / LADDER_RUNG_DISTANCE;

		if ( old_rung != new_rung ) {
 			StartSound( "snd_stepladder", SND_CHANNEL_ANY, 0, false, NULL );
		}
	}

	UpdateIntentDir( );

	BobCycle( pushVelocity );

	if( !noclip ) {
		CrashLand( oldOrigin, oldVelocity );
	}
}

/*
==================
idPlayer::BiasIntentDir

Called when a weapon fires, generates head twitches, etc
==================
*/
void idPlayer::BiasIntentDir( idVec3 newIntentDir, float prevBias ) {
	if ( !newIntentDir.Compare( vec3_origin ) )	{
		if ( intentDir.Compare( vec3_origin ) )	{
			//initialize it
			intentDir = newIntentDir;
		} else {
			intentDir = ((intentDir*prevBias)+newIntentDir)/(prevBias+1.0f);
			float iDirLen = idMath::ClampFloat(0.0f,1024.0f,intentDir.Normalize());
			intentDir *= iDirLen;
		}
	}
}

/*
==============
idPlayer::UpdateIntentDir
==============
*/
void idPlayer::UpdateIntentDir( void ) {
	idVec3 newIntentDir;
	idVec3 viewDir = viewAxis[0];
	viewDir.z = 0;
	viewDir.Normalize();
	float prevBias = 199.0f;
	if ( intentDir.Compare( vec3_origin ) ) {
        newIntentDir = viewDir*50.0f;
	} else {
		newIntentDir = viewDir*intentDir.Length();
		if ( IsFlashlightOn() ) {
			// bias them more heavily to looking where I'm looking
			prevBias = 19.0f;
		}
	}
	if ( pfl.onGround )	{
		idVec3 moveDir = physicsObj.GetLinearVelocity();
		if ( moveDir.x || moveDir.y ) {
			// moving, too
			moveDir.z = 0;
			newIntentDir = moveDir;
			prevBias = 39.0f;
		}
	}
	BiasIntentDir( newIntentDir, prevBias );
	if ( ai_debugSquad.GetBool() ) {
		idVec4 color = colorCyan;
		if ( pfl.weaponFired ) {
			color = colorRed;
		}
		gameRenderWorld->DebugArrow( color, GetPhysics()->GetOrigin(), GetPhysics()->GetOrigin() + intentDir*4.0f, 8, 0 );
	}
}

/*
==============
idPlayer::UpdateHud
==============
*/
/*
===============
idPlayer::UpdateControllerState

openQ4 (PAD-08): what the local player's controller shows and feels. Its
light follows the team in a team match and health in single-player, and a
DualSense's trigger takes the held weapon's feel: a hum for the lightning gun
and the gauntlet, firm for the shotgun, the launchers and the railgun, light
for the rest. The engine decides what the controller can do with it.
===============
*/
void idPlayer::UpdateControllerState( void ) const {
	if ( gameLocal.GetLocalPlayer() != this || !gameLocal.isNewFrame ) {
		return;
	}
	int feel = CONTROLLER_FEEL_NONE;
	if ( !spectating && health > 0 && currentWeapon >= 0 ) {
		// openQ4: this runs every frame, and the held weapon rarely changes.
		// Classify a weapon's name once (a lower-cased copy and up to eight
		// substring searches) and reuse the answer while the name is the same.
		// Only the local player gets here, so one remembered name is enough.
		static char classifiedName[ 64 ] = "";
		static int classifiedFeel = CONTROLLER_FEEL_NONE;
		const char *name = spawnArgs.GetString( va( "def_weapon%d", currentWeapon ) );
		if ( idStr::Cmp( name, classifiedName ) != 0 ) {
			idStr weaponName = name;
			weaponName.ToLower();
			if ( weaponName.Length() == 0 ) {
				classifiedFeel = CONTROLLER_FEEL_NONE;
			} else if ( weaponName.Find( "lightning" ) >= 0 || weaponName.Find( "gauntlet" ) >= 0 ) {
				classifiedFeel = CONTROLLER_FEEL_BEAM;
			} else if ( weaponName.Find( "shotgun" ) >= 0 || weaponName.Find( "rocket" ) >= 0 || weaponName.Find( "grenade" ) >= 0 ||
					weaponName.Find( "railgun" ) >= 0 || weaponName.Find( "dmg" ) >= 0 || weaponName.Find( "napalm" ) >= 0 ) {
				classifiedFeel = CONTROLLER_FEEL_HEAVY;
			} else {
				classifiedFeel = CONTROLLER_FEEL_LIGHT;
			}
			// a name too long for the buffer never matches, and is classified each frame
			idStr::Copynz( classifiedName, name, sizeof( classifiedName ) );
		}
		feel = classifiedFeel;
	}
	const bool teamMatch = gameLocal.isMultiplayer && gameLocal.IsTeamGame();
	sys->ControllerSetPlayerState( feel,
		gameLocal.isMultiplayer ? -1 : idMath::ClampInt( 0, 100, health ),
		( teamMatch && !spectating ) ? team : -1 );
}

/*
===============
idPlayer::AimAssistTargets

Whether aim assistance may take the entity as its target. Multiplayer: a
live opposing player in this player's instance who can be seen; team mates,
spectators and a player under invisibility never are. Single player: a live
enemy monster that is not acting out a script, or an opposing player or bot
in Arena; allies never are.
===============
*/
bool idPlayer::AimAssistTargets( idEntity *ent ) const {
	if ( !gameLocal.isMultiplayer ) {
		if ( ent->IsType( idAI::GetClassType() ) ) {
			const idAI *ai = static_cast<const idAI *>( ent );
			return ai->team != team && !ai->aifl.dead && !ai->aifl.scripted;
		}
		if ( ent->IsType( idPlayer::GetClassType() ) ) {
			const idPlayer *other = static_cast<const idPlayer *>( ent );
			return !other->spectating && ( !gameLocal.IsTeamGame() || other->team != team );
		}
		return false;
	}
	if ( MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
		if ( ent->IsType( idAI::GetClassType() ) ) {
			const idAI *ai = static_cast<const idAI *>( ent );
			return ai->team != team && !ai->aifl.dead && !ai->aifl.scripted && ai->GetInstance() == instance;
		}
		return false;
	}
	if ( !ent->IsType( idPlayer::GetClassType() ) ) {
		return false;
	}
	const idPlayer *other = static_cast<const idPlayer *>( ent );
	if ( other->spectating || other->instance != instance || other->PowerUpActive( POWERUP_INVISIBILITY ) ) {
		return false;
	}
	return !gameLocal.PlayersShareSide() || other->team != team;
}

/*
===============
idPlayer::UpdateAimAssist

openQ4 (PAD-03): aim assistance for the local player's controller sticks. The
target is the live enemy nearest the crosshair, in range and in sight: never
an ally, a corpse or a scripted actor, and nothing behind a wall. The engine
gets a speed scale for the stick (also while the crosshair is the cursor of a
world screen) and a share of the target's motion to follow, and applies both
to the stick alone, only while a stick moves. See ControllerAimAssist.h.
===============
*/
// openQ4: the target being followed and the values last written to the
// in_aimAssist* cvars, which UpdateAimAssist writes only when they change.
// MapShutdown puts the cvars back to no assistance, so it must forget these
// too (Player_ResetAimAssist): a quickload with the crosshair on a target
// computed the same slowdown as the stale copy, wrote nothing, and left the
// assistance off until the crosshair drifted.
static openq4::AimAssistTrack aimAssistTrack;
static float aimAssistPublishedSlow = 1.0f, aimAssistPublishedYaw = 0.0f, aimAssistPublishedPitch = 0.0f;

void Player_ResetAimAssist( void ) {
	aimAssistTrack = openq4::AimAssistTrack();
	aimAssistPublishedSlow = 1.0f;
	aimAssistPublishedYaw = 0.0f;
	aimAssistPublishedPitch = 0.0f;
}

void idPlayer::UpdateAimAssist( void ) {
	openq4::AimAssistTrack &track = aimAssistTrack;
	float &publishedSlow = aimAssistPublishedSlow;
	float &publishedYaw = aimAssistPublishedYaw;
	float &publishedPitch = aimAssistPublishedPitch;
	if ( gameLocal.GetLocalPlayer() != this || !gameLocal.isNewFrame ) {
		return;
	}

	static idCVar *cvAimAssist = NULL;
	if ( cvAimAssist == NULL ) {
		cvAimAssist = cvarSystem->Find( "in_aimAssist" );
	}
	int strength = cvAimAssist != NULL ? cvAimAssist->GetInteger() : cvarSystem->GetCVarInteger( "in_aimAssist" );
	if ( gameLocal.isMultiplayer && gameLocal.serverInfo.GetInt( "si_arenaCampaign" ) == 0 ) {
		// A match: the server allows it up to a cap (si_aimAssist), none by
		// default, and never under a competitive ruleset. An Arena match is
		// the single-player campaign's, and the player's choice stands.
		int cap = gameLocal.serverInfo.GetInt( "si_aimAssist", "0" );
		if ( idStr::Icmpn( gameLocal.serverInfo.GetString( "g_matchProfile" ), "competitive", 11 ) == 0 ) {
			cap = 0;
		}
		strength = openq4::AimAssistAllowed( strength, cap );
	}
	const openq4::AimAssistLevel level = openq4::AimAssistForStrength( strength );
	const float seconds = MS2SEC( gameLocal.GetMSec() );

	float slow = 1.0f;
	openq4::AimAssistFollow follow;
	int targetNumber = -1;
	float targetYaw = 0.0f, targetPitch = 0.0f;
	// pm_showAimAssist 1: what was considered, once a second
	int considered = 0, inReach = 0;
	const char *blockedBy = "";
	if ( level.range > 0.0f && !spectating && health > 0 && !IsInVehicle() ) {
		const idVec3 eye = GetEyePosition();
		const idVec3 forward = viewAngles.ToForward();
		idEntity *best = NULL;
		idVec3 bestCenter = vec3_origin;
		openq4::AimAssistTarget bestTarget;
		float bestScore = idMath::INFINITY;
		auto considerEntity = [&]( idEntity *ent ) {
			if ( ent == NULL || ent == this || ent->health <= 0 || ent->IsHidden() || !AimAssistTargets( ent ) ) {
				return;
			}
			const idBounds &bounds = ent->GetPhysics()->GetAbsBounds();
			const idVec3 center = bounds.GetCenter();
			idVec3 toTarget = center - eye;
			const float distance = toTarget.Normalize();
			if ( distance < 8.0f || distance > level.range ) {
				return;
			}
			++considered;
			const float cosine = toTarget * forward;
			if ( cosine < 0.9f ) {
				// more than 25 degrees off the crosshair
				return;
			}
			const idVec3 size = bounds[1] - bounds[0];
			openq4::AimAssistTarget target;
			target.offset = RAD2DEG( idMath::ACos( idMath::ClampFloat( -1.0f, 1.0f, cosine ) ) );
			target.radius = RAD2DEG( idMath::ATan( ( size.x + size.y + size.z ) / 6.0f, distance ) );
			target.distance = distance;
			if ( !openq4::AimAssistInReach( level, target ) ) {
				return;
			}
			++inReach;
			const float score = target.offset - target.radius;
			if ( score < bestScore ) {
				bestScore = score;
				best = ent;
				bestCenter = center;
				bestTarget = target;
			}
		};
		if ( !gameLocal.isMultiplayer || MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
			for ( idActor *enemy = aiManager.GetEnemyTeam( static_cast<aiTeam_t>( team ) ); enemy != NULL; enemy = enemy->teamNode.Next() ) {
				considerEntity( enemy );
			}
		}
		if ( !MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
			const int maxPlayers = gameLocal.isMultiplayer ? gameLocal.numClients : MAX_CLIENTS;
			for ( int c = 0; c < maxPlayers; ++c ) {
				considerEntity( gameLocal.entities[ c ] );
			}
		}
		if ( best != NULL ) {
			// in sight: the line to its centre reaches it
			trace_t tr;
			gameLocal.TracePoint( this, tr, eye, bestCenter, MASK_SHOT_BOUNDINGBOX, this );
			if ( tr.fraction >= 1.0f || tr.c.entityNum == best->entityNumber ) {
				const idAngles direction = ( bestCenter - eye ).ToAngles();
				targetNumber = best->entityNumber;
				targetYaw = direction.yaw;
				targetPitch = direction.pitch;
				slow = openq4::AimAssistSlowdown( level, bestTarget );
			} else {
				const idEntity *blocker = gameLocal.entities[ tr.c.entityNum ];
				blockedBy = blocker != NULL ? blocker->name.c_str() : "the world";
			}
		}
		static idCVar *cvShowAimAssist = NULL;
		if ( cvShowAimAssist == NULL ) {
			cvShowAimAssist = cvarSystem->Find( "pm_showAimAssist" );
		}
		if ( ( cvShowAimAssist != NULL ? cvShowAimAssist->GetBool() : cvarSystem->GetCVarBool( "pm_showAimAssist" ) ) && ( gameLocal.framenum % 60 ) == 0 ) {
			gameLocal.Printf( "aim assist: strength %d, %d enemies in range, %d in reach, target %s (offset %.1f radius %.1f distance %.0f)%s%s, slow %.2f\n",
				strength, considered, inReach, best != NULL ? best->name.c_str() : "none", bestTarget.offset, bestTarget.radius,
				bestTarget.distance, blockedBy[0] != '\0' ? ", behind " : "", blockedBy, slow );
		}
	}
	follow = openq4::UpdateAimAssistFollow( track, level, targetNumber, targetYaw, targetPitch, seconds );

	// the crosshair as the cursor of a terminal or a lift panel: steadier
	if ( focusType == FOCUS_GUI && focusUI != NULL && level.guiSlow < slow ) {
		slow = level.guiSlow;
	}

	if ( slow != publishedSlow ) {
		publishedSlow = slow;
		cvarSystem->SetCVarFloat( "in_aimAssistSlow", slow );
	}
	if ( follow.yaw != publishedYaw ) {
		publishedYaw = follow.yaw;
		cvarSystem->SetCVarFloat( "in_aimAssistYaw", follow.yaw );
	}
	if ( follow.pitch != publishedPitch ) {
		publishedPitch = follow.pitch;
		cvarSystem->SetCVarFloat( "in_aimAssistPitch", follow.pitch );
	}
}

void idPlayer::UpdateHud( void ) {
	UpdateControllerState();
	UpdateAimAssist();
	if ( !hud ) {
		return;
	}

	if ( !IsLocalClient() ) {
		return;
	}

	if ( gameLocal.isMultiplayer && initialJoinMenuPending ) {
		initialJoinMenuPending = false;
		// openQ4 MP-22: a demo's recorded player has nothing to join; MMREX:
		// players who already joined on a previous map or satisfy server/client
		// auto-join skip the Welcome menu.
		if ( !cvarSystem->GetCVarBool( "ui_joined" ) && !Player_ShouldLocalClientAutoJoin() &&
			gameLocal.GetDemoState() != DEMO_PLAYING ) {
			gameLocal.mpGame.ShowInitialJoinMenu();
		}
	}

	// FIXME: this is here for level ammo balancing to see pct of hits 
	hud->SetStateInt( "g_showProjectilePct", g_showProjectilePct.GetInteger() );
	if ( numProjectilesFired ) {
		hud->SetStateString( "projectilepct", va( "Hit %% %.1f", ( (float) numProjectileHits / numProjectilesFired ) * 100 ) );
	} else {
		hud->SetStateString( "projectilepct", "Hit % 0.0" );
	}

 	if ( isLagged && gameLocal.isMultiplayer && IsLocalClient() ) {
 		hud->SetStateString( "hudLag", "1" );
 	} else {
 		hud->SetStateString( "hudLag", "0" );
 	}
}

/*
==============
idPlayer::UpdateDeathSkin
==============
*/
void idPlayer::UpdateDeathSkin( bool state_hitch ) {
	if ( !( gameLocal.isMultiplayer || g_testDeath.GetBool() ) ) {
		return;
	}
 	if ( health <= 0 ) {
		if ( corpseSinkStartTime ) {
			const int elapsed = gameLocal.time - corpseSinkStartTime;
			if ( elapsed >= CORPSE_SINK_TIME_MS ) {
				Hide();
				corpseSinkStartTime = 0;
				deathSkinTime = 0;
				deathClearContentsTime = 0;
				doingDeathSkin = false;
				return;
			}

			// openQ4: the step is relative, and prediction replays a frame
			// several times on a client: a corpse sank once a pass, not once a
			// frame. The server's frames are all new.
			if ( !gameLocal.isNewFrame ) {
				return;
			}

			const float sinkStep = CORPSE_SINK_DISTANCE * MS2SEC( gameLocal.GetMSec() ) / MS2SEC( CORPSE_SINK_TIME_MS );
			GetPhysics()->Translate( GetPhysics()->GetGravityNormal() * sinkStep );
			UpdateVisuals();
			return;
		}

 		if ( !doingDeathSkin && !deathSkinTime ) {
			const int corpseDelayMS = Player_GetCorpseRemoveDelayMS();
			if ( corpseDelayMS >= 0 ) {
				deathSkinTime = gameLocal.time + corpseDelayMS;
				deathStateHitch = state_hitch;
			}
		}

		// wait a bit before switching off the content
		if ( deathClearContentsTime && gameLocal.time > deathClearContentsTime ) {
			SetCombatContents( false );
			deathClearContentsTime = 0;
		}
	} else {
		renderEntity.noShadow = false;
		renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = 0.0f;
		if( gameLocal.isMultiplayer ) {
			if( clientHead ) {
				clientHead->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = 0.0f;
				clientHead->GetRenderEntity()->noShadow = false;
			}
		} else {
			if( head ) {
				head.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = 0.0f;
				head.GetEntity()->GetRenderEntity()->noShadow = false;
			}
		}
		UpdateVisuals();
 		doingDeathSkin = false;
		deathSkinTime = 0;
		deathClearContentsTime = 0;
		corpseSinkStartTime = 0;
	}
}

/*
===============
idPlayer::LoadDeferredModel
===============
*/
void idPlayer::LoadDeferredModel( void ) {
	if( !modelDecl ) {
		gameLocal.Warning( "idPlayer::LoadDeferredModel() - reloadModel without vaid modelDict\n" );
		return;
	} 

	SetAnimState( ANIMCHANNEL_TORSO, "Torso_Idle", 0 );
	SetAnimState( ANIMCHANNEL_LEGS, "Legs_Idle", 0 );
	UpdateState();

	if( weapon ) {
		weapon->NetCatchup();
	}

	if( !modelDecl->skin.Length() ) {
		skin = NULL;
	} else {
		skin = declManager->FindSkin( modelDecl->skin.c_str(), false );
	}

	SetModel( modelDecl->model );

	if( !modelDecl->head.Length() ) {
		if( clientHead ) {
			delete clientHead;
			clientHead = NULL;
		}
	} else {
		SetupHead( modelDecl->head.c_str(), modelDecl->headOffset );
	}

	if( clientHead && health <= 0 ) {
		// update death shader for new head
		clientHead.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ];
		clientHead.GetEntity()->GetRenderEntity()->noShadow = renderEntity.noShadow;
	}

	if( powerUpSkin != NULL ) {
		SetSkin( powerUpSkin );
		if( clientHead ) {
			clientHead->SetSkin( powerUpSkin );
		}
	} else {
		SetSkin( skin );
		if( clientHead ) {
			clientHead->SetSkin( headSkin );
		}
	}
}

/*
==============
idPlayer::Think

Called every tic for each player
==============
*/
void idPlayer::Think( void ) {
	renderEntity_t *headRenderEnt;

	if ( talkingNPC ) {
		if ( !talkingNPC.IsValid() ) {
			talkingNPC = NULL;
		} else {
			idAI *talkingNPCAI = (idAI*)(talkingNPC.GetEntity());
			if ( !talkingNPCAI ) {
				//wtf?
				talkingNPC = NULL;
			} else if ( talkingNPCAI->talkTarget != this || !talkingNPCAI->IsSpeaking() || DistanceTo( talkingNPCAI ) > 256.0f ) {
				//forget about them, okay to talk to someone else now
				talkingNPC = NULL;
			}
		}
	}

	if ( !gameLocal.usercmds ) {
		return;
	}

	// openQ4: a crosshair cvar change is applied in DrawHUD
	// (Player_RefreshCrosshairGUI), which stock did here on the Xbox 360 only.

 	// Dont do any thinking if we are in modview
	if ( ( gameLocal.isMultiplayer && ( gameLocal.editors & EDITOR_MODVIEW ) ) || gameEdit->PlayPlayback() ) {
		// calculate the exact bobbed view position, which is used to
		// position the view weapon, among other things
		CalculateFirstPersonView();

		// this may use firstPersonView, or a thirdPerson / camera view
		CalculateRenderView();

		FreeModelDef();
		
		if ( weapon ) {
			weapon->GetWorldModel()->FreeModelDef();
		}

 		if ( head.GetEntity() ) {
			head->FreeModelDef();
		}

		if ( clientHead ) {
			clientHead->FreeEntityDef();
		}

		return;
	}

	if( reloadModel ) {
		LoadDeferredModel(); 
		reloadModel = false;
	}

	gameEdit->RecordPlayback( usercmd, this );

	// latch button actions
	oldButtons = usercmd.buttons;

	// grab out usercmd
	usercmd_t oldCmd = usercmd;
	usercmd = gameLocal.usercmds[ IsFakeClient() ? MAX_CLIENTS : entityNumber ];
	botManager.RefreshKnockbackMove( this, usercmd );
	buttonMask &= usercmd.buttons;
	usercmd.buttons &= ~buttonMask;
	ApplyWeaponWheelInputMask();
	ApplyTestInput();
	if ( gameLocal.isMultiplayer ) {
		ApplyQuickChatInputMask();
	}
	CheckInactivity( oldCmd );

	// openQ4: attack lockout.  Quake Live freezes weapons while a round is
	// being set up or has just been decided; this is the equivalent of its
	// PMF_ATTACK_LOCKOUT pmove flag, applied where the usercmd is taken in.
	if ( !spectating && gameLocal.isMultiplayer && gameLocal.mpGame.GetGameState() != NULL && gameLocal.mpGame.GetGameState()->WeaponsLocked() ) {
		usercmd.buttons &= ~BUTTON_ATTACK;
	}

	HandleObjectiveInput();
	if ( objectiveSystemOpen ) {
		HandleCheats();
	} else {
		ClearCheatState();
	}

	if ( ai_showTacticalFeatures.GetInteger() > 0 || ai_debugTactical.GetInteger() > 0 ) {
		aasSensor->Update();
	}

	if ( gameLocal.inCinematic && gameLocal.skipCinematic ) {
		// Keep the cinematic camera timeline advancing during skip without building
		// a full player render view every fast-forwarded frame.
		renderView_t skipView;
		memset( &skipView, 0, sizeof( skipView ) );
		if ( privateCameraView ) {
			privateCameraView->GetViewParms( &skipView );
		} else if ( gameLocal.GetCamera() ) {
			gameLocal.GetCamera()->GetViewParms( &skipView );
		}
		return;
	}

 	// clear the ik before we do anything else so the skeleton doesn't get updated twice
 	walkIK.ClearJointMods();

	// if this is the very first frame of the map, set the delta view angles
	// based on the usercmd angles
	if ( !spawnAnglesSet && ( gameLocal.GameState() != GAMESTATE_STARTUP ) ) {
		spawnAnglesSet = true;
		SetViewAngles( spawnAngles );
		oldFlags = usercmd.flags;
	}

	if ( gameLocal.inCinematic || influenceActive 
#ifdef _XENON
		|| objectiveSystemOpen 
#endif
		) {
		usercmd.forwardmove = 0;
		usercmd.rightmove = 0;
		usercmd.upmove = 0;
	}

	if( gameLocal.GetIsFrozen() && gameLocal.gameType == GAME_DEADZONE )
	{
		usercmd.forwardmove = 0;
		usercmd.rightmove = 0;
		usercmd.upmove = 0;
	}
	
	if ( gameLocal.isMultiplayer ) {
		if ( gameLocal.isNewFrame ) UpdateWeaponWheel();
		if ( gameLocal.isNewFrame ) UpdateQuickChat();

	}
	// zooming
	bool zoom = (usercmd.buttons & BUTTON_ZOOM) && CanZoom();
	if ( zoom != zoomed ) {
		if ( zoom ) {
			ProcessEvent ( &EV_Player_ZoomIn );
		} else {
			ProcessEvent ( &EV_Player_ZoomOut );
		}

		if ( vehicleController.IsDriving( ) ) {
#ifdef _XENON
			usercmdGen->SetSlowJoystick( zoom ? pm_zoomedSlow.GetInteger() : 100 );
#else
			if ( IsLocalClient() ) {
				cvarSystem->SetCVarInteger( "pm_isZoomed", zoom ? pm_zoomedSlow.GetInteger() : 0 );
			}
#endif
		}

	}

	if ( IsInVehicle ( ) ) {	
		if ( !gameLocal.isMultiplayer ) {
			UpdateVRVehicleFrame();
		}
		vehicleController.SetInput ( usercmd, viewAngles );
				
		// calculate the exact bobbed view position, which is used to
		// position the view weapon, among other things
		CalculateFirstPersonView();

		// this may use firstPersonView, or a thirdPeoson / camera view
		CalculateRenderView();

		thinkFlags |= TH_PHYSICS;
		RunPhysics();

		if ( health > 0 ) {
			TouchTriggers();
		}

		UpdateLocation();
		
		if ( !fl.hidden ) {
			UpdateAnimation();
			UpdateMultiplayerVisibilityEffects( NULL );
			Present();
			LinkCombat();
		} else {
			UpdateModel();
		}

		// I don't want to have to add this but if you are in a locked vehicle and you fail your objective, you won't be 
		//	ejected from the vehicle (and I don't think we'd want that even though we do have the option of forcing it..)
		//	and since you are still in the vehicle, EvaluateControls (which covers the logic below for player usercmds)
		//	will never get called.
		if ( pfl.objectiveFailed ) 
		{
			if ( (	gameLocal.time > minRespawnTime && (usercmd.buttons & BUTTON_ATTACK)) ||
				gameLocal.time > maxRespawnTime )
			{
				gameLocal.sessionCommand = "died";
			}
		}

		UpdateAimAssist();
		return;
	}

	// log movement changes for weapon bobbing effects
	if ( usercmd.forwardmove != oldCmd.forwardmove ) {
		loggedAccel_t	*acc = &loggedAccel[currentLoggedAccel&(NUM_LOGGED_ACCELS-1)];
		currentLoggedAccel++;
		acc->time = gameLocal.time;
		acc->dir[0] = usercmd.forwardmove - oldCmd.forwardmove;
		acc->dir[1] = acc->dir[2] = 0;
	}

	if ( usercmd.rightmove != oldCmd.rightmove ) {
		loggedAccel_t	*acc = &loggedAccel[currentLoggedAccel&(NUM_LOGGED_ACCELS-1)];
		currentLoggedAccel++;
		acc->time = gameLocal.time;
		acc->dir[1] = usercmd.rightmove - oldCmd.rightmove;
		acc->dir[0] = acc->dir[2] = 0;
	}

	// freelook centering
	if ( ( usercmd.buttons ^ oldCmd.buttons ) & BUTTON_MLOOK ) {
		centerView.Init( gameLocal.time, 200, viewAngles.pitch, 0 );
	}

	// if we have an active gui, we will unrotate the view angles as
	// we turn the mouse movements into gui events
	idUserInterface *gui = ActiveGui();
	if ( gui && gui != focusUI ) {
		RouteGuiMouse( gui );
	}

	// set the push velocity on the weapon before running the physics
	if ( weapon ) {
		weapon->SetPushVelocity( physicsObj.GetPushedLinearVelocity() );
	}

	EvaluateControls();


// RAVEN BEGIN
// abahr
	if( !noclip && !spectating ) {
		UpdateGravity();
	}
// RAVEN END

	// openQ4 VR: a step about the room walks the body first (single player;
	// multiplayer reports the walk after Move, ReportVRRoomScaleWalk)
	if ( !gameLocal.isMultiplayer ) {
		UpdateVRRoomScale();
	}
	// openQ4: Classic ruleset grappling hook; fixing it before Move lets this frame pull
	UpdateClassicHook();

	Move();
	if ( gameLocal.isMultiplayer ) {
		ReportVRRoomScaleWalk();
	}

	if ( !g_stopTime.GetBool() ) {
 		if ( !noclip && !spectating && ( health > 0 ) && !IsHidden() ) {
 			TouchTriggers();
 		} else if ( spectating && !noclip ) {
			TouchTriggers( &idTrigger_Multi::GetClassType() );
		}

		// not done on clients for various reasons. don't do it on server and save the sound channel for other things
		if ( !gameLocal.isMultiplayer ) {
			if ( g_useDynamicProtection.GetBool() && dynamicProtectionScale < 1.0f && gameLocal.time - lastDmgTime > 500 ) {
				if ( dynamicProtectionScale < 1.0f ) {
					dynamicProtectionScale += 0.05f;
				}
				if ( dynamicProtectionScale > 1.0f ) {
					dynamicProtectionScale = 1.0f;
				}
			}
		}

 		// update GUIs, Items, and character interactions
		UpdateFocus();
 		
 		UpdateLocation();

	 	// update player script
 		UpdateState(); 

		// service animations
		if ( !spectating && !af.IsActive() ) {
    		UpdateConditions();
			UpdateAnimState();
			CheckBlink();
		}

		// clear out our pain flag so we can tell if we recieve any damage between now and the next time we think
		pfl.pain = false;
	}

	if ( !af.IsActive() ) {
		AdjustBodyAngles();
	}

	// calculate the exact bobbed view position, which is used to
	// position the view weapon, among other things
	CalculateFirstPersonView();

	// this may use firstPersonView, or a thirdPeroson / camera view
	CalculateRenderView();

	if ( spectating ) {
		UpdateSpectating();
	} else if ( health > 0 && !gameLocal.inCinematic ) {
		UpdateWeapon();
	}

// openQ4 BEGIN
	UpdateLiquid();
// openQ4 END

	UpdateAir();

	UpdateHud();

	UpdatePowerUps();

	PresentClassicHook();

	UpdateDeathSkin( false );

	UpdateDeathShader( deathStateHitch );

	if( gameLocal.isMultiplayer ) {
		if( clientHead.GetEntity() ) {
			headRenderEnt = clientHead.GetEntity()->GetRenderEntity();
		} else {
			headRenderEnt = NULL;
		}
	} else {
 		if ( head.GetEntity() ) {
 			headRenderEnt = head.GetEntity()->GetRenderEntity();
 		} else {
 			headRenderEnt = NULL;
 		}
	}
 
 	if ( headRenderEnt ) {
		if ( powerUpSkin ) {
			headRenderEnt->customSkin = powerUpSkin;
		} else if ( influenceSkin ) {
 			headRenderEnt->customSkin = influenceSkin;
 		} else {
 			headRenderEnt->customSkin = headSkin;
 		}
 		headRenderEnt->suppressSurfaceInViewID = entityNumber + 1;
 	}

	// always show your own shadow
	if( entityNumber == gameLocal.localClientNum ) {
		renderEntity.suppressLOD = 1;
		if( headRenderEnt ) {
			headRenderEnt->suppressLOD = 1;
		}
	} else {
		renderEntity.suppressLOD = 0;
		if( headRenderEnt ) {
			headRenderEnt->suppressLOD = 0;
		}
	}

	DrawShadow( headRenderEnt );

	// Never cast shadows from our first-person muzzle flash or flashlight.
	const int suppressShadowLightId = weapon ? weapon->GetFirstPersonShadowSuppressLightId() : ( rvWeapon::WPLIGHT_MUZZLEFLASH + 1 ) * 100 + entityNumber;
	renderEntity.suppressShadowInLightID = suppressShadowLightId;
	if ( headRenderEnt ) {
 		headRenderEnt->suppressShadowInLightID = suppressShadowLightId;
  	}

 	if ( !g_stopTime.GetBool() ) {
		if ( !gameLocal.isMultiplayer ) {
			UpdateUnarmedBody();
		}
		UpdateAnimation();
		UpdateMultiplayerVisibilityEffects( headRenderEnt );

		Present();

		LinkCombat();
	}

 	if ( !( thinkFlags & TH_THINK ) ) {
		common->DPrintf( "player %d not thinking?\n", entityNumber );
	}

	if ( g_showEnemies.GetBool() ) {
		idActor *ent;
		int num = 0;
		for( ent = enemyList.Next(); ent != NULL; ent = ent->enemyNode.Next() ) {
			common->DPrintf( "enemy (%d)'%s'\n", ent->entityNumber, ent->name.c_str() );
			gameRenderWorld->DebugBounds( colorRed, ent->GetPhysics()->GetBounds().Expand( 2 ), ent->GetPhysics()->GetOrigin() );
			num++;
		}
		common->DPrintf( "%d: enemies\n", num );
	}

	if ( !inBuyZonePrev )
		inBuyZone = false;

	inBuyZonePrev = false;

	// openQ4: publish the hits landed this frame as a single message.  Hitscan
	// damage is applied from inside UpdateWeapon above, so a whole pellet burst
	// has already been staged by the time we get here.
	if ( gameLocal.isMultiplayer && !gameLocal.isClient ) {
		FlushHitFeedback();
	}
}

/*
==============
idPlayer::CheckInactivity

openQ4 MP-12: g_inactivity. A playing human whose command has not changed for
that many seconds is warned ten seconds ahead, then moved to spectators, or
dropped where the server allows no spectators. Bots, spectators and frozen
play are never counted; ThinkMatchPaused carries the clock across a pause.
==============
*/
void idPlayer::CheckInactivity( const usercmd_t &oldCmd ) {
	if ( !gameLocal.isMultiplayer || gameLocal.isClient || IsFakeClient() || spectating || wantSpectate ||
		botManager.IsBot( entityNumber ) || gameLocal.mpGame.IsArenaCampaignMatch() ) {
		inactivityLastInputTime = gameLocal.time;
		inactivityWarned = false;
		return;
	}
	const int limitMsec = g_inactivity.GetInteger() * 1000;
	const bool changed = usercmd.buttons != oldCmd.buttons || usercmd.forwardmove != oldCmd.forwardmove ||
		usercmd.rightmove != oldCmd.rightmove || usercmd.upmove != oldCmd.upmove || usercmd.impulse != oldCmd.impulse ||
		usercmd.angles[ 0 ] != oldCmd.angles[ 0 ] || usercmd.angles[ 1 ] != oldCmd.angles[ 1 ] || usercmd.angles[ 2 ] != oldCmd.angles[ 2 ];
	if ( limitMsec <= 0 || changed || inactivityLastInputTime <= 0 ) {
		inactivityLastInputTime = gameLocal.time;
		inactivityWarned = false;
		return;
	}
	const mpGameState_t state = gameLocal.mpGame.GetGameState() != NULL ?
		gameLocal.mpGame.GetGameState()->GetMPGameState() : INACTIVE;
	if ( state == GAMEREVIEW || state == NEXTGAME || state == INACTIVE ) {
		inactivityLastInputTime = gameLocal.time;
		return;
	}
	const int idleMsec = gameLocal.time - inactivityLastInputTime;
	const int warnMsec = Max( limitMsec / 2, limitMsec - 10000 );
	if ( idleMsec >= limitMsec ) {
		inactivityLastInputTime = gameLocal.time;
		inactivityWarned = false;
		if ( gameLocal.serverInfo.GetBool( "si_spectators" ) ) {
			gameLocal.mpGame.CenterPrint( -1, "#str_42778", idMultiplayerGame::CPARM_CLIENT, entityNumber );
			// the house idiom for a server-side move: the userinfo path, so
			// wantSpectate, the team menu and every peer agree
			GetUserInfo()->Set( "ui_spectate", "Spectate" );
			wantSpectate = true;
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "updateUI %d\n", entityNumber ) );
		} else {
			// queued: the drop deletes this player, and this is its own Think
			gameLocal.mpGame.QueueClientDrop( entityNumber, "#str_42779" );
		}
		return;
	}
	if ( idleMsec >= warnMsec && !inactivityWarned ) {
		inactivityWarned = true;
		gameLocal.mpGame.CenterPrint( entityNumber, "#str_42777", idMultiplayerGame::CPARM_INT,
			( limitMsec - idleMsec + 999 ) / 1000 );
	}
}

void idPlayer::ThinkMatchPaused( int deltaMsec ) {
	idActor::ThinkMatchPaused( deltaMsec );
	inventory.ShiftMatchTime( deltaMsec );
	if ( weapon != NULL ) {
		weapon->ShiftMatchTime( deltaMsec );
	}

	if ( deltaMsec > 0 ) {
		const int maxInt = 0x7fffffff;
#define SHIFT_PLAYER_TIME( value ) \
		do { if ( ( value ) > 0 ) { ( value ) = ( value ) > maxInt - deltaMsec ? maxInt : ( value ) + deltaMsec; } } while ( 0 )
		SHIFT_PLAYER_TIME( lastSavingThrowTime );
		SHIFT_PLAYER_TIME( lastDmgTime );
		SHIFT_PLAYER_TIME( deathClearContentsTime );
		SHIFT_PLAYER_TIME( nextHealthPulse );
		for ( int index = 0; index < MAX_AMMO; ++index ) {
			SHIFT_PLAYER_TIME( nextAmmoRegenPulse[ index ] );
		}
		SHIFT_PLAYER_TIME( nextArmorPulse );
		SHIFT_PLAYER_TIME( forceScoreBoardTime );
		SHIFT_PLAYER_TIME( spawnedTime );
		SHIFT_PLAYER_TIME( inactivityLastInputTime );
		SHIFT_PLAYER_TIME( minRespawnTime );
		SHIFT_PLAYER_TIME( maxRespawnTime );
		SHIFT_PLAYER_TIME( lastPickupTime );
		SHIFT_PLAYER_TIME( stepUpTime );
		SHIFT_PLAYER_TIME( landTime );
		SHIFT_PLAYER_TIME( weaponSwitchTime );
		SHIFT_PLAYER_TIME( lastAirDamage );
		SHIFT_PLAYER_TIME( demoViewAngleTime );
		SHIFT_PLAYER_TIME( focusTime );
		SHIFT_PLAYER_TIME( focusBracketsTime );
		SHIFT_PLAYER_TIME( overlayHudTime );
		SHIFT_PLAYER_TIME( predictionErrorTime );
		SHIFT_PLAYER_TIME( deathSkinTime );
		SHIFT_PLAYER_TIME( corpseSinkStartTime );
		SHIFT_PLAYER_TIME( powerupEffectTime );
		SHIFT_PLAYER_TIME( lastImpulseTime );
		SHIFT_PLAYER_TIME( lastArenaChange );
		SHIFT_PLAYER_TIME( lastSpectateTeleport );
#undef SHIFT_PLAYER_TIME
		zoomFov.SetStartTime( zoomFov.GetStartTime() + deltaMsec );
		centerView.SetStartTime( centerView.GetStartTime() + deltaMsec );
	}

	if ( gameLocal.usercmds == NULL ) {
		return;
	}

	// Consume the command so button edges cannot queue across a pause.  Only
	// view angles and the scoreboard are observed; movement, impulses, attacks,
	// vehicle input and GUI weapon clicks remain inert.
	usercmd = gameLocal.usercmds[ IsFakeClient() ? MAX_CLIENTS : entityNumber ];
	usercmd.forwardmove = 0;
	usercmd.rightmove = 0;
	usercmd.upmove = 0;
	const int sampledButtons = usercmd.buttons;
	usercmd.buttons &= BUTTON_SCORES;
	usercmd.impulse = 0;
	UpdateViewAngles();
	scoreBoardOpen = ( usercmd.buttons & BUTTON_SCORES ) != 0 || forceScoreBoard;
	CalculateFirstPersonView();
	CalculateRenderView();
	UpdateHud();
	Present();
	oldButtons = sampledButtons;
	oldFlags = usercmd.flags;
}

/*
=================
idPlayer::RouteGuiMouse
=================
*/
void idPlayer::RouteGuiMouse( idUserInterface *gui ) {
 	sysEvent_t ev;
 	const char *command;

	if ( usercmd.mx != oldMouseX || usercmd.my != oldMouseY ) {
 		ev = sys->GenerateMouseMoveEvent( usercmd.mx - oldMouseX, usercmd.my - oldMouseY );
 		command = gui->HandleEvent( &ev, gameLocal.time );
		oldMouseX = usercmd.mx;
		oldMouseY = usercmd.my;
	}
}

/*
===============================================================================

	openq4_testInput

	Scripted input for headless gameplay tests, which must never synthesise
	real input: holds buttons and movement on the local player's usercmd for
	a stretch of game time and can keep the view on an entity. Cheat
	protected and never saved.

===============================================================================
*/

static struct {
	int			startTime;
	int			endTime;
	int			buttons;
	signed char	forwardmove;
	signed char	rightmove;
	signed char	upmove;
	idStr		aimEntity;
	idStr		aimJoint;
	bool		aimEye;
	float		yawRate;		// degrees a second added to the usercmd's angles
	float		pitchRate;
	float		yawOffset;		// what has been added so far
	float		pitchOffset;
	int			impulse;		// sent once, on the test's first frame
	bool		impulsePending;
	int			impulseFlip;	// UCF_IMPULSE_SEQUENCE once an impulse went out: it stays
								// flipped, so the next real usercmd is not another impulse
} openq4TestInput;

// Test input is session-local, never savegame state. In particular, retaining
// its impulse XOR across Restore's flag reset would replay the raw impulse
// (usually weapon 0), and could swallow the next requested weapon selection.
static void ResetOpenQ4TestInput( void ) {
	openq4TestInput.startTime = openq4TestInput.endTime = 0;
	openq4TestInput.impulsePending = false;
	openq4TestInput.impulseFlip = 0;
}

/*
==================
Cmd_OpenQ4TestInput_f

openq4_testInput <msec> [attack] [zoom] [run] [scores] [crouch] [jump]
	[forward|back|right|left <0-127>] [aim|aimEye <entity>] [joint <joint>] [yaw|pitch <degrees a second>]
	[impulse <n>]

yaw and pitch turn the usercmd's angles, as a mouse would, so vehicle turrets
follow them. impulse sends impulse n once (weapon n, in a vehicle too).

openq4_testInput 0 releases everything.
==================
*/
void Cmd_OpenQ4TestInput_f( const idCmdArgs &args ) {
	if ( gameLocal.GetLocalPlayer() == NULL || !gameLocal.CheatsOk( false ) || args.Argc() < 2 ) {
		gameLocal.Printf( "usage: openq4_testInput <msec> [attack] [zoom] [run] [scores] [crouch] [jump] [forward|back|right|left <0-127>] [aim|aimEye <entity>] [joint <joint>] [yaw|pitch <deg/s>] [impulse <n>]\n" );
		return;
	}

	openq4TestInput.startTime = gameLocal.time;
	openq4TestInput.endTime = gameLocal.time + atoi( args.Argv( 1 ) );
	openq4TestInput.buttons = 0;
	openq4TestInput.forwardmove = 0;
	openq4TestInput.rightmove = 0;
	openq4TestInput.upmove = 0;
	openq4TestInput.aimEntity.Clear();
	openq4TestInput.aimJoint.Clear();
	openq4TestInput.aimEye = false;
	openq4TestInput.yawRate = 0.0f;
	openq4TestInput.pitchRate = 0.0f;
	openq4TestInput.yawOffset = 0.0f;
	openq4TestInput.pitchOffset = 0.0f;
	openq4TestInput.impulsePending = false;

	for ( int i = 2; i < args.Argc(); i++ ) {
		const char *arg = args.Argv( i );
		const char *value = i + 1 < args.Argc() ? args.Argv( i + 1 ) : "";
		const signed char amount = (signed char)idMath::ClampInt( 0, 127, atoi( value ) );
		if ( !idStr::Icmp( arg, "attack" ) ) {
			openq4TestInput.buttons |= BUTTON_ATTACK;
		} else if ( !idStr::Icmp( arg, "zoom" ) ) {
			openq4TestInput.buttons |= BUTTON_ZOOM;
		} else if ( !idStr::Icmp( arg, "run" ) ) {
			openq4TestInput.buttons |= BUTTON_RUN;
		} else if ( !idStr::Icmp( arg, "scores" ) ) {
			openq4TestInput.buttons |= BUTTON_SCORES;
		} else if ( !idStr::Icmp( arg, "crouch" ) ) {
			openq4TestInput.upmove = -127;
		} else if ( !idStr::Icmp( arg, "jump" ) ) {
			openq4TestInput.upmove = 127;
		} else if ( !idStr::Icmp( arg, "forward" ) ) {
			openq4TestInput.forwardmove = amount;
			i++;
		} else if ( !idStr::Icmp( arg, "back" ) ) {
			openq4TestInput.forwardmove = -amount;
			i++;
		} else if ( !idStr::Icmp( arg, "right" ) ) {
			openq4TestInput.rightmove = amount;
			i++;
		} else if ( !idStr::Icmp( arg, "left" ) ) {
			openq4TestInput.rightmove = -amount;
			i++;
		} else if ( !idStr::Icmp( arg, "aim" ) || !idStr::Icmp( arg, "aimEye" ) ) {
			openq4TestInput.aimEntity = value;
			openq4TestInput.aimEye = !idStr::Icmp( arg, "aimEye" );
			i++;
		} else if ( !idStr::Icmp( arg, "joint" ) ) {
			openq4TestInput.aimJoint = value;
			i++;
		} else if ( !idStr::Icmp( arg, "yaw" ) ) {
			openq4TestInput.yawRate = atof( value );
			i++;
		} else if ( !idStr::Icmp( arg, "pitch" ) ) {
			openq4TestInput.pitchRate = atof( value );
			i++;
		} else if ( !idStr::Icmp( arg, "impulse" ) ) {
			openq4TestInput.impulse = atoi( value );
			openq4TestInput.impulsePending = true;
			i++;
		} else {
			gameLocal.Printf( "openq4_testInput: unknown input '%s'\n", arg );
		}
	}
}

/*
==================
Cmd_OpenQ4ViewReport_f

openq4_viewReport

Prints the local player's first-person view (a seated gunner's follows the
turret), its field of view and god mode, for headless tests.
==================
*/
void Cmd_OpenQ4ViewReport_f( const idCmdArgs &args ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	if ( player == NULL || !gameLocal.CheatsOk( false ) ) {
		return;
	}
	const renderView_t *view = player->GetRenderView();
	if ( view == NULL ) {
		gameLocal.Printf( "openq4_viewReport: no view\n" );
		return;
	}
	const idAngles angles = view->viewaxis.ToAngles();
	const rvWeapon *weapon = player->weapon;
	// "focus" names the entity whose interactive GUI the crosshair is on, or "none"
	const idEntity *focusGui = player->GetFocusGuiEntity();
	gameLocal.Printf( "openq4_viewReport: %d origin %s angles %s fov %.1f %.1f vehicle %d god %d weapon %s ammo %d clip %d focus %s\n", gameLocal.time,
		view->vieworg.ToString( 1 ), angles.ToString( 1 ), view->fov_x, view->fov_y, player->IsInVehicle() ? 1 : 0, player->godmode ? 1 : 0,
		weapon ? weapon->spawnArgs.GetString( "classname" ) : "none", weapon ? weapon->AmmoAvailable() : -1, weapon ? weapon->AmmoInClip() : -1,
		focusGui != NULL ? focusGui->GetName() : "none" );
}

/*
==================
idPlayer::ApplyTestInput
==================
*/
void idPlayer::ApplyTestInput( void ) {
	if ( gameLocal.GetLocalPlayer() != this ) {
		return;
	}
	usercmd.flags ^= openq4TestInput.impulseFlip;
	if ( gameLocal.time < openq4TestInput.startTime || gameLocal.time >= openq4TestInput.endTime ) {
		return;
	}

	if ( openq4TestInput.impulsePending ) {
		openq4TestInput.impulsePending = false;
		openq4TestInput.impulseFlip ^= UCF_IMPULSE_SEQUENCE;
		usercmd.flags ^= UCF_IMPULSE_SEQUENCE;
		usercmd.impulse = openq4TestInput.impulse;
	}

	usercmd.buttons |= openq4TestInput.buttons;
	if ( openq4TestInput.forwardmove ) {
		usercmd.forwardmove = openq4TestInput.forwardmove;
	}
	if ( openq4TestInput.rightmove ) {
		usercmd.rightmove = openq4TestInput.rightmove;
	}
	if ( openq4TestInput.upmove ) {
		usercmd.upmove = openq4TestInput.upmove;
	}
	if ( openq4TestInput.yawRate || openq4TestInput.pitchRate ) {
		openq4TestInput.yawOffset += openq4TestInput.yawRate * MS2SEC( gameLocal.msec );
		openq4TestInput.pitchOffset += openq4TestInput.pitchRate * MS2SEC( gameLocal.msec );
	}

	if ( openq4TestInput.aimEntity.Length() ) {
		idEntity *target = gameLocal.FindEntity( openq4TestInput.aimEntity );
		if ( target != NULL ) {
			rvVehiclePosition *seat = IsInVehicle() ? vehicleController.GetVehicle()->GetPosition( vehicleController.GetPosition() ) : NULL;
			idVec3 point = openq4TestInput.aimEye && target->IsType( idActor::Type ) ?
				static_cast<idActor *>( target )->GetEyePosition() : target->GetPhysics()->GetAbsBounds().GetCenter();
			if ( openq4TestInput.aimJoint.Length() && target->IsType( idAnimatedEntity::Type ) && target->GetAnimator() ) {
				const jointHandle_t joint = target->GetAnimator()->GetJointHandle( openq4TestInput.aimJoint );
				idMat3 axis;
				if ( joint != INVALID_JOINT ) {
					static_cast<idAnimatedEntity *>( target )->GetJointWorldTransform( joint, gameLocal.time, point, axis );
				}
			}
			idVec3 dir = point - ( seat ? seat->GetEyeOrigin() : GetEyePosition() );
			if ( dir.Normalize() > 0.0f ) {
				if ( seat ) {
					// Turrets consume usercmd angle deltas, not the driver's view.
					// Steer through their normal input, turn-rate and travel limits.
					const idAngles desired = dir.ToAngles();
					const idAngles current = seat->GetEyeAxis().ToAngles();
					const float turn = 90.0f * MS2SEC( gameLocal.msec );
					openq4TestInput.yawOffset += idMath::ClampFloat( -turn, turn, idMath::AngleDelta( desired.yaw, current.yaw ) );
					openq4TestInput.pitchOffset += idMath::ClampFloat( -turn, turn, idMath::AngleDelta( desired.pitch, current.pitch ) );
				} else {
					SetViewAngles( dir.ToAngles() );
				}
			}
		}
	}
	usercmd.angles[ YAW ] += ANGLE2SHORT( openq4TestInput.yawOffset );
	usercmd.angles[ PITCH ] += ANGLE2SHORT( openq4TestInput.pitchOffset );
}

bool idPlayer::CanZoom( void  )
{
	if ( vehicleController.IsDriving() ) {
		rvVehicle * vehicle				= vehicleController.GetVehicle();
		rvVehiclePosition * position	= vehicle ? vehicle->GetPosition( vehicleController.GetPosition() ) : 0;
		rvVehicleWeapon * weapon		= position ? position->GetActiveWeapon() : 0;

		return weapon && weapon->CanZoom();
	}

	return weapon && weapon->CanZoom() && !weapon->IsReloading ( );
}

/*
==================
idPlayer::LookAtKiller
==================
*/
void idPlayer::LookAtKiller( idEntity *inflictor, idEntity *attacker ) {
	idVec3 dir;
	
	if ( attacker && attacker != this ) {
		dir = attacker->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin();
	} else if ( inflictor && inflictor != this ) {
		dir = inflictor->GetPhysics()->GetOrigin() - GetPhysics()->GetOrigin();
	} else {
		dir = viewAxis[ 0 ];
	}

	idAngles ang( 0, dir.ToYaw(), 0 );
	SetViewAngles( ang );
}

/*
==============
idPlayer::Kill
==============
*/
void idPlayer::Kill( bool delayRespawn, bool nodamage ) {
	if ( spectating ) {
		SpectateFreeFly( false );
	} else if ( health > 0 ) {
		godmode = false;
		if ( !g_forceUndying.GetBool() ) {
			undying = false;
		}
		if ( nodamage ) {
			ServerSpectate( true );
			forceRespawn = true;
		} else {
			Damage( this, this, vec3_origin, "damage_suicide", 1.0f, INVALID_JOINT );
			if ( delayRespawn ) {
				forceRespawn = false;
				int delay = spawnArgs.GetFloat( "respawn_delay" );
				minRespawnTime = gameLocal.time + SEC2MS( delay );
				maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
 			}
 		}
	}
}

/*
==================
idPlayer::Killed
==================
*/
void idPlayer::Killed( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location ) {
	float delay;

	assert( !gameLocal.isClient );

	// stop taking knockback once dead
	fl.noknockback = true;
	if ( health < -999 ) {
		health = -999;
	}

	if ( pfl.dead ) {
		pfl.pain = true;
		return;
	}

	// openQ4: Classic ruleset: the hook lets go and any mega health stops draining
	ResetClassicHook( false );
	classicMegaDecayTime = 0;

// squirrel: Mode-agnostic buymenus
	if ( gameLocal.isMultiplayer ) {
		if ( gameLocal.mpGame.IsBuyingAllowedInTheCurrentGameMode() ) {
			if ( gameLocal.mpGame.GetGameState()->GetMPGameState() != WARMUP ) {
				/// Remove the player's armor
				inventory.armor = 0;

				/// Preserve this player's weapons at the state of his death, to be restored on respawn
				carryOverCurrentWeapon = currentWeapon;
				inventory.carryOverWeapons = inventory.weapons;

				if ( attacker ) {
					idPlayer* killer = NULL;
					if ( attacker->IsType( idPlayer::Type ) ) {
						killer = static_cast<idPlayer*>(attacker);
						if ( killer == this ) {
							// Killed by self
							float cashAward = (float) gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerCashAward_killingSelf", 0 );
							killer->GiveCash( cashAward );
						}
						else if ( gameLocal.IsTeamGame() && killer->team == team ) {
							// Killed by teammate
							float cashAward = (float) gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerCashAward_killingTeammate", 0 );
							killer->GiveCash( cashAward );
						} else {
							// Killed by enemy
							float cashAward = (float) gameLocal.mpGame.mpBuyingManager.GetOpponentKillCashAward();
							killer->GiveCash( cashAward );
						}
					}
				}
			}
		}
	}
// RITUAL END

	bool noDrop = false;
	if ( inflictor 
		&& inflictor->IsType( idTrigger_Hurt::GetClassType() ) 
		&& inflictor->spawnArgs.GetBool( "nodrop" ) ) {
		//don't drop weapon or items here, flag auto-returns.
		noDrop = true;
	}

	if ( !g_testDeath.GetBool() && !gameLocal.isMultiplayer ) {
#ifdef _XENON
		playerView.Fade( colorBlack, MAX_RESPAWN_TIME_XEN_SP );
#else
		playerView.Fade( colorBlack, 12000 );
#endif
	}


	pfl.dead = true;
	SetAnimState( ANIMCHANNEL_LEGS, "Legs_Dead", 4 );
	SetAnimState( ANIMCHANNEL_TORSO, "Torso_Dead", 4 );

	animator.ClearAllJoints();

	if ( StartRagdoll() ) {
		pm_modelView.SetInteger( 0 );
		minRespawnTime = gameLocal.time + RAGDOLL_DEATH_TIME;
		maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
	} else {
		// don't allow respawn until the death anim is done
		// g_forcerespawn may force spawning at some later time
		delay = spawnArgs.GetFloat( "respawn_delay" );
		minRespawnTime = gameLocal.time + SEC2MS( delay );
		maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
	}

	// openQ4: while a match is running on overtime the respawn delay grows, so
	// trading deaths stops being a way to stall out the extension.  This is
	// what Quake Live means by "sudden death" - a respawn penalty, not a phase.
	if ( gameLocal.isMultiplayer && !gameLocal.isClient ) {
		int overtimeDelay = gameLocal.mpGame.GetOvertimeRespawnDelay();

		if ( overtimeDelay > 0 ) {
			minRespawnTime = Max( minRespawnTime, gameLocal.time + overtimeDelay );
			maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
		}
	}

	physicsObj.SetMovementType( PM_DEAD );
 	StartSound( "snd_death", SND_CHANNEL_VOICE, 0, false, NULL );
 	StopSound( SND_CHANNEL_BODY2, false );

	fl.takedamage = true;		// can still be gibbed

	if ( weapon ) {					// cnicholson: Fix for crash if player dies while in vehicle
		weapon->OwnerDied();		// get rid of weapon
		if ( !noDrop ) {
			DropWeapon( );				// drop the weapon as an item 
		}
		delete weapon;
	}

	weapon = NULL;
	currentWeapon = -1;

	const idAngles preDeathAngles = viewAngles;
	if ( !g_testDeath.GetBool() ) {
		LookAtKiller( inflictor, attacker );
	}
	if ( gameLocal.isMultiplayer && attacker != NULL && attacker != this ) {
		NoteDeathKiller( attacker, &preDeathAngles );
	}

	if ( gameLocal.isMultiplayer || g_testDeath.GetBool() ) {
		idPlayer *killer = NULL;
		int methodOfDeath = MAX_WEAPONS + isTelefragged;
		if ( !isTelefragged ) {
			const idDeclEntityDef *lastDamageDecl = static_cast<const idDeclEntityDef *>(
				declManager->DeclByIndex( DECL_ENTITYDEF, lastDamageDef, false ) );
			if ( lastDamageDecl ) {
				lastDamageDecl->dict.GetInt( "methodOfDeath", va( "%d", methodOfDeath ), methodOfDeath );
			}
		}
		
		if ( attacker->IsType( idPlayer::Type ) ) {
			killer = static_cast<idPlayer*>(attacker);

			lastKiller = killer;
 			if ( gameLocal.IsTeamGame() && killer->team == team ) {
				// don't worry about team killers
 				lastKiller = NULL;
 			}
			if ( killer == this ) {
				// don't worry about yourself
				lastKiller = NULL;
			}

			if ( !MPGameTypeHasAny( gameLocal.gameType, GTF_FREEZE ) &&
				( health < -20 || killer->PowerUpActive( POWERUP_QUADDAMAGE ) ) ) {
				gibDeath = true;
				gibDir = dir;
				gibsLaunched = false;
				if( gameLocal.isMultiplayer && gameLocal.isListenServer && gameLocal.GetLocalPlayer() && gameLocal.GetLocalPlayer()->GetInstance() == instance ) {
					ClientGib( dir );
				}
			}

			if ( !isTelefragged ) {
				if ( inflictor->IsType( idProjectile::GetClassType() ) ) {
					methodOfDeath = static_cast<idProjectile*>(inflictor)->methodOfDeath;
				} else if ( inflictor->IsType( idPlayer::Type ) ) {
					// hitscan weapon
					methodOfDeath = static_cast<idPlayer*>(inflictor)->GetCurrentWeapon();
				}
			}

			if ( methodOfDeath == -1 ) {
				methodOfDeath = MAX_WEAPONS + isTelefragged;
			}

// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
		} else if ( attacker->IsType( idWorldspawn::GetClassType() ) ) {
// RAVEN END
			if ( lastImpulseTime > gameLocal.time && lastImpulsePlayer ) {
				killer = lastImpulsePlayer;
			}
		}

		gameLocal.mpGame.PlayerDeath( this, killer, methodOfDeath );
	} else {
		physicsObj.SetContents( CONTENTS_CORPSE | CONTENTS_MONSTERCLIP );
	}

	if ( gameLocal.isMultiplayer && gameLocal.IsFlagGameType() ) {
		if ( PowerUpActive( POWERUP_CTF_MARINEFLAG ) ) {
			RemoveClientModel( "mp_ctf_flag_pole" );
			RemoveClientModel( "mp_ctf_marine_flag_world" );
			StopEffect( "fx_ctf_marine_flag_world" );
		} else if ( PowerUpActive( POWERUP_CTF_STROGGFLAG ) ) { 
			RemoveClientModel( "mp_ctf_flag_pole" );
			RemoveClientModel( "mp_ctf_strogg_flag_world" );
			StopEffect( "fx_ctf_strogg_flag_world" );
		} else if ( PowerUpActive( POWERUP_CTF_ONEFLAG ) ) {
			RemoveClientModel( "mp_ctf_one_flag" );
		}

		if( PowerUpActive( POWERUP_CTF_STROGGFLAG ) || PowerUpActive( POWERUP_CTF_MARINEFLAG ) || PowerUpActive( POWERUP_CTF_ONEFLAG ) ) {
			idPlayer* killer = (idPlayer*)attacker;
			if ( killer != NULL && killer->IsType( idPlayer::GetClassType() ) && killer != this ) {
				if ( killer->team != team ) {
					// killing the flag carrier gives killer double cash
					killer->GiveCash( (float) gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerCashAward_killingOpponentFlagCarrier", 0 ) );
				}
			}
			statManager->FlagDropped( this, attacker );
		}
	}

	DropPowerups();

	ClearPowerUps();

	UpdateVisuals();

	// AI sometimes needs to respond to having killed someone.
	// Note: Would it be better to make this a virtual funciton of... something?
	aiManager.RemoveTeammate( this );
	
	isChatting = false;
}

/*
=================
CalcDamagePoints

Calculates how many health and armor points will be inflicted, but
doesn't actually do anything with them.  This is used to tell when an attack
would have killed the player, possibly allowing a "saving throw"
=================
*/
void idPlayer::CalcDamagePoints( idEntity *inflictor, idEntity *attacker, const idDict *damageDef,
							   const float damageScale, const int location, int *health, int *armor ) {
	int		damage;
	int		armorSave;
	float	pDmgScale;

	damageDef->GetInt( "damage", "20", damage );
	damage = GetDamageForLocation( damage, location );

	// optional different damage in team games
	if ( gameLocal.isMultiplayer && gameLocal.IsTeamGame() && damageDef->GetInt( "damage_team" ) ) {
		damage = damageDef->GetInt( "damage_team" );
	}

	idPlayer *player = attacker->IsType( idPlayer::Type ) ? static_cast<idPlayer*>(attacker) : NULL;
	if ( !gameLocal.isMultiplayer ) {
		if ( inflictor != gameLocal.world ) {
			switch ( g_skill.GetInteger() ) {
				case 0: 
					damage = ceil(0.80f*(float)damage);
					break;
				case 2:
					damage *= 1.7f;
					break;
				case 3:
 					damage *= 3.5f;
					break;
				case 4:
					damage *= 5.0f;
					break;
				default:
					//damage *= 1.1f;  reverted to 1.0 for default damage... as per Biessman's request.
					break;
			}	
		}
	}

	damage = ceil(damageScale*(float)damage);

	float actorScale = damageTakenScale;
	if ( attacker->IsType( idActor::GetClassType() ) ) {
		actorScale *= static_cast<idActor *>( attacker )->GetDamageDealtScale();
	}
	if ( actorScale != 1.0f ) {
		damage = ceil( actorScale * (float)damage );
	}

	pDmgScale = damageDef->GetFloat( "playerScale", "1" );
	damage = ceil(pDmgScale*(float)damage);

	// check for completely getting out of the damage
	if ( !damageDef->GetBool( "noGod" ) ) {
		// check for godmode
		if ( godmode ) {
			godmodeDamage += damage;
			damage = 0;
		}
	}

	if ( gameLocal.isMultiplayer ) {
		// reduce damage by handicap, except to self
		if( player && player != this ) {
			damage = ceil(player->handicap*(float)damage);
		}

	}
	// save some from armor
	if ( !damageDef->GetBool( "noArmor" ) && gameLocal.IsClassicRuleset() ) {
		// openQ4: Classic armour stops a share set by its tier, and may stop a hit outright
		armorSave = rvClassicRules::AbsorbDamage( inventory.armorTier, inventory.armor, damage, damageDef->GetBool( "classic_energy" ) );
		damage -= armorSave;
	} else if ( !damageDef->GetBool( "noArmor" ) ) {
		float armor_protection;

 		armor_protection = ( gameLocal.isMultiplayer ) ? g_armorProtectionMP.GetFloat() : g_armorProtection.GetFloat();
		armorSave = ceil( damage * armor_protection );
		if ( armorSave >= inventory.armor ) {
			armorSave = inventory.armor;
		}

 		if ( !damage ) {
 			armorSave = 0;
 		} else if ( armorSave >= damage ) {
 			armorSave = damage - 1;
 			damage = 1;
 		} else {
 			damage -= armorSave;
 		}
	} else {
		armorSave = 0;
	}

 	// check for team damage.  openQ4 MP-26: Horde's fighters share one side
 	// without being a team game, so they are spared each other's fire the same way
 	if ( ( gameLocal.IsTeamGame() || MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) )
 		&& !gameLocal.serverInfo.GetBool( "si_teamDamage" )
 		&& !damageDef->GetBool( "noTeam" )
 		&& player
 		&& player != this		// you get self damage no matter what
 		&& player->team == team ) {
 			damage = 0;
 			// openQ4: the armour save is computed above, before this test, and
 			// idPlayer::Damage subtracts it from inventory.armor unconditionally.
 			// Zeroing only the health component let a team mate silently drain
 			// your armour to nothing with si_teamDamage off.  Self damage still
 			// burns your own armour: this branch never fires for player == this.
 			armorSave = 0;
 	}

	*health = damage;
	*armor = armorSave;
}

/*
============
Damage

this		entity that is being damaged
inflictor	entity that is causing the damage
attacker	entity that caused the inflictor to damage targ
	example: this=monster, inflictor=rocket, attacker=player

dir			direction of the attack for knockback in global space

damageDef	an idDict with all the options for damage effects

inflictor, attacker, dir, and point can be NULL for environmental effects
============
*/
void idPlayer::Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir,
					   const char *damageDefName, const float damageScale, int location ) {
 	idVec3		kick;
 	int			damage;
 	int			armorSave;
 	int			knockback;
 	idVec3		damage_from;
 	float		attackerPushScale;

	float modifiedDamageScale = damageScale;
	
	if ( !gameLocal.isMultiplayer ) {
		if ( inflictor != gameLocal.world ) {
			modifiedDamageScale *= ( 1.0f + gameLocal.GetDifficultyModifier() );
		}
	}

	if ( forwardDamageEnt.IsValid() ) {
		forwardDamageEnt->Damage( inflictor, attacker, dir, damageDefName, modifiedDamageScale, location );
		return;
	}

	// damage is only processed on server
	if ( gameLocal.isClient ) {
		return;
	}
	
 	if ( !fl.takedamage || noclip || spectating || gameLocal.inCinematic ) {
		// If in vehicle let it know that something is trying to hurt the invisible player
		if ( IsInVehicle ( ) ) {
			const idDict *damageDict = gameLocal.FindEntityDefDict( damageDefName, false );
			if ( !damageDict ) {
				gameLocal.Warning( "Unknown damageDef '%s'", damageDefName );
				return;
			}
			
			// If the damage def is marked as a hazard then issue a warning to the vehicle 
			if ( damageDict->GetBool ( "hazard", "0" ) ) {
				vehicleController.GetVehicle()->IssueHazardWarning ( );
			}
		}
		return;
	}

	if ( !inflictor ) {
		inflictor = gameLocal.world;
	}
	if ( !attacker ) {
		attacker = gameLocal.world;
	}

	// MCG: player doesn't take friendly fire damage, except from self!
	if ( !gameLocal.isMultiplayer && attacker != this ) {
		if ( attacker->IsType ( idActor::GetClassType() ) && static_cast<idActor*>(attacker)->team == team ) {
			return;
		}
	}

	const idDeclEntityDef *damageDef = gameLocal.FindEntityDef( damageDefName, false );
	if ( !damageDef ) {
		gameLocal.Warning( "Unknown damageDef '%s'", damageDefName );
		return;
	}

	if ( damageDef->dict.GetBool( "ignore_player" ) ) {
		return;
	}
	// openQ4: MMREX-style non-combative countdown/review: block combat and
	// splash damage while still allowing spawn telefrags to clear overlaps.
	if ( gameLocal.isMultiplayer && gameLocal.mpGame.GetGameState() != NULL &&
		gameLocal.mpGame.GetGameState()->CombatDisabled() &&
		!damageDef->dict.GetBool( "telefrag" ) ) {
		return;
	}
	// Killed() runs synchronously below, so publish the current cause before lethal damage can
	// enter it. Previously environmental deaths inherited the prior hit and became generic dm0.
	lastDamageDef = damageDef->Index();

	if ( damageDef->dict.GetBool( "lightning_damage_effect" ) ) {
		lightningEffects = 0;
		lightningNextTime = gameLocal.GetTime();
	}

	// We pass in damageScale, because this function calculates a modified damageScale 
	// based on g_skill, and we don't want to compensate for skill level twice.
	CalcDamagePoints( inflictor, attacker, &damageDef->dict, damageScale, location, &damage, &armorSave );

	// openQ4: Instagib. Whatever another player lands is lethal and armour
	// saves nothing. A hit that was already worth nothing - a team mate's with
	// team damage off, or one on god mode - stays that way, and the world and
	// your own weapons hurt you exactly as they always do.
	const bool instagibHit = gameLocal.isMultiplayer && gameLocal.mpGame.IsInstagib() &&
		damage > 0 && health > 0 && attacker != this && attacker->IsType( idPlayer::GetClassType() );
	if ( instagibHit ) {
		damage = Max( damage, health );
		armorSave = 0;
	}

	// openQ4: si_selfDamage scales what a player's own weapons do to them, the
	// armour's share included. The push is left alone, so a rocket jump at 0
	// costs nothing and still lifts. A suicide is its own inflictor and is
	// never scaled.
	if ( gameLocal.isMultiplayer && attacker == this && inflictor != this && ( damage > 0 || armorSave > 0 ) ) {
		const float selfDamageScale = rvMPModifiers::SelfDamageScale();
		if ( selfDamageScale != 1.0f ) {
			damage = static_cast<int>( damage * selfDamageScale + 0.5f );
			armorSave = Min( static_cast<int>( armorSave * selfDamageScale + 0.5f ), inventory.armor );
		}
	}

	// openQ4 MP-26: Horde rally spawn protection and Wildcard wave damage rules
	if ( gameLocal.isMultiplayer && !gameLocal.isClient && ( damage > 0 || armorSave > 0 ) ) {
		gameLocal.mpGame.HordeModifyPlayerDamage( this, attacker, damage, armorSave );
	}

	//
	// determine knockback
	//
	damageDef->dict.GetInt( "knockback", "0", knockback );
	if( gameLocal.isMultiplayer && gameLocal.IsTeamGame() ) {
		damageDef->dict.GetInt( "knockback_team", va( "%d", knockback ), knockback );
	}

	knockback *= damageScale;

	if ( knockback != 0 && !fl.noknockback ) {
		if ( !gameLocal.isMultiplayer && attacker == this ) {
			//In SP, no knockback from your own stuff
			knockback = 0;
		} else {
			if ( attacker != this ) {
				attackerPushScale = 1.0f;	
			} else {
				// since default attackerDamageScale is 0.5, default attackerPushScale should be 2
				damageDef->dict.GetFloat( "attackerPushScale", "2", attackerPushScale );
			}
		
			kick = dir;

			kick.Normalize();
 			kick *= g_knockback.GetFloat() * knockback * attackerPushScale / 200.0f;
			// openQ4: si_knockback, the server's scale over every push a player takes
			kick *= rvMPModifiers::KnockbackScale();
			if ( gameLocal.isMultiplayer ) {
				kick *= gameLocal.mpGame.HordeKnockbackScale( this, attacker );
			}
			
			physicsObj.SetLinearVelocity( physicsObj.GetLinearVelocity() + kick );
			if ( gameLocal.isMultiplayer && botManager.IsBot( entityNumber ) ) {
				// A thrown bot may need to fight its fall; see rvBot::RecoverInAir.
				botManager.OnPlayerKnockback( this, kick );
			}
			const int previousKnockback = physicsObj.GetKnockBack();
			// An existing movement timer can refuse the requested interval.

			// set the timer so that the player can't cancel out the movement immediately
			physicsObj.SetKnockBack( idMath::ClampInt( 50, 200, knockback * 2 ) );
			if ( gameLocal.isMultiplayer && bot_debug.GetInteger() >= 2 && botManager.IsBot( entityNumber ) ) {
				// Friendly fire and armour can suppress health damage while the
				// impulse still moves a bot. Keep that cause visible to fall audits.
				// health is what this hit leaves, which an impulse replay restores.
				// Preserve actual post/pre timers, not the requested duration.
				gameLocal.Printf( "BOT_IMPULSE client=%d time=%d attacker=%d damage=%d origin=%s kick=%s velocity=%s def=%s health=%d knock=%d armor=%d armorSave=%d preKnock=%d\n",
					entityNumber, gameLocal.time, attacker->entityNumber, damage, physicsObj.GetOrigin().ToString( 3 ),
					kick.ToString( 3 ), physicsObj.GetLinearVelocity().ToString( 3 ), damageDefName, health - damage,
					physicsObj.GetKnockBack(), inventory.armor - armorSave, armorSave, previousKnockback );
			}

		}
	}
	
	if ( damageDef->dict.GetBool( "burn" ) ) {
		StartSound( "snd_burn", SND_CHANNEL_BODY3, 0, false, NULL );
	} else if ( damageDef->dict.GetBool( "no_air" ) ) {
		if ( !armorSave && health > 0 ) {
			StartSound( "snd_airGasp", SND_CHANNEL_ITEM, 0, false, NULL );
		}
	}

	// give feedback on the player view and audibly when armor is helping
	inventory.armor -= armorSave;

	if ( g_debugDamage.GetInteger() ) {
		gameLocal.Printf( "client:%i health:%i damage:%i armor:%i\n", 
			entityNumber, health, damage, armorSave );
	}

	// openQ4 MP-26: Horde counts the hits its monsters land and applies Wildcard pull effects
	if ( gameLocal.isMultiplayer && !gameLocal.isClient && attacker != NULL && attacker->IsType( idAI::GetClassType() ) ) {
		idAI *aiAttacker = static_cast< idAI * >( attacker );
		const int totalHit = damage + armorSave;
		if ( totalHit > 0 ) {
			gameLocal.mpGame.MonsterHurtPlayer( aiAttacker, this, totalHit );
			gameLocal.mpGame.HordeOnMonsterDamagedPlayer( this, aiAttacker, totalHit );
		}
		// a benchmark's test target counts the hit and takes none of it
		if ( gameLocal.mpGame.HordeTestTargetActive() ) {
			inventory.armor += armorSave;
			armorSave = 0;
			damage = 0;
		}
	}

	// move the world direction vector to local coordinates
	ClientDamageEffects( damageDef->dict, dir, damage, damageDefName );

 	// inform the attacker that they hit someone.
 	// openQ4: in MP, pass combined health + armor damage to player attackers so
 	// Classic 100%-armor-absorbed hits still report feedback while zero-damage
 	// hits (e.g. si_teamDamage 0, spawn protection, godmode) stay silent.
 	int feedbackDamage = ( gameLocal.isMultiplayer && attacker->IsType( idPlayer::GetClassType() ) )
 		? ( damage + armorSave )
 		: damage;
 	attacker->DamageFeedback( this, inflictor, feedbackDamage );
	
	int debugMethodOfDeath = -1;
	if ( inflictor->IsType( idProjectile::GetClassType() ) ) {
		debugMethodOfDeath = static_cast<idProjectile*>(inflictor)->methodOfDeath;
	} else if ( inflictor->IsType( idPlayer::Type ) ) {
		debugMethodOfDeath = static_cast<idPlayer*>(inflictor)->GetCurrentWeapon();
	}
	// openQ4: in multiplayer the body stays damageable after death - fl.takedamage
	// is left alone above - so latch the health from before this hit is applied.
	// Without it every extra pellet of the blast that killed someone reported
	// another kill marker, another damage plum and more damage dealt against a
	// corpse.  idPlayer::DamageFeedback already gates the hit sound this way.
	const int preDamageHealth = health;

	if( gameLocal.isMultiplayer && preDamageHealth > 0 ) {
		idEntity* attacker = NULL;

		int methodOfDeath = -1;
		if ( inflictor->IsType( idProjectile::GetClassType() ) ) {
			methodOfDeath = static_cast<idProjectile*>(inflictor)->methodOfDeath;
			attacker = static_cast<idProjectile*>(inflictor)->GetOwner();
		} else if ( inflictor->IsType( idPlayer::Type ) ) {
			// hitscan weapon
			methodOfDeath = static_cast<idPlayer*>(inflictor)->GetCurrentWeapon();
			attacker = inflictor;
		}

		statManager->Damage( attacker, this, methodOfDeath, damage );

		// openQ4: let the game state score the damage.  Clan Arena and Attack
		// & Defend pay personal score per hundred points of damage dealt
		// rather than per frag, so a support player is not stuck on zero.
		if ( !gameLocal.isClient && gameLocal.mpGame.GetGameState() != NULL &&
			 attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
			gameLocal.mpGame.GetGameState()->PlayerDamage( static_cast< idPlayer * >( attacker ), this, damage, armorSave );
		}

		// openQ4: Vampiric Damage hands the attacker a share of the health this hit takes
		if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
			gameLocal.mpGame.ApplyVampiricDamage( static_cast< idPlayer * >( attacker ), this, damage, preDamageHealth );
		}

		// openQ4: Classic CTF remembers who has been hurting a flag carrier
		if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
			rvClassicRules::NoteDamage( this, static_cast< idPlayer * >( attacker ) );
		}

		// openQ4: floating damage numbers, ported from Quake Live's damage
		// plums.  Quake Live reports the damage the shot was worth, so armour
		// counts towards the number rather than being subtracted from it.
		//
		// The hit flags ride along for the crosshair hit marker: the damage is
		// still to be applied below, so this is the last place that knows both
		// what armour soaked and whether the hit is about to be fatal.
		int hitFlags = 0;
		if ( armorSave > 0 ) {
			hitFlags |= HITFLAG_ARMOR;
		}
		if ( preDamageHealth - damage <= 0 && !undying ) {
			hitFlags |= HITFLAG_KILL;
		}

		// openQ4: hitscan weapons apply damage once per pellet - the shotgun
		// fires eleven - so publishing here would be eleven unreliable
		// messages, eleven hit marker re-arms and eleven jittered plums for
		// one trigger pull.  Hand the hit to the attacker instead; they flush
		// a single accumulated message at the end of their think, which for
		// hitscan is the same frame the pellets were traced in.
		if ( attacker != NULL && attacker->IsType( idPlayer::GetClassType() ) ) {
			static_cast< idPlayer * >( attacker )->AccumulateHitFeedback( this, methodOfDeath, damage + armorSave, hitFlags );
		}
	}
		
// RAVEN BEGIN
// MCG - added damage over time
	if ( !inDamageEvent ) {
		if ( damageDef->dict.GetFloat( "dot_duration" ) ) {
			int endTime;
			if ( damageDef->dict.GetFloat( "dot_duration" ) == -1 ) {
				endTime = -1;
			} else {
				endTime = gameLocal.GetTime() + SEC2MS(damageDef->dict.GetFloat( "dot_duration" ));
			}
			int interval = SEC2MS(damageDef->dict.GetFloat( "dot_interval", "0" ));
			if ( endTime == -1 || gameLocal.GetTime() + interval <= endTime ) {//post it again
				PostEventMS( &EV_DamageOverTime, interval, endTime, interval, inflictor, attacker, dir, damageDefName, damageScale, location );
			}
			if ( damageDef->dict.GetString( "fx_dot", NULL ) ) {
				ProcessEvent( &EV_DamageOverTimeEffect, endTime, interval, damageDefName );
			}
			if ( damageDef->dict.GetString( "snd_dot_start", NULL ) ) {
				StartSound ( "snd_dot_start", SND_CHANNEL_ANY, 0, false, NULL );
			}
		}
	}
// RAVEN END

	// do the damage
	if ( damage > 0 ) {
		if ( !gameLocal.isMultiplayer ) {
			if ( g_useDynamicProtection.GetBool() && g_skill.GetInteger() < 2 ) {
				if ( gameLocal.time > lastDmgTime + 500 && dynamicProtectionScale > 0.25f ) {
					dynamicProtectionScale -= 0.05f;
				}
			}

			if ( dynamicProtectionScale > 0.0f ) {
				damage *= dynamicProtectionScale;
			}
		}

		if ( damage < 1 ) {
			damage = 1;
		}

		int oldHealth = health;
		gameDebugLogDamage( "idPlayer", this, inflictor, attacker, &damageDef->dict, damageDefName, dir, damageScale, location,
			damage, armorSave, oldHealth, oldHealth - damage, debugMethodOfDeath );
		health -= damage;

		GAMELOG_ADD ( va("player%d_damage_taken", entityNumber ), damage );
		GAMELOG_ADD ( va("player%d_damage_%s", entityNumber, damageDefName), damage );

		// Check undying mode
		if ( !damageDef->dict.GetBool( "noGod" ) ) {
			if ( undying ) {
				if ( health < 1 ) {
					health = 1;
				}
			}
		}

		if ( health <= 0 ) {

			if ( health < -999 ) {
				health = -999;
			}

			// openQ4: and an Instagib kill gibs. The hit took exactly the health
			// that was left, so the score, the stats and the damage number stay
			// honest; this takes the body past the gib threshold Killed() and
			// every client test (health < -20), since health is what replicates.
			// Freeze Tag freezes instead of killing, and keeps its body whole.
			if ( instagibHit && !MPGameTypeHasAny( gameLocal.gameType, GTF_FREEZE ) ) {
				health = Min( health, INSTAGIB_GIB_HEALTH );
			}

 			isTelefragged = damageDef->dict.GetBool( "telefrag" );
 
 			lastDmgTime = gameLocal.time;

			Killed( inflictor, attacker, damage, dir, location );

			if ( oldHealth > 0 ) {	
				float pushScale = 1.0f;
				if ( inflictor && inflictor->IsType ( idPlayer::Type ) ) {
					pushScale = static_cast<idPlayer*>(inflictor)->PowerUpModifier ( PMOD_PROJECTILE_DEATHPUSH );
				}
				InitDeathPush ( dir, location, &damageDef->dict, pushScale );
			}			
		} else {
			// force a blink
			blink_time = 0;

			// let the anim script know we took damage
 			pfl.pain = Pain( inflictor, attacker, damage, dir, location );
			if ( !g_testDeath.GetBool() ) {
				lastDmgTime = gameLocal.time;
			}
		}
	} else {
		gameDebugLogDamage( "idPlayer", this, inflictor, attacker, &damageDef->dict, damageDefName, dir, damageScale, location,
			damage, armorSave, health, health, debugMethodOfDeath );
 		// don't accumulate impulses
		if ( af.IsLoaded() ) {
			// clear impacts
			af.Rest();

			// physics is turned off by calling af.Rest()
			BecomeActive( TH_PHYSICS );
		}
	}

	lastDamageDir = dir;
	lastDamageDir.Normalize();
	lastDamageLocation = location;

	// Give server-side bots the same concrete information a player gets from
	// the hit reaction: who caused it and from which direction.  This avoids
	// omniscient scans while allowing a sustained attack to trigger one timely
	// dodge instead of continually postponing it through lastDmgTime.
	if ( gameLocal.isMultiplayer && !gameLocal.isClient && damage > 0 ) {
		botManager.OnPlayerDamaged( this, attacker, damage, dir );
	} else if ( gameLocal.isMultiplayer && !gameLocal.isClient && armorSave > 0 ) {
		botManager.OnPlayerDamaged( this, attacker, armorSave, dir );
	}
}

/*
=====================
idPlayer::CanPlayImpactEffect 
=====================
*/
bool idPlayer::CanPlayImpactEffect( idEntity* attacker, idEntity* target ) 
{
	if ( !gameLocal.isMultiplayer && attacker != NULL && target != NULL && attacker->IsType( idAI::GetClassType()) && target->IsType( idPlayer::GetClassType())) 
	{
		// don't display impact effects when marines on our team shoot us...
		idPlayer	*player = static_cast<idPlayer *>( target );
		idAI		*ai		= static_cast<idAI *>( attacker );
		if ( player->team == ai->team )
		{
			return false;
		}
	}

	return idAFEntity_Base::CanPlayImpactEffect( attacker, target );
}

/*
=====================
idPlayer::AddDamageEffect
=====================
*/
void idPlayer::AddDamageEffect( const trace_t &collision, const idVec3 &velocity, const char *damageDefName, idEntity* inflictor ) {
	if( gameLocal.isMultiplayer ) {
		if( !gameLocal.serverInfo.GetBool( "si_teamDamage" ) && inflictor && inflictor->IsType( idPlayer::GetClassType() ) &&
			gameLocal.PlayersShareSide() && static_cast<idPlayer *>( inflictor )->team == team ) {
			return;
		}
	}

	idActor::AddDamageEffect ( collision, velocity, damageDefName, inflictor );
}

/*
===========
idPlayer::Teleport
============
*/
void idPlayer::Teleport( const idVec3 &origin, const idAngles &angles, idEntity *destination ) {
	// A teleport is a discontinuity, so every position lag compensation recorded for this
	// player is now a lie about where they could have been shot.  Teleport does not route
	// through SpawnToPoint, which was the only invalidation site.
	if ( gameLocal.isServer && gameLocal.isMultiplayer ) {
		gameLocal.InvalidateMPLagCompensationHistory( entityNumber );
	}
 	idVec3 org;
 
	// openQ4: Classic ruleset: a teleport takes the player away from whatever the hook holds,
	// and a pull left in place would drag them straight back across the map.
	ResetClassicHook( false );

 	if ( weapon ) {
 		weapon->LowerWeapon();
 	}
 
	if ( !spectating ) {
		SetOrigin( origin + idVec3( 0, 0, CM_CLIP_EPSILON ) );
	} else {
		SetOrigin( origin + idVec3( 0, 0, CM_CLIP_EPSILON ) + idVec3( 0, 0, SPECTATE_RAISE ) );
	}
 	if ( !gameLocal.isMultiplayer && GetFloorPos( 16.0f, org ) ) {
 		SetOrigin( org );
 	}

 	// clear the ik heights so model doesn't appear in the wrong place
 	walkIK.EnableAll();

	GetPhysics()->SetLinearVelocity( vec3_origin );
	SetViewAngles( angles );

	legsYaw = 0.0f;
	idealLegsYaw = 0.0f;
	oldViewYaw = viewAngles.yaw;
	leanVelocity = vec3_zero;

 	if ( gameLocal.isMultiplayer ) {
 		playerView.Flash( colorWhite, 140 );
 	}

	// don't do any smoothing with this snapshot
	predictedFrame = gameLocal.framenum;
	remotePredictedTics = 0;

	UpdateVisuals();

 	teleportEntity = destination;

	if ( !gameLocal.isClient && !noclip && !spectating ) {
 		if ( gameLocal.isMultiplayer ) {
 			// kill anything at the new position or mark for kill depending on immediate or delayed teleport
 			gameLocal.KillBox( this, destination != NULL );
 		} else {
 			// kill anything at the new position
 			gameLocal.KillBox( this, true );
 		}
	}
}

/*
====================
idPlayer::SetPrivateCameraView
====================
*/
void idPlayer::SetPrivateCameraView( idCamera *camView ) {
	privateCameraView = camView;
	if ( camView ) {
		StopFiring();
		Hide();
	} else {
		if ( !spectating ) {
			Show();
		}
	}
}

/*
====================
idPlayer::DefaultFov

Returns the base FOV
====================
*/
float idPlayer::DefaultFov( void ) const {
	float fov;

	fov = g_fov.GetFloat();
	if ( gameLocal.isMultiplayer ) {
		if ( fov < 90.0f ) {
			return 90.0f;
		} else if ( fov > 175.0f ) {
			return 175.0f;
		}
	} else {
		// a map script's g_fov (see idThread::Event_SetCvar), kept with the
		// spawn args so a savegame carries it, cached transiently to avoid
		// per-frame dictionary lookups
		fov += cachedScriptFovOffset;
	}

	return fov;
}

/*
====================
idPlayer::CalcFov

Fixed fov at intermissions, otherwise account for fov variable and zooms.
====================
*/
float idPlayer::CalcFov( bool honorZoom ) {
	float fov;

	if ( fxFov ) {
		return DefaultFov() + 10.0f + idMath::Cos( ( gameLocal.time + 2000 ) * 0.01 ) * 10.0f;
	}

	if ( influenceFov ) {
		return influenceFov;
	}

	if ( vehicleController.IsDriving() ) {
		rvVehicle * vehicle				= vehicleController.GetVehicle();
		rvVehiclePosition * position	= vehicle ? vehicle->GetPosition( vehicleController.GetPosition() ) : 0;
		rvVehicleWeapon * weapon		= position ? position->GetActiveWeapon() : 0;

		if ( zoomFov.IsDone( gameLocal.time ) ) {
			fov = ( honorZoom && zoomed && weapon != NULL && weapon->GetZoomFov() > 0 )
				? Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) )
				: DefaultFov();
		} else {
			fov = zoomFov.GetCurrentValue( gameLocal.time );
		}
		if ( vehicle ) {
			fov += vehicle->GetFovOffset();
		}
	} else {
		if ( zoomFov.IsDone( gameLocal.time ) ) {
			fov = ( honorZoom && zoomed && weapon != NULL && weapon->GetZoomFov() > 0 )
				? Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) )
				: DefaultFov();
		} else {
			fov = zoomFov.GetCurrentValue( gameLocal.time );
		}
	}

	// bound normal viewsize
	if ( fov < 1 ) {
		fov = 1;
	} else if ( fov > 179 ) {
		fov = 179;
	}

	return fov;
}

/*
==============
idPlayer::GunTurningOffset

generate a rotational offset for the gun based on the view angle
history in loggedViewAngles
==============
*/
idAngles idPlayer::GunTurningOffset( void ) {
	idAngles	a;

	a.Zero();

	if ( gameLocal.framenum < NUM_LOGGED_VIEW_ANGLES ) {
		return a;
	}

	idAngles current = loggedViewAngles[ gameLocal.framenum & (NUM_LOGGED_VIEW_ANGLES-1) ];

	idAngles	av, base;
	int weaponAngleOffsetAverages;
	float weaponAngleOffsetScale, weaponAngleOffsetMax;

	weapon->GetAngleOffsets( &weaponAngleOffsetAverages, &weaponAngleOffsetScale, &weaponAngleOffsetMax );

	av = current;

	// calcualte this so the wrap arounds work properly
	for ( int j = 1 ; j < weaponAngleOffsetAverages ; j++ ) {
		idAngles a2 = loggedViewAngles[ ( gameLocal.framenum - j ) & (NUM_LOGGED_VIEW_ANGLES-1) ];

		idAngles delta = a2 - current;

		if ( delta[1] > 180 ) {
			delta[1] -= 360;
		} else if ( delta[1] < -180 ) {
			delta[1] += 360;
		}

		av += delta * ( 1.0f / weaponAngleOffsetAverages );
	}

	a = ( av - current ) * weaponAngleOffsetScale;

	for ( int i = 0 ; i < 3 ; i++ ) {
		if ( a[i] < -weaponAngleOffsetMax ) {
			a[i] = -weaponAngleOffsetMax;
		} else if ( a[i] > weaponAngleOffsetMax ) {
			a[i] = weaponAngleOffsetMax;
		}
	}

	return a;
}

/*
==============
idPlayer::GunAcceleratingOffset

generate a positional offset for the gun based on the movement
history in loggedAccelerations
==============
*/
idVec3	idPlayer::GunAcceleratingOffset( void ) {
	idVec3	ofs;
	float	weaponOffsetTime;
	float	weaponOffsetScale;

	ofs.Zero();

	weapon->GetTimeOffsets( &weaponOffsetTime, &weaponOffsetScale );

	int stop = currentLoggedAccel - NUM_LOGGED_ACCELS;
	if ( stop < 0 ) {
		stop = 0;
	}
	for ( int i = currentLoggedAccel-1 ; i > stop ; i-- ) {
		loggedAccel_t	*acc = &loggedAccel[i&(NUM_LOGGED_ACCELS-1)];

		float	f;
		float	t = gameLocal.time - acc->time;
		if ( t >= weaponOffsetTime ) {
			break;	// remainder are too old to care about
		}

		f = t / weaponOffsetTime;
		f = ( idMath::Cos( f * 2.0f * idMath::PI ) - 1.0f ) * 0.5f;
		ofs += f * weaponOffsetScale * acc->dir;
	}

	return ofs;
}

/*
==============
idPlayer::CalculateViewWeaponPos

Calculate the bobbing position of the view weapon
==============
*/
void idPlayer::CalculateViewWeaponPos( idVec3 &origin, idMat3 &axis, const idVec3 *viewOriginOverride, const idMat3 *viewAxisOverride ) {
	float		scale;
	float		fracsin;
	idAngles	angles;
	int			delta;

	// CalculateRenderView must have been called first
	const idVec3 &viewOrigin = ( viewOriginOverride != NULL ) ? *viewOriginOverride : firstPersonViewOrigin;
	const idMat3 &viewAxis = ( viewAxisOverride != NULL ) ? *viewAxisOverride : firstPersonViewAxis;

	// the constant was -0.2 in quake3, but -.1 seems closest to the same visual effect in quake4
	// (multiplayer only; single player keeps the gun where the weapon def puts it)
	float fovOffset = 0; 
	float curfov = g_fov.GetFloat();
	if ( gameLocal.isMultiplayer && g_weaponFovEffect.GetBool() && curfov > 90.0f )
		fovOffset = -0.1f * ( curfov - 90.0f );

	// these cvars are just for hand tweaking before moving a value to the weapon def
	idVec3	gunpos( g_gun_x.GetFloat() + cl_gun_x.GetFloat(),
					g_gun_y.GetFloat() + cl_gun_y.GetFloat(),
					g_gun_z.GetFloat() + cl_gun_z.GetFloat() + fovOffset );
	
	const idPlayer* player = gameLocal.GetLocalPlayer();
	if (player && (this == player || player->spectating && player->spectator == this->entityNumber) ) {
		gunpos += weapon->GetViewModelOffset();
	} else {
		gunpos = weapon->GetViewModelOffset();
	}


	// as the player changes direction, the gun will take a small lag
	idVec3	gunOfs = GunAcceleratingOffset();
	origin = viewOrigin + ( gunpos + gunOfs ) * viewAxis;

	// on odd legs, invert some angles
	if ( noclip || 1 ) {
		scale = 0;
	} else if ( bobCycle & 128 ) {
		scale = -xyspeed;
	} else {
		scale = xyspeed;
	}

	// gun angles from bobbing
	angles.roll		= scale * bobfracsin * 0.005f + g_gun_roll.GetFloat();
	angles.yaw		= scale * bobfracsin * 0.01f + g_gun_yaw.GetFloat();
	angles.pitch	= xyspeed * bobfracsin * 0.005f + g_gun_pitch.GetFloat();
	
	angles += weapon->GetViewModelAngles();

	// gun angles from turning
 	if ( gameLocal.isMultiplayer ) {
 		idAngles offset = GunTurningOffset();
 		offset *= g_mpWeaponAngleScale.GetFloat();
 		angles += offset;
 	} else {
 		angles += GunTurningOffset();
 	}   

	idVec3 gravity = physicsObj.GetGravityNormal();

// RAVEN BEGIN
// abahr: when looking down, really large deflections cause back of weapons to show
	float landChangeFrac = idMath::Lerp( 0.25f, 0.05f, viewAngles.ToForward() * gravity);
// RAVEN ABAHR

	// drop the weapon when landing after a jump / fall
	delta = gameLocal.time - landTime;
	if ( delta < LAND_DEFLECT_TIME ) {
// RAVEN BEGIN
// abahr: changed to use landChangeFrac
		origin -= gravity * ( landChange*landChangeFrac * delta / LAND_DEFLECT_TIME );
	} else if ( delta < LAND_DEFLECT_TIME + LAND_RETURN_TIME ) {
		origin -= gravity * ( landChange*landChangeFrac * (LAND_DEFLECT_TIME + LAND_RETURN_TIME - delta) / LAND_RETURN_TIME );
// RAVEN END
	}

	// speed sensitive idle drift
	if ( !noclip ) {
		scale = xyspeed * 0.5f + 40.0f;
		fracsin = scale * idMath::Sin( MS2SEC( gameLocal.time ) ) * 0.01f;
		angles.roll		+= fracsin;
		angles.yaw		+= fracsin;
		angles.pitch	+= fracsin;
	}

	axis = angles.ToMat3() * viewAxis;
}

/*
===============
idPlayer::OffsetThirdPersonVehicleView
===============
*/
// RAVEN BEGIN
// jnewquist: option to avoid clipping against world
void idPlayer::OffsetThirdPersonVehicleView( bool clip ) {
// RAVEN END
	idVec3			view;
	idVec3			focusAngles;
	trace_t			trace;
	idVec3			focusPoint;
	float			focusDist;
	idVec3			origin;
	idAngles		angles, angles2;
	idEntity*		vehicle;

	assert ( IsInVehicle ( ) );
	
	vehicle = vehicleController.GetVehicle();

	origin = vehicle->GetRenderEntity()->origin;
	angles = vehicle->GetRenderEntity()->axis.ToAngles();
	
	angles.yaw += pm_thirdPersonAngle.GetFloat();
	angles.pitch += 25.0f;

//	angles.pitch += viewAngles.pitch;
//	angles.yaw += viewAngles.yaw;

	focusPoint = origin + angles.ToForward() * THIRD_PERSON_FOCUS_DISTANCE;
	view = origin;
// RAVEN BEGIN
// abahr: taking into account gravity
	view += physicsObj.GetGravityAxis()[2] * 8.0f;
// RAVEN END

	renderView->viewaxis = angles.ToMat3() * physicsObj.GetGravityAxis();

	float speed = vehicle->GetPhysics()->GetLinearVelocity() * 
				  vehicle->GetPhysics()->GetAxis()[0];

	speed = idMath::Fabs( speed );
	speed *= pm_vehicleCameraSpeedScale.GetFloat();
	if( speed > pm_vehicleCameraScaleMax.GetFloat() ) 
	{
		speed = pm_vehicleCameraScaleMax.GetFloat();
	}

	vehicleCameraDist += ( MS2SEC( gameLocal.GetMSec() ) * ( ( pm_vehicleCameraMinDist.GetFloat() + speed ) - vehicleCameraDist ) );

	view -= vehicleCameraDist * renderView->viewaxis[ 0 ];

// RAVEN BEGIN
// jnewquist: option to avoid clipping against world
 	if ( clip ) {
		// trace a ray from the origin to the viewpoint to make sure the view isn't
		// in a solid block.  Use an 8 by 8 block to prevent the view from near clipping anything
		const idVec3 clip_mins( -4.0f, -4.0f, -4.0f );
		const idVec3 clip_maxs( 4.0f, 4.0f, 4.0f );
		const idBounds clip_bounds( clip_mins, clip_maxs );
		idClipModel clipBounds( clip_bounds );// We clip when using a tram gun in the tram car
// ddynerman: multiple clip worlds
		gameLocal.Translation( this, trace, origin, view, &clipBounds, vehicle->GetPhysics()->GetAxis(), MASK_SOLID, vehicle, vehicle->GetBindMaster() ); 
		if ( trace.fraction != 1.0 ) 
		{
			view = trace.endpos;
// abahr: taking into account gravity
			view += physicsObj.GetGravityAxis()[2] * ( 1.0f - trace.fraction ) * 32;

			// try another trace to this position, because a tunnel may have the ceiling
			// close enough that this is poking out
// ddynerman: multiple clip worlds
			gameLocal.Translation( this, trace, origin, view, &clipBounds, vehicle->GetPhysics()->GetAxis(), MASK_SOLID, vehicle, vehicle->GetBindMaster() ); 
			view = trace.endpos;
		}
	}
// RAVEN END

	// select pitch to look at focus point from vieword
	focusPoint -= view;
	focusDist = idMath::Sqrt( focusPoint[0] * focusPoint[0] + focusPoint[1] * focusPoint[1] );
	if ( focusDist < 1 ) 
	{
		focusDist = 1;	// should never happen
	}

	angles.pitch = - RAD2DEG( idMath::ATan( focusPoint.z, focusDist ) );

	renderView->vieworg = view;
	renderView->viewaxis = angles.ToMat3() * physicsObj.GetGravityAxis();
	renderView->viewID = 0;
}

/*
===============
idPlayer::OffsetThirdPersonView
===============
*/
void idPlayer::OffsetThirdPersonView( float angle, float range, float height, bool clip ) {
	idVec3			view;
	idVec3			focusAngles;
	trace_t			trace;
	idVec3			focusPoint;
	float			focusDist;
	float			forwardScale, sideScale;
	idVec3			origin;
	idAngles		angles;
	idMat3			axis;
	idBounds		bounds;

	angles = viewAngles;
	GetViewPos( origin, axis );

	if ( angle ) {
		angles.pitch = 0.0f;
	}

	if ( angles.pitch > 45.0f ) {
		angles.pitch = 45.0f;		// don't go too far overhead
	}

	focusPoint = origin + angles.ToForward() * THIRD_PERSON_FOCUS_DISTANCE;
	focusPoint.z += height;
	view = origin;
// RAVEN BEGIN
// abahr: taking into account gravity
	view += physicsObj.GetGravityAxis()[2] * (8.0f + height);
// RAVEN END

	angles.pitch *= 0.5f;
	renderView->viewaxis = angles.ToMat3() * physicsObj.GetGravityAxis();

	idMath::SinCos( DEG2RAD( angle ), sideScale, forwardScale );
	view -= range * forwardScale * renderView->viewaxis[ 0 ];
	view += range * sideScale * renderView->viewaxis[ 1 ];

 	if ( clip ) {
 		// trace a ray from the origin to the viewpoint to make sure the view isn't
 		// in a solid block.  Use an 8 by 8 block to prevent the view from near clipping anything
 		bounds = idBounds( idVec3( -4, -4, -4 ), idVec3( 4, 4, 4 ) );
// RAVEN BEGIN
// ddynerman: multiple clip worlds
		gameLocal.TraceBounds( this, trace, origin, view, bounds, MASK_SOLID, this );
// RAVEN END
 		if ( trace.fraction != 1.0f ) {
 			view = trace.endpos;
// RAVEN BEGIN
// abahr: taking into account gravity
 			view += physicsObj.GetGravityAxis()[2] * ( 1.0f - trace.fraction ) * 32.0f;
// RAVEN END
   
 			// try another trace to this position, because a tunnel may have the ceiling
 			// close enough that this is poking out
// RAVEN BEGIN
// ddynerman: multiple clip worlds
			gameLocal.TraceBounds( this, trace, origin, view, bounds, MASK_SOLID, this );
// RAVEN END
 			view = trace.endpos;
 		}
   	}
   

	// select pitch to look at focus point from vieword
	focusPoint -= view;
	focusDist = idMath::Sqrt( focusPoint[0] * focusPoint[0] + focusPoint[1] * focusPoint[1] );
	if ( focusDist < 1.0f ) {
		focusDist = 1.0f;	// should never happen
	}

	angles.pitch = - RAD2DEG( idMath::ATan( focusPoint.z, focusDist ) );
	angles.yaw -= angle;

	renderView->vieworg = view;
	renderView->viewaxis = angles.ToMat3() * physicsObj.GetGravityAxis();
	renderView->viewID = 0;
}

/*
===============
idPlayer::FollowCameraMode

openQ4: the view the local client draws this player with. First person unless
the local player is a spectator following them with a third-person or chase
view selected, or this is the local player's own death with g_deathCamera set.
All of it is presentation: a following spectator's snapshot is built from the
followed player's position whichever view draws it, and the cameras stay
within reach of that position, clipped against the world.
===============
*/
idPlayer::followCamera_t idPlayer::FollowCameraMode( void ) const {
	if ( !gameLocal.isMultiplayer || spectating || IsInVehicle() ) {
		return FOLLOW_CAMERA_FIRST;
	}
	const idPlayer *local = gameLocal.GetLocalPlayer();
	if ( local == NULL ) {
		return FOLLOW_CAMERA_FIRST;
	}
	if ( local == this ) {
		return ( health <= 0 && g_deathCamera.GetBool() ) ? FOLLOW_CAMERA_DEATH : FOLLOW_CAMERA_FIRST;
	}
	if ( !local->spectating || local->spectator != entityNumber ) {
		return FOLLOW_CAMERA_FIRST;
	}
	switch ( g_spectatorFollowView.GetInteger() ) {
		case 1:		return FOLLOW_CAMERA_THIRD;
		case 2:		return FOLLOW_CAMERA_CHASE;
		default:	return FOLLOW_CAMERA_FIRST;
	}
}

/*
===============
idPlayer::OffsetChaseCameraView

openQ4: a camera that looks at this player from `range` away along `look`,
pulled in where the world is in the way. The chase view passes the spectator's
own view angles, so the spectator orbits the player they follow.
===============
*/
void idPlayer::OffsetChaseCameraView( const idAngles &look, float range, float height ) {
	const idMat3 &gravityAxis = physicsObj.GetGravityAxis();
	idVec3 focus = GetEyePosition();
	if ( health <= 0 ) {
		// the dead view height sits on the floor; look at the body instead
		focus += gravityAxis[2] * 16.0f;
	}
	focus += gravityAxis[2] * height;

	idAngles angles = look;
	angles.roll = 0.0f;
	angles.pitch = idMath::ClampFloat( -80.0f, 80.0f, angles.pitch );
	const idMat3 axis = angles.ToMat3() * gravityAxis;
	idVec3 view = focus - axis[0] * range;

	// an 8 unit box keeps the near plane out of whatever stopped the camera
	trace_t trace;
	const idBounds bounds( idVec3( -4.0f, -4.0f, -4.0f ), idVec3( 4.0f, 4.0f, 4.0f ) );

	// openQ4: the raised focus is clipped too. The pull-back below started from
	// it unchecked, so under a low ceiling it began inside the brush and the
	// camera stayed there. Rise from the middle of the player's own box, which
	// is clear space, up to the focus.
	const idVec3 bodyCenter = GetPhysics()->GetAbsBounds().GetCenter();
	gameLocal.TraceBounds( this, trace, bodyCenter, focus, bounds, MASK_SOLID, this );
	if ( trace.fraction < 1.0f ) {
		focus = trace.endpos;
		view = focus - axis[0] * range;
	}

	gameLocal.TraceBounds( this, trace, focus, view, bounds, MASK_SOLID, this );
	if ( trace.fraction < 1.0f ) {
		view = trace.endpos;
	}

	renderView->vieworg = view;
	renderView->viewaxis = axis;
	renderView->viewID = 0;
}

/*
===============
idPlayer::GetEyePosition
===============
*/
idVec3 idPlayer::GetEyePosition( void ) const {
	idVec3 org;
 
	if ( WantSmoothing() ) {
		org = predictedOrigin;
	} else {
		org = GetPhysics()->GetOrigin();
	}

	return org + ( GetPhysics()->GetGravityNormal() * -eyeOffset.z );
}

/*
==================
idPlayer::ResetDeathKillerFocus
==================
*/
void idPlayer::ResetDeathKillerFocus( void ) {
	deathFocusKiller = NULL;
	deathFocusStartTime = -1;
	deathFocusLastUpdateTime = -1;
	deathFocusTarget.Zero();
	deathFocusDofTarget.Zero();
	deathFocusAngles.Zero();
	deathFocusHasTarget = false;
	deathFocusAnglesInit = false;
}

static idVec3 DeathFocusAimPoint( const idEntity *entity ) {
	if ( entity == NULL ) {
		return vec3_origin;
	}
	if ( entity->IsType( idPlayer::Type ) ) {
		const idPlayer *other = static_cast< const idPlayer * >( entity );
		return other->GetEyePosition() + other->GetPhysics()->GetGravityNormal() * 10.0f;
	}
	return entity->GetPhysics()->GetAbsBounds().GetCenter();
}

/*
==================
idPlayer::NoteDeathKiller

openQ4: record the MP killer for presentation-only camera focus, brief follow,
and depth-of-field tracking without altering network snapshots or gameplay.
==================
*/
void idPlayer::NoteDeathKiller( idEntity *killer, const idAngles *initialAngles ) {
	if ( !gameLocal.isMultiplayer || killer == NULL || killer == this ) {
		return;
	}
	if ( deathFocusKiller.GetEntity() == killer && deathFocusStartTime >= 0 ) {
		return;
	}
	deathFocusKiller = killer;
	deathFocusStartTime = gameLocal.time;
	deathFocusLastUpdateTime = gameLocal.time;
	deathFocusTarget = DeathFocusAimPoint( killer );
	deathFocusDofTarget = deathFocusTarget;
	deathFocusHasTarget = true;
	const idAngles startAng = initialAngles != NULL ? *initialAngles : viewAngles;
	deathFocusAngles.Set( idMath::ClampFloat( -60.0f, 60.0f, idMath::AngleNormalize180( startAng.pitch ) ),
		idMath::AngleNormalize180( startAng.yaw ), 0.0f );
	deathFocusAnglesInit = true;
}

/*
==================
idPlayer::HasDeathKillerFocus
==================
*/
bool idPlayer::HasDeathKillerFocus( void ) const {
	if ( !gameLocal.isMultiplayer || health > 0 || spectating || !deathFocusHasTarget || !deathFocusAnglesInit ) {
		return false;
	}
	if ( vrSystem != NULL && vrSystem->IsActive() && gameLocal.GetLocalPlayer() == this ) {
		return false;
	}
	return true;
}

/*
==================
idPlayer::GetDeathKillerFocus
==================
*/
bool idPlayer::GetDeathKillerFocus( idVec3 &target ) const {
	if ( !gameLocal.isMultiplayer || health > 0 || spectating || !deathFocusHasTarget ) {
		return false;
	}
	target = deathFocusDofTarget;
	return true;
}

/*
==================
idPlayer::UpdateDeathKillerFocus
==================
*/
void idPlayer::UpdateDeathKillerFocus( void ) {
	if ( !gameLocal.isMultiplayer || health > 0 || spectating ) {
		if ( deathFocusStartTime >= 0 || deathFocusHasTarget ) {
			ResetDeathKillerFocus();
		}
		return;
	}
	if ( !deathFocusHasTarget ) {
		return;
	}
	const bool localOrDemo = ( gameLocal.GetLocalPlayer() == this ) ||
		( gameLocal.GetDemoState() == DEMO_PLAYING && gameLocal.GetDemoFollowClient() == entityNumber );
	if ( !localOrDemo ) {
		return;
	}
	if ( deathFocusStartTime < 0 || gameLocal.time < deathFocusStartTime ) {
		deathFocusStartTime = gameLocal.time;
		deathFocusLastUpdateTime = gameLocal.time;
	}

	const float dt = deathFocusLastUpdateTime < 0 || gameLocal.time < deathFocusLastUpdateTime ? 0.0f :
		Min( gameLocal.time - deathFocusLastUpdateTime, 100 ) * 0.001f;
	deathFocusLastUpdateTime = gameLocal.time;

	const float elapsed = ( gameLocal.time - deathFocusStartTime ) * 0.001f;
	static const float MP_DEATH_FOLLOW_FULL_SEC = 1.05f;
	static const float MP_DEATH_FOLLOW_END_SEC = 1.75f;
	const float fadeT = idMath::ClampFloat( 0.0f, 1.0f,
		( elapsed - MP_DEATH_FOLLOW_FULL_SEC ) / ( MP_DEATH_FOLLOW_END_SEC - MP_DEATH_FOLLOW_FULL_SEC ) );
	const float followWeight = 1.0f - fadeT * fadeT * ( 3.0f - 2.0f * fadeT );

	const idVec3 eyeOrigin = GetEyePosition();
	idEntity *killer = deathFocusKiller.GetEntity();
	bool killerAliveAndPresent = killer != NULL && killer != this && !killer->IsHidden();
	if ( killerAliveAndPresent && killer->IsType( idPlayer::Type ) ) {
		const idPlayer *killerPlayer = static_cast< const idPlayer * >( killer );
		if ( killerPlayer->spectating || killerPlayer->health <= 0 || killerPlayer->GetInstance() != instance ) {
			killerAliveAndPresent = false;
		}
	}

	if ( killerAliveAndPresent ) {
		const idVec3 candidate = DeathFocusAimPoint( killer );
		const bool teleported = ( candidate - deathFocusDofTarget ).LengthSqr() > Square( 320.0f );
		if ( !teleported ) {
			trace_t tr;
			gameLocal.TracePoint( this, tr, eyeOrigin, candidate, MASK_OPAQUE, this );
			const bool visible = ( tr.fraction >= 0.96f || tr.c.entityNum == killer->entityNumber );
			if ( visible ) {
				if ( followWeight > 0.001f ) {
					deathFocusTarget = candidate;
					deathFocusDofTarget = candidate;
				} else {
					// After the brief camera follow settles, keep DoF focus on
					// the killer only while they remain visible inside the view.
					const idVec3 forward = ( deathFocusAngles.ToMat3() * physicsObj.GetGravityAxis() )[ 0 ];
					idVec3 toCandidate = candidate - eyeOrigin;
					const float dist = toCandidate.Normalize();
					if ( dist > 12.0f && ( toCandidate * forward ) > 0.35f ) {
						deathFocusDofTarget = candidate;
					}
				}
			}
		} else {
			deathFocusKiller = NULL;
		}
	}

	if ( !deathFocusAnglesInit ) {
		deathFocusAngles.Set( idMath::ClampFloat( -55.0f, 55.0f, idMath::AngleNormalize180( viewAngles.pitch ) ),
			idMath::AngleNormalize180( viewAngles.yaw ), 0.0f );
		deathFocusAnglesInit = true;
	}

	if ( followWeight > 0.001f && dt > 0.0f ) {
		const idVec3 toKiller = deathFocusTarget - eyeOrigin;
		if ( toKiller.LengthSqr() > Square( 12.0f ) ) {
			const idMat3 &grav = physicsObj.GetGravityAxis();
			const idVec3 localDir( toKiller * grav[ 0 ], toKiller * grav[ 1 ], toKiller * grav[ 2 ] );
			const idAngles desired = localDir.ToAngles();
			const bool calm = cvarSystem->GetCVarBool( "ui_retainedReducedMotion" );
			const float targetPitch = idMath::ClampFloat( -55.0f, 55.0f, idMath::AngleNormalize180( desired.pitch ) );
			const float targetYaw = idMath::AngleNormalize180( desired.yaw );
			const float targetRoll = calm ? 6.0f : ( 10.0f + 6.0f * ( 1.0f - followWeight ) );
			const float slewRate = calm ? 4.2f : 7.8f;
			const float alpha = 1.0f - idMath::Exp( -slewRate * followWeight * dt );
			deathFocusAngles.pitch += idMath::AngleDelta( targetPitch, deathFocusAngles.pitch ) * alpha;
			deathFocusAngles.yaw = idMath::AngleNormalize180( deathFocusAngles.yaw + idMath::AngleDelta( targetYaw, deathFocusAngles.yaw ) * alpha );
			deathFocusAngles.roll += ( targetRoll - deathFocusAngles.roll ) * alpha;
		}
	}
}

/*
===============
idPlayer::GetViewPos
===============
*/
void idPlayer::GetViewPos( idVec3 &origin, idMat3 &axis ) const {
	idAngles angles;

	// if dead, fix the angle and don't add any kick
	if ( health <= 0 ) {
		if ( HasDeathKillerFocus() ) {
			axis = deathFocusAngles.ToMat3() * physicsObj.GetGravityAxis();
		} else {
			angles.yaw = viewAngles.yaw;
			angles.roll = 40;
			angles.pitch = -15;
			axis = angles.ToMat3();
		}
		origin = GetEyePosition();
	} else if ( IsInVehicle ( ) ) {	
		vehicleController.GetEyePosition ( origin, axis );

		// openQ4 VR: the tracked head turns the camera, as on foot, from a
		// seat that stays put while the turret swings
		vrFrameState_t vrFrame;
		float vrTrackingYaw;
		if ( GetVRView( vrFrame, vrTrackingYaw ) ) {
			const rvVehicle *vehicle = vehicleController.GetVehicle();
			const rvVehiclePosition *seat = vehicle != NULL ? vehicle->GetPosition( vehicleController.GetPosition() ) : NULL;
			if ( seat != NULL ) {
				seat->GetVRSeat( origin );
			}
			return;
		}

  		idVec3		shakeOffset;
  		idAngles	shakeAngleOffset;
	   	idBounds	relBounds(idVec3(0, 0, 0), idVec3(0, 0, 0));
  		playerView.ShakeOffsets( shakeOffset, shakeAngleOffset, relBounds );

  		origin += shakeOffset;
  		axis = (shakeAngleOffset + playerView.AngleOffset()).ToMat3() * axis;
	} else if ( vrSystem != NULL && vrSystem->IsActive() && gameLocal.GetLocalPlayer() == this
			&& !pm_thirdPerson.GetBool() && privateCameraView == NULL ) {
		// openQ4 VR: the tracked head moves and turns the camera, so there is
		// no bob, shake or kick to add, and no nodal offset to fake a neck
		origin = GetEyePosition();
		axis = viewAngles.ToMat3() * physicsObj.GetGravityAxis();
	} else {
  		idVec3		shakeOffset;
  		idAngles	shakeAngleOffset;
	   	idBounds	relBounds(idVec3(0, 0, 0), idVec3(0, 0, 0));
  		playerView.ShakeOffsets( shakeOffset, shakeAngleOffset, relBounds );
  		origin = GetEyePosition() + viewBob + shakeOffset;  		
		angles = viewAngles + viewBobAngles + shakeAngleOffset + playerView.AngleOffset();

		axis = angles.ToMat3() * physicsObj.GetGravityAxis();

		// adjust the origin based on the camera nodal distance (eye distance from neck)
		origin += physicsObj.GetGravityNormal() * g_viewNodalZ.GetFloat();
		origin += axis[0] * g_viewNodalX.GetFloat() + axis[2] * g_viewNodalZ.GetFloat();
	}
}

/*
===============
idPlayer::GetVRView
===============
*/
bool idPlayer::GetVRView( vrFrameState_t &frame, float &trackingYaw ) const {
	if ( vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this ) {
		return false;
	}
	// cinematics, cameras and third person play flat on the virtual screen,
	// and so do vehicles while vr_vehicleStereo is off; in multiplayer also
	// spectating, every vehicle and the Arena's authored shots: the eyes would
	// show the locked player's own view instead, turning with the weapon hand
	const bool flatView = gameLocal.isMultiplayer ?
		( gameLocal.GetCamera() != NULL || privateCameraView != NULL || spectating
			|| pm_thirdPerson.GetBool() || IsInVehicle() || vrPresentationCamera
			|| ( health <= 0 && ( pm_thirdPersonDeath.GetBool() || g_deathCamera.GetBool() ) ) ) :
		( gameLocal.inCinematic || gameLocal.GetCamera() != NULL || privateCameraView != NULL
			|| pm_thirdPerson.GetBool() || ( health <= 0 && pm_thirdPersonDeath.GetBool() )
			|| ( IsInVehicle() && !cvarSystem->GetCVarBool( "vr_vehicleStereo" ) ) );
	if ( flatView ) {
		return false;
	}
	vrSystem->GetFrameState( frame );
	if ( !frame.active ) {
		return false;
	}
	trackingYaw = frame.bodyYaw + ( IsInVehicle() ? vrVehicleDeltaYaw : deltaViewAngles.yaw );
	return true;
}

/*
===============
idPlayer::IsVRHandAiming
===============
*/
bool idPlayer::IsVRHandAiming( void ) const {
	vrFrameState_t frame;
	float trackingYaw;
	return health > 0 && GetVRView( frame, trackingYaw ) && frame.aimMode == VR_AIM_HAND
		&& frame.aim[ frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT ].valid;
}

/*
===============
idPlayer::GetVRWeaponTransform
===============
*/
bool idPlayer::GetVRWeaponTransform( idVec3 &origin, idMat3 &axis, bool presentation ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( health <= 0 || !GetVRView( frame, trackingYaw ) || frame.aimMode != VR_AIM_HAND ) {
		return false;
	}
	if ( weapon == NULL ) {
		return false;
	}
	idVec3 eyeOrigin = firstPersonViewOrigin;
	if ( presentation ) {
		idMat3 eyeAxis;
		GetPresentationViewPos( eyeOrigin, eyeAxis );
	}
	eyeOrigin.z += VRCrouchLift( frame );
	// the gun sits in the hand the way its own model holds it, at the size it
	// is drawn (ForeshortenAxis scales the model about its origin, so the grip
	// is that much further from it)
	idVec3 barrel;
	idVec3 grip;
	weapon->GetVRHold( barrel, grip, frame.weaponHand == VR_HAND_LEFT );
	return VR_WeaponTransform( frame, eyeOrigin, trackingYaw, barrel, grip * GetVRWeaponScale(), origin, axis );
}

/*
===============
idPlayer::GetVRWeaponScale
===============
*/
float idPlayer::GetVRWeaponScale( void ) const {
	const float scale = cvarSystem->GetCVarFloat( "vr_weaponScale" );
	// an engine without the setting draws the model as built
	return scale > 0.0f ? idMath::ClampFloat( 0.5f, 3.0f, scale ) : 1.0f;
}

/*
===============
idPlayer::GetVRAimOrigin
===============
*/
bool idPlayer::GetVRAimOrigin( idVec3 &origin, idVec3 *reach ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( health <= 0 || !GetVRView( frame, trackingYaw ) || frame.aimMode != VR_AIM_HAND ) {
		return false;
	}
	const vrPose_t &aim = frame.aim[ frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT ];
	if ( !aim.valid ) {
		return false;
	}
	vrPose_t pose = aim;
	pose.origin += VR_HeadOffsetCorrection( frame );
	idVec3 trackingOrigin = firstPersonViewOrigin;
	trackingOrigin.z += VRCrouchLift( frame );
	idVec3 handOrigin;
	idMat3 handAxis;
	VR_PoseToWorld( pose, trackingOrigin, trackingYaw, handOrigin, handAxis );
	if ( reach != NULL ) {
		*reach = handOrigin;
	}

	// a hand reaching through a wall must not fire from behind it
	origin = handOrigin;
	ClearVRShot( firstPersonViewOrigin, handOrigin, origin, MASK_SHOT_RENDERMODEL );
	return true;
}

/*
===============
idPlayer::ClearVRShot

openQ4 VR: single player fires a hand-held shot from the weapon hand, so with
room scale or an outstretched arm a gun pushed through a wall, door or crate
would fire from its far side. The shot's way starts at the body's own eye,
which the player's box keeps clear of the world: the tracked head can lean
past a wall the body stands against, and the tracking origin is lifted to the
standing eye while crouched, into a low ceiling. It runs to the hand and on to
the launch point with what the shot itself stops at (water and other shots
are not walls: HitScan crosses water itself). Where something is in the way,
the shot starts just in front of it, so it strikes what the gun went through.
===============
*/
bool idPlayer::ClearVRShot( const idVec3 &eye, const idVec3 &hand, idVec3 &launch, int clipMask,
	const idClipModel *clip, const idMat3 &clipAxis ) const {
	const float standoff = 1.0f;
	clipMask &= ~( MASK_WATER | CONTENTS_PROJECTILE | CONTENTS_TRIGGER );
	const idVec3 way[ 3 ] = { eye, hand, launch };
	for ( int leg = 0; leg < 2; leg++ ) {
		const idVec3 &from = way[ leg ];
		const idVec3 delta = way[ leg + 1 ] - from;
		const float length = delta.Length();
		if ( length < 0.01f ) {
			continue;
		}
		trace_t trace;
		if ( clip != NULL ) {
			gameLocal.Translation( this, trace, from, way[ leg + 1 ], clip, clipAxis, clipMask, this );
		} else {
			gameLocal.TracePoint( this, trace, from, way[ leg + 1 ], clipMask, this );
		}
		if ( trace.fraction < 1.0f ) {
			// in front of what it met, and never behind where this leg began
			launch = from + delta * ( Max( 0.0f, length * trace.fraction - standoff ) / length );
			return true;
		}
	}
	return false;
}

/*
===============
idPlayer::GetVRAimMarker

Where a shot would land this frame. Multiplayer shots leave the eye along
the weapon hand's aim (the server only knows usercmd angles), so the trace
does too; a beam still starts at the hand. Single player follows the path
GetVRAimOrigin gives the weapon, along the tracked aim from the same
presentation pose the view weapon is drawn at, cleared from the body's eye
and stopped by what the weapon's own shot stops at (ClearVRShot).
===============
*/
bool idPlayer::GetVRAimMarker( vrAimMarker_t &marker ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( health <= 0 || !GetVRView( frame, trackingYaw ) || frame.aimMode != VR_AIM_HAND ) {
		return false;
	}
	if ( !gameLocal.isMultiplayer ) {
		// single player: the shot leaves the weapon hand (GetVRAimOrigin), a vehicle's its turret
		const vrPose_t &aim = frame.aim[ frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT ];
		if ( !aim.valid ) {
			return false;
		}
		idVec3 eyeOrigin;
		idMat3 eyeAxis;
		GetPresentationViewPos( eyeOrigin, eyeAxis );
		// the shot's way starts at the body's eye; the tracked poses sit on the lifted origin
		const idVec3 bodyEye = eyeOrigin;
		eyeOrigin.z += VRCrouchLift( frame );
		const idVec3 headCorrection = VR_HeadOffsetCorrection( frame );

		trace_t trace;
		if ( IsInVehicle() ) {
			// a vehicle's guns follow its turret, which the head turns at the
			// turret's own rate: the marker shows where the turret aims now, the
			// way its shots converge on the line of its eye
			rvVehicle *vehicle = vehicleController.GetVehicle();
			rvVehiclePosition *position = vehicle != NULL ? vehicle->GetPosition( vehicleController.GetPosition() ) : NULL;
			rvVehicleWeapon *vehicleWeapon = position != NULL ? position->GetActiveWeapon() : NULL;
			if ( vehicleWeapon == NULL ) {
				return false;
			}
			const idVec3 &start = position->GetEyeOrigin();
			gameLocal.TracePoint( vehicle, trace, start, start + position->GetEyeAxis()[0] * VR_AIM_RANGE, MASK_SHOT_RENDERMODEL, vehicle );
			if ( !vehicleWeapon->GetMuzzleOrigin( marker.muzzle ) ) {
				marker.muzzle = start;
			}
		} else {
			// A focused world GUI shows its own cursor, and a weapon without a
			// crosshair marks nothing. With the weapon away the hand still
			// points, at who to talk to and what to use, so its mark stays.
			const bool armed = weapon != NULL && !weapon->IsHidden();
			if ( focusType == FOCUS_GUI || ( armed && !weapon->ShowCrosshair() ) ) {
				return false;
			}
			vrPose_t pose = aim;
			pose.origin += headCorrection;
			idVec3 handOrigin;
			idMat3 handAxis;
			VR_PoseToWorld( pose, eyeOrigin, trackingYaw, handOrigin, handAxis );

			// the way the shot takes: the hand cleared from the eye as
			// GetVRAimOrigin clears it, then the rest with what this weapon's
			// shot stops at (a rocket bursts on a large-shot clip a bullet
			// crosses), as rvWeapon::Attack and LaunchProjectiles clear it
			const int shotMask = armed ? weapon->GetVRShotClipMask( zoomed ) : MASK_SHOT_RENDERMODEL;
			idVec3 start = handOrigin;
			ClearVRShot( bodyEye, handOrigin, start, MASK_SHOT_RENDERMODEL );
			if ( shotMask != MASK_SHOT_RENDERMODEL ) {
				ClearVRShot( bodyEye, start, start, shotMask );
			}
			gameLocal.TracePoint( this, trace, start, start + handAxis[0] * VR_AIM_RANGE,
				shotMask & ~( MASK_WATER | CONTENTS_PROJECTILE | CONTENTS_TRIGGER ), this );
			// a beam leaves the drawn weapon's muzzle, or the hand without one
			if ( !armed || !weapon->GetVRMuzzle( marker.muzzle ) ) {
				marker.muzzle = handOrigin;
			}
			// if the muzzle pokes past the impact surface, collapse the beam to the hit point
			if ( ( trace.endpos - marker.muzzle ) * handAxis[0] <= 0.0f ) {
				marker.muzzle = trace.endpos;
			}
		}
		marker.target = trace.endpos;
		marker.hit = trace.fraction < 1.0f;

		// round a corner the hand can see what the head can't
		marker.hidden = false;
		if ( frame.head.valid ) {
			vrPose_t head = frame.head;
			head.origin += headCorrection;
			idVec3 headOrigin;
			idMat3 headAxis;
			VR_PoseToWorld( head, eyeOrigin, trackingYaw, headOrigin, headAxis );
			const idVec3 toTarget = marker.target - headOrigin;
			const float distance = toTarget.Length();
			if ( distance > 8.0f ) {
				// in a vehicle the head looks out past its own hull
				const idEntity *seat = IsInVehicle() ? static_cast<const idEntity *>( vehicleController.GetVehicle() ) : this;
				trace_t sight;
				gameLocal.TracePoint( this, sight, headOrigin, marker.target - toTarget * ( 4.0f / distance ), MASK_SHOT_RENDERMODEL, seat );
				marker.hidden = sight.fraction < 1.0f;
			}
		}
		return true;
	}
	// a holstered or hidden weapon has nothing to aim, and a focused world GUI shows its own cursor
	if ( weapon == NULL || weapon->IsHidden() || !weapon->ShowCrosshair() || focusType == FOCUS_GUI ) {
		return false;
	}
	const vrPose_t &aim = frame.aim[ frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT ];
	if ( !aim.valid ) {
		return false;
	}
	idVec3 eyeOrigin;
	idMat3 eyeAxis;
	GetPresentationViewPos( eyeOrigin, eyeAxis );
	// the tracked poses sit on the lifted origin; the shot leaves the body's eye
	idVec3 trackingOrigin = eyeOrigin;
	trackingOrigin.z += VRCrouchLift( frame );
	const idVec3 headCorrection = VR_HeadOffsetCorrection( frame );
	vrPose_t pose = aim;
	pose.origin += headCorrection;
	idVec3 handOrigin;
	idMat3 handAxis;
	VR_PoseToWorld( pose, trackingOrigin, trackingYaw, handOrigin, handAxis );

	trace_t trace;
	gameLocal.TracePoint( this, trace, eyeOrigin, eyeOrigin + handAxis[0] * VR_AIM_RANGE, MASK_SHOT_RENDERMODEL, this );
	// a beam leaves the drawn weapon's muzzle, or the hand without one
	if ( !weapon->GetVRMuzzle( marker.muzzle ) ) {
		marker.muzzle = handOrigin;
	}
	marker.target = trace.endpos;
	marker.hit = trace.fraction < 1.0f;

	// the tracked head can lean round what the body's eye sees past
	marker.hidden = false;
	if ( frame.head.valid ) {
		vrPose_t head = frame.head;
		head.origin += headCorrection;
		idVec3 headOrigin;
		idMat3 headAxis;
		VR_PoseToWorld( head, trackingOrigin, trackingYaw, headOrigin, headAxis );
		const idVec3 toTarget = marker.target - headOrigin;
		const float distance = toTarget.Length();
		if ( distance > 8.0f ) {
			trace_t sight;
			gameLocal.TracePoint( this, sight, headOrigin, marker.target - toTarget * ( 4.0f / distance ), MASK_SHOT_RENDERMODEL, this );
			marker.hidden = sight.fraction < 1.0f;
		}
	}
	return true;
}

/*
===============
idPlayer::UpdateVRRoomScale

openQ4 VR: a step about the room takes the body with it. Once the head is
more than a few units from the body, the body walks the rest of the way
(with collision), and the tracking space follows by what it covered, so
the camera stays on the head and never enters a wall.
===============
*/
void idPlayer::UpdateVRRoomScale( void ) {
	vrFrameState_t frame;
	float trackingYaw;
	// a multiplayer server owns positions; there the head leans within vr_headOffsetLimit,
	// as it does in a vehicle's seat
	if ( gameLocal.isMultiplayer || noclip || spectating || health <= 0 || IsInVehicle() || !GetVRView( frame, trackingYaw ) || !frame.roomScale || !frame.head.valid ) {
		return;
	}
	// leaning a little is free; beyond it the body follows, at no more than a
	// sprint (5 m/s): a head that wandered off while the game was paused
	// catches up over a few tics instead of one step across whatever lies
	// between (VR_RoomScaleCatchUp)
	const float freeRadius = 4.0f;
	const idVec3 offset( frame.head.origin.x, frame.head.origin.y, 0.0f );
	const float distance = offset.Length();
	const float step = VR_RoomScaleCatchUp( distance, freeRadius, 5.0f * frame.unitsPerMetre * MS2SEC( gameLocal.msec ) );
	if ( step <= 0.0f ) {
		return;
	}
	const idMat3 tracking = VR_TrackingAxis( trackingYaw );
	const idVec3 walked = physicsObj.VRWalk( ( offset * ( step / distance ) ) * tracking );
	idVec3 walkedTracking = walked * tracking.Transpose();
	walkedTracking.z = 0.0f;
	if ( walkedTracking.LengthSqr() > 0.0f && vrSystem->ShiftTrackingOrigin( walkedTracking ) ) {
		// the eye is drawn interpolated towards this tic's sample, while the
		// tracking space moved by the whole step now: GetPresentationViewPos
		// adds the part of the step the eye has still to cover
		vrRoomScaleStep = walkedTracking * tracking;
		vrRoomScaleStepTime = gameLocal.time;
	}
}

/*
===============
idPlayer::ReportVRRoomScaleWalk

openQ4 VR: multiplayer room scale. The engine walks the body after the head
through the usercmd (VR_RoomScaleWalkInput), because only usercmds move a
networked body. This reports each new tic's predicted horizontal progress so
the tracking space can follow the body; the engine keeps only a room-scale
walk's part of it. A jump of more than 32 units is a teleport or a respawn.
===============
*/
void idPlayer::ReportVRRoomScaleWalk( void ) {
	vrFrameState_t frame;
	float trackingYaw;
	if ( !gameLocal.isNewFrame ) {
		return;
	}
	if ( spectating || noclip || health <= 0 || !GetVRView( frame, trackingYaw ) || !frame.roomScale ) {
		vrRoomScaleOriginValid = false;
		vrRoomScaleStepTime = -1;
		return;
	}
	const idVec3 origin = physicsObj.GetOrigin();
	if ( vrRoomScaleOriginValid ) {
		idVec3 moved = origin - vrRoomScaleOrigin;
		moved.z = 0.0f;
		if ( moved.LengthSqr() > 0.0f && moved.LengthSqr() < 32.0f * 32.0f ) {
			idVec3 movedTracking = moved * VR_TrackingAxis( trackingYaw ).Transpose();
			movedTracking.z = 0.0f;
			if ( vrSystem->ShiftTrackingOrigin( movedTracking ) ) {
				// a real step: the eye drawn towards this tic's sample still has
				// part of it to cover, and the vignette leaves its speed out
				vrRoomScaleStep = moved;
				vrRoomScaleStepTime = gameLocal.time;
			}
		}
	}
	vrRoomScaleOrigin = origin;
	vrRoomScaleOriginValid = true;
}

/*
===============
idPlayer::VRRoomScaleLag

openQ4 VR: how far an eye drawn between two presentation samples lags the
tracked head after the tracking space took a room-scale step whole. The step
belongs to the tic of the current sample; the eye still has the rest of it
to cover, a fraction of one tic's walk. Without it a walk about the room
shimmered by up to a tic's step, at every tic.
===============
*/
idVec3 idPlayer::VRRoomScaleLag( float fraction ) const {
	if ( vrRoomScaleStepTime < 0 || vrRoomScaleStepTime != presentationViewTime || fraction >= 1.0f ) {
		return vec3_origin;
	}
	return vrRoomScaleStep * ( 1.0f - Max( fraction, 0.0f ) );
}

/*
===============
idPlayer::FaceVRVehicleSeat

openQ4 VR: in the headset a seat faces where the vehicle's eye looks, as the
flat view does at once: a rear gun must not end up behind a player who
climbed aboard facing forwards, nor a seat restored from a save face
wherever the saved view's bind left it.
===============
*/
void idPlayer::FaceVRVehicleSeat( const rvVehicle *vehicle, const rvVehiclePosition *seat, const vrFrameState_t &frame ) {
	idVec3 eyeOrigin;
	idMat3 eyeAxis;
	seat->GetEyePosition( eyeOrigin, eyeAxis );
	const float headYaw = frame.head.valid ? VR_PoseHeading( frame.head ) : 0.0f;
	vrVehicleDeltaYaw = idMath::AngleNormalize180( eyeAxis[ 0 ].ToYaw() - frame.bodyYaw - headYaw );
	vrVehicleYawValid = false;
	// the seat follows the vehicle's turns from here, not from the first
	// frame it is driven: m07's race seats the player on the speeder and
	// only then turns it 165 degrees, which a later start left behind, so
	// the head-steered turret ran to its stop chasing the old facing
	const idVec3 &nose = vehicle->GetAxis()[ 0 ];
	if ( nose.ToVec2().LengthSqr() >= 0.01f ) {
		vrVehicleYaw = nose.ToYaw();
		vrVehicleYawValid = true;
	}
}

/*
===============
idPlayer::UpdateVRVehicleFrame

openQ4 VR: the stick drives a vehicle the way it faces, which the head sets
(GetVRVehicleAim). A vehicle's turns carry the tracked view, as a car turns
its passengers, so a tram's curve or a turning walker keeps the seat and its
guns where the player faces. A vehicle that steers after its own turret (the GEV)
does not carry it: there the head turns the turret and the turret the hull,
so carrying the view as well would chase the aim in circles. The turns go
into the seat's own facing, vrVehicleDeltaYaw, which the turret's aim leaves
out, since the vehicle carries the turret round already.
===============
*/
void idPlayer::UpdateVRVehicleFrame( void ) {
	vrFrameState_t frame;
	float trackingYaw;
	rvVehicle *vehicle = vehicleController.GetVehicle();
	const rvVehiclePosition *position = vehicle != NULL ? vehicle->GetPosition( vehicleController.GetPosition() ) : NULL;
	if ( position == NULL || health <= 0 ) {
		vrVehicleYawValid = false;
		// a load on foot has no seat to face
		vrVehicleSeatPending = position != NULL && vrVehicleSeatPending;
		return;
	}
	const bool stereo = GetVRView( frame, trackingYaw );
	// a seat restored from a save faces the vehicle's eye once the headset's
	// body yaw is known again: the first usercmd VR aimed takes it afresh
	if ( stereo && vrVehicleSeatPending && ( usercmd.buttons & BUTTON_VRAIM ) != 0 ) {
		FaceVRVehicleSeat( vehicle, position, frame );
		vrVehicleSeatPending = false;
	}
	if ( !stereo ) {
		vrVehicleYawValid = false;
		// on the floating screen (vr_vehicleStereo 0) the stick still arrives
		// turned into the weapon hand's aim
		if ( vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this ) {
			return;
		}
		vrSystem->GetFrameState( frame );
		if ( !frame.active ) {
			return;
		}
	}

	// the head turns a vehicle's guns, and with them its facing, and the stick
	// drives it the way it faces: the engine turned the stick from the move
	// reference into the aim frame, which a vehicle never sees, so undo it
	const int weaponHand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const int offHand = weaponHand == VR_HAND_LEFT ? VR_HAND_RIGHT : VR_HAND_LEFT;
	const vrPose_t &aim = ( frame.aimMode == VR_AIM_HAND && frame.aim[ weaponHand ].valid ) ? frame.aim[ weaponHand ] : frame.head;
	const vrPose_t &reference = ( cvarSystem->GetCVarInteger( "vr_moveDirection" ) == 1 && frame.aim[ offHand ].valid ) ? frame.aim[ offHand ] : frame.head;
	if ( aim.valid && reference.valid && &aim != &reference ) {
		const float aimYaw = VR_YawDegrees( VR_Vec3( aim.axis[ 0 ].x, aim.axis[ 0 ].y, aim.axis[ 0 ].z ) );
		const float refYaw = VR_PoseHeading( reference );
		float s, c;
		idMath::SinCos( DEG2RAD( aimYaw - refYaw ), s, c );
		const float forward = usercmd.forwardmove;
		const float left = -static_cast<float>( usercmd.rightmove );
		usercmd.forwardmove = idMath::ClampChar( idMath::FtoiFast( c * forward - s * left ) );
		usercmd.rightmove = idMath::ClampChar( idMath::FtoiFast( -( s * forward + c * left ) ) );
	}
	if ( !stereo ) {
		return;
	}

	if ( position->TurretAlignsVehicle() ) {
		vrVehicleYawValid = false;
		return;
	}
	// a nose within six degrees of straight up or down has no heading to
	// follow: its yaw rests on a sliver of the axis and flips half a turn as
	// it crosses the vertical (mcc_2's launch arm stands the drop pod 0.07
	// degrees short of it), so the seat keeps its facing until one returns
	const idVec3 &nose = vehicle->GetAxis()[ 0 ];
	if ( nose.ToVec2().LengthSqr() < 0.01f ) {
		vrVehicleYawValid = false;
		return;
	}
	const float yaw = nose.ToYaw();
	if ( vrVehicleYawValid ) {
		vrVehicleDeltaYaw = idMath::AngleNormalize180( vrVehicleDeltaYaw + idMath::AngleDelta( yaw, vrVehicleYaw ) );
	}
	vrVehicleYaw = yaw;
	vrVehicleYawValid = true;
}

/*
===============
idPlayer::GetVRVehicleAim

openQ4 VR: what turns the turret the local player drives. In a vehicle seen
in the headset it is the head, as Quake 4's vehicle view follows the mouse:
the eye sits on the turret's axis (rvVehiclePosition::GetVRSeat), so a
cockpit or a gun turns about the head and stays where it looks. On the
floating screen it is the controller's aim, the usercmd angles. seatAim
leaves out the vehicle's own turns, which carry a turret already; worldAim
is where the aim points in the world, placed the way the seat faces.
===============
*/
bool idPlayer::GetVRVehicleAim( idAngles &seatAim, idAngles &worldAim ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( GetVRView( frame, trackingYaw ) && frame.head.valid ) {
		idVec3 headOrigin;
		idMat3 headAxis;
		VR_PoseToWorld( frame.head, vec3_origin, trackingYaw, headOrigin, headAxis );
		worldAim = headAxis[ 0 ].ToAngles();
		worldAim.roll = 0.0f;
		seatAim = worldAim;
		seatAim.yaw = idMath::AngleNormalize180( worldAim.yaw - vrVehicleDeltaYaw );
		return true;
	}
	seatAim.Set( SHORT2ANGLE( usercmd.angles[ PITCH ] ), SHORT2ANGLE( usercmd.angles[ YAW ] ), 0.0f );
	worldAim.Set( idMath::AngleNormalize180( seatAim.pitch + deltaViewAngles.pitch ),
		idMath::AngleNormalize180( seatAim.yaw + vrVehicleDeltaYaw ), 0.0f );
	return false;
}

/*
===============
idPlayer::VRRoomScaleStepping

openQ4 VR: the latest predicted tic moved the body by a room-scale step the
tracking space took: a step the player made about the room, through the
usercmd, not motion the body does not feel.
===============
*/
bool idPlayer::VRRoomScaleStepping( void ) const {
	return vrRoomScaleStepTime >= 0 && vrRoomScaleStepTime == presentationViewTime;
}

/*
===============
idPlayer::VRZoomScale

openQ4 VR: how far a weapon's zoom narrows each eye's frustum now
(VR_ZoomTangentScale): 1 unzoomed, eased with the flat screen's field of
view while the zoom moves. While it moves CalcFov returns the moving value
whether or not it honours the zoom, so that is measured against the unzoomed
view; measured against itself, the eyes held still for the zoom's whole
ease and then jumped to full magnification, and jumped back on release.
===============
*/
float idPlayer::VRZoomScale( void ) {
	const float current = CalcFov( true );
	float normal = CalcFov( false );
	if ( !fxFov && !influenceFov && !zoomFov.IsDone( gameLocal.time ) ) {
		normal = DefaultFov();
		if ( vehicleController.IsDriving() && vehicleController.GetVehicle() != NULL ) {
			normal += vehicleController.GetVehicle()->GetFovOffset();
		}
	}
	return VR_ZoomTangentScale( current, normal );
}

/*
===============
idPlayer::VRCrouchLift

openQ4 VR: how far the tracking origin sits above the body's eye. A crouch the
head made (BUTTON_VRCROUCH, vr_physicalCrouch) lowers the body, but the
tracked head is already down, so the view must not drop again: the tracking
origin stays at the standing eye height. It stays at most 16 units above the
crouched eye, as far as vr_headOffsetLimit lets a head lean sideways, so a
shallow real crouch cannot see over what hides the body. A crouch the button
made lowers the view as on a flat screen, until the body stands again.
===============
*/
float idPlayer::VRCrouchLift( const vrFrameState_t &frame ) const {
	// a button pressed while the head itself is down changes nothing the player
	// sees; latching it dropped the view a second time until they stood up
	if ( usercmd.upmove < 0 && ( usercmd.buttons & BUTTON_VRCROUCH ) == 0 ) {
		vrButtonCrouch = true;
	} else if ( EyeHeight() >= pm_normalviewheight.GetFloat() - 0.5f ) {
		vrButtonCrouch = false;
	}
	if ( vrButtonCrouch || health <= 0 || spectating || IsInVehicle() ) {
		return 0.0f;
	}
	const float drop = pm_normalviewheight.GetFloat() - EyeHeight();
	if ( drop <= 0.0f ) {
		return 0.0f;
	}
	const float headDown = frame.head.valid ? Max( 0.0f, -frame.head.origin.z ) : 0.0f;
	return Min( drop, 16.0f + headDown );
}

/*
===============
idPlayer::VRVibrate

openQ4: a pulse in the local player's controllers. Prediction reruns a
multiplayer client's frames, so only a new frame pulses. Without a headset
it rumbles a gamepad instead (#244): the weapon hand is the sharp
high-frequency motor, the other hand the heavy low-frequency one, and
in_joystickRumble turns it off with the sound-driven rumble.
===============
*/
void idPlayer::VRVibrate( bool weaponHand, bool otherHand, float amplitude, int durationMsec, float direction ) const {
	if ( gameLocal.GetLocalPlayer() != this || !gameLocal.isNewFrame ) {
		return;
	}
	if ( vrSystem == NULL || !vrSystem->IsActive() ) {
		if ( weaponHand && otherHand ) {
			// openQ4 (PAD-08): a hit, felt more on the side it came from
			sys->ControllerDirectionalPulse( amplitude, direction, durationMsec );
			return;
		}
		const float high = weaponHand ? amplitude : amplitude * 0.5f;
		const float low = otherHand ? amplitude : amplitude * 0.5f;
		sys->ControllerRumblePulse( low, high, durationMsec );
		if ( weaponHand ) {
			// a shot, or a held weapon's hum, in the firing trigger's own motor
			sys->ControllerTriggerPulse( amplitude, durationMsec );
		}
		return;
	}
	vrFrameState_t frame;
	vrSystem->GetFrameState( frame );
	const int hand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const int other = hand == VR_HAND_LEFT ? VR_HAND_RIGHT : VR_HAND_LEFT;
	// openQ4 VR: a pulse in both hands from one side (a hit, VRHitSide) keeps
	// the hand on that side whole and quiets the other, as PAD-08 does for a
	// gamepad's two motors; from straight ahead or behind both stay whole
	float scale[ VR_NUM_HANDS ] = { 1.0f, 1.0f };
	if ( weaponHand && otherHand && direction == direction ) {
		const float side = idMath::ClampFloat( -1.0f, 1.0f, direction );
		if ( side > 0.0f ) {
			scale[ VR_HAND_LEFT ] = 1.0f - 0.75f * side;
		} else {
			scale[ VR_HAND_RIGHT ] = 1.0f + 0.75f * side;
		}
	}
	if ( weaponHand ) {
		vrSystem->Vibrate( hand, amplitude * scale[ hand ], durationMsec );
	}
	if ( otherHand ) {
		vrSystem->Vibrate( other, amplitude * scale[ other ], durationMsec );
	}
}

/*
===============
idPlayer::VREventPulse

openQ4 VR: a pulse for something the player also hears or sees (a blast, a
reload step, a weapon coming up, a landing). Valve found haptics alone too
subtle for some players, so none of these stands by itself. They are felt in
the headset only, where vr_hapticEvents turns them down or off without
touching the shots, hits, beams and grips; a gamepad's rumble stays as it was.
===============
*/
void idPlayer::VREventPulse( bool weaponHand, bool otherHand, float amplitude, int durationMsec, const char *kind, float direction ) const {
	if ( vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this || !gameLocal.isNewFrame ) {
		return;
	}
	const float events = idMath::ClampFloat( 0.0f, 1.0f, cvarSystem->GetCVarFloat( "vr_hapticEvents" ) );
	const float strength = idMath::ClampFloat( 0.0f, 1.0f, amplitude ) * events;
	if ( strength <= 0.0f ) {
		return;
	}
	if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
		gameLocal.Printf( "VR haptic %s: %s, amplitude %.2f for %d ms\n", kind,
			weaponHand && otherHand ? "both hands" : ( weaponHand ? "weapon hand" : "off hand" ), strength, durationMsec );
	}
	VRVibrate( weaponHand, otherHand, strength, durationMsec, direction );
}

/*
===============
idPlayer::VRBlastPulse

openQ4 VR: an effect's shake segment (a rocket's or a grenade's blast, an
exploding barrel or vehicle, a Strogg's heavy footfall) reaches the hands as
well as the eyes, whether or not it hurts. The effect's author already scaled
the shake by its size and faded it with distance, and the blast is seen and
heard. Effects run once a rendered frame, never again for prediction, so
multiplayer feels each blast once. A hit felt just now keeps its side.
===============
*/
void idPlayer::VRBlastPulse( float scale ) const {
	if ( vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this || health <= 0 || spectating ) {
		return;
	}
	if ( scale < 0.05f || ( vrHitPulseTime > 0 && gameLocal.time - vrHitPulseTime >= 0 && gameLocal.time - vrHitPulseTime < 250 ) ) {
		return;
	}
	const float events = idMath::ClampFloat( 0.0f, 1.0f, cvarSystem->GetCVarFloat( "vr_hapticEvents" ) );
	const float strength = Min( 1.0f, 0.2f + 0.6f * scale ) * events;
	if ( strength <= 0.0f ) {
		return;
	}
	if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
		gameLocal.Printf( "VR haptic blast: both hands, amplitude %.2f for 150 ms (shake %.2f)\n", strength, scale );
	}
	vrSystem->Vibrate( VR_HAND_LEFT, strength, 150 );
	vrSystem->Vibrate( VR_HAND_RIGHT, strength, 150 );
}

/*
===============
idPlayer::VRHitSide

openQ4 VR: the hands sit about the head, not about the body's view, which
in a headset only follows the stick. So a hit is placed by the way the
tracked head faces: dir is the way the damage travelled, and one travelling
to the head's left came from its right (1).
===============
*/
float idPlayer::VRHitSide( const idVec3 &dir, float bodySide ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( !GetVRView( frame, trackingYaw ) || !frame.head.valid ) {
		return bodySide;
	}
	const float headYaw = trackingYaw + VR_PoseHeading( frame.head );
	float s, c;
	idMath::SinCos( DEG2RAD( headYaw ), s, c );
	const idVec3 forward( c, s, 0.0f );
	const idVec3 left( -s, c, 0.0f );
	const float ahead = dir * forward;
	const float across = dir * left;
	const float sideways = idMath::Sqrt( ahead * ahead + across * across );
	return sideways > 0.001f ? across / sideways : 0.0f;
}

/*
===============
idPlayer::GetVRHeadOrigin

openQ4 VR: where the tracked head is in the world this tic, the point the
eyes are drawn about. The body's own eye stays under the tracking origin; a
head that leans, ducks or crouches is somewhere else, and whatever belongs
to the eyes (a shot aimed by the head, the water line) belongs there.
False, and origin untouched, outside a headset view.
===============
*/
bool idPlayer::GetVRHeadOrigin( idVec3 &origin ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( !GetVRView( frame, trackingYaw ) || !frame.head.valid ) {
		return false;
	}
	idVec3 eyeOrigin = firstPersonViewOrigin;
	eyeOrigin.z += VRCrouchLift( frame );
	vrPose_t head = frame.head;
	head.origin += VR_HeadOffsetCorrection( frame );
	idMat3 headAxis;
	VR_PoseToWorld( head, eyeOrigin, trackingYaw, origin, headAxis );
	return true;
}

/*
===============
idPlayer::GetVRHandPose

openQ4 VR: a controller placed in the world the way this draw places the view
weapon (GetVRWeaponTransform), so whatever is drawn in a hand meets the gun.
===============
*/
bool idPlayer::GetVRHandPose( int hand, idVec3 &palm, idMat3 &aimAxis ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( hand < 0 || hand >= VR_NUM_HANDS || !GetVRView( frame, trackingYaw ) || !frame.aim[ hand ].valid ) {
		return false;
	}
	idVec3 eyeOrigin;
	idMat3 eyeAxis;
	GetPresentationViewPos( eyeOrigin, eyeAxis );
	eyeOrigin.z += VRCrouchLift( frame );
	const idVec3 correction = VR_HeadOffsetCorrection( frame );
	vrPose_t pose = frame.aim[ hand ];
	pose.origin += correction;
	VR_PoseToWorld( pose, eyeOrigin, trackingYaw, palm, aimAxis );
	if ( frame.grip[ hand ].valid ) {
		pose = frame.grip[ hand ];
		pose.origin += correction;
		idMat3 gripAxis;
		VR_PoseToWorld( pose, eyeOrigin, trackingYaw, palm, gripAxis );
	}
	return true;
}

/*
===============
idPlayer::GetVRFingertip

openQ4 VR (single player): where a free hand's index fingertip is this tic,
for pressing world screens (VRTouchCore.h). The tic's eye places the
controller, as GetVRAimOrigin does. Where the body's arms draw the support
hand free (vr_body 2) the fingertip is the drawn one, carried in the
controller's own frame; otherwise it is a point ahead of the controller,
where a finger pointing along it would end.
===============
*/
bool idPlayer::GetVRFingertip( int hand, idVec3 &tip, idVec3 &pointing ) const {
	vrFrameState_t frame;
	float trackingYaw;
	if ( gameLocal.isMultiplayer || health <= 0 || hand < 0 || hand >= VR_NUM_HANDS || !GetVRView( frame, trackingYaw )
			|| !frame.aim[ hand ].valid || frame.unitsPerMetre <= 0.0f ) {
		return false;
	}
	const int weaponHand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	if ( hand == weaponHand ) {
		// the weapon hand holds the gun, unless there is none or the head aims
		if ( frame.aimMode == VR_AIM_HAND && !IsBodyUnarmed() ) {
			return false;
		}
	} else if ( frame.twoHanded ) {
		// the off hand holds the foregrip
		return false;
	}
	idVec3 eyeOrigin = firstPersonViewOrigin;
	eyeOrigin.z += VRCrouchLift( frame );
	const idVec3 correction = VR_HeadOffsetCorrection( frame );
	vrPose_t pose = frame.aim[ hand ];
	pose.origin += correction;
	idVec3 palm;
	idMat3 aimAxis;
	VR_PoseToWorld( pose, eyeOrigin, trackingYaw, palm, aimAxis );
	if ( frame.grip[ hand ].valid ) {
		pose = frame.grip[ hand ];
		pose.origin += correction;
		idMat3 gripAxis;
		VR_PoseToWorld( pose, eyeOrigin, trackingYaw, palm, gripAxis );
	}
	pointing = aimAxis[ 0 ];
	idVec3 local;
	if ( hand != weaponHand && weapon != NULL && weapon->GetVRFingertip( local ) ) {
		tip = palm + local * aimAxis;
	} else {
		tip = palm + aimAxis[ 0 ] * ( VR_FINGERTIP_REACH * frame.unitsPerMetre );
	}
	return true;
}

/*
===============
idPlayer::FindVRTouch

openQ4 VR (single player): the world screen nearest a free fingertip, within
hovering range in front of it or a little through it. A screen is found
along the way the hand points, or failing that from the head through the
fingertip; three traces a little apart give its plane, so the distance is
the fingertip's own from the face, however the finger meets it. start and
end are then a short ray through the fingertip along the face's normal: the
focus trace along it puts the cursor right under the fingertip.
===============
*/
bool idPlayer::FindVRTouch( idVec3 &start, idVec3 &end, float &distance, int &hand, idEntity *&screen ) {
	vrFrameState_t frame;
	float trackingYaw;
	if ( gameLocal.isMultiplayer || !GetVRView( frame, trackingYaw ) || frame.unitsPerMetre <= 0.0f || gameRenderWorld == NULL ) {
		return false;
	}
	const float unitsPerMetre = frame.unitsPerMetre;
	// how far either side of the fingertip a screen is looked for
	const float reach = ( VR_TOUCH_HOVER + 0.04f ) * unitsPerMetre;
	idVec3 head;
	const bool headKnown = GetVRHeadOrigin( head );
	bool found = false;
	float nearest = idMath::INFINITY;
	for ( int h = 0; h < VR_NUM_HANDS; h++ ) {
		idVec3 tip;
		idVec3 pointing;
		if ( !GetVRFingertip( h, tip, pointing ) ) {
			continue;
		}
		// (debug: where each fingertip is, once a second, for tuning on a headset)
		static int loggedMsec[ VR_NUM_HANDS ] = { 0, 0 };
		if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 1 && Sys_Milliseconds() - loggedMsec[ h ] > 1000 ) {
			loggedMsec[ h ] = Sys_Milliseconds();
			idVec3 local;
			const bool drawn = weapon != NULL && weapon->GetVRFingertip( local );
			gameLocal.Printf( "VR fingertip %s hand (%.1f %.1f %.1f)%s\n", h == VR_HAND_LEFT ? "left" : "right", tip.x, tip.y, tip.z,
				drawn ? va( ", drawn support hand %.1f %.1f %.1f from its controller", local.x, local.y, local.z ) : "" );
		}
		idBounds bounds( tip );
		bounds.ExpandSelf( reach );
		idClipModel *clipModels[ 64 ];
		const int count = gameLocal.ClipModelsTouchingBounds( this, bounds, -1, clipModels, 64 );
		for ( int i = 0; i < count; i++ ) {
			idEntity *ent = clipModels[ i ]->GetEntity();
			if ( ent == NULL || ent == this || ent->IsHidden() || ent->GetModelDefHandle() < 0
					|| !Player_HasInteractiveGui( ent->GetRenderEntity() ) || ent->spawnArgs.GetBool( "inv_item" ) ) {
				continue;
			}
			const qhandle_t handle = ent->GetModelDefHandle();
			idVec3 directions[ 2 ];
			int numDirections = 0;
			directions[ numDirections++ ] = pointing;
			if ( headKnown ) {
				idVec3 fromHead = tip - head;
				if ( fromHead.Normalize() > 0.0f ) {
					directions[ numDirections++ ] = fromHead;
				}
			}
			for ( int d = 0; d < numDirections; d++ ) {
				const idVec3 &dir = directions[ d ];
				const guiPoint_t centre = gameRenderWorld->GuiTrace( handle, tip - dir * reach, tip + dir * reach );
				if ( centre.x == -1 ) {
					continue;
				}
				const renderEntity_t *renderEntity = ent->GetRenderEntity();
				idUserInterface *ui = ( renderEntity != NULL && centre.guiId >= 1 && centre.guiId <= MAX_RENDERENTITY_GUI ) ? renderEntity->gui[ centre.guiId - 1 ] : NULL;
				if ( ui == NULL || !ui->IsInteractive() ) {
					continue;
				}
				// the face's plane from three hits a little apart
				idVec3 across;
				idVec3 up;
				dir.OrthogonalBasis( across, up );
				const float spread = 0.5f;
				guiPoint_t side = gameRenderWorld->GuiTrace( handle, tip + across * spread - dir * reach, tip + across * spread + dir * reach );
				float sideSign = 1.0f;
				if ( side.x == -1 || side.guiId != centre.guiId ) {
					side = gameRenderWorld->GuiTrace( handle, tip - across * spread - dir * reach, tip - across * spread + dir * reach );
					sideSign = -1.0f;
				}
				guiPoint_t above = gameRenderWorld->GuiTrace( handle, tip + up * spread - dir * reach, tip + up * spread + dir * reach );
				float upSign = 1.0f;
				if ( above.x == -1 || above.guiId != centre.guiId ) {
					above = gameRenderWorld->GuiTrace( handle, tip - up * spread - dir * reach, tip - up * spread + dir * reach );
					upSign = -1.0f;
				}
				if ( side.x == -1 || side.guiId != centre.guiId || above.x == -1 || above.guiId != centre.guiId ) {
					continue;
				}
				const idVec3 hit = tip + dir * ( reach * ( 2.0f * centre.fraction - 1.0f ) );
				const idVec3 hitSide = tip + across * ( spread * sideSign ) + dir * ( reach * ( 2.0f * side.fraction - 1.0f ) );
				const idVec3 hitAbove = tip + up * ( spread * upSign ) + dir * ( reach * ( 2.0f * above.fraction - 1.0f ) );
				idVec3 normal = ( hitSide - hit ).Cross( hitAbove - hit );
				if ( normal.Normalize() <= 0.0f ) {
					continue;
				}
				// the normal faces where the fingertip comes from
				if ( normal * dir > 0.0f ) {
					normal = -normal;
				}
				// a hand sliding along a screen is not pressing it
				if ( -( normal * dir ) < 0.2f ) {
					continue;
				}
				const float metres = ( ( tip - hit ) * normal ) / unitsPerMetre;
				if ( !VR_TouchInRange( metres ) ) {
					continue;
				}
				// do not reach through a solid wall to press a screen on the far side
				trace_t occlusion;
				const idVec3 eyeStart = headKnown ? head : firstPersonViewOrigin;
				gameLocal.TracePoint( this, occlusion, eyeStart, hit + normal * 1.0f, MASK_SOLID, this );
				if ( occlusion.fraction < 1.0f && occlusion.c.entityNum != ent->entityNumber ) {
					continue;
				}
				// the cursor goes under the fingertip, where the normal through it meets the face
				const idVec3 rayStart = tip + normal * reach;
				const idVec3 rayEnd = tip - normal * reach;
				const guiPoint_t under = gameRenderWorld->GuiTrace( handle, rayStart, rayEnd );
				if ( under.x == -1 || under.guiId != centre.guiId ) {
					continue;
				}
				if ( idMath::Fabs( metres ) < nearest ) {
					nearest = idMath::Fabs( metres );
					found = true;
					start = rayStart;
					end = rayEnd;
					distance = metres;
					hand = h;
					screen = ent;
				}
				break;
			}
		}
	}
	return found;
}

/*
===============
idPlayer::UpdateVRTouchPress

openQ4 VR (single player): one poke of a fingertip is one click on the
screen it touches (VR_TouchStep): the mouse button goes down on contact and
up as the fingertip draws back, with a firmer tick in the hand than a hover's.
touching is whether the focus this tic is the fingertip's screen.
===============
*/
void idPlayer::UpdateVRTouchPress( bool touching, float distance, int hand ) {
	idUserInterface *ui = touching ? focusUI : NULL;
	if ( ui != vrTouchUI || ( ui != NULL && hand != vrTouchHand ) ) {
		// another screen, another hand, or none (a screen that goes inactive
		// once pressed, as a lift call does): a press held on the last one lets
		// go there if it is still the focus (SetFocus already deactivated it if not)
		if ( vrTouch.pressed ) {
			const char *command = NULL;
			if ( vrTouchUI != NULL && vrTouchUI == focusUI ) {
				sysEvent_t ev = sys->GenerateMouseButtonEvent( 1, false );
				command = focusUI->HandleEvent( &ev, gameLocal.time );
			}
			if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
				gameLocal.Printf( "VR GUI touch release, the fingertip left the screen%s%s\n",
					( command != NULL && command[ 0 ] != '\0' ) ? ": " : "", command != NULL ? command : "" );
			}
			if ( command != NULL ) {
				HandleGuiCommands( focusEnt.GetEntity() != NULL ? focusEnt.GetEntity() : this, command );
			}
		}
		const int releasedMsec = vrTouch.pressed ? Sys_Milliseconds() : vrTouch.releasedMsec;
		VR_TouchReset( vrTouch );
		vrTouch.releasedMsec = releasedMsec;
		vrTouchUI = ui;
		vrTouchHand = ui != NULL ? hand : -1;
		if ( ui != NULL && cvarSystem->GetCVarInteger( "vr_debug" ) > 0 && focusEnt.GetEntity() != NULL ) {
			// which fingertip: the one the arms draw, or the point ahead of the controller
			vrFrameState_t frame;
			float trackingYaw;
			idVec3 local;
			const bool drawn = GetVRView( frame, trackingYaw ) && hand != ( frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT )
				&& weapon != NULL && weapon->GetVRFingertip( local );
			gameLocal.Printf( "VR GUI touch near %s, %s hand, %s, %.1f mm\n", focusEnt.GetEntity()->GetName(),
				hand == VR_HAND_LEFT ? "left" : "right", drawn ? "drawn fingertip" : "controller fingertip", distance * 1000.0f );
		}
	}
	if ( ui == NULL ) {
		return;
	}
	// (debug: the hovering distance, each time it changes by 5 mm, so a check
	// can tell how close a hand rested)
	static float loggedDistance = -1.0f;
	if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 && idMath::Fabs( distance - loggedDistance ) >= 0.005f ) {
		loggedDistance = distance;
		gameLocal.Printf( "VR GUI touch hover %.1f mm\n", distance * 1000.0f );
	}
	const int now = Sys_Milliseconds();
	const vrTouchEvent_t event = VR_TouchStep( vrTouch, true, distance, now );
	if ( event == VR_TOUCH_NONE ) {
		return;
	}
	idEntity *screen = focusEnt.GetEntity();
	sysEvent_t ev = sys->GenerateMouseButtonEvent( 1, event == VR_TOUCH_DOWN );
	bool updateVisuals = false;
	const char *command = ui->HandleEvent( &ev, gameLocal.time, &updateVisuals );
	if ( updateVisuals && screen != NULL ) {
		screen->UpdateVisuals();
	}
	if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
		gameLocal.Printf( "VR GUI touch %s %s at %.2f %.2f, %.1f mm%s%s\n", event == VR_TOUCH_DOWN ? "press" : "release",
			screen != NULL ? screen->GetName() : "(none)", ui->CursorX() / SCREEN_WIDTH, ui->CursorY() / SCREEN_HEIGHT,
			distance * 1000.0f, ( command != NULL && command[ 0 ] != '\0' ) ? ": " : "", command != NULL ? command : "" );
	}
	if ( event == VR_TOUCH_DOWN && vrSystem != NULL && cvarSystem->GetCVarBool( "vr_menuHaptics" ) ) {
		vrSystem->Vibrate( hand, 0.5f, 25 );
	}
	HandleGuiCommands( screen != NULL ? screen : this, command );
}

/*
===============
idPlayer::AimScreenTap

openQ4 (single player): takes a tap the engine published (in_touchTap*,
Sys_SetTouchScreenTap) and, while it aims, points the focus ray from start
through the tapped point of the view. The centre of the screen gives the
crosshair's own ray. From openQ4-ios.
===============
*/
bool idPlayer::AimScreenTap( const idVec3 &start, idVec3 &end ) {
	openq4::screentouch::Take( screenTap, cvarSystem->GetCVarInteger( "in_touchTapSeq" ),
		cvarSystem->GetCVarFloat( "in_touchTapX" ), cvarSystem->GetCVarFloat( "in_touchTapY" ) );
	if ( !screenTap.aiming ) {
		return false;
	}
	idVec3 forward;
	idVec3 right;
	idVec3 up;
	viewAngles.ToVectors( &forward, &right, &up );
	float fovX = 90.0f;
	float fovY = 90.0f;
	gameLocal.CalcFov( CalcFov( true ), fovX, fovY );
	idVec3 dir;
	openq4::screentouch::RayDirection( forward.ToFloatPtr(), right.ToFloatPtr(), up.ToFloatPtr(), fovX, fovY,
		screenTap.ndcX, screenTap.ndcY, dir.ToFloatPtr() );
	end = start + dir * 768.0f;
	return true;
}

/*
===============
idPlayer::UpdateScreenTapPress

openQ4 (single player): the click a screen tap makes on the world screen its
ray focused, button down on the tic the focus lands and up on the next. A tap
asserts no button, so one that finds no screen does nothing; it can never fire
the weapon. focused is whether the focus this tic is a screen along the tap's ray.
===============
*/
void idPlayer::UpdateScreenTapPress( bool focused ) {
	if ( screenTap.down && !focused ) {
		// the screen went away mid-press (SetFocus let go of it already)
		openq4::screentouch::Cancel( screenTap );
		return;
	}
	const bool aimed = screenTap.aiming;
	const openq4::screentouch::Step step = openq4::screentouch::Advance( screenTap, focused );
	if ( aimed && !screenTap.aiming && step == openq4::screentouch::STEP_NONE && cvarSystem->GetCVarBool( "developer" ) ) {
		gameLocal.Printf( "screen tap at %.2f %.2f: no world screen in reach\n", screenTap.ndcX, screenTap.ndcY );
	}
	if ( step == openq4::screentouch::STEP_NONE || focusUI == NULL ) {
		return;
	}
	idEntity *screen = focusEnt.GetEntity();
	sysEvent_t ev = sys->GenerateMouseButtonEvent( 1, step == openq4::screentouch::STEP_DOWN );
	bool updateVisuals = false;
	const char *command = focusUI->HandleEvent( &ev, gameLocal.time, &updateVisuals );
	if ( updateVisuals && screen != NULL ) {
		screen->UpdateVisuals();
	}
	if ( cvarSystem->GetCVarBool( "developer" ) ) {
		gameLocal.Printf( "screen tap %s %s at %.2f %.2f%s%s\n", step == openq4::screentouch::STEP_DOWN ? "press" : "release",
			screen != NULL ? screen->GetName() : "(none)", focusUI->CursorX() / SCREEN_WIDTH, focusUI->CursorY() / SCREEN_HEIGHT,
			( command != NULL && command[ 0 ] != '\0' ) ? ": " : "", command != NULL ? command : "" );
	}
	HandleGuiCommands( screen != NULL ? screen : this, command );
}

/*
===============
idPlayer::UpdateVRGuiHover

openQ4 VR (single player): the hand that points at a world screen, or touches
it, feels a light tick each time the cursor moves onto another of its
controls, as the menus' controls tick (vr_menuHaptics). ui is the focused
world screen this tic, or NULL.
===============
*/
void idPlayer::UpdateVRGuiHover( idUserInterface *ui, int hand ) {
	vrFrameState_t frame;
	float trackingYaw;
	if ( ui == NULL || gameLocal.isMultiplayer || vrSystem == NULL || !GetVRView( frame, trackingYaw ) ) {
		vrHoverUI = NULL;
		vrHoverControl = 0;
		return;
	}
	if ( ui != vrHoverUI ) {
		vrHoverUI = ui;
		vrHoverControl = 0;
	}
	const int control = ui->HoverControl();
	if ( control == vrHoverControl ) {
		return;
	}
	vrHoverControl = control;
	if ( control != 0 && cvarSystem->GetCVarBool( "vr_menuHaptics" ) ) {
		vrSystem->Vibrate( hand, 0.15f, 12 );
		if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
			gameLocal.Printf( "VR GUI hover tick, %s hand\n", hand == VR_HAND_LEFT ? "left" : "right" );
		}
	}
}

/*
===============
idPlayer::GetVRWristStatus

openQ4 VR-09: what the wrist displays show (VRWristDisplay.h), read where
the HUD reads it.
===============
*/
void idPlayer::GetVRWristStatus( vrWristStatus_t &status ) {
	// as the HUD's own gates: the wrists hide where the status bar would
	const bool arenaPresentation = gameLocal.isMultiplayer && gameLocal.mpGame.ArenaCampaignPresentationActive();
	status.valid = health > 0 && !spectating && !IsInVehicle() && !gameLocal.GetCamera() && !privateCameraView
		&& influenceActive == INFLUENCE_NONE && !disableHud && g_showHud.GetBool() && !arenaPresentation
		&& !gameDebug.IsHudActive( DBGHUD_ANY );
	status.strogg = hud != NULL && idStr::FindText( hud->Name(), "strogg", false ) >= 0;
	if ( gameLocal.isMultiplayer && gameLocal.IsTeamGame() && team == TEAM_STROGG ) {
		status.strogg = true;
	}
	status.health = Max( 0, health );
	status.maxHealth = Max( 1, inventory.maxHealth );
	status.armor = Max( 0, inventory.armor );
	status.maxArmor = Max( 1, inventory.maxarmor );
	status.air = idMath::ClampInt( 0, 100, GetAirReadoutPercent() );
	status.boss = -1.0f;
	if ( bossEnemy.GetEntity() != NULL && bossEnemy->health > 0 && hud != NULL ) {
		const int bossMax = hud->State().GetInt( "boss_maxhealth", "0" );
		if ( bossMax > 0 ) {
			status.boss = idMath::ClampFloat( 0.0f, 1.0f, static_cast<float>( bossEnemy->health ) / bossMax );
		}
	}

	status.hasWeapon = weapon != NULL && !IsBodyUnarmed();
	status.pistolGrip = status.hasWeapon && IsVRPistolGrip();
	status.weaponIndex = currentWeapon;
	status.weaponIcon = NULL;
	status.weaponName.Clear();
	status.infinite = false;
	status.usesClip = false;
	status.clip = status.clipSize = status.reserve = status.total = status.maxAmmo = 0;
	if ( weapon != NULL ) {
		const char *icon = weapon->GetIcon();
		status.weaponIcon = icon != NULL && icon[0] ? declManager->FindMaterial( icon, false ) : NULL;
		const idDeclEntityDef *def = GetWeaponDef( currentWeapon );
		if ( def != NULL ) {
			status.weaponName = common->GetLocalizedString( def->dict.GetString( "inv_name" ) );
		}
		// as UpdateHudAmmo counts it
		const int inClip = weapon->AmmoInClip();
		const int available = weapon->AmmoAvailable();
		status.infinite = available < 0;
		status.usesClip = !status.infinite && weapon->ClipSize() > 0 && !gameLocal.isMultiplayer;
		status.clip = inClip;
		status.clipSize = weapon->ClipSize();
		status.reserve = weapon->ClipSize() == 1 ? available : available - inClip;
		status.total = available;
		status.maxAmmo = weapon->GetMaxAmmo();
	}

	status.powerups = 0;
	status.flag = false;
	for ( int i = 0; i < POWERUP_MAX; i++ ) {
		if ( !( inventory.powerups & ( 1 << i ) ) || ( inventory.powerupEndTime[i] <= gameLocal.time && inventory.powerupEndTime[i] != -1 ) ) {
			continue;
		}
		if ( i == POWERUP_CTF_MARINEFLAG || i == POWERUP_CTF_STROGGFLAG || i == POWERUP_CTF_ONEFLAG ) {
			status.flag = true;
			continue;
		}
		const char *icon = GetPowerupIcon( i );
		if ( icon[0] == '\0' || status.powerups >= VR_WRIST_MAX_POWERUPS ) {
			continue;
		}
		status.powerupIcon[status.powerups] = declManager->FindMaterial( icon, false );
		status.powerupSeconds[status.powerups] = inventory.powerupEndTime[i] == -1 ? -1 :
			static_cast<int>( MS2SEC( inventory.powerupEndTime[i] - gameLocal.time ) ) + 1;
		status.powerups++;
	}

	status.hitTime = hudHitDirTime;
	status.hitDirection = lastDamageDir;
}

bool idPlayer::IsVRPistolGrip( void ) const {
	return weapon != NULL && !IsBodyUnarmed() && weapon->IsVRPistolGrip();
}

/*
===============
idPlayer::GetVRInteractBrackets

openQ4 VR: computes the 3D world-space quad of the focused interactive GUI
surface so VRWristDisplay can project the interact brackets directly onto the
terminal in each stereo eye rather than onto the floating 2D HUD.
===============
*/
bool idPlayer::GetVRInteractBrackets( vrInteractBrackets_t &brackets ) const {
	brackets.valid = false;
	if ( focusBrackets == NULL || !focusBracketsEnt.IsValid() || focusBracketsGuiId < 1 || focusBracketsGuiId > MAX_RENDERENTITY_GUI
			|| health <= 0 || spectating || gameLocal.inCinematic || gameLocal.GetCamera() != NULL || privateCameraView != NULL ) {
		return false;
	}
	float alpha = 0.0f;
	if ( focusType == FOCUS_BRACKETS || focusType == FOCUS_GUI ) {
		alpha = 1.0f;
	} else if ( focusBracketsTime > 0 ) {
		// Match stock hud.gui: hold full opacity for 400 ms, fade over 400 ms.
		const int elapsed = gameLocal.time - ( focusBracketsTime - 2000 );
		if ( elapsed < 400 ) {
			alpha = 1.0f;
		} else {
			alpha = 1.0f - idMath::ClampFloat( 0.0f, 1.0f, static_cast<float>( elapsed - 400 ) / 400.0f );
		}
	}
	if ( alpha <= 0.01f ) {
		return false;
	}
	idEntity *ent = focusBracketsEnt.GetEntity();
	if ( ent == NULL ) {
		return false;
	}
	const renderEntity_t *re = ent->GetRenderEntity();
	if ( re == NULL || re->hModel == NULL ) {
		return false;
	}
	idRenderModel *model = re->hModel;
	idVec3 worldRight( vec3_origin );
	idVec3 worldUp( vec3_origin );
	idVec3 worldNormal( vec3_origin );
	bool basisFound = false;

	for ( int i = 0; i < model->NumSurfaces() && !basisFound; i++ ) {
		const modelSurface_t *surf = model->Surface( i );
		if ( surf == NULL || surf->geometry == NULL || surf->geometry->verts == NULL || surf->geometry->indexes == NULL
				|| surf->geometry->numVerts < 3 || surf->geometry->numIndexes < 3 ) {
			continue;
		}
		const idMaterial *shader = surf->shader;
		if ( re->customShader != NULL ) {
			shader = re->customShader;
		} else if ( re->customSkin != NULL && shader != NULL ) {
			shader = re->customSkin->RemapShaderBySkin( shader );
		}
		if ( shader == NULL || shader->GetEntityGui() != focusBracketsGuiId ) {
			continue;
		}
		const srfTriangles_t *tri = surf->geometry;
		for ( int t = 0; t + 2 < tri->numIndexes && !basisFound; t += 3 ) {
			const int i0 = tri->indexes[t];
			const int i1 = tri->indexes[t + 1];
			const int i2 = tri->indexes[t + 2];
			if ( i0 < 0 || i0 >= tri->numVerts || i1 < 0 || i1 >= tri->numVerts || i2 < 0 || i2 >= tri->numVerts ) {
				continue;
			}
			const idDrawVert &a = tri->verts[i0];
			const idDrawVert &b = tri->verts[i1];
			const idDrawVert &c = tri->verts[i2];
			const idVec3 d0 = b.xyz - a.xyz;
			const float d0s = b.st[0] - a.st[0];
			const float d0t = b.st[1] - a.st[1];
			const idVec3 d1 = c.xyz - a.xyz;
			const float d1s = c.st[0] - a.st[0];
			const float d1t = c.st[1] - a.st[1];
			const float area = d0s * d1t - d0t * d1s;
			if ( !std::isfinite( area ) || idMath::Fabs( area ) < 1.0e-9f ) {
				continue;
			}
			const float inva = 1.0f / area;
			const idVec3 localRight = ( d0 * d1t - d1 * d0t ) * inva;
			const idVec3 localDown = ( d1 * d0s - d0 * d1s ) * inva;
			worldRight = localRight * re->axis;
			worldUp = ( -localDown ) * re->axis;
			if ( worldRight.Normalize() < 1.0e-5f ) {
				continue;
			}
			worldUp -= worldRight * ( worldUp * worldRight );
			if ( worldUp.Normalize() < 1.0e-5f ) {
				continue;
			}
			worldNormal = worldRight.Cross( worldUp );
			if ( worldNormal.Normalize() < 1.0e-5f ) {
				continue;
			}
			idVec3 viewerOrigin = firstPersonViewOrigin;
			GetVRHeadOrigin( viewerOrigin );
			const idVec3 sampleWorld = re->origin + a.xyz * re->axis;
			if ( ( viewerOrigin - sampleWorld ) * worldNormal < 0.0f ) {
				worldNormal = -worldNormal;
			}
			basisFound = true;
		}
	}
	if ( !basisFound ) {
		return false;
	}

	float minR = idMath::INFINITY, maxR = -idMath::INFINITY;
	float minU = idMath::INFINITY, maxU = -idMath::INFINITY;
	float maxN = -idMath::INFINITY;
	int vertCount = 0;
	for ( int i = 0; i < model->NumSurfaces(); i++ ) {
		const modelSurface_t *surf = model->Surface( i );
		if ( surf == NULL || surf->geometry == NULL || surf->geometry->verts == NULL || surf->geometry->numVerts <= 0 ) {
			continue;
		}
		const idMaterial *shader = surf->shader;
		if ( re->customShader != NULL ) {
			shader = re->customShader;
		} else if ( re->customSkin != NULL && shader != NULL ) {
			shader = re->customSkin->RemapShaderBySkin( shader );
		}
		if ( shader == NULL || shader->GetEntityGui() != focusBracketsGuiId ) {
			continue;
		}
		const srfTriangles_t *tri = surf->geometry;
		for ( int v = 0; v < tri->numVerts; v++ ) {
			const idVec3 rel = tri->verts[v].xyz * re->axis;
			const float r = rel * worldRight;
			const float u = rel * worldUp;
			const float n = rel * worldNormal;
			minR = Min( minR, r );
			maxR = Max( maxR, r );
			minU = Min( minU, u );
			maxU = Max( maxU, u );
			maxN = Max( maxN, n );
			vertCount++;
		}
	}
	if ( vertCount < 3 || !( maxR - minR > 0.5f ) || !( maxU - minU > 0.5f ) ) {
		return false;
	}
	brackets.width = maxR - minR;
	brackets.height = maxU - minU;
	brackets.centre = re->origin + worldRight * ( 0.5f * ( minR + maxR ) ) + worldUp * ( 0.5f * ( minU + maxU ) ) + worldNormal * ( maxN + 0.75f );
	brackets.right = worldRight;
	brackets.up = worldUp;
	brackets.alpha = alpha;
	brackets.strogg = hud != NULL && idStr::FindText( hud->Name(), "strogg", false ) >= 0;
	brackets.valid = true;
	return true;
}

/*
===============
idPlayer::VRObjectivesInFront
===============
*/
bool idPlayer::VRObjectivesInFront( void ) const {
	return objectiveSystemOpen || pfl.objectiveFailed;
}

/*
===============
idPlayer::FreeVRBody
===============
*/
void idPlayer::FreeVRBody( void ) {
	vrBodyPosed = false;
	if ( vrBodyDefHandle != -1 ) {
		if ( gameRenderWorld != NULL ) {
			gameRenderWorld->FreeEntityDef( vrBodyDefHandle );
		}
		vrBodyDefHandle = -1;
	}
}

/*
===============
idPlayer::IsBodyUnarmed

openQ4: no weapon in the player's hands. A map without weapons (no_Weapons:
the MCC's campaign maps) still selects the blaster and only hides it, and a
script's disableWeapon does the same, so the body went on holding the hidden
gun. Lowering a weapon at a GUI or a usable keeps it in hand.
===============
*/
bool idPlayer::IsBodyUnarmed( void ) const {
	if ( gameLocal.isMultiplayer || spectating ) {
		return false;
	}
	return weapon == NULL || weaponGone || hiddenWeapon || !weaponEnabled;
}

/*
===============
idPlayer::WantsUnarmedBody
===============
*/
bool idPlayer::WantsUnarmedBody( void ) const {
	return IsBodyUnarmed() && animator.GetAnim( "af_pose" ) != 0;
}

/*
===============
idPlayer::TorsoPlaysUnarmed

True while the torso's newest animation is the unarmed stand.
===============
*/
bool idPlayer::TorsoPlaysUnarmed( void ) {
	const int stand = animator.GetAnim( "af_pose" );
	const idAnimBlend *torso = animator.CurrentAnim( ANIMCHANNEL_TORSO );
	return stand != 0 && torso != NULL && torso->AnimNum() == stand;
}

/*
===============
UnarmedArmTurn

The turn, as a joint axis takes it (axis * turn), that carries direction from
onto direction to.
===============
*/
static idMat3 UnarmedArmTurn( idVec3 from, idVec3 to ) {
	from.Normalize();
	to.Normalize();
	idVec3 pivot = from.Cross( to );
	if ( pivot.Normalize() < 1e-4f ) {
		return mat3_identity;
	}
	const idMat3 a( from, pivot, from.Cross( pivot ) );
	const idMat3 b( to, pivot, to.Cross( pivot ) );
	return a.Transpose() * b;
}

/*
===============
idPlayer::PrepareUnarmedArms

openQ4: the unarmed stand is the model's rest pose (af_pose: upright, square
to the front, arms out level) with each upper arm turned down to hang a little
out from the side and each forearm bent a little forward, palms in. The turns
are local to each joint, so they ease in and out with the stand's own blend.
===============
*/
bool idPlayer::PrepareUnarmedArms( void ) {
	const idRenderModel *model = animator.ModelHandle();
	if ( model == unarmedArmsModel ) {
		return unarmedArmsValid;
	}
	unarmedArmsModel = model;
	unarmedArmsValid = false;

	const idDeclModelDef *modelDef = animator.ModelDef();
	const int numJoints = animator.NumJoints();
	const int restAnim = animator.GetAnim( "af_pose" );
	const idAnim *rest = restAnim ? animator.GetAnim( restAnim ) : NULL;
	const idMD5Anim *md5 = rest != NULL ? rest->MD5Anim( 0 ) : NULL;
	if ( model == NULL || modelDef == NULL || md5 == NULL || numJoints <= 0
			|| numJoints != model->NumJoints() || numJoints != md5->NumJoints() ) {
		return false;
	}
	idJointMat *pose = ( idJointMat * )_alloca16( numJoints * sizeof( pose[0] ) );
	gameEdit->ANIM_CreateAnimFrame( model, md5, numJoints, pose, 0, modelDef->GetVisualOffset(), animator.RemoveOrigin() );
	const int *parents = modelDef->JointParents();

	static const char *sides[ 2 ] = { "l", "r" };
	for ( int side = 0; side < 2; side++ ) {
		const jointHandle_t shoulder = animator.GetJointHandle( va( "%s_up_arm", sides[ side ] ) );
		const jointHandle_t elbow = animator.GetJointHandle( va( "%s_elbo", sides[ side ] ) );
		const jointHandle_t wrist = animator.GetJointHandle( va( "%s_wrist", sides[ side ] ) );
		if ( shoulder == INVALID_JOINT || elbow == INVALID_JOINT || wrist == INVALID_JOINT
				|| parents[ shoulder ] < 0 || parents[ elbow ] != shoulder ) {
			gameLocal.DPrintf( "unarmed stand: '%s' lacks the arm joints it is posed by\n", modelDef->GetName() );
			return false;
		}
		const idVec3 shoulderPos = pose[ shoulder ].ToVec3();
		const idVec3 elbowPos = pose[ elbow ].ToVec3();
		const idVec3 wristPos = pose[ wrist ].ToVec3();
		// the model faces +X; out is the shoulder's own side
		const float out = shoulderPos.y >= 0.0f ? 1.0f : -1.0f;
		idVec3 hang( 0.06f, 0.2f * out, -1.0f );
		hang.Normalize();
		idVec3 forearm = hang + idVec3( 0.3f, 0.0f, 0.0f );
		forearm.Normalize();

		const idMat3 upperTurn = UnarmedArmTurn( elbowPos - shoulderPos, hang );
		const idMat3 foreTurn = UnarmedArmTurn( ( wristPos - elbowPos ) * upperTurn, forearm );

		const idMat3 parentAxis = pose[ parents[ shoulder ] ].ToMat3();
		const idMat3 shoulderAxis = pose[ shoulder ].ToMat3();
		const idMat3 elbowAxis = pose[ elbow ].ToMat3();
		const idMat3 shoulderTurned = shoulderAxis * upperTurn;
		const idMat3 elbowTurned = elbowAxis * upperTurn * foreTurn;

		// joint = local * parent: each turn is applied to the joint's local axis
		const idMat3 shoulderLocal = shoulderAxis * parentAxis.Transpose();
		const idMat3 elbowLocal = elbowAxis * shoulderAxis.Transpose();
		unarmedArmJoints[ side * 2 + 0 ] = shoulder;
		unarmedArmJoints[ side * 2 + 1 ] = elbow;
		unarmedArmTurns[ side * 2 + 0 ] = ( shoulderTurned * parentAxis.Transpose() * shoulderLocal.Transpose() ).ToQuat();
		unarmedArmTurns[ side * 2 + 1 ] = ( elbowTurned * shoulderTurned.Transpose() * elbowLocal.Transpose() ).ToQuat();
	}
	unarmedArmsValid = true;
	return true;
}

/*
===============
idPlayer::UpdateUnarmedBody

openQ4: lowers the arms while the torso plays the unarmed stand, weighted as
the stand blends in and out, and keeps the hidden weapon's world model out of
the hand meanwhile (mirrors, the third-person view).
===============
*/
void idPlayer::UpdateUnarmedBody( void ) {
	idAnimatedEntity *worldModel = weaponWorldModel.GetEntity();
	if ( IsBodyUnarmed() && health > 0 ) {
		// SetWeapon and idPlayer::Show bring it back, so it is checked every tic
		if ( worldModel != NULL && !worldModel->IsHidden() ) {
			worldModel->Hide();
			unarmedWorldModelHidden = true;
		}
	} else if ( unarmedWorldModelHidden ) {
		unarmedWorldModelHidden = false;
		if ( worldModel != NULL && health > 0 && !IsHidden() ) {
			worldModel->Show();
		}
	}

	float weight = 0.0f;
	const idAnimBlend *torso = animator.CurrentAnim( ANIMCHANNEL_TORSO );
	if ( TorsoPlaysUnarmed() && !af.IsActive() ) {
		weight = torso->GetWeight( gameLocal.time );
		unarmedArmsLeaveWeight = weight;
	} else if ( unarmedArmsWeight > 0.0f && torso != NULL && !af.IsActive() ) {
		// the stand blends out as the torso's next animation blends in
		weight = unarmedArmsLeaveWeight * ( 1.0f - idMath::ClampFloat( 0.0f, 1.0f, torso->GetWeight( gameLocal.time ) ) );
	}
	unarmedArmsWeight = idMath::ClampFloat( 0.0f, 1.0f, weight );

	if ( !PrepareUnarmedArms() ) {
		unarmedArmsWeight = 0.0f;
		return;
	}
	for ( int i = 0; i < 4; i++ ) {
		if ( unarmedArmsWeight <= 0.0f ) {
			animator.ClearJoint( unarmedArmJoints[ i ] );
			continue;
		}
		idQuat turn;
		turn.Slerp( idQuat( 0.0f, 0.0f, 0.0f, 1.0f ), unarmedArmTurns[ i ], unarmedArmsWeight );
		animator.SetJointAxis( unarmedArmJoints[ i ], JOINTMOD_LOCAL, turn.ToMat3() );
	}
}

/*
===============
idPlayer::BeginVRBody

openQ4 VR: the trunk and legs of the body the headset shows the player
(vr_body, VRBody.h), posed for this draw. The body stands on the floor under
the tracked head, its neck where the head's own neck would be, and faces
where the torso does: after the head, as far as a neck turns freely, and
round with the tracking space when the stick turns the player.
===============
*/
void idPlayer::BeginVRBody( void ) {
	vrBodyPosed = false;
	vrBodySeated = false;
	vrBodyViewArm[ VR_HAND_LEFT ] = vrBodyViewArm[ VR_HAND_RIGHT ] = false;

	// a closed vehicle hides its driver (rvVehiclePosition::SetDriver); an
	// exposed seat shows the driver at its controls, and the body with it
	vrFrameState_t frame;
	float trackingYaw;
	if ( !GetVRView( frame, trackingYaw ) || !frame.stereo || frame.body == VR_BODY_OFF || !frame.head.valid
			|| health <= 0 || spectating || IsHidden() || renderEntity.hModel == NULL ) {
		FreeVRBody();
		vrBodyYawTime = -1;
		return;
	}

	// the joints the body is posed by, and the model's rest pose
	const idRenderModel *model = animator.ModelHandle();
	const idDeclModelDef *modelDef = animator.ModelDef();
	const int numJoints = animator.NumJoints();
	if ( model == NULL || modelDef == NULL || numJoints <= 0 ) {
		FreeVRBody();
		return;
	}
	if ( model != vrBodyRigModel ) {
		FreeVRBody();
		vrBodyRigModel = model;
		if ( vrBodyRest != NULL ) {
			Mem_Free16( vrBodyRest );
			vrBodyRest = NULL;
		}
		if ( vrBodyJoints != NULL ) {
			Mem_Free16( vrBodyJoints );
			vrBodyJoints = NULL;
		}
		memset( &vrBodyRig, 0, sizeof( vrBodyRig ) );
		vrBodyRig.pelvis = animator.GetJointHandle( "body" );
		vrBodyRig.neck = animator.GetJointHandle( "head_channel" );
		static const char *sides[ VR_NUM_HANDS ] = { "l", "r" };
		for ( int side = 0; side < VR_NUM_HANDS; side++ ) {
			vrBodyRig.upperArm[ side ] = animator.GetJointHandle( va( "%s_up_arm", sides[ side ] ) );
			vrBodyRig.elbow[ side ] = animator.GetJointHandle( va( "%s_elbo", sides[ side ] ) );
			vrBodyRig.forearm[ side ] = animator.GetJointHandle( va( "%s_forarm", sides[ side ] ) );
			vrBodyRig.wrist[ side ] = animator.GetJointHandle( va( "%s_wrist", sides[ side ] ) );
			vrBodyRig.index[ side ] = animator.GetJointHandle( va( "%s_index_01", sides[ side ] ) );
			vrBodyRig.ring[ side ] = animator.GetJointHandle( va( "%s_ring_01", sides[ side ] ) );
			vrBodyRig.upperLeg[ side ] = animator.GetJointHandle( va( "%s_upleg", sides[ side ] ) );
			vrBodyRig.lowerLeg[ side ] = animator.GetJointHandle( va( "%s_loleg", sides[ side ] ) );
			vrBodyRig.ankle[ side ] = animator.GetJointHandle( va( "%s_ankle", sides[ side ] ) );
		}
		const int restAnim = animator.GetAnim( "af_pose" );
		const idAnim *rest = restAnim ? animator.GetAnim( restAnim ) : NULL;
		const idMD5Anim *md5 = rest != NULL ? rest->MD5Anim( 0 ) : NULL;
		if ( md5 != NULL && numJoints == model->NumJoints() && numJoints == md5->NumJoints() ) {
			vrBodyRig.numJoints = numJoints;
			vrBodyRest = ( idJointMat * )Mem_Alloc16( numJoints * sizeof( vrBodyRest[0] ), MA_ANIM );
			vrBodyJoints = ( idJointMat * )Mem_Alloc16( numJoints * sizeof( vrBodyJoints[0] ), MA_ANIM );
			gameEdit->ANIM_CreateAnimFrame( model, md5, numJoints, vrBodyRest, 0, modelDef->GetVisualOffset(), animator.RemoveOrigin() );
		}
		if ( !VRBody_RigValid( vrBodyRig ) ) {
			gameLocal.DPrintf( "VR body: '%s' lacks the joints or the rest pose it is posed by; none is drawn\n", modelDef->GetName() );
		}
	}
	if ( !VRBody_RigValid( vrBodyRig ) || vrBodyRig.numJoints != numJoints || vrBodyRest == NULL || vrBodyJoints == NULL ) {
		FreeVRBody();
		return;
	}

	// this tic's animation carries the feet
	animator.CreateFrame( gameLocal.time, false );
	int animatedCount = 0;
	idJointMat *animated = NULL;
	animator.GetJoints( &animatedCount, &animated );
	if ( animated == NULL || animatedCount != numJoints ) {
		FreeVRBody();
		return;
	}

	// the head as this draw's eyes show it
	idVec3 eyeOrigin;
	idMat3 eyeAxis;
	GetPresentationViewPos( eyeOrigin, eyeAxis );
	const float floorHeight = eyeOrigin.z - EyeHeight();
	eyeOrigin.z += VRCrouchLift( frame );
	vrPose_t head = frame.head;
	head.origin += VR_HeadOffsetCorrection( frame );
	idVec3 headOrigin;
	idMat3 headAxis;
	VR_PoseToWorld( head, eyeOrigin, trackingYaw, headOrigin, headAxis );
	const vrVec3_t neckPoint = VR_NeckFromHead( VR_Vec3( headOrigin.x, headOrigin.y, headOrigin.z ),
		VR_Vec3( headAxis[0].x, headAxis[0].y, headAxis[0].z ), VR_Vec3( headAxis[2].x, headAxis[2].y, headAxis[2].z ), frame.unitsPerMetre );

	if ( IsInVehicle() ) {
		// An exposed seat: the seat's own animation has the hands on its
		// controls, so the body is that pose as the world sees it, moved so its
		// neck sits under the tracked head, set back as a standing body is.
		vrBodySeated = true;
		vrBodyMode = VR_BODY_TORSO;
		vrBodyScale = 1.0f;
		vrBodyAxis = renderEntity.axis;
		memcpy( vrBodyJoints, animated, numJoints * sizeof( vrBodyJoints[0] ) );
		const idVec3 back = VR_TrackingAxis( trackingYaw + VR_PoseHeading( frame.head ) )[ 0 ];
		const float setback = VR_BodySetback( VR_Vec3( headAxis[0].x, headAxis[0].y, headAxis[0].z ) ) * frame.unitsPerMetre;
		vrBodyOrigin = idVec3( neckPoint.x, neckPoint.y, neckPoint.z ) - animated[ vrBodyRig.neck ].ToVec3() * vrBodyAxis - back * setback;
		vrBodyPosed = true;
		return;
	}

	// The torso's heading is kept in the tracking space, which the stick's
	// turns carry round with the player. The head's heading is taken from its
	// forward and up together, so it holds while the player looks at their feet.
	const float headYaw = VR_PoseHeading( frame.head );
	const int now = Sys_Milliseconds();
	if ( vrBodyYawTime < 0 || now - vrBodyYawTime > 500 ) {
		vrBodyYaw = headYaw;
	} else {
		const idVec3 &velocity = physicsObj.GetLinearVelocity();
		const bool walking = velocity.ToVec2().LengthSqr() > Square( 20.0f );
		vrBodyYaw = VR_BodyYawFollow( vrBodyYaw, headYaw, 55.0f, walking ? 240.0f : 0.0f, ( now - vrBodyYawTime ) * 0.001f );
	}
	vrBodyYawTime = now;

	// The arms reach for hands that hold something: aimed by the head, the gun
	// rides with the view as on a flat screen, foreshortened and nowhere near
	// a controller, and keeps the forearms it has there.
	vrBodyMode = ( frame.body == VR_BODY_FULL && frame.aimMode != VR_AIM_HAND ) ? VR_BODY_TORSO : frame.body;
	vrBodyScale = VR_BodyScale( pm_normalviewheight.GetFloat() - VR_NECK_BELOW_EYES_METRES * frame.unitsPerMetre,
		vrBodyRest[ vrBodyRig.neck ].ToVec3().z );
	vrBodyAxis = VR_TrackingAxis( trackingYaw + vrBodyYaw );
	const idVec3 restNeck = vrBodyRest[ vrBodyRig.neck ].ToVec3() * vrBodyScale;
	vrBodyOrigin.Set( neckPoint.x, neckPoint.y, floorHeight );
	const float setback = VR_BodySetback( VR_Vec3( headAxis[0].x, headAxis[0].y, headAxis[0].z ) ) * frame.unitsPerMetre;
	vrBodyOrigin -= idVec3( restNeck.x + setback, restNeck.y, 0.0f ) * vrBodyAxis;

	VRBody_PoseTrunk( vrBodyRig, modelDef->JointParents(), vrBodyRest, animated, vrBodyScale, neckPoint.z - floorHeight, vrBodyJoints );
	vrBodyPosed = true;
}

/*
===============
idPlayer::SolveVRViewArm

openQ4 VR: the view weapon draws this arm's animated hand at wrist (with
finger-forward and thumb-side axes for forearm twist), while the body's own
full upper arm and forearm reach that wrist cleanly. Returns where the body's
elbow sits in the world. hand is the body's arm (vrHand_t).
===============
*/
bool idPlayer::SolveVRViewArm( int hand, const idVec3 &wrist, const idVec3 &forward, const idVec3 &up, idVec3 &elbow ) {
	if ( !VRBodyHasArms() || hand < 0 || hand >= VR_NUM_HANDS ) {
		return false;
	}
	const idMat3 toBody = vrBodyAxis.Transpose();
	vrBodyWrist[ hand ] = ( wrist - vrBodyOrigin ) * toBody;
	vrBodyWristForward[ hand ] = forward * toBody;
	vrBodyWristUp[ hand ] = up * toBody;
	vrBodyElbow[ hand ] = VRBody_ArmElbow( vrBodyRig, vrBodyRest, vrBodyJoints, vrBodyScale, hand, vrBodyWrist[ hand ] );
	vrBodyViewArm[ hand ] = true;
	elbow = vrBodyOrigin + vrBodyElbow[ hand ] * vrBodyAxis;
	return true;
}

/*
===============
idPlayer::FinishVRBody

openQ4 VR: the body's arms, and the body itself into the scene. An arm whose
hand the view weapon draws runs the body's full upper arm and forearm all the
way to that wrist and folds only the body's own hand inside the glove; any
other reaches for its controller with the model's own forearm and hand, or
hangs at the side while the controller is not tracked.
===============
*/
void idPlayer::FinishVRBody( void ) {
	if ( !vrBodyPosed ) {
		return;
	}
	const idDeclModelDef *modelDef = animator.ModelDef();
	const int *parents = modelDef != NULL ? modelDef->JointParents() : NULL;
	if ( parents == NULL || vrBodyRest == NULL || vrBodyJoints == NULL ) {
		FreeVRBody();
		return;
	}
	const idMat3 toBody = vrBodyAxis.Transpose();
	// a seated body keeps its hands on the seat's controls
	for ( int hand = 0; hand < VR_NUM_HANDS && !vrBodySeated; hand++ ) {
		if ( vrBodyMode != VR_BODY_FULL ) {
			VRBody_FoldArm( vrBodyRig, parents, hand, vrBodyJoints );
			continue;
		}
		if ( vrBodyViewArm[ hand ] ) {
			VRBody_PoseUpperArm( vrBodyRig, parents, vrBodyRest, vrBodyScale, hand, vrBodyElbow[ hand ], vrBodyWrist[ hand ], false, vrBodyJoints );
			VRBody_FoldHand( vrBodyRig, parents, vrBodyRest, vrBodyScale, hand, vrBodyElbow[ hand ], vrBodyWrist[ hand ],
				vrBodyWristForward[ hand ], vrBodyWristUp[ hand ], vrBodyJoints );
			continue;
		}
		const float forearmLength = VRBody_ForearmLength( vrBodyRig, vrBodyRest, vrBodyScale, hand );
		idVec3 palm;
		idMat3 aimAxis;
		idVec3 fingers, thumbSide, wrist;
		if ( GetVRHandPose( hand, palm, aimAxis ) ) {
			fingers = aimAxis[0] * toBody;
			thumbSide = aimAxis[2] * toBody;
			wrist = ( palm - vrBodyOrigin ) * toBody - fingers * VRBody_PalmFromWrist( vrBodyRig, vrBodyRest, vrBodyScale, hand );
		} else {
			// at the side, palm in, a little short of straight
			const idVec3 shoulder = vrBodyJoints[ vrBodyRig.upperArm[ hand ] ].ToVec3();
			const float upperLength = ( vrBodyRest[ vrBodyRig.elbow[ hand ] ].ToVec3() - vrBodyRest[ vrBodyRig.upperArm[ hand ] ].ToVec3() ).Length() * vrBodyScale;
			fingers.Set( 0.25f, 0.0f, -1.0f );
			fingers.Normalize();
			thumbSide.Set( 1.0f, 0.0f, 0.0f );
			wrist = shoulder + fingers * ( ( upperLength + forearmLength ) * 0.96f ) + idVec3( 0.0f, hand == VR_HAND_LEFT ? 1.5f : -1.5f, 0.0f );
		}
		const idVec3 elbow = VRBody_Elbow( vrBodyRig, vrBodyRest, vrBodyJoints, vrBodyScale, hand, wrist, forearmLength );
		// a hand out of reach stays on its arm
		idVec3 along = wrist - elbow;
		if ( along.Normalize() < 1.0e-4f ) {
			along = fingers;
			if ( along.Normalize() < 1.0e-4f ) {
				along.Set( 1.0f, 0.0f, 0.0f );
			}
		}
		wrist = elbow + along * forearmLength;
		VRBody_PoseUpperArm( vrBodyRig, parents, vrBodyRest, vrBodyScale, hand, elbow, wrist, false, vrBodyJoints );
		VRBody_PoseHand( vrBodyRig, parents, vrBodyRest, vrBodyScale, hand, wrist, fingers, thumbSide, vrBodyJoints );
	}

	// the player's own view only; the model everyone else sees, mirrors
	// included, still casts the shadow
	renderEntity_t body = renderEntity;
	body.callback = NULL;
	body.joints = vrBodyJoints;
	body.numJoints = vrBodyRig.numJoints;
	body.origin = vrBodyOrigin;
	body.axis = vrBodyAxis;
	// vr_bodyAhead stands the body a few steps ahead, to look its pose over
	body.origin += vrBodyAxis[0] * cvarSystem->GetCVarFloat( "vr_bodyAhead" );
	body.suppressSurfaceInViewID = 0;
	body.allowSurfaceInViewID = entityNumber + 1;
	body.suppressShadowInViewID = 0;
	body.noShadow = true;
	body.noSelfShadow = true;
	body.weaponDepthHackInViewID = 0;
	body.overlayShader = NULL;
	if ( !body.hModel->BoundsFromJoints( vrBodyJoints, body.bounds ) ) {
		body.bounds = renderEntity.bounds;
	}
	if ( vrBodyDefHandle == -1 ) {
		vrBodyDefHandle = gameRenderWorld->AddEntityDef( &body );
	} else {
		gameRenderWorld->UpdateEntityDef( vrBodyDefHandle, &body );
	}

	if ( cvarSystem->GetCVarInteger( "vr_debug" ) >= 2 ) {
		const idVec3 neck = vrBodyOrigin + vrBodyJoints[ vrBodyRig.neck ].ToVec3() * vrBodyAxis;
		common->Printf( "VR body neck (%s) yaw %.1f scale %.3f arms %d %d\n", neck.ToString( 2 ), vrBodyAxis[0].ToYaw(), vrBodyScale,
			vrBodyViewArm[ VR_HAND_LEFT ] ? 1 : 0, vrBodyViewArm[ VR_HAND_RIGHT ] ? 1 : 0 );
	}
}

/*
===============
idPlayer::CalculateFirstPersonView
===============
*/
void idPlayer::CalculateFirstPersonView( void ) {
	if ( gameLocal.isMultiplayer ) {
		UpdateDeathKillerFocus();
	}
	if ( ( pm_modelView.GetInteger() == 1 ) || ( ( pm_modelView.GetInteger() == 2 ) && ( health <= 0 ) ) ) {
		//	Displays the view from the point of view of the "camera" joint in the player model

		idMat3 axis;
		idVec3 origin;
		idAngles ang;

		ang = viewBobAngles + playerView.AngleOffset();
		ang.yaw += viewAxis[ 0 ].ToYaw();
		
		jointHandle_t joint = animator.GetJointHandle( "camera" );
		animator.GetJointTransform( joint, gameLocal.time, origin, axis );
		firstPersonViewOrigin = ( origin + modelOffset ) * ( viewAxis * physicsObj.GetGravityAxis() ) + physicsObj.GetOrigin() + viewBob;
		firstPersonViewAxis = axis * ang.ToMat3() * physicsObj.GetGravityAxis();
	} else {
		// offset for local bobbing and kicks
		GetViewPos( firstPersonViewOrigin, firstPersonViewAxis );
	}
}

/*
===============
idPlayer::ResetPresentationViewState

Presentation history is deliberately transient.  Saving it would make the
save format depend on a render-only cache and could blend across a restore.
===============
*/
void idPlayer::ResetPresentationViewState( void ) {
	presentationViewTime = -1;
	presentationCanInterpolate = false;
	presentationPrevViewOrigin = firstPersonViewOrigin;
	presentationPrevViewAxis = firstPersonViewAxis;
	presentationPrevFov = 0.0f;
	presentationCurViewOrigin = firstPersonViewOrigin;
	presentationCurViewAxis = firstPersonViewAxis;
	presentationCurFov = 0.0f;
	presentationPrevLookAngles.Zero();
	presentationCurLookAngles.Zero();
	presentationPrevCmdAngles.Zero();
	presentationCurCmdAngles.Zero();
	presentationLookCoupled = false;
	presentationLookActive = false;
	presentationLookCorrection.Zero();
	presentationLookInputYaw = 0.0f;
	presentationAltViewTime = -1;
	presentationAltViewKind = PRESENTATION_ALT_VIEW_NONE;
	presentationAltViewSource = -1;
	presentationAltViewCanInterpolate = false;
	presentationAltViewDrawn = false;
}

/*
===============
idPlayer::UpdatePresentationViewState

Capture only authoritative 60 Hz view snapshots.  Draw-time calls at the same
game time leave the endpoints intact and only advance the sampling fraction.
===============
*/
void idPlayer::UpdatePresentationViewState( void ) {
	const idVec3 simViewOrigin = firstPersonViewOrigin;
	const idMat3 simViewAxis = firstPersonViewAxis;
	const float simFov = CalcFov( true );
	const idAngles simLookAngles = viewAngles;
	const idAngles simCmdAngles( SHORT2ANGLE( usercmd.angles[0] ), SHORT2ANGLE( usercmd.angles[1] ), SHORT2ANGLE( usercmd.angles[2] ) );
	const float predictionDecayTime = net_predictionErrorDecay.GetFloat();
	const bool activePredictionViewSmoothing =
		WantSmoothing() &&
		predictionDecayTime > 0.0f &&
		predictionErrorTime > 0 &&
		gameLocal.time >= predictionErrorTime &&
		( gameLocal.time - predictionErrorTime ) < predictionDecayTime &&
		( predictionOriginError.LengthSqr() > Square( 0.01f ) ||
			predictionAnglesError.LengthSqr() > Square( 0.01f ) );

	if ( presentationViewTime < 0 ) {
		presentationViewTime = gameLocal.time;
		presentationCanInterpolate = false;
		presentationPrevViewOrigin = simViewOrigin;
		presentationPrevViewAxis = simViewAxis;
		presentationPrevFov = simFov;
		presentationCurViewOrigin = simViewOrigin;
		presentationCurViewAxis = simViewAxis;
		presentationCurFov = simFov;
		presentationPrevLookAngles = simLookAngles;
		presentationCurLookAngles = simLookAngles;
		presentationPrevCmdAngles = simCmdAngles;
		presentationCurCmdAngles = simCmdAngles;
		presentationLookCoupled = false;
		return;
	}

	if ( presentationViewTime == gameLocal.time ) {
		const idVec3 originDelta = simViewOrigin - presentationCurViewOrigin;
		idAngles angleDelta = simViewAxis.ToAngles() - presentationCurViewAxis.ToAngles();
		angleDelta.Normalize180();
		const bool continuousView =
			originDelta.LengthSqr() <= Square( 32.0f ) &&
			angleDelta.Length() <= 90.0f;
		presentationLookCoupled = presentationLookCoupled && openq4::PresentationLookCoupled(
			presentationCurLookAngles.yaw, simLookAngles.yaw, presentationCurCmdAngles.yaw, simCmdAngles.yaw );
		presentationCurViewOrigin = simViewOrigin;
		presentationCurViewAxis = simViewAxis;
		presentationCurFov = simFov;
		presentationCurLookAngles = simLookAngles;
		presentationCurCmdAngles = simCmdAngles;
		if ( !continuousView || activePredictionViewSmoothing ) {
			presentationCanInterpolate = false;
			presentationPrevViewOrigin = presentationCurViewOrigin;
			presentationPrevViewAxis = presentationCurViewAxis;
			presentationPrevFov = presentationCurFov;
			presentationPrevLookAngles = presentationCurLookAngles;
			presentationPrevCmdAngles = presentationCurCmdAngles;
		}
		return;
	}

	const int deltaTime = gameLocal.time - presentationViewTime;
	const int maxSequentialDelta = static_cast<int>( idMath::Ceil( common->GetUserCmdMsecFloat() ) );
	const bool sequentialFrame = deltaTime > 0 && deltaTime <= maxSequentialDelta;
	const idVec3 originDelta = simViewOrigin - presentationCurViewOrigin;
	idAngles angleDelta = simViewAxis.ToAngles() - presentationCurViewAxis.ToAngles();
	angleDelta.Normalize180();
	const bool continuousView =
		originDelta.LengthSqr() <= Square( 32.0f ) &&
		angleDelta.Length() <= 90.0f;

	presentationLookCoupled = openq4::PresentationLookCoupled(
		presentationCurLookAngles.yaw, simLookAngles.yaw, presentationCurCmdAngles.yaw, simCmdAngles.yaw );
	presentationPrevViewOrigin = presentationCurViewOrigin;
	presentationPrevViewAxis = presentationCurViewAxis;
	presentationPrevFov = presentationCurFov;
	presentationPrevLookAngles = presentationCurLookAngles;
	presentationPrevCmdAngles = presentationCurCmdAngles;
	presentationCurViewOrigin = simViewOrigin;
	presentationCurViewAxis = simViewAxis;
	presentationCurFov = simFov;
	presentationCurLookAngles = simLookAngles;
	presentationCurCmdAngles = simCmdAngles;
	presentationViewTime = gameLocal.time;
	presentationCanInterpolate =
		gameLocal.GetMHz() == common->GetUserCmdHz() &&
		sequentialFrame &&
		continuousView &&
		!activePredictionViewSmoothing;

	if ( !presentationCanInterpolate ) {
		presentationPrevViewOrigin = presentationCurViewOrigin;
		presentationPrevViewAxis = presentationCurViewAxis;
		presentationPrevFov = presentationCurFov;
		presentationPrevLookAngles = presentationCurLookAngles;
		presentationPrevCmdAngles = presentationCurCmdAngles;
	}
}

/*
===============
idPlayer::GetPresentationViewPos
===============
*/
void idPlayer::GetPresentationViewPos( idVec3 &origin, idMat3 &axis ) const {
	if ( !CanInterpolatePresentationView() ) {
		origin = ( presentationViewTime < 0 ) ? firstPersonViewOrigin : presentationCurViewOrigin;
		axis = ( presentationViewTime < 0 ) ? firstPersonViewAxis : presentationCurViewAxis;
	} else {
		const float fraction = GetPresentationViewBlendFraction();
		origin.Lerp( presentationPrevViewOrigin, presentationCurViewOrigin, fraction );
		axis = gameLocal.InterpolatePresentationAxis( presentationPrevViewAxis, presentationCurViewAxis, fraction );
		// openQ4 VR: a room-scale step already moved the tracked head by all of it
		origin += VRRoomScaleLag( fraction );
	}
	ApplyPresentationLookToView( origin, axis );
}

/*
===============
idPlayer::UpdatePresentationLook

Late look. Interpolation draws the eye between the last two authoritative
views, a deliberate tick behind, and mouse motion waits for the next usercmd
on top of that. Freeze, once per prepared draw, how far the drawn eye may turn
past the interpolated view: to the current authoritative view plus input the
game has not applied yet. Only the drawn camera and what is held in front of
it (the view weapon and its effects and lights) turn; the authoritative view,
traces, firing direction, prediction and network commands are untouched.
===============
*/
void idPlayer::UpdatePresentationLook( void ) {
	presentationLookActive = false;
	presentationLookCorrection.Zero();
	presentationLookInputYaw = 0.0f;
	if ( !gameLocal.IsPresentationSceneActive() || !presentationLookCoupled || !AllowsPresentationLook() ) {
		return;
	}

	float inputYaw = 0.0f;
	float inputPitch = 0.0f;
	if ( usercmdGen == NULL || !usercmdGen->GetPresentationViewAngles( inputYaw, inputPitch ) ) {
		return;
	}
	presentationLookInputYaw = inputYaw;

	openq4::PresentationLookSample sample;
	sample.previousYaw = presentationPrevLookAngles.yaw;
	sample.previousPitch = presentationPrevLookAngles.pitch;
	sample.currentYaw = presentationCurLookAngles.yaw;
	sample.currentPitch = presentationCurLookAngles.pitch;
	sample.appliedYaw = presentationCurCmdAngles.yaw;
	sample.appliedPitch = presentationCurCmdAngles.pitch;
	sample.inputYaw = inputYaw;
	sample.inputPitch = inputPitch;
	sample.fraction = GetPresentationViewBlendFraction();
	sample.minPitch = noclip ? -89.0f : pm_minviewpitch.GetFloat();
	sample.maxPitch = noclip ? 89.0f : pm_maxviewpitch.GetFloat();
	const openq4::PresentationLookCorrection correction = openq4::ComputePresentationLook( sample );
	if ( !correction.valid ) {
		return;
	}
	presentationLookCorrection.Set( correction.pitch, correction.yaw, 0.0f );
	presentationLookActive = true;
}

/*
===============
idPlayer::ApplyPresentationLookToView

Turn a drawn eye by the frozen late-look correction. The view offsets (bob,
kick, shake) are already in the axis and keep their angles; the eye pivots
about the neck exactly as GetViewPos places it (g_viewNodalX/Z).
===============
*/
void idPlayer::ApplyPresentationLookToView( idVec3 &origin, idMat3 &axis ) const {
	if ( !presentationLookActive || !gameLocal.IsPresentationSceneActive() ) {
		return;
	}
	const idMat3 gravityAxis = physicsObj.GetGravityAxis();
	idAngles angles = ( axis * gravityAxis.Transpose() ).ToAngles();
	angles.yaw += presentationLookCorrection.yaw;
	angles.pitch += presentationLookCorrection.pitch;
	const idMat3 drawnAxis = angles.ToMat3() * gravityAxis;
	origin += ( drawnAxis[0] - axis[0] ) * g_viewNodalX.GetFloat() + ( drawnAxis[2] - axis[2] ) * g_viewNodalZ.GetFloat();
	axis = drawnAxis;
}

/*
===============
idPlayer::ApplyPresentationLookToEyeAttachment

Carry a pose held rigidly in front of an undrawn eye (the view weapon) to the
same place in front of that eye once late look has turned it.
===============
*/
void idPlayer::ApplyPresentationLookToEyeAttachment( const idVec3 &eyeOrigin, const idMat3 &eyeAxis, idVec3 &origin, idMat3 &axis ) const {
	if ( !presentationLookActive || !gameLocal.IsPresentationSceneActive() ) {
		return;
	}
	idVec3 drawnEyeOrigin = eyeOrigin;
	idMat3 drawnEyeAxis = eyeAxis;
	ApplyPresentationLookToView( drawnEyeOrigin, drawnEyeAxis );
	const idMat3 worldToEye = eyeAxis.Transpose();
	origin = drawnEyeOrigin + ( ( origin - eyeOrigin ) * worldToEye ) * drawnEyeAxis;
	axis = axis * worldToEye * drawnEyeAxis;
}

/*
===============
idPlayer::GetPresentationCarrier

The entity currently carrying the eye: the vehicle being driven, a lift or tram
under the player's feet, or whatever the player is bound to.
===============
*/
const idEntity *idPlayer::GetPresentationCarrier( void ) const {
	if ( vehicleController.IsDriving() ) {
		return vehicleController.GetVehicle();
	}

	const idEntity *master = GetBindMaster();
	if ( master != NULL ) {
		return master;
	}

	const idEntity *ground = physicsObj.GetGroundEntity();
	if ( ground != NULL && ground != static_cast<const idEntity *>( gameLocal.world ) ) {
		return ground;
	}

	return NULL;
}

bool idPlayer::CanInterpolatePresentationView( void ) const {
	if ( presentationViewTime < 0 || !presentationCanInterpolate ) {
		return false;
	}

	// g_presentationInterpolation 0 takes every entity off the presentation clock
	// (idGameLocal::SamplePresentationEntityPoses clears the whole list), and the
	// eye has to go with them.  Leaving the camera interpolated while the world
	// and the player's own body step at 60 Hz produces exactly the beat this
	// system exists to remove: with the body suppressed in first person the only
	// witness is the player's own shadow, which slides smoothly under a stepping
	// silhouette.  The cvar's contract is "back on the 60 Hz simulation clock",
	// so honour it here too.
	if ( !g_presentationInterpolation.GetBool() ) {
		return false;
	}

	// The eye must never be drawn on a different presentation time than what is
	// carrying it.  A moving lift drawn on the authoritative pose while the eye
	// is drawn interpolated drifts by one tic of the lift's own travel and snaps
	// back every tic, which is what riding one used to look like.  If the
	// carrier cannot be interpolated this frame, ride its clock instead.
	const idEntity *carrier = GetPresentationCarrier();
	if ( carrier != NULL && carrier->PresentationPoseMoved() && !carrier->CanInterpolatePresentationPose() ) {
		return false;
	}

	return true;
}

/*
===============
idPlayer::IsPresentationViewInterpolated

True only when the camera actually drawn this frame is the interpolated
first-person pose.  The cinematic, private-camera and third-person paths are
all built from the authoritative pose instead, and every visual in the scene
has to stay on whichever clock the camera is using or it beats against it once
per tic.
===============
*/
bool idPlayer::IsPresentationViewInterpolated( void ) const {
	// a camera, third-person or death view drawn between its tic samples
	if ( presentationAltViewDrawn ) {
		return true;
	}
	// a camera rig's view drawn on its tic sample (its first tic, a cut) keeps the scene there
	if ( gameCameraRig.IsActive() && !gameCameraRig.ShowsPlayerView() ) {
		return false;
	}
	if ( !CanInterpolatePresentationView() ) {
		return false;
	}
	if ( !noclip && ( gameLocal.GetCamera() != NULL || privateCameraView != NULL ) ) {
		return false;
	}
	if ( pm_thirdPerson.GetBool() || pm_thirdPersonDeath.GetBool() ) {
		return false;
	}
	return true;
}

float idPlayer::GetPresentationViewBlendFraction( void ) const {
	return CanInterpolatePresentationView() ? gameLocal.GetPresentationInterpolationFraction() : 1.0f;
}

float idPlayer::GetPresentationFov( void ) {
	if ( presentationViewTime < 0 ) {
		return CalcFov( true );
	}
	if ( !CanInterpolatePresentationView() ) {
		return presentationCurFov;
	}
	return idMath::Lerp( presentationPrevFov, presentationCurFov, GetPresentationViewBlendFraction() );
}

/*
===============
idPlayer::PresentAlternateView

Cinematic and private cameras, third person and the death camera used to put
the whole scene back on the 60 Hz tic. Sample each such view once per tic,
exactly as the authoritative path built it (camera frame commands, cuts and
third-person traces stay there), and draw it between its last two samples on
the scene's presentation clock. An authored cut (renderView forceUpdate), a
different camera or view kind, a skipped tic or a jump larger than the motion
already in flight starts again from the current view instead of blending.
===============
*/
void idPlayer::PresentAlternateView( int kind, const idEntity *source ) {
	presentationAltViewDrawn = false;
	if ( kind == PRESENTATION_ALT_VIEW_NONE || renderView == NULL ) {
		presentationAltViewTime = -1;
		presentationAltViewKind = PRESENTATION_ALT_VIEW_NONE;
		presentationAltViewSource = -1;
		presentationAltViewCanInterpolate = false;
		return;
	}

	const int sourceId = source != NULL ? gameLocal.GetSpawnId( source ) : -1;
	const idVec3 simOrigin = renderView->vieworg;
	const idMat3 simAxis = renderView->viewaxis;
	const float simFovX = renderView->fov_x;
	const float simFovY = renderView->fov_y;
	const bool sameView = presentationAltViewTime >= 0 && kind == presentationAltViewKind && sourceId == presentationAltViewSource;

	if ( sameView && presentationAltViewTime == gameLocal.time ) {
		// several calls per tic (think, then every draw) describe the same view;
		// any difference is a change of view inside the tic
		if ( simOrigin != presentationCurAltOrigin || simAxis != presentationCurAltAxis ) {
			presentationAltViewCanInterpolate = false;
			presentationPrevAltOrigin = presentationCurAltOrigin = simOrigin;
			presentationPrevAltAxis = presentationCurAltAxis = simAxis;
			presentationPrevAltFovX = presentationCurAltFovX = simFovX;
			presentationPrevAltFovY = presentationCurAltFovY = simFovY;
		}
	} else if ( !sameView ) {
		presentationAltViewTime = gameLocal.time;
		presentationAltViewKind = kind;
		presentationAltViewSource = sourceId;
		presentationAltViewCanInterpolate = false;
		presentationPrevAltOrigin = presentationCurAltOrigin = simOrigin;
		presentationPrevAltAxis = presentationCurAltAxis = simAxis;
		presentationPrevAltFovX = presentationCurAltFovX = simFovX;
		presentationPrevAltFovY = presentationCurAltFovY = simFovY;
	} else {
		const int deltaTime = gameLocal.time - presentationAltViewTime;
		const int maxSequentialDelta = static_cast<int>( idMath::Ceil( common->GetUserCmdMsecFloat() ) );
		const bool sequentialFrame = deltaTime > 0 && deltaTime <= maxSequentialDelta;
		const idVec3 lastStep = presentationCurAltOrigin - presentationPrevAltOrigin;
		const idVec3 originDelta = simOrigin - presentationCurAltOrigin;
		idAngles angleDelta = simAxis.ToAngles() - presentationCurAltAxis.ToAngles();
		angleDelta.Normalize180();
		const float maxStep = 32.0f + lastStep.Length() * 4.0f;
		const bool continuousView =
			!renderView->forceUpdate &&
			originDelta.LengthSqr() <= Square( maxStep ) &&
			angleDelta.Length() <= 90.0f;

		presentationPrevAltOrigin = presentationCurAltOrigin;
		presentationPrevAltAxis = presentationCurAltAxis;
		presentationPrevAltFovX = presentationCurAltFovX;
		presentationPrevAltFovY = presentationCurAltFovY;
		presentationCurAltOrigin = simOrigin;
		presentationCurAltAxis = simAxis;
		presentationCurAltFovX = simFovX;
		presentationCurAltFovY = simFovY;
		presentationAltViewTime = gameLocal.time;
		presentationAltViewCanInterpolate =
			g_presentationInterpolation.GetBool() &&
			gameLocal.GetMHz() == common->GetUserCmdHz() &&
			sequentialFrame &&
			continuousView;
		if ( !presentationAltViewCanInterpolate ) {
			presentationPrevAltOrigin = presentationCurAltOrigin;
			presentationPrevAltAxis = presentationCurAltAxis;
			presentationPrevAltFovX = presentationCurAltFovX;
			presentationPrevAltFovY = presentationCurAltFovY;
		}
	}

	// Third person rides the same carriers as the eye; a carrier that cannot be
	// drawn interpolated keeps this view on its clock as well. Third person and
	// the death camera also follow this player's own body, so a body held on
	// the tic (a remote player followed in multiplayer) holds the view with it.
	const idEntity *carrier = ( kind == PRESENTATION_ALT_VIEW_CAMERA || kind == PRESENTATION_ALT_VIEW_PRIVATE_CAMERA ) ? NULL : GetPresentationCarrier();
	const bool followsBody = kind == PRESENTATION_ALT_VIEW_THIRD_PERSON || kind == PRESENTATION_ALT_VIEW_DEATH;
	if ( !presentationAltViewCanInterpolate || !gameLocal.IsPresentationSceneActive() ||
		 gameLocal.GetDemoState() != DEMO_NONE || gameLocal.IsTimeDemo() ||
		 ( followsBody && !AllowsPresentationInterpolation() ) ||
		 ( carrier != NULL && carrier->PresentationPoseMoved() && !carrier->CanInterpolatePresentationPose() ) ) {
		return;
	}

	const float fraction = gameLocal.GetPresentationInterpolationFraction();
	renderView->vieworg.Lerp( presentationPrevAltOrigin, presentationCurAltOrigin, fraction );
	renderView->viewaxis = gameLocal.InterpolatePresentationAxis( presentationPrevAltAxis, presentationCurAltAxis, fraction );
	renderView->fov_x = idMath::Lerp( presentationPrevAltFovX, presentationCurAltFovX, fraction );
	renderView->fov_y = idMath::Lerp( presentationPrevAltFovY, presentationCurAltFovY, fraction );
	presentationAltViewDrawn = true;
}

/*
===============
idPlayer::GetPresentationLookDiagnostic
===============
*/
bool idPlayer::GetPresentationLookDiagnostic( float &inputYaw, float &correctionYaw ) const {
	inputYaw = presentationLookInputYaw;
	correctionYaw = presentationLookActive ? presentationLookCorrection.yaw : 0.0f;
	return presentationLookActive;
}

/*
===============
idPlayer::AllowsPresentationLook

Late look applies only where usercmd angles drive the drawn first-person eye
of this client's own player; a followed player is a remote actor. Views that
hold, script or replace the angles keep the authoritative view; the coupling
check in UpdatePresentationViewState catches any mode not named here, such as
an Arena freeze. Vehicles and their joint-bound eyes stay on the interpolated
view.
===============
*/
bool idPlayer::AllowsPresentationLook( void ) const {
	if ( gameLocal.GetLocalPlayer() != this || health <= 0 || weaponWheelActive || IsInVehicle() ) {
		return false;
	}
	if ( gameLocal.isMultiplayer ) {
		if ( ( usercmd.buttons & ( BUTTON_WEAPONWHEEL | BUTTON_QUICKCHAT ) ) != 0 ) {
			return false;
		}
		if ( gameLocal.mpGame.ArenaCampaignLocksPlayers() && !gameLocal.mpGame.ArenaCampaignAllowsFreeLook() ) {
			return false;
		}
	}
	if ( !noclip && ( gameLocal.inCinematic || privateCameraView != NULL || gameLocal.GetCamera() != NULL ) ) {
		return false;
	}
	if ( influenceActive >= INFLUENCE_LEVEL2 || !centerView.IsDone( gameLocal.time ) || viewSweepActive ) {
		return false;
	}
	if ( pm_thirdPerson.GetBool() || pm_thirdPersonDeath.GetBool() || pm_modelView.GetInteger() == 1 ) {
		return false;
	}
	if ( ( !gameLocal.isMultiplayer && g_stopTime.GetBool() ) || gameLocal.GetDemoState() != DEMO_NONE || gameLocal.IsTimeDemo() ) {
		return false;
	}
	return vrSystem == NULL || !vrSystem->IsActive();
}

/*
==================
idPlayer::GetRenderView

Returns the renderView that was calculated for this tic
==================
*/
renderView_t *idPlayer::GetRenderView( void ) {
	return renderView;
}

/*
==================
idPlayer::SmoothenRenderView

various situations where the view angles need smoothing:

demo replay:
  On a slow client with low fps multiple game frames are run in quick succession
  inbetween rendered frames. As a result the usercmds are not recorded at fixed
  time intervals but in small bursts. This routine interpolates the view angles
  based on the real time at which the usercmds were recorded to make a demo
  recorded on a slow client play back smoothly on a fast client.

spectate follow?
==================
*/
void idPlayer::SmoothenRenderView( bool firstPerson ) {
// jmarshall - the engine usercmd_t carries no realTime field, so the recorded
// interval needed for this interpolation is unavailable.
/*
	int d1, d2;
	idAngles angles, anglesDelta, newAngles;

	if ( gameLocal.IsServerDemoPlaying() ) {

		d1 = usercmd.gameTime - demoViewAngleTime;
		if ( d1 < 0 ) {
			return;
		}
		d2 = usercmd.realTime - demoViewAngleTime;
		if ( d2 <= 0 ) {
			return;
		}
		if ( d1 >= d2 ) {
			return;
		}

		angles = renderView->viewaxis.ToAngles();

		anglesDelta = angles - demoViewAngles;
		anglesDelta.Normalize180();
		newAngles = demoViewAngles + ( (float) d1 / d2 ) * anglesDelta;
		renderView->viewaxis = newAngles.ToMat3();

		if ( usercmd.gameTime + gameLocal.msec > usercmd.realTime ) {
			demoViewAngleTime = usercmd.realTime;
			demoViewAngles = angles;
		}

		if ( firstPerson ) {
			// make sure the view weapon moves smoothly
			firstPersonViewAxis = renderView->viewaxis;
		}
	}
*/
// jmarshall end
}

/*
==================
idPlayer::CalculateRenderView

create the renderView for the current tic
==================
*/
void idPlayer::CalculateRenderView( void ) {
	int i;
	float range;
	const int presentationTime = gameLocal.GetPresentationTimeMsec();

	if ( !renderView ) {
// RAVEN BEGIN
// mwhitlock: Dynamic memory consolidation
		RV_PUSH_HEAP_MEM_AUTO(p0,this);
// RAVEN END
		renderView = new renderView_t;
	}
	memset( renderView, 0, sizeof( *renderView ) );
	UpdatePresentationViewState();
	UpdatePresentationLook();
	int altViewKind = PRESENTATION_ALT_VIEW_NONE;
	const idEntity *altViewSource = NULL;

	// copy global shader parms
	for( i = 0; i < MAX_GLOBAL_SHADER_PARMS; i++ ) {
		renderView->shaderParms[ i ] = gameLocal.globalShaderParms[ i ];
	}
	gameLocal.ApplySpecialEffectsToRenderView( renderView );
	renderView->globalMaterial = gameLocal.GetGlobalMaterial();
	renderView->time = ( gameLocal.GetDemoState() != DEMO_NONE || gameLocal.IsTimeDemo() ) ? gameLocal.time : presentationTime;

	// calculate size of 3D view
	renderView->x = 0;
	renderView->y = 0;
	renderView->width = SCREEN_WIDTH;
	renderView->height = SCREEN_HEIGHT;
	renderView->viewID = 0;

	// Arena campaign entrances and results use a local presentation camera while
	// leaving the match participants in the world for the tableau.
	vrPresentationCamera = false;
	if ( gameLocal.isMultiplayer && gameLocal.mpGame.BuildArenaCampaignPresentationView( this, renderView ) ) {
		// The presentation view has already supplied its origin, axis, and FOV.
		vrPresentationCamera = true;
	} else if ( !noclip && (gameLocal.GetCamera() || privateCameraView) ) {
		// get origin, axis, and fov
		if ( privateCameraView ) {
			privateCameraView->GetViewParms( renderView );
			altViewKind = PRESENTATION_ALT_VIEW_PRIVATE_CAMERA;
			altViewSource = privateCameraView;
		} else {
			gameLocal.GetCamera()->GetViewParms( renderView );
			// stopping a camera can hand the view to another one
			altViewKind = PRESENTATION_ALT_VIEW_CAMERA;
			altViewSource = gameLocal.GetCamera();
		}
	} else {
		bool cameraIsSet = false;
		const followCamera_t followCamera = FollowCameraMode();

		// First try out any camera views that can possibly fail.
		if( !cameraIsSet ){
			if ( g_stopTime.GetBool() ) {
				GetPresentationViewPos( renderView->vieworg, renderView->viewaxis );
				SmoothenRenderView( true );
 
	 			if ( !pm_thirdPerson.GetBool() ) {
	 				// set the viewID to the clientNum + 1, so we can suppress the right player bodies and
	 				// allow the right player view weapons
	 				renderView->viewID = entityNumber + 1;
	 			}
			} else if ( followCamera == FOLLOW_CAMERA_THIRD ) {
				// openQ4: behind the followed player, turning with their view
				OffsetThirdPersonView( 0.0f, g_chaseCameraRange.GetFloat(), g_chaseCameraHeight.GetFloat(), true );
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_THIRD_PERSON;
			} else if ( followCamera == FOLLOW_CAMERA_CHASE ) {
				// openQ4: orbiting the followed player on the spectator's own look
				OffsetChaseCameraView( gameLocal.GetLocalPlayer()->viewAngles, g_chaseCameraRange.GetFloat(), g_chaseCameraHeight.GetFloat() );
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_THIRD_PERSON;
			} else if ( followCamera == FOLLOW_CAMERA_DEATH ) {
				// openQ4: follow the smoothed killer focus when available, else LookAtKiller yaw
				const idAngles deathLook = HasDeathKillerFocus()
					? idAngles( idMath::ClampFloat( -25.0f, 35.0f, deathFocusAngles.pitch + 14.0f ), deathFocusAngles.yaw, 0.0f )
					: idAngles( 20.0f, viewAngles.yaw, 0.0f );
				OffsetChaseCameraView( deathLook, g_chaseCameraRange.GetFloat(), g_chaseCameraHeight.GetFloat() );
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_DEATH;
			} else if ( pm_thirdPerson.GetBool() && IsInVehicle ( ) ) {
// RAVEN BEGIN
// jnewquist: option to avoid clipping against world
				OffsetThirdPersonVehicleView( pm_thirdPersonClip.GetBool() );
// RAVEN END
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_THIRD_PERSON_VEHICLE;
			} else if ( pm_thirdPerson.GetBool() ) {
				OffsetThirdPersonView( pm_thirdPersonAngle.GetFloat(), pm_thirdPersonRange.GetFloat(), pm_thirdPersonHeight.GetFloat(), pm_thirdPersonClip.GetBool() );
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_THIRD_PERSON;
			} else if ( pm_thirdPersonDeath.GetBool() ) {
				range = gameLocal.time < minRespawnTime ? ( gameLocal.time + RAGDOLL_DEATH_TIME - minRespawnTime ) * ( 120.0f / RAGDOLL_DEATH_TIME ) : 120.0f;
	 			OffsetThirdPersonView( 0.0f, 20.0f + range, 0.0f, false );
				SmoothenRenderView( false );
				altViewKind = PRESENTATION_ALT_VIEW_DEATH;
			} else {
				GetPresentationViewPos( renderView->vieworg, renderView->viewaxis );
				SmoothenRenderView( true );
				// set the viewID to the clientNum + 1, so we can suppress the right player bodies and
				// allow the right player view weapons
				renderView->viewID = entityNumber + 1;
			}
		}

		// field of view
		gameLocal.CalcFov( GetPresentationFov(), renderView->fov_x, renderView->fov_y );

	}

	// openQ4: a playing camera rig films instead of this player's own view. Like a
	// cinematic camera it is sampled once per tic and drawn between its samples on
	// the scene's clock; its cuts set renderView->forceUpdate.
	if ( gameCameraRig.Apply( renderView ) ) {
		altViewKind = PRESENTATION_ALT_VIEW_CAMERA;
		altViewSource = NULL;
	}

	if ( renderView->fov_y == 0 ) {
		common->Error( "renderView->fov_y == 0" );
	}
	PresentAlternateView( altViewKind, altViewSource );

	if ( g_showviewpos.GetBool() ) {
		gameLocal.Printf( "%s : %s\n", renderView->vieworg.ToString(), renderView->viewaxis.ToAngles().ToString() );
	}
}

/*
==================
idPlayer::Event_EnableTarget
==================
*/
void idPlayer::Event_EnableTarget ( void ) {
	fl.notarget = false;
}

/*
==================
idPlayer::Event_DisableTarget
==================
*/
void idPlayer::Event_DisableTarget ( void ) {
	fl.notarget = true;
}

/*
==================
idPlayer::Event_GetViewPos
==================
*/
void idPlayer::Event_GetViewPos( void ) {
	idVec3		viewOrigin;
	idMat3		viewAxis;

	GetViewPos(viewOrigin, viewAxis);
	idThread::ReturnVector( viewOrigin );
}

/*
==================
idPlayer::Event_FinishHearingLoss
==================
*/
void idPlayer::Event_FinishHearingLoss ( float fadeTime ) {
	if ( fadeTime <= 0.0f ) {
		StopSound ( SND_CHANNEL_DEMONIC, false );
		pfl.hearingLoss = false;
	} else {
		soundSystem->FadeSoundClasses( SOUNDWORLD_GAME, 0, 0.0f, fadeTime );
		PostEventSec ( &EV_Player_FinishHearingLoss, fadeTime, 0.0f );
	}
}

// RAVEN BEGIN
// twhitaker: added the event
/*
=============
idPlayer::Event_ApplyImpulse
=============
*/
void idPlayer::Event_ApplyImpulse ( idEntity* ent, idVec3 &point, idVec3 &impulse ) {
	GetPhysics()->ApplyImpulse( 0, point, impulse );
}

// mekberg: added Event_EnableObjectives
/*
=============
idPlayer::Event_EnableObjectives
=============
*/
void idPlayer::Event_EnableObjectives ( void ) {
	objectivesEnabled = true;
}

// mekberg: added Event_DisableObjectives
/*
=============
idPlayer::Event_DisableObjectives
=============
*/
void idPlayer::Event_DisableObjectives ( void ) {
	// if it's open, it should be closed
	if (objectiveSystemOpen ) {
		ToggleObjectives();
	}
	objectivesEnabled = false;
}

// mekberg: added Event_AllowNewObjectives
void idPlayer::Event_AllowNewObjectives ( void ) {
	showNewObjectives = true;
}

// mekberg: added sethealth
/*
=============
idPlayer::Event_SetHealth
=============
*/
void idPlayer::Event_SetHealth( float newHealth ) {
	health = idMath::ClampInt( 1 , inventory.maxHealth, newHealth );
}
/*
=============
idPlayer::Event_SetArmor
=============
*/
void idPlayer::Event_SetArmor( float newArmor ) {
	inventory.armor = idMath::ClampInt( 0 , inventory.maxarmor, newArmor );
}

/*
=============
idPlayer::Event_SetExtraProjPassEntity
=============
*/
void idPlayer::Event_SetExtraProjPassEntity( idEntity* _extraProjPassEntity ) {
	extraProjPassEntity = _extraProjPassEntity;
}
// RAVEN END

/*
=============
idPlayer::AddProjectilesFired
=============
*/
void idPlayer::AddProjectilesFired( int count ) {
	numProjectilesFired += count;
}

/*
=============
idPlayer::AddProjectileHites
=============
*/
void idPlayer::AddProjectileHits( int count ) {
	numProjectileHits += count;
}

/*
=============
idPlayer::SetLastHitTime
=============
*/
void idPlayer::SetLastHitTime( int time, bool armorHit ) {
 	if ( !time ) {
 		// level start and inits
 		return;
 	}

	idUserInterface *cursor		= idPlayer::cursor;
	bool spectated = false;
	if ( gameLocal.GetLocalPlayer() ) {
		idPlayer *p = gameLocal.GetLocalPlayer();
		if ( p->spectating && p->spectator == entityNumber ) {
			cursor = p->GetCursorGUI();
			spectated = true;
		}
	} else if ( gameLocal.IsServerDemo() ) {
		// server netdemo
		assert( gameLocal.GetDemoState() == DEMO_PLAYING );
		if ( gameLocal.GetDemoFollowClient() == entityNumber ) {
			cursor = gameLocal.GetDemoCursor();
			spectated = true;
		}
	}

	if ( lastHitTime != time ) {
		if ( cursor && rvHitMarker::CrosshairFlashEnabled() ) {
			cursor->HandleNamedEvent( "weaponHit" );
		}

		// openQ4: the marker's fallback path.  DamageFeedback stages a marker
		// that knows the amount before it gets here, and rvHitMarker drops this
		// one when it does; anything else that reports a hit still lands a
		// marker through here.
		if ( spectated || this == gameLocal.GetLocalPlayer() ) {
			rvHitMarker::Trigger( HITMARKER_DAMAGE_UNKNOWN, armorHit ? HITMARKER_ARMOR : 0,
								  HITMARKER_COARSE );
		}

		if ( gameLocal.isMultiplayer ) {
			// spectated so we get sounds for a client we're following
			// localClientNum check so listen server plays only for local player
			if ( spectated || gameLocal.localClientNum == entityNumber ) {
				const char* sound;

				if ( armorHit ) {
					if ( spawnArgs.GetString ( "snd_armorHit", "", &sound ) ) {
						soundSystem->PlayShaderDirectly( SOUNDWORLD_GAME, sound );
					}
				} else {
					if ( spawnArgs.GetString ( "snd_weaponHit", "", &sound ) ) {
						soundSystem->PlayShaderDirectly( SOUNDWORLD_GAME, sound );
					}
				}
			}
		
			if ( aimClientNum != -1 ) {
				if ( mphud ) {
					mphud->HandleNamedEvent( "aim_hit" );
				}
			}

		}
		lastHitTime = time;
		lastArmorHit = armorHit;
		lastHitToggle ^= 1;
	}
}

/*
=============
idPlayer::TriggerHitSound
=============
*/
void idPlayer::TriggerHitSound( bool armor ) {
	if ( gameLocal.framenum <= lastHitFrame ) {
		return;
	}

	lastHitFrame = gameLocal.framenum;
	lastHitArmor = armor;
	if ( !gameLocal.isClient ) {
		// what the attacker's snapshots carry (WritePlayerStateToSnapshot)
		hitFeedbackCount++;
	}

	idUserInterface *cursor		= idPlayer::cursor;
	bool spectated = false;

	idPlayer *p = gameLocal.GetLocalPlayer();
	if ( p && p->spectating && p->spectator == entityNumber ) {
		cursor = p->GetCursorGUI();
		spectated = true;
	}

	if ( cursor && rvHitMarker::CrosshairFlashEnabled() ) {
		cursor->HandleNamedEvent( "weaponHit" );
	}

	// spectated so we get blips for a client we're following
	// localClientNum check so listen server plays only for local player
	if ( spectated || IsLocalClient() ) {
		// openQ4: the marker's fallback path.  This pulse is all a pure client
		// gets when the server withholds hit info, and it knows nothing but
		// whether armour was in the way; rvHitMarker drops it when the hit-info
		// pipeline has already covered the same hit.
		rvHitMarker::Trigger( HITMARKER_DAMAGE_UNKNOWN, armor ? HITMARKER_ARMOR : 0,
							  HITMARKER_COARSE );

		// openQ4 (MP-15): hud_hitSound picks the cue. With a tone set the amount
		// arrives in the hit-info message, so this pulse waits a moment for it and
		// sounds Quake 4's cue only when none comes (mp/HitSounds.h).
		rvHitSounds::OnPulse( this, armor );
		
		if ( aimClientNum != -1 ) {
			if ( mphud ) {
				mphud->HandleNamedEvent( "aim_hit" );
			}
		}

	}
}

/*
=============
idPlayer::AccumulateHitFeedback

openQ4: stages one hit this player landed.  Damage is applied per pellet, so a
single shotgun blast arrives here eleven times; holding it until the end of the
frame turns that into one message, one hit marker and one number.  Only one hit
is pending at a time - a different victim or a different weapon is a different
number on the screen, so the pending one is published first.
=============
*/
void idPlayer::AccumulateHitFeedback( idActor *victim, int weapon, int damage, int hitFlags ) {
	if ( gameLocal.isClient || !gameLocal.isMultiplayer || victim == NULL || damage <= 0 ) {
		return;
	}

	if ( hitFeedbackVictim.GetEntity() != victim || hitFeedbackWeapon != weapon ) {
		FlushHitFeedback();
	}

	hitFeedbackVictim	= victim;
	hitFeedbackWeapon	= weapon;
	hitFeedbackDamage	+= damage;
	hitFeedbackFlags	|= hitFlags;
}

/*
=============
idPlayer::FlushHitFeedback

openQ4: publishes whatever AccumulateHitFeedback has staged.  Called at the end
of this player's think, which for hitscan is the same frame the shot was traced
in: the whole burst is applied from inside UpdateWeapon above this point.
=============
*/
void idPlayer::FlushHitFeedback( void ) {
	idActor *victim = hitFeedbackVictim.GetEntity();

	if ( victim != NULL && hitFeedbackDamage > 0 ) {
		rvDamageNumbers::ServerSend( victim, this, hitFeedbackWeapon, hitFeedbackDamage, hitFeedbackFlags );
	}

	FlushHitFeedbackState();
}

/*
=============
idPlayer::FlushHitFeedbackState

openQ4: discard whatever is staged without publishing it.  Used wherever the
world moves under a pending hit - a respawn or a round restart - because
rvDamageNumbers::ServerSend samples the victim's position at publish time.
=============
*/
void idPlayer::FlushHitFeedbackState( void ) {
	hitFeedbackVictim	= NULL;
	hitFeedbackWeapon	= -1;
	hitFeedbackDamage	= 0;
	hitFeedbackFlags	= 0;
}

/*
=============
idPlayer::SetInfluenceLevel
=============
*/
void idPlayer::SetInfluenceLevel( int level ) {
	if ( level != influenceActive ) {
		if ( level ) {
			for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
				if ( ent->IsType( idProjectile::GetClassType() ) ) {
// RAVEN END
					// remove all projectiles
					ent->PostEventMS( &EV_Remove, 0 );
				}
			}
			if ( weaponEnabled && weapon ) {
				weapon->EnterCinematic();
			}
		} else {
			physicsObj.SetLinearVelocity( vec3_origin );
			if ( weaponEnabled && weapon ) {
				weapon->ExitCinematic();
			}
		}
		influenceActive = level;
	}
}

/*
=============
idPlayer::SetInfluenceView
=============
*/
void idPlayer::SetInfluenceView( const char *mtr, const char *skinname, float radius, idEntity *ent ) {
	influenceMaterial = NULL;
	influenceEntity = NULL;
	influenceSkin = NULL;
	if ( mtr && *mtr ) {
		influenceMaterial = declManager->FindMaterial( mtr );
	}
	if ( skinname && *skinname ) {
		influenceSkin = declManager->FindSkin( skinname );
		if ( head.GetEntity() ) {
			head.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIMEOFFSET ] = -MS2SEC( gameLocal.time );
		}
		UpdateVisuals();
	}
	influenceRadius = radius;
	if ( radius > 0.0f ) {
		influenceEntity = ent;
	}
}

/*
=============
idPlayer::SetInfluenceFov
=============
*/
void idPlayer::SetInfluenceFov( float fov ) {
	influenceFov = fov;
}

/*
================
idPlayer::OnLadder
================
*/
bool idPlayer::OnLadder( void ) const {
	return physicsObj.OnLadder();
}

/*
==================
idPlayer::Event_GetButtons
==================
*/
void idPlayer::Event_GetButtons( void ) {
	idThread::ReturnInt( usercmd.buttons );
}

/*
==================
idPlayer::Event_GetMove
==================
*/
void idPlayer::Event_GetMove( void ) {
	idVec3 move( usercmd.forwardmove, usercmd.rightmove, usercmd.upmove );
	idThread::ReturnVector( move );
}

/*
================
idPlayer::Event_GetViewAngles
================
*/
void idPlayer::Event_GetViewAngles( void ) {
	idThread::ReturnVector( idVec3( viewAngles[0], viewAngles[1], viewAngles[2] ) );
}

/*
================
idPlayer::Event_SetViewAngles
================
*/
void idPlayer::Event_SetViewAngles( const idVec3 & vec ) {
	idAngles ang;
	ang.Set( vec.z, vec.y, vec.x );
	SetViewAngles( ang );
}

/*
==================
idPlayer::Event_StopFxFov
==================
*/
void idPlayer::Event_StopFxFov( void ) {
	fxFov = false;
}

/*
==================
idPlayer::StartFxFov 
==================
*/
void idPlayer::StartFxFov( float duration ) { 
	fxFov = true;
	PostEventSec( &EV_Player_StopFxFov, duration );
}

/*
==================
idPlayer::Event_EnableWeapon 
==================
*/
void idPlayer::Event_EnableWeapon( void ) {
	gameLocal.world->spawnArgs.SetBool( "no_Weapons", 0 );
	Give( "weapon", spawnArgs.GetString( va( "def_weapon%d", 0 ) ) );
 	hiddenWeapon = false;
	weaponEnabled = true;
	if ( weapon ) {
 		weapon->ExitCinematic();
	}
	ShowCrosshair();
}

/*
==================
idPlayer::Event_DisableWeapon
==================
*/
void idPlayer::Event_DisableWeapon( void ) {
 	hiddenWeapon = true;
	weaponEnabled = false;
   	if ( weapon ) {
		weapon->EnterCinematic();
   	}
	HideCrosshair();
}

/*
==================
idPlayer::Event_GetCurrentWeapon
==================
*/
void idPlayer::Event_GetCurrentWeapon( void ) {
	if ( currentWeapon >= 0 ) {
		idThread::ReturnString( spawnArgs.GetString( va( "def_weapon%d", currentWeapon ) ) );
	} else {
		idThread::ReturnString( "" );
	}
}

/*
==================
idPlayer::Event_GetPreviousWeapon
==================
*/
void idPlayer::Event_GetPreviousWeapon( void ) {
	if ( previousWeapon >= 0 ) {
		int pw = ( gameLocal.world->spawnArgs.GetBool( "no_Weapons" ) ) ? 0 : previousWeapon;
		idThread::ReturnString( spawnArgs.GetString( va( "def_weapon%d", pw) ) );
	} else {
		idThread::ReturnString( "def_weapon0" );
	}
}

/*
==================
idPlayer::Event_SelectWeapon
==================
*/
void idPlayer::Event_SelectWeapon( const char *weaponName ) {
	int i;
	int weaponNum;

	if ( gameLocal.isClient ) {
 		gameLocal.Warning( "Cannot switch weapons from script in multiplayer" );
 		return;
 	}

	weaponNum = -1;
	for( i = 0; i < MAX_WEAPONS; i++ ) {
		if ( inventory.weapons & ( 1 << i ) ) {
			const char *weap = spawnArgs.GetString( va( "def_weapon%d", i ) );
			if ( !idStr::Cmp( weap, weaponName ) ) {

				if ( !inventory.HasAmmo( weap ) ) {
					return;
				}
				weaponNum = i;
				break;
			}
		}
	}

	if ( weaponNum < 0 ) {
		gameLocal.Warning( "%s is not carrying weapon '%s'", name.c_str(), weaponName );
		return;
	}

	hiddenWeapon = false;
	idealWeapon = weaponNum;

 	UpdateHudWeapon();
}

/*
==================
idPlayer::Event_GetAmmoData
==================
*/
void idPlayer::Event_GetAmmoData( const char *ammoClass ) {

	idVec3	weaponAmmo;

	//ammo vector is this: current ammo count, max ammo count, and %
	weaponAmmo.x = inventory.ammo[ inventory.AmmoIndexForAmmoClass( ammoClass) ];
	weaponAmmo.y = inventory.MaxAmmoForAmmoClass( this, ammoClass );

	if( weaponAmmo.y == 0)
		weaponAmmo.z = 0;
	else
		weaponAmmo.z = (float)(weaponAmmo.x / weaponAmmo.y);

	idThread::ReturnVector( weaponAmmo);
}

/*
==================
idPlayer::Event_RefillAmmo
==================
*/
void idPlayer::Event_RefillAmmo( void ) {
	int a;
	for ( int i = 0; i < MAX_WEAPONS; i++ ) {
		if ( inventory.weapons & ( 1 << i ) ) {
			const char *weap = spawnArgs.GetString( va( "def_weapon%d", i ) );
			if ( weap && *weap ) {
				a = inventory.AmmoIndexForWeaponIndex( i );
				inventory.ammo[ a ] = inventory.MaxAmmoForAmmoClass( this, rvWeapon::GetAmmoNameForIndex( a ) );
			}
		}
	}
}

/*
==================
idPlayer::Event_AllowFallDamage
==================
*/
void idPlayer::Event_AllowFallDamage( int toggle ) {
	if( toggle )	{
		pfl.noFallingDamage = false;
	} else {
		pfl.noFallingDamage = true;
	}

}
/*
==================
idPlayer::Event_GetWeaponEntity
==================
*/
void idPlayer::Event_GetWeaponEntity( void ) {
	idThread::ReturnEntity( weaponViewModel );
}

/*
==================
idPlayer::Event_HideDatabaseEntry
==================
*/
void idPlayer::Event_HideDatabaseEntry ( void ) {
	if ( hud ) {
		hud->HandleNamedEvent( "closeDatabaseEntry" );
	}
}

/*
==================
idPlayer::Event_ZoomIn
==================
*/
void idPlayer::Event_ZoomIn ( void ) {
	float currentFov;
	float t;
	
	if ( zoomed ) {
		return;
	}
	
	if ( vehicleController.IsDriving() ) {
		rvVehicle * vehicle				= vehicleController.GetVehicle();
		rvVehiclePosition * position	= vehicle ? vehicle->GetPosition( vehicleController.GetPosition() ) : 0;
		rvVehicleWeapon * weapon		= position ? position->GetActiveWeapon() : 0;

		if( !weapon ) {
			// this should only happen in fringe cases - zooming in while dead, etc
			zoomFov.Init( gameLocal.time, 0, DefaultFov(), DefaultFov() );
			zoomed = false;
			return;
		}

		currentFov = CalcFov ( true );
		const float defaultFov = DefaultFov();
		const float zoomTargetFov = Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) );
		t = Player_CalcZoomFraction( currentFov, defaultFov, zoomTargetFov ) * weapon->GetZoomTime();

		zoomFov.Init( gameLocal.time, SEC2MS(t), currentFov, zoomTargetFov );
				
		zoomed = true;
		lastPresentedScopeGui = NULL;
		weapon->UpdateRetainedScope();
		if ( weapon->GetZoomGui() )	{
			weapon->GetZoomGui()->HandleNamedEvent ( "zoomIn" );
			if ( weaponViewModel ) {
				weaponViewModel->StartSound ( "snd_zoomin", SND_CHANNEL_ANY, 0, false, NULL );
			}
		}
	} else if ( weapon && this->weaponEnabled ) {
		currentFov = CalcFov ( true );
		const float defaultFov = DefaultFov();
		const float zoomTargetFov = Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) );
		t = Player_CalcZoomFraction( currentFov, defaultFov, zoomTargetFov ) * weapon->GetZoomTime();

		zoomFov.Init( gameLocal.time, SEC2MS(t), currentFov, zoomTargetFov );
				
		zoomed = true;
		lastPresentedScopeGui = NULL;
		weapon->UpdateRetainedScope();
		if ( weapon->GetZoomGui() )	{
			weapon->GetZoomGui()->HandleNamedEvent ( "zoomIn" );
			if ( weaponViewModel ) {
				weaponViewModel->StartSound ( "snd_zoomin", SND_CHANNEL_ANY, 0, false, NULL );
			}
		}
	}
}

/*
==================
idPlayer::Event_ZoomOut
==================
*/
void idPlayer::Event_ZoomOut ( void ) {
	float t;
	float currentFov;

	if ( !zoomed ) {
		return;
	}
	
	if ( vehicleController.IsDriving() ) {
		rvVehicle * vehicle				= vehicleController.GetVehicle();
		rvVehiclePosition * position	= vehicle ? vehicle->GetPosition( vehicleController.GetPosition() ) : 0;
		rvVehicleWeapon * weapon		= position ? position->GetActiveWeapon() : 0;

		if( !weapon ) {
			// this should only happen in fringe cases - zooming out while dead, etc
			zoomFov.Init( gameLocal.time, 0, DefaultFov(), DefaultFov() );
			zoomed = false;
			return;
		}

		currentFov = CalcFov ( true );
		const float defaultFov = DefaultFov();
		const float zoomTargetFov = Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) );
		t = ( 1.0f - Player_CalcZoomFraction( currentFov, defaultFov, zoomTargetFov ) ) * weapon->GetZoomTime();

		zoomFov.Init( gameLocal.time, SEC2MS(t), currentFov, DefaultFov() );
		zoomed = false;
		lastPresentedScopeGui = NULL;
		if ( weapon->GetZoomGui() && weaponViewModel )	{
			weaponViewModel->StartSound ( "snd_zoomout", SND_CHANNEL_ANY, 0, false, NULL );
		}
	} else {
		if( !weapon ) {
			// this should only happen in fringe cases - zooming out while dead, etc
			zoomFov.Init( gameLocal.time, 0, DefaultFov(), DefaultFov() );
			zoomed = false;
			return;
		}

		currentFov = CalcFov ( true );
		const float defaultFov = DefaultFov();
		const float zoomTargetFov = Player_CalcAspectAgnosticZoomFov( static_cast<float>( weapon->GetZoomFov() ) );
		t = ( 1.0f - Player_CalcZoomFraction( currentFov, defaultFov, zoomTargetFov ) ) * weapon->GetZoomTime();

		zoomFov.Init( gameLocal.time, SEC2MS(t), currentFov, DefaultFov() );
		zoomed = false;
		lastPresentedScopeGui = NULL;
		if ( weapon->GetZoomGui() && weaponViewModel )	{
			weaponViewModel->StartSound( "snd_zoomout", SND_CHANNEL_ANY, 0, false, NULL );
		}
	}
}

/*
==================
idPlayer::TeleportDeath
==================
*/
void idPlayer::TeleportDeath( int killer ) {
	teleportKiller = killer;
}

/*
==================
idPlayer::Event_ExitTeleporter
==================
*/
void idPlayer::Event_ExitTeleporter( void ) {
	idEntity	*exitEnt;
	float		pushVel;

	// verify and setup
 	exitEnt = teleportEntity;
 	if ( !exitEnt ) {
		common->DPrintf( "Event_ExitTeleporter player %d while not being teleported\n", entityNumber );
		return;
	}

	pushVel = exitEnt->spawnArgs.GetFloat( "push", "300" );

 	if ( gameLocal.isServer && !spectating ) {
 		ServerSendInstanceEvent( EVENT_EXIT_TELEPORTER, NULL, false, -1 );
   	}

	SetPrivateCameraView( NULL );
	// setup origin and push according to the exit target
	SetOrigin( exitEnt->GetPhysics()->GetOrigin() + idVec3( 0, 0, CM_CLIP_EPSILON ) );
	SetViewAngles( exitEnt->GetPhysics()->GetAxis().ToAngles() );
	physicsObj.SetLinearVelocity( exitEnt->GetPhysics()->GetAxis()[ 0 ] * pushVel );
	physicsObj.ClearPushedVelocity( );
	// teleport fx
	playerView.Flash( colorWhite, 120 );

 	// clear the ik heights so model doesn't appear in the wrong place
 	walkIK.EnableAll();

	UpdateVisuals();

	gameLocal.PlayEffect( spawnArgs, "fx_teleport", GetPhysics()->GetOrigin(), idVec3(0,0,1).ToMat3(), false, vec3_origin );

	StartSound( "snd_teleport_exit", SND_CHANNEL_ANY, 0, false, NULL );

	if ( teleportKiller != -1 ) {
		// we got killed while being teleported
		Damage( gameLocal.entities[ teleportKiller ], gameLocal.entities[ teleportKiller ], vec3_origin, "damage_telefrag", 1.0f, INVALID_JOINT );
		teleportKiller = -1;
	} else {
		// kill anything that would have waited at teleport exit
		gameLocal.KillBox( this );
	}
 	teleportEntity = NULL;
}

/*
===============
idPlayer::Event_DamageOverTimeEffect
===============
*/
void idPlayer::Event_DamageOverTimeEffect( int endTime, int interval, const char *damageDefName ) {
	const idDeclEntityDef *damageDef = gameLocal.FindEntityDef( damageDefName, false );
	if ( damageDef ) {
		rvClientCrawlEffect* effect;

		// mwhitlock: Dynamic memory consolidation
		RV_PUSH_SYS_HEAP_ID(RV_HEAP_ID_MULTIPLE_FRAME);
		effect = new rvClientCrawlEffect( gameLocal.GetEffect ( damageDef->dict, "fx_dot" ), GetWeaponViewModel(), interval );
		RV_POP_HEAP();

		effect->Play ( gameLocal.time, false );
		if ( endTime == -1 || gameLocal.GetTime() + interval <= endTime ) {
			//post it again
			PostEventMS( &EV_DamageOverTimeEffect, interval, endTime, interval, damageDefName );
		}
	}
}

/*
===============
idPlayer::LocalClientPredictionThink
===============
*/
void idPlayer::LocalClientPredictionThink( void ) {
	renderEntity_t *headRenderEnt;

	oldFlags = usercmd.flags;
	oldButtons = usercmd.buttons;

	usercmd = gameLocal.usercmds[ IsFakeClient() ? MAX_CLIENTS : entityNumber ];

	buttonMask &= usercmd.buttons;
	usercmd.buttons &= ~buttonMask;
	ApplyWeaponWheelInputMask();
	ApplyQuickChatInputMask();

	// Spectators use attack to cycle cameras, including the offline demo viewer.
	// Their inactive weapon state must not consume that camera command.
	if ( !spectating && idealWeapon != currentWeapon ) {
		usercmd.buttons &= ~BUTTON_ATTACK;		
	}

	// openQ4: attack lockout.  Quake Live freezes weapons while a round is
	// being set up or has just been decided; this is the equivalent of its
	// PMF_ATTACK_LOCKOUT pmove flag, applied where the usercmd is taken in.
	if ( !spectating && gameLocal.isMultiplayer && gameLocal.mpGame.GetGameState() != NULL && gameLocal.mpGame.GetGameState()->WeaponsLocked() ) {
		usercmd.buttons &= ~BUTTON_ATTACK;
	}

 	// clear the ik before we do anything else so the skeleton doesn't get updated twice
 	walkIK.ClearJointMods();

	if ( gameLocal.isNewFrame ) {
		if ( ( usercmd.flags & UCF_IMPULSE_SEQUENCE ) != ( oldFlags & UCF_IMPULSE_SEQUENCE ) ) {
			PerformImpulse( usercmd.impulse );
		}
	}

	if ( forceScoreBoard && forceScoreBoardTime && gameLocal.time > forceScoreBoardTime ) {
		forceScoreBoardTime = 0;
		forceScoreBoard = false;
	}
	scoreBoardOpen = ( ( usercmd.buttons & BUTTON_SCORES ) != 0 || forceScoreBoard );

	if ( gameLocal.isNewFrame ) UpdateWeaponWheel();
	if ( gameLocal.isNewFrame ) UpdateQuickChat();

	// zooming
	bool zoom = (usercmd.buttons & BUTTON_ZOOM) && CanZoom();
	if ( zoom != zoomed ) {
		if ( zoom ) {
			ProcessEvent( &EV_Player_ZoomIn );
		} else {
			ProcessEvent( &EV_Player_ZoomOut );
		}
	}

	if ( IsInVehicle( ) ) {	
		vehicleController.SetInput( usercmd, viewAngles );
				
		// calculate the exact bobbed view position, which is used to
		// position the view weapon, among other things
		CalculateFirstPersonView();

		// this may use firstPersonView, or a thirdPeoson / camera view
		CalculateRenderView();

		UpdateLocation();

		if ( !fl.hidden ) {
			UpdateAnimation();
			UpdateMultiplayerVisibilityEffects( NULL );
			Present();
		}			
		
		return;
	}

	AdjustSpeed();

	UpdateViewAngles();

	// openQ4 MP-26: keep client prediction gravity in sync with Horde Wildcard
	// waves (Low Gravity / Pinball Night) so jumps never rubber-band on clients.
	if ( gameLocal.isMultiplayer && !noclip && !spectating ) {
		UpdateGravity();
	}

 	if ( !isLagged ) {
 		// don't allow client to move when lagged
		predictedUpdated = false;
 		Move();
		ReportVRRoomScaleWalk();

		// predict collisions with items
		if ( !noclip && !spectating && ( health > 0 ) && !IsHidden() ) {
			TouchTriggers( &idItem::GetClassType() );
		} else if ( spectating && !noclip ) {
			// predict teleports for specs
			TouchTriggers( &idTrigger_Multi::GetClassType() );
		}
 	}

	// update GUIs, Items, and character interactions
	UpdateFocus();

	// service animations
 	if ( !spectating && !af.IsActive() ) {
    	UpdateConditions();
		UpdateAnimState();
		CheckBlink();
	}

	// clear out our pain flag so we can tell if we recieve any damage between now and the next time we think
	pfl.pain = false;

	if ( !af.IsActive() ) {
		AdjustBodyAngles();
	}

	// calculate the exact bobbed view position, which is used to
	// position the view weapon, among other things
	CalculateFirstPersonView();

	// this may use firstPersonView, or a thirdPerson / camera view
	CalculateRenderView();

	if ( IsFakeClient() && spectating ) {
		UpdateSpectating();
	}

 	if ( !gameLocal.inCinematic && weaponViewModel && ( health > 0 ) && !( gameLocal.isMultiplayer && spectating ) ) {
		UpdateWeapon();
	}

// openQ4 BEGIN
	// A client never runs Think, so without this the air reservoir never drains here and the HUD
	// air bar sits at full while the server quietly drowns you. The damage and the gurp inside
	// UpdateAir are server-guarded, so this only drives the local readout and its cues, from the
	// same water level the server derives.
	// The reservoir is not part of the snapshot, so it must step once per game frame: every
	// replay pass re-runs this function, and a lead of N frames drained it N+1 times as fast as
	// the server's.
	if ( gameLocal.isNewFrame ) {
		UpdateAir();
	}
// openQ4 END

	// openQ4: the HUD shows the last pass; each replay pass republished it
	if ( gameLocal.isLastPredictFrame ) {
		UpdateHud();
	}

 	if ( gameLocal.isNewFrame ) {
 		UpdatePowerUps();
 	}

	PresentClassicHook();

 	UpdateDeathSkin( false );

	UpdateDeathShader( deathStateHitch );

	if( gameLocal.isMultiplayer ) {
		if ( clientHead.GetEntity() ) {
			headRenderEnt = clientHead.GetEntity()->GetRenderEntity();
		} else {
			headRenderEnt = NULL;
		}
	} else {
		if ( head.GetEntity() ) {
			headRenderEnt = head.GetEntity()->GetRenderEntity();
		} else {
			headRenderEnt = NULL;
		}
	}

 	if ( headRenderEnt ) {
		// in MP, powerup skin overrides influence 	
		if ( powerUpSkin ) {
			headRenderEnt->customSkin = powerUpSkin;
		} else if ( influenceSkin ) {
			headRenderEnt->customSkin = influenceSkin;
		} else {
			headRenderEnt->customSkin = headSkin;
		}
 		
		headRenderEnt->suppressSurfaceInViewID = entityNumber + 1;
 	}

	// always show your own shadow
	renderEntity.suppressLOD = 1;
	if ( headRenderEnt ) {
		headRenderEnt->suppressLOD = 1;
	}

	DrawShadow( headRenderEnt );

	// Never cast shadows from our first-person muzzle flash or flashlight.
	const int suppressShadowLightId = weapon ? weapon->GetFirstPersonShadowSuppressLightId() : ( rvWeapon::WPLIGHT_MUZZLEFLASH + 1 ) * 100 + entityNumber;
	renderEntity.suppressShadowInLightID = suppressShadowLightId;
	if ( headRenderEnt ) {
 		headRenderEnt->suppressShadowInLightID = renderEntity.suppressShadowInLightID;
  	}

 	if ( !gameLocal.inCinematic ) {
 		UpdateAnimation();
 	}

	UpdateMultiplayerVisibilityEffects( headRenderEnt );
	Present();

 	LinkCombat();
}

/*
===============
idPlayer::AllowsFullRemotePrediction

Whether this remote player may be re-simulated on the engine's replay passes rather than only
on the leading one.

The server relays each in-PVS client's REAL usercmds for the first net_serverMaxUsercmdRelay
tics and idAsyncNetwork::DuplicateUsercmd holds the last one after that, so the commands to
re-simulate with are already on hand - the engine files them per frame index and hands one over
per replay pass.

The tic budget exists because idAsyncClient clamps its game time to net_clientMaxPrediction,
which is 1000 ms - 62 tics.  One post-stall recovery frame would otherwise hand over 62 replay
tics for every visible player at once.
===============
*/
bool idPlayer::AllowsFullRemotePrediction( void ) const {
	if ( !gameLocal.isMultiplayer || !gameLocal.isClient ) {
		return false;
	}
	if ( !net_mpPredictMode.GetBool() ) {
		return false;
	}
	// A corpse, a ragdoll, a spectator and a vehicle occupant are all driven by something other
	// than plain player movement, so re-running Move() for them predicts nothing.
	if ( health <= 0 || IsActiveAF() || spectating || IsInVehicle() ) {
		return false;
	}
	return remotePredictedTics < net_mpPredictMaxFrames.GetInteger();
}

/*
===============
idPlayer::NonLocalClientPredictionThink
===============
*/
#define LIMITED_PREDICTION		1

void idPlayer::NonLocalClientPredictionThink( void ) {
	assert( !IsFakeClient() );

	renderEntity_t *headRenderEnt;

	oldFlags = usercmd.flags;
	oldButtons = usercmd.buttons;

	usercmd = gameLocal.usercmds[ entityNumber ];

	buttonMask &= usercmd.buttons;
	usercmd.buttons &= ~buttonMask;
	ApplyWeaponWheelInputMask();
	ApplyQuickChatInputMask();

	//jshepard: added this to make sure clients can see other clients and the host switching weapons
	if ( !spectating && idealWeapon != currentWeapon )	{
		usercmd.buttons &= ~BUTTON_ATTACK;		
	}

	// openQ4: attack lockout.  Quake Live freezes weapons while a round is
	// being set up or has just been decided; this is the equivalent of its
	// PMF_ATTACK_LOCKOUT pmove flag, applied where the usercmd is taken in.
	if ( !spectating && gameLocal.isMultiplayer && gameLocal.mpGame.GetGameState() != NULL && gameLocal.mpGame.GetGameState()->WeaponsLocked() ) {
		usercmd.buttons &= ~BUTTON_ATTACK;
	}

 	// clear the ik before we do anything else so the skeleton doesn't get updated twice
 	walkIK.ClearJointMods();

	if ( gameLocal.isNewFrame ) {
		if ( ( usercmd.flags & UCF_IMPULSE_SEQUENCE ) != ( oldFlags & UCF_IMPULSE_SEQUENCE ) ) {
			PerformImpulse( usercmd.impulse );
		}
	}

	if ( forceScoreBoard && forceScoreBoardTime && gameLocal.time > forceScoreBoardTime ) {
		forceScoreBoardTime = 0;
		forceScoreBoard = false;
	}
	scoreBoardOpen = ( ( usercmd.buttons & BUTTON_SCORES ) != 0 || forceScoreBoard );

	if ( gameLocal.isNewFrame ) UpdateWeaponWheel();
	if ( gameLocal.isNewFrame ) UpdateQuickChat();

	// zooming
	bool zoom = (usercmd.buttons & BUTTON_ZOOM) && CanZoom();
	if ( zoom != zoomed ) {
		if ( zoom ) {
			ProcessEvent( &EV_Player_ZoomIn );
		} else {
			ProcessEvent( &EV_Player_ZoomOut );
		}
	}

#if !LIMITED_PREDICTION
	if ( IsInVehicle ( ) ) {	
		vehicleController.SetInput ( usercmd, viewAngles );

		// calculate the exact bobbed view position, which is used to
		// position the view weapon, among other things
		CalculateFirstPersonView();

		// this may use firstPersonView, or a thirdPeoson / camera view
		CalculateRenderView();

		UpdateLocation();

		if ( !fl.hidden ) {
			UpdateAnimation();
			UpdateMultiplayerVisibilityEffects( NULL );
			Present();
		}			
		
		return;
	}
#endif

	AdjustSpeed();

	UpdateViewAngles();

	if ( !isLagged ) {
 		// don't allow client to move when lagged
		predictedUpdated = false;
		// Raven ran this only on the leading pass, with the note "only running on new frames
		// causes prediction errors even when the input does not change!".  They were right: it
		// leaves a remote a whole client lead behind the server.  See
		// AllowsFullRemotePrediction.
		//
		// Re-simulating a tic is safe because one-shots are gated at the SINK, not at the caller -
		// idEntity::StartSound, StartSoundShader, both PlayEffect overloads, StopSound, Present and
		// ServerSendEvent all early-out on !gameLocal.isNewFrame - and every tic is the leading
		// pass of exactly one chain, because idGameLocal::ClientPrediction takes isNewFrame from a
		// monotonic high-water mark.  So a transition fires once, on its leading pass, and is
		// swallowed on every re-simulation of that same tic.
		//
		// MAINTENANCE: any future per-tic side effect added to Move() that is NOT routed through
		// those sinks will run once per replay pass.
		if ( gameLocal.isNewFrame ) {
 			Move();
		} else if ( AllowsFullRemotePrediction() ) {
			remotePredictedTics++;
			remoteChainResimulatedTics++;
			Move();
		} else {
			PredictionErrorDecay();
		}
 	}

#if defined( _XENON ) || !LIMITED_PREDICTION
	// update GUIs, Items, and character interactions
	UpdateFocus();
#endif

	// service animations
 	if ( !spectating && !af.IsActive() ) {
    	UpdateConditions();
		UpdateAnimState();
		CheckBlink();
	}

	// clear out our pain flag so we can tell if we recieve any damage between now and the next time we think
	pfl.pain = false;

	if ( !af.IsActive() ) {
		AdjustBodyAngles();
	}

	// calculate the exact bobbed view position, which is used to
	// position the view weapon, among other things
	CalculateFirstPersonView();

 	if ( !gameLocal.inCinematic && weaponViewModel && ( health > 0 ) && !( gameLocal.isMultiplayer && spectating ) ) {
		UpdateWeapon();
	}

	if ( gameLocal.isLastPredictFrame ) {
		// this may use firstPersonView, or a thirdPerson / camera view
		CalculateRenderView();

		UpdateHud();
 		UpdatePowerUps();
		PresentClassicHook();
 	}

//#if !LIMITED_PREDICTION
 	UpdateDeathSkin( false );

	UpdateDeathShader( deathStateHitch );
//#endif

	if( gameLocal.isMultiplayer ) {
		if ( clientHead.GetEntity() ) {
			headRenderEnt = clientHead.GetEntity()->GetRenderEntity();
		} else {
			headRenderEnt = NULL;
		}
	} else {
		if ( head.GetEntity() ) {
			headRenderEnt = head.GetEntity()->GetRenderEntity();
		} else {
			headRenderEnt = NULL;
		}
	}

	if ( headRenderEnt ) {
		// in MP, powerup skin overrides influence 	
		if ( powerUpSkin ) {
			headRenderEnt->customSkin = powerUpSkin;
		} else if ( influenceSkin ) {
 			headRenderEnt->customSkin = influenceSkin;
 		} else {
 			headRenderEnt->customSkin = headSkin;
 		}
 	}

	// always show your own shadow
	renderEntity.suppressLOD = 1;
	if ( headRenderEnt ) {
		headRenderEnt->suppressLOD = 1;
	}

	DrawShadow( headRenderEnt );

	// Never cast shadows from our first-person muzzle flash or flashlight.
	const int suppressShadowLightId = weapon ? weapon->GetFirstPersonShadowSuppressLightId() : ( rvWeapon::WPLIGHT_MUZZLEFLASH + 1 ) * 100 + entityNumber;
	renderEntity.suppressShadowInLightID = suppressShadowLightId;
	if ( headRenderEnt ) {
 		headRenderEnt->suppressShadowInLightID = renderEntity.suppressShadowInLightID;
  	}

 	if ( !gameLocal.inCinematic ) {
 		UpdateAnimation();
 	}

	UpdateMultiplayerVisibilityEffects( headRenderEnt );
	Present();

 	LinkCombat();
}

/*
================
idPlayer::ClientPredictionThink
================
*/
void idPlayer::ClientPredictionThink( void ) {	
	// common code for both the local & non local clients
	if ( reloadModel ) {
		LoadDeferredModel();
		reloadModel = false;
	}

	if ( entityNumber == gameLocal.GetDemoFollowClient() ) {
		LocalClientPredictionThink();
		return;
	}

	if ( IsLocalClient() ) {
		LocalClientPredictionThink();
		return;
	}

	assert( gameLocal.localClientNum >= 0 );
	idPlayer *p = gameLocal.GetClientByNum( gameLocal.localClientNum );
	if ( p && p->spectating && p->spectator == entityNumber ) {
		LocalClientPredictionThink();
		return;
	}

	NonLocalClientPredictionThink();
}

/*
================
idPlayer::GetMasterPosition
================
*/
bool idPlayer::GetMasterPosition( idVec3 &masterOrigin, idMat3 &masterAxis ) const {
	if( !IsInVehicle() ) {
		return idActor::GetMasterPosition( masterOrigin, masterAxis );	
	}
	
	vehicleController.GetDriverPosition( masterOrigin, masterAxis );
	return true;
}

/*
===============
idPlayer::PredictionErrorDecay
===============
*/
void idPlayer::PredictionErrorDecay( void ) {
	if ( predictedUpdated ) {
		return;
	}

	if ( net_predictionErrorDecay.GetFloat() <= 0.0f ) {
		idMat3 renderAxis = viewAxis * GetPhysics()->GetAxis();
		idVec3 renderOrigin = GetPhysics()->GetOrigin() + modelOffset * renderAxis;
		predictedOrigin = renderOrigin;
		if ( gameLocal.isMultiplayer ) {
			predictedAngles = viewAngles;
		}
		return;
	}

	if ( gameLocal.framenum >= predictedFrame ) {
		idMat3 renderAxis = viewAxis * GetPhysics()->GetAxis();
		idVec3 renderOrigin = GetPhysics()->GetOrigin() + modelOffset * renderAxis;

		if ( gameLocal.framenum == predictedFrame ) {

			predictionOriginError = predictedOrigin - renderOrigin;
			predictionAnglesError = predictedAngles - viewAngles;
			predictionAnglesError.Normalize180();
			predictionErrorTime = gameLocal.time;

			// retail multiplayer only: single player keeps its stock decay on the spawn frame
			if ( gameLocal.isMultiplayer ) {
				// skip doing error decay if the error is too high to be due to misprediction
				// this would take care of stray cases where we fail to mark that no decaying should happen
				if ( predictionOriginError.Length() > 64.0f ) {
					if ( net_showPredictionError.GetInteger() == entityNumber ) {
						//renderSystem->DebugGraph( 1.0f, 0.0f, 1.0f, colorRed );
					}
					idMat3 renderAxis = viewAxis * GetPhysics()->GetAxis();
					idVec3 renderOrigin = GetPhysics()->GetOrigin() + modelOffset * renderAxis;
					predictedOrigin = renderOrigin;
					predictedAngles = viewAngles;
					predictedFrame = gameLocal.framenum;
					remotePredictedTics = 0;
					return;
				}
			}

			if ( net_showPredictionError.GetInteger() == entityNumber ) {
				//renderSystem->DebugGraph( predictionOriginError.Length(), 0.0f, 100.0f, colorGreen );
				//renderSystem->DebugGraph( predictionAnglesError.Length(), 0.0f, 180.0f, colorBlue );
			}
		}

		int t = gameLocal.time - predictionErrorTime;
		float f = ( net_predictionErrorDecay.GetFloat() - t ) / net_predictionErrorDecay.GetFloat();
		if ( f > 0.0f && f < 1.0f ) {
			predictedOrigin = renderOrigin + f * predictionOriginError;
			predictedAngles = viewAngles + f * predictionAnglesError;
			predictedAngles.Normalize180();
		} else {
			predictedOrigin = renderOrigin;
			predictedAngles = viewAngles;
		}

		predictedFrame = gameLocal.framenum;
	remotePredictedTics = 0;

	}

	viewAngles = predictedAngles;
	// adjust them now so they are right for the bound objects ( head and weapon )
	AdjustBodyAngles();

	predictedUpdated = true;
}

/*
===============
idPlayer::WantSmoothing
===============
*/
bool idPlayer::WantSmoothing( void ) const {
	if ( !gameLocal.isClient ) {
		return false;
	}
	if ( net_predictionErrorDecay.GetFloat() <= 0.0f ) {
		return false;
	}
	return true;
}

/*
================
idPlayer::GetPhysicsToVisualTransform
================
*/
bool idPlayer::GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis ) {
	if ( af.IsActive() ) {
		af.GetPhysicsToVisualTransform( origin, axis );
		return true;
	}

	if ( vehicleController.IsDriving() ) {
		vehicleController.GetDriverPosition( origin, axis );
		origin.Zero();
		return true;
	}

	PredictionErrorDecay();

	// smoothen the rendered origin and angles of other clients
	if ( gameLocal.framenum >= predictedFrame && WantSmoothing() ) {

		axis = idAngles( 0.0f, predictedAngles.yaw, 0.0f ).ToMat3();
		origin = ( predictedOrigin - GetPhysics()->GetOrigin() ) * axis.Transpose();

	} else {

		axis = viewAxis;
		origin = modelOffset;

	}

	return true;
}

/*
================
idPlayer::GetPhysicsToSoundTransform
================
*/
bool idPlayer::GetPhysicsToSoundTransform( idVec3 &origin, idMat3 &axis ) {
	idCamera *camera;

	if ( privateCameraView ) {
		camera = privateCameraView;
	} else {
		camera = gameLocal.GetCamera();
	}

	if ( camera ) {
		renderView_t view;

		memset( &view, 0, sizeof( view ) );
		camera->GetViewParms( &view );
		origin = view.vieworg;
		axis = view.viewaxis;
		return true;
	} else {
		return idActor::GetPhysicsToSoundTransform( origin, axis );
	}
}

/*
================
idPlayer::WriteToSnapshot
================
*/
void idPlayer::WriteToSnapshot( idBitMsgDelta &msg ) const {
	assert( !IsFakeClient() );

	physicsObj.WriteToSnapshot( msg );
	WriteBindToSnapshot( msg );
	msg.WriteDeltaFloat( 0.0f, deltaViewAngles[0] );
	msg.WriteDeltaFloat( 0.0f, deltaViewAngles[1] );
	msg.WriteDeltaFloat( 0.0f, deltaViewAngles[2] );
	msg.WriteShort( health );
	msg.WriteByte( inventory.armor );
	// openQ4: Classic ruleset state.  Both ends latch the ruleset from the same server
	// info at map load, so only Classic maps (and Classic demos) carry these bits.
	if ( gameLocal.IsClassicRuleset() ) {
		msg.WriteBits( inventory.armorTier, CLASSIC_ARMOR_TIER_BITS );
		msg.WriteBits( classicHookState, CLASSIC_HOOK_STATE_BITS );
		if ( classicHookState == CLASSIC_HOOK_FLYING ) {
			// the throw, from which every end works out where the hook is
			msg.WriteFloat( classicHookStart[0] );
			msg.WriteFloat( classicHookStart[1] );
			msg.WriteFloat( classicHookStart[2] );
			msg.WriteFloat( classicHookDir[0] );
			msg.WriteFloat( classicHookDir[1] );
			msg.WriteFloat( classicHookDir[2] );
			msg.WriteLong( classicHookFireTime );
		} else if ( classicHookState == CLASSIC_HOOK_ATTACHED ) {
			msg.WriteFloat( classicHookOrigin[0] );
			msg.WriteFloat( classicHookOrigin[1] );
			msg.WriteFloat( classicHookOrigin[2] );
		}
	}
 	msg.WriteBits( lastDamageDef, gameLocal.entityDefBits );
	msg.WriteDir( lastDamageDir, 9 );
	msg.WriteShort( lastDamageLocation );
	msg.WriteBits( idealWeapon, -idMath::BitsForInteger( MAX_WEAPONS ) );
	msg.WriteBits( inventory.weapons, MAX_WEAPONS );
	msg.WriteBits( weaponViewModel.GetSpawnId(), 32 );
	msg.WriteBits( weaponWorldModel.GetSpawnId(), 32 );
	msg.WriteBits( spectator, idMath::BitsForInteger( MAX_CLIENTS ) );
 	msg.WriteBits( weaponGone, 1 );
 	msg.WriteBits( isLagged, 1 );
 	msg.WriteBits( isChatting, 1 );
	msg.WriteLong( connectTime );
	msg.WriteByte( lastKiller ? lastKiller->entityNumber : 255 );
 	
 	if ( weapon ) {
 		msg.WriteBits( 1, 1 );
 		weapon->WriteToSnapshot( msg );
 	} else {
 		msg.WriteBits( 0, 1 );
 	}
	msg.WriteBits( inBuyZone, 1 );
	msg.WriteLong( (int)buyMenuCash );
	WriteWeaponModsToSnapshot( msg );
}

/*
================
idPlayer::WriteWeaponModsToSnapshot

openQ4: the weapon mods a buying mode sells (mp/Buying.cpp) change how the
weapon fires, and every client builds the weapon from them: which weapons
carry mods, then each one's mod bits.
================
*/
void idPlayer::WriteWeaponModsToSnapshot( idBitMsgDelta &msg ) const {
	int moddedWeapons = 0;
	for ( int i = 0; i < MAX_WEAPONS; i++ ) {
		if ( inventory.weaponMods[ i ] & WEAPON_MODS_SNAPSHOT_MASK ) {
			moddedWeapons |= ( 1 << i );
		}
	}
	msg.WriteBits( moddedWeapons, MAX_WEAPONS );
	for ( int i = 0; i < MAX_WEAPONS; i++ ) {
		if ( moddedWeapons & ( 1 << i ) ) {
			msg.WriteBits( inventory.weaponMods[ i ] & WEAPON_MODS_SNAPSHOT_MASK, MAX_WEAPONMODS );
		}
	}
}

/*
================
idPlayer::ReadWeaponModsFromSnapshot
================
*/
void idPlayer::ReadWeaponModsFromSnapshot( const idBitMsgDelta &msg, int weaponMods[ MAX_WEAPONS ] ) {
	const int moddedWeapons = msg.ReadBits( MAX_WEAPONS );
	for ( int i = 0; i < MAX_WEAPONS; i++ ) {
		weaponMods[ i ] = ( moddedWeapons & ( 1 << i ) ) ? msg.ReadBits( MAX_WEAPONMODS ) : 0;
	}
}

/*
================
idPlayer::ReadFromSnapshot
================
*/
void idPlayer::ReadFromSnapshot( const idBitMsgDelta &msg ) {
	assert( !IsFakeClient() );

	int		i, oldHealth, newIdealWeapon, newWeaponSpawnId, newWeaponWorldSpawnId;
	bool	stateHitch;
	int		lastKillerEntity;
	playerPState_t decodedPhysics;
	idAngles decodedDeltaViewAngles;
	int decodedHealth;
	int decodedArmor;
	int decodedArmorTier = CLASSIC_ARMOR_NONE;
	int decodedHookState = CLASSIC_HOOK_NONE;
	idVec3 decodedHookOrigin = vec3_origin;
	idVec3 decodedHookStart = vec3_origin;
	idVec3 decodedHookDir = vec3_origin;
	int decodedHookFireTime = 0;
	int decodedLastDamageDef;
	idVec3 decodedLastDamageDir;
	int decodedLastDamageLocation;
	int decodedWeapons;
	int decodedSpectator;
	bool decodedWeaponGone;
	bool decodedIsLagged;
	bool decodedIsChatting;
	int decodedConnectTime;
	bool hasWeaponState;
	int decodedWeaponAmmo = 0;
	bool decodedInBuyZone;
	int decodedCash;
	int decodedWeaponMods[ MAX_WEAPONS ];

	if ( static_cast<unsigned int>( snapshotSequence ) - static_cast<unsigned int>( lastSnapshotSequence ) > 1u ) {
 		stateHitch = true;
 	} else {
 		stateHitch = false;
 	}
	// openQ4: the snapshots for this player the client missed (under jitter the channel drops
	// one that arrives after a later one, so a single miss is routine) and the game time since
	// it read the last one; see the spawn clock below.
	const unsigned int missedSnapshots = stateHitch ? static_cast<unsigned int>( snapshotSequence ) - static_cast<unsigned int>( lastSnapshotSequence ) - 1u : 0u;
	const int snapshotAge = gameLocal.time - lastSnapshotTime;
	oldHealth = health;
	// openQ4: what a death or a hit read across a gap shows. A gap in this player's
	// snapshots once meant it had been out of view, so a death found on its return was
	// hidden and silent and a hit showed nothing. But a single missed snapshot is a gap
	// as well, and jitter loses one routinely (above): the death or hit it carried came
	// with no death sound, the body hidden instead of falling, no pain, no view kick and
	// no damage direction on the HUD. Only a gap long enough to have been out of view
	// hides them now.
	const bool feedbackHitch = stateHitch && ( snapshotAge <= 0 || snapshotAge > FEEDBACK_HITCH_MSEC );

	if ( !physicsObj.DecodeSnapshotState( msg, decodedPhysics ) ) {
		return;
	}
	const int decodedBindInfo = DecodeBindSnapshotInfo( msg );
	decodedDeltaViewAngles[0] = msg.ReadDeltaFloat( 0.0f );
	decodedDeltaViewAngles[1] = msg.ReadDeltaFloat( 0.0f );
	decodedDeltaViewAngles[2] = msg.ReadDeltaFloat( 0.0f );
	decodedHealth = msg.ReadShort();
	decodedArmor = msg.ReadByte();
	// openQ4 MP-22: Quake 4 1.4.2 had no classic ruleset fields
	if ( gameLocal.IsClassicRuleset() && !gameLocal.RetailSnapshotFormat() ) {
		decodedArmorTier = msg.ReadBits( CLASSIC_ARMOR_TIER_BITS );
		decodedHookState = msg.ReadBits( CLASSIC_HOOK_STATE_BITS );
		if ( decodedHookState == CLASSIC_HOOK_FLYING ) {
			decodedHookStart[0] = msg.ReadFloat();
			decodedHookStart[1] = msg.ReadFloat();
			decodedHookStart[2] = msg.ReadFloat();
			decodedHookDir[0] = msg.ReadFloat();
			decodedHookDir[1] = msg.ReadFloat();
			decodedHookDir[2] = msg.ReadFloat();
			decodedHookFireTime = msg.ReadLong();
			decodedHookOrigin = decodedHookStart;
		} else if ( decodedHookState == CLASSIC_HOOK_ATTACHED ) {
			decodedHookOrigin[0] = msg.ReadFloat();
			decodedHookOrigin[1] = msg.ReadFloat();
			decodedHookOrigin[2] = msg.ReadFloat();
		} else if ( decodedHookState != CLASSIC_HOOK_NONE ) {
			msg.MarkReadOverflowed();
		}
	}
	decodedLastDamageDef = gameLocal.NetworkDeclIndex( DECL_ENTITYDEF, msg.ReadBits( gameLocal.entityDefBits ) );
	if ( decodedLastDamageDef < 0 || decodedLastDamageDef >= declManager->GetNumDecls( DECL_ENTITYDEF ) ) {
		// openQ4 MP-22: no definition in a retail recording's numbering
		msg.MarkReadOverflowed();
		decodedLastDamageDef = 0;
	}
	decodedLastDamageDir = msg.ReadDir( 9 );
	decodedLastDamageLocation = msg.ReadShort();
	newIdealWeapon = msg.ReadBits( -idMath::BitsForInteger( MAX_WEAPONS ) );
	if ( msg.IsReadOverflowed() || newIdealWeapon < -1 || newIdealWeapon >= MAX_WEAPONS ) {
		gameLocal.Warning( "ReadFromSnapshot: invalid ideal weapon %d", newIdealWeapon );
		msg.MarkReadOverflowed();
		return;
	}
	decodedWeapons = msg.ReadBits( MAX_WEAPONS );
	newWeaponSpawnId = msg.ReadBits( 32 );
	newWeaponWorldSpawnId = msg.ReadBits( 32 );
	decodedSpectator = msg.ReadBits( idMath::BitsForInteger( MAX_CLIENTS ) );
	if ( msg.IsReadOverflowed() || decodedSpectator < 0 || decodedSpectator >= MAX_CLIENTS ) {
		gameLocal.Warning( "ReadFromSnapshot: invalid spectator %d", decodedSpectator );
		msg.MarkReadOverflowed();
		return;
	}
	decodedWeaponGone = msg.ReadBits( 1 ) != 0;
	decodedIsLagged = msg.ReadBits( 1 ) != 0;
	decodedIsChatting = msg.ReadBits( 1 ) != 0;
	decodedConnectTime = msg.ReadLong();
	lastKillerEntity = msg.ReadByte();
	hasWeaponState = msg.ReadBits( 1 ) != 0;
	if ( hasWeaponState ) {
		decodedWeaponAmmo = rvWeapon::DecodeSnapshotAmmo( msg );
	}
	decodedInBuyZone = msg.ReadBits( 1 ) != 0;
	decodedCash = msg.ReadLong();
	if ( gameLocal.RetailSnapshotFormat() ) {
		// openQ4 MP-22: nor weapon mods
		memcpy( decodedWeaponMods, inventory.weaponMods, sizeof( decodedWeaponMods ) );
	} else {
		ReadWeaponModsFromSnapshot( msg, decodedWeaponMods );
	}
	if ( msg.IsReadOverflowed() ) {
		return;
	}

	lastSnapshotSequence = snapshotSequence;
	lastSnapshotTime = gameLocal.time;
	// A snapshot begins a new replay chain, so the re-simulation budget starts over.  It is
	// also the only point at which the client's prediction for a frame can be compared with
	// the server's authoritative state for that same frame.
	if ( net_mpPredictDebug.GetInteger() > 0 && gameLocal.isClient &&
		 entityNumber != gameLocal.localClientNum && !spectating && health > 0 ) {
		const float predictionError = ( physicsObj.GetOrigin() - decodedPhysics.origin ).Length();
		// The chain replayed lastChainReplayTics frames; every one this remote was not
		// re-simulated for left it a frame behind this client's predicted present.
		// errorUnits compares this client's state with the snapshot's older frame, so in mode 1
		// it includes the distance the remote was deliberately drawn ahead.
		const int poseAgeMS = Max( 0, gameLocal.lastChainReplayTics - remoteChainResimulatedTics ) * gameLocal.GetMSec();
		gameLocal.Printf( "MPPredict: client=%d mode=%d tics=%d chain=%d ageMS=%d errorUnits=%.2f\n",
			entityNumber, net_mpPredictMode.GetInteger(), remoteChainResimulatedTics, gameLocal.lastChainReplayTics,
			poseAgeMS, predictionError );
	}
	remoteChainResimulatedTics = 0;
	physicsObj.ApplySnapshotState( decodedPhysics );
	remotePredictedTics = 0;
	ApplyBindSnapshotInfo( decodedBindInfo );
	// openQ4 VR: the server set a new facing (a spawn, a teleporter) from this
	// client's usercmd, which a tracked weapon hand turns: the gun faces where
	// the player was meant to look. Turn the body by the angle between hand and
	// head, and the next usercmds face the head there instead.
	if ( entityNumber == gameLocal.localClientNum && vrSnapshotDeltaYawValid
			&& idMath::Fabs( idMath::AngleNormalize180( decodedDeltaViewAngles.yaw - vrSnapshotDeltaYaw ) ) > 0.001f ) {
		float handFromHead;
		if ( ( usercmd.buttons & BUTTON_VRAIM ) != 0 && GetVRHandFromHead( handFromHead ) ) {
			vrSystem->TurnBody( handFromHead );
			if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
				gameLocal.Printf( "VR facing from the server: %.1f, head turned onto it by %.1f\n",
					idMath::AngleNormalize180( SHORT2ANGLE( usercmd.angles[ YAW ] ) + decodedDeltaViewAngles.yaw ), handFromHead );
			}
		}
		vrModelYawValid = false;
	}
	vrSnapshotDeltaYaw = decodedDeltaViewAngles.yaw;
	vrSnapshotDeltaYawValid = true;
	deltaViewAngles = decodedDeltaViewAngles;
	health = decodedHealth;
	inventory.armor = decodedArmor;
	inventory.armorTier = decodedArmorTier;
	classicHookState = decodedHookState;
	classicHookOrigin = decodedHookOrigin;
	classicHookStart = decodedHookStart;
	classicHookDir = decodedHookDir;
	classicHookFireTime = decodedHookFireTime;
	lastDamageDef = decodedLastDamageDef;
	lastDamageDir = decodedLastDamageDir;
	lastDamageLocation = decodedLastDamageLocation;
	inventory.weapons = decodedWeapons;
	const int latchedSpectator = spectator;
	spectator = decodedSpectator;
	if ( spectating && latchedSpectator != spectator ) {
		// don't do any smoothing with this snapshot
		predictedFrame = gameLocal.framenum;
	remotePredictedTics = 0;
		
		if ( this == gameLocal.GetLocalPlayer() ) {
			// this is where the client updates their spectated player
			if ( gameLocal.gameType == GAME_TOURNEY ) {
				rvTourneyArena& arena = ((rvTourneyGameState*)gameLocal.mpGame.GetGameState())->GetArena( GetArena() );

				if( arena.GetPlayers()[ 0 ] == NULL || arena.GetPlayers()[ 1 ] == NULL || (spectator != arena.GetPlayers()[ 0 ]->entityNumber && spectator != arena.GetPlayers()[ 1 ]->entityNumber) ) {
					gameLocal.mpGame.tourneyGUI.ArenaSelect( GetArena(), TGH_BRACKET );
				} else if( spectator == arena.GetPlayers()[ 0 ]->entityNumber ) {
					gameLocal.mpGame.tourneyGUI.ArenaSelect( GetArena(), TGH_PLAYER_ONE );
				} else if( spectator == arena.GetPlayers()[ 1 ]->entityNumber ) {
					gameLocal.mpGame.tourneyGUI.ArenaSelect( GetArena(), TGH_PLAYER_TWO );
				}

				gameLocal.mpGame.tourneyGUI.UpdateScores();
			}

			if ( gameLocal.entities[ spectator ] && gameLocal.entities[ spectator ]->IsType( idPlayer::GetClassType() ) ) {
				idPlayer *p = static_cast< idPlayer * >( gameLocal.entities[ spectator ] );
				p->UpdateHudWeapon( p->currentWeapon );
				if ( p->weapon ) {
					p->weapon->SpectatorCycle();
				}
			}
		}
	}
	weaponGone = decodedWeaponGone;
	isLagged = decodedIsLagged;
	isChatting = decodedIsChatting;
	connectTime = decodedConnectTime;
	if( lastKillerEntity >= 0 && lastKillerEntity < MAX_CLIENTS &&
		gameLocal.entities[ lastKillerEntity ] != NULL &&
		gameLocal.entities[ lastKillerEntity ]->IsType( idPlayer::GetClassType() ) )	{
		lastKiller = static_cast<idPlayer *>(gameLocal.entities[ lastKillerEntity ]);
	} else {
		lastKiller = NULL;
	ResetDeathKillerFocus();
	}
	
	bool weaponChange = ( idealWeapon != newIdealWeapon );
	if ( gameLocal.clientAckSequence < clientIdealWeaponPredictFrame ) {
		// we have predicted a weapon change, and sent a reliable message to the server about it
		// but it has not been processed yet, so ignore what may be contradictory information here
		weaponChange = false;
	} else {
		clientIdealWeaponPredictFrame = -1;
	}

	if ( weaponChange ) {
		// openQ4: a change of weapon across a state hitch is a swap the client missed, so the
		// weapon catches up.  One read while a new life's raise time still waits for its weapon
		// is not: the respawn's Init() cleared idealWeapon, and this snapshot only names the
		// weapon that raises from that time.  A snapshot dropped right after the respawn's
		// used to catch that weapon up as well.
		if ( stateHitch && netWeaponRaiseTime < 0 ) {
			weaponCatchup = true;
		}
		idealWeapon = newIdealWeapon;
		StopFiring();
		UpdateHudWeapon();
		usercmd.buttons &= (~BUTTON_ATTACK);
		clientIdealWeaponPredictFrame = -1;
	}

	// openQ4: when this player is placed in the world afresh (a respawn, or a join from
	// spectating, which also brings new weapon entities), the server makes the weapon for
	// the new life on the spawn's frame and raises it from there.  The client's weapon for
	// the new life raises from that time (netWeaponRaiseTime), so both are ready, and fire,
	// on the same frames.  Catching it straight up to ready instead fired shots the server
	// never fired; only a genuine state hitch still does.  A snapshot without the server's
	// weapon means it is made next frame.  One with it was taken on the spawn's frame or a
	// frame or two later (a snapshot goes out every 33 ms): the spawn's knockback, which
	// the server's physics runs down from that frame, says which, and only when it reads as
	// that clock is the snapshot's own frame taken instead.
	//
	// The knockback reads as that clock only while it must still be running: the spawn fell
	// after the last snapshot read for this player, and a knockback is refused while another
	// runs, so if that snapshot is at most spawnClockSpan old nothing but the spawn can have
	// set it.  Then it places the server's raise across a state hitch too: under jitter the
	// channel routinely drops one snapshot that arrives after a later one, and catching up
	// across that drop ran the burst out of step with the server's.  Across a longer loss,
	// or with no clock to read, the client cannot know the raise frame and still catches up.
	const int frameMsec = gameLocal.GetMSec();
	const int spawnElapsed = SPAWN_KNOCKBACK_MSEC - physicsObj.GetKnockBack();
	const int spawnClockSpan = ( ( SPAWN_KNOCKBACK_MSEC - 1 ) / frameMsec ) * frameMsec;
	const bool spawnClock = physicsObj.GetKnockBack() > 0 && spawnElapsed >= frameMsec && spawnElapsed % frameMsec == 0 &&
		snapshotAge > 0 && snapshotAge <= spawnClockSpan;
	int serverWeaponRaiseTime = gameLocal.time + frameMsec;
	if ( hasWeaponState ) {
		serverWeaponRaiseTime = spawnClock ? gameLocal.time + frameMsec - spawnElapsed : gameLocal.time;
	}
	const bool serverRaisePlaced = !stateHitch || ( hasWeaponState && spawnClock );

	// Attach the world and view entities  
	if ( weaponWorldModel.GetSpawnId() != newWeaponWorldSpawnId || weaponViewModel.GetSpawnId() != newWeaponSpawnId ) {
		SetWeapon( -1 );

		if ( weaponWorldModel.SetSpawnId( newWeaponWorldSpawnId ) && weaponViewModel.SetSpawnId( newWeaponSpawnId ) ) {
			if ( !serverRaisePlaced ) {
				weaponCatchup = true;
			} else {
				netWeaponRaiseTime = serverWeaponRaiseTime;
				if ( stateHitch ) {
					// A weapon change read across the same hitch asked for a catch-up
					// above; the weapon for the new entities raises with the server's.
					weaponCatchup = false;
				}
			}
			if ( net_mpHitscanDebug.GetBool() ) {
				gameLocal.Printf( "MP_WEAPON entities client=%d owner=%d local=%d time=%d hitch=%d serverWeapon=%d raise=%d missed=%u age=%d\n",
					gameLocal.isClient ? 1 : 0, entityNumber, entityNumber == gameLocal.localClientNum ? 1 : 0,
					gameLocal.time, stateHitch ? 1 : 0, hasWeaponState ? 1 : 0, netWeaponRaiseTime, missedSnapshots, snapshotAge );
			}
		}
	}

	// rjohnson: instance persistance information
	if ( weaponWorldModel.IsValid() ) {
		weaponWorldModel->fl.persistAcrossInstances = true;
		weaponWorldModel->SetInstance( GetInstance() );
	}
	if ( weaponViewModel.IsValid() ) {
		weaponViewModel->fl.persistAcrossInstances = true;
		weaponViewModel->SetInstance( GetInstance() );
	}

	// Clear the weapon for clients entering PVS
	if ( fl.networkStale && currentWeapon != idealWeapon && entityNumber != gameLocal.localClientNum && weaponWorldModel.IsValid() && weaponViewModel.IsValid() ) {
		// We've probably already mispredicted a few frames without the client.
		// Clearing the weapon here (during snapshot reading) prevents
		// the wrong weapon from getting ClientUnstale()
		// Weapon_Combat will set the proper weapon.
		SetWeapon( -1 );
		weaponCatchup = true;
	}

	// If we have a weapon then update it from the snapshot, otherwise
	// we just skip whatever it would have read if it were there
	if ( hasWeaponState ) {
		if ( weapon ) {
			weapon->ApplySnapshotAmmo( decodedWeaponAmmo );
		}
	}
	inBuyZone = decodedInBuyZone;
	const bool localStockBuyOpen = IsLocalClient() && gameLocal.mpGame.GetCurrentMenu() == 4 && !gameLocal.mpGame.RetainedMenuCovered();
	if ( decodedCash != (int)buyMenuCash ) {
		buyMenuCash = (float)decodedCash;
		if ( localStockBuyOpen ) {
			gameLocal.mpGame.RedrawLocalBuyMenu();
		}
	}
	// A weapon whose mods changed is rebuilt from them, as the server rebuilt
	// it when they were bought (GiveWeaponMod).
	bool weaponModsChanged = false;
	for ( i = 0; i < MAX_WEAPONS; i++ ) {
		if ( inventory.weaponMods[ i ] != decodedWeaponMods[ i ] ) {
			if ( i == currentWeapon && weapon != NULL ) {
				currentWeapon = -1;
			}
			inventory.weaponMods[ i ] = decodedWeaponMods[ i ];
			weaponModsChanged = true;
		}
	}
	if ( weaponModsChanged && localStockBuyOpen ) {
		gameLocal.mpGame.RedrawLocalBuyMenu();
	}
 	// no msg reading below this
	
	// if not a local client assume the client has all ammo types
	// don't do this for server demos because they have the player states included
	if ( !gameLocal.isRepeater && (entityNumber != gameLocal.GetDemoFollowClient()) && !IsLocalClient() && !IsSpectatedClient() ) {
		for( i = 0; i < MAX_AMMO; i++ ) {
			inventory.ammo[ i ] = -1;
		}
	}

	if ( oldHealth > 0 && health <= 0 ) {
 		if ( feedbackHitch ) {
 			// so we just hide and don't show a death skin
 			UpdateDeathSkin( true );
 		}
		// die
		pfl.dead = true;
		// openQ4: mirror the respawn hold Killed() sets on the server - the
		// fall, longer in overtime - which the Remastered HUD's respawn
		// prompt counts down.
		minRespawnTime = gameLocal.time + RAGDOLL_DEATH_TIME;
		const int overtimeDelay = gameLocal.mpGame.GetOvertimeRespawnDelay();
		if ( overtimeDelay > 0 ) {
			minRespawnTime = Max( minRespawnTime, gameLocal.time + overtimeDelay );
		}
		maxRespawnTime = minRespawnTime + MAX_RESPAWN_TIME;
		ClearPowerUps();
		SetAnimState( ANIMCHANNEL_LEGS, "Legs_Dead", 4 );
		SetAnimState( ANIMCHANNEL_TORSO, "Torso_Dead", 4 );
		animator.ClearAllJoints();
		StartRagdoll();
		physicsObj.SetMovementType( PM_DEAD );

		if ( !feedbackHitch ) {
 			StartSound( "snd_death", SND_CHANNEL_VOICE, 0, false, NULL );
 		}
		
		const idDeclEntityDef* def = static_cast<const idDeclEntityDef*>(declManager->DeclByIndex ( DECL_ENTITYDEF, lastDamageDef ));
		if ( def ) {		
			// TODO: get attackers push scale?
			InitDeathPush ( lastDamageDir, lastDamageLocation, &def->dict, 1.0f );
			ClientDamageEffects ( def->dict, lastDamageDir, ( oldHealth - health ) * 4, def->GetName() );
		}

		// gib them here
		if ( health < -20 || ( lastKiller && lastKiller->PowerUpActive( POWERUP_QUADDAMAGE )) )	{	
			ClientGib( lastDamageDir );
		}		

		if ( weapon ) {
			weapon->OwnerDied();

			// Get rid of the weapon now
			delete weapon;
			weapon = NULL;
			currentWeapon = -1;			
		}
	} else if ( oldHealth <= 0 && health > 0 ) {
 		// respawn
		//common->DPrintf( "idPlayer::ReadFromSnapshot() - Player respawn detected for %d '%s' - re-enabling clip\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "" );

		// this is the first time we've seen the player since we heard he died - he may have picked up
		// some powerups since he actually spawned in, so restore those
		int latchPowerup = inventory.powerups;
		const unsigned int latchSnapshotSequence = lastSnapshotSequence;
		// the weapon mods this snapshot carried, which Init() clears: the new
		// weapon is built with them rather than rebuilt when the next one says so
		int latchWeaponMods[ MAX_WEAPONS ];
		memcpy( latchWeaponMods, inventory.weaponMods, sizeof( latchWeaponMods ) );
		Init();
		inventory.powerups = latchPowerup;
		memcpy( inventory.weaponMods, latchWeaponMods, sizeof( latchWeaponMods ) );
		// openQ4: Init() starts the snapshot sequence over, so the next snapshot read as a
		// state hitch, and its change of weapon (Init() also clears idealWeapon) caught the new
		// weapon straight up to ready while the server's raised: the client fired shots the
		// server never fired, then the rest of a held burst out of step with it.  Only a
		// respawn seen across a hitch the spawn's clock does not span catches up now; otherwise
		// the new weapon raises with the server's (serverWeaponRaiseTime above).
		lastSnapshotSequence = latchSnapshotSequence;
		weaponCatchup = !serverRaisePlaced;
		netWeaponRaiseTime = serverRaisePlaced ? serverWeaponRaiseTime : -1;
		if ( net_mpHitscanDebug.GetBool() ) {
			gameLocal.Printf( "MP_WEAPON respawn client=%d owner=%d local=%d time=%d hitch=%d serverWeapon=%d raise=%d movementTime=%d movementFlags=%d missed=%u age=%d\n",
				gameLocal.isClient ? 1 : 0, entityNumber, entityNumber == gameLocal.localClientNum ? 1 : 0, gameLocal.time,
				stateHitch ? 1 : 0, hasWeaponState ? 1 : 0, netWeaponRaiseTime, decodedPhysics.movementTime, decodedPhysics.movementFlags,
				missedSnapshots, snapshotAge );
		}
		StopRagdoll();
		SetPhysics( &physicsObj );
		physicsObj.EnableClip();
		SetCombatContents( true );
	} else if ( oldHealth - health > 2 && health > 0 ) {
 		if ( feedbackHitch ) {
			lastDmgTime = gameLocal.time;
   		} else {
 			// damage feedback
 			const idDeclEntityDef *def = static_cast<const idDeclEntityDef *>( declManager->DeclByIndex( DECL_ENTITYDEF, lastDamageDef, false ) );
 			if ( def ) {
 				ClientDamageEffects ( def->dict, lastDamageDir, oldHealth - health, def->GetName() );
 				pfl.pain = Pain( NULL, NULL, oldHealth - health, lastDamageDir, lastDamageLocation );
 				lastDmgTime = gameLocal.time;
 			} else {
 				common->Warning( "NET: no damage def for damage feedback '%d'\n", lastDamageDef );
 			}
		}
	}

	if ( oldHealth > 0 && health > 0 && IsHidden() && !spectating ) {
		// ensure the client is shown after the initial spawn frame
		Show();
	}

	if ( msg.HasChanged() ) {
		UpdateVisuals();
	}
}

/*
================
idPlayer::WritePlayerStateToSnapshot
================
*/
void idPlayer::WritePlayerStateToSnapshot( int lastSnapshotFrame, idBitMsgDelta &msg ) const {
	int i;

	// openQ4: a count of the hits that sounded, not a flag for "one since the last
	// snapshot" (protocol 2.42). The flag was set in one snapshot only, so when that
	// snapshot was lost, refused by the rate or overflowed, the hit made no sound, no
	// crosshair flash and no marker, and nothing sent it again. A count that has moved
	// stays different from the client's until a snapshot that carries it arrives.
	msg.WriteBits( hitFeedbackCount & HIT_FEEDBACK_COUNT_MASK, HIT_FEEDBACK_COUNT_BITS );
	msg.WriteBits( lastHitArmor, 1 );

	// the velocity this player's own prediction starts from, exact; the entity state
	// carries it in 16 bits a component for everyone else (idPhysics_Player::WriteToSnapshot)
	const idVec3 &exactVelocity = physicsObj.GetLinearVelocity();
	msg.WriteDeltaFloat( 0.0f, exactVelocity[0] );
	msg.WriteDeltaFloat( 0.0f, exactVelocity[1] );
	msg.WriteDeltaFloat( 0.0f, exactVelocity[2] );

	msg.WriteDeltaByte( 0, bobCycle );
	msg.WriteDeltaLong( 0, stepUpTime );
	msg.WriteDeltaFloat( 0.0f, stepUpDelta );

	msg.WriteShort( inventory.weapons );
	msg.WriteByte( inventory.armor );
	msg.WriteBits( inventory.powerups, POWERUP_MAX );

	for( i = 0; i < MAX_AMMO; i++ ) {
		// send a value of -1 as the max positive value as we have ASYNC_PLAYER_INV_AMMO_BITS>0
		if ( inventory.ammo[i] == -1 ) {
			msg.WriteBits( ( 1 << ASYNC_PLAYER_INV_AMMO_BITS ) - 1, ASYNC_PLAYER_INV_AMMO_BITS );
		} else {
			msg.WriteBits( inventory.ammo[i], ASYNC_PLAYER_INV_AMMO_BITS );
		}
	}

	for ( i = 0; i < POWERUP_MAX; i ++ ) {
		msg.WriteLong( inventory.powerupEndTime[ i ] );
	}
}

/*
================
idPlayer::ReadPlayerStateFromSnapshot
================
*/
void idPlayer::ReadPlayerStateFromSnapshot( const idBitMsgDelta &msg ) {
	int i, ammo;

	if ( gameLocal.LegacySnapshotFormat() ) {
		// a multiview demo recorded before protocol 2.42: the one-snapshot flag
		bool trigger = ( msg.ReadBits( 1 ) != 0 );
		bool armor = ( msg.ReadBits( 1 ) != 0 );
		if ( trigger ) {
			TriggerHitSound( armor );
		}
	} else {
		const int hitCount = msg.ReadBits( HIT_FEEDBACK_COUNT_BITS );
		const bool armor = ( msg.ReadBits( 1 ) != 0 );
		// The count sounds a hit when it moves from the last one read. After a pause in
		// this player's state (a first read, a new life, a spectator coming back to this
		// player) the count has moved for hits that are long over, so it only resumes.
		const int sinceRead = gameLocal.time - netHitFeedbackTime;
		if ( netHitFeedbackCount >= 0 && sinceRead >= 0 && sinceRead <= HIT_FEEDBACK_RESUME_MSEC &&
			 hitCount != netHitFeedbackCount ) {
			TriggerHitSound( armor );
		}
		netHitFeedbackCount = hitCount;
		netHitFeedbackTime = gameLocal.time;

		idVec3 exactVelocity;
		exactVelocity[0] = msg.ReadDeltaFloat( 0.0f );
		exactVelocity[1] = msg.ReadDeltaFloat( 0.0f );
		exactVelocity[2] = msg.ReadDeltaFloat( 0.0f );
		physicsObj.SetLinearVelocity( exactVelocity );
	}

	bobCycle = msg.ReadDeltaByte( 0 );
	stepUpTime = msg.ReadDeltaLong( 0 );
	stepUpDelta = msg.ReadDeltaFloat( 0.0f );

	inventory.weapons = msg.ReadShort();
	inventory.armor = msg.ReadByte();
	// openQ4 MP-22: Quake 4 1.4.2 had sixteen powerups, sent in a short
	inventory.powerups = msg.ReadBits( gameLocal.RetailSnapshotFormat() ? 16 : POWERUP_MAX );

	for( i = 0; i < MAX_AMMO; i++ ) {
 		ammo = msg.ReadBits( ASYNC_PLAYER_INV_AMMO_BITS );
 		if ( gameLocal.time >= inventory.ammoPredictTime ) {
			if ( ammo == ( 1 << ASYNC_PLAYER_INV_AMMO_BITS ) - 1 ) {
				inventory.ammo[ i ] = -1;
			} else {
				inventory.ammo[ i ] = ammo;
			}
 		}
	}

	// openQ4 MP-22: Quake 4 1.4.2 sent the end times of its sixteen powerups
	int powerup_max = gameLocal.RetailSnapshotFormat() ? 16 : POWERUP_MAX;
	for ( i = 0; i < powerup_max; i ++ ) {
		inventory.powerupEndTime[ i ] = msg.ReadLong();
	}
	while ( i < POWERUP_MAX ) {
		inventory.powerupEndTime[ i ] = 0;
		i++;
	}

	if ( gameLocal.IsMultiplayer() ) {
		const int newWeapons = inventory.weapons & ~oldInventoryWeapons;
		if ( newWeapons ) {
			for ( int weaponIndex = 0; weaponIndex < MAX_WEAPONS; weaponIndex++ ) {
				if ( ( newWeapons & ( 1 << weaponIndex ) ) == 0 ) {
					continue;
				}

				const char *weaponName = spawnArgs.GetString( va( "def_weapon%d", weaponIndex ) );
				if ( weaponName[0] ) {
					rvWeapon::CacheWeapon( weaponName );
				}
			}

			//added a weapon from inventory, bring up bar
			UpdateHudWeapon();
		}
		oldInventoryWeapons = inventory.weapons;
	}
}

/*
================
idPlayer::ServerReceiveEvent
================
*/
bool idPlayer::ServerReceiveEvent( int event, int time, const idBitMsg &msg ) {

	if ( idEntity::ServerReceiveEvent( event, time, msg ) ) {
		return true;
	}

	// client->server events
	switch ( event ) {
		case EVENT_SPECTATOR_FOLLOW: {
			if ( msg.IsReadOverflowed() || msg.GetRemainingReadBits() != 48 ) {
				return true;
			}
			const int operation = msg.ReadByte();
			const int targetSlot = msg.ReadByte() - 1;
			const int targetSpawnId = msg.ReadLong();
			if ( !msg.IsReadOverflowed() ) {
				ServerSpectatorFollow( operation, targetSlot, targetSpawnId );
			}
			return true;
		}
		case EVENT_IMPULSE: {
			int impulse = msg.ReadBits( IMPULSE_NUMBER_OF_BITS );
			serverReceiveEvent = true;	// marking so we know if ACKs are needed
			PerformImpulse( impulse );
			serverReceiveEvent = false;
			return true;
		}
		case EVENT_EMOTE: {
			// openQ4: an emote is one byte. The sender's parameters used to be
			// forwarded as they came, up to MAX_EVENT_PARAM_SIZE bytes of them and
			// as many times a frame as the event queue allows, each as a reliable
			// message to every client in the instance - enough to overflow the
			// other players' reliable queues and have the server drop them.
			// Validate, throttle and forward a message built here instead.
			const int newEmote = msg.ReadByte();
			if ( msg.IsReadOverflowed() || newEmote < PE_NONE || newEmote > PE_TAUNT ) {
				return true;
			}
			if ( !gameLocal.CheckClientReliableFlood( entityNumber, RELIABLE_FLOOD_EMOTE, RELIABLE_FLOOD_EMOTE_DELAY ) ) {
				return true;
			}

			idBitMsg	forwardMsg;
			byte		forwardBuf[8];

			forwardMsg.Init( forwardBuf, sizeof( forwardBuf ) );
			forwardMsg.BeginWriting();
			forwardMsg.WriteByte( newEmote );

			// forward the emote on to all clients except the one that sent it to us
			ServerSendInstanceEvent( EVENT_EMOTE, &forwardMsg, false, entityNumber );

			// Set the emote locally
			SetEmote( (playerEmote_t)newEmote );
			
			return true;
		}
		default: {
			return false;
		}
	}
}

/*
===============
idPlayer::CheckAckReply
===============
*/
void idPlayer::CheckAckReply( void ) const {
	assert( !gameLocal.isClient );
	if ( serverReceiveEvent ) {
		idBitMsg	outMsg;
		byte		msgBuf[MAX_GAME_MESSAGE_SIZE];
		outMsg.Init( msgBuf, sizeof( msgBuf ) );
		outMsg.WriteByte( GAME_RELIABLE_MESSAGE_EVENT_ACK );
		outMsg.WriteLong( gameLocal.framenum );
		networkSystem->ServerSendReliableMessage( entityNumber, outMsg );
	}
}

/*
================
idPlayer::ClientReceiveEvent
================
*/
bool idPlayer::ClientReceiveEvent( int event, int time, const idBitMsg &msg ) {
 	int powerup;
	bool start;

	switch ( event ) {
		case EVENT_AIR_READOUT: {
			const int stamp = msg.ReadLong();
			const int percent = msg.ReadByte();
			return !msg.IsReadOverflowed() && airReadout.Apply( stamp, percent );
		}
		case EVENT_EXIT_TELEPORTER:
			Event_ExitTeleporter();
			return true;
 		case EVENT_ABORT_TELEPORTER:
 			SetPrivateCameraView( NULL );
 			return true;
 		case EVENT_POWERUP: {
 			powerup = msg.ReadShort();
 			start = ( msg.ReadBits( 1 ) != 0 );
 			if ( start ) {
				bool team = ( msg.ReadBits( 1 ) != 0 );
 				GivePowerUp( powerup, 0, team );
 			} else {
 				ClearPowerup( powerup );
 			}
 
 			return true;
 		}
 		case EVENT_SPECTATE: {
 			bool spectate = ( msg.ReadBits( 1 ) != 0 );
			// force to spectator if we got this event about a client in a different
			// instance
 			Spectate( spectate );

			// spectate might re-link clip for stale players, so re-call ClientStale if we're stale
			if ( fl.networkStale ) {
				ClientStale();	
			}
   			return true;
 		}
 		case EVENT_ADD_DAMAGE_EFFECT: {
 			if ( spectating ) {
 				// if we're spectating, ignore
 				// happens if the event and the spectate change are written on the server during the same frame (fraglimit)
 				return true;
 			}
 			return idActor::ClientReceiveEvent( event, time, msg );
 		}
		case EVENT_EMOTE: {
			// Set the emote locally
			SetEmote( (playerEmote_t)msg.ReadByte() );

			return true;
		}
		case EVENT_JUMP: {
			// jumps for the local client are predicted
			if ( IsLocalClient() ) {
				return true;
			}
			StartSound( "snd_jump", (s_channelType)FC_SOUND, 0, false, NULL );
			return true;
		}
 		default: {
			return idActor::ClientReceiveEvent( event, time, msg );
		}
	}
}

/*
================
idPlayer::Hide
================
*/
void idPlayer::Hide( void ) {
	idActor::Hide();
	FreeVRBody();
	
	if ( weapon ) {
		weapon->HideWorldModel( );
	}
}

/*
================
idPlayer::Show
================
*/
void idPlayer::Show( void ) {
	idActor::Show();

	if ( weapon ) {
		weapon->ShowWorldModel( );
	}
}

/*
===============
idPlayer::ShowTip
===============
*/
void idPlayer::ShowTip( const char *title, const char *tip, bool autoHide ) {
	if ( tipUp ) {
		return;
	}
	hud->SetStateString( "tip", tip );
	hud->SetStateString( "tiptitle", title );
	hud->HandleNamedEvent( "tipWindowUp" ); 
	if ( autoHide ) {
		PostEventSec( &EV_Player_HideTip, 5.0f );
	}
	tipUp = true;
}

/*
===============
idPlayer::HideTip
===============
*/
void idPlayer::HideTip( void ) {
	hud->HandleNamedEvent( "tipWindowDown" ); 
	tipUp = false;
}

/*
===============
idPlayer::Event_HideTip
===============
*/
void idPlayer::Event_HideTip( void ) {
	HideTip();
}

/*
===============
idPlayer::ShowObjective
===============
*/
void idPlayer::ShowObjective( const char *obj ) {
	objectiveSystem->HandleNamedEvent( obj );
	objectiveUp = true;
}


/*
===============
idPlayer::HideObjective
===============
*/
void idPlayer::HideObjective( const char *remastered ) {
	objectiveSystem->HandleNamedEvent( "closeObjective" );
	// openQ4: each Remastered notice closes on its own timer; the stock
	// closed only the most recent kind and left the other up.
	if ( remastered != NULL ) {
		objectiveSystem->HandleNamedEvent( remastered );
	} else {
		objectiveSystem->HandleNamedEvent( "oq4_closeNewObjective" );
		objectiveSystem->HandleNamedEvent( "oq4_closeDoneObjective" );
	}
	objectiveUp = false;
}

/*
===============
idPlayer::SetSpectateOrigin
===============
*/
void idPlayer::SetSpectateOrigin( void ) {
	idVec3 neworig;
	idAngles newangles;
	idEntity *spot;

	spot = gameLocal.FindEntityUsingDef( NULL, "info_player_intermission" );
	if ( spot == NULL && gameLocal.isMultiplayer ) {
		spot = gameLocal.SelectSpawnPoint( this );
	}

	if ( spot != NULL ) {
		neworig = spot->GetPhysics()->GetOrigin();
		newangles = spot->GetPhysics()->GetAxis().ToAngles();

		const char *targetName = spot->spawnArgs.GetString( "target" );
		idEntity *target = ( targetName != NULL && targetName[ 0 ] != '\0' ) ? gameLocal.FindEntity( targetName ) : NULL;
		if ( target != NULL ) {
			idVec3 dir = target->GetPhysics()->GetOrigin() - neworig;
			if ( dir.LengthSqr() > 1.0f ) {
				newangles = dir.ToAngles();
			}
		}

		if ( idStr::Icmp( spot->GetEntityDefName(), "info_player_intermission" ) != 0 ) {
			neworig[ 2 ] += EyeHeight();
			neworig[ 2 ] += 25;
		}

		SetOrigin( neworig );
		SetViewAngles( newangles );
		return;
	}

	neworig = GetPhysics()->GetOrigin();
	neworig[ 2 ] += EyeHeight();
	neworig[ 2 ] += 25;
	SetOrigin( neworig );
}

/*
===============
idPlayer::RemoveWeapon
===============
*/
void idPlayer::RemoveWeapon( const char *weap ) {
	if ( weap && *weap ) {
		inventory.Drop( spawnArgs, spawnArgs.GetString( weap ), -1 );
	}
}

/*
===============
idPlayer::CanShowWeaponViewmodel
===============
*/
bool idPlayer::CanShowWeaponViewmodel( void ) const {
 	return showWeaponViewModel;
}

/*
===============
idPlayer::SetLevelTrigger
===============
*/
void idPlayer::SetLevelTrigger( const char *levelName, const char *triggerName ) {
	if ( levelName && *levelName && triggerName && *triggerName ) {
		idLevelTriggerInfo lti;
		lti.levelName = levelName;
		lti.triggerName = triggerName;
		inventory.levelTriggers.Append( lti );
	}
}


/*
===============
idPlayer::Event_LevelTrigger
===============
*/
void idPlayer::Event_LevelTrigger( void ) {
	idStr mapName = gameLocal.GetMapName();
	mapName.StripPath();
	mapName.StripFileExtension();
	for ( int i = inventory.levelTriggers.Num() - 1; i >= 0; i-- ) {
		if ( idStr::Icmp( mapName, inventory.levelTriggers[i].levelName) == 0 ){
			idEntity *ent = gameLocal.FindEntity( inventory.levelTriggers[i].triggerName );
			if ( ent ) {
				ent->PostEventMS( &EV_Activate, 1, this );
			}
		}
	}
}

/*
================
idPlayer::ToggleFlashlight
================
*/
void idPlayer::ToggleFlashlight ( void ) {
	if ( gameLocal.isMultiplayer ) {
		flashlightOn = false;
		return;
	}

	// Dead people can use flashlights
// RAVEN BEGIN
// mekberg: check to see if the weapon is enabled.
	if ( health <= 0 || !weaponEnabled ) {
		return;
	}
// RAVEN END

	int flashlightWeapon = currentWeapon;
	if ( !spawnArgs.GetBool( va( "weapon%d_flashlight", flashlightWeapon ) ) ) {
		// TODO: find the first flashlight weapon that has ammo starting at the bottom
		for( flashlightWeapon = MAX_WEAPONS - 1; flashlightWeapon >= 0; flashlightWeapon-- ) {
			if ( inventory.weapons & ( 1 << flashlightWeapon ) ) {
				const char *weap = spawnArgs.GetString( va( "def_weapon%d", flashlightWeapon ) );
				int			ammo = inventory.ammo[inventory.AmmoIndexForWeaponClass ( weap ) ];

				if ( !ammo ) {
					continue;
				}

				if ( spawnArgs.GetBool ( va ( "weapon%d_flashlight", flashlightWeapon ) ) ) {
					break;
				}
			}
		}
		
		// Couldnt find flashlight
		if ( flashlightWeapon < 0 ) {
			return;
		}
	}

	// If the current weapon isnt the flashlight then always force the flashlight on
	if ( flashlightWeapon != idealWeapon ) {
		flashlightOn = true;
		idealWeapon = flashlightWeapon;
	// Inform the weapon to toggle the flashlight, this will eventually cause the players
	// Flashlight method to be called 
	} else if ( weapon ) {
		weapon->Flashlight ( );
	}
}

/*
================
idPlayer::Flashlight
================
*/
void idPlayer::Flashlight ( bool on ) {
	flashlightOn = !gameLocal.isMultiplayer && on;
}

/*
================
idPlayer::DamageFeedback
================
*/
void idPlayer::DamageFeedback( idEntity *victim, idEntity *inflictor, int &damage ) {

	assert( !gameLocal.isClient );
	
	//rvTramCars weren't built on the idActor inheritance hierarchy but need to be treated like one when shot.
	//TODO: Maybe add a key to entity flags that will allow them to be shot as actors even if they aren't actors?
	if ( !victim || ( !victim->IsType( idActor::GetClassType() ) && !victim->IsType( rvTramCar::GetClassType() ) ) || victim->health <= 0 ) {
		return;
	}

	// openQ4: never play hit feedback/sounds when no damage was actually taken
	// (for example shooting teammates with si_teamDamage 0, spawn protection, or godmode).
	if ( damage <= 0 ) {
		return;
	}

	bool armorHit = false;

	if ( gameLocal.isMultiplayer && victim->IsType( idPlayer::GetClassType() ) ) {
		if ( this == victim ) {
			// no feedback for self hits
			return;
		}
		idPlayer *p = static_cast< idPlayer * >( victim );
		if ( gameLocal.PlayersShareSide() && p->team == team ) {
			// no feedback for team hits (including Horde squadmates)
			return;
		}
		if ( p->inventory.armor > 0 ) {
			armorHit = true;
		}
	} 

	if ( gameLocal.isMultiplayer ) {
		TriggerHitSound( armorHit );
	} else {
		// openQ4: the crosshair hit marker's precise path.  Single player has no hit
		// info to send - the shooter is the server - so this is where the amount and
		// the killing blow are known, and the damage has yet to be applied below the
		// caller.
		if ( this == gameLocal.GetLocalPlayer() ) {
			int markerFlags = armorHit ? HITMARKER_ARMOR : 0;

			if ( this == victim ) {
				markerFlags |= HITMARKER_SELF;
			}
			if ( victim->health - damage <= 0 ) {
				markerFlags |= HITMARKER_KILL;
			}

			rvHitMarker::Trigger( damage, markerFlags, HITMARKER_PRECISE );
		}

		SetLastHitTime( gameLocal.time, armorHit );
	}
}

/*
==============
idPlayer::GetWeaponDef
==============
*/
const idDeclEntityDef* idPlayer::GetWeaponDef ( int weaponIndex ) {
	if ( weaponIndex < 0 || weaponIndex >= MAX_WEAPONS ) {
		return NULL;
	}
	if ( cachedWeaponDefs[weaponIndex] ) {
		return cachedWeaponDefs[weaponIndex];
	}

	idStr weapon;
	weapon = spawnArgs.GetString ( va("def_weapon%d", weaponIndex ) );
	if ( !weapon.Length() ) {
		return NULL;
	}
		
	cachedWeaponDefs[weaponIndex] = gameLocal.FindEntityDef ( weapon, false );
	if ( !cachedWeaponDefs[weaponIndex] ) {
		gameLocal.Error( "Could not find weapon definition '%s'", weapon.c_str() );
	}	
	
	return cachedWeaponDefs[weaponIndex];
}

/*
==============
idPlayer::GetPowerupDefName

The entity def each powerup type stands for. Content numbers its powerups in
its "powerup_types" def, and the retail game and the Awakening expansion
number them differently; the def names are what they agree on.
==============
*/
const char* idPlayer::GetPowerupDefName( int powerup ) {
	static const char * const powerupDefNames[] = {
		"powerup_quad_damage",			// POWERUP_QUADDAMAGE
		"powerup_haste",				// POWERUP_HASTE
		"powerup_regeneration",			// POWERUP_REGENERATION
		"powerup_invisibility",			// POWERUP_INVISIBILITY
		"mp_ctf_marine_flag",			// POWERUP_CTF_MARINEFLAG
		"mp_ctf_strogg_flag",			// POWERUP_CTF_STROGGFLAG
		"mp_ctf_one_flag",				// POWERUP_CTF_ONEFLAG
		"powerup_ammoregen",			// POWERUP_AMMOREGEN
		"powerup_guard",				// POWERUP_GUARD
		"powerup_doubler",				// POWERUP_DOUBLER
		"powerup_scout",				// POWERUP_SCOUT
		"powerup_moderator",			// POWERUP_MODERATOR
		"powerup_deadzone",				// POWERUP_DEADZONE
		"powerup_team_ammo_regen",		// POWERUP_TEAM_AMMO_REGEN
		"powerup_team_health_regen",	// POWERUP_TEAM_HEALTH_REGEN
		"powerup_team_damage_mod",		// POWERUP_TEAM_DAMAGE_MOD
		"powerup_adrenaline",			// POWERUP_ADRENALINE
		"powerup_fc_armor_regen",		// POWERUP_FC_ARMOR_REGEN
	};
	static_assert( sizeof( powerupDefNames ) / sizeof( powerupDefNames[0] ) == POWERUP_MAX, "one def name per powerup type" );

	if ( powerup < 0 || powerup >= POWERUP_MAX ) {
		return "";
	}
	return powerupDefNames[ powerup ];
}

/*
==============
idPlayer::PowerupForContentType

Translates a powerup number from content (a powerup def's "type") into the
game's powerup type, through the def name "powerup_types" gives that number.
The Awakening inserted Adrenaline at 12, moving DeadZone and the team
powerups one along; retail's numbers translate to themselves. A number the
content does not name, or names with a def this table does not know, is kept.
==============
*/
int idPlayer::PowerupForContentType( int contentType ) {
	const idDict *types = gameLocal.FindEntityDefDict( "powerup_types", false );
	if ( types == NULL ) {
		return contentType;
	}
	for ( int i = 0; i < types->GetNumKeyVals(); i++ ) {
		const idKeyValue *kv = types->GetKeyVal( i );
		if ( atoi( kv->GetValue() ) != contentType ) {
			continue;
		}
		for ( int powerup = 0; powerup < POWERUP_MAX; powerup++ ) {
			if ( !kv->GetKey().Icmp( GetPowerupDefName( powerup ) ) ) {
				return powerup;
			}
		}
		break;
	}
	return contentType;
}

/*
==============
idPlayer::GetPowerupDef

Returns the powerup dictionary for the given powerup index.  The dictionary is cached to ensure a
speedy retrieval after the first call.
==============
*/
const idDeclEntityDef* idPlayer::GetPowerupDef ( int powerupIndex ) {
	const idDict* types;
	int			  i;
	int			  num;
	
	if ( cachedPowerupDefs[powerupIndex] ) {
		return cachedPowerupDefs[powerupIndex];
	}

	// multiplayer: the def named for the type, whatever number the content gives it.
	// openQ4: multiplayer always runs on the stock content, which has no def for
	// the Awakening's two powerups (Adrenaline, FC Armor Regen). Its numbers mean
	// other powerups there, or none: falling back to them asked for type 17 and
	// ended the match with an error whenever a buying server's team bought FC
	// Armor Regen. Callers take NULL as "no def"; GetPowerupIcon covers the HUD.
	if ( gameLocal.isMultiplayer ) {
		cachedPowerupDefs[powerupIndex] = gameLocal.FindEntityDef( GetPowerupDefName( powerupIndex ), false );
		return cachedPowerupDefs[powerupIndex];
	}
	
	types = gameLocal.FindEntityDefDict( "powerup_types", false );
	if ( !types ) {
		gameLocal.Error( "Could not find entity definition for 'powerup_types'" );
	}
	
	num = types->GetNumKeyVals();
	for( i = 0; i < num; i++ ) {
		const idKeyValue* kv;
		kv = types->GetKeyVal( i );
		if ( atoi(kv->GetValue()) == powerupIndex ) {
			cachedPowerupDefs[powerupIndex] = gameLocal.FindEntityDef ( kv->GetKey(), false );
			if ( !cachedPowerupDefs[powerupIndex] ) {
				gameLocal.Error( "Could not find powerup definition '%s'", kv->GetKey().c_str() );
			}
			return cachedPowerupDefs[powerupIndex];
		}
	}	
	
	gameLocal.Error( "Could not find powerup definition '%d'", powerupIndex );
	
	return NULL;
}

/*
==============
idPlayer::GetPowerupIcon

The HUD icon for a powerup: its def's, or for a powerup the content does not
define (the Awakening's two, on the stock content multiplayer runs on) the
stock icon nearest to what it does.
==============
*/
const char* idPlayer::GetPowerupIcon( int powerupIndex ) {
	const idDeclEntityDef *def = GetPowerupDef( powerupIndex );
	if ( def != NULL ) {
		return def->dict.GetString( "inv_icon" );
	}
	switch ( powerupIndex ) {
		case POWERUP_FC_ARMOR_REGEN:	return "gfx/guis/hud/icons/item_guard.tga";
		case POWERUP_ADRENALINE:		return "gfx/guis/hud/icons/item_regen.tga";
		default:						return "";
	}
}

/*
==============
idPlayer::GetPowerupDuration

The powerup's full time in milliseconds, from its def; 30 seconds, the team
powerups' time, for one the content does not define.
==============
*/
int idPlayer::GetPowerupDuration( int powerupIndex ) {
	const idDeclEntityDef *def = GetPowerupDef( powerupIndex );
	return SEC2MS( def != NULL ? def->dict.GetFloat( "time", "30" ) : 30.0f );
}

/*
==============
idPlayer::discoverSecretArea

Announces a secret area and increases the secret area tally
==============
*/
void idPlayer::DiscoverSecretArea(const char* _description)	{

	//increment the secret area tally
	inventory.secretAreasDiscovered++;
}

/*
==============
idPlayer::StartBossBattle

Starts a boss battle with the given entity.  During a boss battle the health of the boss 
will be displayed on the HUD
==============
*/
void idPlayer::StartBossBattle ( idEntity* enemy ) {
	bossEnemy = enemy;
	idUserInterface *hud_ = GetHud();
	if ( hud_ ) {
		hud_->SetStateInt ( "boss_maxhealth", enemy->health );
		hud_->HandleNamedEvent ( "showBossBar" );
	}
}

/*
=====================
idPlayer::SetInitialHud
=====================
*/
void idPlayer::SetInitialHud ( void ) {
	if ( !mphud || !gameLocal.isMultiplayer || gameLocal.GetLocalPlayer() != this ) {
		return;
	}

	mphud->SetStateInt( "gametype", gameLocal.gameType );

	if( hud ) {
		hud->SetStateInt( "gametype", gameLocal.gameType );
	}

	mphud->HandleNamedEvent( "InitHud" );
	mphud->HandleNamedEvent( "TeamChange" );
	
	if( gameLocal.IsFlagGameType() ) {
		mphud->SetStateFloat( "ap", gameLocal.mpGame.assaultPoints.Num() );

		// openQ4: One Flag CTF's neutral flag has its own slot after the two team
		// flags, and it is the only flag the one flag HUD draws.  The team flags
		// never leave base in that mode, so their pass just resets the display
		// before the neutral flag's real state is sent.
		const int numFlags = ( gameLocal.gameType == GAME_1F_CTF || gameLocal.gameType == GAME_ARENA_1F_CTF ) ? MAX_CTF_FLAGS : TEAM_MAX;
		for( int i = 0; i < numFlags; i++ ) {
			mphud->SetStateInt( "team", i );
			if( ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetFlagState( i ) == FS_DROPPED ) {
				mphud->HandleNamedEvent( "flagDrop" );
			} else if( ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetFlagState( i ) == FS_TAKEN ) {
				mphud->HandleNamedEvent( "flagTaken" );	
			} else if( ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetFlagState( i ) == FS_TAKEN_MARINE ) {
				mphud->SetStateInt( "team", TEAM_MARINE );
				mphud->HandleNamedEvent( "flagTaken" );	
			} else if( ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetFlagState( i ) == FS_TAKEN_STROGG ) {
				mphud->SetStateInt( "team", TEAM_STROGG );
				mphud->HandleNamedEvent( "flagTaken" );	
			} else if( ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetFlagState( i ) == FS_AT_BASE ) {
				mphud->SetStateInt( "team", i );
				mphud->HandleNamedEvent( "flagReturn" );
			}
		}

		for( int i = 0; i < gameLocal.mpGame.assaultPoints.Num(); i++ ) {
			mphud->SetStateFloat( "apindex", i );
			//mphud->SetStateInt( "apteam", ((rvCTFGameState*)gameLocal.mpGame.GetGameState())->GetAPOwner( i ) );
			mphud->StateChanged( gameLocal.time );
			mphud->HandleNamedEvent( "APCaptured" );
		}
	}

	mphud->StateChanged ( gameLocal.time );
}

void idPlayer::RemoveClientModel ( const char *entityDefName ) {
	rvClientEntity* cent;
	rvClientEntity*	next;
	
	for( cent = clientEntities.Next(); cent != NULL; cent = next ) {
		next = cent->bindNode.Next();

// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
		if ( cent->IsType ( rvClientModel::GetClassType() ) ) {
// RAVEN END
			if ( !idStr::Icmp ( ( static_cast<rvClientModel*> ( cent ) )->GetClassname(), entityDefName ) ) {
				cent->Unbind ( );
				delete cent;
			}
		}
	}		
}

rvClientEntityPtr<rvClientModel> idPlayer::AddClientModel ( const char* entityDefName, const char* shaderName ) {
	rvClientEntityPtr<rvClientModel> ptr;
	ptr = NULL;
	
	if ( entityDefName == NULL ) {
		return ptr;
	}
	
	const idDict* entityDef = gameLocal.FindEntityDefDict ( entityDefName, false );
	
	if ( entityDef == NULL ) {
		return ptr;
	}

	rvClientModel *newModel = NULL;

	gameLocal.SpawnClientEntityDef( *entityDef, (rvClientEntity**)(&newModel), false, "rvClientModel" );
	
	if( newModel == NULL ) {
		return ptr;
	}
	idMat3 rotation;
	rotation = entityDef->GetAngles( "angles" ).ToMat3();
	newModel->SetAxis( rotation );

	newModel->SetOrigin( entityDef->GetVector( "origin" ) * rotation );
	
	newModel->Bind ( this, animator.GetJointHandle( entityDef->GetString ( "joint" ) ) );

	newModel->SetCustomShader ( shaderName );
	newModel->GetRenderEntity()->suppressSurfaceInViewID = entityNumber + 1;
	newModel->GetRenderEntity()->noSelfShadow = true;
	newModel->GetRenderEntity()->noShadow = true;
	
	ptr = newModel;

	return ptr;
}

void idPlayer::RemoveClientModels ( void ) {
	rvClientEntity* cent;
	rvClientEntity*	next;
	
	for( cent = clientEntities.Next(); cent != NULL; cent = next ) {
		next = cent->bindNode.Next();

// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
		if ( cent->IsType ( rvClientModel::GetClassType() ) ) {
// RAVEN END
			cent->Unbind ( );
			delete cent;
		}
	}	
}

/*
=====================
idPlayer::ClientGib()
ddynerman: Spawns client side gibs around this player
=====================
*/
void idPlayer::ClientGib( const idVec3& dir ) {
	
	// The corpse is Freeze Tag's rescue objective on every peer. This also
	// covers snapshot-driven gib requests after an overkill or suicide.
	if ( gameLocal.isMultiplayer && MPGameTypeHasAny( gameLocal.gameType, GTF_FREEZE ) ) {
		return;
	}

	if( !spawnArgs.GetBool( "gib" )	)	{
		return;
	}

	int i;
	idVec3 entityCenter, velocity;
	idList<rvClientMoveable *> list;

		
	// hide the player
	SetSkin( gibSkin );

	//and the head
	if( gameLocal.isMultiplayer ) {
		if( clientHead ) {
			clientHead->UnlinkCombat();
			delete clientHead;
		}
	} else {
		if ( head.GetEntity() ) {
			head.GetEntity()->Hide();
		}
	}

	// blow out the gibs in the given direction away from the center of the entity
	

	// spawn gib client models
	rvClientMoveable::SpawnClientMoveables( this, "clientgib", &list );

	entityCenter = GetPhysics()->GetAbsBounds().GetCenter();
	for ( i = 0; i < list.Num(); i++ ) {
		list[i]->GetPhysics()->SetContents( CONTENTS_CORPSE );
		// we don't want collision on gibs
		//list[i]->GetPhysics()->SetClipMask( CONTENTS_SOLID );
		velocity = list[i]->GetPhysics()->GetAbsBounds().GetCenter() - entityCenter;
		velocity.NormalizeFast();
		velocity += ( i & 1 ) ? dir : -dir;
		
		list[i]->GetPhysics()->ApplyImpulse( 0, list[i]->GetPhysics()->GetOrigin(), velocity * ( 25000.0f + ( gameLocal.random.RandomFloat() * 50000.0f)) );
//		list[i]->GetPhysics()->SetLinearVelocity( velocity * ( 25.0f + ( gameLocal.random.RandomFloat() * 300.0f)));
		list[i]->GetPhysics()->SetAngularVelocity( velocity * ( -250.0f + ( gameLocal.random.RandomFloat() * 500.0f)));

		list[i]->GetRenderEntity()->noShadow = gameLocal.isMultiplayer || !G_ShadowMapCorpseShadowsEnabled();
		list[i]->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;

		list[i]->PostEventMS( &CL_FadeOut, SEC2MS( 4.0f ), SEC2MS( 2.0f ) );
	}
	

	//play gib fx
	gameLocal.PlayEffect( spawnArgs, "fx_gib", GetPhysics()->GetOrigin(), GetPhysics()->GetAxis() );

	// gibs are PVS agnostic.  If we gib a player outside of our PVS, set the oldHealth
	// to below 0 so when this player re-appears in our snap we respawn him
	if( gameLocal.isClient && gameLocal.GetLocalPlayer() && health > 0 ) { 
		health = -100;
	}
}

/*
=====================
idPlayer::CanDamage
=====================
*/
bool idPlayer::CanDamage( const idVec3 &origin, idVec3 &damagePoint, idEntity *ignoreEnt ) {
	if( gameLocal.isMultiplayer && health <= 0 ) {
		return false;
	}

	return idActor::CanDamage( origin, damagePoint, ignoreEnt );
}

/*
=====================
idPlayer::ClientDamageEffects

=====================
*/
void idPlayer::ClientDamageEffects ( const idDict& damageDef, const idVec3& dir, int damage, const char *damageDefName ) {
	idVec3 from;
	idVec3 localDir;
	float  fadeDB;

	// Only necessary on clients
	if ( gameLocal.isMultiplayer && !gameLocal.isClient && !gameLocal.isListenServer ) {
		return;
	}
	
	from = dir;
	from.Normalize();
	viewAxis.ProjectVector( from, localDir );
	
	if ( damage ) {
// RAVEN BEGIN
// jnewquist: Controller rumble
		idPlayer *p = gameLocal.GetLocalPlayer();

		if ( p && ( p == this || ( p->spectating && p->spectator == entityNumber ) ) ) {
			playerView.DamageImpulse( localDir, &damageDef, damage, damageDefName );
		}
// RAVEN END
		// openQ4 VR: a hit shakes both hands, harder for bigger hits. On a
		// gamepad it rumbles more on the side it came from (PAD-08): dir is the
		// way the damage travelled, so one moving to the player's left came
		// from the right.
		// In a headset the hand on the hit's side feels it most, placed by the
		// tracked head (VRHitSide); one from ahead or behind shakes both alike.
		const float sideways = idMath::Sqrt( localDir.x * localDir.x + localDir.y * localDir.y );
		const float side = VRHitSide( from, sideways > 0.001f ? localDir.y / sideways : 0.0f );
		const float hitStrength = Min( 1.0f, 0.3f + static_cast<float>( damage ) / 50.0f );
		VRVibrate( true, true, hitStrength, 90, side );
		if ( vrSystem != NULL && vrSystem->IsActive() && gameLocal.GetLocalPlayer() == this && gameLocal.isNewFrame ) {
			vrHitPulseTime = gameLocal.time;
			if ( cvarSystem->GetCVarInteger( "vr_debug" ) > 0 ) {
				gameLocal.Printf( "VR haptic hit: both hands, amplitude %.2f for 90 ms, side %.2f\n", hitStrength, side );
			}
		}
	}

	// Visual effects
	if ( health > 0 && damage ) {	
		// Let the hud know about the hit
		if ( hud ) {
			hud->SetStateFloat ( "hitdir", localDir.ToAngles()[YAW] + 180.0f );
			hudHitDirTime = gameLocal.time;
// openQ4 BEGIN
			// The Classic HUD caps its indicator at 0.40 under reduced flashing.
			hud->SetStateBool ( "reducedFlashing", cvarSystem->GetCVarBool( "ui_reducedFlashing" ) );
// openQ4 END
			hud->HandleNamedEvent ( "playerHit" );
		}
 	}

	// Sound effects	
	if ( damageDef.GetFloat ( "hl_volumeDB", "-40", fadeDB ) ) {
		float fadeTime;
		
		fadeTime = 0.0f;
		if ( !pfl.hearingLoss ) {
			const char* fade;

			fadeTime = damageDef.GetFloat ( "hl_fadeOutTime", ".25" );
			soundSystem->FadeSoundClasses( SOUNDWORLD_GAME, 0, fadeDB, fadeTime );
		
			pfl.hearingLoss = true;

			// sound overlayed?		
			if ( damageDef.GetString ( "snd_hl", "", &fade ) && *fade ) {			
				StartSoundShader ( declManager->FindSound ( fade ), SND_CHANNEL_DEMONIC, 0, false, NULL );
			}
		}
		
		fadeTime += damageDef.GetFloat ( "hl_time", "1" );

		CancelEvents ( &EV_Player_FinishHearingLoss );
		PostEventSec ( &EV_Player_FinishHearingLoss, fadeTime, damageDef.GetFloat ( "hl_fadeInTime", ".25" ) );
	}
}

/*
=====================
idPlayer::GetDebugInfo
=====================
*/
void idPlayer::GetDebugInfo ( debugInfoProc_t proc, void* userData ) {
	idActor::GetDebugInfo ( proc, userData );
	proc ( "idPlayer", "inventory.armor",		va("%d", inventory.armor ), userData );
	proc ( "idPlayer", "inventory.weapons",		va("%d", inventory.weapons ), userData );
	proc ( "idPlayer", "inventory.powerups",	va("%d", inventory.powerups ), userData );
}



// RAVEN END

/*
=====================
idPlayer::ApplyImpulse
=====================
*/
void idPlayer::ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse, bool splash ) {
	if( !ent)	{
		gameLocal.Warning( "idPlayer::ApplyImpulse called with null entity as instigator.");
		return;
	}

	lastImpulsePlayer = NULL;
	lastImpulseTime = gameLocal.time + 1000;

	if( ent->IsType( idPlayer::Type ) && ent != this ) {
		lastImpulsePlayer = static_cast<idPlayer*>(ent);
// RAVEN BEGIN
// jnewquist: Use accessor for static class type 
	} else if( ent->IsType( idProjectile::GetClassType() ) ) {
// RAVEN END
		idEntity* owner = static_cast<idProjectile*>(ent)->GetOwner();
		if( owner && owner->IsType( idPlayer::Type ) && owner != this ) {
			lastImpulsePlayer = static_cast<idPlayer*>(owner);
		}
	}

	idAFEntity_Base::ApplyImpulse( ent, id, point, impulse, splash );
}

/*
=====================
idPlayer::SetupHead
=====================
*/
void idPlayer::SetupHead( const char* headModel, idVec3 headOffset ) {
	if( gameLocal.isMultiplayer ) {
		// player's don't use idActor's real head entities - uses clientEntities instead
		if( spectating || ( gameLocal.GetLocalPlayer() && instance != gameLocal.GetLocalPlayer()->GetInstance() ) ) {
			if( clientHead.GetEntity() ) {
				delete clientHead.GetEntity();
				clientHead = NULL;
			}
			headSkin = NULL;
			return;
		}

		const char* resolvedHeadModel = headModel;
		if ( !resolvedHeadModel || !resolvedHeadModel[ 0 ] ) {
			resolvedHeadModel = spawnArgs.GetString( "def_head", "" );
			resolvedHeadModel = spawnArgs.GetString( "override_head", resolvedHeadModel );
		}

		if ( !resolvedHeadModel || !resolvedHeadModel[ 0 ] ) {
			if( clientHead.GetEntity() ) {
				delete clientHead.GetEntity();
				clientHead = NULL;
			}
			headSkin = NULL;
			return;
		}

		const idDict* headDict = gameLocal.FindEntityDefDict( resolvedHeadModel, false );
		if ( !headDict ) {
			gameLocal.Warning( "idPlayer::SetupHead() - Unknown head model '%s' on '%s'", resolvedHeadModel, name.c_str() );
			return;
		}

		idStr jointName = spawnArgs.GetString( "joint_head" );
		jointHandle_t joint = animator.GetJointHandle( jointName );
		if ( joint == INVALID_JOINT ) {
			gameLocal.Warning( "idPlayer::SetupHead() - Joint '%s' not found for 'joint_head' on '%s'", jointName.c_str(), name.c_str() );
			return;
		}

		rvClientAFAttachment* headEnt = clientHead.GetEntity();
		if ( headEnt && idStr::Icmp( headEnt->spawnArgs.GetString( "classname", "" ), resolvedHeadModel ) ) {
			delete headEnt;
			headEnt = NULL;
			clientHead = NULL;
		}

		if ( !headEnt ) {
			gameLocal.SpawnClientEntityDef( *headDict, (rvClientEntity**)&headEnt, false );
			if ( !headEnt ) {
				return;
			}

			headEnt->spawnArgs.Set( "classname", resolvedHeadModel );
			clientHead = headEnt;
		}

		headEnt->SetBody ( this, headDict->GetString ( "model" ), joint );

		// A head that survived a previous SetupHead (a respawn re-runs this with
		// the same client entity) is still bound to us, and while it is bound
		// SetOrigin/SetAxis write the *bind offset* rather than the world
		// transform.  rvClientEntity::Bind then re-seeds that offset from the
		// world transform it still carries, so the head would be re-bound at
		// its old world position expressed as a local offset - hundreds or
		// thousands of units away from the joint, outside the map, in no portal
		// area, and therefore never drawn.  Unbind first so the calls below
		// land on the world transform exactly as they do for a fresh head.
		headEnt->Unbind();
		headEnt->SetOrigin( vec3_origin + headOffset );
		headEnt->SetAxis( mat3_identity );
		UpdateModelTransform();
		animator.ForceUpdate();
		animator.CreateFrame( gameLocal.time, true );
		headEnt->Bind( this, joint, true );
		headEnt->InitCopyJoints();

		if ( headEnt->GetRenderEntity() ) {
			headEnt->GetRenderEntity()->suppressSurfaceInViewID = entityNumber + 1;
			headEnt->GetRenderEntity()->noSelfShadow = true;

			// Spawn might have parsed a skin from the spawnargs, save it for future use here.
			headSkin = headEnt->GetRenderEntity()->customSkin;
		} else {
			headSkin = NULL;
		}
	} else {
		idActor::SetupHead( headModel, headOffset );

		if ( head ) {
			head->fl.persistAcrossInstances = true;
		}
	}
}

/*
=====================
idPlayer::GUIMainNotice
=====================
*/
void idPlayer::GUIMainNotice( const char* message, bool persist ) {
	if( !gameLocal.isMultiplayer || !mphud ) {
		return;
	}
	
	mphud->SetStateString( "main_notice_text", message );
	mphud->SetStateBool( "main_notice_persist", persist );
	mphud->StateChanged( gameLocal.time );
	mphud->HandleNamedEvent( "main_notice" );
}

/*
=====================
idPlayer::GUIFragNotice
=====================
*/
void idPlayer::GUIFragNotice( const char* message, bool persist ) {
	if( !gameLocal.isMultiplayer || !mphud ) {
		return;
	}

	mphud->SetStateString( "frag_notice_text", message );
	mphud->SetStateBool( "frag_notice_persist", persist );
	mphud->StateChanged( gameLocal.time );
	mphud->HandleNamedEvent( "frag_notice" );
}

/*
=====================
idPlayer::SetHudOverlay
=====================
*/
void idPlayer::SetHudOverlay( idUserInterface* overlay, int duration ) {
	overlayHud = overlay;
	overlayHudTime = gameLocal.time + duration;
}

// RAVEN BEGIN
// mekberg: wrap saveMessages
/*
=====================
idPlayer::SaveMessage
=====================
*/
void idPlayer::SaveMessage( void ) {
#ifndef _XENON
	// openQ4: one notice. The objective system is always drawn, and in retail
	// its quicksave_msg covered the HUD's exactly; openQ4's hud.gui anchors its
	// copy to the top middle of the wide view, so firing both showed two "Game
	// Saved" notices side by side. The HUD's while it is drawn, the objective
	// system's while that is open (the HUD is hidden then). From openQ4-ios.
	if ( objectiveSystemOpen && objectiveSystem ) {
		objectiveSystem->HandleNamedEvent( "saveMessage" );
	} else if ( GetHud( ) ) {
		GetHud()->HandleNamedEvent( "saveMessage" );
	} else if ( objectiveSystem ) {
		objectiveSystem->HandleNamedEvent( "saveMessage" );
	}
#endif
}

// mekberg: set pm_ cvars
/*
=====================
idPlayer::SetPMCVars
=====================
*/
void idPlayer::SetPMCVars( void ) {
	const idKeyValue	*kv;

 	if ( !gameLocal.isMultiplayer || gameLocal.isServer ) {
 		kv = spawnArgs.MatchPrefix( "pm_", NULL );
 		while( kv ) {
 			cvarSystem->SetCVarString( kv->GetKey(), kv->GetValue() );
 			kv = spawnArgs.MatchPrefix( "pm_", kv );
 		}
	}
}
// RAVEN END

/*
=====================
idPlayer::GetSpawnClassname
=====================
*/
const char* idPlayer::GetSpawnClassname ( void ) {
	idEntity*	world;
	const char*	entityFilter;
	
	// Test player def
	if ( *g_testPlayer.GetString() ) {
		return g_testPlayer.GetString ( );
	}

	// Multiplayer
	if ( gameLocal.isMultiplayer ) {
		return "player_marine_mp";
	}
	
	// See if the world spawn specifies a player
	world = gameLocal.entities[ENTITYNUM_WORLD];
	assert( world );
	
	gameLocal.serverInfo.GetString( "si_entityFilter", "", &entityFilter );
	if ( entityFilter && *entityFilter ) {
		return world->spawnArgs.GetString( va("player_%s", entityFilter ), world->spawnArgs.GetString( "player", "player_marine" ) );
	}
	
	return world->spawnArgs.GetString( "player", "player_marine" );
}

// openQ4 BEGIN
/*
=====================
idPlayer::PrecacheSpawnDecls

The damage and liquid defs a spawned player can need at any moment.
=====================
*/
void idPlayer::PrecacheSpawnDecls( void ) {
	static const char * const spawnDefs[] = {
		"damage_fatalfall",
		"damage_hardfall",
		"damage_softfall",
		"damage_noair",
		"damage_openq4_drown",
		"damage_openq4_lava",
		"damage_openq4_slime",
		"liquid_openq4",
		"damage_suicide",
		"damage_telefrag",
		"damage_gib",
		"dmg_shellshock",
		"dmg_shellshock_nohl",
	};

	for ( int i = 0; i < (int)( sizeof( spawnDefs ) / sizeof( spawnDefs[ 0 ] ) ); i++ ) {
		declManager->FindType( DECL_ENTITYDEF, spawnDefs[ i ], false, false );
		// openQ4: in multiplayer gameLocal.FindEntityDef asks for the "_mp" definition
		// first, and the falls have one. The plain names cached here were not the
		// ones used, so the first fall of a match read its definition from disk.
		if ( gameLocal.isMultiplayer ) {
			declManager->FindType( DECL_ENTITYDEF, va( "%s_mp", spawnDefs[ i ] ), false, false );
		}
	}
	G_PrecacheTerrainEffects();
}

/*
=====================
idPlayer::PrecachePlayerModel

A playerModel names its model, head and skin in keys the def_ media rule does
not follow, so they are cached directly; a model the player setup menu already
parsed would not cache them again either.
=====================
*/
void idPlayer::PrecachePlayerModel( const rvDeclPlayerModel *model ) {
	if ( model == NULL ) {
		return;
	}
	idDict media;
	media.Set( "model", model->model.c_str() );
	media.Set( "def_head", model->head.c_str() );
	media.Set( "def_head_ui", model->uiHead.c_str() );
	media.Set( "skin", model->skin.c_str() );
	media.SetDefaults( &model->sounds );
	gameLocal.CacheDictionaryMedia( &media );
}

/*
=====================
idPlayer::PrecacheMultiplayerSpawn

A multiplayer player spawns when its client enters the game, after the level
load has ended, so everything the first spawn touched for the first time was
parsed and loaded mid-frame: about ninety decls and their images on mp/q4dm1,
from the player model and crosshairs to the damage defs. Touch that set from
inside the load instead.
=====================
*/
void idPlayer::PrecacheMultiplayerSpawn( void ) {
	const idDeclEntityDef *playerDef = gameLocal.FindEntityDef( GetSpawnClassname(), false );
	if ( playerDef == NULL ) {
		return;
	}

	// The retained multiplayer menus parse this def with media caching off,
	// in which case finding it again caches nothing.
	gameLocal.CacheDictionaryMedia( &playerDef->dict );

	// The def_default_model keys name playerModel decls, which the def_ media
	// rule looks up as entityDefs and so misses. Cache the models this game
	// type can fall back to or force, plus the local player's own choice, the
	// same set UpdateModelSetup picks from. Cache each model's media directly,
	// because a model the player setup menu already parsed would not cache it
	// again. Other players' choices arrive with their userinfo.
	const bool teamGame = gameLocal.IsTeamGame();
	const char *modelNames[] = {
		teamGame ? playerDef->dict.GetString( "def_default_model_marine" ) : playerDef->dict.GetString( "def_default_model" ),
		teamGame ? playerDef->dict.GetString( "def_default_model_strogg" ) : "",
		teamGame ? Player_ForcedModelCVarString( g_forceMarineModel ) : Player_ForcedModelCVarString( g_forceModel ),
		teamGame ? Player_ForcedModelCVarString( g_forceStroggModel ) : "",
		teamGame ? cvarSystem->GetCVarString( "ui_model_marine" ) : cvarSystem->GetCVarString( "ui_model" ),
		teamGame ? cvarSystem->GetCVarString( "ui_model_strogg" ) : "",
	};
	for ( int i = 0; i < (int)( sizeof( modelNames ) / sizeof( modelNames[ 0 ] ) ); i++ ) {
		if ( modelNames[ i ] == NULL || modelNames[ i ][ 0 ] == '\0' ) {
			continue;
		}
		PrecachePlayerModel( static_cast<const rvDeclPlayerModel *>( declManager->FindType( DECL_PLAYER_MODEL, modelNames[ i ], false ) ) );
	}

	// Everyone else's. A player or a bot arriving with a model nobody had used yet
	// had it read from disk in the middle of the match, on the server and on every
	// client that could see them: the model declaration, the head, the skin and
	// their images, a visible hitch each time. The models share most of their
	// meshes and animations, so loading them all costs little next to that.
	if ( g_precachePlayerModels.GetBool() ) {
		const int numModels = declManager->GetNumDecls( DECL_PLAYER_MODEL );
		for ( int i = 0; i < numModels; i++ ) {
			PrecachePlayerModel( static_cast<const rvDeclPlayerModel *>( declManager->DeclByIndex( DECL_PLAYER_MODEL, i, true ) ) );
		}
	}

	// The weapons SetupWeaponEntity caches on spawn, the warmup arsenal's included.
	for ( int w = 0; w < MAX_WEAPONS; w++ ) {
		const char *weaponName = playerDef->dict.GetString( va( "def_weapon%d", w ) );
		if ( weaponName[ 0 ] != '\0' ) {
			rvWeapon::CacheWeapon( weaponName );
		}
	}

	// In multiplayer the cursor and cinematic HUD are shared templates, like
	// the hud and mphud in MPGuis, so loading them now leaves the spawn a lookup.
	static const char * const guiKeys[] = { "cursor", "cinematicHud" };
	for ( int i = 0; i < (int)( sizeof( guiKeys ) / sizeof( guiKeys[ 0 ] ) ); i++ ) {
		const char *guiName = playerDef->dict.GetString( guiKeys[ i ] );
		if ( guiName[ 0 ] != '\0' ) {
			uiManager->FindGui( guiName, true, false, true );
		}
	}

	// Not a media key, so CacheDictionaryMedia skips it.
	const char *afName = playerDef->dict.GetString( "articulatedFigure" );
	if ( afName[ 0 ] != '\0' ) {
		declManager->FindType( DECL_AF, afName, false );
	}

	declManager->FindType( DECL_ENTITYDEF, "player_viewweapon", false, false );
	declManager->FindType( DECL_ENTITYDEF, "player_animatedentity", false, false );
	declManager->FindType( DECL_ENTITYDEF, "ammo_types", false, false );
	declManager->FindType( DECL_ENTITYDEF, "ItemCostConstants", false );
	declManager->FindSound( "player_sounds_hitArmor" );
	PrecacheSpawnDecls();
}
// openQ4 END

/*
===============
idPlayer::SetInstance
===============
*/
void idPlayer::SetInstance( int newInstance ) {
	common->DPrintf( "idPlayer::SetInstance() - Setting instance for '%s' to %d\n", name.c_str(), newInstance );
	idEntity::SetInstance( newInstance );

	if( head.GetEntity() ) {
		head.GetEntity()->SetInstance( newInstance );
	}

	if( weapon ) {
		if( weapon->GetViewModel() ) {
			weapon->GetViewModel()->SetInstance( newInstance );
		}

		if( weapon->GetWorldModel() ) {
			weapon->GetWorldModel()->SetInstance( newInstance );
		}
	}

	if( weaponWorldModel ) {
		weaponWorldModel->SetInstance( newInstance );
	}
	
	if( weaponViewModel ) {
		weaponViewModel->SetInstance( newInstance );
	}

	// reschedule time announcements if needed
	if( this == gameLocal.GetLocalPlayer() ) {
		gameLocal.mpGame.ScheduleTimeAnnouncements();

		if( gameLocal.isServer ) {
			// remove/add heads on server
			for( int i = 0; i < MAX_CLIENTS; i++ ) {
				idPlayer* player = (idPlayer*)gameLocal.entities[ i ];
				if( player ) {
					if( player->instance != newInstance ) {
						if( player->clientHead.GetEntity() ) {
							delete player->clientHead;
							player->clientHead = NULL;
						}	
					} else {
						player->UpdateModelSetup( true );
					}
				}
			}
		}
	}
}

/*
===============
idPlayer::JoinInstance
===============
*/
void idPlayer::JoinInstance( int newInstance ) {
	assert( gameLocal.isServer );
	if( instance == newInstance ) {
		return;
	}

	if( newInstance < 0 || newInstance >= MAX_ARENAS ) {
		gameLocal.Warning( "idPlayer::JoinInstance() - Invalid instance %d specified\n", newInstance );
	}

	if( gameLocal.GetNumInstances() <= newInstance || gameLocal.GetInstance( newInstance ) == NULL ) {
		// don't populate instance until player gets linked into the right one	
		gameLocal.AddInstance( newInstance );

		if( this == gameLocal.GetLocalPlayer() ) {
			// ensure InstanceLeave() gets called on newly spawned entities before
			// InstanceJoin() gets called.
			gameLocal.mpGame.ServerSetInstance( instance );
		}
	}

	SetArena( newInstance );
	SetInstance( newInstance );

	gameLocal.GetInstance( newInstance )->JoinInstance( this );
}

/*
===============
idPlayer::SetEmote
===============
*/
void idPlayer::SetEmote( playerEmote_t newEmote ) {
	emote = newEmote;

	// if we're the ones generating the emote, pass it along
	if( IsLocalClient() ) {
		idBitMsg	msg;
		byte		msgBuf[MAX_EVENT_PARAM_SIZE];

		assert( entityNumber == gameLocal.localClientNum );
		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.BeginWriting();
		msg.WriteByte( emote );
		if( gameLocal.isServer ) {
			ServerSendInstanceEvent( EVENT_EMOTE, &msg, false, -1 );
		} else {
			// openQ4: asked for from the console, between frames (see ClientSendRequestEvent)
			ClientSendRequestEvent( EVENT_EMOTE, &msg );
		}
	}
}

/*
===============
idPlayer::GetGroundElevator
===============
*/
idEntity* idPlayer::GetGroundElevator( idEntity* testElevator ) const {
	idEntity* groundEnt = GetGroundEntity();
	if ( !groundEnt ) {
		return NULL;
	}
	while ( groundEnt->GetBindMaster() ) {
		groundEnt = groundEnt->GetBindMaster();
	}

	if ( !groundEnt->IsType( idElevator::GetClassType() ) ) {
		return NULL;
	}
	//NOTE: for player, don't care if all the way on, or not
	return groundEnt;
}

/*
===================
idPlayer::IsCrouching
===================
*/
bool idPlayer::IsCrouching( void ) const {
	return physicsObj.IsCrouching();
}

/*
===============
idPlayer::SetArena
===============
*/
void idPlayer::SetArena( int newArena ) {
	if( arena == newArena ) {
		return;
	}

	arena = newArena;
	if( gameLocal.GetLocalPlayer() == this && gameLocal.gameType == GAME_TOURNEY ) {
		if( arena >= 0 && arena <= MAX_ARENAS ) {
			if( arena < MAX_ARENAS ) {
// RAVEN BEGIN
// rhummer: localized these strings.
				GUIMainNotice( va( common->GetLocalizedString( "#str_107270" ), newArena + 1 ) );
			} else {
				GUIMainNotice( common->GetLocalizedString( "#str_107271" ) );
			}
// RAVEN END
			
			if( gameLocal.GetLocalPlayer() ) {
				gameLocal.mpGame.tourneyGUI.ArenaSelect( newArena, TGH_BRACKET );
			}
			gameLocal.mpGame.RemoveAnnouncerSoundRange( AS_TOURNEY_JOIN_ARENA_ONE, AS_TOURNEY_JOIN_ARENA_EIGHT );
			// arena MAX_ARENAS is the waiting room, announced as AS_TOURNEY_JOIN_ARENA_WAITING
			static_assert( AS_TOURNEY_JOIN_ARENA_ONE + MAX_ARENAS == AS_TOURNEY_JOIN_ARENA_WAITING, "the waiting-room announcement follows the arena ones" );
			gameLocal.mpGame.ScheduleAnnouncerSound( (announcerSound_t)(AS_TOURNEY_JOIN_ARENA_ONE + arena), gameLocal.time );
		} 
	}
}

/*
===============
idPlayer::Event_DamageEffect
===============
*/
void idPlayer::Event_DamageEffect( const char *damageDefName, idEntity* _damageFromEnt )
{ 
	const idDeclEntityDef *damageDef = gameLocal.FindEntityDef( damageDefName, false );
	if ( damageDef )
	{
		idVec3 dir = (_damageFromEnt!=NULL)?(GetEyePosition()-_damageFromEnt->GetEyePosition()):viewAxis[2];
		dir.Normalize();
		int		damage = 1;
		ClientDamageEffects( damageDef->dict, dir, damage, damageDefName );
		if ( !g_testDeath.GetBool() ) {
			lastDmgTime = gameLocal.time;
		}
		lastDamageDir = dir;
  		lastDamageDir.Normalize();
		lastDamageDef = damageDef->Index();
		lastDamageLocation = 0;
	}
}

/*
===============
idPlayer::UpdateDeathShader
===============
*/
void idPlayer::UpdateDeathShader ( bool state_hitch ) {
	if ( !doingDeathSkin && gameLocal.time > deathSkinTime && deathSkinTime ) {
		deathSkinTime = 0;

		if ( Player_UseCorpseSink() ) {
			if ( Player_UseCorpseSinkNoRagdoll() ) {
				const idVec3 corpseOrigin = GetPhysics()->GetOrigin();
				const idMat3 corpseAxis = GetPhysics()->GetAxis();

				StopRagdoll();
				SetPhysics( &physicsObj );
				physicsObj.SetOrigin( corpseOrigin );
				physicsObj.SetAxis( corpseAxis );
				physicsObj.SetClipModelAxis();
				physicsObj.SetLinearVelocity( vec3_origin );
			}

			corpseSinkStartTime = gameLocal.time;
			deathClearContentsTime = 0;
			doingDeathSkin = true;
			renderEntity.noShadow = gameLocal.isMultiplayer || !G_ShadowMapCorpseShadowsEnabled();

			if( gameLocal.isMultiplayer ) {
				if( clientHead ) {
					clientHead.GetEntity()->GetRenderEntity()->noShadow = true;
				}
			} else {
				if( head ) {
					head.GetEntity()->GetRenderEntity()->noShadow = !G_ShadowMapCorpseShadowsEnabled();
				}
			}

			SetCombatContents( false );
			fl.takedamage = false;
			GetPhysics()->DisableClip();
			UpdateVisuals();
			return;
		}

		deathClearContentsTime = gameLocal.time + spawnArgs.GetInt( "deathSkinTime" );
		doingDeathSkin = true;
		if ( state_hitch ) {
			renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f - 2.0f;

			if( gameLocal.isMultiplayer ) {
				if( clientHead ) {
					clientHead.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f - 2.0f;
					clientHead.GetEntity()->GetRenderEntity()->noShadow = true;
				}
			} else {
				if( head ) {
					head.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f - 2.0f;
					head.GetEntity()->GetRenderEntity()->noShadow = !G_ShadowMapCorpseShadowsEnabled();
				}
			}
		} else {
			renderEntity.shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
			if( gameLocal.isMultiplayer ) {
				if( clientHead ) {
					clientHead.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
					clientHead.GetEntity()->GetRenderEntity()->noShadow = true;
				}
			} else {
				if( head ) {
					head.GetEntity()->GetRenderEntity()->shaderParms[ SHADERPARM_TIME_OF_DEATH ] = gameLocal.time * 0.001f;
					head.GetEntity()->GetRenderEntity()->noShadow = !G_ShadowMapCorpseShadowsEnabled();
				}
			}
		}
		renderEntity.noShadow = gameLocal.isMultiplayer || !G_ShadowMapCorpseShadowsEnabled();
		UpdateVisuals();
	}
}

/*
===============
idPlayer::Event_InitWeapon
===============
*/
void idPlayer::InitWeapon( void ) {
	doInitWeapon = false;
	currentWeapon = -1;
	SetWeapon( idealWeapon );
}

/*
===============
idPlayer::GetHitscanTint
===============
*/
const idVec4& idPlayer::GetHitscanTint( void ) {
	assert( !IsFakeClient() );

	if( gameLocal.IsTeamGame() ) {
		if( gameLocal.serverInfo.GetInt( "si_allowHitscanTint" ) >= 2 ) {
			if( team == TEAM_MARINE ) {
				return marineHitscanTint;
			} else if( team == TEAM_STROGG ) {
				return stroggHitscanTint;
			} else {
				gameLocal.Error( "idPlayer::GetHitscanTint() - Unknown team '%d' on player %d '%s'\n", team, entityNumber, GetUserInfo()->GetString( "ui_name" ) );
			}
		} else {
			return defaultHitscanTint;
		}
	}
	
	if( gameLocal.serverInfo.GetInt( "si_allowHitscanTint" ) >= 1 ) {
		return hitscanTint;    
	} 

	return defaultHitscanTint;
}

/*
===============
idPlayer::IsReady
===============
*/
bool idPlayer::IsReady( void ) {
	return !gameLocal.serverInfo.GetBool( "si_useReady" ) || ready || forcedReady;
}

/*
===============
idPlayer::ForceScoreboard
===============
*/
void idPlayer::ForceScoreboard( bool force, int time ) {
	forceScoreBoard = force;
	forceScoreBoardTime = time;
}

/*
===============
idPlayer::GetTextTourneyStatus
===============
*/
const char* idPlayer::GetTextTourneyStatus( void ) {
	if( tourneyStatus == PTS_ADVANCED ) {
		return common->GetLocalizedString( "#str_107740" );
	} else if( tourneyStatus == PTS_ELIMINATED ) {
		return common->GetLocalizedString( "#str_107729" );
	} else if( tourneyStatus == PTS_PLAYING ) {
		return common->GetLocalizedString( "#str_107728" );
	} else if( tourneyStatus == PTS_UNKNOWN ) {
		return common->GetLocalizedString( "#str_107739" );
	}
	return "UNKNOWN TOURNEY STATUS";
}

/*
===============
idPlayer::ClientInstanceJoin
Players know about all other players, even in other instances
We need to hide/show them on the client as we switch to/from instances
===============
*/
void idPlayer::ClientInstanceJoin( void ) {
	assert( gameLocal.isClient );

	common->DPrintf( "idPlayer::ClientInstanceJoin() - client %d ('%s') is being shown\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "?" );

	// restore client
	Spectate( spectating, true );
}

/*
===============
idPlayer::ClientInstanceLeave
Players know about all other players, even in other instances
We need to hide/show them on the client as we switch to/from instances
===============
*/
void idPlayer::ClientInstanceLeave( void ) {
	assert( gameLocal.isClient );
	common->DPrintf( "idPlayer::ClientInstanceLeave() - client %d ('%s') is being hidden\n", entityNumber, GetUserInfo() ? GetUserInfo()->GetString( "ui_name" ) : "?" );

	// force client to spectate
	Spectate( spectating, true );
}

/*
===============
idPlayer::ClientStale
===============
*/
bool idPlayer::ClientStale( void ) {
	idEntity::ClientStale();
	
	// remove all powerup effects
	for( int i = 0; i < POWERUP_MAX; i++ ) {
		if( inventory.powerups & ( 1 << i ) ) {
			StopPowerUpEffect( i );
		}
	}


	if( clientHead ) {
		delete clientHead;
		clientHead = NULL;
	}

	Hide();

	// never delete client
	return false;
}

/*
===============
idPlayer::ClientUnstale
===============
*/
void idPlayer::ClientUnstale( void ) {
	idEntity::ClientUnstale();
	
	// force render ent to position
	renderEntity.axis = physicsObj.GetAxis();
	renderEntity.origin = physicsObj.GetOrigin();

	// don't do any smoothing with this snapshot
	predictedFrame = gameLocal.framenum;
	remotePredictedTics = 0;
	// the powerup effects ( rvClientEntity ) will do some bindings, which in turn will call GetPosition
	// which uses the predictedOrigin .. which won't be updated till we Think() so just don't leave the predictedOrigin to the old position
	predictedOrigin = renderEntity.origin;

	// restart powerup effects on clients that are coming back into our snapshot
	int i;
	for ( i = 0; i < POWERUP_MAX; i++ ) {
		if ( inventory.powerups & (1 << i) ) {
			StartPowerUpEffect( i );
		}
	}

	UpdateModelSetup( true );

	if ( weapon ) {
		weapon->ClientUnstale();
	}
}

/*
===============
idPlayer::AllowedVoiceDest
===============
*/
bool idPlayer::AllowedVoiceDest( int from ) {

	int		i, free;

	free = -1;
	for( i = 0; i < MAX_CONCURRENT_VOICES; i++ ) {

		if( voiceDest[i] == from ) {
			voiceDestTimes[i] = gameLocal.time;
			return true;
		}

		if( voiceDestTimes[i] + 200 < gameLocal.time ) {
			free = i;
		}
	}

	if( free > -1 ) {
		voiceDest[free] = from;
		voiceDestTimes[free] = gameLocal.time;
		return true;
	}

	return false;
}

// RITUAL BEGIN
void idPlayer::ClampCash( float minCash, float maxCash )
{
	if( buyMenuCash < minCash )
		buyMenuCash = minCash;

	if( buyMenuCash > maxCash )
		buyMenuCash = maxCash;
}

void idPlayer::GiveCash( float cashDeltaAmount )
{
	//int minCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMinCash", 0 );
	//int maxCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMaxCash", 0 );
	float minCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMinCredits");
	float maxCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMaxCredits");

	float oldCash = buyMenuCash;
	buyMenuCash += cashDeltaAmount;
	ClampCash( minCash, maxCash );

	if( (int)buyMenuCash != (int)oldCash )
	{
		gameLocal.mpGame.RedrawLocalBuyMenu();
	}

	if( (int)buyMenuCash > (int)oldCash )
	{
		// Play the "get cash" sound
//		gameLocal.GetLocalPlayer()->StartSound( "snd_buying_givecash", SND_CHANNEL_ANY, 0, false, NULL );
	}
	else if( (int)buyMenuCash < (int)oldCash )
	{
		// Play the "lose cash" sound
//		gameLocal.GetLocalPlayer()->StartSound( "snd_buying_givecash", SND_CHANNEL_ANY, 0, false, NULL );
	}
}

void idPlayer::SetCash( float newCashAmount )
{
	//int minCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMinCash", 0 );
	//int maxCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMaxCash", 0 );
	float minCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMinCredits");
	float maxCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMaxCredits");

	buyMenuCash = newCashAmount;
	ClampCash( minCash, maxCash );
}

void idPlayer::ResetCash()
{
	//int minCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMinCash", 0 );
	//int maxCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerMaxCash", 0 );
	//buyMenuCash = gameLocal.mpGame.mpBuyingManager.GetIntValueForKey( "playerStartingCash", 0 );

	float minCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMinCredits");
	float maxCash = (float) gameLocal.serverInfo.GetInt("si_buyModeMaxCredits");
	buyMenuCash = (float) gameLocal.serverInfo.GetInt("si_buyModeStartingCredits");
	ClampCash( minCash, maxCash );
}

/**
 * Checks to see if the player can accept this item in their inventory
 *
 * weaponName Name of the weapon.
 */
int idPlayer::CanSelectWeapon(const char* weaponName)
{
	int weaponNum = -1;
	if(weaponName == NULL)
		return weaponNum;

	for( int i = 0; i < MAX_WEAPONS; i++ ) {
		if ( inventory.weapons & ( 1 << i ) ) {
			const char *weap = spawnArgs.GetString( va( "def_weapon%d", i ) );
			if ( !idStr::Cmp( weap, weaponName ) ) {
				weaponNum = i;
				break;
			}
		}
	}

	return weaponNum;
}

// RITUAL END

// jmarshall
const char* idPlayer::GetNetName(void) {
	if (!gameLocal.IsMultiplayer()) {
		gameLocal.Error("Can't get net name in singleplayer!");
		return NULL;
	}

	return gameLocal.userInfo[entityNumber].GetString("ui_name");
}

/*
===============
idPlayer::IsShooting
==============
*/
bool idPlayer::IsShooting(void)
{
	return pfl.attackHeld;
}

/*
===============
idPlayer::GetViewHeight
==============
*/
float idPlayer::GetViewHeight(void) {
	float newEyeOffset = 0.0f;
	if (spectating) {
		newEyeOffset = 0.0f;
	}
	else if (health <= 0) {
		newEyeOffset = pm_deadviewheight.GetFloat();
	}
	else if (physicsObj.IsCrouching()) {
		newEyeOffset = pm_crouchviewheight.GetFloat();
	}
	else if (IsInVehicle()) {
		newEyeOffset = 0.0f;
	}
	else {
		newEyeOffset = pm_normalviewheight.GetFloat();
	}
	return newEyeOffset;
}
// jmarshall end

bool idPlayer::IsSpectatedClient( void ) const {
	idPlayer *localPlayer = gameLocal.GetLocalPlayer();
	if ( !localPlayer ) {
		return false;
	}
	if ( localPlayer->spectating && localPlayer->spectator == entityNumber ) {
		return true;
	}
	return false;
}

// Player marks belong to one connection; a reused slot starts unmarked even
// when a snapshot replaces its entity before a disconnect notification arrives.
bool idPlayer::IsPlayerMuted( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS || ( mutedPlayers & ( 1u << clientNum ) ) == 0 ) {
		return false;
	}
	idEntity *target = gameLocal.entities[ clientNum ];
	return target != NULL && target->IsType( idPlayer::GetClassType() ) &&
		mutedPlayerIdentities[ clientNum ] == gameLocal.GetSpawnId( target );
}

void idPlayer::MutePlayer( int clientNum, bool mute ) {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return;
	}
	idEntity *target = gameLocal.entities[ clientNum ];
	const unsigned int mask = 1u << clientNum;
	if ( mute && target != NULL && target->IsType( idPlayer::GetClassType() ) ) {
		mutedPlayers |= mask;
		mutedPlayerIdentities[ clientNum ] = gameLocal.GetSpawnId( target );
	} else {
		mutedPlayers &= ~mask;
		mutedPlayerIdentities[ clientNum ] = 0;
	}
}

// Player marks belong to one connection; a reused slot starts unmarked even
// when a snapshot replaces its entity before a disconnect notification arrives.
bool idPlayer::IsFriend( int clientNum ) const {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS || ( friendPlayers & ( 1u << clientNum ) ) == 0 ) {
		return false;
	}
	idEntity *target = gameLocal.entities[ clientNum ];
	return target != NULL && target->IsType( idPlayer::GetClassType() ) &&
		friendPlayerIdentities[ clientNum ] == gameLocal.GetSpawnId( target );
}

void idPlayer::SetFriend( int clientNum, bool isFriend ) {
	if ( clientNum < 0 || clientNum >= MAX_CLIENTS ) {
		return;
	}
	idEntity *target = gameLocal.entities[ clientNum ];
	const unsigned int mask = 1u << clientNum;
	if ( isFriend && target != NULL && target->IsType( idPlayer::GetClassType() ) ) {
		friendPlayers |= mask;
		friendPlayerIdentities[ clientNum ] = gameLocal.GetSpawnId( target );
	} else {
		friendPlayers &= ~mask;
		friendPlayerIdentities[ clientNum ] = 0;
	}
}

/*
===============================================================================

	openQ4: Classic ruleset (mp/ClassicRules.h) - mega health and the grappling hook.

===============================================================================
*/

/*
================
idPlayer::StartClassicMegaHealth

Quake 2's mega health: the extra points hold for five seconds, then drain a
point a second until the player is back at the normal limit.  The item that
gave it waits for that before it starts its own respawn (idItem::Think).
================
*/
void idPlayer::StartClassicMegaHealth( void ) {
	classicMegaDecayTime = gameLocal.time + CLASSIC_MEGA_DECAY_DELAY;
}

/*
================
idPlayer::UpdateClassicMegaHealth
================
*/
void idPlayer::UpdateClassicMegaHealth( void ) {
	if ( !classicMegaDecayTime ) {
		return;
	}
	if ( health <= 0 || health <= inventory.maxHealth ) {
		classicMegaDecayTime = 0;
		return;
	}
	if ( gameLocal.time < classicMegaDecayTime ) {
		return;
	}
	health--;
	classicMegaDecayTime = ( health > inventory.maxHealth ) ? gameLocal.time + CLASSIC_MEGA_DECAY_PULSE : 0;
}

/*
================
idPlayer::ResetClassicHook
================
*/
void idPlayer::ResetClassicHook( bool playSound ) {
	if ( classicHookState != CLASSIC_HOOK_NONE ) {
		classicHookReleaseTime = gameLocal.time;
		if ( playSound && !gameLocal.isClient ) {
			StartSoundShader( declManager->FindSound( CLASSIC_HOOK_SND_RELEASE, false ), SND_CHANNEL_ITEM, 0, true, NULL );
		}
	}
	classicHookState = CLASSIC_HOOK_NONE;
	classicHookAnchor = NULL;
	classicHookAnchorLocal.Zero();
	physicsObj.ClearClassicGrapple();
}

/*
================
idPlayer::ClassicHookFlightPoint

Where a thrown hook is at a given time.  The flight is a straight line at a
fixed speed from the throw, so the snapshot carries the throw and every client
draws the hook in step with its own clock instead of jumping from snapshot to
snapshot.  The frame of the throw already counts, as the server moves the hook
in that frame.
================
*/
idVec3 idPlayer::ClassicHookFlightPoint( int time ) const {
	const int elapsed = idMath::ClampInt( 0, CLASSIC_HOOK_MAX_FLY_TIME, time - classicHookFireTime + gameLocal.GetMSec() );
	return classicHookStart + classicHookDir * ( CLASSIC_HOOK_FLY_SPEED * MS2SEC( elapsed ) );
}

/*
================
idPlayer::UpdateClassicHookAnchor

Server side.  A hook that bit into a mover - a door, a lift, a platform - rides
it: the held point is kept in the mover's own frame and put back in the world
every frame, and the pull follows it.  The hook lets go when the mover is
removed, hidden or stops being solid.  Returns false when the hook let go.
================
*/
bool idPlayer::UpdateClassicHookAnchor( void ) {
	if ( !classicHookAnchor.IsValid() ) {
		// held by the world, which never moves
		return true;
	}
	idEntity *anchor = classicHookAnchor.GetEntity();
	if ( anchor == NULL || anchor->IsHidden() || anchor->GetPhysics() == NULL || anchor->GetPhysics()->GetContents() == 0 ) {
		ResetClassicHook( true );
		return false;
	}
	const idVec3 point = anchor->GetPhysics()->GetOrigin() + classicHookAnchorLocal * anchor->GetPhysics()->GetAxis();
	if ( point != classicHookOrigin ) {
		classicHookOrigin = point;
		physicsObj.SetClassicGrapple( classicHookOrigin );
	}
	return true;
}

/*
================
idPlayer::UpdateClassicHook

Server side.  Pressing _hook throws the hook from the eye; it flies until it
bites into the world or a mover, then the player physics reels the player in
for as long as the button stays down (idPhysics_Player::ClassicGrappleMove).
Letting go, dying, teleporting, or the hook striking a player, an item, the sky
or nothing within its reach brings it back.  It does not hurt anyone.
================
*/
void idPlayer::UpdateClassicHook( void ) {
	if ( gameLocal.isClient ) {
		return;
	}

	const bool allowed = rvClassicRules::GrappleAllowed() && !spectating && health > 0 && !pfl.dead && !IsInVehicle() && !noclip;
	const bool held = ( usercmd.buttons & BUTTON_HOOK ) != 0;
	if ( !allowed || !held ) {
		if ( classicHookState != CLASSIC_HOOK_NONE ) {
			ResetClassicHook( allowed );
		}
		return;
	}

	if ( classicHookState == CLASSIC_HOOK_NONE ) {
		// a fresh press, and not straight after the last hook came back
		if ( ( oldButtons & BUTTON_HOOK ) != 0 || gameLocal.time < classicHookReleaseTime + CLASSIC_HOOK_REFIRE_DELAY ) {
			return;
		}
		classicHookStart = GetEyePosition();
		classicHookOrigin = classicHookStart;
		classicHookDir = viewAngles.ToForward();
		classicHookFireTime = gameLocal.time;
		classicHookState = CLASSIC_HOOK_FLYING;
		StartSoundShader( declManager->FindSound( CLASSIC_HOOK_SND_THROW, false ), SND_CHANNEL_ITEM, 0, true, NULL );
	}

	if ( classicHookState == CLASSIC_HOOK_ATTACHED ) {
		UpdateClassicHookAnchor();
		return;
	}

	if ( classicHookState != CLASSIC_HOOK_FLYING ) {
		return;
	}

	if ( gameLocal.time - classicHookFireTime >= CLASSIC_HOOK_MAX_FLY_TIME ) {
		ResetClassicHook( true );
		return;
	}

	const idVec3 end = ClassicHookFlightPoint( gameLocal.time );
	trace_t tr;
	gameLocal.TracePoint( this, tr, classicHookOrigin, end, MASK_SHOT_RENDERMODEL, this );
	if ( tr.fraction >= 1.0f ) {
		classicHookOrigin = end;
		return;
	}

	const idMaterial *material = tr.c.material;
	idEntity *hit = ( tr.c.entityNum >= 0 && tr.c.entityNum < MAX_GENTITIES ) ? gameLocal.entities[ tr.c.entityNum ] : NULL;
	if ( ( material != NULL && ( material->GetSurfaceFlags() & SURF_NOIMPACT ) ) ||
		( hit != NULL && ( hit->IsType( idActor::GetClassType() ) || hit->IsType( idItem::GetClassType() ) ||
						   hit->IsType( idProjectile::GetClassType() ) ) ) ) {
		// the sky, a player, a pickup or a shot: the hook has nothing to hold
		ResetClassicHook( true );
		return;
	}

	classicHookOrigin = tr.endpos - classicHookDir * 2.0f;
	classicHookAnchor = NULL;
	classicHookAnchorLocal.Zero();
	if ( hit != NULL && hit != gameLocal.world && hit->GetPhysics() != NULL ) {
		// anything but the world may move, so the bite is kept in its frame
		classicHookAnchor = hit;
		classicHookAnchorLocal = ( classicHookOrigin - hit->GetPhysics()->GetOrigin() ) * hit->GetPhysics()->GetAxis().Transpose();
	}
	classicHookState = CLASSIC_HOOK_ATTACHED;
	physicsObj.SetClassicGrapple( classicHookOrigin );
	StartSoundShader( declManager->FindSound( CLASSIC_HOOK_SND_BITE, false ), SND_CHANNEL_ITEM, 0, true, NULL );
}

/*
================
idPlayer::FreeClassicHookPresentation
================
*/
void idPlayer::FreeClassicHookPresentation( void ) {
	if ( gameRenderWorld != NULL ) {
		if ( classicHookCableHandle != -1 ) {
			gameRenderWorld->FreeEntityDef( classicHookCableHandle );
		}
		if ( classicHookHeadHandle != -1 ) {
			gameRenderWorld->FreeEntityDef( classicHookHeadHandle );
		}
	}
	classicHookCableHandle = -1;
	classicHookHeadHandle = -1;
	classicHookCable.hModel = NULL;
	classicHookCable.customShader = NULL;
	classicHookHead.hModel = NULL;
	if ( classicHookReelSound ) {
		StopSound( SND_CHANNEL_HEART, false );
		classicHookReelSound = false;
	}
}

/*
================
idPlayer::PresentClassicHook

The cable is a beam in Quake 4's multiplayer pulse-line material, tinted by
team, from the player's hand to the hook; the hook head is the nailgun's nail.
Both are client side render entities, so nothing new rides the snapshot beyond
the hook's state, its throw and the point it holds.  A flying hook is placed by
the clock (ClassicHookFlightPoint) and stopped at the first wall this end can
see, so it moves smoothly between snapshots.  While the hook holds, the reel
hums on this end, so nothing is broadcast for it.
================
*/
void idPlayer::PresentClassicHook( void ) {
	// a dedicated server draws nothing
	if ( gameRenderWorld == NULL || ( gameLocal.isServer && !gameLocal.isListenServer ) ) {
		return;
	}
	if ( classicHookState == CLASSIC_HOOK_NONE || !gameLocal.IsClassicRuleset() || spectating || health <= 0 || IsHidden() ) {
		FreeClassicHookPresentation();
		return;
	}

	const bool reeling = ( classicHookState == CLASSIC_HOOK_ATTACHED );
	// openQ4: a client starts and stops sounds only on a new frame, and this runs on
	// replayed ones too. When the hook's catch was first seen on a replay the start was
	// swallowed but remembered as made, so the reel never sounded; a stop first seen on
	// one left it running. Wait for a frame that can make the change.
	if ( reeling != classicHookReelSound && ( !gameLocal.isClient || gameLocal.isNewFrame ) ) {
		if ( reeling ) {
			StartSoundShader( declManager->FindSound( CLASSIC_HOOK_SND_REEL, false ), SND_CHANNEL_HEART, 0, false, NULL );
		} else {
			StopSound( SND_CHANNEL_HEART, false );
		}
		classicHookReelSound = reeling;
	}

	// Render-entity updates only matter on the final prediction pass.
	if ( gameLocal.isClient && !gameLocal.isLastPredictFrame ) {
		return;
	}

	idVec3 start;
	const idPlayer *local = gameLocal.GetLocalPlayer();
	idVec3 muzzle;
	idMat3 muzzleAxis;
	if ( local == this && !pm_thirdPerson.GetBool() ) {
		start = firstPersonViewOrigin + firstPersonViewAxis[ 0 ] * 20.0f - firstPersonViewAxis[ 1 ] * 8.0f - firstPersonViewAxis[ 2 ] * 10.0f;
	} else if ( weapon != NULL && weapon->flashJointWorld != INVALID_JOINT &&
				weapon->GetGlobalJointTransform( false, weapon->flashJointWorld, muzzle, muzzleAxis ) ) {
		// from the hands, which hold the weapon
		start = muzzle;
	} else {
		start = GetPhysics()->GetOrigin() + idVec3( 0.0f, 0.0f, 48.0f );
	}

	idVec3 end = classicHookOrigin;
	if ( classicHookState == CLASSIC_HOOK_FLYING ) {
		end = ClassicHookFlightPoint( gameLocal.time );
		trace_t tr;
		gameLocal.TracePoint( this, tr, classicHookStart, end, MASK_SHOT_RENDERMODEL, this );
		if ( tr.fraction < 1.0f ) {
			end = tr.endpos - classicHookDir * 2.0f;
		}
	}

	idVec3 dir = end - start;
	if ( dir.Normalize() < 1.0f ) {
		dir = viewAngles.ToForward();
	}

	idVec4 color( 1.0f, 0.85f, 0.4f, 1.0f );
	if ( gameLocal.IsTeamGame() ) {
		color = ( team == TEAM_MARINE ) ? idVec4( 0.35f, 0.65f, 1.0f, 1.0f ) : idVec4( 1.0f, 0.4f, 0.2f, 1.0f );
	}

	if ( classicHookCableHandle == -1 ) {
		idRenderModel *beamModel = renderModelManager->FindModel( "_BEAM" );
		if ( beamModel != NULL ) {
			memset( &classicHookCable, 0, sizeof( classicHookCable ) );
			classicHookCable.hModel = beamModel;
			classicHookCable.customShader = declManager->FindMaterial( "textures/mptextures/mp_linepulse", false );
			classicHookCable.axis = mat3_identity;
			classicHookCable.shaderParms[ SHADERPARM_TIMEOFFSET ] = 2.0f;
			classicHookCable.shaderParms[ SHADERPARM_BEAM_WIDTH ] = 3.0f;
			classicHookCable.noShadow = true;
		}
	}
	if ( classicHookCable.hModel != NULL ) {
		classicHookCable.origin = start;
		classicHookCable.shaderParms[ SHADERPARM_RED ] = color[ 0 ];
		classicHookCable.shaderParms[ SHADERPARM_GREEN ] = color[ 1 ];
		classicHookCable.shaderParms[ SHADERPARM_BLUE ] = color[ 2 ];
		classicHookCable.shaderParms[ SHADERPARM_ALPHA ] = color[ 3 ];
		classicHookCable.shaderParms[ SHADERPARM_BEAM_END_X ] = end.x;
		classicHookCable.shaderParms[ SHADERPARM_BEAM_END_Y ] = end.y;
		classicHookCable.shaderParms[ SHADERPARM_BEAM_END_Z ] = end.z;
		classicHookCable.bounds = classicHookCable.hModel->Bounds( &classicHookCable );
		if ( classicHookCableHandle == -1 ) {
			classicHookCableHandle = gameRenderWorld->AddEntityDef( &classicHookCable );
		} else {
			gameRenderWorld->UpdateEntityDef( classicHookCableHandle, &classicHookCable );
		}
	}

	if ( classicHookHeadHandle == -1 ) {
		const idDict *nail = gameLocal.FindEntityDefDict( "projectile_nail", false );
		idRenderModel *headModel = nail ? renderModelManager->FindModel( nail->GetString( "model" ) ) : NULL;
		if ( headModel != NULL ) {
			memset( &classicHookHead, 0, sizeof( classicHookHead ) );
			classicHookHead.hModel = headModel;
			classicHookHead.shaderParms[ SHADERPARM_RED ] = 1.0f;
			classicHookHead.shaderParms[ SHADERPARM_GREEN ] = 1.0f;
			classicHookHead.shaderParms[ SHADERPARM_BLUE ] = 1.0f;
			classicHookHead.shaderParms[ SHADERPARM_ALPHA ] = 1.0f;
		}
	}
	if ( classicHookHead.hModel == NULL ) {
		return;
	}
	const idMat3 headAxis = dir.ToMat3();
	if ( classicHookHeadHandle == -1 ) {
		classicHookHead.origin = end;
		classicHookHead.axis = headAxis;
		classicHookHead.bounds = classicHookHead.hModel->Bounds( &classicHookHead );
		classicHookHeadHandle = gameRenderWorld->AddEntityDef( &classicHookHead );
	} else if ( classicHookHead.origin != end || classicHookHead.axis != headAxis ) {
		classicHookHead.origin = end;
		classicHookHead.axis = headAxis;
		classicHookHead.bounds = classicHookHead.hModel->Bounds( &classicHookHead );
		gameRenderWorld->UpdateEntityDef( classicHookHeadHandle, &classicHookHead );
	}
}
