// openQ4 additions to the SDK game sources; see src/game/LICENSE.
//
// Enhanced rigid bodies (PHYS-02, g_enhancedPhysics 1). Included at the end of
// both game trees' physics/Physics_RigidBody.cpp, so the file-local helpers and
// constants there are in scope. The solver kernels live in EnhancedSolver.h.
//
// One step, for a body that is awake, free and passive debris:
//   1. semi-implicit integration of gravity, external forces, liquid drag and
//      buoyancy and the authored linear/angular friction
//   2. one translation sweep along the motion (idClip::Contacts with a
//      speculative depth), which is both the collision test and the contact
//      query, plus persistent contacts kept from earlier steps
//   3. warm-started sequential impulses with Coulomb, rolling and spinning
//      friction, restitution above a threshold, speculative gaps and
//      pseudo-velocity penetration recovery; a contact with another moving
//      body is a two-body row whose reaction that body receives
//   4. the position step limited to the time of impact, and a rotation sweep
//      only when the body turns far enough in one step to swing into a surface
//   5. quiet-frame sleeping with a correct wake on any impulse, force, push or
//      script move (Activate), and an energy guard
// Everything enhanced-only is transient: nothing new is saved or networked.

#include "EnhancedContacts.h"

// A contact kept from an earlier step may be this far from where a sweep last
// reported it before it is dropped.
static const float ENHANCED_KEPT_CONTACT_REACH = 3.0f;

/*
================
idPhysics_RigidBody::UsesEnhancedPhysics

  Enhanced mode applies to passive bodies only: moveables, moveable items,
  brittle-fracture shards and client-side debris. Projectiles (grenade bounces
  are gameplay), vehicles, AI that fly on rigid-body physics and bound bodies
  keep the legacy simulation in both modes.
================
*/
bool idPhysics_RigidBody::UsesEnhancedPhysics( void ) const {
	if ( !gameLocal.enhancedPhysics || hasMaster || noContact ) {
		return false;
	}
	if ( enhancedEligibility < 0 ) {
		// projectiles derive from idEntity directly, so they never match
		bool eligible = false;
		if ( self ) {
			eligible = self->entityNumber == ENTITYNUM_CLIENT ||
						self->IsType( idMoveable::GetClassType() ) ||
						self->IsType( idItem::GetClassType() ) ||
						self->IsType( idBrittleFracture::GetClassType() );
		}
		enhancedEligibility = eligible ? 1 : 0;
	}
	return enhancedEligibility == 1;
}

/*
================
idPhysics_RigidBody::ResetEnhancedState

  Drops the transient enhanced state. Called whenever something other than the
  step moves the body or replaces what it is (a teleport, a script move, a new
  clip model, a bind, a snapshot, a restored state): the manifold describes
  surfaces around a pose the body no longer has, and the quiet steps it counted
  were counted there. The next step rebuilds both.
================
*/
void idPhysics_RigidBody::ResetEnhancedState( void ) {
	enhancedQuietFrames = 0;
	enhancedNumCached = 0;
	enhancedEarlyRestBlocked = false;
}

/*
================
idPhysics_RigidBody::EnhancedSolvesContactWith

  True when this body's last step solved a contact with the entity. Of two
  awake enhanced bodies one owns each contact between them, and the other
  leaves it alone only while the owner really has it: the owner's contact
  query is a sweep along its own motion and does not report a body it moves
  away from or alongside.
================
*/
bool idPhysics_RigidBody::EnhancedSolvesContactWith( int entityNum ) const {
	for ( int i = 0; i < enhancedNumCached; i++ ) {
		if ( enhancedCache[i].entityNum == entityNum && ( enhancedCache[i].age <= 1 || enhancedCache[i].impulse[0] > 0.0f ) ) {
			return true;
		}
	}
	return false;
}

/*
================
idPhysics_RigidBody::EnhancedBackedAlong

  True when this body cannot give way to a push against the normal (the normal
  points from this body toward the one that asks): its last step ended with a
  loaded contact of its own facing that way, and it is not moving off that
  support toward the body that asks. The crate below in a stack is backed by
  the floor; a crate struck from the side on an open floor is not.
================
*/
bool idPhysics_RigidBody::EnhancedBackedAlong( const idVec3 &normal, const idVec3 &pointVelocity ) const {
	if ( pointVelocity * normal > STOP_SPEED ) {
		return false;
	}
	for ( int i = 0; i < enhancedNumCached; i++ ) {
		const OpenQ4Physics::cachedContact_t &cached = enhancedCache[i];
		if ( cached.impulse[0] > 0.0f && cached.normal.x * normal.x + cached.normal.y * normal.y + cached.normal.z * normal.z > 0.5f ) {
			return true;
		}
	}
	return false;
}

/*
================
StoreEnhancedContactFrame

  Records a cached contact in the frame of the body it touches (identity for the
  world), so the persistent manifold can follow that body, and which entity
  that was: an entity number is reused after its entity is removed.
================
*/
static void StoreEnhancedContactFrame( OpenQ4Physics::cachedContact_t &cached ) {
	cached.localPoint = cached.point;
	cached.localNormal = cached.normal;
	cached.anchor = cached.point;
	cached.serial = ( cached.entityNum >= 0 && cached.entityNum < MAX_GENTITIES ) ? gameLocal.spawnIds[cached.entityNum] : 0;
	idEntity *other = ( cached.entityNum >= 0 && cached.entityNum < MAX_GENTITIES ) ? gameLocal.entities[cached.entityNum] : NULL;
	if ( !other || other == gameLocal.world || !other->GetPhysics() ) {
		return;
	}
	const idPhysics *physics = other->GetPhysics();
	const int id = ( cached.id >= 0 && cached.id < physics->GetNumClipModels() ) ? cached.id : 0;
	const idVec3 &origin = physics->GetOrigin( id );
	const idMat3 &axis = physics->GetAxis( id );
	const idVec3 point( cached.point.x, cached.point.y, cached.point.z );
	const idVec3 normal( cached.normal.x, cached.normal.y, cached.normal.z );
	const idVec3 localPoint = ( point - origin ) * axis.Transpose();
	const idVec3 localNormal = normal * axis.Transpose();
	cached.localPoint = OpenQ4Physics::Vec3( localPoint.ToFloatPtr() );
	cached.anchor = cached.localPoint;
	cached.localNormal = OpenQ4Physics::Vec3( localNormal.ToFloatPtr() );
}

/*
================
EnhancedDebugMatches

  rb_enhancedDebug names one body, or every body whose name starts with the
  text before a trailing '*'.
================
*/
static bool EnhancedDebugMatches( const char *name, const char *pattern ) {
	const int length = idStr::Length( pattern );
	if ( length > 0 && pattern[length - 1] == '*' ) {
		return idStr::Icmpn( name, pattern, length - 1 ) == 0;
	}
	return idStr::Icmp( name, pattern ) == 0;
}

/*
================
EnhancedIsFinite
================
*/
static bool EnhancedIsFinite( const idVec3 &v ) {
	return OpenQ4Physics::IsFinite( v.x ) && OpenQ4Physics::IsFinite( v.y ) && OpenQ4Physics::IsFinite( v.z );
}

static bool EnhancedIsFinite( const idMat3 &m ) {
	return EnhancedIsFinite( m[0] ) && EnhancedIsFinite( m[1] ) && EnhancedIsFinite( m[2] );
}

/*
================
idPhysics_RigidBody::EvaluateEnhanced
================
*/
bool idPhysics_RigidBody::EvaluateEnhanced( int timeStepMSec, int endTimeMSec ) {
	// rest, drop-to-floor placement and zero steps behave exactly as legacy
	if ( current.atRest >= 0 || timeStepMSec <= 0 || dropToFloor ) {
		return EvaluateLegacy( timeStepMSec, endTimeMSec );
	}

	const float timeStep = MS2SEC( timeStepMSec );
	current.lastTimeStep = timeStep;
	OpenQ4Physics::Telemetry &telemetry = OpenQ4Physics::GetTelemetry();
	const rigidBodyIState_t startState = current.i;

	clipModel->Unlink();

	// ---- 1. integrate forces into velocities (semi-implicit) ----
	// Angular velocity is read through the body's inverse inertia, which is the
	// SDK's one sixth of the inverse of its inertia tensor. Everything here
	// (the solver's angular response, the kinetic energy, the momentum written
	// back) uses that one matrix, so the body turns as it does in legacy.
	const idMat3 invInertiaWorld = RigidBodyInverseWorldInertiaTensor( current.i.orientation, inverseInertiaTensor );
	const OpenQ4Physics::Mat3 solverInvInertia( invInertiaWorld.ToFloatPtr() );
	idVec3 linearVelocity = inverseMass * current.i.linearMomentum;
	idVec3 angularVelocity = invInertiaWorld * current.i.angularMomentum;
	const float energyBefore = 0.5f * mass * linearVelocity.LengthSqr() + 0.5f * ( angularVelocity * current.i.angularMomentum );

	idVec3 force = current.externalForce;
	idVec3 torque = current.externalTorque;
	if ( IsInWater() ) {
		force -= ( RB_WATER_FRICTION_SCALE - 1.0f ) * linearFriction * current.i.linearMomentum;
		torque -= ( RB_WATER_FRICTION_SCALE - 1.0f ) * angularFriction * current.i.angularMomentum;
		force -= RB_LIQUID_BUOYANCY * mass * gravityVector;
	}
	linearVelocity += timeStep * ( gravityVector + inverseMass * force );
	angularVelocity += timeStep * ( invInertiaWorld * torque );
	// the authored friction is a momentum decay rate, applied implicitly
	linearVelocity *= 1.0f / ( 1.0f + linearFriction * timeStep );
	angularVelocity *= 1.0f / ( 1.0f + angularFriction * timeStep );
	const idVec3 forceWorkVelocity = linearVelocity;
	const idVec3 preSolveAngularVelocity = angularVelocity;

	// ---- 2. contacts: one sweep along the motion, plus the persistent manifold ----
	enhancedShape_t shape;
	shape.Set( clipModel, current.i.position, current.i.orientation );
	const idTraceModel *trm = shape.trm;
	float *vertices = shape.vertices;
	const int numVertices = shape.numVertices;

	const float speed = linearVelocity.Length();
	idVec6 dir;
	dir.SubVec3( 0 ) = linearVelocity;
	if ( dir.SubVec3( 0 ).Normalize() < 1e-3f ) {
		dir.SubVec3( 0 ) = gravityNormal;
	}
	dir.SubVec3( 1 ) = angularVelocity;
	dir.SubVec3( 1 ).Normalize();
	const float depth = Max( CONTACT_EPSILON, speed * timeStep + rb_enhancedMargin.GetFloat() );

	contactInfo_t swept[RB_CONTACTS_MAX];
	const int numSwept = gameLocal.Contacts( self, swept, RB_CONTACTS_MAX, current.i.position, dir, depth, clipModel,
								current.i.orientation, RigidBodyClipMask( clipMask ), self );

	OpenQ4Physics::rigidContact_t solve[RB_CONTACTS_MAX];
	contactInfo_t infos[RB_CONTACTS_MAX];
	int ages[RB_CONTACTS_MAX];
	int types[RB_CONTACTS_MAX];			// the collision model's contact type and the body
	int features[RB_CONTACTS_MAX];		// feature that made each contact (EnhancedContacts.h)
	float gaps[RB_CONTACTS_MAX];
	idVec3 anchors[RB_CONTACTS_MAX];	// for kept contacts, where a sweep last reported them (the other body's frame)
	int count = 0;

	for ( int i = 0; i < numSwept && count < RB_CONTACTS_MAX; i++ ) {
		// The row goes where the body is now, not where the sweep met the surface,
		// and contacts are compared there: two reports of one vertex meeting one
		// surface merge, and a contact kept from the last step (stored where the
		// body was) is recognised as the one the sweep reports again.
		contactInfo_t info = swept[i];
		float gap = 0.0f;
		int feature = -1;
		if ( numVertices ) {
			idVec3 pointNow;
			gap = EnhancedContactGap( self, info, shape, dir.SubVec3( 0 ), rb_enhancedFeatureGaps.GetBool(), pointNow, feature );
			info.point = pointNow;
			info.dist = info.normal * info.point;
		}
		// merge nearby contacts on the same surface, as legacy does
		bool merged = false;
		for ( int j = 0; j < count; j++ ) {
			if ( infos[j].entityNum == info.entityNum && infos[j].id == info.id &&
				 ( infos[j].point - info.point ).LengthSqr() < Square( RB_CONTACT_MERGE_EPSILON ) &&
				 infos[j].normal * info.normal > 0.9f ) {
				merged = true;
				if ( gap < gaps[j] ) {
					// the same surface from nearer: keep the smaller gap
					infos[j] = info;
					types[j] = swept[i].type;
					features[j] = feature;
					gaps[j] = gap;
				}
				break;
			}
		}
		if ( merged ) {
			continue;
		}
		infos[count] = info;
		ages[count] = 0;
		anchors[count].Zero();
		types[count] = swept[i].type;
		features[count] = feature;
		gaps[count] = gap;
		count++;
	}

	// persistent manifold: surfaces touched in recent steps that this sweep did not
	// report. A sweep that starts slightly inside another body reports nothing, so
	// without this a body resting on a jostled neighbour could drop through it. The
	// plane is kept in the other body's frame and follows it as it moves.
	//
	// A kept contact that carried load in the last step does not expire: the
	// sweep cannot report a surface the body starts a hair inside, which is
	// where a resting body can sit, and until 29 November 2026 such a contact
	// was dropped after rb_enhancedPersistFrames steps like any other. A crate
	// standing on another then fell through it eight steps after it came to
	// rest there. It may not wander from where a sweep last reported it,
	// though: the plane has no edges, and a body pushed off a ledge would
	// otherwise stand on it in the air.
	const int persistFrames = rb_enhancedPersistFrames.GetInteger();
	for ( int c = 0; c < enhancedNumCached && count < RB_CONTACTS_MAX; c++ ) {
		const OpenQ4Physics::cachedContact_t &cached = enhancedCache[c];
		const bool loaded = cached.impulse[0] > 0.0f;
		if ( ( cached.age >= persistFrames && !loaded ) || cached.entityNum < 0 || cached.entityNum >= MAX_GENTITIES ) {
			continue;
		}
		idEntity *other = gameLocal.entities[cached.entityNum];
		if ( !other || gameLocal.spawnIds[cached.entityNum] != cached.serial ) {
			continue;		// removed, or another entity in its slot
		}
		idVec3 cachedPoint( cached.point.x, cached.point.y, cached.point.z );
		idVec3 cachedNormal( cached.normal.x, cached.normal.y, cached.normal.z );
		idVec3 anchorWorld( cached.anchor.x, cached.anchor.y, cached.anchor.z );
		if ( other != gameLocal.world ) {
			const idPhysics *otherPhysics = other->GetPhysics();
			// id 0 is always allowed: a spline mover (a tram car) has a clip model but reports
			// none, and GetContents( 0 ) is 0 for a physics that has no clip model
			if ( !otherPhysics || cached.id < 0 || cached.id >= Max( 1, otherPhysics->GetNumClipModels() ) ||
				 otherPhysics->GetContents( cached.id ) == 0 ) {
				continue;		// hidden or no longer solid: nothing is there to rest on
			}
			const idVec3 &otherOrigin = otherPhysics->GetOrigin( cached.id );
			const idMat3 &otherAxis = otherPhysics->GetAxis( cached.id );
			cachedPoint = otherOrigin + idVec3( cached.localPoint.x, cached.localPoint.y, cached.localPoint.z ) * otherAxis;
			cachedNormal = idVec3( cached.localNormal.x, cached.localNormal.y, cached.localNormal.z ) * otherAxis;
			anchorWorld = otherOrigin + anchorWorld * otherAxis;
		}
		bool reported = false;
		for ( int j = 0; j < count && !reported; j++ ) {
			reported = infos[j].entityNum == cached.entityNum && infos[j].id == cached.id &&
						infos[j].normal * cachedNormal > 0.9f && ( infos[j].point - cachedPoint ).LengthSqr() < Square( RB_CONTACT_MERGE_EPSILON );
		}
		if ( reported ) {
			continue;
		}
		idVec3 point;
		float separation;
		if ( !EnhancedRenewContact( shape, cached.type, cached.feature, cachedPoint, cachedNormal, rb_enhancedMargin.GetFloat(), 8.0f,
				point, separation ) ) {
			continue;
		}
		if ( ( point - anchorWorld ).LengthSqr() > Square( ENHANCED_KEPT_CONTACT_REACH ) ) {
			continue;
		}
		contactInfo_t &info = infos[count];
		memset( &info, 0, sizeof( info ) );
		info.type = CONTACT_TRMVERTEX;
		info.point = point;
		info.normal = cachedNormal;
		info.dist = info.normal * info.point;
		info.entityNum = cached.entityNum;
		info.id = cached.id;
		info.material = NULL;
		ages[count] = loaded ? 1 : cached.age + 1;
		anchors[count] = idVec3( cached.anchor.x, cached.anchor.y, cached.anchor.z );
		types[count] = cached.type;
		features[count] = cached.feature;
		gaps[count] = separation;
		count++;
	}

	// build solver contacts
	const idVec3 centerOfMassWorld = current.i.position + centerOfMass * current.i.orientation;
	const int islandRestFrames = rb_enhancedIslandRestFrames.GetInteger();
	bool neighbourSettling = false;		// touches a moving body that is awake and not yet quiet
	bool touchesMoving = false;
	bool owned[RB_CONTACTS_MAX];
	for ( int i = 0; i < count; i++ ) {
		owned[i] = true;
		OpenQ4Physics::rigidContact_t &c = solve[i];
		memset( &c, 0, sizeof( c ) );
		c.point = OpenQ4Physics::Vec3( infos[i].point.ToFloatPtr() );
		c.normal = OpenQ4Physics::Vec3( infos[i].normal.ToFloatPtr() );
		c.separation = numVertices ? gaps[i] : 0.0f;
		c.otherKey = ( infos[i].entityNum << 10 ) | ( infos[i].id & 1023 );
		idEntity *other = ( infos[i].entityNum >= 0 && infos[i].entityNum < MAX_GENTITIES ) ? gameLocal.entities[infos[i].entityNum] : NULL;
		if ( other && other != gameLocal.world ) {
			impactInfo_t impact;
			memset( &impact, 0, sizeof( impact ) );
			other->GetImpactInfo( self, infos[i].id, infos[i].point, &impact );
			c.otherInvMass = impact.invMass;
			c.otherInvInertia = OpenQ4Physics::Mat3( impact.invInertiaTensor.ToFloatPtr() );
			c.otherR = OpenQ4Physics::Vec3( impact.position.ToFloatPtr() );
			c.otherVelocity = OpenQ4Physics::Vec3( impact.velocity.ToFloatPtr() );
			c.otherSleeping = impact.invMass > 0.0f && other->IsAtRest();
			touchesMoving |= impact.invMass > 0.0f;
			// Contact ownership between two awake enhanced bodies: each contact is
			// solved once per frame, by the body on top for a stacking contact and
			// by the lower entity number for a side contact. Both bodies sweeping
			// into each other and both solving (and both handing back reactions)
			// pumped energy up and down stacks. The other body is the owner only
			// while its own last step solved a contact with this one; a contact it
			// does not see is solved here, or nobody would.
			const idPhysics *otherPhysics = impact.invMass > 0.0f ? other->GetPhysics() : NULL;
			const idPhysics_RigidBody *otherBody = NULL;
			if ( otherPhysics && otherPhysics->IsType( idPhysics_RigidBody::GetClassType() ) &&
				 static_cast<const idPhysics_RigidBody *>( otherPhysics )->UsesEnhancedPhysics() ) {
				otherBody = static_cast<const idPhysics_RigidBody *>( otherPhysics );
				// a body with something behind it passes the load on instead of giving way
				c.otherBacked = otherBody->EnhancedBackedAlong( infos[i].normal, impact.velocity );
			}
			if ( impact.invMass > 0.0f && !c.otherSleeping ) {
				if ( otherBody ) {
					const float up = -( infos[i].normal * gravityNormal );	// > 0: this body rests on the other
					if ( ( up < -0.3f || ( up <= 0.3f && self->entityNumber > other->entityNumber ) ) &&
						 otherBody->EnhancedSolvesContactWith( self->entityNumber ) ) {
						owned[i] = false;
					}
					if ( otherBody->enhancedQuietFrames < islandRestFrames ) {
						neighbourSettling = true;
					}
				} else {
					// a figure, an actor or a legacy body: nothing says it is settling
					neighbourSettling = true;
				}
			}
		}
	}

	// the time of impact and the list of what the body touches use every contact;
	// the solve only the owned, leading ones per surface
	OpenQ4Physics::rigidContact_t all[RB_CONTACTS_MAX];
	contactInfo_t allInfos[RB_CONTACTS_MAX];
	const int allCount = count;
	memcpy( all, solve, sizeof( solve[0] ) * count );
	memcpy( allInfos, infos, sizeof( infos[0] ) * count );
	{
		bool keep[RB_CONTACTS_MAX];
		OpenQ4Physics::MarkLeadingContacts( solve, count, 1.0f, [&infos]( int a, int b ) {
			return infos[a].entityNum == infos[b].entityNum && infos[a].id == infos[b].id;
		}, keep );
		int kept = 0;
		for ( int i = 0; i < count; i++ ) {
			if ( keep[i] && owned[i] ) {
				solve[kept] = solve[i];
				infos[kept] = infos[i];
				ages[kept] = ages[i];
				anchors[kept] = anchors[i];
				types[kept] = types[i];
				features[kept] = features[i];
				kept++;
			}
		}
		count = kept;
	}

	// warm start from last step's impulses; each cached contact starts one row
	{
		bool taken[ENHANCED_CACHE_SIZE];
		memset( taken, 0, sizeof( taken ) );
		for ( int i = 0; i < count; i++ ) {
			OpenQ4Physics::contactKey_t key;
			key.point = solve[i].point;
			key.normal = solve[i].normal;
			key.entityNum = infos[i].entityNum;
			key.id = infos[i].id;
			key.body = 0;
			const int match = OpenQ4Physics::MatchCachedContact( key, enhancedCache, enhancedNumCached, RB_CONTACT_MERGE_EPSILON );
			if ( match >= 0 && !taken[match] ) {
				taken[match] = true;
				memcpy( solve[i].impulse, enhancedCache[match].impulse, sizeof( solve[i].impulse ) );
			}
			solve[i].newContact = match < 0 && ages[i] == 0;
		}
	}

	// ---- 3. solve ----
	OpenQ4Physics::rigidSolverSettings_t settings;
	settings.timeStep = timeStep;
	settings.iterations = idMath::ClampInt( 1, 64, rb_enhancedIterations.GetInteger() );
	settings.friction = idMath::ClampFloat( 0.05f, 1.2f, contactFriction * rb_enhancedFrictionScale.GetFloat() );
	settings.rollingFriction = rb_enhancedRollingFriction.GetFloat();
	settings.spinningFriction = rb_enhancedSpinningFriction.GetFloat();
	settings.restitution = idMath::ClampFloat( 0.0f, 1.0f, bouncyness );
	// a body never bounces off what gravity alone gave it in a couple of steps
	settings.bounceThreshold = Max( 2.0f * STOP_SPEED, 2.0f * gravityVector.Length() * timeStep );
	settings.slop = 0.1f;
	settings.recoveryRate = 0.4f;
	settings.maxRecoverySpeed = 40.0f;
	settings.deepPenetration = 4.0f;
	settings.warmStart = 0.85f;
	settings.restGap = 0.5f * settings.slop;
	settings.impactFriction = idMath::ClampFloat( 0.0f, 1.0f, rb_enhancedImpactFrictionScale.GetFloat() );
	// A body that touches another moving body does not rebound off its own
	// support either: a stack that bounced on the loads its members hand each
	// other never came to rest.
	settings.bounceResting = rb_enhancedBounceResting.GetBool() && !touchesMoving;

	OpenQ4Physics::rigidBody_t body;
	body.invMass = inverseMass;
	body.invInertia = solverInvInertia;
	body.centerOfMass = OpenQ4Physics::Vec3( centerOfMassWorld.ToFloatPtr() );
	body.linearVelocity = OpenQ4Physics::Vec3( linearVelocity.ToFloatPtr() );
	body.angularVelocity = OpenQ4Physics::Vec3( angularVelocity.ToFloatPtr() );
	OpenQ4Physics::SolveRigidContacts( body, solve, count, settings );

	// energy guard: contact resolution may only remove energy from the body and
	// the bodies it shares contacts with, taken together; gravity and external
	// forces may add the work they did over the step
	{
		const float work = Max( 0.0f, timeStep * ( ( mass * gravityVector + force ) * forceWorkVelocity + torque * preSolveAngularVelocity ) );
		const OpenQ4Physics::Vec3 momentum = OpenQ4Physics::AngularMomentumFor( solverInvInertia, body.angularVelocity );
		const float energyAfter = 0.5f * mass * body.linearVelocity.LengthSqr() + 0.5f * body.angularVelocity.Dot( momentum );
		const float given = OpenQ4Physics::OtherBodiesEnergyChange( solve, count );
		const float scale = OpenQ4Physics::EnergyScale( energyAfter, energyBefore + work - given + 1e-3f * ( energyBefore + 1.0f ) );
		if ( scale < 1.0f ) {
			body.linearVelocity *= scale;
			body.angularVelocity *= scale;
			telemetry.NoteCounter( OpenQ4Physics::COUNTER_ENERGY_CLAMPS );
		}
	}
	linearVelocity.Set( body.linearVelocity.x, body.linearVelocity.y, body.linearVelocity.z );
	angularVelocity.Set( body.angularVelocity.x, body.angularVelocity.y, body.angularVelocity.z );

	// ---- 4. move: translate up to the time of impact, sweep large rotations ----
	float fraction = OpenQ4Physics::MotionFraction( body, all, allCount, timeStep, settings.slop );
	const idVec3 pseudoLinear( body.pseudoLinear.x, body.pseudoLinear.y, body.pseudoLinear.z );
	const idVec3 pseudoAngular( body.pseudoAngular.x, body.pseudoAngular.y, body.pseudoAngular.z );
	idVec3 translation = ( timeStep * fraction ) * ( linearVelocity + pseudoLinear );
	if ( numSwept >= RB_CONTACTS_MAX && translation.LengthSqr() > Square( 0.01f ) ) {
		// The contact query filled up, so it may have stopped before it reached
		// everything in the body's path (the world's contacts come first). The
		// motion is swept instead, as legacy sweeps every step.
		trace_t path;
		telemetry.NoteCounter( OpenQ4Physics::COUNTER_SWEPT );
		gameLocal.Translation( self, path, current.i.position, current.i.position + translation, clipModel, current.i.orientation,
								RigidBodyClipMask( clipMask ), self );
		if ( path.fraction < 1.0f ) {
			translation *= path.fraction;
			fraction *= path.fraction;
		}
	}
	idVec3 newCenter = centerOfMassWorld + translation;

	idVec3 spin = angularVelocity + pseudoAngular;
	const float spinSpeed = spin.Normalize();
	idMat3 newOrientation = current.i.orientation;
	trace_t rotationCollision;
	bool rotationCollided = false;
	if ( spinSpeed > 1e-6f ) {
		// the articulated-figure integrator's convention: idMat3 rows are the
		// body axes, so the axis turns by the negative angle on the right
		idRotation turn( vec3_origin, spin, -RAD2DEG( spinSpeed * timeStep * fraction ) );
		turn.Normalize180();
		newOrientation = current.i.orientation * turn.ToMat3();
		newOrientation.OrthoNormalizeSelf();
		const float radius = clipModel->GetBounds().GetRadius();
		// A turn this large can swing a corner into a surface the translation
		// sweep did not see. The turned pose is tested first: a body that fits
		// where the turn leaves it has swung into nothing, and one overlap test
		// costs a small fraction of a rotation sweep. Only when the turned pose
		// is blocked is the turn swept, the way legacy sweeps it, about the
		// centre of mass, to find where it stops. (Until 29 November 2026 every
		// such turn was swept. Bodies lost their spin within a step or two then,
		// so few turns were large; once debris kept its spin the sweeps cost
		// five times everything else the step does.)
		if ( spinSpeed * timeStep * fraction * radius > rb_enhancedRotationSweep.GetFloat() &&
			 gameLocal.Contents( self, newCenter - centerOfMass * newOrientation, clipModel, newOrientation, RigidBodyClipMask( clipMask ), self ) != 0 ) {
			idMat3 axis;
			TransposeMultiply( current.i.orientation, newOrientation, axis );
			idRotation rotation = axis.ToRotation();
			rotation.SetOrigin( newCenter );
			const idVec3 start = newCenter - centerOfMass * current.i.orientation;
			telemetry.NoteCounter( OpenQ4Physics::COUNTER_SWEPT );
			if ( gameLocal.Rotation( self, rotationCollision, start, rotation, clipModel, current.i.orientation,
									RigidBodyClipMask( clipMask ), self ) ) {
				// stop the turn at the surface; next step's solve meets it through
				// the cached contact
				rotationCollided = true;
				newOrientation = rotationCollision.endAxis;
				newCenter = rotationCollision.endpos + centerOfMass * newOrientation;
			}
		}
	}

	// A state that is not finite never reaches the clip world: the body goes
	// back to where the step found it and rests there.
	if ( !EnhancedIsFinite( newCenter ) || !EnhancedIsFinite( newOrientation ) || !EnhancedIsFinite( linearVelocity ) || !EnhancedIsFinite( angularVelocity ) ) {
		current.i = startState;
		clipModel->Link( self, clipModel->GetId(), current.i.position, current.i.orientation );
		gameLocal.Warning( "enhanced rigid body step was not finite for entity '%s' type '%s' at (%s); put to rest",
					self->name.c_str(), self->GetType()->classname, current.i.position.ToString( 0 ) );
		ResetEnhancedState();
		current.pushVelocity.Zero();
		current.externalForce.Zero();
		current.externalTorque.Zero();
		Rest();
		return false;
	}

	const idVec3 oldPosition = current.i.position;
	const idMat3 oldOrientation = current.i.orientation;
	// what the body really did this step, position-only recovery included
	const float movedSpeed = ( newCenter - centerOfMassWorld ).Length() / timeStep;
	const float turnedSpeed = spinSpeed * fraction;
	current.i.orientation = newOrientation;
	current.i.position = newCenter - centerOfMass * newOrientation;
	current.i.linearMomentum = mass * linearVelocity;
	{
		// through the same inverse inertia the next step reads it with
		const idMat3 newInvInertiaWorld = RigidBodyInverseWorldInertiaTensor( newOrientation, inverseInertiaTensor );
		const OpenQ4Physics::Vec3 momentum = OpenQ4Physics::AngularMomentumFor( OpenQ4Physics::Mat3( newInvInertiaWorld.ToFloatPtr() ),
																			OpenQ4Physics::Vec3( angularVelocity.ToFloatPtr() ) );
		current.i.angularMomentum.Set( momentum.x, momentum.y, momentum.z );
	}

	clipModel->Link( self, clipModel->GetId(), current.i.position, current.i.orientation );

	DebugDraw();

	// ---- reactions, impact callbacks, contact bookkeeping ----
	bool supported = false;
	float supportImpulse = 0.0f;		// what the contacts carry against gravity
	float strongestImpact = 0.0f;
	int strongest = -1;
	for ( int i = 0; i < count; i++ ) {
		const OpenQ4Physics::rigidContact_t &c = solve[i];
		const float up = -( infos[i].normal * gravityNormal );
		if ( c.impulse[0] > 0.0f && up > 0.7f ) {
			supported = true;
		}
		if ( up > 0.0f ) {
			supportImpulse += c.impulse[0] * up;
		}
		if ( c.impactSpeed < strongestImpact ) {
			strongestImpact = c.impactSpeed;
			strongest = i;
		}
		idEntity *other = ( infos[i].entityNum >= 0 && infos[i].entityNum < MAX_GENTITIES ) ? gameLocal.entities[infos[i].entityNum] : NULL;
		if ( !other || other == gameLocal.world || !c.reacts ) {
			continue;
		}
		const OpenQ4Physics::Vec3 J = OpenQ4Physics::ContactImpulse( c );
		const idVec3 impulse( -J.x, -J.y, -J.z );
		other->ApplyImpulse( self, infos[i].id, infos[i].point, impulse );
	}
	// a body wedged between surfaces none of which faces up (a groove steeper
	// than 45 degrees) is supported when they carry most of its weight together
	if ( supportImpulse > 0.5f * mass * gravityVector.Length() * timeStep ) {
		supported = true;
	}

	bool stoppedByCallback = false;
	if ( strongest >= 0 && strongestImpact < -STOP_SPEED ) {
		// the impact callback legacy issues for each collision: bounce sounds,
		// impact damage, break-on-impact and explode-on-impact. A support that
		// only carries the body's load is not one.
		trace_t collision;
		memset( &collision, 0, sizeof( collision ) );
		collision.fraction = 0.0f;
		collision.endpos = current.i.position;
		collision.endAxis = current.i.orientation;
		collision.c = infos[strongest];
		// velocity at the contact point before the solve, relative to the other body
		const idVec3 r = infos[strongest].point - centerOfMassWorld;
		const idVec3 otherVelocity( solve[strongest].otherVelocity.x, solve[strongest].otherVelocity.y, solve[strongest].otherVelocity.z );
		const idVec3 impactVelocity = forceWorkVelocity + preSolveAngularVelocity.Cross( r ) - otherVelocity;
		stoppedByCallback = self->Collide( collision, impactVelocity );
	}
	if ( rotationCollided && !stoppedByCallback ) {
		idEntity *other = ( rotationCollision.c.entityNum >= 0 && rotationCollision.c.entityNum < MAX_GENTITIES ) ? gameLocal.entities[rotationCollision.c.entityNum] : NULL;
		if ( other && other != gameLocal.world && !other->IsAtRest() ) {
			other->ApplyImpulse( self, rotationCollision.c.id, rotationCollision.c.point, vec3_origin );
		}
	}

	// cache this step's contacts for warm starting and the persistent manifold:
	// the ones that carried load first, when there are more than the cache holds
	enhancedNumCached = 0;
	for ( int pass = 0; pass < 2; pass++ ) {
		for ( int i = 0; i < count && enhancedNumCached < ENHANCED_CACHE_SIZE; i++ ) {
			if ( ( solve[i].impulse[0] > 0.0f ) != ( pass == 0 ) ) {
				continue;
			}
			OpenQ4Physics::cachedContact_t &cached = enhancedCache[enhancedNumCached++];
			cached.point = solve[i].point;
			cached.normal = solve[i].normal;
			cached.entityNum = infos[i].entityNum;
			cached.id = infos[i].id;
			cached.body = 0;
			cached.age = ages[i];
			cached.type = features[i] >= 0 ? types[i] : 0;
			cached.feature = features[i];
			memcpy( cached.impulse, solve[i].impulse, sizeof( cached.impulse ) );
			StoreEnhancedContactFrame( cached );
			if ( ages[i] > 0 ) {
				// kept, not reported: it stays anchored where a sweep last saw it
				cached.anchor = OpenQ4Physics::Vec3( anchors[i].ToFloatPtr() );
			}
		}
	}
	if ( rotationCollided && enhancedNumCached < ENHANCED_CACHE_SIZE ) {
		OpenQ4Physics::cachedContact_t &cached = enhancedCache[enhancedNumCached++];
		memset( &cached, 0, sizeof( cached ) );
		cached.point = OpenQ4Physics::Vec3( rotationCollision.c.point.ToFloatPtr() );
		cached.normal = OpenQ4Physics::Vec3( rotationCollision.c.normal.ToFloatPtr() );
		cached.entityNum = rotationCollision.c.entityNum;
		cached.id = rotationCollision.c.id;
		cached.feature = -1;
		StoreEnhancedContactFrame( cached );
	}

	// The shared contact list (ground checks, contact entities, the rest test)
	// holds what still touches, whoever solves it: a body leaning on one that
	// owns their contact must still be woken when that body moves away.
	ClearContacts();
	if ( numVertices ) {
		for ( int i = 0; i < numVertices; i++ ) {
			const idVec3 world = current.i.position + trm->verts[i] * current.i.orientation;
			vertices[i * 3 + 0] = world.x;
			vertices[i * 3 + 1] = world.y;
			vertices[i * 3 + 2] = world.z;
		}
	}
	for ( int i = 0; i < allCount; i++ ) {
		const float gap = numVertices ? OpenQ4Physics::PlaneSeparation( vertices, numVertices, all[i].normal, all[i].point ) : 0.0f;
		if ( gap <= CONTACT_EPSILON * 4.0f ) {
			contacts.Append( allInfos[i] );
		}
	}
	AddContactEntitiesForContacts();

	// ---- 5. sleep ----
	OpenQ4Physics::sleepSettings_t sleep;
	sleep.linearSpeed = rb_enhancedSleepSpeed.GetFloat();
	sleep.angularSpeed = rb_enhancedSleepAngularSpeed.GetFloat();
	sleep.quietFrames = Max( 1, rb_enhancedSleepFrames.GetInteger() );
	// quiet is judged on the larger of the velocity and the motion the step
	// made: a body being pushed out of an overlap moves without any velocity
	const float quietLinear = Max( linearVelocity.Length(), movedSpeed );
	const float quietAngular = Max( angularVelocity.Length(), turnedSpeed );
	bool cameToRest = false;
	if ( quietLinear > sleep.linearSpeed || quietAngular > sleep.angularSpeed ) {
		enhancedUndisturbed = false;
	}
	if ( rb_enhancedDebug.GetString()[0] && self && EnhancedDebugMatches( self->name.c_str(), rb_enhancedDebug.GetString() ) ) {
		gameLocal.Printf( "RB_ENHANCED %s t=%d swept=%d contacts=%d supported=%d v=%.3f w=%.3f quiet=%d undisturbed=%d settling=%d blocked=%d fraction=%.3f pos=%s\n",
			self->name.c_str(), gameLocal.time, numSwept, count, supported ? 1 : 0, linearVelocity.Length(), angularVelocity.Length(),
			enhancedQuietFrames, enhancedUndisturbed ? 1 : 0, neighbourSettling ? 1 : 0, enhancedEarlyRestBlocked ? 1 : 0, fraction, current.i.position.ToString( 2 ) );
		for ( int i = 0; i < count; i++ ) {
			gameLocal.Printf( "  c%d ent=%d n=%s sep=%.3f appr=%.2f impact=%.2f imp=%.3f age=%d type=%d feature=%d shared=%d\n", i, infos[i].entityNum, infos[i].normal.ToString( 2 ),
				solve[i].separation, solve[i].approachSpeed, solve[i].impactSpeed, solve[i].impulse[0], ages[i], types[i], features[i], solve[i].sharesMass ? 2 : ( solve[i].reacts ? 1 : 0 ) );
		}
	}
	if ( stoppedByCallback ) {
		// as legacy: the callback stopped the body
		Rest();
		cameToRest = true;
	} else if ( OpenQ4Physics::UpdateSleep( enhancedQuietFrames, quietLinear, quietAngular, supported, sleep ) ) {
		Rest();
		cameToRest = true;
	} else if ( enhancedUndisturbed && rb_enhancedRestTest.GetBool() && supported && TestIfAtRest() ) {
		// Legacy's own test: three contacts around the centre of mass and almost
		// no motion. A body placed in a map passes it on its first step and never
		// simulates, in either mode. Waiting for the quiet window instead let a
		// pickup balanced on its perch lose the support contacts its sweep no
		// longer reported, tip over and fall out of reach. Only a body that has
		// not moved since it was created rests this way: one that has been
		// knocked about waits for the quiet window, or a settling pile would put
		// its members to rest and wake them again every few steps, as legacy does.
		Rest();
		cameToRest = true;
	} else if ( islandRestFrames > 0 && !enhancedEarlyRestBlocked && enhancedQuietFrames >= islandRestFrames && supported &&
				!neighbourSettling && TestIfAtRest() ) {
		// A quiet island rests early. The quiet window exists because a body
		// that rests while its neighbours still move is woken by them a step
		// later, over and over. When every moving body this one touches is
		// asleep or has been quiet as long as it has, nothing is left to wake
		// it, and a body that also passes legacy's test (three contacts around
		// its centre of mass) stands where it is: a stack that has been bumped
		// and has stopped goes back to sleep together after these few steps
		// instead of the whole window each. A body that fails the test (a
		// barrel on its side, a crate on an edge) waits for the window, and so
		// does one whose last rest did not hold (Activate).
		Rest();
		cameToRest = true;
	}
	// island sleeping: only a body that is still moving wakes what it touches; a
	// quiet one settling next to a neighbour lets both go to sleep together
	if ( !cameToRest && current.atRest < 0 && enhancedQuietFrames == 0 ) {
		ActivateContactEntities();
	}

	current.pushVelocity.Zero();
	current.lastTimeStep = timeStep;
	current.externalForce.Zero();
	current.externalTorque.Zero();

	if ( IsOutsideWorld() ) {
		gameLocal.Warning( "rigid body moved outside world bounds for entity '%s' type '%s' at (%s)",
					self->name.c_str(), self->GetType()->classname, current.i.position.ToString(0) );
		Rest();
	}

	return current.i.position != oldPosition || current.i.orientation != oldOrientation || !cameToRest;
}
