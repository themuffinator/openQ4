// BSE_Segment.cpp
//




#include "../idlib/precompiled.h"
#if defined(_MSC_VER)
#pragma hdrstop
#endif

#include "BSE_Envelope.h"
#include "BSE_Particle.h"
#include "BSE_SpawnDomains.h"
#include "BSE.h"
#include "ParticleOrder.h"

#include <math.h>
#include <stdint.h>
#include <vector>

#include "../renderer/Model_local.h"
#include "../renderer/tr_local.h"
#include "../framework/Session.h"

namespace {
ID_INLINE int GetSegmentParticleCap() {
	return idMath::ClampInt(0, MAX_PARTICLES, bse_maxParticles.GetInteger());
}

ID_INLINE int BSE_ClampGeometryCapacity(int minimum, int maximum, int64_t count) {
	if (count <= minimum) {
		return minimum;
	}
	if (count >= maximum) {
		return maximum;
	}
	return static_cast<int>(count);
}

ID_INLINE bool BSE_DecalsEnabled() {
	if (!cvarSystem) {
		return true;
	}
	// The game registers g_decals; the cvar system's record of it, which is what
	// Find returns, outlives a game reload, so it is looked up once.
	static idCVar* gDecals = NULL;
	if (gDecals == NULL) {
		gDecals = cvarSystem->Find("g_decals");
	}
	return gDecals == NULL || gDecals->GetBool();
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
}

void rvSegment::FreeParticleArray(void) {
	if (!mParticles) {
		mUsedHead = NULL;
		mUsedTail = NULL;
		mUsedCount = 0;
		mFreeHead = NULL;
		return;
	}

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

	mParticles = NULL;
	mUsedHead = NULL;
	mUsedTail = NULL;
	mUsedCount = 0;
	mFreeHead = NULL;
}

rvSegment::~rvSegment() {
	FreeParticleArray();
}

rvSegment& rvSegment::operator=(const rvSegment& other) {
	if (this == &other) {
		return *this;
	}
	FreeParticleArray();
	mSegmentTemplateHandle = other.mSegmentTemplateHandle;
	mParticleType = other.mParticleType;
	mSurfaceIndex = other.mSurfaceIndex;
	mEffectDecl = other.mEffectDecl;
	mSegStartTime = other.mSegStartTime;
	mSegEndTime = other.mSegEndTime;
	mSecondsPerParticle = other.mSecondsPerParticle;
	mCount = other.mCount;
	mParticleCount = other.mParticleCount;
	mLoopParticleCount = other.mLoopParticleCount;
	mSoundVolume = other.mSoundVolume;
	mFreqShift = other.mFreqShift;
	mFlags = other.mFlags;
	mLastTime = other.mLastTime;
	mActiveCount = 0;
	mFreeHead = NULL;
	mUsedHead = NULL;
	mUsedTail = NULL;
	mUsedCount = 0;
	mUsedHeadEnd = 0.0f;
	mUsedTailEnd = 0.0f;
	mParticles = NULL;
	return *this;
}

rvSegmentTemplate* rvSegment::GetSegmentTemplate(void) {
	if (!mEffectDecl) {
		return NULL;
	}
	return (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
}

void rvSegment::ValidateSpawnRates() {
	mSecondsPerParticle.y = idMath::ClampFloat(0.002f, 300.0f, mSecondsPerParticle.y);
	mSecondsPerParticle.x = idMath::ClampFloat(mSecondsPerParticle.y, 300.0f, mSecondsPerParticle.x);
}

void rvSegment::GetSecondsPerParticle(rvBSE* effect, rvSegmentTemplate* st, rvParticleTemplate* pt) {
	if (st->mDensity.y == 0.0f) {
		mCount = st->mCount;
	}
	else {
		float volume = 1.0f;
		if (pt) {
			volume = pt->GetSpawnVolume(effect);
		}
		volume = idMath::ClampFloat(BSE_TIME_EPSILON, 1000.0f, volume);
		mCount.x = st->mDensity.x * volume;
		mCount.y = st->mDensity.y * volume;
		if (st->mParticleCap > 0.0f) {
			mCount.x = idMath::ClampFloat(1.0f, st->mParticleCap, mCount.x);
			mCount.y = idMath::ClampFloat(1.0f, st->mParticleCap, mCount.y);
		}
	}

	if (st->mSegType == SEG_EMITTER || st->mSegType == SEG_TRAIL) {
		mSecondsPerParticle.x = (mCount.x > 0.0f) ? (1.0f / mCount.x) : 300.0f;
		mSecondsPerParticle.y = (mCount.y > 0.0f) ? (1.0f / mCount.y) : 300.0f;
		ValidateSpawnRates();
	}
}

void rvSegment::InitTime(rvBSE* effect, rvSegmentTemplate* st, float time) {
	SetExpired(false);
	mSegStartTime = rvRandom::flrand(st->mLocalStartTime.x, st->mLocalStartTime.y) + time;
	mSegEndTime = rvRandom::flrand(st->mLocalDuration.x, st->mLocalDuration.y) + mSegStartTime;
	if (!st->GetIgnoreDuration() || (!effect->GetLooping() && !st->GetSoundLooping())) {
		effect->SetDuration(mSegEndTime - time);
	}
}

float rvSegment::AttenuateDuration(rvBSE* effect, rvSegmentTemplate* st) {
	return effect->GetAttenuation(st) * (mSegEndTime - mSegStartTime);
}

float rvSegment::AttenuateInterval(rvBSE* effect, rvSegmentTemplate* st) {
	// mSecondsPerParticle holds (slowest, fastest) intervals; full scalability emits
	// at the fastest authored rate.
	const float scale = idMath::ClampFloat(0.0f, 1.0f, bse_scale.GetFloat());
	float interval = idMath::Lerp(mSecondsPerParticle.x, mSecondsPerParticle.y, scale);
	interval = idMath::ClampFloat(mSecondsPerParticle.y, mSecondsPerParticle.x, interval);
	if (!st->GetAttenuateEmitter()) {
		return interval;
	}

	float attenuation = effect->GetAttenuation(st);
	if (st->GetInverseAttenuate()) {
		attenuation = 1.0f - attenuation;
	}
	if (attenuation < 0.002f) {
		return 1.0f;
	}
	return Max(1.1920929e-7f, interval / attenuation);
}

float rvSegment::AttenuateCount(rvBSE* effect, rvSegmentTemplate* st, float min, float max) {
	const float scale = idMath::ClampFloat(0.0f, 1.0f, bse_scale.GetFloat());
	const float scaledMax = idMath::Lerp(min, max, scale);
	float count = rvRandom::flrand(min, scaledMax);
	count = idMath::ClampFloat(min, max, count);
	if (!st->GetAttenuateEmitter()) {
		return count;
	}
	float attenuation = effect->GetAttenuation(st);
	if (st->GetInverseAttenuate()) {
		attenuation = 1.0f - attenuation;
	}
	return attenuation * count;
}

void rvSegment::RefreshParticles(rvBSE* effect, rvSegmentTemplate* st) {
	if (!effect || !st || !st->mParticleTemplate.UsesEndOrigin()) {
		return;
	}

	for (rvParticle* p = mUsedHead; p; p = p->GetNext()) {
		p->Refresh(effect, st, &st->mParticleTemplate);
	}
}

void rvSegment::Init(rvBSE* effect, const rvDeclEffect* effectDecl, int segmentTemplateHandle, float time) {
	FreeParticleArray();
	mSegmentTemplateHandle = segmentTemplateHandle;
	mFlags = 0;
	mEffectDecl = effectDecl;
	mSurfaceIndex = -1;
	mParticleCount = 0;
	mLoopParticleCount = 0;
	mActiveCount = 0;
	mLastTime = time;
	mSecondsPerParticle.Zero();
	mCount.Set(1.0f, 1.0f);
	mSoundVolume = 0.0f;
	mFreqShift = 1.0f;

	const rvSegmentTemplate* st = effectDecl->GetSegmentTemplate(segmentTemplateHandle);
	if (!st) {
		mParticleType = PTYPE_NONE;
		return;
	}

	mParticleType = st->mParticleTemplate.GetType();
	// Segment timing runs from when the effect was started, which can precede its
	// first service (a late network event, a restored save).
	InitTime(effect, const_cast<rvSegmentTemplate*>(st), effect->GetStartTime());
	GetSecondsPerParticle(effect, const_cast<rvSegmentTemplate*>(st), const_cast<rvParticleTemplate*>(&st->mParticleTemplate));
}

// Pre-warming helpers (see rvBSE::UpdateSegments): move the segment window and
// spawn clock on by a whole effect duration, or rewind the start two durations
// back for a segment that spans the effect.
void rvSegment::Advance(rvBSE* effect) {
	const float duration = effect->GetDuration();
	mSegStartTime += duration;
	mSegEndTime += duration;
	mLastTime = mSegStartTime;
}

void rvSegment::Rewind(rvBSE* effect) {
	if (idMath::Fabs((mSegEndTime - mSegStartTime) - effect->GetDuration()) <= BSE_TIME_EPSILON * 0.5f) {
		mSegStartTime -= 2.0f * effect->GetDuration();
		mLastTime = mSegStartTime;
	}
}

void rvSegment::ResetTime(rvBSE* effect, float time) {
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	if (st && !st->GetInfiniteDuration()) {
		InitTime(effect, st, time);
	}
}

void rvSegment::InitParticles(rvBSE* effect) {
	if (!effect) {
		return;
	}

	InitParticleArray(effect);
	mActiveCount = 0;
}

bool rvSegment::Check(rvBSE* effect, float time, float offset) {
	// Every service moves the clock on, even before the segment starts, so emitters
	// keep their spawn phase through a delayed start and across loop resets.
	const float lastTime = mLastTime;
	mLastTime = time;

	if (GetExpired() || effect->GetStopped()) {
		return true;
	}
	if (time < mSegStartTime) {
		return false;
	}
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	if (!st || !st->GetEnabled() || st->DetailCull()) {
		return true;
	}

	switch (st->mSegType) {
	case SEG_EMITTER: {
		const rvParticleTemplate* pt = st->GetParticleTemplate();
		if (!pt || pt->GetType() == PTYPE_NONE || pt->GetType() != mParticleType) {
			return true;
		}
		if (!effect->CanInterpolate()) {
			return GetExpired();
		}

		// Spawn up to just past this frame; constant segments emit only during
		// their window too, their particles then live on.
		float spawnEnd = time + BSE_FUTURE;
		if (mSegEndTime - BSE_TIME_EPSILON <= spawnEnd) {
			spawnEnd = mSegEndTime;
		}

		const float interval = AttenuateInterval(effect, st);
		float spawnTime = lastTime;
		if (spawnTime < mSegStartTime && interval > 0.0f) {
			// skip the spawn times that fell before the segment started
			spawnTime += idMath::Ceil((mSegStartTime - spawnTime) / interval) * interval;
		}

		int spawned = 0;
		const int maxSpawnPerService = GetSegmentParticleCap();
		while (spawnTime < spawnEnd && spawned < maxSpawnPerService) {
			if (!SpawnParticle(effect, st, spawnTime, vec3_origin, mat3_identity)) {
				if (interval > 0.0f) {
					spawnTime += idMath::Ceil((spawnEnd - spawnTime) / interval) * interval;
				}
				break;
			}
			spawnTime += interval;
			++spawned;
		}
		if (spawned >= maxSpawnPerService && spawnTime < spawnEnd && bse_debug.GetInteger() > 0) {
			common->Warning("^4BSE:^1 spawn service cap hit for '%s' segment %d", effect->GetDeclName(), mSegmentTemplateHandle);
		}

		if (mSegEndTime - BSE_TIME_EPSILON <= spawnEnd) {
			SetExpired(true);
		}
		mLastTime = spawnTime;
		return GetExpired();
	}
	case SEG_TRAIL:
	case SEG_DELAY:
		SetExpired(true);
		return true;
	case SEG_SPAWNER: {
		const rvParticleTemplate* pt = st->GetParticleTemplate();
		if (pt && pt->GetType() != PTYPE_NONE && pt->GetType() == mParticleType) {
			// Truncated, so a count range of a,b yields a to b-1 particles.
			const int count = static_cast<int>(AttenuateCount(effect, st, mCount.x, mCount.y));
			SpawnParticles(effect, st, mSegStartTime, idMath::ClampInt(0, GetSegmentParticleCap(), count));
		}
		SetExpired(true);
		return true;
	}
	case SEG_EFFECT:
		PlayEffect(effect, st, 0.0f);
		SetExpired(true);
		return true;
	case SEG_SOUND: {
		idSoundEmitter* emitter = effect->GetReferenceSound();
		if (emitter && st->mSoundShader) {
			// The emitter takes the segment's volume and pitch before the sound
			// starts, so the channel picks them up.
			mSoundVolume = st->GetSoundVolume();
			mFreqShift = st->GetFreqShift();
			effect->UpdateSoundEmitter(st, this);

			// Random diversity so multi-sample shaders (bullet impacts,
			// ricochets) don't always play their first entry.  A looping sound
			// starts once and survives loop resets; a one-shot replays each loop.
			const s_channelType channel = static_cast<s_channelType>(mSegmentTemplateHandle + SCHANNEL_ONE);
			// openQ4: an effect is somewhere in the world, and in multiplayer
			// where it is matters. A few campaign effects (a monster teleporting
			// in) carry a global shader, which heard from across a Horde arena
			// gave every arrival away from everywhere; in multiplayer they fall
			// off from the effect like every other sound.
			const int localFlag = (game != NULL && game->IsMultiplayer()) ? (SSF_LOCAL_ONLY | (effect->GetAmbient() ? SSF_MP_AMBIENT : 0)) : 0;
			// Retail's four-argument start: effect sounds slow down with the effect
			// in slow motion, like every other world sound.
			if (!st->GetSoundLooping()) {
				emitter->StartSound(st->mSoundShader, channel, rvRandom::flrand(0.0f, 1.0f), localFlag);
			}
			else if (!GetSoundPlaying()) {
				SetSoundPlaying(true);
				emitter->StartSound(st->mSoundShader, channel, rvRandom::flrand(0.0f, 1.0f), SSF_LOOPING | localFlag);
			}
		}
		SetExpired(true);
		return true;
	}
	case SEG_DECAL:
		if (BSE_DecalsEnabled()) {
			CreateDecal(effect, mSegStartTime);
		}
		SetExpired(true);
		return true;
	case SEG_SHAKE:
	case SEG_TUNNEL:
	case SEG_DOUBLEVISION:
		if (game) {
			int viewEffect = VIEWEFFECT_SHAKE;
			if (st->mSegType == SEG_TUNNEL) {
				viewEffect = VIEWEFFECT_TUNNEL;
			}
			else if (st->mSegType == SEG_DOUBLEVISION) {
				viewEffect = VIEWEFFECT_DOUBLEVISION;
			}
			const float finishTime = mSegStartTime + AttenuateDuration(effect, st);
			const float scale = Max(0.0f, effect->GetOriginAttenuation(st));
			game->StartViewEffect(viewEffect, finishTime, scale);
		}
		SetExpired(true);
		return true;
	case SEG_LIGHT:
		InitLight(effect, st, mSegStartTime);
		SetExpired(true);
		return true;
	default:
		return GetExpired();
	}
}

bool rvSegment::UpdateParticles(rvBSE* effect, float time) {
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	if (!st || !st->GetEnabled()) {
		return false;
	}
	if (mParticles != NULL && st->mParticleTemplate.GetType() != mParticleType) {
		mActiveCount = 0;
		return false;
	}

	Handle(effect, time);

	// Finish marks every segment that needs per-particle work as complex: constant,
	// smoke-trail, impact or timeout particles, lights and electricity.  A stopped
	// effect also takes this path so its non-persistent particles are removed.
	if (effect->GetStopped() || st->GetComplexParticle()) {
		UpdateGenericParticles(effect, st, time);
	}
	else {
		UpdateSimpleParticles(time);
	}

	rvBSEManagerLocal::AddPerfCounter(PERF_NUM_PARTICLES, mActiveCount);
	rvBSEManagerLocal::AddPerfCounter(PERF_NUM_SEGMENTS);
	return mUsedHead != NULL;
}

void rvSegment::CalcCounts(rvBSE* effect, float time) {
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	// A trail segment's budget comes from the segments that emit into it
	// (CalcTrailCounts), whichever order they are declared in.
	if (st && st->mSegType == SEG_TRAIL) {
		return;
	}

	mParticleCount = 0;
	mLoopParticleCount = 0;
	if (!st) {
		return;
	}
	if (st->DetailCull()) {
		return;
	}

	const int particleType = st->mParticleTemplate.GetType();
	if (particleType == PTYPE_NONE) {
		return;
	}
	const float particleMaxDuration = st->mParticleTemplate.GetMaxDuration() + BSE_FUTURE;
	const float effectMinDuration = mEffectDecl ? mEffectDecl->GetMinDuration() : 0.0f;
	const int particleCap = GetSegmentParticleCap();
	float trailDuration = 0.0f;

	auto clampCeilCount = [particleCap](float value, int add) -> int {
		if (!(value > 0.0f)) {
			return idMath::ClampInt(0, particleCap, add);
		}
		const float capF = static_cast<float>(particleCap);
		const float c = idMath::Ceil(value);
		if (c >= capF) {
			return particleCap;
		}
		return idMath::ClampInt(0, particleCap, static_cast<int>(c) + add);
	};

	int count = 0;
	int loopCount = 0;
	switch (st->mSegType) {
	case SEG_EMITTER:
		if (particleType == PTYPE_DEBRIS) {
			count = 1;
			loopCount = 1;
		}
		else {
			// ValidateSpawnRates keeps the interval at 0.002s or more
			const float baseDuration = Min(particleMaxDuration, st->mLocalDuration.y) + BSE_FUTURE;
			trailDuration = baseDuration;
			count = clampCeilCount(baseDuration / mSecondsPerParticle.y, 1);
			loopCount = count;
			if (effectMinDuration > BSE_TIME_EPSILON && effectMinDuration < particleMaxDuration) {
				loopCount = clampCeilCount((static_cast<float>(count) / effectMinDuration) * particleMaxDuration, 1);
			}
		}
		break;
	case SEG_SPAWNER:
		if (particleType == PTYPE_DEBRIS) {
			count = 1;
			loopCount = 1;
		}
		else {
			count = clampCeilCount(mCount.y, 0);
			loopCount = count;
			if (!st->GetInfiniteDuration() && effectMinDuration > BSE_TIME_EPSILON && effectMinDuration < particleMaxDuration) {
				const int64_t extraLoops = static_cast<int64_t>(clampCeilCount(particleMaxDuration / effectMinDuration, 1));
				const int64_t totalLoops = static_cast<int64_t>(count) * extraLoops + 1;
				loopCount = static_cast<int>(Min<int64_t>(totalLoops, static_cast<int64_t>(particleCap)));
			}
		}
		break;
	case SEG_DECAL:
	case SEG_LIGHT:
		count = 1;
		loopCount = 1;
		break;
	default:
		break;
	}

	mParticleCount = idMath::ClampInt(0, particleCap, count);
	mLoopParticleCount = idMath::ClampInt(0, particleCap, loopCount);

	if (st->GetHasParticles() && (st->mSegType == SEG_EMITTER || st->mSegType == SEG_SPAWNER)) {
		CalcTrailCounts(effect, st, &st->mParticleTemplate, trailDuration);
	}

	if (!effect->GetLooping()) {
		effect->SetDuration((mSegEndTime - time) + st->mParticleTemplate.GetMaxDuration());
	}

}

void rvSegment::AllocateSurface(rvBSE* effect, idRenderModel* model) {
	mSurfaceIndex = -1;
	if (!effect || !model) {
		return;
	}

	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st || !st->GetEnabled() || !st->GetHasParticles() || st->DetailCull()) {
		return;
	}

	rvParticleTemplate* pt = st->GetParticleTemplate();
	if (!pt || pt->GetType() == PTYPE_NONE) {
		return;
	}

	int particleCount = effect->GetLooping() ? mLoopParticleCount : mParticleCount;
	if (particleCount <= 0) {
		// Some effects end up with zero precomputed counts at init time but still
		// spawn particles at runtime. Allocate a minimal surface lazily so render
		// has writable geometry for active particles.
		particleCount = Max(1, mActiveCount);
	}
	if (particleCount <= 0) {
		return;
	}

	const int maxVerts = BSE_ClampGeometryCapacity(4, 10000, static_cast<int64_t>(particleCount) * pt->GetVertexCount());
	const int maxIndexes = BSE_ClampGeometryCapacity(6, 30000, static_cast<int64_t>(particleCount) * pt->GetIndexCount());
	srfTriangles_t* tri = model->AllocSurfaceTriangles(maxVerts, maxIndexes);
	if (!tri) {
		return;
	}
	tri->numVerts = 0;
	tri->numIndexes = 0;
	if (pt->GetType() == PTYPE_SPRITE || pt->GetType() == PTYPE_ORIENTED) {
		tri->surfaceFlags |= STF_SOFT_PARTICLE_CANDIDATE;
	}

	modelSurface_t surf = {};
	surf.id = 0;
	surf.geometry = tri;
	surf.shader = pt->GetMaterial() ? pt->GetMaterial() : declManager->FindMaterial("_default");
	model->AddSurface(surf);
	mSurfaceIndex = model->NumSurfaces() - 1;

	const bool motionTrail = (pt->GetTrailType() == TRAIL_MOTION) && (pt->GetMaxTrailCount() > 0 && pt->GetMaxTrailTime() >= BSE_TIME_EPSILON);
	if (motionTrail) {
		const int maxTrailCount = pt->GetMaxTrailCount();
		const int64_t trailParticleCount = static_cast<int64_t>(particleCount) * maxTrailCount;
		const int trailVerts = BSE_ClampGeometryCapacity(4, 10000, trailParticleCount * 2 + 2);
		const int trailIndexes = BSE_ClampGeometryCapacity(6, 30000, trailParticleCount * 12);
		srfTriangles_t* trailTri = model->AllocSurfaceTriangles(trailVerts, trailIndexes);
		if (trailTri) {
			trailTri->numVerts = 0;
			trailTri->numIndexes = 0;

			modelSurface_t trailSurf = {};
			trailSurf.id = 0;
			trailSurf.geometry = trailTri;
			trailSurf.shader = pt->GetTrailMaterial() ? pt->GetTrailMaterial() : surf.shader;
			model->AddSurface(trailSurf);
			SetHasMotionTrail(true);
		}
	}
}

void rvSegment::CreateDecal(rvBSE* effect, float time) {
	if (!effect || !bse_render.GetBool()) {
		return;
	}

	idRenderWorld* renderWorld = effect->GetRenderWorld();
	if (!renderWorld && session) {
		renderWorld = session->rw;
	}
	if (!renderWorld) {
		return;
	}

	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st || st->GetType() != SEG_DECAL) {
		return;
	}

	rvParticleTemplate* pt = st->GetParticleTemplate();
	if (!pt || !pt->GetMaterial()) {
		return;
	}

	idVec3 size(16.0f, 16.0f, 0.0f);
	idVec3 rotate(vec3_origin);

	if (rvParticle* sample = SpawnParticle(effect, st, time, vec3_origin, mat3_identity)) {
		idVec4 tint;
		sample->GetSpawnInfo(tint, size, rotate);
	}

	// Keep stock decal projection winding texcoords so renderer-side texture-axis
	// generation remains valid.
	static const idVec3 decalWinding[4] = {
		idVec3(1.0f, 1.0f, 0.0f),
		idVec3(-1.0f, 1.0f, 0.0f),
		idVec3(-1.0f, -1.0f, 0.0f),
		idVec3(1.0f, -1.0f, 0.0f)
	};

	const int decalAxis = idMath::ClampInt(0, 2, st->mDecalAxis);
	const idVec3 origin = effect->GetCurrentOrigin();
	const idMat3 effectAxis = effect->GetCurrentAxis();
	// Impact effects carry the contact normal on the selected axis. The decal
	// projector builds its clipping volume from a winding that faces the hit
	// surface, so flip the outward contact normal before handing it to the
	// renderer.
	idVec3 normal = -effectAxis[decalAxis];
	if (normal.LengthSqr() <= 1e-8f) {
		return;
	}
	normal.NormalizeFast();

	idMat3 axis;
	idMat3 tangent;
	axis[2] = normal;
	axis[2].NormalVectors(tangent[0], tangent[1]);

	float s = 0.0f;
	float c = 1.0f;
	idMath::SinCos16(rotate.x, s, c);
	axis[0] = tangent[0] * c + tangent[1] * -s;
	axis[1] = tangent[0] * -s + tangent[1] * -c;

	// The decal's half-width is the sampled size's x; the projection volume stays a
	// shallow 8 units whatever the size, so large scorches don't reach unrelated
	// nearby surfaces.
	const float decalSize = size.x;
	if (!(decalSize > BSE_TIME_EPSILON)) {
		return;
	}
	const float projectionDepth = 8.0f;

	const idVec3 windingOrigin = origin + normal * projectionDepth;
	idFixedWinding winding;
	winding.Clear();
	winding += idVec5(windingOrigin + axis[0] * (decalWinding[0].x * decalSize) + axis[1] * (decalWinding[0].y * decalSize), idVec2(1.0f, 1.0f));
	winding += idVec5(windingOrigin + axis[0] * (decalWinding[1].x * decalSize) + axis[1] * (decalWinding[1].y * decalSize), idVec2(0.0f, 1.0f));
	winding += idVec5(windingOrigin + axis[0] * (decalWinding[2].x * decalSize) + axis[1] * (decalWinding[2].y * decalSize), idVec2(0.0f, 0.0f));
	winding += idVec5(windingOrigin + axis[0] * (decalWinding[3].x * decalSize) + axis[1] * (decalWinding[3].y * decalSize), idVec2(1.0f, 0.0f));

	const idVec3 projectionOrigin = origin - normal * projectionDepth;
	const int startTimeMs = static_cast<int>(time * 1000.0f);
	renderWorld->ProjectDecalOntoWorld(
		winding,
		projectionOrigin,
		true,
		projectionDepth,
		pt->GetMaterial(),
		startTimeMs);
}

bool rvSegment::GetLocked(void) {
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	return st ? st->GetLocked() : false;
}

void rvSegment::Handle(rvBSE* effect, float time) {
	rvSegmentTemplate* st = (rvSegmentTemplate*)mEffectDecl->GetSegmentTemplate(mSegmentTemplateHandle);
	if (!st || time < mSegStartTime) {
		return;
	}

	switch (st->mSegType) {
	case SEG_EMITTER:
	case SEG_SPAWNER:
		if (effect->GetEndOriginChanged()) {
			RefreshParticles(effect, st);
		}
		break;
	case SEG_SOUND:
		effect->UpdateSoundEmitter(st, this);
		break;
	case SEG_LIGHT:
		if (st->GetEnabled()) {
			HandleLight(effect, st, time);
		}
		break;
	default:
		break;
	}
}

bool rvSegment::Active() {
	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st || !st->GetEnabled() || !st->GetHasParticles()) {
		return false;
	}
	return mUsedHead != NULL;
}

void rvSegment::InitLight(rvBSE* effect, rvSegmentTemplate* st, float time) {
	// Only a freshly spawned light is set up; initialising a live one again would
	// orphan its render light.
	if (!effect || !st || mUsedHead) {
		return;
	}
	SpawnParticle(effect, st, time);
	if (mUsedHead) {
		mUsedHead->InitLight(effect, st, time);
		mActiveCount = 1;
	}
}

bool rvSegment::HandleLight(rvBSE* effect, rvSegmentTemplate* st, float time) {
	if (!effect || !st || !st->GetEnabled()) {
		return false;
	}
	// Stock behavior: light particles are spawned by the segment start event
	// (Check/InitLight). Once expired, do not auto-respawn until the next cycle.
	if (!mUsedHead) {
		return false;
	}

	const bool infinite = st->GetInfiniteDuration() || st->GetSoundLooping();
	const bool presented = mUsedHead->PresentLight(effect, st->GetParticleTemplate(), time, infinite);

	if (!infinite && mUsedHead && mUsedHead->GetEndTime() - BSE_TIME_EPSILON <= time) {
		rvParticle* expired = mUsedHead;
		expired->Destroy();
		if (mFreeHead == expired) {
			expired->SetNext(NULL);
		}
		else {
			expired->SetNext(mFreeHead);
			mFreeHead = expired;
		}
		expired->SetPrev(NULL);
		mUsedHead = NULL;
		mUsedTail = NULL;
		mUsedCount = 0;
		mActiveCount = 0;
		return false;
	}

	return presented;
}

void rvSegment::ClearSurface(rvBSE* effect, idRenderModel* model) {
	if (!model || mSurfaceIndex < 0 || mSurfaceIndex >= model->NumSurfaces()) {
		return;
	}

	srfTriangles_t* tri = model->Surface(mSurfaceIndex)->geometry;
	if (tri) {
		if (tri->ambientCache != NULL || tri->shadowCache != NULL || tri->indexCache != NULL) {
			model->FreeVertexCache();
		}
		tri->numVerts = 0;
		tri->numIndexes = 0;
	}

	if (GetHasMotionTrail() && mSurfaceIndex + 1 < model->NumSurfaces()) {
		srfTriangles_t* trailTri = model->Surface(mSurfaceIndex + 1)->geometry;
		if (trailTri) {
			if (trailTri->ambientCache != NULL || trailTri->shadowCache != NULL || trailTri->indexCache != NULL) {
				model->FreeVertexCache();
			}
			trailTri->numVerts = 0;
			trailTri->numIndexes = 0;
		}
	}
}

void rvSegment::RenderTrail(rvBSE* effect, const renderEffect_s* owner, idRenderModel* model, float time) {
	if (!GetHasMotionTrail()) {
		return;
	}
	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st) {
		return;
	}
	rvParticleTemplate* pt = st->GetParticleTemplate();
	if (!pt || pt->GetTrailType() != TRAIL_MOTION) {
		return;
	}
	RenderMotion(effect, owner, model, pt, time);
}

void rvSegment::Render(rvBSE* effect, const renderEffect_s* owner, idRenderModel* model, float time) {
	if (!effect || !owner || !model) {
		return;
	}

	rvSegmentTemplate* st = GetSegmentTemplate();
	if (!st || !st->GetEnabled() || !st->GetHasParticles() || st->DetailCull()) {
		return;
	}

	rvParticleTemplate* pt = st->GetParticleTemplate();
	if (!pt || pt->GetType() != mParticleType) {
		return;
	}
	if (mSurfaceIndex < 0 || mSurfaceIndex >= model->NumSurfaces()) {
		AllocateSurface(effect, model);
		if (mSurfaceIndex < 0 || mSurfaceIndex >= model->NumSurfaces()) {
			return;
		}
	}

	srfTriangles_t* tri = model->Surface(mSurfaceIndex)->geometry;
	if (!tri) {
		return;
	}

	// Electricity spends the per-particle budget once per bolt, so its surface grows to the
	// live bolt total (retail sizes it from this every frame, up to a megabyte of vertices).
	if (mParticleType == PTYPE_ELECTRICITY) {
		int bolts = 0;
		for (rvParticle* p = mUsedHead; p; p = p->GetNext()) {
			bolts += static_cast<rvElectricityParticle*>(p)->GetNumBolts();
		}
		const int verts = BSE_ClampGeometryCapacity(4, 16384, static_cast<int64_t>(bolts) * pt->GetVertexCount());
		const int indexes = BSE_ClampGeometryCapacity(6, 3 * 16384, static_cast<int64_t>(bolts) * pt->GetIndexCount());
		if (verts > tri->numAllocedVerts || indexes > tri->numAllocedIndices) {
			srfTriangles_t* grown = model->AllocSurfaceTriangles(Max(verts, tri->numAllocedVerts), Max(indexes, tri->numAllocedIndices));
			if (grown) {
				model->FreeSurfaceTriangles(tri);
				const_cast<modelSurface_t*>(model->Surface(mSurfaceIndex))->geometry = grown;
				tri = grown;
			}
		}
	}

	const int maxVerts = tri->numAllocedVerts > 0 ? tri->numAllocedVerts : 0;
	const int maxIndexes = tri->numAllocedIndices > 0 ? tri->numAllocedIndices : 0;
	if (maxVerts <= 0 || maxIndexes <= 0) {
		return;
	}
	tri->numVerts = 0;
	tri->numIndexes = 0;
	if (!mUsedHead) {
		return;
	}

	idMat3 view;
	const idMat3 ownerAxisTranspose = owner->axis.Transpose();
	view[1] = ownerAxisTranspose * effect->GetViewAxis()[1];
	view[2] = ownerAxisTranspose * effect->GetViewAxis()[2];
	view[0] = ownerAxisTranspose * (effect->GetViewOrg() - owner->origin);

	int rendered = 0;
	const int particleType = mParticleType;
	const bool linkedStrip = (particleType == PTYPE_LINKED || particleType == PTYPE_ORIENTEDLINKED);
	const bool depthSort = st->GetDepthSort() && !linkedStrip;
	const bool inverseOrder = st->GetInverseDrawOrder();
	const int prefetchBytes = bse_particlePrefetch.GetBool() ? BSE_ParticleTypeSize(mParticleType) : 0;
	const bool infiniteDuration = st->GetInfiniteDuration();
	const bool hasBurnTrail = (pt->GetTrailType() == TRAIL_BURN);
	const int requiredVerts = pt->GetVertexCount();
	const int baseRequiredIndexes = pt->GetIndexCount();

	auto renderParticle = [&](rvParticle* p, const idVec3* preEvaluatedPos = NULL) -> bool {
		if (!p) {
			return false;
		}
		if (infiniteDuration) {
			// Vanilla behavior keeps looping segment particles renderable by
			// continuously pushing end-time forward each frame.
			p->ExtendLife(time + 1.0f);
		}

		const int requiredIndexes = (linkedStrip && tri->numVerts == 0) ? 0 : baseRequiredIndexes;

		if (requiredVerts < 0 || requiredIndexes < 0 ||
			tri->numVerts < 0 || tri->numIndexes < 0 ||
			tri->numVerts > maxVerts || requiredVerts > maxVerts - tri->numVerts ||
			tri->numIndexes > maxIndexes || requiredIndexes > maxIndexes - tri->numIndexes) {
			return false;
		}

		bool drew = false;
		switch (particleType) {
		case PTYPE_SPRITE:
			drew = static_cast<rvSpriteParticle*>(p)->rvSpriteParticle::Render(effect, pt, view, tri, time, 1.0f, preEvaluatedPos);
			break;
		case PTYPE_LINE:
			drew = static_cast<rvLineParticle*>(p)->rvLineParticle::Render(effect, pt, view, tri, time, 1.0f, preEvaluatedPos);
			break;
		case PTYPE_ORIENTED:
			drew = static_cast<rvOrientedParticle*>(p)->rvOrientedParticle::Render(effect, pt, view, tri, time, 1.0f, preEvaluatedPos);
			break;
		case PTYPE_LINKED:
			drew = static_cast<rvLinkedParticle*>(p)->rvLinkedParticle::Render(effect, pt, view, tri, time, 1.0f, preEvaluatedPos);
			break;
		default:
			drew = p->Render(effect, pt, view, tri, time, 1.0f, preEvaluatedPos);
			break;
		}
		if (drew) {
			++rendered;
			if (hasBurnTrail) {
				p->RenderBurnTrail(effect, pt, view, tri, time);
			}
		}
		return true;
	};

	if (!depthSort && !inverseOrder) {
		for (rvParticle* p = mUsedHead; p; p = p->GetNext()) {
			// One ahead: following the next particle's link to fetch two ahead
			// waits on that link and measured slower.
			if (prefetchBytes > 0 && p->GetNext()) {
				BSE_PrefetchBytes(p->GetNext(), prefetchBytes);
			}
			if (!renderParticle(p)) {
				break;
			}
		}
	}
	else if (!depthSort && inverseOrder) {
		for (rvParticle* p = mUsedTail; p; p = p->GetPrev()) {
			if (prefetchBytes > 0 && p->GetPrev()) {
				BSE_PrefetchBytes(p->GetPrev(), prefetchBytes);
			}
			if (!renderParticle(p)) {
				break;
			}
		}
	}
	else {
		struct SortedDrawParticle {
			rvParticle* particle;
			float distance;
			std::size_t sequence;
			idVec3 pos;
		};
		static thread_local std::vector<SortedDrawParticle> drawList;
		drawList.clear();
		if (mUsedCount > 0) {
			drawList.reserve(static_cast<size_t>(mUsedCount));
		}
		for (rvParticle* p = mUsedHead; p; p = p->GetNext()) {
			if (prefetchBytes > 0 && p->GetNext()) {
				BSE_PrefetchBytes(p->GetNext(), prefetchBytes);
			}
			idVec3 pos;
			p->EvaluatePosition(effect, pt, pos, time);
			drawList.push_back({p, (pos - view[0]).LengthSqr(), drawList.size(), pos});
		}
		const int drawCount = static_cast<int>(drawList.size());

		if (drawCount > 1) {
			openq4::bse::SortParticleDepth(drawList.data(), drawCount);
		}

		if (inverseOrder) {
			for (int i = drawCount - 1; i >= 0; --i) {
				if (prefetchBytes > 0 && i >= 2) {
					BSE_PrefetchBytes(drawList[i - 2].particle, prefetchBytes);
				}
				if (!renderParticle(drawList[i].particle, &drawList[i].pos)) {
					break;
				}
			}
		}
		else {
			for (int i = 0; i < drawCount; ++i) {
				if (prefetchBytes > 0 && i + 2 < drawCount) {
					BSE_PrefetchBytes(drawList[i + 2].particle, prefetchBytes);
				}
				if (!renderParticle(drawList[i].particle, &drawList[i].pos)) {
					break;
				}
			}
		}
	}
	BSE_BoundTriSurf(tri);
	BSE_AddRendered(rendered);
}

