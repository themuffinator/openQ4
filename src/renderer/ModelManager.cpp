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




#include "Model_local.h"
#include "tr_local.h"	// just for R_FreeWorldInteractions and R_CreateWorldInteractions
#include "AssetResidency.h"
#include <algorithm>
#include <typeinfo>


class idRenderModelManagerLocal : public idRenderModelManager {
public:
							idRenderModelManagerLocal();
	virtual					~idRenderModelManagerLocal() {}

	virtual void			Init();
	virtual void			Shutdown();
	virtual idRenderModel *	AllocModel();
	virtual void			FreeModel( idRenderModel *model );
	virtual idRenderModel *	FindModel( const char *modelName );
	virtual idRenderModel *	CheckModel( const char *modelName );
	virtual bool			ContainsModel( const idRenderModel *model ) const;
	virtual idRenderModel *	DefaultModel();
	virtual void			AddModel( idRenderModel *model );
	virtual void			RemoveModel( idRenderModel *model );
	virtual void			ReloadModels( bool forceAll = false );
	virtual void			FreeModelVertexCaches();
	virtual void			WritePrecacheCommands( idFile *file );
	virtual void			BeginLevelLoad();
	virtual void			EndLevelLoad();
	virtual int				CountPendingLevelLoads() const;

	virtual	void			PrintMemInfo( MemInfo_t *mi );

	void					ReloadMD5ModelsForRefinement();
	void					PrintMd5RefinementStatus( bool verbose ) const;
	void					GetResidencyStats( assetSubsystemResidency_t &out ) const;
	int						EvictRetainedLruModels( const char *reason );

private:
	idList<idRenderModel*>	models;
	idHashIndex				hash;
	idHashIndex				ptrHash;
	idRenderModel *			defaultModel;
	idRenderModel *			beamModel;
	idRenderModel *			coneBeamModel;
	idRenderModel *			spriteModel;
	idRenderModel *			trailModel;
	bool					insideLevelLoad;		// don't actually load now
	uint64_t				lruTransitionSeq = 0;
	int64					modelLruHits = 0;
	int64					modelLruEvictions = 0;
	mutable int64			modelPeakResidentBytes = 0;

	idRenderModel *			GetModel( const char *modelName, bool createIfNotFound );
	void					ReclaimRetainedModel( idRenderModel *model );

	static void				PrintModel_f( const idCmdArgs &args );
	static void				ListModels_f( const idCmdArgs &args );
	static void				ReloadModels_f( const idCmdArgs &args );
	static void				TouchModel_f( const idCmdArgs &args );
};


idRenderModelManagerLocal	localModelManager;
idRenderModelManager *		renderModelManager = &localModelManager;

/*
=================
R_ModelManager_BuildMD5RName

Retail Quake 4 derives prebuilt companions from the canonical source model
name. Static authored assets get a "_static" suffix before the .md5r
extension, skeletal assets keep the base stem unchanged.
=================
*/
static void R_ModelManager_BuildMD5RName( idStr &md5rName, const idStr &canonical, const idStr &extension ) {
	md5rName = canonical;
	md5rName.StripAbsoluteFileExtension();

	if ( extension.Icmp( "ase" ) == 0
		|| extension.Icmp( "lwo" ) == 0
		|| extension.Icmp( "flt" ) == 0 ) {
		md5rName += "_static";
	}

	md5rName += ".md5r";
}

/*
=================
R_ModelManager_FindLoadablePrebuiltMD5R

 Retail prefers a compiled .md5rc companion when present, then falls back to
 the plain .md5r file. openQ4 mirrors that probe order and always hands the
 canonical .md5r name to the binary-aware lexer so it can resolve either form.
=================
*/
static bool R_ModelManager_FindLoadablePrebuiltMD5R( const idStr &md5rName, idStr &loadableName ) {
	loadableName.Clear();

	if ( r_forceConvertMD5R.GetBool() ) {
		return false;
	}

	idStr compiledName = md5rName;
	compiledName += "c";

	// The binary-aware lexer only probes the compiled companion when binary
	// reads are enabled. Do not select an orphaned .md5rc while the ASCII lexer
	// is active, because it can only open the canonical .md5r source.
	if ( cvarSystem->GetCVarBool( "com_binaryRead" ) ) {
		if ( idFile *compiledFile = fileSystem->OpenFileRead( compiledName ) ) {
			fileSystem->CloseFile( compiledFile );
			loadableName = md5rName;
			return true;
		}
	}

	if ( idFile *sourceFile = fileSystem->OpenFileRead( md5rName ) ) {
		fileSystem->CloseFile( sourceFile );
		loadableName = md5rName;
		return true;
	}

	return false;
}

/*
=================
R_ModelManager_MaybeConvertMD5ToMD5R

 Retail Quake 4 can swap authored MD5 assets over to rvRenderModelMD5R here.
=================
*/
static idRenderModel *R_ModelManager_MaybeConvertMD5ToMD5R( idRenderModelMD5 *sourceModel ) {
	if ( sourceModel == NULL ) {
		return NULL;
	}

	// cvar-system lookup, not idAsyncNetwork::serverDedicated: the renderer
	// module cannot reference engine cvar objects across the DLL boundary
	if ( sourceModel->IsDefaultModel()
		|| cvarSystem->GetCVarInteger( "net_serverDedicated" ) != 0 ) {
		return sourceModel;
	}

	R_DisableUnavailableMD5RCVar( r_convertMD5toMD5R, "the rvRenderModelMD5R runtime" );

	if ( !r_convertMD5toMD5R.GetBool() ) {
		return sourceModel;
	}

	rvRenderModelMD5R *convertedModel = new rvRenderModelMD5R;
	if ( convertedModel == NULL ) {
		common->Error( "ModelManager: out of memory" );
		return sourceModel;
	}

	if ( !convertedModel->InitFromMD5Model( *sourceModel ) ) {
		common->Warning( "Failed to convert the MD5 '%s' to an MD5R", sourceModel->Name() );
		delete convertedModel;
		return sourceModel;
	}

	delete sourceModel;
	return convertedModel;
}

/*
=================
R_ModelManager_MaybeConvertStaticToMD5R

 This mirrors the loader-side seam retail uses for static-model MD5R conversion.
=================
*/
static idRenderModel *R_ModelManager_MaybeConvertStaticToMD5R( idRenderModelStatic *sourceModel ) {
	if ( sourceModel == NULL ) {
		return NULL;
	}

	if ( sourceModel->IsDefaultModel() ) {
		return sourceModel;
	}

	R_DisableUnavailableMD5RCVar( r_convertStaticToMD5R, "the rvRenderModelMD5R runtime" );

	if ( !r_convertStaticToMD5R.GetBool() ) {
		return sourceModel;
	}

	rvRenderModelMD5R *convertedModel = new rvRenderModelMD5R;
	if ( convertedModel == NULL ) {
		common->Error( "ModelManager: out of memory" );
		return sourceModel;
	}

	if ( !convertedModel->InitFromStaticModel( *sourceModel, MD5R_SOURCE_LWO_ASE_FLT ) ) {
		common->Warning( "Failed to convert the static model '%s' to an MD5R", sourceModel->Name() );
		delete convertedModel;
		return sourceModel;
	}

	collisionModelManager->ExtractCollisionModel( sourceModel, sourceModel->Name() );
	delete sourceModel;
	return convertedModel;
}

/*
==============
idRenderModelManagerLocal::idRenderModelManagerLocal
==============
*/
idRenderModelManagerLocal::idRenderModelManagerLocal() {
	defaultModel = NULL;
	beamModel = NULL;
	coneBeamModel = NULL;
	spriteModel = NULL;
	insideLevelLoad = false;
	trailModel = NULL;
}

/*
==============
idRenderModelManagerLocal::PrintModel_f
==============
*/
void idRenderModelManagerLocal::PrintModel_f( const idCmdArgs &args ) {
	idRenderModel	*model;

	if ( args.Argc() != 2 ) {
		common->Printf( "usage: printModel <modelName>\n" );
		return;
	}

	model = renderModelManager->CheckModel( args.Argv( 1 ) );
	if ( !model ) {
		common->Printf( "model \"%s\" not found\n", args.Argv( 1 ) );
		return;
	}

	model->Print();
}

/*
==============
idRenderModelManagerLocal::ListModels_f
==============
*/
void idRenderModelManagerLocal::ListModels_f( const idCmdArgs &args ) {
	int		totalMem = 0;
	int		inUse = 0;

	common->Printf( " mem   srf verts tris\n" );
	common->Printf( " ---   --- ----- ----\n" );

	for ( int i = 0 ; i < localModelManager.models.Num() ; i++ ) {
		idRenderModel	*model = localModelManager.models[i];

		if ( !model->IsLoaded() ) {
			continue;
		}
		model->List();
		totalMem += model->Memory();
		inUse++;
	}

	common->Printf( " ---   --- ----- ----\n" );
	common->Printf( " mem   srf verts tris\n" );

	common->Printf( "%i loaded models\n", inUse );
	common->Printf( "total memory: %4.1fM\n", (float)totalMem / (1024*1024) );
}

/*
==============
idRenderModelManagerLocal::ReloadModels_f
==============
*/
void idRenderModelManagerLocal::ReloadModels_f( const idCmdArgs &args ) {
	if ( idStr::Icmp( args.Argv(1), "all" ) == 0 ) {
		localModelManager.ReloadModels( true );
	} else {
		localModelManager.ReloadModels( false );
	}
}

/*
==============
idRenderModelManagerLocal::TouchModel_f

Precache a specific model
==============
*/
void idRenderModelManagerLocal::TouchModel_f( const idCmdArgs &args ) {
	const char	*model = args.Argv( 1 );

	if ( !model[0] ) {
		common->Printf( "usage: touchModel <modelName>\n" );
		return;
	}

	common->Printf( "touchModel %s\n", model );
	session->UpdateScreen();
	idRenderModel *m = renderModelManager->CheckModel( model );
	if ( !m ) {
		common->Printf( "...not found\n" );
	}
}

/*
=================
idRenderModelManagerLocal::WritePrecacheCommands
=================
*/
void idRenderModelManagerLocal::WritePrecacheCommands( idFile *f ) {
	if ( f == NULL ) {
		return;
	}
	for ( int i = 0 ; i < models.Num() ; i++ ) {
		idRenderModel	*model = models[i];

		if ( !model ) {
			continue;
		}
		if ( !model->IsReloadable() ) {
			continue;
		}

		idStr command = "touchModel ";
		command += model->Name();
		command += "\n";
		common->Printf( "%s", command.c_str() );
		f->Printf( "%s", command.c_str() );
	}
}

/*
=================
idRenderModelManagerLocal::Init
=================
*/
void idRenderModelManagerLocal::Init() {
	cmdSystem->AddCommand( "listModels", ListModels_f, CMD_FL_RENDERER, "lists all models" );
	cmdSystem->AddCommand( "printModel", PrintModel_f, CMD_FL_RENDERER, "prints model info", idCmdSystem::ArgCompletion_ModelName );
	cmdSystem->AddCommand( "reloadModels", ReloadModels_f, CMD_FL_RENDERER|CMD_FL_CHEAT, "reloads models" );
	cmdSystem->AddCommand( "touchModel", TouchModel_f, CMD_FL_RENDERER, "touches a model", idCmdSystem::ArgCompletion_ModelName );

	insideLevelLoad = false;

	// create a default model
	idRenderModelStatic *model = new idRenderModelStatic;
	model->InitEmpty( "_DEFAULT" );
	model->MakeDefaultModel();
	model->SetLevelLoadReferenced( true );
	defaultModel = model;
	AddModel( model );

	// create the beam model
	idRenderModelStatic *beam = new idRenderModelBeam;
	beam->InitEmpty( "_BEAM" );
	beam->SetLevelLoadReferenced( true );
	beamModel = beam;
	AddModel( beam );

	// openQ4: the widening light-beam sheet
	idRenderModelStatic *coneBeam = new idRenderModelConeBeam;
	coneBeam->InitEmpty( "_CONEBEAM" );
	coneBeam->SetLevelLoadReferenced( true );
	coneBeamModel = coneBeam;
	AddModel( coneBeam );

	idRenderModelStatic *sprite = new idRenderModelSprite;
	sprite->InitEmpty( "_SPRITE" );
	sprite->SetLevelLoadReferenced( true );
	spriteModel = sprite;
	AddModel( sprite );
}

static ID_INLINE int R_ModelPointerHashKey( const idRenderModel *model ) {
	const uintptr_t bits = reinterpret_cast<uintptr_t>( model ) >> 4;
	return static_cast<int>( bits ^ ( bits >> 16 ) );
}

/*
=================
idRenderModelManagerLocal::Shutdown
=================
*/
void idRenderModelManagerLocal::Shutdown() {
	models.DeleteContents( true );
	hash.Free();
	ptrHash.Free();
	defaultModel = NULL;
	beamModel = NULL;
	coneBeamModel = NULL;
	spriteModel = NULL;
	trailModel = NULL;
	insideLevelLoad = false;
}

/*
=================
idRenderModelManagerLocal::ReclaimRetainedModel

A static model that EndLevelLoad kept in the LRU pool, and that this level's
load never referenced, still points at materials this level's
declManager->BeginLevelLoad purged. A reference outside a level load touches
them, as a load reference does, and takes the model out of the pool, so an
eviction cannot purge it while entities draw it.
=================
*/
void idRenderModelManagerLocal::ReclaimRetainedModel( idRenderModel *model ) {
	idRenderModelStatic *staticModel = dynamic_cast<idRenderModelStatic *>( model );
	if ( staticModel == NULL || !staticModel->IsRetainedInLru() ) {
		return;
	}
	model->TouchData();
	staticModel->SetRetainedInLru( false );
	modelLruHits++;
}

/*
=================
idRenderModelManagerLocal::GetModel
=================
*/
idRenderModel *idRenderModelManagerLocal::GetModel( const char *modelName, bool createIfNotFound ) {
	idStr		canonical;
	idStr		extension;
	idStr		md5rName;
	idStr		loadableMD5RName;

	if ( !modelName || !modelName[0] ) {
		return NULL;
	}

	canonical = modelName;
	canonical.ToLower();

	// see if it is already present
	int key = hash.GenerateKey( modelName, false );
	for ( int i = hash.First( key ); i != -1; i = hash.Next( i ) ) {
		idRenderModel *model = models[i];

		if ( canonical.Icmp( model->Name() ) == 0 ) {
			if ( !model->IsLoaded() ) {
				// reload it if it was purged
				model->LoadModel();
			} else if ( insideLevelLoad && !model->IsLevelLoadReferenced() ) {
				// we are reusing a model already in memory, but
				// touch all the materials to make sure they stay
				// in memory as well
				model->TouchData();
			} else if ( !insideLevelLoad ) {
				ReclaimRetainedModel( model );
			}
			model->SetLevelLoadReferenced( true );
			return model;
		}
	}

	// see if we can load it

	// determine which subclass of idRenderModel to initialize

	idRenderModel	*model;

	canonical.ExtractFileExtension( extension );

	if ( extension.Icmp( "ase" ) == 0
		|| extension.Icmp( "lwo" ) == 0
		|| extension.Icmp( "flt" ) == 0
		|| extension.Icmp( MD5_MESH_EXT ) == 0 ) {
		R_ModelManager_BuildMD5RName( md5rName, canonical, extension );

		const int md5rKey = hash.GenerateKey( md5rName, false );
		for ( int i = hash.First( md5rKey ); i != -1; i = hash.Next( i ) ) {
			idRenderModel *cachedModel = models[i];

			if ( md5rName.Icmp( cachedModel->Name() ) == 0 ) {
				if ( !cachedModel->IsLoaded() ) {
					cachedModel->LoadModel();
				} else if ( insideLevelLoad && !cachedModel->IsLevelLoadReferenced() ) {
					cachedModel->TouchData();
				} else if ( !insideLevelLoad ) {
					ReclaimRetainedModel( cachedModel );
				}
				cachedModel->SetLevelLoadReferenced( true );
				return cachedModel;
			}
		}

		R_ModelManager_FindLoadablePrebuiltMD5R( md5rName, loadableMD5RName );
	}

	if ( loadableMD5RName.Length() != 0 ) {
		model = new rvRenderModelMD5R;
		model->InitFromFile( loadableMD5RName.c_str() );
	} else if ( ( extension.Icmp( "ase" ) == 0 ) || ( extension.Icmp( "lwo" ) == 0 ) || ( extension.Icmp( "flt" ) == 0 ) ) {
		idRenderModelStatic *staticModel = new idRenderModelStatic;
		staticModel->InitFromFile( modelName );
		model = R_ModelManager_MaybeConvertStaticToMD5R( staticModel );
	} else if ( extension.Icmp( "ma" ) == 0 ) {
		model = new idRenderModelStatic;
		model->InitFromFile( modelName );
	} else if ( extension.Icmp( MD5_MESH_EXT ) == 0 ) {
		idRenderModelMD5 *md5Model = new idRenderModelMD5;
		md5Model->InitFromFile( modelName );
		model = R_ModelManager_MaybeConvertMD5ToMD5R( md5Model );
	} else if ( extension.Icmp( MD5R_MODEL_EXT ) == 0 ) {
		model = new rvRenderModelMD5R;
		model->InitFromFile( modelName );
	} else if ( extension.Icmp( "md3" ) == 0 ) {
		model = new idRenderModelMD3;
		model->InitFromFile( modelName );
	} else if ( extension.Icmp( "prt" ) == 0  ) {
		model = new idRenderModelPrt;
		model->InitFromFile( modelName );
	} else if ( extension.Icmp( "liquid" ) == 0  ) {
		model = new idRenderModelLiquid;
		model->InitFromFile( modelName );
	} else {

		if ( extension.Length() ) {
			common->Warning( "unknown model type '%s'", canonical.c_str() );
		}

		if ( !createIfNotFound ) {
			return NULL;
		}

		idRenderModelStatic	*smodel = new idRenderModelStatic;
		smodel->InitEmpty( modelName );
		smodel->MakeDefaultModel();

		model = smodel;
	}

	model->SetLevelLoadReferenced( true );

	if ( !createIfNotFound && model->IsDefaultModel() ) {
		delete model;
		model = NULL;

		return NULL;
	}

	AddModel( model );

	return model;
}

/*
=================
idRenderModelManagerLocal::AllocModel
=================
*/
idRenderModel *idRenderModelManagerLocal::AllocModel() {
	return new idRenderModelStatic();
}

/*
=================
idRenderModelManagerLocal::FreeModel
=================
*/
void idRenderModelManagerLocal::FreeModel( idRenderModel *model ) {
	if ( !model ) {
		return;
	}
	if ( !dynamic_cast<idRenderModelStatic *>( model ) ) {
		common->Error( "idRenderModelManager::FreeModel: model '%s' is not a static model", model->Name() );
		return;
	}
	if ( model == defaultModel ) {
		common->Error( "idRenderModelManager::FreeModel: can't free the default model" );
		return;
	}
	if ( model == beamModel || model == coneBeamModel ) {
		common->Error( "idRenderModelManager::FreeModel: can't free the beam model" );
		return;
	}
	if ( model == spriteModel ) { 
		common->Error( "idRenderModelManager::FreeModel: can't free the sprite model" );
		return;
	}

	// openQ4: a model freed mid-map (a shattered func_fracture, an effect's
	// model, an editor preview) may still be drawn by the frame the render
	// thread is running; wait for it, as the image and world paths do
	R_RenderThread_Sync( "free model" );
	R_CheckForEntityDefsUsingModel( model );
	RemoveModel( model );

	delete model;
}

/*
=================
idRenderModelManagerLocal::FindModel
=================
*/
idRenderModel *idRenderModelManagerLocal::FindModel( const char *modelName ) {
	return GetModel( modelName, true );
}

/*
=================
idRenderModelManagerLocal::CheckModel
=================
*/
idRenderModel *idRenderModelManagerLocal::CheckModel( const char *modelName ) {
	return GetModel( modelName, false );
}

/*
=================
idRenderModelManagerLocal::ContainsModel
=================
*/
bool idRenderModelManagerLocal::ContainsModel( const idRenderModel *model ) const {
	if ( model == NULL ) {
		return false;
	}

	const int key = R_ModelPointerHashKey( model );
	for ( int i = ptrHash.First( key ); i != -1; i = ptrHash.Next( i ) ) {
		if ( models[i] == model ) {
			return true;
		}
	}
	return false;
}

/*
=================
idRenderModelManagerLocal::DefaultModel
=================
*/
idRenderModel *idRenderModelManagerLocal::DefaultModel() {
	return defaultModel;
}

/*
=================
idRenderModelManagerLocal::AddModel
=================
*/
void idRenderModelManagerLocal::AddModel( idRenderModel *model ) {
	if ( model == NULL ) {
		return;
	}
	const int index = models.Append( model );
	hash.Add( hash.GenerateKey( model->Name(), false ), index );
	ptrHash.Add( R_ModelPointerHashKey( model ), index );
}

/*
=================
idRenderModelManagerLocal::RemoveModel
=================
*/
void idRenderModelManagerLocal::RemoveModel( idRenderModel *model ) {
	if ( model == NULL ) {
		return;
	}
	const int ptrKey = R_ModelPointerHashKey( model );
	int index = -1;
	for ( int i = ptrHash.First( ptrKey ); i != -1; i = ptrHash.Next( i ) ) {
		if ( models[i] == model ) {
			index = i;
			break;
		}
	}
	if ( index < 0 ) {
		return;
	}
	hash.RemoveIndex( hash.GenerateKey( model->Name(), false ), index );
	ptrHash.RemoveIndex( ptrKey, index );
	models.RemoveIndex( index );
}

/*
=================
idRenderModelManagerLocal::ReloadModels
=================
*/
void idRenderModelManagerLocal::ReloadModels( bool forceAll ) {
	if ( forceAll ) {
		common->Printf( "Reloading all model files...\n" );
	} else {
		common->Printf( "Checking for changed model files...\n" );
	}

	R_FreeDerivedData();

	// skip the default model at index 0
	for ( int i = 1 ; i < models.Num() ; i++ ) {
		idRenderModel	*model = models[i];

		// we may want to allow world model reloading in the future, but we don't now
		if ( !model->IsReloadable() ) {
			continue;
		}

		if ( !forceAll ) {
			// check timestamp
			ID_TIME_T current;

			fileSystem->ReadFile( model->Name(), NULL, &current );
			if ( FS_SourceStampCurrent( current, model->Timestamp() ) ) {
				continue;
			}
		}

		common->DPrintf( "reloading %s.\n", model->Name() );

		model->LoadModel();
	}

	// we must force the world to regenerate, because models may
	// have changed size, making their references invalid
	R_ReCreateWorldReferences();
}

/*
=================
idRenderModelManagerLocal::FreeModelVertexCaches
=================
*/
void idRenderModelManagerLocal::FreeModelVertexCaches() {
	R_RenderThread_Sync( "model caches" );
	for ( int i = 0 ; i < models.Num() ; i++ ) {
		idRenderModel *model = models[i];
		model->FreeVertexCache();
	}
}

/*
=================
idRenderModelManagerLocal::BeginLevelLoad
=================
*/
void idRenderModelManagerLocal::BeginLevelLoad() {
	insideLevelLoad = true;

	// Models decoded from the generated cache must not outlive a pure lock
	// (or fs_restrict): once the filesystem refuses those reads, purge them so
	// this level derives them again from the pure paks. See
	// idFileSystemLocal::GeneratedCacheReadsRefused.
	const bool purgeGeneratedCacheContent =
		!fileSystem->GeneratedCacheReadsEnabled( GENERATED_CACHE_RENDER_MODEL );
	int generatedCachePurges = 0;
	lruTransitionSeq++;

	for ( int i = 0 ; i < models.Num() ; i++ ) {
		idRenderModel *model = models[i];
		idRenderModelStatic *staticModel = dynamic_cast<idRenderModelStatic *>( model );
		const bool cacheContent = purgeGeneratedCacheContent && staticModel != NULL
			&& staticModel->HoldsGeneratedCacheContent();

		// a cache payload carries its own reloadable flag, so it is not
		// consulted here; every cached model came from a file it can reload
		if ( ( com_purgeAll.GetBool() && model->IsReloadable() ) || cacheContent ) {
			R_CheckForEntityDefsUsingModel( model );
			model->PurgeModel();
			if ( cacheContent ) {
				generatedCachePurges++;
			}
		} else if ( staticModel != NULL && model->IsLoaded() && model->IsReloadable()
				&& model->IsDynamicModel() == DM_STATIC && model->IsLevelLoadReferenced() ) {
			staticModel->SetLruTransitionSeq( lruTransitionSeq );
		}

		model->SetLevelLoadReferenced( false );
	}
	if ( generatedCachePurges > 0 ) {
		common->Printf( "%i models decoded from the generated cache purged: generated-cache reads are refused\n",
			generatedCachePurges );
	}

	// purge unused triangle surface memory
	R_PurgeTriSurfData( frameData );
}

/*
=================
idRenderModelManagerLocal::EndLevelLoad
=================
*/
void idRenderModelManagerLocal::EndLevelLoad() {
	common->Printf( "----- idRenderModelManagerLocal::EndLevelLoad -----\n" );

	int start = Sys_Milliseconds();

	insideLevelLoad = false;
	int	purgeCount = 0;
	int	keepCount = 0;
	int	loadCount = 0;
	int levelLruHits = 0;
	int lruRetainedCount = 0;
	int64 lruRetainedBytes = 0;
	int lruEvictedThisLoad = 0;

	const int retentionMB = cvarSystem->GetCVarInteger( "com_levelLoadAssetRetentionMB" );
	const bool pureLocked = fileSystem->GetOSMask() != -1 || cvarSystem->GetCVarBool( "fs_restrict" );
	const bool retainStaticModels = retentionMB > 0 && !com_purgeAll.GetBool() && !pureLocked;
	// Allocate 25% of the unified retention budget (at least 4 MiB when enabled) to static models.
	const int64 modelLruBudgetBytes = retainStaticModels
		? Max( static_cast<int64>( 4 ) << 20, ( static_cast<int64>( retentionMB ) << 20 ) / 4 )
		: 0;

	struct lruModelCandidate_t {
		idRenderModelStatic *	model;
		uint64_t				seq;
		int64					bytes;
	};
	idList<lruModelCandidate_t> retainCandidates;

	// purge any models not touched (retaining recent static models within LRU budget)
	for ( int i = 0 ; i < models.Num() ; i++ ) {
		idRenderModel *model = models[i];
		idRenderModelStatic *staticModel = dynamic_cast<idRenderModelStatic *>( model );

		if ( model->IsLevelLoadReferenced() && model->IsLoaded() ) {
			if ( staticModel != NULL && staticModel->IsRetainedInLru() ) {
				staticModel->SetRetainedInLru( false );
				levelLruHits++;
				modelLruHits++;
			}
			keepCount++;
			continue;
		}

		if ( !model->IsLevelLoadReferenced() && model->IsLoaded() && model->IsReloadable() ) {
			if ( retainStaticModels && staticModel != NULL && model->IsDynamicModel() == DM_STATIC ) {
				lruModelCandidate_t cand;
				cand.model = staticModel;
				cand.seq = staticModel->GetLruTransitionSeq();
				cand.bytes = Max( static_cast<int64>( 0 ), static_cast<int64>( model->Memory() ) );
				retainCandidates.Append( cand );
				continue;
			}
			purgeCount++;
			R_CheckForEntityDefsUsingModel( model );
			model->PurgeModel();
		} else {
			keepCount++;
		}
	}

	if ( retainCandidates.Num() > 1 ) {
		std::sort( retainCandidates.Ptr(), retainCandidates.Ptr() + retainCandidates.Num(),
			[]( const lruModelCandidate_t &a, const lruModelCandidate_t &b ) {
				if ( a.seq != b.seq ) {
					return a.seq > b.seq;
				}
				return a.bytes < b.bytes;
			} );
	}
	for ( int i = 0; i < retainCandidates.Num(); ++i ) {
		lruModelCandidate_t &cand = retainCandidates[ i ];
		if ( lruRetainedBytes + cand.bytes <= modelLruBudgetBytes ) {
			cand.model->SetRetainedInLru( true );
			lruRetainedBytes += cand.bytes;
			lruRetainedCount++;
			keepCount++;
		} else {
			purgeCount++;
			lruEvictedThisLoad++;
			modelLruEvictions++;
			R_CheckForEntityDefsUsingModel( cand.model );
			cand.model->PurgeModel();
		}
	}

	// purge unused triangle surface memory
	R_PurgeTriSurfData( frameData );

	// load any new ones (batching static-model surface finalization across idJobSystem workers)
	struct deferredStaticFinish_t {
		idRenderModelStatic *	model;
		idStr					cacheSettings;
	};
	struct modelSurfaceCleanupTask_t {
		srfTriangles_t *		geometry;
		bool					generateNormals;
		bool					useUnsmoothedTangents;
		triSurfCleanupResult_t	result;
	};
	const bool batchStaticFinish = ( common->GetParallelWorkerCount() > 0 );
	idList<deferredStaticFinish_t> deferredStaticModels;
	idRenderModel *loadingModel = NULL;
	try {
		for ( int i = 0 ; i < models.Num() ; i++ ) {
			idRenderModel *model = models[i];

			if ( model->IsLevelLoadReferenced() && !model->IsLoaded() && model->IsReloadable() ) {
				loadCount++;
				loadingModel = model;
				idRenderModelStatic *staticModel = batchStaticFinish ? dynamic_cast<idRenderModelStatic *>( model ) : NULL;
				// plain static models only: LoadModelDeferredFinish is not virtual and
				// knows only the static formats, and a purged MD5R (no joints) or MD3
				// (no file data) reports DM_STATIC too; they reload through LoadModel
				if ( staticModel != NULL && typeid( *staticModel ) == typeid( idRenderModelStatic )
						&& staticModel->IsDynamicModel() == DM_STATIC ) {
					staticModel->PurgeModel();
					bool needsFinish = false;
					idStr cacheSettings;
					staticModel->LoadModelDeferredFinish( needsFinish, cacheSettings );
					if ( needsFinish ) {
						deferredStaticFinish_t entry;
						entry.model = staticModel;
						entry.cacheSettings = cacheSettings;
						deferredStaticModels.Append( entry );
					}
				} else {
					model->LoadModel();
				}
				loadingModel = NULL;
				session->AdvanceLoadingAssetQueue( 1 );

				if ( ( loadCount & 15 ) == 0 ) {
					session->PacifierUpdate();
				}
			}
		}

		if ( deferredStaticModels.Num() > 0 ) {
			idList<int> preparedIndices;
			idList<modelSurfaceCleanupTask_t> cleanupTasks;
			cleanupTasks.SetGranularity( 128 );
			for ( int i = 0; i < deferredStaticModels.Num(); ++i ) {
				idRenderModelStatic *staticModel = deferredStaticModels[i].model;
				if ( staticModel->PrepareSurfacesForFinish( true ) ) {
					preparedIndices.Append( i );
					for ( int s = 0; s < staticModel->surfaces.Num(); ++s ) {
						const modelSurface_t &surf = staticModel->surfaces[s];
						modelSurfaceCleanupTask_t task = {};
						task.geometry = surf.geometry;
						task.generateNormals = surf.geometry->generateNormals;
						task.useUnsmoothedTangents = surf.shader->UseUnsmoothedTangents();
						cleanupTasks.Append( task );
					}
				} else {
					staticModel->FinishDeferredLoadCacheWrite( deferredStaticModels[i].cacheSettings );
				}
			}
			if ( cleanupTasks.Num() > 0 ) {
				common->RunParallelFor( cleanupTasks.Num(), []( int index, void *userData ) {
					modelSurfaceCleanupTask_t *tasks = static_cast<modelSurfaceCleanupTask_t *>( userData );
					modelSurfaceCleanupTask_t &task = tasks[index];
					R_CleanupTrianglesWorker(
						task.geometry,
						task.generateNormals,
						true,
						task.useUnsmoothedTangents,
						task.result );
				}, cleanupTasks.Ptr(), 2, true );
				for ( int t = 0; t < cleanupTasks.Num(); ++t ) {
					R_ReportCleanupTrianglesResult( cleanupTasks[t].result );
				}
			}
			for ( int i = 0; i < preparedIndices.Num(); ++i ) {
				deferredStaticFinish_t &entry = deferredStaticModels[ preparedIndices[i] ];
				entry.model->CompleteFinishedSurfaces();
				entry.model->FinishDeferredLoadCacheWrite( entry.cacheSettings );
			}
		}
	} catch ( ... ) {
		// an error in a later load, or while the batch is finished (a worker's
		// is raised once the workers stop), leaves the batched models loaded
		// but unfinished: purge them, so a later reference reloads them instead
		// of drawing them. A model PrepareSurfacesForFinish replaced with the
		// default box before raising its error is finished, and stays, as an
		// unbatched load leaves it. The model whose own load raised the error
		// is as unfinished.
		if ( loadingModel != NULL && !loadingModel->IsDefaultModel() ) {
			R_CheckForEntityDefsUsingModel( loadingModel );
			loadingModel->PurgeModel();
		}
		for ( int i = 0; i < deferredStaticModels.Num(); ++i ) {
			idRenderModelStatic *staticModel = deferredStaticModels[i].model;
			if ( staticModel->IsDefaultModel() ) {
				continue;
			}
			R_CheckForEntityDefsUsingModel( staticModel );
			staticModel->PurgeModel();
		}
		throw;
	}

	// _D3XP added this
	int	end = Sys_Milliseconds();
	common->Printf( "%5i models purged from previous level, ", purgeCount );
	common->Printf( "%5i models kept.\n", keepCount );
	if ( retainStaticModels || levelLruHits > 0 || lruEvictedThisLoad > 0 ) {
		common->Printf( "Model LRU retention: %d hits, %d kept (%.1f MiB), %d evicted\n",
			levelLruHits, lruRetainedCount, static_cast<double>( lruRetainedBytes ) / ( 1024.0 * 1024.0 ), lruEvictedThisLoad );
	}
	if ( loadCount ) {
		common->Printf( "%5i new models loaded in %5.1f seconds\n", loadCount, (end-start) * 0.001 );
	}
	// refresh peak resident bytes after load settles
	assetSubsystemResidency_t modelStats{};
	GetResidencyStats( modelStats );
	common->Printf( "---------------------------------------------------\n" );
}

/*
=================
idRenderModelManagerLocal::CountPendingLevelLoads
=================
*/
int idRenderModelManagerLocal::CountPendingLevelLoads() const {
	int pendingCount = 0;

	for ( int i = 0; i < models.Num(); i++ ) {
		idRenderModel *model = models[ i ];
		if ( model->IsLevelLoadReferenced() && !model->IsLoaded() && model->IsReloadable() ) {
			pendingCount++;
		}
	}

	return pendingCount;
}

/*
=================
idRenderModelManagerLocal::PrintMemInfo
=================
*/
void idRenderModelManagerLocal::PrintMemInfo( MemInfo_t *mi ) {
	int totalMem = 0;
	idFile *f;

	if ( mi == NULL ) {
		return;
	}

	f = fileSystem->OpenFileWrite( mi->filebase + "_models.txt" );
	if ( !f ) {
		return;
	}

	const int numModels = localModelManager.models.Num();
	idList<int> sortIndex;
	idList<int> modelMem;
	sortIndex.SetNum( numModels );
	modelMem.SetNum( numModels );

	for ( int i = 0; i < numModels; i++ ) {
		sortIndex[i] = i;
		idRenderModel *model = localModelManager.models[i];
		modelMem[i] = ( model != NULL && model->IsLoaded() ) ? model->Memory() : 0;
	}

	if ( numModels > 1 ) {
		std::sort( sortIndex.Ptr(), sortIndex.Ptr() + numModels, [&modelMem]( int a, int b ) {
			return modelMem[a] > modelMem[b];
		} );
	}

	// print next
	for ( int i = 0 ; i < numModels ; i++ ) {
		const int idx = sortIndex[i];
		idRenderModel *model = localModelManager.models[idx];
		if ( model == NULL || !model->IsLoaded() ) {
			continue;
		}

		const int mem = modelMem[idx];
		totalMem += mem;
		f->Printf( "%s %s\n", idStr::FormatNumber( mem ).c_str(), model->Name() );
	}

	mi->modelAssetsTotal = totalMem;

	f->Printf( "\nTotal model bytes allocated: %s\n", idStr::FormatNumber( totalMem ).c_str() );
	fileSystem->CloseFile( f );
}

/*
=================
idRenderModelManagerLocal::ReloadMD5ModelsForRefinement
=================
*/
void idRenderModelManagerLocal::ReloadMD5ModelsForRefinement() {
	const bool isDedicatedServer = ( cvarSystem->GetCVarInteger( "net_serverDedicated" ) != 0 );
	const int targetLevel = isDedicatedServer ? 0 : idMath::ClampInt( 0, 2, r_md5Subdivision.GetInteger() );
	const int targetScope = ( r_md5SubdivisionScope.GetInteger() != 0 ) ? 1 : 0;
	const float targetCreaseAngle = idMath::ClampFloat( 5.0f, 180.0f, r_md5SubdivisionCreaseAngle.GetFloat() );
	const float targetStrength = idMath::ClampFloat( 0.0f, 1.0f, r_md5SubdivisionStrength.GetFloat() );

	int reloadedCount = 0;
	for ( int i = 1; i < models.Num(); ++i ) {
		idRenderModel *model = models[i];
		if ( model == NULL || !model->IsLoaded() || !model->IsReloadable() ) {
			continue;
		}
		idRenderModelMD5 *md5Model = dynamic_cast<idRenderModelMD5 *>( model );
		if ( md5Model == NULL || !md5Model->NeedsRefinementReload( targetLevel, targetScope, targetCreaseAngle, targetStrength ) ) {
			continue;
		}
		if ( reloadedCount == 0 ) {
			R_RenderThread_Sync( "md5 refinement reload" );
		}
		R_CheckForEntityDefsUsingModel( md5Model );
		md5Model->LoadModel();
		++reloadedCount;
	}

	if ( reloadedCount > 0 ) {
		R_ReCreateWorldReferences();
	}
}

void idRenderModelManagerLocal::GetResidencyStats( assetSubsystemResidency_t &out ) const {
	out = assetSubsystemResidency_t();
	for ( int i = 0; i < models.Num(); ++i ) {
		idRenderModel *model = models[ i ];
		if ( model == NULL || !model->IsLoaded() ) {
			continue;
		}
		const int64 bytes = Max( static_cast<int64>( 0 ), static_cast<int64>( model->Memory() ) );
		const idRenderModelStatic *staticModel = dynamic_cast<const idRenderModelStatic *>( model );
		out.residentBytes += bytes;
		out.residentCount++;
		if ( staticModel != NULL && staticModel->IsRetainedInLru() ) {
			out.retainedLruBytes += bytes;
			out.retainedLruCount++;
		} else if ( !model->IsReloadable() ) {
			out.staticBytes += bytes;
			out.staticCount++;
		} else {
			out.dynamicBytes += bytes;
			out.dynamicCount++;
		}
	}
	if ( out.residentBytes > modelPeakResidentBytes ) {
		modelPeakResidentBytes = out.residentBytes;
	}
	out.peakResidentBytes = modelPeakResidentBytes;
	out.lruHits = modelLruHits;
	out.lruEvictions = modelLruEvictions;
}

int idRenderModelManagerLocal::EvictRetainedLruModels( const char *reason ) {
	R_RenderThread_Sync( "model lru eviction" );
	int evicted = 0;
	for ( int i = 0; i < models.Num(); ++i ) {
		idRenderModel *model = models[ i ];
		idRenderModelStatic *staticModel = dynamic_cast<idRenderModelStatic *>( model );
		if ( staticModel == NULL || !staticModel->IsRetainedInLru() || !model->IsLoaded() || !model->IsReloadable() ) {
			continue;
		}
		R_CheckForEntityDefsUsingModel( model );
		model->PurgeModel();
		evicted++;
		modelLruEvictions++;
	}
	if ( evicted > 0 && reason != NULL && reason[ 0 ] != '\0' ) {
		common->DPrintf( "Model LRU retention: evicted %d retained static models (%s)\n", evicted, reason );
	}
	return evicted;
}

void R_GetModelResidencyStats( assetSubsystemResidency_t &out ) {
	localModelManager.GetResidencyStats( out );
}

int R_EvictRetainedLruModels( const char *reason ) {
	return localModelManager.EvictRetainedLruModels( reason );
}

/*
=================
idRenderModelManagerLocal::PrintMd5RefinementStatus
=================
*/
void idRenderModelManagerLocal::PrintMd5RefinementStatus( bool verbose ) const {
	int loadedMd5Models = 0;
	int refinedMd5Models = 0;
	int totalRefinedMeshes = 0;
	int totalPatchMeshes = 0;
	int totalBaseVerts = 0;
	int totalRefinedVerts = 0;
	int totalBaseTris = 0;
	int totalRefinedTris = 0;
	float overallMaxDisp = 0.0f;

	for ( int i = 1; i < models.Num(); ++i ) {
		idRenderModel *model = models[i];
		if ( model == NULL || !model->IsLoaded() ) {
			continue;
		}
		const idRenderModelMD5 *md5Model = dynamic_cast<const idRenderModelMD5 *>( model );
		if ( md5Model == NULL ) {
			continue;
		}
		++loadedMd5Models;
		int refinedMeshes = 0, patchMeshes = 0;
		int baseVerts = 0, refinedVerts = 0;
		int baseTris = 0, refinedTris = 0;
		float maxDisp = 0.0f;
		md5Model->AccumulateRefinementStats(
			refinedMeshes, patchMeshes,
			baseVerts, refinedVerts,
			baseTris, refinedTris,
			maxDisp );
		if ( refinedMeshes > 0 ) {
			++refinedMd5Models;
			totalRefinedMeshes += refinedMeshes;
			totalPatchMeshes += patchMeshes;
			totalBaseVerts += baseVerts;
			totalRefinedVerts += refinedVerts;
			totalBaseTris += baseTris;
			totalRefinedTris += refinedTris;
			if ( maxDisp > overallMaxDisp ) {
				overallMaxDisp = maxDisp;
			}
			if ( verbose ) {
				common->Printf( "  %s: meshes=%d patches=%d verts=%d->%d tris=%d->%d maxDisp=%.3f\n",
					md5Model->Name(), refinedMeshes, patchMeshes,
					baseVerts, refinedVerts, baseTris, refinedTris, maxDisp );
			}
		}
	}

	const int level = r_md5Subdivision.GetInteger();
	const char *modeName = level == 0 ? "off" : ( level == 1 ? "medium" : "high" );
	common->Printf(
		"MD5 character mesh refinement: level=%d (%s) scope=%s creaseAngle=%.1f strength=%.2f loadedMd5=%d refinedModels=%d refinedMeshes=%d patches=%d verts=%d->%d tris=%d->%d maxDisp=%.3f\n",
		level,
		modeName,
		r_md5SubdivisionScope.GetInteger() == 0 ? "characters" : "all",
		r_md5SubdivisionCreaseAngle.GetFloat(),
		r_md5SubdivisionStrength.GetFloat(),
		loadedMd5Models,
		refinedMd5Models,
		totalRefinedMeshes,
		totalPatchMeshes,
		totalBaseVerts,
		totalRefinedVerts,
		totalBaseTris,
		totalRefinedTris,
		overallMaxDisp );
}

void R_ReloadMD5ModelsForRefinement( void ) {
	localModelManager.ReloadMD5ModelsForRefinement();
}

void R_Md5Refinement_PrintGfxInfo( void ) {
	localModelManager.PrintMd5RefinementStatus( false );
}

void R_Md5Refinement_Status_f( const idCmdArgs &args ) {
	const bool verbose = args.Argc() > 1 && idStr::Icmp( args.Argv( 1 ), "verbose" ) == 0;
	localModelManager.PrintMd5RefinementStatus( verbose );
}
