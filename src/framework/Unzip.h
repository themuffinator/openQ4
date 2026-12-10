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

#ifndef __UNZIP_H__
#define __UNZIP_H__

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <zlib-ng.h>

#if defined(STRICTUNZIP) || defined(STRICTZIPUNZIP)
/* like the STRICT of WIN32, we define a pointer that cannot be converted
    from (void*) without cast */
typedef struct TagunzFile__ { int unused; } unzFile__; 
typedef unzFile__ *unzFile;
#else
typedef void* unzFile;
#endif

/* tm_unz contain date/time info */
typedef struct tm_unz_s 
{
	unsigned int tm_sec;            /* seconds after the minute - [0,59] */
	unsigned int tm_min;            /* minutes after the hour - [0,59] */
	unsigned int tm_hour;           /* hours since midnight - [0,23] */
	unsigned int tm_mday;           /* day of the month - [1,31] */
	unsigned int tm_mon;            /* months since January - [0,11] */
	unsigned int tm_year;           /* years - [1980..2044] */
} tm_unz;

/* unz_global_info structure contains global data about the ZIP/ZIP64 file
   read from the End of Central Directory (and ZIP64 EOCD when present). */
typedef struct unz_global_info_s
{
	uint64_t number_entry;          /* total number of entries in the central dir on this disk */
	uint32_t size_comment;          /* size of the global comment of the zipfile */
} unz_global_info;


/* unz_file_info contains information about a file in the ZIP/ZIP64 file */
typedef struct unz_file_info_s
{
	uint32_t version;               /* version made by                 2 bytes */
	uint32_t version_needed;        /* version needed to extract       2 bytes */
	uint32_t flag;                  /* general purpose bit flag        2 bytes */
	uint32_t compression_method;    /* compression method              2 bytes */
	uint32_t dosDate;               /* last mod file date in Dos fmt   4 bytes */
	uint32_t crc;                   /* crc-32                          4 bytes */
	uint64_t compressed_size;       /* compressed size                 4 or 8 bytes (Zip64) */
	uint64_t uncompressed_size;     /* uncompressed size               4 or 8 bytes (Zip64) */
	uint32_t size_filename;         /* filename length                 2 bytes */
	uint32_t size_file_extra;       /* extra field length              2 bytes */
	uint32_t size_file_comment;     /* file comment length             2 bytes */

	uint32_t disk_num_start;        /* disk number start               2 or 4 bytes (Zip64) */
	uint32_t internal_fa;           /* internal file attributes        2 bytes */
	uint32_t external_fa;           /* external file attributes        4 bytes */

	tm_unz tmu_date;
} unz_file_info;

/* unz_file_info_internal contains internal info about a file in zipfile */
typedef struct unz_file_info_internal_s
{
	uint64_t offset_curfile;        /* relative offset of local header 4 or 8 bytes (Zip64) */
} unz_file_info_internal;


/* file_in_zip_read_info_s contains internal information about a file in zipfile,
   when reading and decompressing it */
typedef struct
{
	char  *read_buffer;             /* internal buffer for compressed data */
	zng_stream stream;              /* zlib-ng stream structure for inflate */

	uint64_t pos_in_zipfile;        /* position in bytes in the zipfile, for 64-bit seek */
	uint32_t stream_initialised;    /* flag set if stream structure is initialised */

	uint64_t offset_local_extrafield;/* offset of the local extra field */
	uint32_t size_local_extrafield; /* size of the local extra field */
	uint32_t pos_local_extrafield;  /* position in the local extra field in read */

	uint32_t crc32;                 /* crc32 of all data uncompressed */
	uint32_t crc32_wait;            /* crc32 we must obtain after decompress all */
	uint64_t rest_read_compressed;  /* number of bytes to be decompressed */
	uint64_t rest_read_uncompressed;/* number of bytes to be obtained after decomp */
	uint64_t total_out_64;          /* uncompressed bytes produced so far */
	FILE* file;                     /* io structure of the zipfile */
	uint32_t compression_method;    /* compression method (0==store, Z_DEFLATED==8) */
	uint64_t byte_before_the_zipfile;/* bytes before the zipfile (>0 for sfx) */
	bool     seek_needed;           /* seek to pos_in_zipfile before next compressed read */
	const uint8_t* mapped_base;     /* borrowed read-only mapped archive view, or NULL */
	uint64_t mapped_size;           /* total mapped archive size for bounds checks */
} file_in_zip_read_info_s;


/* unz_s contains internal information about the zipfile */
typedef struct
{
	FILE* file;                     /* io structure of the zipfile (NULL when memory-mapped) */
	const uint8_t* mapped_base;     /* read-only mapped archive base, or NULL */
	void*    mapped_owner;          /* opaque ref-counted mapping owner, or NULL */
	unz_global_info gi;             /* public global information */
	uint64_t byte_before_the_zipfile;/* bytes before the zipfile (>0 for sfx) */
	uint64_t num_file;              /* number of the current file in the zipfile */
	uint64_t pos_in_central_dir;    /* pos of the current file in the central dir */
	uint32_t current_file_ok;       /* flag about the usability of the current file */
	uint64_t central_pos;           /* position of the end of central dir record (EOCD) */
	uint64_t file_size;             /* total size of the zipfile on disk */
	bool     is_zip64;              /* true when opened through a ZIP64 EOCD */

	uint64_t size_central_dir;      /* size of the central directory */
	uint64_t offset_central_dir;    /* offset of start of central directory with
	                                   respect to the starting disk number */

	unz_file_info cur_file_info;    /* public info about the current file in zip */
	unz_file_info_internal cur_file_info_internal; /* private info about it */
	file_in_zip_read_info_s* pfile_in_zip_read;    /* structure about the current
	                                                  file if we are decompressing it */
} unz_s;

#define UNZ_OK                                  (0)
#define UNZ_END_OF_LIST_OF_FILE (-100)
#define UNZ_ERRNO               (Z_ERRNO)
#define UNZ_EOF                 (0)
#define UNZ_PARAMERROR                  (-102)
#define UNZ_BADZIPFILE                  (-103)
#define UNZ_INTERNALERROR               (-104)
#define UNZ_CRCERROR                    (-105)

#define UNZ_CASESENSITIVE		1
#define UNZ_NOTCASESENSITIVE	2
#define UNZ_OSDEFAULTCASE		0

extern int unzStringFileNameCompare (const char* fileName1, const char* fileName2, int iCaseSensitivity);

/*
   Compare two filename (fileName1,fileName2).
   If iCaseSensitivity = 1, comparison is case sensitive (like strcmp)
   If iCaseSensitivity = 2, comparison is case insensitive (like strcmpi
                            or strcasecmp)
   If iCaseSensitivity = 0, case sensitivity is default of your operating system
                            (like 1 on Unix, 2 on Windows)
*/

extern unzFile unzOpen (const char *path);
extern unzFile unzReOpen (const char* path, unzFile file);

/*
  unzReOpen takes an idle read handle of the same pack path when one is
  available, and unzClose of a reopened handle returns it to that idle list.
  unzSetHandleReuse turns this on or off; unzReleaseIdleHandles closes a
  pack's idle handles and retires the ones its readers still hold. Call it
  before the pack's own handle is closed.
*/
extern void unzSetHandleReuse (bool enable);
extern void unzReleaseIdleHandles (const char* path);
extern void unzSetMemoryMapping (bool enable);
extern bool unzIsMemoryMapped (unzFile file);

/*
  Open a Zip or Zip64 file. path contains the full pathname.
  If the zipfile cannot be opened (file doesn't exist or is not valid), the
  return value is NULL.
  Else, the return value is a unzFile Handle, usable with other functions
  of this unzip package.
*/

extern int unzClose (unzFile file);

/*
  Close a ZipFile opened with unzOpen/unzReOpen.
  If a member inside the Zip is currently open, it is closed first.
  Returns UNZ_OK if there is no problem.
*/

extern int unzGetGlobalInfo (unzFile file, unz_global_info *pglobal_info);

/*
  Write info about the ZipFile in the *pglobal_info structure.
  Returns UNZ_OK if there is no problem.
*/

extern int unzGetGlobalComment (unzFile file, char *szComment, size_t uSizeBuf);

/*
  Get the global comment string of the ZipFile, in the szComment buffer.
  uSizeBuf is the size of the szComment buffer.
  Returns the number of bytes copied or an error code <0.
*/


/***************************************************************************/
/* Unzip package allows browsing the directory of the zipfile */

extern int unzGoToFirstFile (unzFile file);

/*
  Set the current file of the zipfile to the first file.
  Returns UNZ_OK if there is no problem, UNZ_END_OF_LIST_OF_FILE if empty.
*/

extern int unzGoToNextFile (unzFile file);

/*
  Set the current file of the zipfile to the next file.
  Returns UNZ_OK if there is no problem, UNZ_END_OF_LIST_OF_FILE at end.
*/

extern int unzGetCurrentFileInfoPosition (unzFile file, uint64_t *pos );

/*
  Get the 64-bit central-directory offset of the current file in the zip.
  Returns UNZ_OK if there is no problem.
*/

extern int unzSetCurrentFileInfoPosition (unzFile file, uint64_t pos );

/*
  Set the 64-bit central-directory offset of the current file in the zip.
  Returns UNZ_OK if there is no problem.
*/

extern int unzLocateFile (unzFile file, const char *szFileName, int iCaseSensitivity);

/*
  Try to locate the file szFileName in the zipfile.
  Returns UNZ_OK if found (it becomes the current file),
  UNZ_END_OF_LIST_OF_FILE if not found.
*/

extern int unzGetCurrentFileInfo (unzFile file, unz_file_info *pfile_info, char *szFileName, size_t fileNameBufferSize, void *extraField, size_t extraFieldBufferSize, char *szComment, size_t commentBufferSize);

/*
  Get info about the current file.
*/

/***************************************************************************/
/* For reading the content of the current member */

extern int unzOpenCurrentFile (unzFile file);
extern int unzCloseCurrentFile (unzFile file);
extern int unzReadCurrentFile (unzFile file, void* buf, unsigned len);
extern int64_t unztell64 (unzFile file);
extern long unztell (unzFile file);
extern int unzeof (unzFile file);
extern int unzGetLocalExtrafield (unzFile file, void* buf, unsigned len);

#endif /* __UNZIP_H__ */
