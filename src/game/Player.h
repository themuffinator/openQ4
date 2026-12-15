// RAVEN BEGIN
// bdube: note that this file is no longer merged with Doom3 updates
//
// MERGE_DATE 07/07/2004

#ifndef __GAME_PLAYER_H__
#define __GAME_PLAYER_H__

#include "PlayerAirReadout.h"
#include "mp/WeaponOrder.h"
#include "../framework/VRTouchCore.h"
#include "../framework/ScreenTouchCore.h"

/*
===============================================================================

	Player entity.
	
===============================================================================
*/

extern const idEventDef EV_Player_GetButtons;
extern const idEventDef EV_Player_GetMove;
extern const idEventDef EV_Player_GetViewAngles;
extern const idEventDef EV_Player_SetViewAngles;
extern const idEventDef EV_Player_EnableWeapon;
extern const idEventDef EV_Player_DisableWeapon;
extern const idEventDef EV_Player_ExitTeleporter;
extern const idEventDef EV_Player_SelectWeapon;
extern const idEventDef EV_Player_Freeze;
extern const idEventDef EV_SpectatorTouch;
extern const idEventDef EV_Player_SetArmor;
extern const idEventDef EV_Player_SetExtraProjPassEntity;
extern const idEventDef EV_Player_DamageEffect;

const float THIRD_PERSON_FOCUS_DISTANCE	= 512.0f;
const int	LAND_DEFLECT_TIME			= 150;
const int	LAND_RETURN_TIME			= 300;
const int	FOCUS_TIME					= 200;
const int	FOCUS_GUI_TIME				= 300;
const int	FOCUS_USABLE_TIME			= 100;

const int	MAX_WEAPONS					= 16;
const int	MAX_AMMO					= 16;
const int	CARRYOVER_FLAG_AMMO			= 0x40000000;
const int	CARRYOVER_FLAG_ARMOR_LIGHT	= 0x20000000;
const int	CARRYOVER_FLAG_ARMOR_HEAVY	= 0x10000000;
const int	CARRYOVER_WEAPONS_MASK		= 0x0FFFFFFF;
const int	CARRYOVER_FLAGS_MASK		= 0xF0000000;

const int	MAX_SKILL_LEVELS			= 5;

const float	OPENQ4_TURBO_MOVE_SCALE			= 1.875f;
const float	OPENQ4_TURBO_VEHICLE_SPEED_SCALE	= 2.0f;

const int	ZERO_VOLUME					= -40;			// volume at zero
const int	DMG_VOLUME					= 5;			// volume when taking damage
const int	DEATH_VOLUME				= 15;			// volume at death

const int	SAVING_THROW_TIME			= 5000;			// maximum one "saving throw" every five seconds

// grep max_ammo_* in the multiplayer settings, all less than 512 (2^9)
const int	ASYNC_PLAYER_INV_AMMO_BITS = 9;
const int	ASYNC_PLAYER_INV_CLIP_BITS = -7;							// -7 bits to cover the range [-1, 60]
// NOTE: protocol 69 used 6 bits, but that's only used for client -> server traffic, so doesn't affect backwards protocol replay compat
const int	IMPULSE_NUMBER_OF_BITS		= 8;							// allows for 2<<X impulses

#define MAX_CONCURRENT_VOICES	3

// RAVEN BEGIN
// jnewquist: Xenon weapon combo system
#ifdef _XENON
typedef struct
{
	int up;
	int down;
	int left;
	int right;
} nextWeaponCombo_t;
#endif
// RAVEN END

typedef enum {
	FOCUS_NONE,
	FOCUS_GUI,
	FOCUS_BRACKETS,
	FOCUS_VEHICLE,
	FOCUS_LOCKED_VEHICLE,
	FOCUS_USABLE,
	FOCUS_USABLE_VEHICLE,
	FOCUS_CHARACTER,
	FOCUS_MAX
} playerFocus_t;

struct idItemInfo {
	idStr name;
	idStr icon;
};

struct idObjectiveInfo {
	idStr title;
	idStr text;
	idStr screenshot;
};

struct idLevelTriggerInfo {
	idStr levelName;
	idStr triggerName;
};
/*
struct rvDatabaseEntry {
	idStr title;
	idStr text;
	idStr image;
	idStr filter;
};
*/
typedef struct {
	int		time;
	idVec3	dir;		// scaled larger for running
} loggedAccel_t;

typedef struct {
 	int		areaNum;
 	idVec3	pos;
} aasLocation_t;

// powerups
enum {
	// standard powerups
	POWERUP_QUADDAMAGE = 0, 
	POWERUP_HASTE,
	POWERUP_REGENERATION,
	POWERUP_INVISIBILITY,
		
	// ctf powerups
	POWERUP_CTF_MARINEFLAG,
	POWERUP_CTF_STROGGFLAG,
	POWERUP_CTF_ONEFLAG,

	// persistant powerups, keep these with ammo regen first and scout last or persistance breaks
	POWERUP_AMMOREGEN,
	POWERUP_GUARD,
	POWERUP_DOUBLER,
	POWERUP_SCOUT,	// == 1.2 / protocol 69's POWERUP_MAX-1

	POWERUP_MODERATOR, // Note: This has to be here.  Otherwise, it breaks syncronization with some list elsewhere
		
	POWERUP_DEADZONE,

	// Team Powerups
	POWERUP_TEAM_AMMO_REGEN,
	POWERUP_TEAM_HEALTH_REGEN,
	POWERUP_TEAM_DAMAGE_MOD,

	// Quake 4: The Awakening's powerups, appended so every type above keeps its
	// number (content numbers them its own way: idPlayer::PowerupForContentType)
	POWERUP_ADRENALINE,
	POWERUP_FC_ARMOR_REGEN,

	POWERUP_MAX
};

// openQ4 (CORE-07): a campaign save holds one end time per powerup the
// single-player module numbered, which stopped at POWERUP_TEAM_DAMAGE_MOD. The
// Awakening powerups appended after it are multiplayer-only and never saved.
const int POWERUP_SAVED_COUNT = POWERUP_TEAM_DAMAGE_MOD + 1;

enum {
	PMOD_SPEED = 0,
	PMOD_PROJECTILE_DAMAGE,
	PMOD_MELEE_DAMAGE,
	PMOD_MELEE_DISTANCE,
	PMOD_PROJECTILE_DEATHPUSH,
	PMOD_FIRERATE,
	PMOD_MAX
};

typedef enum {
	PE_NONE,
	PE_GRAB_A,
	PE_GRAB_B,
	PE_SALUTE,
	PE_CHEER,
	PE_TAUNT
} playerEmote_t;

// influence levels
enum {
	INFLUENCE_NONE = 0,			// none
	INFLUENCE_LEVEL1,			// no gun or hud
	INFLUENCE_LEVEL2,			// no gun, hud, movement
	INFLUENCE_LEVEL3,			// slow player movement
};

typedef enum { 
	PTS_UNKNOWN = 0,
	PTS_ADVANCED,
	PTS_ELIMINATED,
	PTS_PLAYING,
	PTS_NUM_STATES
} playerTourneyStatus_t;

typedef enum {
	IBS_CAN_BUY = 0,
	IBS_NOT_ALLOWED = 1,
	IBS_ALREADY_HAVE = 2,
	IBS_CANNOT_AFFORD = 3,
} itemBuyStatus_t;

// the weapon mod bits the player snapshot carries (MAX_WEAPONMODS of them)
const int	WEAPON_MODS_SNAPSHOT_MASK = ( 1 << MAX_WEAPONMODS ) - 1;

const int	ASYNC_PLAYER_TOURNEY_STATUS_BITS = idMath::BitsForInteger( PTS_NUM_STATES );

class idInventory {
public:
	int						maxHealth;
	int						weapons;
// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
	int						carryOverWeapons;
// RITUAL END
	int						powerups;
	int						armor;
	int						armorTier;			// openQ4: Classic ruleset armour tier (classicArmorTier_t), meaningful while armor > 0
	int						maxarmor;
	int						ammo[ MAX_AMMO ];
	int						clip[ MAX_WEAPONS ];
	int						powerupEndTime[ POWERUP_MAX ];
	int						weaponMods[ MAX_WEAPONS ];

 	// multiplayer
 	int						ammoPredictTime;
	int						ammoRegenStep[ MAX_WEAPONS ];
	int						ammoRegenTime[ MAX_WEAPONS ];
	int						ammoIndices[ MAX_WEAPONS ];
	int						startingAmmo[ MAX_WEAPONS ];

 	int						lastGiveTime;
 	
	idList<idDict *>		items;
	idStrList				pdas;
	idStrList				pdaSecurity;
	idStrList				videos;

	idList<idLevelTriggerInfo> levelTriggers;

							idInventory() { Clear(); }
							~idInventory() { Clear(); }

	// save games
	void					Save( idSaveGame *savefile ) const;					// archives object for save game file
	void					Restore( idRestoreGame *savefile );					// unarchives object from save game file

	void					Clear( void );
	void					GivePowerUp( idPlayer* player, int powerup, int msec );
	void					ClearPowerUps( void );
	void					ShiftMatchTime( int deltaMsec );
	void					GetPersistantData( idDict &dict );
	void					RestoreInventory( idPlayer *owner, const idDict &dict );
	bool					Give( idPlayer *owner, const idDict &spawnArgs, const char *statname, const char *value, int *idealWeapon, bool updateHud, bool dropped = false, bool checkOnly = false );
	void					Drop( const idDict &spawnArgs, const char *weapon_classname, int weapon_index );
	int						AmmoIndexForAmmoClass( const char *ammo_classname ) const;
	int						MaxAmmoForAmmoClass( idPlayer *owner, const char *ammo_classname ) const;
	int						AmmoIndexForWeaponClass( const char *weapon_classname, int *ammoRequired = NULL );
	const char *			AmmoClassForWeaponClass( const char *weapon_classname);

// RAVEN BEGIN
// mekberg: if the player can pick up the ammo at this time
	bool					DetermineAmmoAvailability( idPlayer* owner, const char *ammoName, int ammoIndex, int ammoAmount, int ammoMax );
// RAVEN END
	
	int						AmmoIndexForWeaponIndex( int weaponIndex );
	int						StartingAmmoForWeaponIndex( int weaponIndex );
	int						AmmoRegenStepForWeaponIndex( int weaponIndex );
	int						AmmoRegenTimeForWeaponIndex( int weaponIndex );

	int						HasAmmo( int index, int amount );
	bool					UseAmmo( int index, int amount );
	int						HasAmmo( const char *weapon_classname );			// looks up the ammo information for the weapon class first

	int						nextItemPickup;
	int						nextItemNum;
	int						onePickupTime;
	idList<idItemInfo>		pickupItemNames;
	idList<idObjectiveInfo>	objectiveNames;
	// openQ4: the objectives completed on this map, oldest first, for the
	// retained pause screen's Objectives page. Not saved: a loaded game
	// starts the list empty, so the save format is unchanged.
	idList<idObjectiveInfo>	completedObjectives;
//	idList<rvDatabaseEntry>	database;
	
	int						secretAreasDiscovered;
};

// alternate views sampled by idPlayer::PresentAlternateView
enum {
	PRESENTATION_ALT_VIEW_NONE = 0,
	PRESENTATION_ALT_VIEW_CAMERA,
	PRESENTATION_ALT_VIEW_PRIVATE_CAMERA,
	PRESENTATION_ALT_VIEW_THIRD_PERSON,
	PRESENTATION_ALT_VIEW_THIRD_PERSON_VEHICLE,
	PRESENTATION_ALT_VIEW_DEATH
};

struct vrWristStatus_t;
struct vrInteractBrackets_t;

class idPlayer : public idActor {
public:

 	enum {
 		EVENT_IMPULSE = idEntity::EVENT_MAXEVENTS,
 		EVENT_EXIT_TELEPORTER,
 		EVENT_ABORT_TELEPORTER,
 		EVENT_POWERUP,
 		EVENT_SPECTATE,
		EVENT_EMOTE,
		EVENT_JUMP,
		EVENT_SPECTATOR_FOLLOW,
		EVENT_AIR_READOUT,
 		EVENT_MAXEVENTS
 	};

	enum spectatorFollow_t {
		SPECTATOR_FOLLOW_NEXT,
		SPECTATOR_FOLLOW_PREV,
		SPECTATOR_FOLLOW_FREE,
		SPECTATOR_FOLLOW_PLAYER,
		SPECTATOR_FOLLOW_AUTO,		// the slot field carries an MP_AUTOTRACK_* mode
		SPECTATOR_FOLLOW_CASTER		// the slot field carries 1 to take the caster view, 0 to give it up
	};

	friend class idThread;

	usercmd_t				usercmd;

	class idPlayerView		playerView;			// handles damage kicks and effects

	bool					alreadyDidTeamAnnouncerSound;
	bool					noclip;
	bool					godmode;
	int						godmodeDamage;
	bool					undying;

	bool					spawnAnglesSet;		// on first usercmd, we must set deltaAngles
	idAngles				spawnAngles;
	idAngles				viewAngles;			// player view angles
	idAngles				cmdAngles;			// player cmd angles

	int						buttonMask;
	int						oldButtons;
	int						oldFlags;

	int						lastHitTime;			// last time projectile fired by player hit target
	int						lastWeaponFireTime;		// openQ4 MP-26: last time this player fired (an invisible one shows itself)
	int						lastSavingThrowTime;	// for the "free miss" effect

	struct playerFlags_s {
		bool		forward			:1;
		bool		backward		:1;
		bool		strafeLeft		:1;
		bool		strafeRight		:1;
		bool		attackHeld		:1;
		bool		weaponFired		:1;
		bool		jump			:1;
		bool		crouch			:1;
		bool		onGround		:1;
		bool		onLadder		:1;
		bool		dead			:1;
		bool		run				:1;
		bool		pain			:1;
		bool		hardLanding		:1;
		bool		softLanding		:1;
		bool		reload			:1;
		bool		teleport		:1;
		bool		turnLeft		:1;
		bool		turnRight		:1;
		bool		hearingLoss		:1;
		bool		objectiveFailed	:1;
		bool		noFallingDamage :1;
	} pfl;
		
	// inventory
	idInventory				inventory;

	rvWeapon*						weapon;
	// openQ4 (MP-15): ui_weaponOrder as parsed, and the text it was parsed from
	mpWeaponOrder_t			weaponOrder;
	idStr					weaponOrderText;
	bool					weaponOrderParsed;
	idEntityPtr<rvViewWeapon>		weaponViewModel;
	idEntityPtr<idAnimatedEntity>	weaponWorldModel;
	const idDeclEntityDef*			weaponDef;


 	idUserInterface *		hud;				// Common hud
	idUserInterface *		powerupHudCleared;	// openQ4: hud whose powerup slots are hidden with nothing owned since
	idUserInterface *		mphud;				// hud overlay containing MP elements
	
	idUserInterface *		objectiveSystem;
	idUserInterface *		cinematicHud;
	bool					objectiveSystemOpen;
	bool					objectiveButtonReleased;
	bool					disableHud;
	bool					showNewObjectives;

	int						lastDmgTime;
	int						deathClearContentsTime;
 	bool					doingDeathSkin;
	int						nextHealthPulse;	// time when health will tick down
	int						nextAmmoRegenPulse[ MAX_AMMO ];	// time when ammo will regenerate
	int						nextArmorPulse;		// time when armor will tick down
	int						adrenalineHealthDrain;	// health Adrenaline takes back each pulse (MP only, not saved)
	// openQ4: Classic ruleset (mp/ClassicRules.h). MP only, not saved.
	int						classicMegaDecayTime;	// next mega health drain; 0 when no mega health is draining
	int						classicHookState;		// classicHookState_t, server authoritative, in the snapshot
	idVec3					classicHookOrigin;		// where the hook is now: in flight, or the point it holds
	idVec3					classicHookStart;		// where it was thrown from; flight is a function of time
	idVec3					classicHookDir;
	int						classicHookFireTime;
	int						classicHookReleaseTime;
	idEntityPtr<idEntity>	classicHookAnchor;		// server: the mover the hook bit into, NULL for the world
	idVec3					classicHookAnchorLocal;	// server: the bite in the anchor's own frame
	bool					classicHookReelSound;	// presentation: the reel loop is playing
	renderEntity_t			classicHookCable;
	int						classicHookCableHandle;
	renderEntity_t			classicHookHead;
	int						classicHookHeadHandle;
	bool					hiddenWeapon;		// if the weapon is hidden ( in noWeapons maps )

	// mp stuff
	int						spectator;

	bool					scoreBoardOpen;
	bool					forceScoreBoard;
	bool					forceRespawn;
	int						forceScoreBoardTime;
	bool					allowedToRespawn;
	bool					inBuyZone;
	bool					inBuyZonePrev;
	bool					spectating;
	bool					lastHitToggle;
	bool					lastArmorHit;
	int						lastHitFrame;			// game frame of the last hit sound feedback
	bool					lastHitArmor;
	int						hitFeedbackCount;		// server: hits that sounded, carried in this player's snapshots
	int						netHitFeedbackCount;	// client: the last count read, -1 before the first
	int						netHitFeedbackTime;		// client: game time of that read
	bool					forcedReady;
	int						lastArenaChange;
	
	bool					wantSpectate;			// from userInfo
	int						inactivityLastInputTime;	// openQ4 MP-12 g_inactivity: the last frame with a changed command
	bool					inactivityWarned;
	bool					initialJoinPending;		// waiting at the connect-time join screen
	bool					initialJoinSpectateApplied;
	bool					initialJoinMenuPending;
	bool					jumpDuringHitch;

 	bool					weaponGone;				// force stop firing
 	bool					useInitialSpawns;		// toggled by a map restart to be active for the first game spawn
 	bool					isLagged;				// replicated from server, true if packets haven't been received from client.
 	bool					isChatting;				// replicated from server, true if the player is chatting.

	int						lastSpectateTeleport;
	int						latchedTeam;			// need to track when team gets changed
 	int						spawnedTime;			// when client first enters the game
 	int						hudTeam;

 	idEntityPtr<idEntity>	teleportEntity;			// while being teleported, this is set to the entity we'll use for exit
	int						teleportKiller;			// entity number of an entity killing us at teleporter exit

	idEntityPtr<idPlayer>	lastKiller;

	// openQ4: transient MP presentation state to focus, briefly follow, and
	// hold DoF focus on the player who killed us (never saved or networked).
	idEntityPtr<idEntity>	deathFocusKiller;
	int						deathFocusStartTime;
	int						deathFocusLastUpdateTime;
	idVec3					deathFocusTarget;
	idVec3					deathFocusDofTarget;
	idAngles				deathFocusAngles;
	bool					deathFocusHasTarget;
	bool					deathFocusAnglesInit;

	// timers
	int						minRespawnTime;			// can respawn when time > this, force after g_forcerespawn
	int						maxRespawnTime;			// force respawn after this time

	// Loadout held before warmup armed the player, and whether it did.
	int						warmupArsenalRestoreWeapons;
	bool					warmupArsenalGranted;

	// openQ4: hit feedback staged this server frame, so a hitscan burst reports
	// one accumulated number instead of one per pellet.
	idEntityPtr<idActor>	hitFeedbackVictim;
	int						hitFeedbackWeapon;
	int						hitFeedbackDamage;
	int						hitFeedbackFlags;

	// the first person view values are always calculated, even
	// if a third person view is used
	idVec3					firstPersonViewOrigin;
	idMat3					firstPersonViewAxis;
	int						presentationViewTime;
	// openQ4 VR: when the last hit pulsed both hands; a blast's pulse in the
	// same moment would only blur which side it came from
	int						vrHitPulseTime;
	// openQ4 VR: in a vehicle seat, where the tracking space faces (the seat's
	// own deltaViewAngles yaw, which binding to the vehicle disturbs), and the
	// vehicle's yaw last frame, while its turns carry the view
	float					vrVehicleDeltaYaw;
	float					vrVehicleYaw;
	bool					vrVehicleYawValid;
	// openQ4 VR: a seat restored from a save faces the vehicle's eye once the
	// headset's frame is known again (UpdateVRVehicleFrame)
	bool					vrVehicleSeatPending;
	// openQ4 VR: where the body stood at the last reported tic (room scale)
	idVec3					vrRoomScaleOrigin;
	bool					vrRoomScaleOriginValid;
	// openQ4 VR: the horizontal world step room scale took with a tic, and that
	// tic's game time. Single player: the step room scale walked the body
	// (UpdateVRRoomScale). Multiplayer: the step the tracking space took with a
	// reported tic's walk (ReportVRRoomScaleWalk); the comfort vignette leaves
	// its speed out. An eye interpolated towards that tic's sample carries what
	// it has not covered yet. Draw-only: never saved or sent.
	idVec3					vrRoomScaleStep;
	int						vrRoomScaleStepTime;
	// openQ4 VR: the body the player sees in the headset (vr_body, VRBody.h): a
	// second render entity of the player model, drawn in the player's own view
	// only and posed on every draw from the tracked head and hands
	vrBodyRig_t				vrBodyRig;
	const idRenderModel *	vrBodyRigModel;		// the model the rig and rest pose were read from
	idJointMat *			vrBodyRest;			// its rest pose
	idJointMat *			vrBodyJoints;		// this draw's pose
	int						vrBodyDefHandle;
	float					vrBodyYaw;			// the torso's heading in the tracking space
	int						vrBodyYawTime;		// when it last followed the head, -1 before
	// this draw
	bool					vrBodyPosed;		// BeginVRBody posed the trunk
	int						vrBodyMode;			// vrBody_t
	float					vrBodyScale;
	idVec3					vrBodyOrigin;
	idMat3					vrBodyAxis;
	bool					vrBodyViewArm[ VR_NUM_HANDS ];	// the view weapon draws this arm's hand at the wrist
	idVec3					vrBodyElbow[ VR_NUM_HANDS ];	// in the body's own space
	idVec3					vrBodyWrist[ VR_NUM_HANDS ];
	idVec3					vrBodyWristForward[ VR_NUM_HANDS ];
	idVec3					vrBodyWristUp[ VR_NUM_HANDS ];
	// openQ4 VR (single player): a free fingertip pressing a world screen
	// (VRTouchCore.h), and the hover ticks a world screen's controls give the
	// hand that points at or touches them. Transient: never saved or sent.
	vrTouch_t				vrTouch;
	int						vrTouchHand;		// the hand the fingertip belongs to, -1 none
	idUserInterface *		vrTouchUI;			// the screen it hovers (compared, never followed)
	// openQ4 (single player): a tap on a touch screen's free area pressing
	// the world screen under it (ScreenTouchCore.h). Transient: never saved or sent.
	openq4::screentouch::Tap	screenTap;
	idUserInterface *		vrHoverUI;			// the world screen the hover ticks follow
	int						vrHoverControl;		// its HoverControl as last ticked
	// in an exposed seat the body is the seat's own animation, its neck under
	// the head: the arms stay on the controls
	bool					vrBodySeated;
	// openQ4 VR: the third-person model's heading under a tracked aim, which
	// holds still while the gun points near straight up or down
	// (VR_ModelYawFollow). Never sent.
	float					vrModelYaw;
	bool					vrModelYawValid;
	// openQ4: with no weapon in hand the body stands with its arms at its
	// sides (IsBodyUnarmed, UpdateUnarmedBody): the arms' turn from the
	// model's rest pose, read once per model. Never saved.
	const idRenderModel *	unarmedArmsModel;	// the model the turns were read from
	bool					unarmedArmsValid;
	jointHandle_t			unarmedArmJoints[ 4 ];	// left shoulder, left elbow, right shoulder, right elbow
	idQuat					unarmedArmTurns[ 4 ];	// each joint's local turn
	float					unarmedArmsWeight;		// how far the arms are down, 0-1
	float					unarmedArmsLeaveWeight;	// as the unarmed pose began to blend out
	bool					unarmedWorldModelHidden;	// the hidden weapon's world model was hidden here
	int						unarmedIdleRestartTime;		// when Torso_IdleThink last swapped the stand, -1 before
	// openQ4 VR: the facing the server last sent this client (deltaViewAngles
	// yaw). The server sets a facing from the weapon hand's usercmd; when it
	// changes the client turns its body so the head faces there instead.
	float					vrSnapshotDeltaYaw;
	bool					vrSnapshotDeltaYawValid;

	// openQ4 VR: the body crouched by the button, until it stands again
	mutable bool			vrButtonCrouch;
	// openQ4 VR: the Arena's presentation camera built the last render view
	// (entrance, intro, spawn-in, tableau): an authored shot, shown flat
	bool					vrPresentationCamera;
	bool					presentationCanInterpolate;
	idVec3					presentationPrevViewOrigin;
	idMat3					presentationPrevViewAxis;
	float					presentationPrevFov;
	idVec3					presentationCurViewOrigin;
	idMat3					presentationCurViewAxis;
	float					presentationCurFov;
	// openQ4 late look (in_presentationView): the authoritative view and usercmd
	// angles at the camera's two samples, and the correction frozen for the draw
	// being prepared. Draw-only, like the samples above: never saved or sent.
	idAngles				presentationPrevLookAngles;
	idAngles				presentationCurLookAngles;
	idAngles				presentationPrevCmdAngles;
	idAngles				presentationCurCmdAngles;
	bool					presentationLookCoupled;
	bool					presentationLookActive;
	idAngles				presentationLookCorrection;
	float					presentationLookInputYaw;	// diagnostics only
	// openQ4 alternate views (cinematic and private cameras, third person, the
	// death camera): the authoritative view sampled once per tic, like the eye
	// above, so the camera and the scene it shows share the presentation clock.
	int						presentationAltViewTime;
	int						presentationAltViewKind;
	int						presentationAltViewSource;
	bool					presentationAltViewCanInterpolate;
	bool					presentationAltViewDrawn;
	idVec3					presentationPrevAltOrigin;
	idMat3					presentationPrevAltAxis;
	float					presentationPrevAltFovX;
	float					presentationPrevAltFovY;
	idVec3					presentationCurAltOrigin;
	idMat3					presentationCurAltAxis;
	float					presentationCurAltFovX;
	float					presentationCurAltFovY;

	idDragEntity			dragEntity;
	idVec3					intentDir;

	rvAASTacticalSensor*	aasSensor;

	idEntityPtr<idEntity>	extraProjPassEntity;
	
	bool					vsMsgState;

	int						lastPickupTime;

	float					buyMenuCash;

	float					handicap; // multiplier for damage/health
	float					spectatorSpeedScale;	// openQ4: ui_spectatorSpeed, clamped; scales pm_spectatespeed

public:
	CLASS_PROTOTYPE( idPlayer );

							idPlayer();
	virtual					~idPlayer();

	void					Spawn( void );
	void					Think( void );
	virtual void			ThinkMatchPaused( int deltaMsec );
	void					CheckInactivity( const usercmd_t &oldCmd );

							// the entity whose interactive GUI the crosshair is on, or NULL
	idEntity *				GetFocusGuiEntity( void ) const { return focusUI != NULL ? focusEnt.GetEntity() : NULL; }

	// save games
	void					Save( idSaveGame *savefile ) const;					// archives object for save game file
	void					Restore( idRestoreGame *savefile );					// unarchives object from save game file

	static const char*		GetSpawnClassname ( void );
	static void				PrecacheSpawnDecls( void );
	static void				PrecacheMultiplayerSpawn( void );
	static void				PrecachePlayerModel( const rvDeclPlayerModel *model );

	virtual void			Hide( void );
	virtual void			Show( void );

	void					Init( void );
 	void					PrepareForRestart( void );
 	virtual void			Restart( void );
	void					SetWeapon ( int weapon );
	void					SetupWeaponEntity( void );
	bool					SelectSpawnPoint( idVec3 &origin, idAngles &angles );
	void					SpawnFromSpawnSpot( void );
	void					SpawnToPoint( const idVec3	&spawn_origin, const idAngles &spawn_angles );
	void					SetClipModel( bool forceSpectatorBBox = false );	// spectator mode uses a different bbox size

	void					SavePersistantInfo( void );
	void					RestorePersistantInfo( void );
	int						PlaySeconds( void ) const;	// openQ4: the run's play time, -1 when unknown
	void					SetLevelTrigger( const char *levelName, const char *triggerName );

 	bool					UserInfoChanged( void );
	idDict *				GetUserInfo( void );
	bool					BalanceTeam( void );
	void					CacheWeapons( void );
// jmarshall
	bool					IsShooting(void);
	float					GetViewHeight(void);
// jmarshall end

 	bool					HandleESC( void );
   	void					EnterCinematic( void );
   	void					ExitCinematic( void );
 	bool					SkipCinematic( void );

	void					UpdateConditions( void );
	void					SetViewAngles( const idAngles &angles );

	void					BiasIntentDir			( idVec3 newIntentDir, float prevBias = 199.0f );

							// delta view angles to allow movers to rotate the view of the player
	void					UpdateDeltaViewAngles( const idAngles &angles );

	virtual bool			Collide( const trace_t &collision, const idVec3 &velocity );

 	virtual void			GetAASLocation( idAAS *aas, idVec3 &pos, int &areaNum ) const;
 	virtual void			DamageFeedback( idEntity *victim, idEntity *inflictor, int &damage );
	void					CalcDamagePoints(  idEntity *inflictor, idEntity *attacker, const idDict *damageDef,
							   const float damageScale, const int location, int *health, int *armor );
	virtual	void			Damage( idEntity *inflictor, idEntity *attacker, const idVec3 &dir, const char *damageDefName, const float damageScale, const int location );
	virtual bool			CanPlayImpactEffect ( idEntity* attacker, idEntity* target );
	virtual void			AddDamageEffect( const trace_t &collision, const idVec3 &velocity, const char *damageDefName, idEntity* inflictor );
	virtual void			ProjectHeadOverlay( const idVec3 &point, const idVec3 &dir, float size, const char *decal );
 							// use exitEntityNum to specify a teleport with private camera view and delayed exit
 	virtual void			Teleport( const idVec3 &origin, const idAngles &angles, idEntity *destination );

	virtual void			GetDebugInfo ( debugInfoProc_t proc, void* userData );

	virtual bool			CanDamage( const idVec3 &origin, idVec3 &damagePoint, idEntity *ignoreEnt );

 	void					Kill( bool delayRespawn, bool nodamage );
	virtual void			Killed( idEntity *inflictor, idEntity *attacker, int damage, const idVec3 &dir, int location );

	renderView_t *			GetRenderView( void );
	void					SmoothenRenderView( bool firstPerson );
	void					CalculateRenderView( void );	// called every tic by player code
	void					CalculateFirstPersonView( void );
	void					StartBenchmarkViewSweep( float degrees, int durationMS );
	void					StopBenchmarkViewSweep( void );
	bool					BenchmarkViewSweepActive( void ) const { return viewSweepActive; }
	void					ResetPresentationViewState( void );
	void					UpdatePresentationViewState( void );
	void					GetPresentationViewPos( idVec3 &origin, idMat3 &axis ) const;
	const idEntity *		GetPresentationCarrier( void ) const;
	bool					CanInterpolatePresentationView( void ) const;
	bool					IsPresentationViewInterpolated( void ) const;
	float					GetPresentationViewBlendFraction( void ) const;
	float					GetPresentationFov( void );
	void					PresentAlternateView( int kind, const idEntity *source );
	bool					AllowsPresentationLook( void ) const;
	bool					GetPresentationLookDiagnostic( float &inputYaw, float &correctionYaw ) const;
	void					UpdatePresentationLook( void );
	void					ApplyPresentationLookToView( idVec3 &origin, idMat3 &axis ) const;
	void					ApplyPresentationLookToEyeAttachment( const idVec3 &eyeOrigin, const idMat3 &eyeAxis, idVec3 &origin, idMat3 &axis ) const;
	
	void					DrawShadow( renderEntity_t *headRenderEnt );
	void					UpdateMultiplayerVisibilityEffects( renderEntity_t *headRenderEnt );
	void					UpdateZoomGuiViewState( void );
	void					DrawHUD( idUserInterface *hud );
	void					DrawInput();

	void					StartRadioChatter ( void );
	void					StopRadioChatter ( void );

	void					WeaponFireFeedback( const idDict *weaponDef );

 	float					DefaultFov( void ) const;
 	float					CalcFov( bool honorZoom );
	void					SetScriptFovOffset( float offset ) { cachedScriptFovOffset = offset; }
	void					CalculateViewWeaponPos( idVec3 &origin, idMat3 &axis, const idVec3 *viewOriginOverride = NULL, const idMat3 *viewAxisOverride = NULL );
	void					GetViewPos( idVec3 &origin, idMat3 &axis ) const;

	// openQ4 VR (src/framework/VRSystem.h). True when this is the local
	// player's first-person view and a headset presents it; trackingYaw
	// places the tracking space in the world.
	bool					GetVRView( vrFrameState_t &frame, float &trackingYaw ) const;
	// The weapon hand's aim turned from the head's heading, degrees (local
	// player aiming with a tracked hand).
	bool					GetVRHandFromHead( float &handFromHead ) const;
	// True while the view weapon follows the weapon-hand controller.
	// True while the weapon follows the weapon-hand controller.
	bool					IsVRHandAiming( void ) const;
	// The view weapon at the weapon hand: from the interpolated eye for
	// drawing, from the simulated eye for the tic. False outside hand aim.
	bool					GetVRWeaponTransform( idVec3 &origin, idMat3 &axis, bool presentation ) const;
	// How much larger than modelled the view model is drawn in the weapon
	// hand (vr_weaponScale): stock guns and hands are built at about half life
	// size for a flat screen. The axis GetVRWeaponTransform returns stays
	// unscaled; rvWeapon::ForeshortenAxis applies this.
	float					GetVRWeaponScale( void ) const;
	// Where shots leave the weapon hand, pulled back out of solid geometry
	// along the way from the body's eye; reach, if given, is the tracked hand.
	bool					GetVRAimOrigin( idVec3 &origin, idVec3 *reach = NULL ) const;
	// Single player: a shot held in the hand starts no further than the body
	// can reach. Follows eye -> hand -> launch with the shot's clip mask (and
	// a projectile's clip model) and moves launch just in front of whatever
	// is in the way. True when it moved.
	bool					ClearVRShot( const idVec3 &eye, const idVec3 &hand, idVec3 &launch, int clipMask,
										const idClipModel *clip = NULL, const idMat3 &clipAxis = mat3_identity ) const;
	// Where this frame's shot from the weapon hand lands, for the aim
	// marker. False when nothing is aimed by hand.
	// Where this frame's shot lands, for the weapon hand's aim marker. False
	// when nothing is aimed by hand.
	bool					GetVRAimMarker( vrAimMarker_t &marker ) const;
	// Room scale: walks the body after the tracked head (vr_roomScale).
	void					UpdateVRRoomScale( void );
	// In a vehicle: the stick drives it the way it faces, and its turns
	// carry the tracked view unless it steers after the driver's turret.
	void					UpdateVRVehicleFrame( void );
	void					FaceVRVehicleSeat( const class rvVehicle *vehicle, const class rvVehiclePosition *seat, const vrFrameState_t &frame );
	// What turns the driven turret: the head, or the controller on the
	// floating screen. seatAim leaves out the vehicle's own turns, which
	// carry a turret already; worldAim is where it points. True for the head.
	bool					GetVRVehicleAim( idAngles &seatAim, idAngles &worldAim ) const;
	// How far the tracking origin sits above the body's eye: a crouch the
	// tracked head made must not lower the view again.
	float					VRCrouchLift( const vrFrameState_t &frame ) const;
	// How far a weapon's zoom narrows each eye now, eased with the zoom.
	float					VRZoomScale( void );
	// A pulse in the local player's weapon hand, other hand, or both; without
	// a headset, a gamepad rumble (weapon hand high motor, other hand low).
	void					VRVibrate( bool weaponHand, bool otherHand, float amplitude, int durationMsec, float direction = 0.0f ) const;
	// openQ4 VR: the event pulses (explosions, reload steps, draws, landings),
	// in the headset only and scaled by vr_hapticEvents; kind names the pulse
	// for vr_debug. Desktop play keeps its rumble as it was.
	void					VREventPulse( bool weaponHand, bool otherHand, float amplitude, int durationMsec, const char *kind, float direction = 0.0f ) const;
	// openQ4 VR: an effect's screen shake (a blast, a heavy footfall) at this
	// strength, distance and size already in it; see idGameLocal::StartViewEffect.
	void					VRBlastPulse( float scale ) const;
	// openQ4 VR: which side of the tracked head a hit travelling along dir came
	// from, -1 left to 1 right; bodySide (the same from the body's view) without one.
	float					VRHitSide( const idVec3 &dir, float bodySide ) const;
	void					UpdateControllerState( void ) const;	// openQ4 (PAD-08): the controller's light and trigger feel
	void					UpdateAimAssist( void );				// openQ4 (PAD-03): aim assistance for controller sticks
	bool					AimAssistTargets( idEntity *ent ) const;
	// The body in the headset (vr_body). BeginVRBody poses the trunk and legs
	// for this draw; the view weapon then hands each wrist's pose to the body
	// (SolveVRViewArm); FinishVRBody poses the full arms to the wrists and
	// submits the body. All three run on every draw, never in a tic.
	void					BeginVRBody( void );
	bool					SolveVRViewArm( int hand, const idVec3 &wrist, const idVec3 &forward, const idVec3 &up, idVec3 &elbow );
	void					FinishVRBody( void );
	void					FreeVRBody( void );
	// openQ4: no weapon in hand (a no_Weapons map such as the MCC's, a weapon a
	// script disabled): the body stands upright with its arms at its sides
	// instead of in the hidden weapon's stance.
	bool					IsBodyUnarmed( void ) const;
	bool					WantsUnarmedBody( void ) const;		// unarmed, and the model has the pose
	bool					TorsoPlaysUnarmed( void );
	bool					PrepareUnarmedArms( void );
	void					UpdateUnarmedBody( void );
	// True while this draw's body has arms for the view weapon to meet.
	bool					VRBodyHasArms( void ) const { return vrBodyPosed && vrBodyMode == VR_BODY_FULL; }
	// A controller in the world as this draw shows it: the palm, and the axes
	// it aims along. False when it is not tracked.
	bool					GetVRHandPose( int hand, idVec3 &palm, idMat3 &aimAxis ) const;
	// The status the wrist displays show this frame (VR-09, VRWristDisplay.h).
	void					GetVRWristStatus( vrWristStatus_t &status );
	// openQ4 VR: true when the active weapon uses a two-handed pistol grip (Blaster).
	bool					IsVRPistolGrip( void ) const;
	// openQ4 VR: world-space 3D quad for the focused interactive GUI surface,
	// drawn per eye in stereo instead of the misaligned flat 2D HUD brackets.
	bool					GetVRInteractBrackets( vrInteractBrackets_t &brackets ) const;
	// The objectives draw in front of the eyes while the status is on the
	// wrists: open, or a failure that ends the mission.
	bool					VRObjectivesInFront( void ) const;
	// The tracked head in the world this tic. False outside a headset view.
	bool					GetVRHeadOrigin( idVec3 &origin ) const;
	// openQ4 VR (single player): a free hand's index fingertip in the world
	// this tic, and the way the hand points. The drawn support hand's
	// fingertip where the arms show it free (vr_body 2), otherwise a point
	// ahead of the controller (VR_FINGERTIP_REACH). The off hand is free
	// unless it holds the foregrip; the weapon hand only without a weapon.
	bool					GetVRFingertip( int hand, idVec3 &tip, idVec3 &pointing ) const;
	// The world screen a free fingertip hovers (VRTouchCore.h): the short ray
	// through the fingertip along the screen's normal, which focuses it with
	// the cursor under the fingertip, and how far in front of it the
	// fingertip is, in metres. False when no fingertip is near one.
	bool					FindVRTouch( idVec3 &start, idVec3 &end, float &distance, int &hand, idEntity *&screen );
	// The fingertip's press: a mouse button on the focused screen.
	void					UpdateVRTouchPress( bool touching, float distance, int hand );
	// A screen tap (ScreenTouchCore.h): end becomes the far point of the ray
	// from start through the tapped point while the tap aims, and its press
	// clicks the world screen that ray focused.
	bool					AimScreenTap( const idVec3 &start, idVec3 &end );
	void					UpdateScreenTapPress( bool focused );
	// A light tick in a hand as a world screen's cursor moves onto another
	// control, as the menus give (vr_menuHaptics).
	void					UpdateVRGuiHover( idUserInterface *ui, int hand );
	// Room scale: report a new tic's predicted progress to the tracking space.
	void					ReportVRRoomScaleWalk( void );
	idVec3					VRRoomScaleLag( float fraction ) const;
	bool					VRRoomScaleStepping( void ) const;
	void					UpdateEyeHeight( bool snap );
 	void					OffsetThirdPersonView( float angle, float range, float height, bool clip );
	// openQ4: how the local view shows this player when it is not through their
	// eyes: a spectator's third-person or chase follow view, or the death camera.
	enum followCamera_t {
		FOLLOW_CAMERA_FIRST = 0,
		FOLLOW_CAMERA_THIRD,
		FOLLOW_CAMERA_CHASE,
		FOLLOW_CAMERA_DEATH
	};
	followCamera_t			FollowCameraMode( void ) const;
	void					OffsetChaseCameraView( const idAngles &look, float range, float height );
// RAVEN BEGIN
// jnewquist: option to avoid clipping against world
	void					OffsetThirdPersonVehicleView( bool clip );
	bool					OffsetThirdPersonTargetView( void );

	bool					Give( const char *statname, const char *value, bool dropped = false, bool updateHud = true );
	bool					GiveItem( idItem *item, bool updateHud = true );
	void					GiveItem( const char *name );
	
	// Inventory
	bool					GiveInventoryItem( idDict *item, bool updateHud = true );
	void					RemoveInventoryItem( idDict *item );
	bool					GiveInventoryItem( const char *name );
	void					RemoveInventoryItem( const char *name );
	void					BeginStartupLoadout( void );
	void					EndStartupLoadout( void );
	bool					IsApplyingStartupLoadout( void ) const;
	void					SetCurrentWeaponReady( void );
	idDict *				FindInventoryItem( const char *name );

	// Wrist computer
	void					GiveObjective				( const char *title, const char *text, const char *screenshot );
	void					CompleteObjective			( const char *title );
	void					FailObjective				( const char *title );
	void					GiveDatabaseEntry			( const idDict* dbEntry, bool hudPopup = true );
	bool					IsObjectiveUp				( void ) const { return objectiveUp; }
	idUserInterface *		GetObjectiveHud				( void ) { return objectiveSystem; }

	// Secret Areas
	void					DiscoverSecretArea			( const char *description);
	
	void					StartBossBattle				( idEntity* ent );

// jmarshall
	const char*				GetNetName(void);
	virtual bool			IsBot(void) { return false; }
// jmarshall end

	// Powerups
	bool					GivePowerUp					( int powerup, int time, bool team = false );
	void					ClearPowerUps				( void );

	void					StartPowerUpEffect			( int powerup );
	void					StopPowerUpEffect			( int powerup );
	
	bool					PowerUpActive				( int powerup ) const;
	// openQ4 MP-26: an invisible player that has not fired for a moment and is
	// not right beside viewer cannot be seen by monsters (Quake 2 rerelease rule)
	bool					HiddenFromMonsters			( const idVec3 &viewer ) const;
	bool					IsFlagCarrier				( void ) const { return PowerUpActive( POWERUP_CTF_MARINEFLAG ) || PowerUpActive( POWERUP_CTF_STROGGFLAG ) || PowerUpActive( POWERUP_CTF_ONEFLAG ); }
	bool					IsStrogg					( void ) const { return isStrogg; }
	float					PowerUpModifier				( int type );
	void					ClearPowerup				( int i );
	const char*				GetArenaPowerupString		( void );

	// Helper methods to retrieving dictionaries
	void                    DebugWeaponWheel( const idCmdArgs &args );
	void                    DebugQuickChat( const idCmdArgs &args );
	void                    DebugStatusBar( const idCmdArgs &args );
	float                   GetWeaponWheelBlend() const;
	const idDeclEntityDef*	GetWeaponDef				( int weaponIndex );
	const idDeclEntityDef*	GetPowerupDef				( int powerupIndex );
	const char*				GetPowerupIcon				( int powerupIndex );
	int						GetPowerupDuration			( int powerupIndex );
	static const char*		GetPowerupDefName			( int powerup );
	static int				PowerupForContentType		( int contentType );

	// Weapons
	bool					GiveWeaponMods				( int mods );
	bool					GiveWeaponMods				( int weapon, int mods );
	void					GiveWeaponMod				( const char* weaponmod );

	int						SlotForWeapon				( const char *weaponName );

	idEntity*				DropItem					( const char* itemClass, const idDict& customArgs, const idVec3& velocity = vec3_origin ) const; 
	void					DropPowerups				( void );
	idEntity*				ResetFlag					( const char* itemClass, const idDict& customArgs ) const;
	void					RespawnFlags				( void );
	void					DropWeapon					( void );
	void					GiveFixedLoadout			( const char *weaponDef );

	bool					WeaponIsEnabled				( void ) const { return weaponEnabled; }
	void					ShowCrosshair				( void );
	void					HideCrosshair				( void );

	void					Reload						( void );
	void					NextWeapon					( void );
	void					NextBestWeapon				( void );
	void					PrevWeapon					( void );
	void					LastWeapon					( void );
 	void					SelectWeapon				( int num, bool force );
	void					SelectWeapon				( const char * );
	void					AddProjectilesFired			( int count );
	void					AddProjectileHits			( int count );
	void					SetLastHitTime				( int time, bool armorHit );
 	void					LowerWeapon					( void );
 	void					RaiseWeapon					( void );
 	void					WeaponLoweringCallback		( void );
 	void					WeaponRisingCallback		( void );
	void					RemoveWeapon				( const char *weap );
	void					Flashlight					( bool on );
	void					ToggleFlashlight			( void );
 	bool					CanShowWeaponViewmodel		( void ) const;

	void					TriggerHitSound				( bool armor );

	// openQ4: server side hit feedback, accumulated across a frame
	void					AccumulateHitFeedback		( idActor *victim, int weapon, int damage, int hitFlags );
	void					FlushHitFeedback			( void );
	void					FlushHitFeedbackState		( void );

	virtual bool			HandleSingleGuiCommand( idEntity *entityGui, idLexer *src );
	bool					GuiActive( void ) { return focusType == FOCUS_GUI; }
	bool					GetFocusGuiPoint( idVec3 &point ) const { if ( focusType != FOCUS_GUI || focusUI == NULL ) return false; point = focusGuiPoint; return true; }

	void					GenerateImpulseForBuyAttempt( const char* itemName );
	bool					AttemptToBuyItem( const char* itemName );
	bool					AttemptToBuyTeamPowerup( const char* itemName );
	void					UpdateTeamPowerups( bool isBuying = false );
	bool					CanBuy( void );
	int						CanSelectWeapon				( const char* weaponName );
	int						GetItemCost(const char* itemName);
	void					PerformImpulse( int impulse );
	void					Spectate( bool spectate, bool force = false );
	// openQ4: Classic ruleset
	void					StartClassicMegaHealth( void );
	void					UpdateClassicMegaHealth( void );
	bool					ClassicMegaHealthActive( void ) const { return classicMegaDecayTime != 0; }
	void					UpdateClassicHook( void );
	void					ResetClassicHook( bool playSound );
	void					PresentClassicHook( void );
	idVec3					ClassicHookFlightPoint( int time ) const;
	bool					UpdateClassicHookAnchor( void );
	int						GetClassicHookState( void ) const { return classicHookState; }
	const idVec3 &			GetClassicHookOrigin( void ) const { return classicHookOrigin; }
	void					FreeClassicHookPresentation( void );
	void					SpectateFreeFly( bool force );	// force is also used by offline demo controls
	void					RequestSpectatorFollow( spectatorFollow_t operation, int targetSlot = -1 );
	// openQ4: live auto-follow. The server keeps one chooser per spectator and
	// moves the camera only to players CanSpectatorFollow allows that spectator.
	int						GetSpectatorAutoFollow( void ) const { return spectatorAutoFollow; }
	float					GetSpectatorSpeedScale( void ) const { return spectatorSpeedScale; }
	static void				NoteSpectatorAutoFollowKill( int attackerSlot, int victimSlot );
 	void					ToggleObjectives ( void );
 	void					ToggleScoreboard( void );
	void					RouteGuiMouse( idUserInterface *gui );
 	void					UpdateHud( void );
	idUserInterface*		GetHud();
	const idUserInterface*	GetHud() const;
	void					SetInfluenceFov( float fov );
 	void					SetInfluenceView( const char *mtr, const char *skinname, float radius, idEntity *ent );
	void					SetInfluenceLevel( int level );
 	int						GetInfluenceLevel( void ) { return influenceActive; };
	void					SetPrivateCameraView( idCamera *camView );
	idCamera *				GetPrivateCameraView( void ) const { return privateCameraView; }
	void					StartFxFov( float duration  );
 	void					UpdateHudWeapon( int displayWeapon = -1 );
	// openQ4: a weapon key that changed nothing (the Remastered strip's refusal).
	bool					WeaponKeyRefused( int num );
	void					RefuseWeaponSelection( int num );
#ifdef _XENON
	void					ResetHUDWeaponSwitch( void );
#endif
	void					UpdateHudStats( idUserInterface *hud );
 	void					UpdateHudAmmo( idUserInterface *hud );
 	void					UpdateHudPowerUps( idUserInterface *hud );
 	void					ShowTip( const char *title, const char *tip, bool autoHide );
 	void					HideTip( void );
 	bool					IsTipVisible( void ) { return tipUp; };
	void					ShowObjective( const char *obj );
 	// openQ4: `remastered` names the Remastered notice that timed out
	// (oq4_closeNewObjective or oq4_closeDoneObjective); NULL closes both.
	void					HideObjective( const char *remastered = NULL );
	bool					ScrollObjectives( int delta );
	idVec3					GetEyePosition( void ) const;

	void					LocalClientPredictionThink( void );
	void					NonLocalClientPredictionThink( void );
	virtual void			ClientPredictionThink( void );
	virtual void			WriteToSnapshot( idBitMsgDelta &msg ) const;
	virtual void			ReadFromSnapshot( const idBitMsgDelta &msg );
	void					WritePlayerStateToSnapshot( int lastSnapshotFrame, idBitMsgDelta &msg ) const;
	void					ReadPlayerStateFromSnapshot( const idBitMsgDelta &msg );

	virtual bool			ClientStale( void );
	virtual void			ClientUnstale( void );

	virtual bool			ServerReceiveEvent( int event, int time, const idBitMsg &msg );

	virtual bool			GetMasterPosition( idVec3 &masterOrigin, idMat3 &masterAxis ) const;
	virtual bool			GetPhysicsToVisualTransform( idVec3 &origin, idMat3 &axis );
	virtual bool			GetPhysicsToSoundTransform( idVec3 &origin, idMat3 &axis );

	virtual bool			ClientReceiveEvent( int event, int time, const idBitMsg &msg );
	
	bool					IsBeingTalkedTo	( void );
 	bool					IsReady			( void );
	// openQ4: the reliable ready message sets this straight from the server
	bool					GetReady		( void ) const { return ready; }
	void					SetReady		( bool value ) { ready = value; }
 	bool					IsRespawning	( void );
 	bool					IsInTeleport	( void );
	bool					IsZoomed		( void );
	bool					IsFlashlightOn	( void );
	virtual bool			IsCrouching		( void ) const;
	
	// voice com muting
	bool					IsPlayerMuted	( idPlayer* player ) const;
	bool					IsPlayerMuted	( int clientNum ) const;
	void					MutePlayer		( idPlayer* player, bool mute );
	void					MutePlayer		( int clientNum, bool mute );
	

	// buddy list
	void					SetFriend		( idPlayer* player, bool isFriend );
	void					SetFriend		( int clientNum, bool isFriend );
	bool					IsFriend		( idPlayer* player ) const;
	bool					IsFriend		( int clientNum ) const;

	// time joined server
	int						GetConnectTime	( void ) const;
	void					SetConnectTime	( int time );

	// emotes
	void					SetEmote		( playerEmote_t emote );
    
	// rankings
	int						GetRank			( void ) const;
	void					SetRank			( int newRank );

	// arenas for tourney mode
	int						GetArena		( void ) const;
	void					SetArena		( int newArena );

 	idEntity				*GetInfluenceEntity( void ) { return influenceEntity; };
 	const idMaterial		*GetInfluenceMaterial( void ) { return influenceMaterial; };
 	float					GetInfluenceRadius( void ) { return influenceRadius; };

	// server side work for in/out of spectate. takes care of spawning it into the world as well
	void					RevokeWarmupArsenal( void );
	void					ServerSpectate( bool spectate );

	// for very specific usage. != GetPhysics()
	idPhysics				*GetPlayerPhysics( void );
 	void					TeleportDeath( int killer );
	// openQ4: MP death killer focus & DoF target tracking (presentation only).
	void					NoteDeathKiller( idEntity *killer, const idAngles *initialAngles = NULL );
	void					ResetDeathKillerFocus( void );
	void					UpdateDeathKillerFocus( void );
	bool					HasDeathKillerFocus( void ) const;
	bool					GetDeathKillerFocus( idVec3 &target ) const;
 	void					SetLeader( bool lead );
 	bool					IsLeader( void );

 	void					UpdateModelSetup( bool forceReload = false );
	void					UpdateSounds(const rvDeclPlayerModel *modelDecl);

	bool					OnLadder( void ) const;

	rvViewWeapon*			GetWeaponViewModel	( void ) const;
	idAnimatedEntity*		GetWeaponWorldModel ( void ) const;
	int						GetCurrentWeapon	( void ) const;
	// openQ4 (MP-15): mp/WeaponOrder.h
	const mpWeaponOrder_t &	GetWeaponOrder		( void );
	int						GetIdealWeapon		( void ) const { return idealWeapon; }
	// openQ4: ui_autoSwitch, with Smart switching (mp/WeaponOrder.h)
	bool					AutoSwitchOnPickup	( int held, int picked );
	int						SmartSwitchRole		( int slot );

	bool					IsGibbed			( void ) const;
	const idVec3&			GetGibDir			( void ) const;

	void					SetInitialHud ( void );

	void					RemoveClientModel ( const char* entityDefName );
	void					RemoveClientModels ( void );
	
	rvClientEntityPtr<rvClientModel> AddClientModel ( const char* entityDefName, const char* shaderName = NULL );

	void					ClientGib			( const idVec3& dir );
	void					ClientDamageEffects ( const idDict& damageDef, const idVec3& dir, int damage, const char *damageDefName = NULL );


	void					ApplyImpulse( idEntity *ent, int id, const idVec3 &point, const idVec3 &impulse, bool splash = false );

	void					GUIMainNotice( const char* message, bool persist = false );
	void					GUIFragNotice( const char* message, bool persist = false );

	virtual bool			EnterVehicle		( idEntity* vehicle );
	virtual bool			ExitVehicle			( bool force = false );

	virtual void			SetClipWorld( int newCW );
	virtual int				GetClipWorld( void ) const;

	virtual idEntity*		GetGroundElevator( idEntity* testElevator=NULL ) const;
	
	int						GetWeaponIndex( const char* weaponName ) const;

	virtual void			SetInstance( int newInstance );
	void					JoinInstance( int newInstance );

	void					ClientInstanceJoin( void );
	void					ClientInstanceLeave( void );

	void					SetHudOverlay( idUserInterface* overlay, int duration );

	void					SetShowHud( bool showHud );
	bool					GetShowHud( void );


	// mekberg: wrap saveMessages
	void					SaveMessage( void );

	// mekberg: set pm_ cvars
	void					SetPMCVars( void );

	void					SetTourneyStatus( playerTourneyStatus_t newStatus ) { tourneyStatus = newStatus; }
	playerTourneyStatus_t	GetTourneyStatus( void ) { return tourneyStatus; }
	const char*				GetTextTourneyStatus( void );

	const idVec4&			GetHitscanTint( void );

	void					ForceScoreboard( bool force, int time );

	// call only on the local player
	idUserInterface*		GetCursorGUI( void );

	bool					CanFire( void ) const;

	bool					AllowedVoiceDest( int from );

// RITUAL BEGIN
// squirrel: added DeadZone multiplayer
	itemBuyStatus_t			ItemBuyStatus( const char* itemName );
	void					WriteWeaponModsToSnapshot( idBitMsgDelta &msg ) const;
	void					ReadWeaponModsFromSnapshot( const idBitMsgDelta &msg, int weaponMods[ MAX_WEAPONS ] );
	bool					CanBuyItem( const char* itemName );
	void					GiveCash( float cashDeltaAmount );
	void					ClampCash( float minCash, float maxCash );
	void					SetCash( float newCashAmount );
	void					ResetCash();
// RITUAL END

	bool					IsFakeClient( void ) const { return entityNumber == ENTITYNUM_NONE; }
	bool					IsLocalClient( void ) const { return entityNumber == gameLocal.localClientNum || IsFakeClient(); }
	bool					IsSpectatedClient( void ) const;
	bool					IsWaitingForPredictAck( void ) const;

	// openQ4: the air reservoir, out of pm_airTics; a bot reads it before it dives.
	int						GetAirTics( void ) const { return airTics; }
	int						GetAirReadoutPercent( void ) const;
	int						GetAirReadoutServerTime( void ) const { return airReadout.serverTime; }
	void					WriteAirReadoutMessage( idBitMsg &msg, bool reliable ) const;

protected:
	void					SetupHead( const char* modelKeyName = "", idVec3 headOffset = idVec3(0, 0, 0) );

private:
	float					vehicleCameraDist;

	jointHandle_t			hipJoint;
	jointHandle_t			chestJoint;
	jointHandle_t			neckLeanJoint;

	idPhysics_Player		physicsObj;			// player physics

 	idList<aasLocation_t>	aasLocation;		// for AI tracking the player

	idStr					modelName;			// current model name
	const rvDeclPlayerModel* modelDecl;

	int						bobFoot;
	float					bobFrac;
	float					bobfracsin;
	int						bobCycle;			// for view bobbing and footstep generation
	float					xyspeed;
	int						stepUpTime;
	float					stepUpDelta;
	float					idealLegsYaw;
	float					legsYaw;
 	bool					legsForward;
	float					oldViewYaw;
	idAngles				viewBobAngles;
	idVec3					viewBob;
	int						landChange;
	int						landTime;
	
	// ddynerman: we read fall deltas from spawnargs, cache them to save some lookups
	float					fatalFallDelta;
	float					hardFallDelta;
	float					softFallDelta;
	float					noFallDelta;

	int						carryOverCurrentWeapon;
	int						currentWeapon;
	int						idealWeapon;
	int						clientIdealWeaponPredictFrame;	// for weapon switch prediction
	int						previousWeapon;
	int						weaponSwitchTime;
	bool					weaponEnabled;
 	bool					showWeaponViewModel;

	rvClientEntityPtr<rvClientAFAttachment>	clientHead;
	bool					objectivesEnabled;
	bool					flagCanFire;

	bool					flashlightOn;
	bool					zoomed;

	bool					reloadModel;

	const idDeclSkin *		skin;
	const idDeclSkin *		weaponViewSkin;
	const idDeclSkin *		headSkin;

	const idDeclSkin *		powerUpSkin;			// active powerup skin
	const idDeclSkin *		gibSkin;

	const idMaterial*		quadOverlay;
	const idMaterial*		hasteOverlay;
	const idMaterial*		regenerationOverlay;
	const idMaterial*		invisibilityOverlay;
	const idMaterial*		powerUpOverlay;

	int						numProjectilesFired;	// number of projectiles fired
	int						numProjectileHits;		// number of hits on mobs

	bool					airless;
	int						airTics;				// set to pm_airTics at start, drops in vacuum
	mpAirReadoutState		airReadout;
	mpAirPublishClock		airPublishClock;
	int						lastAirDamage;

// openQ4 BEGIN
	waterLevel_t			previousWaterLevel;		// water level last think, for entry and exit events
	int						previousWaterType;		// so leaving lava sounds like lava, not water
	int						nextLiquidSurfaceSoundTime; // shared entry/exit sound debounce
	int						nextLiquidDamageTime;	// pain debounce for lava and slime
	int						drownDamage;			// climbs the longer the player stays under
// openQ4 END

	bool					gibDeath;
	bool					gibsLaunched;
	idVec3					gibDir;

	playerTourneyStatus_t	tourneyStatus;
	bool					isStrogg;

	idInterpolate<float>	zoomFov;
	idInterpolate<float>	centerView;
	bool					fxFov;
	float					cachedScriptFovOffset;		// transient cache of spawnArgs "openq4_scriptFovOffset"
	const idUserInterface *	lastPresentedScopeGui;		// transient yaw dedup cache for UpdateZoomGuiViewState
	float					lastPresentedScopeYaw;

	// Deterministic benchmark view sweep.  Driven entirely from game time so
	// automated performance captures can pan the camera without synthesizing
	// operating-system mouse or keyboard input.  Transient by design: never
	// written to save games, and cleared on spawn.
	bool					viewSweepActive;
	int						viewSweepStartTime;
	int						viewSweepDurationMS;
	float					viewSweepDegrees;
	float					viewSweepStartYaw;
	float					viewSweepPitch;

	float					influenceFov;
	int						influenceActive;		// level of influence.. 1 == no gun or hud .. 2 == 1 + no movement
 	idEntity *				influenceEntity;
 	const idMaterial *		influenceMaterial;
	float					influenceRadius;
 	const idDeclSkin *		influenceSkin;

	idCamera *				privateCameraView;

	static const int		NUM_LOGGED_VIEW_ANGLES = 64;		// for weapon turning angle offsets
	idAngles				loggedViewAngles[NUM_LOGGED_VIEW_ANGLES];	// [gameLocal.framenum&(LOGGED_VIEW_ANGLES-1)]
	static const int		NUM_LOGGED_ACCELS = 16;			// for weapon turning angle offsets
	loggedAccel_t			loggedAccel[NUM_LOGGED_ACCELS];	// [currentLoggedAccel & (NUM_LOGGED_ACCELS-1)]
	int						currentLoggedAccel;

	int						demoViewAngleTime;
	idAngles				demoViewAngles;

	// if there is a focusGUIent, the attack button will be changed into mouse clicks
	idUserInterface *		focusUI;
	int						focusTime;
	// openQ4: where the cursor meets the focused interactive GUI (FOCUS_GUI),
	// so the view can focus its depth of field there. Rebuilt every frame by
	// UpdateFocus; not saved.
	idVec3					focusGuiPoint = idVec3( 0.0f, 0.0f, 0.0f );
	playerFocus_t			focusType;
	idEntityPtr<idEntity>	focusEnt;
	idUserInterface *		focusBrackets;	
	int						focusBracketsTime;
	// openQ4 VR: transient entity and GUI slot for world-space 3D interact brackets (not saved).
	idEntityPtr<idEntity>	focusBracketsEnt;
	int						focusBracketsGuiId;

	bool					targetFriendly;

	idEntityPtr<idAI>		talkingNPC;				// NPC who's currently talking to us
 	int						talkCursor;				// show the state of the focusCharacter (0 == can't talk/dead, 1 == ready to talk, 2 == busy talking)
	idUserInterface *		cursor;

	idUserInterface *		overlayHud;			// a temporary hud overlay
	int						overlayHudTime;
	
	// full screen guis track mouse movements directly
	int						oldMouseX;
	int						oldMouseY;
#include "gamesys/WeaponWheelState.h"
#include "QuickChatState.h"
#include "gamesys/StatusBarState.h"
	// the local player's crosshair, hit marker and damage number views, built as it spawns
	void					PrecacheHudPresentation( void );

	bool					tipUp;
	bool					objectiveUp;

	float					dynamicProtectionScale;	// value to scale damage by due to dynamic protection
	int						lastDamageDef;
	idVec3					lastDamageDir;
	// openQ4: when the HUD's damage direction indicator last started. The HUD
	// follows the view only while it shows; unsaved presentation state.
	int						hudHitDirTime;
	int						lastDamageLocation;

	int						predictedFrame;
	// Extra replay tics this remote has already been re-simulated for in the current
	// chain.  Client-only transient state; deliberately not saved.
	int						remotePredictedTics;
	// The same re-simulated tics counted for net_mpPredictDebug from one snapshot to the
	// next. remotePredictedTics is reset by PredictionErrorDecay on every presented frame,
	// so it no longer holds the chain's count when the next snapshot arrives.
	int						remoteChainResimulatedTics;
	idVec3					predictedOrigin;
	idAngles				predictedAngles;
	bool					predictedUpdated;
	idVec3					predictionOriginError;
	idAngles				predictionAnglesError;
	int						predictionErrorTime;

	// mp
 	bool					ready;					// authoritative ready state
	// openQ4: ui_ready is throttled to one change every five seconds, so the
	// console ready commands go over their own reliable message instead.  This
	// shadow copy lets UserInfoChanged tell a genuine ui_ready edit from a
	// stale userinfo resend that would otherwise undo the reliable update.
	bool					readyUserInfo;
 	bool					respawning;				// set to true while in SpawnToPoint for telefrag checks
 	bool					leader;					// for sudden death situations
 	bool					weaponCatchup;			// raise up the weapon silently ( state catchups )
	// openQ4: client only - the game time the server's weapon for this life began its
	// raise, which the client's weapon for it raises from; -1 when there is none to follow
	int						netWeaponRaiseTime;
	int						startupLoadoutDepth;
	bool					isTelefragged;			// proper obituaries
	
	int						lastSpectateChange;
	// openQ4: the entity a followed slot held when this spectator started
	// following it.  UpdateSpectating releases the camera when the slot's entity
	// changes, so a reused slot never inherits a follow by number alone.
	int						spectatorFollowSlot;
	int						spectatorFollowSpawnId;
	int						spectatorAutoFollow;		// MP_AUTOTRACK_*; server only
	mpDemoAutoTrack			spectatorAutoTrack;
 	int						lastTeleFX;
 	unsigned int			lastSnapshotSequence;	// track state hitches on clients
	// openQ4: client only - the game time of the last snapshot read for this player, which
	// says whether the spawn's knockback can still be read as the spawn's clock (Init()
	// leaves it alone, as a respawn must keep it)
	int						lastSnapshotTime;
 	
	int						aimClientNum;			// player num in aim

	// openQ4: an entity pointer, so it reads as NULL once that player has left.
	// It was a raw pointer kept for a second after a knock, and a death in that
	// second credited the kill through it: freed memory if they had disconnected.
	idEntityPtr<idPlayer>	lastImpulsePlayer;		// the last player who gave me an impulse, may be null
	
	int						arena;					// current arena for tourney gameplay

	int						connectTime;
	unsigned int			mutedPlayers;			// bitfield set to which clients this player wants muted
	unsigned int			friendPlayers;			// bitfield set to which clients this player has marked as friends
	int						mutedPlayerIdentities[MAX_CLIENTS] = {};
	int						friendPlayerIdentities[MAX_CLIENTS] = {};
	
	int						voiceDest[MAX_CONCURRENT_VOICES];
	int						voiceDestTimes[MAX_CONCURRENT_VOICES];

	int						rank;

	int						deathSkinTime;
	int						corpseSinkStartTime;
	bool					deathStateHitch;

	playerEmote_t			emote;

	int						powerupEffectTime;
	const idDecl			*powerupEffect;
	int						powerupEffectType;
	idList<jointHandle_t>	powerupEffectJoints;
	rvClientEffectPtr		hasteEffect;
	rvClientEffectPtr		flagEffect;
	rvClientEffectPtr		arenaEffect;

	rvClientEffectPtr		teamHealthRegen;
	bool					teamHealthRegenPending;
	rvClientEffectPtr		teamAmmoRegen;
	bool					teamAmmoRegenPending;
	rvClientEffectPtr		teamDoubler;
	bool					teamDoublerPending;

	idVec4					hitscanTint;
	// end mp

	int						lastImpulseTime;		// time of last impulse
	idEntityPtr<idEntity>	bossEnemy;

	const idDeclEntityDef*	cachedWeaponDefs[ MAX_WEAPONS ];
	const idDeclEntityDef*	cachedPowerupDefs[ POWERUP_MAX ];

	bool					weaponChangeIconsUp;

	int						oldInventoryWeapons;

	const idDeclEntityDef*	itemCosts;

	idVec3					leanVelocity;

	// hack to avoid jittery legs
	int						ignoreOnGroundUntilFrame;
	bool					prevOnGround;

	// lean props
	float					leanMaxSpeed;
	float					leanBlendRatio;
	float					leanMaxLateralAngle;
	float					leanMaxForwardAngle;
	float					leanHeadRatio;
	float					leanHipRatio;

	// flags when server is processing entity events, for acknowledge replies
	bool					serverReceiveEvent;

	bool					WantSmoothing( void ) const;
	bool					AllowsFullRemotePrediction( void ) const;
	void					PredictionErrorDecay( void );

	bool					CanZoom(void);

	void					LookAtKiller( idEntity *inflictor, idEntity *attacker );
	void					ApplyTestInput( void );


	void					StopFiring( void );
	void					FireWeapon( void );
	void					Weapon_Combat( void );
	void					Weapon_NPC( void );
	void					Weapon_GUI( void );
	void					Weapon_Vehicle ( void );
	void					Weapon_Usable ( void );
	void					SpectateCycle( int direction = 1 );
	bool					CycleSpectatorFollow( int direction );
	void					ServerSpectatorFollow( int operation, int targetSlot, int targetSpawnId );
	void					SetSpectatorAutoFollow( int mode );
	void					UpdateSpectatorAutoFollow( void );
	idAngles				GunTurningOffset( void );
	idVec3					GunAcceleratingOffset( void );

	void					CrashLand( const idVec3 &oldOrigin, const idVec3 &oldVelocity );
	void					BobCycle( const idVec3 &pushVelocity );
	void					EvaluateControls( void );
	void					AdjustSpeed( void );
	float					OpenQ4_SwimSpeed( void );		// openQ4: swimming is its own gait
	void					AdjustBodyAngles( void );
	void					Move( void );
	void					SetSpectateOrigin( void );

 	void					InitAASLocation( void );
 	void					SetAASLocation( void );

	idUserInterface *		ActiveGui( void );

	void					UpdateWeapon				( void );
	void					UpdateSpectating			( void );
	void					UpdateAir					( void );
// openQ4 BEGIN
	void					UpdateLiquid				( void );
	void					PlayLiquidSound				( const char *key, const s_channelType channel );
	void					PlayLiquidEffect			( const char *key, const idVec3 &origin );
	void					SetLiquidBubbles			( bool active, const char *liquid );
	void					SpawnLiquidTestVolume		( void );
// openQ4 END
	void					UpdateGravity				( void );
	void					HandleObjectiveInput		( void );
	void					HandleCheats				( void );
	void					ClearCheatState				( void );
	void					UpdateViewAngles			( void );
	bool					UpdateBenchmarkViewSweep	( void );
	void					UpdatePowerUps				( void );
 	void					UpdateDeathSkin				( bool state_hitch );
	void					UpdateFocus					( void );
 	void					UpdateLocation				( void );
	void					UpdateObjectiveInfo			( void );
	void					UpdateIntentDir				( void );	

	void					LoadDeferredModel			( void );

	void					ClearFocus					( void );
	void					UpdateFocusCharacter		( idEntity* newEnt );
	void					SetFocus					( playerFocus_t type, int focusTime, idEntity* ent, idUserInterface* ui );

	void					UpdateDeathShader			( bool state_hitch );
	
//	void					InitWeapon					( void );

	bool					IsLegsIdle					( bool crouching ) const;

	void					CheckAckReply				( void ) const;
	
	void					Event_GetButtons			( void );
	void					Event_GetMove				( void );
	void					Event_GetViewAngles			( void );
	void					Event_SetViewAngles			( const idVec3 &vec );
	void					Event_StopFxFov				( void );
	void					Event_EnableWeapon			( void );
	void					Event_DisableWeapon			( void );
	void					Event_GetCurrentWeapon		( void );
	void					Event_GetPreviousWeapon		( void );
	void					Event_SelectWeapon			( const char *weaponName );
	void					Event_GetWeaponEntity		( void );
	void					Event_ExitTeleporter		( void );
	void					Event_HideTip				( void );
	void					Event_LevelTrigger			( void );
	void					Event_GetViewPos			( void );
	void					Event_TeleportPlayer		( idVec3 &newPos, idVec3 &newAngles );
	void					Event_Freeze				( float f );
	void					Event_HideDatabaseEntry		( void );	
	void					Event_ZoomIn				( void );
	void					Event_ZoomOut				( void );
	void					Event_FinishHearingLoss		( float fadeTime );
	void					Event_GetAmmoData			( const char *ammoClass );
	void					Event_RefillAmmo			( void );
	void					Event_AllowFallDamage		( int toggle );
	
	void					Event_EnableTarget			( void );
	void					Event_DisableTarget			( void );
	virtual void			Event_DamageOverTimeEffect	( int endTime, int interval, const char *damageDefName );
	
	// RAVEN BEGIN
	// twhitaker: added Event_ApplyImpulse
	void					Event_ApplyImpulse			( idEntity* ent, idVec3 &point, idVec3 &impulse	);

	// mekberg:	added sethealth
	void					Event_SetHealth					( float newHealth );
	void					Event_SetArmor					( float newArmor );

	void					Event_SetExtraProjPassEntity( idEntity* _extraProjPassEntity );
	void					Event_DamageEffect			( const char *damageDefName, idEntity* _damageFromEnt  );

	// mekberg: allow enabling/disabling of objectives
	void					Event_EnableObjectives		( void );
	void					Event_DisableObjectives		( void );

	//  mekberg: don't supress showing new objectives anymore
	void					Event_AllowNewObjectives	( void );

	bool doInitWeapon;
	void					InitWeapon			( void );
	// RAVEN END

	stateResult_t			State_Wait_Alive				( const stateParms_t& parms );
	stateResult_t			State_Wait_ReloadAnim			( const stateParms_t& parms );
	
	stateResult_t			State_Torso_Idle				( const stateParms_t& parms );
	stateResult_t			State_Torso_IdleThink			( const stateParms_t& parms );
	stateResult_t			TorsoIdleTransitions			( const stateParms_t& parms );
	stateResult_t			State_Torso_Teleport			( const stateParms_t& parms );
	stateResult_t			State_Torso_RaiseWeapon			( const stateParms_t& parms );
	stateResult_t			State_Torso_LowerWeapon			( const stateParms_t& parms );
	stateResult_t			State_Torso_Lowered				( const stateParms_t& parms );
	stateResult_t			State_Torso_Fire				( const stateParms_t& parms );
	stateResult_t			State_Torso_Fire_Windup			( const stateParms_t& parms );

	stateResult_t			State_Torso_Reload				( const stateParms_t& parms );
	stateResult_t			State_Torso_Pain				( const stateParms_t& parms );
	stateResult_t			State_Torso_Dead				( const stateParms_t& parms );
	stateResult_t			State_Torso_Emote				( const stateParms_t& parms );
	
	stateResult_t			State_Legs_Idle					( const stateParms_t& parms );
	stateResult_t			State_Legs_Run_Forward			( const stateParms_t& parms );
	stateResult_t			State_Legs_Run_Backward			( const stateParms_t& parms );
	stateResult_t			State_Legs_Run_Left				( const stateParms_t& parms );
	stateResult_t			State_Legs_Run_Right			( const stateParms_t& parms );
	stateResult_t			State_Legs_Walk_Forward			( const stateParms_t& parms );
	stateResult_t			State_Legs_Walk_Backward		( const stateParms_t& parms );
	stateResult_t			State_Legs_Walk_Left			( const stateParms_t& parms );
	stateResult_t			State_Legs_Walk_Right			( const stateParms_t& parms );
	stateResult_t			State_Legs_Crouch				( const stateParms_t& parms );
	stateResult_t			State_Legs_Uncrouch				( const stateParms_t& parms );
	stateResult_t			State_Legs_Crouch_Idle			( const stateParms_t& parms );
	stateResult_t			State_Legs_Crouch_Forward		( const stateParms_t& parms );
	stateResult_t			State_Legs_Crouch_Backward		( const stateParms_t& parms );
	stateResult_t			State_Legs_Jump					( const stateParms_t& parms );
	stateResult_t			State_Legs_Fall					( const stateParms_t& parms );
	stateResult_t			State_Legs_Land					( const stateParms_t& parms );
	stateResult_t			State_Legs_Dead					( const stateParms_t& parms );
	
 	CLASS_STATES_PROTOTYPE( idPlayer );
};

ID_INLINE bool idPlayer::IsBeingTalkedTo( void ) {
	return talkingNPC!=NULL;
}

ID_INLINE bool idPlayer::IsRespawning( void ) {
 	return respawning;
}

ID_INLINE idPhysics* idPlayer::GetPlayerPhysics( void ) {
	return &physicsObj;
}

ID_INLINE bool idPlayer::IsInTeleport( void ) {
 	return ( teleportEntity.GetEntity() != NULL );
}

ID_INLINE void idPlayer::SetLeader( bool lead ) {
	leader = lead;
}

ID_INLINE bool idPlayer::IsLeader( void ) {
 	return leader;
}

ID_INLINE bool idPlayer::IsZoomed( void ) {
	return zoomed;
}

ID_INLINE bool idPlayer::IsFlashlightOn( void ) {
	return !gameLocal.isMultiplayer && flashlightOn;
}

ID_INLINE rvViewWeapon* idPlayer::GetWeaponViewModel( void ) const {
	return weaponViewModel;
}

ID_INLINE idAnimatedEntity* idPlayer::GetWeaponWorldModel( void ) const {
	return weaponWorldModel;
}

ID_INLINE int idPlayer::GetCurrentWeapon( void ) const {
	return currentWeapon;
}

ID_INLINE bool idPlayer::IsGibbed( void ) const {
	return gibDeath;
}

ID_INLINE const idVec3& idPlayer::GetGibDir( void ) const {
	return gibDir;
}

ID_INLINE int idPlayer::GetClipWorld( void ) const {
	return clipWorld;
}

ID_INLINE void idPlayer::SetClipWorld( int newCW ) {
	idEntity::SetClipWorld( newCW );
	
	if( head.GetEntity() ) {
		head.GetEntity()->SetClipWorld( newCW );

		head.GetEntity()->UnlinkCombat();
		head.GetEntity()->LinkCombat();
	}

	if( weapon ) {
		if( weapon->GetViewModel() ) {
			weapon->GetViewModel()->SetClipWorld( newCW );
		}

		if( weapon->GetWorldModel() ) {
			weapon->GetWorldModel()->SetClipWorld( newCW );
		}
	}

	UnlinkCombat();
	LinkCombat();
}

ID_INLINE int idPlayer::GetWeaponIndex( const char* weaponName ) const {
	for( int i = 0; i < MAX_WEAPONS; i++ ) {
		if( !idStr::Icmp( spawnArgs.GetString( va( "def_weapon%d", i ), "" ), weaponName ) ) {
			return i;
		}
	}

	return 0;
}

ID_INLINE idUserInterface* idPlayer::GetHud() {
	return vehicleController.IsDriving() ? vehicleController.GetHud() : hud;
}

ID_INLINE const idUserInterface* idPlayer::GetHud() const {
	return vehicleController.IsDriving() ? vehicleController.GetHud() : hud;
}

ID_INLINE bool idPlayer::IsPlayerMuted( idPlayer* player ) const {
	return player != NULL && IsPlayerMuted( player->entityNumber );
}

ID_INLINE void idPlayer::MutePlayer( idPlayer* player, bool mute ) {
	if ( player == NULL ) {
		return;
	}
	MutePlayer( player->entityNumber, mute );
}

ID_INLINE bool idPlayer::IsFriend( idPlayer* player ) const {
	return player != NULL && IsFriend( player->entityNumber );
}

ID_INLINE void idPlayer::SetFriend( idPlayer* player, bool isFriend ) {
	if ( player == NULL ) {
		return;
	}
	SetFriend( player->entityNumber, isFriend );
}

ID_INLINE int idPlayer::GetConnectTime( void ) const {
	return connectTime;
}

ID_INLINE void idPlayer::SetConnectTime( int time ) {
	connectTime = time;
}

ID_INLINE int idPlayer::GetRank( void ) const {
	return rank;
}

ID_INLINE void idPlayer::SetRank( int newRank ) {
	rank = newRank;
}

ID_INLINE int idPlayer::GetArena( void ) const {
	return arena;
}

ID_INLINE bool idPlayer::CanFire( void ) const {
	return flagCanFire;
}

ID_INLINE bool idPlayer::IsWaitingForPredictAck( void ) const {
	return ( clientIdealWeaponPredictFrame != -1 );
}

// openQ4 (PAD-03): forget the local player's aim-assist target and published
// values; MapShutdown calls it when it resets the in_aimAssist* cvars
void Player_ResetAimAssist( void );

#endif /* !__GAME_PLAYER_H__ */

// RAVEN END
