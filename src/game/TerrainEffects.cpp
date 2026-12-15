#include "../idlib/precompiled.h"
#pragma hdrstop

#include "Game_local.h"
#include "TerrainEffects.h"

namespace {

const char *const TERRAIN_EFFECTS_DEF_NAME = "terrain_effects_openq4";

static bool ContainsTokenCaseInsensitive( const char *haystack, const char *needle ) {
	if ( haystack == NULL || needle == NULL || needle[ 0 ] == '\0' ) {
		return false;
	}
	return idStr::FindText( haystack, needle, false ) >= 0;
}

static void NormalizeEffectDeclPath( const char *effectName, idStr &outPath ) {
	outPath = ( effectName != NULL ) ? effectName : "";
	outPath.BackSlashesToSlashes();
	outPath.ToLower();
	outPath.StripFileExtension();
}

static const char *LookupTerrainEffectPath( const idDict &terrainDict, const char *effectPath ) {
	if ( effectPath == NULL || effectPath[ 0 ] == '\0' ) {
		return "";
	}
	idStr normalized;
	NormalizeEffectDeclPath( effectPath, normalized );
	if ( normalized.IsEmpty() ) {
		return "";
	}
	idStr key( "fx_terrain_" );
	key += normalized;
	return terrainDict.GetString( key.c_str(), "" );
}

} // namespace

/*
================
G_IsExplicitLooseTerrainTypeName
================
*/
bool G_IsExplicitLooseTerrainTypeName( const char *materialTypeName ) {
	if ( materialTypeName == NULL || materialTypeName[ 0 ] == '\0' ) {
		return false;
	}

	return !idStr::Icmp( materialTypeName, "sand" ) ||
		!idStr::Icmp( materialTypeName, "dirt" ) ||
		!idStr::Icmp( materialTypeName, "gravel" );
}

/*
================
G_IsTerrainRemappableEffectKey
================
*/
bool G_IsTerrainRemappableEffectKey( const char *effectName ) {
	if ( effectName == NULL || effectName[ 0 ] == '\0' ) {
		return false;
	}

	return !idStr::Icmp( effectName, "fx_impact" ) ||
		!idStr::Icmp( effectName, "fx_detonate" ) ||
		!idStr::Icmp( effectName, "fx_explode" );
}

/*
================
G_IsSandOrTerrainSurfaceName
================
*/
bool G_IsSandOrTerrainSurfaceName( const char *materialName, const char *materialTypeName ) {
	const char *matName = ( materialName != NULL ) ? materialName : "";
	const char *typeName = ( materialTypeName != NULL ) ? materialTypeName : "";

	if ( G_IsExplicitLooseTerrainTypeName( typeName ) ) {
		return true;
	}

	if ( !idStr::Icmp( typeName, "rock" ) ) {
		// Retail Quake 4 tags almost all outdoor sand, dirt, and canyon terrain
		// materials as materialType rock, while a handful of indoor concrete/wall
		// impact blends in terminal.mtr and common_misc.mtr also inherit rock.
		if ( !idStr::Icmpn( matName, "textures/terminal/", 18 ) ||
			!idStr::Icmpn( matName, "textures/common_misc/concrete", 29 ) ) {
			return false;
		}
		return true;
	}

	// Respect any other explicit materialType (metal, concrete, flesh, glass, water, etc.).
	if ( typeName[ 0 ] != '\0' ) {
		return false;
	}

	if ( matName[ 0 ] == '\0' ) {
		return false;
	}

	// Exclude non-terrain shader namespaces that can contain words like "dirty" or "dust".
	if ( !idStr::Icmpn( matName, "textures/decals/", 16 ) ||
		!idStr::Icmpn( matName, "textures/glass/", 15 ) ||
		!idStr::Icmpn( matName, "textures/skies/", 15 ) ||
		!idStr::Icmpn( matName, "gfx/", 4 ) ||
		!idStr::Icmpn( matName, "guis/", 5 ) ||
		!idStr::Icmpn( matName, "models/characters/", 18 ) ||
		!idStr::Icmpn( matName, "models/monsters/", 16 ) ||
		!idStr::Icmpn( matName, "models/weapons/", 15 ) ||
		!idStr::Icmpn( matName, "models/items/", 13 ) ) {
		return false;
	}

	// Retail rock.mtr omits materialType on rock05, rock05a, rock05d, rock05e, and rock05b_rock05g.
	if ( !idStr::Icmpn( matName, "textures/rock/", 14 ) ||
		!idStr::Icmpn( matName, "textures/terrain/", 17 ) ||
		!idStr::Icmpn( matName, "textures/sand/", 14 ) ||
		!idStr::Icmpn( matName, "textures/dirt/", 14 ) ||
		!idStr::Icmpn( matName, "textures/gravel/", 16 ) ||
		!idStr::Icmpn( matName, "textures/canyon/can_dirt", 24 ) ) {
		return true;
	}

	if ( !idStr::Icmpn( matName, "textures/", 9 ) ) {
		if ( ContainsTokenCaseInsensitive( matName, "/sand" ) ||
			ContainsTokenCaseInsensitive( matName, "_sand" ) ||
			ContainsTokenCaseInsensitive( matName, "/dirt" ) ||
			ContainsTokenCaseInsensitive( matName, "_dirt" ) ||
			ContainsTokenCaseInsensitive( matName, "/terrain" ) ||
			ContainsTokenCaseInsensitive( matName, "_terrain" ) ||
			ContainsTokenCaseInsensitive( matName, "/gravel" ) ||
			ContainsTokenCaseInsensitive( matName, "_gravel" ) ) {
			return true;
		}
	}

	return false;
}

/*
================
G_IsSandOrTerrainSurface
================
*/
bool G_IsSandOrTerrainSurface( const idMaterial *material, const rvDeclMatType *materialType ) {
	const char *matName = ( material != NULL ) ? material->GetName() : "";
	const char *typeName = ( materialType != NULL ) ? materialType->GetName() : "";
	return G_IsSandOrTerrainSurfaceName( matName, typeName );
}

/*
================
G_ResolveTerrainEffectVariant
================
*/
const idDecl *G_ResolveTerrainEffectVariant( const idDict &args, const char *effectName, const idDecl *baseEffect, const rvDeclMatType *materialType, const idMaterial *material ) {
	if ( baseEffect == NULL || !G_IsTerrainRemappableEffectKey( effectName ) ) {
		return baseEffect;
	}

	if ( !G_IsSandOrTerrainSurface( material, materialType ) ) {
		return baseEffect;
	}

	const idDict *terrainDict = gameLocal.FindEntityDefDict( TERRAIN_EFFECTS_DEF_NAME, false );
	if ( terrainDict == NULL ) {
		return baseEffect;
	}

	const char *baseMapped = LookupTerrainEffectPath( *terrainDict, baseEffect->GetName() );
	if ( baseMapped == NULL || baseMapped[ 0 ] == '\0' ) {
		return baseEffect;
	}

	const char *mappedEffect = NULL;
	const char *classname = args.GetString( "classname", "" );
	if ( classname != NULL && classname[ 0 ] != '\0' ) {
		idStr classKey( "fx_terrain_class_" );
		classKey += classname;
		classKey.ToLower();

		const bool classHasMpSuffix = ( classKey.Length() >= 3 && !idStr::Icmp( classKey.c_str() + classKey.Length() - 3, "_mp" ) );
		if ( gameLocal.isMultiplayer ) {
			if ( !classHasMpSuffix ) {
				idStr mpClassKey = classKey;
				mpClassKey += "_mp";
				mappedEffect = terrainDict->GetString( mpClassKey.c_str(), "" );
			}
			if ( ( mappedEffect == NULL || mappedEffect[ 0 ] == '\0' ) && classHasMpSuffix ) {
				mappedEffect = terrainDict->GetString( classKey.c_str(), "" );
			}
		} else {
			mappedEffect = terrainDict->GetString( classKey.c_str(), "" );
		}
	}

	// Prefer the entity/hitscan def's own primary effect key when it maps to a terrain
	// variant (for example, retail hitscan_shotgun_pellet inherits fx_impact_rock from
	// hitscan_bullet instead of overriding it with shotgun's own rock impact).
	if ( mappedEffect == NULL || mappedEffect[ 0 ] == '\0' ) {
		const char *primaryEffect = NULL;
		if ( gameLocal.isMultiplayer ) {
			idStr mpKey( effectName );
			mpKey += "_mp";
			primaryEffect = args.GetString( mpKey.c_str(), "" );
		}
		if ( primaryEffect == NULL || primaryEffect[ 0 ] == '\0' ) {
			primaryEffect = args.GetString( effectName, "" );
		}
		mappedEffect = LookupTerrainEffectPath( *terrainDict, primaryEffect );
	}

	if ( mappedEffect == NULL || mappedEffect[ 0 ] == '\0' ) {
		mappedEffect = baseMapped;
	}

	const idDecl *terrainDecl = reinterpret_cast<const idDecl *>( declManager->FindEffect( mappedEffect, false ) );
	if ( terrainDecl == NULL || terrainDecl->IsImplicit() ) {
		return baseEffect;
	}

	return terrainDecl;
}

/*
================
G_ProbeGroundTerrainSurface
================
*/
bool G_ProbeGroundTerrainSurface( const idEntity *ignoreEnt, const idVec3 &origin, const idVec3 &gravityNormal, float probeDist, const idMaterial *&outMaterial, const rvDeclMatType *&outMaterialType ) {
	outMaterial = NULL;
	outMaterialType = NULL;

	if ( probeDist <= 0.0f ) {
		return false;
	}

	idVec3 downDir = gravityNormal;
	if ( downDir.LengthSqr() < 0.001f ) {
		downDir.Set( 0.0f, 0.0f, -1.0f );
	} else {
		downDir.Normalize();
	}

	// Start slightly above the detonation point so resting projectiles and barrels
	// do not start-solid inside the ground plane before tracing downward.
	const idVec3 traceStart = origin - downDir * 4.0f;
	const idVec3 traceEnd = origin + downDir * probeDist;

	trace_t tr;
	gameLocal.TracePoint( ignoreEnt, tr, traceStart, traceEnd, MASK_SOLID, ignoreEnt );
	if ( tr.fraction >= 1.0f ) {
		return false;
	}

	const idMaterial *hitMaterial = tr.c.material;
	const rvDeclMatType *hitMaterialType = tr.c.materialType;
	if ( hitMaterialType == NULL && hitMaterial != NULL ) {
		hitMaterialType = hitMaterial->GetMaterialType();
	}

	if ( !G_IsSandOrTerrainSurface( hitMaterial, hitMaterialType ) ) {
		return false;
	}

	outMaterial = hitMaterial;
	outMaterialType = hitMaterialType;
	return true;
}

/*
================
G_PrecacheTerrainEffects
================
*/
void G_PrecacheTerrainEffects( void ) {
	declManager->FindType( DECL_ENTITYDEF, TERRAIN_EFFECTS_DEF_NAME, false, false );
	const idDict *terrainDict = gameLocal.FindEntityDefDict( TERRAIN_EFFECTS_DEF_NAME, false );
	if ( terrainDict != NULL ) {
		gameLocal.CacheDictionaryMedia( terrainDict );
	}
}
