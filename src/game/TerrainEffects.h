#ifndef __GAME_TERRAIN_EFFECTS_H__
#define __GAME_TERRAIN_EFFECTS_H__

/*
===============================================================================

	openQ4 sand and terrain weapon-impact / explosion effect resolution.

	Retail Quake 4 defines sand, dirt, gravel, and rock material types in
	types.mtt, but assigns materialType rock (or none) to most outdoor terrain
	shaders and only ships concrete or metallic weapon impacts. These helpers
	classify sand/dirt/terrain surfaces and map stock weapon impact and
	explosion effects through the shared terrain_effects_openq4 entityDef
	without duplicating retail weapon defs or materials.

===============================================================================
*/

// Pure name-based classifier (used by runtime and standalone unit tests).
bool			G_IsSandOrTerrainSurfaceName		( const char *materialName, const char *materialTypeName );

// True when the materialType is one of the explicit loose-earth types (sand, dirt, gravel).
bool			G_IsExplicitLooseTerrainTypeName	( const char *materialTypeName );

// True for effect keys eligible for sand/terrain dust/dirt variants (fx_impact, fx_detonate, fx_explode).
bool			G_IsTerrainRemappableEffectKey		( const char *effectName );

// Runtime surface classifier against the struck shader and materialType.
bool			G_IsSandOrTerrainSurface			( const idMaterial *material, const rvDeclMatType *materialType );

// Maps a resolved stock impact/explosion decl to its dust/dirt terrain variant when
// terrain_effects_openq4 defines one; returns baseEffect unchanged otherwise.
const idDecl *	G_ResolveTerrainEffectVariant		( const idDict &args, const char *effectName, const idDecl *baseEffect, const rvDeclMatType *materialType, const idMaterial *material );

// Probes straight down along gravityNormal to detect sand/terrain beneath a ground or near-ground detonation.
bool			G_ProbeGroundTerrainSurface			( const idEntity *ignoreEnt, const idVec3 &origin, const idVec3 &gravityNormal, float probeDist, const idMaterial *&outMaterial, const rvDeclMatType *&outMaterialType );

// Precaches terrain_effects_openq4 and all mapped dust/dirt effect decls.
void			G_PrecacheTerrainEffects			( void );

#endif /* !__GAME_TERRAIN_EFFECTS_H__ */
