// RAVEN BEGIN
// bdube: note that this file is no longer merged with Doom3 updates
//
// MERGE_DATE 09/30/2004

#include "../idlib/precompiled.h"
#pragma hdrstop

#include "Game_local.h"

#include "Weapon.h"
#include "Projectile.h"
#include "ai/AI.h"
#include "ai/AI_Manager.h"
#include "client/ClientEffect.h"
#include "gamesys/RetainedScope.h"
//#include "../renderer/tr_local.h"

static bool OpenQ4_TurboWeaponReloadsDisabled( void ) {
	return OpenQ4_TurboModeActive();
}

/*
================
OpenQ4_FindPreMultiplayerWeaponDict

idGameLocal::FindEntityDef silently redirects every lookup from "X" to "X_mp"
while a multiplayer game is running, and every stock weapon_*_mp def zeroes the
four muzzle_kick_* keys.  rvWeapon::MuzzleRise is identical in both game trees,
so that redirect is the whole reason a weapon shoves the view model back in
single player and sits perfectly still in multiplayer.  Walk back across it to
reach the def the redirect replaced.

Deliberately not gameLocal.FindEntityDef(): that is the call applying the
redirect, and it would hand back the multiplayer def again.
================
*/
static const idDict *OpenQ4_FindPreMultiplayerWeaponDict( const idDeclEntityDef *weaponDef ) {
	static const char	mpSuffix[] = "_mp";
	const int			mpSuffixLength = sizeof( mpSuffix ) - 1;

	if ( !gameLocal.isMultiplayer || weaponDef == NULL ) {
		return NULL;
	}

	idStr name = weaponDef->GetName();
	if ( name.Length() <= mpSuffixLength || idStr::Icmp( name.c_str() + name.Length() - mpSuffixLength, mpSuffix ) != 0 ) {
		return NULL;
	}
	name.CapLength( name.Length() - mpSuffixLength );

	const idDeclEntityDef *baseDef = static_cast<const idDeclEntityDef *>( declManager->FindType( DECL_ENTITYDEF, name.c_str(), false ) );
	return baseDef ? &baseDef->dict : NULL;
}

int rvWeapon::GetFirstPersonShadowSuppressLightId( void ) const {
	if ( owner == NULL ) {
		return 0;
	}

	const bool flashlightHandleActive =
		lightHandles[WPLIGHT_FLASHLIGHT] != -1 ||
		lightHandles[WPLIGHT_FLASHLIGHT_WORLD] != -1;
	const bool flashlightCastsShadow =
		!lights[WPLIGHT_FLASHLIGHT].noShadows ||
		!lights[WPLIGHT_FLASHLIGHT_WORLD].noShadows;
	const bool flashlightActive = flashlightHandleActive && flashlightCastsShadow;
	const int lightIndex = flashlightActive ? WPLIGHT_FLASHLIGHT : WPLIGHT_MUZZLEFLASH;
	return ( lightIndex + 1 ) * 100 + owner->entityNumber;
}

/*
================
rvWeapon::MuzzleFlashCastsShadows

openQ4: muzzle flashes follow g_dynamicLightShadows, as projectile lights do;
retail made them shadowless for stencil-volume cost.  The firer's body, head
and world weapon suppress their shadows in the muzzle-flash light id, which
the view, world and classic flashes all carry, so the gun cannot shadow its
own flash.  A shadow-casting flashlight takes that suppression slot, and the
flashes then stay shadowless rather than throw the player's own silhouette.
================
*/
bool rvWeapon::MuzzleFlashCastsShadows( void ) const {
	if ( owner == NULL || !G_DynamicLightShadowsEnabled() ) {
		return false;
	}
	return GetFirstPersonShadowSuppressLightId() == ( WPLIGHT_MUZZLEFLASH + 1 ) * 100 + owner->entityNumber;
}

/***********************************************************************

  rvViewWeapon  
	
***********************************************************************/

// class def
CLASS_DECLARATION( idAnimatedEntity, rvViewWeapon )
	EVENT( EV_CallFunction,		rvViewWeapon::Event_CallFunction )
END_CLASS

/***********************************************************************

	init

***********************************************************************/

/*
================
rvViewWeapon::rvViewWeapon()
================
*/
rvViewWeapon::rvViewWeapon() {
	modelDefHandle		= -1;
	vrArmsDefHandle		= -1;
	weapon				= NULL;
		
	Clear();

	fl.networkSync = true;	
}

/*
================
rvViewWeapon::~rvViewWeapon()
================
*/
rvViewWeapon::~rvViewWeapon() {
	Clear();
}

/*
================
rvViewWeapon::Spawn
================
*/
void rvViewWeapon::Spawn( void ) {
	GetPhysics()->SetContents( 0 );
	GetPhysics()->SetClipMask( 0 );
	GetPhysics()->SetClipModel( NULL, 1.0f );
}

/*
================
rvViewWeapon::Save
================
*/
void rvViewWeapon::Save( idSaveGame *savefile ) const {
	int i;
	savefile->WriteInt ( pendingGUIEvents.Num() );
	for ( i = 0; i < pendingGUIEvents.Num(); i ++ ) {
		savefile->WriteString ( pendingGUIEvents[i] );
	}

	// TOSAVE: const idDeclSkin *		saveSkin;
	// TOSAVE: const idDeclSkin *		invisSkin;
	// TOSAVE: const idDeclSkin *		saveWorldSkin;
	// TOSAVE: const idDeclSkin *		worldInvisSkin;
	// TOSAVE: const idDeclSkin *		saveHandsSkin;
	// TOSAVE: const idDeclSkin *		handsSkin;

	// TOSAVE: friend		rvWeapon;
	// TOSAVE: rvWeapon*	weapon;
}

/*
================
rvViewWeapon::Restore
================
*/
void rvViewWeapon::Restore( idRestoreGame *savefile ) {
	int i;
	int num;
	savefile->ReadInt ( num );
	// openQ4: bounded by the bytes left, each event being at least its length,
	// not by a fixed cap. Saves from every build hold however many events the
	// weapon queued, and before UpdateGUI dropped them a weapon without a view
	// GUI queued one per shot or switch, so real saves carry hundreds (#192).
	const int remaining = savefile->RemainingBytes();
	if ( num < 0 || ( remaining >= 0 && num > remaining / (int)sizeof( int ) ) ) {
		savefile->Error( "rvViewWeapon::Restore: invalid pending GUI event count %d", num );
	}
	pendingGUIEvents.SetNum ( num );
	for ( i = 0; i < num; i ++ ) {
		savefile->ReadString ( pendingGUIEvents[i] );
	}
}

/*
===============
rvViewWeapon::ClientPredictionThink
===============
*/
void rvViewWeapon::ClientPredictionThink( void ) {
	UpdateAnimation();	
}

/***********************************************************************

	Weapon definition management

***********************************************************************/

/*
================
rvViewWeapon::Clear
================
*/
void rvViewWeapon::Clear( void ) {
	DeconstructScriptObject();
	scriptObject.Free();

	StopAllEffects( );

	// TTimo - the weapon doesn't get a proper Event_DisableWeapon sometimes, so the sound sticks
	// typically, client side instance join in tourney mode just wipes all ents
	StopSound( SND_CHANNEL_ANY, false );

	memset( &renderEntity, 0, sizeof( renderEntity ) );
	renderEntity.entityNum	= entityNumber;

	renderEntity.noShadow		= true;
	renderEntity.noSelfShadow	= true;
	renderEntity.customSkin		= NULL;

	// set default shader parms
	renderEntity.shaderParms[ SHADERPARM_RED ]	= 1.0f;
	renderEntity.shaderParms[ SHADERPARM_GREEN ]= 1.0f;
	renderEntity.shaderParms[ SHADERPARM_BLUE ]	= 1.0f;
	renderEntity.shaderParms[3] = 1.0f;
	renderEntity.shaderParms[ SHADERPARM_TIMEOFFSET ] = 0.0f;
	renderEntity.shaderParms[5] = 0.0f;
	renderEntity.shaderParms[6] = 0.0f;
	renderEntity.shaderParms[7] = 0.0f;

	memset( &refSound, 0, sizeof( refSound_t ) );
	refSound.referenceSoundHandle = -1;
	
 	// setting diversity to 0 results in no random sound.  -1 indicates random.
 	refSound.diversity = -1.0f;
	
	if ( weapon && weapon->GetOwner ( ) ) {
		// don't spatialize the weapon sounds
		refSound.listenerId = weapon->GetOwner( )->GetListenerId();
	}

 	animator.ClearAllAnims( gameLocal.time, 0 );

	FreeModelDef();
	FreeVRArmsDef();
}

/*
================
rvViewWeapon::FreeVRArmsDef
================
*/
void rvViewWeapon::FreeVRArmsDef( void ) {
	if ( vrArmsDefHandle != -1 ) {
		if ( gameRenderWorld != NULL ) {
			gameRenderWorld->FreeEntityDef( vrArmsDefHandle );
		}
		vrArmsDefHandle = -1;
	}
}

/*
=====================
rvViewWeapon::GetDebugInfo
=====================
*/
void rvViewWeapon::GetDebugInfo( debugInfoProc_t proc, void* userData ) {
	// Base class first
	idAnimatedEntity::GetDebugInfo( proc, userData );
	weapon->GetDebugInfo( proc, userData );
}

/***********************************************************************

	GUIs

***********************************************************************/

/*
================
rvViewWeapon::PostGUIEvent
================
*/
void rvViewWeapon::PostGUIEvent( const char* event ) {
	pendingGUIEvents.Append ( event );
}

/***********************************************************************

	Model and muzzleflash

***********************************************************************/

/*
================
rvViewWeapon::SetPowerUpSkin
================
*/
void rvViewWeapon::SetPowerUpSkin( const char *name ) {
/* FIXME
	saveSkin = renderEntity.customSkin;
	renderEntity.customSkin = invisSkin;
	if ( worldModel.GetEntity() ) {
		saveWorldSkin = worldModel.GetEntity()->GetSkin();
		worldModel.GetEntity()->SetSkin( worldInvisSkin );
	}
*/
}

/*
================
rvViewWeapon::UpdateSkin
================
*/
void rvViewWeapon::UpdateSkin( void ) {
/* FIXME
	renderEntity.customSkin = saveSkin;
	if ( worldModel.GetEntity() ) {
		worldModel.GetEntity()->SetSkin( saveWorldSkin );
	}
*/
}
	
/*
================
rvViewWeapon::SetModel
================
*/
void rvViewWeapon::SetModel( const char *modelname, int mods ) {
	assert( modelname );

	if ( modelDefHandle >= 0 ) {
		gameRenderWorld->RemoveDecals( modelDefHandle );
	}

	renderEntity.hModel = animator.SetModel( modelname );
	if ( renderEntity.hModel ) {
		renderEntity.customSkin = animator.ModelDef()->GetDefaultSkin();
		animator.GetJoints( &renderEntity.numJoints, &renderEntity.joints );
	} else {
		renderEntity.customSkin = NULL;
		renderEntity.callback = NULL;
		renderEntity.numJoints = 0;
		renderEntity.joints = NULL;
	}

	// hide the model until an animation is played
	Hide();
}

/***********************************************************************

	State control/player interface

***********************************************************************/

/*
================
rvViewWeapon::Think
================
*/
void rvViewWeapon::Think( void ) {
	// do nothing because the present is called from the player through PresentWeapon
}

/*
=====================
rvViewWeapon::ConvertLocalToWorldTransform
=====================
*/
void rvViewWeapon::ConvertLocalToWorldTransform( idVec3 &offset, idMat3 &axis ) {
	if( !weapon ) {
		idAnimatedEntity::ConvertLocalToWorldTransform( offset, axis );
		return;
	}

	offset = GetPhysics()->GetOrigin() + offset * weapon->ForeshortenAxis( GetPhysics()->GetAxis() );
	axis *= GetPhysics()->GetAxis();
}

/*
================
rvViewWeapon::UpdateModelTransform
================
*/
void rvViewWeapon::UpdateModelTransform( void ) {
	idVec3 origin;
	idMat3 axis;

	if( !weapon ) {
		idAnimatedEntity::UpdateModelTransform();
		return;
	}

	if ( GetPhysicsToVisualTransform( origin, axis ) ) {
		renderEntity.axis = axis * weapon->ForeshortenAxis( GetPhysics()->GetAxis() );
		renderEntity.origin = GetPhysics()->GetOrigin() + origin * renderEntity.axis;
	} else {
		renderEntity.axis = weapon->ForeshortenAxis( GetPhysics()->GetAxis() );
		renderEntity.origin = GetPhysics()->GetOrigin();
	}
}

/*
================
rvViewWeapon::PresentWeapon
================
*/
void rvViewWeapon::PresentWeapon( bool showViewModel ) {
	// Dont do anything with the weapon while its stale
	if ( fl.networkStale ) {
		FreeVRArmsDef();
		return;
	}

// RAVEN BEGIN
// rjohnson: cinematics should never be done from the player's perspective, so don't think the weapon ( and their sounds! )
	if ( gameLocal.inCinematic ) {
		FreeVRArmsDef();
		return;
	}
// RAVEN END

	// only show the surface in player view
	renderEntity.allowSurfaceInViewID = weapon->GetOwner()->entityNumber + 1;

	// crunch the depth range so it never pokes into walls this breaks the machine gun gui
	// openQ4 VR: a gun in the hand is where the hand is, behind what the hand is behind
	renderEntity.weaponDepthHackInViewID = weapon->GetOwner()->IsVRHandAiming() ? 0 : weapon->GetOwner()->entityNumber + 1;

	weapon->Think();

	// present the model
	if ( showViewModel && !(weapon->wsfl.zoom && weapon->GetZoomGui() ) ) {
		Present();
	} else {
		FreeModelDef();
		FreeVRArmsDef();
	}

	UpdateSound();
}

/*
================
rvViewWeapon::AllowsPresentationInterpolation

The view model is re-anchored by UpdatePresentationWeapon(), which knows about
the camera-local pose, foreshortening and the bound client entities.  Keep the
generic world-entity pass off it so the two never fight over the same handle.
================
*/
bool rvViewWeapon::AllowsPresentationInterpolation( void ) const {
	return false;
}

/*
================
rvViewWeapon::UpdatePresentationWeapon

Resubmit the viewmodel from the interpolated camera pose without running
weapon scripts, animation state, physics, or networking a second time.
================
*/
void rvViewWeapon::UpdatePresentationWeapon( bool showViewModel ) {
	if ( fl.networkStale || gameLocal.inCinematic || weapon == NULL || GetPhysics() == NULL ) {
		FreeVRArmsDef();
		return;
	}

	idPlayer *owner = weapon->GetOwner();
	if ( owner == NULL ) {
		FreeVRArmsDef();
		return;
	}

	renderEntity.allowSurfaceInViewID = owner->entityNumber + 1;
	renderEntity.weaponDepthHackInViewID = owner->IsVRHandAiming() ? 0 : owner->entityNumber + 1;

	const idVec3 authoritativeOrigin = GetPhysics()->GetOrigin();
	const idMat3 authoritativeAxis = GetPhysics()->GetAxis();
	weapon->ApplyPresentationViewModelTransform();

	if ( showViewModel && !( weapon->wsfl.zoom && weapon->GetZoomGui() ) ) {
		UpdatePresentationModel();
	} else {
		FreeModelDef();
		FreeVRArmsDef();
	}

	weapon->RestoreAuthoritativeViewModelTransform();
	GetPhysics()->SetOrigin( authoritativeOrigin );
	GetPhysics()->SetAxis( authoritativeAxis );
}

/*
================
rvViewWeapon::UpdatePresentationModel
================
*/
void rvViewWeapon::UpdatePresentationModel( void ) {
	if ( weapon == NULL || !renderEntity.hModel || IsHidden() ) {
		FreeVRArmsDef();
		return;
	}

	renderEntity_t presentationRenderEntity = renderEntity;
	const int presentationTime = gameLocal.GetPresentationAnimationTimeMsec();
	idAnimator *presentationAnimator = GetAnimator();
	bool hasPresentationJoints = false;
	if ( presentationAnimator != NULL && presentationTime >= 0 && presentationTime != gameLocal.time ) {
		presentationAnimator->CreateFrame( gameLocal.time, false );
		idJointMat *presentationJoints = NULL;
		hasPresentationJoints = presentationAnimator->CreatePresentationFrame( presentationTime, &presentationJoints );
		if ( hasPresentationJoints ) {
			presentationRenderEntity.callback = NULL;
			presentationRenderEntity.numJoints = presentationAnimator->NumJoints();
			presentationRenderEntity.joints = presentationJoints;
			presentationAnimator->GetPresentationBounds( presentationRenderEntity.hModel, presentationJoints, presentationRenderEntity.bounds );
		}
	}
	idVec3 origin;
	idMat3 axis;
	if ( GetPhysicsToVisualTransform( origin, axis ) ) {
		presentationRenderEntity.axis = axis * weapon->ForeshortenAxis( GetPhysics()->GetAxis() );
		presentationRenderEntity.origin = GetPhysics()->GetOrigin() + origin * presentationRenderEntity.axis;
	} else {
		presentationRenderEntity.axis = weapon->ForeshortenAxis( GetPhysics()->GetAxis() );
		presentationRenderEntity.origin = GetPhysics()->GetOrigin();
	}

	// openQ4 VR: the arms meet the body the headset shows (vr_body). Held in
	// the left hand, the arms are drawn by an entity of their own, the mirror
	// image of the right-handed hold across the gun's barrel plane, so the
	// right hand on the grip becomes a left one, with or without the body; the
	// gun itself stays as modelled, its writing readable.
	renderEntity_t mirroredArms;
	bool drawMirroredArms = false;
	idVec3 armsOrigin = presentationRenderEntity.origin;
	idMat3 armsAxis = presentationRenderEntity.axis;
	int armSurfaces = 0;
	const bool mirrored = presentationAnimator != NULL && weapon->GetVRArmsMirror( armsOrigin, armsAxis, armSurfaces );
	const bool bodyArms = presentationAnimator != NULL && weapon->GetOwner() != NULL && weapon->GetOwner()->VRBodyHasArms();
	if ( mirrored || bodyArms ) {
		int armJointCount = presentationRenderEntity.numJoints;
		idJointMat *armJoints = hasPresentationJoints ? presentationRenderEntity.joints : NULL;
		if ( armJoints == NULL ) {
			presentationAnimator->CreateFrame( gameLocal.time, false );
			presentationAnimator->GetJoints( &armJointCount, &armJoints );
		}
		const idJointMat *posed = NULL;
		if ( bodyArms ) {
			int hideSurfaces = 0;
			posed = weapon->PoseVRArms( armJoints, armJointCount, armsOrigin, armsAxis, hideSurfaces );
			presentationRenderEntity.suppressSurfaceMask |= hideSurfaces;
		}
		if ( mirrored && armJoints != NULL ) {
			const idJointMat *armsPose = posed != NULL ? posed : armJoints;
			mirroredArms = presentationRenderEntity;
			mirroredArms.origin = armsOrigin;
			mirroredArms.axis = armsAxis;
			mirroredArms.callback = NULL;
			mirroredArms.numJoints = armJointCount;
			mirroredArms.joints = const_cast<idJointMat *>( armsPose );
			mirroredArms.suppressSurfaceMask = presentationRenderEntity.suppressSurfaceMask | ~armSurfaces;
			mirroredArms.gui[ 0 ] = mirroredArms.gui[ 1 ] = mirroredArms.gui[ 2 ] = NULL;
			mirroredArms.hModel->BoundsFromJoints( armsPose, mirroredArms.bounds );
			presentationRenderEntity.suppressSurfaceMask |= armSurfaces;
			drawMirroredArms = true;
		} else if ( posed != NULL ) {
			presentationRenderEntity.callback = NULL;
			presentationRenderEntity.numJoints = armJointCount;
			presentationRenderEntity.joints = const_cast<idJointMat *>( posed );
			presentationRenderEntity.hModel->BoundsFromJoints( posed, presentationRenderEntity.bounds );
		}
	}
	if ( drawMirroredArms ) {
		if ( vrArmsDefHandle == -1 ) {
			vrArmsDefHandle = gameRenderWorld->AddEntityDef( &mirroredArms );
		} else {
			gameRenderWorld->UpdateEntityDef( vrArmsDefHandle, &mirroredArms );
		}
	} else {
		FreeVRArmsDef();
	}

	presentationPoseHeld = true;
	if ( modelDefHandle == -1 ) {
		modelDefHandle = gameRenderWorld->AddEntityDef( &presentationRenderEntity );
	} else {
		gameRenderWorld->UpdateEntityDef( modelDefHandle, &presentationRenderEntity );
	}

	UpdatePresentationClientEntities( presentationTime );
	weapon->UpdatePresentationEffects();
	presentationPoseHeld = false;
	if ( hasPresentationJoints ) {
		presentationAnimator->ClearPresentationFrame();
	}
}

/*
================
rvViewWeapon::UpdatePresentationClientEntities

Muzzle flashes, beams and attached models are client entities bound to view
model joints, and rvViewWeapon::ConvertLocalToWorldTransform resolves those
joints through this entity's physics pose.  The caller is holding the
interpolated pose, so re-anchoring them here is what keeps them fixed to the
muzzle; without it they sit on the last 60 Hz pose while the view model is
drawn interpolated, and visibly unstick whenever the view is turning.
================
*/
void rvViewWeapon::UpdatePresentationClientEntities( int presentationTime ) {
	rvClientEntity *cent;
	rvClientEntity *next;

	for ( cent = clientEntities.Next(); cent != NULL; cent = next ) {
		next = cent->bindNode.Next();
		cent->UpdatePresentationTransform( presentationTime );
	}
}

/*
================
rvViewWeapon::WriteToSnapshot
================
*/
void rvViewWeapon::WriteToSnapshot( idBitMsgDelta &msg ) const {
}

/*
================
rvViewWeapon::ReadFromSnapshot
================
*/
void rvViewWeapon::ReadFromSnapshot( const idBitMsgDelta &msg ) {
}

/*
================
rvViewWeapon::ClientStale
================
*/
bool rvViewWeapon::ClientStale ( void ) {
	StopSound( SND_CHANNEL_ANY, false );
	
	if ( weapon ) {
		weapon->ClientStale( );
	}
	
	idEntity::ClientStale( );

	return false;
}

/*
================
rvViewWeapon::ClientReceiveEvent
================
*/
bool rvViewWeapon::ClientReceiveEvent( int event, int time, const idBitMsg &msg ) {
	if ( idEntity::ClientReceiveEvent( event, time, msg ) ) {
		return true;
	}
	if ( weapon ) {
		return weapon->ClientReceiveEvent ( event, time, msg );
	}
	return false;
}

/***********************************************************************

	Script events

***********************************************************************/

/*
=====================
rvViewWeapon::Event_CallFunction
=====================
*/
void rvViewWeapon::Event_CallFunction( const char *funcname ) {
	if ( weapon ) {
		stateParms_t parms = {0};
		if ( weapon->ProcessState ( funcname, parms ) == SRESULT_ERROR ) {
			gameLocal.Error ( "Unknown function '%s' on entity '%s'", funcname, GetName() );
		}
	}
}

/*
================
rvViewWeapon::SetSkin
================
*/
void rvViewWeapon::SetSkin( const char *skinname ) {
 	const idDeclSkin *skinDecl;
 
 	if ( !skinname || !skinname[ 0 ] ) {
 		skinDecl = NULL;
 	} else {
 		skinDecl = declManager->FindSkin( skinname );
 	}
 
 	renderEntity.customSkin = skinDecl;
	UpdateVisuals();

	// Set the skin on the world model as well
	if ( weapon->GetWorldModel() ) {
 		weapon->GetWorldModel()->SetSkin( skinDecl );
	}
}

void rvViewWeapon::SetSkin( const idDeclSkin* skin ) {
	renderEntity.customSkin = skin;
	UpdateVisuals();

	if( weapon && weapon->GetWorldModel() ) {
		weapon->GetWorldModel()->SetSkin( skin );
	}
}

/*
================
rvViewWeapon::GetPosition
================
*/
void rvViewWeapon::GetPosition( idVec3& origin, idMat3& axis ) const {
	origin = GetPhysics()->GetOrigin();
	axis = GetPhysics()->GetAxis();
}

void rvViewWeapon::SetOverlayShader( const idMaterial* material ) {
	renderEntity.overlayShader = material;
}

/***********************************************************************

  rvWeapon  
	
***********************************************************************/

CLASS_DECLARATION( idClass, rvWeapon )
END_CLASS

/*
================
rvWeapon::rvWeapon
================
*/
rvWeapon::rvWeapon ( void ) {
	viewModel	= NULL;
	zoomGui = NULL;
	worldModel	= NULL;
	weaponDef	= NULL;
	owner			= NULL;

	memset ( lights, 0, sizeof(lights) );
	memset ( lightHandles, -1, sizeof(lightHandles) );
	flashlightOn = false;

#ifdef _XENON
	aimAssistFOV = 10.0f;
#endif	

	memset ( &animDoneTime, 0, sizeof(animDoneTime) );
	memset ( &wsfl, 0, sizeof(wsfl) );
	memset ( &wfl, 0, sizeof(wfl) );
	netRaiseStartTime = -1;

	hitscanAttackDef = -1;
	
	forceGUIReload = false;
	vrHoldKnown = false;
	vrPistolGrip = false;
	vrArmsMirrorable = false;
	vrArmsValid = false;
	vrArmSurfaces = 0;
	vrArmJoints = NULL;
	vrArmJointCount = 0;
	vrOffHandFree = 0.0f;
	vrOffHandTime = 0;
	vrFingerJoints[ 0 ] = vrFingerJoints[ 1 ] = INVALID_JOINT;
	vrFingertipLocal.Zero();
	vrFingertipTime = 0;
	ResetPresentationViewModelState();
}

/*
================
rvWeapon::~rvWeapon
================
*/
rvWeapon::~rvWeapon( void ) {
	// Detach render entities that may reference vrArmJoints before freeing the joint buffer
	if ( viewModel ) {
		viewModel->FreeVRArmsDef();
		viewModel->FreeModelDef();
	}
	if ( vrArmJoints != NULL ) {
		Mem_Free16( vrArmJoints );
		vrArmJoints = NULL;
	}
	if ( zoomGui && zoomGui->IsUniqued() ) uiManager->DeAlloc( zoomGui );
	int i;
	
	// Free all current light defs
	for ( i = 0; i < WPLIGHT_MAX; i ++ ) {
		FreeLight ( i );
	}
		
	// Disassociate with the view model
	if ( viewModel ) {
		if ( gameLocal.IsMultiplayerMode() ) {
			StopSound( SND_CHANNEL_ANY, false );
		}
		viewModel->weapon = NULL;
	}
}

/*
================
rvWeapon::Init
================
*/
void rvWeapon::Init( idPlayer* _owner, const idDeclEntityDef* def, int _weaponIndex, bool _isStrogg ) {
	int i;
	
	viewModel		= _owner->GetWeaponViewModel( );
	worldModel		= _owner->GetWeaponWorldModel( );
	weaponDef		= def; 
	owner			= _owner;
	scriptObject	= &viewModel->scriptObject;
	weaponIndex 	= _weaponIndex;
	mods			= owner->inventory.weaponMods[ weaponIndex ];
	isStrogg		= _isStrogg;
	
	spawnArgs = weaponDef->dict;

#ifdef _XENON
	aimAssistFOV = spawnArgs.GetFloat( "aimAssistFOV", "10.0f" );
#endif	

	// Apply the mod dictionaries
	for ( i = 0; i < MAX_WEAPONMODS; i ++ ) {		
		const idDict* modDict;
		if ( !(mods & (1<<i) ) ) {
			continue;
		}

		const char* mod;
		if ( !spawnArgs.GetString ( va("def_mod%d", i+1), "", &mod ) || !*mod ) { 
			continue;
		}
		
		modDict = gameLocal.FindEntityDefDict ( mod, false );
		if ( !modDict ) {
			continue;
		}
		
		spawnArgs.Copy ( *modDict );
   	}

	// openQ4: multiplayer weapons that fire straight from the ammo pool stay
	// that way. The weapon mods a buying mode sells were made for single
	// player's clips (the nailgun's rate-of-fire mod brings a 100-nail one);
	// their clip would only add a reload to a weapon that has none.
	if ( mods && gameLocal.isMultiplayer && weaponDef->dict.GetInt( "clipSize" ) == 0 ) {
		spawnArgs.SetInt( "clipSize", 0 );
	}

   	// Associate the weapon with the view model
	viewModel->weapon = this;
}

/*
================
rvWeapon::FindViewModelPositionStyle
================
*/
void rvWeapon::FindViewModelPositionStyle( idVec3& viewOffset, idAngles& viewAngles ) const {
	int viewStyle = g_gunViewStyle.GetInteger();
	const char* styleDefName = spawnArgs.GetString( va("def_viewStyle%d", viewStyle) );
	const idDict* styleDef = gameLocal.FindEntityDefDict( styleDefName, false );
	if( !styleDef ) {
		styleDefName = spawnArgs.GetString( "def_viewStyle" );
		styleDef = gameLocal.FindEntityDefDict( styleDefName, false );
	}
	if ( !styleDef ) {
		viewAngles.Zero();
		viewOffset.Zero();
		return;
	}
	
	viewAngles = styleDef->GetAngles( "viewangles" );
	viewOffset = styleDef->GetVector( "viewoffset" );
}

/*
================
rvWeapon::Spawn
================
*/
void rvWeapon::Spawn ( void ) {
	
	memset ( &wsfl, 0, sizeof(wsfl) );
	memset ( &wfl, 0, sizeof(wfl) );

// RAVEN BEGIN
// nrausch:
#if defined(_XENON)
	aimAssistFOV = spawnArgs.GetFloat( "aimAssistFOV", "10.0f" );
#endif
// RAVEN END

	// Initialize variables
	projectileEnt	= NULL;
	kick_endtime	= 0;
	hideStart		= 0.0f;
	hideEnd			= 0.0f;
	hideOffset		= 0.0f;
	status			= WP_HOLSTERED;
	lastAttack		= 0;
 	clipPredictTime	= 0;

	muzzleAxis.Identity();
	muzzleOrigin.Zero();
	pushVelocity.Zero();
	playerViewAxis.Identity();
	playerViewOrigin.Zero();
	viewModelAxis.Identity();
	viewModelOrigin.Zero();
	ResetPresentationViewModelState();

	// View
	viewModelForeshorten = spawnArgs.GetFloat ( "foreshorten", "1" );

	FindViewModelPositionStyle( viewModelOffset, viewModelAngles );

	// Offsets
	weaponAngleOffsetAverages	= spawnArgs.GetInt( "weaponAngleOffsetAverages", "10" );
	weaponAngleOffsetScale		= spawnArgs.GetFloat( "weaponAngleOffsetScale", "0.25" );
	weaponAngleOffsetMax		= spawnArgs.GetFloat( "weaponAngleOffsetMax", "10" );
	weaponOffsetTime			= spawnArgs.GetFloat( "weaponOffsetTime", "400" );
	weaponOffsetScale			= spawnArgs.GetFloat( "weaponOffsetScale", "0.005" );

	fireRate	= SEC2MS ( spawnArgs.GetFloat ( "fireRate" ) );
	altFireRate	= SEC2MS ( spawnArgs.GetFloat ( "altFireRate" ) );
	if( altFireRate == 0 ) {
		altFireRate = fireRate;
	}
	spread		= (gameLocal.IsMultiplayer()&&spawnArgs.FindKey("spread_mp"))?spawnArgs.GetFloat ( "spread_mp" ):spawnArgs.GetFloat ( "spread" );
	nextAttackTime = 0;

	// Zoom
	zoomFov = spawnArgs.GetInt( "zoomFov", "-1" );
	zoomGui  = uiManager->FindGui ( spawnArgs.GetString ( "gui_zoom", "" ), true, true );
	zoomGuiRequested.Clear();
	OpenQ4_UpdateScopeGui( zoomGui, zoomGuiRequested, spawnArgs );
	zoomTime = spawnArgs.GetFloat ( "zoomTime", ".15" );
	wfl.zoomHideCrosshair = spawnArgs.GetBool ( "zoomHideCrosshair", "1" );

	// Attack related values
	muzzle_kick_time	= SEC2MS( spawnArgs.GetFloat( "muzzle_kick_time" ) );
	muzzle_kick_maxtime	= SEC2MS( spawnArgs.GetFloat( "muzzle_kick_maxtime" ) );
	muzzle_kick_angles	= spawnArgs.GetAngles( "muzzle_kick_angles" );
	muzzle_kick_offset	= spawnArgs.GetVector( "muzzle_kick_offset" );

	// openQ4: the stock multiplayer defs zero the kick above, so the multiplayer
	// view model never moves when it fires.  Take each weapon's own single player
	// values back off the def the "_mp" redirect replaced.  This is presentation
	// only - MuzzleRise feeds the view model transform, and no stock weapon sets
	// launchFromBarrel, so neither aim nor muzzle origin can follow it.  Whether the
	// kick is shown at all is g_weaponMuzzleKick's call, made in MuzzleRise.
	const bool defHasMuzzleKick = muzzle_kick_maxtime > 0 && ( muzzle_kick_angles != ang_zero || muzzle_kick_offset != vec3_origin );
	if ( !defHasMuzzleKick ) {
		const idDict *singlePlayerDict = OpenQ4_FindPreMultiplayerWeaponDict( weaponDef );
		if ( singlePlayerDict ) {
			muzzle_kick_time	= SEC2MS( singlePlayerDict->GetFloat( "muzzle_kick_time" ) );
			muzzle_kick_maxtime	= SEC2MS( singlePlayerDict->GetFloat( "muzzle_kick_maxtime" ) );
			muzzle_kick_angles	= singlePlayerDict->GetAngles( "muzzle_kick_angles" );
			muzzle_kick_offset	= singlePlayerDict->GetVector( "muzzle_kick_offset" );
		}
	}

	// General weapon properties
	wfl.silent_fire		= spawnArgs.GetBool( "silent_fire" );
	wfl.hasWindupAnim   = spawnArgs.GetBool( "has_windup", "0" );
	icon				= spawnArgs.GetString( "mtr_icon" );
 	hideTime			= SEC2MS( weaponDef->dict.GetFloat( "hide_time", "0.3" ) );
 	hideDistance		= weaponDef->dict.GetFloat( "hide_distance", "-15" );
 	hideStartTime		= gameLocal.time - hideTime;
 	muzzleOffset		= weaponDef->dict.GetFloat ( "muzzleOffset", "14" );

	// Ammo
	clipSize			= spawnArgs.GetInt( "clipSize" );
	ammoRequired		= spawnArgs.GetInt( "ammoRequired" );
	lowAmmo				= spawnArgs.GetInt( "lowAmmo" );
	ammoType			= GetAmmoIndexForName( spawnArgs.GetString( "ammoType" ) );
	maxAmmo				= owner->inventory.MaxAmmoForAmmoClass ( owner, GetAmmoNameForIndex ( ammoType ) );
	
	if ( ( ammoType < 0 ) || ( ammoType >= MAX_AMMO ) ) {
		gameLocal.Warning( "Unknown ammotype for class '%s'", this->GetClassname ( ) );
	}

	// If the weapon has a clip, then fill it up
 	ammoClip = owner->inventory.clip[weaponIndex];
 	if ( ( ammoClip < 0 ) || ( ammoClip > clipSize ) ) {
 		// first time using this weapon so have it fully loaded to start
 		ammoClip = clipSize;
 		int ammoAvail = owner->inventory.HasAmmo( ammoType, ammoRequired );
 		if ( ammoClip > ammoAvail ) {
 			ammoClip = ammoAvail;
		}
	}
	
	// Complex initializations Initialize 
	InitDefs( );
	InitWorldModel( );
	InitViewModel( );
	
	// Requires the view model so must be done after it
	InitLights( );

	viewModel->PostGUIEvent( "weapon_init" );
	viewModel->PostGUIEvent( "weapon_ammo" );
	if ( ammoClip == 0 && AmmoAvailable() == 0 ) {
		viewModel->PostGUIEvent( "weapon_noammo" );
	}

	stateThread.SetName( va("%s_%s_%s", owner->GetName(), viewModel->GetName ( ), spawnArgs.GetString("classname") ) );
	stateThread.SetOwner( this );
	
	forceGUIReload = true;
}

/*
================
rvWeapon::InitViewModel
================
*/
void rvWeapon::InitViewModel( void ) {
	const char*			guiName;
	const char*			temp;
	int					i;
	const idKeyValue*	kv;

	// Reset view model to clean state
	viewModel->Clear ( );
	// Make sure the sound handle is initted
	viewModel->refSound.referenceSoundHandle = -1;
	
	// Intialize the weapon guis
	if ( spawnArgs.GetString ( "gui", "", &guiName ) ) {
		int g = 0;
		do {
			viewModel->GetRenderEntity()->gui[g++] = uiManager->FindGui ( guiName, true, false, true );
			guiName = spawnArgs.GetString ( va("gui%d", g + 1 ) );
		} while ( g < MAX_RENDERENTITY_GUI && *guiName && viewModel->GetRenderEntity()->gui[g-1] );
	}

	// Set the view models spawn args
	viewModel->spawnArgs = weaponDef->dict;

	// Set the model for the view model
	if ( isStrogg ) {		
		temp = spawnArgs.GetString ( "model_view_strogg", spawnArgs.GetString ( "model_view" ) );
	} else {
		temp = spawnArgs.GetString ( "model_view" );
	}	
	viewModel->SetModel( temp, mods );

	// Hide surfaces
	for ( kv = spawnArgs.MatchPrefix ( "hidesurface", NULL );
		  kv;
		  kv = spawnArgs.MatchPrefix ( "hidesurface", kv ) ) {
		viewModel->ProcessEvent ( &EV_HideSurface, kv->GetValue() );	
	}

	// Show and Hide the mods
	for ( i = 0; i < MAX_WEAPONMODS; i ++ )	{	
		const idDict* modDict = gameLocal.FindEntityDefDict ( spawnArgs.GetString ( va("def_mod%d", i+1) ), false );
		if ( !modDict ) {
			continue;
		}
			
		// Hide any show surfaces for mods that arent on
		if ( !(mods & (1<<i)) ) {						
			for ( kv = modDict->MatchPrefix ( "mod_showsurface", NULL );
				  kv;
				  kv = modDict->MatchPrefix ( "mod_showsurface", kv ) ) {
				viewModel->ProcessEvent ( &EV_HideSurface, kv->GetValue() ); // NOTE: HIDING them because we don't have this mod yet
			}
		} else {
			for ( kv = modDict->MatchPrefix ( "mod_hidesurface", NULL );
				  kv;
				  kv = modDict->MatchPrefix ( "mod_hidesurface", kv ) ) {
				viewModel->ProcessEvent ( &EV_HideSurface, kv->GetValue() );	
			}
		}
	}

	// find some joints in the model for locating effects
	viewAnimator		= viewModel->GetAnimator ( );
	barrelJointView		= viewAnimator->GetJointHandle( spawnArgs.GetString ( "joint_view_barrel", "barrel" ) );
	flashJointView		= viewAnimator->GetJointHandle( spawnArgs.GetString ( "joint_view_flash", "flash" ) );
	ejectJointView		= viewAnimator->GetJointHandle( spawnArgs.GetString ( "joint_view_eject", "eject" ) );
	guiLightJointView	= viewAnimator->GetJointHandle( spawnArgs.GetString ( "joint_view_guiLight", "guiLight" ) );
	flashlightJointView = viewAnimator->GetJointHandle( spawnArgs.GetString ( "joint_view_flashlight", "flashlight" ) );

	// openQ4 VR: a new view model holds its gun its own way
	vrHoldKnown = false;
	vrPistolGrip = false;
	vrArmsMirrorable = false;

	// Eject offset
	spawnArgs.GetVector ( "ejectOffset", "0 0 0", ejectOffset );

	// Setup a skin for the view model
	if ( spawnArgs.GetString ( "skin", "", &temp ) ) {
		viewModel->GetRenderEntity()->customSkin = declManager->FindSkin ( temp );
	}
	
 	// make sure we have the correct skin
 	viewModel->UpdateSkin();
}

/*
================
rvWeapon::InitLights
================
*/
void rvWeapon::InitLights ( void ) {
	const char*		shader;
	idVec4			color;
	renderLight_t*	light;
	
	memset ( lights, 0, sizeof(lights) );
	memset ( lightHandles, -1, sizeof(lightHandles) );
		
	// setup gui light
	light = &lights[WPLIGHT_GUI];
	shader = spawnArgs.GetString( "mtr_guiLightShader", "" );
	if ( shader && *shader && viewModel->GetRenderEntity()->gui[0] ) {
		light->shader = declManager->FindMaterial( shader, false );
		light->lightRadius[0] = light->lightRadius[1] = light->lightRadius[2] = spawnArgs.GetFloat("glightRadius", "3" );
		color = viewModel->GetRenderEntity()->gui[0]->GetLightColor ( );
		light->shaderParms[ SHADERPARM_RED ]	 = color[0] * color[3];
		light->shaderParms[ SHADERPARM_GREEN ] = color[1] * color[3];
		light->shaderParms[ SHADERPARM_BLUE ]	 = color[2] * color[3];
		light->shaderParms[ SHADERPARM_ALPHA ] = 1.0f;
		light->pointLight = true;
// RAVEN BEGIN
// dluetscher: added detail levels to render lights
		light->detailLevel = DEFAULT_LIGHT_DETAIL_LEVEL;
// dluetscher: changed lights to no shadow for performance reasons
		light->noShadows = true;
// RAVEN END
		light->lightId = ( WPLIGHT_GUI + 1 ) * 100 + owner->entityNumber;
		light->allowLightInViewID = owner->entityNumber+1;
		spawnArgs.GetVector ( "glightOffset", "0 0 0", guiLightOffset );
	}

	// Muzzle flash
	light = &lights[WPLIGHT_MUZZLEFLASH];
	shader = spawnArgs.GetString( "mtr_flashShader", "muzzleflash" );
	if ( shader && *shader ) {
		light->shader = declManager->FindMaterial( shader, false );
		spawnArgs.GetVec4( "flashColor", "0 0 0 0", color );
		light->shaderParms[ SHADERPARM_RED ]		= color[0];
		light->shaderParms[ SHADERPARM_GREEN ]		= color[1];
		light->shaderParms[ SHADERPARM_BLUE ]		= color[2];
		light->shaderParms[ SHADERPARM_TIMESCALE ]	= 1.0f;
		light->lightRadius[0] = light->lightRadius[1] = light->lightRadius[2] = (float)spawnArgs.GetInt( "flashRadius" );
// RAVEN BEGIN
// dluetscher: added detail levels to render lights
		light->detailLevel = DEFAULT_LIGHT_DETAIL_LEVEL;
// dluetscher: changed lights to no shadow for performance reasons
		light->noShadows = true;
// RAVEN END
		light->pointLight = spawnArgs.GetBool( "flashPointLight", "1" );
		if ( !light->pointLight ) {
			light->target = spawnArgs.GetVector ( "flashTarget" );
			light->up	  = spawnArgs.GetVector ( "flashUp" );
			light->right  = spawnArgs.GetVector ( "flashRight" );
			light->end    = light->target;
			rvNormalizeProjectedRenderLight( *light, owner ? owner->GetName() : weaponDef->GetName(), "weapon-muzzle-flash" );
		}
		light->lightId = ( WPLIGHT_MUZZLEFLASH + 1 ) * 100 + owner->entityNumber;
		light->allowLightInViewID = owner->entityNumber+1;
		muzzleFlashTime	= SEC2MS( spawnArgs.GetFloat( "flashTime", "0.25" ) );
		muzzleFlashEnd = 0;
		spawnArgs.GetVector ( "flashViewOffset", "0 0 0", muzzleFlashViewOffset );	
	}

	// the world muzzle flash is the same, just positioned differently
	lights[WPLIGHT_MUZZLEFLASH_WORLD] = lights[WPLIGHT_MUZZLEFLASH];
	light = &lights[WPLIGHT_MUZZLEFLASH_WORLD];
	light->suppressLightInViewID = owner->entityNumber+1;
	light->allowLightInViewID = 0;
	// openQ4: the view flash's id, in which the firer's body and gun suppress
	// their shadows, so a shadow-casting world flash is never blocked by them
	light->lightId = ( WPLIGHT_MUZZLEFLASH + 1 ) * 100 + owner->entityNumber;

	// flashlight	
	light = &lights[WPLIGHT_FLASHLIGHT];
	shader = spawnArgs.GetString( "mtr_flashlightShader", "lights/muzzleflash" );
	if ( shader && *shader ) {
		light->shader	  = declManager->FindMaterial( shader, false );
		spawnArgs.GetVec4( "flashlightColor", "0 0 0 0", color );
		light->shaderParms[ SHADERPARM_RED ]			= color[0];
		light->shaderParms[ SHADERPARM_GREEN ]			= color[1];
		light->shaderParms[ SHADERPARM_BLUE ]			= color[2];
		light->shaderParms[ SHADERPARM_TIMESCALE ]		= 1.0f;
		light->lightRadius[0] = light->lightRadius[1] = light->lightRadius[2] =
			(float)spawnArgs.GetInt( "flashlightRadius" );
// RAVEN BEGIN
// dluetscher: added detail levels to render lights
		light->detailLevel = DEFAULT_LIGHT_DETAIL_LEVEL;
// dluetscher: changed lights to no shadow for performance reasons
// openQ4: the flashlight casts on every preset that draws shadows
		light->noShadows = !G_FlashlightShadowsEnabled();
// RAVEN END
		light->pointLight = spawnArgs.GetBool( "flashlightPointLight", "1" );
		if ( !light->pointLight ) {
			light->target	= spawnArgs.GetVector( "flashlightTarget" );
			light->up		= spawnArgs.GetVector( "flashlightUp" );
			light->right	= spawnArgs.GetVector( "flashlightRight" );
			light->end		= light->target;
			rvNormalizeProjectedRenderLight( *light, owner ? owner->GetName() : weaponDef->GetName(), "weapon-flashlight" );
		}
		
		light->allowLightInViewID = owner->entityNumber+1;
		light->lightId = ( WPLIGHT_FLASHLIGHT + 1 ) * 100 + owner->entityNumber;
		spawnArgs.GetVector ( "flashlightViewOffset", "0 0 0", flashlightViewOffset );	
	}

	// the world muzzle flashlight is the same, just positioned differently
	lights[WPLIGHT_FLASHLIGHT_WORLD] = lights[WPLIGHT_FLASHLIGHT];
	light = &lights[WPLIGHT_FLASHLIGHT_WORLD];
	light->suppressLightInViewID = owner->entityNumber+1;
	light->allowLightInViewID = 0;
	light->lightId = ( WPLIGHT_FLASHLIGHT_WORLD + 1 ) * 100 + owner->entityNumber;
}

/*
================
rvWeapon::InitDefs
================
*/
void rvWeapon::InitDefs( void ) {
	const char*				name;
	const idDeclEntityDef*	def;
	const char*				spawnclass;
	idTypeInfo*				cls;
	
	// get the projectile
	attackDict.Clear();

	// Projectile
	if ( spawnArgs.GetString( "def_projectile", "", &name ) && *name ) {
		def = gameLocal.FindEntityDef( name, false );
		if ( !def ) {
			gameLocal.Warning( "Unknown projectile '%s' for weapon '%s'", name, weaponDef->GetName() );
		} else {
			spawnclass = def->dict.GetString( "spawnclass" );
			cls		   = idClass::GetClass( spawnclass );
			if ( !cls || !cls->IsType( idProjectile::GetClassType() ) ) {
				gameLocal.Warning( "Invalid spawnclass '%s' for projectile '%s' (used by weapon '%s')", spawnclass, name, weaponDef->GetName ( ) );
			} else {
				attackDict = def->dict;
			}
		}
	} else if ( spawnArgs.GetString( "def_hitscan", "", &name ) && *name ) {
		def = gameLocal.FindEntityDef( name, false );
		if ( !def ) {
			gameLocal.Warning( "Unknown hitscan '%s' for weapon '%s'", name, weaponDef->GetName ( ) );
		} else {
			attackDict = def->dict;
			hitscanAttackDef = def->Index();
		}
		wfl.attackHitscan = true;
	} 

	// Alternate projectile
	attackAltDict.Clear ();
	if ( spawnArgs.GetString( "def_altprojectile", "", &name ) && *name ) {
		def = gameLocal.FindEntityDef( name, false );
		if ( !def ) {
			gameLocal.Warning( "Unknown alt projectile '%s' for weapon '%s'", name, weaponDef->GetName() );
		} else {
			spawnclass = def->dict.GetString( "spawnclass" );
			cls = idClass::GetClass( spawnclass );
			if ( !cls || !cls->IsType( idProjectile::GetClassType() ) ) {
				gameLocal.Warning( "Invalid spawnclass '%s' for alt projectile '%s' (used by weapon '%s')", spawnclass, name, weaponDef->GetName ( ) );
			} else {
				attackAltDict = def->dict;
			}
		}
	} else if ( spawnArgs.GetString( "def_althitscan", "", &name ) && *name ) {
		def = gameLocal.FindEntityDef( name, false );
		if ( !def ) {
			gameLocal.Warning( "Unknown hitscan '%s' for weapon '%s'", name, weaponDef->GetName ( ) );
		} else {
			attackAltDict = def->dict;
			if ( hitscanAttackDef < 0 ) {
				// openQ4: rvWeapon::Hitscan transmits this index for both fire modes and
				// the client resolves its impact effects from it, so a weapon whose only
				// hitscan is the alt one has to leave a valid index here - it used to
				// stay -1 and put DeclByIndex( -1 ) on the receiving end.
				hitscanAttackDef = def->Index();
			}
		}
		wfl.attackAltHitscan = true;
	}

	// get the melee damage def
	meleeDistance = spawnArgs.GetFloat( "melee_distance" );
	if ( spawnArgs.GetString( "def_melee", "", &name ) && *name ) {
		meleeDef = gameLocal.FindEntityDef( name, false );
		if ( !meleeDef ) {
			gameLocal.Error( "Unknown melee '%s' for weapon '%s'", name, weaponDef->GetName() );
		}
	} else {
		meleeDef = NULL;
	}

	// get the brass def
	brassDict.Clear();
	if ( spawnArgs.GetString( "def_ejectBrass", "", &name ) && *name ) {
		def = gameLocal.FindEntityDef( name, false );
		if ( !def ) {
			gameLocal.Warning( "Unknown brass def '%s' for weapon '%s'", name, weaponDef->GetName() );
		} else {
			brassDict = def->dict;
			// force any brass to spawn as client moveable
			brassDict.Set( "spawnclass", "rvClientMoveable" );
		}
	}
}

/*
================
rvWeapon::CalculateViewModelTransform
================
*/
void rvWeapon::CalculateViewModelTransform( const idVec3 &playerOrigin, const idMat3 &playerAxis, idVec3 &origin, idMat3 &axis ) {
	owner->CalculateViewWeaponPos( origin, axis, &playerOrigin, &playerAxis );

	// hide offset is for dropping the gun when approaching a GUI or NPC
	if ( gameLocal.time - hideStartTime < hideTime ) {
		float frac = static_cast<float>( gameLocal.time - hideStartTime ) / static_cast<float>( hideTime );
		if ( hideStart < hideEnd ) {
			frac = 1.0f - frac;
			frac = 1.0f - frac * frac;
		} else {
			frac = frac * frac;
		}
		hideOffset = hideStart + ( hideEnd - hideStart ) * frac;
	} else {
		hideOffset = hideEnd;
	}
	origin += hideOffset * axis[ 2 ];

	MuzzleRise( origin, axis );
}

/*
================
rvWeapon::ResetPresentationViewModelState
================
*/
void rvWeapon::ResetPresentationViewModelState( void ) {
	presentationViewModelTime = -1;
	presentationViewModelCanInterpolate = false;
	presentationPrevPlayerViewOrigin.Zero();
	presentationPrevPlayerViewAxis.Identity();
	presentationCurPlayerViewOrigin.Zero();
	presentationCurPlayerViewAxis.Identity();
	presentationPrevViewModelOrigin.Zero();
	presentationPrevViewModelAxis.Identity();
	presentationCurViewModelOrigin.Zero();
	presentationCurViewModelAxis.Identity();
	presentationRestoreViewModelOrigin.Zero();
	presentationRestoreViewModelAxis.Identity();
	presentationFlashlightBackoff.Zero();
}

/*
================
rvWeapon::UpdatePresentationViewModelState

Capture the complete authoritative pose, including bob, landing, hide, and
kick offsets.  The draw path interpolates these cached endpoints and never
reruns weapon logic.
================
*/
void rvWeapon::UpdatePresentationViewModelState( const idVec3 &playerOrigin, const idMat3 &playerAxis, const idVec3 &origin, const idMat3 &axis ) {
	if ( presentationViewModelTime < 0 ) {
		presentationViewModelTime = gameLocal.time;
		presentationViewModelCanInterpolate = false;
		presentationPrevPlayerViewOrigin = playerOrigin;
		presentationPrevPlayerViewAxis = playerAxis;
		presentationCurPlayerViewOrigin = playerOrigin;
		presentationCurPlayerViewAxis = playerAxis;
		presentationPrevViewModelOrigin = origin;
		presentationPrevViewModelAxis = axis;
		presentationCurViewModelOrigin = origin;
		presentationCurViewModelAxis = axis;
		return;
	}

	if ( presentationViewModelTime == gameLocal.time ) {
		const idVec3 originDelta = origin - presentationCurViewModelOrigin;
		idAngles angleDelta = axis.ToAngles() - presentationCurViewModelAxis.ToAngles();
		angleDelta.Normalize180();
		const bool continuousPose =
			originDelta.LengthSqr() <= Square( 24.0f ) &&
			angleDelta.Length() <= 70.0f;
		presentationCurPlayerViewOrigin = playerOrigin;
		presentationCurPlayerViewAxis = playerAxis;
		presentationCurViewModelOrigin = origin;
		presentationCurViewModelAxis = axis;
		if ( owner == NULL || !owner->CanInterpolatePresentationView() || !continuousPose ) {
			presentationViewModelCanInterpolate = false;
			presentationPrevPlayerViewOrigin = presentationCurPlayerViewOrigin;
			presentationPrevPlayerViewAxis = presentationCurPlayerViewAxis;
			presentationPrevViewModelOrigin = presentationCurViewModelOrigin;
			presentationPrevViewModelAxis = presentationCurViewModelAxis;
		}
		return;
	}

	const int deltaTime = gameLocal.time - presentationViewModelTime;
	const int maxSequentialDelta = static_cast<int>( idMath::Ceil( common->GetUserCmdMsecFloat() ) );
	const bool sequentialFrame = deltaTime > 0 && deltaTime <= maxSequentialDelta;
	const idVec3 originDelta = origin - presentationCurViewModelOrigin;
	idAngles angleDelta = axis.ToAngles() - presentationCurViewModelAxis.ToAngles();
	angleDelta.Normalize180();
	const bool continuousPose =
		originDelta.LengthSqr() <= Square( 24.0f ) &&
		angleDelta.Length() <= 70.0f;

	presentationPrevPlayerViewOrigin = presentationCurPlayerViewOrigin;
	presentationPrevPlayerViewAxis = presentationCurPlayerViewAxis;
	presentationPrevViewModelOrigin = presentationCurViewModelOrigin;
	presentationPrevViewModelAxis = presentationCurViewModelAxis;
	presentationCurPlayerViewOrigin = playerOrigin;
	presentationCurPlayerViewAxis = playerAxis;
	presentationCurViewModelOrigin = origin;
	presentationCurViewModelAxis = axis;
	presentationViewModelTime = gameLocal.time;
	presentationViewModelCanInterpolate =
		gameLocal.GetMHz() == common->GetUserCmdHz() &&
		sequentialFrame &&
		owner != NULL &&
		owner->CanInterpolatePresentationView() &&
		continuousPose;

	if ( !presentationViewModelCanInterpolate ) {
		presentationPrevPlayerViewOrigin = presentationCurPlayerViewOrigin;
		presentationPrevPlayerViewAxis = presentationCurPlayerViewAxis;
		presentationPrevViewModelOrigin = presentationCurViewModelOrigin;
		presentationPrevViewModelAxis = presentationCurViewModelAxis;
	}
}

/*
================
rvWeapon::GetPresentationViewModelTransform
================
*/
void rvWeapon::GetPresentationViewModelTransform( idVec3 &origin, idMat3 &axis ) const {
	if ( presentationViewModelTime < 0 || !presentationViewModelCanInterpolate || owner == NULL ) {
		origin = viewModelOrigin;
		axis = viewModelAxis;
		// late look turns the drawn eye past this tick's; keep the gun in front of it
		if ( owner != NULL ) {
			owner->ApplyPresentationLookToEyeAttachment( playerViewOrigin, playerViewAxis, origin, axis );
		}
		return;
	}

	const float fraction = owner->GetPresentationViewBlendFraction();
	idVec3 playerOrigin;
	idMat3 playerAxis;
	owner->GetPresentationViewPos( playerOrigin, playerAxis );

	const idVec3 prevLocalOrigin =
		( presentationPrevViewModelOrigin - presentationPrevPlayerViewOrigin ) *
		presentationPrevPlayerViewAxis.Transpose();
	const idMat3 prevLocalAxis =
		presentationPrevViewModelAxis * presentationPrevPlayerViewAxis.Transpose();
	const idVec3 curLocalOrigin =
		( presentationCurViewModelOrigin - presentationCurPlayerViewOrigin ) *
		presentationCurPlayerViewAxis.Transpose();
	const idMat3 curLocalAxis =
		presentationCurViewModelAxis * presentationCurPlayerViewAxis.Transpose();

	idVec3 localOrigin;
	localOrigin.Lerp( prevLocalOrigin, curLocalOrigin, fraction );
	const idMat3 localAxis = gameLocal.InterpolatePresentationAxis( prevLocalAxis, curLocalAxis, fraction );
	origin = playerOrigin + localOrigin * playerAxis;
	axis = localAxis * playerAxis;
}

/*
================
rvWeapon::ApplyPresentationViewModelTransform
================
*/
void rvWeapon::ApplyPresentationViewModelTransform( void ) {
	if ( owner == NULL || viewModel == NULL ) {
		return;
	}

	idVec3 presentationWeaponOrigin;
	idMat3 presentationWeaponAxis;
	// openQ4 VR: drawn at the weapon hand from this frame's tracked pose
	if ( !owner->GetVRWeaponTransform( presentationWeaponOrigin, presentationWeaponAxis, true ) ) {
		GetPresentationViewModelTransform( presentationWeaponOrigin, presentationWeaponAxis );
	}
	viewModel->GetPhysics()->SetOrigin( presentationWeaponOrigin );
	viewModel->GetPhysics()->SetAxis( presentationWeaponAxis );

	// GetGlobalJointTransform( view ) resolves through these cached members and
	// not through the view model's physics, so weapons that source an effect
	// from a view model joint would still read the authoritative pose.  Held
	// only for the draw pass; RestoreAuthoritativeViewModelTransform() puts the
	// simulation values back before anything gameplay-facing can observe them.
	presentationRestoreViewModelOrigin = viewModelOrigin;
	presentationRestoreViewModelAxis = viewModelAxis;
	viewModelOrigin = presentationWeaponOrigin;
	viewModelAxis = presentationWeaponAxis;
}

/*
================
rvWeapon::RestoreAuthoritativeViewModelTransform
================
*/
void rvWeapon::RestoreAuthoritativeViewModelTransform( void ) {
	if ( owner == NULL || viewModel == NULL ) {
		return;
	}

	viewModelOrigin = presentationRestoreViewModelOrigin;
	viewModelAxis = presentationRestoreViewModelAxis;
}

/*
================
rvWeapon::GetVRMuzzle

openQ4 VR: the view model's flash joint where this frame draws it at the
weapon hand, the way the render entity places it (see UpdateModelTransform).
================
*/
bool rvWeapon::GetVRMuzzle( idVec3 &origin ) const {
	if ( owner == NULL || viewModel == NULL || viewAnimator == NULL || flashJointView == INVALID_JOINT ) {
		return false;
	}
	idVec3 weaponOrigin;
	idMat3 weaponAxis;
	if ( !owner->GetVRWeaponTransform( weaponOrigin, weaponAxis, true ) ) {
		return false;
	}
	idVec3 jointOrigin;
	idMat3 jointAxis;
	if ( !viewAnimator->GetPresentationJointTransform( flashJointView, jointOrigin, jointAxis ) &&
		!viewAnimator->GetJointTransform( flashJointView, gameLocal.time, jointOrigin, jointAxis ) ) {
		return false;
	}
	origin = weaponOrigin + jointOrigin * ForeshortenAxis( weaponAxis );
	return true;
}

/*
================
rvWeapon::GetVRShotClipMask

openQ4 VR: what this weapon's shot stops at, which a gun held in the hand
clears its launch with (idPlayer::ClearVRShot): a hitscan what
idGameLocal::HitScan traces against, a projectile its def's clip mask, which
adds the projectile and large-shot clip brushes bullets cross.
================
*/
int rvWeapon::GetVRShotClipMask( bool altAttack ) const {
	const bool alt = altAttack && attackAltDict.GetNumKeyVals() > 0;
	if ( alt ? wfl.attackAltHitscan : wfl.attackHitscan ) {
		return MASK_SHOT_RENDERMODEL;
	}
	const idDict &dict = alt ? attackAltDict : attackDict;
	return dict.GetNumKeyVals() > 0 ? idProjectile::GetClipMask( &dict ) : MASK_SHOT_RENDERMODEL;
}

/*
================
rvWeapon::ClearVREffectOrigin

openQ4 VR: a tracer or a beam leaves the drawn gun's joint, which a gun pushed
through a wall has on its far side, where it drew in the next room. It leaves
where the shot does then.
================
*/
void rvWeapon::ClearVREffectOrigin( idVec3 &origin ) const {
	if ( !gameLocal.isMultiplayer && owner != NULL && owner->IsVRHandAiming() ) {
		owner->ClearVRShot( owner->firstPersonViewOrigin, playerViewOrigin, origin, MASK_SHOT_RENDERMODEL );
	}
}

/*
================
rvWeapon_LogVRShot

openQ4 VR: vr_debug logs a hand-held single-player shot: whether its way was
cleared, the body's eye it was cleared from, the tracked hand, where it
starts, where its line meets the world with what it stops at, and where the
aim marker shows it (openxr_vr_wall_clearance_smoke.py holds one to the
other).
================
*/
static void rvWeapon_LogVRShot( const idPlayer *owner, const char *kind, bool cleared, const idVec3 &start,
	const idVec3 &dir, int clipMask ) {
	if ( owner == NULL || cvarSystem->GetCVarInteger( "vr_debug" ) <= 0 ) {
		return;
	}
	idVec3 aimOrigin;
	idVec3 hand = start;
	if ( owner->GetVRAimOrigin( aimOrigin, &hand ) && ( aimOrigin - hand ).LengthSqr() > 0.01f ) {
		cleared = true;
	}
	trace_t trace;
	gameLocal.TracePoint( owner, trace, start, start + dir * VR_AIM_RANGE,
		clipMask & ~( MASK_WATER | CONTENTS_PROJECTILE | CONTENTS_TRIGGER ), owner );
	const idVec3 &eye = owner->firstPersonViewOrigin;
	idStr markerText = "none";
	vrAimMarker_t marker;
	if ( owner->GetVRAimMarker( marker ) ) {
		markerText = va( "( %.1f %.1f %.1f )", marker.target.x, marker.target.y, marker.target.z );
	}
	gameLocal.Printf( "VR shot %s %s anchor ( %.1f %.1f %.1f ) hand ( %.1f %.1f %.1f ) start ( %.1f %.1f %.1f ) "
		"impact ( %.1f %.1f %.1f ) marker %s\n", kind, cleared ? "cleared" : "clear",
		eye.x, eye.y, eye.z, hand.x, hand.y, hand.z, start.x, start.y, start.z,
		trace.endpos.x, trace.endpos.y, trace.endpos.z, markerText.c_str() );
}

/*
================
rvWeapon::GetVRHold

openQ4 VR: how the view model holds its gun, so VR_WeaponTransform can put it
in the weapon hand at true scale. The barrel runs along the flash joint, the
way the muzzle flash leaves it, and the right hand grips halfway between its
wrist and index knuckle. Both come from the first frame of the idle animation,
so the hold stays put while the gun animates in the hand. Stock barrels point
up to 13 degrees off the model's forward axis, toward a crosshair at the
centre of a flat screen; the hold turns them onto the hand's aim.
================
*/
void rvWeapon::GetVRHold( idVec3 &barrel, idVec3 &grip, bool leftHand ) const {
	// unmeasured: straight ahead, held where the stock models put the right hand
	barrel.Set( 1.0f, 0.0f, 0.0f );
	grip.Set( 13.0f, -5.0f, -5.0f );
	if ( viewAnimator == NULL ) {
		return;
	}
	if ( !vrHoldKnown ) {
		vrHoldKnown = true;
		vrPistolGrip = false;
		vrHoldBarrel = barrel;
		vrHoldGrip = grip;
		vrHoldGripLeft = idVec3( grip.x, -grip.y, grip.z );
		vrHoldMuzzle = vec3_origin;
		vrArmsMirrorable = false;
		vrArmsValid = false;
		vrArmSurfaces = 0;
		// the support hand's index finger, which presses world screens
		// (GetVRFingertip): its middle and last joints
		vrFingerJoints[ 0 ] = viewAnimator->GetJointHandle( "lft_ndx_2" );
		vrFingerJoints[ 1 ] = viewAnimator->GetJointHandle( "lft_ndx_3" );
		const idRenderModel *model = viewAnimator->ModelHandle();
		const int idleAnim = viewAnimator->GetAnim( "idle" );
		const idAnim *idle = idleAnim ? viewAnimator->GetAnim( idleAnim ) : NULL;
		const idMD5Anim *md5 = idle != NULL ? idle->MD5Anim( 0 ) : NULL;
		const jointHandle_t wrist = viewAnimator->GetJointHandle( "rt_wrst" );
		const jointHandle_t knuckle = viewAnimator->GetJointHandle( "rt_ndx_1" );
		const int numJoints = viewAnimator->NumJoints();
		if ( model != NULL && md5 != NULL && viewAnimator->ModelDef() != NULL
				&& wrist != INVALID_JOINT && knuckle != INVALID_JOINT
				&& numJoints == model->NumJoints() && numJoints == md5->NumJoints() ) {
			idJointMat *joints = ( idJointMat * )_alloca16( numJoints * sizeof( joints[0] ) );
			gameEdit->ANIM_CreateAnimFrame( model, md5, numJoints, joints, 0,
				viewAnimator->ModelDef()->GetVisualOffset(), viewAnimator->RemoveOrigin() );
			vrHoldGrip = ( joints[ wrist ].ToVec3() + joints[ knuckle ].ToVec3() ) * 0.5f;
			vrHoldWristOrigin = joints[ wrist ].ToVec3();
			vrHoldWristAxis = joints[ wrist ].ToMat3();
			// The arms every stock view model carries: the left forearm hangs from
			// its elbow end ("lft_shldr") by a joint halfway ("lft_elbo"); the right
			// is its mirror image on "rt_elbo" alone, its joints' first axis reversed.
			const jointHandle_t leftWrist = viewAnimator->GetJointHandle( "lft_wrst" );
			const jointHandle_t leftForearm = viewAnimator->GetJointHandle( "lft_elbo" );
			const jointHandle_t leftElbow = viewAnimator->GetJointHandle( "lft_shldr" );
			const jointHandle_t rightForearm = viewAnimator->GetJointHandle( "rt_elbo" );
			const int *parents = viewAnimator->ModelDef()->JointParents();
			const idJointQuat *pose = model->GetDefaultPose();
			if ( pose != NULL && parents != NULL && leftWrist != INVALID_JOINT && leftForearm != INVALID_JOINT && leftElbow != INVALID_JOINT
					&& rightForearm != INVALID_JOINT && parents[ leftForearm ] == leftElbow ) {
				// The model's rest pose in its own space. Some guns hang the left wrist
				// on the gun itself and let the forearm follow it, so nothing is read
				// from one arm joint's place under another.
				idMat3 restAxis[ 3 ];
				idVec3 restOrigin[ 3 ];
				const int restJoints[ 3 ] = { leftForearm, leftElbow, leftWrist };
				for ( int i = 0; i < 3; i++ ) {
					restAxis[ i ] = pose[ restJoints[ i ] ].q.ToMat3();
					restOrigin[ i ] = pose[ restJoints[ i ] ].t;
					for ( int parent = parents[ restJoints[ i ] ]; parent >= 0; parent = parents[ parent ] ) {
						const idMat3 parentAxis = pose[ parent ].q.ToMat3();
						restOrigin[ i ] = pose[ parent ].t + restOrigin[ i ] * parentAxis;
						restAxis[ i ] = restAxis[ i ] * parentAxis;
					}
				}
				const idMat3 fromForearm = restAxis[ 0 ].Transpose();
				vrArms[ 0 ].wrist = leftWrist;
				vrArms[ 0 ].forearm = leftForearm;
				vrArms[ 0 ].elbow = leftElbow;
				vrArms[ 0 ].elbowAxisLocal = restAxis[ 1 ] * fromForearm;
				vrArms[ 0 ].elbowLocal = ( restOrigin[ 1 ] - restOrigin[ 0 ] ) * fromForearm;
				vrArms[ 0 ].length = ( restOrigin[ 2 ] - restOrigin[ 1 ] ).Length();
				vrArms[ 1 ] = vrArms[ 0 ];
				vrArms[ 1 ].wrist = wrist;
				vrArms[ 1 ].forearm = rightForearm;
				vrArms[ 1 ].elbow = INVALID_JOINT;
				vrArms[ 1 ].elbowLocal.x = -vrArms[ 0 ].elbowLocal.x;
				vrArmsValid = true;
			}
			vrArmSurfaces = model->GetSurfaceMask( "models/characters/marine/inview_arms" )
				| model->GetSurfaceMask( "models/characters/marine/inview_arms_strogg" );
			if ( flashJointView != INVALID_JOINT && flashJointView < numJoints ) {
				idVec3 forward = joints[ flashJointView ].ToMat3()[ 0 ];
				// a flash joint turned well away from the model's forward axis is no barrel
				if ( forward.Normalize() > 0.0f && forward.x > 0.8f ) {
					vrHoldBarrel = forward;
					// held in the left hand, the arms are mirrored across the
					// upright plane along the barrel, and so is the grip
					vrHoldMuzzle = joints[ flashJointView ].ToVec3();
					vrHoldGripLeft = VRBody_MirrorPoint( vrHoldGrip, vrHoldMuzzle, VRBody_BarrelNormal( vrHoldBarrel ) );
					vrArmsMirrorable = vrArmsValid && vrArmSurfaces != 0;
				}
			}
			// A weapon whose animated support wrist sits on the weapon hand's
			// grip rather than out on a foregrip (e.g. the Blaster) uses two-handed
			// pistol-grip aiming instead of rifle foregrip aiming.
			if ( leftWrist != INVALID_JOINT && flashJointView != INVALID_JOINT ) {
				const float supportAlong = ( joints[ leftWrist ].ToVec3() - joints[ wrist ].ToVec3() ) * vrHoldBarrel;
				vrPistolGrip = supportAlong < 4.5f;
			}
		}
		gameLocal.DPrintf( "VR hold %s: barrel %s, grip %s%s\n", spawnArgs.GetString( "classname" ),
			vrHoldBarrel.ToString( 3 ), vrHoldGrip.ToString( 1 ), vrPistolGrip ? " (pistol grip)" : "" );
	}
	barrel = vrHoldBarrel;
	grip = leftHand && vrArmsMirrorable ? vrHoldGripLeft : vrHoldGrip;
}

bool rvWeapon::IsVRPistolGrip( void ) const {
	if ( !vrHoldKnown ) {
		idVec3 barrel, grip;
		GetVRHold( barrel, grip );
	}
	return vrPistolGrip;
}

/*
================
rvWeapon::VROffHandBusy

openQ4 VR: the support hand has work on the gun that the animation shows: a
reload, drawing the gun or putting it away. It then stays where the animation
puts it instead of following its controller.
================
*/
bool rvWeapon::VROffHandBusy( void ) const {
	return status != WP_READY && status != WP_OUTOFAMMO;
}

/*
================
rvWeapon::GetVRArmsMirror

openQ4 VR: held in the left hand, the view model's arms are drawn mirrored
across the upright plane along the gun's barrel, through its muzzle, as the
hold measured them (GetVRHold). origin and axis come in as the view model's
placement and leave as the arms' mirrored one; armSurfaces gains the arm
surfaces. False, leaving them as they are, for a right-handed hold or a model
that cannot be mirrored.
================
*/
bool rvWeapon::GetVRArmsMirror( idVec3 &origin, idMat3 &axis, int &armSurfaces ) const {
	if ( owner == NULL || viewAnimator == NULL ) {
		return false;
	}
	vrFrameState_t frame;
	float trackingYaw;
	// only a gun in the hand is held by the mirrored grip (GetVRWeaponTransform)
	if ( !owner->GetVRView( frame, trackingYaw ) || frame.aimMode != VR_AIM_HAND || frame.weaponHand != VR_HAND_LEFT ) {
		return false;
	}
	idVec3 barrel;
	idVec3 grip;
	GetVRHold( barrel, grip );
	if ( !vrArmsMirrorable ) {
		return false;
	}
	VRBody_MirrorPlacement( origin, axis, vrHoldMuzzle, VRBody_BarrelNormal( vrHoldBarrel ), origin, axis );
	armSurfaces = vrArmSurfaces;
	return true;
}

/*
================
rvWeapon::PoseVRArms

openQ4 VR: this draw's view model joints with its arms meeting the body the
headset shows (vr_body, VRBody.h). The weapon hand stays on the grip as
animated; its forearm swings to the body's elbow. The support hand follows
the other controller, held the way the weapon hand holds its own, and
returns to the gun for the two-handed grip and for whatever the animation
has it do. joints are the model's joints for this draw and origin and axis
where it is drawn.

Returns the joints to draw, or NULL to draw the model as it is; hideSurfaces
gains the arm surfaces when the body's own arms take their place.
================
*/
const idJointMat *rvWeapon::PoseVRArms( const idJointMat *joints, int numJoints, const idVec3 &origin, const idMat3 &axis, int &hideSurfaces ) {
	if ( owner == NULL || joints == NULL || viewAnimator == NULL || !owner->VRBodyHasArms() ) {
		return NULL;
	}
	vrFrameState_t frame;
	float trackingYaw;
	if ( !owner->GetVRView( frame, trackingYaw ) ) {
		return NULL;
	}
	// the hold measures the arms with it
	idVec3 barrel;
	idVec3 grip;
	GetVRHold( barrel, grip );
	const int weaponHand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;
	const int offHand = weaponHand == VR_HAND_LEFT ? VR_HAND_RIGHT : VR_HAND_LEFT;
	// The view model's arms are a right hand on the grip and a left hand in
	// support. Held in the left hand they are drawn mirrored (GetVRArmsMirror:
	// origin and axis are then the mirrored placement), the right hand on the
	// grip becoming a left one; a model that cannot be mirrored leaves the
	// body's own arms to reach the controllers.
	const bool mirrored = weaponHand != VR_HAND_RIGHT;
	if ( mirrored && !vrArmsMirrorable ) {
		hideSurfaces |= vrArmSurfaces;
		return NULL;
	}
	if ( !vrArmsValid || numJoints != viewAnimator->NumJoints() ) {
		return NULL;
	}
	if ( vrArmJoints == NULL || vrArmJointCount != numJoints ) {
		if ( vrArmJoints != NULL ) {
			Mem_Free16( vrArmJoints );
		}
		vrArmJoints = ( idJointMat * )Mem_Alloc16( numJoints * sizeof( vrArmJoints[0] ), MA_ANIM );
		vrArmJointCount = numJoints;
	}
	memcpy( vrArmJoints, joints, numJoints * sizeof( vrArmJoints[0] ) );
	// The model is drawn larger than built (vr_weaponScale, ForeshortenAxis):
	// axis carries that scale, so world points come back into the model by its
	// inverse and world turns by the unscaled axis.
	const float scale = Max( axis[ 0 ].Length(), 1e-3f );
	const idMat3 toModel = axis.Transpose() * ( 1.0f / ( scale * scale ) );
	const idMat3 toModelAxis = axis.Transpose() * ( 1.0f / scale );
	const idDeclModelDef *modelDef = viewAnimator->ModelDef();
	const int *parents = modelDef != NULL ? modelDef->JointParents() : NULL;
	if ( parents == NULL ) {
		return NULL;
	}

	// the weapon hand
	{
		const vrViewArm_t &arm = vrArms[ 1 ];
		idVec3 elbow;
		if ( owner->SolveVRViewArm( weaponHand, origin + vrArmJoints[ arm.wrist ].ToVec3() * axis, arm.length, elbow ) ) {
			VRBody_AimViewArm( arm, ( elbow - origin ) * toModel, vrArmJoints );
			ShortenVRViewForearm( arm, scale, vrArmJoints );
		}
	}

	// the support hand: on the gun, or with its controller
	{
		const vrViewArm_t &arm = vrArms[ 0 ];
		idVec3 palm;
		idMat3 aimAxis;
		const bool tracked = owner->GetVRHandPose( offHand, palm, aimAxis );
		const idMat3 controllerAxis = aimAxis;
		if ( mirrored ) {
			// Mirrored, the model's left hand supports with the right
			// controller: its mirror image, a left controller in the arms' own
			// (mirrored) space.
			aimAxis[ 1 ] = -aimAxis[ 1 ];
		}
		const int now = Sys_Milliseconds();
		const float seconds = vrOffHandTime > 0 ? idMath::ClampFloat( 0.0f, 0.1f, ( now - vrOffHandTime ) * 0.001f ) : 0.0f;
		vrOffHandTime = now;
		const float target = ( tracked && !frame.twoHanded && !VROffHandBusy() ) ? 1.0f : 0.0f;
		vrOffHandFree += idMath::ClampFloat( -seconds * 6.0f, seconds * 6.0f, target - vrOffHandFree );
		const float blend = vrOffHandFree * vrOffHandFree * ( 3.0f - 2.0f * vrOffHandFree );
		if ( tracked && blend > 0.0f ) {
			// The weapon hand's wrist against its own controller in the hold,
			// mirrored left for right: the model turns onto the controller's
			// axes by the turn that lays the barrel along the aim, and the left
			// arm's joints are the right arm's with their first axis reversed.
			const idMat3 toController = VRBody_Swing( barrel, idVec3( 1.0f, 0.0f, 0.0f ) );
			idVec3 held = ( vrHoldWristOrigin - grip ) * toController;
			idMat3 heldAxis = vrHoldWristAxis * toController;
			held.y = -held.y;
			for ( int i = 0; i < 3; i++ ) {
				heldAxis[i].y = -heldAxis[i].y;
			}
			heldAxis[0] = -heldAxis[0];
			// held is in the model's units, drawn scale times larger
			const idVec3 freeOrigin = ( palm + ( held * scale ) * aimAxis - origin ) * toModel;
			const idMat3 freeAxis = heldAxis * aimAxis * toModelAxis;

			const idVec3 animatedOrigin = vrArmJoints[ arm.wrist ].ToVec3();
			const idMat3 animatedAxis = vrArmJoints[ arm.wrist ].ToMat3();
			idQuat turned;
			turned.Slerp( animatedAxis.ToQuat(), freeAxis.ToQuat(), blend );
			const idMat3 turn = animatedAxis.Transpose() * turned.ToMat3();
			const idVec3 moved = animatedOrigin + ( freeOrigin - animatedOrigin ) * blend;
			for ( int i = 0; i < numJoints; i++ ) {
				if ( i == arm.wrist || i == arm.forearm || i == arm.elbow || VRBody_IsDescendant( parents, i, arm.wrist ) ) {
					const idJointMat before = vrArmJoints[ i ];
					VRBody_Carry( vrArmJoints[ i ], before, turn, animatedOrigin, moved );
				}
			}
		}
		idVec3 elbow;
		if ( owner->SolveVRViewArm( offHand, origin + vrArmJoints[ arm.wrist ].ToVec3() * axis, arm.length, elbow ) ) {
			VRBody_AimViewArm( arm, ( elbow - origin ) * toModel, vrArmJoints );
			ShortenVRViewForearm( arm, scale, vrArmJoints );
		}
		// The free hand's index fingertip as drawn, in its controller's own
		// frame, for pressing world screens (idPlayer::GetVRFingertip): the
		// last joint is the fingertip's knuckle, and the tip about as far again
		// along the finger. The placement carries any mirroring, the controller
		// axes are the real ones.
		vrFingertipTime = 0;
		if ( tracked && blend >= 0.999f && vrFingerJoints[ 0 ] != INVALID_JOINT && vrFingerJoints[ 1 ] != INVALID_JOINT
				&& vrFingerJoints[ 0 ] < numJoints && vrFingerJoints[ 1 ] < numJoints ) {
			const idVec3 middle = origin + vrArmJoints[ vrFingerJoints[ 0 ] ].ToVec3() * axis;
			const idVec3 last = origin + vrArmJoints[ vrFingerJoints[ 1 ] ].ToVec3() * axis;
			const idVec3 tip = last + ( last - middle ) * 0.8f;
			vrFingertipLocal = ( tip - palm ) * controllerAxis.Transpose();
			vrFingertipTime = Sys_Milliseconds();
		}
	}
	return vrArmJoints;
}

/*
================
rvWeapon::GetVRFingertip
================
*/
bool rvWeapon::GetVRFingertip( idVec3 &local ) const {
	if ( vrFingertipTime == 0 || Sys_Milliseconds() - vrFingertipTime > 250 ) {
		return false;
	}
	local = vrFingertipLocal;
	return true;
}

/*
================
rvWeapon::ShortenVRViewForearm

openQ4 VR: the view model's forearms are built long and thin, at full length
behind hands half life size. Drawn scale times larger (vr_weaponScale), the
hands match the player's own, and each forearm is pressed back along itself,
towards its wrist, to the length the body's arm solver reached its elbow
with (SolveVRViewArm takes the forearm's modelled length in world units).
Only the forearm's joints change, so the hand and the gun keep their size.
================
*/
void rvWeapon::ShortenVRViewForearm( const vrViewArm_t &arm, float scale, idJointMat *joints ) {
	if ( scale <= 1.001f && scale >= 0.999f ) {
		return;
	}
	const idVec3 wrist = joints[ arm.wrist ].ToVec3();
	idVec3 along = VRBody_ViewArmElbow( arm, joints ) - wrist;
	if ( along.Normalize() < 1e-4f ) {
		return;
	}
	// squash = identity - ( 1 - 1 / scale ) * along * along^T: points keep
	// their distance across the forearm and lose 1 - 1 / scale along it
	const float shorten = 1.0f - 1.0f / scale;
	idMat3 squash;
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ ) {
			squash[ i ][ j ] = ( i == j ? 1.0f : 0.0f ) - shorten * along[ i ] * along[ j ];
		}
	}
	const int forearmJoints[ 2 ] = { arm.forearm, arm.elbow };
	for ( int n = 0; n < 2; n++ ) {
		const int joint = forearmJoints[ n ];
		if ( joint < 0 ) {
			continue;
		}
		const idVec3 position = wrist + ( joints[ joint ].ToVec3() - wrist ) * squash;
		joints[ joint ].SetRotation( joints[ joint ].ToMat3() * squash );
		joints[ joint ].SetTranslation( position );
	}
}

/*
================
rvWeapon::UpdatePresentationEffects

Draw-pass hook for weapons that drive a view effect from an explicit origin
rather than from a bind, so the effect cannot be re-anchored by walking the
view model's bound client entities.  Overrides may only recompute and re-push
an existing effect's transform: no tracing, no ammo, no state, and never
creating an effect, because this runs several times per authoritative tic.
================
*/
void rvWeapon::UpdatePresentationEffects( void ) {
	// Think() places the weapon's lights from the authoritative view model pose,
	// but the view model is drawn from the interpolated presentation pose, so at
	// refresh rates above the game tick the two are up to a whole tic apart.  The
	// GUI light is bound to a joint on the gun and is only a few units across
	// (glightRadius defaults to 3), so that drift slides the lit spot across the
	// ammo display: it shimmers while the view moves, and whatever leaves the
	// radius goes dark.  Only weapons that declare mtr_guiLightShader have this
	// light, which is why it shows on the machinegun, shotgun, hyperblaster and
	// nailgun and nowhere else.  The caller is holding the interpolated pose, so
	// re-resolving the joint here puts the light back on the gun being drawn.
	if ( viewModel == NULL || owner == NULL ) {
		return;
	}

	renderLight_t &guiLight = lights[ WPLIGHT_GUI ];
	if ( guiLight.lightRadius[0] != 0.0f && guiLightJointView != INVALID_JOINT ) {
		// The colour is an evaluated GUI expression driven by GUI time, so sample it
		// on the same frame the light is placed rather than reusing the tic's value.
		if ( viewModel->GetRenderEntity()->gui[0] != NULL ) {
			const idVec4 color = viewModel->GetRenderEntity()->gui[0]->GetLightColor();
			guiLight.shaderParms[ SHADERPARM_RED ]   = color[0] * color[3];
			guiLight.shaderParms[ SHADERPARM_GREEN ] = color[1] * color[3];
			guiLight.shaderParms[ SHADERPARM_BLUE ]  = color[2] * color[3];
		}

		GetGlobalJointTransform( true, guiLightJointView, guiLight.origin, guiLight.axis, guiLightOffset );
		UpdateLight( WPLIGHT_GUI );
	}

	// The view muzzle flash and the flashlight are placed by Think from this
	// tic's eye and gun, so between tics they slid off the drawn gun the same way
	// the GUI light did, and late look would leave them a whole turn behind.
	// Re-place only lights that are already live: Think creates, re-times and
	// frees them, and these handles are never touched otherwise. A VR hand keeps
	// its tracked placement.
	if ( lightHandles[ WPLIGHT_MUZZLEFLASH ] != -1 ) {
		idVec3 vrOrigin;
		idMat3 vrAxis;
		if ( !owner->GetVRWeaponTransform( vrOrigin, vrAxis, true ) ) {
			idVec3 eyeOrigin;
			idMat3 eyeAxis;
			GetPresentationEye( eyeOrigin, eyeAxis );
			renderLight_t &light = lights[ WPLIGHT_MUZZLEFLASH ];
			light.origin = eyeOrigin + ( eyeAxis * muzzleFlashViewOffset );
			light.axis = eyeAxis;
			UpdateLight( WPLIGHT_MUZZLEFLASH );
		}
	}
	if ( lightHandles[ WPLIGHT_FLASHLIGHT ] != -1 && flashlightJointView != INVALID_JOINT ) {
		// Think backs the flashlight off nearby walls with a trace; a draw frame
		// must not trace, so it carries that tic's back-off with the drawn gun.
		renderLight_t &light = lights[ WPLIGHT_FLASHLIGHT ];
		GetGlobalJointTransform( true, flashlightJointView, light.origin, light.axis, flashlightViewOffset );
		light.origin += presentationFlashlightBackoff;
		UpdateLight( WPLIGHT_FLASHLIGHT );
	}
}

/*
================
rvWeapon::GetPresentationEye

The eye the drawn view model is held in front of on this draw: the
interpolated camera when the gun interpolates with it, otherwise this tic's
eye turned by any late look.
================
*/
void rvWeapon::GetPresentationEye( idVec3 &origin, idMat3 &axis ) const {
	if ( owner != NULL && presentationViewModelTime >= 0 && presentationViewModelCanInterpolate ) {
		owner->GetPresentationViewPos( origin, axis );
		return;
	}
	origin = playerViewOrigin;
	axis = playerViewAxis;
	if ( owner != NULL ) {
		owner->ApplyPresentationLookToView( origin, axis );
	}
}

/*
================
rvWeapon::Think
================
*/
void rvWeapon::Think ( void ) {

	// Prediction can replay this weapon without advancing the authoritative
	// frame.  Preserve the last real endpoint so the presentation interpolation
	// history cannot be overwritten by a client reconciliation pass.
	if ( gameLocal.isNewFrame || presentationViewModelTime < 0 ) {
		playerViewOrigin = owner->firstPersonViewOrigin;
		playerViewAxis = owner->firstPersonViewAxis;
		if ( !gameLocal.isMultiplayer ) {
			// openQ4 VR: shots leave the tracked weapon hand along its aim, which
			// the usercmd angles already carry. Aimed by the head, they leave the
			// tracked head, where the crosshair is drawn from: from the body's own
			// eye a shot over cover the player had ducked behind hit the cover.
			if ( !owner->GetVRAimOrigin( playerViewOrigin ) ) {
				owner->GetVRHeadOrigin( playerViewOrigin );
			}
		}
		CalculateViewModelTransform( playerViewOrigin, playerViewAxis, viewModelOrigin, viewModelAxis );
		// openQ4 VR: the view model hangs at the weapon hand; shots still
		// leave the eye, which is what the server simulates
		owner->GetVRWeaponTransform( viewModelOrigin, viewModelAxis, false );
		UpdatePresentationViewModelState( playerViewOrigin, playerViewAxis, viewModelOrigin, viewModelAxis );
	}

	if ( viewModel ) {
		// set the physics position and orientation
		viewModel->GetPhysics()->SetOrigin( viewModelOrigin );
		viewModel->GetPhysics()->SetAxis( viewModelAxis );
		if ( !gameLocal.isClient || gameLocal.isLastPredictFrame || owner->entityNumber != gameLocal.localClientNum ) {
 			viewModel->UpdateVisuals();
		}
	} else {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
	}
	
	// Update the zoom variable before updating the script
	wsfl.zoom = owner->IsZoomed( );

	// Only update the state loop on new frames
 	if ( gameLocal.isNewFrame ) {
		if ( OpenQ4_TurboWeaponReloadsDisabled() ) {
			wsfl.reload = wsfl.netReload = wsfl.netEndReload = false;
		}
		stateThread.Execute( );
	}

	if ( viewModel ) {
		if ( !gameLocal.isClient || gameLocal.isLastPredictFrame || owner->entityNumber != gameLocal.localClientNum ) {
			viewModel->UpdateAnimation( );
		}
	}

	// Clear reload and flashlight flags
	wsfl.reload		= false;
	wsfl.flashlight	= false;
	
	// deal with the third-person visible world model 
	// don't show shadows of the world model in first person
	if ( worldModel && worldModel->GetRenderEntity() ) {
		const int suppressShadowLightId = GetFirstPersonShadowSuppressLightId();

		// openQ4 (#237): the gun in the player's hands asks for noSelfShadow as
		// the body and head do (idPlayer::Spawn), so r_shadowMapCharacterSelfShadow
		// promotes neither.  Without it the skinned gun alone cast onto
		// noSelfShadow props such as crates while the body holding it did not,
		// and it could shadow the view weapon.  Set here as well as in
		// InitWorldModel so a world model restored from a save follows the rule.
		worldModel->GetRenderEntity()->noSelfShadow = true;

		// always show your own weapon
		if( owner->entityNumber == gameLocal.localClientNum ) {
			worldModel->GetRenderEntity()->suppressLOD = 1;
		} else {
			worldModel->GetRenderEntity()->suppressLOD = 0;
		}

		if ( gameLocal.IsMultiplayer() && g_skipPlayerShadowsMP.GetBool() ) {
			// Disable all weapon shadows for the local client
			worldModel->GetRenderEntity()->suppressShadowInViewID	= gameLocal.localClientNum+1;
			worldModel->GetRenderEntity()->suppressShadowInLightID = suppressShadowLightId;
		} else if ( gameLocal.isMultiplayer || g_showPlayerShadow.GetBool() || pm_thirdPerson.GetBool() ) {
			// Show all weapon shadows
			worldModel->GetRenderEntity()->suppressShadowInViewID	= 0;
			worldModel->GetRenderEntity()->suppressShadowInLightID = suppressShadowLightId;
		} else {
			worldModel->GetRenderEntity()->suppressShadowInViewID	= owner->entityNumber+1;
			worldModel->GetRenderEntity()->suppressShadowInLightID = suppressShadowLightId;
		}
	}

	UpdateGUI();

	// Update lights
	UpdateFlashlight ( );
	UpdateMuzzleFlash ( );

	// update the gui light
	renderLight_t& light = lights[WPLIGHT_GUI];
	if ( light.lightRadius[0] && guiLightJointView != INVALID_JOINT ) {
		if ( viewModel ) {
			if ( viewModel->GetRenderEntity()->gui[0] ) {
				idVec4 color = viewModel->GetRenderEntity()->gui[0]->GetLightColor ( );
				light.shaderParms[ SHADERPARM_RED ]	  = color[0] * color[3];
				light.shaderParms[ SHADERPARM_GREEN ] = color[1] * color[3];
				light.shaderParms[ SHADERPARM_BLUE ]  = color[2] * color[3];
				GetGlobalJointTransform( true, guiLightJointView, light.origin, light.axis, guiLightOffset );		
				UpdateLight ( WPLIGHT_GUI );
			}
		} else {
			common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		}
	}

	// Alert Monsters if the flashlight is one or a muzzle flash is active?
	if ( !gameLocal.isMultiplayer ) {
		if ( !owner->fl.notarget && (lightHandles[WPLIGHT_MUZZLEFLASH] != -1 || lightHandles[WPLIGHT_FLASHLIGHT] != -1 ) ) {
			AlertMonsters ( );
		}
	}
}

void rvWeapon::ShiftMatchTime( int deltaMsec ) {
	if ( deltaMsec <= 0 ) {
		return;
	}
	stateThread.ShiftMatchTime( deltaMsec );
	const int maxInt = 0x7fffffff;
#define SHIFT_WEAPON_TIME( value ) \
	do { if ( ( value ) > 0 ) { ( value ) = ( value ) > maxInt - deltaMsec ? maxInt : ( value ) + deltaMsec; } } while ( 0 )
	SHIFT_WEAPON_TIME( lastAttack );
	SHIFT_WEAPON_TIME( hideStartTime );
	SHIFT_WEAPON_TIME( kick_endtime );
	SHIFT_WEAPON_TIME( nextAttackTime );
	SHIFT_WEAPON_TIME( muzzleFlashEnd );
	SHIFT_WEAPON_TIME( clipPredictTime );
	for ( int channel = 0; channel < ANIM_NumAnimChannels; ++channel ) {
		SHIFT_WEAPON_TIME( animDoneTime[ channel ] );
	}
#undef SHIFT_WEAPON_TIME
}

/*
================
rvWeapon::InitWorldModel
================
*/
void rvWeapon::InitWorldModel( void ) {
	idEntity *ent;

	ent = worldModel;
	if ( !ent ) {
		gameLocal.Warning ( "InitWorldModel failed due to missing entity" );
		return;
	}

	// openQ4: the world model entity outlives the rvWeapon - idPlayer::SetWeapon frees
	// the weapon and builds a new one against the same idAnimatedEntity - so anything the
	// previous weapon left bound to it survives onto this one.  InitViewModel starts with
	// rvViewWeapon::Clear(), which stops every effect and sound on the view model; there
	// was no equivalent here, and this is the model every *other* player sees.  A weapon
	// freed part way through its fire cycle (SetWeapon(-1) out of ReadFromSnapshot, the
	// weaponCatchup branch of Weapon_Combat, OwnerDied) never runs its own teardown, so a
	// looping muzzle effect from the outgoing weapon would keep playing on top of the new
	// one - one player visibly firing two different weapons at once.
	ent->StopAllEffects();
	ent->StopSound( SND_CHANNEL_ANY, false );

	const char *model = spawnArgs.GetString( "model_world" );
	const char *attach = spawnArgs.GetString( "joint_attach" );

	renderEntity_t *worldModelRenderEntity = ent->GetRenderEntity();
	if ( worldModelRenderEntity ) {
		worldModelRenderEntity->flatDiffuseColor.Zero();
		worldModelRenderEntity->flatDiffuseFlags = 0;
	}

	if ( model[0] && attach[0] ) {
		ent->Show();
		ent->SetModel( model );
		ent->GetPhysics()->SetContents( 0 );
		ent->GetPhysics()->SetClipModel( NULL, 1.0f );
		ent->BindToJoint( owner, attach, true );
		ent->GetPhysics()->SetOrigin( vec3_origin );
		ent->GetPhysics()->SetAxis( mat3_identity );

		// supress model in player views, but allow it in mirrors and remote views
		worldModelRenderEntity = ent->GetRenderEntity();
		if ( worldModelRenderEntity ) {
			worldModelRenderEntity->suppressSurfaceInViewID = owner->entityNumber+1;
			// openQ4 (#237): the gun keeps its owner's shadow rule (see Think)
			worldModelRenderEntity->noSelfShadow = true;
			worldModelRenderEntity->suppressShadowInViewID = owner->entityNumber+1;
			worldModelRenderEntity->suppressShadowInLightID = GetFirstPersonShadowSuppressLightId();
			if ( gameLocal.isMultiplayer ) {
				idItem::ResolveFlatDiffuseColor( spawnArgs, worldModelRenderEntity->flatDiffuseColor );
			}
		}
	} else {
		ent->SetModel( "" );
		ent->Hide();
	}

	// the renderEntity is reused, so the relevant fields (except this one) appear to be correctly reinitialized
	worldModel->GetRenderEntity()->suppressSurfaceMask = 0;

	// Cache the world joints
	worldAnimator			= ent->GetAnimator ( );
	flashJointWorld			= worldAnimator->GetJointHandle ( spawnArgs.GetString ( "joint_world_flash", "flash" ) );
	flashlightJointWorld	= worldAnimator->GetJointHandle ( spawnArgs.GetString ( "joint_world_flashlight", "flashlight" ) );
	ejectJointWorld			= worldAnimator->GetJointHandle ( spawnArgs.GetString ( "joint_world_eject", "eject" ) );
}

/*
================
rvWeapon::SetState
================
*/
void rvWeapon::SetState( const char *statename, int blendFrames ) {
	stateThread.SetState( statename, blendFrames );
}

/*
================
rvWeapon::PostState
================
*/
void rvWeapon::PostState( const char* statename, int blendFrames ) {
	stateThread.PostState( statename, blendFrames );
}

/*
=====================
rvWeapon::ExecuteState
=====================
*/
void rvWeapon::ExecuteState ( const char* statename ) {
	SetState ( statename, 0 );
	stateThread.Execute ( );
}

/*
================
rvWeapon::UpdateLight
================
*/
void rvWeapon::UpdateLight ( int lightID ) {
	if ( lightHandles[lightID] == -1 ) {
		lightHandles[lightID] = gameRenderWorld->AddLightDef ( &lights[lightID] );
	} else {
		gameRenderWorld->UpdateLightDef( lightHandles[lightID], &lights[lightID] );
	}
}

/*
================
rvWeapon::FreeLight
================
*/
void rvWeapon::FreeLight ( int lightID ) {
	if ( lightHandles[lightID] != -1 ) {
		gameRenderWorld->FreeLightDef( lightHandles[lightID] );
		lightHandles[lightID] = -1;
	}
}


/***********************************************************************

	Networking

***********************************************************************/

/*
================
rvWeapon::WriteToSnapshot
================
*/
void rvWeapon::WriteToSnapshot( idBitMsgDelta &msg ) const {
	// this can probably be reduced a bit, there's no clip/reload in MP
	// it seems that's used to drive some of the weapon model firing animations though (such as RL)
	msg.WriteBits( ammoClip, ASYNC_PLAYER_INV_CLIP_BITS );
}

/*
================
rvWeapon::ReadFromSnapshot
================
*/
void rvWeapon::ReadFromSnapshot( const idBitMsgDelta &msg ) {
	const int decodedAmmo = DecodeSnapshotAmmo( msg );
	if ( msg.IsReadOverflowed() ) {
		return;
	}
	ApplySnapshotAmmo( decodedAmmo );
}

int rvWeapon::DecodeSnapshotAmmo( const idBitMsgDelta &msg ) {
	return msg.ReadBits( ASYNC_PLAYER_INV_CLIP_BITS );
}

void rvWeapon::ApplySnapshotAmmo( int decodedAmmo ) {
	ammoClip = decodedAmmo;
}

/*
================
rvWeapon::SkipFromSnapshot
================
*/
void rvWeapon::SkipFromSnapshot ( const idBitMsgDelta &msg ) {
	DecodeSnapshotAmmo( msg );
}

/*
================
rvWeapon::ClientStale
================
*/
void rvWeapon::ClientStale( void ) {
}

/*
================
rvWeapon::ClientReceiveEvent
================
*/
bool rvWeapon::ClientReceiveEvent( int event, int time, const idBitMsg &msg ) {
 	switch( event ) {
 		case EVENT_RELOAD: {
 			if ( gameLocal.time - time < 1000 ) {
 				wsfl.netReload	 = true;
 				wsfl.netEndReload = false;
 			}
 			return true;
 		}
 		case EVENT_ENDRELOAD: {
			wsfl.netEndReload = true;
 			return true;
 		}
 		case EVENT_CHANGESKIN: {
/*
			// FIXME: use idGameLocal::ReadDecl
 			int index = msg.ReadLong();
 			renderEntity.customSkin = ( index != -1 ) ? static_cast<const idDeclSkin *>( declManager->DeclByIndex( DECL_SKIN, index ) ) : NULL;
 			UpdateVisuals();
 			if ( worldModel.GetEntity() ) {
 				worldModel.GetEntity()->SetSkin( renderEntity.customSkin );
 			}
 */
 			return true;
 		}
 	}
 	return false;
}

/***********************************************************************

	Save / Load

***********************************************************************/

/*
================
rvWeapon::Save
================
*/
void rvWeapon::Save ( idSaveGame *savefile ) const {
	int i;
	int packedStateFlags;
	int packedWeaponFlags;

	// Flags
	packedStateFlags = 0;
	packedStateFlags |= wsfl.attack ? BIT( 0 ) : 0;
	packedStateFlags |= wsfl.reload ? BIT( 1 ) : 0;
	packedStateFlags |= wsfl.netReload ? BIT( 2 ) : 0;
	packedStateFlags |= wsfl.netEndReload ? BIT( 3 ) : 0;
	packedStateFlags |= wsfl.raiseWeapon ? BIT( 4 ) : 0;
	packedStateFlags |= wsfl.lowerWeapon ? BIT( 5 ) : 0;
	packedStateFlags |= wsfl.flashlight ? BIT( 6 ) : 0;
	packedStateFlags |= wsfl.zoom ? BIT( 7 ) : 0;
	savefile->WriteInt( packedStateFlags );

	packedWeaponFlags = 0;
	packedWeaponFlags |= wfl.attackAltHitscan ? BIT( 0 ) : 0;
	packedWeaponFlags |= wfl.attackHitscan ? BIT( 1 ) : 0;
	packedWeaponFlags |= wfl.hide ? BIT( 2 ) : 0;
	packedWeaponFlags |= wfl.disabled ? BIT( 3 ) : 0;
	packedWeaponFlags |= wfl.hasBloodSplat ? BIT( 4 ) : 0;
	packedWeaponFlags |= wfl.silent_fire ? BIT( 5 ) : 0;
	packedWeaponFlags |= wfl.zoomHideCrosshair ? BIT( 6 ) : 0;
	packedWeaponFlags |= wfl.flashlightOn ? BIT( 7 ) : 0;
	packedWeaponFlags |= wfl.hasWindupAnim ? BIT( 8 ) : 0;
	savefile->WriteInt( packedWeaponFlags );

	// Write all cached joints
	savefile->WriteJoint	( barrelJointView );
	savefile->WriteJoint	( flashJointView );
	savefile->WriteJoint	( ejectJointView );
	savefile->WriteJoint	( guiLightJointView );
	savefile->WriteJoint	( flashlightJointView );

	savefile->WriteJoint	( flashJointWorld );
	savefile->WriteJoint	( ejectJointWorld );
	savefile->WriteJoint	( flashlightJointWorld );

	savefile->WriteInt		( status );
	savefile->WriteInt		( lastAttack );

	// Hide / Show
	savefile->WriteInt		( hideTime );
 	savefile->WriteFloat	( hideDistance );
 	savefile->WriteInt		( hideStartTime );
	savefile->WriteFloat	( hideStart );
	savefile->WriteFloat	( hideEnd );
	savefile->WriteFloat	( hideOffset );

	// Write attack related values
	savefile->WriteVec3		( pushVelocity );
	savefile->WriteInt		( kick_endtime );
	savefile->WriteInt		( muzzle_kick_time );
	savefile->WriteInt		( muzzle_kick_maxtime );
	savefile->WriteAngles	( muzzle_kick_angles );
	savefile->WriteVec3		( muzzle_kick_offset );
	savefile->WriteVec3		( muzzleOrigin );
	savefile->WriteMat3		( muzzleAxis );
	savefile->WriteFloat	( muzzleOffset );
	projectileEnt.Save ( savefile );
	savefile->WriteVec3		( ejectOffset );	// cnicholson: Added unsaved var

	savefile->WriteInt		( fireRate );
	savefile->WriteFloat	( spread );
	// savefile->WriteInt	( nextAttackTime ); // cnicholson: This is set to 0 in restore, so don't save it

	// cnicholson: These 3 idDicts are setup during restore, no need to save them.
	// TOSAVE: idDict							attackAltDict;
	// TOSAVE: idDict							attackDict;
	// TOSAVE: idDict							brassDict;

	// Defs
	// TOSAVE: const idDeclEntityDef *			meleeDef;	// cnicholson: This is setup in restore, so don't save it
	savefile->WriteFloat	( meleeDistance );

	// Zoom
	savefile->WriteInt				( zoomFov );
	savefile->WriteUserInterface	( zoomGui, true );
	savefile->WriteFloat			( zoomTime );

	// Lights
	for ( i = 0; i < WPLIGHT_MAX; i ++ ) {		
		savefile->WriteInt( lightHandles[i] );
		savefile->WriteRenderLight( lights[i] );
	}
	savefile->WriteVec3		( guiLightOffset );
	savefile->WriteInt		( muzzleFlashEnd );
	savefile->WriteInt		( muzzleFlashTime );
	savefile->WriteVec3		( muzzleFlashViewOffset );
	savefile->WriteVec3		( flashlightViewOffset );
	savefile->WriteBool		( flashlightOn );			// cnicholson: Added unsaved var
	savefile->WriteVec3		( flashlightViewOffset );	// cnicholson: Added unsaved var

	// Write ammo values
	savefile->WriteInt		( ammoType );
	savefile->WriteInt		( ammoRequired );
	savefile->WriteInt		( clipSize );
	savefile->WriteInt		( ammoClip );
	savefile->WriteInt		( lowAmmo );
	savefile->WriteInt		( maxAmmo );

	// multiplayer
 	savefile->WriteInt		( clipPredictTime );	// TOSAVE: Save MP value?

	// View 
	savefile->WriteVec3		( playerViewOrigin );
	savefile->WriteMat3		( playerViewAxis );

	savefile->WriteVec3		( viewModelOrigin );
	savefile->WriteMat3		( viewModelAxis );
	savefile->WriteAngles	( viewModelAngles );
	savefile->WriteVec3		( viewModelOffset );	// cnicholson: Added unsaved var

	// Offsets
	savefile->WriteInt		( weaponAngleOffsetAverages );
	savefile->WriteFloat	( weaponAngleOffsetScale );
	savefile->WriteFloat	( weaponAngleOffsetMax );
	savefile->WriteFloat	( weaponOffsetTime );
	savefile->WriteFloat	( weaponOffsetScale );

	savefile->WriteString	( icon );
	savefile->WriteBool		( isStrogg );

	// TOSAVE: idDict							spawnArgs;

	// TOSAVE: idEntityPtr<rvViewWeapon>		viewModel;			// cnicholson: Setup in restore, no need to save
	// TOSAVE: idAnimator*						viewAnimator;
	// TOSAVE: idEntityPtr<idAnimatedEntity>	worldModel;			// cnicholson: Setup in restore, no need to save
	// TOSAVE: idAnimator*						worldAnimator;
	// TOSAVE: const idDeclEntityDef*			weaponDef;
	// TOSAVE: idScriptObject*					scriptObject;
	savefile->WriteObject	( owner );
	savefile->WriteInt		( weaponIndex );	// cnicholson: Added unsaved var
	savefile->WriteInt		( mods );			// cnicholson: Added unsaved var

	savefile->WriteFloat	( viewModelForeshorten );

	stateThread.Save( savefile );

	for ( i = 0; i < ANIM_NumAnimChannels; i++ ) {
		savefile->WriteInt( animDoneTime[i] );
	}

	savefile->WriteInt		( methodOfDeath );	// cnicholson: Added unsaved var
}

/*
================
rvWeapon::Restore
================
*/
void rvWeapon::Restore ( idRestoreGame *savefile ) {
	int						i;
	int						packedStateFlags;
	int						packedWeaponFlags;
	const idDeclEntityDef*	def;

	// General
	if ( savefile->GetOpenQ4SaveGameCompatibilityVersion() >= OPENQ4_SAVEGAME_TYPED_COMPATIBILITY_VERSION ) {
		savefile->ReadInt( packedStateFlags );
		wsfl.attack = ( packedStateFlags & BIT( 0 ) ) != 0;
		wsfl.reload = ( packedStateFlags & BIT( 1 ) ) != 0;
		wsfl.netReload = ( packedStateFlags & BIT( 2 ) ) != 0;
		wsfl.netEndReload = ( packedStateFlags & BIT( 3 ) ) != 0;
		wsfl.raiseWeapon = ( packedStateFlags & BIT( 4 ) ) != 0;
		wsfl.lowerWeapon = ( packedStateFlags & BIT( 5 ) ) != 0;
		wsfl.flashlight = ( packedStateFlags & BIT( 6 ) ) != 0;
		wsfl.zoom = ( packedStateFlags & BIT( 7 ) ) != 0;

		savefile->ReadInt( packedWeaponFlags );
		wfl.attackAltHitscan = ( packedWeaponFlags & BIT( 0 ) ) != 0;
		wfl.attackHitscan = ( packedWeaponFlags & BIT( 1 ) ) != 0;
		wfl.hide = ( packedWeaponFlags & BIT( 2 ) ) != 0;
		wfl.disabled = ( packedWeaponFlags & BIT( 3 ) ) != 0;
		wfl.hasBloodSplat = ( packedWeaponFlags & BIT( 4 ) ) != 0;
		wfl.silent_fire = ( packedWeaponFlags & BIT( 5 ) ) != 0;
		wfl.zoomHideCrosshair = ( packedWeaponFlags & BIT( 6 ) ) != 0;
		wfl.flashlightOn = ( packedWeaponFlags & BIT( 7 ) ) != 0;
		wfl.hasWindupAnim = ( packedWeaponFlags & BIT( 8 ) ) != 0;
	} else {
		savefile->Read( &wsfl, sizeof( wsfl ) );
		savefile->Read( &wfl, sizeof( wfl ) );
	}

	// Read cached joints
	savefile->ReadJoint		( barrelJointView );
	savefile->ReadJoint		( flashJointView );
	savefile->ReadJoint		( ejectJointView );
	savefile->ReadJoint		( guiLightJointView );
	savefile->ReadJoint		( flashlightJointView );

	savefile->ReadJoint		( flashJointWorld );
	savefile->ReadJoint		( ejectJointWorld );
	savefile->ReadJoint		( flashlightJointWorld );

	savefile->ReadInt		( (int&)status );
	savefile->ReadInt		( lastAttack );

	// Hide / Show
	savefile->ReadInt		( hideTime );
 	savefile->ReadFloat		( hideDistance );
 	savefile->ReadInt		( hideStartTime );
	savefile->ReadFloat		( hideStart );
	savefile->ReadFloat		( hideEnd );
	savefile->ReadFloat		( hideOffset );

	// Read attack related values
	savefile->ReadVec3		( pushVelocity );
	savefile->ReadInt		( kick_endtime );
	savefile->ReadInt		( muzzle_kick_time );
	savefile->ReadInt		( muzzle_kick_maxtime );
	savefile->ReadAngles	( muzzle_kick_angles );
	savefile->ReadVec3		( muzzle_kick_offset );
	savefile->ReadVec3		( muzzleOrigin );
	savefile->ReadMat3		( muzzleAxis );
	savefile->ReadFloat		( muzzleOffset );
	projectileEnt.Restore ( savefile );
	savefile->ReadVec3		( ejectOffset );	// cnicholson: Added unrestored var

	savefile->ReadInt		( fireRate );
	savefile->ReadFloat		( spread );
	nextAttackTime = 0;

	// Attack Alt Def
	attackAltDict.Clear( );
	wfl.attackAltHitscan = false;
	def = gameLocal.FindEntityDef( spawnArgs.GetString( "def_altprojectile" ), false );
	if ( def ) {
		attackAltDict = def->dict;
	} else {
		def = gameLocal.FindEntityDef( spawnArgs.GetString( "def_althitscan" ), false );
		if ( def ) {
			attackAltDict = def->dict;
			wfl.attackAltHitscan = true;
		}
	}

	// Attack def
	attackDict.Clear( );
	def = gameLocal.FindEntityDef( spawnArgs.GetString( "def_projectile" ), false );
	wfl.attackHitscan = false;
	if ( def ) {
		attackDict = def->dict;
	} else {
		def = gameLocal.FindEntityDef( spawnArgs.GetString( "def_hitscan" ), false );
		if ( def ) {
			attackDict = def->dict;
			wfl.attackHitscan = true;
		}
	}

	// Brass Def
	def = gameLocal.FindEntityDef( spawnArgs.GetString( "def_ejectBrass" ), false );
	if ( def ) {
		brassDict = def->dict;
	} else {
		brassDict.Clear();
	}

	// Melee Def
	meleeDef = gameLocal.FindEntityDef( spawnArgs.GetString( "def_melee" ), false );
	savefile->ReadFloat( meleeDistance );

	// Zoom
	savefile->ReadInt			( zoomFov );
	savefile->ReadUserInterface	( zoomGui, &spawnArgs );
	zoomGuiRequested.Clear();
	savefile->ReadFloat			( zoomTime );

	// Lights
	for ( i = 0; i < WPLIGHT_MAX; i ++ ) {
		// Saved handles only describe presence; cleanup must own current renderer IDs.
		int savedLightHandle;
		savefile->ReadInt( savedLightHandle );
		savefile->ReadRenderLight( lights[i] );
		if ( i == WPLIGHT_FLASHLIGHT || i == WPLIGHT_FLASHLIGHT_WORLD ) {
			// openQ4: a save written under an older gate keeps a shadowless
			// flashlight; follow the current setting instead
			lights[i].noShadows = !G_FlashlightShadowsEnabled();
		}
		if ( savedLightHandle != -1 ) {
			//get the handle again as it's out of date after a restore!
			rvNormalizeProjectedRenderLight( lights[i], owner ? owner->GetName() : weaponDef->GetName(), "weapon-restored-light" );
			lightHandles[i] = gameRenderWorld->AddLightDef ( &lights[i] );
		}
	}
	savefile->ReadVec3		( guiLightOffset );
	savefile->ReadInt		( muzzleFlashEnd );
	savefile->ReadInt		( muzzleFlashTime );
	savefile->ReadVec3		( muzzleFlashViewOffset );
	savefile->ReadVec3		( flashlightViewOffset );
	savefile->ReadBool		( flashlightOn );			// cnicholson: Added unrestored var
	savefile->ReadVec3		( flashlightViewOffset );	// cnicholson: Added unrestored var

	// Read the ammo values
	savefile->ReadInt		( (int&)ammoType );
	savefile->ReadInt		( ammoRequired );
	savefile->ReadInt		( clipSize );
	savefile->ReadInt		( ammoClip );
	savefile->ReadInt		( lowAmmo );
	savefile->ReadInt		( maxAmmo );

	// multiplayer
 	savefile->ReadInt		( clipPredictTime );		// TORESTORE: Restore MP value?

	// View 
	savefile->ReadVec3		( playerViewOrigin );
	savefile->ReadMat3		( playerViewAxis );

	savefile->ReadVec3		( viewModelOrigin );
	savefile->ReadMat3		( viewModelAxis );
	savefile->ReadAngles	( viewModelAngles );
	savefile->ReadVec3		( viewModelOffset );	// cnicholson: Added unrestored var
	ResetPresentationViewModelState();

	// Offsets
	savefile->ReadInt		( weaponAngleOffsetAverages );
	savefile->ReadFloat		( weaponAngleOffsetScale );
	savefile->ReadFloat		( weaponAngleOffsetMax );
	savefile->ReadFloat		( weaponOffsetTime );
	savefile->ReadFloat		( weaponOffsetScale );

	savefile->ReadString	( icon );
	savefile->ReadBool		( isStrogg );

	// TORESTORE: idDict							spawnArgs;

	// TORESTORE: idAnimator*						viewAnimator;
	// TORESTORE: idAnimator*						worldAnimator;
	// TORESTORE: const idDeclEntityDef*			weaponDef;
	// TORESTORE: idScriptObject*					scriptObject;

	// Entities
	savefile->ReadObject( owner );
	viewModel = owner->GetWeaponViewModel ( );
	worldModel = owner->GetWeaponWorldModel ( );

	savefile->ReadInt		( weaponIndex );	// cnicholson: Added unrestored var
	savefile->ReadInt		( mods );			// cnicholson: Added unrestored var

	savefile->ReadFloat		( viewModelForeshorten );

	stateThread.Restore( savefile, this );

	for ( i = 0; i < ANIM_NumAnimChannels; i++ ) {
		savefile->ReadInt( animDoneTime[i] );
	}
	
	savefile->ReadInt		( methodOfDeath );	// cnicholson: Added unrestored var

#ifdef _XENON
	aimAssistFOV = spawnArgs.GetFloat( "aimAssistFOV", "10.0f" );
#endif	
}

/***********************************************************************

	State control/player interface

***********************************************************************/

/*
================
rvWeapon::Hide
================
*/
void rvWeapon::Hide( void ) {
 	muzzleFlashEnd = 0;

	if ( viewModel ) {
		viewModel->FreeVRArmsDef();
		viewModel->Hide();
	}
	if ( worldModel ) {
		worldModel->Hide ( );
	}

	// Stop flashlight and gui lights
	FreeLight ( WPLIGHT_GUI );
	FreeLight ( WPLIGHT_FLASHLIGHT );
	FreeLight ( WPLIGHT_FLASHLIGHT_WORLD );
}

/*
================
rvWeapon::Show
================
*/
void rvWeapon::Show ( void ) {
	if ( viewModel ) {
		viewModel->Show();
	}
	if ( worldModel ) {
		worldModel->Show();
	}
}

/*
================
rvWeapon::IsHidden
================
*/
bool rvWeapon::IsHidden( void ) const {
	return !viewModel || viewModel->IsHidden();
}

/*
================
rvWeapon::HideWorldModel
================
*/
void rvWeapon::HideWorldModel ( void ) {
	if ( worldModel ) {
		worldModel->Hide();
	}
}

/*
================
rvWeapon::ShowWorldModel
================
*/
void rvWeapon::ShowWorldModel ( void ) {
	if ( worldModel ) {
		worldModel->Show();
	}
}


/*
================
rvWeapon::LowerWeapon
================
*/
void rvWeapon::LowerWeapon( void ) {
	if ( !wfl.hide ) {
		hideStart	= 0.0f;
		hideEnd		= hideDistance;
 		if ( gameLocal.time - hideStartTime < hideTime ) {
 			hideStartTime = gameLocal.time - ( hideTime - ( gameLocal.time - hideStartTime ) );
   		} else {
 			hideStartTime = gameLocal.time;
		}
		wfl.hide = true;
	}
}

/*
================
rvWeapon::RaiseWeapon
================
*/
void rvWeapon::RaiseWeapon( void ) {
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	viewModel->Show();

	if ( forceGUIReload ) {
 		forceGUIReload = false;
 		int ammo = AmmoInClip();
 		for ( int g = 0; g < MAX_RENDERENTITY_GUI && viewModel->GetRenderEntity()->gui[g]; g ++ ) {
			idUserInterface* gui = viewModel->GetRenderEntity()->gui[g];
 			if ( gui ) {
				gui->SetStateInt ( "player_ammo", ammo );
				
				if ( ClipSize ( ) ) {
					gui->SetStateFloat ( "player_ammopct", (float)ammo / (float)ClipSize() );
					gui->SetStateInt ( "player_clip_size", ClipSize() );
				} else { 
					gui->SetStateFloat ( "player_ammopct", maxAmmo > 0 ? (float)ammo / (float)maxAmmo : 0.0f );
					gui->SetStateInt ( "player_clip_size", maxAmmo );
				}
				gui->SetStateInt ( "player_cachedammo", ammo );
				gui->HandleNamedEvent ( "weapon_ammo" );
 			}
 		}
	}

	if ( wfl.hide ) {
 		hideStart	= hideDistance;
		hideEnd		= 0.0f;
 		if ( gameLocal.time - hideStartTime < hideTime ) {
 			hideStartTime = gameLocal.time - ( hideTime - ( gameLocal.time - hideStartTime ) );
   		} else {
 			hideStartTime = gameLocal.time;
		}
		wfl.hide = false;
	}
}

/*
================
rvWeapon::PutAway
================
*/
void rvWeapon::PutAway( void ) {
	wfl.hasBloodSplat  = false;
	wsfl.lowerWeapon   = true;

	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	viewModel->PostGUIEvent ( "weapon_lower" );
}

/*
================
rvWeapon::Raise
================
*/
void rvWeapon::Raise( void ) {
	wsfl.raiseWeapon = true;

	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	viewModel->PostGUIEvent ( "weapon_raise" );
}

/*
================
rvWeapon::Flashlight
================
*/
void rvWeapon::Flashlight ( void ) {
	wsfl.flashlight = true;
}

/*
================
rvWeapon::SetPushVelocity
================
*/
void rvWeapon::SetPushVelocity( const idVec3& _pushVelocity ) {
	pushVelocity = _pushVelocity;
}

/*
================
rvWeapon::Reload
NOTE: this is only for impulse-triggered reload, auto reload is scripted
================
*/
void rvWeapon::Reload( void ) {
	if ( OpenQ4_TurboWeaponReloadsDisabled() ) {
		wsfl.reload = false;
		return;
	}
	if ( clipSize ) {
		wsfl.reload = true;
	}
}

/*
================
rvWeapon::CancelReload
================
*/
void rvWeapon::CancelReload( void ) {
	wsfl.attack = true;
}

/*
================
rvWeapon::AutoReload
================
*/
bool rvWeapon::AutoReload ( void ) {
	assert( owner );

	if ( OpenQ4_TurboWeaponReloadsDisabled() ) {
		return false;
	}

 	// on a network client, never predict reloads of other clients. wait for the server
 	if ( gameLocal.isClient ) {
 		return false;
 	}
	return gameLocal.userInfo[ owner->entityNumber ].GetBool( "ui_autoReload" );
}

// Check inside each reload state as well as at its callers: a queued state
// or a save restored mid-reload can otherwise bypass Reload()/AutoReload().
bool rvWeapon::SkipReload( void ) {
	if ( !OpenQ4_TurboWeaponReloadsDisabled() ) {
		return false;
	}
	wsfl.reload = wsfl.netReload = wsfl.netEndReload = false;
	SetState( wsfl.lowerWeapon ? "Lower" : "Idle", 0 );
	return true;
}

/*
================
rvWeapon::NetReload
================
*/
void rvWeapon::NetReload ( void ) {
	assert( owner );
	if ( gameLocal.isServer ) {
		if ( !viewModel ) {
			common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
			return;
		}
		viewModel->ServerSendEvent( EVENT_RELOAD, NULL, false, -1 );
	}
}

/*
===============
rvWeapon::NetEndReload
===============
*/
void rvWeapon::NetEndReload ( void ) {
	assert( owner );
	if ( gameLocal.isServer ) {
		if ( !viewModel ) {
			common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
			return;
		}
		viewModel->ServerSendEvent( EVENT_ENDRELOAD, NULL, false, -1 );
	}
}   

/*
================
rvWeapon::SetStatus
================
*/
void rvWeapon::SetStatus ( weaponStatus_t _status ) {	
	status = _status;
	switch ( status ) {
		case WP_READY:			
			wsfl.raiseWeapon = false;
			if ( !viewModel ) {
				common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
				break;
			}
			viewModel->PostGUIEvent ( "weapon_ready" );
			break;
		case WP_OUTOFAMMO:
			wsfl.raiseWeapon = false;
			break;		
		case WP_RELOAD:
			if ( !viewModel ) {
				common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
				break;
			}
			viewModel->PostGUIEvent ( "weapon_reload" );
			break;
		case WP_HOLSTERED:
		case WP_RISING:
			wsfl.lowerWeapon = false;
		 	owner->WeaponRisingCallback();
			break;
		case WP_LOWERING:
			wsfl.raiseWeapon = false;
		 	owner->WeaponLoweringCallback();
			break;
	}
}

/*
================
rvWeapon::SetReadyState
================
*/
void rvWeapon::SetReadyState( void ) {
	RaiseWeapon();
	ExecuteState( "Idle" );
}

/*
================
rvWeapon::OwnerDied
================
*/
void rvWeapon::OwnerDied( void ) {

	CleanupWeapon();

	ExecuteState( "OwnerDied" );

	if ( viewModel ) {
		viewModel->StopSound( SCHANNEL_ANY, false );
		viewModel->StopAllEffects( );
		viewModel->FreeVRArmsDef();
		viewModel->Hide();
	}
	if ( worldModel ) {
		// openQ4: Hide() only drops the model def - bound client effects and sounds keep
		// running, and the world model is shown again on respawn with the dead weapon's
		// effects still attached.
		worldModel->StopSound( SND_CHANNEL_ANY, false );
		worldModel->StopAllEffects( );
		worldModel->Hide();
	}
}

/*
================
rvWeapon::BeginAttack
================
*/
void rvWeapon::BeginAttack( void ) {
	wsfl.attack = true;

	if ( status != WP_OUTOFAMMO ) {
		lastAttack = gameLocal.time;
	}
}

/*
================
rvWeapon::EndAttack
================
*/
void rvWeapon::EndAttack( void ) {
	wsfl.attack = false;
}

/*
================
rvWeapon::isReady
================
*/
bool rvWeapon::IsReady( void ) const {
	return !wfl.hide && ! ( gameLocal.time - hideStartTime < hideTime ) && ( viewModel && !viewModel->IsHidden()) && ( ( status == WP_READY ) || ( status == WP_OUTOFAMMO ) );
}

/*
================
rvWeapon::IsReloading
================
*/
bool rvWeapon::IsReloading( void ) const {
	return ( status == WP_RELOAD );
}

/*
================
rvWeapon::IsHolstered
================
*/
bool rvWeapon::IsHolstered( void ) const {
	return ( status == WP_HOLSTERED );
}

/*
================
rvWeapon::ShowCrosshair
================
*/
bool rvWeapon::ShowCrosshair( void ) const {
	if ( owner->IsZoomed ( ) && zoomGui && wfl.zoomHideCrosshair ) {
		return false;
	}
	return !( status == WP_HOLSTERED );
}

/*
=====================
rvWeapon::CanDrop
=====================
*/
bool rvWeapon::CanDrop( void ) const {
	const char *classname = spawnArgs.GetString( "def_dropItem" );
	if ( !classname[ 0 ] ) {
		return false;
	}
	return true;
}

/*
=====================
rvViewWeapon::CanZoom
=====================
*/
bool rvWeapon::CanZoom( void ) const {
#ifdef _XENON
	// apparently a xenon specific bug in medlabs.
	return zoomFov != -1 && !IsHidden();
#else
	return zoomFov != -1;
#endif
}

/***********************************************************************

	Visual presentation

***********************************************************************/

/*
================
rvWeapon::MuzzleRise
================
*/
void rvWeapon::MuzzleRise( idVec3 &origin, idMat3 &axis ) {
	int			time;
	float		amount;
	idAngles	ang;
	idVec3		offset;

	// openQ4: the player-facing view weapon kick switch.  Gated here rather than
	// where the def values are read, so a change takes effect on the next shot
	// instead of the next weapon spawn.
	if ( !g_weaponMuzzleKick.GetBool() ) {
		return;
	}

	time = kick_endtime - gameLocal.time;
	if ( time <= 0 ) {
		return;
	}

	if ( muzzle_kick_maxtime <= 0 ) {
		return;
	}

	if ( time > muzzle_kick_maxtime ) {
		time = muzzle_kick_maxtime;
	}
	
	amount = ( float )time / ( float )muzzle_kick_maxtime;
	ang		= muzzle_kick_angles * amount;
	offset	= muzzle_kick_offset * amount;

	origin = origin - axis * offset;
	axis = ang.ToMat3() * axis;
}

/*
================
rvWeapon::UpdateFlashPosition
================
*/
void rvWeapon::UpdateMuzzleFlash ( void ) {
	// remove the muzzle flash light when it's done
	if ( gameLocal.time >= muzzleFlashEnd || !gameLocal.GetLocalPlayer() || !owner || gameLocal.GetLocalPlayer()->GetInstance() != owner->GetInstance() ) {
		FreeLight ( WPLIGHT_MUZZLEFLASH );
		FreeLight ( WPLIGHT_MUZZLEFLASH_WORLD );
		return;
	}

	renderLight_t& light	  = lights[WPLIGHT_MUZZLEFLASH];
	renderLight_t& lightWorld = lights[WPLIGHT_MUZZLEFLASH_WORLD];

	light.origin = playerViewOrigin + (playerViewAxis * muzzleFlashViewOffset);
	light.axis = playerViewAxis;

	// put the world muzzle flash on the end of the joint, no matter what
	GetGlobalJointTransform( false, flashJointWorld, lightWorld.origin, lightWorld.axis );

	UpdateLight ( WPLIGHT_MUZZLEFLASH );
	UpdateLight ( WPLIGHT_MUZZLEFLASH_WORLD );
}

/*
================
rvWeapon::UpdateFlashlight
================
*/
void rvWeapon::UpdateFlashlight ( void ) {
	// Turn flashlight off?
	if (! owner->IsFlashlightOn ( ) ) {
		FreeLight ( WPLIGHT_FLASHLIGHT );
		FreeLight ( WPLIGHT_FLASHLIGHT_WORLD );
		return;
	}

	renderLight_t& light	  = lights[WPLIGHT_FLASHLIGHT];
	renderLight_t& lightWorld = lights[WPLIGHT_FLASHLIGHT_WORLD];

	// the flash has an explicit joint for locating it
	GetGlobalJointTransform( true, flashlightJointView, light.origin, light.axis, flashlightViewOffset );
	const idVec3 jointOrigin = light.origin;

	// openQ4: be at least 8 units in front of a solid, and never past one. Retail
	// only looked 8 units back from the joint along the view, so a gun held into
	// a wall, or a thin door or panel beside it, put the light behind the
	// surface: the far side lit up and the wall in front stayed dark. Trace from
	// the eye instead, which the player's bounds keep clear of walls.
	light.origin = rvKeepCarriedLightOnHolderSide( owner, playerViewOrigin, jointOrigin, light.axis[0], 8.0f, MASK_SHOT_BOUNDINGBOX );
	presentationFlashlightBackoff = light.origin - jointOrigin;

	// put the world flashlight on the end of the world joint, kept on the same
	// side of the wall as the player's eye
	if ( flashlightJointWorld != INVALID_JOINT ) {
		GetGlobalJointTransform( false, flashlightJointWorld, lightWorld.origin, lightWorld.axis );
		lightWorld.origin = rvKeepCarriedLightOnHolderSide( owner, playerViewOrigin, lightWorld.origin, lightWorld.axis[0], 8.0f, MASK_SHOT_BOUNDINGBOX );
	} else {
		lightWorld.origin = playerViewOrigin + playerViewAxis[0] * 20.0f;
		lightWorld.axis = playerViewAxis;
	}

	UpdateLight ( WPLIGHT_FLASHLIGHT );
	UpdateLight ( WPLIGHT_FLASHLIGHT_WORLD );
}

/*
================
rvWeapon::MuzzleFlash
================
*/
void rvWeapon::MuzzleFlash ( void ) {
	renderLight_t& light	  = lights[WPLIGHT_MUZZLEFLASH];
	renderLight_t& lightWorld = lights[WPLIGHT_MUZZLEFLASH_WORLD];

	if ( !g_muzzleFlash.GetBool() ) {
		return;
	}
	if ( g_perfTest_weaponNoFX.GetBool() ) {
		return;
	}

// openQ4 BEGIN
	// Classic Quake II/III muzzle flash: a short, wide world dlight at the
	// barrel rather than a second view light.  It is raised before the
	// authored flash bails out below, so a weapon that carries no flash light
	// of its own still lights the room when it fires.
	{
		idVec3 classicOrigin;
		idMat3 classicAxis;
		if ( !GetGlobalJointTransform( false, flashJointWorld, classicOrigin, classicAxis ) ) {
			classicOrigin = playerViewOrigin + playerViewAxis[0] * 16.0f;
		}
		const bool classicShadows = MuzzleFlashCastsShadows();
		G_ClassicMuzzleFlash( spawnArgs, classicOrigin,
			classicShadows ? ( WPLIGHT_MUZZLEFLASH + 1 ) * 100 + owner->entityNumber : 0, classicShadows );
	}
// openQ4 END

	if ( flashJointView == INVALID_JOINT || !light.lightRadius[0] ) {
		return;
	}

	if ( viewModel ) {
		// these will be different each fire
		light.shaderParms[ SHADERPARM_TIMEOFFSET ]	= -MS2SEC( gameLocal.time );
		light.shaderParms[ SHADERPARM_DIVERSITY ]	= viewModel->GetRenderEntity()->shaderParms[ SHADERPARM_DIVERSITY ];
		light.noShadows = !MuzzleFlashCastsShadows();

		lightWorld.shaderParms[ SHADERPARM_TIMEOFFSET ]	= -MS2SEC( gameLocal.time );
		lightWorld.shaderParms[ SHADERPARM_DIVERSITY ]	= viewModel->GetRenderEntity()->shaderParms[ SHADERPARM_DIVERSITY ];
		lightWorld.noShadows = light.noShadows;

		// the light will be removed at this time
		muzzleFlashEnd = gameLocal.time + muzzleFlashTime;
	} else {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
	}
	UpdateMuzzleFlash ( );
}


/*
================
rvWeapon::UpdateGUI
================
*/
void rvWeapon::UpdateGUI( void ) {
	OpenQ4_UpdateScopeGui( zoomGui, zoomGuiRequested, spawnArgs );
	idUserInterface* gui;
	
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	gui = viewModel->GetRenderEntity()->gui[0];
	if ( !gui ) {
		// openQ4: nothing can receive these. The blaster, gauntlet, grenade launcher,
		// lightning gun and dark matter gun have no view GUI, and the next weapon that
		// has one posts its own weapon_init. Retail kept them, so the queue grew with
		// every shot and switch and was written into every save (#192).
		viewModel->pendingGUIEvents.Clear();
		return;
	}
	if ( status == WP_HOLSTERED ) {
		return;
	}
	int g;
for ( g = 0; g < MAX_RENDERENTITY_GUI && viewModel->GetRenderEntity()->gui[g]; g ++ ) {
	gui = viewModel->GetRenderEntity()->gui[g];

   	if ( gameLocal.localClientNum != owner->entityNumber ) {
		// if updating the hud for a followed client
		idPlayer *p = gameLocal.GetLocalPlayer();
		if ( !p ) {
			return;
		}
		if ( !p->spectating || p->spectator != owner->entityNumber ) {
			return;
		}
	}

	int ammo = AmmoInClip();
	if ( ammo >= 0 ) {
		// show remaining ammo
		if ( gui->State().GetInt ( "player_cachedammo", "-1") != ammo ) {
			gui->SetStateInt ( "player_ammo", ammo );
			
			if ( ClipSize ( ) ) {
				gui->SetStateFloat ( "player_ammopct", (float)ammo / (float)ClipSize() );
				gui->SetStateInt ( "player_clip_size", ClipSize() );
			} else { 
				gui->SetStateFloat ( "player_ammopct", maxAmmo > 0 ? (float)ammo / (float)maxAmmo : 0.0f );
				gui->SetStateInt ( "player_clip_size", maxAmmo );
			}
			gui->SetStateInt ( "player_cachedammo", ammo );
			gui->HandleNamedEvent ( "weapon_ammo" );
		}	
	}	

//		viewModel->GetRenderEntity()->gui[g]->SetStateInt ( "player_clip_size", ClipSize() );
}
	for ( int i = 0; i < viewModel->pendingGUIEvents.Num(); i ++ ) {
		gui->HandleNamedEvent( viewModel->pendingGUIEvents[i] );
	}
	viewModel->pendingGUIEvents.Clear();
}

/*
================
rvWeapon::UpdateCrosshairGUI
================
*/
void rvWeapon::UpdateCrosshairGUI( idUserInterface* gui ) const {	
// RAVEN BEGIN
// cnicholson: Added support for universal crosshair

	// COMMENTED OUT until Custom crosshair GUI is implemented.
	if ( g_crosshairCustom.GetBool() ) {										// If there's a custom crosshair, use it.
		const char *crosshairName = g_crosshairCustomFile.GetString();
		gui->SetStateString( "crossImage", crosshairName );

		const idMaterial *material = declManager->FindMaterial( crosshairName );
		if ( material ) {
			material->SetSort( SS_GUI );
		}			
	} else {
		const char *crosshairName = spawnArgs.GetString( "mtr_crosshair" );
		gui->SetStateString( "crossImage", crosshairName );

		const idMaterial *material = declManager->FindMaterial( crosshairName );
		if ( material ) {
			material->SetSort( SS_GUI );
		}			
	}

// Original Block
	//gui->SetStateString ( "crossImage", spawnArgs.GetString ( "mtr_crosshair" ) );
// RAVEN END
	// openQ4: the animated crosshair draws the design itself, so the GUI's
	// copy of it goes transparent while its windows keep choosing the cursor.
	// Looked up from the weapon's signals: a weapon can wear a design of its
	// own in place of the picture it names.
	crosshairSignals_t signals;
	GetCrosshairSignals( signals );
	gui->SetStateString( "crossColor", rvAnimatedCrosshair::CursorColor( signals ) );
	gui->SetStateInt( "crossOffsetX", spawnArgs.GetInt( "crosshairOffsetX", "0" ) );
	gui->SetStateInt( "crossOffsetY", spawnArgs.GetInt( "crosshairOffsetY", "0" ) );
 	gui->StateChanged( gameLocal.time );
}

/*
================
rvWeapon::GetCrosshairSignals

openQ4: presentation only.  Read on drawn frames by the animated crosshair;
nothing here is saved, sent or fed back into the weapon.
================
*/
void rvWeapon::GetCrosshairSignals( crosshairSignals_t &signals ) const {
	signals.design = g_crosshairCustom.GetBool() ? g_crosshairCustomFile.GetString() : spawnArgs.GetString( "mtr_crosshair" );
	if ( !g_crosshairCustom.GetBool() ) {
		signals.weaponClass = ( weaponDef != NULL ) ? weaponDef->GetName() : "";
		signals.weaponDesign = spawnArgs.GetString( "animatedCrosshair" );
	}
	signals.weaponKey = ( owner != NULL ) ? owner->GetCurrentWeapon() + 1 : 0;
	signals.raised = !wfl.hide && ( status == WP_READY || status == WP_OUTOFAMMO || status == WP_RELOAD || status == WP_FLASHLIGHT );
	signals.rising = !wfl.hide && status == WP_RISING;
	signals.firing = wsfl.attack && status == WP_READY;
	signals.reloading = ( status == WP_RELOAD );
	signals.empty = ( status == WP_OUTOFAMMO );
	signals.zoomed = ( owner != NULL ) && owner->IsZoomed();
	signals.nextAttackTime = nextAttackTime;
	signals.clip = ( clipSize > 0 ) ? ammoClip : -1;
	signals.clipSize = clipSize;
	GetCrosshairDetail( signals );
}

/*
================
rvWeapon::ForeshortenAxis
================
*/
idMat3 rvWeapon::ForeshortenAxis( const idMat3& axis ) const {
	// openQ4 VR: a gun held in the hand keeps its true proportions, scaled from
	// the half life size the flat screen's view models are built at to match
	// the player's own hands (vr_weaponScale)
	if ( owner != NULL && owner->IsVRHandAiming() ) {
		return axis * owner->GetVRWeaponScale();
	}
	return idMat3( axis[0] * viewModelForeshorten, axis[1], axis[2] );
}

/*
================
rvWeapon::GetAngleOffsets
================
*/
void rvWeapon::GetAngleOffsets ( int *average, float *scale, float *max ) {
	*average = weaponAngleOffsetAverages;
	*scale = weaponAngleOffsetScale;
	*max = weaponAngleOffsetMax;
}

/*
================
rvWeapon::GetTimeOffsets
================
*/
void rvWeapon::GetTimeOffsets ( float *time, float *scale ) {
	*time = weaponOffsetTime;
	*scale = weaponOffsetScale;
}

/*
================
rvWeapon::GetGlobalJointTransform

This returns the offset and axis of a weapon bone in world space, suitable for attaching models or lights
================
*/
bool rvWeapon::GetGlobalJointTransform ( bool view, const jointHandle_t jointHandle, idVec3 &origin, idMat3 &axis, const idVec3& offset ) {
	if ( view) {
		// view model
		if ( viewModel &&
			 ( viewAnimator->GetPresentationJointTransform( jointHandle, origin, axis ) ||
			   viewAnimator->GetJointTransform( jointHandle, gameLocal.time, origin, axis ) ) ) {
			origin = offset * axis + origin;
			origin = origin * ForeshortenAxis(viewModelAxis) + viewModelOrigin;
			axis = axis * viewModelAxis;
			return true;
		}
	} else {
		// world model
		if ( worldModel && worldAnimator->GetJointTransform( jointHandle, gameLocal.time, origin, axis ) ) {
			origin = offset * axis + origin;
			origin = worldModel->GetPhysics()->GetOrigin() + origin * worldModel->GetPhysics()->GetAxis();
			axis = axis * worldModel->GetPhysics()->GetAxis();
			return true;
		}
	}
	origin = viewModelOrigin + offset * viewModelAxis;
	axis   = viewModelAxis;
	return false;
}

/***********************************************************************

	Ammo

***********************************************************************/

/*
================
rvWeapon::GetAmmoIndexForName
================
*/
int rvWeapon::GetAmmoIndexForName( const char *ammoname ) {
	int num;
	const idDict *ammoDict;

	assert( ammoname );

	ammoDict = gameLocal.FindEntityDefDict( "ammo_types", false );
	if ( !ammoDict ) {
		gameLocal.Error( "Could not find entity definition for 'ammo_types'\n" );
	}

	if ( !ammoname[ 0 ] ) {
		return 0;
	}

	if ( !ammoDict->GetInt( ammoname, "-1", num ) ) {
		gameLocal.Error( "Unknown ammo type '%s'", ammoname );
	}

	if ( ( num < 0 ) || ( num >= MAX_AMMOTYPES ) ) {
		gameLocal.Error( "Ammo type '%s' value out of range.  Maximum ammo types is %d.\n", ammoname, MAX_AMMOTYPES );
	}

	return num;
}

/*
================
rvWeapon::IsAmmoTypeDeclared

openQ4: whether GetAmmoIndexForName would accept ammoname, asked without the
error. A game's ammo_types need not hold every ammo the loaded defs name: The
Awakening's gives Quake 4's ammo_napalmgun slot to its own weapons. With no
ammo_types at all there is nothing to judge by, so the answer is yes.
================
*/
bool rvWeapon::IsAmmoTypeDeclared( const char *ammoname ) {
	if ( ammoname == NULL || !ammoname[ 0 ] ) {
		return true;
	}
	const idDict *ammoDict = gameLocal.FindEntityDefDict( "ammo_types", false );
	if ( !ammoDict ) {
		return true;
	}
	int num;
	return ammoDict->GetInt( ammoname, "-1", num ) && num >= 0 && num < MAX_AMMOTYPES;
}

/*
================
rvWeapon::GetAmmoNameForNum
================
*/
const char* rvWeapon::GetAmmoNameForIndex( int index ) {
	int i;
	int num;
	const idDict *ammoDict;
	const idKeyValue *kv;
	char text[ 32 ];

	ammoDict = gameLocal.FindEntityDefDict( "ammo_types", false );
	if ( !ammoDict ) {
		gameLocal.Error( "Could not find entity definition for 'ammo_types'\n" );
	}

	sprintf( text, "%d", index );

	num = ammoDict->GetNumKeyVals();
	for( i = 0; i < num; i++ ) {
		kv = ammoDict->GetKeyVal( i );
		if ( kv->GetValue() == text ) {
			return kv->GetKey();
		}
	}

	return NULL;
}

/*
================
rvWeapon::TotalAmmoCount
================
*/
int rvWeapon::TotalAmmoCount ( void ) const {
	return owner->inventory.HasAmmo( ammoType, 1 );
}

/*
================
rvWeapon::AmmoAvailable
================
*/
int rvWeapon::AmmoAvailable( void ) const {
	if ( owner ) {
		return owner->inventory.HasAmmo( ammoType, ammoRequired );
	} else {
		return 0;
	}
}

/*
================
rvWeapon::AmmoInClip
================
*/
int rvWeapon::AmmoInClip( void ) const {
	if ( OpenQ4_TurboWeaponReloadsDisabled() ) {
		return AmmoAvailable();
	}
	if ( !clipSize ) {
		return AmmoAvailable();
	}
	return ammoClip;
}

/*
================
rvWeapon::ResetAmmoClip
================
*/
void rvWeapon::ResetAmmoClip( void ) {
	ammoClip = -1;
}

/*
================
rvWeapon::GetAmmoType
================
*/
int rvWeapon::GetAmmoType( void ) const {
	return ammoType;
}

/*
================
rvWeapon::ClipSize
================
*/
int	rvWeapon::ClipSize( void ) const {
	if ( OpenQ4_TurboWeaponReloadsDisabled() ) {
		return 0;
	}
	return clipSize;
}

/*
================
rvWeapon::LowAmmo
================
*/
int	rvWeapon::LowAmmo() const {
	return lowAmmo;
}

/*
================
rvWeapon::AmmoRequired
================
*/
int	rvWeapon::AmmoRequired( void ) const {
	return ammoRequired;
}

/*
================
rvWeapon::SetClip
================
*/
void rvWeapon::SetClip ( int amount ) {
	ammoClip = amount;
	if ( amount < 0 ) {
		ammoClip = 0;
	} else if ( amount > clipSize ) {
		ammoClip = clipSize;
	}
	
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	viewModel->PostGUIEvent ( "weapon_ammo" );
	if ( ammoClip == 0 && AmmoAvailable() == 0 ) {
		viewModel->PostGUIEvent ( "weapon_noammo" );
	}
}

/*
================
rvWeapon::UseAmmo
================
*/
void rvWeapon::UseAmmo( int amount ) {
	owner->inventory.UseAmmo( ammoType, amount * ammoRequired );
	if ( clipSize && ammoRequired && !OpenQ4_TurboWeaponReloadsDisabled() ) {
		ammoClip -= ( amount * ammoRequired );
		if ( ammoClip < 0 ) {
			ammoClip = 0;
		}
	}
}

/*
================
rvWeapon::AddToClip
================
*/
void rvWeapon::AddToClip ( int amount ) {
	int ammoAvail;

 	if ( gameLocal.isClient ) {
 		return;
 	}

	ammoClip += amount;
	if ( ammoClip > clipSize ) {
		ammoClip = clipSize;
	}

	ammoAvail = owner->inventory.HasAmmo( ammoType, ammoRequired );
	if ( ammoAvail > 0 && ammoClip > ammoAvail ) {
		ammoClip = ammoAvail;
	}

	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	viewModel->PostGUIEvent ( "weapon_ammo" );
	if ( ammoClip == 0 && AmmoAvailable() == 0 ) {
		viewModel->PostGUIEvent ( "weapon_noammo" );
	}
}

/***********************************************************************

	Attack

***********************************************************************/


/*
================
rvWeapon::Attack
================
*/
void rvWeapon::Attack( bool altAttack, int num_attacks, float spread, float fuseOffset, float power ) {
	idVec3 muzzleOrigin;
	idMat3 muzzleAxis;
	
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	if ( viewModel->IsHidden() ) {
		return;
	}

	// avoid all ammo considerations on an MP client
	if ( !gameLocal.isClient ) {
		// check if we're out of ammo or the clip is empty
		const bool noReload = OpenQ4_TurboWeaponReloadsDisabled();
		int ammoAvail = owner->inventory.HasAmmo( ammoType, ammoRequired );
		if ( !ammoAvail || ( !noReload && ( clipSize != 0 ) && ( ammoClip <= 0 ) ) ) {
			return;
		}

		owner->inventory.UseAmmo( ammoType, ammoRequired );
		if ( clipSize && ammoRequired && !noReload ) {
 			clipPredictTime = gameLocal.time;	// mp client: we predict this. mark time so we're not confused by snapshots
			ammoClip -= 1;
		}

		// wake up nearby monsters
		if ( !wfl.silent_fire ) {
			gameLocal.AlertAI( owner );
		}
	}

	// set the shader parm to the time of last projectile firing,
	// which the gun material shaders can reference for single shot barrel glows, etc
	viewModel->SetShaderParm ( SHADERPARM_DIVERSITY, gameLocal.random.CRandomFloat() );
	viewModel->SetShaderParm ( SHADERPARM_TIMEOFFSET, -MS2SEC( gameLocal.realClientTime ) );

	if ( worldModel.GetEntity() ) {
		worldModel->SetShaderParm( SHADERPARM_DIVERSITY, viewModel->GetRenderEntity()->shaderParms[ SHADERPARM_DIVERSITY ] );
		worldModel->SetShaderParm( SHADERPARM_TIMEOFFSET, viewModel->GetRenderEntity()->shaderParms[ SHADERPARM_TIMEOFFSET ] );
	}

	// calculate the muzzle position
	if ( barrelJointView != INVALID_JOINT && spawnArgs.GetBool( "launchFromBarrel" ) ) {
		// there is an explicit joint for the muzzle
		GetGlobalJointTransform( true, barrelJointView, muzzleOrigin, muzzleAxis );
	} else {
		// go straight out of the view
		muzzleOrigin = playerViewOrigin;
		muzzleAxis = playerViewAxis;		
		muzzleOrigin += playerViewAxis[0] * muzzleOffset;
	}
	// openQ4 VR: a gun in the hand has its muzzle ahead of the hand, which
	// may be right up against a wall: a shot from there started on the far
	// side. The muzzle stays short of whatever lies between it and the hand,
	// as GetVRAimOrigin keeps the hand short of what lies between it and the eye.
	const bool vrHandShot = owner->IsVRHandAiming() && !gameLocal.isMultiplayer;
	bool vrShotCleared = false;
	if ( vrHandShot ) {
		// single player: from the body's eye through the hand, stopped by what
		// this shot stops at (a projectile's own launch is cleared again with
		// its clip model in LaunchProjectiles)
		vrShotCleared = owner->ClearVRShot( owner->firstPersonViewOrigin, playerViewOrigin, muzzleOrigin, GetVRShotClipMask( altAttack ) );
	} else if ( owner->IsVRHandAiming() ) {
		trace_t clearance;
		gameLocal.TracePoint( owner, clearance, playerViewOrigin, muzzleOrigin, MASK_SHOT_RENDERMODEL, owner );
		if ( clearance.fraction < 1.0f ) {
			muzzleOrigin = playerViewOrigin + ( clearance.endpos - playerViewOrigin ) * 0.9f;
		}
	}
	if ( vrHandShot && ( altAttack ? wfl.attackAltHitscan : wfl.attackHitscan ) ) {
		rvWeapon_LogVRShot( owner, "hitscan", vrShotCleared, muzzleOrigin, playerViewAxis[ 0 ], MASK_SHOT_RENDERMODEL );
	}

	// add some to the kick time, incrementally moving repeat firing weapons back
	if ( kick_endtime < gameLocal.realClientTime ) {
		kick_endtime = gameLocal.realClientTime;
	}
	kick_endtime += muzzle_kick_time;
	if ( kick_endtime > gameLocal.realClientTime + muzzle_kick_maxtime ) {
		kick_endtime = gameLocal.realClientTime + muzzle_kick_maxtime;
	}

	// add the muzzleflash
	MuzzleFlash();

	// openQ4 VR: each shot kicks the weapon hand, a spread of pellets harder
	owner->VRVibrate( true, false, Min( 1.0f, 0.5f + 0.05f * static_cast<float>( num_attacks ) ), 40 );

	// quad damage overlays a sound
	if ( owner->PowerUpActive( POWERUP_QUADDAMAGE ) ) {
		viewModel->StartSound( "snd_quaddamage", SND_CHANNEL_VOICE, 0, false, NULL );
	}

	// Muzzle flash effect
	// openQ4: a zoomed (alternate) attack uses "fx_altmuzzleflash" when the weapon
	// has one, as The Awakening's game code did: its goob gun's flamethrower mod
	// fires unseen projectiles and the flame is this effect. Campaign only: the
	// multiplayer library always used the plain flash.
	const bool altFlash = wsfl.zoom && !gameLocal.isMultiplayer;
	const char *flashKey = ( altFlash && weaponDef->dict.GetString( "fx_altmuzzleflash" )[0] ) ? "fx_altmuzzleflash" : "fx_muzzleflash";
	const char *worldFlashKey = ( altFlash && weaponDef->dict.GetString( "fx_altmuzzleflash_world" )[0] ) ? "fx_altmuzzleflash_world" : "fx_muzzleflash_world";
	bool muzzleTint = spawnArgs.GetBool( "muzzleTint" );
	rvClientEffect* muzzleFlashEffect = viewModel->PlayEffect( flashKey, flashJointView, false, vec3_origin, false, false, EC_IGNORE, muzzleTint ? owner->GetHitscanTint() : vec4_one );
	DisableViewEffectWeaponDepthHack( muzzleFlashEffect );

	if ( worldModel && flashJointWorld != INVALID_JOINT ) {
		worldModel->PlayEffect( gameLocal.GetEffect( weaponDef->dict, worldFlashKey ), flashJointWorld, vec3_origin, mat3_identity, false, vec3_origin, false, false, EC_IGNORE, muzzleTint ? owner->GetHitscanTint() : vec4_one );
	}

	owner->WeaponFireFeedback( &weaponDef->dict );

	// Inform the gui of the ammo change
	viewModel->PostGUIEvent ( "weapon_ammo" );
	if ( ammoClip == 0 && AmmoAvailable() == 0 ) {
		viewModel->PostGUIEvent ( "weapon_noammo" );
	}
	
	// The attack is either a hitscan or a launched projectile, do that now.
	if ( !gameLocal.isClient ) {
		idDict& dict = altAttack ? attackAltDict : attackDict;
		power *= owner->PowerUpModifier( PMOD_PROJECTILE_DAMAGE );
		if ( altAttack ? wfl.attackAltHitscan : wfl.attackHitscan ) {
			Hitscan( dict, muzzleOrigin, muzzleAxis, num_attacks, spread, power );
		} else {
			LaunchProjectiles( dict, muzzleOrigin, muzzleAxis, num_attacks, spread, fuseOffset, power );
		}
		//asalmon:  changed to keep stats even in single player 
		statManager->WeaponFired( owner, weaponIndex, num_attacks );
		
	}
// openQ4 BEGIN
	// A client used to wait for the server's copy of its own shot, so the tracer and impacts
	// arrived a round trip after the muzzle flash, from where the server had the gun by then.
	// Draw the shot now instead, from the gun drawn on this frame; Hitscan only traces and
	// plays effects on a client.  Damage stays on the server.
	else if ( ( altAttack ? wfl.attackAltHitscan : wfl.attackHitscan ) && PredictsOwnHitscan() ) {
		Hitscan( altAttack ? attackAltDict : attackDict, muzzleOrigin, muzzleAxis, num_attacks, spread, power );
	}
// openQ4 END
}

/*
================
rvWeapon::LaunchProjectiles
================
*/
void rvWeapon::LaunchProjectiles ( idDict& dict, const idVec3& muzzleOrigin, const idMat3& muzzleAxis, int num_projectiles, float spread, float fuseOffset, float power ) {
	idProjectile*	proj;
	idEntity*		ent;
	int				i;
	float			spreadRad;
	idVec3			dir;
	idBounds		ownerBounds;

	if ( gameLocal.isClient ) {
		return;
	}
	
	// Let the AI know about the new attack
	if ( !gameLocal.isMultiplayer ) {
		aiManager.ReactToPlayerAttack ( owner, muzzleOrigin, muzzleAxis[0] );
	}
		
	ownerBounds = owner->GetPhysics()->GetAbsBounds();
	spreadRad   = DEG2RAD( spread );
	
	idVec3 dirOffset;
	idVec3 startOffset;

	spawnArgs.GetVector( "dirOffset", "0 0 0", dirOffset );
	spawnArgs.GetVector( "startOffset", "0 0 0", startOffset );

	idVec3	 muzzle_pos( muzzleOrigin );

	for( i = 0; i < num_projectiles; i++ ) {
		float	 ang;
		float	 spin;
		idVec3	 dir;
		idBounds projBounds;
		
		// Calculate a random launch direction based on the spread
		ang = idMath::Sin( spreadRad * gameLocal.random.RandomFloat() );
		spin = (float)DEG2RAD( 360.0f ) * gameLocal.random.RandomFloat();
		dir = playerViewAxis[ 0 ] + playerViewAxis[ 2 ] * ( ang * idMath::Sin( spin ) ) - playerViewAxis[ 1 ] * ( ang * idMath::Cos( spin ) );
		dir += dirOffset;
		dir.Normalize();

		// If a projectile entity has already been created then use that one, otherwise
		// spawn a new one based on the given dictionary
		if ( projectileEnt ) {
			ent = projectileEnt;
			ent->Show();
			ent->Unbind();
			projectileEnt = NULL;
		} else {
			dict.SetInt( "instance", owner->GetInstance() );
			gameLocal.SpawnEntityDef( dict, &ent, false );
		}

		// Make sure it spawned
		if ( !ent ) {
			gameLocal.Error( "failed to spawn projectile for weapon '%s'", weaponDef->GetName ( ) );
		}
		
		assert ( ent->IsType( idProjectile::GetClassType() ) );

		// Create the projectile
		proj = static_cast<idProjectile*>(ent);
		proj->Create( owner, muzzleOrigin + startOffset, dir, NULL, owner->extraProjPassEntity );

		projBounds = proj->GetPhysics()->GetBounds().Rotate( proj->GetPhysics()->GetAxis() );

		// make sure the projectile starts inside the bounding box of the owner
		if ( i == 0 ) {
			idVec3  start;
			float   distance;
			trace_t	tr;
//RAVEN BEGIN
//asalmon: xbox must use muzzle Axis for aim assistance
#ifdef _XBOX
			muzzle_pos = muzzleOrigin + muzzleAxis[ 0 ] * 2.0f;
			if ( ( ownerBounds - projBounds).RayIntersection( muzzle_pos, muzzleAxis[0], distance ) ) {
				start = muzzle_pos + distance * muzzleAxis[0];
			} 
#else
			muzzle_pos = muzzleOrigin + playerViewAxis[ 0 ] * 2.0f;
			if ( ( ownerBounds - projBounds).RayIntersection( muzzle_pos, playerViewAxis[0], distance ) ) {
				start = muzzle_pos + distance * playerViewAxis[0];
			} 
#endif
//RAVEN END
			else {
				start = ownerBounds.GetCenter();
			}
			// openQ4 VR: the way to the muzzle is cleared from the body's box, on
			// the line of the shot, which assumes a muzzle at the eye inside it. A
			// gun in the hand is anywhere about the body, often outside the box; its
			// way is cleared from the hand, which is clear of the eye.
			if ( owner->IsVRHandAiming() ) {
				start = playerViewOrigin;
			}
			if ( owner->IsVRHandAiming() && !gameLocal.isMultiplayer ) {
				// single player: from the body's eye through the hand, with this
				// projectile's own box and clip mask, so a rocket pushed through a
				// large-shot clip bursts on it as one fired from the eye would
				const idClipModel *clip = proj->GetPhysics()->GetClipModel();
				// (Launch sets the projectile's clip mask from these same spawn args)
				const int clipMask = idProjectile::GetClipMask( &proj->spawnArgs );
				const bool cleared = owner->ClearVRShot( owner->firstPersonViewOrigin, playerViewOrigin, muzzle_pos, clipMask,
					clip, clip != NULL ? clip->GetAxis() : mat3_identity );
				rvWeapon_LogVRShot( owner, "projectile", cleared, muzzle_pos, playerViewAxis[ 0 ], clipMask );
			} else {
// RAVEN BEGIN
// ddynerman: multiple clip worlds
			gameLocal.Translation( owner, tr, start, muzzle_pos, proj->GetPhysics()->GetClipModel(), proj->GetPhysics()->GetClipModel()->GetAxis(), MASK_SHOT_RENDERMODEL, owner );
// RAVEN END
			muzzle_pos = tr.endpos;
			}
		}
		
		// Launch the actual projectile
		proj->Launch( muzzle_pos + startOffset, dir, pushVelocity, fuseOffset, power );
		
		// Increment the projectile launch count and let the derived classes
		// mess with it if they want.
		OnLaunchProjectile ( proj );
	}
}

/*
================
rvWeapon::OnLaunchProjectile
================
*/
void rvWeapon::OnLaunchProjectile ( idProjectile* proj ) {
	owner->AddProjectilesFired( 1 );
	if ( proj ) {
		proj->methodOfDeath = owner->GetCurrentWeapon();
	}
}

/*
================
rvWeapon_AccumulateHitscanArea

Folds one PVS area into the pair a hit-scan message is routed to, keeping the
entries distinct.  Returns false once the pair is full and the area is new, so
the caller knows the routing can no longer describe the whole burst.
================
*/
static bool rvWeapon_AccumulateHitscanArea( int area, int sendAreas[ 2 ], int &numSendAreas ) {
	if ( area < 0 ) {
		return true;
	}
	for ( int i = 0; i < numSendAreas; i++ ) {
		if ( sendAreas[ i ] == area ) {
			return true;
		}
	}
	if ( numSendAreas >= 2 ) {
		return false;
	}
	sendAreas[ numSendAreas++ ] = area;
	return true;
}

/*
================
rvWeapon::Hitscan
================
*/
void rvWeapon::Hitscan( const idDict& dict, const idVec3& muzzleOrigin, const idMat3& muzzleAxis, int num_hitscans, float spread, float power ) {
	idVec3  fxOrigin;
	idMat3  fxAxis;
	int		i;
	float	ang;
	float	spin;
	idVec3	dir;
	int		areas[ 2 ];
	// The pair of PVS areas the whole burst is emitted to.  Only the last pellet's
	// pair used to be sent, so a spread that crossed a portal left every client
	// standing in the areas the earlier pellets hit with no hit-scan at all - no
	// muzzle flash, no tracer and no impacts, for a shot they were standing in.
	int		sendAreas[ 2 ] = { -1, -1 };
	int		numSendAreas = 0;
	bool	sendAreasOverflowed = false;

	idBitMsg	msg;
	byte		msgBuf[ MAX_GAME_MESSAGE_SIZE ];

	// Let the AI know about the new attack
	if ( !gameLocal.isMultiplayer ) {
		aiManager.ReactToPlayerAttack( owner, muzzleOrigin, muzzleAxis[0] );
	}

	GetGlobalJointTransform( true, flashJointView, fxOrigin, fxAxis, dict.GetVector( "fxOriginOffset" ) );
	// openQ4 VR: the tracer leaves the drawn gun's flash joint, which may be
	// on the far side of a wall the gun was pushed through
	ClearVREffectOrigin( fxOrigin );

// openQ4 BEGIN
	// The shooting client draws this shot itself as it predicts it (rvWeapon::Attack), so it
	// and the server have to agree on every pellet.  Both run the shot on the same game frame,
	// so in multiplayer the spread comes from a generator seeded by the shooter and that
	// frame's time rather than from the shared game generator.  Single player is unchanged.
	const int spreadSeed = idGameLocal::HitscanSpreadSeed( owner ? owner->entityNumber : 0, gameLocal.time );
	idRandom shotRandom( spreadSeed );
	idRandom &spreadRandom = gameLocal.isMultiplayer ? shotRandom : gameLocal.random;
	const bool predicted = gameLocal.isClient;
	if ( predicted ) {
		gameLocal.NotePredictedHitscan( hitscanAttackDef );
	}
// openQ4 END

	if ( gameLocal.isServer ) {

		assert( hitscanAttackDef >= 0 );
		assert( owner && owner->entityNumber < MAX_CLIENTS );
		int ownerId = owner ? owner->entityNumber : 0;

		msg.Init( msgBuf, sizeof( msgBuf ) );
		msg.BeginWriting();
		msg.WriteByte( GAME_UNRELIABLE_MESSAGE_HITSCAN );
		msg.WriteLong( hitscanAttackDef );
		msg.WriteBits( ownerId, idMath::BitsForInteger( MAX_CLIENTS ) );
		msg.WriteFloat( muzzleOrigin[0] );
		msg.WriteFloat( muzzleOrigin[1] );
		msg.WriteFloat( muzzleOrigin[2] );
		msg.WriteFloat( fxOrigin[0] );
		msg.WriteFloat( fxOrigin[1] );
		msg.WriteFloat( fxOrigin[2] );
	}

	float spreadRad = DEG2RAD( spread );
	idVec3 end;
	for( i = 0; i < num_hitscans; i++ ) {
		if( weaponDef->dict.GetBool( "machinegunSpreadStyle" ) ) {	
			float r = spreadRandom.RandomFloat() * idMath::PI * 2.0f;
			float u = idMath::Sin( r ) * spreadRandom.CRandomFloat() * spread * 16;
			r = idMath::Cos( r ) * spreadRandom.CRandomFloat() * spread * 16;
#ifdef _XBOX
			end = muzzleOrigin + ( ( 8192 * 16 ) * muzzleAxis[ 0 ] );
			end += ( r * muzzleAxis[ 1 ] );
			end += ( u * muzzleAxis[ 2 ] );
#else
			end = muzzleOrigin + ( ( 8192 * 16 ) * playerViewAxis[ 0 ] );
			end += ( r * playerViewAxis[ 1 ] );
			end += ( u * playerViewAxis[ 2 ] );
#endif
			dir = end - muzzleOrigin;
		} else if( weaponDef->dict.GetBool( "shotgunSpreadStyle" ) ) {
			float r;
			float u;
			if ( gameLocal.isMultiplayer ) {
				int radius;
				float angle;

				// this may look slightly odd, but ensures with an odd number of pellets we get
				// two complete circles, and the outer one gets the extra hit
				int circleHitscans = num_hitscans - (num_hitscans / 2);
				if (i < circleHitscans)
				{
					radius = spread * 14;
					angle = i * (idMath::TWO_PI / circleHitscans);
				}
				else
				{
					radius = spread * 6;
					angle = (i - circleHitscans) * (idMath::TWO_PI / num_hitscans) * 2;
				}

				r = radius * (idMath::Cos(angle) + (spreadRandom.CRandomFloat() * 0.2f));
				u = radius * (idMath::Sin(angle) + (spreadRandom.CRandomFloat() * 0.2f));
			} else {
				// single player keeps retail's random square spread
				r = spreadRandom.CRandomFloat() * spread * 16;
				u = spreadRandom.CRandomFloat() * spread * 16;
			}
			
#ifdef _XBOX
			end = muzzleOrigin + ( ( 8192 * 16 ) * muzzleAxis[ 0 ] );
			end += ( r * muzzleAxis[ 1 ] );
			end += ( u * muzzleAxis[ 2 ] );
#else
			end = muzzleOrigin + ( ( 8192 * 16 ) * playerViewAxis[ 0 ] );
			end += ( r * playerViewAxis[ 1 ] );
			end += ( u * playerViewAxis[ 2 ] );
#endif
			dir = end - muzzleOrigin;
		} else {
			ang = idMath::Sin( spreadRad * spreadRandom.RandomFloat() );
			spin = (float)DEG2RAD( 360.0f ) * spreadRandom.RandomFloat();
			//RAVEN BEGIN
			//asalmon: xbox must use the muzzleAxis so the aim can be adjusted for aim assistance
#ifdef _XBOX
			dir = muzzleAxis[ 0 ] + muzzleAxis[ 2 ] * ( ang * idMath::Sin( spin ) ) - muzzleAxis[ 1 ] * ( ang * idMath::Cos( spin ) );
#else
			dir = playerViewAxis[ 0 ] + playerViewAxis[ 2 ] * ( ang * idMath::Sin( spin ) ) - playerViewAxis[ 1 ] * ( ang * idMath::Cos( spin ) );
#endif
			//RAVEN END
		}
		dir.Normalize();

// openQ4 BEGIN
		idEntity *hit;
		if ( predicted ) {
			hit = gameLocal.HitScan( dict, muzzleOrigin, dir, fxOrigin, owner, false, 1.0f, NULL, NULL, idGameLocal::HITSCAN_EFFECTS_PREDICTED );
		} else {
			hit = gameLocal.HitScan( dict, muzzleOrigin, dir, fxOrigin, owner, false, 1.0f, NULL, areas );
		}
		if ( i == 0 && gameLocal.isMultiplayer && net_mpHitscanDebug.GetBool() ) {
			LogHitscanDebug( predicted ? "predicted" : "server", hitscanAttackDef, fxOrigin, dir, spreadSeed, hit );
		}
		if ( predicted ) {
			continue;
		}
// openQ4 END

		if ( gameLocal.isServer ) {
			for ( int area = 0; area < 2; area++ ) {
				if ( !rvWeapon_AccumulateHitscanArea( areas[ area ], sendAreas, numSendAreas ) ) {
					sendAreasOverflowed = true;
				}
			}
			msg.WriteDir( dir, 24 );
			if ( i == num_hitscans - 1 ) {
				if ( sendAreasOverflowed ) {
					// More distinct areas than the two the routing can express.  One
					// unfiltered emit per shot costs a few bytes; dropping the shot for
					// whoever is standing in the areas that did not fit costs the effect.
					gameLocal.SendUnreliableMessagePVS( msg, owner, -1, -1 );
				} else {
					gameLocal.SendUnreliableMessagePVS( msg, owner, sendAreas[0], sendAreas[1] );
				}
			}
		}
	}
}

// openQ4 BEGIN
/*
================
rvWeapon::PredictsOwnHitscan

Only the newest predicted frame: replays of frames already shown must not draw the shot
again, and every other entity's shots still arrive from the server.  Demo playback replays
the recorded server copies instead.
================
*/
bool rvWeapon::PredictsOwnHitscan( void ) const {
	return gameLocal.isClient && gameLocal.isMultiplayer && gameLocal.isNewFrame &&
		gameLocal.GetDemoState() != DEMO_PLAYING &&
		owner != NULL && owner->entityNumber == gameLocal.localClientNum &&
		hitscanAttackDef >= 0 && net_mpPredictHitscan.GetBool();
}

/*
================
rvWeapon::LogHitscanDebug

gunGap is how far the shot's visual starts from the flash joint of the gun this weapon
holds now, aimGap the angle between the shot and the view this weapon aims along now.  For
a shot drawn when it is predicted both are what the frame itself shows (aimGap is then the
spread); for the server's copy they grow with the round trip times the turn rate.
================
*/
void rvWeapon::LogHitscanDebug( const char *kind, int hitscanDefIndex, const idVec3 &fxOrigin, const idVec3 &dir, int seed, const idEntity *hit ) const {
	const bool local = owner != NULL && owner->entityNumber == gameLocal.localClientNum;
	float gunGap = -1.0f;
	float aimGap = -1.0f;
	if ( local && viewModel && flashJointView != INVALID_JOINT ) {
		// The shot's visual starts at the flash joint moved by the hit-scan's own offset.
		const idDeclEntityDef *def = static_cast<const idDeclEntityDef *>( declManager->DeclByIndex( DECL_ENTITYDEF, hitscanDefIndex, false ) );
		idVec3 flashOrigin;
		idMat3 flashAxis;
		const_cast<rvWeapon *>( this )->GetGlobalJointTransform( true, flashJointView, flashOrigin, flashAxis,
			def ? def->dict.GetVector( "fxOriginOffset" ) : vec3_origin );
		gunGap = ( fxOrigin - flashOrigin ).Length();
		// A received direction is quantized and not quite unit length, and acos of a dot
		// product near 1 amplifies that; the cross and dot products keep it small.
		idVec3 aim = dir;
		aim.Normalize();
		aimGap = RAD2DEG( idMath::ATan( aim.Cross( playerViewAxis[ 0 ] ).Length(), aim * playerViewAxis[ 0 ] ) );
	}
	// hit is the entity the trace stopped on, -1 for none; actor says whether that counts as a body.
	gameLocal.Printf( "MP_HITSCAN kind=%s client=%d owner=%d local=%d def=%d time=%d newFrame=%d seed=%d fx=%.2f,%.2f,%.2f dir=%.5f,%.5f,%.5f gunGap=%.2f aimGap=%.3f hit=%d actor=%d\n",
		kind, gameLocal.isClient ? 1 : 0, owner ? owner->entityNumber : -1, local ? 1 : 0, hitscanDefIndex, gameLocal.time,
		gameLocal.isNewFrame ? 1 : 0, seed, fxOrigin.x, fxOrigin.y, fxOrigin.z, dir.x, dir.y, dir.z, gunGap, aimGap,
		hit ? hit->entityNumber : -1, hit && hit->IsType( idActor::GetClassType() ) ? 1 : 0 );
}
// openQ4 END

/*
================
rvWeapon::AlertMonsters
================
*/
void rvWeapon::AlertMonsters( void ) {
	trace_t	tr;
	idEntity *ent;
	idVec3 end;
	renderLight_t& muzzleFlash = lights[WPLIGHT_MUZZLEFLASH];
	
	end = muzzleFlash.origin + muzzleFlash.axis * muzzleFlash.target;
 	gameLocal.TracePoint( owner, tr, muzzleFlash.origin, end, CONTENTS_OPAQUE | MASK_SHOT_RENDERMODEL | CONTENTS_FLASHLIGHT_TRIGGER, owner );
	if ( g_debugWeapon.GetBool() ) {
		gameRenderWorld->DebugLine( colorYellow, muzzleFlash.origin, end, 0 );
 		gameRenderWorld->DebugArrow( colorGreen, muzzleFlash.origin, tr.endpos, 2, 0 );
	}

	if ( tr.fraction < 1.0f ) {
 		ent = gameLocal.GetTraceEntity( tr );
		if ( ent != NULL ) {
			if ( ent->IsType( idAI::GetClassType() ) ) {
				static_cast<idAI *>( ent )->TouchedByFlashlight( owner );
			} else if ( ent->IsType( idTrigger::GetClassType() ) ) {
				ent->Signal( SIG_TOUCH );
				ent->ProcessEvent( &EV_Touch, owner, &tr );
			}
		}
	}

	// jitter the trace to try to catch cases where a trace down the center doesn't hit the monster
	end += muzzleFlash.axis * muzzleFlash.right * idMath::Sin16( MS2SEC( gameLocal.time ) * 31.34f );
	end += muzzleFlash.axis * muzzleFlash.up * idMath::Sin16( MS2SEC( gameLocal.time ) * 12.17f );
	gameLocal.TracePoint( owner, tr, muzzleFlash.origin, end, CONTENTS_OPAQUE | MASK_SHOT_RENDERMODEL | CONTENTS_FLASHLIGHT_TRIGGER, owner );
	if ( g_debugWeapon.GetBool() ) {
		gameRenderWorld->DebugLine( colorYellow, muzzleFlash.origin, end, 0 );
 		gameRenderWorld->DebugArrow( colorGreen, muzzleFlash.origin, tr.endpos, 2, 0 );
	}

	if ( tr.fraction < 1.0f ) {
 		ent = gameLocal.GetTraceEntity( tr );
		if ( ent != NULL ) {
			if ( ent->IsType( idAI::GetClassType() ) ) {
				static_cast<idAI *>( ent )->TouchedByFlashlight( owner );
			} else if ( ent->IsType( idTrigger::GetClassType() ) ) {
				ent->Signal( SIG_TOUCH );
				ent->ProcessEvent( &EV_Touch, owner, &tr );
			}
		}
	}
}

/*
================
rvWeapon::EjectBrass
================
*/
void rvWeapon::EjectBrass ( void ) {
	if ( g_brassTime.GetFloat() <= 0.0f || !owner->CanShowWeaponViewmodel() ) {
		return;
	}

	if ( g_perfTest_weaponNoFX.GetBool() ) {
		return;
	}

	if ( gameLocal.isMultiplayer ) {
		return;
	}

	if ( ejectJointView == INVALID_JOINT || !brassDict.GetNumKeyVals() ) {
		return;
	}

	idMat3 axis;
	idVec3 origin;
	idVec3 linear_velocity;
	idVec3 angular_velocity;
	int	   brassTime;

	if ( !GetGlobalJointTransform( true, ejectJointView, origin, axis ) ) {
		return;
	}

	// Spawn the client side moveable for the brass
	rvClientMoveable* cent = NULL;

	gameLocal.SpawnClientEntityDef( brassDict, (rvClientEntity**)(&cent), false );

	if( !cent ) {
		return;
	}

	cent->SetOwner( GetOwner() );
	cent->SetOrigin ( origin + playerViewAxis * ejectOffset );
	cent->SetAxis ( playerViewAxis );	
	
	// Depth hack the brass to make sure it clips in front of view weapon properly
	cent->GetRenderEntity()->weaponDepthHackInViewID = GetOwner()->entityNumber + 1;
	
	// Clear the depth hack soon after it clears the view
	cent->PostEventMS ( &CL_ClearDepthHack, 200 );
	
	// Fade the brass out so they dont accumulate
	brassTime =(int)SEC2MS(g_brassTime.GetFloat() / 2.0f);
	cent->PostEventMS ( &CL_FadeOut, brassTime, brassTime );

	// Generate a good velocity for the brass
	idVec3 linearVelocity = brassDict.GetVector("linear_velocity").Random( brassDict.GetVector("linear_velocity_range"), gameLocal.random );
	cent->GetPhysics()->SetLinearVelocity( GetOwner()->GetPhysics()->GetLinearVelocity() + linearVelocity * cent->GetPhysics()->GetAxis() );
	idAngles angularVelocity = brassDict.GetAngles("angular_velocity").Random( brassDict.GetVector("angular_velocity_range"), gameLocal.random );
	cent->GetPhysics()->SetAngularVelocity( angularVelocity.ToAngularVelocity() * cent->GetPhysics()->GetAxis() );
}

/*
================
rvWeapon::BloodSplat
================
*/
bool rvWeapon::BloodSplat( float size ) {
	float s, c;
	idMat3 localAxis, axistemp;
	idVec3 localOrigin, normal;

	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return false;
	}
	
	if ( wfl.hasBloodSplat ) {
		return true;
	}

	wfl.hasBloodSplat = true;

	if ( viewModel->modelDefHandle < 0 ) {
		return false;
	}

	if ( !GetGlobalJointTransform( true, ejectJointView, localOrigin, localAxis ) ) {
		return false;
	}

	localOrigin[0] += gameLocal.random.RandomFloat() * -10.0f;
	localOrigin[1] += gameLocal.random.RandomFloat() * 1.0f;
	localOrigin[2] += gameLocal.random.RandomFloat() * -2.0f;

	normal = idVec3( gameLocal.random.CRandomFloat(), -gameLocal.random.RandomFloat(), -1 );
	normal.Normalize();

	idMath::SinCos16( gameLocal.random.RandomFloat() * idMath::TWO_PI, s, c );

	localAxis[2] = -normal;
	localAxis[2].NormalVectors( axistemp[0], axistemp[1] );
	localAxis[0] = axistemp[ 0 ] * c + axistemp[ 1 ] * -s;
	localAxis[1] = axistemp[ 0 ] * -s + axistemp[ 1 ] * -c;

	localAxis[0] *= 1.0f / size;
	localAxis[1] *= 1.0f / size;

	idPlane		localPlane[2];

	localPlane[0] = localAxis[0];
	localPlane[0][3] = -(localOrigin * localAxis[0]) + 0.5f;

	localPlane[1] = localAxis[1];
	localPlane[1][3] = -(localOrigin * localAxis[1]) + 0.5f;

	const idMaterial *mtr = declManager->FindMaterial( "textures/decals/duffysplatgun" );

	gameRenderWorld->ProjectOverlay( viewModel->modelDefHandle, localPlane, mtr );

	return true;
}

/*
================
rvWeapon::EnterCinematic
================
*/
void rvWeapon::EnterCinematic( void ) {
	if( viewModel ) {
		viewModel->StopSound( SND_CHANNEL_ANY, false );
	}
	ExecuteState( "EnterCinematic" );

	memset( &wsfl, 0, sizeof(wsfl) );

	wfl.disabled = true;

	LowerWeapon();
}

/*
================
rvWeapon::ExitCinematic
================
*/
void rvWeapon::ExitCinematic( void ) {
	wfl.disabled = false;
	ExecuteState ( "ExitCinematic" );
	RaiseWeapon();
}

/*
================
rvWeapon::NetCatchup
================
*/
void rvWeapon::NetCatchup( void ) {
	netRaiseStartTime = -1;
	if ( gameLocal.isMultiplayer && net_mpHitscanDebug.GetBool() ) {
		gameLocal.Printf( "MP_WEAPON catchup client=%d owner=%d local=%d time=%d status=%d\n",
			gameLocal.isClient ? 1 : 0, owner ? owner->entityNumber : -1,
			owner != NULL && owner->entityNumber == gameLocal.localClientNum ? 1 : 0, gameLocal.time, (int)status );
	}
	ExecuteState ( "NetCatchup" );
}

/*
================
rvWeapon::SetNetRaiseStartTime

openQ4: the server makes a player's weapon for a new life and raises it on its own frame,
but a client learns of the respawn from a snapshot while it predicts ahead of that frame.
Starting the client's raise when the snapshot arrives would make it ready late, and the
catch-up it used to take instead made it ready at once, firing shots the server never
fired.  The raise the weapon starts next is played from this game time instead, so its
animation, and the ready frame AnimDone derives from it, match the server's.
================
*/
void rvWeapon::SetNetRaiseStartTime( int time ) {
	netRaiseStartTime = time;
}
   
/*
===============
rvWeapon::PlayAnim
===============
*/
void rvWeapon::PlayAnim( int channel, const char *animname, int blendFrames ) {
	
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	int	anim;
	
	anim = viewAnimator->GetAnim( animname );
	if ( !anim ) {
		gameLocal.Warning( "missing '%s' animation on '%s' (%s)", animname, viewModel->GetName(), viewModel->GetEntityDefName() );
		viewAnimator->Clear( channel, gameLocal.time, FRAME2MS( blendFrames ) );
		animDoneTime[channel] = 0;
	} else {
		// openQ4: every raise state sets WP_RISING and then plays its "raise", so this is
		// the raise a weapon made for a new life starts; see SetNetRaiseStartTime.
		int startTime = gameLocal.time;
		const bool raise = status == WP_RISING;
		if ( raise && netRaiseStartTime >= 0 ) {
			startTime = Min( netRaiseStartTime, gameLocal.time );
		}
		if ( raise ) {
			netRaiseStartTime = -1;
		}

		viewModel->Show();
		viewAnimator->PlayAnim( channel, anim, startTime, FRAME2MS( blendFrames ) );
		animDoneTime[channel] = viewAnimator->CurrentAnim( channel )->GetEndTime();

		// openQ4 VR: the weapon hand feels the gun it just drew come up, as it
		// is seen rising and its raise sounds play
		if ( raise && owner ) {
			owner->VREventPulse( true, false, 0.4f, 35, "draw" );
		}
		
		// Play the animation on the world model as well
		if ( worldAnimator ) {
			int worldAnim = worldAnimator->GetAnim( animname );
			if ( worldAnim ) {
				worldAnimator->PlayAnim( channel, worldAnim, startTime, FRAME2MS( blendFrames ) );
			}
		}

		if ( raise && gameLocal.isMultiplayer && net_mpHitscanDebug.GetBool() ) {
			gameLocal.Printf( "MP_WEAPON raise client=%d owner=%d local=%d time=%d start=%d done=%d\n",
				gameLocal.isClient ? 1 : 0, owner ? owner->entityNumber : -1,
				owner != NULL && owner->entityNumber == gameLocal.localClientNum ? 1 : 0,
				gameLocal.time, startTime, animDoneTime[channel] );
		}
	}
}

/*
===============
rvWeapon::PlayCycle
===============
*/
void rvWeapon::PlayCycle( int channel, const char *animname, int blendFrames ) {
	int anim;
	
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return;
	}
	
	anim = viewAnimator->GetAnim( animname );
	if ( !anim ) {
		gameLocal.Warning( "missing '%s' animation on '%s' (%s)", animname, viewModel->GetName(), viewModel->GetEntityDefName() );
		viewAnimator->Clear( channel, gameLocal.time, FRAME2MS( blendFrames ) );
		animDoneTime[channel] = 0;
	} else {
		viewModel->Show();
		viewAnimator->CycleAnim( channel, anim, gameLocal.time, FRAME2MS( blendFrames ) );
		animDoneTime[channel] = viewAnimator->CurrentAnim( channel )->GetEndTime();

		// Play the animation on the world model as well
		if ( worldAnimator ) {
			anim = worldAnimator->GetAnim( animname );
			if ( anim ) {
				worldAnimator->CycleAnim( channel, anim, gameLocal.time, FRAME2MS( blendFrames ) );
			}
		}
	}
}

/*
===============
rvWeapon::AnimDone
===============
*/
bool rvWeapon::AnimDone( int channel, int blendFrames ) {
	if ( animDoneTime[channel] - FRAME2MS( blendFrames ) <= gameLocal.time ) {
		return true;
	}
	return false;
}

/*
===============
rvWeapon::StartSound
===============
*/
bool rvWeapon::StartSound ( const char *soundName, const s_channelType channel, int soundShaderFlags, bool broadcast, int *length ) {
	if ( !viewModel ) {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
		return false;
	}
	return viewModel->StartSound( soundName, channel, soundShaderFlags, broadcast, length );
}

/*
===============
rvWeapon::StopSound
===============
*/
void rvWeapon::StopSound( const s_channelType channel, bool broadcast ) {
	if ( viewModel ) {
		viewModel->StopSound( channel, broadcast );
	} else {
		common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
	}
}

/*
===============
rvWeapon::PlayEffect
===============
*/
rvClientEffect* rvWeapon::PlayEffect( const char* effectName, jointHandle_t joint, bool loop, const idVec3& endOrigin, bool broadcast ) {
	if ( viewModel ) {
		return viewModel->PlayEffect( effectName, joint, loop, endOrigin, broadcast );
	}
	
	common->Warning( "NULL viewmodel %s\n", __FUNCTION__ );
	return 0;
}

/*
===============
rvWeapon::DisableViewEffectWeaponDepthHack
===============
*/
void rvWeapon::DisableViewEffectWeaponDepthHack( rvClientEffect* effect ) {
	if ( !effect ) {
		return;
	}

	effect->GetRenderEffect()->weaponDepthHackInViewID = 0;
}

/*
================
rvWeapon::CacheWeapon
================
*/
void rvWeapon::CacheWeapon( const char *weaponName ) {
	const idDeclEntityDef *weaponDef;
	const char *brassDefName;
	const char *clipModelName;
	const idKeyValue *kv;
	idTraceModel trm;

	weaponDef = gameLocal.FindEntityDef( weaponName, false );
	if ( !weaponDef ) {
		return;
	}

	// Local MP clients instantiate weapon classes on demand when a newly acquired
	// weapon becomes active. Warm the full weapon dict so that first-use asset
	// loads do not stall the frame during the pickup/switch path.
	gameLocal.CacheDictionaryMedia( &weaponDef->dict );

	kv = weaponDef->dict.MatchPrefix( "def_", NULL );
	while ( kv ) {
		if ( kv->GetValue().Length() ) {
			const idDeclEntityDef *relatedDef = gameLocal.FindEntityDef( kv->GetValue().c_str(), false );
			if ( relatedDef ) {
				gameLocal.CacheDictionaryMedia( &relatedDef->dict );
			}
		}
		kv = weaponDef->dict.MatchPrefix( "def_", kv );
	}

	// precache the brass collision model
	brassDefName = weaponDef->dict.GetString( "def_ejectBrass" );
	if ( brassDefName[0] ) {
		const idDeclEntityDef *brassDef = gameLocal.FindEntityDef( brassDefName, false );
		if ( brassDef ) {
			brassDef->dict.GetString( "clipmodel", "", &clipModelName );
			if ( idStr::Icmp( clipModelName, SIMPLE_TRI_NAME ) == 0 ) {
				trm.SetupPolygon( simpleTri, 3 );
			} else {
				if ( !clipModelName[0] ) {
					clipModelName = brassDef->dict.GetString( "model" );		// use the visual model
				}
				// load the trace model
				collisionModelManager->TrmFromModel( gameLocal.GetMapName(), clipModelName, trm );
			}
		}
	}

	kv = weaponDef->dict.MatchPrefix( "gui", NULL );
	while( kv ) {
		if ( kv->GetValue().Length() ) {
		uiManager->FindGui( kv->GetValue().c_str(), true, false, true );
		}
		kv = weaponDef->dict.MatchPrefix( "gui", kv );
	}
}


/*
===============================================================================

	States 

===============================================================================
*/

CLASS_STATES_DECLARATION ( rvWeapon )
	STATE ( "Raise",			rvWeapon::State_Raise )
	STATE ( "Lower",			rvWeapon::State_Lower )
	STATE ( "ExitCinematic",	rvWeapon::State_ExitCinematic )
	STATE ( "NetCatchup",		rvWeapon::State_NetCatchup )
	STATE ( "EjectBrass",		rvWeapon::Frame_EjectBrass )
END_CLASS_STATES

/*
================
rvWeapon::State_Raise

Raise the weapon
================
*/
stateResult_t rvWeapon::State_Raise ( const stateParms_t& parms ) {
	enum {
		STAGE_INIT,
		STAGE_WAIT,
	};	
	switch ( parms.stage ) {
		// Start the weapon raising
		case STAGE_INIT:
			SetStatus ( WP_RISING );
			PlayAnim( ANIMCHANNEL_ALL, "raise", 0 );
			return SRESULT_STAGE ( STAGE_WAIT );
			
		case STAGE_WAIT:
			if ( AnimDone ( ANIMCHANNEL_ALL, 4 ) ) {
				SetState ( "Idle", 4 );
				return SRESULT_DONE;
			}
			if ( wsfl.lowerWeapon ) {
				SetState ( "Lower", 4 );
				return SRESULT_DONE;
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
================
rvWeapon::State_Lower

Lower the weapon
================
*/
stateResult_t rvWeapon::State_Lower ( const stateParms_t& parms ) {	
	enum {
		STAGE_INIT,
		STAGE_WAIT,
		STAGE_WAITRAISE
	};	
	switch ( parms.stage ) {
		case STAGE_INIT:
			SetStatus ( WP_LOWERING );
			PlayAnim ( ANIMCHANNEL_ALL, "putaway", parms.blendFrames );
			return SRESULT_STAGE(STAGE_WAIT);
			
		case STAGE_WAIT:
			if ( AnimDone ( ANIMCHANNEL_ALL, 0 ) ) {
				SetStatus ( WP_HOLSTERED );
				return SRESULT_STAGE(STAGE_WAITRAISE);
			}
			return SRESULT_WAIT;
		
		case STAGE_WAITRAISE:
			if ( wsfl.raiseWeapon ) {
				SetState ( "Raise", 0 );
				return SRESULT_DONE;
			}
			return SRESULT_WAIT;
	}
	return SRESULT_ERROR;
}

/*
=====================
rvWeapon::State_ExitCinematic
=====================
*/
stateResult_t rvWeapon::State_NetCatchup ( const stateParms_t& parms ) {
	SetState ( "idle", parms.blendFrames );
	return SRESULT_DONE;
}

/*
=====================
rvWeapon::State_ExitCinematic
=====================
*/
stateResult_t rvWeapon::State_ExitCinematic ( const stateParms_t& parms ) {
	SetState ( "Idle", 0 );
	return SRESULT_DONE;
}

/*
=====================
rvWeapon::Frame_EjectBrass
=====================
*/
stateResult_t rvWeapon::Frame_EjectBrass( const stateParms_t& parms ) {
	EjectBrass();
	return SRESULT_DONE;
}

/*
=====================
rvWeapon::GetDebugInfo
=====================
*/
void rvWeapon::GetDebugInfo ( debugInfoProc_t proc, void* userData ) {
	idClass::GetDebugInfo ( proc, userData );
	proc ( "rvWeapon", "state",	stateThread.GetState()?stateThread.GetState()->state->name : "<none>", userData );
}
