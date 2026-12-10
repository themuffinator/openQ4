#include "Unzip.h"

#include <atomic>
#include <limits>
#include <mutex>
#include <new>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#if defined( _WIN32 )
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <io.h>
#else
#  include <sys/mman.h>
#  include <unistd.h>
#endif

/* unzip.c / Unzip.cpp -- IO for uncompressing .zip / .pk4 (ZIP32 & ZIP64)
   archives using zlib-ng.

   Originally based on unzip 0.15 beta (Copyright (C) 1998 Gilles Vollant),
   substantially modernized in openQ4 with 64-bit stdio I/O, full ZIP64
   (APPNOTE 6.3.x) support, overflow-safe bounds checks, per-pack read-handle
   pooling, and zlib-ng native inflate/CRC-32.

   Condition of use and distribution are the same as zlib:

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/

/* Inflate and CRC-32 come from zlib-ng (subprojects/zlib-ng.wrap); this file
 * used to embed the zlib 1.1.3 sources for them. */
#include <zlib-ng.h>

#if !defined(unix) && !defined(CASESENSITIVITYDEFAULT_YES) && \
                      !defined(CASESENSITIVITYDEFAULT_NO)
#define CASESENSITIVITYDEFAULT_NO
#endif

#ifndef UNZ_BUFSIZE
#define UNZ_BUFSIZE (65536u)
#endif

#ifndef UNZ_MAXFILENAMEINZIP
#define UNZ_MAXFILENAMEINZIP (2048u)
#endif

#ifndef ALLOC
# define ALLOC(size) (Mem_Alloc(size))
#endif
#ifndef TRYFREE
# define TRYFREE(p) {if (p) Mem_Free(p);}
#endif

#define SIZECENTRALDIRITEM     (0x2eu)
#define SIZEZIPLOCALHEADER     (0x1eu)
#define SIZEEOCD32             (0x16u)
#define SIZEZIP64LOCATOR       (0x14u)
#define SIZEZIP64EOCD_MIN      (0x38u)
#define SIZEZIP64EOCD_BODY_MIN (0x2cu)

#define ZIP_SIG_LOCAL_HEADER   (0x04034b50u)
#define ZIP_SIG_CENTRAL_HEADER (0x02014b50u)
#define ZIP_SIG_EOCD32         (0x06054b50u)
#define ZIP_SIG_ZIP64_EOCD     (0x06064b50u)
#define ZIP_SIG_ZIP64_LOCATOR  (0x07064b50u)
#define ZIP_EXTRA_ZIP64_ID     (0x0001u)

#define BUFREADCOMMENT         (0x400u)

static_assert( std::is_trivially_copyable<unz_s>::value, "unz_s must stay trivially copyable for unzReOpen" );

/* ===========================================================================
   Portable 64-bit stdio helpers
*/
static bool unzlocal_Seek64( FILE *fin, uint64_t offset )
{
	if ( fin == NULL || offset > static_cast<uint64_t>( INT64_MAX ) ) {
		return false;
	}
#if defined( _WIN32 )
	return _fseeki64( fin, static_cast<__int64>( offset ), SEEK_SET ) == 0;
#else
	return fseeko( fin, static_cast<off_t>( offset ), SEEK_SET ) == 0;
#endif
}

static bool unzlocal_SeekCur64( FILE *fin, uint64_t delta )
{
	if ( fin == NULL || delta > static_cast<uint64_t>( INT64_MAX ) ) {
		return false;
	}
#if defined( _WIN32 )
	return _fseeki64( fin, static_cast<__int64>( delta ), SEEK_CUR ) == 0;
#else
	return fseeko( fin, static_cast<off_t>( delta ), SEEK_CUR ) == 0;
#endif
}

static bool unzlocal_FileSize64( FILE *fin, uint64_t &sizeOut )
{
	sizeOut = 0;
	if ( fin == NULL ) {
		return false;
	}
#if defined( _WIN32 )
	if ( _fseeki64( fin, 0, SEEK_END ) != 0 ) {
		return false;
	}
	const __int64 endPos = _ftelli64( fin );
	if ( endPos < 0 ) {
		return false;
	}
	sizeOut = static_cast<uint64_t>( endPos );
	return true;
#else
	if ( fseeko( fin, 0, SEEK_END ) != 0 ) {
		return false;
	}
	const off_t endPos = ftello( fin );
	if ( endPos < 0 ) {
		return false;
	}
	sizeOut = static_cast<uint64_t>( endPos );
	return true;
#endif
}

static bool unzlocal_CheckedAdd64( uint64_t a, uint64_t b, uint64_t &sumOut )
{
	if ( b > UINT64_MAX - a ) {
		sumOut = 0;
		return false;
	}
	sumOut = a + b;
	return true;
}

/* ===========================================================================
   Unsigned byte-wise little-endian scalar readers
*/
static int unzlocal_getShort( FILE *fin, uint16_t *pX )
{
	uint8_t bytes[2];
	if ( fread( bytes, 1, sizeof( bytes ), fin ) != sizeof( bytes ) ) {
		*pX = 0;
		return ferror( fin ) ? UNZ_ERRNO : UNZ_EOF;
	}

	const uint16_t value = static_cast<uint16_t>( bytes[0] ) |
		( static_cast<uint16_t>( bytes[1] ) << 8 );
	*pX = value;
	return UNZ_OK;
}

static int unzlocal_getLong( FILE *fin, uint32_t *pX )
{
	uint8_t bytes[4];
	if ( fread( bytes, 1, sizeof( bytes ), fin ) != sizeof( bytes ) ) {
		*pX = 0;
		return ferror( fin ) ? UNZ_ERRNO : UNZ_EOF;
	}

	const uint32_t value = static_cast<uint32_t>( bytes[0] ) |
		( static_cast<uint32_t>( bytes[1] ) << 8 ) |
		( static_cast<uint32_t>( bytes[2] ) << 16 ) |
		( static_cast<uint32_t>( bytes[3] ) << 24 );
	*pX = value;
	return UNZ_OK;
}

static int unzlocal_getLong64( FILE *fin, uint64_t *pX )
{
	uint8_t bytes[8];
	if ( fread( bytes, 1, sizeof( bytes ), fin ) != sizeof( bytes ) ) {
		*pX = 0;
		return ferror( fin ) ? UNZ_ERRNO : UNZ_EOF;
	}

	const uint64_t value = static_cast<uint64_t>( bytes[0] ) |
		( static_cast<uint64_t>( bytes[1] ) << 8 ) |
		( static_cast<uint64_t>( bytes[2] ) << 16 ) |
		( static_cast<uint64_t>( bytes[3] ) << 24 ) |
		( static_cast<uint64_t>( bytes[4] ) << 32 ) |
		( static_cast<uint64_t>( bytes[5] ) << 40 ) |
		( static_cast<uint64_t>( bytes[6] ) << 48 ) |
		( static_cast<uint64_t>( bytes[7] ) << 56 );
	*pX = value;
	return UNZ_OK;
}

static uint16_t unzlocal_DecodeLE16( const uint8_t *p )
{
	return static_cast<uint16_t>( p[0] ) |
		( static_cast<uint16_t>( p[1] ) << 8 );
}

static uint32_t unzlocal_DecodeLE32( const uint8_t *p )
{
	return static_cast<uint32_t>( p[0] ) |
		( static_cast<uint32_t>( p[1] ) << 8 ) |
		( static_cast<uint32_t>( p[2] ) << 16 ) |
		( static_cast<uint32_t>( p[3] ) << 24 );
}

static uint64_t unzlocal_DecodeLE64( const uint8_t *p )
{
	return static_cast<uint64_t>( p[0] ) |
		( static_cast<uint64_t>( p[1] ) << 8 ) |
		( static_cast<uint64_t>( p[2] ) << 16 ) |
		( static_cast<uint64_t>( p[3] ) << 24 ) |
		( static_cast<uint64_t>( p[4] ) << 32 ) |
		( static_cast<uint64_t>( p[5] ) << 40 ) |
		( static_cast<uint64_t>( p[6] ) << 48 ) |
		( static_cast<uint64_t>( p[7] ) << 56 );
}

static bool unzlocal_ParseZip64CentralExtra(
	const uint8_t *extra,
	size_t extraSize,
	bool needUncomp,
	bool needComp,
	bool needOffset,
	bool needDisk,
	uint64_t &uncompSize,
	uint64_t &compSize,
	uint64_t &localOffset,
	uint32_t &diskStart )
{
	const size_t requiredBytes =
		( needUncomp ? 8u : 0u ) +
		( needComp ? 8u : 0u ) +
		( needOffset ? 8u : 0u ) +
		( needDisk ? 4u : 0u );
	if ( requiredBytes == 0 ) {
		return true;
	}

	size_t pos = 0;
	while ( pos + 4u <= extraSize ) {
		const uint16_t headerId = unzlocal_DecodeLE16( extra + pos );
		const uint16_t dataSize = unzlocal_DecodeLE16( extra + pos + 2u );
		pos += 4u;
		if ( dataSize > extraSize - pos ) {
			return false;
		}
		if ( headerId == ZIP_EXTRA_ZIP64_ID ) {
			if ( dataSize < requiredBytes ) {
				return false;
			}
			size_t cursor = pos;
			if ( needUncomp ) {
				uncompSize = unzlocal_DecodeLE64( extra + cursor );
				cursor += 8u;
			}
			if ( needComp ) {
				compSize = unzlocal_DecodeLE64( extra + cursor );
				cursor += 8u;
			}
			if ( needOffset ) {
				localOffset = unzlocal_DecodeLE64( extra + cursor );
				cursor += 8u;
			}
			if ( needDisk ) {
				diskStart = unzlocal_DecodeLE32( extra + cursor );
				cursor += 4u;
			}
			return true;
		}
		pos += dataSize;
	}
	return false;
}

static bool unzlocal_ParseZip64LocalExtra(
	const uint8_t *extra,
	size_t extraSize,
	bool needUncomp,
	bool needComp,
	uint64_t &uncompSize,
	uint64_t &compSize )
{
	if ( !needUncomp && !needComp ) {
		return true;
	}

	size_t pos = 0;
	while ( pos + 4u <= extraSize ) {
		const uint16_t headerId = unzlocal_DecodeLE16( extra + pos );
		const uint16_t dataSize = unzlocal_DecodeLE16( extra + pos + 2u );
		pos += 4u;
		if ( dataSize > extraSize - pos ) {
			return false;
		}
		if ( headerId == ZIP_EXTRA_ZIP64_ID ) {
			// APPNOTE 4.5.3: Local header ZIP64 extra block includes BOTH original
			// and compressed sizes (16 bytes). Accept an 8-byte block only if a
			// writer flagged exactly one of the two sizes.
			if ( dataSize >= 16u ) {
				if ( needUncomp ) {
					uncompSize = unzlocal_DecodeLE64( extra + pos );
				}
				if ( needComp ) {
					compSize = unzlocal_DecodeLE64( extra + pos + 8u );
				}
				return true;
			}
			if ( ( needUncomp != needComp ) && dataSize >= 8u ) {
				if ( needUncomp ) {
					uncompSize = unzlocal_DecodeLE64( extra + pos );
				} else {
					compSize = unzlocal_DecodeLE64( extra + pos );
				}
				return true;
			}
			return false;
		}
		pos += dataSize;
	}
	return false;
}

/* My own strcmpi / strcasecmp */
static int strcmpcasenosensitive_internal( const char *fileName1, const char *fileName2 )
{
	for ( ;; ) {
		char c1 = *( fileName1++ );
		char c2 = *( fileName2++ );
		if ( ( c1 >= 'a' ) && ( c1 <= 'z' ) ) {
			c1 -= 0x20;
		}
		if ( ( c2 >= 'a' ) && ( c2 <= 'z' ) ) {
			c2 -= 0x20;
		}
		if ( c1 == '\0' ) {
			return ( ( c2 == '\0' ) ? 0 : -1 );
		}
		if ( c2 == '\0' ) {
			return 1;
		}
		if ( c1 < c2 ) {
			return -1;
		}
		if ( c1 > c2 ) {
			return 1;
		}
	}
}

#ifdef CASESENSITIVITYDEFAULT_NO
#define CASESENSITIVITYDEFAULTVALUE 2
#else
#define CASESENSITIVITYDEFAULTVALUE 1
#endif

#ifndef STRCMPCASENOSENTIVEFUNCTION
#define STRCMPCASENOSENTIVEFUNCTION strcmpcasenosensitive_internal
#endif

extern int unzStringFileNameCompare( const char *fileName1, const char *fileName2, int iCaseSensitivity )
{
	if ( iCaseSensitivity == 0 ) {
		iCaseSensitivity = CASESENSITIVITYDEFAULTVALUE;
	}

	if ( iCaseSensitivity == 1 ) {
		return strcmp( fileName1, fileName2 );
	}

	return STRCMPCASENOSENTIVEFUNCTION( fileName1, fileName2 );
}

/*
  Locate the End of Central Directory (EOCD32, 0x06054b50) at the end of a
  ZIP/ZIP64 file. Prefers an exact match where candidatePos + 22 + commentLen
  equals fileSize, with a fallback for legacy archives with trailing padding.
*/
static bool unzlocal_SearchCentralDir( FILE *fin, uint64_t fileSize, uint64_t &posFound )
{
	posFound = 0;
	if ( fileSize < SIZEEOCD32 ) {
		return false;
	}

	const uint64_t maxWindow = 0xffffULL + SIZEEOCD32;
	const uint64_t maxBack = ( fileSize < maxWindow ) ? fileSize : maxWindow;

	uint8_t buf[BUFREADCOMMENT + SIZEEOCD32];
	uint64_t backRead = 0;
	bool hasFallback = false;
	uint64_t fallbackPos = 0;

	while ( backRead < maxBack ) {
		uint64_t step = BUFREADCOMMENT;
		if ( backRead + step > maxBack ) {
			step = maxBack - backRead;
		}
		backRead += step;
		const uint64_t readPos = fileSize - backRead;
		uint64_t readSize = step + ( SIZEEOCD32 - 1u );
		if ( readPos + readSize > fileSize ) {
			readSize = fileSize - readPos;
		}
		if ( readSize < SIZEEOCD32 ) {
			continue;
		}

		if ( !unzlocal_Seek64( fin, readPos ) ) {
			break;
		}
		if ( fread( buf, 1, static_cast<size_t>( readSize ), fin ) != static_cast<size_t>( readSize ) ) {
			break;
		}

		for ( size_t i = static_cast<size_t>( readSize ) - SIZEEOCD32 + 1u; i-- > 0; ) {
			if ( buf[i] == 0x50 && buf[i + 1] == 0x4b && buf[i + 2] == 0x05 && buf[i + 3] == 0x06 ) {
				const uint16_t commentLen = unzlocal_DecodeLE16( buf + i + 20u );
				const uint64_t candidatePos = readPos + static_cast<uint64_t>( i );
				if ( candidatePos + SIZEEOCD32 + static_cast<uint64_t>( commentLen ) == fileSize ) {
					posFound = candidatePos;
					return true;
				}
				if ( !hasFallback && candidatePos + SIZEEOCD32 + static_cast<uint64_t>( commentLen ) <= fileSize ) {
					hasFallback = true;
					fallbackPos = candidatePos;
				}
			}
		}
	}

	if ( hasFallback ) {
		posFound = fallbackPos;
		return true;
	}
	return false;
}

/*
  Check for and parse a ZIP64 End of Central Directory Locator (0x07064b50)
  immediately preceding EOCD32, and its referenced ZIP64 EOCD record (0x06064b50).
  Returns false on malformed ZIP64 structures; returns true with hasZip64Out=false
  when no ZIP64 locator is present.
*/
static bool unzlocal_ReadZip64EOCD(
	FILE *fin,
	uint64_t centralPos,
	uint64_t &entriesOut,
	uint64_t &sizeCDOut,
	uint64_t &offsetCDOut,
	uint64_t &byteBeforeOut,
	bool &hasZip64Out )
{
	hasZip64Out = false;
	entriesOut = 0;
	sizeCDOut = 0;
	offsetCDOut = 0;
	byteBeforeOut = 0;

	if ( centralPos < SIZEZIP64LOCATOR ) {
		return true;
	}

	const uint64_t locatorPos = centralPos - SIZEZIP64LOCATOR;
	if ( !unzlocal_Seek64( fin, locatorPos ) ) {
		return false;
	}

	uint32_t locSig = 0;
	if ( unzlocal_getLong( fin, &locSig ) != UNZ_OK ) {
		return false;
	}
	if ( locSig != ZIP_SIG_ZIP64_LOCATOR ) {
		return true;
	}

	uint32_t locDiskWithZip64Eocd = 0;
	uint64_t locZip64EocdRelOffset = 0;
	uint32_t locTotalDisks = 0;
	if ( unzlocal_getLong( fin, &locDiskWithZip64Eocd ) != UNZ_OK ||
		 unzlocal_getLong64( fin, &locZip64EocdRelOffset ) != UNZ_OK ||
		 unzlocal_getLong( fin, &locTotalDisks ) != UNZ_OK ) {
		return false;
	}

	// Single-disk archives only (APPNOTE writes 1; accept 0 from lenient writers).
	if ( locDiskWithZip64Eocd != 0 || locTotalDisks > 1u ) {
		return false;
	}

	// Locate the ZIP64 EOCD record (0x06064b50): standard offset first, then
	// standard 56-byte record directly before the locator for SFX archives.
	uint64_t actualZip64EocdPos = 0;
	uint64_t byteBefore = 0;
	bool foundRecord = false;

	if ( locZip64EocdRelOffset <= locatorPos && ( locatorPos - locZip64EocdRelOffset ) >= SIZEZIP64EOCD_MIN ) {
		uint32_t recSig = 0;
		if ( unzlocal_Seek64( fin, locZip64EocdRelOffset ) &&
			 unzlocal_getLong( fin, &recSig ) == UNZ_OK &&
			 recSig == ZIP_SIG_ZIP64_EOCD ) {
			actualZip64EocdPos = locZip64EocdRelOffset;
			byteBefore = 0;
			foundRecord = true;
		}
	}

	if ( !foundRecord && locatorPos >= SIZEZIP64EOCD_MIN && locZip64EocdRelOffset <= locatorPos - SIZEZIP64EOCD_MIN ) {
		const uint64_t sfxCandidate = locatorPos - SIZEZIP64EOCD_MIN;
		uint32_t recSig = 0;
		if ( unzlocal_Seek64( fin, sfxCandidate ) &&
			 unzlocal_getLong( fin, &recSig ) == UNZ_OK &&
			 recSig == ZIP_SIG_ZIP64_EOCD ) {
			actualZip64EocdPos = sfxCandidate;
			byteBefore = sfxCandidate - locZip64EocdRelOffset;
			foundRecord = true;
		}
	}

	if ( !foundRecord ) {
		return false;
	}

	uint64_t sizeOfZip64Eocd = 0;
	uint16_t versionMadeBy = 0;
	uint16_t versionNeeded = 0;
	uint32_t diskNum = 0;
	uint32_t diskWithCD = 0;
	uint64_t entriesOnDisk = 0;
	uint64_t entriesTotal = 0;
	uint64_t sizeCD = 0;
	uint64_t offsetCD = 0;

	if ( unzlocal_getLong64( fin, &sizeOfZip64Eocd ) != UNZ_OK ||
		 unzlocal_getShort( fin, &versionMadeBy ) != UNZ_OK ||
		 unzlocal_getShort( fin, &versionNeeded ) != UNZ_OK ||
		 unzlocal_getLong( fin, &diskNum ) != UNZ_OK ||
		 unzlocal_getLong( fin, &diskWithCD ) != UNZ_OK ||
		 unzlocal_getLong64( fin, &entriesOnDisk ) != UNZ_OK ||
		 unzlocal_getLong64( fin, &entriesTotal ) != UNZ_OK ||
		 unzlocal_getLong64( fin, &sizeCD ) != UNZ_OK ||
		 unzlocal_getLong64( fin, &offsetCD ) != UNZ_OK ) {
		return false;
	}

	const uint64_t maxRemainingAfterPrefix = ( locatorPos - actualZip64EocdPos ) - 12u;
	if ( sizeOfZip64Eocd < SIZEZIP64EOCD_BODY_MIN || sizeOfZip64Eocd > maxRemainingAfterPrefix ) {
		return false;
	}
	if ( diskNum != 0 || diskWithCD != 0 || entriesOnDisk != entriesTotal ) {
		return false;
	}
	if ( offsetCD > locZip64EocdRelOffset || sizeCD > locZip64EocdRelOffset - offsetCD ) {
		return false;
	}

	entriesOut = entriesOnDisk;
	sizeCDOut = sizeCD;
	offsetCDOut = offsetCD;
	byteBeforeOut = byteBefore;
	hasZip64Out = true;
	return true;
}

/*
  Pack read-handle reuse: every member read used to open the pack file again
  (a CreateFile, a stat and a CloseHandle per member, thousands per level
  load). Read handles are now kept per pack path once their reader closes
  and handed to the next reader. A handle belongs to exactly one reader at a
  time; every read seeks before it reads, so a reused FILE needs no other
  reset than clearerr. A generation per path retires the handles of a pack
  that has been released (pack reload, file system restart) even if a reader
  still holds one.

  Idle handles are capped per pack and in total, so the pool never holds more
  than a few dozen extra descriptors: the MSVC CRT allows 512 FILE streams by
  default and macOS starts processes with a 256-descriptor soft limit.

  The pool is allocated once and never freed, so a reader closed during static
  destruction cannot touch a destroyed mutex or map.
*/
namespace {
	struct unzPooledHandle_t {
		std::string	path;
		unsigned	generation;
	};
	struct unzHandlePool_t {
		std::mutex											lock;
		std::unordered_map<std::string, std::vector<FILE *>>	idle;
		std::unordered_map<std::string, unsigned>			generation;
		std::unordered_map<FILE *, unzPooledHandle_t>		owned;
		size_t												idleTotal = 0;
	};
	std::atomic<bool>	unzHandleReuse( true );
	std::atomic<bool>	unzMemoryMapping( sizeof( void * ) >= 8 );
	const size_t		UNZ_MAX_IDLE_HANDLES_PER_PACK = 16;
	const size_t		UNZ_MAX_IDLE_HANDLES_TOTAL = 64;

	struct unzMappedArchive_t {
		std::atomic<uint32_t>	refCount;
		const uint8_t *			base;
		uint64_t				size;
	};

	unzMappedArchive_t *unzlocal_CreateMapping( FILE *fin, uint64_t fileSize ) {
		if ( sizeof( void * ) < 8 || !unzMemoryMapping.load( std::memory_order_relaxed ) ) {
			return NULL;
		}
		if ( fin == NULL || fileSize < SIZEEOCD32 ||
			 fileSize > static_cast<uint64_t>( ( std::numeric_limits<size_t>::max )() ) ) {
			return NULL;
		}
#if defined( _WIN32 )
		const int fd = _fileno( fin );
		if ( fd < 0 ) {
			return NULL;
		}
		const intptr_t osHandleVal = _get_osfhandle( fd );
		if ( osHandleVal == -1 ) {
			return NULL;
		}
		HANDLE fileHandle = reinterpret_cast<HANDLE>( osHandleVal );
		HANDLE mappingHandle = CreateFileMappingW( fileHandle, NULL, PAGE_READONLY, 0, 0, NULL );
		if ( mappingHandle == NULL ) {
			return NULL;
		}
		void *view = MapViewOfFile( mappingHandle, FILE_MAP_READ, 0, 0, 0 );
		CloseHandle( mappingHandle );
		if ( view == NULL ) {
			return NULL;
		}
		unzMappedArchive_t *archive = new ( std::nothrow ) unzMappedArchive_t;
		if ( archive == NULL ) {
			UnmapViewOfFile( view );
			return NULL;
		}
		archive->refCount.store( 1u, std::memory_order_relaxed );
		archive->base = static_cast<const uint8_t *>( view );
		archive->size = fileSize;
		return archive;
#else
		const int fd = fileno( fin );
		if ( fd < 0 ) {
			return NULL;
		}
		void *view = mmap( NULL, static_cast<size_t>( fileSize ), PROT_READ, MAP_PRIVATE, fd, 0 );
		if ( view == MAP_FAILED ) {
			return NULL;
		}
		unzMappedArchive_t *archive = new ( std::nothrow ) unzMappedArchive_t;
		if ( archive == NULL ) {
			munmap( view, static_cast<size_t>( fileSize ) );
			return NULL;
		}
		archive->refCount.store( 1u, std::memory_order_relaxed );
		archive->base = static_cast<const uint8_t *>( view );
		archive->size = fileSize;
		return archive;
#endif
	}

	void unzlocal_AcquireMapping( void *owner ) {
		if ( owner == NULL ) {
			return;
		}
		static_cast<unzMappedArchive_t *>( owner )->refCount.fetch_add( 1u, std::memory_order_relaxed );
	}

	void unzlocal_ReleaseMapping( void *owner ) {
		if ( owner == NULL ) {
			return;
		}
		unzMappedArchive_t *archive = static_cast<unzMappedArchive_t *>( owner );
		if ( archive->refCount.fetch_sub( 1u, std::memory_order_acq_rel ) == 1u ) {
			if ( archive->base != NULL ) {
#if defined( _WIN32 )
				UnmapViewOfFile( archive->base );
#else
				munmap( const_cast<uint8_t *>( archive->base ), static_cast<size_t>( archive->size ) );
#endif
			}
			delete archive;
		}
	}

	unzHandlePool_t &UnzHandlePool( void ) {
		static unzHandlePool_t *pool = new unzHandlePool_t;
		return *pool;
	}
}

void unzSetHandleReuse( bool enable ) {
	unzHandleReuse.store( enable, std::memory_order_relaxed );
}

void unzSetMemoryMapping( bool enable ) {
	unzMemoryMapping.store( enable && ( sizeof( void * ) >= 8 ), std::memory_order_relaxed );
}

bool unzIsMemoryMapped( unzFile file ) {
	if ( file == NULL ) {
		return false;
	}
	const unz_s *s = static_cast<const unz_s *>( file );
	return s->mapped_base != NULL && s->mapped_owner != NULL;
}

void unzReleaseIdleHandles( const char *path ) {
	if ( path == NULL ) {
		return;
	}
	unzHandlePool_t &pool = UnzHandlePool();
	std::vector<FILE *> idle;
	{
		std::lock_guard<std::mutex> lock( pool.lock );
		pool.generation[ path ]++;
		auto entry = pool.idle.find( path );
		if ( entry != pool.idle.end() ) {
			idle.swap( entry->second );
			pool.idle.erase( entry );
		}
		pool.idleTotal -= idle.size();
		for ( FILE *f : idle ) {
			pool.owned.erase( f );
		}
	}
	for ( FILE *f : idle ) {
		fclose( f );
	}
}

extern unzFile unzReOpen( const char *path, unzFile file )
{
	unz_s *s;
	FILE *fin = NULL;

	if ( path == NULL || file == NULL ) {
		return NULL;
	}

	const unz_s *src = static_cast<const unz_s *>( file );
	if ( src->mapped_base != NULL && src->mapped_owner != NULL ) {
		// Lock-free reopen against the immutable read-only memory mapping:
		// zero mutexes, zero OS file handles, zero 64 KiB read buffers.
		unzlocal_AcquireMapping( src->mapped_owner );
		s = static_cast<unz_s *>( ALLOC( sizeof( unz_s ) ) );
		if ( s == NULL ) {
			unzlocal_ReleaseMapping( src->mapped_owner );
			return NULL;
		}
		memcpy( s, src, sizeof( unz_s ) );
		s->file = NULL;
		s->pfile_in_zip_read = NULL;
		return static_cast<unzFile>( s );
	}

	const bool reuse = unzHandleReuse.load( std::memory_order_relaxed );
	unsigned generation = 0;
	if ( reuse ) {
		unzHandlePool_t &pool = UnzHandlePool();
		std::lock_guard<std::mutex> lock( pool.lock );
		auto entry = pool.idle.find( path );
		if ( entry != pool.idle.end() && !entry->second.empty() ) {
			fin = entry->second.back();
			entry->second.pop_back();
			pool.idleTotal--;
		}
		// taken before the open, so a release racing it retires this handle
		generation = pool.generation[ path ];
	}
	if ( fin != NULL ) {
		clearerr( fin );
	} else {
		fin = fopen( path, "rb" );
		if ( fin == NULL ) {
			return NULL;
		}
		if ( reuse ) {
			unzHandlePool_t &pool = UnzHandlePool();
			std::lock_guard<std::mutex> lock( pool.lock );
			pool.owned[ fin ] = { path, generation };
		}
	}

	s = static_cast<unz_s *>( ALLOC( sizeof( unz_s ) ) );
	if ( s == NULL ) {
		if ( reuse ) {
			unzHandlePool_t &pool = UnzHandlePool();
			std::lock_guard<std::mutex> lock( pool.lock );
			pool.owned.erase( fin );
		}
		fclose( fin );
		return NULL;
	}
	memcpy( s, src, sizeof( unz_s ) );

	s->file = fin;
	s->mapped_base = NULL;
	s->mapped_owner = NULL;
	s->pfile_in_zip_read = NULL;

	return static_cast<unzFile>( s );
}

/*
  Open a ZIP or ZIP64 file.
*/
extern unzFile unzOpen( const char *path )
{
	if ( path == NULL ) {
		return NULL;
	}

	FILE *fin = fopen( path, "rb" );
	if ( fin == NULL ) {
		return NULL;
	}

	uint64_t fileSize = 0;
	uint64_t centralPos = 0;
	if ( !unzlocal_FileSize64( fin, fileSize ) || !unzlocal_SearchCentralDir( fin, fileSize, centralPos ) ) {
		fclose( fin );
		return NULL;
	}

	unz_s us;
	memset( &us, 0, sizeof( us ) );

	int err = UNZ_OK;
	uint32_t sig = 0;
	uint16_t numberDisk = 0;
	uint16_t numberDiskWithCD = 0;
	uint16_t entriesOnDisk32 = 0;
	uint16_t entriesTotal32 = 0;
	uint32_t sizeCentralDir32 = 0;
	uint32_t offsetCentralDir32 = 0;
	uint16_t commentSize = 0;

	if ( !unzlocal_Seek64( fin, centralPos ) ) {
		err = UNZ_ERRNO;
	}
	if ( err == UNZ_OK && ( unzlocal_getLong( fin, &sig ) != UNZ_OK || sig != ZIP_SIG_EOCD32 ) ) {
		err = UNZ_BADZIPFILE;
	}
	if ( err == UNZ_OK && (
		 unzlocal_getShort( fin, &numberDisk ) != UNZ_OK ||
		 unzlocal_getShort( fin, &numberDiskWithCD ) != UNZ_OK ||
		 unzlocal_getShort( fin, &entriesOnDisk32 ) != UNZ_OK ||
		 unzlocal_getShort( fin, &entriesTotal32 ) != UNZ_OK ||
		 unzlocal_getLong( fin, &sizeCentralDir32 ) != UNZ_OK ||
		 unzlocal_getLong( fin, &offsetCentralDir32 ) != UNZ_OK ||
		 unzlocal_getShort( fin, &commentSize ) != UNZ_OK ) ) {
		err = UNZ_ERRNO;
	}

	bool hasZip64 = false;
	uint64_t entries64 = 0;
	uint64_t sizeCD64 = 0;
	uint64_t offsetCD64 = 0;
	uint64_t byteBefore64 = 0;

	if ( err == UNZ_OK ) {
		if ( !unzlocal_ReadZip64EOCD( fin, centralPos, entries64, sizeCD64, offsetCD64, byteBefore64, hasZip64 ) ) {
			err = UNZ_BADZIPFILE;
		}
	}

	if ( err == UNZ_OK ) {
		us.gi.size_comment = commentSize;
		if ( hasZip64 ) {
			us.gi.number_entry = entries64;
			us.size_central_dir = sizeCD64;
			us.offset_central_dir = offsetCD64;
			us.byte_before_the_zipfile = byteBefore64;
			us.is_zip64 = true;
		} else {
			if ( entriesTotal32 != entriesOnDisk32 || numberDiskWithCD != 0 || numberDisk != 0 ) {
				err = UNZ_BADZIPFILE;
			} else if ( static_cast<uint64_t>( offsetCentralDir32 ) > centralPos ||
						static_cast<uint64_t>( sizeCentralDir32 ) > centralPos - static_cast<uint64_t>( offsetCentralDir32 ) ) {
				err = UNZ_BADZIPFILE;
			} else {
				us.gi.number_entry = entriesOnDisk32;
				us.size_central_dir = sizeCentralDir32;
				us.offset_central_dir = offsetCentralDir32;
				us.byte_before_the_zipfile = centralPos - ( us.offset_central_dir + us.size_central_dir );
				us.is_zip64 = false;
			}
		}
	}

	// Reject impossible entry counts and any central-directory range past EOF.
	if ( err == UNZ_OK ) {
		if ( us.gi.number_entry > us.size_central_dir / SIZECENTRALDIRITEM ) {
			err = UNZ_BADZIPFILE;
		} else if ( us.byte_before_the_zipfile > fileSize ||
					us.offset_central_dir > fileSize - us.byte_before_the_zipfile ||
					us.size_central_dir > ( fileSize - us.byte_before_the_zipfile ) - us.offset_central_dir ) {
			err = UNZ_BADZIPFILE;
		}
	}

	if ( err != UNZ_OK ) {
		fclose( fin );
		return NULL;
	}

	us.file = fin;
	us.mapped_base = NULL;
	us.mapped_owner = NULL;
	us.central_pos = centralPos;
	us.file_size = fileSize;
	us.pos_in_central_dir = us.offset_central_dir;
	us.num_file = 0;
	us.current_file_ok = 0;
	us.pfile_in_zip_read = NULL;

	unzMappedArchive_t *mapped = unzlocal_CreateMapping( fin, fileSize );
	if ( mapped != NULL ) {
		fclose( fin );
		fin = NULL;
		us.file = NULL;
		us.mapped_base = mapped->base;
		us.mapped_owner = mapped;
	}

	unz_s *s = static_cast<unz_s *>( ALLOC( sizeof( unz_s ) ) );
	if ( s == NULL ) {
		if ( us.mapped_owner != NULL ) {
			unzlocal_ReleaseMapping( us.mapped_owner );
		}
		if ( fin != NULL ) {
			fclose( fin );
		}
		return NULL;
	}
	*s = us;
	return static_cast<unzFile>( s );
}

/*
  Close a ZipFile opened with unzOpen / unzReOpen.
*/
extern int unzClose( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );

	if ( s->pfile_in_zip_read != NULL ) {
		unzCloseCurrentFile( file );
	}

	if ( s->mapped_owner != NULL ) {
		unzlocal_ReleaseMapping( s->mapped_owner );
		s->mapped_owner = NULL;
		s->mapped_base = NULL;
	}

	if ( s->file != NULL ) {
		{
			// a reader's handle goes back to its pack's idle list
			unzHandlePool_t &pool = UnzHandlePool();
			std::lock_guard<std::mutex> lock( pool.lock );
			auto owned = pool.owned.find( s->file );
			if ( owned != pool.owned.end() ) {
				const auto generation = pool.generation.find( owned->second.path );
				const bool current = generation != pool.generation.end() && generation->second == owned->second.generation;
				if ( current && unzHandleReuse.load( std::memory_order_relaxed ) &&
					 pool.idleTotal < UNZ_MAX_IDLE_HANDLES_TOTAL ) {
					std::vector<FILE *> &idle = pool.idle[ owned->second.path ];
					if ( idle.size() < UNZ_MAX_IDLE_HANDLES_PER_PACK ) {
						idle.push_back( s->file );
						pool.idleTotal++;
						TRYFREE( s );
						return UNZ_OK;
					}
				}
				pool.owned.erase( owned );
			}
		}
		fclose( s->file );
	}
	TRYFREE( s );
	return UNZ_OK;
}

extern int unzGetGlobalInfo( unzFile file, unz_global_info *pglobal_info )
{
	if ( file == NULL || pglobal_info == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	*pglobal_info = s->gi;
	return UNZ_OK;
}

/*
  Translate date/time from DOS format to tm_unz.
*/
static void unzlocal_DosDateToTmuDate( uint32_t ulDosDate, tm_unz *ptm )
{
	const uint32_t uDate = ulDosDate >> 16;
	ptm->tm_mday = static_cast<unsigned int>( uDate & 0x1fu );
	ptm->tm_mon = static_cast<unsigned int>( ( ( uDate & 0x1e0u ) / 0x20u ) - 1u );
	ptm->tm_year = static_cast<unsigned int>( ( ( uDate & 0x0fe00u ) / 0x0200u ) + 1980u );

	ptm->tm_hour = static_cast<unsigned int>( ( ulDosDate & 0xf800u ) / 0x800u );
	ptm->tm_min = static_cast<unsigned int>( ( ulDosDate & 0x7e0u ) / 0x20u );
	ptm->tm_sec = static_cast<unsigned int>( 2u * ( ulDosDate & 0x1fu ) );
}

/*
  Read Central Directory entry at s->pos_in_central_dir, resolving any ZIP64
  extra-field (0x0001) sizes, offset, and disk start number.
*/
static int unzlocal_GetCurrentFileInfoInternal(
	unzFile file,
	unz_file_info *pfile_info,
	unz_file_info_internal *pfile_info_internal,
	char *szFileName,
	size_t fileNameBufferSize,
	void *extraField,
	size_t extraFieldBufferSize,
	char *szComment,
	size_t commentBufferSize )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );

	const uint64_t cdEnd = s->offset_central_dir + s->size_central_dir;
	if ( s->pos_in_central_dir < s->offset_central_dir ||
		 s->pos_in_central_dir > cdEnd ||
		 ( cdEnd - s->pos_in_central_dir ) < SIZECENTRALDIRITEM ) {
		return UNZ_BADZIPFILE;
	}

	uint64_t seekOffset = 0;
	if ( !unzlocal_CheckedAdd64( s->pos_in_central_dir, s->byte_before_the_zipfile, seekOffset ) ) {
		return UNZ_ERRNO;
	}

	if ( s->mapped_base != NULL ) {
		if ( seekOffset > s->file_size || ( s->file_size - seekOffset ) < SIZECENTRALDIRITEM ) {
			return UNZ_BADZIPFILE;
		}
		const uint8_t *hdr = s->mapped_base + seekOffset;
		if ( unzlocal_DecodeLE32( hdr ) != ZIP_SIG_CENTRAL_HEADER ) {
			return UNZ_BADZIPFILE;
		}

		const uint16_t version = unzlocal_DecodeLE16( hdr + 4u );
		const uint16_t versionNeeded = unzlocal_DecodeLE16( hdr + 6u );
		const uint16_t flag = unzlocal_DecodeLE16( hdr + 8u );
		const uint16_t method = unzlocal_DecodeLE16( hdr + 10u );
		const uint32_t dosDate = unzlocal_DecodeLE32( hdr + 12u );
		const uint32_t crc = unzlocal_DecodeLE32( hdr + 16u );
		const uint32_t comp32 = unzlocal_DecodeLE32( hdr + 20u );
		const uint32_t uncomp32 = unzlocal_DecodeLE32( hdr + 24u );
		const uint16_t sizeFilename = unzlocal_DecodeLE16( hdr + 28u );
		const uint16_t sizeExtra = unzlocal_DecodeLE16( hdr + 30u );
		const uint16_t sizeComment = unzlocal_DecodeLE16( hdr + 32u );
		const uint16_t diskStart16 = unzlocal_DecodeLE16( hdr + 34u );
		const uint16_t internalFa = unzlocal_DecodeLE16( hdr + 36u );
		const uint32_t externalFa = unzlocal_DecodeLE32( hdr + 38u );
		const uint32_t offset32 = unzlocal_DecodeLE32( hdr + 42u );

		const uint64_t recordSize = static_cast<uint64_t>( SIZECENTRALDIRITEM ) +
			static_cast<uint64_t>( sizeFilename ) +
			static_cast<uint64_t>( sizeExtra ) +
			static_cast<uint64_t>( sizeComment );
		if ( recordSize > cdEnd - s->pos_in_central_dir || recordSize > s->file_size - seekOffset ) {
			return UNZ_BADZIPFILE;
		}

		unz_file_info file_info;
		memset( &file_info, 0, sizeof( file_info ) );
		unz_file_info_internal file_info_internal;
		memset( &file_info_internal, 0, sizeof( file_info_internal ) );

		file_info.version = version;
		file_info.version_needed = versionNeeded;
		file_info.flag = flag;
		file_info.compression_method = method;
		file_info.dosDate = dosDate;
		unzlocal_DosDateToTmuDate( dosDate, &file_info.tmu_date );
		file_info.crc = crc;
		file_info.compressed_size = comp32;
		file_info.uncompressed_size = uncomp32;
		file_info.size_filename = sizeFilename;
		file_info.size_file_extra = sizeExtra;
		file_info.size_file_comment = sizeComment;
		file_info.disk_num_start = diskStart16;
		file_info.internal_fa = internalFa;
		file_info.external_fa = externalFa;
		file_info_internal.offset_curfile = offset32;

		const uint8_t *namePtr = hdr + SIZECENTRALDIRITEM;
		const uint8_t *extraPtr = namePtr + sizeFilename;
		const uint8_t *commentPtr = extraPtr + sizeExtra;

		if ( szFileName != NULL && fileNameBufferSize > 0 ) {
			const size_t toRead = ( static_cast<size_t>( sizeFilename ) < fileNameBufferSize )
				? static_cast<size_t>( sizeFilename )
				: ( fileNameBufferSize - 1u );
			if ( toRead > 0 ) {
				memcpy( szFileName, namePtr, toRead );
			}
			szFileName[ toRead ] = '\0';
		}

		const bool needUncomp64 = ( uncomp32 == 0xffffffffu );
		const bool needComp64 = ( comp32 == 0xffffffffu );
		const bool needOffset64 = ( offset32 == 0xffffffffu );
		const bool needDisk32 = ( diskStart16 == 0xffffu );
		const bool needZip64Extra = needUncomp64 || needComp64 || needOffset64 || needDisk32;
		if ( needZip64Extra ) {
			if ( sizeExtra == 0 ||
				 !unzlocal_ParseZip64CentralExtra(
					 extraPtr, sizeExtra,
					 needUncomp64, needComp64, needOffset64, needDisk32,
					 file_info.uncompressed_size,
					 file_info.compressed_size,
					 file_info_internal.offset_curfile,
					 file_info.disk_num_start ) ) {
				return UNZ_BADZIPFILE;
			}
		}

		if ( extraField != NULL && extraFieldBufferSize > 0 ) {
			const size_t toCopy = ( static_cast<size_t>( sizeExtra ) < extraFieldBufferSize )
				? static_cast<size_t>( sizeExtra )
				: extraFieldBufferSize;
			if ( toCopy > 0 ) {
				memcpy( extraField, extraPtr, toCopy );
			}
		}

		if ( file_info.disk_num_start != 0 ) {
			return UNZ_BADZIPFILE;
		}

		if ( szComment != NULL && commentBufferSize > 0 ) {
			const size_t toRead = ( static_cast<size_t>( sizeComment ) < commentBufferSize )
				? static_cast<size_t>( sizeComment )
				: ( commentBufferSize - 1u );
			if ( toRead > 0 ) {
				memcpy( szComment, commentPtr, toRead );
			}
			szComment[ toRead ] = '\0';
		}

		if ( pfile_info != NULL ) {
			*pfile_info = file_info;
		}
		if ( pfile_info_internal != NULL ) {
			*pfile_info_internal = file_info_internal;
		}
		return UNZ_OK;
	}

	if ( !unzlocal_Seek64( s->file, seekOffset ) ) {
		return UNZ_ERRNO;
	}

	uint32_t uMagic = 0;
	if ( unzlocal_getLong( s->file, &uMagic ) != UNZ_OK ) {
		return UNZ_ERRNO;
	}
	if ( uMagic != ZIP_SIG_CENTRAL_HEADER ) {
		return UNZ_BADZIPFILE;
	}

	unz_file_info file_info;
	memset( &file_info, 0, sizeof( file_info ) );
	unz_file_info_internal file_info_internal;
	memset( &file_info_internal, 0, sizeof( file_info_internal ) );

	uint16_t version = 0, versionNeeded = 0, flag = 0, method = 0;
	uint32_t dosDate = 0, crc = 0, comp32 = 0, uncomp32 = 0;
	uint16_t sizeFilename = 0, sizeExtra = 0, sizeComment = 0;
	uint16_t diskStart16 = 0, internalFa = 0;
	uint32_t externalFa = 0, offset32 = 0;

	if ( unzlocal_getShort( s->file, &version ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &versionNeeded ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &flag ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &method ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &dosDate ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &crc ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &comp32 ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &uncomp32 ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &sizeFilename ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &sizeExtra ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &sizeComment ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &diskStart16 ) != UNZ_OK ||
		 unzlocal_getShort( s->file, &internalFa ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &externalFa ) != UNZ_OK ||
		 unzlocal_getLong( s->file, &offset32 ) != UNZ_OK ) {
		return UNZ_ERRNO;
	}

	const uint64_t recordSize = static_cast<uint64_t>( SIZECENTRALDIRITEM ) +
		static_cast<uint64_t>( sizeFilename ) +
		static_cast<uint64_t>( sizeExtra ) +
		static_cast<uint64_t>( sizeComment );
	if ( recordSize > cdEnd - s->pos_in_central_dir ) {
		return UNZ_BADZIPFILE;
	}

	file_info.version = version;
	file_info.version_needed = versionNeeded;
	file_info.flag = flag;
	file_info.compression_method = method;
	file_info.dosDate = dosDate;
	unzlocal_DosDateToTmuDate( dosDate, &file_info.tmu_date );
	file_info.crc = crc;
	file_info.compressed_size = comp32;
	file_info.uncompressed_size = uncomp32;
	file_info.size_filename = sizeFilename;
	file_info.size_file_extra = sizeExtra;
	file_info.size_file_comment = sizeComment;
	file_info.disk_num_start = diskStart16;
	file_info.internal_fa = internalFa;
	file_info.external_fa = externalFa;
	file_info_internal.offset_curfile = offset32;

	const bool needUncomp64 = ( uncomp32 == 0xffffffffu );
	const bool needComp64 = ( comp32 == 0xffffffffu );
	const bool needOffset64 = ( offset32 == 0xffffffffu );
	const bool needDisk32 = ( diskStart16 == 0xffffu );
	const bool needZip64Extra = needUncomp64 || needComp64 || needOffset64 || needDisk32;

	uint64_t skip = sizeFilename;
	if ( szFileName != NULL && fileNameBufferSize > 0 ) {
		const size_t toRead = ( static_cast<size_t>( sizeFilename ) < fileNameBufferSize )
			? static_cast<size_t>( sizeFilename )
			: ( fileNameBufferSize - 1u );
		if ( toRead > 0 ) {
			if ( fread( szFileName, 1, toRead, s->file ) != toRead ) {
				return UNZ_ERRNO;
			}
		}
		szFileName[ toRead ] = '\0';
		skip -= toRead;
	}

	const bool wantCallerExtra = ( extraField != NULL && extraFieldBufferSize > 0 );
	if ( needZip64Extra ) {
		if ( sizeExtra == 0 ) {
			return UNZ_BADZIPFILE;
		}
		if ( skip > 0 ) {
			if ( !unzlocal_SeekCur64( s->file, skip ) ) {
				return UNZ_ERRNO;
			}
			skip = 0;
		}
		uint8_t stackExtra[512];
		std::vector<uint8_t> heapExtra;
		uint8_t *extraBuf = stackExtra;
		if ( sizeExtra > sizeof( stackExtra ) ) {
			heapExtra.resize( sizeExtra );
			extraBuf = heapExtra.data();
		}
		if ( fread( extraBuf, 1, sizeExtra, s->file ) != sizeExtra ) {
			return UNZ_ERRNO;
		}
		if ( !unzlocal_ParseZip64CentralExtra(
				 extraBuf, sizeExtra,
				 needUncomp64, needComp64, needOffset64, needDisk32,
				 file_info.uncompressed_size,
				 file_info.compressed_size,
				 file_info_internal.offset_curfile,
				 file_info.disk_num_start ) ) {
			return UNZ_BADZIPFILE;
		}
		if ( wantCallerExtra ) {
			const size_t toCopy = ( static_cast<size_t>( sizeExtra ) < extraFieldBufferSize )
				? static_cast<size_t>( sizeExtra )
				: extraFieldBufferSize;
			memcpy( extraField, extraBuf, toCopy );
		}
	} else if ( wantCallerExtra ) {
		if ( skip > 0 ) {
			if ( !unzlocal_SeekCur64( s->file, skip ) ) {
				return UNZ_ERRNO;
			}
			skip = 0;
		}
		const size_t toRead = ( static_cast<size_t>( sizeExtra ) < extraFieldBufferSize )
			? static_cast<size_t>( sizeExtra )
			: extraFieldBufferSize;
		if ( toRead > 0 ) {
			if ( fread( extraField, 1, toRead, s->file ) != toRead ) {
				return UNZ_ERRNO;
			}
		}
		skip = sizeExtra - toRead;
	} else {
		skip += sizeExtra;
	}

	if ( file_info.disk_num_start != 0 ) {
		return UNZ_BADZIPFILE;
	}

	if ( szComment != NULL && commentBufferSize > 0 ) {
		const size_t toRead = ( static_cast<size_t>( sizeComment ) < commentBufferSize )
			? static_cast<size_t>( sizeComment )
			: ( commentBufferSize - 1u );
		if ( skip > 0 ) {
			if ( !unzlocal_SeekCur64( s->file, skip ) ) {
				return UNZ_ERRNO;
			}
			skip = 0;
		}
		if ( toRead > 0 ) {
			if ( fread( szComment, 1, toRead, s->file ) != toRead ) {
				return UNZ_ERRNO;
			}
		}
		szComment[ toRead ] = '\0';
	}

	if ( pfile_info != NULL ) {
		*pfile_info = file_info;
	}
	if ( pfile_info_internal != NULL ) {
		*pfile_info_internal = file_info_internal;
	}
	return UNZ_OK;
}

extern int unzGetCurrentFileInfo(
	unzFile file,
	unz_file_info *pfile_info,
	char *szFileName,
	size_t fileNameBufferSize,
	void *extraField,
	size_t extraFieldBufferSize,
	char *szComment,
	size_t commentBufferSize )
{
	return unzlocal_GetCurrentFileInfoInternal(
		file, pfile_info, NULL,
		szFileName, fileNameBufferSize,
		extraField, extraFieldBufferSize,
		szComment, commentBufferSize );
}

extern int unzGoToFirstFile( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	if ( s->gi.number_entry == 0 ) {
		s->current_file_ok = 0;
		return UNZ_END_OF_LIST_OF_FILE;
	}
	s->pos_in_central_dir = s->offset_central_dir;
	s->num_file = 0;
	const int err = unzlocal_GetCurrentFileInfoInternal(
		file, &s->cur_file_info, &s->cur_file_info_internal,
		NULL, 0, NULL, 0, NULL, 0 );
	s->current_file_ok = ( err == UNZ_OK );
	return err;
}

extern int unzGoToNextFile( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	if ( !s->current_file_ok ) {
		return UNZ_END_OF_LIST_OF_FILE;
	}
	if ( s->num_file + 1u >= s->gi.number_entry ) {
		return UNZ_END_OF_LIST_OF_FILE;
	}

	const uint64_t advance = static_cast<uint64_t>( SIZECENTRALDIRITEM ) +
		static_cast<uint64_t>( s->cur_file_info.size_filename ) +
		static_cast<uint64_t>( s->cur_file_info.size_file_extra ) +
		static_cast<uint64_t>( s->cur_file_info.size_file_comment );
	const uint64_t cdEnd = s->offset_central_dir + s->size_central_dir;
	if ( advance > cdEnd - s->pos_in_central_dir ) {
		s->current_file_ok = 0;
		return UNZ_BADZIPFILE;
	}

	s->pos_in_central_dir += advance;
	s->num_file++;
	const int err = unzlocal_GetCurrentFileInfoInternal(
		file, &s->cur_file_info, &s->cur_file_info_internal,
		NULL, 0, NULL, 0, NULL, 0 );
	s->current_file_ok = ( err == UNZ_OK );
	return err;
}

extern int unzGetCurrentFileInfoPosition( unzFile file, uint64_t *pos )
{
	if ( file == NULL || pos == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	*pos = s->pos_in_central_dir;
	return UNZ_OK;
}

extern int unzSetCurrentFileInfoPosition( unzFile file, uint64_t pos )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );

	if ( pos < s->offset_central_dir || pos - s->offset_central_dir >= s->size_central_dir ) {
		s->current_file_ok = 0;
		return UNZ_BADZIPFILE;
	}

	s->pos_in_central_dir = pos;
	const int err = unzlocal_GetCurrentFileInfoInternal(
		file, &s->cur_file_info, &s->cur_file_info_internal,
		NULL, 0, NULL, 0, NULL, 0 );
	s->current_file_ok = (err == UNZ_OK);
	return err;
}

extern int unzLocateFile( unzFile file, const char *szFileName, int iCaseSensitivity )
{
	if ( file == NULL || szFileName == NULL ) {
		return UNZ_PARAMERROR;
	}
	if ( strlen( szFileName ) >= UNZ_MAXFILENAMEINZIP ) {
		return UNZ_PARAMERROR;
	}

	unz_s *s = static_cast<unz_s *>( file );
	if ( !s->current_file_ok ) {
		return UNZ_END_OF_LIST_OF_FILE;
	}

	const uint64_t num_fileSaved = s->num_file;
	const uint64_t pos_in_central_dirSaved = s->pos_in_central_dir;
	const unz_file_info file_infoSaved = s->cur_file_info;
	const unz_file_info_internal file_info_internalSaved = s->cur_file_info_internal;

	int err = unzGoToFirstFile( file );
	while ( err == UNZ_OK ) {
		char szCurrentFileName[UNZ_MAXFILENAMEINZIP + 1];
		szCurrentFileName[0] = '\0';
		if ( unzGetCurrentFileInfo( file, NULL,
				szCurrentFileName, sizeof( szCurrentFileName ),
				NULL, 0, NULL, 0 ) != UNZ_OK ) {
			break;
		}
		if ( unzStringFileNameCompare( szCurrentFileName, szFileName, iCaseSensitivity ) == 0 ) {
			return UNZ_OK;
		}
		err = unzGoToNextFile( file );
	}

	s->num_file = num_fileSaved;
	s->pos_in_central_dir = pos_in_central_dirSaved;
	s->cur_file_info = file_infoSaved;
	s->cur_file_info_internal = file_info_internalSaved;
	s->current_file_ok = 1;
	return err;
}

/*
  Validate the local file header (0x04034b50) against the central directory,
  handling ZIP64 local extra fields (0x0001) and data descriptors (bit 3).
*/
static int unzlocal_CheckCurrentFileCoherencyHeader(
	unz_s *s,
	uint32_t *piSizeVar,
	uint64_t *poffset_local_extrafield,
	uint32_t *psize_local_extrafield )
{
	*piSizeVar = 0;
	*poffset_local_extrafield = 0;
	*psize_local_extrafield = 0;

	uint64_t localHeaderPos = 0;
	if ( !unzlocal_CheckedAdd64( s->cur_file_info_internal.offset_curfile, s->byte_before_the_zipfile, localHeaderPos ) ||
		 localHeaderPos > s->file_size ||
		 s->file_size - localHeaderPos < SIZEZIPLOCALHEADER ) {
		return UNZ_BADZIPFILE;
	}

	uint32_t uMagic = 0;
	uint16_t versionNeeded = 0, uFlags = 0, method = 0;
	uint32_t dosDate = 0, localCrc = 0, localComp32 = 0, localUncomp32 = 0;
	uint16_t sizeFilename = 0, sizeExtra = 0;

	if ( s->mapped_base != NULL ) {
		const uint8_t *hdr = s->mapped_base + localHeaderPos;
		uMagic = unzlocal_DecodeLE32( hdr );
		if ( uMagic != ZIP_SIG_LOCAL_HEADER ) {
			return UNZ_BADZIPFILE;
		}
		versionNeeded = unzlocal_DecodeLE16( hdr + 4u );
		uFlags = unzlocal_DecodeLE16( hdr + 6u );
		method = unzlocal_DecodeLE16( hdr + 8u );
		dosDate = unzlocal_DecodeLE32( hdr + 10u );
		localCrc = unzlocal_DecodeLE32( hdr + 14u );
		localComp32 = unzlocal_DecodeLE32( hdr + 18u );
		localUncomp32 = unzlocal_DecodeLE32( hdr + 22u );
		sizeFilename = unzlocal_DecodeLE16( hdr + 26u );
		sizeExtra = unzlocal_DecodeLE16( hdr + 28u );
		(void)versionNeeded;
		(void)dosDate;
	} else {
		if ( !unzlocal_Seek64( s->file, localHeaderPos ) ) {
			return UNZ_ERRNO;
		}

		if ( unzlocal_getLong( s->file, &uMagic ) != UNZ_OK ) {
			return UNZ_ERRNO;
		}
		if ( uMagic != ZIP_SIG_LOCAL_HEADER ) {
			return UNZ_BADZIPFILE;
		}

		if ( unzlocal_getShort( s->file, &versionNeeded ) != UNZ_OK ||
			 unzlocal_getShort( s->file, &uFlags ) != UNZ_OK ||
			 unzlocal_getShort( s->file, &method ) != UNZ_OK ||
			 unzlocal_getLong( s->file, &dosDate ) != UNZ_OK ||
			 unzlocal_getLong( s->file, &localCrc ) != UNZ_OK ||
			 unzlocal_getLong( s->file, &localComp32 ) != UNZ_OK ||
			 unzlocal_getLong( s->file, &localUncomp32 ) != UNZ_OK ||
			 unzlocal_getShort( s->file, &sizeFilename ) != UNZ_OK ||
			 unzlocal_getShort( s->file, &sizeExtra ) != UNZ_OK ) {
			return UNZ_ERRNO;
		}
	}

	// Traditional encryption is unsupported.
	if ( ( uFlags & 1u ) != 0 || ( s->cur_file_info.flag & 1u ) != 0 ) {
		return UNZ_BADZIPFILE;
	}

	if ( method != s->cur_file_info.compression_method ) {
		return UNZ_BADZIPFILE;
	}
	if ( s->cur_file_info.compression_method != 0 && s->cur_file_info.compression_method != Z_DEFLATED ) {
		return UNZ_BADZIPFILE;
	}
	if ( s->cur_file_info.compression_method == 0 &&
		 s->cur_file_info.compressed_size != s->cur_file_info.uncompressed_size ) {
		return UNZ_BADZIPFILE;
	}
	if ( sizeFilename != s->cur_file_info.size_filename ) {
		return UNZ_BADZIPFILE;
	}

	const uint32_t sizeVar = static_cast<uint32_t>( sizeFilename ) + static_cast<uint32_t>( sizeExtra );
	uint64_t dataStartInZip = 0;
	uint64_t dataStartInFile = 0;
	if ( !unzlocal_CheckedAdd64( s->cur_file_info_internal.offset_curfile, static_cast<uint64_t>( SIZEZIPLOCALHEADER ) + sizeVar, dataStartInZip ) ||
		 !unzlocal_CheckedAdd64( dataStartInZip, s->byte_before_the_zipfile, dataStartInFile ) ||
		 dataStartInFile > s->file_size ||
		 s->cur_file_info.compressed_size > s->file_size - dataStartInFile ) {
		return UNZ_BADZIPFILE;
	}

	uint64_t offsetLocalExtra = 0;
	if ( !unzlocal_CheckedAdd64( s->cur_file_info_internal.offset_curfile, static_cast<uint64_t>( SIZEZIPLOCALHEADER ) + sizeFilename, offsetLocalExtra ) ) {
		return UNZ_BADZIPFILE;
	}

	// When general-purpose bit 3 (data descriptor) is clear, local header CRC
	// and sizes must agree with the central directory (including ZIP64 extra).
	if ( ( uFlags & 8u ) == 0 ) {
		if ( localCrc != s->cur_file_info.crc ) {
			return UNZ_BADZIPFILE;
		}
		uint64_t localComp = localComp32;
		uint64_t localUncomp = localUncomp32;
		const bool needLocalUncomp64 = ( localUncomp32 == 0xffffffffu );
		const bool needLocalComp64 = ( localComp32 == 0xffffffffu );
		if ( needLocalUncomp64 || needLocalComp64 ) {
			if ( sizeExtra == 0 ) {
				return UNZ_BADZIPFILE;
			}
			uint64_t localExtraFilePos = 0;
			if ( !unzlocal_CheckedAdd64( offsetLocalExtra, s->byte_before_the_zipfile, localExtraFilePos ) ) {
				return UNZ_ERRNO;
			}
			if ( s->mapped_base != NULL ) {
				if ( localExtraFilePos > s->file_size || sizeExtra > s->file_size - localExtraFilePos ) {
					return UNZ_BADZIPFILE;
				}
				if ( !unzlocal_ParseZip64LocalExtra(
						 s->mapped_base + localExtraFilePos, sizeExtra,
						 needLocalUncomp64, needLocalComp64,
						 localUncomp, localComp ) ) {
					return UNZ_BADZIPFILE;
				}
			} else {
				if ( !unzlocal_Seek64( s->file, localExtraFilePos ) ) {
					return UNZ_ERRNO;
				}
				uint8_t stackExtra[512];
				std::vector<uint8_t> heapExtra;
				uint8_t *extraBuf = stackExtra;
				if ( sizeExtra > sizeof( stackExtra ) ) {
					heapExtra.resize( sizeExtra );
					extraBuf = heapExtra.data();
				}
				if ( fread( extraBuf, 1, sizeExtra, s->file ) != sizeExtra ) {
					return UNZ_ERRNO;
				}
				if ( !unzlocal_ParseZip64LocalExtra(
						 extraBuf, sizeExtra,
						 needLocalUncomp64, needLocalComp64,
						 localUncomp, localComp ) ) {
					return UNZ_BADZIPFILE;
				}
			}
		}
		if ( localComp != s->cur_file_info.compressed_size ||
			 localUncomp != s->cur_file_info.uncompressed_size ) {
			return UNZ_BADZIPFILE;
		}
	}

	*piSizeVar = sizeVar;
	*poffset_local_extrafield = offsetLocalExtra;
	*psize_local_extrafield = sizeExtra;
	return UNZ_OK;
}

extern int unzOpenCurrentFile( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	if ( !s->current_file_ok ) {
		return UNZ_PARAMERROR;
	}

	if ( s->pfile_in_zip_read != NULL ) {
		unzCloseCurrentFile( file );
	}

	uint32_t iSizeVar = 0;
	uint64_t offset_local_extrafield = 0;
	uint32_t size_local_extrafield = 0;
	if ( unzlocal_CheckCurrentFileCoherencyHeader(
			 s, &iSizeVar, &offset_local_extrafield, &size_local_extrafield ) != UNZ_OK ) {
		return UNZ_BADZIPFILE;
	}

	file_in_zip_read_info_s *pfile_in_zip_read_info =
		static_cast<file_in_zip_read_info_s *>( ALLOC( sizeof( file_in_zip_read_info_s ) ) );
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_INTERNALERROR;
	}
	memset( pfile_in_zip_read_info, 0, sizeof( file_in_zip_read_info_s ) );

	if ( s->mapped_base != NULL ) {
		pfile_in_zip_read_info->read_buffer = NULL;
		pfile_in_zip_read_info->mapped_base = s->mapped_base;
		pfile_in_zip_read_info->mapped_size = s->file_size;
	} else {
		pfile_in_zip_read_info->read_buffer = static_cast<char *>( ALLOC( UNZ_BUFSIZE ) );
		if ( pfile_in_zip_read_info->read_buffer == NULL ) {
			TRYFREE( pfile_in_zip_read_info );
			return UNZ_INTERNALERROR;
		}
		pfile_in_zip_read_info->mapped_base = NULL;
		pfile_in_zip_read_info->mapped_size = 0;
	}

	pfile_in_zip_read_info->offset_local_extrafield = offset_local_extrafield;
	pfile_in_zip_read_info->size_local_extrafield = size_local_extrafield;
	pfile_in_zip_read_info->pos_local_extrafield = 0;
	pfile_in_zip_read_info->stream_initialised = 0;

	if ( s->cur_file_info.compression_method != 0 && s->cur_file_info.compression_method != Z_DEFLATED ) {
		TRYFREE( pfile_in_zip_read_info->read_buffer );
		TRYFREE( pfile_in_zip_read_info );
		return UNZ_BADZIPFILE;
	}
	const bool store = ( s->cur_file_info.compression_method == 0 );

	pfile_in_zip_read_info->crc32_wait = s->cur_file_info.crc;
	pfile_in_zip_read_info->crc32 = 0;
	pfile_in_zip_read_info->compression_method = s->cur_file_info.compression_method;
	pfile_in_zip_read_info->file = s->file;
	pfile_in_zip_read_info->byte_before_the_zipfile = s->byte_before_the_zipfile;
	pfile_in_zip_read_info->total_out_64 = 0;
	pfile_in_zip_read_info->stream.total_out = 0;

	if ( !store ) {
		pfile_in_zip_read_info->stream.zalloc = NULL;
		pfile_in_zip_read_info->stream.zfree = NULL;
		pfile_in_zip_read_info->stream.opaque = NULL;

		const int err = zng_inflateInit2( &pfile_in_zip_read_info->stream, -MAX_WBITS );
		if ( err == Z_OK ) {
			pfile_in_zip_read_info->stream_initialised = 1;
		} else {
			TRYFREE( pfile_in_zip_read_info->read_buffer );
			TRYFREE( pfile_in_zip_read_info );
			return UNZ_INTERNALERROR;
		}
	}

	pfile_in_zip_read_info->rest_read_compressed = s->cur_file_info.compressed_size;
	pfile_in_zip_read_info->rest_read_uncompressed = s->cur_file_info.uncompressed_size;
	pfile_in_zip_read_info->pos_in_zipfile =
		s->cur_file_info_internal.offset_curfile + static_cast<uint64_t>( SIZEZIPLOCALHEADER ) + iSizeVar;
	pfile_in_zip_read_info->stream.avail_in = 0;
	pfile_in_zip_read_info->seek_needed = true;

	s->pfile_in_zip_read = pfile_in_zip_read_info;
	return UNZ_OK;
}

extern int unzReadCurrentFile( unzFile file, void *buf, unsigned len )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	file_in_zip_read_info_s *pfile_in_zip_read_info = s->pfile_in_zip_read;
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_PARAMERROR;
	}
	if ( pfile_in_zip_read_info->mapped_base == NULL && pfile_in_zip_read_info->read_buffer == NULL ) {
		return UNZ_END_OF_LIST_OF_FILE;
	}
	if ( len == 0 ) {
		return 0;
	}
	if ( buf == NULL ) {
		return UNZ_PARAMERROR;
	}

	// Return type is int; clamp a single read to INT_MAX so it never wraps negative.
	const unsigned maxRead = static_cast<unsigned>( (std::numeric_limits<int>::max)() );
	uint32_t want = ( len > maxRead ) ? static_cast<uint32_t>( maxRead ) : static_cast<uint32_t>( len );
	if ( static_cast<uint64_t>( want ) > pfile_in_zip_read_info->rest_read_uncompressed ) {
		want = static_cast<uint32_t>( pfile_in_zip_read_info->rest_read_uncompressed );
	}

	pfile_in_zip_read_info->stream.next_out = static_cast<uint8_t *>( buf );
	pfile_in_zip_read_info->stream.avail_out = want;

	int err = UNZ_OK;
	uint32_t iRead = 0;

	while ( pfile_in_zip_read_info->stream.avail_out > 0 ) {
		if ( pfile_in_zip_read_info->stream.avail_in == 0 &&
			 pfile_in_zip_read_info->rest_read_compressed > 0 ) {
			if ( pfile_in_zip_read_info->mapped_base != NULL ) {
				static const uint64_t MAX_MAPPED_SLICE = 0x40000000ULL;
				const uint32_t uReadThis = ( pfile_in_zip_read_info->rest_read_compressed > MAX_MAPPED_SLICE )
					? static_cast<uint32_t>( MAX_MAPPED_SLICE )
					: static_cast<uint32_t>( pfile_in_zip_read_info->rest_read_compressed );
				uint64_t filePos = 0;
				if ( !unzlocal_CheckedAdd64( pfile_in_zip_read_info->pos_in_zipfile,
						pfile_in_zip_read_info->byte_before_the_zipfile, filePos ) ||
					 filePos > pfile_in_zip_read_info->mapped_size ||
					 static_cast<uint64_t>( uReadThis ) > pfile_in_zip_read_info->mapped_size - filePos ) {
					return UNZ_BADZIPFILE;
				}
				pfile_in_zip_read_info->pos_in_zipfile += uReadThis;
				pfile_in_zip_read_info->rest_read_compressed -= uReadThis;
				pfile_in_zip_read_info->stream.next_in = pfile_in_zip_read_info->mapped_base + filePos;
				pfile_in_zip_read_info->stream.avail_in = uReadThis;
			} else {
				uint32_t uReadThis = UNZ_BUFSIZE;
				if ( pfile_in_zip_read_info->rest_read_compressed < uReadThis ) {
					uReadThis = static_cast<uint32_t>( pfile_in_zip_read_info->rest_read_compressed );
				}
				if ( uReadThis == 0 ) {
					return UNZ_EOF;
				}
				if ( pfile_in_zip_read_info->seek_needed ) {
					uint64_t seekPos = 0;
					if ( !unzlocal_CheckedAdd64( pfile_in_zip_read_info->pos_in_zipfile,
							pfile_in_zip_read_info->byte_before_the_zipfile, seekPos ) ||
						 !unzlocal_Seek64( pfile_in_zip_read_info->file, seekPos ) ) {
						return UNZ_ERRNO;
					}
					pfile_in_zip_read_info->seek_needed = false;
				}
				if ( fread( pfile_in_zip_read_info->read_buffer, 1, uReadThis, pfile_in_zip_read_info->file ) != uReadThis ) {
					return UNZ_ERRNO;
				}
				pfile_in_zip_read_info->pos_in_zipfile += uReadThis;
				pfile_in_zip_read_info->rest_read_compressed -= uReadThis;

				pfile_in_zip_read_info->stream.next_in = reinterpret_cast<const uint8_t *>( pfile_in_zip_read_info->read_buffer );
				pfile_in_zip_read_info->stream.avail_in = uReadThis;
			}
		}

		if ( pfile_in_zip_read_info->compression_method == 0 ) {
			// A stored entry whose headers claim more uncompressed than compressed
			// bytes runs out of input with output still wanted; stop cleanly.
			if ( pfile_in_zip_read_info->stream.avail_in == 0 &&
				 pfile_in_zip_read_info->rest_read_compressed == 0 ) {
				return ( iRead == 0 ) ? UNZ_EOF : static_cast<int>( iRead );
			}

			const uint32_t uDoCopy = ( pfile_in_zip_read_info->stream.avail_out < pfile_in_zip_read_info->stream.avail_in )
				? pfile_in_zip_read_info->stream.avail_out
				: pfile_in_zip_read_info->stream.avail_in;

			if ( uDoCopy > 0 ) {
				memcpy( pfile_in_zip_read_info->stream.next_out,
					pfile_in_zip_read_info->stream.next_in,
					uDoCopy );
			}

			pfile_in_zip_read_info->crc32 = zng_crc32_z(
				pfile_in_zip_read_info->crc32,
				pfile_in_zip_read_info->stream.next_out,
				uDoCopy );
			pfile_in_zip_read_info->rest_read_uncompressed -= uDoCopy;
			pfile_in_zip_read_info->stream.avail_in -= uDoCopy;
			pfile_in_zip_read_info->stream.avail_out -= uDoCopy;
			pfile_in_zip_read_info->stream.next_out += uDoCopy;
			pfile_in_zip_read_info->stream.next_in += uDoCopy;
			pfile_in_zip_read_info->stream.total_out += uDoCopy;
			pfile_in_zip_read_info->total_out_64 += uDoCopy;
			iRead += uDoCopy;
		} else {
			const uint32_t availOutBefore = pfile_in_zip_read_info->stream.avail_out;
			const uint8_t *bufBefore = pfile_in_zip_read_info->stream.next_out;

#ifdef Z_NO_FLUSH
			err = zng_inflate( &pfile_in_zip_read_info->stream, Z_NO_FLUSH );
#else
			err = zng_inflate( &pfile_in_zip_read_info->stream, Z_SYNC_FLUSH );
#endif

			const uint32_t uOutThis = availOutBefore - pfile_in_zip_read_info->stream.avail_out;
			if ( uOutThis > 0 ) {
				pfile_in_zip_read_info->crc32 = zng_crc32_z(
					pfile_in_zip_read_info->crc32,
					bufBefore,
					uOutThis );
				pfile_in_zip_read_info->rest_read_uncompressed -= uOutThis;
				pfile_in_zip_read_info->total_out_64 += uOutThis;
				iRead += uOutThis;
			}

			if ( err == Z_STREAM_END ) {
				return ( iRead == 0 ) ? UNZ_EOF : static_cast<int>( iRead );
			}
			if ( err != Z_OK ) {
				break;
			}
			if ( uOutThis == 0 && pfile_in_zip_read_info->stream.avail_in == 0 &&
				 pfile_in_zip_read_info->rest_read_compressed == 0 ) {
				return UNZ_BADZIPFILE;
			}
		}
	}

	if ( err == Z_OK ) {
		return static_cast<int>( iRead );
	}
	return err;
}

extern int64_t unztell64( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	file_in_zip_read_info_s *pfile_in_zip_read_info = s->pfile_in_zip_read;
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_PARAMERROR;
	}
	return static_cast<int64_t>( pfile_in_zip_read_info->total_out_64 );
}

extern long unztell( unzFile file )
{
	const int64_t pos = unztell64( file );
	if ( pos < 0 ) {
		return static_cast<long>( pos );
	}
	const int64_t maxLong = static_cast<int64_t>( (std::numeric_limits<long>::max)() );
	if ( pos > maxLong ) {
		return (std::numeric_limits<long>::max)();
	}
	return static_cast<long>( pos );
}

extern int unzeof( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	file_in_zip_read_info_s *pfile_in_zip_read_info = s->pfile_in_zip_read;
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_PARAMERROR;
	}
	return ( pfile_in_zip_read_info->rest_read_uncompressed == 0 ) ? 1 : 0;
}

extern int unzGetLocalExtrafield( unzFile file, void *buf, unsigned len )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	file_in_zip_read_info_s *pfile_in_zip_read_info = s->pfile_in_zip_read;
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_PARAMERROR;
	}

	const uint32_t size_to_read = pfile_in_zip_read_info->size_local_extrafield -
		pfile_in_zip_read_info->pos_local_extrafield;

	if ( buf == NULL ) {
		return static_cast<int>( size_to_read );
	}

	const uint32_t read_now = ( len > size_to_read ) ? size_to_read : static_cast<uint32_t>( len );
	if ( read_now == 0 ) {
		return 0;
	}

	uint64_t seekPos = 0;
	if ( !unzlocal_CheckedAdd64( pfile_in_zip_read_info->offset_local_extrafield,
			pfile_in_zip_read_info->byte_before_the_zipfile, seekPos ) ||
		 !unzlocal_CheckedAdd64( seekPos, pfile_in_zip_read_info->pos_local_extrafield, seekPos ) ) {
		return UNZ_ERRNO;
	}

	if ( pfile_in_zip_read_info->mapped_base != NULL ) {
		if ( seekPos > pfile_in_zip_read_info->mapped_size ||
			 static_cast<uint64_t>( read_now ) > pfile_in_zip_read_info->mapped_size - seekPos ) {
			return UNZ_BADZIPFILE;
		}
		memcpy( buf, pfile_in_zip_read_info->mapped_base + seekPos, read_now );
		pfile_in_zip_read_info->pos_local_extrafield += read_now;
		return static_cast<int>( read_now );
	}

	if ( !unzlocal_Seek64( pfile_in_zip_read_info->file, seekPos ) ) {
		return UNZ_ERRNO;
	}

	if ( fread( buf, 1, read_now, pfile_in_zip_read_info->file ) != read_now ) {
		pfile_in_zip_read_info->seek_needed = true;
		return UNZ_ERRNO;
	}

	pfile_in_zip_read_info->pos_local_extrafield += read_now;
	pfile_in_zip_read_info->seek_needed = true;
	return static_cast<int>( read_now );
}

extern int unzCloseCurrentFile( unzFile file )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );
	file_in_zip_read_info_s *pfile_in_zip_read_info = s->pfile_in_zip_read;
	if ( pfile_in_zip_read_info == NULL ) {
		return UNZ_PARAMERROR;
	}

	int err = UNZ_OK;
	if ( pfile_in_zip_read_info->rest_read_uncompressed == 0 ) {
		if ( pfile_in_zip_read_info->crc32 != pfile_in_zip_read_info->crc32_wait ) {
			err = UNZ_CRCERROR;
		}
	}

	TRYFREE( pfile_in_zip_read_info->read_buffer );
	pfile_in_zip_read_info->read_buffer = NULL;
	if ( pfile_in_zip_read_info->stream_initialised ) {
		zng_inflateEnd( &pfile_in_zip_read_info->stream );
	}
	pfile_in_zip_read_info->stream_initialised = 0;
	TRYFREE( pfile_in_zip_read_info );

	s->pfile_in_zip_read = NULL;
	return err;
}

extern int unzGetGlobalComment( unzFile file, char *szComment, size_t uSizeBuf )
{
	if ( file == NULL ) {
		return UNZ_PARAMERROR;
	}
	unz_s *s = static_cast<unz_s *>( file );

	const size_t uReadThis = ( uSizeBuf > s->gi.size_comment ) ? s->gi.size_comment : uSizeBuf;
	if ( uReadThis > 0 && szComment == NULL ) {
		return UNZ_PARAMERROR;
	}

	uint64_t commentPos = 0;
	if ( !unzlocal_CheckedAdd64( s->central_pos, SIZEEOCD32, commentPos ) ) {
		return UNZ_ERRNO;
	}

	if ( s->mapped_base != NULL ) {
		if ( uReadThis > 0 ) {
			if ( commentPos > s->file_size || static_cast<uint64_t>( uReadThis ) > s->file_size - commentPos ) {
				return UNZ_BADZIPFILE;
			}
			memcpy( szComment, s->mapped_base + commentPos, uReadThis );
		}
	} else {
		if ( !unzlocal_Seek64( s->file, commentPos ) ) {
			return UNZ_ERRNO;
		}

		if ( uReadThis > 0 ) {
			*szComment = '\0';
			if ( fread( szComment, 1, uReadThis, s->file ) != uReadThis ) {
				return UNZ_ERRNO;
			}
		}
	}

	if ( szComment != NULL && uSizeBuf > s->gi.size_comment ) {
		szComment[ s->gi.size_comment ] = '\0';
	}
	return static_cast<int>( uReadThis );
}
