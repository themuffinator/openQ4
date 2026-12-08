// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
//----------------------------------------------------------------
// HordeSwarm.h
//
// openQ4 MP-26: the asset-free swarm and crowd coordination core for Horde.
//
// Decides HOW a crowd of server-spawned Strogg co-operates around a group of
// Marine fighters without touching world geometry directly:
//   - Role classification and role-weighted hunter loads across fighters
//   - Multi-fighter target scoring (reachability, clear line of fire, crowd
//     load with melee-ring saturation, finishability, isolation, direct and
//     pack threat, and target hysteresis)
//   - Radial melee surround-ring slot allocation, non-crossing flank arcs,
//     and outer-ring overflow detection (for hybrid ranged fallback)
//   - Ranged crossfire firing-sector spreading, melee-corridor avoidance,
//     and ally-spacing scoring for attack positions
//   - Local 2D crowd separation, consistent shoulder-to-shoulder passing, and
//     cooperative yield detection for stationary teammates blocking a lane
//   - Spawn traffic decay and multi-angle pincer spawn bonuses
//   - Per-frame reachability/path query budgeting with round-robin fairness
//
// Depends only on the C++ standard library so tools/tests/native/HordeSwarmTest.cpp
// verifies the exact math and invariants the game module executes.
//----------------------------------------------------------------
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace horde {

static constexpr float SWARM_PI				= 3.14159265358979323846f;
static constexpr float SWARM_TWO_PI			= 6.28318530717958647692f;
static constexpr int   MELEE_RING_SLOTS		= 8;
static constexpr int   RANGED_SECTORS		= 12;
static constexpr int   SPAWN_SECTORS		= 8;

// Tactical crowd role of a Horde monster.
enum swarmRole_t {
	SWARM_ROLE_MELEE = 0,	// closes in to surround and strike
	SWARM_ROLE_RANGED,		// fans out into crossfire firing lanes
	SWARM_ROLE_HEAVY,		// tough bruiser carrying greater crowd weight
	SWARM_ROLE_BOSS,		// boss leading a wave
	SWARM_ROLE_COUNT
};

inline swarmRole_t ClassifySwarmRole( bool isBoss, bool isHeavy, bool hasRangedTactic, bool isMeleeFlag ) {
	if ( isBoss ) {
		return SWARM_ROLE_BOSS;
	}
	if ( isHeavy ) {
		return SWARM_ROLE_HEAVY;
	}
	if ( hasRangedTactic && !isMeleeFlag ) {
		return SWARM_ROLE_RANGED;
	}
	return SWARM_ROLE_MELEE;
}

inline bool RoleUsesMeleeRing( swarmRole_t role, bool hasRangedTactic ) {
	return role == SWARM_ROLE_MELEE || !hasRangedTactic;
}

inline float RoleLoadWeight( swarmRole_t role ) {
	switch ( role ) {
		case SWARM_ROLE_BOSS:	return 2.4f;
		case SWARM_ROLE_HEAVY:	return 1.6f;
		default:				return 1.0f;
	}
}

/*
================
swarmSettings_t

Tuning knobs in AAS travel-time units (~1/3 of a world unit) and world units.
================
*/
struct swarmSettings_t {
	// Target scoring weights (AAS travel-time units; lower score wins)
	float	meleeCrowdCost			= 140.0f;	// per melee load unit on a fighter
	float	meleeRingSoftCap		= 4.0f;		// melee load above which overflow penalty ramps
	float	meleeOverflowCost		= 240.0f;	// extra per melee load unit past soft cap
	float	rangedCrowdCost			= 95.0f;	// per ranged load unit on a fighter
	float	crossRoleCrowdCost		= 45.0f;	// secondary load weight from the other role
	float	keepBonus				= 100.0f;	// hysteresis for current target
	float	threatBonus				= 260.0f;	// fighter who directly hurt this monster
	float	packThreatBonus			= 85.0f;	// fighter who recently hurt a nearby ally/heavy/boss
	float	finishThreshold			= 0.50f;	// health fraction below which finish bonus applies
	float	finishBonusMax			= 175.0f;	// max bonus at 0% health
	float	isolatedBonus			= 65.0f;	// fighter far from living teammates
	float	blockedFirePenalty		= 160.0f;	// ranged shot on this fighter is currently ally-blocked

	// Melee surround ring
	float	meleeRingRadius			= 68.0f;	// nominal inner ring radius from fighter center
	float	meleeOuterRadius		= 152.0f;	// wide flank wrap radius when inner ring is full
	float	flankArcMinDist			= 160.0f;	// start curving onto flank arc beyond this distance
	float	flankArcMaxDist			= 620.0f;	// stop curving and use direct AAS beyond this
	float	slotOccupiedCost		= 220.0f;	// cost per existing monster in a ring slot
	float	slotFlankRearBonus		= 28.0f;	// slight preference for flanking/rear angles
	float	slotKeepBonus			= 45.0f;	// hysteresis for keeping an uncrowded slot

	// Ranged crossfire attack-spot scoring (higher score wins)
	float	spotClearFireBonus		= 320.0f;	// unobstructed firing lane past allies
	float	spotBlockedFirePenalty	= 320.0f;	// ally stands directly on the firing ray
	float	spotSameSectorPenalty	= 75.0f;	// per ranged ally already in this 30-deg sector
	float	spotAdjSectorPenalty	= 25.0f;	// per ranged ally in immediate neighbor sector
	float	spotMeleeLanePenalty	= 40.0f;	// per melee monster in this sector (stay off charge lane)
	float	spotAllyMinSpacing		= 96.0f;	// preferred minimum distance to nearest ranged ally
	float	spotAllyCrowdedPenalty	= 120.0f;	// penalty when hugging another ranged ally
	float	spotTravelPenaltyScale	= 0.28f;	// prefer nearby local crossfire angles over cross-map treks
	float	spotRangeErrorScale		= 0.10f;	// preference for class-appropriate standoff range

	// Local crowd separation & passing
	float	separationPadding		= 22.0f;	// personal-space buffer beyond combined hull radii
	float	corridorLookahead		= 136.0f;	// forward distance to scan for blocking teammates
	float	maxSteerOffset			= 76.0f;	// maximum lateral seek offset for separation/passing

	// Spawn traffic & multi-angle pincer diversity
	float	spawnTrafficAdd			= 1.25f;	// added to a spot each time a monster spawns there
	float	spawnTrafficMax			= 4.5f;		// cap on recent-spawn traffic
	float	spawnTrafficDecay		= 0.20f;	// decay per second (~6 s per spawn)
	float	spawnTrafficWeight		= 0.38f;	// score deduction per traffic point
	float	spawnPincerBonus		= 0.16f;	// bonus for under-represented approach bearing
};

/*
================
Angle & sector helpers
================
*/
inline float WrapAnglePi( float angle ) {
	while ( angle > SWARM_PI ) {
		angle -= SWARM_TWO_PI;
	}
	while ( angle < -SWARM_PI ) {
		angle += SWARM_TWO_PI;
	}
	return angle;
}

inline int AngleToSector( float dx, float dy, int numSectors ) {
	if ( numSectors <= 1 || ( dx == 0.0f && dy == 0.0f ) ) {
		return 0;
	}
	float angle = std::atan2( dy, dx );
	if ( angle < 0.0f ) {
		angle += SWARM_TWO_PI;
	}
	int sector = int( ( angle / SWARM_TWO_PI ) * float( numSectors ) + 0.5f ) % numSectors;
	if ( sector < 0 ) {
		sector += numSectors;
	}
	return sector;
}

inline float SectorCenterAngle( int sector, int numSectors ) {
	if ( numSectors <= 0 ) {
		return 0.0f;
	}
	const int s = ( ( sector % numSectors ) + numSectors ) % numSectors;
	return WrapAnglePi( float( s ) * ( SWARM_TWO_PI / float( numSectors ) ) );
}

/*
================
ScoreTarget

Scores a candidate living fighter for one Horde monster.
Lower cost is better; returns a negative value when bonuses exceed travel cost,
or +1e9f when the fighter is neither shootable nor reachable.
================
*/
struct targetCandidate_t {
	bool		canShoot			= false;	// ranged fighter with LOS & range
	bool		fireLaneClear		= true;		// false when a friendly monster blocks the shot
	float		distance			= 0.0f;		// 3D Euclidean distance
	int			routeTime			= 0;		// AAS / linked travel time (<= 0 unreachable)
	float		healthFrac			= 1.0f;		// [0, 1] fighter health ratio
	bool		isolated			= false;	// far from other living fighters
	float		meleeLoad			= 0.0f;		// weighted melee hunters on this fighter (excl. self)
	float		rangedLoad			= 0.0f;		// weighted ranged hunters on this fighter (excl. self)
	bool		isCurrent			= false;
	bool		isDirectAttacker	= false;
	bool		isPackThreat		= false;
	swarmRole_t	role				= SWARM_ROLE_MELEE;
	bool		usesMeleeRing		= true;
};

static constexpr float TARGET_UNREACHABLE_COST = 1.0e9f;

inline float ScoreTarget( const swarmSettings_t &s, const targetCandidate_t &c ) {
	float baseCost;
	if ( c.canShoot ) {
		baseCost = c.distance / 6.0f;
		if ( !c.fireLaneClear ) {
			// If our shot is blocked by allies, weigh either repositioning or
			// choosing another fighter with a clean firing lane.
			baseCost += s.blockedFirePenalty;
		}
	} else if ( c.routeTime > 0 ) {
		baseCost = float( c.routeTime );
	} else {
		return TARGET_UNREACHABLE_COST;
	}

	const float mLoad = (std::max)( 0.0f, c.meleeLoad );
	const float rLoad = (std::max)( 0.0f, c.rangedLoad );

	float crowdCost = 0.0f;
	if ( c.usesMeleeRing ) {
		crowdCost += mLoad * s.meleeCrowdCost;
		if ( mLoad > s.meleeRingSoftCap ) {
			crowdCost += ( mLoad - s.meleeRingSoftCap ) * s.meleeOverflowCost;
		}
		crowdCost += rLoad * s.crossRoleCrowdCost;
	} else {
		crowdCost += rLoad * s.rangedCrowdCost;
		crowdCost += mLoad * s.crossRoleCrowdCost;
	}

	float cost = baseCost + crowdCost;

	// Finishability: press wounded fighters harder (clamped so one wounded
	// fighter still sheds excess hunters once swarmed).
	const float clampedHp = (std::min)( 1.0f, (std::max)( 0.0f, c.healthFrac ) );
	if ( s.finishThreshold > 0.0f && clampedHp < s.finishThreshold ) {
		const float woundRatio = ( s.finishThreshold - clampedHp ) / s.finishThreshold;
		cost -= woundRatio * s.finishBonusMax;
	}

	if ( c.isolated ) {
		cost -= s.isolatedBonus;
	}
	if ( c.isCurrent ) {
		cost -= s.keepBonus;
	}
	if ( c.isDirectAttacker ) {
		cost -= s.threatBonus;
	} else if ( c.isPackThreat ) {
		cost -= s.packThreatBonus;
	}

	return cost;
}

/*
================
SelectMeleeRingSlot

Assigns a radial surround slot [0..MELEE_RING_SLOTS-1] around a fighter.
Prefers:
  1. Valid, unoccupied slots (minimal slotCounts[slot])
  2. Closest angular bearing to the monster's current approach (non-crossing!)
  3. Slight preference for flanking/rear slots relative to the fighter's view
  4. Continuity with currentSlot when uncrowded
Sets overflowOut = true when no valid empty slot was free (ring is saturated).
Returns -1 when validMask == 0.
================
*/
inline int SelectMeleeRingSlot( const swarmSettings_t &s,
	uint32_t validMask,
	const int slotCounts[ MELEE_RING_SLOTS ],
	float monsterBearingFromFighter,
	float fighterViewYawRad,
	int currentSlot,
	int monsterId,
	int flankSign,
	bool &overflowOut ) {

	overflowOut = false;
	if ( validMask == 0u ) {
		overflowOut = true;
		return -1;
	}

	const float viewX = std::cos( fighterViewYawRad );
	const float viewY = std::sin( fighterViewYawRad );
	const float biasAngle = WrapAnglePi( monsterBearingFromFighter + float( flankSign >= 0 ? 1 : -1 ) * 0.25f );

	int bestSlot = -1;
	float bestScore = 1.0e9f;
	for ( int slot = 0; slot < MELEE_RING_SLOTS; slot++ ) {
		if ( ( validMask & ( 1u << slot ) ) == 0u ) {
			continue;
		}
		const float slotAngle = SectorCenterAngle( slot, MELEE_RING_SLOTS );
		const float angDiff = std::fabs( WrapAnglePi( slotAngle - biasAngle ) );
		const int occ = (std::max)( 0, slotCounts[ slot ] );

		// Angular cost ~[0..100], occupancy cost dominates so empty slots fill first.
		float score = ( angDiff / SWARM_PI ) * 100.0f + float( occ ) * s.slotOccupiedCost;

		// Prefer flanking/rear slots so monsters encircle instead of filing into
		// the fighter's front crosshair.
		const float frontDot = std::cos( slotAngle ) * viewX + std::sin( slotAngle ) * viewY;
		if ( frontDot < 0.25f ) {
			score -= s.slotFlankRearBonus * ( ( 0.25f - frontDot ) / 1.25f );
		}

		// Keep current slot when it is still clear.
		if ( slot == currentSlot && occ == 0 ) {
			score -= s.slotKeepBonus;
		}

		// Tiny deterministic tie-breaker so simultaneous arrivals split cleanly.
		const int tie = ( ( monsterId * 13 + slot * 7 ) & 7 );
		score += float( tie ) * 0.1f;

		if ( score < bestScore ) {
			bestScore = score;
			bestSlot = slot;
		}
	}

	if ( bestSlot < 0 || slotCounts[ bestSlot ] > 0 ) {
		overflowOut = true;
	}
	return bestSlot;
}

/*
================
ComputeFlankApproach2D

Given a fighter at (fx, fy), monster at (mx, my), its assigned ring slot angle
and radius, computes the 2D target point:
  - When overflow is true: stages at an outer flank orbit so overflow melee
    monsters circle wide instead of ramming the inner ring's backs.
  - When far (flankArcMinDist..flankArcMaxDist) and the monster's current
    bearing differs significantly from its assigned slot angle: swings onto an
    intermediate flanking arc waypoint so the pack splits left & right early.
  - Otherwise: targets the inner ring slot directly.
Returns true when an intermediate flank/outer waypoint is active (false when
targeting the inner ring slot directly).
================
*/
inline bool ComputeFlankApproach2D( const swarmSettings_t &s,
	float fx, float fy,
	float mx, float my,
	float slotAngle,
	float ringRadius,
	bool overflow,
	float &outX, float &outY ) {

	const float dx = mx - fx;
	const float dy = my - fy;
	const float dist = std::sqrt( dx * dx + dy * dy );

	if ( overflow ) {
		const float r = (std::max)( ringRadius + 80.0f, s.meleeOuterRadius );
		outX = fx + std::cos( slotAngle ) * r;
		outY = fy + std::sin( slotAngle ) * r;
		return true;
	}

	if ( dist > s.flankArcMinDist && dist < s.flankArcMaxDist ) {
		const float curBearing = std::atan2( dy, dx );
		const float delta = WrapAnglePi( slotAngle - curBearing );
		if ( std::fabs( delta ) > 0.45f ) {
			// Swing halfway toward our assigned flank bearing while closing distance.
			const float midAngle = WrapAnglePi( curBearing + delta * 0.55f );
			const float midRadius = (std::max)( ringRadius + 36.0f, (std::min)( dist * 0.70f, ringRadius + 180.0f ) );
			outX = fx + std::cos( midAngle ) * midRadius;
			outY = fy + std::sin( midAngle ) * midRadius;
			return true;
		}
	}

	outX = fx + std::cos( slotAngle ) * ringRadius;
	outY = fy + std::sin( slotAngle ) * ringRadius;
	return false;
}

/*
================
ScoreAttackSpot

Scores a candidate ranged attack position (cx, cy) against a fighter at (fx, fy).
Higher score is better. Strongly prefers:
  - Unobstructed line of fire past friendly monsters
  - Angular sectors with fewer ranged allies (crossfire semicircle)
  - Staying off sectors carrying melee rush traffic
  - Spacing away from the nearest stationary ranged ally
  - Reasonable travel cost and class-appropriate standoff range
================
*/
struct attackSpotInput_t {
	float		candidateX			= 0.0f;
	float		candidateY			= 0.0f;
	float		fighterX			= 0.0f;
	float		fighterY			= 0.0f;
	float		selfX				= 0.0f;
	float		selfY				= 0.0f;
	float		minRange			= 0.0f;
	float		maxRange			= 1000.0f;
	float		preferredRange		= 450.0f;
	bool		fireLaneClear		= true;
	float		nearestRangedDist	= 1000.0f;
	const int *	rangedSectorCounts	= nullptr;	// [RANGED_SECTORS], excluding self
	const int *	meleeSectorCounts	= nullptr;	// [RANGED_SECTORS]
};

inline float ScoreAttackSpot( const swarmSettings_t &s, const attackSpotInput_t &in ) {
	const float dx = in.candidateX - in.fighterX;
	const float dy = in.candidateY - in.fighterY;
	const float range = std::sqrt( dx * dx + dy * dy );

	const float tx = in.candidateX - in.selfX;
	const float ty = in.candidateY - in.selfY;
	const float travel = std::sqrt( tx * tx + ty * ty );

	float score = in.fireLaneClear ? s.spotClearFireBonus : -s.spotBlockedFirePenalty;

	const int sector = AngleToSector( dx, dy, RANGED_SECTORS );
	const int prevSector = ( sector + RANGED_SECTORS - 1 ) % RANGED_SECTORS;
	const int nextSector = ( sector + 1 ) % RANGED_SECTORS;

	if ( in.rangedSectorCounts != nullptr ) {
		score -= float( (std::max)( 0, in.rangedSectorCounts[ sector ] ) ) * s.spotSameSectorPenalty;
		score -= float( (std::max)( 0, in.rangedSectorCounts[ prevSector ] + in.rangedSectorCounts[ nextSector ] ) ) * s.spotAdjSectorPenalty;
	}
	if ( in.meleeSectorCounts != nullptr ) {
		score -= float( (std::max)( 0, in.meleeSectorCounts[ sector ] ) ) * s.spotMeleeLanePenalty;
	}

	if ( in.nearestRangedDist < s.spotAllyMinSpacing && s.spotAllyMinSpacing > 1.0f ) {
		const float crowd = ( s.spotAllyMinSpacing - in.nearestRangedDist ) / s.spotAllyMinSpacing;
		score -= crowd * s.spotAllyCrowdedPenalty;
	}

	const float clampedPref = (std::min)( (std::max)( in.minRange + 32.0f, in.preferredRange ), (std::max)( in.minRange + 32.0f, in.maxRange * 0.88f ) );
	score -= std::fabs( range - clampedPref ) * s.spotRangeErrorScale;
	score -= travel * s.spotTravelPenaltyScale;

	return score;
}

/*
================
ComputeCrowdSteer2D

Lightweight local crowd separation and consistent shoulder-to-shoulder passing
around nearby teammates. Does not freeze the monster; returns a bounded 2D
steering offset to blend onto seekPos, and reports whether a stationary teammate
directly plugs the lane ahead (so the coordinator can request a yield sidestep).
================
*/
struct crowdNeighbor_t {
	float	x			= 0.0f;
	float	y			= 0.0f;
	float	radius		= 24.0f;
	float	vx			= 0.0f;
	float	vy			= 0.0f;
	bool	moving		= false;
	int		entityNum	= -1;
};

struct crowdSteerResult_t {
	float	offsetX				= 0.0f;
	float	offsetY				= 0.0f;
	bool	hasSteer			= false;
	bool	laneBlocked			= false;
	int		blockingNeighborIdx	= -1;		// index into neighbors[] for yield request
};

inline crowdSteerResult_t ComputeCrowdSteer2D( const swarmSettings_t &s,
	float selfX, float selfY, float selfRadius,
	float goalX, float goalY,
	int selfEntityNum, int flankSign,
	const crowdNeighbor_t *neighbors, int numNeighbors ) {

	crowdSteerResult_t out;
	if ( neighbors == nullptr || numNeighbors <= 0 ) {
		return out;
	}

	float dirX = goalX - selfX;
	float dirY = goalY - selfY;
	const float goalDist = std::sqrt( dirX * dirX + dirY * dirY );
	if ( goalDist < 4.0f ) {
		return out;
	}
	dirX /= goalDist;
	dirY /= goalDist;
	// Left-hand perpendicular to movement direction
	const float leftX = -dirY;
	const float leftY =  dirX;

	float steerX = 0.0f;
	float steerY = 0.0f;
	float closestBlockDist = 1.0e9f;

	for ( int i = 0; i < numNeighbors; i++ ) {
		const crowdNeighbor_t &n = neighbors[ i ];
		const float relX = n.x - selfX;
		const float relY = n.y - selfY;
		const float dist = std::sqrt( relX * relX + relY * relY );
		const float combined = selfRadius + n.radius;
		const float personal = combined + s.separationPadding;

		if ( dist < 0.5f ) {
			// Overlapping centers: deterministic lateral separation.
			const float sign = ( ( selfEntityNum < n.entityNum ) ^ ( flankSign < 0 ) ) ? 1.0f : -1.0f;
			steerX += leftX * sign * personal;
			steerY += leftY * sign * personal;
			continue;
		}

		const float toNX = relX / dist;
		const float toNY = relY / dist;
		const float fwd = toNX * dirX + toNY * dirY;
		const float lat = relX * leftX + relY * leftY;
		const float nSpeed = std::sqrt( n.vx * n.vx + n.vy * n.vy );
		const bool sameDirMoving = n.moving && nSpeed > 45.0f && ( ( n.vx * dirX + n.vy * dirY ) / nSpeed ) > 0.50f;
		const bool headOn = n.moving && nSpeed > 30.0f && ( ( n.vx * dirX + n.vy * dirY ) / nSpeed ) < -0.35f;

		// 1. Personal-space radial repulsion when crowding close.
		if ( dist < personal ) {
			const float push = ( personal - dist ) / personal;
			// Bias push laterally so trailing monsters fan out beside each other
			// instead of braking backward in a conga line. Use the pass-right rule
			// on head-on encounters so Sections 1 and 2 reinforce rather than cancel.
			float sideSign;
			if ( headOn ) {
				sideSign = -1.0f;
			} else if ( std::fabs( lat ) > 4.0f ) {
				sideSign = ( lat > 0.0f ) ? -1.0f : 1.0f;
			} else {
				sideSign = ( ( ( selfEntityNum + n.entityNum ) & 1 ) ? 1.0f : -1.0f ) * float( flankSign >= 0 ? 1 : -1 );
			}
			steerX += ( -toNX * 0.35f + leftX * sideSign * 0.85f ) * push * ( personal * 0.9f );
			steerY += ( -toNY * 0.35f + leftY * sideSign * 0.85f ) * push * ( personal * 0.9f );
		}

		// 2. Forward lane sidestepping for obstacles directly ahead (radius-scaled lookahead).
		const float lookahead = (std::max)( s.corridorLookahead, combined + 64.0f );
		if ( fwd > 0.45f && dist < (std::min)( lookahead, goalDist + 16.0f ) && std::fabs( lat ) < combined + 16.0f ) {
			if ( !sameDirMoving ) {
				float sideSign;
				if ( headOn ) {
					// Consistent pass-right rule prevents head-on left/right dance.
					sideSign = -1.0f;
				} else if ( std::fabs( lat ) > 8.0f ) {
					// Go around whichever side is already clearer.
					sideSign = ( lat > 0.0f ) ? -1.0f : 1.0f;
				} else {
					sideSign = ( flankSign >= 0 ) ? 1.0f : -1.0f;
				}
				const float urgency = 1.0f - ( dist / lookahead );
				const float sidestep = ( combined + 18.0f ) * ( 0.45f + 0.75f * urgency );
				steerX += leftX * sideSign * sidestep;
				steerY += leftY * sideSign * sidestep;

				// Stationary or slow teammate directly plugging the forward cone.
				if ( ( !n.moving || nSpeed < 30.0f ) && fwd > 0.65f && dist < combined + 56.0f && dist < closestBlockDist ) {
					closestBlockDist = dist;
					out.laneBlocked = true;
					out.blockingNeighborIdx = i;
				}
			}
		}
	}

	// Never let separation steer push the monster backward relative to its goal
	// unless it is literally overlapping; clamp forward component >= -0.25 * mag.
	const float steerMag = std::sqrt( steerX * steerX + steerY * steerY );
	if ( steerMag > 2.0f ) {
		const float fwdComp = steerX * dirX + steerY * dirY;
		if ( fwdComp < 0.0f ) {
			steerX -= dirX * fwdComp * 0.75f;
			steerY -= dirY * fwdComp * 0.75f;
		}
		const float finalMag = std::sqrt( steerX * steerX + steerY * steerY );
		if ( finalMag > 2.0f ) {
			const float clamped = (std::min)( finalMag, s.maxSteerOffset );
			const float scale = clamped / finalMag;
			out.offsetX = steerX * scale;
			out.offsetY = steerY * scale;
			out.hasSteer = true;
		}
	}

	return out;
}

/*
================
Spawn traffic & pincer diversity
================
*/
inline float DecaySpawnTraffic( const swarmSettings_t &s, float traffic, float elapsedSec ) {
	if ( elapsedSec <= 0.0f ) {
		return (std::max)( 0.0f, traffic );
	}
	return (std::max)( 0.0f, traffic - s.spawnTrafficDecay * elapsedSec );
}

inline float BumpSpawnTraffic( const swarmSettings_t &s, float currentTraffic ) {
	return (std::min)( s.spawnTrafficMax, (std::max)( 0.0f, currentTraffic ) + s.spawnTrafficAdd );
}

inline float SpawnSwarmAdjustment( const swarmSettings_t &s, float traffic, int sectorCount, int totalActive ) {
	float delta = -(std::max)( 0.0f, traffic ) * s.spawnTrafficWeight;
	if ( totalActive > 0 && sectorCount >= 0 ) {
		// Reward sectors carrying less than their even share of approaching monsters.
		const float share = float( sectorCount ) / float( totalActive );
		const float evenShare = 1.0f / float( SPAWN_SECTORS );
		if ( share < evenShare ) {
			delta += s.spawnPincerBonus * ( ( evenShare - share ) / evenShare );
		}
	}
	return delta;
}

/*
================
queryBudget_t

Caps per-frame reachability/path queries during crowd coordination so large
waves with many fighters stay smooth without frame-time spikes.
================
*/
struct queryBudget_t {
	int		limit	= 24;
	int		used	= 0;

	void	Reset( int maxQueries ) {
		limit = (std::max)( 1, maxQueries );
		used = 0;
	}
	bool	CanSpend( int cost = 1 ) const {
		return used + (std::max)( 1, cost ) <= limit;
	}
	bool	Spend( int cost = 1 ) {
		const int c = (std::max)( 1, cost );
		if ( used + c > limit ) {
			used = limit;
			return false;
		}
		used += c;
		return true;
	}
	void	Consume( int cost = 1 ) {
		const int c = (std::max)( 1, cost );
		used = (std::min)( limit, used + c );
	}
	bool	Exhausted( void ) const {
		return used >= limit;
	}
};

} // namespace horde
