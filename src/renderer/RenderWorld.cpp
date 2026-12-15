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

/*
===================
R_ListRenderLightDefs_f
===================
*/
void R_ListRenderLightDefs_f( const idCmdArgs &args ) {
	int			i;
	idRenderLightLocal	*ldef;

	if ( !tr.primaryWorld ) {
		return;
	}
	int active = 0;
	int	totalRef = 0;
	int	totalIntr = 0;

	for ( i = 0 ; i < tr.primaryWorld->lightDefs.Num() ; i++ ) {
		ldef = tr.primaryWorld->lightDefs[i];
		if ( !ldef ) {
			common->Printf( "%4i: FREED\n", i );
			continue;
		}

		// count up the interactions
		int	iCount = 0;
		for ( idInteraction *inter = ldef->firstInteraction; inter != NULL; inter = inter->lightNext ) {
			iCount++;
		}
		totalIntr += iCount;

		// count up the references
		int	rCount = 0;
		for ( areaReference_t *ref = ldef->references ; ref ; ref = ref->ownerNext ) {
			rCount++;
		}
		totalRef += rCount;

		// the origin identifies an authored light for r_singleLight
		common->Printf( "%4i: %3i intr %2i refs %s at %s\n", i, iCount, rCount,
			ldef->lightShader != NULL ? ldef->lightShader->GetName() : "<null>",
			ldef->parms.origin.ToString( 0 ) );
		active++;
	}

	common->Printf( "%i lightDefs, %i interactions, %i areaRefs\n", active, totalIntr, totalRef );
}

/*
===================
R_ListRenderEntityDefs_f
===================
*/
void R_ListRenderEntityDefs_f( const idCmdArgs &args ) {
	int			i;
	idRenderEntityLocal	*mdef;

	if ( !tr.primaryWorld ) {
		return;
	}
	int active = 0;
	int	totalRef = 0;
	int	totalIntr = 0;

	for ( i = 0 ; i < tr.primaryWorld->entityDefs.Num() ; i++ ) {
		mdef = tr.primaryWorld->entityDefs[i];
		if ( !mdef ) {
			common->Printf( "%4i: FREED\n", i );
			continue;
		}

		// count up the interactions
		int	iCount = 0;
		for ( idInteraction *inter = mdef->firstInteraction; inter != NULL; inter = inter->entityNext ) {
			iCount++;
		}
		totalIntr += iCount;

		// count up the references
		int	rCount = 0;
		for ( areaReference_t *ref = mdef->entityRefs ; ref ; ref = ref->ownerNext ) {
			rCount++;
		}
		totalRef += rCount;

		common->Printf( "%4i: %3i intr %2i refs %s (%.0f %.0f %.0f)\n", i, iCount, rCount,
			mdef->parms.hModel != NULL ? mdef->parms.hModel->Name() : "<null>",
			mdef->parms.origin.x, mdef->parms.origin.y, mdef->parms.origin.z );
		active++;
	}

	common->Printf( "total active: %i\n", active );
}

/*
===================
idRenderWorldLocal::idRenderWorldLocal
===================
*/
idRenderWorldLocal::idRenderWorldLocal() {
	mapName.Clear();
	mapTimeStamp = FILE_NOT_FOUND_TIMESTAMP;
	worldFromGeneratedCache = false;
	mapFileCRC = 0u;

	generateAllInteractionsCalled = false;

	areaNodes = NULL;
	numAreaNodes = 0;

	portalAreas = NULL;
	numPortalAreas = 0;
	connectedAreaNum = 0;

	lightGridAvailabilityFrame = -1;
	anyLightGridAvailable = false;
	lightGridPackFile = NULL;

	areaScreenRect = NULL;

	doublePortals = NULL;
	numInterAreaPortals = 0;
	md5rProcData = NULL;

	interactionTable = 0;
	interactionTableWidth = 0;
	interactionTableHeight = 0;
	pendingDemoTimeOffset = false;

	forcedAmbientLightHandle = -1;
	forcedAmbientLightLevel = 0.0f;
}

/*
===================
idRenderWorldLocal::~idRenderWorldLocal
===================
*/
idRenderWorldLocal::~idRenderWorldLocal() {
	R_RenderThread_Sync( "world" );
	for ( int i = 0; i < pendingDefOps.Num(); i++ ) {
		delete pendingDefOps[i].winding;
		pendingDefOps[i].winding = NULL;
	}
	pendingDefOps.Clear();
	// free all the entityDefs, lightDefs, portals, etc
	FreeWorld();

	// free up the debug lines, polys, and text
	RB_ClearDebugPolygons( 0 );
	RB_ClearDebugLines( 0 );
	RB_ClearDebugText( 0 );
}

/*
===================
idRenderWorldLocal::FreeDeferredLightDefs
===================
*/
void idRenderWorldLocal::FreeDeferredLightDefs() {
	for ( int i = 0; i < deferredFreeLightDefs.Num(); i++ ) {
		idRenderLightLocal *light = deferredFreeLightDefs[i];
		if ( light == NULL ) {
			continue;
		}
		R_FreeLightDefDerivedData( light );
		delete light;
	}
	deferredFreeLightDefs.Clear();

	for ( int i = 0; i < deferredFreeEntityDefs.Num(); i++ ) {
		delete deferredFreeEntityDefs[i];
	}
	deferredFreeEntityDefs.Clear();

	for ( int i = 0; i < pendingModelDeletes.Num(); i++ ) {
		delete pendingModelDeletes[i];
	}
	pendingModelDeletes.Clear();
}

/*
===================
idRenderWorldLocal::QueueDefOp

Returns NULL when no frame is in flight on the render thread, and the caller
applies its change immediately.
===================
*/
idRenderWorldLocal::pendingDefOp_t *idRenderWorldLocal::QueueDefOp( pendingDefOpType_t type, qhandle_t handle ) {
	if ( !R_RenderThread_InFlight() || R_RenderThread_OnRenderThread() || R_RenderThread_FrontEndMayOverlap() ) {
		return NULL;
	}
	// If the game frees an entity or light after updating it during the same
	// in-flight frame, cancel earlier queued ops for that handle so
	// ApplyPendingDefOps never dereferences game-owned pointers (joints,
	// callbackData, gui) that the caller freed right after FreeEntityDef/FreeLightDef.
	if ( type == PENDING_FREE_ENTITY ) {
		for ( int i = 0; i < pendingDefOps.Num(); i++ ) {
			pendingDefOp_t &prev = pendingDefOps[i];
			if ( prev.handle == handle && ( prev.type == PENDING_UPDATE_ENTITY
					|| prev.type == PENDING_DECAL || prev.type == PENDING_OVERLAY
					|| prev.type == PENDING_REMOVE_DECALS ) ) {
				delete prev.winding;
				prev.winding = NULL;
				prev.type = PENDING_CANCELLED;
			}
		}
	} else if ( type == PENDING_FREE_LIGHT ) {
		for ( int i = 0; i < pendingDefOps.Num(); i++ ) {
			pendingDefOp_t &prev = pendingDefOps[i];
			if ( prev.handle == handle && prev.type == PENDING_UPDATE_LIGHT ) {
				prev.type = PENDING_CANCELLED;
			}
		}
	}
	pendingDefOp_t &op = pendingDefOps.Alloc();
	op.type = type;
	op.handle = handle;
	op.winding = NULL;
	return &op;
}

/*
===================
idRenderWorldLocal::FindPendingDefOp

The latest queued update or free of a def, so the game reads back what it
last wrote.
===================
*/
const idRenderWorldLocal::pendingDefOp_t *idRenderWorldLocal::FindPendingDefOp( qhandle_t handle, bool light ) const {
	for ( int i = pendingDefOps.Num() - 1; i >= 0; i-- ) {
		const pendingDefOp_t &op = pendingDefOps[i];
		if ( op.handle != handle ) {
			continue;
		}
		if ( light ? ( op.type == PENDING_UPDATE_LIGHT || op.type == PENDING_FREE_LIGHT )
				: ( op.type == PENDING_UPDATE_ENTITY || op.type == PENDING_FREE_ENTITY ) ) {
			return &op;
		}
	}
	return NULL;
}

/*
===================
idRenderWorldLocal::ApplyPendingDefOps

Main thread, from R_RenderThread_Sync once the frame on the render thread has
finished. Nothing is in flight, so each call takes its immediate path.
===================
*/
void idRenderWorldLocal::ApplyPendingDefOps( void ) {
	for ( int i = 0; i < pendingDefOps.Num(); i++ ) {
		// nothing is in flight, so an applied call queues nothing more
		pendingDefOp_t &op = pendingDefOps[i];
		switch ( op.type ) {
			case PENDING_CANCELLED:
				break;
			case PENDING_UPDATE_ENTITY:
				UpdateEntityDef( op.handle, &op.entity );
				break;
			case PENDING_FREE_ENTITY:
				FreeEntityDef( op.handle );
				break;
			case PENDING_UPDATE_LIGHT:
				UpdateLightDef( op.handle, &op.light );
				break;
			case PENDING_FREE_LIGHT:
				FreeLightDef( op.handle );
				break;
			case PENDING_DECAL_ONTO_WORLD:
				ProjectDecalOntoWorld( *op.winding, op.projectionOrigin, op.parallel, op.fadeDepth, op.material, op.startTime );
				break;
			case PENDING_DECAL:
				ProjectDecal( op.handle, *op.winding, op.projectionOrigin, op.parallel, op.fadeDepth, op.material, op.startTime );
				break;
			case PENDING_OVERLAY:
				ProjectOverlay( op.handle, op.localTextureAxis, op.material );
				break;
			case PENDING_REMOVE_DECALS:
				RemoveDecals( op.handle );
				break;
		}
		delete op.winding;
		op.winding = NULL;
	}
	// keep the storage; the next tic queues about as many
	pendingDefOps.SetNum( 0, false );
}

/*
===================
idRenderWorldLocal::DeleteEffectModel

Effect snapshots are rebuilt every view and freed as effects end, often
during the game tic. Their surfaces are draw surfaces of the frame in
flight, and deleting them reaches the vertex cache, so a frame on the render
thread defers the delete to R_ToggleSmpFrame.
===================
*/
void idRenderWorldLocal::DeleteEffectModel( idRenderModel *model ) {
	if ( model == NULL ) {
		return;
	}
	if ( R_RenderThread_InFlight() && !R_RenderThread_OnRenderThread() ) {
		pendingModelDeletes.Append( model );
		return;
	}
	delete model;
}

/*
===================
ResizeInteractionTable
===================
*/
void idRenderWorldLocal::ResizeInteractionTable() {
	// openQ4: the table is sized once, with 100 spare entity and light slots,
	// and id dumped it on overflow ("we may want to resize this in the future
	// if it turns out to be common"). It is common: The Awakening's maps spawn
	// past the spare slots, and without the table every visible light walked
	// each entity's interaction list, every view, for the rest of the map.
	// Grow it by half instead and refill it from the lights' interaction
	// chains, which hold exactly what the table held (a light awaiting its
	// frame's end has already left both lightDefs and the table).
	const int newWidth = Max( entityDefs.Num() + 100, interactionTableWidth + interactionTableWidth / 2 );
	const int newHeight = Max( lightDefs.Num() + 100, interactionTableHeight + interactionTableHeight / 2 );
	static const size_t MAX_INTERACTION_TABLE_BYTES = 256u * 1024u * 1024u;
	const size_t maxEntries = MAX_INTERACTION_TABLE_BYTES / sizeof( *interactionTable );
	const bool overflowed = ( newWidth <= 0 || newHeight <= 0
		|| static_cast<size_t>( newWidth ) > maxEntries / static_cast<size_t>( newHeight ) );
	const size_t newBytes = overflowed
		? ( MAX_INTERACTION_TABLE_BYTES + 1u )
		: ( static_cast<size_t>( newWidth ) * static_cast<size_t>( newHeight ) * sizeof( *interactionTable ) );
	if ( overflowed || newBytes > MAX_INTERACTION_TABLE_BYTES ) {
		common->Printf( "idRenderWorldLocal::ResizeInteractionTable: %d x %d exceeds %zu bytes; dropping the table\n",
			newWidth, newHeight, MAX_INTERACTION_TABLE_BYTES );
		R_StaticFree( interactionTable );
		interactionTable = NULL;
		return;
	}
	idInteraction **newTable = static_cast<idInteraction **>( R_ClearedStaticAlloc( newBytes ) );
	for ( int i = 0; i < lightDefs.Num(); i++ ) {
		const idRenderLightLocal *ldef = lightDefs[i];
		if ( ldef == NULL || ldef->interactionTableDetached ) {
			continue;
		}
		for ( idInteraction *inter = ldef->firstInteraction; inter != NULL; inter = inter->lightNext ) {
			if ( inter->entityDef == NULL ) {
				continue;
			}
			newTable[ static_cast<size_t>( ldef->index ) * static_cast<size_t>( newWidth ) + static_cast<size_t>( inter->entityDef->index ) ] = inter;
		}
	}
	R_StaticFree( interactionTable );
	interactionTable = newTable;
	common->DPrintf( "idRenderWorldLocal::ResizeInteractionTable: grown to %d entities x %d lights (%zu bytes)\n",
		newWidth, newHeight, newBytes );
	interactionTableWidth = newWidth;
	interactionTableHeight = newHeight;
}

/*
===================
AddEffectDef
===================
*/
qhandle_t idRenderWorldLocal::AddEffectDef(const renderEffect_t* reffect, int time) { 
	int effectHandle = effectsDef.FindNull();
	if (effectHandle == -1) {
		effectHandle = effectsDef.Append(NULL);
	}
	if ( UpdateEffectDef( effectHandle, reffect, time ) ) {
		FreeEffectDef( effectHandle );
		return -1;
	}
	return effectHandle;
}

/*
===================
UpdateEffectDef
===================
*/
bool idRenderWorldLocal::UpdateEffectDef(qhandle_t effectHandle, const renderEffect_t* reffect, int time) {
	// create new slots if needed
	if (effectHandle < 0 || effectHandle > LUDICROUS_INDEX) {
		common->Error("idRenderWorld::UpdateEffectDef: index = %i", effectHandle);
	}
	while ( effectHandle >= effectsDef.Num() ) {
		effectsDef.Append( NULL );
	}

	bool createNew = false;
	rvRenderEffectLocal* def = effectsDef[effectHandle];
	if ( def == NULL ) {
		def = new rvRenderEffectLocal();
		effectsDef[effectHandle] = def;
		def->index = effectHandle;
		def->world = this;
		def->dynamicModel = NULL;
		def->dynamicModelFrameCount = 0;
		def->cullOriginValid = false;
		def->cullAreasValid = false;
		def->cachedRenderBoundsModel = NULL;
		def->cachedRenderBoundsFrame = -1;
		def->cachedRenderBoundsHasBounds = false;
		def->cachedRenderBounds.Clear();
		def->updateFramenum = -1;
		def->newEffect = false;
		def->expired = true;
		def->archived = false;
		def->referenceBounds.Clear();
		def->effect = NULL;
		createNew = true;
	}

	const idDecl *previousDeclEffect = def->parms.declEffect;
	def->parms = *reffect;
	def->gameTime = time;
	def->lastModifiedFrameNum = tr.frameCount;
	if ( session->writeDemo ) {
		def->archived = false;
	}

	const bool declChanged = ( !createNew && previousDeclEffect != reffect->declEffect );
	// Expiry is a terminal state for the current effect instance. Callers such as
	// rvClientEffect expect UpdateEffectDef() to report that completion so they can
	// free the handle; auto-recreating an expired one-shot effect turns impact
	// sounds/decals into per-frame replays as long as the owner keeps updating it.
	const bool recreateEffect = createNew || declChanged || def->effect == NULL;
	if ( recreateEffect ) {
		if ( def->effect != NULL ) {
			bse->FreeEffect( def );
			def->effect = NULL;
		}
		def->serviceTime = time - 1;
		def->updateFramenum = -1;
		def->newEffect = true;
		def->expired = false;
		def->referenceBounds.Clear();

		const float startTimeSeconds = static_cast<float>( time ) * 0.001f;
		if ( !bse->PlayEffect( def, startTimeSeconds ) ) {
			def->expired = true;
			return true;
		}
	}

	const float effectTimeSeconds = static_cast<float>( time ) * 0.001f;
	def->updateFramenum = tr.frameCount;
	if ( bse->ServiceEffect( def, effectTimeSeconds, effectTimeSeconds ) ) {
		if ( def->dynamicModel ) {
			DeleteEffectModel( def->dynamicModel );
			def->dynamicModel = NULL;
			def->dynamicModelFrameCount = 0;
		}
		def->expired = true;
		return true;
	}

	return def->expired;
}

void idRenderWorldLocal::FreeEffectDef(qhandle_t effectHandle) {
	if (effectHandle < 0 || effectHandle >= effectsDef.Num()) {
		return;
	}
	if (effectsDef[effectHandle] == NULL) {
		return;
	}

	if ( session->writeDemo && effectsDef[effectHandle]->archived ) {
		WriteFreeEffect( effectHandle );
	}

	if (effectsDef[effectHandle]->dynamicModel) {
		DeleteEffectModel( effectsDef[effectHandle]->dynamicModel );
		effectsDef[effectHandle]->dynamicModel = NULL;
		effectsDef[effectHandle]->dynamicModelFrameCount = 0;
	}

	bse->FreeEffect(effectsDef[effectHandle]);

	if (effectsDef[effectHandle] != NULL)
		delete effectsDef[effectHandle];
	
	effectsDef[effectHandle] = NULL;
}

void idRenderWorldLocal::StopEffectDef(qhandle_t effectHandle) { 
	if (effectHandle < 0 || effectHandle >= effectsDef.Num()) {
		return;
	}
	if (effectsDef[effectHandle] == NULL)
		return;

	if ( session->writeDemo ) {
		WriteStopEffect( effectHandle );
		effectsDef[effectHandle]->archived = false;
	}

	bse->StopEffect(effectsDef[effectHandle]);
}

const class rvRenderEffectLocal* idRenderWorldLocal::GetEffectDef(qhandle_t effectHandle) const { 
	if (effectHandle < 0 || effectHandle >= effectsDef.Num()) {
		return NULL;
	}
	return effectsDef[effectHandle]; 
}

bool idRenderWorldLocal::EffectDefHasSound(const renderEffect_s* reffect) { 
	return bse->CheckDefForSound(reffect); 
}

/*
===================
AddEntityDef
===================
*/
qhandle_t idRenderWorldLocal::AddEntityDef( const renderEntity_t *re ){
	// try and reuse a free spot
	int entityHandle = entityDefs.FindNull();
	if ( entityHandle == -1 ) {
		entityHandle = entityDefs.Append( NULL );
		if ( interactionTable && entityDefs.Num() > interactionTableWidth ) {
			ResizeInteractionTable();
		}
	}

	UpdateEntityDef( entityHandle, re );
	
	return entityHandle;
}

/*
==============
UpdateEntityDef

Does not write to the demo file, which will only be updated for
visible entities
==============
*/
int c_callbackUpdate;

void idRenderWorldLocal::UpdateEntityDef( qhandle_t entityHandle, const renderEntity_t *re ) {
	if ( entityHandle >= 0 && entityHandle < entityDefs.Num() && entityDefs[entityHandle] != NULL ) {
		// the frame on the render thread may still draw this def
		if ( pendingDefOp_t *op = QueueDefOp( PENDING_UPDATE_ENTITY, entityHandle ) ) {
			op->entity = *re;
			return;
		}
	}
	if ( r_skipUpdates.GetBool() ) {
		return;
	}

	tr.pc.c_entityUpdates++;

	if ( !re->hModel && !re->callback ) {
		common->Error( "idRenderWorld::UpdateEntityDef: NULL hModel" );
	}

	// create new slots if needed
	if ( entityHandle < 0 || entityHandle > LUDICROUS_INDEX ) {
		common->Error( "idRenderWorld::UpdateEntityDef: index = %i", entityHandle );
	}
	while ( entityHandle >= entityDefs.Num() ) {
		entityDefs.Append( NULL );
	}
	// Growing the def list past the interaction table dimension would make the
	// ldef*width+edef index used to address interactionTable run out of bounds;
	// dump and rebuild the table exactly as AddEntityDef does on growth.
	if ( interactionTable && entityDefs.Num() > interactionTableWidth ) {
		ResizeInteractionTable();
	}

	// Track before the early-out paths below. Those return only when nothing that
	// matters changed, which includes the flag, so tracking here is correct for
	// every path rather than for the ones that happen to reach the bottom.
	TrackThroughWorldOutlineEntity( entityHandle, re->outlineFlags );

	idRenderEntityLocal	*def = entityDefs[entityHandle];
	if ( def ) {

		if ( !re->forceUpdate ) {

			// check for exact match (OPTIMIZE: check through pointers more)
			if ( !re->joints && !re->callbackData && !def->dynamicModel && !memcmp( re, &def->parms, sizeof( *re ) ) ) {
				return;
			}

			// if the only thing that changed was shaderparms, we can just leave things as they are
			// after updating parms

			// if we have a callback function and the bounds, origin, axis and model match,
			// then we can leave the references as they are
			if ( re->callback ) {

				bool axisMatch = ( re->axis == def->parms.axis );
				bool originMatch = ( re->origin == def->parms.origin );
				bool boundsMatch = ( re->bounds == def->referenceBounds );
				bool modelMatch = ( re->hModel == def->parms.hModel );

				if ( boundsMatch && originMatch && axisMatch && modelMatch ) {
					// only clear the dynamic model and interaction surfaces if they exist
					c_callbackUpdate++;
					R_ClearEntityDefDynamicModel( def );
					def->parms = *re;
					return;
				}
			}
		}

		// a transform-only update (interpolated presentation frames, movers
		// carrying riders) leaves the model-space skinned snapshot intact, so
		// the renderer can skip regenerating it; interactions, shadow volumes,
		// and area references still rebuild against the new transform below
		bool keepDynamicModel = false;
		if ( r_useRepeatedStateReuse.GetBool()
			&& !re->forceUpdate
			&& !session->readDemo
			&& def->dynamicModel != NULL
			&& re->hModel != NULL
			&& re->hModel == def->parms.hModel
			&& re->hModel->IsDynamicModel() == DM_CACHED
			&& re->callback == NULL
			&& re->callbackData == def->parms.callbackData
			&& re->customShader == def->parms.customShader
			&& re->customSkin == def->parms.customSkin
			&& re->referenceShader == def->parms.referenceShader
			&& re->suppressSurfaceMask == def->parms.suppressSurfaceMask
			&& re->suppressLOD == def->parms.suppressLOD
			&& re->numJoints == def->parms.numJoints
			&& ( ( re->joints == NULL ) == ( def->parms.joints == NULL ) )
			&& memcmp( re->shaderParms, def->parms.shaderParms, sizeof( re->shaderParms ) ) == 0 ) {
			if ( re->joints == NULL ) {
				keepDynamicModel = ( def->parms.callback == NULL );
			} else if ( def->dynamicModelJointsHashValid
				&& R_HashJointMatrices( re->joints, re->numJoints ) == def->dynamicModelJointsHash ) {
				keepDynamicModel = true;
			}
			if ( keepDynamicModel ) {
				tr.pc.c_entitySnapshotsReused++;

				// A bytewise-identical update whose joint contents also hashed equal
				// derives nothing new: interactions, area references, and the model
				// matrix would rebuild to exactly what they already are, so keep them.
				// lastModifiedFrameNum must still advance: R_ShadowMapCasterIsDynamic
				// has one frame of hysteresis, so letting the counter stall would
				// oscillate tick-rate-animated entities between the static and dynamic
				// caster sets at render rates above the game tick and churn the cached
				// static shadow tiles through the caster signature hash.
				if ( re->callbackData == NULL
					&& !session->writeDemo
					&& memcmp( re, &def->parms, sizeof( *re ) ) == 0 ) {
					tr.pc.c_entityUpdatesElided++;
					def->lastModifiedFrameNum = tr.frameCount;
					return;
				}
			}
		}

		// Non-callback entities (including presentation-posed skeletons and static
		// models whose shaderParms update) keep their area references and
		// interaction links when placement, reference bounds, model, and
		// interaction-routing flags are unchanged.
		if ( r_useRepeatedStateReuse.GetBool()
			&& !re->forceUpdate
			&& !session->readDemo
			&& !session->writeDemo
			&& re->callback == NULL
			&& re->hModel != NULL
			&& re->hModel == def->parms.hModel
			&& def->entityRefs != NULL
			&& re->axis == def->parms.axis
			&& re->origin == def->parms.origin
			&& re->callbackData == def->parms.callbackData
			&& re->customShader == def->parms.customShader
			&& re->customSkin == def->parms.customSkin
			&& re->referenceShader == def->parms.referenceShader
			&& re->suppressSurfaceMask == def->parms.suppressSurfaceMask
			&& re->suppressLOD == def->parms.suppressLOD
			&& re->noShadow == def->parms.noShadow
			&& re->noSelfShadow == def->parms.noSelfShadow
			&& re->noDynamicInteractions == def->parms.noDynamicInteractions
			&& re->suppressSurfaceInViewID == def->parms.suppressSurfaceInViewID
			&& re->suppressShadowInViewID == def->parms.suppressShadowInViewID
			&& re->suppressShadowInLightID == def->parms.suppressShadowInLightID
			&& re->allowSurfaceInViewID == def->parms.allowSurfaceInViewID
			&& re->weaponDepthHackInViewID == def->parms.weaponDepthHackInViewID
			&& re->modelDepthHack == def->parms.modelDepthHack ) {
			const dynamicModel_t dynType = re->hModel->IsDynamicModel();
			if ( dynType == DM_STATIC || dynType == DM_CACHED ) {
				const idBounds newBounds = re->hModel->Bounds( re );
				if ( !newBounds.IsCleared() && newBounds == def->referenceBounds ) {
					if ( dynType == DM_STATIC || keepDynamicModel ) {
						tr.pc.c_entityUpdatesElided++;
						def->parms = *re;
						def->lastModifiedFrameNum = tr.frameCount;
						return;
					}
					R_ClearEntityDefDynamicModel( def );
					def->parms = *re;
					def->lastModifiedFrameNum = tr.frameCount;
					return;
				}
			}
		}

		// save any decals if the model is the same, allowing marks to move with entities
		if ( def->parms.hModel == re->hModel ) {
			R_FreeEntityDefDerivedData( def, true, true, keepDynamicModel );
		} else {
			R_FreeEntityDefDerivedData( def, false, false );
		}
	} else {
		// creating a new one
		def = new idRenderEntityLocal;
		entityDefs[entityHandle] = def;

		def->world = this;
		def->index = entityHandle;
	}

	def->parms = *re;

	R_AxisToModelMatrix( def->parms.axis, def->parms.origin, def->modelMatrix );

	def->lastModifiedFrameNum = tr.frameCount;
	if ( session->writeDemo && def->archived ) {
		WriteFreeEntity( entityHandle );
		def->archived = false;
	}

	// optionally immediately issue any callbacks
	if ( !r_useEntityCallbacks.GetBool() && def->parms.callback ) {
		R_IssueEntityDefCallback( def );
	}

	// based on the model bounds, add references in each area
	// that may contain the updated surface
	R_CreateEntityRefs( def );
}

/*
===================
FreeEntityDef

Frees all references and lit surfaces from the model, and
NULL's out it's entry in the world list
===================
*/
void idRenderWorldLocal::FreeEntityDef( qhandle_t entityHandle ) {
	idRenderEntityLocal	*def;

	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
		common->Printf( "idRenderWorld::FreeEntityDef: handle %i > %i\n", entityHandle, entityDefs.Num() );
		return;
	}

	def = entityDefs[entityHandle];
	if ( !def ) {
		common->Printf( "idRenderWorld::FreeEntityDef: handle %i is NULL\n", entityHandle );
		return;
	}
	if ( QueueDefOp( PENDING_FREE_ENTITY, entityHandle ) != NULL ) {
		return;
	}

	// Drop the handle before the slot can be reused, or the next entity to take it
	// inherits a ring it never asked for.
	TrackThroughWorldOutlineEntity( entityHandle, 0 );

	R_FreeEntityDefDerivedData( def, false, false );

	if ( session->writeDemo && def->archived ) {
		WriteFreeEntity( entityHandle );
	}
	// a later entity in this slot draws its own in-world GUI, if any
	FreeDemoGuiSurfaces( entityHandle );
	// and a recording writes its first joints in full; playback keeps the
	// handle's history, since a demo's DC_DELETE_ENTITYDEF is not always a free
	if ( session->writeDemo != NULL && this == session->rw ) {
		ResetDemoJointHistory( entityHandle );
	}

	// if we are playing a demo, these will have been freed
	// in R_FreeEntityDefDerivedData(), otherwise the gui
	// object still exists in the game

	def->parms.gui[ 0 ] = NULL;
	def->parms.gui[ 1 ] = NULL;
	def->parms.gui[ 2 ] = NULL;
	if ( def->demoRemoteRenderView != NULL ) {
		delete def->demoRemoteRenderView;
		def->demoRemoteRenderView = NULL;
	}

	// a later idRenderEntityLocal allocation recycling this address must not
	// revive this def's memoized draw-surf areas
	R_InvalidateDrawSurfAreaMemoForEntity( def );

	entityDefs[ entityHandle ] = NULL;
	if ( R_RenderThread_InFlight() ) {
		// the frame on the render thread may still read def->parms through
		// its viewEntitys; R_ToggleSmpFrame deletes it once that frame is done
		deferredFreeEntityDefs.Append( def );
		return;
	}
	delete def;
}

/*
==================
GetRenderEntity
==================
*/
const renderEntity_t *idRenderWorldLocal::GetRenderEntity( qhandle_t entityHandle ) const {
	idRenderEntityLocal	*def;

	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
		common->Printf( "idRenderWorld::GetRenderEntity: invalid handle %i [0, %i]\n", entityHandle, entityDefs.Num() );
		return NULL;
	}

	def = entityDefs[entityHandle];
	if ( !def ) {
		common->Printf( "idRenderWorld::GetRenderEntity: handle %i is NULL\n", entityHandle );
		return NULL;
	}

	if ( const pendingDefOp_t *op = FindPendingDefOp( entityHandle, false ) ) {
		if ( op->type == PENDING_FREE_ENTITY ) {
			common->Printf( "idRenderWorld::GetRenderEntity: handle %i is NULL\n", entityHandle );
			return NULL;
		}
		return &op->entity;
	}
	return &def->parms;
}

/*
==================
AddLightDef
==================
*/
qhandle_t idRenderWorldLocal::AddLightDef( const renderLight_t *rlight ) {
	// try and reuse a free spot
	int lightHandle = lightDefs.FindNull();

	if ( lightHandle == -1 ) {
		lightHandle = lightDefs.Append( NULL );
		if ( interactionTable && lightDefs.Num() > interactionTableHeight ) {
			ResizeInteractionTable();
		}
	}
	UpdateLightDef( lightHandle, rlight );

	return lightHandle;
}

/*
=================
UpdateLightDef

The generation of all the derived interaction data will
usually be deferred until it is visible in a scene

Does not write to the demo file, which will only be done for visible lights
=================
*/
void idRenderWorldLocal::UpdateLightDef( qhandle_t lightHandle, const renderLight_t *rlight ) {
	if ( lightHandle >= 0 && lightHandle < lightDefs.Num() && lightDefs[lightHandle] != NULL ) {
		// the frame on the render thread may still read this light's parms
		if ( pendingDefOp_t *op = QueueDefOp( PENDING_UPDATE_LIGHT, lightHandle ) ) {
			op->light = *rlight;
			return;
		}
	}
	if ( r_skipUpdates.GetBool() ) {
		static bool s_warned = false;
		if ( !s_warned ) {
			common->Warning( "UpdateLightDef skipped due to r_skipUpdates=1" );
			s_warned = true;
		}
		return;
	}

	tr.pc.c_lightUpdates++;

	renderLight_t sanitizedLight = *rlight;
	sanitizedLight.prelightModel = R_SanitizePrelightModelPointer( sanitizedLight.prelightModel );
	rlight = &sanitizedLight;

	// create new slots if needed
	if ( lightHandle < 0 || lightHandle > LUDICROUS_INDEX ) {
		common->Error( "idRenderWorld::UpdateLightDef: index = %i", lightHandle );
	}
	while ( lightHandle >= lightDefs.Num() ) {
		lightDefs.Append( NULL );
	}
	// Keep the interaction table sized to the light-def list, as AddLightDef
	// does: the ldef*width+edef index would otherwise address out of bounds.
	if ( interactionTable && lightDefs.Num() > interactionTableHeight ) {
		ResizeInteractionTable();
	}

	bool justUpdate = false;
	idRenderLightLocal *light = lightDefs[lightHandle];
	if ( light ) {
		// if the shape of the light stays the same, we don't need to dump
		// any of our derived data, because shader parms are calculated every frame
		if ( rlight->axis == light->parms.axis && rlight->end == light->parms.end &&
			 rlight->lightCenter == light->parms.lightCenter && rlight->lightRadius == light->parms.lightRadius &&
			 rlight->noShadows == light->parms.noShadows && rlight->noDynamicShadows == light->parms.noDynamicShadows &&
			 rlight->origin == light->parms.origin &&
			 rlight->parallel == light->parms.parallel && rlight->pointLight == light->parms.pointLight &&
			 rlight->right == light->parms.right && rlight->start == light->parms.start &&
			 rlight->target == light->parms.target && rlight->up == light->parms.up && 
			 rlight->shader == light->lightShader && rlight->prelightModel == light->parms.prelightModel ) {
			justUpdate = true;
		} else {
			// if we are updating shadows, the prelight model is no longer valid
			light->lightHasMoved = true;
			// Whether the light is moving is asked of its geometry alone. The
			// test above also fails for another shader or prelight model, and
			// a light that has moved once has its prelight model dropped, so
			// it fails on every later update of a light that now holds still.
			if ( !( rlight->origin == light->parms.origin && rlight->axis == light->parms.axis
					&& rlight->lightRadius == light->parms.lightRadius
					&& rlight->lightCenter == light->parms.lightCenter
					&& rlight->target == light->parms.target && rlight->up == light->parms.up
					&& rlight->right == light->parms.right && rlight->start == light->parms.start
					&& rlight->end == light->parms.end
					&& rlight->pointLight == light->parms.pointLight
					&& rlight->parallel == light->parms.parallel ) ) {
				light->lastMovedFrameNum = tr.frameCount;
			}
			R_FreeLightDefDerivedData( light );
		}
	} else {
		// create a new one
		light = new idRenderLightLocal;
		lightDefs[lightHandle] = light;

		light->world = this;
		light->index = lightHandle;
	}

	light->parms = *rlight;
	light->lastModifiedFrameNum = tr.frameCount;
	if ( session->writeDemo && light->archived ) {
		WriteFreeLight( lightHandle );
		light->archived = false;
	}

	if ( light->lightHasMoved ) {
		light->parms.prelightModel = NULL;
	}

	if (!justUpdate) {
		R_DeriveLightData( light );
		R_CreateLightRefs( light );
		R_CreateLightDefFogPortals( light );
	}
}

/*
====================
FreeLightDef

Frees all references and lit surfaces from the light, and
NULL's out it's entry in the world list
====================
*/
void idRenderWorldLocal::FreeLightDef( qhandle_t lightHandle ) {
	idRenderLightLocal	*light;

	if ( lightHandle < 0 || lightHandle >= lightDefs.Num() ) {
		common->Printf( "idRenderWorld::FreeLightDef: invalid handle %i [0, %i]\n", lightHandle, lightDefs.Num() );
		return;
	}

	light = lightDefs[lightHandle];
	if ( !light ) {
		common->Printf( "idRenderWorld::FreeLightDef: handle %i is NULL\n", lightHandle );
		return;
	}
	if ( QueueDefOp( PENDING_FREE_LIGHT, lightHandle ) != NULL ) {
		return;
	}

	// The handle can be reused by another light, which must not inherit
	// this light's adaptive shadow-map tier.
	R_ShadowMapAdaptiveForgetLight( this, lightHandle );

	if ( session->writeDemo && light->archived ) {
		WriteFreeLight( lightHandle );
		light->archived = false;
	}

	if ( light->referencedFrameNum == tr.frameCount || R_RenderThread_InFlight() ) {
		// The frame still draws this light, so its interactions live until the
		// frame ends. Take them out of the interaction table now: the handle can
		// be reused this frame, and a table built before the frame ends (the
		// first game frame's GenerateAllInteractions, after a load) walks
		// lightDefs and would never see them. Either way their table slots would
		// not be theirs when FreeDeferredLightDefs unlinks them.
		if ( interactionTable ) {
			for ( idInteraction *inter = light->firstInteraction; inter != NULL; inter = inter->lightNext ) {
				const int index = light->index * interactionTableWidth + inter->entityDef->index;
				if ( interactionTable[index] == inter ) {
					interactionTable[index] = NULL;
				}
			}
		}
		light->interactionTableDetached = true;
		deferredFreeLightDefs.Append( light );
		lightDefs[lightHandle] = NULL;
		return;
	}

	R_FreeLightDefDerivedData( light );
	delete light;
	lightDefs[lightHandle] = NULL;
}

/*
==================
GetRenderLight
==================
*/
const renderLight_t *idRenderWorldLocal::GetRenderLight( qhandle_t lightHandle ) const {
	idRenderLightLocal *def;

	if ( lightHandle < 0 || lightHandle >= lightDefs.Num() ) {
		common->Printf( "idRenderWorld::GetRenderLight: handle %i > %i\n", lightHandle, lightDefs.Num() );
		return NULL;
	}

	def = lightDefs[lightHandle];
	if ( !def ) {
		common->Printf( "idRenderWorld::GetRenderLight: handle %i is NULL\n", lightHandle );
		return NULL;
	}

	if ( const pendingDefOp_t *op = FindPendingDefOp( lightHandle, true ) ) {
		if ( op->type == PENDING_FREE_LIGHT ) {
			common->Printf( "idRenderWorld::GetRenderLight: handle %i is NULL\n", lightHandle );
			return NULL;
		}
		return &op->light;
	}
	return &def->parms;
}

/*
================
idRenderWorldLocal::ProjectDecalOntoWorld
================
*/
void idRenderWorldLocal::ProjectDecalOntoWorld( const idFixedWinding &winding, const idVec3 &projectionOrigin, const bool parallel, const float fadeDepth, const idMaterial *material, const int startTime ) {
	// decal draw surfaces of the frame in flight index the decal arrays
	if ( pendingDefOp_t *op = QueueDefOp( PENDING_DECAL_ONTO_WORLD, -1 ) ) {
		op->winding = new idFixedWinding( winding );
		op->projectionOrigin = projectionOrigin;
		op->parallel = parallel;
		op->fadeDepth = fadeDepth;
		op->material = material;
		op->startTime = startTime;
		return;
	}
	int i, areas[10], numAreas;
	const areaReference_t *ref;
	const portalArea_t *area;
	const idRenderModel *model;
	idRenderEntityLocal *def;
	decalProjectionInfo_t info, localInfo;

	if ( !idRenderModelDecal::CreateProjectionInfo( info, winding, projectionOrigin, parallel, fadeDepth, material, startTime ) ) {
		return;
	}

	// get the world areas touched by the projection volume
	numAreas = BoundsInAreas( info.projectionBounds, areas, 10 );

	// check all areas for models
	for ( i = 0; i < numAreas; i++ ) {

		area = &portalAreas[ areas[i] ];

		// check all models in this area
		for ( ref = area->entityRefs.areaNext; ref != &area->entityRefs; ref = ref->areaNext ) {
			def = ref->entity;

			// completely ignore any dynamic or callback models
			model = def->parms.hModel;
			if ( model == NULL || model->IsDynamicModel() != DM_STATIC || def->parms.callback ) {
				continue;
			}

			if ( def->parms.customShader != NULL && !def->parms.customShader->AllowOverlays() ) {
				continue;
			}

			idBounds bounds;
			bounds.FromTransformedBounds( model->Bounds( &def->parms ), def->parms.origin, def->parms.axis );

			// if the model bounds do not overlap with the projection bounds
			if ( !info.projectionBounds.IntersectsBounds( bounds ) ) {
				continue;
			}

			// transform the bounding planes, fade planes and texture axis into local space
			idRenderModelDecal::GlobalProjectionInfoToLocal( localInfo, info, def->parms.origin, def->parms.axis );
			localInfo.force = ( def->parms.customShader != NULL );

			if ( !def->decals ) {
				def->decals = idRenderModelDecal::Alloc();
			}
			def->decals->CreateDecal( model, localInfo );
		}
	}
}

/*
====================
idRenderWorldLocal::ProjectDecal
====================
*/
void idRenderWorldLocal::ProjectDecal( qhandle_t entityHandle, const idFixedWinding &winding, const idVec3 &projectionOrigin, const bool parallel, const float fadeDepth, const idMaterial *material, const int startTime ) {
	decalProjectionInfo_t info, localInfo;

	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
		common->Error( "idRenderWorld::ProjectOverlay: index = %i", entityHandle );
		return;
	}

	idRenderEntityLocal	*def = entityDefs[ entityHandle ];
	if ( !def ) {
		return;
	}
	if ( pendingDefOp_t *op = QueueDefOp( PENDING_DECAL, entityHandle ) ) {
		op->winding = new idFixedWinding( winding );
		op->projectionOrigin = projectionOrigin;
		op->parallel = parallel;
		op->fadeDepth = fadeDepth;
		op->material = material;
		op->startTime = startTime;
		return;
	}

	const idRenderModel *model = def->parms.hModel;

	if ( model == NULL || model->IsDynamicModel() != DM_STATIC || def->parms.callback ) {
		return;
	}

	if ( !idRenderModelDecal::CreateProjectionInfo( info, winding, projectionOrigin, parallel, fadeDepth, material, startTime ) ) {
		return;
	}

	idBounds bounds;
	bounds.FromTransformedBounds( model->Bounds( &def->parms ), def->parms.origin, def->parms.axis );

	// if the model bounds do not overlap with the projection bounds
	if ( !info.projectionBounds.IntersectsBounds( bounds ) ) {
		return;
	}

	// transform the bounding planes, fade planes and texture axis into local space
	idRenderModelDecal::GlobalProjectionInfoToLocal( localInfo, info, def->parms.origin, def->parms.axis );
	localInfo.force = ( def->parms.customShader != NULL );

	if ( def->decals == NULL ) {
		def->decals = idRenderModelDecal::Alloc();
	}
	def->decals->CreateDecal( model, localInfo );
}

/*
====================
idRenderWorldLocal::ProjectOverlay
====================
*/
void idRenderWorldLocal::ProjectOverlay( qhandle_t entityHandle, const idPlane localTextureAxis[2], const idMaterial *material ) {

	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
		common->Error( "idRenderWorld::ProjectOverlay: index = %i", entityHandle );
		return;
	}

	idRenderEntityLocal	*def = entityDefs[ entityHandle ];
	if ( !def ) {
		return;
	}
	if ( pendingDefOp_t *op = QueueDefOp( PENDING_OVERLAY, entityHandle ) ) {
		op->localTextureAxis[0] = localTextureAxis[0];
		op->localTextureAxis[1] = localTextureAxis[1];
		op->material = material;
		return;
	}

	const renderEntity_t *refEnt = &def->parms;

	idRenderModel *model = refEnt->hModel;
	if ( model == NULL || model->IsDynamicModel() != DM_CACHED ) {	// FIXME: probably should be MD5 only
		return;
	}
	model = R_EntityDefDynamicModel( def, false );
	if ( model == NULL ) {
		return;
	}

	if ( def->overlay == NULL ) {
		def->overlay = idRenderModelOverlay::Alloc();
	}
	def->overlay->CreateOverlay( model, localTextureAxis, material );

	// the overlay surfaces are baked into the dynamic snapshot when it is
	// generated; clear it so the new overlay appears on the next rendered
	// frame even when the snapshot would otherwise be reused
	R_ClearEntityDefDynamicModel( def );
}

/*
====================
idRenderWorldLocal::RemoveDecals
====================
*/
void idRenderWorldLocal::RemoveDecals( qhandle_t entityHandle ) {
	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
		common->Error( "idRenderWorld::ProjectOverlay: index = %i", entityHandle );
		return;
	}

	idRenderEntityLocal	*def = entityDefs[ entityHandle ];
	if ( !def ) {
		return;
	}
	if ( QueueDefOp( PENDING_REMOVE_DECALS, entityHandle ) != NULL ) {
		return;
	}

	R_FreeEntityDefDecals( def );
	R_FreeEntityDefOverlay( def );
}

/*
====================
SetRenderView

Sets the current view so any calls to the render world will use the correct parms.
====================
*/
void idRenderWorldLocal::SetRenderView( const renderView_t *renderView ) {
	tr.primaryRenderView = *renderView;
}

/*
====================
R_ForcedAmbientLightMaterial

The light shader of the r_forceAmbient light: an ambient light (non-directional
bump mapping, no specular, no shadows) whose projection and falloff are flat, so
every surface it covers gets the same level. Generated here rather than taken
from a material file: lights/ambientLight in the stock lights.mtr projects
gfx/lights/squarelight1a, which would darken toward the light's edges. The
definition is the built-in default text idMaterial::SetDefaultText gives this
name, so it survives a decl purge or reloadDecls, and an implicit declaration
stays out of the network decl checksum. InitFromMap calls this during the
level load, so the parse is part of the load and not a non-precached decl.
====================
*/
const idMaterial *R_ForcedAmbientLightMaterial( void ) {
	const idMaterial *material = declManager->FindMaterial( "_forcedAmbientLight" );
	return ( material != NULL && material->IsAmbientLight() ) ? material : NULL;
}

/*
====================
idRenderWorldLocal::IsForcedAmbientLight
====================
*/
bool idRenderWorldLocal::IsForcedAmbientLight( const idRenderLightLocal *light ) const {
	return light != NULL && forcedAmbientLightHandle >= 0 && light->index == forcedAmbientLightHandle
		&& forcedAmbientLightHandle < lightDefs.Num() && lightDefs[ forcedAmbientLightHandle ] == light;
}

/*
====================
idRenderWorldLocal::YieldForcedAmbientLightHandle

A render demo recreates each light at its recorded handle when the light first
comes into view, and the r_forceAmbient light, which belongs to the viewer and
not to the recording, may hold that handle. The demo readers call this before
they write a recorded light: the forced light gives the handle up, so the
recorded light starts from a fresh def instead of inheriting the forced light's
(which would also drop its prelight shadows as a moved light), and the next
RenderScene adds the forced light again in another slot.
====================
*/
void idRenderWorldLocal::YieldForcedAmbientLightHandle( qhandle_t lightHandle ) {
	if ( forcedAmbientLightHandle < 0 || lightHandle != forcedAmbientLightHandle ) {
		return;
	}
	const idRenderLightLocal *light = lightHandle < lightDefs.Num() ? lightDefs[ lightHandle ] : NULL;
	if ( light != NULL && light->lightShader == R_ForcedAmbientLightMaterial() ) {
		FreeLightDef( lightHandle );
	}
	forcedAmbientLightHandle = -1;
	forcedAmbientLightLevel = 0.0f;
}

/*
====================
idRenderWorldLocal::UpdateForcedAmbientLight

r_forceAmbient, the Ambient Light setting, as retail describes it: "Force a
single ambient light throughout the level if > 0 (intensity 0..1)". While it is
above zero, a map's world holds one ambient light of that intensity covering the
whole map. It lights every surface through the ordinary interaction path of
whichever back end draws the view, so surfaces keep their own colour and detail;
the earlier full-screen lift toward white washed them out instead.

The light is a point light centred on the map with twice its extent as radius,
so the whole map sits well inside its flat projection. Its area is cleared every
frame: from the map's centre it could otherwise land in an area behind a closed
door and be culled for the whole view. Worlds without a map (GUI model windows)
are left alone.
====================
*/
void idRenderWorldLocal::UpdateForcedAmbientLight( void ) {
	const float level = idMath::ClampFloat( 0.0f, 1.0f, r_forceAmbient.GetFloat() );
	if ( level <= 0.0f && forcedAmbientLightHandle < 0 ) {
		forcedAmbientLightLevel = 0.0f;
		return;
	}
	idRenderLightLocal *existing = ( forcedAmbientLightHandle >= 0 && forcedAmbientLightHandle < lightDefs.Num() )
		? lightDefs[ forcedAmbientLightHandle ] : NULL;
	const idMaterial *material = R_ForcedAmbientLightMaterial();
	if ( existing != NULL && existing->lightShader != material ) {
		existing = NULL;	// the handle went with the defs of a previous map
	}
	if ( existing == NULL ) {
		forcedAmbientLightHandle = -1;
	}

	const bool wanted = level > 0.0f && material != NULL && mapName.Length() > 0
		&& numPortalAreas > 0 && localModels.Num() > 0;
	if ( !wanted ) {
		if ( existing != NULL ) {
			FreeLightDef( forcedAmbientLightHandle );
		}
		forcedAmbientLightHandle = -1;
		forcedAmbientLightLevel = 0.0f;
		return;
	}

	if ( existing != NULL ) {
		if ( level != forcedAmbientLightLevel ) {
			// only the colour changes, so the derived data and interactions stay
			renderLight_t parms = existing->parms;
			parms.shaderParms[ SHADERPARM_RED ] = level;
			parms.shaderParms[ SHADERPARM_GREEN ] = level;
			parms.shaderParms[ SHADERPARM_BLUE ] = level;
			UpdateLightDef( forcedAmbientLightHandle, &parms );
			forcedAmbientLightLevel = level;
		}
	} else {
		idBounds bounds;
		bounds.Clear();
		for ( int i = 0; i < localModels.Num(); i++ ) {
			if ( localModels[ i ] != NULL ) {
				bounds.AddBounds( localModels[ i ]->Bounds() );
			}
		}
		if ( bounds.IsCleared() ) {
			return;
		}
		const idVec3 halfSize = ( bounds[ 1 ] - bounds[ 0 ] ) * 0.5f;

		renderLight_t parms;
		memset( &parms, 0, sizeof( parms ) );
		parms.axis.Identity();
		parms.origin = bounds.GetCenter();
		parms.pointLight = true;
		for ( int i = 0; i < 3; i++ ) {
			parms.lightRadius[ i ] = Max( halfSize[ i ], 64.0f ) * 2.0f + 64.0f;
		}
		parms.shader = material;
		parms.noShadows = true;
		parms.noSpecular = true;
		parms.detailLevel = DEFAULT_LIGHT_DETAIL_LEVEL;
		parms.shaderParms[ SHADERPARM_RED ] = level;
		parms.shaderParms[ SHADERPARM_GREEN ] = level;
		parms.shaderParms[ SHADERPARM_BLUE ] = level;
		parms.shaderParms[ SHADERPARM_ALPHA ] = 1.0f;
		if ( session->readDemo != NULL && lightDefs.Num() <= LUDICROUS_INDEX ) {
			// A render demo writes its lights at their recorded handles as they
			// come into view, so the lowest free slot is soon claimed back
			// (YieldForcedAmbientLightHandle); one past every handle seen so far
			// is the least likely to be. UpdateLightDef grows the list and the
			// interaction table to it.
			forcedAmbientLightHandle = lightDefs.Num();
			UpdateLightDef( forcedAmbientLightHandle, &parms );
		} else {
			forcedAmbientLightHandle = AddLightDef( &parms );
		}
		forcedAmbientLightLevel = level;
	}

	if ( forcedAmbientLightHandle >= 0 && forcedAmbientLightHandle < lightDefs.Num()
			&& lightDefs[ forcedAmbientLightHandle ] != NULL ) {
		lightDefs[ forcedAmbientLightHandle ]->areaNum = -1;
	}
}

/*
====================
RenderScene

Draw a 3D view into a part of the window, then return
to 2D drawing.

Rendering a scene may require multiple views to be rendered
to handle mirrors,
====================
*/
void idRenderWorldLocal::RenderScene( const renderView_t *renderView, int renderFlags ) {
	R_RenderThread_SyncFrontEnd( "render scene" );
#ifndef	ID_DEDICATED
	renderView_t	copy;

	if ( !glConfig.isInitialized || renderView == NULL ) {
		return;
	}

	copy = *renderView;

	// skip front end rendering work, which will result
	// in only gui drawing
	if ( r_skipFrontEnd.GetBool() ) {
		return;
	}

	if ( renderView->fov_x <= 0.0f || renderView->fov_y <= 0.0f ) {
		common->Error( "idRenderWorld::RenderScene: bad FOVs: %f, %f", renderView->fov_x, renderView->fov_y );
	}

	// A FOV of 180 or more, or one that is not finite (FLOAT_IS_NAN is true for
	// both NaN and infinity), has no projection. Retail drew such a view
	// distorted rather than ending the session (g_fov and camera fovs reach here
	// unclamped), so draw it at a usable FOV instead.
	if ( FLOAT_IS_NAN( copy.fov_x ) || FLOAT_IS_NAN( copy.fov_y ) || copy.fov_x >= 180.0f || copy.fov_y >= 180.0f ) {
		static bool warnedFov = false;
		if ( !warnedFov ) {
			warnedFov = true;
			common->Warning( "idRenderWorld::RenderScene: bad FOVs: %f, %f; drawn at a usable FOV", copy.fov_x, copy.fov_y );
		}
		copy.fov_x = FLOAT_IS_NAN( copy.fov_x ) ? 90.0f : Min( copy.fov_x, 179.0f );
		copy.fov_y = FLOAT_IS_NAN( copy.fov_y ) ? 90.0f : Min( copy.fov_y, 179.0f );
		renderView = &copy;
	}

	// A model window (renderDef) in a GUI that is shown on a world surface
	// asks for its scene from inside R_RenderGuiSurf, in the middle of the
	// view that shows the GUI. Going on would flush the GUI's quads drawn so
	// far as a full-screen 2D view, render the model's world into a rectangle
	// of the screen under the view being built, and replace tr.primaryWorld
	// and tr.primaryView, which the back ends read to find the main scene:
	// the game's view lost its lighting or its post chain, differently from
	// launch to launch and between the renderers. A model window can only
	// draw where 2D is drawn outside a view (a full-screen GUI); here it is
	// left out and the rest of the GUI draws on its surface.
	if ( tr.guiRecursionLevel > 0 && ( renderFlags & RF_INDEPENDENT_VIEW ) == 0 ) {
		static bool warned = false;
		if ( !warned ) {
			warned = true;
			common->Warning( "a GUI on a world surface holds a model window (renderDef): it is not drawn there" );
		}
		return;
	}

	// close any gui drawing
	tr.guiModel->EmitFullScreen();
	tr.guiModel->Clear();

	UpdateForcedAmbientLight();

	int startTime = Sys_Milliseconds();
	const bool independent = (renderFlags & RF_INDEPENDENT_VIEW) != 0;
	if ( !independent && tr.lastRenderTimeMsec > 0 ) {
		const int elapsedMsec = startTime - tr.lastRenderTimeMsec;
		tr.deltaTime = ( elapsedMsec > 0 ? elapsedMsec : 0 ) * 0.001f;
	} else if ( !independent ) {
		tr.deltaTime = 0.0f;
	}
	if (!independent) tr.lastRenderTimeMsec = startTime;

	// setup view parms for the initial view
	//
	viewDef_t		*parms = (viewDef_t *)R_ClearedFrameAlloc( sizeof( *parms ) );
	parms->renderView = *renderView;
	parms->renderFlags = renderFlags;
	R_DepthOfField_LatchRequest( parms );
	parms->underwaterAmount = tr.underwaterAmount;
	parms->underwaterTint = tr.underwaterTint;
	parms->underwaterFogDistance = tr.underwaterFogDistance;

	// an off-axis eye frustum must enclose its axis with finite, ordered
	// tangents; anything else renders through the symmetric fov_x/fov_y
	if ( parms->renderView.asymmetricFov && !R_ViewFovTangentsValid( parms->renderView ) ) {
		parms->renderView.asymmetricFov = false;
	}

	if ( tr.takingScreenshot ) {
		parms->renderView.forceUpdate = true;
	}

	// r_screenFraction below native on ES, or the legacy mode 0 crop anywhere:
	// render the world into a smaller rect before any 2D is drawn, so the HUD and
	// menus keep their own resolution. On ES the back end blits it back out to the
	// view's native extents. Everything derived from the viewport below -- this
	// view's scissor, and the viewports of any mirror or portal subviews
	// R_RenderView spawns from it -- picks the smaller space up from the crop
	// automatically.
	const bool sceneResolutionScaled = !independent && tr.PushSceneResolutionScale( parms->renderView );
	parms->sceneResolutionScaled = sceneResolutionScaled;

	// set up viewport, adjusted for resolution and OpenGL style 0 at the bottom
	tr.RenderViewToViewport( &parms->renderView, &parms->viewport );

	// the scissor bounds may be shrunk in subviews even if
	// the viewport stays the same
	// this scissor range is local inside the viewport
	parms->scissor.x1 = 0;
	parms->scissor.y1 = 0;
	parms->scissor.x2 = parms->viewport.x2 - parms->viewport.x1;
	parms->scissor.y2 = parms->viewport.y2 - parms->viewport.y1;


	parms->isSubview = false;
	parms->initialViewAreaOrigin = renderView->vieworg;
	parms->floatTime = parms->renderView.time * 0.001f;
	parms->renderWorld = this;

	// use this time for any subsequent 2D rendering, so damage blobs/etc 
	// can use level time
	if (!independent) tr.SetFrameShaderTime( parms->renderView.time );

	// see if the view needs to reverse the culling sense in mirrors
	// or environment cube sides
	idVec3	cross;
	cross = parms->renderView.viewaxis[1].Cross( parms->renderView.viewaxis[2] );
	if ( cross * parms->renderView.viewaxis[0] > 0 ) {
		parms->isMirror = false;
	} else {
		parms->isMirror = true;
	}

	if ( r_lockSurfaces.GetBool() ) {
		R_LockSurfaceScene( parms );
		if ( sceneResolutionScaled ) {
			tr.PopSceneResolutionScale();
		}
		return;
	}

	// save this world for use by some console commands
	if (!independent) {
		tr.primaryWorld = this;
		tr.primaryRenderView = *renderView;
		tr.primaryView = parms;
	}

	// rendering this view may cause other views to be rendered
	// for mirrors / portals / shadows / environment maps
	// this will also cause any necessary entities and lights to be
	// updated to the demo file
	R_RenderView( parms );

	// popped before any 2D is emitted, so the HUD is laid out against the full
	// display and not against the crop the scene rendered into
	if ( sceneResolutionScaled ) {
		tr.PopSceneResolutionScale();
	}

	// now write delete commands for any modified-but-not-visible entities, and
	// add the renderView command to the demo. A demo recorded in VR plays the
	// left eye, as the desktop mirror shows it: playback renders a frame's last
	// view, which would otherwise be the right eye's
	if ( session->writeDemo && !independent && R_VR_FrontEndEye() != 1 ) {
		WriteRenderView( renderView );
	}

#if 0
	for ( int i = 0 ; i < entityDefs.Num() ; i++ ) {
		idRenderEntityLocal	*def = entityDefs[i];
		if ( !def ) {
			continue;
		}
		if ( def->parms.callback ) {
			continue;
		}
		if ( def->parms.hModel->IsDynamicModel() == DM_CONTINUOUS ) {
		}
	}
#endif

	int endTime = Sys_Milliseconds();

	tr.pc.frontEndMsec += endTime - startTime;

	// prepare for any 2D drawing after this
	tr.guiModel->Clear();
#endif
}

/*
===================
NumAreas
===================
*/
int idRenderWorldLocal::NumAreas( void ) const {
	return numPortalAreas;
}

/*
===================
NumPortalsInArea
===================
*/
int idRenderWorldLocal::NumPortalsInArea( int areaNum ) {
	portalArea_t	*area;
	int				count;
	portal_t		*portal;

	if ( areaNum >= numPortalAreas || areaNum < 0 ) {
		common->Error( "idRenderWorld::NumPortalsInArea: bad areanum %i", areaNum );
	}
	area = &portalAreas[areaNum];

	count = 0;
	for ( portal = area->portals ; portal ; portal = portal->next ) {
		count++;
	}
	return count;
}

/*
===================
GetPortal
===================
*/
exitPortal_t idRenderWorldLocal::GetPortal( int areaNum, int portalNum ) {
	portalArea_t	*area;
	int				count;
	portal_t		*portal;
	exitPortal_t	ret;

	if ( areaNum < 0 || areaNum >= numPortalAreas ) {
		common->Error( "idRenderWorld::GetPortal: areaNum out of range" );
	}
	area = &portalAreas[areaNum];

	count = 0;
	for ( portal = area->portals ; portal ; portal = portal->next ) {
		if ( count == portalNum ) {
			ret.areas[0] = areaNum;
			ret.areas[1] = portal->intoArea;
			ret.w = portal->w;
			ret.blockingBits = portal->doublePortal->blockingBits;
			ret.portalHandle = portal->doublePortal - doublePortals + 1;
			return ret;
		}
		count++;
	}

	common->Error( "idRenderWorld::GetPortal: portalNum > numPortals" );

	memset( &ret, 0, sizeof( ret ) );
	return ret;
}

/*
===============
PointInAreaNum

Will return -1 if the point is not in an area, otherwise
it will return 0 <= value < tr.world->numPortalAreas
===============
*/
int idRenderWorldLocal::PointInArea( const idVec3 &point ) const {
	areaNode_t	*node;
	int			nodeNum;
	float		d;
	
	node = areaNodes;
	if ( !node ) {
		return -1;
	}
	while( 1 ) {
		d = point * node->plane.Normal() + node->plane[3];
		if (d > 0) {
			nodeNum = node->children[0];
		} else {
			nodeNum = node->children[1];
		}
		if ( nodeNum == 0 ) {
			return -1;		// in solid
		}
		if ( nodeNum < 0 ) {
			nodeNum = -1 - nodeNum;
			if ( nodeNum >= numPortalAreas ) {
				common->Error( "idRenderWorld::PointInArea: area out of range" );
			}
			return nodeNum;
		}
		node = areaNodes + nodeNum;
	}
	
	return -1;
}

/*
===================
BoundsInAreas_r
===================
*/
void idRenderWorldLocal::BoundsInAreas_r( int nodeNum, const idBounds &bounds, int *areas, int *numAreas, int maxAreas ) const {
	int side, i;
	areaNode_t *node;

	do {
		if ( nodeNum < 0 ) {
			nodeNum = -1 - nodeNum;

			for ( i = 0; i < (*numAreas); i++ ) {
				if ( areas[i] == nodeNum ) {
					break;
				}
			}
			if ( i >= (*numAreas) && (*numAreas) < maxAreas ) {
				areas[(*numAreas)++] = nodeNum;
			}
			return;
		}

		node = areaNodes + nodeNum;

		side = bounds.PlaneSide( node->plane );
		if ( side == PLANESIDE_FRONT ) {
			nodeNum = node->children[0];
		}
		else if ( side == PLANESIDE_BACK ) {
			nodeNum = node->children[1];
		}
		else {
			if ( node->children[1] != 0 ) {
				BoundsInAreas_r( node->children[1], bounds, areas, numAreas, maxAreas );
				if ( (*numAreas) >= maxAreas ) {
					return;
				}
			}
			nodeNum = node->children[0];
		}
	} while( nodeNum != 0 );

	return;
}

/*
===================
BoundsInAreas

  fills the *areas array with the number of the areas the bounds are in
  returns the total number of areas the bounds are in
===================
*/
int idRenderWorldLocal::BoundsInAreas( const idBounds &bounds, int *areas, int maxAreas ) const {
	int numAreas = 0;

	assert( areas );
	assert( bounds[0][0] <= bounds[1][0] && bounds[0][1] <= bounds[1][1] && bounds[0][2] <= bounds[1][2] );
	assert( bounds[1][0] - bounds[0][0] < 1e4f && bounds[1][1] - bounds[0][1] < 1e4f && bounds[1][2] - bounds[0][2] < 1e4f );

	if ( !areaNodes ) {
		return numAreas;
	}
	BoundsInAreas_r( 0, bounds, areas, &numAreas, maxAreas );
	return numAreas;
}

/*
================
GuiTrace

checks a ray trace against any gui surfaces in an entity, returning the
fraction location of the trace on the gui surface, or -1,-1 if no hit.
this doesn't do any occlusion testing, simply ignoring non-gui surfaces.
start / end are in global world coordinates.
================
*/
static idRenderModel *R_GuiTraceModelForEntity( idRenderEntityLocal *def ) {
	idRenderModel *model = def->parms.hModel;
	if ( model == NULL ) {
		return NULL;
	}

	if ( model->IsDynamicModel() == DM_STATIC ) {
		return def->parms.callback != NULL ? NULL : model;
	}

	return R_EntityDefDynamicModel( def );
}

guiPoint_t	idRenderWorldLocal::GuiTrace( qhandle_t entityHandle, const idVec3 start, const idVec3 end ) const {
	if ( FindPendingDefOp( entityHandle, false ) != NULL ) {
		R_RenderThread_SyncFrontEnd( "trace" );
	}
	localTrace_t	local;
	localTrace_t	bestLocal;
	idVec3			localStart, localEnd;
	idVec3			bestOrigin, bestAxis[3];
	int				j;
	idRenderModel	*model;
	srfTriangles_t	*tri;
	const idMaterial *shader;
	const idMaterial *bestShader;
	float			bestAxisLen[2];
	guiPoint_t	pt;

	pt.x = pt.y = -1;
	pt.guiId = 0;
	pt.fraction = 1.0f;

	if ( ( entityHandle < 0 ) || ( entityHandle >= entityDefs.Num() ) ) {
		common->Printf( "idRenderWorld::GuiTrace: invalid handle %i\n", entityHandle );
		return pt;
	}

	idRenderEntityLocal *def = entityDefs[entityHandle];	
	if ( !def ) {
		common->Printf( "idRenderWorld::GuiTrace: handle %i is NULL\n", entityHandle );
		return pt;
	}

	model = R_GuiTraceModelForEntity( def );
	if ( model == NULL ) {
		return pt;
	}

	// transform the points into local space
	R_GlobalPointToLocal( def->modelMatrix, start, localStart );
	R_GlobalPointToLocal( def->modelMatrix, end, localEnd );


	float best = 1.0f;
	bestShader = NULL;

	const int surfaceCount = model->NumSurfaces();
	for ( j = 0 ; j < surfaceCount ; j++ ) {
		const modelSurface_t *surf = model->Surface( j );

		tri = surf->geometry;
		if ( !tri ) {
			continue;
		}

		shader = R_RemapShaderBySkin( surf->shader, def->parms.customSkin, def->parms.customShader );
		if ( !shader ) {
			continue;
		}
		// only trace against gui surfaces
		if (!shader->HasGui()) {
			continue;
		}

		local = R_LocalTrace( localStart, localEnd, 0.0f, tri );
		if ( local.fraction < best ) {
			idVec3				origin, axis[3];
			float				axisLen[2];

			R_SurfaceToTextureAxis( tri, origin, axis );

			axisLen[0] = axis[0].Length();
			axisLen[1] = axis[1].Length();
			if ( axisLen[0] <= 0.0f || axisLen[1] <= 0.0f ) {
				continue;
			}

			best = local.fraction;
			bestLocal = local;
			bestShader = shader;
			bestOrigin = origin;
			bestAxis[0] = axis[0];
			bestAxis[1] = axis[1];
			bestAxisLen[0] = axisLen[0];
			bestAxisLen[1] = axisLen[1];
		}
	}

	if ( bestShader != NULL ) {
		const idVec3 cursor = bestLocal.point - bestOrigin;

		pt.x = ( cursor * bestAxis[0] ) / ( bestAxisLen[0] * bestAxisLen[0] );
		pt.y = ( cursor * bestAxis[1] ) / ( bestAxisLen[1] * bestAxisLen[1] );
		pt.guiId = bestShader->GetEntityGui();
		pt.fraction = bestLocal.fraction;
	}

	return pt;
}

/*
================
R_GuiTraceProbe_f

Diagnostic command: replicates the game-side in-world GUI focus chain (entity
gui pointer, IsInteractive, GuiTrace gate, and an actual trace through the
center of every gui surface) against the primary render world so in-world GUI
interactivity can be validated from a scripted map load. The optional 'click'
argument additionally drives the same park/move/click event sequence
idPlayer::UpdateFocus and Weapon_GUI send and reports what each interactive
gui returns; note that clicking executes the gui's onAction side effects.
================
*/
void R_GuiTraceProbe_f( const idCmdArgs &args ) {
	idRenderWorldLocal *world = tr.primaryWorld;
	if ( world == NULL ) {
		common->Printf( "guiTraceProbe: no primary render world\n" );
		return;
	}

	int guiEntities = 0;
	int guiSurfaces = 0;
	int hits = 0;

	const int entityCount = world->entityDefs.Num();
	for ( int i = 0; i < entityCount; i++ ) {
		idRenderEntityLocal *def = world->entityDefs[i];
		if ( def == NULL ) {
			continue;
		}
		const idRenderModel *sourceModel = def->parms.hModel;
		idRenderModel *model = R_GuiTraceModelForEntity( def );
		if ( model == NULL ) {
			continue;
		}

		bool reported = false;
		const int surfaceCount = model->NumSurfaces();
		for ( int j = 0; j < surfaceCount; j++ ) {
			const modelSurface_t *surf = model->Surface( j );
			if ( surf == NULL || surf->geometry == NULL ) {
				continue;
			}
			const idMaterial *shader = R_RemapShaderBySkin( surf->shader, def->parms.customSkin, def->parms.customShader );
			if ( shader == NULL || !shader->HasGui() ) {
				continue;
			}

			const srfTriangles_t *tri = surf->geometry;

			if ( !reported ) {
				reported = true;
				guiEntities++;
				int guiNum = shader->GetEntityGui() - 1;
				idUserInterface *gui = ( guiNum >= 0 && guiNum < MAX_RENDERENTITY_GUI ) ? def->parms.gui[guiNum] : NULL;
				common->Printf( "guiTraceProbe: handle %d model '%s' traceModel '%s' dynamic=%d callback=%d gui='%s' interactive=%d\n",
					i, sourceModel != NULL ? sourceModel->Name() : "NULL", model->Name(),
					sourceModel != NULL ? (int)sourceModel->IsDynamicModel() : -1, def->parms.callback != NULL,
					gui != NULL ? gui->Name() : "NULL",
					gui != NULL ? (int)gui->IsInteractive() : -1 );
			}

			if ( tri->verts == NULL || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
				common->Printf( "guiTraceProbe:   surf %d shader '%s': NO CPU VERTS (verts=%p numVerts=%d numIndexes=%d)\n",
					j, shader->GetName(), tri->verts, tri->numVerts, tri->numIndexes );
				continue;
			}
			guiSurfaces++;

			// trace through the centroid of the first triangle along its normal
			const idVec3 a = tri->verts[ tri->indexes[0] ].xyz;
			const idVec3 b = tri->verts[ tri->indexes[1] ].xyz;
			const idVec3 c = tri->verts[ tri->indexes[2] ].xyz;
			const idVec3 center = ( a + b + c ) * ( 1.0f / 3.0f );
			idPlane plane;
			plane.FromPoints( a, b, c );
			const idVec3 localStart = center + plane.Normal() * 8.0f;
			const idVec3 localEnd = center - plane.Normal() * 8.0f;

			idVec3 start, end;
			R_LocalPointToGlobal( def->modelMatrix, localStart, start );
			R_LocalPointToGlobal( def->modelMatrix, localEnd, end );

			const guiPoint_t pt = world->GuiTrace( i, start, end );
			if ( pt.x != -1.0f ) {
				hits++;
			}
			common->Printf( "guiTraceProbe:   surf %d shader '%s' entityGui=%d -> pt=(%.3f %.3f) guiId=%d fraction=%.3f\n",
				j, shader->GetName(), shader->GetEntityGui(), pt.x, pt.y, pt.guiId, pt.fraction );

			// optional 'click' mode: drive the same event sequence the game's
			// focus/click path sends and report what the gui returns
			if ( pt.x != -1.0f && idStr::Icmp( args.Argv( 1 ), "click" ) == 0 ) {
				int guiNum = shader->GetEntityGui() - 1;
				idUserInterface *clickGui = ( guiNum >= 0 && guiNum < MAX_RENDERENTITY_GUI ) ? def->parms.gui[guiNum] : NULL;
				if ( clickGui != NULL && clickGui->IsInteractive() ) {
					const int now = Sys_Milliseconds();
					sysEvent_t ev = sys->GenerateMouseMoveEvent( -2000, -2000 );
					const char *moveCmd1 = clickGui->HandleEvent( &ev, now );
					ev = sys->GenerateMouseMoveEvent( pt.x * 640.0f, pt.y * 480.0f );
					const char *moveCmd2 = clickGui->HandleEvent( &ev, now );
					ev = sys->GenerateMouseButtonEvent( 1, true );
					idStr downCmd = clickGui->HandleEvent( &ev, now );
					ev = sys->GenerateMouseButtonEvent( 1, false );
					idStr upCmd = clickGui->HandleEvent( &ev, now );
					common->Printf( "guiTraceProbe:   CLICK cursor=(%.1f %.1f) move1='%s' move2='%s' down='%s' up='%s' interactiveAfter=%d\n",
						clickGui->CursorX(), clickGui->CursorY(),
						moveCmd1 ? moveCmd1 : "", moveCmd2 ? moveCmd2 : "",
						downCmd.c_str(), upCmd.c_str(), (int)clickGui->IsInteractive() );
				}
			}
		}
	}

	common->Printf( "guiTraceProbe: %d gui entities, %d traceable gui surfaces, %d trace hits\n",
		guiEntities, guiSurfaces, hits );
}

/*
===================
idRenderWorldLocal::ModelTrace
===================
*/
static const rvDeclMatType *R_GetMaterialTypeForTrace( const idMaterial *shader, const srfTriangles_t *tri, const localTrace_t &localTrace ) {
	if ( shader == NULL ) {
		return NULL;
	}

	if ( shader->GetMaterialTypeArray() == NULL || tri == NULL || tri->verts == NULL ) {
		return shader->GetMaterialType();
	}

	const idVec3 points[3] = {
		tri->verts[ localTrace.indexes[0] ].xyz,
		tri->verts[ localTrace.indexes[1] ].xyz,
		tri->verts[ localTrace.indexes[2] ].xyz
	};
	const idVec2 texCoords[3] = {
		tri->verts[ localTrace.indexes[0] ].st,
		tri->verts[ localTrace.indexes[1] ].st,
		tri->verts[ localTrace.indexes[2] ].st
	};
	const float area = idMath::BarycentricTriangleArea( localTrace.normal, points[0], points[1], points[2] );
	if ( area == 0.0f ) {
		return shader->GetMaterialType();
	}

	idVec2 collisionTexCoord;
	idMath::BarycentricEvaluate( collisionTexCoord, localTrace.point, localTrace.normal, area, points, texCoords );
	return shader->GetMaterialType( collisionTexCoord );
}

bool idRenderWorldLocal::ModelTrace( modelTrace_t &trace, qhandle_t entityHandle, const idVec3 &start, const idVec3 &end, const float radius ) const {
	if ( FindPendingDefOp( entityHandle, false ) != NULL ) {
		// trace what the game last wrote: apply the queued update first
		R_RenderThread_SyncFrontEnd( "trace" );
	}
	int i;
	bool collisionSurface;
	const modelSurface_t *surf;
	localTrace_t localTrace;
	idRenderModel *model;
	float modelMatrix[16];
	idVec3 localStart, localEnd;
	const idMaterial *shader;

	trace.fraction = 1.0f;

// jmarshall
	trace.materialType = NULL;
// jmarshall end

	if ( entityHandle < 0 || entityHandle >= entityDefs.Num() ) {
//		common->Error( "idRenderWorld::ModelTrace: index = %i", entityHandle );
		return false;
	}

	idRenderEntityLocal	*def = entityDefs[entityHandle];
	if ( !def ) {
		return false;
	}

	renderEntity_t *refEnt = &def->parms;

	// MD5/MD5R render snapshots omit collision-only meshes. Those meshes
	// carry the retail per-pixel flesh/armour maps, so hitscan must request
	// their posed collision snapshot. The helper falls back to visible
	// geometry for models without an explicit collision surface.
	model = R_EntityDefDynamicModel( def, true );
	if ( !model ) {
		return false;
	}

	// transform the points into local space
	R_AxisToModelMatrix( refEnt->axis, refEnt->origin, modelMatrix );
	R_GlobalPointToLocal( modelMatrix, start, localStart );
	R_GlobalPointToLocal( modelMatrix, end, localEnd );

	// if we have explicit collision surfaces, only collide against them
	// (FIXME, should probably have a parm to control this)
	collisionSurface = false;
	const int baseSurfaceCount = model->NumBaseSurfaces();
	for ( i = 0; i < baseSurfaceCount; i++ ) {
		surf = model->Surface( i );

		shader = R_RemapShaderBySkin( surf->shader, def->parms.customSkin, def->parms.customShader );

		// R_RemapShaderBySkin returns NULL for a deform surface under a
		// customShader (and for a NULL surface shader); such a surface is never
		// a collision surface, so skip it as the second loop already does.
		if ( !shader ) {
			continue;
		}
		if ( shader->GetSurfaceFlags() & SURF_COLLISION ) {
			collisionSurface = true;
			break;
		}
	}

	// only use baseSurfaces, not any overlays
	for ( i = 0; i < baseSurfaceCount; i++ ) {
		surf = model->Surface( i );

		shader = R_RemapShaderBySkin( surf->shader, def->parms.customSkin, def->parms.customShader );

		if ( !surf->geometry || !shader ) {
			continue;
		}

		if ( collisionSurface ) {
			// only trace vs collision surfaces
			if ( !( shader->GetSurfaceFlags() & SURF_COLLISION ) ) {
				continue;
			}
		} else {
			// skip if not drawn or translucent
			if ( !shader->IsDrawn() || ( shader->Coverage() != MC_OPAQUE && shader->Coverage() != MC_PERFORATED ) ) {
				continue;
			}
		}

		localTrace = R_LocalTrace( localStart, localEnd, radius, surf->geometry );

		if ( localTrace.fraction < trace.fraction ) {
			trace.fraction = localTrace.fraction;
			R_LocalPointToGlobal( modelMatrix, localTrace.point, trace.point );
			trace.normal = localTrace.normal * refEnt->axis;
			trace.material = shader;
			trace.entity = &def->parms;
// jmarshall
			trace.materialType = R_GetMaterialTypeForTrace( trace.material, surf->geometry, localTrace );
// jmarshall end
			trace.jointNumber = refEnt->hModel->NearestJoint( surf->id, localTrace.indexes[0], localTrace.indexes[1], localTrace.indexes[2] );
		}
	}

	return ( trace.fraction < 1.0f );
}

/*
===================
idRenderWorldLocal::Trace
===================
*/
// FIXME: _D3XP added those.
const char* playerModelExcludeList[] = {
	"models/md5/characters/player/d3xp_spplayer.md5mesh",
	"models/md5/characters/player/head/d3xp_head.md5mesh",
	"models/md5/weapons/pistol_world/worldpistol.md5mesh",
	NULL
};

const char* playerMaterialExcludeList[] = {
	"muzzlesmokepuff",
	NULL
};

bool idRenderWorldLocal::Trace( modelTrace_t &trace, const idVec3 &start, const idVec3 &end, const float radius, bool skipDynamic, bool skipPlayer /*_D3XP*/ ) const {
	if ( pendingDefOps.Num() > 0 ) {
		R_RenderThread_SyncFrontEnd( "trace" );
	}
	areaReference_t * ref;
	idRenderEntityLocal *def;
	portalArea_t * area;
	idRenderModel * model;
	srfTriangles_t * tri;
	localTrace_t localTrace;
	int areas[128], numAreas, i, j, numSurfaces;
	idBounds traceBounds, bounds;
	float modelMatrix[16];
	idVec3 localStart, localEnd;
	const idMaterial *shader;

	trace.fraction = 1.0f;
	trace.point = end;
	trace.materialType = NULL;

	// bounds for the whole trace
	traceBounds.Clear();
	traceBounds.AddPoint( start );
	traceBounds.AddPoint( end );

	// get the world areas the trace is in
	numAreas = BoundsInAreas( traceBounds, areas, 128 );

	numSurfaces = 0;

	// check all areas for models
	for ( i = 0; i < numAreas; i++ ) {

		area = &portalAreas[ areas[i] ];

		// check all models in this area
		for ( ref = area->entityRefs.areaNext; ref != &area->entityRefs; ref = ref->areaNext ) {
			def = ref->entity;

			model = def->parms.hModel;
			if ( !model ) {
				continue;
			}

			if ( model->IsDynamicModel() != DM_STATIC ) {
				if ( skipDynamic ) {
					continue;
				}

#if 1	/* _D3XP addition. could use a cleaner approach */
				if ( skipPlayer ) {
					const char *name = model->Name();
					int k;

					for ( k = 0; playerModelExcludeList[k]; k++ ) {
						if ( idStr::Cmp( name, playerModelExcludeList[k] ) == 0 ) {
							break;
						}
					}

					if ( playerModelExcludeList[k] ) {
						continue;
					}
				}
#endif

				model = R_EntityDefDynamicModel( def );
				if ( !model ) {
					continue;	// can happen with particle systems, which don't instantiate without a valid view
				}
			}

			bounds.FromTransformedBounds( model->Bounds( &def->parms ), def->parms.origin, def->parms.axis );

			// if the model bounds do not overlap with the trace bounds
			if ( !traceBounds.IntersectsBounds( bounds ) || !bounds.LineIntersection( start, trace.point ) ) {
				continue;
			}

			// The model matrix and the local-space trace endpoints depend only on
			// this entity's (post-callback) origin/axis, so build them once per
			// model rather than once per surface.
			R_AxisToModelMatrix( def->parms.axis, def->parms.origin, modelMatrix );
			R_GlobalPointToLocal( modelMatrix, start, localStart );
			R_GlobalPointToLocal( modelMatrix, end, localEnd );

			// check all model surfaces
			const int surfaceCount = model->NumSurfaces();
			for ( j = 0; j < surfaceCount; j++ ) {
				const modelSurface_t *surf = model->Surface( j );

				shader = R_RemapShaderBySkin( surf->shader, def->parms.customSkin, def->parms.customShader );

				// if no geometry or no shader
				if ( !surf->geometry || !shader ) {
					continue;
				}

#if 1 /* _D3XP addition. could use a cleaner approach */
				if ( skipPlayer ) {
					const char *name = shader->GetName();
					int k;

					for ( k = 0; playerMaterialExcludeList[k]; k++ ) {
						if ( idStr::Cmp( name, playerMaterialExcludeList[k] ) == 0 ) {
							break;
						}
					}

					if ( playerMaterialExcludeList[k] ) {
						continue;
					}
				}
#endif

				tri = surf->geometry;

				bounds.FromTransformedBounds( tri->bounds, def->parms.origin, def->parms.axis );

				// if triangle bounds do not overlap with the trace bounds
				if ( !traceBounds.IntersectsBounds( bounds ) || !bounds.LineIntersection( start, trace.point ) ) {
					continue;
				}

				numSurfaces++;

				// modelMatrix / localStart / localEnd are computed once per model above
				localTrace = R_LocalTrace( localStart, localEnd, radius, surf->geometry );

				if ( localTrace.fraction < trace.fraction ) {
					trace.fraction = localTrace.fraction;
					R_LocalPointToGlobal( modelMatrix, localTrace.point, trace.point );
					trace.normal = localTrace.normal * def->parms.axis;
					trace.material = shader;
					trace.materialType = R_GetMaterialTypeForTrace( trace.material, surf->geometry, localTrace );
					trace.entity = &def->parms;
					// Dynamic snapshots don't own joint-weight metadata; use their stable
					// surface ID to ask the source model for the matching authored mesh.
					trace.jointNumber = def->parms.hModel->NearestJoint( surf->id, localTrace.indexes[0], localTrace.indexes[1], localTrace.indexes[2] );

					traceBounds.Clear();
					traceBounds.AddPoint( start );
					traceBounds.AddPoint( start + trace.fraction * (end - start) );
				}
			}
		}
	}
	return ( trace.fraction < 1.0f );
}

/*
==================
idRenderWorldLocal::RecurseProcBSP
==================
*/
void idRenderWorldLocal::RecurseProcBSP_r( modelTrace_t *results, int parentNodeNum, int nodeNum, float p1f, float p2f, const idVec3 &p1, const idVec3 &p2 ) const {
	float		t1, t2;
	float		frac;
	idVec3		mid;
	int			side;
	float		midf;
	areaNode_t *node;

	if ( results->fraction <= p1f) {
		return;		// already hit something nearer
	}
	// empty leaf
	if ( nodeNum < 0 ) {
		return;
	}
	// if solid leaf node
	if ( nodeNum == 0 ) {
		if ( parentNodeNum != -1 ) {

			results->fraction = p1f;
			results->point = p1;
			node = &areaNodes[parentNodeNum];
			results->normal = node->plane.Normal();
			return;
		}
	}
	node = &areaNodes[nodeNum];

	// distance from plane for trace start and end
	t1 = node->plane.Normal() * p1 + node->plane[3];
	t2 = node->plane.Normal() * p2 + node->plane[3];

	if ( t1 >= 0.0f && t2 >= 0.0f ) {
		RecurseProcBSP_r( results, nodeNum, node->children[0], p1f, p2f, p1, p2 );
		return;
	}
	if ( t1 < 0.0f && t2 < 0.0f ) {
		RecurseProcBSP_r( results, nodeNum, node->children[1], p1f, p2f, p1, p2 );
		return;
	}
	side = t1 < t2;
	frac = t1 / (t1 - t2);
	midf = p1f + frac*(p2f - p1f);
	mid[0] = p1[0] + frac*(p2[0] - p1[0]);
	mid[1] = p1[1] + frac*(p2[1] - p1[1]);
	mid[2] = p1[2] + frac*(p2[2] - p1[2]);
	RecurseProcBSP_r( results, nodeNum, node->children[side], p1f, midf, p1, mid );
	RecurseProcBSP_r( results, nodeNum, node->children[side^1], midf, p2f, mid, p2 );
}

/*
==================
idRenderWorldLocal::FastWorldTrace
==================
*/
bool idRenderWorldLocal::FastWorldTrace( modelTrace_t &results, const idVec3 &start, const idVec3 &end ) const {
	memset( &results, 0, sizeof( modelTrace_t ) );
	results.fraction = 1.0f;
	if ( areaNodes != NULL ) {
		RecurseProcBSP_r( &results, -1, 0, 0.0f, 1.0f, start, end );
		return ( results.fraction < 1.0f );
	}
	return false;
}

/*
=================================================================================

CREATE MODEL REFS

=================================================================================
*/

/*
=================
AddEntityRefToArea

This is called by R_PushVolumeIntoTree and also directly
for the world model references that are precalculated.
=================
*/
/*
===================
idRenderWorldLocal::TrackThroughWorldOutlineEntity

Keeps the through-world outline registry in step with the flag. Called on every
entity update and on free, because a handle left behind here would put a ring
around whatever entity next reused the slot.
===================
*/
void idRenderWorldLocal::TrackThroughWorldOutlineEntity( qhandle_t entityHandle, int outlineFlags ) {
	const int index = throughWorldOutlineEntities.FindIndex( entityHandle );

	if ( ( outlineFlags & REF_OUTLINE_THROUGH_WORLD ) != 0 ) {
		if ( index < 0 ) {
			throughWorldOutlineEntities.Append( entityHandle );
		}
	} else if ( index >= 0 ) {
		throughWorldOutlineEntities.RemoveIndex( index );
	}
}

void idRenderWorldLocal::AddEntityRefToArea( idRenderEntityLocal *def, portalArea_t *area ) {
	areaReference_t	*ref;

	if ( !def ) {
		common->Error( "idRenderWorldLocal::AddEntityRefToArea: NULL def" );
	}

	ref = areaReferenceAllocator.Alloc();

	tr.pc.c_entityReferences++;

	ref->entity = def;

	// link to entityDef
	ref->ownerNext = def->entityRefs;
	def->entityRefs = ref;

	// link to end of area list
	ref->area = area;
	ref->areaNext = &area->entityRefs;
	ref->areaPrev = area->entityRefs.areaPrev;
	ref->areaNext->areaPrev = ref;
	ref->areaPrev->areaNext = ref;
}

/*
===================
AddLightRefToArea

===================
*/
void idRenderWorldLocal::AddLightRefToArea( idRenderLightLocal *light, portalArea_t *area ) {
	areaReference_t	*lref;

	// add a lightref to this area
	lref = areaReferenceAllocator.Alloc();
	lref->light = light;
	lref->area = area;
	lref->ownerNext = light->references;
	light->references = lref;
	tr.pc.c_lightReferences++;

	// doubly linked list so we can free them easily later
	area->lightRefs.areaNext->areaPrev = lref;
	lref->areaNext = area->lightRefs.areaNext;
	lref->areaPrev = &area->lightRefs;
	area->lightRefs.areaNext = lref;
}

/*
===================
GenerateAllInteractions

Force the generation of all light / surface interactions at the start of a level
If this isn't called, they will all be dynamically generated

This really isn't all that helpful anymore, because the calculation of shadows
and light interactions is deferred from idRenderWorldLocal::CreateLightDefInteractions(), but we
use it as an oportunity to size the interactionTable
===================
*/
void idRenderWorldLocal::GenerateAllInteractions() {
	R_RenderThread_Sync( "world" );
	if ( !glConfig.isInitialized ) {
		return;
	}

	int start = Sys_Milliseconds();

	generateAllInteractionsCalled = false;

	// watch how much memory we allocate
	tr.staticAllocCount = 0;

	// let idRenderWorldLocal::CreateLightDefInteractions() know that it shouldn't
	// try and do any view specific optimizations
	tr.viewDef = NULL;

	for ( int i = 0 ; i < this->lightDefs.Num() ; i++ ) {
		idRenderLightLocal	*ldef = this->lightDefs[i];
		if ( !ldef ) {
			continue;
		}
		this->CreateLightDefInteractions( ldef );
	}

	int end = Sys_Milliseconds();
	int	msec = end - start;

	common->Printf( "idRenderWorld::GenerateAllInteractions, msec = %i, staticAllocCount = %zu.\n", msec, tr.staticAllocCount );


	// build the interaction table
	if ( r_useInteractionTable.GetBool() ) {
		if ( interactionTable != NULL ) {
			R_StaticFree( interactionTable );
			interactionTable = NULL;
		}
		interactionTableWidth = entityDefs.Num() + 100;
		interactionTableHeight = lightDefs.Num() + 100;
		static const size_t MAX_INTERACTION_TABLE_BYTES = 256u * 1024u * 1024u;
		const size_t maxEntries = MAX_INTERACTION_TABLE_BYTES / sizeof( *interactionTable );
		const bool overflowed = ( interactionTableWidth <= 0 || interactionTableHeight <= 0
			|| static_cast<size_t>( interactionTableWidth ) > maxEntries / static_cast<size_t>( interactionTableHeight ) );
		const size_t size = overflowed
			? ( MAX_INTERACTION_TABLE_BYTES + 1u )
			: ( static_cast<size_t>( interactionTableWidth ) * static_cast<size_t>( interactionTableHeight ) * sizeof( *interactionTable ) );
		if ( overflowed || size > MAX_INTERACTION_TABLE_BYTES ) {
			common->Printf( "idRenderWorld::GenerateAllInteractions: %d x %d exceeds %zu bytes; skipping interactionTable\n",
				interactionTableWidth, interactionTableHeight, MAX_INTERACTION_TABLE_BYTES );
			interactionTableWidth = 0;
			interactionTableHeight = 0;
		} else {
			interactionTable = (idInteraction **)R_ClearedStaticAlloc( size );

			int	count = 0;
			for ( int i = 0 ; i < this->lightDefs.Num() ; i++ ) {
				idRenderLightLocal	*ldef = this->lightDefs[i];
				if ( !ldef || ldef->interactionTableDetached ) {
					continue;
				}
				idInteraction	*inter;
				for ( inter = ldef->firstInteraction; inter != NULL; inter = inter->lightNext ) {
					idRenderEntityLocal	*edef = inter->entityDef;
					if ( edef == NULL ) {
						continue;
					}
					const size_t index = static_cast<size_t>( ldef->index ) * static_cast<size_t>( interactionTableWidth ) + static_cast<size_t>( edef->index );

					interactionTable[ index ] = inter;
					count++;
				}
			}

			common->Printf( "interactionTable size: %zu bytes\n", size );
			common->Printf( "%i interaction take %zu bytes\n", count, count * sizeof( idInteraction ) );
		}
	}

	// entities flagged as noDynamicInteractions will no longer make any
	generateAllInteractionsCalled = true;
}

/*
===================
idRenderWorldLocal::FreeInteractions
===================
*/
void idRenderWorldLocal::FreeInteractions() {
	R_RenderThread_Sync( "world" );
	int			i;
	idRenderEntityLocal	*def;

	for ( i = 0 ; i < entityDefs.Num(); i++ ) {
		def = entityDefs[i];
		if ( !def ) {
			continue;
		}
		// free all the interactions
		while ( def->firstInteraction != NULL ) {
			def->firstInteraction->UnlinkAndFree();
		}
	}
}

/*
==================
PushPolytopeIntoTree

Quake 4 uses an oriented-box BSP walk for entity refs. The older
bounding-sphere path can drop thin inline models entirely when all of the
derived AABB corner points classify into solid space.

A box that only touches a node's plane goes down both sides. A brush model
built inside world solid with one face flush on an area's boundary (a
caulk-backed floor or pane) reaches its area only through that face; sent to
the solid side alone, it was in no area and never drawn.
==================
*/
void idRenderWorldLocal::PushPolytopeIntoTree_r( idRenderEntityLocal *def, idRenderLightLocal *light, const idBox &box, const idVec3 *points, int numPoints, int nodeNum ) {
	while ( nodeNum >= 0 ) {
		areaNode_t *node = areaNodes + nodeNum;

		if ( r_useNodeCommonChildren.GetBool() &&
			node->commonChildrenArea != CHILDREN_HAVE_MULTIPLE_AREAS ) {
			if ( node->commonChildrenArea == AREANUM_SOLID ||
				portalAreas[ node->commonChildrenArea ].refCount == tr.areaRefCount ) {
				return;
			}
		}

		const idVec3 normal = node->plane.Normal();
		const idMat3 &axis = box.GetAxis();
		const idVec3 &extents = box.GetExtents();
		const float distance = box.GetCenter() * normal + node->plane[3];
		const float radius =
			idMath::Fabs( ( axis[0] * normal ) * extents[0] ) +
			idMath::Fabs( ( axis[1] * normal ) * extents[1] ) +
			idMath::Fabs( ( axis[2] * normal ) * extents[2] );

		if ( distance - radius > 0.0f ) {
			nodeNum = node->children[0];
			if ( !nodeNum ) {
				return;
			}
			continue;
		}

		if ( distance + radius < 0.0f ) {
			nodeNum = node->children[1];
			if ( !nodeNum ) {
				return;
			}
			continue;
		}

		if ( points != NULL && numPoints > 0 ) {
			bool front = false;
			bool back = false;

			for ( int i = 0; i < numPoints; ++i ) {
				const float d = points[i] * normal + node->plane[3];
				if ( d > 0.0f ) {
					front = true;
				} else if ( d < 0.0f ) {
					back = true;
				}

				if ( front && back ) {
					break;
				}
			}

			if ( front && back ) {
				if ( node->children[0] ) {
					PushPolytopeIntoTree_r( def, light, box, points, numPoints, node->children[0] );
				}
				nodeNum = node->children[1];
				if ( !nodeNum ) {
					return;
				}
				continue;
			}

			if ( front ) {
				nodeNum = node->children[0];
				if ( !nodeNum ) {
					return;
				}
				continue;
			}
		} else {
			if ( node->children[0] ) {
				PushPolytopeIntoTree_r( def, light, box, points, numPoints, node->children[0] );
			}
		}

		nodeNum = node->children[1];
		if ( !nodeNum ) {
			return;
		}
	}

	portalArea_t *area = &portalAreas[ -1 - nodeNum ];
	if ( area->refCount == tr.areaRefCount ) {
		return;
	}
	area->refCount = tr.areaRefCount;

	if ( def ) {
		AddEntityRefToArea( def, area );
	}
	if ( light ) {
		AddLightRefToArea( light, area );
	}
}

void idRenderWorldLocal::PushPolytopeIntoTree( idRenderEntityLocal *def, idRenderLightLocal *light, const idBox &box, const idVec3 *points, int numPoints ) {
	if ( areaNodes == NULL ) {
		return;
	}

	PushPolytopeIntoTree_r( def, light, box, points, numPoints, 0 );
}

/*
==================
PushVolumeIntoTree

Used for both light volumes and model volumes.

This does not clip the points by the planes, so some slop
occurs.

tr.areaRefCount should be bumped before calling, allowing it
to prevent double checking areas.

We might alternatively choose to do this with an area flow.
==================
*/
void idRenderWorldLocal::PushVolumeIntoTree_r( idRenderEntityLocal *def, idRenderLightLocal *light, const idSphere *sphere, int numPoints, const idVec3 (*points), 
								 int nodeNum ) {
	int			i;
	areaNode_t	*node;
	bool	front, back;

	if ( nodeNum < 0 ) {
		portalArea_t	*area;
		int		areaNum = -1 - nodeNum;

		area = &portalAreas[ areaNum ];
		if ( area->refCount == tr.areaRefCount ) {
			return;	// already added a reference here
		}
		area->refCount = tr.areaRefCount;

		if ( def ) {
			AddEntityRefToArea( def, area );
		}
		if ( light ) {
			AddLightRefToArea( light, area );
		}

		return;
	}

	node = areaNodes + nodeNum;

	// if we know that all possible children nodes only touch an area
	// we have already marked, we can early out
	if ( r_useNodeCommonChildren.GetBool() &&
		node->commonChildrenArea != CHILDREN_HAVE_MULTIPLE_AREAS ) {
		if ( node->commonChildrenArea == AREANUM_SOLID ) {
			return;
		}
		// note that we do NOT try to set a reference in this area
		// yet, because the test volume may yet wind up being in the
		// solid part, which would cause bounds slightly poked into
		// a wall to show up in the next room
		if ( portalAreas[ node->commonChildrenArea ].refCount == tr.areaRefCount ) {
			return;
		}
	}

	// if the bounding sphere is completely on one side, don't
	// bother checking the individual points
	float sd = node->plane.Distance( sphere->GetOrigin() );
	if ( sd >= sphere->GetRadius() ) {
		nodeNum = node->children[0];
		if ( nodeNum ) {	// 0 = solid
			PushVolumeIntoTree_r( def, light, sphere, numPoints, points, nodeNum );
		}
		return;
	}
	if ( sd <= -sphere->GetRadius() ) {
		nodeNum = node->children[1];
		if ( nodeNum ) {	// 0 = solid
			PushVolumeIntoTree_r( def, light, sphere, numPoints, points, nodeNum );
		}
		return;
	}

	// exact check all the points against the node plane
	front = back = false;
	const idVec3 norm = node->plane.Normal();
	const float plane3 = node->plane[3];
	for ( i = 0 ; i < numPoints ; i++ ) {
		const float d = points[i] * norm + plane3;
		if ( d >= 0.0f ) {
			front = true;
		} else if ( d <= 0.0f ) {
			back = true;
		}
		if ( back && front ) {
			break;
		}
	}
	if ( front ) {
		nodeNum = node->children[0];
		if ( nodeNum ) {	// 0 = solid
			PushVolumeIntoTree_r( def, light, sphere, numPoints, points, nodeNum );
		}
	}
	if ( back ) {
		nodeNum = node->children[1];
		if ( nodeNum ) {	// 0 = solid
			PushVolumeIntoTree_r( def, light, sphere, numPoints, points, nodeNum );
		}
	}
}

/*
==============
PushVolumeIntoTree
==============
*/
void idRenderWorldLocal::PushVolumeIntoTree( idRenderEntityLocal *def, idRenderLightLocal *light, int numPoints, const idVec3 (*points) ) {
	int i;
	float radSquared, lr;
	idVec3 mid, dir;

	if ( areaNodes == NULL || points == NULL || numPoints <= 0 ) {
		return;
	}

	// calculate a bounding sphere for the points
	mid.Zero();
	for ( i = 0; i < numPoints; i++ ) {
		mid += points[i];
	}
	mid *= ( 1.0f / numPoints );

	radSquared = 0;

	for ( i = 0; i < numPoints; i++ ) {
		dir = points[i] - mid;
		lr = dir * dir;
		if ( lr > radSquared ) {
			radSquared = lr;
		}
	}

	idSphere sphere( mid, sqrt( radSquared ) );

	PushVolumeIntoTree_r( def, light, &sphere, numPoints, points, 0 );
}

//===================================================================

/*
====================
idRenderWorldLocal::DebugClearLines
====================
*/
void idRenderWorldLocal::DebugClearLines( int time ) {
	RB_ClearDebugLines( time );
	RB_ClearDebugText( time );
}

/*
====================
idRenderWorldLocal::DebugLine
====================
*/
void idRenderWorldLocal::DebugLine( const idVec4 &color, const idVec3 &start, const idVec3 &end, const int lifetime, const bool depthTest ) {
	RB_AddDebugLine( color, start, end, lifetime, depthTest );
}

/*
================
idRenderWorldLocal::DebugArrow
================
*/
void idRenderWorldLocal::DebugArrow( const idVec4 &color, const idVec3 &start, const idVec3 &end, int size, const int lifetime ) {
	idVec3 forward, right, up, v1, v2;
	float a, s;
	int i;
	static float arrowCos[40];
	static float arrowSin[40];
	static int arrowStep;

	DebugLine( color, start, end, lifetime );

	if ( r_debugArrowStep.GetInteger() <= 10 ) {
		return;
	}
	// calculate sine and cosine when step size changes
	if ( arrowStep != r_debugArrowStep.GetInteger() ) {
		arrowStep = r_debugArrowStep.GetInteger();
		for (i = 0, a = 0; a < 360.0f; a += arrowStep, i++) {
			arrowCos[i] = idMath::Cos16( DEG2RAD( a ) );
			arrowSin[i] = idMath::Sin16( DEG2RAD( a ) );
		}
		arrowCos[i] = arrowCos[0];
		arrowSin[i] = arrowSin[0];
	}
	// draw a nice arrow
	forward = end - start;
	forward.Normalize();
	forward.NormalVectors( right, up);
	for (i = 0, a = 0; a < 360.0f; a += arrowStep, i++) {
		s = 0.5f * size * arrowCos[i];
		v1 = end - size * forward;
		v1 = v1 + s * right;
		s = 0.5f * size * arrowSin[i];
		v1 = v1 + s * up;

		s = 0.5f * size * arrowCos[i+1];
		v2 = end - size * forward;
		v2 = v2 + s * right;
		s = 0.5f * size * arrowSin[i+1];
		v2 = v2 + s * up;

		DebugLine( color, v1, end, lifetime );
		DebugLine( color, v1, v2, lifetime );
	}
}

/*
====================
idRenderWorldLocal::DebugWinding
====================
*/
void idRenderWorldLocal::DebugWinding( const idVec4 &color, const idWinding &w, const idVec3 &origin, const idMat3 &axis, const int lifetime, const bool depthTest ) {
	int i;
	idVec3 point, lastPoint;

	const int windingPointCount = w.GetNumPoints();
	if ( windingPointCount < 2 ) {
		return;
	}

	lastPoint = origin + w[windingPointCount - 1].ToVec3() * axis;
	for ( i = 0; i < windingPointCount; i++ ) {
		point = origin + w[i].ToVec3() * axis;
		DebugLine( color, lastPoint, point, lifetime, depthTest );
		lastPoint = point;
	}
}

/*
====================
idRenderWorldLocal::DebugCircle
====================
*/
void idRenderWorldLocal::DebugCircle( const idVec4 &color, const idVec3 &origin, const idVec3 &dir, const float radius, const int numSteps, const int lifetime, const bool depthTest ) {
	int i;
	float a;
	idVec3 left, up, point, lastPoint;

	dir.OrthogonalBasis( left, up );
	left *= radius;
	up *= radius;
	lastPoint = origin + up;
	for ( i = 1; i <= numSteps; i++ ) {
		a = idMath::TWO_PI * i / numSteps;
		point = origin + idMath::Sin16( a ) * left + idMath::Cos16( a ) * up;
		DebugLine( color, lastPoint, point, lifetime, depthTest );
		lastPoint = point;
	}
}

/*
============
idRenderWorldLocal::DebugSphere
============
*/
void idRenderWorldLocal::DebugSphere( const idVec4 &color, const idSphere &sphere, const int lifetime, const bool depthTest /*_D3XP*/ ) {
	int i, j, n, num;
	float s, c;
	idVec3 p, lastp, *lastArray;

	num = 360 / 15;
	lastArray = (idVec3 *) _alloca16( num * sizeof( idVec3 ) );
	lastArray[0] = sphere.GetOrigin() + idVec3( 0, 0, sphere.GetRadius() );
	for ( n = 1; n < num; n++ ) {
		lastArray[n] = lastArray[0];
	}

	for ( i = 15; i <= 360; i += 15 ) {
		s = idMath::Sin16( DEG2RAD(i) );
		c = idMath::Cos16( DEG2RAD(i) );
		lastp[0] = sphere.GetOrigin()[0];
		lastp[1] = sphere.GetOrigin()[1] + sphere.GetRadius() * s;
		lastp[2] = sphere.GetOrigin()[2] + sphere.GetRadius() * c;
		for ( n = 0, j = 15; j <= 360; j += 15, n++ ) {
			p[0] = sphere.GetOrigin()[0] + idMath::Sin16( DEG2RAD(j) ) * sphere.GetRadius() * s;
			p[1] = sphere.GetOrigin()[1] + idMath::Cos16( DEG2RAD(j) ) * sphere.GetRadius() * s;
			p[2] = lastp[2];

			DebugLine( color, lastp, p, lifetime,depthTest );
			DebugLine( color, lastp, lastArray[n], lifetime, depthTest );

			lastArray[n] = lastp;
			lastp = p;
		}
	}
}

/*
====================
idRenderWorldLocal::DebugBounds
====================
*/
void idRenderWorldLocal::DebugBounds( const idVec4 &color, const idBounds &bounds, const idVec3 &org, const int lifetime, bool depthTest ) {
	int i;
	idVec3 v[8];

	if ( bounds.IsCleared() ) {
		return;
	}

	for ( i = 0; i < 8; i++ ) {
		v[i][0] = org[0] + bounds[(i^(i>>1))&1][0];
		v[i][1] = org[1] + bounds[(i>>1)&1][1];
		v[i][2] = org[2] + bounds[(i>>2)&1][2];
	}
	for ( i = 0; i < 4; i++ ) {
		DebugLine( color, v[i], v[(i+1)&3], lifetime, depthTest );
		DebugLine( color, v[4+i], v[4+((i+1)&3)], lifetime, depthTest );
		DebugLine( color, v[i], v[4+i], lifetime, depthTest );
	}
}

/*
====================
idRenderWorldLocal::DebugBox
====================
*/
void idRenderWorldLocal::DebugBox( const idVec4 &color, const idBox &box, const int lifetime ) {
	int i;
	idVec3 v[8];

	box.ToPoints( v );
	for ( i = 0; i < 4; i++ ) {
		DebugLine( color, v[i], v[(i+1)&3], lifetime );
		DebugLine( color, v[4+i], v[4+((i+1)&3)], lifetime );
		DebugLine( color, v[i], v[4+i], lifetime );
	}
}

/*
================
idRenderWorldLocal::DebugFrustum
================
*/
void idRenderWorldLocal::DebugFrustum( const idVec4 &color, const idFrustum &frustum, const bool showFromOrigin, const int lifetime ) {
	int i;
	idVec3 v[8];

	frustum.ToPoints( v );

	if ( frustum.GetNearDistance() > 0.0f ) {
		for ( i = 0; i < 4; i++ ) {
			DebugLine( color, v[i], v[(i+1)&3], lifetime );
		}
		if ( showFromOrigin ) {
			for ( i = 0; i < 4; i++ ) {
				DebugLine( color, frustum.GetOrigin(), v[i], lifetime );
			}
		}
	}
	for ( i = 0; i < 4; i++ ) {
		DebugLine( color, v[4+i], v[4+((i+1)&3)], lifetime );
		DebugLine( color, v[i], v[4+i], lifetime );
	}
}

/*
============
idRenderWorldLocal::DebugCone

  dir is the cone axis
  radius1 is the radius at the apex
  radius2 is the radius at apex+dir
============
*/
void idRenderWorldLocal::DebugCone( const idVec4 &color, const idVec3 &apex, const idVec3 &dir, float radius1, float radius2, const int lifetime ) {
	int i;
	idMat3 axis;
	idVec3 top, p1, p2, lastp1, lastp2, d;

	axis[2] = dir;
	axis[2].Normalize();
	axis[2].NormalVectors( axis[0], axis[1] );
	axis[1] = -axis[1];

	top = apex + dir;
	lastp2 = top + radius2 * axis[1];

	if ( radius1 == 0.0f ) {
		for ( i = 20; i <= 360; i += 20 ) {
			d = idMath::Sin16( DEG2RAD(i) ) * axis[0] + idMath::Cos16( DEG2RAD(i) ) * axis[1];
			p2 = top + d * radius2;
			DebugLine( color, lastp2, p2, lifetime );
			DebugLine( color, p2, apex, lifetime );
			lastp2 = p2;
		}
	} else {
		lastp1 = apex + radius1 * axis[1];
		for ( i = 20; i <= 360; i += 20 ) {
			d = idMath::Sin16( DEG2RAD(i) ) * axis[0] + idMath::Cos16( DEG2RAD(i) ) * axis[1];
			p1 = apex + d * radius1;
			p2 = top + d * radius2;
			DebugLine( color, lastp1, p1, lifetime );
			DebugLine( color, lastp2, p2, lifetime );
			DebugLine( color, p1, p2, lifetime );
			lastp1 = p1;
			lastp2 = p2;
		}
	}
}

/*
================
idRenderWorldLocal::DebugAxis
================
*/
void idRenderWorldLocal::DebugAxis( const idVec3 &origin, const idMat3 &axis ) {
	idVec3 start = origin;
	idVec3 end = start + axis[0] * 20.0f;
	DebugArrow( colorWhite, start, end, 2 );
	end = start + axis[0] * -20.0f;
	DebugArrow( colorWhite, start, end, 2 );
	end = start + axis[1] * +20.0f;
	DebugArrow( colorGreen, start, end, 2 );
	end = start + axis[1] * -20.0f;
	DebugArrow( colorGreen, start, end, 2 );
	end = start + axis[2] * +20.0f;
	DebugArrow( colorBlue, start, end, 2 );
	end = start + axis[2] * -20.0f;
	DebugArrow( colorBlue, start, end, 2 );
}

/*
====================
idRenderWorldLocal::DebugClearPolygons
====================
*/
void idRenderWorldLocal::DebugClearPolygons( int time ) {
	RB_ClearDebugPolygons( time );
}

/*
====================
idRenderWorldLocal::DebugPolygon
====================
*/
void idRenderWorldLocal::DebugPolygon( const idVec4 &color, const idWinding &winding, const int lifeTime, const bool depthTest ) {
	RB_AddDebugPolygon( color, winding, lifeTime, depthTest );
}

/*
================
idRenderWorldLocal::DebugScreenRect
================
*/
void idRenderWorldLocal::DebugScreenRect( const idVec4 &color, const idScreenRect &rect, const viewDef_t *viewDef, const int lifetime ) {
	int i;
	float centerx, centery, dScale, hScale, vScale;
	idBounds bounds;
	idVec3 p[4];

	if ( viewDef == NULL ) {
		return;
	}

	centerx = ( viewDef->viewport.x2 - viewDef->viewport.x1 ) * 0.5f;
	centery = ( viewDef->viewport.y2 - viewDef->viewport.y1 ) * 0.5f;
	if ( centerx <= 0.0f || centery <= 0.0f ) {
		return;
	}

	dScale = r_znear.GetFloat() + 1.0f;
	hScale = dScale * idMath::Tan16( DEG2RAD( viewDef->renderView.fov_x * 0.5f ) );
	vScale = dScale * idMath::Tan16( DEG2RAD( viewDef->renderView.fov_y * 0.5f ) );

	bounds[0][0] = bounds[1][0] = dScale;
	bounds[0][1] = -( rect.x1 - centerx ) / centerx * hScale;
	bounds[1][1] = -( rect.x2 - centerx ) / centerx * hScale;
	bounds[0][2] = ( rect.y1 - centery ) / centery * vScale;
	bounds[1][2] = ( rect.y2 - centery ) / centery * vScale;

	for ( i = 0; i < 4; i++ ) {
		p[i].x = bounds[0][0];
		p[i].y = bounds[(i^(i>>1))&1].y;
		p[i].z = bounds[(i>>1)&1].z;
		p[i] = viewDef->renderView.vieworg + p[i] * viewDef->renderView.viewaxis;
	}
	for ( i = 0; i < 4; i++ ) {
		DebugLine( color, p[i], p[(i+1)&3], lifetime, false );
	}
}

/*
================
idRenderWorldLocal::DrawTextLength

  returns the length of the given text
================
*/
float idRenderWorldLocal::DrawTextLength( const char *text, float scale, int len ) {
	return RB_DrawTextLength( text, scale, len );
}

/*
================
idRenderWorldLocal::DrawText

  oriented on the viewaxis
  align can be 0-left, 1-center (default), 2-right
================
*/
void idRenderWorldLocal::DrawText( const char *text, const idVec3 &origin, float scale, const idVec4 &color, const idMat3 &viewAxis, const int align, const int lifetime, const bool depthTest ) {
	RB_AddDebugText( text, origin, scale, color, viewAxis, align, lifetime, depthTest );
}

/*
===============
idRenderWorldLocal::RegenerateWorld
===============
*/
void idRenderWorldLocal::RegenerateWorld() {
	R_RenderThread_Sync( "world" );
	R_RegenerateWorld_f( idCmdArgs() );
}

/*
===============
R_GlobalShaderOverride
===============
*/
bool R_GlobalShaderOverride( const idMaterial **shader ) {

	if ( !(*shader)->IsDrawn() ) {
		return false;
	}

	if ( tr.primaryRenderView.globalMaterial ) {
		*shader = tr.primaryRenderView.globalMaterial;
		return true;
	}

	if ( r_materialOverride.GetString()[0] != '\0' ) {
		*shader = declManager->FindMaterial( r_materialOverride.GetString() );
		return true;
	}
	
	return false;
}

/*
===============
R_RemapShaderBySkin
===============
*/
const idMaterial *R_RemapShaderBySkin( const idMaterial *shader, const idDeclSkin *skin, const idMaterial *customShader ) {

	if ( !shader ) {
		return NULL;
	}

	// never remap surfaces that were originally nodraw, like collision hulls
	if ( !shader->IsDrawn() ) {
		return shader;
	}

	if ( customShader ) {
		// this is sort of a hack, but cause deformed surfaces to map to empty surfaces,
		// so the item highlight overlay doesn't highlight the autosprite surface
		if ( shader->Deform() ) {
			return NULL;
		}
		return const_cast<idMaterial *>(customShader);
	}

	if ( !skin || !shader ) {
		return const_cast<idMaterial *>(shader);
	}

	return skin->RemapShaderBySkin( shader );
}
