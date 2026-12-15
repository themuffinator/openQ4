// openQ4 additions to the SDK game sources; see src/game/LICENSE.
//
// Shared game implementation of CinematicDepthOfField.h, included once by
// PlayerView.cpp after Game_local.h. All state here is transient (zero save
// format or script-program changes).

#include "CinematicDepthOfFieldCore.h"
#include "CinematicDepthOfFieldTable.h"

static idCVar g_cinematicDof( "g_cinematicDof", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"engine-driven dynamic depth of field during campaign cinematics (also requires r_depthOfField 1)" );
static idCVar g_cinematicDofTable( "g_cinematicDofTable", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"apply per-scene campaign cinematic direction rules (rack focus, held subjects, lenses, logo exclusions)" );
static idCVar g_cinematicDofFStop( "g_cinematicDofFStop", "2.0", CVAR_GAME | CVAR_FLOAT,
	"base aperture (f-stop) for framed cinematic actors", 0.8f, 16.0f );
static idCVar g_cinematicDofMaxBlur( "g_cinematicDofMaxBlur", "16", CVAR_GAME | CVAR_FLOAT,
	"maximum cinematic depth-of-field blur radius in pixels at 1080p", 2.0f, 48.0f );
static idCVar g_cinematicDofDebug( "g_cinematicDofDebug", "0", CVAR_GAME | CVAR_INTEGER,
	"cinematic DoF diagnostics: 1 = log camera cuts and subject switches, 2 = also draw 3D candidate markers", 0, 2 );

namespace {

struct cinematicDofDiagnostics_t {
	cinematicDofState_t		state;
	cinematicDofResult_t	lastResult;
	idStr					lastMapName;
	idStr					lastCameraName;
	idStr					lastCameraDefName;
	idStr					lastSelectedName;
	idStr					lastRuleLabel;
	int						lastAnimFrame = -1;
	int						lastAnimCut = -1;
	int						lastLogTimeMsec = -1;
	int						cutCount = 0;
	int						evalCount = 0;
	bool					lastScriptOverride = false;
};

cinematicDofDiagnostics_t cinDofDiag;

idStr CinematicDof_ShortMapName( void ) {
	idStr map = gameLocal.GetMapName();
	map.StripFileExtension();
	map.StripPath();
	return map;
}

cinematicDofVec3_t CinematicDof_ToVec3( const idVec3 &v ) {
	cinematicDofVec3_t r;
	r.x = v.x;
	r.y = v.y;
	r.z = v.z;
	return r;
}

bool CinematicDof_IsVoicePlaying( const idEntity *ent ) {
	if ( ent == NULL || soundSystem == NULL ) {
		return false;
	}
	const int handle = ent->GetSoundEmitter();
	if ( handle <= 0 ) {
		return false;
	}
	idSoundEmitter *emitter = soundSystem->EmitterForIndex( SOUNDWORLD_GAME, handle );
	if ( emitter == NULL ) {
		return false;
	}
	return emitter->CurrentlyPlaying( SND_CHANNEL_VOICE )
		|| emitter->CurrentlyPlaying( SND_CHANNEL_VOICE2 );
}

bool CinematicDof_ActorSpeaking( idActor *actor ) {
	if ( actor == NULL ) {
		return false;
	}
	idEntity *headEnt = actor->GetHead();
	if ( headEnt != NULL ) {
		if ( headEnt->IsType( idAFAttachment::GetClassType() ) &&
			static_cast<idAFAttachment *>( headEnt )->IsLipSyncing() ) {
			return true;
		}
		if ( CinematicDof_IsVoicePlaying( headEnt ) ) {
			return true;
		}
	}
	if ( actor->IsType( idAI::GetClassType() ) && static_cast<idAI *>( actor )->IsSpeaking() ) {
		return true;
	}
	return CinematicDof_IsVoicePlaying( actor );
}

bool CinematicDof_GetJointWorldPos( idAnimatedEntity *ent, jointHandle_t joint, idVec3 &outPos ) {
	if ( ent == NULL || joint == INVALID_JOINT ) {
		return false;
	}
	idMat3 axis;
	if ( ent->GetPresentationJointWorldTransform( joint, outPos, axis ) ) {
		return true;
	}
	return ent->GetJointWorldTransform( joint, gameLocal.time, outPos, axis );
}

// Compute the live animated focus point (eyes/head, or best in-frustum joint
// for animated cinematic vehicles/ships) without relying on a stale physics
// origin during root-motion cinematic animations.
bool CinematicDof_EntityFocusPoint( idEntity *ent, const renderView_t &view, idVec3 &outPoint, float &outRadius ) {
	if ( ent == NULL || ent->IsHidden() ) {
		return false;
	}
	const idVec3 &viewOrg = view.vieworg;
	const idMat3 &viewAxis = view.viewaxis;
	if ( ent->IsType( idActor::GetClassType() ) ) {
		idActor *actor = static_cast<idActor *>( ent );
		idEntity *headEnt = actor->GetHead();
		if ( headEnt != NULL && !headEnt->IsHidden() ) {
			if ( headEnt->IsType( idAnimatedEntity::GetClassType() ) ) {
				idAnimatedEntity *headAnim = static_cast<idAnimatedEntity *>( headEnt );
				const jointHandle_t eyeJoint = actor->GetEyeOffsetJoint();
				if ( eyeJoint != INVALID_JOINT && CinematicDof_GetJointWorldPos( headAnim, eyeJoint, outPoint ) ) {
					outRadius = 11.0f;
					return true;
				}
			}
			const renderEntity_t *headRe = headEnt->GetRenderEntity();
			if ( headRe != NULL && headRe->hModel != NULL && !headRe->bounds.IsCleared() ) {
				outPoint = headRe->origin + headRe->bounds.GetCenter() * headRe->axis;
				outRadius = idMath::ClampFloat( 8.0f, 24.0f, headRe->bounds.GetRadius() * 0.75f );
				return true;
			}
		}
		const jointHandle_t headJoint = actor->GetHeadJoint();
		if ( headJoint != INVALID_JOINT && CinematicDof_GetJointWorldPos( actor, headJoint, outPoint ) ) {
			outRadius = 13.0f;
			return true;
		}
		// with a separate head the eye joint is a handle on the head's animator,
		// which means nothing on the body's
		const jointHandle_t eyeJoint = headEnt == NULL ? actor->GetEyeOffsetJoint() : INVALID_JOINT;
		if ( eyeJoint != INVALID_JOINT && CinematicDof_GetJointWorldPos( actor, eyeJoint, outPoint ) ) {
			outRadius = 12.0f;
			return true;
		}
		// Fall back to visual render bounds (upper head/chest region) if rendered
		// far from physics origin, else GetEyePosition().
		const renderEntity_t *re = actor->GetRenderEntity();
		const idVec3 eyePos = actor->GetEyePosition();
		if ( re != NULL && re->hModel != NULL && !re->bounds.IsCleared() ) {
			const idVec3 boundsCenter = re->origin + re->bounds.GetCenter() * re->axis;
			if ( ( boundsCenter - eyePos ).LengthSqr() > 48.0f * 48.0f ) {
				idVec3 topLocal = re->bounds.GetCenter();
				topLocal.z = idMath::Lerp( re->bounds[ 0 ].z, re->bounds[ 1 ].z, 0.80f );
				outPoint = re->origin + topLocal * re->axis;
				outRadius = idMath::ClampFloat( 10.0f, 48.0f, re->bounds.GetRadius() * 0.35f );
				return true;
			}
		}
		outPoint = eyePos;
		outRadius = 12.0f;
		return true;
	}

	if ( ent->IsType( idAnimated::GetClassType() ) ) {
		idAnimatedEntity *animEnt = static_cast<idAnimatedEntity *>( ent );
		idAnimator *animator = animEnt->GetAnimator();
		if ( animator != NULL ) {
			const int numJoints = animator->NumJoints();
			const float tanHalfX = idMath::Tan( DEG2RAD( idMath::ClampFloat( 5.0f, 165.0f, view.fov_x ) * 0.5f ) );
			const float tanHalfY = idMath::Tan( DEG2RAD( idMath::ClampFloat( 5.0f, 165.0f, view.fov_y ) * 0.5f ) );
			bool hasHeadJoints = false;
			for ( int j = 0; j < numJoints; ++j ) {
				const char *jname = animator->GetJointName( static_cast<jointHandle_t>( j ) );
				if ( jname != NULL && (
					idStr::FindText( jname, "head", false ) >= 0 ||
					idStr::FindText( jname, "neck", false ) >= 0 ||
					idStr::FindText( jname, "jaw", false ) >= 0 ||
					idStr::FindText( jname, "skull", false ) >= 0 ) ) {
					hasHeadJoints = true;
					break;
				}
			}

			if ( hasHeadJoints ) {
				bool foundBest = false;
				float bestScore = -1.0f;
				idVec3 bestPt = vec3_origin;
				for ( int j = 0; j < numJoints; ++j ) {
					const char *jname = animator->GetJointName( static_cast<jointHandle_t>( j ) );
					if ( jname == NULL ) {
						continue;
					}
					const bool isHead = idStr::FindText( jname, "head", false ) >= 0;
					if ( !isHead &&
						idStr::FindText( jname, "neck", false ) < 0 &&
						idStr::FindText( jname, "jaw", false ) < 0 &&
						idStr::FindText( jname, "skull", false ) < 0 ) {
						continue;
					}
					idVec3 jpos;
					if ( !CinematicDof_GetJointWorldPos( animEnt, static_cast<jointHandle_t>( j ), jpos ) ) {
						continue;
					}
					const idVec3 delta = jpos - viewOrg;
					const float d = delta * viewAxis[ 0 ];
					if ( d < 8.0f || d > 2800.0f ) {
						continue;
					}
					const float ndcX = -( delta * viewAxis[ 1 ] ) / ( d * tanHalfX );
					const float ndcY = ( delta * viewAxis[ 2 ] ) / ( d * tanHalfY );
					const bool inFrustum = idMath::Fabs( ndcX ) <= 1.15f && idMath::Fabs( ndcY ) <= 1.15f;
					if ( !inFrustum && ( idMath::Fabs( ndcX ) > 1.70f || idMath::Fabs( ndcY ) > 1.50f ) ) {
						continue;
					}
					const float r2 = ndcX * ndcX + ndcY * ndcY;
					const float centerW = std::exp( -2.0f * r2 );
					const float proxW = 1.0f / ( 1.0f + d / 350.0f );
					const float frustumW = inFrustum ? 1.0f : 0.15f;
					const float headW = isHead ? 1.15f : 1.0f;
					const float score = centerW * proxW * frustumW * headW;
					if ( !foundBest || score > bestScore ) {
						foundBest = true;
						bestScore = score;
						bestPt = jpos;
					}
				}
				if ( foundBest ) {
					outPoint = bestPt;
					const renderEntity_t *re = ent->GetRenderEntity();
					const float r = ( re != NULL && !re->bounds.IsCleared() ) ? re->bounds.GetRadius() * 0.25f : 14.0f;
					outRadius = idMath::ClampFloat( 10.0f, 36.0f, r );
					return true;
				}
				return false;
			}

			// Multi-joint non-character animated prop/vehicle (e.g. fleet ships, dropships):
			// pick the best centered in-frustum animated joint rather than a whole-model
			// bounding-box center that spans multiple distant sub-objects.
			if ( numJoints > 1 ) {
				bool foundBest = false;
				float bestScore = -1.0f;
				idVec3 bestPt = vec3_origin;
				for ( int j = 0; j < numJoints; ++j ) {
					const char *jname = animator->GetJointName( static_cast<jointHandle_t>( j ) );
					if ( jname != NULL && idStr::Icmp( jname, "origin" ) == 0 ) {
						continue;
					}
					idVec3 jpos;
					if ( !CinematicDof_GetJointWorldPos( animEnt, static_cast<jointHandle_t>( j ), jpos ) ) {
						continue;
					}
					const idVec3 delta = jpos - viewOrg;
					const float d = delta * viewAxis[ 0 ];
					if ( d < 8.0f || d > 4096.0f ) {
						continue;
					}
					const float ndcX = -( delta * viewAxis[ 1 ] ) / ( d * tanHalfX );
					const float ndcY = ( delta * viewAxis[ 2 ] ) / ( d * tanHalfY );
					if ( idMath::Fabs( ndcX ) > 1.15f || idMath::Fabs( ndcY ) > 1.15f ) {
						continue;
					}
					const float r2 = ndcX * ndcX + ndcY * ndcY;
					const float score = std::exp( -2.0f * r2 ) / ( 1.0f + d / 350.0f );
					if ( !foundBest || score > bestScore ) {
						foundBest = true;
						bestScore = score;
						bestPt = jpos;
					}
				}
				if ( foundBest ) {
					outPoint = bestPt;
					outRadius = 24.0f;
					return true;
				}
				return false;
			}
		}
		const renderEntity_t *re = ent->GetRenderEntity();
		if ( re != NULL && re->hModel != NULL && !re->bounds.IsCleared() ) {
			idVec3 localPt = re->bounds.GetCenter();
			localPt.z = idMath::Lerp( re->bounds[ 0 ].z, re->bounds[ 1 ].z, 0.72f );
			outPoint = re->origin + localPt * re->axis;
			outRadius = idMath::ClampFloat( 12.0f, 64.0f, re->bounds.GetRadius() * 0.35f );
			return true;
		}
	}
	return false;
}

bool CinematicDof_IsCharacterAnimated( idAnimated *anim ) {
	if ( anim == NULL || anim->IsHidden() ) {
		return false;
	}
	const renderEntity_t *re = anim->GetRenderEntity();
	if ( re == NULL || re->hModel == NULL ) {
		return false;
	}
	if ( CinematicDof_IsVoicePlaying( anim ) ) {
		return true;
	}
	idAnimator *animator = anim->GetAnimator();
	if ( animator != NULL ) {
		const int numJoints = animator->NumJoints();
		for ( int j = 0; j < numJoints; ++j ) {
			const char *jname = animator->GetJointName( static_cast<jointHandle_t>( j ) );
			if ( jname != NULL && (
				idStr::FindText( jname, "head", false ) >= 0 ||
				idStr::FindText( jname, "neck", false ) >= 0 ||
				idStr::FindText( jname, "jaw", false ) >= 0 ||
				idStr::FindText( jname, "skull", false ) >= 0 ) ) {
				return true;
			}
		}
	}
	return false;
}

// Solid world occlusion check so actors standing behind a wall in another room
// are never chosen as the shot's focus subject.
bool CinematicDof_IsPointVisible( const idVec3 &viewOrg, const idVec3 &targetPos, const idEntity *targetEnt, const idEntity *cameraEnt ) {
	const idVec3 delta = targetPos - viewOrg;
	const float dist = delta.Length();
	if ( dist <= 16.0f ) {
		return true;
	}
	// Stop slightly in front of the face center so the actor's own clip box
	// does not count as an occluding wall.
	const float stopDist = Max( 8.0f, dist - 14.0f );
	const idVec3 endPos = viewOrg + delta * ( stopDist / dist );
	trace_t tr;
	if ( !gameLocal.TracePoint( cameraEnt, tr, viewOrg, endPos, MASK_SOLID, cameraEnt ) ) {
		return true;
	}
	if ( tr.fraction >= 0.96f ) {
		return true;
	}
	if ( tr.c.entityNum >= 0 && tr.c.entityNum < MAX_GENTITIES ) {
		const idEntity *hit = gameLocal.entities[ tr.c.entityNum ];
		if ( hit == targetEnt || ( targetEnt != NULL && hit != NULL && hit->GetBindMaster() == targetEnt ) ) {
			return true;
		}
	}
	return false;
}

// Five-point median depth trace around frame center for establishing shots
// with no framed actor, avoiding wild jumps across narrow gaps or sky holes.
float CinematicDof_FallbackCenterDepth( const renderView_t &view, const idEntity *cameraEnt ) {
	static const float offsets[ 5 ][ 2 ] = {
		{ 0.0f, 0.0f },
		{ 0.12f, 0.0f },
		{ -0.12f, 0.0f },
		{ 0.0f, 0.10f },
		{ 0.0f, -0.10f }
	};
	const float tanX = idMath::Tan( DEG2RAD( idMath::ClampFloat( 10.0f, 150.0f, view.fov_x ) * 0.5f ) );
	const float tanY = idMath::Tan( DEG2RAD( idMath::ClampFloat( 10.0f, 150.0f, view.fov_y ) * 0.5f ) );
	float depths[ 5 ];
	int hits = 0;
	for ( int i = 0; i < 5; ++i ) {
		idVec3 dir = view.viewaxis[ 0 ]
			- view.viewaxis[ 1 ] * ( offsets[ i ][ 0 ] * tanX )
			+ view.viewaxis[ 2 ] * ( offsets[ i ][ 1 ] * tanY );
		dir.Normalize();
		trace_t tr;
		const idVec3 endPos = view.vieworg + dir * 2048.0f;
		if ( gameLocal.TracePoint( cameraEnt, tr, view.vieworg, endPos, MASK_OPAQUE, cameraEnt ) && tr.fraction < 1.0f ) {
			const float d = ( tr.endpos - view.vieworg ) * view.viewaxis[ 0 ];
			if ( d >= 12.0f ) {
				depths[ hits++ ] = d;
			}
		}
	}
	if ( hits == 0 ) {
		return 0.0f;	// fall back to GPU autofocus
	}
	// Insertion sort 1..5 entries and return the median.
	for ( int i = 1; i < hits; ++i ) {
		const float key = depths[ i ];
		int j = i - 1;
		while ( j >= 0 && depths[ j ] > key ) {
			depths[ j + 1 ] = depths[ j ];
			j--;
		}
		depths[ j + 1 ] = key;
	}
	return depths[ hits / 2 ];
}

bool CinematicDof_IsDummyCameraActor( const idEntity *ent ) {
	if ( ent == NULL ) {
		return true;
	}
	const char *name = ent->GetName();
	if ( name == NULL ) {
		return false;
	}
	return idStr::FindText( name, "cam_guy", false ) >= 0
		|| idStr::FindText( name, "dummy_char", false ) >= 0
		|| idStr::Icmp( name, "cin1_temp" ) == 0
		|| idStr::Icmp( name, "cin2_temp" ) == 0;
}

bool CinematicDof_ResolveNamedEntity( const char *name, const renderView_t &view, int &outEntityId, float &outDist, idVec3 &outPos ) {
	outEntityId = CIN_DOF_NO_ENTITY;
	outDist = 0.0f;
	outPos.Zero();
	if ( name == NULL || name[ 0 ] == '\0' ) {
		return false;
	}
	idEntity *ent = gameLocal.FindEntity( name );
	if ( ent == NULL || ent->IsHidden() ) {
		return false;
	}
	float radius = 12.0f;
	if ( !CinematicDof_EntityFocusPoint( ent, view, outPos, radius ) ) {
		if ( ent->IsType( idActor::GetClassType() ) || ent->IsType( idAnimated::GetClassType() ) ) {
			return false;
		}
		outPos = ent->GetPhysics()->GetAbsBounds().GetCenter();
	}
	const float dist = ( outPos - view.vieworg ) * view.viewaxis[ 0 ];
	if ( dist < 8.0f || dist > 4096.0f ) {
		return false;
	}
	outEntityId = ent->entityNumber;
	outDist = dist;
	return true;
}

void Cmd_CinematicDofStatus_f( const idCmdArgs &args ) {
	(void)args;
	const idCamera *cam = gameLocal.GetCamera();
	const bool rDofEnabled = cvarSystem->GetCVarBool( "r_depthOfField" );
	const cinematicDofResult_t &r = cinDofDiag.lastResult;
	gameLocal.Printf(
		"cinematicDof: enabled=%d table=%d r_depthOfField=%d activeCamera=%s def=%s map=%s frame=%d cut=%d "
		"mode=%s rule=%s scripted=%d amount=%.2f focus=%.1f fStop=%.2f focal=%.1f range=%.1f maxBlur=%.1f "
		"subject=%s(%d) speaking=%d score=%.3f candidates=%d cuts=%d evals=%d\n",
		g_cinematicDof.GetBool() ? 1 : 0,
		g_cinematicDofTable.GetBool() ? 1 : 0,
		rDofEnabled ? 1 : 0,
		cam != NULL ? cam->GetName() : "none",
		cinDofDiag.lastCameraDefName.Length() > 0 ? cinDofDiag.lastCameraDefName.c_str() : "none",
		cinDofDiag.lastMapName.Length() > 0 ? cinDofDiag.lastMapName.c_str() : CinematicDof_ShortMapName().c_str(),
		cinDofDiag.lastAnimFrame,
		cinDofDiag.lastAnimCut,
		CinematicDofCore_ModeName( r.mode ),
		cinDofDiag.lastRuleLabel.Length() > 0 ? cinDofDiag.lastRuleLabel.c_str() : "none",
		cinDofDiag.lastScriptOverride ? 1 : 0,
		r.amount,
		r.focusDistance,
		r.fStop,
		r.focalLength,
		r.focusRange,
		r.maxBlur,
		cinDofDiag.lastSelectedName.Length() > 0 ? cinDofDiag.lastSelectedName.c_str() : "none",
		r.selectedEntityId,
		r.selectedSpeaking ? 1 : 0,
		r.selectedScore,
		r.candidateCount,
		cinDofDiag.cutCount,
		cinDofDiag.evalCount );
}

}	// namespace

void CinematicDepthOfField::Reset( void ) {
	CinematicDofCore_Reset( cinDofDiag.state );
	cinDofDiag.lastResult = cinematicDofResult_t();
	cinDofDiag.lastMapName.Clear();
	cinDofDiag.lastCameraName.Clear();
	cinDofDiag.lastCameraDefName.Clear();
	cinDofDiag.lastSelectedName.Clear();
	cinDofDiag.lastRuleLabel.Clear();
	cinDofDiag.lastAnimFrame = -1;
	cinDofDiag.lastAnimCut = -1;
	cinDofDiag.lastLogTimeMsec = -1;
	cinDofDiag.cutCount = 0;
	cinDofDiag.evalCount = 0;
	cinDofDiag.lastScriptOverride = false;
}

void CinematicDepthOfField::NoteScriptedOverride( void ) {
	if ( cinDofDiag.state.active || cinDofDiag.state.currentBlend > 0.0f ) {
		CinematicDofCore_Reset( cinDofDiag.state );
	}
	cinDofDiag.lastResult = cinematicDofResult_t();
	cinDofDiag.lastScriptOverride = true;
}

void CinematicDepthOfField::RegisterCommands( void ) {
	cmdSystem->AddCommand( "cinematicDofStatus", Cmd_CinematicDofStatus_f, CMD_FL_GAME,
		"reports automatic cinematic depth-of-field subject, lens, and cut status" );
}

renderViewDepthOfField_t CinematicDepthOfField::Evaluate( const renderView_t &view ) {
	renderViewDepthOfField_t out;
	// with r_depthOfField off the renderer drops every request, so do not spend
	// a scene scan on one
	if ( gameLocal.isMultiplayer || view.asymmetricFov || !g_cinematicDof.GetBool() ||
		!cvarSystem->GetCVarBool( "r_depthOfField" ) ) {
		if ( cinDofDiag.state.active || cinDofDiag.state.currentBlend > 0.0f ) {
			CinematicDofCore_Reset( cinDofDiag.state );
		}
		cinDofDiag.lastResult = cinematicDofResult_t();
		cinDofDiag.lastScriptOverride = false;
		return out;
	}

	idCamera *camera = gameLocal.GetCamera();
	const bool isCinematicCamera = camera != NULL &&
		( camera->IsType( idCameraAnim::GetClassType() ) || camera->IsType( idCameraView::GetClassType() ) );

	cinematicDofConfig_t cfg;
	cfg.fStop = g_cinematicDofFStop.GetFloat();
	cfg.farFStop = Max( cfg.fStop, cfg.fStop + 0.8f );
	cfg.maxBlur = g_cinematicDofMaxBlur.GetFloat();

	cinematicDofCamera_t camData;
	camData.origin = CinematicDof_ToVec3( view.vieworg );
	camData.forward = CinematicDof_ToVec3( view.viewaxis[ 0 ] );
	camData.left = CinematicDof_ToVec3( view.viewaxis[ 1 ] );
	camData.up = CinematicDof_ToVec3( view.viewaxis[ 2 ] );
	camData.fovX = view.fov_x;
	camData.fovY = view.fov_y;
	camData.forcedCut = view.forceUpdate;
	camData.timeMsec = gameLocal.time;

	int animFrame = -1;
	int animCut = -1;
	const char *cameraDefName = "";
	if ( isCinematicCamera ) {
		camData.cameraEntityId = camera->entityNumber;
		if ( camera->IsType( idCameraAnim::GetClassType() ) ) {
			const idCameraAnim *camAnim = static_cast<const idCameraAnim *>( camera );
			camAnim->GetCurrentAnimFrame( animFrame, animCut );
			camData.cutIndex = animCut;
			if ( camAnim->GetCameraDef() != NULL ) {
				cameraDefName = camAnim->GetCameraDef()->GetName();
			}
		}
	}

	if ( !isCinematicCamera ) {
		const cinematicDofResult_t res = CinematicDofCore_Step(
			cinDofDiag.state, false, camData, NULL, 0, 0.0f, NULL, cfg );
		cinDofDiag.lastResult = res;
		cinDofDiag.lastAnimFrame = -1;
		cinDofDiag.lastAnimCut = -1;
		cinDofDiag.lastCameraName.Clear();
		cinDofDiag.lastCameraDefName.Clear();
		cinDofDiag.lastSelectedName.Clear();
		cinDofDiag.lastRuleLabel.Clear();
		cinDofDiag.lastScriptOverride = false;
		if ( res.amount > 0.001f ) {
			out.amount = res.amount;
			out.focusDistance = res.focusDistance;
			out.fStop = res.fStop;
			out.focalLength = res.focalLength;
			out.focusRange = res.focusRange;
			out.maxBlur = res.maxBlur;
		}
		return out;
	}

	// Gather in-frustum actor and animated-character candidates.
	struct rawCandidate_t {
		cinematicDofCandidate_t cand;
		idEntity *ent;
		float prelimScore;
	};
	rawCandidate_t raw[ CIN_DOF_MAX_CANDIDATES ];
	int rawCount = 0;

	idPlayer *localPlayer = gameLocal.GetLocalPlayer();
	const bool prevCut = CinematicDofCore_DetectCut( cinDofDiag.state, camData, cfg );
	const bool speakerHoldActive = !prevCut && cinDofDiag.state.lastSpeakerEntityId != CIN_DOF_NO_ENTITY
		&& camData.timeMsec <= cinDofDiag.state.speakerHoldUntilMsec;

	for ( int i = 0; i < gameLocal.num_entities && rawCount < CIN_DOF_MAX_CANDIDATES; ++i ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || ent->IsHidden() ) {
			continue;
		}
		// the class test first: most entities are neither, and the name and
		// joint scans below cost far more
		const bool isActor = ent->IsType( idActor::GetClassType() );
		if ( !isActor && !ent->IsType( idAnimated::GetClassType() ) ) {
			continue;
		}
		if ( CinematicDof_IsDummyCameraActor( ent ) ) {
			continue;
		}
		const bool isAnimChar = !isActor && CinematicDof_IsCharacterAnimated( static_cast<idAnimated *>( ent ) );
		if ( !isActor && !isAnimChar ) {
			continue;
		}
		idVec3 focusPt;
		float subjectRadius = 12.0f;
		if ( !CinematicDof_EntityFocusPoint( ent, view, focusPt, subjectRadius ) ) {
			continue;
		}
		// Never focus on the local player if the camera is at the player's own head.
		if ( ent == localPlayer && ( focusPt - view.vieworg ).LengthSqr() < 16.0f * 16.0f ) {
			continue;
		}

		cinematicDofCandidate_t c;
		c.entityId = ent->entityNumber;
		c.focusPoint = CinematicDof_ToVec3( focusPt );
		c.subjectRadius = subjectRadius;
		c.isActor = isActor;
		c.isAnimatedCinematic = isAnimChar;
		c.isSpeaking = isActor ? CinematicDof_ActorSpeaking( static_cast<idActor *>( ent ) )
			: CinematicDof_IsVoicePlaying( ent );
		c.visible = true;

		float depth = 0.0f;
		const float prelim = CinematicDofCore_ScoreCandidate(
			camData, c, cinDofDiag.state.trackedEntityId, cinDofDiag.state.lastSpeakerEntityId,
			speakerHoldActive, prevCut, depth );
		if ( prelim <= 0.0f ) {
			continue;
		}
		raw[ rawCount ].cand = c;
		raw[ rawCount ].ent = ent;
		raw[ rawCount ].prelimScore = prelim;
		rawCount++;
	}

	// Sort top candidates descending by preliminary score and perform world-solid
	// visibility traces on at most the top 8 so per-frame CPU cost stays trivial.
	for ( int i = 1; i < rawCount; ++i ) {
		const rawCandidate_t key = raw[ i ];
		int j = i - 1;
		while ( j >= 0 && raw[ j ].prelimScore < key.prelimScore ) {
			raw[ j + 1 ] = raw[ j ];
			j--;
		}
		raw[ j + 1 ] = key;
	}

	cinematicDofCandidate_t finalCands[ CIN_DOF_MAX_CANDIDATES ];
	const int checkLimit = Min( rawCount, 8 );
	int finalCount = 0;
	for ( int i = 0; i < checkLimit; ++i ) {
		const idVec3 pt( raw[ i ].cand.focusPoint.x, raw[ i ].cand.focusPoint.y, raw[ i ].cand.focusPoint.z );
		raw[ i ].cand.visible = CinematicDof_IsPointVisible( view.vieworg, pt, raw[ i ].ent, camera );
		if ( raw[ i ].cand.visible ) {
			finalCands[ finalCount++ ] = raw[ i ].cand;
		}
	}

	// Look up any per-scene direction rule for this map/camera/cut/frame.
	const idStr shortMap = CinematicDof_ShortMapName();
	const cinematicDofRule_t *rule = g_cinematicDofTable.GetBool()
		? CinematicDofTable_FindRule( shortMap.c_str(), camera->GetName(), animCut, animFrame )
		: NULL;
	cinematicDofOverride_t ov;
	const cinematicDofOverride_t *ovPtr = NULL;
	if ( rule != NULL ) {
		int ruleEntId = CIN_DOF_NO_ENTITY;
		float rulePrimaryDist = 0.0f;
		float ruleRackDist = 0.0f;
		idVec3 rulePos = vec3_origin;
		if ( rule->focusEntity != NULL ) {
			if ( CinematicDof_ResolveNamedEntity( rule->focusEntity, view, ruleEntId, rulePrimaryDist, rulePos ) ) {
				// Ensure the directed subject is present in finalCands so Core_Step can lock onto it.
				bool alreadyListed = false;
				for ( int i = 0; i < finalCount; ++i ) {
					if ( finalCands[ i ].entityId == ruleEntId ) {
						alreadyListed = true;
						break;
					}
				}
				if ( !alreadyListed && finalCount < CIN_DOF_MAX_CANDIDATES ) {
					idEntity *ruleEnt = gameLocal.entities[ ruleEntId ];
					cinematicDofCandidate_t rc;
					rc.entityId = ruleEntId;
					rc.focusPoint = CinematicDof_ToVec3( rulePos );
					rc.subjectRadius = 14.0f;
					rc.isActor = ruleEnt != NULL && ruleEnt->IsType( idActor::GetClassType() );
					rc.isAnimatedCinematic = !rc.isActor;
					rc.isSpeaking = rc.isActor && CinematicDof_ActorSpeaking( static_cast<idActor *>( ruleEnt ) );
					rc.visible = true;
					finalCands[ finalCount++ ] = rc;
				}
			}
		}
		if ( rule->rackToEntity != NULL ) {
			int rackEntId = CIN_DOF_NO_ENTITY;
			idVec3 rackPos = vec3_origin;
			CinematicDof_ResolveNamedEntity( rule->rackToEntity, view, rackEntId, ruleRackDist, rackPos );
		}
		ov = CinematicDofTable_BuildOverride( *rule, animFrame, ruleEntId, rulePrimaryDist, ruleRackDist );
		ovPtr = &ov;
	}

	// Only run the establishing center-depth trace when no visible actor is framed.
	const float fallbackDepth = ( finalCount == 0 && ( ovPtr == NULL || !ovPtr->disableDof ) )
		? CinematicDof_FallbackCenterDepth( view, camera )
		: 0.0f;

	const cinematicDofResult_t res = CinematicDofCore_Step(
		cinDofDiag.state, true, camData, finalCands, finalCount, fallbackDepth, ovPtr, cfg );

	cinDofDiag.evalCount++;
	if ( res.cutDetected ) {
		cinDofDiag.cutCount++;
	}
	cinDofDiag.lastResult = res;
	cinDofDiag.lastMapName = shortMap;
	cinDofDiag.lastCameraName = camera->GetName();
	cinDofDiag.lastCameraDefName = cameraDefName;
	cinDofDiag.lastRuleLabel = rule != NULL ? rule->label : "";
	cinDofDiag.lastAnimFrame = animFrame;
	cinDofDiag.lastAnimCut = animCut;
	cinDofDiag.lastScriptOverride = false;
	if ( res.selectedEntityId >= 0 && res.selectedEntityId < MAX_GENTITIES && gameLocal.entities[ res.selectedEntityId ] != NULL ) {
		cinDofDiag.lastSelectedName = gameLocal.entities[ res.selectedEntityId ]->GetName();
	} else {
		cinDofDiag.lastSelectedName.Clear();
	}

	const int debugLevel = g_cinematicDofDebug.GetInteger();
	if ( debugLevel >= 1 ) {
		if ( res.cutDetected || cinDofDiag.lastLogTimeMsec < 0 || gameLocal.time < cinDofDiag.lastLogTimeMsec ||
			gameLocal.time - cinDofDiag.lastLogTimeMsec >= 250 ) {
			cinDofDiag.lastLogTimeMsec = gameLocal.time;
			gameLocal.Printf(
				"CIN_DOF t=%d cam=%s frame=%d cut=%d%s mode=%s subject=%s(%d) spk=%d focus=%.1f f=%.2f rng=%.1f cands=%d\n",
				gameLocal.time, camera->GetName(), animFrame, animCut, res.cutDetected ? " [CUT]" : "",
				CinematicDofCore_ModeName( res.mode ),
				cinDofDiag.lastSelectedName.Length() > 0 ? cinDofDiag.lastSelectedName.c_str() : "none",
				res.selectedEntityId, res.selectedSpeaking ? 1 : 0,
				res.focusDistance, res.fStop, res.focusRange, res.candidateCount );
		}
	}
	if ( debugLevel >= 2 && gameRenderWorld != NULL ) {
		for ( int i = 0; i < finalCount; ++i ) {
			const idVec3 pt( finalCands[ i ].focusPoint.x, finalCands[ i ].focusPoint.y, finalCands[ i ].focusPoint.z );
			const bool chosen = finalCands[ i ].entityId == res.selectedEntityId;
			const idVec4 &col = chosen ? ( finalCands[ i ].isSpeaking ? colorYellow : colorGreen ) : colorCyan;
			gameRenderWorld->DebugBounds( col, idBounds( pt ).Expand( chosen ? 6.0f : 3.0f ), vec3_origin, gameLocal.msec );
		}
	}

	if ( res.amount > 0.001f ) {
		out.amount = res.amount;
		out.focusDistance = res.focusDistance;
		out.fStop = res.fStop;
		out.focalLength = res.focalLength;
		out.focusRange = res.focusRange;
		out.maxBlur = res.maxBlur;
	}
	return out;
}
