// Copyright (C) 2026 DarkMatter Productions. Quake 4 SDK EULA.
// MP-26: asset-free contract for Horde's wave director (src/game/mp/HordeDirector.h).
// Budgets, taper, scaling, unlocks, featured spawns, themes, champions, the boss
// schedule, the alive cap and Awakening gating, all with fixed seeds.
#include "src/game/mp/HordeDirector.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

using namespace horde;

static bool IsAwakeningType(int type) { return (monsterTypes[type].flags & MF_AWAKENING) != 0; }

// Runs a whole wave the way the server does: pick, spend, repeat until nothing
// is affordable. Returns how many regular spawns were made.
static int DrainWave(const settings_t &s, wavePlan_t &plan, random_t &rng, int *firstPicks, int firstPickCount, int *leftover = nullptr) {
	int spawns = 0;
	for (int guard = 0; guard < 4096; guard++) {
		const int pick = PickMonster(s, plan, rng);
		if (pick < 0) {
			// the server forfeits what nothing affordable can spend
			if (leftover) *leftover = plan.budget;
			ForfeitBudget(plan);
			break;
		}
		CHECK(pick >= 0 && pick < NUM_MONSTER_TYPES);
		CHECK(monsterTypes[pick].cost <= plan.budget);
		bool inRoster = false;
		for (int i = 0; i < plan.rosterCount; i++) inRoster |= plan.roster[i] == pick;
		CHECK(inRoster);
		if (spawns < firstPickCount) firstPicks[spawns] = pick;
		SpendSpawn(plan, pick);
		spawns++;
	}
	return spawns;
}

int main() {
	const settings_t s;

	// ---- budget: calm opening (waves 1-4), steady linear climb to peak, 60% step past peak ----
	CHECK(BaseWaveBudget(s, 1) == 6);			// (6 + 5) * 0.55 = 6.05
	CHECK(BaseWaveBudget(s, 2) == 11);			// (6 + 10) * 0.70 = 11.2
	CHECK(BaseWaveBudget(s, 3) == 18);			// (6 + 15) * 0.84 = 17.64
	CHECK(BaseWaveBudget(s, 4) == 24);			// (6 + 20) * 0.94 = 24.44
	CHECK(BaseWaveBudget(s, 5) == 31);			// (6 + 25) * 1.00 = 31
	CHECK(BaseWaveBudget(s, 12) == 66);
	CHECK(BaseWaveBudget(s, 13) == 69);			// 66 + 5 * 0.6 = 69
	CHECK(BaseWaveBudget(s, 22) == 96);			// 66 + 10 * 3
	CHECK(BaseWaveBudget(s, 0) == BaseWaveBudget(s, 1));
	for (int w = 2; w < 200; w++) CHECK(BaseWaveBudget(s, w) >= BaseWaveBudget(s, w - 1));
	// opening waves step up steadily and the late step is smaller than the mid step
	CHECK(BaseWaveBudget(s, 1) < BaseWaveBudget(s, 2) && BaseWaveBudget(s, 2) < BaseWaveBudget(s, 3));
	CHECK(BaseWaveBudget(s, 13) - BaseWaveBudget(s, 12) < BaseWaveBudget(s, 12) - BaseWaveBudget(s, 11));

	// ---- fighter scaling: +40% each, capped at eight fighters ----
	CHECK(PlayerMultiplier(s, 0) == 1.0f);
	CHECK(PlayerMultiplier(s, 1) == 1.0f);
	CHECK(std::abs(PlayerMultiplier(s, 4) - 2.2f) < 1e-5f);
	CHECK(PlayerMultiplier(s, 8) == PlayerMultiplier(s, 32));
	CHECK(WaveBudget(s, 12, 4, 1.0f) == 145);	// 66 * 2.2 = 145.2
	CHECK(WaveBudget(s, 1, 1, 1.0f) == 6);

	// ---- map scaling: reference diagonal is neutral, clamped to [0.5, 2] ----
	CHECK(MapMultiplier(s, 3000.0f) == 1.0f);
	CHECK(MapMultiplier(s, 0.0f) == 1.0f);
	CHECK(std::abs(MapMultiplier(s, 6000.0f) - 1.5f) < 1e-5f);
	CHECK(MapMultiplier(s, 1.0e9f) == 2.0f);
	CHECK(MapMultiplier(s, 1.0f) >= 0.5f);

	// ---- alive cap: ramps calmly from earlyAliveMin to maxAlive, then +1/wave to lateAliveCap ----
	CHECK(AliveCap(s, 1) == 6);
	CHECK(AliveCap(s, 2) == 8);
	CHECK(AliveCap(s, 5) == 14);
	CHECK(AliveCap(s, 10) == 24);
	CHECK(AliveCap(s, 12) == 24);
	CHECK(AliveCap(s, 13) == 25);
	CHECK(AliveCap(s, 500) == 32);
	for (int w = 2; w < 60; w++) CHECK(AliveCap(s, w) >= AliveCap(s, w - 1));

	// ---- boss schedule: 6, 12, 18 ... ----
	CHECK(!IsBossWave(s, 1) && !IsBossWave(s, 5) && IsBossWave(s, 6) && !IsBossWave(s, 7));
	CHECK(IsBossWave(s, 12) && IsBossWave(s, 18) && !IsBossWave(s, 13));
	{
		settings_t off = s; off.bossWaves = false;
		CHECK(!IsBossWave(off, 6));
	}

	// ---- pacing: calm opening waves tightening wave-to-wave, with a rest after every burst ----
	CHECK(WaveBurstCount(s, 1) == 2 && WaveBurstCount(s, 2) == 3 && WaveBurstCount(s, 4) == 4);
	CHECK(WaveBurstCount(s, 7) == 5 && WaveBurstCount(s, 10) == 6);
	CHECK(WaveFirstSpawnDelay(s, 1) > WaveFirstSpawnDelay(s, 2));
	CHECK(WaveFirstSpawnDelay(s, 2) > WaveFirstSpawnDelay(s, 3));
	CHECK(WaveFirstSpawnDelay(s, 3) > WaveFirstSpawnDelay(s, 5));
	for (int w = 2; w <= 15; w++) CHECK(WavePacingScale(w) <= WavePacingScale(w - 1));
	{
		random_t rng(1234);
		for (int i = 1; i < 200; i++) {
			const int d = SpawnInterval(s, rng, i);
			if (i % s.burstCount == 0) CHECK(d >= s.spawnIntervalMin + s.burstRest && d <= s.spawnIntervalMax + s.burstRest);
			else CHECK(d >= s.spawnIntervalMin && d <= s.spawnIntervalMax);
		}
		random_t rEarly(99), rMid(99), rLate(99);
		int sumW1 = 0, sumW7 = 0, sumW12 = 0;
		for (int i = 1; i <= 20; i++) {
			sumW1 += SpawnInterval(s, rEarly, i, 1.0f, 1);
			sumW7 += SpawnInterval(s, rMid, i, 1.0f, 7);
			sumW12 += SpawnInterval(s, rLate, i, 1.0f, 12);
		}
		CHECK(sumW1 > sumW7 && sumW7 > sumW12);
	}

	// ---- determinism: one seed, one run ----
	{
		availability_t avail; avail.All(false);
		random_t a(77), b(77);
		championState_t ca, cb;
		RollChampionAllowance(s, a, ca);
		RollChampionAllowance(s, b, cb);
		CHECK(ca.remaining == cb.remaining);
		for (int w = 1; w <= 30; w++) {
			wavePlan_t pa = PlanWave(s, avail, w, 3, 1.0f, a, ca, THEME_NONE, -1);
			wavePlan_t pb = PlanWave(s, avail, w, 3, 1.0f, b, cb, THEME_NONE, -1);
			CHECK(pa.budget == pb.budget && pa.boss == pb.boss && pa.theme == pb.theme && pa.champion == pb.champion);
			CHECK(pa.rosterCount == pb.rosterCount && std::memcmp(pa.roster, pb.roster, sizeof(pa.roster)) == 0);
			int fa[8] = {}, fb[8] = {};
			CHECK(DrainWave(s, pa, a, fa, 8) == DrainWave(s, pb, b, fb, 8));
			CHECK(std::memcmp(fa, fb, sizeof(fa)) == 0);
		}
		CHECK(a.State() == b.State());
	}

	// ---- full runs over many seeds: every rule holds on every wave ----
	for (int awakening = 0; awakening < 2; awakening++) {
		availability_t avail; avail.All(awakening != 0);
		for (uint32_t seed = 1; seed <= 300; seed++) {
			random_t rng(seed);
			championState_t champs;
			RollChampionAllowance(s, rng, champs);
			CHECK(champs.remaining >= 0 && champs.remaining <= s.championMaxPerRun);
			const int allowance = champs.remaining;
			int lastTheme = THEME_NONE, lastBoss = -1, championsBeforePeak = 0;
			for (int w = 1; w <= 40; w++) {
				const int fighters = 1 + int(seed % 6);
				wavePlan_t plan = PlanWave(s, avail, w, fighters, 1.0f, rng, champs, lastTheme, lastBoss);
				CHECK(plan.wave == w);
				CHECK(plan.budget >= 1);
				CHECK(plan.rosterCount >= 1);
				CHECK(plan.aliveCap == AliveCap(s, w));
				// unlocks, Awakening gating and themes on every roster entry
				for (int i = 0; i < plan.rosterCount; i++) {
					const monsterType_t &t = monsterTypes[plan.roster[i]];
					CHECK(TypeUnlocked(t, w));
					if (!awakening) CHECK(!IsAwakeningType(plan.roster[i]));
					if (plan.theme != THEME_NONE) CHECK((t.flags & themeInfo[plan.theme].requiredFlags) != 0);
				}
				// themes: never twice running, never on a boss wave, never early
				if (plan.theme != THEME_NONE) {
					CHECK(plan.theme != lastTheme);
					CHECK(plan.boss < 0);
					CHECK(w >= s.themeMinWave && w >= themeInfo[plan.theme].minWave);
				}
				// bosses only on boss waves, from unlocked, permitted profiles
				if (plan.boss >= 0) {
					CHECK(IsBossWave(s, w));
					CHECK(bossProfiles[plan.boss].unlockWave <= w);
					if (!awakening) CHECK(!(bossProfiles[plan.boss].flags & MF_AWAKENING));
					CHECK(!plan.champion);
				} else {
					CHECK(!IsBossWave(s, w));	// every boss wave finds a boss with the full table
				}
				// a champion never before its minimum wave
				if (plan.champion) {
					CHECK(w >= s.championMinWave);
					if (w <= s.contentPeakWave) championsBeforePeak++;
				}
				// featured types open the wave
				int first[8] = {};
				const int owed = plan.featuredLeft;
				int leftover = -1;
				const int spawns = DrainWave(s, plan, rng, first, 8, &leftover);
				CHECK(spawns >= 1);
				for (int i = 0; i < owed && i < spawns && i < 8; i++) {
					CHECK(monsterTypes[first[i]].unlockWave == w);
				}
				// an unthemed wave spends down to less than its cheapest type (which
				// is always kept); once the 1-point chaff retires that can leave a point
				if (plan.theme == THEME_NONE) {
					const int cheapest = CheapestAvailable(avail, w, 0);
					CHECK(cheapest >= 0 && leftover >= 0 && leftover < monsterTypes[cheapest].cost);
				}
				CHECK(plan.budget == 0);
				SpendBoss(plan);
				CHECK(WaveCleared(plan, false, 0));
				CHECK(!WaveCleared(plan, true, 0) && !WaveCleared(plan, false, 1));
				if (plan.theme != THEME_NONE) lastTheme = plan.theme; else lastTheme = THEME_NONE;
				if (plan.boss >= 0) lastBoss = plan.boss;
			}
			// the pre-peak allowance is spent, never exceeded
			CHECK(championsBeforePeak <= allowance);
		}
	}

	// ---- boss selection: newest tier, no immediate repeat, forced id, Awakening gate ----
	{
		availability_t stock; stock.All(false);
		availability_t awk; awk.All(true);
		random_t rng(5);
		for (int i = 0; i < 200; i++) {
			const int b6 = SelectBoss(stock, 6, -1, rng);
			CHECK(b6 >= 0 && bossProfiles[b6].unlockWave == 6);
			const int b12 = SelectBoss(stock, 12, -1, rng);
			CHECK(b12 >= 0 && bossProfiles[b12].unlockWave >= 9);
			const int again = SelectBoss(stock, 12, b12, rng);
			CHECK(again >= 0);
			const int b18a = SelectBoss(awk, 18, -1, rng);
			CHECK(b18a >= 0 && bossProfiles[b18a].unlockWave >= 15);
		}
		CHECK(std::strcmp(bossProfiles[SelectBoss(stock, 6, -1, rng, "hovertank")].id, "hovertank") == 0);
		CHECK(SelectBoss(stock, 12, -1, rng, "valkaryne") >= 0);	// not available: falls back
		CHECK(std::strcmp(bossProfiles[SelectBoss(awk, 12, -1, rng, "valkaryne")].id, "valkaryne") == 0);
		CHECK(SelectBoss(stock, 5, -1, rng) == -1);
		availability_t none;
		CHECK(SelectBoss(none, 18, -1, rng) == -1);
		// the only profile left is repeated rather than leaving the wave bossless
		availability_t one; one.boss[0] = true;
		CHECK(SelectBoss(one, 6, 0, rng) == 0);
	}

	// ---- a map with no hull for a type never fields it ----
	{
		availability_t avail; avail.All(true);
		for (int i = 0; i < NUM_MONSTER_TYPES; i++) if (monsterTypes[i].aasSize != AAS_SIZE_32) avail.monster[i] = false;
		random_t rng(9);
		championState_t champs;
		for (int w = 1; w <= 20; w++) {
			wavePlan_t plan = PlanWave(s, avail, w, 2, 1.0f, rng, champs, THEME_NONE, -1);
			for (int i = 0; i < plan.rosterCount; i++) CHECK(monsterTypes[plan.roster[i]].aasSize == AAS_SIZE_32);
			int first[8];
			DrainWave(s, plan, rng, first, 8);
		}
	}

	// ---- champion and boss strength ----
	CHECK(ChampionHealth(s, 80, 3) == 330);			// floor 300 + 3*10 beats 80*3
	CHECK(ChampionHealth(s, 80, 50) == 600);		// the floor stops growing at its cap
	CHECK(BossHealth(s, 0, 550, 1, 40) == 3300);	// waves add at most +50%
	CHECK(ChampionHealth(s, 550, 7) == 1650);		// 550*3 beats 440
	CHECK(ChampionDamageMult(s, 80) == s.championDamageMult);
	CHECK(ChampionDamageMult(s, 1200) == 1.0f);		// natural health 4x the floor: no bonus
	CHECK(ChampionSpeedMult(s, 300) == s.championSpeedMult);
	CHECK(ChampionSpeedMult(s, 750) > 1.0f && ChampionSpeedMult(s, 750) < s.championSpeedMult);
	CHECK(BossHealth(s, 0, 550, 1, 6) == 2200);		// gladiator: 550 * 4
	CHECK(BossHealth(s, 0, 550, 3, 6) == 3300);		// + 25% per extra fighter
	CHECK(BossHealth(s, -1, 550, 3, 6) == 550);

	// ---- table hygiene ----
	CHECK(NUM_MONSTER_TYPES <= MAX_MONSTER_TYPES);
	for (int i = 0; i < NUM_MONSTER_TYPES; i++) {
		CHECK(monsterTypes[i].cost >= 1 && monsterTypes[i].unlockWave >= 1 && monsterTypes[i].weight > 0.0f);
		CHECK(monsterTypes[i].aasSize >= 0 && monsterTypes[i].aasSize < AAS_SIZE_COUNT);
		for (int j = i + 1; j < NUM_MONSTER_TYPES; j++) CHECK(std::strcmp(monsterTypes[i].classname, monsterTypes[j].classname) != 0);
	}
	for (int i = 0; i < NUM_BOSS_PROFILES; i++) {
		CHECK(bossProfiles[i].unlockWave >= s.bossMinWave && bossProfiles[i].healthMult > 0.0f);
		CHECK(std::strncmp(bossProfiles[i].nameString, "#str_", 5) == 0);
		for (int j = i + 1; j < NUM_BOSS_PROFILES; j++) CHECK(std::strcmp(bossProfiles[i].id, bossProfiles[j].id) != 0);
	}
	// wave one can always be filled from stock Quake 4 alone
	{
		availability_t stock; stock.All(false);
		CHECK(CheapestAvailable(stock, 1, 0) >= 0);
	}

	// ---- adaptive pacing: coasting speeds up, struggling eases off, bounded ----
	CHECK(std::abs(ComputeAdaptiveSpawnMult(0.55f, 0.20f, 0.90f) - 1.0f) < 1e-5f);
	CHECK(ComputeAdaptiveSpawnMult(1.0f, 0.0f, 2.5f) > 1.30f);
	CHECK(ComputeAdaptiveSpawnMult(1.0f, 0.0f, 2.5f) <= 1.35f + 1e-5f);
	CHECK(ComputeAdaptiveSpawnMult(0.10f, 0.95f, 0.20f) < 0.75f);
	CHECK(std::abs(ComputeAdaptiveSpawnMult(0.0f, 1.0f, 0.0f) - 0.65f) < 1e-5f);
	CHECK(ComputeAdaptiveSpawnMult(0.10f, 0.95f, 0.20f) >= 0.65f - 1e-5f);
	CHECK(ComputeAdaptiveBudgetMult(1.35f) <= 1.08f + 1e-5f && ComputeAdaptiveBudgetMult(1.35f) > 1.0f);
	CHECK(ComputeAdaptiveBudgetMult(0.65f) >= 0.92f - 1e-5f && ComputeAdaptiveBudgetMult(0.65f) < 1.0f);
	CHECK(std::abs(ComputeAdaptiveBudgetMult(1.0f) - 1.0f) < 1e-5f);
	CHECK(AdaptiveAliveCap(24, 1.35f) == 24);		// coasting never raises alive cap above base
	CHECK(AdaptiveAliveCap(24, 0.75f) == 18);		// struggling lowers concurrent pressure
	CHECK(AdaptiveAliveCap(1, 0.65f) == 1);
	{
		random_t r1(42), r2(42);
		const int fast = SpawnInterval(s, r1, 1, 1.35f);
		const int slow = SpawnInterval(s, r2, 1, 0.65f);
		CHECK(fast < slow && fast >= 100);
	}

	// ---- boss damage scaling and repeat-window history ----
	CHECK(BossDamageMult(s, 0, 6) > 1.1f && BossDamageMult(s, 0, 6) < 1.2f);
	CHECK(BossDamageMult(s, 0, 60) > BossDamageMult(s, 0, 6));
	CHECK(std::abs(BossDamageMult(s, 0, 60) - s.bossDamageMult * (1.0f + s.bossDamageWaveCap)) < 1e-4f);
	{
		availability_t awk; awk.All(true);
		random_t rng(99);
		const int recent[2] = { 2, 4 };	// guardian (12) and valkaryne (12)
		// tier window 3 at wave 12 has only {2,4}; with repeat window 2 it relaxes oldest-first and picks 4
		const int pick = SelectBossWithHistory(awk, 12, recent, 2, 2, 3, 6, 6, rng);
		CHECK(pick == 4);
	}

	// ---- opt-in wildcard waves: off by default, bounded and clean when enabled ----
	{
		availability_t avail; avail.All(false);
		settings_t ws = s;
		ws.wildcardChance = 1.0f;
		random_t rng(321);
		championState_t champs;
		RollChampionAllowance(ws, rng, champs);
		int seenMask = 0;
		for (int w = 1; w <= 40; w++) {
			wavePlan_t plan = PlanWave(ws, avail, w, 2, 1.0f, rng, champs, THEME_NONE, -1);
			if (plan.boss >= 0 || w < 3) {
				CHECK(plan.wildcard == WILDCARD_NONE);
			} else {
				CHECK(plan.wildcard > WILDCARD_NONE && plan.wildcard < WILDCARD_COUNT);
				CHECK(plan.theme == THEME_NONE);
				CHECK(!plan.champion);
				CHECK(plan.featuredLeft == 0);
				seenMask |= (1 << plan.wildcard);
				if (plan.wildcard == WILDCARD_CLONE_ARMY) {
					CHECK(plan.cloneType >= 0 && plan.rosterCount == 1 && plan.roster[0] == plan.cloneType);
				}
				int first[4] = {};
				CHECK(DrainWave(ws, plan, rng, first, 4) >= 1);
			}
		}
		for (int i = WILDCARD_NONE + 1; i < WILDCARD_COUNT; i++) {
			CHECK((seenMask & (1 << i)) != 0);
			CHECK(std::strncmp(wildcardInfo[i].banner, "#str_", 5) == 0);
		}
		// Single source of truth: WildcardInfo() bounds safety and exact modifiers.
		CHECK(std::strcmp(WildcardInfo(-1).id, "none") == 0);
		CHECK(std::strcmp(WildcardInfo(WILDCARD_NONE).id, "none") == 0);
		CHECK(std::strcmp(WildcardInfo(WILDCARD_COUNT).id, "none") == 0);
		CHECK(std::strcmp(WildcardInfo(999).id, "none") == 0);
		CHECK(std::abs(WildcardInfo(WILDCARD_NONE).nonGauntletMult - 1.0f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_GLASS_CANNON).healthMult - 0.45f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_GLASS_CANNON).damageMult - 1.75f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_LOW_GRAVITY).gravityScale - 0.55f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_PINBALL_NIGHT).gravityScale - 0.65f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_PINBALL_NIGHT).knockbackMult - 3.00f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_PINBALL_NIGHT).damageMult - 0.85f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_GAUNTLET_STORM).gauntletMult - 4.00f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_GAUNTLET_STORM).nonGauntletMult - 0.65f) < 1e-5f);
		CHECK(std::abs(WildcardInfo(WILDCARD_GET_OVER_HERE).damageMult - 0.85f) < 1e-5f);
		CHECK(WildcardInfo(WILDCARD_GET_OVER_HERE).pullOnHit);
		CHECK(!WildcardInfo(WILDCARD_PINBALL_NIGHT).pullOnHit);
	}

	// ---- strategy targeting model: dominance invariant, reachability gate, hysteresis & unreach memory ----
	for (int st = 0; st < STRAT_COUNT; st++) {
		const strategyWeights_t w = StrategyWeights(static_cast<strategy_t>(st));
		const float total = w.prox + w.free + w.threat + w.vuln + w.isolation;
		const float hi = (std::max)({ w.prox, w.free, w.threat, w.vuln, w.isolation });
		CHECK(total > 0.0f && hi / total <= 0.351f);
	}
	CHECK(StrategyForType(0, -1) == STRAT_SWARM);		// strogg marine
	CHECK(StrategyForType(8, -1) == STRAT_HUNTER);		// berserker
	CHECK(StrategyForType(7, -1) == STRAT_ARTILLERY);	// railgun tactical
	CHECK(StrategyForType(11, -1) == STRAT_BRUISER);	// gladiator
	CHECK(StrategyForType(-1, 0) == STRAT_BRUISER);		// boss
	CHECK(ProximityUtility(0.0f, 768.0f) == 1.0f);
	CHECK(std::abs(ProximityUtility(768.0f, 768.0f) - 0.5f) < 1e-5f);
	CHECK(LoadUtility(0, 3.0f) == 1.0f && LoadUtility(3, 3.0f) == 0.0f);
	CHECK(ComparableTargetLoad(2, true, true) == 2 && ComparableTargetLoad(2, false, true) == 3);
	CHECK(IsolationUtility(0.0f, 0) == 1.0f);			// solo fighter is maximally isolated
	CHECK(IsolationUtility(512.0f, 1, 1024.0f) == 0.5f);
	CHECK(VulnerabilityUtility(1.0f, 1.0f, 1.0f, 1.0f, 1.0f, true) < 0.30f);
	{
		const strategyWeights_t w = ApplySizeToWeights(StrategyWeights(STRAT_BRUISER), HullBulkForAas(AAS_SIZE_96));
		const float sharp = GateSharpen(w.gateBias, HullBulkForAas(AAS_SIZE_96), false);
		const targetTerms_t great = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
		const targetTerms_t modest = { 0.5f, 0.5f, 0.4f, 0.3f, 0.3f };
		const float blockedScore = ComputeGatedTargetScore(great, w, 0.10f, sharp);
		const float reachableScore = ComputeGatedTargetScore(modest, w, 1.0f, sharp);
		CHECK(reachableScore > blockedScore);
		CHECK(!ShouldSwitchTarget(0.53f, 0.50f, 0.05f, 1.0f, 1.0f));
		CHECK(ShouldSwitchTarget(0.56f, 0.50f, 0.05f, 1.0f, 1.0f));
		CHECK(ShouldSwitchTarget(0.51f, 0.50f, 0.08f, 0.15f, 0.90f));
		uint32_t mask = 0;
		UnreachMaskSet(mask, 2);
		UnreachMaskSet(mask, 5);
		CHECK(UnreachMaskTest(mask, 2) && UnreachMaskTest(mask, 5) && !UnreachMaskTest(mask, 3));
		UnreachMaskClear(mask, 2);
		CHECK(!UnreachMaskTest(mask, 2) && UnreachMaskTest(mask, 5));
		CHECK(std::abs(UnreachFactor(true, 0, 12000, 0.12f) - 0.12f) < 1e-5f);
		CHECK(UnreachFactor(true, 6000, 12000, 0.12f) > 0.5f);
		CHECK(UnreachFactor(true, 12000, 12000, 0.12f) == 1.0f);
	}

	// ---- kill-streak momentum & profiled loot tables ----
	CHECK(PerformanceTier(0, 5, 3) == 0 && PerformanceTier(4, 5, 3) == 0);
	CHECK(PerformanceTier(5, 5, 3) == 1 && PerformanceTier(15, 5, 3) == 3 && PerformanceTier(50, 5, 3) == 3);
	CHECK(std::abs(EffectiveDropChance(0.30f, 0.08f, 2) - 0.46f) < 1e-5f);
	CHECK(MomentumScoreBonus(3, 1) == 3);
	CHECK(UpgradeDrop(DROP_HEALTH_SMALL) == DROP_HEALTH_LARGE);
	CHECK(UpgradeDrop(DROP_HEALTH_LARGE) == DROP_HEALTH_MEGA);
	CHECK(UpgradeDrop(DROP_ARMOR_SHARD) == DROP_ARMOR_SMALL);
	CHECK(UpgradeDrop(DROP_ARMOR_SMALL) == DROP_ARMOR_LARGE);
	for (int i = 0; i < NUM_MONSTER_TYPES; i++) {
		CHECK(monsterDropProfiles[i].items[0] != DROP_NONE);
		CHECK(DropClassname(monsterDropProfiles[i].items[0]) != nullptr);
	}
	{
		random_t rng(777);
		int powerups = 0;
		for (int i = 0; i < 200; i++) {
			const dropItem_t bd = PickBossDrop(rng, 0.35f);
			CHECK(bd != DROP_NONE && DropClassname(bd) != nullptr);
			if (bd >= DROP_POWERUP_QUAD && bd <= DROP_POWERUP_INVIS) powerups++;
		}
		CHECK(powerups > 30 && powerups < 120);
		const dropItem_t cd = PickChampionDrop(3, rng, 1.0f, 0.08f, 0.20f);
		CHECK(cd != DROP_NONE && DropClassname(cd) != nullptr);
		// Map-weapon ammo filtering: with only shotgun on map (+ default MG), never drop railgun or DMG ammo
		const uint32_t sgOnly = DropAmmoBit(DROP_AMMO_SHOTGUN);
		CHECK(DropAllowedForAmmoMask(DROP_AMMO_MACHINEGUN, sgOnly));
		CHECK(DropAllowedForAmmoMask(DROP_AMMO_SHOTGUN, sgOnly));
		CHECK(DropAllowedForAmmoMask(DROP_HEALTH_LARGE, sgOnly));
		CHECK(!DropAllowedForAmmoMask(DROP_AMMO_DMG, sgOnly));
		CHECK(!DropAllowedForAmmoMask(DROP_AMMO_RAILGUN, sgOnly));
		// Upgrade never turns a valid ammo drop into an unavailable map ammo type
		CHECK(UpgradeDrop(DROP_AMMO_SHOTGUN, sgOnly) == DROP_AMMO_SHOTGUN);
		for (int i = 0; i < 200; i++) {
			const dropItem_t rd = PickRegularDrop(s, 7, 10, 3, rng, 1.0f, 0.85f, 0.0f, 1.0f, sgOnly);
			CHECK(rd != DROP_NONE && DropAllowedForAmmoMask(rd, sgOnly));
			const dropItem_t chd = PickChampionDrop(3, rng, 1.0f, 0.0f, 1.0f, sgOnly);
			CHECK(chd != DROP_NONE && DropAllowedForAmmoMask(chd, sgOnly));
		}
		// Fixed-loadout (allowedAmmoMask == 0u) excludes all ammo including machinegun;
		// Vampiric (allowHealth == false) excludes all health drops and falls back to armor.
		CHECK(DropIsHealth(DROP_HEALTH_SHARD) && DropIsHealth(DROP_HEALTH_MEGA));
		CHECK(!DropIsHealth(DROP_ARMOR_SMALL) && !DropIsHealth(DROP_AMMO_MACHINEGUN));
		CHECK(!DropAllowedForAmmoMask(DROP_AMMO_MACHINEGUN, 0u, true));
		CHECK(!DropAllowedForAmmoMask(DROP_AMMO_SHOTGUN, 0u, true));
		CHECK(DropAllowedForAmmoMask(DROP_HEALTH_SMALL, 0u, true));
		CHECK(DropAllowedForAmmoMask(DROP_ARMOR_SMALL, 0u, true));
		CHECK(!DropAllowedForAmmoMask(DROP_HEALTH_SMALL, ~0u, false));
		CHECK(!DropAllowedForAmmoMask(DROP_HEALTH_MEGA, ~0u, false));
		CHECK(DropAllowedForAmmoMask(DROP_ARMOR_LARGE, 0u, false));
		CHECK(UpgradeDrop(DROP_HEALTH_SMALL, ~0u, false) == DROP_HEALTH_SMALL);
		CHECK(UpgradeDrop(DROP_ARMOR_SHARD, 0u, false) == DROP_ARMOR_SMALL);
		for (int i = 0; i < 200; i++) {
			// Fixed loadout only: no ammo drops anywhere.
			const dropItem_t genFixed = PickWaveGenericDrop(s, 10, rng, 0u, true);
			CHECK(genFixed != DROP_NONE && DropAmmoBit(genFixed) == 0u);
			const dropItem_t regFixed = PickRegularDrop(s, 1, 10, 3, rng, 1.0f, 0.85f, 0.0f, 1.0f, 0u, true);
			CHECK(regFixed != DROP_NONE && DropAmmoBit(regFixed) == 0u);
			// Vampiric only: no health drops anywhere.
			const dropItem_t genVamp = PickWaveGenericDrop(s, 10, rng, ~0u, false);
			CHECK(genVamp != DROP_NONE && !DropIsHealth(genVamp));
			const dropItem_t regVamp = PickRegularDrop(s, 1, 10, 3, rng, 1.0f, 0.85f, 0.0f, 1.0f, ~0u, false);
			CHECK(regVamp != DROP_NONE && !DropIsHealth(regVamp));
			const dropItem_t champVamp = PickChampionDrop(3, rng, 1.0f, 0.0f, 1.0f, ~0u, false);
			CHECK(champVamp != DROP_NONE && !DropIsHealth(champVamp));
			const dropItem_t bossVamp = PickBossDrop(rng, 0.0f, ~0u, false);
			CHECK(bossVamp != DROP_NONE && !DropIsHealth(bossVamp));
			// Fixed loadout + Vampiric: neither ammo nor health drops.
			const dropItem_t regBoth = PickRegularDrop(s, 0, 10, 3, rng, 1.0f, 0.85f, 0.0f, 1.0f, 0u, false);
			CHECK(regBoth != DROP_NONE && DropAmmoBit(regBoth) == 0u && !DropIsHealth(regBoth));
			const dropItem_t champBoth = PickChampionDrop(3, rng, 1.0f, 0.0f, 1.0f, 0u, false);
			CHECK(champBoth != DROP_NONE && DropAmmoBit(champBoth) == 0u && !DropIsHealth(champBoth));
			const dropItem_t bossBoth = PickBossDrop(rng, 0.0f, 0u, false);
			CHECK(bossBoth != DROP_NONE && DropAmmoBit(bossBoth) == 0u && !DropIsHealth(bossBoth));
		}
	}

	// ---- rallying challenge curve, boss extra life, boss regen, gauntlet shards, placement relief ----
	CHECK(EffectiveRallyKills(0, 5, 4, 0) == 0);
	CHECK(EffectiveRallyKills(12, 1, 2, 0) == 12);
	CHECK(EffectiveRallyKills(12, 1, 4, 0) == 16);		// +2 per extra fighter past 2
	CHECK(EffectiveRallyKills(12, 9, 4, 0) == 18);		// +2 wave tier bonus by wave 9
	CHECK(EffectiveRallyKills(12, 9, 4, 1) == 27);		// +50% escalation on 2nd rally in same wave
	CHECK(EffectiveRallyKills(12, 9, 4, 2) == 36);		// +100% escalation on 3rd rally in same wave
	CHECK(RallyKillCredit(false) == 1 && RallyKillCredit(true) == 2);
	CHECK(!RallyReady(11, 12, 0, 1) && RallyReady(12, 12, 0, 1) && !RallyReady(12, 12, 1, 1));
	CHECK(!BossDamageEarnsLife(0, 0));
	CHECK(!BossDamageEarnsLife(1000, 500));				// strictly greater than 50% required
	CHECK(BossDamageEarnsLife(1000, 501));
	CHECK(BossRegenRate(0.0f, 0.00025f, 0.0008f, 0.0065f, 12, 6, 1) == 0.0f);
	CHECK(BossRegenRate(0.0020f, 0.00025f, 0.0008f, 0.0065f, 12, 6, 1) >
		  BossRegenRate(0.0020f, 0.00025f, 0.0008f, 0.0065f, 6, 6, 1));
	CHECK(BossRegenRate(0.0020f, 0.00025f, 0.0008f, 0.0065f, 50, 6, 3) <= 0.0065f + 1e-6f);
	CHECK(GauntletShardCount(1) == 2 && GauntletShardCount(4) == 2);
	CHECK(GauntletShardCount(6) == 3 && GauntletShardCount(8) == 4 && GauntletShardCount(20) == 6);
	CHECK(BossHoldsSpawnSlot(0) && BossHoldsSpawnSlot(5999) && !BossHoldsSpawnSlot(6000));
	CHECK(!BossPlacementAbandoned(30000, 0) && !BossPlacementAbandoned(10000, 10) && BossPlacementAbandoned(30000, 8));
	CHECK(SpawnReliefForStall(5000, 20) == SPAWN_RELIEF_NONE);
	CHECK(SpawnReliefForStall(15000, 4) == SPAWN_RELIEF_NONE);
	CHECK(SpawnReliefForStall(15000, 8) == SPAWN_RELIEF_RELAXED);
	CHECK(SpawnReliefForStall(60000, 30) == SPAWN_RELIEF_EXHAUSTED);

	// ---- map-load boss arena sizing & eligibility ----
	{
		// Gladiator (0, aas48 ground), Hovertank (1, aas96 fly), Guardian (2, aas48 fly), Makron (3, aas96 fly)
		const bossArenaReq_t &gladReq = BossArenaRequirements(0);
		const bossArenaReq_t &tankReq = BossArenaRequirements(1);
		const bossArenaReq_t &guardReq = BossArenaRequirements(2);
		const bossArenaReq_t &makronReq = BossArenaRequirements(3);

		// Larger/flying bosses demand stricter horizontal and vertical movement space than Gladiator.
		CHECK(makronReq.minOpenWidth > gladReq.minOpenWidth);
		CHECK(makronReq.minFloorArea > gladReq.minFloorArea);
		CHECK(makronReq.minClearanceZ > gladReq.minClearanceZ);
		CHECK(guardReq.minClearanceZ > gladReq.minClearanceZ);
		CHECK(tankReq.usesFlight && guardReq.usesFlight && makronReq.usesFlight && !gladReq.usesFlight);

		// Empty / no navigable area fails with NO_FIT.
		bossArenaMetrics_t empty;
		CHECK(EvaluateBossArena(gladReq, empty) == BOSS_ARENA_NO_FIT);
		CHECK(BossArenaScore(gladReq, empty) == 0.0f);

		// A tiny pocket where a boss statically fits but cannot move around fails area check.
		bossArenaMetrics_t pocket;
		pocket.navigableAreas = 4;
		pocket.floorArea = 12000.0f;
		pocket.openWidth = 100.0f;
		pocket.majorSpan = 160.0f;
		pocket.minorSpan = 100.0f;
		pocket.clearanceZ = 220.0f;
		pocket.spawnReachFrac = 1.0f;
		CHECK(EvaluateBossArena(gladReq, pocket) == BOSS_ARENA_TOO_SMALL_AREA);

		// A long narrow hallway has huge area and majorSpan, but fails openWidth!
		bossArenaMetrics_t hallway;
		hallway.navigableAreas = 20;
		hallway.floorArea = 120000.0f;
		hallway.openWidth = 96.0f;
		hallway.majorSpan = 1200.0f;
		hallway.minorSpan = 110.0f;
		hallway.clearanceZ = 240.0f;
		hallway.spawnReachFrac = 0.8f;
		CHECK(EvaluateBossArena(gladReq, hallway) == BOSS_ARENA_TOO_NARROW);
		CHECK(EvaluateBossArena(makronReq, hallway) == BOSS_ARENA_TOO_NARROW);

		// Low ceiling room lets ground Gladiator fight, but excludes flying Guardian/Hovertank/Makron.
		bossArenaMetrics_t lowCeilRoom;
		lowCeilRoom.navigableAreas = 32;
		lowCeilRoom.floorArea = 110000.0f;
		lowCeilRoom.openWidth = 260.0f;
		lowCeilRoom.majorSpan = 500.0f;
		lowCeilRoom.minorSpan = 300.0f;
		lowCeilRoom.clearanceZ = 120.0f;
		lowCeilRoom.spawnReachFrac = 0.75f;
		CHECK(EvaluateBossArena(gladReq, lowCeilRoom) == BOSS_ARENA_OK);
		CHECK(EvaluateBossArena(tankReq, lowCeilRoom) == BOSS_ARENA_LOW_CEILING);
		CHECK(EvaluateBossArena(guardReq, lowCeilRoom) == BOSS_ARENA_LOW_CEILING);
		CHECK(EvaluateBossArena(makronReq, lowCeilRoom) == BOSS_ARENA_LOW_CEILING);

		// Huge isolated room cut off from the rest of the map fails isolation check.
		bossArenaMetrics_t isolatedRoom = lowCeilRoom;
		isolatedRoom.clearanceZ = 300.0f;
		isolatedRoom.spawnReachFrac = 0.15f;
		CHECK(EvaluateBossArena(gladReq, isolatedRoom) == BOSS_ARENA_ISOLATED);
		CHECK(EvaluateBossArena(makronReq, isolatedRoom) == BOSS_ARENA_ISOLATED);

		// Genuine large open courtyard with high ceiling and strong spawn reach qualifies all bosses.
		bossArenaMetrics_t openArena = isolatedRoom;
		openArena.spawnReachFrac = 0.75f;
		for (int bi = 0; bi < NUM_BOSS_PROFILES; bi++) {
			CHECK(EvaluateBossArena(BossArenaRequirements(bi), openArena) == BOSS_ARENA_OK);
			CHECK(BossArenaScore(BossArenaRequirements(bi), openArena) >= 1.0f);
		}
	}

	std::printf("horde director contract: ok\n");
	return 0;
}
