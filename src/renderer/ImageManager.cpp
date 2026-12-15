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
#include "AssetResidency.h"
#include "GLStateCache.h"
#include "RendererResourceSettings.h"
#include "DisplayPresentation.h"
#include "../imagetools/LegacyScopeMask.h"
#ifdef OPENQ4_RENDERER_VK_MODULE
#include "Vulkan/vk_Image.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

bool R_IsMutableRenderImageName( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return false;
	}
	static const char *prefixes[] = {
		"_cinematic", "_scratch", "_accum",
		"_reflectionRender", "_refractionRender", "_mirrorRender",
		"_currentRender", "_originalCurrentRender", "_currentDepth",
		"_forwardRenderResolved", "_postProcessAlbedo",
		"_scenePreserveDepth", "_hdrScene", "_ssao", "_cel",
		"_motionVector", "_bloom", "_hdrLum", "_underwaterDepth",
		"_shadowMap", "_pointShadowMap",
		"_translucentShadowMap", "_pointTranslucentShadowMap"
	};
	for ( int i = 0; i < static_cast<int>( sizeof( prefixes ) / sizeof( prefixes[0] ) ); ++i ) {
		if ( idStr::Icmpn( name, prefixes[i], static_cast<int>( strlen( prefixes[i] ) ) ) == 0 ) {
			return true;
		}
	}
	return !idStr::Icmp( name, "BlurTexture1" ) || !idStr::Icmp( name, "DepthTexture" );
}

bool R_IsMutableRenderImage( const idImage *image ) {
	return image != NULL && ( image->IsScratchImage() || R_IsMutableRenderImageName( image->GetName() ) );
}

// do this with a pointer, in case we want to make the actual manager
// a private virtual subclass
idImageManager	imageManager;
idImageManager * globalImages = &imageManager;

idCVar preLoad_Images( "preLoad_Images", "1", CVAR_SYSTEM | CVAR_BOOL, "preload images during beginlevelload" );
idCVar image_mipStreaming( "image_mipStreaming", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "opt-in progressive mip streaming: upload tail mips up to image_mipStreamingEntryMaxSize during blocking level load and promote top mips asynchronously prioritized by visibility" );
idCVar image_mipStreamingEntryMaxSize( "image_mipStreamingEntryMaxSize", "256", CVAR_RENDERER | CVAR_INTEGER | CVAR_ARCHIVE, "maximum texture dimension uploaded during blocking level load when image_mipStreaming is enabled", 64, 2048 );
idCVar image_mipStreamingFrameMsec( "image_mipStreamingFrameMsec", "4", CVAR_RENDERER | CVAR_INTEGER, "main-thread per-frame millisecond budget for progressive mip streaming promotions", 1, 50 );
idCVar image_mipStreamingBudgetKBPerFrame( "image_mipStreamingBudgetKBPerFrame", "4096", CVAR_RENDERER | CVAR_INTEGER, "per-frame GPU upload kilobyte budget for progressive mip streaming promotions", 256, 65536 );
idCVar com_levelLoadAssetRetentionMB( "com_levelLoadAssetRetentionMB", "128", CVAR_SYSTEM | CVAR_INTEGER | CVAR_ARCHIVE, "memory-budgeted cross-level LRU retention pool in MiB for recently unreferenced level textures and static models (0 disables retention and purges immediately)", 0, 4096 );
static void R_ListAssetResidency_f( const idCmdArgs &args );
static const char *image_filterArgs[] = {
	"GL_LINEAR_MIPMAP_LINEAR",
	"GL_LINEAR_MIPMAP_NEAREST",
	"GL_NEAREST",
	"GL_LINEAR",
	"GL_NEAREST_MIPMAP_NEAREST",
	"GL_NEAREST_MIPMAP_LINEAR",
	NULL
};
idCVar image_filter(
	"image_filter",
	"GL_LINEAR_MIPMAP_LINEAR",
	CVAR_RENDERER | CVAR_ARCHIVE,
	"sampling mode for material textures that use the default filter",
	image_filterArgs,
	idCmdSystem::ArgCompletion_String<image_filterArgs> );
idCVar image_anisotropy(
	"image_anisotropy",
	"16",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"anisotropic filtering level for mipmapped material textures",
	1,
	16 );

idCVar image_lodbias(
	"image_lodbias",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"mip level bias for mipmapped material textures, in mips (applied in quarter-mip steps): negative samples sharper mips, positive blurrier ones; OpenGL ES ignores it",
	-2.0f,
	2.0f );

idCVar r_vkAnisotropicLodBias(
	"r_vkAnisotropicLodBias",
	"1",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"Vulkan: scale of the mip bias that corrects a driver whose anisotropic filter samples blurrier mips than OpenGL's on the same GPU (NVIDIA's Vulkan driver; no other driver is corrected): 1 = the measured correction, 0 = off",
	0.0f,
	2.0f );

imageFilterState_t R_GetDefaultImageFilterState() {
	static const imageFilterState_t states[ IMAGE_FILTER_MODE_COUNT ] = {
		{ IMAGE_FILTER_LINEAR_MIPMAP_LINEAR, true, true, true, true },
		{ IMAGE_FILTER_LINEAR_MIPMAP_NEAREST, true, true, true, false },
		{ IMAGE_FILTER_NEAREST, false, false, false, false },
		{ IMAGE_FILTER_LINEAR, true, true, false, false },
		{ IMAGE_FILTER_NEAREST_MIPMAP_NEAREST, false, false, true, false },
		{ IMAGE_FILTER_NEAREST_MIPMAP_LINEAR, false, false, true, true }
	};

	const int mode = image_filter.GetInteger();
	if ( mode < 0 || mode >= IMAGE_FILTER_MODE_COUNT ) {
		return states[ IMAGE_FILTER_LINEAR_MIPMAP_LINEAR ];
	}
	return states[ mode ];
}
idCVar image_downSize(
	"image_downSize",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"downsize material textures to image_downSizeLimit" );
idCVar image_downSizeLimit(
	"image_downSizeLimit",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"maximum material texture dimension when image_downSize is enabled; 0 disables the limit",
	0,
	32768 );
idCVar image_downSizeSpecular(
	"image_downSizeSpecular",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"downsize specular textures to image_downSizeSpecularLimit" );
idCVar image_downSizeSpecularLimit(
	"image_downSizeSpecularLimit",
	"64",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"maximum specular texture dimension when image_downSizeSpecular is enabled; 0 disables the limit",
	0,
	32768 );
idCVar image_downSizeBump(
	"image_downSizeBump",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"downsize bump textures to image_downSizeBumpLimit" );
idCVar image_downSizeBumpLimit(
	"image_downSizeBumpLimit",
	"256",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"maximum bump texture dimension when image_downSizeBump is enabled; 0 disables the limit",
	0,
	32768 );
idCVar image_ignoreHighQuality(
	"image_ignoreHighQuality",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"ignore material highquality / uncompressed image usage hints" );
// Only does anything where the renderer reports no S3TC, which in practice
// means an OpenGL ES driver that never exposed it -- everywhere else the DXT
// data Quake 4 ships is already being uploaded as-is and is both smaller and
// better than anything re-encoded from it would be.
//
// Rising by usage rather than all at once because each step has a different
// risk: specular is the least visually sensitive, diffuse needs the alpha split
// decided against real materials, and bump wants EAC_RG11 plus a shader change
// that does not exist yet.
idCVar image_useETC2(
	"image_useETC2",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"compress textures to ETC2 when the driver exposes no S3TC:\n 0: off, keep uncompressed RGBA8\n 1: specular only\n 2: specular and diffuse\n 3: specular, diffuse and bump (bump as EAC_RG11)",
	0,
	3 );
// Quake 4's own names and meanings. Retail compressed every colour texture
// and RXGB-compressed bump maps below its Ultra spec; openQ4 keeps the
// uncompressed Ultra behaviour by default. Only textures the engine decodes
// are affected: precompressed DDS (almost all of Quake 4's stock textures) and
// 2D/HUD art (images that may not be reduced) are never re-encoded. Meant for
// texture packs whose loose TGA or PNG files would otherwise sit in video memory
// at 32 bpp. Encoded once, then read from the generated image cache.
idCVar image_useCompression(
	"image_useCompression",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"block-compress textures decoded from TGA/PNG/JPG/BC4/BC5 sources: 0 = keep uncompressed RGBA8, 1 = diffuse and specular to DXT1 (DXT5 when the image has alpha)",
	0,
	1 );
idCVar image_useNormalCompression(
	"image_useNormalCompression",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"block-compress bump maps decoded from TGA/PNG/JPG/BC5 sources or built by image programs: 0 = keep uncompressed RGBA8, 2 = DXT5 RXGB as Quake 4 stores its own (1 reads as 2)",
	0,
	2 );
idCVar image_picmip(
	"image_picmip",
	"0",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"reduce the diffuse layer of materials by this many mip levels; 0 = full resolution, each step halves the texture. Normal, specular, light, sky, font, and 2D images keep their authored size",
	0,
	MAX_IMAGE_PICMIP );
idCVar image_picmipFilter(
	"image_picmipFilter",
	"1",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"image paths image_picmip may reduce:\n 0: every diffuse texture\n 1: textures/* (world surfaces)\n 2: models/* (characters, weapons, props)\n 4: any other namespace\nAdd values to combine categories.",
	0,
	PICMIP_FILTER_MASK );
idCVar image_picmipMinSize(
	"image_picmipMinSize",
	"32",
	CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"image_picmip stops reducing a texture once its longest axis reaches this size",
	1,
	4096 );

/*
===============
R_ImagePicmipFilterAllows

image_picmip is scoped by namespace the same way Quake 3 style picmip filters
scope shader paths. openQ4 classifies the image rather than the material because
one idImage is shared by every material that names it, and because the diffuse
usage check already keeps GUI, font, light, and sky images out of range.
===============
*/
static bool R_ImagePathStartsWith( const char *name, const char *dir, int dirLength ) {
	return idStr::Icmpn( name, dir, dirLength ) == 0 && ( name[dirLength] == '/' || name[dirLength] == '\\' );
}

// Spelled out rather than deferred to <ctype.h>, whose classifiers are undefined
// for bytes above 0x7f under a signed char. Image names are matched as plain
// ASCII everywhere else in the pipeline.
static bool R_IsImageProgramNameChar( char c ) {
	return ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_';
}

static bool R_ImagePicmipFilterAllows( const char *name, int value ) {
	const int filter = value & PICMIP_FILTER_MASK;
	if ( filter == PICMIP_FILTER_ALL ) {
		return true;
	}
	if ( name == NULL || name[0] == '\0' ) {
		return false;
	}

	// An image program names its subject as the first operand, so unwrap the
	// leading function calls: addnormals( textures/a, heightmap( textures/b, 4 ) )
	// is classified as textures/a. Scanning to the last '(' or ',' instead would
	// land on a numeric argument and misfile the whole image.
	const char *path = name;
	for ( ;; ) {
		const char *probe = path;
		while ( R_IsImageProgramNameChar( *probe ) ) {
			probe++;
		}
		if ( probe == path || *probe != '(' ) {
			break;
		}
		path = probe + 1;
		while ( *path == ' ' || *path == '\t' ) {
			path++;
		}
	}

	if ( R_ImagePathStartsWith( path, "textures", 8 ) ) {
		return ( filter & PICMIP_FILTER_TEXTURES ) != 0;
	}
	if ( R_ImagePathStartsWith( path, "models", 6 ) ) {
		return ( filter & PICMIP_FILTER_MODELS ) != 0;
	}
	return ( filter & PICMIP_FILTER_OTHER ) != 0;
}

/*
===============
R_GetImageDownsizePolicy

The one place the image reduction cvars are turned into a policy. Every loader
path resolves its target size through this, and the generated .bimage cache key
is derived from it, so a cvar change always produces a cache miss rather than a
stale texture at the previous size.
===============
*/
imageDownsizeInputs_t R_ReadImageDownsizeInputs() {
    return {image_downSize.GetInteger(), image_downSizeLimit.GetInteger(),
        image_downSizeSpecular.GetInteger(), image_downSizeSpecularLimit.GetInteger(),
        image_downSizeBump.GetInteger(), image_downSizeBumpLimit.GetInteger(),
        image_picmip.GetInteger(), image_picmipFilter.GetInteger(), image_picmipMinSize.GetInteger()};
}
void R_GetImageDownsizePolicy( const char* name, textureUsage_t usage, bool allowDownSize, imageDownsizePolicy_t& policy ) {
    const imageDownsizeInputs_t inputs = R_ReadImageDownsizeInputs();
    R_ResolveImageDownsizePolicy(inputs, name, usage, allowDownSize, policy);
}
void R_ResolveImageDownsizePolicy( const imageDownsizeInputs_t& inputs, const char *name, textureUsage_t usage, bool allowDownSize, imageDownsizePolicy_t &policy ) {
	policy = imageDownsizePolicy_t();

	// 'nopicmip' materials and the presentation namespaces opt out entirely
	if ( !allowDownSize ) {
		return;
	}

	if ( usage == TD_SPECULAR && inputs.downSizeSpecular != 0 ) {
		policy.maxDimension = inputs.downSizeSpecularLimit;
	} else if ( usage == TD_BUMP && inputs.downSizeBump != 0 ) {
		policy.maxDimension = inputs.downSizeBumpLimit;
	} else if ( inputs.downSize != 0 ) {
		policy.maxDimension = inputs.downSizeLimit;
	}
	if ( policy.maxDimension < 0 ) {
		policy.maxDimension = 0;
	}

	// picmip is deliberately narrower than the downsize limits: it only touches
	// the diffuse layer, so bump and specular detail, lighting, sky, decals, and
	// every 2D surface keep their authored resolution.
	if ( usage == TD_DIFFUSE && R_ImagePicmipFilterAllows( name, inputs.picmipFilter ) ) {
		policy.mipShift = Max( 0, inputs.picmip );
	}
	policy.minDimension = Max( 1, inputs.picmipMinSize );
}

/*
===============
R_ImageReductionCvarsChanged

One list, consumed by both the startup priming and the per-frame check so the
two can never drift apart. image_usePrecompressedTextures belongs to it: it
chooses the file a texture is read from (a precompressed DDS or its source
image), so a change reaches the GPU the same way, through a reload. Until it
joined the list only a full renderer restart applied it.
===============
*/
extern idCVar image_usePrecompressedTextures;

idCVar image_reloadWorkers( "image_reloadWorkers", "2", CVAR_RENDERER | CVAR_INTEGER,
	"worker threads that decode, resample and compress textures for a texture setting change; the main thread "
	"keeps the file reads and the upload. 0 decodes on the main thread", 0, 8 );
idCVar image_reloadFrameMsec( "image_reloadFrameMsec", "4", CVAR_RENDERER | CVAR_INTEGER,
	"milliseconds of texture reloading one frame may spend after a texture setting changes (at least one texture "
	"a frame); 0 reloads every affected texture in the frame of the change", 0, 1000 );

static bool R_ImageReductionCvarsChanged( bool clear ) {
	idCVar *const reductionCvars[] = {
		&image_picmip, &image_picmipFilter, &image_picmipMinSize,
		&image_downSize, &image_downSizeLimit,
		&image_downSizeSpecular, &image_downSizeSpecularLimit,
		&image_downSizeBump, &image_downSizeBumpLimit,
		&image_usePrecompressedTextures,
		&image_useCompression, &image_useNormalCompression
	};

	bool changed = false;
	for ( int i = 0; i < static_cast<int>( sizeof( reductionCvars ) / sizeof( reductionCvars[0] ) ); i++ ) {
		if ( reductionCvars[i]->IsModified() ) {
			changed = true;
			if ( clear ) {
				reductionCvars[i]->ClearModified();
			}
		}
	}

	return changed;
}

static bool R_ImageSamplerCvarsChanged( bool clear ) {
	idCVar *const samplerCvars[] = { &image_filter, &image_anisotropy, &r_vkAnisotropicLodBias };
	bool changed = false;
	for ( int i = 0; i < static_cast<int>( sizeof( samplerCvars ) / sizeof( samplerCvars[0] ) ); i++ ) {
		if ( samplerCvars[i]->IsModified() ) {
			changed = true;
			if ( clear ) {
				samplerCvars[i]->ClearModified();
			}
		}
	}
	return changed;
}

/*
===============
idImageManager::PrimeCvars

Every cvar is born CVAR_MODIFIED, so without this the first rendered frame of
every launch would see ten "changed" reduction cvars and reload every image for
nothing. Sampling cvars need the same startup priming so they do not pointlessly
reapply every default sampler. So does a positive retention budget, or the first
frame runs an LRU pass for nothing: the next level load reads the budget, and
neither startup nor a device start leaves a texture retained. A disabled budget
keeps its flag, so CheckCvars still evicts the static models the pool holds.
Called once the intrinsic images exist and the real values are in.
===============
*/
void idImageManager::PrimeCvars() {
	R_ImageReductionCvarsChanged( true );
	R_ImageSamplerCvarsChanged( true );
	if ( com_levelLoadAssetRetentionMB.GetInteger() > 0 ) {
		com_levelLoadAssetRetentionMB.ClearModified();
	}
}

/*
===============
idImageManager::CheckCvars

Image reduction cvars change the pixels a texture is built from, so they take
effect through a reload. Sampling cvars only reapply loaded TF_DEFAULT samplers.
Doing both here makes console changes visible without a vid_restart.

Only the images a change reaches are reloaded: each file-backed image keeps the
reduction key its last load was built under (idImage::ReductionInputsChanged).
A preset that moves the bump limit reloads the bump maps, not the whole
catalogue, and the interface, fonts and nopicmip images, whose policy is empty
whatever the settings, are never touched by one.

A change made during a level load, or while a checked image-policy attempt owns
resource mutation, stays pending: the flags are left set and the first frame
after either reloads what is stale. Clearing them early lost the change for
every image the load kept resident (the interface, models referenced outside
the level), which kept the size or block format of the old settings until the
next vid_restart.
===============
*/
void idImageManager::CheckCvars() {
	const bool changed = R_ImageReductionCvarsChanged( false ) || R_ImageSamplerCvarsChanged( false )
		|| WantedLodBiasStep() != appliedLodBiasStep;
	const bool retentionModified = com_levelLoadAssetRetentionMB.IsModified();
	if ( !changed && !retentionModified && PendingReductionReloads() <= 0 && PendingMipStreams() <= 0 ) {
		return;
	}
	if ( insideLevelLoad || R_ImagePolicyActive() ) {
		return;
	}
	if ( retentionModified ) {
		com_levelLoadAssetRetentionMB.ClearModified();
		if ( com_levelLoadAssetRetentionMB.GetInteger() <= 0 ) {
			EvictRetainedLruImages( "retention budget disabled" );
			R_EvictRetainedLruModels( "retention budget disabled" );
		} else {
			EnforceTextureLruBudget( false );
		}
	}
	if ( changed || PendingReductionReloads() > 0 ) {
		ApplyPendingImageCvars( false );
	}
	if ( PendingMipStreams() > 0 && PendingReductionReloads() <= 0 ) {
		ContinueMipStreaming();
	}
}

/*
===============
idImageManager::ApplyPendingImageCvars

Takes a pending cvar change (queueing the images a reduction change reaches,
reapplying samplers for a sampling change) and then reloads queued images:
within image_reloadFrameMsec from CheckCvars, all of them at the end of a level
load, where the loading screen already holds the frame.
===============
*/
void idImageManager::ApplyPendingImageCvars( bool finishReloads ) {
	const bool reductionChanged = R_ImageReductionCvarsChanged( true );
	const bool samplerChanged = R_ImageSamplerCvarsChanged( true );

	if ( reductionChanged ) {
		ReloadReductionChangedImages();
	}

	// The upscaling LOD bias follows the scene scale, which dynamic resolution
	// moves during play, so it changes samplers without a console line.
	const int wantedLodBiasStep = WantedLodBiasStep();
	const bool lodBiasChanged = wantedLodBiasStep != appliedLodBiasStep;
	if ( lodBiasChanged ) {
		appliedLodBiasStep = wantedLodBiasStep;
		lodBiasChanges++;
	}

	if ( samplerChanged ) {
		common->Printf( "Texture sampling changed, updating samplers...\n" );
	}
	if ( samplerChanged || lodBiasChanged ) {
		for ( int i = 0; i < images.Num(); i++ ) {
			idImage *image = images[i];
			if ( image != NULL && image->IsLoaded() && image->GetFilter() == TF_DEFAULT ) {
				image->RefreshSamplerState();
			}
		}
	}

	if ( PendingReductionReloads() > 0 ) {
		ContinueReductionReloads( finishReloads ? 0.0 : static_cast<double>( Max( 0, image_reloadFrameMsec.GetInteger() ) ) );
	}
}

static void R_NormalizeInternalImageName( idStr& name ) {
	// Runtime render targets are referenced from materials with option hashes
	// (for example _postProcessAlbedo0#__0200). Treat those as the same image.
	if ( name.IsEmpty() || name[0] != '_' ) {
		return;
	}

	const int optionsPos = name.Find( "#__" );
	if ( optionsPos >= 0 ) {
		name.CapLength( optionsPos );
	}
}

static bool R_IsQ4LightImageNamespace( const char *name ) {
	return name != NULL
		&& ( idStr::Icmpn( name, "lights/", 7 ) == 0
			|| idStr::Icmpn( name, "gfx/lights/", 11 ) == 0 );
}

static textureUsage_t R_ImageUsageForName( const char *name, textureUsage_t requestedUsage ) {
	// Namespace remaps are a legacy convenience for generic callers only.
	// Explicit PBR and high-quality usage classes are cache/storage contracts
	// and must survive regardless of the source path chosen by an author.
	if ( requestedUsage != TD_DEFAULT ) {
		return requestedUsage;
	}
	if ( R_IsLegacyScopeDistortionMask( name ) ) {
		return TD_HIGH_QUALITY;
	}
	if ( idStr::Icmpn( name, "fonts", 5 ) == 0 || idStr::Icmpn( name, "newfonts", 8 ) == 0 ) {
		return TD_FONT;
	}
	if ( R_IsQ4LightImageNamespace( name ) ) {
		return TD_LIGHT;
	}
	return requestedUsage;
}

static bool R_IsQ4PresentationImageNamespace( const char *name ) {
	return name != NULL
		&& ( idStr::Icmpn( name, "gfx/guis/", 9 ) == 0
			|| idStr::Icmpn( name, "fonts", 5 ) == 0
			|| idStr::Icmpn( name, "newfonts", 8 ) == 0 );
}

/*
===============
idImageManager::WantedLodBiasStep

image_lodbias plus the temporal-upscaling bias, in quarter mips.
===============
*/
int idImageManager::WantedLodBiasStep() const {
	const float userSteps = image_lodbias.GetFloat() * TEMPORAL_LOD_BIAS_STEPS_PER_MIP;
	const int userStep = static_cast<int>( userSteps < 0.0f ? userSteps - 0.5f : userSteps + 0.5f );
	return idMath::ClampInt( -3 * TEMPORAL_LOD_BIAS_STEPS_PER_MIP, 2 * TEMPORAL_LOD_BIAS_STEPS_PER_MIP,
		userStep + requestedLodBiasStep );
}

/*
===============
idImage::SamplerLodBiasStep

The LOD bias reaches mipmapped material textures drawn in the 3D scene. The
interface and fonts are drawn at the output resolution, and render targets
(names starting with an underscore) are never minified by the scene scale, so
they keep an unbiased sampler.
===============
*/
int idImage::SamplerLodBiasStep() const {
	if ( filter != TF_DEFAULT || usage == TD_FONT || globalImages == NULL ) {
		return 0;
	}
	const int step = globalImages->AppliedLodBiasStep();
	if ( step == 0 ) {
		return 0;
	}
	const char *name = imgName.c_str();
	if ( name[0] == '_' || R_IsQ4PresentationImageNamespace( name ) ) {
		return 0;
	}
	return step;
}

static bool R_AllowImageDownSizeForName( const char *name, bool allowDownSize ) {
	if ( !allowDownSize ) {
		return false;
	}

	return !R_IsQ4PresentationImageNamespace( name );
}

/*
===============
R_ReloadImages_f

Regenerate all images that came directly from files that have changed, so
any saved changes will show up in place.

New r_texturesize/r_texturedepth variables will take effect on reload

reloadImages <all>
===============
*/
void R_ReloadImages_f( const idCmdArgs &args ) {
	bool all = false;

	if ( args.Argc() == 2 ) {
		if ( !idStr::Icmp( args.Argv(1), "all" ) ) {
			all = true;
		} else {
			common->Printf( "USAGE: reloadImages <all>\n" );
			return;
		}
	}

	// Only reload file-backed images: scratch pages and RmlUi retained atlases have
	// no file on disk and reallocating them empty leaves VkImages in UNDEFINED layout.
	globalImages->ReloadImages( all, true );
}

static void R_ImageDDSSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !R_ImageDDS_RunSelfTest() ) {
		common->Warning( "Image DDS self-test failed" );
	}
}

typedef struct {
	idImage	*image;
	int64	size;		// bytes, or msec in the level-load profile
	int		index;
} sortedImage_t;

/*
=======================
R_QsortImageSizes

=======================
*/
static int R_QsortImageSizes( const void *a, const void *b ) {
	const sortedImage_t	*ea, *eb;

	ea = (sortedImage_t *)a;
	eb = (sortedImage_t *)b;

	if ( ea->size > eb->size ) {
		return -1;
	}
	if ( ea->size < eb->size ) {
		return 1;
	}
	return idStr::Icmp( ea->image->GetName(), eb->image->GetName() );
}

/*
====================================================================

Level image prefetch

A level load reads ~1,700 images one after another, and for most of them the
whole cost of the read is inflating a precompressed DDS out of its pk4 and
fingerprinting it. While the main thread uploads image N, worker threads read
and fingerprint the DDS files of the next images. The main thread still opens
every file (the filesystem's search state is not thread-safe) and allocates
every buffer from this module's heap; a worker only reads its own open file
into its own buffer. R_LoadPrecompressedDDS takes a finished buffer through
R_SetDDSPrefetchSource, and an image that turns out not to read its predicted
file just releases it.

====================================================================
*/

idCVar image_prefetchLevelImages( "image_prefetchLevelImages", "1", CVAR_RENDERER | CVAR_BOOL,
	"read and fingerprint a level's precompressed textures on worker threads while earlier ones upload" );
idCVar com_earlyImagePrefetch( "com_earlyImagePrefetch", "1", CVAR_RENDERER | CVAR_BOOL,
	"begin bounded direct-DDS image prefetching during gameInit as materials and models register image references" );

static void R_LowerImageWorkerPriority();

namespace {

static const int LEVEL_IMAGE_PREFETCH_MAX_OPEN = 32;
static const int64 LEVEL_IMAGE_PREFETCH_MAX_BYTES = 64ll << 20;
static const int LEVEL_IMAGE_PREFETCH_MAX_FILE_BYTES = 64 << 20;
static const int LEVEL_IMAGE_PREFETCH_MAX_WORKERS = 8;
static const int LEVEL_IMAGE_PREFETCH_MIN_FILE_BYTES = 128;	// a DDS header

static const int EARLY_IMAGE_PREFETCH_MAX_OPEN = 16;
static const int64 EARLY_IMAGE_PREFETCH_MAX_BYTES = 32ll << 20;
static const int EARLY_IMAGE_PREFETCH_MAX_WORKERS = 2;

struct levelImagePrefetchEntry_t {
	idStr				qpath;		// empty when the image reads no direct DDS
	idFile *			file = NULL;
	byte *				buffer = NULL;
	int					bytes = 0;
	ID_TIME_T			timestamp = FILE_NOT_FOUND_TIMESTAMP;
	textureUsage_t		usage = TD_DEFAULT;
	imageDownsizePolicy_t downsizePolicy{};
	bool				useMipmaps = true;
	imageFileContent_t	content{};
	bool				contentObserved = false;
	imageBinaryContent_t binaryContent{};
	bool				binaryContentObserved = false;
	bool				readOk = false;
	bool				opened = false;
	bool				queued = false;		// waiting in the queue, not yet started
	bool				done = false;
	bool				settled = false;	// taken or released by the main thread
	bool				fromEarlyPrefetch = false;
};

static bool R_ImageDownsizePolicyEqual( const imageDownsizePolicy_t &a, const imageDownsizePolicy_t &b ) {
	return a.maxDimension == b.maxDimension &&
		a.mipShift == b.mipShift &&
		a.minDimension == b.minDimension;
}

/*
====================================================================
idEarlyLevelImagePrefetch (CORE-08)

Runs during insideLevelLoad (rw->InitFromMap + gameInit + playerSpawn):
as ImageFromFile registers textures, main thread probes PredictDirectDDSPayload
and opens bounded direct-DDS files (<=16 open handles at a time, <=32 MiB
staged in total: only a failed read returns its bytes, so once 32 MiB is held
the early phase opens no more files, and the buffers wait for LoadLevelImages()
to adopt them or Abort() to free them) while background workers read and
SHA-256 fingerprint them before LoadLevelImages() even starts.
LoadLevelImages() adopts all completed entries and cached predictions,
discarding any whose final policy changed.
====================================================================
*/
class idEarlyLevelImagePrefetch {
public:
	~idEarlyLevelImagePrefetch() {
		// Shutdown/PurgeAllImages calls Abort(); avoid joining inside static dtors
		// on DLL unload.
		for ( std::thread &worker : workers ) {
			if ( worker.joinable() ) {
				worker.detach();
			}
		}
	}

	bool IsActive() const { return active; }

	void StartEarly() {
		Abort();
		if ( !com_earlyImagePrefetch.GetBool() || !image_prefetchLevelImages.GetBool() ||
				!tr.IsOpenGLRunning() || R_ImagePolicyActive() || common->GetParallelWorkerCount() <= 0 ) {
			return;
		}
		downsizeInputs = R_ReadImageDownsizeInputs();
		stopping = false;
		active = true;
		openHandles = 0;
		stagedBytes = 0;
		earlyAdopted = 0;
		const int workerCount = idMath::ClampInt( 1, EARLY_IMAGE_PREFETCH_MAX_WORKERS,
			common->GetParallelWorkerCount() / 2 );
		for ( int i = 0; i < workerCount; ++i ) {
			workers.emplace_back( &idEarlyLevelImagePrefetch::EarlyWork, this );
		}
	}

	void EnqueueImage( idImage *img ) {
		if ( !active || img == NULL || img->IsLoaded() || !img->IsFileBacked() ) {
			return;
		}
		ReclaimFinishedHandles();

		if ( seenMap.find( img ) != seenMap.end() ) {
			return;
		}

		entries.emplace_back();
		earlyEntry_t &entry = entries.back();
		entry.image = img;
		seenMap.emplace( img, &entry );

		img->PredictDirectDDSPayload( entry.data.qpath );
		entry.predicted = true;
		if ( entry.data.qpath.Length() == 0 ) {
			return;
		}

		if ( openHandles >= EARLY_IMAGE_PREFETCH_MAX_OPEN || stagedBytes >= EARLY_IMAGE_PREFETCH_MAX_BYTES ) {
			return;
		}

		idFile *file = fileSystem->OpenFileRead( entry.data.qpath.c_str() );
		if ( file == NULL ) {
			return;
		}
		const int bytes = file->Length();
		if ( bytes < LEVEL_IMAGE_PREFETCH_MIN_FILE_BYTES || bytes > LEVEL_IMAGE_PREFETCH_MAX_FILE_BYTES ||
				stagedBytes + bytes > EARLY_IMAGE_PREFETCH_MAX_BYTES ) {
			fileSystem->CloseFile( file );
			return;
		}

		const imageDeclaredPolicy_t declared = img->GetDeclaredPolicy();
		entry.data.usage = img->GetUsage();
		entry.data.useMipmaps = ( declared.flags & IMAGEFLAG_NOMIPS ) == 0 &&
			img->GetFilter() != TF_LINEAR && img->GetFilter() != TF_NEAREST;
		R_ResolveImageDownsizePolicy( downsizeInputs, img->GetName(), entry.data.usage,
			declared.allowDownSize, entry.data.downsizePolicy );

		entry.data.file = file;
		entry.data.bytes = bytes;
		entry.data.timestamp = file->ContentStamp();
		entry.data.buffer = static_cast<byte *>( Mem_Alloc( bytes ) );
		entry.data.opened = true;
		openHandles++;
		stagedBytes += bytes;

		{
			std::lock_guard<std::mutex> lock( mutex );
			entry.data.queued = true;
			queue.push_back( &entry );
		}
		workReady.notify_one();
	}

	void DrainForHandoff() {
		if ( !active && workers.empty() ) {
			return;
		}
		active = false;
		{
			std::lock_guard<std::mutex> lock( mutex );
			stopping = true;
			for ( earlyEntry_t *entry : queue ) {
				entry->data.queued = false;
				entry->data.done = true;
				entry->data.readOk = false;
			}
			queue.clear();
		}
		workReady.notify_all();
		for ( std::thread &worker : workers ) {
			if ( worker.joinable() ) {
				worker.join();
			}
		}
		workers.clear();
		for ( earlyEntry_t &entry : entries ) {
			if ( entry.data.file != NULL ) {
				fileSystem->CloseFile( entry.data.file );
				entry.data.file = NULL;
			}
			if ( entry.data.buffer != NULL && !entry.data.readOk ) {
				Mem_Free( entry.data.buffer );
				entry.data.buffer = NULL;
				entry.data.opened = false;
			}
		}
		completedList.clear();
		hasCompleted.store( false, std::memory_order_relaxed );
		openHandles = 0;
	}

	// Transfers any already-predicted qpath and/or completed DDS buffer into dest.
	// Returns true when dest received a ready-to-consume pre-hashed DDS buffer.
	bool AdoptEntry( const idImage *img, levelImagePrefetchEntry_t &dest, bool &outHadPrediction ) {
		outHadPrediction = false;
		auto it = seenMap.find( img );
		if ( it == seenMap.end() ) {
			return false;
		}
		earlyEntry_t *src = it->second;
		if ( src->predicted ) {
			dest.qpath = src->data.qpath;
			outHadPrediction = true;
		}
		if ( !src->data.opened || !src->data.readOk || src->data.buffer == NULL ) {
			return false;
		}
		if ( src->data.usage != dest.usage ||
				src->data.useMipmaps != dest.useMipmaps ||
				!R_ImageDownsizePolicyEqual( src->data.downsizePolicy, dest.downsizePolicy ) ) {
			return false;
		}
		dest.buffer = src->data.buffer;
		dest.bytes = src->data.bytes;
		dest.timestamp = src->data.timestamp;
		dest.content = src->data.content;
		dest.contentObserved = src->data.contentObserved;
		dest.binaryContent = src->data.binaryContent;
		dest.binaryContentObserved = src->data.binaryContentObserved;
		dest.readOk = true;
		dest.opened = true;
		dest.queued = false;
		dest.done = true;
		dest.settled = false;
		dest.fromEarlyPrefetch = true;
		dest.file = NULL;
		src->data.buffer = NULL;
		src->data.opened = false;
		earlyAdopted++;
		return true;
	}

	void Abort() {
		DrainForHandoff();
		for ( earlyEntry_t &entry : entries ) {
			if ( entry.data.buffer != NULL ) {
				Mem_Free( entry.data.buffer );
				entry.data.buffer = NULL;
			}
		}
		entries.clear();
		seenMap.clear();
		completedList.clear();
		hasCompleted.store( false, std::memory_order_relaxed );
		stagedBytes = 0;
		openHandles = 0;
	}

	int AdoptedCount() const { return earlyAdopted; }

private:
	struct earlyEntry_t {
		const idImage *				image = NULL;
		bool						predicted = false;
		levelImagePrefetchEntry_t	data;
	};

	void ReclaimFinishedHandles() {
		if ( openHandles <= 0 || !hasCompleted.load( std::memory_order_acquire ) ) {
			return;
		}
		std::vector<earlyEntry_t *> finished;
		{
			std::lock_guard<std::mutex> lock( mutex );
			hasCompleted.store( false, std::memory_order_relaxed );
			if ( completedList.empty() ) {
				return;
			}
			finished.swap( completedList );
		}
		for ( earlyEntry_t *entry : finished ) {
			if ( entry->data.file != NULL ) {
				fileSystem->CloseFile( entry->data.file );
				entry->data.file = NULL;
				if ( openHandles > 0 ) {
					openHandles--;
				}
			}
			if ( !entry->data.readOk && entry->data.buffer != NULL ) {
				Mem_Free( entry->data.buffer );
				entry->data.buffer = NULL;
				entry->data.opened = false;
				stagedBytes -= entry->data.bytes;
			}
		}
	}

	void EarlyWork() {
		R_LowerImageWorkerPriority();
		for ( ;; ) {
			earlyEntry_t *entry = NULL;
			{
				std::unique_lock<std::mutex> lock( mutex );
				workReady.wait( lock, [this] { return stopping || !queue.empty(); } );
				if ( queue.empty() ) {
					return;
				}
				entry = queue.front();
				queue.pop_front();
				entry->data.queued = false;
			}
			levelImagePrefetchEntry_t &d = entry->data;
			d.readOk = d.file->Read( d.buffer, d.bytes ) == d.bytes;
			if ( d.readOk ) {
				d.contentObserved = R_HashPrecompressedDDSIdentity( d.qpath.c_str(),
					d.buffer, d.bytes, d.usage, d.downsizePolicy, d.useMipmaps,
					d.content, d.binaryContent, d.binaryContentObserved );
			}
			{
				std::lock_guard<std::mutex> lock( mutex );
				d.done = true;
				completedList.push_back( entry );
				hasCompleted.store( true, std::memory_order_release );
			}
		}
	}

	std::deque<earlyEntry_t>						entries;
	std::unordered_map<const idImage *, earlyEntry_t *> seenMap;
	std::vector<std::thread>						workers;
	std::deque<earlyEntry_t *>						queue;
	std::vector<earlyEntry_t *>						completedList;
	std::mutex										mutex;
	std::condition_variable							workReady;
	imageDownsizeInputs_t							downsizeInputs{};
	bool											active = false;
	bool											stopping = false;
	int												openHandles = 0;
	int64											stagedBytes = 0;
	int												earlyAdopted = 0;
	std::atomic<bool>								hasCompleted{ false };
};

static idEarlyLevelImagePrefetch earlyLevelImagePrefetch;

class idLevelImagePrefetch {
public:
	~idLevelImagePrefetch() { End(); }

	void Begin( const idList<sortedImage_t> &images, idEarlyLevelImagePrefetch *early = NULL ) {
		entries.resize( static_cast<size_t>( images.Num() ) );
		const imageDownsizeInputs_t downsizeInputs = R_ReadImageDownsizeInputs();
		if ( early != NULL ) {
			early->DrainForHandoff();
		}
		for ( int i = 0; i < images.Num(); ++i ) {
			idImage *img = images[ i ].image;
			levelImagePrefetchEntry_t &entry = entries[ static_cast<size_t>( i ) ];
			const imageDeclaredPolicy_t declared = img->GetDeclaredPolicy();
			entry.usage = img->GetUsage();
			entry.useMipmaps = ( declared.flags & IMAGEFLAG_NOMIPS ) == 0 && img->GetFilter() != TF_LINEAR && img->GetFilter() != TF_NEAREST;
			R_ResolveImageDownsizePolicy( downsizeInputs, img->GetName(), entry.usage, declared.allowDownSize, entry.downsizePolicy );
			bool hadPrediction = false;
			if ( early != NULL && early->AdoptEntry( img, entry, hadPrediction ) ) {
				earlyAdoptedCount++;
			} else if ( !hadPrediction ) {
				img->PredictDirectDDSPayload( entry.qpath );
			}
			// Each prediction opens the image's file and reads its header: a
			// level's worth takes seconds on a cold disk.
			common->LoadingCheckpoint();
		}
		if ( early != NULL ) {
			early->Abort();
		}
		const unsigned int hardware = std::thread::hardware_concurrency();
		const int workerCount = idMath::ClampInt( 1, LEVEL_IMAGE_PREFETCH_MAX_WORKERS,
			hardware > 1 ? static_cast<int>( hardware ) - 1 : 1 );
		stopping = false;
		for ( int i = 0; i < workerCount; ++i ) {
			workers.emplace_back( &idLevelImagePrefetch::Work, this );
		}
		active = this;
		R_SetDDSPrefetchSource( &idLevelImagePrefetch::TakeHook );
		R_SetDDSPrefetchBinarySource( &idLevelImagePrefetch::TakeBinaryHook );
	}

	// Main thread: open and queue the files of the next images, within the
	// open-file and byte budgets.
	void Pump( int consumeIndex ) {
		current = consumeIndex;
		if ( nextToOpen < consumeIndex ) {
			nextToOpen = consumeIndex;
		}
		while ( nextToOpen < static_cast<int>( entries.size() )
				&& nextToOpen - consumeIndex < LEVEL_IMAGE_PREFETCH_MAX_OPEN
				&& outstandingBytes < LEVEL_IMAGE_PREFETCH_MAX_BYTES ) {
			levelImagePrefetchEntry_t &entry = entries[ static_cast<size_t>( nextToOpen++ ) ];
			if ( entry.opened || entry.qpath.Length() == 0 ) {
				continue;
			}
			idFile *file = fileSystem->OpenFileRead( entry.qpath.c_str() );
			if ( file == NULL ) {
				continue;
			}
			const int bytes = file->Length();
			if ( bytes < LEVEL_IMAGE_PREFETCH_MIN_FILE_BYTES || bytes > LEVEL_IMAGE_PREFETCH_MAX_FILE_BYTES ) {
				fileSystem->CloseFile( file );
				continue;
			}
			entry.file = file;
			entry.bytes = bytes;
			entry.timestamp = file->ContentStamp();
			entry.buffer = static_cast<byte *>( Mem_Alloc( bytes ) );
			entry.opened = true;
			outstandingBytes += bytes;
			std::lock_guard<std::mutex> lock( mutex );
			entry.queued = true;
			queue.push_back( &entry );
			workReady.notify_one();
		}
	}

	// Main thread: an image finished loading; drop its file if it was not taken.
	void Retire( int index ) {
		levelImagePrefetchEntry_t &entry = entries[ static_cast<size_t>( index ) ];
		if ( entry.opened && !entry.settled ) {
			Settle( entry, false );
			Mem_Free( entry.buffer );
			entry.buffer = NULL;
		}
		current = -1;
	}

	void End() {
		if ( active == this ) {
			R_SetDDSPrefetchBinarySource( NULL );
			R_SetDDSPrefetchSource( NULL );
			active = NULL;
		}
		{
			std::lock_guard<std::mutex> lock( mutex );
			stopping = true;
			for ( levelImagePrefetchEntry_t *entry : queue ) {
				entry->queued = false;
				entry->done = true;	// never started: nothing read
			}
			queue.clear();
		}
		workReady.notify_all();
		for ( std::thread &worker : workers ) {
			worker.join();
		}
		workers.clear();
		for ( levelImagePrefetchEntry_t &entry : entries ) {
			if ( entry.opened && !entry.settled ) {
				Settle( entry, false );
				Mem_Free( entry.buffer );
				entry.buffer = NULL;
			}
		}
		entries.clear();
	}

	int Taken() const { return taken; }
	int Opened() const { return settledCount; }
	int EarlyAdopted() const { return earlyAdoptedCount; }

private:
	static bool TakeHook( const char *qpath, byte **buffer, int *bytes, ID_TIME_T *timestamp,
			imageFileContent_t *content, bool *contentObserved ) {
		return active != NULL && active->Take( qpath, buffer, bytes, timestamp, content, contentObserved, NULL, NULL );
	}

	static bool TakeBinaryHook( const char *qpath, byte **buffer, int *bytes, ID_TIME_T *timestamp,
			imageFileContent_t *content, bool *contentObserved,
			imageBinaryContent_t *binaryContent, bool *binaryContentObserved ) {
		return active != NULL && active->Take( qpath, buffer, bytes, timestamp, content, contentObserved,
			binaryContent, binaryContentObserved );
	}

	bool Take( const char *qpath, byte **buffer, int *bytes, ID_TIME_T *timestamp,
			imageFileContent_t *content, bool *contentObserved,
			imageBinaryContent_t *binaryContent, bool *binaryContentObserved ) {
		if ( current < 0 || current >= static_cast<int>( entries.size() ) ) {
			return false;
		}
		levelImagePrefetchEntry_t &entry = entries[ static_cast<size_t>( current ) ];
		if ( !entry.opened || entry.settled || entry.qpath.Cmp( qpath ) != 0 ) {
			return false;
		}
		Settle( entry, true );
		if ( !entry.readOk ) {
			Mem_Free( entry.buffer );
			entry.buffer = NULL;
			return false;
		}
		*buffer = entry.buffer;
		*bytes = entry.bytes;
		if ( timestamp != NULL ) {
			*timestamp = entry.timestamp;
		}
		*content = entry.content;
		*contentObserved = entry.contentObserved;
		if ( binaryContent != NULL && binaryContentObserved != NULL ) {
			*binaryContent = entry.binaryContent;
			*binaryContentObserved = entry.binaryContentObserved;
		}
		entry.buffer = NULL;
		taken++;
		return true;
	}

	// Main thread: finish the entry, then close its file. A file no worker has
	// started is read here when its data is wanted, and otherwise dropped.
	void Settle( levelImagePrefetchEntry_t &entry, bool wantData ) {
		bool readHere = false;
		{
			std::unique_lock<std::mutex> lock( mutex );
			if ( entry.queued ) {
				for ( auto it = queue.begin(); it != queue.end(); ++it ) {
					if ( *it == &entry ) {
						queue.erase( it );
						break;
					}
				}
				entry.queued = false;
				entry.done = true;
				readHere = wantData;
			} else {
				// A worker is reading this file. The loading screen keeps
				// presenting meanwhile, outside the lock the workers take.
				while ( !workDone.wait_for( lock, std::chrono::milliseconds( 2 ), [&entry] { return entry.done; } ) ) {
					lock.unlock();
					common->LoadingCheckpoint();
					lock.lock();
				}
			}
		}
		if ( readHere ) {
			Read( entry );
		}
		if ( entry.file != NULL ) {
			fileSystem->CloseFile( entry.file );
			entry.file = NULL;
		}
		entry.settled = true;
		if ( !entry.fromEarlyPrefetch ) {
			outstandingBytes -= entry.bytes;
		}
		settledCount++;
	}

	// Touches only the entry's own file and buffer, and reads its path without
	// copying it, so it is safe on a worker.
	static void Read( levelImagePrefetchEntry_t &entry ) {
		entry.readOk = entry.file->Read( entry.buffer, entry.bytes ) == entry.bytes;
		if ( entry.readOk ) {
			entry.contentObserved = R_HashPrecompressedDDSIdentity( entry.qpath.c_str(),
				entry.buffer, entry.bytes, entry.usage, entry.downsizePolicy, entry.useMipmaps,
				entry.content, entry.binaryContent, entry.binaryContentObserved );
		}
	}

	void Work() {
		for ( ;; ) {
			levelImagePrefetchEntry_t *entry = NULL;
			{
				std::unique_lock<std::mutex> lock( mutex );
				workReady.wait( lock, [this] { return stopping || !queue.empty(); } );
				if ( queue.empty() ) {
					return;
				}
				entry = queue.front();
				queue.pop_front();
				entry->queued = false;
			}
			// Until done is published under the lock the main thread does not
			// touch this entry (Settle waits on done), so no copy is needed.
			Read( *entry );
			{
				std::lock_guard<std::mutex> lock( mutex );
				entry->done = true;
			}
			workDone.notify_all();
		}
	}

	static idLevelImagePrefetch *active;
	std::vector<levelImagePrefetchEntry_t> entries;
	std::vector<std::thread> workers;
	std::deque<levelImagePrefetchEntry_t *> queue;
	std::mutex mutex;
	std::condition_variable workReady;
	std::condition_variable workDone;
	bool stopping = false;
	int current = -1;
	int nextToOpen = 0;
	int64 outstandingBytes = 0;
	int taken = 0;
	int settledCount = 0;
	int earlyAdoptedCount = 0;
};

idLevelImagePrefetch *idLevelImagePrefetch::active = NULL;

} // namespace

/*
=======================
R_QsortImageName

=======================
*/
static int R_QsortImageName( const void* a, const void* b ) {
	const sortedImage_t	*ea, *eb;

	ea = (sortedImage_t *)a;
	eb = (sortedImage_t *)b;

	const int nameCompare = idStr::Icmp( ea->image->GetName(), eb->image->GetName() );
	if ( nameCompare != 0 ) {
		return nameCompare;
	}
	return ea->index - eb->index;
}

/*
===============
R_ListImages_f
===============
*/
void R_ListImages_f( const idCmdArgs &args ) {
	int		i;
	int64	partialSize;
	idImage	*image;
	int64	totalSize;	// 64-bit: a texture pack passes 2 GiB long before the list ends
	int		count = 0;
	bool	uncompressedOnly = false;
	bool	unloaded = false;
	bool	failed = false;
	bool	sorted = false;
	bool	duplicated = false;
	bool	overSized = false;
	bool	sortByName = false;

	if ( args.Argc() == 1 ) {

	} else if ( args.Argc() == 2 ) {
		if ( idStr::Icmp( args.Argv( 1 ), "uncompressed" ) == 0 ) {
			uncompressedOnly = true;
		} else if ( idStr::Icmp( args.Argv( 1 ), "sorted" ) == 0 ) {
			sorted = true;
		} else if ( idStr::Icmp( args.Argv( 1 ), "namesort" ) == 0 ) {
			sortByName = true;
		} else if ( idStr::Icmp( args.Argv( 1 ), "unloaded" ) == 0 ) {
			unloaded = true;
		} else if ( idStr::Icmp( args.Argv( 1 ), "duplicated" ) == 0 ) {
			duplicated = true;
		} else if ( idStr::Icmp( args.Argv( 1 ), "oversized" ) == 0 ) {
			sorted = true;
			overSized = true;
		} else {
			failed = true;
		}
	} else {
		failed = true;
	}

	if ( failed ) {
		common->Printf( "usage: listImages [ sorted | namesort | uncompressed | unloaded | duplicated | oversized ]\n" );
		return;
	}

	const char *header = "       -w-- -h-- filt -fmt-- wrap  use  size --name-------\n";
	common->Printf( "\n%s", header );

	totalSize = 0;

	idList<sortedImage_t> sortedImages;
	sortedImage_t *sortedArray = NULL;
	if ( sorted || sortByName ) {
		sortedImages.SetNum( globalImages->images.Num() );
		sortedArray = sortedImages.Ptr();
	}

	for ( i = 0 ; i < globalImages->images.Num() ; i++ ) {
		image = globalImages->images[ i ];

		if ( uncompressedOnly ) {
			if ( image->IsCompressed() ) {
				continue;
			}
		}
		if ( unloaded == image->IsLoaded() ) {
			continue;
		}

		// only print duplicates (from mismatched wrap / clamp, etc)
		if ( duplicated ) {
			int j;
			for ( j = i+1 ; j < globalImages->images.Num() ; j++ ) {
				if ( idStr::Icmp( image->GetName(), globalImages->images[ j ]->GetName() ) == 0 ) {
					break;
				}
			}
			if ( j == globalImages->images.Num() ) {
				continue;
			}
		}

		if ( sorted || sortByName ) {
			sortedArray[count].image = image;
			sortedArray[count].size = image->StorageSize();
			sortedArray[count].index = i;
		} else {
			common->Printf( "%4i:",	i );
			image->Print();
		}
		totalSize += image->StorageSize();
		count++;
	}

	if ( sorted || sortByName ) {
		if ( sortByName) {
			qsort( sortedArray, count, sizeof( sortedImage_t ), R_QsortImageName );
		} else {
			qsort( sortedArray, count, sizeof( sortedImage_t ), R_QsortImageSizes );
		}
		partialSize = 0;
		for ( i = 0 ; i < count ; i++ ) {
			common->Printf( "%4i:",	sortedArray[i].index );
			sortedArray[i].image->Print();
			partialSize += sortedArray[i].image->StorageSize();
			if ( ( (i+1) % 10 ) == 0 ) {
				common->Printf( "-------- %5.1f of %5.1f megs --------\n", 
					partialSize / (1024*1024.0), totalSize / (1024*1024.0) );
			}
		}
	}

	common->Printf( "%s", header );
	common->Printf( " %i images (%i total)\n", count, globalImages->images.Num() );
	common->Printf( " %5.1f total megabytes of images\n\n\n", totalSize / (1024*1024.0) );
}

/*
==============
AllocImage

Allocates an idImage, adds it to the list,
copies the name, and adds it to the hash chain.
==============
*/
// Name-only lookups may overlap backend scratch-image creation. Mutating
// callers join before taking this lock, so no waiter can hold it against the
// worker it is collecting. Nothing under it raises an error or prints: a
// main-thread error stops the session before it unwinds, and that stop, like
// a print that refreshes the screen, looks images up again on this thread.
static std::mutex imageRegistryMutex;

idImage *idImageManager::AllocImage( const char *name ) {
	if (strlen(name) >= MAX_IMAGE_NAME ) {
		common->Error ("idImageManager::AllocImage: \"%s\" is too long\n", name);
	}

	// the image list and hash are read by a frame on the render thread
	R_RenderThread_Sync( "image" );
	std::lock_guard<std::mutex> registryLock( imageRegistryMutex );

	int hash = idStr( name ).FileNameHash();

	idImage * image = new idImage( name );

	imageHash.Add( hash, images.Append( image ) );

	return image;
}

/*
==============
AllocStandaloneImage

Allocates an idImage,does not add it to the list or hash chain

==============
*/
idImage *idImageManager::AllocStandaloneImage( const char *name ) {
	if (strlen(name) >= MAX_IMAGE_NAME ) {
		common->Error ("idImageManager::AllocImage: \"%s\" is too long\n", name);
	}

	idImage * image = new idImage( name );

	return image;
}

/*
==================
ImageFromFunction

Images that are procedurally generated are allways specified
with a callback which must work at any time, allowing the OpenGL
system to be completely regenerated if needed.
==================
*/
idImage *idImageManager::ImageFromFunction( const char *_name, void (*generatorFunction)( idImage *image ) ) {
	if ( !_name || !_name[0] ) {
		return globalImages->defaultImage;
	}

	// strip any .tga file extensions from anywhere in the _name
	idStr name = _name;
	name.Replace( ".tga", "" );
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );

	// see if the image already exists without joining the render thread
	int hash = name.FileNameHash();
	idImage *existing = NULL;
	{
		std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
		for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
			if ( name.Icmp( images[i]->GetName() ) == 0 ) {
				existing = images[i];
				break;
			}
		}
	}
	if ( existing != NULL ) {
		if ( existing->generatorFunction != generatorFunction ) {
			common->DPrintf( "WARNING: reused image %s with mixed generators\n", name.c_str() );
		}
		return existing;
	}

	R_RenderThread_Sync( "image registry" );

	for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
		idImage * image = images[i];
		if ( name.Icmp( image->GetName() ) == 0 ) {
			if ( image->generatorFunction != generatorFunction ) {
				common->DPrintf( "WARNING: reused image %s with mixed generators\n", name.c_str() );
			}
			return image;
		}
	}

	// create the image and issue the callback
	idImage	* image = AllocImage( name );

	image->generatorFunction = generatorFunction;

	// check for precompressed, load is from the front end
	image->referencedOutsideLevelLoad = true;
	image->ActuallyLoadImage( false );

	return image;
}


/*
===============
GetImageWithParameters
==============
*/
idImage	*idImageManager::GetImageWithParameters( const char *_name, textureFilter_t filter, textureRepeat_t repeat, textureUsage_t usage, cubeFiles_t cubeMap, bool allowDownSize, unsigned int flags ) const {
	if ( !_name || !_name[0] || idStr::Icmp( _name, "default" ) == 0 || idStr::Icmp( _name, "_default" ) == 0 ) {
		declManager->MediaPrint( "DEFAULTED\n" );
		return globalImages->defaultImage;
	}
	usage = R_ImageUsageForName( _name, usage );
	// strip any .tga file extensions from anywhere in the _name, including image program parameters
	idStr name = _name;
	name.Replace( ".tga", "" );
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );
	allowDownSize = R_AllowImageDownSizeForName( name.c_str(), allowDownSize );
	int hash = name.FileNameHash();
	bool cubeMapConflict = false;
	for ( int attempt = 0; attempt < 2; ++attempt ) {
		{
			std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
			for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
				idImage	* image = images[i];
				if ( name.Icmp( image->GetName() ) == 0 ) {
					// the built in's, like _white and _flat always match the other options
					if ( name[0] == '_' ) {
						return image;
					}
					if ( image->cubeFiles != cubeMap ) {
						// raised below, once the registry lock is released
						cubeMapConflict = true;
						break;
					}
					if ( image->filter != filter || image->repeat != repeat ) {
						// we might want to have the system reset these parameters on every bind and
						// share the image data
						continue;
					}
					if ( image->usage != usage || image->allowDownSize != allowDownSize || image->flags != flags ) {
						// If an image is used differently then we need 2 copies of it because usage affects the way it's compressed and swizzled
						continue;
					}
					return image;
				}
			}
		}
		if ( cubeMapConflict ) {
			break;
		}
		if ( attempt == 0 && R_RenderThread_InFlight() ) {
			R_RenderThread_Sync( "image registry" );
			continue;
		}
		break;
	}
	if ( cubeMapConflict ) {
		common->Error( "Image '%s' has been referenced with conflicting cube map states", _name );
	}
	return NULL;
}
/*
===============
ImageFromFile

Finds or loads the given image, always returning a valid image pointer.
Loading of the image may be deferred for dynamic loading.
==============
*/
idImage	*idImageManager::ImageFromFile( const char *_name, textureFilter_t filter, 
						 textureRepeat_t repeat, textureUsage_t usage, cubeFiles_t cubeMap, bool allowDownSize, unsigned int flags ) {
	if ( !_name || !_name[0] || idStr::Icmp( _name, "default" ) == 0 || idStr::Icmp( _name, "_default" ) == 0 ) {
		declManager->MediaPrint( "DEFAULTED\n" );
		return globalImages->defaultImage;
	}
	usage = R_ImageUsageForName( _name, usage );
	fileSystem->RecordLevelLoadResource( LEVEL_LOAD_RESOURCE_IMAGE, _name,
		va( "filter=%d;repeat=%d;usage=%d;cube=%d;downsize=%d;flags=%u",
			static_cast<int>( filter ), static_cast<int>( repeat ),
			static_cast<int>( usage ), static_cast<int>( cubeMap ),
			allowDownSize ? 1 : 0, flags ), 0, 1 );

	// strip any .tga file extensions from anywhere in the _name, including image program parameters
	idStr name = _name;
	name.Replace( ".tga", "" );
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );
	allowDownSize = R_AllowImageDownSizeForName( name.c_str(), allowDownSize );

	//
	// Fast read-only lookup under imageRegistryMutex so warm cache hits avoid
	// stalling the opt-in render thread before checking the hash table.
	//
	int hash = name.FileNameHash();
	idImage *fastHitImage = NULL;
	bool newlyReferencedInLevel = false;
	{
		std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
		for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
			idImage	* image = images[i];
			if ( name.Icmp( image->GetName() ) == 0 ) {
				if ( name[0] == '_' ) {
					return image;
				}
				if ( image->cubeFiles != cubeMap ) {
					// the unlocked lookup below raises the error
					break;
				}
				if ( image->filter != filter || image->repeat != repeat ) {
					continue;
				}
				if ( image->usage != usage || image->flags != flags ) {
					continue;
				}
				const bool mergedAllowDownSize = image->allowDownSize && allowDownSize;
				const bool allowDownSizeChanged = image->allowDownSize != mergedAllowDownSize;
				const bool needsLoad = ( !insideLevelLoad || preloadingMapImages ) && ( !image->IsLoaded() || allowDownSizeChanged );
				if ( !allowDownSizeChanged && !needsLoad ) {
					newlyReferencedInLevel = !image->levelLoadReferenced;
					image->levelLoadReferenced = true;
					if ( image->retainedInLru ) {
						image->retainedInLru = false;
						textureLruHits++;
						currentLevelTextureLruHits++;
					}
					fastHitImage = image;
				}
				break;
			}
		}
	}
	if ( fastHitImage != NULL ) {
		if ( newlyReferencedInLevel && insideLevelLoad && !preloadingMapImages && earlyLevelImagePrefetch.IsActive() && !fastHitImage->IsLoaded() ) {
			earlyLevelImagePrefetch.EnqueueImage( fastHitImage );
		}
		return fastHitImage;
	}

	R_RenderThread_Sync( "image registry" );

	//
	// see if the image is already loaded, unless we
	// are in a reloadImages call
	//
	for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
		idImage	* image = images[i];
		if ( name.Icmp( image->GetName() ) == 0 ) {
			// the built in's, like _white and _flat always match the other options
			if ( name[0] == '_' ) {
				return image;
			}
			if ( image->cubeFiles != cubeMap ) {
				common->Error( "Image '%s' has been referenced with conflicting cube map states", _name );
			}

			if ( image->filter != filter || image->repeat != repeat ) {
				// we might want to have the system reset these parameters on every bind and
				// share the image data
				continue;
			}
			if ( image->usage != usage || image->flags != flags ) {
				// If an image is used differently then we need 2 copies of it because usage affects the way it's compressed and swizzled
				continue;
			}

			const bool mergedAllowDownSize = image->allowDownSize && allowDownSize;
			const bool allowDownSizeChanged = image->allowDownSize != mergedAllowDownSize;
			if ( allowDownSizeChanged && !R_ImagePolicyContentMutation() ) return image;
			image->allowDownSize = mergedAllowDownSize;
			image->usage = usage;
			image->levelLoadReferenced = true;
			if ( image->retainedInLru ) {
				image->retainedInLru = false;
				textureLruHits++;
				currentLevelTextureLruHits++;
			}

			if ( ( !insideLevelLoad  || preloadingMapImages ) && ( !image->IsLoaded() || allowDownSizeChanged ) ) {
				if ( !insideLevelLoad && !preloadingMapImages ) {
					image->referencedOutsideLevelLoad = true;
				}
				image->ActuallyLoadImage( false );	// load is from front end
				declManager->MediaPrint( "%ix%i %s (reload for mixed referneces)\n", image->GetUploadWidth(), image->GetUploadHeight(), image->GetName() );
			} else if ( insideLevelLoad && !preloadingMapImages && allowDownSizeChanged && image->IsLoaded() && !image->referencedOutsideLevelLoad ) {
				image->ClearResidencyTracking();
				image->PurgeImage();
				if ( earlyLevelImagePrefetch.IsActive() ) {
					earlyLevelImagePrefetch.EnqueueImage( image );
				}
			} else if ( insideLevelLoad && !preloadingMapImages && earlyLevelImagePrefetch.IsActive() && !image->IsLoaded() ) {
				earlyLevelImagePrefetch.EnqueueImage( image );
			}
			return image;
		}
	}

	//
	// create a new image
	//
	idImage	* image = AllocImage( name );
	image->cubeFiles = cubeMap;
	image->usage = usage;
	image->filter = filter;
	image->repeat = repeat;
	image->allowDownSize = allowDownSize;
	image->flags = flags;

	image->levelLoadReferenced = true;

	// load it if we aren't in a level preload
	if ( !insideLevelLoad || preloadingMapImages ) {
		image->referencedOutsideLevelLoad = ( !insideLevelLoad && !preloadingMapImages );
		image->ActuallyLoadImage( false );	// load is from front end
		declManager->MediaPrint( "%ix%i %s\n", image->GetUploadWidth(), image->GetUploadHeight(), image->GetName() );
	} else {
		declManager->MediaPrint( "%s\n", image->GetName() );
		if ( earlyLevelImagePrefetch.IsActive() ) {
			earlyLevelImagePrefetch.EnqueueImage( image );
		}
	}

	return image;
}

/*
===============
ImageHandleDeferred

Returns an image handle without forcing file IO or level-load residency.
The texture can then be streamed in lazily on first bind.
===============
*/
idImage *idImageManager::ImageHandleDeferred( const char *_name, textureFilter_t filter,
						 textureRepeat_t repeat, textureUsage_t usage, cubeFiles_t cubeMap, bool allowDownSize, unsigned int flags ) {
	if ( !_name || !_name[0] || idStr::Icmp( _name, "default" ) == 0 || idStr::Icmp( _name, "_default" ) == 0 ) {
		declManager->MediaPrint( "DEFAULTED\n" );
		return globalImages->defaultImage;
	}
	usage = R_ImageUsageForName( _name, usage );

	idStr name = _name;
	name.Replace( ".tga", "" );
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );
	allowDownSize = R_AllowImageDownSizeForName( name.c_str(), allowDownSize );

	int hash = name.FileNameHash();
	{
		std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
		for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
			idImage *image = images[i];
			if ( name.Icmp( image->GetName() ) == 0 ) {
				if ( name[0] == '_' ) {
					return image;
				}
				if ( image->cubeFiles != cubeMap ) {
					// the unlocked lookup below raises the error
					break;
				}
				if ( image->filter != filter || image->repeat != repeat ) {
					continue;
				}
				if ( image->usage != usage || image->flags != flags ) {
					continue;
				}
				const bool mergedAllowDownSize = image->allowDownSize && allowDownSize;
				if ( image->allowDownSize == mergedAllowDownSize ) {
					return image;
				}
				break;
			}
		}
	}

	R_RenderThread_Sync( "image registry" );

	for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
		idImage *image = images[i];
		if ( name.Icmp( image->GetName() ) == 0 ) {
			if ( name[0] == '_' ) {
				return image;
			}
			if ( image->cubeFiles != cubeMap ) {
				common->Error( "Image '%s' has been referenced with conflicting cube map states", _name );
			}
			if ( image->filter != filter || image->repeat != repeat ) {
				continue;
			}
			if ( image->usage != usage || image->flags != flags ) {
				continue;
			}
			const bool mergedAllowDownSize = image->allowDownSize && allowDownSize;
			if ( image->allowDownSize != mergedAllowDownSize && !R_ImagePolicyContentMutation() ) return image;
			image->allowDownSize = mergedAllowDownSize;
			return image;
		}
	}

	idImage *image = AllocImage( name );
	image->cubeFiles = cubeMap;
	image->usage = usage;
	image->filter = filter;
	image->repeat = repeat;
	image->allowDownSize = allowDownSize;
	image->flags = flags;
	return image;
}

/*
========================
idImageManager::ScratchImage
========================
*/
idImage * idImageManager::ScratchImage( const char *_name, idImageOpts *imgOpts, textureFilter_t filter, textureRepeat_t repeat, textureUsage_t usage ) {
	if ( !_name || !_name[0] ) {
		idLib::FatalError( "idImageManager::ScratchImage called with empty name" );
	}

	if ( imgOpts == NULL ) {
		idLib::FatalError( "idImageManager::ScratchImage called with NULL imgOpts" );
	}

	idStr name = _name;
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );

	// clamp is the only repeat mode that makes sense for cube maps, but
	// some platforms let them stay in repeat mode and get border seam issues
	if ( imgOpts->textureType == TT_CUBIC && repeat != TR_CLAMP ) {
		repeat = TR_CLAMP;
	}

	// Fast read-only lookup under imageRegistryMutex so warm scratch-image
	// lookups avoid stalling the opt-in render thread when already allocated
	// with matching options and sampler state.
	int hash = name.FileNameHash();
	{
		std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
		for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
			idImage *image = images[i];
			if ( name.Icmp( image->GetName() ) == 0 ) {
				if ( image->scratchImage && image->usage == usage && image->IsLoaded()
						&& image->GetFilter() == filter && image->GetRepeat() == repeat ) {
					idImageOpts wanted = *imgOpts;
					if ( image->scratchRequestedSamples == imgOpts->numMSAASamples ) {
						wanted.numMSAASamples = image->GetOpts().numMSAASamples;
					}
					if ( image->GetOpts() == wanted ) {
						image->levelLoadReferenced = true;
						image->referencedOutsideLevelLoad = true;
						return image;
					}
				}
				break;
			}
		}
	}

	R_RenderThread_Sync( "image registry" );

	//
	// see if the image is already loaded, unless we
	// are in a reloadImages call
	//
	idImage *existing = NULL;
	{
		std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
		for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
			idImage	* image = images[i];
			if ( name.Icmp( image->GetName() ) == 0 ) {
				existing = image;
				break;
			}
		}
	}
	if ( existing != NULL ) {
		idImage *image = existing;
		if ( ( !image->scratchImage || image->usage != usage ) && !R_ImagePolicyContentMutation() ) return image;
		image->scratchImage = true;
		image->usage = usage;
		image->levelLoadReferenced = true;
		image->referencedOutsideLevelLoad = true;

		// AllocImage may keep fewer samples than it was asked for: the
		// device's limit, or none where multisample textures are missing.
		// The image then never equals the request, and every call (two
		// images a view, every frame) reallocated it and warned. A repeat
		// of the request that made the image is satisfied by what it got.
		idImageOpts wanted = *imgOpts;
		if ( image->scratchRequestedSamples == imgOpts->numMSAASamples ) {
			wanted.numMSAASamples = image->GetOpts().numMSAASamples;
		}
		if ( image->GetFilter() != filter || image->GetRepeat() != repeat || !( image->GetOpts() == wanted ) || !image->IsLoaded() ) {
			image->AllocImage( *imgOpts, filter, repeat );
			image->scratchRequestedSamples = imgOpts->numMSAASamples;
		}
		return image;
	}

	//
	// create a new image
	//
	idImage* newImage = AllocImage( name );
	if ( newImage != NULL ) {
		newImage->scratchImage = true;
		newImage->usage = usage;
		newImage->levelLoadReferenced = true;
		newImage->referencedOutsideLevelLoad = true;
		newImage->AllocImage( *imgOpts, filter, repeat );
		newImage->scratchRequestedSamples = imgOpts->numMSAASamples;
	}
	return newImage;
}

/*
===============
idImageManager::GetImage
===============
*/
idImage *idImageManager::GetImage( const char *_name ) const {
	if ( !_name || !_name[0] || idStr::Icmp( _name, "default" ) == 0 || idStr::Icmp( _name, "_default" ) == 0 ) {
		declManager->MediaPrint( "DEFAULTED\n" );
		return globalImages->defaultImage;
	}

	// strip any .tga file extensions from anywhere in the _name, including image program parameters
	idStr name = _name;
	name.Replace( ".tga", "" );
	name.BackSlashesToSlashes();
	R_NormalizeInternalImageName( name );

	//
	// look in loaded images
	//
	int hash = name.FileNameHash();
	std::lock_guard<std::mutex> registryLock( imageRegistryMutex );
	for ( int i = imageHash.First( hash ); i != -1; i = imageHash.Next( i ) ) {
		idImage * image = images[i];
		if ( name.Icmp( image->GetName() ) == 0 ) {
			return image;
		}
	}

	return NULL;
}

static void R_StopImageDecodeWorkers();

/*
===============
PurgeAllImages
===============
*/
void idImageManager::PurgeAllImages() {
	R_RenderThread_Sync( "image registry" );
	earlyLevelImagePrefetch.Abort();
	ClearMipStreaming();
	// the reload after a purge rebuilds every image under the settings in effect
	ClearReductionReloads();
	R_StopImageDecodeWorkers();
	int		i;
	idImage	*image;

	for ( i = 0; i < images.Num() ; i++ ) {
		image = images[i];
		image->ClearResidencyTracking();
		image->PurgeImage();
	}
}

/*
===============
ReloadImages
===============
*/
void idImageManager::ReloadImages( bool all, bool fileBackedOnly ) {
	if ( !R_ImagePolicyOperationAllowed() ) return;
	R_RenderThread_Sync( "image registry" );
	// a reload exists to observe files dropped since the last level load;
	// never let it consult (or leave behind) memoized probe results
	R_SetDDSProbeCacheActive( false );

	for ( int i = 0 ; i < globalImages->images.Num() ; i++ ) {
		idImage *image = globalImages->images[ i ];
		if ( image == NULL ) {
			continue;
		}
		// Scratch pages and render targets are authored in memory, so there is
		// nothing on disk to rebuild them from. idImage::Reload answers a
		// persistent image by reallocating it with no data, which is correct
		// after a device loss and destructive at any other time.
		if ( fileBackedOnly && R_IsMutableRenderImage( image ) ) {
			continue;
		}
		if ( R_ImagePolicyShouldReload( image ) ) image->Reload( all );
	}
#ifdef OPENQ4_RENDERER_VK_MODULE
	extern void VK_RayTracing_OnImagesReloaded( void );
	VK_RayTracing_OnImagesReloaded();
#endif
}

/*
===============
ReloadGeneratedCacheImages

A generated image cache entry is checked against its source only by a stamp
anyone can copy, so nothing it put on the GPU before a pure lock may stay there
afterwards. Called with the lock already in place: the directory gate then
refuses every generated/images read, and the forced reload derives each image
from the pure paks (and rewrites its cache entry).

Expanded loading backgrounds that builds until 9 November 2026 published under
fs_savepath (guis/assets/generated/loadscreens/, FS_IsGeneratedLoadscreenPath)
are derived data with no source in any pak, and the lock refuses those files
too. One a stray reference loaded is purged rather than reloaded; should
anything bind it again, its load is refused and the image defaults. The
session's own wide loading screen is an in-memory scratch image
(_expandedLoadingBackground_<w>x<h>), composed from reads the lock admits, and
is left alone.
===============
*/
static bool R_IsGeneratedLoadscreenImage( const char *name ) {
	static const char prefix[] = "guis/assets/generated/loadscreens/";
	return name != NULL && idStr::Icmpn( name, prefix, static_cast<int>( sizeof( prefix ) - 1 ) ) == 0;
}

bool idImageManager::ReloadGeneratedCacheImages() {
	if ( !R_ImagePolicyOperationAllowed() ) {
		return false;
	}
	R_RenderThread_Sync( "image registry" );
	earlyLevelImagePrefetch.Abort();
	ClearMipStreaming();
	EvictRetainedLruImages( "pure lock" );
	R_EvictRetainedLruModels( "pure lock" );
	// the memoized source probes predate the lock
	R_SetDDSProbeCacheActive( false );

	int reloaded = 0;
	int purged = 0;
	int failed = 0;
	for ( int i = 0; i < images.Num(); i++ ) {
		idImage *image = images[ i ];
		if ( image != NULL && image->IsLoaded() && R_IsGeneratedLoadscreenImage( image->GetName() ) ) {
			image->PurgeImage();
			if ( image->IsLoaded() ) {
				common->Warning( "Could not evict loading background %s", image->GetName() );
				failed++;
			} else {
				purged++;
			}
			continue;
		}
		if ( image == NULL || !image->HoldsGeneratedCacheContent() ) {
			continue;
		}
		image->Reload( true );
		if ( image->HoldsGeneratedCacheContent() ) {
			common->Warning( "Could not reload cached image %s from its source", image->GetName() );
			failed++;
		} else {
			reloaded++;
		}
	}
	common->Printf( "Reloaded %d cached image%s from pure content%s%s\n", reloaded, reloaded == 1 ? "" : "s",
		purged ? va( "; evicted %d loading background%s", purged, purged == 1 ? "" : "s" ) : "",
		failed ? va( "; %d could not be reloaded", failed ) : "" );
	return failed == 0;
}

/*
===============
R_CombineCubeImages_f

Used to combine animations of six separate tga files into
a serials of 6x taller tga files, for preparation to roq compress
===============
*/
void R_CombineCubeImages_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "usage: combineCubeImages <baseName>\n" );
		common->Printf( " combines basename[1-6][0001-9999].tga to basenameCM[0001-9999].tga\n" );
		common->Printf( " 1: forward 2:right 3:back 4:left 5:up 6:down\n" );
		return;
	}

	idStr	baseName = args.Argv( 1 );
	common->SetRefreshOnPrint( true );

	for ( int frameNum = 1 ; frameNum < 10000 ; frameNum++ ) {
		idStr	filename;
		byte	*pics[6];
		int		width = 0, height = 0;
		int		side;
		int		orderRemap[6] = { 1,3,4,2,5,6 };
		for ( side = 0 ; side < 6 ; side++ ) {
			char suffix[32];
			idStr::snPrintf( suffix, sizeof( suffix ), "%i%04i.tga", orderRemap[side], frameNum );
			filename = baseName;
			filename += suffix;

			common->Printf( "reading %s\n", filename.c_str() );
			R_LoadImage( filename.c_str(), &pics[side], &width, &height, NULL, true );

			if ( !pics[side] ) {
				common->Printf( "not found.\n" );
				break;
			}

			// convert from "camera" images to native cube map images
			switch( side ) {
			case 0:	// forward
				R_RotatePic( pics[side], width);
				break;
			case 1:	// back
				R_RotatePic( pics[side], width);
				R_HorizontalFlip( pics[side], width, height );
				R_VerticalFlip( pics[side], width, height );
				break;
			case 2:	// left
				R_VerticalFlip( pics[side], width, height );
				break;
			case 3:	// right
				R_HorizontalFlip( pics[side], width, height );
				break;
			case 4:	// up
				R_RotatePic( pics[side], width);
				break;
			case 5: // down
				R_RotatePic( pics[side], width);
				break;
			}
		}

		if ( side != 6 ) {
			for ( int i = 0 ; i < side ; i++ ) {
				Mem_Free( pics[i] );
			}
			break;
		}

		if ( width <= 0 || height <= 0 || height > idMath::INT_MAX / 6 ) {
			common->Warning( "combineCubeImages: invalid image dimensions %dx%d", width, height );
			for ( int i = 0 ; i < 6 ; i++ ) {
				Mem_Free( pics[i] );
			}
			break;
		}
		const int combinedHeight = height * 6;
		if ( width > idMath::INT_MAX / combinedHeight || width * combinedHeight > idMath::INT_MAX / 4 ) {
			common->Warning( "combineCubeImages: image dimensions are too large %dx%d", width, height );
			for ( int i = 0 ; i < 6 ; i++ ) {
				Mem_Free( pics[i] );
			}
			break;
		}

		const int combinedBytes = width * combinedHeight * 4;
		idTempArray<byte> buf( combinedBytes );
		byte	*combined = (byte *)buf.Ptr();
		for (  side = 0 ; side < 6 ; side++ ) {
			memcpy( combined+width*height*4*side, pics[side], width*height*4 );
			Mem_Free( pics[side] );
		}
		char suffix[32];
		idStr::snPrintf( suffix, sizeof( suffix ), "CM%04i.tga", frameNum );
		filename = baseName;
		filename += suffix;

		common->Printf( "writing %s\n", filename.c_str() );
		R_WriteTGA( filename.c_str(), combined, width, combinedHeight );
	}
	common->SetRefreshOnPrint( false );
}

/*
===============
UnbindAll
===============
*/
void idImageManager::UnbindAll() {
	int oldTMU = backEnd.glState.currenttmu;
	for ( int i = 1; i < MAX_MULTITEXTURE_UNITS; ++i ) {
		GL_SelectTextureNoClient(i);
		BindNull();
	}
	GL_SelectTextureNoClient( oldTMU );
}

/*
===============
BindNull
===============
*/
void idImageManager::BindNull() {
	tmu_t* tmu;
	if ( backEnd.glState.currenttmu < 0 || backEnd.glState.currenttmu >= MAX_MULTITEXTURE_UNITS ) {
		common->Warning( "idImageManager::BindNull: invalid tracked texture unit %d", backEnd.glState.currenttmu );
		return;
	}

	tmu = &backEnd.glState.tmu[backEnd.glState.currenttmu];

	RB_LogComment("BindNull()\n");
	const bool fixedFunctionTextureTargets =
		glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES &&
		glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_CORE;
	if ( tmu->textureType == TT_CUBIC ) {
		if ( fixedFunctionTextureTargets ) {
			glDisable( GL_TEXTURE_CUBE_MAP_EXT );
		} else {
			R_GLStateCache().BindTexture( backEnd.glState.currenttmu, GL_TEXTURE_CUBE_MAP_EXT, 0 );
		}
		tmu->currentCubeMap = -1;
	}
	else if ( tmu->textureType == TT_2D ) {
		if ( fixedFunctionTextureTargets ) {
			glDisable( GL_TEXTURE_2D );
		} else {
			R_GLStateCache().BindTexture( backEnd.glState.currenttmu, GL_TEXTURE_2D, 0 );
		}
		tmu->current2DMap = -1;
	}
	tmu->textureType = TT_DISABLED;

}

/*
===============
R_TestLayeredImages_f

testLayeredImages: builds volumes (TT_3D) and 2D texture arrays (TT_2D_ARRAY)
in several formats and sizes, uploads a known pattern to every slice or layer
of every level and reads each level back from the GPU unconverted
(idImage::ReadLevelBytes), on whichever renderer is running. A volume's depth
halves with its levels, an array's layers do not; odd and non-power-of-two
sizes check the level arithmetic. A block-format volume is tried only where
the renderer can hold one (R_ImageFormatAllowedInVolume).
===============
*/
static void R_TestLayeredImages_f( const idCmdArgs &args ) {
	struct layeredCase_t {
		const char *		name;
		textureType_t		type;
		textureFormat_t		format;
		int					width, height, depth, levels;
	};
	static const layeredCase_t cases[] = {
		{ "volume RGBA8 8x8x8, 4 levels",		TT_3D,			FMT_RGBA8,		8, 8, 8, 4 },
		{ "volume LUM8 6x5x3",					TT_3D,			FMT_LUM8,		6, 5, 3, 1 },
		{ "volume RGBA16F 4x4x4, 3 levels",		TT_3D,			FMT_RGBA16F,	4, 4, 4, 3 },
		{ "volume DXT1 8x8x4, 2 levels",		TT_3D,			FMT_DXT1,		8, 8, 4, 2 },
		{ "array RGBA8 8x8, 5 layers, 4 levels",	TT_2D_ARRAY,	FMT_RGBA8,		8, 8, 5, 4 },
		{ "array RGBA16F 7x3, 2 layers",		TT_2D_ARRAY,	FMT_RGBA16F,	7, 3, 2, 1 },
		{ "array DXT1 8x8, 3 layers, 2 levels",	TT_2D_ARRAY,	FMT_DXT1,		8, 8, 3, 2 },
	};
	int passed = 0, run = 0;
	for ( int c = 0; c < (int)( sizeof( cases ) / sizeof( cases[0] ) ); c++ ) {
		const layeredCase_t &test = cases[c];
		const int blockBytes = BytesPerBlockForFormat( test.format );
		if ( blockBytes > 0 && !ImageTools_GetCompressionCaps().textureCompressionAvailable ) {
			common->Printf( "testLayeredImages: %s: skipped, this renderer samples no S3TC\n", test.name );
			continue;
		}
		if ( test.type == TT_3D && !R_ImageFormatAllowedInVolume( test.format ) ) {
			common->Printf( "testLayeredImages: %s: skipped, this renderer holds no such volume\n", test.name );
			continue;
		}
		run++;
		idImageOpts opts;
		opts.textureType = test.type;
		opts.format = test.format;
		opts.width = test.width;
		opts.height = test.height;
		opts.depth = test.depth;
		opts.numLevels = test.levels;
		idImage *image = globalImages->ScratchImage( va( "_testLayeredImage%d", c ), &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
		if ( image == NULL || !image->IsLoaded() ) {
			common->Printf( "testLayeredImages: %s: FAILED, not allocated\n", test.name );
			continue;
		}
		int levelsSame = 0;
		for ( int level = 0; level < test.levels; level++ ) {
			const int w = Max( 1, test.width >> level ), h = Max( 1, test.height >> level );
			const int d = R_ImageLevelDepth( test.type, test.depth, level );
			const int sliceBytes = blockBytes > 0 ? ( ( w + 3 ) >> 2 ) * ( ( h + 3 ) >> 2 ) * blockBytes : w * h * BitsForFormat( test.format ) / 8;
			idList<byte> expected;
			expected.SetNum( sliceBytes * d );
			for ( int i = 0; i < expected.Num(); i++ ) {
				// distinct per level, slice and byte; RGBA16F bytes stay finite
				// halves (exponent below 31) so no driver canonicalises a NaN
				byte value = (byte)( i * 37 + level * 101 + ( i / sliceBytes ) * 53 + c * 11 );
				if ( test.format == FMT_RGBA16F && ( i & 1 ) ) {
					value &= 0x3f;
				}
				expected[i] = value;
			}
			for ( int z = 0; z < d; z++ ) {
				image->SubImageUpload( level, 0, 0, z, w, h, expected.Ptr() + z * sliceBytes );
			}
			idList<byte> gpu;
			const bool read = image->ReadLevelBytes( level, gpu );
			const bool same = read && gpu.Num() == expected.Num() && memcmp( gpu.Ptr(), expected.Ptr(), expected.Num() ) == 0;
			levelsSame += same ? 1 : 0;
			if ( !same ) {
				common->Printf( "  level %d (%dx%dx%d): %s\n", level, w, h, d,
					!read ? "no readback" : va( "%d bytes read, %d expected%s", gpu.Num(), expected.Num(), gpu.Num() == expected.Num() ? ", contents differ" : "" ) );
			}
		}
		image->PurgeImage();
		const bool ok = levelsSame == test.levels;
		passed += ok ? 1 : 0;
		common->Printf( "testLayeredImages: %s: %d of %d levels identical bit for bit, %s\n", test.name, levelsSame, test.levels, ok ? "passed" : "FAILED" );
	}
	common->Printf( "testLayeredImages: %d of %d cases passed%s\n", passed, run, passed == run ? "" : ", FAILED" );
}

/*
===============
Init
===============
*/
void idImageManager::Init() {
	R_ImagePolicyLifecycleChanged();

	images.Resize( 1024, 1024 );
	imageHash.ResizeIndex( 1024 );

	CreateIntrinsicImages();

	cmdSystem->AddCommand( "reloadImages", R_ReloadImages_f, CMD_FL_RENDERER, "reloads images" );
	cmdSystem->AddCommand( "listImages", R_ListImages_f, CMD_FL_RENDERER, "lists images" );
	cmdSystem->AddCommand( "listAssetResidency", R_ListAssetResidency_f, CMD_FL_RENDERER, "reports unified texture, model, and audio residency, LRU retention, and mip-streaming stats" );
	cmdSystem->AddCommand( "imageDDSSelfTest", R_ImageDDSSelfTest_f, CMD_FL_RENDERER, "validates DDS naming, BC7 and BC6H metadata handling and DXT3 decoding" );
	cmdSystem->AddCommand( "combineCubeImages", R_CombineCubeImages_f, CMD_FL_RENDERER, "combines six images for roq compression" );
	cmdSystem->AddCommand( "testLayeredImages", R_TestLayeredImages_f, CMD_FL_RENDERER, "uploads volumes and texture arrays and reads every level back from the GPU" );

	// swallow the born-modified state of the reduction cvars so the first
	// rendered frame does not reload every image for a change nobody made
	PrimeCvars();

	// should forceLoadImages be here?
}

/*
===============
Shutdown
===============
*/
void idImageManager::Shutdown() {
	R_ImagePolicyLifecycleChanged();
	earlyLevelImagePrefetch.Abort();
	ClearMipStreaming();
	ClearReductionReloads();
	R_StopImageDecodeWorkers();
	images.DeleteContents( true );
	imageHash.Clear();

}

/*
====================
idImageManager::BeginLevelLoad
Frees all images used by the previous level
====================
*/
void idImageManager::BeginLevelLoad() {
	R_ImagePolicyLifecycleChanged();
	R_RenderThread_Sync( "image registry" );
	insideLevelLoad = true;
	ClearMipStreaming();
	levelTransitionSeq++;
	currentLevelTextureLruHits = 0;

	// search paths are stable for the whole load, so DDS replacement probes
	// can be memoized until EndLevelLoad finishes LoadLevelImages
	R_SetDDSProbeCacheActive( true );
	imageLoadPhaseTimings.Clear();

	const bool pureLocked = fileSystem->GetOSMask() != -1 || cvarSystem->GetCVarBool( "fs_restrict" );
	const bool retainCrossLevel = com_levelLoadAssetRetentionMB.GetInteger() > 0
		&& !cvarSystem->GetCVarBool( "com_purgeAll" )
		&& !R_ImagePolicyActive()
		&& !pureLocked;

	for ( int i = 0 ; i < images.Num() ; i++ ) {
		idImage	*image = images[ i ];
		image->ClearUseCount();

		// generator function images are always kept around
		if ( image->generatorFunction || image->GetOpts().isPersistant ) {
			continue;
		}

		if ( !image->referencedOutsideLevelLoad && image->IsLoaded() ) {
			if ( retainCrossLevel ) {
				if ( image->levelLoadReferenced ) {
					image->lruTransitionSeq = levelTransitionSeq;
				}
				image->retainedInLru = true;
			} else {
				image->ClearResidencyTracking();
				image->PurgeImage();
			}
			//idLib::Printf( "purging %s\n", image->GetName() );
		} else {
			//idLib::Printf( "not purging %s\n", image->GetName() );
		}

		image->levelLoadReferenced = false;
	}
	earlyLevelImagePrefetch.StartEarly();
}


/*
====================
idImageManager::ExcludePreloadImage
====================
*/
bool idImageManager::ExcludePreloadImage( const char *name ) {
	idStr imgName = name;
	imgName.ToLower();
	if ( imgName.Find( "newfonts/", false ) >= 0 ) {
		return true;
	}
	if ( imgName.Find( "generated/swf/", false ) >= 0 ) {
		return true;
	}
	if ( imgName.Find( "/loadscreens/", false ) >= 0 ) {
		return true;
	}
	return false;
}

/*
===============
idImageManager::LoadLevelImages
===============
*/
// A renderer device that failed and waits for the restart its backend queued
// (a lost Vulkan device) presents nothing until then. A device that is simply
// not up yet (startup, a dedicated server) reports a pending or unavailable
// outcome instead of a failure.
static bool R_RendererDeviceAwaitsRestart() {
	renderDisplayPresentation_t presentation{};
	R_GetDisplayPresentation( &presentation );
	return presentation.available == 0 && presentation.outcome >= RDP_INIT_FAILED;
}

/*
===============
idImageManager::ReloadReductionChangedImages

Queues the resident file-backed images whose reduction key moved, in name
order; ContinueReductionReloads reloads them. Generated and persistent images
are built from no file and keep their content. Purged and never-loaded images
are left alone; they load under the new settings when they are next bound.

The reload is spread across frames because it blocked the frame it ran in:
1.4 s on OpenGL for the 318 normal maps of Air Defense 1, 4 to 7 s for every
texture. Until an image's turn it keeps its old pixels, which are complete and
valid, so a frame shows a mix of old and new sizes and never a missing
texture. The queue holds the images, not the change: each one is checked
again at its turn, so one loaded in the meantime (a level load, a bind, a
device restart) or brought back to its key by a second change is skipped, and
a second change before the queue drains simply builds a new queue.
Returns the number queued.

The level load's file prefetch is not used: right after a load the files sit
in the operating system's cache, and its worker threads made a 318-image reload
slower, 1.0 to 3.1 s against 1.3 to 1.5 s without them (OpenGL, Air Defense 1,
a busy machine).
===============
*/
// Vulkan stores an image that did not fit in video memory without its top
// levels. A reduction elsewhere may free the room for them, so such an image is
// reloaded by any reduction change, as every image was before.
static bool R_ImageHeldBelowRequest( idImage *image ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
	const vkImageEntry_t *entry = VK_Image_GetEntry( image->GetDeviceHandle() );
	return entry != NULL && entry->droppedLevels > 0;
#else
	(void)image;
	return false;
#endif
}

static double R_ReductionReloadClockMsec() {
	return std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

// Scratch pages and render targets are authored in memory, so there is nothing
// on disk to rebuild them from. idImage::Reload answers a persistent image by
// reallocating it with no data, which is correct after a device loss and
// destructive at any other time.
static bool R_ImageNeedsReductionReload( idImage *image ) {
	if ( image == NULL || !image->IsFileBacked() || R_IsMutableRenderImage( image ) || !image->IsLoaded() ) {
		return false;
	}
	if ( !R_ImagePolicyShouldReload( image ) ) {
		return false;
	}
	return image->ReductionInputsChanged() || R_ImageHeldBelowRequest( image );
}

// The one texture that took longest, for the completion line: a single texture
// larger than the frame budget sets the longest frame the reload can cost.
static idStr reductionSlowestName;
static double reductionSlowestMsec = 0.0;
// Where the reload's time went, from ActuallyLoadImage's phase accounting:
// probes, generated-cache reads, source reads and decoding (direct DDS reads
// included), and the GPU upload. Only the upload must stay on the renderer thread.
static imageLoadPhaseTimings_t reductionPhases;
// main-thread time by kind of step: loads finished inline, deferrals, publications
static double reductionInlineMsec = 0.0, reductionDeferMsec = 0.0, reductionPublishMsec = 0.0;
static imageLoadPhaseTimings_t reductionSlowestPhases;

static void R_AddPhaseDelta( imageLoadPhaseTimings_t &total, const imageLoadPhaseTimings_t &before,
		const imageLoadPhaseTimings_t &after ) {
	total.probeMsec += after.probeMsec - before.probeMsec;
	total.generatedMsec += after.generatedMsec - before.generatedMsec;
	total.decodeMsec += after.decodeMsec - before.decodeMsec;
	total.uploadMsec += after.uploadMsec - before.uploadMsec;
	total.probeCount += after.probeCount - before.probeCount;
	total.generatedCount += after.generatedCount - before.generatedCount;
	total.decodeCount += after.decodeCount - before.decodeCount;
	total.uploadCount += after.uploadCount - before.uploadCount;
}

/*
===============
idImageDecodeWorkers

The threads that run imageDecodeJob_t for the settings reload. Started when a
reload first defers a decode and stopped when its queue drains, at shutdown and
by PurgeAllImages, so no thread idles through play. A job holds no image
pointer; the main thread publishes or drops it. Each worker takes the main
thread's floating-point control word, so its resampling and compression round
as an inline decode would.
===============
*/
#if defined( _M_X64 ) || defined( _M_IX86 ) || defined( __x86_64__ ) || defined( __i386__ )
#include <xmmintrin.h>
#define OPENQ4_IMAGE_WORKER_MXCSR 1
#endif
#if defined( __linux__ )
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined( __APPLE__ )
#include <pthread.h>
#endif

// Below the main thread, which reads the files the decodes wait for. At equal
// priority two busy decoders on a loaded machine made the main thread's file
// lookups three to five times slower, which cost more than the decode saved.
static void R_LowerImageWorkerPriority() {
#if defined( _WIN32 )
	SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL );
#elif defined( __linux__ )
	setpriority( PRIO_PROCESS, static_cast<id_t>( syscall( SYS_gettid ) ), 10 );
#elif defined( __APPLE__ )
	pthread_set_qos_class_self_np( QOS_CLASS_UTILITY, 0 );
#endif
}

class idImageDecodeWorkers {
public:
	~idImageDecodeWorkers() {
		// Shutdown stops the workers. Joining from a static destructor can wait
		// on the loader lock while a module unloads, so a survivor is let go.
		for ( std::thread &worker : workers ) {
			if ( worker.joinable() ) {
				worker.detach();
			}
		}
	}

	void EnsureStarted( int count ) {
		if ( count <= 0 || static_cast<int>( workers.size() ) == count ) {
			return;
		}
		Stop();
#ifdef OPENQ4_IMAGE_WORKER_MXCSR
		controlWord = _mm_getcsr();
#endif
		stopping = false;
		for ( int i = 0; i < count; i++ ) {
			workers.emplace_back( &idImageDecodeWorkers::Work, this );
		}
	}

	void Submit( const std::shared_ptr<imageDecodeJob_t> &job ) {
		{
			std::lock_guard<std::mutex> lock( mutex );
			queue.push_back( job );
		}
		ready.notify_one();
	}

	// Blocks until the job is done. Only while the workers run.
	void WaitFor( const std::shared_ptr<imageDecodeJob_t> &job ) {
		std::unique_lock<std::mutex> lock( mutex );
		done.wait( lock, [&] { return job->state.load() == imageDecodeJob_t::DONE || workers.empty(); } );
	}

	// Drops queued jobs, lets the running ones finish and joins every worker.
	void Stop() {
		{
			std::lock_guard<std::mutex> lock( mutex );
			stopping = true;
			for ( const std::shared_ptr<imageDecodeJob_t> &job : queue ) {
				job->decoded = false;
				job->state.store( imageDecodeJob_t::DONE );
			}
			queue.clear();
		}
		ready.notify_all();
		for ( std::thread &worker : workers ) {
			if ( worker.joinable() ) {
				worker.join();
			}
		}
		workers.clear();
		done.notify_all();
	}

	bool Running() const { return !workers.empty(); }

private:
	void Work() {
#ifdef OPENQ4_IMAGE_WORKER_MXCSR
		_mm_setcsr( controlWord );
#endif
		R_LowerImageWorkerPriority();
		for ( ;; ) {
			std::shared_ptr<imageDecodeJob_t> job;
			{
				std::unique_lock<std::mutex> lock( mutex );
				ready.wait( lock, [this] { return stopping || !queue.empty(); } );
				if ( queue.empty() ) {
					return;
				}
				job = queue.front();
				queue.pop_front();
				job->state.store( imageDecodeJob_t::RUNNING );
			}
			R_RunImageDecodeJob( *job );
			{
				std::lock_guard<std::mutex> lock( mutex );
				job->state.store( imageDecodeJob_t::DONE );
			}
			done.notify_all();
		}
	}

	std::vector<std::thread>						workers;
	std::deque<std::shared_ptr<imageDecodeJob_t>>	queue;
	std::mutex										mutex;
	std::condition_variable							ready;
	std::condition_variable							done;
	bool											stopping = false;
	unsigned int									controlWord = 0;
};

static idImageDecodeWorkers imageDecodeWorkers;

static void R_StopImageDecodeWorkers() {
	imageDecodeWorkers.Stop();
}

struct reductionInFlight_t {
	idImage *							image;
	std::shared_ptr<imageDecodeJob_t>	job;
};
// Deferred images in the order they were deferred, published in the same order.
static std::deque<reductionInFlight_t> reductionInFlight;
// Recorded source bytes a deferral may hold at once, and deferrals per worker.
static const size_t REDUCTION_IN_FLIGHT_BYTES = size_t( 256 ) << 20;
static const int REDUCTION_IN_FLIGHT_PER_WORKER = 3;

static int R_ReductionWorkerCount() {
	const int requested = Max( 0, image_reloadWorkers.GetInteger() );
	if ( requested == 0 ) {
		return 0;
	}
	const unsigned int hardware = std::thread::hardware_concurrency();
	const int available = hardware > 1 ? static_cast<int>( hardware ) - 1 : 1;
	return Min( requested, available );
}

static size_t R_ReductionInFlightBytes() {
	size_t bytes = 0;
	for ( const reductionInFlight_t &entry : reductionInFlight ) {
		if ( entry.job->state.load() != imageDecodeJob_t::DONE ) {
			bytes += entry.job->tape.bytes;
		}
	}
	return bytes;
}

int idImageManager::PendingReductionReloads() const {
	return reductionReloads.Num() - reductionReloadNext + static_cast<int>( reductionInFlight.size() );
}

void idImageManager::ClearReductionReloads() {
	// a worker still running a dropped job finishes it into nothing
	reductionInFlight.clear();
	reductionSlowestName.Clear();
	reductionSlowestMsec = 0.0;
	reductionPhases.Clear();
	reductionSlowestPhases.Clear();
	reductionInlineMsec = reductionDeferMsec = reductionPublishMsec = 0.0;
	reductionReloads.Clear();
	reductionReloadNext = 0;
	reductionReloadStats = reductionReloadStats_t();
}

int idImageManager::ReloadReductionChangedImages() {
	if ( !R_ImagePolicyOperationAllowed() ) {
		return 0;
	}
	R_RenderThread_Sync( "image registry" );
	// a reload exists to observe the files in place now; never let it consult
	// (or leave behind) memoized probe results
	R_SetDDSProbeCacheActive( false );

	if ( PendingReductionReloads() > 0 ) {
		common->Printf( "Texture reduction changed again: %d queued textures are checked again\n", PendingReductionReloads() );
	}
	// The mip-stream queue is kept: a capped texture whose key did not move
	// still waits for its promotion, and one this change reloads in full is
	// skipped at its turn.
	ClearReductionReloads();
	idList<sortedImage_t> stale;
	int unaffected = 0;
	int evicted = 0;
	int64 evictedBytes = 0;
	for ( int i = 0; i < images.Num(); i++ ) {
		idImage *image = images[i];
		if ( R_ImageNeedsReductionReload( image ) ) {
			// Only the cross-level LRU pool holds it: nothing of this level binds
			// it, so it is purged rather than given this level's reload budget,
			// and loads under the new settings if it is bound again.
			if ( image->retainedInLru && !image->levelLoadReferenced && !image->referencedOutsideLevelLoad ) {
				evictedBytes += Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
				image->ClearResidencyTracking();
				image->PurgeImage();
				textureLruEvictions++;
				evicted++;
				continue;
			}
			sortedImage_t &entry = stale.Alloc();
			entry.image = image;
			entry.size = 0;
			entry.index = i;
		} else if ( image != NULL && image->IsFileBacked() && image->IsLoaded() && !R_IsMutableRenderImage( image ) ) {
			unaffected++;
		}
	}
	if ( evicted > 0 ) {
		common->DPrintf( "Texture LRU retention: evicted %d images (%.1f MiB) (texture reduction changed)\n",
			evicted, static_cast<double>( evictedBytes ) / ( 1024.0 * 1024.0 ) );
	}
	if ( stale.Num() > 1 ) {
		qsort( stale.Ptr(), stale.Num(), sizeof( sortedImage_t ), R_QsortImageName );
	}
	reductionReloads.SetNum( stale.Num() );
	for ( int i = 0; i < stale.Num(); i++ ) {
		reductionReloads[i] = stale[i].image;
	}
	reductionReloadStats.startMsec = R_ReductionReloadClockMsec();
	reductionReloadStats.unaffected = unaffected;
	common->Printf( "Texture reduction changed: %d textures to reload, %d unaffected\n", stale.Num(), unaffected );
	return stale.Num();
}

bool idImageManager::ContinueReductionReloads( double budgetMsec ) {
	if ( PendingReductionReloads() <= 0 ) {
		return false;
	}
	if ( !R_ImagePolicyOperationAllowed() ) {
		return true;
	}
	// a failed device reloads everything when it restarts
	if ( R_RendererDeviceAwaitsRestart() ) {
		common->Printf( "Texture reduction: %d queued textures left for the renderer restart\n", PendingReductionReloads() );
		ClearReductionReloads();
		imageDecodeWorkers.Stop();
		return false;
	}
	R_RenderThread_Sync( "image registry" );

	const bool finishing = budgetMsec <= 0.0;
	const int workerCount = R_ReductionWorkerCount();
	const size_t inFlightLimit = static_cast<size_t>( Max( 1, workerCount ) * REDUCTION_IN_FLIGHT_PER_WORKER );
	const double frameStart = R_ReductionReloadClockMsec();
	int workThisFrame = 0;
	const auto overBudget = [&]() {
		return workThisFrame > 0 && !finishing && R_ReductionReloadClockMsec() - frameStart >= budgetMsec;
	};
	// One step of main-thread work on one image, timed for the completion line.
	double lastStepMsec = 0.0;
	const auto timed = [&]( idImage *image, const auto &step ) {
		const double imageStart = R_ReductionReloadClockMsec();
		const imageLoadPhaseTimings_t phasesBefore = imageLoadPhaseTimings;
		step();
		const double imageMsec = R_ReductionReloadClockMsec() - imageStart;
		lastStepMsec = imageMsec;
		R_AddPhaseDelta( reductionPhases, phasesBefore, imageLoadPhaseTimings );
		if ( imageMsec > reductionSlowestMsec ) {
			reductionSlowestMsec = imageMsec;
			reductionSlowestName = image->GetName();
			reductionSlowestPhases.Clear();
			R_AddPhaseDelta( reductionSlowestPhases, phasesBefore, imageLoadPhaseTimings );
		}
		workThisFrame++;
	};
	// A level change while the queue drained can leave an image held only by
	// the cross-level LRU pool. As when the queue was built, it is purged
	// rather than reloaded.
	int lruEvicted = 0;
	int64 lruEvictedBytes = 0;
	const auto purgedFromLru = [&]( idImage *image ) {
		if ( !image->retainedInLru || image->levelLoadReferenced || image->referencedOutsideLevelLoad ) {
			return false;
		}
		lruEvictedBytes += Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
		image->ClearResidencyTracking();
		image->PurgeImage();
		textureLruEvictions++;
		lruEvicted++;
		return true;
	};

	for ( ;; ) {
		// Publish what the workers finished, in the order it was deferred.
		while ( !reductionInFlight.empty() && !overBudget() ) {
			if ( reductionInFlight.front().job->state.load() != imageDecodeJob_t::DONE ) {
				if ( !finishing || !imageDecodeWorkers.Running() ) {
					break;
				}
				imageDecodeWorkers.WaitFor( reductionInFlight.front().job );
				continue;
			}
			const reductionInFlight_t entry = reductionInFlight.front();
			reductionInFlight.pop_front();
			if ( !R_ImageNeedsReductionReload( entry.image ) ) {
				reductionReloadStats.skipped++;
				continue;
			}
			if ( purgedFromLru( entry.image ) ) {
				continue;
			}
			if ( entry.job->decoded ) {
				reductionReloadStats.workerDecoded++;
				reductionReloadStats.workerMsec += entry.job->workerMsec;
				reductionReloadStats.longestWorkerMsec = Max( reductionReloadStats.longestWorkerMsec, entry.job->workerMsec );
			}
			bool published = false;
			timed( entry.image, [&]() { published = entry.image->PublishDecodeJob( entry.job ); } );
			if ( published ) {
				reductionReloadStats.workerPublished++;
			}
			reductionPublishMsec += lastStepMsec;
			reductionReloadStats.reloaded++;
		}

		// Start the next images: a load that needs no decode (a DDS, the
		// generated cache) finishes here; a 2D decode goes to a worker.
		while ( reductionReloadNext < reductionReloads.Num() && !overBudget()
				&& ( workerCount == 0 || reductionInFlight.size() < inFlightLimit )
				&& R_ReductionInFlightBytes() < REDUCTION_IN_FLIGHT_BYTES ) {
			idImage *image = reductionReloads[ reductionReloadNext++ ];
			if ( !R_ImageNeedsReductionReload( image ) ) {
				reductionReloadStats.skipped++;
				continue;
			}
			if ( purgedFromLru( image ) ) {
				continue;
			}
			if ( workerCount == 0 ) {
				timed( image, [&]() { image->Reload( true ); } );
				reductionInlineMsec += lastStepMsec;
				reductionReloadStats.reloaded++;
				continue;
			}
			std::shared_ptr<imageDecodeJob_t> job;
			bool deferred = false;
			timed( image, [&]() { deferred = image->ReloadOrDefer( job ); } );
			( deferred ? reductionDeferMsec : reductionInlineMsec ) += lastStepMsec;
			if ( deferred ) {
				imageDecodeWorkers.EnsureStarted( workerCount );
				imageDecodeWorkers.Submit( job );
				reductionInFlight.push_back( { image, job } );
				reductionReloadStats.deferred++;
			} else {
				reductionReloadStats.reloaded++;
			}
		}

		if ( !finishing || PendingReductionReloads() <= 0 ) {
			break;
		}
		if ( !reductionInFlight.empty() && !imageDecodeWorkers.Running() ) {
			// nothing left to run them: load them inline
			for ( reductionInFlight_t &entry : reductionInFlight ) {
				entry.job->decoded = false;
				entry.job->state.store( imageDecodeJob_t::DONE );
			}
		}
	}
	if ( lruEvicted > 0 ) {
		common->DPrintf( "Texture LRU retention: evicted %d images (%.1f MiB) (texture reduction queue)\n",
			lruEvicted, static_cast<double>( lruEvictedBytes ) / ( 1024.0 * 1024.0 ) );
	}
	const double frameMsec = R_ReductionReloadClockMsec() - frameStart;
	reductionReloadStats.workMsec += frameMsec;
	reductionReloadStats.longestFrameMsec = Max( reductionReloadStats.longestFrameMsec, frameMsec );
	reductionReloadStats.frames++;

	if ( PendingReductionReloads() > 0 ) {
		return true;
	}
	imageDecodeWorkers.Stop();
	const double totalMsec = R_ReductionReloadClockMsec() - reductionReloadStats.startMsec;
	common->Printf( "Texture reduction applied: reloaded %d textures over %d frames in %.0f ms "
		"(%.0f ms of loading, at most %.1f ms in one frame), %d already current, %d unaffected\n",
		reductionReloadStats.reloaded, reductionReloadStats.frames, totalMsec, reductionReloadStats.workMsec,
		reductionReloadStats.longestFrameMsec, reductionReloadStats.skipped, reductionReloadStats.unaffected );
	common->Printf( "Texture reduction workers: %d of %d textures deferred, %d decoded by a worker, %d published from it, %.0f ms of worker decoding (longest %.1f ms)\n",
		reductionReloadStats.deferred, reductionReloadStats.reloaded, reductionReloadStats.workerDecoded,
		reductionReloadStats.workerPublished, reductionReloadStats.workerMsec, reductionReloadStats.longestWorkerMsec );
	common->Printf( "Texture reduction main thread: %.0f ms loading inline, %.0f ms deferring, %.0f ms publishing\n",
		reductionInlineMsec, reductionDeferMsec, reductionPublishMsec );
	common->Printf( "Texture reduction phases: probe %.0f ms (%d), cache %.0f ms (%d), read and decode %.0f ms (%d), upload %.0f ms (%d)\n",
		reductionPhases.probeMsec, reductionPhases.probeCount, reductionPhases.generatedMsec, reductionPhases.generatedCount,
		reductionPhases.decodeMsec, reductionPhases.decodeCount, reductionPhases.uploadMsec, reductionPhases.uploadCount );
	if ( reductionSlowestName.Length() > 0 ) {
		common->Printf( "Texture reduction: slowest main-thread step %s, %.1f ms (probe %.1f, cache %.1f, read and decode %.1f, upload %.1f)\n",
			reductionSlowestName.c_str(), reductionSlowestMsec, reductionSlowestPhases.probeMsec,
			reductionSlowestPhases.generatedMsec, reductionSlowestPhases.decodeMsec, reductionSlowestPhases.uploadMsec );
	}
	ClearReductionReloads();
	return false;
}

int idImageManager::LoadLevelImages( bool pacifier ) {
	R_RenderThread_Sync( "image registry" );
	idList<sortedImage_t> pendingImages;
	pendingImages.SetNum( CountPendingLevelLoads() );
	const bool profileLevelLoad = cvarSystem->GetCVarBool( "com_showLevelLoadTimes" );
	uint64_t loadedStorageBytes = 0;
	double measuredLoadMsec = 0.0;

	int pendingIndex = 0;
	for ( int i = 0 ; i < images.Num() ; i++ ) {
		idImage	*image = images[ i ];
		if ( image->generatorFunction ) {
			continue;
		}
		if ( image->levelLoadReferenced && !image->IsLoaded() ) {
			if ( pendingIndex >= pendingImages.Num() ) {
				// CountPendingLevelLoads and this loop share a predicate today, so
				// this cannot trip. Keep the bound anyway: the array is pre-sized
				// from that count, and any future divergence would otherwise be a
				// silent heap overflow rather than a dropped image.
				break;
			}
			pendingImages[ pendingIndex ].image = image;
			pendingImages[ pendingIndex ].size = 0;
			pendingImages[ pendingIndex ].index = i;
			pendingIndex++;
		}
	}

	if ( pendingImages.Num() > 1 ) {
		qsort( pendingImages.Ptr(), pendingImages.Num(), sizeof( sortedImage_t ), R_QsortImageName );
	}

	idLevelImagePrefetch prefetch;
	// Without a running renderer ActuallyLoadImage reads nothing, so a dedicated
	// server would read and discard every prefetched file (800-1,000 per stock
	// MP map).
	const bool prefetching = image_prefetchLevelImages.GetBool() && pendingImages.Num() > 1 && tr.IsOpenGLRunning();
	if ( prefetching ) {
		prefetch.Begin( pendingImages, &earlyLevelImagePrefetch );
	} else {
		earlyLevelImagePrefetch.Abort();
	}

	int deferredToRestart = 0;
	for ( int i = 0; i < pendingImages.Num(); i++ ) {
		if ( pacifier ) {
			//common->UpdateLevelLoadPacifier();
		}
		// The restart that recovers a failed device reloads every level image,
		// so decoding the rest now only spends minutes on textures nothing can
		// hold (#231: a device lost early in a 300-second texture load).
		if ( R_RendererDeviceAwaitsRestart() ) {
			deferredToRestart = pendingImages.Num() - i;
			break;
		}

		idTimer loadTimer;
		if ( profileLevelLoad ) {
			loadTimer.Start();
		}
		if ( prefetching ) {
			prefetch.Pump( i );
		}
		pendingImages[ i ].image->ActuallyLoadImage( false );
		if ( prefetching ) {
			prefetch.Retire( i );
		}
		if ( profileLevelLoad ) {
			loadTimer.Stop();
			const double imageLoadMsec = loadTimer.Milliseconds();
			measuredLoadMsec += imageLoadMsec;
			pendingImages[ i ].size = static_cast<int>( imageLoadMsec + 0.5 );
			loadedStorageBytes += pendingImages[ i ].image->StorageSize();
		}
		session->AdvanceLoadingAssetQueue( 1 );
	}

	if ( deferredToRestart > 0 ) {
		common->Printf( "%d level images left for the renderer restart to load\n", deferredToRestart );
	}
	if ( prefetching ) {
		prefetch.End();
		if ( profileLevelLoad ) {
			common->Printf( "Image prefetch: %d of %d prefetched files taken (%d early during load)\n",
				prefetch.Taken(), prefetch.Opened(), prefetch.EarlyAdopted() );
		}
	}

	if ( profileLevelLoad && pendingImages.Num() > 0 ) {
		qsort( pendingImages.Ptr(), pendingImages.Num(), sizeof( sortedImage_t ), R_QsortImageSizes );
		common->Printf(
			"Image load profile: files=%d measured=%.1f msec storage=%.1f MiB\n",
			pendingImages.Num(),
			measuredLoadMsec,
			static_cast<double>( loadedStorageBytes ) / ( 1024.0 * 1024.0 ) );
		// Which of the four costs a load is actually paying decides what is worth
		// optimizing: a timestamp probe reads no payload but still opens a PK4
		// member, while a generated-cache hit skips decoding entirely.
		common->Printf(
			"  phases: probe=%.1f/%d generated=%.1f/%d decode=%.1f/%d upload=%.1f/%d msec/calls\n",
			imageLoadPhaseTimings.probeMsec, imageLoadPhaseTimings.probeCount,
			imageLoadPhaseTimings.generatedMsec, imageLoadPhaseTimings.generatedCount,
			imageLoadPhaseTimings.decodeMsec, imageLoadPhaseTimings.decodeCount,
			imageLoadPhaseTimings.uploadMsec, imageLoadPhaseTimings.uploadCount );
		const int slowImageCount = Min( 12, pendingImages.Num() );
		for ( int i = 0; i < slowImageCount; i++ ) {
			if ( pendingImages[ i ].size <= 0 ) {
				break;
			}
			common->Printf(
				"  image %4d msec %6.1f MiB %s\n",
				static_cast<int>( pendingImages[ i ].size ),
				static_cast<double>( pendingImages[ i ].image->StorageSize() ) / ( 1024.0 * 1024.0 ),
				pendingImages[ i ].image->GetName() );
		}
	}

	return pendingImages.Num() - deferredToRestart;
}

/*
===============
idImageManager::CountPendingLevelLoads
===============
*/
int idImageManager::CountPendingLevelLoads() const {
	R_RenderThread_Sync( "image registry" );
	int pendingCount = 0;

	for ( int i = 0; i < images.Num(); i++ ) {
		const idImage *image = images[ i ];
		if ( image->generatorFunction ) {
			continue;
		}
		if ( image->levelLoadReferenced && !image->IsLoaded() ) {
			pendingCount++;
		}
	}

	return pendingCount;
}

/*
===============
idImageManager::EndLevelLoad
===============
*/
void idImageManager::EndLevelLoad() {
	insideLevelLoad = false;

	common->Printf( "----- idImageManager::EndLevelLoad -----\n" );
	int start = Sys_Milliseconds();
	// Evict oldest unreferenced LRU textures before uploading the new level so
	// VRAM usage and Vulkan image slots stay strictly bounded throughout load.
	EnforceTextureLruBudget( true );

	mipStreamingEntryPass = image_mipStreaming.GetBool() && !R_ImagePolicyActive() && tr.IsOpenGLRunning();
	int	loadCount = LoadLevelImages( true );
	mipStreamingEntryPass = false;
	earlyLevelImagePrefetch.Abort();

	EnforceTextureLruBudget( false );

	int	end = Sys_Milliseconds();
	common->Printf( "%5i images loaded in %5.1f seconds\n", loadCount, (end-start) * 0.001 );
	common->Printf( "----------------------------------------\n" );
	//R_ListImages_f( idCmdArgs( "sorted sorted", false ) );

	R_SetDDSProbeCacheActive( false );

	// A texture setting changed before or during the load, and the images the
	// load kept still carry the old one. Finish them now, behind the loading
	// screen, rather than over the first frames of play.
	if ( ( R_ImageReductionCvarsChanged( false ) || R_ImageSamplerCvarsChanged( false ) || PendingReductionReloads() > 0 )
			&& !R_ImagePolicyActive() ) {
		ApplyPendingImageCvars( true );
	}

	// after those reloads, so the queue holds only textures still capped
	StartMipStreaming();
}

/*
===============
idImageManager::StartBuild
===============
*/
void idImageManager::StartBuild() {
}

/*
===============
idImageManager::FinishBuild
===============
*/
void idImageManager::FinishBuild( bool removeDups ) {
}

/*
===============
idImageManager::PrintMemInfo
===============
*/
void idImageManager::PrintMemInfo( MemInfo_t *mi ) {
	R_RenderThread_Sync( "image registry" );
	idFile *f = fileSystem->OpenFileWrite( mi->filebase + "_images.txt" );
	if ( !f ) {
		return;
	}

	// One size per image, sorted once: the old exchange sort asked every image
	// for its size O(n^2) times, millions of calls for a loaded level.
	idList<sortedImage_t> sorted;
	sorted.SetNum( images.Num() );
	for ( int i = 0; i < images.Num(); i++ ) {
		sorted[i].image = images[i];
		sorted[i].size = images[i]->StorageSize();
		sorted[i].index = i;
	}
	if ( sorted.Num() > 1 ) {
		qsort( sorted.Ptr(), sorted.Num(), sizeof( sortedImage_t ), R_QsortImageSizes );
	}

	int64 total = 0;
	for ( int i = 0; i < sorted.Num(); i++ ) {
		total += sorted[i].size;
		f->Printf( "%14lld %3i %s\n", (long long)sorted[i].size, sorted[i].image->refCount, sorted[i].image->GetName() );
	}

	// MemInfo_t is shared with the engine and stays an int; saturate it rather
	// than wrap negative once a texture pack passes 2 GiB
	mi->imageAssetsTotal = (int)Min( total, (int64)0x7fffffff );

	f->Printf( "\nTotal image bytes allocated: %lld\n", (long long)total );
	fileSystem->CloseFile( f );
}

// The checked service has already compared the exact eight-field policy. Other
// reduction/sampler edits remain pending for their ordinary lifecycle.
void idImageManager::ClearCheckedImagePolicyChanges() {
    image_downSize.ClearModified(); image_downSizeLimit.ClearModified();
    image_downSizeSpecular.ClearModified(); image_downSizeSpecularLimit.ClearModified();
    image_downSizeBump.ClearModified(); image_downSizeBumpLimit.ClearModified();
    image_ignoreHighQuality.ClearModified();
}

// ===========================================================================
// CORE-13: Progressive Texture Mip Streaming & Cross-Level LRU Retention
// ===========================================================================

static const int MAX_RESIDENT_IMAGES_WITH_LRU = 3328; // 768-slot safety margin below VK_MAX_IMAGES (4096)

static int64 R_TextureVramLimitBytes() {
	const int limitMiB = cvarSystem->GetCVarInteger( "r_vkTextureMemoryLimit" );
	return limitMiB > 0 ? ( static_cast<int64>( limitMiB ) << 20 ) : 0;
}

static int64 R_TextureLruBudgetBytes() {
	const int retentionMB = com_levelLoadAssetRetentionMB.GetInteger();
	const bool pureLocked = fileSystem->GetOSMask() != -1 || cvarSystem->GetCVarBool( "fs_restrict" );
	if ( retentionMB <= 0 || cvarSystem->GetCVarBool( "com_purgeAll" ) || R_ImagePolicyActive() || pureLocked ) {
		return 0;
	}
	// Allocate 75% of the unified retention budget to textures (25% to static models).
	return ( static_cast<int64>( retentionMB ) << 20 ) * 3 / 4;
}

int idImageManager::GetMipStreamingEntryMaxDimension() const {
	return idMath::ClampInt( 64, 2048, image_mipStreamingEntryMaxSize.GetInteger() );
}

void idImageManager::ClearMipStreaming() {
	mipStreamingEntryPass = false;
	mipStreamPendingList.Clear();
	mipStreamSessionPromoted = 0;
	mipStreamSessionFrames = 0;
	mipStreamSessionBudgetSkipped = 0;
	mipStreamSessionPromotedBytes = 0;
	mipStreamSessionStartMsec = 0.0;
	mipStreamSessionWorkMsec = 0.0;
	mipStreamSessionLongestFrameMsec = 0.0;
}

void idImageManager::NoteVisibleMaterialForMipStreaming( const idMaterial *material, float distSq, uint32_t frame ) {
	if ( material == NULL || mipStreamPendingList.Num() <= 0 ) {
		return;
	}
	const int numStages = material->GetNumStages();
	for ( int i = 0; i < numStages; ++i ) {
		const shaderStage_t *stage = material->GetStage( i );
		if ( stage == NULL ) {
			continue;
		}
		if ( stage->texture.image != NULL ) {
			stage->texture.image->NoteVisibleForMipStreaming( frame, distSq );
		}
		const newShaderStage_t *newStage = stage->newStage;
		if ( newStage != NULL ) {
			for ( int j = 0; j < newStage->numFragmentProgramImages; ++j ) {
				if ( newStage->fragmentProgramImages[ j ] != NULL ) {
					newStage->fragmentProgramImages[ j ]->NoteVisibleForMipStreaming( frame, distSq );
				}
			}
			for ( int j = 0; j < newStage->numShaderTextures; ++j ) {
				if ( newStage->shaderTextureImages[ j ] != NULL ) {
					newStage->shaderTextureImages[ j ]->NoteVisibleForMipStreaming( frame, distSq );
				}
			}
		}
	}
	if ( material->HasPBR() ) {
		const pbrMaterialInfo_t &pbr = material->GetPBRInfo();
		const pbrMaterialTexture_t *pbrTextures[] = {
			&pbr.albedo, &pbr.normal, &pbr.orm, &pbr.metallic,
			&pbr.roughness, &pbr.ao, &pbr.emissive,
			&pbr.legacyBump, &pbr.legacyDiffuse,
			&pbr.legacySpecular, &pbr.legacyEmissive,
			&pbr.blendLayer.albedo, &pbr.blendLayer.normal, &pbr.blendLayer.orm,
			&pbr.blendLayer.metallic, &pbr.blendLayer.roughness, &pbr.blendLayer.ao
		};
		for ( unsigned int i = 0; i < sizeof( pbrTextures ) / sizeof( pbrTextures[ 0 ] ); ++i ) {
			if ( pbrTextures[ i ]->present && pbrTextures[ i ]->image != NULL ) {
				pbrTextures[ i ]->image->NoteVisibleForMipStreaming( frame, distSq );
			}
		}
	}
}

void idImageManager::StartMipStreaming() {
	ClearMipStreaming();
	if ( !tr.IsOpenGLRunning() || R_ImagePolicyActive() ) {
		return;
	}
	for ( int i = 0; i < images.Num(); ++i ) {
		idImage *image = images[ i ];
		if ( image != NULL && image->levelLoadReferenced && image->IsLoaded() && image->IsMipStreamPending() ) {
			mipStreamPendingList.Append( image );
		}
	}
	if ( mipStreamPendingList.Num() > 0 ) {
		mipStreamSessionStartMsec = R_ReductionReloadClockMsec();
		common->Printf( "Mip streaming queued: %d textures capped at <= %dpx for progressive top-mip promotion\n",
			mipStreamPendingList.Num(), GetMipStreamingEntryMaxDimension() );
	}
}

void idImageManager::ContinueMipStreaming() {
	if ( mipStreamPendingList.Num() <= 0 ) {
		return;
	}
	if ( !R_ImagePolicyOperationAllowed() ) {
		return;
	}
	if ( R_RendererDeviceAwaitsRestart() || !tr.IsOpenGLRunning() ) {
		ClearMipStreaming();
		return;
	}

	// Prioritize recently visible textures closest to the camera, then by level use count.
	// Visibility moves every frame, so the order is taken again each frame, but
	// only as far as the frame reaches: the loop selects the entries a full sort
	// would put next and orders just those, inside the frame's timed work.
	const auto higherPriority = []( const idImage *a, const idImage *b ) {
		const uint32_t fa = a->GetMipStreamLastVisibleFrame();
		const uint32_t fb = b->GetMipStreamLastVisibleFrame();
		if ( fa != fb ) {
			return fa > fb;
		}
		if ( fa != 0 ) {
			const float da = a->GetMipStreamLastVisibleDistSq();
			const float db = b->GetMipStreamLastVisibleDistSq();
			if ( da != db ) {
				return da < db;
			}
		}
		if ( a->GetUseCount() != b->GetUseCount() ) {
			return a->GetUseCount() > b->GetUseCount();
		}
		return idStr::Icmp( a->GetName(), b->GetName() ) < 0;
	};

	const double frameStart = R_ReductionReloadClockMsec();
	const double budgetMsec = static_cast<double>( idMath::ClampInt( 1, 50, image_mipStreamingFrameMsec.GetInteger() ) );
	const int64 budgetBytes = static_cast<int64>( idMath::ClampInt( 256, 65536, image_mipStreamingBudgetKBPerFrame.GetInteger() ) ) * 1024;
	const int64 vramLimitBytes = R_TextureVramLimitBytes();

	int64 totalTextureBytes = 0;
	if ( vramLimitBytes > 0 ) {
		for ( int i = 0; i < images.Num(); ++i ) {
			if ( images[ i ] != NULL && images[ i ]->IsLoaded() ) {
				totalTextureBytes += Max( static_cast<int64>( 0 ), static_cast<int64>( images[ i ]->StorageSize() ) );
			}
		}
	}

	bool syncedRenderThread = false;
	bool evictedLruForHeadroom = false;
	int promotedThisFrame = 0;
	int64 uploadedThisFrame = 0;

	int orderWindow = 32;
	int ordered = 0;
	int cursor = 0;
	while ( cursor < mipStreamPendingList.Num() ) {
		if ( promotedThisFrame > 0 ) {
			if ( uploadedThisFrame >= budgetBytes || ( R_ReductionReloadClockMsec() - frameStart ) >= budgetMsec ) {
				break;
			}
		}
		if ( cursor == ordered ) {
			// Everything before the cursor already leads the rest, so the
			// entries come out in the order a full sort would give. A frame
			// that skips many entries doubles the window each time.
			idImage **pending = mipStreamPendingList.Ptr();
			const int count = mipStreamPendingList.Num();
			ordered = Min( count, cursor + orderWindow );
			orderWindow = Min( count, orderWindow * 2 );
			std::nth_element( pending + cursor, pending + ordered, pending + count, higherPriority );
			std::sort( pending + cursor, pending + ordered, higherPriority );
		}
		idImage *image = mipStreamPendingList[ cursor++ ];
		if ( image == NULL || !image->IsLoaded() || !image->IsMipStreamPending() || !image->levelLoadReferenced ) {
			continue;
		}

		const int64 beforeBytes = Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
		if ( vramLimitBytes > 0 ) {
			const int curW = Max( 1, image->GetUploadWidth() );
			const int curH = Max( 1, image->GetUploadHeight() );
			const int targetW = Max( curW, image->GetMipStreamTargetWidth() );
			const int targetH = Max( curH, image->GetMipStreamTargetHeight() );
			const double ratio = Min( 64.0, Max( 1.0, ( static_cast<double>( targetW ) * static_cast<double>( targetH ) ) /
				( static_cast<double>( curW ) * static_cast<double>( curH ) ) ) );
			const int64 estimatedDelta = Max( static_cast<int64>( 0 ), static_cast<int64>( beforeBytes * ( ratio - 1.0 ) ) );
			if ( totalTextureBytes + estimatedDelta > vramLimitBytes ) {
				if ( !evictedLruForHeadroom ) {
					evictedLruForHeadroom = true;
					// the residency this frame reached before the eviction lowers it
					texturePeakResidentBytes = Max( texturePeakResidentBytes, totalTextureBytes );
					EvictRetainedLruImages( "mip streaming VRAM headroom" );
					totalTextureBytes = 0;
					for ( int i = 0; i < images.Num(); ++i ) {
						if ( images[ i ] != NULL && images[ i ]->IsLoaded() ) {
							totalTextureBytes += Max( static_cast<int64>( 0 ), static_cast<int64>( images[ i ]->StorageSize() ) );
						}
					}
				}
				if ( totalTextureBytes + estimatedDelta > vramLimitBytes ) {
					image->ClearResidencyTracking();
					mipStreamSessionBudgetSkipped++;
					continue;
				}
			}
		}

		if ( !syncedRenderThread ) {
			R_RenderThread_Sync( "mip streaming" );
			syncedRenderThread = true;
		}
		mipStreamingEntryPass = false;
		image->ActuallyLoadImage( false );
		const int64 afterBytes = Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
		const int64 deltaBytes = Max( static_cast<int64>( 0 ), afterBytes - beforeBytes );
		totalTextureBytes += deltaBytes;
		uploadedThisFrame += afterBytes;
		promotedThisFrame++;
		mipStreamSessionPromoted++;
		mipStreamSessionPromotedBytes += deltaBytes;
	}

	if ( cursor > 0 ) {
		const int remaining = mipStreamPendingList.Num() - cursor;
		if ( remaining > 0 ) {
			memmove( mipStreamPendingList.Ptr(), mipStreamPendingList.Ptr() + cursor, remaining * sizeof( idImage * ) );
			mipStreamPendingList.SetNum( remaining );
		} else {
			mipStreamPendingList.Clear();
		}
	}

	const double frameMsec = R_ReductionReloadClockMsec() - frameStart;
	mipStreamSessionWorkMsec += frameMsec;
	mipStreamSessionLongestFrameMsec = Max( mipStreamSessionLongestFrameMsec, frameMsec );
	mipStreamSessionFrames++;

	if ( mipStreamPendingList.Num() == 0 ) {
		const double totalMsec = R_ReductionReloadClockMsec() - mipStreamSessionStartMsec;
		common->Printf( "Mip streaming finished: promoted %d textures (+%.1f MiB) over %d frames in %.0f ms (work %.0f ms, longest frame %.1f ms, budgetSkipped=%d)\n",
			mipStreamSessionPromoted,
			static_cast<double>( mipStreamSessionPromotedBytes ) / ( 1024.0 * 1024.0 ),
			mipStreamSessionFrames,
			totalMsec,
			mipStreamSessionWorkMsec,
			mipStreamSessionLongestFrameMsec,
			mipStreamSessionBudgetSkipped );
		// refresh peak resident bytes
		assetSubsystemResidency_t stats{};
		GetTextureResidencyStats( stats );
		texturePeakResidentBytes = Max( texturePeakResidentBytes, stats.residentBytes );
	}
}

int idImageManager::EvictRetainedLruImages( const char *reason ) {
	R_RenderThread_Sync( "image lru eviction" );
	int evicted = 0;
	int64 evictedBytes = 0;
	for ( int i = 0; i < images.Num(); ++i ) {
		idImage *image = images[ i ];
		if ( image == NULL || !image->retainedInLru || image->levelLoadReferenced || image->referencedOutsideLevelLoad ) {
			continue;
		}
		if ( image->IsLoaded() ) {
			evictedBytes += Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
			image->ClearResidencyTracking();
			image->PurgeImage();
			evicted++;
			textureLruEvictions++;
		} else {
			image->retainedInLru = false;
		}
	}
	if ( evicted > 0 && reason != NULL && reason[ 0 ] != '\0' ) {
		common->DPrintf( "Texture LRU retention: evicted %d images (%.1f MiB) (%s)\n",
			evicted, static_cast<double>( evictedBytes ) / ( 1024.0 * 1024.0 ), reason );
	}
	return evicted;
}

void idImageManager::EnforceTextureLruBudget( bool beforeLevelLoad ) {
	R_RenderThread_Sync( "image lru budget" );
	const int64 lruBudgetBytes = R_TextureLruBudgetBytes();
	const int64 vramLimitBytes = R_TextureVramLimitBytes();
	const int pendingLevelLoads = beforeLevelLoad ? CountPendingLevelLoads() : 0;

	struct lruImageEntry_t {
		idImage *	image;
		uint64_t	seq;
		int64		bytes;
	};
	idList<lruImageEntry_t> lruEntries;
	int64 activeBytes = 0;
	int64 lruBytes = 0;
	int loadedCount = 0;

	for ( int i = 0; i < images.Num(); ++i ) {
		idImage *image = images[ i ];
		if ( image == NULL ) {
			continue;
		}
		if ( !image->IsLoaded() ) {
			image->retainedInLru = false;
			continue;
		}
		loadedCount++;
		const int64 bytes = Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
		if ( image->retainedInLru && !image->levelLoadReferenced && !image->referencedOutsideLevelLoad
				&& image->generatorFunction == NULL && !image->GetOpts().isPersistant ) {
			lruImageEntry_t entry;
			entry.image = image;
			entry.seq = image->lruTransitionSeq;
			entry.bytes = bytes;
			lruEntries.Append( entry );
			lruBytes += bytes;
		} else {
			if ( image->retainedInLru && ( image->levelLoadReferenced || image->referencedOutsideLevelLoad ) ) {
				image->retainedInLru = false;
			}
			activeBytes += bytes;
		}
	}

	int evictedCount = 0;
	int64 evictedBytes = 0;
	if ( lruEntries.Num() > 0 ) {
		// Sort oldest-first (lowest lruTransitionSeq first, largest size first on tie) for LRU eviction.
		std::sort( lruEntries.Ptr(), lruEntries.Ptr() + lruEntries.Num(),
			[]( const lruImageEntry_t &a, const lruImageEntry_t &b ) {
				if ( a.seq != b.seq ) {
					return a.seq < b.seq;
				}
				return a.bytes > b.bytes;
			} );

		// Estimate headroom needed for pending level images (~256 KiB average) when checking VRAM ceiling before load.
		const int64 estimatedPendingBytes = static_cast<int64>( pendingLevelLoads ) * ( 256LL << 10 );
		for ( int i = 0; i < lruEntries.Num(); ++i ) {
			const bool overLruBudget = ( lruBudgetBytes <= 0 ) || ( lruBytes > lruBudgetBytes );
			const bool overSlotCap = ( loadedCount + pendingLevelLoads ) > MAX_RESIDENT_IMAGES_WITH_LRU;
			const bool overVramLimit = ( vramLimitBytes > 0 ) && ( activeBytes + estimatedPendingBytes + lruBytes > vramLimitBytes );
			if ( !overLruBudget && !overSlotCap && !overVramLimit ) {
				break;
			}
			lruImageEntry_t &victim = lruEntries[ i ];
			victim.image->ClearResidencyTracking();
			victim.image->PurgeImage();
			lruBytes -= victim.bytes;
			loadedCount--;
			evictedCount++;
			evictedBytes += victim.bytes;
			textureLruEvictions++;
		}
	}

	const int64 totalResident = activeBytes + lruBytes;
	if ( totalResident > texturePeakResidentBytes ) {
		texturePeakResidentBytes = totalResident;
	}

	if ( !beforeLevelLoad && ( lruBudgetBytes > 0 || currentLevelTextureLruHits > 0 || evictedCount > 0 ) ) {
		const int keptLruCount = lruEntries.Num() - evictedCount;
		common->Printf( "Texture LRU retention: %d hits, %d kept (%.1f MiB), %d evicted (%.1f MiB), %d total loaded\n",
			currentLevelTextureLruHits, keptLruCount, static_cast<double>( lruBytes ) / ( 1024.0 * 1024.0 ),
			evictedCount, static_cast<double>( evictedBytes ) / ( 1024.0 * 1024.0 ), loadedCount );
	}
}

void idImageManager::GetTextureResidencyStats( assetSubsystemResidency_t &out, assetMipStreamingStats_t *mipOut ) const {
	out = assetSubsystemResidency_t();
	for ( int i = 0; i < images.Num(); ++i ) {
		const idImage *image = images[ i ];
		if ( image == NULL || !image->IsLoaded() ) {
			continue;
		}
		const int64 bytes = Max( static_cast<int64>( 0 ), static_cast<int64>( image->StorageSize() ) );
		out.residentBytes += bytes;
		out.residentCount++;
		if ( image->retainedInLru && !image->levelLoadReferenced && !image->referencedOutsideLevelLoad ) {
			out.retainedLruBytes += bytes;
			out.retainedLruCount++;
		} else if ( image->referencedOutsideLevelLoad || image->generatorFunction != NULL || image->GetOpts().isPersistant || image->IsScratchImage() ) {
			out.staticBytes += bytes;
			out.staticCount++;
		} else {
			out.dynamicBytes += bytes;
			out.dynamicCount++;
		}
	}
	const int64 peak = Max( texturePeakResidentBytes, out.residentBytes );
	out.peakResidentBytes = peak;
	out.lruHits = textureLruHits;
	out.lruEvictions = textureLruEvictions;

	if ( mipOut != NULL ) {
		mipOut->enabled = image_mipStreaming.GetBool();
		mipOut->entryMaxDimension = GetMipStreamingEntryMaxDimension();
		mipOut->pendingCount = mipStreamPendingList.Num();
		mipOut->promotedCount = mipStreamSessionPromoted;
		mipOut->budgetSkippedCount = mipStreamSessionBudgetSkipped;
		mipOut->promotedBytes = mipStreamSessionPromotedBytes;
	}
}

void R_GetAssetResidencySnapshot( assetResidencySnapshot_t &out ) {
	out = assetResidencySnapshot_t();
	if ( globalImages != NULL ) {
		globalImages->GetTextureResidencyStats( out.textures, &out.mipStreaming );
	}
	R_GetModelResidencyStats( out.models );
	if ( soundSystem != NULL ) {
		soundSystem->GetResidencyStats(
			&out.audio.residentBytes,
			&out.audio.staticBytes,
			&out.audio.dynamicBytes,
			&out.audio.residentCount,
			&out.audio.staticCount,
			&out.audio.dynamicCount,
			&out.audio.lruEvictions );
		out.audio.peakResidentBytes = out.audio.residentBytes;
	}
	const int retentionMB = com_levelLoadAssetRetentionMB.GetInteger();
	out.retentionBudgetBytes = retentionMB > 0 ? ( static_cast<int64>( retentionMB ) << 20 ) : 0;
	out.vramLimitBytes = R_TextureVramLimitBytes();
}

static void R_ListAssetResidency_f( const idCmdArgs &args ) {
	assetResidencySnapshot_t snap{};
	R_GetAssetResidencySnapshot( snap );
	const auto toMiB = []( int64 bytes ) { return static_cast<double>( bytes ) / ( 1024.0 * 1024.0 ); };

	common->Printf( "Asset Residency Table (retentionBudget=%.1f MiB, vramLimit=%.1f MiB):\n",
		toMiB( snap.retentionBudgetBytes ), toMiB( snap.vramLimitBytes ) );
	common->Printf( "  %-10s %8s %8s %8s %8s %8s  %6s %6s %6s %6s  %6s %6s\n",
		"subsystem", "totalMiB", "static", "dynamic", "lruMiB", "peakMiB",
		"total", "static", "dyn", "lru", "hits", "evict" );
	const auto printRow = [&]( const char *label, const assetSubsystemResidency_t &s ) {
		common->Printf( "  %-10s %8.1f %8.1f %8.1f %8.1f %8.1f  %6d %6d %6d %6d  %6lld %6lld\n",
			label, toMiB( s.residentBytes ), toMiB( s.staticBytes ), toMiB( s.dynamicBytes ),
			toMiB( s.retainedLruBytes ), toMiB( s.peakResidentBytes ),
			s.residentCount, s.staticCount, s.dynamicCount, s.retainedLruCount,
			static_cast<long long>( s.lruHits ), static_cast<long long>( s.lruEvictions ) );
	};
	printRow( "textures", snap.textures );
	printRow( "models", snap.models );
	printRow( "audio", snap.audio );

	assetSubsystemResidency_t total{};
	total.residentBytes = snap.textures.residentBytes + snap.models.residentBytes + snap.audio.residentBytes;
	total.staticBytes = snap.textures.staticBytes + snap.models.staticBytes + snap.audio.staticBytes;
	total.dynamicBytes = snap.textures.dynamicBytes + snap.models.dynamicBytes + snap.audio.dynamicBytes;
	total.retainedLruBytes = snap.textures.retainedLruBytes + snap.models.retainedLruBytes + snap.audio.retainedLruBytes;
	total.peakResidentBytes = snap.textures.peakResidentBytes + snap.models.peakResidentBytes + snap.audio.peakResidentBytes;
	total.residentCount = snap.textures.residentCount + snap.models.residentCount + snap.audio.residentCount;
	total.staticCount = snap.textures.staticCount + snap.models.staticCount + snap.audio.staticCount;
	total.dynamicCount = snap.textures.dynamicCount + snap.models.dynamicCount + snap.audio.dynamicCount;
	total.retainedLruCount = snap.textures.retainedLruCount + snap.models.retainedLruCount + snap.audio.retainedLruCount;
	total.lruHits = snap.textures.lruHits + snap.models.lruHits + snap.audio.lruHits;
	total.lruEvictions = snap.textures.lruEvictions + snap.models.lruEvictions + snap.audio.lruEvictions;
	printRow( "TOTAL", total );
	common->Printf( "  mipStreaming: enabled=%d entryMax=%d pending=%d promoted=%d (+%.1f MiB) budgetSkipped=%d\n",
		snap.mipStreaming.enabled ? 1 : 0,
		snap.mipStreaming.entryMaxDimension,
		snap.mipStreaming.pendingCount,
		snap.mipStreaming.promotedCount,
		toMiB( snap.mipStreaming.promotedBytes ),
		snap.mipStreaming.budgetSkippedCount );
}
