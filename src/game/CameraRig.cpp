//----------------------------------------------------------------
// CameraRig.cpp
//
// openQ4: the camera rig, a keyframed presentation camera for filming.
// See CameraRig.h and docs/user/camera-rig.md.
//----------------------------------------------------------------

#include "../idlib/precompiled.h"
#pragma hdrstop

#include "Game_local.h"
#include "ai/AI.h"
#include "CameraRig.h"

idCameraRig gameCameraRig;

static const int CAMRIG_MAX_KEYS = idCameraRig::MAX_KEYS;
// the renderer cvars the rig drives, saved when it starts and put back after
static const char *const camRigLensCVars[5] = {
	"r_dof", "r_dofFocusDistance", "r_dofFStop", "r_dofFocalLength", "r_dofFocusSpeed"
};
// counts the rigs Play starts; a queued demo speed step names the rig it came from
static int camRigPlaySerial = 0;

/*
===============
CamRig_Ease
===============
*/
static float CamRig_Ease( float u, int ease ) {
	u = idMath::ClampFloat( 0.0f, 1.0f, u );
	switch ( ease ) {
		case idCameraRig::EASE_IN:		return u * u;
		case idCameraRig::EASE_OUT:		return 1.0f - ( 1.0f - u ) * ( 1.0f - u );
		case idCameraRig::EASE_INOUT:	return u * u * ( 3.0f - 2.0f * u );
		default:						return u;
	}
}

/*
===============
CamRig_CatmullRom

A centripetal Catmull-Rom spline (Barry and Goldman's form) from p1 to p2:
it never loops or overshoots between unevenly spaced keys.
===============
*/
static idVec3 CamRig_CatmullRom( const idVec3 &p0, const idVec3 &p1, const idVec3 &p2, const idVec3 &p3, float u ) {
	const float d01 = idMath::Sqrt( ( p1 - p0 ).Length() );
	const float d12 = idMath::Sqrt( ( p2 - p1 ).Length() );
	const float d23 = idMath::Sqrt( ( p3 - p2 ).Length() );
	if ( d12 < 0.05f ) {
		return p1;
	}
	if ( d01 < 0.05f || d23 < 0.05f ) {
		return p1 + ( p2 - p1 ) * u;
	}
	const float t0 = 0.0f;
	const float t1 = t0 + d01;
	const float t2 = t1 + d12;
	const float t3 = t2 + d23;
	const float t = t1 + ( t2 - t1 ) * u;
	const idVec3 a1 = p0 * ( ( t1 - t ) / ( t1 - t0 ) ) + p1 * ( ( t - t0 ) / ( t1 - t0 ) );
	const idVec3 a2 = p1 * ( ( t2 - t ) / ( t2 - t1 ) ) + p2 * ( ( t - t1 ) / ( t2 - t1 ) );
	const idVec3 a3 = p2 * ( ( t3 - t ) / ( t3 - t2 ) ) + p3 * ( ( t - t2 ) / ( t3 - t2 ) );
	const idVec3 b1 = a1 * ( ( t2 - t ) / ( t2 - t0 ) ) + a2 * ( ( t - t0 ) / ( t2 - t0 ) );
	const idVec3 b2 = a2 * ( ( t3 - t ) / ( t3 - t1 ) ) + a3 * ( ( t - t1 ) / ( t3 - t1 ) );
	return b1 * ( ( t2 - t ) / ( t2 - t1 ) ) + b2 * ( ( t - t1 ) / ( t2 - t1 ) );
}

/*
===============
CamRig_UniformSpline

A uniform Catmull-Rom spline, for angles already unwrapped next to each other.
===============
*/
static idVec3 CamRig_UniformSpline( const idVec3 &p0, const idVec3 &p1, const idVec3 &p2, const idVec3 &p3, float u ) {
	const float u2 = u * u;
	const float u3 = u2 * u;
	return ( p1 * 2.0f + ( p2 - p0 ) * u + ( p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3 ) * u2 +
		( p1 * 3.0f - p0 - p2 * 3.0f + p3 ) * u3 ) * 0.5f;
}

static idVec3 CamRig_AnglesVec( const idAngles &a ) {
	return idVec3( a.pitch, a.yaw, a.roll );
}

// b's angles moved by whole turns to lie within half a turn of a
static idVec3 CamRig_Unwrap( const idVec3 &a, idVec3 b ) {
	for ( int i = 0; i < 3; i++ ) {
		b[ i ] = a[ i ] + idMath::AngleNormalize180( b[ i ] - a[ i ] );
	}
	return b;
}

/*
===============
idCameraRig::idCameraRig
===============
*/
idCameraRig::idCameraRig( void ) {
	hold = false;
	active = false;
	startTime = 0;
	lastEffectsTime = -1;
	lastSpeed = 0.0f;
	restoreSpeed = 1.0f;
	lensSaved = false;
	lastOrigin.Zero();
	lastAxis.Identity();
	lastFov = 90.0f;
	lastPovOnly = false;
	lastKey = -1;
	lastCut = false;
	for ( int i = 0; i < 2; i++ ) {
		for ( int k = 0; k < MAX_KEYS; k++ ) {
			lockedTargets[ i ][ k ] = -1;
		}
	}
}

/*
===============
CamRig_ParseKeyTime

A key time in milliseconds: the number read times scale (1000 for seconds).
It must lie within a day either way of the rig's start, so the int spans
between keys never overflow and no out-of-range value reaches Ftoi.
===============
*/
static bool CamRig_ParseKeyTime( idLexer &src, float scale, int &keyTime ) {
	const float value = src.ParseFloat() * scale;
	if ( FLOAT_IS_NAN( value ) || idMath::Fabs( value ) > 86400000.0f ) {
		src.Warning( "a key time must be within a day of the rig's start" );
		return false;
	}
	keyTime = idMath::Ftoi( value );
	return true;
}

/*
===============
idCameraRig::Parse
===============
*/
bool idCameraRig::Parse( const char *text, int length, const char *name ) {
	idLexer src( LEXFL_NOSTRINGCONCAT | LEXFL_NOSTRINGESCAPECHARS | LEXFL_ALLOWPATHNAMES | LEXFL_NOFATALERRORS );
	src.LoadMemory( text, length, name );
	if ( !src.IsLoaded() ) {
		return false;
	}

	idList<rigKey_t> parsed;
	bool parsedHold = false;
	rigKey_t key;
	key.time = 0;
	key.ease = EASE_LINEAR;
	key.cut = false;
	key.origin.Zero();
	key.orbitRadius = 160.0f;
	key.orbitHeight = 24.0f;
	key.orbitYaw = 0.0f;
	key.orbitLocal = false;
	key.clip = false;
	key.angles.Zero();
	key.lookAtPoint = false;
	key.lookAt.Zero();
	key.aimHeight = 16.0f;
	key.roll = 0.0f;
	key.fov = 90.0f;
	key.focus = FOCUS_OFF;
	key.focusDistance = 256.0f;
	key.fStop = 2.8f;
	key.focalLength = 0.0f;
	key.speed = 0.0f;
	key.shake = 0.0f;

	idToken token;
	while ( src.ReadToken( &token ) ) {
		if ( !token.Icmp( "hold" ) ) {
			parsedHold = true;
			continue;
		}
		if ( token.Icmp( "key" ) ) {
			src.Warning( "expected 'key' or 'hold', found '%s'", token.c_str() );
			return false;
		}
		if ( !src.ExpectTokenString( "{" ) ) {
			return false;
		}
		// a key keeps everything the key before it set, except its time and cut
		key.cut = false;
		bool haveTime = false;
		while ( true ) {
			if ( !src.ReadToken( &token ) ) {
				src.Warning( "unexpected end of file in a key" );
				return false;
			}
			if ( token == "}" ) {
				break;
			}
			if ( !token.Icmp( "time" ) ) {
				if ( !CamRig_ParseKeyTime( src, 1.0f, key.time ) ) {
					return false;
				}
				haveTime = true;
			} else if ( !token.Icmp( "seconds" ) ) {
				if ( !CamRig_ParseKeyTime( src, 1000.0f, key.time ) ) {
					return false;
				}
				haveTime = true;
			} else if ( !token.Icmp( "origin" ) ) {
				for ( int i = 0; i < 3; i++ ) {
					key.origin[ i ] = src.ParseFloat();
				}
				key.orbit.Clear();
				key.pov.Clear();
			} else if ( !token.Icmp( "orbit" ) ) {
				if ( !src.ReadToken( &token ) ) {
					return false;
				}
				key.orbit = token;
				key.orbitLocal = false;
				key.pov.Clear();
			} else if ( !token.Icmp( "pov" ) ) {
				if ( !src.ReadToken( &token ) ) {
					return false;
				}
				// the player's own view: position and aim both come from it
				key.pov = token;
				key.orbit.Clear();
				key.track.Clear();
				key.lookAtPoint = false;
			} else if ( !token.Icmp( "radius" ) ) {
				key.orbitRadius = src.ParseFloat();
			} else if ( !token.Icmp( "height" ) ) {
				key.orbitHeight = src.ParseFloat();
			} else if ( !token.Icmp( "yaw" ) ) {
				key.orbitYaw = src.ParseFloat();
			} else if ( !token.Icmp( "local" ) ) {
				key.orbitLocal = true;
			} else if ( !token.Icmp( "clip" ) ) {
				key.clip = true;
			} else if ( !token.Icmp( "noclip" ) ) {
				key.clip = false;
			} else if ( !token.Icmp( "angles" ) ) {
				key.angles.pitch = src.ParseFloat();
				key.angles.yaw = src.ParseFloat();
				key.angles.roll = src.ParseFloat();
				key.roll = key.angles.roll;
				key.lookAtPoint = false;
				key.track.Clear();
				key.pov.Clear();
			} else if ( !token.Icmp( "lookat" ) ) {
				for ( int i = 0; i < 3; i++ ) {
					key.lookAt[ i ] = src.ParseFloat();
				}
				key.lookAtPoint = true;
				key.track.Clear();
				key.pov.Clear();
			} else if ( !token.Icmp( "track" ) ) {
				if ( !src.ReadToken( &token ) ) {
					return false;
				}
				key.track = token;
				key.lookAtPoint = false;
				key.pov.Clear();
			} else if ( !token.Icmp( "aimheight" ) ) {
				key.aimHeight = src.ParseFloat();
			} else if ( !token.Icmp( "roll" ) ) {
				key.roll = src.ParseFloat();
			} else if ( !token.Icmp( "fov" ) ) {
				key.fov = idMath::ClampFloat( 5.0f, 150.0f, src.ParseFloat() );
			} else if ( !token.Icmp( "focus" ) ) {
				if ( !src.ReadToken( &token ) ) {
					return false;
				}
				if ( !token.Icmp( "off" ) ) {
					key.focus = FOCUS_OFF;
				} else if ( !token.Icmp( "track" ) ) {
					key.focus = FOCUS_TARGET;
				} else if ( !token.Icmp( "auto" ) ) {
					key.focus = FOCUS_AUTO;
				} else if ( token.type == TT_NUMBER ) {
					key.focus = FOCUS_DISTANCE;
					key.focusDistance = token.GetFloatValue();
				} else {
					src.Warning( "focus takes off, track, auto or a distance, not '%s'", token.c_str() );
					return false;
				}
			} else if ( !token.Icmp( "fstop" ) ) {
				key.fStop = idMath::ClampFloat( 0.5f, 64.0f, src.ParseFloat() );
			} else if ( !token.Icmp( "focal" ) ) {
				key.focalLength = idMath::ClampFloat( 0.0f, 1200.0f, src.ParseFloat() );
			} else if ( !token.Icmp( "speed" ) ) {
				key.speed = idMath::ClampFloat( 0.0f, 16.0f, src.ParseFloat() );
			} else if ( !token.Icmp( "shake" ) ) {
				key.shake = idMath::ClampFloat( 0.0f, 10.0f, src.ParseFloat() );
			} else if ( !token.Icmp( "ease" ) ) {
				if ( !src.ReadToken( &token ) ) {
					return false;
				}
				if ( !token.Icmp( "linear" ) ) {
					key.ease = EASE_LINEAR;
				} else if ( !token.Icmp( "in" ) ) {
					key.ease = EASE_IN;
				} else if ( !token.Icmp( "out" ) ) {
					key.ease = EASE_OUT;
				} else if ( !token.Icmp( "inout" ) ) {
					key.ease = EASE_INOUT;
				} else {
					src.Warning( "ease takes linear, in, out or inout, not '%s'", token.c_str() );
					return false;
				}
			} else if ( !token.Icmp( "cut" ) ) {
				key.cut = true;
			} else {
				src.Warning( "unknown key field '%s'", token.c_str() );
				return false;
			}
		}
		if ( src.HadError() ) {
			// a malformed number reads as 0; the lexer has already named its line
			return false;
		}
		if ( !haveTime ) {
			src.Warning( "a key needs a time" );
			return false;
		}
		if ( parsed.Num() > 0 && key.time <= parsed[ parsed.Num() - 1 ].time ) {
			src.Warning( "key times must increase (%d after %d)", key.time, parsed[ parsed.Num() - 1 ].time );
			return false;
		}
		if ( parsed.Num() >= CAMRIG_MAX_KEYS ) {
			src.Warning( "a rig holds at most %d keys", CAMRIG_MAX_KEYS );
			return false;
		}
		parsed.Append( key );
	}
	if ( src.HadError() ) {
		return false;
	}
	if ( parsed.Num() == 0 ) {
		gameLocal.Printf( "camRig: '%s' has no keys\n", name );
		return false;
	}
	keys = parsed;
	hold = parsedHold;
	return true;
}

/*
===============
idCameraRig::Load
===============
*/
bool idCameraRig::Load( const char *name ) {
	idStr path = name;
	path.BackSlashesToSlashes();
	if ( path.Find( ".." ) >= 0 || path.Find( ':' ) >= 0 ) {
		gameLocal.Printf( "camRig: '%s' is not a rig name\n", name );
		return false;
	}
	if ( idStr::Icmpn( path.c_str(), "cameras/", 8 ) ) {
		path = va( "cameras/%s", path.c_str() );
	}
	path.DefaultFileExtension( ".camrig" );
	char *buffer = NULL;
	const int length = fileSystem->ReadFile( path.c_str(), reinterpret_cast<void **>( &buffer ) );
	if ( length <= 0 || buffer == NULL ) {
		gameLocal.Printf( "camRig: cannot read '%s'\n", path.c_str() );
		return false;
	}
	const bool ok = Parse( buffer, length, path.c_str() );
	fileSystem->FreeFile( buffer );
	if ( ok ) {
		// a rig still playing keeps its own name until Play ends it
		loadedName = path;
	}
	return ok;
}

/*
===============
idCameraRig::Play
===============
*/
void idCameraRig::Play( const char *then ) {
	float speedBefore = cvarSystem->GetCVarFloat( "mvd_scale" );
	if ( active ) {
		// a rig cut short by this one hands on nothing, like one a seek ends.
		// The demo speed to come back to is the one from before its ramp, which
		// its Stop queues ahead of everything else; a step of that ramp still
		// queued does nothing once this rig has started.
		if ( lastSpeed > 0.0f ) {
			speedBefore = restoreSpeed;
		}
		thenCommand.Clear();
		Stop();
	}
	rigName = loadedName;
	startTime = gameLocal.time;
	camRigPlaySerial++;
	lastEffectsTime = -1;
	lastSpeed = 0.0f;
	restoreSpeed = speedBefore > 0.0f ? speedBefore : 1.0f;
	lastKey = -1;
	lastCut = false;
	thenCommand = then != NULL ? then : "";
	for ( int i = 0; i < 2; i++ ) {
		for ( int k = 0; k < keys.Num() && k < CAMRIG_MAX_KEYS; k++ ) {
			lastPoints[ i ][ k ] = keys[ k ].origin;
		}
		for ( int k = 0; k < CAMRIG_MAX_KEYS; k++ ) {
			lockedTargets[ i ][ k ] = -1;
		}
	}
	for ( int k = 0; k < CAMRIG_MAX_KEYS; k++ ) {
		orbitSwing[ k ] = 0.0f;
		orbitSwingTime[ k ] = -1;
		orbitCentered[ k ] = false;
		clipScale[ k ] = 1.0f;
	}
	for ( int k = 0; k < keys.Num() && k < CAMRIG_MAX_KEYS; k++ ) {
		lastPovEye[ k ] = keys[ k ].origin;
		lastPovAngles[ k ] = keys[ k ].angles;
	}
	lastPovOnly = false;
	if ( !lensSaved ) {
		for ( int i = 0; i < 5; i++ ) {
			savedLens[ i ] = cvarSystem->GetCVarString( camRigLensCVars[ i ] );
		}
		lensSaved = true;
	}
	active = true;
	gameLocal.Printf( "CAMRIG_START name=%s keys=%d length=%d time=%d then=\"%s\"\n", rigName.c_str(), keys.Num(),
		keys[ keys.Num() - 1 ].time, startTime, thenCommand.c_str() );
}

/*
===============
idCameraRig::RestoreLens
===============
*/
void idCameraRig::RestoreLens( void ) {
	if ( !lensSaved ) {
		return;
	}
	for ( int i = 0; i < 5; i++ ) {
		cvarSystem->SetCVarString( camRigLensCVars[ i ], savedLens[ i ].c_str() );
	}
	lensSaved = false;
}

/*
===============
idCameraRig::Stop
===============
*/
void idCameraRig::Stop( void ) {
	if ( !active ) {
		return;
	}
	active = false;
	RestoreLens();
	gameLocal.Printf( "CAMRIG_END name=%s time=%d\n", rigName.c_str(), gameLocal.time - startTime );
	// at once, ahead of anything a script queued behind the shot: the speed the
	// rig ramped comes back first, then whatever the shot hands on to. Steps of
	// the ramp still queued behind them find the rig ended and change nothing
	// (CamRig_Speed_f). Only a playing demo ramps, and a seek has already left
	// DEMO_PLAYING when it ends the rig, so this does not test the demo state
	// again; the command runs once the seek has the demo playing, and outside a
	// demo demoSpeed does nothing.
	// A ramp that ended on the speed it started from may still have steps
	// queued that will now be dropped, so the speed in effect is checked too.
	idStr next;
	if ( lastSpeed > 0.0f && ( idMath::Fabs( lastSpeed - restoreSpeed ) > 0.001f
			|| idMath::Fabs( cvarSystem->GetCVarFloat( "mvd_scale" ) - restoreSpeed ) > 0.001f ) ) {
		next += va( "demoSpeed %.3f\n", restoreSpeed );
	}
	lastSpeed = 0.0f;
	if ( thenCommand.Length() ) {
		next += thenCommand;
		next += "\n";
		thenCommand.Clear();
	}
	if ( next.Length() ) {
		cmdSystem->BufferCommandText( CMD_EXEC_INSERT, next.c_str() );
	}
}

/*
===============
idCameraRig::RigTime
===============
*/
int idCameraRig::RigTime( void ) const {
	return gameLocal.time - startTime;
}

/*
===============
idCameraRig::MapShutdown
===============
*/
void idCameraRig::MapShutdown( void ) {
	if ( active ) {
		// a seek or a level change ends the shot without running what follows it
		thenCommand.Clear();
		Stop();
	}
}

/*
===============
idCameraRig::ResolveTarget

A target is a player's name (colours ignored), an entity's name, or
class:<prefix>, the living actor of that class nearest the camera.
===============
*/
bool idCameraRig::ResolveTarget( const char *name, const idVec3 &nearPoint, idVec3 &point, float &facing,
		const idEntity **entity, int *lock ) const {
	if ( name == NULL || !name[ 0 ] ) {
		return false;
	}
	const idEntity *found = NULL;
	if ( lock != NULL && *lock >= 0 ) {
		// a class: target stays on the actor it first chose while that one lives
		idEntityPtr<idEntity> locked;
		if ( locked.SetSpawnId( *lock ) && locked.GetEntity() != NULL && locked.GetEntity()->health > 0 ) {
			found = locked.GetEntity();
		} else {
			*lock = -1;
		}
	}
	if ( found == NULL && !idStr::Icmpn( name, "class:", 6 ) ) {
		// class:<prefix>@<target>: the actor of that class nearest the target
		idStr prefixText = name + 6;
		idVec3 anchor = nearPoint;
		const int at = prefixText.Find( '@' );
		if ( at >= 0 ) {
			const idStr anchorName = prefixText.Right( prefixText.Length() - at - 1 );
			prefixText = prefixText.Left( at );
			float anchorFacing = 0.0f;
			idVec3 anchorPoint;
			if ( ResolveTarget( anchorName.c_str(), nearPoint, anchorPoint, anchorFacing ) ) {
				anchor = anchorPoint;
			}
		}
		const char *prefix = prefixText.c_str();
		const int prefixLength = prefixText.Length();
		float best = idMath::INFINITY;
		for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
			if ( !ent->IsType( idActor::GetClassType() ) || ent->health <= 0 || ent->IsHidden() ) {
				continue;
			}
			if ( idStr::Icmpn( ent->spawnArgs.GetString( "classname" ), prefix, prefixLength ) ) {
				continue;
			}
			const float distance = ( ent->GetPhysics()->GetOrigin() - anchor ).LengthSqr();
			if ( distance < best ) {
				best = distance;
				found = ent;
			}
		}
		if ( found != NULL && lock != NULL ) {
			*lock = gameLocal.GetSpawnId( found );
		}
	} else if ( found == NULL ) {
		for ( int i = 0; i < MAX_CLIENTS && found == NULL; i++ ) {
			idEntity *ent = gameLocal.entities[ i ];
			if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
				continue;
			}
			idStr playerName = gameLocal.userInfo[ i ].GetString( "ui_name" );
			playerName.RemoveColors();
			if ( !playerName.Icmp( name ) ) {
				found = ent;
			}
		}
		if ( found == NULL ) {
			found = gameLocal.FindEntity( name );
		}
	}
	if ( found == NULL ) {
		return false;
	}
	point = found->GetPhysics()->GetAbsBounds().GetCenter();
	if ( entity != NULL ) {
		*entity = found;
	}
	if ( found->IsType( idPlayer::GetClassType() ) ) {
		facing = static_cast<const idPlayer *>( found )->viewAngles.yaw;
	} else {
		facing = found->GetPhysics()->GetAxis()[ 0 ].ToYaw();
	}
	return true;
}

/*
===============
idCameraRig::KeyPosition
===============
*/
bool idCameraRig::KeyPov( int index, idVec3 &eye, idAngles &angles ) {
	const rigKey_t &key = keys[ index ];
	if ( !key.pov.Length() ) {
		return false;
	}
	const int slot = Min( index, CAMRIG_MAX_KEYS - 1 );
	idVec3 center;
	float facing = 0.0f;
	const idEntity *target = NULL;
	if ( ResolveTarget( key.pov.c_str(), lastOrigin, center, facing, &target ) && target != NULL &&
		 target->IsType( idPlayer::GetClassType() ) ) {
		const idPlayer *player = static_cast<const idPlayer *>( target );
		lastPovEye[ slot ] = player->GetEyePosition();
		lastPovAngles[ slot ] = player->viewAngles;
		lastPovAngles[ slot ].roll = 0.0f;
	}
	eye = lastPovEye[ slot ];
	angles = lastPovAngles[ slot ];
	return true;
}

/*
===============
idCameraRig::KeyPosition
===============
*/
idVec3 idCameraRig::KeyPosition( int index ) {
	const rigKey_t &key = keys[ index ];
	idVec3 eye;
	idAngles povAngles;
	if ( KeyPov( index, eye, povAngles ) ) {
		return eye;
	}
	if ( !key.orbit.Length() ) {
		return key.origin;
	}
	idVec3 &last = lastPoints[ 0 ][ Min( index, CAMRIG_MAX_KEYS - 1 ) ];
	idVec3 center;
	float facing = 0.0f;
	const idEntity *target = NULL;
	if ( !ResolveTarget( key.orbit.c_str(), last, center, facing, &target, &lockedTargets[ 0 ][ Min( index, CAMRIG_MAX_KEYS - 1 ) ] ) ) {
		return last;	// a target that left keeps its last place
	}
	const int slot = Min( index, CAMRIG_MAX_KEYS - 1 );
	orbitCenter[ slot ] = center;
	orbitCentered[ slot ] = true;
	orbitClearance[ slot ] = 16.0f;
	float radius = key.orbitRadius;
	float clearance = 16.0f;
	if ( target != NULL ) {
		// never inside the subject: a big monster keeps the camera further out
		const idBounds &bounds = target->GetPhysics()->GetBounds();
		const float reach = 0.5f * Max( bounds[ 1 ].x - bounds[ 0 ].x, bounds[ 1 ].y - bounds[ 0 ].y );
		clearance = reach * 1.5f + 16.0f;
		orbitClearance[ slot ] = clearance;
		radius = Max( radius, clearance + 8.0f );
	}
	const float baseYaw = key.orbitYaw + ( key.orbitLocal ? facing : 0.0f );
	float &swing = orbitSwing[ slot ];
	float yaw = DEG2RAD( baseYaw + swing );
	idVec3 position = center + idVec3( idMath::Cos( yaw ) * radius, idMath::Sin( yaw ) * radius, key.orbitHeight );
	clipScale[ slot ] = 1.0f;
	if ( key.clip && target != NULL ) {
		// a wall between the subject and the camera: swing round the subject to the
		// nearest clear side (slewed, so the move stays a move), else pull in short
		// of the wall; the lens widens to keep the framing the key asked for
		static const float swings[] = { 0.0f, 25.0f, -25.0f, 50.0f, -50.0f, 80.0f, -80.0f };
		const float full = idVec3( radius, 0.0f, key.orbitHeight ).Length();
		float wanted = swing;
		float bestFree = -1.0f;
		for ( int s = 0; s < (int)( sizeof( swings ) / sizeof( swings[ 0 ] ) ); s++ ) {
			const float tryYaw = DEG2RAD( baseYaw + swings[ s ] );
			const idVec3 probe = center + idVec3( idMath::Cos( tryYaw ) * radius, idMath::Sin( tryYaw ) * radius, key.orbitHeight );
			trace_t trace;
			trace.fraction = 1.0f;	// a trace with no clip world fills nothing in: a clear line
			gameLocal.TracePoint( target, trace, center, probe, MASK_SOLID, target );
			const float free = full * trace.fraction;
			if ( free > bestFree + 1.0f ) {
				bestFree = free;
				wanted = swings[ s ];
			}
			if ( trace.fraction >= 1.0f ) {
				break;
			}
		}
		const int now = gameLocal.time;
		// the first look settles at once; after that the camera swings 90 degrees a second
		const float step = orbitSwingTime[ slot ] < 0 ? 360.0f : 90.0f * Max( 0, now - orbitSwingTime[ slot ] ) * 0.001f;
		orbitSwingTime[ slot ] = now;
		swing += idMath::ClampFloat( -step, step, wanted - swing );
		yaw = DEG2RAD( baseYaw + swing );
		position = center + idVec3( idMath::Cos( yaw ) * radius, idMath::Sin( yaw ) * radius, key.orbitHeight );
		trace_t trace;
		trace.fraction = 1.0f;
		gameLocal.TracePoint( target, trace, center, position, MASK_SOLID, target );
		if ( trace.fraction < 1.0f ) {
			idVec3 dir = position - center;
			const float length = dir.Normalize();
			const float kept = Max( Min( clearance, length ), length * trace.fraction - 12.0f );
			position = center + dir * kept;
			clipScale[ slot ] = idMath::ClampFloat( 1.0f, 3.0f, length / Max( 1.0f, kept ) );
		}
	}
	last = position;
	return last;
}

/*
===============
idCameraRig::KeyAimPoint
===============
*/
bool idCameraRig::KeyAimPoint( int index, idVec3 &point ) {
	const rigKey_t &key = keys[ index ];
	if ( key.lookAtPoint ) {
		point = key.lookAt;
		return true;
	}
	if ( !key.track.Length() ) {
		return false;
	}
	idVec3 &last = lastPoints[ 1 ][ Min( index, CAMRIG_MAX_KEYS - 1 ) ];
	float facing = 0.0f;
	idVec3 center;
	if ( ResolveTarget( key.track.c_str(), lastOrigin, center, facing, NULL, &lockedTargets[ 1 ][ Min( index, CAMRIG_MAX_KEYS - 1 ) ] ) ) {
		last = center + idVec3( 0.0f, 0.0f, key.aimHeight );
	}
	point = last;
	return true;
}

/*
===============
idCameraRig::KeyAngles
===============
*/
idAngles idCameraRig::KeyAngles( int index, const idVec3 &position ) {
	idVec3 eye;
	idAngles povAngles;
	if ( KeyPov( index, eye, povAngles ) ) {
		return povAngles;
	}
	idVec3 aim;
	if ( KeyAimPoint( index, aim ) && ( aim - position ).LengthSqr() > 1.0f ) {
		idAngles angles = ( aim - position ).ToAngles();
		angles.roll = keys[ index ].roll;
		return angles;
	}
	idAngles angles = keys[ index ].angles;
	angles.roll = keys[ index ].roll;
	return angles;
}

/*
===============
idCameraRig::Evaluate
===============
*/
void idCameraRig::Evaluate( int rigTime, idVec3 &origin, idAngles &angles, float &fov, float &focusDistance,
		int &focus, float &fStop, float &focalLength, float &speed, bool &povOnly, int &keyIndex ) {
	const int count = keys.Num();
	int i = 0;
	while ( i + 1 < count && keys[ i + 1 ].time <= rigTime ) {
		i++;
	}
	keyIndex = i;
	int j = Min( i + 1, count - 1 );
	float u = 0.0f;
	if ( j != i && !keys[ j ].cut ) {
		u = CamRig_Ease( static_cast<float>( rigTime - keys[ i ].time ) / static_cast<float>( keys[ j ].time - keys[ i ].time ),
			keys[ i ].ease );
	} else {
		j = i;
	}
	const rigKey_t &a = keys[ i ];
	const rigKey_t &b = keys[ j ];
	// resting on one player's own view: the game draws it, weapon and all
	povOnly = a.pov.Length() && ( j == i || !a.pov.Icmp( b.pov ) );

	// position: the neighbours shape the curve unless a cut separates them
	const idVec3 p1 = KeyPosition( i );
	const idVec3 p2 = KeyPosition( j );
	const bool havePrev = i > 0 && !keys[ i ].cut;
	const bool haveNext = j + 1 < count && j != i && !keys[ j + 1 ].cut;
	const idVec3 p0 = havePrev ? KeyPosition( i - 1 ) : p1 * 2.0f - p2;
	const idVec3 p3 = haveNext ? KeyPosition( j + 1 ) : p2 * 2.0f - p1;
	origin = ( j == i ) ? p1 : CamRig_CatmullRom( p0, p1, p2, p3, u );
	if ( j != i ) {
		// between keys too, a move to or from a clipped orbit stays on its subject's side of walls
		const int sa = Min( i, CAMRIG_MAX_KEYS - 1 );
		const int sb = Min( j, CAMRIG_MAX_KEYS - 1 );
		const bool ca = a.clip && orbitCentered[ sa ];
		const bool cb = b.clip && orbitCentered[ sb ];
		if ( ca || cb ) {
			const idVec3 centre = ca && cb ? orbitCenter[ sa ] + ( orbitCenter[ sb ] - orbitCenter[ sa ] ) * u
				: ( ca ? orbitCenter[ sa ] : orbitCenter[ sb ] );
			trace_t trace;
			trace.fraction = 1.0f;
			gameLocal.TracePoint( NULL, trace, centre, origin, MASK_SOLID, NULL );
			if ( trace.fraction < 1.0f ) {
				idVec3 dir = origin - centre;
				const float length = dir.Normalize();
				// short of the wall, but never inside the subject
				const float clearance = ca && cb ? Max( orbitClearance[ sa ], orbitClearance[ sb ] )
					: ( ca ? orbitClearance[ sa ] : orbitClearance[ sb ] );
				origin = centre + dir * Max( Min( clearance, length ), length * trace.fraction - 12.0f );
			}
		}
	}

	// aim: two keys that look at something look at the point between them
	idVec3 aim1, aim2;
	if ( j != i && KeyAimPoint( i, aim1 ) && KeyAimPoint( j, aim2 ) ) {
		idVec3 aim0, aim3;
		if ( !havePrev || !KeyAimPoint( i - 1, aim0 ) ) {
			aim0 = aim1 * 2.0f - aim2;
		}
		if ( !haveNext || !KeyAimPoint( j + 1, aim3 ) ) {
			aim3 = aim2 * 2.0f - aim1;
		}
		const idVec3 aim = CamRig_CatmullRom( aim0, aim1, aim2, aim3, u );
		angles = ( aim - origin ).LengthSqr() > 1.0f ? ( aim - origin ).ToAngles() : KeyAngles( i, p1 );
		angles.roll = a.roll + ( b.roll - a.roll ) * u;
	} else if ( j == i ) {
		angles = KeyAngles( i, origin );
	} else {
		const idVec3 q1 = CamRig_AnglesVec( KeyAngles( i, p1 ) );
		const idVec3 q2 = CamRig_Unwrap( q1, CamRig_AnglesVec( KeyAngles( j, p2 ) ) );
		// p0 and p3 already hold the neighbours' positions whenever they shape the curve
		const idVec3 q0 = havePrev ? CamRig_Unwrap( q1, CamRig_AnglesVec( KeyAngles( i - 1, p0 ) ) ) : q1 * 2.0f - q2;
		const idVec3 q3 = haveNext ? CamRig_Unwrap( q2, CamRig_AnglesVec( KeyAngles( j + 1, p3 ) ) ) : q2 * 2.0f - q1;
		const idVec3 q = CamRig_UniformSpline( q0, q1, q2, q3, u );
		angles.Set( q.x, q.y, q.z );
	}

	// handheld wobble: a few incommensurate sines, the same on every run
	const float shake = a.shake + ( b.shake - a.shake ) * u;
	if ( shake > 0.0f ) {
		const float s = rigTime * 0.001f;
		angles.pitch += shake * ( 0.6f * idMath::Sin( s * 2.31f ) + 0.3f * idMath::Sin( s * 5.73f + 1.0f ) + 0.1f * idMath::Sin( s * 13.1f + 2.0f ) );
		angles.yaw += shake * ( 0.6f * idMath::Sin( s * 1.87f + 0.5f ) + 0.3f * idMath::Sin( s * 4.91f + 2.5f ) + 0.1f * idMath::Sin( s * 11.3f + 4.0f ) );
		angles.roll += shake * 0.3f * idMath::Sin( s * 1.13f + 3.0f );
	}

	fov = a.fov + ( b.fov - a.fov ) * u;
	// an orbit a wall pulled in widens the lens so the subject keeps its size;
	// the widening stops at 100 degrees, and never narrows a wider key
	const float widen = clipScale[ Min( i, CAMRIG_MAX_KEYS - 1 ) ] + ( clipScale[ Min( j, CAMRIG_MAX_KEYS - 1 ) ] - clipScale[ Min( i, CAMRIG_MAX_KEYS - 1 ) ] ) * u;
	if ( widen > 1.001f ) {
		fov = Min( Max( 100.0f, fov ), RAD2DEG( 2.0f * idMath::ATan( idMath::Tan( DEG2RAD( fov ) * 0.5f ) * widen ) ) );
	}
	fStop = a.fStop + ( b.fStop - a.fStop ) * u;
	focalLength = a.focalLength + ( b.focalLength - a.focalLength ) * u;
	focus = a.focus != FOCUS_OFF ? a.focus : b.focus;
	focusDistance = a.focusDistance + ( b.focusDistance - a.focusDistance ) * u;
	if ( focus == FOCUS_TARGET ) {
		idVec3 aim;
		if ( KeyAimPoint( u < 0.5f ? i : j, aim ) ) {
			focusDistance = ( aim - origin ).Length();
		}
	}
	speed = ( a.speed > 0.0f && b.speed > 0.0f ) ? a.speed + ( b.speed - a.speed ) * u : a.speed;
}

/*
===============
idCameraRig::ApplyLens
===============
*/
void idCameraRig::ApplyLens( bool on, float focusDistance, int focus, float fStop, float focalLength ) {
	cvarSystem->SetCVarBool( "r_dof", on );
	if ( !on ) {
		return;
	}
	// autofocus finds the depth under the centre of the view; a rig's own
	// distances apply at once so every run films the same focus
	cvarSystem->SetCVarFloat( "r_dofFocusDistance", focus == FOCUS_AUTO ? 0.0f : Max( 1.0f, focusDistance ) );
	cvarSystem->SetCVarFloat( "r_dofFocusSpeed", focus == FOCUS_AUTO ? 4.0f : 0.0f );
	cvarSystem->SetCVarFloat( "r_dofFStop", fStop );
	cvarSystem->SetCVarFloat( "r_dofFocalLength", focalLength );
}

/*
===============
idCameraRig::Apply
===============
*/
bool idCameraRig::Apply( renderView_t *view ) {
	if ( !active || view == NULL || keys.Num() == 0 ) {
		return false;
	}
	const int rigTime = gameLocal.time - startTime;
	if ( rigTime < 0 || ( rigTime > keys[ keys.Num() - 1 ].time && !hold ) ) {
		Stop();
		return false;
	}

	idVec3 origin;
	idAngles angles;
	float fov, focusDistance, fStop, focalLength, speed;
	int focus;
	bool povOnly = false;
	if ( lastEffectsTime == gameLocal.time ) {
		// several views a frame (think, then draw) share one camera
		origin = lastOrigin;
		angles = lastAxis.ToAngles();
		fov = lastFov;
		povOnly = lastPovOnly;
	} else {
		int key = 0;
		Evaluate( Min( rigTime, keys[ keys.Num() - 1 ].time ), origin, angles, fov, focusDistance, focus, fStop,
			focalLength, speed, povOnly, key );
		// an authored cut: the rig's first view, or a jump to (or past) a cut key
		lastCut = lastKey < 0 || key < lastKey;
		for ( int k = lastKey + 1; k <= key && !lastCut; k++ ) {
			lastCut = keys[ k ].cut;
		}
		lastKey = key;
		lastPovOnly = povOnly;
		lastEffectsTime = gameLocal.time;
		lastOrigin = origin;
		lastAxis = angles.ToMat3();
		lastFov = fov;
		ApplyLens( focus != FOCUS_OFF, focusDistance, focus, fStop, focalLength );
		if ( speed > 0.0f && gameLocal.GetDemoState() == DEMO_PLAYING && idMath::Fabs( speed - lastSpeed ) > 0.002f ) {
			// in order behind the steps before it; the step names this rig, so one
			// that runs after the rig has ended or been replaced changes nothing
			cmdSystem->BufferCommandText( CMD_EXEC_APPEND, va( "camRigSpeed %d %.3f\n", camRigPlaySerial, speed ) );
			lastSpeed = speed;
		}
	}

	if ( povOnly ) {
		// the player's own view stays as the game made it, but a cut into it is a cut
		if ( lastCut ) {
			view->forceUpdate = true;
		}
		return false;
	}
	view->vieworg = origin;
	view->viewaxis = lastAxis;
	gameLocal.CalcFov( fov, view->fov_x, view->fov_y );
	// a cut, as a cinematic camera's, on every view of its tic: motion blur,
	// temporal history and presentation blending all start again from it
	view->forceUpdate = lastCut;
	// no view weapon, and the followed player's own body shows
	view->viewID = 0;
	return true;
}

/*
===============
CamRig_Play_f
===============
*/
static bool CamRig_Allowed( void ) {
	// a free camera is a cheat in a live match; demos and the campaign may film
	if ( gameLocal.GetDemoState() == DEMO_PLAYING || !gameLocal.isMultiplayer ) {
		return true;
	}
	return gameLocal.CheatsOk( false );
}

static void CamRig_Play_f( const idCmdArgs &args ) {
	if ( args.Argc() < 2 ) {
		gameLocal.Printf( "usage: camRigPlay <rig> [then <commands>]\n" );
		return;
	}
	if ( !CamRig_Allowed() ) {
		return;
	}
	idStr then;
	if ( args.Argc() > 3 && !idStr::Icmp( args.Argv( 2 ), "then" ) ) {
		then = args.Args( 3, args.Argc() - 1 );
	}
	if ( gameCameraRig.Load( args.Argv( 1 ) ) ) {
		gameCameraRig.Play( then.c_str() );
	} else if ( then.Length() ) {
		// a shot that cannot play still hands on, so a film script never stalls
		cmdSystem->BufferCommandText( CMD_EXEC_INSERT, va( "%s\n", then.c_str() ) );
	}
}

static void CamRig_Stop_f( const idCmdArgs &args ) {
	gameCameraRig.Stop();
}

/*
===============
CamRig_Speed_f

A demo speed step a playing rig queued: camRigSpeed <rig serial> <speed>.
A step left behind by a rig that has ended or been replaced does nothing, so
it cannot undo the speed that rig's Stop already put back.
===============
*/
static void CamRig_Speed_f( const idCmdArgs &args ) {
	if ( args.Argc() != 3 || !gameCameraRig.IsActive() || atoi( args.Argv( 1 ) ) != camRigPlaySerial ) {
		return;
	}
	cmdSystem->BufferCommandText( CMD_EXEC_INSERT, va( "demoSpeed %.3f\n", atof( args.Argv( 2 ) ) ) );
}

/*
===============
CamRig_Here_f

Prints the view on screen as a rig key, for writing rigs by hand.
===============
*/
static void CamRig_Here_f( const idCmdArgs &args ) {
	idPlayer *player = gameLocal.GetLocalPlayer();
	const int followed = gameLocal.GetDemoFollowClient();
	if ( followed >= 0 && gameLocal.entities[ followed ] != NULL && gameLocal.entities[ followed ]->IsType( idPlayer::GetClassType() ) ) {
		player = static_cast<idPlayer *>( gameLocal.entities[ followed ] );
	}
	const renderView_t *view = player != NULL ? player->GetRenderView() : NULL;
	if ( view == NULL ) {
		gameLocal.Printf( "camRigHere: no view\n" );
		return;
	}
	const idAngles angles = view->viewaxis.ToAngles();
	// a key's fov is the 4:3 base CalcFov widens for wider screens, so undo that
	// widening (its fov_y is the base's) rather than printing the screen's fov_x
	float fov = view->fov_x;
	if ( !g_fixedHorizFOV.GetBool() ) {
		fov = Min( fov, RAD2DEG( 2.0f * idMath::ATan( idMath::Tan( DEG2RAD( view->fov_y ) * 0.5f ) * ( 4.0f / 3.0f ) ) ) );
	}
	// while a rig plays, its own clock, so the line goes straight into that rig;
	// otherwise game time, to count a new rig's keys from the first line's
	const int keyTime = gameCameraRig.IsActive() ? gameCameraRig.RigTime() : gameLocal.time;
	gameLocal.Printf( "key { time %d origin %.1f %.1f %.1f angles %.1f %.1f %.1f fov %.1f }\n",
		keyTime, view->vieworg.x, view->vieworg.y, view->vieworg.z, angles.pitch, angles.yaw, angles.roll, fov );
}

/*
===============
CamRig_Scene_f

Lists where the players and the living monsters are, one line each, so a
script can find the fights in a demo and plan cameras around them.
===============
*/
static void CamRig_Scene_f( const idCmdArgs &args ) {
	int players = 0;
	int monsters = 0;
	idVec3 monsterSum = vec3_zero;
	gameLocal.Printf( "CAMRIG_SCENE_BEGIN time=%d follow=%d\n", gameLocal.time, gameLocal.GetDemoFollowClient() );
	for ( int i = 0; i < MAX_CLIENTS; i++ ) {
		idEntity *ent = gameLocal.entities[ i ];
		if ( ent == NULL || !ent->IsType( idPlayer::GetClassType() ) ) {
			continue;
		}
		const idPlayer *player = static_cast<const idPlayer *>( ent );
		if ( player->spectating ) {
			continue;
		}
		idStr name = gameLocal.userInfo[ i ].GetString( "ui_name" );
		name.RemoveColors();
		const idVec3 &o = player->GetPhysics()->GetOrigin();
		gameLocal.Printf( "CAMRIG_SCENE kind=player client=%d name=\"%s\" origin=%.0f,%.0f,%.0f yaw=%.0f health=%d\n",
			i, name.c_str(), o.x, o.y, o.z, player->viewAngles.yaw, player->health );
		players++;
	}
	for ( idEntity *ent = gameLocal.spawnedEntities.Next(); ent != NULL; ent = ent->spawnNode.Next() ) {
		if ( !ent->IsType( idAI::GetClassType() ) || ent->health <= 0 || ent->IsHidden() ) {
			continue;
		}
		const idVec3 &o = ent->GetPhysics()->GetOrigin();
		const idBounds &bounds = ent->GetPhysics()->GetBounds();
		gameLocal.Printf( "CAMRIG_SCENE kind=monster entity=%d class=%s origin=%.0f,%.0f,%.0f size=%.0f health=%d\n",
			ent->entityNumber, ent->spawnArgs.GetString( "classname" ), o.x, o.y, o.z,
			bounds.IsCleared() ? 0.0f : bounds.GetRadius(), ent->health );
		monsterSum += o;
		monsters++;
	}
	if ( monsters > 0 ) {
		monsterSum /= static_cast<float>( monsters );
	}
	gameLocal.Printf( "CAMRIG_SCENE_END players=%d monsters=%d centre=%.0f,%.0f,%.0f\n", players, monsters,
		monsterSum.x, monsterSum.y, monsterSum.z );
}

/*
===============
idCameraRig::RegisterCommands
===============
*/
void idCameraRig::RegisterCommands( void ) {
	cmdSystem->AddCommand( "camRigPlay", CamRig_Play_f, CMD_FL_GAME, "plays a camera rig, cameras/<rig>.camrig: camRigPlay <rig> [then <commands>]" );
	cmdSystem->AddCommand( "camRigStop", CamRig_Stop_f, CMD_FL_GAME, "stops the camera rig" );
	cmdSystem->AddCommand( "camRigSpeed", CamRig_Speed_f, CMD_FL_GAME, "internal: a demo speed step the playing camera rig queued" );
	cmdSystem->AddCommand( "camRigHere", CamRig_Here_f, CMD_FL_GAME, "prints the current view as a camera rig key" );
	cmdSystem->AddCommand( "camRigScene", CamRig_Scene_f, CMD_FL_GAME, "lists the players and living monsters, for planning camera rigs" );
}
