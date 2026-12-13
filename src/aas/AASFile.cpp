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




#include "AASFile.h"
#include "AASFile_local.h"
#include <vector>

// Compilers write beside the engine (fs_cdpath) by default. The level
// editor's sandboxed build process sets fs_savepath so its outputs stay in
// the sandbox until the whole build has succeeded.
static idCVar com_compilerOutput( "com_compilerOutput", "fs_cdpath", CVAR_SYSTEM,
	"where dmap and AAS write .proc and .aas files: fs_cdpath (beside the engine) or fs_savepath" );

// openQ4 MP-26: aasEnsure writes a running server's navigation to the save
// path whatever com_compilerOutput says; NULL when nothing overrides it
static const char *compilerOutputOverride = NULL;

void Compiler_SetOutputOverride( const char *basePath ) {
	compilerOutputOverride = basePath;
}

const char *Compiler_OutputBasePath( void ) {
	if ( compilerOutputOverride != NULL ) {
		return compilerOutputOverride;
	}
	return idStr::Icmp( com_compilerOutput.GetString(), "fs_savepath" ) == 0 ? "fs_savepath" : "fs_cdpath";
}


/*
===============================================================================

	idReachability

===============================================================================
*/

/*
================
idReachability::CopyBase
================
*/
void idReachability::CopyBase(idReachability& reach) {
	travelType = reach.travelType;
	toAreaNum = reach.toAreaNum;
	start = reach.start;
	end = reach.end;
	edgeNum = reach.edgeNum;
	travelTime = reach.travelTime;
}

/*
================
Reachability_Write
================
*/
bool Reachability_Write( idFile *fp, idReachability *reach ) {
	fp->WriteFloatString( "\t\t%d %d (%f %f %f) (%f %f %f) %d %d",
				(int) reach->travelType, (int) reach->toAreaNum, reach->start.x, reach->start.y, reach->start.z,
				reach->end.x, reach->end.y, reach->end.z, reach->edgeNum, (int) reach->travelTime );
	return true;
}

/*
================
Reachability_Read
================
*/
bool Reachability_Read( idLexer &src, idReachability *reach ) {
	reach->travelType = src.ParseInt();
	reach->toAreaNum = src.ParseInt();
	// openQ4: report a missing vector, so a truncated file stops the area loop
	if ( !src.Parse1DMatrix( 3, reach->start.ToFloatPtr() ) ) {
		return false;
	}
	if ( !src.Parse1DMatrix( 3, reach->end.ToFloatPtr() ) ) {
		return false;
	}
	reach->edgeNum = src.ParseInt();
	reach->travelTime = src.ParseInt();
	return true;
}

/*
================
idReachability::CopyBase
================
*/
//void idReachability::CopyBase( idReachability &reach ) {
//	travelType = reach.travelType;
//	toAreaNum = reach.toAreaNum;
//	start = reach.start;
//	end = reach.end;
//	edgeNum = reach.edgeNum;
//	travelTime = reach.travelTime;
//}


/*
===============================================================================

	idReachability_Special

===============================================================================
*/

/*
================
Reachability_Special_Write
================
*/
bool Reachability_Special_Write( idFile *fp, idReachability_Special *reach ) {
	int i;
	const idKeyValue *keyValue;

	fp->WriteFloatString( "\n\t\t{\n" );
	for ( i = 0; i < reach->dict.GetNumKeyVals(); i++ ) {
		keyValue = reach->dict.GetKeyVal( i );
		fp->WriteFloatString( "\t\t\t\"%s\" \"%s\"\n", keyValue->GetKey().c_str(), keyValue->GetValue().c_str() );
	}
	fp->WriteFloatString( "\t\t}\n" );

	return true;
}

/*
================
Reachability_Special_Read
================
*/
bool Reachability_Special_Read( idLexer &src, idReachability_Special *reach ) {
	idToken key, value;

	if ( !src.ExpectTokenString( "{" ) ) {
		return false;
	}
	while( src.ReadToken( &key ) ) {
		if ( key == "}" ) {
			return true;
		}
		if ( !src.ExpectTokenType( TT_STRING, 0, &value ) ) {
			return false;
		}
		reach->dict.Set( key, value );
	}
	return false;
}

/*
===============================================================================

	idAASSettings

===============================================================================
*/

/*
============
idAASSettings::idAASSettings
============
*/
idAASSettings::idAASSettings( void ) {
	numBoundingBoxes = 1;
	boundingBoxes[0] = idBounds( idVec3( -16, -16, 0 ), idVec3( 16, 16, 72 ) );
	usePatches = false;
// jmarshall - aas 1.08
	generateAllFaces = false;
	generateTacticalFeatures = false;
	iAASOnly = 0;
// jmarshall end
	writeBrushMap = false;
	playerFlood = false;
	noOptimize = false;
	allowSwimReachabilities = false;
	allowFlyReachabilities = false;
	fileExtension = "aas48";
	// physics settings
	gravity = idVec3( 0, 0, -1066 );
	gravityDir = gravity;
	gravityValue = gravityDir.Normalize();
	invGravityDir = -gravityDir;
	maxStepHeight = 14.0f;
	maxBarrierHeight = 32.0f;
	maxWaterJumpHeight = 20.0f;
	maxFallHeight = 64.0f;
	minFloorCos = 0.7f;
	// fixed travel times
	tt_barrierJump = 100;
	tt_startCrouching = 100;
	tt_waterJump = 100;
	tt_startWalkOffLedge = 100;
	debugColor.Set( 1.0f, 0.0f, 0.0f, 1.0f );
	debugDraw = true;
}

/*
============
idAASSettings::ParseBool
============
*/
bool idAASSettings::ParseBool( idLexer &src, bool &b ) {
	if ( !src.ExpectTokenString( "=" ) ) {
		return false;
	}
	b = src.ParseBool();
	return true;
}

/*
============
idAASSettings::ParseInt
============
*/
bool idAASSettings::ParseInt( idLexer &src, int &i ) {
	if ( !src.ExpectTokenString( "=" ) ) {
		return false;
	}
	i = src.ParseInt();
	return true;
}

/*
============
idAASSettings::ParseFloat
============
*/
bool idAASSettings::ParseFloat( idLexer &src, float &f ) {
	if ( !src.ExpectTokenString( "=" ) ) {
		return false;
	}
	f = src.ParseFloat();
	return true;
}

/*
============
idAASSettings::ParseVector
============
*/
bool idAASSettings::ParseVector( idLexer &src, idVec3 &vec ) {
	if ( !src.ExpectTokenString( "=" ) ) {
		return false;
	}
	return ( src.Parse1DMatrix( 3, vec.ToFloatPtr() ) != 0 );
}

/*
============
idAASSettings::ParseBBoxes
============
*/
bool idAASSettings::ParseBBoxes( idLexer &src ) {
	idToken token;
	idBounds bounds;

	numBoundingBoxes = 0;

	if ( !src.ExpectTokenString( "{" ) ) {
		return false;
	}
	while( src.ReadToken( &token ) ) {
		if ( token == "}" ) {
			return true;
		}
		src.UnreadToken( &token );
		if ( !src.Parse1DMatrix( 3, bounds[0].ToFloatPtr() ) ) {
			return false;
		}
		if ( !src.ExpectTokenString( "-" ) ) {
			return false;
		}
		if ( !src.Parse1DMatrix( 3, bounds[1].ToFloatPtr() ) ) {
			return false;
		}

		// openQ4: the file decides how many boxes follow, and each one past the
		// array's four was written over the settings and the file object after it
		if ( numBoundingBoxes >= MAX_AAS_BOUNDING_BOXES ) {
			src.Error( "more than %d bounding boxes", MAX_AAS_BOUNDING_BOXES );
			return false;
		}
		boundingBoxes[numBoundingBoxes++] = bounds;
	}
	return false;
}

/*
============
idAASSettings::FromParser
============
*/
bool idAASSettings::FromParser( idLexer &src ) {
	idToken token;

	if ( !src.ExpectTokenString( "{" ) ) {
		return false;
	}

	// parse the file
	while ( 1 ) {
		if ( !src.ReadToken( &token ) ) {
			break;
		}

		if ( token == "}" ) {
			break;
		}

		if ( token == "bboxes" ) {
			if ( !ParseBBoxes( src ) ) { return false; }
		}
		else if ( token == "usePatches" ) {
			if ( !ParseBool( src, usePatches ) ) { return false; }
		}
// jmarshall: AAS 1.08
		else if ( token == "generateAllFaces" ) {
			if ( !ParseBool( src, generateAllFaces ) ) { return false; }
		}
		else if ( token == "generateTacticalFeatures" ) {
			if ( !ParseBool( src, generateTacticalFeatures ) ) { return false; }
		}
// jmarshall end
		else if ( token == "writeBrushMap" ) {
			if ( !ParseBool( src, writeBrushMap ) ) { return false; }
		}
		else if ( token == "playerFlood" ) {
			if ( !ParseBool( src, playerFlood ) ) { return false; }
		}
		else if ( token == "allowSwimReachabilities" ) {
			if ( !ParseBool( src, allowSwimReachabilities ) ) { return false; }
		}
		else if ( token == "allowFlyReachabilities" ) {
			if ( !ParseBool( src, allowFlyReachabilities ) ) { return false; }
		}
		else if ( token == "fileExtension" ) {
			if ( !src.ExpectTokenString( "=" ) || !src.ExpectTokenType( TT_STRING, 0, &token ) ) {
				return false;
			}
			fileExtension = token;
		}
		else if ( token == "gravity" ) {
			if ( !ParseVector( src, gravity ) ) {
				return false;
			}
			gravityDir = gravity;
			gravityValue = gravityDir.Normalize();
			invGravityDir = -gravityDir;
		}
		else if ( token == "maxStepHeight" ) {
			if ( !ParseFloat( src, maxStepHeight ) ) { return false; }
		}
		else if ( token == "maxBarrierHeight" ) {
			if ( !ParseFloat( src, maxBarrierHeight ) ) { return false; }
		}
		else if ( token == "maxWaterJumpHeight" ) {
			if ( !ParseFloat( src, maxWaterJumpHeight ) ) { return false; }
		}
		else if ( token == "maxFallHeight" ) {
			if ( !ParseFloat( src, maxFallHeight ) ) { return false; }
		}
		else if ( token == "minFloorCos" ) {
			if ( !ParseFloat( src, minFloorCos ) ) { return false; }
		}
		else if ( token == "tt_barrierJump" ) {
			if ( !ParseInt( src, tt_barrierJump ) ) { return false; }
		}
		else if ( token == "tt_startCrouching" ) {
			if ( !ParseInt( src, tt_startCrouching ) ) { return false; }
		}
		else if ( token == "tt_waterJump" ) {
			if ( !ParseInt( src, tt_waterJump ) ) { return false; }
		}
		else if ( token == "tt_startWalkOffLedge" ) {
			if ( !ParseInt( src, tt_startWalkOffLedge ) ) { return false; }
		}
		else {
			src.Error( "invalid token '%s'", token.c_str() );
		}
	}

	if ( numBoundingBoxes <= 0 ) {
		src.Error( "no valid bounding box" );
	}

	return true;
}

/*
============
idAASSettings::FromFile
============
*/
bool idAASSettings::FromFile( const idStr &fileName ) {
	idLexer src( LEXFL_ALLOWPATHNAMES | LEXFL_NOSTRINGESCAPECHARS | LEXFL_NOSTRINGCONCAT );
	idStr name;

	name = fileName;

	common->Printf( "loading %s\n", name.c_str() );

	if ( !src.LoadFile( name ) ) {
		common->Error( "WARNING: couldn't load %s\n", name.c_str() );
		return false;
	}

	if ( !src.ExpectTokenString( "settings" ) ) {
		common->Error( "%s is not a settings file", name.c_str() );
		return false;
	}

	if ( !FromParser( src ) ) {
		common->Error( "failed to parse %s", name.c_str() );
		return false;
	}

	return true;
}

/*
============
idAASSettings::FromDict
============
*/
bool idAASSettings::FromDict( const char *name, const idDict *dict ) {
	idBounds bounds;

	if ( dict == NULL ) {
		common->Error( "Missing entityDef dictionary for '%s'", name != NULL ? name : "<null>" );
		return false;
	}

	if ( !dict->GetVector( "mins", "0 0 0", bounds[ 0 ] ) ) {
		common->Error( "Missing 'mins' in entityDef '%s'", name );
	}
	if ( !dict->GetVector( "maxs", "0 0 0", bounds[ 1 ] ) ) {
		common->Error( "Missing 'maxs' in entityDef '%s'", name );
	}

	numBoundingBoxes = 1;
	boundingBoxes[0] = bounds;

	if ( !dict->GetBool( "usePatches", "0", usePatches ) ) {
		common->Error( "Missing 'usePatches' in entityDef '%s'", name );
	}

	if ( !dict->GetBool( "writeBrushMap", "0", writeBrushMap ) ) {
		common->Error( "Missing 'writeBrushMap' in entityDef '%s'", name );
	}

	if ( !dict->GetBool( "playerFlood", "0", playerFlood ) ) {
		common->Error( "Missing 'playerFlood' in entityDef '%s'", name );
	}

	if ( !dict->GetBool( "allowSwimReachabilities", "0", allowSwimReachabilities ) ) {
		common->Error( "Missing 'allowSwimReachabilities' in entityDef '%s'", name );
	}

	if ( !dict->GetBool( "allowFlyReachabilities", "0", allowFlyReachabilities ) ) {
		common->Error( "Missing 'allowFlyReachabilities' in entityDef '%s'", name );
	}

	if ( !dict->GetString( "fileExtension", "", fileExtension ) ) {
		common->Error( "Missing 'fileExtension' in entityDef '%s'", name );
	}

	if ( !dict->GetVector( "gravity", "0 0 -1066", gravity ) ) {
		common->Error( "Missing 'gravity' in entityDef '%s'", name );
	}
	gravityDir = gravity;
	gravityValue = gravityDir.Normalize();
	invGravityDir = -gravityDir;

	if ( !dict->GetFloat( "maxStepHeight", "0", maxStepHeight ) ) {
		common->Error( "Missing 'maxStepHeight' in entityDef '%s'", name );
	}

	if ( !dict->GetFloat( "maxBarrierHeight", "0", maxBarrierHeight ) ) {
		common->Error( "Missing 'maxBarrierHeight' in entityDef '%s'", name );
	}

	if ( !dict->GetFloat( "maxWaterJumpHeight", "0", maxWaterJumpHeight ) ) {
		common->Error( "Missing 'maxWaterJumpHeight' in entityDef '%s'", name );
	}

	if ( !dict->GetFloat( "maxFallHeight", "0", maxFallHeight ) ) {
		common->Error( "Missing 'maxFallHeight' in entityDef '%s'", name );
	}

	if ( !dict->GetFloat( "minFloorCos", "0", minFloorCos ) ) {
		common->Error( "Missing 'minFloorCos' in entityDef '%s'", name );
	}

	if ( !dict->GetInt( "tt_barrierJump", "0", tt_barrierJump ) ) {
		common->Error( "Missing 'tt_barrierJump' in entityDef '%s'", name );
	}

	if ( !dict->GetInt( "tt_startCrouching", "0", tt_startCrouching ) ) {
		common->Error( "Missing 'tt_startCrouching' in entityDef '%s'", name );
	}

	if ( !dict->GetInt( "tt_waterJump", "0", tt_waterJump ) ) {
		common->Error( "Missing 'tt_waterJump' in entityDef '%s'", name );
	}

	if ( !dict->GetInt( "tt_startWalkOffLedge", "0", tt_startWalkOffLedge ) ) {
		common->Error( "Missing 'tt_startWalkOffLedge' in entityDef '%s'", name );
	}

	// optional Quake 4 keys: the debug-draw tint and switch, and whether the
	// compiler places tactical features (the shipped aas32 asks for them)
	idVec3 color;
	if ( dict->GetVector( "debugColor", "1.0 0.0 0.0", color ) ) {
		debugColor.Set( color.x, color.y, color.z, 1.0f );
	}
	debugDraw = dict->GetBool( "debugDraw", "1" );
	generateTacticalFeatures = dict->GetBool( "generateTacticalFeatures", "0" );

	return true;
}


/*
============
idAASSettings::WriteToFile
============
*/
bool idAASSettings::WriteToFile( idFile *fp ) const {
	int i;

	fp->WriteFloatString( "{\n" );
	fp->WriteFloatString( "\tbboxes\n\t{\n" );
	for ( i = 0; i < numBoundingBoxes; i++ ) {
		fp->WriteFloatString( "\t\t(%f %f %f)-(%f %f %f)\n", boundingBoxes[i][0].x, boundingBoxes[i][0].y,
						boundingBoxes[i][0].z, boundingBoxes[i][1].x, boundingBoxes[i][1].y, boundingBoxes[i][1].z );
	}
	fp->WriteFloatString( "\t}\n" );
	fp->WriteFloatString( "\tusePatches = %d\n", usePatches );
	fp->WriteFloatString( "\twriteBrushMap = %d\n", writeBrushMap );
	fp->WriteFloatString( "\tplayerFlood = %d\n", playerFlood );
	fp->WriteFloatString( "\tallowSwimReachabilities = %d\n", allowSwimReachabilities );
	fp->WriteFloatString( "\tallowFlyReachabilities = %d\n", allowFlyReachabilities );
// jmarshall - AAS 1.08
	fp->WriteFloatString( "\tgenerateAllFaces = %d\n", generateAllFaces );
	fp->WriteFloatString( "\tgenerateTacticalFeatures = %d\n", generateTacticalFeatures );
// jmarshall end
	fp->WriteFloatString( "\tfileExtension = \"%s\"\n", fileExtension.c_str() );
	fp->WriteFloatString( "\tgravity = (%f %f %f)\n", gravity.x, gravity.y, gravity.z );
	fp->WriteFloatString( "\tmaxStepHeight = %f\n", maxStepHeight );
	fp->WriteFloatString( "\tmaxBarrierHeight = %f\n", maxBarrierHeight );
	fp->WriteFloatString( "\tmaxWaterJumpHeight = %f\n", maxWaterJumpHeight );
	fp->WriteFloatString( "\tmaxFallHeight = %f\n", maxFallHeight );
	fp->WriteFloatString( "\tminFloorCos = %f\n", minFloorCos );
	fp->WriteFloatString( "\ttt_barrierJump = %d\n", tt_barrierJump );
	fp->WriteFloatString( "\ttt_startCrouching = %d\n", tt_startCrouching );
	fp->WriteFloatString( "\ttt_waterJump = %d\n", tt_waterJump );
	fp->WriteFloatString( "\ttt_startWalkOffLedge = %d\n", tt_startWalkOffLedge );
	fp->WriteFloatString( "}\n" );
	return true;
}

/*
============
idAASSettings::ValidForBounds
============
*/
bool idAASSettings::ValidForBounds( const idBounds &bounds ) const {
	int i;

	for ( i = 0; i < 3; i++ ) {
		if ( bounds[0][i] < boundingBoxes[0][0][i] ) {
			return false;
		}
		if ( bounds[1][i] > boundingBoxes[0][1][i] ) {
			return false;
		}
	}
	return true;
}

/*
============
idAASSettings::ValidEntity
============
*/
// jmarshall: needFlyReachabilities
bool idAASSettings::ValidEntity( const char *classname, bool* needFlyReachabilities) const {
	idStr			use_aas;
	idVec3			size;
	idBounds		bounds;
	bounds.Zero();

	if ( playerFlood ) {
		if ( !strcmp( classname, "info_player_start" ) || !strcmp( classname , "info_player_deathmatch" ) || !strcmp( classname, "func_teleporter" ) ) {
			return true;
		}
	}

	const idDeclEntityDef *decl = static_cast<const idDeclEntityDef *>( declManager->FindType( DECL_ENTITYDEF, classname, false ) );
	if ( decl && decl->dict.GetString( "use_aas", NULL, use_aas ) && !fileExtension.Icmp( use_aas ) ) {
		if ( decl->dict.GetVector( "mins", NULL, bounds[0] ) ) {
			decl->dict.GetVector( "maxs", NULL, bounds[1] );
		} else if ( decl->dict.GetVector( "size", NULL, size ) ) {
			bounds[ 0 ].Set( size.x * -0.5f, size.y * -0.5f, 0.0f );
			bounds[ 1 ].Set( size.x * 0.5f, size.y * 0.5f, size.z );
		}

		if ( !ValidForBounds( bounds ) ) {
			common->Error( "%s cannot use %s\n", classname, fileExtension.c_str() );
		}

		return true;
	}

	return false;
}


/*
===============================================================================

	idAASFileLocal

===============================================================================
*/

#define AAS_LIST_GRANULARITY	1024
#define AAS_INDEX_GRANULARITY	4096
#define AAS_PLANE_GRANULARITY	4096
#define AAS_VERTEX_GRANULARITY	4096
#define AAS_EDGE_GRANULARITY	4096

/*
================
idAASFileLocal::idAASFileLocal
================
*/
idAASFileLocal::idAASFileLocal( void ) {
	crc = 0;
	version = AAS_FILEVERSION;
	planeList.SetGranularity( AAS_PLANE_GRANULARITY );
	vertices.SetGranularity( AAS_VERTEX_GRANULARITY );
	edges.SetGranularity( AAS_EDGE_GRANULARITY );
	edgeIndex.SetGranularity( AAS_INDEX_GRANULARITY );
	faces.SetGranularity( AAS_LIST_GRANULARITY );
	faceIndex.SetGranularity( AAS_INDEX_GRANULARITY );
	areas.SetGranularity( AAS_LIST_GRANULARITY );
	nodes.SetGranularity( AAS_LIST_GRANULARITY );
	portals.SetGranularity( AAS_LIST_GRANULARITY );
	portalIndex.SetGranularity( AAS_INDEX_GRANULARITY );
	clusters.SetGranularity( AAS_LIST_GRANULARITY );
	memset( isDummy, 0, sizeof( isDummy ) );
	parsingOnWorker = false;
}

/*
================
idAASFileLocal::~idAASFileLocal
================
*/
idAASFileLocal::~idAASFileLocal( void ) {
	int i;
	idReachability *reach, *next;

	for ( i = 0; i < areas.Num(); i++ ) {
		for ( reach = areas[i].reach; reach; reach = next ) {
			next = reach->next;
			delete reach;
		}
	}
}

/*
================
idAASFileLocal::Clear
================
*/
void idAASFileLocal::Clear( void ) {
	DeleteReachabilities();
	planeList.Clear();
	vertices.Clear();
	edges.Clear();
	edgeIndex.Clear();
	faces.Clear();
	faceIndex.Clear();
	areas.Clear();
	nodes.Clear();
	portals.Clear();
	portalIndex.Clear();
	clusters.Clear();
	featureIndexes.Clear();
	features.Clear();
	memset( isDummy, 0, sizeof( isDummy ) );
}

/*
================
idAASFileLocal::ClearTactical

Drops the tactical features and the per-area spans that index them.
================
*/
void idAASFileLocal::ClearTactical( void ) {
	for ( int i = 0; i < areas.Num(); i++ ) {
		areas[i].numFeatures = 0;
		areas[i].firstFeature = 0;
	}
	featureIndexes.Clear();
	features.Clear();
}

/*
================
idAASFileLocal::Write
================
*/
bool idAASFileLocal::Write( const idStr &fileName, unsigned int mapFileCRC ) {
	int i, num;
	idFile *aasFile;
	idReachability *reach;

	common->Printf( "[Write AAS]\n" );

	name = fileName;
	crc = mapFileCRC;

	aasFile = fileSystem->OpenFileWrite( fileName, Compiler_OutputBasePath() );
	if ( !aasFile ) {
		common->Error( "Error opening %s", fileName.c_str() );
		return false;
	}

	// report the real destination: compiled output lands beside the engine
	// (fs_cdpath), which is not necessarily where the .map was read from
	common->Printf( "writing %s\n", aasFile->GetFullPath() );

	aasFile->WriteFloatString( "%s \"%s\"\n\n", AAS_FILEID, AAS_FILEVERSION );
	aasFile->WriteFloatString( "%u\n\n", mapFileCRC );

	// write out the settings
	aasFile->WriteFloatString( "settings\n" );
	settings.WriteToFile( aasFile );

	// write out planes
	aasFile->WriteFloatString( "planes %d {\n", planeList.Num() );
	for ( i = 0; i < planeList.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %f %f %f %f )\n", i,
				planeList[i].Normal().x, planeList[i].Normal().y, planeList[i].Normal().z, planeList[i].Dist() );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out vertices
	aasFile->WriteFloatString( "vertices %d {\n", vertices.Num() );
	for ( i = 0; i < vertices.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %f %f %f )\n", i, vertices[i].x, vertices[i].y, vertices[i].z );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out edges
	aasFile->WriteFloatString( "edges %d {\n", edges.Num() );
	for ( i = 0; i < edges.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d %d )\n", i, edges[i].vertexNum[0], edges[i].vertexNum[1] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out edgeIndex
	aasFile->WriteFloatString( "edgeIndex %d {\n", edgeIndex.Num() );
	for ( i = 0; i < edgeIndex.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d )\n", i, edgeIndex[i] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out faces
	aasFile->WriteFloatString( "faces %d {\n", faces.Num() );
	for ( i = 0; i < faces.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d %d %d %d %d %d )\n", i, faces[i].planeNum, faces[i].flags,
						faces[i].areas[0], faces[i].areas[1], faces[i].firstEdge, faces[i].numEdges );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out faceIndex
	aasFile->WriteFloatString( "faceIndex %d {\n", faceIndex.Num() );
	for ( i = 0; i < faceIndex.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d )\n", i, faceIndex[i] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out areas
	aasFile->WriteFloatString( "areas %d {\n", areas.Num() );
	for ( i = 0; i < areas.Num(); i++ ) {
		for ( num = 0, reach = areas[i].reach; reach; reach = reach->next ) {
			num++;
		}
		// AAS 1.08 areas carry their span of the tactical feature index
		aasFile->WriteFloatString( "\t%d ( %d %d %d %d %d %d %d %d ) %d {\n", i, areas[i].flags, areas[i].contents,
						areas[i].firstFace, areas[i].numFaces, areas[i].cluster, areas[i].clusterAreaNum, areas[i].numFeatures, areas[i].firstFeature, num );
		for ( reach = areas[i].reach; reach; reach = reach->next ) {
			Reachability_Write( aasFile, reach );
			switch( reach->travelType ) {
				case TFL_SPECIAL:
					Reachability_Special_Write( aasFile, static_cast<idReachability_Special *>(reach) );
					break;
			}
			aasFile->WriteFloatString( "\n" );
		}
		aasFile->WriteFloatString( "\t}\n" );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out nodes
	aasFile->WriteFloatString( "nodes %d {\n", nodes.Num() );
	for ( i = 0; i < nodes.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d %d %d )\n", i, nodes[i].planeNum, nodes[i].children[0], nodes[i].children[1] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out portals
	aasFile->WriteFloatString( "portals %d {\n", portals.Num() );
	for ( i = 0; i < portals.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d %d %d %d %d )\n", i, portals[i].areaNum, portals[i].clusters[0],
						portals[i].clusters[1], portals[i].clusterAreaNum[0], portals[i].clusterAreaNum[1] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out portalIndex
	aasFile->WriteFloatString( "portalIndex %d {\n", portalIndex.Num() );
	for ( i = 0; i < portalIndex.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d )\n", i, portalIndex[i] );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out clusters
	aasFile->WriteFloatString( "clusters %d {\n", clusters.Num() );
	for ( i = 0; i < clusters.Num(); i++ ) {
		aasFile->WriteFloatString( "\t%d ( %d %d %d %d )\n", i, clusters[i].numAreas, clusters[i].numReachableAreas,
							clusters[i].firstPortal, clusters[i].numPortals );
	}
	aasFile->WriteFloatString( "}\n" );

	// write out the tactical features; like Quake 4, a file without any omits
	// both sections
	if ( features.Num() ) {
		aasFile->WriteFloatString( "featureIndex %d {\n", featureIndexes.Num() );
		for ( i = 0; i < featureIndexes.Num(); i++ ) {
			aasFile->WriteFloatString( "\t%d ( %d )\n", i, featureIndexes[i] );
		}
		aasFile->WriteFloatString( "}\n" );

		aasFile->WriteFloatString( "features %d {\n", features.Num() );
		for ( i = 0; i < features.Num(); i++ ) {
			const aasFeature_t &feature = features[i];
			aasFile->WriteFloatString( "\t%d ( %d %d %d %d %d %d %d )\n", i, feature.flags, feature.height,
							feature.normalx, feature.normaly, feature.x, feature.y, feature.z );
		}
		aasFile->WriteFloatString( "}\n" );
	}

	// close file
	fileSystem->CloseFile( aasFile );

	common->Printf( "done.\n" );

	return true;
}

/*
================
AAS_ParseSectionCount

openQ4: a section's count comes from the file and sizes the list before any
entry is read. The largest stock compile holds about 56,000 entries in one
section; a negative count or one far past that is damage, and a count of two
billion would ask for tens of gigabytes. The entry loops below stop at the
first missing bracket, so a truncated file ends the load instead of running
the claimed count of iterations at the end of the file.
================
*/
static const int AAS_MAX_SECTION_COUNT = 1 << 22;

static bool AAS_ParseSectionCount( idLexer &src, const char *section, int &count ) {
	count = src.ParseInt();
	if ( count < 0 || count > AAS_MAX_SECTION_COUNT ) {
		src.Error( "idAASFileLocal::Load: %s count %d is out of range", section, count );
		return false;
	}
	return src.ExpectTokenString( "{" ) != 0;
}

/*
================
idAASFileLocal::ParseIndex
================
*/
bool idAASFileLocal::ParseIndex( idLexer &src, idList<aasIndex_t> &indexes, aasDummySection_t dummySection ) {
	int numIndexes, i;
	aasIndex_t index;

	if ( !AAS_ParseSectionCount( src, "index", numIndexes ) ) {
		return false;
	}
	indexes.Resize( numIndexes );
	for ( i = 0; i < numIndexes; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		index = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		indexes.Append( index );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[dummySection] = ( numIndexes == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseFeatureIndex
================
*/
bool idAASFileLocal::ParseFeatureIndex( idLexer &src ) {
	int numIndexes;
	if ( !AAS_ParseSectionCount( src, "featureIndex", numIndexes ) ) {
		return false;
	}
	featureIndexes.Resize( numIndexes );
	for ( int i = 0; i < numIndexes; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		featureIndexes.Append( src.ParseInt() );
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
	}
	return src.ExpectTokenString( "}" ) != 0;
}

/*
================
idAASFileLocal::ParseFeatures

Each feature is ( flags height normalx normaly x y z ).
================
*/
bool idAASFileLocal::ParseFeatures( idLexer &src ) {
	int numFeatures;
	if ( !AAS_ParseSectionCount( src, "features", numFeatures ) ) {
		return false;
	}
	features.Resize( numFeatures );
	for ( int i = 0; i < numFeatures; i++ ) {
		aasFeature_t feature = {};

		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		feature.flags = static_cast<unsigned short>( src.ParseInt() );
		feature.height = static_cast<unsigned char>( src.ParseInt() );
		feature.normalx = static_cast<unsigned char>( src.ParseInt() );
		feature.normaly = static_cast<unsigned char>( src.ParseInt() );
		feature.x = static_cast<short>( src.ParseInt() );
		feature.y = static_cast<short>( src.ParseInt() );
		feature.z = static_cast<short>( src.ParseInt() );
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		features.Append( feature );
	}
	return src.ExpectTokenString( "}" ) != 0;
}

/*
================
idAASFileLocal::ValidateTactical

The tactical sensor reads features through each area's span of the feature
index without bounds checks. Navigation does not depend on features, so data
that does not index consistently is dropped rather than failing the file.
================
*/
void idAASFileLocal::ValidateTactical( void ) {
	const char *problem = NULL;
	int problemValue = 0;

	for ( int i = 0; i < featureIndexes.Num() && !problem; i++ ) {
		if ( featureIndexes[i] < 0 || featureIndexes[i] >= features.Num() ) {
			problem = "feature index %d points outside the features";
			problemValue = i;
		}
	}
	for ( int i = 0; i < areas.Num() && !problem; i++ ) {
		if ( areas[i].numFeatures < 0 ||
			( areas[i].numFeatures > 0 && ( areas[i].firstFeature < 0 || areas[i].firstFeature > featureIndexes.Num() - areas[i].numFeatures ) ) ) {
			problem = "area %d's features run past the feature index";
			problemValue = i;
		}
	}
	if ( !problem ) {
		return;
	}

	common->Warning( "%s: %s; its tactical features are ignored", name.c_str(), va( problem, problemValue ) );
	ClearTactical();
}

/*
================
idAASFileLocal::ParsePlanes
================
*/
bool idAASFileLocal::ParsePlanes( idLexer &src ) {
	int numPlanes, i;
	idPlane plane;
	idVec4 vec;

	if ( !AAS_ParseSectionCount( src, "planes", numPlanes ) ) {
		return false;
	}
	planeList.Resize( numPlanes );
	for ( i = 0; i < numPlanes; i++ ) {
		src.ParseInt();
		if ( !src.Parse1DMatrix( 4, vec.ToFloatPtr() ) ) {
			return false;
		}
		plane.SetNormal( vec.ToVec3() );
		plane.SetDist( vec[3] );
		planeList.Append( plane );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_PLANES] = ( numPlanes == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseVertices
================
*/
bool idAASFileLocal::ParseVertices( idLexer &src ) {
	int numVertices, i;
	idVec3 vec;

	if ( !AAS_ParseSectionCount( src, "vertices", numVertices ) ) {
		return false;
	}
	vertices.Resize( numVertices );
	for ( i = 0; i < numVertices; i++ ) {
		src.ParseInt();
		if ( !src.Parse1DMatrix( 3, vec.ToFloatPtr() ) ) {
			return false;
		}
		vertices.Append( vec );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_VERTICES] = ( numVertices == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseEdges
================
*/
bool idAASFileLocal::ParseEdges( idLexer &src ) {
	int numEdges, i;
	aasEdge_t edge;

	if ( !AAS_ParseSectionCount( src, "edges", numEdges ) ) {
		return false;
	}
	edges.Resize( numEdges );
	for ( i = 0; i < numEdges; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		edge.vertexNum[0] = src.ParseInt();
		edge.vertexNum[1] = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		edges.Append( edge );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_EDGES] = ( numEdges == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseFaces
================
*/
bool idAASFileLocal::ParseFaces( idLexer &src ) {
	int numFaces, i;
	aasFace_t face;

	if ( !AAS_ParseSectionCount( src, "faces", numFaces ) ) {
		return false;
	}
	faces.Resize( numFaces );
	for ( i = 0; i < numFaces; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		face.planeNum = src.ParseInt();
		face.flags = src.ParseInt();
		face.areas[0] = src.ParseInt();
		face.areas[1] = src.ParseInt();
		face.firstEdge = src.ParseInt();
		face.numEdges = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		faces.Append( face );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_FACES] = ( numFaces == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseReachabilities
================
*/
bool idAASFileLocal::ParseReachabilities( idLexer &src, int areaNum ) {
	int num, j;
	aasArea_t *area;
	idReachability reach, *newReach;
	idReachability_Special *special;

	area = &areas[areaNum];

	area->reach = NULL;
	area->rev_reach = NULL;
	area->travelFlags = AreaContentsTravelFlags( areaNum );
	if ( !AAS_ParseSectionCount( src, "reachability", num ) ) {
		return false;
	}
	for ( j = 0; j < num; j++ ) {
		reach = idReachability();
		if ( !Reachability_Read( src, &reach ) ) {
			return false;
		}
		switch( reach.travelType ) {
			case TFL_SPECIAL:
				// its idDict uses the global string pools, which only the main
				// thread may touch: refuse the file so Load() parses it there
				if ( parsingOnWorker ) {
					return false;
				}
				newReach = special = new idReachability_Special();
				// link before reading, so Clear() frees it if the read fails
				special->next = area->reach;
				area->reach = special;
				if ( !Reachability_Special_Read( src, special ) ) {
					return false;
				}
				area->reach = special->next;
				break;
			default:
				newReach = new idReachability();
				break;
		}
		newReach->CopyBase( reach );
		newReach->fromAreaNum = areaNum;
		newReach->number = 0;
		newReach->disableCount = 0;
		newReach->next = area->reach;
		newReach->rev_next = NULL;
		newReach->areaTravelTimes = NULL;
		area->reach = newReach;
	}
	return src.ExpectTokenString( "}" ) != 0;
}

/*
================
idAASFileLocal::LinkReversedReachability
================
*/
void idAASFileLocal::LinkReversedReachability( void ) {
	int i;
	idReachability *reach;

	// link reversed reachabilities
	for ( i = 0; i < areas.Num(); i++ ) {
		areas[i].rev_reach = NULL;
	}
	for ( i = 0; i < areas.Num(); i++ ) {
		for ( reach = areas[i].reach; reach; reach = reach->next ) {
			if ( reach->toAreaNum < 0 || reach->toAreaNum >= areas.Num() ) {
				continue;
			}
			reach->rev_next = areas[reach->toAreaNum].rev_reach;
			areas[reach->toAreaNum].rev_reach = reach;
		}
	}
}

/*
================
idAASFileLocal::ParseAreas
================
*/
bool idAASFileLocal::ParseAreas( idLexer &src ) {
	int numAreas, i;
	aasArea_t area;
	const bool hasTacticalFeatures = ( version.Icmp( "1.07" ) != 0 );

	if ( !AAS_ParseSectionCount( src, "areas", numAreas ) ) {
		return false;
	}
	areas.Resize( numAreas );
	for ( i = 0; i < numAreas; i++ ) {
		memset( &area, 0, sizeof( area ) );
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		area.flags = src.ParseInt();
		area.contents = src.ParseInt();
		area.firstFace = src.ParseInt();
		area.numFaces = src.ParseInt();
		area.cluster = src.ParseInt();
		area.clusterAreaNum = src.ParseInt();
// jmarshall - AAS 1.08 
		if ( hasTacticalFeatures ) {
			area.numFeatures = src.ParseInt();
			area.firstFeature = src.ParseInt();
		}
// jmarshall end
		area.firstMarker = NULL;
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		areas.Append( area );
		if ( !ParseReachabilities( src, i ) ) {
			return false;
		}
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_AREAS] = ( numAreas == 0 );

	// openQ4: a reachability's target area is a number from the file, and the
	// link below stores a pointer in areas[] through it
	for ( i = 0; i < areas.Num(); i++ ) {
		for ( const idReachability *reach = areas[i].reach; reach; reach = reach->next ) {
			if ( reach->toAreaNum < 0 || reach->toAreaNum >= areas.Num() ) {
				src.Error( "area %d has a reachability to area %d of %d", i, reach->toAreaNum, areas.Num() );
				return false;
			}
		}
	}

	LinkReversedReachability();

	return true;
}

/*
================
idAASFileLocal::ParseNodes
================
*/
bool idAASFileLocal::ParseNodes( idLexer &src ) {
	int numNodes, i;
	aasNode_t node;

	if ( !AAS_ParseSectionCount( src, "nodes", numNodes ) ) {
		return false;
	}
	nodes.Resize( numNodes );
	for ( i = 0; i < numNodes; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		node.planeNum = src.ParseInt();
		node.children[0] = src.ParseInt();
		node.children[1] = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		nodes.Append( node );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_NODES] = ( numNodes == 0 );

	return true;
}

/*
================
idAASFileLocal::ParsePortals
================
*/
bool idAASFileLocal::ParsePortals( idLexer &src ) {
	int numPortals, i;
	aasPortal_t portal;

	if ( !AAS_ParseSectionCount( src, "portals", numPortals ) ) {
		return false;
	}
	portals.Resize( numPortals );
	for ( i = 0; i < numPortals; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		portal.areaNum = src.ParseInt();
		portal.clusters[0] = src.ParseInt();
		portal.clusters[1] = src.ParseInt();
		portal.clusterAreaNum[0] = src.ParseInt();
		portal.clusterAreaNum[1] = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		portals.Append( portal );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_PORTALS] = ( numPortals == 0 );
	return true;
}

/*
================
idAASFileLocal::ParseClusters
================
*/
bool idAASFileLocal::ParseClusters( idLexer &src ) {
	int numClusters, i;
	aasCluster_t cluster;

	if ( !AAS_ParseSectionCount( src, "clusters", numClusters ) ) {
		return false;
	}
	clusters.Resize( numClusters );
	for ( i = 0; i < numClusters; i++ ) {
		src.ParseInt();
		if ( !src.ExpectTokenString( "(" ) ) {
			return false;
		}
		cluster.numAreas = src.ParseInt();
		cluster.numReachableAreas = src.ParseInt();
		cluster.firstPortal = src.ParseInt();
		cluster.numPortals = src.ParseInt();
		if ( !src.ExpectTokenString( ")" ) ) {
			return false;
		}
		clusters.Append( cluster );
	}
	if ( !src.ExpectTokenString( "}" ) ) {
		return false;
	}
	isDummy[AAS_DUMMY_CLUSTERS] = ( numClusters == 0 );
	return true;
}

/*
================
AAS_IndexOutside

True when a signed reference (the sign picks a side or direction) does not
name an entry of a list of count entries. Written without abs(), which
overflows for INT_MIN.
================
*/
static bool AAS_IndexOutside( int index, int count ) {
	return index >= count || index <= -count;
}

/*
================
idAASFileLocal::FindReferenceProblem

openQ4: area sampling, tracing, reachability goals and routing follow these
indexes without bounds checks, starting in FinishAreas() during this load.
Every one comes from the file, so refuse a file whose sections do not index
each other instead of reading outside them. Entry 0 of the portal and cluster
lists is the reserved dummy (portal 0 names cluster 0, which has no areas),
as area 0 is. The nodes must form the tree the compiler writes, in pre-order
with every child node after its parent and named once, so the tree walks
end. The stock files all pass.

Returns the problem as a format for its index, or NULL. It only reads the
lists, so the batch loader's workers run it too.
================
*/
const char *idAASFileLocal::FindReferenceProblem( int &problemIndex ) const {
	const int numPlanes = planeList.Num();
	const char *problem = NULL;
	int i, j;

	problemIndex = 0;

	for ( i = 0; i < edges.Num() && !problem; i++ ) {
		for ( j = 0; j < 2; j++ ) {
			if ( edges[i].vertexNum[j] < 0 || edges[i].vertexNum[j] >= vertices.Num() ) {
				problem = "edge %d names a vertex outside the vertices";
				problemIndex = i;
			}
		}
	}
	for ( i = 0; i < edgeIndex.Num() && !problem; i++ ) {
		if ( AAS_IndexOutside( edgeIndex[i], edges.Num() ) ) {
			problem = "edge index entry %d names an edge outside the edges";
			problemIndex = i;
		}
	}
	for ( i = 0; i < faces.Num() && !problem; i++ ) {
		const aasFace_t &face = faces[i];
		// the trace and the area sampler also read the opposite plane, planeNum ^ 1
		if ( face.planeNum < 0 || ( face.planeNum | 1 ) >= numPlanes ) {
			problem = "face %d is on a plane outside the planes";
		} else if ( face.firstEdge < 0 || face.numEdges < 0 || face.firstEdge > edgeIndex.Num() - face.numEdges ) {
			problem = "face %d's edges run outside the edge index";
		} else if ( face.areas[0] < 0 || face.areas[0] >= areas.Num() || face.areas[1] < 0 || face.areas[1] >= areas.Num() ) {
			problem = "face %d borders an area outside the areas";
		}
		problemIndex = i;
	}
	for ( i = 0; i < faceIndex.Num() && !problem; i++ ) {
		if ( AAS_IndexOutside( faceIndex[i], faces.Num() ) ) {
			problem = "face index entry %d names a face outside the faces";
			problemIndex = i;
		}
	}
	for ( i = 0; i < areas.Num() && !problem; i++ ) {
		const aasArea_t &area = areas[i];
		if ( area.firstFace < 0 || area.numFaces < 0 || area.firstFace > faceIndex.Num() - area.numFaces ) {
			problem = "area %d's faces run outside the face index";
		} else if ( area.cluster > 0 && ( area.cluster >= clusters.Num() || area.clusterAreaNum < 0 ||
				area.clusterAreaNum >= clusters[area.cluster].numAreas ) ) {
			problem = "area %d is outside its cluster";
		} else if ( area.cluster < 0 && AAS_IndexOutside( area.cluster, portals.Num() ) ) {
			problem = "area %d names a portal outside the portals";
		}
		problemIndex = i;
	}
	// the game follows edgeNum with either sign, through abs()
	for ( i = 0; i < areas.Num() && !problem; i++ ) {
		for ( const idReachability *reach = areas[i].reach; reach != NULL; reach = reach->next ) {
			if ( AAS_IndexOutside( reach->edgeNum, edges.Num() ) ) {
				problem = "area %d has a reachability on an edge outside the edges";
				problemIndex = i;
				break;
			}
		}
	}
	// a child named twice, or by a later node, would let the tree walks loop
	// or revisit whole subtrees; only area leaves may be shared
	std::vector<unsigned char> nodeHasParent( static_cast<size_t>( nodes.Num() ), 0 );
	for ( i = 0; i < nodes.Num() && !problem; i++ ) {
		const aasNode_t &node = nodes[i];
		if ( node.planeNum < 0 || ( node.planeNum | 1 ) >= numPlanes ) {
			problem = "node %d splits on a plane outside the planes";
		}
		for ( j = 0; j < 2 && !problem; j++ ) {
			const int child = node.children[j];
			if ( child > 0 ? child >= nodes.Num() : AAS_IndexOutside( child, areas.Num() ) ) {
				problem = "node %d has a child outside the nodes or areas";
			} else if ( child > 0 && ( child <= i || nodeHasParent[child] ) ) {
				problem = "node %d is not a tree (a child node precedes it or has two parents)";
			} else if ( child > 0 ) {
				nodeHasParent[child] = 1;
			}
		}
		problemIndex = i;
	}
	for ( i = 1; i < portals.Num() && !problem; i++ ) {
		const aasPortal_t &portal = portals[i];
		if ( portal.areaNum < 0 || portal.areaNum >= areas.Num() ) {
			problem = "portal %d names an area outside the areas";
		}
		for ( j = 0; j < 2 && !problem; j++ ) {
			const int cluster = portal.clusters[j];
			if ( cluster < 0 || cluster >= clusters.Num() || portal.clusterAreaNum[j] < 0 ||
					portal.clusterAreaNum[j] >= clusters[cluster].numAreas ) {
				problem = "portal %d is outside a cluster it joins";
			}
		}
		problemIndex = i;
	}
	for ( i = 0; i < portalIndex.Num() && !problem; i++ ) {
		if ( portalIndex[i] < 0 || portalIndex[i] >= portals.Num() ) {
			problem = "portal index entry %d names a portal outside the portals";
			problemIndex = i;
		}
	}
	for ( i = 0; i < clusters.Num() && !problem; i++ ) {
		const aasCluster_t &cluster = clusters[i];
		if ( cluster.numAreas < 0 || cluster.numReachableAreas < 0 ) {
			problem = "cluster %d has a negative area count";
		} else if ( cluster.firstPortal < 0 || cluster.numPortals < 0 || cluster.firstPortal > portalIndex.Num() - cluster.numPortals ) {
			problem = "cluster %d's portals run outside the portal index";
		}
		problemIndex = i;
	}

	return problem;
}

/*
================
idAASFileLocal::ValidateReferences
================
*/
bool idAASFileLocal::ValidateReferences( void ) const {
	int problemIndex = 0;
	const char *problem = FindReferenceProblem( problemIndex );
	if ( problem ) {
		common->Warning( "error loading %s: %s.", name.c_str(), va( problem, problemIndex ) );
		return false;
	}
	return true;
}

/*
================
idAASFileLocal::FinishAreas
================
*/
// upward probe length used to find the ceiling above a floor area
static const float	AAS_FLOOR_CEILING_TRACE_HEIGHT		= 500.0f;
// far-above probe that PushPointIntoAreaNum() clamps down to a volume's top
static const float	AAS_NONFLOOR_CEILING_PROBE_Z		= 131072.0f;
static const int	AAS_CEILING_TRACE_MAX_AREAS			= 10;

void idAASFileLocal::FinishAreas( void ) {
	int i;

	// A file with fewer than two areas carries no usable navigation volume;
	// deriving from it would trace against a degenerate tree. Zero the derived
	// fields and stop, matching the original engine.
	if ( areas.Num() < 2 ) {
		for ( i = 0; i < areas.Num(); i++ ) {
			areas[i].center.Zero();
			areas[i].bounds.Clear();
			areas[i].ceiling = 0.0f;
		}
		return;
	}

	if ( areas.Num() > 0 ) {
		areas[0].center.Zero();
		areas[0].bounds.Clear();
		areas[0].ceiling = 0.0f;
	}

	for ( i = 1; i < areas.Num(); i++ ) {
		areas[i].center = AreaReachableGoal( i );
		areas[i].bounds = AreaBounds( i );
	}

	// aasArea_t::ceiling is not an editor-only leftover: the game surfaces it
	// through idAASLocal::AreaCeiling(), which clamps flying-AI movement and
	// bounds tether goal searches. It is not stored in the file, so failing to
	// derive it here left every area reporting a ceiling of 0 and broke both.
	for ( i = 1; i < areas.Num(); i++ ) {
		if ( areas[i].flags & AREA_FLOOR ) {
			aasTrace_t	trace;
			int			traceAreas[AAS_CEILING_TRACE_MAX_AREAS];
			idVec3		tracePoints[AAS_CEILING_TRACE_MAX_AREAS];
			idVec3		start;
			idVec3		end;

			trace.areas = traceAreas;
			trace.points = tracePoints;
			trace.maxAreas = AAS_CEILING_TRACE_MAX_AREAS;
			trace.getOutOfSolid = true;

			start = areas[i].center;
			start.z += 1.0f;
			end = areas[i].center;
			end.z += AAS_FLOOR_CEILING_TRACE_HEIGHT;

			Trace( trace, start, end );
			areas[i].ceiling = trace.endpos.z;

			// stop at the first point where the probe left this area
			for ( int j = 0; j < trace.numAreas; j++ ) {
				if ( trace.areas[j] != i ) {
					areas[i].ceiling = trace.points[j].z;
					break;
				}
			}
		} else {
			idVec3 point( areas[i].center.x, areas[i].center.y, AAS_NONFLOOR_CEILING_PROBE_Z );
			PushPointIntoAreaNum( i, point );
			areas[i].ceiling = point.z;
		}
	}
}

/*
================
idAASFileLocal::Load
================
*/
bool idAASFileLocal::Load( const idStr &fileName, unsigned int mapFileCRC ) {
	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOSTRINGESCAPECHARS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWPATHNAMES );
	idToken token;
	int depth;
	unsigned int c;

	name = fileName;
	crc = mapFileCRC;

	common->Printf( "[Load AAS]\n" );
	common->Printf( "loading %s\n", name.c_str() );

	if ( !src.LoadFile( name ) ) {
		return false;
	}

	console->SetAASFileOutOfDate( false );

	if ( !src.ExpectTokenString( AAS_FILEID ) ) {
		common->Warning( "Not an AAS file: '%s'", name.c_str() );
		return false;
	}

	if ( !src.ReadToken( &token ) ) {
		common->Warning( "AAS file '%s' has no version", name.c_str() );
		return false;
	}
	version = token;
	if ( token != AAS_FILEVERSION ) {
		common->Warning( "AAS file '%s' has version %s instead of %s", name.c_str(), token.c_str(), AAS_FILEVERSION );
	}

	if ( !src.ExpectTokenType( TT_NUMBER, TT_INTEGER, &token ) ) {
		common->Warning( "AAS file '%s' has no map file CRC", name.c_str() );
		return false;
	}

	c = token.GetUnsignedLongValue();
	if ( mapFileCRC && c != mapFileCRC ) {
		common->Warning( "AAS file '%s' is out of date", name.c_str() );
		console->SetAASFileOutOfDate( true );
		if ( !cvarSystem->GetCVarBool( "ai_allowOldAAS" ) ) {
			return false;
		}
		common->Warning( "Using out of date AAS file anyway." );
	}

	// clear the file in memory
	Clear();

	// parse the file
	while ( 1 ) {
		if ( !src.ReadToken( &token ) ) {
			break;
		}

		if ( token == "settings" ) {
			if ( !settings.FromParser( src ) ) { return false; }
		}
		else if ( token == "planes" ) {
			if ( !ParsePlanes( src ) ) { return false; }
		}
		else if ( token == "vertices" ) {
			if ( !ParseVertices( src ) ) { return false; }
		}
		else if ( token == "edges" ) {
			if ( !ParseEdges( src ) ) { return false; }
		}
		else if ( token == "edgeIndex" ) {
			if ( !ParseIndex( src, edgeIndex, AAS_DUMMY_EDGE_INDEX ) ) { return false; }
		}
		else if ( token == "faces" ) {
			if ( !ParseFaces( src ) ) { return false; }
		}
		else if ( token == "faceIndex" ) {
			if ( !ParseIndex( src, faceIndex, AAS_DUMMY_FACE_INDEX ) ) { return false; }
		}
		else if ( token == "areas" ) {
			if ( !ParseAreas( src ) ) { return false; }
		}
		else if ( token == "nodes" ) {
			if ( !ParseNodes( src ) ) { return false; }
		}
		else if ( token == "portals" ) {
			if ( !ParsePortals( src ) ) { return false; }
		}
		else if ( token == "portalIndex" ) {
			if ( !ParseIndex( src, portalIndex, AAS_DUMMY_PORTAL_INDEX ) ) { return false; }
		}
		else if ( token == "clusters" ) {
			if ( !ParseClusters( src ) ) { return false; }
		}
		// AAS 1.08 tactical features
		else if ( token == "featureIndex" ) {
			if ( !ParseFeatureIndex( src ) ) { return false; }
		}
		else if ( token == "features" ) {
			if ( !ParseFeatures( src ) ) { return false; }
		}
		else {
			src.Error( "idAASFileLocal::Load: bad token \"%s\"", token.c_str() );
			return false;
		}
	}

	if ( !IsDummyFile( mapFileCRC ) ) {
		if ( vertices.Num() == 0 || edges.Num() == 0 || faces.Num() == 0 ) {
			// Retail 1.4.2 refuses these files the same way (Quake4.exe
			// 0x101d575e). When the only area is the reserved area 0, the file
			// is a finished compile that kept no navigation at all, not damage:
			// stock tram1b.aas32 and mcc_1.aas48 ship like that. Say so, so a
			// log reader does not chase a corrupt or half-loaded file.
			if ( areas.Num() <= 1 ) {
				common->Warning( "%s has no navigation areas (its compile kept none), so it is not loaded.", name.c_str() );
			} else {
				common->Warning( "error loading %s (invalid data).", name.c_str() );
			}
			return false;
		}

		if ( !ValidateReferences() ) {
			return false;
		}

		depth = MaxTreeDepth();
		if ( depth > MAX_AAS_TREE_DEPTH ) {
			src.Error( "idAASFileLocal::Load: tree depth = %d", depth );
			return false;
		}

		FinishAreas();
		ValidateTactical();

		common->Printf( "done.\n" );
	} else {
		FinishAreas();
		ValidateTactical();
	}

	return true;
}

/*
================
idAASFileLocal::ParseFromMemoryWorker

Detached worker parse of an AAS file buffer. Uses LEXFL_NOERRORS|LEXFL_NOWARNINGS
so workers never touch common/console/fileSystem; FinalizeParsedOnMainThread
emits exact console diagnostics on the main thread. A file the worker refuses
(damaged, out of date, or with special reachabilities) returns false, and
Load() parses it again on the main thread to report it.
buffer[length] must be '\0': idLexer::LoadMemory does not copy or end the
buffer, and the lexer stops only at a NUL.
================
*/
bool idAASFileLocal::ParseFromMemoryWorker( const idStr &fileName, const char *buffer, int length, unsigned int mapFileCRC, bool allowOldAAS, bool &outVersionMismatch, bool &outOfDate ) {
	// set for this parse only, on every return path
	struct workerParseScope_t {
		bool &	flag;
		explicit workerParseScope_t( bool &f ) : flag( f ) { flag = true; }
		~workerParseScope_t() { flag = false; }
	} workerParseScope( parsingOnWorker );

	outVersionMismatch = false;
	outOfDate = false;
	if ( buffer == NULL || length <= 0 ) {
		return false;
	}

	idLexer src( LEXFL_NOFATALERRORS | LEXFL_NOERRORS | LEXFL_NOWARNINGS | LEXFL_NOSTRINGESCAPECHARS | LEXFL_NOSTRINGCONCAT | LEXFL_ALLOWPATHNAMES );
	if ( !src.LoadMemory( buffer, length, fileName.c_str() ) ) {
		return false;
	}

	name = fileName;
	crc = mapFileCRC;

	idToken token;
	if ( !src.ExpectTokenString( AAS_FILEID ) ) {
		return false;
	}
	if ( !src.ReadToken( &token ) ) {
		return false;
	}
	version = token;
	if ( token != AAS_FILEVERSION ) {
		outVersionMismatch = true;
	}
	if ( !src.ExpectTokenType( TT_NUMBER, TT_INTEGER, &token ) ) {
		return false;
	}
	const unsigned int c = token.GetUnsignedLongValue();
	if ( mapFileCRC && c != mapFileCRC ) {
		outOfDate = true;
		if ( !allowOldAAS ) {
			return false;
		}
	}

	Clear();

	while ( 1 ) {
		if ( !src.ReadToken( &token ) ) {
			break;
		}

		if ( token == "settings" ) {
			if ( !settings.FromParser( src ) ) { return false; }
		}
		else if ( token == "planes" ) {
			if ( !ParsePlanes( src ) ) { return false; }
		}
		else if ( token == "vertices" ) {
			if ( !ParseVertices( src ) ) { return false; }
		}
		else if ( token == "edges" ) {
			if ( !ParseEdges( src ) ) { return false; }
		}
		else if ( token == "edgeIndex" ) {
			if ( !ParseIndex( src, edgeIndex, AAS_DUMMY_EDGE_INDEX ) ) { return false; }
		}
		else if ( token == "faces" ) {
			if ( !ParseFaces( src ) ) { return false; }
		}
		else if ( token == "faceIndex" ) {
			if ( !ParseIndex( src, faceIndex, AAS_DUMMY_FACE_INDEX ) ) { return false; }
		}
		else if ( token == "areas" ) {
			if ( !ParseAreas( src ) ) { return false; }
		}
		else if ( token == "nodes" ) {
			if ( !ParseNodes( src ) ) { return false; }
		}
		else if ( token == "portals" ) {
			if ( !ParsePortals( src ) ) { return false; }
		}
		else if ( token == "portalIndex" ) {
			if ( !ParseIndex( src, portalIndex, AAS_DUMMY_PORTAL_INDEX ) ) { return false; }
		}
		else if ( token == "clusters" ) {
			if ( !ParseClusters( src ) ) { return false; }
		}
		else if ( token == "featureIndex" ) {
			if ( !ParseFeatureIndex( src ) ) { return false; }
		}
		else if ( token == "features" ) {
			if ( !ParseFeatures( src ) ) { return false; }
		}
		else {
			return false;
		}
		if ( src.HadError() ) {
			return false;
		}
	}

	if ( src.HadError() ) {
		return false;
	}

	if ( !IsDummyFile( mapFileCRC ) ) {
		if ( vertices.Num() == 0 || edges.Num() == 0 || faces.Num() == 0 ) {
			return false;
		}
		// as Load() does, before the tree walk and FinishAreas() follow the
		// indexes; Load() then prints the problem
		int problemIndex = 0;
		if ( FindReferenceProblem( problemIndex ) != NULL ) {
			return false;
		}
		if ( MaxTreeDepth() > MAX_AAS_TREE_DEPTH ) {
			return false;
		}
		FinishAreas();
	} else {
		FinishAreas();
	}

	return true;
}

/*
================
idAASFileLocal::FinalizeParsedOnMainThread
================
*/
bool idAASFileLocal::FinalizeParsedOnMainThread( unsigned int mapFileCRC, bool versionMismatch, bool outOfDate, bool allowOldAAS ) {
	common->Printf( "[Load AAS]\n" );
	common->Printf( "loading %s\n", name.c_str() );
	console->SetAASFileOutOfDate( false );
	if ( versionMismatch ) {
		common->Warning( "AAS file '%s' has version %s instead of %s", name.c_str(), version.c_str(), AAS_FILEVERSION );
	}
	if ( outOfDate ) {
		common->Warning( "AAS file '%s' is out of date", name.c_str() );
		console->SetAASFileOutOfDate( true );
		if ( !allowOldAAS ) {
			return false;
		}
		common->Warning( "Using out of date AAS file anyway." );
	}
	if ( !IsDummyFile( mapFileCRC ) ) {
		if ( !ValidateReferences() ) {
			return false;
		}
		ValidateTactical();
		common->Printf( "done.\n" );
	} else {
		ValidateTactical();
	}
	return true;
}

/*
================
idAASFileLocal::MemorySize
================
*/
int idAASFileLocal::MemorySize( void ) const {
	size_t size;

	size = planeList.Size();
	size += vertices.Size();
	size += edges.Size();
	size += edgeIndex.Size();
	size += faces.Size();
	size += faceIndex.Size();
	size += areas.Size();
	size += nodes.Size();
	size += portals.Size();
	size += portalIndex.Size();
	size += clusters.Size();
	size += sizeof( idReachability_Walk ) * NumReachabilities();

	return idLib::SizeToInt( size, "idAASFileLocal::MemorySize" );
}

/*
================
idAASFileLocal::PrintInfo
================
*/
void idAASFileLocal::PrintInfo( void ) const {
	common->Printf( "%6d KB file size\n", MemorySize() >> 10 );
	common->Printf( "%6d areas\n", areas.Num() );
	common->Printf( "%6d max tree depth\n", MaxTreeDepth() );
	ReportRoutingEfficiency();
}

/*
================
idAASFileLocal::NumReachabilities
================
*/
int idAASFileLocal::NumReachabilities( void ) const {
	int i, num;
	idReachability *reach;

	num = 0;
	for ( i = 0; i < areas.Num(); i++ ) {
		for ( reach = areas[i].reach; reach; reach = reach->next ) {
			num++;
		}
	}
	return num;
}

/*
================
idAASFileLocal::ReportRoutingEfficiency
================
*/
void idAASFileLocal::ReportRoutingEfficiency( void ) const {
	int numReachableAreas, total, i, n;

	numReachableAreas = 0;
	total = 0;
	for ( i = 0; i < clusters.Num(); i++ ) {
		n = clusters[i].numReachableAreas;
		numReachableAreas += n;
		total += n * n;
	}
	total += numReachableAreas * portals.Num();

	common->Printf( "%6d reachable areas\n", numReachableAreas );
	common->Printf( "%6d reachabilities\n", NumReachabilities() );
	common->Printf( "%6d KB max routing cache\n", ( total * 3 ) >> 10 );
}

/*
================
idAASFileLocal::DeleteReachabilities
================
*/
void idAASFileLocal::DeleteReachabilities( void ) {
	int i;
	idReachability *reach, *nextReach;

	for ( i = 0; i < areas.Num(); i++ ) {
		for ( reach = areas[i].reach; reach; reach = nextReach ) {
			nextReach = reach->next;
			delete reach;
		}
		areas[i].reach = NULL;
		areas[i].rev_reach = NULL;
	}
}

/*
================
idAASFileLocal::DeleteClusters
================
*/
void idAASFileLocal::DeleteClusters( void ) {
	aasPortal_t portal;
	aasCluster_t cluster;

	portals.Clear();
	portalIndex.Clear();
	clusters.Clear();

	// first portal is a dummy
	memset( &portal, 0, sizeof( portal ) );
	portals.Append( portal );

	// first cluster is a dummy
	memset( &cluster, 0, sizeof( cluster ) );
	clusters.Append( cluster );
}
