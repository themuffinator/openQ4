
#ifndef __SYS_CVAR_H__
#define __SYS_CVAR_H__


/*
===============================================================================

	idModeCVar

	openQ4 (CORE-07): a game cvar whose default or flags differ between the
	campaign (game_sp) and network play (game_mp). One module serves both, but
	a few settings kept separate declarations while they lived in separate
	modules (player collision shape, server defaults, archive flags). The
	constructor takes the single-player declaration first; ApplyModuleMode
	swaps in the multiplayer default and flags before the module registers its
	cvars, so registration, reset and the archive see the mode's declaration.
	A value the player set is kept, as for any cvar.

	A value the player never set follows the mode, for the mode cvars that
	FollowsMode names: the engine keeps every cvar's value across the module
	reload, so without this the next mode would inherit the last one's
	default (a listen server started from the menu kept the campaign's box
	collision, pm_usecylinder 0, and archived it).

===============================================================================
*/

class idModeCVar : public idCVar {
public:
							idModeCVar( const char *name, const char *spValue, int spFlags,
										const char *mpValue, int mpFlags, const char *description,
										argCompletion_t valueCompletion = NULL );
							idModeCVar( const char *name, const char *spValue, int spFlags,
										const char *mpValue, int mpFlags, const char *description,
										const char **valueStrings, argCompletion_t valueCompletion = NULL );

	// Call once per module load, before idCVar::RegisterStaticVars().
	static void				ApplyModuleMode( bool multiplayer );
	// Call right after idCVar::RegisterStaticVars().
	static void				ApplyModeDefaults( void );
	// A client or demo session ran in this load: the server set the
	// network-synced values, so they stay the mode's, not the player's.
	static void				NoteClientSession( void );
	// Call as the module finalizes, while the cvar system is still there.
	static void				ReleaseModuleMode( void );

private:
	const char *			spValue;
	int						spFlags;
	const char *			mpValue;
	int						mpFlags;
	idModeCVar *			nextModeCVar;
	bool					followingDefault;	// this load gives it the mode's default
	bool					FollowsMode( void ) const;
	bool					FollowsDefaultAtLoad( void ) const;
	void					SetModeValue( const char *newValue );
	static idModeCVar *		modeCVars;
	static bool				registeredInImage;	// RegisterStaticVars has run in this loaded image
	static bool				clientSessionSeen;	// a client or demo session ran in this load
};
extern idCVar	developer;

extern idCVar	g_cinematic;
extern idCVar	g_cinematicMaxSkipTime;
extern idCVar	g_cinematicSkipFrameMsec;
extern idCVar	g_autoSkipCinematics;
extern idCVar	g_objectivesToggle;
extern idCVar	g_allowAssetlessStartup;
extern idCVar	g_corpseRemoveDelaySP;
extern idCVar	g_corpseRemoveDelayMP;
extern idCVar	g_corpseSink;

// RAVEN BEGIN
// jnewquist: vertical stretch for letterboxed cinematics authored for 4:3 aspect
extern idCVar	g_fixedHorizFOV;
// RAVEN END

extern idCVar	g_monsters;
extern idCVar	g_decals;
extern idCVar	g_knockback;
extern idCVar	g_skill;
extern idCVar	g_turboMode;
extern idCVar	g_gravity;
extern idCVar	g_mp_gravity;
extern idCVar	g_skipFX;
extern idCVar	g_skipParticles;
extern idCVar	g_projectileLights;
extern idCVar	g_classicDynamicLights;
extern idCVar	g_classicDynamicLightScale;
extern idCVar	g_doubleVision;
extern idCVar	g_muzzleFlash;

extern idCVar	g_nailTrail;
extern idCVar	g_grenadeTrail;
extern idCVar	g_rocketTrail;
extern idCVar	g_railTrail;
extern idCVar	g_napalmTrail;

extern idCVar	g_predictedProjectiles;
extern idCVar	g_projectilePredictionDebug;

extern idCVar	g_disasm;
extern idCVar	g_debugBounds;
extern idCVar	g_debugAnim;
extern idCVar	g_debugMove;
extern idCVar	g_debugDamage;
extern idCVar	g_debugDamageDetails;
extern idCVar	g_debugWeapon;
extern idCVar	g_debugScript;
extern idCVar	g_debugMover;
extern idCVar	g_debugTriggers;
extern idCVar	g_debugCinematic;
// RAVEN BEGIN
// bdube: added
extern idCVar	g_debugState;
extern idCVar	g_stopTime;
extern idCVar	g_armorProtection;
extern idCVar	g_armorProtectionMP;
//extern idCVar	g_damageScale;
// jsinger: added to support binary read/write
extern idCVar	com_BinaryRead;
#ifdef RV_BINARYDECLS
extern idCVar	com_BinaryDeclRead;
#endif
// jsinger: added to support loading all decls from a single file
#ifdef RV_SINGLE_DECL_FILE
extern idCVar	com_SingleDeclFile;
extern idCVar	com_WriteSingleDeclFile;
#endif
extern idCVar	com_BinaryWrite;
// RAVEN END
extern idCVar	g_useDynamicProtection;
extern idCVar	g_healthTakeTime;
extern idCVar	g_healthTakeAmt;
extern idCVar	g_healthTakeLimit;

extern idCVar	g_showPVS;
extern idCVar	g_showTargets;
extern idCVar	g_showTriggers;
extern idCVar	g_showCollisionWorld;
extern idCVar	g_showCollisionModels;
extern idCVar	g_showCollisionTraces;
// RAVEN BEGIN
// ddynerman: SD's clip sector code
extern idCVar	g_showClipSectors;
extern idCVar	g_showClipSectorFilter;
extern idCVar	g_showAreaClipSectors;
// RAVEN END
extern idCVar	g_maxShowDistance;
extern idCVar	g_showEntityInfo;
extern idCVar	g_showviewpos;
extern idCVar	g_debugYawHud;
extern idCVar	g_showcamerainfo;
extern idCVar	g_showTestModelFrame;
extern idCVar	g_showActiveEntities;
extern idCVar	g_showEnemies;
extern idCVar	g_presentationInterpolation;
extern idCVar	g_frametime;
extern idCVar	g_clipFastQueries;
extern idCVar	g_animatorBoundsFromReference;
extern idCVar	g_timeentities;

// RAVEN BEGIN
// bdube: new debug cvar
extern idCVar	g_debugVehicle;
extern idCVar	g_showFrameCmds;
extern idCVar	g_showGodDamage;
// RAVEN END

// RAVEN BEGIN
// twhitaker: debug cvars for rvVehicleDriver
extern idCVar	g_debugVehicleDriver;
extern idCVar	g_debugVehicleAI;
extern idCVar	g_vehicleMode;
// RAVEN END
extern idCVar	g_allowVehicleGunOverheat;

extern idCVar	ai_debugScript;
extern idCVar	ai_debugMove;
extern idCVar	ai_debugTrajectory;
extern idCVar	ai_debugTactical;
extern idCVar	ai_debugFilterString;
extern idCVar	ai_debugActions;
extern idCVar	g_splineRollLookahead;
extern idCVar	g_splineRollMultiplier;
extern idCVar	ai_testPredictPath;
extern idCVar	ai_showCombatNodes;
extern idCVar	ai_showPaths;
extern idCVar	ai_showObstacleAvoidance;
extern idCVar	ai_blockedFailSafe;
extern idCVar	ai_debugSquad;
extern idCVar	ai_debugStealth;
extern idCVar	ai_allowTacticalRush;

// RAVEN BEGIN
// nmckenzie: added speeds and freeze
extern idCVar	ai_speeds;
extern idCVar	ai_freeze;
extern idCVar	ai_animShow;
extern idCVar	ai_showCover;
extern idCVar	ai_showTacticalFeatures;
extern idCVar	ai_disableEntTactical;
extern idCVar	ai_disableAttacks;
extern idCVar	ai_disableSimpleThink;
extern idCVar	ai_disableCover;
extern idCVar	ai_debugHelpers;
// cdr: added new master move type
extern idCVar	ai_useRVMasterMove;
//jshepard: allow old AAS files
extern idCVar	ai_scriptedMoveTimeout;
extern idCVar	ai_medicApproachTimeout;
extern idCVar	ai_coverMoveTimeout;
extern idCVar	ai_allowOldAAS;
// twhitaker: debugging support for eye focus
extern idCVar	ai_debugEyeFocus;
//mcg: always allow player to push buddies, unless scripted
extern idCVar	ai_playerPushAlways;
// RAVEN END

extern idCVar	g_dvTime;
extern idCVar	g_dvAmplitude;
extern idCVar	g_dvFrequency;

extern idCVar	g_kickTime;
extern idCVar	g_kickAmplitude;
extern idCVar	g_blobTime;
extern idCVar	g_blobSize;

extern idCVar	g_testHealthVision;
extern idCVar	g_editEntityMode;
// RAVEN BEGIN
extern idCVar	g_editEntityDistance;
// rhummer: Allow to customize the distance the text is drawn for edit entities, Zack request.
extern idCVar	g_editEntityTextDistance;
// rjohnson: entity usage stats
extern idCVar	g_keepEntityStats;
// RAVEN END
extern idCVar	g_dragEntity;
extern idCVar	g_dragDamping;
extern idCVar	g_dragShowSelection;
extern idCVar	g_dropItemRotation;

extern idCVar	g_vehicleVelocity;
extern idCVar	g_vehicleForce;

extern idCVar	hud_showSpeed;
extern idCVar	hud_showInput;
extern idCVar	hud_inputPosition;
extern idCVar	hud_inputColor;
// openQ4 BEGIN
extern idCVar	hud_damageNumbers;
extern idCVar	hud_damageNumberStyle;
extern idCVar	hud_damageNumberScale;
extern idCVar	hud_scorePlums;
extern idCVar	hud_hitMarker;
extern idCVar	hud_hitMarkerScale;
extern idCVar	hud_crosshairHitFlash;
extern idCVar	hud_crosshairAnimated;
extern idCVar	hud_crosshairCockpit;
extern idCVar	hud_hitSound;
extern idCVar	g_announcer;
extern idCVar	hud_crosshairAmmo;
extern idCVar	hud_crosshairNames;
extern idCVar	hud_itemTimers;
extern idCVar	hud_teamLocations;
extern idCVar	hud_localClock;
// openQ4 END

extern idCVar	ik_enable;
extern idCVar	ik_debug;

extern idCVar	af_useLinearTime;
extern idCVar	af_useImpulseFriction;
extern idCVar	af_useJointImpulseFriction;
extern idCVar	af_useSymmetry;
extern idCVar	af_skipSelfCollision;
extern idCVar	af_skipLimits;
extern idCVar	af_skipFriction;
extern idCVar	af_forceFriction;
extern idCVar	af_maxLinearVelocity;
extern idCVar	af_maxAngularVelocity;
extern idCVar	af_timeScale;
extern idCVar	af_jointFrictionScale;
extern idCVar	af_contactFrictionScale;
extern idCVar	af_highlightBody;
extern idCVar	af_highlightConstraint;
extern idCVar	af_showTimings;
extern idCVar	af_showConstraints;
extern idCVar	af_showConstraintNames;
extern idCVar	af_showConstrainedBodies;
extern idCVar	af_showPrimaryOnly;
extern idCVar	af_showTrees;
extern idCVar	af_showLimits;
extern idCVar	af_showBodies;
extern idCVar	af_showBodyNames;
extern idCVar	af_showMass;
extern idCVar	af_showTotalMass;
extern idCVar	af_showInertia;
extern idCVar	af_showVelocity;
extern idCVar	af_showActive;
extern idCVar	af_testSolid;
extern idCVar	g_enhancedPhysics;
extern idCVar	rb_enhancedIterations;
extern idCVar	rb_enhancedMargin;
extern idCVar	rb_enhancedFrictionScale;
extern idCVar	rb_enhancedImpactFrictionScale;
extern idCVar	rb_enhancedBounceResting;
extern idCVar	rb_enhancedFeatureGaps;
extern idCVar	rb_enhancedRollingFriction;
extern idCVar	rb_enhancedSpinningFriction;
extern idCVar	rb_enhancedRotationSweep;
extern idCVar	rb_enhancedPersistFrames;
extern idCVar	rb_enhancedSleepSpeed;
extern idCVar	rb_enhancedSleepAngularSpeed;
extern idCVar	rb_enhancedSleepFrames;
extern idCVar	rb_enhancedRestTest;
extern idCVar	rb_enhancedIslandRestFrames;
extern idCVar	rb_enhancedDebug;
extern idCVar	af_enhancedIterations;
extern idCVar	af_enhancedTolerance;
extern idCVar	af_enhancedEmbeddedSweep;
extern idCVar	af_enhancedAuditFrames;
extern idCVar	af_enhancedFallbackError;
extern idCVar	af_enhancedWarmStart;
extern idCVar	af_enhancedMargin;
extern idCVar	af_enhancedFeatureGaps;
extern idCVar	af_enhancedSlop;
extern idCVar	af_enhancedRecoveryRate;
extern idCVar	af_enhancedMaxRecovery;
extern idCVar	af_enhancedMaxJointCorrection;
extern idCVar	af_enhancedMaxJointRecovery;
extern idCVar	af_enhancedJointStretch;
extern idCVar	af_enhancedCollisionContacts;
extern idCVar	af_enhancedImpactFrictionScale;
extern idCVar	af_enhancedRecoverySweep;
extern idCVar	af_enhancedRotationSweep;
extern idCVar	af_enhancedPersistFrames;
extern idCVar	af_enhancedSleepSpeed;
extern idCVar	af_enhancedSleepAngularSpeed;
extern idCVar	af_enhancedSleepFrames;
extern idCVar	af_enhancedExactFrames;
extern idCVar	af_enhancedImpulseGuard;
extern idCVar	af_enhancedImpactFriction;
extern idCVar	af_enhancedBounce;
extern idCVar	af_enhancedInheritTime;
extern idCVar	af_enhancedMaxInheritSpeed;
extern idCVar	af_enhancedDebug;
extern idCVar	si_enhancedPhysics;

extern idCVar	rb_showTimings;
extern idCVar	rb_showBodies;
extern idCVar	rb_showMass;
extern idCVar	rb_showInertia;
extern idCVar	rb_showVelocity;
extern idCVar	rb_showActive;

extern idCVar	pm_jumpheight;
extern idCVar	pm_stepsize;
extern idCVar	pm_crouchspeed;
// RAVEN BEGIN
extern idCVar	pm_speed;
extern idCVar	pm_walkspeed;
extern idCVar	pm_zoomedSlow;
extern idCVar 	pm_isZoomed;
// RAVEN END
extern idCVar	pm_noclipspeed;
extern idCVar	pm_spectatespeed;
extern idCVar	pm_spectatebbox;
extern idModeCVar pm_usecylinder;
extern idCVar	pm_minviewpitch;
extern idCVar	pm_maxviewpitch;
extern idCVar	pm_stamina;
extern idCVar	pm_staminathreshold;
extern idCVar	pm_staminarate;
extern idCVar	pm_crouchheight;
extern idCVar	pm_crouchviewheight;
extern idCVar	pm_normalheight;
extern idCVar	pm_normalviewheight;
extern idCVar	pm_deadheight;
extern idCVar	pm_deadviewheight;
extern idCVar	pm_crouchrate;
extern idCVar	pm_bboxwidth;
extern idCVar	pm_crouchbob;
extern idCVar	pm_walkbob;
extern idCVar	pm_runbob;
extern idCVar	pm_runpitch;
extern idCVar	pm_runroll;
extern idCVar	pm_bobup;
extern idCVar	pm_bobpitch;
extern idCVar	pm_bobroll;
extern idCVar	pm_thirdPersonRange;
extern idCVar	pm_thirdPersonHeight;
extern idCVar	pm_thirdPersonAngle;
extern idCVar	pm_thirdPersonClip;
extern idCVar	pm_thirdPerson;
extern idCVar	pm_thirdPersonDeath;
extern idCVar	g_spectatorFollowView;
extern idCVar	g_chaseCameraRange;
extern idCVar	g_chaseCameraHeight;
extern idCVar	g_deathCamera;
extern idCVar	ui_spectatorSpeed;
extern idCVar	pm_modelView;
extern idCVar	pm_airTics;

// openQ4 BEGIN
extern idCVar	pm_waterAirTics;
extern idCVar	pm_swimSpeed;
extern idCVar	pm_swimSpeedFast;
extern idCVar	g_liquidDamageInterval;
extern idCVar	g_drownDamageMax;
extern idCVar	g_liquidScreenTint;
extern idCVar	g_debugLiquid;
extern idCVar	g_liquidTestVolume;
extern idCVar	g_liquidTestVolumeSize;
// openQ4 END

// nmckenzie: added ability to try alternate accelerations.
extern idCVar	pm_acceloverride;
extern idCVar	pm_frictionoverride;
extern idCVar	pm_forcespectatormove;
extern idCVar	pm_thirdPersonTarget;
// bdube: vehicle
extern idCVar	pm_vehicleLean;
extern idCVar	pm_vehicleCameraSnap;
extern idCVar	pm_vehicleCameraScaleMax;
extern idCVar	pm_vehicleSoundLerpScale;
extern idCVar	pm_vehicleCameraSpeedScale;
extern idCVar	pm_vehicleCameraMinDist;
// RAVEN END

extern idCVar	g_showPlayerShadow;
extern idCVar	g_showPresentationPose;
extern idCVar	g_presentationClockCapture;
extern idCVar	g_dynamicLightShadows;
extern idCVar	g_flashlightBeam;

// projectile light shadow gate (SysCvar.cpp)
bool G_DynamicLightShadowsEnabled( void );
// gun flashlight shadow gate (SysCvar.cpp)
bool G_FlashlightShadowsEnabled( void );
// gib/corpse-dissolve shadow gate for the shadow-map caster path (SysCvar.cpp)
bool G_ShadowMapCorpseShadowsEnabled( void );

extern idCVar	g_skipPlayerShadowsMP;
extern idCVar	g_skipItemShadowsMP;

extern idCVar	g_simpleItems;
extern idCVar	g_showHud;
// RAVEN BEGIN
extern idCVar	g_crosshairColor;
// cnicholson: Custom Crosshair 
extern idCVar	g_crosshairCustom;
extern idCVar	g_crosshairCustomFile;
extern idCVar	g_crosshairCharInfoFar;
// bdube: hud popups
extern idCVar	g_showHudPopups;
// bdube: range
extern idCVar	g_showRange;
// bdube: debug hud
extern idCVar	g_showDebugHud;
// RAVEN END
extern idCVar	g_showProjectilePct;
// RAVEN BEGIN
// bdube: brass time
extern idCVar	g_brassTime;
// RAVEN END
extern idCVar	g_gun_x;
extern idCVar	g_gun_y;
extern idCVar	g_gun_z;
extern idCVar	cl_gun_x;
extern idCVar	cl_gun_y;
extern idCVar	cl_gun_z;
extern idCVar	g_weaponFovEffect;
extern idCVar	g_weaponMuzzleKick;
extern idCVar	g_viewKick;
extern idCVar	g_screenShake;
// RAVEN BEGIN
// bdube: cvar for messing with foreshortening
extern idCVar	g_gun_pitch;
extern idCVar	g_gun_yaw;
extern idCVar	g_gun_roll;
// abahr:
extern idCVar	g_gunViewStyle;
// jscott: for playbacks
extern idCVar	g_showPlayback;
extern idCVar	g_currentPlayback;
// RAVEN END
extern idCVar	g_viewNodalX;
extern idCVar	g_viewNodalZ;
extern idCVar	g_fov;
extern idCVar	g_testDeath;
extern idCVar	g_skipViewEffects;
extern idCVar   g_mpWeaponAngleScale;

extern idCVar	g_testParticle;
extern idCVar	g_testParticleName;
// RAVEN BEGIN
// bdube: more rigid body debug
extern idCVar	rb_showContacts;
// RAVEN END

extern idCVar	g_testPostProcess;
extern idCVar	g_autoExecAfterMapLoad;
extern idCVar	g_autoExecAfterMapLoadDelayMs;
extern idCVar	g_autoScreenshot;
extern idCVar	g_autoScreenshotDelayMs;
extern idCVar	g_autoScreenshotQuit;
extern idCVar	g_autoMachinegunImpact;
extern idCVar	g_autoMachinegunImpactDelayMs;
extern idCVar	g_autoMachinegunImpactDistance;
extern idCVar	g_autoMachinegunImpactEffect;

extern idCVar	g_testModelRotate;
extern idCVar	g_testModelAnimate;
extern idCVar	g_testModelBlend;

extern idCVar	g_forceModel;
extern idCVar	g_forceStroggModel;
extern idCVar	g_forceMarineModel;

// RAVEN BEGIN
// bdube: test scoreboard
extern idCVar	g_testScoreboard;
extern idCVar	g_testPlayer;
// RAVEN END
extern idCVar	g_exportMask;
extern idCVar	g_flushSave;

extern idCVar	aas_test;
extern idCVar	aas_showAreas;
extern idCVar	aas_showAreaBounds;
extern idCVar	aas_showPath;
extern idCVar	aas_showFlyPath;
extern idCVar	aas_showWallEdges;
extern idCVar	aas_showHideArea;
extern idCVar	aas_pullPlayer;
extern idCVar	aas_randomPullPlayer;
extern idCVar	aas_goalArea;
extern idCVar	aas_showPushIntoArea;
// RAVEN BEGIN
// rjohnson: added aas help
extern idCVar	aas_showProblemAreas;
// cdr: added rev reach
extern idCVar	aas_showRevReach;
// RAVEN END

extern idCVar	net_clientPredictGUI;

extern idCVar	si_voteFlags;
extern idCVar	g_votePercent;
extern idCVar	g_voteLimit;
extern idCVar	si_spectatorVote;
extern idCVar	si_timeouts;
extern idCVar	si_timeoutLength;
extern idCVar	si_spectatorLock;
extern idCVar	g_inactivity;
extern idCVar	g_pauseOnDisconnect;
extern idCVar	g_chatFloodMessages;
extern idCVar	g_chatFloodSeconds;
extern idCVar	g_chatFloodWait;
extern idCVar	g_adminLog;
extern idCVar	g_voteMuteMinutes;
extern idCVar	g_adminMaxBanMinutes;
extern idCVar	ui_identity;
extern idCVar	g_identity;
extern idCVar	g_reconnectRestore;
extern idCVar	g_ranking;
extern idCVar	g_intermissionAnnounce;
extern idCVar	ui_autoAction;
extern idCVar	si_autoAction;
extern idCVar	g_reservedNames;
extern idCVar	g_mapCycle;
// RAVEN BEGIN
// shouchard:  g_balanceTDM->g_balanceTeams so we can also use it for CTF
extern idCVar	si_autobalance;
// RAVEN END

// RITUAL BEGIN
// squirrel: Mode-agnostic buymenus
extern idCVar	si_isBuyingEnabled;
extern idCVar	si_dropWeaponsInBuyingModes;
extern idCVar	si_buyingRules;
extern idCVar	si_controlTime;
// RITUAL END

extern idCVar	si_timeLimit;
extern idCVar	si_fragLimit;
extern idModeCVar si_gameType;
extern idModeCVar si_map;
extern idModeCVar si_mapCycle;
extern idCVar	si_arenaCampaign;
extern idCVar	g_matchProfile;
extern idCVar	si_matchRules;
extern idCVar	si_managedMatch;
extern idCVar	g_refPassword;
extern idCVar	g_matchEvidence;
extern idCVar	g_matchSeriesRecoveryId;
extern idCVar	si_spectators;
extern idCVar	si_autoJoin;
extern idCVar	si_ownerAutoJoin;
extern idCVar	si_minPlayers;
extern idCVar	si_useReady;
extern idCVar	si_warmup;
extern idCVar	si_countDown;
// RAVEN BEGIN
// shouchard:  CTF
extern idCVar	si_captureLimit;
// shouchard:  Tourney
extern idCVar	si_tourneyLimit;
// RAVEN END

extern const char *si_gameTypeArgs[];

// openQ4 BEGIN
// match progression carried over from Quake Live
extern idCVar	si_scoreLimit;
extern idCVar	si_roundLimit;
extern idCVar	si_roundTimeLimit;
extern idCVar	si_roundWarmupDelay;
extern idCVar	si_roundEndDelay;
extern idCVar	si_mercyLimit;
extern idCVar	si_overtime;
extern idCVar	si_suddenDeathRespawnDelay;
extern idCVar	si_suddenDeathRespawnIncrease;
extern idCVar	si_suddenDeathRespawnMax;
extern idCVar	si_forfeit;
extern idCVar	si_warmupReadyPercentage;
extern idCVar	si_teamSizeMin;
extern idCVar	si_teamForcePresent;
extern idCVar	si_warmupWeapons;
extern idCVar	si_allowNoHumans;
extern idCVar	si_instagib;
extern idCVar	si_quadHog;
extern idCVar	si_vampiric;
extern idCVar	si_weaponsFrenzy;
extern idCVar	si_weaponArena;
extern idCVar	si_powerups;
extern idCVar	si_selfDamage;
extern idCVar	si_knockback;
extern idCVar	si_fallDamage;
extern idCVar	si_weaponRespawn;
extern idCVar	si_preset;
extern idCVar	si_modifiers;
extern idCVar	g_vampiricPercent;
extern idCVar	si_warmupScoring;
extern idCVar	si_autoShuffle;
extern idCVar	si_shuffleDelay;
extern idCVar	si_hordeWaves;
extern idCVar	si_hordeLives;
extern idCVar	si_hordeDifficulty;
extern idCVar	si_hordeStartWave;
extern idCVar	si_hordeAwakening;
extern idCVar	si_freezeThawTime;
extern idCVar	si_freezeThawRadius;
extern idCVar	si_freezeThawThroughSurface;
extern idCVar	si_freezeAutoThawTime;
extern idCVar	si_freezeWorldDeathDelay;
extern idCVar	si_obeliskHealth;
extern idCVar	si_obeliskRegen;
extern idCVar	si_obeliskRespawn;
extern idCVar	si_skullTimeout;
extern idCVar	si_domCaptureTime;
extern idCVar	si_domScoreRate;
extern idCVar	si_ruleset;
extern idCVar	si_classicGrapple;
extern idCVar	si_itemTimers;
extern idCVar	si_maxBrightskin;
extern idCVar	si_forcedModels;
extern idCVar	ui_weaponOrder;
extern idCVar	g_hitFeedback;
// openQ4 END

extern idCVar	g_gamelog;
extern idCVar	cl_showEntityInfo;
extern idCVar	g_forceUndying;
extern idCVar g_perfTest_weaponNoFX;
extern idCVar g_perfTest_hitscanShort;
extern idCVar g_perfTest_hitscanBBox;
extern idCVar g_perfTest_aiStationary;
extern idCVar g_perfTest_aiNoDodge;
extern idCVar g_perfTest_aiNoRagdoll;
extern idCVar g_perfTest_aiNoObstacleAvoid;
extern idCVar g_perfTest_aiUndying;
extern idCVar g_perfTest_aiNoVisTrace;
extern idCVar g_perfTest_noJointTransform;
extern idCVar g_precachePlayerModels;
extern idCVar g_perfTest_noPlayerFocus;
extern idCVar g_perfTest_noProjectiles;

extern idCVar g_clientProjectileCollision;

extern idCVar net_clientLagOMeter;
extern idCVar net_clientLagOMeterResolution;

extern idCVar net_warnStale;

extern idCVar ri_useViewerPass;
extern idCVar ri_privateViewers;
extern idCVar ri_numViewers;
extern idCVar ri_numPrivateViewers;
extern idCVar ri_name;

extern idCVar g_noTVChat;

extern idCVar pm_slidevelocity;
extern idCVar pm_powerslide;

extern idCVar g_playerLean;

extern idCVar net_clientPredictWeaponSwitch;

extern idCVar demo_autoTrack;
extern idCVar demo_autoTrackTeam;
extern idCVar net_mpPredictMode;
extern idCVar net_mpPredictMaxFrames;
extern idCVar net_mpPredictDebug;
extern idCVar net_mpRemoteExtrapolation;
extern idCVar net_mpLagCompensation;
extern idCVar net_mpLagCompMaxMS;
extern idCVar net_mpLagCompBiasMS;
extern idCVar net_mpLagCompSlackMS;
extern idCVar net_mpLagCompDebug;
extern idCVar net_mpPredictHitscan;
extern idCVar net_mpHitscanDebug;

extern idCVar bot_enable;
extern idCVar bot_minPlayers;
extern idCVar bot_skill;
extern idCVar bot_debug;
extern idCVar bot_debugNav;
extern idCVar bot_navCellSize;
extern idCVar bot_pause;
extern idCVar bot_grapple;
extern idCVar bot_characters;
extern idCVar bot_forceCharacter;
extern idCVar bot_skillVariance;
extern idCVar bot_chat;
extern idCVar bot_chatDelay;
extern idCVar bot_chatCPM;
extern idCVar bot_debugAim;
extern idCVar bot_profile;

#endif /* !__SYS_CVAR_H__ */
