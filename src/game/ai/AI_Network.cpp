//----------------------------------------------------------------
// AI_Network.cpp
//
// openQ4 MP-26: monsters on the wire.
//
// Quake 4 never sent a monster to a client: idAI and idActor wrote no snapshot
// state, so a multiplayer client spawned by classname would have stood a
// monster at the origin forever.  Horde needs every fighter to see every
// monster, so a multiplayer server now writes, per monster:
//
//   - the physics origin and the facing yaw,
//   - health, and whether it is dead, hidden or ragdolled,
//   - its Horde marker (none, champion, boss),
//   - the newest animation on each of the four animation channels: anim
//     number, start time on the server clock, playback rate and whether it
//     cycles.
//
// Positions and anim records are delta compressed like every other entity:
// a monster standing still costs a few bits a snapshot.
//
// The client side is a replica that runs no AI.  It eases toward the server's
// position, replays the animation channels from the same start times (a
// client's game clock is the server's), runs only the presentational frame
// commands (anim/Anim_Blend.cpp FrameCommandIsPresentation), and on death
// starts its ragdoll from its own pose.  Ragdolls are presentation, so they
// are never sent.
//----------------------------------------------------------------

#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "../Game_local.h"
#include "../mp/HordeSnapshot.h"
#include "AI.h"
#include "AI_Manager.h"

// snapshot layout (protocol 2.42 entity block for idAI, shared with HordeSnapshot.h)
static const int AI_NET_FLAG_DEAD		= horde::AI_NET_FLAG_DEAD_BIT;
static const int AI_NET_FLAG_HIDDEN		= horde::AI_NET_FLAG_HIDDEN_BIT;
static const int AI_NET_FLAG_RAGDOLL	= horde::AI_NET_FLAG_RAGDOLL_BIT;
static const int AI_NET_FLAG_BITS		= horde::AI_NET_FLAG_BITS;
static const int AI_NET_MARKER_BITS		= horde::AI_NET_MARKER_BITS;
static const int AI_NET_ANIM_BITS		= horde::AI_NET_ANIM_BITS;
static const int AI_NET_MAX_ANIM		= horde::AI_NET_MAX_ANIM;

// the channels a monster's animation is mirrored on
static const int aiNetAnimChannels[ 4 ] = {
	ANIMCHANNEL_ALL,
	ANIMCHANNEL_TORSO,
	ANIMCHANNEL_LEGS,
	ANIMCHANNEL_HEAD,
};

// the replica's easing toward the server pose: a gap this large is a teleport
static const float	AI_NET_SNAP_DISTANCE		= 192.0f;
// milliseconds over which a replica closes its gap to the server's pose
static const float	AI_NET_EASE_MSEC			= 50.0f;
static const int	AI_NET_ANIM_BLEND_MSEC		= 120;
static const int	AI_NET_PAIN_SOUND_GAP_MSEC	= 700;

static const char * const AI_CHAMPION_OVERLAY	= "models/quaddamage_overlay";
static const char * const AI_BOSS_OVERLAY		= "models/haste_overlay";

/*
================
idAI::InitNetworkState
================
*/
void idAI::InitNetworkState( void ) {
	hordeMarker = HORDE_MARKER_NONE;
	hordeDamageScale = 1.0f;
	hordeSpeedScale = 1.0f;
	hordeTargeting = false;
	hordeLastAttacker = NULL;
	hordeLastAttackTime = 0;
	hordeCrowdBlockedSince = 0;
	hordeFireBlockedSince = 0;
	hordeNextYieldTime = 0;
	hordeLastMoveGoalTime = 0;
	hordeNextAttackSearchTime = 0;
	hordeLinkEntryTime = 0;
	hordeLinkEntryPos.Zero();
	hordeRoutingLink = false;
	hordeRecordIndex = -1;
	hordePendingYieldTime = 0;
	hordePendingYieldDir.Zero();
	jumpPadActive = false;
	jumpPadSteered = false;
	jumpPadEntityNum = -1;
	jumpPadLaunchTime = 0;
	jumpPadFirstLaunchTime = 0;
	jumpPadBounceCount = 0;
	jumpPadLanding.Zero();
	networkReplica = false;
	netSnapPose = true;
	netOrigin.Zero();
	netYaw = 0.0f;
	netFlags = 0;
	netPainSoundTime = 0;
	netLastVoiceSoundTime = 0;
	netDeathSoundPlayed = false;
	netDeathSoundSent = false;
	netAmbientActive = false;
	for ( int i = 0; i < 4; i++ ) {
		netSoundBroadcastTime[ i ] = 0;
	}
	hordeMarkerOverlay = NULL;
	for ( int i = 0; i < NET_ANIM_CHANNELS; i++ ) {
		netAnims[ i ].anim = 0;
		netAnims[ i ].startTime = 0;
		netAnims[ i ].rate = 1.0f;
		netAnims[ i ].cycle = false;
		appliedNetAnims[ i ] = netAnims[ i ];
	}
}

/*
================
idAI::SpawnNetworkReplica

The client half of idAI::Spawn.  Just enough to stand, collide like the
server's monster for prediction and hit effects, animate and ragdoll.
================
*/
void idAI::SpawnNetworkReplica( void ) {
	networkReplica = true;
	netSnapPose = true;
	// the client keeps a delta base only for network-synced entities; without
	// the flag it drops the base the server deltas against and the snapshot
	// stream falls out of step
	fl.networkSync = true;

	spawnArgs.GetInt( "team", "1", team );
	animPrefix = spawnArgs.GetString( "animPrefix", "" );

	// damage is decided by the server
	fl.takedamage = false;
	// the AI never runs here, but code that reads its state must not find garbage
	combat.tacticalCurrent = AITACTICAL_NONE;

	animator.RemoveOriginOffset( true );
	SetCombatModel();

	physicsObj.SetSelf( this );
	physicsObj.SetClipModel( new idClipModel( GetPhysics()->GetClipModel() ), 1.0f );
	physicsObj.SetMass( spawnArgs.GetFloat( "mass", "100" ) );
	if ( spawnArgs.GetBool( "big_monster" ) ) {
		physicsObj.SetContents( 0 );
		physicsObj.SetClipMask( MASK_MONSTERSOLID & ~CONTENTS_BODY );
	} else {
		physicsObj.SetContents( use_combat_bbox ? ( CONTENTS_BODY | CONTENTS_SOLID ) : CONTENTS_BODY );
		physicsObj.SetClipMask( MASK_MONSTERSOLID );
	}
	idVec3 gravity = spawnArgs.GetVector( "gravityDir", "0 0 -1" );
	gravity *= g_gravity.GetFloat();
	physicsObj.SetGravity( gravity );
	physicsObj.SetOrigin( GetPhysics()->GetOrigin() );
	SetPhysics( &physicsObj );

	netOrigin = physicsObj.GetOrigin();
	netYaw = viewAxis[ 0 ].ToYaw();
	move.current_yaw = netYaw;
	move.ideal_yaw = netYaw;

	// ClientPredictionThink runs only for entities with think flags
	BecomeActive( TH_THINK | TH_ANIMATE );

	// Start looping ambient sound (e.g., Hover Tank engine hum, Iron Maiden)
	// locally on the replica instead of streaming events over the network.
	const char *amb = spawnArgs.GetString( "snd_ambient", "" );
	if ( amb[ 0 ] != '\0' ) {
		StartSound( "snd_ambient", SND_CHANNEL_AMBIENT, 0, false, NULL );
		netAmbientActive = true;
	}
}

/*
================
idAI::SetHordeMarker
================
*/
void idAI::SetHordeMarker( int marker ) {
	hordeMarker = idMath::ClampInt( HORDE_MARKER_NONE, HORDE_MARKER_COUNT - 1, marker );
	ApplyHordeMarkerOverlay();
}

/*
================
idAI::SetHordeDamageScale
================
*/
void idAI::SetHordeDamageScale( float damageScale ) {
	hordeDamageScale = idMath::ClampFloat( 0.1f, 10.0f, damageScale );
}

/*
================
idAI::SetHordeSpeedScale
================
*/
void idAI::SetHordeSpeedScale( float speedScale ) {
	hordeSpeedScale = idMath::ClampFloat( 0.25f, 2.5f, speedScale );
	if ( !IsFrozenSolid() ) {
		const float warmth = 1.0f - freezeFactor;
		animator.SetPlaybackRateScale( ( warmth * warmth * 0.75f + 0.25f ) * hordeSpeedScale );
	}
}

/*
================
idAI::HordeRouteTime
================
*/
int idAI::HordeRouteTime( const idVec3 &goal ) const {
	if ( aas == NULL ) {
		return 0;
	}
	const idVec3 &org = physicsObj.GetOrigin();
	const int fromArea = PointReachableAreaNum( org );
	if ( !fromArea ) {
		return -2;
	}
	const int toArea = PointReachableAreaNum( goal );
	if ( !toArea ) {
		return -3;
	}
	return fromArea == toArea ? 1 : aas->TravelTimeToGoalArea( fromArea, org, toArea, move.travelFlags );
}

int idAI::hordeAttackTally[ 2 ][ 16 ];
int idAI::hordeBroadcastSoundCount = 0;

/*
================
idAI::HordeShouldBroadcastSound

Server-side rate-limited broadcasting for monster sounds triggered outside
animation frame commands (weapon fire, nailgun, shield loops, pain, death,
chatter). Ambient loops run locally on client replicas and are never sent.
================
*/
bool idAI::HordeShouldBroadcastSound( s_channelType channel ) {
	if ( networkReplica || !fl.networkSync || !MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
		return false;
	}
	if ( channel == SND_CHANNEL_AMBIENT ) {
		return false;
	}
	// Death voice sound bypasses cooldown once so kills always sound crisp.
	if ( ( aifl.dead || health <= 0 ) && ( channel == SND_CHANNEL_VOICE || channel == SND_CHANNEL_VOICE2 ) ) {
		if ( netDeathSoundSent ) {
			return false;
		}
		netDeathSoundSent = true;
		hordeBroadcastSoundCount++;
		return true;
	}

	int bucket = 3;
	int cooldown = 350;
	switch ( channel ) {
		case SND_CHANNEL_WEAPON:
			bucket = 0;
			cooldown = 220;
			break;
		case SND_CHANNEL_DAMAGE:
			bucket = 1;
			cooldown = 650;
			break;
		case SND_CHANNEL_VOICE:
		case SND_CHANNEL_VOICE2:
			bucket = 2;
			cooldown = 450;
			break;
		default:
			bucket = 3;
			cooldown = 350;
			break;
	}
	if ( gameLocal.time < netSoundBroadcastTime[ bucket ] ) {
		return false;
	}
	netSoundBroadcastTime[ bucket ] = gameLocal.time + cooldown;
	hordeBroadcastSoundCount++;
	return true;
}

/*
================
idAI::HordeShouldBroadcastStopSound

Broadcasts stop events for looping monster item/engine sounds (such as a
Gladiator dropping its shield) so remote replicas silence them promptly.
================
*/
bool idAI::HordeShouldBroadcastStopSound( s_channelType channel ) const {
	if ( networkReplica || !fl.networkSync || !MPGameTypeHasAny( gameLocal.gameType, GTF_HORDE ) ) {
		return false;
	}
	return channel == SND_CHANNEL_ITEM || channel == SND_CHANNEL_HEART;
}

/*
================
idAI::HordeTeleportTo
================
*/
bool idAI::HordeTeleportTo( const idVec3 &origin, const idAngles &angles ) {
	if ( networkReplica || aifl.dead ) {
		return false;
	}
	// a destination placed for a player can be tight for a bigger hull: try
	// the spot itself, then two hull-scaled rings around it, each a little raised
	const idBounds &hullBounds = physicsObj.GetBounds();
	const float hullHalf = Max( 24.0f, Max( hullBounds[1][0] - hullBounds[0][0], hullBounds[1][1] - hullBounds[0][1] ) * 0.5f );
	const float rings[ 2 ] = { hullHalf + 16.0f, hullHalf * 2.0f + 24.0f };
	idVec3 dest;
	bool clear = false;
	for ( int attempt = 0; attempt <= 16 && !clear; attempt++ ) {
		const float radius = ( attempt == 0 ) ? 0.0f : rings[ ( attempt - 1 ) / 8 ];
		const float angle = ( attempt == 0 ) ? 0.0f : ( ( attempt - 1 ) % 8 ) * ( idMath::TWO_PI / 8.0f );
		dest = origin + idVec3( idMath::Cos( angle ) * radius, idMath::Sin( angle ) * radius, attempt == 0 ? CM_CLIP_EPSILON : 8.0f );
		trace_t tr;
		gameLocal.TraceBounds( this, tr, dest, dest, hullBounds, MASK_MONSTERSOLID, this );
		clear = tr.fraction >= 1.0f && tr.c.contents == 0 && gameLocal.Contents( this, dest, physicsObj.GetClipModel(), mat3_identity,
			MASK_MONSTERSOLID, this ) == 0;
	}
	if ( !clear ) {
		return false;
	}
	physicsObj.SetOrigin( dest );
	physicsObj.SetLinearVelocity( vec3_origin );
	jumpPadActive = false;
	jumpPadSteered = false;
	physicsObj.UseVelocityMove( false );
	hordeCrowdBlockedSince = 0;
	hordeFireBlockedSince = 0;
	hordeNextAttackSearchTime = 0;
	gameLocal.InvalidateMPLagCompensationEntity( this );
	viewAxis = angles.ToMat3();
	move.current_yaw = move.ideal_yaw = angles.yaw;
	UpdateVisuals();
	StopMove( MOVE_STATUS_DONE );
	ForceTacticalUpdate();
	return true;
}

/*
================
idAI::HordeForceRun
================
*/
void idAI::HordeForceRun( void ) {
	if ( HasAnim( ANIMCHANNEL_LEGS, "run" ) && !move.fl.noRun ) {
		move.fl.noWalk = true;
	}
}

/*
================
idAI::HordeLastAttacker
================
*/
idEntity *idAI::HordeLastAttacker( int withinMsec ) const {
	if ( hordeLastAttackTime == 0 || gameLocal.time - hordeLastAttackTime > withinMsec ) {
		return NULL;
	}
	return hordeLastAttacker.GetEntity();
}

/*
================
idAI::SetHordeLastAttacker
================
*/
void idAI::SetHordeLastAttacker( idEntity *attacker ) {
	if ( attacker != NULL && attacker != this && attacker->IsType( idPlayer::GetClassType() ) ) {
		hordeLastAttacker = attacker;
		hordeLastAttackTime = gameLocal.time;
	}
}

/*
================
idAI::HordeCanShoot
================
*/
bool idAI::HordeCanShoot( idEntity *ent, float distance ) const {
	if ( ent == NULL || !HordeHasRangedAttack() ) {
		return false;
	}
	const float maxRange = ( combat.attackRange[ 1 ] > 0.0f ) ? combat.attackRange[ 1 ] * 1.25f : 1200.0f;
	if ( distance > maxRange ) {
		return false;
	}
	return CanSee( ent, false );
}

/*
================
idAI::QueueHordePendingYield
================
*/
void idAI::QueueHordePendingYield( const idVec3 &dir ) {
	hordePendingYieldDir = dir;
	hordePendingYieldTime = gameLocal.time + 1500;
}

/*
================
idAI::HordeLineOfFireBlockedByAlly

Traces the real shot ray (MASK_SHOT_BOUNDINGBOX) from fromPos toward target's
chest/aim point and returns true when a living same-team AI stands directly in
the line of fire.
================
*/
bool idAI::HordeLineOfFireBlockedByAlly( const idVec3 &fromPos, const idEntity *target ) const {
	if ( target == NULL || networkReplica ) {
		return false;
	}
	if ( cachedLofTime == gameLocal.time && cachedLofEnemyNum == target->entityNumber &&
		( fromPos - cachedLofFromPos ).LengthSqr() < 1.0f ) {
		return cachedLofResult;
	}
	idVec3 toPos;
	if ( target->IsType( idActor::GetClassType() ) ) {
		const idActor *act = static_cast< const idActor * >( target );
		// Aim at chest position (respects crouching players as well as standing targets).
		toPos = act->GetChestPosition();
	} else {
		toPos = target->GetPhysics()->GetAbsBounds().GetCenter();
	}

	bool blocked = false;
	trace_t tr;
	gameLocal.TracePoint( this, tr, fromPos, toPos, MASK_SHOT_BOUNDINGBOX, this );
	if ( tr.fraction < 1.0f ) {
		idEntity *hit = gameLocal.GetTraceEntity( tr );
		if ( hit != NULL && hit != target ) {
			if ( hit->GetTeamMaster() != NULL && hit->GetTeamMaster()->IsType( idActor::GetClassType() ) ) {
				hit = hit->GetTeamMaster();
			}
			if ( hit != this && hit != target && hit->IsType( idAI::GetClassType() ) ) {
				const idAI *ally = static_cast< const idAI * >( hit );
				blocked = ( ally->team == team && ally->health > 0 && !ally->aifl.dead );
			}
		}
	}
	cachedLofTime = gameLocal.time;
	cachedLofEnemyNum = target->entityNumber;
	cachedLofFromPos = fromPos;
	cachedLofResult = blocked;
	return blocked;
}

/*
================
idAI::HordeRangedFireBlocked

Returns true when this Horde monster's ranged shot would hit a friendly monster
instead of its target. Triggers immediate repositioning when standing still, and
caps holdout duration so a genuinely boxed-in monster never stops firing forever.
================
*/
bool idAI::HordeRangedFireBlocked( void ) {
	if ( !hordeTargeting || !gameLocal.mpGame.HordeSwarmCoordActive() || !enemy.ent ) {
		hordeFireBlockedSince = 0;
		return false;
	}
	if ( !HordeLineOfFireBlockedByAlly( GetEyePosition(), enemy.ent ) ) {
		hordeFireBlockedSince = 0;
		return false;
	}
	if ( hordeFireBlockedSince == 0 ) {
		hordeFireBlockedSince = gameLocal.time;
		if ( !move.fl.moving && !aifl.scripted &&
			( combat.tacticalCurrent == AITACTICAL_RANGED || combat.tacticalCurrent == AITACTICAL_TURRET ) ) {
			// Prefer an immediate lateral sidestep perpendicular to the target ray
			// into a clear lane; fall back to a full crossfire attack-spot search.
			const idVec3 toEnemy = enemy.ent->GetPhysics()->GetOrigin() - physicsObj.GetOrigin();
			if ( aifl.action ) {
				QueueHordePendingYield( toEnemy );
			} else if ( !HordeYieldStep( toEnemy ) ) {
				ForceTacticalUpdate();
			}
			gameLocal.mpGame.HordeRecordLofReposition( this );
		}
	}
	// Do not cancel an already-started burst on a single-frame ally crossing;
	// wait for a brief sustained block (120 ms) before interrupting an active volley.
	if ( aifl.action && ( gameLocal.time - hordeFireBlockedSince ) < 120 ) {
		return false;
	}
	// Hold fire briefly while moving past an ally (450 ms) or slightly longer
	// while stationary and stepping clear (1100 ms), so boxed-in shooters never
	// go silent for seconds at a time.
	const int holdoutMsec = move.fl.moving ? 450 : 1100;
	if ( gameLocal.time - hordeFireBlockedSince >= holdoutMsec ) {
		// Allow this shot and re-evaluate cleanly on the next blocked check.
		hordeFireBlockedSince = 0;
		return false;
	}
	return true;
}

/*
================
idAI::HordeYieldStep

Cooperative lane yielding: when a stationary Horde monster plugs a corridor or
doorway for a rushing ally, sidestep laterally into a clear walkable AAS spot
(preferring a side that keeps sight of our own enemy).
================
*/
bool idAI::HordeYieldStep( const idVec3 &blockerDir ) {
	if ( networkReplica || aifl.dead || aifl.scripted || move.fl.moving ||
		combat.tacticalCurrent == AITACTICAL_NONE || aas == NULL ) {
		return false;
	}
	if ( move.moveType != MOVETYPE_ANIM && move.moveType != MOVETYPE_FLY ) {
		return false;
	}
	if ( aifl.action ) {
		QueueHordePendingYield( blockerDir );
		return false;
	}
	if ( combat.tacticalCurrent == AITACTICAL_MELEE && enemy.ent != NULL && enemy.range <= combat.meleeRange * 1.25f ) {
		return false;
	}
	if ( gameLocal.time < hordeNextYieldTime ) {
		return false;
	}
	idVec3 fwd = blockerDir;
	fwd.z = 0.0f;
	if ( fwd.Normalize() < 0.01f ) {
		fwd = viewAxis[ 0 ];
		fwd.z = 0.0f;
		if ( fwd.Normalize() < 0.01f ) {
			return false;
		}
	}
	const idVec3 left( -fwd.y, fwd.x, 0.0f );
	const idVec3 &org = physicsObj.GetOrigin();
	const idBounds &hull = aas->GetSettings() != NULL ? aas->GetSettings()->boundingBoxes[ 0 ] : physicsObj.GetBounds();
	const int myArea = PointReachableAreaNum( org );
	if ( !myArea ) {
		return false;
	}

	const bool isFlyer = ( move.moveType == MOVETYPE_FLY );
	const int preferredSign = gameLocal.mpGame.HordeFlankSign( this );
	const float dists[ 2 ] = { 76.0f, 108.0f };
	idVec3 bestPos;
	int bestArea = 0;
	bool bestHasLos = false;

	for ( int sideIdx = 0; sideIdx < 2; sideIdx++ ) {
		const float sign = ( sideIdx == 0 ) ? float( preferredSign ) : float( -preferredSign );
		for ( int dIdx = 0; dIdx < 2; dIdx++ ) {
			idVec3 candidate = org + left * ( sign * dists[ dIdx ] );
			if ( isFlyer ) {
				trace_t airTr;
				gameLocal.TraceBounds( this, airTr, org, candidate, hull, MASK_MONSTERSOLID, this );
				if ( airTr.fraction < 0.75f ) {
					continue;
				}
				candidate = airTr.endpos;
			} else {
				trace_t floorTr;
				gameLocal.TraceBounds( this, floorTr, candidate + idVec3( 0.0f, 0.0f, 24.0f ),
					candidate - idVec3( 0.0f, 0.0f, 48.0f ), hull, MASK_MONSTERSOLID, this );
				if ( floorTr.fraction <= 0.0f || floorTr.fraction >= 1.0f ) {
					continue;
				}
				candidate = floorTr.endpos + idVec3( 0.0f, 0.0f, 1.0f );
				if ( idMath::Fabs( candidate.z - org.z ) > 42.0f ) {
					continue;
				}
			}
			const int area = PointReachableAreaNum( candidate );
			if ( !area ) {
				continue;
			}
			aas->PushPointIntoAreaNum( area, candidate );
			if ( !aiManager.ValidateDestination( this, candidate, true ) ) {
				continue;
			}
			aasPath_t path;
			if ( !PathToGoal( path, myArea, org, area, candidate ) ) {
				continue;
			}
			const idVec3 eyeCandidate = isFlyer ? candidate : ( candidate - physicsObj.GetGravityNormal() * combat.visStandHeight );
			const bool hasLos = enemy.ent != NULL &&
				CanSeeFrom( eyeCandidate, enemy.ent, false ) &&
				!HordeLineOfFireBlockedByAlly( eyeCandidate, enemy.ent );
			if ( bestArea == 0 || ( hasLos && !bestHasLos ) ) {
				bestPos = candidate;
				bestArea = area;
				bestHasLos = hasLos;
				if ( hasLos ) {
					break;
				}
			}
		}
		if ( bestArea != 0 && bestHasLos ) {
			break;
		}
	}

	if ( bestArea == 0 ) {
		hordeNextYieldTime = gameLocal.time + 800;
		return false;
	}
	hordeNextYieldTime = gameLocal.time + 1800;
	return StartMove( MOVE_TO_POSITION, bestPos, bestArea, NULL, NULL, isFlyer ? 24.0f : 16.0f );
}

/*
================
idAI::HordeMarkCrowdBlocked
================
*/
void idAI::HordeMarkCrowdBlocked( bool blocked ) {
	if ( blocked ) {
		if ( hordeCrowdBlockedSince == 0 ) {
			hordeCrowdBlockedSince = gameLocal.time;
		}
	} else {
		hordeCrowdBlockedSince = 0;
	}
}

/*
================
idAI::HordeCanUseRangedFallback
================
*/
bool idAI::HordeCanUseRangedFallback( void ) const {
	if ( !hordeTargeting || !gameLocal.mpGame.HordeSwarmCoordActive() ) {
		return false;
	}
	if ( !enemy.ent || !enemy.fl.visible || enemy.range <= combat.meleeRange * 1.35f ) {
		return false;
	}
	return gameLocal.mpGame.HordeIsMeleeOverflow( this );
}

/*
================
idAI::HordeTrackEnemy
================
*/
void idAI::HordeTrackEnemy( void ) {
	if ( networkReplica || aifl.dead || enemy.ent.GetEntity() == NULL || enemy.fl.visible ) {
		return;
	}
	// an invisible fighter is not tracked: the monster hunts where it last saw it
	if ( enemy.ent->IsType( idPlayer::GetClassType() ) &&
		static_cast< idPlayer * >( enemy.ent.GetEntity() )->HiddenFromMonsters( GetEyePosition() ) ) {
		return;
	}
	UpdateEnemyPosition( true );
	if ( !aifl.action && !move.fl.moving ) {
		ForceTacticalUpdate();
	}
}

/*
================
idAI::HordeNudge
================
*/
bool idAI::HordeNudge( void ) {
	if ( networkReplica || aifl.dead || aifl.action || !move.fl.moving ) {
		return false;
	}
	const idVec3 &org = physicsObj.GetOrigin();
	idEntity *blocker = move.obstacle.GetEntity();
	gameLocal.DPrintf( "Horde: %s (%s) stuck: %s %s at %d %d %d toward %d %d %d, blocked by %s\n", name.c_str(),
		spawnArgs.GetString( "classname" ), aiMoveCommandString[ move.moveCommand ], aiMoveStatusString[ move.moveStatus ],
		(int)org.x, (int)org.y, (int)org.z, (int)move.moveDest.x, (int)move.moveDest.y, (int)move.moveDest.z,
		blocker != NULL ? blocker->GetClassname() : "-" );
	StopMove( MOVE_STATUS_DEST_UNREACHABLE );
	hordeCrowdBlockedSince = 0;
	hordeFireBlockedSince = 0;
	ForceTacticalUpdate();
	return true;
}

/*
================
idAI::ApplyHordeMarkerOverlay

Champions wear the quad damage shell and bosses the haste shell, the same
overlays players carry, so the marker reads at a glance in any light.  The
marker sits under the freeze and Retch overlays, which outrank it while they
last (UpdateStatusOverlay).
================
*/
void idAI::ApplyHordeMarkerOverlay( void ) {
	const idMaterial *wanted = NULL;
	if ( hordeMarker == HORDE_MARKER_CHAMPION ) {
		wanted = declManager->FindMaterial( AI_CHAMPION_OVERLAY, false );
	} else if ( hordeMarker == HORDE_MARKER_BOSS ) {
		wanted = declManager->FindMaterial( AI_BOSS_OVERLAY, false );
	}
	if ( wanted == hordeMarkerOverlay ) {
		return;
	}
	if ( freezeOverlay == NULL && retchBuffOverlay == NULL && hordeMarkerOverlay == NULL ) {
		statusBaseOverlay = renderEntity.overlayShader;
	}
	hordeMarkerOverlay = wanted;
	UpdateStatusOverlay();
}

/*
================
idAI::WriteToSnapshot
================
*/
void idAI::WriteToSnapshot( idBitMsgDelta &msg ) const {
	static_assert( NET_ANIM_CHANNELS == horde::AI_NET_ANIM_CHANNELS, "AI_NET_ANIM_CHANNELS mismatch" );
	const idVec3 origin = GetPhysics()->GetOrigin();
	msg.WriteFloat( origin.x );
	msg.WriteFloat( origin.y );
	msg.WriteFloat( origin.z );
	// unsigned: a yaw past 180 degrees encodes above a signed short's range
	msg.WriteBits( ANGLE2SHORT( move.current_yaw ) & 0xffff, 16 );
	msg.WriteShort( idMath::ClampInt( -32768, 32767, health ) );

	int flags = 0;
	if ( aifl.dead || health <= 0 ) {
		flags |= AI_NET_FLAG_DEAD;
	}
	if ( IsHidden() ) {
		flags |= AI_NET_FLAG_HIDDEN;
	}
	if ( af.IsActive() ) {
		flags |= AI_NET_FLAG_RAGDOLL;
	}
	msg.WriteBits( flags, AI_NET_FLAG_BITS );
	msg.WriteBits( hordeMarker, AI_NET_MARKER_BITS );

	idAnimator *anims = const_cast< idAnimator * >( &animator );
	for ( int i = 0; i < NET_ANIM_CHANNELS; i++ ) {
		const idAnimBlend *blend = anims->CurrentAnim( aiNetAnimChannels[ i ] );
		int anim = blend != NULL ? blend->AnimNum() : 0;
		if ( anim < 0 || anim > AI_NET_MAX_ANIM ) {
			anim = 0;
		}
		msg.WriteBits( anim, AI_NET_ANIM_BITS );
		if ( anim == 0 ) {
			continue;
		}
		msg.WriteBits( blend->GetCycleCount() < 0 ? 1 : 0, 1 );
		msg.WriteLong( blend->GetStartTime() );
		msg.WriteFloat( blend->GetPlaybackRate() );
	}
}

/*
================
idAI::ReadFromSnapshot
================
*/
void idAI::ReadFromSnapshot( const idBitMsgDelta &msg ) {
	idVec3 origin;
	origin.x = msg.ReadFloat();
	origin.y = msg.ReadFloat();
	origin.z = msg.ReadFloat();
	const float yaw = idMath::AngleNormalize180( SHORT2ANGLE( msg.ReadBits( 16 ) ) );
	const int newHealth = msg.ReadShort();
	const int flags = msg.ReadBits( AI_NET_FLAG_BITS );
	const int marker = msg.ReadBits( AI_NET_MARKER_BITS );

	for ( int i = 0; i < NET_ANIM_CHANNELS; i++ ) {
		netAnimState_t &state = netAnims[ i ];
		state.anim = msg.ReadBits( AI_NET_ANIM_BITS );
		if ( state.anim == 0 ) {
			state.cycle = false;
			state.startTime = 0;
			state.rate = 1.0f;
			continue;
		}
		state.cycle = msg.ReadBits( 1 ) != 0;
		state.startTime = msg.ReadLong();
		state.rate = msg.ReadFloat();
		if ( !( state.rate > 0.0f ) || state.rate > 16.0f ) {
			state.rate = 1.0f;
		}
		if ( state.anim >= animator.NumAnims() ) {
			state.anim = 0;
		}
	}

	if ( !networkReplica ) {
		// a listen server's own monster, or a demo reader with no replica set up
		return;
	}

	if ( std::isfinite( origin.x ) && std::isfinite( origin.y ) && std::isfinite( origin.z ) ) {
		netOrigin = origin;
	}
	if ( std::isfinite( yaw ) ) {
		netYaw = yaw;
	}

	// pain and death are server decisions with sounds of their own; a replica
	// usually receives them via broadcast EVENT_STARTSOUNDSHADER, with this
	// snapshot delta fallback kept in case a server sound was not broadcast
	const bool wasDead = ( netFlags & AI_NET_FLAG_DEAD ) != 0;
	const bool dead = ( flags & AI_NET_FLAG_DEAD ) != 0;
	if ( !netSnapPose ) {
		if ( dead && !wasDead ) {
			if ( !netDeathSoundPlayed && ( netLastVoiceSoundTime == 0 || gameLocal.time - netLastVoiceSoundTime > 400 ) ) {
				StartSound( "snd_death", SND_CHANNEL_VOICE, 0, false, NULL );
				netDeathSoundPlayed = true;
			}
		} else if ( !dead && newHealth < health && gameLocal.time >= netPainSoundTime ) {
			StartSound( "snd_pain_medium", SND_CHANNEL_VOICE, 0, false, NULL );
			netPainSoundTime = gameLocal.time + AI_NET_PAIN_SOUND_GAP_MSEC;
		}
	}
	health = newHealth;
	aifl.dead = dead;

	if ( ( flags & AI_NET_FLAG_HIDDEN ) != 0 ) {
		if ( !IsHidden() ) {
			idEntity::Hide();
			physicsObj.SetContents( 0 );
			if ( physicsObj.GetClipModel() ) {
				physicsObj.GetClipModel()->Unlink();
			}
			UnlinkCombat();
		}
		if ( netAmbientActive ) {
			StopSound( SND_CHANNEL_AMBIENT, false );
			netAmbientActive = false;
		}
	} else if ( IsHidden() && !dead ) {
		idEntity::Show();
		physicsObj.SetContents( spawnArgs.GetBool( "big_monster" )
			? 0
			: ( use_combat_bbox ? ( CONTENTS_BODY | CONTENTS_SOLID ) : CONTENTS_BODY ) );
		if ( physicsObj.GetClipModel() ) {
			physicsObj.GetClipModel()->Link( this, 0, physicsObj.GetOrigin(), physicsObj.GetAxis() );
		}
		LinkCombat();
		if ( !netAmbientActive && spawnArgs.GetString( "snd_ambient", "" )[ 0 ] != '\0' ) {
			StartSound( "snd_ambient", SND_CHANNEL_AMBIENT, 0, false, NULL );
			netAmbientActive = true;
		}
	}

	if ( marker != hordeMarker ) {
		SetHordeMarker( marker );
	}

	// Snap newly-seen or unstale replicas to their authoritative pose BEFORE
	// starting any ragdoll so dead monsters entering PVS ragdoll at their real
	// world position rather than the origin.
	if ( netSnapPose ) {
		physicsObj.SetOrigin( netOrigin );
		move.current_yaw = netYaw;
		viewAxis = idAngles( 0.0f, netYaw, 0.0f ).ToMat3();
		ApplyNetworkAnimations( true );
		UpdateVisuals();
		netSnapPose = false;
	}

	// a corpse no longer blocks, hums, or takes hits on the client either
	if ( dead && !wasDead ) {
		if ( netAmbientActive ) {
			StopSound( SND_CHANNEL_AMBIENT, false );
			netAmbientActive = false;
		}
		StopSound( SND_CHANNEL_ITEM, false );
		StopSound( SND_CHANNEL_HEART, false );
		physicsObj.SetContents( 0 );
		if ( physicsObj.GetClipModel() ) {
			physicsObj.GetClipModel()->Unlink();
		}
		UnlinkCombat();
		if ( ( flags & AI_NET_FLAG_RAGDOLL ) != 0 ) {
			StartRagdoll();
		}
	} else if ( ( flags & AI_NET_FLAG_RAGDOLL ) != 0 && !af.IsActive() ) {
		StartRagdoll();
	}
	netFlags = flags;
}

/*
================
idAI::ApplyNetworkAnimations

Starts each channel's newest server animation at the server's start time.
A channel the server has cleared is faded out.
================
*/
void idAI::ApplyNetworkAnimations( bool snap ) {
	const int blend = snap ? 0 : AI_NET_ANIM_BLEND_MSEC;
	for ( int i = 0; i < NET_ANIM_CHANNELS; i++ ) {
		const netAnimState_t &want = netAnims[ i ];
		netAnimState_t &have = appliedNetAnims[ i ];
		if ( want == have ) {
			continue;
		}
		const int channel = aiNetAnimChannels[ i ];
		if ( want.anim <= 0 ) {
			animator.Clear( channel, gameLocal.time, blend );
		} else {
			// the start time is on the server clock, which a client shares, so a
			// late snapshot joins the animation where the server already is
			const int start = Min( want.startTime, gameLocal.time );
			const bool startedAnim = ( want.anim != have.anim || want.cycle != have.cycle || want.startTime != have.startTime );
			if ( startedAnim ) {
				if ( want.cycle ) {
					animator.CycleAnim( channel, want.anim, start, blend );
				} else {
					animator.PlayAnim( channel, want.anim, start, blend );
				}
			}
			idAnimBlend *current = animator.CurrentAnim( channel );
			if ( current != NULL && current->GetPlaybackRate() != want.rate ) {
				current->SetPlaybackRate( startedAnim ? start : gameLocal.time, want.rate );
			}
		}
		have = want;
	}
}

/*
================
idAI::ClientPredictionThink
================
*/
void idAI::ClientPredictionThink( void ) {
	if ( !networkReplica ) {
		idActor::ClientPredictionThink();
		return;
	}

	// a ragdoll is the client's own presentation from here on
	if ( af.IsActive() ) {
		RunPhysics();
		UpdateAnimation();
		Present();
		return;
	}

	const float ease = 1.0f - idMath::Exp( -float( gameLocal.GetMSec() ) / AI_NET_EASE_MSEC );
	idVec3 current = physicsObj.GetOrigin();
	const idVec3 delta = netOrigin - current;
	if ( delta.LengthSqr() > Square( AI_NET_SNAP_DISTANCE ) ) {
		current = netOrigin;
	} else {
		current += delta * ease;
	}
	if ( current != physicsObj.GetOrigin() ) {
		physicsObj.SetOrigin( current );
	}

	const float yawDelta = idMath::AngleNormalize180( netYaw - move.current_yaw );
	move.current_yaw = idMath::AngleNormalize180( move.current_yaw + yawDelta * ease );
	viewAxis = idAngles( 0.0f, move.current_yaw, 0.0f ).ToMat3();

	ApplyNetworkAnimations( false );
	UpdateAnimation();
	if ( !aifl.dead && !IsHidden() ) {
		LinkCombat();
	}
	Present();
}

/*
================
idAI::ClientStale

Out of this client's PVS: keep the replica but stop drawing and colliding with
it until the server sends it again, then place it outright.
================
*/
bool idAI::ClientStale( void ) {
	if ( !networkReplica ) {
		return idActor::ClientStale();
	}
	if ( netAmbientActive ) {
		StopSound( SND_CHANNEL_AMBIENT, false );
		netAmbientActive = false;
	}
	netSnapPose = true;
	return idActor::ClientStale();
}

/*
================
idAI::ClientUnstale
================
*/
void idAI::ClientUnstale( void ) {
	idActor::ClientUnstale();
	if ( networkReplica && !aifl.dead && !( netFlags & AI_NET_FLAG_HIDDEN ) ) {
		UpdateVisuals();
		if ( !netAmbientActive && spawnArgs.GetString( "snd_ambient", "" )[ 0 ] != '\0' ) {
			StartSound( "snd_ambient", SND_CHANNEL_AMBIENT, 0, false, NULL );
			netAmbientActive = true;
		}
	}
}

/*
================
idAI::ClientReceiveEvent

Notes server-broadcast pain and death sounds on replicas so the snapshot health
delta fallback never plays a duplicate sound on top of the authoritative one.
================
*/
bool idAI::ClientReceiveEvent( int event, int time, const idBitMsg &msg ) {
	if ( networkReplica && event == EVENT_STARTSOUNDSHADER ) {
		idBitMsg peek = msg;
		idGameLocal::ReadDecl( peek, DECL_SOUND );
		const s_channelType ch = (s_channelType)peek.ReadByte();
		if ( ch == SND_CHANNEL_DAMAGE || ch == SND_CHANNEL_VOICE || ch == SND_CHANNEL_VOICE2 ) {
			netPainSoundTime = gameLocal.time + AI_NET_PAIN_SOUND_GAP_MSEC;
		}
		if ( ch == SND_CHANNEL_VOICE || ch == SND_CHANNEL_VOICE2 ) {
			netLastVoiceSoundTime = gameLocal.time;
			if ( aifl.dead || ( netFlags & AI_NET_FLAG_DEAD ) != 0 ) {
				netDeathSoundPlayed = true;
			}
		}
	}
	return idActor::ClientReceiveEvent( event, time, msg );
}

/*
================
idAI::HordeDebugLine
================
*/
idStr idAI::HordeDebugLine( void ) const {
	const idVec3 &org = physicsObj.GetOrigin();
	// a client's replica runs no AI: its movement and tactical state were never set
	if ( networkReplica ) {
		return va( "%s replica hidden=%d health=%d at %d %d %d marker=%d", name.c_str(), IsHidden() ? 1 : 0, health,
			(int)org.x, (int)org.y, (int)org.z, hordeMarker );
	}
	const int area = aas != NULL ? aas->PointAreaNum( org ) : -1;
	idEntity *enemyEnt = enemy.ent.GetEntity();
	// can this monster's navigation reach its enemy at all? (-1: no enemy)
	const int route = enemyEnt != NULL ? HordeRouteTime( enemyEnt->GetPhysics()->GetOrigin() ) : -1;
	return va( "%s class=%s hidden=%d think=%d active=%d dormant=%d health=%d at %d %d %d area=%d aas=%s route=%d move=%s status=%d%s%s%s tac=%s enemy=%s%s range=%d legs=%s torso=%s seen_ago=%d simple=%d",
		name.c_str(), spawnArgs.GetString( "classname" ), IsHidden() ? 1 : 0, thinkFlags, IsActive() ? 1 : 0, fl.isDormant ? 1 : 0, health, (int)org.x, (int)org.y, (int)org.z, area,
		aas != NULL ? "yes" : "no", route, aiMoveCommandString[ move.moveCommand ], (int)move.moveStatus,
		move.fl.moving ? " moving" : "", move.fl.done ? " done" : "", move.fl.blocked ? " blocked" : "",
		aiTacticalString[ combat.tacticalCurrent ], enemyEnt != NULL ? enemyEnt->GetName() : "-", enemy.fl.visible ? " vis" : "",
		enemyEnt != NULL ? (int)enemy.range : -1, const_cast< idAnimator & >( animator ).CurrentAnim( ANIMCHANNEL_LEGS )->AnimFullName(),
		const_cast< idAnimator & >( animator ).CurrentAnim( ANIMCHANNEL_TORSO )->AnimFullName(),
		enemy.lastVisibleTime ? gameLocal.time - enemy.lastVisibleTime : -1, aifl.simpleThink ? 1 : 0 );
}
