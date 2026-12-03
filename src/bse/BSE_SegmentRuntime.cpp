// Copyright (C) 2007 Id Software, Inc.
//

#include "../idlib/precompiled.h"
#if defined(_MSC_VER)
#pragma hdrstop
#endif

#include "BSE_Envelope.h"
#include "BSE_Particle.h"
#include "BSE.h"
#include "../renderer/tr_local.h"

namespace {
rvParticle* AllocateParticleArray(int particleType, int count) {
	if (count <= 0) {
		return NULL;
	}

	switch (particleType) {
	case PTYPE_LINE:
		return static_cast<rvParticle*>(new rvLineParticle[count]);
	case PTYPE_ORIENTED:
		return static_cast<rvParticle*>(new rvOrientedParticle[count]);
	case PTYPE_DECAL:
		return static_cast<rvParticle*>(new rvDecalParticle[count]);
	case PTYPE_MODEL:
		return static_cast<rvParticle*>(new rvModelParticle[count]);
	case PTYPE_LIGHT:
		return static_cast<rvParticle*>(new rvLightParticle[count]);
	case PTYPE_ELECTRICITY:
		return static_cast<rvParticle*>(new rvElectricityParticle[count]);
	case PTYPE_LINKED:
		return static_cast<rvParticle*>(new rvLinkedParticle[count]);
	case PTYPE_ORIENTEDLINKED:
		return static_cast<rvParticle*>(new sdOrientedLinkedParticle[count]);
	case PTYPE_DEBRIS:
		return static_cast<rvParticle*>(new rvDebrisParticle[count]);
	default:
		return static_cast<rvParticle*>(new rvSpriteParticle[count]);
	}
}

}

int BSE_ParticleTypeSize(int particleType) {
	switch (particleType) {
	case PTYPE_LINE:
		return static_cast<int>(sizeof(rvLineParticle));
	case PTYPE_ORIENTED:
		return static_cast<int>(sizeof(rvOrientedParticle));
	case PTYPE_DECAL:
		return static_cast<int>(sizeof(rvDecalParticle));
	case PTYPE_MODEL:
		return static_cast<int>(sizeof(rvModelParticle));
	case PTYPE_LIGHT:
		return static_cast<int>(sizeof(rvLightParticle));
	case PTYPE_ELECTRICITY:
		return static_cast<int>(sizeof(rvElectricityParticle));
	case PTYPE_LINKED:
		return static_cast<int>(sizeof(rvLinkedParticle));
	case PTYPE_ORIENTEDLINKED:
		return static_cast<int>(sizeof(sdOrientedLinkedParticle));
	case PTYPE_DEBRIS:
		return static_cast<int>(sizeof(rvDebrisParticle));
	default:
		return static_cast<int>(sizeof(rvSpriteParticle));
	}
}

namespace {
// Insert after every particle that ends strictly earlier, so the list stays in
// end-time order with equal end times newest first.
ID_INLINE void InsertByEndTime(rvParticle*& head, rvParticle*& tail, float& tailEnd, rvParticle* particle, bool sorted) {
	const bool listFast = bse_particleListEarlyOut.GetBool();
	// openQ4: an emitter's newest particle usually ends last; the walk below would
	// pass every particle in the list to append it, so append at the tail directly,
	// comparing with the tail's end time as the segment keeps it. Only a strictly
	// later end time may skip the walk: an equal one goes before.
	if (tail && listFast && particle->GetEndTime() > tailEnd) {
		particle->SetNext(NULL);
		particle->SetPrev(tail);
		tail->SetNext(particle);
		tail = particle;
		tailEnd = particle->GetEndTime();
		return;
	}

	rvParticle* prev = NULL;
	rvParticle* cur = head;
	if (sorted && listFast) {
		// openQ4: with lifetimes that vary, a new particle belongs a little way
		// in from the tail, behind the few that outlive it. In a list in end-time
		// order the particles that end strictly earlier are its leading run, so
		// the last of them is found from the tail, without walking (and missing
		// the cache on) every older particle from the head. Lists whose end times
		// are rewritten as they draw (constant segments) are not in order and
		// keep the walk from the head.
		prev = tail;
		while (prev && !(particle->GetEndTime() > prev->GetEndTime())) {
			prev = prev->GetPrev();
		}
		cur = prev ? prev->GetNext() : head;
#ifdef BSE_VALIDATE_PARTICLE_LISTS
		{
			rvParticle* checkPrev = NULL;
			rvParticle* checkCur = head;
			while (checkCur && particle->GetEndTime() > checkCur->GetEndTime()) {
				checkPrev = checkCur;
				checkCur = checkCur->GetNext();
			}
			if (checkPrev != prev || checkCur != cur) {
				common->Warning("BSE list validation: insertion from the tail found a different place");
			}
		}
#endif
	}
	else {
		while (cur && particle->GetEndTime() > cur->GetEndTime()) {
			prev = cur;
			cur = cur->GetNext();
		}
	}
	particle->SetNext(cur);
	particle->SetPrev(prev);
	if (cur) {
		cur->SetPrev(particle);
	}
	if (prev) {
		prev->SetNext(particle);
	}
	else {
		head = particle;
	}
	if (!cur) {
		tail = particle;
		tailEnd = particle->GetEndTime();
	}
}

#ifdef BSE_VALIDATE_PARTICLE_LISTS
// The used list read forwards must match its back links, tail and count.
void ValidateUsedList(const char* where, rvParticle* head, rvParticle* tail, int count) {
	rvParticle* prev = NULL;
	int walked = 0;
	for (rvParticle* p = head; p; p = p->GetNext()) {
		if (p->GetPrev() != prev) {
			common->Warning("BSE list validation (%s): back link wrong at particle %d", where, walked);
			return;
		}
		prev = p;
		++walked;
	}
	if (prev != tail || walked != count) {
		common->Warning("BSE list validation (%s): tail or count wrong (%d walked, %d kept)", where, walked, count);
	}
}
#define BSE_VALIDATE_USED_LIST(where) ValidateUsedList(where, mUsedHead, mUsedTail, mUsedCount)
#else
#define BSE_VALIDATE_USED_LIST(where)
#endif

ID_INLINE int GetSegmentParticleCap() {
	return idMath::ClampInt(0, MAX_PARTICLES, bse_maxParticles.GetInteger());
}

ID_INLINE bool BSESpawnTraceEnabled() {
	// openQ4: asked for every particle spawned, so find the cvar once. It is
	// registered by the renderer; the cvar system's own record of it, which is
	// what Find returns, outlives a renderer reload.
	static idCVar* frameCounters = NULL;
	if (frameCounters == NULL && cvarSystem != NULL) {
		frameCounters = cvarSystem->Find("bse_frameCounters");
	}
	return frameCounters != NULL && frameCounters->GetInteger() >= 2;
}

ID_INLINE void BSE_BoundTriSurf(srfTriangles_t* tri) {
	if (!tri) {
		return;
	}
	if (tri->numVerts <= 0 || !tri->verts) {
		tri->bounds.Clear();
		return;
	}
	BSE_BoundDrawVerts(tri->verts, tri->numVerts, tri->bounds);
}

void BSESpawnTrace(const char* fmt, ...) {
	static int spawnTraceCount = 0;
	if (spawnTraceCount >= 256) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	common->VPrintf(fmt, ap);
	va_end(ap);
	++spawnTraceCount;
}
}

void rvSegment::PlayEffect(rvBSE* effect, rvSegmentTemplate* st, float depthOffset) {
	// A child effect only starts while its owner is in an area connected to the
	// player, and it never inherits the parent's end origin.
	if (!effect || !st || st->mNumEffects <= 0 || !game || !effect->GetInConnectedArea()) {
		return;
	}

	const rvDeclEffect* nested = st->mEffects[rvRandom::irand(0, st->mNumEffects - 1)];
	if (!nested) {
		return;
	}

	game->PlayEffect(nested, effect->GetCurrentOrigin(), effect->GetCurrentAxis(), false, vec3_origin, false, false, EC_IGNORE, vec4_one);
}

rvParticle* rvSegment::InitParticleArray(rvBSE* effect) {
	if (!effect) {
		return NULL;
	}

	if (mParticles) {
		switch (mParticleType) {
		case PTYPE_LINE:
			delete[] static_cast<rvLineParticle*>(mParticles);
			break;
		case PTYPE_ORIENTED:
			delete[] static_cast<rvOrientedParticle*>(mParticles);
			break;
		case PTYPE_DECAL:
			delete[] static_cast<rvDecalParticle*>(mParticles);
			break;
		case PTYPE_MODEL:
			delete[] static_cast<rvModelParticle*>(mParticles);
			break;
		case PTYPE_LIGHT:
			delete[] static_cast<rvLightParticle*>(mParticles);
			break;
		case PTYPE_ELECTRICITY:
			delete[] static_cast<rvElectricityParticle*>(mParticles);
			break;
		case PTYPE_LINKED:
			delete[] static_cast<rvLinkedParticle*>(mParticles);
			break;
		case PTYPE_ORIENTEDLINKED:
			delete[] static_cast<sdOrientedLinkedParticle*>(mParticles);
			break;
		case PTYPE_DEBRIS:
			delete[] static_cast<rvDebrisParticle*>(mParticles);
			break;
		default:
			delete[] static_cast<rvSpriteParticle*>(mParticles);
			break;
		}
	}
	mParticles = NULL;
	mFreeHead = NULL;
	mUsedHead = NULL;
	mUsedTail = NULL;
	mUsedCount = 0;

	const rvSegmentTemplate* st = GetSegmentTemplate();
	const int requestedCount = effect->GetLooping() ? mLoopParticleCount : mParticleCount;
	int particleCount = requestedCount;
	const int particleCap = GetSegmentParticleCap();
	if (particleCount > particleCap) {
		common->Warning("^4BSE:^1 '%s' exceeded particle cap (%d > %d), clamping", effect->GetDeclName(), particleCount, particleCap);
	}
	particleCount = idMath::ClampInt(0, particleCap, particleCount);
	if (particleCount <= 0) {
		if (BSESpawnTraceEnabled()) {
			BSESpawnTrace(
				"BSE spawn init: decl=%s segType=%d pType=%d handle=%d particleCount=%d loopCount=%d (clamped<=0)\n",
				effect ? effect->GetDeclName() : "<null>",
				st ? st->GetType() : -1,
				st ? st->GetParticleTemplate()->GetType() : -1,
				mSegmentTemplateHandle,
				mParticleCount,
				mLoopParticleCount);
		}
		return NULL;
	}

	mParticles = AllocateParticleArray(mParticleType, particleCount);
	if (!mParticles) {
		return NULL;
	}

	for (int i = 0; i < particleCount - 1; ++i) {
		rvParticle* cur = mParticles->GetArrayEntry(i);
		rvParticle* next = mParticles->GetArrayEntry(i + 1);
		cur->SetNext(next);
	}
	mParticles->GetArrayEntry(particleCount - 1)->SetNext(NULL);

	mFreeHead = mParticles;
	mUsedHead = NULL;
	mUsedTail = NULL;
	mUsedCount = 0;
	return mParticles;
}

rvParticle* rvSegment::GetFreeParticle(rvBSE* effect) {
	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st) {
		return NULL;
	}

	// Decal/effect paths can request a spawn before explicit segment particle
	// initialization runs. Lazily allocate from precomputed counts so authored
	// spawn data (size/rotation/tint) is available instead of default fallbacks.
	if (mParticles == NULL) {
		InitParticleArray(effect);
	}
	if (mParticles == NULL) {
		return NULL;
	}

	rvParticle* particle = NULL;
	if (st->GetTemporary()) {
		particle = mParticles;
		if (particle) {
			if (mUsedHead == particle) {
				particle->Destroy();
				mUsedHead = NULL;
				mUsedTail = NULL;
				mUsedCount = 0;
				mActiveCount = 0;
			}
			if (mFreeHead == particle) {
				mFreeHead = particle->GetNext();
				if (mFreeHead == particle) {
					mFreeHead = NULL;
				}
			}
			particle->SetNext(NULL);
			particle->SetPrev(NULL);
		}
	}
	else {
		particle = mFreeHead;
		if (!particle) {
			return NULL;
		}
		mFreeHead = particle->GetNext();
		particle->SetNext(NULL);
		particle->SetPrev(NULL);
	}

	return particle;
}

void rvSegment::LinkUsedParticle(rvSegmentTemplate* st, rvParticle* particle) {
	const int type = st->mParticleTemplate.GetType();
	const bool linked = (type == PTYPE_LINKED || type == PTYPE_ORIENTEDLINKED);
	if (st->GetTemporary()) {
		mUsedHead = particle;
		mUsedTail = particle;
		mUsedTailEnd = particle->GetEndTime();
		mUsedCount = 1;
		particle->SetNext(NULL);
		particle->SetPrev(NULL);
	}
	else if (linked || !st->GetComplexParticle()) {
		if (mUsedTail && st->GetInfiniteDuration()) {
			// Render pushes a constant segment's end times on each frame.
			mUsedTailEnd = mUsedTail->GetEndTime();
		}
		InsertByEndTime(mUsedHead, mUsedTail, mUsedTailEnd, particle, !st->GetInfiniteDuration());
		++mUsedCount;
	}
	else {
		particle->SetNext(mUsedHead);
		particle->SetPrev(NULL);
		if (mUsedHead) {
			mUsedHead->SetPrev(particle);
		}
		mUsedHead = particle;
		if (!mUsedTail) {
			mUsedTail = particle;
			mUsedTailEnd = particle->GetEndTime();
		}
		++mUsedCount;
	}
	if (mUsedHead == particle) {
		mUsedHeadEnd = particle->GetEndTime();
	}
	BSE_VALIDATE_USED_LIST("link");
}

rvParticle* rvSegment::SpawnParticle(rvBSE* effect, rvSegmentTemplate* st, float birthTime, const idVec3& initOffset, const idMat3& initAxis) {
	if (!effect || !st) {
		return NULL;
	}

	rvParticle* particle = GetFreeParticle(effect);
	if (!particle) {
		if (BSESpawnTraceEnabled()) {
			BSESpawnTrace(
				"BSE spawn miss: decl=%s segType=%d handle=%d birth=%.4f freeHead=null particleCount=%d loopCount=%d\n",
				effect ? effect->GetDeclName() : "<null>",
				st ? st->GetType() : -1,
				mSegmentTemplateHandle,
				birthTime,
				mParticleCount,
				mLoopParticleCount);
		}
		return NULL;
	}

	// Single spawns (emitters, trails) pass the absolute birth time as the spawn
	// fraction, so linearSpacing domains there see game time, as in retail.
	const float fraction = birthTime;
	particle->FinishSpawn(effect, this, birthTime, fraction, initOffset, initAxis);
	BSE_AddSpawned(1);
	if (BSESpawnTraceEnabled()) {
		BSESpawnTrace(
			"BSE spawn ok: decl=%s segType=%d pType=%d handle=%d birth=%.4f end=%.4f dur=%.4f fraction=%.4f\n",
			effect ? effect->GetDeclName() : "<null>",
			st ? st->GetType() : -1,
			st ? st->GetParticleTemplate()->GetType() : -1,
			mSegmentTemplateHandle,
			birthTime,
			particle->GetEndTime(),
			particle->GetDuration(),
			fraction);
	}

	LinkUsedParticle(st, particle);

	return particle;
}

void rvSegment::SpawnParticles(rvBSE* effect, rvSegmentTemplate* st, float birthTime, int count) {
	if (!effect || !st || count <= 0) {
		return;
	}

	for (int i = 0; i < count; ++i) {
		rvParticle* particle = GetFreeParticle(effect);
		if (!particle) {
			if (BSESpawnTraceEnabled()) {
				BSESpawnTrace(
					"BSE spawn batch miss: decl=%s segType=%d handle=%d birth=%.4f idx=%d count=%d freeHead=null particleCount=%d loopCount=%d\n",
					effect ? effect->GetDeclName() : "<null>",
					st ? st->GetType() : -1,
					mSegmentTemplateHandle,
					birthTime,
					i,
					count,
					mParticleCount,
					mLoopParticleCount);
			}
			break;
		}

		float fraction = 0.0f;
		if (count > 0) {
			fraction = static_cast<float>(i) / static_cast<float>(count);
		}
		particle->FinishSpawn(effect, this, birthTime, fraction, vec3_origin, mat3_identity);
		BSE_AddSpawned(1);
		if (BSESpawnTraceEnabled()) {
			BSESpawnTrace(
				"BSE spawn batch ok: decl=%s segType=%d pType=%d handle=%d birth=%.4f idx=%d count=%d end=%.4f dur=%.4f fraction=%.4f\n",
				effect ? effect->GetDeclName() : "<null>",
				st ? st->GetType() : -1,
				st ? st->GetParticleTemplate()->GetType() : -1,
				mSegmentTemplateHandle,
				birthTime,
				i,
				count,
				particle->GetEndTime(),
				particle->GetDuration(),
				fraction);
		}

		LinkUsedParticle(st, particle);
	}
}

void rvSegment::UpdateSimpleParticles(float time) {
	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st) {
		mActiveCount = 0;
		return;
	}

	// openQ4: a simple segment's list is in end-time order (LinkUsedParticle), so its
	// expired particles are the ones at the head, and once one particle is live so is
	// every particle after it. Retire the head and stop there: walking the live
	// particles only to count them cost a cache miss each. Only electricity
	// overrides Update, and its segments are complex, so each live particle counts
	// one, the list's length. The segment keeps its head's end time (simple
	// particles never change theirs), so a list with nothing to retire is not
	// touched at all.
	if (bse_particleListEarlyOut.GetBool()) {
		if (mUsedHead && !(mUsedHeadEnd - BSE_TIME_EPSILON > time)) {
			rvParticle* p = mUsedHead;
			while (p && !(p->GetEndTime() - BSE_TIME_EPSILON > time)) {
				rvParticle* next = p->GetNext();
				p->SetNext(mFreeHead);
				p->Destroy();
				mFreeHead = p;
				--mUsedCount;
				p = next;
			}
			mUsedHead = p;
			if (p) {
				p->SetPrev(NULL);
				mUsedHeadEnd = p->GetEndTime();
			}
			else {
				mUsedTail = NULL;
			}
			BSE_VALIDATE_USED_LIST("retire");
		}
		mActiveCount = mUsedCount;
		return;
	}

	rvParticle* prev = NULL;
	rvParticle* p = mUsedHead;
	mActiveCount = 0;

	while (p) {
		rvParticle* next = p->GetNext();
		if (p->GetEndTime() - BSE_TIME_EPSILON > time) {
			mActiveCount += p->Update(&st->mParticleTemplate, time);
			prev = p;
		}
		else {
			if (prev) {
				prev->SetNext(next);
			}
			else {
				mUsedHead = next;
			}
			if (next) {
				next->SetPrev(prev);
			}
			p->SetNext(mFreeHead);
			p->Destroy();
			mFreeHead = p;
			--mUsedCount;
		}
		p = next;
	}
	mUsedTail = prev;
	if (mUsedHead) {
		mUsedHeadEnd = mUsedHead->GetEndTime();
	}
	if (prev) {
		mUsedTailEnd = prev->GetEndTime();
	}
	BSE_VALIDATE_USED_LIST("simple walk");
}

void rvSegment::UpdateGenericParticles(rvBSE* effect, rvSegmentTemplate* st, float time) {
	if (!effect || !st) {
		mActiveCount = 0;
		return;
	}

	const bool infinite = st->GetInfiniteDuration();
	const bool smoker = st->GetSmoker();

	rvParticle* prev = NULL;
	rvParticle* p = mUsedHead;
	mActiveCount = 0;

	const int prefetchBytes = bse_particlePrefetch.GetBool() ? BSE_ParticleTypeSize(mParticleType) : 0;
	while (p) {
		rvParticle* next = p->GetNext();
		bool remove = false;
		if (next && prefetchBytes > 0) {
			BSE_PrefetchBytes(next, prefetchBytes);
		}

		if (infinite) {
			p->RunPhysics(effect, st, time);
			remove = effect->GetStopped();
		}
		else {
			if (p->GetEndTime() - BSE_TIME_EPSILON <= time) {
				p->CheckTimeoutEffect(effect, st, time);
				remove = true;
			}
			else {
				remove = p->RunPhysics(effect, st, time);
			}
		}

		if (effect->GetStopped() && (p->GetFlags() & PTFLAG_PERSIST) == 0) {
			remove = true;
		}

		if (smoker && st->mTrailSegmentIndex >= 0) {
			rvSegment* trail = effect->GetTrailSegment(st->mTrailSegmentIndex);
			if (trail) {
				p->EmitSmokeParticles(effect, trail, &st->mParticleTemplate, time);
			}
		}

		if (remove) {
			if (prev) {
				prev->SetNext(next);
			}
			else {
				mUsedHead = next;
			}
			if (next) {
				next->SetPrev(prev);
			}
			p->SetNext(mFreeHead);
			p->Destroy();
			mFreeHead = p;
			--mUsedCount;
		}
		else {
			mActiveCount += p->Update(st->GetParticleTemplate(), time);
			prev = p;
		}

		p = next;
	}

	// The last particle kept is the tail, unless a smoke trail fed this segment
	// behind the walk.
	rvParticle* tail = prev ? prev : mUsedHead;
	while (tail && tail->GetNext()) {
		tail = tail->GetNext();
	}
	mUsedTail = tail;
	if (tail) {
		mUsedTailEnd = tail->GetEndTime();
	}
	if (mUsedHead) {
		mUsedHeadEnd = mUsedHead->GetEndTime();
	}
	BSE_VALIDATE_USED_LIST("generic walk");
}

void rvSegment::AddToParticleCount(rvBSE* effect, int count, int loopCount, float duration) {
	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st) {
		return;
	}

	if (duration < st->mParticleTemplate.GetMaxDuration()) {
		duration = st->mParticleTemplate.GetMaxDuration();
	}

	// ValidateSpawnRates keeps a trail's interval at 0.002s or more; the clamp only
	// guards a trail name that resolves to a segment with no spawn rate.
	const int64_t mult = static_cast<int64_t>(ceilf((duration + BSE_FUTURE) / Max(BSE_TIME_EPSILON, mSecondsPerParticle.y))) + 1;
	const int64_t particleCap = static_cast<int64_t>(GetSegmentParticleCap());
	const int64_t nextLoop = static_cast<int64_t>(mLoopParticleCount) + static_cast<int64_t>(loopCount) * mult;
	const int64_t nextCount = static_cast<int64_t>(mParticleCount) + static_cast<int64_t>(count) * mult;

	mParticleCount = static_cast<int>(idMath::ClampInt(0, static_cast<int>(particleCap), static_cast<int>(Min(nextCount, particleCap))));
	mLoopParticleCount = static_cast<int>(idMath::ClampInt(0, static_cast<int>(particleCap), static_cast<int>(Min(nextLoop, particleCap))));
}

void rvSegment::CalcTrailCounts(rvBSE* effect, rvSegmentTemplate* st, rvParticleTemplate* pt, float duration) {
	if (!effect || !st || !pt) {
		return;
	}
	if (st->mTrailSegmentIndex >= 0) {
		rvSegment* trail = effect->GetTrailSegment(st->mTrailSegmentIndex);
		if (trail) {
			trail->AddToParticleCount(effect, mParticleCount, mLoopParticleCount, duration);
		}
	}
}

void rvSegment::RenderMotion(rvBSE* effect, const renderEffect_s* owner, idRenderModel* model, rvParticleTemplate* pt, float time) {
	if (!effect || !owner || !model || !pt || mSurfaceIndex < 0) {
		return;
	}
	if (mSurfaceIndex + 1 >= model->NumSurfaces()) {
		return;
	}

	srfTriangles_t* tri = model->Surface(mSurfaceIndex + 1)->geometry;
	if (!tri) {
		return;
	}

	const idVec3 localView = owner->axis.Transpose() * (effect->GetViewOrg() - owner->origin);
	for (rvParticle* p = mUsedHead; p; p = p->GetNext()) {
		p->RenderMotionLocal(effect, pt, tri, localView, time);
	}

	BSE_BoundTriSurf(tri);
}
