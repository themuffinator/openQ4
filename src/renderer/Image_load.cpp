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



#include "tr_local.h"
#include "RendererResourceSettings.h"
#include "../imagetools/LegacyScopeMask.h"
#include "OpenGL/FramebufferSamples.h"

#include <chrono>

/*
========================
R_ShouldSuppressMissingImageWarning

Suppress warning noise for known optional/missing stock references that
already fall back to a safe transparent placeholder.
========================
*/
static bool R_ShouldSuppressMissingImageWarning( const char * imageName ) {
	if ( imageName == NULL || imageName[0] == '\0' ) {
		return true;
	}
	if ( idStr::Icmp( imageName, "_emptyname" ) == 0 ) {
		return true;
	}
	if ( idStr::Icmp( imageName, "textures/common_misc/flickerflare" ) == 0 ) {
		return true;
	}
	if ( idStr::FindText( imageName, "_lightgrid_" ) >= 0 ) {
		return true;
	}
	return false;
}

/*
========================
R_FindMissingQ4StockImageFallback

Some retail effect materials name images that were not shipped in any Quake 4
PK4. Keep the authored name as the image identity so a loose/mod replacement
wins, but use the closest neutral stock shape when that primary lookup fails.
========================
*/
static const char *R_FindMissingQ4StockImageFallback( const char *imageName ) {
	if ( imageName == NULL || imageName[0] == '\0' ) {
		return NULL;
	}

	idStr canonicalName = imageName;
	canonicalName.BackSlashesToSlashes();
	canonicalName.StripFileExtension();
	// The recovered tactical trooper material misspells its own texture folder.
	// Keep the authored source first and salt the generated cache exactly as for
	// the retail fallbacks below, so an installed correction takes precedence.
	if ( FS_AwakeningActive() ) {
		if ( canonicalName.Icmp( "textures/common/white" ) == 0 ) {
			return "gfx/guis/white.tga";
		}
		if ( canonicalName.Icmp( "gfx/effects/fluids_drips/drop_additive" ) == 0 ) {
			return "makeIntensity( gfx/effects/fluids_drips/drop_blue.tga )";
		}
		if ( canonicalName.Icmp( "gfx/effects/fire/p_fire2a" ) == 0 ) {
			return "gfx/effects/fire/fire2a.tga";
		}
		if ( canonicalName.Icmp( "downsize( models/monsters/a4x_tactical/q4x_tt_body_s, 1)" ) == 0 ) {
			return "downsize( models/monsters/q4x_tactical/q4x_tt_body_s, 1)";
		}
		if ( canonicalName.Icmp( "models/monsters/a4x_tactical/q4x_tt_body_s" ) == 0 ) {
			return "models/monsters/q4x_tactical/q4x_tt_body_s.tga";
		}
	}

	struct q4StockImageFallback_t {
		const char *missingName;
		const char *replacementName;
	};
	static const q4StockImageFallback_t fallbacks[] = {
		{ "gfx/effects/fluids_drips/brown_bubble",
			"gfx/effects/fluids_drips/bubble_alpha.tga" },
		{ "gfx/effects/fluids_drips/brown_bubble_half",
			"gfx/effects/fluids_drips/bubble_half.tga" },
		{ "gfx/effects/fluids_drips/brown_splash_line",
			"gfx/effects/fluids_drips/splash_line.tga" }
	};

	for ( int i = 0; i < (int)( sizeof( fallbacks ) / sizeof( fallbacks[0] ) ); i++ ) {
		if ( canonicalName.Icmp( fallbacks[i].missingName ) == 0 ) {
			return fallbacks[i].replacementName;
		}
	}

	return NULL;
}

/*
========================
R_SelectMissingQ4StockImageSource

Resolve only the known incomplete retail declarations. Use the image-program
parser's load result rather than its timestamp: valid files inside retail PK4s
can report timestamp zero. The authored name always wins when present so adding
a loose/mod replacement immediately supersedes stock.
========================
*/
static bool R_SelectMissingQ4StockImageSource( const char *imageName, idStr &selectedSourceName,
	ID_TIME_T &selectedSourceTime, bool &stockFallbackSelected ) {
	const char *stockFallbackName = R_FindMissingQ4StockImageFallback( imageName );
	if ( stockFallbackName == NULL ) {
		return false;
	}

	selectedSourceName = imageName;
	selectedSourceTime = 0;
	stockFallbackSelected = false;
	if ( R_LoadImageProgram( imageName, NULL, NULL, NULL, &selectedSourceTime ) ) {
		return true;
	}

	selectedSourceTime = 0;
	if ( R_LoadImageProgram( stockFallbackName, NULL, NULL, NULL, &selectedSourceTime ) ) {
		selectedSourceName = stockFallbackName;
		stockFallbackSelected = true;
	}
	return true;
}

/*
========================
R_AddMissingQ4StockImageCacheIdentity

The three logical retail names need separate authored and fallback cache paths.
Besides preventing equal timestamps from aliasing the two sources, this keeps
legacy unsalted .bimage files from being accepted for either selection.
========================
*/
static void R_AddMissingQ4StockImageCacheIdentity( idStr &generatedName, bool stockFallbackSelected ) {
	idStr extension;
	generatedName.ExtractFileExtension( extension );
	generatedName.StripFileExtension();
	generatedName += stockFallbackSelected ? "#q4stockfallback" : "#q4authored";
	if ( extension.Length() > 0 ) {
		generatedName.SetFileExtension( extension );
	}
}

static unsigned int R_GetImageDownsizeSignature( const char *name, textureUsage_t usage, bool allowDownSize, const imageDownsizePolicy_t* consumed );
static void R_DownsizeLoadedImageData( const char *name, textureUsage_t usage, bool allowDownSize, byte *&pic, int &width, int &height, const imageDownsizePolicy_t* consumed );
static bool R_DownsizeLoadedCubeImageData( const char *name, textureUsage_t usage, bool allowDownSize, byte *pics[6], int &size, const imageDownsizePolicy_t* consumed );

imageLoadPhaseTimings_t imageLoadPhaseTimings;

// Image loading is single-threaded (see parseBuffer in Image_program.cpp), so a
// plain accumulator is safe here.
class idScopedImageLoadPhase {
public:
	idScopedImageLoadPhase( double &accumulator, int &counter ) : target( accumulator ) {
		counter++;
		timer.Start();
	}
	~idScopedImageLoadPhase() {
		timer.Stop();
		target += timer.Milliseconds();
	}

private:
	double &	target;
	idTimer		timer;
};

static void R_LoadImageProgramForDeclaredUsage( const char *name, byte **pic, int *width, int *height,
	ID_TIME_T *timestamp, textureUsage_t &usage ) {
	// Classic image programs infer TD_BUMP for normal-producing operations.
	// PBR semantics are explicit authoring contracts and form part of the image
	// cache key, so decoding must not mutate them after lookup/name generation.
	const textureUsage_t declaredUsage = usage;
	textureUsage_t inferredUsage = usage;
	R_LoadImageProgram( name, pic, width, height, timestamp, &inferredUsage );
	if ( declaredUsage != TD_PBR_COLOR && declaredUsage != TD_MATERIAL_DATA ) {
		usage = inferredUsage;
	}
}

/*
========================
R_ETC2FormatForUsage

The uncompressed default, unless this renderer has no S3TC at all and
image_useETC2 has opted this usage in.

The S3TC condition is the whole point of the gate. Where DXT is available the
engine uploads Quake 4's shipped DXT blocks untouched, which is both smaller
and better than anything re-encoded from them could be; ETC2 there would be a
pure loss. It is the drivers with no DXT -- the Adreno 650 class -- that were
carrying every texture at 32 bpp with nowhere to go.

Bump maps are last, at level 3, because they are the only usage whose format
change reaches the shaders: EAC_RG11 stores no Z, so the interaction shaders
rebuild it. ETC2's RGB modes were never an option for them -- those fit a single
colour line through all three channels, which models a photograph well and a
normal badly.
========================
*/
static ID_INLINE textureFormat_t R_ETC2FormatForUsage( textureUsage_t usage, bool isCubeMap ) {
	if ( !glConfig.etc2TextureCompressionAvailable || glConfig.textureCompressionAvailable ) {
		return FMT_RGBA8;
	}

	// Cube maps are built by idBinaryImage::LoadCubeFromMemory, which has no
	// ETC2 branch: the format would fall through to its uncompressed default and
	// be stored as RGBA8. That is worse than merely not compressing, because
	// DeriveOpts would ask for ETC2 again on the next load, mismatch the RGBA8
	// header, and re-derive and rewrite the image on every single load forever.
	// Measured as 12 such images looping on game/airdefense1 before this check.
	if ( isCubeMap ) {
		return FMT_RGBA8;
	}

	const int level = image_useETC2.GetInteger();
	if ( level <= 0 ) {
		return FMT_RGBA8;
	}

	switch ( usage ) {
		case TD_SPECULAR:
			// Greyscale-ish and low frequency: the least that block artefacts
			// can cost, which is why this is the first usage switched over.
			return FMT_ETC2_RGB8;
		case TD_DIFFUSE:
		case TD_DEFAULT:
			if ( level >= 2 ) {
				// RGBA8 rather than RGB8 because a diffuse map may carry alpha
				// and nothing here knows yet whether this one does. Costs 8 bpp
				// instead of 4 -- still a quarter of uncompressed -- and the
				// per-image alpha split is a later refinement.
				return FMT_ETC2_RGBA8;
			}
			return FMT_RGBA8;
		case TD_BUMP:
			if ( level >= 3 ) {
				// 8 bpp, same as ETC2_RGBA8, but spent on two channels with
				// independent endpoints each rather than on three sharing one
				// colour line plus an alpha. That is why normals survive it:
				// measured 0.63 degrees RMS angular error on synthetic bump
				// art, against 4.09 degrees at the worst block.
				return FMT_EAC_RG11;
			}
			return FMT_RGBA8;
		default:
			return FMT_RGBA8;
	}
}

extern idCVar image_useCompression;
extern idCVar image_useNormalCompression;

/*
========================
R_DecodedImageCompression

The block format image_useCompression and image_useNormalCompression give a
file-backed image whose pixels the engine decodes, or FMT_NONE to keep what
DeriveOpts chose. Only called where DeriveOpts left FMT_RGBA8, so ETC2, light,
lookup, PBR and high-quality images never reach it.

Left alone: cube maps (sky faces show block edges against a smooth gradient),
images that may not be reduced (the 2D/HUD/menu namespaces and nopicmip
materials, where block artefacts sit on screen at 1:1), and the legacy scope
distortion masks, whose exact values the scope shader thresholds.

Diffuse and default images ask for DXT5; ActuallyLoadImage stores the ones
with no alpha as DXT1 (see R_ImageOpaqueSplitFormat). Specular alpha is
unused, so specular goes straight to DXT1. Bump maps use Quake 4's RXGB
layout, the one its own precomputed normal maps ship in.
========================
*/
static textureFormat_t R_DecodedImageCompression( textureUsage_t usage, cubeFiles_t cube, bool allowDownSize,
		const char *name, textureColor_t &colorFormat ) {
	if ( !glConfig.textureCompressionAvailable || cube != CF_2D || !allowDownSize || R_IsLegacyScopeDistortionMask( name ) ) {
		return FMT_NONE;
	}
	switch ( usage ) {
		case TD_DIFFUSE:
		case TD_DEFAULT:
			if ( image_useCompression.GetInteger() > 0 ) {
				colorFormat = CFM_DEFAULT;
				return FMT_DXT5;
			}
			break;
		case TD_SPECULAR:
			if ( image_useCompression.GetInteger() > 0 ) {
				colorFormat = CFM_DEFAULT;
				return FMT_DXT1;
			}
			break;
		case TD_BUMP:
			if ( image_useNormalCompression.GetInteger() > 0 ) {
				colorFormat = CFM_NORMAL_DXT5;
				return FMT_DXT5;
			}
			break;
		default:
			break;
	}
	return FMT_NONE;
}

/*
========================
idImage::CurrentReductionKey / ReductionInputsChanged

Everything a texture setting changes about a file-backed load: the resolved
downsize/picmip policy (the generated cache key is derived from the same
policy), the block format R_DecodedImageCompression picks for decoded pixels,
and the precompressed-texture switch, which chooses the file read. Two equal
keys build the same image from the same files, so a settings change reloads
only the images whose key moved: a bump-limit change leaves every diffuse,
specular, light and interface image alone, and nothing touches the 2D
namespaces and nopicmip images, whose policy is empty whatever the settings.
========================
*/
extern idCVar image_usePrecompressedTextures;

idImage::reductionKey_t idImage::CurrentReductionKey() const {
	reductionKey_t key;
	R_GetImageDownsizePolicy( GetName(), usage, allowDownSize, key.policy );
	textureColor_t color = CFM_DEFAULT;
	key.decodedFormat = R_DecodedImageCompression( usage, cubeFiles, allowDownSize, GetName(), color );
	key.decodedColor = key.decodedFormat != FMT_NONE ? color : CFM_DEFAULT;
	key.usePrecompressed = image_usePrecompressedTextures.GetInteger();
	key.known = true;
	return key;
}

bool idImage::ReductionInputsChanged() const {
	return !( loadedReductionKey == CurrentReductionKey() );
}

/*
========================
R_ImageOpaqueSplitFormat

The half-size format an opaque image can take instead of the one its usage
asked for: DXT1 for DXT5, ETC2 RGB8 for ETC2 RGBA8. Only colour data with the
default layout splits, and only for the usages R_DecodedImageCompression and
R_ETC2FormatForUsage give a four-channel format to. FMT_NONE when no split
applies. The generated cache accepts either half of a split (see
R_GeneratedImageHeaderMatchesDerivedOpts).
========================
*/
static textureFormat_t R_ImageOpaqueSplitFormat( textureFormat_t format, textureColor_t colorFormat, textureUsage_t usage ) {
	if ( colorFormat != CFM_DEFAULT || ( usage != TD_DIFFUSE && usage != TD_DEFAULT ) ) {
		return FMT_NONE;
	}
	if ( format == FMT_DXT5 ) {
		return FMT_DXT1;
	}
	if ( format == FMT_ETC2_RGBA8 ) {
		return FMT_ETC2_RGB8;
	}
	return FMT_NONE;
}

static bool R_ImagePixelsOpaque( const byte *pic, int width, int height ) {
	const int64 texels = (int64)width * height;
	for ( int64 i = 0; i < texels; i++ ) {
		if ( pic[ i * 4 + 3 ] != 255 ) {
			return false;
		}
	}
	return true;
}

static void R_DeriveImageLevels( idImageOpts &opts, unsigned int flags, textureFilter_t filter );

/*
========================
idImage::DeriveOpts
========================
*/
ID_INLINE void idImage::DeriveOpts() {

	if ( usage == TD_FONT ) {
		// Unguarded, this asked for DXT1 on renderers with no S3TC, which
		// R_BinaryImageHeaderSupportedByRenderer then rejected -- so the font
		// was re-derived and rewritten on every single map load and its cache
		// entry could never be used. TD_LIGHTGRID below has always guarded the
		// same way; this is only catching up with it.
		//
		// CFM_GREEN_ALPHA survives the change: Load2DFromMemory applies that
		// swizzle before it looks at the format, so the font shader still finds
		// the coverage value in green either way.
		opts.format = glConfig.textureCompressionAvailable ? FMT_DXT1 : FMT_RGBA8;
		opts.colorFormat = CFM_GREEN_ALPHA;
		opts.numLevels = 4; // Retail Quake 4's generated font-atlas path keeps four mip levels.
		opts.gammaMips = true;
		return;
	}

	if ( opts.format == FMT_NONE ) {
		opts.colorFormat = CFM_DEFAULT;
// jmarshall - no need to compress
		switch (usage) {
		case TD_DEPTH:
			opts.format = FMT_DEPTH;
			break;
		case TD_LIGHT:
			opts.format = FMT_RGB565;
			opts.gammaMips = true;
			break;
		case TD_LIGHTGRID:
			opts.gammaMips = false;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = glConfig.textureCompressionAvailable ? FMT_DXT1 : FMT_RGB565;
			break;
		case TD_LIGHTGRID_VISIBILITY:
			opts.gammaMips = false;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = FMT_RGBA8;
			break;
		case TD_LIGHTGRID_PROBE:
			opts.gammaMips = false;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = FMT_RGBA8;
			break;
		case TD_LOOKUP_TABLE_MONO:
			opts.format = FMT_INT8;
			break;
		case TD_LOOKUP_TABLE_ALPHA:
			opts.format = FMT_ALPHA;
			break;
		case TD_LOOKUP_TABLE_RGB1:
		case TD_LOOKUP_TABLE_RGBA:
			opts.format = FMT_RGBA8;
			break;
		case TD_HIGH_QUALITY:
			// Preserve Quake 4's distinct "uncompressed/highquality" image bucket,
			// but keep it on openQ4's modern uncompressed RGBA8 path rather than
			// reviving older compressed-driver behavior.
			opts.gammaMips = false;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = FMT_RGBA8;
			break;
		case TD_PBR_COLOR:
			opts.gammaMips = true;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = FMT_SRGBA8;
			break;
		case TD_MATERIAL_DATA:
			opts.gammaMips = false;
			opts.colorFormat = CFM_DEFAULT;
			opts.format = FMT_RGBA8;
			break;
		default:
				// TD_SPECULAR, TD_BUMP, TD_DIFFUSE and TD_DEFAULT all land here.
				// R_ETC2FormatForUsage returns FMT_RGBA8 unless the renderer has
				// no S3TC and image_useETC2 opts this usage in, so gammaMips and
				// colorFormat stay exactly as they were.
				opts.gammaMips = false;
				opts.format = R_ETC2FormatForUsage( usage, cubeFiles != CF_2D );
				opts.colorFormat = CFM_DEFAULT;
				break;
		}

/*
		switch ( usage ) {
			case TD_COVERAGE:
				opts.format = FMT_DXT1;
				opts.colorFormat = CFM_GREEN_ALPHA;
				break;
			case TD_DEPTH:
				opts.format = FMT_DEPTH;
				break;
			case TD_DIFFUSE: 
				// TD_DIFFUSE gets only set to when its a diffuse texture for an interaction
				opts.gammaMips = true;
				opts.format = FMT_DXT5;
				opts.colorFormat = CFM_DEFAULT;
				break;
			case TD_SPECULAR:
				opts.gammaMips = true;
				opts.format = FMT_DXT1;
				opts.colorFormat = CFM_DEFAULT;
				break;
			case TD_DEFAULT:
				opts.gammaMips = true;
				opts.format = FMT_DXT5;
				opts.colorFormat = CFM_DEFAULT;
				break;
			case TD_BUMP:
				opts.format = FMT_DXT5;
				opts.colorFormat = CFM_NORMAL_DXT5;
				break;
			case TD_FONT:
				opts.format = FMT_DXT1;
				opts.colorFormat = CFM_GREEN_ALPHA;
				opts.numLevels = 4; // We only support 4 levels because we align to 16 in the exporter
				opts.gammaMips = true;
				break;
			case TD_LIGHT:
				opts.format = FMT_RGB565;
				opts.gammaMips = true;
				break;
			case TD_LOOKUP_TABLE_MONO:
				opts.format = FMT_INT8;
				break;
			case TD_LOOKUP_TABLE_ALPHA:
				opts.format = FMT_ALPHA;
				break;
			case TD_LOOKUP_TABLE_RGB1:
			case TD_LOOKUP_TABLE_RGBA:
				opts.format = FMT_RGBA8;
				break;
			default:
				assert( false );
				opts.format = FMT_RGBA8;
		}
*/
	}

	R_DeriveImageLevels( opts, flags, filter );
}

/*
========================
R_DeriveImageLevels

DeriveOpts' mip count, for an image worker that derives the levels of its own
copy of the options.
========================
*/
static void R_DeriveImageLevels( idImageOpts &opts, unsigned int flags, textureFilter_t filter ) {
	if ( opts.numLevels == 0 ) {
		opts.numLevels = 1;

		if ( ( flags & IMAGEFLAG_NOMIPS ) != 0 ) {
			// Keep Quake 4's "nomips" semantic as a single-level texture, but
			// let the sampler policy decide the best modern filtering for that level.
		} else if ( filter == TF_LINEAR || filter == TF_NEAREST ) {
			// don't create mip maps if we aren't going to be using them
		} else {
			int	temp_width = opts.width;
			int	temp_height = opts.height;
			while ( temp_width > 1 || temp_height > 1 ) {
				// A full chain for block formats too, as ETC2 and every DDS
				// already have: Load2DFromMemory pads each small level to whole
				// blocks. Stopping at the first level that was not a multiple of
				// four left a 100x60 DXT image with no mips at all.
				temp_width >>= 1;
				temp_height >>= 1;
				opts.numLevels++;
			}
		}
	}
}

static ID_INLINE bool R_GeneratedImageHeaderMatchesDerivedOpts( const bimageFile_t &header, const idImageOpts &derivedOpts, textureUsage_t usage ) {
	if ( header.colorFormat != derivedOpts.colorFormat ||
		header.textureType != derivedOpts.textureType ) {
		return false;
	}
	// an opaque image derived as DXT5 or ETC2 RGBA8 was stored at half the size
	if ( header.format != derivedOpts.format &&
		 header.format != R_ImageOpaqueSplitFormat( derivedOpts.format, derivedOpts.colorFormat, usage ) ) {
		return false;
	}

	if ( usage == TD_FONT && header.numLevels != derivedOpts.numLevels ) {
		return false;
	}

	return true;
}

static ID_INLINE bool R_BinaryImageHeaderSupportedByRenderer( const bimageFile_t &header ) {
	const textureFormat_t format = (textureFormat_t)header.format;
	if ( ( format == FMT_DXT1 || format == FMT_DXT5 ) && !glConfig.textureCompressionAvailable ) {
		return false;
	}
	if ( IsBPTCFormat( format ) && !glConfig.bptcTextureCompressionAvailable ) {
		return false;
	}
	if ( ( format == FMT_ETC2_RGB8 || format == FMT_ETC2_RGBA8 || format == FMT_EAC_RG11 ) &&
			!glConfig.etc2TextureCompressionAvailable ) {
		return false;
	}
	return true;
}

/*
========================
idImage::AllocImage
========================
*/
void idImage::AllocImage( const idImageOpts &imgOpts, textureFilter_t tf, textureRepeat_t tr ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	if ( ( filter != tf || repeat != tr || !( opts == imgOpts ) || defaulted || !imgOpts.isPersistant ) && !R_ImagePolicyContentMutation() ) return;
	filter = tf;
	repeat = tr;
	opts = imgOpts;
	defaulted = false;
	ClearResidencyTracking();
	DeriveOpts();
	AllocImage();
}

/*
================
GenerateImage
================
*/
void idImage::GenerateImage( const byte *pic, int width, int height, textureFilter_t filterParm, textureRepeat_t repeatParm, textureUsage_t usageParm ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	if ( IsFileBacked() && !R_ImagePolicyContentMutation() ) return;
	PurgeImage();

	filter = filterParm;
	repeat = repeatParm;
	usage = usageParm;
	cubeFiles = CF_2D;
	defaulted = false;
	ClearResidencyTracking();

	opts.textureType = TT_2D;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 0;
	DeriveOpts();

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before the render starts would miss
	// the generated texture
	if ( !tr.IsOpenGLRunning() ) {
		return;
	}

	idBinaryImage im( GetName() );
	if (!im.Load2DFromMemory( width, height, pic, opts.numLevels, opts.format, opts.colorFormat, opts.gammaMips, ( flags & IMAGEFLAG_FILTER_NEUTRAL_ALPHA ) != 0 )) return;

	AllocImage();

	const int imageCount = im.NumImages();
	for ( int i = 0; i < imageCount; i++ ) {
		const bimageImage_t & img = im.GetImageHeader( i );
		const byte * data = im.GetImageData( i );
		SubImageUpload( img.level, 0, 0, img.destZ, img.width, img.height, data );
	}
}

/*
====================
GenerateCubeImage

Non-square cube sides are not allowed
====================
*/
void idImage::GenerateCubeImage( const byte *pic[6], int size, textureFilter_t filterParm, textureUsage_t usageParm ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	if ( IsFileBacked() && !R_ImagePolicyContentMutation() ) return;
	PurgeImage();

	filter = filterParm;
	repeat = TR_CLAMP;
	usage = usageParm;
	cubeFiles = CF_NATIVE;
	defaulted = false;
	ClearResidencyTracking();

	opts.textureType = TT_CUBIC;
	opts.width = size;
	opts.height = size;
	opts.numLevels = 0;
	DeriveOpts();

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before the render starts would miss
	// the generated texture
	if ( !tr.IsOpenGLRunning() ) {
		return;
	}

	idBinaryImage im( GetName() );
	if (!im.LoadCubeFromMemory( size, pic, opts.numLevels, opts.format, opts.gammaMips )) return;

	AllocImage();

	const int imageCount = im.NumImages();
	for ( int i = 0; i < imageCount; i++ ) {
		const bimageImage_t & img = im.GetImageHeader( i );
		const byte * data = im.GetImageData( i );
		SubImageUpload( img.level, 0, 0, img.destZ, img.width, img.height, data );
	}
}

/*
===============
GetGeneratedName

name contains GetName() upon entry
===============
*/
 void idImage::GetGeneratedName( idStr &_name, const char *_policyName, const textureUsage_t &_usage, const cubeFiles_t &_cube, bool allowDownSize, unsigned int flags, const imageDownsizePolicy_t* consumed ) {
	idStr extension;

	_name.ExtractFileExtension( extension );
	_name.StripFileExtension();

	_name += va( "#__%02d%02d", (int)_usage, (int)_cube );
	if ( R_IsLegacyScopeDistortionMask( _policyName ) ) {
		// Do not reuse a decoded DXT cache, including in production mode.
		_name += "scope1";
	}
	if ( _usage == TD_PBR_COLOR ) {
		// Reject caches made with gamma-2.2 RGB/alpha filtering, including in
		// production mode where source/derived-option checks are omitted.
		_name += "s1";
	}
	if ( _usage == TD_BUMP ) {
		// Reject bump maps decoded before BC7 and uncompressed normal maps that
		// keep X in alpha were recognised (#255). Quake 4's own precomputed
		// bump maps upload as they are and never reach this cache.
		_name += "n1";
	}
	if ( _cube != CF_2D ) {
		// Cube faces are assembled on the CPU before they reach the generated
		// file, so a change to that assembly invalidates every cached cube even
		// though the pk4 sources it names are untouched. Bump this revision with
		// any such change: builds up to 0.9.x cached faces that had the retail
		// progimg/ camera->native conversion applied twice, which left skyboxes
		// mis-oriented until the cache was deleted by hand.
		_name += "r2";
	}
	const unsigned int downsizeSignature = R_GetImageDownsizeSignature( _policyName, _usage, allowDownSize, consumed );
	if ( downsizeSignature != 0 ) {
		_name += va( "d%08x", downsizeSignature );
	}
	if ( flags != 0 ) {
		_name += va( "f%08x", flags );
	}
	if ( extension.Length() > 0 ) {
		_name.SetFileExtension( extension );
	}
}

static bool R_IsPreferredDDSStale( const idStr &preferredDDSName, ID_TIME_T preferredDDSFileTime, ID_TIME_T originalSourceTime ) {
	if ( originalSourceTime == FILE_NOT_FOUND_TIMESTAMP ) {
		return false;
	}
	// Both arrive as content stamps. A pk4 member's stamp is an identity, not a
	// time; it orders as the 0 every pak file has always reported.
	preferredDDSFileTime = FS_ContentStampOrderTime( preferredDDSFileTime );
	originalSourceTime = FS_ContentStampOrderTime( originalSourceTime );
	if ( preferredDDSFileTime >= originalSourceTime ) {
		return false;
	}

	// Retail PK4 timestamps can differ by one or two ZIP timestamp quanta even
	// though progimg/ and its source were produced together. Loose overrides
	// remain strict once they exceed that narrow stock-archive allowance.
	const bool retailProgramDDS = preferredDDSName.IcmpPrefix( "progimg/" ) == 0;
	return !retailProgramDDS || originalSourceTime - preferredDDSFileTime > 4;
}

/*
===============
R_ImageSourceStampCurrent

Whether a reload may keep an image loaded from a source stamped `loaded`. Loose
files keep the old "not newer" rule. A pk4 member's content stamp is an
identity with no order, so any difference means the member changed.
===============
*/
static bool R_ImageSourceStampCurrent( ID_TIME_T current, ID_TIME_T loaded ) {
	if ( current == FILE_NOT_FOUND_TIMESTAMP ) {
		return true;
	}
	if ( FS_IsPakMemberContentStamp( current ) || FS_IsPakMemberContentStamp( loaded ) ) {
		return current == loaded;
	}
	return current <= loaded;
}

/*
===============
ActuallyLoadImage

Absolutely every image goes through this path
On exit, the idImage will have a valid OpenGL texture number that can be bound
===============
*/
/*
==============
idImage::MakeLayeredDefault

The stand-in for a volume or texture array that did not
load, 4x4x4 black (TT_3D) or 4x4 black in four layers (TT_2D_ARRAY), so the
GLSL sampler that asked for it binds an image of its own type.
==============
*/
void idImage::MakeLayeredDefault( cubeFiles_t request ) {
	opts.textureType = request == CF_VOLUME ? TT_3D : TT_2D_ARRAY;
	opts.format = FMT_RGBA8;
	opts.colorFormat = CFM_DEFAULT;
	opts.width = 4;
	opts.height = 4;
	opts.depth = 4;
	opts.numLevels = 1;
	opts.gammaMips = false;
	AllocImage();
	byte clear[4 * 4 * 4];
	memset( clear, 0, sizeof( clear ) );
	for ( int z = 0; z < opts.depth; z++ ) {
		SubImageUpload( 0, 0, 0, z, opts.width, opts.height, clear );
	}
	defaulted = true;
	generatedCacheContent = false;
}

/*
==============
PredictDirectDDSPayload

Mirrors ActuallyLoadImage's direct-DDS decision without its staleness check;
the preferred-source resolution is memoized for the level load, so the load
itself asks again for free.
==============
*/
bool idImage::PredictDirectDDSPayload( idStr &path ) const {
	if ( scratchImage || generatorFunction != NULL || cubeFiles != CF_2D || usage == TD_PBR_COLOR
			|| R_ImagePolicyUsesPreparedContent() ) {
		return false;
	}
	idStr name = GetName();
	idStr extension;
	name.ExtractFileExtension( extension );
	if ( idStr::Icmp( extension.c_str(), "dds" ) == 0 ) {
		path = name;
	} else {
		bool precompressed = false;
		if ( !R_ResolvePreferredDDSImageSource( GetName(), path, NULL, true, &precompressed ) || !precompressed ) {
			return false;
		}
	}
	path.BackSlashesToSlashes();
	return true;
}

int idImageUploadErrorScope::depth = 0;
bool idImageUploadErrorScope::pending = false;

idImageUploadErrorScope::~idImageUploadErrorScope() {
	if ( --depth == 0 && pending ) {
		pending = false;
		GL_CheckErrors();
	}
}

/*
========================
Image decode route

The settings reload sets a route around one image's load (ReloadOrDefer, then
PublishDecodeJob). Main thread only; any other image loaded meanwhile ignores it.
========================
*/
enum imageDecodeRouteMode_t {
	IMAGE_DECODE_DEFER = 1,
	IMAGE_DECODE_PUBLISH = 2
};

struct imageDecodeRoute_t {
	imageDecodeRouteMode_t				mode = IMAGE_DECODE_DEFER;
	const idImage *						image = NULL;
	std::shared_ptr<imageDecodeJob_t>	job;
	bool								deferred = false;
	bool								published = false;
};

static imageDecodeRoute_t *imageDecodeRoute = NULL;

class idScopedImageDecodeRoute {
public:
	explicit idScopedImageDecodeRoute( imageDecodeRoute_t *route ) : previous( imageDecodeRoute ) { imageDecodeRoute = route; }
	~idScopedImageDecodeRoute() { imageDecodeRoute = previous; }
private:
	imageDecodeRoute_t *previous;
};

static bool R_SameDownsizePolicy( const imageDownsizePolicy_t &a, const imageDownsizePolicy_t &b ) {
	return a.maxDimension == b.maxDimension && a.mipShift == b.mipShift && a.minDimension == b.minDimension;
}

static bool R_SameDecodeOpts( const idImageOpts &a, const idImageOpts &b ) {
	return a.textureType == b.textureType && a.format == b.format && a.colorFormat == b.colorFormat
		&& a.gammaMips == b.gammaMips;
}

/*
========================
R_RunImageDecodeJob

The worker's half of the decode branch in ActuallyLoadImage, line for line:
the image program from the recorded files, the reduction, the levels, the
opaque split and the block compression. Exceptions (an error raised off the
main thread throws) fail the job.
========================
*/
bool R_RunImageDecodeJob( imageDecodeJob_t &job ) {
	const double start = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count();
	byte *pic = NULL;
	bool ok = false;
	try {
		idScopedImageFileTape replay( &job.tape, IMAGE_TAPE_REPLAY );
		int width = 0, height = 0;
		ID_TIME_T stamp = FILE_NOT_FOUND_TIMESTAMP;
		textureUsage_t usage = job.usage;
		R_LoadImageProgramForDeclaredUsage( job.sourceName.c_str(), &pic, &width, &height, &stamp, usage );
		if ( pic != NULL && !job.tape.missed ) {
			imageReductionResult_t reduction{};
			R_ResolveImageReduction( job.policy, width, height, 0, reduction );
			int expectedWidth = width, expectedHeight = height;
			R_ApplyImageDownsizePolicy( job.policy, expectedWidth, expectedHeight );
			R_DownsizeLoadedImageData( job.imageName.c_str(), usage, job.allowDownSize, pic, width, height, &job.policy );
			const bool exact = width == expectedWidth && height == expectedHeight;
			reduction.selectedWidth = width;
			reduction.selectedHeight = height;
			if ( !exact ) {
				reduction.status = IR_FAILED;
			}
			idImageOpts opts = job.opts;
			opts.width = width;
			opts.height = height;
			opts.numLevels = 0;
			R_DeriveImageLevels( opts, job.flags, job.filter );
			const textureFormat_t opaqueFormat = R_ImageOpaqueSplitFormat( opts.format, opts.colorFormat, usage );
			if ( opaqueFormat != FMT_NONE && R_ImagePixelsOpaque( pic, width, height ) ) {
				opts.format = opaqueFormat;
			}
			std::unique_ptr<idBinaryImage> image( new idBinaryImage( job.generatedName.c_str() ) );
			if ( image->Load2DFromMemory( opts.width, opts.height, pic, opts.numLevels, opts.format, opts.colorFormat,
					opts.gammaMips, ( job.flags & IMAGEFLAG_FILTER_NEUTRAL_ALPHA ) != 0 ) ) {
				job.image = std::move( image );
				job.resultOpts = opts;
				job.resultUsage = usage;
				job.reduction = reduction;
				job.exactReduction = exact;
				job.sourceFileTime = stamp;
				ok = !job.tape.missed;
			}
		}
	} catch ( ... ) {
		ok = false;
	}
	if ( pic != NULL ) {
		Mem_Free( pic );
	}
	job.decoded = ok;
	if ( !ok ) {
		job.image.reset();
	}
	// the recorded bytes are spent either way
	job.tape.files.clear();
	job.tape.files.shrink_to_fit();
	job.workerMsec = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count() - start;
	return ok;
}

/*
========================
idImage::ReloadOrDefer / PublishDecodeJob
========================
*/
bool idImage::ReloadOrDefer( std::shared_ptr<imageDecodeJob_t> &job ) {
	job.reset();
	if ( !IsFileBacked() || cubeFiles != CF_2D || usage == TD_FONT ) {
		Reload( true );
		return false;
	}
	if ( !R_ImagePolicyOperationAllowed() || !R_ImagePolicyContentMutation() ) {
		return false;
	}

	// What a load writes before it reaches the decode, put back if it stops there.
	const idImageOpts savedOpts = opts;
	const textureUsage_t savedUsage = usage;
	const bool savedDefaulted = defaulted;
	const ID_TIME_T savedSourceFileTime = sourceFileTime;
	const ID_TIME_T savedBinaryFileTime = binaryFileTime;
	const reductionKey_t savedReductionKey = loadedReductionKey;
	const imageConsumedPolicy_t savedConsumedPolicy = consumedPolicy;
	const uint64_t savedConsumedRevision = consumedLoadRevision;
	const bool savedGeneratedCacheContent = generatedCacheContent;
	// the pixels stay as they are, so a capped texture stays queued for its
	// mip-stream promotion and a retained one stays in the LRU pool
	const bool savedMipStreamPending = mipStreamPending;
	const int savedMipStreamTargetWidth = mipStreamTargetWidth;
	const int savedMipStreamTargetHeight = mipStreamTargetHeight;
	const uint32_t savedMipStreamLastVisibleFrame = mipStreamLastVisibleFrame;
	const float savedMipStreamLastVisibleDistSq = mipStreamLastVisibleDistSq;
	const bool savedRetainedInLru = retainedInLru;
	const uint64_t storageBefore = storageGeneration;

	imageDecodeRoute_t route;
	route.mode = IMAGE_DECODE_DEFER;
	route.image = this;
	{
		idScopedImageDecodeRoute scope( &route );
		ActuallyLoadImage( false );
	}
	if ( route.deferred ) {
		opts = savedOpts;
		usage = savedUsage;
		defaulted = savedDefaulted;
		sourceFileTime = savedSourceFileTime;
		binaryFileTime = savedBinaryFileTime;
		loadedReductionKey = savedReductionKey;
		consumedPolicy = savedConsumedPolicy;
		consumedLoadRevision = savedConsumedRevision;
		generatedCacheContent = savedGeneratedCacheContent;
		mipStreamPending = savedMipStreamPending;
		mipStreamTargetWidth = savedMipStreamTargetWidth;
		mipStreamTargetHeight = savedMipStreamTargetHeight;
		mipStreamLastVisibleFrame = savedMipStreamLastVisibleFrame;
		mipStreamLastVisibleDistSq = savedMipStreamLastVisibleDistSq;
		retainedInLru = savedRetainedInLru;
		job = route.job;
		return true;
	}
	// Reload( true ) purges before it loads. A load that allocated has purged
	// the old texture itself; one that returned without storage must not leave
	// the old texture standing behind options that no longer describe it.
	if ( storageGeneration == storageBefore ) {
		PurgeImage();
	}
	return false;
}

bool idImage::PublishDecodeJob( const std::shared_ptr<imageDecodeJob_t> &job ) {
	imageDecodeRoute_t route;
	route.mode = IMAGE_DECODE_PUBLISH;
	route.image = this;
	route.job = job;
	idScopedImageDecodeRoute scope( &route );
	Reload( true );
	return route.published;
}

void idImage::ActuallyLoadImage( bool fromBackEnd ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	if ( R_RenderThread_OnRenderThread() && R_RenderThread_FrontEndMayOverlap() ) {
		// Image decoding and VFS access are single-threaded on the main thread;
		// never mutate global parse/timing state while front-end overlap is active.
		return;
	}
	R_RenderThread_Sync( "image content" );
	if ( !R_ImagePolicyContentMutation() ) return;


	// if we don't have a rendering context yet, just return
	if ( !tr.IsOpenGLRunning() ) {
		return;
	}

	// ScratchImage can adopt an intrinsic placeholder (for example the forward
	// resolve images). Its current owner supplies the storage configuration;
	// the original generator must not reset it to the placeholder on reload.
	if ( scratchImage ) {
		DeriveOpts();
		AllocImage();
		generatedCacheContent = false;
		return;
	}

	if ( generatorFunction ) {
		generatorFunction( this );
		generatedCacheContent = false;
		return;
	}

	imageConsumedLoad_t consumedLoad(*this);
	// The settings this load reads; they cannot change while it runs. A
	// prepared recovery candidate below was built before teardown, maybe under
	// other settings, so it leaves the key unknown and the next change reloads it.
	loadedReductionKey = CurrentReductionKey();
    // A held recovery preparation owns complete CPU candidates read and hashed
    // before teardown. Never fall back to a different VFS source after taking
    // such a candidate, including on an allocation/upload refusal.
    if (R_ImagePolicyUsesPreparedContent()) try {
        const idBinaryImage* prepared=nullptr; imagePortableContent_t descriptor{};
        const int selected=R_ImagePolicyBorrowPreparedContent(this,prepared,descriptor);
        if (selected<0) return;
        if (selected>0) {
            if (!consumedLoad.Prepared(descriptor)) { R_ImagePolicyObserveError("Prepared image observation was refused"); return; }
            const bimageFile_t& h=prepared->GetFileHeader();
            opts.textureType=static_cast<textureType_t>(h.textureType);opts.format=static_cast<textureFormat_t>(h.format);
            opts.colorFormat=static_cast<textureColor_t>(h.colorFormat);opts.width=h.width;opts.height=h.height;opts.numLevels=h.numLevels;
            defaulted=false;
            const auto source=descriptor.scope==IPC_DIRECT_SOURCE?ICS_DIRECT_DDS:ICS_GENERATED;
            consumedLoad.Content(*prepared,source);
            {
                idImageUploadErrorScope uploadErrors;
                AllocImage();
                for(int i=0;i<prepared->NumImages();++i){const bimageImage_t& part=prepared->GetImageHeader(i);
                    SubImageUpload(part.level,0,0,part.destZ,part.width,part.height,prepared->GetImageData(i));}
            }
            loadedSourceName=descriptor.file.qpath;
            generatedCacheContent = source == ICS_GENERATED;
            loadedReductionKey = reductionKey_t();
            consumedLoad.Loaded(source);
            return;
        }
    } catch (...) { R_ImagePolicyObserveError("Prepared CPU image publication failed"); return; }
	const imageDownsizePolicy_t& consumedDownsize = consumedLoad.Policy();
	imageConsumedSource_t consumedSource = ICS_UNKNOWN;
    imageReductionResult_t consumedReduction{};
    bool exactDecodedReduction = false;
	defaulted = false;
	mipStreamPending = false;
	mipStreamTargetWidth = 0;
	mipStreamTargetHeight = 0;
	mipStreamLastVisibleFrame = 0;
	mipStreamLastVisibleDistSq = 1e30f;
	retainedInLru = false;
	const bool entryMipStreamEligible = globalImages->IsMipStreamingEntryPass() && !fromBackEnd
		&& cubeFiles == CF_2D && allowDownSize && !referencedOutsideLevelLoad && !scratchImage
		&& ( flags & IMAGEFLAG_NOMIPS ) == 0 && filter != TF_LINEAR && filter != TF_NEAREST
		&& usage != TD_FONT && usage != TD_HIGH_QUALITY && usage != TD_LIGHT
		&& usage != TD_LOOKUP_TABLE_MONO && usage != TD_LOOKUP_TABLE_RGBA;
	const int entryMipStreamCap = entryMipStreamEligible ? globalImages->GetMipStreamingEntryMaxDimension() : 0;
	// File-backed options may have been replaced by a directly uploaded DDS on
	// the previous load. Re-derive them from the image's declared usage so a
	// cvar/path change can safely move between BC/DXT and ordinary RGBA data.
	opts.format = FMT_NONE;
	opts.colorFormat = CFM_DEFAULT;
	opts.width = 0;
	opts.height = 0;
	opts.depth = 1;
	opts.numLevels = 0;
	opts.gammaMips = false;

	// A volume or texture array request no loader above answered: none of
	// the sources below holds one, so it gets a black stand-in of the kind
	// asked for, and a sampler3D or sampler2DArray still binds.
	if ( cubeFiles == CF_VOLUME || cubeFiles == CF_ARRAY ) {
		idLib::Warning( "Image '%s' is named as a %s; no image source here supplies one",
			GetName(), cubeFiles == CF_VOLUME ? "volume" : "texture array" );
		MakeLayeredDefault( cubeFiles );
		return;
	}

	bool sourceFileTimeKnown = false;
	// read through the cvar system rather than the framework-owned idCVar
	// object so this file stays linkable inside a renderer module
	if ( cvarSystem->GetCVarInteger( "com_productionMode" ) != 0 ) {
		sourceFileTime = FILE_NOT_FOUND_TIMESTAMP;
		sourceFileTimeKnown = true;
		if ( cubeFiles != CF_2D ) {
			opts.textureType = TT_CUBIC;
			repeat = TR_CLAMP;
		}
	} else {
		if ( cubeFiles != CF_2D ) {
			opts.textureType = TT_CUBIC;
			repeat = TR_CLAMP;
		} else {
			opts.textureType = TT_2D;
		}
	}

	// Figure out opts.colorFormat and opts.format so we can make sure the binary image is up to date
	DeriveOpts();
	bool compressDecoded = false;
	if ( opts.format == FMT_RGBA8 ) {
		textureColor_t compressedColor = CFM_DEFAULT;
		const textureFormat_t compressedFormat = R_DecodedImageCompression( usage, cubeFiles, allowDownSize, GetName(), compressedColor );
		if ( compressedFormat != FMT_NONE ) {
			opts.format = compressedFormat;
			opts.colorFormat = compressedColor;
			compressDecoded = true;
		}
	}

	// the cache file name: compressed images get their own ("c1"), so turning
	// image_useCompression on and off again finds both copies rather than
	// re-deriving and overwriting one each time; the unmipped sampler policy
	// changes the generated mip count ( DeriveOpts ), so it keeps its own too
	auto decorateGeneratedName = [&]( idStr &name ) {
		if ( !compressDecoded && filter != TF_LINEAR && filter != TF_NEAREST ) {
			return;
		}
		idStr nameExt;
		name.ExtractFileExtension( nameExt );
		name.StripFileExtension();
		if ( compressDecoded ) {
			name += "c1";
		}
		if ( filter == TF_LINEAR || filter == TF_NEAREST ) {
			name += "m0";
		}
		if ( nameExt.Length() > 0 ) {
			name.SetFileExtension( nameExt );
		}
	};

	idStr generatedName = GetName();
	GetGeneratedName( generatedName, GetName(), usage, cubeFiles, allowDownSize, flags, &consumedDownsize );
	decorateGeneratedName( generatedName );
	idStr sourceExtension;
	idStr sourceName = GetName();
	sourceName.ExtractFileExtension( sourceExtension );
	const bool explicitDDSImage = idStr::Icmp( sourceExtension.c_str(), "dds" ) == 0;
	idStr preferredDDSName;
	ID_TIME_T preferredDDSFileTime = FILE_NOT_FOUND_TIMESTAMP;
	bool preferredDDSPrecompressed = false;
	bool retailResultSuperseded = false;
	bool preferredDDSImage = !explicitDDSImage &&
		cubeFiles == CF_2D &&
		R_ResolvePreferredDDSImageSource( GetName(), preferredDDSName, &preferredDDSFileTime, true, &preferredDDSPrecompressed, &retailResultSuperseded );
	if ( retailResultSuperseded && !preferredDDSImage && usage == TD_BUMP && glConfig.textureCompressionAvailable ) {
		// A texture pack replaced an input of a bump map Quake 4 ships
		// precomputed, so it is built again here. Store it the way Quake 4's
		// own is stored, DXT5 with X in alpha (RXGB), not as RGBA8: a 2K pack
		// would otherwise add about 21 MB per bump map.
		opts.format = FMT_DXT5;
		opts.colorFormat = CFM_NORMAL_DXT5;
	}
	if ( preferredDDSImage && !fileSystem->InProductionMode() ) {
		ID_TIME_T originalSourceTime = FILE_NOT_FOUND_TIMESTAMP;
		{
			idScopedImageLoadPhase probePhase( imageLoadPhaseTimings.probeMsec, imageLoadPhaseTimings.probeCount );
			R_LoadImageProgramForDeclaredUsage( GetName(), NULL, NULL, NULL, &originalSourceTime, usage );
		}
		if ( R_IsPreferredDDSStale( preferredDDSName, preferredDDSFileTime, originalSourceTime ) ) {
			if ( cvarSystem->GetCVarBool( "image_showPrecompressedTextures" ) ) {
				// Say which file won: a pk4 member never makes a DDS stale, so it
				// is always a loose file, and players otherwise have to guess
				// which of their folders holds it (#217).
				idStr loosePaths;
				if ( R_DescribeLooseImageSources( GetName(), loosePaths ) > 0 ) {
					common->Printf( "Ignoring stale DDS replacement %s for %s: newer loose source %s\n",
						preferredDDSName.c_str(), GetName(), loosePaths.c_str() );
				} else {
					common->Printf( "Ignoring stale DDS replacement %s for %s\n", preferredDDSName.c_str(), GetName() );
				}
			}
			preferredDDSImage = false;
			preferredDDSPrecompressed = false;
			sourceFileTime = originalSourceTime;
			sourceFileTimeKnown = true;
		} else {
			sourceFileTime = preferredDDSFileTime;
			sourceFileTimeKnown = true;
		}
	}
	if ( preferredDDSImage && cvarSystem->GetCVarBool( "image_showPrecompressedTextures" ) ) {
		common->Printf( "Using DDS replacement %s for %s\n", preferredDDSName.c_str(), GetName() );
	}
	const bool selectedDDSImage = explicitDDSImage || preferredDDSImage;
	const bool bypassGeneratedFile = ( explicitDDSImage || preferredDDSPrecompressed ) && usage != TD_PBR_COLOR;
	idStr selectedSourceName = GetName();
	if ( preferredDDSImage ) {
		selectedSourceName = preferredDDSName;
	}
	if ( preferredDDSImage && !preferredDDSPrecompressed ) {
		generatedName = preferredDDSName;
		GetGeneratedName( generatedName, GetName(), usage, cubeFiles, allowDownSize, flags, &consumedDownsize );
		decorateGeneratedName( generatedName );
	}
	bool q4StockImageCandidateResolved = false;
	if ( !explicitDDSImage && !preferredDDSImage && cubeFiles == CF_2D ) {
		bool stockFallbackSelected = false;
		q4StockImageCandidateResolved = R_SelectMissingQ4StockImageSource( GetName(), selectedSourceName,
			sourceFileTime, stockFallbackSelected );
		if ( q4StockImageCandidateResolved ) {
			sourceFileTimeKnown = true;
			R_AddMissingQ4StockImageCacheIdentity( generatedName, stockFallbackSelected );
		}
	}
	idStr selectedLoadSourceName = preferredDDSImage ? preferredDDSName : selectedSourceName;
	const char *loadSourceName = selectedLoadSourceName.c_str();

	idBinaryImage im( generatedName );
	// Publishing a worker's decode: the deferral a few frames ago found no
	// usable cache entry under this name, and nothing writes one meanwhile, so
	// the two cache reads (1.3 ms each on a miss) are not repeated.
	const bool publishingWorkerResult = imageDecodeRoute != NULL && imageDecodeRoute->image == this
		&& imageDecodeRoute->mode == IMAGE_DECODE_PUBLISH && imageDecodeRoute->job != NULL && imageDecodeRoute->job->decoded
		&& imageDecodeRoute->job->generatedName.Cmp( generatedName.c_str() ) == 0;
	if ( bypassGeneratedFile || publishingWorkerResult ) {
		binaryFileTime = FILE_NOT_FOUND_TIMESTAMP;
	} else {
		idScopedImageLoadPhase generatedPhase( imageLoadPhaseTimings.generatedMsec, imageLoadPhaseTimings.generatedCount );
		binaryFileTime = im.LoadFromGeneratedFileUnchecked();
	}

	// BFHACK, do not want to tweak on buildgame so catch these images here
	if ( !bypassGeneratedFile && !publishingWorkerResult && binaryFileTime == FILE_NOT_FOUND_TIMESTAMP ) {
		int c = 1;
		while ( c-- > 0 ) {
			if ( generatedName.Find( "guis/assets/white#__0000", false ) >= 0 ) {
				generatedName.Replace( "white#__0000", "white#__0200" );
				im.SetName( generatedName );
				binaryFileTime = im.LoadFromGeneratedFileUnchecked();
				break;
			}
			if ( generatedName.Find( "guis/assets/white#__0100", false ) >= 0 ) {
				generatedName.Replace( "white#__0100", "white#__0200" );
				im.SetName( generatedName );
				binaryFileTime = im.LoadFromGeneratedFileUnchecked();
				break;
			}
			if ( generatedName.Find( "textures/black#__0100", false ) >= 0 ) {
				generatedName.Replace( "black#__0100", "black#__0200" );
				im.SetName( generatedName );
				binaryFileTime = im.LoadFromGeneratedFileUnchecked();
				break;
			}
			if ( generatedName.Find( "textures/decals/bulletglass1_d#__0100", false ) >= 0 ) {
				generatedName.Replace( "bulletglass1_d#__0100", "bulletglass1_d#__0200" );
				im.SetName( generatedName );
				binaryFileTime = im.LoadFromGeneratedFileUnchecked();
				break;
			}
			if ( generatedName.Find( "models/monsters/skeleton/skeleton01_d#__1000", false ) >= 0 ) {
				generatedName.Replace( "skeleton01_d#__1000", "skeleton01_d#__0100" );
				im.SetName( generatedName );
				binaryFileTime = im.LoadFromGeneratedFileUnchecked();
				break;
			}
		}
	}
	const bool productionMode = fileSystem->InProductionMode();
	auto acceptGeneratedImage = [&]( ID_TIME_T candidateFileTime ) -> bool {
		if ( candidateFileTime == FILE_NOT_FOUND_TIMESTAMP ) {
			return false;
		}
		// A rejection here throws the cache entry away and re-derives the image
		// from source, which on a device with no DDS fast path means decoding
		// and recompressing it -- the single most expensive thing a map load
		// does. Each gate reports both sides, because a systematically wrong
		// timestamp or a stale opts field makes the cache silently useless
		// while still looking populated on disk.
		const bool reportGeneratedCache = cvarSystem->GetCVarBool( "image_showGeneratedImageWrites" );
		if ( !productionMode ) {
			if ( !sourceFileTimeKnown ) {
				idScopedImageLoadPhase probePhase( imageLoadPhaseTimings.probeMsec, imageLoadPhaseTimings.probeCount );
				if ( cubeFiles != CF_2D ) {
					R_LoadCubeImages( GetName(), cubeFiles, NULL, NULL, &sourceFileTime );
				} else if ( preferredDDSImage ) {
					sourceFileTime = preferredDDSFileTime;
				} else {
					R_LoadImageProgramForDeclaredUsage( GetName(), NULL, NULL, NULL, &sourceFileTime, usage );
				}
				sourceFileTimeKnown = true;
			}
			if ( im.GetFileHeader().sourceFileTime != sourceFileTime ) {
				if ( reportGeneratedCache ) {
					common->Printf( "generated cache MISS %s: header=%lld computed=%lld (source '%s'%s)\n",
						generatedName.c_str(),
						( long long )im.GetFileHeader().sourceFileTime,
						( long long )sourceFileTime,
						selectedSourceName.c_str(),
						preferredDDSImage ? ", dds replacement" : "" );
				}
				im.Clear();
				return false;
			}
		}
		if ( !R_BinaryImageHeaderSupportedByRenderer( im.GetFileHeader() ) ) {
			if ( reportGeneratedCache ) {
				common->Printf( "generated cache UNSUPPORTED %s: format=%d\n",
					generatedName.c_str(), im.GetFileHeader().format );
			}
			im.Clear();
			return false;
		}
		// The opts check stays on in production mode. It costs nothing -- the header
		// is already in memory -- and the generated file name does not encode the
		// texture format, so it is the only thing that notices when a cvar such as
		// image_useETC2 changes what DeriveOpts just asked for. Skipping it made a
		// format change silently reuse cache entries written in the old format.
		// Production mode is meant to skip source timestamp validation, nothing else.
		if ( !R_GeneratedImageHeaderMatchesDerivedOpts( im.GetFileHeader(), opts, usage ) ) {
			if ( reportGeneratedCache ) {
				const bimageFile_t &h = im.GetFileHeader();
				common->Printf( "generated cache OPTSMISS %s: fmt hdr=%d drv=%d, color hdr=%d drv=%d, type hdr=%d drv=%d, usage=%d\n",
					generatedName.c_str(),
					h.format, opts.format,
					h.colorFormat, opts.colorFormat,
					h.textureType, opts.textureType,
					(int)usage );
			}
			im.Clear();
			return false;
		}
		if ( reportGeneratedCache ) {
			common->Printf( "generated cache hit %s\n", generatedName.c_str() );
		}
		return true;
	};

	bool generatedImageAccepted = acceptGeneratedImage( binaryFileTime );
	if ( !generatedImageAccepted && !bypassGeneratedFile && !publishingWorkerResult ) {
		{
			idScopedImageLoadPhase generatedPhase( imageLoadPhaseTimings.generatedMsec, imageLoadPhaseTimings.generatedCount );
			binaryFileTime = im.LoadFromCompactGeneratedFileUnchecked();
		}
		generatedImageAccepted = acceptGeneratedImage( binaryFileTime );
	}
	if ( generatedImageAccepted ) {
		consumedSource = ICS_GENERATED;
		const bimageFile_t & header = im.GetFileHeader();
		opts.width = header.width;
		opts.height = header.height;
		opts.numLevels = header.numLevels;
		opts.colorFormat = (textureColor_t)header.colorFormat;
		opts.format = (textureFormat_t)header.format;
		opts.textureType = (textureType_t)header.textureType;
		//if ( cvarSystem->GetCVarBool( "fs_buildresources" ) ) {
		//	// for resource gathering write this image to the preload file for this map
		//	fileSystem->AddImagePreload( GetName(), filter, repeat, usage, cubeFiles );
		//}
	} else {
		idScopedImageLoadPhase decodePhase( imageLoadPhaseTimings.decodeMsec, imageLoadPhaseTimings.decodeCount );
		im.Clear();
		bool loadedPrecompressedDDS = false;
		if ( cubeFiles != CF_2D ) {
			int size;
            byte *pics[6]{};
            struct ReleaseFaces { byte** pics; ~ReleaseFaces() { for (int i = 0; i < 6; ++i) if (pics[i]) Mem_Free(pics[i]); } } releaseFaces{pics};

			if ( !R_LoadCubeImages( GetName(), cubeFiles, pics, &size, &sourceFileTime ) || size == 0 ) {
				idLib::Warning( "Couldn't load cube image: %s", GetName() );
				// create a default so it doesn't get continuously reloaded
				opts.textureType = TT_CUBIC;
				repeat = TR_CLAMP;
				opts.format = FMT_RGBA8;
				opts.colorFormat = CFM_DEFAULT;
				opts.width = 8;
				opts.height = 8;
				opts.numLevels = 1;
				DeriveOpts();
				AllocImage();

				// clear the data so it's not left uninitialized
				idTempArray<byte> clear( opts.width * opts.height * 4 );
				memset( clear.Ptr(), 0, clear.Size() );
				for ( int level = 0; level < opts.numLevels; level++ ) {
					for ( int side = 0; side < 6; side++ ) {
						SubImageUpload( level, 0, 0, side, opts.width >> level, opts.height >> level, clear.Ptr() );
					}
				}

				defaulted = true;
				generatedCacheContent = false;
				return;
			}

            R_ResolveImageReduction(consumedDownsize, size, size, 0, consumedReduction);
            exactDecodedReduction = R_DownsizeLoadedCubeImageData( GetName(), usage, allowDownSize, pics, size, &consumedDownsize );
            consumedReduction.selectedWidth = consumedReduction.selectedHeight = size;
            if (!exactDecodedReduction) consumedReduction.status = IR_FAILED;
			consumedSource = ICS_DECODED_CUBE;
			opts.textureType = TT_CUBIC;
			repeat = TR_CLAMP;
			opts.width = size;
			opts.height = size;
			opts.numLevels = 0;
			DeriveOpts();
			if (!im.LoadCubeFromMemory( size, (const byte **)pics, opts.numLevels, opts.format, opts.gammaMips )) return;
			repeat = TR_CLAMP;

		} else {
			int width, height;
			byte *pic = NULL;
            struct ReleasePixels { byte*& pic; ~ReleasePixels() { if (pic) Mem_Free(pic); } } releasePixels{pic};
			imageDownsizePolicy_t precompressedDownsizePolicy;
			precompressedDownsizePolicy = consumedDownsize;
			const bool usePrecompressedMipmaps = ( flags & IMAGEFLAG_NOMIPS ) == 0 && filter != TF_LINEAR && filter != TF_NEAREST;
			// PBR colour requires sRGB filtering. Decode DDS colour through the
			// ordinary image path so its format and mip/alpha semantics agree with
			// TGA/PNG sources; classic precompressed textures keep their path.
			const bool tryDirectDDSLoad = usage != TD_PBR_COLOR && selectedDDSImage && ( explicitDDSImage || preferredDDSPrecompressed );

			imageDownsizePolicy_t directDDSPolicy = precompressedDownsizePolicy;
			if ( entryMipStreamCap > 0 ) {
				directDDSPolicy.maxDimension = ( directDDSPolicy.maxDimension > 0 )
					? Min( directDDSPolicy.maxDimension, entryMipStreamCap )
					: entryMipStreamCap;
			}
			if ( tryDirectDDSLoad && R_LoadPrecompressedDDS( loadSourceName, im, &sourceFileTime, usage, directDDSPolicy, usePrecompressedMipmaps, &consumedReduction ) ) {
				const bimageFile_t &header = im.GetFileHeader();
				opts.width = header.width;
				opts.height = header.height;
				opts.numLevels = header.numLevels;
				opts.colorFormat = (textureColor_t)header.colorFormat;
				opts.format = (textureFormat_t)header.format;
				opts.textureType = (textureType_t)header.textureType;
				sourceFileTimeKnown = true;
				loadedPrecompressedDDS = true;
				consumedSource = ICS_DIRECT_DDS;
				if ( entryMipStreamCap > 0 && consumedReduction.sourceWidth > 0 && consumedReduction.sourceHeight > 0 ) {
					int fullW = consumedReduction.sourceWidth;
					int fullH = consumedReduction.sourceHeight;
					R_ApplyImageDownsizePolicy( precompressedDownsizePolicy, fullW, fullH );
					if ( fullW > opts.width || fullH > opts.height ) {
						mipStreamPending = true;
						mipStreamTargetWidth = fullW;
						mipStreamTargetHeight = fullH;
					}
				}

                // Compare with the target resolved once from the original DDS
                // header. Applying picmip again to the selected mip is incorrect.
                if (consumedReduction.status == IR_INSUFFICIENT_MIPS &&
                    cvarSystem->GetCVarBool("image_showPrecompressedTextures")) {
                    common->Printf("%s: %s has no mip level small enough for the active texture reduction (kept %dx%d, wanted %dx%d)\n",
                        GetName(), loadSourceName, header.width, header.height,
                        consumedReduction.requestedWidth, consumedReduction.requestedHeight);
                }
			} else {
				const char *fallbackLoadSourceName = loadSourceName;
				if ( preferredDDSPrecompressed && usage != TD_PBR_COLOR ) {
					common->Warning( "Couldn't load preferred precompressed DDS replacement %s for %s; falling back to original source", loadSourceName, GetName() );
					fallbackLoadSourceName = GetName();
					selectedSourceName = GetName();
					sourceFileTime = FILE_NOT_FOUND_TIMESTAMP;
				}

				// The settings reload's worker route. A deferral records what the
				// decode will read and stops here; a publication takes the worker's
				// result in place of the decode when it still fits this load.
				imageDecodeRoute_t *const route = imageDecodeRoute != NULL && imageDecodeRoute->image == this ? imageDecodeRoute : NULL;
				bool workerResult = false;
				if ( route != NULL && route->mode == IMAGE_DECODE_DEFER && !preferredDDSPrecompressed && usage != TD_FONT ) {
					std::shared_ptr<imageDecodeJob_t> job = std::make_shared<imageDecodeJob_t>();
					job->imageName = GetName();
					job->sourceName = fallbackLoadSourceName;
					job->generatedName = generatedName;
					job->usage = usage;
					job->filter = filter;
					job->flags = flags;
					job->allowDownSize = allowDownSize;
					job->policy = consumedDownsize;
					job->opts = opts;
					{
						idScopedImageFileTape record( &job->tape, IMAGE_TAPE_RECORD );
						textureUsage_t probeUsage = usage;
						ID_TIME_T probeStamp = FILE_NOT_FOUND_TIMESTAMP;
						R_LoadImageProgramForDeclaredUsage( fallbackLoadSourceName, NULL, NULL, NULL, &probeStamp, probeUsage );
					}
					route->job = job;
					route->deferred = true;
					return;
				}
				if ( route != NULL && route->mode == IMAGE_DECODE_PUBLISH && route->job != NULL && route->job->decoded
						&& route->job->image != NULL && !preferredDDSPrecompressed
						&& route->job->sourceName.Cmp( fallbackLoadSourceName ) == 0
						&& route->job->generatedName.Cmp( generatedName.c_str() ) == 0
						&& route->job->usage == usage && route->job->filter == filter && route->job->flags == flags
						&& route->job->allowDownSize == allowDownSize
						&& R_SameDownsizePolicy( route->job->policy, consumedDownsize )
						&& R_SameDecodeOpts( route->job->opts, opts ) ) {
					imageDecodeJob_t &job = *route->job;
					usage = job.resultUsage;
					sourceFileTime = job.sourceFileTime;
					sourceFileTimeKnown = true;
					consumedReduction = job.reduction;
					exactDecodedReduction = job.exactReduction;
					consumedSource = ICS_DECODED_2D;
					opts.width = job.resultOpts.width;
					opts.height = job.resultOpts.height;
					opts.numLevels = job.resultOpts.numLevels;
					opts.format = job.resultOpts.format;
					opts.colorFormat = job.resultOpts.colorFormat;
					opts.gammaMips = job.resultOpts.gammaMips;
					im.SwapContent( *job.image );
					job.image.reset();
					route->published = true;
					workerResult = true;
				}

				if ( !workerResult ) {
				// load the full specification, and perform any image program calculations
				R_LoadImageProgramForDeclaredUsage( fallbackLoadSourceName, &pic, &width, &height, &sourceFileTime, usage );
				if ( pic == NULL && preferredDDSImage && !preferredDDSPrecompressed ) {
					common->Warning( "Couldn't decode preferred DDS replacement %s for %s; falling back to original source", loadSourceName, GetName() );
					selectedSourceName = GetName();
					sourceFileTime = FILE_NOT_FOUND_TIMESTAMP;
					R_LoadImageProgramForDeclaredUsage( GetName(), &pic, &width, &height, &sourceFileTime, usage );
				}
				if ( pic == NULL && !q4StockImageCandidateResolved ) {
					const char *stockFallbackName = R_FindMissingQ4StockImageFallback( GetName() );
					if ( stockFallbackName != NULL ) {
						sourceFileTime = FILE_NOT_FOUND_TIMESTAMP;
						R_LoadImageProgramForDeclaredUsage( stockFallbackName, &pic, &width, &height, &sourceFileTime, usage );
						if ( pic != NULL ) {
							selectedSourceName = stockFallbackName;
						}
					}
				}
				sourceFileTimeKnown = true;

				if ( pic == NULL ) {
					if ( !R_ShouldSuppressMissingImageWarning( GetName() ) ) {
						idLib::Warning( "Couldn't load image: %s : %s", GetName(), generatedName.c_str() );
					}
					// create a default so it doesn't get continuously reloaded;
					// RGBA8 because the cleared texels below are RGBA8, whatever
					// block format the image would have been stored in
					opts.width = 8;
					opts.height = 8;
					opts.numLevels = 1;
					opts.format = FMT_RGBA8;
					opts.colorFormat = CFM_DEFAULT;
					DeriveOpts();
					AllocImage();

					// clear the data so it's not left uninitialized
					idTempArray<byte> clear( opts.width * opts.height * 4 );
					memset( clear.Ptr(), 0, clear.Size() );
					for ( int level = 0; level < opts.numLevels; level++ ) {
						SubImageUpload( level, 0, 0, 0, opts.width >> level, opts.height >> level, clear.Ptr() );
					}

					defaulted = true;
					generatedCacheContent = false;
					return;
				}

                R_ResolveImageReduction(consumedDownsize, width, height, 0, consumedReduction);
                int expectedWidth = width, expectedHeight = height;
                R_ApplyImageDownsizePolicy(consumedDownsize, expectedWidth, expectedHeight);
				R_DownsizeLoadedImageData( GetName(), usage, allowDownSize, pic, width, height, &consumedDownsize );
				consumedSource = ICS_DECODED_2D;
                exactDecodedReduction = width == expectedWidth && height == expectedHeight;
                consumedReduction.selectedWidth = width; consumedReduction.selectedHeight = height;
                if (!exactDecodedReduction) consumedReduction.status = IR_FAILED;
				opts.width = width;
				opts.height = height;
				opts.numLevels = 0;
				DeriveOpts();
				// Half the memory for an image with no alpha to keep. Decided on
				// the pixels as decoded, so a texture pack's opaque diffuse takes
				// DXT1 (or ETC2 RGB8) and an alpha-tested one keeps its alpha.
				const textureFormat_t opaqueFormat = R_ImageOpaqueSplitFormat( opts.format, opts.colorFormat, usage );
				if ( opaqueFormat != FMT_NONE && R_ImagePixelsOpaque( pic, width, height ) ) {
					opts.format = opaqueFormat;
				}
				if (!im.Load2DFromMemory( opts.width, opts.height, pic, opts.numLevels, opts.format, opts.colorFormat, opts.gammaMips, ( flags & IMAGEFLAG_FILTER_NEUTRAL_ALPHA ) != 0 )) return;
				}

			}
		}
		if ( !loadedPrecompressedDDS && exactDecodedReduction ) {
			binaryFileTime = im.WriteGeneratedFile( sourceFileTime );
		}
	}

	if ( entryMipStreamCap > 0 && !mipStreamPending && im.NumImages() > 1
			&& ( opts.width > entryMipStreamCap || opts.height > entryMipStreamCap ) ) {
		const int fullW = opts.width;
		const int fullH = opts.height;
		if ( im.TrimTopMipsToMaxDimension( entryMipStreamCap ) ) {
			const bimageFile_t &tailHeader = im.GetFileHeader();
			opts.width = tailHeader.width;
			opts.height = tailHeader.height;
			opts.numLevels = tailHeader.numLevels;
			mipStreamPending = true;
			mipStreamTargetWidth = fullW;
			mipStreamTargetHeight = fullH;
		}
	}

	consumedLoad.Content(im,consumedSource);
	{
		idScopedImageLoadPhase uploadPhase( imageLoadPhaseTimings.uploadMsec, imageLoadPhaseTimings.uploadCount );
		idImageUploadErrorScope uploadErrors;
		AllocImage();
		UploadWholeImage( im );
	}
	loadedSourceName = selectedSourceName;
	generatedCacheContent = consumedSource == ICS_GENERATED;
    consumedLoad.Reduction(consumedReduction);
	consumedLoad.Loaded(consumedSource);
}

/*
==============
Bind

Automatically enables 2D mapping or cube mapping if needed
==============
*/
static bool R_IsValidTrackedTextureUnit( int texUnit ) {
	if ( texUnit >= 0 && texUnit < MAX_MULTITEXTURE_UNITS &&
		texUnit < glConfig.maxTextureUnits && texUnit < glConfig.maxTextureImageUnits ) {
		return true;
	}

	common->Warning(
		"idImage::Bind: tracked texture unit %d is outside limits (tracked=%d, textureUnits=%d, imageUnits=%d)",
		texUnit,
		MAX_MULTITEXTURE_UNITS,
		glConfig.maxTextureUnits,
		glConfig.maxTextureImageUnits );
	return false;
}

static bool R_BindTextureToUnit( int texUnit, GLenum target, GLuint texture ) {
	// Core/ARB DSA derives the target from an existing texture object. Binding
	// zero has broader unbind semantics, so retain the target-specific paths for
	// that case.
	if ( texture != 0 && glConfig.backendCaps.hasDSA && glBindTextureUnit != NULL ) {
		glBindTextureUnit( static_cast<GLuint>( texUnit ), texture );
		return true;
	}

	// Experimental loaders can expose entry points absent from this context.
	if ( GLCapabilityProbe_HasEXTDirectStateAccess() && glBindMultiTextureEXT != NULL ) {
		glBindMultiTextureEXT( GL_TEXTURE0_ARB + texUnit, target, texture );
		return true;
	}

	// The compatibility renderer requires ARB multitexture, but keep this
	// guard so an incomplete loader cannot turn an image bind into a null call.
	if ( glActiveTextureARB == NULL ) {
		common->Warning( "idImage::Bind: no texture-unit binding entry point is available" );
		return false;
	}

	glActiveTextureARB( GL_TEXTURE0_ARB + texUnit );
	glBindTexture( target, texture );
	return true;
}

void idImage::Bind() {

	//	RENDERLOG_PRINTF( "idImage::Bind( %s )\n", GetName() );

		// load the image if necessary (FIXME: not SMP safe!)
	if (!IsLoaded()) {
		// load the image on demand here, which isn't our normal game operating mode
		ActuallyLoadImage(true);
	}

	const int texUnit = backEnd.glState.currenttmu;
	if ( !R_IsValidTrackedTextureUnit( texUnit ) ) {
		return;
	}

	tmu_t* tmu = &backEnd.glState.tmu[texUnit];

	// enable or disable apropriate texture modes
	//
	// GL_TEXTURE_2D and GL_TEXTURE_CUBE_MAP are fixed-function texture-target
	// enables: they select which target the fixed-function fragment stage
	// samples, and they do not exist as enables in an ES or core profile,
	// where the shader names its own sampler. glEnable/glDisable with them
	// raises GL_INVALID_ENUM on every texture-type transition -- measured on
	// ES as a persistent error that outlived the frame raising it and
	// corrupted per-draw glGetError checks in the back end.
	//
	// The bookkeeping still runs on every profile; only the two calls that
	// reach the driver are gated.
	if (tmu->textureType != opts.textureType && (backEnd.glState.currenttmu < glConfig.maxTextureUnits)) {
		const bool hasFixedFunctionTextureEnables =
			glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES
			&& glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_CORE;
		if (hasFixedFunctionTextureEnables) {
			if (tmu->textureType == TT_CUBIC) {
				glDisable(GL_TEXTURE_CUBE_MAP_EXT);
			}
			else if (tmu->textureType == TT_2D) {
				glDisable(GL_TEXTURE_2D);
			}

			if (opts.textureType == TT_CUBIC) {
				glEnable(GL_TEXTURE_CUBE_MAP_EXT);
			}
			else if (opts.textureType == TT_2D) {
				glEnable(GL_TEXTURE_2D);
			}
		}
		tmu->textureType = opts.textureType;
	}

	// bind the texture
	if (opts.textureType == TT_2D) {
		if (tmu->current2DMap != texnum) {
			if ( R_BindTextureToUnit( texUnit, GL_TEXTURE_2D, texnum ) ) {
				tmu->current2DMap = texnum;
			}
		}
	}
	else if (opts.textureType == TT_CUBIC) {
		if (tmu->currentCubeMap != texnum) {
			if ( R_BindTextureToUnit( texUnit, GL_TEXTURE_CUBE_MAP_EXT, texnum ) ) {
				tmu->currentCubeMap = texnum;
			}
		}
	}
	// Volumes and arrays, for GLSL samplers only, so no
	// fixed-function enable above ever names their targets
	else if (opts.textureType == TT_3D) {
		if (tmu->current3DMap != texnum) {
			if ( R_BindTextureToUnit( texUnit, GL_TEXTURE_3D, texnum ) ) {
				tmu->current3DMap = texnum;
			}
		}
	}
	else if (opts.textureType == TT_2D_ARRAY) {
		if (tmu->current2DArrayMap != texnum) {
			if ( R_BindTextureToUnit( texUnit, GL_TEXTURE_2D_ARRAY, texnum ) ) {
				tmu->current2DArrayMap = texnum;
			}
		}
	}

}

/*
================
R_BindUntrackedTextureUnit

Binds a texture to a unit past the tracked ones (idImage::BindUntracked), or
with texture 0 unbinds the unit's 2D and cube targets. The active unit is
restored to the tracked one, so GL_SelectTexture's filter stays true.
================
*/
void R_BindUntrackedTextureUnit( int texUnit, unsigned int target, unsigned int texture ) {
	if ( texture != 0 && glConfig.backendCaps.hasDSA && glBindTextureUnit != NULL ) {
		glBindTextureUnit( static_cast<GLuint>( texUnit ), texture );
		return;
	}
	glActiveTextureARB( GL_TEXTURE0_ARB + texUnit );
	if ( texture != 0 ) {
		glBindTexture( target, texture );
	} else {
		glBindTexture( GL_TEXTURE_2D, 0 );
		glBindTexture( GL_TEXTURE_CUBE_MAP_EXT, 0 );
	}
	glActiveTextureARB( GL_TEXTURE0_ARB + Max( 0, backEnd.glState.currenttmu ) );
}

void idImage::BindUntracked( int texUnit ) {
	if ( !IsLoaded() ) {
		ActuallyLoadImage( true );
	}
	// As Bind: 2D, cube, volume and array images are bound.
	if ( opts.textureType == TT_2D ) {
		R_BindUntrackedTextureUnit( texUnit, GL_TEXTURE_2D, texnum );
	} else if ( opts.textureType == TT_CUBIC ) {
		R_BindUntrackedTextureUnit( texUnit, GL_TEXTURE_CUBE_MAP_EXT, texnum );
	} else if ( opts.textureType == TT_3D ) {
		R_BindUntrackedTextureUnit( texUnit, GL_TEXTURE_3D, texnum );
	} else if ( opts.textureType == TT_2D_ARRAY ) {
		R_BindUntrackedTextureUnit( texUnit, GL_TEXTURE_2D_ARRAY, texnum );
	}
}

/*
================
MakePowerOfTwo
================
*/
int MakePowerOfTwo( int num ) {
	if ( num <= 1 ) {
		return 1;
	}
	if ( num >= ( 1 << 30 ) ) {
		return ( 1 << 30 );
	}
	int	pot;
	for ( pot = 1; pot < num; pot <<= 1 ) {
	}
	return pot;
}

static unsigned int R_GetImageDownsizeSignature( const char *name, textureUsage_t usage, bool allowDownSize, const imageDownsizePolicy_t* consumed ) {
	imageDownsizePolicy_t policy;
	if ( consumed ) policy = *consumed;
	else R_GetImageDownsizePolicy( name, usage, allowDownSize, policy );
	if ( !policy.IsActive() ) {
		return 0;
	}

	// The trailing byte is a revision of the reduction itself, not of any cvar.
	// Bump it whenever the pixels a given policy produces change: 0x00 -> 0x01
	// moved reduction from a single bilinear resample onto the same box-filter
	// mip chain the rest of the pipeline uses, so every cached downsized image
	// written before that is stale even though its policy is unchanged.
	unsigned int signature = ( static_cast<unsigned int>( policy.maxDimension ) << 8 ) ^ static_cast<unsigned int>( usage ) ^ 0x6F713402u;
	if ( policy.mipShift > 0 ) {
		signature ^= ( static_cast<unsigned int>( policy.mipShift ) * 0x9E3779B9u );
		signature ^= ( static_cast<unsigned int>( policy.minDimension ) * 0x85EBCA6Bu );
	}

	return signature;
}

/*
================
R_ShrinkLoadedImageData

Reduces decoded pixels to the size the policy asks for. An exact halving chain
goes through the same box filter that builds the mip chain, so image_picmip N
produces byte for byte what mip level N of the unreduced texture would have
been; anything else falls back to a general resample.
================
*/
static bool R_ImageUsageUsesGammaMips( textureUsage_t usage ) {
	// mirrors the gammaMips choices DeriveOpts makes for each usage
	return usage == TD_FONT || usage == TD_LIGHT || usage == TD_PBR_COLOR;
}

static int R_CountExactHalvings( int width, int height, int scaledWidth, int scaledHeight ) {
	int halvings = 0;
	while ( width > scaledWidth || height > scaledHeight ) {
		if ( ( width > 1 && ( width & 1 ) ) || ( height > 1 && ( height & 1 ) ) ) {
			return -1;	// odd extent, not an exact mip step
		}
		width = Max( 1, width >> 1 );
		height = Max( 1, height >> 1 );
		halvings++;
		if ( width < scaledWidth || height < scaledHeight ) {
			return -1;	// overshoots the requested size
		}
	}
	return ( width == scaledWidth && height == scaledHeight ) ? halvings : -1;
}

static byte *R_ShrinkLoadedImageData( const byte *pic, int width, int height, int scaledWidth, int scaledHeight, bool gammaMips, bool srgbMips ) {
    if (!pic || width < 1 || height < 1 || scaledWidth < 1 || scaledHeight < 1 || scaledWidth > width || scaledHeight > height) return NULL;
	const int halvings = R_CountExactHalvings( width, height, scaledWidth, scaledHeight );
	if ( halvings <= 0 ) {
		return R_ResampleTexture( pic, width, height, scaledWidth, scaledHeight );
	}

    byte *shrunk = NULL;
    struct Cleanup { byte*& value; ~Cleanup() { if (value) Mem_Free(value); } } cleanup{shrunk};
    int level = width, levelHeight = height;
    for (int i = 0; i < halvings; ++i) {
        const byte *source = shrunk ? shrunk : pic;
        byte *next = srgbMips ? R_MipMapWithSRGB( source, level, levelHeight )
            : ( gammaMips ? R_MipMapWithGamma( source, level, levelHeight ) : R_MipMap( source, level, levelHeight ) );
        if (!next) return NULL;
        if (shrunk) Mem_Free(shrunk);
        shrunk = next;
        level = Max(1, level >> 1); levelHeight = Max(1, levelHeight >> 1);
    }
    byte *result = shrunk;
    shrunk = NULL;
    return result;
}

static void R_DownsizeLoadedImageData( const char *name, textureUsage_t usage, bool allowDownSize, byte *&pic, int &width, int &height, const imageDownsizePolicy_t* consumed ) {
	if ( pic == NULL || width <= 0 || height <= 0 ) {
		return;
	}

	imageDownsizePolicy_t policy;
	if ( consumed ) policy = *consumed;
	else R_GetImageDownsizePolicy( name, usage, allowDownSize, policy );

	int scaledWidth = width;
	int scaledHeight = height;
	R_ApplyImageDownsizePolicy( policy, scaledWidth, scaledHeight );
	if ( scaledWidth == width && scaledHeight == height ) {
		return;
	}

	byte *resampled = R_ShrinkLoadedImageData( pic, width, height, scaledWidth, scaledHeight, R_ImageUsageUsesGammaMips( usage ), usage == TD_PBR_COLOR );
	if ( resampled == NULL ) {
		return;
	}

	Mem_Free( pic );
	pic = resampled;
	width = scaledWidth;
	height = scaledHeight;
}

static bool R_DownsizeLoadedCubeImageData( const char *name, textureUsage_t usage, bool allowDownSize, byte *pics[6], int &size, const imageDownsizePolicy_t* consumed ) {
    if (!pics || size <= 0) return false;
    // The complete cube is one publication. No face or size changes if any
    // candidate fails, including exceptions during an intermediate mip/face.
    for (int i = 0; i < 6; ++i) {
        if (!pics[i]) return false;
        for (int j = 0; j < i; ++j) if (pics[i] == pics[j]) return false;
    }
    imageDownsizePolicy_t policy;
    if (consumed) policy = *consumed;
    else R_GetImageDownsizePolicy(name, usage, allowDownSize, policy);
    int scaledSize = size, scaledHeight = size;
    R_ApplyImageDownsizePolicy(policy, scaledSize, scaledHeight);
    if (scaledSize == size && scaledHeight == size) return true;
    byte *candidates[6]{};
    struct Cleanup { byte** values; ~Cleanup() { for (int i = 0; i < 6; ++i) if (values[i]) Mem_Free(values[i]); } } cleanup{candidates};
    for (int i = 0; i < 6; ++i) {
        candidates[i] = R_ShrinkLoadedImageData(pics[i], size, size, scaledSize, scaledSize, R_ImageUsageUsesGammaMips(usage), usage == TD_PBR_COLOR);
        if (!candidates[i]) return false;
    }
    for (int i = 0; i < 6; ++i) {
        Mem_Free(pics[i]); pics[i] = candidates[i]; candidates[i] = NULL;
    }
    size = scaledSize;
    return true;
}

/*
====================
R_BindTextureForDirectAccess

Raw glBindTexture for framebuffer copies, uploads, and sampler-state updates.
The bind replaces the active unit's binding BEHIND idImage::Bind()'s
redundant-bind filter, so the per-TMU tracker must be updated alongside or a
later Bind() of the previously tracked texture silently early-outs while
something else is actually bound. A stale tracker entry here is how the SSAO
pass ended up sampling its depth scratch image as the scene texture
(near-dark / far-white frames): a _currentRender material left
tracking[0] == scene, the depth copy raw-bound the depth texture over it,
and the scene Bind() was filtered out.
====================
*/
void R_BindTextureForDirectAccess( unsigned int target, int texnum ) {
	glBindTexture( target, texnum );
	if ( target == GL_TEXTURE_2D ) {
		backEnd.glState.tmu[backEnd.glState.currenttmu].current2DMap = texnum;
	} else if ( target == GL_TEXTURE_CUBE_MAP_EXT ) {
		backEnd.glState.tmu[backEnd.glState.currenttmu].currentCubeMap = texnum;
	} else if ( target == GL_TEXTURE_3D ) {
		backEnd.glState.tmu[backEnd.glState.currenttmu].current3DMap = texnum;
	} else if ( target == GL_TEXTURE_2D_ARRAY ) {
		backEnd.glState.tmu[backEnd.glState.currenttmu].current2DArrayMap = texnum;
	}
	// other targets (e.g. multisample) are not tracked by the legacy filter
	// and do not disturb the tracked 2D / cube bindings
}

// Persistent scratch FBO cache for the CopyFramebuffer/CopyDepthbuffer blit
// paths (FPS-08): avoids per-copy glFramebufferTexture2D attach/detach and
// driver FBO completeness re-validation on every copy (3 to 13 times/frame).
// They are GL context objects: names are invalidated on PurgeImage() and
// deleted before GLimp_Shutdown while the old context is still current so
// surviving names can never alias FBOs of a recreated context after vid_restart.
static const int MAX_COPY_COLOR_FBOS = 16;
static const int MAX_COPY_DEPTH_FBOS = 8;

struct glCopyFboCacheSlot_t {
	GLuint	fbo;
	GLenum	copyTarget;
	GLuint	texnum;
	uint64	lastUsedTick;
};

static glCopyFboCacheSlot_t	r_copyColorFboCache[MAX_COPY_COLOR_FBOS];
static glCopyFboCacheSlot_t	r_copyDepthFboCache[MAX_COPY_DEPTH_FBOS];
static uint64				r_copyFboCacheTick = 0;

static GLuint R_BindCachedCopyFBO( glCopyFboCacheSlot_t *cache, int slotCount,
		bool isDepth, GLenum copyTarget, GLuint texnum, bool storageResized ) {
	const uint64 tick = ++r_copyFboCacheTick;
	int hitSlot = -1;
	int emptySlot = -1;
	int lruSlot = 0;
	for ( int i = 0; i < slotCount; ++i ) {
		if ( cache[i].fbo != 0 && cache[i].texnum == texnum && cache[i].copyTarget == copyTarget ) {
			hitSlot = i;
			break;
		}
		if ( cache[i].fbo == 0 && emptySlot < 0 ) {
			emptySlot = i;
		} else if ( cache[i].texnum == 0 && emptySlot < 0 ) {
			emptySlot = i;
		}
		if ( cache[i].lastUsedTick < cache[lruSlot].lastUsedTick ) {
			lruSlot = i;
		}
	}

	const GLenum attachment = isDepth ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0;
	if ( hitSlot >= 0 ) {
		cache[hitSlot].lastUsedTick = tick;
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, cache[hitSlot].fbo );
		if ( storageResized ) {
			glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, attachment, copyTarget, texnum, 0 );
		}
		return cache[hitSlot].fbo;
	}

	const int chosen = ( emptySlot >= 0 ) ? emptySlot : lruSlot;
	glCopyFboCacheSlot_t &slot = cache[chosen];
	if ( slot.fbo == 0 ) {
		glGenFramebuffers( 1, &slot.fbo );
		if ( isDepth ) {
			// A new FBO reads from GL_COLOR_ATTACHMENT0, which a depth-only
			// FBO never has. Before GL 4.1 (Apple GL 2.1), leaving readBuffer
			// at COLOR_ATTACHMENT0 makes the FBO incomplete; clear it once here.
			glBindFramebuffer( GL_READ_FRAMEBUFFER, slot.fbo );
			glReadBuffer( GL_NONE );
		}
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, slot.fbo );
		glDrawBuffer( isDepth ? GL_NONE : GL_COLOR_ATTACHMENT0 );
	} else {
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, slot.fbo );
	}
	glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, attachment, copyTarget, texnum, 0 );
	slot.copyTarget = copyTarget;
	slot.texnum = texnum;
	slot.lastUsedTick = tick;
	return slot.fbo;
}

#if defined( OPENQ4_RENDERER_GL_MODULE )
static void R_GL_PurgeHDRMSAAResolveProgram( void );
#endif

/*
====================
R_InvalidateFramebufferCopyFBO

Invalidates any cached copy FBO referencing texnum before glDeleteTextures so
a recycled texture name can never hit a stale cached attachment.
====================
*/
void R_InvalidateFramebufferCopyFBO( GLuint texnum ) {
	if ( texnum == 0 ) {
		return;
	}
	for ( int i = 0; i < MAX_COPY_COLOR_FBOS; ++i ) {
		if ( r_copyColorFboCache[i].texnum == texnum ) {
			r_copyColorFboCache[i].texnum = 0;
			r_copyColorFboCache[i].copyTarget = 0;
			r_copyColorFboCache[i].lastUsedTick = 0;
		}
	}
	for ( int i = 0; i < MAX_COPY_DEPTH_FBOS; ++i ) {
		if ( r_copyDepthFboCache[i].texnum == texnum ) {
			r_copyDepthFboCache[i].texnum = 0;
			r_copyDepthFboCache[i].copyTarget = 0;
			r_copyDepthFboCache[i].lastUsedTick = 0;
		}
	}
}

/*
====================
R_PurgeFramebufferCopyFBOs

Called before GLimp_Shutdown (full vid_restart and final shutdown) while the
old context is still current.
====================
*/
void R_PurgeFramebufferCopyFBOs( void ) {
	for ( int i = 0; i < MAX_COPY_COLOR_FBOS; ++i ) {
		if ( r_copyColorFboCache[i].fbo != 0 ) {
			glDeleteFramebuffers( 1, &r_copyColorFboCache[i].fbo );
		}
	}
	memset( r_copyColorFboCache, 0, sizeof( r_copyColorFboCache ) );
	for ( int i = 0; i < MAX_COPY_DEPTH_FBOS; ++i ) {
		if ( r_copyDepthFboCache[i].fbo != 0 ) {
			glDeleteFramebuffers( 1, &r_copyDepthFboCache[i].fbo );
		}
	}
	memset( r_copyDepthFboCache, 0, sizeof( r_copyDepthFboCache ) );
	r_copyFboCacheTick = 0;
#if defined( OPENQ4_RENDERER_GL_MODULE )
	R_GL_PurgeHDRMSAAResolveProgram();
#endif
}

// A cubemap is complete only when all six faces have matching storage. A
// framebuffer/depth copy writes a single sealed face, so resize every face
// first and then use the selected face as the transfer destination.
static void R_AllocateCopyTextureStorage( bool isCube, GLenum copyTarget,
		GLint copyInternalFormat, int width, int height, GLenum copyDataFormat,
		GLenum copyDataType ) {
	if ( !isCube ) {
		glTexImage2D( copyTarget, 0, copyInternalFormat, width, height, 0,
			copyDataFormat, copyDataType, NULL );
		return;
	}
	for ( int face = 0; face < 6; ++face ) {
		glTexImage2D( GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT + face, 0,
			copyInternalFormat, width, height, 0, copyDataFormat, copyDataType,
			NULL );
	}
}

/*
================================================================================

	The state a screen or depth copy puts back

	A copy binds its source and a framebuffer of its own, selects a read
	buffer and turns the scissor test off, and has to leave all of that as
	it found it. It used to ask OpenGL for each value first: four to six
	state queries a copy, and a frame makes three to thirteen copies. A
	query is answered from the driver's own state, so a driver that runs
	its commands on a worker thread has to finish everything it has queued
	before it can answer. Every copy made the main thread wait for the
	driver.

	The values are known without asking. The back end binds a render
	target to both framebuffer bindings and selects its buffers every time
	it makes one current (idRenderTexture::MakeCurrent and BindNull), and
	records it in backEnd.renderTexture, which the copies already trust
	for their source. A framebuffer object draws to and reads from its
	first colour attachment, or none without a colour image; the default
	framebuffer uses R_DefaultColorBuffer(). The scissor test and its box
	are answered from what the renderer set (GLQueryShadow.h).

	Each target is compared with OpenGL the first time a copy sees it and
	every 64th copy after that; r_glCopyTargetState 2 compares at every
	copy. A target that differs is reported once and asked about from then
	on, and the copy that found the difference uses what OpenGL answered.

================================================================================
*/
static idCVar r_glCopyTargetState( "r_glCopyTargetState", "1", CVAR_RENDERER | CVAR_INTEGER,
	"OpenGL: how a screen or depth copy learns the framebuffer state it has to put back: 0 = ask OpenGL before every "
	"copy, as before (a state query makes a driver that queues its commands for a worker thread finish them all "
	"first), 1 = take it from the render target the back end has bound, compared with OpenGL the first time a target "
	"is seen and every 64th copy, 2 = compare at every copy (qualification)", 0, 2,
	idCmdSystem::ArgCompletion_Integer<0,2> );

struct glCopySavedState_t {
	GLint		readFbo;
	GLint		drawFbo;
	GLint		readBuffer;
	GLint		drawBuffer;
	GLboolean	scissorWasEnabled;
	GLint		scissorBox[4];
};

static const int GLCOPY_KNOWN_TARGETS = 16;
static const unsigned int GLCOPY_RECHECK_MASK = 63;

struct glCopyKnownTarget_t {
	const idRenderTexture *	target;		// NULL: the default framebuffer
	GLint					handle;
	GLint					buffer;
	bool					used;
	bool					ask;		// differed from OpenGL once: never trusted again
};

static struct glCopyKnownState_t {
	int					contextGeneration;
	unsigned int		copies;
	int					nextSlot;
	glCopyKnownTarget_t	targets[GLCOPY_KNOWN_TARGETS];
	// since the last report
	uint64				known, asked, compared, differed;
} glCopyKnown = { -1 };

static void R_GLCopy_AskTargetState( glCopySavedState_t &saved, const bool drawSide ) {
	saved.readFbo = saved.drawFbo = 0;
	saved.readBuffer = saved.drawBuffer = GL_BACK;
	glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &saved.readFbo );
	if ( drawSide ) {
		glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &saved.drawFbo );
	}
	glGetIntegerv( GL_READ_BUFFER, &saved.readBuffer );
	if ( drawSide ) {
		glGetIntegerv( GL_DRAW_BUFFER, &saved.drawBuffer );
	}
}

static void R_GLCopy_SaveTargetState( glCopySavedState_t &saved, const bool drawSide ) {
	saved.scissorWasEnabled = GL_FALSE;

	const int mode = r_glCopyTargetState.GetInteger();
	if ( mode == 0 ) {
		glCopyKnown.asked++;
		R_GLCopy_AskTargetState( saved, drawSide );
		return;
	}
	if ( glCopyKnown.contextGeneration != tr.glContextGeneration ) {
		// names and conventions of another context say nothing about this one
		memset( glCopyKnown.targets, 0, sizeof( glCopyKnown.targets ) );
		glCopyKnown.contextGeneration = tr.glContextGeneration;
		glCopyKnown.nextSlot = 0;
	}

	// a caller that reads a source it has not bound names what stays bound
	idRenderTexture *target = backEnd.copyKeepsBoundTarget ? backEnd.copyBoundTarget : backEnd.renderTexture;
	const GLint handle = static_cast<GLint>( target != NULL ? target->GetDeviceHandle() : R_DefaultFramebufferHandle() );
	const GLint buffer = static_cast<GLint>( target != NULL
		? ( target->GetNumColorImages() > 0 ? GL_COLOR_ATTACHMENT0 : GL_NONE )
		: R_DefaultColorBuffer() );
	if ( target != NULL && handle == 0 ) {
		// a render target without a framebuffer object of this context
		glCopyKnown.asked++;
		R_GLCopy_AskTargetState( saved, drawSide );
		return;
	}

	glCopyKnownTarget_t *entry = NULL;
	for ( int i = 0; i < GLCOPY_KNOWN_TARGETS; i++ ) {
		glCopyKnownTarget_t &candidate = glCopyKnown.targets[i];
		if ( candidate.used && candidate.target == target && candidate.handle == handle && candidate.buffer == buffer ) {
			entry = &candidate;
			break;
		}
	}
	bool compare = mode == 2 || ( ++glCopyKnown.copies & GLCOPY_RECHECK_MASK ) == 0;
	if ( entry == NULL ) {
		entry = &glCopyKnown.targets[glCopyKnown.nextSlot];
		glCopyKnown.nextSlot = ( glCopyKnown.nextSlot + 1 ) % GLCOPY_KNOWN_TARGETS;
		entry->target = target;
		entry->handle = handle;
		entry->buffer = buffer;
		entry->used = true;
		entry->ask = false;
		compare = true;
	}
	if ( entry->ask ) {
		glCopyKnown.asked++;
		R_GLCopy_AskTargetState( saved, drawSide );
		return;
	}

	saved.readFbo = saved.drawFbo = handle;
	saved.readBuffer = saved.drawBuffer = buffer;
	if ( !compare ) {
		glCopyKnown.known++;
		return;
	}

	glCopySavedState_t asked;
	R_GLCopy_AskTargetState( asked, true );
	glCopyKnown.compared++;
	if ( asked.readFbo != handle || asked.drawFbo != handle || asked.readBuffer != buffer || asked.drawBuffer != buffer ) {
		glCopyKnown.differed++;
		entry->ask = true;
		common->Warning( "OpenGL copy: the %s is recorded as framebuffer %d with buffer 0x%x, but OpenGL has "
			"read %d / draw %d with buffers 0x%x / 0x%x; copies ask for its state from now on",
			target != NULL ? "bound render target" : "default framebuffer", handle, buffer,
			asked.readFbo, asked.drawFbo, asked.readBuffer, asked.drawBuffer );
		saved.readFbo = asked.readFbo;
		saved.drawFbo = asked.drawFbo;
		saved.readBuffer = asked.readBuffer;
		saved.drawBuffer = asked.drawBuffer;
		return;
	}
	glCopyKnown.known++;
}

static void R_GLCopy_RestoreTargetState( const glCopySavedState_t &saved, const bool drawSide ) {
	glBindFramebuffer( GL_READ_FRAMEBUFFER, saved.readFbo );
	if ( drawSide ) {
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, saved.drawFbo );
	}
	glReadBuffer( saved.readBuffer );
	if ( drawSide ) {
		glDrawBuffer( saved.drawBuffer );
	}
}

// glBlitFramebuffer and the copies obey the scissor test: a copy must not be
// clipped by the scissor of the light that was drawn last
static void R_GLCopy_DisableScissor( glCopySavedState_t &saved ) {
	saved.scissorWasEnabled = glIsEnabled( GL_SCISSOR_TEST );
	if ( saved.scissorWasEnabled ) {
		glGetIntegerv( GL_SCISSOR_BOX, saved.scissorBox );
		glDisable( GL_SCISSOR_TEST );
	}
}

static void R_GLCopy_RestoreScissor( const glCopySavedState_t &saved ) {
	if ( saved.scissorWasEnabled ) {
		glScissor( saved.scissorBox[0], saved.scissorBox[1], saved.scissorBox[2], saved.scissorBox[3] );
		glEnable( GL_SCISSOR_TEST );
	}
}

// r_debugRenderToTexture: how the copies since the last report found their state
void R_GLCopy_PrintTargetStateInfo( void ) {
	common->Printf( "OpenGL copy target state: mode=%d known=%llu asked=%llu compared=%llu differed=%llu\n",
		r_glCopyTargetState.GetInteger(), static_cast<unsigned long long>( glCopyKnown.known ),
		static_cast<unsigned long long>( glCopyKnown.asked ), static_cast<unsigned long long>( glCopyKnown.compared ),
		static_cast<unsigned long long>( glCopyKnown.differed ) );
	glCopyKnown.known = glCopyKnown.asked = glCopyKnown.compared = glCopyKnown.differed = 0;
}

#if defined( OPENQ4_RENDERER_GL_MODULE )
#ifndef GL_TEXTURE_BINDING_2D_MULTISAMPLE
#define GL_TEXTURE_BINDING_2D_MULTISAMPLE 0x9104
#endif

// Reversible Karis tone-mapped MSAA resolve for FP16 HDR scene targets.
// Standard glBlitFramebuffer box-averages raw HDR subsamples before tone
// mapping, so a single bright PBR specular sample (radiance >> 1) blows out a
// partial-coverage silhouette edge to near-white. Pixels with max sample <= 1
// stay bit-identical to linear averaging, and uniform bright HDR surfaces
// invert back to their exact input radiance.
struct glHDRMSAAResolveProgram_t {
	GLhandleARB	program;
	GLhandleARB	vertexShader;
	GLhandleARB	fragmentShader;
	GLint		sourceLoc;
	GLint		offsetLoc;
	GLint		sampleCountLoc;
	int			generation;
	bool		attempted;
	bool		valid;
};

static glHDRMSAAResolveProgram_t g_glHDRMSAAResolve;

static void R_GL_PurgeHDRMSAAResolveProgram( void ) {
	if ( g_glHDRMSAAResolve.program != 0 ) {
		if ( g_glHDRMSAAResolve.vertexShader != 0 ) {
			glDetachObjectARB( g_glHDRMSAAResolve.program, g_glHDRMSAAResolve.vertexShader );
		}
		if ( g_glHDRMSAAResolve.fragmentShader != 0 ) {
			glDetachObjectARB( g_glHDRMSAAResolve.program, g_glHDRMSAAResolve.fragmentShader );
		}
		glDeleteObjectARB( g_glHDRMSAAResolve.program );
	}
	if ( g_glHDRMSAAResolve.vertexShader != 0 ) {
		glDeleteObjectARB( g_glHDRMSAAResolve.vertexShader );
	}
	if ( g_glHDRMSAAResolve.fragmentShader != 0 ) {
		glDeleteObjectARB( g_glHDRMSAAResolve.fragmentShader );
	}
	memset( &g_glHDRMSAAResolve, 0, sizeof( g_glHDRMSAAResolve ) );
}

static bool R_GL_EnsureHDRMSAAResolveProgram( void ) {
	if ( g_glHDRMSAAResolve.attempted && g_glHDRMSAAResolve.generation == static_cast<int>( tr.glContextGeneration ) ) {
		return g_glHDRMSAAResolve.valid;
	}
	if ( g_glHDRMSAAResolve.generation == static_cast<int>( tr.glContextGeneration ) ) {
		R_GL_PurgeHDRMSAAResolveProgram();
	} else {
		memset( &g_glHDRMSAAResolve, 0, sizeof( g_glHDRMSAAResolve ) );
	}
	g_glHDRMSAAResolve.attempted = true;
	g_glHDRMSAAResolve.generation = static_cast<int>( tr.glContextGeneration );

	if ( !glConfig.GLSLProgramAvailable || !glConfig.GLSL130Available
			|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES
			|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE ) {
		return false;
	}
	const bool core150 = glConfig.backendCaps.glVersion >= 3.2f;
	if ( !core150 && !GLCapabilityProbe_HasExtension( "GL_ARB_texture_multisample" ) ) {
		return false;
	}

	const char *vertSrc = core150
		? "#version 150 compatibility\n"
		  "void main() {\n"
		  "	gl_Position = vec4( gl_Vertex.xy, 0.0, 1.0 );\n"
		  "}\n"
		: "#version 130\n"
		  "void main() {\n"
		  "	gl_Position = vec4( gl_Vertex.xy, 0.0, 1.0 );\n"
		  "}\n";
	const char *fragHeader = core150
		? "#version 150 compatibility\n"
		: "#version 130\n#extension GL_ARB_texture_multisample : require\n";
	static const char *fragBody =
		"uniform sampler2DMS uSource;\n"
		"uniform ivec2 uOffset;\n"
		"uniform int uSampleCount;\n"
		"void main() {\n"
		"	ivec2 texSize = textureSize( uSource );\n"
		"	ivec2 coord = clamp( ivec2( gl_FragCoord.xy ) + uOffset, ivec2( 0 ), max( texSize - ivec2( 1 ), ivec2( 0 ) ) );\n"
		"	vec4 sumLinear = vec4( 0.0 );\n"
		"	vec3 sumKaris = vec3( 0.0 );\n"
		"	float maxPeak = 0.0;\n"
		"	int count = max( uSampleCount, 1 );\n"
		"	for ( int i = 0; i < count; ++i ) {\n"
		"		vec4 s = texelFetch( uSource, coord, i );\n"
		"		vec3 c = s.rgb;\n"
		"		if ( any( isnan( c ) ) || any( isinf( c ) ) ) {\n"
		"			c = vec3( 0.0 );\n"
		"		}\n"
		"		c = clamp( c, vec3( 0.0 ), vec3( 65504.0 ) );\n"
		"		float peak = max( max( c.r, c.g ), c.b );\n"
		"		maxPeak = max( maxPeak, peak );\n"
		"		sumLinear += vec4( c, s.a );\n"
		"		sumKaris += c / ( 1.0 + peak );\n"
		"	}\n"
		"	float invCount = 1.0 / float( count );\n"
		"	vec3 linearAvg = sumLinear.rgb * invCount;\n"
		"	float alphaAvg = sumLinear.a * invCount;\n"
		"	float hdrBlend = clamp( ( maxPeak - 1.0 ) * 2.0, 0.0, 1.0 );\n"
		"	if ( hdrBlend <= 0.0 ) {\n"
		"		gl_FragColor = vec4( linearAvg, alphaAvg );\n"
		"		return;\n"
		"	}\n"
		"	vec3 karisCompressed = sumKaris * invCount;\n"
		"	float karisPeak = max( max( karisCompressed.r, karisCompressed.g ), karisCompressed.b );\n"
		"	vec3 karisAvg = karisCompressed / max( 1.0 - karisPeak, 1.0 / 65504.0 );\n"
		"	gl_FragColor = vec4( mix( linearAvg, karisAvg, hdrBlend ), alphaAvg );\n"
		"}\n";

	GLhandleARB vs = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	GLhandleARB fs = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	glShaderSourceARB( vs, 1, &vertSrc, NULL );
	glCompileShaderARB( vs );
	GLint vsOk = GL_FALSE;
	glGetObjectParameterivARB( vs, GL_OBJECT_COMPILE_STATUS_ARB, &vsOk );

	const GLcharARB *fragParts[2] = { fragHeader, fragBody };
	glShaderSourceARB( fs, 2, fragParts, NULL );
	glCompileShaderARB( fs );
	GLint fsOk = GL_FALSE;
	glGetObjectParameterivARB( fs, GL_OBJECT_COMPILE_STATUS_ARB, &fsOk );

	if ( vsOk == GL_FALSE || fsOk == GL_FALSE ) {
		if ( vs != 0 ) glDeleteObjectARB( vs );
		if ( fs != 0 ) glDeleteObjectARB( fs );
		return false;
	}

	GLhandleARB prog = glCreateProgramObjectARB();
	glAttachObjectARB( prog, vs );
	glAttachObjectARB( prog, fs );
	glLinkProgramARB( prog );
	GLint linkOk = GL_FALSE;
	glGetObjectParameterivARB( prog, GL_OBJECT_LINK_STATUS_ARB, &linkOk );
	if ( linkOk == GL_FALSE ) {
		glDetachObjectARB( prog, vs );
		glDetachObjectARB( prog, fs );
		glDeleteObjectARB( prog );
		glDeleteObjectARB( vs );
		glDeleteObjectARB( fs );
		return false;
	}

	g_glHDRMSAAResolve.program = prog;
	g_glHDRMSAAResolve.vertexShader = vs;
	g_glHDRMSAAResolve.fragmentShader = fs;
	g_glHDRMSAAResolve.sourceLoc = glGetUniformLocationARB( prog, "uSource" );
	g_glHDRMSAAResolve.offsetLoc = glGetUniformLocationARB( prog, "uOffset" );
	g_glHDRMSAAResolve.sampleCountLoc = glGetUniformLocationARB( prog, "uSampleCount" );
	g_glHDRMSAAResolve.valid = true;
	return true;
}

bool R_GL_ResolveHDRMSAATexture( GLuint srcTexture, int srcSamples, int srcX, int srcY, int width, int height ) {
	if ( srcTexture == 0 || srcSamples <= 1 || width <= 0 || height <= 0 ) {
		return false;
	}
	if ( !R_GL_EnsureHDRMSAAResolveProgram() ) {
		return false;
	}

	// Save fixed-function state server-side via glPushAttrib (tracked by
	// GLQueryShadow) rather than issuing synchronous glGet*/glIsEnabled
	// roundtrips that stall threaded OpenGL drivers on every HDR resolve.
	glPushAttrib( GL_VIEWPORT_BIT | GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_POLYGON_BIT );
	const int savedTmu = backEnd.glState.currenttmu;
	glActiveTextureARB( GL_TEXTURE0_ARB );

	glViewport( 0, 0, width, height );
	glDisable( GL_DEPTH_TEST );
	glDepthMask( GL_FALSE );
	glDisable( GL_CULL_FACE );
	glDisable( GL_BLEND );
	glDisable( GL_STENCIL_TEST );
	glDisable( GL_ALPHA_TEST );
	glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	if ( glConfig.backendCaps.hasFramebufferSRGB ) {
		glDisable( GL_FRAMEBUFFER_SRGB );
	}
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	glDisable( GL_VERTEX_PROGRAM_ARB );
	glDisable( GL_FRAGMENT_PROGRAM_ARB );

	glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, srcTexture );
	glUseProgramObjectARB( g_glHDRMSAAResolve.program );
	if ( g_glHDRMSAAResolve.sourceLoc >= 0 ) {
		glUniform1iARB( g_glHDRMSAAResolve.sourceLoc, 0 );
	}
	if ( g_glHDRMSAAResolve.offsetLoc >= 0 ) {
		glUniform2iARB( g_glHDRMSAAResolve.offsetLoc, srcX, srcY );
	}
	if ( g_glHDRMSAAResolve.sampleCountLoc >= 0 ) {
		glUniform1iARB( g_glHDRMSAAResolve.sampleCountLoc, srcSamples );
	}

	glBegin( GL_QUADS );
	glVertex2f( -1.0f, -1.0f );
	glVertex2f(  1.0f, -1.0f );
	glVertex2f(  1.0f,  1.0f );
	glVertex2f( -1.0f,  1.0f );
	glEnd();

	glUseProgramObjectARB( 0 );
	glBindTexture( GL_TEXTURE_2D_MULTISAMPLE, 0 );
	glActiveTextureARB( GL_TEXTURE0_ARB + ( savedTmu >= 0 ? savedTmu : 0 ) );
	glPopAttrib();
	return true;
}
#endif

/*
====================
CopyFramebuffer
====================
*/
bool idImage::CopyFramebuffer( int x, int y, int imageWidth, int imageHeight,
		int cubeFace ) {
	const bool isCube = opts.textureType == TT_CUBIC;
	if ( imageWidth <= 0 || imageHeight <= 0
			|| ( isCube && ( cubeFace < 0 || cubeFace >= 6 ) )
			|| ( !isCube && cubeFace != 0 ) ) {
		return false;
	}
	const GLenum textureTarget = isCube ? GL_TEXTURE_CUBE_MAP_EXT : GL_TEXTURE_2D;
	const GLenum copyTarget = isCube
		? GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT + cubeFace : GL_TEXTURE_2D;

	// A file texture (a stock remote-camera screen) is immutable, often
	// block-compressed storage: a blit into it leaves the framebuffer
	// incomplete. Give it a fresh single-level RGBA8 texture of this size.
	if ( NeedsColorCopyRespecification( imageWidth, imageHeight ) ) {
		RespecifyColorCopyTarget( imageWidth, imageHeight );
		if ( !IsLoaded() || opts.width != imageWidth || opts.height != imageHeight ) {
			return false;
		}
	}

	const bool readingFromRenderTexture = ( backEnd.renderTexture != NULL ) && ( backEnd.renderTexture->GetNumColorImages() > 0 );
	// A window view's multisampled stand-in (draw_common.cpp) is read like a
	// multisampled render texture: glCopyTexSubImage2D cannot read it, a blit
	// resolves it.
	const bool readingFromMultisampledStandIn = !readingFromRenderTexture
		&& R_DefaultFramebufferHandle() != 0 && R_DefaultFramebufferSamples() > 1;
	const GLenum readAttachment = GL_COLOR_ATTACHMENT0;
	bool needsStorageResize = ( opts.width != imageWidth ) || ( opts.height != imageHeight );

	// ES 3.0 will not copy the fixed-point default framebuffer into a
	// floating-point texture. _currentRender is FMT_RGBA16F (Image_intrinsic.cpp),
	// so on ES the whole non-blit capture path failed silently: glCopyTexImage2D
	// raised GL_INVALID_OPERATION, the destination kept its 16x16 intrinsic
	// storage, and because opts.width/height were updated anyway every later
	// call took the glCopyTexSubImage2D branch and raised GL_INVALID_VALUE for a
	// region larger than the level. Respecify as RGBA8 instead: the source is an
	// 8-bit back buffer, so the float storage was buying nothing here. Desktop GL
	// accepts the mismatched copy and keeps its 16F target.
	if ( !readingFromRenderTexture && glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES ) {
		const bool destIsFixedPoint =
			internalFormat == GL_RGBA8 || internalFormat == GL_RGB8
			|| internalFormat == GL_RGBA || internalFormat == GL_RGB
			|| internalFormat == GL_SRGB8_ALPHA8 || internalFormat == GL_SRGB8
			|| internalFormat == GL_RGB565 || internalFormat == GL_RGB5_A1
			|| internalFormat == GL_RGBA4;
		if ( !destIsFixedPoint ) {
			if ( !R_ImagePolicyContentMutation() ) return false;
			opts.format = FMT_RGBA8;
			internalFormat = GL_RGBA8;
			dataFormat = GL_RGBA;
			dataType = GL_UNSIGNED_BYTE;
			needsStorageResize = true;
		}
	}

	if ( ( opts.width != imageWidth || opts.height != imageHeight || IsFileBacked() ) && !R_ImagePolicyContentMutation() ) return false;
	R_BindTextureForDirectAccess( textureTarget, texnum );
	opts.width = imageWidth;
	opts.height = imageHeight;

	if ( ( readingFromRenderTexture || readingFromMultisampledStandIn )
			&& ( GLEW_EXT_framebuffer_blit || GLEW_ARB_framebuffer_object || GLEW_VERSION_3_0 ) ) {
		glCopySavedState_t saved;
		R_GLCopy_SaveTargetState( saved, true );

		if ( needsStorageResize ) {
			R_AllocateCopyTextureStorage( isCube, copyTarget,
				internalFormat != 0 ? internalFormat : GL_RGBA8, imageWidth,
				imageHeight, dataFormat != 0 ? dataFormat : GL_RGBA,
				dataType != 0 ? dataType : GL_UNSIGNED_BYTE );
			glTexParameterf( textureTarget, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
			glTexParameterf( textureTarget, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		}

		R_BindCachedCopyFBO( r_copyColorFboCache, MAX_COPY_COLOR_FBOS,
			false, copyTarget, texnum, needsStorageResize );

		glBindFramebuffer( GL_READ_FRAMEBUFFER, readingFromRenderTexture
			? backEnd.renderTexture->GetDeviceHandle() : R_DefaultFramebufferHandle() );
		glReadBuffer( readAttachment );

		// glBlitFramebuffer obeys scissor state; ensure the copy is not clipped by a prior light scissor.
		R_GLCopy_DisableScissor( saved );

		bool resolvedHDR = false;
#if defined( OPENQ4_RENDERER_GL_MODULE )
		if ( readingFromRenderTexture && !isCube ) {
			idImage *srcColor = backEnd.renderTexture->GetColorImage( 0 );
			if ( srcColor != NULL && srcColor->GetOpts().numMSAASamples > 1
					&& srcColor->GetOpts().format == FMT_RGBA16F ) {
				resolvedHDR = R_GL_ResolveHDRMSAATexture(
					srcColor->GetDeviceHandle(),
					srcColor->GetOpts().numMSAASamples,
					x, y, imageWidth, imageHeight );
			}
		}
#endif
		if ( !resolvedHDR ) {
			glBlitFramebuffer( x, y, x + imageWidth, y + imageHeight, 0, 0, imageWidth, imageHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST );
		}
		{
			// FPS-05: a blit out of a multisampled target is a resolve.
			extern void R_CountMSAAResolve( bool depth );
			const int sourceSamples = readingFromRenderTexture
				? backEnd.renderTexture->GetColorImage( 0 )->GetOpts().numMSAASamples
				: readingFromMultisampledStandIn ? 2 : 0;
			if ( sourceSamples > 1 ) {
				R_CountMSAAResolve( false );
			}
		}
		R_GLCopy_RestoreScissor( saved );

		R_GLCopy_RestoreTargetState( saved, true );
	} else {
		glCopySavedState_t saved;
		R_GLCopy_SaveTargetState( saved, false );

		if ( readingFromRenderTexture ) {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, backEnd.renderTexture->GetDeviceHandle() );
			glReadBuffer( readAttachment );
		} else {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, R_DefaultFramebufferHandle() );
			glReadBuffer( R_DefaultColorBuffer() );
		}

		R_GLCopy_DisableScissor( saved );

		// ES 3.0 constrains glCopyTexImage2D's internalformat more tightly than
		// desktop does. Allocating the level with glTexImage2D and then copying
		// into it needs only that the level exist and be format-compatible with
		// the read buffer, which is always true here.
		const bool useCopyTexImage = needsStorageResize && !isCube
			&& glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES;
		if ( useCopyTexImage ) {
			glCopyTexImage2D( copyTarget, 0, internalFormat != 0 ? internalFormat : GL_RGBA8, x, y, imageWidth, imageHeight, 0 );
		} else {
			if ( needsStorageResize ) {
				R_AllocateCopyTextureStorage( isCube, copyTarget,
					internalFormat != 0 ? internalFormat : GL_RGBA8, imageWidth,
					imageHeight, dataFormat != 0 ? dataFormat : GL_RGBA,
					dataType != 0 ? dataType : GL_UNSIGNED_BYTE );
			}
			glCopyTexSubImage2D( copyTarget, 0, 0, 0, x, y, imageWidth, imageHeight );
		}

		R_GLCopy_RestoreScissor( saved );

		R_GLCopy_RestoreTargetState( saved, false );

		if ( needsStorageResize ) {
			glTexParameterf( textureTarget, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
			glTexParameterf( textureTarget, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		}
	}

	backEnd.c_copyFrameBuffer++;
	return true;
}

/*
====================
CopyDepthbuffer
====================
*/
bool idImage::CopyDepthbuffer( int x, int y, int imageWidth, int imageHeight,
		int cubeFace ) {
	const bool isCube = opts.textureType == TT_CUBIC;
	if ( imageWidth <= 0 || imageHeight <= 0
			|| ( isCube && ( cubeFace < 0 || cubeFace >= 6 ) )
			|| ( !isCube && cubeFace != 0 ) ) {
		return false;
	}
	const GLenum textureTarget = isCube ? GL_TEXTURE_CUBE_MAP_EXT : GL_TEXTURE_2D;
	const GLenum copyTarget = isCube
		? GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT + cubeFace : GL_TEXTURE_2D;

	// The destination must hold depth-renderable storage: it gets attached to
	// GL_DEPTH_ATTACHMENT for the blit path and receives GL_DEPTH_COMPONENT
	// copies otherwise. Images that were ever allocated with a color format
	// (e.g. the legacy RGBA placeholder path) would make those operations fail
	// silently every frame, so respecify them as real depth here.
	const bool hasDepthStorage =
		internalFormat == GL_DEPTH_COMPONENT
		|| internalFormat == GL_DEPTH_COMPONENT16
		|| internalFormat == GL_DEPTH_COMPONENT24
		|| internalFormat == GL_DEPTH_COMPONENT32
		|| internalFormat == GL_DEPTH_COMPONENT32F
		|| internalFormat == GL_DEPTH24_STENCIL8
		|| internalFormat == GL_DEPTH32F_STENCIL8;
	if ( ( !hasDepthStorage || opts.width != imageWidth || opts.height != imageHeight || IsFileBacked() ) && !R_ImagePolicyContentMutation() ) return false;
	const int prevInternalFormat = internalFormat;
	const int prevDataFormat = dataFormat;
	const int prevDataType = dataType;
	const auto prevFormat = opts.format;
	const int prevWidth = opts.width;
	const int prevHeight = opts.height;
#ifdef GL_UNSIGNED_INT
	const int depthDataType = ( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES ) ? GL_UNSIGNED_INT : GL_FLOAT;
#else
	const int depthDataType = GL_FLOAT;
#endif
	R_BindTextureForDirectAccess( textureTarget, texnum );
	if ( !hasDepthStorage ) {
		internalFormat = GL_DEPTH_COMPONENT24;
		dataFormat = GL_DEPTH_COMPONENT;
		dataType = depthDataType;
		opts.format = FMT_DEPTH;
	}

	const bool needsStorageResize = !hasDepthStorage || ( opts.width != imageWidth ) || ( opts.height != imageHeight );
	opts.width = imageWidth;
	opts.height = imageHeight;

	const auto restoreDepthMetadata = [&]() {
		internalFormat = prevInternalFormat;
		dataFormat = prevDataFormat;
		dataType = prevDataType;
		opts.format = prevFormat;
		opts.width = prevWidth;
		opts.height = prevHeight;
	};

	const bool readingFromRenderTexture = ( backEnd.renderTexture != NULL ) && ( backEnd.renderTexture->GetDepthImage() != NULL );
	// A strict context may intentionally differ from archived r_multiSamples.
	// Unknown actual samples cannot safely select a default-depth copy path.
	const int defaultSamples = readingFromRenderTexture ? 0 : R_DefaultFramebufferSamples();
	if ( defaultSamples < 0 ) {
		restoreDepthMetadata();
		return false;
	}
	const bool sourceDepthIsMSAA =
		readingFromRenderTexture
		? ( backEnd.renderTexture->GetDepthImage()->GetOpts().numMSAASamples > 1 )
		: ( defaultSamples > 1 );
	const bool canBlitDepth = ( GLEW_EXT_framebuffer_blit || GLEW_ARB_framebuffer_object || GLEW_VERSION_3_0 );

	// Prefer depth blits when sampling depth for SSAO, especially for MSAA sources.
	// glReadPixels from multisampled depth buffers is invalid on many drivers.
	if ( canBlitDepth && ( readingFromRenderTexture || sourceDepthIsMSAA ) ) {
		glCopySavedState_t saved;
		R_GLCopy_SaveTargetState( saved, true );

		if ( needsStorageResize ) {
			R_AllocateCopyTextureStorage( isCube, copyTarget,
				internalFormat != 0 ? internalFormat : GL_DEPTH_COMPONENT24,
				imageWidth, imageHeight,
				dataFormat != 0 ? dataFormat : GL_DEPTH_COMPONENT,
				dataType != 0 ? dataType : depthDataType );
			glTexParameterf( textureTarget, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			glTexParameterf( textureTarget, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		}

		// Bind/init the cached depth FBO BEFORE setting GL_READ_FRAMEBUFFER to the
		// source, since first-time depth-FBO creation clears its own read buffer.
		R_BindCachedCopyFBO( r_copyDepthFboCache, MAX_COPY_DEPTH_FBOS,
			true, copyTarget, texnum, needsStorageResize );

		if ( readingFromRenderTexture ) {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, backEnd.renderTexture->GetDeviceHandle() );
		} else {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, R_DefaultFramebufferHandle() );
			glReadBuffer( R_DefaultColorBuffer() );
		}

		R_GLCopy_DisableScissor( saved );

		glBlitFramebuffer( x, y, x + imageWidth, y + imageHeight, 0, 0, imageWidth, imageHeight, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
		if ( sourceDepthIsMSAA ) {
			extern void R_CountMSAAResolve( bool depth );
			R_CountMSAAResolve( true );	// FPS-05
		}

		R_GLCopy_RestoreScissor( saved );

		R_GLCopy_RestoreTargetState( saved, true );
		backEnd.c_copyDepthBuffer++;
		return true;
	}

	if ( sourceDepthIsMSAA ) {
		static bool msaaDepthFallbackWarned = false;
		if ( !msaaDepthFallbackWarned ) {
			common->Warning( "CopyDepthbuffer: missing framebuffer blit support for MSAA depth resolve; using readback fallback" );
			msaaDepthFallbackWarned = true;
		}

		const int64 pixelCount64 = static_cast<int64>( imageWidth ) * static_cast<int64>( imageHeight );
		if ( imageWidth <= 0 || imageHeight <= 0 || pixelCount64 <= 0 || pixelCount64 > idMath::INT_MAX ) {
			restoreDepthMetadata();
			return false;
		}
		const int pixelCount = static_cast<int>( pixelCount64 );

		glCopySavedState_t saved;
		R_GLCopy_SaveTargetState( saved, true );

		if ( readingFromRenderTexture ) {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, backEnd.renderTexture->GetDeviceHandle() );
		} else {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, R_DefaultFramebufferHandle() );
			glReadBuffer( R_DefaultColorBuffer() );
		}

		R_GLCopy_DisableScissor( saved );

		static idList<float> resolvedDepthBuffer;
		resolvedDepthBuffer.SetNum( pixelCount, false );
		glReadPixels( x, y, imageWidth, imageHeight, GL_DEPTH_COMPONENT, GL_FLOAT, resolvedDepthBuffer.Ptr() );

		R_GLCopy_RestoreScissor( saved );

		// The readback buffer always holds GL_FLOAT depth values regardless of
		// the texture's preferred upload type.
		if ( needsStorageResize && !isCube ) {
			glTexImage2D( copyTarget, 0, internalFormat != 0 ? internalFormat : GL_DEPTH_COMPONENT24, imageWidth, imageHeight, 0,
				GL_DEPTH_COMPONENT, GL_FLOAT, resolvedDepthBuffer.Ptr() );
		} else {
			if ( needsStorageResize ) {
				R_AllocateCopyTextureStorage( true, copyTarget,
					internalFormat != 0 ? internalFormat : GL_DEPTH_COMPONENT24,
					imageWidth, imageHeight, GL_DEPTH_COMPONENT, GL_FLOAT );
			}
			glTexSubImage2D( copyTarget, 0, 0, 0, imageWidth, imageHeight,
				GL_DEPTH_COMPONENT, GL_FLOAT, resolvedDepthBuffer.Ptr() );
		}
		if ( needsStorageResize ) {
			glTexParameterf( textureTarget, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			glTexParameterf( textureTarget, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			glTexParameterf( textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		}

		R_GLCopy_RestoreTargetState( saved, true );
	} else {
		glCopySavedState_t saved;
		R_GLCopy_SaveTargetState( saved, false );

		if ( readingFromRenderTexture ) {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, backEnd.renderTexture->GetDeviceHandle() );
		} else {
			glBindFramebuffer( GL_READ_FRAMEBUFFER, R_DefaultFramebufferHandle() );
		}

		R_GLCopy_DisableScissor( saved );

		if ( needsStorageResize && !isCube ) {
			glCopyTexImage2D( copyTarget, 0, internalFormat != 0 ? internalFormat : GL_DEPTH_COMPONENT, x, y, imageWidth, imageHeight, 0 );
		} else {
			if ( needsStorageResize ) {
				R_AllocateCopyTextureStorage( true, copyTarget,
					internalFormat != 0 ? internalFormat : GL_DEPTH_COMPONENT,
					imageWidth, imageHeight,
					dataFormat != 0 ? dataFormat : GL_DEPTH_COMPONENT,
					dataType != 0 ? dataType : depthDataType );
			}
			glCopyTexSubImage2D( copyTarget, 0, 0, 0, x, y, imageWidth, imageHeight );
		}

		R_GLCopy_RestoreScissor( saved );

		R_GLCopy_RestoreTargetState( saved, false );
	}

	backEnd.c_copyDepthBuffer++;
	return true;
}

/*
=============
RB_UploadScratchImage

if rows = cols * 6, assume it is a cube map animation
=============
*/
void idImage::UploadScratch( const byte * data, int cols, int rows ) {
	if ( data == NULL || cols <= 0 || rows <= 0 ) {
		return;
	}

	// if rows = cols * 6, assume it is a cube map animation
	if ( rows == cols * 6 ) {
		rows /= 6;
		const size_t faceBytes = static_cast<size_t>( cols ) * static_cast<size_t>( rows ) * 4;
		const byte * pic[6];
		for ( int i = 0; i < 6; i++ ) {
			pic[i] = data + faceBytes * static_cast<size_t>( i );
		}

		if ( opts.textureType != TT_CUBIC || usage != TD_LOOKUP_TABLE_RGBA ) {
			GenerateCubeImage( pic, cols, TF_LINEAR, TD_LOOKUP_TABLE_RGBA );
			return;
		}
		if ( opts.width != cols || opts.height != rows ) {
			if ( !R_ImagePolicyContentMutation() ) return;
			opts.width = cols;
			opts.height = rows;
			AllocImage();
		}
		SetSamplerState( TF_LINEAR, TR_CLAMP );
		for ( int i = 0; i < 6; i++ ) {
			SubImageUpload( 0, 0, 0, i, opts.width, opts.height, pic[i] );
		}

	} else {
		if ( opts.textureType != TT_2D || usage != TD_LOOKUP_TABLE_RGBA ) {
			GenerateImage( data, cols, rows, TF_LINEAR, TR_REPEAT, TD_LOOKUP_TABLE_RGBA );
			return;
		}
		if ( opts.width != cols || opts.height != rows ) {
			if ( !R_ImagePolicyContentMutation() ) return;
			opts.width = cols;
			opts.height = rows;
			AllocImage();
		}
		SetSamplerState( TF_LINEAR, TR_REPEAT );
		SubImageUpload( 0, 0, 0, 0, opts.width, opts.height, data );
	}
}

/*
==================
StorageSize
==================
*/
int64 idImage::StorageSize() const {

	if ( !IsLoaded() ) {
		return 0;
	}
	// Sum the levels actually allocated. The old 4/3 estimate assumed a chain to
	// 1x1, ignored that a compressed 2x2 or 1x1 level still takes a whole block,
	// and multiplied by the bit count in an int, which went negative for one
	// 8K RGBA8 texture.
	const int bytesPerBlock = BytesPerBlockForFormat( opts.format );
	const int64 bitsPerTexel = BitsForFormat( opts.format );
	const int levels = Max( 1, opts.numLevels );
	int64 baseSize = 0;
	int levelWidth = Max( 1, opts.width );
	int levelHeight = Max( 1, opts.height );
	for ( int level = 0; level < levels; level++ ) {
		int64 sliceSize;
		if ( bytesPerBlock > 0 ) {
			sliceSize = ( ( (int64)levelWidth + 3 ) >> 2 ) * ( ( (int64)levelHeight + 3 ) >> 2 ) * bytesPerBlock;
		} else {
			sliceSize = ( (int64)levelWidth * levelHeight * bitsPerTexel + 7 ) / 8;
		}
		if ( opts.textureType == TT_3D ) {
			sliceSize *= Max( 1, opts.depth >> level );
		} else if ( opts.textureType == TT_2D_ARRAY ) {
			sliceSize *= Max( 1, opts.depth );
		}
		baseSize += sliceSize;
		levelWidth = Max( 1, levelWidth >> 1 );
		levelHeight = Max( 1, levelHeight >> 1 );
	}
	// A cube map allocates all six faces under one idImage. Counting one face
	// made listImages report a sixth of what reflection probes and the lightgrid
	// actually cost, which is the difference between the total agreeing with the
	// driver's own accounting and being quietly low.
	if ( opts.textureType == TT_CUBIC ) {
		baseSize *= 6;
	}
	// A multisampled target stores every sample and has no mip chain.
	if ( opts.numMSAASamples > 1 ) {
		baseSize *= opts.numMSAASamples;
	}
	return baseSize;
}

/*
==================
Print
==================
*/
void idImage::Print() const {
	if ( generatorFunction ) {
		common->Printf( "F" );
	} else {
		common->Printf( " " );
	}

	switch ( opts.textureType ) {
		case TT_2D:
			common->Printf( " " );
			break;
		case TT_CUBIC:
			common->Printf( "C" );
			break;
		case TT_3D:
			common->Printf( "V" );
			break;
		case TT_2D_ARRAY:
			common->Printf( "A" );
			break;
		default:
			common->Printf( "<BAD TYPE:%i>", opts.textureType );
			break;
	}

	common->Printf( "%4i %4i ",	opts.width, opts.height );

	switch ( opts.format ) {
#define NAME_FORMAT( x ) case FMT_##x: common->Printf( "%-6s ", #x ); break;
		NAME_FORMAT( NONE );
		NAME_FORMAT( RGBA8 );
		NAME_FORMAT( XRGB8 );
		NAME_FORMAT( RGB565 );
		NAME_FORMAT( L8A8 );
		NAME_FORMAT( ALPHA );
		NAME_FORMAT( LUM8 );
		NAME_FORMAT( INT8 );
		NAME_FORMAT( DXT1 );
		NAME_FORMAT( DXT5 );
		NAME_FORMAT( BC7 );
		NAME_FORMAT( BC6H_UF16 );
		NAME_FORMAT( BC6H_SF16 );
		NAME_FORMAT( ETC2_RGB8 );
		NAME_FORMAT( ETC2_RGBA8 );
		NAME_FORMAT( EAC_RG11 );
		NAME_FORMAT( DEPTH );
		NAME_FORMAT( DEPTH_STENCIL );
		NAME_FORMAT( X16 );
		NAME_FORMAT( Y16_X16 );
		NAME_FORMAT( RGBA16F );
		NAME_FORMAT( SRGBA8 );
		default:
			common->Printf( "<%3i>", opts.format );
			break;
	}

	switch( filter ) {
		case TF_DEFAULT:
			common->Printf( "mip  " );
			break;
		case TF_LINEAR:
			common->Printf( "linr " );
			break;
		case TF_NEAREST:
			common->Printf( "nrst " );
			break;
		default:
			common->Printf( "<BAD FILTER:%i>", filter );
			break;
	}

	switch ( repeat ) {
		case TR_REPEAT:
			common->Printf( "rept " );
			break;
		case TR_MIRRORED_REPEAT:
			common->Printf( "mrrr " );
			break;
		case TR_CLAMP_TO_ZERO:
			common->Printf( "zero " );
			break;
		case TR_CLAMP_TO_ZERO_ALPHA:
			common->Printf( "azro " );
			break;
		case TR_CLAMP:
			common->Printf( "clmp " );
			break;
		default:
			common->Printf( "<BAD REPEAT:%i>", repeat );
			break;
	}

	common->Printf( "%5i %6lldk ", GetUseCount(), (long long)( StorageSize() / 1024 ) );

	common->Printf( " %s\n", GetName() );
}

/*
===============
idImage::Reload
===============
*/
void idImage::Reload( bool force ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	if ( !R_ImagePolicyContentMutation() ) return;
	if ( scratchImage ) {
		common->DPrintf( "reallocating scratch %s.\n", GetName() );
		DeriveOpts();
		AllocImage();
		return;
	}

	// always regenerate functional images
	if ( generatorFunction ) {
		common->DPrintf( "regenerating %s.\n", GetName() );
		generatorFunction( this );
		return;
	}

	// persistent images are runtime render targets, not file-backed
	if ( opts.isPersistant ) {
		common->DPrintf( "reallocating persistent %s.\n", GetName() );
		DeriveOpts();
		AllocImage();
		return;
	}

	// check file times
	if ( !force ) {
		ID_TIME_T current = FILE_NOT_FOUND_TIMESTAMP;
		idStr currentSourceName = imgName;
		if ( cubeFiles != CF_2D ) {
			R_LoadCubeImages( imgName, cubeFiles, NULL, NULL, &current );
		} else {
			idStr sourceExtension;
			idStr sourceName = imgName;
			sourceName.ExtractFileExtension( sourceExtension );
			idStr preferredDDSName;
			ID_TIME_T preferredDDSFileTime = FILE_NOT_FOUND_TIMESTAMP;
			if ( idStr::Icmp( sourceExtension.c_str(), "dds" ) != 0 &&
				 R_ResolvePreferredDDSImageSource( imgName, preferredDDSName, &preferredDDSFileTime, true, NULL ) ) {
				ID_TIME_T originalSourceTime = FILE_NOT_FOUND_TIMESTAMP;
				if ( !fileSystem->InProductionMode() ) {
					R_LoadImageProgram( imgName, NULL, NULL, NULL, &originalSourceTime );
				}
				if ( R_IsPreferredDDSStale( preferredDDSName, preferredDDSFileTime, originalSourceTime ) ) {
					current = originalSourceTime;
				} else {
					current = preferredDDSFileTime;
					currentSourceName = preferredDDSName;
				}
			} else {
				// get the current values
				bool stockFallbackSelected = false;
				if ( !R_SelectMissingQ4StockImageSource( imgName, currentSourceName,
						current, stockFallbackSelected ) ) {
					R_LoadImageProgram( imgName, NULL, NULL, NULL, &current );
				}
			}
		}
		const bool sourceSelectionChanged = loadedSourceName.Length() == 0 || loadedSourceName.Icmp( currentSourceName ) != 0;
		if ( !sourceSelectionChanged && R_ImageSourceStampCurrent( current, sourceFileTime ) ) {
			return;
		}
	}

	common->DPrintf( "reloading %s.\n", GetName() );

	// An image only the cross-level LRU pool holds stays in the pool, so the
	// pool's budget still counts it and can evict it.
	const bool retainedOnly = retainedInLru && !levelLoadReferenced && !referencedOutsideLevelLoad;

	PurgeImage();

	// Load is from the front end, so the back end must be synced
	ActuallyLoadImage( false );
	if ( retainedOnly ) {
		retainedInLru = IsLoaded();
	}
}

/*
========================
idImage::SetSamplerState
========================
*/
void idImage::SetSamplerState( textureFilter_t tf, textureRepeat_t tr ) {
	if ( tf == filter && tr == repeat ) {
		return;
	}
	R_RenderThread_Sync( "image content" );
	if ( !R_ImagePolicyContentMutation() ) return;
	filter = tf;
	repeat = tr;
	if ( !IsLoaded() ) {
		return;
	}
	// a texture name binds only to the target it was created with
	const GLenum target = opts.textureType == TT_CUBIC ? GL_TEXTURE_CUBE_MAP_EXT
		: opts.textureType == TT_3D ? GL_TEXTURE_3D
		: opts.textureType == TT_2D_ARRAY ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
	R_BindTextureForDirectAccess( target, texnum );
	SetTexParameters();
}

