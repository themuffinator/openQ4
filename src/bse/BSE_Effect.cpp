// BSE_Effect.cpp
//




#include "../idlib/precompiled.h"
#if defined(_MSC_VER)
#pragma hdrstop
#endif

#include "BSE_Envelope.h"
#include "BSE_Particle.h"
#include "BSE.h"
#include "BSE_SpawnDomains.h"

#include "../renderer/Model_local.h"
#include "../renderer/tr_local.h"
#include "../sound/sound.h"
//#include "../renderer/RenderCommon.h"

static bool BSE_IsOrthonormalAxis(const idMat3& a) {
	return idMath::Fabs(a[0].LengthSqr() - 1.0f) < 1e-4f
		&& idMath::Fabs(a[1].LengthSqr() - 1.0f) < 1e-4f
		&& idMath::Fabs(a[2].LengthSqr() - 1.0f) < 1e-4f
		&& idMath::Fabs(a[0] * a[1]) < 1e-4f
		&& idMath::Fabs(a[0] * a[2]) < 1e-4f
		&& idMath::Fabs(a[1] * a[2]) < 1e-4f;
}

void rvBSE::Init(const rvDeclEffect* declEffect, renderEffect_s* parms, float time)
{
	if (declEffect == NULL || parms == NULL) {
		return;
	}
	mStartTime = parms->startTime;
	mDeclEffect = declEffect;
	mLastTime = time;
	mFlags = 0;
	mDuration = 0.0f;
	mAttenuation = 1.0f;
	mCost = 0.0f;
	mMaterialColor.Set(1.0f, 1.0f, 1.0f);
	mValidFrames = 0;
	mViewOrg.Zero();
	mViewAxis.Identity();
	mOriginDistanceToCamera = 0.0f;
	mShortestDistanceToCamera = 0.0f;
	mForcePush = false;
	mLastSoundEmitterValid = false;
	mLastSoundOrigin.Zero();
	mLastSoundVelocity.Zero();
	mLastSoundVolume = 0.0f;
	mLastSoundFreqShift = 1.0f;

	const float size = declEffect->mSize;
	mCurrentLocalBounds[0].Set(-size, -size, -size);
	mCurrentLocalBounds[1].Set(size, size, size);
	mLastRenderBounds = mCurrentLocalBounds;
	mGrownRenderBounds.Clear();

	mOriginalOrigin = parms->origin;
	mOriginalEndOrigin.Zero();
	mOriginalAxis = parms->axis;
	if (!BSE_IsOrthonormalAxis(mOriginalAxis)) {
		SetFlag(true, EFLAG_AXIS_ROTATED);
	}

	if (parms->hasEndOrigin) {
		SetHasEndOrigin(true);
		mOriginalEndOrigin = parms->endOrigin;
		mCurrentEndOrigin = parms->endOrigin;
	}
	else {
		mCurrentEndOrigin.Zero();
	}

	mCurrentTime = time;
	mCurrentOrigin = mOriginalOrigin;
	mCurrentVelocity.Zero();
	mCurrentWorldBounds.Clear();
	mCurrentWorldBounds.AddPoint(mCurrentOrigin + mCurrentLocalBounds[0]);
	mCurrentWorldBounds.AddPoint(mCurrentOrigin + mCurrentLocalBounds[1]);

	// The owner's looping and ambient state are fixed for the effect's life.
	SetLooping(parms->loop);
	SetFlag(parms->ambient, EFLAG_AMBIENT);
	UpdateFromOwner(parms, time, true);
	mReferenceSoundHandle = parms->referenceSoundHandle;
	UpdateSegments(time);
}

float rvBSE::GetAttenuation(rvSegmentTemplate* st) const
{
	double result; // st7
	float sta; // [esp+4h] [ebp+4h]
	float stb; // [esp+4h] [ebp+4h]
	float stc; // [esp+4h] [ebp+4h]
	float std; // [esp+4h] [ebp+4h]

	result = 0.0;
	if (st->mAttenuation.x <= 0.0 && st->mAttenuation.y <= 0.0)
		return this->mAttenuation;
	sta = st->mAttenuation.x + 1.0;
	if (sta > (double)this->mShortestDistanceToCamera)
		return this->mAttenuation;
	stb = st->mAttenuation.y - 1.0;
	if (stb >= (double)this->mShortestDistanceToCamera)
	{
		stc = (this->mShortestDistanceToCamera - st->mAttenuation.x) / (st->mAttenuation.y - st->mAttenuation.x);
		std = (1.0 - stc) * this->mAttenuation;
		result = std;
	}
	return result;
}

float rvBSE::GetOriginAttenuation(rvSegmentTemplate* st) const
{
	float result = 0.0f;

	if (st->mAttenuation.x <= 0.0f && st->mAttenuation.y <= 0.0f) {
		return st->mScale * mAttenuation;
	}

	if (st->mAttenuation.x + 1.0f > mOriginDistanceToCamera) {
		return st->mScale * mAttenuation;
	}

	if (st->mAttenuation.y - 1.0f >= mOriginDistanceToCamera) {
		const float lerp = (mOriginDistanceToCamera - st->mAttenuation.x) / (st->mAttenuation.y - st->mAttenuation.x);
		result = (1.0f - lerp) * st->mScale * mAttenuation;
	}

	return result;
}

void rvBSE::UpdateSoundEmitter(rvSegmentTemplate* st, rvSegment* seg)
{
	idSoundEmitter* referenceSound = GetReferenceSound();
	if (!st || !seg || !referenceSound) {
		return;
	}

	if (GetStopped()) {
		// Stop looping sounds when the owning effect is stopped.
		if (st->GetSoundLooping() && seg->GetSoundPlaying()) {
			referenceSound->StopSound(static_cast<s_channelType>(seg->mSegmentTemplateHandle + SCHANNEL_ONE));
			seg->SetSoundPlaying(false);
		}
		return;
	}

	if (mLastSoundEmitterValid &&
		mLastSoundOrigin == mCurrentOrigin &&
		mLastSoundVelocity == mCurrentVelocity &&
		mLastSoundVolume == seg->mSoundVolume &&
		mLastSoundFreqShift == seg->mFreqShift) {
		return;
	}
	mLastSoundEmitterValid = true;
	mLastSoundOrigin = mCurrentOrigin;
	mLastSoundVelocity = mCurrentVelocity;
	mLastSoundVolume = seg->mSoundVolume;
	mLastSoundFreqShift = seg->mFreqShift;

	soundShaderParms_t parms = {};
	parms.volume = seg->mSoundVolume;
	parms.frequencyShift = seg->mFreqShift;

	// Keep the emitter spatialized at the current effect origin so sound
	// tracks moving/attached effects correctly.
	referenceSound->UpdateEmitter(mCurrentOrigin, mCurrentVelocity, 0, &parms);
}
const idVec3 rvBSE::GetInterpolatedOffset(float time) const
{
	idVec3 result; // eax
	float v5; // [esp+0h] [ebp-18h]
	float v6; // [esp+4h] [ebp-14h]
	float v7; // [esp+8h] [ebp-10h]
	float v8; // [esp+Ch] [ebp-Ch]
	float v9; // [esp+10h] [ebp-8h]
	float v10; // [esp+14h] [ebp-4h]
	float deltaTime; // [esp+1Ch] [ebp+4h]
	float deltaTimea; // [esp+1Ch] [ebp+4h]

	result.z = 0.0;
	result.y = 0.0;
	result.x = 0.0;
	deltaTime = this->mCurrentTime - this->mLastTime;
	if (deltaTime >= 0.0020000001)
	{
		deltaTimea = 1.0 - (time - this->mLastTime) / deltaTime;
		v5 = this->mCurrentOrigin.x - this->mLastOrigin.x;
		v6 = this->mCurrentOrigin.y - this->mLastOrigin.y;
		v7 = this->mCurrentOrigin.z - this->mLastOrigin.z;
		v8 = v5 * deltaTimea;
		v9 = v6 * deltaTimea;
		v10 = deltaTimea * v7;
		result.x = v8;
		result.y = v9;
		result.z = v10;
	}
	return result;
}

void rvBSE::SetDuration(float time)
{
	double v2; // st7

	v2 = time;
	if (time < 0.0)
	{
		v2 = this->mDeclEffect->mMinDuration;
	LABEL_3:
		this->mDuration = v2;
		return;
	}
	if (this->mDuration < v2)
		goto LABEL_3;
}

const char* rvBSE::GetDeclName()
{
	if (!mDeclEffect || !mDeclEffect->base) {
		return "<unknown>";
	}
	return mDeclEffect->base->GetName();
}

idSoundEmitter* rvBSE::GetReferenceSound(void) const
{
	if (mReferenceSoundHandle <= 0 || !soundSystem) {
		return NULL;
	}
	return soundSystem->EmitterForIndex(SOUNDWORLD_GAME, mReferenceSoundHandle);
}

void rvBSE::UpdateAttenuation()
{
	if (!game || (this->mDeclEffect->mFlags & ETFLAG_ATTENUATES) == 0) {
		return;
	}

	idVec3 viewOrigin;
	idMat3 viewAxis;
	game->GetPlayerView(viewOrigin, viewAxis);

	const float originDistance = (mCurrentOrigin - viewOrigin).LengthFast();
	mOriginDistanceToCamera = idMath::ClampFloat(1.0f, 131072.0f, originDistance);

	// Match vanilla BSE attenuation space conversion (uses current axis here).
	const idVec3 localView = mCurrentAxis * (viewOrigin - mCurrentOrigin);
	const float shortest = mCurrentLocalBounds.ShortestDistance(localView);
	mShortestDistanceToCamera = idMath::ClampFloat(1.0f, 131072.0f, shortest);
}

void rvBSE::LoopInstant(float time)
{
	if (0.0f == mDuration && mDeclEffect) {
		const float step = mDeclEffect->mMaxDuration + 0.5f;
		mStartTime += step;
		if (step > BSE_TIME_EPSILON && (time - mStartTime) > 2.0f * step) {
			mStartTime += static_cast<float>(floor(static_cast<double>(time - mStartTime) / static_cast<double>(step)) * static_cast<double>(step));
		}
		for (int i = 0; i < mSegments.Num(); ++i) {
			mSegments[i].ResetTime(this, mStartTime);
		}
		if (bse_debug.GetInteger() == 2) {
			common->Printf("BSE: Looping duration: %g\n", step);
		}
		++mDeclEffect->mLoopCount;
	}
}

void rvBSE::LoopLooping(float time)
{
	if (0.0f != mDuration) {
		const float step = mDuration;
		mStartTime += step;
		if (step > BSE_TIME_EPSILON && (time - mStartTime) > 2.0f * step) {
			mStartTime += static_cast<float>(floor(static_cast<double>(time - mStartTime) / static_cast<double>(step)) * static_cast<double>(step));
		}
		mDuration = 0.0f;
		for (int i = 0; i < mSegments.Num(); ++i) {
			mSegments[i].ResetTime(this, mStartTime);
		}
		if (bse_debug.GetInteger() == 2) {
			common->Printf("BSE: Looping duration: %g\n", step);
		}

		if (mDeclEffect) {
			++mDeclEffect->mLoopCount;
		}
	}
}
bool rvBSE::Service(renderEffect_t* parms, float ownerTime, float presentationTime, bool spawn, bool& forcePush)
{
	renderEffect_s* v5; // ebp
	int v7; // edi
	int v8; // ebx
	int v9; // edi
	char v10; // bl
	int v11; // ebp
	bool v12; // zf
	float spawna; // [esp+24h] [ebp+Ch]
	float spawnb; // [esp+24h] [ebp+Ch]
	float spawnc; // [esp+24h] [ebp+Ch]
	float spawnd; // [esp+24h] [ebp+Ch]

	v5 = parms;
	// Keep owner interpolation keyed to authoritative snapshot time while the
	// particle runtime/lifetime advances on the current presentation frame.
	UpdateFromOwner(parms, ownerTime, 0);
	UpdateAttenuation();
	if (spawn)
	{
		v7 = 0;
		if (this->mSegments.Num() > 0)
		{
			v8 = 0;
			do
			{
				spawna = 0.0f;
				mSegments[v8].Check(this, ownerTime, spawna);
				++v7;
				++v8;
			} while (v7 < this->mSegments.Num());
		}
	}
	if ((this->mFlags & 8) == 0 && parms->loop)
	{
		spawnb = this->mDuration + this->mStartTime;
		if (spawnb < (double)presentationTime)
			LoopLooping(presentationTime);
	}
	v9 = 0;
	v10 = 0;
	if (this->mSegments.Num() > 0)
	{
		v11 = 0;
		do
		{
			if (mSegments[v11].UpdateParticles(this, presentationTime))
				v10 = 1;
			++v9;
			++v11;
		} while (v9 < this->mSegments.Num());
		v5 = parms;
	}
	this->mFlags &= 0xFFFFFFFB;
	forcePush = this->mForcePush;
	v12 = (this->mFlags & 8) == 0;
	this->mForcePush = 0;
	if (!v12)
		return v10 == 0;
	if (v5->loop)
	{
		spawnc = this->mDuration + this->mStartTime;
		if (spawnc < (double)presentationTime)
			LoopInstant(presentationTime);
		if (v5->loop)
			return 0;
	}
	spawnd = this->mDuration + this->mStartTime;
	return spawnd < (double)presentationTime;
}

float rvBSE::EvaluateCost(int segment)
{
	if (!mDeclEffect) {
		mCost = 0.0f;
		return mCost;
	}
	// Each segment is costed by its own template at its own live count.
	if (segment >= 0) {
		if (segment >= mSegments.Num()) {
			mCost = 0.0f;
			return mCost;
		}
		mCost = mDeclEffect->EvaluateCost(mSegments[segment].mActiveCount, mSegments[segment].mSegmentTemplateHandle);
		return mCost;
	}
	mCost = 0.0f;
	for (int i = 0; i < mSegments.Num(); ++i) {
		mCost += mDeclEffect->EvaluateCost(mSegments[i].mActiveCount, mSegments[i].mSegmentTemplateHandle);
	}
	return mCost;
}

void rvBSE::InitModel(idRenderModel* model)
{
	int v3; // edi
	int v4; // ebx

	v3 = 0;
	if (this->mSegments.Num() > 0)
	{
		v4 = 0;
		do
		{
			mSegments[v4].AllocateSurface(this, model);
			++v3;
			++v4;
		} while (v3 < this->mSegments.Num());
	}
}

idRenderModel* rvBSE::Render(idRenderModel* model, const struct renderEffect_s* owner, const struct viewDef_s* view)
{
	if (!bse_render.GetInteger() || !owner || !view) {
		if (model) {
			renderModelManager->FreeModel(model);
		}
		return NULL;
	}

	// virtual type discrimination, not dynamic_cast: the model may be
	// allocated by the renderer module, whose idRenderModelStatic typeinfo
	// is not linkable from the engine; every operation below goes through
	// the idRenderModel interface
	idRenderModel* renderModel = model;
	if (renderModel && renderModel->IsDynamicModel() != DM_STATIC) {
		renderModelManager->FreeModel(renderModel);
		renderModel = NULL;
	}

	if (!renderModel) {
		bool anyActive = false;
		for (int i = 0; i < mSegments.Num(); ++i) {
			if (mSegments[i].Active()) {
				anyActive = true;
				break;
			}
		}
		if (!anyActive) {
			if (bse_debug.GetInteger() || bse_showBounds.GetBool()) {
				idBounds emptyBounds;
				emptyBounds.Zero();
				DisplayDebugInfo(owner, view, emptyBounds);
			}
			return NULL;
		}
		renderModel = renderModelManager->AllocModel();
		if (!renderModel) {
			common->Warning("^4BSE:^1 Unable to allocate runtime model for effect '%s'", mDeclEffect ? mDeclEffect->GetName() : "<unknown>");
			return NULL;
		}
		renderModel->InitEmpty("_bse_runtime");
		InitModel(renderModel);
	}

	mViewAxis = view->renderView.viewaxis;
	mViewOrg = view->renderView.vieworg;

	float time = view->floatTime;
	const bool prefetch = bse_particlePrefetch.GetBool();
	if (prefetch && mSegments.Num() > 0 && mSegments[0].mUsedHead) {
		BSE_PrefetchBytes(mSegments[0].mUsedHead, BSE_ParticleTypeSize(mSegments[0].mParticleType));
	}
	for (int i = 0; i < mSegments.Num(); ++i) {
		// openQ4: start fetching the next segment's first particle; a segment's own
		// loop can only prefetch from the second particle on.
		if (prefetch && i + 1 < mSegments.Num() && mSegments[i + 1].mUsedHead) {
			BSE_PrefetchBytes(mSegments[i + 1].mUsedHead, BSE_ParticleTypeSize(mSegments[i + 1].mParticleType));
		}
		const bool active = mSegments[i].Active();

		mSegments[i].ClearSurface(this, renderModel);
		if (active) {
			mSegments[i].Render(this, owner, renderModel, time);
			if (mSegments[i].GetHasMotionTrail()) {
				mSegments[i].RenderTrail(this, owner, renderModel, time);
			}
		}
	}

	// BSE runtime geometry is rebuilt every frame and includes strip-like particle
	// topology that can intentionally share points. Avoid full static-surface cleanup
	// here and only update per-surface/model bounds for culling.
	idBounds modelBounds;
	modelBounds.Clear();
	bool hasBounds = false;
	for (int i = 0; i < renderModel->NumSurfaces(); ++i) {
		const modelSurface_t* surf = renderModel->Surface(i);
		if (!surf || !surf->geometry) {
			continue;
		}

		srfTriangles_t* tri = surf->geometry;
		if (tri->numVerts <= 0 || tri->numIndexes <= 0) {
			tri->bounds.Clear();
			continue;
		}

		// rvSegment::Render and RenderMotion bound a surface as the last thing
		// they do to it, and ClearSurface left every other one empty (skipped
		// above), so tri->bounds is current; walking the vertices again here
		// bounded every particle surface twice per view.
		if (!hasBounds) {
			modelBounds = tri->bounds;
			hasBounds = true;
		}
		else {
			modelBounds.AddBounds(tri->bounds);
		}
	}

	if (!hasBounds) {
		modelBounds.Zero();
	}
	renderModel->SetBounds(modelBounds);
	DisplayDebugInfo(owner, view, modelBounds);
	mLastRenderBounds = modelBounds;
	mGrownRenderBounds = mLastRenderBounds;
	mGrownRenderBounds.ExpandSelf(20.0f);
	mForcePush = true;
	return renderModel;
}

/*
================
rvBSE::DemoParticleLayout

Starts a scratch copy of the effect exactly as a played one starts, without its
sounds, and reports which segments allocated particles of which type: the
segments a retail render demo's effect state lists particles for.
================
*/
void rvBSE::DemoParticleLayout(const rvDeclEffect* declEffect, const renderEffect_s& parms, float time, idList<int>& layout)
{
	layout.Clear();
	if (declEffect == NULL) {
		return;
	}
	renderEffect_s scratchParms = parms;
	scratchParms.referenceSoundHandle = 0;
	scratchParms.declEffect = declEffect;
	rvBSE scratch;
	scratch.Init(declEffect, &scratchParms, time);
	layout.SetNum(scratch.mSegments.Num());
	for (int i = 0; i < scratch.mSegments.Num(); ++i) {
		const rvSegment& segment = scratch.mSegments[i];
		layout[i] = segment.mParticles != NULL ? segment.mParticleType : -1;
	}
	scratch.Destroy();
}

void rvBSE::Destroy()
{
	// The reference sound emitter belongs to the owner, which keeps it across effect
	// restarts and frees it itself, so its sounds are left alone here.
	mSegments.Clear();
	mReferenceSoundHandle = -1;
	mLastSoundEmitterValid = false;
}


void rvBSE::UpdateSegments(float time)
{
	int v3; // ebx
	int v14; // esi
	int v15; // edi
	int v16; // esi
	int v17; // edi
	int v18; // esi
	int v19; // edi
	v3 = this->mDeclEffect->mSegmentTemplates.Num();
	mSegments.Clear();
	if (v3 > 0)
	{
		mSegments.SetNum(v3);
	}
	v14 = 0;
	//this->mSegments.num = v3; // Not sure why this gets set twice? compiler optimization gone wrong?
	if (v3 > 0)
	{
		v15 = 0;
		do
			mSegments[v15++].Init(this, this->mDeclEffect, v14++, time);
		while (v14 < this->mSegments.Num());
	}
	v16 = 0;
	if (this->mSegments.Num() > 0)
	{
		v17 = 0;
		do
		{
			mSegments[v17].CalcCounts(this, time);
			++v16;
			++v17;
		} while (v16 < this->mSegments.Num());
	}
	v18 = 0;
	if (this->mSegments.Num() > 0)
	{
		v19 = 0;
		do
		{

			mSegments[v19].InitParticles(this);
			++v18;
			++v19;
		} while (v18 < this->mSegments.Num());
	}

	// A looping map effect starts with two loops of history behind it, so it is
	// already in full flow when first seen: the first service back-fills the
	// particles those loops would have emitted.
	if (GetLooping() && GetAmbient() && mDuration != 0.0f) {
		if (mDuration > 0.0f) {
			const double gap = static_cast<double>(time) - 2.0 * static_cast<double>(mDuration) - static_cast<double>(mStartTime);
			if (gap > 0.0) {
				const double wholeLoops = floor(gap / static_cast<double>(mDuration));
				if (wholeLoops > 1.0) {
					const float bulkShift = static_cast<float>((wholeLoops - 1.0) * static_cast<double>(mDuration));
					mStartTime += bulkShift;
					for (int i = 0; i < mSegments.Num(); ++i) {
						mSegments[i].AdvanceBy(bulkShift);
					}
				}
				while (time - 2.0f * mDuration > mStartTime) {
					const float prevStart = mStartTime;
					mStartTime += mDuration;
					for (int i = 0; i < mSegments.Num(); ++i) {
						mSegments[i].Advance(this);
					}
					if (mStartTime <= prevStart) {
						break;
					}
				}
			}
		}
		mCurrentTime -= 2.0f * mDuration;
		mStartTime -= 2.0f * mDuration;
		for (int i = 0; i < mSegments.Num(); ++i) {
			mSegments[i].Rewind(this);
		}
	}
}


void rvBSE::DisplayDebugInfo(const struct renderEffect_s* parms, const struct viewDef_s* view, idBounds& bounds) {
	if (!parms || !view || !view->renderWorld) {
		return;
	}
	const int debugLevel = bse_debug.GetInteger();
	if (!debugLevel && !bse_showBounds.GetBool()) {
		return;
	}

	idRenderWorld* rw = view->renderWorld;

	// Keep level-1 debug useful for logging without polluting gameplay visuals.
	// Level 2 enables heavy on-screen BSE overlays.
	if (debugLevel >= 2) {
		const char* effectName = "<unknown>";
		if (mDeclEffect && mDeclEffect->base) {
			effectName = mDeclEffect->base->GetName();
		}

		idStr txt = va(
			"(%g) (size %g) (bri %g)\n%s",
			mCost,
			mDeclEffect ? mDeclEffect->mSize : 0.0f,
			parms->shaderParms[6],
			effectName);

		rw->DebugAxis(parms->origin, parms->axis);
		rw->DrawText(txt.c_str(), parms->origin, 14.0f, colorCyan, view->renderView.viewaxis, 1, 0);
	}

	if (!bse_showBounds.GetBool()) {
		return;
	}

	const idBox renderBox(bounds, parms->origin, parms->axis);
	rw->DebugBox(colorGreen, renderBox);

	rw->DebugBounds(colorBlue, mCurrentWorldBounds, vec3_origin);

	if (!mCurrentLocalBounds.Contains(bounds)) {
		rw->DebugBox(colorRed, renderBox);
	}
}

void rvBSE::UpdateFromOwner(renderEffect_s* parms, float time, bool init)
{
	mLastTime = mCurrentTime;
	mLastOrigin = mCurrentOrigin;

	mCurrentTime = time;
	mCurrentOrigin = parms->origin;
	mCurrentAxis = parms->axis;
	mCurrentAxisTransposed = mCurrentAxis.Transpose();
	if (!init) {
		if (mCurrentOrigin != mOriginalOrigin) {
			SetFlag(true, EFLAG_ORIGIN_MOVED);
		}
		if (mCurrentAxis != mOriginalAxis) {
			SetFlag(true, EFLAG_AXIS_ROTATED);
		}
	}

	const float dt = mCurrentTime - mLastTime;
	if (dt > 0.002f) {
		mCurrentVelocity = (mCurrentOrigin - mLastOrigin) * (1.0f / dt);
	}
	// Vanilla keeps the last valid owner velocity when multiple updates land
	// on the same timestamp; avoid zeroing in that case.

	mGravity = parms->gravity;
	mGravityDir = mGravity;
	const float gravityLengthSqr = mGravityDir.LengthSqr();
	if (gravityLengthSqr > 0.0f) {
		mGravityDir *= idMath::InvSqrt(gravityLengthSqr);
	}

	SetOrientateIdentity((mDeclEffect->mFlags & ETFLAG_ORIENTATE_IDENTITY) != 0);
	// Child, impact and timeout effects only play while the owner is in an area
	// connected to the player.
	SetFlag(parms->inConnectedArea, EFLAG_IN_CONNECTED_AREA);
	SetHasEndOrigin(parms->hasEndOrigin);

	const idVec3 halfSize(mDeclEffect->mSize, mDeclEffect->mSize, mDeclEffect->mSize);

	// Locked-only effects move all active elements with the owner, so rebuild
	// their world bounds around the current endpoints instead of inflating the
	// culling AABB across every point the owner ever visited.
	if ((mDeclEffect->mFlags & ETFLAG_HAS_UNLOCKED_PARTICLES) == 0) {
		mCurrentWorldBounds.Clear();
	}

	mCurrentWorldBounds.AddPoint(mCurrentOrigin + halfSize);
	mCurrentWorldBounds.AddPoint(mCurrentOrigin - halfSize);

	if (GetHasEndOrigin() && (mDeclEffect->mFlags & ETFLAG_USES_ENDORIGIN) != 0) {
		const bool endOriginChanged = init || parms->endOrigin != mCurrentEndOrigin || mCurrentOrigin != mLastOrigin;
		mCurrentEndOrigin = parms->endOrigin;
		mCurrentWorldBounds.AddPoint(mCurrentEndOrigin + halfSize);
		mCurrentWorldBounds.AddPoint(mCurrentEndOrigin - halfSize);
		SetEndOriginChanged(endOriginChanged);
	}
	else {
		mCurrentEndOrigin = parms->endOrigin;
		SetEndOriginChanged(false);
	}

	// Transform world AABB into local space via center + |M| * extents
	// (column-major idMat3 * idVec3: out[k] = m[0][k]*v.x + m[1][k]*v.y + m[2][k]*v.z).
	const idVec3 worldCenter = (mCurrentWorldBounds[0] + mCurrentWorldBounds[1]) * 0.5f;
	const idVec3 worldExtents = (mCurrentWorldBounds[1] - mCurrentWorldBounds[0]) * 0.5f;
	const idVec3 localCenter = mCurrentAxisTransposed * (worldCenter - mCurrentOrigin);
	const idMat3 &m = mCurrentAxisTransposed;
	const idVec3 localExtents(
		idMath::Fabs(m[0][0]) * worldExtents.x + idMath::Fabs(m[1][0]) * worldExtents.y + idMath::Fabs(m[2][0]) * worldExtents.z,
		idMath::Fabs(m[0][1]) * worldExtents.x + idMath::Fabs(m[1][1]) * worldExtents.y + idMath::Fabs(m[2][1]) * worldExtents.z,
		idMath::Fabs(m[0][2]) * worldExtents.x + idMath::Fabs(m[1][2]) * worldExtents.y + idMath::Fabs(m[2][2]) * worldExtents.z);
	mCurrentLocalBounds[0] = localCenter - localExtents;
	mCurrentLocalBounds[1] = localCenter + localExtents;

	mLightningAxis = mCurrentAxis;
	if (GetHasEndOrigin()) {
		idVec3 forward = mCurrentEndOrigin - mCurrentOrigin;
		if (forward.Normalize() > BSE_TIME_EPSILON) {
			idVec3 up = mCurrentAxis[2];
			if (idMath::Fabs(forward * up) > 0.98f) {
				up = mCurrentAxis[1];
			}

			idVec3 right = up.Cross(forward);
			if (right.Normalize() > BSE_TIME_EPSILON) {
				up = forward.Cross(right);
				up.Normalize();
				mLightningAxis[0] = forward;
				mLightningAxis[1] = right;
				mLightningAxis[2] = up;
			}
		}
	}

	mCurrentWindVector.Zero();
	memcpy( mShaderParms, parms->shaderParms, sizeof( mShaderParms ) );
	mTint.Set(parms->shaderParms[0], parms->shaderParms[1], parms->shaderParms[2], parms->shaderParms[3]);
	mBrightness = parms->shaderParms[6];
	const bool zeroRGB = mTint[0] == 0.0f && mTint[1] == 0.0f && mTint[2] == 0.0f;
	if ( zeroRGB && mTint[3] == 0.0f && mBrightness == 0.0f ) {
		mTint = vec4_one;
		mBrightness = 1.0f;
	} else if ( zeroRGB && ( mDeclEffect->mFlags & ETFLAG_USES_MATERIAL_COLOR ) == 0 ) {
		// Legacy callers often patched alpha/brightness onto zeroed renderEffect parms.
		// Ordinary BSE decls expect an unset owner tint to mean white, not black smoke.
		mTint[0] = 1.0f;
		mTint[1] = 1.0f;
		mTint[2] = 1.0f;
	}
	mShaderParms[SHADERPARM_RED] = mTint[0];
	mShaderParms[SHADERPARM_GREEN] = mTint[1];
	mShaderParms[SHADERPARM_BLUE] = mTint[2];
	mShaderParms[SHADERPARM_ALPHA] = mTint[3];
	mShaderParms[SHADERPARM_BRIGHTNESS] = mBrightness;
	mAttenuation = parms->attenuation;
}
