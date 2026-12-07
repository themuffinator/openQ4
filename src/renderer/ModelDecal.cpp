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
#include "Model_local.h"

static idCVar r_decalFadeEarlyOut( "r_decalFadeEarlyOut", "1", CVAR_RENDERER | CVAR_BOOL,
	"skip the per-view faded-decal pass for a decal with nothing to remove yet; 0 runs the pass on every decal, for comparison" );
static idCVar r_decalFrustumCull( "r_decalFrustumCull", "1", CVAR_RENDERER | CVAR_BOOL,
	"frustum-cull individual world/entity decal batches before allocating draw geometry; 0 submits every decal on a visible entity, for comparison" );
static idCVar r_decalColorCache( "r_decalColorCache", "1", CVAR_RENDERER | CVAR_BOOL,
	"cache evaluated per-stage decal fade colors while view time is unchanged (non-tic frames and subviews); 0 re-evaluates every view, for comparison" );

namespace {

void R_WriteDrawVertToDemo( idDemoFile *f, const idDrawVert &vert ) {
	f->WriteVec3( vert.xyz );
	f->WriteVec2( vert.st );
	f->WriteVec3( vert.normal );
	f->WriteVec3( vert.tangents[0] );
	f->WriteVec3( vert.tangents[1] );
	f->WriteUnsignedChar( vert.color[0] );
	f->WriteUnsignedChar( vert.color[1] );
	f->WriteUnsignedChar( vert.color[2] );
	f->WriteUnsignedChar( vert.color[3] );
}

bool R_ReadDrawVertFromDemo( idDemoFile *f, idDrawVert &vert ) {
	if ( f->ReadVec3( vert.xyz ) != sizeof( vert.xyz ) ||
		f->ReadVec2( vert.st ) != sizeof( vert.st ) ||
		f->ReadVec3( vert.normal ) != sizeof( vert.normal ) ||
		f->ReadVec3( vert.tangents[0] ) != sizeof( vert.tangents[0] ) ||
		f->ReadVec3( vert.tangents[1] ) != sizeof( vert.tangents[1] ) ||
		f->ReadUnsignedChar( vert.color[0] ) != sizeof( vert.color[0] ) ||
		f->ReadUnsignedChar( vert.color[1] ) != sizeof( vert.color[1] ) ||
		f->ReadUnsignedChar( vert.color[2] ) != sizeof( vert.color[2] ) ||
		f->ReadUnsignedChar( vert.color[3] ) != sizeof( vert.color[3] ) ) {
		return false;
	}
	memset( vert.color2, 0, sizeof( vert.color2 ) );
	return true;
}

bool R_IsFiniteDecalDemoDrawVert( const idDrawVert &vert ) {
	for ( int component = 0; component < 3; component++ ) {
		if ( !std::isfinite( vert.xyz[component] ) || !std::isfinite( vert.normal[component] ) ||
			 !std::isfinite( vert.tangents[0][component] ) || !std::isfinite( vert.tangents[1][component] ) ) {
			return false;
		}
	}
	return std::isfinite( vert.st[0] ) && std::isfinite( vert.st[1] );
}

bool R_IsFiniteDecalProjectionPoint( const idVec3 &point ) {
	return std::isfinite( point.x ) && std::isfinite( point.y ) && std::isfinite( point.z );
}

bool R_RejectDecalDemo( idDemoFile *f, const char *reason ) {
	common->Warning( "Malformed render demo decal: %s; playback stopped safely", reason );
	if ( f != NULL ) {
		f->Close();
	}
	return false;
}

bool R_MaterializePrimBatchDecalTriangles( const srfTriangles_t &sourceTri, srfTriangles_t &tempTri, idDrawVert *tempVerts, glIndex_t *tempIndexes ) {
	memset( &tempTri, 0, sizeof( tempTri ) );
	tempTri.bounds = sourceTri.bounds;
	tempTri.facePlanesCalculated = sourceTri.facePlanesCalculated;
	tempTri.facePlanes = sourceTri.facePlanes;
	tempTri.numVerts = sourceTri.numVerts;
	tempTri.verts = tempVerts;
	tempTri.numIndexes = sourceTri.numIndexes;
	tempTri.indexes = tempIndexes;

	if ( sourceTri.numVerts <= 0 || sourceTri.numIndexes <= 0 ) {
		return false;
	}

	// If the packed surface already exposed a live classic tri view, prefer it
	// for fallback decal projection so dynamic MD5R recipients stay on their
	// current skinned pose instead of reconstructing from packed bind-pose data.
	if ( sourceTri.verts != NULL && sourceTri.indexes != NULL ) {
		memcpy( tempVerts, sourceTri.verts, sourceTri.numVerts * sizeof( tempVerts[0] ) );
		memcpy( tempIndexes, sourceTri.indexes, sourceTri.numIndexes * sizeof( tempIndexes[0] ) );
		return true;
	}

#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	return R_MD5R_CopyPrimBatchTriangles(
		tempVerts,
		tempIndexes,
		reinterpret_cast<const rvMesh *>( sourceTri.primBatchMesh ),
		reinterpret_cast<const rvSilTraceVertT *>( sourceTri.silTraceVerts ) );
#else
	return false;
#endif
}

}

// decalFade	filter 5 0.1
// polygonOffset
// {
// map invertColor( textures/splat )
// blend GL_ZERO GL_ONE_MINUS_SRC
// vertexColor
// clamp
// }

/*
==================
idRenderModelDecal::idRenderModelDecal
==================
*/
idRenderModelDecal::idRenderModelDecal( void ) {
	memset( &tri, 0, sizeof( tri ) );
	tri.verts = verts;
	tri.indexes = indexes;
	material = NULL;
	nextDecal = NULL;
	compacted = false;
	boundsValid = false;
	oldestIndexStartTime = 0.0f;
	cachedColorsValid = false;
	cachedColorTime = 0;
	cachedColorShaderTime = 0.0f;
	cachedColorStages = 0;
}

/*
==================
idRenderModelDecal::~idRenderModelDecal
==================
*/
idRenderModelDecal::~idRenderModelDecal( void ) {
}

/*
==================
idRenderModelDecal::idRenderModelDecal
==================
*/
idRenderModelDecal *idRenderModelDecal::Alloc( void ) {
	return new idRenderModelDecal;
}

/*
==================
idRenderModelDecal::idRenderModelDecal
==================
*/
void idRenderModelDecal::Free( idRenderModelDecal *decal ) {
	delete decal;
}

/*
=================
idRenderModelDecal::CreateProjectionInfo
=================
*/
bool idRenderModelDecal::CreateProjectionInfo( decalProjectionInfo_t &info, const idFixedWinding &winding, const idVec3 &projectionOrigin, const bool parallel, const float fadeDepth, const idMaterial *material, const int startTime ) {

	const int windingPointCount = winding.GetNumPoints();
	if ( windingPointCount != NUM_DECAL_BOUNDING_PLANES - 2 ) {
		common->Printf( "idRenderModelDecal::CreateProjectionInfo: winding must have %d points\n", NUM_DECAL_BOUNDING_PLANES - 2 );
		return false;
	}

	if ( material == NULL ) {
		return false;
	}
	assert( material != NULL );

	info.projectionOrigin = projectionOrigin;
	info.material = material;
	info.parallel = parallel;
	info.fadeDepth = fadeDepth;
	info.startTime = startTime;
	info.maxAngle = material->GetDecalInfo().maxAngle;
	info.force = false;

	// get the winding plane and the depth of the projection volume
	idPlane windingPlane;
	winding.GetPlane( windingPlane );
	float depth = windingPlane.Distance( projectionOrigin );

	// find the bounds for the projection
	winding.GetBounds( info.projectionBounds );
	if ( parallel ) {
		const idVec3 transToProj = windingPlane.Normal() * depth;
		const idVec3 transToFade = windingPlane.Normal() * fadeDepth;
		for ( int i = 0; i < windingPointCount; i++ ) {
			const idVec3 point = winding[i].ToVec3();
			info.projectionBounds.AddPoint( point + transToProj );
			info.projectionBounds.AddPoint( point - transToFade );
		}
	} else {
		info.projectionBounds.AddPoint( projectionOrigin );
	}

	// calculate the world space projection volume bounding planes, positive sides face outside the decal
	if ( parallel ) {
		for ( int i = 0; i < windingPointCount; i++ ) {
			idVec3 edge = winding[(i+1)%windingPointCount].ToVec3() - winding[i].ToVec3();
			info.boundingPlanes[i].Normal().Cross( windingPlane.Normal(), edge );
			info.boundingPlanes[i].Normalize();
			info.boundingPlanes[i].FitThroughPoint( winding[i].ToVec3() );
		}
	} else {
		for ( int i = 0; i < windingPointCount; i++ ) {
			info.boundingPlanes[i].FromPoints( projectionOrigin, winding[i].ToVec3(), winding[(i+1)%windingPointCount].ToVec3() );
		}
	}
	info.boundingPlanes[NUM_DECAL_BOUNDING_PLANES - 2] = windingPlane;
	info.boundingPlanes[NUM_DECAL_BOUNDING_PLANES - 2][3] -= depth;
	info.boundingPlanes[NUM_DECAL_BOUNDING_PLANES - 1] = -windingPlane;

	// fades will be from these plane
	info.fadePlanes[0] = windingPlane;
	info.fadePlanes[0][3] -= fadeDepth;
	info.fadePlanes[1] = -windingPlane;
	info.fadePlanes[1][3] += depth - fadeDepth;

	// calculate the texture vectors for the winding
	float	len, texArea, inva;
	idVec3	temp;
	idVec5	d0, d1;

	const idVec5 &a = winding[0];
	const idVec5 &b = winding[1];
	const idVec5 &c = winding[2];

	d0 = b.ToVec3() - a.ToVec3();
	d0.s = b.s - a.s;
	d0.t = b.t - a.t;
	d1 = c.ToVec3() - a.ToVec3();
	d1.s = c.s - a.s;
	d1.t = c.t - a.t;

	texArea = ( d0[3] * d1[4] ) - ( d0[4] * d1[3] );
	if ( !std::isfinite( texArea ) || idMath::Fabs( texArea ) < 1e-12f ) {
		return false;
	}
	inva = 1.0f / texArea;

    temp[0] = ( d0[0] * d1[4] - d0[4] * d1[0] ) * inva;
    temp[1] = ( d0[1] * d1[4] - d0[4] * d1[1] ) * inva;
    temp[2] = ( d0[2] * d1[4] - d0[4] * d1[2] ) * inva;
	len = temp.Normalize();
	if ( !std::isfinite( len ) || len < 1e-12f ) {
		return false;
	}
	info.textureAxis[0].Normal() = temp * ( 1.0f / len );
	info.textureAxis[0][3] = winding[0].s - ( winding[0].ToVec3() * info.textureAxis[0].Normal() );

    temp[0] = ( d0[3] * d1[0] - d0[0] * d1[3] ) * inva;
    temp[1] = ( d0[3] * d1[1] - d0[1] * d1[3] ) * inva;
    temp[2] = ( d0[3] * d1[2] - d0[2] * d1[3] ) * inva;
	len = temp.Normalize();
	if ( !std::isfinite( len ) || len < 1e-12f ) {
		return false;
	}
	info.textureAxis[1].Normal() = temp * ( 1.0f / len );
	info.textureAxis[1][3] = winding[0].t - ( winding[0].ToVec3() * info.textureAxis[1].Normal() );

	return true;
}

/*
=================
idRenderModelDecal::CreateProjectionInfo
=================
*/
void idRenderModelDecal::GlobalProjectionInfoToLocal( decalProjectionInfo_t &localInfo, const decalProjectionInfo_t &info, const idVec3 &origin, const idMat3 &axis ) {
	float modelMatrix[16];

	R_AxisToModelMatrix( axis, origin, modelMatrix );

	for ( int j = 0; j < NUM_DECAL_BOUNDING_PLANES; j++ ) {
		R_GlobalPlaneToLocal( modelMatrix, info.boundingPlanes[j], localInfo.boundingPlanes[j] );
	}
	R_GlobalPlaneToLocal( modelMatrix, info.fadePlanes[0], localInfo.fadePlanes[0] );
	R_GlobalPlaneToLocal( modelMatrix, info.fadePlanes[1], localInfo.fadePlanes[1] );
	R_GlobalPlaneToLocal( modelMatrix, info.textureAxis[0], localInfo.textureAxis[0] );
	R_GlobalPlaneToLocal( modelMatrix, info.textureAxis[1], localInfo.textureAxis[1] );
	R_GlobalPointToLocal( modelMatrix, info.projectionOrigin, localInfo.projectionOrigin );
	localInfo.projectionBounds = info.projectionBounds;
	localInfo.projectionBounds.TranslateSelf( -origin );
	localInfo.projectionBounds.RotateSelf( axis.Transpose() );
	localInfo.material = info.material;
	localInfo.parallel = info.parallel;
	localInfo.fadeDepth = info.fadeDepth;
	localInfo.startTime = info.startTime;
	localInfo.maxAngle = info.maxAngle;
	localInfo.force = info.force;
}

/*
=================
idRenderModelDecal::AddWinding
=================
*/
void idRenderModelDecal::AddWinding( const idWinding &w, const idMaterial *decalMaterial, const idPlane fadePlanes[2], float fadeDepth, int startTime ) {
	int i;
	float invFadeDepth, fade;
	const int windingPointCount = w.GetNumPoints();
	if ( decalMaterial == NULL || windingPointCount < 3 ) {
		return;
	}

	// A clipped winding can exceed a single decal's vertex/index budget (up to 64
	// points on idFixedWinding vs 21 max points per decal). Split oversized fans
	// into bounded chunks so we never recurse infinitely on empty nextDecals.
	const int maxSingleWindingPoints = Min( MAX_DECAL_VERTS - 1, ( ( MAX_DECAL_INDEXES - 1 ) / 3 ) + 2 );
	if ( windingPointCount > maxSingleWindingPoints ) {
		for ( int start = 1; start + 1 < windingPointCount; start += ( maxSingleWindingPoints - 2 ) ) {
			const int end = Min( start + maxSingleWindingPoints - 2, windingPointCount - 1 );
			idFixedWinding chunk;
			chunk.AddPoint( w[0] );
			for ( int p = start; p <= end; p++ ) {
				chunk.AddPoint( w[p] );
			}
			AddWinding( chunk, decalMaterial, fadePlanes, fadeDepth, startTime );
		}
		return;
	}

	const int neededIndexes = ( windingPointCount - 2 ) * 3;
	idRenderModelDecal *decal = this;
	while ( !( ( decal->material == NULL || decal->material == decalMaterial ) &&
			decal->tri.numVerts + windingPointCount < MAX_DECAL_VERTS &&
			decal->tri.numIndexes + neededIndexes < MAX_DECAL_INDEXES ) ) {
		if ( !decal->nextDecal ) {
			decal->nextDecal = idRenderModelDecal::Alloc();
		}
		decal = decal->nextDecal;
	}

	decal->material = decalMaterial;
	decal->compacted = false;
	decal->boundsValid = false;
	decal->cachedColorsValid = false;

	// add to this decal
	const bool validFadeDepth = std::isfinite( fadeDepth ) && idMath::Fabs( fadeDepth ) > 1e-6f;
	invFadeDepth = validFadeDepth ? ( -1.0f / fadeDepth ) : 0.0f;

	for ( i = 0; i < windingPointCount; i++ ) {
		if ( validFadeDepth ) {
			fade = fadePlanes[0].Distance( w[i].ToVec3() ) * invFadeDepth;
			if ( fade < 0.0f ) {
				fade = fadePlanes[1].Distance( w[i].ToVec3() ) * invFadeDepth;
			}
			if ( fade < 0.0f ) {
				fade = 0.0f;
			} else if ( fade > 0.99f ) {
				fade = 1.0f;
			}
			fade = 1.0f - fade;
		} else {
			fade = 1.0f;
		}
		decal->vertDepthFade[decal->tri.numVerts + i] = fade;
		decal->vertLifeSpan[decal->tri.numVerts + i] = 0.0f;
		decal->tri.verts[decal->tri.numVerts + i].Clear();
		decal->tri.verts[decal->tri.numVerts + i].xyz = w[i].ToVec3();
		decal->tri.verts[decal->tri.numVerts + i].st[0] = w[i].s;
		decal->tri.verts[decal->tri.numVerts + i].st[1] = w[i].t;
		decal->tri.verts[decal->tri.numVerts + i].color[0] = 255;
		decal->tri.verts[decal->tri.numVerts + i].color[1] = 255;
		decal->tri.verts[decal->tri.numVerts + i].color[2] = 255;
		decal->tri.verts[decal->tri.numVerts + i].color[3] = 255;
	}
	for ( i = 2; i < windingPointCount; i++ ) {
		decal->tri.indexes[decal->tri.numIndexes + 0] = decal->tri.numVerts;
		decal->tri.indexes[decal->tri.numIndexes + 1] = decal->tri.numVerts + i - 1;
		decal->tri.indexes[decal->tri.numIndexes + 2] = decal->tri.numVerts + i;
		decal->indexStartTime[decal->tri.numIndexes] =
		decal->indexStartTime[decal->tri.numIndexes + 1] =
		decal->indexStartTime[decal->tri.numIndexes + 2] = (float)startTime;
		decal->tri.numIndexes += 3;
	}
	decal->tri.numVerts += windingPointCount;
	decal->tri.tangentsCalculated = false;
	decal->tri.facePlanesCalculated = false;
}

/*
=================
idRenderModelDecal::AddDepthFadedWinding
=================
*/
void idRenderModelDecal::AddDepthFadedWinding( const idWinding &w, const idMaterial *decalMaterial, const idPlane fadePlanes[2], float fadeDepth, int startTime ) {
	idFixedWinding front, back;

	front = w;
	if ( front.Split( &back, fadePlanes[0], 0.1f ) == SIDE_CROSS ) {
		AddWinding( back, decalMaterial, fadePlanes, fadeDepth, startTime );
	}

	if ( front.Split( &back, fadePlanes[1], 0.1f ) == SIDE_CROSS ) {
		AddWinding( back, decalMaterial, fadePlanes, fadeDepth, startTime );
	}

	AddWinding( front, decalMaterial, fadePlanes, fadeDepth, startTime );
}

/*
=================
idRenderModelDecal::CreateDecal
=================
*/
void idRenderModelDecal::CreateDecal( const idRenderModel *model, const decalProjectionInfo_t &localInfo ) {
	if ( model == NULL || localInfo.material == NULL ) {
		return;
	}
	// check all model surfaces
	const int surfaceCount = model->NumSurfaces();
	for ( int surfNum = 0; surfNum < surfaceCount; surfNum++ ) {
		const modelSurface_t *surf = model->Surface( surfNum );

		// if no geometry or no shader
		if ( !surf->geometry || !surf->shader ) {
			continue;
		}

		// decals and overlays use the same rules
		if ( !localInfo.force && !surf->shader->AllowOverlays() ) {
			continue;
		}

		srfTriangles_t *stri = surf->geometry;

		// if the triangle bounds do not overlap with projection bounds
		if ( !localInfo.projectionBounds.IntersectsBounds( stri->bounds ) ) {
			continue;
		}

		// Packed MD5R surfaces keep their canonical draw data in the prim batch.
		// Prefer the native sil-trace projector when the packed mesh state is
		// usable; fall back to a transient classic view otherwise.
		#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
		srfTriangles_t tempTri;
		OPENQ4_ALLOC16_SCRATCH( idDrawVert, tempVerts, stri->primBatchMesh != NULL ? stri->numVerts : 0 );
		OPENQ4_ALLOC16_SCRATCH( glIndex_t, tempIndexes, stri->primBatchMesh != NULL ? stri->numIndexes : 0 );
		if ( stri->primBatchMesh != NULL ) {
			if ( R_MD5R_CreateDecalTriangles( this, *stri, localInfo ) ) {
				continue;
			}

			if ( !R_MaterializePrimBatchDecalTriangles( *stri, tempTri, tempVerts, tempIndexes ) ) {
				continue;
			}
			stri = &tempTri;
		}
		#endif

		if ( stri->numVerts <= 0 || stri->numIndexes < 3 || stri->verts == NULL || stri->indexes == NULL ) {
			continue;
		}

		// allocate memory for the cull bits
		const int cullByteCount = ( stri->numVerts + 3 ) & ~3;
		OPENQ4_ALLOC16_SCRATCH( byte, cullBits, cullByteCount );

		// catagorize all points by the planes
		SIMDProcessor->DecalPointCull( cullBits, localInfo.boundingPlanes, stri->verts, stri->numVerts );

		// find triangles inside the projection volume
		for ( int triNum = 0, index = 0; index + 2 < stri->numIndexes; index += 3, triNum++ ) {
			int v1 = stri->indexes[index+0];
			int v2 = stri->indexes[index+1];
			int v3 = stri->indexes[index+2];
			if ( static_cast<unsigned int>( v1 ) >= static_cast<unsigned int>( stri->numVerts ) ||
				 static_cast<unsigned int>( v2 ) >= static_cast<unsigned int>( stri->numVerts ) ||
				 static_cast<unsigned int>( v3 ) >= static_cast<unsigned int>( stri->numVerts ) ) {
				continue;
			}

			// skip triangles completely off one side
			if ( cullBits[v1] & cullBits[v2] & cullBits[v3] ) {
				continue;
			}

			// skip back facing triangles
			if ( stri->facePlanes && stri->facePlanesCalculated ) {
				const float facing = stri->facePlanes[triNum].Normal() * localInfo.boundingPlanes[NUM_DECAL_BOUNDING_PLANES - 2].Normal();
				if ( facing < localInfo.maxAngle ) {
					continue;
				}
			}

			// create a winding with texture coordinates for the triangle
			idFixedWinding fw;
			fw.SetNumPoints( 3 );
			bool projectionValid = true;
			for ( int j = 0; j < 3; j++ ) {
				const idVec3 position = stri->verts[stri->indexes[index+j]].xyz;
				if ( !R_IsFiniteDecalProjectionPoint( position ) ) {
					projectionValid = false;
					break;
				}

				fw[j] = position;
				idVec3 texturePoint = position;
				if ( !localInfo.parallel ) {
					const idVec3 dir = position - localInfo.projectionOrigin;
					float scale;
					if ( !localInfo.boundingPlanes[NUM_DECAL_BOUNDING_PLANES - 1].RayIntersection( position, dir, scale ) ||
						 !std::isfinite( scale ) ) {
						projectionValid = false;
						break;
					}
					texturePoint = position + scale * dir;
					if ( !R_IsFiniteDecalProjectionPoint( texturePoint ) ) {
						projectionValid = false;
						break;
					}
				}

				fw[j].s = localInfo.textureAxis[0].Distance( texturePoint );
				fw[j].t = localInfo.textureAxis[1].Distance( texturePoint );
				if ( !std::isfinite( fw[j].s ) || !std::isfinite( fw[j].t ) ) {
					projectionValid = false;
					break;
				}
			}
			if ( !projectionValid ) {
				continue;
			}

			int orBits = cullBits[v1] | cullBits[v2] | cullBits[v3];

			// clip the exact surface triangle to the projection volume
			for ( int j = 0; j < NUM_DECAL_BOUNDING_PLANES; j++ ) {
				if ( orBits & ( 1 << j ) ) {
					if ( !fw.ClipInPlace( -localInfo.boundingPlanes[j] ) ) {
						break;
					}
				}
			}

			if ( fw.GetNumPoints() == 0 ) {
				continue;
			}

			AddDepthFadedWinding( fw, localInfo.material, localInfo.fadePlanes, localInfo.fadeDepth, localInfo.startTime );
		}
	}
}

/*
=====================
idRenderModelDecal::RemoveFadedDecals
=====================
*/
idRenderModelDecal *idRenderModelDecal::RemoveFadedDecals( idRenderModelDecal *decals, int time ) {
	int inUse[MAX_DECAL_VERTS];
	idRenderModelDecal *head = NULL;
	idRenderModelDecal **tail = &head;
	const bool fadeEarlyOut = r_decalFadeEarlyOut.GetBool();

	for ( idRenderModelDecal *cur = decals; cur != NULL; ) {
		idRenderModelDecal *nextDecal = cur->nextDecal;
		cur->nextDecal = NULL;

		// free the decals if no material set
		if ( cur->material == NULL ) {
			Free( cur );
			cur = nextDecal;
			continue;
		}

		const int oldNumIndexes = cur->tri.numIndexes;
		const int oldNumVerts = cur->tri.numVerts;
		const decalInfo_t decalInfo = cur->material->GetDecalInfo();
		const int minTime = time - decalInfo.stayTime;
		bool geometryChanged = false;

		// every triangle starts after oldestIndexStartTime and every vertex is
		// referenced: the pass below would keep all of it and move nothing
		if ( cur->compacted && cur->oldestIndexStartTime > (float)minTime && fadeEarlyOut ) {
			*tail = cur;
			tail = &cur->nextDecal;
			cur = nextDecal;
			continue;
		}

		float oldestKept = idMath::INFINITY;
		int newNumIndexes = 0;
		for ( int i = 0; i + 2 < cur->tri.numIndexes; i += 3 ) {
			if ( cur->indexStartTime[i] > (float)minTime ) {
				// keep this triangle
				oldestKept = Min( oldestKept, cur->indexStartTime[i] );
				if ( newNumIndexes != i ) {
					for ( int j = 0; j < 3; j++ ) {
						cur->tri.indexes[newNumIndexes+j] = cur->tri.indexes[i+j];
						cur->indexStartTime[newNumIndexes+j] = cur->indexStartTime[i+j];
					}
				}
				newNumIndexes += 3;
			}
		}

		// free the decals if all triangles faded away
		if ( newNumIndexes == 0 ) {
			Free( cur );
			cur = nextDecal;
			continue;
		}

		cur->tri.numIndexes = newNumIndexes;
		if ( newNumIndexes != oldNumIndexes ) {
			geometryChanged = true;
		}

		memset( inUse, 0, sizeof( inUse ) );
		for ( int i = 0; i < cur->tri.numIndexes; i++ ) {
			inUse[cur->tri.indexes[i]] = 1;
		}

		int newNumVerts = 0;
		for ( int i = 0; i < cur->tri.numVerts; i++ ) {
			if ( !inUse[i] ) {
				geometryChanged = true;
				continue;
			}
			if ( newNumVerts != i ) {
				geometryChanged = true;
			}
			cur->tri.verts[newNumVerts] = cur->tri.verts[i];
			cur->vertDepthFade[newNumVerts] = cur->vertDepthFade[i];
			cur->vertLifeSpan[newNumVerts] = cur->vertLifeSpan[i];
			inUse[i] = newNumVerts;
			newNumVerts++;
		}
		if ( newNumVerts != oldNumVerts ) {
			geometryChanged = true;
		}
		cur->tri.numVerts = newNumVerts;

		for ( int i = 0; i < cur->tri.numIndexes; i++ ) {
			const glIndex_t oldIndex = cur->tri.indexes[i];
			const glIndex_t newIndex = inUse[oldIndex];
			if ( newIndex != oldIndex ) {
				geometryChanged = true;
			}
			cur->tri.indexes[i] = newIndex;
		}

		if ( geometryChanged ) {
			cur->tri.tangentsCalculated = false;
			cur->tri.facePlanesCalculated = false;
			cur->boundsValid = false;
			cur->cachedColorsValid = false;
		}

		cur->compacted = true;
		cur->oldestIndexStartTime = oldestKept;

		*tail = cur;
		tail = &cur->nextDecal;
		cur = nextDecal;
	}

	return head;
}

/*
=====================
idRenderModelDecal::AddDecalDrawSurf
=====================
*/
void idRenderModelDecal::AddDecalDrawSurf( viewEntity_t *space ) {
	if ( r_skipDecals.GetBool() || space == NULL || material == NULL || tri.numIndexes == 0 || tri.numVerts == 0 ) {
		return;
	}

	if ( !boundsValid ) {
		R_BoundTriSurf( &tri );
		boundsValid = true;
	}
	if ( r_decalFrustumCull.GetBool()
			&& r_useEntityCulling.GetBool()
			&& !space->weaponDepthHack
			&& space->modelDepthHack == 0.0f
			&& !R_ShouldDisableEntityCullingForLevelshot()
			&& R_CullLocalBox( tri.bounds, space->modelMatrix, 5, tr.viewDef->frustum ) ) {
		return;
	}

	const decalInfo_t decalInfo = material->GetDecalInfo();
	const int stayTime = ( decalInfo.stayTime > 0 ) ? decalInfo.stayTime : 1;
	const float stayTimeFloat = (float)stayTime;
	const float renderTime = (float)tr.viewDef->renderView.time;
	const int numStages = material->GetNumStages();
	const int vertexBytes = tri.numVerts * sizeof( idDrawVert );
	const int decalColorStride = tri.numVerts * 4;
	const int totalColorBytes = decalColorStride * numStages;
	const int totalAmbientBytes = vertexBytes + totalColorBytes;
	byte *vertexAndColorData = (byte *)R_FrameAlloc( totalAmbientBytes );
	idDrawVert *uploadedVerts = reinterpret_cast<idDrawVert *>( vertexAndColorData );
	byte *stageColors = vertexAndColorData + vertexBytes;

	// Projected decals are built from clipped positions/UVs only. Rebuild the
	// tangent basis from that projected mesh so direct-light and shadow-map
	// receivers don't use stale or undefined normals/tangents.
	if ( tri.numVerts > 0 && tri.numIndexes > 0 && !tri.tangentsCalculated ) {
		R_DeriveTangents( &tri, false );
	}

	memcpy( vertexAndColorData, tri.verts, vertexBytes );

	tr.pc.c_numDecalIndexes += tri.numIndexes;

	if ( numStages > 0 && tri.numVerts > 0 ) {
		const bool cacheHit = r_decalColorCache.GetBool()
			&& cachedColorsValid
			&& cachedColorTime == tr.viewDef->renderView.time
			&& cachedColorShaderTime == tr.frameShaderTime
			&& cachedColorStages == numStages;
		if ( cacheHit ) {
			memcpy( stageColors, cachedStageColors, totalColorBytes );
		} else {
			memset( vertLifeSpan, 0, tri.numVerts * sizeof( vertLifeSpan[0] ) );
			for ( int indexBase = 0; indexBase < tri.numIndexes; indexBase += 3 ) {
				float life = renderTime - indexStartTime[indexBase];
				if ( life > stayTimeFloat ) {
					continue;
				}
				if ( life < 0.0f ) {
					life = 0.0f;
				}
				life /= stayTimeFloat;
				vertLifeSpan[tri.indexes[indexBase + 0]] = life;
				vertLifeSpan[tri.indexes[indexBase + 1]] = life;
				vertLifeSpan[tri.indexes[indexBase + 2]] = life;
			}

			const int numRegisters = ( material->GetNumRegisters() > EXP_REG_NUM_PREDEFINED ) ? material->GetNumRegisters() : EXP_REG_NUM_PREDEFINED;
			float *regs = (float *)_alloca16( numRegisters * sizeof( regs[0] ) );
			float shaderParms[MAX_ENTITY_SHADER_PARMS];

			memset( stageColors, 0, totalColorBytes );
			memset( shaderParms, 0, sizeof( shaderParms ) );

			for ( int stage = 0; stage < numStages; stage++ ) {
				const shaderStage_t *pStage = material->GetStage( stage );
				byte *stageColor = stageColors + stage * decalColorStride;

				// consecutive triangles of one impact share identical
				// (life, spawn time) pairs and the register interpreter is
				// deterministic, so only re-evaluate when the pair changes -
				// decal-heavy firefights otherwise re-interpret the same
				// expression ops hundreds of times per frame per decal model
				float lastLife = -1.0f;		// vertLifeSpan is always in [0, 1]
				float lastStartTime = 0.0f;

				for ( int indexBase = 0; indexBase < tri.numIndexes; indexBase += 3 ) {
					const glIndex_t triVertIndex0 = tri.indexes[indexBase + 0];
					const glIndex_t triVertIndex1 = tri.indexes[indexBase + 1];
					const glIndex_t triVertIndex2 = tri.indexes[indexBase + 2];

					// DecalLife / DecalSpawn map to parm4 / parm5 and are evaluated per
					// triangle before the stage colors are baked into the draw surf.
					shaderParms[4] = vertLifeSpan[triVertIndex0];
					shaderParms[5] = indexStartTime[indexBase];
					if ( shaderParms[4] != lastLife || shaderParms[5] != lastStartTime ) {
						material->EvaluateStageRegisters( stage, regs, shaderParms, tr.frameShaderTime );
						lastLife = shaderParms[4];
						lastStartTime = shaderParms[5];
					}

					const float colorScale0 = vertDepthFade[triVertIndex0] * 255.0f;
					const float colorScale1 = vertDepthFade[triVertIndex1] * 255.0f;
					const float colorScale2 = vertDepthFade[triVertIndex2] * 255.0f;
					for ( int k = 0; k < 4; k++ ) {
						const float regValue = regs[pStage->color.registers[k]];
						stageColor[triVertIndex0 * 4 + k] = (byte)idMath::ClampInt( 0, 255, idMath::FtoiFast( regValue * colorScale0 ) );
						stageColor[triVertIndex1 * 4 + k] = (byte)idMath::ClampInt( 0, 255, idMath::FtoiFast( regValue * colorScale1 ) );
						stageColor[triVertIndex2 * 4 + k] = (byte)idMath::ClampInt( 0, 255, idMath::FtoiFast( regValue * colorScale2 ) );
					}
				}
			}

			if ( numStages <= MAX_CACHED_COLOR_STAGES ) {
				memcpy( cachedStageColors, stageColors, totalColorBytes );
				cachedColorTime = tr.viewDef->renderView.time;
				cachedColorShaderTime = tr.frameShaderTime;
				cachedColorStages = numStages;
				cachedColorsValid = true;
			}
		}

		// Keep the first stage color in the uploaded vertices as a fallback path
		// without mutating the persistent decal mesh.
		for ( int v = 0; v < tri.numVerts; v++ ) {
			memcpy( uploadedVerts[v].color, stageColors + v * 4, 4 );
		}
	}

	// copy the tri and indexes to temp heap memory,
	// because if we are running multi-threaded, we wouldn't
	// be able to reorganize the index list
	srfTriangles_t *newTri = (srfTriangles_t *)R_FrameAlloc( sizeof( *newTri ) );
	*newTri = tri;
	newTri->indexes = (glIndex_t *)R_FrameAlloc( tri.numIndexes * sizeof( newTri->indexes[0] ) );
	SIMDProcessor->Memcpy( newTri->indexes, tri.indexes, tri.numIndexes * sizeof( newTri->indexes[0] ) );
	newTri->gpuSkinningJointPaletteAlloc = NULL;
	newTri->numGpuSkinningJointPaletteAllocJoints = 0;
	newTri->previousPositions = NULL;
	newTri->numPreviousPositions = 0;
	newTri->previousPositionsFrame = -1;
	R_ClearStaticGpuSkinningJointPalette( newTri );

	// Snapshot the vertices plus any per-stage color blocks into one transient
	// upload so the draw surf matches Quake 4's frame-temp decal submission.
	newTri->ambientCache = vertexCache.AllocFrameTemp( vertexAndColorData, totalAmbientBytes );
	if ( newTri->ambientCache == NULL ) {
		return;
	}
#ifdef OPENQ4_RENDERER_VK_MODULE
	// Vulkan uploads newTri->indexes directly into its per-frame index ring and
	// ignores indexCache whenever indexes != NULL, so skip the redundant temp copy.
	newTri->indexCache = NULL;
#else
	newTri->indexCache = vertexCache.AllocFrameTemp( newTri->indexes, newTri->numIndexes * sizeof( newTri->indexes[0] ), true );
#endif

	// create the drawsurf
	const int surfIndex = tr.viewDef->numDrawSurfs;
	R_AddDrawSurf( newTri, space, &space->entityDef->parms, material, space->scissorRect );
	if ( surfIndex < tr.viewDef->numDrawSurfs && tr.viewDef->drawSurfs[surfIndex]->geo == newTri ) {
		drawSurf_t *drawSurf = tr.viewDef->drawSurfs[surfIndex];
		drawSurf->decalColorCache = ( totalColorBytes > 0 ) ? newTri->ambientCache : NULL;
		drawSurf->decalColorOffset = ( totalColorBytes > 0 ) ? vertexBytes : 0;
		drawSurf->decalColorStride = decalColorStride;
		drawSurf->decalColorStageCount = numStages;
	}
}

/*
====================
idRenderModelDecal::ReadFromDemoFile
====================
*/
bool idRenderModelDecal::ReadFromDemoFile( idDemoFile *f ) {
	int numDecals = 0;
	idRenderModelDecal *decal;

	while ( nextDecal != NULL ) {
		idRenderModelDecal *next = nextDecal->nextDecal;
		idRenderModelDecal::Free( nextDecal );
		nextDecal = next;
	}

	memset( &tri, 0, sizeof( tri ) );
	memset( verts, 0, sizeof( verts ) );
	memset( vertDepthFade, 0, sizeof( vertDepthFade ) );
	memset( vertLifeSpan, 0, sizeof( vertLifeSpan ) );
	memset( indexes, 0, sizeof( indexes ) );
	memset( indexStartTime, 0, sizeof( indexStartTime ) );
	tri.verts = verts;
	tri.indexes = indexes;
	material = NULL;
	compacted = false;
	boundsValid = false;
	cachedColorsValid = false;

	if ( f == NULL || f->ReadInt( numDecals ) != sizeof( numDecals ) ) {
		return R_RejectDecalDemo( f, "truncated decal count" );
	}
	if ( numDecals < 0 || numDecals > 1024 ) {
		return R_RejectDecalDemo( f, va( "decal count %d is out of range", numDecals ) );
	}

	if ( numDecals == 0 ) {
		return true;
	}

	struct ScopedDecalDemoCleanup {
		idRenderModelDecal *root;
		bool succeeded;
		~ScopedDecalDemoCleanup() {
			if ( !succeeded && root != NULL ) {
				while ( root->nextDecal != NULL ) {
					idRenderModelDecal *next = root->nextDecal->nextDecal;
					idRenderModelDecal::Free( root->nextDecal );
					root->nextDecal = next;
				}
				root->material = NULL;
				root->tri.numVerts = 0;
				root->tri.numIndexes = 0;
				root->boundsValid = false;
				root->cachedColorsValid = false;
			}
		}
	} cleanupGuard = { this, false };

	decal = this;
	for ( int decalIndex = 0; decalIndex < numDecals; decalIndex++ ) {
		const char *materialName = f->ReadHashString();
		if ( !f->IsOpen() ) {
			return false;
		}

		decal->material = ( materialName[0] != '\0' ) ? declManager->FindMaterial( materialName ) : NULL;

		if ( f->ReadInt( decal->tri.numVerts ) != sizeof( decal->tri.numVerts ) ) {
			return R_RejectDecalDemo( f, "truncated vertex count" );
		}
		if ( decal->tri.numVerts < 0 || decal->tri.numVerts > MAX_DECAL_VERTS ) {
			return R_RejectDecalDemo( f, va( "vertex count %d is out of range", decal->tri.numVerts ) );
		}

		for ( int vertIndex = 0; vertIndex < decal->tri.numVerts; vertIndex++ ) {
			if ( !R_ReadDrawVertFromDemo( f, decal->tri.verts[vertIndex] ) ||
				 f->ReadFloat( decal->vertDepthFade[vertIndex] ) != sizeof( decal->vertDepthFade[vertIndex] ) ||
				 f->ReadFloat( decal->vertLifeSpan[vertIndex] ) != sizeof( decal->vertLifeSpan[vertIndex] ) ) {
				return R_RejectDecalDemo( f, "truncated vertex payload" );
			}
			if ( !R_IsFiniteDecalDemoDrawVert( decal->tri.verts[vertIndex] ) ||
				 !std::isfinite( decal->vertDepthFade[vertIndex] ) || !std::isfinite( decal->vertLifeSpan[vertIndex] ) ) {
				return R_RejectDecalDemo( f, "non-finite vertex payload" );
			}
		}

		if ( f->ReadInt( decal->tri.numIndexes ) != sizeof( decal->tri.numIndexes ) ) {
			return R_RejectDecalDemo( f, "truncated index count" );
		}
		if ( decal->tri.numIndexes < 0 || decal->tri.numIndexes > MAX_DECAL_INDEXES || ( decal->tri.numIndexes % 3 ) != 0 ) {
			return R_RejectDecalDemo( f, va( "index count %d is invalid", decal->tri.numIndexes ) );
		}

		for ( int index = 0; index < decal->tri.numIndexes; index++ ) {
			int storedIndex;
			int storedStartTime;

			if ( f->ReadInt( storedIndex ) != sizeof( storedIndex ) ) {
				return R_RejectDecalDemo( f, "truncated vertex index" );
			}
			if ( storedIndex < 0 || storedIndex >= decal->tri.numVerts ) {
				return R_RejectDecalDemo( f, va( "vertex index %d is out of range", storedIndex ) );
			}
			decal->tri.indexes[index] = storedIndex;
			if ( f->ReadInt( storedStartTime ) != sizeof( storedStartTime ) ) {
				return R_RejectDecalDemo( f, "truncated index start time" );
			}
			decal->indexStartTime[index] = (float)storedStartTime;
		}

		decal->boundsValid = false;
		decal->cachedColorsValid = false;
		if ( decalIndex + 1 < numDecals ) {
			decal->nextDecal = idRenderModelDecal::Alloc();
			decal = decal->nextDecal;
		}
	}
	cleanupGuard.succeeded = true;
	return true;
}

/*
====================
idRenderModelDecal::WriteToDemoFile
====================
*/
void idRenderModelDecal::WriteToDemoFile( idDemoFile *f ) const {
	int numDecals;
	const idRenderModelDecal *decal;

	numDecals = 0;
	for ( decal = this; decal != NULL; decal = decal->nextDecal ) {
		numDecals++;
	}

	f->WriteInt( numDecals );

	for ( decal = this; decal != NULL; decal = decal->nextDecal ) {
		const char *materialName = ( decal->material != NULL ) ? decal->material->GetName() : "";

		f->WriteHashString( materialName );
		f->WriteInt( decal->tri.numVerts );
		for ( int vertIndex = 0; vertIndex < decal->tri.numVerts; vertIndex++ ) {
			R_WriteDrawVertToDemo( f, decal->tri.verts[vertIndex] );
			f->WriteFloat( decal->vertDepthFade[vertIndex] );
			f->WriteFloat( decal->vertLifeSpan[vertIndex] );
		}

		f->WriteInt( decal->tri.numIndexes );
		for ( int index = 0; index < decal->tri.numIndexes; index++ ) {
			f->WriteInt( decal->tri.indexes[index] );
			f->WriteInt( idMath::FtoiFast( decal->indexStartTime[index] ) );
		}
	}
}
