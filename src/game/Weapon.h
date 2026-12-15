// RAVEN BEGIN
// bdube: note that this file is no longer merged with Doom3 updates
//
// MERGE_DATE 9/30/2004

#ifndef __GAME_WEAPON_H__
#define __GAME_WEAPON_H__

/*
===============================================================================

	Player Weapon
	
===============================================================================
*/

typedef enum {
	WP_READY,
	WP_OUTOFAMMO,
	WP_RELOAD,
	WP_HOLSTERED,
	WP_RISING,
	WP_LOWERING,
	WP_FLASHLIGHT,
} weaponStatus_t;

static const int MAX_WEAPONMODS	= 4;
static const int MAX_AMMOTYPES	= 16;

class idPlayer;
class idItem;
class idAnimatedEntity;
class idProjectile;
class rvWeapon;
struct crosshairSignals_t;

class rvViewWeapon : public idAnimatedEntity {
public:

	CLASS_PROTOTYPE( rvViewWeapon );

							rvViewWeapon( void );
	virtual					~rvViewWeapon( void );

	// Init
	void					Spawn						( void );

	// save games
	void					Save						( idSaveGame *savefile ) const;					// archives object for save game file
	void					Restore						( idRestoreGame *savefile );					// unarchives object from save game file


	// Weapon definition management
	void					Clear						( void );

	// GUIs
	void					PostGUIEvent				( const char* event );

	virtual void			SetModel					( const char *modelname, int mods = 0 );
	void					SetPowerUpSkin				( const char *name );
	void					UpdateSkin					( void );

	// State control/player interface
	void					Think						( void );

	// Visual presentation
	void					PresentWeapon				( bool showViewModel );
	virtual bool			AllowsPresentationInterpolation( void ) const;
	void					UpdatePresentationWeapon	( bool showViewModel );
	void					UpdatePresentationModel		( void );
	void					UpdatePresentationClientEntities( int presentationTime );

	// Networking
	virtual void			WriteToSnapshot				( idBitMsgDelta &msg ) const;
	virtual void			ReadFromSnapshot			( const idBitMsgDelta &msg );
	virtual bool			ClientReceiveEvent			( int event, int time, const idBitMsg &msg );
	virtual void			ClientPredictionThink		( void );
	virtual bool			ClientStale					( void );

	virtual void			ConvertLocalToWorldTransform( idVec3 &offset, idMat3 &axis );
	virtual void			UpdateModelTransform		( void );

	// Debugging
	virtual void			GetDebugInfo				( debugInfoProc_t proc, void* userData );


	void					SetSkin						( const char *skinname );
	void					SetSkin						( const idDeclSkin* skin );

	void					SetOverlayShader			( const idMaterial* material );

	virtual void			GetPosition					( idVec3& origin, idMat3& axis ) const;

private:

	idStrList				pendingGUIEvents;

	// effects
	const idDeclSkin *		saveSkin;
	const idDeclSkin *		invisSkin;
	const idDeclSkin *		saveWorldSkin;
	const idDeclSkin *		worldInvisSkin;
	const idDeclSkin *		saveHandsSkin;
	const idDeclSkin *		handsSkin;
		
	void					Event_CallFunction			( const char* function );
	
	friend		class rvWeapon;
	rvWeapon*	weapon;

	// openQ4 VR: the view model's arms drawn mirrored for a left-handed hold
	int						vrArmsDefHandle;
	void					FreeVRArmsDef				( void );
};

class rvWeapon : public idClass {
public:

	CLASS_PROTOTYPE( rvWeapon );

	rvWeapon( void );
	virtual ~rvWeapon( void );
	
	enum {
		WPLIGHT_MUZZLEFLASH,
		WPLIGHT_MUZZLEFLASH_WORLD,
		WPLIGHT_FLASHLIGHT,
		WPLIGHT_FLASHLIGHT_WORLD,
		WPLIGHT_GUI,
		WPLIGHT_MAX
	};

	enum {
		EVENT_RELOAD = idEntity::EVENT_MAXEVENTS,
		EVENT_ENDRELOAD,
		EVENT_CHANGESKIN,
		EVENT_MAXEVENTS
	};
	
	void				Init						( idPlayer* _owner, const idDeclEntityDef* def, int weaponIndex, bool isStrogg = false );

	// Virtual overrides
	void				Spawn						( void );
	virtual void		Think						( void );
	void				ShiftMatchTime				( int deltaMsec );
	virtual void		CleanupWeapon				( void ) {}
	virtual void		WriteToSnapshot				( idBitMsgDelta &msg ) const;
	virtual void		ReadFromSnapshot			( const idBitMsgDelta &msg );
	virtual bool		ClientReceiveEvent			( int event, int time, const idBitMsg &msg );
	virtual void		ClientStale					( void );
	virtual void		ClientUnstale				( void ) { }
	virtual void		Attack						( bool altFire, int num_attacks, float spread, float fuseOffset, float power );
	virtual void		GetDebugInfo				( debugInfoProc_t proc, void* userData );
	virtual void		SpectatorCycle				( void ) { }
	// openQ4: true for every weapon now.  A multiplayer client drops BUTTON_ATTACK for
	// the whole of a weapon change, so a weapon that still fires server-side during that
	// window spends ammo and spawns shots nobody rendered.  See idPlayer::FireWeapon.
	virtual bool		NoFireWhileSwitching		( void ) const { return true; }

	void				Save						( idSaveGame *savefile ) const;
	void				Restore						( idRestoreGame *savefile );
	virtual void		PreSave						( void );
	virtual void		PostSave					( void );


	// Visual presentation
	bool				BloodSplat					( float size );
	void				MuzzleFlash					( void );
	void				MuzzleRise					( idVec3 &origin, idMat3 &axis );
	float				GetMuzzleFlashLightParm		( int parm );
	void				SetMuzzleFlashLightParm		( int parm, float value );
	void				GetAngleOffsets				( int *average, float *scale, float *max );
	void				GetTimeOffsets				( float *time, float *scale );
	bool				GetGlobalJointTransform		( bool viewModel, const jointHandle_t jointHandle, idVec3 &origin, idMat3 &axis, const idVec3& offset = vec3_origin );

	// State control/player interface
	void				LowerWeapon					( void );
	void				RaiseWeapon					( void );
	void				Raise						( void );
	void				PutAway						( void );
	void				Hide						( void );
	void				Show						( void );
	void				HideWorldModel				( void );
	void				ShowWorldModel				( void );
	void				SetFlashlight				( bool on = true );
	void				Flashlight					( void );
	void				SetPushVelocity				( const idVec3 &pushVelocity );
	void				Reload						( void );
	void				OwnerDied					( void );
	void				BeginAttack					( void );
	void				EndAttack					( void );
	bool				IsReady						( void ) const;
	bool				IsReloading					( void ) const;
	bool				IsHolstered					( void ) const;
	// openQ4: server-side cooldown deadline so bots align single-shot fire with the weapon's real attack gate
	int					GetNextAttackTime			( void ) const { return nextAttackTime; }
	// openQ4: true when the weapon will actually accept an attack input this tic
	// (guards RL clip-thread reloads and NapalmGun post-fire State_Reload where status stays WP_READY)
	bool				CanFireNow					( void ) const {
		if ( !IsReady() ) {
			return false;
		}
		if ( ClipSize() > 0 && AmmoInClip() <= 0 ) {
			return false;
		}
		if ( stateThread.CurrentStateIs( "Reload" ) || stateThread.CurrentStateIs( "EmptyReload" ) ) {
			return false;
		}
		return true;
	}
	bool				ShowCrosshair				( void ) const;
	bool				CanDrop						( void ) const;
	bool				CanZoom						( void ) const;
	void				CancelReload				( void );
	void				SetStatus					( weaponStatus_t status );
	void				SetReadyState				( void );
	bool				AutoReload					( void );
	bool				SkipReload					( void );
	bool				IsHidden					( void ) const;
	void				EjectBrass					( void );

	// Network helpers
	void				NetReload					( void );
	void				NetEndReload				( void );
	void				NetCatchup					( void );
	// openQ4: a client weapon made for a new life raises from the game time the server's
	// weapon began its raise, so both reach ready, and fire, on the same frames
	void				SetNetRaiseStartTime		( int time );

	// Ammo
	static int			GetAmmoIndexForName			( const char *ammoname );
	static bool			IsAmmoTypeDeclared			( const char *ammoname );
	static const char*	GetAmmoNameForIndex			( int index );
	int					GetAmmoType					( void ) const;
	// openQ4: what the owner can carry for this weapon
	int					GetMaxAmmo					( void ) const { return maxAmmo; }
	int					AmmoAvailable				( void ) const;
	int					AmmoInClip					( void ) const;
	void				ResetAmmoClip				( void );
	int					ClipSize					( void ) const;
	int					LowAmmo						( void ) const;
	int					AmmoRequired				( void ) const;
	void				AddToClip					( int amount );
	void				UseAmmo						( int amount );
	void				SetClip						( int amount );
	int					TotalAmmoCount				( void ) const;

	// Attack
	bool				PerformAttack				( idVec3& muzzleOrigin, idMat3& muzzleAxis, float dmgPower );
	void				LaunchProjectiles			( idDict& dict, const idVec3& muzzleOrigin, const idMat3& muzzleAxis, int num_projectiles, float spread, float fuseOffset, float power );
	void				Hitscan						( const idDict& dict, const idVec3& muzzleOrigin, const idMat3& muzzleAxis, int num_hitscans, float spread, float power );
// openQ4 BEGIN
	// True on the frame a multiplayer client first predicts its own hit-scan shot.
	bool				PredictsOwnHitscan			( void ) const;
	// net_mpHitscanDebug: one line per shot, with the gap from the gun and aim this weapon
	// holds now when it belongs to the local player.
	void				LogHitscanDebug				( const char *kind, int hitscanDefIndex, const idVec3 &fxOrigin, const idVec3 &dir, int seed, const idEntity *hit ) const;
// openQ4 END
	void				AlertMonsters				( void );

	// Mods
	int					GetMods						( void ) const;

	// Zoom
	idUserInterface*	GetZoomGui					( void ) const;
	void				UpdateRetainedScope			( void );
	float				GetZoomTime					( void ) const;
	int					GetZoomFov					( void ) const;

	rvViewWeapon*		GetViewModel				( void ) const;
	idAnimatedEntity*	GetWorldModel				( void ) const;
	idPlayer*			GetOwner					( void ) const;
	const char *		GetIcon						( void ) const;
	renderLight_t&		GetLight					( int light );
	const idAngles&		GetViewModelAngles			( void ) const;
	const idVec3&		GetViewModelOffset			( void ) const;

	static void			CacheWeapon					( const char *weaponName );
	static void			SkipFromSnapshot			( const idBitMsgDelta &msg );
	static int			DecodeSnapshotAmmo			( const idBitMsgDelta &msg );
	void				ApplySnapshotAmmo			( int decodedAmmo );

	void				EnterCinematic				( void );
	void				ExitCinematic				( void );

protected:

	virtual void		OnLaunchProjectile			( idProjectile* proj );

	void				SetState					( const char *statename, int blendFrames );
	void				PostState					( const char *statename, int blendFrames );
	void				ExecuteState				( const char *statename );

	void				PlayAnim					( int channel, const char *animname, int blendFrames );
	void				PlayCycle					( int channel, const char *animname, int blendFrames );
	bool				AnimDone					( int channel, int blendFrames );
	bool				StartSound					( const char *soundName, const s_channelType channel, int soundShaderFlags, bool broadcast, int *length );
	void				StopSound					( const s_channelType channel, bool broadcast );
	rvClientEffect*		PlayEffect					( const char* effectName, jointHandle_t joint, bool loop = false, const idVec3& endOrigin = vec3_origin, bool broadcast = false );
	void				DisableViewEffectWeaponDepthHack	( rvClientEffect* effect );

	void				FindViewModelPositionStyle	( idVec3& viewOffset, idAngles& viewAngles ) const;
	void				CalculateViewModelTransform	( const idVec3 &playerOrigin, const idMat3 &playerAxis, idVec3 &origin, idMat3 &axis );
	void				ResetPresentationViewModelState( void );
	void				UpdatePresentationViewModelState( const idVec3 &playerOrigin, const idMat3 &playerAxis, const idVec3 &origin, const idMat3 &axis );
	void				GetPresentationViewModelTransform( idVec3 &origin, idMat3 &axis ) const;
	void				GetPresentationEye( idVec3 &origin, idMat3 &axis ) const;

public:

	void				ApplyPresentationViewModelTransform( void );
	void				RestoreAuthoritativeViewModelTransform( void );
	virtual void		UpdatePresentationEffects	( void );
	void				InitLights					( void );
	void				InitWorldModel				( void );
	void				InitViewModel				( void );
	void				InitDefs					( void );

	void				FreeLight					( int lightID );
	void				UpdateLight					( int lightID );

	void				UpdateMuzzleFlash			( void );
	void				UpdateFlashlight			( void );	

	void				UpdateGUI					( void );
	void				UpdateCrosshairGUI			( idUserInterface* gui ) const;
	// openQ4: what the animated crosshair reads from the weapon in hand on a
	// drawn frame.  A weapon with a charge, a spin or a lock adds it in the detail.
	void				GetCrosshairSignals			( crosshairSignals_t &signals ) const;
	virtual void		GetCrosshairDetail			( crosshairSignals_t &signals ) const { }
	int					GetFirstPersonShadowSuppressLightId( void ) const;
	// openQ4: whether this weapon's muzzle flashes cast shadows (g_dynamicLightShadows)
	bool				MuzzleFlashCastsShadows( void ) const;

	idMat3				ForeshortenAxis				( const idMat3& axis ) const;
	// openQ4 VR: the muzzle where this frame draws the view model at the
	// weapon hand. False outside hand aim or without a flash joint.
	bool				GetVRMuzzle					( idVec3 &origin ) const;
	// openQ4 VR: what this weapon's shot stops at: the hitscan mask, or the
	// projectile's clip mask. altAttack asks for the alternate attack.
	int					GetVRShotClipMask			( bool altAttack ) const;
	// openQ4 VR: keeps an effect leaving the drawn gun (a tracer, a beam) on
	// the near side of a wall the gun was pushed through (single player).
	void				ClearVREffectOrigin			( idVec3 &origin ) const;
	// openQ4 VR: how the view model holds its gun at true scale: the barrel's
	// direction and the point the right hand grips, in model space; with
	// leftHand, where the mirrored arms' hand grips it (GetVRArmsMirror).
	void				GetVRHold					( idVec3 &barrel, idVec3 &grip, bool leftHand = false ) const;
	// openQ4 VR: true when the weapon is held with both hands on a pistol grip
	// (such as the Blaster) rather than a rifle foregrip ahead of the hand.
	bool				IsVRPistolGrip				( void ) const;
	// openQ4 VR: the mirrored placement of the view model's arms for a
	// left-handed hold; false when the arms are drawn as modelled.
	bool				GetVRArmsMirror				( idVec3 &origin, idMat3 &axis, int &armSurfaces ) const;
	// openQ4 VR: this draw's view model joints with its arms meeting the
	// body the headset shows (vr_body); NULL to draw the model as it is.
	const idJointMat *	PoseVRArms					( const idJointMat *joints, int numJoints, const idVec3 &origin, const idMat3 &axis, int &hideSurfaces );
	bool				VROffHandBusy				( void ) const;
	// openQ4 VR: the free support hand's index fingertip as this frame drew
	// it (PoseVRArms), in its controller's frame (forward, left, up; units).
	// False while that hand is on the gun or was not drawn lately.
	bool				GetVRFingertip				( idVec3 &local ) const;

	// Script state management
	struct weaponStateFlags_s {
		bool		attack				:1;
		bool		reload				:1;
		bool		netReload			:1;
		bool		netEndReload		:1;
		bool		raiseWeapon			:1;
		bool		lowerWeapon			:1;
		bool		flashlight			:1;
		bool		zoom				:1;
	} wsfl;		
	
	// Generic flags
	struct weaponFlags_s {
		bool		attackAltHitscan	:1;
		bool		attackHitscan		:1;
		bool		hide				:1;
		bool		disabled			:1;
		bool		hasBloodSplat		:1;
		bool		silent_fire			:1;
		bool		zoomHideCrosshair	:1;
		bool		flashlightOn		:1;
		bool		hasWindupAnim		:1;
	} wfl;
	
	// joints from models
	jointHandle_t					barrelJointView;
	jointHandle_t					flashJointView;
	jointHandle_t					ejectJointView;
	jointHandle_t					guiLightJointView;
	jointHandle_t					flashlightJointView;

	jointHandle_t					flashJointWorld;
	jointHandle_t					ejectJointWorld;
	jointHandle_t					flashlightJointWorld;
	
	weaponStatus_t					status;
	int								lastAttack;

	// hiding weapon
	int								hideTime;
 	float							hideDistance;
 	int								hideStartTime;
	float							hideStart;
	float							hideEnd;
	float							hideOffset;

	// Attack
	idVec3							pushVelocity;
	int								kick_endtime;
	int								muzzle_kick_time;
	int								muzzle_kick_maxtime;
	idAngles						muzzle_kick_angles;
	idVec3							muzzle_kick_offset;
	idVec3							muzzleOrigin;
	idMat3							muzzleAxis;
	float							muzzleOffset;
	idEntityPtr<idEntity>			projectileEnt;
	idVec3							ejectOffset;

	int								fireRate;
	int								altFireRate;
	float							spread;
	int								nextAttackTime;

	// we maintain local copies of the projectile and brass dictionaries so they
	// do not have to be copied across the DLL boundary when entities are spawned
	idDict							attackAltDict;
	idDict							attackDict;
	idDict							brassDict;

	// Melee
	const idDeclEntityDef *			meleeDef;
	float							meleeDistance;

	// zoom
    int								zoomFov;				// variable zoom fov per weapon (-1 is no zoom)
	idStr						zoomGuiRequested; // transient backend selection; rebuilt after restore
	int								zoomGuiScopeIndex;		// transient scope slot cache (-2 unknown, -1 none, 0..2 stock scope)
	idUserInterface*				zoomGui;				// whether or not to overlay a zoom scope
	float							zoomTime;				// time it takes to zoom in

	// lights
	renderLight_t					lights[WPLIGHT_MAX];
	int								lightHandles[WPLIGHT_MAX];
	idVec3							guiLightOffset;	
	int								muzzleFlashEnd;
	int								muzzleFlashTime;
	idVec3							muzzleFlashViewOffset;
	bool							flashlightOn;
	idVec3							flashlightViewOffset;	

	// ammo management
	int								ammoType;
	int								ammoRequired;		// amount of ammo to use each shot.  0 means weapon doesn't need ammo.
	int								clipSize;			// 0 means no reload
	int								ammoClip;
	int								lowAmmo;			// if ammo in clip hits this threshold, snd_
	int								maxAmmo;		

 	// multiplayer
 	int								clipPredictTime;
	// openQ4: game time the next raise starts from, -1 for now (SetNetRaiseStartTime)
	int								netRaiseStartTime;

	// these are the player render view parms, which include bobbing
	idVec3							playerViewOrigin;
	idMat3							playerViewAxis;
	int								presentationViewModelTime;
	bool							presentationViewModelCanInterpolate;
	idVec3							presentationPrevPlayerViewOrigin;
	idMat3							presentationPrevPlayerViewAxis;
	idVec3							presentationCurPlayerViewOrigin;
	idMat3							presentationCurPlayerViewAxis;
	idVec3							presentationPrevViewModelOrigin;
	idMat3							presentationPrevViewModelAxis;
	idVec3							presentationCurViewModelOrigin;
	idMat3							presentationCurViewModelAxis;
	idVec3							presentationRestoreViewModelOrigin;
	idMat3							presentationRestoreViewModelAxis;
	idVec3							presentationFlashlightBackoff;	// Think's wall back-off, carried by draw frames


	// View Model
	idVec3							viewModelOrigin;
	idMat3							viewModelAxis;
	idAngles						viewModelAngles;
	idVec3							viewModelOffset;

	// weighting for viewmodel offsets 
	int								weaponAngleOffsetAverages;
	float							weaponAngleOffsetScale;
	float							weaponAngleOffsetMax;
	float							weaponOffsetTime;
	float							weaponOffsetScale;

	// General
	idStr							icon;
	bool							isStrogg;
	
	bool							forceGUIReload;

public:

	idDict							spawnArgs;

protected:

	idEntityPtr<rvViewWeapon>		viewModel;
	idAnimator*						viewAnimator;
	idEntityPtr<idAnimatedEntity>	worldModel;
	idAnimator*						worldAnimator;
	const idDeclEntityDef*			weaponDef;
	idScriptObject*					scriptObject;
	idPlayer *						owner;
	int								weaponIndex;
	int								mods;

	float							viewModelForeshorten;

	// openQ4 VR: the hold GetVRHold measured from the current view model
	mutable bool					vrHoldKnown;
	mutable bool					vrPistolGrip;
	mutable idVec3					vrHoldBarrel;
	mutable idVec3					vrHoldGrip;
	// openQ4 VR: the muzzle in the hold, where the mirrored left hand grips,
	// and whether the arms can be mirrored (GetVRArmsMirror)
	mutable idVec3					vrHoldMuzzle;
	mutable idVec3					vrHoldGripLeft;
	mutable bool					vrArmsMirrorable;
	// openQ4 VR: the view model's own arms, measured with the hold (VRBody.h):
	// the support hand's and the weapon hand's, the weapon hand's wrist in the
	// hold, and the surfaces the arms are drawn by
	mutable bool					vrArmsValid;
	mutable vrViewArm_t				vrArms[ 2 ];
	mutable idVec3					vrHoldWristOrigin;
	mutable idMat3					vrHoldWristAxis;
	mutable int						vrArmSurfaces;
	idJointMat *					vrArmJoints;		// this draw's posed joints
	int								vrArmJointCount;
	float							vrOffHandFree;		// 0 on the gun as animated, 1 with its controller
	int								vrOffHandTime;
	// openQ4 VR: the support hand's last two index joints, measured with the
	// hold, and where the free hand's fingertip was drawn (GetVRFingertip)
	mutable jointHandle_t			vrFingerJoints[ 2 ];
	idVec3							vrFingertipLocal;
	int								vrFingertipTime;	// Sys_Milliseconds of that draw, 0 none

	rvStateThread					stateThread;
	int								animDoneTime[ANIM_NumAnimChannels];

private:

	stateResult_t			State_Raise				( const stateParms_t& parms );
	stateResult_t			State_Lower				( const stateParms_t& parms );
	stateResult_t			State_ExitCinematic		( const stateParms_t& parms );
	stateResult_t			State_NetCatchup		( const stateParms_t& parms );

	stateResult_t			Frame_EjectBrass		( const stateParms_t& parms );	

	// store weapon index information for death messages
	int						methodOfDeath;

	// multiplayer hitscans
	int						hitscanAttackDef;

	CLASS_STATES_PROTOTYPE ( rvWeapon );
};

ID_INLINE rvViewWeapon* rvWeapon::GetViewModel ( void ) const {
	return viewModel.GetEntity();
}

ID_INLINE idAnimatedEntity* rvWeapon::GetWorldModel ( void ) const {
	return worldModel;
}

ID_INLINE idPlayer* rvWeapon::GetOwner ( void ) const {
	return owner;
}

ID_INLINE const char* rvWeapon::GetIcon ( void ) const {
	return icon;
}

ID_INLINE renderLight_t& rvWeapon::GetLight ( int light ) {
	assert ( light < WPLIGHT_MAX );
	return lights[light];	
}

ID_INLINE const idAngles& rvWeapon::GetViewModelAngles( void ) const {
	return viewModelAngles;
}

ID_INLINE const idVec3& rvWeapon::GetViewModelOffset ( void ) const {
	return viewModelOffset;
}

ID_INLINE int rvWeapon::GetZoomFov ( void ) const {
	return zoomFov;
}

ID_INLINE idUserInterface* rvWeapon::GetZoomGui ( void ) const {
	return zoomGui;
}

ID_INLINE float rvWeapon::GetZoomTime ( void ) const {
	return zoomTime;
}

ID_INLINE int rvWeapon::GetMods ( void ) const {
	return mods;
}

ID_INLINE void rvWeapon::PreSave ( void ) {
}

ID_INLINE void rvWeapon::PostSave ( void ) {
}


#endif /* !__GAME_WEAPON_H__ */

// RAVEN END
