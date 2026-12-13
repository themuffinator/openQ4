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
#include "Model_md3.h"

// the shader table is walked in the file's 68-byte records on every platform
static_assert( sizeof( md3Shader_t ) == MAX_MD3PATH + sizeof( int ), "md3Shader_t must match the file record" );

/***********************************************************************

	idMD3Mesh

***********************************************************************/

#define	LL(x) x=LittleLong(x)

/*
=================
MD3_RangeInside

True when count items of itemSize bytes starting at offset lie inside limit bytes.
=================
*/
static bool MD3_RangeInside( int offset, int count, int itemSize, int limit ) {
	if ( offset < 0 || count < 0 || offset > limit ) {
		return false;
	}
	return static_cast<long long>( count ) * itemSize <= static_cast<long long>( limit ) - offset;
}

/*
=================
MD3_FileIsConsistent

Checks every table InitFromFile touches against the file, using the sizes of
the structures it reads them through.
=================
*/
static bool MD3_FileIsConsistent( const byte *buffer, int size ) {
	if ( size < (int)sizeof( md3Header_t ) ) {
		return false;
	}
	const md3Header_t *header = (const md3Header_t *)buffer;
	if ( LittleLong( header->ident ) != MD3_IDENT ) {
		return false;
	}
	const int ofsEnd = LittleLong( header->ofsEnd );
	const int numFrames = LittleLong( header->numFrames );
	const int numTags = LittleLong( header->numTags );
	const int numSurfaces = LittleLong( header->numSurfaces );

	if ( ofsEnd < (int)sizeof( md3Header_t ) || ofsEnd > size ) {
		return false;
	}
	if ( numFrames < 0 || numFrames > MD3_MAX_FRAMES || numTags < 0 || numTags > MD3_MAX_TAGS ||
			numSurfaces < 0 || numSurfaces > MD3_MAX_SURFACES ) {
		return false;
	}
	if ( !MD3_RangeInside( LittleLong( header->ofsFrames ), numFrames, sizeof( md3Frame_t ), ofsEnd ) ||
			!MD3_RangeInside( LittleLong( header->ofsTags ), numTags * numFrames, sizeof( md3Tag_t ), ofsEnd ) ) {
		return false;
	}

	int surfaceOffset = LittleLong( header->ofsSurfaces );
	for ( int i = 0; i < numSurfaces; i++ ) {
		if ( !MD3_RangeInside( surfaceOffset, 1, sizeof( md3Surface_t ), ofsEnd ) ) {
			return false;
		}
		const md3Surface_t *surf = (const md3Surface_t *)( buffer + surfaceOffset );
		const int surfaceEnd = LittleLong( surf->ofsEnd );
		const int surfaceFrames = LittleLong( surf->numFrames );
		const int numVerts = LittleLong( surf->numVerts );
		const int numTriangles = LittleLong( surf->numTriangles );

		if ( surfaceEnd < (int)sizeof( md3Surface_t ) || surfaceEnd > ofsEnd - surfaceOffset ) {
			return false;
		}
		if ( memchr( surf->name, '\0', sizeof( surf->name ) ) == NULL ) {
			return false;
		}
		if ( surfaceFrames < 0 || surfaceFrames > MD3_MAX_FRAMES || numVerts < 0 || numVerts > MD3_MAX_VERTS ) {
			return false;
		}
		if ( !MD3_RangeInside( LittleLong( surf->ofsShaders ), LittleLong( surf->numShaders ), sizeof( md3Shader_t ), surfaceEnd ) ||
				!MD3_RangeInside( LittleLong( surf->ofsTriangles ), numTriangles, sizeof( md3Triangle_t ), surfaceEnd ) ||
				!MD3_RangeInside( LittleLong( surf->ofsSt ), numVerts, sizeof( md3St_t ), surfaceEnd ) ||
				!MD3_RangeInside( LittleLong( surf->ofsXyzNormals ), numVerts * surfaceFrames, sizeof( md3XyzNormal_t ), surfaceEnd ) ) {
			return false;
		}
		const md3Shader_t *shader = (const md3Shader_t *)( (const byte *)surf + LittleLong( surf->ofsShaders ) );
		for ( int j = 0; j < LittleLong( surf->numShaders ); j++, shader++ ) {
			if ( memchr( shader->name, '\0', sizeof( shader->name ) ) == NULL ) {
				return false;
			}
		}
		const md3Triangle_t *tri = (const md3Triangle_t *)( (const byte *)surf + LittleLong( surf->ofsTriangles ) );
		for ( int j = 0; j < numTriangles; j++, tri++ ) {
			for ( int k = 0; k < 3; k++ ) {
				const int index = LittleLong( tri->indexes[k] );
				if ( index < 0 || index >= numVerts ) {
					return false;
				}
			}
		}
		surfaceOffset += surfaceEnd;
	}
	return true;
}

/*
=================
idRenderModelMD3::idRenderModelMD3

The model manager allocates models with an operator new that does not clear,
and a load that failed returned before it set anything: md3 was then whatever
the heap held, and the first Bounds() or InstantiateDynamicModel() followed it.
=================
*/
idRenderModelMD3::idRenderModelMD3() {
	index = 0;
	dataSize = 0;
	md3 = NULL;
	numLods = 0;
}

idRenderModelMD3::~idRenderModelMD3() {
	FreeFileData();
}

void idRenderModelMD3::FreeFileData() {
	if ( md3 != NULL ) {
		Mem_Free( md3 );
		md3 = NULL;
	}
	surfaceShaders.Clear();
	dataSize = 0;
}

/*
=================
idRenderModelMD3::PurgeModel

A reload reads the file again; the copy from the load before used to leak.
=================
*/
void idRenderModelMD3::PurgeModel() {
	FreeFileData();
	idRenderModelStatic::PurgeModel();
}

/*
=================
idRenderModelMD3::InitFromFile

A file that cannot be used leaves the default model (a static box), as the
other loaders do, with md3 NULL.
=================
*/
void idRenderModelMD3::InitFromFile( const char *fileName ) {
	int					i, j;
	md3Header_t			*pinmodel;
    md3Frame_t			*frame;
	md3Surface_t		*surf;
	md3Shader_t			*shader;
	md3Triangle_t		*tri;
	md3St_t				*st;
	md3XyzNormal_t		*xyz;
	md3Tag_t			*tag;
	void				*buffer;
	int					version;
	int					size;


	name = fileName;
	FreeFileData();

	size = fileSystem->ReadFile( fileName, &buffer, NULL );
	if (!size || size<0 ) {
		MakeDefaultModel();
		return;
	}

	// openQ4: every offset and count below is the file's, and the loader used
	// them as they came: it copied ofsEnd bytes whatever the file's size, and
	// wrote material pointers and swapped values at offsets the file chose.
	if ( !MD3_FileIsConsistent( (const byte *)buffer, size ) ) {
		fileSystem->FreeFile( buffer );
		common->Warning( "InitFromFile: %s is truncated or has tables outside the file", fileName );
		MakeDefaultModel();
		return;
	}

	pinmodel = (md3Header_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != MD3_VERSION) {
		fileSystem->FreeFile( buffer );
		common->Warning( "InitFromFile: %s has wrong version (%i should be %i)",
				 fileName, version, MD3_VERSION);
		MakeDefaultModel();
		return;
	}

	size = LittleLong(pinmodel->ofsEnd);
	md3 = (md3Header_t *)Mem_Alloc( size );
	if ( md3 == NULL ) {
		fileSystem->FreeFile( buffer );
		MakeDefaultModel();
		return;
	}
	dataSize += size;

	memcpy (md3, buffer, LittleLong(pinmodel->ofsEnd) );
	fileSystem->FreeFile( buffer );
	buffer = NULL;

    LL(md3->ident);
    LL(md3->version);
    LL(md3->numFrames);
    LL(md3->numTags);
    LL(md3->numSurfaces);
    LL(md3->ofsFrames);
    LL(md3->ofsTags);
    LL(md3->ofsSurfaces);
    LL(md3->ofsEnd);

	if ( md3->numFrames < 1 ) {
		common->Warning( "InitFromFile: %s has no frames", fileName );
		FreeFileData();
		MakeDefaultModel();
		return;
	}
	surfaceShaders.SetNum( md3->numSurfaces );
    
	// swap all the frames
    frame = (md3Frame_t *) ( (byte *)md3 + md3->ofsFrames );
    for ( i = 0 ; i < md3->numFrames ; i++, frame++) {
    	frame->radius = LittleFloat( frame->radius );
        for ( j = 0 ; j < 3 ; j++ ) {
            frame->bounds[0][j] = LittleFloat( frame->bounds[0][j] );
            frame->bounds[1][j] = LittleFloat( frame->bounds[1][j] );
	    	frame->localOrigin[j] = LittleFloat( frame->localOrigin[j] );
        }
	}

	// swap all the tags
    tag = (md3Tag_t *) ( (byte *)md3 + md3->ofsTags );
    for ( i = 0 ; i < md3->numTags * md3->numFrames ; i++, tag++) {
        for ( j = 0 ; j < 3 ; j++ ) {
			tag->origin[j] = LittleFloat( tag->origin[j] );
			tag->axis[0][j] = LittleFloat( tag->axis[0][j] );
			tag->axis[1][j] = LittleFloat( tag->axis[1][j] );
			tag->axis[2][j] = LittleFloat( tag->axis[2][j] );
        }
	}

	// swap all the surfaces
	surf = (md3Surface_t *) ( (byte *)md3 + md3->ofsSurfaces );
	for ( i = 0 ; i < md3->numSurfaces ; i++) {

        LL(surf->ident);
        LL(surf->flags);
        LL(surf->numFrames);
        LL(surf->numShaders);
        LL(surf->numTriangles);
        LL(surf->ofsTriangles);
        LL(surf->numVerts);
        LL(surf->ofsShaders);
        LL(surf->ofsSt);
        LL(surf->ofsXyzNormals);
        LL(surf->ofsEnd);
		
		if ( surf->numVerts > SHADER_MAX_VERTEXES ) {
			const int badVerts = surf->numVerts;
			FreeFileData();
			MakeDefaultModel();
			common->Error( "InitFromFile: %s has more than %i verts on a surface (%i)",
				fileName, SHADER_MAX_VERTEXES, badVerts );
		}
		if ( surf->numTriangles*3 > SHADER_MAX_INDEXES ) {
			const int badTris = surf->numTriangles;
			FreeFileData();
			MakeDefaultModel();
			common->Error( "InitFromFile: %s has more than %i triangles on a surface (%i)",
				fileName, SHADER_MAX_INDEXES / 3, badTris );
		}
	
		// change to surface identifier
		surf->ident = 0;	//SF_MD3;

		// lowercase the surface name so skin compares are faster
		const int slen = idLib::SizeToInt( strlen( surf->name ), "idRenderModelMD3::InitFromFile" );
		for( j = 0; j < slen; j++ ) {
			surf->name[j] = (char)tolower( (unsigned char)surf->name[j] );
		}

		// strip off a trailing _1 or _2
		// this is a crutch for q3data being a mess
		j = slen;
		if ( j > 2 && surf->name[j-2] == '_' ) {
			surf->name[j-2] = 0;
		}

        // register the shaders; the surface draws with its first, and one
        // that names none draws with the default material
        surfaceShaders[i] = tr.defaultMaterial;
        shader = (md3Shader_t *) ( (byte *)surf + surf->ofsShaders );
        for ( j = 0 ; j < surf->numShaders ; j++, shader++ ) {
            const idMaterial *sh;

            sh = declManager->FindMaterial( shader->name );
            if ( j == 0 ) {
                surfaceShaders[i] = sh;
            }
        }

		// swap all the triangles
		tri = (md3Triangle_t *) ( (byte *)surf + surf->ofsTriangles );
		for ( j = 0 ; j < surf->numTriangles ; j++, tri++ ) {
			LL(tri->indexes[0]);
			LL(tri->indexes[1]);
			LL(tri->indexes[2]);
		}

		// swap all the ST
        st = (md3St_t *) ( (byte *)surf + surf->ofsSt );
        for ( j = 0 ; j < surf->numVerts ; j++, st++ ) {
            st->st[0] = LittleFloat( st->st[0] );
            st->st[1] = LittleFloat( st->st[1] );
        }

		// swap all the XyzNormals
        xyz = (md3XyzNormal_t *) ( (byte *)surf + surf->ofsXyzNormals );
        for ( j = 0 ; j < surf->numVerts * surf->numFrames ; j++, xyz++ ) 
		{
            xyz->xyz[0] = LittleShort( xyz->xyz[0] );
            xyz->xyz[1] = LittleShort( xyz->xyz[1] );
            xyz->xyz[2] = LittleShort( xyz->xyz[2] );

            xyz->normal = LittleShort( xyz->normal );
        }


		// find the next surface
		surf = (md3Surface_t *)( (byte *)surf + surf->ofsEnd );
	}

	// a reload that succeeds after a purge, or after a load that defaulted
	purged = false;
	defaulted = false;
}

/*
=================
idRenderModelMD3::IsDynamicModel
=================
*/
dynamicModel_t idRenderModelMD3::IsDynamicModel() const {
	// a file that failed to load is the static default box
	return md3 != NULL ? DM_CACHED : DM_STATIC;
}

/*
=================
idRenderModelMD3::LerpMeshVertexes
=================
*/
void idRenderModelMD3::LerpMeshVertexes ( srfTriangles_t *tri, const struct md3Surface_s *surf, const float backlerp, const int frame, const int oldframe ) const {
	short	*oldXyz, *newXyz;
	float	oldXyzScale, newXyzScale;
	int		vertNum;
	int		numVerts;

	newXyz = (short *)((byte *)surf + surf->ofsXyzNormals) + (frame * surf->numVerts * 4);

	newXyzScale = MD3_XYZ_SCALE * (1.0 - backlerp);

	numVerts = surf->numVerts;

	if ( backlerp == 0 ) {
		//
		// just copy the vertexes
		//
		for (vertNum=0 ; vertNum < numVerts ; vertNum++, newXyz += 4 ) {

			idDrawVert *outvert = &tri->verts[tri->numVerts];

			outvert->xyz.x = newXyz[0] * newXyzScale;
			outvert->xyz.y = newXyz[1] * newXyzScale;
			outvert->xyz.z = newXyz[2] * newXyzScale;

			tri->numVerts++;
		}
	} else {
		//
		// interpolate and copy the vertexes
		//
		oldXyz = (short *)((byte *)surf + surf->ofsXyzNormals) + (oldframe * surf->numVerts * 4);

		oldXyzScale = MD3_XYZ_SCALE * backlerp;

		for (vertNum=0 ; vertNum < numVerts ; vertNum++, oldXyz += 4, newXyz += 4 ) {

			idDrawVert *outvert = &tri->verts[tri->numVerts];

			// interpolate the xyz
			outvert->xyz.x = oldXyz[0] * oldXyzScale + newXyz[0] * newXyzScale;
			outvert->xyz.y = oldXyz[1] * oldXyzScale + newXyz[1] * newXyzScale;
			outvert->xyz.z = oldXyz[2] * oldXyzScale + newXyz[2] * newXyzScale;

			tri->numVerts++;
		}
   	}
}

/*
=============
idRenderModelMD3::InstantiateDynamicModel
=============
*/
idRenderModel *idRenderModelMD3::InstantiateDynamicModel( const struct renderEntity_s *ent, const struct viewDef_s *view, idRenderModel *cachedModel ) {
	int				i, j;
	float			backlerp;
	int *			triangles;
	float *			texCoords;
	int				indexes;
	int				numVerts;
	md3Surface_t *	surface;
	int				frame, oldframe;
	idRenderModelStatic	*staticModel;

	if ( cachedModel ) {
		delete cachedModel;
		cachedModel = NULL;
	}

	if ( md3 == NULL ) {
		return NULL;
	}
	if ( ent == NULL ) {
		return NULL;
	}

	staticModel = new idRenderModelStatic;
	staticModel->bounds.Clear();

	surface = (md3Surface_t *) ((byte *)md3 + md3->ofsSurfaces);

	// TODO: these need set by an entity
	const float rawFrame = ent->shaderParms[SHADERPARM_MD3_FRAME];
	const float rawOldFrame = ent->shaderParms[SHADERPARM_MD3_LASTFRAME];
	const float rawBacklerp = ent->shaderParms[SHADERPARM_MD3_BACKLERP];
	frame = std::isfinite( rawFrame ) ? (int)idMath::ClampFloat( 0.0f, (float)( MD3_MAX_FRAMES - 1 ), rawFrame ) : 0;
	oldframe = std::isfinite( rawOldFrame ) ? (int)idMath::ClampFloat( 0.0f, (float)( MD3_MAX_FRAMES - 1 ), rawOldFrame ) : 0;
	backlerp = std::isfinite( rawBacklerp ) ? idMath::ClampFloat( 0.0f, 1.0f, rawBacklerp ) : 0.0f;

	for( i = 0; i < md3->numSurfaces; i++ ) {

		// The frames are entity shader parms, which other entity types use for
		// other things (a beam's end, a sprite's size): keep them inside this
		// surface's frames, and leave out a surface that has none.
		if ( surface->numFrames < 1 ) {
			surface = (md3Surface_t *)( (byte *)surface + surface->ofsEnd );
			continue;
		}
		const int surfaceFrame = idMath::ClampInt( 0, surface->numFrames - 1, frame );
		const int surfaceOldFrame = idMath::ClampInt( 0, surface->numFrames - 1, oldframe );

		srfTriangles_t *tri = R_AllocStaticTriSurf();
		R_AllocStaticTriSurfVerts( tri, surface->numVerts );
		R_AllocStaticTriSurfIndexes( tri, surface->numTriangles * 3 );
		if ( surface->numVerts > 0 && tri->verts != NULL ) {
			memset( static_cast<void *>( tri->verts ), 0, surface->numVerts * sizeof( tri->verts[0] ) );
		}
		tri->bounds.Clear();

		modelSurface_t	surf = {};

		surf.id = i;
		surf.geometry = tri;

		surf.shader = i < surfaceShaders.Num() ? surfaceShaders[i] : tr.defaultMaterial;

		LerpMeshVertexes( tri, surface, backlerp, surfaceFrame, surfaceOldFrame );

		triangles = (int *) ((byte *)surface + surface->ofsTriangles);
		indexes = surface->numTriangles * 3;
		for (j = 0 ; j < indexes ; j++) {
			tri->indexes[j] = triangles[j];
		}
		tri->numIndexes += indexes;

		texCoords = (float *) ((byte *)surface + surface->ofsSt);

		numVerts = surface->numVerts;
		for ( j = 0; j < numVerts; j++ ) {
			idDrawVert *stri = &tri->verts[j];
			stri->st[0] = texCoords[j*2+0];
			stri->st[1] = texCoords[j*2+1];
		}

		R_BoundTriSurf( tri );

		staticModel->AddSurface( surf );
		staticModel->bounds.AddPoint( surf.geometry->bounds[0] );
		staticModel->bounds.AddPoint( surf.geometry->bounds[1] );

		// find the next surface
		surface = (md3Surface_t *)( (byte *)surface + surface->ofsEnd );
	}

	return staticModel;
}

/*
=====================
idRenderModelMD3::Bounds
=====================
*/

idBounds idRenderModelMD3::Bounds(const struct renderEntity_s *ent) const {
	idBounds		ret;

	ret.Clear();

	if (!ent || !md3) {
		// just give it the editor bounds
		ret.AddPoint(idVec3(-10,-10,-10));
		ret.AddPoint(idVec3( 10, 10, 10));
		return ret;
	}

	md3Frame_t	*frame = (md3Frame_t *)( (byte *)md3 + md3->ofsFrames );

	ret.AddPoint( frame->bounds[0] );
	ret.AddPoint( frame->bounds[1] );

	return ret;
}

