// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
// MP-26: asset-free contract for Horde's swarm and crowd coordination
// (src/game/mp/HordeSwarm.h): role-weighted target spreading, finishability,
// melee surround rings and flank arcs, ranged crossfire scoring, local
// separation and cooperative passing, spawn traffic/pincer spread, and
// per-frame query budgeting.
#include "src/game/mp/HordeSwarm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

using namespace horde;

int main() {
	const swarmSettings_t s;

	// ---- role classification and crowd weights ----
	CHECK(ClassifySwarmRole(true, false, true, false) == SWARM_ROLE_BOSS);
	CHECK(ClassifySwarmRole(false, true, true, false) == SWARM_ROLE_HEAVY);
	CHECK(ClassifySwarmRole(false, false, true, false) == SWARM_ROLE_RANGED);
	CHECK(ClassifySwarmRole(false, false, false, true) == SWARM_ROLE_MELEE);
	CHECK(ClassifySwarmRole(false, false, true, true) == SWARM_ROLE_MELEE);
	CHECK(RoleLoadWeight(SWARM_ROLE_BOSS) > RoleLoadWeight(SWARM_ROLE_HEAVY));
	CHECK(RoleLoadWeight(SWARM_ROLE_HEAVY) > RoleLoadWeight(SWARM_ROLE_MELEE));
	CHECK(RoleUsesMeleeRing(SWARM_ROLE_MELEE, false));
	CHECK(!RoleUsesMeleeRing(SWARM_ROLE_RANGED, true));

	// ---- target scoring: unreachable, role-weighted load, overflow, finishability, LOF ----
	{
		targetCandidate_t dead;
		dead.canShoot = false;
		dead.routeTime = 0;
		CHECK(ScoreTarget(s, dead) >= TARGET_UNREACHABLE_COST);

		// Melee ring saturation pushes overflow melee hunters onto a second fighter.
		targetCandidate_t fighterA;
		fighterA.routeTime = 120;
		fighterA.meleeLoad = 6.0f;	// past meleeRingSoftCap (4)
		fighterA.usesMeleeRing = true;

		targetCandidate_t fighterB;
		fighterB.routeTime = 500;
		fighterB.meleeLoad = 1.0f;
		fighterB.usesMeleeRing = true;
		CHECK(ScoreTarget(s, fighterB) < ScoreTarget(s, fighterA));

		// A ranged shooter with clear sight on A pays far less penalty for A's melee pack
		// than another melee monster does.
		targetCandidate_t rangedA = fighterA;
		rangedA.usesMeleeRing = false;
		rangedA.canShoot = true;
		rangedA.fireLaneClear = true;
		rangedA.distance = 480.0f;
		rangedA.rangedLoad = 0.0f;
		CHECK(ScoreTarget(s, rangedA) < ScoreTarget(s, fighterA));

		// Ally-blocked firing lane pushes a ranged monster toward a fighter with a clean shot.
		targetCandidate_t blockedA = rangedA;
		blockedA.fireLaneClear = false;
		targetCandidate_t clearB = rangedA;
		clearB.distance = 900.0f;
		clearB.fireLaneClear = true;
		clearB.meleeLoad = 0.0f;
		CHECK(ScoreTarget(s, clearB) < ScoreTarget(s, blockedA));

		// Finishability: wounded fighter beats full-health fighter at equal distance/load.
		targetCandidate_t fullHp;
		fullHp.routeTime = 200;
		fullHp.healthFrac = 1.0f;
		targetCandidate_t lowHp = fullHp;
		lowHp.healthFrac = 0.15f;
		CHECK(ScoreTarget(s, lowHp) < ScoreTarget(s, fullHp));

		// Direct threat outweighs pack threat, which outweighs neutral.
		targetCandidate_t neutral = fullHp;
		targetCandidate_t packThreat = fullHp;
		packThreat.isPackThreat = true;
		targetCandidate_t directThreat = fullHp;
		directThreat.isDirectAttacker = true;
		CHECK(ScoreTarget(s, directThreat) < ScoreTarget(s, packThreat));
		CHECK(ScoreTarget(s, packThreat) < ScoreTarget(s, neutral));

		// Isolation and target hysteresis both reduce score.
		targetCandidate_t isolated = fullHp;
		isolated.isolated = true;
		CHECK(ScoreTarget(s, isolated) < ScoreTarget(s, fullHp));
		targetCandidate_t current = fullHp;
		current.isCurrent = true;
		CHECK(ScoreTarget(s, current) < ScoreTarget(s, fullHp));
	}

	// ---- melee surround ring: 8 monsters claim 8 unique slots, 9th overflows ----
	{
		int counts[MELEE_RING_SLOTS] = {};
		uint32_t seenMask = 0u;
		const uint32_t allValid = (1u << MELEE_RING_SLOTS) - 1u;
		for (int i = 0; i < MELEE_RING_SLOTS; i++) {
			bool overflow = false;
			const float bearing = SectorCenterAngle(i, MELEE_RING_SLOTS);
			const int slot = SelectMeleeRingSlot(s, allValid, counts, bearing, 0.0f, -1, 100 + i, 1, overflow);
			CHECK(slot >= 0 && slot < MELEE_RING_SLOTS);
			CHECK(!overflow);
			CHECK((seenMask & (1u << slot)) == 0u);
			seenMask |= (1u << slot);
			counts[slot]++;
		}
		CHECK(seenMask == allValid);

		// 9th monster must report overflow.
		bool overflow9 = false;
		const int slot9 = SelectMeleeRingSlot(s, allValid, counts, 0.0f, 0.0f, -1, 200, 1, overflow9);
		CHECK(slot9 >= 0 && slot9 < MELEE_RING_SLOTS);
		CHECK(overflow9);

		// Wall-restricted fighter: only 3 valid slots -> first 3 fit, 4th overflows.
		int wallCounts[MELEE_RING_SLOTS] = {};
		const uint32_t wallMask = 0x7u;
		for (int i = 0; i < 3; i++) {
			bool ov = false;
			const int slot = SelectMeleeRingSlot(s, wallMask, wallCounts, 0.5f, 0.0f, -1, 300 + i, 1, ov);
			CHECK(slot >= 0 && slot < 3);
			CHECK(!ov);
			wallCounts[slot]++;
		}
		bool ov4 = false;
		const int slot4 = SelectMeleeRingSlot(s, wallMask, wallCounts, 0.5f, 0.0f, -1, 304, 1, ov4);
		CHECK(slot4 >= 0 && slot4 < 3 && ov4);

		// Zero valid slots -> -1 and overflow.
		bool ov0 = false;
		CHECK(SelectMeleeRingSlot(s, 0u, wallCounts, 0.0f, 0.0f, -1, 305, 1, ov0) == -1 && ov0);

		// Non-crossing: monsters on opposite sides (+X vs -X) claim slots on their own halves.
		int emptyCounts[MELEE_RING_SLOTS] = {};
		bool ovEast = false, ovWest = false;
		const int eastSlot = SelectMeleeRingSlot(s, allValid, emptyCounts, 0.0f, SWARM_PI * 0.5f, -1, 10, 1, ovEast);
		const int westSlot = SelectMeleeRingSlot(s, allValid, emptyCounts, SWARM_PI, SWARM_PI * 0.5f, -1, 11, 1, ovWest);
		CHECK(std::cos(SectorCenterAngle(eastSlot, MELEE_RING_SLOTS)) > 0.0f);
		CHECK(std::cos(SectorCenterAngle(westSlot, MELEE_RING_SLOTS)) < 0.0f);

		// Stickiness: holding an empty slot preserves it.
		bool ovKeep = false;
		const int kept = SelectMeleeRingSlot(s, allValid, emptyCounts, 0.1f, 0.0f, 1, 42, 1, ovKeep);
		CHECK(kept == 1 && !ovKeep);
	}

	// ---- flanking approach arc & overflow staging ----
	{
		float wx = 0.0f, wy = 0.0f;
		// Medium distance with 90-degree slot mismatch -> curves onto flank arc.
		const bool arcing = ComputeFlankApproach2D(s, 0.0f, 0.0f, 360.0f, 0.0f, SWARM_PI * 0.5f, 68.0f, false, wx, wy);
		CHECK(arcing);
		CHECK(wy > 50.0f);
		const float rArc = std::sqrt(wx * wx + wy * wy);
		CHECK(rArc > 68.0f && rArc < 360.0f);

		// Close range -> collapses directly onto inner ring slot.
		const bool closeArc = ComputeFlankApproach2D(s, 0.0f, 0.0f, 110.0f, 0.0f, SWARM_PI * 0.5f, 68.0f, false, wx, wy);
		CHECK(!closeArc);
		CHECK(std::fabs(wx) < 1.0f && std::fabs(wy - 68.0f) < 1.0f);

		// Overflow -> orbits at outer staging radius.
		const bool overArc = ComputeFlankApproach2D(s, 0.0f, 0.0f, 150.0f, 0.0f, 0.0f, 68.0f, true, wx, wy);
		CHECK(overArc);
		CHECK(wx >= s.meleeOuterRadius - 1.0f);
	}

	// ---- ranged crossfire attack-spot scoring ----
	{
		int rangedCounts[RANGED_SECTORS] = {};
		int meleeCounts[RANGED_SECTORS] = {};
		rangedCounts[0] = 3;	// east sector crowded with 3 ranged allies
		meleeCounts[0] = 4;		// east sector also carries melee rush traffic

		attackSpotInput_t crowdedEast;
		crowdedEast.candidateX = 450.0f;
		crowdedEast.candidateY = 0.0f;
		crowdedEast.selfX = 420.0f;
		crowdedEast.selfY = 0.0f;
		crowdedEast.fireLaneClear = true;
		crowdedEast.nearestRangedDist = 40.0f;
		crowdedEast.rangedSectorCounts = rangedCounts;
		crowdedEast.meleeSectorCounts = meleeCounts;

		attackSpotInput_t openNorth = crowdedEast;
		openNorth.candidateX = 0.0f;
		openNorth.candidateY = 450.0f;
		openNorth.nearestRangedDist = 320.0f;

		attackSpotInput_t blockedNorth = openNorth;
		blockedNorth.fireLaneClear = false;

		CHECK(ScoreAttackSpot(s, openNorth) > ScoreAttackSpot(s, crowdedEast));
		CHECK(ScoreAttackSpot(s, openNorth) > ScoreAttackSpot(s, blockedNorth));
		CHECK(ScoreAttackSpot(s, crowdedEast) > ScoreAttackSpot(s, blockedNorth));
	}

	// ---- local crowd separation, passing handedness, and yield detection ----
	{
		// Stationary teammate directly ahead plugs the lane and triggers lateral steer + yield.
		crowdNeighbor_t blocker;
		blocker.x = 60.0f;
		blocker.y = 0.0f;
		blocker.radius = 24.0f;
		blocker.moving = false;
		blocker.entityNum = 10;

		const crowdSteerResult_t blocked = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 11, 1, &blocker, 1);
		CHECK(blocked.hasSteer);
		CHECK(blocked.laneBlocked);
		CHECK(blocked.blockingNeighborIdx == 0);
		CHECK(std::fabs(blocked.offsetY) > 15.0f);
		CHECK(std::sqrt(blocked.offsetX * blocked.offsetX + blocked.offsetY * blocked.offsetY) <= s.maxSteerOffset + 0.01f);

		// Head-on encounter: both monsters pass to their own right -> opposite world Y signs!
		crowdNeighbor_t oncomingForA;
		oncomingForA.x = 70.0f;
		oncomingForA.y = 0.0f;
		oncomingForA.radius = 24.0f;
		oncomingForA.vx = -180.0f;
		oncomingForA.vy = 0.0f;
		oncomingForA.moving = true;
		oncomingForA.entityNum = 21;

		crowdNeighbor_t oncomingForB;
		oncomingForB.x = 0.0f;
		oncomingForB.y = 0.0f;
		oncomingForB.radius = 24.0f;
		oncomingForB.vx = 180.0f;
		oncomingForB.vy = 0.0f;
		oncomingForB.moving = true;
		oncomingForB.entityNum = 20;

		const crowdSteerResult_t steerA = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 20, 1, &oncomingForA, 1);
		const crowdSteerResult_t steerB = ComputeCrowdSteer2D(s, 70.0f, 0.0f, 24.0f, -230.0f, 0.0f, 21, 1, &oncomingForB, 1);
		CHECK(steerA.hasSteer && steerB.hasSteer);
		CHECK(steerA.offsetY < -10.0f);	// A heading +X passes right (-Y)
		CHECK(steerB.offsetY > 10.0f);	// B heading -X passes right (+Y)

		// Close head-on inside personal space with opposite flankSign (+1 vs -1):
		// unified pass-right rule must not fight personal-space tangent!
		crowdNeighbor_t closeOncomingForA = oncomingForA;
		closeOncomingForA.x = 55.0f;	// inside personal = 24+24+22 = 70u
		crowdNeighbor_t closeOncomingForB = oncomingForB;
		const crowdSteerResult_t closeA = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 20, +1, &closeOncomingForA, 1);
		const crowdSteerResult_t closeB = ComputeCrowdSteer2D(s, 55.0f, 0.0f, 24.0f, -230.0f, 0.0f, 21, -1, &closeOncomingForB, 1);
		CHECK(closeA.hasSteer && closeB.hasSteer);
		CHECK(closeA.offsetY < -10.0f);	// A still passes right (-Y) even with flankSign=+1
		CHECK(closeB.offsetY > 10.0f);	// B still passes right (+Y) even with flankSign=-1
		// Both sidestep alike: with a flankSign-based side, A's personal-space push
		// would cancel part of its pass-right sidestep.
		CHECK(std::fabs(closeA.offsetY + closeB.offsetY) < 1.0f && closeA.offsetY < -60.0f);

		// Large-hull monsters scale corridor lookahead with combined radius instead of clipping.
		crowdNeighbor_t bigBlocker;
		// Past the 136u default corridorLookahead, inside the 160u hull-scaled lookahead
		// (48+48+64) and the 152u block range (48+48+56).
		bigBlocker.x = 145.0f;
		CHECK(bigBlocker.x > s.corridorLookahead);
		bigBlocker.y = 0.0f;
		bigBlocker.radius = 48.0f;
		bigBlocker.moving = false;
		bigBlocker.entityNum = 40;
		const crowdSteerResult_t bigSteer = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 48.0f, 400.0f, 0.0f, 41, 1, &bigBlocker, 1);
		CHECK(bigSteer.hasSteer && bigSteer.laneBlocked);

		// Same-direction fast teammate ahead at moderate distance does not flag laneBlocked.
		crowdNeighbor_t leaderAhead;
		leaderAhead.x = 85.0f;
		leaderAhead.y = 0.0f;
		leaderAhead.radius = 24.0f;
		leaderAhead.vx = 200.0f;
		leaderAhead.vy = 0.0f;
		leaderAhead.moving = true;
		leaderAhead.entityNum = 30;
		const crowdSteerResult_t follow = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 31, 1, &leaderAhead, 1);
		CHECK(!follow.laneBlocked);

		// Consecutive spawns overlapping at the same origin with alternating flankSign (+1/-1)
		// must steer in opposite lateral directions to separate cleanly.
		crowdNeighbor_t overlapForA;
		overlapForA.x = 0.0f;
		overlapForA.y = 0.0f;
		overlapForA.radius = 24.0f;
		overlapForA.entityNum = 11;
		crowdNeighbor_t overlapForB = overlapForA;
		overlapForB.entityNum = 10;
		const crowdSteerResult_t sepA = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 10, +1, &overlapForA, 1);
		const crowdSteerResult_t sepB = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 11, -1, &overlapForB, 1);
		CHECK(sepA.hasSteer && sepB.hasSteer);
		CHECK(sepA.offsetY * sepB.offsetY < -100.0f);

		// Trailing directly behind a stationary teammate inside personal space: even entityNum sum
		// and |lat| in (4, 8] must reinforce lateral sidestep rather than cancelling between sections.
		crowdNeighbor_t evenBlocker = blocker;
		evenBlocker.x = 50.0f;
		evenBlocker.y = 0.0f;
		evenBlocker.entityNum = 12;
		const crowdSteerResult_t closeEven = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 10, +1, &evenBlocker, 1);
		CHECK(closeEven.hasSteer && closeEven.offsetY > 40.0f);
		crowdNeighbor_t bandBlocker = evenBlocker;
		bandBlocker.y = 6.0f; // |lat| in (4, 8] -> both sections steer -Y away from blocker
		const crowdSteerResult_t closeBand = ComputeCrowdSteer2D(s, 0.0f, 0.0f, 24.0f, 300.0f, 0.0f, 10, +1, &bandBlocker, 1);
		CHECK(closeBand.hasSteer && closeBand.offsetY < -40.0f);
	}

	// ---- spawn traffic decay and multi-angle pincer spread ----
	{
		float traffic = 0.0f;
		for (int i = 0; i < 10; i++) {
			traffic = BumpSpawnTraffic(s, traffic);
		}
		CHECK(std::fabs(traffic - s.spawnTrafficMax) < 1e-4f);
		const float cooled = DecaySpawnTraffic(s, traffic, 5.0f);
		CHECK(cooled < traffic && cooled > 0.0f);
		CHECK(DecaySpawnTraffic(s, traffic, 100.0f) == 0.0f);

		const float emptySectorAdj = SpawnSwarmAdjustment(s, 0.0f, 0, 12);
		const float heavySectorAdj = SpawnSwarmAdjustment(s, 0.0f, 6, 12);
		const float busySpotAdj = SpawnSwarmAdjustment(s, 2.0f, 0, 12);
		CHECK(emptySectorAdj > heavySectorAdj);
		CHECK(emptySectorAdj > busySpotAdj);
	}

	// ---- per-frame query budget ----
	{
		queryBudget_t b;
		b.Reset(5);
		CHECK(b.CanSpend(3) && b.Spend(3));
		CHECK(b.CanSpend(2) && b.Spend(2));
		CHECK(b.Exhausted());
		CHECK(!b.Spend(1));
		b.Reset(4);
		CHECK(!b.Exhausted() && b.Spend(4));

		// Overshooting Spend() saturates remaining budget instead of leaving phantom budget behind.
		b.Reset(5);
		CHECK(b.Spend(3));
		CHECK(!b.Spend(4));
		CHECK(b.Exhausted());
		CHECK(!b.Spend(1));

		// Consume() accounts for real queries performed and saturates cleanly.
		b.Reset(6);
		b.Consume(2);
		CHECK(b.used == 2 && (b.limit - b.used) == 4 && !b.Exhausted());
		b.Consume(10);
		CHECK(b.used == b.limit && b.Exhausted());
	}

	std::printf("horde swarm contract: ok\n");
	return 0;
}
