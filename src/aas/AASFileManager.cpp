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

/*
===============================================================================

	AAS File Manager

===============================================================================
*/

class idAASFileManagerLocal : public idAASFileManager {
public:
	virtual						~idAASFileManagerLocal( void ) {}

	virtual idAASFile *			LoadAAS( const char *fileName, unsigned int mapFileCRC );
	virtual void				LoadAASBatch( const char * const *fileNames, int count, unsigned int mapFileCRC, idAASFile **outFiles );
	virtual void				FreeAAS( idAASFile *file );
};

idAASFileManagerLocal			AASFileManagerLocal;
idAASFileManager *				AASFileManager = &AASFileManagerLocal;


/*
================
idAASFileManagerLocal::LoadAAS
================
*/
idAASFile *idAASFileManagerLocal::LoadAAS( const char *fileName, unsigned int mapFileCRC ) {
	idAASFileLocal *file = new idAASFileLocal();
	if ( !file->Load( fileName, mapFileCRC ) ) {
		delete file;
		return NULL;
	}
	return file;
}

/*
================
idAASFileManagerLocal::LoadAASBatch
================
*/
void idAASFileManagerLocal::LoadAASBatch( const char * const *fileNames, int count, unsigned int mapFileCRC, idAASFile **outFiles ) {
	if ( count <= 0 || fileNames == NULL || outFiles == NULL ) {
		return;
	}
	for ( int i = 0; i < count; i++ ) {
		outFiles[ i ] = NULL;
	}
	if ( count == 1 || common->GetParallelWorkerCount() <= 0 ) {
		for ( int i = 0; i < count; i++ ) {
			if ( fileNames[ i ] != NULL && fileNames[ i ][ 0 ] != '\0' ) {
				outFiles[ i ] = LoadAAS( fileNames[ i ], mapFileCRC );
			}
		}
		return;
	}

	struct aasBatchJob_t {
		int					index = 0;
		idStr				fileName;
		idFile *			fp = NULL;
		int					length = 0;
		idAASFileLocal *	aas = NULL;
		bool				parsedOk = false;
		bool				versionMismatch = false;
		bool				outOfDate = false;
	};

	const bool allowOldAAS = cvarSystem->GetCVarBool( "ai_allowOldAAS" );
	std::vector<aasBatchJob_t> jobs;
	jobs.reserve( static_cast<size_t>( count ) );

	for ( int i = 0; i < count; i++ ) {
		if ( fileNames[ i ] == NULL || fileNames[ i ][ 0 ] == '\0' ) {
			continue;
		}
		idFile *fp = fileSystem->OpenFileRead( fileNames[ i ] );
		if ( fp == NULL ) {
			continue;
		}
		const int len = fp->Length();
		if ( len <= 0 || len > ( 128 << 20 ) ) {
			fileSystem->CloseFile( fp );
			continue;
		}
		jobs.emplace_back();
		aasBatchJob_t &job = jobs.back();
		job.index = i;
		job.fileName = fileNames[ i ];
		job.fp = fp;
		job.length = len;
		job.aas = new idAASFileLocal();
	}

	if ( !jobs.empty() ) {
		struct aasWorkerCtx_t {
			aasBatchJob_t *	jobs;
			unsigned int	mapFileCRC;
			bool			allowOldAAS;
		};
		aasWorkerCtx_t ctx = { jobs.data(), mapFileCRC, allowOldAAS };
		try {
			common->RunParallelFor( static_cast<int>( jobs.size() ), []( int idx, void *userData ) {
				aasWorkerCtx_t *c = static_cast<aasWorkerCtx_t *>( userData );
				aasBatchJob_t &job = c->jobs[ idx ];
				// one byte more than the file, left '\0': idLexer::LoadMemory does
				// not copy the buffer and the lexer stops only at a NUL
				std::vector<char> buf( static_cast<size_t>( job.length ) + 1, '\0' );
				if ( job.fp->Read( buf.data(), job.length ) == job.length ) {
					job.parsedOk = job.aas->ParseFromMemoryWorker(
						job.fileName, buf.data(), job.length, c->mapFileCRC, c->allowOldAAS,
						job.versionMismatch, job.outOfDate );
				}
			}, &ctx, 1, true );
		} catch ( ... ) {
			// a failed job raises its error once every worker has stopped
			for ( aasBatchJob_t &job : jobs ) {
				fileSystem->CloseFile( job.fp );
				job.fp = NULL;
				delete job.aas;
				job.aas = NULL;
			}
			throw;
		}
	}

	size_t jobCursor = 0;
	for ( int i = 0; i < count; i++ ) {
		if ( jobCursor < jobs.size() && jobs[ jobCursor ].index == i ) {
			aasBatchJob_t &job = jobs[ jobCursor++ ];
			fileSystem->CloseFile( job.fp );
			job.fp = NULL;
			if ( job.parsedOk ) {
				if ( job.aas->FinalizeParsedOnMainThread( mapFileCRC, job.versionMismatch, job.outOfDate, allowOldAAS ) ) {
					outFiles[ i ] = job.aas;
				} else {
					// Finalize printed the banner and the reason, as Load() would
					delete job.aas;
				}
			} else {
				delete job.aas;
				// The worker refused the file (damaged, out of date, or holding
				// what only the main thread may parse): the canonical Load()
				// prints the exact original diagnostics.
				common->DPrintf( "LoadAASBatch: %s was not parsed on a worker; loading it on the main thread\n", fileNames[ i ] );
				outFiles[ i ] = LoadAAS( fileNames[ i ], mapFileCRC );
			}
		} else if ( fileNames[ i ] != NULL && fileNames[ i ][ 0 ] != '\0' ) {
			// File could not be opened: run LoadAAS so "[Load AAS] loading ..." logs match.
			outFiles[ i ] = LoadAAS( fileNames[ i ], mapFileCRC );
		}
	}
}

/*
================
idAASFileManagerLocal::FreeAAS
================
*/
void idAASFileManagerLocal::FreeAAS( idAASFile *file ) {
	delete file;
}
