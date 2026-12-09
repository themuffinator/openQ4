// Copyright (C) 2026 DarkMatter Productions
//

#include "../idlib/precompiled.h"
#pragma hdrstop

#include "tr_local.h"
#include "RenderWorld_local.h"
#include "RayTracingScene.h"
#include "../sound/sound.h"

#include <algorithm>
#include <chrono>
#include <vector>

static const int RT_SCENE_MAX_EXTRA_SURFS = 4096;
static const int RT_SCENE_MAX_EXTRA_LIGHTS = 256;
static const int RT_SCENE_MAX_AREAS = 256;

static bool R_RT_ExtractSkyImage( const idMaterial *material, idImage *&outCube, float outColor[ 3 ] ) {
	if ( material == NULL ) {
		return false;
	}
	const int numStages = material->GetNumStages();
	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *stage = material->GetStage( s );
		if ( stage == NULL ) {
			continue;
		}
		if ( stage->texture.image != NULL && ( stage->texture.texgen == TG_SKYBOX_CUBE || stage->texture.texgen == TG_WOBBLESKY_CUBE ) ) {
			outCube = stage->texture.image;
			outColor[ 0 ] = outColor[ 1 ] = outColor[ 2 ] = 1.0f;
			return true;
		}
	}
	return false;
}

// Reusable CPU staging vectors to avoid exponential R_FrameAlloc doubling/copying.
static std::vector<rtSceneSurf_t>	rtScratchExtraSurfs;
static std::vector<rtSceneLight_t>	rtScratchExtraLights;

bool R_RayTracing_IsActiveInFrontEnd( void ) {
	return r_rayTracing.GetInteger() > 0 && r_rayTracingAvailable.GetBool() && !r_rtForceFallback.GetBool();
}

static void R_RT_AppendExtraSurf( rtSceneSet_t *set, const rtSceneSurf_t &surf ) {
	(void)set;
	if ( static_cast<int>( rtScratchExtraSurfs.size() ) >= RT_SCENE_MAX_EXTRA_SURFS ) {
		return;
	}
	rtScratchExtraSurfs.push_back( surf );
}

static void R_RT_AppendExtraLight( rtSceneSet_t *set, const rtSceneLight_t &light ) {
	(void)set;
	if ( static_cast<int>( rtScratchExtraLights.size() ) >= RT_SCENE_MAX_EXTRA_LIGHTS ) {
		return;
	}
	rtScratchExtraLights.push_back( light );
}

static ID_INLINE idSoundEmitter *R_RT_GetSoundEmitter( int soundEmitterHandle ) {
	if ( soundEmitterHandle == 0 || soundSystem == NULL ) {
		return NULL;
	}
	return soundSystem->EmitterForIndex( SOUNDWORLD_GAME, soundEmitterHandle );
}

static const float *R_RT_EvalMaterialRegs( const viewDef_t *viewDef, const idMaterial *material,
		const float shaderParms[ MAX_ENTITY_SHADER_PARMS ], int soundEmitterHandle ) {
	if ( material == NULL ) {
		return NULL;
	}
	if ( material->ConstantRegisters() != NULL ) {
		return material->ConstantRegisters();
	}
	const int numRegs = material->GetNumRegisters();
	if ( numRegs <= 0 ) {
		return NULL;
	}
	float *regs = (float *)R_FrameAlloc( numRegs * sizeof( float ) );
	float localParms[ MAX_ENTITY_SHADER_PARMS ];
	for ( int i = 0; i < MAX_ENTITY_SHADER_PARMS; ++i ) {
		localParms[ i ] = shaderParms != NULL ? shaderParms[ i ] : 1.0f;
	}
	material->EvaluateRegisters( regs, localParms, viewDef, R_RT_GetSoundEmitter( soundEmitterHandle ) );
	return regs;
}

static float R_RT_EstimateLightEnergy( const idMaterial *lightShader, const float *regs ) {
	if ( lightShader == NULL || regs == NULL ) {
		return 1.0f;
	}
	float peak = 0.0f;
	const int numStages = lightShader->GetNumStages();
	for ( int s = 0; s < numStages; ++s ) {
		const shaderStage_t *stage = lightShader->GetStage( s );
		if ( stage == NULL ) {
			continue;
		}
		if ( regs[ stage->conditionRegister ] == 0.0f ) {
			continue;
		}
		const float r = Max( 0.0f, regs[ stage->color.registers[ 0 ] ] );
		const float g = Max( 0.0f, regs[ stage->color.registers[ 1 ] ] );
		const float b = Max( 0.0f, regs[ stage->color.registers[ 2 ] ] );
		const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
		if ( lum > peak ) {
			peak = lum;
		}
	}
	return peak;
}

// A view-drawn surface: the entity it belongs to and its geometry.
struct rtDrawnSurfKey_t {
	int							entityIndex;
	const srfTriangles_t *		tri;
	bool operator<( const rtDrawnSurfKey_t &o ) const {
		return entityIndex != o.entityIndex ? entityIndex < o.entityIndex : tri < o.tri;
	}
};

/*
=================
R_RT_AppendEntitySurfaces

Adds an entity's surfaces to the scene set. drawnKeys, when given, holds the
surfaces the view already draws; those reach the ray-tracing scene from the
view's draw list, and only the rest are added here.
=================
*/
static void R_RT_AppendEntitySurfaces( const viewDef_t *viewDef, rtSceneSet_t *set, const idRenderEntityLocal *def,
		idRenderModel *model, bool isDynamic, const std::vector<rtDrawnSurfKey_t> *drawnKeys ) {
	const bool isWorldStatic = !isDynamic && def->parms.hModel != NULL
		&& idStr::Icmpn( def->parms.hModel->Name(), "_area", 5 ) == 0;
	const int numSurfs = model->NumSurfaces();
	for ( int s = 0; s < numSurfs; ++s ) {
		const modelSurface_t *ms = model->Surface( s );
		if ( ms == NULL || ms->geometry == NULL ) {
			continue;
		}
		if ( ms->id >= 0 && ms->id < 32
				&& ( static_cast<unsigned int>( def->parms.suppressSurfaceMask ) & ( 1u << ms->id ) ) != 0 ) {
			continue;
		}
		srfTriangles_t *tri = ms->geometry;
		if ( tri->numIndexes <= 0 || tri->numVerts <= 0 ) {
			continue;
		}
		if ( drawnKeys != NULL ) {
			const rtDrawnSurfKey_t key = { def->index, tri };
			if ( std::binary_search( drawnKeys->begin(), drawnKeys->end(), key ) ) {
				continue;
			}
		}

		const idMaterial *shader = R_RemapShaderBySkin( ms->shader, def->parms.customSkin, def->parms.customShader );
		R_GlobalShaderOverride( &shader );
		if ( shader == NULL ) {
			continue;
		}
		const bool isDrawn = shader->IsDrawn();
		// Invisible shadow-proxy brushes (`textures/common/shadow`, `shadow2`) are
		// not drawn (`!IsDrawn()`), yet cast shadows in classic Quake 4 across 25+
		// stock maps (e.g. airdefense2's overhead 45-degree girder/hood blockers).
		// Keep them in the RT scene as shadow-only casters invisible to primary,
		// reflection, GI and AO rays (RT-07).
		const bool isShadowOnly = !isDrawn && !def->parms.noShadow && shader->SurfaceCastsShadow();
		if ( !isDrawn && !isShadowOnly ) {
			continue;
		}
		// Any deforming surface on a visible entity (including DFRM_TURB) is
		// already emitted by the view's draw list with its deformed geometry;
		// skipping it when drawnKeys != NULL avoids coplanar TLAS duplication.
		// Off-screen entities pass drawnKeys == NULL and still retain DFRM_TURB
		// animated water/lava so reflections and indirect bounces see them.
		const deform_t deform = shader->Deform();
		if ( drawnKeys != NULL && isDrawn && deform != DFRM_NONE ) {
			continue;
		}
		if ( isDrawn && !set->hasSky && R_RT_ExtractSkyImage( shader, set->skyCubeImage, set->skyColor ) ) {
			set->hasSky = true;
		}
		// P3 CPU optimization: skip surfaces that addSurfaceToScene will discard BEFORE
		// touching vertex caches or evaluating material registers.
		if ( shader->IsPortalSky() || shader->GetSort() >= SS_POST_PROCESS ) {
			continue;
		}
		if ( !isShadowOnly && ( shader->GetSort() == SS_DECAL || deform == DFRM_SPRITE
				|| deform == DFRM_RECTSPRITE || deform == DFRM_TUBE
				|| deform == DFRM_PARTICLE || deform == DFRM_PARTICLE2 || deform == DFRM_FLARE
				|| shader->TestMaterialFlag( MF_SKY )
				|| shader->Texgen() == TG_SKYBOX_CUBE || shader->Texgen() == TG_WOBBLESKY_CUBE ) ) {
			continue;
		}
		if ( isShadowOnly && ( def->parms.noShadow || !shader->SurfaceCastsShadow() ) ) {
			continue;
		}

		// Ensure packed MD5R or static vertex data is readable by the backend.
		if ( R_TriHasPrimBatchMesh( tri ) ) {
			if ( !R_CreatePackedSurfaceFrameCaches( tri, false, true ) ) {
				continue;
			}
		} else if ( tri->verts == NULL || tri->indexes == NULL ) {
			continue;
		}

		if ( tri->ambientCache != NULL ) {
			R_TouchVertexCache( tri->ambientCache );
		}
		if ( tri->indexCache != NULL ) {
			R_TouchVertexCache( tri->indexCache );
		}

		rtSceneSurf_t rec;
		memset( &rec, 0, sizeof( rec ) );
		rec.tri = tri;
		rec.material = shader;
		rec.shaderRegisters = isShadowOnly ? NULL : R_RT_EvalMaterialRegs( viewDef, shader, def->parms.shaderParms, def->parms.referenceSoundHandle );
		memcpy( rec.modelMatrix, def->modelMatrix, sizeof( rec.modelMatrix ) );
		rec.entityIndex = def->index;
		rec.suppressSurfaceInViewID = def->parms.suppressSurfaceInViewID;
		rec.allowSurfaceInViewID = def->parms.allowSurfaceInViewID;
		rec.suppressShadowInViewID = def->parms.suppressShadowInViewID;
		rec.noShadows = def->parms.noShadow || !shader->SurfaceCastsShadow();
		rec.noSelfShadow = def->parms.noSelfShadow || shader->TestMaterialFlag( MF_NOSELFSHADOW );
		rec.weaponDepthHack = def->parms.weaponDepthHackInViewID != 0
				&& def->parms.weaponDepthHackInViewID == viewDef->renderView.viewID;
		rec.isDynamic = isDynamic;
		rec.isWorldStatic = isWorldStatic;
		rec.isSurfaceGui = false;
		rec.isShadowOnly = isShadowOnly;
		rec.geoKey = reinterpret_cast<uintptr_t>( tri );
		R_RT_AppendExtraSurf( set, rec );
	}
}

void R_RayTracing_BuildSceneSet( viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return;
	}
	viewDef->rtSceneSet = NULL;

	if ( !R_RayTracing_IsActiveInFrontEnd() ) {
		return;
	}
	if ( viewDef->viewEntitys == NULL || viewDef->renderWorld == NULL ) {
		return;
	}
	// Portal-sky, independent GUI renderDefs, mirrors/remote/xray subviews, and
	// Stereo/VR Eye 1 (which reuses Eye 0's shared per-frame TLAS) do not need
	// a separate beyond-view scene set.
	if ( viewDef->isSubview || viewDef->isXraySubview
		|| ( viewDef->renderFlags & ( RF_PORTAL_SKY | RF_INDEPENDENT_VIEW ) ) != 0 ) {
		return;
	}
	static int lastEye0FrameCount = -1;
	static const idRenderWorld *lastEye0World = NULL;
	const int vrEye = R_VR_FrontEndEye();
	if ( vrEye == 1 && lastEye0FrameCount == tr.frameCount && lastEye0World == viewDef->renderWorld ) {
		return;
	}
	if ( vrEye <= 0 ) {
		lastEye0FrameCount = tr.frameCount;
		lastEye0World = viewDef->renderWorld;
	}

	const auto buildStart = std::chrono::steady_clock::now();

	rtScratchExtraSurfs.clear();
	rtScratchExtraLights.clear();
	if ( rtScratchExtraSurfs.capacity() < 512 ) {
		rtScratchExtraSurfs.reserve( 512 );
	}
	if ( rtScratchExtraLights.capacity() < 64 ) {
		rtScratchExtraLights.reserve( 64 );
	}

	rtSceneSet_t *set = (rtSceneSet_t *)R_ClearedFrameAlloc( sizeof( rtSceneSet_t ) );
	set->skyColor[ 0 ] = 0.08f;
	set->skyColor[ 1 ] = 0.10f;
	set->skyColor[ 2 ] = 0.14f;

	idRenderWorldLocal *world = static_cast<idRenderWorldLocal *>( viewDef->renderWorld );
	const idVec3 camOrigin = viewDef->renderView.vieworg;
	const float maxRadius = idMath::ClampFloat( 256.0f, 8192.0f, r_rtSceneRadius.GetFloat() );
	const float maxRadiusSq = maxRadius * maxRadius;
	const int maxPortalDepth = idMath::ClampInt( 0, 8, r_rtMaxPortalDepth.GetInteger() );

	// Scan visible view drawSurfs first for skybox cubemap & portal-sky discovery.
	for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
		const drawSurf_t *ds = viewDef->drawSurfs[ i ];
		if ( ds == NULL || ds->material == NULL ) {
			continue;
		}
		if ( !set->hasPortalSky && ds->material->IsPortalSky() ) {
			set->hasPortalSky = true;
		}
		if ( !set->hasSky && R_RT_ExtractSkyImage( ds->material, set->skyCubeImage, set->skyColor ) ) {
			set->hasSky = true;
		}
		if ( set->hasSky && set->hasPortalSky ) {
			break;
		}
	}

	// Collect entity indices already instantiated in this view so off-screen
	// expansion does not duplicate visible entities or touch their viewEntities.
	// Use reusable scratch vectors to avoid per-frame heap allocations.
	const int maxEntities = world->entityDefs.Num();
	const int maxLights = world->lightDefs.Num();
	static std::vector<byte> entitySeen;
	static std::vector<byte> lightSeen;
	static std::vector<byte> areaVisited;
	entitySeen.assign( static_cast<size_t>( Max( 1, maxEntities ) ), 0 );
	lightSeen.assign( static_cast<size_t>( Max( 1, maxLights ) ), 0 );

	for ( const viewEntity_t *ve = viewDef->viewEntitys; ve != NULL; ve = ve->next ) {
		if ( ve->entityDef != NULL && ve->entityDef->index >= 0 && ve->entityDef->index < maxEntities ) {
			entitySeen[ ve->entityDef->index ] = 1;
		}
	}

	// Accumulate Rule 6 light calibration stats from active view lights.
	float directEnergySum = 0.0f;
	float ambientEnergySum = 0.0f;
	for ( const viewLight_t *vl = viewDef->viewLights; vl != NULL; vl = vl->next ) {
		if ( vl->lightDef != NULL && vl->lightDef->index >= 0 && vl->lightDef->index < maxLights ) {
			lightSeen[ vl->lightDef->index ] = 1;
		}
		if ( vl->lightShader == NULL || vl->lightShader->IsFogLight() || vl->lightShader->IsBlendLight() ) {
			continue;
		}
		const float e = R_RT_EstimateLightEnergy( vl->lightShader, vl->shaderRegisters );
		if ( e <= 1e-4f ) {
			continue;
		}
		set->totalSampledLights++;
		if ( vl->lightShader->IsAmbientLight() ) {
			ambientEnergySum += e;
		} else {
			directEnergySum += e;
		}
	}

	// Every entity in the view, its undrawn surfaces included. Classic brings an
	// entity into the view when it casts a shadow into it, and a visible world
	// area draws only the surfaces inside the view frustum, yet the ray-tracing
	// scene took only the drawn surfaces: the overhead rocks, roofs and walls a
	// sun shadows the view with were missing (RT-07), and the off-screen walk
	// below skips these entities as already instantiated.
	{
		static std::vector<rtDrawnSurfKey_t> drawnKeys;
		static std::vector<byte> entityDrawn;
		drawnKeys.clear();
		entityDrawn.assign( static_cast<size_t>( Max( 1, maxEntities ) ), 0 );
		for ( int i = 0; i < viewDef->numDrawSurfs; ++i ) {
			const drawSurf_t *ds = viewDef->drawSurfs[ i ];
			if ( ds == NULL || ds->geo == NULL || ds->space == NULL || ds->space->entityDef == NULL ) {
				continue;
			}
			const int entityIndex = ds->space->entityDef->index;
			const rtDrawnSurfKey_t key = { entityIndex, ds->geo };
			drawnKeys.push_back( key );
			if ( entityIndex >= 0 && entityIndex < maxEntities ) {
				entityDrawn[ entityIndex ] = 1;
			}
		}
		std::sort( drawnKeys.begin(), drawnKeys.end() );
		for ( const viewEntity_t *ve = viewDef->viewEntitys; ve != NULL; ve = ve->next ) {
			const idRenderEntityLocal *def = ve->entityDef;
			if ( def == NULL || def->index < 0 || def->index >= maxEntities || def->parms.hModel == NULL ) {
				continue;
			}
			idRenderModel *model = def->parms.hModel;
			bool isDynamic = false;
			if ( model->IsDynamicModel() != DM_STATIC ) {
				// The view instantiated it already; never instantiate one here.
				// A drawn animated surface can be a per-view skinned copy that
				// no key matches, so only a shadow-only animated caster, with
				// nothing drawn, is added.
				if ( def->cachedDynamicModel == NULL || entityDrawn[ def->index ] != 0 ) {
					continue;
				}
				model = def->cachedDynamicModel;
				isDynamic = true;
			}
			R_RT_AppendEntitySurfaces( viewDef, set, def, model, isDynamic, &drawnKeys );
		}
	}

	// BFS across portal areas from camera area (and any already-visible areas)
	// bounded by r_rtMaxPortalDepth and r_rtSceneRadius.
	const int numAreas = world->numPortalAreas;
	if ( numAreas > 0 && world->portalAreas != NULL ) {
		areaVisited.assign( static_cast<size_t>( numAreas ), 0 );
		int queueArea[ RT_SCENE_MAX_AREAS ];
		int queueDepth[ RT_SCENE_MAX_AREAS ];
		int qHead = 0, qTail = 0;

		auto enqueueArea = [&]( int area, int depth ) {
			if ( area < 0 || area >= numAreas || areaVisited[ area ] != 0 || qTail >= RT_SCENE_MAX_AREAS ) {
				return;
			}
			areaVisited[ area ] = 1;
			queueArea[ qTail ] = area;
			queueDepth[ qTail ] = depth;
			++qTail;
		};

		int startArea = viewDef->areaNum;
		if ( startArea < 0 || startArea >= numAreas ) {
			startArea = world->PointInArea( camOrigin );
		}
		if ( startArea >= 0 && startArea < numAreas ) {
			enqueueArea( startArea, 0 );
		}
		if ( viewDef->visibleAreas != NULL ) {
			for ( int a = 0; a < numAreas; ++a ) {
				if ( viewDef->visibleAreas[ a ] ) {
					enqueueArea( a, 0 );
				}
			}
		}

		while ( qHead < qTail ) {
			const int areaIdx = queueArea[ qHead ];
			const int depth = queueDepth[ qHead ];
			++qHead;

			const portalArea_t &area = world->portalAreas[ areaIdx ];

			// Walk portals into connected areas if within portal depth and distance.
			if ( depth < maxPortalDepth ) {
				for ( const portal_t *p = area.portals; p != NULL; p = p->next ) {
					if ( p->doublePortal != NULL && ( p->doublePortal->blockingBits & PS_BLOCK_VIEW ) != 0 ) {
						continue;
					}
					const int nextArea = p->intoArea;
					if ( nextArea < 0 || nextArea >= numAreas || areaVisited[ nextArea ] != 0 ) {
						continue;
					}
					if ( p->w != NULL && p->w->GetNumPoints() > 0 ) {
						const idVec3 center = p->w->GetCenter();
						if ( ( center - camOrigin ).LengthSqr() > maxRadiusSq ) {
							continue;
						}
					}
					enqueueArea( nextArea, depth + 1 );
				}
			}

			// Collect off-screen entities in this area.
			for ( const areaReference_t *ref = area.entityRefs.areaNext; ref != &area.entityRefs; ref = ref->areaNext ) {
				idRenderEntityLocal *def = ref->entity;
				if ( def == NULL || def->index < 0 || def->index >= maxEntities ) {
					continue;
				}
				if ( entitySeen[ def->index ] != 0 ) {
					continue;
				}
				entitySeen[ def->index ] = 1;

				// Distance cull against entity world bounds.
				if ( !def->referenceBounds.IsCleared() ) {
					const idVec3 center = def->parms.origin + def->referenceBounds.GetCenter() * def->parms.axis;
					const float radius = def->referenceBounds.GetRadius();
					if ( ( center - camOrigin ).Length() - radius > maxRadius ) {
						continue;
					}
				}

				idRenderModel *model = def->parms.hModel;
				if ( model == NULL ) {
					continue;
				}

				bool isDynamic = false;
				const dynamicModel_t dmType = model->IsDynamicModel();
				if ( dmType != DM_STATIC ) {
					// Reuse already-cached dynamic model snapshot or safely instantiate
					// without running game entity callbacks that could mutate game state.
					if ( def->cachedDynamicModel != NULL ) {
						model = def->cachedDynamicModel;
						isDynamic = true;
					} else if ( def->parms.callback == NULL && dmType == DM_CACHED ) {
						idRenderModel *inst = R_EntityDefDynamicModel( def );
						if ( inst == NULL ) {
							continue;
						}
						model = inst;
						isDynamic = true;
					} else {
						continue;
					}
				}

				set->offscreenEntityCount++;
				R_RT_AppendEntitySurfaces( viewDef, set, def, model, isDynamic, NULL );
			}

			// Collect off-screen lights in nearby areas so reflections and indirect
			// bounces behind the camera stay lit.
			for ( const areaReference_t *ref = area.lightRefs.areaNext; ref != &area.lightRefs; ref = ref->areaNext ) {
				idRenderLightLocal *ldef = ref->light;
				if ( ldef == NULL || ldef->index < 0 || ldef->index >= maxLights ) {
					continue;
				}
				if ( lightSeen[ ldef->index ] != 0 ) {
					continue;
				}
				lightSeen[ ldef->index ] = 1;

				const idMaterial *lshader = ldef->lightShader;
				if ( lshader == NULL || lshader->IsFogLight() || lshader->IsBlendLight() ) {
					continue;
				}
				if ( ldef->parms.suppressLightInViewID != 0 && ldef->parms.suppressLightInViewID == viewDef->renderView.viewID ) {
					continue;
				}
				if ( ldef->parms.allowLightInViewID != 0 && ldef->parms.allowLightInViewID != viewDef->renderView.viewID ) {
					continue;
				}
				float dist = 0.0f;
				if ( ldef->frustumTris != NULL && !ldef->frustumTris->bounds.IsCleared() ) {
					dist = ldef->frustumTris->bounds.ShortestDistance( camOrigin );
				} else if ( !ldef->parms.parallel ) {
					const float reach = Max( ldef->parms.lightRadius.x, Max( ldef->parms.lightRadius.y, ldef->parms.lightRadius.z ) );
					dist = ( ldef->globalLightOrigin - camOrigin ).Length() - reach;
				}
				if ( dist > maxRadius ) {
					continue;
				}

				const float *lregs = R_RT_EvalMaterialRegs( viewDef, lshader, ldef->parms.shaderParms, ldef->parms.referenceSoundHandle );
				const float e = R_RT_EstimateLightEnergy( lshader, lregs );
				if ( e > 1e-4f ) {
					set->totalSampledLights++;
					if ( lshader->IsAmbientLight() ) {
						ambientEnergySum += e;
					} else {
						directEnergySum += e;
					}
				}

				rtSceneLight_t lrec = {};
				lrec.globalLightOrigin = ldef->globalLightOrigin;
				if ( ldef->parms.parallel ) {
					idVec3 dir = ldef->globalLightOrigin - ldef->parms.origin;
					if ( dir.LengthSqr() > 1e-6f ) {
						dir.Normalize();
					} else {
						dir.Set( 0.0f, 0.0f, 1.0f );
					}
					lrec.globalLightOrigin = dir;
				}
				lrec.lightRadius = ldef->parms.lightRadius;
				for ( int p = 0; p < 4; ++p ) {
					lrec.lightProject[ p ] = ldef->lightProject[ p ];
				}
				lrec.lightShader = lshader;
				lrec.shaderRegisters = lregs;
				lrec.falloffImage = ldef->falloffImage;
				lrec.pointLight = ldef->parms.pointLight;
				lrec.parallel = ldef->parms.parallel;
				lrec.noShadows = ldef->parms.noShadows || !lshader->LightCastsShadows();
				lrec.ambient = lshader->IsAmbientLight();
				lrec.areaNum = areaIdx;
				lrec.lightDefIndex = ldef->index;
				R_RT_AppendExtraLight( set, lrec );
			}
		}
		set->visitedAreaCount = qTail;
	}

	// Commit staged arrays with one exact-size R_FrameAlloc each.
	if ( !rtScratchExtraSurfs.empty() ) {
		const int n = static_cast<int>( rtScratchExtraSurfs.size() );
		set->extraSurfs = (rtSceneSurf_t *)R_FrameAlloc( n * sizeof( rtSceneSurf_t ) );
		memcpy( set->extraSurfs, rtScratchExtraSurfs.data(), n * sizeof( rtSceneSurf_t ) );
		set->numExtraSurfs = n;
		set->maxExtraSurfs = n;
	}
	if ( !rtScratchExtraLights.empty() ) {
		const int n = static_cast<int>( rtScratchExtraLights.size() );
		set->extraLights = (rtSceneLight_t *)R_FrameAlloc( n * sizeof( rtSceneLight_t ) );
		memcpy( set->extraLights, rtScratchExtraLights.data(), n * sizeof( rtSceneLight_t ) );
		set->numExtraLights = n;
		set->maxExtraLights = n;
	}

	// Derive Rule 6 automatic map light statistics.
	set->medianLightEnergy = 1.0f;
	const float totalEnergy = directEnergySum + ambientEnergySum;
	set->ambientEnergyRatio = totalEnergy > 1e-4f ? ( ambientEnergySum / totalEnergy ) : 0.0f;

	const auto buildEnd = std::chrono::steady_clock::now();
	set->cpuBuildMsec = static_cast<float>(
		std::chrono::duration_cast<std::chrono::microseconds>( buildEnd - buildStart ).count() ) * 0.001f;

	viewDef->rtSceneSet = set;
}
