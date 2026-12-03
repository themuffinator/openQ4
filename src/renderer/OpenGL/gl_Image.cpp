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
Contains the Image implementation for OpenGL.
================================================================================================
*/

#include "../tr_local.h"
#include "../RendererResourceSettings.h"

extern idCVar image_anisotropy;

/*
================================================================================================
ALPHA8, LUMINANCE8, LUMINANCE8_ALPHA8 and INTENSITY8 are compatibility-profile
sized internal formats. OpenGL ES 3.0 has none of them, so the tokens only
compile here because the GLES dispatch header defines their values -- the driver
rejects the upload at runtime and the texture is left without valid storage.

ES needs exactly the R8/RG8-plus-swizzle emulation the desktop core profile
already uses, and ES 3.0 supports GL_TEXTURE_SWIZZLE_* natively, so route the
GLES module through the same branches rather than duplicating them.
================================================================================================
*/
#if defined( USE_CORE_PROFILE ) || defined( OPENQ4_RENDERER_GLES_MODULE )
#define OPENQ4_GL_SWIZZLED_LEGACY_FORMATS 1
#endif
#include "../GLPixelTransferScope.h"
#include "FramebufferSamples.h"

// RGBA16F images (the backend-owned temporal history) read back clamped to
// [0,1], which glGetTexImage does when asked for unsigned bytes.
bool idImage::ReadPixelsRGBA8( idList<byte> &pixels ) {
	pixels.Clear();
	if ( !IsLoaded() || opts.textureType != TT_2D
			|| ( opts.format != FMT_RGBA8 && opts.format != FMT_RGBA16F )
			|| opts.numMSAASamples != 0 || opts.width < 1 || opts.height < 1
			|| opts.width > 8192 || opts.height > 8192 ) {
		return false;
	}
	idGLPixelTransferScope transfer;
	R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, texnum );
	GLint width = 0, height = 0, format = 0;
	glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width );
	glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height );
	glGetTexLevelParameteriv( GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format );
	if ( width != opts.width || height != opts.height
			|| format != ( opts.format == FMT_RGBA16F ? GL_RGBA16F : GL_RGBA8 )
			|| glGetTexImage == NULL ) {
		return false;
	}
	pixels.SetNum( width * height * 4 );
	glGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.Ptr() );
	const GLenum error = glGetError();
	if ( error != GL_NO_ERROR ) {
		common->Warning( "OpenGL image readback failed: 0x%x", error );
		pixels.Clear();
		return false;
	}
	return true;
}

// One level of a volume or array, every slice or layer,
// as the GPU holds it. Block formats come back as their blocks.
bool R_ImageFormatAllowedInVolume( textureFormat_t format ) {
	return BytesPerBlockForFormat( format ) <= 0 || IsBPTCFormat( format );
}

bool idImage::ReadLevelBytes( int level, idList<byte> &bytes, bool decodeRGBA8 ) {
	bytes.Clear();
#if defined( OPENQ4_RENDERER_GLES_MODULE )
	return false;
#else
	if ( !IsLoaded() || ( opts.textureType != TT_3D && opts.textureType != TT_2D_ARRAY )
			|| level < 0 || level >= opts.numLevels || glGetTexImage == NULL ) {
		return false;
	}
	const GLenum target = opts.textureType == TT_3D ? GL_TEXTURE_3D : GL_TEXTURE_2D_ARRAY;
	const int expectedWidth = Max( 1, opts.width >> level );
	const int expectedHeight = Max( 1, opts.height >> level );
	const int expectedDepth = R_ImageLevelDepth( opts.textureType, opts.depth, level );
	idGLPixelTransferScope transfer;
	R_GLStateCache().BindTexture( 0, target, texnum );
	GLint width = 0, height = 0, depth = 0;
	glGetTexLevelParameteriv( target, level, GL_TEXTURE_WIDTH, &width );
	glGetTexLevelParameteriv( target, level, GL_TEXTURE_HEIGHT, &height );
	glGetTexLevelParameteriv( target, level, GL_TEXTURE_DEPTH, &depth );
	if ( width != expectedWidth || height != expectedHeight || depth != expectedDepth ) {
		return false;
	}
	glPixelStorei( GL_PACK_ALIGNMENT, 1 );
	if ( IsCompressed() && decodeRGBA8 ) {
		bytes.SetNum( width * height * depth * 4 );
		glGetTexImage( target, level, GL_RGBA, GL_UNSIGNED_BYTE, bytes.Ptr() );
	} else if ( IsCompressed() ) {
		GLint size = 0;
		glGetTexLevelParameteriv( target, level, GL_TEXTURE_COMPRESSED_IMAGE_SIZE, &size );
		if ( size <= 0 || glGetCompressedTexImage == NULL ) {
			return false;
		}
		bytes.SetNum( size );
		glGetCompressedTexImage( target, level, bytes.Ptr() );
	} else {
		// read back in the layout it was uploaded in (AllocImage's dataFormat
		// and dataType), so the bytes compare with the upload's
		const int texelBytes = BitsForFormat( opts.format ) / 8;
		if ( texelBytes <= 0 || opts.format == FMT_DEPTH || opts.format == FMT_DEPTH_STENCIL ) {
			return false;
		}
		bytes.SetNum( width * height * depth * texelBytes );
		glGetTexImage( target, level, dataFormat, dataType, bytes.Ptr() );
	}
	const GLenum error = glGetError();
	if ( error != GL_NO_ERROR ) {
		common->Warning( "OpenGL image readback failed: 0x%x", error );
		bytes.Clear();
		return false;
	}
	return true;
#endif
}

#ifndef GL_SRGB8
#define GL_SRGB8 0x8C41
#endif

#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif

// Desktop GL 1.4 texture-object state; OpenGL ES has none, and the GLES
// headers do not declare it. The sampler LOD-bias path checks for ES at
// runtime, so on GLES the call is never made and only the name is needed.
#ifndef GL_TEXTURE_LOD_BIAS
#define GL_TEXTURE_LOD_BIAS 0x8501
#endif

#ifndef GL_COMPRESSED_RGBA_BPTC_UNORM
#define GL_COMPRESSED_RGBA_BPTC_UNORM 0x8E8C
#endif
// BC6H; the same values as the _ARB and _EXT (ES) names
#ifndef GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT
#define GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT 0x8E8E
#endif
#ifndef GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT
#define GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT 0x8E8F
#endif

// core in ES 3.0 and in desktop GL 4.3, but the desktop GL headers this file
// sees are older than either
#ifndef GL_COMPRESSED_RGB8_ETC2
#define GL_COMPRESSED_RGB8_ETC2 0x9274
#endif
#ifndef GL_COMPRESSED_RGBA8_ETC2_EAC
#define GL_COMPRESSED_RGBA8_ETC2_EAC 0x9278
#endif
#ifndef GL_COMPRESSED_RG11_EAC
#define GL_COMPRESSED_RG11_EAC 0x9272
#endif

static int R_CompressedTextureSizeInBytes( textureFormat_t format, int width, int height ) {
	if ( width <= 0 || height <= 0 ) {
		return 0;
	}

	// shared with the cache-file validator in BinaryImage.cpp, so the two cannot
	// drift about how large a compressed level is
	const int bytesPerBlock = BytesPerBlockForFormat( format );
	if ( bytesPerBlock <= 0 ) {
		idLib::Error( "Invalid compressed texture format %d", format );
	}

	const int64 blocksWide = Max( (int64)1, ( (int64)width + 3 ) >> 2 );
	const int64 blocksHigh = Max( (int64)1, ( (int64)height + 3 ) >> 2 );
	const int64 compressedSize = blocksWide * blocksHigh * (int64)bytesPerBlock;
	if ( compressedSize <= 0 || compressedSize > 0x7fffffff ) {
		idLib::Error( "Compressed texture %dx%d format %d is too large", width, height, format );
	}
	return (int)compressedSize;
}

// The GL target an image of each type binds to.
static GLenum R_GLTextureTarget( textureType_t type ) {
	switch ( type ) {
		case TT_CUBIC:		return GL_TEXTURE_CUBE_MAP_EXT;
		case TT_3D:			return GL_TEXTURE_3D;
		case TT_2D_ARRAY:	return GL_TEXTURE_2D_ARRAY;
		default:			return GL_TEXTURE_2D;
	}
}

/*
========================
idImage::SubImageUpload
========================
*/
void idImage::SubImageUpload( int mipLevel, int x, int y, int z, int width, int height, const void * pic, int pixelPitch ) const {
	renderImageOperation_t imageOperation( this, true, mipLevel, z, x == 0 && y == 0 ? width : 0, height );
	if ( !imageOperation.Allowed() ) return;

	assert( x >= 0 && y >= 0 && mipLevel >= 0 && width >= 0 && height >= 0 && mipLevel < opts.numLevels );
	const int mipWidth = Max( 1, opts.width >> mipLevel );
	const int mipHeight = Max( 1, opts.height >> mipLevel );

	int compressedSize = 0;

	if ( IsCompressed() ) {
		assert( !(x&3) && !(y&3) );

		// compressed size may be larger than the dimensions due to padding to quads
		compressedSize = R_CompressedTextureSizeInBytes( opts.format, width, height );

		int padW = ( mipWidth + 3 ) & ~3;
		int padH = ( mipHeight + 3 ) & ~3;
		(void)padH;
		(void)padW;
		assert( x + width <= padW && y + height <= padH );
		// upload the non-aligned value, OpenGL understands that there
		// will be padding
		if ( x + width > mipWidth ) {
			width = mipWidth - x;
		}
		if ( y + height > mipHeight ) {
			height = mipHeight - y;
		}
	} else {
		assert( x + width <= mipWidth && y + height <= mipHeight );
	}

	int target;
	int uploadTarget;
	if ( opts.textureType == TT_2D ) {
		target = GL_TEXTURE_2D;
		uploadTarget = GL_TEXTURE_2D;
	} else if ( opts.textureType == TT_CUBIC ) {
		target = GL_TEXTURE_CUBE_MAP_EXT;
		uploadTarget = GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT + z;
	} else if ( opts.textureType == TT_3D || opts.textureType == TT_2D_ARRAY ) {
		// Z is the slice or layer, uploaded one at a time
		target = uploadTarget = R_GLTextureTarget( opts.textureType );
		if ( z < 0 || z >= R_ImageLevelDepth( opts.textureType, opts.depth, mipLevel ) ) {
			return;
		}
	} else {
		assert( !"invalid opts.textureType" );
		target = GL_TEXTURE_2D;
		uploadTarget = GL_TEXTURE_2D;
	}

	R_BindTextureForDirectAccess( target, texnum );

	if ( pixelPitch != 0 ) {
		glPixelStorei( GL_UNPACK_ROW_LENGTH, pixelPitch );
	}

	// BinaryImage writes FMT_RGB565 big-endian (high byte first), so a
	// little-endian host needs the 16-bit pairs reversed before
	// GL_UNSIGNED_SHORT_5_6_5 reads them.
	//
	// GL_UNPACK_SWAP_BYTES is compatibility/desktop only -- OpenGL ES has no such
	// pixel-store parameter, so on ES the call raises GL_INVALID_ENUM and the swap
	// silently does not happen, scrambling the 5/6/5 bit fields. Swap in software
	// there instead.
	const void *uploadPic = pic;
#if defined( OPENQ4_RENDERER_GLES_MODULE )
	const int swapRowPixels = ( pixelPitch != 0 ) ? pixelPitch : width;
	const int swapPixelCount =
		( opts.format == FMT_RGB565 && !Swap_IsBigEndian() && !IsCompressed() && pic != NULL && swapRowPixels > 0 && height > 0 )
			? swapRowPixels * ( height - 1 ) + width
			: 0;
	idTempArray<byte> swappedPic( (unsigned int)( swapPixelCount * 2 ) );
	if ( swapPixelCount > 0 ) {
		const byte *src = (const byte *)pic;
		byte *dst = swappedPic.Ptr();
		for ( int i = 0; i < swapPixelCount; i++ ) {
			dst[ i * 2 + 0 ] = src[ i * 2 + 1 ];
			dst[ i * 2 + 1 ] = src[ i * 2 + 0 ];
		}
		uploadPic = dst;
	}
#else
	if ( opts.format == FMT_RGB565 ) {
		glPixelStorei( GL_UNPACK_SWAP_BYTES, GL_TRUE );
	}
#endif
#ifdef DEBUG
	GL_CheckErrors();
#endif
	const bool layered = opts.textureType == TT_3D || opts.textureType == TT_2D_ARRAY;
	if ( IsCompressed() ) {
		if ( layered ) {
			glCompressedTexSubImage3D( uploadTarget, mipLevel, x, y, z, width, height, 1, internalFormat, compressedSize, pic );
		} else {
			glCompressedTexSubImage2DARB( uploadTarget, mipLevel, x, y, width, height, internalFormat, compressedSize, pic );
		}
	} else {

		// make sure the pixel store alignment is correct so that lower mips get created
		// properly for odd shaped textures - this fixes the mip mapping issues with
		// fonts
		// GL aligns the complete source row, not the subrectangle width. This
		// must agree with the software RGB565 byte swap when pixelPitch is set.
		int unpackAlignment = ( pixelPitch != 0 ? pixelPitch : width ) * BitsForFormat( (textureFormat_t)opts.format ) / 8;
		if ( ( unpackAlignment & 3 ) == 0 ) {
			glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
		} else {
			glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
		}

		if ( layered ) {
			glTexSubImage3D( uploadTarget, mipLevel, x, y, z, width, height, 1, dataFormat, dataType, uploadPic );
		} else {
			glTexSubImage2D( uploadTarget, mipLevel, x, y, width, height, dataFormat, dataType, uploadPic );
		}
	}
#ifdef DEBUG
	GL_CheckErrors();
#endif
#if !defined( OPENQ4_RENDERER_GLES_MODULE )
	if ( opts.format == FMT_RGB565 ) {
		glPixelStorei( GL_UNPACK_SWAP_BYTES, GL_FALSE );
	}
#endif
	if ( pixelPitch != 0 ) {
		glPixelStorei( GL_UNPACK_ROW_LENGTH, 0 );
	}

	if ( ( R_ImagePolicyActive() || imageConsumedLoad_t::Active(this) ) && !idImageUploadErrorScope::Defer() ) {
		GL_CheckErrors();
	}
	imageOperation.Succeeded();
}

/*
========================
idImage::SetPixel
========================
*/
void idImage::SetPixel( int mipLevel, int x, int y, const void * data, int dataSize ) {
	SubImageUpload( mipLevel, x, y, 0, 1, 1, data );
}

/*
========================
idImage::SetTexParameters
========================
*/
void idImage::SetTexParameters() {
	int target = GL_TEXTURE_2D;
	switch ( opts.textureType ) {
		case TT_2D:
			target = GL_TEXTURE_2D;
			break;
		case TT_CUBIC:
			target = GL_TEXTURE_CUBE_MAP_EXT;
			break;
		case TT_3D:
		case TT_2D_ARRAY:
			target = R_GLTextureTarget( opts.textureType );
			break;
		default:
			idLib::FatalError( "%s: bad texture type %d", GetName(), opts.textureType );
			return;
	}

	// Quake 4 normal maps are typically sampled from RGB, but some legacy ARB programs
	// read Nx from alpha. Keep alpha in sync for TD_BUMP without altering RGB channels.
	const bool duplicateBumpXToAlpha = ( usage == TD_BUMP && opts.colorFormat != CFM_NORMAL_DXT5 );

	// ALPHA, LUMINANCE, LUMINANCE_ALPHA, and INTENSITY have been removed
	// in OpenGL 3.2. In order to mimic those modes, we use the swizzle operators
	// Exported GL entry points do not imply texture swizzle support on a
	// legacy desktop context. ES 3.0 has swizzles in core under its own
	// version numbering; desktop contexts retain the actual-context gate.
	const bool esTextureSwizzle = glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES &&
		glConfig.backendCaps.glVersion >= 3.0f;
	if ( esTextureSwizzle || glConfig.backendCaps.glVersion >= 3.3f ||
		GLCapabilityProbe_HasExtension( "GL_ARB_texture_swizzle" ) ||
		GLCapabilityProbe_HasExtension( "GL_EXT_texture_swizzle" ) ) {
#if defined( OPENQ4_GL_SWIZZLED_LEGACY_FORMATS )
	if ( opts.colorFormat == CFM_GREEN_ALPHA ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_GREEN );
	} else if ( opts.format == FMT_LUM8 ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_ONE );
	} else if ( opts.format == FMT_L8A8 ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_GREEN );
	} else if ( opts.format == FMT_ALPHA ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_RED );
	} else if ( opts.format == FMT_INT8 ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_RED );
	} else if ( opts.format == FMT_XRGB8 ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_GREEN );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_BLUE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_ONE );
	} else if ( duplicateBumpXToAlpha ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_GREEN );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_BLUE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_RED );
	} else {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_GREEN );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_BLUE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_ALPHA );
	}
#else
	if ( opts.colorFormat == CFM_GREEN_ALPHA ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_GREEN );
	} else if ( opts.format == FMT_ALPHA ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_ONE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_RED );
	} else if ( duplicateBumpXToAlpha ) {
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_R, GL_RED );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_G, GL_GREEN );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_B, GL_BLUE );
		glTexParameteri( target, GL_TEXTURE_SWIZZLE_A, GL_RED );
	}
#endif
	}

	const bool hasMipChain = opts.numLevels > 1;

	const imageFilterState_t defaultFilter = R_GetDefaultImageFilterState();
	switch( filter ) {
		case TF_DEFAULT:
			if ( hasMipChain && defaultFilter.usesMipmaps ) {
				const int minFilter = defaultFilter.minLinear
					? ( defaultFilter.mipLinear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST )
					: ( defaultFilter.mipLinear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST );
				glTexParameterf( target, GL_TEXTURE_MIN_FILTER, minFilter );
			} else {
				glTexParameterf( target, GL_TEXTURE_MIN_FILTER, defaultFilter.minLinear ? GL_LINEAR : GL_NEAREST );
			}
			glTexParameterf( target, GL_TEXTURE_MAG_FILTER, defaultFilter.magLinear ? GL_LINEAR : GL_NEAREST );
			break;
		case TF_LINEAR:
			glTexParameterf( target, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
			glTexParameterf( target, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			break;
		case TF_NEAREST:
			glTexParameterf( target, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			glTexParameterf( target, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			break;
		default:
			common->FatalError( "%s: bad texture filter %d", GetName(), filter );
	}

	if ( glConfig.anisotropicAvailable ) {
		// only do aniso filtering on mip mapped images
		if ( filter == TF_DEFAULT && hasMipChain && defaultFilter.usesMipmaps && defaultFilter.minLinear ) {
			const float requestedAniso = static_cast<float>( Max( 1, image_anisotropy.GetInteger() ) );
			const float aniso = Min( requestedAniso, Max( 1.0f, glConfig.maxTextureAnisotropy ) );
			glTexParameterf( target, GL_TEXTURE_MAX_ANISOTROPY_EXT, aniso );
		} else {
			glTexParameterf( target, GL_TEXTURE_MAX_ANISOTROPY_EXT, 1 );
		}
	}
	// A temporally upscaled scene selects its mips for the smaller scene
	// target; a negative bias gives the resolve the detail back (REN-04).
	// GL 1.4 texture-object state: OpenGL ES has no such parameter.
	if ( glConfig.textureLODBiasAvailable && glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES ) {
		const bool biased = filter == TF_DEFAULT && hasMipChain && defaultFilter.usesMipmaps;
		glTexParameterf( target, GL_TEXTURE_LOD_BIAS, biased
			? static_cast<float>( SamplerLodBiasStep() ) / TEMPORAL_LOD_BIAS_STEPS_PER_MIP : 0.0f );
	}

	// Border clamp is optional on ES 3.0. When absent, use the authored
	// texture edge instead of leaving the driver's default repeat mode active.
	const bool borderClampSupported = glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES ||
		glConfig.backendCaps.glVersion >= 3.2f ||
		GLCapabilityProbe_HasExtension( "GL_EXT_texture_border_clamp" ) ||
		GLCapabilityProbe_HasExtension( "GL_OES_texture_border_clamp" );
	const GLenum borderWrap = borderClampSupported ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE;

	// set the wrap/clamp modes
	switch( repeat ) {
		case TR_REPEAT:
			glTexParameterf( target, GL_TEXTURE_WRAP_S, GL_REPEAT );
			glTexParameterf( target, GL_TEXTURE_WRAP_T, GL_REPEAT );
			break;
		case TR_MIRRORED_REPEAT:
			glTexParameterf( target, GL_TEXTURE_WRAP_S, GL_MIRRORED_REPEAT );
			glTexParameterf( target, GL_TEXTURE_WRAP_T, GL_MIRRORED_REPEAT );
			break;
		case TR_CLAMP_TO_ZERO: {
			float color[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			if ( borderClampSupported ) {
				glTexParameterfv(target, GL_TEXTURE_BORDER_COLOR, color );
			}
			glTexParameterf( target, GL_TEXTURE_WRAP_S, borderWrap );
			glTexParameterf( target, GL_TEXTURE_WRAP_T, borderWrap );
			}
			break;
		case TR_CLAMP_TO_ZERO_ALPHA: {
			float color[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if ( borderClampSupported ) {
				glTexParameterfv(target, GL_TEXTURE_BORDER_COLOR, color );
			}
			glTexParameterf( target, GL_TEXTURE_WRAP_S, borderWrap );
			glTexParameterf( target, GL_TEXTURE_WRAP_T, borderWrap );
			}
			break;
		case TR_CLAMP:
			glTexParameterf( target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			glTexParameterf( target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			break;
		default:
			common->FatalError( "%s: bad texture repeat %d", GetName(), repeat );
	}
	// A volume wraps its third coordinate as its second
	if ( opts.textureType == TT_3D ) {
		GLint wrapT = GL_REPEAT;
		glGetTexParameteriv( target, GL_TEXTURE_WRAP_T, &wrapT );
		glTexParameteri( target, GL_TEXTURE_WRAP_R, wrapT );
	}
}

void idImage::RefreshSamplerState() {
	if ( !IsLoaded() ) {
		return;
	}
	R_BindTextureForDirectAccess( R_GLTextureTarget( opts.textureType ), texnum );
	SetTexParameters();
}

// Declared in FramebufferSamples.h: the one test for multisample textures, so
// a target that would ask for them can stay single-sample instead.
bool R_GLMultisampleTexturesAvailable( void ) {
	return glTexImage2DMultisample != NULL && ( glConfig.backendCaps.glVersion >= 3.2f ||
		GLCapabilityProbe_HasExtension( "GL_ARB_texture_multisample" ) );
}

/*
========================
idImage::AllocImage

Every image will pass through this function. Allocates all the necessary MipMap levels for the 
Image, but doesn't put anything in them.

This should not be done during normal game-play, if you can avoid it.
========================
*/
void idImage::AllocImage() {
	renderImageOperation_t imageOperation( this );
	if ( !imageOperation.Allowed() ) return;

	GL_CheckErrors();
	PurgeImage();
	storageGeneration++;

	// Stock formats retain Quake 4's encoded-value lighting contract. Authored
	// PBR colour uses the explicit FMT_SRGBA8 case, isolated by image usage/cache
	// identity, so its decode/filtering cannot change classic materials.
	const bool useSRGBTextureDecode = false;

	switch ( opts.format ) {
	case FMT_SRGBA8:
		internalFormat = GL_SRGB8_ALPHA8;
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_RGBA8:
		internalFormat = useSRGBTextureDecode ? GL_SRGB8_ALPHA8 : GL_RGBA8;
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_RGBA16F:
		internalFormat = GL_RGBA16F;
		dataFormat = GL_RGBA;
		dataType = GL_HALF_FLOAT;
		break;
	case FMT_XRGB8:
#if defined( OPENQ4_RENDERER_GLES_MODULE )
		// XRGB source/cache pixels have four bytes. ES requires the upload
		// format to match storage; allocate RGBA and swizzle alpha to one.
		internalFormat = useSRGBTextureDecode ? GL_SRGB8_ALPHA8 : GL_RGBA8;
#else
		internalFormat = useSRGBTextureDecode ? GL_SRGB8 : GL_RGB;
#endif
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_RGB565:
		internalFormat = GL_RGB;
		dataFormat = GL_RGB;
		dataType = GL_UNSIGNED_SHORT_5_6_5;
		break;
	case FMT_ALPHA:
#if defined( OPENQ4_GL_SWIZZLED_LEGACY_FORMATS )
		internalFormat = GL_R8;
		dataFormat = GL_RED;
#else
		internalFormat = GL_ALPHA8;
		dataFormat = GL_ALPHA;
#endif
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_L8A8:
#if defined( OPENQ4_GL_SWIZZLED_LEGACY_FORMATS )
		internalFormat = GL_RG8;
		dataFormat = GL_RG;
#else
		internalFormat = GL_LUMINANCE8_ALPHA8;
		dataFormat = GL_LUMINANCE_ALPHA;
#endif
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_LUM8:
#if defined( OPENQ4_GL_SWIZZLED_LEGACY_FORMATS )
		internalFormat = GL_R8;
		dataFormat = GL_RED;
#else
		internalFormat = GL_LUMINANCE8;
		dataFormat = GL_LUMINANCE;
#endif
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_INT8:
#if defined( OPENQ4_GL_SWIZZLED_LEGACY_FORMATS )
		internalFormat = GL_R8;
		dataFormat = GL_RED;
#else
		internalFormat = GL_INTENSITY8;
		dataFormat = GL_LUMINANCE;
#endif
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_DXT1:
		internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_DXT5:
		internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_BC7:
		if ( !glConfig.bptcTextureCompressionAvailable ) {
			R_ImagePolicyObserveError( "Requested GL BC7/BPTC image format is unsupported" );
			// This used to be a fatal idLib::Error raised from inside texture
			// upload, i.e. in the middle of a map load. Every other BC7 gate in
			// the tree warns and degrades (R_BinaryImageHeaderSupportedByRenderer,
			// the lightgrid chunk loader), so match them: an unexpected BC7 image
			// on a driver without BPTC must cost one texture, not the session.
			common->Warning( "%s holds BC7/BPTC data but this renderer does not expose BPTC; uploading as uncompressed RGBA8", GetName() );
			opts.format = FMT_RGBA8;
			internalFormat = GL_RGBA8;
			dataFormat = GL_RGBA;
			dataType = GL_UNSIGNED_BYTE;
			break;
		}
		internalFormat = GL_COMPRESSED_RGBA_BPTC_UNORM;
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_BC6H_UF16:
	case FMT_BC6H_SF16:
		if ( !glConfig.bptcTextureCompressionAvailable ) {
			// Same shape as the BC7 gate above. The loaders decode BC6H to
			// RGBA16F on such a renderer (R_LoadPrecompressedDDS, the light-grid
			// pack loader, R_BinaryImageHeaderSupportedByRenderer), so reaching
			// here means a caller skipped them.
			R_ImagePolicyObserveError( "Requested GL BC6H/BPTC image format is unsupported" );
			common->Warning( "%s holds BC6H/BPTC data but this renderer does not expose BPTC; uploading as uncompressed RGBA16F", GetName() );
			opts.format = FMT_RGBA16F;
			internalFormat = GL_RGBA16F;
			dataFormat = GL_RGBA;
			dataType = GL_HALF_FLOAT;
			break;
		}
		internalFormat = opts.format == FMT_BC6H_SF16 ? GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT : GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT;
		dataFormat = GL_RGB;
		dataType = GL_HALF_FLOAT;
		break;
	case FMT_ETC2_RGB8:
	case FMT_ETC2_RGBA8:
	case FMT_EAC_RG11:
		if ( !glConfig.etc2TextureCompressionAvailable ) {
			R_ImagePolicyObserveError( "Requested GL ETC2/EAC image format is unsupported" );
			// Same shape as the BC7 gate above: degrade one texture rather than
			// take the session down from inside a mid-load upload. Reaching here
			// means a generated cache file outlived the context that produced
			// it, which R_BinaryImageHeaderSupportedByRenderer should have
			// caught first.
			common->Warning( "%s holds ETC2/EAC data but this renderer does not expose ETC2; uploading as uncompressed RGBA8", GetName() );
			opts.format = FMT_RGBA8;
			internalFormat = GL_RGBA8;
			dataFormat = GL_RGBA;
			dataType = GL_UNSIGNED_BYTE;
			break;
		}
		if ( opts.format == FMT_ETC2_RGB8 ) {
			internalFormat = GL_COMPRESSED_RGB8_ETC2;
		} else if ( opts.format == FMT_ETC2_RGBA8 ) {
			internalFormat = GL_COMPRESSED_RGBA8_ETC2_EAC;
		} else {
			internalFormat = GL_COMPRESSED_RG11_EAC;
		}
		dataFormat = GL_RGBA;
		dataType = GL_UNSIGNED_BYTE;
		break;
	case FMT_DEPTH:
#if defined( OPENQ4_RENDERER_GLES_MODULE )
		// ES rejects UNSIGNED_BYTE depth uploads, including storage-only NULL
		// uploads. Use a sized renderable depth format with a valid data type.
		internalFormat = GL_DEPTH_COMPONENT24;
		dataFormat = GL_DEPTH_COMPONENT;
		dataType = GL_UNSIGNED_INT;
#else
		internalFormat = GL_DEPTH_COMPONENT;
		dataFormat = GL_DEPTH_COMPONENT;
		dataType = GL_UNSIGNED_BYTE;
#endif
		break;
	case FMT_DEPTH_STENCIL:
		internalFormat = GL_DEPTH24_STENCIL8;
		dataFormat = GL_DEPTH_STENCIL;
		dataType = GL_UNSIGNED_INT_24_8;
		break;
	case FMT_X16:
		internalFormat = GL_INTENSITY16;
		dataFormat = GL_LUMINANCE;
		dataType = GL_UNSIGNED_SHORT;
		break;
	case FMT_Y16_X16:
		internalFormat = GL_LUMINANCE16_ALPHA16;
		dataFormat = GL_LUMINANCE_ALPHA;
		dataType = GL_UNSIGNED_SHORT;
		break;
	default:
		if ( R_ImagePolicyActive() ) { R_ImagePolicyObserveError( "Unhandled GL image format" ); return; }
		idLib::Error( "Unhandled image format %d in %s\n", opts.format, GetName() );
	}

	// if we don't have a rendering context, just return after we
	// have filled in the parms.  We must have the values set, or
	// an image match from a shader before OpenGL starts would miss
	// the generated texture
	if ( !tr.IsOpenGLRunning()) {
		return;
	}

	// generate the texture number
	glGenTextures( 1, (GLuint *)&texnum );
	assert( texnum != TEXTURE_NOT_LOADED );

	//----------------------------------------------------
	// allocate all the mip levels with NULL data
	//----------------------------------------------------

	int numSides;
	int target;
	int uploadTarget;
	bool wantsMSAA = ( opts.textureType == TT_2D && opts.numMSAASamples > 0 );
	if ( wantsMSAA ) {
		if ( !R_GLMultisampleTexturesAvailable() ) {
			R_ImagePolicyObserveError( "Requested GL image capability is unsupported" );
			common->Warning( "MSAA textures not supported, disabling for %s", GetName() );
			opts.numMSAASamples = 0;
			wantsMSAA = false;
		}
	}
	if ( opts.textureType == TT_2D ) {
// jmarshall
		if ( !wantsMSAA ) {
			target = uploadTarget = GL_TEXTURE_2D;
		}
		else {
			target = uploadTarget = GL_TEXTURE_2D_MULTISAMPLE;
		}
// jmarshall end
		numSides = 1;
	} else if ( opts.textureType == TT_CUBIC ) {
		target = GL_TEXTURE_CUBE_MAP_EXT;
		uploadTarget = GL_TEXTURE_CUBE_MAP_POSITIVE_X_EXT;
		numSides = 6;
	} else if ( opts.textureType == TT_3D || opts.textureType == TT_2D_ARRAY ) {
		target = uploadTarget = R_GLTextureTarget( opts.textureType );
		numSides = 1;
	} else {
		assert( !"opts.textureType" );
		target = uploadTarget = GL_TEXTURE_2D;
		numSides = 1;
	}

	R_BindTextureForDirectAccess( target, texnum );

	if ( wantsMSAA ) {
		int samples = opts.numMSAASamples;
#ifdef GL_MAX_SAMPLES
		GLint maxSamples = 0;
		glGetIntegerv( GL_MAX_SAMPLES, &maxSamples );
		if ( maxSamples > 0 && samples > maxSamples ) {
			common->Warning( "Requested %d MSAA samples, clamping to %d for %s", samples, maxSamples, GetName() );
			samples = maxSamples;
			opts.numMSAASamples = maxSamples;
		}
#endif
		glTexImage2DMultisample( GL_TEXTURE_2D_MULTISAMPLE, samples, internalFormat, opts.width, opts.height, GL_TRUE );
		GL_CheckErrors();
		imageOperation.Succeeded();
		return;
	}

	// Immutable storage allocates every level of a compressed image in one call
	// and uploads nothing. The per-level path below hands the driver an
	// uninitialized buffer of each level's full size (a 2011 workaround for
	// drivers that would not allocate otherwise), so every compressed texture
	// a map loads crossed to the driver twice, with two error queries per level.
	// Compressed images are only ever re-specified by PurgeImage + AllocImage,
	// which creates a new texture object.
	int fullChainLevels = 1;
	for ( int size = Max( Max( opts.width, opts.height ), opts.textureType == TT_3D ? opts.depth : 1 ); size > 1; size >>= 1 ) {
		fullChainLevels++;
	}

	// A volume or array allocates every level at once,
	// immutable where the context has texture storage, and uploads nothing.
	if ( opts.textureType == TT_3D || opts.textureType == TT_2D_ARRAY ) {
		const int depth = Max( 1, opts.depth );
		if ( opts.numLevels < 1 || opts.numLevels > fullChainLevels ) {
			R_ImagePolicyObserveError( "Requested GL layered image has an invalid level count" );
			common->Warning( "%s: %d levels for a %dx%dx%d image", GetName(), opts.numLevels, opts.width, opts.height, depth );
			glDeleteTextures( 1, (GLuint *)&texnum );
			R_GLStateCache().NotifyTextureDeleted( texnum );
			texnum = TEXTURE_NOT_LOADED;
			return;
		}
		if ( glConfig.backendCaps.hasTextureStorage ) {
			glTexStorage3D( target, opts.numLevels, internalFormat, opts.width, opts.height, depth );
		} else {
			for ( int level = 0; level < opts.numLevels; level++ ) {
				const int w = Max( 1, opts.width >> level );
				const int h = Max( 1, opts.height >> level );
				const int d = R_ImageLevelDepth( opts.textureType, depth, level );
				if ( IsCompressed() ) {
					glCompressedTexImage3D( target, level, internalFormat, w, h, d, 0,
						R_CompressedTextureSizeInBytes( opts.format, w, h ) * d, NULL );
				} else {
					glTexImage3D( target, level, internalFormat, w, h, d, 0, dataFormat, dataType, NULL );
				}
			}
		}
		const GLenum storageError = glGetError();
		if ( storageError != GL_NO_ERROR ) {
			// RGTC and S3TC are 2D block formats: core GL gives TEXTURE_3D
			// only BPTC among them, so a driver may refuse a compressed volume.
			R_ImagePolicyObserveError( "Requested GL layered image storage was refused" );
			common->Warning( "%s: OpenGL refused %dx%dx%d %s storage (0x%x)", GetName(), opts.width, opts.height, depth,
				opts.textureType == TT_3D ? "volume" : "array", storageError );
			glDeleteTextures( 1, (GLuint *)&texnum );
			R_GLStateCache().NotifyTextureDeleted( texnum );
			texnum = TEXTURE_NOT_LOADED;
			return;
		}
		glTexParameteri( target, GL_TEXTURE_MAX_LEVEL, opts.numLevels - 1 );
		SetTexParameters();
		GL_CheckErrors();
		imageOperation.Succeeded();
		return;
	}
	const bool immutableStorage = IsCompressed() && glConfig.backendCaps.hasTextureStorage
		&& opts.numLevels >= 1 && opts.numLevels <= fullChainLevels
		&& ( opts.textureType != TT_CUBIC || opts.width == opts.height );
	if ( immutableStorage ) {
		glTexStorage2D( target, opts.numLevels, internalFormat, opts.width,
			opts.textureType == TT_CUBIC ? opts.width : opts.height );
	}

	for ( int side = 0; side < numSides && !immutableStorage; side++ ) {
		int w = opts.width;
		int h = opts.height;
		if ( opts.textureType == TT_CUBIC ) {
			h = w;
		}
		for ( int level = 0; level < opts.numLevels; level++ ) {

			// clear out any previous error
			GL_CheckErrors();

			if ( IsCompressed() ) {
				const int compressedSize = R_CompressedTextureSizeInBytes( opts.format, w, h );

				// Even though the OpenGL specification allows the 'data' pointer to be NULL, for some
				// drivers we actually need to upload data to get it to allocate the texture.
				// However, on 32-bit systems we may fail to allocate a large block of memory for large
				// textures. We handle this case by using HeapAlloc directly and allowing the allocation
				// to fail in which case we simply pass down NULL to glCompressedTexImage2D and hope for the best.
				// As of 2011-10-6 using NVIDIA hardware and drivers we have to allocate the memory with HeapAlloc
				// with the exact size otherwise large image allocation (for instance for physical page textures)
				// may fail on Vista 32-bit.
				void * data = NULL;
#if defined(_WIN32)
				data = HeapAlloc( GetProcessHeap(), 0, compressedSize );
#else
				data = malloc( compressedSize );
#endif
				glCompressedTexImage2DARB( uploadTarget+side, level, internalFormat, w, h, 0, compressedSize, data );
				if ( data != NULL ) {
#if defined(_WIN32)
					HeapFree( GetProcessHeap(), 0, data );
#else
					free( data );
#endif
				}
			} else {
				glTexImage2D( uploadTarget + side, level, internalFormat, w, h, 0, dataFormat, dataType, NULL );
			}

			GL_CheckErrors();

			w = Max( 1, w >> 1 );
			h = Max( 1, h >> 1 );
		}
	}

	glTexParameteri( target, GL_TEXTURE_MAX_LEVEL, opts.numLevels - 1 );

	// see if we messed anything up
	GL_CheckErrors();

	SetTexParameters();

	GL_CheckErrors();

	imageOperation.Succeeded();
}

/*
========================
idImage::PurgeImage
========================
*/
void idImage::PurgeImage() {
	if ( !R_ImagePolicyContentMutation() ) return;
	InvalidateConsumedPolicy();
	if ( texnum != TEXTURE_NOT_LOADED ) {
		glDeleteTextures( 1, (GLuint *)&texnum );	// this should be the ONLY place it is ever called!
		R_GLStateCache().NotifyTextureDeleted( texnum );
		texnum = TEXTURE_NOT_LOADED;
	}
	// clear all the current binding caches, so the next bind will do a real one
	for ( int i = 0 ; i < MAX_MULTITEXTURE_UNITS ; i++ ) {
		backEnd.glState.tmu[i].current2DMap = TEXTURE_NOT_LOADED;
		backEnd.glState.tmu[i].currentCubeMap = TEXTURE_NOT_LOADED;
		backEnd.glState.tmu[i].current3DMap = TEXTURE_NOT_LOADED;
		backEnd.glState.tmu[i].current2DArrayMap = TEXTURE_NOT_LOADED;
	}
}

/*
========================
idImage::Resize
========================
*/
void idImage::Resize( int width, int height ) {
	if ( opts.width == width && opts.height == height ) {
		return;
	}
	if ( !R_ImagePolicyContentMutation() ) return;
	opts.width = width;
	opts.height = height;
	AllocImage();
}

/*
========================
idImage::RespecifyColorCopyTarget

See NeedsColorCopyRespecification. File textures load as immutable storage,
so the copy target gets a new texture object instead of a glTexImage2D.
========================
*/
void idImage::RespecifyColorCopyTarget( int width, int height ) {
	if ( width <= 0 || height <= 0 || !R_ImagePolicyContentMutation() ) return;
	opts.format = FMT_RGBA8;
	opts.numLevels = 1;
	opts.width = width;
	opts.height = height;
	AllocImage();
}
