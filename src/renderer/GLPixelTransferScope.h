// Copyright (C) 2026 DarkMatter Productions
#ifndef __GL_PIXEL_TRANSFER_SCOPE_H__
#define __GL_PIXEL_TRANSFER_SCOPE_H__

#include "GLStateCache.h"

// CPU image transfers must not inherit a streaming PBO, row stride, byte swap,
// or pixel offset from another pass. Restore the actual state, including the
// texture bindings used for readback, so diagnostic captures are transparent.
class idGLPixelTransferScope {
public:
	// OpenGL ES 3.0 has ten pixel-store names: no pack image height/skip, and
	// no byte swap or LSB-first at all. Querying or setting the desktop-only
	// six there raises GL_INVALID_ENUM and leaves the saved value undefined.
#if defined( OPENQ4_RENDERER_GLES_MODULE )
	enum { NUM_STORES = 10 };
#else
	enum { NUM_STORES = 16 };
#endif

	idGLPixelTransferScope() {
		glGetIntegerv( GL_ACTIVE_TEXTURE, &activeTexture );
		R_GLStateCache().SyncActiveTextureUnit( activeTexture - GL_TEXTURE0 );
		R_GLStateCache().ActiveTextureUnit( 0 );
		glGetIntegerv( GL_TEXTURE_BINDING_2D, &texture2D );
		glGetIntegerv( GL_TEXTURE_BINDING_CUBE_MAP, &textureCube );
		hasTexture3D = glConfig.texture3DAvailable;
		hasTexture2DArray = ( glConfig.backendCaps.glVersion >= 3.0f );
		texture3D = 0;
		texture2DArray = 0;
		if ( hasTexture3D ) {
			glGetIntegerv( GL_TEXTURE_BINDING_3D, &texture3D );
		}
		if ( hasTexture2DArray ) {
			glGetIntegerv( GL_TEXTURE_BINDING_2D_ARRAY, &texture2DArray );
		}
		glGetIntegerv( GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer );
		glGetIntegerv( GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer );
		R_GLStateCache().BindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		R_GLStateCache().BindBuffer( GL_PIXEL_UNPACK_BUFFER, 0 );
		for ( int i = 0; i < NUM_STORES; ++i ) {
			glGetIntegerv( StoreName( i ), &stores[i] );
			glPixelStorei( StoreName( i ), IsAlignment( i ) ? 1 : 0 );
		}
	}
	~idGLPixelTransferScope() {
		for ( int i = 0; i < NUM_STORES; ++i ) {
			glPixelStorei( StoreName( i ), stores[i] );
		}
		R_GLStateCache().BindBuffer( GL_PIXEL_PACK_BUFFER, packBuffer );
		R_GLStateCache().BindBuffer( GL_PIXEL_UNPACK_BUFFER, unpackBuffer );
		// Raw glBindTexture calls inside this scope may have diverged from
		// idGLStateCache on unit 0; invalidate before restoring the saved handles.
		R_GLStateCache().InvalidateTextureUnit( 0 );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D, texture2D );
		R_GLStateCache().BindTexture( 0, GL_TEXTURE_CUBE_MAP, textureCube );
		if ( hasTexture3D ) {
			R_GLStateCache().BindTexture( 0, GL_TEXTURE_3D, texture3D );
		}
		if ( hasTexture2DArray ) {
			R_GLStateCache().BindTexture( 0, GL_TEXTURE_2D_ARRAY, texture2DArray );
		}
		R_GLStateCache().ActiveTextureUnit( activeTexture - GL_TEXTURE0 );
	}
	static GLenum StoreName( int i ) {
		static const GLenum names[NUM_STORES] = {
			GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS,
			GL_PACK_SKIP_PIXELS,
#if !defined( OPENQ4_RENDERER_GLES_MODULE )
			GL_PACK_IMAGE_HEIGHT, GL_PACK_SKIP_IMAGES,
			GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST,
#endif
			GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS,
			GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT, GL_UNPACK_SKIP_IMAGES,
#if !defined( OPENQ4_RENDERER_GLES_MODULE )
			GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST
#endif
		};
		return names[i];
	}
	static bool IsAlignment( int i ) {
		const GLenum name = StoreName( i );
		return name == GL_PACK_ALIGNMENT || name == GL_UNPACK_ALIGNMENT;
	}
private:
	idGLPixelTransferScope( const idGLPixelTransferScope & ) = delete;
	idGLPixelTransferScope &operator=( const idGLPixelTransferScope & ) = delete;
	GLint activeTexture, texture2D, textureCube, texture3D, texture2DArray, packBuffer, unpackBuffer;
	bool hasTexture3D, hasTexture2DArray;
	GLint stores[NUM_STORES];
};

#endif
