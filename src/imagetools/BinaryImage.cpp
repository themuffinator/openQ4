/*
===========================================================================

Doom 3 BFG Edition GPL Source Code
Copyright (C) 1993-2012 id Software LLC, a ZeniMax Media company. 

This file is part of the Doom 3 BFG Edition GPL Source Code ("Doom 3 BFG Edition Source Code").  

Doom 3 BFG Edition Source Code is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Doom 3 BFG Edition Source Code is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Doom 3 BFG Edition Source Code.  If not, see <http://www.gnu.org/licenses/>.

In addition, the Doom 3 BFG Edition Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU General Public License which accompanied the Doom 3 BFG Edition Source Code.  If not, please request a copy in writing from id Software at the address below.

If you have questions concerning this license or the applicable additional terms, you may contact in writing id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

===========================================================================
*/



/*
================================================================================================

	idBinaryImage

================================================================================================
*/

#include "../renderer/Image.h"
#include "../idlib/CryptoHash.h"
#include "DXT/DXTCodec.h"
#include "ETC/ETCCodec.h"
#include "Color/ColorSpace.h"

#include <thread>
#include <vector>

idCVar image_highQualityCompression( "image_highQualityCompression", "0", CVAR_BOOL, "Use high quality (slow) compression" );
idCVar image_writeGeneratedImages( "image_writeGeneratedImages", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "write generated binary image cache files during runtime loads" );
idCVar image_showGeneratedImageWrites( "image_showGeneratedImageWrites", "0", CVAR_RENDERER | CVAR_BOOL, "print each generated binary image cache write" );

static const int MAX_BINARY_IMAGE_DIMENSION = 32768;
static const int MAX_BINARY_IMAGE_LEVELS = 32;
static const int MAX_BINARY_IMAGE_DATA_SIZE = 1 << 30;

/*
========================
R_ShouldWriteGeneratedImages

Only the CPU decode/compress path reaches WriteGeneratedFile - anything served
straight from a precompressed DDS bypasses the generated file entirely - so this
caches exactly the images that are expensive to produce. On stock retail data
that is a few dozen image programs (~17 MB for a large single-player map);
without a usable DDS fast path (no S3TC, image_usePrecompressedTextures 0 or 2,
cube maps, custom content) it is the whole set.

This defaults on because the cache is otherwise never populated: no generated/
tree ships, and com_productionMode is 0 for players, so leaving writes off meant
every load re-decoded and re-compressed the same sources and threw the result
away. Measured on maps/game/mcc_1, steady-state loads: ~10.5s -> ~7.8s with
retail DDS available, and ~19.1s -> ~6.4s without it. The cache costs ~17 MB per
map on retail data, but ~550 MB per map when the whole set has to go through the
CPU path, and each distinct downsize signature stores its own copy.
========================
*/
static bool R_ShouldWriteGeneratedImages() {
	return image_writeGeneratedImages.GetBool() || cvarSystem->GetCVarBool( "com_makingBuild" );
}

/*
========================
R_MakeCompactBinaryImageFileName

The ordinary generated qpath remains the public/cache-package identity. This
fixed-length secondary identity is consulted only after that cache is absent or
invalid, and is written only after the ordinary savepath cannot be opened. This
lets deeply nested save roots populate a runtime cache without changing existing
generated-tree priority. The version covers both normalization and path layout;
bump it if either changes.
========================
*/
static void R_MakeCompactBinaryImageFileName( idStr &compactFileName, const char *logicalName ) {
	idStr normalizedName = logicalName != NULL ? logicalName : "";
	normalizedName.BackSlashesToSlashes();
	normalizedName.ToLower();

	std::uint8_t digest[ idCrypto::SHA256_DIGEST_BYTES ];
	idCrypto::SHA256( normalizedName.c_str(), normalizedName.Length(), digest );

	static const char hexDigits[] = "0123456789abcdef";
	char digestHex[ 16 * 2 + 1 ];
	for ( int i = 0; i < 16; i++ ) {
		digestHex[ i * 2 + 0 ] = hexDigits[ digest[ i ] >> 4 ];
		digestHex[ i * 2 + 1 ] = hexDigits[ digest[ i ] & 15 ];
	}
	digestHex[ sizeof( digestHex ) - 1 ] = '\0';
	compactFileName = va( "generated/images/_compact/v1/%s.bimage", digestHex );
}

static bool R_BinaryImageFormatIsBlockCompressed( textureFormat_t format ) {
	return BytesPerBlockForFormat( format ) > 0;
}

static int R_BinaryImageMinimumDataSize( textureFormat_t format, int width, int height ) {
	if ( width <= 0 || height <= 0 ) {
		return 0;
	}

	const int bitsForFormat = BitsForFormat( format );
	if ( bitsForFormat <= 0 ) {
		return 0;
	}

	int64 dataSize = 0;
	if ( R_BinaryImageFormatIsBlockCompressed( format ) ) {
		const int64 blocksWide = Max( (int64)1, ( (int64)width + 3 ) >> 2 );
		const int64 blocksHigh = Max( (int64)1, ( (int64)height + 3 ) >> 2 );
		const int64 bytesPerBlock = BytesPerBlockForFormat( format );
		dataSize = blocksWide * blocksHigh * bytesPerBlock;
	} else {
		dataSize = ( (int64)width * height * bitsForFormat + 7 ) / 8;
	}

	if ( dataSize <= 0 || dataSize > MAX_BINARY_IMAGE_DATA_SIZE ) {
		return 0;
	}
	return (int)dataSize;
}

/*
========================
idBinaryImage::Clear
========================
*/
void idBinaryImage::Clear() {
    fileContent = {}; observedBinaryContent = {}; hasObservedBinaryContent = false; loadedFileBytes = 0; fileDepth = 1;
	images.Clear();
	if ( loadedFileData != NULL ) {
		Mem_Free( loadedFileData );
		loadedFileData = NULL;
	}
	memset( &fileData, 0, sizeof( fileData ) );
}

static void R_PadRGBAImageTo4x4Blocks( const byte *src, int width, int height,
		byte *dest, int paddedWidth, int paddedHeight ) {
	assert( width > 0 && height > 0 && paddedWidth >= width && paddedHeight >= height );
	for ( int y = 0; y < paddedHeight; ++y ) {
		const byte *sourceRow = src + (size_t)Min( y, height - 1 ) * width * 4;
		byte *destRow = dest + (size_t)y * paddedWidth * 4;
		memcpy( destRow, sourceRow, (size_t)width * 4 );
		for ( int x = width; x < paddedWidth; ++x ) {
			memcpy( destRow + (size_t)x * 4, sourceRow + (size_t)( width - 1 ) * 4, 4 );
		}
	}
}

/*
========================
R_EncodeBlockLevel

Block-compresses one padded level (width and height multiples of four),
splitting it into bands of whole block rows across threads once it is big
enough to repay starting them. Every encoder Load2DFromMemory uses works one
4x4 block at a time and carries nothing from one block to the next, so the
bands write exactly the bytes a single pass would: the generated cache stays
byte-identical whatever the core count.

The encode is the dominant cost of a first visit that decodes: ETC2 on an
S3TC-less phone, image_useCompression on a texture pack, the RXGB rebuild of
a replaced bump map. A 2048x2048 DXT5 level is ~260,000 blocks.

A thread that cannot be started leaves its band to the calling thread, so a
refusal only costs speed.
========================
*/
template< typename encode_t >
static void R_EncodeBlockLevel( const byte *src, byte *dst, int width, int height, int bytesPerBlock, const encode_t &encode ) {
	const int64 R_PARALLEL_ENCODE_MIN_BLOCKS = 128 * 128;	// a 512x512 level
	const int R_PARALLEL_ENCODE_MIN_BAND_ROWS = 16;			// block rows per band
	const int R_PARALLEL_ENCODE_MAX_THREADS = 8;
	const int blocksWide = width / 4;
	const int blockRows = height / 4;
	int bands = 1;
	// An image worker (a tape replay) is already one of several parallel
	// decodes; banding inside it oversubscribes the cores and slows the main
	// thread's file reads, which a texture reload waits on.
	if ( (int64)blocksWide * blockRows >= R_PARALLEL_ENCODE_MIN_BLOCKS && !R_ImageFileTapeReplaying() ) {
		const int cores = (int)std::thread::hardware_concurrency();
		bands = Min( Max( 1, cores ), R_PARALLEL_ENCODE_MAX_THREADS );
		bands = Min( bands, Max( 1, blockRows / R_PARALLEL_ENCODE_MIN_BAND_ROWS ) );
	}
	if ( bands <= 1 ) {
		encode( src, dst, width, height );
		return;
	}

	const int rowsPerBand = ( blockRows + bands - 1 ) / bands;
	auto encodeBand = [&]( int band ) {
		const int firstRow = band * rowsPerBand;
		const int rows = Min( rowsPerBand, blockRows - firstRow );
		if ( rows > 0 ) {
			encode( src + (size_t)firstRow * 4 * width * 4, dst + (size_t)firstRow * blocksWide * bytesPerBlock, width, rows * 4 );
		}
	};
	std::vector<std::thread> workers;
	// joins on every exit, so an unwinding band never leaves a joinable thread
	struct JoinWorkers { std::vector<std::thread> &threads; ~JoinWorkers() { for ( std::thread &t : threads ) { if ( t.joinable() ) { t.join(); } } } } joinWorkers{ workers };
	int started = 1;	// band 0 is this thread's
	try {
		workers.reserve( (size_t)bands - 1 );
		for ( ; started < bands; started++ ) {
			workers.emplace_back( encodeBand, started );
		}
	} catch ( ... ) {
		// fewer threads than planned: the bands that never started run here
	}
	encodeBand( 0 );
	for ( int band = started; band < bands; band++ ) {
		encodeBand( band );
	}
}

/*
========================
idBinaryImage::Load2DFromMemory
========================
*/
bool idBinaryImage::Load2DFromMemory( int width, int height, const byte * pic_const, int numLevels, textureFormat_t & textureFormatOutput, textureColor_t & colorFormatOutput, bool gammaMips, bool filterNeutralAlpha ) {
    Clear();
    if (!pic_const || width < 1 || height < 1 || width > MAX_BINARY_IMAGE_DIMENSION || height > MAX_BINARY_IMAGE_DIMENSION ||
        uint64_t(width) * uint64_t(height) * 4 > uint64_t(MAX_BINARY_IMAGE_DATA_SIZE) ||
        numLevels < 1 || numLevels > MAX_BINARY_IMAGE_LEVELS) return false;
    int maxLevels = 1;
    for (int size = Max(width, height); size > 1; size >>= 1) ++maxLevels;
    if (numLevels > maxLevels) return false;
    bool complete = false;
    struct Rollback { idBinaryImage& image; bool& complete; ~Rollback() { if (!complete) image.Clear(); } } rollback{*this, complete};
    textureFormat_t textureFormat = textureFormatOutput;
    textureColor_t colorFormat = colorFormatOutput;

	fileData.textureType = TT_2D;
	fileData.format = textureFormat;
	fileData.colorFormat = colorFormat;
	fileData.width = width;
	fileData.height = height;
	fileData.numLevels = numLevels;

	// Work from the caller's buffer directly; take a mutable copy only when a
	// color-format conversion has to rewrite the source pixels. 'pic' becomes
	// owned at the first buffer this function allocates (the conversion copy or
	// the first mip downsample).
	const byte * pic = pic_const;
	bool picOwned = false;
    struct ReleasePixels { const byte*& pic; bool& owned; ~ReleasePixels() { if (owned) Mem_Free((void*)pic); } } releasePixels{pic, picOwned};

	const bool needsMutableCopy =
		( colorFormat == CFM_YCOCG_DXT5 ) ||
		( colorFormat == CFM_NORMAL_DXT5 ) ||
		( colorFormat == CFM_GREEN_ALPHA );
	if ( needsMutableCopy ) {
		byte * converted = (byte *)Mem_Alloc( width * height * 4 );
        if (!converted) return false;
        pic = converted; picOwned = true;
		memcpy( converted, pic_const, width * height * 4 );
		if ( colorFormat == CFM_YCOCG_DXT5 ) {
			// convert the image data to YCoCg and use the YCoCgDXT5 compressor
			idColorSpace::ConvertRGBToCoCg_Y( converted, converted, width, height );
		} else if ( colorFormat == CFM_NORMAL_DXT5 ) {
			// Quake 4's RXGB layout, which every interaction path reads: X in
			// alpha, Y in green, Z kept in blue (the classic decode uses it, so
			// BFG's two-channel layout with blue zeroed would light it wrongly)
			for ( int i = 0; i < width * height; i++ ) {
				converted[i*4+3] = converted[i*4+0];
				converted[i*4+0] = 0;
			}
		} else {
			for ( int i = 0; i < width * height; i++ ) {
				converted[i*4+1] = converted[i*4+3];
				converted[i*4+0] = 0;
				converted[i*4+2] = 0;
				converted[i*4+3] = 0;
			}
		}
	}

	int	scaledWidth = width;
	int scaledHeight = height;
	images.SetNum( numLevels );
	for ( int level = 0; level < images.Num(); level++ ) {
		idBinaryImageData &img = images[ level ];
		const byte *uploadPic = pic;
        byte *filtered = NULL, *padded = NULL;
        struct ReleaseLevel { byte*& filtered; byte*& padded; ~ReleaseLevel() { if (filtered) Mem_Free(filtered); if (padded) Mem_Free(padded); } } releaseLevel{filtered, padded};

		if ( filterNeutralAlpha ) {
			filtered = (byte *)Mem_Alloc( scaledWidth * scaledHeight * 4 );
            if (!filtered) return false;
			memcpy( filtered, pic, scaledWidth * scaledHeight * 4 );
			R_ApplyFilterNeutralAlpha( filtered, scaledWidth * scaledHeight );
			uploadPic = filtered;
		}

		// Images that are going to be block compressed and aren't multiples of 4
		// need to be padded out before compressing. ETC2 and EAC use the same
		// 4x4 blocks as DXT, so they take the same padding.
		const byte * dxtPic = uploadPic;
		int	dxtWidth = 0;
		int	dxtHeight = 0;
		if ( textureFormat == FMT_DXT5 || textureFormat == FMT_DXT1 ||
			 textureFormat == FMT_ETC2_RGB8 || textureFormat == FMT_ETC2_RGBA8 ||
			 textureFormat == FMT_EAC_RG11 ) {
			if ( ( scaledWidth & 3 ) || ( scaledHeight & 3 ) ) {
				dxtWidth = ( scaledWidth + 3 ) & ~3;
				dxtHeight = ( scaledHeight + 3 ) & ~3;
				padded = (byte *)Mem_Alloc( dxtWidth*4*dxtHeight );
                if (!padded) return false;
				// Out-of-image texels still influence the block fit. Replicate the
				// edge instead of introducing black/transparent samples, especially
				// for the 1x1 and 2x2 mip levels used by distant surfaces.
				R_PadRGBAImageTo4x4Blocks( uploadPic, scaledWidth, scaledHeight, padded, dxtWidth, dxtHeight );
				dxtPic = padded;
			} else {
				dxtPic = uploadPic;
				dxtWidth = scaledWidth;
				dxtHeight = scaledHeight;
			}
		}

		img.level = level;
		img.destZ = 0;
		img.width = scaledWidth;
		img.height = scaledHeight;

		// compress data or convert floats as necessary; each band of a block
		// encode takes its own encoder (see R_EncodeBlockLevel)
		const bool highQuality = image_highQualityCompression.GetBool();
		if ( textureFormat == FMT_DXT1 ) {
			img.Alloc( dxtWidth * dxtHeight / 2 );
            if (!img.data) return false;
			R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 8, [highQuality]( const byte *s, byte *d, int w, int h ) {
				idDxtEncoder dxt;
				if ( highQuality ) {
					dxt.CompressImageDXT1HQ( s, d, w, h );
				} else {
					dxt.CompressImageDXT1Fast( s, d, w, h );
				}
			} );
		} else if ( textureFormat == FMT_DXT5 ) {
			img.Alloc( dxtWidth * dxtHeight );
            if (!img.data) return false;
			if ( colorFormat == CFM_YCOCG_DXT5 ) {
				R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 16, [highQuality]( const byte *s, byte *d, int w, int h ) {
					idDxtEncoder dxt;
					if ( highQuality ) {
						dxt.CompressYCoCgDXT5HQ( s, d, w, h );
					} else {
						dxt.CompressYCoCgDXT5Fast( s, d, w, h );
					}
				} );
			} else {
				// CFM_NORMAL_DXT5 was already swizzled to RXGB above, and its
				// colour block carries Y and Z, so it encodes as plain DXT5
				if ( colorFormat != CFM_NORMAL_DXT5 ) {
					fileData.colorFormat = colorFormat = CFM_DEFAULT;
				}
				R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 16, [highQuality]( const byte *s, byte *d, int w, int h ) {
					idDxtEncoder dxt;
					if ( highQuality ) {
						dxt.CompressImageDXT5HQ( s, d, w, h );
					} else {
						dxt.CompressImageDXT5Fast( s, d, w, h );
					}
				} );
			}
		} else if ( textureFormat == FMT_ETC2_RGB8 ) {
			img.Alloc( dxtWidth * dxtHeight / 2 );
            if (!img.data) return false;
			R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 8, []( const byte *s, byte *d, int w, int h ) {
				idEtcEncoder etc;
				etc.CompressImageETC2_RGB8( s, d, w, h );
			} );
		} else if ( textureFormat == FMT_ETC2_RGBA8 ) {
			img.Alloc( dxtWidth * dxtHeight );
            if (!img.data) return false;
			R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 16, []( const byte *s, byte *d, int w, int h ) {
				idEtcEncoder etc;
				etc.CompressImageETC2_RGBA8( s, d, w, h );
			} );
		} else if ( textureFormat == FMT_EAC_RG11 ) {
			// Normal maps only, and they reach here with X already in red and Y
			// in green: LoadDDS's RXGB branch moves X from alpha into red, and
			// R_HeightmapToNormalMap builds it that way. The CFM_NORMAL_DXT5
			// pre-swizzle above would move X into alpha, but DeriveOpts only ever
			// pairs this format with CFM_DEFAULT, so it does not run.
			img.Alloc( dxtWidth * dxtHeight );
            if (!img.data) return false;
			R_EncodeBlockLevel( dxtPic, img.data, dxtWidth, dxtHeight, 16, []( const byte *s, byte *d, int w, int h ) {
				idEtcEncoder etc;
				etc.CompressImageEAC_RG11( s, d, w, h );
			} );
		} else if ( textureFormat == FMT_LUM8 || textureFormat == FMT_INT8 ) {
			// LUM8 and INT8 just read the red channel
			img.Alloc( scaledWidth * scaledHeight );
            if (!img.data) return false;
			for ( int i = 0; i < img.dataSize; i++ ) {
				img.data[ i ] = uploadPic[ i * 4 ];
			}
		} else if ( textureFormat == FMT_ALPHA ) {
			// ALPHA reads the alpha channel
			img.Alloc( scaledWidth * scaledHeight );
            if (!img.data) return false;
			for ( int i = 0; i < img.dataSize; i++ ) {
				img.data[ i ] = uploadPic[ i * 4 + 3 ];
			}
		} else if ( textureFormat == FMT_L8A8 ) {
			// L8A8 reads the alpha and red channels
			img.Alloc( scaledWidth * scaledHeight * 2 );
            if (!img.data) return false;
			for ( int i = 0; i < img.dataSize / 2; i++ ) {
				img.data[ i * 2 + 0 ] = uploadPic[ i * 4 + 0 ];
				img.data[ i * 2 + 1 ] = uploadPic[ i * 4 + 3 ];
			}
		} else if ( textureFormat == FMT_RGB565 ) {
			img.Alloc( scaledWidth * scaledHeight * 2 );
            if (!img.data) return false;
			for ( int i = 0; i < img.dataSize / 2; i++ ) {
				unsigned short color = ( ( uploadPic[ i * 4 + 0 ] >> 3 ) << 11 ) | ( ( uploadPic[ i * 4 + 1 ] >> 2 ) << 5 ) | ( uploadPic[ i * 4 + 2 ] >> 3 );
				img.data[ i * 2 + 0 ] = ( color >> 8 ) & 0xFF;
				img.data[ i * 2 + 1 ] = color & 0xFF;
			}
		} else {
			if ( textureFormat != FMT_SRGBA8 ) { textureFormat = FMT_RGBA8; }
			fileData.format = textureFormat;
			img.Alloc( scaledWidth * scaledHeight * 4 );
            if (!img.data) return false;
			memcpy( img.data, uploadPic, img.dataSize );
		}

        if (padded) { Mem_Free(padded); padded = NULL; }
        if (filtered) { Mem_Free(filtered); filtered = NULL; }

		// downsample for the next level; the final level has no next level to feed
		if ( level + 1 < images.Num() ) {
			byte * shrunk = NULL;
			if ( textureFormat == FMT_SRGBA8 ) {
				shrunk = R_MipMapWithSRGB( pic, scaledWidth, scaledHeight );
			} else if ( gammaMips ) {
				shrunk = R_MipMapWithGamma( pic, scaledWidth, scaledHeight );
			} else {
				shrunk = R_MipMap( pic, scaledWidth, scaledHeight );
			}
			if (!shrunk) return false;
			if ( picOwned ) {
				Mem_Free( (void *)pic );
			}
			pic = shrunk;
			picOwned = true;
		}

		scaledWidth = Max( 1, scaledWidth >> 1 );
		scaledHeight = Max( 1, scaledHeight >> 1 );
	}

    textureFormatOutput = textureFormat;
    colorFormatOutput = colorFormat;
    complete = true;
    return true;
}

/*
========================
PadImageTo4x4

DXT Compression requres a complete 4x4 block, even if the GPU will only be sampling
a subset of it, so pad to 4x4 with replicated texels to maximize compression.
========================
*/
static void PadImageTo4x4( const byte *src, int width, int height, byte dest[64] ) {
	// we probably will need to support this for non-square images, but I'll address
	// that when needed
	assert( width <= 4 && height <= 4 );
	assert( width > 0 && height > 0 );

	for ( int y = 0 ; y < 4 ; y++ ) {
		int	sy = y % height;
		for ( int x = 0 ; x < 4 ; x++ ) {
			int	sx = x % width;
			for ( int c = 0 ; c < 4 ; c++ ) {
				dest[(y*4+x)*4+c] = src[(sy*width+sx)*4+c];
			}
		}
	}
}

/*
========================
idBinaryImage::Load2DFromOwnedCompressedData

Takes ownership of fileBuffer, which must come from this binary's Mem_Alloc
family: Clear() releases it with Mem_Free (never hand over a
fileSystem->ReadFile buffer - in renderer-module builds that is a different
heap). Each level becomes a view into the buffer, mirroring
LoadFromGeneratedFile, so no per-level copies are made.
========================
*/
void idBinaryImage::Load2DFromOwnedCompressedData( int width, int height, int numLevels, textureFormat_t textureFormat, textureColor_t colorFormat, byte *fileBuffer, const int *levelOffsets, const int *levelSizes ) {
	Clear();

	fileData.textureType = TT_2D;
	fileData.format = textureFormat;
	fileData.colorFormat = colorFormat;
	fileData.width = width;
	fileData.height = height;
	fileData.numLevels = numLevels;

	// Reserve all image entries before taking ownership: the caller retains
    // the buffer if an allocation unwinds this method.
    images.SetNum( numLevels );
    loadedFileData = fileBuffer;
	int levelWidth = width;
	int levelHeight = height;
	for ( int level = 0; level < numLevels; level++ ) {
		idBinaryImageData &img = images[ level ];
		img.level = level;
		img.destZ = 0;
		img.width = levelWidth;
		img.height = levelHeight;
		img.SetExternalData( loadedFileData + levelOffsets[ level ], levelSizes[ level ] );

		levelWidth = Max( 1, levelWidth >> 1 );
		levelHeight = Max( 1, levelHeight >> 1 );
	}
}

/*
========================
idBinaryImage::LoadLayeredFromOwnedCompressedData

As Load2DFromOwnedCompressedData, for a volume (TT_3D) or a 2D texture
array (TT_2D_ARRAY). Every slice or layer of every level is one image, at
destZ = its slice or layer, and offsets / sizes hold one entry for each,
level-major: level 0's R_ImageLevelDepth( type, depth, 0 ) entries, then
level 1's, and so on. A volume's slice count halves with each level, an
array's layer count does not. Every backend uploads each image to its slice
or layer, as it uploads a cube face to its face.
========================
*/
void idBinaryImage::LoadLayeredFromOwnedCompressedData( textureType_t textureType, int width, int height, int depth, int numLevels, textureFormat_t textureFormat, textureColor_t colorFormat, byte *fileBuffer, const int *offsets, const int *sizes ) {
	Clear();
	assert( textureType == TT_3D || textureType == TT_2D_ARRAY );

	fileData.textureType = textureType;
	fileData.format = textureFormat;
	fileData.colorFormat = colorFormat;
	fileData.width = width;
	fileData.height = height;
	fileData.numLevels = numLevels;
	fileDepth = Max( 1, depth );

	int count = 0;
	for ( int level = 0; level < numLevels; level++ ) {
		count += R_ImageLevelDepth( textureType, fileDepth, level );
	}
	// Reserve all image entries before taking ownership, as above.
	images.SetNum( count );
	loadedFileData = fileBuffer;
	int index = 0;
	for ( int level = 0; level < numLevels; level++ ) {
		const int levelDepth = R_ImageLevelDepth( textureType, fileDepth, level );
		for ( int z = 0; z < levelDepth; z++, index++ ) {
			idBinaryImageData &img = images[ index ];
			img.level = level;
			img.destZ = z;
			img.width = Max( 1, width >> level );
			img.height = Max( 1, height >> level );
			img.SetExternalData( loadedFileData + offsets[ index ], sizes[ index ] );
		}
	}
}

/*
========================
idBinaryImage::LoadCubeFromMemory
========================
*/
bool idBinaryImage::LoadCubeFromMemory( int width, const byte * pics[6], int numLevels, textureFormat_t & textureFormatOutput, bool gammaMips ) {
    Clear();
    // No partial binary cube may reach a renderer. Inputs remain borrowed.
    if (!pics || width < 1 || width > MAX_BINARY_IMAGE_DIMENSION ||
        uint64_t(width) * uint64_t(width) * 4 > uint64_t(MAX_BINARY_IMAGE_DATA_SIZE) ||
        numLevels < 1 || numLevels > MAX_BINARY_IMAGE_LEVELS) return false;
    int maxLevels = 1;
    for (int size = width; size > 1; size >>= 1) ++maxLevels;
    if (numLevels > maxLevels) return false;
    for (int side = 0; side < 6; ++side) if (!pics[side]) return false;
    bool complete = false;
    struct Rollback { idBinaryImage& image; bool& complete; ~Rollback() { if (!complete) image.Clear(); } } rollback{*this, complete};
    textureFormat_t textureFormat = textureFormatOutput;

	fileData.textureType = TT_CUBIC;
	fileData.format = textureFormat;
	fileData.colorFormat = CFM_DEFAULT;
	fileData.height = fileData.width = width;
	fileData.numLevels = numLevels;

	images.SetNum( fileData.numLevels * 6 );

	for ( int side = 0; side < 6; side++ ) {
		const byte *orig = pics[side];
        const byte *pic = orig;
        struct ReleaseMip { const byte*& pic; const byte* original; ~ReleaseMip() { if (pic != original) Mem_Free((void*)pic); } } releaseMip{pic, orig};
		int	scaledWidth = fileData.width;
		for ( int level = 0; level < fileData.numLevels; level++ ) {
			// compress data or convert floats as necessary
			idBinaryImageData &img = images[ level * 6 + side ];

            // Block compression also needs padding for odd extents >= 4,
            // not just the final 1x1/2x2 mips. Headers retain logical dimensions.
            ALIGN16(byte smallBlock[64]);
            int padSize = scaledWidth;
            const byte *padSrc = pic;
            byte *padding = NULL;
            struct ReleasePadding { byte*& pixels; ~ReleasePadding() { if (pixels) Mem_Free(pixels); } } releasePadding{padding};
            if (textureFormat == FMT_DXT1 || textureFormat == FMT_DXT5) {
                padSize = (scaledWidth + 3) & ~3;
                if (scaledWidth < 4) {
                    // Preserve the existing repeated small-mip texels exactly.
                    PadImageTo4x4(pic, scaledWidth, scaledWidth, smallBlock);
                    padSrc = smallBlock;
                } else if (padSize != scaledWidth) {
                    padding = (byte*)Mem_Alloc(size_t(padSize) * size_t(padSize) * 4);
                    if (!padding) return false;
                    R_PadRGBAImageTo4x4Blocks(pic, scaledWidth, scaledWidth, padding, padSize, padSize);
                    padSrc = padding;
                }
            }

			img.level = level;
			img.destZ = side;
			// The header describes the logical mip; only the compressed payload
			// is rounded up to complete blocks. Cache validation and uploads use
			// these dimensions even for the final 2x2 and 1x1 cube levels.
			img.width = scaledWidth;
			img.height = scaledWidth;
			if ( textureFormat == FMT_DXT1 ) {
				img.Alloc( padSize * padSize / 2 );
                if (!img.data) return false;
				idDxtEncoder dxt;
				dxt.CompressImageDXT1Fast( padSrc, img.data, padSize, padSize );
			} else if ( textureFormat == FMT_DXT5 ) {
				img.Alloc( padSize * padSize );
                if (!img.data) return false;
				idDxtEncoder dxt;
				dxt.CompressImageDXT5Fast( padSrc, img.data, padSize, padSize );
			} else {
				if ( textureFormat != FMT_SRGBA8 ) { textureFormat = FMT_RGBA8; }
				fileData.format = textureFormat;
				img.Alloc( padSize * padSize * 4 );
                if (!img.data) return false;
				memcpy( img.data, pic, img.dataSize );
			}

			// downsample for the next level; the final level has no next level to feed
			if ( level + 1 < fileData.numLevels ) {
				byte * shrunk = NULL;
				if ( textureFormat == FMT_SRGBA8 ) {
					shrunk = R_MipMapWithSRGB( pic, scaledWidth, scaledWidth );
				} else if ( gammaMips ) {
					shrunk = R_MipMapWithGamma( pic, scaledWidth, scaledWidth );
				} else {
					shrunk = R_MipMap( pic, scaledWidth, scaledWidth );
				}
				if (!shrunk) return false;
				if ( pic != orig ) {
					Mem_Free( (void *)pic );
					pic = NULL;
				}
				pic = shrunk;
			}

			scaledWidth = Max( 1, scaledWidth >> 1 );
		}
	}
    textureFormatOutput = textureFormat;
    complete = true;
    return true;
}

/*
========================
idBinaryImage::WriteToFile
========================
*/
bool idBinaryImage::WriteToFile( idFile *file, ID_TIME_T sourceFileTime ) {
	if ( file == NULL ) {
		return false;
	}

	fileData.headerMagic = BIMAGE_MAGIC;
	fileData.sourceFileTime = sourceFileTime;

	if ( file->WriteBig( fileData.sourceFileTime ) != sizeof( fileData.sourceFileTime ) ||
		 file->WriteBig( fileData.headerMagic ) != sizeof( fileData.headerMagic ) ||
		 file->WriteBig( fileData.textureType ) != sizeof( fileData.textureType ) ||
		 file->WriteBig( fileData.format ) != sizeof( fileData.format ) ||
		 file->WriteBig( fileData.colorFormat ) != sizeof( fileData.colorFormat ) ||
		 file->WriteBig( fileData.width ) != sizeof( fileData.width ) ||
		 file->WriteBig( fileData.height ) != sizeof( fileData.height ) ||
		 file->WriteBig( fileData.numLevels ) != sizeof( fileData.numLevels ) ) {
		return false;
	}

	for ( int i = 0; i < images.Num(); i++ ) {
		idBinaryImageData &img = images[ i ];
		if ( file->WriteBig( img.level ) != sizeof( img.level ) ||
			 file->WriteBig( img.destZ ) != sizeof( img.destZ ) ||
			 file->WriteBig( img.width ) != sizeof( img.width ) ||
			 file->WriteBig( img.height ) != sizeof( img.height ) ||
			 file->WriteBig( img.dataSize ) != sizeof( img.dataSize ) ) {
			return false;
		}
		if ( file->Write( img.data, img.dataSize ) != img.dataSize ) {
			return false;
		}
	}
	return true;
}

/*
========================
idBinaryImage::WriteGeneratedFile
========================
*/
ID_TIME_T idBinaryImage::WriteGeneratedFile( ID_TIME_T sourceFileTime ) {
	if ( !R_ShouldWriteGeneratedImages() ) {
		return FILE_NOT_FOUND_TIMESTAMP;
	}

	idStr binaryFileName;
	MakeGeneratedFileName( binaryFileName );
	// fs_cachepath, not fs_savepath: this tree is entirely regenerable and is by
	// far the largest thing the engine writes -- hundreds of MB per map when no
	// DDS fast path is available. It still keeps long image-program names off
	// fs_basepath, which can sit under a Windows path limit in "Program Files".
	// fs_cachepath defaults to the OS cache folder (<portable>/cache in portable
	// mode) and to fs_savepath only when fs_savepath or fs_homepath is set on the
	// command line.
	idStr writeFileName = binaryFileName;
	idFile *outputFile = fileSystem->OpenFileWrite( writeFileName, "fs_cachepath" );
	if ( outputFile == NULL ) {
		R_MakeCompactBinaryImageFileName( writeFileName, GetName() );
		outputFile = fileSystem->OpenFileWrite( writeFileName, "fs_cachepath" );
	}
	idFileLocal file( outputFile );
	if ( file == NULL ) {
		idLib::Warning( "idBinaryImage: Could not open generated cache '%s' or compact fallback '%s'",
			binaryFileName.c_str(), writeFileName.c_str() );
		return FILE_NOT_FOUND_TIMESTAMP;
	}
	if ( image_showGeneratedImageWrites.GetBool() ) {
		idLib::Printf( "Writing %s\n", writeFileName.c_str() );
	}

	if ( !WriteToFile( file, sourceFileTime ) ) {
		return FILE_NOT_FOUND_TIMESTAMP;
	}
	return file->Timestamp();
}

void idBinaryImage::ObserveLoadedGeneratedFileContent( const char *qpath ) {
	if ( loadedFileData == NULL || loadedFileBytes <= 0 || qpath == NULL ) {
		return;
	}
	if ( ( fileData.textureType == TT_2D || fileData.textureType == TT_CUBIC ) &&
		 fileData.format > FMT_NONE && fileData.format <= FMT_MAX_VALID &&
		 fileData.colorFormat >= CFM_DEFAULT && fileData.colorFormat <= CFM_GREEN_ALPHA &&
		 images.Num() >= 1 && images.Num() <= 6 * 32 &&
		 fileData.width >= 1 && fileData.width <= 32768 &&
		 fileData.height >= 1 && fileData.height <= 32768 &&
		 fileData.numLevels >= 1 && fileData.numLevels <= 32 ) {
		imageBinaryContent_t header;
		header.textureType = fileData.textureType;
		header.format = fileData.format;
		header.colorFormat = fileData.colorFormat;
		header.width = fileData.width;
		header.height = fileData.height;
		header.levels = fileData.numLevels;
		header.layers = ( fileData.textureType == TT_CUBIC ) ? 6 : 1;
		imageContentMipView_t views[6 * 32]{};
		bool viewsValid = true;
		for ( int i = 0; i < images.Num(); ++i ) {
			const auto &mip = images[i];
			if ( mip.width < 1 || mip.width > 32768 || mip.height < 1 || mip.height > 32768 ||
				 mip.dataSize != R_BinaryImageMinimumDataSize( static_cast<textureFormat_t>( fileData.format ), mip.width, mip.height ) ) {
				viewsValid = false;
				break;
			}
			views[i] = { mip.level, mip.destZ, mip.width, mip.height, mip.dataSize, mip.data };
		}
		if ( viewsValid ) {
			imageFileContent_t fContent{};
			imageBinaryContent_t bContent{};
			if ( R_MakeImageFileAndBinaryContent( IFC_OBSERVED_BIMAGE, qpath, loadedFileData,
				static_cast<std::size_t>( loadedFileBytes ), header, views,
				static_cast<std::size_t>( images.Num() ), fContent, bContent ) ) {
				fileContent = fContent;
				observedBinaryContent = bContent;
				hasObservedBinaryContent = true;
				return;
			}
		}
	}
	imageFileContent_t content{};
	if ( R_MakeImageFileContent( IFC_OBSERVED_BIMAGE, qpath, loadedFileData,
		static_cast<std::size_t>( loadedFileBytes ), content ) ) {
		fileContent = content;
	}
}

/*
==========================
idBinaryImage::LoadFromGeneratedFile

Load the preprocessed image from the generated folder.
==========================
*/
ID_TIME_T idBinaryImage::LoadFromGeneratedFile( ID_TIME_T sourceFileTime ) {
	idStr binaryFileName;
	MakeGeneratedFileName( binaryFileName );
	idFileLocal bFile = fileSystem->OpenFileRead( binaryFileName );
	if ( bFile != NULL && LoadFromGeneratedFile( bFile, sourceFileTime, true ) ) {
		ObserveLoadedGeneratedFileContent( binaryFileName.c_str() );
		return bFile->Timestamp();
	}

	idStr compactFileName;
	R_MakeCompactBinaryImageFileName( compactFileName, GetName() );
	idFileLocal compactFile = fileSystem->OpenFileRead( compactFileName );
	if ( compactFile != NULL && LoadFromGeneratedFile( compactFile, sourceFileTime, true ) ) {
		ObserveLoadedGeneratedFileContent( compactFileName.c_str() );
		return compactFile->Timestamp();
	}
	return FILE_NOT_FOUND_TIMESTAMP;
}

/*
==========================
idBinaryImage::LoadFromGeneratedFileUnchecked

Loads an existing generated image before source timestamp validation. Callers
must compare the header timestamp before using the data outside production mode.
==========================
*/
ID_TIME_T idBinaryImage::LoadFromGeneratedFileUnchecked() {
	idStr binaryFileName;
	MakeGeneratedFileName( binaryFileName );
	idFileLocal bFile = fileSystem->OpenFileRead( binaryFileName );
	if ( bFile != NULL && LoadFromGeneratedFile( bFile, FILE_NOT_FOUND_TIMESTAMP, false ) ) {
		ObserveLoadedGeneratedFileContent( binaryFileName.c_str() );
		return bFile->Timestamp();
	}
	return FILE_NOT_FOUND_TIMESTAMP;
}

/*
==========================
idBinaryImage::LoadFromCompactGeneratedFileUnchecked

Loads the fixed-length recovery identity after the ordinary generated cache was
missing or rejected. The VFS read preserves pure-server directory policy; the
ordinary generated identity remains authoritative because callers probe it first.
==========================
*/
ID_TIME_T idBinaryImage::LoadFromCompactGeneratedFileUnchecked() {
	idStr compactFileName;
	R_MakeCompactBinaryImageFileName( compactFileName, GetName() );
	idFileLocal compactFile = fileSystem->OpenFileRead( compactFileName );
	if ( compactFile != NULL && LoadFromGeneratedFile( compactFile, FILE_NOT_FOUND_TIMESTAMP, false ) ) {
		ObserveLoadedGeneratedFileContent( compactFileName.c_str() );
		return compactFile->Timestamp();
	}
	return FILE_NOT_FOUND_TIMESTAMP;
}

/*
==========================
idBinaryImage::LoadFromFile
==========================
*/
bool idBinaryImage::LoadFromFile( idFile *file, int dataBytes ) {
	return LoadFromGeneratedFile( file, FILE_NOT_FOUND_TIMESTAMP, false, dataBytes, NULL, true );
}

/*
==========================
idBinaryImage::LoadFromGeneratedFile

Load the preprocessed image from the generated folder.
==========================
*/
bool idBinaryImage::LoadFromGeneratedFile( idFile * bFile, ID_TIME_T sourceFileTime, bool validateSourceFileTime, int dataBytes, const imageFileContent_t* expected, bool allowLegacyPacked ) {
	Clear();
	if ( bFile == NULL ) {
		return false;
	}

	const int fileStart = bFile->Tell();
	const int totalLength = bFile->Length();
	if ( fileStart < 0 || totalLength < fileStart ) {
		return false;
	}
	const int remainingBytes = totalLength - fileStart;
	const int fileLength = dataBytes >= 0 ? dataBytes : remainingBytes;
	if ( fileLength > remainingBytes ) {
		return false;
	}
	if ( fileLength < (int)sizeof( fileData ) || fileLength > MAX_BINARY_IMAGE_DATA_SIZE ) {
		return false;
	}

	// Read each binary image or packed chunk once. Mip payloads then remain as
	// views into this single backing allocation instead of separate allocations.
	loadedFileData = (byte *)Mem_Alloc( fileLength );
	if ( loadedFileData == NULL ) {
		return false;
	}
	if ( bFile->Read( loadedFileData, fileLength ) != fileLength ) {
		Clear();
		return false;
	}

	loadedFileBytes = fileLength;
    if (expected) {
        imageFileContent_t actual;
        if (!R_MakeImageFileContent(IFC_OBSERVED_BIMAGE,expected->qpath,loadedFileData,fileLength,actual) ||
            !R_ImageFileContentEqual(*expected,actual)) { Clear(); return false; }
        fileContent = actual;
    }
	byte *cursor = loadedFileData;
	const byte *fileEnd = loadedFileData + fileLength;
	memcpy( &fileData, cursor, sizeof( fileData ) );
	cursor += sizeof( fileData );

	idSwapClass<bimageFile_t> swap;
	swap.Big( fileData.sourceFileTime );
	swap.Big( fileData.headerMagic );
	swap.Big( fileData.textureType );
	swap.Big( fileData.format );
	swap.Big( fileData.colorFormat );
	swap.Big( fileData.width );
	swap.Big( fileData.height );
	swap.Big( fileData.numLevels );

	// Version 11 invalidates regenerable caches for improved block edges and
	// cube mip dimensions. Shipped light-grid packs instead contain authored,
	// single-level 2D payloads which cannot be regenerated during map loading.
	// Their version-10 layout is unchanged; retain all bounds/format checks and
	// admit it only through the explicitly bounded packed-image entry point.
	const unsigned int legacyPackedMagic = ( 'B' << 0 ) | ( 'I' << 8 ) | ( 'M' << 16 ) | ( 10 << 24 );
	const bool legacyPacked = allowLegacyPacked && dataBytes >= 0 &&
		fileData.headerMagic == legacyPackedMagic && fileData.textureType == TT_2D && fileData.numLevels == 1;
	if ( BIMAGE_MAGIC != fileData.headerMagic && !legacyPacked ) {
		Clear();
		return false;
	}
	if ( validateSourceFileTime && fileData.sourceFileTime != sourceFileTime && !fileSystem->InProductionMode()) {
		Clear();
		return false;
	}
	if ( fileData.textureType != TT_2D && fileData.textureType != TT_CUBIC ) {
		Clear();
		return false;
	}
	if ( fileData.format <= FMT_NONE || fileData.format > FMT_MAX_VALID || BitsForFormat( (textureFormat_t)fileData.format ) <= 0 ) {
		Clear();
		return false;
	}
	if ( fileData.colorFormat < CFM_DEFAULT || fileData.colorFormat > CFM_GREEN_ALPHA ) {
		Clear();
		return false;
	}
	if ( fileData.width <= 0 || fileData.width > MAX_BINARY_IMAGE_DIMENSION ||
		 fileData.height <= 0 || fileData.height > MAX_BINARY_IMAGE_DIMENSION ||
		 fileData.numLevels <= 0 || fileData.numLevels > MAX_BINARY_IMAGE_LEVELS ) {
		Clear();
		return false;
	}
	int maxLevelsForDims = 1;
	for ( int dim = Max( fileData.width, fileData.height ); dim > 1; dim >>= 1 ) {
		maxLevelsForDims++;
	}
	if ( fileData.numLevels > maxLevelsForDims ) {
		Clear();
		return false;
	}
	if ( fileData.textureType == TT_CUBIC && fileData.width != fileData.height ) {
		Clear();
		return false;
	}

	int numImages = fileData.numLevels;
	if ( fileData.textureType == TT_CUBIC ) {
		numImages *= 6;
	}

	images.SetNum( numImages );
	bool seenImages[6][MAX_BINARY_IMAGE_LEVELS];
	memset( seenImages, 0, sizeof( seenImages ) );

	for ( int i = 0; i < numImages; i++ ) {
		idBinaryImageData &img = images[ i ];
		if ( fileEnd - cursor < (int)sizeof( bimageImage_t ) ) {
			Clear();
			return false;
		}
		memcpy( static_cast<bimageImage_t *>( &img ), cursor, sizeof( bimageImage_t ) );
		cursor += sizeof( bimageImage_t );
		idSwapClass<bimageImage_t> swap;
		swap.Big( img.level );
		swap.Big( img.destZ );
		swap.Big( img.width );
		swap.Big( img.height );
		swap.Big( img.dataSize );
		if ( img.level < 0 || img.level >= fileData.numLevels ) {
			Clear();
			return false;
		}
		if ( fileData.textureType == TT_2D ) {
			if ( img.destZ != 0 ) {
				Clear();
				return false;
			}
		} else if ( img.destZ < 0 || img.destZ >= 6 ) {
			Clear();
			return false;
		}
		const int imageSide = fileData.textureType == TT_2D ? 0 : img.destZ;
		if ( seenImages[ imageSide ][ img.level ] ) {
			Clear();
			return false;
		}
		seenImages[ imageSide ][ img.level ] = true;

		const int expectedWidth = Max( 1, fileData.width >> img.level );
		const int expectedHeight = fileData.textureType == TT_CUBIC ? expectedWidth : Max( 1, fileData.height >> img.level );
		if ( img.width <= 0 || img.width > MAX_BINARY_IMAGE_DIMENSION || img.height <= 0 || img.height > MAX_BINARY_IMAGE_DIMENSION ) {
			Clear();
			return false;
		}
		if ( img.width != expectedWidth || img.height != expectedHeight ) {
			Clear();
			return false;
		}
		if ( img.dataSize <= 0 || img.dataSize > MAX_BINARY_IMAGE_DATA_SIZE ) {
			Clear();
			return false;
		}
		const int expectedDataSize = R_BinaryImageMinimumDataSize( (textureFormat_t)fileData.format, expectedWidth, expectedHeight );
		if ( expectedDataSize <= 0 || img.dataSize != expectedDataSize ) {
			Clear();
			return false;
		}
		if ( fileEnd - cursor < img.dataSize ) {
			Clear();
			return false;
		}
		img.SetExternalData( cursor, img.dataSize );
		cursor += img.dataSize;
	}

	if ( cursor != fileEnd ) {
		Clear();
		return false;
	}

	return true;
}

/*
==========================
idBinaryImage::MakeGeneratedFileName
==========================
*/
void idBinaryImage::MakeGeneratedFileName( idStr & gfn ) {
	GetGeneratedFileName( gfn, GetName() );
}
/*
==========================
idBinaryImage::GetGeneratedFileName
==========================
*/
static bool R_BinaryImageNameNeedsHashedPath( const char *name, const idStr &legacyPath ) {
	if ( name == NULL ) {
		return true;
	}
	if ( legacyPath.Length() > 180 ) {
		return true;
	}
	for ( const char *s = name; *s != '\0'; s++ ) {
		if ( *s == '(' || *s == ')' || *s == ',' || *s == ' ' ) {
			return true;
		}
	}
	return false;
}

static void R_BinaryImageSanitizedPrefix( idStr &prefix, const idStr &name ) {
	prefix.Clear();

	bool lastWasSeparator = false;
	for ( int i = 0; i < name.Length() && prefix.Length() < 48; i++ ) {
		const char c = name[ i ];
		if ( idStr::CharIsAlpha( (byte)c ) || idStr::CharIsNumeric( (byte)c ) ) {
			prefix.Append( c );
			lastWasSeparator = false;
		} else if ( !lastWasSeparator && prefix.Length() > 0 ) {
			prefix.Append( '_' );
			lastWasSeparator = true;
		}
	}

	while ( prefix.Length() > 0 && prefix[ prefix.Length() - 1 ] == '_' ) {
		prefix.CapLength( prefix.Length() - 1 );
	}
	if ( prefix.IsEmpty() ) {
		prefix = "image_program";
	}
}

void idBinaryImage::GetGeneratedFileName( idStr & gfn, const char *name ) {
	if ( name != NULL ) {
		gfn = va( "generated/images/%s.bimage", name );
		gfn.Replace( "(", "/" );
		gfn.Replace( ",", "/" );
		gfn.Replace( ")", "" );
		gfn.Replace( " ", "" );
		gfn.ToLower();

		if ( !R_BinaryImageNameNeedsHashedPath( name, gfn ) ) {
			return;
		}
	}

	idStr normalizedName = name != NULL ? name : "";
	normalizedName.ToLower();

	idStr prefix;
	R_BinaryImageSanitizedPrefix( prefix, normalizedName );

	const uint32_t crc = CRC32_BlockChecksum( normalizedName.c_str(), normalizedName.Length() );
	gfn = va( "generated/images/_programs/%s_%08x.bimage", prefix.c_str(), static_cast<unsigned int>( crc ) );
}

// Returns the binary-content identity captured in the same pass as file-content
// observation (prefetch or generated-file read) when header dimensions still match.
bool idBinaryImage::GetObservedBinaryContent(imageBinaryContent_t& out) const {
    if (!hasObservedBinaryContent ||
        observedBinaryContent.version != 1 ||
        (fileData.textureType != TT_2D && fileData.textureType != TT_CUBIC)) return false;
    const int layers = fileData.textureType == TT_CUBIC ? 6 : 1;
    if (observedBinaryContent.textureType == fileData.textureType &&
        observedBinaryContent.format == fileData.format &&
        observedBinaryContent.colorFormat == fileData.colorFormat &&
        observedBinaryContent.width == fileData.width &&
        observedBinaryContent.height == fileData.height &&
        observedBinaryContent.levels == fileData.numLevels &&
        observedBinaryContent.layers == layers &&
        images.Num() == fileData.numLevels * layers) {
        out = observedBinaryContent;
        return true;
    }
    return false;
}

// Canonical identity includes every format/mip/layer field and payload. Physical
// bimage record order and timestamp do not alter the admitted-output identity.
bool idBinaryImage::GetContentIdentity(imageBinaryContent_t& out) const {
    if ((fileData.textureType != TT_2D && fileData.textureType != TT_CUBIC) ||
        fileData.format <= FMT_NONE || fileData.format > FMT_MAX_VALID ||
        fileData.colorFormat < CFM_DEFAULT || fileData.colorFormat > CFM_GREEN_ALPHA ||
        images.Num() < 1 || images.Num() > 6*32 ||
        fileData.width < 1 || fileData.width > 32768 || fileData.height < 1 || fileData.height > 32768 ||
        fileData.numLevels < 1 || fileData.numLevels > 32) return false;
    imageBinaryContent_t header;
    header.textureType=fileData.textureType; header.format=fileData.format; header.colorFormat=fileData.colorFormat;
    header.width=fileData.width; header.height=fileData.height; header.levels=fileData.numLevels;
    header.layers=fileData.textureType == TT_CUBIC ? 6 : 1;
    imageContentMipView_t views[6*32]{};
    for (int i=0;i<images.Num();++i) {
        const auto& mip=images[i];
        if (mip.width < 1 || mip.width > 32768 || mip.height < 1 || mip.height > 32768 ||
            mip.dataSize != R_BinaryImageMinimumDataSize((textureFormat_t)fileData.format,mip.width,mip.height)) return false;
        views[i]={mip.level,mip.destZ,mip.width,mip.height,mip.dataSize,mip.data};
    }
    return R_MakeImageBinaryContent(header,views,images.Num(),out);
}
void idBinaryImage::SwapContent(idBinaryImage& other) noexcept {
    images.Swap(other.images);
    idSwap(fileData,other.fileData); idSwap(loadedFileData,other.loadedFileData);
    idSwap(loadedFileBytes,other.loadedFileBytes); idSwap(fileContent,other.fileContent);
    idSwap(observedBinaryContent,other.observedBinaryContent);
    idSwap(hasObservedBinaryContent,other.hasObservedBinaryContent);
    idSwap(fileDepth,other.fileDepth);
}
bool idBinaryImage::TrimTopMipsToMaxDimension(int maxDimension) {
    if (maxDimension <= 0 || fileData.textureType != TT_2D || fileDepth != 1 ||
        fileData.numLevels <= 1 || images.Num() != fileData.numLevels) {
        return false;
    }
    if (images[0].width <= maxDimension && images[0].height <= maxDimension) {
        return false;
    }
    int firstKeep = 0;
    while (firstKeep + 1 < images.Num() &&
           (images[firstKeep].width > maxDimension || images[firstKeep].height > maxDimension)) {
        firstKeep++;
    }
    if (firstKeep <= 0) {
        return false;
    }
    const int newCount = images.Num() - firstKeep;
    idList<idBinaryImageData> tail;
    tail.SetNum(newCount);
    for (int i = 0; i < newCount; ++i) {
        tail[i] = images[firstKeep + i];
        tail[i].level = i;
    }
    images.Swap(tail);
    fileData.width = images[0].width;
    fileData.height = images[0].height;
    fileData.numLevels = newCount;
    hasObservedBinaryContent = false;
    observedBinaryContent = {};
    return true;
}
bool idBinaryImage::LoadExactContentFile(const imageFileContent_t& requested) {
    const imageFileContent_t expected=requested;
    if (!R_ImageFileContentValid(expected) || expected.kind != IFC_OBSERVED_BIMAGE) return false;
    try {
        idBinaryImage candidate(GetName());
        {
        idFileLocal file(fileSystem->OpenFileRead(expected.qpath));
        if (file == NULL || file->Length() < 0 || std::uint64_t(file->Length()) != expected.bytes ||
            !candidate.LoadFromGeneratedFile(file,FILE_NOT_FOUND_TIMESTAMP,false,-1,&expected)) return false;
        // LoadFromGeneratedFile already computed and verified candidate.fileContent against expected.
        if (!R_ImageFileContentEqual(expected, candidate.fileContent)) return false;
        } // Close the original VFS object before publishing CPU ownership.
        SwapContent(candidate); return true;
    } catch (...) { return false; }
}
