/*
===========================================================================

Doom 3 GPL Source Code
Copyright (C) 1999-2011 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 GPL Source Code (?Doom 3 Source Code?).  

Doom 3 Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/




#include "tr_local.h"
#include "ShadowMapClassification.h"

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
bool R_MD5R_CreateLightTris( const srfTriangles_t &sourceTri, srfTriangles_t *destTri, int &c_backfaced, int &c_distance, const byte *facing, const byte *cullBits, bool includeBackFaces );
#endif

/*
===========================================================================

idInteraction implementation

===========================================================================
*/

// FIXME: use private allocator for srfCullInfo_t

static const double SHADOW_LOD_RANDOM_UNIT = 0.000030518509;
static const double SHADOW_LOD_MAX_FRAME_DELAY = 1000.0;
static const int SHADOW_LOD_RETAIL_RAND_MASK = 0x7fff;

static bool R_SurfaceShaderCreatesLightTris( const idMaterial *surfaceShader, const idMaterial *lightShader ) {
	// Retail Quake 4 uses `noFog` / ReceivesFog() for fog and blend lights
	// instead of the normal lighting-stage contract.
	if ( lightShader->IsFogLight() || lightShader->IsBlendLight() ) {
		return surfaceShader->ReceivesFog();
	}

	return surfaceShader->ReceivesLighting();
}

static bool R_ShouldCreateInteractionShadow( idRenderEntityLocal *entityDef ) {
	// Quake 4 adds a screen-coverage / distance gate on top of the usual
	// light/material shadow eligibility checks. The randomized frame hold keeps
	// crowds from all toggling shadow state on the same frame.
	if ( entityDef == NULL || entityDef->parms.shadowLODDistance < 1.0f || !r_lod_shadows.GetBool() ) {
		return true;
	}

	viewEntity_t *viewEntity = entityDef->viewEntity;
	if ( viewEntity == NULL ) {
		return true;
	}

	// Renderer modules own this clock. The host's idLib::frameNumber is not
	// advanced in their separate copy of idLib.
	if ( entityDef->parms.suppressLOD == 1
		|| entityDef->LODModificationFrame > tr.frameCount
		|| viewEntity->screenCoverage >= r_lod_shadows_percent.GetFloat()
		|| viewEntity->distanceToCamera < entityDef->parms.shadowLODDistance ) {
		if ( entityDef->LODModificationFrame < tr.frameCount ) {
			// Deterministic stand-in for the retail rand(): identical demo
			// playback must drop/hold entity shadows on identical frames, and
			// the per-entity hash still staggers crowds across the hold window.
			const unsigned int hash = ( static_cast<unsigned int>( entityDef->index ) * 2654435761u ) ^ ( static_cast<unsigned int>( tr.frameCount ) * 40503u );
			const int retailRand = static_cast<int>( ( hash >> 8 ) & SHADOW_LOD_RETAIL_RAND_MASK );
			entityDef->LODModificationFrame = tr.frameCount + static_cast<int>( static_cast<double>( retailRand ) * SHADOW_LOD_RANDOM_UNIT * SHADOW_LOD_MAX_FRAME_DELAY );
		}
		return true;
	}

	return false;
}

static bool R_CachedInteractionShadowLODAdmitted( surfaceInteraction_t *sint, idRenderEntityLocal *entityDef ) {
	if ( sint == NULL ) {
		return R_ShouldCreateInteractionShadow( entityDef );
	}
	// Coverage and distance belong to the current view, including subviews in
	// the same frame. A lifetime verdict drops static casters first seen far
	// away even after the camera approaches them.
	if ( !sint->shadowLODDecisionValid || sint->shadowLODDecisionView != tr.viewCount ) {
		sint->shadowLODAdmitted = R_ShouldCreateInteractionShadow( entityDef );
		sint->shadowLODDecisionValid = true;
		sint->shadowLODDecisionView = tr.viewCount;
	}
	return sint->shadowLODAdmitted;
}

static bool R_TranslucentShadowMapMomentsSupportedForLight( const idRenderLightLocal *lightDef ) {
	// The Vulkan backend owns its own moment atlas and answers for itself
	// (vk_ShadowMap.cpp), so stale OpenGL capability state never decides it.
	// Without that tier its translucent shadow casters use binary
	// stencil-parity depth.
	// r_actualRenderApi is CVAR_ROM, set once at renderer-module selection;
	// re-resolve the by-name lookup at most once per frame instead of per call.
	static int cachedApiFrame = -1;
	static bool cachedVulkanApi = false;
	if ( cachedApiFrame != tr.frameCount ) {
		const char *activeRenderApi =
			cvarSystem != NULL
				? cvarSystem->GetCVarString( "r_actualRenderApi" )
				: "";
		cachedVulkanApi = idStr::Icmp( activeRenderApi, "vulkan" ) == 0;
		cachedApiFrame = tr.frameCount;
	}
	if ( cachedVulkanApi ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
		extern bool VK_ShadowMap_TranslucentMomentsAvailable( void );
		return VK_ShadowMap_TranslucentMomentsAvailable();
#else
		return false;
#endif
	}
	return r_shadowMapTranslucentMoments.GetBool() &&
		glConfig.GLSLProgramAvailable &&
		glConfig.maxTextureUnits >= 9 &&
		glConfig.maxTextureImageUnits >= 9 &&
		glConfig.maxDrawBuffers >= 3 &&
		glConfig.maxColorAttachments >= 3 &&
		( lightDef == NULL || !lightDef->parms.pointLight || lightDef->parms.parallel || glConfig.cubeMapAvailable );
}

/*
=================
R_ShadowMapsNeedPerSurfaceStencilVolumes

Optimized prelights combine every static-world caster for a light into one
volume. A partial filtered shadow map needs only S\M as its stencil
supplement, so the combined volume cannot be used without hardening casters
already represented in the map. Keep the stock per-surface volume path for
every backend light that can actually use mapped shadows; stencil-only paths
retain the optimized prelight behavior.
=================
*/
bool R_ShadowMapsNeedPerSurfaceStencilVolumes(
		const idRenderLightLocal *lightDef ) {
	if ( lightDef == NULL || !r_shadows.GetBool() ||
		!r_useShadowMap.GetBool() ) {
		return false;
	}
	// A noDynamicShadows light casts its dmap prelight and nothing else: no
	// interaction of it has shadows (idInteraction::HasShadows), so it has no
	// per-surface volumes and no map casters, and no backend maps it. Treating
	// it as mappable dropped the prelight too and left the light shining
	// through every wall (197 stock lights, most of them in multiplayer maps).
	if ( lightDef->parms.noShadows || lightDef->parms.noDynamicShadows ) {
		return false;
	}
	if ( lightDef->parms.pointLight && !lightDef->parms.parallel &&
		!r_shadowMapPointLights.GetBool() ) {
		return false;
	}
	return true;
}

typedef struct {
	bool				shaderPresent;
	bool				dedicatedCollision;
	materialCoverage_t	coverage;
	bool				surfaceCastsShadow;
	bool				explicitlyDisablesShadows;
	bool				hasGui;
	bool				hasSubview;
} shadowMapMaterialCasterPolicy_t;

static shadowMapMaterialCasterPolicy_t R_ShadowMapMaterialCasterPolicyForShader( const idMaterial *shader ) {
	shadowMapMaterialCasterPolicy_t policy;
	memset( &policy, 0, sizeof( policy ) );
	policy.coverage = MC_BAD;

	if ( shader == NULL ) {
		return policy;
	}

	policy.shaderPresent = true;
	policy.dedicatedCollision = shader->IsDedicatedCollisionSurface();
	policy.coverage = shader->Coverage();
	policy.surfaceCastsShadow = shader->SurfaceCastsShadow();
	policy.explicitlyDisablesShadows = shader->ExplicitlyDisablesShadows();
	policy.hasGui = shader->HasGui();
	policy.hasSubview = shader->HasSubview();
	return policy;
}

static bool R_ShadowMapMaterialPolicyCanCastOpaque( const shadowMapMaterialCasterPolicy_t &policy ) {
	// Shadow maps share interaction ownership and material policy with stencil
	// shadows, but render ambient triangles into depth/moment maps instead of
	// consuming stencil-volume geometry. Perforated materials stay in this path
	// so their alpha-tested stages can be sampled by the shadow caster shader.
	return policy.shaderPresent &&
		!policy.dedicatedCollision &&
		policy.coverage != MC_TRANSLUCENT &&
		policy.surfaceCastsShadow &&
		!policy.hasGui &&
		!policy.hasSubview;
}

static bool R_ShadowMapMaterialPolicyCanCastTranslucent( const shadowMapMaterialCasterPolicy_t &policy ) {
	// Translucent moment casters are opt-in at the light/resource level. The
	// material-side rule is deliberately narrower: GUI and subview surfaces stay
	// excluded, while ordinary translucent effect stages may contribute moments
	// despite the coverage-implied no-shadow default. Authored opt-outs remain.
	return policy.shaderPresent &&
		policy.coverage == MC_TRANSLUCENT &&
		!policy.explicitlyDisablesShadows &&
		!policy.hasGui &&
		!policy.hasSubview;
}

static shadowMapCasterRejectReason_t R_ShadowMapMaterialPolicyRejectReason( const shadowMapMaterialCasterPolicy_t &policy, const bool translucentMomentsEnabled, const bool translucentShadowMapSupported ) {
	if ( !policy.shaderPresent ) {
		return SHADOWMAP_CASTER_REJECT_UNKNOWN;
	}
	if ( policy.dedicatedCollision ) {
		return SHADOWMAP_CASTER_REJECT_DEDICATED_COLLISION;
	}
	if ( policy.hasGui ) {
		return SHADOWMAP_CASTER_REJECT_GUI;
	}
	if ( policy.hasSubview ) {
		return SHADOWMAP_CASTER_REJECT_SUBVIEW;
	}
	if ( policy.explicitlyDisablesShadows ) {
		return SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW;
	}
	if ( policy.coverage == MC_TRANSLUCENT ) {
		if ( !translucentMomentsEnabled ) {
			return SHADOWMAP_CASTER_REJECT_TRANSLUCENT_DISABLED;
		}
		if ( !translucentShadowMapSupported ) {
			return SHADOWMAP_CASTER_REJECT_TRANSLUCENT_UNSUPPORTED;
		}
		return SHADOWMAP_CASTER_REJECT_UNKNOWN;
	}
	if ( !policy.surfaceCastsShadow ) {
		return SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW;
	}
	return SHADOWMAP_CASTER_REJECT_UNKNOWN;
}

static bool R_ShadowMapCasterAdmissionCheck( const char *name, const shadowMapMaterialCasterPolicy_t &policy, const bool expectedOpaque, const bool expectedTranslucent, const shadowMapCasterRejectReason_t expectedDisabledReason, const shadowMapCasterRejectReason_t expectedUnsupportedReason, const shadowMapCasterRejectReason_t expectedSupportedReason ) {
	const bool opaque = R_ShadowMapMaterialPolicyCanCastOpaque( policy );
	const bool translucent = R_ShadowMapMaterialPolicyCanCastTranslucent( policy );
	const shadowMapCasterRejectReason_t disabledReason = R_ShadowMapMaterialPolicyRejectReason( policy, false, false );
	const shadowMapCasterRejectReason_t unsupportedReason = R_ShadowMapMaterialPolicyRejectReason( policy, true, false );
	const shadowMapCasterRejectReason_t supportedReason = R_ShadowMapMaterialPolicyRejectReason( policy, true, true );

	if ( opaque == expectedOpaque
		&& translucent == expectedTranslucent
		&& disabledReason == expectedDisabledReason
		&& unsupportedReason == expectedUnsupportedReason
		&& supportedReason == expectedSupportedReason ) {
		return true;
	}

	common->Printf(
		"ShadowMap caster admission self-test failed: %s opaque=%d/%d translucent=%d/%d reasons(disabled=%d/%d unsupported=%d/%d supported=%d/%d)\n",
		name,
		opaque ? 1 : 0,
		expectedOpaque ? 1 : 0,
		translucent ? 1 : 0,
		expectedTranslucent ? 1 : 0,
		disabledReason,
		expectedDisabledReason,
		unsupportedReason,
		expectedUnsupportedReason,
		supportedReason,
		expectedSupportedReason );
	return false;
}

static bool R_ShadowMapExplicitNoShadowsSelfTest( void );

bool R_ShadowMapCasterAdmissionSelfTest( void ) {
	if ( !R_ShadowMapExplicitNoShadowsSelfTest() ) {
		return false;
	}
	shadowMapMaterialCasterPolicy_t policy;
	memset( &policy, 0, sizeof( policy ) );
	policy.coverage = MC_BAD;

	if ( !R_ShadowMapCasterAdmissionCheck( "null", policy, false, false, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN ) ) {
		return false;
	}

	policy.shaderPresent = true;
	policy.coverage = MC_OPAQUE;
	policy.surfaceCastsShadow = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "opaque", policy, true, false, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN ) ) {
		return false;
	}

	policy.coverage = MC_PERFORATED;
	if ( !R_ShadowMapCasterAdmissionCheck( "perforated", policy, true, false, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN, SHADOWMAP_CASTER_REJECT_UNKNOWN ) ) {
		return false;
	}

	policy.coverage = MC_OPAQUE;
	policy.surfaceCastsShadow = false;
	if ( !R_ShadowMapCasterAdmissionCheck( "surfaceNoShadow", policy, false, false, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW ) ) {
		return false;
	}

	policy.surfaceCastsShadow = true;
	policy.dedicatedCollision = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "dedicatedCollision", policy, false, false, SHADOWMAP_CASTER_REJECT_DEDICATED_COLLISION, SHADOWMAP_CASTER_REJECT_DEDICATED_COLLISION, SHADOWMAP_CASTER_REJECT_DEDICATED_COLLISION ) ) {
		return false;
	}
	policy.dedicatedCollision = false;

	policy.hasGui = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "gui", policy, false, false, SHADOWMAP_CASTER_REJECT_GUI, SHADOWMAP_CASTER_REJECT_GUI, SHADOWMAP_CASTER_REJECT_GUI ) ) {
		return false;
	}
	policy.hasGui = false;

	policy.hasSubview = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "subview", policy, false, false, SHADOWMAP_CASTER_REJECT_SUBVIEW, SHADOWMAP_CASTER_REJECT_SUBVIEW, SHADOWMAP_CASTER_REJECT_SUBVIEW ) ) {
		return false;
	}
	policy.hasSubview = false;

	policy.coverage = MC_TRANSLUCENT;
	policy.surfaceCastsShadow = false;
	if ( !R_ShadowMapCasterAdmissionCheck( "translucent", policy, false, true, SHADOWMAP_CASTER_REJECT_TRANSLUCENT_DISABLED, SHADOWMAP_CASTER_REJECT_TRANSLUCENT_UNSUPPORTED, SHADOWMAP_CASTER_REJECT_UNKNOWN ) ) {
		return false;
	}
	policy.explicitlyDisablesShadows = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "translucentNoShadows", policy, false, false, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW, SHADOWMAP_CASTER_REJECT_SURFACE_NO_SHADOW ) ) {
		return false;
	}
	policy.explicitlyDisablesShadows = false;

	policy.hasGui = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "translucentGui", policy, false, false, SHADOWMAP_CASTER_REJECT_GUI, SHADOWMAP_CASTER_REJECT_GUI, SHADOWMAP_CASTER_REJECT_GUI ) ) {
		return false;
	}
	policy.hasGui = false;

	policy.hasSubview = true;
	if ( !R_ShadowMapCasterAdmissionCheck( "translucentSubview", policy, false, false, SHADOWMAP_CASTER_REJECT_SUBVIEW, SHADOWMAP_CASTER_REJECT_SUBVIEW, SHADOWMAP_CASTER_REJECT_SUBVIEW ) ) {
		return false;
	}

	common->Printf( "ShadowMap caster admission self-test passed\n" );
	return true;
}

static void R_RecordShadowMapLODDecision( viewLight_t *vLight, const materialCoverage_t coverage, const bool translucentCaster, const bool admitted ) {
	if ( vLight == NULL ) {
		return;
	}

	vLight->shadowMapLODTestCount++;
	if ( admitted ) {
		return;
	}

	vLight->shadowMapLODRejectedCount++;
	if ( coverage == MC_PERFORATED ) {
		vLight->shadowMapLODAlphaRejectedCount++;
	}
	if ( translucentCaster || coverage == MC_TRANSLUCENT ) {
		vLight->shadowMapLODTranslucentRejectedCount++;
	}
}

bool R_ShadowMapLODAdmissionSelfTest( void ) {
	viewLight_t vLight;
	memset( &vLight, 0, sizeof( vLight ) );

	R_RecordShadowMapLODDecision( NULL, MC_OPAQUE, false, false );
	R_RecordShadowMapLODDecision( &vLight, MC_OPAQUE, false, true );
	R_RecordShadowMapLODDecision( &vLight, MC_PERFORATED, false, false );
	R_RecordShadowMapLODDecision( &vLight, MC_TRANSLUCENT, true, false );

	if ( vLight.shadowMapLODTestCount != 3
		|| vLight.shadowMapLODRejectedCount != 2
		|| vLight.shadowMapLODAlphaRejectedCount != 1
		|| vLight.shadowMapLODTranslucentRejectedCount != 1 ) {
		common->Printf(
			"ShadowMap LOD admission self-test failed: tests=%d rejected=%d alpha=%d translucent=%d\n",
			vLight.shadowMapLODTestCount,
			vLight.shadowMapLODRejectedCount,
			vLight.shadowMapLODAlphaRejectedCount,
			vLight.shadowMapLODTranslucentRejectedCount );
		return false;
	}

	// A caster rejected at distance must return in a closer view without
	// recreating its interaction or relying on the host's idLib frame clock.
	const int savedFrame = tr.frameCount;
	const int savedView = tr.viewCount;
	const bool savedLOD = r_lod_shadows.GetBool();
	const float savedPercent = r_lod_shadows_percent.GetFloat();
	r_lod_shadows.SetBool( true );
	r_lod_shadows_percent.SetFloat( 0.01f );
	tr.frameCount = 100;
	tr.viewCount = 100;
	idRenderEntityLocal entity;
	viewEntity_t viewEntity;
	memset( &viewEntity, 0, sizeof( viewEntity ) );
	surfaceInteraction_t surface;
	memset( &surface, 0, sizeof( surface ) );
	entity.index = 123;
	entity.parms.shadowLODDistance = 4096.0f;
	entity.viewEntity = &viewEntity;
	viewEntity.distanceToCamera = 1000000.0f;
	const bool farRejected = !R_CachedInteractionShadowLODAdmitted( &surface, &entity );
	tr.viewCount++;
	viewEntity.distanceToCamera = 100.0f;
	const bool nearAdmitted = R_CachedInteractionShadowLODAdmitted( &surface, &entity );
	tr.frameCount++;
	tr.viewCount++;
	viewEntity.distanceToCamera = 1000000.0f;
	const bool holdAdmitted = R_CachedInteractionShadowLODAdmitted( &surface, &entity );
	tr.frameCount = entity.LODModificationFrame + 1;
	tr.viewCount++;
	const bool expiredRejected = !R_CachedInteractionShadowLODAdmitted( &surface, &entity );
	tr.frameCount = savedFrame;
	tr.viewCount = savedView;
	r_lod_shadows.SetBool( savedLOD );
	r_lod_shadows_percent.SetFloat( savedPercent );
	if ( !farRejected || !nearAdmitted || !holdAdmitted || !expiredRejected ) {
		common->Printf( "ShadowMap LOD admission self-test failed: far=%d near=%d hold=%d expired=%d\n",
			farRejected, nearAdmitted, holdAdmitted, expiredRejected );
		return false;
	}

	common->Printf( "ShadowMap LOD admission self-test passed\n" );
	return true;
}

static bool R_ShadowMapShaderCanCastOpaque( const idMaterial *shader ) {
	return R_ShadowMapMaterialPolicyCanCastOpaque( R_ShadowMapMaterialCasterPolicyForShader( shader ) );
}

static bool R_ShadowMapShaderCanCastTranslucent( const idMaterial *shader ) {
	return R_ShadowMapMaterialPolicyCanCastTranslucent( R_ShadowMapMaterialCasterPolicyForShader( shader ) );
}

// Stencil parity: translucent materials that cast stencil volumes today
// (forceShadows, or the default-on r_stencilTranslucentShadows lighting
// class) must not silently lose their shadows when a light renders shadow
// maps. When the opt-in moments tier is unavailable they cast binary depth
// through the opaque caster chain - the same solid occlusion their stencil
// volumes produce in the shipping path.
static bool R_TranslucentStencilCasterEligible( const idMaterial *shader, const bool enabled ) {
	return enabled && shader != NULL && shader->Coverage() == MC_TRANSLUCENT &&
		shader->ReceivesLighting() && !shader->HasGui() && !shader->HasSubview() &&
		!shader->ExplicitlyDisablesShadows();
}

static bool R_ShadowMapShaderCanCastStencilParityTranslucent( const idMaterial *shader ) {
	if ( shader == NULL || shader->IsDedicatedCollisionSurface() || shader->HasGui() || shader->HasSubview() ) {
		return false;
	}
	if ( shader->Coverage() != MC_TRANSLUCENT ) {
		return false;
	}
	return shader->SurfaceCastsShadow() ||
		R_TranslucentStencilCasterEligible( shader, r_stencilTranslucentShadows.GetBool() );
}

static bool R_ShadowMapExplicitNoShadowsSelfTest( void ) {
	static const char *directives[] = {
		"translucent", "translucent noShadows", "translucent DECAL_MACRO",
		"translucent noShadows forceShadows", "translucent forceShadows noShadows"
	};
	for ( int test = 0; test < 5; ++test ) {
		idDecl *decl = declManager->AllocateDecl( DECL_MATERIAL );
		if ( decl == NULL ) {
			return false;
		}
		idMaterial *material = static_cast<idMaterial *>( decl );
		char source[256];
		idStr::snPrintf( source, sizeof( source ),
			"material _shadow_noShadows_selftest { %s { blend diffusemap map _white } }", directives[test] );
		const bool blocked = test == 1 || test == 2;
		const bool ok = material->Parse( source, static_cast<int>( strlen( source ) ) ) &&
			material->Coverage() == MC_TRANSLUCENT &&
			material->TestMaterialFlag( MF_NOSHADOWS ) &&
			material->ExplicitlyDisablesShadows() == blocked &&
			R_TranslucentStencilCasterEligible( material, true ) == !blocked &&
			!R_TranslucentStencilCasterEligible( material, false ) &&
			R_ShadowMapShaderCanCastTranslucent( material ) == !blocked &&
			material->SurfaceCastsShadow() == ( test >= 3 );
		DeclManager_FreeAllocatedDecl( decl );
		if ( !ok ) {
			common->Printf( "ShadowMap explicit noShadows self-test failed: %s\n", directives[test] );
			return false;
		}
	}
	common->Printf( "ShadowMap explicit noShadows self-test passed: 5 parsed material policies\n" );
	return true;
}

static bool R_ShadowMapShaderSpectrumMatchesLight( const idMaterial *shader, const idRenderLightLocal *lightDef ) {
	return shader != NULL &&
		( lightDef == NULL || lightDef->lightShader == NULL || shader->Spectrum() == lightDef->lightShader->Spectrum() );
}

static void R_LinkShadowMapCasterSurf( const drawSurf_t **link, const srfTriangles_t *tri, const viewEntity_t *space,
		const renderEntity_t *renderEntity, const idMaterial *shader, const idScreenRect &scissor ) {
	if ( !space ) {
		space = &tr.viewDef->worldSpace;
	}

	drawSurf_t *drawSurf = (drawSurf_t *)R_FrameAlloc( sizeof( *drawSurf ) );
	drawSurf->geo = tri;
	drawSurf->pbrLightGeo = NULL;
	drawSurf->previousPositionCache = NULL;
	drawSurf->space = space;
	drawSurf->material = shader;
	drawSurf->sort = 0.0f;
	drawSurf->scissorRect = scissor;
	drawSurf->dsFlags = 0;
	drawSurf->dynamicTexCoords = NULL;
	drawSurf->texGenTransformAndViewOrg = NULL;
	drawSurf->decalColorCache = NULL;
	drawSurf->decalColorOffset = 0;
	drawSurf->decalColorStride = 0;
	drawSurf->decalColorStageCount = 0;
	drawSurf->area = NULL;

	drawSurf->shaderRegisters = R_SetupDrawSurfShaderRegisters( space, renderEntity, shader );
	R_FinalizeDrawSurf( drawSurf );

	drawSurf->nextOnLight = *link;
	*link = drawSurf;
}

static void R_TouchShadowMapCache( vertCache_t *cache ) {
	R_TouchVertexCache( cache );
}

static bool R_EnsureShadowMapCasterCaches( srfTriangles_t *casterTris, const idRenderEntityLocal *entityDef ) {
	if ( casterTris == NULL ) {
		return false;
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( casterTris->primBatchMesh != NULL ) {
		return R_CreatePackedSurfaceFrameCaches( casterTris, false, true );
	}
#endif

	if ( ( !casterTris->ambientCache || ( casterTris->tempAmbientCache && casterTris->tempAmbientCacheFrame != tr.frameCount ) )
		&& !R_CreateAmbientCache( casterTris, false ) ) {
		return false;
	}

	if ( !casterTris->indexCache && casterTris->numIndexes > 0 && R_StaticIndexCacheAllowed( entityDef ) ) {
		vertexCache.Alloc(
			casterTris->indexes,
			casterTris->numIndexes * sizeof( casterTris->indexes[0] ),
			&casterTris->indexCache,
			true );
	}

	return casterTris->ambientCache != NULL;
}

static bool R_ShadowMapConservativeCastersEnabled( void ) {
	return r_useShadowMap.GetBool() && r_shadowMapConservativeCasters.GetBool();
}

static bool R_ShadowMapEntityTouchesConnectedArea( const idRenderEntityLocal *entityDef ) {
	if ( entityDef == NULL || tr.viewDef == NULL || tr.viewDef->connectedAreas == NULL ) {
		return true;
	}

	bool sawArea = false;
	for ( const areaReference_t *ref = entityDef->entityRefs; ref != NULL; ref = ref->ownerNext ) {
		if ( ref->area == NULL ) {
			continue;
		}
		sawArea = true;
		const int areaNum = ref->area->areaNum;
		if ( areaNum >= 0 && areaNum < tr.viewDef->renderWorld->NumAreas() && tr.viewDef->connectedAreas[areaNum] ) {
			return true;
		}
	}

	// Entities without area refs are unusual transient cases; keep them conservative.
	return !sawArea;
}

static int R_ShadowMapHashInt( int hash, const int value ) {
	const unsigned int h = static_cast<unsigned int>( hash );
	const unsigned int v = static_cast<unsigned int>( value );
	return static_cast<int>( ( h ^ v ) * 16777619u );
}

static int R_ShadowMapHashString( int hash, const char *value ) {
	return R_ShadowMapHashInt( hash, value != NULL ? idStr::Hash( value ) : 0 );
}

static bool R_ShadowMapCasterIsDynamic( const idRenderEntityLocal *entityDef, const idMaterial *shader ) {
	// Cutout coverage can change through stage conditions, image animation,
	// or texture matrices without an entity update. Keep that depth live while
	// allowing the opaque static scene to remain resident. A cutout whose
	// coverage cannot change that way is as static as its entity
	// (R_ShadowMapCutoutCoverageAnimates) and is cached with it.
	if ( R_ShadowMapCutoutCoverageAnimates( shader ) ) {
		return true;
	}
	if ( entityDef == NULL || entityDef->parms.hModel == NULL ) {
		return true;
	}
	// An entity only defeats static shadow-map caching while it is actually
	// changing: a transform/parms update (lastModifiedFrameNum) or a dynamic
	// model regeneration (dynamicModelFrameCount). Skeletal and AF entities
	// keep their callback and cached dynamic model forever, so classifying on
	// those alone made every settled ragdoll/corpse permanently dynamic and
	// forced a full shadow-map re-render of every containing light each
	// frame. A resting entity's pose cannot change without one of the two
	// frame counters advancing, and either advance also changes the caster
	// signature hash, so reuse stays correct when it wakes.
	//
	// "Changing" spans the frames of about a quarter second, not one frame: an
	// entity the game updates once a tic is untouched on the frames between
	// tics whenever the display outruns the tic rate, and a one-frame window
	// then moved it into the static set and back every tic.
	//
	// The frame a change must postdate never moves back
	// (R_ShadowMapLiveCasterSinceFrame): asked afresh as the current frame
	// less the window, a caster that had aged out was live again whenever the
	// frame rate rose and the window grew.
	const int recentFrame = R_ShadowMapLiveCasterSinceFrame();
	if ( entityDef->lastModifiedFrameNum >= recentFrame ) {
		return true;
	}
	const bool hasDynamicGeometry =
		entityDef->parms.callback != NULL ||
		entityDef->dynamicModel != NULL ||
		entityDef->parms.hModel->IsDynamicModel() != DM_STATIC;
	// The snapshot has to have replaced an earlier one. A model seen for the
	// first time gets its first snapshot then, and counted as changing it
	// stood outside the static map for the window and re-rendered the map on
	// joining it, each time the player came upon a still machine or a corpse.
	return hasDynamicGeometry && entityDef->dynamicModelRegenFrame >= recentFrame;
}

/*
=================
R_ShadowMapOffscreenLiveCasterSkips

A caster that is changing is in no cached map: it is drawn into its lights'
maps afresh every view, and skinned first if nothing else needed its model. If
the volume its shadow can fall in (the interaction's frustum: the entity's
bounds carried away from the light, cut to the light) misses the view, all of
that is for nothing. A squad mate behind the player was skinned and drawn into
six cube faces of every lamp around him, and kept each of those lamps
composing over a copy of its map instead of sampling the map where it lives.

A static caster is never skipped: cached depth must not follow the camera.

Skipping does not turn an animating caster static. Its model is not rebuilt
while it is skipped, so after the live window it no longer reads as changing
and is let through; the rebuild that follows marks it changing again before
its surfaces are sorted into chains, so it is drawn as the live caster it is
for that one view and skipped again from the next. An off-screen animation
costs one skin and one draw a quarter second instead of one a frame, and never
enters a static map. One that has really come to rest is let through, is not
rebuilt, and joins the static map as it always did.

Suns and other distant sources keep every caster: their filter reaches tens
of world units past a shadow's edge at the whole-light map's texel, and the
frustum does not carry that margin.
=================
*/
static bool R_ShadowMapOffscreenLiveCasterSkips( const viewLight_t *vLight,
		const idRenderLightLocal *lightDef, const idRenderEntityLocal *entityDef ) {
	if ( !r_shadowMapCullOffscreenLiveCasters.GetBool() || vLight == NULL || lightDef == NULL
			|| entityDef == NULL || entityDef->parms.hModel == NULL ) {
		return false;
	}
	if ( vLight->parallel || R_ShadowMapUsesDistantPointProjection( lightDef->parms ) ) {
		return false;
	}
	// the entity's own share of the rule: asked without a material, a cutout
	// whose coverage animates on a still entity is not this function's business
	return R_ShadowMapCasterIsDynamic( entityDef, NULL );
}

static void R_RecordShadowMapCaster( viewLight_t *vLight,
		const idRenderEntityLocal *entityDef, const idMaterial *shader,
		const srfTriangles_t *casterTris, const bool translucent,
		const bool expandedCaster, const bool localOwnership,
		const bool dynamicCaster ) {
	if ( vLight == NULL ) {
		return;
	}

	vLight->shadowMapCasterCount++;
	if ( shader != NULL && shader->Coverage() == MC_PERFORATED ) {
		vLight->shadowMapAlphaCasterCount++;
	}
	if ( translucent ) {
		vLight->shadowMapTranslucentCasterCount++;
	}
	if ( dynamicCaster ) {
		vLight->shadowMapDynamicCasterCount++;
	} else {
		vLight->shadowMapStaticCasterCount++;
	}
	if ( expandedCaster ) {
		vLight->shadowMapExpandedCasterCount++;
	}

	// Dynamic casters are excluded from the signature: they are kept out of
	// cached static tiles and composed over them per frame, so their motion
	// must not invalidate the cache. Static casters hash transform and
	// modification state so any change still forces a fresh static render.
	if ( dynamicCaster ) {
		return;
	}
	// Each caster is hashed by itself and the hashes are added up. Casters
	// reach a light in the order their entities are walked, and that order
	// follows the view: R_SortViewEntities sorts by model and then by the
	// address this frame happened to give each view entity, so two casters
	// that share a model change places as the camera moves. The depth they
	// write does not depend on the order, and chained into one running hash
	// it did: a still light with still casters rendered its maps again for
	// nothing. A sum does not care which caster came first.
	int hash = static_cast<int>( 2166136261u );
	hash = R_ShadowMapHashInt( hash, entityDef != NULL ? entityDef->index : -1 );
	hash = R_ShadowMapHashInt( hash, shader != NULL ? static_cast<int>( shader->Coverage() ) : -1 );
	if ( shader != NULL && shader->Index() >= 0 ) {
		hash = R_ShadowMapHashInt( hash, shader->Index() );
	} else {
		hash = R_ShadowMapHashString( hash, shader != NULL ? shader->GetName() : NULL );
	}
	hash = R_ShadowMapHashInt( hash, shader != NULL ? shader->GetNumStages() : 0 );
	hash = R_ShadowMapHashInt( hash,
		shader != NULL ? static_cast<int>( shader->GetCullType() ) : -1 );
	hash = R_ShadowMapHashInt( hash, translucent ? 1 : 0 );
	// Which of the light's two maps holds the caster: a noSelfShadow caster
	// is drawn into the GLOBAL pass only, any other into both. Turning
	// r_shadowMapCharacterSelfShadow moves a resting body from one to the
	// other with nothing else about it changed, and the LOCAL map cached
	// without it, or with it, was reused as it stood.
	hash = R_ShadowMapHashInt( hash, localOwnership ? 1 : 0 );
	// expandedCaster is not part of it. It says whether this view also sees
	// the caster's stencil volume, which changes as the camera moves, and the
	// depth the caster writes into the map is the same either way. Hashed, it
	// re-rendered every map of a light each time a static caster's volume
	// entered or left the view.
	// a static cutout's coverage is baked into the map with it
	hash = R_ShadowMapCutoutCoverageSignature( shader, hash );
	if ( casterTris != NULL ) {
		// Automatic caster culling depends on these live geometry properties.
		// Include them in the physical cache identity so model/decl reloads or
		// topology changes cannot reuse depth rendered under another policy.
		hash = R_ShadowMapHashInt( hash, casterTris->perfectHull ? 1 : 0 );
		hash = R_ShadowMapHashInt( hash, casterTris->numVerts );
		hash = R_ShadowMapHashInt( hash, casterTris->numIndexes );
		for ( int corner = 0; corner < 2; ++corner ) {
			for ( int component = 0; component < 3; ++component ) {
				hash = R_ShadowMapHashFloat( hash,
					casterTris->bounds[ corner ][ component ] );
			}
		}
	}
	if ( entityDef != NULL ) {
		hash = R_ShadowMapHashInt( hash, entityDef->lastModifiedFrameNum );
		hash = R_ShadowMapHashInt( hash, entityDef->dynamicModelFrameCount );
		for ( int i = 0; i < 16; i++ ) {
			hash = R_ShadowMapHashFloat( hash, entityDef->modelMatrix[i] );
		}
	}
	// spread the bits before adding, so that two casters differing in one
	// field do not cancel against two others differing the same way
	unsigned int mixed = static_cast<unsigned int>( hash );
	mixed ^= mixed >> 16;
	mixed *= 0x85ebca6bu;
	mixed ^= mixed >> 13;
	mixed *= 0xc2b2ae35u;
	mixed ^= mixed >> 16;
	// Unsigned, so the sum wraps. Nothing reads zero as "no static caster":
	// the cache keys carry the static caster count beside the signature.
	vLight->shadowMapCasterSignature = static_cast<int>(
		static_cast<unsigned int>( vLight->shadowMapCasterSignature ) + mixed );
}

/*
=================
R_ShadowMapLinkPrelightCaster

The static world of a prelit light as one shadow-map caster: the front caps
of its prelight volume (R_ShadowMapPrelightCaster). The world surfaces of
such a light stand aside for it in idInteraction::AddActiveInteraction, so a
light that takes it draws the static world once, from the triangles its
stencil shadow is built from, instead of each surface whole.

Linked for every view the light is in, whichever world areas the view
reaches: the volume is the light's, not the view's. It is a GLOBAL caster,
as the prelight volume is a GLOBAL shadow in stencil.
=================
*/
void R_ShadowMapLinkPrelightCaster( viewLight_t *vLight ) {
	if ( vLight == NULL || vLight->lightDef == NULL || tr.viewDef == NULL ) {
		return;
	}
	if ( !r_shadows.GetBool() || !r_useShadowMap.GetBool()
			|| ( vLight->pointLight && !vLight->parallel && !r_shadowMapPointLights.GetBool() ) ) {
		return;
	}
	idRenderLightLocal *lightDef = vLight->lightDef;
	srfTriangles_t *casterTris = R_ShadowMapPrelightCaster( lightDef );
	if ( casterTris == NULL ) {
		return;
	}
	if ( !R_EnsureShadowMapCasterCaches( casterTris, NULL ) ) {
		// The world surfaces stood aside for this caster, so without it the
		// map lacks the whole static world: the light goes back to its
		// stencil volumes.
		lightDef->shadowMapStencilFallbackSticky = true;
		lightDef->shadowMapStencilFallbackFrame = tr.frameCount;
		lightDef->shadowMapStencilFallbackCleanViews = 0;
		return;
	}
	R_TouchShadowMapCache( casterTris->ambientCache );
	R_TouchShadowMapCache( casterTris->indexCache );

	vLight->shadowMapCasterCount++;
	vLight->shadowMapStaticCasterCount++;
	// a static caster of the light's own: what it holds is its identity
	int hash = static_cast<int>( 2166136261u );
	hash = R_ShadowMapHashString( hash, "prelight front caps" );
	hash = R_ShadowMapHashInt( hash, casterTris->numVerts );
	hash = R_ShadowMapHashInt( hash, casterTris->numIndexes );
	for ( int corner = 0; corner < 2; ++corner ) {
		for ( int component = 0; component < 3; ++component ) {
			hash = R_ShadowMapHashFloat( hash, casterTris->bounds[ corner ][ component ] );
		}
	}
	unsigned int mixed = static_cast<unsigned int>( hash );
	mixed ^= mixed >> 16;
	mixed *= 0x85ebca6bu;
	mixed ^= mixed >> 13;
	mixed *= 0xc2b2ae35u;
	mixed ^= mixed >> 16;
	vLight->shadowMapCasterSignature = static_cast<int>(
		static_cast<unsigned int>( vLight->shadowMapCasterSignature ) + mixed );

	R_LinkShadowMapCasterSurf( &vLight->globalShadowMapCasters, casterTris, NULL, NULL,
		tr.defaultMaterial, vLight->scissorRect );
}

static void R_RecordShadowMapRejectedCaster( viewLight_t *vLight, const shadowMapCasterRejectReason_t reason ) {
	if ( vLight != NULL ) {
		vLight->shadowMapRejectedCasterCount++;
		if ( reason >= 0 && reason < SHADOWMAP_CASTER_REJECT_COUNT ) {
			vLight->shadowMapRejectedCasterReasons[reason]++;
		} else {
			vLight->shadowMapRejectedCasterReasons[SHADOWMAP_CASTER_REJECT_UNKNOWN]++;
		}
	}
}

static shadowMapCasterRejectReason_t R_ClassifyShadowMapCasterReject( const idRenderEntityLocal *entityDef, const viewEntity_t *vEntity, const surfaceInteraction_t *sint, const idMaterial *shadowShader, const bool isViewOnlyEntity, const bool translucentShadowMapSupported, const bool skipPointLightEmitterCaster, const bool sameSpectrumShadowMapCaster, const bool shadowLODAdmitted ) {
	if ( entityDef == NULL || vEntity == NULL || sint == NULL || shadowShader == NULL ) {
		return SHADOWMAP_CASTER_REJECT_UNKNOWN;
	}
	if ( entityDef->parms.noShadow ) {
		return SHADOWMAP_CASTER_REJECT_NO_SHADOW;
	}
	if ( isViewOnlyEntity ) {
		return SHADOWMAP_CASTER_REJECT_VIEW_ONLY;
	}
	if ( vEntity->modelDepthHack != 0.0f ) {
		return SHADOWMAP_CASTER_REJECT_DEPTH_HACK;
	}
	if ( sint->ambientTris == NULL ) {
		return SHADOWMAP_CASTER_REJECT_NO_GEOMETRY;
	}
	if ( skipPointLightEmitterCaster ) {
		return SHADOWMAP_CASTER_REJECT_POINT_LIGHT_EMITTER;
	}
	const shadowMapCasterRejectReason_t materialReason = R_ShadowMapMaterialPolicyRejectReason(
		R_ShadowMapMaterialCasterPolicyForShader( shadowShader ),
		r_shadowMapTranslucentMoments.GetBool(),
		translucentShadowMapSupported );
	if ( materialReason != SHADOWMAP_CASTER_REJECT_UNKNOWN ) {
		return materialReason;
	}
	if ( !sameSpectrumShadowMapCaster ) {
		return SHADOWMAP_CASTER_REJECT_SPECTRUM_MISMATCH;
	}
	if ( !shadowLODAdmitted ) {
		return SHADOWMAP_CASTER_REJECT_LOD;
	}
	return SHADOWMAP_CASTER_REJECT_UNKNOWN;
}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
static ID_INLINE const rvSilTraceVertT *R_GetInteractionSilTraceVerts( const srfTriangles_t *tri ) {
	return ( tri != NULL && tri->silTraceVerts != NULL )
		? reinterpret_cast<const rvSilTraceVertT *>( tri->silTraceVerts )
		: NULL;
}

static bool R_MaterializeInteractionPackedTriangles( const srfTriangles_t *tri, idDrawVert *&tempVerts, glIndex_t *&tempIndexes ) {
	tempVerts = NULL;
	tempIndexes = NULL;

	if ( tri == NULL || tri->primBatchMesh == NULL || tri->numVerts <= 0 || tri->numIndexes <= 0 ) {
		return false;
	}

	tempVerts = (idDrawVert *)R_FrameAlloc( tri->numVerts * sizeof( tempVerts[0] ) );
	tempIndexes = (glIndex_t *)R_FrameAlloc( tri->numIndexes * sizeof( tempIndexes[0] ) );
	renderSystem->CopyPrimBatchTriangles( tempVerts, tempIndexes, tri->primBatchMesh, tri->silTraceVerts );
	return true;
}
#endif

static bool R_GetInteractionSurfacePoint( const srfTriangles_t *tri, const idDrawVert *fallbackVerts, int index, idVec3 &point ) {
	if ( tri == NULL || index < 0 || index >= tri->numVerts ) {
		return false;
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( const rvSilTraceVertT *silTraceVerts = R_GetInteractionSilTraceVerts( tri ) ) {
		point = silTraceVerts[index].xyzw.ToVec3();
		return true;
	}
#endif

	const idDrawVert *sourceVerts = ( fallbackVerts != NULL ) ? fallbackVerts : tri->verts;
	if ( sourceVerts == NULL ) {
		return false;
	}

	point = sourceVerts[index].xyz;
	return true;
}

static bool R_ShouldSkipPointLightEmitterCaster( const idMaterial *shadowShader, const srfTriangles_t *ambientTris, const idVec3 &localLightOrigin, const idVec3 &localLightRadius ) {
	if ( shadowShader == NULL || ambientTris == NULL ) {
		return false;
	}
	// Asked for every surface of every interaction that is built, which for an
	// animating model is every frame: settle the common case on the first letter.
	const char *shadowShaderName = shadowShader->GetName();
	if ( shadowShaderName == NULL || ( shadowShaderName[0] | 0x20 ) != 't'
			|| idStr::Icmpn( shadowShaderName, "textures/common_lights/", 23 ) != 0 ) {
		return false;
	}
	if ( ambientTris->numIndexes < 3 ) {
		return false;
	}

	const glIndex_t *sourceIndexes = ambientTris->indexes;
	idDrawVert *tempVerts = NULL;
	glIndex_t *tempIndexes = NULL;

	if ( sourceIndexes == NULL ) {
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
		if ( !R_MaterializeInteractionPackedTriangles( ambientTris, tempVerts, tempIndexes ) ) {
			return false;
		}
		sourceIndexes = tempIndexes;
#else
		return false;
#endif
	}

	idPlane plane;
	bool havePlane = false;
	for ( int i = 0; i + 2 < ambientTris->numIndexes; i += 3 ) {
		const int i0 = sourceIndexes[i + 0];
		const int i1 = sourceIndexes[i + 1];
		const int i2 = sourceIndexes[i + 2];

		idVec3 p0;
		idVec3 p1;
		idVec3 p2;
		if ( !R_GetInteractionSurfacePoint( ambientTris, tempVerts, i0, p0 )
			|| !R_GetInteractionSurfacePoint( ambientTris, tempVerts, i1, p1 )
			|| !R_GetInteractionSurfacePoint( ambientTris, tempVerts, i2, p2 ) ) {
			continue;
		}

		idVec3 normal = ( p1 - p0 ).Cross( p2 - p0 );
		if ( normal.LengthSqr() <= Square( 1.0e-6f ) ) {
			continue;
		}

		normal.Normalize();
		plane.SetNormal( normal );
		plane[3] = -( normal * p0 );
		havePlane = true;
		break;
	}

	if ( !havePlane ) {
		return false;
	}

	const float minLightRadius = Max( 1.0f, Min( localLightRadius.x, Min( localLightRadius.y, localLightRadius.z ) ) );
	const float emitterPlaneThreshold = idMath::ClampFloat( 24.0f, 192.0f, minLightRadius * 0.75f );
	const float emitterBoundsPad = idMath::ClampFloat( 16.0f, 64.0f, minLightRadius * 0.25f );
	if ( idMath::Fabs( plane.Distance( localLightOrigin ) ) > emitterPlaneThreshold ) {
		return false;
	}

	return ambientTris->bounds.Expand( emitterBoundsPad ).ContainsPoint( localLightOrigin );
}

// Lifetime-cached wrapper: the emitter-panel test walks the surface geometry
// building a plane and bounds, and its inputs are invariant for the surface
// interaction's lifetime, so evaluate it at most once per interaction instead
// of per visible frame. Only point (non-parallel) lights can skip.
static bool R_CachedShouldSkipPointLightEmitterCaster( surfaceInteraction_t *sint, const viewLight_t *vLight,
		const idMaterial *shadowShader, const idVec3 &localLightOrigin, const idVec3 &localLightRadius ) {
	if ( sint == NULL ) {
		return vLight->pointLight && !vLight->parallel &&
			R_ShouldSkipPointLightEmitterCaster( shadowShader, NULL, localLightOrigin, localLightRadius );
	}
	if ( !( vLight->pointLight && !vLight->parallel ) ) {
		return false;
	}
	if ( !sint->pointEmitterCasterVerdictValid ) {
		sint->pointEmitterCasterSkip = R_ShouldSkipPointLightEmitterCaster(
			shadowShader, sint->ambientTris, localLightOrigin, localLightRadius ) &&
			// The geometric heuristic also catches real blockers near a light
			// (for example Storage 2's lift panel). A nonempty surface volume
			// proves that this surface must participate in the depth map too.
			!( sint->shadowStencilEligible && !sint->shadowStencilUsesPrelight &&
				sint->shadowTris != NULL );
		sint->pointEmitterCasterVerdictValid = true;
	}
	return sint->pointEmitterCasterSkip;
}

static void R_BoundInteractionSurface( const srfTriangles_t *tri, const glIndex_t *indexes, int numIndexes, idBounds &bounds ) {
	if ( numIndexes <= 0 ) {
		bounds.Clear();
		return;
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( const rvSilTraceVertT *silTraceVerts = R_GetInteractionSilTraceVerts( tri ) ) {
		const idVec3 firstPoint = silTraceVerts[indexes[0]].xyzw.ToVec3();
		bounds[0] = firstPoint;
		bounds[1] = firstPoint;
		for ( int i = 1; i < numIndexes; ++i ) {
			bounds.AddPoint( silTraceVerts[indexes[i]].xyzw.ToVec3() );
		}
		return;
	}
#endif

	SIMDProcessor->MinMax( bounds[0], bounds[1], tri->verts, indexes, numIndexes );
}




#define	MAX_CLIPPED_POINTS	20
typedef struct {
	int		numVerts;
	idVec3	verts[MAX_CLIPPED_POINTS];
} clipTri_t;

/*
=============
R_ChopWinding

Clips a triangle from one buffer to another, setting edge flags
The returned buffer may be the same as inNum if no clipping is done
If entirely clipped away, clipTris[returned].numVerts == 0

I have some worries about edge flag cases when polygons are clipped
multiple times near the epsilon.
=============
*/
static int R_ChopWinding( clipTri_t clipTris[2], int inNum, const idPlane plane ) {
	clipTri_t	*in, *out;
	float	dists[MAX_CLIPPED_POINTS];
	int		sides[MAX_CLIPPED_POINTS];
	int		counts[3];
	float	dot;
	int		i, j;
	idVec3	mid;
	bool	front;

	in = &clipTris[inNum];
	out = &clipTris[inNum^1];
	counts[0] = counts[1] = counts[2] = 0;

	// determine sides for each point
	front = false;
	for ( i = 0; i < in->numVerts; i++ ) {
		dot = in->verts[i] * plane.Normal() + plane[3];
		dists[i] = dot;
		if ( dot < LIGHT_CLIP_EPSILON ) {	// slop onto the back
			sides[i] = SIDE_BACK;
		} else {
			sides[i] = SIDE_FRONT;
			if ( dot > LIGHT_CLIP_EPSILON ) {
				front = true;
			}
		}
		counts[sides[i]]++;
	}

	// if none in front, it is completely clipped away
	if ( !front ) {
		in->numVerts = 0;
		return inNum;
	}
	if ( !counts[SIDE_BACK] ) {
		return inNum;		// inout stays the same
	}

	// avoid wrapping checks by duplicating first value to end
	sides[i] = sides[0];
	dists[i] = dists[0];
	in->verts[in->numVerts] = in->verts[0];

	out->numVerts = 0;
	for ( i = 0 ; i < in->numVerts ; i++ ) {
		idVec3 &p1 = in->verts[i];
		
		if ( sides[i] == SIDE_FRONT ) {
			out->verts[out->numVerts] = p1;
			out->numVerts++;
		}

		if ( sides[i+1] == sides[i] ) {
			continue;
		}
			
		// generate a split point
		idVec3 &p2 = in->verts[i+1];
		
		dot = dists[i] / ( dists[i] - dists[i+1] );
		for ( j = 0; j < 3; j++ ) {
			mid[j] = p1[j] + dot * ( p2[j] - p1[j] );
		}
			
		out->verts[out->numVerts] = mid;

		out->numVerts++;
	}

	return inNum ^ 1;
}

/*
===================
R_ClipTriangleToLight

Returns false if nothing is left after clipping
===================
*/
static bool	R_ClipTriangleToLight( const idVec3 &a, const idVec3 &b, const idVec3 &c, int planeBits, const idPlane frustum[6] ) {
	int			i;
	clipTri_t	pingPong[2];
	int			p;

	pingPong[0].numVerts = 3;
	pingPong[0].verts[0] = a;
	pingPong[0].verts[1] = b;
	pingPong[0].verts[2] = c;

	p = 0;
	for ( i = 0 ; i < 6 ; i++ ) {
		if ( planeBits & ( 1 << i ) ) {
			p = R_ChopWinding( pingPong, p, frustum[i] );
			if ( pingPong[p].numVerts < 1 ) {
				return false;
			}
		}
	}

	return true;
}

/*
====================
R_CreateLightTris

The resulting surface will be a subset of the original triangles,
it will never clip triangles, but it may cull on a per-triangle basis.
====================
*/
static bool R_LightIncludesBackFaces( const idRenderEntityLocal *ent,
		const idRenderLightLocal *light, const idMaterial *shader ) {
	return r_lightAllBackFaces.GetBool() || light->lightShader->LightEffectsBackSides()
		|| shader->ReceivesLightingOnBackSides() || ent->parms.noSelfShadow || ent->parms.noShadow;
}

static srfTriangles_t *R_CreateLightTris( const idRenderEntityLocal *ent, 
									 const srfTriangles_t *tri, const idRenderLightLocal *light,
									 const idMaterial *shader, srfCullInfo_t &cullInfo,
									 bool allFaces = false, bool keepEmpty = false ) {
	int			i;
	int			numIndexes;
	glIndex_t	*indexes;
	srfTriangles_t	*newTri;
	int			c_backfaced;
	int			c_distance;
	idBounds	bounds;
	bool		includeBackFaces;
	int			faceNum;

	tr.pc.c_createLightTris++;
	c_backfaced = 0;
	c_distance = 0;

	numIndexes = 0;
	indexes = NULL;

	// it is debatable if non-shadowing lights should light back faces. we aren't at the moment
	includeBackFaces = allFaces || R_LightIncludesBackFaces( ent, light, shader );

	// Fast bounds rejection before allocating surface/facing/cull arrays: if
	// every corner of tri->bounds lies strictly behind any light frustum plane,
	// no triangle of this surface can survive frustum culling (classic or PBR).
	if ( cullInfo.cullBits == NULL && tri->numIndexes > 0
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
			&& tri->primBatchMesh == NULL
#endif
		) {
		int frontBits = 0;
		for ( i = 0; i < 6; i++ ) {
			R_GlobalPlaneToLocal( ent->modelMatrix, -light->frustum[i], cullInfo.localClipPlanes[i] );
			const float dist = tri->bounds.PlaneDistance( cullInfo.localClipPlanes[i] );
			if ( dist < 0.0f ) {
				return NULL;
			}
			if ( dist >= LIGHT_CLIP_EPSILON ) {
				frontBits |= 1 << i;
			}
		}
		if ( frontBits == ( ( 1 << 6 ) - 1 ) ) {
			cullInfo.cullBits = LIGHT_CULL_ALL_FRONT;
		}
	}

	// calculate cull information before allocating newTri so surfaces that
	// cull down to zero triangles avoid all tri-surface and index heap churn
	R_CalcInteractionCullBits( ent, tri, light, cullInfo );
	if ( !includeBackFaces ) {
		R_CalcInteractionFacing( ent, tri, light, cullInfo );
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( tri->primBatchMesh != NULL ) {
		// allocate a new surface for the lit triangles
		newTri = R_AllocStaticTriSurf();
		newTri->ambientSurface = const_cast<srfTriangles_t *>(tri);
		newTri->numVerts = tri->numVerts;
		R_ReferenceStaticTriSurfVerts( newTri, tri );
		// Keep packed interaction surfaces tied to the source MD5R mesh and
		// sil-trace/transform state so the ARB2 interaction path can follow
		// retail's per-prim-batch light-tri submission when available.
		newTri->primBatchMesh = tri->primBatchMesh;
		newTri->silTraceVerts = tri->silTraceVerts;
		newTri->silEdges = tri->silEdges;
		newTri->numSilEdges = tri->numSilEdges;
		newTri->skinToModelTransforms = tri->skinToModelTransforms;
		newTri->skinToModelTransformsAlloc = NULL;
		newTri->numSkinToModelTransforms = tri->numSkinToModelTransforms;

		const byte *facing = includeBackFaces ? NULL : cullInfo.facing;
		const byte *cullBits = ( cullInfo.cullBits == LIGHT_CULL_ALL_FRONT ) ? NULL : cullInfo.cullBits;
		if ( R_MD5R_CreateLightTris( *tri, newTri, c_backfaced, c_distance, facing, cullBits, includeBackFaces ) ) {
			if ( newTri->numIndexes == 0 && !keepEmpty ) {
				R_ReallyFreeStaticTriSurf( newTri );
				return NULL;
			}
			return newTri;
		}

		// If the retail packed builder rejects a surface, fall back to the
		// long-standing flat interaction build instead of dropping the light.
		if ( newTri->indexes != NULL ) {
			R_ResizeStaticTriSurfIndexes( newTri, 0 );
			newTri->numIndexes = 0;
		}
	} else
#endif
	{
		newTri = NULL;
	}

	// Stage accepted indices into a stack/scratch buffer so we allocate
	// newTri and its exact-size index array at most once (no over-alloc + resize),
	// and return NULL with zero heap churn when every triangle is culled.
	const int kStackLightIndexes = 4096;
	glIndex_t stackIndexes[ kStackLightIndexes ];
	const bool needsIndexScratch = !( cullInfo.cullBits == LIGHT_CULL_ALL_FRONT && includeBackFaces ) && tri->numIndexes > 0;
	idTempArray<glIndex_t> heapScratchIndexes(
		( needsIndexScratch && tri->numIndexes > kStackLightIndexes )
			? static_cast<unsigned int>( tri->numIndexes ) : 0u );
	bool referenceAmbientIndexes = false;

	// if the surface is completely inside the light frustum
	if ( cullInfo.cullBits == LIGHT_CULL_ALL_FRONT ) {

		// if we aren't self shadowing, let back facing triangles get
		// through so the smooth shaded bump maps light all the way around
		if ( includeBackFaces ) {

			// the whole surface is lit so the light surface just references the indexes of the ambient surface
			referenceAmbientIndexes = true;
			numIndexes = tri->numIndexes;
			bounds = tri->bounds;

		} else {

			indexes = ( tri->numIndexes <= kStackLightIndexes ) ? stackIndexes : heapScratchIndexes.Ptr();

			// back face cull the individual triangles
			const byte *facing = cullInfo.facing;
			for ( faceNum = i = 0; i < tri->numIndexes; i += 3, faceNum++ ) {
				if ( !facing[ faceNum ] ) {
					c_backfaced++;
					continue;
				}
				indexes[numIndexes+0] = tri->indexes[i+0];
				indexes[numIndexes+1] = tri->indexes[i+1];
				indexes[numIndexes+2] = tri->indexes[i+2];
				numIndexes += 3;
			}

			if ( numIndexes == tri->numIndexes ) {
				referenceAmbientIndexes = true;
				bounds = tri->bounds;
			} else if ( numIndexes > 0 || keepEmpty ) {
				R_BoundInteractionSurface( tri, indexes, numIndexes, bounds );
			}
		}

	} else {

		indexes = ( tri->numIndexes <= kStackLightIndexes ) ? stackIndexes : heapScratchIndexes.Ptr();

		// cull individual triangles
		const byte *facing = cullInfo.facing;
		const byte *cullBits = cullInfo.cullBits;
		const bool precise = r_usePreciseTriangleInteractions.GetBool();
		for ( faceNum = i = 0; i < tri->numIndexes; i += 3, faceNum++ ) {
			int i1, i2, i3;

			// if we aren't self shadowing, let back facing triangles get
			// through so the smooth shaded bump maps light all the way around
			if ( !includeBackFaces ) {
				// back face cull
				if ( !facing[ faceNum ] ) {
					c_backfaced++;
					continue;
				}
			}

			i1 = tri->indexes[i+0];
			i2 = tri->indexes[i+1];
			i3 = tri->indexes[i+2];

			// fast cull outside the frustum
			// if all three points are off one plane side, it definately isn't visible
			if ( cullBits[i1] & cullBits[i2] & cullBits[i3] ) {
				c_distance++;
				continue;
			}

			if ( precise && tri->verts != NULL ) {
				// do a precise clipped cull if none of the points is completely inside the frustum
				// note that we do not actually use the clipped triangle, which would have Z fighting issues.
				if ( cullBits[i1] && cullBits[i2] && cullBits[i3] ) {
					int cull = cullBits[i1] | cullBits[i2] | cullBits[i3];
					if ( !R_ClipTriangleToLight( tri->verts[i1].xyz, tri->verts[i2].xyz, tri->verts[i3].xyz, cull, cullInfo.localClipPlanes ) ) {
						continue;
					}
				}
			}

			// add to the list
			indexes[numIndexes+0] = i1;
			indexes[numIndexes+1] = i2;
			indexes[numIndexes+2] = i3;
			numIndexes += 3;
		}

		if ( numIndexes == tri->numIndexes ) {
			referenceAmbientIndexes = true;
			bounds = tri->bounds;
		} else if ( numIndexes > 0 || keepEmpty ) {
			R_BoundInteractionSurface( tri, indexes, numIndexes, bounds );
		}
	}

	if ( !numIndexes && !keepEmpty ) {
		if ( newTri != NULL ) {
			R_ReallyFreeStaticTriSurf( newTri );
		}
		return NULL;
	}

	if ( newTri == NULL ) {
		newTri = R_AllocStaticTriSurf();
		newTri->ambientSurface = const_cast<srfTriangles_t *>(tri);
		newTri->numVerts = tri->numVerts;
		R_ReferenceStaticTriSurfVerts( newTri, tri );
	}

	if ( referenceAmbientIndexes ) {
		R_ReferenceStaticTriSurfIndexes( newTri, tri );
	} else if ( numIndexes > 0 ) {
		R_AllocStaticTriSurfIndexes( newTri, numIndexes );
		memcpy( newTri->indexes, indexes, numIndexes * sizeof( glIndex_t ) );
	}

	newTri->numIndexes = numIndexes;

	newTri->bounds = bounds;

	return newTri;
}

// Store both choices before backend resource admission. Changing quality
// switches or failing a native descriptor allocation must not change classic
// triangle coverage. A zero-index classic surface is retained when PBR can
// still illuminate it, so entirely back-facing geometric normals work too.
static void R_CreateInteractionLightTris( const idRenderEntityLocal *ent,
		const idRenderLightLocal *light, surfaceInteraction_t *sint ) {
	bool needsPBR = false;
	// Native owners: Vulkan and the classic OpenGL light loop (draw_pbr.cpp).
#if !defined( OPENQ4_RENDERER_GLES_MODULE )
	needsPBR = sint->shader->HasPBR() && !light->lightShader->IsAmbientLight()
		&& !light->lightShader->IsFogLight() && !light->lightShader->IsBlendLight()
		&& !R_LightIncludesBackFaces( ent, light, sint->shader );
#endif
	sint->lightTris = R_CreateLightTris( ent, sint->ambientTris, light,
		sint->shader, sint->cullInfo, false, needsPBR );
	if ( needsPBR && sint->lightTris != NULL
			&& sint->lightTris->numIndexes != sint->ambientTris->numIndexes ) {
		sint->pbrLightTris = R_CreateLightTris( ent, sint->ambientTris, light,
			sint->shader, sint->cullInfo, true );
		if ( sint->pbrLightTris != NULL ) {
			// The PBR set contains the classic set. Use its bounds for view
			// admission without changing the classic draw's actual indexes.
			sint->lightTris->bounds = sint->pbrLightTris->bounds;
		}
	}
	if ( sint->lightTris != NULL && sint->lightTris->numIndexes == 0
			&& sint->pbrLightTris == NULL ) {
		R_ReallyFreeStaticTriSurf( sint->lightTris );
		sint->lightTris = NULL;
	}
}

/*
===================
R_EnsureInteractionShadowCache

Classic shadow interactions need either a private projected-vertex cache or a
reference to the ambient surface's shared vertex-program shadow cache.
Packed MD5R prim-batch shadows manage their own geometry stream, so they don't
go through the classic cache upload path here.
===================
*/
/*
====================
R_InteractionIndexBlockDue

Vulkan draws a stream that outlives its frame from a resident copy, and knows
such a stream by the vertex cache block it lives in. The index lists that
belong to an interaction (the part of a surface a light reaches, a stencil
volume cast from an entity's surface) live in no block: r_useIndexBuffers
gives them one only where a buffer object draws faster, which is not here.
So a surface interaction that has lasted is given blocks for those lists, and
one that is rebuilt every tic (a moving light, an animated model) never is:
its surfaces are freed, this record with them, before the time has passed.

The time is read once a frame, so every view of a frame answers alike.
====================
*/
#ifdef OPENQ4_RENDERER_VK_MODULE
static const int INTERACTION_INDEX_BLOCK_MSEC = 150;

static bool R_InteractionIndexBlockDue( surfaceInteraction_t *sint ) {
	extern bool VK_StaticGeo_InteractionIndexesWanted( void );
	// a frame snapshot copies what a block holds, and its copy is not served
	if ( R_RenderThread_OverlapRequested() || !VK_StaticGeo_InteractionIndexesWanted() ) {
		return false;
	}
	static int clockFrame = -1;
	static int clockMsec = 1;
	if ( clockFrame != tr.frameCount ) {
		clockFrame = tr.frameCount;
		clockMsec = Sys_Milliseconds();
		if ( clockMsec == 0 ) {
			clockMsec = 1;
		}
	}
	if ( sint->firstLinkMsec == 0 ) {
		sint->firstLinkMsec = clockMsec;
		return false;
	}
	return clockMsec - sint->firstLinkMsec >= INTERACTION_INDEX_BLOCK_MSEC;
}
#else
static ID_INLINE bool R_InteractionIndexBlockDue( surfaceInteraction_t * ) {
	return false;
}
#endif

static bool R_EnsureInteractionShadowCache( surfaceInteraction_t *sint, const idRenderEntityLocal *entityDef ) {
	srfTriangles_t *shadowTris = sint->shadowTris;

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	if ( shadowTris == NULL || shadowTris->primBatchMesh != NULL ) {
		return shadowTris != NULL;
	}
#else
	if ( shadowTris == NULL ) {
		return false;
	}
#endif

	// Vertex-program turbo shadows borrow the ambient surface's paired
	// front/back cache. Classic shadow volumes with explicit projected verts own
	// a private cache instead.
	if ( !shadowTris->shadowVertexes ) {
		shadowTris->shadowCache = sint->ambientTris->shadowCache;
	}

	if ( !shadowTris->shadowCache ) {
		if ( shadowTris->shadowVertexes ) {
			R_CreatePrivateShadowCache( shadowTris );
		} else {
			R_CreateVertexProgramShadowCache( sint->ambientTris );
			shadowTris->shadowCache = sint->ambientTris->shadowCache;
		}

		if ( !shadowTris->shadowCache ) {
			return false;
		}
	}

	R_TouchVertexCache( shadowTris->shadowCache );

	// A volume with projected vertices owns its vertex block, and its list
	// already rides on that; one cast from an entity's surface borrows the
	// surface's block and needs a block for its list.
	if ( !shadowTris->indexCache && shadowTris->numIndexes > 0 && shadowTris->indexes != NULL
			&& ( R_StaticIndexCacheAllowed( entityDef )
				|| ( !shadowTris->shadowVertexes && R_InteractionIndexBlockDue( sint ) ) ) ) {
		vertexCache.Alloc(
			shadowTris->indexes,
			shadowTris->numIndexes * sizeof( shadowTris->indexes[0] ),
			&shadowTris->indexCache,
			true );
	}
	if ( shadowTris->indexCache ) {
		R_TouchVertexCache( shadowTris->indexCache );
	}

	return true;
}

/*
===============
idInteraction::idInteraction
===============
*/
idInteraction::idInteraction( void ) {
	numSurfaces				= 0;
	surfaces				= NULL;
	entityDef				= NULL;
	lightDef				= NULL;
	lightNext				= NULL;
	lightPrev				= NULL;
	entityNext				= NULL;
	entityPrev				= NULL;
	dynamicModelFrameCount	= 0;
	frustumState			= FRUSTUM_UNINITIALIZED;
	frustumAreas			= NULL;
	stencilReceiverGeneration	= -1;
	stencilReceiverNeeded		= false;
	buildModel				= NULL;
	unbuiltVisitView		= -1;
	shadowVolumesSuppressed	= false;
}

// R_ShadowMapLightWillUseShadowMaps memoizes the Vulkan receiver scan of a
// light on its view light for the current view. Any change to the set or
// state of the light's interactions can change that verdict, so each one is
// reported with the interaction it happened to (R_ShadowMapReceiverScanChanged).

/*
===============
idInteraction::AllocAndLink
===============
*/
idInteraction *idInteraction::AllocAndLink( idRenderEntityLocal *edef, idRenderLightLocal *ldef ) {
	if ( !edef || !ldef ) {
		common->Error( "idInteraction::AllocAndLink: NULL parm" );
	}

	idRenderWorldLocal *renderWorld = edef->world;

	idInteraction *interaction = renderWorld->interactionAllocator.Alloc();

	// link and initialize
	interaction->dynamicModelFrameCount = 0;

	interaction->lightDef = ldef;
	interaction->entityDef = edef;

	interaction->numSurfaces = -1;		// not checked yet
	interaction->surfaces = NULL;

	interaction->frustumState = idInteraction::FRUSTUM_UNINITIALIZED;
	interaction->frustumAreas = NULL;

	interaction->stencilReceiverGeneration = -1;
	interaction->stencilReceiverNeeded = false;
	interaction->buildModel = NULL;
	interaction->unbuiltVisitView = -1;
	interaction->shadowVolumesSuppressed = false;

	// link at the start of the entity's list
	interaction->lightNext = ldef->firstInteraction;
	interaction->lightPrev = NULL;
	ldef->firstInteraction = interaction;
	if ( interaction->lightNext != NULL ) {
		interaction->lightNext->lightPrev = interaction;
	} else {
		ldef->lastInteraction = interaction;
	}

	// link at the start of the light's list
	interaction->entityNext = edef->firstInteraction;
	interaction->entityPrev = NULL;
	edef->firstInteraction = interaction;
	if ( interaction->entityNext != NULL ) {
		interaction->entityNext->entityPrev = interaction;
	} else {
		edef->lastInteraction = interaction;
	}

	// update the interaction table (a freed light awaiting its frame's end has
	// left it, and its handle may already belong to another light)
	if ( renderWorld->interactionTable && !ldef->interactionTableDetached ) {
		int index = ldef->index * renderWorld->interactionTableWidth + edef->index;
		if ( renderWorld->interactionTable[index] != NULL ) {
			common->Error( "idInteraction::AllocAndLink: non NULL table entry" );
		}
		renderWorld->interactionTable[ index ] = interaction;
	}

	// an unbuilt interaction leaves the light's receivers unknown
	R_ShadowMapReceiverScanChanged( ldef, interaction, false );

	return interaction;
}

/*
===============
idInteraction::AllocAndLinkEmpty

Allocate an interaction already known not to intersect the light frustum and
link it directly at the tail of the entity and light interaction lists, avoiding
the head-link -> MakeEmpty() unlink/relink and receiver-scan churn.
===============
*/
idInteraction *idInteraction::AllocAndLinkEmpty( idRenderEntityLocal *edef, idRenderLightLocal *ldef ) {
	if ( !edef || !ldef ) {
		common->Error( "idInteraction::AllocAndLinkEmpty: NULL parm" );
	}

	idRenderWorldLocal *renderWorld = edef->world;

	idInteraction *interaction = renderWorld->interactionAllocator.Alloc();

	interaction->dynamicModelFrameCount = 0;

	interaction->lightDef = ldef;
	interaction->entityDef = edef;

	interaction->numSurfaces = 0;		// empty
	interaction->surfaces = NULL;

	interaction->frustumState = idInteraction::FRUSTUM_UNINITIALIZED;
	interaction->frustumAreas = NULL;

	interaction->stencilReceiverGeneration = -1;
	interaction->stencilReceiverNeeded = false;
	interaction->buildModel = NULL;
	interaction->unbuiltVisitView = -1;
	interaction->shadowVolumesSuppressed = false;

	// link directly at the end of the light's list
	interaction->lightNext = NULL;
	interaction->lightPrev = ldef->lastInteraction;
	ldef->lastInteraction = interaction;
	if ( interaction->lightPrev != NULL ) {
		interaction->lightPrev->lightNext = interaction;
	} else {
		ldef->firstInteraction = interaction;
	}

	// link directly at the end of the entity's list
	interaction->entityNext = NULL;
	interaction->entityPrev = edef->lastInteraction;
	edef->lastInteraction = interaction;
	if ( interaction->entityPrev != NULL ) {
		interaction->entityPrev->entityNext = interaction;
	} else {
		edef->firstInteraction = interaction;
	}

	// update the interaction table
	if ( renderWorld->interactionTable && !ldef->interactionTableDetached ) {
		int index = ldef->index * renderWorld->interactionTableWidth + edef->index;
		if ( renderWorld->interactionTable[index] != NULL ) {
			common->Error( "idInteraction::AllocAndLinkEmpty: non NULL table entry" );
		}
		renderWorld->interactionTable[ index ] = interaction;
	}

	return interaction;
}

/*
===============
idInteraction::FreeSurfaces

Frees the surfaces, but leaves the interaction linked in, so it
will be regenerated automatically
===============
*/
void idInteraction::FreeSurfaces( void ) {
	if ( this->surfaces ) {
		for ( int i = 0 ; i < this->numSurfaces ; i++ ) {
			surfaceInteraction_t *sint = &this->surfaces[i];

			if ( sint->lightTris ) {
				if ( sint->lightTris != LIGHT_TRIS_DEFERRED ) {
					R_FreeStaticTriSurf( sint->lightTris );
				}
				sint->lightTris = NULL;
			}
			if ( sint->pbrLightTris != NULL ) {
				R_FreeStaticTriSurf( sint->pbrLightTris );
				sint->pbrLightTris = NULL;
			}
			if ( sint->shadowTris ) {
				// if it doesn't have an entityDef, it is part of a prelight
				// model, not a generated interaction
				if ( this->entityDef ) {
					R_FreeStaticTriSurf( sint->shadowTris );
					sint->shadowTris = NULL;
				}
			}
			R_FreeInteractionCullInfo( sint->cullInfo );
		}

		R_StaticFree( this->surfaces );
		this->surfaces = NULL;
	}
	this->numSurfaces = -1;
	this->stencilReceiverGeneration = -1;
	this->buildModel = NULL;
	this->unbuiltVisitView = -1;
	this->shadowVolumesSuppressed = false;
	R_ShadowMapReceiverScanChanged( this->lightDef, this, false );
}

/*
===============
idInteraction::Unlink
===============
*/
void idInteraction::Unlink( void ) {

	// before it leaves the list: the scan may be resting on this interaction
	R_ShadowMapReceiverScanChanged( this->lightDef, this, true );

	// unlink from the entity's list
	if ( this->entityPrev ) {
		this->entityPrev->entityNext = this->entityNext;
	} else {
		this->entityDef->firstInteraction = this->entityNext;
	}
	if ( this->entityNext ) {
		this->entityNext->entityPrev = this->entityPrev;
	} else {
		this->entityDef->lastInteraction = this->entityPrev;
	}
	this->entityNext = this->entityPrev = NULL;

	// unlink from the light's list
	if ( this->lightPrev ) {
		this->lightPrev->lightNext = this->lightNext;
	} else {
		this->lightDef->firstInteraction = this->lightNext;
	}
	if ( this->lightNext ) {
		this->lightNext->lightPrev = this->lightPrev;
	} else {
		this->lightDef->lastInteraction = this->lightPrev;
	}
	this->lightNext = this->lightPrev = NULL;
}

/*
===============
idInteraction::UnlinkAndFree

Removes links and puts it back on the free list.
===============
*/
void idInteraction::UnlinkAndFree( void ) {

	// clear the table pointer
	idRenderWorldLocal *renderWorld = this->lightDef->world;
	// a light freed while its frame draws left the table when it was freed
	if ( renderWorld->interactionTable && !this->lightDef->interactionTableDetached ) {
		int index = this->lightDef->index * renderWorld->interactionTableWidth + this->entityDef->index;
		if ( renderWorld->interactionTable[index] != this ) {
			common->Error( "idInteraction::UnlinkAndFree: interactionTable wasn't set" );
		}
		renderWorld->interactionTable[index] = NULL;
	}

	Unlink();

	FreeSurfaces();

	// free the interaction area references
	areaNumRef_t *area, *nextArea;
	for ( area = frustumAreas; area; area = nextArea ) {
		nextArea = area->next;
		renderWorld->areaNumRefAllocator.Free( area );
	}

	// put it back on the free list
	renderWorld->interactionAllocator.Free( this );
}

/*
===============
idInteraction::MakeEmpty

Makes the interaction empty and links it at the end of the entity's and light's interaction lists.
===============
*/
void idInteraction::MakeEmpty( void ) {

	// an empty interaction has no surfaces
	if ( surfaces != NULL ) {
		R_StaticFree( surfaces );
		surfaces = NULL;
	}
	numSurfaces = 0;
	stencilReceiverGeneration = -1;
	buildModel = NULL;

	Unlink();

	// relink at the end of the entity's list
	this->entityNext = NULL;
	this->entityPrev = this->entityDef->lastInteraction;
	this->entityDef->lastInteraction = this;
	if ( this->entityPrev ) {
		this->entityPrev->entityNext = this;
	} else {
		this->entityDef->firstInteraction = this;
	}

	// relink at the end of the light's list
	this->lightNext = NULL;
	this->lightPrev = this->lightDef->lastInteraction;
	this->lightDef->lastInteraction = this;
	if ( this->lightPrev ) {
		this->lightPrev->lightNext = this;
	} else {
		this->lightDef->firstInteraction = this;
	}
}

/*
===============
idInteraction::HasShadows
===============
*/
ID_INLINE bool idInteraction::HasShadows( void ) const {
	return ( !lightDef->parms.noShadows
		&& !lightDef->parms.noDynamicShadows
		&& !entityDef->parms.noShadow
		&& lightDef->lightShader->LightCastsShadows() );
}

/*
===============
idInteraction::MemoryUsed

Counts up the memory used by all the surfaceInteractions, which
will be used to determine when we need to start purging old interactions.
===============
*/
int idInteraction::MemoryUsed( void ) {
	int		total = 0;

	for ( int i = 0 ; i < numSurfaces ; i++ ) {
		surfaceInteraction_t *inter = &surfaces[i];

		total += R_TriSurfMemory( inter->lightTris );
		total += R_TriSurfMemory( inter->pbrLightTris );
		total += R_TriSurfMemory( inter->shadowTris );
	}

	return total;
}

/*
==================
idInteraction::CalcInteractionScissorRectangle
==================
*/
idScreenRect idInteraction::CalcInteractionScissorRectangle( const idFrustum &viewFrustum ) {
	idBounds		projectionBounds;
	idScreenRect	portalRect;
	idScreenRect	scissorRect;

	if ( r_useInteractionScissors.GetInteger() == 0 ) {
		return lightDef->viewLight->scissorRect;
	}

	if ( r_useInteractionScissors.GetInteger() < 0 ) {
		// this is the code from Cass at nvidia, it is more precise, but slower
		return R_CalcIntersectionScissor( lightDef, entityDef, tr.viewDef );
	}

	// the following is Mr.E's code

	// frustum must be initialized and valid
	if ( frustumState == idInteraction::FRUSTUM_UNINITIALIZED || frustumState == idInteraction::FRUSTUM_INVALID ) {
		return lightDef->viewLight->scissorRect;
	}

	// calculate scissors for the portals through which the interaction is visible
	if ( r_useInteractionScissors.GetInteger() > 1 ) {
		areaNumRef_t *area;

		if ( frustumState == idInteraction::FRUSTUM_VALID ) {
			// retrieve all the areas the interaction frustum touches
			for ( areaReference_t *ref = entityDef->entityRefs; ref; ref = ref->ownerNext ) {
				area = entityDef->world->areaNumRefAllocator.Alloc();
				area->areaNum = ref->area->areaNum;
				area->next = frustumAreas;
				frustumAreas = area;
			}
			frustumAreas = tr.viewDef->renderWorld->FloodFrustumAreas( frustum, frustumAreas );
			frustumState = idInteraction::FRUSTUM_VALIDAREAS;
		}

		portalRect.Clear();
		for ( area = frustumAreas; area; area = area->next ) {
			portalRect.Union( entityDef->world->GetAreaScreenRect( area->areaNum ) );
		}
		portalRect.Intersect( lightDef->viewLight->scissorRect );
	} else {
		portalRect = lightDef->viewLight->scissorRect;
	}

	// early out if the interaction is not visible through any portals
	if ( portalRect.IsEmpty() ) {
		return portalRect;
	}

	// calculate bounds of the interaction frustum projected into the view frustum
	if ( lightDef->parms.pointLight ) {
		viewFrustum.ClippedProjectionBounds( frustum, idBox( lightDef->parms.origin, lightDef->parms.lightRadius, lightDef->parms.axis ), projectionBounds );
	} else {
		viewFrustum.ClippedProjectionBounds( frustum, idBox( lightDef->frustumTris->bounds ), projectionBounds );
	}

	if ( projectionBounds.IsCleared() ) {
		return portalRect;
	}

	// derive a scissor rectangle from the projection bounds
	scissorRect = R_ScreenRectFromViewFrustumBounds( projectionBounds );

	// intersect with the portal crossing scissor rectangle
	scissorRect.Intersect( portalRect );

	if ( r_showInteractionScissors.GetInteger() > 0 ) {
		R_ShowColoredScreenRect( scissorRect, lightDef->index );
	}

	return scissorRect;
}

/*
===================
idInteraction::CullInteractionByViewFrustum
===================
*/
bool idInteraction::CullInteractionByViewFrustum( const idFrustum &viewFrustum ) {

	if ( !r_useInteractionCulling.GetBool() ) {
		return false;
	}

	if ( frustumState == idInteraction::FRUSTUM_INVALID ) {
		return false;
	}

	if ( frustumState == idInteraction::FRUSTUM_UNINITIALIZED ) {

		frustum.FromProjection( idBox( entityDef->referenceBounds, entityDef->parms.origin, entityDef->parms.axis ), lightDef->globalLightOrigin, MAX_WORLD_SIZE );

		if ( !frustum.IsValid() ) {
			frustumState = idInteraction::FRUSTUM_INVALID;
			return false;
		}

		if ( lightDef->parms.pointLight ) {
			frustum.ConstrainToBox( idBox( lightDef->parms.origin, lightDef->parms.lightRadius, lightDef->parms.axis ) );
		} else {
			frustum.ConstrainToBox( idBox( lightDef->frustumTris->bounds ) );
		}

		frustumState = idInteraction::FRUSTUM_VALID;
	}

	if ( !viewFrustum.IntersectsFrustum( frustum ) ) {
		return true;
	}

	if ( r_showInteractionFrustums.GetInteger() ) {
		static idVec4 colors[] = { colorRed, colorGreen, colorBlue, colorYellow, colorMagenta, colorCyan, colorWhite, colorPurple };
		tr.viewDef->renderWorld->DebugFrustum( colors[lightDef->index & 7], frustum, ( r_showInteractionFrustums.GetInteger() > 1 ) );
		if ( r_showInteractionFrustums.GetInteger() > 2 ) {
			tr.viewDef->renderWorld->DebugBox( colorWhite, idBox( entityDef->referenceBounds, entityDef->parms.origin, entityDef->parms.axis ) );
		}
	}

	return false;
}

/*
====================
idInteraction::CreateInteraction

Called when a entityDef and a lightDef are both present in a
portalArea, and might be visible.  Performs cull checking before doing the expensive
computations.

References tr.viewCount so lighting surfaces will only be created if the ambient surface is visible,
otherwise it will be marked as deferred.

The results of this are cached and valid until the light or entity change.
====================
*/
void idInteraction::CreateInteraction( const idRenderModel *model ) {
	const idMaterial *	lightShader = lightDef->lightShader;
	const idMaterial*	shader;
	bool				interactionGenerated;
	idBounds			bounds;

	tr.pc.c_createInteractions++;

	R_ShadowMapNoteEntityModel( entityDef, model );

	bounds = model->Bounds( &entityDef->parms );

	// if it doesn't contact the light frustum, none of the surfaces will
	if ( R_CullLocalBox( bounds, entityDef->modelMatrix, 6, lightDef->frustum ) ) {
		MakeEmpty();
		return;
	}

	// use the turbo shadow path
	shadowGen_t shadowGen = SG_DYNAMIC;

	// really large models, like outside terrain meshes, should use
	// the more exactly culled static shadow path instead of the turbo shadow path.
	// FIXME: this is a HACK, we should probably have a material flag.
	if ( bounds[1][0] - bounds[0][0] > 3000 ) {
		shadowGen = SG_STATIC;
	}

	//
	// create slots for each of the model's surfaces
	//
	numSurfaces = model->NumSurfaces();
	surfaces = (surfaceInteraction_t *)R_ClearedStaticAlloc( sizeof( *surfaces ) * numSurfaces );

	// Slots after the current one are still NULL while the loop below runs.
	// Until it finishes, the Vulkan receiver verdict for this interaction
	// covers every surface of the model (R_ShadowMapLightWillUseShadowMaps).
	buildModel = model;
	stencilReceiverGeneration = -1;
	R_ShadowMapReceiverScanChanged( lightDef, this, false );
	shadowVolumesSuppressed = false;

	// The model handed in is the entity's instantiated snapshot, which is
	// always a static model. Whether its volumes are regenerated every time
	// the entity animates is a property of the model it was instantiated from.
	const bool entityModelIsDynamic =
		entityDef->parms.hModel != NULL &&
		entityDef->parms.hModel->IsDynamicModel() != DM_STATIC;
	// AddActiveInteraction never admits a view model (drawn only in, or
	// depth-hacked for, one view) or a depth-hacked model to a shadow map;
	// it casts from its stencil volumes alone. Leaving those volumes out for
	// the map dropped such a model from both representations, and its
	// light's receivers drew unshadowed.
	const bool entityNeverMapped =
		entityDef->parms.allowSurfaceInViewID != 0 ||
		entityDef->parms.weaponDepthHackInViewID != 0 ||
		entityDef->parms.modelDepthHack != 0.0f;

	interactionGenerated = false;
	const bool interactionHasShadows = HasShadows();
	const bool shadowMapsEnabledForInteraction = interactionHasShadows && r_shadows.GetBool() && r_useShadowMap.GetBool();
	const bool translucentShadowMapsEnabledForInteraction =
		shadowMapsEnabledForInteraction &&
		R_TranslucentShadowMapMomentsSupportedForLight( lightDef );
	idVec3 shadowMapLocalLightOrigin;
	R_GlobalPointToLocal( entityDef->modelMatrix,
		lightDef->globalLightOrigin, shadowMapLocalLightOrigin );

	// check each surface in the model
	for ( int c = 0 ; c < numSurfaces ; c++ ) {
		const modelSurface_t	*surf;
		srfTriangles_t	*tri;
	
		surf = model->Surface( c );

		tri = surf->geometry;
		if ( !tri ) {
			continue;
		}

		// determine the shader for this surface, possibly by skinning
		shader = surf->shader;
		shader = R_RemapShaderBySkin( shader, entityDef->parms.customSkin, entityDef->parms.customShader );

		if ( !shader ) {
			continue;
		}

		// try to cull each surface
		if ( R_CullLocalBox( tri->bounds, entityDef->modelMatrix, 6, lightDef->frustum ) ) {
			continue;
		}

		surfaceInteraction_t *sint = &surfaces[c];

		sint->shader = shader;

		// save the ambient tri pointer so we can reject lightTri interactions
		// when the ambient surface isn't in view, and we can get shared vertex
		// and shadow data from the source surface
		sint->ambientTris = tri;

		// "invisible ink" lights and shaders
		if ( shader->Spectrum() != lightShader->Spectrum() ) {
			continue;
		}

		// Fog and blend lights follow the separate `noFog` interaction path.
		if ( R_SurfaceShaderCreatesLightTris( shader, lightShader ) ) {
			if ( tri->ambientViewCount == tr.viewCount ) {
				R_CreateInteractionLightTris( entityDef, lightDef, sint );
			} else {
				// this will be calculated when sint->ambientTris is actually in view
				sint->lightTris = LIGHT_TRIS_DEFERRED;
			}
			interactionGenerated = true;
		}

		const bool allowTranslucentStencilShadowCaster =
			R_TranslucentStencilCasterEligible( shader, r_stencilTranslucentShadows.GetBool() );
		const bool dedicatedCollisionSurface = shader->IsDedicatedCollisionSurface();
		const bool surfaceCanCastInteractionShadow =
			interactionHasShadows &&
			!dedicatedCollisionSurface &&
			( shader->SurfaceCastsShadow() || allowTranslucentStencilShadowCaster );
		const bool surfaceCanCastDedicatedShadowMap =
			shadowMapsEnabledForInteraction &&
			( R_ShadowMapShaderCanCastOpaque( shader ) ||
				( !translucentShadowMapsEnabledForInteraction && R_ShadowMapShaderCanCastStencilParityTranslucent( shader ) ) );
		const bool surfaceCanCastTranslucentShadowMap =
			translucentShadowMapsEnabledForInteraction &&
			R_ShadowMapShaderCanCastTranslucent( shader );
		const bool surfaceCanCastStencilShadowVolume =
			surfaceCanCastInteractionShadow &&
			tri->silEdges != NULL;
		const bool surfaceNeedsShadowLODDecision =
			surfaceCanCastStencilShadowVolume ||
			surfaceCanCastDedicatedShadowMap ||
			surfaceCanCastTranslucentShadowMap;
		const bool shadowLODAdmitted =
			surfaceNeedsShadowLODDecision &&
			R_CachedInteractionShadowLODAdmitted( sint, entityDef );
		sint->shadowStencilEligible =
			surfaceCanCastStencilShadowVolume && shadowLODAdmitted;
		sint->shadowStencilUsesPrelight =
			sint->shadowStencilEligible &&
			R_LightHasRealPrelightModel( lightDef->parms ) &&
			model->IsStaticWorldModel() &&
			r_useOptimizedShadows.GetBool() &&
			!R_ShadowMapsNeedPerSurfaceStencilVolumes( lightDef );

		// A thin panel surrounding its owning point-light origin is excluded
		// from the point depth map. Probe its retail stencil path even when
		// dynamic map use would normally elide volume generation; AddActiveInteraction
		// makes the light sticky only if the probe produces a real volume.
		const bool pointMapPolicyActive =
			shadowMapsEnabledForInteraction &&
			lightDef->parms.pointLight &&
			!lightDef->parms.parallel &&
			r_shadowMapPointLights.GetBool();
		const bool forcePointEmitterStencilGeneration =
			pointMapPolicyActive &&
			sint->shadowStencilEligible &&
			R_ShouldSkipPointLightEmitterCaster( shader, tri,
				shadowMapLocalLightOrigin, lightDef->parms.lightRadius );

		if ( surfaceCanCastDedicatedShadowMap || surfaceCanCastTranslucentShadowMap ) {
			R_RecordShadowMapLODDecision(
				lightDef != NULL ? lightDef->viewLight : NULL,
				shader->Coverage(),
				surfaceCanCastTranslucentShadowMap,
				shadowLODAdmitted );
		}

		if ( ( surfaceCanCastDedicatedShadowMap || surfaceCanCastTranslucentShadowMap ) && shadowLODAdmitted ) {
			// Dedicated shadow maps can consume ambient triangles even when the
			// retail stencil-volume path has no silhouette volume to submit.
			// Translucent moment casters are openQ4-specific, but they are still
			// shadow output and need the same entity-level retail LOD admission.
			interactionGenerated = true;
		}

		// A volume that is thrown away with its interaction is left out while
		// the light renders shadow maps. That is every volume of a dynamic
		// model, which is regenerated each time the entity animates, and
		// every volume under a light that moves, whose interactions are all
		// built again each time it does. lightHasMoved is the engine's own
		// mark for such a light, the one that drops its prelight. storage2's
		// alarm lights built 27 volumes a frame this way and drew none.
		// AddActiveInteraction builds the surfaces again, with their volumes,
		// once the light returns to stencil.
		//
		// The volumes of a static model under a light that has never moved
		// are built once and kept, so that the light's stencil fallback stays
		// instant. They are cheap: about 7 ms and 4 MiB of index lists for
		// all of hub2, 5 to 10 parts in a hundred of what building its
		// interactions takes, and leaving them out would mean building each
		// interaction again whole when the light returned to stencil.
		const bool volumeIsRegenerated =
			entityModelIsDynamic || lightDef->lightHasMoved;
		const bool suppressRegeneratedShadowVolume =
			surfaceCanCastStencilShadowVolume && shadowLODAdmitted &&
			( surfaceCanCastDedicatedShadowMap ||
				surfaceCanCastTranslucentShadowMap ) &&
			!entityNeverMapped &&
			volumeIsRegenerated &&
			!forcePointEmitterStencilGeneration &&
			R_ShadowMapLightWillUseShadowMaps( lightDef );
		if ( suppressRegeneratedShadowVolume ) {
			// shadow ownership stays with this interaction even without volumes
			interactionGenerated = true;
			shadowVolumesSuppressed = true;
		} else if ( sint->shadowStencilEligible ) {

			// if the light has an optimized shadow volume, don't create shadows for any models that are part of the base areas
			if ( !sint->shadowStencilUsesPrelight ) {

				// this is the only place during gameplay (outside the utilities) that R_CreateShadowVolume() is called
				sint->shadowTris = R_CreateShadowVolume( entityDef, tri, lightDef, shadowGen, sint->cullInfo );
				sint->shadowVolumeBuiltEmpty = ( sint->shadowTris == NULL );
				if ( sint->shadowTris ) {
					if ( shader->Coverage() != MC_OPAQUE || ( !r_skipSuppress.GetBool() && entityDef->parms.suppressSurfaceInViewID ) ) {
						// if any surface is a shadow-casting perforated or translucent surface, or the
						// base surface is suppressed in the view (world weapon shadows) we can't use
						// the external shadow optimizations because we can see through some of the faces.
						sint->shadowTris->numShadowIndexesNoCaps = sint->shadowTris->numIndexes;
						sint->shadowTris->numShadowIndexesNoFrontCaps = sint->shadowTris->numIndexes;
					}
					interactionGenerated = true;
				}
			}
		}

		// free the cull information when it's no longer needed
		if ( sint->lightTris != LIGHT_TRIS_DEFERRED ) {
			R_FreeInteractionCullInfo( sint->cullInfo );
		}
	}

	// the slots are final: only the filled ones are receivers from now on
	buildModel = NULL;
	stencilReceiverGeneration = -1;
	R_ShadowMapReceiverScanChanged( lightDef, this, false );

	// if none of the surfaces generated anything, don't even bother checking?
	if ( !interactionGenerated ) {
		MakeEmpty();
	}
}

/*
======================
R_PotentiallyInsideInfiniteShadow

If we know that we are "off to the side" of an infinite shadow volume,
we can draw it without caps in zpass mode
======================
*/
static bool R_PotentiallyInsideInfiniteShadow( const srfTriangles_t *occluder,
											  const idVec3 &localView, const idVec3 &localLight ) {
	idBounds	exp;

	// expand the bounds to account for the near clip plane, because the
	// view could be mathematically outside, but if the near clip plane
	// chops a volume edge, the zpass rendering would fail.
	float	znear = r_znear.GetFloat();
	if ( tr.viewDef->renderView.cramZNear ) {
		znear *= 0.25f;
	}
	float	stretch = znear * 2;	// in theory, should vary with FOV
	exp[0][0] = occluder->bounds[0][0] - stretch;
	exp[0][1] = occluder->bounds[0][1] - stretch;
	exp[0][2] = occluder->bounds[0][2] - stretch;
	exp[1][0] = occluder->bounds[1][0] + stretch;
	exp[1][1] = occluder->bounds[1][1] + stretch;
	exp[1][2] = occluder->bounds[1][2] + stretch;

	if ( exp.ContainsPoint( localView ) ) {
		return true;
	}
	if ( exp.ContainsPoint( localLight ) ) {
		return true;
	}

	// if the ray from localLight to localView intersects a face of the
	// expanded bounds, we will be inside the projection

	idVec3	ray = localView - localLight;

	// intersect the ray from the view to the light with the near side of the bounds
	for ( int axis = 0; axis < 3; axis++ ) {
		float	d, frac;
		idVec3	hit;

		if ( localLight[axis] < exp[0][axis] ) {
			if ( localView[axis] < exp[0][axis] ) {
				continue;
			}
			d = exp[0][axis] - localLight[axis];
			frac = d / ray[axis];
			hit = localLight + frac * ray;
			hit[axis] = exp[0][axis];
		} else if ( localLight[axis] > exp[1][axis] ) {
			if ( localView[axis] > exp[1][axis] ) {
				continue;
			}
			d = exp[1][axis] - localLight[axis];
			frac = d / ray[axis];
			hit = localLight + frac * ray;
			hit[axis] = exp[1][axis];
		} else {
			continue;
		}

		if ( exp.ContainsPoint( hit ) ) {
			return true;
		}
	}

	// the view is definitely not inside the projected shadow
	return false;
}

/*
==================
R_InteractionMaterialNoSelfShadow

Whether a surface keeps its material's noSelfShadow ownership in this light:
a noSelfShadow receiver catches no shadow from noSelfShadow casters, and a
noSelfShadow caster's shadow reaches only ordinary receivers.  Quake 4 marks
its characters this way so the original stencil shadows never drew faceted
self-shadows across their low-polygon bodies.

openQ4 (#238): with r_shadowMapCharacterSelfShadow, a skinned model (a
character, creature or animated machine) is treated as an ordinary caster and
receiver under a light drawn with shadow maps, whose filtered edges hold up on
those bodies.  It then shadows itself, other characters and noSelfShadow
props.  Stencil-shadowed lights keep the original rule, and so does an entity
that asks for noSelfShadow itself: the players' bodies and their view and
world weapons, whose shadows would otherwise fall on the view weapon.
==================
*/
static bool R_InteractionMaterialNoSelfShadow( const idRenderEntityLocal *entityDef, const idMaterial *material,
		bool shadowMapped ) {
	if ( !material->TestMaterialFlag( MF_NOSELFSHADOW ) ) {
		return false;
	}
	if ( shadowMapped && r_shadowMapCharacterSelfShadow.GetBool() &&
		 entityDef->parms.joints != NULL && entityDef->parms.numJoints > 0 &&
		 !entityDef->parms.noSelfShadow ) {
		return false;
	}
	return true;
}

/*
==================
idInteraction::AddActiveInteraction

Create and add any necessary light and shadow triangles

If the model doesn't have any surfaces that need interactions
with this type of light, it can be skipped, but we might need to
instantiate the dynamic model to find out
==================
*/
void idInteraction::AddActiveInteraction( void ) {
	// This is the only place an interaction is built, and it runs once per
	// interaction per view. One still unbuilt when it returns links no
	// receivers in this view; record that for the receiver scan.
	struct unbuiltVisitMark_t {
		idInteraction *	inter;
		~unbuiltVisitMark_t() {
			if ( inter->IsDeferred() ) {
				inter->unbuiltVisitView = tr.viewCount;
				R_ShadowMapReceiverScanChanged( inter->lightDef, inter, false );
			}
		}
	} unbuiltVisitMark = { this };

	// Probe lights are environment metadata, including interactions prepared
	// at level load before R_AddLightSurfaces applies its per-view probe gate.
	// Never publish those cached interactions into the classic fallback lists.
	if ( lightDef->lightShader != NULL && lightDef->lightShader->HasSpecularProbe() ) {
		return;
	}
	viewLight_t *	vLight;
	viewEntity_t *	vEntity;
	idScreenRect	shadowScissor;
	idScreenRect	lightScissor;
	idVec3			localLightOrigin;
	idVec3			localViewOrigin;
	const bool		interactionHasShadows = HasShadows();
	bool			shadowMapViewFrustumCulled = false;

	vLight = lightDef->viewLight;
	vEntity = entityDef->viewEntity;
	const bool		shadowMapConservativeCandidate =
		interactionHasShadows &&
		R_ShadowMapConservativeCastersEnabled() &&
		// parallel (sun) lights render through the projected path and depend on
		// off-screen casters more than any other light class
		( vLight == NULL || !vLight->pointLight || vLight->parallel || r_shadowMapPointLights.GetBool() );

	if ( shadowMapConservativeCandidate && !R_ShadowMapEntityTouchesConnectedArea( entityDef ) ) {
		R_RecordShadowMapRejectedCaster( vLight, SHADOWMAP_CASTER_REJECT_AREA_DISCONNECTED );
		return;
	}

	// do not waste time culling the interaction frustum if there will be no shadows
	if ( !interactionHasShadows ) {

		// use the entity scissor rectangle
		shadowScissor = vEntity->scissorRect;

	// culling does not seem to be worth it for static world models
	} else if ( entityDef->parms.hModel->IsStaticWorldModel() ) {

		// use the light scissor rectangle
		shadowScissor = vLight->scissorRect;

	} else {

		// try to cull the interaction
		// this will also cull the case where the light origin is inside the
		// view frustum and the entity bounds are outside the view frustum
		if ( CullInteractionByViewFrustum( tr.viewDef->viewFrustum ) ) {
			if ( !shadowMapConservativeCandidate ) {
				return;
			}
			// before the model is built and before the surfaces are walked:
			// a skipped caster is no missing caster
			if ( R_ShadowMapOffscreenLiveCasterSkips( vLight, lightDef, entityDef ) ) {
				R_RecordShadowMapRejectedCaster( vLight, SHADOWMAP_CASTER_REJECT_OFFSCREEN_LIVE );
				return;
			}
			shadowMapViewFrustumCulled = true;
			shadowScissor.Clear();
		} else {
			// calculate the shadow scissor rectangle
			shadowScissor = CalcInteractionScissorRectangle( tr.viewDef->viewFrustum );
		}
	}

	// Shadow maps need caster lists that are not purely receiver-visible.  An
	// off-screen object can still shadow a visible receiver for the same light,
	// so keep building a caster-only interaction when the regular shadow scissor
	// rejected the visible shadow volume.
	const bool shadowScissorWasEmpty = shadowScissor.IsEmpty();
	const bool shadowMapCasterOnly = ( shadowScissorWasEmpty || shadowMapViewFrustumCulled ) && shadowMapConservativeCandidate;
	if ( shadowScissorWasEmpty ) {
		if ( !shadowMapCasterOnly ) {
			return;
		}
		shadowScissor = vLight->scissorRect;
		if ( shadowScissor.IsEmpty() ) {
			shadowScissor = vEntity->scissorRect;
		}
	}

	// We will need the dynamic surface created to make interactions, even if the
	// model itself wasn't visible.  This just returns a cached value after it
	// has been generated once in the view.
	struct shadowOnlyDynamicModelScope_t {
		bool previous;
		explicit shadowOnlyDynamicModelScope_t( bool enable ) : previous( R_PushShadowOnlyDynamicModel( enable ) ) {}
		~shadowOnlyDynamicModelScope_t() { R_PopShadowOnlyDynamicModel( previous ); }
	} shadowOnlyScope( vEntity->scissorRect.IsEmpty() && !entityDef->parms.forceUpdate && !R_RayTracing_IsActiveInFrontEnd() );
	idRenderModel *model = R_EntityDefDynamicModel( entityDef );
	if ( model == NULL || model->NumSurfaces() <= 0 ) {
		return;
	}

	// the dynamic model may have changed since we built the surface list
	if ( !IsDeferred() && entityDef->dynamicModelFrameCount != dynamicModelFrameCount ) {
		FreeSurfaces();
	}
	dynamicModelFrameCount = entityDef->dynamicModelFrameCount;

	// These surfaces were built without their volumes for a light that was
	// going to render shadow maps. An entity that has stopped animating keeps
	// them, and so does every entity under a light that has stopped moving,
	// so build them again once the light returns to stencil for
	// every view: the sticky fallback, an update budget, a receiver that needs
	// stencil. A subview policy alone is not such a return. There the missing
	// volumes already make the map required, and rebuilding would repeat for
	// every frame the main view and a subview share an animating entity.
	if ( !IsDeferred() && shadowVolumesSuppressed
			&& !R_ShadowMapLightWillUseShadowMaps( lightDef, false ) ) {
		FreeSurfaces();
	}

	// actually create the interaction if needed, building light and shadow surfaces as needed
	if ( IsDeferred() ) {
		CreateInteraction( model );
	}

	R_GlobalPointToLocal( vEntity->modelMatrix, lightDef->globalLightOrigin, localLightOrigin );
	R_GlobalPointToLocal( vEntity->modelMatrix, tr.viewDef->renderView.vieworg, localViewOrigin );

	// calculate the scissor as the intersection of the light and model rects
	// this is used for light triangles, but not for shadow triangles
	lightScissor = vLight->scissorRect;
	lightScissor.Intersect( vEntity->scissorRect );

	bool lightScissorsEmpty = lightScissor.IsEmpty();

	// Shadow-map admission policy that is invariant across this interaction's
	// surfaces, hoisted out of the per-surface loop (mirrors CreateInteraction).
	// translucentShadowMapSupported is only consumed when the caster policy is
	// active and the interaction has shadows, so the extra guards keep the
	// default stencil-only configuration from paying the by-name cvar lookup.
	// Disabling shadows intentionally leaves the map chains empty. Do not treat
	// that as failed admission and poison the light's sticky fallback state.
	const bool shadowMapCasterPolicyActive =
		r_shadows.GetBool() && r_useShadowMap.GetBool() &&
		( !vLight->pointLight || vLight->parallel || r_shadowMapPointLights.GetBool() );
	const bool isViewOnlyEntity =
		( entityDef->parms.allowSurfaceInViewID != 0 &&
			entityDef->parms.allowSurfaceInViewID == tr.viewDef->renderView.viewID ) ||
		( entityDef->parms.weaponDepthHackInViewID != 0 &&
			entityDef->parms.weaponDepthHackInViewID == tr.viewDef->renderView.viewID );
	const bool shadowMapsEnabled = r_shadows.GetBool() && r_useShadowMap.GetBool();
	const bool translucentShadowMapSupported =
		interactionHasShadows &&
		shadowMapCasterPolicyActive &&
		shadowMapsEnabled &&
		R_TranslucentShadowMapMomentsSupportedForLight( lightDef );
	// dmap folds every static-world caster of a prelit light into one volume,
	// and retail links that volume as a GLOBAL shadow: it darkens noSelfShadow
	// receivers as well (R_AddOptimizedPrelightShadows). A mapped light draws
	// those casters surface by surface instead, so they keep that ownership.
	// Routed by material, a noSelfShadow pillar or cargo container stopped
	// shadowing the marine behind it, and its light needed a second map.
	const bool prelightOwnsShadows =
		interactionHasShadows &&
		shadowMapCasterPolicyActive &&
		r_useOptimizedShadows.GetBool() &&
		entityDef->parms.hModel != NULL &&
		entityDef->parms.hModel->IsStaticWorldModel() &&
		R_LightHasRealPrelightModel( lightDef->parms );
	// And where the light gives one, they cast as one caster: the front caps
	// of that volume, linked once for the light
	// (R_ShadowMapLinkPrelightCaster). The world surfaces stand aside for it.
	const bool worldCastsFromPrelight =
		prelightOwnsShadows && R_ShadowMapPrelightCaster( lightDef ) != NULL;
	// Entity/light shadow-suppression and light-motion flags are invariant
	// across all surfaces of this interaction; hoist them out of the loop.
	bool shadowSuppressed = false;
	if ( interactionHasShadows && !r_skipSuppress.GetBool() ) {
		if ( entityDef->parms.suppressShadowInViewID &&
			entityDef->parms.suppressShadowInViewID == tr.viewDef->renderView.viewID ) {
			shadowSuppressed = true;
		}
		// A levelshot leaves out the player's view models, so their shadows
		// go with them: a view model can still reach the view as a
		// shadow-only entity of a light it is in.
		if ( R_ShouldSuppressViewModelForLevelshot( tr.viewDef->renderView.viewID,
				entityDef->parms.allowSurfaceInViewID, entityDef->parms.weaponDepthHackInViewID ) ) {
			shadowSuppressed = true;
		}
		if ( entityDef->parms.suppressShadowInLightID &&
			entityDef->parms.suppressShadowInLightID == lightDef->parms.lightId ) {
			shadowSuppressed = true;
		}
	}
	const bool lightHoldsStill = ( interactionHasShadows && !shadowSuppressed && shadowMapCasterPolicyActive )
		? !R_ShadowMapLightIsMoving( lightDef, tr.frameCount )
		: false;

	// for each surface of this entity / light interaction
	for ( int i = 0; i < numSurfaces; i++ ) {
		surfaceInteraction_t *sint = &surfaces[i];

		// see if the base surface is visible, we may still need to add shadows even if empty
		if ( !lightScissorsEmpty && sint->ambientTris && sint->ambientTris->ambientViewCount == tr.viewCount ) {

			// make sure we have created this interaction, which may have been deferred
			// on a previous use that only needed the shadow
			if ( sint->lightTris == LIGHT_TRIS_DEFERRED ) {
				R_CreateInteractionLightTris( vEntity->entityDef, vLight->lightDef, sint );
				R_FreeInteractionCullInfo( sint->cullInfo );
			}

			srfTriangles_t *lightTris = sint->lightTris;

			if ( lightTris ) {

				// try to cull before adding
				// FIXME: this may not be worthwhile. We have already done culling on the ambient,
				// but individual surfaces may still be cropped somewhat more
				if ( lightDef->parms.globalLight || R_ShouldDisableEntityCullingForLevelshot() || !R_CullLocalBox( lightTris->bounds, vEntity->modelMatrix, 5, tr.viewDef->frustum ) ) {

					// make sure the original surface has its ambient cache created
					srfTriangles_t *ambientTris = sint->ambientTris;
					bool canAddLightSurf = true;

					const bool packedAmbientSurface =
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
						( ambientTris->primBatchMesh != NULL );
#else
						false;
#endif

					if ( ambientTris->verts == NULL && !packedAmbientSurface ) {
						canAddLightSurf = false;
					} else {
						if ( packedAmbientSurface ) {
							if ( !R_CreatePackedSurfaceFrameCaches( ambientTris, sint->shader->ReceivesLighting(), true ) ) {
								canAddLightSurf = false;
							}
						} else if ( !ambientTris->ambientCache || ( ambientTris->tempAmbientCache && ambientTris->tempAmbientCacheFrame != tr.frameCount ) ) {
							if ( !R_CreateAmbientCache( ambientTris, sint->shader->ReceivesLighting() ) ) {
								canAddLightSurf = false;
							}
						}

						if ( canAddLightSurf ) {
							lightTris->ambientCache = ambientTris->ambientCache;
							lightTris->tempAmbientCache = ambientTris->tempAmbientCache;
							R_TouchVertexCache( ambientTris->ambientCache );

							// regenerate the lighting cache (for non-vertex program cards) if it has been purged
							if ( !lightTris->lightingCache && !R_CreateLightingCache( entityDef, lightDef, lightTris ) ) {
								canAddLightSurf = false;
							}
						}

						if ( canAddLightSurf ) {
							// touch the light surface so it won't get purged
							// (vertex program cards won't have a light cache at all)
							if ( lightTris->lightingCache ) {
								R_TouchVertexCache( lightTris->lightingCache );
							}

							if ( packedAmbientSurface ) {
								// confine the frame-temp caches to a frame-local copy of
								// the light tris and link that instead (the BSE frame-submit
								// pattern): temp blocks must never be stored across frames
								// on the heap-owned sint->lightTris, because AllocFrameTemp
								// headers (including its static-overflow fallback blocks)
								// are recycled and a stale pointer can alias another
								// surface's live cache when the interaction is later freed
								srfTriangles_t *frameTris = (srfTriangles_t *)R_FrameAlloc( sizeof( *frameTris ) );
								*frameTris = *lightTris;
								frameTris->gpuSkinningJointPaletteAlloc = NULL;
								frameTris->numGpuSkinningJointPaletteAllocJoints = 0;
								lightTris->ambientCache = NULL;
								lightTris->tempAmbientCache = false;
								lightTris->indexCache = NULL;
								lightTris = frameTris;
								if ( r_useIndexBuffers.GetBool() && lightTris->indexes != NULL && lightTris->numIndexes > 0 ) {
									lightTris->indexCache = vertexCache.AllocFrameTemp(
										lightTris->indexes,
										lightTris->numIndexes * sizeof( lightTris->indexes[0] ),
										true );
								} else {
									lightTris->indexCache = NULL;
								}
							} else if ( !lightTris->indexCache && lightTris->indexes != NULL && lightTris->numIndexes > 0
									&& ( R_StaticIndexCacheAllowed( entityDef )
										// a light that reaches the whole surface draws the surface's
										// own list, which rides on the surface's vertex block
										|| ( lightTris->indexes != ambientTris->indexes && R_InteractionIndexBlockDue( sint ) ) ) ) {
								vertexCache.Alloc(
									lightTris->indexes,
									lightTris->numIndexes * sizeof( lightTris->indexes[0] ),
									&lightTris->indexCache,
									true );
							}
							if ( lightTris->indexCache ) {
								R_TouchVertexCache( lightTris->indexCache );
							}
						}
					}

					if ( !canAddLightSurf ) {
						// skip if we were out of vertex memory
						continue;
					}

					// add the surface to the light list
					// Borrow this frame's ambient vertex cache in a frame copy.
					// The heap-owned PBR indexes survive until FreeSurfaces; frame
					// cache handles must never survive there, especially for MD5R.
					srfTriangles_t *pbrLightGeo = NULL;
					if ( sint->pbrLightTris != NULL ) {
						pbrLightGeo = (srfTriangles_t *)R_FrameAlloc( sizeof( *pbrLightGeo ) );
						*pbrLightGeo = *sint->pbrLightTris;
						pbrLightGeo->ambientCache = lightTris->ambientCache;
						pbrLightGeo->tempAmbientCache = lightTris->tempAmbientCache;
						pbrLightGeo->indexCache = NULL;
						pbrLightGeo->gpuSkinningJointPaletteAlloc = NULL;
						pbrLightGeo->numGpuSkinningJointPaletteAllocJoints = 0;
					}

					const idMaterial *surfaceShader = sint->shader;
					const bool materialNoSelfShadow = R_InteractionMaterialNoSelfShadow(
						entityDef, surfaceShader, shadowMapCasterPolicyActive );
					const materialCoverage_t surfaceCoverage = surfaceShader->Coverage();
					const idMaterial *shader = surfaceShader;
					R_GlobalShaderOverride( &shader );
					if ( shader == NULL || !shader->IsDrawn() ) {
						continue;
					}

					// Retail Quake 4 keeps the interaction ownership split anchored to
					// the original surface material, even if a global shader override
					// swaps the shader that will actually be drawn for the light pass.
					if ( surfaceCoverage == MC_TRANSLUCENT ) {
						R_LinkLightSurf( &vLight->translucentInteractions, lightTris, 
							vEntity, lightDef, shader, lightScissor, false, pbrLightGeo );
					} else if ( !lightDef->parms.noShadows && materialNoSelfShadow ) {
						R_LinkLightSurf( &vLight->localInteractions, lightTris, 
							vEntity, lightDef, shader, lightScissor, false, pbrLightGeo );
					} else {
						R_LinkLightSurf( &vLight->globalInteractions, lightTris, 
							vEntity, lightDef, shader, lightScissor, false, pbrLightGeo );
					}
				}
			}
		}

		if ( !interactionHasShadows || shadowSuppressed ) {
			continue;
		}

		if ( sint->shader == NULL || sint->ambientTris == NULL ) {
			continue;
		}

		const idMaterial *shadowShader = sint->shader;

		// Shadow ownership and shadow-admission policy stay tied to the original
		// interaction material. Retail does not let global shader overrides change
		// whether a surface casts or locally routes its shadows. The static world
		// under a prelit light is the exception retail makes: global ownership.
		const bool materialNoSelfShadow = !prelightOwnsShadows
			&& R_InteractionMaterialNoSelfShadow( entityDef, shadowShader, shadowMapCasterPolicyActive );
		const int shadowReceiverMask = materialNoSelfShadow
			? SHADOWMAP_RECEIVER_MASK_GLOBAL
			: ( SHADOWMAP_RECEIVER_MASK_LOCAL | SHADOWMAP_RECEIVER_MASK_GLOBAL );
		bool admittedShadowMapCaster = false;
		bool linkedShadowMapCaster = false;

		// the shadow-map caster policy (spectrum match, emitter-panel geometry
		// check, LOD admission) is per-surface work that only matters when the
		// shadow-map path is active; the default stencil-only configuration
		// skips it entirely, as do point lights the backend will refuse
		// (r_shadowMapPointLights 0 previously built full caster chains the
		// backend never consumed)
		if ( shadowMapCasterPolicyActive ) {
			const bool shadowMapNoSelfShadow = materialNoSelfShadow;
			// The stencil representation settles its LOD verdict when the
			// surfaces are built: one that got a volume casts from it for as
			// long as the interaction lives. The map has to agree. Asked
			// again for every view, it dropped a caster the camera had moved
			// away from (shadow_lod_distance is 768 units for every game
			// entity) while the volume stayed, which reads as a caster the
			// map cannot hold and turned the light to its stencil supplement
			// for good. A surface built without a volume still joins the map
			// once a view's coverage or distance admits it.
			//
			// A static caster of a light that holds still does not answer
			// to the view at all. The LOD saves a far shadow that would be
			// drawn every frame; such a caster is drawn into its light's map
			// once and kept, and admitted by distance it re-rendered that map
			// each time the player crossed its range, in either direction.
			// A light that moves draws its map every frame whatever is in
			// it, so its casters keep the LOD.
			const bool dynamicCasterSurf = R_ShadowMapCasterIsDynamic( entityDef, shadowShader );
			const bool casterLODAdmitted = sint->shadowStencilEligible
				|| ( lightHoldsStill && !dynamicCasterSurf )
				|| R_CachedInteractionShadowLODAdmitted( sint, entityDef );
			const bool skipPointLightEmitterCaster =
				R_CachedShouldSkipPointLightEmitterCaster( sint, vLight, shadowShader, localLightOrigin, lightDef->parms.lightRadius );
			const bool sameSpectrumShadowMapCaster =
				R_ShadowMapShaderSpectrumMatchesLight( shadowShader, lightDef );
			const bool allowShadowMapCaster =
				shadowMapsEnabled &&
				!entityDef->parms.noShadow &&
				!isViewOnlyEntity &&
				vEntity->modelDepthHack == 0.0f &&
				sint->ambientTris != NULL &&
				sameSpectrumShadowMapCaster &&
				// Thin emissive panels can sit directly on their owning point-light origin,
				// which creates long bogus wedge occluders. Reject only that geometric case
				// instead of blanketing the entire textures/common_lights family.
				!skipPointLightEmitterCaster &&
				( R_ShadowMapShaderCanCastOpaque( shadowShader ) ||
					( !translucentShadowMapSupported && R_ShadowMapShaderCanCastStencilParityTranslucent( shadowShader ) ) ) &&
				casterLODAdmitted;
			const bool allowTranslucentShadowMapCaster =
				translucentShadowMapSupported &&
				!entityDef->parms.noShadow &&
				!isViewOnlyEntity &&
				vEntity->modelDepthHack == 0.0f &&
				sint->ambientTris != NULL &&
				sameSpectrumShadowMapCaster &&
				R_ShadowMapShaderCanCastTranslucent( shadowShader ) &&
				casterLODAdmitted;
			admittedShadowMapCaster =
				allowShadowMapCaster ||
				allowTranslucentShadowMapCaster;

			if ( sint->ambientTris != NULL && !allowShadowMapCaster && !allowTranslucentShadowMapCaster ) {
				R_RecordShadowMapRejectedCaster( vLight, R_ClassifyShadowMapCasterReject( entityDef, vEntity, sint, shadowShader, isViewOnlyEntity, translucentShadowMapSupported, skipPointLightEmitterCaster, sameSpectrumShadowMapCaster, casterLODAdmitted ) );
			}

			// The prelight's front caps hold every world triangle stencil casts
			// from, so a world surface that would be drawn into the map, or that
			// stencil has a volume for, is in the map already. A cutout that
			// lies inside the light's box is not: the caster leaves out its
			// caps, and the surface casts through its holes as before
			// (R_ShadowMapPrelightKeepsCutout). One that reaches outside the
			// box casts solid from the caps, as stencil does: drawn whole, it
			// would shadow from where stencil has no volume.
			const bool castsThroughPrelight =
				worldCastsFromPrelight &&
				!R_ShadowMapPrelightKeepsCutout( lightDef, shadowShader, sint->ambientTris ) &&
				( allowShadowMapCaster || sint->shadowStencilEligible );
			if ( castsThroughPrelight ) {
				linkedShadowMapCaster = true;
			} else if ( allowShadowMapCaster ) {
				srfTriangles_t *casterTris = sint->ambientTris;
				const bool haveCasterGeometry = R_EnsureShadowMapCasterCaches( casterTris, entityDef );

				if ( haveCasterGeometry ) {
					R_TouchShadowMapCache( casterTris->ambientCache );
					R_TouchShadowMapCache( casterTris->indexCache );
					R_RecordShadowMapCaster( vLight, entityDef, shadowShader,
						casterTris, false, shadowMapCasterOnly, shadowMapNoSelfShadow, dynamicCasterSurf );

					// dynamic casters go to their own chains so cached static
					// tiles stay valid while they move (composed per frame)
					if ( shadowMapNoSelfShadow ) {
						R_LinkShadowMapCasterSurf( dynamicCasterSurf ? &vLight->localShadowMapDynamicCasters : &vLight->localShadowMapCasters,
							casterTris, vEntity, &entityDef->parms, shadowShader, shadowScissor );
					} else {
						R_LinkShadowMapCasterSurf( dynamicCasterSurf ? &vLight->globalShadowMapDynamicCasters : &vLight->globalShadowMapCasters,
							casterTris, vEntity, &entityDef->parms, shadowShader, shadowScissor );
					}
					linkedShadowMapCaster = true;
				}
			}

			if ( allowTranslucentShadowMapCaster ) {
				srfTriangles_t *casterTris = sint->ambientTris;
				const bool haveCasterGeometry = R_EnsureShadowMapCasterCaches( casterTris, entityDef );

				if ( haveCasterGeometry ) {
					R_TouchShadowMapCache( casterTris->ambientCache );
					R_TouchShadowMapCache( casterTris->indexCache );
					R_RecordShadowMapCaster( vLight, entityDef, shadowShader,
						casterTris, true, shadowMapCasterOnly, shadowMapNoSelfShadow, dynamicCasterSurf );

					if ( shadowMapNoSelfShadow ) {
						R_LinkShadowMapCasterSurf( &vLight->localTranslucentShadowMapCasters,
							casterTris, vEntity, &entityDef->parms, shadowShader, shadowScissor );
					} else {
						R_LinkShadowMapCasterSurf( &vLight->globalTranslucentShadowMapCasters,
							casterTris, vEntity, &entityDef->parms, shadowShader, shadowScissor );
					}
					linkedShadowMapCaster = true;
				}
			}
		}

		srfTriangles_t *shadowTris = sint->shadowTris;
		// Use this surface's cached stencil eligibility as provenance rather than
		// the presence of a generated volume: eligible dynamic volumes may have
		// been suppressed for mapped rendering, and generation/cache setup can
		// fail. Conservative caster-only interactions must retain that same
		// surface's stencil representation when map admission fails, without
		// pulling unrelated or ineligible volumes into the hybrid chains.
		const bool mapMissingCasterNeedsStencil =
			shadowMapCasterPolicyActive &&
			!sint->shadowStencilUsesPrelight &&
			!linkedShadowMapCaster &&
			( admittedShadowMapCaster ||
				( sint->shadowStencilEligible &&
					// Emitter panels are deliberately absent from the depth map.
					// CreateInteraction probes their stencil volume even when
					// volumes would be elided. An empty probe has no occlusion
					// to recover and must not invalidate every other caster.
					( !sint->pointEmitterCasterSkip || shadowTris != NULL ) &&
					// Nor must any other volume that was built and came out
					// empty. A mirror, which no map admits, with its light
					// behind it made the light's maps incomplete with nothing
					// to stamp instead, and their receivers drew unshadowed.
					!sint->shadowVolumeBuiltEmpty ) );
		const bool prelightMapMissingCasterNeedsStencil =
			shadowMapCasterPolicyActive &&
			sint->shadowStencilUsesPrelight &&
			!linkedShadowMapCaster;
		if ( ( mapMissingCasterNeedsStencil ||
				prelightMapMissingCasterNeedsStencil ) &&
			lightDef != NULL ) {
			if ( r_shadowMapReport.GetInteger() >= 2 && !lightDef->shadowMapStencilFallbackSticky ) {
				common->Printf( "SM missing caster: light=%d shader=%s entity=%d model=%s material=%s admitted=%d eligible=%d volume=%d prelight=%d viewOnly=%d depthHack=%g\n",
					lightDef->index, lightDef->lightShader->GetName(), entityDef->index,
					model->Name(), shadowShader->GetName(), admittedShadowMapCaster,
					sint->shadowStencilEligible, shadowTris != NULL,
					sint->shadowStencilUsesPrelight, isViewOnlyEntity, vEntity->modelDepthHack );
			}
			// Keep this light's volume links resident: Vulkan can combine the
			// partial ownership map with per-surface missing-caster volumes,
			// or fall back to the combined prelight volume.
			lightDef->shadowMapStencilFallbackSticky = true;
			lightDef->shadowMapStencilFallbackFrame = tr.frameCount;
			lightDef->shadowMapStencilFallbackCleanViews = 0;
		}
		const bool volumeElidedForShadowMaps =
			shadowTris != NULL &&
			!shadowMapCasterOnly &&
			R_ShadowMapLightWillUseShadowMaps( lightDef );
		// A volume this view goes without because the light is going to render
		// shadow maps: one that exists and is not linked, or one that was left
		// out when the surfaces were built. A back end that then finds nothing
		// to cast in a receiver pass knows from this that the map has failed;
		// without it the light simply has nothing to shadow there
		// (R_ShadowMapEmptyPassHasStencilVolumes).
		const bool volumeSuppressedForShadowMaps =
			shadowTris == NULL &&
			shadowVolumesSuppressed &&
			sint->shadowStencilEligible &&
			!sint->shadowStencilUsesPrelight;
		if ( volumeElidedForShadowMaps || volumeSuppressedForShadowMaps ) {
			vLight->shadowMapElidedStencilMask |= shadowReceiverMask;
		}
		bool mapMissingNeedsVisibleVolume = false;
		bool mappedCasterNeedsVisibleFallbackVolume = false;

		if ( shadowMapCasterPolicyActive ) {
			if ( sint->shadowStencilUsesPrelight ) {
				// Static-world per-surface volumes are replaced by one combined
				// prelight volume. R_AddOptimizedPrelightShadows resolves these
				// pending masks after its whole-volume cull/resource checks.
				vLight->shadowMapPrelightStencilRequiredMask |=
					shadowReceiverMask;
				if ( !linkedShadowMapCaster ) {
					vLight->shadowMapPrelightMapMissingMask |=
						shadowReceiverMask;
				}
			} else if ( linkedShadowMapCaster ) {
				// A mapped-only/expanded caster cannot be recovered by a
				// different surface's volume. Treat a backend map miss as
				// fail-closed even when this light has other stencil surfs.
				if ( shadowTris == NULL || volumeElidedForShadowMaps ) {
					vLight->shadowMapIncompleteStencilMask |=
						shadowReceiverMask;
				} else {
					mappedCasterNeedsVisibleFallbackVolume = true;
				}
			} else if ( mapMissingCasterNeedsStencil ) {
				// If the usable volume survives the per-view cull below, this
				// stock stencil caster is absent from the ownership map. An
				// admitted mapped caster whose geometry-cache setup failed
				// follows the same path so it cannot silently disappear from
				// both representations.
				if ( shadowTris == NULL || volumeElidedForShadowMaps ) {
					vLight->shadowMapIncompleteMapMask |=
						shadowReceiverMask;
					vLight->shadowMapIncompleteStencilMask |=
						shadowReceiverMask;
					vLight->shadowMapHybridIncompleteMask |=
						shadowReceiverMask;
				} else {
					mapMissingNeedsVisibleVolume = true;
				}
			}
		}

		// the shadows will always have to be added, unless we can tell they
		// are from a surface in an unconnected area, or the light renders
		// shadow maps this frame and its stencil volumes would go unused
		const bool shouldLinkShadowVolume =
			shadowTris != NULL &&
			( !shadowMapCasterOnly ||
				mappedCasterNeedsVisibleFallbackVolume ||
				mapMissingNeedsVisibleVolume );
		if ( shouldLinkShadowVolume &&
			!volumeElidedForShadowMaps ) {

			// cull static shadows that have a non-empty bounds
			// dynamic shadows that use the turboshadow code will not have valid
			// bounds, because the perspective projection extends them to infinity
			if ( !shadowMapCasterOnly &&
				r_useShadowCulling.GetBool() &&
				!R_ShouldDisableEntityCullingForLevelshot() &&
				!shadowTris->bounds.IsCleared() ) {
				if ( R_CullLocalBox( shadowTris->bounds, vEntity->modelMatrix, 5, tr.viewDef->frustum ) ) {
					continue;
				}
			}

			if ( mapMissingNeedsVisibleVolume ) {
				vLight->shadowMapIncompleteMapMask |= shadowReceiverMask;
			}
			if ( !R_EnsureInteractionShadowCache( sint, entityDef ) ) {
				if ( shadowMapCasterPolicyActive &&
					( linkedShadowMapCaster ||
						mapMissingNeedsVisibleVolume ) ) {
					vLight->shadowMapIncompleteStencilMask |=
						shadowReceiverMask;
					if ( mapMissingNeedsVisibleVolume ) {
						vLight->shadowMapHybridIncompleteMask |=
							shadowReceiverMask;
					}
				}
				continue;
			}

			// see if we can avoid using the shadow volume caps
			bool inside = R_PotentiallyInsideInfiniteShadow( sint->ambientTris, localViewOrigin, localLightOrigin );

			const drawSurf_t **fullShadowChain = materialNoSelfShadow
				? &vLight->localShadows
				: &vLight->globalShadows;
			const bool linkedFullShadowVolume = R_LinkLightSurf(
				fullShadowChain, shadowTris, vEntity, lightDef, NULL,
				shadowScissor, inside );
			if ( shadowMapCasterPolicyActive &&
				( linkedShadowMapCaster ||
					mapMissingNeedsVisibleVolume ) &&
				!linkedFullShadowVolume ) {
				vLight->shadowMapIncompleteStencilMask |=
					shadowReceiverMask;
			}

			if ( mapMissingNeedsVisibleVolume ) {
				const drawSurf_t **supplementChain = materialNoSelfShadow
					? &vLight->localShadowMapStencilSupplements
					: &vLight->globalShadowMapStencilSupplements;
				const bool linkedStencilSupplement = R_LinkLightSurf(
					supplementChain, shadowTris, vEntity, lightDef, NULL,
					shadowScissor, inside );
				if ( !linkedStencilSupplement ) {
					vLight->shadowMapHybridIncompleteMask |=
						shadowReceiverMask;
				}
			}
		}
	}
}

/*
===================
R_ShowInteractionMemory_f
===================
*/
void R_ShowInteractionMemory_f( const idCmdArgs &args ) {
	int total = 0;
	int entities = 0;
	int interactions = 0;
	int deferredInteractions = 0;
	int emptyInteractions = 0;
	int lightTris = 0;
	int lightTriVerts = 0;
	int lightTriIndexes = 0;
	int shadowTris = 0;
	int shadowTriVerts = 0;
	int shadowTriIndexes = 0;

	if ( tr.primaryWorld == NULL ) {
		common->Printf( "No primary render world loaded.\n" );
		return;
	}

	for ( int i = 0; i < tr.primaryWorld->entityDefs.Num(); i++ ) {
		idRenderEntityLocal	*def = tr.primaryWorld->entityDefs[i];
		if ( !def ) {
			continue;
		}
		if ( def->firstInteraction == NULL ) {
			continue;
		}
		entities++;

		for ( idInteraction *inter = def->firstInteraction; inter != NULL; inter = inter->entityNext ) {
			interactions++;
			total += inter->MemoryUsed();

			if ( inter->IsDeferred() ) {
				deferredInteractions++;
				continue;
			}
			if ( inter->IsEmpty() ) {
				emptyInteractions++;
				continue;
			}

			for ( int j = 0; j < inter->numSurfaces; j++ ) {
				surfaceInteraction_t *srf = &inter->surfaces[j];

				if ( srf->lightTris && srf->lightTris != LIGHT_TRIS_DEFERRED ) {
					lightTris++;
					lightTriVerts += srf->lightTris->numVerts;
					lightTriIndexes += srf->lightTris->numIndexes;
				}
				if ( srf->shadowTris ) {
					shadowTris++;
					shadowTriVerts += srf->shadowTris->numVerts;
					shadowTriIndexes += srf->shadowTris->numIndexes;
				}
			}
		}
	}

	common->Printf( "%i entities with %i total interactions totalling %ik\n", entities, interactions, total / 1024 );
	common->Printf( "%i deferred interactions, %i empty interactions\n", deferredInteractions, emptyInteractions );
	common->Printf( "%5i indexes %5i verts in %5i light tris\n", lightTriIndexes, lightTriVerts, lightTris );
	common->Printf( "%5i indexes %5i verts in %5i shadow tris\n", shadowTriIndexes, shadowTriVerts, shadowTris );
}
