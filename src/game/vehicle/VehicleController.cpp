//----------------------------------------------------------------
// VehicleController.cpp
//
// Copyright 2002-2004 Raven Software
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "VehicleController.h"
#include "Vehicle.h"

/*
=====================
rvVehicleController::rvVehicleController
=====================
*/
rvVehicleController::rvVehicleController ( void ) {
	mVehicle  = NULL;
	//mDriver   = NULL;
	mPosition = 0;
}

/*
=====================
rvVehicleController::Save
=====================
*/
void rvVehicleController::Save ( idSaveGame *savefile ) const {
	mVehicle.Save ( savefile );
	savefile->WriteInt ( mPosition );
}

/*
=====================
rvVehicleController::Restore
=====================
*/
void rvVehicleController::Restore ( idRestoreGame *savefile ) {
	mVehicle.Restore ( savefile );
	savefile->ReadInt ( mPosition );
}

/*
=====================
rvVehicleController::Drive
=====================
*/
bool rvVehicleController::Drive ( rvVehicle* vehicle, idActor* driver ) {
	assert ( vehicle && driver );

	// Flip the vehicle back over?
	if ( vehicle->IsFlipped ( ) ) {
		vehicle->AutoRight ( vehicle );
		return false;
	}
		
	// Add the driver to the vehicle and cache the position it was added.
	if ( -1 == (mPosition = vehicle->AddDriver ( 0, driver ) ) ) {
		return false;
	}
	
	mVehicle = vehicle;	

	//twhitaker: for scripted callback events
	vehicle->OnEnter();
	
	if ( driver->IsType( idPlayer::GetClassType() ) ) {
		idPlayer * player = static_cast< idPlayer *>( driver );

		if ( player->GetHud() ) {
			GetHud()->Activate( true, gameLocal.time );
			GetHud()->HandleNamedEvent( "showExitmessage" );
		}
	}

	return true;
}

/*
=====================
rvVehicleController::Eject
=====================
*/
bool rvVehicleController::Eject ( bool force ) {
	if ( !GetVehicle() ) {
		return true;
	}
	if ( mPosition < 0 || mPosition >= mVehicle->GetNumPositions() ) {
		mVehicle = NULL;
		mPosition = 0;
		return true;
	}
	
	if ( GetDriver() && GetDriver()->IsType( idPlayer::GetClassType() ) ) {
		idPlayer * player = static_cast< idPlayer *>( GetDriver() );

		if ( player->GetHud() ) {
			GetHud()->HandleNamedEvent( "hideExitmessage" );
		}
	}

	if ( mVehicle->RemoveDriver ( GetPosition(), force ) ) {
		mVehicle->OnExit();
		mVehicle = NULL;

		return true;
	}
	
	return false;
}

/*
=====================
rvVehicleController::FindClearExitPoint
=====================
*/
bool rvVehicleController::FindClearExitPoint( idVec3& origin, idMat3& axis ) const {
	if ( !GetVehicle() || mPosition < 0 || mPosition >= GetVehicle()->GetNumPositions() ) {
		return false;
	}
	return GetVehicle()->FindClearExitPoint( mPosition, origin, axis );
}

/*
=====================
rvVehicleController::KillVehicles
=====================
*/
void rvVehicleController::KillVehicles ( void ) {
	KillEntities( idCmdArgs(), rvVehicle::GetClassType() );
}

/*
=====================
rvVehicleController::DrawHUD
=====================
*/
void rvVehicleController::DrawHUD ( void ) {
	assert ( mVehicle );
	if ( !mVehicle.IsValid() || mPosition < 0 || mPosition >= mVehicle->GetNumPositions() ) {
		return;
	}

	if ( GetDriver() && GetDriver()->IsType( idPlayer::GetClassType() ) ) {
		idPlayer * player = static_cast<idPlayer*>( GetDriver() );
		if ( mVehicle->GetHud() ) {
			mVehicle->GetHud()->SetStateInt( "radio_audio_emitter", player->GetSoundEmitter() );
			mVehicle->GetHud()->SetStateInt( "radio_audio_channel", SND_CHANNEL_RADIO );
		}
		rvVehicleWeapon * weapon = mVehicle->GetPosition( mPosition )->GetActiveWeapon();
		if ( weapon ) {
			// openQ4: a zoom need not have a scope GUI (the Awakening turret's has none)
			if ( weapon->CanZoom() && weapon->GetZoomGui() && player->IsZoomed() && player == gameLocal.GetLocalPlayer() ) {
				weapon->UpdateRetainedScope();
				weapon->GetZoomGui()->SetStateFloat( "playerYaw", player->viewAngles.yaw );
				weapon->GetZoomGui()->StateChanged( gameLocal.time );
				weapon->GetZoomGui()->Redraw( gameLocal.time );			
			}
//            if ( mVehicle->GetHud() ) {
//				mVehicle->GetHud()->SetStateFloat( "tram_heatpct", weapon->GetOverheatPercent());
//	 			mVehicle->GetHud()->SetStateFloat( "tram_overheat", weapon->GetOverheatState());
//			}
		}
	}

	mVehicle->DrawHUD ( mPosition );
}

/*
=====================
rvVehicleController::StartRadioChatter
=====================
*/
void rvVehicleController::StartRadioChatter	( void ) {
	assert ( mVehicle );
	if ( mVehicle->GetHud () ) {
		mVehicle->GetHud ()->HandleNamedEvent( "radioChatterUp" );
	}
}

/*
=====================
rvVehicleController::StopRadioChatter
=====================
*/
void rvVehicleController::StopRadioChatter ( void ) {
	assert ( mVehicle );
	if ( mVehicle->GetHud () ) {
		mVehicle->GetHud ()->HandleNamedEvent( "radioChatterDown" );
	}
}

/*
=====================
rvVehicleController::Give
=====================
*/
void rvVehicleController::Give ( const char* statname, const char* value ) {
	if( mVehicle.IsValid() ) {
		mVehicle->Give ( statname, value );
	}
}

/*
=====================
rvVehicleController::GetEyePosition
=====================
*/
void rvVehicleController::GetEyePosition ( idVec3& origin, idMat3& axis ) const {
	if( mVehicle.IsValid() && mPosition >= 0 && mPosition < mVehicle->GetNumPositions() ) {
		mVehicle->GetEyePosition ( mPosition, origin, axis );
	}
}

/*
=====================
rvVehicleController::GetDriverPosition
=====================
*/
void rvVehicleController::GetDriverPosition ( idVec3& origin, idMat3& axis ) const {
	if( mVehicle.IsValid() && mPosition >= 0 && mPosition < mVehicle->GetNumPositions() ) {
		mVehicle->GetDriverPosition ( mPosition, origin, axis );
	}
}

/*
=====================
rvVehicleController::GetVehicle
=====================
*/
rvVehicle* rvVehicleController::GetVehicle ( void ) const {
	return mVehicle;
}

idActor* rvVehicleController::GetDriver ( void ) const {
	rvVehicle *vehicle = GetVehicle();
	if ( !vehicle || mPosition < 0 || mPosition >= vehicle->GetNumPositions() ) {
		return NULL;
	}
	return vehicle->GetPosition( mPosition )->GetDriver();
}

/*
=====================
rvVehicleController::SetInput
=====================
*/
void rvVehicleController::SetInput ( const usercmd_t& cmd, const idAngles &angles ) {
	if( mVehicle.IsValid() && mPosition >= 0 && mPosition < mVehicle->GetNumPositions() ) {
		mVehicle->SetInput ( mPosition, cmd, angles );
	}
}

/*
=====================
rvVehicleController::GetInput
=====================
*/
void rvVehicleController::GetInput( usercmd_t& cmd, idAngles &newAngles ) const {
	if( mVehicle.IsValid() && mPosition >= 0 && mPosition < mVehicle->GetNumPositions() ) {
		mVehicle->GetInput( mPosition, cmd, newAngles );
	}
}

/*
================
rvVehicleController::GetHud
================
*/
idUserInterface* rvVehicleController::GetHud( void ) {
	return (IsDriving()) ? mVehicle->GetHud() : NULL;
}

/*
================
rvVehicleController::GetHud
================
*/
const idUserInterface* rvVehicleController::GetHud( void ) const {
	return (IsDriving()) ? mVehicle->GetHud() : NULL;
}

/*
================
rvVehicleController::WriteToSnapshot
================
*/
void rvVehicleController::WriteToSnapshot ( idBitMsgDelta &msg ) const {
	msg.WriteLong ( mPosition );
	msg.WriteLong ( mVehicle.GetSpawnId ( ) );
}

/*
================
rvVehicleController::ReadFromSnapshot
================
*/
void rvVehicleController::ReadFromSnapshot ( const idBitMsgDelta &msg ) {
	mPosition = msg.ReadLong ( );
	mVehicle.SetSpawnId ( msg.ReadLong ( ) );
	if ( mVehicle.IsValid() && ( mPosition < 0 || mPosition >= mVehicle->GetNumPositions() ) ) {
		mVehicle = NULL;
		mPosition = 0;
	}
}

/*
================
rvVehicleController::UpdateCursorGUI
================
*/
void rvVehicleController::UpdateCursorGUI ( idUserInterface* ui ) {
	assert ( mVehicle );
	if ( !mVehicle.IsValid() || mPosition < 0 || mPosition >= mVehicle->GetNumPositions() ) {
		return;
	}
	mVehicle->UpdateCursorGUI ( mPosition, ui );
}

/*
================
rvVehicleController::SelectWeapon
================
*/
void rvVehicleController::SelectWeapon ( int weapon ) {
	if( mVehicle.IsValid() && mPosition >= 0 && mPosition < mVehicle->GetNumPositions() ) {
		mVehicle->GetPosition( mPosition )->SelectWeapon( weapon );
	}
}
