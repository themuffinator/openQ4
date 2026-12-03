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

#ifndef __FILESYSTEM_H__
#define __FILESYSTEM_H__

#include <atomic>
#include <stdint.h>

/*
===============================================================================

	File System

	No stdio calls should be used by any part of the game, because of all sorts
	of directory and separator char issues. Throughout the game a forward slash
	should be used as a separator. The file system takes care of the conversion
	to an OS specific separator. The file system treats all file and directory
	names as case insensitive.

	The following cvars store paths used by the file system:

	"fs_basepath"		path to local install, read-only
	"fs_homepath"		user-writable home path root
	"fs_savepath"		path to config, save game, etc. files, read & write
	"fs_cdpath"			locked path to the executable current working directory

	The base path for file saving can be set to "fs_savepath" or "fs_cdpath".

===============================================================================
*/

static const ID_TIME_T		FILE_NOT_FOUND_TIMESTAMP	= static_cast<ID_TIME_T>( -1 );

/*
	Content stamps: the source identity generated caches compare.

	A loose file's content stamp is its modification time. A pk4 member has no
	usable time -- Timestamp() is 0 for every member -- so a cache built from it
	could never notice the member changing under the same name. Its content
	stamp instead folds the member's zip CRC-32 and uncompressed length, both
	from the pak's central directory, into a value below
	FILE_NOT_FOUND_TIMESTAMP. A content stamp identifies a source: compare it
	for equality only. FS_ContentStampOrderTime hands ordered staleness checks
	the 0 they have always seen for a pak file.
*/
inline ID_TIME_T FS_FoldContentIdentity( uint64_t identity ) {
	// Keep the result below -1 in whichever width ID_TIME_T has.
	identity = sizeof( ID_TIME_T ) >= sizeof( uint64_t )
		? ( identity & 0x3fffffffffffffffull )
		: ( ( identity ^ ( identity >> 32 ) ) & 0x3fffffffull );
	return -static_cast<ID_TIME_T>( identity ) - 2;
}

inline ID_TIME_T FS_PakMemberContentStamp( uint32_t crc, int length ) {
	return FS_FoldContentIdentity( ( static_cast<uint64_t>( static_cast<uint32_t>( length ) ) << 32 ) | crc );
}

inline bool FS_IsPakMemberContentStamp( ID_TIME_T stamp ) {
	return stamp < FILE_NOT_FOUND_TIMESTAMP;
}

// Whether a reload may keep what it loaded from a source stamped `loaded` when
// the search path now stamps it `current`. Loose files keep the "not newer"
// rule; a pk4 member's content stamp is an identity with no order, so any
// difference means another file (a campaign switch) or a changed one.
inline bool FS_SourceStampCurrent( ID_TIME_T current, ID_TIME_T loaded ) {
	if ( current == FILE_NOT_FOUND_TIMESTAMP ) {
		return true;
	}
	if ( FS_IsPakMemberContentStamp( current ) || FS_IsPakMemberContentStamp( loaded ) ) {
		return current == loaded;
	}
	return current <= loaded;
}

inline ID_TIME_T FS_ContentStampOrderTime( ID_TIME_T stamp ) {
	return FS_IsPakMemberContentStamp( stamp ) ? 0 : stamp;
}

// Accumulates the stamp of something built from several files (an image
// program, a cube map's faces), starting from 0. Loose-only inputs keep the
// newest time as before; once a pk4 member is involved the result hashes every
// part, so a change to any one of them changes it.
inline ID_TIME_T FS_CombineContentStamps( ID_TIME_T accumulated, ID_TIME_T stamp ) {
	if ( accumulated == 0 ) {
		return stamp;
	}
	if ( stamp == 0 ) {
		return accumulated;
	}
	if ( !FS_IsPakMemberContentStamp( accumulated ) && !FS_IsPakMemberContentStamp( stamp ) ) {
		return stamp > accumulated ? stamp : accumulated;
	}
	uint64_t mixed = static_cast<uint64_t>( accumulated ) * 0x9e3779b97f4a7c15ull ^ static_cast<uint64_t>( stamp );
	mixed ^= mixed >> 31;
	mixed *= 0xbf58476d1ce4e5b9ull;
	mixed ^= mixed >> 29;
	return FS_FoldContentIdentity( mixed );
}

static const int		MAX_PURE_PAKS				= 128;
static const int		MAX_OSPATH					= 256;
static const int		MAX_GAME_OS					= 6;

// modes for OpenFileByMode. used as bit mask internally
typedef enum {
	FS_READ		= 0,
	FS_WRITE	= 1,
	FS_APPEND	= 2
} fsMode_t;

typedef enum {
	PURE_OK,		// we are good to connect as-is
	PURE_RESTART,	// restart required
	PURE_MISSING,	// pak files missing on the client
	PURE_NODLL		// no DLL could be extracted
} fsPureReply_t;

typedef enum {
	DLTYPE_URL,
	DLTYPE_FILE
} dlType_t;

typedef enum {
	DL_WAIT,		// waiting in the list for beginning of the download
	DL_INPROGRESS,	// in progress
	DL_DONE,		// download completed, success
	DL_ABORTING,	// this one can be set during a download, it will force the next progress callback to abort - then will go to DL_FAILED
	DL_FAILED
} dlStatus_t;

typedef enum {
	FIND_NO,
	FIND_YES,
	FIND_ADDON
} findFile_t;

// Where the file a read would open comes from (idFileSystem::GetFileOrigin).
typedef enum {
	FS_FILE_ORIGIN_NOT_FOUND,
	FS_FILE_ORIGIN_SHIPPED,		// a verified retail Quake 4 PK4 or one of openQ4's own packs
	FS_FILE_ORIGIN_ADDED		// anything else: a loose file, a mod's or texture pack's PK4
} fsFileOrigin_t;

// Typed scheduling records used by the learned, per-map preload manifest.
// These values are part of the engine/game and renderer-module ABI; append new
// values instead of reordering existing ones.
typedef enum {
	LEVEL_LOAD_RESOURCE_RENDER_MODEL = 1,
	LEVEL_LOAD_RESOURCE_IMAGE,
	LEVEL_LOAD_RESOURCE_ANIMATION,
	LEVEL_LOAD_RESOURCE_SOUND,
	LEVEL_LOAD_RESOURCE_COLLISION,
	LEVEL_LOAD_RESOURCE_WORLD,
	LEVEL_LOAD_RESOURCE_MATERIAL,
	LEVEL_LOAD_RESOURCE_GUI,
	LEVEL_LOAD_RESOURCE_EFFECT,
	LEVEL_LOAD_RESOURCE_SKIN,
	LEVEL_LOAD_RESOURCE_DECL,
	LEVEL_LOAD_RESOURCE_RAW
} levelLoadResourceType_t;

// Append new values; the existing ones cross the module boundary.
typedef enum {
	GENERATED_CACHE_RENDER_MODEL = 1,
	GENERATED_CACHE_RENDER_WORLD,
	GENERATED_CACHE_COLLISION_MODEL,
	// The game module's generated/animations cache. The game reads and writes
	// it in its own format; the filesystem only answers whether it may be read.
	GENERATED_CACHE_ANIMATION
} generatedCacheKind_t;

typedef struct urlDownload_s {
	idStr				url;
	char				dlerror[ MAX_STRING_CHARS ];
	int					expectedSize;	// immutable transfer limit; zero permits an unrestricted download
	std::atomic<int>	dltotal;
	std::atomic<int>	dlnow;
	std::atomic<int>	dlstatus;
	std::atomic<dlStatus_t> status;
} urlDownload_t;

typedef struct fileDownload_s {
	int					position;
	int					length;
	void *				buffer;
} fileDownload_t;

typedef struct backgroundDownload_s {
	struct backgroundDownload_s	*next;	// set by the fileSystem
	dlType_t			opcode;
	idFile *			f;
	fileDownload_t		file;
	urlDownload_t		url;
	std::atomic<bool>	completed;
} backgroundDownload_t;

// file list for directory listings
class idFileList {
	friend class idFileSystemLocal;
public:
	const char *			GetBasePath( void ) const { return basePath; }
	int						GetNumFiles( void ) const { return list.Num(); }
	const char *			GetFile( int index ) const { return list[index]; }
	const idStrList &		GetList( void ) const { return list; }

private:
	idStr					basePath;
	idStrList				list;
};

// A built-in campaign is content, not a separately loaded game module.
// "ready" checks the campaign's compiled maps and defining scripts/decls;
// it does not certify the completeness of an unfinished third-party release.
struct idCampaignContentInfo {
    bool present = false;
    bool ready = false;
    idStr missing;
};

// mod list
struct idModInfo {
	idStr					directory;
	idStr					displayName;
	idStr					version;
	idStr					releaseDate;
	idStr					website;
	idStr					author;
	idStr					requiredopenQ4Version;
	// mod.json "campaign": "awakening" when the mod plays only over The
	// Awakening, "quake4" when only over Quake 4; empty when it plays over either.
	idStr					campaign;
	idStr					listLabel;
};

class idModList {
	friend class idFileSystemLocal;
public:
	int						GetNumMods( void ) const { return mods.Num(); }
	const char *			GetMod( int index ) const { return mods[index].directory.c_str(); }
	const char *			GetDescription( int index ) const { return mods[index].listLabel.c_str(); }
	const char *			GetDisplayName( int index ) const { return mods[index].displayName.c_str(); }
	const char *			GetVersion( int index ) const { return mods[index].version.c_str(); }
	const char *			GetReleaseDate( int index ) const { return mods[index].releaseDate.c_str(); }
	const char *			GetWebsite( int index ) const { return mods[index].website.c_str(); }
	const char *			GetAuthor( int index ) const { return mods[index].author.c_str(); }
	const char *			GetRequiredopenQ4Version( int index ) const { return mods[index].requiredopenQ4Version.c_str(); }
	const idModInfo &		GetInfo( int index ) const { return mods[index]; }

private:
	idList<idModInfo>		mods;
};

class idFileSystem {
public:
	virtual					~idFileSystem() {}
							// Initializes the file system.
	virtual void			Init( void ) = 0;
							// Restarts the file system.
	virtual void			Restart( void ) = 0;
							// Shutdown the file system.
	virtual void			Shutdown( bool reloading ) = 0;
							// Returns true if the file system is initialized.
	virtual bool			IsInitialized( void ) const = 0;
							// Returns true if we are doing an fs_copyfiles.
	virtual bool			PerformingCopyFiles( void ) const = 0;
							// Returns a list of mods found along with descriptions
							// 'mods' contains the directory names to be passed to fs_game
							// 'descriptions' contains a free form string to be used in the UI
	virtual idModList *		ListMods( void ) = 0;
	virtual bool			GetModInfo( const char *modDir, idModInfo &modInfo, idStr *reason = NULL ) = 0;
							// Frees the given mod list
	virtual void			FreeModList( idModList *modList ) = 0;
							// Lists files with the given extension in the given directory.
							// Directory should not have either a leading or trailing '/'
							// The returned files will not include any directories or '/' unless fullRelativePath is set.
							// The extension must include a leading dot and may not contain wildcards.
							// If extension is "/", only subdirectories will be returned.
	virtual idFileList *	ListFiles( const char *relativePath, const char *extension, bool sort = false, bool fullRelativePath = false, const char* gamedir = NULL ) = 0;
							// Lists files in the given directory and all subdirectories with the given extension.
							// Directory should not have either a leading or trailing '/'
							// The returned files include a full relative path.
							// The extension must include a leading dot and may not contain wildcards.
	virtual idFileList *	ListFilesTree( const char *relativePath, const char *extension, bool sort = false, const char* gamedir = NULL ) = 0;
							// Frees the given file list.
	virtual void			FreeFileList( idFileList *fileList ) = 0;
							// Lists retail zpak_<language>.pk4 language packs that are available from q4base search paths.
	virtual void			ListAvailableLanguagePacks( idStrList &languages ) = 0;
							// Converts a relative path to a full OS path.
	virtual const char *	OSPathToRelativePath( const char *OSPath ) = 0;
							// Converts a full OS path to a relative path.
	virtual const char *	RelativePathToOSPath( const char *relativePath, const char *basePath = "fs_cdpath" ) = 0;
							// Builds a full OS path from the given components.
	virtual const char *	BuildOSPath( const char *base, const char *game, const char *relativePath ) = 0;
							// Creates the given OS path for as far as it doesn't exist already.
	virtual void			CreateOSPath( const char *OSPath ) = 0;
							// Returns true if a file is in a pak file.
	virtual bool			FileIsInPAK( const char *relativePath ) = 0;
							// Returns a space separated string containing the checksums of all referenced pak files.
							// will call SetPureServerChecksums internally to restrict itself
	virtual void			UpdatePureServerChecksums( void ) = 0;
							// setup the mapping of OS -> game pak checksum
	virtual bool			UpdateGamePakChecksums( void ) = 0;
							// 0-terminated list of pak checksums
							// if pureChecksums[ 0 ] == 0, all data sources will be allowed
							// otherwise, only pak files that match one of the checksums will be checked for files
							// with the sole exception of .cfg files.
							// the function tries to configure pure mode from the paks already referenced and this new list
							// it returns wether the switch was successfull, and sets the missing checksums
							// the process is verbosive when fs_debug 1
							// after PURE_OK, the caller must honour TakePureImageCacheEviction
	virtual fsPureReply_t	SetPureServerChecksums( const int pureChecksums[ MAX_PURE_PAKS ], int gamePakChecksum, int missingChecksums[ MAX_PURE_PAKS ], int *missingGamePakChecksum ) = 0;
							// fills a 0-terminated list of pak checksums for a client
							// if OS is -1, give the current game pak checksum. if >= 0, lookup the game pak table (server only)
	virtual void			GetPureServerChecksums( int checksums[ MAX_PURE_PAKS ], int OS, int *gamePakChecksum ) = 0;
							// before doing a restart, force the pure list and the search order
							// if the given checksum list can't be completely processed and set, will error out
	virtual void			SetRestartChecksums( const int pureChecksums[ MAX_PURE_PAKS ], int gamePakChecksum ) = 0;
							// equivalent to calling SetPureServerChecksums with an empty list
	virtual	void			ClearPureChecksums( void ) = 0;
							// get a mask of supported OSes. if not pure, returns -1
	virtual int				GetOSMask( void ) = 0;
							// Reads a complete file.
							// Returns the length of the file, or -1 on failure.
							// A null buffer will just return the file length without loading.
							// A null timestamp will be ignored.
							// As a quick check for existance. -1 length == not present.
							// A 0 byte will always be appended at the end, so string ops are safe.
							// The buffer should be considered read-only, because it may be cached for other uses.
	virtual int				ReadFile( const char *relativePath, void **buffer, ID_TIME_T *timestamp = NULL ) = 0;
							// ReadFile, reporting the file's content stamp (see FS_PakMemberContentStamp)
							// instead of its timestamp. For generated-cache source identities.
	virtual int				ReadFileContentStamp( const char *relativePath, void **buffer, ID_TIME_T *contentStamp ) = 0;
							// Frees the memory allocated by ReadFile.
	virtual void			FreeFile( void *buffer ) = 0;
							// Relative mutation paths must be non-empty portable qpaths using '/' separators.
							// Rooted paths, dot/empty segments, OS volume syntax, and platform filename aliases are rejected.
							// Use the Explicit/OSPath APIs only when a fully qualified OS path is intentionally required.
							// Writes a complete file, will create any needed subdirectories.
							// Returns the length of the file, or -1 on failure.
	virtual int				WriteFile( const char *relativePath, const void *buffer, int size, const char *basePath = "fs_savepath" ) = 0;
							// Atomically replaces finalRelativePath with a fully written staged file.
							// Both names are validated qpaths under the same writable root.  On failure
							// the previous final file is left unchanged whenever the host OS permits.
	virtual bool			PromoteFile( const char *stagedRelativePath, const char *finalRelativePath,
								const char *basePath = "fs_savepath" ) = 0;
							// Removes one validated qpath from exactly the selected writable root.
							// Returns true when the file was removed or was already absent.
	virtual bool			RemoveFileChecked( const char *relativePath,
								const char *basePath = "fs_savepath" ) = 0;

							// Removes the given file.
	virtual void			RemoveFile( const char *relativePath, const char *basePath = "fs_savepath" ) = 0;
							// Removes the given explicit OS file and returns the OS remove result.
	virtual int				RemoveExplicitFile( const char *OSPath ) = 0;

							// mekberg: is file loading allowed?
	virtual void			SetIsFileLoadingAllowed(bool mode) = 0;
	virtual bool			GetIsFileLoadingAllowed() const { return false; }
	virtual void			SetAssetLogName( const char *logName ) {}
	virtual void			WriteAssetLog() {}
	virtual void			ClearAssetLog() {}
	virtual const char *	GetAssetLogName() { return ""; }
	virtual idFile *		GetNewFileMemory( void ) = 0;
	virtual idFile *		GetNewFilePermanent( void ) = 0;
							// Opens a file for reading.
	virtual idFile *		OpenFileRead( const char *relativePath, bool allowCopyFiles = true, const char* gamedir = NULL ) = 0;
							// Opens a file for reading from pak files only.
	virtual idFile *		OpenFileReadFromPak( const char *relativePath, bool allowCopyFiles = true, const char* gamedir = NULL ) = 0;
							// Opens a file for writing, will create any needed subdirectories.
	virtual idFile *		OpenFileWrite( const char *relativePath, const char *basePath = "fs_savepath" ) = 0;
							// Opens a file for writing at the end.
	virtual idFile *		OpenFileAppend( const char *filename, bool sync = false, const char *basePath = "fs_basepath" ) = 0;
							// Opens a file for reading, writing, or appending depending on the value of mode.
	virtual idFile *		OpenFileByMode( const char *relativePath, fsMode_t mode ) = 0;
							// Opens a file for reading from a full OS path.
	virtual idFile *		OpenExplicitFileRead( const char *OSPath ) = 0;
							// Opens a file for writing to a full OS path.
	virtual idFile *		OpenExplicitFileWrite( const char *OSPath ) = 0;
							// Closes a file.
	virtual void			CloseFile( idFile *f ) = 0;
							// Returns immediately, performing the read from a background thread.
	virtual void			BackgroundDownload( backgroundDownload_t *bgl ) = 0;
							// resets the bytes read counter
	virtual void			ResetReadCount( void ) = 0;
							// retrieves the current read count
	virtual int				GetReadCount( void ) = 0;
							// adds to the read count
	virtual void			AddToReadCount( int c ) = 0;
							// look for a dynamic module
	virtual void			FindDLL( const char *basename, char dllPath[ MAX_OSPATH ], bool updateChecksum ) = 0;
							// case sensitive filesystems use an internal directory cache
							// the cache is cleared when calling OpenFileWrite and RemoveFile
							// in some cases you may need to use this directly
	virtual void			ClearDirCache( void ) = 0;

							// is D3XP installed? even if not running it atm
	virtual bool			HasD3XP( void ) = 0;
							// are we using D3XP content ( through a real d3xp run or through a double mod )
	virtual bool			RunningD3XP( void ) = 0;

							// don't use for large copies - allocates a single memory block for the copy
	virtual void			CopyFile( const char *fromOSPath, const char *toOSPath ) = 0;

							// lookup a relative path, return the size or 0 if not found
	virtual int				ValidateDownloadPakForChecksum( int checksum, char path[ MAX_STRING_CHARS ], bool isGamePak ) = 0;

	virtual idFile *		MakeTemporaryFile( void ) = 0;

							// make downloaded pak files known so pure negociation works next time
	virtual int				AddZipFile( const char *path ) = 0;

							// look for a file in the loaded paks or the addon paks
							// if the file is found in addons, FS's internal structures are ready for a reloadEngine
	virtual findFile_t		FindFile( const char *path, bool scheduleAddons = false ) = 0;

							// get map/addon decls and take into account addon paks that are not on the search list
							// the decl 'name' is in the "path" entry of the dict
	virtual int				GetNumMaps() = 0;
	virtual const idDict *	GetMapDecl( int i ) = 0;
	virtual void			FindMapScreenshot( const char *path, char *buf, int len ) = 0;

							// ignore case and seperator char distinctions
	virtual bool			FilenameCompare( const char *s1, const char *s2 ) const = 0;

	virtual bool			InProductionMode() = 0;

	// Milestone B extensions are append-only at the end of the shared
	// engine/game vtable.  Older game modules retain the complete historical
	// prefix, while API v44 modules can opt into these coordinator services.
	virtual void			BeginLevelLoadCache( const char *mapKey, const char *gameMode,
								const char *entityFilter, const char *settingsKey ) = 0;
	virtual void			FinishLevelLoadCache( bool successful ) = 0;
	virtual void			CancelLevelLoadCache( void ) = 0;
	virtual void			RecordLevelLoadResource( levelLoadResourceType_t type,
								const char *name, const char *options = "",
								unsigned int flags = 0, unsigned int priority = 1 ) = 0;
	virtual idFile *		OpenGeneratedCacheRead( generatedCacheKind_t kind,
								const char *sourcePath, unsigned int parserVersion,
								const char *settingsKey = "" ) = 0;
	virtual bool			WriteGeneratedCache( generatedCacheKind_t kind,
								const char *sourcePath, unsigned int parserVersion,
								const char *settingsKey, const void *payload,
								unsigned int payloadBytes ) = 0;
	virtual void			DiscardGeneratedCache( generatedCacheKind_t kind,
								const char *sourcePath, unsigned int parserVersion,
								const char *settingsKey = "" ) = 0;
	virtual idCampaignContentInfo GetAwakeningContentInfo() = 0;
	virtual const char *GetActiveGameDir() const = 0;
	// Appended for RENDER_API_VERSION 23: whether OpenGeneratedCacheRead can
	// return, or WriteGeneratedCache store, a cache of this kind right now.
	// Owners ask before decoding or encoding a payload, so a disabled cache
	// costs a cvar check instead of a serialization that is thrown away.
	// No generated cache is read while a pure lock or fs_restrict holds, and a
	// resident decoded from one before then is re-derived from its source at
	// the next level load once reads return false (see
	// idFileSystemLocal::GeneratedCacheReadsRefused).
	virtual bool			GeneratedCacheReadsEnabled( generatedCacheKind_t kind ) const = 0;
	virtual bool			GeneratedCacheWritesEnabled( generatedCacheKind_t kind ) const = 0;
	// Appended for RENDER_API_VERSION 33. Reading a generated/images cache
	// entry, or an expanded loading background an older build left under the
	// save path, from a directory does not make a pure lock restart the engine; a
	// SetPureServerChecksums that returns PURE_OK with the lock taken over such
	// reads leaves this pending instead. It returns true once, and the caller
	// must then call renderSystem->ReloadGeneratedCacheImages() or, if that
	// fails, restart as for PURE_RESTART. Both stay unreadable while pure.
	virtual bool			TakePureImageCacheEviction( void ) = 0;
	// Appended for RENDER_API_VERSION 36. Whether the file a read of
	// relativePath would open ships with the game: a member of a retail
	// Quake 4 PK4 whose checksum matches, or of one of openQ4's own packs.
	// Quake 4's precomputed image-program results are only valid while every
	// input still comes from there.
	virtual fsFileOrigin_t	GetFileOrigin( const char *relativePath ) = 0;
};

extern idFileSystem *		fileSystem;

// Whether The Awakening's content is mounted: as the game (fs_game q4xbase) or
// as the base beneath a single-player mod (fs_game <mod>, fs_game_base
// q4xbase). The filesystem sets the read-only
// fs_awakeningActive each time it starts, so this answers for the search path in
// use, never for a pending fs_game change, and the engine, game and renderer
// modules all ask it the same way. GetActiveGameDir() still names the directory
// written to, which is the mod's when one runs.
ID_INLINE bool FS_AwakeningActive( void ) {
	return cvarSystem != NULL && cvarSystem->GetCVarBool( "fs_awakeningActive" );
}

// openQ4 MP-26: multiplayer never mounts The Awakening, with one exception:
// Horde over The Awakening. A server hosting Horde with si_hordeAwakening, and
// a client following such a server (net_serverAwakening, set by spawnServer and
// at connect in framework/async/AsyncClient.cpp), run with The Awakening as the
// game (fs_game q4xbase, openQ4's runtime beneath it, as its campaign does), so
// server and clients share its decls and packs.
ID_INLINE bool FS_MultiplayerAwakeningAllowed( void ) {
	if ( cvarSystem == NULL ) {
		return false;
	}
	if ( cvarSystem->GetCVarBool( "net_serverAwakening" ) ) {
		return true;
	}
	return !idStr::Icmp( cvarSystem->GetCVarString( "si_gameType" ), "Horde" ) && cvarSystem->GetCVarBool( "si_hordeAwakening" );
}

// Reports a missing or mismatched client-only openQ4 content pack that
// filesystem startup found, now that the string tables can localize it. Call
// once after the startup language load; later filesystem restarts report such
// a failure at once.
void						FS_RaiseDeferredContentPackFailure( void );

// openQ4 MP-22: every pack on the search path as "<game dir>/<pack>:<checksum>",
// in search order, for a demo to record what its game data came from.
void						FS_ListLoadedPacks( idStrList &entries );
// openQ4 MP-22: the checksum and game directory of the pak relativePath resolves to;
// false when no pak holds it
bool						FS_FilePack( const char *relativePath, int &checksum, idStr &gameDir );
// Verify a downloaded pk4's checksum before mounting it on searchPaths so a
// mismatched download is closed and unmounted immediately and can be deleted.
int							FS_AddVerifiedZipFile( const char *path, int expectedChecksum );

/*
================================================
idFileLocal is a FileStream wrapper that automatically closes a file when the
class variable goes out of scope. Note that the pointer passed in to the constructor can be for
any type of File Stream that ultimately inherits from idFile, and that this is not actually a
SmartPointer, as it does not keep a reference count.
================================================
*/
class idFileLocal {
public:
	// Constructor that accepts and stores the file pointer.
	idFileLocal(idFile* _file) : file(_file) {
	}

	// Destructor that will destroy (close) the file when this wrapper class goes out of scope.
	~idFileLocal() {
		if(file != NULL)
			fileSystem->CloseFile(file);
	}

	// Cast to a file pointer.
	operator idFile* () const {
		return file;
	}

	// Member access operator for treating the wrapper as if it were the file, itself.
	idFile* operator -> () const {
		return file;
	}

protected:
	idFile* file;	// The managed file pointer.
};


#endif /* !__FILESYSTEM_H__ */
