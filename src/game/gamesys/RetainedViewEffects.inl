// openQ4 additions to the SDK game sources; see src/game/LICENSE.
// Shared SP/MP implementation, included after the local Game_local.h.

static float RetainedViewEase( float amount ) {
	amount = idMath::ClampFloat( 0, 1, amount );
	return amount * amount * ( 3 - 2 * amount );
}

static bool RetainedCrashCamera() {
	if ( gameLocal.isMultiplayer ) return false;
	idCamera *camera = gameLocal.GetCamera();
	if ( !camera || idStr::Icmp( camera->GetName(), "cin_opening" ) ) return false;
	idStr map = gameLocal.GetMapName(); map.StripFileExtension(); map.StripPath();
	return !map.Icmp( "airdefense1" );
}

idPlayerView::~idPlayerView() {
	ResetSubtitles();
	if ( presentationFx ) uiManager->DeAlloc( presentationFx );
}

void idPlayerView::ResetRetainedViewEffects() {
	ResetSubtitles();
	deathFxStart = -1;
	recoveryFxUntil = 0;
	recoverySequence = false;
	crashFxStart = -1;
	crashFxDuration = 0;
	crashWakeStage = 0;
	crashFxClosing = false;
	deathFocusDofBlend = 0;
	deathFocusDofDistance = 0;
	deathFocusScreenX = 0.5f;
	deathFocusScreenY = 0.5f;
	deathSceneFocus = false;
	lastViewFxValid = false;
	if ( presentationFx ) { uiManager->DeAlloc( presentationFx ); presentationFx = NULL; }
}

void idPlayerView::RetainedRecoveryFade( const idVec4 &color, int duration ) {
	if ( !player || gameLocal.isMultiplayer || !cvarSystem->GetCVarBool( "ui_retained" ) ) return;
	// The crash's authored black fades open and close Kane's eyes three
	// times. Scope this to the wake-up camera, not the preceding dropship
	// cinematic or later gameplay fades. Keep all stock fade deadlines.
	if ( RetainedCrashCamera() && color[0] < .01f && color[1] < .01f && color[2] < .01f && duration > 0 ) {
		const bool closing = color[3] > .99f;
		if ( color[3] < .01f || ( closing && crashFxStart >= 0 ) ) {
			if ( !closing ) {
				crashWakeStage = Min( crashWakeStage + 1, 3 );
			}
			crashFxStart = gameLocal.time;
			crashFxDuration = duration;
			crashFxClosing = closing;
			if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) gameLocal.Printf( "RETAINED_CRASH %s time=%d duration=%d\n", closing ? "close" : "wake", gameLocal.time, duration );
		}
		return;
	}
	idStr map = gameLocal.GetMapName(); map.StripFileExtension(); map.StripPath();
	if ( map.Icmp( "mcc_2" ) ) return;
	const bool inBed = player->IsInVehicle() && player->GetVehicleController().GetVehicle() &&
		!idStr::Icmp( player->GetVehicleController().GetVehicle()->GetName(), "mcc2_playerBed" );
	if ( inBed ) recoverySequence = true;
	// Only the scripted treatment sequence qualifies. Its white fade-ins
	// remain intact; acuity takes a little longer to recover after each blink.
	if ( recoverySequence && color[0] > .95f && color[1] > .95f && color[2] > .95f && color[3] < .01f ) {
		recoveryFxUntil = gameLocal.time + Max( duration, 0 ) + 4000;
		// The last treatment fade follows the bed exit. Consume that sequence
		// here so subsequent white fades elsewhere in the map remain unchanged.
		if ( !inBed ) recoverySequence = false;
		if ( cvarSystem->GetCVarBool( "ui_retainedTrace" ) ) gameLocal.Printf( "RETAINED_RECOVERY until=%d inBed=%d\n", recoveryFxUntil, inBed );
	}
}

/*
The view's depth of field, asked for before it renders. While the weapon
wheel is open the renderer keeps the view weapon and the world near it sharp
and defocuses the rest; where it cannot (the Depth of Field setting is off,
no post-processing, a headset's eye) the view-effects document blurs the
whole scene instead, as it always did.

While the cursor is on an interactive in-world GUI (a terminal, a door panel)
the screen becomes the focus plane of a fast lens: the panel and its frame
stay sharp, the room behind and anything between softens, and the view weapon
keeps its detail. It eases in and out and pulls focus as the player moves.
It has no fallback: blurring the whole view would blur the screen being read.
The player's Depth of Field setting (r_depthOfField) switches it with the rest.

In multiplayer death, when a distinct killer is known, a shallow lens locks
depth-of-field focus onto the killer's distance while keeping their whole
silhouette sharp, and the killer's projected screen UV anchors the retained
death overlay's focal zone (skipping redundant 2D defocus when 3D DoF draws).

Otherwise the scene's own request (a map script's lens, ScriptedDepthOfField)
goes through; a focused GUI wins over it for as long as it is in focus.
*/
static const float GUI_FOCUS_FADE_IN_SECONDS = 0.25f;
static const float GUI_FOCUS_FADE_OUT_SECONDS = 0.4f;
static const float GUI_FOCUS_PULL_RATE = 10.0f;		// per second, for the eased focus distance
// A longer lens than the view's own: at arm's length the wide game field of
// view would barely soften anything. With 50 mm at f/2 the room a few metres
// behind the screen reaches the full blur.
static const float GUI_FOCUS_FOCAL_LENGTH = 50.0f;	// millimetres
static const float GUI_FOCUS_FSTOP = 2.0f;
static const float GUI_FOCUS_MAX_BLUR = 12.0f;		// pixels of a 1080-line view

static const float DEATH_KILLER_DOF_FADE_IN_SECONDS = 0.18f;
static const float DEATH_KILLER_DOF_PULL_RATE = 14.0f;
static const float DEATH_KILLER_DOF_FOCAL_LENGTH = 65.0f;
static const float DEATH_KILLER_DOF_FSTOP = 2.0f;
static const float DEATH_KILLER_DOF_MAX_BLUR = 16.0f;

void idPlayerView::RequestViewDepthOfField( bool allowed, const renderView_t &view, const renderViewDepthOfField_t &scene ) {
	const bool headset = view.asymmetricFov;
	const bool usable = allowed && !headset && player && !player->spectating;
	float wheel = 0;
	if ( usable && cvarSystem->GetCVarBool( "ui_retained" ) ) {
		wheel = RetainedViewEase( player->GetWeaponWheelBlend() );
	}

	// The focused GUI's lens, advanced by game time so a paused game holds it.
	idVec3 guiPoint;
	const bool guiFocused = usable && player->GetFocusGuiPoint( guiPoint );
	const int now = gameLocal.time;
	const float elapsed = guiFocusTime < 0 || now < guiFocusTime ? 0.0f : Min( now - guiFocusTime, 100 ) * 0.001f;
	guiFocusTime = now;
	if ( guiFocused ) {
		const float target = Max( ( guiPoint - view.vieworg ) * view.viewaxis[0], 4.0f );
		if ( guiFocusBlend <= 0 ) {
			guiFocusDistance = target;
		} else {
			guiFocusDistance += ( target - guiFocusDistance ) * ( 1.0f - idMath::Exp( -GUI_FOCUS_PULL_RATE * elapsed ) );
		}
		guiFocusBlend = Min( 1.0f, guiFocusBlend + elapsed / GUI_FOCUS_FADE_IN_SECONDS );
	} else {
		guiFocusBlend = usable ? Max( 0.0f, guiFocusBlend - elapsed / GUI_FOCUS_FADE_OUT_SECONDS ) : 0.0f;
	}

	// MP death killer lens + projected 2D focal anchor.
	idVec3 killerPoint;
	const bool killerFocused = usable && gameLocal.isMultiplayer && player->health <= 0 &&
		player->GetDeathKillerFocus( killerPoint );
	if ( killerFocused ) {
		const idVec3 delta = killerPoint - view.vieworg;
		const float forward = delta * view.viewaxis[0];
		const float targetDist = Max( forward, 16.0f );
		if ( deathFocusDofBlend <= 0.0f ) {
			deathFocusDofDistance = targetDist;
		} else {
			deathFocusDofDistance += ( targetDist - deathFocusDofDistance ) * ( 1.0f - idMath::Exp( -DEATH_KILLER_DOF_PULL_RATE * elapsed ) );
		}
		// Fades in over game time, as the GUI lens does, so extra frames within
		// a tic hold it; the first frame takes one tic's step to engage at once.
		const float fadeStep = deathFocusDofBlend <= 0.0f ? Max( elapsed, 0.016f ) : elapsed;
		deathFocusDofBlend = Min( 1.0f, deathFocusDofBlend + fadeStep / DEATH_KILLER_DOF_FADE_IN_SECONDS );
		if ( forward > 4.0f ) {
			const float fovX = view.fov_x > 1.0f ? view.fov_x : 90.0f;
			const float fovY = view.fov_y > 1.0f ? view.fov_y : 60.0f;
			const float tanX = idMath::Tan( DEG2RAD( idMath::ClampFloat( 10.0f, 170.0f, fovX ) * 0.5f ) );
			const float tanY = idMath::Tan( DEG2RAD( idMath::ClampFloat( 10.0f, 170.0f, fovY ) * 0.5f ) );
			const float left = delta * view.viewaxis[1];
			const float up = delta * view.viewaxis[2];
			deathFocusScreenX = idMath::ClampFloat( 0.15f, 0.85f, 0.5f - 0.5f * ( left / ( forward * tanX ) ) );
			deathFocusScreenY = idMath::ClampFloat( 0.15f, 0.85f, 0.5f + 0.5f * ( up / ( forward * tanY ) ) );
		} else {
			deathFocusScreenX = 0.5f;
			deathFocusScreenY = 0.5f;
		}
	} else {
		deathFocusDofBlend = 0.0f;
		deathFocusScreenX = 0.5f;
		deathFocusScreenY = 0.5f;
	}

	renderViewDepthOfField_t dof = scene;
	bool killerRequested = false;
	if ( wheel > 0 ) {
		dof = renderViewDepthOfField_t();
		dof.amount = wheel;
		dof.flags = VIEW_DOF_FOCUS_VIEW_WEAPON;
	} else if ( guiFocusBlend > 0 ) {
		dof = renderViewDepthOfField_t();
		dof.amount = RetainedViewEase( guiFocusBlend );
		dof.flags = VIEW_DOF_SHARP_VIEW_WEAPON;
		dof.focusDistance = guiFocusDistance;
		dof.fStop = GUI_FOCUS_FSTOP;
		dof.focalLength = GUI_FOCUS_FOCAL_LENGTH;
		// A panel seen at an angle spans some depth; keep all of it sharp.
		dof.focusRange = idMath::ClampFloat( 8.0f, 24.0f, guiFocusDistance * 0.3f );
		dof.maxBlur = GUI_FOCUS_MAX_BLUR;
	} else if ( deathFocusDofBlend > 0 ) {
		dof = renderViewDepthOfField_t();
		dof.amount = RetainedViewEase( deathFocusDofBlend );
		dof.flags = 0;
		dof.focusDistance = deathFocusDofDistance;
		dof.fStop = DEATH_KILLER_DOF_FSTOP;
		dof.focalLength = DEATH_KILLER_DOF_FOCAL_LENGTH;
		// Keep the killer's full body and weapon crisp inside the focal plane.
		dof.focusRange = idMath::ClampFloat( 28.0f, 80.0f, deathFocusDofDistance * 0.16f );
		dof.maxBlur = DEATH_KILLER_DOF_MAX_BLUR;
		killerRequested = true;
	} else if ( headset ) {
		dof.amount = 0;
	}
	const bool accepted = renderSystem->SetViewDepthOfField( dof );
	wheelSceneFocus = accepted && wheel > 0;
	deathSceneFocus = accepted && killerRequested;
}

void idPlayerView::DrawRetainedViewEffects( bool wheelOnly ) {
	if ( !player || player->spectating || !cvarSystem->GetCVarBool( "ui_retained" ) ) {
		deathFxStart = -1;
		recoveryFxUntil = 0;
		recoverySequence = false;
		crashFxStart = -1;
		crashFxDuration = 0;
		crashWakeStage = 0;
		crashFxClosing = false;
		deathSceneFocus = false;
		lastViewFxValid = false;
		if ( presentationFx ) {
			uiManager->DeAlloc( presentationFx );
			presentationFx = NULL;
		}
		return;
	}
	const bool calm = cvarSystem->GetCVarBool( "ui_retainedReducedMotion" ) || cvarSystem->GetCVarBool( "ui_reducedFlashing" );
	const bool vrActive = vrSystem != NULL && vrSystem->IsActive();
	const bool softFocusAvailable = !vrActive && cvarSystem->GetCVarBool( "ui_retainedSoftFocus" );
	float death = 0, recovery = 0, shock = 0, wheel = 0;
	float deathFocus = 0, deathTunnel = 0, deathPulse = 0, deathVisor = 0, deathStrogg = 0, deathFallback = 0;
	float deathFocusX = 0.5f, deathFocusY = 0.5f, deathDefocus = 1.0f;
	float crashFocus = 0, crashLids = 0, crashDrift = 0, crashWarmth = 0, crashFallback = 0;
	if ( wheelOnly ) {
		wheel = idMath::ClampFloat( 0, 1, player->GetWeaponWheelBlend() );
		wheel = wheel * wheel * ( 3 - 2 * wheel );
	} else {
		const int now = gameLocal.time;
		const bool dead = player->health <= 0;
		if ( !dead ) deathFxStart = -1;
		else if ( deathFxStart < 0 || now < deathFxStart ) deathFxStart = now;
		death = dead ? idMath::ClampFloat( 0, 1, ( now - deathFxStart ) / 1800.0f ) : 0;
		death = death * death * ( 3 - 2 * death );
		const float elapsed = dead ? ( now - deathFxStart ) / 1000.0f : 0;
		if ( dead ) {
			deathStrogg = player->IsStrogg() ? 1.0f : 0.0f;
			deathFallback = softFocusAvailable ? 0.0f : 1.0f;
			deathFocusX = deathFocusScreenX;
			deathFocusY = deathFocusScreenY;
			// When 3D hardware DoF already focuses the MP killer, skip redundant
			// 2D peripheral defocus so the optical pass stays 1-tap after impact.
			deathDefocus = deathSceneFocus ? 0.0f : 1.0f;
			// Elliptical peripheral tunnel closes steadily without moving the camera.
			deathTunnel = RetainedViewEase( ( elapsed - .3f ) / 2.1f );
			if ( !calm ) {
				// Visceral lethal impact surge + concussion defocus swell.
				shock = .85f * RetainedViewEase( elapsed / .05f ) * ( 1 - RetainedViewEase( ( elapsed - .12f ) / 1.28f ) );
				deathFocus = RetainedViewEase( elapsed / .32f ) * ( 1 - RetainedViewEase( ( elapsed - .32f ) / 1.25f ) );
				// One slow dying double-beat (lub-dub) settling cleanly to flatline stillness.
				const float beat1 = .85f * RetainedViewEase( ( elapsed - .46f ) / .12f ) * ( 1 - RetainedViewEase( ( elapsed - .58f ) / .34f ) );
				const float beat2 = .48f * RetainedViewEase( ( elapsed - .96f ) / .11f ) * ( 1 - RetainedViewEase( ( elapsed - 1.07f ) / .50f ) );
				deathPulse = idMath::ClampFloat( 0, 1, beat1 + beat2 );
				// Visor optical brackets flare cleanly on trauma/pulse then dim.
				deathVisor = idMath::ClampFloat( 0, 1, .24f * death + .34f * shock + .14f * deathPulse );
			} else {
				deathVisor = .22f * death;
			}
		}
		if ( dead || !RetainedCrashCamera() || now < crashFxStart ) {
			crashFxStart = -1;
			if ( !RetainedCrashCamera() ) {
				crashWakeStage = 0;
			}
		} else if ( crashFxStart >= 0 ) {
			crashFallback = softFocusAvailable ? 0.0f : 1.0f;
			const float sinceFade = ( now - crashFxStart ) / 1000.0f;
			if ( crashFxClosing ) {
				const float shut = RetainedViewEase( ( now - crashFxStart ) / float( Max( 1, crashFxDuration ) ) );
				crashLids = shut;
				crashFocus = idMath::ClampFloat( 0.0f, 1.0f, 0.25f + 0.75f * shut );
				crashDrift = calm ? 0.0f : 0.35f * shut;
				crashWarmth = 0.75f;
			} else {
				// Progressive recovery across the three authored wakes: the first
				// wake is heaviest and haziest; the final wake clears briskly into play.
				const float recoverExtra = crashWakeStage >= 3 ? 1800.0f : ( crashWakeStage == 2 ? 2050.0f : 2300.0f );
				const float driftScale = crashWakeStage >= 3 ? 0.44f : ( crashWakeStage == 2 ? 0.68f : 0.90f );
				const float lidHold = crashWakeStage >= 3 ? 0.62f : ( crashWakeStage == 2 ? 0.76f : 0.90f );
				const float opening = 1.0f - RetainedViewEase( ( now - crashFxStart ) / ( crashFxDuration + recoverExtra ) );
				const float lidOpening = 1.0f - RetainedViewEase( ( now - crashFxStart ) / ( crashFxDuration + recoverExtra * lidHold ) );
				// A single gentle concussive falter as vision returns, never a looping pulse.
				const float falterAmp = crashWakeStage >= 3 ? 0.12f : 0.18f;
				const float falter = calm ? 0.0f : falterAmp * RetainedViewEase( ( sinceFade - 1.8f ) / .7f ) *
					( 1.0f - RetainedViewEase( ( sinceFade - 2.5f ) / 1.6f ) );
				crashFocus = idMath::ClampFloat( 0.0f, 1.0f, opening + falter );
				crashLids = idMath::ClampFloat( 0.0f, 1.0f, lidOpening + falter * 0.45f );
				crashDrift = calm ? 0.0f : idMath::ClampFloat( 0.0f, 1.0f, ( opening * opening + falter * 1.4f ) * driftScale );
				crashWarmth = crashFocus > 0.001f || crashLids > 0.001f ? ( crashWakeStage >= 3 ? 0.68f : 0.90f ) : 0.0f;
			}
		}
		recovery = dead ? 0 : idMath::ClampFloat( 0, 1, ( recoveryFxUntil - now ) / 6000.0f );
		recovery = recovery * recovery * ( 3 - 2 * recovery );
	}
	if ( death <= 0 && recovery <= 0 && shock <= 0 && deathFocus <= 0 && deathTunnel <= 0 && deathPulse <= 0 &&
		wheel <= 0 && crashFocus <= 0 && crashLids <= 0 && crashDrift <= 0 ) {
		// Each frame also makes a wheel-only pass. Closed, it writes
		// nothing, so the document still holds the cached state.
		if ( !wheelOnly ) {
			lastViewFxValid = false;
		}
		return;
	}
	if ( !presentationFx ) {
		presentationFx = uiManager->FindGui( "guis/hud/view_effects.rui", true, true );
		lastViewFxValid = false;
	}
	if ( !presentationFx ) return;

	static const char *const kStateNames[ 17 ] = {
		"death_amount", "death_shock", "death_focus", "death_tunnel",
		"death_pulse", "death_focus_x", "death_focus_y", "death_strogg",
		"death_defocus", "death_visor", "death_fallback",
		"crash_focus", "crash_lids", "crash_drift", "crash_warmth", "crash_fallback",
		"recovery_amount"
	};
	const float nextState[ 17 ] = {
		death, shock, deathFocus, deathTunnel,
		deathPulse, deathFocusX, deathFocusY, deathStrogg,
		deathDefocus, deathVisor, deathFallback,
		crashFocus, crashLids, crashDrift, crashWarmth, crashFallback,
		recovery
	};
	const float nextWheelBlur = ( wheelSceneFocus || vrActive ) ? 0.0f : wheel;
	bool changed = !lastViewFxValid;
	for ( int i = 0; i < 17; ++i ) {
		if ( !lastViewFxValid || idMath::Fabs( nextState[ i ] - lastViewFxState[ i ] ) > 1e-5f ) {
			presentationFx->SetStateFloat( kStateNames[ i ], nextState[ i ] );
			lastViewFxState[ i ] = nextState[ i ];
			changed = true;
		}
	}
	// Separate submissions share a document but never blur the HUD or apply
	// recovery/death twice when InfluenceVision has already drawn its GUI.
	presentationFx->SetStateFloat( "wheel_amount", wheel );
	presentationFx->SetStateFloat( "wheel_blur", nextWheelBlur );
	if ( changed || wheel > 0.0f ) {
		presentationFx->StateChanged( gameLocal.time );
	}
	lastViewFxValid = true;
	presentationFx->Redraw( gameLocal.time );
}
