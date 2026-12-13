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



#include <cstring>
#include <functional>

#include "tr_local.h"
#include "GaussianBlurCore.h"
#include "VolumetricLighting.h"
#include "draw_pbr.h"
#include "OpenGL/FramebufferSamples.h"
#include "CelShading.h"
#include "ClassicGuiDomain.h"
#include "ClassicCinematicPostDomain.h"
#include "ClassicSpecialFrameDomain.h"
#include "ClassicWorldAmbientDomain.h"
#include "ClassicFogBlendDomain.h"
#include "ModernClusteredLighting.h"
#include "ModernGLExecutor.h"
#include "ModernGLShaderLibrary.h"
#include "RendererMetrics.h"
#include "ScenePackets.h"
#include "MotionBlurCore.h"
#include "DepthOfFieldCore.h"
#include "ARBHeatHazeDepthReject.h"

#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#endif

static bool RB_ImageIsCurrentRender( const idImage *image ) {
	if ( image == NULL ) {
		return false;
	}

	if ( image == globalImages->currentRenderImage || image == globalImages->originalCurrentRenderImage ) {
		return true;
	}

	// asked for every image of every stage drawn: every name it can match
	// starts with the underscore of an engine-made image
	const char *name = image->GetName();
	if ( name == NULL || name[0] != '_' ) {
		return false;
	}

	return idStr::Icmpn( name, "_currentRender", 14 ) == 0;
}

static bool RB_ImageIsCurrentDepth( const idImage *image ) {
	if ( image == NULL ) {
		return false;
	}

	if ( image == globalImages->currentDepthImage ) {
		return true;
	}

	const char *name = image->GetName();
	if ( name == NULL || name[0] != '_' ) {
		return false;
	}

	return idStr::Icmpn( name, "_currentDepth", 13 ) == 0;
}

static bool RB_StageUsesCurrentRender( const shaderStage_t *stage ) {
	if ( stage == NULL ) {
		return false;
	}

	if ( RB_ImageIsCurrentRender( stage->texture.image ) ) {
		return true;
	}

	const newShaderStage_t *newStage = stage->newStage;
	if ( newStage == NULL ) {
		return false;
	}

	for ( int i = 0; i < newStage->numFragmentProgramImages; i++ ) {
		if ( RB_ImageIsCurrentRender( newStage->fragmentProgramImages[i] ) ) {
			return true;
		}
	}

	for ( int i = 0; i < newStage->numShaderTextures; i++ ) {
		if ( RB_ImageIsCurrentRender( newStage->shaderTextureImages[i] ) ) {
			return true;
		}
	}

	return false;
}

static bool RB_StageUsesCurrentDepth( const shaderStage_t *stage ) {
	if ( stage == NULL ) {
		return false;
	}

	if ( RB_ImageIsCurrentDepth( stage->texture.image ) ) {
		return true;
	}

	const newShaderStage_t *newStage = stage->newStage;
	if ( newStage == NULL ) {
		return false;
	}

	for ( int i = 0; i < newStage->numFragmentProgramImages; i++ ) {
		if ( RB_ImageIsCurrentDepth( newStage->fragmentProgramImages[i] ) ) {
			return true;
		}
	}

	for ( int i = 0; i < newStage->numShaderTextures; i++ ) {
		if ( RB_ImageIsCurrentDepth( newStage->shaderTextureImages[i] ) ) {
			return true;
		}
	}

	return false;
}

static bool RB_MaterialUsesCurrentDepth( const idMaterial *material ) {
	if ( material == NULL ) {
		return false;
	}

	const int stageCount = material->GetNumStages();
	for ( int i = 0; i < stageCount; i++ ) {
		if ( RB_StageUsesCurrentDepth( material->GetStage( i ) ) ) {
			return true;
		}
	}

	return false;
}

static bool RB_MaterialUsesCurrentRender( const idMaterial *material ) {
	if ( material == NULL ) {
		return false;
	}
	if ( material->TestMaterialFlag( MF_NEED_CURRENT_RENDER ) ) {
		return true;
	}

	const int stageCount = material->GetNumStages();
	for ( int i = 0; i < stageCount; i++ ) {
		if ( RB_StageUsesCurrentRender( material->GetStage( i ) ) ) {
			return true;
		}
	}

	return false;
}

static idCVar r_postProcessCaptureOnDemand( "r_postProcessCaptureOnDemand", "1", CVAR_RENDERER | CVAR_BOOL,
	"copy the view into _currentRender for a post-process pass only when a material in the pass samples it; 0 = copy it for every post-process pass" );
static idCVar r_lightGridDepthOnDemand( "r_lightGridDepthOnDemand", "1", CVAR_RENDERER | CVAR_BOOL,
	"copy the depth buffer for the light grid pass only in a 3D view of a world with a light grid, and keep that copy across the fog pass; 0 = copy it in every view and again after fog" );

typedef bool ( *rbShaderPassSurfFilter_t )( const drawSurf_t *surf );

static bool RB_DrawSurfNeedsLegacyFeedback( const drawSurf_t *surf ) {
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) {
		return false;
	}
	if ( RB_DrawSurfHasSoftParticleStage( surf ) ) {
		return true;
	}
	return material->TestMaterialFlag( MF_NEED_CURRENT_RENDER )
		|| material->HasSubview()
		|| material->GetSort() == SS_SUBVIEW;
}

static bool RB_DrawSurfIsDecalMaterialPass( const drawSurf_t *surf ) {
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) {
		return false;
	}
	return surf->decalColorCache != NULL
		|| ( material->GetSort() >= SS_DECAL && material->GetSort() < SS_FAR );
}

static bool RB_DrawSurfIsPreFogMaterialPass( const drawSurf_t *surf ) {
	if ( R_ClassicGuiDomain_IsLegacyInWorldDrawOwned( backEnd.viewDef,
			CLASSIC_GUI_DOMAIN_BACKEND_GL, surf ) ) {
		return false;
	}
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) {
		return false;
	}
	if ( RB_DrawSurfIsDecalMaterialPass( surf ) ) {
		return !r_skipDecals.GetBool();
	}
	return material->GetSort() < SS_MEDIUM;
}

static bool RB_DrawSurfIsPostFogMaterialPass( const drawSurf_t *surf ) {
	if ( R_ClassicGuiDomain_IsLegacyInWorldDrawOwned( backEnd.viewDef,
			CLASSIC_GUI_DOMAIN_BACKEND_GL, surf ) ) {
		return false;
	}
	const idMaterial *material = surf != NULL ? surf->material : NULL;
	if ( material == NULL ) {
		return false;
	}
	return material->GetSort() >= SS_MEDIUM && material->GetSort() < SS_POST_PROCESS;
}

static bool RB_DrawSurfNeedsPreFogLegacyFeedback( const drawSurf_t *surf ) {
	return RB_DrawSurfNeedsLegacyFeedback( surf ) && RB_DrawSurfIsPreFogMaterialPass( surf );
}

static bool RB_DrawSurfNeedsPostFogLegacyFeedback( const drawSurf_t *surf ) {
	return RB_DrawSurfNeedsLegacyFeedback( surf ) && RB_DrawSurfIsPostFogMaterialPass( surf );
}

// REN-02: a corridor-owned classic surface's additive overlay stages (glows),
// or a delegated unlit/translucent classic ambient surface, which the modern
// forward pass leaves for this walk over the composed frame in sort order.
static bool RB_DrawSurfIsModernClassicOverlay( const drawSurf_t *surf ) {
	return RB_DrawSurfIsPreFogMaterialPass( surf ) && R_ModernGLExecutor_ClassicOverlaySurface( surf );
}

static bool RB_DrawSurfIsModernClassicPreFogAmbient( const drawSurf_t *surf ) {
	return RB_DrawSurfIsPreFogMaterialPass( surf ) && R_ModernGLExecutor_ClassicAmbientSurface( surf );
}

static bool RB_DrawSurfIsModernClassicPostFogAmbient( const drawSurf_t *surf ) {
	return RB_DrawSurfIsPostFogMaterialPass( surf ) && R_ModernGLExecutor_ClassicAmbientSurface( surf );
}

// One walk in sort order for everything the classic walker still draws inside
// a modern-owned pre-fog or post-fog ambient pass.
static bool RB_DrawSurfNeedsPreFogLegacyDraw( const drawSurf_t *surf ) {
	return RB_DrawSurfNeedsPreFogLegacyFeedback( surf )
		|| RB_DrawSurfIsModernClassicOverlay( surf )
		|| RB_DrawSurfIsModernClassicPreFogAmbient( surf );
}

static bool RB_DrawSurfNeedsPostFogLegacyDraw( const drawSurf_t *surf ) {
	return RB_DrawSurfNeedsPostFogLegacyFeedback( surf )
		|| RB_DrawSurfIsModernClassicPostFogAmbient( surf );
}

static bool RB_HasLegacyFeedbackDrawSurfs( drawSurf_t **drawSurfs, int numDrawSurfs, rbShaderPassSurfFilter_t filter = NULL ) {
	for ( int i = 0; i < numDrawSurfs; ++i ) {
		if ( filter != NULL && !filter( drawSurfs[i] ) ) {
			continue;
		}
		if ( RB_DrawSurfNeedsLegacyFeedback( drawSurfs[i] ) ) {
			return true;
		}
	}
	return false;
}

static const idVec4 RB_STOCK_COLOR_MATRIX_ROWS[3] = {
	idVec4( 1.0f, 0.0f, 0.0f, 0.0f ),
	idVec4( 0.0f, 1.0f, 0.0f, 0.0f ),
	idVec4( 0.0f, 0.0f, 1.0f, 0.0f )
};

enum md5rFogProgramParameter_t {
	MD5R_BASIC_FOG_VPROG_BASE = ARB2_MD5R_BASIC_FOG_VPROG_BASE,
	MD5R_FOG_DISTANCE_PLANE_PARAM = 93,
	MD5R_FOG_DISTANCE_BIAS_PARAM,
	MD5R_FOG_ENTER_PLANE_T_PARAM,
	MD5R_FOG_ENTER_PLANE_S_PARAM
};

static rbStockGaussianTables_t rbStockGaussianTables = { -1, -1 };
idPlane fogTexGenPlanes[4];

static float RB_FogDistanceScale( float alpha ) {
	if ( alpha <= 1.0f ) {
		return -0.5f / DEFAULT_FOG_DISTANCE;
	}

	return -0.5f / alpha;
}

static void RB_UpdateStockGLSLShaderConstantCache() {
	if ( backEnd.viewDef == NULL ) {
		return;
	}

	const int viewportWidth = Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
	const int viewportHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
	RB_UpdateStockGaussianTables( viewportWidth, viewportHeight, rbStockGaussianTables );
}

bool RB_BindGLSLShaderParm( glslShaderParmBinding_t binding, int location, const shaderStage_t *stage, const drawInteraction_t *din ) {
	if ( location < 0 || backEnd.viewDef == NULL ) {
		return false;
	}

	switch ( binding ) {
	case GLSL_SHADERPARM_LOCAL_LIGHT_ORIGIN:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->localLightOrigin.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_LOCAL_VIEW_ORIGIN:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->localViewOrigin.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_LIGHT_PROJECT_S:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->lightProjection[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_LIGHT_PROJECT_T:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->lightProjection[1].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_LIGHT_PROJECT_Q:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->lightProjection[2].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_LIGHT_FALLOFF_S:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->lightProjection[3].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_BUMP_MATRIX_S:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->bumpMatrix[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_BUMP_MATRIX_T:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->bumpMatrix[1].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_DIFFUSE_MATRIX_S:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->diffuseMatrix[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_DIFFUSE_MATRIX_T:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->diffuseMatrix[1].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_SPECULAR_MATRIX_S:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->specularMatrix[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_SPECULAR_MATRIX_T:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->specularMatrix[1].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_DIFFUSE_COLOR:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->diffuseColor.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_SPECULAR_COLOR:
		if ( din == NULL ) {
			return false;
		}
		glUniform4fvARB( location, 1, din->specularColor.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_VIEW_ORIGIN: {
		idVec4 viewOrigin;
		viewOrigin.ToVec3() = backEnd.viewDef->renderView.vieworg;
		viewOrigin.w = 1.0f;
		glUniform4fvARB( location, 1, viewOrigin.ToFloatPtr() );
		return true;
	}
	case GLSL_SHADERPARM_COLOR_MATRIX0:
		glUniform4fvARB( location, 1, RB_STOCK_COLOR_MATRIX_ROWS[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_COLOR_MATRIX1:
		glUniform4fvARB( location, 1, RB_STOCK_COLOR_MATRIX_ROWS[1].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_COLOR_MATRIX2:
		glUniform4fvARB( location, 1, RB_STOCK_COLOR_MATRIX_ROWS[2].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_COLOR_MODULATE:
		if ( din == NULL && stage == NULL ) {
			return false;
		}
		switch ( din != NULL ? din->vertexColor : stage->vertexColor ) {
		case SVC_IGNORE:
			glUniform4fvARB( location, 1, vec4_zero.ToFloatPtr() );
			break;
		case SVC_MODULATE:
			glUniform4fvARB( location, 1, colorWhite.ToFloatPtr() );
			break;
		case SVC_INVERSE_MODULATE: {
			const idVec4 negOne( -1.0f, -1.0f, -1.0f, -1.0f );
			glUniform4fvARB( location, 1, negOne.ToFloatPtr() );
			break;
		}
		}
		return true;
	case GLSL_SHADERPARM_COLOR_ADD:
		if ( din == NULL && stage == NULL ) {
			return false;
		}
		switch ( din != NULL ? din->vertexColor : stage->vertexColor ) {
		case SVC_MODULATE:
			glUniform4fvARB( location, 1, vec4_zero.ToFloatPtr() );
			break;
		case SVC_IGNORE:
		case SVC_INVERSE_MODULATE:
			glUniform4fvARB( location, 1, colorWhite.ToFloatPtr() );
			break;
		}
		return true;
	case GLSL_SHADERPARM_PROJECTION_ROW_0:
	case GLSL_SHADERPARM_PROJECTION_ROW_1:
	case GLSL_SHADERPARM_PROJECTION_ROW_2:
	case GLSL_SHADERPARM_PROJECTION_ROW_3: {
		const int row = binding - GLSL_SHADERPARM_PROJECTION_ROW_0;
		idVec4 projectionRow(
			backEnd.viewDef->projectionMatrix[row + 0],
			backEnd.viewDef->projectionMatrix[row + 4],
			backEnd.viewDef->projectionMatrix[row + 8],
			backEnd.viewDef->projectionMatrix[row + 12] );
		glUniform4fvARB( location, 1, projectionRow.ToFloatPtr() );
		return true;
	}
	case GLSL_SHADERPARM_MODEL_ROW_0:
	case GLSL_SHADERPARM_MODEL_ROW_1:
	case GLSL_SHADERPARM_MODEL_ROW_2: {
		const viewEntity_t *space = din != NULL && din->surf != NULL ? din->surf->space : backEnd.currentSpace;
		if ( space == NULL ) {
			return false;
		}
		const int row = binding - GLSL_SHADERPARM_MODEL_ROW_0;
		idVec4 modelRow(
			space->modelMatrix[row + 0],
			space->modelMatrix[row + 4],
			space->modelMatrix[row + 8],
			space->modelMatrix[row + 12] );
		glUniform4fvARB( location, 1, modelRow.ToFloatPtr() );
		return true;
	}
	case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS:
		RB_UpdateStockGLSLShaderConstantCache();
		glUniform4fvARB( location, RB_STOCK_GAUSSIAN_SAMPLE_COUNT, rbStockGaussianTables.sampleOffsets[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_HORIZONTAL:
		RB_UpdateStockGLSLShaderConstantCache();
		glUniform4fvARB( location, RB_STOCK_GAUSSIAN_SAMPLE_COUNT, rbStockGaussianTables.sampleOffsetsHorizontal[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_OFFSETS_VERTICAL:
		RB_UpdateStockGLSLShaderConstantCache();
		glUniform4fvARB( location, RB_STOCK_GAUSSIAN_SAMPLE_COUNT, rbStockGaussianTables.sampleOffsetsVertical[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS:
		RB_UpdateStockGLSLShaderConstantCache();
		glUniform4fvARB( location, RB_STOCK_GAUSSIAN_SAMPLE_COUNT, rbStockGaussianTables.sampleWeights[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_GAUSSIAN_SAMPLE_WEIGHTS2:
		RB_UpdateStockGLSLShaderConstantCache();
		glUniform4fvARB( location, RB_STOCK_GAUSSIAN_SAMPLE_COUNT, rbStockGaussianTables.sampleWeights2[0].ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_POSTPROCESS_INV_TEX_SIZE: {
		const GLfloat invTexSize[2] = {
			backEnd.postProcessTexelSize.x,
			backEnd.postProcessTexelSize.y
		};
		glUniform2fvARB( location, 1, invTexSize );
		return true;
	}
	case GLSL_SHADERPARM_POSTPROCESS_TEX_SIZE: {
		const GLfloat texSize[2] = {
			backEnd.postProcessTexelSize.z,
			backEnd.postProcessTexelSize.w
		};
		glUniform2fvARB( location, 1, texSize );
		return true;
	}
	case GLSL_SHADERPARM_POSTPROCESS_SOURCE_COLOR_SPACE:
		glUniform4fvARB( location, 1, backEnd.postProcessSourceColorSpace.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_POSTPROCESS_SMAA_QUALITY:
		glUniform4fvARB( location, 1, backEnd.postProcessSMAAQuality.ToFloatPtr() );
		return true;
	case GLSL_SHADERPARM_CURRENT_RENDER_VIEWPORT_ORIGIN: {
		const GLfloat viewportOrigin[2] = {
			static_cast<GLfloat>( backEnd.viewDef->viewport.x1 ),
			static_cast<GLfloat>( backEnd.viewDef->viewport.y1 )
		};
		glUniform2fvARB( location, 1, viewportOrigin );
		return true;
	}
	case GLSL_SHADERPARM_CURRENT_RENDER_VIEWPORT_SIZE: {
		const GLfloat viewportSize[2] = {
			static_cast<GLfloat>( Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 ) ),
			static_cast<GLfloat>( Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 ) )
		};
		glUniform2fvARB( location, 1, viewportSize );
		return true;
	}
	case GLSL_SHADERPARM_CURRENT_RENDER_TEXTURE_SCALE: {
		const int viewportWidth = Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
		const int viewportHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
		int textureWidth = viewportWidth;
		int textureHeight = viewportHeight;

		if ( globalImages->currentRenderImage != NULL ) {
			textureWidth = Max( 1, globalImages->currentRenderImage->GetOpts().width );
			textureHeight = Max( 1, globalImages->currentRenderImage->GetOpts().height );
		}

		const GLfloat textureScale[2] = {
			static_cast<GLfloat>( viewportWidth ) / static_cast<GLfloat>( textureWidth ),
			static_cast<GLfloat>( viewportHeight ) / static_cast<GLfloat>( textureHeight )
		};
		glUniform2fvARB( location, 1, textureScale );
		return true;
	}
	case GLSL_SHADERPARM_REGISTERS:
	default:
		return false;
	}
}

idImage *RB_ResolveGLSLShaderTextureImage( const newShaderStage_t *stage, int slot, const drawInteraction_t *din ) {
	if ( stage == NULL || slot < 0 || slot >= stage->numShaderTextures ) {
		return NULL;
	}

	switch ( stage->shaderTextureBindings[slot] ) {
	case GLSL_SHADERTEXTURE_LIGHT_FALLOFF:
		if ( din != NULL && din->lightFalloffImage != NULL ) {
			return din->lightFalloffImage;
		}
		return globalImages->whiteImage;
	case GLSL_SHADERTEXTURE_LIGHT_IMAGE:
		if ( din != NULL && din->lightImage != NULL ) {
			return din->lightImage;
		}
		return globalImages->whiteImage;
	case GLSL_SHADERTEXTURE_AMBIENT_NORMAL_MAP:
		return globalImages->ambientNormalMap ? globalImages->ambientNormalMap : globalImages->defaultImage;
	case GLSL_SHADERTEXTURE_NORMAL_CUBE_MAP:
		return globalImages->normalCubeMapImage ? globalImages->normalCubeMapImage : globalImages->defaultImage;
	case GLSL_SHADERTEXTURE_SPECULAR_TABLE:
		return globalImages->specularTableImage ? globalImages->specularTableImage : globalImages->defaultImage;
	case GLSL_SHADERTEXTURE_IMAGE:
	default:
		if ( din != NULL
			&& RB_FlatDiffuseSurfaceActive( din->surf )
			&& idStr::Icmp( stage->shaderTextureNames[slot], "DiffuseMap" ) == 0 ) {
			return globalImages->whiteImage;
		}
		return stage->shaderTextureImages[slot];
	}
}

/*
==================
RB_GLSLShaderTextureBindOrder / RB_BindGLSLShaderTexture / RB_UnbindGLSLShaderTexture

A GLSL stage names up to MAX_SHADER_TEXTURES samplers, more than the
MAX_MULTITEXTURE_UNITS units backEnd.glState tracks: the tracker also drives
fixed-function and client texture-coordinate state, which stops at eight units
on common drivers (GL_MAX_TEXTURE_COORDS). A slot within the tracked units binds
through GL_SelectTexture and idImage::Bind as ever; one past them is bound to its
image unit directly (idImage::BindUntracked) and unbound after the draw.

Setting a texture's sampler state binds it to the selected tracked unit, so the
slots past the tracked units are bound first, through unit 0, before the tracked
slots take their units: RB_GLSLShaderTextureBindOrder gives the slot to bind at
each step.
==================
*/
int RB_GLSLShaderTextureBindOrder( int numShaderTextures, int index ) {
	const int untracked = Max( 0, numShaderTextures - MAX_MULTITEXTURE_UNITS );
	return index < untracked ? MAX_MULTITEXTURE_UNITS + index : index - untracked;
}

void RB_BindGLSLShaderTexture( const newShaderStage_t *stage, int slot, idImage *image, bool selectClient ) {
	if ( stage == NULL || image == NULL || slot < 0 || slot >= stage->numShaderTextures ) {
		return;
	}
	if ( slot < MAX_MULTITEXTURE_UNITS ) {
		if ( selectClient ) {
			GL_SelectTexture( slot );
		} else {
			GL_SelectTextureNoClient( slot );
		}
		image->SetSamplerState( stage->shaderTextureFilters[slot], stage->shaderTextureRepeats[slot] );
		image->Bind();
	} else {
		if ( slot >= glConfig.backendCaps.maxTextureImageUnits ) {
			static bool warned = false;
			if ( !warned ) {
				common->Warning( "GLSL program '%s' samples texture unit %d; this context has %d",
					stage->glslProgramName, slot, glConfig.backendCaps.maxTextureImageUnits );
				warned = true;
			}
			return;
		}
		if ( selectClient ) {
			GL_SelectTexture( 0 );
		} else {
			GL_SelectTextureNoClient( 0 );
		}
		image->SetSamplerState( stage->shaderTextureFilters[slot], stage->shaderTextureRepeats[slot] );
		image->BindUntracked( slot );
	}
	RB_GLSLStageSampler( stage, stage->shaderTextureLocations[slot], slot );
}

void RB_UnbindGLSLShaderTexture( int slot, bool selectClient ) {
	if ( slot < 0 ) {
		return;
	}
	if ( slot < MAX_MULTITEXTURE_UNITS ) {
		if ( selectClient ) {
			GL_SelectTexture( slot );
		} else {
			GL_SelectTextureNoClient( slot );
		}
		globalImages->BindNull();
	} else if ( slot < glConfig.backendCaps.maxTextureImageUnits ) {
		R_BindUntrackedTextureUnit( slot, 0, 0 );
	}
}

static inline void RB_SetStageVertexColorPointer( const drawSurf_t *surf, int stage, idDrawVert *ac ) {
	if ( surf->decalColorCache != NULL && stage >= 0 && stage < surf->decalColorStageCount && surf->decalColorStride > 0 ) {
		void *colorData = vertexCache.Position( surf->decalColorCache );
		glColorPointer( 4, GL_UNSIGNED_BYTE, 0, RB_DrawVertAttributePointer( colorData, surf->decalColorOffset + stage * surf->decalColorStride ) );
		return;
	}

	glColorPointer( 4, GL_UNSIGNED_BYTE, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, color ) ) );
}

static bool RB_UseAlphaToCoverage( const idMaterial *shader ) {
	if ( !r_msaaAlphaToCoverage.GetBool() ) {
		return false;
	}

	if ( shader == NULL || shader->Coverage() != MC_PERFORATED ) {
		return false;
	}

	if ( !( GLEW_ARB_multisample || GLEW_VERSION_1_3 ) ) {
		return false;
	}

	if ( backEnd.renderTexture == NULL || backEnd.renderTexture->GetNumColorImages() <= 0 ) {
		return false;
	}

	idImage *colorImage = backEnd.renderTexture->GetColorImage( 0 );
	if ( colorImage == NULL ) {
		return false;
	}

	return colorImage->GetOpts().numMSAASamples > 1;
}

/*
Shared GLSL programs.

A material stage names its program by file, and many stages name the same one:
a converted Quake Champions map has 87-228 stages on one surface program. Each
stage used to compile and link a copy of its own as materials first came into
view. Material stages now share one linked program per source pair (keyed by
the paths and the text, so a reload with changed text links again); the stages
the back end builds for itself (SSAO, bloom and the rest) keep their own,
because they set their uniforms directly.

A shared program also records the last value written to each uniform, so a draw
uploads only the parameters that differ from the last draw with that program.
Uniform values live in the program object, so the record holds across
glUseProgram changes as long as every write to the program goes through
RB_GLSLStageUniform / RB_GLSLStageSampler; a uniform written any other way is
forgotten with RB_GLSLStageForgetUniform.

r_glslSharePrograms 0 links one program per stage again (for programs loaded
after the change: reloadGLSLprograms); r_glslSkipRedundantUniforms 0 uploads
every value on every draw. listGLSLPrograms prints what is held.
*/
static idCVar r_glslSharePrograms( "r_glslSharePrograms", "1", CVAR_RENDERER | CVAR_BOOL,
	"1 = material stages naming the same GLSL sources share one linked program; applies to programs loaded afterwards (reloadGLSLprograms)" );
static idCVar r_glslSkipRedundantUniforms( "r_glslSkipRedundantUniforms", "1", CVAR_RENDERER | CVAR_BOOL,
	"1 = skip uploading a material GLSL uniform that already holds the value" );

typedef struct {
	idStr				key;				// vertex path, fragment path, source hash (and the stage, when unshared)
	GLhandleARB			program;
	GLhandleARB			vertexShader;
	GLhandleARB			fragmentShader;
	int					generation;			// tr.glContextGeneration it was linked in
	int					refs;				// stages holding it
	bool				valid;				// false: the sources failed, and the failure is shared too
	int					uploads;			// uniform writes made and skipped (statistics)
	int					skipped;
	idList<float>		values;				// 4 per location
	idList<byte>		components;			// 0 = unknown, 1..4 floats, 5 = a sampler unit
} rbSharedGLSLProgram_t;

static idList<rbSharedGLSLProgram_t *> rbSharedGLSLPrograms;
static int rbGLSLProgramLinks;				// programs linked since start-up
static const int RB_GLSL_UNIFORM_CACHE_LOCATIONS = 1024;

static void RB_DeleteGLSLObjects( GLhandleARB program, GLhandleARB vertexShader, GLhandleARB fragmentShader, int generation ) {
	// only delete handles compiled in the current context generation; handles
	// from a destroyed context died with it and their names may alias live
	// objects in this one (partial restarts keep the context, so the
	// generation matches and the delete still runs)
	if ( program == 0 || !glConfig.isInitialized || generation != tr.glContextGeneration ) {
		return;
	}
	if ( vertexShader != 0 ) {
		glDetachObjectARB( program, vertexShader );
		glDeleteObjectARB( vertexShader );
	}
	if ( fragmentShader != 0 ) {
		glDetachObjectARB( program, fragmentShader );
		glDeleteObjectARB( fragmentShader );
	}
	glDeleteObjectARB( program );
}

static rbSharedGLSLProgram_t *RB_SharedGLSLProgram( const newShaderStage_t *stage ) {
	if ( stage == NULL || stage->glslSharedProgram <= 0 || stage->glslSharedProgram > rbSharedGLSLPrograms.Num() ) {
		return NULL;
	}
	return rbSharedGLSLPrograms[stage->glslSharedProgram - 1];
}

static void RB_ReleaseSharedGLSLProgram( int handle ) {
	if ( handle <= 0 || handle > rbSharedGLSLPrograms.Num() ) {
		return;
	}
	rbSharedGLSLProgram_t *shared = rbSharedGLSLPrograms[handle - 1];
	if ( shared == NULL || --shared->refs > 0 ) {
		return;
	}
	if ( shared->valid ) {
		RB_DeleteGLSLObjects( shared->program, shared->vertexShader, shared->fragmentShader, shared->generation );
	}
	delete shared;
	rbSharedGLSLPrograms[handle - 1] = NULL;
}

static void RB_FreeGLSLProgram( newShaderStage_t *stage ) {
	if ( stage == NULL ) {
		return;
	}

	if ( stage->glslSharedProgram != 0 ) {
		RB_ReleaseSharedGLSLProgram( stage->glslSharedProgram );
	} else {
		RB_DeleteGLSLObjects( (GLhandleARB)stage->glslProgramObject, (GLhandleARB)stage->glslVertexShaderObject,
			(GLhandleARB)stage->glslFragmentShaderObject, stage->glslProgramGeneration );
	}

	stage->glslProgramObject = 0;
	stage->glslVertexShaderObject = 0;
	stage->glslFragmentShaderObject = 0;
	stage->glslSharedProgram = 0;
	stage->glslProgramLoaded = false;
	stage->glslProgramValid = false;
	stage->glslProgramGeneration = 0;
}

void R_FreeGLSLProgram( newShaderStage_t *stage ) {
	RB_FreeGLSLProgram( stage );
}

// Records a write to a shared program's uniform; false when the program already
// holds the value and the write can be skipped.
static bool RB_SharedGLSLUniformChanged( const newShaderStage_t *stage, int location, int components, const float *value ) {
	rbSharedGLSLProgram_t *shared = RB_SharedGLSLProgram( stage );
	if ( shared == NULL || location < 0 || location >= RB_GLSL_UNIFORM_CACHE_LOCATIONS ) {
		return true;
	}
	if ( location >= shared->components.Num() ) {
		const int oldNum = shared->components.Num();
		shared->components.SetNum( location + 1 );
		shared->values.SetNum( ( location + 1 ) * 4 );
		for ( int i = oldNum; i <= location; i++ ) {
			shared->components[i] = 0;
		}
	}
	float *held = &shared->values[location * 4];
	const int count = components == 5 ? 1 : components;
	if ( r_glslSkipRedundantUniforms.GetBool() && shared->components[location] == components
			&& memcmp( held, value, count * sizeof( float ) ) == 0 ) {
		shared->skipped++;
		return false;
	}
	shared->components[location] = (byte)components;
	memcpy( held, value, count * sizeof( float ) );
	shared->uploads++;
	return true;
}

void RB_GLSLStageUniform( const newShaderStage_t *stage, int location, int numComponents, const float *value ) {
	if ( location < 0 || numComponents <= 0 ) {
		return;
	}
	numComponents = Min( numComponents, 4 );
	if ( !RB_SharedGLSLUniformChanged( stage, location, numComponents, value ) ) {
		return;
	}
	switch ( numComponents ) {
	case 1:
		glUniform1fvARB( location, 1, value );
		break;
	case 2:
		glUniform2fvARB( location, 1, value );
		break;
	case 3:
		glUniform3fvARB( location, 1, value );
		break;
	default:
		glUniform4fvARB( location, 1, value );
		break;
	}
}

void RB_GLSLStageSampler( const newShaderStage_t *stage, int location, int unit ) {
	if ( location < 0 ) {
		return;
	}
	const float value = (float)unit;
	if ( RB_SharedGLSLUniformChanged( stage, location, 5, &value ) ) {
		glUniform1iARB( location, unit );
	}
}

void RB_GLSLStageForgetUniform( const newShaderStage_t *stage, int location ) {
	rbSharedGLSLProgram_t *shared = RB_SharedGLSLProgram( stage );
	if ( shared != NULL && location >= 0 && location < shared->components.Num() ) {
		shared->components[location] = 0;
	}
}

// The shared program linked in this context for a key, or 0.
static int RB_FindSharedGLSLProgram( const idStr &key ) {
	for ( int i = 0; i < rbSharedGLSLPrograms.Num(); i++ ) {
		const rbSharedGLSLProgram_t *shared = rbSharedGLSLPrograms[i];
		// one linked in a context that is gone is not reused: its handles died
		// with it, and the stages still holding it link again in this one
		if ( shared != NULL && shared->generation == tr.glContextGeneration && shared->key == key ) {
			return i + 1;
		}
	}
	return 0;
}

static int RB_AddSharedGLSLProgram( rbSharedGLSLProgram_t *shared ) {
	for ( int i = 0; i < rbSharedGLSLPrograms.Num(); i++ ) {
		if ( rbSharedGLSLPrograms[i] == NULL ) {
			rbSharedGLSLPrograms[i] = shared;
			return i + 1;
		}
	}
	rbSharedGLSLPrograms.Append( shared );
	return rbSharedGLSLPrograms.Num();
}

void R_ListGLSLPrograms_f( const idCmdArgs &args ) {
	(void)args;
	int programs = 0, stages = 0;
	for ( int i = 0; i < rbSharedGLSLPrograms.Num(); i++ ) {
		const rbSharedGLSLProgram_t *shared = rbSharedGLSLPrograms[i];
		if ( shared == NULL ) {
			continue;
		}
		programs++;
		stages += shared->refs;
		common->Printf( "%5d stages  %s%s: %d uniform writes, %d skipped\n", shared->refs,
			shared->key.c_str(), shared->valid ? "" : " (failed)", shared->uploads, shared->skipped );
	}
	common->Printf( "%d material GLSL programs held by %d stages; %d programs linked since start-up\n",
		programs, stages, rbGLSLProgramLinks );
}

static void RB_PrintGLSLInfoLog( GLhandleARB object, const char *label, const char *name ) {
	GLint logLength = 0;
	glGetObjectParameterivARB( object, GL_OBJECT_INFO_LOG_LENGTH_ARB, &logLength );
	if ( logLength <= 1 ) {
		common->Warning( "GLSL %s error in '%s' (no info log)", label, name );
		return;
	}
	if ( logLength > 1024 * 1024 ) {
		common->Warning( "GLSL %s error in '%s' has oversized info log (%d bytes), truncating", label, name, logLength );
		logLength = 1024 * 1024;
	}

	char *logBuffer = (char *)Mem_ClearedAlloc( logLength + 1 );
	GLsizei written = 0;
	glGetInfoLogARB( object, logLength, &written, logBuffer );
	logBuffer[ idMath::ClampInt( 0, logLength, written ) ] = '\0';
	common->Warning( "GLSL %s error in '%s':\n%s", label, name, logBuffer );
	Mem_Free( logBuffer );
}

// Compiles and links one program; false (with the info log printed) when the
// sources do not compile or link.
static bool RB_LinkGLSLProgram( const char *name, const std::string &vertexBuffer, const std::string &fragmentBuffer,
		GLhandleARB &programOut, GLhandleARB &vertexOut, GLhandleARB &fragmentOut ) {
	programOut = vertexOut = fragmentOut = 0;
	GLhandleARB vertexShader = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	GLhandleARB fragmentShader = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );

	const GLcharARB *vertexSource = (const GLcharARB *)vertexBuffer.c_str();
	const GLcharARB *fragmentSource = (const GLcharARB *)fragmentBuffer.c_str();
	glShaderSourceARB( vertexShader, 1, &vertexSource, NULL );
	glShaderSourceARB( fragmentShader, 1, &fragmentSource, NULL );
	glCompileShaderARB( vertexShader );
	glCompileShaderARB( fragmentShader );

	GLint status = GL_FALSE;
	glGetObjectParameterivARB( vertexShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( vertexShader, "vertex shader compile", name );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	glGetObjectParameterivARB( fragmentShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( fragmentShader, "fragment shader compile", name );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	GLhandleARB programObject = glCreateProgramObjectARB();
	glAttachObjectARB( programObject, vertexShader );
	glAttachObjectARB( programObject, fragmentShader );
	glBindAttribLocationARB( programObject, 0, "attr_Position" );
	glBindAttribLocationARB( programObject, 8, "attr_TexCoord0" );
	glBindAttribLocationARB( programObject, 9, "attr_Tangent" );
	glBindAttribLocationARB( programObject, 10, "attr_Bitangent" );
	glBindAttribLocationARB( programObject, 11, "attr_Normal" );
	glLinkProgramARB( programObject );
	rbGLSLProgramLinks++;

	glGetObjectParameterivARB( programObject, GL_OBJECT_LINK_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( programObject, "program link", name );
		glDetachObjectARB( programObject, vertexShader );
		glDetachObjectARB( programObject, fragmentShader );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		glDeleteObjectARB( programObject );
		return false;
	}

	programOut = programObject;
	vertexOut = vertexShader;
	fragmentOut = fragmentShader;
	return true;
}

bool R_ValidateGLSLProgram( newShaderStage_t *stage ) {
	if ( !stage->glslProgram ) {
		return false;
	}

	if ( !glConfig.GLSLProgramAvailable ) {
		stage->glslProgramLoaded = true;
		stage->glslProgramValid = false;
		return false;
	}

	if ( stage->glslProgramLoaded && stage->glslProgramGeneration == tr.glContextGeneration ) {
		return stage->glslProgramValid;
	}

	RB_FreeGLSLProgram( stage );
	// Cache a failed attempt in this context too. Explicit GLSL reload (or a
	// new context) retries repaired files without recompiling an error per draw.
	stage->glslProgramLoaded = true;
	stage->glslProgramGeneration = tr.glContextGeneration;

	std::string vertexBuffer, fragmentBuffer;
	idStr vertexPath;
	idStr fragmentPath;
	if ( !R_FindGLSLSourcePair( stage->glslProgramName, vertexPath, fragmentPath, vertexBuffer, fragmentBuffer ) ) {
		stage->glslProgramLoaded = true;
		stage->glslProgramValid = false;
		common->Warning( "Couldn't find GLSL sources for program '%s'", stage->glslProgramName );
		return false;
	}

	bool linkedHere = false;
	GLhandleARB programObject = 0;
	if ( stage->glslProgramShareable ) {
		// One program per source pair: the paths and a hash of the text. With
		// sharing off, the stage's own address keeps its program its own while
		// it still gets the uniform record.
		const std::size_t hash = std::hash<std::string>()( vertexBuffer ) ^ ( std::hash<std::string>()( fragmentBuffer ) * 31u );
		idStr key = va( "%s + %s #%08x", vertexPath.c_str(), fragmentPath.c_str(), (unsigned int)( hash & 0xffffffffu ) );
		if ( !r_glslSharePrograms.GetBool() ) {
			key += va( " stage %p", (void *)stage );
		}
		int handle = RB_FindSharedGLSLProgram( key );
		if ( handle == 0 ) {
			rbSharedGLSLProgram_t *shared = new rbSharedGLSLProgram_t;
			shared->key = key;
			shared->generation = tr.glContextGeneration;
			shared->refs = 0;
			shared->uploads = shared->skipped = 0;
			shared->valid = RB_LinkGLSLProgram( stage->glslProgramName, vertexBuffer, fragmentBuffer,
				shared->program, shared->vertexShader, shared->fragmentShader );
			handle = RB_AddSharedGLSLProgram( shared );
			linkedHere = shared->valid;
		}
		rbSharedGLSLProgram_t *shared = rbSharedGLSLPrograms[handle - 1];
		shared->refs++;
		stage->glslSharedProgram = handle;
		if ( !shared->valid ) {
			stage->glslProgramValid = false;
			return false;
		}
		programObject = shared->program;
		stage->glslProgramObject = (int)programObject;
	} else {
		GLhandleARB vertexShader = 0, fragmentShader = 0;
		if ( !RB_LinkGLSLProgram( stage->glslProgramName, vertexBuffer, fragmentBuffer, programObject, vertexShader, fragmentShader ) ) {
			stage->glslProgramValid = false;
			return false;
		}
		linkedHere = true;
		stage->glslProgramObject = (int)programObject;
		stage->glslVertexShaderObject = (int)vertexShader;
		stage->glslFragmentShaderObject = (int)fragmentShader;
	}
	stage->glslProgramLoaded = true;
	stage->glslProgramValid = true;
	stage->glslProgramGeneration = tr.glContextGeneration;

	for ( int i = 0; i < stage->numShaderParms; i++ ) {
		stage->shaderParmLocations[i] = glGetUniformLocationARB( programObject, stage->shaderParmNames[i] );
	}
	for ( int i = 0; i < stage->numShaderTextures; i++ ) {
		stage->shaderTextureLocations[i] = glGetUniformLocationARB( programObject, stage->shaderTextureNames[i] );
		if ( stage->shaderTextureLocations[i] < 0 ) {
			common->Warning(
				"GLSL program '%s' is missing sampler uniform '%s' declared by the material stage.",
				stage->glslProgramName,
				stage->shaderTextureNames[i] );
			RB_FreeGLSLProgram( stage );
			stage->glslProgramLoaded = true;
			stage->glslProgramGeneration = tr.glContextGeneration;
			return false;
		}
	}

	if ( linkedHere ) {
		common->Printf( "Loaded GLSL program '%s' (%s, %s)\n",
			stage->glslProgramName, vertexPath.c_str(), fragmentPath.c_str() );
	}

	return true;
}

static bool RB_IsMainScenePostProcessView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return false;
	}

	// Fullscreen 2D GUI/menu passes are emitted as standalone views without
	// view entities. Skip scene post-process passes on those views so menu
	// assets stay unfiltered.
	if ( viewDef->viewEntitys == NULL ) {
		return false;
	}

	// Portal-sky views are scene contributors for the following root view.
	// They must not run SSAO/HDR/bloom or present as an independent final frame.
	if ( ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0 ) {
		return false;
	}

	// Scene HDR, bloom, SSAO, and tonemapping are final-frame
	// effects. Nested render-to-texture views such as skies, mirrors, remote
	// cameras, and render demos should feed the root scene unfiltered, then be
	// processed once with the full frame. Filtering sidecar views separately
	// makes the effect appear attached to those subviews instead of the world.
	if ( viewDef->isSubview
		|| viewDef->superView != NULL
		|| viewDef->subviewSurface != NULL
		|| viewDef->renderView.viewID < 0 ) {
		return false;
	}

	// GUI renderDef previews allocate their own transient renderWorld with no
	// loaded map. Those views must composite directly over the already drawn
	// menu instead of being routed through the fullscreen scene-target present
	// path, which would overwrite the menu with an opaque buffer.
	if ( viewDef->renderWorld != NULL && viewDef->renderWorld->mapName.Length() == 0 ) {
		return false;
	}

	// X-ray subviews intentionally diverge from the normal scene shading path.
	return !viewDef->isXraySubview;
}

static bool RB_IsMainScenePostProcessView( void ) {
	return RB_IsMainScenePostProcessView( backEnd.viewDef );
}

static const int RB_BLOOM_MAX_LEVELS = 5;
static const int RB_HDR_EXPOSURE_MAX_LEVELS = 16;	// halvings down to one texel: 12 stopped at two texels above 4096 pixels, and the read of texel 0 then metered half the screen
static const float RB_BLOOM_BASE_WEIGHTS[RB_BLOOM_MAX_LEVELS] = {
	0.34f, 0.24f, 0.17f, 0.14f, 0.11f
};

static idImage *rbSceneColorImage = NULL;
static idImage *rbSceneDepthStencilImage = NULL;
static idRenderTexture *rbSceneRenderTexture = NULL;
static int rbSceneRenderTextureSamples = -1;
// the frame and default target whose first view cleared the scene target (RB_BeginSceneRenderTargetFrame)
static int rbSceneRenderTargetClearedFrame = -1;
static const idRenderTexture *rbSceneRenderTargetClearedTarget = NULL;
// window-view multisampling (see RB_WindowView_Begin)
static idImage *rbWindowViewColorImage = NULL;
static idImage *rbWindowViewDepthImage = NULL;
static idRenderTexture *rbWindowViewRenderTexture = NULL;
static idImage *rbWindowViewResolveImage = NULL;
static idRenderTexture *rbWindowViewResolveRenderTexture = NULL;
static int rbWindowViewWidth = 0;
static int rbWindowViewHeight = 0;
static int rbWindowViewSamples = 0;
static bool rbWindowViewWarned = false;
static unsigned int rbWindowViewMirroredFramebuffer = 0;
// the stand-in, and the context, on which the window could not be copied into it
static const idRenderTexture *rbWindowViewSeedRefusedTarget = NULL;
static int rbWindowViewSeedRefusedGen = -1;
// the size and samples, and the context, for which no stand-in could be made
static int rbWindowViewRefusedWidth = 0;
static int rbWindowViewRefusedHeight = 0;
static int rbWindowViewRefusedSamples = 0;
static int rbWindowViewRefusedGen = -1;
static int rbSceneRenderTargetPreserveFarDepthFrame = -1;
static const viewDef_t *rbSceneRenderTargetPreserveFarDepthView = NULL;
static int rbSceneRenderTargetPortalSkyFrame = -1;
static const idRenderTexture *rbSceneRenderTargetPortalSkyTarget = NULL;
static idScreenRect rbSceneRenderTargetPortalSkyViewport;
static int rbSceneRenderTargetPortalSkyWidth = 0;
static int rbSceneRenderTargetPortalSkyHeight = 0;
// the root view whose scene target already holds the window's portal-sky backdrop
static int rbSceneRenderTargetBackdropImportedFrame = -1;
static const viewDef_t *rbSceneRenderTargetBackdropImportedView = NULL;
// the window's portal-sky backdrop, copied as the portal-sky view finishes
static int rbPortalSkyBackdropFrame = -1;
static idScreenRect rbPortalSkyBackdropViewport;
static idImage *rbPortalSkyBackdropImage = NULL;
static idImage *rbSceneRenderTargetPreserveDepthImage = NULL;
static int rbSceneRenderTargetPreserveDepthFrame = -1;
static const idRenderTexture *rbSceneRenderTargetPreserveDepthTarget = NULL;
static int rbSceneRenderTargetPreserveDepthWidth = 0;
static int rbSceneRenderTargetPreserveDepthHeight = 0;
static void RB_InvalidateStoredTemporalHistory( void );

/*
The finished depth of the view being drawn, copied once after its last depth
write. The far-depth preservation copy, SSAO and the cel world ink all read
that same buffer: the first of them to copy it hands the copy to the others,
as Vulkan's VK_Post_FinalDepth does. RB_STD_DrawView forgets the copy before
the first of them and after the last.
*/
static idImage *rbFinishedDepthImage = NULL;
static const viewDef_t *rbFinishedDepthView = NULL;
static int rbFinishedDepthFrame = -1;
static int rbFinishedDepthWidth = 0;
static int rbFinishedDepthHeight = 0;

static void RB_ForgetFinishedDepthCopy( void ) {
	rbFinishedDepthImage = NULL;
	rbFinishedDepthView = NULL;
	rbFinishedDepthFrame = -1;
	rbFinishedDepthWidth = 0;
	rbFinishedDepthHeight = 0;
}

static void RB_NoteFinishedDepthCopy( idImage *image, int viewportWidth, int viewportHeight ) {
	rbFinishedDepthImage = image;
	rbFinishedDepthView = backEnd.viewDef;
	rbFinishedDepthFrame = backEnd.frameCount;
	rbFinishedDepthWidth = viewportWidth;
	rbFinishedDepthHeight = viewportHeight;
}

static idImage *RB_FinishedDepthCopy( int viewportWidth, int viewportHeight ) {
	if ( rbFinishedDepthImage == NULL || rbFinishedDepthFrame != backEnd.frameCount
			|| rbFinishedDepthView != backEnd.viewDef
			|| rbFinishedDepthWidth != viewportWidth || rbFinishedDepthHeight != viewportHeight ) {
		return NULL;
	}
	return rbFinishedDepthImage;
}
static GLhandleARB rbSceneDepthAwarePresentProgram = 0;
static GLhandleARB rbSceneDepthAwarePresentVertexShader = 0;
static GLhandleARB rbSceneDepthAwarePresentFragmentShader = 0;
static int rbSceneDepthAwarePresentGeneration = -1;
static GLint rbSceneDepthAwarePresentSceneLocation = -1;
static GLint rbSceneDepthAwarePresentDepthLocation = -1;
static GLint rbSceneDepthAwarePresentUVOffsetLocation = -1;
static GLint rbSceneDepthAwarePresentParamsLocation = -1;
static GLhandleARB rbTemporalResolveProgram = 0;
static GLhandleARB rbTemporalResolveVertexShader = 0;
static GLhandleARB rbTemporalResolveFragmentShader = 0;
static int rbTemporalResolveGeneration = -1;
enum rbTemporalResolveUniformIndex_t {
	RB_TEMPORAL_UNIFORM_SCENE = 0,
	RB_TEMPORAL_UNIFORM_DEPTH,
	RB_TEMPORAL_UNIFORM_HISTORY,
	RB_TEMPORAL_UNIFORM_VELOCITY,
	RB_TEMPORAL_UNIFORM_INV_SCENE_SIZE,
	RB_TEMPORAL_UNIFORM_OUTPUT_SIZE,
	RB_TEMPORAL_UNIFORM_CURRENT_RECONSTRUCT,
	RB_TEMPORAL_UNIFORM_PREVIOUS_PROJECT,
	RB_TEMPORAL_UNIFORM_DEPTH_PROJECTION,
	RB_TEMPORAL_UNIFORM_CURRENT_VIEW_ORIGIN,
	RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS0,
	RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS1,
	RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS2,
	RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_ORIGIN,
	RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS0,
	RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS1,
	RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS2,
	RB_TEMPORAL_UNIFORM_CURRENT_JITTER,
	RB_TEMPORAL_UNIFORM_PARAMS,
	RB_TEMPORAL_UNIFORM_MOTION_PARAMS,
	RB_TEMPORAL_UNIFORM_REACTIVE_REGION0,
	RB_TEMPORAL_UNIFORM_REACTIVE_REGION1,
	RB_TEMPORAL_UNIFORM_SCREEN_EFFECTS0,
	RB_TEMPORAL_UNIFORM_SCREEN_EFFECTS1,
	RB_TEMPORAL_UNIFORM_PRESERVE_FAR_DEPTH,
	RB_TEMPORAL_UNIFORM_COUNT
};
static GLint rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_COUNT];
static idImage *rbBackendTemporalHistoryImages[2] = { NULL, NULL };
static idRenderTexture *rbBackendTemporalHistoryTargets[2] = { NULL, NULL };
static int rbBackendTemporalHistoryWidth = 0;
static int rbBackendTemporalHistoryHeight = 0;
static int rbBackendTemporalHistoryReadIndex = 0;
static int rbBackendTemporalHistoryFrame = -1;
static int rbBackendTemporalHistoryContextGeneration = -1;
static unsigned int rbBackendTemporalHistoryGeneration = 0;
static unsigned long long rbBackendTemporalHistoryViewIdentity = 0;
static bool rbBackendTemporalHistoryValid = false;
static int rbTemporalResolveHistoryWriteFrame = -1;
static idRenderTexture *rbTemporalResolveHistoryWriteTarget = NULL;
static bool rbTemporalResolveNeedsReprime = false;
static unsigned int rbTemporalResolveRejectedGeneration = 0;
static const int RB_TEMPORAL_DEPTH_STAMP_COUNT = 16;
struct rbTemporalDepthStamp_t {
	idRenderTexture *target;
	const idImage *depthImage;
	int width;
	int height;
	int frameNumber;
	int contextGeneration;
	unsigned int historyGeneration;
	bool valid;
};
static rbTemporalDepthStamp_t rbTemporalDepthStamps[RB_TEMPORAL_DEPTH_STAMP_COUNT];
static int rbTemporalDepthStampReplacement = 0;
static const int RB_SCREEN_FRACTION_MIN = 10;
static const int RB_SCREEN_FRACTION_NATIVE = 100;
static const int RB_SCREEN_FRACTION_MAX = 200;
static int rbLastReportedScreenFractionRequest = 0;
static int rbLastReportedScreenFractionEffective = 0;
static float rbHDRAdaptedExposure = 1.0f;
static float rbHDRLastAverageLuminance = 1.0f;
static float rbHDRLastTargetExposure = 1.0f;
static float rbHDRLastAdaptationTime = -1.0f;
static bool rbHDRExposureInitialized = false;
static int rbHDRExposureUpdatedFrame = -1;

static void RB_ClearTemporalDepthStamps( void ) {
	memset( rbTemporalDepthStamps, 0, sizeof( rbTemporalDepthStamps ) );
	rbTemporalDepthStampReplacement = 0;
}

void RB_InvalidateTemporalDepthStamp( idRenderTexture *target ) {
	if ( target == NULL ) {
		return;
	}
	for ( int i = 0; i < RB_TEMPORAL_DEPTH_STAMP_COUNT; i++ ) {
		if ( rbTemporalDepthStamps[i].target == target ) {
			rbTemporalDepthStamps[i].valid = false;
		}
	}
}

void RB_StampTemporalDepthResolved( idRenderTexture *target,
		int frameNumber, unsigned int historyGeneration ) {
	if ( target == NULL || target->GetDepthImage() == NULL
			|| target->GetDeviceHandle() == 0 ) {
		return;
	}

	int stampIndex = -1;
	for ( int i = 0; i < RB_TEMPORAL_DEPTH_STAMP_COUNT; i++ ) {
		if ( rbTemporalDepthStamps[i].target == target ) {
			stampIndex = i;
			break;
		}
		if ( stampIndex < 0 && rbTemporalDepthStamps[i].target == NULL ) {
			stampIndex = i;
		}
	}
	if ( stampIndex < 0 ) {
		stampIndex = rbTemporalDepthStampReplacement;
		rbTemporalDepthStampReplacement =
			( rbTemporalDepthStampReplacement + 1 ) % RB_TEMPORAL_DEPTH_STAMP_COUNT;
	}

	rbTemporalDepthStamp_t &stamp = rbTemporalDepthStamps[stampIndex];
	stamp.target = target;
	stamp.depthImage = target->GetDepthImage();
	stamp.width = target->GetWidth();
	stamp.height = target->GetHeight();
	stamp.frameNumber = frameNumber;
	stamp.contextGeneration = tr.glContextGeneration;
	stamp.historyGeneration = historyGeneration;
	stamp.valid = frameNumber == backEnd.frameCount;
}

static bool RB_TemporalDepthStampIsCurrent( const idRenderTexture *target,
		int frameNumber, unsigned int historyGeneration ) {
	if ( target == NULL || frameNumber != backEnd.frameCount ) {
		return false;
	}
	for ( int i = 0; i < RB_TEMPORAL_DEPTH_STAMP_COUNT; i++ ) {
		const rbTemporalDepthStamp_t &stamp = rbTemporalDepthStamps[i];
		if ( stamp.target == target && stamp.valid
				&& stamp.depthImage == target->GetDepthImage()
				&& stamp.width == target->GetWidth()
				&& stamp.height == target->GetHeight()
				&& stamp.frameNumber == frameNumber
				&& stamp.contextGeneration == tr.glContextGeneration
				&& stamp.historyGeneration == historyGeneration ) {
			return true;
		}
	}
	return false;
}

// double-buffered pixel-pack buffers so the auto-exposure luminance sample can
// be read back one frame late instead of draining the GPU pipeline every frame
static GLuint rbHDRExposureReadbackPBOs[2] = { 0, 0 };
static bool rbHDRExposureReadbackPrimed[2] = { false, false };
static int rbHDRExposureReadbackIndex = 0;
static int rbHDRExposureReadbackContextGeneration = -1;

struct rbSceneScaleState_t {
	bool active;
	bool projectionRecentered;
	int requestedPercent;
	int effectivePercent;
	int nativeWidth;
	int nativeHeight;
	int scaledWidth;
	int scaledHeight;
	float nativeProjectionOffsetX;
	float nativeProjectionOffsetY;
	idScreenRect nativeViewport;
	idScreenRect nativeScissor;
	typedef struct rectRestore_s {
		idScreenRect *rect;
		idScreenRect original;
	} rectRestore_t;
	idList<rectRestore_t> rectRestores;
	idHashIndex rectRestoreHash;
};

static void RB_ClearSceneScaleState( rbSceneScaleState_t &state ) {
	state.active = false;
	state.projectionRecentered = false;
	state.requestedPercent = 0;
	state.effectivePercent = 0;
	state.nativeWidth = 0;
	state.nativeHeight = 0;
	state.scaledWidth = 0;
	state.scaledHeight = 0;
	state.nativeProjectionOffsetX = 0.0f;
	state.nativeProjectionOffsetY = 0.0f;
	state.nativeViewport.Clear();
	state.nativeScissor.Clear();
	// Capacity-preserving reset: SetNum(0,false) keeps the list storage and the
	// no-arg Clear() memsets the hash in place, so a per-view state that is now
	// retained (see RB_STD_DrawView) no longer frees and reallocates every view.
	// SetGranularity resizes an allocated list to its rounded-up count, which is
	// zero here, so it may only run while the granularity still needs setting.
	if ( state.rectRestores.GetGranularity() != 256 ) {
		state.rectRestores.SetGranularity( 256 );
	}
	state.rectRestores.SetNum( 0, false );
	state.rectRestoreHash.Clear();
}

static int RB_RequestedScreenFraction( void ) {
	return idMath::ClampInt( RB_SCREEN_FRACTION_MIN, RB_SCREEN_FRACTION_MAX,
		R_TemporalPresentation_EffectiveScreenFraction() );
}

static bool RB_ViewCoversBackBuffer( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return false;
	}

	const int viewportWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int viewportHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	return viewDef->viewport.x1 == 0
		&& viewDef->viewport.y1 == 0
		&& viewportWidth == glConfig.vidWidth
		&& viewportHeight == glConfig.vidHeight;
}

static int RB_MaxSceneScaleDimension( void ) {
	int maxDimension = ( glConfig.maxTextureSize > 0 ) ? glConfig.maxTextureSize : 4096;
	maxDimension = Min( maxDimension, 32767 );
	return Max( 1, maxDimension );
}

static int RB_EffectiveScreenFractionForView( const viewDef_t *viewDef ) {
	const int requestedPercent = RB_RequestedScreenFraction();
	if ( requestedPercent <= RB_SCREEN_FRACTION_NATIVE ) {
		return requestedPercent;
	}
	if ( viewDef == NULL ) {
		return RB_SCREEN_FRACTION_NATIVE;
	}

	const int nativeWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int nativeHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( nativeWidth <= 0 || nativeHeight <= 0 ) {
		return RB_SCREEN_FRACTION_NATIVE;
	}

	const int maxDimension = RB_MaxSceneScaleDimension();
	int maxPercent = RB_SCREEN_FRACTION_MAX;
	maxPercent = Min( maxPercent, static_cast<int>( ( static_cast<int64>( maxDimension ) * 100 ) / nativeWidth ) );
	maxPercent = Min( maxPercent, static_cast<int>( ( static_cast<int64>( maxDimension ) * 100 ) / nativeHeight ) );
	const int effectivePercent = idMath::ClampInt( RB_SCREEN_FRACTION_NATIVE, RB_SCREEN_FRACTION_MAX, Min( requestedPercent, maxPercent ) );

	if ( effectivePercent != requestedPercent
		&& ( rbLastReportedScreenFractionRequest != requestedPercent || rbLastReportedScreenFractionEffective != effectivePercent ) ) {
		common->Warning(
			"Requested r_screenFraction %d%% exceeds the safe render target size for %dx%d (GL max texture size %d); using %d%%.",
			requestedPercent,
			nativeWidth,
			nativeHeight,
			glConfig.maxTextureSize,
			effectivePercent );
		rbLastReportedScreenFractionRequest = requestedPercent;
		rbLastReportedScreenFractionEffective = effectivePercent;
	}

	return effectivePercent;
}

static int RB_ScaledDimension( int nativeDimension, int scalePercent ) {
	if ( nativeDimension <= 0 ) {
		return 0;
	}
	const int64 scaled = static_cast<int64>( nativeDimension ) * scalePercent + 50;
	return Max( 1, static_cast<int>( scaled / 100 ) );
}

static bool RB_ScaledSceneTargetRequested( const viewDef_t *viewDef ) {
	const int requestedPercent = RB_RequestedScreenFraction();
	if ( requestedPercent == RB_SCREEN_FRACTION_NATIVE ) {
		return false;
	}
	if ( !RB_IsMainScenePostProcessView( viewDef ) || !RB_ViewCoversBackBuffer( viewDef ) ) {
		return false;
	}
	if ( requestedPercent < RB_SCREEN_FRACTION_NATIVE
			&& !R_TemporalPresentation_DynamicResolutionRequested()
			&& r_resolutionScaleMode.GetInteger() == 0
			&& !R_TemporalPresentation_TemporalAARequested()
			&& !R_TemporalPresentation_ScreenSpaceEffectsRequested() ) {
		return false;
	}
	return RB_EffectiveScreenFractionForView( viewDef ) != RB_SCREEN_FRACTION_NATIVE;
}

static bool RB_ComputeScaledSceneSize( const viewDef_t *viewDef, int &targetWidth,
		int &targetHeight, int *effectivePercent = NULL ) {
	if ( !RB_ScaledSceneTargetRequested( viewDef ) ) {
		return false;
	}

	const int nativeWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int nativeHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	const int scalePercent = RB_EffectiveScreenFractionForView( viewDef );
	const temporalPresentationFrameState_t &temporalState =
		R_TemporalPresentation_GetFrameState();
	if ( R_TemporalPresentation_DynamicResolutionRequested()
			&& nativeWidth == temporalState.nativeWidth
			&& nativeHeight == temporalState.nativeHeight
			&& temporalState.sceneWidth > 0 && temporalState.sceneHeight > 0 ) {
		targetWidth = temporalState.sceneWidth;
		targetHeight = temporalState.sceneHeight;
	} else {
		targetWidth = RB_ScaledDimension( nativeWidth, scalePercent );
		targetHeight = RB_ScaledDimension( nativeHeight, scalePercent );
	}
	if ( effectivePercent != NULL ) {
		*effectivePercent = scalePercent;
	}
	return targetWidth > 0 && targetHeight > 0
		&& ( targetWidth != nativeWidth || targetHeight != nativeHeight );
}

static int RB_ScaleRectStart( int value, int sourceExtent, int targetExtent ) {
	return static_cast<int>( ( static_cast<int64>( value ) * targetExtent ) / sourceExtent );
}

static int RB_ScaleRectEnd( int value, int sourceExtent, int targetExtent ) {
	return static_cast<int>( ( ( static_cast<int64>( value + 1 ) * targetExtent ) + sourceExtent - 1 ) / sourceExtent ) - 1;
}

static void RB_ScaleLocalScreenRect( idScreenRect &rect, int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( rect.IsEmpty() || sourceWidth <= 0 || sourceHeight <= 0 || targetWidth <= 0 || targetHeight <= 0 ) {
		return;
	}

	const int x1 = idMath::ClampInt( 0, targetWidth - 1, RB_ScaleRectStart( rect.x1, sourceWidth, targetWidth ) );
	const int y1 = idMath::ClampInt( 0, targetHeight - 1, RB_ScaleRectStart( rect.y1, sourceHeight, targetHeight ) );
	const int x2 = idMath::ClampInt( 0, targetWidth - 1, RB_ScaleRectEnd( rect.x2, sourceWidth, targetWidth ) );
	const int y2 = idMath::ClampInt( 0, targetHeight - 1, RB_ScaleRectEnd( rect.y2, sourceHeight, targetHeight ) );

	if ( x2 < x1 || y2 < y1 ) {
		rect.Clear();
		return;
	}

	rect.x1 = static_cast<short>( x1 );
	rect.y1 = static_cast<short>( y1 );
	rect.x2 = static_cast<short>( x2 );
	rect.y2 = static_cast<short>( y2 );
}

static bool RB_RecordScaledRect( rbSceneScaleState_t &state, idScreenRect *rect ) {
	if ( rect == NULL ) {
		return false;
	}
	const int key = static_cast<int>( reinterpret_cast<uintptr_t>( rect ) >> 4 );
	for ( int i = state.rectRestoreHash.First( key ); i != -1;
			i = state.rectRestoreHash.Next( i ) ) {
		if ( state.rectRestores[i].rect == rect ) {
			return false;
		}
	}
	rbSceneScaleState_t::rectRestore_t &restore = state.rectRestores.Alloc();
	restore.rect = rect;
	restore.original = *rect;
	state.rectRestoreHash.Add( key, state.rectRestores.Num() - 1 );
	return true;
}

static void RB_ScaleTrackedRect( rbSceneScaleState_t &state, idScreenRect *rect,
		int sourceWidth, int sourceHeight, int targetWidth, int targetHeight ) {
	if ( !RB_RecordScaledRect( state, rect ) ) {
		return;
	}
	RB_ScaleLocalScreenRect( *rect, sourceWidth, sourceHeight,
		targetWidth, targetHeight );
}

static void RB_ScaleDrawSurfScissor( rbSceneScaleState_t &state,
		const drawSurf_t *surf, int sourceWidth, int sourceHeight,
		int targetWidth, int targetHeight ) {
	if ( surf == NULL ) {
		return;
	}
	RB_ScaleTrackedRect( state,
		&const_cast<drawSurf_t *>( surf )->scissorRect,
		sourceWidth, sourceHeight, targetWidth, targetHeight );
}

static void RB_ScaleDrawSurfChainScissors( rbSceneScaleState_t &state,
		const drawSurf_t *surf, int sourceWidth, int sourceHeight,
		int targetWidth, int targetHeight ) {
	for ( const drawSurf_t *chainSurf = surf; chainSurf != NULL;
			chainSurf = chainSurf->nextOnLight ) {
		RB_ScaleDrawSurfScissor( state, chainSurf, sourceWidth, sourceHeight,
			targetWidth, targetHeight );
	}
}

static void RB_ScaleLightDrawSurfScissors( rbSceneScaleState_t &state,
		const viewLight_t *vLight, int sourceWidth, int sourceHeight,
		int targetWidth, int targetHeight ) {
	if ( vLight == NULL ) {
		return;
	}

	RB_ScaleDrawSurfChainScissors( state, vLight->globalShadows, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->localInteractions, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->localShadows, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->globalInteractions, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->localShadowMapCasters, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->globalShadowMapCasters, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->localTranslucentShadowMapCasters, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->globalTranslucentShadowMapCasters, sourceWidth, sourceHeight, targetWidth, targetHeight );
	RB_ScaleDrawSurfChainScissors( state, vLight->translucentInteractions, sourceWidth, sourceHeight, targetWidth, targetHeight );
}

static void RB_BeginSceneScalingToExtent( rbSceneScaleState_t &state,
		int targetWidth, int targetHeight, int effectivePercent ) {
	RB_ClearSceneScaleState( state );
	if ( backEnd.viewDef == NULL ) {
		return;
	}
	viewDef_t *viewDef = const_cast<viewDef_t *>( backEnd.viewDef );

	const int nativeWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int nativeHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( nativeWidth <= 0 || nativeHeight <= 0 || targetWidth <= 0 || targetHeight <= 0
			|| ( targetWidth == nativeWidth && targetHeight == nativeHeight ) ) {
		return;
	}

	state.active = true;
	state.requestedPercent = RB_RequestedScreenFraction();
	state.effectivePercent = effectivePercent;
	state.nativeWidth = nativeWidth;
	state.nativeHeight = nativeHeight;
	state.scaledWidth = targetWidth;
	state.scaledHeight = targetHeight;
	state.nativeViewport = viewDef->viewport;
	state.nativeScissor = viewDef->scissor;

	RB_ScaleLocalScreenRect( viewDef->scissor, nativeWidth, nativeHeight, targetWidth, targetHeight );
	viewDef->viewport.x1 = 0;
	viewDef->viewport.y1 = 0;
	viewDef->viewport.x2 = static_cast<short>( targetWidth - 1 );
	viewDef->viewport.y2 = static_cast<short>( targetHeight - 1 );

	for ( int i = 0; i < viewDef->numDrawSurfs; i++ ) {
		RB_ScaleDrawSurfScissor( state, viewDef->drawSurfs[i], nativeWidth,
			nativeHeight, targetWidth, targetHeight );
	}
	for ( viewLight_t *vLight = viewDef->viewLights; vLight != NULL; vLight = vLight->next ) {
		RB_ScaleTrackedRect( state, &vLight->scissorRect, nativeWidth,
			nativeHeight, targetWidth, targetHeight );
		RB_ScaleLightDrawSurfScissors( state, vLight, nativeWidth,
			nativeHeight, targetWidth, targetHeight );
	}
	for ( viewEntity_t *vEntity = viewDef->viewEntitys; vEntity != NULL; vEntity = vEntity->next ) {
		RB_ScaleTrackedRect( state, &vEntity->scissorRect, nativeWidth,
			nativeHeight, targetWidth, targetHeight );
	}
}

static void RB_BeginSceneScaling( rbSceneScaleState_t &state,
		const viewDef_t *sceneTargetView ) {
	int targetWidth = 0;
	int targetHeight = 0;
	int effectivePercent = RB_SCREEN_FRACTION_NATIVE;
	if ( !RB_ComputeScaledSceneSize( sceneTargetView, targetWidth, targetHeight,
			&effectivePercent ) ) {
		RB_ClearSceneScaleState( state );
		return;
	}
	RB_BeginSceneScalingToExtent( state, targetWidth, targetHeight,
		effectivePercent );
}

static bool RB_FeedbackSceneTargetScalingExtent( const viewDef_t *viewDef,
		int &targetWidth, int &targetHeight, int &effectivePercent ) {
	if ( viewDef == NULL || viewDef->viewEntitys == NULL
			|| backEnd.renderTexture == NULL
			|| backEnd.renderTexture != backEnd.feedbackRenderTexture ) {
		return false;
	}
	const bool portalSky = ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0;
	if ( !portalSky && ( viewDef->isSubview || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->renderView.viewID < 0
			|| viewDef->isXraySubview || viewDef->isEditor ) ) {
		return false;
	}

	const temporalPresentationFrameState_t &presentation =
		R_TemporalPresentation_GetFrameState();
	const int nativeWidth = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int nativeHeight = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( nativeWidth != presentation.nativeWidth
			|| nativeHeight != presentation.nativeHeight
			|| presentation.sceneWidth <= 0 || presentation.sceneHeight <= 0
			|| ( presentation.sceneWidth == nativeWidth
				&& presentation.sceneHeight == nativeHeight )
			|| backEnd.renderTexture->GetWidth() != presentation.sceneWidth
			|| backEnd.renderTexture->GetHeight() != presentation.sceneHeight ) {
		return false;
	}
	targetWidth = presentation.sceneWidth;
	targetHeight = presentation.sceneHeight;
	effectivePercent = presentation.effectiveScalePercent;
	return true;
}

static void RB_RestoreSceneScaling( const rbSceneScaleState_t &state ) {
	if ( !state.active || backEnd.viewDef == NULL ) {
		return;
	}

	viewDef_t *viewDef = const_cast<viewDef_t *>( backEnd.viewDef );
	viewDef->viewport = state.nativeViewport;
	viewDef->scissor = state.nativeScissor;
	for ( int i = state.rectRestores.Num() - 1; i >= 0; i-- ) {
		if ( state.rectRestores[i].rect != NULL ) {
			*state.rectRestores[i].rect = state.rectRestores[i].original;
		}
	}
}

static rbSceneScaleState_t rbModernSceneScaleState;
static const viewDef_t *rbModernSceneScaleView = NULL;

bool RB_BeginModernSceneScaling( const emptyCommand_t *cmds,
		int &sceneWidth, int &sceneHeight ) {
	sceneWidth = glConfig.vidWidth;
	sceneHeight = glConfig.vidHeight;
	if ( !R_ModernGLExecutor_ModernVisibleRequestedForPost()
			|| RB_RequestedScreenFraction() == RB_SCREEN_FRACTION_NATIVE
			|| rbModernSceneScaleView != NULL ) {
		return false;
	}
	const viewDef_t *root = NULL;
	idRenderTexture *target = NULL;
	idRenderTexture *feedback = NULL;
	idRenderTexture *rootTarget = NULL;
	idRenderTexture *rootFeedback = NULL;
	for ( const emptyCommand_t *cmd = cmds; cmd != NULL;
			cmd = reinterpret_cast<const emptyCommand_t *>( cmd->next ) ) {
		if ( cmd->commandId == RC_SET_RENDERTEXTURE ) {
			const setRenderTargetCommand_t *bind =
				reinterpret_cast<const setRenderTargetCommand_t *>( cmd );
			target = bind->renderTexture;
			feedback = bind->feedbackRenderTexture;
		} else if ( cmd->commandId == RC_DRAW_VIEW ) {
			const viewDef_t *view = reinterpret_cast<const drawSurfsCommand_t *>( cmd )->viewDef;
			if ( view == NULL || view->viewEntitys == NULL ) {
				continue;
			}
			// The modern graph has one scene extent. Keep multi-view, portal and
			// capture streams on their existing path until each view owns a graph.
			if ( root != NULL || !RB_IsMainScenePostProcessView( view )
					|| !RB_ViewCoversBackBuffer( view ) ) {
				return false;
			}
			root = view;
			rootTarget = target;
			rootFeedback = feedback;
		}
	}
	if ( root == NULL ) {
		return false;
	}

	const viewDef_t *savedView = backEnd.viewDef;
	idRenderTexture *savedTarget = backEnd.renderTexture;
	idRenderTexture *savedFeedback = backEnd.feedbackRenderTexture;
	backEnd.viewDef = const_cast<viewDef_t *>( root );
	backEnd.renderTexture = rootTarget;
	backEnd.feedbackRenderTexture = rootFeedback;
	int width = 0, height = 0, percent = RB_SCREEN_FRACTION_NATIVE;
	const bool scaled = rootTarget != NULL
		? RB_FeedbackSceneTargetScalingExtent( root, width, height, percent )
		: RB_ComputeScaledSceneSize( root, width, height, &percent );
	if ( scaled ) {
		RB_BeginSceneScalingToExtent( rbModernSceneScaleState, width, height, percent );
		rbModernSceneScaleView = root;
		sceneWidth = width;
		sceneHeight = height;
	}
	backEnd.viewDef = const_cast<viewDef_t *>( savedView );
	backEnd.renderTexture = savedTarget;
	backEnd.feedbackRenderTexture = savedFeedback;
	return scaled;
}

void RB_EndModernSceneScaling( void ) {
	if ( rbModernSceneScaleView == NULL ) {
		return;
	}
	const viewDef_t *savedView = backEnd.viewDef;
	backEnd.viewDef = const_cast<viewDef_t *>( rbModernSceneScaleView );
	RB_RestoreSceneScaling( rbModernSceneScaleState );
	backEnd.viewDef = const_cast<viewDef_t *>( savedView );
	rbModernSceneScaleView = NULL;
	RB_ClearSceneScaleState( rbModernSceneScaleState );
}

static void RB_RecenterDirectTemporalProjection( rbSceneScaleState_t &state,
		const viewDef_t *viewDef ) {
	if ( viewDef == NULL || !viewDef->temporalJitterEnabled
			|| state.projectionRecentered ) {
		return;
	}
	const int width = viewDef->viewport.x2 - viewDef->viewport.x1 + 1;
	const int height = viewDef->viewport.y2 - viewDef->viewport.y1 + 1;
	if ( width <= 0 || height <= 0 ) {
		return;
	}

	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	state.nativeProjectionOffsetX = mutableView->projectionMatrix[8];
	state.nativeProjectionOffsetY = mutableView->projectionMatrix[9];
	mutableView->projectionMatrix[8] -= 2.0f
		* mutableView->temporalJitterPixels.x / static_cast<float>( width );
	mutableView->projectionMatrix[9] -= 2.0f
		* mutableView->temporalJitterPixels.y / static_cast<float>( height );
	state.projectionRecentered = true;

	// No offscreen consumer exists for this direct view. Retire shared history
	// so the next successful scene-target frame seeds instead of blending across
	// a spatial-only gap. Late capture already advances the generation itself.
	if ( viewDef->temporalHistoryGeneration
			== R_TemporalPresentation_HistoryGeneration() ) {
		R_TemporalPresentation_InvalidateHistory(
			"OpenGL temporal scene target unavailable" );
	}
}

static void RB_RestoreDirectTemporalProjection( rbSceneScaleState_t &state,
		const viewDef_t *viewDef ) {
	if ( !state.projectionRecentered || viewDef == NULL ) {
		return;
	}
	viewDef_t *mutableView = const_cast<viewDef_t *>( viewDef );
	mutableView->projectionMatrix[8] = state.nativeProjectionOffsetX;
	mutableView->projectionMatrix[9] = state.nativeProjectionOffsetY;
	state.projectionRecentered = false;
}

static bool RB_PostProcessBloomRequested( void ) {
	return r_bloom.GetBool() && r_bloomIntensity.GetFloat() > 0.0001f;
}

static bool RB_IsMainMotionBlurView( const viewDef_t *viewDef ) {
	if ( !RB_IsMainScenePostProcessView( viewDef ) ) {
		return false;
	}
	if ( viewDef->isSubview || viewDef->superView != NULL ) {
		return false;
	}
	if ( viewDef->renderView.viewID < 0 ) {
		return false;
	}
	return true;
}

static bool RB_IsMainMotionBlurView( void ) {
	return RB_IsMainMotionBlurView( backEnd.viewDef );
}

static bool RB_PostProcessMotionBlurRequested( const viewDef_t *viewDef ) {
	if ( !r_motionBlur.GetBool() ) {
		return false;
	}
	if ( !RB_IsMainMotionBlurView( viewDef ) ) {
		return false;
	}
	if ( r_jitter.GetBool() ) {
		return false;
	}
	if ( r_motionBlurDebug.GetBool() ) {
		return true;
	}
	return r_motionBlurStrength.GetFloat() > 0.0f
		&& r_motionBlurMaxPixels.GetFloat() > 0.0f
		&& r_motionBlurSamples.GetInteger() > 0;
}

static int RB_HDRDebugViewValue( void ) {
	return idMath::ClampInt( 0, 2, r_hdrDebugView.GetInteger() );
}

static bool RB_ModernVisibleSceneTargetRequested( void ) {
	return R_ModernGLExecutor_ModernVisibleRequestedForPost() && r_hdrSceneTarget.GetBool();
}

static bool RB_HDRAutoExposureRequested( void ) {
	return r_hdrAutoExposure.GetBool() && r_hdrToneMap.GetBool() && R_ModernGLExecutor_ModernVisibleRequestedForPost();
}

static bool RB_HDRAutoExposureEnabled( void ) {
	return r_hdrAutoExposure.GetBool() && r_hdrToneMap.GetBool() && R_ModernGLExecutor_ModernVisiblePostProcessHandoffActive();
}

static bool RB_ViewRequestsSceneRenderTarget( const viewDef_t *viewDef ) {
	if ( !RB_IsMainScenePostProcessView( viewDef ) ) {
		return false;
	}

	const bool scaledSceneRequested = RB_ScaledSceneTargetRequested( viewDef );
	const bool temporalRequested = R_TemporalPresentation_TemporalAARequested();
	const bool screenSpaceRequested =
		R_TemporalPresentation_ScreenSpaceEffectsRequested();
	if ( r_skipPostProcess.GetBool() && !scaledSceneRequested
			&& !temporalRequested && !screenSpaceRequested ) {
		return false;
	}
	if ( !glConfig.GLSLProgramAvailable && !scaledSceneRequested
			&& !temporalRequested && !screenSpaceRequested ) {
		return false;
	}

	const bool bloomRequested = RB_PostProcessBloomRequested();
	const bool motionBlurRequested = RB_PostProcessMotionBlurRequested( viewDef );
	const bool ssaoRequested = r_ssao.GetBool();
	const bool toneMapRequested = r_hdrToneMap.GetBool();
	const bool autoExposureRequested = RB_HDRAutoExposureRequested();
	const bool hdrDebugRequested = RB_HDRDebugViewValue() > 0;
	const bool modernVisibleSceneTargetRequested = RB_ModernVisibleSceneTargetRequested();

	// Bloom now always routes through the resolved scene target. The direct
	// back-buffer capture path was fragile when toggling bloom live and during
	// map handoffs, and it also clipped highlight energy before the bright-pass.
	return bloomRequested
		|| motionBlurRequested
		|| ssaoRequested
		|| toneMapRequested
		|| autoExposureRequested
		|| hdrDebugRequested
		|| modernVisibleSceneTargetRequested
		|| temporalRequested
		|| screenSpaceRequested
		|| scaledSceneRequested;
}

static bool RB_IsInlineSubviewOfScenePostProcessView( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->superView == NULL || viewDef->subviewSurface == NULL ) {
		return false;
	}
	if ( !viewDef->isSubview || viewDef->isXraySubview ) {
		return false;
	}
	if ( viewDef->subviewSurface->material == NULL || viewDef->subviewSurface->material->GetSort() != SS_SUBVIEW ) {
		return false;
	}

	const viewDef_t *superView = viewDef->superView;
	if ( !RB_IsMainScenePostProcessView( superView ) ) {
		return false;
	}

	// Inline portal-sky subviews inherit the parent viewport and render
	// directly into it. Dynamic render-map subviews are cropped to scratch
	// images and must stay isolated from the parent scene target.
	if ( !viewDef->viewport.Equals( superView->viewport ) ) {
		return false;
	}
	if ( viewDef->renderView.width != superView->renderView.width
		|| viewDef->renderView.height != superView->renderView.height ) {
		return false;
	}

	return true;
}

static bool RB_IsPortalSkyView( const viewDef_t *viewDef ) {
	return viewDef != NULL && ( viewDef->renderFlags & RF_PORTAL_SKY ) != 0;
}

static bool RB_MaterialIsPortalSkyForSSAO( const idMaterial *material ) {
	return material != NULL && ( material->IsPortalSky() || material->GetSort() == SS_PORTAL_SKY );
}

static bool RB_ViewHasPortalSkyMaskSurfaces( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->drawSurfs == NULL ) {
		return false;
	}
	for ( int i = 0; i < viewDef->numDrawSurfs; i++ ) {
		const drawSurf_t *surf = viewDef->drawSurfs[i];
		if ( surf != NULL && RB_MaterialIsPortalSkyForSSAO( surf->material ) ) {
			return true;
		}
	}
	return false;
}

static bool RB_ViewHasSkyBackdropSurfaces( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || viewDef->drawSurfs == NULL ) {
		return false;
	}
	for ( int i = 0; i < viewDef->numDrawSurfs; i++ ) {
		const drawSurf_t *surf = viewDef->drawSurfs[i];
		if ( surf == NULL || surf->material == NULL ) {
			continue;
		}
		const texgen_t texgen = surf->material->Texgen();
		if ( texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE ) {
			return true;
		}
	}
	return false;
}

static const viewDef_t *RB_PortalSkySceneTargetView( const viewDef_t *viewDef ) {
	if ( !RB_IsPortalSkyView( viewDef ) || backEnd.renderTexture != NULL ) {
		return NULL;
	}

	const viewDef_t *rootView = tr.primaryView;
	if ( rootView == NULL || rootView == viewDef || RB_IsPortalSkyView( rootView ) ) {
		return NULL;
	}
	if ( !RB_ViewRequestsSceneRenderTarget( rootView ) ) {
		return NULL;
	}

	// Game code emits RF_PORTAL_SKY immediately before the root view it feeds.
	// Only inherit the scene target when both views address the same framebuffer
	// footprint; render-to-texture captures and odd side views should stay direct.
	if ( !viewDef->viewport.Equals( rootView->viewport ) ) {
		return NULL;
	}
	if ( viewDef->renderView.width != rootView->renderView.width
		|| viewDef->renderView.height != rootView->renderView.height ) {
		return NULL;
	}

	return rootView;
}

static void RB_MarkSceneRenderTargetPreserveFarDepth( const viewDef_t *rootView ) {
	if ( rootView == NULL ) {
		return;
	}
	rbSceneRenderTargetPreserveFarDepthFrame = backEnd.frameCount;
	rbSceneRenderTargetPreserveFarDepthView = rootView;
}

static void RB_MarkPortalSkyBackdropForSceneTarget( const viewDef_t *viewDef ) {
	if ( !RB_IsPortalSkyView( viewDef ) || backEnd.renderTexture != NULL ) {
		return;
	}
	if ( !RB_ViewHasSkyBackdropSurfaces( viewDef ) ) {
		return;
	}
	rbSceneRenderTargetPortalSkyFrame = backEnd.frameCount;
	rbSceneRenderTargetPortalSkyTarget = R_GetDefaultRenderTarget();
	rbSceneRenderTargetPortalSkyViewport = viewDef->viewport;
	rbSceneRenderTargetPortalSkyWidth = viewDef->renderView.width;
	rbSceneRenderTargetPortalSkyHeight = viewDef->renderView.height;
}

static bool RB_HasPortalSkyBackdropForSceneTarget( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || rbSceneRenderTargetPortalSkyFrame != backEnd.frameCount
			|| rbSceneRenderTargetPortalSkyTarget != R_GetDefaultRenderTarget() ) {
		return false;
	}
	return viewDef->viewport.Equals( rbSceneRenderTargetPortalSkyViewport )
		&& viewDef->renderView.width == rbSceneRenderTargetPortalSkyWidth
		&& viewDef->renderView.height == rbSceneRenderTargetPortalSkyHeight;
}

static bool RB_ShouldPreserveSceneRenderTargetFarDepth( const viewDef_t *viewDef ) {
	if ( viewDef == NULL ) {
		return false;
	}
	// the backdrop is already under the scene: nothing to let through
	if ( rbSceneRenderTargetBackdropImportedFrame == backEnd.frameCount
		&& rbSceneRenderTargetBackdropImportedView == viewDef ) {
		return false;
	}
	if ( rbSceneRenderTargetPreserveFarDepthFrame == backEnd.frameCount
		&& rbSceneRenderTargetPreserveFarDepthView == viewDef ) {
		return true;
	}
	return RB_ViewRequestsSceneRenderTarget( viewDef )
		&& ( RB_ViewHasPortalSkyMaskSurfaces( viewDef ) || RB_HasPortalSkyBackdropForSceneTarget( viewDef ) );
}

static bool RB_IsSceneRenderTexture( const idRenderTexture *renderTexture ) {
	return renderTexture != NULL && renderTexture == rbSceneRenderTexture;
}

static bool RB_IsFeedbackSceneRenderTexture( const idRenderTexture *renderTexture ) {
	return renderTexture != NULL && renderTexture == backEnd.feedbackRenderTexture;
}

bool RB_SharedDomainTargetAllowed( void ) {
	// The classic walker draws a 3D view with the very commands it would send
	// to the window into either the renderer's own scene target (HDR/post
	// chain, temporal presentation) or the game's forward scene target, which
	// the game binds as its own _currentRender feedback source. A scaled scene
	// rewrites the view's viewport and scissor in place, which each adapter's
	// sealed-record comparison already rejects. Any other pairing (a post pass
	// target, a capture, a VR eye) keeps the classic path.
	if ( backEnd.renderTexture == NULL ) {
		return backEnd.feedbackRenderTexture == NULL;
	}
	if ( RB_IsSceneRenderTexture( backEnd.renderTexture ) ) {
		return backEnd.feedbackRenderTexture == NULL;
	}
	return backEnd.renderTexture == backEnd.feedbackRenderTexture;
}

static bool RB_AutomaticCurrentRenderCaptureAllowed( void ) {
	return backEnd.renderTexture == NULL
		|| RB_IsSceneRenderTexture( backEnd.renderTexture )
		|| RB_IsFeedbackSceneRenderTexture( backEnd.renderTexture );
}

static void RB_SetFramebufferSRGBEnabled( bool enabled ) {
	if ( !glConfig.framebufferSRGBAvailable ) {
		return;
	}

	const bool strictLinearOutputEnabled = false;

	// Keep stock SDR presentation unless/until the full renderer adopts a
	// verified scene-linear workflow. Archived cvar values should not force the
	// experimental path on.
	if ( enabled && strictLinearOutputEnabled && r_hdrSRGB.GetBool() ) {
		glEnable( GL_FRAMEBUFFER_SRGB );
	} else {
		glDisable( GL_FRAMEBUFFER_SRGB );
	}
}

static void RB_CaptureCurrentRenderImage( int viewportWidth, int viewportHeight ) {
	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL || viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	if ( backEnd.renderTexture != NULL && backEnd.renderTexture->GetNumColorImages() > 0 ) {
		idImage *colorImage = backEnd.renderTexture->GetColorImage( 0 );
		if ( colorImage == sceneImage ) {
			backEnd.currentRenderCopied = true;
			return;
		}
	}

	sceneImage->CopyFramebuffer(
		backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	backEnd.currentRenderCopied = true;
}

static void RB_CaptureCurrentDepthImage( int viewportWidth, int viewportHeight ) {
	idImage *depthImage = globalImages->currentDepthImage;
	if ( depthImage == NULL || viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	if ( backEnd.renderTexture != NULL ) {
		idImage *renderDepthImage = backEnd.renderTexture->GetDepthImage();
		if ( renderDepthImage == depthImage ) {
			backEnd.currentDepthCopied = true;
			return;
		}
	}

	depthImage->CopyDepthbuffer(
		backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	backEnd.currentDepthCopied = true;
}

static idImage *RB_EnsureSceneRenderTargetPreserveDepthImage( int viewportWidth, int viewportHeight ) {
	if ( globalImages == NULL || viewportWidth <= 0 || viewportHeight <= 0 ) {
		return NULL;
	}

	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_DEPTH;
	opts.width = viewportWidth;
	opts.height = viewportHeight;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;

	rbSceneRenderTargetPreserveDepthImage = globalImages->ScratchImage( "_scenePreserveDepth", &opts, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	return rbSceneRenderTargetPreserveDepthImage;
}

static void RB_CaptureSceneRenderTargetPreserveDepthImage( void ) {
	rbSceneRenderTargetPreserveDepthFrame = -1;
	rbSceneRenderTargetPreserveDepthTarget = NULL;
	rbSceneRenderTargetPreserveDepthWidth = 0;
	rbSceneRenderTargetPreserveDepthHeight = 0;

	if ( !RB_IsSceneRenderTexture( backEnd.renderTexture ) || backEnd.viewDef == NULL ) {
		return;
	}
	if ( !RB_ShouldPreserveSceneRenderTargetFarDepth( backEnd.viewDef ) ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	idImage *depthImage = RB_EnsureSceneRenderTargetPreserveDepthImage( viewportWidth, viewportHeight );
	if ( depthImage == NULL ) {
		return;
	}

	depthImage->CopyDepthbuffer(
		backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	rbSceneRenderTargetPreserveDepthFrame = backEnd.frameCount;
	rbSceneRenderTargetPreserveDepthTarget = R_GetDefaultRenderTarget();
	rbSceneRenderTargetPreserveDepthWidth = viewportWidth;
	rbSceneRenderTargetPreserveDepthHeight = viewportHeight;
	RB_NoteFinishedDepthCopy( depthImage, viewportWidth, viewportHeight );
}

static bool RB_EnsureSceneRenderTexture( const viewDef_t *sceneTargetView ) {
	if ( sceneTargetView == NULL ) {
		return false;
	}

	int scaledWidth = 0;
	int scaledHeight = 0;
	const bool scaledScene = RB_ComputeScaledSceneSize( sceneTargetView,
		scaledWidth, scaledHeight );
	const int targetWidth = scaledScene ? scaledWidth : Max( glConfig.vidWidth, sceneTargetView->viewport.x2 + 1 );
	const int targetHeight = scaledScene ? scaledHeight : Max( glConfig.vidHeight, sceneTargetView->viewport.y2 + 1 );
	// Follow the created context where the window carries MSAA: it can differ
	// from the archived preference after a strict device request or driver
	// fallback, and unknown samples do not authorize allocating a multisampled
	// target. A single-sample window leaves the count to the setting.
	const int requestedSamples = Max( 0, R_ViewFramebufferSamples() );
	// Any non-native scene target already requires a resolve. Keep it
	// single-sample instead of stacking an MSAA FP16 FBO on top of the scale
	// transition; temporal AA owns antialiasing when enabled.
	// A context without multisample textures (macOS's OpenGL 2.1 legacy
	// context, whose window still carries MSAA) cannot multisample the target.
	// idImage::AllocImage would drop the samples itself, but the image then
	// never equals the request, so ScratchImage reallocated both images and
	// warned twice on every frame (#257).
	const int sceneSamples = ( !scaledScene && requestedSamples > 1
		&& !R_TemporalPresentation_TemporalAARequested()
		&& !R_TemporalPresentation_ScreenSpaceEffectsRequested()
		&& !R_ModernGLExecutor_ModernVisibleRequestedForPost()
		&& R_GLMultisampleTexturesAvailable() ) ? requestedSamples : 0;

	if ( targetWidth <= 0 || targetHeight <= 0 ) {
		return false;
	}

	idImageOpts colorOpts;
	colorOpts.textureType = TT_2D;
	colorOpts.format = FMT_RGBA16F;
	colorOpts.width = targetWidth;
	colorOpts.height = targetHeight;
	colorOpts.numLevels = 1;
	colorOpts.numMSAASamples = sceneSamples;
	colorOpts.isPersistant = true;
	rbSceneColorImage = globalImages->ScratchImage( "_hdrSceneColor", &colorOpts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );

	idImageOpts depthOpts;
	depthOpts.textureType = TT_2D;
	depthOpts.format = FMT_DEPTH_STENCIL;
	depthOpts.width = targetWidth;
	depthOpts.height = targetHeight;
	depthOpts.numLevels = 1;
	depthOpts.numMSAASamples = sceneSamples;
	depthOpts.isPersistant = true;
	rbSceneDepthStencilImage = globalImages->ScratchImage( "_hdrSceneDepthStencil", &depthOpts, TF_NEAREST, TR_CLAMP, TD_DEPTH );

	if ( rbSceneColorImage == NULL || rbSceneDepthStencilImage == NULL ) {
		return false;
	}

	const bool recreateRenderTexture =
		( rbSceneRenderTexture == NULL ) ||
		( rbSceneRenderTexture->GetWidth() != targetWidth ) ||
		( rbSceneRenderTexture->GetHeight() != targetHeight ) ||
		( rbSceneRenderTextureSamples != sceneSamples );

	if ( recreateRenderTexture ) {
		rbBackendTemporalHistoryValid = false;
		rbBackendTemporalHistoryFrame = -1;
		RB_InvalidateStoredTemporalHistory();
		if ( rbSceneRenderTexture != NULL ) {
			tr.DestroyRenderTexture( rbSceneRenderTexture );
			rbSceneRenderTexture = NULL;
		}
		rbSceneRenderTexture = tr.CreateRenderTexture( rbSceneColorImage, rbSceneDepthStencilImage );
		rbSceneRenderTextureSamples = sceneSamples;
		rbSceneRenderTargetClearedFrame = -1;
		rbSceneRenderTargetClearedTarget = NULL;
	}

	return rbSceneRenderTexture != NULL;
}

/*
The window starts every frame from r_clear's color (RB_SetBuffer), but a 3D
view clears only depth and stencil. Drawn into the scene target, the pixels no
surface covers (the void beyond a map's geometry, a sky that render-demo
playback does not draw) used to keep the previous frame's composite, which
bloom and tone mapping then took in again: a frozen view brightened frame by
frame, and demo playback, which first draws through this target, never held
still. The first view to draw into the target in a frame clears it as the
window is cleared, so an inline portal sky drawn before its root view stays.
Called with the target current.
*/
static void RB_BeginSceneRenderTargetFrame( void ) {
	const idRenderTexture *defaultTarget = R_GetDefaultRenderTarget();
	if ( rbSceneRenderTargetClearedFrame == backEnd.frameCount && rbSceneRenderTargetClearedTarget == defaultTarget ) {
		return;
	}
	rbSceneRenderTargetClearedFrame = backEnd.frameCount;
	rbSceneRenderTargetClearedTarget = defaultTarget;
	float color[4];
	if ( !RB_FrameClearColor( color ) ) {
		return;
	}
	// color writes on, and the whole target rather than the view's scissor
	GL_State( GLS_DEFAULT );
	const bool scissorTest = glIsEnabled( GL_SCISSOR_TEST ) == GL_TRUE;
	glDisable( GL_SCISSOR_TEST );
	glClearColor( color[0], color[1], color[2], color[3] );
	glClear( GL_COLOR_BUFFER_BIT );
	if ( scissorTest ) {
		glEnable( GL_SCISSOR_TEST );
	}
}

static bool RB_SceneRenderTargetRequested( void ) {
	if ( backEnd.renderTexture != NULL ) {
		return false;
	}
	return RB_ViewRequestsSceneRenderTarget( backEnd.viewDef );
}

static bool RB_InlineSubviewSceneRenderTargetRequested( void ) {
	if ( backEnd.renderTexture != NULL ) {
		return false;
	}
	if ( !RB_IsInlineSubviewOfScenePostProcessView( backEnd.viewDef ) ) {
		return false;
	}
	return RB_ViewRequestsSceneRenderTarget( backEnd.viewDef->superView );
}

static void RB_BeginFullscreenPostProcessPass( int scissorX, int scissorY, int scissorWidth, int scissorHeight ) {
	// Fullscreen post-process passes must never inherit stale light/material scissors.
	glEnable( GL_SCISSOR_TEST );
	glScissor( scissorX, scissorY, scissorWidth, scissorHeight );

	// Fullscreen composites must start from a known programmable-pipeline state.
	// Level changes and SP/MP transitions can leave legacy ARB programs bound or
	// higher texture units configured by material stages, which causes the
	// tonemap/bloom fullscreen quad to sample garbage or render solid black.
	glUseProgramObjectARB( 0 );
	glDisable( GL_VERTEX_PROGRAM_ARB );
	glDisable( GL_FRAGMENT_PROGRAM_ARB );
	glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );
	glBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, 0 );

	glMatrixMode( GL_MODELVIEW );
	glLoadIdentity();
	glMatrixMode( GL_PROJECTION );
	glPushMatrix();
	glLoadIdentity();
	glOrtho( 0, 1, 0, 1, -1, 1 );

	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
	GL_Cull( CT_TWO_SIDED );

	const int maxStateUnits = Max( 0, Min( MAX_MULTITEXTURE_UNITS, Min( glConfig.maxTextureUnits, glConfig.maxTextureImageUnits ) ) );
	for ( int unit = 0; unit < maxStateUnits; unit++ ) {
		GL_SelectTexture( unit );
		glDisable( GL_TEXTURE_GEN_S );
		glDisable( GL_TEXTURE_GEN_T );
		glDisable( GL_TEXTURE_GEN_R );
		glDisable( GL_TEXTURE_GEN_Q );
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
		globalImages->BindNull();
	}

	GL_SelectTexture( 0 );
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
}

static void RB_DrawFullscreenPostProcessQuad( int viewportWidth, int viewportHeight, int textureWidth, int textureHeight ) {
	const float maxS = static_cast<float>( viewportWidth ) / static_cast<float>( textureWidth );
	const float maxT = static_cast<float>( viewportHeight ) / static_cast<float>( textureHeight );

	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBegin( GL_QUADS );
	glTexCoord2f( 0.0f, 0.0f );
	glVertex2f( 0.0f, 0.0f );
	glTexCoord2f( 0.0f, maxT );
	glVertex2f( 0.0f, 1.0f );
	glTexCoord2f( maxS, maxT );
	glVertex2f( 1.0f, 1.0f );
	glTexCoord2f( maxS, 0.0f );
	glVertex2f( 1.0f, 0.0f );
	glEnd();
}

static void RB_DrawFullscreenPostProcessQuadUnitUV( void ) {
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBegin( GL_QUADS );
	glTexCoord2f( 0.0f, 0.0f );
	glVertex2f( 0.0f, 0.0f );
	glTexCoord2f( 0.0f, 1.0f );
	glVertex2f( 0.0f, 1.0f );
	glTexCoord2f( 1.0f, 1.0f );
	glVertex2f( 1.0f, 1.0f );
	glTexCoord2f( 1.0f, 0.0f );
	glVertex2f( 1.0f, 0.0f );
	glEnd();
}

static bool RB_IsSMAAPostAAGLSLProgram( const newShaderStage_t *stage ) {
	if ( stage == NULL || !stage->glslProgram ) {
		return false;
	}

	const char *name = stage->glslProgramName;
	return idStr::Icmp( name, "smaa_edge.fs" ) == 0 ||
		idStr::Icmp( name, "glprogs/smaa_edge.fs" ) == 0 ||
		idStr::Icmp( name, "smaa_weights.fs" ) == 0 ||
		idStr::Icmp( name, "glprogs/smaa_weights.fs" ) == 0 ||
		idStr::Icmp( name, "smaa_blend.fs" ) == 0 ||
		idStr::Icmp( name, "glprogs/smaa_blend.fs" ) == 0;
}

static void RB_PoisonPostAAGLSLStateForValidation( void ) {
	if ( !r_postAAStatePoisonTest.GetBool() ) {
		return;
	}

	static bool logged = false;
	if ( !logged ) {
		common->Printf( "PostAA state-poison validation active: dirtying active texture/client state before SMAA fullscreen draws.\n" );
		logged = true;
	}

	const int maxStateUnits = Max( 0, Min( MAX_MULTITEXTURE_UNITS, Min( glConfig.maxTextureUnits, glConfig.maxTextureImageUnits ) ) );
	const int dirtyUnit = maxStateUnits > 1 ? Min( maxStateUnits - 1, 3 ) : 0;
	GL_SelectTexture( dirtyUnit );
}

static void RB_DrawSMAAExplicitFullscreenQuad( void ) {
	static const GLfloat positions[8] = {
		-1.0f,  1.0f,
		-1.0f, -1.0f,
		 1.0f,  1.0f,
		 1.0f, -1.0f
	};
	static const GLfloat texCoords[8] = {
		0.0f, 1.0f,
		0.0f, 0.0f,
		1.0f, 1.0f,
		1.0f, 0.0f
	};

	glDisableClientState( GL_VERTEX_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisableClientState( GL_NORMAL_ARRAY );
	const int maxStateUnits = Max( 0, Min( MAX_MULTITEXTURE_UNITS, Min( glConfig.maxTextureUnits, glConfig.maxTextureImageUnits ) ) );
	for ( int unit = 0; unit < maxStateUnits; unit++ ) {
		GL_SelectTexture( unit );
		glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	}

	GLint previousArrayBuffer = 0;
	glGetIntegerv( GL_ARRAY_BUFFER_BINDING_ARB, &previousArrayBuffer );
	idVertexCache::BindArrayBuffer( 0 );

	glVertexAttribPointerARB( 0, 2, GL_FLOAT, false, 0, positions );
	glVertexAttribPointerARB( 8, 2, GL_FLOAT, false, 0, texCoords );
	glEnableVertexAttribArrayARB( 0 );
	glEnableVertexAttribArrayARB( 8 );

	const int previousCullType = backEnd.glState.faceCulling;
	GL_Cull( CT_TWO_SIDED );

	glDrawArrays( GL_TRIANGLE_STRIP, 0, 4 );
	backEnd.pc.c_drawElements++;
	backEnd.pc.c_drawIndexes += 4;
	backEnd.pc.c_drawVertexes += 4;

	if ( previousCullType >= CT_FRONT_SIDED && previousCullType <= CT_TWO_SIDED ) {
		GL_Cull( previousCullType );
	}

	glDisableVertexAttribArrayARB( 8 );
	glDisableVertexAttribArrayARB( 0 );

	idVertexCache::BindArrayBuffer( static_cast<GLuint>( previousArrayBuffer ) );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
}

static void RB_EndFullscreenPostProcessPass( void ) {
	glMatrixMode( GL_PROJECTION );
	glPopMatrix();
	glEnable( GL_DEPTH_TEST );
	glEnable( GL_STENCIL_TEST );
	glMatrixMode( GL_MODELVIEW );
	GL_Cull( CT_FRONT_SIDED );
}

/*
====================
RB_VR_DrawImageRect

openQ4 VR desktop mirror: draws texture coordinates [s0,t0]-[s1,t1] of an
image into a pixel rectangle of the bound framebuffer. The window may be
multisampled, which rules out a blit.
====================
*/
void RB_VR_DrawImageRect( idImage *image, int x, int y, int width, int height, float s0, float t0, float s1, float t1 ) {
	if ( image == NULL || width <= 0 || height <= 0 ) {
		return;
	}
	glViewport( x, y, width, height );
	RB_BeginFullscreenPostProcessPass( x, y, width, height );
	GL_SelectTexture( 0 );
	image->Bind();
	GL_TexEnv( GL_MODULATE );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBegin( GL_QUADS );
	glTexCoord2f( s0, t0 );
	glVertex2f( 0.0f, 0.0f );
	glTexCoord2f( s0, t1 );
	glVertex2f( 0.0f, 1.0f );
	glTexCoord2f( s1, t1 );
	glVertex2f( 1.0f, 1.0f );
	glTexCoord2f( s1, t0 );
	glVertex2f( 1.0f, 0.0f );
	glEnd();
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
}

struct rbBuiltinUniformDef_t {
	const char *name;
	int components;
};

enum rbLightGridUniformIndex_t {
	RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_S = 0,
	RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_T,
	RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_S,
	RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_T,
	RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW0,
	RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW1,
	RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW2,
	RB_LIGHTGRID_UNIFORM_LIGHTGRID_ORIGIN,
	RB_LIGHTGRID_UNIFORM_LIGHTGRID_SIZE,
	RB_LIGHTGRID_UNIFORM_LIGHTGRID_BOUNDS,
	RB_LIGHTGRID_UNIFORM_ATLAS_INFO,
	RB_LIGHTGRID_UNIFORM_VISIBILITY_INFO,
	RB_LIGHTGRID_UNIFORM_PROBE_INFO,
	RB_LIGHTGRID_UNIFORM_BLEND_INFO,
	RB_LIGHTGRID_UNIFORM_PORTAL_PLANE,
	RB_LIGHTGRID_UNIFORM_PORTAL_BOUNDS_MIN,
	RB_LIGHTGRID_UNIFORM_PORTAL_BOUNDS_MAX,
	RB_LIGHTGRID_UNIFORM_DEBUG_INFO,
	RB_LIGHTGRID_UNIFORM_DEPTH_INFO,
	RB_LIGHTGRID_UNIFORM_DEPTH_VIEWPORT,
	RB_LIGHTGRID_UNIFORM_COLOR_INFO,
	RB_LIGHTGRID_UNIFORM_DIFFUSE_COLOR,
	RB_LIGHTGRID_UNIFORM_VERTEX_COLOR_PARAMS,
	RB_LIGHTGRID_UNIFORM_FLAT_DIFFUSE_PARAMS,
	RB_LIGHTGRID_UNIFORM_COUNT
};

static newShaderStage_t rbLightGridIndirectStage;
static bool rbLightGridIndirectStageInitialized = false;
static bool rbLightGridDepthCompareAvailable = false;
static int rbLightGridDepthCompareWidth = 0;
static int rbLightGridDepthCompareHeight = 0;

enum rbPlayerRimlightUniformIndex_t {
	RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW0 = 0,
	RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW1,
	RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW2,
	RB_PLAYER_RIMLIGHT_UNIFORM_VIEW_ORIGIN,
	RB_PLAYER_RIMLIGHT_UNIFORM_COLOR,
	RB_PLAYER_RIMLIGHT_UNIFORM_PARAMS,
	RB_PLAYER_RIMLIGHT_UNIFORM_COUNT
};

static newShaderStage_t rbPlayerRimlightStage;
static bool rbPlayerRimlightStageInitialized = false;

enum rbPlayerOutlineUniformIndex_t {
	RB_PLAYER_OUTLINE_UNIFORM_COLOR = 0,
	RB_PLAYER_OUTLINE_UNIFORM_PARAMS,
	RB_PLAYER_OUTLINE_UNIFORM_COUNT
};

static newShaderStage_t rbPlayerOutlineStage;
static bool rbPlayerOutlineStageInitialized = false;

static void RB_InitLightGridIndirectStage( void ) {
	if ( rbLightGridIndirectStageInitialized ) {
		return;
	}

	memset( &rbLightGridIndirectStage, 0, sizeof( rbLightGridIndirectStage ) );
	rbLightGridIndirectStage.glslProgram = true;
	idStr::Copynz( rbLightGridIndirectStage.glslProgramName, "lightgrid_indirect.fs", sizeof( rbLightGridIndirectStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_LIGHTGRID_UNIFORM_COUNT] = {
		{ "uBumpMatrixS", 4 },
		{ "uBumpMatrixT", 4 },
		{ "uDiffuseMatrixS", 4 },
		{ "uDiffuseMatrixT", 4 },
		{ "uModelMatrixRow0", 4 },
		{ "uModelMatrixRow1", 4 },
		{ "uModelMatrixRow2", 4 },
		{ "uLightGridOrigin", 4 },
		{ "uLightGridSize", 4 },
		{ "uLightGridBounds", 4 },
		{ "uAtlasInfo", 4 },
		{ "uVisibilityInfo", 4 },
		{ "uProbeInfo", 4 },
		{ "uBlendInfo", 4 },
		{ "uPortalPlane", 4 },
		{ "uPortalBoundsMin", 4 },
		{ "uPortalBoundsMax", 4 },
		{ "uDebugInfo", 4 },
		{ "uDepthInfo", 4 },
		{ "uDepthViewport", 4 },
		{ "uColorInfo", 4 },
		{ "uDiffuseColor", 4 },
		{ "uVertexColorParams", 2 },
		{ "uFlatDiffuseParams", 4 }
	};

	rbLightGridIndirectStage.numShaderParms = RB_LIGHTGRID_UNIFORM_COUNT;
	for ( int i = 0; i < RB_LIGHTGRID_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbLightGridIndirectStage.shaderParmNames[i], uniforms[i].name, sizeof( rbLightGridIndirectStage.shaderParmNames[i] ) );
		rbLightGridIndirectStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbLightGridIndirectStage.numShaderTextures = 6;
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[0], "uBumpMap", sizeof( rbLightGridIndirectStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[1], "uDiffuseMap", sizeof( rbLightGridIndirectStage.shaderTextureNames[1] ) );
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[2], "uLightGridAtlas", sizeof( rbLightGridIndirectStage.shaderTextureNames[2] ) );
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[3], "uLightGridVisibilityAtlas", sizeof( rbLightGridIndirectStage.shaderTextureNames[3] ) );
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[4], "uLightGridProbeAtlas", sizeof( rbLightGridIndirectStage.shaderTextureNames[4] ) );
	idStr::Copynz( rbLightGridIndirectStage.shaderTextureNames[5], "uSceneDepth", sizeof( rbLightGridIndirectStage.shaderTextureNames[5] ) );

	rbLightGridIndirectStageInitialized = true;
}

static void RB_InitPlayerRimlightStage( void ) {
	if ( rbPlayerRimlightStageInitialized ) {
		return;
	}

	memset( &rbPlayerRimlightStage, 0, sizeof( rbPlayerRimlightStage ) );
	rbPlayerRimlightStage.glslProgram = true;
	idStr::Copynz( rbPlayerRimlightStage.glslProgramName, "player_rimlight.fs", sizeof( rbPlayerRimlightStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_PLAYER_RIMLIGHT_UNIFORM_COUNT] = {
		{ "uModelMatrixRow0", 4 },
		{ "uModelMatrixRow1", 4 },
		{ "uModelMatrixRow2", 4 },
		{ "uViewOrigin", 4 },
		{ "uColor", 4 },
		{ "uRimParams", 4 }
	};

	rbPlayerRimlightStage.numShaderParms = RB_PLAYER_RIMLIGHT_UNIFORM_COUNT;
	for ( int i = 0; i < RB_PLAYER_RIMLIGHT_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbPlayerRimlightStage.shaderParmNames[i], uniforms[i].name, sizeof( rbPlayerRimlightStage.shaderParmNames[i] ) );
		rbPlayerRimlightStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbPlayerRimlightStageInitialized = true;
}

static void RB_InitPlayerOutlineStage( void ) {
	if ( rbPlayerOutlineStageInitialized ) {
		return;
	}

	memset( &rbPlayerOutlineStage, 0, sizeof( rbPlayerOutlineStage ) );
	rbPlayerOutlineStage.glslProgram = true;
	idStr::Copynz( rbPlayerOutlineStage.glslProgramName, "player_outline.fs", sizeof( rbPlayerOutlineStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_PLAYER_OUTLINE_UNIFORM_COUNT] = {
		{ "uColor", 4 },
		{ "uOutlineParams", 4 }
	};

	rbPlayerOutlineStage.numShaderParms = RB_PLAYER_OUTLINE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_PLAYER_OUTLINE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbPlayerOutlineStage.shaderParmNames[i], uniforms[i].name, sizeof( rbPlayerOutlineStage.shaderParmNames[i] ) );
		rbPlayerOutlineStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbPlayerOutlineStageInitialized = true;
}

enum rbSSAOUniformIndex_t {
	RB_SSAO_UNIFORM_INV_TEX_SIZE = 0,
	RB_SSAO_UNIFORM_PROJECTION_INFO,
	RB_SSAO_UNIFORM_DEPTH_PROJECTION,
	RB_SSAO_UNIFORM_PROJECTION_SCALE,
	RB_SSAO_UNIFORM_RADIUS,
	RB_SSAO_UNIFORM_BIAS,
	RB_SSAO_UNIFORM_INTENSITY,
	RB_SSAO_UNIFORM_POWER,
	RB_SSAO_UNIFORM_MAX_DISTANCE,
	RB_SSAO_UNIFORM_SAMPLE_COUNT,
	RB_SSAO_UNIFORM_DEBUG_VIEW,
	RB_SSAO_UNIFORM_MODE,
	RB_SSAO_UNIFORM_FIELD_INV_SIZE,
	RB_SSAO_UNIFORM_MULTIPLY,
	RB_SSAO_UNIFORM_HALF_INFO,
	RB_SSAO_UNIFORM_BLUR_AXIS,
	RB_SSAO_UNIFORM_AO_INFO,
	RB_SSAO_UNIFORM_COUNT
};

static newShaderStage_t rbSSAOStage;
static bool rbSSAOStageInitialized = false;
static idImage *rbSSAOWorldDepthImage = NULL;
static idImage *rbSSAOFinalDepthImage = NULL;
// The world snapshot's own multisampled depth target (RB_EnsureSSAOWorldDepthTarget),
// resolved into _ssaoWorldDepth by the snapshot's first reader.
static idImage *rbSSAOWorldDepthTargetImage = NULL;
static idRenderTexture *rbSSAOWorldDepthRenderTexture = NULL;
static idImage *rbSSAOWorldDepthPending = NULL;
static const viewDef_t *rbSSAOWorldDepthPendingView = NULL;
static int rbSSAOWorldDepthPendingFrame = -1;
static int rbSSAOWorldDepthPendingRect[4];
static int rbSSAOWorldDepthFrame = -1;
static int rbSSAOWorldDepthWidth = 0;
static int rbSSAOWorldDepthHeight = 0;

/*
Native PBR keeps SSAO off its direct light (PBR production readiness, Stage
D). A view with native PBR world surfaces snapshots the world depth twice,
classic surfaces alone and then with native PBR, and right after the depth
prepass draws an occlusion field from them: r is the occlusion native PBR
folds into the AO of its indirect light (draw_pbr.cpp), g the factor the post
pass gives classic world pixels, b marks pixels with world depth. The post
pass then applies g instead of computing the occlusion again, so native PBR
pixels keep their direct light and classic pixels darken exactly as before.
*/
static idImage *rbSSAOClassicDepthImage = NULL;
static idImage *rbSSAOFieldImage = NULL;
static idRenderTexture *rbSSAOFieldRenderTexture = NULL;
static const viewDef_t *rbSSAOIndirectView = NULL;
static const viewDef_t *rbSSAOFieldView = NULL;
static int rbSSAOFieldFrame = -1;
static int rbSSAOFieldWidth = 0;
static int rbSSAOFieldHeight = 0;

/*
The occlusion target (RB_DrawSSAOOcclusion): the raw AO of every view pixel,
or with R_SSAOHalfResolution (FPS-04) of the even pixel of each 2x2 block,
with that pixel's view depth and depth slope, as Vulkan's
VK_Post_DrawSSAOOcclusion draws it. The classic resolve and native PBR's
field filter it.
*/
static idImage *rbSSAOOcclusionImage = NULL;
static idRenderTexture *rbSSAOOcclusionRenderTexture = NULL;
// The horizontal filter pass's output, the vertical pass's input.
static idImage *rbSSAOFilterImage = NULL;
static idRenderTexture *rbSSAOFilterRenderTexture = NULL;

static idCVar r_glSSAOReferenceComposition( "r_glSSAOReferenceComposition", "0", CVAR_RENDERER | CVAR_BOOL,
	"OpenGL SSAO validation reference: darken a resolved copy of the scene with the filtered occlusion instead of multiplying it into the scene target" );
static idCVar r_glSSAOReferenceSnapshot( "r_glSSAOReferenceSnapshot", "0", CVAR_RENDERER | CVAR_BOOL,
	"OpenGL SSAO validation reference: draw the world-depth snapshot into the scene's own depth and resolve it at once instead of into a depth target of its own resolved where SSAO reads it" );

static void RB_ResolveSSAOWorldDepth( void );
// The last 3D view drawn into a render texture, recorded by RB_STD_DrawView.
static const idRenderTexture *rbSceneTargetDepthViewTarget = NULL;
static const viewDef_t *rbSceneTargetDepthView = NULL;
static int rbSceneTargetDepthViewFrame = -1;

static bool RB_SSAOFieldValid( void ) {
	return rbSSAOFieldFrame == backEnd.frameCount && rbSSAOFieldView == backEnd.viewDef
		&& rbSSAOFieldImage != NULL && rbSSAOFieldWidth > 0 && rbSSAOFieldHeight > 0;
}

/*
==================
RB_SSAOIndirectField

The field of the view being drawn, for native PBR indirect light.
==================
*/
bool RB_SSAOIndirectField( idImage **image, float invSize[2] ) {
	if ( !RB_SSAOFieldValid() ) {
		return false;
	}
	*image = rbSSAOFieldImage;
	invSize[0] = 1.0f / static_cast<float>( rbSSAOFieldWidth );
	invSize[1] = 1.0f / static_cast<float>( rbSSAOFieldHeight );
	return true;
}

static bool RB_SSAORequestedForCurrentView( void ) {
	if ( r_skipPostProcess.GetBool() || !r_ssao.GetBool() ) {
		return false;
	}
	if ( !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	if ( !RB_IsMainScenePostProcessView() ) {
		return false;
	}
	return r_ssaoRadius.GetFloat() > 0.0f && r_ssaoIntensity.GetFloat() > 0.0f;
}

static idImage *RB_EnsureSSAODepthScratchImage( idImage *&image, const char *name, int viewportWidth, int viewportHeight ) {
	if ( globalImages == NULL || viewportWidth <= 0 || viewportHeight <= 0 ) {
		return NULL;
	}

	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_DEPTH;
	opts.width = viewportWidth;
	opts.height = viewportHeight;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;

	image = globalImages->ScratchImage( name, &opts, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	return image;
}

static void RB_InitSSAOStage( void ) {
	if ( rbSSAOStageInitialized ) {
		return;
	}

	memset( &rbSSAOStage, 0, sizeof( rbSSAOStage ) );
	rbSSAOStage.glslProgram = true;
	idStr::Copynz( rbSSAOStage.glslProgramName, "ssao.fs", sizeof( rbSSAOStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_SSAO_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "projectionInfo", 4 },
		{ "depthProjection", 2 },
		{ "projectionScale", 1 },
		{ "ssaoRadius", 1 },
		{ "ssaoBias", 1 },
		{ "ssaoIntensity", 1 },
		{ "ssaoPower", 1 },
		{ "ssaoMaxDistance", 1 },
		{ "ssaoSampleCount", 1 },
		{ "ssaoDebugView", 1 },
		{ "ssaoMode", 1 },
		{ "fieldInvSize", 2 },
		{ "ssaoMultiply", 1 },
		{ "halfInfo", 4 },
		{ "blurAxis", 2 },
		{ "aoInfo", 4 }
	};

	rbSSAOStage.numShaderParms = RB_SSAO_UNIFORM_COUNT;
	for ( int i = 0; i < RB_SSAO_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbSSAOStage.shaderParmNames[i], uniforms[i].name, sizeof( rbSSAOStage.shaderParmNames[i] ) );
		rbSSAOStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbSSAOStage.numShaderTextures = 5;
	idStr::Copynz( rbSSAOStage.shaderTextureNames[0], "Scene", sizeof( rbSSAOStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbSSAOStage.shaderTextureNames[1], "DepthBuffer", sizeof( rbSSAOStage.shaderTextureNames[1] ) );
	idStr::Copynz( rbSSAOStage.shaderTextureNames[2], "FinalDepthBuffer", sizeof( rbSSAOStage.shaderTextureNames[2] ) );
	idStr::Copynz( rbSSAOStage.shaderTextureNames[3], "ClassicDepthBuffer", sizeof( rbSSAOStage.shaderTextureNames[3] ) );
	idStr::Copynz( rbSSAOStage.shaderTextureNames[4], "AOField", sizeof( rbSSAOStage.shaderTextureNames[4] ) );

	rbSSAOStageInitialized = true;
}

static void RB_BindSSAODepthImage( int unit, idImage *image ) {
	GL_SelectTexture( unit );
	image->Bind();
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
}

/*
==================
RB_DrawSSAOPass

One SSAO draw over the view's scissor into the bound target: mode 0 darkens
the lit scene unfiltered, 1 writes the occlusion field before lighting, 2
applies the field's classic factor to the lit scene, 3 writes the raw AO into
the bound occlusion target (halfTarget set), 5 filters it along blurAxis into
the other target of that size (halfTarget set) and 4 darkens the lit scene
with the filtered AO. Unused inputs bind the white image. A multiply blend has the pass
write the factor alone into every sample of the scene target instead of
reading a resolved copy of the scene.
==================
*/
static void RB_DrawSSAOPass( float mode, idImage *sceneImage, idImage *depthImage, idImage *finalDepthImage,
		idImage *classicDepthImage, idImage *fieldImage, int viewportWidth, int viewportHeight,
		int textureWidth, int textureHeight, bool multiply = false, const GLfloat *halfInfo = NULL,
		bool halfTarget = false, const GLfloat *blurAxis = NULL ) {
	const GLfloat projX = backEnd.viewDef->projectionMatrix[0];
	const GLfloat projY = backEnd.viewDef->projectionMatrix[5];
	const int depthTextureWidth = depthImage->GetOpts().width;
	const int depthTextureHeight = depthImage->GetOpts().height;

	if ( halfTarget ) {
		RB_BeginFullscreenPostProcessPass( 0, 0, viewportWidth, viewportHeight );
	} else {
		backEnd.currentScissor = backEnd.viewDef->scissor;

		RB_BeginFullscreenPostProcessPass(
			backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
			backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
			backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
			backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
	}
	if ( multiply ) {
		GL_State( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
	}

	GL_SelectTexture( 0 );
	// A multiplied pass never reads the scene; keep the target's image unbound.
	( sceneImage != NULL && !multiply ? sceneImage : globalImages->whiteImage )->Bind();
	RB_BindSSAODepthImage( 1, depthImage );
	RB_BindSSAODepthImage( 2, finalDepthImage );
	RB_BindSSAODepthImage( 3, classicDepthImage != NULL ? classicDepthImage : finalDepthImage );
	GL_SelectTexture( 4 );
	( fieldImage != NULL ? fieldImage : globalImages->whiteImage )->Bind();
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( (GLhandleARB)rbSSAOStage.glslProgramObject );

	for ( int i = 0; i < rbSSAOStage.numShaderTextures; i++ ) {
		if ( rbSSAOStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbSSAOStage.shaderTextureLocations[i], i );
		}
	}

	const GLfloat radius = r_ssaoRadius.GetFloat();
	const GLfloat intensity = r_ssaoIntensity.GetFloat();
	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( depthTextureWidth ),
		1.0f / static_cast<GLfloat>( depthTextureHeight )
	};
	const GLfloat projectionInfo[4] = {
		1.0f / projX,
		1.0f / projY,
		backEnd.viewDef->projectionMatrix[8],
		backEnd.viewDef->projectionMatrix[9]
	};
	const GLfloat depthProjection[2] = {
		backEnd.viewDef->projectionMatrix[10],
		backEnd.viewDef->projectionMatrix[14]
	};
	const GLfloat projectionScale = 0.5f * static_cast<GLfloat>( depthTextureHeight ) * idMath::Fabs( projY );
	const GLfloat bias = r_ssaoBias.GetFloat();
	const GLfloat power = r_ssaoPower.GetFloat();
	const GLfloat maxDistance = r_ssaoMaxDistance.GetFloat();
	const GLfloat sampleCount = static_cast<GLfloat>( idMath::ClampInt( 4, 32, r_ssaoSamples.GetInteger() ) );
	const GLfloat debugView = r_ssaoDebug.GetBool() ? 1.0f : 0.0f;
	const GLfloat fieldInvSize[2] = {
		rbSSAOFieldWidth > 0 ? 1.0f / static_cast<GLfloat>( rbSSAOFieldWidth ) : 0.0f,
		rbSSAOFieldHeight > 0 ? 1.0f / static_cast<GLfloat>( rbSSAOFieldHeight ) : 0.0f
	};

	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_PROJECTION_INFO] >= 0 ) {
		glUniform4fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_PROJECTION_INFO], 1, projectionInfo );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_DEPTH_PROJECTION] >= 0 ) {
		glUniform2fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_DEPTH_PROJECTION], 1, depthProjection );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_PROJECTION_SCALE] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_PROJECTION_SCALE], projectionScale );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_RADIUS] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_RADIUS], radius );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_BIAS] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_BIAS], bias );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_INTENSITY] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_INTENSITY], intensity );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_POWER] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_POWER], power );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MAX_DISTANCE] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MAX_DISTANCE], maxDistance );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_SAMPLE_COUNT] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_SAMPLE_COUNT], sampleCount );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_DEBUG_VIEW] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_DEBUG_VIEW], debugView );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MODE] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MODE], mode );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_FIELD_INV_SIZE] >= 0 ) {
		glUniform2fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_FIELD_INV_SIZE], 1, fieldInvSize );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MULTIPLY] >= 0 ) {
		glUniform1fARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_MULTIPLY], multiply ? 1.0f : 0.0f );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_HALF_INFO] >= 0 ) {
		static const GLfloat noHalfInfo[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		glUniform4fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_HALF_INFO], 1, halfInfo != NULL ? halfInfo : noHalfInfo );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_AO_INFO] >= 0 ) {
		GLfloat aoInfo[4];
		R_SSAOMethodInfo( backEnd.viewDef, aoInfo );
		glUniform4fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_AO_INFO], 1, aoInfo );
	}
	if ( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_BLUR_AXIS] >= 0 ) {
		static const GLfloat noBlurAxis[2] = { 0.0f, 0.0f };
		glUniform2fvARB( rbSSAOStage.shaderParmLocations[RB_SSAO_UNIFORM_BLUR_AXIS], 1, blurAxis != NULL ? blurAxis : noBlurAxis );
	}

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );

	glUseProgramObjectARB( 0 );
	for ( int unit = 4; unit >= 0; unit-- ) {
		GL_SelectTexture( unit );
		globalImages->BindNull();
	}
	RB_EndFullscreenPostProcessPass();
}

static bool RB_EnsureSSAOFieldTarget( int width, int height ) {
	if ( globalImages == NULL || width <= 0 || height <= 0 ) {
		return false;
	}
	idImageOpts opts;
	opts.textureType = TT_2D;
	// Half floats, like Vulkan's field: classic pixels keep the precision
	// the classic pass multiplies them with.
	opts.format = FMT_RGBA16F;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	rbSSAOFieldImage = globalImages->ScratchImage( "_ssaoField", &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( rbSSAOFieldImage == NULL ) {
		return false;
	}
	if ( rbSSAOFieldRenderTexture == NULL ) {
		rbSSAOFieldRenderTexture = tr.CreateRenderTexture( rbSSAOFieldImage, NULL );
	} else if ( rbSSAOFieldRenderTexture->GetWidth() != width || rbSSAOFieldRenderTexture->GetHeight() != height ) {
		tr.ResizeRenderTexture( rbSSAOFieldRenderTexture, width, height );
	}
	return rbSSAOFieldRenderTexture != NULL;
}

static bool RB_EnsureSSAOTarget( idImage *&image, idRenderTexture *&renderTexture, const char *name, int width, int height ) {
	if ( globalImages == NULL || width <= 0 || height <= 0 ) {
		return false;
	}
	idImageOpts opts;
	opts.textureType = TT_2D;
	// r: AO, g: view depth (negative where no AO applies), ba: its slope, as on Vulkan.
	opts.format = FMT_RGBA16F;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	image = globalImages->ScratchImage( name, &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( image == NULL ) {
		return false;
	}
	if ( renderTexture == NULL ) {
		renderTexture = tr.CreateRenderTexture( image, NULL );
	} else if ( renderTexture->GetWidth() != width || renderTexture->GetHeight() != height ) {
		tr.ResizeRenderTexture( renderTexture, width, height );
	}
	return renderTexture != NULL;
}

/*
==================
RB_DrawSSAOOcclusion

Mode 3 of glprogs/ssao.fs into the occlusion target: the raw AO of each view
pixel, or with R_SSAOHalfResolution of the even pixel of each 2x2 block. Each
texel samples one of sixteen interleaved patterns, which two passes of mode 5
(a horizontal then a vertical tent, through the filter target) average away,
so a low sample count reads as smooth occlusion instead of dither. The
resolve and the field (modes 4 and 1) then read the filtered occlusion target.
halfInfo receives the target and view sizes they read it with. The bound
target, viewport and scissor are restored. The same draws as Vulkan's
VK_Post_DrawSSAOOcclusion.
==================
*/
static bool RB_DrawSSAOOcclusion( idImage *depthImage, idImage *finalDepthImage, int viewportWidth, int viewportHeight,
		GLfloat halfInfo[4] ) {
	const bool half = R_SSAOHalfResolution();
	const int targetWidth = half ? ( viewportWidth + 1 ) / 2 : viewportWidth;
	const int targetHeight = half ? ( viewportHeight + 1 ) / 2 : viewportHeight;
	if ( !RB_EnsureSSAOTarget( rbSSAOOcclusionImage, rbSSAOOcclusionRenderTexture, "_ssaoOcclusion", targetWidth, targetHeight )
			|| !RB_EnsureSSAOTarget( rbSSAOFilterImage, rbSSAOFilterRenderTexture, "_ssaoOcclusionFilter", targetWidth, targetHeight ) ) {
		return false;
	}
	halfInfo[0] = static_cast<GLfloat>( targetWidth );
	halfInfo[1] = static_cast<GLfloat>( targetHeight );
	halfInfo[2] = static_cast<GLfloat>( viewportWidth );
	halfInfo[3] = static_cast<GLfloat>( viewportHeight );

	GLint viewport[4], scissor[4];
	glGetIntegerv( GL_VIEWPORT, viewport );
	glGetIntegerv( GL_SCISSOR_BOX, scissor );
	const GLboolean scissorTest = glIsEnabled( GL_SCISSOR_TEST );
	idRenderTexture *sceneTarget = backEnd.renderTexture;

	bool occlusionOk = true;
	backEnd.renderTexture = rbSSAOOcclusionRenderTexture;
	if ( !rbSSAOOcclusionRenderTexture->MakeCurrent() ) {
		occlusionOk = false;
	} else {
		glViewport( 0, 0, targetWidth, targetHeight );
		RB_DrawSSAOPass( 3.0f, NULL, depthImage, finalDepthImage, NULL, NULL,
			targetWidth, targetHeight, targetWidth, targetHeight, false, halfInfo, true );
		if ( R_SSAOFiltered() ) {
			// The brute-force reference (r_ssaoMethod 3) stays unfiltered.
			static const GLfloat horizontal[2] = { 1.0f, 0.0f };
			static const GLfloat vertical[2] = { 0.0f, 1.0f };
			backEnd.renderTexture = rbSSAOFilterRenderTexture;
			if ( !rbSSAOFilterRenderTexture->MakeCurrent() ) {
				occlusionOk = false;
			} else {
				RB_DrawSSAOPass( 5.0f, NULL, depthImage, finalDepthImage, NULL, rbSSAOOcclusionImage,
					targetWidth, targetHeight, targetWidth, targetHeight, false, halfInfo, true, horizontal );
				backEnd.renderTexture = rbSSAOOcclusionRenderTexture;
				if ( !rbSSAOOcclusionRenderTexture->MakeCurrent() ) {
					occlusionOk = false;
				} else {
					RB_DrawSSAOPass( 5.0f, NULL, depthImage, finalDepthImage, NULL, rbSSAOFilterImage,
						targetWidth, targetHeight, targetWidth, targetHeight, false, halfInfo, true, vertical );
				}
			}
		}
	}

	backEnd.renderTexture = sceneTarget;
	if ( sceneTarget != NULL ) {
		sceneTarget->MakeCurrent();
	} else {
		idRenderTexture::BindNull();
		R_SetDefaultDrawAndReadBuffers();
	}
	glViewport( viewport[0], viewport[1], viewport[2], viewport[3] );
	glScissor( scissor[0], scissor[1], scissor[2], scissor[3] );
	if ( scissorTest ) {
		glEnable( GL_SCISSOR_TEST );
	} else {
		glDisable( GL_SCISSOR_TEST );
	}
	return occlusionOk;
}

/*
==================
RB_PrepareSSAOIndirectField

Right after the depth prepass of a view whose world depth was split
(RB_CaptureSSAOWorldDepthImage), before any light draws: the occlusion field,
the size of the scene target and drawn at the view's own viewport, so a
fragment reads it at gl_FragCoord.
==================
*/
static void RB_PrepareSSAOIndirectField( void ) {
	rbSSAOFieldFrame = -1;
	rbSSAOFieldView = NULL;
	if ( rbSSAOIndirectView != backEnd.viewDef || rbSSAOWorldDepthFrame != backEnd.frameCount
			|| rbSSAOWorldDepthImage == NULL || rbSSAOClassicDepthImage == NULL || backEnd.renderTexture == NULL ) {
		return;
	}
	RB_InitSSAOStage();
	if ( !R_ValidateGLSLProgram( &rbSSAOStage ) ) {
		return;
	}
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth != rbSSAOWorldDepthWidth || viewportHeight != rbSSAOWorldDepthHeight
			|| idMath::Fabs( backEnd.viewDef->projectionMatrix[0] ) <= 0.00001f
			|| idMath::Fabs( backEnd.viewDef->projectionMatrix[5] ) <= 0.00001f ) {
		return;
	}
	RB_ResolveSSAOWorldDepth();

	idImage *finalDepthImage = RB_EnsureSSAODepthScratchImage( rbSSAOFinalDepthImage, "_ssaoFinalDepth", viewportWidth, viewportHeight );
	if ( finalDepthImage == NULL ) {
		return;
	}
	finalDepthImage->CopyDepthbuffer( backEnd.viewDef->viewport.x1, backEnd.viewDef->viewport.y1, viewportWidth, viewportHeight );

	idRenderTexture *sceneTarget = backEnd.renderTexture;
	const int targetWidth = sceneTarget->GetWidth();
	const int targetHeight = sceneTarget->GetHeight();
	if ( !RB_EnsureSSAOFieldTarget( targetWidth, targetHeight ) ) {
		return;
	}

	RB_LogComment( "---------- RB_PrepareSSAOIndirectField ----------\n" );

	// The field filters the same occlusion target the classic resolve does.
	GLfloat halfInfo[4];
	if ( !RB_DrawSSAOOcclusion( rbSSAOWorldDepthImage, finalDepthImage, viewportWidth, viewportHeight, halfInfo ) ) {
		return;
	}

	GLint viewport[4], scissor[4];
	GLfloat clearColor[4];
	glGetIntegerv( GL_VIEWPORT, viewport );
	glGetIntegerv( GL_SCISSOR_BOX, scissor );
	glGetFloatv( GL_COLOR_CLEAR_VALUE, clearColor );
	const GLboolean scissorTest = glIsEnabled( GL_SCISSOR_TEST );

	backEnd.renderTexture = rbSSAOFieldRenderTexture;
	const bool fieldBound = rbSSAOFieldRenderTexture->MakeCurrent();
	if ( fieldBound ) {
		glViewport( viewport[0], viewport[1], viewport[2], viewport[3] );
		// Outside the view nothing is occluded.
		glDisable( GL_SCISSOR_TEST );
		glClearColor( 1.0f, 1.0f, 0.0f, 1.0f );
		glClear( GL_COLOR_BUFFER_BIT );
		rbSSAOFieldWidth = targetWidth;
		rbSSAOFieldHeight = targetHeight;

		RB_DrawSSAOPass( 1.0f, NULL, rbSSAOWorldDepthImage, finalDepthImage, rbSSAOClassicDepthImage, rbSSAOOcclusionImage,
			viewportWidth, viewportHeight, rbSSAOWorldDepthImage->GetOpts().width, rbSSAOWorldDepthImage->GetOpts().height,
			false, halfInfo );
	}

	backEnd.renderTexture = sceneTarget;
	sceneTarget->MakeCurrent();
	glViewport( viewport[0], viewport[1], viewport[2], viewport[3] );
	glScissor( scissor[0], scissor[1], scissor[2], scissor[3] );
	if ( scissorTest ) {
		glEnable( GL_SCISSOR_TEST );
	} else {
		glDisable( GL_SCISSOR_TEST );
	}
	glClearColor( clearColor[0], clearColor[1], clearColor[2], clearColor[3] );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	backEnd.glState.forceGlState = true;

	if ( fieldBound ) {
		rbSSAOFieldFrame = backEnd.frameCount;
		rbSSAOFieldView = backEnd.viewDef;
	}
}

static void RB_STD_SSAO( void ) {
	if ( !RB_SSAORequestedForCurrentView() ) {
		return;
	}

	RB_InitSSAOStage();
	if ( !R_ValidateGLSLProgram( &rbSSAOStage ) ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	idImage *fallbackDepthImage = globalImages->currentDepthImage;
	if ( sceneImage == NULL || fallbackDepthImage == NULL ) {
		return;
	}

	const GLfloat projX = backEnd.viewDef->projectionMatrix[0];
	const GLfloat projY = backEnd.viewDef->projectionMatrix[5];
	if ( idMath::Fabs( projX ) <= 0.00001f || idMath::Fabs( projY ) <= 0.00001f ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_SSAO ----------\n" );

	// AO is a scalar factor. Blend it into every sample of the scene target
	// instead of resolving the whole scene into _currentRender only for the
	// shader to multiply that copy, as Vulkan's composition does (FPS-04).
	// Classic views draw the raw AO into the occlusion target and resolve it
	// with a depth-aware filter that averages its interleaved sample patterns
	// away; the debug view writes the resolved AO itself. A view with native
	// PBR's occlusion field (already filtered) multiplies its classic factor
	// into the scene samples the same way so MSAA subsample diversity stays
	// intact; only the validation reference keeps the scene copy.
	const bool field = RB_SSAOFieldValid();
	const bool debug = r_ssaoDebug.GetBool();
	const bool reference = r_glSSAOReferenceComposition.GetBool();
	const bool multiply = !reference && !debug;
	bool sceneCopied = false;
	if ( reference && !debug ) {
		sceneImage->CopyFramebuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
		sceneCopied = true;
	}

	// The finished depth is copied once (RB_FinishedDepthCopy). Without a
	// world snapshot the world depth is the finished depth.
	idImage *depthImage = NULL;
	idImage *liveDepthImage = NULL;
	if ( rbSSAOWorldDepthFrame == backEnd.frameCount
		&& rbSSAOWorldDepthWidth == viewportWidth
		&& rbSSAOWorldDepthHeight == viewportHeight
		&& rbSSAOWorldDepthImage != NULL ) {
		RB_ResolveSSAOWorldDepth();
		depthImage = rbSSAOWorldDepthImage;
	} else {
		if ( !backEnd.currentDepthCopied ) {
			RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
			liveDepthImage = fallbackDepthImage;
		}
		depthImage = fallbackDepthImage;
	}
	if ( depthImage == NULL ) {
		return;
	}
	if ( liveDepthImage == NULL ) {
		liveDepthImage = RB_FinishedDepthCopy( viewportWidth, viewportHeight );
	}

	idImage *finalDepthImage = field ? rbSSAOFinalDepthImage
		: liveDepthImage != NULL ? liveDepthImage
		: RB_EnsureSSAODepthScratchImage( rbSSAOFinalDepthImage, "_ssaoFinalDepth", viewportWidth, viewportHeight );
	if ( field ) {
		// The field was drawn before lighting; the apply pass reads only it.
	} else if ( liveDepthImage != NULL ) {
		// Already a copy of the finished depth.
	} else if ( finalDepthImage != NULL ) {
		finalDepthImage->CopyDepthbuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
		RB_NoteFinishedDepthCopy( finalDepthImage, viewportWidth, viewportHeight );
	} else {
		finalDepthImage = depthImage;
	}

	if ( depthImage->GetOpts().width <= 0 || depthImage->GetOpts().height <= 0 ) {
		return;
	}
	if ( field ) {
		// Mode 2 multiplies the field's classic factor directly into the scene
		// target, or reads the scene copy in reference mode (debug shows only
		// the field).
		const int textureWidth = ( multiply || debug ) ? depthImage->GetOpts().width : sceneImage->GetOpts().width;
		const int textureHeight = ( multiply || debug ) ? depthImage->GetOpts().height : sceneImage->GetOpts().height;
		RB_DrawSSAOPass( 2.0f, sceneImage, depthImage, finalDepthImage, NULL,
			rbSSAOFieldImage, viewportWidth, viewportHeight, textureWidth, textureHeight, multiply );
		return;
	}

	GLfloat halfInfo[4];
	if ( RB_DrawSSAOOcclusion( depthImage, finalDepthImage, viewportWidth, viewportHeight, halfInfo ) ) {
		RB_DrawSSAOPass( 4.0f, sceneImage, depthImage, finalDepthImage, NULL, rbSSAOOcclusionImage,
			viewportWidth, viewportHeight, depthImage->GetOpts().width, depthImage->GetOpts().height,
			multiply, halfInfo );
		static bool logged = false;
		if ( !logged ) {
			logged = true;
			static const char *const methods[SSAO_METHOD_COUNT] = { "SSAO", "HBAO", "GTAO", "reference" };
			common->Printf( "OpenGL: first SSAO pass drew (%s, %s resolution, %s)\n", methods[R_SSAOMethod()],
				halfInfo[0] < halfInfo[2] ? "half" : "full", R_SSAOFiltered() ? "filtered" : "unfiltered" );
		}
		return;
	}

	// No occlusion target: the unfiltered single pass.
	if ( !multiply && !sceneCopied ) {
		sceneImage->CopyFramebuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
	}
	const int textureWidth = multiply ? depthImage->GetOpts().width : sceneImage->GetOpts().width;
	const int textureHeight = multiply ? depthImage->GetOpts().height : sceneImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}
	RB_DrawSSAOPass( 0.0f, sceneImage, depthImage, finalDepthImage, NULL, NULL,
		viewportWidth, viewportHeight, textureWidth, textureHeight, multiply );
	static bool loggedUnfiltered = false;
	if ( !loggedUnfiltered ) {
		loggedUnfiltered = true;
		common->Printf( "OpenGL: first SSAO pass drew (unfiltered: no occlusion target)\n" );
	}
}

/*
=============================================================================================

WORLD CEL OUTLINE

Model entities get their outline from a geometry shell, but BSP geometry has no
shell to expand, so the world is inked in screen space instead: a depth and
normal discontinuity pass over a world-only depth snapshot. Working from a
snapshot rather than the final depth buffer is what keeps the ink off model
entities, which already carry their own outline.

That snapshot predates every model in the frame, though, so it cannot say which
of its edges the player can still see. The finished depth buffer is captured
alongside it and handed over as well, and the shader inks an edge only where the
world is the surface the frame settled on. Without it the pass paints world
edges straight over the first-person weapon.

The depth reconstruction below is deliberately identical to the SSAO pass so
the two agree on what "one world unit away" means.

=============================================================================================
*/

enum rbCelOutlineUniformIndex_t {
	RB_CEL_OUTLINE_UNIFORM_INV_TEX_SIZE = 0,
	RB_CEL_OUTLINE_UNIFORM_PROJECTION_INFO,
	RB_CEL_OUTLINE_UNIFORM_DEPTH_PROJECTION,
	RB_CEL_OUTLINE_UNIFORM_EDGE_PARAMS,
	RB_CEL_OUTLINE_UNIFORM_COLOR,
	RB_CEL_OUTLINE_UNIFORM_COUNT
};

static newShaderStage_t rbCelOutlineStage;
static bool rbCelOutlineStageInitialized = false;
static idImage *rbCelWorldDepthImage = NULL;
static idImage *rbCelSceneDepthImage = NULL;
static int rbCelWorldDepthFrame = -1;
static int rbCelWorldDepthWidth = 0;
static int rbCelWorldDepthHeight = 0;

/*
==================
RB_ReportCelWorldOutlineSkip

The world pass has several ways to decline, and every one of them looks the same
from the outside: no ink. Under r_celShadingWorldDebug each distinct reason is
named once, so a missing outline reports its own cause instead of needing a
debugger. Reasons are string literals, so identity comparison is enough to keep
a steady state from repeating every frame.
==================
*/
static void RB_ReportCelWorldOutlineSkip( const char *reason ) {
	static const char *lastReason = NULL;

	if ( !r_celShadingWorldDebug.GetBool() ) {
		// Forget the last reason while the diagnostic is off. Otherwise a player
		// who turns it on to ask why there is no outline is answered with
		// silence, because that same reason was already printed the last time
		// they had it on.
		lastReason = NULL;
		return;
	}
	if ( reason == lastReason ) {
		return;
	}

	lastReason = reason;
	if ( reason != NULL ) {
		common->Printf( "cel world outline skipped: %s\n", reason );
	}
}

static bool RB_CelWorldOutlineRequestedForCurrentView( void ) {
	if ( r_skipPostProcess.GetBool() ) {
		RB_ReportCelWorldOutlineSkip( "r_skipPostProcess is set" );
		return false;
	}
	if ( !R_CelWorldOutlineEnabled() ) {
		RB_ReportCelWorldOutlineSkip( "r_celShadingWorld is off, or r_celShadingWorldAlpha / the alpha in r_celOutlineColor is zero" );
		return false;
	}
	if ( !glConfig.GLSLProgramAvailable ) {
		RB_ReportCelWorldOutlineSkip( "no GLSL support; the screen-space pass has no fallback" );
		return false;
	}
	if ( !RB_IsMainScenePostProcessView() ) {
		RB_ReportCelWorldOutlineSkip( "not the main scene view (subview, portal sky, or 2D pass)" );
		return false;
	}

	RB_ReportCelWorldOutlineSkip( NULL );
	return true;
}

static void RB_InitCelOutlineStage( void ) {
	if ( rbCelOutlineStageInitialized ) {
		return;
	}

	memset( &rbCelOutlineStage, 0, sizeof( rbCelOutlineStage ) );
	rbCelOutlineStage.glslProgram = true;
	idStr::Copynz( rbCelOutlineStage.glslProgramName, "celoutline.fs", sizeof( rbCelOutlineStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_CEL_OUTLINE_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "projectionInfo", 4 },
		{ "depthProjection", 2 },
		{ "celEdgeParams", 4 },
		{ "celOutlineColor", 4 }
	};

	rbCelOutlineStage.numShaderParms = RB_CEL_OUTLINE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_CEL_OUTLINE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbCelOutlineStage.shaderParmNames[i], uniforms[i].name, sizeof( rbCelOutlineStage.shaderParmNames[i] ) );
		rbCelOutlineStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbCelOutlineStage.numShaderTextures = 3;
	idStr::Copynz( rbCelOutlineStage.shaderTextureNames[0], "Scene", sizeof( rbCelOutlineStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbCelOutlineStage.shaderTextureNames[1], "WorldDepthBuffer", sizeof( rbCelOutlineStage.shaderTextureNames[1] ) );
	idStr::Copynz( rbCelOutlineStage.shaderTextureNames[2], "SceneDepthBuffer", sizeof( rbCelOutlineStage.shaderTextureNames[2] ) );

	rbCelOutlineStageInitialized = true;
}

static void RB_STD_CelWorldOutline( void ) {
	if ( !RB_CelWorldOutlineRequestedForCurrentView() ) {
		return;
	}
	if ( rbCelWorldDepthFrame != backEnd.frameCount || rbCelWorldDepthImage == NULL ) {
		// No world was drawn this view, so there is nothing to ink.
		return;
	}

	RB_InitCelOutlineStage();
	if ( !R_ValidateGLSLProgram( &rbCelOutlineStage ) ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0
		|| rbCelWorldDepthWidth != viewportWidth || rbCelWorldDepthHeight != viewportHeight ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL ) {
		return;
	}

	const GLfloat projX = backEnd.viewDef->projectionMatrix[0];
	const GLfloat projY = backEnd.viewDef->projectionMatrix[5];
	if ( idMath::Fabs( projX ) <= 0.00001f || idMath::Fabs( projY ) <= 0.00001f ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_CelWorldOutline ----------\n" );

	sceneImage->CopyFramebuffer(
		backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );

	// The depth buffer still holds the finished opaque scene at this point: the
	// passes since the prepass have all been full-screen and depth-preserving.
	// That is what tells the shader which world edges are still visible.
	idImage *sceneDepthImage = RB_FinishedDepthCopy( viewportWidth, viewportHeight );
	if ( sceneDepthImage != NULL ) {
		// SSAO or the far-depth preservation copy already holds it.
	} else if ( ( sceneDepthImage = RB_EnsureSSAODepthScratchImage( rbCelSceneDepthImage, "_celSceneDepth", viewportWidth, viewportHeight ) ) != NULL ) {
		sceneDepthImage->CopyDepthbuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
	} else {
		// Handing the world snapshot over for both scores every pixel as world
		// visible, which degrades to the unmasked look rather than to no ink.
		sceneDepthImage = rbCelWorldDepthImage;
	}

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	const int depthTextureWidth = rbCelWorldDepthImage->GetOpts().width;
	const int depthTextureHeight = rbCelWorldDepthImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 || depthTextureWidth <= 0 || depthTextureHeight <= 0 ) {
		return;
	}

	backEnd.currentScissor = backEnd.viewDef->scissor;

	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );

	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_SelectTexture( 1 );
	rbCelWorldDepthImage->Bind();
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
	GL_SelectTexture( 2 );
	sceneDepthImage->Bind();
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( (GLhandleARB)rbCelOutlineStage.glslProgramObject );

	if ( rbCelOutlineStage.shaderTextureLocations[0] >= 0 ) {
		glUniform1iARB( rbCelOutlineStage.shaderTextureLocations[0], 0 );
	}
	if ( rbCelOutlineStage.shaderTextureLocations[1] >= 0 ) {
		glUniform1iARB( rbCelOutlineStage.shaderTextureLocations[1], 1 );
	}
	if ( rbCelOutlineStage.shaderTextureLocations[2] >= 0 ) {
		glUniform1iARB( rbCelOutlineStage.shaderTextureLocations[2], 2 );
	}

	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( depthTextureWidth ),
		1.0f / static_cast<GLfloat>( depthTextureHeight )
	};
	const GLfloat projectionInfo[4] = {
		1.0f / projX,
		1.0f / projY,
		backEnd.viewDef->projectionMatrix[8],
		backEnd.viewDef->projectionMatrix[9]
	};
	const GLfloat depthProjection[2] = {
		backEnd.viewDef->projectionMatrix[10],
		backEnd.viewDef->projectionMatrix[14]
	};
	const GLfloat edgeParams[4] = {
		R_CelWorldOutlineWidth(),
		R_CelWorldOutlineDepthThreshold(),
		R_CelWorldOutlineNormalThreshold(),
		r_celShadingWorldDebug.GetBool() ? 1.0f : 0.0f
	};

	idVec4 outlineColor;
	R_CelWorldOutlineColor( outlineColor );

	if ( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_PROJECTION_INFO] >= 0 ) {
		glUniform4fvARB( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_PROJECTION_INFO], 1, projectionInfo );
	}
	if ( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_DEPTH_PROJECTION] >= 0 ) {
		glUniform2fvARB( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_DEPTH_PROJECTION], 1, depthProjection );
	}
	if ( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_EDGE_PARAMS] >= 0 ) {
		glUniform4fvARB( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_EDGE_PARAMS], 1, edgeParams );
	}
	if ( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_COLOR] >= 0 ) {
		glUniform4fvARB( rbCelOutlineStage.shaderParmLocations[RB_CEL_OUTLINE_UNIFORM_COLOR], 1, outlineColor.ToFloatPtr() );
	}

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );

	glUseProgramObjectARB( 0 );
	GL_SelectTexture( 2 );
	globalImages->BindNull();
	GL_SelectTexture( 1 );
	globalImages->BindNull();
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();

	backEnd.currentRenderCopied = false;
}

enum rbMotionBlurUniformIndex_t {
	RB_MOTION_BLUR_UNIFORM_INV_TEX_SIZE = 0,
	RB_MOTION_BLUR_UNIFORM_VIEWPORT_SIZE,
	RB_MOTION_BLUR_UNIFORM_CURRENT_RECONSTRUCT_INFO,
	RB_MOTION_BLUR_UNIFORM_PREVIOUS_PROJECT_INFO,
	RB_MOTION_BLUR_UNIFORM_DEPTH_PROJECTION,
	RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_ORIGIN,
	RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS0,
	RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS1,
	RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS2,
	RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_ORIGIN,
	RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS0,
	RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS1,
	RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS2,
	RB_MOTION_BLUR_UNIFORM_PARAMS,
	RB_MOTION_BLUR_UNIFORM_OBJECT_PARAMS,
	RB_MOTION_BLUR_UNIFORM_COUNT
};

struct rbMotionBlurViewState_t {
	const idRenderWorldLocal *renderWorld;
	idStr mapName;
	int videoRestartCount;
	int viewportWidth;
	int viewportHeight;
	int renderTime;
	float fovX;
	float fovY;
	idVec3 viewOrigin;
	idVec3 viewAxis[3];
	float reconstructInfo[4];
	float projectInfo[4];
	float depthProjection[2];
	float projectionMatrix[16];
	float worldModelViewMatrix[16];
	// projectInfo[2]/[3] without temporal AA jitter (MotionBlurCore.h)
	float neutralProjectOffset[2];
	bool forceUpdate;
};

enum rbMotionVectorUniformIndex_t {
	RB_MOTION_VECTOR_UNIFORM_PREVIOUS_MODEL_VIEW_PROJECTION = 0,
	RB_MOTION_VECTOR_UNIFORM_VIEWPORT_SIZE,
	RB_MOTION_VECTOR_UNIFORM_MODE,
	RB_MOTION_VECTOR_UNIFORM_COUNT
};

struct rbMotionBlurEntityHistory_t {
	int entityIndex;
	float modelMatrix[16];
};

static newShaderStage_t rbMotionBlurStage;
static bool rbMotionBlurStageInitialized = false;
static newShaderStage_t rbMotionVectorStage;
static bool rbMotionVectorStageInitialized = false;
static rbMotionBlurViewState_t rbMotionBlurHistory;
static bool rbMotionBlurHistoryValid = false;
static idList<rbMotionBlurEntityHistory_t> rbMotionBlurEntityHistory;
static idList<rbMotionBlurEntityHistory_t> rbMotionBlurNextEntityHistory;
// TAA owns a transform timeline independent of motion blur. Motion blur may be
// disabled or may reset its camera history while temporal reconstruction still
// needs rigid-object vectors on the following frame.
static idList<rbMotionBlurEntityHistory_t> rbTemporalEntityHistory;
static idList<rbMotionBlurEntityHistory_t> rbTemporalNextEntityHistory;
static unsigned int rbTemporalEntityHistoryGeneration = 0;
static unsigned long long rbTemporalEntityHistoryViewIdentity = 0;
static int rbTemporalEntityHistoryFrame = -1;
static idImage *rbMotionVectorImage = NULL;
static idRenderTexture *rbMotionVectorRenderTexture = NULL;
static bool rbMotionVectorImageValid = false;

/*
====================
Temporal history slots (VR-05)

A VR frame resolves temporal AA once per eye. Each eye keeps its own history
in its slot (viewDef_t::temporalHistorySlot): the backend-owned history images
and their continuity, the rigid-object transform timeline the velocity pass
reprojects from, and the write guards of the last resolve. The globals hold
the active slot; the other slot waits here and trades places with them when
a resolve for it arrives. Flat rendering only ever uses slot 0.
====================
*/
typedef struct rbTemporalSlotState_s {
	idImage *			backendImages[2];
	idRenderTexture *	backendTargets[2];
	int					backendWidth;
	int					backendHeight;
	int					backendReadIndex;
	int					backendFrame;
	int					backendContextGeneration;
	unsigned int		backendGeneration;
	unsigned long long	backendViewIdentity;
	bool				backendValid;
	idList<rbMotionBlurEntityHistory_t> entityHistory;
	unsigned int		entityGeneration;
	unsigned long long	entityViewIdentity;
	int					entityFrame;
	int					writeFrame;
	idRenderTexture *	writeTarget;
	bool				needsReprime;
	unsigned int		rejectedGeneration;
} rbTemporalSlotState_t;

static rbTemporalSlotState_t rbTemporalStoredSlot = { { NULL, NULL }, { NULL, NULL }, 0, 0, 0, -1, -1, 0, 0, false,
	idList<rbMotionBlurEntityHistory_t>(), 0, 0, -1, -1, NULL, false, 0 };
static int rbTemporalActiveSlot = 0;

static void RB_InvalidateStoredTemporalHistory( void ) {
	rbTemporalStoredSlot.backendValid = false;
	rbTemporalStoredSlot.backendFrame = -1;
}

template<typename T> static void RB_SwapTemporalValue( T &a, T &b ) {
	const T saved = a;
	a = b;
	b = saved;
}

static void RB_SelectTemporalHistorySlot( int slot ) {
	slot = slot == 1 ? 1 : 0;
	if ( slot == rbTemporalActiveSlot ) {
		return;
	}
	rbTemporalSlotState_t &other = rbTemporalStoredSlot;
	for ( int i = 0; i < 2; i++ ) {
		RB_SwapTemporalValue( rbBackendTemporalHistoryImages[i], other.backendImages[i] );
		RB_SwapTemporalValue( rbBackendTemporalHistoryTargets[i], other.backendTargets[i] );
	}
	RB_SwapTemporalValue( rbBackendTemporalHistoryWidth, other.backendWidth );
	RB_SwapTemporalValue( rbBackendTemporalHistoryHeight, other.backendHeight );
	RB_SwapTemporalValue( rbBackendTemporalHistoryReadIndex, other.backendReadIndex );
	RB_SwapTemporalValue( rbBackendTemporalHistoryFrame, other.backendFrame );
	RB_SwapTemporalValue( rbBackendTemporalHistoryContextGeneration, other.backendContextGeneration );
	RB_SwapTemporalValue( rbBackendTemporalHistoryGeneration, other.backendGeneration );
	RB_SwapTemporalValue( rbBackendTemporalHistoryViewIdentity, other.backendViewIdentity );
	RB_SwapTemporalValue( rbBackendTemporalHistoryValid, other.backendValid );
	rbTemporalEntityHistory.Swap( other.entityHistory );
	RB_SwapTemporalValue( rbTemporalEntityHistoryGeneration, other.entityGeneration );
	RB_SwapTemporalValue( rbTemporalEntityHistoryViewIdentity, other.entityViewIdentity );
	RB_SwapTemporalValue( rbTemporalEntityHistoryFrame, other.entityFrame );
	RB_SwapTemporalValue( rbTemporalResolveHistoryWriteFrame, other.writeFrame );
	RB_SwapTemporalValue( rbTemporalResolveHistoryWriteTarget, other.writeTarget );
	RB_SwapTemporalValue( rbTemporalResolveNeedsReprime, other.needsReprime );
	RB_SwapTemporalValue( rbTemporalResolveRejectedGeneration, other.rejectedGeneration );
	rbTemporalActiveSlot = slot;
}

static motionBlurShutterState_t rbMotionBlurShutter = { false, 0.0f };

static void RB_ResetMotionBlurHistory( void ) {
	rbMotionBlurHistoryValid = false;
	rbMotionVectorImageValid = false;
	rbMotionBlurEntityHistory.Clear();
	rbMotionBlurNextEntityHistory.Clear();
	MotionBlurCore_ResetShutter( rbMotionBlurShutter );
}

static void RB_MotionBlurRecordDisabled( const char *reason ) {
	motionBlurStats_t &stats = R_TemporalPresentation_MotionBlurStats();
	stats.disabledViews++;
	stats.lastDisabledReason = reason;
}

static void RB_InitMotionBlurStage( void ) {
	if ( rbMotionBlurStageInitialized ) {
		return;
	}

	memset( &rbMotionBlurStage, 0, sizeof( rbMotionBlurStage ) );
	rbMotionBlurStage.glslProgram = true;
	idStr::Copynz( rbMotionBlurStage.glslProgramName, "motionblur.fs", sizeof( rbMotionBlurStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_MOTION_BLUR_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "viewportSize", 2 },
		{ "currentReconstructInfo", 4 },
		{ "previousProjectInfo", 4 },
		{ "depthProjection", 2 },
		{ "currentViewOrigin", 4 },
		{ "currentViewAxis0", 4 },
		{ "currentViewAxis1", 4 },
		{ "currentViewAxis2", 4 },
		{ "previousViewOrigin", 4 },
		{ "previousViewAxis0", 4 },
		{ "previousViewAxis1", 4 },
		{ "previousViewAxis2", 4 },
		{ "motionBlurParams", 4 },
		{ "motionBlurObjectParams", 4 }
	};

	rbMotionBlurStage.numShaderParms = RB_MOTION_BLUR_UNIFORM_COUNT;
	for ( int i = 0; i < RB_MOTION_BLUR_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbMotionBlurStage.shaderParmNames[i], uniforms[i].name, sizeof( rbMotionBlurStage.shaderParmNames[i] ) );
		rbMotionBlurStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbMotionBlurStage.numShaderTextures = 3;
	idStr::Copynz( rbMotionBlurStage.shaderTextureNames[0], "Scene", sizeof( rbMotionBlurStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbMotionBlurStage.shaderTextureNames[1], "DepthBuffer", sizeof( rbMotionBlurStage.shaderTextureNames[1] ) );
	idStr::Copynz( rbMotionBlurStage.shaderTextureNames[2], "VelocityBuffer", sizeof( rbMotionBlurStage.shaderTextureNames[2] ) );

	rbMotionBlurStageInitialized = true;
}

static void RB_InitMotionVectorStage( void ) {
	if ( rbMotionVectorStageInitialized ) {
		return;
	}

	memset( &rbMotionVectorStage, 0, sizeof( rbMotionVectorStage ) );
	rbMotionVectorStage.glslProgram = true;
	idStr::Copynz( rbMotionVectorStage.glslProgramName, "motionvectors.fs", sizeof( rbMotionVectorStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_MOTION_VECTOR_UNIFORM_COUNT] = {
		{ "previousModelViewProjection", 16 },
		{ "viewportSize", 2 },
		{ "motionMode", 4 }
	};

	rbMotionVectorStage.numShaderParms = RB_MOTION_VECTOR_UNIFORM_COUNT;
	for ( int i = 0; i < RB_MOTION_VECTOR_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbMotionVectorStage.shaderParmNames[i], uniforms[i].name, sizeof( rbMotionVectorStage.shaderParmNames[i] ) );
		rbMotionVectorStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbMotionVectorStage.numShaderTextures = 1;
	idStr::Copynz( rbMotionVectorStage.shaderTextureNames[0], "DepthBuffer", sizeof( rbMotionVectorStage.shaderTextureNames[0] ) );

	rbMotionVectorStageInitialized = true;
}

static bool RB_BuildMotionBlurViewState( rbMotionBlurViewState_t &state, int viewportWidth, int viewportHeight ) {
	const float projX = backEnd.viewDef->projectionMatrix[0];
	const float projY = backEnd.viewDef->projectionMatrix[5];
	if ( idMath::Fabs( projX ) <= 0.00001f || idMath::Fabs( projY ) <= 0.00001f ) {
		return false;
	}

	state.renderWorld = backEnd.viewDef->renderWorld;
	state.mapName.Clear();
	if ( state.renderWorld != NULL ) {
		state.mapName = state.renderWorld->mapName;
	}
	state.videoRestartCount = tr.videoRestartCount;
	state.viewportWidth = viewportWidth;
	state.viewportHeight = viewportHeight;
	state.renderTime = backEnd.viewDef->renderView.time;
	state.fovX = backEnd.viewDef->renderView.fov_x;
	state.fovY = backEnd.viewDef->renderView.fov_y;
	state.viewOrigin = backEnd.viewDef->renderView.vieworg;
	state.viewAxis[0] = backEnd.viewDef->renderView.viewaxis[0];
	state.viewAxis[1] = backEnd.viewDef->renderView.viewaxis[1];
	state.viewAxis[2] = backEnd.viewDef->renderView.viewaxis[2];
	state.reconstructInfo[0] = 1.0f / projX;
	state.reconstructInfo[1] = 1.0f / projY;
	state.reconstructInfo[2] = backEnd.viewDef->projectionMatrix[8];
	state.reconstructInfo[3] = backEnd.viewDef->projectionMatrix[9];
	state.projectInfo[0] = projX;
	state.projectInfo[1] = projY;
	state.projectInfo[2] = backEnd.viewDef->projectionMatrix[8];
	state.projectInfo[3] = backEnd.viewDef->projectionMatrix[9];
	state.depthProjection[0] = backEnd.viewDef->projectionMatrix[10];
	state.depthProjection[1] = backEnd.viewDef->projectionMatrix[14];
	memcpy( state.projectionMatrix, backEnd.viewDef->projectionMatrix, sizeof( state.projectionMatrix ) );
	memcpy( state.worldModelViewMatrix, backEnd.viewDef->worldSpace.modelViewMatrix, sizeof( state.worldModelViewMatrix ) );
	if ( backEnd.viewDef->temporalNeutralProjectionValid ) {
		state.neutralProjectOffset[0] = backEnd.viewDef->temporalNeutralProjectionOffset.x;
		state.neutralProjectOffset[1] = backEnd.viewDef->temporalNeutralProjectionOffset.y;
	} else {
		state.neutralProjectOffset[0] = state.projectInfo[2];
		state.neutralProjectOffset[1] = state.projectInfo[3];
	}
	// Screenshots set forceUpdate to refresh dynamic models; only an authored
	// camera cut (Camera.cpp) is a discontinuity.
	state.forceUpdate = backEnd.viewDef->renderView.forceUpdate && !backEnd.viewDef->temporalCaptureFrame;
	return true;
}

static void RB_MotionBlurCameraSample( const rbMotionBlurViewState_t &state, motionBlurCameraSample_t &sample ) {
	sample.timeMsec = state.renderTime;
	for ( int i = 0; i < 3; i++ ) {
		sample.origin[i] = state.viewOrigin[i];
		for ( int j = 0; j < 3; j++ ) {
			sample.axis[i][j] = state.viewAxis[i][j];
		}
	}
	sample.fov[0] = state.fovX;
	sample.fov[1] = state.fovY;
	sample.projectionNeutral[0] = state.projectInfo[0];
	sample.projectionNeutral[1] = state.projectInfo[1];
	sample.projectionNeutral[2] = state.neutralProjectOffset[0];
	sample.projectionNeutral[3] = state.neutralProjectOffset[1];
	sample.depthProjection[0] = state.depthProjection[0];
	sample.depthProjection[1] = state.depthProjection[1];
}

// The previous camera as the blur shaders consume it: its jitter-free offsets
// plus this frame's applied jitter (MotionBlurCore_AlignPreviousOffsets).
static bool RB_MotionBlurAlignPreviousState( const rbMotionBlurViewState_t &current,
		const rbMotionBlurViewState_t &previous, rbMotionBlurViewState_t &aligned ) {
	aligned = previous;
	const float currentApplied[2] = { current.projectInfo[2], current.projectInfo[3] };
	float offsets[2];
	MotionBlurCore_AlignPreviousOffsets( currentApplied, current.neutralProjectOffset,
		previous.neutralProjectOffset, offsets );
	aligned.projectInfo[2] = aligned.projectionMatrix[8] = offsets[0];
	aligned.projectInfo[3] = aligned.projectionMatrix[9] = offsets[1];
	return currentApplied[0] != current.neutralProjectOffset[0]
		|| currentApplied[1] != current.neutralProjectOffset[1];
}

static bool RB_MotionBlurObjectVectorsRequested( void ) {
	return r_motionBlur.GetBool()
		&& r_motionBlurObjectVectors.GetBool()
		&& glConfig.GLSLProgramAvailable;
}

static motionBlurHistoryResult_t RB_MotionBlurValidateHistory( const rbMotionBlurViewState_t &current,
		const rbMotionBlurViewState_t &previous, bool allowStillCameraObjectVectors ) {
	motionBlurHistoryContext_t context;
	context.historyValid = rbMotionBlurHistoryValid;
	context.videoRestarted = current.videoRestartCount != previous.videoRestartCount;
	context.worldChanged = current.renderWorld != previous.renderWorld
		|| current.mapName.Icmp( previous.mapName ) != 0;
	context.viewportChanged = MotionBlurCore_ViewportChanged( current.viewportWidth, current.viewportHeight,
		previous.viewportWidth, previous.viewportHeight );
	context.explicitCut = current.forceUpdate;
	context.allowStillCamera = allowStillCameraObjectVectors;
	motionBlurCameraSample_t currentSample;
	motionBlurCameraSample_t previousSample;
	RB_MotionBlurCameraSample( current, currentSample );
	RB_MotionBlurCameraSample( previous, previousSample );
	return MotionBlurCore_ValidateHistory( context, currentSample, previousSample );
}

static bool RB_MotionBlurCameraMovedEnough( const rbMotionBlurViewState_t &current, const rbMotionBlurViewState_t &previous ) {
	motionBlurCameraSample_t currentSample;
	motionBlurCameraSample_t previousSample;
	RB_MotionBlurCameraSample( current, currentSample );
	RB_MotionBlurCameraSample( previous, previousSample );
	return MotionBlurCore_CameraMovedEnough( currentSample, previousSample );
}

static void RB_UploadMotionBlurVec4( rbMotionBlurUniformIndex_t index, const idVec3 &value ) {
	if ( rbMotionBlurStage.shaderParmLocations[index] < 0 ) {
		return;
	}
	const GLfloat vector[4] = { value.x, value.y, value.z, 0.0f };
	glUniform4fvARB( rbMotionBlurStage.shaderParmLocations[index], 1, vector );
}

static bool RB_EnsurePackedClassicDrawCaches( const drawSurf_t *surf, bool needsLighting, bool createIndexCache );
static void RB_BindPostProcessRenderTexture( idRenderTexture *renderTexture, int width, int height );
static void RB_RestorePostProcessTarget( idRenderTexture *renderTexture, int viewportWidth, int viewportHeight );

// Which surfaces the velocity pass owns. Temporal AA owns every moving surface
// per pixel (exact vectors or reactive coverage). Motion blur owns exact
// vectors only - rigid entities, posed (skinned) surfaces and the view weapon -
// and leaves every other pixel to camera reprojection, except that a view
// weapon without an exact vector is written as "no motion": it moves with the
// camera, so camera reprojection would smear it whenever the view turns.
enum rbMotionVectorMode_t {
	RB_MOTION_VECTORS_BLUR = 0,
	RB_MOTION_VECTORS_TEMPORAL
};

// The temporal history is sorted by entity index (RB_UpdateTemporalEntityHistory).
static bool RB_FindTemporalEntityHistory( const idList<rbMotionBlurEntityHistory_t> &history,
		int entityIndex, float previousModelMatrix[16] ) {
	int low = 0;
	int high = history.Num() - 1;
	while ( low <= high ) {
		const int middle = ( low + high ) >> 1;
		const int key = history[middle].entityIndex;
		if ( key == entityIndex ) {
			memcpy( previousModelMatrix, history[middle].modelMatrix, sizeof( history[middle].modelMatrix ) );
			return true;
		}
		if ( key < entityIndex ) {
			low = middle + 1;
		} else {
			high = middle - 1;
		}
	}
	return false;
}

static int RB_CompareMovingEntityHistory( const void *a, const void *b ) {
	return static_cast<const rbMotionBlurEntityHistory_t *>( a )->entityIndex
		- static_cast<const rbMotionBlurEntityHistory_t *>( b )->entityIndex;
}

// Every moving entity the next frame may draw exactly (rigid or posed, the
// view weapon included), one entry per entity, sorted for the lookups above.
static void RB_CollectMovingEntityHistory( drawSurf_t **drawSurfs, int numDrawSurfs,
		idList<rbMotionBlurEntityHistory_t> &history ) {
	// openQ4: empty the list but keep its storage. Clear() freed it, so each
	// frame regrew the list 16 entries at a time from nothing, and the Clear()
	// after each Swap below then freed the previous frame's buffer as well.
	history.SetNum( 0, false );
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( surf == NULL || surf->space == NULL || surf->space->entityDef == NULL
				|| surf->space->entityDef->index < 0
				|| ( surf->space->entityDef->parms.hModel != NULL
					&& surf->space->entityDef->parms.hModel->IsStaticWorldModel() ) ) {
			continue;
		}
		rbMotionBlurEntityHistory_t &entry = history.Alloc();
		entry.entityIndex = surf->space->entityDef->index;
		memcpy( entry.modelMatrix, surf->space->modelMatrix, sizeof( entry.modelMatrix ) );
	}
	if ( history.Num() > 1 ) {
		qsort( history.Ptr(), history.Num(), sizeof( rbMotionBlurEntityHistory_t ),
			RB_CompareMovingEntityHistory );
		int unique = 1;
		for ( int i = 1; i < history.Num(); i++ ) {
			if ( history[i].entityIndex != history[unique - 1].entityIndex ) {
				history[unique++] = history[i];
			}
		}
		history.SetNum( unique, false );
	}
}

static void RB_UpdateMotionBlurEntityHistory( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	RB_CollectMovingEntityHistory( drawSurfs, numDrawSurfs, rbMotionBlurNextEntityHistory );
	rbMotionBlurEntityHistory.Swap( rbMotionBlurNextEntityHistory );
	rbMotionBlurNextEntityHistory.SetNum( 0, false );
}

static bool RB_EnsureMotionVectorRenderTexture( int viewportWidth, int viewportHeight ) {
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return false;
	}

	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = viewportWidth;
	opts.height = viewportHeight;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;

	rbMotionVectorImage = globalImages->ScratchImage( "_motionVector", &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( rbMotionVectorImage == NULL ) {
		return false;
	}

	if ( rbMotionVectorRenderTexture == NULL ) {
		rbMotionVectorRenderTexture = tr.CreateRenderTexture( rbMotionVectorImage, NULL );
	} else if ( rbMotionVectorRenderTexture->GetWidth() != viewportWidth || rbMotionVectorRenderTexture->GetHeight() != viewportHeight ) {
		tr.ResizeRenderTexture( rbMotionVectorRenderTexture, viewportWidth, viewportHeight );
	}

	return rbMotionVectorRenderTexture != NULL;
}

static const rbMotionBlurViewState_t *rbMotionVectorPreviousState = NULL;
static const idList<rbMotionBlurEntityHistory_t> *rbMotionVectorEntityHistory = NULL;
static bool rbMotionVectorDrewSurface = false;
static bool rbMotionVectorMissedSurface = false;
// Temporal AA asks the pass to own every moving surface per pixel: exact
// vectors for rigid and posed surfaces (the view weapon included), reactive
// coverage for everything else. Motion blur uses the same exact vectors and
// leaves the rest to camera reprojection (rbMotionVectorMode_t).
static bool rbMotionVectorPerPixelOwnership = false;
static int rbMotionVectorWeaponState = -1;
static temporalOwnershipStats_t rbMotionVectorOwnership;

static void RB_SetMotionVectorMode( float mode, float reactive ) {
	const int location = rbMotionVectorStage.shaderParmLocations[RB_MOTION_VECTOR_UNIFORM_MODE];
	if ( location >= 0 ) {
		const GLfloat value[4] = { mode, reactive, 0.0f, 0.0f };
		glUniform4fvARB( location, 1, value );
	}
}

// The view weapon is drawn with its own projection (optional cl_gunfov, depth
// squashed by 0.25) into depth range 0..0.5. Its vectors must use the same
// projection on both frames, or every weapon pixel would carry a bogus offset.
static void RB_MotionVectorWeaponProjection( bool weaponDepthHack ) {
	const int state = weaponDepthHack ? 1 : 0;
	if ( state == rbMotionVectorWeaponState ) {
		return;
	}
	rbMotionVectorWeaponState = state;
	float matrix[16];
	R_GetDepthHackProjectionMatrix( backEnd.viewDef, weaponDepthHack, 0.0f, matrix );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( matrix );
	glMatrixMode( GL_MODELVIEW );
	glDepthRange( 0.0f, weaponDepthHack ? 0.5f : 1.0f );
}

static void RB_MotionVectorPreviousProjection( const float previousProjection[16],
		bool weaponDepthHack, float out[16] ) {
	memcpy( out, previousProjection, sizeof( float ) * 16 );
	if ( !weaponDepthHack ) {
		return;
	}
	float current[16];
	R_GetDepthHackProjectionMatrix( backEnd.viewDef, true, 0.0f, current );
	if ( current[0] != backEnd.viewDef->projectionMatrix[0]
			|| current[5] != backEnd.viewDef->projectionMatrix[5] ) {
		// cl_gunfov replaced the field of view; it does not change between frames
		out[0] = current[0];
		out[5] = current[5];
	}
	out[14] *= 0.25f;
}

static void RB_T_RenderMotionVectorSurface( const drawSurf_t *surf ) {
	if ( rbMotionVectorPreviousState == NULL ) {
		return;
	}
	temporalSurfaceMotion_t motion = R_ScenePackets_TemporalSurfaceMotion( surf );
	if ( motion == TEMPORAL_SURFACE_MOTION_NONE ) {
		return;
	}
	const bool weaponDepthHack = surf->space->weaponDepthHack;
	motionBlurStats_t *blurStats = rbMotionVectorPerPixelOwnership
		? NULL : &R_TemporalPresentation_MotionBlurStats();

	float previousModelMatrix[16];
	// a surface that should move exactly but cannot owns no history at all
	bool noHistory = false;
	// motion blur: a view weapon without an exact vector does not move on screen
	bool weaponStill = false;
	if ( motion != TEMPORAL_SURFACE_MOTION_REACTIVE
			&& ( rbMotionVectorEntityHistory == NULL
				|| !RB_FindTemporalEntityHistory( *rbMotionVectorEntityHistory,
					surf->space->entityDef->index, previousModelMatrix ) ) ) {
		// newly visible: no previous transform, so it owns no history yet
		motion = TEMPORAL_SURFACE_MOTION_REACTIVE;
		noHistory = true;
	}
	if ( blurStats != NULL && motion == TEMPORAL_SURFACE_MOTION_REACTIVE ) {
		if ( !weaponDepthHack ) {
			// camera reprojection covers this surface's pixels
			blurStats->cameraFallback++;
			return;
		}
		weaponStill = true;
		motion = TEMPORAL_SURFACE_MOTION_RIGID;
	}

	const srfTriangles_t *tri = surf->geo;
	if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true ) || tri->ambientCache == NULL ) {
		rbMotionVectorMissedSurface = true;
		if ( blurStats != NULL ) {
			blurStats->cameraFallback++;
		} else {
			rbMotionVectorOwnership.missed++;
		}
		return;
	}

	RB_MotionVectorWeaponProjection( weaponDepthHack );
	if ( blurStats != NULL ) {
		if ( weaponStill ) {
			blurStats->weaponStill++;
		} else if ( motion == TEMPORAL_SURFACE_MOTION_PREVIOUS_POSITIONS ) {
			blurStats->posed++;
		} else {
			blurStats->rigid++;
		}
		if ( weaponDepthHack && !weaponStill ) {
			blurStats->weapon++;
		}
	} else if ( motion == TEMPORAL_SURFACE_MOTION_REACTIVE ) {
		rbMotionVectorOwnership.reactive++;
	} else {
		if ( motion == TEMPORAL_SURFACE_MOTION_PREVIOUS_POSITIONS ) {
			rbMotionVectorOwnership.posed++;
		} else {
			rbMotionVectorOwnership.rigid++;
		}
		if ( weaponDepthHack ) {
			rbMotionVectorOwnership.weapon++;
		}
	}
	const bool previousPositions = motion == TEMPORAL_SURFACE_MOTION_PREVIOUS_POSITIONS;
	if ( motion == TEMPORAL_SURFACE_MOTION_REACTIVE ) {
		RB_SetMotionVectorMode( 2.0f, noHistory ? 1.0f : R_ScenePackets_TemporalSurfaceReactiveStrength( surf ) );
		glColorMask( GL_FALSE, GL_FALSE, GL_TRUE, GL_FALSE );
	} else {
		float previousModelViewProjection[16];
		if ( weaponStill ) {
			// this frame's own transform: an exact, zero vector
			float projection[16];
			R_GetDepthHackProjectionMatrix( backEnd.viewDef, true, 0.0f, projection );
			myGlMultMatrix( surf->space->modelViewMatrix, projection, previousModelViewProjection );
		} else {
			float previousProjection[16];
			float previousModelView[16];
			RB_MotionVectorPreviousProjection( rbMotionVectorPreviousState->projectionMatrix,
				weaponDepthHack, previousProjection );
			myGlMultMatrix( previousModelMatrix, rbMotionVectorPreviousState->worldModelViewMatrix, previousModelView );
			myGlMultMatrix( previousModelView, previousProjection, previousModelViewProjection );
		}

		const int previousMatrixLocation = rbMotionVectorStage.shaderParmLocations[RB_MOTION_VECTOR_UNIFORM_PREVIOUS_MODEL_VIEW_PROJECTION];
		if ( previousMatrixLocation >= 0 ) {
			glUniformMatrix4fvARB( previousMatrixLocation, 1, GL_FALSE, previousModelViewProjection );
		}
		RB_SetMotionVectorMode( previousPositions ? 1.0f : 0.0f, 0.0f );
		glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
		if ( previousPositions ) {
			GL_SelectTexture( 1 );
			glEnableClientState( GL_TEXTURE_COORD_ARRAY );
			glTexCoordPointer( 3, GL_FLOAT, sizeof( idVec3 ),
				vertexCache.Position( surf->previousPositionCache ) );
			GL_SelectTexture( 0 );
		}
	}

	GL_Cull( surf->material->GetCullType() );

	idDrawVert *ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	RB_DrawElementsWithCounters( tri );
	if ( previousPositions ) {
		GL_SelectTexture( 1 );
		glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		GL_SelectTexture( 0 );
	}
	rbMotionVectorDrewSurface = true;
}

static bool RB_RenderMotionVectorBuffer( drawSurf_t **drawSurfs, int numDrawSurfs,
		const rbMotionBlurViewState_t &previousState, int viewportWidth, int viewportHeight,
		idImage *depthImage, const idList<rbMotionBlurEntityHistory_t> &entityHistory,
		rbMotionVectorMode_t mode, bool *allEligibleSurfacesDrawn = NULL ) {
	if ( allEligibleSurfacesDrawn != NULL ) {
		*allEligibleSurfacesDrawn = false;
	}
	const bool temporalRequested = mode == RB_MOTION_VECTORS_TEMPORAL;
	if ( !temporalRequested && !RB_MotionBlurObjectVectorsRequested() ) {
		return false;
	}
	if ( depthImage == NULL ) {
		return false;
	}

	RB_InitMotionVectorStage();
	if ( !R_ValidateGLSLProgram( &rbMotionVectorStage ) ) {
		return false;
	}

	if ( !RB_EnsureMotionVectorRenderTexture( viewportWidth, viewportHeight ) ) {
		return false;
	}

	idRenderTexture *previousRenderTexture = backEnd.renderTexture;
	rbMotionVectorImageValid = false;
	rbMotionVectorDrewSurface = false;
	rbMotionVectorMissedSurface = false;
	rbMotionVectorPreviousState = &previousState;
	rbMotionVectorEntityHistory = &entityHistory;
	rbMotionVectorPerPixelOwnership = temporalRequested;
	rbMotionVectorWeaponState = -1;
	memset( &rbMotionVectorOwnership, 0, sizeof( rbMotionVectorOwnership ) );
	rbMotionVectorOwnership.frameNumber = backEnd.frameCount;

	RB_BindPostProcessRenderTexture( rbMotionVectorRenderTexture, viewportWidth, viewportHeight );
	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClear( GL_COLOR_BUFFER_BIT );

	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );

	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
	GL_SelectTexture( 0 );
	depthImage->Bind();
	glUseProgramObjectARB( (GLhandleARB)rbMotionVectorStage.glslProgramObject );

	for ( int i = 0; i < rbMotionVectorStage.numShaderTextures; i++ ) {
		if ( rbMotionVectorStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbMotionVectorStage.shaderTextureLocations[i], i );
		}
	}

	const int viewportLocation = rbMotionVectorStage.shaderParmLocations[RB_MOTION_VECTOR_UNIFORM_VIEWPORT_SIZE];
	if ( viewportLocation >= 0 ) {
		const GLfloat viewportSize[2] = {
			static_cast<GLfloat>( viewportWidth ),
			static_cast<GLfloat>( viewportHeight )
		};
		glUniform2fvARB( viewportLocation, 1, viewportSize );
	}

	glEnableClientState( GL_VERTEX_ARRAY );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );

	RB_SetMotionVectorMode( 0.0f, 0.0f );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	backEnd.currentScissor.Clear();
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( R_ScenePackets_TemporalSurfaceMotion( surf ) == TEMPORAL_SURFACE_MOTION_NONE ) {
			continue;
		}
		if ( surf->space != backEnd.currentSpace ) {
			glLoadMatrixf( surf->space->modelViewMatrix );
			backEnd.currentSpace = surf->space;
			RB_SetSurfaceWinding( backEnd.currentSpace );
		}
		if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals( surf->scissorRect ) ) {
			backEnd.currentScissor = surf->scissorRect;
			const int nativeWidth = Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
			const int nativeHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
			const float scaleX = static_cast<float>( viewportWidth ) / static_cast<float>( nativeWidth );
			const float scaleY = static_cast<float>( viewportHeight ) / static_cast<float>( nativeHeight );
			const int scissorX = idMath::ClampInt( 0, viewportWidth - 1,
				idMath::Ftoi( static_cast<float>( backEnd.currentScissor.x1 ) * scaleX ) );
			const int scissorY = idMath::ClampInt( 0, viewportHeight - 1,
				idMath::Ftoi( static_cast<float>( backEnd.currentScissor.y1 ) * scaleY ) );
			const int scissorX2 = idMath::ClampInt( scissorX + 1, viewportWidth,
				idMath::Ceil( static_cast<float>( backEnd.currentScissor.x2 + 1 ) * scaleX ) );
			const int scissorY2 = idMath::ClampInt( scissorY + 1, viewportHeight,
				idMath::Ceil( static_cast<float>( backEnd.currentScissor.y2 + 1 ) * scaleY ) );
			glScissor(
				scissorX, scissorY, scissorX2 - scissorX, scissorY2 - scissorY );
		}
		RB_T_RenderMotionVectorSurface( surf );
	}

	glUseProgramObjectARB( 0 );
	GL_Cull( CT_FRONT_SIDED );
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glDepthRange( 0.0f, 1.0f );
	rbMotionVectorPreviousState = NULL;
	rbMotionVectorEntityHistory = NULL;
	const bool perPixelOwnership = rbMotionVectorPerPixelOwnership;
	rbMotionVectorPerPixelOwnership = false;
	rbMotionVectorWeaponState = -1;

	RB_RestorePostProcessTarget( previousRenderTexture, viewportWidth, viewportHeight );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );

	// A per-pixel ownership target is meaningful even when nothing moved: its
	// cleared texels say "camera reprojection, no reactive coverage".
	rbMotionVectorImageValid = rbMotionVectorDrewSurface || perPixelOwnership;
	if ( perPixelOwnership ) {
		rbMotionVectorOwnership.complete = !rbMotionVectorMissedSurface;
		R_TemporalPresentation_RecordOwnership( rbMotionVectorOwnership );
	}
	if ( allEligibleSurfacesDrawn != NULL ) {
		*allEligibleSurfacesDrawn = !rbMotionVectorMissedSurface;
	}
	return rbMotionVectorImageValid;
}

static void RB_STD_MotionBlur( void ) {
	if ( !r_motionBlur.GetBool() ) {
		RB_ResetMotionBlurHistory();
		return;
	}
	// A headset's eyes are two views a frame with one camera history between
	// them: an eye would blur by the distance to the other one, and a head
	// turn smeared across a lens is the last thing a headset wants.
	if ( backEnd.viewDef != NULL && backEnd.viewDef->renderView.asymmetricFov ) {
		RB_ResetMotionBlurHistory();
		return;
	}
	if ( r_skipPostProcess.GetBool() || !glConfig.GLSLProgramAvailable ) {
		if ( RB_IsMainMotionBlurView() ) {
			RB_MotionBlurRecordDisabled( r_skipPostProcess.GetBool() ? "r_skipPostProcess" : "no GLSL programs" );
		}
		RB_ResetMotionBlurHistory();
		return;
	}

	motionBlurStats_t &stats = R_TemporalPresentation_MotionBlurStats();
	if ( !RB_IsMainMotionBlurView() ) {
		// A portal sky, mirror or remote camera does not advance or invalidate
		// the main camera's timeline. History validation handles discontinuities
		// when the next main view arrives.
		if ( backEnd.viewDef != NULL && backEnd.viewDef->viewEntitys != NULL ) {
			stats.subviewSkips++;
		}
		return;
	}
	stats.mainViews++;
	stats.lastFrame = backEnd.frameCount;

	if ( !r_motionBlurDebug.GetBool() &&
		( r_motionBlurStrength.GetFloat() <= 0.0f || r_motionBlurMaxPixels.GetFloat() <= 0.0f || r_motionBlurSamples.GetInteger() <= 0 ) ) {
		RB_MotionBlurRecordDisabled( "zero strength, radius or samples" );
		RB_ResetMotionBlurHistory();
		return;
	}

	if ( r_jitter.GetBool() ) {
		RB_MotionBlurRecordDisabled( "r_jitter" );
		RB_ResetMotionBlurHistory();
		return;
	}

	RB_InitMotionBlurStage();
	if ( !R_ValidateGLSLProgram( &rbMotionBlurStage ) ) {
		RB_MotionBlurRecordDisabled( "motion blur program unavailable" );
		RB_ResetMotionBlurHistory();
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		RB_MotionBlurRecordDisabled( "empty viewport" );
		RB_ResetMotionBlurHistory();
		return;
	}

	rbMotionBlurViewState_t currentState;
	if ( !RB_BuildMotionBlurViewState( currentState, viewportWidth, viewportHeight ) ) {
		RB_MotionBlurRecordDisabled( "degenerate projection" );
		RB_ResetMotionBlurHistory();
		return;
	}

	const rbMotionBlurViewState_t previousState = rbMotionBlurHistory;
	const bool objectVectorsRequested = RB_MotionBlurObjectVectorsRequested();
	const bool cameraMovedEnough = rbMotionBlurHistoryValid && RB_MotionBlurCameraMovedEnough( currentState, previousState );
	const motionBlurHistoryResult_t historyResult =
		RB_MotionBlurValidateHistory( currentState, previousState, objectVectorsRequested );
	stats.history[historyResult]++;
	const bool historyUsable = historyResult == MOTION_BLUR_HISTORY_USABLE;
	if ( historyUsable ) {
		MotionBlurCore_UpdateShutter( rbMotionBlurShutter,
			currentState.renderTime - previousState.renderTime );
	} else if ( historyResult != MOTION_BLUR_HISTORY_CAMERA_STILL ) {
		// a still camera keeps the frame interval; a discontinuity does not
		MotionBlurCore_ResetShutter( rbMotionBlurShutter );
	}
	rbMotionBlurHistory = currentState;
	rbMotionBlurHistoryValid = true;

	drawSurf_t **drawSurfs = (drawSurf_t **)&backEnd.viewDef->drawSurfs[0];
	const int numDrawSurfs = backEnd.viewDef->numDrawSurfs;
	if ( !historyUsable ) {
		rbMotionVectorImageValid = false;
		RB_UpdateMotionBlurEntityHistory( drawSurfs, numDrawSurfs );
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	idImage *depthImage = globalImages->currentDepthImage;
	if ( sceneImage == NULL || depthImage == NULL ) {
		RB_MotionBlurRecordDisabled( "scene or depth capture unavailable" );
		RB_ResetMotionBlurHistory();
		return;
	}

	RB_LogComment( "---------- RB_STD_MotionBlur ----------\n" );

	// Temporal AA jitters this frame's projection; cancel it out of the
	// previous camera so neither the history test nor the vectors see it.
	rbMotionBlurViewState_t alignedPreviousState;
	const bool jitterAligned = RB_MotionBlurAlignPreviousState( currentState, previousState, alignedPreviousState );

	RB_CaptureCurrentRenderImage( viewportWidth, viewportHeight );
	if ( !backEnd.currentDepthCopied ) {
		RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
	}
	rbMotionVectorImageValid = false;
	if ( objectVectorsRequested ) {
		RB_RenderMotionVectorBuffer( drawSurfs, numDrawSurfs, alignedPreviousState,
			viewportWidth, viewportHeight, depthImage, rbMotionBlurEntityHistory, RB_MOTION_VECTORS_BLUR );
	}
	RB_UpdateMotionBlurEntityHistory( drawSurfs, numDrawSurfs );
	const float shutterScale = MotionBlurCore_ShutterScale( rbMotionBlurShutter,
		R_TemporalPresentation_MotionBlurShutterMsec() );

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	const int depthTextureWidth = depthImage->GetOpts().width;
	const int depthTextureHeight = depthImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 || depthTextureWidth <= 0 || depthTextureHeight <= 0 ) {
		return;
	}

	backEnd.currentScissor = backEnd.viewDef->scissor;

	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );

	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_SelectTexture( 1 );
	depthImage->Bind();
	GL_SelectTexture( 2 );
	if ( rbMotionVectorImageValid && rbMotionVectorImage != NULL ) {
		rbMotionVectorImage->Bind();
	} else {
		globalImages->blackImage->Bind();
	}
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( (GLhandleARB)rbMotionBlurStage.glslProgramObject );

	for ( int i = 0; i < rbMotionBlurStage.numShaderTextures; i++ ) {
		if ( rbMotionBlurStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbMotionBlurStage.shaderTextureLocations[i], i );
		}
	}

	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( textureWidth ),
		1.0f / static_cast<GLfloat>( textureHeight )
	};
	const GLfloat viewportSize[2] = {
		static_cast<GLfloat>( viewportWidth ),
		static_cast<GLfloat>( viewportHeight )
	};
	const GLfloat params[4] = {
		idMath::ClampFloat( 0.0f, 2.0f, r_motionBlurStrength.GetFloat() ),
		idMath::ClampFloat( 0.0f, 64.0f, r_motionBlurMaxPixels.GetFloat() ),
		static_cast<GLfloat>( idMath::ClampInt( 1, 16, r_motionBlurSamples.GetInteger() ) ),
		r_motionBlurDebug.GetBool() ? 1.0f : 0.0f
	};

	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_VIEWPORT_SIZE] >= 0 ) {
		glUniform2fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_VIEWPORT_SIZE], 1, viewportSize );
	}
	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_CURRENT_RECONSTRUCT_INFO] >= 0 ) {
		glUniform4fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_CURRENT_RECONSTRUCT_INFO], 1, currentState.reconstructInfo );
	}
	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_PREVIOUS_PROJECT_INFO] >= 0 ) {
		glUniform4fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_PREVIOUS_PROJECT_INFO], 1, alignedPreviousState.projectInfo );
	}
	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_DEPTH_PROJECTION] >= 0 ) {
		glUniform2fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_DEPTH_PROJECTION], 1, currentState.depthProjection );
	}

	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_ORIGIN, currentState.viewOrigin );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS0, currentState.viewAxis[0] );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS1, currentState.viewAxis[1] );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_CURRENT_VIEW_AXIS2, currentState.viewAxis[2] );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_ORIGIN, previousState.viewOrigin );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS0, previousState.viewAxis[0] );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS1, previousState.viewAxis[1] );
	RB_UploadMotionBlurVec4( RB_MOTION_BLUR_UNIFORM_PREVIOUS_VIEW_AXIS2, previousState.viewAxis[2] );

	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_PARAMS] >= 0 ) {
		glUniform4fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_PARAMS], 1, params );
	}
	if ( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_OBJECT_PARAMS] >= 0 ) {
		const GLfloat objectParams[4] = {
			rbMotionVectorImageValid ? 1.0f : 0.0f,
			cameraMovedEnough ? 1.0f : 0.0f,
			shutterScale,
			0.0f
		};
		glUniform4fvARB( rbMotionBlurStage.shaderParmLocations[RB_MOTION_BLUR_UNIFORM_OBJECT_PARAMS], 1, objectParams );
	}

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );

	glUseProgramObjectARB( 0 );
	GL_SelectTexture( 2 );
	globalImages->BindNull();
	GL_SelectTexture( 1 );
	globalImages->BindNull();
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();

	// The destination changed after the pre-blur capture. Let any later pass that
	// samples the current scene take a fresh copy of the blurred image.
	backEnd.currentRenderCopied = false;
	stats.drawnViews++;
	if ( rbMotionVectorImageValid ) {
		stats.objectVectorViews++;
	}
	if ( jitterAligned ) {
		stats.jitterAlignedViews++;
	}
	{
		motionBlurCameraSample_t currentSample;
		motionBlurCameraSample_t previousSample;
		RB_MotionBlurCameraSample( currentState, currentSample );
		RB_MotionBlurCameraSample( previousState, previousSample );
		const float centerPixels = MotionBlurCore_CenterRotationPixels( currentSample, previousSample,
			static_cast<float>( viewportWidth ), static_cast<float>( viewportHeight ) );
		stats.centerSamples++;
		stats.centerPixelsSum += centerPixels;
		stats.scaledCenterPixelsSum += centerPixels * shutterScale;
	}
	stats.lastShutterScale = shutterScale;
	stats.lastFrameMsec = rbMotionBlurShutter.valid ? rbMotionBlurShutter.smoothedFrameMsec : 0.0f;
	stats.lastStrength = params[0];
	stats.lastMaxPixels = params[1];
	stats.lastSamples = static_cast<int>( params[2] );
	static bool logged = false;
	if ( !logged ) {
		logged = true;
		common->Printf( "OpenGL: first motion blur pass drew%s\n",
			rbMotionVectorImageValid ? " (with object vectors)" : " (camera only)" );
	}
}

/*
=====================
Depth of field

The r_dof camera (cheat cvars, for promotional captures) and the game's
request (the weapon wheel's focus on the view weapon); DepthOfField.cpp
resolves both into one depthOfFieldSettings_t and DepthOfFieldCore.h packs
the uniform block that glprogs/dof.fs reads. Runs before motion blur and
bloom, on the main scene view only, so the HUD and menus stay sharp. The
Vulkan port is VK_Post_DepthOfField in Vulkan/vk_PostProcess.cpp.
=====================
*/
enum rbDofTarget_t {
	RB_DOF_FOCUS0 = 0,
	RB_DOF_FOCUS1,
	RB_DOF_PREFILTER,
	RB_DOF_TILES,
	RB_DOF_TILES_DILATED,
	RB_DOF_GATHER,
	RB_DOF_POSTFILTER,
	RB_DOF_TARGET_COUNT
};

static const char *const rbDofTargetNames[RB_DOF_TARGET_COUNT] = {
	"_dofFocus0", "_dofFocus1", "_dofPrefilter", "_dofTiles", "_dofTilesDilated", "_dofGather", "_dofPostfilter"
};

static newShaderStage_t rbDofStage;
static bool rbDofStageInitialized = false;
static idImage *rbDofImages[RB_DOF_TARGET_COUNT];
static idRenderTexture *rbDofRenderTextures[RB_DOF_TARGET_COUNT];
static int rbDofFocusCurrent = RB_DOF_FOCUS0;
static bool rbDofFocusValid = false;
static int rbDofFocusMsec = 0;
static const idRenderWorldLocal *rbDofFocusWorld = NULL;
static int rbDofFocusVideoRestart = -1;

// Non-blocking GL_TIMESTAMP query ring bracketing RB_STD_DepthOfField (REN-12).
// Uses glQueryCounter(GL_TIMESTAMP) rather than GL_TIME_ELAPSED so it coexists
// cleanly with RendererMetrics's outer frame/pass queries without nesting errors.
static const int RB_DOF_GPU_TIMER_SLOTS = 4;
struct rbDofGpuTimerState_t {
	GLuint	beginQueries[RB_DOF_GPU_TIMER_SLOTS];
	GLuint	endQueries[RB_DOF_GPU_TIMER_SLOTS];
	bool	pending[RB_DOF_GPU_TIMER_SLOTS];
	int		samples[RB_DOF_GPU_TIMER_SLOTS];
	int		gatherW[RB_DOF_GPU_TIMER_SLOTS];
	int		gatherH[RB_DOF_GPU_TIMER_SLOTS];
	bool	fixedSamples[RB_DOF_GPU_TIMER_SLOTS];
	int		nextSlot;
	int		glContextGeneration;
	int		windowSamples;
	double	windowSumMs;
	double	windowMinMs;
	double	windowMaxMs;
	double	lastGpuMs;
};
static rbDofGpuTimerState_t rbDofGpuTimer = {};

static void RB_DofGpuTimer_Shutdown( void ) {
	if ( glConfig.isInitialized && rbDofGpuTimer.glContextGeneration == tr.glContextGeneration
			&& glDeleteQueries != NULL ) {
		for ( int i = 0; i < RB_DOF_GPU_TIMER_SLOTS; ++i ) {
			if ( rbDofGpuTimer.beginQueries[i] != 0 ) {
				glDeleteQueries( 1, &rbDofGpuTimer.beginQueries[i] );
			}
			if ( rbDofGpuTimer.endQueries[i] != 0 ) {
				glDeleteQueries( 1, &rbDofGpuTimer.endQueries[i] );
			}
		}
	}
	memset( &rbDofGpuTimer, 0, sizeof( rbDofGpuTimer ) );
	rbDofGpuTimer.glContextGeneration = -1;
}

static void RB_DofGpuTimer_Harvest( void ) {
	if ( glGetQueryObjectiv == NULL || glGetQueryObjectui64v == NULL ) {
		return;
	}
	for ( int i = 0; i < RB_DOF_GPU_TIMER_SLOTS; ++i ) {
		const int slot = ( rbDofGpuTimer.nextSlot + i ) % RB_DOF_GPU_TIMER_SLOTS;
		if ( !rbDofGpuTimer.pending[slot] || rbDofGpuTimer.beginQueries[slot] == 0 || rbDofGpuTimer.endQueries[slot] == 0 ) {
			continue;
		}
		GLint available = 0;
		glGetQueryObjectiv( rbDofGpuTimer.endQueries[slot], GL_QUERY_RESULT_AVAILABLE, &available );
		if ( !available ) {
			continue;
		}
		GLuint64 beginNs = 0;
		GLuint64 endNs = 0;
		glGetQueryObjectui64v( rbDofGpuTimer.beginQueries[slot], GL_QUERY_RESULT, &beginNs );
		glGetQueryObjectui64v( rbDofGpuTimer.endQueries[slot], GL_QUERY_RESULT, &endNs );
		rbDofGpuTimer.pending[slot] = false;
		const double ms = ( endNs > beginNs ) ? static_cast<double>( endNs - beginNs ) * 1e-6 : 0.0;
		rbDofGpuTimer.lastGpuMs = ms;
		if ( rbDofGpuTimer.windowSamples == 0 ) {
			rbDofGpuTimer.windowMinMs = ms;
			rbDofGpuTimer.windowMaxMs = ms;
		} else {
			if ( ms < rbDofGpuTimer.windowMinMs ) rbDofGpuTimer.windowMinMs = ms;
			if ( ms > rbDofGpuTimer.windowMaxMs ) rbDofGpuTimer.windowMaxMs = ms;
		}
		rbDofGpuTimer.windowSumMs += ms;
		rbDofGpuTimer.windowSamples++;
		const int profMode = r_dofProfile.GetInteger();
		if ( profMode >= 2 ) {
			common->Printf( "OpenGL DoF GPU: %.3f ms (samples=%d gather=%dx%d fixed=%d)\n",
				ms, rbDofGpuTimer.samples[slot], rbDofGpuTimer.gatherW[slot],
				rbDofGpuTimer.gatherH[slot], rbDofGpuTimer.fixedSamples[slot] ? 1 : 0 );
		} else if ( profMode == 1 && rbDofGpuTimer.windowSamples >= 30 ) {
			common->Printf( "OpenGL DoF GPU (%d frames): avg=%.3f ms min=%.3f ms max=%.3f ms (samples=%d gather=%dx%d fixed=%d)\n",
				rbDofGpuTimer.windowSamples,
				rbDofGpuTimer.windowSumMs / static_cast<double>( rbDofGpuTimer.windowSamples ),
				rbDofGpuTimer.windowMinMs, rbDofGpuTimer.windowMaxMs,
				rbDofGpuTimer.samples[slot], rbDofGpuTimer.gatherW[slot],
				rbDofGpuTimer.gatherH[slot], rbDofGpuTimer.fixedSamples[slot] ? 1 : 0 );
			rbDofGpuTimer.windowSamples = 0;
			rbDofGpuTimer.windowSumMs = 0.0;
		}
	}
}

static int RB_DofGpuTimer_Begin( const depthOfFieldSettings_t &settings ) {
	if ( r_dofProfile.GetInteger() <= 0 || glGenQueries == NULL || glQueryCounter == NULL
			|| glGetQueryObjectiv == NULL || glGetQueryObjectui64v == NULL ) {
		return -1;
	}
	if ( rbDofGpuTimer.glContextGeneration != tr.glContextGeneration ) {
		RB_DofGpuTimer_Shutdown();
		rbDofGpuTimer.glContextGeneration = tr.glContextGeneration;
	}
	RB_DofGpuTimer_Harvest();
	const int slot = rbDofGpuTimer.nextSlot;
	if ( rbDofGpuTimer.pending[slot] ) {
		return -1;
	}
	if ( rbDofGpuTimer.beginQueries[slot] == 0 ) {
		glGenQueries( 1, &rbDofGpuTimer.beginQueries[slot] );
	}
	if ( rbDofGpuTimer.endQueries[slot] == 0 ) {
		glGenQueries( 1, &rbDofGpuTimer.endQueries[slot] );
	}
	if ( rbDofGpuTimer.beginQueries[slot] == 0 || rbDofGpuTimer.endQueries[slot] == 0 ) {
		return -1;
	}
	rbDofGpuTimer.samples[slot] = settings.samples;
	rbDofGpuTimer.gatherW[slot] = settings.gatherWidth;
	rbDofGpuTimer.gatherH[slot] = settings.gatherHeight;
	rbDofGpuTimer.fixedSamples[slot] = ( settings.minSamples >= settings.samples );
	glQueryCounter( rbDofGpuTimer.beginQueries[slot], GL_TIMESTAMP );
	return slot;
}

static void RB_DofGpuTimer_End( int slot ) {
	if ( slot < 0 || slot >= RB_DOF_GPU_TIMER_SLOTS || rbDofGpuTimer.endQueries[slot] == 0 ) {
		return;
	}
	glQueryCounter( rbDofGpuTimer.endQueries[slot], GL_TIMESTAMP );
	rbDofGpuTimer.pending[slot] = true;
	rbDofGpuTimer.nextSlot = ( slot + 1 ) % RB_DOF_GPU_TIMER_SLOTS;
}

static void RB_InitDepthOfFieldStage( void ) {
	if ( rbDofStageInitialized ) {
		return;
	}
	memset( &rbDofStage, 0, sizeof( rbDofStage ) );
	rbDofStage.glslProgram = true;
	idStr::Copynz( rbDofStage.glslProgramName, "dof.fs", sizeof( rbDofStage.glslProgramName ) );
	rbDofStage.numShaderParms = 1;
	idStr::Copynz( rbDofStage.shaderParmNames[0], "dofParams", sizeof( rbDofStage.shaderParmNames[0] ) );
	rbDofStage.shaderParmNumRegisters[0] = 4;
	static const char *const textures[4] = { "Scene", "DepthBuffer", "AuxA", "AuxB" };
	rbDofStage.numShaderTextures = 4;
	for ( int i = 0; i < 4; i++ ) {
		idStr::Copynz( rbDofStage.shaderTextureNames[i], textures[i], sizeof( rbDofStage.shaderTextureNames[i] ) );
	}
	rbDofStageInitialized = true;
}

/*
=====================
RB_DepthOfFieldAvailable

Whether this back end can draw the depth of field at all; the game asks so
the weapon wheel can keep its own soft focus when it cannot.
=====================
*/
bool RB_DepthOfFieldAvailable( void ) {
	if ( r_skipPostProcess.GetBool() || !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	RB_InitDepthOfFieldStage();
	return R_ValidateGLSLProgram( &rbDofStage );
}

static void RB_ForgetDepthOfFieldFocus( void ) {
	rbDofFocusValid = false;
	rbDofFocusMsec = 0;
}

static bool RB_EnsureDepthOfFieldTarget( int index, int width, int height ) {
	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = Max( 1, width );
	opts.height = Max( 1, height );
	opts.numLevels = 1;
	opts.isPersistant = true;
	rbDofImages[index] = globalImages->ScratchImage( rbDofTargetNames[index], &opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
	if ( rbDofImages[index] == NULL ) {
		return false;
	}
	if ( rbDofRenderTextures[index] == NULL ) {
		rbDofRenderTextures[index] = tr.CreateRenderTexture( rbDofImages[index], NULL );
	} else if ( rbDofRenderTextures[index]->GetWidth() != opts.width || rbDofRenderTextures[index]->GetHeight() != opts.height ) {
		tr.ResizeRenderTexture( rbDofRenderTextures[index], opts.width, opts.height );
	}
	return rbDofRenderTextures[index] != NULL;
}

static void RB_BindDepthOfFieldProgram( const depthOfFieldBlock_t &block, idImage *primary, idImage *depth,
		idImage *auxA, idImage *auxB ) {
	idImage *const inputs[4] = { primary, depth, auxA, auxB };
	for ( int i = 3; i >= 0; i-- ) {
		GL_SelectTexture( i );
		( inputs[i] != NULL ? inputs[i] : globalImages->blackImage )->Bind();
	}
	glUseProgramObjectARB( (GLhandleARB)rbDofStage.glslProgramObject );
	for ( int i = 0; i < rbDofStage.numShaderTextures; i++ ) {
		if ( rbDofStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbDofStage.shaderTextureLocations[i], i );
		}
	}
	if ( rbDofStage.shaderParmLocations[0] >= 0 ) {
		glUniform4fvARB( rbDofStage.shaderParmLocations[0], DOF_BLOCK_VECTORS, &block.v[0][0] );
	}
}

static void RB_UnbindDepthOfFieldProgram( void ) {
	glUseProgramObjectARB( 0 );
	for ( int i = 3; i >= 0; i-- ) {
		GL_SelectTexture( i );
		globalImages->BindNull();
	}
}

static void RB_DrawDepthOfFieldPass( int targetIndex, const depthOfFieldBlock_t &block, idImage *primary,
		idImage *depth, idImage *auxA, idImage *auxB ) {
	idRenderTexture *target = rbDofRenderTextures[targetIndex];
	const int width = target->GetWidth();
	const int height = target->GetHeight();
	RB_BindPostProcessRenderTexture( target, width, height );
	RB_BeginFullscreenPostProcessPass( 0, 0, width, height );
	RB_BindDepthOfFieldProgram( block, primary, depth, auxA, auxB );
	RB_DrawFullscreenPostProcessQuadUnitUV();
	RB_UnbindDepthOfFieldProgram();
	RB_EndFullscreenPostProcessPass();
}

static void RB_STD_DepthOfField( void ) {
	if ( !RB_IsMainScenePostProcessView() ) {
		return;
	}
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	depthOfFieldSettings_t settings;
	if ( !R_DepthOfField_ResolveView( backEnd.viewDef, viewportWidth, viewportHeight, settings ) ) {
		RB_ForgetDepthOfFieldFocus();
		return;
	}
	if ( !RB_DepthOfFieldAvailable() ) {
		static bool warned = false;
		if ( !warned ) {
			warned = true;
			common->Warning( "OpenGL: the depth of field program is unavailable" );
		}
		return;
	}
	idImage *sceneImage = globalImages->currentRenderImage;
	idImage *depthImage = globalImages->currentDepthImage;
	if ( sceneImage == NULL || depthImage == NULL ) {
		return;
	}
	const bool targetsReady =
		RB_EnsureDepthOfFieldTarget( RB_DOF_FOCUS0, 1, 1 )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_FOCUS1, 1, 1 )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_PREFILTER, settings.gatherWidth, settings.gatherHeight )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_TILES, settings.tileWidth, settings.tileHeight )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_TILES_DILATED, settings.tileWidth, settings.tileHeight )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_GATHER, settings.gatherWidth, settings.gatherHeight )
		&& RB_EnsureDepthOfFieldTarget( RB_DOF_POSTFILTER, settings.gatherWidth, settings.gatherHeight );
	if ( !targetsReady ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_DepthOfField ----------\n" );
	const int dofTimerSlot = RB_DofGpuTimer_Begin( settings );
	RB_CaptureCurrentRenderImage( viewportWidth, viewportHeight );
	if ( !backEnd.currentDepthCopied ) {
		RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
	}
	const int sceneTextureWidth = sceneImage->GetOpts().width;
	const int sceneTextureHeight = sceneImage->GetOpts().height;
	const int depthTextureWidth = depthImage->GetOpts().width;
	const int depthTextureHeight = depthImage->GetOpts().height;
	if ( sceneTextureWidth <= 0 || sceneTextureHeight <= 0 || depthTextureWidth <= 0 || depthTextureHeight <= 0 ) {
		RB_DofGpuTimer_End( dofTimerSlot );
		return;
	}
	const float sceneUVScale[2] = {
		static_cast<float>( viewportWidth ) / static_cast<float>( sceneTextureWidth ),
		static_cast<float>( viewportHeight ) / static_cast<float>( sceneTextureHeight )
	};
	const float depthUVScale[2] = {
		static_cast<float>( viewportWidth ) / static_cast<float>( depthTextureWidth ),
		static_cast<float>( viewportHeight ) / static_cast<float>( depthTextureHeight )
	};
	const float depthProjection[2] = {
		backEnd.viewDef->projectionMatrix[10],
		backEnd.viewDef->projectionMatrix[14]
	};

	// The autofocus history belongs to one world and one GL context.
	if ( rbDofFocusWorld != backEnd.viewDef->renderWorld || rbDofFocusVideoRestart != tr.videoRestartCount ) {
		RB_ForgetDepthOfFieldFocus();
		rbDofFocusWorld = backEnd.viewDef->renderWorld;
		rbDofFocusVideoRestart = tr.videoRestartCount;
	}

	idRenderTexture *originalRenderTexture = backEnd.renderTexture;
	depthOfFieldBlock_t block;
	idImage *focusImage = NULL;
	if ( settings.autoFocus ) {
		const float elapsed = R_DepthOfField_FocusElapsed( rbDofFocusMsec );
		const float blend = DepthOfFieldCore_FocusBlend( R_DepthOfField_FocusSpeed(), elapsed );
		const int next = rbDofFocusCurrent == RB_DOF_FOCUS0 ? RB_DOF_FOCUS1 : RB_DOF_FOCUS0;
		DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_FOCUS, viewportWidth, viewportHeight,
			depthProjection, sceneUVScale, depthUVScale, blend, rbDofFocusValid );
		RB_DrawDepthOfFieldPass( next, block, NULL, depthImage, rbDofImages[rbDofFocusCurrent], NULL );
		rbDofFocusCurrent = next;
		rbDofFocusValid = true;
		focusImage = rbDofImages[rbDofFocusCurrent];
	} else {
		RB_ForgetDepthOfFieldFocus();
	}

	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_PREFILTER, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_DrawDepthOfFieldPass( RB_DOF_PREFILTER, block, sceneImage, depthImage, focusImage, NULL );
	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_TILE_MAX, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_DrawDepthOfFieldPass( RB_DOF_TILES, block, rbDofImages[RB_DOF_PREFILTER], NULL, NULL, NULL );
	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_TILE_DILATE, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_DrawDepthOfFieldPass( RB_DOF_TILES_DILATED, block, rbDofImages[RB_DOF_TILES], NULL, NULL, NULL );
	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_GATHER, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_DrawDepthOfFieldPass( RB_DOF_GATHER, block, rbDofImages[RB_DOF_PREFILTER], NULL,
		rbDofImages[RB_DOF_TILES_DILATED], NULL );
	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_POSTFILTER, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_DrawDepthOfFieldPass( RB_DOF_POSTFILTER, block, rbDofImages[RB_DOF_GATHER], NULL, NULL, NULL );

	RB_RestorePostProcessTarget( originalRenderTexture, viewportWidth, viewportHeight );
	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
	DepthOfFieldCore_FillBlock( block, settings, DOF_PASS_COMPOSITE, viewportWidth, viewportHeight,
		depthProjection, sceneUVScale, depthUVScale, 1.0f, false );
	RB_BindDepthOfFieldProgram( block, sceneImage, depthImage, focusImage, rbDofImages[RB_DOF_POSTFILTER] );
	RB_DrawFullscreenPostProcessQuadUnitUV();
	RB_UnbindDepthOfFieldProgram();
	GL_SelectTexture( 0 );
	RB_EndFullscreenPostProcessPass();
	RB_DofGpuTimer_End( dofTimerSlot );

	// The scene changed after the capture above; later passes take a fresh copy.
	backEnd.currentRenderCopied = false;
	static bool logged = false;
	if ( !logged ) {
		logged = true;
		common->Printf( "OpenGL: first depth of field pass drew (%s, %d samples, %dx%d gather)\n",
			settings.weaponFocus ? "view weapon focus" : ( settings.autoFocus ? "autofocus" : "manual focus" ),
			settings.samples, settings.gatherWidth, settings.gatherHeight );
	}
}

enum rbBloomExtractUniformIndex_t {
	RB_BLOOM_EXTRACT_UNIFORM_INV_TEX_SIZE = 0,
	RB_BLOOM_EXTRACT_UNIFORM_THRESHOLD,
	RB_BLOOM_EXTRACT_UNIFORM_SOFT_KNEE,
	RB_BLOOM_EXTRACT_UNIFORM_COUNT
};

enum rbBloomDownsampleUniformIndex_t {
	RB_BLOOM_DOWNSAMPLE_UNIFORM_INV_TEX_SIZE = 0,
	RB_BLOOM_DOWNSAMPLE_UNIFORM_EXACT_EVEN,
	RB_BLOOM_DOWNSAMPLE_UNIFORM_COUNT
};

enum rbBloomBlurUniformIndex_t {
	RB_BLOOM_BLUR_UNIFORM_INV_TEX_SIZE = 0,
	RB_BLOOM_BLUR_UNIFORM_BLUR_AXIS,
	RB_BLOOM_BLUR_UNIFORM_BLUR_RADIUS,
	RB_BLOOM_BLUR_UNIFORM_COUNT
};

enum rbHDRLuminanceUniformIndex_t {
	RB_HDR_LUMINANCE_UNIFORM_INV_TEX_SIZE = 0,
	RB_HDR_LUMINANCE_UNIFORM_SOURCE_IS_COLOR,
	RB_HDR_LUMINANCE_UNIFORM_COUNT
};

enum rbBloomCompositeUniformIndex_t {
	RB_BLOOM_COMPOSITE_UNIFORM_INTENSITY = 0,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_ENABLED,
	RB_BLOOM_COMPOSITE_UNIFORM_TONEMAP_ENABLED,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_EXPOSURE,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_WHITE_POINT,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_LIFT,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_POST_GAMMA,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAIN,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_VIBRANCE,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_SATURATION,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_CONTRAST,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_HIGHLIGHT_DESATURATION,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAMUT_COMPRESSION,
	RB_BLOOM_COMPOSITE_UNIFORM_HDR_DEBUG_VIEW,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT0,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT1,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT2,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT3,
	RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT4,
	RB_BLOOM_COMPOSITE_UNIFORM_LINEAR_SCENE,
	RB_BLOOM_COMPOSITE_UNIFORM_COUNT
};

static newShaderStage_t rbBloomExtractStage;
static newShaderStage_t rbBloomDownsampleStage;
static newShaderStage_t rbBloomBlurStage;
static newShaderStage_t rbHDRLuminanceStage;
static newShaderStage_t rbBloomCompositeStage;
static bool rbBloomStagesInitialized = false;
static idImage *rbBloomImages[RB_BLOOM_MAX_LEVELS][2];
static idRenderTexture *rbBloomRenderTextures[RB_BLOOM_MAX_LEVELS][2];
static idImage *rbHDRExposureImages[RB_HDR_EXPOSURE_MAX_LEVELS];
static idRenderTexture *rbHDRExposureRenderTextures[RB_HDR_EXPOSURE_MAX_LEVELS];
static int rbHDRExposureLevelCount = 0;

static void RB_InitBloomStages( void ) {
	if ( rbBloomStagesInitialized ) {
		return;
	}

	memset( &rbBloomExtractStage, 0, sizeof( rbBloomExtractStage ) );
	rbBloomExtractStage.glslProgram = true;
	idStr::Copynz( rbBloomExtractStage.glslProgramName, "bloom_extract.fs", sizeof( rbBloomExtractStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t extractUniforms[RB_BLOOM_EXTRACT_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "bloomThreshold", 1 },
		{ "bloomSoftKnee", 1 }
	};

	rbBloomExtractStage.numShaderParms = RB_BLOOM_EXTRACT_UNIFORM_COUNT;
	for ( int i = 0; i < RB_BLOOM_EXTRACT_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbBloomExtractStage.shaderParmNames[i], extractUniforms[i].name, sizeof( rbBloomExtractStage.shaderParmNames[i] ) );
		rbBloomExtractStage.shaderParmNumRegisters[i] = extractUniforms[i].components;
	}
	rbBloomExtractStage.numShaderTextures = 1;
	idStr::Copynz( rbBloomExtractStage.shaderTextureNames[0], "Scene", sizeof( rbBloomExtractStage.shaderTextureNames[0] ) );

	memset( &rbBloomDownsampleStage, 0, sizeof( rbBloomDownsampleStage ) );
	rbBloomDownsampleStage.glslProgram = true;
	idStr::Copynz( rbBloomDownsampleStage.glslProgramName, "bloom_downsample.fs", sizeof( rbBloomDownsampleStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t downsampleUniforms[RB_BLOOM_DOWNSAMPLE_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "exactEvenDownsample", 1 }
	};

	rbBloomDownsampleStage.numShaderParms = RB_BLOOM_DOWNSAMPLE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_BLOOM_DOWNSAMPLE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbBloomDownsampleStage.shaderParmNames[i], downsampleUniforms[i].name, sizeof( rbBloomDownsampleStage.shaderParmNames[i] ) );
		rbBloomDownsampleStage.shaderParmNumRegisters[i] = downsampleUniforms[i].components;
	}
	rbBloomDownsampleStage.numShaderTextures = 1;
	idStr::Copynz( rbBloomDownsampleStage.shaderTextureNames[0], "Scene", sizeof( rbBloomDownsampleStage.shaderTextureNames[0] ) );

	memset( &rbBloomBlurStage, 0, sizeof( rbBloomBlurStage ) );
	rbBloomBlurStage.glslProgram = true;
	idStr::Copynz( rbBloomBlurStage.glslProgramName, "bloom_blur.fs", sizeof( rbBloomBlurStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t blurUniforms[RB_BLOOM_BLUR_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "blurAxis", 2 },
		{ "blurRadius", 1 }
	};

	rbBloomBlurStage.numShaderParms = RB_BLOOM_BLUR_UNIFORM_COUNT;
	for ( int i = 0; i < RB_BLOOM_BLUR_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbBloomBlurStage.shaderParmNames[i], blurUniforms[i].name, sizeof( rbBloomBlurStage.shaderParmNames[i] ) );
		rbBloomBlurStage.shaderParmNumRegisters[i] = blurUniforms[i].components;
	}
	rbBloomBlurStage.numShaderTextures = 1;
	idStr::Copynz( rbBloomBlurStage.shaderTextureNames[0], "Scene", sizeof( rbBloomBlurStage.shaderTextureNames[0] ) );

	memset( &rbHDRLuminanceStage, 0, sizeof( rbHDRLuminanceStage ) );
	rbHDRLuminanceStage.glslProgram = true;
	idStr::Copynz( rbHDRLuminanceStage.glslProgramName, "hdr_luminance.fs", sizeof( rbHDRLuminanceStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t luminanceUniforms[RB_HDR_LUMINANCE_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "sourceIsColor", 1 }
	};

	rbHDRLuminanceStage.numShaderParms = RB_HDR_LUMINANCE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_HDR_LUMINANCE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbHDRLuminanceStage.shaderParmNames[i], luminanceUniforms[i].name, sizeof( rbHDRLuminanceStage.shaderParmNames[i] ) );
		rbHDRLuminanceStage.shaderParmNumRegisters[i] = luminanceUniforms[i].components;
	}
	rbHDRLuminanceStage.numShaderTextures = 1;
	idStr::Copynz( rbHDRLuminanceStage.shaderTextureNames[0], "Scene", sizeof( rbHDRLuminanceStage.shaderTextureNames[0] ) );

	memset( &rbBloomCompositeStage, 0, sizeof( rbBloomCompositeStage ) );
	rbBloomCompositeStage.glslProgram = true;
	idStr::Copynz( rbBloomCompositeStage.glslProgramName, "bloom.fs", sizeof( rbBloomCompositeStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t compositeUniforms[RB_BLOOM_COMPOSITE_UNIFORM_COUNT] = {
		{ "bloomIntensity", 1 },
		{ "bloomEnabled", 1 },
		{ "toneMapEnabled", 1 },
		{ "hdrExposure", 1 },
		{ "hdrWhitePoint", 1 },
		{ "hdrLift", 1 },
		{ "hdrPostGamma", 1 },
		{ "hdrGain", 1 },
		{ "hdrVibrance", 1 },
		{ "hdrSaturation", 1 },
		{ "hdrContrast", 1 },
		{ "hdrHighlightDesaturation", 1 },
		{ "hdrGamutCompression", 1 },
		{ "hdrDebugView", 1 },
		{ "bloomWeight0", 1 },
		{ "bloomWeight1", 1 },
		{ "bloomWeight2", 1 },
		{ "bloomWeight3", 1 },
		{ "bloomWeight4", 1 },
		{ "hdrLinearScene", 1 }
	};

	rbBloomCompositeStage.numShaderParms = RB_BLOOM_COMPOSITE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_BLOOM_COMPOSITE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbBloomCompositeStage.shaderParmNames[i], compositeUniforms[i].name, sizeof( rbBloomCompositeStage.shaderParmNames[i] ) );
		rbBloomCompositeStage.shaderParmNumRegisters[i] = compositeUniforms[i].components;
	}
	rbBloomCompositeStage.numShaderTextures = 1 + RB_BLOOM_MAX_LEVELS;
	idStr::Copynz( rbBloomCompositeStage.shaderTextureNames[0], "Scene", sizeof( rbBloomCompositeStage.shaderTextureNames[0] ) );
	for ( int i = 0; i < RB_BLOOM_MAX_LEVELS; i++ ) {
		idStr::Copynz( rbBloomCompositeStage.shaderTextureNames[i + 1], va( "BloomTex%d", i ), sizeof( rbBloomCompositeStage.shaderTextureNames[i + 1] ) );
	}

	rbBloomStagesInitialized = true;
}

static void RB_GetBloomLevelSize( int viewportWidth, int viewportHeight, int level, int &levelWidth, int &levelHeight ) {
	levelWidth = Max( 1, viewportWidth );
	levelHeight = Max( 1, viewportHeight );

	for ( int i = 0; i < level; i++ ) {
		levelWidth = Max( 1, ( levelWidth + 1 ) / 2 );
		levelHeight = Max( 1, ( levelHeight + 1 ) / 2 );
	}
}

static bool RB_EnsureBloomRenderTextures( int viewportWidth, int viewportHeight, int levelCount ) {
	for ( int level = 0; level < levelCount; level++ ) {
		int bloomWidth = 0;
		int bloomHeight = 0;
		RB_GetBloomLevelSize( viewportWidth, viewportHeight, level, bloomWidth, bloomHeight );

		for ( int ping = 0; ping < 2; ping++ ) {
			idImageOpts opts;
			opts.textureType = TT_2D;
			opts.format = FMT_RGBA16F;
			opts.width = bloomWidth;
			opts.height = bloomHeight;
			opts.numLevels = 1;
			opts.isPersistant = true;

			rbBloomImages[level][ping] = globalImages->ScratchImage( va( "_bloomL%dP%d", level, ping ), &opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
			if ( rbBloomImages[level][ping] == NULL ) {
				return false;
			}

			if ( rbBloomRenderTextures[level][ping] == NULL ) {
				rbBloomRenderTextures[level][ping] = tr.CreateRenderTexture( rbBloomImages[level][ping], NULL );
			} else if ( rbBloomRenderTextures[level][ping]->GetWidth() != bloomWidth || rbBloomRenderTextures[level][ping]->GetHeight() != bloomHeight ) {
				tr.ResizeRenderTexture( rbBloomRenderTextures[level][ping], bloomWidth, bloomHeight );
			}

			if ( rbBloomRenderTextures[level][ping] == NULL ) {
				return false;
			}
		}
	}

	return true;
}

static void RB_BindPostProcessRenderTexture( idRenderTexture *renderTexture, int width, int height ) {
	backEnd.renderTexture = renderTexture;
	renderTexture->MakeCurrent();
	glViewport( 0, 0, width, height );
	glScissor( 0, 0, width, height );
}

static void RB_RestorePostProcessTarget( idRenderTexture *renderTexture, int viewportWidth, int viewportHeight ) {
	backEnd.renderTexture = renderTexture;
	if ( renderTexture != NULL ) {
		renderTexture->MakeCurrent();
	} else {
		idRenderTexture::BindNull();
		R_SetDefaultDrawAndReadBuffers();
	}

	glViewport(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	glScissor(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
	backEnd.currentScissor = backEnd.viewDef->scissor;
}

static bool RB_EnsureHDRExposureRenderTextures( int viewportWidth, int viewportHeight ) {
	rbHDRExposureLevelCount = 0;

	int levelWidth = Max( 1, ( viewportWidth + 1 ) / 2 );
	int levelHeight = Max( 1, ( viewportHeight + 1 ) / 2 );

	while ( rbHDRExposureLevelCount < RB_HDR_EXPOSURE_MAX_LEVELS ) {
		idImageOpts opts;
		opts.textureType = TT_2D;
		opts.format = FMT_RGBA16F;
		opts.width = levelWidth;
		opts.height = levelHeight;
		opts.numLevels = 1;
		opts.isPersistant = true;

		const int level = rbHDRExposureLevelCount;
		rbHDRExposureImages[level] = globalImages->ScratchImage( va( "_hdrLum%d", level ), &opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
		if ( rbHDRExposureImages[level] == NULL ) {
			return false;
		}

		if ( rbHDRExposureRenderTextures[level] == NULL ) {
			rbHDRExposureRenderTextures[level] = tr.CreateRenderTexture( rbHDRExposureImages[level], NULL );
		} else if ( rbHDRExposureRenderTextures[level]->GetWidth() != levelWidth || rbHDRExposureRenderTextures[level]->GetHeight() != levelHeight ) {
			tr.ResizeRenderTexture( rbHDRExposureRenderTextures[level], levelWidth, levelHeight );
		}

		if ( rbHDRExposureRenderTextures[level] == NULL ) {
			return false;
		}

		rbHDRExposureLevelCount++;
		if ( levelWidth == 1 && levelHeight == 1 ) {
			break;
		}

		levelWidth = Max( 1, ( levelWidth + 1 ) / 2 );
		levelHeight = Max( 1, ( levelHeight + 1 ) / 2 );
	}

	return rbHDRExposureLevelCount > 0;
}

static float RB_UpdateHDRAutoExposure( idImage *sceneImage, int viewportWidth, int viewportHeight ) {
	if ( !RB_HDRAutoExposureEnabled() ) {
		rbHDRLastAverageLuminance = 1.0f;
		rbHDRLastTargetExposure = 1.0f;
		return 1.0f;
	}

	if ( sceneImage == NULL ) {
		return rbHDRExposureInitialized ? rbHDRAdaptedExposure : 1.0f;
	}

	// In a stereo VR frame, compute auto-exposure once on the first eye and reuse
	// the adapted exposure for the second eye: avoids a same-frame PBO readback
	// GPU stall and prevents left/right binocular brightness rivalry.
	if ( rbHDRExposureUpdatedFrame == backEnd.frameCount ) {
		return rbHDRExposureInitialized ? rbHDRAdaptedExposure : 1.0f;
	}

	RB_InitBloomStages();
	if ( !R_ValidateGLSLProgram( &rbHDRLuminanceStage ) || !RB_EnsureHDRExposureRenderTextures( viewportWidth, viewportHeight ) ) {
		return rbHDRExposureInitialized ? rbHDRAdaptedExposure : 1.0f;
	}
	rbHDRExposureUpdatedFrame = backEnd.frameCount;

	idRenderTexture *originalRenderTexture = backEnd.renderTexture;
	idImage *sourceImage = sceneImage;
	int sourceWidth = Max( 1, sceneImage->GetOpts().width );
	int sourceHeight = Max( 1, sceneImage->GetOpts().height );
	bool sourceIsColor = true;

	for ( int level = 0; level < rbHDRExposureLevelCount; level++ ) {
		const int levelWidth = rbHDRExposureRenderTextures[level]->GetWidth();
		const int levelHeight = rbHDRExposureRenderTextures[level]->GetHeight();
		const GLfloat invTexSize[2] = {
			1.0f / static_cast<GLfloat>( Max( 1, sourceWidth ) ),
			1.0f / static_cast<GLfloat>( Max( 1, sourceHeight ) )
		};

		RB_BindPostProcessRenderTexture( rbHDRExposureRenderTextures[level], levelWidth, levelHeight );
		RB_BeginFullscreenPostProcessPass( 0, 0, levelWidth, levelHeight );
		GL_SelectTexture( 0 );
		sourceImage->Bind();

		glUseProgramObjectARB( (GLhandleARB)rbHDRLuminanceStage.glslProgramObject );
		if ( rbHDRLuminanceStage.shaderTextureLocations[0] >= 0 ) {
			glUniform1iARB( rbHDRLuminanceStage.shaderTextureLocations[0], 0 );
		}
		if ( rbHDRLuminanceStage.shaderParmLocations[RB_HDR_LUMINANCE_UNIFORM_INV_TEX_SIZE] >= 0 ) {
			glUniform2fvARB( rbHDRLuminanceStage.shaderParmLocations[RB_HDR_LUMINANCE_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
		}
		if ( rbHDRLuminanceStage.shaderParmLocations[RB_HDR_LUMINANCE_UNIFORM_SOURCE_IS_COLOR] >= 0 ) {
			glUniform1fARB( rbHDRLuminanceStage.shaderParmLocations[RB_HDR_LUMINANCE_UNIFORM_SOURCE_IS_COLOR], sourceIsColor ? 1.0f : 0.0f );
		}

		RB_DrawFullscreenPostProcessQuadUnitUV();
		glUseProgramObjectARB( 0 );
		RB_EndFullscreenPostProcessPass();

		sourceImage = rbHDRExposureImages[level];
		sourceWidth = levelWidth;
		sourceHeight = levelHeight;
		sourceIsColor = false;
	}

	float averageLogLuminance = 0.0f;
	bool haveLuminanceSample = false;
	const bool asyncReadbackSupported = glConfig.pixelBufferObjectAvailable
		&& glGenBuffersARB != NULL && glBindBufferARB != NULL && glBufferDataARB != NULL
		&& glMapBufferARB != NULL && glUnmapBufferARB != NULL;
	bool hdrAsyncReadbackActive = r_hdrAutoExposureAsync.GetBool() && asyncReadbackSupported;
	if ( hdrAsyncReadbackActive ) {
		// queue this frame's 1x1 luminance read into a pixel-pack buffer and
		// consume the previous frame's sample; exposure adaptation is a slow
		// temporal filter, so one frame of latency is invisible while the
		// synchronous glReadPixels stall it replaces is not
		if ( rbHDRExposureReadbackContextGeneration != tr.glContextGeneration ) {
			rbHDRExposureReadbackPBOs[0] = 0;
			rbHDRExposureReadbackPBOs[1] = 0;
			rbHDRExposureReadbackPrimed[0] = false;
			rbHDRExposureReadbackPrimed[1] = false;
			rbHDRExposureReadbackIndex = 0;
			rbHDRExposureReadbackContextGeneration = tr.glContextGeneration;
		}
		if ( rbHDRExposureReadbackPBOs[0] == 0 ) {
			glGenBuffersARB( 2, rbHDRExposureReadbackPBOs );
		}
		for ( int i = 0; i < 2; i++ ) {
			if ( rbHDRExposureReadbackPBOs[i] == 0 ) {
				hdrAsyncReadbackActive = false;
				break;
			}
		}
		if ( hdrAsyncReadbackActive && !rbHDRExposureReadbackPrimed[0] && !rbHDRExposureReadbackPrimed[1] ) {
			for ( int i = 0; i < 2; i++ ) {
				glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, rbHDRExposureReadbackPBOs[i] );
				glBufferDataARB( GL_PIXEL_PACK_BUFFER_ARB, sizeof( GLfloat ) * 4, NULL, GL_STREAM_READ_ARB );
				rbHDRExposureReadbackPrimed[i] = false;
			}
		}
		if ( !hdrAsyncReadbackActive ) {
			if ( glDeleteBuffersARB != NULL ) {
				glDeleteBuffersARB( 2, rbHDRExposureReadbackPBOs );
				R_GLStateCache().NotifyBufferDeleted( rbHDRExposureReadbackPBOs[0] );
				R_GLStateCache().NotifyBufferDeleted( rbHDRExposureReadbackPBOs[1] );
			}
			rbHDRExposureReadbackPBOs[0] = 0;
			rbHDRExposureReadbackPBOs[1] = 0;
			rbHDRExposureReadbackPrimed[0] = false;
			rbHDRExposureReadbackPrimed[1] = false;
			glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, 0 );
		}
	}

	if ( hdrAsyncReadbackActive ) {
		const int writeIndex = rbHDRExposureReadbackIndex;
		glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, rbHDRExposureReadbackPBOs[writeIndex] );
		glReadPixels( 0, 0, 1, 1, GL_RGBA, GL_FLOAT, NULL );
		rbHDRExposureReadbackPrimed[writeIndex] = true;

		const int readIndex = writeIndex ^ 1;
		if ( rbHDRExposureReadbackPrimed[readIndex] ) {
			glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, rbHDRExposureReadbackPBOs[readIndex] );
			const GLfloat *mapped = static_cast<const GLfloat *>( glMapBufferARB( GL_PIXEL_PACK_BUFFER_ARB, GL_READ_ONLY_ARB ) );
			if ( mapped != NULL ) {
				averageLogLuminance = mapped[0];
				haveLuminanceSample = true;
				glUnmapBufferARB( GL_PIXEL_PACK_BUFFER_ARB );
			}
		}
		glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, 0 );
		rbHDRExposureReadbackIndex = readIndex;
	} else {
		if ( glConfig.pixelBufferObjectAvailable && glBindBufferARB != NULL ) {
			glBindBufferARB( GL_PIXEL_PACK_BUFFER_ARB, 0 );
		}
		GLfloat pixel[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		glReadPixels( 0, 0, 1, 1, GL_RGBA, GL_FLOAT, pixel );
		averageLogLuminance = pixel[0];
		haveLuminanceSample = true;
	}
	RB_RestorePostProcessTarget( originalRenderTexture, viewportWidth, viewportHeight );

	if ( !haveLuminanceSample ) {
		// first async frame: no completed sample yet, keep the current exposure
		return rbHDRExposureInitialized ? rbHDRAdaptedExposure : 1.0f;
	}

	if ( averageLogLuminance != averageLogLuminance ) {
		averageLogLuminance = 0.0f;
	}
	averageLogLuminance = idMath::ClampFloat( -16.0f, 16.0f, averageLogLuminance );

	const float averageLuminance = Max( idMath::Exp( averageLogLuminance ), 0.0001f );
	const float keyValue = r_hdrKeyValue.GetFloat();
	const float minExposure = Min( r_hdrMinExposure.GetFloat(), r_hdrMaxExposure.GetFloat() );
	const float maxExposure = Max( r_hdrMinExposure.GetFloat(), r_hdrMaxExposure.GetFloat() );
	const float targetExposure = idMath::ClampFloat( minExposure, maxExposure, keyValue / averageLuminance );
	const float now = backEnd.viewDef->floatTime;

	if ( !rbHDRExposureInitialized || now < rbHDRLastAdaptationTime || ( now - rbHDRLastAdaptationTime ) > 1.0f ) {
		rbHDRAdaptedExposure = targetExposure;
		rbHDRExposureInitialized = true;
	} else {
		const float deltaSeconds = Max( 0.0f, now - rbHDRLastAdaptationTime );
		const float adaptationSpeed = ( targetExposure > rbHDRAdaptedExposure ) ? r_hdrAdaptUpSpeed.GetFloat() : r_hdrAdaptDownSpeed.GetFloat();
		const float blend = idMath::ClampFloat( 0.0f, 1.0f, 1.0f - idMath::Exp( -adaptationSpeed * deltaSeconds ) );
		rbHDRAdaptedExposure += ( targetExposure - rbHDRAdaptedExposure ) * blend;
	}

	rbHDRLastAverageLuminance = averageLuminance;
	rbHDRLastTargetExposure = targetExposure;
	rbHDRLastAdaptationTime = now;
	return rbHDRAdaptedExposure;
}

void RB_HDRPrintGfxInfo( void ) {
	const bool automatic = RB_HDRAutoExposureEnabled();
	common->Printf( "OpenGL HDR: linear=%d toneMap=%d auto=%d initialized=%d luminance=%.7f target=%.7f adapted=%.7f effective=%.7f levels=%d async=%d\n",
		R_ModernGLExecutor_PBRLinearSceneActive() ? 1 : 0,
		r_hdrToneMap.GetBool() ? 1 : 0, automatic ? 1 : 0,
		rbHDRExposureInitialized ? 1 : 0, rbHDRLastAverageLuminance,
		rbHDRLastTargetExposure, rbHDRAdaptedExposure,
		r_hdrExposure.GetFloat() * ( automatic ? rbHDRAdaptedExposure : 1.0f ),
		rbHDRExposureLevelCount,
		( r_hdrAutoExposureAsync.GetBool() && glConfig.pixelBufferObjectAvailable ) ? 1 : 0 );
}

static void RB_STD_Bloom( void ) {
	if ( r_skipPostProcess.GetBool() ) {
		return;
	}

	const bool bloomRequested = RB_PostProcessBloomRequested();
	const bool toneMapEnabled = r_hdrToneMap.GetBool();
	const int hdrDebugView = RB_HDRDebugViewValue();
	if ( !bloomRequested && !toneMapEnabled && hdrDebugView == 0 ) {
		return;
	}

	if ( !glConfig.GLSLProgramAvailable ) {
		return;
	}

	if ( !RB_IsMainScenePostProcessView() ) {
		return;
	}

	RB_InitBloomStages();
	if ( !R_ValidateGLSLProgram( &rbBloomCompositeStage ) ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_Bloom ----------\n" );
	RB_CaptureCurrentRenderImage( viewportWidth, viewportHeight );

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}

	const GLfloat adaptedExposure = RB_HDRAutoExposureEnabled()
		? static_cast<GLfloat>( RB_UpdateHDRAutoExposure( sceneImage, viewportWidth, viewportHeight ) )
		: 1.0f;
	const GLfloat hdrExposure = r_hdrExposure.GetFloat() * adaptedExposure;
	const GLfloat hdrWhitePoint = r_hdrWhitePoint.GetFloat();
	const GLfloat hdrLift = r_hdrLift.GetFloat();
	const GLfloat hdrPostGamma = r_hdrPostGamma.GetFloat();
	const GLfloat hdrGain = r_hdrGain.GetFloat();
	const GLfloat hdrVibrance = r_hdrVibrance.GetFloat();
	const GLfloat hdrSaturation = r_hdrSaturation.GetFloat();
	const GLfloat hdrContrast = r_hdrContrast.GetFloat();
	const GLfloat hdrHighlightDesaturation = r_hdrHighlightDesaturation.GetFloat();
	const GLfloat hdrGamutCompression = r_hdrGamutCompression.GetFloat();
	const GLfloat bloomIntensity = bloomRequested ? r_bloomIntensity.GetFloat() : 0.0f;
	const GLfloat bloomRadius = Max( r_bloomRadius.GetFloat(), 0.1f );
	const GLfloat bloomThreshold = r_bloomThreshold.GetFloat();
	const GLfloat bloomSoftKnee = r_bloomSoftKnee.GetFloat();
	const GLfloat toneMapToggle = toneMapEnabled ? 1.0f : 0.0f;
	const int bloomLevelCount = idMath::ClampInt( 1, RB_BLOOM_MAX_LEVELS, r_bloomMipCount.GetInteger() );

	idImage *bloomImages[RB_BLOOM_MAX_LEVELS];
	GLfloat bloomWeights[RB_BLOOM_MAX_LEVELS] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	for ( int i = 0; i < RB_BLOOM_MAX_LEVELS; i++ ) {
		bloomImages[i] = globalImages->blackImage;
	}

	idRenderTexture *originalRenderTexture = backEnd.renderTexture;
	bool bloomEnabled = false;

	if ( bloomRequested ) {
		RB_InitBloomStages();
		if ( R_ValidateGLSLProgram( &rbBloomExtractStage ) &&
			R_ValidateGLSLProgram( &rbBloomDownsampleStage ) &&
			R_ValidateGLSLProgram( &rbBloomBlurStage ) &&
			RB_EnsureBloomRenderTextures( viewportWidth, viewportHeight, bloomLevelCount ) ) {
			float weightSum = 0.0f;
			for ( int level = 0; level < bloomLevelCount; level++ ) {
				weightSum += RB_BLOOM_BASE_WEIGHTS[level];
			}
			if ( weightSum <= 0.0f ) {
				weightSum = 1.0f;
			}

			for ( int level = 0; level < bloomLevelCount; level++ ) {
				int bloomWidth = 0;
				int bloomHeight = 0;
				RB_GetBloomLevelSize( viewportWidth, viewportHeight, level, bloomWidth, bloomHeight );

				idImage *sourceImage = ( level == 0 ) ? sceneImage : rbBloomImages[level - 1][0];
				const int sourceWidth = ( level == 0 ) ? textureWidth : rbBloomRenderTextures[level - 1][0]->GetWidth();
				const int sourceHeight = ( level == 0 ) ? textureHeight : rbBloomRenderTextures[level - 1][0]->GetHeight();
				const GLfloat sourceInvTexSize[2] = {
					1.0f / static_cast<GLfloat>( Max( 1, sourceWidth ) ),
					1.0f / static_cast<GLfloat>( Max( 1, sourceHeight ) )
				};
				const GLfloat bloomInvTexSize[2] = {
					1.0f / static_cast<GLfloat>( Max( 1, bloomWidth ) ),
					1.0f / static_cast<GLfloat>( Max( 1, bloomHeight ) )
				};
				const GLfloat blurRadiusForLevel = bloomRadius * ( 1.0f + static_cast<GLfloat>( level ) * 0.65f );

				RB_BindPostProcessRenderTexture( rbBloomRenderTextures[level][0], bloomWidth, bloomHeight );
				RB_BeginFullscreenPostProcessPass( 0, 0, bloomWidth, bloomHeight );
				GL_SelectTexture( 0 );
				sourceImage->Bind();
				glUseProgramObjectARB( (GLhandleARB)( ( level == 0 ) ? rbBloomExtractStage.glslProgramObject : rbBloomDownsampleStage.glslProgramObject ) );
				if ( level == 0 ) {
					if ( rbBloomExtractStage.shaderTextureLocations[0] >= 0 ) {
						glUniform1iARB( rbBloomExtractStage.shaderTextureLocations[0], 0 );
					}
					if ( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_INV_TEX_SIZE] >= 0 ) {
						glUniform2fvARB( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_INV_TEX_SIZE], 1, sourceInvTexSize );
					}
					if ( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_THRESHOLD] >= 0 ) {
						glUniform1fARB( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_THRESHOLD], bloomThreshold );
					}
					if ( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_SOFT_KNEE] >= 0 ) {
						glUniform1fARB( rbBloomExtractStage.shaderParmLocations[RB_BLOOM_EXTRACT_UNIFORM_SOFT_KNEE], bloomSoftKnee );
					}
				} else {
					if ( rbBloomDownsampleStage.shaderTextureLocations[0] >= 0 ) {
						glUniform1iARB( rbBloomDownsampleStage.shaderTextureLocations[0], 0 );
					}
					if ( rbBloomDownsampleStage.shaderParmLocations[RB_BLOOM_DOWNSAMPLE_UNIFORM_INV_TEX_SIZE] >= 0 ) {
						glUniform2fvARB( rbBloomDownsampleStage.shaderParmLocations[RB_BLOOM_DOWNSAMPLE_UNIFORM_INV_TEX_SIZE], 1, sourceInvTexSize );
					}
					if ( rbBloomDownsampleStage.shaderParmLocations[RB_BLOOM_DOWNSAMPLE_UNIFORM_EXACT_EVEN] >= 0 ) {
						const bool exactEven = ( ( sourceWidth & 1 ) == 0 ) && ( ( sourceHeight & 1 ) == 0 );
						glUniform1fARB( rbBloomDownsampleStage.shaderParmLocations[RB_BLOOM_DOWNSAMPLE_UNIFORM_EXACT_EVEN], exactEven ? 1.0f : 0.0f );
					}
				}
				RB_DrawFullscreenPostProcessQuadUnitUV();
				glUseProgramObjectARB( 0 );
				RB_EndFullscreenPostProcessPass();

				RB_BindPostProcessRenderTexture( rbBloomRenderTextures[level][1], bloomWidth, bloomHeight );
				RB_BeginFullscreenPostProcessPass( 0, 0, bloomWidth, bloomHeight );
				GL_SelectTexture( 0 );
				rbBloomImages[level][0]->Bind();
				glUseProgramObjectARB( (GLhandleARB)rbBloomBlurStage.glslProgramObject );
				if ( rbBloomBlurStage.shaderTextureLocations[0] >= 0 ) {
					glUniform1iARB( rbBloomBlurStage.shaderTextureLocations[0], 0 );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_INV_TEX_SIZE] >= 0 ) {
					glUniform2fvARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_INV_TEX_SIZE], 1, bloomInvTexSize );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_AXIS] >= 0 ) {
					const GLfloat blurAxisX[2] = { 1.0f, 0.0f };
					glUniform2fvARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_AXIS], 1, blurAxisX );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_RADIUS] >= 0 ) {
					glUniform1fARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_RADIUS], blurRadiusForLevel );
				}
				RB_DrawFullscreenPostProcessQuadUnitUV();
				glUseProgramObjectARB( 0 );
				RB_EndFullscreenPostProcessPass();

				RB_BindPostProcessRenderTexture( rbBloomRenderTextures[level][0], bloomWidth, bloomHeight );
				RB_BeginFullscreenPostProcessPass( 0, 0, bloomWidth, bloomHeight );
				GL_SelectTexture( 0 );
				rbBloomImages[level][1]->Bind();
				glUseProgramObjectARB( (GLhandleARB)rbBloomBlurStage.glslProgramObject );
				if ( rbBloomBlurStage.shaderTextureLocations[0] >= 0 ) {
					glUniform1iARB( rbBloomBlurStage.shaderTextureLocations[0], 0 );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_INV_TEX_SIZE] >= 0 ) {
					glUniform2fvARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_INV_TEX_SIZE], 1, bloomInvTexSize );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_AXIS] >= 0 ) {
					const GLfloat blurAxisY[2] = { 0.0f, 1.0f };
					glUniform2fvARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_AXIS], 1, blurAxisY );
				}
				if ( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_RADIUS] >= 0 ) {
					glUniform1fARB( rbBloomBlurStage.shaderParmLocations[RB_BLOOM_BLUR_UNIFORM_BLUR_RADIUS], blurRadiusForLevel );
				}
				RB_DrawFullscreenPostProcessQuadUnitUV();
				glUseProgramObjectARB( 0 );
				RB_EndFullscreenPostProcessPass();

				bloomImages[level] = rbBloomImages[level][0];
				bloomWeights[level] = RB_BLOOM_BASE_WEIGHTS[level] / weightSum;
			}

			bloomEnabled = true;
		}
	}

	RB_RestorePostProcessTarget( originalRenderTexture, viewportWidth, viewportHeight );
	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );

	GL_SelectTexture( 0 );
	sceneImage->Bind();
	for ( int level = 0; level < RB_BLOOM_MAX_LEVELS; level++ ) {
		GL_SelectTexture( level + 1 );
		bloomImages[level]->Bind();
	}
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( (GLhandleARB)rbBloomCompositeStage.glslProgramObject );
	for ( int i = 0; i < rbBloomCompositeStage.numShaderTextures; i++ ) {
		if ( rbBloomCompositeStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbBloomCompositeStage.shaderTextureLocations[i], i );
		}
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_INTENSITY] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_INTENSITY], bloomIntensity );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_ENABLED] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_ENABLED], bloomEnabled ? 1.0f : 0.0f );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_TONEMAP_ENABLED] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_TONEMAP_ENABLED], toneMapToggle );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_LINEAR_SCENE] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_LINEAR_SCENE],
			R_ModernGLExecutor_PBRLinearSceneActive() ? 1.0f : 0.0f );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_EXPOSURE] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_EXPOSURE], hdrExposure );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_WHITE_POINT] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_WHITE_POINT], hdrWhitePoint );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_LIFT] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_LIFT], hdrLift );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_POST_GAMMA] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_POST_GAMMA], hdrPostGamma );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAIN] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAIN], hdrGain );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_VIBRANCE] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_VIBRANCE], hdrVibrance );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_SATURATION] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_SATURATION], hdrSaturation );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_CONTRAST] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_CONTRAST], hdrContrast );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_HIGHLIGHT_DESATURATION] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_HIGHLIGHT_DESATURATION], hdrHighlightDesaturation );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAMUT_COMPRESSION] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_GAMUT_COMPRESSION], hdrGamutCompression );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_DEBUG_VIEW] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_HDR_DEBUG_VIEW], static_cast<GLfloat>( hdrDebugView ) );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT0] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT0], bloomWeights[0] );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT1] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT1], bloomWeights[1] );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT2] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT2], bloomWeights[2] );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT3] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT3], bloomWeights[3] );
	}
	if ( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT4] >= 0 ) {
		glUniform1fARB( rbBloomCompositeStage.shaderParmLocations[RB_BLOOM_COMPOSITE_UNIFORM_BLOOM_WEIGHT4], bloomWeights[4] );
	}

	if ( originalRenderTexture == NULL ) {
		RB_SetFramebufferSRGBEnabled( true );
	}
	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );
	if ( originalRenderTexture == NULL ) {
		RB_SetFramebufferSRGBEnabled( false );
	}
	glUseProgramObjectARB( 0 );
	for ( int level = RB_BLOOM_MAX_LEVELS; level >= 1; level-- ) {
		GL_SelectTexture( level );
		globalImages->BindNull();
	}
	GL_SelectTexture( 0 );
	RB_EndFullscreenPostProcessPass();

	// _currentRender now holds the scene from before the composite. It used to
	// be resolved again here, a second full-screen resolve of the multisampled
	// scene every frame (FPS-04), but every later reader in this view takes its
	// own copy: authored post-process surfaces at the start of their list, the
	// cel ink and the underwater pass when they draw, a material that needs the
	// current render when this flag says it is stale, and presentation. Mark it
	// stale so they resolve the finished scene once, when it is needed.
	backEnd.currentRenderCopied = false;
	static bool logged = false;
	if ( !logged ) {
		logged = true;
		common->Printf( "OpenGL: first bloom/tone map pass drew\n" );
	}
}

static void RB_FreeTemporalResolveProgram( void ) {
	const bool currentContext = glConfig.isInitialized
		&& rbTemporalResolveGeneration == tr.glContextGeneration;
	if ( rbTemporalResolveProgram != 0 && currentContext ) {
		if ( rbTemporalResolveVertexShader != 0 ) {
			glDetachObjectARB( rbTemporalResolveProgram, rbTemporalResolveVertexShader );
		}
		if ( rbTemporalResolveFragmentShader != 0 ) {
			glDetachObjectARB( rbTemporalResolveProgram, rbTemporalResolveFragmentShader );
		}
		glDeleteObjectARB( rbTemporalResolveProgram );
	}
	if ( rbTemporalResolveVertexShader != 0 && currentContext ) {
		glDeleteObjectARB( rbTemporalResolveVertexShader );
	}
	if ( rbTemporalResolveFragmentShader != 0 && currentContext ) {
		glDeleteObjectARB( rbTemporalResolveFragmentShader );
	}
	rbTemporalResolveProgram = 0;
	rbTemporalResolveVertexShader = 0;
	rbTemporalResolveFragmentShader = 0;
	rbTemporalResolveGeneration = -1;
	for ( int i = 0; i < RB_TEMPORAL_UNIFORM_COUNT; i++ ) {
		rbTemporalResolveUniforms[i] = -1;
	}
}

static bool RB_EnsureTemporalResolveProgram( void ) {
	if ( !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	if ( rbTemporalResolveProgram != 0
			&& rbTemporalResolveGeneration == tr.glContextGeneration ) {
		return true;
	}

	RB_FreeTemporalResolveProgram();

	static const char *vertexSource =
		"void main() {\n"
		"\tgl_Position = ftransform();\n"
		"\tgl_TexCoord[0] = gl_MultiTexCoord0;\n"
		"}\n";
	static const char *fragmentSource =
		"uniform sampler2D Scene;\n"
		"uniform sampler2D DepthBuffer;\n"
		"uniform sampler2D History;\n"
		"uniform sampler2D VelocityBuffer;\n"
		"uniform vec2 InvSceneSize;\n"
		"uniform vec2 OutputSize;\n"
		"uniform vec4 CurrentReconstructInfo;\n"
		"uniform vec4 PreviousProjectInfo;\n"
		"uniform vec2 DepthProjection;\n"
		"uniform vec4 CurrentViewOrigin;\n"
		"uniform vec4 CurrentViewAxis0;\n"
		"uniform vec4 CurrentViewAxis1;\n"
		"uniform vec4 CurrentViewAxis2;\n"
		"uniform vec4 PreviousViewOrigin;\n"
		"uniform vec4 PreviousViewAxis0;\n"
		"uniform vec4 PreviousViewAxis1;\n"
		"uniform vec4 PreviousViewAxis2;\n"
		"uniform vec2 CurrentJitter;\n"
		"uniform vec4 TemporalParams;\n"
		"uniform vec4 MotionParams;\n"
		"uniform vec4 ReactiveRegion0;\n"
		"uniform vec4 ReactiveRegion1;\n"
		"uniform vec4 ScreenEffects0;\n"
		"uniform vec4 ScreenEffects1;\n"
		"uniform float PreserveFarDepth;\n"
		"float ViewZFromDepth( float depth ) {\n"
		"\tfloat denom = depth * 2.0 - 1.0 + DepthProjection.x;\n"
		"\tif ( abs( denom ) < 0.00001 ) denom = denom < 0.0 ? -0.00001 : 0.00001;\n"
		"\treturn -DepthProjection.y / denom;\n"
		"}\n"
		"vec3 CurrentViewToWorldDirection( vec3 viewPos ) {\n"
		"\treturn CurrentViewAxis0.xyz * ( -viewPos.z )\n"
		"\t\t+ CurrentViewAxis1.xyz * ( -viewPos.x )\n"
		"\t\t+ CurrentViewAxis2.xyz * viewPos.y;\n"
		"}\n"
		"vec3 WorldToPreviousViewDirection( vec3 worldDirection ) {\n"
		"\treturn vec3( -dot( worldDirection, PreviousViewAxis1.xyz ),\n"
		"\t\tdot( worldDirection, PreviousViewAxis2.xyz ),\n"
		"\t\t-dot( worldDirection, PreviousViewAxis0.xyz ) );\n"
		"}\n"
		"vec2 ProjectPreviousView( vec3 previousViewPosition ) {\n"
		"\tfloat w = -previousViewPosition.z;\n"
		"\tif ( abs( w ) < 0.00001 ) return vec2( -1000.0 );\n"
		"\tvec2 clipXY = PreviousProjectInfo.xy * previousViewPosition.xy\n"
		"\t\t+ PreviousProjectInfo.zw * previousViewPosition.z;\n"
		"\treturn clipXY / w * 0.5 + 0.5;\n"
		"}\n"
		"vec2 CameraPreviousUV( vec2 uv, float depth ) {\n"
		"\tvec2 ndc = uv * 2.0 - 1.0;\n"
		"\tif ( depth >= 0.99999 ) {\n"
		"\t\tvec3 ray = vec3( -( ndc.x + CurrentReconstructInfo.z ) * CurrentReconstructInfo.x,\n"
		"\t\t\t-( ndc.y + CurrentReconstructInfo.w ) * CurrentReconstructInfo.y, -1.0 );\n"
		"\t\treturn ProjectPreviousView( WorldToPreviousViewDirection( CurrentViewToWorldDirection( ray ) ) );\n"
		"\t}\n"
		"\tfloat viewZ = ViewZFromDepth( depth );\n"
		"\tvec3 viewPosition = vec3( -viewZ * ( ndc.x + CurrentReconstructInfo.z ) * CurrentReconstructInfo.x,\n"
		"\t\t-viewZ * ( ndc.y + CurrentReconstructInfo.w ) * CurrentReconstructInfo.y, viewZ );\n"
		// Relative to the previous origin without passing through absolute
		// world coordinates: their rounding is a constant sub-pixel history
		// offset per pixel, which a still camera would integrate into blur.
		"\tvec3 delta = CurrentViewToWorldDirection( viewPosition )\n"
		"\t\t+ ( CurrentViewOrigin.xyz - PreviousViewOrigin.xyz );\n"
		"\treturn ProjectPreviousView( vec3( -dot( delta, PreviousViewAxis1.xyz ),\n"
		"\t\tdot( delta, PreviousViewAxis2.xyz ), -dot( delta, PreviousViewAxis0.xyz ) ) );\n"
		"}\n"
		"float MaxComponent( vec3 value ) { return max( value.x, max( value.y, value.z ) ); }\n"
		"float Luma( vec3 c ) { return dot( c, vec3( 0.25, 0.5, 0.25 ) ); }\n"
		"vec3 RGBToYCoCg( vec3 c ) {\n"
		"\treturn vec3( 0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b );\n"
		"}\n"
		"vec3 YCoCgToRGB( vec3 c ) { return vec3( c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z ); }\n"
		// Catmull-Rom history reconstruction from five bilinear taps: a
		// bilinear-only history softens a little more on every reprojection.
		"vec3 SampleHistory( vec2 uv ) {\n"
		"\tvec2 position = uv * OutputSize;\n"
		"\tvec2 center = floor( position - 0.5 ) + 0.5;\n"
		"\tvec2 f = position - center;\n"
		"\tvec2 f2 = f * f;\n"
		"\tvec2 f3 = f2 * f;\n"
		"\tvec2 w0 = -0.5 * f3 + f2 - 0.5 * f;\n"
		"\tvec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;\n"
		"\tvec2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;\n"
		"\tvec2 w3 = 0.5 * f3 - 0.5 * f2;\n"
		"\tvec2 w12 = w1 + w2;\n"
		"\tvec2 invSize = 1.0 / OutputSize;\n"
		"\tvec2 tc12 = ( center + w2 / w12 ) * invSize;\n"
		"\tvec2 tc0 = ( center - 1.0 ) * invSize;\n"
		"\tvec2 tc3 = ( center + 2.0 ) * invSize;\n"
		"\tvec3 sum = texture2D( History, vec2( tc12.x, tc0.y ) ).rgb * ( w12.x * w0.y )\n"
		"\t\t+ texture2D( History, vec2( tc0.x, tc12.y ) ).rgb * ( w0.x * w12.y )\n"
		"\t\t+ texture2D( History, tc12 ).rgb * ( w12.x * w12.y )\n"
		"\t\t+ texture2D( History, vec2( tc3.x, tc12.y ) ).rgb * ( w3.x * w12.y )\n"
		"\t\t+ texture2D( History, vec2( tc12.x, tc3.y ) ).rgb * ( w12.x * w3.y );\n"
		"\tfloat weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;\n"
		"\treturn max( sum / max( weight, 0.0001 ), vec3( 0.0 ) );\n"
		"}\n"
		// Clip toward the box centre rather than clamping each channel, so a
		// rejected history colour keeps its hue instead of turning grey.
		"vec3 ClipToBox( vec3 value, vec3 boxMin, vec3 boxMax ) {\n"
		"\tvec3 center = 0.5 * ( boxMax + boxMin );\n"
		"\tvec3 extents = 0.5 * ( boxMax - boxMin ) + vec3( 0.0001 );\n"
		"\tvec3 offset = value - center;\n"
		"\tvec3 units = abs( offset / extents );\n"
		"\tfloat largest = MaxComponent( units );\n"
		"\treturn largest > 1.0 ? center + offset / largest : value;\n"
		"}\n"
		"bool InsideReactiveRegion( vec2 uv, vec4 region ) {\n"
		"\treturn region.z > region.x && region.w > region.y\n"
		"\t\t&& uv.x >= region.x && uv.y >= region.y\n"
		"\t\t&& uv.x < region.z && uv.y < region.w;\n"
		"}\n"
		"bool ScreenEffectEnabled( float bitValue ) {\n"
		"\treturn mod( floor( ScreenEffects0.x / bitValue ), 2.0 ) > 0.5;\n"
		"}\n"
		"vec3 CurrentViewPosition( vec2 uv, float depth ) {\n"
		"\tvec2 ndc = uv * 2.0 - 1.0;\n"
		"\tfloat viewZ = ViewZFromDepth( depth );\n"
		"\treturn vec3( -viewZ * ( ndc.x + CurrentReconstructInfo.z ) * CurrentReconstructInfo.x,\n"
		"\t\t-viewZ * ( ndc.y + CurrentReconstructInfo.w ) * CurrentReconstructInfo.y, viewZ );\n"
		"}\n"
		"vec2 ProjectCurrentView( vec3 viewPosition ) {\n"
		"\tfloat w = -viewPosition.z;\n"
		"\tif ( w <= 0.00001 ) return vec2( -1000.0 );\n"
		"\tvec2 clipXY = vec2( viewPosition.x / CurrentReconstructInfo.x,\n"
		"\t\tviewPosition.y / CurrentReconstructInfo.y )\n"
		"\t\t+ CurrentReconstructInfo.zw * viewPosition.z;\n"
		"\treturn clipXY / w * 0.5 + 0.5;\n"
		"}\n"
		"vec3 DepthNormal( vec2 uv, vec3 centerPosition ) {\n"
		"\tvec2 dx = vec2( InvSceneSize.x, 0.0 );\n"
		"\tvec2 dy = vec2( 0.0, InvSceneSize.y );\n"
		"\tvec2 leftUV = clamp( uv - dx, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\tvec2 rightUV = clamp( uv + dx, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\tvec2 downUV = clamp( uv - dy, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\tvec2 upUV = clamp( uv + dy, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\tvec3 tangentX = CurrentViewPosition( rightUV, texture2D( DepthBuffer, rightUV ).r )\n"
		"\t\t- CurrentViewPosition( leftUV, texture2D( DepthBuffer, leftUV ).r );\n"
		"\tvec3 tangentY = CurrentViewPosition( upUV, texture2D( DepthBuffer, upUV ).r )\n"
		"\t\t- CurrentViewPosition( downUV, texture2D( DepthBuffer, downUV ).r );\n"
		"\tvec3 normalCross = cross( tangentX, tangentY );\n"
		"\tfloat normalLengthSquared = dot( normalCross, normalCross );\n"
		"\tvec3 normal = normalLengthSquared > 1.0e-12 ? normalCross * inversesqrt( normalLengthSquared ) : vec3( 0.0, 0.0, 1.0 );\n"
		"\tif ( dot( normal, -centerPosition ) < 0.0 ) normal = -normal;\n"
		"\treturn normal;\n"
		"}\n"
		"float Luminance( vec3 color ) { return dot( color, vec3( 0.2126, 0.7152, 0.0722 ) ); }\n"
		"vec3 ApplyScreenSpaceGI( vec3 baseColor, vec2 uv, float depth, vec3 position, vec3 normal ) {\n"
		"\tif ( !ScreenEffectEnabled( 4.0 ) || MotionParams.z < 0.5 || depth >= 0.99999 ) return baseColor;\n"
		"\tvec3 indirect = vec3( 0.0 );\n"
		"\tfloat totalWeight = 0.0;\n"
		"\tfor ( int i = 0; i < 8; ++i ) {\n"
		"\t\tfloat fi = float( i );\n"
		"\t\tfloat angle = fi * 2.39996323;\n"
		"\t\tvec2 offset = vec2( cos( angle ), sin( angle ) ) * ( 2.0 + fi * 1.5 ) * InvSceneSize;\n"
		"\t\tvec2 sampleUV = clamp( uv + offset, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\t\tfloat sampleDepth = texture2D( DepthBuffer, sampleUV ).r;\n"
		"\t\tif ( sampleDepth >= 0.99999 ) continue;\n"
		"\t\tvec3 samplePosition = CurrentViewPosition( sampleUV, sampleDepth );\n"
		"\t\tvec3 delta = samplePosition - position;\n"
		"\t\tfloat deltaLength = length( delta );\n"
		"\t\tif ( deltaLength <= 0.0001 ) continue;\n"
		"\t\tfloat distanceWeight = 1.0 - smoothstep( 0.0, max( 24.0, abs( position.z ) * 0.18 ), deltaLength );\n"
		"\t\tfloat facing = max( dot( normal, delta / deltaLength ), 0.0 );\n"
		"\t\tfloat weight = distanceWeight * ( 0.20 + 0.80 * facing );\n"
		"\t\tindirect += texture2D( Scene, sampleUV ).rgb * weight;\n"
		"\t\ttotalWeight += weight;\n"
		"\t}\n"
		"\tindirect /= max( totalWeight, 0.0001 );\n"
		"\tfloat receive = 0.08 + 0.12 * ( 1.0 - clamp( Luminance( baseColor ), 0.0, 1.0 ) );\n"
		"\treturn baseColor + indirect * ScreenEffects1.w * receive;\n"
		"}\n"
		"vec3 ApplyScreenSpaceReflection( vec3 baseColor, vec2 uv, float depth, vec3 position, vec3 normal ) {\n"
		"\tif ( !ScreenEffectEnabled( 2.0 ) || MotionParams.z < 0.5 || depth >= 0.99999 ) return baseColor;\n"
		"\tvec3 incident = normalize( position );\n"
		"\tvec3 rayDirection = normalize( reflect( incident, normal ) );\n"
		"\tfloat stepCount = clamp( floor( ScreenEffects1.z + 0.5 ), 4.0, 16.0 );\n"
		"\tfloat stepLength = ScreenEffects1.y / stepCount;\n"
		"\tvec3 rayPosition = position + normal * max( 1.0, abs( position.z ) * 0.002 );\n"
		"\tvec3 hitColor = baseColor;\n"
		"\tfloat hitWeight = 0.0;\n"
		"\tfor ( int i = 0; i < 16; ++i ) {\n"
		"\t\tif ( float( i ) >= stepCount ) break;\n"
		"\t\trayPosition += rayDirection * stepLength;\n"
		"\t\tif ( rayPosition.z >= -0.5 ) break;\n"
		"\t\tvec2 rayUV = ProjectCurrentView( rayPosition );\n"
		"\t\tif ( rayUV.x <= 0.0 || rayUV.y <= 0.0 || rayUV.x >= 1.0 || rayUV.y >= 1.0 ) break;\n"
		"\t\tfloat rayDepth = texture2D( DepthBuffer, rayUV ).r;\n"
		"\t\tif ( rayDepth >= 0.99999 ) continue;\n"
		"\t\tfloat sceneZ = ViewZFromDepth( rayDepth );\n"
		"\t\tfloat thickness = max( 4.0, abs( rayPosition.z ) * 0.02 );\n"
		"\t\tfloat crossing = sceneZ - rayPosition.z;\n"
		"\t\tif ( i > 0 && crossing >= 0.0 && crossing < thickness ) {\n"
		"\t\t\tvec2 edge = smoothstep( vec2( 0.0 ), vec2( 0.08 ), rayUV )\n"
		"\t\t\t\t* smoothstep( vec2( 0.0 ), vec2( 0.08 ), vec2( 1.0 ) - rayUV );\n"
		"\t\t\thitColor = texture2D( Scene, rayUV ).rgb;\n"
		"\t\t\thitWeight = edge.x * edge.y;\n"
		"\t\t\tbreak;\n"
		"\t\t}\n"
		"\t}\n"
		"\tfloat facing = clamp( dot( -incident, normal ), 0.0, 1.0 );\n"
		"\tfloat fresnel = 0.04 + 0.96 * pow( 1.0 - facing, 5.0 );\n"
		"\treturn mix( baseColor, hitColor, hitWeight * fresnel * ScreenEffects1.x );\n"
		"}\n"
		"void main() {\n"
		"\tvec2 outputUV = gl_TexCoord[0].st;\n"
		"\tvec2 sceneUV = clamp( outputUV - CurrentJitter * MotionParams.w, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\tfloat centerDepth = texture2D( DepthBuffer, sceneUV ).r;\n"
		// What lies behind the jittered view (a portal sky) was drawn without
		// jitter. Where nothing of this view covers the pixel - cleared depth
		// at both positions and no reactive surface over it - the recentered
		// position would move that backdrop by the jitter, so sample it in place.
		// Without a depth image nothing is known to be backdrop.
		"\tif ( MotionParams.w > 0.5 && MotionParams.z > 0.5 && centerDepth >= 0.99999\n"
		"\t\t\t&& texture2D( DepthBuffer, outputUV ).r >= 0.99999\n"
		"\t\t\t&& ( MotionParams.x < 0.5 || texture2D( VelocityBuffer, sceneUV ).b <= 0.0 ) ) {\n"
		"\t\tsceneUV = outputUV;\n"
		"\t}\n"
		"\tvec4 current = texture2D( Scene, sceneUV );\n"
		"\tif ( ScreenEffects0.x > 0.5 ) {\n"
		"\t\tvec3 centerPosition = centerDepth < 0.99999 ? CurrentViewPosition( sceneUV, centerDepth ) : vec3( 0.0, 0.0, -ScreenEffects0.z );\n"
		"\t\tvec3 centerNormal = centerDepth < 0.99999 ? DepthNormal( sceneUV, centerPosition ) : vec3( 0.0, 0.0, 1.0 );\n"
		"\t\tcurrent.rgb = ApplyScreenSpaceGI( current.rgb, sceneUV, centerDepth, centerPosition, centerNormal );\n"
		"\t\tcurrent.rgb = ApplyScreenSpaceReflection( current.rgb, sceneUV, centerDepth, centerPosition, centerNormal );\n"
		"\t}\n"
		// 3x3 neighbourhood: YCoCg mean/variance for the history clip box, and
		// the nearest depth, whose velocity is used so a moving silhouette
		// carries its own motion onto the background texels around it.
		"\tvec3 moment1 = vec3( 0.0 );\n"
		"\tvec3 moment2 = vec3( 0.0 );\n"
		"\tvec3 sampleMin = vec3( 1.0e20 );\n"
		"\tvec3 sampleMax = vec3( -1.0e20 );\n"
		"\tfloat depthMin = centerDepth;\n"
		"\tfloat depthMax = centerDepth;\n"
		"\tvec2 closestUV = sceneUV;\n"
		"\tfor ( int y = -1; y <= 1; ++y ) {\n"
		"\t\tfor ( int x = -1; x <= 1; ++x ) {\n"
		"\t\t\tvec2 sampleUV = clamp( sceneUV + vec2( float( x ), float( y ) ) * InvSceneSize, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"\t\t\tvec3 sampleColor = ( x == 0 && y == 0 ) ? current.rgb : texture2D( Scene, sampleUV ).rgb;\n"
		"\t\t\tvec3 sampleYCoCg = RGBToYCoCg( sampleColor );\n"
		"\t\t\tmoment1 += sampleYCoCg;\n"
		"\t\t\tmoment2 += sampleYCoCg * sampleYCoCg;\n"
		"\t\t\tsampleMin = min( sampleMin, sampleYCoCg );\n"
		"\t\t\tsampleMax = max( sampleMax, sampleYCoCg );\n"
		"\t\t\tfloat sampleDepth = texture2D( DepthBuffer, sampleUV ).r;\n"
		"\t\t\tif ( sampleDepth < depthMin ) closestUV = sampleUV;\n"
		"\t\t\tdepthMin = min( depthMin, sampleDepth );\n"
		"\t\t\tdepthMax = max( depthMax, sampleDepth );\n"
		"\t\t}\n"
		"\t}\n"
		"\tvec3 mean = moment1 / 9.0;\n"
		"\tvec3 sigma = sqrt( max( moment2 / 9.0 - mean * mean, vec3( 0.0 ) ) );\n"
		// One low-resolution frame under-samples what the history has built up
		// per output pixel, so the box widens with the upscale factor (it stays
		// inside the sample range): a tight box pulled every accumulated edge
		// toward wherever this frame's aliased edge happened to fall.
		"\tfloat clipSigma = 1.25 * clamp( OutputSize.x * InvSceneSize.x, 1.0, 3.0 );\n"
		"\tvec3 neighborhoodMin = max( mean - sigma * clipSigma, sampleMin );\n"
		"\tvec3 neighborhoodMax = min( mean + sigma * clipSigma, sampleMax );\n"
		// Dilate only toward a moving object: a still occluder's edge must not
		// pin the moving background beside it.
		"\tvec4 closestVelocity = MotionParams.x > 0.5 ? texture2D( VelocityBuffer, closestUV ) : vec4( 0.0 );\n"
		"\tvec4 centerVelocity = MotionParams.x > 0.5 ? texture2D( VelocityBuffer, sceneUV ) : vec4( 0.0 );\n"
		"\tvec4 objectVelocity = closestVelocity.a > 0.5 ? closestVelocity : centerVelocity;\n"
		"\tfloat reactiveMask = max( closestVelocity.b, centerVelocity.b );\n"
		"\tbool objectValid = objectVelocity.a > 0.5;\n"
		"\tbool cameraValid = MotionParams.y > 0.5 && MotionParams.z > 0.5;\n"
		// PreviousProjectInfo carries the previous camera aligned to this
		// frame's jitter, so the reprojection of a scene texel is that texel
		// plus its motion; the history itself lives on the unjittered output.
		"\tvec2 previousUV = cameraValid ? outputUV + ( CameraPreviousUV( sceneUV, depthMin ) - sceneUV ) : outputUV;\n"
		"\tif ( objectValid ) previousUV = outputUV - objectVelocity.xy * InvSceneSize;\n"
		"\tbool inside = previousUV.x >= 0.0 && previousUV.y >= 0.0 && previousUV.x <= 1.0 && previousUV.y <= 1.0;\n"
		"\tbool historyUsable = TemporalParams.z > 0.5 && inside && ( objectValid || cameraValid );\n"
		"\tvec3 historyRaw = historyUsable ? SampleHistory( previousUV ) : current.rgb;\n"
		"\tvec3 historyClamped = YCoCgToRGB( ClipToBox( RGBToYCoCg( historyRaw ), neighborhoodMin, neighborhoodMax ) );\n"
		"\tvec2 velocityPixels = ( outputUV - previousUV ) * OutputSize;\n"
		"\tfloat speed = length( velocityPixels );\n"
		// Depth edges only disocclude while something moves; a still edge is
		// exactly where accumulated history anti-aliases.
		"\tfloat depthReactive = MotionParams.z > 0.5\n"
		"\t\t? smoothstep( 0.001, 0.02, depthMax - depthMin ) * smoothstep( 0.5, 4.0, speed ) * 0.5 : 0.0;\n"
		"\tfloat packetReactive = ( InsideReactiveRegion( outputUV, ReactiveRegion0 )\n"
		"\t\t|| InsideReactiveRegion( outputUV, ReactiveRegion1 ) ) ? 1.0 : 0.0;\n"
		"\tfloat reactive = clamp( max( max( reactiveMask * TemporalParams.y, packetReactive ), depthReactive ), 0.0, 1.0 );\n"
		// A full mask (no previous clip position, a newly visible surface, a
		// subview) owns no history at all, whatever the reactive scale.
		"\tif ( !historyUsable || reactiveMask >= 0.999 ) reactive = 1.0;\n"
		// Where history is rejected the current frame shows through. Its raw
		// samples sit at this frame's jittered positions, which reads as the
		// surface shaking; take the recentered frame for that share instead.
		"\tif ( MotionParams.w < 0.5 && reactive > 0.0 && ScreenEffects0.x < 0.5 ) {\n"
		"\t\tvec3 steady = texture2D( Scene, clamp( outputUV - CurrentJitter, vec2( 0.0 ), vec2( 1.0 ) ) ).rgb;\n"
		"\t\tcurrent.rgb = mix( current.rgb, steady, reactive );\n"
		"\t}\n"
		// Fast motion keeps less history: it cannot be anti-aliased anyway,
		// and every reprojection resamples it.
		"\tfloat feedback = TemporalParams.x * ( 1.0 - 0.3 * smoothstep( 16.0, 96.0, speed ) );\n"
		// A pixel at rest keeps integrating: it takes half the usual share of
		// each new frame, and less again when upscaling, where one frame holds
		// only a fraction of the output samples. That shrinks the ripple each
		// jittered sample leaves on a still edge; nothing at rest can ghost,
		// and any motion returns to the base feedback.
		"\tfloat sceneShare = min( 1.0, 1.0 / ( OutputSize.x * InvSceneSize.x ) );\n"
		"\tfeedback += ( 1.0 - feedback ) * feedback * ( 1.0 - 0.5 * sceneShare ) * ( 1.0 - smoothstep( 0.05, 0.5, speed ) );\n"
		"\tfloat historyWeight = historyUsable ? feedback * ( 1.0 - reactive ) : 0.0;\n"
		// Luminance-weighted blend: one bright jittered sample cannot flicker.
		"\tfloat currentWeight = ( 1.0 - historyWeight ) / ( 1.0 + Luma( current.rgb ) );\n"
		"\tfloat historyBlend = historyWeight / ( 1.0 + Luma( historyClamped ) );\n"
		"\tvec3 resolved = ( current.rgb * currentWeight + historyClamped * historyBlend )\n"
		"\t\t/ max( currentWeight + historyBlend, 0.0001 );\n"
		"\tif ( TemporalParams.w > 0.5 && TemporalParams.w < 1.5 ) {\n"
		"\t\tfloat magnitude = clamp( length( velocityPixels ) / 32.0, 0.0, 1.0 );\n"
		"\t\tvec2 direction = clamp( velocityPixels / 32.0, vec2( -1.0 ), vec2( 1.0 ) );\n"
		"\t\tresolved = vec3( direction * 0.5 + 0.5, 1.0 ) * magnitude;\n"
		"\t} else if ( TemporalParams.w > 1.5 && TemporalParams.w < 2.5 ) {\n"
		"\t\tresolved = vec3( reactive, reactive * 0.25, 0.0 );\n"
		"\t} else if ( TemporalParams.w > 2.5 ) {\n"
		"\t\tresolved = vec3( historyWeight );\n"
		"\t}\n"
		"\tif ( PreserveFarDepth > 0.5 && centerDepth >= 0.99999 ) discard;\n"
		"\tgl_FragColor = vec4( resolved, current.a );\n"
		"}\n";

	GLhandleARB vertexShader = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	GLhandleARB fragmentShader = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	if ( vertexShader == 0 || fragmentShader == 0 ) {
		if ( vertexShader != 0 ) glDeleteObjectARB( vertexShader );
		if ( fragmentShader != 0 ) glDeleteObjectARB( fragmentShader );
		return false;
	}

	const GLcharARB *vertexSourceARB = reinterpret_cast<const GLcharARB *>( vertexSource );
	const GLcharARB *fragmentSourceARB = reinterpret_cast<const GLcharARB *>( fragmentSource );
	glShaderSourceARB( vertexShader, 1, &vertexSourceARB, NULL );
	glShaderSourceARB( fragmentShader, 1, &fragmentSourceARB, NULL );
	glCompileShaderARB( vertexShader );
	glCompileShaderARB( fragmentShader );

	GLint status = GL_FALSE;
	glGetObjectParameterivARB( vertexShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( vertexShader, "vertex shader compile", "builtin/temporal_resolve" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}
	glGetObjectParameterivARB( fragmentShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( fragmentShader, "fragment shader compile", "builtin/temporal_resolve" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	GLhandleARB programObject = glCreateProgramObjectARB();
	if ( programObject == 0 ) {
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}
	glAttachObjectARB( programObject, vertexShader );
	glAttachObjectARB( programObject, fragmentShader );
	glLinkProgramARB( programObject );
	glGetObjectParameterivARB( programObject, GL_OBJECT_LINK_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( programObject, "program link", "builtin/temporal_resolve" );
		glDetachObjectARB( programObject, vertexShader );
		glDetachObjectARB( programObject, fragmentShader );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		glDeleteObjectARB( programObject );
		return false;
	}

	static const char *uniformNames[RB_TEMPORAL_UNIFORM_COUNT] = {
		"Scene", "DepthBuffer", "History", "VelocityBuffer", "InvSceneSize",
		"OutputSize", "CurrentReconstructInfo", "PreviousProjectInfo", "DepthProjection",
		"CurrentViewOrigin", "CurrentViewAxis0", "CurrentViewAxis1", "CurrentViewAxis2",
		"PreviousViewOrigin", "PreviousViewAxis0", "PreviousViewAxis1", "PreviousViewAxis2",
		"CurrentJitter", "TemporalParams", "MotionParams",
		"ReactiveRegion0", "ReactiveRegion1", "ScreenEffects0",
		"ScreenEffects1", "PreserveFarDepth"
	};
	for ( int i = 0; i < RB_TEMPORAL_UNIFORM_COUNT; i++ ) {
		rbTemporalResolveUniforms[i] = glGetUniformLocationARB( programObject, uniformNames[i] );
		if ( rbTemporalResolveUniforms[i] < 0 ) {
			common->Warning( "builtin temporal resolve is missing uniform '%s'", uniformNames[i] );
			glDetachObjectARB( programObject, vertexShader );
			glDetachObjectARB( programObject, fragmentShader );
			glDeleteObjectARB( vertexShader );
			glDeleteObjectARB( fragmentShader );
			glDeleteObjectARB( programObject );
			for ( int j = 0; j < RB_TEMPORAL_UNIFORM_COUNT; j++ ) rbTemporalResolveUniforms[j] = -1;
			return false;
		}
	}

	rbTemporalResolveProgram = programObject;
	rbTemporalResolveVertexShader = vertexShader;
	rbTemporalResolveFragmentShader = fragmentShader;
	rbTemporalResolveGeneration = tr.glContextGeneration;
	common->Printf( "Loaded internal GLSL program 'builtin/temporal_resolve'\n" );
	return true;
}

static void RB_FreeSceneDepthAwarePresentProgram( void ) {
	const bool canDeleteObjects = glConfig.isInitialized && rbSceneDepthAwarePresentGeneration == tr.glContextGeneration;
	if ( rbSceneDepthAwarePresentProgram != 0 && canDeleteObjects ) {
		if ( rbSceneDepthAwarePresentVertexShader != 0 ) {
			glDetachObjectARB( rbSceneDepthAwarePresentProgram, rbSceneDepthAwarePresentVertexShader );
		}
		if ( rbSceneDepthAwarePresentFragmentShader != 0 ) {
			glDetachObjectARB( rbSceneDepthAwarePresentProgram, rbSceneDepthAwarePresentFragmentShader );
		}
		glDeleteObjectARB( rbSceneDepthAwarePresentProgram );
	}
	if ( rbSceneDepthAwarePresentVertexShader != 0 && canDeleteObjects ) {
		glDeleteObjectARB( rbSceneDepthAwarePresentVertexShader );
	}
	if ( rbSceneDepthAwarePresentFragmentShader != 0 && canDeleteObjects ) {
		glDeleteObjectARB( rbSceneDepthAwarePresentFragmentShader );
	}
	rbSceneDepthAwarePresentProgram = 0;
	rbSceneDepthAwarePresentVertexShader = 0;
	rbSceneDepthAwarePresentFragmentShader = 0;
	rbSceneDepthAwarePresentGeneration = -1;
	rbSceneDepthAwarePresentSceneLocation = -1;
	rbSceneDepthAwarePresentDepthLocation = -1;
	rbSceneDepthAwarePresentUVOffsetLocation = -1;
	rbSceneDepthAwarePresentParamsLocation = -1;
}

static bool RB_EnsureSceneDepthAwarePresentProgram( void ) {
	if ( !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	if ( rbSceneDepthAwarePresentProgram != 0 && rbSceneDepthAwarePresentGeneration == tr.glContextGeneration ) {
		return true;
	}

	RB_FreeSceneDepthAwarePresentProgram();

	static const char *vertexSource =
		"void main() {\n"
		"	gl_Position = ftransform();\n"
		"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
		"}\n";
	// PresentParams: x = contrast-adaptive sharpening (0 = off), y = keep the
	// far-depth (portal sky) pixels already in the target, zw = 1 / extent.
	static const char *fragmentSource =
		"uniform sampler2D Scene;\n"
		"uniform sampler2D DepthBuffer;\n"
		"uniform vec2 UVOffset;\n"
		"uniform vec4 PresentParams;\n"
		"void main() {\n"
		"	vec2 uv = clamp( gl_TexCoord[0].st - UVOffset, vec2( 0.0 ), vec2( 1.0 ) );\n"
		"	if ( PresentParams.y > 0.5 && texture2D( DepthBuffer, uv ).r >= 0.99999 ) {\n"
		"		discard;\n"
		"	}\n"
		"	vec4 center = texture2D( Scene, uv );\n"
		"	if ( PresentParams.x > 0.0 ) {\n"
		// AMD CAS, cross pattern: sharpen less where the neighbourhood is
		// already near black or white, so edges do not ring.
		"		vec3 north = texture2D( Scene, uv + vec2( 0.0, PresentParams.w ) ).rgb;\n"
		"		vec3 south = texture2D( Scene, uv - vec2( 0.0, PresentParams.w ) ).rgb;\n"
		"		vec3 east = texture2D( Scene, uv + vec2( PresentParams.z, 0.0 ) ).rgb;\n"
		"		vec3 west = texture2D( Scene, uv - vec2( PresentParams.z, 0.0 ) ).rgb;\n"
		"		vec3 lowest = min( center.rgb, min( min( north, south ), min( east, west ) ) );\n"
		"		vec3 highest = max( center.rgb, max( max( north, south ), max( east, west ) ) );\n"
		"		vec3 amount = sqrt( clamp( min( lowest, 2.0 - highest ) / max( highest, vec3( 0.0001 ) ), 0.0, 1.0 ) );\n"
		"		vec3 weight = amount * ( -1.0 / mix( 8.0, 5.0, PresentParams.x ) );\n"
		"		center.rgb = max( ( center.rgb + ( north + south + east + west ) * weight ) / ( 1.0 + 4.0 * weight ), vec3( 0.0 ) );\n"
		"	}\n"
		"	gl_FragColor = center;\n"
		"}\n";

	GLhandleARB vertexShader = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	GLhandleARB fragmentShader = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	if ( vertexShader == 0 || fragmentShader == 0 ) {
		if ( vertexShader != 0 ) {
			glDeleteObjectARB( vertexShader );
		}
		if ( fragmentShader != 0 ) {
			glDeleteObjectARB( fragmentShader );
		}
		return false;
	}

	const GLcharARB *vertexSourceARB = (const GLcharARB *)vertexSource;
	const GLcharARB *fragmentSourceARB = (const GLcharARB *)fragmentSource;
	glShaderSourceARB( vertexShader, 1, &vertexSourceARB, NULL );
	glShaderSourceARB( fragmentShader, 1, &fragmentSourceARB, NULL );
	glCompileShaderARB( vertexShader );
	glCompileShaderARB( fragmentShader );

	GLint status = GL_FALSE;
	glGetObjectParameterivARB( vertexShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( vertexShader, "vertex shader compile", "scene depth-aware present" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}
	glGetObjectParameterivARB( fragmentShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( fragmentShader, "fragment shader compile", "scene depth-aware present" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	GLhandleARB programObject = glCreateProgramObjectARB();
	if ( programObject == 0 ) {
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}
	glAttachObjectARB( programObject, vertexShader );
	glAttachObjectARB( programObject, fragmentShader );
	glLinkProgramARB( programObject );

	glGetObjectParameterivARB( programObject, GL_OBJECT_LINK_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( programObject, "program link", "scene depth-aware present" );
		glDetachObjectARB( programObject, vertexShader );
		glDetachObjectARB( programObject, fragmentShader );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		glDeleteObjectARB( programObject );
		return false;
	}

	rbSceneDepthAwarePresentProgram = programObject;
	rbSceneDepthAwarePresentVertexShader = vertexShader;
	rbSceneDepthAwarePresentFragmentShader = fragmentShader;
	rbSceneDepthAwarePresentGeneration = tr.glContextGeneration;
	rbSceneDepthAwarePresentSceneLocation = glGetUniformLocationARB( programObject, "Scene" );
	rbSceneDepthAwarePresentDepthLocation = glGetUniformLocationARB( programObject, "DepthBuffer" );
	rbSceneDepthAwarePresentUVOffsetLocation = glGetUniformLocationARB( programObject, "UVOffset" );
	rbSceneDepthAwarePresentParamsLocation = glGetUniformLocationARB( programObject, "PresentParams" );

	if ( rbSceneDepthAwarePresentSceneLocation < 0 || rbSceneDepthAwarePresentDepthLocation < 0
			|| rbSceneDepthAwarePresentUVOffsetLocation < 0 || rbSceneDepthAwarePresentParamsLocation < 0 ) {
		common->Warning( "scene depth-aware present shader is missing required sampler uniforms" );
		RB_FreeSceneDepthAwarePresentProgram();
		return false;
	}

	return true;
}

static bool RB_BindSceneScaleSharpenProgram( int sourceWidth, int sourceHeight,
	int textureWidth, int textureHeight );
static void RB_DrawFullscreenPostProcessQuadOffsetScaled( int viewportWidth,
	int viewportHeight, int textureWidth, int textureHeight,
	float offsetX, float offsetY );

// r_resolutionScaleMode values with their own upscale; 0 crops and 1 is the
// plain bilinear upscale every presenter falls back to.
static const int RB_RESOLUTION_SCALE_MODE_SHARPEN = 2;
static const int RB_RESOLUTION_SCALE_MODE_NEAREST = 3;

// Mode 3 points the 2D texture bound to the active unit at its nearest texel
// for one upscale draw, then puts its min/mag filters back. The image's own
// filter never changes, so every later bind samples exactly as before.
static void RB_BeginNearestUpscale( GLint restoreFilters[2] ) {
	restoreFilters[0] = GL_LINEAR;
	restoreFilters[1] = GL_LINEAR;
	glGetTexParameteriv( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &restoreFilters[0] );
	glGetTexParameteriv( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &restoreFilters[1] );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
}

static void RB_EndNearestUpscale( const GLint restoreFilters[2] ) {
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, restoreFilters[0] );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, restoreFilters[1] );
}

static void RB_PresentSceneRenderTargetToBackBuffer( const rbSceneScaleState_t &scaleState ) {
	if ( !RB_IsSceneRenderTexture( backEnd.renderTexture ) || backEnd.viewDef == NULL ) {
		return;
	}

	// Scene coordinate mutations are restored before any temporal/reactive
	// policy is built. Preserve the actual offscreen source extent explicitly
	// for the legacy spatial presenter instead of reading the restored viewport.
	const int sourceViewportWidth = scaleState.active ? scaleState.scaledWidth
		: backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int sourceViewportHeight = scaleState.active ? scaleState.scaledHeight
		: backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	const idScreenRect targetViewport = scaleState.active ? scaleState.nativeViewport : backEnd.viewDef->viewport;
	const idScreenRect targetScissor = scaleState.active ? scaleState.nativeScissor : backEnd.viewDef->scissor;
	const int targetViewportWidth = targetViewport.x2 - targetViewport.x1 + 1;
	const int targetViewportHeight = targetViewport.y2 - targetViewport.y1 + 1;
	if ( sourceViewportWidth <= 0 || sourceViewportHeight <= 0 || targetViewportWidth <= 0 || targetViewportHeight <= 0 ) {
		return;
	}

	idImage *presentImage = NULL;
	idImage *copyImage = globalImages->currentRenderImage;
	idImage *sceneColorImage = backEnd.renderTexture->GetNumColorImages() > 0
		? backEnd.renderTexture->GetColorImage( 0 )
		: NULL;

	const bool canPresentSceneColorDirectly =
		sceneColorImage != NULL &&
		sceneColorImage->GetOpts().numMSAASamples <= 1 &&
		backEnd.viewDef->viewport.x1 == 0 &&
		backEnd.viewDef->viewport.y1 == 0;

	if ( canPresentSceneColorDirectly ) {
		presentImage = sceneColorImage;
	} else if ( copyImage != NULL ) {
		RB_CaptureCurrentRenderImage( sourceViewportWidth, sourceViewportHeight );
		presentImage = copyImage;
	}

	if ( presentImage == NULL ) {
		return;
	}

	const int textureWidth = presentImage->GetOpts().width;
	const int textureHeight = presentImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}

	bool preserveFarDepth = RB_ShouldPreserveSceneRenderTargetFarDepth( backEnd.viewDef );
	idImage *presentDepthImage = NULL;
	if ( preserveFarDepth && globalImages != NULL && RB_EnsureSceneDepthAwarePresentProgram() ) {
		if ( rbSceneRenderTargetPreserveDepthFrame == backEnd.frameCount
			&& rbSceneRenderTargetPreserveDepthTarget == R_GetDefaultRenderTarget()
			&& rbSceneRenderTargetPreserveDepthWidth == sourceViewportWidth
			&& rbSceneRenderTargetPreserveDepthHeight == sourceViewportHeight
			&& rbSceneRenderTargetPreserveDepthImage != NULL ) {
			presentDepthImage = rbSceneRenderTargetPreserveDepthImage;
		} else {
			presentDepthImage = globalImages->currentDepthImage;
		}
		if ( presentDepthImage != NULL && presentDepthImage == globalImages->currentDepthImage ) {
			RB_CaptureCurrentDepthImage( sourceViewportWidth, sourceViewportHeight );
		}
		if ( presentDepthImage != NULL ) {
			const int depthTextureWidth = presentDepthImage->GetOpts().width;
			const int depthTextureHeight = presentDepthImage->GetOpts().height;
			if ( depthTextureWidth <= 0 || depthTextureHeight <= 0 ) {
				presentDepthImage = NULL;
			}
		}
	} else {
		preserveFarDepth = false;
	}
	preserveFarDepth = preserveFarDepth && presentDepthImage != NULL;

	idRenderTexture::BindNull();
	backEnd.renderTexture = NULL;
	R_SetDefaultDrawAndReadBuffers();
	glViewport(
		tr.viewportOffset[0] + targetViewport.x1,
		tr.viewportOffset[1] + targetViewport.y1,
		targetViewportWidth,
		targetViewportHeight );
	glScissor(
		tr.viewportOffset[0] + targetViewport.x1 + targetScissor.x1,
		tr.viewportOffset[1] + targetViewport.y1 + targetScissor.y1,
		targetScissor.x2 - targetScissor.x1 + 1,
		targetScissor.y2 - targetScissor.y1 + 1 );
	backEnd.currentScissor = targetScissor;

	RB_BeginFullscreenPostProcessPass(
		tr.viewportOffset[0] + targetViewport.x1 + targetScissor.x1,
		tr.viewportOffset[1] + targetViewport.y1 + targetScissor.y1,
		targetScissor.x2 - targetScissor.x1 + 1,
		targetScissor.y2 - targetScissor.y1 + 1 );
	GL_SelectTexture( 0 );
	presentImage->Bind();
	GL_TexEnv( GL_MODULATE );

	RB_SetFramebufferSRGBEnabled( true );
	const bool scaleSharpenBound = !preserveFarDepth && scaleState.active
		&& scaleState.effectivePercent < RB_SCREEN_FRACTION_NATIVE
		&& RB_BindSceneScaleSharpenProgram( sourceViewportWidth,
			sourceViewportHeight, textureWidth, textureHeight );
	// a filter, not a program, so it also holds for the depth-aware present
	const bool scaleNearest = scaleState.active
		&& scaleState.effectivePercent < RB_SCREEN_FRACTION_NATIVE
		&& idMath::ClampInt( 0, 3, r_resolutionScaleMode.GetInteger() ) == RB_RESOLUTION_SCALE_MODE_NEAREST;
	GLint nearestRestore[2] = { GL_LINEAR, GL_LINEAR };
	if ( scaleNearest ) {
		RB_BeginNearestUpscale( nearestRestore );
	}
	if ( preserveFarDepth ) {
		GL_SelectTexture( 1 );
		presentDepthImage->Bind();
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
		GL_SelectTexture( 0 );
		glUseProgramObjectARB( rbSceneDepthAwarePresentProgram );
		glUniform1iARB( rbSceneDepthAwarePresentSceneLocation, 0 );
		glUniform1iARB( rbSceneDepthAwarePresentDepthLocation, 1 );
		const GLfloat presentParams[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
		glUniform4fvARB( rbSceneDepthAwarePresentParamsLocation, 1, presentParams );
		const GLfloat uvOffset[2] = {
			R_TemporalPresentation_TemporalAARequested()
				? backEnd.viewDef->temporalJitterPixels.x / static_cast<GLfloat>( Max( 1, targetViewportWidth ) ) : 0.0f,
			R_TemporalPresentation_TemporalAARequested()
				? backEnd.viewDef->temporalJitterPixels.y / static_cast<GLfloat>( Max( 1, targetViewportHeight ) ) : 0.0f
		};
		glUniform2fvARB( rbSceneDepthAwarePresentUVOffsetLocation, 1, uvOffset );
	}
	if ( !preserveFarDepth && R_TemporalPresentation_TemporalAARequested()
			&& backEnd.viewDef->temporalJitterEnabled ) {
		RB_DrawFullscreenPostProcessQuadOffsetScaled(
			sourceViewportWidth, sourceViewportHeight, textureWidth, textureHeight,
			backEnd.viewDef->temporalJitterPixels.x / static_cast<float>( Max( 1, targetViewportWidth ) ),
			backEnd.viewDef->temporalJitterPixels.y / static_cast<float>( Max( 1, targetViewportHeight ) ) );
	} else {
		RB_DrawFullscreenPostProcessQuad( sourceViewportWidth, sourceViewportHeight, textureWidth, textureHeight );
	}
	if ( scaleNearest ) {
		RB_EndNearestUpscale( nearestRestore );
	}
	if ( preserveFarDepth || scaleSharpenBound ) {
		glUseProgramObjectARB( 0 );
	}
	if ( preserveFarDepth ) {
		GL_SelectTexture( 1 );
		globalImages->BindNull();
		GL_SelectTexture( 0 );
	}
	RB_SetFramebufferSRGBEnabled( false );

	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
}

enum rbResolutionScaleUniformIndex_t {
	RB_RES_SCALE_UNIFORM_INV_TEX_SIZE = 0,
	RB_RES_SCALE_UNIFORM_INV_LOW_RES_SIZE,
	RB_RES_SCALE_UNIFORM_SHARPEN_AMOUNT,
	RB_RES_SCALE_UNIFORM_COUNT
};

static newShaderStage_t rbResolutionScaleStage;
static bool rbResolutionScaleStageInitialized = false;

static void RB_InitResolutionScaleStage( void ) {
	if ( rbResolutionScaleStageInitialized ) {
		return;
	}

	memset( &rbResolutionScaleStage, 0, sizeof( rbResolutionScaleStage ) );
	rbResolutionScaleStage.glslProgram = true;
	idStr::Copynz( rbResolutionScaleStage.glslProgramName, "resolutionscale.fs", sizeof( rbResolutionScaleStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_RES_SCALE_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "invLowResSize", 2 },
		{ "sharpenAmount", 1 }
	};

	rbResolutionScaleStage.numShaderParms = RB_RES_SCALE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_RES_SCALE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbResolutionScaleStage.shaderParmNames[i], uniforms[i].name, sizeof( rbResolutionScaleStage.shaderParmNames[i] ) );
		rbResolutionScaleStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbResolutionScaleStage.numShaderTextures = 1;
	idStr::Copynz( rbResolutionScaleStage.shaderTextureNames[0], "Scene", sizeof( rbResolutionScaleStage.shaderTextureNames[0] ) );

	rbResolutionScaleStageInitialized = true;
}

// Binds glprogs/resolutionscale.fs for a sourceWidth x sourceHeight scene held
// in a textureWidth x textureHeight texture on unit 0.
static bool RB_BindResolutionScaleProgram( int sourceWidth, int sourceHeight,
		int textureWidth, int textureHeight, float sharpness ) {
	if ( !glConfig.GLSLProgramAvailable || sourceWidth <= 0
			|| sourceHeight <= 0 || textureWidth <= 0 || textureHeight <= 0 ) {
		return false;
	}

	RB_InitResolutionScaleStage();
	if ( !R_ValidateGLSLProgram( &rbResolutionScaleStage ) ) {
		return false;
	}

	glUseProgramObjectARB( (GLhandleARB)rbResolutionScaleStage.glslProgramObject );
	const int sceneLocation = rbResolutionScaleStage.shaderTextureLocations[0];
	if ( sceneLocation >= 0 ) {
		glUniform1iARB( sceneLocation, 0 );
	}
	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( textureWidth ),
		1.0f / static_cast<GLfloat>( textureHeight )
	};
	const GLfloat invLowResSize[2] = {
		1.0f / static_cast<GLfloat>( sourceWidth ),
		1.0f / static_cast<GLfloat>( sourceHeight )
	};
	const GLfloat sharpenAmount = idMath::ClampFloat( 0.0f, 1.5f, sharpness );
	if ( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_INV_LOW_RES_SIZE] >= 0 ) {
		glUniform2fvARB( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_INV_LOW_RES_SIZE], 1, invLowResSize );
	}
	if ( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_SHARPEN_AMOUNT] >= 0 ) {
		glUniform1fARB( rbResolutionScaleStage.shaderParmLocations[RB_RES_SCALE_UNIFORM_SHARPEN_AMOUNT], sharpenAmount );
	}
	return true;
}

static bool RB_BindSceneScaleSharpenProgram( int sourceWidth, int sourceHeight,
		int textureWidth, int textureHeight ) {
	if ( idMath::ClampInt( 0, 3, r_resolutionScaleMode.GetInteger() ) != RB_RESOLUTION_SCALE_MODE_SHARPEN ) {
		return false;
	}
	return RB_BindResolutionScaleProgram( sourceWidth, sourceHeight,
		textureWidth, textureHeight, r_resolutionScaleSharpness.GetFloat() );
}

static idImage *RB_TemporalColorImage( const idRenderTexture *target ) {
	if ( target == NULL || target->GetNumColorImages() <= 0 ) {
		return NULL;
	}
	return target->GetColorImage( 0 );
}

static bool RB_TemporalColorTargetMatches( const idRenderTexture *target,
		int width, int height ) {
	idImage *image = RB_TemporalColorImage( target );
	return image != NULL && target->GetWidth() == width && target->GetHeight() == height
		&& image->GetOpts().width == width && image->GetOpts().height == height
		&& image->GetOpts().numMSAASamples <= 1;
}

static void RB_DrawFullscreenPostProcessQuadOffsetUV( float offsetX, float offsetY ) {
	const float minS = idMath::ClampFloat( 0.0f, 1.0f, -offsetX );
	const float minT = idMath::ClampFloat( 0.0f, 1.0f, -offsetY );
	const float maxS = idMath::ClampFloat( 0.0f, 1.0f, 1.0f - offsetX );
	const float maxT = idMath::ClampFloat( 0.0f, 1.0f, 1.0f - offsetY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBegin( GL_QUADS );
	glTexCoord2f( minS, minT ); glVertex2f( 0.0f, 0.0f );
	glTexCoord2f( minS, maxT ); glVertex2f( 0.0f, 1.0f );
	glTexCoord2f( maxS, maxT ); glVertex2f( 1.0f, 1.0f );
	glTexCoord2f( maxS, minT ); glVertex2f( 1.0f, 0.0f );
	glEnd();
}

static void RB_DrawFullscreenPostProcessQuadOffsetScaled( int viewportWidth,
		int viewportHeight, int textureWidth, int textureHeight,
		float offsetX, float offsetY ) {
	const float maxS = static_cast<float>( viewportWidth ) / static_cast<float>( Max( 1, textureWidth ) );
	const float maxT = static_cast<float>( viewportHeight ) / static_cast<float>( Max( 1, textureHeight ) );
	const float minS = idMath::ClampFloat( 0.0f, maxS, -offsetX * maxS );
	const float minT = idMath::ClampFloat( 0.0f, maxT, -offsetY * maxT );
	const float endS = idMath::ClampFloat( 0.0f, maxS, maxS - offsetX * maxS );
	const float endT = idMath::ClampFloat( 0.0f, maxT, maxT - offsetY * maxT );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBegin( GL_QUADS );
	glTexCoord2f( minS, minT ); glVertex2f( 0.0f, 0.0f );
	glTexCoord2f( minS, endT ); glVertex2f( 0.0f, 1.0f );
	glTexCoord2f( endS, endT ); glVertex2f( 1.0f, 1.0f );
	glTexCoord2f( endS, minT ); glVertex2f( 1.0f, 0.0f );
	glEnd();
}

static bool RB_BindTemporalDestination( idRenderTexture *target, int width, int height ) {
	if ( width <= 0 || height <= 0 ) {
		return false;
	}
	if ( target != NULL ) {
		if ( !target->MakeCurrent() ) {
			return false;
		}
		backEnd.renderTexture = target;
	} else {
		idRenderTexture::BindNull();
		backEnd.renderTexture = NULL;
		R_SetDefaultDrawAndReadBuffers();
	}
	backEnd.feedbackRenderTexture = NULL;
	glViewport( 0, 0, width, height );
	glScissor( 0, 0, width, height );
	backEnd.currentScissor.x1 = 0;
	backEnd.currentScissor.y1 = 0;
	backEnd.currentScissor.x2 = width - 1;
	backEnd.currentScissor.y2 = height - 1;
	return true;
}

static bool RB_PresentTemporalSpatialFallback( idImage *sceneImage,
		int outputWidth, int outputHeight, const idVec2 &jitterPixels,
		idImage *depthImage = NULL, bool preserveFarDepth = false,
		float sharpness = 0.0f ) {
	if ( sceneImage == NULL || !RB_BindTemporalDestination( NULL, outputWidth, outputHeight ) ) {
		return false;
	}

	const bool discardFar = preserveFarDepth && depthImage != NULL;
	const bool programPresent = ( discardFar || sharpness > 0.0f )
		&& RB_EnsureSceneDepthAwarePresentProgram();
	const bool depthAware = discardFar && programPresent;
	RB_BeginFullscreenPostProcessPass( 0, 0, outputWidth, outputHeight );
	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_TexEnv( GL_MODULATE );
	if ( programPresent ) {
		if ( depthAware ) {
			GL_SelectTexture( 1 );
			depthImage->Bind();
			glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
			glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
			GL_SelectTexture( 0 );
		}
		glUseProgramObjectARB( rbSceneDepthAwarePresentProgram );
		glUniform1iARB( rbSceneDepthAwarePresentSceneLocation, 0 );
		glUniform1iARB( rbSceneDepthAwarePresentDepthLocation, 1 );
		const GLfloat uvOffset[2] = {
			jitterPixels.x / static_cast<GLfloat>( Max( 1, outputWidth ) ),
			jitterPixels.y / static_cast<GLfloat>( Max( 1, outputHeight ) )
		};
		glUniform2fvARB( rbSceneDepthAwarePresentUVOffsetLocation, 1, uvOffset );
		const GLfloat presentParams[4] = {
			idMath::ClampFloat( 0.0f, 1.0f, sharpness ),
			depthAware ? 1.0f : 0.0f,
			1.0f / static_cast<GLfloat>( Max( 1, sceneImage->GetUploadWidth() ) ),
			1.0f / static_cast<GLfloat>( Max( 1, sceneImage->GetUploadHeight() ) )
		};
		glUniform4fvARB( rbSceneDepthAwarePresentParamsLocation, 1, presentParams );
	}
	RB_SetFramebufferSRGBEnabled( true );
	if ( programPresent ) {
		RB_DrawFullscreenPostProcessQuadUnitUV();
	} else {
		RB_DrawFullscreenPostProcessQuadOffsetUV(
			jitterPixels.x / static_cast<float>( Max( 1, outputWidth ) ),
			jitterPixels.y / static_cast<float>( Max( 1, outputHeight ) ) );
	}
	RB_SetFramebufferSRGBEnabled( false );
	if ( programPresent ) {
		glUseProgramObjectARB( 0 );
		GL_SelectTexture( 1 );
		globalImages->BindNull();
		GL_SelectTexture( 0 );
	}
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
	backEnd.currentRenderCopied = false;
	return true;
}

/*
====================
RB_PresentScaledScene

RC_PRESENT_SCALED_SCENE: the game's finished below-native scene, drawn over the
whole native back buffer before the HUD and menus. Mode 2 runs
glprogs/resolutionscale.fs, the same bilinear reconstruction and 3x3 unsharp
mask as the renderer's own scene target; mode 3 samples the nearest scene
texel. A sharpen program that will not bind leaves the plain bilinear upscale.
====================
*/
bool RB_PresentScaledScene( const presentScaledSceneCommand_t &command ) {
	idImage *sceneImage = RB_TemporalColorImage( command.sceneColorTarget );
	if ( sceneImage == NULL || command.sceneWidth <= 0 || command.sceneHeight <= 0
			|| sceneImage->GetOpts().numMSAASamples > 1
			|| sceneImage->GetOpts().width < command.sceneWidth
			|| sceneImage->GetOpts().height < command.sceneHeight
			|| !RB_BindTemporalDestination( NULL, command.outputWidth, command.outputHeight ) ) {
		return false;
	}

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	RB_BeginFullscreenPostProcessPass( 0, 0, command.outputWidth, command.outputHeight );
	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_TexEnv( GL_MODULATE );
	RB_SetFramebufferSRGBEnabled( true );
	const bool sharpenBound = command.mode == RB_RESOLUTION_SCALE_MODE_SHARPEN
		&& RB_BindResolutionScaleProgram( command.sceneWidth, command.sceneHeight,
			textureWidth, textureHeight, command.sharpness );
	const bool nearest = command.mode == RB_RESOLUTION_SCALE_MODE_NEAREST;
	GLint nearestRestore[2] = { GL_LINEAR, GL_LINEAR };
	if ( nearest ) {
		RB_BeginNearestUpscale( nearestRestore );
	}
	RB_DrawFullscreenPostProcessQuad( command.sceneWidth, command.sceneHeight,
		textureWidth, textureHeight );
	if ( nearest ) {
		RB_EndNearestUpscale( nearestRestore );
	}
	if ( sharpenBound ) {
		glUseProgramObjectARB( 0 );
	}
	RB_SetFramebufferSRGBEnabled( false );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
	backEnd.currentRenderCopied = false;

	// One line per change of what actually reaches the screen.
	static int reportedMode = -1;
	static bool reportedSharpen = false;
	static int reportedWidth = 0;
	static int reportedHeight = 0;
	if ( reportedMode != command.mode || reportedSharpen != sharpenBound
			|| reportedWidth != command.sceneWidth || reportedHeight != command.sceneHeight ) {
		reportedMode = command.mode;
		reportedSharpen = sharpenBound;
		reportedWidth = command.sceneWidth;
		reportedHeight = command.sceneHeight;
		common->Printf( "OpenGL: scaled scene %dx%d presented with r_resolutionScaleMode %d%s\n",
			command.sceneWidth, command.sceneHeight, command.mode,
			command.mode == RB_RESOLUTION_SCALE_MODE_SHARPEN && !sharpenBound
				? " (sharpen program unavailable; bilinear)" : "" );
	}
	return true;
}

static void RB_BuildTemporalWorldModelView( const idVec3 &origin,
		const idMat3 &axis, float matrix[16] ) {
	float viewerMatrix[16];
	memset( viewerMatrix, 0, sizeof( viewerMatrix ) );
	viewerMatrix[0] = axis[0][0];
	viewerMatrix[4] = axis[0][1];
	viewerMatrix[8] = axis[0][2];
	viewerMatrix[12] = -origin[0] * viewerMatrix[0]
		- origin[1] * viewerMatrix[4] - origin[2] * viewerMatrix[8];
	viewerMatrix[1] = axis[1][0];
	viewerMatrix[5] = axis[1][1];
	viewerMatrix[9] = axis[1][2];
	viewerMatrix[13] = -origin[0] * viewerMatrix[1]
		- origin[1] * viewerMatrix[5] - origin[2] * viewerMatrix[9];
	viewerMatrix[2] = axis[2][0];
	viewerMatrix[6] = axis[2][1];
	viewerMatrix[10] = axis[2][2];
	viewerMatrix[14] = -origin[0] * viewerMatrix[2]
		- origin[1] * viewerMatrix[6] - origin[2] * viewerMatrix[10];
	viewerMatrix[15] = 1.0f;
	static const float flipMatrix[16] = {
		0, 0, -1, 0,
		-1, 0, 0, 0,
		0, 1, 0, 0,
		0, 0, 0, 1
	};
	myGlMultMatrix( viewerMatrix, flipMatrix, matrix );
}

static bool RB_BuildTemporalPreviousMotionState( const viewDef_t *viewDef,
		int sceneWidth, int sceneHeight, rbMotionBlurViewState_t &previousState ) {
	if ( viewDef == NULL || !viewDef->temporalPreviousProjectionValid ) {
		return false;
	}

	const viewDef_t *savedViewDef = backEnd.viewDef;
	backEnd.viewDef = const_cast<viewDef_t *>( viewDef );
	const bool built = RB_BuildMotionBlurViewState( previousState, sceneWidth, sceneHeight );
	backEnd.viewDef = const_cast<viewDef_t *>( savedViewDef );
	if ( !built ) {
		return false;
	}

	previousState.viewOrigin = viewDef->temporalPreviousViewOrigin;
	for ( int i = 0; i < 3; i++ ) {
		previousState.viewAxis[i] = viewDef->temporalPreviousViewAxis[i];
	}
	previousState.projectInfo[0] = viewDef->temporalPreviousProjectInfo.x;
	previousState.projectInfo[1] = viewDef->temporalPreviousProjectInfo.y;
	previousState.projectInfo[2] = viewDef->temporalPreviousProjectInfo.z;
	previousState.projectInfo[3] = viewDef->temporalPreviousProjectInfo.w;
	previousState.projectionMatrix[0] = previousState.projectInfo[0];
	previousState.projectionMatrix[5] = previousState.projectInfo[1];
	previousState.projectionMatrix[8] = previousState.projectInfo[2];
	previousState.projectionMatrix[9] = previousState.projectInfo[3];
	RB_BuildTemporalWorldModelView( previousState.viewOrigin,
		viewDef->temporalPreviousViewAxis, previousState.worldModelViewMatrix );
	return true;
}

static void RB_ClearTemporalEntityHistory( void ) {
	rbTemporalEntityHistory.Clear();
	rbTemporalNextEntityHistory.Clear();
	rbTemporalEntityHistoryGeneration = 0;
	rbTemporalEntityHistoryViewIdentity = 0;
	rbTemporalEntityHistoryFrame = -1;
}

static void RB_RejectTemporalHistoryWrite(
		const resolveTemporalPresentationCommand_t &command ) {
	RB_ClearTemporalEntityHistory();
	if ( command.captureFrame || tr.takingScreenshot ) {
		return;
	}
	// The front end accepted this command and may already have advanced its
	// ping-pong index. Force the next command in the same generation to seed a
	// fresh destination instead of sampling the untouched image.
	rbTemporalResolveNeedsReprime = true;
	rbTemporalResolveRejectedGeneration = command.historyGeneration;
}

static void RB_UpdateTemporalEntityHistory( const viewDef_t *viewDef,
		unsigned int generation ) {
	if ( viewDef != NULL ) {
		RB_CollectMovingEntityHistory( viewDef->drawSurfs, viewDef->numDrawSurfs,
			rbTemporalNextEntityHistory );
	} else {
		rbTemporalNextEntityHistory.SetNum( 0, false );
	}
	rbTemporalEntityHistory.Swap( rbTemporalNextEntityHistory );
	rbTemporalNextEntityHistory.SetNum( 0, false );
	rbTemporalEntityHistoryGeneration = generation;
	rbTemporalEntityHistoryViewIdentity = viewDef != NULL
		? viewDef->temporalViewIdentity : 0;
	rbTemporalEntityHistoryFrame = backEnd.frameCount;
}

static void RB_UploadTemporalVec3AsVec4( int uniformIndex, const idVec3 &value ) {
	const GLfloat data[4] = { value.x, value.y, value.z, 0.0f };
	glUniform4fvARB( rbTemporalResolveUniforms[uniformIndex], 1, data );
}

static bool RB_DrawTemporalResolvePass( const resolveTemporalPresentationCommand_t &command,
		idImage *sceneImage, idImage *depthImage, idImage *historyImage,
		idImage *velocityImage, idRenderTexture *destination,
		const temporalViewMotionPolicy_t *motionPolicy,
		bool useHistory, bool useVelocity, bool captureRecenter,
		bool preserveFarDepth, int debugMode ) {
	const int sceneWidth = command.presentation.sceneWidth;
	const int sceneHeight = command.presentation.sceneHeight;
	const int outputWidth = command.presentation.outputWidth;
	const int outputHeight = command.presentation.outputHeight;
	const viewDef_t *viewDef = command.viewDef;
	if ( viewDef == NULL || sceneImage == NULL || !RB_EnsureTemporalResolveProgram()
			|| glConfig.maxTextureImageUnits < 4
			|| !RB_BindTemporalDestination( destination, outputWidth, outputHeight ) ) {
		return false;
	}

	const bool depthValid = depthImage != NULL;
	const bool cameraValid = useHistory && depthValid
		&& viewDef->temporalPreviousProjectionValid;
	RB_BeginFullscreenPostProcessPass( 0, 0, outputWidth, outputHeight );
	GL_SelectTexture( 0 ); sceneImage->Bind();
	GL_SelectTexture( 1 ); ( depthValid ? depthImage : globalImages->whiteImage )->Bind();
	GL_SelectTexture( 2 ); ( useHistory && historyImage != NULL ? historyImage : globalImages->blackImage )->Bind();
	GL_SelectTexture( 3 ); ( useVelocity && velocityImage != NULL ? velocityImage : globalImages->blackImage )->Bind();
	GL_SelectTexture( 0 );
	glUseProgramObjectARB( rbTemporalResolveProgram );
	for ( int i = 0; i < 4; i++ ) {
		glUniform1iARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_SCENE + i], i );
	}

	const GLfloat invSceneSize[2] = {
		1.0f / static_cast<GLfloat>( Max( 1, sceneWidth ) ),
		1.0f / static_cast<GLfloat>( Max( 1, sceneHeight ) )
	};
	const GLfloat outputSize[2] = {
		static_cast<GLfloat>( outputWidth ), static_cast<GLfloat>( outputHeight )
	};
	const GLfloat currentReconstruct[4] = {
		1.0f / viewDef->projectionMatrix[0], 1.0f / viewDef->projectionMatrix[5],
		viewDef->projectionMatrix[8], viewDef->projectionMatrix[9]
	};
	const GLfloat previousProject[4] = {
		viewDef->temporalPreviousProjectInfo.x, viewDef->temporalPreviousProjectInfo.y,
		viewDef->temporalPreviousProjectInfo.z, viewDef->temporalPreviousProjectInfo.w
	};
	const GLfloat depthProjection[2] = {
		viewDef->projectionMatrix[10], viewDef->projectionMatrix[14]
	};
	GLfloat jitter[2];
	R_TemporalPresentation_AppliedJitterUV( viewDef, jitter );
	const GLfloat temporalParams[4] = {
		idMath::ClampFloat( 0.0f, 0.98f, command.feedback ),
		idMath::ClampFloat( 0.0f, 2.0f, command.reactiveScale ),
		useHistory ? 1.0f : 0.0f,
		static_cast<GLfloat>( idMath::ClampInt( 0, 3, debugMode ) )
	};
	const GLfloat motionParams[4] = {
		useVelocity ? 1.0f : 0.0f,
		cameraValid ? 1.0f : 0.0f,
		depthValid ? 1.0f : 0.0f,
		captureRecenter ? 1.0f : 0.0f
	};
	GLfloat reactiveRegions[TEMPORAL_MAX_REACTIVE_REGIONS][4] = {};
	if ( motionPolicy != NULL ) {
		const int regionCount = idMath::ClampInt( 0,
			TEMPORAL_MAX_REACTIVE_REGIONS, motionPolicy->reactiveRegionCount );
		for ( int i = 0; i < regionCount; i++ ) {
			const temporalReactiveRegion_t &region = motionPolicy->reactiveRegions[i];
			reactiveRegions[i][0] = idMath::ClampFloat( 0.0f, 1.0f, region.x1 );
			reactiveRegions[i][1] = idMath::ClampFloat( 0.0f, 1.0f, region.y1 );
			reactiveRegions[i][2] = idMath::ClampFloat( 0.0f, 1.0f, region.x2 );
			reactiveRegions[i][3] = idMath::ClampFloat( 0.0f, 1.0f, region.y2 );
		}
	}
	glUniform2fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_INV_SCENE_SIZE], 1, invSceneSize );
	glUniform2fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_OUTPUT_SIZE], 1, outputSize );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_CURRENT_RECONSTRUCT], 1, currentReconstruct );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_PREVIOUS_PROJECT], 1, previousProject );
	glUniform2fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_DEPTH_PROJECTION], 1, depthProjection );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_CURRENT_VIEW_ORIGIN, viewDef->renderView.vieworg );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS0, viewDef->renderView.viewaxis[0] );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS1, viewDef->renderView.viewaxis[1] );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_CURRENT_VIEW_AXIS2, viewDef->renderView.viewaxis[2] );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_ORIGIN, viewDef->temporalPreviousViewOrigin );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS0, viewDef->temporalPreviousViewAxis[0] );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS1, viewDef->temporalPreviousViewAxis[1] );
	RB_UploadTemporalVec3AsVec4( RB_TEMPORAL_UNIFORM_PREVIOUS_VIEW_AXIS2, viewDef->temporalPreviousViewAxis[2] );
	glUniform2fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_CURRENT_JITTER], 1, jitter );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_PARAMS], 1, temporalParams );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_MOTION_PARAMS], 1, motionParams );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_REACTIVE_REGION0], 1, reactiveRegions[0] );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_REACTIVE_REGION1], 1, reactiveRegions[1] );
	GLfloat screenEffects[8];
	AdvancedScreenSpaceCore_Pack( command.advancedScreenSpace, screenEffects );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_SCREEN_EFFECTS0], 1,
		screenEffects );
	glUniform4fvARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_SCREEN_EFFECTS1], 1,
		screenEffects + 4 );
	glUniform1fARB( rbTemporalResolveUniforms[RB_TEMPORAL_UNIFORM_PRESERVE_FAR_DEPTH],
		preserveFarDepth && destination == NULL ? 1.0f : 0.0f );

	RB_SetFramebufferSRGBEnabled( destination == NULL );
	RB_DrawFullscreenPostProcessQuadUnitUV();
	RB_SetFramebufferSRGBEnabled( false );
	glUseProgramObjectARB( 0 );
	for ( int unit = 3; unit >= 0; unit-- ) {
		GL_SelectTexture( unit );
		globalImages->BindNull();
	}
	GL_SelectTexture( 0 );
	RB_EndFullscreenPostProcessPass();
	backEnd.currentRenderCopied = false;
	return true;
}

// How one resolve ended, for rendererTemporalPresentationStatus.
struct rbTemporalResolveRecord_t {
	temporalResolveOutcome_t	outcome;
	const char *				reason;
	int							velocity;
};

static bool RB_ResolveTemporalPresentationRecorded( const resolveTemporalPresentationCommand_t &command,
		rbTemporalResolveRecord_t &record ) {
	rbTemporalResolveHistoryWriteFrame = -1;
	rbTemporalResolveHistoryWriteTarget = NULL;
	const int sceneWidth = command.presentation.sceneWidth;
	const int sceneHeight = command.presentation.sceneHeight;
	const int outputWidth = command.presentation.outputWidth;
	const int outputHeight = command.presentation.outputHeight;
	idImage *sceneImage = RB_TemporalColorImage( command.sceneColorTarget );
	const bool captureFrame = command.captureFrame || tr.takingScreenshot;
	// Output pixels the jittered scene sits away from its unjittered place,
	// taken from the projection itself: temporalJitterPixels is in units of
	// the view's own viewport, which is the scene extent when the game renders
	// a scaled scene.
	idVec2 spatialJitter( 0.0f, 0.0f );
	if ( command.viewDef != NULL ) {
		float appliedJitter[2];
		R_TemporalPresentation_AppliedJitterUV( command.viewDef, appliedJitter );
		spatialJitter.Set( appliedJitter[0] * static_cast<float>( Max( 1, outputWidth ) ),
			appliedJitter[1] * static_cast<float>( Max( 1, outputHeight ) ) );
	}
	if ( command.viewDef == NULL || sceneWidth <= 0 || sceneHeight <= 0
			|| outputWidth <= 0 || outputHeight <= 0
			|| command.presentation.frameNumber != backEnd.frameCount
			|| outputWidth != glConfig.vidWidth || outputHeight != glConfig.vidHeight
			|| !RB_TemporalColorTargetMatches( command.sceneColorTarget, sceneWidth, sceneHeight ) ) {
		RB_RejectTemporalHistoryWrite( command );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = "invalid command or scene target";
		return sceneImage != NULL
			? RB_PresentTemporalSpatialFallback( sceneImage, outputWidth, outputHeight, spatialJitter )
			: false;
	}
	idImage *depthImage = command.sceneDepthTarget != NULL
		? command.sceneDepthTarget->GetDepthImage() : NULL;
	if ( depthImage != NULL && ( command.sceneDepthTarget->GetWidth() != sceneWidth
			|| command.sceneDepthTarget->GetHeight() != sceneHeight
			|| depthImage->GetOpts().width != sceneWidth
			|| depthImage->GetOpts().height != sceneHeight
			|| depthImage->GetOpts().numMSAASamples > 1 ) ) {
		depthImage = NULL;
	}
	const bool preserveFarDepth = command.sceneColorTarget == rbSceneRenderTexture
		&& RB_ShouldPreserveSceneRenderTargetFarDepth( command.viewDef );

	// A synchronous save preview may flush a command that was queued before the
	// capture began. It must not observe or advance either image or transform
	// history. Recenter the already-jittered scene during the spatial present.
	if ( captureFrame ) {
		RB_ClearTemporalEntityHistory();
		record.outcome = TEMPORAL_RESOLVE_CAPTURE;
		record.reason = NULL;
		if ( RB_DrawTemporalResolvePass( command, sceneImage, depthImage, NULL, NULL,
				NULL, NULL, false, false, true, preserveFarDepth, 0 ) ) {
			return true;
		}
		return RB_PresentTemporalSpatialFallback( sceneImage,
			outputWidth, outputHeight, spatialJitter, depthImage, preserveFarDepth );
	}

	// History is eligible only when this exact scene-depth target was populated
	// successfully for the immutable frame/generation carried by the resolve.
	// A missing stamp includes failed GL depth blits and direct resource loss.
	if ( depthImage == NULL || !RB_TemporalDepthStampIsCurrent(
			command.sceneDepthTarget, command.presentation.frameNumber,
			command.historyGeneration ) ) {
		RB_RejectTemporalHistoryWrite( command );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = "scene depth not current";
		return RB_PresentTemporalSpatialFallback( sceneImage,
			outputWidth, outputHeight, spatialJitter, depthImage, preserveFarDepth );
	}
	if ( !command.presentation.temporalAARequested ) {
		RB_ClearTemporalEntityHistory();
		record.outcome = TEMPORAL_RESOLVE_SPATIAL;
		record.reason = NULL;
		if ( RB_DrawTemporalResolvePass( command, sceneImage, depthImage,
				NULL, NULL, NULL, NULL, false, false, false,
				preserveFarDepth, 0 ) ) {
			return true;
		}
		return RB_PresentTemporalSpatialFallback( sceneImage,
			outputWidth, outputHeight, spatialJitter,
			depthImage, preserveFarDepth );
	}

	bool canWriteHistory = RB_TemporalColorTargetMatches(
		command.historyWriteTarget, outputWidth, outputHeight )
		&& command.historyWriteTarget != command.sceneColorTarget;
	idImage *historyWriteImage = canWriteHistory
		? RB_TemporalColorImage( command.historyWriteTarget ) : NULL;
	if ( historyWriteImage == sceneImage ) {
		canWriteHistory = false;
		historyWriteImage = NULL;
	}
	bool useHistory = command.historyValid && command.viewDef->temporalHistoryValid
		&& command.viewDef->temporalPreviousProjectionValid
		&& command.historyGeneration == command.presentation.historyGeneration
		&& command.viewDef->temporalHistoryGeneration == command.historyGeneration
		&& RB_TemporalColorTargetMatches( command.historyReadTarget, outputWidth, outputHeight )
		&& command.historyReadTarget != command.historyWriteTarget
		&& command.historyReadTarget != command.sceneColorTarget;
	if ( rbTemporalResolveNeedsReprime
			&& rbTemporalResolveRejectedGeneration == command.historyGeneration ) {
		useHistory = false;
	} else if ( rbTemporalResolveNeedsReprime ) {
		// A generation transition already provides the same discontinuity as the
		// local rejected-write guard.
		rbTemporalResolveNeedsReprime = false;
		rbTemporalResolveRejectedGeneration = 0;
	}
	idImage *historyReadImage = useHistory
		? RB_TemporalColorImage( command.historyReadTarget ) : NULL;
	if ( useHistory && ( historyReadImage == historyWriteImage
			|| historyReadImage == sceneImage || historyWriteImage == sceneImage ) ) {
		useHistory = false;
		historyReadImage = NULL;
	}

	if ( !canWriteHistory || !RB_EnsureTemporalResolveProgram() ) {
		RB_RejectTemporalHistoryWrite( command );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = canWriteHistory ? "resolve program unavailable" : "history target unavailable";
		if ( AdvancedScreenSpaceCore_Requested( command.advancedScreenSpace )
				&& RB_DrawTemporalResolvePass( command, sceneImage, depthImage,
					NULL, NULL, NULL, NULL, false, false, true,
					preserveFarDepth, 0 ) ) {
			return true;
		}
		return RB_PresentTemporalSpatialFallback( sceneImage,
			outputWidth, outputHeight, spatialJitter,
			depthImage, preserveFarDepth );
	}

	const bool transformHistoryMatches = useHistory
		&& rbTemporalEntityHistoryGeneration == command.historyGeneration
		&& rbTemporalEntityHistoryViewIdentity == command.viewDef->temporalViewIdentity
		&& rbTemporalEntityHistoryFrame == backEnd.frameCount - 1;
	if ( !transformHistoryMatches ) {
		rbTemporalEntityHistory.Clear();
	}

	bool velocityValid = false;
	bool velocityComplete = false;
	const bool velocityAttempted = useHistory && depthImage != NULL && transformHistoryMatches;
	if ( velocityAttempted ) {
		rbMotionBlurViewState_t previousState;
		if ( RB_BuildTemporalPreviousMotionState( command.viewDef,
				sceneWidth, sceneHeight, previousState ) ) {
			const viewDef_t *savedViewDef = backEnd.viewDef;
			backEnd.viewDef = const_cast<viewDef_t *>( command.viewDef );
			velocityValid = RB_RenderMotionVectorBuffer(
				command.viewDef->drawSurfs, command.viewDef->numDrawSurfs,
				previousState, sceneWidth, sceneHeight, depthImage,
				rbTemporalEntityHistory, RB_MOTION_VECTORS_TEMPORAL, &velocityComplete );
			backEnd.viewDef = const_cast<viewDef_t *>( savedViewDef );
		}
	}
	RB_UpdateTemporalEntityHistory( command.viewDef, command.historyGeneration );
	temporalViewMotionPolicy_t motionPolicy =
		TemporalHistoryCore_BeginViewMotionPolicy();
	// A complete pass owned every moving surface per pixel: exact vectors for
	// rigid, posed and weapon surfaces, reactive coverage for the rest. Only an
	// incomplete pass falls back to conservative screen regions.
	const bool perPixelOwnership = velocityValid && velocityComplete;
	const unsigned int exactMotionDomains = perPixelOwnership
		? ( TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_RIGID )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_SKINNED )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_DEFORM )
			| TemporalHistoryCore_MotionDomainBit( TEMPORAL_MOTION_DOMAIN_VIEW_MODEL ) )
		: 0u;
	if ( !R_ScenePackets_BuildTemporalViewMotionPolicy( command.viewDef,
			exactMotionDomains, motionPolicy, perPixelOwnership ) && useHistory ) {
		// Packet capture is mandatory while temporal AA is active. If that
		// contract is unavailable, reject history conservatively over the view.
		TemporalHistoryCore_AddReactiveRegion( motionPolicy, ~0u,
			0.0f, 0.0f, 1.0f, 1.0f );
	}

	// An upscaled scene is sampled where each output pixel lies in the
	// jittered frame, so successive frames register on the output grid and
	// accumulate detail. At native resolution the raw jittered samples are the
	// sub-pixel samples the history integrates.
	const bool registerScene = sceneWidth != outputWidth || sceneHeight != outputHeight;
	if ( !RB_DrawTemporalResolvePass( command, sceneImage, depthImage,
			historyReadImage, velocityValid ? rbMotionVectorImage : NULL,
			command.historyWriteTarget, &motionPolicy,
			useHistory, velocityValid, registerScene, false, 0 ) ) {
		RB_RejectTemporalHistoryWrite( command );
		record.outcome = TEMPORAL_RESOLVE_FALLBACK;
		record.reason = "resolve pass failed";
		return RB_PresentTemporalSpatialFallback( sceneImage,
			outputWidth, outputHeight, spatialJitter,
			depthImage, preserveFarDepth );
	}
	rbTemporalResolveHistoryWriteFrame = backEnd.frameCount;
	rbTemporalResolveHistoryWriteTarget = command.historyWriteTarget;
	rbTemporalResolveNeedsReprime = false;
	rbTemporalResolveRejectedGeneration = 0;
	record.outcome = useHistory ? TEMPORAL_RESOLVE_HISTORY : TEMPORAL_RESOLVE_SEEDED;
	record.reason = NULL;
	record.velocity = !velocityAttempted ? -1 : ( !velocityValid ? 0 : ( velocityComplete ? 2 : 1 ) );

	const int debugMode = idMath::ClampInt( 0, 3, command.debugMode );
	if ( debugMode > 0 && RB_DrawTemporalResolvePass( command, sceneImage, depthImage,
			historyReadImage, velocityValid ? rbMotionVectorImage : NULL,
			NULL, &motionPolicy,
			useHistory, velocityValid, registerScene, preserveFarDepth, debugMode ) ) {
		return true;
	}
	return RB_PresentTemporalSpatialFallback( historyWriteImage,
		outputWidth, outputHeight, idVec2( 0.0f, 0.0f ),
		depthImage, preserveFarDepth, R_TemporalPresentation_PresentSharpness() );
}

bool RB_ResolveTemporalPresentation( const resolveTemporalPresentationCommand_t &command ) {
	RB_SelectTemporalHistorySlot( command.viewDef != NULL ? command.viewDef->temporalHistorySlot : 0 );
	rbTemporalResolveRecord_t record = { TEMPORAL_RESOLVE_FALLBACK, "unrecorded", -1 };
	const bool presented = RB_ResolveTemporalPresentationRecorded( command, record );
	if ( presented ) {
		R_TemporalPresentation_RecordResolve( record.outcome, record.reason, record.velocity );
	} else {
		R_TemporalPresentation_RecordResolve( TEMPORAL_RESOLVE_FALLBACK,
			record.outcome == TEMPORAL_RESOLVE_FALLBACK && record.reason != NULL
				? record.reason : "present failed", record.velocity );
	}
	return presented;
}

static void RB_ResetBackendTemporalHistory( bool destroyResources ) {
	if ( destroyResources ) {
		// the waiting eye's history goes too
		rbTemporalSlotState_t &other = rbTemporalStoredSlot;
		for ( int i = 0; i < 2; i++ ) {
			if ( other.backendTargets[i] != NULL ) {
				tr.DestroyRenderTexture( other.backendTargets[i] );
				other.backendTargets[i] = NULL;
			}
			other.backendImages[i] = NULL;
		}
		other.backendWidth = other.backendHeight = 0;
		other.backendReadIndex = 0;
		other.backendFrame = -1;
		other.backendContextGeneration = -1;
		other.backendGeneration = 0;
		other.backendViewIdentity = 0;
		other.backendValid = false;
		other.entityHistory.Clear();
		other.entityGeneration = 0;
		other.entityViewIdentity = 0;
		other.entityFrame = -1;
		other.writeFrame = -1;
		other.writeTarget = NULL;
		other.needsReprime = false;
		other.rejectedGeneration = 0;
	}
	rbBackendTemporalHistoryReadIndex = 0;
	rbBackendTemporalHistoryFrame = -1;
	rbBackendTemporalHistoryGeneration = 0;
	rbBackendTemporalHistoryViewIdentity = 0;
	rbBackendTemporalHistoryValid = false;
	if ( !destroyResources ) {
		return;
	}
	for ( int i = 0; i < 2; i++ ) {
		if ( rbBackendTemporalHistoryTargets[i] != NULL ) {
			tr.DestroyRenderTexture( rbBackendTemporalHistoryTargets[i] );
			rbBackendTemporalHistoryTargets[i] = NULL;
		}
		rbBackendTemporalHistoryImages[i] = NULL;
	}
	rbBackendTemporalHistoryWidth = 0;
	rbBackendTemporalHistoryHeight = 0;
	rbBackendTemporalHistoryContextGeneration = -1;
}

static bool RB_EnsureBackendTemporalHistory( int width, int height,
		unsigned int generation, unsigned long long viewIdentity ) {
	if ( globalImages == NULL || width <= 0 || height <= 0 ) {
		RB_ResetBackendTemporalHistory( false );
		return false;
	}

	const bool continuityChanged = rbBackendTemporalHistoryWidth != width
		|| rbBackendTemporalHistoryHeight != height
		|| rbBackendTemporalHistoryContextGeneration != tr.glContextGeneration
		|| rbBackendTemporalHistoryGeneration != generation
		|| rbBackendTemporalHistoryViewIdentity != viewIdentity;
	if ( continuityChanged ) {
		rbBackendTemporalHistoryReadIndex = 0;
		rbBackendTemporalHistoryFrame = -1;
		rbBackendTemporalHistoryValid = false;
	}

	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	for ( int i = 0; i < 2; i++ ) {
		if ( rbBackendTemporalHistoryImages[i] == NULL
				|| rbBackendTemporalHistoryWidth != width
				|| rbBackendTemporalHistoryHeight != height
				|| rbBackendTemporalHistoryContextGeneration != tr.glContextGeneration ) {
			// slot 1 (a VR frame's right eye) keeps images of its own
			rbBackendTemporalHistoryImages[i] = globalImages->ScratchImage(
				va( "_backendTemporalHistory%d", rbTemporalActiveSlot * 2 + i ),
				&opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
		}
		if ( rbBackendTemporalHistoryImages[i] == NULL ) {
			RB_ResetBackendTemporalHistory( false );
			return false;
		}
		if ( rbBackendTemporalHistoryTargets[i] == NULL ) {
			rbBackendTemporalHistoryTargets[i] = tr.CreateRenderTexture(
				rbBackendTemporalHistoryImages[i], NULL );
			if ( rbBackendTemporalHistoryTargets[i] != NULL ) {
				rbBackendTemporalHistoryTargets[i]->SetDebugLabel(
					va( "backend temporal history %d", rbTemporalActiveSlot * 2 + i ) );
			}
		} else if ( rbBackendTemporalHistoryTargets[i]->GetWidth() != width
				|| rbBackendTemporalHistoryTargets[i]->GetHeight() != height ) {
			if ( !tr.ResizeRenderTexture( rbBackendTemporalHistoryTargets[i], width, height ) ) {
				RB_ResetBackendTemporalHistory( false );
				return false;
			}
		}
		if ( rbBackendTemporalHistoryTargets[i] == NULL
				|| !rbBackendTemporalHistoryTargets[i]->EnsureDeviceHandle() ) {
			RB_ResetBackendTemporalHistory( false );
			return false;
		}
	}

	rbBackendTemporalHistoryWidth = width;
	rbBackendTemporalHistoryHeight = height;
	rbBackendTemporalHistoryContextGeneration = tr.glContextGeneration;
	rbBackendTemporalHistoryGeneration = generation;
	rbBackendTemporalHistoryViewIdentity = viewIdentity;
	return true;
}

static bool RB_PresentBackendTemporalSpatialScene( void ) {
	if ( !RB_IsSceneRenderTexture( backEnd.renderTexture )
			|| backEnd.viewDef == NULL ) {
		return false;
	}
	idImage *sceneImage = RB_TemporalColorImage( backEnd.renderTexture );
	idImage *depthImage = backEnd.renderTexture->GetDepthImage();
	const bool preserveFarDepth =
		RB_ShouldPreserveSceneRenderTargetFarDepth( backEnd.viewDef );
	return RB_PresentTemporalSpatialFallback( sceneImage,
		Max( 1, glConfig.vidWidth ), Max( 1, glConfig.vidHeight ),
		backEnd.viewDef->temporalJitterPixels, depthImage, preserveFarDepth );
}

static bool RB_PresentBackendTemporalScene( void ) {
	if ( !R_TemporalPresentation_TemporalAARequested()
			&& !R_TemporalPresentation_ScreenSpaceEffectsRequested() ) {
		return false;
	}
	if ( !RB_IsSceneRenderTexture( backEnd.renderTexture )
			|| backEnd.viewDef == NULL || backEnd.viewDef->viewEntitys == NULL ) {
		return false;
	}
	RB_SelectTemporalHistorySlot( backEnd.viewDef->temporalHistorySlot );

	const temporalPresentationFrameState_t &frame =
		R_TemporalPresentation_GetFrameState();
	const unsigned int generation = R_TemporalPresentation_HistoryGeneration();
	const bool captureFrame = tr.takingScreenshot
		|| backEnd.viewDef->temporalCaptureFrame
		|| frame.captureFrozen || frame.captureForcedNative;
	const int outputWidth = frame.nativeWidth;
	const int outputHeight = frame.nativeHeight;
	const int sceneWidth = backEnd.renderTexture->GetWidth();
	const int sceneHeight = backEnd.renderTexture->GetHeight();
	if ( frame.frameNumber != backEnd.frameCount
			|| outputWidth != glConfig.vidWidth || outputHeight != glConfig.vidHeight
			|| sceneWidth != frame.sceneWidth || sceneHeight != frame.sceneHeight ) {
		RB_ResetBackendTemporalHistory( false );
		RB_ClearTemporalEntityHistory();
		return RB_PresentBackendTemporalSpatialScene();
	}
	if ( !captureFrame ) {
		// This target is single-sample while temporal presentation owns it, and
		// the root view has just completed all depth-producing world passes.
		RB_StampTemporalDepthResolved( backEnd.renderTexture,
			backEnd.frameCount, generation );
	}
	if ( !frame.temporalAARequested ) {
		resolveTemporalPresentationCommand_t command;
		memset( &command, 0, sizeof( command ) );
		command.commandId = RC_RESOLVE_TEMPORAL_PRESENTATION;
		command.sceneColorTarget = backEnd.renderTexture;
		command.sceneDepthTarget = backEnd.renderTexture;
		command.viewDef = backEnd.viewDef;
		command.presentation.frameNumber = frame.frameNumber;
		command.presentation.outputWidth = outputWidth;
		command.presentation.outputHeight = outputHeight;
		command.presentation.sceneWidth = sceneWidth;
		command.presentation.sceneHeight = sceneHeight;
		command.presentation.effectiveScalePercent = frame.effectiveScalePercent;
		command.presentation.historyGeneration = generation;
		command.advancedScreenSpace = frame.advancedScreenSpace;
		idImage *sceneImage = RB_TemporalColorImage( backEnd.renderTexture );
		idImage *depthImage = backEnd.renderTexture->GetDepthImage();
		const bool preserveFarDepth =
			RB_ShouldPreserveSceneRenderTargetFarDepth( backEnd.viewDef );
		if ( RB_DrawTemporalResolvePass( command, sceneImage, depthImage,
				NULL, NULL, NULL, NULL, false, false, false,
				preserveFarDepth, 0 ) ) {
			return true;
		}
		return RB_PresentBackendTemporalSpatialScene();
	}

	bool historyContinuous = !captureFrame && rbBackendTemporalHistoryValid
		&& rbBackendTemporalHistoryGeneration == generation
		&& rbBackendTemporalHistoryViewIdentity == backEnd.viewDef->temporalViewIdentity
		&& rbBackendTemporalHistoryFrame == backEnd.frameCount - 1
		&& backEnd.viewDef->temporalHistoryValid;
	if ( !captureFrame && !RB_EnsureBackendTemporalHistory( outputWidth,
			outputHeight, generation, backEnd.viewDef->temporalViewIdentity ) ) {
		RB_ClearTemporalEntityHistory();
		return RB_PresentBackendTemporalSpatialScene();
	}
	if ( !rbBackendTemporalHistoryValid ) {
		historyContinuous = false;
	}

	const int writeIndex = rbBackendTemporalHistoryReadIndex ^ 1;
	resolveTemporalPresentationCommand_t command;
	memset( &command, 0, sizeof( command ) );
	command.commandId = RC_RESOLVE_TEMPORAL_PRESENTATION;
	command.sceneColorTarget = backEnd.renderTexture;
	command.sceneDepthTarget = backEnd.renderTexture;
	command.historyReadTarget = historyContinuous
		? rbBackendTemporalHistoryTargets[rbBackendTemporalHistoryReadIndex] : NULL;
	command.historyWriteTarget = captureFrame
		? NULL : rbBackendTemporalHistoryTargets[writeIndex];
	command.viewDef = backEnd.viewDef;
	command.presentation.frameNumber = frame.frameNumber;
	command.presentation.outputWidth = outputWidth;
	command.presentation.outputHeight = outputHeight;
	command.presentation.sceneWidth = sceneWidth;
	command.presentation.sceneHeight = sceneHeight;
	command.presentation.effectiveScalePercent = frame.effectiveScalePercent;
	command.presentation.historyGeneration = generation;
	command.presentation.dynamicResolutionRequested = frame.dynamicResolutionRequested;
	command.presentation.dynamicResolutionActive = frame.dynamicResolutionActive;
	command.presentation.temporalAARequested = frame.temporalAARequested;
	command.presentation.captureFrozen = frame.captureFrozen;
	command.presentation.captureForcedNative = frame.captureForcedNative;
	command.historyGeneration = generation;
	command.historyValid = historyContinuous;
	command.captureFrame = captureFrame;
	command.feedback = frame.temporalFeedback;
	command.reactiveScale = frame.temporalReactiveScale;
	command.debugMode = frame.temporalDebugMode;
	command.advancedScreenSpace = frame.advancedScreenSpace;

	bool presented = RB_ResolveTemporalPresentation( command );
	if ( captureFrame ) {
		return presented;
	}
	const bool wroteHistory = presented
		&& rbTemporalResolveHistoryWriteFrame == backEnd.frameCount
		&& rbTemporalResolveHistoryWriteTarget == command.historyWriteTarget;
	if ( wroteHistory ) {
		rbBackendTemporalHistoryReadIndex = writeIndex;
		rbBackendTemporalHistoryFrame = backEnd.frameCount;
		rbBackendTemporalHistoryGeneration = generation;
		rbBackendTemporalHistoryViewIdentity = backEnd.viewDef->temporalViewIdentity;
		rbBackendTemporalHistoryValid = true;
	} else {
		rbBackendTemporalHistoryFrame = -1;
		rbBackendTemporalHistoryValid = false;
	}
	if ( !presented ) {
		presented = RB_PresentBackendTemporalSpatialScene();
	}
	return presented;
}

void RB_ApplyResolutionScaleToBackBuffer( void ) {
	// Shared backend hook: world scaling is completed by the scene-target
	// presenter before native HUD/menu commands. At swap time the backbuffer
	// already contains UI, including on UI-only frames or scene-target failure;
	// filtering it would reduce UI resolution without reducing world draw cost.
	// Keep this hook inert, as on GLES. Legacy mode 0 remains the explicit
	// BeginFrame crop; ordinary scaling and supersampling use scene resolves.
}

enum rbCRTUniformIndex_t {
	RB_CRT_UNIFORM_INV_TEX_SIZE = 0,
	RB_CRT_UNIFORM_AMOUNT,
	RB_CRT_UNIFORM_SCANLINE_STRENGTH,
	RB_CRT_UNIFORM_MASK_STRENGTH,
	RB_CRT_UNIFORM_CURVATURE,
	RB_CRT_UNIFORM_CHROMATIC_ABERRATION,
	RB_CRT_UNIFORM_TIME_SECONDS,
	RB_CRT_UNIFORM_COUNT
};

static newShaderStage_t rbCRTStage;
static bool rbCRTStageInitialized = false;

static void RB_InitCRTStage( void ) {
	if ( rbCRTStageInitialized ) {
		return;
	}

	memset( &rbCRTStage, 0, sizeof( rbCRTStage ) );
	rbCRTStage.glslProgram = true;
	idStr::Copynz( rbCRTStage.glslProgramName, "crt.fs", sizeof( rbCRTStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_CRT_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "crtAmount", 1 },
		{ "scanlineStrength", 1 },
		{ "maskStrength", 1 },
		{ "curvature", 1 },
		{ "chromaticAberration", 1 },
		{ "timeSeconds", 1 }
	};

	rbCRTStage.numShaderParms = RB_CRT_UNIFORM_COUNT;
	for ( int i = 0; i < RB_CRT_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbCRTStage.shaderParmNames[i], uniforms[i].name, sizeof( rbCRTStage.shaderParmNames[i] ) );
		rbCRTStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbCRTStage.numShaderTextures = 1;
	idStr::Copynz( rbCRTStage.shaderTextureNames[0], "Scene", sizeof( rbCRTStage.shaderTextureNames[0] ) );

	rbCRTStageInitialized = true;
}

// openQ4 BEGIN
/*
=====================
Underwater view

A back-buffer pass, run before the CRT filter so a CRT look still sits on top of the water rather
than under it. The state comes from the game via idRenderSystem::SetUnderwaterView, not from a
render command, because by the time this runs the view has already been resolved.
=====================
*/
enum rbUnderwaterUniformIndex_t {
	RB_UNDERWATER_UNIFORM_INV_TEX_SIZE = 0,
	RB_UNDERWATER_UNIFORM_TEX_SCALE,
	RB_UNDERWATER_UNIFORM_DEPTH_PROJECTION,
	RB_UNDERWATER_UNIFORM_AMOUNT,
	RB_UNDERWATER_UNIFORM_TINT,
	RB_UNDERWATER_UNIFORM_FOG_PARAMS,
	RB_UNDERWATER_UNIFORM_EFFECT_PARAMS0,
	RB_UNDERWATER_UNIFORM_EFFECT_PARAMS1,
	RB_UNDERWATER_UNIFORM_TIME_SECONDS,
	RB_UNDERWATER_UNIFORM_COUNT
};

static idImage *rbUnderwaterDepthImage = NULL;

static newShaderStage_t rbUnderwaterStage;
static bool rbUnderwaterStageInitialized = false;

static void RB_InitUnderwaterStage( void ) {
	if ( rbUnderwaterStageInitialized ) {
		return;
	}

	memset( &rbUnderwaterStage, 0, sizeof( rbUnderwaterStage ) );
	rbUnderwaterStage.glslProgram = true;
	idStr::Copynz( rbUnderwaterStage.glslProgramName, "underwater.fs", sizeof( rbUnderwaterStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_UNDERWATER_UNIFORM_COUNT] = {
		{ "invTexSize", 2 },
		{ "texScale", 2 },
		{ "depthProjection", 2 },
		{ "underwaterAmount", 1 },
		{ "underwaterTint", 3 },
		{ "fogParams", 4 },
		{ "effectParams0", 4 },
		{ "effectParams1", 4 },
		{ "timeSeconds", 1 }
	};

	rbUnderwaterStage.numShaderParms = RB_UNDERWATER_UNIFORM_COUNT;
	for ( int i = 0; i < RB_UNDERWATER_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbUnderwaterStage.shaderParmNames[i], uniforms[i].name, sizeof( rbUnderwaterStage.shaderParmNames[i] ) );
		rbUnderwaterStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbUnderwaterStage.numShaderTextures = 2;
	idStr::Copynz( rbUnderwaterStage.shaderTextureNames[0], "Scene", sizeof( rbUnderwaterStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbUnderwaterStage.shaderTextureNames[1], "SceneDepth", sizeof( rbUnderwaterStage.shaderTextureNames[1] ) );

	rbUnderwaterStageInitialized = true;
}

/*
=====================
RB_UnderwaterViewAvailable

Whether this back end can actually render the underwater view. The game asks so it can fall back to
a plain tint instead of showing nothing at all.
=====================
*/
bool RB_UnderwaterViewAvailable( void ) {
	if ( r_skipPostProcess.GetBool() || !r_underwater.GetBool() ) {
		return false;
	}
	if ( !glConfig.GLSLProgramAvailable ) {
		return false;
	}

	RB_InitUnderwaterStage();
	return R_ValidateGLSLProgram( &rbUnderwaterStage );
}

/*
=====================
RB_STD_Underwater

A scene pass, not a back-buffer one: it has to land on the finished world and nothing else, so it
runs inside the 3D view before the HUD, any menu, or the debug tools are drawn, and it is confined
to the view's own viewport and scissor. RB_IsMainScenePostProcessView keeps it off subviews, portal
skies and 2D passes, so a mirror or an in-world monitor is not dunked along with the player.
=====================
*/
static void RB_STD_Underwater( void ) {
	if ( backEnd.viewDef == NULL ) {
		return;
	}
	const GLfloat amount = idMath::ClampFloat( 0.0f, 1.0f, backEnd.viewDef->underwaterAmount );
	if ( amount <= 0.001f ) {
		return;
	}

	if ( !RB_UnderwaterViewAvailable() ) {
		return;
	}

	if ( !RB_IsMainScenePostProcessView() ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_Underwater ----------\n" );

	sceneImage->CopyFramebuffer(
		backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}

	backEnd.currentScissor = backEnd.viewDef->scissor;

	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );

	// The depth buffer is what turns this from a colour filter into a volume: everything below
	// scales with how far the light actually travelled through the liquid.
	idImage *depthImage = RB_EnsureSSAODepthScratchImage( rbUnderwaterDepthImage, "_underwaterDepth", viewportWidth, viewportHeight );
	if ( depthImage != NULL ) {
		depthImage->CopyDepthbuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
	}

	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_SelectTexture( 1 );
	if ( depthImage != NULL ) {
		depthImage->Bind();
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
	} else {
		// no depth scratch available: the shader falls back to a fixed mid-range distance, which
		// degrades to the old flat look rather than to nothing
		sceneImage->Bind();
	}

	glUseProgramObjectARB( (GLhandleARB)rbUnderwaterStage.glslProgramObject );

	const int sceneLocation = rbUnderwaterStage.shaderTextureLocations[0];
	if ( sceneLocation >= 0 ) {
		glUniform1iARB( sceneLocation, 0 );
	}
	const int depthLocation = rbUnderwaterStage.shaderTextureLocations[1];
	if ( depthLocation >= 0 ) {
		glUniform1iARB( depthLocation, 1 );
	}

	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( textureWidth ),
		1.0f / static_cast<GLfloat>( textureHeight )
	};
	// the scene texture is normally larger than the view, so the shader needs to know how much of
	// it the view actually owns before it can talk about screen position
	const GLfloat texScale[2] = {
		static_cast<GLfloat>( viewportWidth ) / static_cast<GLfloat>( textureWidth ),
		static_cast<GLfloat>( viewportHeight ) / static_cast<GLfloat>( textureHeight )
	};
	const GLfloat tint[3] = {
		idMath::ClampFloat( 0.0f, 1.0f, backEnd.viewDef->underwaterTint.x ),
		idMath::ClampFloat( 0.0f, 1.0f, backEnd.viewDef->underwaterTint.y ),
		idMath::ClampFloat( 0.0f, 1.0f, backEnd.viewDef->underwaterTint.z )
	};
	const GLfloat depthProjection[2] = {
		backEnd.viewDef->projectionMatrix[10],
		backEnd.viewDef->projectionMatrix[14]
	};
	const GLfloat fogParams[4] = {
		Max( 1.0f, backEnd.viewDef->underwaterFogDistance * Max( 0.01f, r_underwaterVisibility.GetFloat() ) ),
		( depthImage != NULL ) ? 1.0f : 0.0f,
		( viewportHeight > 0 ) ? ( static_cast<GLfloat>( viewportWidth ) / static_cast<GLfloat>( viewportHeight ) ) : 1.0f,
		0.0f
	};
	// warp is authored in normalised view space, so it stays the same size on screen at any resolution
	const GLfloat effectParams0[4] = {
		idMath::ClampFloat( 0.0f, 4.0f, r_underwaterWarp.GetFloat() ) * 0.0035f,
		idMath::ClampFloat( 0.0f, 4.0f, r_underwaterBlur.GetFloat() ),
		idMath::ClampFloat( 0.0f, 2.0f, r_underwaterEdgeSoften.GetFloat() ),
		idMath::ClampFloat( 0.0f, 0.5f, r_underwaterCaustics.GetFloat() )
	};
	const GLfloat effectParams1[4] = {
		idMath::ClampFloat( 0.0f, 4.0f, r_underwaterBloom.GetFloat() ),
		idMath::ClampFloat( 0.0f, 4.0f, r_underwaterAberration.GetFloat() ),
		idMath::ClampFloat( 0.0f, 2.0f, r_underwaterParticles.GetFloat() ),
		0.0f
	};
	// The view's own clock, as its materials use: the warp, caustics and drift
	// were counted in rendered frames, so they ran four times as fast at 240
	// frames a second as at 60 and kept moving while the game was paused.
	const GLfloat timeSeconds = backEnd.viewDef->floatTime;

	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TEX_SCALE] >= 0 ) {
		glUniform2fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TEX_SCALE], 1, texScale );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_AMOUNT] >= 0 ) {
		glUniform1fARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_AMOUNT], amount );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TINT] >= 0 ) {
		glUniform3fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TINT], 1, tint );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_DEPTH_PROJECTION] >= 0 ) {
		glUniform2fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_DEPTH_PROJECTION], 1, depthProjection );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_FOG_PARAMS] >= 0 ) {
		glUniform4fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_FOG_PARAMS], 1, fogParams );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_EFFECT_PARAMS0] >= 0 ) {
		glUniform4fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_EFFECT_PARAMS0], 1, effectParams0 );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_EFFECT_PARAMS1] >= 0 ) {
		glUniform4fvARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_EFFECT_PARAMS1], 1, effectParams1 );
	}
	if ( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TIME_SECONDS] >= 0 ) {
		glUniform1fARB( rbUnderwaterStage.shaderParmLocations[RB_UNDERWATER_UNIFORM_TIME_SECONDS], timeSeconds );
	}

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );

	glUseProgramObjectARB( 0 );
	GL_SelectTexture( 1 );
	globalImages->BindNull();
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();

	backEnd.currentRenderCopied = false;
}
// openQ4 END

void RB_ApplyCRTToBackBuffer( void ) {
	if ( r_skipPostProcess.GetBool() || !r_crt.GetBool() ) {
		return;
	}

	const GLfloat amount = idMath::ClampFloat( 0.0f, 1.0f, r_crtAmount.GetFloat() );
	if ( amount <= 0.001f ) {
		return;
	}

	if ( !glConfig.GLSLProgramAvailable ) {
		return;
	}

	RB_InitCRTStage();
	if ( !R_ValidateGLSLProgram( &rbCRTStage ) ) {
		return;
	}

	const int viewportWidth = glConfig.vidWidth;
	const int viewportHeight = glConfig.vidHeight;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_ApplyCRTToBackBuffer ----------\n" );

	idRenderTexture::BindNull();
	backEnd.renderTexture = NULL;
	R_SetDefaultDrawAndReadBuffers();
	glViewport( 0, 0, viewportWidth, viewportHeight );
	glScissor( 0, 0, viewportWidth, viewportHeight );

	sceneImage->CopyFramebuffer( 0, 0, viewportWidth, viewportHeight );

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}

	RB_BeginFullscreenPostProcessPass( 0, 0, viewportWidth, viewportHeight );
	GL_SelectTexture( 0 );
	sceneImage->Bind();

	glUseProgramObjectARB( (GLhandleARB)rbCRTStage.glslProgramObject );

	const int sceneLocation = rbCRTStage.shaderTextureLocations[0];
	if ( sceneLocation >= 0 ) {
		glUniform1iARB( sceneLocation, 0 );
	}

	const GLfloat invTexSize[2] = {
		1.0f / static_cast<GLfloat>( textureWidth ),
		1.0f / static_cast<GLfloat>( textureHeight )
	};
	const GLfloat scanlineStrength = idMath::ClampFloat( 0.0f, 1.0f, r_crtScanlineStrength.GetFloat() );
	const GLfloat maskStrength = idMath::ClampFloat( 0.0f, 1.0f, r_crtMaskStrength.GetFloat() );
	const GLfloat curvature = idMath::ClampFloat( 0.0f, 0.25f, r_crtCurvature.GetFloat() );
	const GLfloat chromaticAberration = idMath::ClampFloat( 0.0f, 0.35f, r_crtChromatic.GetFloat() );
	const GLfloat timeSeconds = static_cast<GLfloat>( backEnd.frameCount ) * ( 1.0f / 60.0f );

	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_INV_TEX_SIZE] >= 0 ) {
		glUniform2fvARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_INV_TEX_SIZE], 1, invTexSize );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_AMOUNT] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_AMOUNT], amount );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_SCANLINE_STRENGTH] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_SCANLINE_STRENGTH], scanlineStrength );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_MASK_STRENGTH] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_MASK_STRENGTH], maskStrength );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_CURVATURE] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_CURVATURE], curvature );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_CHROMATIC_ABERRATION] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_CHROMATIC_ABERRATION], chromaticAberration );
	}
	if ( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_TIME_SECONDS] >= 0 ) {
		glUniform1fARB( rbCRTStage.shaderParmLocations[RB_CRT_UNIFORM_TIME_SECONDS], timeSeconds );
	}

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );
	glUseProgramObjectARB( 0 );
	RB_EndFullscreenPostProcessPass();
}

static GLhandleARB rbColorMappingProgram = 0;
static GLhandleARB rbColorMappingVertexShader = 0;
static GLhandleARB rbColorMappingFragmentShader = 0;
static int rbColorMappingProgramGeneration = 0;
static GLint rbColorMappingSceneLocation = -1;
static GLint rbColorMappingBrightnessLocation = -1;
static GLint rbColorMappingGammaLocation = -1;
// The context a build of the program failed in. Without it a program that
// would not compile or link was built again, with its warning, at every swap
// while gamma or brightness was off neutral.
static int rbColorMappingFailedGeneration = -1;

static void RB_FreeColorMappingProgram( void ) {
	if ( rbColorMappingProgram != 0 && glConfig.isInitialized && rbColorMappingProgramGeneration == tr.glContextGeneration ) {
		if ( rbColorMappingVertexShader != 0 ) {
			glDetachObjectARB( rbColorMappingProgram, rbColorMappingVertexShader );
			glDeleteObjectARB( rbColorMappingVertexShader );
		}
		if ( rbColorMappingFragmentShader != 0 ) {
			glDetachObjectARB( rbColorMappingProgram, rbColorMappingFragmentShader );
			glDeleteObjectARB( rbColorMappingFragmentShader );
		}
		glDeleteObjectARB( rbColorMappingProgram );
	}

	rbColorMappingProgram = 0;
	rbColorMappingVertexShader = 0;
	rbColorMappingFragmentShader = 0;
	rbColorMappingProgramGeneration = 0;
	rbColorMappingSceneLocation = -1;
	rbColorMappingBrightnessLocation = -1;
	rbColorMappingGammaLocation = -1;
}

static bool RB_EnsureColorMappingProgram( void ) {
	if ( rbColorMappingProgram != 0 && rbColorMappingProgramGeneration == tr.glContextGeneration ) {
		return true;
	}
	if ( rbColorMappingFailedGeneration == tr.glContextGeneration ) {
		return false;
	}

	RB_FreeColorMappingProgram();

	if ( !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	// failed in this context until the program below is in hand
	rbColorMappingFailedGeneration = tr.glContextGeneration;

	static const char *colorMappingVertexSource =
		"void main() {\n"
		"	gl_Position = ftransform();\n"
		"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
		"}\n";
	static const char *colorMappingFragmentSource =
		"uniform sampler2D Scene;\n"
		"uniform float brightness;\n"
		"uniform float gamma;\n"
		"\n"
		"void main() {\n"
		"	vec4 sampleColor = texture2D( Scene, gl_TexCoord[0].st );\n"
		"	vec3 color = clamp( sampleColor.rgb * brightness, 0.0, 1.0 );\n"
		"	float safeGamma = max( gamma, 0.001 );\n"
		"	color = pow( color, vec3( 1.0 / safeGamma ) );\n"
		"	gl_FragColor = vec4( color, sampleColor.a );\n"
		"}\n";

	GLhandleARB vertexShader = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
	GLhandleARB fragmentShader = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
	if ( vertexShader == 0 || fragmentShader == 0 ) {
		if ( vertexShader != 0 ) {
			glDeleteObjectARB( vertexShader );
		}
		if ( fragmentShader != 0 ) {
			glDeleteObjectARB( fragmentShader );
		}
		return false;
	}

	const GLcharARB *vertexSource = (const GLcharARB *)colorMappingVertexSource;
	const GLcharARB *fragmentSource = (const GLcharARB *)colorMappingFragmentSource;
	glShaderSourceARB( vertexShader, 1, &vertexSource, NULL );
	glShaderSourceARB( fragmentShader, 1, &fragmentSource, NULL );
	glCompileShaderARB( vertexShader );
	glCompileShaderARB( fragmentShader );

	GLint status = GL_FALSE;
	glGetObjectParameterivARB( vertexShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( vertexShader, "vertex shader compile", "builtin/final_color_mapping" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	glGetObjectParameterivARB( fragmentShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( fragmentShader, "fragment shader compile", "builtin/final_color_mapping" );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		return false;
	}

	GLhandleARB programObject = glCreateProgramObjectARB();
	glAttachObjectARB( programObject, vertexShader );
	glAttachObjectARB( programObject, fragmentShader );
	glLinkProgramARB( programObject );

	glGetObjectParameterivARB( programObject, GL_OBJECT_LINK_STATUS_ARB, &status );
	if ( status == GL_FALSE ) {
		RB_PrintGLSLInfoLog( programObject, "program link", "builtin/final_color_mapping" );
		glDetachObjectARB( programObject, vertexShader );
		glDetachObjectARB( programObject, fragmentShader );
		glDeleteObjectARB( vertexShader );
		glDeleteObjectARB( fragmentShader );
		glDeleteObjectARB( programObject );
		return false;
	}

	rbColorMappingProgram = programObject;
	rbColorMappingVertexShader = vertexShader;
	rbColorMappingFragmentShader = fragmentShader;
	rbColorMappingProgramGeneration = tr.glContextGeneration;
	rbColorMappingSceneLocation = glGetUniformLocationARB( programObject, "Scene" );
	rbColorMappingBrightnessLocation = glGetUniformLocationARB( programObject, "brightness" );
	rbColorMappingGammaLocation = glGetUniformLocationARB( programObject, "gamma" );
	if ( rbColorMappingSceneLocation < 0 || rbColorMappingBrightnessLocation < 0 || rbColorMappingGammaLocation < 0 ) {
		common->Warning( "GLSL builtin/final_color_mapping is missing required uniforms" );
		RB_FreeColorMappingProgram();
		return false;
	}

	rbColorMappingFailedGeneration = -1;
	common->Printf( "Loaded built-in GLSL program 'builtin/final_color_mapping'\n" );
	return true;
}

static bool RB_ColorMappingsAreNeutral( float brightness, float gamma ) {
	return idMath::Fabs( brightness - 1.0f ) <= 0.0001f
		&& idMath::Fabs( gamma - 1.0f ) <= 0.0001f;
}

void RB_ApplyColorMappingsToBackBuffer( void ) {
	if ( GLimp_UseNativeGammaRamps() ) {
		return;
	}

	const GLfloat brightness = idMath::ClampFloat( 0.0f, 16.0f, r_brightness.GetFloat() );
	const GLfloat gamma = Max( r_gamma.GetFloat(), 0.001f );
	if ( RB_ColorMappingsAreNeutral( brightness, gamma ) ) {
		return;
	}

	const int viewportWidth = glConfig.vidWidth;
	const int viewportHeight = glConfig.vidHeight;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	// Zero-copy brightness-only fast path (FPS-08): when gamma is neutral and
	// brightness is in [0, 2], scale RGB directly in-place via hardware blend
	// (ZERO, SRC_COLOR for <=1; DST_COLOR, ONE for 1..2) while preserving alpha,
	// avoiding the full-window RGBA16F CopyFramebuffer and GLSL sampling pass.
	if ( idMath::Fabs( gamma - 1.0f ) <= 0.0001f && brightness <= 2.0f ) {
		RB_LogComment( "---------- RB_ApplyColorMappingsToBackBuffer (brightness-only) ----------\n" );
		idRenderTexture::BindNull();
		backEnd.renderTexture = NULL;
		R_SetDefaultDrawAndReadBuffers();
		glViewport( 0, 0, viewportWidth, viewportHeight );
		glScissor( 0, 0, viewportWidth, viewportHeight );

		RB_BeginFullscreenPostProcessPass( 0, 0, viewportWidth, viewportHeight );
		const int blendBits = ( brightness <= 1.0f )
			? ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_SRC_COLOR )
			: ( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ONE );
		const GLfloat factor = ( brightness <= 1.0f ) ? brightness : ( brightness - 1.0f );
		GL_State( blendBits | GLS_ALPHAMASK | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
		glColor4f( factor, factor, factor, 1.0f );
		glBegin( GL_QUADS );
		glVertex2f( 0.0f, 0.0f );
		glVertex2f( 0.0f, 1.0f );
		glVertex2f( 1.0f, 1.0f );
		glVertex2f( 1.0f, 0.0f );
		glEnd();
		glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
		RB_EndFullscreenPostProcessPass();
		return;
	}

	if ( !glConfig.GLSLProgramAvailable ) {
		static bool warned = false;
		if ( !warned ) {
			common->Warning( "r_brightness/r_gamma require GLSL on this platform backend because native gamma ramps are unavailable" );
			warned = true;
		}
		return;
	}

	if ( !RB_EnsureColorMappingProgram() ) {
		return;
	}

	idImage *sceneImage = globalImages->currentRenderImage;
	if ( sceneImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_ApplyColorMappingsToBackBuffer ----------\n" );

	idRenderTexture::BindNull();
	backEnd.renderTexture = NULL;
	R_SetDefaultDrawAndReadBuffers();
	glViewport( 0, 0, viewportWidth, viewportHeight );
	glScissor( 0, 0, viewportWidth, viewportHeight );

	sceneImage->CopyFramebuffer( 0, 0, viewportWidth, viewportHeight );

	const int textureWidth = sceneImage->GetOpts().width;
	const int textureHeight = sceneImage->GetOpts().height;
	if ( textureWidth <= 0 || textureHeight <= 0 ) {
		return;
	}

	RB_BeginFullscreenPostProcessPass( 0, 0, viewportWidth, viewportHeight );
	GL_SelectTexture( 0 );
	sceneImage->Bind();
	GL_TexEnv( GL_MODULATE );

	glUseProgramObjectARB( rbColorMappingProgram );
	glUniform1iARB( rbColorMappingSceneLocation, 0 );
	glUniform1fARB( rbColorMappingBrightnessLocation, brightness );
	glUniform1fARB( rbColorMappingGammaLocation, gamma );

	RB_DrawFullscreenPostProcessQuad( viewportWidth, viewportHeight, textureWidth, textureHeight );
	glUseProgramObjectARB( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
}

/*
====================
RB_DesktopStereo_Composite

openQ4 desktop stereoscopic 3D (r_stereo3D): draws a frame's two eyes and its
premultiplied screen layer into the bound window in one of the
stereo3DLayout_t layouts. Vulkan/shaders/post_stereo.frag is the same
program; keep the two in step. Every image is a bottom-up OpenGL texture, so
uv (0,0) is the window's bottom-left here as there.
====================
*/
static GLhandleARB rbStereoProgram = 0;
static GLhandleARB rbStereoShaders[2] = { 0, 0 };
static int rbStereoProgramGeneration = 0;
static bool rbStereoProgramFailed = false;
static GLint rbStereoLeftLocation = -1;
static GLint rbStereoRightLocation = -1;
static GLint rbStereoScreenLocation = -1;
static GLint rbStereoParamsLocation = -1;
static GLint rbStereoScreenWeightLocation = -1;

static void RB_FreeDesktopStereoProgram( void ) {
	if ( rbStereoProgram != 0 && glConfig.isInitialized && rbStereoProgramGeneration == tr.glContextGeneration ) {
		for ( int i = 0; i < 2; i++ ) {
			if ( rbStereoShaders[i] != 0 ) {
				glDetachObjectARB( rbStereoProgram, rbStereoShaders[i] );
				glDeleteObjectARB( rbStereoShaders[i] );
			}
		}
		glDeleteObjectARB( rbStereoProgram );
	}
	rbStereoProgram = 0;
	rbStereoShaders[0] = rbStereoShaders[1] = 0;
	rbStereoProgramGeneration = 0;
}

static bool RB_EnsureDesktopStereoProgram( void ) {
	if ( rbStereoProgramGeneration != tr.glContextGeneration ) {
		// a new context forgets the program, and any failure of the old one
		rbStereoProgram = 0;
		rbStereoShaders[0] = rbStereoShaders[1] = 0;
		rbStereoProgramFailed = false;
	}
	if ( rbStereoProgram != 0 ) {
		return true;
	}
	if ( rbStereoProgramFailed || !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	rbStereoProgramFailed = true;

	static const char *vertexSource =
		"void main() {\n"
		"	gl_Position = ftransform();\n"
		"	gl_TexCoord[0] = gl_MultiTexCoord0;\n"
		"}\n";
	static const char *fragmentSource =
		"uniform sampler2D LeftEye;\n"
		"uniform sampler2D RightEye;\n"
		"uniform sampler2D ScreenLayer;\n"
		"uniform vec4 params;\n"			// x: layout, y: window height, z: eye height, w: eyes drawn
		"uniform float screenWeight;\n"
		"\n"
		"vec3 Over( vec4 layer, vec3 below ) {\n"
		"	return layer.rgb + below * ( 1.0 - layer.a );\n"
		"}\n"
		"vec3 ToLinear( vec3 c ) {\n"
		"	return pow( max( c, vec3( 0.0 ) ), vec3( 2.2 ) );\n"
		"}\n"
		"vec3 FromLinear( vec3 c ) {\n"
		"	return pow( clamp( c, 0.0, 1.0 ), vec3( 1.0 / 2.2 ) );\n"
		"}\n"
		"\n"
		"void main() {\n"
		"	vec2 uv = gl_TexCoord[0].st;\n"
		"	float mode = params.x;\n"
		"	float eyes = params.w;\n"
		"	if ( mode > 3.5 && mode < 4.5 ) {\n"
		"		vec4 layer = texture2D( ScreenLayer, uv ) * screenWeight;\n"
		"		vec3 left = ToLinear( Over( layer, texture2D( LeftEye, uv ).rgb * eyes ) );\n"
		"		vec3 right = ToLinear( Over( layer, texture2D( RightEye, uv ).rgb * eyes ) );\n"
		"		vec3 color;\n"
		"		color.r = dot( vec3( 0.456, 0.500, 0.176 ), left ) + dot( vec3( -0.043, -0.088, -0.002 ), right );\n"
		"		color.g = dot( vec3( -0.040, -0.038, -0.016 ), left ) + dot( vec3( 0.378, 0.734, -0.018 ), right );\n"
		"		color.b = dot( vec3( -0.015, -0.021, -0.005 ), left ) + dot( vec3( -0.072, -0.113, 1.226 ), right );\n"
		"		gl_FragColor = vec4( FromLinear( color ), 1.0 );\n"
		"		return;\n"
		"	}\n"
		"	vec2 eyeUV = uv;\n"
		"	vec2 screenUV = uv;\n"
		"	float rightEye = 0.0;\n"
		"	if ( mode < 2.5 ) {\n"
		"		rightEye = step( 0.5, uv.x );\n"
		"		eyeUV.x = uv.x * 2.0 - rightEye;\n"
		"		screenUV = eyeUV;\n"
		"	} else if ( mode < 3.5 ) {\n"
		"		rightEye = 1.0 - step( 0.5, uv.y );\n"
		"		eyeUV.y = uv.y * 2.0 - ( 1.0 - rightEye );\n"
		"		screenUV = eyeUV;\n"
		"	} else {\n"
		"		float row = floor( ( 1.0 - uv.y ) * params.y );\n"
		"		rightEye = mod( row, 2.0 );\n"
		"		float eyeRow = min( floor( row * 0.5 ), max( params.z - 1.0, 0.0 ) );\n"
		"		eyeUV.y = 1.0 - ( eyeRow + 0.5 ) / max( params.z, 1.0 );\n"
		"	}\n"
		"	vec3 eye = mix( texture2D( LeftEye, eyeUV ).rgb, texture2D( RightEye, eyeUV ).rgb, rightEye ) * eyes;\n"
		"	gl_FragColor = vec4( Over( texture2D( ScreenLayer, screenUV ) * screenWeight, eye ), 1.0 );\n"
		"}\n";

	const char *sources[2] = { vertexSource, fragmentSource };
	const GLenum types[2] = { GL_VERTEX_SHADER_ARB, GL_FRAGMENT_SHADER_ARB };
	const char *stages[2] = { "vertex shader compile", "fragment shader compile" };
	GLhandleARB shaders[2] = { 0, 0 };
	for ( int i = 0; i < 2; i++ ) {
		shaders[i] = glCreateShaderObjectARB( types[i] );
		if ( shaders[i] == 0 ) {
			break;
		}
		const GLcharARB *source = (const GLcharARB *)sources[i];
		glShaderSourceARB( shaders[i], 1, &source, NULL );
		glCompileShaderARB( shaders[i] );
		GLint compiled = GL_FALSE;
		glGetObjectParameterivARB( shaders[i], GL_OBJECT_COMPILE_STATUS_ARB, &compiled );
		if ( compiled == GL_FALSE ) {
			RB_PrintGLSLInfoLog( shaders[i], stages[i], "builtin/desktop_stereo" );
			glDeleteObjectARB( shaders[i] );
			shaders[i] = 0;
			break;
		}
	}
	if ( shaders[0] == 0 || shaders[1] == 0 ) {
		for ( int i = 0; i < 2; i++ ) {
			if ( shaders[i] != 0 ) {
				glDeleteObjectARB( shaders[i] );
			}
		}
		return false;
	}

	GLhandleARB program = glCreateProgramObjectARB();
	glAttachObjectARB( program, shaders[0] );
	glAttachObjectARB( program, shaders[1] );
	glLinkProgramARB( program );
	GLint linked = GL_FALSE;
	glGetObjectParameterivARB( program, GL_OBJECT_LINK_STATUS_ARB, &linked );
	if ( linked == GL_FALSE ) {
		RB_PrintGLSLInfoLog( program, "program link", "builtin/desktop_stereo" );
		for ( int i = 0; i < 2; i++ ) {
			glDetachObjectARB( program, shaders[i] );
			glDeleteObjectARB( shaders[i] );
		}
		glDeleteObjectARB( program );
		return false;
	}

	rbStereoProgram = program;
	rbStereoShaders[0] = shaders[0];
	rbStereoShaders[1] = shaders[1];
	rbStereoProgramGeneration = tr.glContextGeneration;
	rbStereoLeftLocation = glGetUniformLocationARB( program, "LeftEye" );
	rbStereoRightLocation = glGetUniformLocationARB( program, "RightEye" );
	rbStereoScreenLocation = glGetUniformLocationARB( program, "ScreenLayer" );
	rbStereoParamsLocation = glGetUniformLocationARB( program, "params" );
	rbStereoScreenWeightLocation = glGetUniformLocationARB( program, "screenWeight" );
	if ( rbStereoLeftLocation < 0 || rbStereoRightLocation < 0 || rbStereoScreenLocation < 0
			|| rbStereoParamsLocation < 0 || rbStereoScreenWeightLocation < 0 ) {
		common->Warning( "GLSL builtin/desktop_stereo is missing required uniforms" );
		RB_FreeDesktopStereoProgram();
		return false;
	}
	rbStereoProgramFailed = false;
	common->Printf( "Loaded built-in GLSL program 'builtin/desktop_stereo'\n" );
	return true;
}

bool RB_DesktopStereo_CompositeAvailable( void ) {
	return glConfig.GLSLProgramAvailable && !rbStereoProgramFailed;
}

bool RB_DesktopStereo_Composite( idImage *left, idImage *right, idImage *screen, int layout,
		int windowWidth, int windowHeight, int eyeHeight, bool eyesDrawn, bool screenDrawn ) {
	if ( windowWidth <= 0 || windowHeight <= 0 || !RB_EnsureDesktopStereoProgram() ) {
		return false;
	}
	// an input the frame did not draw is weighted out; any image stands in
	idImage *fallback = globalImages->blackImage;
	idImage *images[3] = {
		eyesDrawn && left != NULL ? left : fallback,
		eyesDrawn && right != NULL ? right : fallback,
		screenDrawn && screen != NULL ? screen : fallback
	};
	if ( images[0] == NULL || images[1] == NULL || images[2] == NULL ) {
		return false;
	}

	RB_LogComment( "---------- RB_DesktopStereo_Composite ----------\n" );
	glViewport( 0, 0, windowWidth, windowHeight );
	RB_BeginFullscreenPostProcessPass( 0, 0, windowWidth, windowHeight );
	for ( int i = 0; i < 3; i++ ) {
		GL_SelectTexture( i );
		images[i]->Bind();
	}
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( rbStereoProgram );
	glUniform1iARB( rbStereoLeftLocation, 0 );
	glUniform1iARB( rbStereoRightLocation, 1 );
	glUniform1iARB( rbStereoScreenLocation, 2 );
	const GLfloat params[4] = {
		static_cast<GLfloat>( layout ),
		static_cast<GLfloat>( windowHeight ),
		static_cast<GLfloat>( Max( eyeHeight, 1 ) ),
		eyesDrawn ? 1.0f : 0.0f
	};
	glUniform4fvARB( rbStereoParamsLocation, 1, params );
	glUniform1fARB( rbStereoScreenWeightLocation, screenDrawn ? 1.0f : 0.0f );

	RB_DrawFullscreenPostProcessQuadUnitUV();
	glUseProgramObjectARB( 0 );
	for ( int i = 2; i >= 0; i-- ) {
		GL_SelectTexture( i );
		globalImages->BindNull();
	}
	RB_EndFullscreenPostProcessPass();
	return true;
}

/*
=====================
RB_BakeTextureMatrixIntoTexgen
=====================
*/
void RB_BakeTextureMatrixIntoTexgen( idPlane lightProject[3], const float *textureMatrix ) {
	float	genMatrix[16];
	float	final[16];

	genMatrix[0] = lightProject[0][0];
	genMatrix[4] = lightProject[0][1];
	genMatrix[8] = lightProject[0][2];
	genMatrix[12] = lightProject[0][3];

	genMatrix[1] = lightProject[1][0];
	genMatrix[5] = lightProject[1][1];
	genMatrix[9] = lightProject[1][2];
	genMatrix[13] = lightProject[1][3];

	genMatrix[2] = 0;
	genMatrix[6] = 0;
	genMatrix[10] = 0;
	genMatrix[14] = 0;

	genMatrix[3] = lightProject[2][0];
	genMatrix[7] = lightProject[2][1];
	genMatrix[11] = lightProject[2][2];
	genMatrix[15] = lightProject[2][3];

	myGlMultMatrix( genMatrix, backEnd.lightTextureMatrix, final );

	lightProject[0][0] = final[0];
	lightProject[0][1] = final[4];
	lightProject[0][2] = final[8];
	lightProject[0][3] = final[12];

	lightProject[1][0] = final[1];
	lightProject[1][1] = final[5];
	lightProject[1][2] = final[9];
	lightProject[1][3] = final[13];
}

/*
================
RB_PrepareStageTexturing
================
*/
static bool RB_PrepareStageTexturing( const shaderStage_t *pStage, const drawSurf_t *surf, idDrawVert *ac,
	bool fillingDepth ) {
	if ( R_TriHasPrimBatchMesh( surf->geo ) ) {
		if ( tr.backEndRenderer == BE_ARB2 ) {
			RB_ARB2_PrepareStageTexturing( pStage, surf, fillingDepth );
		}
		return true;
	}

	(void)fillingDepth;

	// set privatePolygonOffset if necessary
	if ( pStage->privatePolygonOffset ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * pStage->privatePolygonOffset );
	}

	// set the texture matrix if needed
	if ( pStage->texture.hasMatrix ) {
		RB_LoadShaderTextureMatrix( surf->shaderRegisters, &pStage->texture );
	}

	// texgens
	if ( pStage->texture.texgen == TG_DIFFUSE_CUBE ) {
		glTexCoordPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
	}
	if ( pStage->texture.texgen == TG_SKYBOX_CUBE || pStage->texture.texgen == TG_WOBBLESKY_CUBE ) {
		glTexCoordPointer( 3, GL_FLOAT, 0, vertexCache.Position( surf->dynamicTexCoords ) );
	}
	if ( pStage->texture.texgen == TG_SCREEN ) {
		glEnable( GL_TEXTURE_GEN_S );
		glEnable( GL_TEXTURE_GEN_T );
		glEnable( GL_TEXTURE_GEN_Q );

		float	mat[16], plane[4];
		myGlMultMatrix( surf->space->modelViewMatrix, backEnd.viewDef->projectionMatrix, mat );

		plane[0] = mat[0];
		plane[1] = mat[4];
		plane[2] = mat[8];
		plane[3] = mat[12];
		glTexGenfv( GL_S, GL_OBJECT_PLANE, plane );

		plane[0] = mat[1];
		plane[1] = mat[5];
		plane[2] = mat[9];
		plane[3] = mat[13];
		glTexGenfv( GL_T, GL_OBJECT_PLANE, plane );

		plane[0] = mat[3];
		plane[1] = mat[7];
		plane[2] = mat[11];
		plane[3] = mat[15];
		glTexGenfv( GL_Q, GL_OBJECT_PLANE, plane );
	}

	if ( pStage->texture.texgen == TG_SCREEN2 ) {
		glEnable( GL_TEXTURE_GEN_S );
		glEnable( GL_TEXTURE_GEN_T );
		glEnable( GL_TEXTURE_GEN_Q );

		float	mat[16], plane[4];
		myGlMultMatrix( surf->space->modelViewMatrix, backEnd.viewDef->projectionMatrix, mat );

		plane[0] = mat[0];
		plane[1] = mat[4];
		plane[2] = mat[8];
		plane[3] = mat[12];
		glTexGenfv( GL_S, GL_OBJECT_PLANE, plane );

		plane[0] = mat[1];
		plane[1] = mat[5];
		plane[2] = mat[9];
		plane[3] = mat[13];
		glTexGenfv( GL_T, GL_OBJECT_PLANE, plane );

		plane[0] = mat[3];
		plane[1] = mat[7];
		plane[2] = mat[11];
		plane[3] = mat[15];
		glTexGenfv( GL_Q, GL_OBJECT_PLANE, plane );
	}

	if ( pStage->texture.texgen == TG_GLASSWARP ) {
		if ( tr.backEndRenderer == BE_ARB2 /*|| tr.backEndRenderer == BE_NV30*/ ) {
			if ( !R_BindARBProgram( GL_FRAGMENT_PROGRAM_ARB, FPROG_GLASSWARP, "glasswarp fragment program", false ) ) {
				return false;
			}
			glEnable( GL_FRAGMENT_PROGRAM_ARB );

			GL_SelectTexture( 2 );
			globalImages->scratchImage->Bind();

			GL_SelectTexture( 1 );
			globalImages->scratchImage2->Bind();

			glEnable( GL_TEXTURE_GEN_S );
			glEnable( GL_TEXTURE_GEN_T );
			glEnable( GL_TEXTURE_GEN_Q );

			float	mat[16], plane[4];
			myGlMultMatrix( surf->space->modelViewMatrix, backEnd.viewDef->projectionMatrix, mat );

			plane[0] = mat[0];
			plane[1] = mat[4];
			plane[2] = mat[8];
			plane[3] = mat[12];
			glTexGenfv( GL_S, GL_OBJECT_PLANE, plane );

			plane[0] = mat[1];
			plane[1] = mat[5];
			plane[2] = mat[9];
			plane[3] = mat[13];
			glTexGenfv( GL_T, GL_OBJECT_PLANE, plane );

			plane[0] = mat[3];
			plane[1] = mat[7];
			plane[2] = mat[11];
			plane[3] = mat[15];
			glTexGenfv( GL_Q, GL_OBJECT_PLANE, plane );

			GL_SelectTexture( 0 );
		}
	}

	if ( pStage->texture.texgen == TG_REFLECT_CUBE ) {
		if ( tr.backEndRenderer == BE_ARB2 ) {
			// see if there is also a bump map specified
			const shaderStage_t *bumpStage = surf->material->GetBumpStage();
			if ( bumpStage ) {
				if ( !R_BindARBProgram( GL_FRAGMENT_PROGRAM_ARB, FPROG_BUMPY_ENVIRONMENT, "bumpy environment fragment program", false ) ||
					!R_BindARBProgram( GL_VERTEX_PROGRAM_ARB, VPROG_BUMPY_ENVIRONMENT, "bumpy environment vertex program", false ) ) {
					return false;
				}

				// per-pixel reflection mapping with bump mapping
				GL_SelectTexture( 1 );
				bumpStage->texture.image->Bind();
				GL_SelectTexture( 0 );

				glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
				glVertexAttribPointerARB( 10, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT1_OFFSET ) );
				glVertexAttribPointerARB( 9, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT0_OFFSET ) );

				glEnableVertexAttribArrayARB( 9 );
				glEnableVertexAttribArrayARB( 10 );
				glEnableClientState( GL_NORMAL_ARRAY );

				// Program env 5, 6, 7, 8 have been set in RB_SetProgramEnvironmentSpace

				glEnable( GL_FRAGMENT_PROGRAM_ARB );
				glEnable( GL_VERTEX_PROGRAM_ARB );
			} else {
				if ( !R_BindARBProgram( GL_FRAGMENT_PROGRAM_ARB, FPROG_ENVIRONMENT, "environment fragment program", false ) ||
					!R_BindARBProgram( GL_VERTEX_PROGRAM_ARB, VPROG_ENVIRONMENT, "environment vertex program", false ) ) {
					return false;
				}

				// per-pixel reflection mapping without a normal map
				glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
				glEnableClientState( GL_NORMAL_ARRAY );

				glEnable( GL_FRAGMENT_PROGRAM_ARB );
				glEnable( GL_VERTEX_PROGRAM_ARB );
			}
		} else {
			glEnable( GL_TEXTURE_GEN_S );
			glEnable( GL_TEXTURE_GEN_T );
			glEnable( GL_TEXTURE_GEN_R );
			glTexGenf( GL_S, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP_EXT );
			glTexGenf( GL_T, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP_EXT );
			glTexGenf( GL_R, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP_EXT );
			glEnableClientState( GL_NORMAL_ARRAY );
			glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );

			glMatrixMode( GL_TEXTURE );
			float	mat[16];

			R_TransposeGLMatrix( backEnd.viewDef->worldSpace.modelViewMatrix, mat );

			glLoadMatrixf( mat );
			glMatrixMode( GL_MODELVIEW );
		}
	}

	return true;
}

bool RB_PrepareStageTexturing( const shaderStage_t *pStage, const drawSurf_t *surf, idDrawVert *ac ) {
	return RB_PrepareStageTexturing( pStage, surf, ac, false );
}

/*
================
RB_FinishStageTexturing
================
*/
void RB_FinishStageTexturing( const shaderStage_t *pStage, const drawSurf_t *surf, idDrawVert *ac ) {
	if ( R_TriHasPrimBatchMesh( surf->geo ) ) {
		RB_ARB2_DisableStageTexturing( pStage, surf );
		return;
	}

	// unset privatePolygonOffset if necessary
	if ( pStage->privatePolygonOffset && !surf->material->TestMaterialFlag(MF_POLYGONOFFSET) ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}

	if ( pStage->texture.texgen == TG_DIFFUSE_CUBE || pStage->texture.texgen == TG_SKYBOX_CUBE
		|| pStage->texture.texgen == TG_WOBBLESKY_CUBE ) {
		glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
	}

	if ( pStage->texture.texgen == TG_SCREEN ) {
		glDisable( GL_TEXTURE_GEN_S );
		glDisable( GL_TEXTURE_GEN_T );
		glDisable( GL_TEXTURE_GEN_Q );
	}
	if ( pStage->texture.texgen == TG_SCREEN2 ) {
		glDisable( GL_TEXTURE_GEN_S );
		glDisable( GL_TEXTURE_GEN_T );
		glDisable( GL_TEXTURE_GEN_Q );
	}

	if ( pStage->texture.texgen == TG_GLASSWARP ) {
		if ( tr.backEndRenderer == BE_ARB2 /*|| tr.backEndRenderer == BE_NV30*/ ) {
			GL_SelectTexture( 2 );
			globalImages->BindNull();

			GL_SelectTexture( 1 );
			if ( pStage->texture.hasMatrix ) {
				RB_LoadShaderTextureMatrix( surf->shaderRegisters, &pStage->texture );
			}
			glDisable( GL_TEXTURE_GEN_S );
			glDisable( GL_TEXTURE_GEN_T );
			glDisable( GL_TEXTURE_GEN_Q );
			glDisable( GL_FRAGMENT_PROGRAM_ARB );
			globalImages->BindNull();
			GL_SelectTexture( 0 );
		}
	}

	if ( pStage->texture.texgen == TG_REFLECT_CUBE ) {
		if ( tr.backEndRenderer == BE_ARB2 ) {
			// see if there is also a bump map specified
			const shaderStage_t *bumpStage = surf->material->GetBumpStage();
			if ( bumpStage ) {
				// per-pixel reflection mapping with bump mapping
				GL_SelectTexture( 1 );
				globalImages->BindNull();
				GL_SelectTexture( 0 );

				glDisableVertexAttribArrayARB( 9 );
				glDisableVertexAttribArrayARB( 10 );
			} else {
				// per-pixel reflection mapping without bump mapping
			}

			glDisableClientState( GL_NORMAL_ARRAY );
			glDisable( GL_FRAGMENT_PROGRAM_ARB );
			glDisable( GL_VERTEX_PROGRAM_ARB );
			// Fixme: Hack to get around an apparent bug in ATI drivers.  Should remove as soon as it gets fixed.
			glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );
		} else {
			glDisable( GL_TEXTURE_GEN_S );
			glDisable( GL_TEXTURE_GEN_T );
			glDisable( GL_TEXTURE_GEN_R );
			glTexGenf( GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
			glTexGenf( GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
			glTexGenf( GL_R, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR );
			glDisableClientState( GL_NORMAL_ARRAY );

			glMatrixMode( GL_TEXTURE );
			glLoadIdentity();
			glMatrixMode( GL_MODELVIEW );
		}
	}

	if ( pStage->texture.hasMatrix ) {
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
	}
}

enum rbSoftParticleUniformIndex_t {
	RB_SOFT_PARTICLE_UNIFORM_STAGE_COLOR = 0,
	RB_SOFT_PARTICLE_UNIFORM_VERTEX_COLOR_MODE,
	RB_SOFT_PARTICLE_UNIFORM_DEPTH_PROJECTION,
	RB_SOFT_PARTICLE_UNIFORM_VIEWPORT_ORIGIN,
	RB_SOFT_PARTICLE_UNIFORM_INV_DEPTH_TEX_SIZE,
	RB_SOFT_PARTICLE_UNIFORM_FADE_DISTANCE,
	RB_SOFT_PARTICLE_UNIFORM_ADDITIVE_BLEND,
	RB_SOFT_PARTICLE_UNIFORM_COUNT
};

static newShaderStage_t rbSoftParticleStage;
static bool rbSoftParticleStageInitialized = false;

static void RB_InitSoftParticleStage( void ) {
	if ( rbSoftParticleStageInitialized ) {
		return;
	}

	memset( &rbSoftParticleStage, 0, sizeof( rbSoftParticleStage ) );
	rbSoftParticleStage.glslProgram = true;
	// A shared program carries the record of what its uniforms hold, so the
	// values that are the same for every particle stage of a view (the two
	// sampler units, the depth projection, the viewport origin, the depth
	// image's size and the fade distance) are uploaded once, not once a stage.
	// Every write to this program goes through RB_GLSLStageUniform /
	// RB_GLSLStageSampler; r_glslSkipRedundantUniforms 0 uploads them all again.
	rbSoftParticleStage.glslProgramShareable = true;
	idStr::Copynz( rbSoftParticleStage.glslProgramName, "soft_particle.fs", sizeof( rbSoftParticleStage.glslProgramName ) );

	static const rbBuiltinUniformDef_t uniforms[RB_SOFT_PARTICLE_UNIFORM_COUNT] = {
		{ "stageColor", 4 },
		{ "vertexColorMode", 1 },
		{ "depthProjection", 2 },
		{ "viewportOrigin", 2 },
		{ "invDepthTexSize", 2 },
		{ "fadeDistance", 1 },
		{ "additiveBlend", 1 }
	};

	rbSoftParticleStage.numShaderParms = RB_SOFT_PARTICLE_UNIFORM_COUNT;
	for ( int i = 0; i < RB_SOFT_PARTICLE_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbSoftParticleStage.shaderParmNames[i], uniforms[i].name, sizeof( rbSoftParticleStage.shaderParmNames[i] ) );
		rbSoftParticleStage.shaderParmNumRegisters[i] = uniforms[i].components;
	}

	rbSoftParticleStage.numShaderTextures = 2;
	idStr::Copynz( rbSoftParticleStage.shaderTextureNames[0], "ParticleTexture", sizeof( rbSoftParticleStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbSoftParticleStage.shaderTextureNames[1], "SceneDepth", sizeof( rbSoftParticleStage.shaderTextureNames[1] ) );

	rbSoftParticleStageInitialized = true;
}

static bool RB_SoftParticleBlendSupported( int drawStateBits ) {
	const int blendBits = drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
	return blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
		|| blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
}

static bool RB_SoftParticleStageContractSupported( const drawSurf_t *surf, const shaderStage_t *pStage ) {
	if ( surf == NULL || pStage == NULL || surf->geo == NULL ) {
		return false;
	}
	if ( ( surf->dsFlags & DSF_BSE_EFFECT ) == 0 || ( surf->geo->surfaceFlags & STF_SOFT_PARTICLE_CANDIDATE ) == 0 ) {
		return false;
	}
	// The fade compares this fragment's depth against the scene depth buffer, so
	// it is only meaningful for surfaces whose depth is in the same range as the
	// world's.  A weapon or model depth hack rewrites the projection for its
	// space, so effects bolted to the view weapon - nailgun glow, muzzle work,
	// weapon display glow - would fade against depths they cannot be compared
	// with, washing out and flickering as the gun bobs.  RB_SSAOWorldDepthSurfFilter
	// excludes them from its depth read for the same reason.
	if ( surf->space == NULL || surf->space->weaponDepthHack ||
			surf->space->modelDepthHack != 0.0f ) {
		return false;
	}
	if ( R_TriHasPrimBatchMesh( surf->geo ) || pStage->newStage != NULL ) {
		return false;
	}
	if ( pStage->lighting != SL_AMBIENT || pStage->hasAlphaTest ) {
		return false;
	}
	if ( pStage->texture.image == NULL && pStage->texture.cinematic == NULL ) {
		return false;
	}
	if ( pStage->texture.texgen != TG_EXPLICIT && pStage->texture.texgen != TG_POT_CORRECTION ) {
		return false;
	}
	if ( !RB_SoftParticleBlendSupported( pStage->drawStateBits ) ) {
		return false;
	}

	const idMaterial *shader = surf->material;
	if ( shader == NULL || shader->GetSort() < SS_FAR || shader->GetSort() >= SS_POST_PROCESS ) {
		return false;
	}

	return true;
}

static bool RB_SoftParticleStageVisible( const shaderStage_t *pStage, const float *regs ) {
	if ( pStage == NULL ) {
		return false;
	}
	if ( regs != NULL && regs[ pStage->conditionRegister ] == 0.0f ) {
		return false;
	}

	const int blendBits = pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
	if ( regs != NULL ) {
		const float r = regs[ pStage->color.registers[0] ];
		const float g = regs[ pStage->color.registers[1] ];
		const float b = regs[ pStage->color.registers[2] ];
		const float a = regs[ pStage->color.registers[3] ];
		if ( blendBits == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE )
			&& r <= 0.0f && g <= 0.0f && b <= 0.0f ) {
			return false;
		}
		if ( blendBits == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
			&& a <= 0.0f ) {
			return false;
		}
	}

	return true;
}

bool RB_DrawSurfHasSoftParticleStage( const drawSurf_t *surf ) {
	if ( !R_SoftParticlesEnabled() || !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	if ( surf == NULL || surf->material == NULL || surf->geo == NULL ) {
		return false;
	}
	const idMaterial *shader = surf->material;
	if ( !shader->HasAmbient() ) {
		return false;
	}

	const float *regs = surf->shaderRegisters;
	const int stageCount = shader->GetNumStages();
	for ( int stage = 0; stage < stageCount; ++stage ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( RB_SoftParticleStageContractSupported( surf, pStage ) && RB_SoftParticleStageVisible( pStage, regs ) ) {
			return true;
		}
	}

	return false;
}

static bool RB_SoftParticleStageEligible( const drawSurf_t *surf, const shaderStage_t *pStage ) {
	if ( !R_SoftParticlesEnabled() || !glConfig.GLSLProgramAvailable ) {
		return false;
	}
	if ( globalImages == NULL || globalImages->currentDepthImage == NULL || backEnd.viewDef == NULL ) {
		return false;
	}
	// A mirror's oblique near plane (R_SetupObliqueNearPlane) makes depth
	// depend on more than eye z, so the fade's linearised depth would be wrong:
	// such a view draws its particles plain, on both renderers.
	if ( backEnd.viewDef->obliqueNearPlane ) {
		return false;
	}

	return RB_SoftParticleStageContractSupported( surf, pStage );
}

static float RB_SoftParticleVertexColorModeValue( stageVertexColor_t vertexColor ) {
	switch ( vertexColor ) {
	case SVC_MODULATE:
		return 1.0f;
	case SVC_INVERSE_MODULATE:
		return 2.0f;
	case SVC_IGNORE:
	default:
		return 0.0f;
	}
}

// The current-depth image is only ever sampled with depth comparison disabled,
// and texture parameters persist on the texture object across respecification,
// so set them once per storage generation instead of on every draw that samples
// it. Nothing sets GL_TEXTURE_COMPARE_MODE to anything but GL_NONE on this image.
static void RB_EnsureCurrentDepthSampledPlain( idImage *depthImage ) {
	static const idImage *lastImage = NULL;
	static uint64_t lastGeneration = 0;
	const uint64_t generation = depthImage->GetStorageGeneration();
	if ( depthImage == lastImage && generation == lastGeneration ) {
		return;
	}
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
	lastImage = depthImage;
	lastGeneration = generation;
}

/*
==================
RB_PrepareHeatHazeSceneDepth

The rewritten heat-haze programs (ARBHeatHazeDepthReject.h) read the scene
depth on texture[oq4arbhaze::TEXTURE_UNIT]. Capture it if this view has not
yet, while no stage state is bound; RB_BindHeatHazeSceneDepth binds it. The
bottom presets make no capture for the haze alone (R_HeatHazeDepthRejectCaptures).
==================
*/
static void RB_PrepareHeatHazeSceneDepth( void ) {
	if ( !R_HeatHazeDepthRejectCaptures() || backEnd.currentDepthCopied
		|| globalImages == NULL || globalImages->currentDepthImage == NULL || backEnd.viewDef == NULL ) {
		return;
	}
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
}

/*
==================
RB_BindHeatHazeSceneDepth

A white texture in place of the depth turns the test off: a depth of 1.0 is
never nearer than the haze, so every refracted read keeps its offset.
==================
*/
static void RB_BindHeatHazeSceneDepth( void ) {
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	idImage *depthImage = globalImages->currentDepthImage;
	const bool useDepth = R_HeatHazeDepthRejectEnabled() && backEnd.currentDepthCopied
		&& depthImage != NULL && depthImage->GetOpts().width > 0 && depthImage->GetOpts().height > 0
		&& viewportWidth > 0 && viewportHeight > 0;

	float parm[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
	GL_SelectTexture( oq4arbhaze::TEXTURE_UNIT );
	if ( useDepth ) {
		depthImage->Bind();
		RB_EnsureCurrentDepthSampledPlain( depthImage );
		parm[0] = static_cast<float>( viewportWidth ) / static_cast<float>( depthImage->GetOpts().width );
		parm[1] = static_cast<float>( viewportHeight ) / static_cast<float>( depthImage->GetOpts().height );
	} else {
		globalImages->whiteImage->Bind();
	}
	glProgramLocalParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, oq4arbhaze::LOCAL_INDEX, parm );
}

static bool RB_TryDrawSoftParticleStage( const drawSurf_t *surf, const shaderStage_t *pStage, const float *regs, const srfTriangles_t *tri, idDrawVert *ac, int stage, const float color[4] ) {
	if ( !RB_SoftParticleStageEligible( surf, pStage ) ) {
		return false;
	}

	RB_InitSoftParticleStage();
	if ( !R_ValidateGLSLProgram( &rbSoftParticleStage ) ) {
		return false;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return false;
	}

	if ( !backEnd.currentDepthCopied ) {
		RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
	}

	idImage *depthImage = globalImages->currentDepthImage;
	if ( depthImage == NULL || !backEnd.currentDepthCopied ) {
		return false;
	}

	const int depthTextureWidth = depthImage->GetOpts().width;
	const int depthTextureHeight = depthImage->GetOpts().height;
	if ( depthTextureWidth <= 0 || depthTextureHeight <= 0 ) {
		return false;
	}

	const bool useColorArray = pStage->vertexColor != SVC_IGNORE;
	if ( useColorArray ) {
		RB_SetStageVertexColorPointer( surf, stage, ac );
		glEnableClientState( GL_COLOR_ARRAY );
	} else {
		glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	}

	GL_SelectTexture( 0 );
	RB_BindVariableStageImage( &pStage->texture, regs );
	GL_State( pStage->drawStateBits );

	if ( !RB_PrepareStageTexturing( pStage, surf, ac ) ) {
		RB_FinishStageTexturing( pStage, surf, ac );
		if ( useColorArray ) {
			glDisableClientState( GL_COLOR_ARRAY );
		}
		return false;
	}

	GL_SelectTexture( 1 );
	depthImage->Bind();
	RB_EnsureCurrentDepthSampledPlain( depthImage );
	GL_SelectTexture( 0 );

	if ( glConfig.ARBVertexProgramAvailable ) {
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}
	if ( glConfig.ARBFragmentProgramAvailable ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
	}
	glUseProgramObjectARB( (GLhandleARB)rbSoftParticleStage.glslProgramObject );

	RB_GLSLStageSampler( &rbSoftParticleStage, rbSoftParticleStage.shaderTextureLocations[0], 0 );
	RB_GLSLStageSampler( &rbSoftParticleStage, rbSoftParticleStage.shaderTextureLocations[1], 1 );

	const GLfloat depthProjection[2] = {
		backEnd.viewDef->projectionMatrix[10],
		backEnd.viewDef->projectionMatrix[14]
	};
	const GLfloat viewportOrigin[2] = {
		static_cast<GLfloat>( backEnd.viewDef->viewport.x1 ),
		static_cast<GLfloat>( backEnd.viewDef->viewport.y1 )
	};
	const GLfloat invDepthTexSize[2] = {
		1.0f / static_cast<GLfloat>( depthTextureWidth ),
		1.0f / static_cast<GLfloat>( depthTextureHeight )
	};
	const GLfloat fadeDistance = idMath::ClampFloat( 1.0f, 512.0f, r_softParticleFadeDistance.GetFloat() );
	const GLfloat vertexColorMode = RB_SoftParticleVertexColorModeValue( pStage->vertexColor );
	const GLfloat additiveBlend =
		( ( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS ) ) == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) )
		? 1.0f
		: 0.0f;

	const int *locations = rbSoftParticleStage.shaderParmLocations;
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_STAGE_COLOR], 4, color );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_VERTEX_COLOR_MODE], 1, &vertexColorMode );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_DEPTH_PROJECTION], 2, depthProjection );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_VIEWPORT_ORIGIN], 2, viewportOrigin );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_INV_DEPTH_TEX_SIZE], 2, invDepthTexSize );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_FADE_DISTANCE], 1, &fadeDistance );
	RB_GLSLStageUniform( &rbSoftParticleStage, locations[RB_SOFT_PARTICLE_UNIFORM_ADDITIVE_BLEND], 1, &additiveBlend );

	RB_DrawElementsWithCounters( tri );

	glUseProgramObjectARB( 0 );
	GL_SelectTexture( 1 );
	globalImages->BindNull();
	GL_SelectTexture( 0 );
	RB_FinishStageTexturing( pStage, surf, ac );

	if ( useColorArray ) {
		glDisableClientState( GL_COLOR_ARRAY );
	}

	return true;
}

enum rbRVSpecialDepthUniformIndex_t {
	RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE = 0,
	RB_RVSPECIAL_DEPTH_UNIFORM_COUNT
};

enum rbRVSpecialBlurUniformIndex_t {
	RB_RVSPECIAL_BLUR_UNIFORM_TEXTURE_SCALE = 0,
	RB_RVSPECIAL_BLUR_UNIFORM_SAMPLE_DIST,
	RB_RVSPECIAL_BLUR_UNIFORM_COUNT
};

enum rbRVSpecialMedLabsUniformIndex_t {
	RB_RVSPECIAL_MEDLABS_UNIFORM_RANGE = 0,
	RB_RVSPECIAL_MEDLABS_UNIFORM_FOCUS,
	RB_RVSPECIAL_MEDLABS_UNIFORM_SCROLL,
	RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_COLOR,
	RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_PERCENT,
	RB_RVSPECIAL_MEDLABS_UNIFORM_COUNT
};

enum rbRVSpecialALUniformIndex_t {
	RB_RVSPECIAL_AL_UNIFORM_DISTANCE_SCALE = 0,
	RB_RVSPECIAL_AL_UNIFORM_LIGHT_LOC,
	RB_RVSPECIAL_AL_UNIFORM_LIGHT_COLOR,
	RB_RVSPECIAL_AL_UNIFORM_LIGHT_SIZE,
	RB_RVSPECIAL_AL_UNIFORM_LIGHT_MIN_DISTANCE,
	RB_RVSPECIAL_AL_UNIFORM_COUNT
};

static newShaderStage_t rbRVSpecialDepthStage;
static newShaderStage_t rbRVSpecialBlurStage;
static newShaderStage_t rbRVSpecialMedLabsStage;
static newShaderStage_t rbRVSpecialALStage;
static bool rbRVSpecialStagesInitialized = false;
static bool rbRVSpecialBlurPrepared = false;
static bool rbRVSpecialALPrepared = false;
static bool rbRVSpecialCaptureUsesDiffuseImage = false;
static int rbRVSpecialActiveMask = 0;
static specialEffectsState_t rbRVSpecialEffects;
static const viewDef_t *rbRVSpecialCommandView = NULL;
static int rbRVSpecialCommandFrame = -1;

static void RB_InitRVSpecialStages( void ) {
	if ( rbRVSpecialStagesInitialized ) {
		return;
	}

	memset( &rbRVSpecialDepthStage, 0, sizeof( rbRVSpecialDepthStage ) );
	rbRVSpecialDepthStage.glslProgram = true;
	idStr::Copynz( rbRVSpecialDepthStage.glslProgramName, "rvspecial_depth.fs", sizeof( rbRVSpecialDepthStage.glslProgramName ) );
	rbRVSpecialDepthStage.numShaderParms = RB_RVSPECIAL_DEPTH_UNIFORM_COUNT;
	idStr::Copynz( rbRVSpecialDepthStage.shaderParmNames[RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE], "distanceScale",
		sizeof( rbRVSpecialDepthStage.shaderParmNames[RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE] ) );
	rbRVSpecialDepthStage.shaderParmNumRegisters[RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE] = 1;
	rbRVSpecialDepthStage.numShaderTextures = 1;
	idStr::Copynz( rbRVSpecialDepthStage.shaderTextureNames[0], "Image", sizeof( rbRVSpecialDepthStage.shaderTextureNames[0] ) );

	memset( &rbRVSpecialBlurStage, 0, sizeof( rbRVSpecialBlurStage ) );
	rbRVSpecialBlurStage.glslProgram = true;
	idStr::Copynz( rbRVSpecialBlurStage.glslProgramName, "rvspecial_blur.fs", sizeof( rbRVSpecialBlurStage.glslProgramName ) );
	static const rbBuiltinUniformDef_t blurUniforms[RB_RVSPECIAL_BLUR_UNIFORM_COUNT] = {
		{ "textureScale", 2 },
		{ "sampleDist", 1 }
	};
	rbRVSpecialBlurStage.numShaderParms = RB_RVSPECIAL_BLUR_UNIFORM_COUNT;
	for ( int i = 0; i < RB_RVSPECIAL_BLUR_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbRVSpecialBlurStage.shaderParmNames[i], blurUniforms[i].name,
			sizeof( rbRVSpecialBlurStage.shaderParmNames[i] ) );
		rbRVSpecialBlurStage.shaderParmNumRegisters[i] = blurUniforms[i].components;
	}
	rbRVSpecialBlurStage.numShaderTextures = 1;
	idStr::Copynz( rbRVSpecialBlurStage.shaderTextureNames[0], "Image", sizeof( rbRVSpecialBlurStage.shaderTextureNames[0] ) );

	memset( &rbRVSpecialMedLabsStage, 0, sizeof( rbRVSpecialMedLabsStage ) );
	rbRVSpecialMedLabsStage.glslProgram = true;
	idStr::Copynz( rbRVSpecialMedLabsStage.glslProgramName, "rvspecial_medlabs.fs", sizeof( rbRVSpecialMedLabsStage.glslProgramName ) );
	static const rbBuiltinUniformDef_t medlabsUniforms[RB_RVSPECIAL_MEDLABS_UNIFORM_COUNT] = {
		{ "effectRange", 1 },
		{ "focus", 1 },
		{ "scroll", 1 },
		{ "approachColor", 4 },
		{ "approachPercent", 1 }
	};
	rbRVSpecialMedLabsStage.numShaderParms = RB_RVSPECIAL_MEDLABS_UNIFORM_COUNT;
	for ( int i = 0; i < RB_RVSPECIAL_MEDLABS_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbRVSpecialMedLabsStage.shaderParmNames[i], medlabsUniforms[i].name,
			sizeof( rbRVSpecialMedLabsStage.shaderParmNames[i] ) );
		rbRVSpecialMedLabsStage.shaderParmNumRegisters[i] = medlabsUniforms[i].components;
	}
	rbRVSpecialMedLabsStage.numShaderTextures = 2;
	idStr::Copynz( rbRVSpecialMedLabsStage.shaderTextureNames[0], "Depth", sizeof( rbRVSpecialMedLabsStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbRVSpecialMedLabsStage.shaderTextureNames[1], "Blur1", sizeof( rbRVSpecialMedLabsStage.shaderTextureNames[1] ) );

	memset( &rbRVSpecialALStage, 0, sizeof( rbRVSpecialALStage ) );
	rbRVSpecialALStage.glslProgram = true;
	idStr::Copynz( rbRVSpecialALStage.glslProgramName, "rvspecial_al.fs", sizeof( rbRVSpecialALStage.glslProgramName ) );
	static const rbBuiltinUniformDef_t alUniforms[RB_RVSPECIAL_AL_UNIFORM_COUNT] = {
		{ "distanceScale", 1 },
		{ "LightLoc", 3 },
		{ "LightColor", 4 },
		{ "LightSize", 1 },
		{ "LightMinDistance", 1 }
	};
	rbRVSpecialALStage.numShaderParms = RB_RVSPECIAL_AL_UNIFORM_COUNT;
	for ( int i = 0; i < RB_RVSPECIAL_AL_UNIFORM_COUNT; i++ ) {
		idStr::Copynz( rbRVSpecialALStage.shaderParmNames[i], alUniforms[i].name,
			sizeof( rbRVSpecialALStage.shaderParmNames[i] ) );
		rbRVSpecialALStage.shaderParmNumRegisters[i] = alUniforms[i].components;
	}
	rbRVSpecialALStage.numShaderTextures = 2;
	idStr::Copynz( rbRVSpecialALStage.shaderTextureNames[0], "RT", sizeof( rbRVSpecialALStage.shaderTextureNames[0] ) );
	idStr::Copynz( rbRVSpecialALStage.shaderTextureNames[1], "LightImage", sizeof( rbRVSpecialALStage.shaderTextureNames[1] ) );

	rbRVSpecialStagesInitialized = true;
}

static idImage *RB_CreateOrUpdateSpecialImage( const char *name, int width, int height, textureFormat_t format, textureFilter_t filter ) {
	idImageOpts opts;
	memset( &opts, 0, sizeof( opts ) );
	opts.textureType = TT_2D;
	opts.format = format;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	return tr.CreateImage( name, &opts, filter );
}

static bool RB_EnsureRVSpecialBlurResources( void ) {
	const int width = 256;
	const int height = 256;

	tr.specialBlurDepthImage = RB_CreateOrUpdateSpecialImage( "DepthTexture", width, height, FMT_RGBA16F, TF_LINEAR );
	tr.specialBlurDepthStencilImage = RB_CreateOrUpdateSpecialImage( "_rvspecialBlurDepthDS", width, height, FMT_DEPTH_STENCIL, TF_NEAREST );
	tr.specialBlurImage = RB_CreateOrUpdateSpecialImage( "BlurTexture1", width, height, FMT_RGBA16F, TF_LINEAR );
	if ( tr.specialBlurDepthImage == NULL || tr.specialBlurDepthStencilImage == NULL || tr.specialBlurImage == NULL ) {
		return false;
	}

	if ( tr.specialBlurDepthRenderTexture == NULL ) {
		tr.specialBlurDepthRenderTexture = tr.CreateRenderTexture( tr.specialBlurDepthImage, tr.specialBlurDepthStencilImage );
	} else if ( tr.specialBlurDepthRenderTexture->GetWidth() != width || tr.specialBlurDepthRenderTexture->GetHeight() != height ) {
		tr.ResizeRenderTexture( tr.specialBlurDepthRenderTexture, width, height );
	}

	if ( tr.specialBlurRenderTexture == NULL ) {
		tr.specialBlurRenderTexture = tr.CreateRenderTexture( tr.specialBlurImage, NULL );
	} else if ( tr.specialBlurRenderTexture->GetWidth() != width || tr.specialBlurRenderTexture->GetHeight() != height ) {
		tr.ResizeRenderTexture( tr.specialBlurRenderTexture, width, height );
	}

	return tr.specialBlurDepthRenderTexture != NULL && tr.specialBlurRenderTexture != NULL;
}

static bool RB_EnsureRVSpecialALResources( void ) {
	const int width = 512;
	const int height = 512;

	tr.specialALDepthImage = RB_CreateOrUpdateSpecialImage( "_rvspecialALDepth", width, height, FMT_RGBA16F, TF_NEAREST );
	tr.specialALDepthStencilImage = RB_CreateOrUpdateSpecialImage( "_rvspecialALDepthDS", width, height, FMT_DEPTH_STENCIL, TF_NEAREST );
	if ( tr.specialALDepthImage == NULL || tr.specialALDepthStencilImage == NULL ) {
		return false;
	}

	if ( tr.specialALDepthRenderTexture == NULL ) {
		tr.specialALDepthRenderTexture = tr.CreateRenderTexture( tr.specialALDepthImage, tr.specialALDepthStencilImage );
	} else if ( tr.specialALDepthRenderTexture->GetWidth() != width || tr.specialALDepthRenderTexture->GetHeight() != height ) {
		tr.ResizeRenderTexture( tr.specialALDepthRenderTexture, width, height );
	}

	if ( tr.specialALLightImage == NULL ) {
		tr.specialALLightImage = globalImages->ImageFromFile( "gfx/lights/round.tga", TF_LINEAR, TR_CLAMP, TD_DEFAULT );
	}

	return tr.specialALDepthRenderTexture != NULL && tr.specialALLightImage != NULL;
}

static void RB_RVSpecialRestoreDrawingView( void ) {
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;

	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	glLoadIdentity();
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	glViewport(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	glScissor(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
	backEnd.currentScissor = backEnd.viewDef->scissor;

	GL_State( GLS_DEPTHFUNC_EQUAL );
	if ( backEnd.viewDef->viewEntitys ) {
		glEnable( GL_DEPTH_TEST );
		glEnable( GL_STENCIL_TEST );
	} else {
		glDisable( GL_DEPTH_TEST );
		glDisable( GL_STENCIL_TEST );
	}

	backEnd.glState.faceCulling = -1;
	GL_Cull( CT_FRONT_SIDED );
	backEnd.glState.forceGlState = true;
}

static bool RB_SetRVSpecialOrthoForView( void );

static void RB_DestroyPostProcessRenderTexture( idRenderTexture *&renderTexture ) {
	if ( renderTexture == NULL ) {
		return;
	}
	tr.DestroyRenderTexture( renderTexture );
	renderTexture = NULL;
}

static void RB_FreeBuiltinMaterialGLSLPrograms() {
	newShaderStage_t *stages[] = {
		&rbLightGridIndirectStage, &rbPlayerRimlightStage, &rbPlayerOutlineStage,
		&rbCelOutlineStage, &rbSSAOStage, &rbMotionBlurStage, &rbMotionVectorStage,
		&rbBloomExtractStage, &rbBloomDownsampleStage, &rbBloomBlurStage,
		&rbHDRLuminanceStage, &rbBloomCompositeStage, &rbResolutionScaleStage,
		&rbCRTStage, &rbUnderwaterStage, &rbSoftParticleStage, &rbDofStage,
		&rbRVSpecialDepthStage, &rbRVSpecialBlurStage, &rbRVSpecialMedLabsStage, &rbRVSpecialALStage
	};
	for ( newShaderStage_t *stage : stages ) { RB_FreeGLSLProgram( stage ); }
}

void R_ReloadGLSLPrograms_f( const idCmdArgs &args ) {
	(void)args;
	int count = 0;
	for ( int i = 0; i < declManager->GetNumDecls( DECL_MATERIAL ); ++i ) {
		const idMaterial *material = static_cast<const idMaterial *>( declManager->DeclByIndex( DECL_MATERIAL, i, false ) );
		if ( material == NULL ) { continue; }
		for ( int j = 0; j < material->GetNumStages(); ++j ) {
			newShaderStage_t *stage = material->GetStage( j )->newStage;
			if ( stage != NULL && stage->glslProgram ) { RB_FreeGLSLProgram( stage ); ++count; }
		}
	}
	RB_FreeBuiltinMaterialGLSLPrograms();
	common->Printf( "GLSL material programs: invalidated %d authored stages; reload on use\n", count );
}

void RB_ShutdownScenePostProcess( void ) {
	RB_FreeTemporalResolveProgram();
	RB_FreeSceneDepthAwarePresentProgram();
	RB_ResetBackendTemporalHistory( true );
	rbTemporalResolveHistoryWriteFrame = -1;
	rbTemporalResolveHistoryWriteTarget = NULL;
	rbTemporalResolveNeedsReprime = false;
	rbTemporalResolveRejectedGeneration = 0;
	RB_ClearTemporalDepthStamps();

	RB_FreeBuiltinMaterialGLSLPrograms();
	RB_FreeColorMappingProgram();
	RB_FreeDesktopStereoProgram();

	RB_Volumetric_GL_Shutdown();
	RB_DestroyPostProcessRenderTexture( rbSceneRenderTexture );
	rbSceneRenderTextureSamples = -1;
	RB_DestroyPostProcessRenderTexture( rbWindowViewRenderTexture );
	RB_DestroyPostProcessRenderTexture( rbWindowViewResolveRenderTexture );
	rbWindowViewResolveImage = NULL;
	rbWindowViewColorImage = NULL;
	rbWindowViewDepthImage = NULL;
	rbWindowViewWidth = rbWindowViewHeight = rbWindowViewSamples = 0;
	rbWindowViewWarned = false;
	rbWindowViewMirroredFramebuffer = 0;
	rbWindowViewSeedRefusedTarget = NULL;
	rbWindowViewSeedRefusedGen = -1;
	rbWindowViewRefusedWidth = rbWindowViewRefusedHeight = rbWindowViewRefusedSamples = 0;
	rbWindowViewRefusedGen = -1;
	rbSceneColorImage = NULL;
	rbSceneDepthStencilImage = NULL;
	rbSceneRenderTargetClearedFrame = -1;
	rbSceneRenderTargetPreserveDepthImage = NULL;
	rbSceneRenderTargetPreserveFarDepthFrame = -1;
	rbSceneRenderTargetPreserveFarDepthView = NULL;
	rbSceneRenderTargetBackdropImportedFrame = -1;
	rbSceneRenderTargetBackdropImportedView = NULL;
	rbPortalSkyBackdropFrame = -1;
	rbPortalSkyBackdropImage = NULL;
	rbSceneRenderTargetPortalSkyFrame = -1;
	rbSceneRenderTargetPortalSkyViewport.Clear();
	rbSceneRenderTargetPortalSkyWidth = 0;
	rbSceneRenderTargetPortalSkyHeight = 0;
	rbSceneRenderTargetPortalSkyTarget = NULL;
	rbSceneRenderTargetPreserveDepthFrame = -1;
	rbSceneRenderTargetPreserveDepthTarget = NULL;
	rbSceneRenderTargetPreserveDepthWidth = 0;
	rbSceneRenderTargetPreserveDepthHeight = 0;
	rbSceneRenderTargetClearedTarget = NULL;
	RB_ForgetFinishedDepthCopy();

	RB_ResetMotionBlurHistory();
	RB_ClearTemporalEntityHistory();
	RB_DestroyPostProcessRenderTexture( rbMotionVectorRenderTexture );
	RB_DestroyPostProcessRenderTexture( rbSSAOFieldRenderTexture );
	rbSSAOFieldFrame = -1;
	RB_DestroyPostProcessRenderTexture( rbSSAOOcclusionRenderTexture );
	rbSSAOOcclusionImage = NULL;
	RB_DestroyPostProcessRenderTexture( rbSSAOFilterRenderTexture );
	rbSSAOFilterImage = NULL;
	RB_DestroyPostProcessRenderTexture( rbSSAOWorldDepthRenderTexture );
	rbSSAOWorldDepthTargetImage = NULL;
	rbSSAOWorldDepthPending = NULL;
	rbSSAOWorldDepthPendingView = NULL;
	rbSSAOWorldDepthPendingFrame = -1;
	for ( int i = 0; i < RB_DOF_TARGET_COUNT; i++ ) {
		RB_DestroyPostProcessRenderTexture( rbDofRenderTextures[i] );
		rbDofImages[i] = NULL;
	}
	rbDofFocusValid = false;
	rbDofFocusMsec = 0;
	rbDofFocusWorld = NULL;
	rbDofFocusVideoRestart = -1;
	RB_DofGpuTimer_Shutdown();
	rbMotionVectorImage = NULL;
	rbMotionVectorPreviousState = NULL;
	rbMotionVectorDrewSurface = false;
	rbMotionVectorMissedSurface = false;

	for ( int level = 0; level < RB_BLOOM_MAX_LEVELS; level++ ) {
		for ( int ping = 0; ping < 2; ping++ ) {
			RB_DestroyPostProcessRenderTexture( rbBloomRenderTextures[level][ping] );
			rbBloomImages[level][ping] = NULL;
		}
	}
	for ( int level = 0; level < RB_HDR_EXPOSURE_MAX_LEVELS; level++ ) {
		RB_DestroyPostProcessRenderTexture( rbHDRExposureRenderTextures[level] );
		rbHDRExposureImages[level] = NULL;
	}
	rbHDRExposureLevelCount = 0;
	rbHDRAdaptedExposure = 1.0f;
	rbHDRLastAverageLuminance = 1.0f;
	rbHDRLastTargetExposure = 1.0f;
	rbHDRLastAdaptationTime = -1.0f;
	rbHDRExposureInitialized = false;
	rbHDRExposureUpdatedFrame = -1;
	if ( rbHDRExposureReadbackPBOs[0] != 0 || rbHDRExposureReadbackPBOs[1] != 0 ) {
		if ( glConfig.isInitialized && rbHDRExposureReadbackContextGeneration == tr.glContextGeneration && glDeleteBuffersARB != NULL ) {
			glDeleteBuffersARB( 2, rbHDRExposureReadbackPBOs );
			R_GLStateCache().NotifyBufferDeleted( rbHDRExposureReadbackPBOs[0] );
			R_GLStateCache().NotifyBufferDeleted( rbHDRExposureReadbackPBOs[1] );
		}
	}
	rbHDRExposureReadbackPBOs[0] = 0;
	rbHDRExposureReadbackPBOs[1] = 0;
	rbHDRExposureReadbackPrimed[0] = false;
	rbHDRExposureReadbackPrimed[1] = false;
	rbHDRExposureReadbackIndex = 0;
	rbHDRExposureReadbackContextGeneration = -1;
}

static GLboolean rbRVSpecialCaptureBlendWasEnabled = GL_TRUE;
static GLboolean rbRVSpecialCaptureCullWasEnabled = GL_TRUE;

static void RB_RVSpecialBeginCapture( idRenderTexture *renderTexture, int width, int height ) {
	rbRVSpecialCaptureBlendWasEnabled = glIsEnabled( GL_BLEND );
	rbRVSpecialCaptureCullWasEnabled = glIsEnabled( GL_CULL_FACE );
	RB_BindPostProcessRenderTexture( renderTexture, width, height );

	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	glLoadIdentity();

	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClearDepth( 1.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );

	GL_State( GLS_DEFAULT );
	glDisable( GL_BLEND );
	glDisable( GL_CULL_FACE );
	glEnable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
	glDepthFunc( GL_LEQUAL );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
}

static void RB_RVSpecialEndCapture( idRenderTexture *previousRenderTexture ) {
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;

	glUseProgramObjectARB( 0 );
	RB_RestorePostProcessTarget( previousRenderTexture, viewportWidth, viewportHeight );

	const int maxStateUnits = Max( 0, Min( MAX_MULTITEXTURE_UNITS, Min( glConfig.maxTextureUnits, glConfig.maxTextureImageUnits ) ) );
	for ( int i = 0; i < maxStateUnits; i++ ) {
		GL_SelectTexture( i );
		glDisable( GL_TEXTURE_GEN_S );
		glDisable( GL_TEXTURE_GEN_T );
		glDisable( GL_TEXTURE_GEN_R );
		glDisable( GL_TEXTURE_GEN_Q );
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
		glDisable( GL_TEXTURE_CUBE_MAP_EXT );
		glDisable( GL_TEXTURE_3D );
		glDisable( GL_TEXTURE_2D );
		backEnd.glState.tmu[i].textureType = TT_DISABLED;
		backEnd.glState.tmu[i].current2DMap = -1;
		backEnd.glState.tmu[i].current3DMap = -1;
		backEnd.glState.tmu[i].currentCubeMap = -1;
		backEnd.glState.tmu[i].current2DArrayMap = -1;
		globalImages->whiteImage->Bind();
	}

	GL_SelectTexture( 0 );
	// BeginCapture switched these off behind the state cache's back. GL_State only
	// sets blend factors ("no blending" is ONE/ZERO with GL_BLEND left enabled), so
	// nothing else turns blending back on: left off, every blended decal in the view
	// that follows (the MP join screen's blur runs this capture) drew as an opaque quad.
	if ( rbRVSpecialCaptureBlendWasEnabled ) {
		glEnable( GL_BLEND );
	}
	if ( rbRVSpecialCaptureCullWasEnabled ) {
		glEnable( GL_CULL_FACE );
	}
	backEnd.glState.forceGlState = true;
}

static bool RB_RVSpecialPrepareSolidStageTexturing( const drawSurf_t *surf, idDrawVert *ac, const shaderStage_t **diffuseStageOut ) {
	const idMaterial *shader = surf->material;
	const float *regs = surf->shaderRegisters;

	if ( diffuseStageOut != NULL ) {
		*diffuseStageOut = NULL;
	}

	if ( !rbRVSpecialCaptureUsesDiffuseImage ) {
		globalImages->whiteImage->Bind();
		return true;
	}

	const int stageCount = shader->GetNumStages();
	for ( int stage = 0; stage < stageCount; stage++ ) {
		const shaderStage_t *pStage = shader->GetStage( stage );
		if ( pStage->lighting != SL_DIFFUSE || regs[ pStage->conditionRegister ] == 0.0f ) {
			continue;
		}

		pStage->texture.image->Bind();
		if ( diffuseStageOut != NULL ) {
			*diffuseStageOut = pStage;
		}
		return RB_PrepareStageTexturing( pStage, surf, ac );
	}

	globalImages->whiteImage->Bind();
	return true;
}

static bool RB_EnsurePackedClassicDrawCaches( const drawSurf_t *surf, bool needsLighting, bool createIndexCache ) {
#if defined( _MD5R_SUPPORT ) || defined( Q4SDK_MD5R )
	const srfTriangles_t *tri = ( surf != NULL ) ? surf->geo : NULL;
	if ( tri == NULL || tri->primBatchMesh == NULL ) {
		return true;
	}

	srfTriangles_t *mutableTri = const_cast<srfTriangles_t *>( tri );
	const bool needsIndexCache = createIndexCache && r_useIndexBuffers.GetBool() && tri->numIndexes > 0;
	if ( mutableTri->ambientCache == NULL || ( needsIndexCache && mutableTri->indexCache == NULL ) ) {
		if ( !R_CreatePackedSurfaceFrameCaches( mutableTri, needsLighting, createIndexCache ) ) {
			return false;
		}
	}

	R_TouchVertexCache( mutableTri->ambientCache );
	if ( mutableTri->indexCache != NULL ) {
		R_TouchVertexCache( mutableTri->indexCache );
	}
#else
	(void)surf;
	(void)needsLighting;
	(void)createIndexCache;
#endif

	return true;
}

/*
=============================================================================================

FILL DEPTH BUFFER

=============================================================================================
*/


/*
==================
RB_T_FillDepthBuffer
==================
*/
static void RB_T_CaptureRVSpecialDepth( const drawSurf_t *surf ) {
	const srfTriangles_t *tri = surf->geo;
	const idMaterial *shader = surf->material;
	const float *regs;
	const shaderStage_t *pStage = NULL;
	float color[4];

	if ( !shader->IsDrawn() || !tri->numIndexes || shader->Coverage() == MC_TRANSLUCENT ) {
		return;
	}
	if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true ) ) {
		return;
	}
	if ( !tri->ambientCache ) {
		common->Printf( "RB_T_CaptureRVSpecialDepth: !tri->ambientCache\n" );
		return;
	}

	regs = surf->shaderRegisters;
	const int stageCount = shader->GetNumStages();
	for ( int stage = 0; stage < stageCount; stage++ ) {
		pStage = shader->GetStage( stage );
		if ( regs[ pStage->conditionRegister ] != 0.0f ) {
			break;
		}
	}
	if ( pStage == NULL || regs[ pStage->conditionRegister ] == 0.0f ) {
		return;
	}

	if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset() );
	}

	const bool useAlphaToCoverage = RB_UseAlphaToCoverage( shader );
	if ( useAlphaToCoverage ) {
		glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}

	color[0] = 1.0f;
	color[1] = 1.0f;
	color[2] = 1.0f;
	color[3] = 1.0f;

	idDrawVert *ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );

	bool drawSolid = ( shader->Coverage() == MC_OPAQUE );

	if ( shader->Coverage() == MC_PERFORATED ) {
		bool didDraw = false;

		glEnable( GL_ALPHA_TEST );
		for ( int stage = 0; stage < stageCount; stage++ ) {
			pStage = shader->GetStage( stage );
			if ( !pStage->hasAlphaTest || regs[ pStage->conditionRegister ] == 0.0f ) {
				continue;
			}
			if ( pStage->texture.dynamic == DI_REFLECTION_RENDER || pStage->texture.dynamic == DI_REFRACTION_RENDER ) {
				continue;
			}
			if ( pStage->texture.image == NULL ) {
				continue;
			}

			didDraw = true;
			color[3] = regs[ pStage->color.registers[3] ];
			if ( color[3] <= 0.0f ) {
				continue;
			}

			glColor4fv( color );
			glAlphaFunc( pStage->alphaTestMode, regs[ pStage->alphaTestRegister ] );
			pStage->texture.image->Bind();
			if ( !RB_PrepareStageTexturing( pStage, surf, ac, true ) ) {
				RB_FinishStageTexturing( pStage, surf, ac );
				continue;
			}

			RB_DrawElementsWithCounters( tri );
			RB_FinishStageTexturing( pStage, surf, ac );
		}
		glDisable( GL_ALPHA_TEST );

		if ( !didDraw ) {
			drawSolid = true;
		}
	}

	if ( drawSolid ) {
		const shaderStage_t *diffuseStage = NULL;
		glColor4fv( color );
		if ( RB_RVSpecialPrepareSolidStageTexturing( surf, ac, &diffuseStage ) ) {
			if ( R_TriHasPrimBatchMesh( tri ) ) {
				RB_ARB2_MD5R_DrawDepthElements( surf );
			} else {
				RB_DrawElementsWithCounters( tri );
			}
		}
		if ( diffuseStage != NULL ) {
			RB_FinishStageTexturing( diffuseStage, surf, ac );
		}
	}

	if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( useAlphaToCoverage ) {
		glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}
}

static bool RB_CaptureRVSpecialDepth( idRenderTexture *target, int width, int height, bool useDiffuseImage, float distanceScale ) {
	RB_InitRVSpecialStages();
	if ( !R_ValidateGLSLProgram( &rbRVSpecialDepthStage ) ) {
		return false;
	}

	const GLfloat safeDistanceScale = Max( distanceScale, 1.0f );
	idRenderTexture *previousRenderTexture = backEnd.renderTexture;
	rbRVSpecialCaptureUsesDiffuseImage = useDiffuseImage;

	RB_RVSpecialBeginCapture( target, width, height );

	glUseProgramObjectARB( (GLhandleARB)rbRVSpecialDepthStage.glslProgramObject );
	if ( rbRVSpecialDepthStage.shaderTextureLocations[0] >= 0 ) {
		glUniform1iARB( rbRVSpecialDepthStage.shaderTextureLocations[0], 0 );
	}
	if ( rbRVSpecialDepthStage.shaderParmLocations[RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE] >= 0 ) {
		glUniform1fARB( rbRVSpecialDepthStage.shaderParmLocations[RB_RVSPECIAL_DEPTH_UNIFORM_DISTANCE_SCALE], safeDistanceScale );
	}

	RB_RenderDrawSurfListWithFunctionIgnoreScissor(
		(drawSurf_t **)&backEnd.viewDef->drawSurfs[0],
		backEnd.viewDef->numDrawSurfs,
		RB_T_CaptureRVSpecialDepth );

	RB_RVSpecialEndCapture( previousRenderTexture );
	rbRVSpecialCaptureUsesDiffuseImage = false;
	return true;
}

static bool RB_PrepareRVSpecialBlurImage( void ) {
	if ( !rbRVSpecialBlurPrepared || tr.specialBlurDepthImage == NULL || tr.specialBlurRenderTexture == NULL ) {
		return false;
	}

	RB_InitRVSpecialStages();
	if ( !R_ValidateGLSLProgram( &rbRVSpecialBlurStage ) ) {
		return false;
	}

	idRenderTexture *previousRenderTexture = backEnd.renderTexture;
	const int blurWidth = tr.specialBlurRenderTexture->GetWidth();
	const int blurHeight = tr.specialBlurRenderTexture->GetHeight();
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;

	RB_CaptureCurrentRenderImage( viewportWidth, viewportHeight );
	if ( !backEnd.currentRenderCopied || globalImages->currentRenderImage == NULL ) {
		return false;
	}

	RB_BindPostProcessRenderTexture( tr.specialBlurRenderTexture, blurWidth, blurHeight );
	RB_BeginFullscreenPostProcessPass( 0, 0, blurWidth, blurHeight );

	GL_SelectTexture( 0 );
	globalImages->currentRenderImage->Bind();
	glUseProgramObjectARB( (GLhandleARB)rbRVSpecialBlurStage.glslProgramObject );
	if ( rbRVSpecialBlurStage.shaderTextureLocations[0] >= 0 ) {
		glUniform1iARB( rbRVSpecialBlurStage.shaderTextureLocations[0], 0 );
	}

	const GLfloat textureScale[2] = { 1.0f, 1.0f };
	const GLfloat sampleDist = 0.00620f;
	if ( rbRVSpecialBlurStage.shaderParmLocations[RB_RVSPECIAL_BLUR_UNIFORM_TEXTURE_SCALE] >= 0 ) {
		glUniform2fvARB( rbRVSpecialBlurStage.shaderParmLocations[RB_RVSPECIAL_BLUR_UNIFORM_TEXTURE_SCALE], 1, textureScale );
	}
	if ( rbRVSpecialBlurStage.shaderParmLocations[RB_RVSPECIAL_BLUR_UNIFORM_SAMPLE_DIST] >= 0 ) {
		glUniform1fARB( rbRVSpecialBlurStage.shaderParmLocations[RB_RVSPECIAL_BLUR_UNIFORM_SAMPLE_DIST], sampleDist );
	}

	RB_DrawFullscreenPostProcessQuadUnitUV();

	glUseProgramObjectARB( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
	RB_RestorePostProcessTarget(
		previousRenderTexture,
		backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
		backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
	backEnd.glState.forceGlState = true;
	return true;
}

static bool RB_CompositeRVSpecialBlur( void ) {
	if ( !rbRVSpecialBlurPrepared || tr.specialBlurDepthImage == NULL || tr.specialBlurImage == NULL ) {
		return false;
	}

	RB_InitRVSpecialStages();
	if ( !R_ValidateGLSLProgram( &rbRVSpecialMedLabsStage ) ) {
		return false;
	}

	const GLfloat effectRange = Max( rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][4], 0.01f );
	const GLfloat focus = idMath::ClampFloat( 0.0f, 1.0f, rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][5] );
	const GLfloat scroll = static_cast<GLfloat>( backEnd.viewDef->renderView.time ) * 0.001f * 0.25f;
	const GLfloat approachPercent = idMath::ClampFloat( 0.0f, 1.0f, rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][6] );
	const GLfloat approachColor[4] = {
		rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][0],
		rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][1],
		rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][2],
		rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][3]
	};

	backEnd.currentScissor = backEnd.viewDef->scissor;
	RB_BeginFullscreenPostProcessPass(
		backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );

	GL_State( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA );
	GL_SelectTexture( 0 );
	tr.specialBlurDepthImage->Bind();
	GL_SelectTexture( 1 );
	tr.specialBlurImage->Bind();
	GL_SelectTexture( 0 );

	glUseProgramObjectARB( (GLhandleARB)rbRVSpecialMedLabsStage.glslProgramObject );
	if ( rbRVSpecialMedLabsStage.shaderTextureLocations[0] >= 0 ) {
		glUniform1iARB( rbRVSpecialMedLabsStage.shaderTextureLocations[0], 0 );
	}
	if ( rbRVSpecialMedLabsStage.shaderTextureLocations[1] >= 0 ) {
		glUniform1iARB( rbRVSpecialMedLabsStage.shaderTextureLocations[1], 1 );
	}
	if ( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_RANGE] >= 0 ) {
		glUniform1fARB( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_RANGE], effectRange );
	}
	if ( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_FOCUS] >= 0 ) {
		glUniform1fARB( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_FOCUS], focus );
	}
	if ( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_SCROLL] >= 0 ) {
		glUniform1fARB( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_SCROLL], scroll );
	}
	if ( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_COLOR] >= 0 ) {
		glUniform4fvARB( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_COLOR], 1, approachColor );
	}
	if ( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_PERCENT] >= 0 ) {
		glUniform1fARB( rbRVSpecialMedLabsStage.shaderParmLocations[RB_RVSPECIAL_MEDLABS_UNIFORM_APPROACH_PERCENT], approachPercent );
	}

	RB_DrawFullscreenPostProcessQuadUnitUV();

	glUseProgramObjectARB( 0 );
	GL_SelectTexture( 1 );
	globalImages->BindNull();
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	RB_EndFullscreenPostProcessPass();
	backEnd.glState.forceGlState = true;
	return true;
}

static bool RB_SetRVSpecialOrthoForView( void ) {
	if ( backEnd.viewDef == NULL ) {
		return false;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return false;
	}

	glViewport(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1,
		viewportWidth,
		viewportHeight );
	glScissor(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
		backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
		backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
	backEnd.currentScissor = backEnd.viewDef->scissor;

	glMatrixMode( GL_PROJECTION );
	glLoadIdentity();
	glOrtho( 0, viewportWidth, viewportHeight, 0, -1, 1 );
	glMatrixMode( GL_MODELVIEW );
	glLoadIdentity();

	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	GL_Cull( CT_TWO_SIDED );
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
	return true;
}

static bool RB_DrawRVSpecialALLight( const idVec3 &origin, float size, const idVec3 &color ) {
	idPlane eye;
	idPlane clip;
	idVec3 ndc;
	idVec3 points[4];
	idVec3 eyePoint;
	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	const float distanceScale = 2000.0f;

	R_TransformModelToClip( origin, backEnd.viewDef->worldSpace.modelViewMatrix, backEnd.viewDef->projectionMatrix, eye, clip );
	if ( clip[3] <= 0.0f ) {
		return false;
	}

	const float lightDepth = -eye[2];
	if ( lightDepth <= 0.0f ) {
		return false;
	}

	const idVec3 right = backEnd.viewDef->renderView.viewaxis[1] * size;
	const idVec3 up = backEnd.viewDef->renderView.viewaxis[2] * size;
	points[0] = origin + right + up;
	points[1] = origin - right + up;
	points[2] = origin - right - up;
	points[3] = origin + right - up;

	float x1 = idMath::INFINITY;
	float y1 = idMath::INFINITY;
	float x2 = -idMath::INFINITY;
	float y2 = -idMath::INFINITY;

	for ( int i = 0; i < 4; i++ ) {
		R_TransformModelToClip( points[i], backEnd.viewDef->worldSpace.modelViewMatrix, backEnd.viewDef->projectionMatrix, eye, clip );
		if ( clip[3] <= 0.0f ) {
			return false;
		}

		R_TransformClipToDevice( clip, backEnd.viewDef, ndc );
		const float sx = ( ndc.x * 0.5f + 0.5f ) * viewportWidth;
		const float sy = ( 1.0f - ( ndc.y * 0.5f + 0.5f ) ) * viewportHeight;
		x1 = Min( x1, sx );
		y1 = Min( y1, sy );
		x2 = Max( x2, sx );
		y2 = Max( y2, sy );
	}

	if ( x2 < 0.0f || y2 < 0.0f || x1 > viewportWidth || y1 > viewportHeight ) {
		return false;
	}

	R_LocalPointToGlobal( backEnd.viewDef->worldSpace.modelViewMatrix, origin, eyePoint );

	const GLfloat lightColor[4] = { color.x, color.y, color.z, 1.0f };
	if ( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_DISTANCE_SCALE] >= 0 ) {
		glUniform1fARB( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_DISTANCE_SCALE], distanceScale );
	}
	if ( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_LOC] >= 0 ) {
		glUniform3fvARB( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_LOC], 1, eyePoint.ToFloatPtr() );
	}
	if ( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_COLOR] >= 0 ) {
		glUniform4fvARB( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_COLOR], 1, lightColor );
	}
	if ( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_SIZE] >= 0 ) {
		glUniform1fARB( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_SIZE], size );
	}
	if ( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_MIN_DISTANCE] >= 0 ) {
		glUniform1fARB( rbRVSpecialALStage.shaderParmLocations[RB_RVSPECIAL_AL_UNIFORM_LIGHT_MIN_DISTANCE], lightDepth );
	}

	const float s1 = x1 / viewportWidth;
	const float s2 = x2 / viewportWidth;
	const float t1 = 1.0f - ( y1 / viewportHeight );
	const float t2 = 1.0f - ( y2 / viewportHeight );

	glBegin( GL_QUADS );
	glTexCoord2f( s1, t1 );
	glMultiTexCoord2fARB( GL_TEXTURE1, 0.0f, 0.0f );
	glVertex2f( x1, y1 );
	glTexCoord2f( s2, t1 );
	glMultiTexCoord2fARB( GL_TEXTURE1, 1.0f, 0.0f );
	glVertex2f( x2, y1 );
	glTexCoord2f( s2, t2 );
	glMultiTexCoord2fARB( GL_TEXTURE1, 1.0f, 1.0f );
	glVertex2f( x2, y2 );
	glTexCoord2f( s1, t2 );
	glMultiTexCoord2fARB( GL_TEXTURE1, 0.0f, 1.0f );
	glVertex2f( x1, y2 );
	glEnd();

	return true;
}

void RB_DrawSpecialEffects( const void *data ) {
	const drawSpecialEffectsCommand_t *cmd = (const drawSpecialEffectsCommand_t *)data;

	backEnd.viewDef = cmd->viewDef;
	rbRVSpecialCommandView = cmd->viewDef;
	rbRVSpecialCommandFrame = backEnd.frameCount;
	rbRVSpecialBlurPrepared = false;
	rbRVSpecialALPrepared = false;
	rbRVSpecialEffects = cmd->effects;
	rbRVSpecialActiveMask = rbRVSpecialEffects.enabled;

	if ( backEnd.viewDef == NULL || backEnd.viewDef->renderWorld == NULL || backEnd.viewDef->numDrawSurfs <= 0 ) {
		return;
	}
	if ( !glConfig.GLSLProgramAvailable ) {
		return;
	}

	if ( ( rbRVSpecialActiveMask & SPECIAL_EFFECT_BLUR ) != 0 && RB_EnsureRVSpecialBlurResources() ) {
		rbRVSpecialBlurPrepared = RB_CaptureRVSpecialDepth(
			tr.specialBlurDepthRenderTexture,
			tr.specialBlurDepthRenderTexture->GetWidth(),
			tr.specialBlurDepthRenderTexture->GetHeight(),
			false,
			Max( rbRVSpecialEffects.parms[ SPECIAL_EFFECT_BLUR ][7], 1.0f ) );
	}

	if ( ( rbRVSpecialActiveMask & SPECIAL_EFFECT_AL ) != 0 && RB_EnsureRVSpecialALResources() ) {
		rbRVSpecialALPrepared = RB_CaptureRVSpecialDepth(
			tr.specialALDepthRenderTexture,
			tr.specialALDepthRenderTexture->GetWidth(),
			tr.specialALDepthRenderTexture->GetHeight(),
			true,
			2000.0f );
	}
}

static void RB_DisplaySpecialEffects( const viewEntity_t *viewEnts, bool prePass ) {
	if ( backEnd.viewDef == NULL || !glConfig.GLSLProgramAvailable ) {
		return;
	}
	// R_AddSpecialEffects issues no command once every effect is off, so the
	// mask and captures RB_DrawSpecialEffects left behind belong to an earlier
	// frame; honouring them keeps compositing that frame's blur indefinitely.
	if ( rbRVSpecialCommandFrame != backEnd.frameCount ) {
		return;
	}

	if ( prePass ) {
		// Legacy blur is authored as a fullscreen 2D overlay. The 3D pass only captures
		// its depth mask; the blur image itself is generated from the resolved scene when
		// the later HUD/UI view starts.
		if ( viewEnts == NULL && ( rbRVSpecialActiveMask & SPECIAL_EFFECT_BLUR ) != 0 ) {
			bool restoredView = false;
			if ( RB_PrepareRVSpecialBlurImage() ) {
				restoredView |= RB_CompositeRVSpecialBlur();
				// A command that already took its classic fallback is never
				// reported owned afterwards (REN-01).
				if ( restoredView && r_rendererSharedSpecialFrame.GetBool()
						&& R_ClassicSpecialFrameDomain_FindRavenEffectsView(
							rbRVSpecialCommandView ) != NULL
						&& R_ClassicSpecialFrameDomain_ReadyForBackend(
							rbRVSpecialCommandView,
							CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
							CLASSIC_SPECIAL_FRAME_BACKEND_GL ) ) {
					(void)R_ClassicSpecialFrameDomain_RecordOwned(
						rbRVSpecialCommandView,
						CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
						CLASSIC_SPECIAL_FRAME_BACKEND_GL, SPECIAL_EFFECT_BLUR );
				}
			}
			if ( restoredView ) {
				RB_RVSpecialRestoreDrawingView();
			}
		}
		return;
	}

	bool restoredView = false;
	int drawnALLights = 0;

	if ( viewEnts != NULL && ( rbRVSpecialActiveMask & SPECIAL_EFFECT_AL ) != 0 && rbRVSpecialALPrepared && tr.primaryWorld != NULL ) {
		RB_InitRVSpecialStages();
		if ( R_ValidateGLSLProgram( &rbRVSpecialALStage ) && RB_SetRVSpecialOrthoForView() ) {
			GL_SelectTexture( 0 );
			tr.specialALDepthImage->Bind();
			GL_SelectTexture( 1 );
			tr.specialALLightImage->Bind();
			GL_SelectTexture( 0 );

			glUseProgramObjectARB( (GLhandleARB)rbRVSpecialALStage.glslProgramObject );
			if ( rbRVSpecialALStage.shaderTextureLocations[0] >= 0 ) {
				glUniform1iARB( rbRVSpecialALStage.shaderTextureLocations[0], 0 );
			}
			if ( rbRVSpecialALStage.shaderTextureLocations[1] >= 0 ) {
				glUniform1iARB( rbRVSpecialALStage.shaderTextureLocations[1], 1 );
			}

			for ( int i = 0; i < tr.primaryWorld->lightDefs.Num(); i++ ) {
				idRenderLightLocal *light = tr.primaryWorld->lightDefs[i];
				if ( light == NULL ) {
					continue;
				}

				idVec3 lightColor( light->parms.shaderParms[0], light->parms.shaderParms[1], light->parms.shaderParms[2] );
				if ( lightColor.LengthSqr() <= idMath::FLOAT_EPSILON ) {
					continue;
				}
				lightColor.Normalize();

				if ( RB_DrawRVSpecialALLight( light->globalLightOrigin, 300.0f,
						lightColor ) ) {
					drawnALLights++;
				}
			}

			glUseProgramObjectARB( 0 );
			GL_SelectTexture( 1 );
			globalImages->BindNull();
			GL_SelectTexture( 0 );
			globalImages->BindNull();
			restoredView = true;
		}
	}

	if ( restoredView ) {
		RB_RVSpecialRestoreDrawingView();
	}
	if ( drawnALLights > 0 && r_rendererSharedSpecialFrame.GetBool()
			&& R_ClassicSpecialFrameDomain_FindRavenEffectsView(
				rbRVSpecialCommandView ) != NULL
			&& R_ClassicSpecialFrameDomain_ReadyForBackend(
				rbRVSpecialCommandView,
				CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
				CLASSIC_SPECIAL_FRAME_BACKEND_GL ) ) {
		(void)R_ClassicSpecialFrameDomain_RecordOwned(
			rbRVSpecialCommandView,
			CLASSIC_SPECIAL_FRAME_SCOPE_RAVEN_EFFECTS,
			CLASSIC_SPECIAL_FRAME_BACKEND_GL, SPECIAL_EFFECT_AL );
	}
}

void RB_T_FillDepthBuffer( const drawSurf_t *surf ) {
	int			stage;
	const idMaterial	*shader;
	const shaderStage_t *pStage;
	const float	*regs;
	float		color[4];
	const srfTriangles_t	*tri;

	tri = surf->geo;
	shader = surf->material;

	if ( !shader->IsDrawn() ) {
		return;
	}

	// Portal-sky surfaces are a mask for the sky camera rendered before the
	// main scene. Keep those pixels at far depth when a scene-target present
	// needs to preserve the already-rendered sky color.
	if ( RB_MaterialIsPortalSkyForSSAO( shader )
		&& ( RB_SSAORequestedForCurrentView() || RB_ShouldPreserveSceneRenderTargetFarDepth( backEnd.viewDef ) ) ) {
		return;
	}

	// some deforms may disable themselves by setting numIndexes = 0
	if ( !tri->numIndexes ) {
		return;
	}

	// translucent surfaces don't put anything in the depth buffer and don't
	// test against it, which makes them fail the mirror clip plane operation
	if ( shader->Coverage() == MC_TRANSLUCENT ) {
		return;
	}

	if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true ) ) {
		return;
	}

	if ( !tri->ambientCache ) {
		common->Printf( "RB_T_FillDepthBuffer: !tri->ambientCache\n" );
		return;
	}

	// get the expressions for conditionals / color / texcoords
	regs = surf->shaderRegisters;

	const bool useAlphaToCoverage = RB_UseAlphaToCoverage( shader );
	const int stageCount = shader->GetNumStages();

	// if all stages of a material have been conditioned off, don't do anything
	for ( stage = 0; stage < stageCount ; stage++ ) {
		pStage = shader->GetStage(stage);
		// check the stage enable condition
		if ( regs[ pStage->conditionRegister ] != 0 ) {
			break;
		}
	}
	if ( stage == stageCount ) {
		return;
	}

	// set polygon offset if necessary
	if ( shader->TestMaterialFlag(MF_POLYGONOFFSET) ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset() );
	}

	if ( useAlphaToCoverage ) {
		glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}

	// subviews will just down-modulate the color buffer by overbright
	if ( shader->GetSort() == SS_SUBVIEW ) {
		GL_State( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO | GLS_DEPTHFUNC_LESS );
		color[0] =
		color[1] = 
		color[2] = ( 1.0 / backEnd.overBright );
		color[3] = 1;
	} else {
		// others just draw black
		color[0] = 0;
		color[1] = 0;
		color[2] = 0;
		color[3] = 1;
	}

	idDrawVert *ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );

	bool drawSolid = false;

	if ( shader->Coverage() == MC_OPAQUE ) {
		drawSolid = true;
	}

	// we may have multiple alpha tested stages
	if ( shader->Coverage() == MC_PERFORATED ) {
		// if the only alpha tested stages are condition register omitted,
		// draw a normal opaque surface
		bool	didDraw = false;

		glEnable( GL_ALPHA_TEST );
		// perforated surfaces may have multiple alpha tested stages
		for ( stage = 0; stage < stageCount ; stage++ ) {
			pStage = shader->GetStage(stage);

			if ( !pStage->hasAlphaTest ) {
				continue;
			}

			// check the stage enable condition
			if ( regs[ pStage->conditionRegister ] == 0 ) {
				continue;
			}

			idImage *coverageImage = RB_GLPBR_DepthCoverageImage( surf, pStage );
			if ( coverageImage == NULL && pStage->texture.image == NULL ) {
				continue;
			}

			// if we at least tried to draw an alpha tested stage,
			// we won't draw the opaque surface
			didDraw = true;

			// set the alpha modulate
			color[3] = regs[ pStage->color.registers[3] ];

			// skip the entire stage if alpha would be black
			if ( color[3] <= 0 ) {
				continue;
			}
			glColor4fv( color );

			glAlphaFunc( pStage->alphaTestMode, regs[ pStage->alphaTestRegister ] );

			// bind the texture; a native PBR surface masks with its PBR albedo,
			// so its coverage is exactly what its draws shade
			( coverageImage != NULL ? coverageImage : pStage->texture.image )->Bind();

			// set texture matrix and texGens
			if ( !RB_PrepareStageTexturing( pStage, surf, ac, true ) ) {
				RB_FinishStageTexturing( pStage, surf, ac );
				continue;
			}

			// draw it
			RB_DrawElementsWithCounters( tri );

			RB_FinishStageTexturing( pStage, surf, ac );
		}
		glDisable( GL_ALPHA_TEST );
		if ( !didDraw ) {
			drawSolid = true;
		}
	}

	// draw the entire surface solid
	if ( drawSolid ) {
		glColor4fv( color );
		globalImages->whiteImage->Bind();

		// draw it
		if ( R_TriHasPrimBatchMesh( tri ) ) {
			RB_ARB2_MD5R_DrawDepthElements( surf );
		} else {
			RB_DrawElementsWithCounters( tri );
		}
	}


	// reset polygon offset
	if ( shader->TestMaterialFlag(MF_POLYGONOFFSET) ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}

	// reset blending
	if ( shader->GetSort() == SS_SUBVIEW ) {
		GL_State( GLS_DEPTHFUNC_LESS );
	}

	if ( useAlphaToCoverage ) {
		glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}

}

/*
=====================
RB_STD_FillDepthBuffer

A mirror view's clip plane is the projection's near plane
(R_SetupObliqueNearPlane), so the depth fill needs no clip of its own. Doom 3
clipped only here, through an alpha-notch texture on a second unit: no other
pass and no Vulkan pass honoured it, and on this renderer the notch could fail
alpha-tested surfaces in the view, so OpenGL and Vulkan mirrors disagreed.
=====================
*/
void RB_STD_FillDepthBuffer( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	// if we are just doing 2D rendering, no need to fill the depth buffer
	if ( !backEnd.viewDef->viewEntitys ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_FillDepthBuffer ----------\n" );

	// the first texture will be used for alpha tested surfaces
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	// decal surfaces may enable polygon offset
	glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() );

	GL_State( GLS_DEPTHFUNC_LESS );

	// Enable stencil test if we are going to be using it for shadows.
	// If we didn't do this, it would be legal behavior to get z fighting
	// from the ambient pass and the light passes.
	glEnable( GL_STENCIL_TEST );
	glStencilFunc( GL_ALWAYS, 1, 255 );

	RB_RenderDrawSurfListWithFunction( drawSurfs, numDrawSurfs, RB_T_FillDepthBuffer );

}

typedef bool (*rbDrawSurfFilter_t)( const drawSurf_t *surf );

static bool RB_MaterialIsSkyForSSAODepth( const idMaterial *material ) {
	if ( material == NULL ) {
		return false;
	}
	if ( RB_MaterialIsPortalSkyForSSAO( material ) ) {
		return true;
	}

	const texgen_t texgen = material->Texgen();
	return texgen == TG_SKYBOX_CUBE || texgen == TG_WOBBLESKY_CUBE;
}

static bool RB_SSAOWorldDepthSurfFilter( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->space == NULL || surf->geo == NULL || surf->material == NULL ) {
		return false;
	}
	if ( ( surf->dsFlags & DSF_BSE_EFFECT ) != 0 ) {
		return false;
	}
	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
		return false;
	}

	const idMaterial *material = surf->material;
	if ( !material->IsDrawn() || material->Coverage() == MC_TRANSLUCENT ) {
		return false;
	}
	if ( material->GetSort() >= SS_POST_PROCESS || material->GetSort() == SS_SUBVIEW ) {
		return false;
	}
	if ( material->HasGui() || material->SuppressInSubview() || RB_MaterialIsSkyForSSAODepth( material ) ) {
		return false;
	}

	const idRenderEntityLocal *entityDef = surf->space->entityDef;
	if ( entityDef == NULL ) {
		return true;
	}

	const renderEntity_t &renderEntity = entityDef->parms;
	if ( renderEntity.remoteRenderView != NULL
		|| renderEntity.allowSurfaceInViewID != 0
		|| renderEntity.weaponDepthHackInViewID != 0
		|| renderEntity.modelDepthHack != 0.0f ) {
		return false;
	}
	return true;
}

static int RB_RenderDrawSurfListWithFilter( drawSurf_t **drawSurfs, int numDrawSurfs, void (*triFunc_)( const drawSurf_t * ), rbDrawSurfFilter_t filter ) {
	int rendered = 0;
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *drawSurf = drawSurfs[i];
		if ( filter != NULL && !filter( drawSurf ) ) {
			continue;
		}
		if ( drawSurf == NULL || drawSurf->space == NULL ) {
			continue;
		}

		if ( drawSurf->space != backEnd.currentSpace ) {
			glLoadMatrixf( drawSurf->space->modelViewMatrix );
			backEnd.currentSpace = drawSurf->space;
			RB_SetSurfaceWinding( backEnd.currentSpace );
		}

		if ( drawSurf->space->weaponDepthHack ) {
			RB_EnterWeaponDepthHack();
		}

		if ( drawSurf->space->modelDepthHack != 0.0f ) {
			RB_EnterModelDepthHack( drawSurf->space->modelDepthHack );
		}

		if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals( drawSurf->scissorRect ) ) {
			backEnd.currentScissor = drawSurf->scissorRect;
			glScissor(
				backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
				backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
				backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
				backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 );
		}

		triFunc_( drawSurf );

		if ( drawSurf->space->weaponDepthHack || drawSurf->space->modelDepthHack != 0.0f ) {
			RB_LeaveDepthHack();
		}

		rendered++;
	}

	return rendered;
}

static int RB_STD_FillDepthBufferFiltered( drawSurf_t **drawSurfs, int numDrawSurfs, rbDrawSurfFilter_t filter ) {
	if ( !backEnd.viewDef->viewEntitys ) {
		return 0;
	}

	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() );

	GL_State( GLS_DEPTHFUNC_LESS );
	glEnable( GL_STENCIL_TEST );
	glStencilFunc( GL_ALWAYS, 1, 255 );

	const int rendered = RB_RenderDrawSurfListWithFilter( drawSurfs, numDrawSurfs, RB_T_FillDepthBuffer, filter );

	return rendered;
}

static void RB_RestoreAfterSSAOWorldDepthCapture( void ) {
	// The SSAO depth snapshot replays alpha-tested material stages before the
	// real scene render. Scrub legacy material state so that replay cannot tint
	// or texture later world-model passes.
	glUseProgramObjectARB( 0 );
	glDisable( GL_VERTEX_PROGRAM_ARB );
	glDisable( GL_FRAGMENT_PROGRAM_ARB );
	glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );
	glBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, 0 );

	glDisable( GL_ALPHA_TEST );
	glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	glDisable( GL_POLYGON_OFFSET_FILL );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisableClientState( GL_NORMAL_ARRAY );

	const int maxStateUnits = Max( 0, Min( MAX_MULTITEXTURE_UNITS, Min( glConfig.maxTextureUnits, glConfig.maxTextureImageUnits ) ) );
	for ( int unit = maxStateUnits - 1; unit >= 0; unit-- ) {
		GL_SelectTexture( unit );
		glDisable( GL_TEXTURE_GEN_S );
		glDisable( GL_TEXTURE_GEN_T );
		glDisable( GL_TEXTURE_GEN_R );
		glDisable( GL_TEXTURE_GEN_Q );
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
		GL_TexEnv( GL_MODULATE );
		globalImages->BindNull();
		if ( unit != 0 ) {
			glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		}
	}

	GL_SelectTexture( 0 );
	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	backEnd.glState.forceGlState = true;
}

static bool RB_SSAONativePBRSurface( const drawSurf_t *surf ) {
	return surf->material->HasPBR() && RB_GLPBR_SurfaceOwned( surf );
}

static bool RB_SSAOClassicWorldDepthSurfFilter( const drawSurf_t *surf ) {
	return RB_SSAOWorldDepthSurfFilter( surf ) && !RB_SSAONativePBRSurface( surf );
}

static bool RB_SSAONativePBRWorldDepthSurfFilter( const drawSurf_t *surf ) {
	return RB_SSAOWorldDepthSurfFilter( surf ) && RB_SSAONativePBRSurface( surf );
}

static bool RB_CelWorldOutlineEnabledForSSAO( void ) {
	return !r_skipPostProcess.GetBool() && R_CelWorldOutlineEnabled();
}

// The occlusion field needs the classic/native-PBR split only when native PBR
// owns a world surface. The cel world ink keeps the classic whole-frame form.
static bool RB_SSAOIndirectViewRequested( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	if ( RB_CelWorldOutlineEnabledForSSAO() ) {
		return false;
	}
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		if ( RB_SSAONativePBRWorldDepthSurfFilter( drawSurfs[i] ) ) {
			return true;
		}
	}
	return false;
}

static void RB_ResetSSAOWorldDepthSnapshot( void ) {
	rbSSAOWorldDepthPending = NULL;
	rbSSAOWorldDepthFrame = -1;
	rbSSAOWorldDepthWidth = 0;
	rbSSAOWorldDepthHeight = 0;
	rbSSAOIndirectView = NULL;
	rbSSAOFieldFrame = -1;
	rbSSAOFieldView = NULL;
}

/*
==================
RB_EnsureSSAOWorldDepthTarget

The world-depth snapshot's own depth target, of the scene depth's format,
size and sample count, with the scene's colour image attached (never
written) so that alpha-to-coverage covers the same samples. Drawing the world
into the scene's own depth and resolving it there before the prepass costs
hub2 and storage2 0.6-1.05 ms more GPU time per frame than drawing it here
and leaving the resolve to the snapshot's first reader
(RB_ResolveSSAOWorldDepth). The samples, and so the resolve, are the ones the
scene's own depth held. It costs one more depth buffer, about 29 MB at 1440p
with 2x MSAA and 59 MB with 4x. Single-sample scene targets, views drawn
after another 3D view into the same target, and r_glSSAOReferenceSnapshot 1
keep the snapshot in the scene's own depth.
==================
*/
static idRenderTexture *RB_EnsureSSAOWorldDepthTarget( void ) {
	idRenderTexture *sceneTarget = backEnd.renderTexture;
	idImage *sceneDepth = sceneTarget != NULL ? sceneTarget->GetDepthImage() : NULL;
	if ( r_glSSAOReferenceSnapshot.GetBool() || sceneDepth == NULL
			|| sceneDepth->GetOpts().numMSAASamples <= 1 || globalImages == NULL ) {
		return NULL;
	}
	// After an earlier 3D view of the frame (a portal-sky backdrop) has drawn
	// into the scene's depth, the snapshot in the scene's own depth costs
	// almost nothing and a second depth target costs more (Air Defense 1, the
	// arena and convoy1: 0.2-0.3 ms), so such views keep it there.
	if ( rbSceneTargetDepthViewFrame == backEnd.frameCount && rbSceneTargetDepthViewTarget == sceneTarget
			&& rbSceneTargetDepthView != backEnd.viewDef ) {
		return NULL;
	}

	const idImageOpts &sceneOpts = sceneDepth->GetOpts();
	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = sceneOpts.format;
	opts.width = sceneOpts.width;
	opts.height = sceneOpts.height;
	opts.numLevels = 1;
	opts.numMSAASamples = sceneOpts.numMSAASamples;
	opts.isPersistant = true;
	rbSSAOWorldDepthTargetImage = globalImages->ScratchImage( "_ssaoWorldDepthTarget", &opts, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	if ( rbSSAOWorldDepthTargetImage == NULL ) {
		return NULL;
	}
	// The scene's colour image is attached as well, never written (the fill
	// masks colour): alpha-to-coverage needs a multisampled colour target
	// (RB_UseAlphaToCoverage), and perforated surfaces must cover the same
	// samples as in the scene's own depth. Never resized through the render
	// texture, which would resize the scene's colour image with it.
	idImage *sceneColor = sceneTarget->GetNumColorImages() > 0 ? sceneTarget->GetColorImage( 0 ) : NULL;
	idRenderTexture *&worldTarget = rbSSAOWorldDepthRenderTexture;
	if ( worldTarget != NULL
			&& ( worldTarget->GetDepthImage() != rbSSAOWorldDepthTargetImage
				|| ( worldTarget->GetNumColorImages() > 0 ? worldTarget->GetColorImage( 0 ) : NULL ) != sceneColor
				|| worldTarget->GetWidth() != opts.width || worldTarget->GetHeight() != opts.height ) ) {
		tr.DestroyRenderTexture( worldTarget );
		worldTarget = NULL;
	}
	if ( worldTarget == NULL ) {
		worldTarget = tr.CreateRenderTexture( sceneColor, rbSSAOWorldDepthTargetImage );
	}
	if ( rbSSAOWorldDepthRenderTexture == NULL || rbSSAOWorldDepthRenderTexture->GetDeviceHandle() == 0 ) {
		return NULL;
	}
	return rbSSAOWorldDepthRenderTexture;
}

static void RB_ResolveSSAOWorldDepth( void ) {
	idImage *target = rbSSAOWorldDepthPending;
	rbSSAOWorldDepthPending = NULL;
	if ( target == NULL || rbSSAOWorldDepthRenderTexture == NULL
			|| rbSSAOWorldDepthPendingView != backEnd.viewDef || rbSSAOWorldDepthPendingFrame != backEnd.frameCount ) {
		return;
	}
	// CopyDepthbuffer resolves from backEnd.renderTexture; the scene target
	// stays bound, and is what the copy has to leave bound.
	idRenderTexture *sceneTarget = backEnd.renderTexture;
	backEnd.renderTexture = rbSSAOWorldDepthRenderTexture;
	backEnd.copyBoundTarget = sceneTarget;
	backEnd.copyKeepsBoundTarget = true;
	target->CopyDepthbuffer( rbSSAOWorldDepthPendingRect[0], rbSSAOWorldDepthPendingRect[1],
		rbSSAOWorldDepthPendingRect[2], rbSSAOWorldDepthPendingRect[3] );
	backEnd.copyKeepsBoundTarget = false;
	backEnd.copyBoundTarget = NULL;
	backEnd.renderTexture = sceneTarget;
}

static void RB_CaptureSSAOWorldDepthImage( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	RB_ResetSSAOWorldDepthSnapshot();

	if ( !RB_SSAORequestedForCurrentView() || globalImages == NULL || backEnd.viewDef == NULL ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	idImage *worldDepthImage = RB_EnsureSSAODepthScratchImage( rbSSAOWorldDepthImage, "_ssaoWorldDepth", viewportWidth, viewportHeight );
	if ( worldDepthImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_CaptureSSAOWorldDepthImage ----------\n" );

	idRenderTexture *sceneTarget = backEnd.renderTexture;
	idRenderTexture *worldTarget = RB_EnsureSSAOWorldDepthTarget();
	if ( worldTarget != NULL ) {
		backEnd.renderTexture = worldTarget;
		worldTarget->MakeCurrent();
		RB_BeginDrawingView();
	}

	glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	int rendered = 0;
	idImage *classicDepthImage = RB_SSAOIndirectViewRequested( drawSurfs, numDrawSurfs )
		? RB_EnsureSSAODepthScratchImage( rbSSAOClassicDepthImage, "_ssaoClassicDepth", viewportWidth, viewportHeight ) : NULL;
	if ( classicDepthImage != NULL ) {
		// Classic world surfaces first, their snapshot, then native PBR on top.
		rendered = RB_STD_FillDepthBufferFiltered( drawSurfs, numDrawSurfs, RB_SSAOClassicWorldDepthSurfFilter );
		classicDepthImage->CopyDepthbuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
		rendered += RB_STD_FillDepthBufferFiltered( drawSurfs, numDrawSurfs, RB_SSAONativePBRWorldDepthSurfFilter );
	} else {
		rendered = RB_STD_FillDepthBufferFiltered( drawSurfs, numDrawSurfs, RB_SSAOWorldDepthSurfFilter );
	}
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	if ( rendered > 0 ) {
		rbSSAOIndirectView = classicDepthImage != NULL ? backEnd.viewDef : NULL;
		if ( worldTarget != NULL ) {
			// resolved by the snapshot's first reader
			rbSSAOWorldDepthPending = worldDepthImage;
			rbSSAOWorldDepthPendingView = backEnd.viewDef;
			rbSSAOWorldDepthPendingFrame = backEnd.frameCount;
			rbSSAOWorldDepthPendingRect[0] = backEnd.viewDef->viewport.x1;
			rbSSAOWorldDepthPendingRect[1] = backEnd.viewDef->viewport.y1;
			rbSSAOWorldDepthPendingRect[2] = viewportWidth;
			rbSSAOWorldDepthPendingRect[3] = viewportHeight;
		} else {
			worldDepthImage->CopyDepthbuffer(
				backEnd.viewDef->viewport.x1,
				backEnd.viewDef->viewport.y1,
				viewportWidth,
				viewportHeight );
		}
		rbSSAOWorldDepthFrame = backEnd.frameCount;
		rbSSAOWorldDepthWidth = viewportWidth;
		rbSSAOWorldDepthHeight = viewportHeight;
	}

	if ( worldTarget != NULL ) {
		backEnd.renderTexture = sceneTarget;
		sceneTarget->MakeCurrent();
	}

	RB_RestoreAfterSSAOWorldDepthCapture();

	// Restore the view to a clean depth/stencil buffer before the normal renderer
	// either runs its full depth prepass or accepts the modern visible handoff.
	RB_BeginDrawingView();
}

/*
==================
RB_CelWorldDepthSurfFilter

World geometry only. Model entities are excluded because they are inked by the
outline shell instead, and letting them into the snapshot would draw a second
line along every silhouette the shell already covers.
==================
*/
static bool RB_CelWorldDepthSurfFilter( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->space == NULL || surf->geo == NULL || surf->material == NULL ) {
		return false;
	}
	if ( ( surf->dsFlags & DSF_BSE_EFFECT ) != 0 || !R_CelSurfaceIsWorld( surf ) ) {
		return false;
	}

	const idMaterial *material = surf->material;
	if ( !material->IsDrawn() || material->Coverage() == MC_TRANSLUCENT ) {
		return false;
	}
	if ( material->GetSort() >= SS_POST_PROCESS || material->GetSort() == SS_SUBVIEW ) {
		return false;
	}
	if ( material->HasGui() || material->SuppressInSubview() || RB_MaterialIsSkyForSSAODepth( material ) ) {
		return false;
	}

	return true;
}

/*
==================
RB_CaptureCelWorldDepthImage

Snapshots world-only depth before the real depth prepass, the same way SSAO
does. The pass runs at all only while r_celShadingWorld is enabled, so the cost
belongs entirely to the cel mode.
==================
*/
static void RB_CaptureCelWorldDepthImage( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	rbCelWorldDepthFrame = -1;
	rbCelWorldDepthWidth = 0;
	rbCelWorldDepthHeight = 0;

	if ( !RB_CelWorldOutlineRequestedForCurrentView() || globalImages == NULL || backEnd.viewDef == NULL ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	idImage *worldDepthImage = RB_EnsureSSAODepthScratchImage( rbCelWorldDepthImage, "_celWorldDepth", viewportWidth, viewportHeight );
	if ( worldDepthImage == NULL ) {
		return;
	}

	RB_LogComment( "---------- RB_CaptureCelWorldDepthImage ----------\n" );

	glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
	const int rendered = RB_STD_FillDepthBufferFiltered( drawSurfs, numDrawSurfs, RB_CelWorldDepthSurfFilter );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

	if ( rendered > 0 ) {
		worldDepthImage->CopyDepthbuffer(
			backEnd.viewDef->viewport.x1,
			backEnd.viewDef->viewport.y1,
			viewportWidth,
			viewportHeight );
		rbCelWorldDepthFrame = backEnd.frameCount;
		rbCelWorldDepthWidth = viewportWidth;
		rbCelWorldDepthHeight = viewportHeight;
	} else {
		RB_ReportCelWorldOutlineSkip( "no world surfaces passed the depth snapshot filter" );
	}

	RB_RestoreAfterSSAOWorldDepthCapture();
	RB_BeginDrawingView();
}

/*
=============================================================================================

SHADER PASSES

=============================================================================================
*/

/*
==================
RB_SetProgramEnvironment

Sets variables that can be used by all vertex programs
==================
*/
void RB_SetProgramEnvironment( void ) {
	float	parm[4];
	int		pot;

	if ( !glConfig.ARBVertexProgramAvailable ) {
		return;
	}

#if 0
	// screen power of two correction factor, one pixel in so we don't get a bilerp
	// of an uncopied pixel
	int	 w = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	pot = globalImages->currentRenderImage->GetOpts().width;
	if ( w == pot ) {
		parm[0] = 1.0;
	} else {
		parm[0] = (float)(w-1) / pot;
	}

	int	 h = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	pot = globalImages->currentRenderImage->GetOpts().height;
	if ( h == pot ) {
		parm[1] = 1.0;
	} else {
		parm[1] = (float)(h-1) / pot;
	}

	parm[2] = 0;
	parm[3] = 1;
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 0, parm );
#else
	// screen power of two correction factor, assuming the copy to _currentRender
	// also copied an extra row and column for the bilerp
	int	 w = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	pot = globalImages->currentRenderImage->GetOpts().width;
	parm[0] = (float)w / pot;

	int	 h = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	pot = globalImages->currentRenderImage->GetOpts().height;
	parm[1] = (float)h / pot;

	parm[2] = 0.0f;
	parm[3] = 1.0f;
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 0, parm );
#endif

	if ( glConfig.ARBFragmentProgramAvailable ) {
		glProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, parm );

		// window coord to 0.0 to 1.0 conversion
		parm[0] = 1.0f / w;
		parm[1] = 1.0f / h;
		parm[2] = 0.0f;
		parm[3] = 1.0f;
		glProgramEnvParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 1, parm );
	}

	//
	// set eye position in global space
	//
	parm[0] = backEnd.viewDef->renderView.vieworg[0];
	parm[1] = backEnd.viewDef->renderView.vieworg[1];
	parm[2] = backEnd.viewDef->renderView.vieworg[2];
	parm[3] = 1.0;
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 1, parm );


}

/*
==================
RB_SetProgramEnvironmentSpace

Sets variables related to the current space that can be used by all vertex programs
==================
*/
void RB_SetProgramEnvironmentSpace( void ) {
	if ( !glConfig.ARBVertexProgramAvailable ) {
		return;
	}

	const struct viewEntity_s *space = backEnd.currentSpace;
	float	parm[4];

	// set eye position in local space
	R_GlobalPointToLocal( space->modelMatrix, backEnd.viewDef->renderView.vieworg, *(idVec3 *)parm );
	parm[3] = 1.0;
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 5, parm );

	// we need the model matrix without it being combined with the view matrix
	// so we can transform local vectors to global coordinates
	parm[0] = space->modelMatrix[0];
	parm[1] = space->modelMatrix[4];
	parm[2] = space->modelMatrix[8];
	parm[3] = space->modelMatrix[12];
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 6, parm );
	parm[0] = space->modelMatrix[1];
	parm[1] = space->modelMatrix[5];
	parm[2] = space->modelMatrix[9];
	parm[3] = space->modelMatrix[13];
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 7, parm );
	parm[0] = space->modelMatrix[2];
	parm[1] = space->modelMatrix[6];
	parm[2] = space->modelMatrix[10];
	parm[3] = space->modelMatrix[14];
	glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, 8, parm );
}

/*
===============================================================================

	Shared classic GUI OpenGL consumer

	The shared domain is view-atomic.  Nothing below may issue a draw until every
	drawable surface and every evaluated pass has been copied into the prepared
	plan.  The legacy draw-surface pointer is used only for vertex/index caches and
	optional baked stage-color data; material stages and shader registers are not
	consulted here.

===============================================================================
*/

enum rbSharedGuiGLReject_t {
	RB_SHARED_GUI_GL_REJECT_VIEW = 1,
	RB_SHARED_GUI_GL_REJECT_MUTATED_VIEW,
	RB_SHARED_GUI_GL_REJECT_CAPACITY,
	RB_SHARED_GUI_GL_REJECT_DRAW_RANGE,
	RB_SHARED_GUI_GL_REJECT_GEOMETRY,
	RB_SHARED_GUI_GL_REJECT_VERTEX_CACHE,
	RB_SHARED_GUI_GL_REJECT_INDEX_CACHE,
	RB_SHARED_GUI_GL_REJECT_PASS_RANGE,
	RB_SHARED_GUI_GL_REJECT_PASS_STATE,
	RB_SHARED_GUI_GL_REJECT_TEXTURE,
	RB_SHARED_GUI_GL_REJECT_TEXTURE_CAPACITY,
	RB_SHARED_GUI_GL_REJECT_COVERAGE
};

typedef struct rbSharedGuiGLPreparedPass_s {
	const rendererEvaluatedMaterialPass_t	*pass;
	idImage					*image;
	textureFilter_t				filter;
	textureRepeat_t				repeat;
	int					stateBits;
	int					cullType;
	GLenum					alphaFunction;
} rbSharedGuiGLPreparedPass_t;

typedef struct rbSharedGuiGLPreparedDraw_s {
	const classicGuiDomainDraw_t	*draw;
	const drawSurf_t			*surf;
	const srfTriangles_t		*tri;
	int				firstPass;
	int				passCount;
} rbSharedGuiGLPreparedDraw_t;

typedef struct rbSharedGuiGLPreparedView_s {
	const classicGuiDomainView_t	*view;
	int				drawCount;
	int				passCount;
	int				drawablePasses;
	int				noopPasses;
	bool				seenSourceSurfaces[ SCENE_PACKET_MAX_DRAWS ];
	rbSharedGuiGLPreparedDraw_t	draws[ CLASSIC_GUI_DOMAIN_MAX_DRAWS ];
	rbSharedGuiGLPreparedPass_t	passes[ CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES ];
} rbSharedGuiGLPreparedView_t;

// The renderer backend is single-threaded.  Keeping this plan out of the stack
// also makes the fixed domain capacities explicit at the backend boundary.
static rbSharedGuiGLPreparedView_t rbSharedGuiGLPreparedView;

static int RB_SharedGuiGLFailureDetail( rbSharedGuiGLReject_t reason,
		int drawIndex = -1, int passIndex = -1 ) {
	const int drawDetail = drawIndex >= 0 ? Min( drawIndex + 1, 9999 ) : 0;
	const int passDetail = passIndex >= 0 ? Min( passIndex + 1, 255 ) : 0;
	return static_cast<int>( reason ) * 1000000 + drawDetail * 256 + passDetail;
}

static bool RB_SharedGuiGLFloatValid( float value ) {
	return value == value && value >= -FLT_MAX && value <= FLT_MAX;
}

static bool RB_SharedGuiGLMatrixValid( const float *matrix, int count ) {
	if ( matrix == NULL || count <= 0 ) {
		return false;
	}
	for ( int i = 0; i < count; ++i ) {
		if ( !RB_SharedGuiGLFloatValid( matrix[i] ) ) {
			return false;
		}
	}
	return true;
}

static bool RB_SharedGuiGLCacheValid( const vertCache_t *cache,
		bool indexBuffer, int requiredBytes ) {
	if ( cache == NULL || requiredBytes <= 0 || cache->tag == TAG_FREE
			|| cache->indexBuffer != indexBuffer || cache->offset < 0
			|| cache->size < requiredBytes ) {
		return false;
	}
	if ( cache->vbo != 0 ) {
		return glConfig.ARBVertexBufferObjectAvailable && cache->virtMem == NULL;
	}
	return cache->virtMem != NULL;
}

static bool RB_SharedGuiGLMapSourceBlend( rendererBlendFactor_t factor,
		int &stateBits ) {
	switch ( factor ) {
	case RENDERER_BLEND_ZERO:
		stateBits |= GLS_SRCBLEND_ZERO;
		return true;
	case RENDERER_BLEND_ONE:
		stateBits |= GLS_SRCBLEND_ONE;
		return true;
	case RENDERER_BLEND_SRC_COLOR:
		stateBits |= GLS_SRCBLEND_SRC_COLOR;
		return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_COLOR:
		stateBits |= GLS_SRCBLEND_ONE_MINUS_SRC_COLOR;
		return true;
	case RENDERER_BLEND_DST_COLOR:
		stateBits |= GLS_SRCBLEND_DST_COLOR;
		return true;
	case RENDERER_BLEND_ONE_MINUS_DST_COLOR:
		stateBits |= GLS_SRCBLEND_ONE_MINUS_DST_COLOR;
		return true;
	case RENDERER_BLEND_SRC_ALPHA:
		stateBits |= GLS_SRCBLEND_SRC_ALPHA;
		return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_ALPHA:
		stateBits |= GLS_SRCBLEND_ONE_MINUS_SRC_ALPHA;
		return true;
	case RENDERER_BLEND_DST_ALPHA:
		stateBits |= GLS_SRCBLEND_DST_ALPHA;
		return true;
	case RENDERER_BLEND_ONE_MINUS_DST_ALPHA:
		stateBits |= GLS_SRCBLEND_ONE_MINUS_DST_ALPHA;
		return true;
	case RENDERER_BLEND_SRC_ALPHA_SATURATE:
		stateBits |= GLS_SRCBLEND_ALPHA_SATURATE;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLMapDestinationBlend( rendererBlendFactor_t factor,
		int &stateBits ) {
	switch ( factor ) {
	case RENDERER_BLEND_ZERO:
		stateBits |= GLS_DSTBLEND_ZERO;
		return true;
	case RENDERER_BLEND_ONE:
		stateBits |= GLS_DSTBLEND_ONE;
		return true;
	case RENDERER_BLEND_SRC_COLOR:
		stateBits |= GLS_DSTBLEND_SRC_COLOR;
		return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_COLOR:
		stateBits |= GLS_DSTBLEND_ONE_MINUS_SRC_COLOR;
		return true;
	case RENDERER_BLEND_SRC_ALPHA:
		stateBits |= GLS_DSTBLEND_SRC_ALPHA;
		return true;
	case RENDERER_BLEND_ONE_MINUS_SRC_ALPHA:
		stateBits |= GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA;
		return true;
	case RENDERER_BLEND_DST_ALPHA:
		stateBits |= GLS_DSTBLEND_DST_ALPHA;
		return true;
	case RENDERER_BLEND_ONE_MINUS_DST_ALPHA:
		stateBits |= GLS_DSTBLEND_ONE_MINUS_DST_ALPHA;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLMapDepth( const rendererDepthState_t &depth,
		bool inWorld, int &stateBits ) {
	// Root GUI disables depth as a view-domain rule. GUI emitted onto a 3D
	// surface instead retains the classic ambient walk's depth contract.
	if ( depth.testEnabled != inWorld ) {
		return false;
	}
	if ( !depth.writeEnabled ) {
		stateBits |= GLS_DEPTHMASK;
	}
	switch ( depth.compareOperation ) {
	case RENDERER_COMPARE_LESS_OR_EQUAL:
		stateBits |= GLS_DEPTHFUNC_LESS;
		return true;
	case RENDERER_COMPARE_EQUAL:
		stateBits |= GLS_DEPTHFUNC_EQUAL;
		return true;
	case RENDERER_COMPARE_ALWAYS:
		stateBits |= GLS_DEPTHFUNC_ALWAYS;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLMapCull( rendererCullMode_t cull, int &cullType ) {
	switch ( cull ) {
	case RENDERER_CULL_NONE:
		cullType = CT_TWO_SIDED;
		return true;
	case RENDERER_CULL_FRONT:
		cullType = CT_FRONT_SIDED;
		return true;
	case RENDERER_CULL_BACK:
		cullType = CT_BACK_SIDED;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLMapAlphaCompare( rendererCompareOp_t compare,
		GLenum &alphaFunction ) {
	switch ( compare ) {
	case RENDERER_COMPARE_NEVER:
		alphaFunction = GL_NEVER;
		return true;
	case RENDERER_COMPARE_LESS:
		alphaFunction = GL_LESS;
		return true;
	case RENDERER_COMPARE_EQUAL:
		alphaFunction = GL_EQUAL;
		return true;
	case RENDERER_COMPARE_LESS_OR_EQUAL:
		alphaFunction = GL_LEQUAL;
		return true;
	case RENDERER_COMPARE_GREATER:
		alphaFunction = GL_GREATER;
		return true;
	case RENDERER_COMPARE_NOT_EQUAL:
		alphaFunction = GL_NOTEQUAL;
		return true;
	case RENDERER_COMPARE_GREATER_OR_EQUAL:
		alphaFunction = GL_GEQUAL;
		return true;
	case RENDERER_COMPARE_ALWAYS:
		alphaFunction = GL_ALWAYS;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLBuildState( const rendererEvaluatedMaterialPass_t &pass,
		bool inWorld, int &stateBits, GLenum &alphaFunction, int &cullType ) {
	stateBits = 0;
	alphaFunction = GL_ALWAYS;
	cullType = CT_FRONT_SIDED;
	const bool alphaCoverage = pass.blend.sourceAlpha == RENDERER_BLEND_ONE &&
		pass.blend.destinationAlpha == RENDERER_BLEND_ONE_MINUS_SRC_ALPHA &&
		pass.blend.sourceColor == RENDERER_BLEND_SRC_ALPHA && pass.blend.destinationColor == RENDERER_BLEND_ONE_MINUS_SRC_ALPHA;

	if ( pass.kind != ( inWorld ? RENDERER_MATERIAL_PASS_SURFACE
			: RENDERER_MATERIAL_PASS_GUI )
			|| ( inWorld
				? pass.programFamily != RENDERER_PROGRAM_FIXED
				: ( pass.programFamily != RENDERER_PROGRAM_GUI
					&& pass.programFamily != RENDERER_PROGRAM_FIXED ) )
			|| pass.programKey != 0 || pass.texgen != RENDERER_TEXGEN_EXPLICIT
			|| pass.textureSemantic != RENDERER_TEXTURE_DIFFUSE
			|| pass.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| (!alphaCoverage && (pass.blend.sourceAlpha != pass.blend.sourceColor
				|| pass.blend.destinationAlpha != pass.blend.destinationColor)) ) {
		return false;
	}
	const bool replacementBlend = pass.blend.sourceColor == RENDERER_BLEND_ONE
		&& pass.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( pass.blend.enabled == replacementBlend ) {
		return false;
	}
	if ( !RB_SharedGuiGLMapSourceBlend( pass.blend.sourceColor, stateBits )
			|| !RB_SharedGuiGLMapDestinationBlend(
				pass.blend.destinationColor, stateBits )
			|| !RB_SharedGuiGLMapDepth( pass.depth, inWorld, stateBits )
			|| !RB_SharedGuiGLMapCull( pass.cull, cullType ) ) {
		return false;
	}
	if (alphaCoverage) stateBits |= GLS_ALPHA_COVERAGE;

	if ( ( pass.colorWriteMask
			& ~static_cast<std::uint32_t>( RENDERER_COLOR_WRITE_RGBA ) ) != 0 ) {
		return false;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		stateBits |= GLS_REDMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		stateBits |= GLS_GREENMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		stateBits |= GLS_BLUEMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		stateBits |= GLS_ALPHAMASK;
	}

	return RB_SharedGuiGLMapAlphaCompare(
		pass.alphaTestCompareOperation, alphaFunction );
}

static bool RB_SharedGuiGLPassDispositionValid(
		const rendererEvaluatedMaterialPass_t &pass ) {
	if ( pass.active != ( pass.condition != 0.0f ) ) {
		return false;
	}
	switch ( pass.disposition ) {
	case RENDERER_MATERIAL_PASS_DRAW:
	case RENDERER_MATERIAL_PASS_NOOP_ZERO_ONE_BLEND:
	case RENDERER_MATERIAL_PASS_NOOP_BLACK_ADDITIVE:
	case RENDERER_MATERIAL_PASS_NOOP_TRANSPARENT_ALPHA:
		return pass.active;
	case RENDERER_MATERIAL_PASS_INACTIVE_CONDITION:
		return !pass.active;
	default:
		return false;
	}
}

static bool RB_SharedGuiGLSourceNoopValid(
		const classicGuiDomainDraw_t &draw ) {
	switch ( draw.sourceSurface ) {
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_NULL_SURFACE:
		if ( draw.legacyDrawSurf != NULL ) {
			return false;
		}
		break;
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_MISSING_MATERIAL:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_NO_AMBIENT:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_PORTAL_SKY:
	case CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_NOOP_EMPTY_GEOMETRY:
		if ( draw.legacyDrawSurf == NULL ) {
			return false;
		}
		break;
	default:
		return false;
	}
	return !draw.packetBacked && draw.drawPacketIndex == -1
		&& draw.firstEvaluatedPass == -1 && draw.evaluatedPassCount == 0
		&& draw.activePassCount == 0 && draw.drawablePassCount == 0
		&& draw.inactivePassCount == 0 && draw.activeNoopPassCount == 0
		&& draw.noopPassCount == 0;
}

static bool RB_SharedGuiGLTextureBindingValid(
		const rendererEvaluatedMaterialPass_t &pass,
		const materialResourceTextureBinding_t *binding, idImage *&image ) {
	image = NULL;
	if ( binding == NULL || pass.textureResourceId == 0
			|| binding != R_MaterialResourceTable_ResolveTextureResource(
				pass.textureResourceId )
			|| binding->textureResourceId != pass.textureResourceId
			|| binding->image == NULL || binding->stageIndex != pass.sourceStageIndex
			|| binding->textureHandle == 0 || !binding->loaded
			|| binding->defaulted || binding->missing
			|| binding->filter < TF_LINEAR || binding->filter > TF_DEFAULT
			|| binding->repeat < TR_REPEAT || binding->repeat > TR_CLAMP_TO_ZERO_ALPHA ) {
		return false;
	}

	image = const_cast<idImage *>( binding->image );
	const idImageOpts &opts = image->GetOpts();
	return image->IsLoaded() && !image->IsDefaulted()
		&& image->GetDeviceHandle() == binding->textureHandle
		&& opts.textureType == TT_2D && opts.width > 0 && opts.height > 0;
}

static bool RB_SharedGuiGLPreflight( const viewDef_t *viewDef,
		const classicGuiDomainView_t &view, int &failureDetail ) {
	rbSharedGuiGLPreparedView_t &prepared = rbSharedGuiGLPreparedView;
	// Clear the plan header and the seen-surface bitmap. The draws/passes pools
	// below them are zeroed entry-by-entry as slots are claimed, so no byte of
	// them is read before it is written; clearing all ~0.5MB per view per frame
	// was pure memory-bandwidth waste.
	memset( &prepared, 0, offsetof( rbSharedGuiGLPreparedView_t, draws ) );
	prepared.view = &view;
	const bool inWorld = view.scope == CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD;

	if ( view.viewDef != viewDef || !view.ready
			|| ( !inWorld && viewDef->viewEntitys != NULL )
			|| ( inWorld && viewDef->viewEntitys == NULL )
			|| ( !inWorld && view.sourceSurfaceCount != viewDef->numDrawSurfs )
			|| ( inWorld && view.sourceSurfaceCount > viewDef->numDrawSurfs )
			|| view.sourceSurfaceCount < 0
			|| view.sourceSurfaceCount > SCENE_PACKET_MAX_DRAWS
			|| view.drawableSurfaceCount < 0
			|| view.drawableSurfaceCount > view.sourceSurfaceCount
			|| view.noopSurfaceCount
				!= view.sourceSurfaceCount - view.drawableSurfaceCount
			|| view.drawCount < 0 || view.drawCount > CLASSIC_GUI_DOMAIN_MAX_DRAWS
			|| view.evaluatedPassCount < 0
			|| view.evaluatedPassCount > CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES
			|| ( viewDef->numDrawSurfs > 0 && viewDef->drawSurfs == NULL ) ) {
		failureDetail = RB_SharedGuiGLFailureDetail( RB_SHARED_GUI_GL_REJECT_VIEW );
		return false;
	}

	if ( viewDef->isSubview || viewDef->isMirror || viewDef->isXraySubview
			|| viewDef->isEditor || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->numClipPlanes != 0
			|| ( !inWorld && ( viewDef->renderWorld != NULL
				|| viewDef->viewLights != NULL ) )
			|| viewDef->numOutlineDrawSurfs != 0 || !RB_SharedDomainTargetAllowed()
			|| r_showOverDraw.GetInteger() != 0 || r_singleTriangle.GetBool() ) {
		failureDetail = RB_SharedGuiGLFailureDetail(
			RB_SHARED_GUI_GL_REJECT_MUTATED_VIEW );
		return false;
	}

	if ( glConfig.maxTextureUnits < 1 || glConfig.maxTextureImageUnits < 1
			|| glConfig.maxTextureCoords < 1 || !glConfig.isInitialized
			|| globalImages == NULL ) {
		failureDetail = RB_SharedGuiGLFailureDetail( RB_SHARED_GUI_GL_REJECT_CAPACITY );
		return false;
	}

	if ( view.viewportX1 != viewDef->viewport.x1
			|| view.viewportY1 != viewDef->viewport.y1
			|| view.viewportX2 != viewDef->viewport.x2
			|| view.viewportY2 != viewDef->viewport.y2
			|| view.scissorX1 != viewDef->scissor.x1
			|| view.scissorY1 != viewDef->scissor.y1
			|| view.scissorX2 != viewDef->scissor.x2
			|| view.scissorY2 != viewDef->scissor.y2
			|| memcmp( view.projectionMatrix, viewDef->projectionMatrix,
				sizeof( view.projectionMatrix ) ) != 0
			|| !RB_SharedGuiGLMatrixValid( view.projectionMatrix, 16 ) ) {
		failureDetail = RB_SharedGuiGLFailureDetail(
			RB_SHARED_GUI_GL_REJECT_MUTATED_VIEW );
		return false;
	}

	int sourceSurfacePrevious = -1;
	int evaluatedPasses = 0;
	int activePasses = 0;
	int inactivePasses = 0;
	int activeNoopPasses = 0;
	int sourceNoopSurfaces = 0;
	for ( int drawIndex = 0; drawIndex < view.drawCount; ++drawIndex ) {
		const classicGuiDomainDraw_t *draw = R_ClassicGuiDomain_ViewDraw(
			view, drawIndex );
		if ( draw == NULL || draw->sourceSurfaceIndex < 0
				|| draw->sourceSurfaceIndex >= viewDef->numDrawSurfs
				|| draw->sourceSurfaceIndex >= SCENE_PACKET_MAX_DRAWS
				|| draw->sourceSurfaceIndex <= sourceSurfacePrevious
				|| prepared.seenSourceSurfaces[draw->sourceSurfaceIndex]
				|| viewDef->drawSurfs[draw->sourceSurfaceIndex] != draw->legacyDrawSurf ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_DRAW_RANGE, drawIndex );
			return false;
		}
		if ( inWorld && ( draw->legacyDrawSurf == NULL
				|| ( draw->legacyDrawSurf->dsFlags & DSF_IN_WORLD_GUI ) == 0 ) ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_DRAW_RANGE, drawIndex );
			return false;
		}
		prepared.seenSourceSurfaces[draw->sourceSurfaceIndex] = true;
		sourceSurfacePrevious = draw->sourceSurfaceIndex;
		if ( draw->sourceSurface != CLASSIC_GUI_DOMAIN_SOURCE_SURFACE_DRAWABLE ) {
			if ( !RB_SharedGuiGLSourceNoopValid( *draw ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_DRAW_RANGE, drawIndex );
				return false;
			}
			sourceNoopSurfaces++;
			continue;
		}
		if ( !draw->packetBacked || draw->legacyDrawSurf == NULL ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_DRAW_RANGE, drawIndex );
			return false;
		}

		const drawSurf_t *surf = draw->legacyDrawSurf;
		const srfTriangles_t *tri = surf->geo;
		if ( tri == NULL || draw->firstIndex != 0 || draw->vertexOffset != 0
				|| draw->tableGeneration != view.tableGeneration
				|| draw->hasAmbientCache != ( tri->ambientCache != NULL )
				|| draw->hasIndexCache != ( tri->indexCache != NULL )
				|| draw->vertexCount <= 0 || draw->indexCount <= 0
				|| draw->indexCount % 3 != 0
				|| tri->numVerts != draw->vertexCount
				|| tri->numIndexes != draw->indexCount
				|| draw->vertexCount > idMath::INT_MAX / static_cast<int>( sizeof( idDrawVert ) )
				|| draw->indexCount > idMath::INT_MAX / static_cast<int>( sizeof( glIndex_t ) )
				|| !RB_SharedGuiGLMatrixValid( draw->modelViewMatrix, 16 ) ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_GEOMETRY, drawIndex );
			return false;
		}
		const long long scissorWidth = static_cast<long long>( draw->scissorX2 )
			- draw->scissorX1 + 1;
		const long long scissorHeight = static_cast<long long>( draw->scissorY2 )
			- draw->scissorY1 + 1;
		if ( scissorWidth <= 0 || scissorHeight <= 0
				|| scissorWidth > idMath::INT_MAX || scissorHeight > idMath::INT_MAX ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_GEOMETRY, drawIndex );
			return false;
		}

		if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true )
				|| !RB_SharedGuiGLCacheValid( tri->ambientCache, false,
					draw->vertexCount * static_cast<int>( sizeof( idDrawVert ) ) ) ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_VERTEX_CACHE, drawIndex );
			return false;
		}
		R_TouchVertexCache( tri->ambientCache );

		if ( tri->indexCache != NULL ) {
			if ( !RB_SharedGuiGLCacheValid( tri->indexCache, true,
					draw->indexCount * static_cast<int>( sizeof( glIndex_t ) ) ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_INDEX_CACHE, drawIndex );
				return false;
			}
			R_TouchVertexCache( tri->indexCache );
		}
		if ( ( !r_useIndexBuffers.GetBool() || tri->indexCache == NULL )
				&& tri->indexes == NULL ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_INDEX_CACHE, drawIndex );
			return false;
		}

		if ( surf->decalColorCache != NULL ) {
			const long long decalBytes = static_cast<long long>( surf->decalColorOffset )
				+ static_cast<long long>( surf->decalColorStride )
					* surf->decalColorStageCount;
			if ( surf->decalColorOffset < 0 || surf->decalColorStride < draw->vertexCount * 4
					|| surf->decalColorStageCount <= 0 || decalBytes <= 0
					|| decalBytes > idMath::INT_MAX
					|| !RB_SharedGuiGLCacheValid( surf->decalColorCache, false,
						static_cast<int>( decalBytes ) ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_VERTEX_CACHE, drawIndex );
				return false;
			}
			R_TouchVertexCache( surf->decalColorCache );
		}

		if ( draw->evaluatedPassCount < 0
				|| draw->evaluatedPassCount > static_cast<int>(
					RENDERER_CONTRACT_MAX_MATERIAL_PASSES )
				|| prepared.passCount > CLASSIC_GUI_DOMAIN_MAX_EVALUATED_PASSES
					- draw->evaluatedPassCount ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_PASS_RANGE, drawIndex );
			return false;
		}

		rbSharedGuiGLPreparedDraw_t &preparedDraw = prepared.draws[prepared.drawCount++];
		std::memset( &preparedDraw, 0, sizeof( preparedDraw ) );
		preparedDraw.draw = draw;
		preparedDraw.surf = surf;
		preparedDraw.tri = tri;
		preparedDraw.firstPass = prepared.passCount;
		preparedDraw.passCount = draw->evaluatedPassCount;

		int drawActivePasses = 0;
		int drawInactivePasses = 0;
		int drawDrawablePasses = 0;
		int drawActiveNoopPasses = 0;
		for ( int passIndex = 0; passIndex < draw->evaluatedPassCount; ++passIndex ) {
			const rendererEvaluatedMaterialPass_t *pass =
				R_ClassicGuiDomain_DrawPass( *draw, passIndex );
			const materialResourceTextureBinding_t *binding =
				R_ClassicGuiDomain_DrawPassTexture( *draw, passIndex );
			if ( pass == NULL || pass->order != static_cast<std::uint32_t>( passIndex )
					|| pass->sourceStageIndex < 0
					|| pass->kind != ( inWorld
						? RENDERER_MATERIAL_PASS_SURFACE
						: RENDERER_MATERIAL_PASS_GUI )
					|| pass->textureSemantic != RENDERER_TEXTURE_DIFFUSE
					|| pass->texgen != RENDERER_TEXGEN_EXPLICIT
					|| ( pass->programFamily != RENDERER_PROGRAM_GUI
						&& pass->programFamily != RENDERER_PROGRAM_FIXED )
					|| pass->programKey != 0
					|| pass->vertexColor < RENDERER_VERTEX_COLOR_IGNORE
					|| pass->vertexColor > RENDERER_VERTEX_COLOR_INVERSE_MODULATE
					|| !RB_SharedGuiGLPassDispositionValid( *pass )
					|| !RB_SharedGuiGLFloatValid( pass->condition )
					|| !RB_SharedGuiGLMatrixValid( pass->color, 4 )
					|| !RB_SharedGuiGLMatrixValid( pass->textureMatrix, 6 )
					|| !RB_SharedGuiGLFloatValid( pass->alphaTest )
					|| !RB_SharedGuiGLFloatValid( pass->polygonOffsetFactor )
					|| !RB_SharedGuiGLFloatValid( pass->polygonOffsetUnits )
					|| static_cast<double>( pass->textureMatrix[2] )
						< -static_cast<double>( idMath::INT_MAX ) - 1.0
					|| static_cast<double>( pass->textureMatrix[2] )
						> static_cast<double>( idMath::INT_MAX )
					|| static_cast<double>( pass->textureMatrix[5] )
						< -static_cast<double>( idMath::INT_MAX ) - 1.0
					|| static_cast<double>( pass->textureMatrix[5] )
						> static_cast<double>( idMath::INT_MAX ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_PASS_STATE, drawIndex, passIndex );
				return false;
			}

			rbSharedGuiGLPreparedPass_t &preparedPass =
				prepared.passes[prepared.passCount];
			std::memset( &preparedPass, 0, sizeof( preparedPass ) );
			if ( !RB_SharedGuiGLBuildState( *pass, inWorld,
					preparedPass.stateBits,
					preparedPass.alphaFunction, preparedPass.cullType ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_PASS_STATE, drawIndex, passIndex );
				return false;
			}

			if ( !RB_SharedGuiGLTextureBindingValid(
					*pass, binding, preparedPass.image ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_TEXTURE, drawIndex, passIndex );
				return false;
			}
			preparedPass.pass = pass;
			preparedPass.filter = binding->filter;
			preparedPass.repeat = binding->repeat;

			if ( pass->disposition == RENDERER_MATERIAL_PASS_DRAW ) {
				drawDrawablePasses++;
				prepared.drawablePasses++;
			}
			if ( pass->active ) {
				drawActivePasses++;
				activePasses++;
				if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
					drawActiveNoopPasses++;
					activeNoopPasses++;
				}
			} else {
				drawInactivePasses++;
				inactivePasses++;
			}
			if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				prepared.noopPasses++;
			}
			if ( pass->disposition == RENDERER_MATERIAL_PASS_DRAW
					&& pass->vertexColor != RENDERER_VERTEX_COLOR_IGNORE
					&& ( glConfig.maxTextureUnits < 2
						|| glConfig.maxTextureImageUnits < 2
						|| glConfig.maxTextureCoords < 2
						|| globalImages->whiteImage == NULL
						|| !globalImages->whiteImage->IsLoaded()
						|| globalImages->whiteImage->IsDefaulted()
						|| globalImages->whiteImage->GetOpts().textureType != TT_2D
						|| globalImages->whiteImage->GetDeviceHandle() == 0 ) ) {
				failureDetail = RB_SharedGuiGLFailureDetail(
					RB_SHARED_GUI_GL_REJECT_TEXTURE_CAPACITY,
					drawIndex, passIndex );
				return false;
			}

			prepared.passCount++;
			evaluatedPasses++;
		}

		if ( drawActivePasses != draw->activePassCount
				|| drawInactivePasses != draw->inactivePassCount
				|| drawDrawablePasses != draw->drawablePassCount
				|| drawActiveNoopPasses != draw->activeNoopPassCount
				|| draw->noopPassCount != drawInactivePasses + drawActiveNoopPasses ) {
			failureDetail = RB_SharedGuiGLFailureDetail(
				RB_SHARED_GUI_GL_REJECT_COVERAGE, drawIndex );
			return false;
		}
	}

	if ( prepared.drawCount != view.drawableSurfaceCount
			|| sourceNoopSurfaces != view.noopSurfaceCount
			|| evaluatedPasses != view.evaluatedPassCount
			|| activePasses != view.activePassCount
			|| inactivePasses != view.inactivePassCount
			|| prepared.drawablePasses != view.drawablePassCount
			|| activeNoopPasses != view.activeNoopPassCount
			|| prepared.noopPasses != view.noopPassCount ) {
		failureDetail = RB_SharedGuiGLFailureDetail(
			RB_SHARED_GUI_GL_REJECT_COVERAGE );
		return false;
	}

	return true;
}

static void RB_SharedGuiGLLoadTextureMatrix(
		const rendererEvaluatedMaterialPass_t &pass ) {
	float matrix[16] = {
		pass.textureMatrix[0], pass.textureMatrix[3], 0.0f, 0.0f,
		pass.textureMatrix[1], pass.textureMatrix[4], 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		pass.textureMatrix[2], pass.textureMatrix[5], 0.0f, 1.0f
	};
	// Match RB_GetShaderTextureMatrix exactly so large scrolling offsets retain
	// classic fixed-function precision and wrapping behavior.
	if ( matrix[12] < -40.0f || matrix[12] > 40.0f ) {
		matrix[12] -= static_cast<int>( matrix[12] );
	}
	if ( matrix[13] < -40.0f || matrix[13] > 40.0f ) {
		matrix[13] -= static_cast<int>( matrix[13] );
	}
	glMatrixMode( GL_TEXTURE );
	glLoadMatrixf( matrix );
	glMatrixMode( GL_MODELVIEW );
}

static bool RB_SharedGuiGLHasBakedStageColor( const drawSurf_t *surf,
		int sourceStageIndex ) {
	return surf->decalColorCache != NULL && sourceStageIndex >= 0
		&& sourceStageIndex < surf->decalColorStageCount
		&& surf->decalColorStride > 0;
}

static void RB_SharedGuiGLPrepareVertexColor( const drawSurf_t *surf,
		idDrawVert *ambientVertices, const rendererEvaluatedMaterialPass_t &pass ) {
	if ( pass.vertexColor == RENDERER_VERTEX_COLOR_IGNORE ) {
		glDisableClientState( GL_COLOR_ARRAY );
		glColor4fv( pass.color );
		return;
	}

	RB_SetStageVertexColorPointer( surf, pass.sourceStageIndex, ambientVertices );
	glEnableClientState( GL_COLOR_ARRAY );
	if ( pass.vertexColor == RENDERER_VERTEX_COLOR_INVERSE_MODULATE ) {
		GL_TexEnv( GL_COMBINE_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_TEXTURE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_PRIMARY_COLOR_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_ONE_MINUS_SRC_COLOR );
		glTexEnvi( GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1 );
		glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_ALPHA_ARB, GL_MODULATE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_ARB, GL_TEXTURE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_ALPHA_ARB, GL_PRIMARY_COLOR_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_ARB, GL_SRC_ALPHA );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_ALPHA_ARB, GL_SRC_ALPHA );
		glTexEnvi( GL_TEXTURE_ENV, GL_ALPHA_SCALE, 1 );
	}

	if ( !RB_SharedGuiGLHasBakedStageColor( surf, pass.sourceStageIndex )
			&& ( pass.color[0] != 1.0f || pass.color[1] != 1.0f
				|| pass.color[2] != 1.0f || pass.color[3] != 1.0f ) ) {
		GL_SelectTexture( 1 );
		globalImages->whiteImage->Bind();
		GL_TexEnv( GL_COMBINE_ARB );
		glTexEnvfv( GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, pass.color );
		glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_PREVIOUS_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_CONSTANT_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_SRC_COLOR );
		glTexEnvi( GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1 );
		glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_ALPHA_ARB, GL_MODULATE );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_ARB, GL_PREVIOUS_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_ALPHA_ARB, GL_CONSTANT_ARB );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_ARB, GL_SRC_ALPHA );
		glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_ALPHA_ARB, GL_SRC_ALPHA );
		glTexEnvi( GL_TEXTURE_ENV, GL_ALPHA_SCALE, 1 );
		GL_SelectTexture( 0 );
	}
}

static void RB_SharedGuiGLFinishPass(
		const rendererEvaluatedMaterialPass_t &pass ) {
	glMatrixMode( GL_TEXTURE );
	glLoadIdentity();
	glMatrixMode( GL_MODELVIEW );
	if ( pass.alphaTestEnabled ) {
		glDisable( GL_ALPHA_TEST );
	}
	if ( pass.polygonOffsetEnabled ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( pass.vertexColor != RENDERER_VERTEX_COLOR_IGNORE ) {
		glDisableClientState( GL_COLOR_ARRAY );
		GL_SelectTexture( 1 );
		GL_TexEnv( GL_MODULATE );
		globalImages->BindNull();
		GL_SelectTexture( 0 );
		GL_TexEnv( GL_MODULATE );
	}
}

static void RB_SharedGuiGLRestoreState( bool inWorld ) {
	glDisable( GL_ALPHA_TEST );
	glDisable( GL_POLYGON_OFFSET_FILL );
	glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	glDisableClientState( GL_COLOR_ARRAY );
	glEnableClientState( GL_VERTEX_ARRAY );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glMatrixMode( GL_TEXTURE );
	glLoadIdentity();
	glMatrixMode( GL_MODELVIEW );
	GL_TexEnv( GL_MODULATE );
	globalImages->BindNull();
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBlendEquation( GL_FUNC_ADD );
	glEnable( GL_BLEND );
	glEnable( GL_SCISSOR_TEST );
	if ( inWorld ) {
		glEnable( GL_DEPTH_TEST );
	} else {
		glDisable( GL_DEPTH_TEST );
	}
	glDisable( GL_STENCIL_TEST );
	GL_State( ( inWorld ? GLS_DEPTHFUNC_EQUAL : 0 )
		| GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO );
	GL_Cull( CT_FRONT_SIDED );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
}

static bool RB_DrawSharedGuiViewForScope( const viewDef_t *viewDef,
		classicGuiDomainScope_t scope ) {
	const bool inWorld = scope == CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD;
	if ( viewDef == NULL ) {
		R_ClassicGuiDomain_RecordBackendFallback( NULL,
			CLASSIC_GUI_DOMAIN_BACKEND_GL,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			RB_SharedGuiGLFailureDetail( RB_SHARED_GUI_GL_REJECT_VIEW ) );
		return false;
	}

	const classicGuiDomainView_t *view = inWorld
		? R_ClassicGuiDomain_FindInWorldView( viewDef )
		: R_ClassicGuiDomain_FindRootView( viewDef );
	if ( view == NULL ) {
		R_ClassicGuiDomain_RecordBackendFallback( viewDef,
			CLASSIC_GUI_DOMAIN_BACKEND_GL,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			RB_SharedGuiGLFailureDetail( RB_SHARED_GUI_GL_REJECT_VIEW ) );
		return false;
	}
	if ( view->scope != scope || view->backendOutcome[ CLASSIC_GUI_DOMAIN_BACKEND_GL ]
			== CLASSIC_GUI_DOMAIN_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		R_ClassicGuiDomain_RecordBackendFallback( viewDef,
			CLASSIC_GUI_DOMAIN_BACKEND_GL,
			view->failure != CLASSIC_GUI_DOMAIN_FAILURE_NONE
				? view->failure : CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
		return false;
	}

	int failureDetail = 0;
	if ( !RB_SharedGuiGLPreflight( viewDef, *view, failureDetail ) ) {
		R_ClassicGuiDomain_RecordBackendFallback( viewDef,
			CLASSIC_GUI_DOMAIN_BACKEND_GL,
			CLASSIC_GUI_DOMAIN_FAILURE_BACKEND_REJECTED, failureDetail );
		return false;
	}

	// No return below this point may hand the view back to the legacy aggregate
	// path: the complete view has passed preflight and drawing is now committed.
	backEnd.viewDef = viewDef;
	if ( !inWorld ) {
		backEnd.currentRenderCopied = false;
		backEnd.currentDepthCopied = false;
	}
	backEnd.pc.c_surfaces += inWorld ? view->sourceSurfaceCount
		: viewDef->numDrawSurfs;
	backEnd.depthFunc = GLS_DEPTHFUNC_EQUAL;
	RB_LogComment( inWorld
		? "---------- RB_DrawSharedInWorldGuiView ----------\n"
		: "---------- RB_DrawSharedGuiView ----------\n" );
	if ( !inWorld ) {
		RB_BeginDrawingView();
	}
	if ( glConfig.GLSLProgramAvailable ) {
		glUseProgramObjectARB( 0 );
	}
	if ( glConfig.ARBVertexProgramAvailable ) {
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}
	if ( glConfig.ARBFragmentProgramAvailable ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
	}
	glEnable( GL_BLEND );
	glBlendEquation( GL_FUNC_ADD );
	glEnableClientState( GL_VERTEX_ARRAY );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisable( GL_ALPHA_TEST );
	glDisable( GL_POLYGON_OFFSET_FILL );
	if ( inWorld ) {
		glEnable( GL_DEPTH_TEST );
		glMatrixMode( GL_MODELVIEW );
	} else {
		glDisable( GL_DEPTH_TEST );
	}
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	int drawnPasses = 0;
	int noopPasses = 0;
	for ( int drawIndex = 0; drawIndex < rbSharedGuiGLPreparedView.drawCount;
			drawIndex++ ) {
		const rbSharedGuiGLPreparedDraw_t &preparedDraw =
			rbSharedGuiGLPreparedView.draws[drawIndex];
		const classicGuiDomainDraw_t &draw = *preparedDraw.draw;
		const drawSurf_t *surf = preparedDraw.surf;
		const srfTriangles_t *tri = preparedDraw.tri;

		glLoadMatrixf( draw.modelViewMatrix );
		if ( r_useScissor.GetBool() ) {
			backEnd.currentScissor.x1 = draw.scissorX1;
			backEnd.currentScissor.y1 = draw.scissorY1;
			backEnd.currentScissor.x2 = draw.scissorX2;
			backEnd.currentScissor.y2 = draw.scissorY2;
			glScissor( viewDef->viewport.x1 + draw.scissorX1,
				viewDef->viewport.y1 + draw.scissorY1,
				draw.scissorX2 + 1 - draw.scissorX1,
				draw.scissorY2 + 1 - draw.scissorY1 );
		}

		idDrawVert *ambientVertices = static_cast<idDrawVert *>(
			vertexCache.Position( tri->ambientCache ) );
		glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ),
			RB_DrawVertAttributePointer( ambientVertices,
				offsetof( idDrawVert, xyz ) ) );
		glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ),
			RB_DrawVertAttributePointer( ambientVertices,
				offsetof( idDrawVert, st ) ) );

		for ( int passIndex = 0; passIndex < preparedDraw.passCount; ++passIndex ) {
			const rbSharedGuiGLPreparedPass_t &preparedPass =
				rbSharedGuiGLPreparedView.passes[
					preparedDraw.firstPass + passIndex];
			const rendererEvaluatedMaterialPass_t &pass = *preparedPass.pass;
			if ( pass.disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				noopPasses++;
				continue;
			}

			GL_Cull( preparedPass.cullType );
			RB_SharedGuiGLPrepareVertexColor( surf, ambientVertices, pass );
			GL_SelectTexture( 0 );
			preparedPass.image->SetSamplerState(
				preparedPass.filter, preparedPass.repeat );
			preparedPass.image->Bind();
			GL_State( preparedPass.stateBits );
			glBlendEquation( GL_FUNC_ADD );
			if ( pass.alphaTestEnabled ) {
				glEnable( GL_ALPHA_TEST );
				glAlphaFunc( preparedPass.alphaFunction, pass.alphaTest );
			}
			if ( pass.polygonOffsetEnabled ) {
				glPolygonOffset( pass.polygonOffsetFactor, pass.polygonOffsetUnits );
				glEnable( GL_POLYGON_OFFSET_FILL );
			}
			RB_SharedGuiGLLoadTextureMatrix( pass );
			RB_DrawElementsWithCounters( tri );
			drawnPasses++;
			RB_SharedGuiGLFinishPass( pass );
		}
	}

	RB_SharedGuiGLRestoreState( inWorld );
	const bool coverageRecorded = R_ClassicGuiDomain_RecordOwned( viewDef,
		CLASSIC_GUI_DOMAIN_BACKEND_GL, drawnPasses, noopPasses );
	if ( !coverageRecorded ) {
		// Drawing is already committed, so never return false and double-render.
		common->Warning( "RB_DrawSharedGuiView: GL ownership coverage rejected after committed draw" );
	}
	return true;
}

bool RB_DrawSharedGuiView( const viewDef_t *viewDef ) {
	return RB_DrawSharedGuiViewForScope( viewDef,
		CLASSIC_GUI_DOMAIN_SCOPE_ROOT_2D );
}

bool RB_DrawSharedInWorldGuiView( const viewDef_t *viewDef ) {
	return RB_DrawSharedGuiViewForScope( viewDef,
		CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD );
}

/*
===============================================================================

	Backend-neutral classic world ambient/material consumer

	ClassicWorldAmbientDomain seals material interpretation and complete-view
	coverage before either backend sees the view.  This adapter retains only the
	legacy geometry bridge.  Every fallible cache, texture, and state check is
	completed before the first shared ambient draw; after commit the pre-fog and
	post-fog ranges execute without a path back to the classic walker.

===============================================================================
*/

enum rbSharedWorldAmbientGLReject_t {
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_VIEW = 1,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_MUTATED_VIEW,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_SPECIAL_EFFECTS,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_TARGET,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_CAPACITY,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_DRAW_RANGE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_GEOMETRY,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_VERTEX_CACHE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_INDEX_CACHE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_PASS_RANGE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_PASS_STATE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_TEXTURE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_TEXTURE_CAPACITY,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_COVERAGE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_PHASE,
	RB_SHARED_WORLD_AMBIENT_GL_REJECT_NATIVE_PBR
};

static float RB_STD_ForceAmbientValue( void );

typedef struct rbSharedWorldAmbientGLPreparedPass_s {
	const rendererEvaluatedMaterialPass_t *pass;
	idImage *image;
	textureFilter_t filter;
	textureRepeat_t repeat;
	int stateBits;
	int cullType;
	GLenum alphaFunction;
} rbSharedWorldAmbientGLPreparedPass_t;

typedef struct rbSharedWorldAmbientGLPreparedDraw_s {
	const classicWorldAmbientDomainDraw_t *draw;
	const drawSurf_t *surf;
	const srfTriangles_t *tri;
	int firstPass;
	int passCount;
} rbSharedWorldAmbientGLPreparedDraw_t;

typedef struct rbSharedWorldAmbientGLPreparedView_s {
	const classicWorldAmbientDomainView_t *view;
	const viewDef_t *viewDef;
	int drawCount;
	int passCount;
	int drawablePasses;
	int noopPasses;
	int submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ];
	int submittedNoops;
	bool ready;
	bool committed;
	bool completedPhase[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ];
	bool seenSourceSurfaces[ SCENE_PACKET_MAX_DRAWS ];
	rbSharedWorldAmbientGLPreparedDraw_t draws[ CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_DRAWS ];
	rbSharedWorldAmbientGLPreparedPass_t passes[ CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES ];
} rbSharedWorldAmbientGLPreparedView_t;

static rbSharedWorldAmbientGLPreparedView_t rbSharedWorldAmbientGLPreparedView;

static int RB_SharedWorldAmbientGLFailureDetail(
		rbSharedWorldAmbientGLReject_t reason, int drawIndex = -1,
		int passIndex = -1 ) {
	const int drawDetail = drawIndex >= 0 ? Min( drawIndex + 1, 9999 ) : 0;
	const int passDetail = passIndex >= 0 ? Min( passIndex + 1, 255 ) : 0;
	return static_cast<int>( reason ) * 1000000 + drawDetail * 256 + passDetail;
}

static bool RB_SharedWorldAmbientGLFail( const viewDef_t *viewDef,
		classicWorldAmbientDomainFailure_t failure, int detail ) {
	R_ClassicWorldAmbientDomain_RecordBackendFallback( viewDef,
		CLASSIC_WORLD_AMBIENT_BACKEND_GL, failure, detail );
	return false;
}

static bool RB_SharedWorldAmbientGLSourceNoopValid(
		const classicWorldAmbientDomainDraw_t &draw ) {
	switch ( draw.sourceSurface ) {
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_NULL_SURFACE:
		if ( draw.legacyDrawSurf != NULL ) {
			return false;
		}
		break;
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_MISSING_MATERIAL:
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_NO_AMBIENT:
	case CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_NOOP_EMPTY_GEOMETRY:
		if ( draw.legacyDrawSurf == NULL ) {
			return false;
		}
		break;
	default:
		return false;
	}
	return !draw.packetBacked && draw.drawPacketIndex == -1
		&& draw.depthDrawPacketIndex == -1 && !draw.depthPrerequisite
		&& draw.firstEvaluatedPass == -1 && draw.evaluatedPassCount == 0
		&& draw.activePassCount == 0 && draw.drawablePassCount == 0
		&& draw.inactivePassCount == 0 && draw.activeNoopPassCount == 0
		&& draw.noopPassCount == 0;
}

static bool RB_SharedWorldAmbientGLMapDepth(
		const rendererDepthState_t &depth, int &stateBits ) {
	if ( !depth.testEnabled ) {
		return false;
	}
	if ( !depth.writeEnabled ) {
		stateBits |= GLS_DEPTHMASK;
	}
	switch ( depth.compareOperation ) {
	case RENDERER_COMPARE_LESS_OR_EQUAL:
		stateBits |= GLS_DEPTHFUNC_LESS;
		return true;
	case RENDERER_COMPARE_EQUAL:
		stateBits |= GLS_DEPTHFUNC_EQUAL;
		return true;
	case RENDERER_COMPARE_ALWAYS:
		stateBits |= GLS_DEPTHFUNC_ALWAYS;
		return true;
	default:
		return false;
	}
}

static bool RB_SharedWorldAmbientGLBuildState(
		const rendererEvaluatedMaterialPass_t &pass,
		rbSharedWorldAmbientGLPreparedPass_t &prepared ) {
	prepared.stateBits = 0;
	prepared.alphaFunction = GL_ALWAYS;
	prepared.cullType = CT_FRONT_SIDED;
	if ( pass.kind != RENDERER_MATERIAL_PASS_SURFACE
			|| pass.programFamily != RENDERER_PROGRAM_FIXED
			|| pass.programKey != 0
			|| pass.texgen != RENDERER_TEXGEN_EXPLICIT
			|| pass.textureSemantic != RENDERER_TEXTURE_DIFFUSE
			|| pass.textureResourceId == 0
			|| pass.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| pass.blend.sourceAlpha != pass.blend.sourceColor
			|| pass.blend.destinationAlpha != pass.blend.destinationColor ) {
		return false;
	}
	const bool replacementBlend = pass.blend.sourceColor == RENDERER_BLEND_ONE
		&& pass.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( pass.blend.enabled == replacementBlend
			|| !RB_SharedGuiGLMapSourceBlend(
				pass.blend.sourceColor, prepared.stateBits )
			|| !RB_SharedGuiGLMapDestinationBlend(
				pass.blend.destinationColor, prepared.stateBits )
			|| !RB_SharedWorldAmbientGLMapDepth(
				pass.depth, prepared.stateBits )
			|| !RB_SharedGuiGLMapCull( pass.cull, prepared.cullType ) ) {
		return false;
	}
	if ( ( pass.colorWriteMask
			& ~static_cast<std::uint32_t>( RENDERER_COLOR_WRITE_RGBA ) ) != 0 ) {
		return false;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		prepared.stateBits |= GLS_REDMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		prepared.stateBits |= GLS_GREENMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		prepared.stateBits |= GLS_BLUEMASK;
	}
	if ( ( pass.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		prepared.stateBits |= GLS_ALPHAMASK;
	}
	return RB_SharedGuiGLMapAlphaCompare(
		pass.alphaTestCompareOperation, prepared.alphaFunction );
}

static bool RB_SharedWorldAmbientGLPreflight( const viewDef_t *viewDef,
		const classicWorldAmbientDomainView_t &view, int &failureDetail ) {
	rbSharedWorldAmbientGLPreparedView_t &prepared =
		rbSharedWorldAmbientGLPreparedView;
	// Clear the plan header and the seen-surface bitmap; the draws/passes pools
	// below them are zeroed entry-by-entry as slots are claimed.
	std::memset( &prepared, 0,
		offsetof( rbSharedWorldAmbientGLPreparedView_t, draws ) );
	prepared.view = &view;
	prepared.viewDef = viewDef;

	if ( viewDef == NULL || view.viewDef != viewDef || !view.ready
			|| viewDef->viewEntitys == NULL
			|| view.sourceSurfaceCount != viewDef->numDrawSurfs
			|| view.sourceSurfaceCount < 0
			|| view.sourceSurfaceCount > SCENE_PACKET_MAX_DRAWS
			|| view.drawableSurfaceCount < 0
			|| view.drawableSurfaceCount > view.sourceSurfaceCount
			|| view.noopSurfaceCount
				!= view.sourceSurfaceCount - view.drawableSurfaceCount
			|| view.drawCount < 0
			|| view.drawCount > CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_DRAWS
			|| view.evaluatedPassCount < 0
			|| view.evaluatedPassCount
				> CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES
			|| ( viewDef->numDrawSurfs > 0 && viewDef->drawSurfs == NULL ) ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_VIEW );
		return false;
	}

	const int allowedRenderFlags =
		RF_NO_GUI | RF_PENUMBRA_MAP | RF_PRIMARY_VIEW;
	if ( viewDef->isSubview || viewDef->isMirror || viewDef->isXraySubview
			|| viewDef->isEditor || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->numClipPlanes != 0
			|| viewDef->renderWorld == NULL
			|| viewDef->renderView.viewID < 0
			|| ( viewDef->renderFlags & ~allowedRenderFlags ) != 0
			|| viewDef->numOutlineDrawSurfs != 0
			|| viewDef->renderView.globalMaterial != NULL
			|| r_showOverDraw.GetInteger() != 0 || r_singleTriangle.GetBool()
			|| r_skipAmbient.GetBool() || r_skipRender.GetBool()
			|| r_skipRenderContext.GetBool()
			|| r_portalsDistanceCull.GetBool()
			|| r_celShading.GetBool() || r_celShadingWorld.GetBool()
			|| RB_STD_ForceAmbientValue() > 0.0f ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_MUTATED_VIEW );
		return false;
	}
	const int supportedSpecialEffects = rbRVSpecialActiveMask
		& ( SPECIAL_EFFECT_BLUR | SPECIAL_EFFECT_AL );
	if ( rbRVSpecialCommandFrame == backEnd.frameCount
			&& rbRVSpecialCommandView == viewDef
			&& ( supportedSpecialEffects != 0 || rbRVSpecialBlurPrepared
				|| rbRVSpecialALPrepared ) ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_SPECIAL_EFFECTS );
		return false;
	}
	if ( !RB_SharedDomainTargetAllowed() ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_TARGET );
		return false;
	}
	if ( !glConfig.isInitialized || globalImages == NULL
			|| glConfig.maxTextureUnits < 1
			|| glConfig.maxTextureImageUnits < 1
			|| glConfig.maxTextureCoords < 1 ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_CAPACITY );
		return false;
	}
	if ( view.viewportX1 != viewDef->viewport.x1
			|| view.viewportY1 != viewDef->viewport.y1
			|| view.viewportX2 != viewDef->viewport.x2
			|| view.viewportY2 != viewDef->viewport.y2
			|| view.scissorX1 != viewDef->scissor.x1
			|| view.scissorY1 != viewDef->scissor.y1
			|| view.scissorX2 != viewDef->scissor.x2
			|| view.scissorY2 != viewDef->scissor.y2
			|| std::memcmp( view.projectionMatrix, viewDef->projectionMatrix,
				sizeof( view.projectionMatrix ) ) != 0
			|| !RB_SharedGuiGLMatrixValid( view.projectionMatrix, 16 ) ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_MUTATED_VIEW );
		return false;
	}

	int previousSourceSurface = -1;
	int evaluatedPasses = 0;
	int drawablePasses = 0;
	int activePasses = 0;
	int inactivePasses = 0;
	int activeNoopPasses = 0;
	int noopPasses = 0;
	int sourceNoopSurfaces = 0;
	int phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ] = { 0, 0 };
	int phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_COUNT ] = { 0, 0 };
	for ( int drawIndex = 0; drawIndex < view.drawCount; ++drawIndex ) {
		const classicWorldAmbientDomainDraw_t *draw =
			R_ClassicWorldAmbientDomain_ViewDraw( view, drawIndex );
		if ( draw == NULL || draw->sourceSurfaceIndex < 0
				|| draw->sourceSurfaceIndex >= viewDef->numDrawSurfs
				|| draw->sourceSurfaceIndex <= previousSourceSurface
				|| prepared.seenSourceSurfaces[ draw->sourceSurfaceIndex ]
				|| viewDef->drawSurfs[ draw->sourceSurfaceIndex ]
					!= draw->legacyDrawSurf ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_DRAW_RANGE, drawIndex );
			return false;
		}
		prepared.seenSourceSurfaces[ draw->sourceSurfaceIndex ] = true;
		previousSourceSurface = draw->sourceSurfaceIndex;
		if ( draw->sourceSurface
				!= CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_DRAWABLE ) {
			if ( !RB_SharedWorldAmbientGLSourceNoopValid( *draw ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_DRAW_RANGE, drawIndex );
				return false;
			}
			sourceNoopSurfaces++;
			continue;
		}
		if ( !draw->packetBacked || draw->legacyDrawSurf == NULL
				|| draw->phase < CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG
				|| draw->phase >= CLASSIC_WORLD_AMBIENT_PHASE_COUNT ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_PHASE, drawIndex );
			return false;
		}

		const drawSurf_t *surf = draw->legacyDrawSurf;
		// A native PBR surface draws its environment and typed emission in the
		// per-surface walk, which the shared phase would bypass.
		if ( surf->material != NULL && surf->material->HasPBR() && RB_GLPBR_SurfaceOwned( surf ) ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_NATIVE_PBR, drawIndex );
			return false;
		}
		const srfTriangles_t *tri = surf->geo;
		if ( tri == NULL || draw->firstIndex != 0 || draw->vertexOffset != 0
				|| draw->tableGeneration != view.tableGeneration
				|| draw->hasAmbientCache != ( tri->ambientCache != NULL )
				|| draw->hasIndexCache != ( tri->indexCache != NULL )
				|| draw->vertexCount <= 0 || draw->indexCount <= 0
				|| draw->indexCount % 3 != 0
				|| tri->numVerts != draw->vertexCount
				|| tri->numIndexes != draw->indexCount
				|| draw->vertexCount > idMath::INT_MAX
					/ static_cast<int>( sizeof( idDrawVert ) )
				|| draw->indexCount > idMath::INT_MAX
					/ static_cast<int>( sizeof( glIndex_t ) )
				|| surf->decalColorCache != NULL
				|| !RB_SharedGuiGLMatrixValid( draw->modelViewMatrix, 16 ) ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_GEOMETRY, drawIndex );
			return false;
		}
		const long long scissorWidth = static_cast<long long>( draw->scissorX2 )
			- draw->scissorX1 + 1;
		const long long scissorHeight = static_cast<long long>( draw->scissorY2 )
			- draw->scissorY1 + 1;
		if ( scissorWidth <= 0 || scissorHeight <= 0
				|| scissorWidth > idMath::INT_MAX
				|| scissorHeight > idMath::INT_MAX ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_GEOMETRY, drawIndex );
			return false;
		}
		if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true )
				|| !RB_SharedGuiGLCacheValid( tri->ambientCache, false,
					draw->vertexCount * static_cast<int>( sizeof( idDrawVert ) ) ) ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_VERTEX_CACHE, drawIndex );
			return false;
		}
		R_TouchVertexCache( tri->ambientCache );
		if ( tri->indexCache != NULL ) {
			if ( !RB_SharedGuiGLCacheValid( tri->indexCache, true,
					draw->indexCount * static_cast<int>( sizeof( glIndex_t ) ) ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_INDEX_CACHE, drawIndex );
				return false;
			}
			R_TouchVertexCache( tri->indexCache );
		}
		if ( ( !r_useIndexBuffers.GetBool() || tri->indexCache == NULL )
				&& tri->indexes == NULL ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_INDEX_CACHE, drawIndex );
			return false;
		}
		if ( draw->evaluatedPassCount < 0
				|| draw->evaluatedPassCount
					> static_cast<int>( RENDERER_CONTRACT_MAX_MATERIAL_PASSES )
				|| prepared.passCount
					> CLASSIC_WORLD_AMBIENT_DOMAIN_MAX_EVALUATED_PASSES
						- draw->evaluatedPassCount ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_PASS_RANGE, drawIndex );
			return false;
		}

		rbSharedWorldAmbientGLPreparedDraw_t &preparedDraw =
			prepared.draws[ prepared.drawCount++ ];
		std::memset( &preparedDraw, 0, sizeof( preparedDraw ) );
		preparedDraw.draw = draw;
		preparedDraw.surf = surf;
		preparedDraw.tri = tri;
		preparedDraw.firstPass = prepared.passCount;
		preparedDraw.passCount = draw->evaluatedPassCount;

		int drawDrawablePasses = 0;
		int drawActivePasses = 0;
		int drawInactivePasses = 0;
		int drawActiveNoopPasses = 0;
		for ( int passIndex = 0; passIndex < draw->evaluatedPassCount;
				++passIndex ) {
			const rendererEvaluatedMaterialPass_t *pass =
				R_ClassicWorldAmbientDomain_DrawPass( *draw, passIndex );
			const materialResourceTextureBinding_t *binding =
				R_ClassicWorldAmbientDomain_DrawPassTexture( *draw, passIndex );
			if ( pass == NULL || pass->order != static_cast<std::uint32_t>( passIndex )
					|| pass->sourceStageIndex < 0
					|| pass->vertexColor < RENDERER_VERTEX_COLOR_IGNORE
					|| pass->vertexColor > RENDERER_VERTEX_COLOR_INVERSE_MODULATE
					|| !RB_SharedGuiGLPassDispositionValid( *pass )
					|| !RB_SharedGuiGLFloatValid( pass->condition )
					|| !RB_SharedGuiGLMatrixValid( pass->color, 4 )
					|| !RB_SharedGuiGLMatrixValid( pass->textureMatrix, 6 )
					|| !RB_SharedGuiGLFloatValid( pass->alphaTest )
					|| !RB_SharedGuiGLFloatValid( pass->polygonOffsetFactor )
					|| !RB_SharedGuiGLFloatValid( pass->polygonOffsetUnits )
					|| static_cast<double>( pass->textureMatrix[2] )
						< -static_cast<double>( idMath::INT_MAX ) - 1.0
					|| static_cast<double>( pass->textureMatrix[2] )
						> static_cast<double>( idMath::INT_MAX )
					|| static_cast<double>( pass->textureMatrix[5] )
						< -static_cast<double>( idMath::INT_MAX ) - 1.0
					|| static_cast<double>( pass->textureMatrix[5] )
						> static_cast<double>( idMath::INT_MAX ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_PASS_STATE,
					drawIndex, passIndex );
				return false;
			}
			rbSharedWorldAmbientGLPreparedPass_t &preparedPass =
				prepared.passes[ prepared.passCount++ ];
			std::memset( &preparedPass, 0, sizeof( preparedPass ) );
			preparedPass.pass = pass;
			if ( !RB_SharedWorldAmbientGLBuildState( *pass, preparedPass ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_PASS_STATE,
					drawIndex, passIndex );
				return false;
			}
			if ( !RB_SharedGuiGLTextureBindingValid(
					*pass, binding, preparedPass.image ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_TEXTURE,
					drawIndex, passIndex );
				return false;
			}
			preparedPass.filter = binding->filter;
			preparedPass.repeat = binding->repeat;
			if ( pass->disposition == RENDERER_MATERIAL_PASS_DRAW ) {
				drawDrawablePasses++;
				drawablePasses++;
				phaseDrawablePasses[ draw->phase ]++;
			}
			if ( pass->active ) {
				drawActivePasses++;
				activePasses++;
				if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
					drawActiveNoopPasses++;
					activeNoopPasses++;
				}
			} else {
				drawInactivePasses++;
				inactivePasses++;
			}
			if ( pass->disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				noopPasses++;
				phaseNoopPasses[ draw->phase ]++;
			}
			if ( pass->disposition == RENDERER_MATERIAL_PASS_DRAW
					&& pass->vertexColor != RENDERER_VERTEX_COLOR_IGNORE
					&& ( glConfig.maxTextureUnits < 2
						|| glConfig.maxTextureImageUnits < 2
						|| glConfig.maxTextureCoords < 2
						|| globalImages->whiteImage == NULL
						|| !globalImages->whiteImage->IsLoaded()
						|| globalImages->whiteImage->IsDefaulted()
						|| globalImages->whiteImage->GetOpts().textureType != TT_2D
						|| globalImages->whiteImage->GetDeviceHandle() == 0 ) ) {
				failureDetail = RB_SharedWorldAmbientGLFailureDetail(
					RB_SHARED_WORLD_AMBIENT_GL_REJECT_TEXTURE_CAPACITY,
					drawIndex, passIndex );
				return false;
			}
			evaluatedPasses++;
		}
		if ( drawActivePasses != draw->activePassCount
				|| drawDrawablePasses != draw->drawablePassCount
				|| drawInactivePasses != draw->inactivePassCount
				|| drawActiveNoopPasses != draw->activeNoopPassCount
				|| drawInactivePasses + drawActiveNoopPasses
					!= draw->noopPassCount ) {
			failureDetail = RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_COVERAGE, drawIndex );
			return false;
		}
	}

	if ( prepared.drawCount != view.drawableSurfaceCount
			|| sourceNoopSurfaces != view.noopSurfaceCount
			|| evaluatedPasses != view.evaluatedPassCount
			|| activePasses != view.activePassCount
			|| drawablePasses != view.drawablePassCount
			|| inactivePasses != view.inactivePassCount
			|| activeNoopPasses != view.activeNoopPassCount
			|| noopPasses != view.noopPassCount
			|| phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
				!= view.phaseDrawablePassCount[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
			|| phaseDrawablePasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
				!= view.phaseDrawablePassCount[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
			|| phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
				!= view.phaseNoopPassCount[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ]
			|| phaseNoopPasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ]
				!= view.phaseNoopPassCount[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ] ) {
		failureDetail = RB_SharedWorldAmbientGLFailureDetail(
			RB_SHARED_WORLD_AMBIENT_GL_REJECT_COVERAGE );
		return false;
	}
	prepared.drawablePasses = drawablePasses;
	prepared.noopPasses = noopPasses;
	prepared.ready = true;
	return true;
}

static bool RB_PrepareSharedWorldAmbientView( const viewDef_t *viewDef ) {
	std::memset( &rbSharedWorldAmbientGLPreparedView, 0,
		offsetof( rbSharedWorldAmbientGLPreparedView_t, draws ) );
	const classicWorldAmbientDomainView_t *view =
		R_ClassicWorldAmbientDomain_FindView( viewDef );
	if ( view == NULL ) {
		return RB_SharedWorldAmbientGLFail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			RB_SharedWorldAmbientGLFailureDetail(
				RB_SHARED_WORLD_AMBIENT_GL_REJECT_VIEW ) );
	}
	if ( view->backendOutcome[ CLASSIC_WORLD_AMBIENT_BACKEND_GL ]
			== CLASSIC_WORLD_AMBIENT_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		return RB_SharedWorldAmbientGLFail( viewDef,
			view->failure != CLASSIC_WORLD_AMBIENT_FAILURE_NONE
				? view->failure : CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	int failureDetail = 0;
	if ( !RB_SharedWorldAmbientGLPreflight( viewDef, *view, failureDetail ) ) {
		return RB_SharedWorldAmbientGLFail( viewDef,
			CLASSIC_WORLD_AMBIENT_FAILURE_BACKEND_REJECTED, failureDetail );
	}
	return true;
}

static void RB_SharedWorldAmbientGLRestoreState( void ) {
	glDisable( GL_ALPHA_TEST );
	glDisable( GL_POLYGON_OFFSET_FILL );
	glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	glDisableClientState( GL_COLOR_ARRAY );
	glEnableClientState( GL_VERTEX_ARRAY );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glMatrixMode( GL_TEXTURE );
	glLoadIdentity();
	glMatrixMode( GL_MODELVIEW );
	GL_TexEnv( GL_MODULATE );
	globalImages->BindNull();
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBlendEquation( GL_FUNC_ADD );
	glEnable( GL_BLEND );
	glEnable( GL_SCISSOR_TEST );
	glEnable( GL_DEPTH_TEST );
	GL_Cull( CT_FRONT_SIDED );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
}

static void RB_DrawSharedWorldAmbientPhase(
		classicWorldAmbientPhase_t phase ) {
	rbSharedWorldAmbientGLPreparedView_t &prepared =
		rbSharedWorldAmbientGLPreparedView;
	if ( !prepared.ready || prepared.view == NULL || prepared.viewDef == NULL
			|| phase < CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG
			|| phase >= CLASSIC_WORLD_AMBIENT_PHASE_COUNT
			|| prepared.completedPhase[ phase ] ) {
		return;
	}
	// Commit begins with the first phase. All fallible work completed during the
	// complete-view preflight, so neither phase can return to classic rendering.
	prepared.committed = true;
	prepared.completedPhase[ phase ] = true;
	RB_LogComment( "---------- RB_DrawSharedWorldAmbientPhase ----------\n" );
	if ( glConfig.GLSLProgramAvailable ) {
		glUseProgramObjectARB( 0 );
	}
	if ( glConfig.ARBVertexProgramAvailable ) {
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}
	if ( glConfig.ARBFragmentProgramAvailable ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
	}
	glEnable( GL_DEPTH_TEST );
	glEnable( GL_BLEND );
	glBlendEquation( GL_FUNC_ADD );
	glEnableClientState( GL_VERTEX_ARRAY );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisable( GL_ALPHA_TEST );
	glDisable( GL_POLYGON_OFFSET_FILL );

	for ( int drawIndex = 0; drawIndex < prepared.drawCount; ++drawIndex ) {
		const rbSharedWorldAmbientGLPreparedDraw_t &preparedDraw =
			prepared.draws[ drawIndex ];
		const classicWorldAmbientDomainDraw_t &draw = *preparedDraw.draw;
		if ( draw.phase != phase ) {
			continue;
		}
		const drawSurf_t *surf = preparedDraw.surf;
		const srfTriangles_t *tri = preparedDraw.tri;
		glLoadMatrixf( draw.modelViewMatrix );
		if ( r_useScissor.GetBool() ) {
			backEnd.currentScissor.x1 = draw.scissorX1;
			backEnd.currentScissor.y1 = draw.scissorY1;
			backEnd.currentScissor.x2 = draw.scissorX2;
			backEnd.currentScissor.y2 = draw.scissorY2;
			glScissor( prepared.viewDef->viewport.x1 + draw.scissorX1,
				prepared.viewDef->viewport.y1 + draw.scissorY1,
				draw.scissorX2 + 1 - draw.scissorX1,
				draw.scissorY2 + 1 - draw.scissorY1 );
		}
		idDrawVert *ambientVertices = static_cast<idDrawVert *>(
			vertexCache.Position( tri->ambientCache ) );
		glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ),
			RB_DrawVertAttributePointer( ambientVertices,
				offsetof( idDrawVert, xyz ) ) );
		glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ),
			RB_DrawVertAttributePointer( ambientVertices,
				offsetof( idDrawVert, st ) ) );
		for ( int passIndex = 0; passIndex < preparedDraw.passCount;
				++passIndex ) {
			const rbSharedWorldAmbientGLPreparedPass_t &preparedPass =
				prepared.passes[ preparedDraw.firstPass + passIndex ];
			const rendererEvaluatedMaterialPass_t &pass = *preparedPass.pass;
			if ( pass.disposition != RENDERER_MATERIAL_PASS_DRAW ) {
				prepared.submittedNoops++;
				continue;
			}
			GL_Cull( preparedPass.cullType );
			RB_SharedGuiGLPrepareVertexColor( surf, ambientVertices, pass );
			GL_SelectTexture( 0 );
			preparedPass.image->SetSamplerState(
				preparedPass.filter, preparedPass.repeat );
			preparedPass.image->Bind();
			GL_State( preparedPass.stateBits );
			glBlendEquation( GL_FUNC_ADD );
			if ( pass.alphaTestEnabled ) {
				glEnable( GL_ALPHA_TEST );
				glAlphaFunc( preparedPass.alphaFunction, pass.alphaTest );
			}
			if ( pass.polygonOffsetEnabled ) {
				glPolygonOffset(
					pass.polygonOffsetFactor, pass.polygonOffsetUnits );
				glEnable( GL_POLYGON_OFFSET_FILL );
			}
			RB_SharedGuiGLLoadTextureMatrix( pass );
			RB_DrawElementsWithCounters( tri );
			prepared.submittedPasses[ phase ]++;
			RB_SharedGuiGLFinishPass( pass );
		}
	}
	RB_SharedWorldAmbientGLRestoreState();
	if ( phase == CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ) {
		const bool coverageRecorded = R_ClassicWorldAmbientDomain_RecordOwned(
			prepared.viewDef, CLASSIC_WORLD_AMBIENT_BACKEND_GL,
			prepared.submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG ],
			prepared.submittedPasses[ CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG ],
			prepared.submittedNoops );
		if ( !coverageRecorded ) {
			common->Warning( "OpenGL: shared world ambient coverage rejected after committed view" );
		}
	}
}

/*
==================
RB_STD_T_RenderShaderPasses

This is also called for the generated 2D rendering
==================
*/
void RB_STD_T_RenderShaderPasses( const drawSurf_t *surf ) {
	int			stage;
	const idMaterial	*shader;
	const shaderStage_t *pStage;
	const float	*regs;
	float		color[4];
	const srfTriangles_t	*tri;

	tri = surf->geo;
	shader = surf->material;

	// A native PBR surface owes the view its environment term even when its
	// material has no ambient stage of its own.
	const bool nativePBR = shader->HasPBR() && RB_GLPBR_SurfaceOwned( surf );
	if ( !shader->HasAmbient() && !nativePBR ) {
		return;
	}

	if ( shader->IsPortalSky() ) {
		return;
	}

	// change the matrix if needed
	if ( surf->space != backEnd.currentSpace ) {
		glLoadMatrixf( surf->space->modelViewMatrix );
		backEnd.currentSpace = surf->space;
		RB_SetSurfaceWinding( backEnd.currentSpace );
		RB_SetProgramEnvironmentSpace();
	}

	// change the scissor if needed
	if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals( surf->scissorRect ) ) {
		backEnd.currentScissor = surf->scissorRect;
		glScissor( backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1, 
			backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
			backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
			backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 );
	}

	// some deforms may disable themselves by setting numIndexes = 0
	if ( !tri->numIndexes ) {
		return;
	}

	if ( !RB_EnsurePackedClassicDrawCaches( surf, shader->ReceivesLighting(), true ) ) {
		return;
	}

	if ( !tri->ambientCache ) {
		common->Printf( "RB_T_RenderShaderPasses: !tri->ambientCache\n" );
		return;
	}

	// get the expressions for conditionals / color / texcoords
	regs = surf->shaderRegisters;

	// set face culling appropriately
	GL_Cull( shader->GetCullType() );

	// set polygon offset if necessary
	if ( shader->TestMaterialFlag(MF_POLYGONOFFSET) ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset() );
	}

	const bool useAlphaToCoverage = RB_UseAlphaToCoverage( shader );
	if ( useAlphaToCoverage ) {
		glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}
	
	if ( surf->space->weaponDepthHack ) {
		RB_EnterWeaponDepthHack();
	}

	if ( surf->space->modelDepthHack != 0.0f ) {
		RB_EnterModelDepthHack( surf->space->modelDepthHack );
	}

	idDrawVert *ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
	bool resetTexCoords = false;
	if ( nativePBR ) {
		RB_GLPBR_DrawEnvironment( surf );
	}

	const int stageCount = shader->GetNumStages();
	for ( stage = 0; stage < stageCount ; stage++ ) {
		pStage = shader->GetStage(stage);

		// check the enable condition
		if ( regs[ pStage->conditionRegister ] == 0 ) {
			continue;
		}

		// skip the stages involved in lighting
		if ( pStage->lighting != SL_AMBIENT ) {
			continue;
		}

		// a native PBR surface's glow stage is its typed emission
		if ( nativePBR && RB_GLPBR_DrawEmissionStage( surf, stage ) ) {
			continue;
		}

		// a native translucent surface composites its lighting through the
		// authored source-alpha stage
		if ( nativePBR && RB_GLPBR_DrawTransparentStage( surf, stage ) ) {
			continue;
		}

		// skip if the stage is ( GL_ZERO, GL_ONE ), which is used for some alpha masks
		if ( ( pStage->drawStateBits & (GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS) ) == ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE ) ) {
			continue;
		}

		// A packed MD5R stage points the vertex array at its own client memory
		// and leaves buffer 0 bound, which turns every later ac offset into a CPU
		// address. Rebind the ambient cache before this stage derives pointers.
		if ( R_TriHasPrimBatchMesh( tri ) ) {
			ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
			glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
			resetTexCoords = true;
		}

		if ( resetTexCoords ) {
			glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
			resetTexCoords = false;
		}

		if ( pStage->texture.texgen == TG_POT_CORRECTION && surf->dynamicTexCoords != NULL ) {
			glTexCoordPointer( 2, GL_FLOAT, 0, vertexCache.Position( surf->dynamicTexCoords ) );
			resetTexCoords = true;
		}

		// Fallback for materials that reference captured scene buffers but were not sorted as
		// post-process. Offscreen render-texture passes manage their own captures and must not
		// overwrite them here after clearing the destination render target.
		if ( !backEnd.currentRenderCopied && RB_AutomaticCurrentRenderCaptureAllowed() && RB_StageUsesCurrentRender( pStage ) ) {
			RB_CaptureCurrentRenderImage(
				backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
				backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
		}
		if ( !backEnd.currentDepthCopied && RB_AutomaticCurrentRenderCaptureAllowed() && RB_StageUsesCurrentDepth( pStage ) ) {
			RB_CaptureCurrentDepthImage(
				backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
				backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
		}

		// see if we are a new-style stage
		newShaderStage_t *newStage = pStage->newStage;
		if ( newStage ) {
			if ( newStage->customLighting ) {
				continue;
			}
			// This debug cvar suppresses world/material ambient programs only;
			// fullscreen post-process GLSL stages still need to run.
			if ( r_skipNewAmbient.GetBool() && shader->GetSort() < SS_POST_PROCESS ) {
				continue;
			}

			//--------------------------
			//
			// new style stages
			//
			//--------------------------

			if ( newStage->glslProgram ) {
				if ( !R_ValidateGLSLProgram( newStage ) ) {
					continue;
				}
				const bool useExplicitSMAAFullscreenQuad = RB_IsSMAAPostAAGLSLProgram( newStage );

				// GLSL stages in Quake 4 decal materials often rely on gl_Color
				// from per-vertex stage colors (for DecalLife/depth fade).
				float stageColor[4];
				stageColor[0] = regs[ pStage->color.registers[0] ];
				stageColor[1] = regs[ pStage->color.registers[1] ];
				stageColor[2] = regs[ pStage->color.registers[2] ];
				stageColor[3] = regs[ pStage->color.registers[3] ];
				bool useColorArray = false;
				if ( pStage->vertexColor == SVC_IGNORE || useExplicitSMAAFullscreenQuad ) {
					glColor4fv( stageColor );
				} else {
					RB_SetStageVertexColorPointer( surf, stage, ac );
					glEnableClientState( GL_COLOR_ARRAY );
					useColorArray = true;
				}

				GL_State( pStage->drawStateBits );
				glUseProgramObjectARB( (GLhandleARB)newStage->glslProgramObject );

				for ( int i = 0; i < newStage->numShaderParms; i++ ) {
					const int location = newStage->shaderParmLocations[i];
					if ( location < 0 ) {
						continue;
					}

					if ( RB_BindGLSLShaderParm( newStage->shaderParmBindings[i], location, pStage, NULL ) ) {
						RB_GLSLStageForgetUniform( newStage, location );
						continue;
					}

					const int numRegisters = newStage->shaderParmNumRegisters[i];
					if ( numRegisters <= 0 ) {
						continue;
					}

					float parm[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
					for ( int j = 0; j < numRegisters && j < 4; j++ ) {
						parm[j] = regs[ newStage->shaderParmRegisters[i][j] ];
					}
					RB_GLSLStageUniform( newStage, location, numRegisters, parm );
				}

				for ( int order = 0; order < newStage->numShaderTextures; order++ ) {
					const int i = RB_GLSLShaderTextureBindOrder( newStage->numShaderTextures, order );
					idImage *image = RB_ResolveGLSLShaderTextureImage( newStage, i, NULL );
					if ( image == NULL ) {
						continue;
					}
					RB_BindGLSLShaderTexture( newStage, i, image, true );
				}
				if ( useExplicitSMAAFullscreenQuad ) {
					RB_PoisonPostAAGLSLStateForValidation();
					RB_DrawSMAAExplicitFullscreenQuad();
				} else {
					// GL_SelectTexture also selects the client texcoord array; draw legacy
					// fullscreen/material geometry with gl_TexCoord[0] as the active lane.
					GL_SelectTexture( 0 );

					if ( !RB_PrepareStageTexturing( pStage, surf, ac ) ) {
						RB_FinishStageTexturing( pStage, surf, ac );
						for ( int i = 1; i < newStage->numShaderTextures; i++ ) {
							if ( RB_ResolveGLSLShaderTextureImage( newStage, i, NULL ) != NULL ) {
								RB_UnbindGLSLShaderTexture( i, true );
							}
						}
						GL_SelectTexture( 0 );
						glUseProgramObjectARB( 0 );
						if ( useColorArray ) {
							glDisableClientState( GL_COLOR_ARRAY );
						}
						continue;
					}
					// The linker assigns tangent/bitangent/normal to generic lanes
					// 9/10/11. Ambient GLSL needs the same surface data as custom
					// lighting; disabled arrays otherwise expose stale constants.
					glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_NORMAL_OFFSET ) );
					glEnableClientState( GL_NORMAL_ARRAY );
					glVertexAttribPointerARB( 9, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT0_OFFSET ) );
					glVertexAttribPointerARB( 10, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT1_OFFSET ) );
					glVertexAttribPointerARB( 11, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_NORMAL_OFFSET ) );
					glEnableVertexAttribArrayARB( 9 );
					glEnableVertexAttribArrayARB( 10 );
					glEnableVertexAttribArrayARB( 11 );
					if ( pStage->hasAlphaTest ) {
						glEnable( GL_ALPHA_TEST );
						glAlphaFunc( pStage->alphaTestMode, regs[ pStage->alphaTestRegister ] );
					}
					RB_DrawElementsWithCounters( tri );
					if ( pStage->hasAlphaTest ) {
						glDisable( GL_ALPHA_TEST );
					}
					glDisableVertexAttribArrayARB( 9 );
					glDisableVertexAttribArrayARB( 10 );
					glDisableVertexAttribArrayARB( 11 );
					glDisableClientState( GL_NORMAL_ARRAY );
					RB_FinishStageTexturing( pStage, surf, ac );
				}

				for ( int i = 1; i < newStage->numShaderTextures; i++ ) {
					if ( RB_ResolveGLSLShaderTextureImage( newStage, i, NULL ) != NULL ) {
						RB_UnbindGLSLShaderTexture( i, true );
					}
				}

				GL_SelectTexture( 0 );
				glUseProgramObjectARB( 0 );
				if ( useColorArray ) {
					glDisableClientState( GL_COLOR_ARRAY );
				}
				continue;
			}

			// completely skip ARB program stages if we don't have the capability
			if ( tr.backEndRenderer != BE_ARB2 ) {
				continue;
			}

			bool usingPackedMaterialStage = false;
			if ( R_TriHasPrimBatchMesh( tri ) && newStage->md5rVertexProgram != 0 ) {
				usingPackedMaterialStage = RB_ARB2_PreparePackedMD5RProgramStageDraw( surf );
			}

			if ( !usingPackedMaterialStage ) {
				RB_SetStageVertexColorPointer( surf, stage, ac );
				glVertexAttribPointerARB( 9, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT0_OFFSET ) );
				glVertexAttribPointerARB( 10, 3, GL_FLOAT, false, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT1_OFFSET ) );
				glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );

				glEnableClientState( GL_COLOR_ARRAY );
				glEnableVertexAttribArrayARB( 9 );
				glEnableVertexAttribArrayARB( 10 );
				glEnableClientState( GL_NORMAL_ARRAY );
			}

			GL_State( pStage->drawStateBits );

			int stageVertexProgram = newStage->vertexProgram;
			if ( usingPackedMaterialStage ) {
				stageVertexProgram = newStage->md5rVertexProgram;
			}

			bool vertexProgramEnabled = false;
			bool fragmentProgramEnabled = false;
			if ( stageVertexProgram != 0 ) {
				if ( !R_BindARBProgram( GL_VERTEX_PROGRAM_ARB, stageVertexProgram, "material stage vertex program", false ) ) {
					if ( usingPackedMaterialStage ) {
						RB_ARB2_ClearPreparedPackedMD5RDraw();
					} else {
						glDisableClientState( GL_COLOR_ARRAY );
						glDisableVertexAttribArrayARB( 9 );
						glDisableVertexAttribArrayARB( 10 );
						glDisableClientState( GL_NORMAL_ARRAY );
					}
					continue;
				}
				glEnable( GL_VERTEX_PROGRAM_ARB );
				if ( usingPackedMaterialStage ) {
					RB_ARB2_LoadMD5RLocalViewOrigin( surf );
					RB_ARB2_LoadMD5RMVPMatrix( surf );
					RB_ARB2_LoadMD5RProjectionMatrix();
					RB_ARB2_LoadMD5RModelViewMatrix( surf );
				}
				vertexProgramEnabled = true;
			}

			// megaTextures bind a lot of images and set a lot of parameters
			//if ( newStage->megaTexture ) {
			//	newStage->megaTexture->SetMappingForSurface( tri );
			//	idVec3	localViewer;
			//	R_GlobalPointToLocal( surf->space->modelMatrix, backEnd.viewDef->renderView.vieworg, localViewer );
			//	newStage->megaTexture->BindForViewOrigin( localViewer );
			//}

			if ( newStage->fragmentProgram != 0 ) {
				if ( !R_BindARBProgram( GL_FRAGMENT_PROGRAM_ARB, newStage->fragmentProgram, "material stage fragment program", false ) ) {
					if ( vertexProgramEnabled ) {
						glDisable( GL_VERTEX_PROGRAM_ARB );
						glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );
					}
					if ( usingPackedMaterialStage ) {
						RB_ARB2_ClearPreparedPackedMD5RDraw();
					} else {
						glDisableClientState( GL_COLOR_ARRAY );
						glDisableVertexAttribArrayARB( 9 );
						glDisableVertexAttribArrayARB( 10 );
						glDisableClientState( GL_NORMAL_ARRAY );
					}
					continue;
				}
				glEnable( GL_FRAGMENT_PROGRAM_ARB );
				fragmentProgramEnabled = true;
			}

			if ( !vertexProgramEnabled && !fragmentProgramEnabled ) {
				if ( usingPackedMaterialStage ) {
					RB_ARB2_ClearPreparedPackedMD5RDraw();
				} else {
					glDisableClientState( GL_COLOR_ARRAY );
					glDisableVertexAttribArrayARB( 9 );
					glDisableVertexAttribArrayARB( 10 );
					glDisableClientState( GL_NORMAL_ARRAY );
				}
				continue;
			}

			for ( int i = 0 ; i < newStage->numVertexParms ; i++ ) {
				float	parm[4];
				parm[0] = regs[ newStage->vertexParms[i][0] ];
				parm[1] = regs[ newStage->vertexParms[i][1] ];
				parm[2] = regs[ newStage->vertexParms[i][2] ];
				parm[3] = regs[ newStage->vertexParms[i][3] ];
				if ( vertexProgramEnabled ) {
					glProgramLocalParameter4fvARB( GL_VERTEX_PROGRAM_ARB, i, parm );
				}
				if ( fragmentProgramEnabled && newStage->numFragmentParms == 0 ) {
					glProgramLocalParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, i, parm );
				}
			}

			if ( fragmentProgramEnabled && newStage->numFragmentParms > 0 ) {
				for ( int i = 0 ; i < newStage->numFragmentParms ; i++ ) {
					float	parm[4];
					parm[0] = regs[ newStage->fragmentParms[i][0] ];
					parm[1] = regs[ newStage->fragmentParms[i][1] ];
					parm[2] = regs[ newStage->fragmentParms[i][2] ];
					parm[3] = regs[ newStage->fragmentParms[i][3] ];
					glProgramLocalParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, i, parm );
				}
			}

			const bool hazeDepthReject = fragmentProgramEnabled
				&& R_ARBProgramUsesSceneDepthReject( newStage->fragmentProgram );
			if ( hazeDepthReject ) {
				RB_PrepareHeatHazeSceneDepth();
			}

			if ( fragmentProgramEnabled ) {
				for ( int i = 0 ; i < newStage->numFragmentProgramImages ; i++ ) {
					if ( newStage->fragmentProgramImages[i] ) {
						GL_SelectTexture( i );
						newStage->fragmentProgramImages[i]->Bind();
					}
				}
			}
			if ( hazeDepthReject ) {
				RB_BindHeatHazeSceneDepth();
			}

			// draw it
			if ( pStage->hasAlphaTest ) {
				glEnable( GL_ALPHA_TEST );
				glAlphaFunc( pStage->alphaTestMode, regs[ pStage->alphaTestRegister ] );
			}
			RB_DrawElementsWithCounters( tri );
			if ( pStage->hasAlphaTest ) {
				glDisable( GL_ALPHA_TEST );
			}

			if ( hazeDepthReject ) {
				GL_SelectTexture( oq4arbhaze::TEXTURE_UNIT );
				globalImages->BindNull();
			}

			if ( fragmentProgramEnabled ) {
				for ( int i = 1 ; i < newStage->numFragmentProgramImages ; i++ ) {
					if ( newStage->fragmentProgramImages[i] ) {
						GL_SelectTexture( i );
						globalImages->BindNull();
					}
				}
			}
			//if ( newStage->megaTexture ) {
			//	newStage->megaTexture->Unbind();
			//}

			GL_SelectTexture( 0 );

			if ( vertexProgramEnabled ) {
				glDisable( GL_VERTEX_PROGRAM_ARB );
			}
			if ( fragmentProgramEnabled ) {
				glDisable( GL_FRAGMENT_PROGRAM_ARB );
			}
			// Fixme: Hack to get around an apparent bug in ATI drivers.  Should remove as soon as it gets fixed.
			glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );

			if ( usingPackedMaterialStage ) {
				RB_ARB2_ClearPreparedPackedMD5RDraw();
			} else {
				glDisableClientState( GL_COLOR_ARRAY );
				glDisableVertexAttribArrayARB( 9 );
				glDisableVertexAttribArrayARB( 10 );
				glDisableClientState( GL_NORMAL_ARRAY );
			}
			continue;
		}

		//--------------------------
		//
		// old style stages
		//
		//--------------------------

		// Dynamic reflection/refraction stages exist only to refresh offscreen render targets.
		// The captured images are sampled by later stages via _reflectionRender/_refractionRender.
		if ( pStage->texture.dynamic == DI_REFLECTION_RENDER
			|| pStage->texture.dynamic == DI_REFRACTION_RENDER ) {
			continue;
		}

		// set the color
		color[0] = regs[ pStage->color.registers[0] ];
		color[1] = regs[ pStage->color.registers[1] ];
		color[2] = regs[ pStage->color.registers[2] ];
		color[3] = regs[ pStage->color.registers[3] ];

		// skip the entire stage if an add would be black
		if ( ( pStage->drawStateBits & (GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS) ) == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE ) 
			&& color[0] <= 0 && color[1] <= 0 && color[2] <= 0 ) {
			continue;
		}

		// skip the entire stage if a blend would be completely transparent
		if ( ( pStage->drawStateBits & (GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS) ) == ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
			&& color[3] <= 0 ) {
			continue;
		}

		if ( RB_TryDrawSoftParticleStage( surf, pStage, regs, tri, ac, stage, color ) ) {
			continue;
		}

		const bool hasBakedDecalStageColor =
			( surf->decalColorCache != NULL && stage >= 0 && stage < surf->decalColorStageCount && surf->decalColorStride > 0 );

		// tracks whether the unit-1 constant-color combiner block below actually
		// ran, so the teardown only touches unit 1 when it was set up
		bool unit1Used = false;

		// select the vertex color source
		if ( pStage->vertexColor == SVC_IGNORE ) {
			glColor4fv( color );
		} else {
			RB_SetStageVertexColorPointer( surf, stage, ac );
			glEnableClientState( GL_COLOR_ARRAY );

			if ( pStage->vertexColor == SVC_INVERSE_MODULATE ) {
				GL_TexEnv( GL_COMBINE_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_TEXTURE );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_PRIMARY_COLOR_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_ONE_MINUS_SRC_COLOR );
				glTexEnvi( GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1 );
			}

			// for vertex color and modulated color, we need to enable a second
			// texture stage. Skip this when decal stages already baked stage
			// color into per-vertex data; applying both paths darkens decals.
			if ( !hasBakedDecalStageColor && ( color[0] != 1 || color[1] != 1 || color[2] != 1 || color[3] != 1 ) ) {
				unit1Used = true;
				GL_SelectTexture( 1 );

				globalImages->whiteImage->Bind();
				GL_TexEnv( GL_COMBINE_ARB );

				glTexEnvfv( GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, color );

				glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, GL_PREVIOUS_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, GL_CONSTANT_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, GL_SRC_COLOR );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, GL_SRC_COLOR );
				glTexEnvi( GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1 );

				glTexEnvi( GL_TEXTURE_ENV, GL_COMBINE_ALPHA_ARB, GL_MODULATE );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_ARB, GL_PREVIOUS_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_SOURCE1_ALPHA_ARB, GL_CONSTANT_ARB );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_ARB, GL_SRC_ALPHA );
				glTexEnvi( GL_TEXTURE_ENV, GL_OPERAND1_ALPHA_ARB, GL_SRC_ALPHA );
				glTexEnvi( GL_TEXTURE_ENV, GL_ALPHA_SCALE, 1 );

				GL_SelectTexture( 0 );
			}
		}

		// bind the texture
		RB_BindVariableStageImage( &pStage->texture, regs );

		// set the state
		// REN-02: when the modern GLSL depth prepass wrote sceneDepth using
		// pre-multiplied uModelViewProjection, fixed-function P*(MV*v) can
		// differ by 1 ULP in depth on grazing surfaces. Relax GL_EQUAL to
		// GL_LEQUAL with a -1 ULP depth bias so overlays/glows/reflections
		// never suffer invariance dropouts against the modern depth buffer.
		const bool relaxModernDepthEqual = ( pStage->drawStateBits & GLS_DEPTHFUNC_EQUAL ) != 0
			&& R_ModernGLExecutor_ClassicDepthOwnedForView( backEnd.viewDef )
			&& !shader->TestMaterialFlag( MF_POLYGONOFFSET )
			&& pStage->privatePolygonOffset == 0.0f;
		if ( relaxModernDepthEqual ) {
			GL_State( ( pStage->drawStateBits & ~GLS_DEPTHFUNC_EQUAL ) | GLS_DEPTHFUNC_LESS );
			glEnable( GL_POLYGON_OFFSET_FILL );
			glPolygonOffset( 0.0f, -1.0f );
		} else {
			GL_State( pStage->drawStateBits );
		}
		
		if ( !RB_PrepareStageTexturing( pStage, surf, ac ) ) {
			if ( relaxModernDepthEqual ) {
				glDisable( GL_POLYGON_OFFSET_FILL );
			}
			RB_FinishStageTexturing( pStage, surf, ac );
			if ( pStage->vertexColor != SVC_IGNORE ) {
				glDisableClientState( GL_COLOR_ARRAY );

				// only tear down unit 1 if the constant-color block set it up
				if ( unit1Used ) {
					GL_SelectTexture( 1 );
					GL_TexEnv( GL_MODULATE );
					globalImages->BindNull();
					GL_SelectTexture( 0 );
				}
				// unit 0's combiner was only changed by SVC_INVERSE_MODULATE
				if ( pStage->vertexColor == SVC_INVERSE_MODULATE ) {
					GL_SelectTexture( 0 );
					GL_TexEnv( GL_MODULATE );
				}
			}
			continue;
		}

		// draw it
		RB_DrawElementsWithCounters( tri );
		if ( relaxModernDepthEqual ) {
			glDisable( GL_POLYGON_OFFSET_FILL );
		}

		RB_FinishStageTexturing( pStage, surf, ac );

		if ( pStage->vertexColor != SVC_IGNORE ) {
			glDisableClientState( GL_COLOR_ARRAY );

			// only tear down unit 1 if the constant-color block set it up
			if ( unit1Used ) {
				GL_SelectTexture( 1 );
				GL_TexEnv( GL_MODULATE );
				globalImages->BindNull();
				GL_SelectTexture( 0 );
			}
			// unit 0's combiner was only changed by SVC_INVERSE_MODULATE
			if ( pStage->vertexColor == SVC_INVERSE_MODULATE ) {
				GL_SelectTexture( 0 );
				GL_TexEnv( GL_MODULATE );
			}
		}
	}

	// reset polygon offset
	if ( shader->TestMaterialFlag(MF_POLYGONOFFSET) ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
		RB_LeaveDepthHack();
	}

	if ( useAlphaToCoverage ) {
		glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}
}

/*
=====================
RB_STD_DrawShaderPasses

Draw non-light dependent passes
=====================
*/
static bool RB_STD_DrawLightGridInlineSurface( const drawSurf_t *surf );
static bool RB_LightGridUseDepthTextureCompare( void );
static bool rbLightGridInlineSubmittedThisView = false;

int RB_STD_DrawShaderPasses( drawSurf_t **drawSurfs, int numDrawSurfs, rbShaderPassSurfFilter_t filter = NULL ) {
	int				i;

	if ( drawSurfs == NULL || numDrawSurfs <= 0 ) {
		return 0;
	}

	// only obey skipAmbient if we are rendering a view
	if ( backEnd.viewDef->viewEntitys && r_skipAmbient.GetBool() ) {
		return numDrawSurfs;
	}

	RB_LogComment( "---------- RB_STD_DrawShaderPasses ----------\n" );

	// if we are about to draw the first surface that needs
	// the rendering in a texture, copy it over
	if ( drawSurfs[0]->material->GetSort() >= SS_POST_PROCESS ) {
		const int lightGridReportFrames = r_lightGridReport.GetInteger();
		if ( lightGridReportFrames > 0 && ( backEnd.frameCount % lightGridReportFrames ) == 0 ) {
			idStr materialNames;
			const int sampleCount = Min( numDrawSurfs, 8 );
			for ( int surfIndex = 0; surfIndex < sampleCount; surfIndex++ ) {
				if ( surfIndex > 0 ) {
					materialNames.Append( ", " );
				}
				const idMaterial *material = drawSurfs[surfIndex] != NULL ? drawSurfs[surfIndex]->material : NULL;
				materialNames.Append( material != NULL ? material->GetName() : "<null>" );
			}
			common->Printf(
				"PostProcess surface pass: frame %i count=%i currentRender=%i renderTexture=%i first=%s sample=[%s]\n",
				backEnd.frameCount,
				numDrawSurfs,
				backEnd.currentRenderCopied ? 1 : 0,
				backEnd.renderTexture != NULL ? 1 : 0,
				drawSurfs[0]->material->GetName(),
				materialNames.c_str() );
		}
		if ( r_skipPostProcess.GetBool() ) {
			return 0;
		}

		// Sorting as post-process does not mean sampling the view: the game's
		// own resolve, anti-aliasing and composite passes sort there and read
		// only the targets they were given. The copy is a full view, and into
		// a float image at that, so it is made for the materials that read it.
		bool needsCurrentDepth = false;
		bool needsCurrentRender = !r_postProcessCaptureOnDemand.GetBool();
		for ( int surfIndex = 0; surfIndex < numDrawSurfs && !( needsCurrentDepth && needsCurrentRender ); surfIndex++ ) {
			const idMaterial *material = drawSurfs[surfIndex]->material;
			if ( !needsCurrentDepth && RB_MaterialUsesCurrentDepth( material ) ) {
				needsCurrentDepth = true;
			}
			if ( !needsCurrentRender && RB_MaterialUsesCurrentRender( material ) ) {
				needsCurrentRender = true;
			}
		}

		// Copy the current view for any post-process material sampling _currentRender.
		// Do not gate this on viewEntitys: world-only views may still contain post-process surfaces.
		// Offscreen render-texture passes capture _currentRender explicitly and must keep that copy.
		if ( RB_AutomaticCurrentRenderCaptureAllowed() ) {
			if ( needsCurrentRender ) {
				RB_CaptureCurrentRenderImage(
					backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
					backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
			} else {
				// nothing in the pass reads the copy; let its surfaces draw
				backEnd.currentRenderCopied = true;
			}
			if ( needsCurrentDepth ) {
				RB_CaptureCurrentDepthImage(
					backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
					backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
			}
		} else {
			// Offscreen fullscreen passes are explicitly managed by the caller. Mark the copy as
			// satisfied so SS_POST_PROCESS surfaces are allowed to draw in this view.
			backEnd.currentRenderCopied = true;
		}
	}

	GL_SelectTexture( 1 );
	globalImages->BindNull();

	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	RB_SetProgramEnvironment();

	// The post-ambient light-grid pass owns the complete receiver set. Inline
	// submission can only see surfaces that happen to pass the material-stage
	// checks during ambient drawing; one small submitted surface would otherwise
	// suppress the full pass and make most of the world miss baked lighting.
	const bool drawInlineLightGrid = false;

	// we don't use RB_RenderDrawSurfListWithFunction()
	// because we want to defer the matrix load because many
	// surfaces won't draw any ambient passes
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	for (i = 0  ; i < numDrawSurfs ; i++ ) {
		if ( filter != NULL && !filter( drawSurfs[i] ) ) {
			continue;
		}
		if ( R_ModernClusteredLighting_DecalOwnsSurface(
				backEnd.viewDef, drawSurfs[i] )
				&& R_ModernGLExecutor_SubmitForwardPlusDecalSurface(
					backEnd.viewDef, drawSurfs[i] ) ) {
			continue;
		}
		if ( drawSurfs[i]->material->SuppressInSubview() ) {
			continue;
		}

		if ( backEnd.viewDef->isXraySubview && drawSurfs[i]->space->entityDef ) {
			//if ( drawSurfs[i]->space->entityDef->parms.xrayIndex != 2 ) {
			//	continue;
			//}
		}

		if ( drawSurfs[i]->material->TestMaterialFlag( MF_NEED_CURRENT_RENDER )
			&& drawSurfs[i]->material->GetSort() < SS_POST_PROCESS
			&& !backEnd.currentRenderCopied ) {
			if ( RB_AutomaticCurrentRenderCaptureAllowed() ) {
				RB_CaptureCurrentRenderImage(
					backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
					backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
			} else {
				backEnd.currentRenderCopied = true;
			}
		}

		// we need to draw the post process shaders after we have drawn the fog lights
		if ( drawSurfs[i]->material->GetSort() >= SS_POST_PROCESS
			&& !backEnd.currentRenderCopied ) {
			break;
		}

		RB_STD_T_RenderShaderPasses( drawSurfs[i] );
		if ( drawInlineLightGrid && RB_STD_DrawLightGridInlineSurface( drawSurfs[i] ) ) {
			rbLightGridInlineSubmittedThisView = true;
			backEnd.currentRenderCopied = false;
		}
	}

	GL_Cull( CT_FRONT_SIDED );
	glColor3f( 1, 1, 1 );

	return i;
}



/*
==============================================================================

	Shared cinematic / authored-post transaction adapters

	The decoder and authored program-stage implementations are intentionally
	shared with the established renderer. They are dynamic by definition: a
	video frame is keyed to the exact render-view clock and an authored post
	stage can require the current color/depth capture made immediately before
	the first visible write. The domain seals the complete range before these
	adapters run, while these adapters retain the mature stage executor.

==============================================================================
*/

static bool RB_SharedCinematicPostGLReady( const viewDef_t *viewDef,
		classicCinematicPostDomainScope_t scope,
		const classicCinematicPostDomainView_t *&domainView ) {
	domainView = scope == CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC
		? R_ClassicCinematicPostDomain_FindRootCinematicView( viewDef )
		: R_ClassicCinematicPostDomain_FindAuthoredPostView( viewDef );
	if ( domainView == NULL || !domainView->ready
			|| !R_ClassicCinematicPostDomain_ReadyForBackend( viewDef, scope,
				CLASSIC_CINEMATIC_POST_BACKEND_GL ) ) {
		R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef, scope,
			CLASSIC_CINEMATIC_POST_BACKEND_GL,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_NOT_READY, 0 );
		return false;
	}
	if ( viewDef == NULL || viewDef != domainView->viewDef
			|| domainView->sourceSurfaceCount <= 0 || viewDef->drawSurfs == NULL
			|| !RB_SharedDomainTargetAllowed()
			|| r_skipRender.GetBool() || r_skipRenderContext.GetBool()
			|| r_showOverDraw.GetInteger() != 0 || r_singleTriangle.GetBool() ) {
		R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef, scope,
			CLASSIC_CINEMATIC_POST_BACKEND_GL,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED, 1 );
		return false;
	}
	if ( scope == CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC ) {
		if ( viewDef->viewEntitys != NULL || domainView->firstSourceSurface != 0
				|| domainView->sourceSurfaceCount != viewDef->numDrawSurfs ) {
			R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef, scope,
				CLASSIC_CINEMATIC_POST_BACKEND_GL,
				CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED, 2 );
			return false;
		}
	} else if ( viewDef->viewEntitys == NULL || r_skipPostProcess.GetBool()
			|| domainView->firstSourceSurface < 0
			|| domainView->firstSourceSurface > viewDef->numDrawSurfs
			|| domainView->sourceSurfaceCount
				!= viewDef->numDrawSurfs - domainView->firstSourceSurface ) {
		R_ClassicCinematicPostDomain_RecordBackendFallback( viewDef, scope,
			CLASSIC_CINEMATIC_POST_BACKEND_GL,
			CLASSIC_CINEMATIC_POST_FAILURE_BACKEND_REJECTED, 3 );
		return false;
	}
	return true;
}

bool RB_DrawSharedCinematicRootView( const viewDef_t *viewDef ) {
	const classicCinematicPostDomainView_t *domainView = NULL;
	if ( !RB_SharedCinematicPostGLReady( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC, domainView ) ) {
		return false;
	}

	// The domain owns this command occurrence after preflight. The established
	// stage executor retains exact videoMap/soundMap decoder and clock behavior.
	backEnd.viewDef = const_cast<viewDef_t *>( viewDef );
	backEnd.currentRenderCopied = false;
	backEnd.currentDepthCopied = false;
	backEnd.pc.c_surfaces += domainView->sourceSurfaceCount;
	backEnd.depthFunc = GLS_DEPTHFUNC_EQUAL;
	RB_LogComment( "---------- RB_DrawSharedCinematicRootView ----------\n" );
	RB_BeginDrawingView();
	const int consumed = RB_STD_DrawShaderPasses(
		const_cast<drawSurf_t **>( viewDef->drawSurfs ),
		domainView->sourceSurfaceCount );
	RB_SharedGuiGLRestoreState( false );
	if ( consumed != domainView->sourceSurfaceCount
			|| !R_ClassicCinematicPostDomain_RecordOwned( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_ROOT_CINEMATIC,
				CLASSIC_CINEMATIC_POST_BACKEND_GL, consumed ) ) {
		common->Warning( "RB_DrawSharedCinematicRootView: coverage rejected after committed view" );
	}
	return true;
}

bool RB_DrawSharedAuthoredPostView( const viewDef_t *viewDef,
		drawSurf_t **drawSurfs, int firstSourceSurface, int sourceSurfaceCount ) {
	const classicCinematicPostDomainView_t *domainView = NULL;
	if ( !RB_SharedCinematicPostGLReady( viewDef,
			CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST, domainView )
			|| drawSurfs == NULL || firstSourceSurface != domainView->firstSourceSurface
			|| sourceSurfaceCount != domainView->sourceSurfaceCount ) {
		return false;
	}
	RB_LogComment( "---------- RB_DrawSharedAuthoredPostView ----------\n" );
	const int consumed = RB_STD_DrawShaderPasses(
		drawSurfs + firstSourceSurface, sourceSurfaceCount );
	if ( consumed != sourceSurfaceCount
			|| !R_ClassicCinematicPostDomain_RecordOwned( viewDef,
				CLASSIC_CINEMATIC_POST_SCOPE_AUTHORED_POST,
				CLASSIC_CINEMATIC_POST_BACKEND_GL, consumed ) ) {
		common->Warning( "RB_DrawSharedAuthoredPostView: coverage rejected after committed range" );
	}
	return true;
}

/*
==============================================================================

BACK END RENDERING OF STENCIL SHADOWS

==============================================================================
*/

/*
=====================
RB_T_Shadow

the shadow volumes face INSIDE
=====================
*/
// decided once per stencil shadow pass in RB_StencilShadowPass: requires the
// core GL 2.0 glStencilOpSeparate entry point (NOT the NVIDIA-only
// GL_EXT_stencil_two_side mechanism) and wrap stencil ops, without which the
// single-pass interleaving would not be order-equivalent to the legacy
// two-pass sequence on saturating INCR/DECR hardware
static bool rb_twoSidedStencilThisPass = false;

// decided once per stencil shadow pass in RB_StencilShadowPass: r_showShadows
// draws its colors through a fragment program, because the shadow vertex
// programs never write result.color
static bool rb_shadowDebugColorProgramThisPass = false;

// space PP_LIGHT_ORIGIN was last uploaded for; tracked separately from
// backEnd.currentSpace because packed MD5R shadow surfaces advance
// currentSpace without uploading env[4], and their skinned palette rows
// overwrite env[3..5] outright
static const viewEntity_t *rb_shadowLightOriginSpace = NULL;

static void RB_T_Shadow( const drawSurf_t *surf ) {
	const srfTriangles_t	*tri;

	// set the light position if we are using a vertex program to project the rear surfaces
	if ( tr.backEndRendererHasVertexPrograms && r_useShadowVertexProgram.GetBool() ) {
		if ( R_TriHasPrimBatchMesh( surf->geo ) ) {
			rb_shadowLightOriginSpace = NULL;
		} else if ( surf->space != rb_shadowLightOriginSpace ) {
			idVec4 localLight;

			R_GlobalPointToLocal( surf->space->modelMatrix, backEnd.vLight->globalLightOrigin, localLight.ToVec3() );
			localLight.w = 0.0f;
			glProgramEnvParameter4fvARB( GL_VERTEX_PROGRAM_ARB, PP_LIGHT_ORIGIN, localLight.ToFloatPtr() );
			rb_shadowLightOriginSpace = surf->space;
		}
	}

	tri = surf->geo;

	if ( !R_TriHasPrimBatchMesh( tri ) ) {
		if ( !tri->shadowCache ) {
			return;
		}

		glVertexPointer( 4, GL_FLOAT, sizeof( shadowCache_t ), vertexCache.Position(tri->shadowCache) );
	}

	// we always draw the sil planes, but we may not need to draw the front or rear caps
	int	numIndexes;
	bool external = false;

	if ( !r_useExternalShadows.GetInteger() ) {
		numIndexes = tri->numIndexes;
	} else if ( r_useExternalShadows.GetInteger() == 2 ) { // force to no caps for testing
		numIndexes = tri->numShadowIndexesNoCaps;
	} else if ( !(surf->dsFlags & DSF_VIEW_INSIDE_SHADOW) ) { 
		// if we aren't inside the shadow projection, no caps are ever needed needed
		numIndexes = tri->numShadowIndexesNoCaps;
		external = true;
	} else if ( !backEnd.vLight->viewInsideLight && !(surf->geo->shadowCapPlaneBits & SHADOW_CAP_INFINITE) ) {
		// if we are inside the shadow projection, but outside the light, and drawing
		// a non-infinite shadow, we can skip some caps
		if ( backEnd.vLight->viewSeesShadowPlaneBits & surf->geo->shadowCapPlaneBits ) {
			// we can see through a rear cap, so we need to draw it, but we can skip the
			// caps on the actual surface
			numIndexes = tri->numShadowIndexesNoFrontCaps;
		} else {
			// we don't need to draw any caps
			numIndexes = tri->numShadowIndexesNoCaps;
		}
		external = true;
	} else {
		// must draw everything
		numIndexes = tri->numIndexes;
	}

	// If this surface could not use external shadow optimizations, the caller will
	// have already forced the "no caps" index counts back to the full index count.
	// In that case treat it as an internal volume so we keep the robust stencil path.
	if ( numIndexes == tri->numIndexes ) {
		external = false;
	}

	// set depth bounds
	if( glConfig.depthBoundsTestAvailable && r_useDepthBoundsTest.GetBool() ) {
		const float minDepth = idMath::ClampFloat( 0.0f, 1.0f,
				surf->scissorRect.zmin );
		const float maxDepth = idMath::ClampFloat( minDepth, 1.0f,
				surf->scissorRect.zmax );
		glDepthBoundsEXT( minDepth, maxDepth );
	}

	// debug visualization
	if ( r_showShadows.GetInteger() ) {
		idVec3 color;
		if ( r_showShadows.GetInteger() == 3 ) {
			if ( external ) {
				color.Set( 0.1f, 1.0f, 0.1f );
			} else {
				// these are the surfaces that require the reverse
				color.Set( 1.0f, 0.1f, 0.1f );
			}
		} else {
			// draw different color for turboshadows
			if ( surf->geo->shadowCapPlaneBits & SHADOW_CAP_INFINITE ) {
				if ( numIndexes == tri->numIndexes ) {
					color.Set( 1.0f, 0.1f, 0.1f );
				} else {
					color.Set( 1.0f, 0.4f, 0.1f );
				}
			} else {
				if ( numIndexes == tri->numIndexes ) {
					color.Set( 0.1f, 1.0f, 0.1f );
				} else if ( numIndexes == tri->numShadowIndexesNoFrontCaps ) {
					color.Set( 0.1f, 1.0f, 0.6f );
				} else {
					color.Set( 0.6f, 1.0f, 0.1f );
				}
			}
		}
		color /= backEnd.overBright;

		glColor3fv( color.ToFloatPtr() );
		if ( rb_shadowDebugColorProgramThisPass ) {
			const idVec4 programColor( color.x, color.y, color.z, 1.0f );
			glProgramLocalParameter4fvARB( GL_FRAGMENT_PROGRAM_ARB, 0, programColor.ToFloatPtr() );
		}

		glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
		glDisable( GL_STENCIL_TEST );
		GL_Cull( CT_TWO_SIDED );
		RB_DrawShadowElementsWithCounters( surf, numIndexes );
		GL_Cull( CT_FRONT_SIDED );
		glEnable( GL_STENCIL_TEST );

		return;
	}

	if ( rb_twoSidedStencilThisPass ) {
		// collapse each cull-flipped draw pair into one no-cull draw with
		// per-face stencil ops; with wrap inc/dec the interleaved single-pass
		// deltas are order-equivalent to the two-pass sequence, so the
		// resulting stencil buffer is identical.
		// In non-mirror views CT_FRONT_SIDED culls GL_FRONT (idTech4 winding),
		// so the ops of the legacy CT_FRONT_SIDED draws belong to the GL_BACK
		// face; mirror views flip the faces exactly like GL_Cull does.
		const GLenum frontSidedFace = backEnd.viewDef->isMirror ? GL_FRONT : GL_BACK;	// rasterized by legacy CT_FRONT_SIDED draws
		const GLenum backSidedFace = backEnd.viewDef->isMirror ? GL_BACK : GL_FRONT;	// rasterized by legacy CT_BACK_SIDED draws

		GL_Cull( CT_TWO_SIDED );

		// patent-free work around
		if ( !external ) {
			// "preload" the stencil buffer with the number of volumes
			// that get clipped by the near or far clip plane
			glStencilOpSeparate( frontSidedFace, GL_KEEP, tr.stencilDecr, tr.stencilDecr );
			glStencilOpSeparate( backSidedFace, GL_KEEP, tr.stencilIncr, tr.stencilIncr );
			RB_DrawShadowElementsWithCounters( surf, numIndexes );
		}

		// traditional depth-pass stencil shadows
		glStencilOpSeparate( frontSidedFace, GL_KEEP, GL_KEEP, tr.stencilIncr );
		glStencilOpSeparate( backSidedFace, GL_KEEP, GL_KEEP, tr.stencilDecr );
		RB_DrawShadowElementsWithCounters( surf, numIndexes );
		return;
	}

	// patent-free work around
	if ( !external ) {
		// "preload" the stencil buffer with the number of volumes
		// that get clipped by the near or far clip plane
		glStencilOp( GL_KEEP, tr.stencilDecr, tr.stencilDecr );
		GL_Cull( CT_FRONT_SIDED );
		RB_DrawShadowElementsWithCounters( surf, numIndexes );
		glStencilOp( GL_KEEP, tr.stencilIncr, tr.stencilIncr );
		GL_Cull( CT_BACK_SIDED );
		RB_DrawShadowElementsWithCounters( surf, numIndexes );
	}

	// traditional depth-pass stencil shadows
	glStencilOp( GL_KEEP, GL_KEEP, tr.stencilIncr );
	GL_Cull( CT_FRONT_SIDED );
	RB_DrawShadowElementsWithCounters( surf, numIndexes );

	glStencilOp( GL_KEEP, GL_KEEP, tr.stencilDecr );
	GL_Cull( CT_BACK_SIDED );
	RB_DrawShadowElementsWithCounters( surf, numIndexes );
}

static int RB_STD_FindPostProcessStart( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	for ( int i = 0; i < numDrawSurfs; ++i ) {
		if ( drawSurfs[i]->material->GetSort() >= SS_POST_PROCESS ) {
			return i;
		}
	}
	return numDrawSurfs;
}

/*
=====================
RB_StencilShadowPass

Stencil test should already be enabled, and the stencil buffer should have
been set to 128 on any surfaces that might receive shadows
=====================
*/
void RB_StencilShadowPass( const drawSurf_t *drawSurfs ) {
	if ( !r_shadows.GetBool() ) {
		return;
	}

	if ( !drawSurfs ) {
		return;
	}

	RB_LogComment( "---------- RB_StencilShadowPass ----------\n" );

	globalImages->BindNull();
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );

	// for visualizing the shadows
	if ( r_showShadows.GetInteger() ) {
		if ( r_showShadows.GetInteger() == 2 ) {
			// draw filled in
			GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHFUNC_LESS  );
		} else {
			// draw as lines, filling the depth buffer
			GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO | GLS_POLYMODE_LINE | GLS_DEPTHFUNC_ALWAYS  );
		}
	} else {
		// don't write to the color buffer, just the stencil buffer
		GL_State( GLS_DEPTHMASK | GLS_COLORMASK | GLS_ALPHAMASK | GLS_DEPTHFUNC_LESS );
	}

	// shadow.vp and the md5rshadow family leave the primary color undefined,
	// so the volumes' glColor would draw black whenever one is bound
	rb_shadowDebugColorProgramThisPass = r_showShadows.GetInteger() != 0
		&& RB_ARB2_BindStencilShadowDebugProgram();

	if ( r_shadowPolygonFactor.GetFloat() || r_shadowPolygonOffset.GetFloat() ) {
		glPolygonOffset( r_shadowPolygonFactor.GetFloat(), -r_shadowPolygonOffset.GetFloat() );
		glEnable( GL_POLYGON_OFFSET_FILL );
	}

	glStencilFunc( GL_ALWAYS, 1, 255 );

	if ( glConfig.depthBoundsTestAvailable && r_useDepthBoundsTest.GetBool() ) {
		glEnable( GL_DEPTH_BOUNDS_TEST_EXT );
	}

	rb_twoSidedStencilThisPass =
		r_useTwoSidedStencil.GetBool()
		&& glStencilOpSeparate != NULL
		&& tr.stencilIncr == GL_INCR_WRAP_EXT;

	// interaction and MD5R passes write env[4] directly between shadow passes
	rb_shadowLightOriginSpace = NULL;

	RB_RenderDrawSurfChainWithFunction( drawSurfs, RB_T_Shadow );

	if ( rb_shadowDebugColorProgramThisPass ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
		rb_shadowDebugColorProgramThisPass = false;
	}

	GL_Cull( CT_FRONT_SIDED );

	if ( r_shadowPolygonFactor.GetFloat() || r_shadowPolygonOffset.GetFloat() ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}

	if ( glConfig.depthBoundsTestAvailable && r_useDepthBoundsTest.GetBool() ) {
		glDisable( GL_DEPTH_BOUNDS_TEST_EXT );
	}

	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	glStencilFunc( GL_GEQUAL, 128, 255 );
	glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
}



/*
=============================================================================================

BLEND LIGHT PROJECTION

=============================================================================================
*/

/*
=====================
RB_T_BlendLight

=====================
*/
static void RB_T_BlendLight( const drawSurf_t *surf ) {
	const srfTriangles_t *tri;

	tri = surf->geo;
	if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true ) ) {
		return;
	}

	if ( backEnd.currentSpace != surf->space ) {
		idPlane	lightProject[4];
		int		i;

		for ( i = 0 ; i < 4 ; i++ ) {
			R_GlobalPlaneToLocal( surf->space->modelMatrix, backEnd.vLight->lightProject[i], lightProject[i] );
		}

		GL_SelectTexture( 0 );
		glTexGenfv( GL_S, GL_OBJECT_PLANE, lightProject[0].ToFloatPtr() );
		glTexGenfv( GL_T, GL_OBJECT_PLANE, lightProject[1].ToFloatPtr() );
		glTexGenfv( GL_Q, GL_OBJECT_PLANE, lightProject[2].ToFloatPtr() );

		GL_SelectTexture( 1 );
		glTexGenfv( GL_S, GL_OBJECT_PLANE, lightProject[3].ToFloatPtr() );
	}

	// this gets used for both blend lights and shadow draws
	if ( tri->ambientCache ) {
		idDrawVert	*ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
		glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	} else if ( tri->shadowCache ) {
		shadowCache_t	*sc = (shadowCache_t *)vertexCache.Position( tri->shadowCache );
		glVertexPointer( 3, GL_FLOAT, sizeof( shadowCache_t ), RB_DrawVertAttributePointer( sc, offsetof( shadowCache_t, xyz ) ) );
	}

	RB_DrawElementsWithCounters( tri );
}


/*
=====================
RB_BlendLight

Dual texture together the falloff and projection texture with a blend
mode to the framebuffer, instead of interacting with the surface texture
=====================
*/
static void RB_BlendLight( const drawSurf_t *drawSurfs,  const drawSurf_t *drawSurfs2 ) {
	const idMaterial	*lightShader;
	const shaderStage_t	*stage;
	int					i;
	const float	*regs;

	if ( !drawSurfs ) {
		return;
	}
	if ( r_skipBlendLights.GetBool() ) {
		return;
	}
	RB_LogComment( "---------- RB_BlendLight ----------\n" );

	lightShader = backEnd.vLight->lightShader;
	regs = backEnd.vLight->shaderRegisters;

	// texture 1 will get the falloff texture
	GL_SelectTexture( 1 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glEnable( GL_TEXTURE_GEN_S );
	glTexCoord2f( 0, 0.5 );
	backEnd.vLight->falloffImage->Bind();

	// texture 0 will get the projected texture
	GL_SelectTexture( 0 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );
	glEnable( GL_TEXTURE_GEN_Q );

	const int lightStageCount = lightShader->GetNumStages();
	for ( i = 0 ; i < lightStageCount ; i++ ) {
		stage = lightShader->GetStage(i);

		if ( !regs[ stage->conditionRegister ] ) {
			continue;
		}

		GL_State( GLS_DEPTHMASK | stage->drawStateBits | GLS_DEPTHFUNC_EQUAL );

		GL_SelectTexture( 0 );
		stage->texture.image->Bind();

		if ( stage->texture.hasMatrix ) {
			RB_LoadShaderTextureMatrix( regs, &stage->texture );
		}

		// get the modulate values from the light, including alpha, unlike normal lights
		backEnd.lightColor[0] = regs[ stage->color.registers[0] ];
		backEnd.lightColor[1] = regs[ stage->color.registers[1] ];
		backEnd.lightColor[2] = regs[ stage->color.registers[2] ];
		backEnd.lightColor[3] = regs[ stage->color.registers[3] ];
		glColor4fv( backEnd.lightColor );

		RB_RenderDrawSurfChainWithFunction( drawSurfs, RB_T_BlendLight );
		RB_RenderDrawSurfChainWithFunction( drawSurfs2, RB_T_BlendLight );

		if ( stage->texture.hasMatrix ) {
			GL_SelectTexture( 0 );
			glMatrixMode( GL_TEXTURE );
			glLoadIdentity();
			glMatrixMode( GL_MODELVIEW );
		}
	}

	GL_SelectTexture( 1 );
	glDisable( GL_TEXTURE_GEN_S );
	globalImages->BindNull();

	GL_SelectTexture( 0 );
	glDisable( GL_TEXTURE_GEN_S );
	glDisable( GL_TEXTURE_GEN_T );
	glDisable( GL_TEXTURE_GEN_Q );
}


//========================================================================

/*
=====================
RB_T_BasicFog

=====================
*/
static void RB_T_BasicFog( const drawSurf_t *surf ) {
	if ( backEnd.currentSpace != surf->space ) {
		idPlane	local;

		GL_SelectTexture( 0 );

		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_DISTANCE_PLANE_S], local );
		local[3] += 0.5;
		glTexGenfv( GL_S, GL_OBJECT_PLANE, local.ToFloatPtr() );

//		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_DISTANCE_PLANE_T], local );
//		local[3] += 0.5;
local[0] = local[1] = local[2] = 0; local[3] = 0.5;
		glTexGenfv( GL_T, GL_OBJECT_PLANE, local.ToFloatPtr() );

		GL_SelectTexture( 1 );

		// GL_S is constant per viewer
		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_ENTER_PLANE_T], local );
		local[3] += FOG_ENTER;
		glTexGenfv( GL_T, GL_OBJECT_PLANE, local.ToFloatPtr() );

		R_GlobalPlaneToLocal( surf->space->modelMatrix, fogTexGenPlanes[FOG_ENTER_PLANE_S], local );
		glTexGenfv( GL_S, GL_OBJECT_PLANE, local.ToFloatPtr() );
	}

	if ( R_TriHasPrimBatchMesh( surf->geo ) ) {
		RB_ARB2_MD5R_DrawBasicFog( surf );
	} else {
		RB_T_RenderTriangleSurface( surf );
	}
}



/*
==================
RB_FogPass
==================
*/
static void RB_FogPass( const drawSurf_t *drawSurfs,  const drawSurf_t *drawSurfs2 ) {
	const srfTriangles_t*frustumTris;
	drawSurf_t			ds;
	const idMaterial	*lightShader;
	const shaderStage_t	*stage;
	const float			*regs;

	RB_LogComment( "---------- RB_FogPass ----------\n" );

	// create a surface for the light frustom triangles, which are oriented drawn side out
	frustumTris = backEnd.vLight->frustumTris;

	// if we ran out of vertex cache memory, skip it
	if ( !frustumTris->ambientCache ) {
		return;
	}
	memset( &ds, 0, sizeof( ds ) );
	ds.space = &backEnd.viewDef->worldSpace;
	ds.geo = frustumTris;
	ds.scissorRect = backEnd.viewDef->scissor;

	// find the current color and density of the fog
	lightShader = backEnd.vLight->lightShader;
	regs = backEnd.vLight->shaderRegisters;
	// a fog material with no stage has no colour or density to draw with
	// (GetStage(0) would be an offset from a NULL array)
	if ( lightShader->GetNumStages() < 1 ) {
		return;
	}
	// assume fog shaders have only a single stage
	stage = lightShader->GetStage(0);

	backEnd.lightColor[0] = regs[ stage->color.registers[0] ];
	backEnd.lightColor[1] = regs[ stage->color.registers[1] ];
	backEnd.lightColor[2] = regs[ stage->color.registers[2] ];
	backEnd.lightColor[3] = regs[ stage->color.registers[3] ];

	glColor3fv( backEnd.lightColor );

	// calculate the falloff planes
	const float a = RB_FogDistanceScale( backEnd.lightColor[3] );

	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA | GLS_DEPTHFUNC_EQUAL );

	// The fog pass is fixed-function. Reassert the classic state here so
	// hybrid ARB2 / MD5R stage work can't leak texture-combine or program
	// bindings that turn colored fog volumes black or invisible.
	glUseProgramObjectARB( 0 );
	glDisable( GL_VERTEX_PROGRAM_ARB );
	glDisable( GL_FRAGMENT_PROGRAM_ARB );
	glBindProgramARB( GL_VERTEX_PROGRAM_ARB, 0 );
	glBindProgramARB( GL_FRAGMENT_PROGRAM_ARB, 0 );

	// texture 0 is the falloff image
	GL_SelectTexture( 0 );
	GL_TexEnv( GL_MODULATE );
	globalImages->fogImage->Bind();
	//GL_Bind( tr.whiteImage );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	// Fog uses the light's current color; stale per-vertex color arrays can
	// zero the fog contribution and turn colored fog volumes black.
	glDisableClientState( GL_COLOR_ARRAY );
	glDisable( GL_TEXTURE_GEN_R );
	glDisable( GL_TEXTURE_GEN_Q );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );
	glTexCoord2f( 0.5f, 0.5f );		// make sure Q is set

	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][0] = a * backEnd.viewDef->worldSpace.modelViewMatrix[2];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][1] = a * backEnd.viewDef->worldSpace.modelViewMatrix[6];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][2] = a * backEnd.viewDef->worldSpace.modelViewMatrix[10];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_S][3] = a * backEnd.viewDef->worldSpace.modelViewMatrix[14];

	fogTexGenPlanes[FOG_DISTANCE_PLANE_T][0] = a * backEnd.viewDef->worldSpace.modelViewMatrix[0];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_T][1] = a * backEnd.viewDef->worldSpace.modelViewMatrix[4];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_T][2] = a * backEnd.viewDef->worldSpace.modelViewMatrix[8];
	fogTexGenPlanes[FOG_DISTANCE_PLANE_T][3] = a * backEnd.viewDef->worldSpace.modelViewMatrix[12];


	// texture 1 is the entering plane fade correction
	GL_SelectTexture( 1 );
	GL_TexEnv( GL_MODULATE );
	globalImages->fogEnterImage->Bind();
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisable( GL_TEXTURE_GEN_R );
	glDisable( GL_TEXTURE_GEN_Q );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );

	// T will get a texgen for the fade plane, which is always the "top" plane on unrotated lights
	fogTexGenPlanes[FOG_ENTER_PLANE_T][0] = 0.001f * backEnd.vLight->fogPlane[0];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][1] = 0.001f * backEnd.vLight->fogPlane[1];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][2] = 0.001f * backEnd.vLight->fogPlane[2];
	fogTexGenPlanes[FOG_ENTER_PLANE_T][3] = 0.001f * backEnd.vLight->fogPlane[3];

	// S is based on the view origin
	const float s = backEnd.viewDef->renderView.vieworg * fogTexGenPlanes[FOG_ENTER_PLANE_T].Normal()
		+ fogTexGenPlanes[FOG_ENTER_PLANE_T][3];

	fogTexGenPlanes[FOG_ENTER_PLANE_S][0] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][1] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][2] = 0;
	fogTexGenPlanes[FOG_ENTER_PLANE_S][3] = FOG_ENTER + s;

	glTexCoord2f( FOG_ENTER + s, FOG_ENTER );


	// draw it
	RB_RenderDrawSurfChainWithFunction( drawSurfs, RB_T_BasicFog );
	RB_RenderDrawSurfChainWithFunction( drawSurfs2, RB_T_BasicFog );

	// the light frustum bounding planes aren't in the depth buffer, so use depthfunc_less instead
	// of depthfunc_equal
	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA | GLS_DEPTHFUNC_LESS );
	GL_Cull( CT_BACK_SIDED );
	RB_RenderDrawSurfChainWithFunction( &ds, RB_T_BasicFog );
	GL_Cull( CT_FRONT_SIDED );

	GL_SelectTexture( 1 );
	glDisable( GL_TEXTURE_GEN_S );
	glDisable( GL_TEXTURE_GEN_T );
	globalImages->BindNull();

	GL_SelectTexture( 0 );
	glDisable( GL_TEXTURE_GEN_S );
	glDisable( GL_TEXTURE_GEN_T );
}


/*
==================
RB_STD_FogAllLights
==================
*/
void RB_STD_FogAllLights( void ) {
	viewLight_t	*vLight;

	if ( r_skipFogLights.GetBool() || r_showOverDraw.GetInteger() != 0 
		 || backEnd.viewDef->isXraySubview /* dont fog in xray mode*/
		 ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_FogAllLights ----------\n" );

	glDisable( GL_STENCIL_TEST );

	for ( vLight = backEnd.viewDef->viewLights ; vLight ; vLight = vLight->next ) {
		backEnd.vLight = vLight;

		if ( !vLight->lightShader->IsFogLight() && !vLight->lightShader->IsBlendLight() ) {
			continue;
		}

#if 0 // _D3XP disabled that
		if ( r_ignore.GetInteger() ) {
			// we use the stencil buffer to guarantee that no pixels will be
			// double fogged, which happens in some areas that are thousands of
			// units from the origin
			backEnd.currentScissor = vLight->scissorRect;
			if ( r_useScissor.GetBool() ) {
				glScissor( backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1, 
					backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
					backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
					backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 );
			}
			glClear( GL_STENCIL_BUFFER_BIT );

			glEnable( GL_STENCIL_TEST );

			// only pass on the cleared stencil values
			glStencilFunc( GL_EQUAL, 128, 255 );

			// when we pass the stencil test and depth test and are going to draw,
			// increment the stencil buffer so we don't ever draw on that pixel again
			glStencilOp( GL_KEEP, GL_KEEP, GL_INCR );
		}
#endif

		if ( vLight->lightShader->IsFogLight() ) {
			RB_FogPass( vLight->globalInteractions, vLight->localInteractions );
		} else if ( vLight->lightShader->IsBlendLight() ) {
			RB_BlendLight( vLight->globalInteractions, vLight->localInteractions );
		}
		glDisable( GL_STENCIL_TEST );
	}

	glEnable( GL_STENCIL_TEST );
}

/*
===============================================================================

	Backend-neutral classic fog/blend consumer

	ClassicFogBlendDomain has already interpreted the complete ordered light,
	stage, receiver, and frustum-cap stream. OpenGL validates every cache and
	resource for the whole phase before the first framebuffer write, then submits
	only sealed values plus the retained geometry bridge. A rejected preflight
	leaves RB_STD_FogAllLights as the untouched atomic rollback.

===============================================================================
*/

enum rbClassicFogBlendGLReject_t {
	RB_CLASSIC_FOG_BLEND_GL_REJECT_VIEW = 1,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_MUTATED_VIEW,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_CAPACITY,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_LIGHT_RANGE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_STAGE_RANGE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_STAGE_STATE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_PRIMITIVE_RANGE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_PRIMITIVE_STATE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_GEOMETRY,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_VERTEX_CACHE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_INDEX_CACHE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_TEXTURE,
	RB_CLASSIC_FOG_BLEND_GL_REJECT_COVERAGE
};

typedef struct rbClassicFogBlendGLPreparedStage_s {
	const classicFogBlendDomainLightStage_t *stage;
	idImage *projectionImage;
	idImage *falloffImage;
	idImage *fogImage;
	idImage *fogEnterImage;
} rbClassicFogBlendGLPreparedStage_t;

typedef struct rbClassicFogBlendGLPreparedPrimitive_s {
	const classicFogBlendDomainPrimitive_t *primitive;
	const rbClassicFogBlendGLPreparedStage_t *stage;
	const srfTriangles_t *geometry;
	int stateBits;
	int cullType;
	GLenum alphaFunction;
} rbClassicFogBlendGLPreparedPrimitive_t;

typedef struct rbClassicFogBlendGLPreparedView_s {
	const classicFogBlendDomainView_t *view;
	const viewDef_t *viewDef;
	std::uint64_t hash;
	int lightCount;
	int stageCount;
	int primitiveCount;
	int drawablePrimitiveCount;
	int fogReceiverDraws;
	int fogFrustumDraws;
	int blendDraws;
	int noopPrimitives;
	int noopStages;
	int noopLights;
	bool ready;
	bool committed;
	rbClassicFogBlendGLPreparedStage_t stages[
		CLASSIC_FOG_BLEND_DOMAIN_MAX_LIGHT_STAGES ];
	rbClassicFogBlendGLPreparedPrimitive_t primitives[
		CLASSIC_FOG_BLEND_DOMAIN_MAX_PRIMITIVES ];
} rbClassicFogBlendGLPreparedView_t;

static rbClassicFogBlendGLPreparedView_t rbClassicFogBlendGLPreparedView;

static int RB_ClassicFogBlend_GLFailureDetail(
		rbClassicFogBlendGLReject_t reason, int lightIndex = -1,
		int stageIndex = -1, int primitiveIndex = -1 ) {
	const int lightDetail = lightIndex >= 0 ? Min( lightIndex + 1, 255 ) : 0;
	const int stageDetail = stageIndex >= 0 ? Min( stageIndex + 1, 1023 ) : 0;
	const int primitiveDetail = primitiveIndex >= 0
		? Min( primitiveIndex + 1, 4095 ) : 0;
	return static_cast<int>( reason ) * 100000000
		+ lightDetail * 1000000 + stageDetail * 4096 + primitiveDetail;
}

static bool RB_ClassicFogBlend_GLFail( const viewDef_t *viewDef,
		classicFogBlendDomainFailure_t failure, int detail ) {
	R_ClassicFogBlendDomain_RecordBackendFallback( viewDef,
		CLASSIC_FOG_BLEND_BACKEND_GL,
		failure == CLASSIC_FOG_BLEND_FAILURE_NONE
			? CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED : failure,
		detail );
	std::memset( &rbClassicFogBlendGLPreparedView, 0,
		offsetof( rbClassicFogBlendGLPreparedView_t, stages ) );
	return false;
}

static bool RB_ClassicFogBlend_GLFiniteArray( const float *values,
		int count ) {
	return RB_SharedGuiGLMatrixValid( values, count );
}

static bool RB_ClassicFogBlend_GLValidateTexture(
		std::uint64_t resourceId, idImage *&image ) {
	image = NULL;
	const classicFogBlendDomainTexture_t *texture =
		R_ClassicFogBlendDomain_ResolveTexture( resourceId );
	if ( resourceId == 0 || texture == NULL
			|| texture->textureResourceId != resourceId
			|| texture->image == NULL || !texture->loaded
			|| texture->defaulted || texture->mutableImage
			|| texture->textureHandle == 0 ) {
		return false;
	}
	idImage *resolved = const_cast<idImage *>( texture->image );
	if ( !resolved->IsLoaded() || resolved->IsDefaulted()
			|| resolved->GetOpts().textureType != TT_2D
			|| resolved->GetDeviceHandle() != texture->textureHandle
			|| resolved->GetStorageGeneration() != texture->storageGeneration
			|| resolved->GetFilter() != texture->filter
			|| resolved->GetRepeat() != texture->repeat ) {
		return false;
	}
	image = resolved;
	return true;
}

static bool RB_ClassicFogBlend_GLBuildState(
		const classicFogBlendDomainLightStage_t &stage,
		const classicFogBlendDomainPrimitive_t &primitive,
		int &stateBits, int &cullType, GLenum &alphaFunction ) {
	stateBits = 0;
	cullType = CT_FRONT_SIDED;
	alphaFunction = GL_ALWAYS;
	if ( stage.blend.colorOperation != RENDERER_BLEND_OP_ADD
			|| stage.blend.alphaOperation != RENDERER_BLEND_OP_ADD
			|| stage.blend.sourceAlpha != stage.blend.sourceColor
			|| stage.blend.destinationAlpha
				!= stage.blend.destinationColor ) {
		return false;
	}
	const bool replacementBlend =
		stage.blend.sourceColor == RENDERER_BLEND_ONE
		&& stage.blend.destinationColor == RENDERER_BLEND_ZERO;
	if ( stage.blend.enabled == replacementBlend
			|| !RB_SharedGuiGLMapSourceBlend(
				stage.blend.sourceColor, stateBits )
			|| !RB_SharedGuiGLMapDestinationBlend(
				stage.blend.destinationColor, stateBits )
			|| !RB_SharedWorldAmbientGLMapDepth(
				primitive.depth, stateBits )
			|| !RB_SharedGuiGLMapCull( primitive.cull, cullType )
			|| !RB_SharedGuiGLMapAlphaCompare(
				stage.alphaTestCompareOperation, alphaFunction ) ) {
		return false;
	}
	if ( ( stage.colorWriteMask
			& ~static_cast<std::uint32_t>( RENDERER_COLOR_WRITE_RGBA ) ) != 0 ) {
		return false;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_RED ) == 0 ) {
		stateBits |= GLS_REDMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_GREEN ) == 0 ) {
		stateBits |= GLS_GREENMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_BLUE ) == 0 ) {
		stateBits |= GLS_BLUEMASK;
	}
	if ( ( stage.colorWriteMask & RENDERER_COLOR_WRITE_ALPHA ) == 0 ) {
		stateBits |= GLS_ALPHAMASK;
	}
	return true;
}

static bool RB_ClassicFogBlend_GLPrimitiveKindValid(
		const classicFogBlendDomainLight_t &light,
		const classicFogBlendDomainPrimitive_t &primitive ) {
	if ( light.kind == CLASSIC_FOG_BLEND_LIGHT_FOG ) {
		if ( primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER ) {
			return primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_GLOBAL
				|| primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_LOCAL;
		}
		return primitive.kind
				== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP
			&& primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM;
	}
	return light.kind == CLASSIC_FOG_BLEND_LIGHT_BLEND
		&& primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER
		&& ( primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_GLOBAL
			|| primitive.receiver == CLASSIC_FOG_BLEND_RECEIVER_LOCAL );
}

static bool RB_ClassicFogBlend_GLDispositionMatches(
		classicFogBlendDomainLightStageDisposition_t stageDisposition,
		classicFogBlendDomainPrimitiveDisposition_t primitiveDisposition ) {
	switch ( stageDisposition ) {
	case CLASSIC_FOG_BLEND_STAGE_DRAW:
		return primitiveDisposition == CLASSIC_FOG_BLEND_PRIMITIVE_DRAW;
	case CLASSIC_FOG_BLEND_STAGE_NOOP_INACTIVE_CONDITION:
		return primitiveDisposition
			== CLASSIC_FOG_BLEND_PRIMITIVE_NOOP_INACTIVE_STAGE;
	case CLASSIC_FOG_BLEND_STAGE_NOOP_SKIP_BLEND:
		return primitiveDisposition
			== CLASSIC_FOG_BLEND_PRIMITIVE_NOOP_SKIP_BLEND;
	case CLASSIC_FOG_BLEND_STAGE_NOOP_MISSING_GLOBAL_CHAIN:
		return primitiveDisposition
			== CLASSIC_FOG_BLEND_PRIMITIVE_NOOP_MISSING_GLOBAL_CHAIN;
	default:
		return false;
	}
}

static bool RB_ClassicFogBlend_GLGeometryValid(
		const classicFogBlendDomainPrimitive_t &primitive,
		const srfTriangles_t *&geometry ) {
	geometry = primitive.legacyGeometry;
	if ( geometry == NULL || primitive.vertexCount <= 0
			|| primitive.firstIndex != 0 || primitive.indexCount <= 0
			|| primitive.indexCount % 3 != 0 || primitive.vertexOffset != 0
			|| geometry->numVerts != primitive.vertexCount
			|| geometry->numIndexes != primitive.indexCount
			|| primitive.vertexCount > idMath::INT_MAX
				/ static_cast<int>( sizeof( idDrawVert ) )
			|| primitive.indexCount > idMath::INT_MAX
				/ static_cast<int>( sizeof( glIndex_t ) )
			|| R_TriHasPrimBatchMesh( geometry ) ) {
		return false;
	}
	if ( primitive.kind
			== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP ) {
		if ( primitive.legacyDrawSurf != NULL
				&& primitive.legacyDrawSurf->geo != geometry ) {
			return false;
		}
	} else if ( primitive.legacyDrawSurf == NULL
			|| primitive.legacyDrawSurf->geo != geometry ) {
		return false;
	}
	if ( !RB_SharedGuiGLCacheValid( geometry->ambientCache, false,
			primitive.vertexCount * static_cast<int>( sizeof( idDrawVert ) ) ) ) {
		return false;
	}
	R_TouchVertexCache( geometry->ambientCache );
	if ( geometry->indexCache != NULL ) {
		if ( !RB_SharedGuiGLCacheValid( geometry->indexCache, true,
				primitive.indexCount
					* static_cast<int>( sizeof( glIndex_t ) ) ) ) {
			return false;
		}
		R_TouchVertexCache( geometry->indexCache );
	}
	return ( r_useIndexBuffers.GetBool() && geometry->indexCache != NULL )
		|| geometry->indexes != NULL;
}

static bool RB_ClassicFogBlend_GLPreflight(
		const viewDef_t *viewDef, const classicFogBlendDomainView_t &view,
		int &failureDetail, bool linearScene = false ) {
	rbClassicFogBlendGLPreparedView_t &prepared =
		rbClassicFogBlendGLPreparedView;
	std::memset( &prepared, 0,
		offsetof( rbClassicFogBlendGLPreparedView_t, stages ) );
	prepared.view = &view;
	prepared.viewDef = viewDef;
	prepared.hash = view.hash;

	if ( viewDef == NULL || view.viewDef != viewDef || !view.ready
			|| viewDef->renderWorld == NULL
			|| view.lightCount < 0
			|| view.lightCount > CLASSIC_FOG_BLEND_DOMAIN_MAX_LIGHTS
			|| view.surfaceCount < 0
			|| view.surfaceCount > CLASSIC_FOG_BLEND_DOMAIN_MAX_SURFACES
			|| view.lightStageCount < 0
			|| view.lightStageCount
				> CLASSIC_FOG_BLEND_DOMAIN_MAX_LIGHT_STAGES
			|| view.primitiveCount < 0
			|| view.primitiveCount
				> CLASSIC_FOG_BLEND_DOMAIN_MAX_PRIMITIVES
			|| view.drawablePrimitiveCount < 0
			|| view.drawablePrimitiveCount > view.primitiveCount
			|| view.noopPrimitiveCount != view.primitiveCount
				- view.drawablePrimitiveCount
			|| view.fogReceiverPrimitiveCount < 0
			|| view.fogFrustumPrimitiveCount < 0
			|| view.blendPrimitiveCount < 0
			|| view.fogReceiverPrimitiveCount
				+ view.fogFrustumPrimitiveCount + view.blendPrimitiveCount
				!= view.drawablePrimitiveCount ) {
		failureDetail = RB_ClassicFogBlend_GLFailureDetail(
			RB_CLASSIC_FOG_BLEND_GL_REJECT_VIEW );
		return false;
	}

	const int allowedRenderFlags = RF_NO_GUI | RF_PENUMBRA_MAP | RF_PRIMARY_VIEW;
	if ( viewDef->isSubview || viewDef->isMirror || viewDef->isXraySubview
			|| viewDef->isEditor || viewDef->superView != NULL
			|| viewDef->subviewSurface != NULL || viewDef->numClipPlanes != 0
			|| viewDef->renderView.viewID < 0
			|| ( viewDef->renderFlags & ~allowedRenderFlags ) != 0
			|| viewDef->renderView.globalMaterial != NULL
			|| ( !linearScene && !RB_SharedDomainTargetAllowed() )
			|| r_skipFogLights.GetBool() || r_showOverDraw.GetInteger() != 0
			|| r_singleTriangle.GetBool() || r_skipRender.GetBool()
			|| r_skipRenderContext.GetBool()
			|| view.skipBlendLights != r_skipBlendLights.GetBool()
			|| view.useScissor != r_useScissor.GetBool() ) {
		failureDetail = RB_ClassicFogBlend_GLFailureDetail(
			RB_CLASSIC_FOG_BLEND_GL_REJECT_MUTATED_VIEW );
		return false;
	}
	if ( !glConfig.isInitialized || globalImages == NULL
			|| glConfig.maxTextureUnits < 2
			|| glConfig.maxTextureImageUnits < 2
			|| glConfig.maxTextureCoords < 2 ) {
		failureDetail = RB_ClassicFogBlend_GLFailureDetail(
			RB_CLASSIC_FOG_BLEND_GL_REJECT_CAPACITY );
		return false;
	}
	if ( view.viewportX1 != viewDef->viewport.x1
			|| view.viewportY1 != viewDef->viewport.y1
			|| view.viewportX2 != viewDef->viewport.x2
			|| view.viewportY2 != viewDef->viewport.y2
			|| view.scissorX1 != viewDef->scissor.x1
			|| view.scissorY1 != viewDef->scissor.y1
			|| view.scissorX2 != viewDef->scissor.x2
			|| view.scissorY2 != viewDef->scissor.y2
			|| std::memcmp( view.projectionMatrix, viewDef->projectionMatrix,
				sizeof( view.projectionMatrix ) ) != 0
			|| !RB_ClassicFogBlend_GLFiniteArray(
				view.projectionMatrix, 16 ) ) {
		failureDetail = RB_ClassicFogBlend_GLFailureDetail(
			RB_CLASSIC_FOG_BLEND_GL_REJECT_MUTATED_VIEW );
		return false;
	}

	int lightCursor = 0;
	int surfaceCursor = 0;
	int stageCursor = 0;
	int primitiveCursor = 0;
	int drawablePrimitives = 0;
	int fogLights = 0;
	int blendLights = 0;
	int noopLights = 0;
	int activeStages = 0;
	int inactiveStages = 0;
	int noopStages = 0;
	int noopPrimitives = 0;
	int fogReceiverDraws = 0;
	int fogFrustumDraws = 0;
	int blendDraws = 0;
	int receiverSurfaces[ CLASSIC_FOG_BLEND_RECEIVER_COUNT ] = { 0, 0, 0 };

	for ( int lightIndex = 0; lightIndex < view.lightCount; ++lightIndex ) {
		const int domainLightIndex = view.firstLight + lightIndex;
		const classicFogBlendDomainLight_t *light =
			R_ClassicFogBlendDomain_ViewLight( view, lightIndex );
		if ( light == NULL || light->sourceOrdinal < 0
				|| light->kind < CLASSIC_FOG_BLEND_LIGHT_FOG
				|| light->kind >= CLASSIC_FOG_BLEND_LIGHT_KIND_COUNT
				|| light->disposition < CLASSIC_FOG_BLEND_LIGHT_DRAW
				|| light->disposition
					>= CLASSIC_FOG_BLEND_LIGHT_DISPOSITION_COUNT
				|| light->firstSurface != view.firstSurface + surfaceCursor
				|| light->surfaceCount < 0
				|| light->surfaceCount > view.surfaceCount - surfaceCursor
				|| light->firstLightStage
					!= view.firstLightStage + stageCursor
				|| light->lightStageCount < 0
				|| light->lightStageCount
					> view.lightStageCount - stageCursor
				|| light->firstPrimitive
					!= view.firstPrimitive + primitiveCursor
				|| light->primitiveCount < 0
				|| light->primitiveCount
					> view.primitiveCount - primitiveCursor
				|| light->drawablePrimitiveCount < 0
				|| light->drawablePrimitiveCount > light->primitiveCount
				|| light->noopPrimitiveCount != light->primitiveCount
					- light->drawablePrimitiveCount
				|| !RB_ClassicFogBlend_GLFiniteArray(
					&light->lightProject[0][0], 16 )
				|| !RB_ClassicFogBlend_GLFiniteArray( light->fogPlane, 4 )
				|| !RB_ClassicFogBlend_GLFiniteArray(
					&light->fogGlobalTexgen[0][0][0], 16 )
				|| !RB_ClassicFogBlend_GLFiniteArray( light->fogColor, 4 )
				|| !RB_SharedGuiGLFloatValid( light->fogDensity )
				|| !RB_SharedGuiGLFloatValid( light->fogDistanceScale ) ) {
			failureDetail = RB_ClassicFogBlend_GLFailureDetail(
				RB_CLASSIC_FOG_BLEND_GL_REJECT_LIGHT_RANGE, lightIndex );
			return false;
		}
		lightCursor++;
		fogLights += light->kind == CLASSIC_FOG_BLEND_LIGHT_FOG ? 1 : 0;
		blendLights += light->kind == CLASSIC_FOG_BLEND_LIGHT_BLEND ? 1 : 0;
		noopLights += light->disposition != CLASSIC_FOG_BLEND_LIGHT_DRAW ? 1 : 0;
		int lightSurfaceTotal = 0;
		for ( int receiver = 0; receiver < CLASSIC_FOG_BLEND_RECEIVER_COUNT;
				++receiver ) {
			if ( light->receiverSurfaceCount[receiver] < 0 ) {
				failureDetail = RB_ClassicFogBlend_GLFailureDetail(
					RB_CLASSIC_FOG_BLEND_GL_REJECT_LIGHT_RANGE,
					lightIndex );
				return false;
			}
			lightSurfaceTotal += light->receiverSurfaceCount[receiver];
			receiverSurfaces[receiver] += light->receiverSurfaceCount[receiver];
		}
		if ( lightSurfaceTotal != light->surfaceCount ) {
			failureDetail = RB_ClassicFogBlend_GLFailureDetail(
				RB_CLASSIC_FOG_BLEND_GL_REJECT_LIGHT_RANGE, lightIndex );
			return false;
		}
		surfaceCursor += light->surfaceCount;

		int lightDrawablePrimitives = 0;
		int lightNoopPrimitives = 0;
		int lightFogReceivers = 0;
		int lightFogFrustums = 0;
		int lightBlendDraws = 0;
		for ( int localStageIndex = 0;
				localStageIndex < light->lightStageCount; ++localStageIndex ) {
			const classicFogBlendDomainLightStage_t *stage =
				R_ClassicFogBlendDomain_LightStage( *light, localStageIndex );
			const int domainStageIndex = view.firstLightStage + stageCursor;
			if ( stage == NULL || stage->lightIndex != domainLightIndex
					|| stage->sourceStageIndex < 0
					|| stage->disposition < CLASSIC_FOG_BLEND_STAGE_DRAW
					|| stage->disposition
						>= CLASSIC_FOG_BLEND_STAGE_DISPOSITION_COUNT
					|| stage->firstPrimitive
						!= view.firstPrimitive + primitiveCursor
					|| stage->primitiveCount < 0
					|| stage->primitiveCount
						> view.primitiveCount - primitiveCursor
					|| stage->drawablePrimitiveCount < 0
					|| stage->drawablePrimitiveCount > stage->primitiveCount
					|| stage->noopPrimitiveCount != stage->primitiveCount
						- stage->drawablePrimitiveCount
					|| !RB_SharedGuiGLFloatValid( stage->condition )
					|| !RB_ClassicFogBlend_GLFiniteArray( stage->color, 4 )
					|| !RB_ClassicFogBlend_GLFiniteArray(
						&stage->textureMatrix[0][0], 8 )
					|| !RB_SharedGuiGLFloatValid( stage->alphaTestValue )
					|| ( light->kind == CLASSIC_FOG_BLEND_LIGHT_FOG
						&& !stage->conditionIgnored )
					|| ( light->kind == CLASSIC_FOG_BLEND_LIGHT_BLEND
						&& stage->conditionIgnored ) ) {
				failureDetail = RB_ClassicFogBlend_GLFailureDetail(
					RB_CLASSIC_FOG_BLEND_GL_REJECT_STAGE_RANGE,
					lightIndex, localStageIndex );
				return false;
			}

			rbClassicFogBlendGLPreparedStage_t &preparedStage =
				prepared.stages[stageCursor];
			std::memset( &preparedStage, 0, sizeof( preparedStage ) );
			preparedStage.stage = stage;
			const bool active = stage->conditionIgnored
				|| stage->condition != 0.0f;
			activeStages += active ? 1 : 0;
			inactiveStages += active ? 0 : 1;
			noopStages += stage->disposition != CLASSIC_FOG_BLEND_STAGE_DRAW
				? 1 : 0;

			if ( stage->disposition == CLASSIC_FOG_BLEND_STAGE_DRAW ) {
				if ( light->kind == CLASSIC_FOG_BLEND_LIGHT_FOG ) {
					if ( stage->fogTextureResourceId
							!= light->fogTextureResourceId
							|| stage->fogEnterTextureResourceId
								!= light->fogEnterTextureResourceId
							|| !RB_ClassicFogBlend_GLValidateTexture(
								stage->fogTextureResourceId,
								preparedStage.fogImage )
							|| !RB_ClassicFogBlend_GLValidateTexture(
								stage->fogEnterTextureResourceId,
								preparedStage.fogEnterImage ) ) {
						failureDetail = RB_ClassicFogBlend_GLFailureDetail(
							RB_CLASSIC_FOG_BLEND_GL_REJECT_TEXTURE,
							lightIndex, localStageIndex );
						return false;
					}
				} else if ( stage->falloffTextureResourceId
						!= light->falloffTextureResourceId
						|| !RB_ClassicFogBlend_GLValidateTexture(
							stage->projectionTextureResourceId,
							preparedStage.projectionImage )
						|| !RB_ClassicFogBlend_GLValidateTexture(
							stage->falloffTextureResourceId,
							preparedStage.falloffImage ) ) {
					failureDetail = RB_ClassicFogBlend_GLFailureDetail(
						RB_CLASSIC_FOG_BLEND_GL_REJECT_TEXTURE,
						lightIndex, localStageIndex );
					return false;
				}
			}

			int stageDrawablePrimitives = 0;
			int stageNoopPrimitives = 0;
			classicFogBlendDomainReceiver_t previousReceiver =
				CLASSIC_FOG_BLEND_RECEIVER_GLOBAL;
			for ( int stagePrimitiveIndex = 0;
					stagePrimitiveIndex < stage->primitiveCount;
					++stagePrimitiveIndex ) {
				const classicFogBlendDomainPrimitive_t *primitive =
					R_ClassicFogBlendDomain_ViewPrimitive(
						view, primitiveCursor );
				if ( primitive == NULL
						|| primitive->lightIndex != domainLightIndex
						|| primitive->lightStageIndex != domainStageIndex
						|| primitive->kind
							< CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER
						|| primitive->kind
							>= CLASSIC_FOG_BLEND_PRIMITIVE_KIND_COUNT
						|| primitive->receiver
							< CLASSIC_FOG_BLEND_RECEIVER_GLOBAL
						|| primitive->receiver
							>= CLASSIC_FOG_BLEND_RECEIVER_COUNT
						|| primitive->receiver < previousReceiver
						|| primitive->disposition
							< CLASSIC_FOG_BLEND_PRIMITIVE_DRAW
						|| primitive->disposition
							>= CLASSIC_FOG_BLEND_PRIMITIVE_DISPOSITION_COUNT
						|| !RB_ClassicFogBlend_GLPrimitiveKindValid(
							*light, *primitive )
						|| !RB_ClassicFogBlend_GLDispositionMatches(
							stage->disposition, primitive->disposition )
						|| !RB_ClassicFogBlend_GLFiniteArray(
							primitive->modelMatrix, 16 )
						|| !RB_ClassicFogBlend_GLFiniteArray(
							primitive->modelViewMatrix, 16 )
						|| !RB_ClassicFogBlend_GLFiniteArray(
							&primitive->localLightProject[0][0], 16 )
						|| !RB_ClassicFogBlend_GLFiniteArray(
							&primitive->fogTexgen[0][0][0], 16 ) ) {
					failureDetail = RB_ClassicFogBlend_GLFailureDetail(
						RB_CLASSIC_FOG_BLEND_GL_REJECT_PRIMITIVE_STATE,
						lightIndex, localStageIndex, primitiveCursor );
					return false;
				}
				previousReceiver = primitive->receiver;
				const long long scissorWidth =
					static_cast<long long>( primitive->scissorX2 )
						- primitive->scissorX1 + 1;
				const long long scissorHeight =
					static_cast<long long>( primitive->scissorY2 )
						- primitive->scissorY1 + 1;
				if ( scissorWidth <= 0 || scissorHeight <= 0
						|| scissorWidth > idMath::INT_MAX
						|| scissorHeight > idMath::INT_MAX ) {
					failureDetail = RB_ClassicFogBlend_GLFailureDetail(
						RB_CLASSIC_FOG_BLEND_GL_REJECT_PRIMITIVE_STATE,
						lightIndex, localStageIndex, primitiveCursor );
					return false;
				}
				if ( primitive->disposition
						!= CLASSIC_FOG_BLEND_PRIMITIVE_DRAW ) {
					stageNoopPrimitives++;
					lightNoopPrimitives++;
					noopPrimitives++;
					primitiveCursor++;
					continue;
				}

				const srfTriangles_t *geometry = NULL;
				if ( !RB_ClassicFogBlend_GLGeometryValid(
						*primitive, geometry ) ) {
					failureDetail = RB_ClassicFogBlend_GLFailureDetail(
						RB_CLASSIC_FOG_BLEND_GL_REJECT_GEOMETRY,
						lightIndex, localStageIndex, primitiveCursor );
					return false;
				}
				rbClassicFogBlendGLPreparedPrimitive_t &preparedPrimitive =
					prepared.primitives[drawablePrimitives];
				std::memset( &preparedPrimitive, 0,
					sizeof( preparedPrimitive ) );
				preparedPrimitive.primitive = primitive;
				preparedPrimitive.stage = &preparedStage;
				preparedPrimitive.geometry = geometry;
				if ( !RB_ClassicFogBlend_GLBuildState( *stage, *primitive,
						preparedPrimitive.stateBits,
						preparedPrimitive.cullType,
						preparedPrimitive.alphaFunction ) ) {
					failureDetail = RB_ClassicFogBlend_GLFailureDetail(
						RB_CLASSIC_FOG_BLEND_GL_REJECT_STAGE_STATE,
						lightIndex, localStageIndex, primitiveCursor );
					return false;
				}
				stageDrawablePrimitives++;
				lightDrawablePrimitives++;
				drawablePrimitives++;
				switch ( primitive->kind ) {
				case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_RECEIVER:
					lightFogReceivers++;
					fogReceiverDraws++;
					break;
				case CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP:
					lightFogFrustums++;
					fogFrustumDraws++;
					break;
				case CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER:
					lightBlendDraws++;
					blendDraws++;
					break;
				default:
					break;
				}
				primitiveCursor++;
			}
			if ( stageDrawablePrimitives != stage->drawablePrimitiveCount
					|| stageNoopPrimitives != stage->noopPrimitiveCount ) {
				failureDetail = RB_ClassicFogBlend_GLFailureDetail(
					RB_CLASSIC_FOG_BLEND_GL_REJECT_COVERAGE,
					lightIndex, localStageIndex );
				return false;
			}
			stageCursor++;
		}
		if ( lightDrawablePrimitives != light->drawablePrimitiveCount
				|| lightNoopPrimitives != light->noopPrimitiveCount
				|| lightFogReceivers != light->fogReceiverPrimitiveCount
				|| lightFogFrustums != light->fogFrustumPrimitiveCount
				|| lightBlendDraws != light->blendPrimitiveCount ) {
			failureDetail = RB_ClassicFogBlend_GLFailureDetail(
				RB_CLASSIC_FOG_BLEND_GL_REJECT_COVERAGE, lightIndex );
			return false;
		}
	}

	if ( lightCursor != view.lightCount || fogLights != view.fogLightCount
			|| blendLights != view.blendLightCount
			|| noopLights != view.noopLightCount
			|| surfaceCursor != view.surfaceCount
			|| stageCursor != view.lightStageCount
			|| activeStages != view.activeLightStageCount
			|| inactiveStages != view.inactiveLightStageCount
			|| noopStages != view.noopLightStageCount
			|| primitiveCursor != view.primitiveCount
			|| drawablePrimitives != view.drawablePrimitiveCount
			|| noopPrimitives != view.noopPrimitiveCount
			|| fogReceiverDraws != view.fogReceiverPrimitiveCount
			|| fogFrustumDraws != view.fogFrustumPrimitiveCount
			|| blendDraws != view.blendPrimitiveCount
			|| receiverSurfaces[CLASSIC_FOG_BLEND_RECEIVER_GLOBAL]
				!= view.receiverSurfaceCount[
					CLASSIC_FOG_BLEND_RECEIVER_GLOBAL]
			|| receiverSurfaces[CLASSIC_FOG_BLEND_RECEIVER_LOCAL]
				!= view.receiverSurfaceCount[
					CLASSIC_FOG_BLEND_RECEIVER_LOCAL]
			|| receiverSurfaces[CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM]
				!= view.receiverSurfaceCount[
					CLASSIC_FOG_BLEND_RECEIVER_FRUSTUM] ) {
		failureDetail = RB_ClassicFogBlend_GLFailureDetail(
			RB_CLASSIC_FOG_BLEND_GL_REJECT_COVERAGE );
		return false;
	}
	prepared.lightCount = lightCursor;
	prepared.stageCount = stageCursor;
	prepared.primitiveCount = primitiveCursor;
	prepared.drawablePrimitiveCount = drawablePrimitives;
	prepared.fogReceiverDraws = fogReceiverDraws;
	prepared.fogFrustumDraws = fogFrustumDraws;
	prepared.blendDraws = blendDraws;
	prepared.noopPrimitives = noopPrimitives;
	prepared.noopStages = noopStages;
	prepared.noopLights = noopLights;
	prepared.ready = true;
	return true;
}

static void RB_ClassicFogBlend_GLLoadTextureMatrix(
		const classicFogBlendDomainLightStage_t &stage ) {
	float matrix[16] = {
		stage.textureMatrix[0][0], stage.textureMatrix[1][0], 0.0f, 0.0f,
		stage.textureMatrix[0][1], stage.textureMatrix[1][1], 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		stage.textureMatrix[0][3], stage.textureMatrix[1][3], 0.0f, 1.0f
	};
	glMatrixMode( GL_TEXTURE );
	glLoadMatrixf( matrix );
	glMatrixMode( GL_MODELVIEW );
}

static void RB_ClassicFogBlend_GLDisableTexgen( int unit ) {
	GL_SelectTexture( unit );
	glDisable( GL_TEXTURE_GEN_S );
	glDisable( GL_TEXTURE_GEN_T );
	glDisable( GL_TEXTURE_GEN_R );
	glDisable( GL_TEXTURE_GEN_Q );
}

static void RB_ClassicFogBlend_GLPrepareFog(
		const rbClassicFogBlendGLPreparedPrimitive_t &prepared ) {
	const classicFogBlendDomainPrimitive_t &primitive = *prepared.primitive;
	const classicFogBlendDomainLightStage_t &stage = *prepared.stage->stage;
	GL_SelectTexture( 0 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	RB_ClassicFogBlend_GLDisableTexgen( 0 );
	glMatrixMode( GL_TEXTURE );
	glLoadIdentity();
	glMatrixMode( GL_MODELVIEW );
	prepared.stage->fogImage->SetSamplerState(
		prepared.stage->fogImage->GetFilter(),
		prepared.stage->fogImage->GetRepeat() );
	prepared.stage->fogImage->Bind();
	GL_TexEnv( GL_MODULATE );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );
	glTexGenfv( GL_S, GL_OBJECT_PLANE, primitive.fogTexgen[0][0] );
	glTexGenfv( GL_T, GL_OBJECT_PLANE, primitive.fogTexgen[0][1] );
	glTexCoord2f( 0.5f, 0.5f );

	GL_SelectTexture( 1 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	RB_ClassicFogBlend_GLDisableTexgen( 1 );
	glMatrixMode( GL_TEXTURE );
	glLoadIdentity();
	glMatrixMode( GL_MODELVIEW );
	prepared.stage->fogEnterImage->SetSamplerState(
		prepared.stage->fogEnterImage->GetFilter(),
		prepared.stage->fogEnterImage->GetRepeat() );
	prepared.stage->fogEnterImage->Bind();
	GL_TexEnv( GL_MODULATE );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );
	glTexGenfv( GL_S, GL_OBJECT_PLANE, primitive.fogTexgen[1][0] );
	glTexGenfv( GL_T, GL_OBJECT_PLANE, primitive.fogTexgen[1][1] );
	glTexCoord2f( primitive.fogTexgen[1][0][3], FOG_ENTER );
	GL_SelectTexture( 0 );
	glColor4f( stage.color[0], stage.color[1], stage.color[2], 1.0f );
}

static void RB_ClassicFogBlend_GLPrepareBlend(
		const rbClassicFogBlendGLPreparedPrimitive_t &prepared ) {
	const classicFogBlendDomainPrimitive_t &primitive = *prepared.primitive;
	const classicFogBlendDomainLightStage_t &stage = *prepared.stage->stage;
	GL_SelectTexture( 1 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	RB_ClassicFogBlend_GLDisableTexgen( 1 );
	prepared.stage->falloffImage->SetSamplerState(
		prepared.stage->falloffImage->GetFilter(),
		prepared.stage->falloffImage->GetRepeat() );
	prepared.stage->falloffImage->Bind();
	GL_TexEnv( GL_MODULATE );
	glEnable( GL_TEXTURE_GEN_S );
	glTexGenfv( GL_S, GL_OBJECT_PLANE, primitive.localLightProject[3] );
	glTexCoord2f( 0.0f, 0.5f );

	GL_SelectTexture( 0 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	RB_ClassicFogBlend_GLDisableTexgen( 0 );
	prepared.stage->projectionImage->SetSamplerState(
		prepared.stage->projectionImage->GetFilter(),
		prepared.stage->projectionImage->GetRepeat() );
	prepared.stage->projectionImage->Bind();
	GL_TexEnv( GL_MODULATE );
	glEnable( GL_TEXTURE_GEN_S );
	glEnable( GL_TEXTURE_GEN_T );
	glEnable( GL_TEXTURE_GEN_Q );
	glTexGenfv( GL_S, GL_OBJECT_PLANE, primitive.localLightProject[0] );
	glTexGenfv( GL_T, GL_OBJECT_PLANE, primitive.localLightProject[1] );
	glTexGenfv( GL_Q, GL_OBJECT_PLANE, primitive.localLightProject[2] );
	if ( stage.hasTextureMatrix ) {
		RB_ClassicFogBlend_GLLoadTextureMatrix( stage );
	} else {
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
	}
	glColor4fv( stage.color );
}

bool RB_ClassicFogBlend_PreflightView( const viewDef_t *viewDef ) {
	std::memset( &rbClassicFogBlendGLPreparedView, 0,
		offsetof( rbClassicFogBlendGLPreparedView_t, stages ) );
	const classicFogBlendDomainView_t *view =
		R_ClassicFogBlendDomain_FindView( viewDef );
	if ( view == NULL ) {
		return RB_ClassicFogBlend_GLFail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			RB_ClassicFogBlend_GLFailureDetail(
				RB_CLASSIC_FOG_BLEND_GL_REJECT_VIEW ) );
	}
	if ( view->backendOutcome[CLASSIC_FOG_BLEND_BACKEND_GL]
			== CLASSIC_FOG_BLEND_BACKEND_FALLBACK ) {
		return false;
	}
	if ( !view->ready ) {
		return RB_ClassicFogBlend_GLFail( viewDef,
			view->failure != CLASSIC_FOG_BLEND_FAILURE_NONE
				? view->failure : CLASSIC_FOG_BLEND_FAILURE_BACKEND_NOT_READY,
			view->failureDetail );
	}
	int failureDetail = 0;
	if ( !RB_ClassicFogBlend_GLPreflight(
			viewDef, *view, failureDetail ) ) {
		return RB_ClassicFogBlend_GLFail( viewDef,
			CLASSIC_FOG_BLEND_FAILURE_BACKEND_REJECTED, failureDetail );
	}
	return true;
}

static bool RB_ClassicFogBlend_GLDrawPreparedView( const viewDef_t *viewDef, bool recordOwnership,
		GLuint vertexProgram = 0, GLint mvpLocation = -1, GLint fogLocation = -1 ) {
	rbClassicFogBlendGLPreparedView_t &prepared =
		rbClassicFogBlendGLPreparedView;
	if ( !prepared.ready || prepared.view == NULL
			|| prepared.viewDef != viewDef || prepared.view->viewDef != viewDef
			|| prepared.hash != prepared.view->hash ) {
		common->Warning( "RB_ClassicFogBlend_DrawOwnedView: committed view lost its prepared transaction" );
		return false;
	}
	// No operation below this line may return to RB_STD_FogAllLights. All
	// fallible caches, resources, state mappings, and exact ranges are sealed.
	prepared.committed = true;
	RB_LogComment( "---------- RB_ClassicFogBlend_DrawOwnedView ----------\n" );
	if ( glConfig.GLSLProgramAvailable ) {
		glUseProgramObjectARB( vertexProgram );
	}
	if ( glConfig.ARBVertexProgramAvailable ) {
		glDisable( GL_VERTEX_PROGRAM_ARB );
	}
	if ( glConfig.ARBFragmentProgramAvailable ) {
		glDisable( GL_FRAGMENT_PROGRAM_ARB );
	}
	glEnable( GL_DEPTH_TEST );
	glEnable( GL_BLEND );
	glBlendEquation( GL_FUNC_ADD );
	glDisable( GL_STENCIL_TEST );
	glDisableClientState( GL_COLOR_ARRAY );
	glEnableClientState( GL_VERTEX_ARRAY );

	int fogReceiverDraws = 0;
	int fogFrustumDraws = 0;
	int blendDraws = 0;
	for ( int primitiveIndex = 0;
			primitiveIndex < prepared.drawablePrimitiveCount;
			++primitiveIndex ) {
		const rbClassicFogBlendGLPreparedPrimitive_t &draw =
			prepared.primitives[primitiveIndex];
		const classicFogBlendDomainPrimitive_t &primitive = *draw.primitive;
		const classicFogBlendDomainLightStage_t &stage = *draw.stage->stage;
		glLoadMatrixf( primitive.modelViewMatrix );
		if ( vertexProgram != 0 ) {
			// Use the same invariant P * (MV * v) GLSL transform as the modern
			// depth producer (GL_PROJECTION and GL_MODELVIEW are loaded above).
			if ( mvpLocation >= 0 ) {
				float mvp[16];
				myGlMultMatrix( primitive.modelViewMatrix, viewDef->projectionMatrix, mvp );
				glUniformMatrix4fv( mvpLocation, 1, GL_FALSE, mvp );
			}
			glUniform1i( fogLocation, primitive.kind != CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ? 1 : 0 );
		}
		if ( prepared.view->useScissor ) {
			backEnd.currentScissor.x1 = primitive.scissorX1;
			backEnd.currentScissor.y1 = primitive.scissorY1;
			backEnd.currentScissor.x2 = primitive.scissorX2;
			backEnd.currentScissor.y2 = primitive.scissorY2;
			glScissor( viewDef->viewport.x1 + primitive.scissorX1,
				viewDef->viewport.y1 + primitive.scissorY1,
				primitive.scissorX2 + 1 - primitive.scissorX1,
				primitive.scissorY2 + 1 - primitive.scissorY1 );
		}
		idDrawVert *ambientVertices = static_cast<idDrawVert *>(
			vertexCache.Position( draw.geometry->ambientCache ) );
		glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ),
			RB_DrawVertAttributePointer( ambientVertices,
				offsetof( idDrawVert, xyz ) ) );
		GL_State( draw.stateBits );
		GL_Cull( draw.cullType );
		if ( stage.alphaTestEnabled ) {
			glEnable( GL_ALPHA_TEST );
			glAlphaFunc( draw.alphaFunction, stage.alphaTestValue );
		} else {
			glDisable( GL_ALPHA_TEST );
		}
		if ( primitive.kind == CLASSIC_FOG_BLEND_PRIMITIVE_BLEND_RECEIVER ) {
			RB_ClassicFogBlend_GLPrepareBlend( draw );
			blendDraws++;
		} else {
			RB_ClassicFogBlend_GLPrepareFog( draw );
			if ( primitive.kind
					== CLASSIC_FOG_BLEND_PRIMITIVE_FOG_FRUSTUM_CAP ) {
				fogFrustumDraws++;
			} else {
				fogReceiverDraws++;
			}
		}
		RB_DrawElementsWithCounters( draw.geometry );
	}

	for ( int unit = 1; unit >= 0; --unit ) {
		RB_ClassicFogBlend_GLDisableTexgen( unit );
		glMatrixMode( GL_TEXTURE );
		glLoadIdentity();
		glMatrixMode( GL_MODELVIEW );
		globalImages->BindNull();
	}
	GL_SelectTexture( 0 );
	glDisable( GL_ALPHA_TEST );
	glDisableClientState( GL_COLOR_ARRAY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	glBlendEquation( GL_FUNC_ADD );
	GL_Cull( CT_FRONT_SIDED );
	glEnable( GL_STENCIL_TEST );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	const bool coverageRecorded = !recordOwnership || R_ClassicFogBlendDomain_RecordOwned(
		viewDef, CLASSIC_FOG_BLEND_BACKEND_GL,
		fogReceiverDraws, fogFrustumDraws, blendDraws,
		prepared.noopPrimitives, prepared.noopStages, prepared.noopLights );
	if ( !coverageRecorded ) {
		common->Warning( "RB_ClassicFogBlend_DrawOwnedView: GL ownership coverage rejected after committed draw (lights=%d stages=%d primitives=%d fogReceivers=%d fogCaps=%d blend=%d noopPrimitives=%d noopStages=%d noopLights=%d hash=%llu)",
			prepared.lightCount, prepared.stageCount, prepared.primitiveCount,
			fogReceiverDraws, fogFrustumDraws, blendDraws,
			prepared.noopPrimitives, prepared.noopStages, prepared.noopLights,
			static_cast<unsigned long long>( prepared.hash ) );
	}
	return coverageRecorded;
}

void RB_ClassicFogBlend_DrawOwnedView( const viewDef_t *viewDef ) {
	RB_ClassicFogBlend_GLDrawPreparedView( viewDef, true );
}

bool RB_ClassicFogBlend_PreflightLinearView( const viewDef_t *viewDef ) {
	// The modern executor owns the target and its depth attachment. Validate
	// the same sealed geometry/stage transaction without treating a previous
	// frame's legacy target pointer as the target of this offscreen pass.
	const classicFogBlendDomainView_t *view = R_ClassicFogBlendDomain_FindView( viewDef );
	int failureDetail = 0;
	return view != NULL && view->ready
		&& RB_ClassicFogBlend_GLPreflight( viewDef, *view, failureDetail, true );
}

bool RB_ClassicFogBlend_DrawLinearView( const viewDef_t *viewDef, GLuint vertexProgram, GLint mvpLocation, GLint fogLocation ) {
	const viewDef_t *savedView = backEnd.viewDef;
	backEnd.viewDef = viewDef;
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	// This is still an offscreen candidate. Do not commit the shared native
	// owner's coverage: a later modern failure must retain atomic rollback.
	const bool submitted = RB_ClassicFogBlend_GLDrawPreparedView( viewDef, false, vertexProgram, mvpLocation, fogLocation );
	glUseProgramObjectARB( 0 );
	backEnd.viewDef = savedView;
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	return submitted;
}

//=========================================================================================

/*
==================
RB_STD_LightScale

Perform extra blending passes to multiply the entire buffer by
a floating point value
==================
*/
void RB_STD_LightScale( void ) {
	float	v, f;

	if ( backEnd.overBright == 1.0f ) {
		return;
	}

	if ( r_skipLightScale.GetBool() ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_LightScale ----------\n" );

	// the scissor may be smaller than the viewport for subviews
	if ( r_useScissor.GetBool() ) {
		glScissor( backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1, 
			backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1, 
			backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
			backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
		backEnd.currentScissor = backEnd.viewDef->scissor;
	}

	// full screen blends
	glLoadIdentity();
	glMatrixMode( GL_PROJECTION );
	glPushMatrix();
	glLoadIdentity(); 
    glOrtho( 0, 1, 0, 1, -1, 1 );

	GL_State( GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_SRC_COLOR );
	GL_Cull( CT_TWO_SIDED );	// so mirror views also get it
	globalImages->BindNull();
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );

	v = 1;
	while ( idMath::Fabs( v - backEnd.overBright ) > 0.01 ) {	// a little extra slop
		f = backEnd.overBright / v;
		f /= 2;
		if ( f > 1 ) {
			f = 1;
		}
		glColor3f( f, f, f );
		v = v * f * 2;

		glBegin( GL_QUADS );
		glVertex2f( 0,0 );	
		glVertex2f( 0,1 );
		glVertex2f( 1,1 );	
		glVertex2f( 1,0 );	
		glEnd();
	}


	glPopMatrix();
	glEnable( GL_DEPTH_TEST );
	glMatrixMode( GL_MODELVIEW );
	GL_Cull( CT_FRONT_SIDED );
}

/*
==================
RB_STD_ForceAmbient

While the ARB2 interaction programs are unusable, nothing lights the scene, so
it is lifted toward a minimum brightness floor to stay playable. The Ambient
Light setting (r_forceAmbient) is no longer drawn here: it is a real ambient
light added by the front end (idRenderWorldLocal::UpdateForcedAmbientLight),
which keeps surfaces textured where this blend washed them toward white.
==================
*/
static float RB_STD_ForceAmbientValue( void ) {
	const bool useSimpleInteraction = !r_testARBProgram.GetBool() &&
		( r_useSimpleInteraction.GetBool() || glConfig.preferSimpleInteraction );
	const GLuint interactionVertexProgram = r_testARBProgram.GetBool() ? VPROG_TEST : ( useSimpleInteraction ? VPROG_SIMPLE_INTERACTION : VPROG_INTERACTION );
	const GLuint interactionFragmentProgram = r_testARBProgram.GetBool() ? FPROG_TEST : ( useSimpleInteraction ? FPROG_SIMPLE_INTERACTION : FPROG_INTERACTION );
	const bool interactionRescueActive =
		tr.backEndRenderer == BE_ARB2 &&
		( glConfig.disableARB2Interactions ||
			!R_IsARBProgramValid( GL_VERTEX_PROGRAM_ARB, interactionVertexProgram ) ||
			!R_IsARBProgramValid( GL_FRAGMENT_PROGRAM_ARB, interactionFragmentProgram ) );
	return interactionRescueActive ? 0.20f : 0.0f;
}

static void RB_STD_ForceAmbient( void ) {
	const float ambient = RB_STD_ForceAmbientValue();
	if ( ambient <= 0.0f || !backEnd.viewDef->viewEntitys ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_ForceAmbient ----------\n" );

	// the scissor may be smaller than the viewport for subviews
	if ( r_useScissor.GetBool() ) {
		glScissor( backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
			backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
			backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
			backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
		backEnd.currentScissor = backEnd.viewDef->scissor;
	}

	glLoadIdentity();
	glMatrixMode( GL_PROJECTION );
	glPushMatrix();
	glLoadIdentity();
	glOrtho( 0, 1, 0, 1, -1, 1 );

	// This blend computes: dst = dst + ambient * ( 1 - dst ).
	GL_State( GLS_SRCBLEND_ONE_MINUS_DST_COLOR | GLS_DSTBLEND_ONE );
	GL_Cull( CT_TWO_SIDED );
	globalImages->BindNull();
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
	glColor3f( ambient, ambient, ambient );

	glBegin( GL_QUADS );
	glVertex2f( 0, 0 );
	glVertex2f( 0, 1 );
	glVertex2f( 1, 1 );
	glVertex2f( 1, 0 );
	glEnd();

	glColor3f( 1.0f, 1.0f, 1.0f );
	glPopMatrix();
	glEnable( GL_DEPTH_TEST );
	glMatrixMode( GL_MODELVIEW );
	GL_Cull( CT_FRONT_SIDED );
}

static void RB_LightGridModelMatrixRows( const float modelMatrix[16], float row0[4], float row1[4], float row2[4] ) {
	row0[0] = modelMatrix[0];
	row0[1] = modelMatrix[4];
	row0[2] = modelMatrix[8];
	row0[3] = modelMatrix[12];

	row1[0] = modelMatrix[1];
	row1[1] = modelMatrix[5];
	row1[2] = modelMatrix[9];
	row1[3] = modelMatrix[13];

	row2[0] = modelMatrix[2];
	row2[1] = modelMatrix[6];
	row2[2] = modelMatrix[10];
	row2[3] = modelMatrix[14];
}

static void RB_LightGridVertexColorParams( const stageVertexColor_t vertexColor, float params[2] ) {
	params[0] = 0.0f;
	params[1] = 1.0f;

	if ( vertexColor == SVC_MODULATE ) {
		params[0] = 1.0f;
		params[1] = 0.0f;
	} else if ( vertexColor == SVC_INVERSE_MODULATE ) {
		params[0] = -1.0f;
		params[1] = 1.0f;
	}
}

static bool RB_LightGridUsesReceiverOnlySubmission( const int debugMode ) {
	return debugMode == 0 ||
		debugMode == 1 ||
		debugMode == 2 ||
		debugMode == 3 ||
		debugMode == 5 ||
		debugMode == 6 ||
		debugMode == 7;
}

struct rbLightGridPortalBlend_t {
	const LightGrid *	neighborLightGrid;
	idPlane				portalPlane;
	idBounds			portalBounds;
	float				blendDistance;
};

static bool RB_LightGridIsUsable( const LightGrid &candidate ) {
	return candidate.IsUsable();
}

static bool RB_LightGridMaterialHasActiveColorMaskStage( const idMaterial *shader, const float *regs ) {
	if ( shader == NULL ) {
		return false;
	}

	const int stageCount = shader->GetNumStages();
	for ( int stageIndex = 0; stageIndex < stageCount; stageIndex++ ) {
		const shaderStage_t *stage = shader->GetStage( stageIndex );
		if ( stage != NULL &&
			( regs == NULL || regs[stage->conditionRegister] != 0.0f ) &&
			( stage->drawStateBits & GLS_COLORMASK ) != 0 ) {
			return true;
		}
	}

	return false;
}

static bool RB_SurfaceCanReceiveLightGrid( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->material == NULL || surf->space == NULL || surf->geo == NULL ) {
		return false;
	}
	if ( !surf->material->IsDrawn() || !surf->material->ReceivesLighting() || surf->material->GetSort() != SS_OPAQUE ) {
		return false;
	}
	if ( surf->material->IsPortalSky() || surf->material->Coverage() == MC_TRANSLUCENT ) {
		return false;
	}
	if ( surf->decalColorCache != NULL || surf->material->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		return false;
	}
	// First-person scope/glass surfaces can use color-mask stages to author
	// alpha/display behavior. The additive indirect pass cannot preserve those
	// masks, so let the weapon's regular material and GUI light own them.
	if ( surf->space->weaponDepthHack && RB_LightGridMaterialHasActiveColorMaskStage( surf->material, surf->shaderRegisters ) ) {
		return false;
	}
	return true;
}

static const LightGrid *RB_CurrentViewLightGrid( void );

static bool RB_SurfaceHasLightGrid( const drawSurf_t *surf, const LightGrid *&lightGrid ) {
	lightGrid = NULL;

	if ( surf == NULL ) {
		return false;
	}
	// Keep the indirect light-grid pass on stable world/entity receivers only.
	// Shot-created decals and depth-hacked weapon/effect surfaces use different
	// color/depth paths and can leave this pass binding invalid state after fire.
	if ( !RB_SurfaceCanReceiveLightGrid( surf ) ) {
		return false;
	}
	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
		return false;
	}

	if ( surf->area == NULL ) {
		return false;
	}

	const LightGrid &candidate = surf->area->lightGrid;
	if ( !RB_LightGridIsUsable( candidate ) ) {
		return false;
	}

	lightGrid = &candidate;
	return true;
}

static int RB_CurrentViewLightGridArea( idRenderWorldLocal *world ) {
	if ( world == NULL || backEnd.viewDef == NULL ) {
		return -1;
	}

	int areaNum = backEnd.viewDef->areaNum;
	if ( areaNum < 0 || areaNum >= world->numPortalAreas ) {
		areaNum = world->PointInArea( backEnd.viewDef->initialViewAreaOrigin );
	}
	if ( areaNum < 0 || areaNum >= world->numPortalAreas ) {
		areaNum = world->PointInArea( backEnd.viewDef->renderView.vieworg );
	}
	if ( areaNum < 0 || areaNum >= world->numPortalAreas ) {
		return -1;
	}

	return areaNum;
}

static const LightGrid *RB_CurrentViewLightGrid( void ) {
	if ( backEnd.viewDef == NULL || backEnd.viewDef->renderWorld == NULL ) {
		return NULL;
	}

	idRenderWorldLocal *world = backEnd.viewDef->renderWorld;
	const int areaNum = RB_CurrentViewLightGridArea( world );
	if ( areaNum < 0 ) {
		return NULL;
	}

	const LightGrid &candidate = world->portalAreas[ areaNum ].lightGrid;
	if ( !RB_LightGridIsUsable( candidate ) ) {
		return NULL;
	}

	return &candidate;
}

static bool RB_LightGridSurfaceWorldBounds( const drawSurf_t *surf, idBounds &worldBounds ) {
	if ( surf == NULL || surf->space == NULL || surf->geo == NULL || surf->geo->bounds.IsCleared() ) {
		return false;
	}

	idVec3 localPoints[8];
	surf->geo->bounds.ToPoints( localPoints );
	worldBounds.Clear();
	for ( int i = 0; i < 8; i++ ) {
		idVec3 worldPoint;
		R_LocalPointToGlobal( surf->space->modelMatrix, localPoints[i], worldPoint );
		worldBounds.AddPoint( worldPoint );
	}

	return !worldBounds.IsCleared();
}

static bool RB_SurfaceHasLightGridPortalBlend( const drawSurf_t *surf, rbLightGridPortalBlend_t &blend ) {
	blend.neighborLightGrid = NULL;
	blend.blendDistance = 0.0f;
	blend.portalPlane.Zero();
	blend.portalBounds.Clear();

	if ( surf == NULL || surf->area == NULL || backEnd.viewDef == NULL || backEnd.viewDef->renderWorld == NULL ) {
		return false;
	}

	const float blendDistance = r_lightGridPortalBlend.GetFloat();
	if ( blendDistance <= 0.0f ) {
		return false;
	}

	idBounds surfaceBounds;
	if ( !RB_LightGridSurfaceWorldBounds( surf, surfaceBounds ) ) {
		return false;
	}

	idRenderWorldLocal *world = backEnd.viewDef->renderWorld;
	float bestWeight = 0.0f;
	for ( const portal_t *portal = surf->area->portals; portal != NULL; portal = portal->next ) {
		if ( portal->w == NULL || portal->w->GetNumPoints() < 3 ) {
			continue;
		}
		if ( portal->doublePortal != NULL && ( portal->doublePortal->blockingBits & PS_BLOCK_VIEW ) ) {
			continue;
		}
		if ( portal->intoArea < 0 || portal->intoArea >= world->numPortalAreas ) {
			continue;
		}
		portalArea_t &neighborArea = world->portalAreas[ portal->intoArea ];
		const bool neighborVisible = backEnd.viewDef->visibleAreas != NULL
			? backEnd.viewDef->visibleAreas[ portal->intoArea ]
			: ( neighborArea.viewCount == tr.viewCount );
		if ( !neighborVisible ) {
			continue;
		}
		if ( backEnd.viewDef->connectedAreas != NULL && !backEnd.viewDef->connectedAreas[ portal->intoArea ] ) {
			continue;
		}
		if ( !RB_LightGridIsUsable( neighborArea.lightGrid ) ) {
			continue;
		}

		idBounds portalBounds;
		portal->w->GetBounds( portalBounds );
		portalBounds.ExpandSelf( blendDistance );
		if ( !surfaceBounds.IntersectsBounds( portalBounds ) ) {
			continue;
		}

		const float planeDistance = idMath::Fabs( surfaceBounds.PlaneDistance( portal->plane ) );
		if ( planeDistance > blendDistance ) {
			continue;
		}

		const float weight = 1.0f - idMath::ClampFloat( 0.0f, 1.0f, planeDistance / blendDistance );
		if ( weight <= bestWeight ) {
			continue;
		}

		bestWeight = weight;
		blend.neighborLightGrid = &neighborArea.lightGrid;
		blend.portalPlane = portal->plane;
		blend.portalBounds = portalBounds;
		blend.blendDistance = blendDistance;
	}

	return blend.neighborLightGrid != NULL;
}

static bool RB_LightGridSurfaceNearBlendingPortal( const drawSurf_t *surf, const viewDef_t *viewDef ) {
	const float blendDistance = r_lightGridPortalBlend.GetFloat();
	if ( blendDistance <= 0.0f || surf == NULL || surf->area == NULL ) {
		return false;
	}

	idBounds surfaceBounds;
	if ( !RB_LightGridSurfaceWorldBounds( surf, surfaceBounds ) ) {
		// cannot bound the surface, so the blend cannot be ruled out
		return true;
	}

	// Deliberately omits RB_SurfaceHasLightGridPortalBlend's viewCount and
	// connectedAreas tests: those are per-view, and this query has to answer
	// for a packet before any view is current.  Dropping them only widens the
	// result, so a surface flagged here may not blend in every view, but a
	// surface cleared here never blends in any of them.
	idRenderWorldLocal *world = viewDef != NULL ? viewDef->renderWorld : NULL;
	for ( const portal_t *portal = surf->area->portals; portal != NULL; portal = portal->next ) {
		if ( portal->w == NULL || portal->w->GetNumPoints() < 3 ) {
			continue;
		}
		if ( portal->doublePortal != NULL && ( portal->doublePortal->blockingBits & PS_BLOCK_VIEW ) ) {
			continue;
		}
		if ( world != NULL ) {
			if ( portal->intoArea < 0 || portal->intoArea >= world->numPortalAreas ) {
				continue;
			}
			if ( !RB_LightGridIsUsable( world->portalAreas[ portal->intoArea ].lightGrid ) ) {
				continue;
			}
		}

		idBounds portalBounds;
		portal->w->GetBounds( portalBounds );
		portalBounds.ExpandSelf( blendDistance );
		if ( !surfaceBounds.IntersectsBounds( portalBounds ) ) {
			continue;
		}
		if ( idMath::Fabs( surfaceBounds.PlaneDistance( portal->plane ) ) > blendDistance ) {
			continue;
		}
		return true;
	}

	return false;
}

/*
==================
RB_LightGridSurfaceModernRepresentable

Ownership query for the modern renderer: can the modern light-grid pipeline
represent this surface's indirect contribution at all, or must the ARB2 bridge
keep it?

This answers representability only - whether the modern shading would *match*
ARB2 is the separate parity-contract question owned by ModernGLExecutor.  It is
deliberately free of per-view state so the executor can call it while
classifying packets, before the backend has established a current view.
==================
*/
bool RB_LightGridSurfaceModernRepresentable( const drawSurf_t *surf, const viewDef_t *viewDef, const char **reason ) {
	const char *blockReason = NULL;
	const LightGrid *lightGrid = NULL;

	if ( !RB_SurfaceHasLightGrid( surf, lightGrid ) || lightGrid == NULL ) {
		blockReason = "no-area-light-grid";
	} else if ( lightGrid->irradianceImage == NULL || lightGrid->visibilityImage == NULL || lightGrid->probeImage == NULL ) {
		blockReason = "light-grid-atlas-missing";
	} else if ( RB_LightGridSurfaceNearBlendingPortal( surf, viewDef ) ) {
		// Portal blending resubmits the surface once per contributing area grid
		// with complementary weights.  The modern pipeline binds one atlas set
		// per draw and has no multi-grid submission, so these stay legacy.
		blockReason = "portal-blend-multi-grid";
	}

	if ( reason != NULL ) {
		*reason = blockReason;
	}
	return blockReason == NULL;
}

bool RB_PrepareModernLightGrid( const drawSurf_t *surf, const viewDef_t *viewDef, const LightGrid *&grid ) {
	grid = NULL;
	if ( surf == NULL || surf->material == NULL || surf->space == NULL || surf->geo == NULL
			|| viewDef == NULL || viewDef->renderWorld == NULL ) { return false; }
	// The packet inventory is deliberately broader than the native receiver
	// loop (it includes translucent albedo). Preserve that loop's exclusions.
	if ( !RB_SurfaceCanReceiveLightGrid( surf ) ) { return true; }
	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) { return false; }
	if ( !RB_SurfaceHasLightGrid( surf, grid ) ) { return true; }
	if ( RB_LightGridSurfaceNearBlendingPortal( surf, viewDef )
			|| !viewDef->renderWorld->EnsureLightGridAreaImages( grid->area ) ) { return false; }
	idImage *images[] = { grid->irradianceImage, grid->visibilityImage, grid->probeImage };
	for ( int i = 0; i < 3; ++i ) {
		if ( images[i] == NULL ) { return false; }
		if ( !images[i]->IsLoaded() ) { images[i]->ActuallyLoadImage( true ); }
		if ( !images[i]->IsLoaded() || images[i]->IsDefaulted() || images[i]->GetOpts().textureType != TT_2D
				|| images[i]->GetOpts().width <= 0 || images[i]->GetOpts().height <= 0 ) { return false; }
		images[i]->SetSamplerState( TF_LINEAR, TR_CLAMP );
	}
	const int cellsX = grid->lightGridBounds[0] * grid->lightGridBounds[2];
	const int cellsY = grid->lightGridBounds[1];
	return grid->lightGridBounds[0] > 0 && grid->lightGridBounds[2] > 0 && cellsY > 0
		&& grid->imageSingleProbeSize > grid->imageBorderSize && grid->imageBorderSize >= 0
		&& images[0]->GetOpts().width == cellsX * grid->imageSingleProbeSize
		&& images[0]->GetOpts().height == cellsY * grid->imageSingleProbeSize
		&& images[1]->GetOpts().width == images[0]->GetOpts().width
		&& images[1]->GetOpts().height == images[0]->GetOpts().height
		&& images[2]->GetOpts().width == cellsX && images[2]->GetOpts().height == cellsY;
}

static bool RB_SurfaceHasViewWeaponLightGrid( const drawSurf_t *surf, const LightGrid *&lightGrid ) {
	lightGrid = NULL;

	if ( !RB_SurfaceCanReceiveLightGrid( surf ) ) {
		return false;
	}
	if ( !surf->space->weaponDepthHack ) {
		return false;
	}

	const LightGrid *candidate = RB_CurrentViewLightGrid();
	if ( candidate == NULL ) {
		return false;
	}

	lightGrid = candidate;
	return true;
}

static const int LIGHTGRID_RESIDENCY_UNTOUCHED = -0x40000000;

static idRenderWorldLocal *rbLightGridResidencyWorld = NULL;
static idList<int> rbLightGridResidencyLastTouched;
static int rbLightGridResidencyFrame = 0;

static void RB_EnsureLightGridResidencyState( idRenderWorldLocal *world ) {
	if ( rbLightGridResidencyWorld == world && rbLightGridResidencyLastTouched.Num() == world->numPortalAreas ) {
		return;
	}

	rbLightGridResidencyWorld = world;
	rbLightGridResidencyLastTouched.SetNum( world->numPortalAreas );
	for ( int areaIndex = 0; areaIndex < rbLightGridResidencyLastTouched.Num(); areaIndex++ ) {
		rbLightGridResidencyLastTouched[areaIndex] = LIGHTGRID_RESIDENCY_UNTOUCHED;
	}
}

static void RB_LoadLightGridResidencyImage( idImage *image ) {
	if ( image != NULL && !image->IsLoaded() ) {
		image->ActuallyLoadImage( true );
	}
}

static void RB_LoadLightGridResidencyImages( LightGrid &lightGrid ) {
	RB_LoadLightGridResidencyImage( lightGrid.irradianceImage );
	RB_LoadLightGridResidencyImage( lightGrid.visibilityImage );
	RB_LoadLightGridResidencyImage( lightGrid.probeImage );
}

static void RB_PurgeLightGridResidencyImage( idImage *image ) {
	if ( image != NULL && image->IsLoaded() ) {
		image->PurgeImage();
	}
}

static void RB_PurgeLightGridResidencyImages( LightGrid &lightGrid ) {
	RB_PurgeLightGridResidencyImage( lightGrid.irradianceImage );
	RB_PurgeLightGridResidencyImage( lightGrid.visibilityImage );
	RB_PurgeLightGridResidencyImage( lightGrid.probeImage );
}

static void RB_TouchLightGridResidencyArea( idRenderWorldLocal *world, int areaIndex, int frameIndex ) {
	if ( areaIndex < 0 || areaIndex >= world->numPortalAreas ) {
		return;
	}

	if ( rbLightGridResidencyLastTouched[areaIndex] == frameIndex ) {
		return;
	}

	LightGrid &lightGrid = world->portalAreas[areaIndex].lightGrid;
	if ( !RB_LightGridIsUsable( lightGrid ) ) {
		return;
	}

	rbLightGridResidencyLastTouched[areaIndex] = frameIndex;
	if ( !world->EnsureLightGridAreaImages( areaIndex ) ) {
		return;
	}
	RB_LoadLightGridResidencyImages( lightGrid );
}

static void RB_TouchLightGridResidencyAreaAndNeighbors( idRenderWorldLocal *world, int areaIndex, int frameIndex ) {
	if ( areaIndex < 0 || areaIndex >= world->numPortalAreas ) {
		return;
	}

	RB_TouchLightGridResidencyArea( world, areaIndex, frameIndex );

	for ( const portal_t *portal = world->portalAreas[areaIndex].portals; portal != NULL; portal = portal->next ) {
		if ( portal->doublePortal != NULL && ( portal->doublePortal->blockingBits & PS_BLOCK_VIEW ) ) {
			continue;
		}
		if ( portal->intoArea < 0 || portal->intoArea >= world->numPortalAreas ) {
			continue;
		}
		if ( backEnd.viewDef != NULL && backEnd.viewDef->connectedAreas != NULL && !backEnd.viewDef->connectedAreas[ portal->intoArea ] ) {
			continue;
		}

		RB_TouchLightGridResidencyArea( world, portal->intoArea, frameIndex );
	}
}

static void RB_TouchLightGridResidencyReference( idRenderWorldLocal *world, const LightGrid *lightGrid, int frameIndex ) {
	if ( lightGrid == NULL ) {
		return;
	}
	RB_TouchLightGridResidencyArea( world, lightGrid->area, frameIndex );
}

static void RB_TouchLightGridResidencyDrawSurfs( idRenderWorldLocal *world, int frameIndex ) {
	if ( backEnd.viewDef == NULL || backEnd.viewDef->drawSurfs == NULL ) {
		return;
	}

	for ( int i = 0; i < backEnd.viewDef->numDrawSurfs; i++ ) {
		drawSurf_t *surf = backEnd.viewDef->drawSurfs[i];
		if ( surf == NULL || surf->material == NULL ) {
			continue;
		}
		if ( surf->material->GetSort() >= SS_POST_PROCESS || surf->material->SuppressInSubview() ) {
			continue;
		}

		const LightGrid *lightGrid = NULL;
		if ( RB_SurfaceHasLightGrid( surf, lightGrid ) ) {
			RB_TouchLightGridResidencyReference( world, lightGrid, frameIndex );
		}
		if ( RB_SurfaceHasViewWeaponLightGrid( surf, lightGrid ) ) {
			RB_TouchLightGridResidencyReference( world, lightGrid, frameIndex );

			rbLightGridPortalBlend_t portalBlend;
			if ( RB_SurfaceHasLightGridPortalBlend( surf, portalBlend ) ) {
				RB_TouchLightGridResidencyReference( world, portalBlend.neighborLightGrid, frameIndex );
			}
		}
	}
}

static void RB_UpdateLightGridImageResidency( idRenderWorldLocal *world ) {
	if ( world == NULL || world->portalAreas == NULL ) {
		return;
	}

	RB_EnsureLightGridResidencyState( world );

	const int frameIndex = ++rbLightGridResidencyFrame;
	const bool *visibleAreas = backEnd.viewDef != NULL ? backEnd.viewDef->visibleAreas : NULL;
	for ( int areaIndex = 0; areaIndex < world->numPortalAreas; areaIndex++ ) {
		const bool areaVisible = visibleAreas != NULL
			? visibleAreas[areaIndex]
			: ( world->portalAreas[areaIndex].viewCount == tr.viewCount );
		if ( !areaVisible ) {
			continue;
		}
		RB_TouchLightGridResidencyAreaAndNeighbors( world, areaIndex, frameIndex );
	}

	const int viewArea = RB_CurrentViewLightGridArea( world );
	RB_TouchLightGridResidencyAreaAndNeighbors( world, viewArea, frameIndex );
	RB_TouchLightGridResidencyDrawSurfs( world, frameIndex );

	const int residencyFrames = r_lightGridResidencyFrames.GetInteger();
	if ( residencyFrames <= 0 ) {
		return;
	}
	for ( int areaIndex = 0; areaIndex < world->numPortalAreas; areaIndex++ ) {
		portalArea_t &area = world->portalAreas[ areaIndex ];
		const int lastTouchedFrame = rbLightGridResidencyLastTouched[areaIndex];
		if ( lastTouchedFrame != LIGHTGRID_RESIDENCY_UNTOUCHED && frameIndex - lastTouchedFrame <= residencyFrames ) {
			continue;
		}

		RB_PurgeLightGridResidencyImages( area.lightGrid );
	}
}

static void RB_LightGridSetIdentityTextureMatrix( idVec4 matrix[2] ) {
	matrix[0].Set( 1.0f, 0.0f, 0.0f, 0.0f );
	matrix[1].Set( 0.0f, 1.0f, 0.0f, 0.0f );
}

static bool RB_LightGridMaterialStageIsActive( const shaderStage_t *stage, const float *regs ) {
	return stage != NULL && ( regs == NULL || regs[ stage->conditionRegister ] != 0.0f );
}

static int RB_LightGridStageBlendBits( const shaderStage_t *stage ) {
	return stage != NULL ? ( stage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS ) ) : 0;
}

static bool RB_LightGridAmbientStageCanProvideAlbedo( const idMaterial *shader, const shaderStage_t *stage, const float *regs ) {
	if ( shader == NULL || stage == NULL ) {
		return false;
	}
	if ( stage->lighting != SL_AMBIENT || !RB_LightGridMaterialStageIsActive( stage, regs ) ) {
		return false;
	}
	if ( shader->IsPortalSky() || shader->TestMaterialFlag( MF_SKY ) || shader->GetSort() >= SS_FAR ) {
		return false;
	}
	if ( stage->texture.image == NULL || stage->newStage != NULL ) {
		return false;
	}
	if ( stage->texture.texgen != TG_EXPLICIT && stage->texture.texgen != TG_POT_CORRECTION ) {
		return false;
	}
	// A `maskcolor` stage writes only destination alpha for a later
	// GL_DST_ALPHA stage. Its texture is usually makealpha(...), which is
	// white RGB, so taking it as albedo adds a white indirect layer that
	// washes out the surface (the bright MP marine's helmet).
	if ( ( stage->drawStateBits & GLS_COLORMASK ) != 0 ) {
		return false;
	}
	return RB_LightGridStageBlendBits( stage ) == 0;
}

static bool RB_LightGridStageCanProvideAlbedo( const idMaterial *shader, const shaderStage_t *stage, const float *regs ) {
	if ( stage == NULL ) {
		return false;
	}
	if ( stage->lighting == SL_DIFFUSE && RB_LightGridMaterialStageIsActive( stage, regs ) ) {
		return true;
	}
	return RB_LightGridAmbientStageCanProvideAlbedo( shader, stage, regs );
}

static bool RB_LightGridHasActiveAlbedoStage( const idMaterial *shader, const float *regs ) {
	if ( shader == NULL ) {
		return false;
	}

	const int stageCount = shader->GetNumStages();
	for ( int stageIndex = 0; stageIndex < stageCount; stageIndex++ ) {
		const shaderStage_t *stage = shader->GetStage( stageIndex );
		if ( RB_LightGridStageCanProvideAlbedo( shader, stage, regs ) ) {
			return true;
		}
	}

	return false;
}

struct rbLightGridDrawStats_t {
	int nullInput;
	int noAlbedo;
	int cacheFail;
	int emptyGeometry;
	int noIrradiance;
	int ensureFail;
	int defaultIrradiance;
	int badAtlas;
	int stageReject;
	int stageSubmit;
};

struct rbLightGridAlbedoBinding_t {
	const shaderStage_t *stage;
	int stageIndex;
	idImage *image;
	idVec4 matrix[2];
	float color[4];
	float vertexColorParams[2];
};

static void RB_LightGridInitAlbedoBinding( rbLightGridAlbedoBinding_t &binding ) {
	memset( &binding, 0, sizeof( binding ) );
	binding.stage = NULL;
	binding.stageIndex = -1;
	binding.image = globalImages != NULL ? globalImages->whiteImage : NULL;
	RB_LightGridSetIdentityTextureMatrix( binding.matrix );
	binding.color[0] = 0.55f;
	binding.color[1] = 0.55f;
	binding.color[2] = 0.55f;
	binding.color[3] = 1.0f;
	binding.vertexColorParams[0] = 0.0f;
	binding.vertexColorParams[1] = 1.0f;
}

static bool RB_LightGridFindRepresentativeAlbedo( const drawSurf_t *surf, rbLightGridAlbedoBinding_t &binding ) {
	RB_LightGridInitAlbedoBinding( binding );
	const idMaterial *shader = surf != NULL ? surf->material : NULL;
	const float *regs = surf != NULL ? surf->shaderRegisters : NULL;
	if ( shader == NULL || regs == NULL ) {
		return false;
	}

	const int stageCount = shader->GetNumStages();
	for ( int stageIndex = 0; stageIndex < stageCount; stageIndex++ ) {
		const shaderStage_t *stage = shader->GetStage( stageIndex );
		if ( !RB_LightGridStageCanProvideAlbedo( shader, stage, regs ) ) {
			continue;
		}

		idImage *diffuseImage = globalImages->whiteImage;
		idVec4 diffuseMatrix[2];
		float diffuseColor[4];
		R_SetDrawInteraction( stage, regs, &diffuseImage, diffuseMatrix, diffuseColor );
		if ( diffuseImage == NULL ) {
			diffuseImage = globalImages->whiteImage;
		}
		if ( diffuseColor[0] <= 0.0f && diffuseColor[1] <= 0.0f && diffuseColor[2] <= 0.0f ) {
			diffuseColor[0] = 1.0f;
			diffuseColor[1] = 1.0f;
			diffuseColor[2] = 1.0f;
		}

		binding.stage = stage;
		binding.stageIndex = stageIndex;
		binding.image = diffuseImage;
		binding.matrix[0] = diffuseMatrix[0];
		binding.matrix[1] = diffuseMatrix[1];
		binding.color[0] = diffuseColor[0];
		binding.color[1] = diffuseColor[1];
		binding.color[2] = diffuseColor[2];
		binding.color[3] = diffuseColor[3];
		RB_LightGridVertexColorParams( stage->vertexColor, binding.vertexColorParams );
		if ( stage->lighting == SL_DIFFUSE ) {
			idVec4 flatDiffuseParams;
			RB_ApplyFlatDiffuseStage( surf, &binding.image, binding.color, flatDiffuseParams );
		}
		return true;
	}

	return false;
}

static bool RB_STD_DrawLightGridAlbedoStage( const drawSurf_t *surf, const shaderStage_t *albedoStage, int albedoStageIndex, idImage *bumpImage, const idVec4 bumpMatrix[2], const float *regs, const srfTriangles_t *tri, idDrawVert *ac ) {
	if ( albedoStage == NULL || tri == NULL ) {
		return false;
	}

	idImage *diffuseImage = globalImages->whiteImage;
	idVec4 diffuseMatrix[2];
	float diffuseColor[4];
	R_SetDrawInteraction( albedoStage, regs, &diffuseImage, diffuseMatrix, diffuseColor );
	if ( diffuseImage == NULL ) {
		diffuseImage = globalImages->whiteImage;
	}
	if ( bumpImage == NULL || r_skipBump.GetBool() ) {
		bumpImage = globalImages->flatNormalMap;
	}
	if ( diffuseColor[0] <= 0.0f && diffuseColor[1] <= 0.0f && diffuseColor[2] <= 0.0f ) {
		diffuseColor[0] = 1.0f;
		diffuseColor[1] = 1.0f;
		diffuseColor[2] = 1.0f;
	}
	idVec4 flatDiffuseParams;
	flatDiffuseParams.Zero();
	if ( albedoStage->lighting == SL_DIFFUSE ) {
		RB_ApplyFlatDiffuseStage( surf, &diffuseImage, diffuseColor, flatDiffuseParams );
	}

	float vertexColorParams[2];
	RB_LightGridVertexColorParams( albedoStage->vertexColor, vertexColorParams );

	const bool useVertexColorArray = albedoStage->vertexColor != SVC_IGNORE;
	if ( useVertexColorArray ) {
		RB_SetStageVertexColorPointer( surf, albedoStageIndex, ac );
		glEnableClientState( GL_COLOR_ARRAY );
	} else {
		glDisableClientState( GL_COLOR_ARRAY );
		glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	}

	GL_SelectTexture( 0 );
	if ( albedoStage->texture.texgen == TG_POT_CORRECTION && surf->dynamicTexCoords != NULL ) {
		glTexCoordPointer( 2, GL_FLOAT, 0, vertexCache.Position( surf->dynamicTexCoords ) );
	} else {
		glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
	}
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_S], 1, bumpMatrix[0].ToFloatPtr() );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_T], 1, bumpMatrix[1].ToFloatPtr() );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_S], 1, diffuseMatrix[0].ToFloatPtr() );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_T], 1, diffuseMatrix[1].ToFloatPtr() );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_COLOR], 1, diffuseColor );
	glUniform2fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_VERTEX_COLOR_PARAMS], 1, vertexColorParams );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_FLAT_DIFFUSE_PARAMS], 1, flatDiffuseParams.ToFloatPtr() );

	GL_SelectTextureNoClient( 0 );
	bumpImage->Bind();
	GL_SelectTextureNoClient( 1 );
	diffuseImage->Bind();

	RB_DrawElementsWithCounters( tri );
	if ( useVertexColorArray ) {
		glDisableClientState( GL_COLOR_ARRAY );
	}
	return true;
}

static bool RB_STD_DrawLightGridSurface( const drawSurf_t *surf, const LightGrid &lightGrid, const rbLightGridPortalBlend_t *portalBlend = NULL, bool invertPortalBlend = false, rbLightGridDrawStats_t *drawStats = NULL ) {
	const srfTriangles_t *tri = surf->geo;
	const idMaterial *shader = surf->material;
	const float *regs = surf->shaderRegisters;
	const int debugMode = r_lightGridDebug.GetInteger();
	const bool receiverOnlySubmission = RB_LightGridUsesReceiverOnlySubmission( debugMode );
	if ( tri == NULL || shader == NULL || regs == NULL ) {
		if ( drawStats != NULL ) {
			drawStats->nullInput++;
		}
		return false;
	}
	// A native PBR surface takes the grid in its environment pass, as PBR
	// diffuse in place of environment diffuse (draw_pbr.cpp); its classic
	// stages must not add classic grid diffuse on top.
	if ( shader->HasPBR() && RB_GLPBR_SurfaceOwned( surf ) ) {
		return false;
	}
	if ( !receiverOnlySubmission && !RB_LightGridHasActiveAlbedoStage( shader, regs ) ) {
		if ( drawStats != NULL ) {
			drawStats->noAlbedo++;
		}
		return false;
	}
	if ( !RB_EnsurePackedClassicDrawCaches( surf, true, true ) ) {
		if ( drawStats != NULL ) {
			drawStats->cacheFail++;
		}
		return false;
	}

	if ( tri->numIndexes <= 0 || tri->ambientCache == NULL ) {
		if ( drawStats != NULL ) {
			drawStats->emptyGeometry++;
		}
		return false;
	}

	idImage *irradianceImage = lightGrid.irradianceImage;
	if ( irradianceImage == NULL ) {
		if ( drawStats != NULL ) {
			drawStats->noIrradiance++;
		}
		return false;
	}

	if ( backEnd.viewDef != NULL && backEnd.viewDef->renderWorld != NULL ) {
		if ( !backEnd.viewDef->renderWorld->EnsureLightGridAreaImages( lightGrid.area ) ) {
			if ( drawStats != NULL ) {
				drawStats->ensureFail++;
			}
			return false;
		}
	}

	if ( !irradianceImage->IsLoaded() ) {
		irradianceImage->ActuallyLoadImage( true );
	}
	if ( irradianceImage->IsDefaulted() ) {
		if ( drawStats != NULL ) {
			drawStats->defaultIrradiance++;
		}
		return false;
	}

	const int atlasWidth = irradianceImage->GetOpts().width;
	const int atlasHeight = irradianceImage->GetOpts().height;
	if ( atlasWidth <= 0 || atlasHeight <= 0 ) {
		if ( drawStats != NULL ) {
			drawStats->badAtlas++;
		}
		return false;
	}

	idImage *visibilityImage = lightGrid.visibilityImage;
	if ( visibilityImage != NULL ) {
		if ( !visibilityImage->IsLoaded() ) {
			visibilityImage->ActuallyLoadImage( true );
		}
		if ( visibilityImage->IsDefaulted() ) {
			visibilityImage = NULL;
		}
		if ( visibilityImage != NULL && ( visibilityImage->GetOpts().width != atlasWidth || visibilityImage->GetOpts().height != atlasHeight ) ) {
			visibilityImage = NULL;
		}
	}

	idImage *probeImage = lightGrid.probeImage;
	const int probeImageWidth = Max( lightGrid.lightGridBounds[0] * lightGrid.lightGridBounds[2], 1 );
	const int probeImageHeight = Max( lightGrid.lightGridBounds[1], 1 );
	if ( probeImage != NULL ) {
		if ( !probeImage->IsLoaded() ) {
			probeImage->ActuallyLoadImage( true );
		}
		if ( probeImage->IsDefaulted() ) {
			probeImage = NULL;
		}
		if ( probeImage != NULL && ( probeImage->GetOpts().width != probeImageWidth || probeImage->GetOpts().height != probeImageHeight ) ) {
			probeImage = NULL;
		}
	}

	float row0[4];
	float row1[4];
	float row2[4];
	RB_LightGridModelMatrixRows( surf->space->modelMatrix, row0, row1, row2 );

	const float lightGridOrigin[4] = {
		lightGrid.lightGridOrigin[0], lightGrid.lightGridOrigin[1], lightGrid.lightGridOrigin[2], 0.0f
	};
	const float lightGridSize[4] = {
		lightGrid.lightGridSize[0], lightGrid.lightGridSize[1], lightGrid.lightGridSize[2], 0.0f
	};
	const float lightGridBounds[4] = {
		static_cast<float>( lightGrid.lightGridBounds[0] ),
		static_cast<float>( lightGrid.lightGridBounds[1] ),
		static_cast<float>( lightGrid.lightGridBounds[2] ),
		0.0f
	};
	const float atlasInfo[4] = {
		1.0f / static_cast<float>( atlasWidth ),
		1.0f / static_cast<float>( atlasHeight ),
		static_cast<float>( lightGrid.imageSingleProbeSize ),
		static_cast<float>( lightGrid.imageBorderSize )
	};
	const float visibilityInfo[4] = {
		lightGrid.visibilityMaxDistance > 0.0f ? lightGrid.visibilityMaxDistance : 4096.0f,
		3.0f,
		idMath::ClampFloat( 0.0f, 1.0f, r_lightGridVisibilityFloor.GetFloat() ),
		2.0f
	};
	const float probeInfo[4] = {
		lightGrid.relocationMaxDistance > 0.0f ? lightGrid.relocationMaxDistance : 48.0f,
		probeImage != NULL ? 1.0f : 0.0f,
		0.0f,
		0.0f
	};
	const bool usePortalBlend = portalBlend != NULL && portalBlend->blendDistance > 0.0f && !portalBlend->portalBounds.IsCleared();
	const float lightGridIntensity = idMath::ClampFloat( 0.0f, 16.0f, r_lightGridIntensity.GetFloat() );
	const float blendInfo[4] = {
		lightGridIntensity,
		usePortalBlend ? ( invertPortalBlend ? -1.0f : 1.0f ) : 0.0f,
		usePortalBlend ? portalBlend->blendDistance : 0.0f,
		0.0f
	};
	const float portalPlane[4] = {
		usePortalBlend ? portalBlend->portalPlane[0] : 0.0f,
		usePortalBlend ? portalBlend->portalPlane[1] : 0.0f,
		usePortalBlend ? portalBlend->portalPlane[2] : 0.0f,
		usePortalBlend ? portalBlend->portalPlane[3] : 0.0f
	};
	const float portalBoundsMin[4] = {
		usePortalBlend ? portalBlend->portalBounds[0][0] : 0.0f,
		usePortalBlend ? portalBlend->portalBounds[0][1] : 0.0f,
		usePortalBlend ? portalBlend->portalBounds[0][2] : 0.0f,
		0.0f
	};
	const float portalBoundsMax[4] = {
		usePortalBlend ? portalBlend->portalBounds[1][0] : 0.0f,
		usePortalBlend ? portalBlend->portalBounds[1][1] : 0.0f,
		usePortalBlend ? portalBlend->portalBounds[1][2] : 0.0f,
		0.0f
	};
	const float debugInfo[4] = {
		static_cast<float>( r_lightGridDebug.GetInteger() ),
		0.18f,
		0.18f,
		0.18f
	};
	const bool useDepthTextureCompare = debugMode != 3 && RB_LightGridUseDepthTextureCompare();
	const float depthInfo[4] = {
		useDepthTextureCompare ? 1.0f / static_cast<float>( rbLightGridDepthCompareWidth ) : 1.0f,
		useDepthTextureCompare ? 1.0f / static_cast<float>( rbLightGridDepthCompareHeight ) : 1.0f,
		idMath::ClampFloat( 0.0f, 0.1f, r_lightGridDepthTolerance.GetFloat() ),
		useDepthTextureCompare ? 1.0f : 0.0f
	};
	const float depthViewport[4] = {
		backEnd.viewDef != NULL ? static_cast<float>( RB_TileOffsetX() + backEnd.viewDef->viewport.x1 ) : 0.0f,
		backEnd.viewDef != NULL ? static_cast<float>( RB_TileOffsetY() + backEnd.viewDef->viewport.y1 ) : 0.0f,
		0.0f,
		0.0f
	};
	const float colorInfo[4] = {
		idMath::ClampFloat( 0.25f, 4.0f, r_lightGridIrradianceGamma.GetFloat() ),
		idMath::ClampFloat( 0.0f, 16.0f, r_lightGridMaxContribution.GetFloat() ),
		RB_IsSceneRenderTexture( backEnd.renderTexture ) ? 1.0f : 0.0f,
		0.0f
	};
	idVec4 flatDiffuseParams;
	flatDiffuseParams.Zero();

	const bool useAlphaToCoverage = RB_UseAlphaToCoverage( shader );
	if ( useAlphaToCoverage ) {
		glEnable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}

	GL_Cull( shader->GetCullType() );
	if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset() );
	}

	if ( surf->space->weaponDepthHack ) {
		RB_EnterWeaponDepthHack();
	}
	if ( surf->space->modelDepthHack != 0.0f ) {
		RB_EnterModelDepthHack( surf->space->modelDepthHack );
	}

	idDrawVert *ac = (idDrawVert *)vertexCache.Position( tri->ambientCache );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
	glEnableClientState( GL_NORMAL_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );

	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
	GL_SelectTexture( 1 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glTexCoordPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT0_OFFSET ) );
	GL_SelectTexture( 2 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glTexCoordPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, DRAWVERT_TANGENT1_OFFSET ) );
	GL_SelectTexture( 0 );

	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW0], 1, row0 );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW1], 1, row1 );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_MODEL_MATRIX_ROW2], 1, row2 );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_LIGHTGRID_ORIGIN], 1, lightGridOrigin );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_LIGHTGRID_SIZE], 1, lightGridSize );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_LIGHTGRID_BOUNDS], 1, lightGridBounds );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_ATLAS_INFO], 1, atlasInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_VISIBILITY_INFO], 1, visibilityInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_PROBE_INFO], 1, probeInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_BLEND_INFO], 1, blendInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_PORTAL_PLANE], 1, portalPlane );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_PORTAL_BOUNDS_MIN], 1, portalBoundsMin );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_PORTAL_BOUNDS_MAX], 1, portalBoundsMax );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DEBUG_INFO], 1, debugInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DEPTH_INFO], 1, depthInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DEPTH_VIEWPORT], 1, depthViewport );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_COLOR_INFO], 1, colorInfo );
	glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_FLAT_DIFFUSE_PARAMS], 1, flatDiffuseParams.ToFloatPtr() );

	GL_SelectTextureNoClient( 2 );
	irradianceImage->SetSamplerState( TF_LINEAR, TR_CLAMP );
	irradianceImage->Bind();
	GL_SelectTextureNoClient( 3 );
	if ( visibilityImage != NULL ) {
		visibilityImage->SetSamplerState( TF_LINEAR, TR_CLAMP );
		visibilityImage->Bind();
	} else {
		globalImages->whiteImage->Bind();
	}
	GL_SelectTextureNoClient( 4 );
	if ( probeImage != NULL ) {
		probeImage->SetSamplerState( TF_LINEAR, TR_CLAMP );
		probeImage->Bind();
	} else {
		globalImages->blackImage->Bind();
	}
	GL_SelectTextureNoClient( 5 );
	if ( useDepthTextureCompare && globalImages->currentDepthImage != NULL ) {
		globalImages->currentDepthImage->SetSamplerState( TF_NEAREST, TR_CLAMP );
		globalImages->currentDepthImage->Bind();
		glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE, GL_LUMINANCE );
	} else {
		globalImages->whiteImage->Bind();
	}

	if ( receiverOnlySubmission ) {
		idVec4 identityMatrix[2];
		RB_LightGridSetIdentityTextureMatrix( identityMatrix );
		rbLightGridAlbedoBinding_t albedoBinding;
		RB_LightGridFindRepresentativeAlbedo( surf, albedoBinding );
		const bool useVertexColorArray = albedoBinding.stage != NULL && albedoBinding.stage->vertexColor != SVC_IGNORE && albedoBinding.stageIndex >= 0;
		idVec4 representativeFlatDiffuseParams;
		representativeFlatDiffuseParams.Zero();
		if ( albedoBinding.stage != NULL && albedoBinding.stage->lighting == SL_DIFFUSE ) {
			RB_GetFlatDiffuseParams( surf, representativeFlatDiffuseParams );
		}

		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_S], 1, identityMatrix[0].ToFloatPtr() );
		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_BUMP_MATRIX_T], 1, identityMatrix[1].ToFloatPtr() );
		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_S], 1, albedoBinding.matrix[0].ToFloatPtr() );
		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_MATRIX_T], 1, albedoBinding.matrix[1].ToFloatPtr() );
		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DIFFUSE_COLOR], 1, albedoBinding.color );
		glUniform2fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_VERTEX_COLOR_PARAMS], 1, albedoBinding.vertexColorParams );
		glUniform4fvARB( rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_FLAT_DIFFUSE_PARAMS], 1, representativeFlatDiffuseParams.ToFloatPtr() );

		GL_SelectTexture( 0 );
		if ( albedoBinding.stage != NULL && albedoBinding.stage->texture.texgen == TG_POT_CORRECTION && surf->dynamicTexCoords != NULL ) {
			glTexCoordPointer( 2, GL_FLOAT, 0, vertexCache.Position( surf->dynamicTexCoords ) );
		} else {
			glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
		}

		if ( useVertexColorArray ) {
			RB_SetStageVertexColorPointer( surf, albedoBinding.stageIndex, ac );
			glEnableClientState( GL_COLOR_ARRAY );
		} else {
			glDisableClientState( GL_COLOR_ARRAY );
			glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
		}

		GL_SelectTextureNoClient( 0 );
		globalImages->flatNormalMap->Bind();
		GL_SelectTextureNoClient( 1 );
		albedoBinding.image->Bind();

		RB_DrawElementsWithCounters( tri );
		if ( useVertexColorArray ) {
			glDisableClientState( GL_COLOR_ARRAY );
		}

		GL_SelectTextureNoClient( 2 );
		globalImages->BindNull();
		GL_SelectTextureNoClient( 3 );
		globalImages->BindNull();
		GL_SelectTextureNoClient( 4 );
		globalImages->BindNull();
		GL_SelectTextureNoClient( 5 );
		globalImages->BindNull();
		GL_SelectTextureNoClient( 1 );
		globalImages->BindNull();
		GL_SelectTextureNoClient( 0 );
		globalImages->BindNull();

		GL_SelectTexture( 2 );
		glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		GL_SelectTexture( 1 );
		glDisableClientState( GL_TEXTURE_COORD_ARRAY );
		GL_SelectTexture( 0 );
		glDisableClientState( GL_COLOR_ARRAY );
		glDisableClientState( GL_NORMAL_ARRAY );

		if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
			RB_LeaveDepthHack();
		}
		if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
			glDisable( GL_POLYGON_OFFSET_FILL );
		}
		if ( useAlphaToCoverage ) {
			glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
		}

		if ( drawStats != NULL ) {
			drawStats->stageSubmit++;
		}
		return true;
	}

	idImage *currentBumpImage = globalImages->flatNormalMap;
	idVec4 currentBumpMatrix[2];
	RB_LightGridSetIdentityTextureMatrix( currentBumpMatrix );
	bool submitted = false;
	int stageRejects = 0;
	int stageSubmits = 0;
	const int stageCount = shader->GetNumStages();
	for ( int stageIndex = 0; stageIndex < stageCount; stageIndex++ ) {
		const shaderStage_t *stage = shader->GetStage( stageIndex );
		if ( stage->lighting == SL_BUMP ) {
			if ( !r_skipBump.GetBool() && RB_LightGridMaterialStageIsActive( stage, regs ) ) {
				R_SetDrawInteraction( stage, regs, &currentBumpImage, currentBumpMatrix, NULL );
				if ( currentBumpImage == NULL ) {
					currentBumpImage = globalImages->flatNormalMap;
				}
			}
			continue;
		}
		if ( !RB_LightGridStageCanProvideAlbedo( shader, stage, regs ) ) {
			stageRejects++;
			continue;
		}

		submitted = true;
		stageSubmits++;
		RB_STD_DrawLightGridAlbedoStage( surf, stage, stageIndex, currentBumpImage, currentBumpMatrix, regs, tri, ac );
	}

	GL_SelectTextureNoClient( 2 );
	globalImages->BindNull();
	GL_SelectTextureNoClient( 3 );
	globalImages->BindNull();
	GL_SelectTextureNoClient( 4 );
	globalImages->BindNull();
	GL_SelectTextureNoClient( 5 );
	globalImages->BindNull();
	GL_SelectTextureNoClient( 1 );
	globalImages->BindNull();
	GL_SelectTextureNoClient( 0 );
	globalImages->BindNull();

	GL_SelectTexture( 2 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	GL_SelectTexture( 1 );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	GL_SelectTexture( 0 );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisableClientState( GL_NORMAL_ARRAY );

	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
		RB_LeaveDepthHack();
	}
	if ( shader->TestMaterialFlag( MF_POLYGONOFFSET ) ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( useAlphaToCoverage ) {
		glDisable( GL_SAMPLE_ALPHA_TO_COVERAGE );
	}

	if ( drawStats != NULL ) {
		drawStats->stageReject += stageRejects;
		drawStats->stageSubmit += stageSubmits;
	}

	return submitted;
}

/*
=====================
RB_LightGridClassicAlbedoStages

REN-02: the modern forward pass adds baked light for one albedo layer. Walk a
surface's stages exactly as RB_STD_DrawLightGridSurface does and report how
many layers the native pass draws; the outputs describe the first one, with
the bump stage in effect when it is reached.
=====================
*/
int RB_LightGridClassicAlbedoStages( const drawSurf_t *surf, idImage **bumpImage, idVec4 bumpMatrix[2],
		idImage **diffuseImage, idVec4 diffuseMatrix[2], float diffuseColor[4], float vertexColorParams[2] ) {
	const idMaterial *shader = surf != NULL ? surf->material : NULL;
	const float *regs = surf != NULL ? surf->shaderRegisters : NULL;
	idImage *currentBumpImage = globalImages->flatNormalMap;
	idVec4 currentBumpMatrix[2];
	RB_LightGridSetIdentityTextureMatrix( currentBumpMatrix );
	*bumpImage = currentBumpImage;
	*diffuseImage = globalImages->whiteImage;
	RB_LightGridSetIdentityTextureMatrix( bumpMatrix );
	RB_LightGridSetIdentityTextureMatrix( diffuseMatrix );
	diffuseColor[0] = diffuseColor[1] = diffuseColor[2] = diffuseColor[3] = 1.0f;
	vertexColorParams[0] = 0.0f;
	vertexColorParams[1] = 1.0f;
	if ( shader == NULL || regs == NULL ) {
		return 0;
	}
	int layers = 0;
	for ( int stageIndex = 0; stageIndex < shader->GetNumStages(); stageIndex++ ) {
		const shaderStage_t *stage = shader->GetStage( stageIndex );
		if ( stage->lighting == SL_BUMP ) {
			if ( !r_skipBump.GetBool() && RB_LightGridMaterialStageIsActive( stage, regs ) ) {
				R_SetDrawInteraction( stage, regs, &currentBumpImage, currentBumpMatrix, NULL );
				if ( currentBumpImage == NULL ) {
					currentBumpImage = globalImages->flatNormalMap;
				}
			}
			continue;
		}
		if ( !RB_LightGridStageCanProvideAlbedo( shader, stage, regs ) ) {
			continue;
		}
		if ( layers++ != 0 ) {
			continue;
		}
		*bumpImage = r_skipBump.GetBool() ? globalImages->flatNormalMap : currentBumpImage;
		bumpMatrix[0] = currentBumpMatrix[0];
		bumpMatrix[1] = currentBumpMatrix[1];
		R_SetDrawInteraction( stage, regs, diffuseImage, diffuseMatrix, diffuseColor );
		if ( *diffuseImage == NULL ) {
			*diffuseImage = globalImages->whiteImage;
		}
		if ( diffuseColor[0] <= 0.0f && diffuseColor[1] <= 0.0f && diffuseColor[2] <= 0.0f ) {
			diffuseColor[0] = diffuseColor[1] = diffuseColor[2] = 1.0f;
		}
		RB_LightGridVertexColorParams( stage->vertexColor, vertexColorParams );
	}
	return layers;
}

static bool RB_LightGridUseDepthTextureCompare( void ) {
	return rbLightGridDepthCompareAvailable && globalImages != NULL && globalImages->currentDepthImage != NULL;
}

static void RB_PrepareLightGridDepthTexture( void ) {
	rbLightGridDepthCompareAvailable = false;
	rbLightGridDepthCompareWidth = 0;
	rbLightGridDepthCompareHeight = 0;

	if ( !r_useLightGrid.GetBool() || !glConfig.GLSLProgramAvailable || backEnd.viewDef == NULL || globalImages == NULL || globalImages->currentDepthImage == NULL ) {
		return;
	}

	// The copy is the light grid pass's depth test, and that pass draws only a
	// 3D view of a world with a grid (RB_STD_LightGridIndirect). Once a map
	// with a grid had created the program below, every other view paid for a
	// copy of the whole depth buffer as well: the HUD, each of the game's
	// fullscreen passes, and every view of a later map without a grid.
	// Whatever samples depth later in such a view copies it when it draws.
	if ( r_lightGridDepthOnDemand.GetBool() ) {
		idRenderWorldLocal *gridWorld = backEnd.viewDef->renderWorld;
		if ( backEnd.viewDef->viewEntitys == NULL || gridWorld == NULL || !gridWorld->AnyLightGridAvailable() ) {
			return;
		}
	}

	RB_InitLightGridIndirectStage();
	if ( rbLightGridIndirectStage.glslProgramObject == 0 ) {
		return;
	}

	const int viewportWidth = backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1;
	const int viewportHeight = backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1;
	if ( viewportWidth <= 0 || viewportHeight <= 0 ) {
		return;
	}

	RB_CaptureCurrentDepthImage( viewportWidth, viewportHeight );
	if ( !backEnd.currentDepthCopied ) {
		return;
	}

	idImage *depthImage = globalImages->currentDepthImage;
	const idImageOpts &depthOpts = depthImage->GetOpts();
	rbLightGridDepthCompareWidth = depthOpts.width > 0 ? depthOpts.width : viewportWidth;
	rbLightGridDepthCompareHeight = depthOpts.height > 0 ? depthOpts.height : viewportHeight;
	rbLightGridDepthCompareAvailable = rbLightGridDepthCompareWidth > 0 && rbLightGridDepthCompareHeight > 0;
}

static void RB_STD_BindLightGridProgram( void ) {
	glUseProgramObjectARB( (GLhandleARB)rbLightGridIndirectStage.glslProgramObject );
	for ( int i = 0; i < rbLightGridIndirectStage.numShaderTextures; i++ ) {
		if ( rbLightGridIndirectStage.shaderTextureLocations[i] >= 0 ) {
			glUniform1iARB( rbLightGridIndirectStage.shaderTextureLocations[i], i );
		}
	}
}

static void RB_STD_SetLightGridDrawState( const bool inlineSurface ) {
	const int debugMode = r_lightGridDebug.GetInteger();
	const bool debugIrradianceReplace = debugMode == 2 || debugMode == 4 || debugMode == 5 || debugMode == 6 || debugMode == 7;
	const bool debugCoverageNoDepth = debugMode == 3;
	const bool debugDepthTexture = debugMode == 6 || debugMode == 7;
	const bool depthTextureCompare = !debugCoverageNoDepth && RB_LightGridUseDepthTextureCompare();
	const bool disableHardwareDepth = debugCoverageNoDepth || ( depthTextureCompare && debugDepthTexture );
	const float lightGridDepthBiasFactor = inlineSurface ? 0.0f : r_lightGridDepthBiasFactor.GetFloat();
	const float lightGridDepthBiasUnits = inlineSurface ? 0.0f : r_lightGridDepthBiasUnits.GetFloat();
	const bool useLightGridDepthBias = !debugCoverageNoDepth && !depthTextureCompare && ( lightGridDepthBiasFactor != 0.0f || lightGridDepthBiasUnits != 0.0f );
	const int blendState = debugIrradianceReplace ? ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO ) : ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE );
	const int depthState = disableHardwareDepth ? GLS_DEPTHFUNC_ALWAYS : ( useLightGridDepthBias ? GLS_DEPTHFUNC_LESS : GLS_DEPTHFUNC_EQUAL );

	GL_ClearStateDelta();
	GL_State( blendState | GLS_DEPTHMASK | depthState );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	glBlendEquation( GL_FUNC_ADD );
	if ( debugIrradianceReplace ) {
		glDisable( GL_BLEND );
		glBlendFunc( GL_ONE, GL_ZERO );
	} else {
		glEnable( GL_BLEND );
		glBlendFunc( GL_ONE, GL_ONE );
	}
	glDepthMask( GL_FALSE );
	if ( disableHardwareDepth ) {
		glDisable( GL_DEPTH_TEST );
	} else {
		glEnable( GL_DEPTH_TEST );
	}
	if ( useLightGridDepthBias ) {
		glPolygonOffset( lightGridDepthBiasFactor, lightGridDepthBiasUnits );
		glEnable( GL_POLYGON_OFFSET_FILL );
	}
	glDisable( GL_STENCIL_TEST );
}

static void RB_STD_FinishLightGridDrawState( const bool inlineSurface ) {
	const int debugMode = r_lightGridDebug.GetInteger();
	const bool debugCoverageNoDepth = debugMode == 3;
	const bool debugDepthTexture = debugMode == 6 || debugMode == 7;
	const bool depthTextureCompare = !debugCoverageNoDepth && RB_LightGridUseDepthTextureCompare();
	const bool disableHardwareDepth = debugCoverageNoDepth || ( depthTextureCompare && debugDepthTexture );
	const bool useLightGridDepthBias =
		!inlineSurface &&
		!debugCoverageNoDepth &&
		!depthTextureCompare &&
		( r_lightGridDepthBiasFactor.GetFloat() != 0.0f || r_lightGridDepthBiasUnits.GetFloat() != 0.0f );

	glUseProgramObjectARB( 0 );
	if ( useLightGridDepthBias ) {
		glDisable( GL_POLYGON_OFFSET_FILL );
	}
	if ( disableHardwareDepth ) {
		glEnable( GL_DEPTH_TEST );
	}
	glEnable( GL_BLEND );
	GL_SelectTexture( 0 );
	GL_Cull( CT_FRONT_SIDED );
	GL_ClearStateDelta();
}

static bool RB_STD_DrawLightGridInlineSurface( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->material == NULL ) {
		return false;
	}
	if ( surf->material->GetSort() >= SS_POST_PROCESS || surf->material->SuppressInSubview() ) {
		return false;
	}

	const int debugMode = r_lightGridDebug.GetInteger();
	const bool receiverOnlySubmission = RB_LightGridUsesReceiverOnlySubmission( debugMode );
	const LightGrid *lightGrid = NULL;
	bool viewWeaponLightGrid = false;
	if ( !RB_SurfaceHasLightGrid( surf, lightGrid ) ) {
		if ( !RB_SurfaceHasViewWeaponLightGrid( surf, lightGrid ) ) {
			return false;
		}
		viewWeaponLightGrid = true;
	}
	if ( !receiverOnlySubmission && !RB_LightGridHasActiveAlbedoStage( surf->material, surf->shaderRegisters ) ) {
		return false;
	}

	glDepthRange( 0.0, 1.0 );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	glLoadMatrixf( surf->space->modelViewMatrix );
	backEnd.currentSpace = surf->space;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals( surf->scissorRect ) ) {
		backEnd.currentScissor = surf->scissorRect;
		glScissor(
			RB_TileOffsetX() + backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
			RB_TileOffsetY() + backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
			backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
			backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 );
	}

	RB_STD_SetLightGridDrawState( true );
	RB_STD_BindLightGridProgram();

	bool submitted = false;
	if ( viewWeaponLightGrid ) {
		rbLightGridPortalBlend_t portalBlend;
		if ( RB_SurfaceHasLightGridPortalBlend( surf, portalBlend ) ) {
			submitted |= RB_STD_DrawLightGridSurface( surf, *lightGrid, &portalBlend, true );
			submitted |= RB_STD_DrawLightGridSurface( surf, *portalBlend.neighborLightGrid, &portalBlend, false );
		} else {
			submitted |= RB_STD_DrawLightGridSurface( surf, *lightGrid );
		}
	} else {
		submitted |= RB_STD_DrawLightGridSurface( surf, *lightGrid );
	}

	RB_STD_FinishLightGridDrawState( true );
	return submitted;
}

static void RB_STD_LightGridIndirect( void ) {
	if ( !r_useLightGrid.GetBool() || r_skipDiffuse.GetBool() ) {
		return;
	}
	if ( !glConfig.GLSLProgramAvailable || backEnd.viewDef == NULL || !backEnd.viewDef->viewEntitys ) {
		return;
	}

	// without a single usable grid in the world this pass draws nothing;
	// skip the program bind, residency walk, and the two numDrawSurfs filter
	// loops outright (stock content ships no baked grids).
	idRenderWorldLocal *gridWorld = backEnd.viewDef->renderWorld;
	if ( gridWorld == NULL || !gridWorld->AnyLightGridAvailable() ) {
		return;
	}

	RB_InitLightGridIndirectStage();
	if ( !R_ValidateGLSLProgram( &rbLightGridIndirectStage ) ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_LightGridIndirect ----------\n" );

	// Restore whole-view scissor after per-light/decal passes so the overlay
	// is clipped only by the current view, not by the last submitted light.
	glViewport(
		RB_TileOffsetX() + backEnd.viewDef->viewport.x1,
		RB_TileOffsetY() + backEnd.viewDef->viewport.y1,
		backEnd.viewDef->viewport.x2 + 1 - backEnd.viewDef->viewport.x1,
		backEnd.viewDef->viewport.y2 + 1 - backEnd.viewDef->viewport.y1 );
	if ( r_useScissor.GetBool() ) {
		glScissor(
			RB_TileOffsetX() + backEnd.viewDef->viewport.x1 + backEnd.viewDef->scissor.x1,
			RB_TileOffsetY() + backEnd.viewDef->viewport.y1 + backEnd.viewDef->scissor.y1,
			backEnd.viewDef->scissor.x2 - backEnd.viewDef->scissor.x1 + 1,
			backEnd.viewDef->scissor.y2 - backEnd.viewDef->scissor.y1 + 1 );
		backEnd.currentScissor = backEnd.viewDef->scissor;
	}
	glDepthRange( 0.0, 1.0 );
	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );

	const int debugMode = r_lightGridDebug.GetInteger();
	const bool receiverOnlySubmission = RB_LightGridUsesReceiverOnlySubmission( debugMode );

	RB_STD_SetLightGridDrawState( false );
	RB_STD_BindLightGridProgram();

	RB_UpdateLightGridImageResidency( backEnd.viewDef->renderWorld );

	const int reportFrames = r_lightGridReport.GetInteger();
	const bool reportStats = reportFrames > 0 && ( backEnd.frameCount % reportFrames ) == 0;
	int worldConsidered = 0;
	int worldPostSkipped = 0;
	int worldNoGrid = 0;
	int worldNoAlbedo = 0;
	int worldGrid = 0;
	int worldSubmitted = 0;
	int weaponGrid = 0;
	int weaponSubmitted = 0;
	rbLightGridDrawStats_t drawStats;
	memset( &drawStats, 0, sizeof( drawStats ) );

	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	for ( int i = 0; i < backEnd.viewDef->numDrawSurfs; i++ ) {
		drawSurf_t *surf = backEnd.viewDef->drawSurfs[i];
		worldConsidered++;
		if ( surf == NULL || surf->material == NULL ) {
			continue;
		}
		if ( surf->material->GetSort() >= SS_POST_PROCESS || surf->material->SuppressInSubview() ) {
			worldPostSkipped++;
			continue;
		}

		const LightGrid *lightGrid = NULL;
		if ( !RB_SurfaceHasLightGrid( surf, lightGrid ) ) {
			worldNoGrid++;
			continue;
		}
		if ( !receiverOnlySubmission && !RB_LightGridHasActiveAlbedoStage( surf->material, surf->shaderRegisters ) ) {
			worldNoAlbedo++;
			continue;
		}

		worldGrid++;
		RB_SimpleSurfaceSetup( surf );
		if ( RB_STD_DrawLightGridSurface( surf, *lightGrid, NULL, false, reportStats ? &drawStats : NULL ) ) {
			worldSubmitted++;
		}
	}

	RB_LogComment( "---------- RB_STD_ViewWeaponLightGridIndirect ----------\n" );

	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );
	for ( int i = 0; i < backEnd.viewDef->numDrawSurfs; i++ ) {
		drawSurf_t *surf = backEnd.viewDef->drawSurfs[i];
		if ( surf == NULL || surf->material == NULL ) {
			continue;
		}
		if ( surf->material->GetSort() >= SS_POST_PROCESS || surf->material->SuppressInSubview() ) {
			continue;
		}

		const LightGrid *lightGrid = NULL;
		if ( !RB_SurfaceHasViewWeaponLightGrid( surf, lightGrid ) ) {
			continue;
		}

		weaponGrid++;
		RB_SimpleSurfaceSetup( surf );
		bool submitted = false;
		rbLightGridPortalBlend_t portalBlend;
		if ( RB_SurfaceHasLightGridPortalBlend( surf, portalBlend ) ) {
			submitted |= RB_STD_DrawLightGridSurface( surf, *lightGrid, &portalBlend, true, reportStats ? &drawStats : NULL );
			submitted |= RB_STD_DrawLightGridSurface( surf, *portalBlend.neighborLightGrid, &portalBlend, false, reportStats ? &drawStats : NULL );
		} else {
			submitted |= RB_STD_DrawLightGridSurface( surf, *lightGrid, NULL, false, reportStats ? &drawStats : NULL );
		}
		if ( submitted ) {
			weaponSubmitted++;
		}
	}

	if ( reportStats ) {
		common->Printf(
			"LightGrid receiver stats: frame %i debug=%i debugLoc=%i world considered=%i postSkip=%i noGrid=%i noAlbedo=%i grid=%i submitted=%i weaponGrid=%i weaponSubmitted=%i draw null=%i noAlb=%i cache=%i empty=%i noIrr=%i ensure=%i default=%i badAtlas=%i stageReject=%i stageSubmit=%i\n",
			backEnd.frameCount,
			r_lightGridDebug.GetInteger(),
			rbLightGridIndirectStage.shaderParmLocations[RB_LIGHTGRID_UNIFORM_DEBUG_INFO],
			worldConsidered,
			worldPostSkipped,
			worldNoGrid,
			worldNoAlbedo,
			worldGrid,
			worldSubmitted,
			weaponGrid,
			weaponSubmitted,
			drawStats.nullInput,
			drawStats.noAlbedo,
			drawStats.cacheFail,
			drawStats.emptyGeometry,
			drawStats.noIrradiance,
			drawStats.ensureFail,
			drawStats.defaultIrradiance,
			drawStats.badAtlas,
			drawStats.stageReject,
			drawStats.stageSubmit );
	}

	if ( worldSubmitted > 0 || weaponSubmitted > 0 ) {
		backEnd.currentRenderCopied = false;
	}

	RB_STD_FinishLightGridDrawState( false );
}

/*
=========================================================================================

	Player visibility effects

	Presentation-only overlays driven by renderEntity_t: an additive brightskin
	wash, an additive rimlight, and a silhouette outline. Only the multiplayer
	game sets them, and only on other players, so the pass costs one walk of the
	surface list in every other view.

	The outline is a shell pushed away from the silhouette and masked against the
	silhouette itself in the stencil buffer. Without that mask the shell covers
	the whole body instead of ringing it, and overlapping surfaces blend their
	shells over each other.

	REF_OUTLINE_NODEPTH splits the outline in two. A see-through entity has its
	outline drawn through the geometry in front of it, and its silhouette mask is
	built separately from the depth tested one, because a mask that records
	occluded pixels would erase the ring off anything standing in front of it.
	Only the outline follows the flag; the rimlight and the brightskin stay depth
	tested, because a ring is a position marker where a shaded body is a wallhack.

	REF_OUTLINE_THROUGH_WORLD goes further: the entity is forced into every view
	whether or not the portal flood reached it, so an ally on the far side of the
	level still gets a ring. Those surfaces arrive on their own list and are drawn
	by the outline pass alone - they are in no depth buffer, so they cannot be lit,
	shadowed, or depth tested at all.

=========================================================================================
*/

// Stencil bit used to mask the outline shell against the body it belongs to.
// The pass runs after the interactions, where RB_STD_DrawView has already
// neutralized the shadow stencil test, and only this single bit is ever cleared
// or written so any remaining shadow counts survive untouched.
static const GLuint RB_PLAYER_OUTLINE_STENCIL_BIT = 1;

// Matches the value RB_DrawView and the modern executor install before their
// own stencil clears, so restoring it leaves shared GL state exactly as found.
static GLint RB_PlayerVisibilitySafeStencilClearValue( void ) {
	const int stencilBits = idMath::ClampInt( 1, 30, ( glConfig.stencilBits > 0 ) ? glConfig.stencilBits : 8 );
	return 1 << ( stencilBits - 1 );
}

static bool RB_PlayerVisibilityEffectsSurfaceAllowed( const drawSurf_t *surf ) {
	if ( surf == NULL || surf->space == NULL || surf->space->entityDef == NULL || surf->geo == NULL || surf->material == NULL ) {
		return false;
	}
	if ( ( surf->dsFlags & DSF_BSE_EFFECT ) != 0 ) {
		return false;
	}
	if ( surf->geo->numIndexes <= 0 ) {
		return false;
	}
	// Every pass here re-draws against the depth buffer the scene already filled,
	// which only lines up for spaces submitted with the unmodified projection.
	// Players never own a depth hack, so this only rejects surfaces that would
	// have compared against the wrong depths.
	if ( surf->space->weaponDepthHack || surf->space->modelDepthHack != 0.0f ) {
		return false;
	}

	const idMaterial *shader = surf->material;
	if ( !shader->IsDrawn() || shader->Coverage() == MC_TRANSLUCENT ) {
		return false;
	}
	if ( shader->IsPortalSky() || shader->SuppressInSubview() || shader->GetSort() >= SS_POST_PROCESS || shader->HasGui() ) {
		return false;
	}

	return true;
}

// Player outline width ladder, matching cl_player_outline_width. The cel outline
// runs its own, wider ladder ( CEL_MIN/MAX_OUTLINE_WIDTH ), so the shell helpers
// the two passes share take an already clamped width rather than imposing this
// one on both.
static const float RB_PLAYER_OUTLINE_MIN_WIDTH = 0.5f;
static const float RB_PLAYER_OUTLINE_MAX_WIDTH = 6.0f;

static bool RB_PlayerVisibilityEffectsHasOutline( const renderEntity_t &renderEntity ) {
	return renderEntity.outlineColor[3] > 0.0f && renderEntity.outlineWidth > 0.0f;
}

static float RB_PlayerVisibilityOutlineWidth( const renderEntity_t &renderEntity ) {
	return idMath::ClampFloat( RB_PLAYER_OUTLINE_MIN_WIDTH, RB_PLAYER_OUTLINE_MAX_WIDTH, renderEntity.outlineWidth );
}

// A see-through entity has its outline drawn through the geometry in front of it.
// The outline alone: a ring is a position marker, while a rimlight or brightskin
// through a wall shades the whole body and reads as a full wallhack.
//
// THROUGH_WORLD implies NODEPTH and the implication is drawn here rather than
// asked of the caller: such an entity may not be in the depth buffer at all, so
// there is nothing a depth test could compare it against.
static bool RB_PlayerVisibilityIsSeeThrough( const renderEntity_t &renderEntity ) {
	return ( renderEntity.outlineFlags & ( REF_OUTLINE_NODEPTH | REF_OUTLINE_THROUGH_WORLD ) ) != 0;
}

// Surfaces the front end forced into the view for their ring alone. They live on
// their own list precisely so no other pass can pick them up, so reaching them
// takes an explicit ask. A view that never built the list reads as empty.
static drawSurf_t **RB_PlayerVisibilityOutlineOnlySurfaces( int &count ) {
	if ( backEnd.viewDef->outlineDrawSurfs == NULL || backEnd.viewDef->numOutlineDrawSurfs <= 0 ) {
		count = 0;
		return NULL;
	}

	count = backEnd.viewDef->numOutlineDrawSurfs;
	return backEnd.viewDef->outlineDrawSurfs;
}

// Alpha-tested surfaces do grow a shell.
//
// They were excluded for a while on the reasoning that a shell samples no texture,
// so a perforated surface would ink its whole quad. That reasoning holds for an
// alpha-tested card - a grate, a fence - and not at all for a character: Quake 4
// player bodies are perforated for small details, but the mesh is still
// player-shaped, so the shell follows the silhouette correctly and the only thing
// lost is an inner ring around holes too small to see. Measured on q4dm1, the
// exclusion cut peak outline coverage from 8019 pixels to 962 - it removed the
// body ring from every player and left only the head and the world weapon.
static bool RB_PlayerVisibilityOutlineShellAllowed( const drawSurf_t *surf ) {
	return surf->material->Coverage() != MC_TRANSLUCENT;
}

static bool RB_PlayerVisibilityEffectsHasRimlight( const renderEntity_t &renderEntity ) {
	return renderEntity.rimlightColor[3] > 0.0f;
}

static bool RB_PlayerVisibilityEffectsHasBrightSkin( const renderEntity_t &renderEntity ) {
	return renderEntity.brightSkinColor[3] > 0.0f;
}

static void RB_PlayerVisibilityApplyScissor( const idScreenRect &rect ) {
	if ( !r_useScissor.GetBool() || backEnd.currentScissor.Equals( rect ) ) {
		return;
	}

	backEnd.currentScissor = rect;
	glScissor(
		backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
		backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
		backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
		backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 );
}

// The outline shell reaches outside the surface scissor rect, which is sized to
// the unexpanded model, so the outline passes clip against the whole view
// instead of clipping their own edges away.
static void RB_PlayerVisibilitySetSurfaceSetup( const drawSurf_t *surf, const float *modelViewMatrix, const bool useSurfaceScissor ) {
	glLoadMatrixf( modelViewMatrix );
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	RB_PlayerVisibilityApplyScissor( useSurfaceScissor ? surf->scissorRect : backEnd.viewDef->scissor );
}

static bool RB_PlayerVisibilityPrepareSurface( const drawSurf_t *surf, idDrawVert *&ac ) {
	if ( !RB_EnsurePackedClassicDrawCaches( surf, false, true ) ) {
		return false;
	}

	const srfTriangles_t *tri = surf->geo;
	if ( tri->ambientCache == NULL ) {
		return false;
	}

	ac = static_cast<idDrawVert *>( vertexCache.Position( tri->ambientCache ) );

	GL_SelectTexture( 0 );
	glVertexPointer( 3, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, xyz ) ) );
	glTexCoordPointer( 2, GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, st ) ) );
	glDisableClientState( GL_COLOR_ARRAY );
	return true;
}

static const idBounds &RB_PlayerVisibilityModelBounds( const drawSurf_t *surf ) {
	const idRenderEntityLocal *entityDef = surf->space->entityDef;
	if ( !entityDef->referenceBounds.IsCleared() ) {
		return entityDef->referenceBounds;
	}
	if ( !entityDef->parms.bounds.IsCleared() ) {
		return entityDef->parms.bounds;
	}
	return surf->geo->bounds;
}

static void RB_PlayerVisibilityBuildExpandedModelViewMatrix( const drawSurf_t *surf, const float scale, float out[16] ) {
	const float *modelView = surf->space->modelViewMatrix;
	memcpy( out, modelView, sizeof( float ) * 16 );
	if ( scale == 1.0f ) {
		return;
	}

	// Scale about the centre of the model bounds, not the model origin. Player
	// models keep their origin at the feet, so scaling about it would slide the
	// shell upwards: a thick band above the head and no outline at the legs.
	const idVec3 recenter = RB_PlayerVisibilityModelBounds( surf ).GetCenter() * ( 1.0f - scale );

	for ( int column = 0; column < 3; column++ ) {
		const int offset = column * 4;
		out[offset + 0] *= scale;
		out[offset + 1] *= scale;
		out[offset + 2] *= scale;
		out[offset + 3] *= scale;
	}
	for ( int row = 0; row < 4; row++ ) {
		out[12 + row] = modelView[12 + row]
			+ modelView[row] * recenter.x
			+ modelView[4 + row] * recenter.y
			+ modelView[8 + row] * recenter.z;
	}
}

static float RB_PlayerVisibilityWorldUnitsPerPixel( const drawSurf_t *surf ) {
	const int viewportHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
	const float distance = Max( 1.0f, surf->space->distanceToCamera );
	const float fovY = idMath::ClampFloat( 1.0f, 179.0f, backEnd.viewDef->renderView.fov_y );
	const float worldHeightAtDistance = 2.0f * idMath::Tan( DEG2RAD( fovY * 0.5f ) ) * distance;

	return worldHeightAtDistance / static_cast<float>( viewportHeight );
}

// Fallback width control for the fixed-function shell. A uniform scale can only
// approximate a constant pixel width - parts of the model further from the
// bounds centre expand more - so the GLSL path is preferred whenever it loads.
//
// The width arrives already clamped by whichever policy asked for it. Re-clamping
// here to the player ladder is what silently held the cel outline to 6 pixels on
// a fixed-function driver while the GLSL path honoured all 8.
static float RB_PlayerVisibilityOutlineScale( const drawSurf_t *surf, const float requestedWidth ) {
	const float width = Max( 0.0f, requestedWidth );
	const float radius = RB_PlayerVisibilityModelBounds( surf ).GetRadius();
	if ( radius <= 1.0f ) {
		return 1.02f;
	}

	const float expansion = width * RB_PlayerVisibilityWorldUnitsPerPixel( surf );

	return idMath::ClampFloat( 1.001f, 2.0f, 1.0f + expansion / radius );
}

static void RB_PlayerVisibilityModelRows( const viewEntity_t *space, idVec4 rows[3] ) {
	rows[0].Set( space->modelMatrix[0], space->modelMatrix[4], space->modelMatrix[8], space->modelMatrix[12] );
	rows[1].Set( space->modelMatrix[1], space->modelMatrix[5], space->modelMatrix[9], space->modelMatrix[13] );
	rows[2].Set( space->modelMatrix[2], space->modelMatrix[6], space->modelMatrix[10], space->modelMatrix[14] );
}

static void RB_PlayerVisibilitySetRimlightUniforms( const drawSurf_t *surf, const renderEntity_t &renderEntity ) {
	idVec4 rows[3];
	RB_PlayerVisibilityModelRows( surf->space, rows );

	const idVec3 &viewOrg = backEnd.viewDef->renderView.vieworg;
	const float viewOrigin[4] = { viewOrg.x, viewOrg.y, viewOrg.z, 1.0f };
	// exponent, scale, floor, unused. The default squared falloff keeps the band
	// tight enough to read as a rim rather than as a second brightskin; raising
	// the floor trades that back towards a brightskin on purpose.
	const float rimParams[4] = {
		idMath::ClampFloat( RB_PLAYER_RIMLIGHT_MIN_POWER, RB_PLAYER_RIMLIGHT_MAX_POWER, r_playerRimlightPower.GetFloat() ),
		1.0f,
		idMath::ClampFloat( RB_PLAYER_RIMLIGHT_MIN_FLOOR, RB_PLAYER_RIMLIGHT_MAX_FLOOR, r_playerRimlightFloor.GetFloat() ),
		0.0f
	};

	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW0] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW0], 1, rows[0].ToFloatPtr() );
	}
	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW1] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW1], 1, rows[1].ToFloatPtr() );
	}
	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW2] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_MODEL_MATRIX_ROW2], 1, rows[2].ToFloatPtr() );
	}
	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_VIEW_ORIGIN] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_VIEW_ORIGIN], 1, viewOrigin );
	}
	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_COLOR] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_COLOR], 1, renderEntity.rimlightColor.ToFloatPtr() );
	}
	if ( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_PARAMS] >= 0 ) {
		glUniform4fvARB( rbPlayerRimlightStage.shaderParmLocations[RB_PLAYER_RIMLIGHT_UNIFORM_PARAMS], 1, rimParams );
	}
}

static void RB_PlayerVisibilitySetOutlineUniforms( const renderEntity_t &renderEntity ) {
	const int viewportWidth = Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
	const int viewportHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
	const float outlineParams[4] = {
		RB_PlayerVisibilityOutlineWidth( renderEntity ),
		2.0f / static_cast<float>( viewportWidth ),
		2.0f / static_cast<float>( viewportHeight ),
		0.0f
	};

	if ( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_COLOR] >= 0 ) {
		glUniform4fvARB( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_COLOR], 1, renderEntity.outlineColor.ToFloatPtr() );
	}
	if ( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_PARAMS] >= 0 ) {
		glUniform4fvARB( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_PARAMS], 1, outlineParams );
	}
}

// Marks the pixels the body itself covers, so the shell pass can stay outside
// them. A depth tested outline only has to avoid the visible part of the body;
// a see-through outline has to avoid all of it.
static bool RB_PlayerVisibilityMaskOutlineSurface( const drawSurf_t *surf ) {
	const renderEntity_t &renderEntity = surf->space->entityDef->parms;
	if ( !RB_PlayerVisibilityEffectsHasOutline( renderEntity ) ) {
		return false;
	}

	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, false );

	const int depthFunc = RB_PlayerVisibilityIsSeeThrough( renderEntity ) ? GLS_DEPTHFUNC_ALWAYS : GLS_DEPTHFUNC_EQUAL;
	GL_State( GLS_DEPTHMASK | GLS_COLORMASK | GLS_ALPHAMASK | depthFunc );
	GL_Cull( surf->material->GetCullType() );
	glDisableClientState( GL_NORMAL_ARRAY );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

static bool RB_PlayerVisibilityDrawOutlineSurface( const drawSurf_t *surf, const bool useGLSL, const bool maskSilhouette ) {
	const renderEntity_t &renderEntity = surf->space->entityDef->parms;
	if ( !RB_PlayerVisibilityEffectsHasOutline( renderEntity ) || !RB_PlayerVisibilityOutlineShellAllowed( surf ) ) {
		return false;
	}

	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	if ( useGLSL ) {
		// Screen space normal extrusion holds the outline at the requested pixel
		// width whatever the distance, which is what cl_player_outline_width
		// documents.
		RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, false );
		glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
		glEnableClientState( GL_NORMAL_ARRAY );
		RB_PlayerVisibilitySetOutlineUniforms( renderEntity );
	} else {
		float modelViewMatrix[16];
		RB_PlayerVisibilityBuildExpandedModelViewMatrix( surf, RB_PlayerVisibilityOutlineScale( surf, RB_PlayerVisibilityOutlineWidth( renderEntity ) ), modelViewMatrix );
		RB_PlayerVisibilitySetSurfaceSetup( surf, modelViewMatrix, false );
		GL_SelectTexture( 0 );
		globalImages->whiteImage->Bind();
		glColor4fv( renderEntity.outlineColor.ToFloatPtr() );
		glDisableClientState( GL_NORMAL_ARRAY );
	}

	// A see-through outline relies entirely on the silhouette mask to stay out of
	// the body, so without one it has to keep depth testing instead. A surface
	// forced in for its ring alone cannot fall back that way - it is in no depth
	// buffer, so a depth test would reject all of it - which is why the pass
	// declines to draw those at all when there is no stencil to mask with.
	const bool ignoreDepth = maskSilhouette && RB_PlayerVisibilityIsSeeThrough( renderEntity );
	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA
		| ( ignoreDepth ? GLS_DEPTHFUNC_ALWAYS : GLS_DEPTHFUNC_LESS ) );
	// Draw the far side of the shell. Its depth sits behind the body, so the
	// interior is rejected by the depth test as well as by the stencil mask, and
	// the visible band is exactly the part that pokes past the silhouette.
	GL_Cull( CT_BACK_SIDED );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

static bool RB_PlayerVisibilityDrawRimlightSurface( const drawSurf_t *surf ) {
	const renderEntity_t &renderEntity = surf->space->entityDef->parms;
	if ( !RB_PlayerVisibilityEffectsHasRimlight( renderEntity ) ) {
		return false;
	}

	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, true );
	// The rimlight stays depth tested even for a see-through entity. Only the
	// outline is meant to read through geometry: it is a thin band that says
	// "someone is there", where a rimlight through a wall shades the whole body
	// and turns an ally marker into a full wallhack.
	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHFUNC_EQUAL );
	GL_Cull( surf->material->GetCullType() );

	glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
	glEnableClientState( GL_NORMAL_ARRAY );
	RB_PlayerVisibilitySetRimlightUniforms( surf, renderEntity );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

static bool RB_PlayerVisibilityDrawBrightSkinSurface( const drawSurf_t *surf ) {
	const renderEntity_t &renderEntity = surf->space->entityDef->parms;
	if ( !RB_PlayerVisibilityEffectsHasBrightSkin( renderEntity ) ) {
		return false;
	}

	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, true );
	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE | GLS_DEPTHFUNC_EQUAL );
	GL_Cull( surf->material->GetCullType() );
	GL_SelectTexture( 0 );
	globalImages->whiteImage->Bind();

	idVec4 color = renderEntity.brightSkinColor;
	color[0] *= color[3];
	color[1] *= color[3];
	color[2] *= color[3];
	glColor4fv( color.ToFloatPtr() );
	glDisableClientState( GL_NORMAL_ARRAY );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

struct rbPlayerVisibilityWork_t {
	bool	brightSkin;
	bool	rimlight;
	bool	outlineDepthTested;
	bool	outlineSeeThrough;
};

static bool RB_PlayerVisibilityGatherWork( drawSurf_t **drawSurfs, int numDrawSurfs, rbPlayerVisibilityWork_t &work ) {
	work.brightSkin = false;
	work.rimlight = false;
	work.outlineDepthTested = false;
	work.outlineSeeThrough = false;

	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( !RB_PlayerVisibilityEffectsSurfaceAllowed( surf ) ) {
			continue;
		}

		const renderEntity_t &renderEntity = surf->space->entityDef->parms;
		work.brightSkin = work.brightSkin || RB_PlayerVisibilityEffectsHasBrightSkin( renderEntity );
		work.rimlight = work.rimlight || RB_PlayerVisibilityEffectsHasRimlight( renderEntity );
		if ( RB_PlayerVisibilityEffectsHasOutline( renderEntity ) ) {
			if ( RB_PlayerVisibilityIsSeeThrough( renderEntity ) ) {
				work.outlineSeeThrough = true;
			} else {
				work.outlineDepthTested = true;
			}
		}

		if ( work.brightSkin && work.rimlight && work.outlineDepthTested && work.outlineSeeThrough ) {
			break;
		}
	}

	// Anything the front end forced in exists only to be outlined, and only ever
	// see-through, so its presence alone is see-through work.
	int numOutlineOnly = 0;
	RB_PlayerVisibilityOutlineOnlySurfaces( numOutlineOnly );
	if ( numOutlineOnly > 0 ) {
		work.outlineSeeThrough = true;
	}

	return work.brightSkin || work.rimlight || work.outlineDepthTested || work.outlineSeeThrough;
}

static bool RB_PlayerVisibilityDrawBrightSkinPass( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	bool submitted = false;

	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( RB_PlayerVisibilityEffectsSurfaceAllowed( surf ) && RB_PlayerVisibilityDrawBrightSkinSurface( surf ) ) {
			submitted = true;
		}
	}

	return submitted;
}

static bool RB_PlayerVisibilityDrawRimlightPass( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	RB_InitPlayerRimlightStage();
	// Like every other programmable effect in this backend the rimlight is
	// simply unavailable without GLSL. The fixed-function pipeline cannot
	// evaluate a per-pixel view/normal term, and faking it with a scaled hull
	// produced a pass that never survived its own depth test.
	if ( !glConfig.GLSLProgramAvailable || !R_ValidateGLSLProgram( &rbPlayerRimlightStage ) ) {
		// Say so once. The outline and the brightskin still draw, so the symptom
		// is a rimlight strength that appears to do nothing at all, which is not
		// a state anyone should have to guess at from a silent frame.
		static bool reportedUnavailable = false;
		if ( !reportedUnavailable ) {
			reportedUnavailable = true;
			common->Printf( "player rimlight unavailable: %s\n",
				glConfig.GLSLProgramAvailable ? "glprogs/player_rimlight.* failed to build" : "no GLSL support" );
		}
		return false;
	}

	bool submitted = false;

	glUseProgramObjectARB( (GLhandleARB)rbPlayerRimlightStage.glslProgramObject );
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( RB_PlayerVisibilityEffectsSurfaceAllowed( surf ) && RB_PlayerVisibilityDrawRimlightSurface( surf ) ) {
			submitted = true;
		}
	}
	glUseProgramObjectARB( 0 );

	return submitted;
}

// Draws one depth group's shells against a mask built for that group alone.
//
// A see-through body marks every pixel it covers, occluded ones included, so a
// single shared mask let a teammate hidden behind a wall eat the ring off an
// enemy standing in front of it - and with teammate outlines always see-through,
// that is the ordinary case in any team mode with both outlines on. Splitting the
// mask per group fixes it. The see-through group still masks against every
// outlined body, because a shell that already ignores depth has nothing else
// keeping it off the players it overlaps.
static void RB_PlayerVisibilityMaskOutlineList( drawSurf_t **surfs, int numSurfs, const bool seeThroughGroup ) {
	for ( int i = 0; i < numSurfs; i++ ) {
		const drawSurf_t *surf = surfs[i];
		if ( !RB_PlayerVisibilityEffectsSurfaceAllowed( surf ) ) {
			continue;
		}
		if ( !seeThroughGroup && RB_PlayerVisibilityIsSeeThrough( surf->space->entityDef->parms ) ) {
			continue;
		}
		RB_PlayerVisibilityMaskOutlineSurface( surf );
	}
}

static bool RB_PlayerVisibilityDrawOutlineList( drawSurf_t **surfs, int numSurfs, const bool seeThroughGroup,
		const bool useGLSLOutline, const bool maskSilhouette ) {
	bool submitted = false;

	for ( int i = 0; i < numSurfs; i++ ) {
		const drawSurf_t *surf = surfs[i];
		if ( !RB_PlayerVisibilityEffectsSurfaceAllowed( surf ) ) {
			continue;
		}
		if ( RB_PlayerVisibilityIsSeeThrough( surf->space->entityDef->parms ) != seeThroughGroup ) {
			continue;
		}
		if ( RB_PlayerVisibilityDrawOutlineSurface( surf, useGLSLOutline, maskSilhouette ) ) {
			submitted = true;
		}
	}

	return submitted;
}

static bool RB_PlayerVisibilityDrawOutlineGroup( drawSurf_t **drawSurfs, int numDrawSurfs, const bool seeThroughGroup,
		const bool useGLSLOutline, const bool maskSilhouette ) {
	// Surfaces forced in for their ring alone are always see-through, so only this
	// group ever looks at them - and only with a stencil buffer to mask against.
	// They are in no depth buffer, so the no-stencil fallback other shells use
	// (keep depth testing) would reject every pixel, and drawing them unmasked
	// would paint the far side of the body as a solid blob through the wall. Both
	// are worse than no ring, so the pass declines instead of degrading.
	int numOutlineOnly = 0;
	drawSurf_t **outlineOnly = NULL;
	if ( seeThroughGroup && maskSilhouette ) {
		outlineOnly = RB_PlayerVisibilityOutlineOnlySurfaces( numOutlineOnly );
	}

	bool submitted = false;

	if ( maskSilhouette ) {
		// Reserve the mask bit over the whole view before any silhouette is
		// marked. glClear honours the scissor and the stencil write mask, so
		// this only touches RB_PLAYER_OUTLINE_STENCIL_BIT inside the view.
		RB_PlayerVisibilityApplyScissor( backEnd.viewDef->scissor );
		glEnable( GL_STENCIL_TEST );
		glStencilMask( RB_PLAYER_OUTLINE_STENCIL_BIT );
		glClearStencil( 0 );
		glClear( GL_STENCIL_BUFFER_BIT );
		glStencilFunc( GL_ALWAYS, RB_PLAYER_OUTLINE_STENCIL_BIT, RB_PLAYER_OUTLINE_STENCIL_BIT );
		glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );

		RB_PlayerVisibilityMaskOutlineList( drawSurfs, numDrawSurfs, seeThroughGroup );
		RB_PlayerVisibilityMaskOutlineList( outlineOnly, numOutlineOnly, seeThroughGroup );

		// Paint the shell only where the silhouette bit is clear, and claim the
		// bit as we go so overlapping surfaces never blend their shells over
		// each other.
		glStencilFunc( GL_NOTEQUAL, RB_PLAYER_OUTLINE_STENCIL_BIT, RB_PLAYER_OUTLINE_STENCIL_BIT );
	}

	if ( useGLSLOutline ) {
		glUseProgramObjectARB( (GLhandleARB)rbPlayerOutlineStage.glslProgramObject );
	}
	if ( RB_PlayerVisibilityDrawOutlineList( drawSurfs, numDrawSurfs, seeThroughGroup, useGLSLOutline, maskSilhouette ) ) {
		submitted = true;
	}
	if ( RB_PlayerVisibilityDrawOutlineList( outlineOnly, numOutlineOnly, seeThroughGroup, useGLSLOutline, maskSilhouette ) ) {
		submitted = true;
	}
	if ( useGLSLOutline ) {
		glUseProgramObjectARB( 0 );
	}

	return submitted;
}

static bool RB_PlayerVisibilityDrawOutlinePass( drawSurf_t **drawSurfs, int numDrawSurfs, const rbPlayerVisibilityWork_t &work ) {
	RB_InitPlayerOutlineStage();
	const bool useGLSLOutline = glConfig.GLSLProgramAvailable && R_ValidateGLSLProgram( &rbPlayerOutlineStage );
	// No stencil buffer means no silhouette mask. The depth tested outline still
	// works - the body's own depth rejects the shell - so only the see-through
	// variant has to give something up. The groups still run separately, which
	// costs nothing there: without a mask to build, each still draws every one of
	// its own surfaces exactly once.
	const bool maskSilhouette = glConfig.stencilBits > 0;
	bool submitted = false;

	// Depth tested first, so a see-through ring that overlaps one lands on top -
	// the group that is meant to cut through geometry wins the pixel.
	if ( work.outlineDepthTested
		&& RB_PlayerVisibilityDrawOutlineGroup( drawSurfs, numDrawSurfs, false, useGLSLOutline, maskSilhouette ) ) {
		submitted = true;
	}
	if ( work.outlineSeeThrough
		&& RB_PlayerVisibilityDrawOutlineGroup( drawSurfs, numDrawSurfs, true, useGLSLOutline, maskSilhouette ) ) {
		submitted = true;
	}

	if ( maskSilhouette ) {
		glDisable( GL_STENCIL_TEST );
		glStencilMask( 0xff );
		glClearStencil( RB_PlayerVisibilitySafeStencilClearValue() );
	}

	return submitted;
}

static void RB_STD_DrawPlayerVisibilityEffects( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	if ( !backEnd.viewDef->viewEntitys || drawSurfs == NULL || numDrawSurfs <= 0 || r_skipPlayerVisibilityEffects.GetBool() ) {
		return;
	}

	// One scan decides which passes have anything to draw, so a view without
	// visibility effects - every singleplayer view, and multiplayer with the
	// cvars off - never touches GL state at all.
	rbPlayerVisibilityWork_t work;
	if ( !RB_PlayerVisibilityGatherWork( drawSurfs, numDrawSurfs, work ) ) {
		return;
	}

	RB_LogComment( "---------- RB_STD_DrawPlayerVisibilityEffects ----------\n" );

	bool submitted = false;

	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisableClientState( GL_NORMAL_ARRAY );
	glEnable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );

	// Body overlays first, then the outline: the outline owns the stencil for
	// the rest of the pass and only covers pixels outside the bodies anyway.
	if ( work.brightSkin && RB_PlayerVisibilityDrawBrightSkinPass( drawSurfs, numDrawSurfs ) ) {
		submitted = true;
	}
	if ( work.rimlight && RB_PlayerVisibilityDrawRimlightPass( drawSurfs, numDrawSurfs ) ) {
		submitted = true;
	}
	if ( ( work.outlineDepthTested || work.outlineSeeThrough )
		&& RB_PlayerVisibilityDrawOutlinePass( drawSurfs, numDrawSurfs, work ) ) {
		submitted = true;
	}

	glDisableClientState( GL_NORMAL_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	glEnable( GL_STENCIL_TEST );
	glStencilFunc( GL_ALWAYS, 128, 255 );
	glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	GL_Cull( CT_FRONT_SIDED );
	GL_ClearStateDelta();
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	if ( submitted ) {
		backEnd.currentRenderCopied = false;
	}
}

/*
=============================================================================================

CEL OUTLINES

Silhouette shells around cel-shaded model entities. The extrusion program, the
stencil silhouette mask and the geometry plumbing are all shared with the
multiplayer visibility outline above, so the two cannot drift apart visually;
only the policy that picks colour and width differs. World geometry is inked by
RB_STD_CelWorldOutline in screen space instead.

=============================================================================================
*/

static void RB_CelSetOutlineUniforms( const drawSurf_t *surf, const idVec4 &color ) {
	const int viewportWidth = Max( 1, backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
	const int viewportHeight = Max( 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
	const float outlineParams[4] = {
		R_CelOutlineWidthForSurface( surf ),
		2.0f / static_cast<float>( viewportWidth ),
		2.0f / static_cast<float>( viewportHeight ),
		0.0f
	};

	if ( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_COLOR] >= 0 ) {
		glUniform4fvARB( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_COLOR], 1, color.ToFloatPtr() );
	}
	if ( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_PARAMS] >= 0 ) {
		glUniform4fvARB( rbPlayerOutlineStage.shaderParmLocations[RB_PLAYER_OUTLINE_UNIFORM_PARAMS], 1, outlineParams );
	}
}

// Marks the pixels the model itself covers so the shell pass can stay outside
// them and the ink reads as a single clean band.
static bool RB_CelMaskOutlineSurface( const drawSurf_t *surf ) {
	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, false );

	GL_State( GLS_DEPTHMASK | GLS_COLORMASK | GLS_ALPHAMASK | GLS_DEPTHFUNC_EQUAL );
	GL_Cull( surf->material->GetCullType() );
	glDisableClientState( GL_NORMAL_ARRAY );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

static bool RB_CelDrawOutlineSurface( const drawSurf_t *surf, const bool useGLSL ) {
	if ( !RB_PlayerVisibilityOutlineShellAllowed( surf ) ) {
		return false;
	}

	idVec4 color;
	R_CelOutlineColorForSurface( surf, color );
	if ( color.w <= 0.0f ) {
		return false;
	}

	idDrawVert *ac = NULL;
	if ( !RB_PlayerVisibilityPrepareSurface( surf, ac ) ) {
		return false;
	}

	if ( useGLSL ) {
		// Screen-space normal extrusion holds the ink at the requested pixel
		// width whatever the distance, which is what r_celOutlineWidth promises.
		RB_PlayerVisibilitySetSurfaceSetup( surf, surf->space->modelViewMatrix, false );
		glNormalPointer( GL_FLOAT, sizeof( idDrawVert ), RB_DrawVertAttributePointer( ac, offsetof( idDrawVert, normal ) ) );
		glEnableClientState( GL_NORMAL_ARRAY );
		RB_CelSetOutlineUniforms( surf, color );
	} else {
		float modelViewMatrix[16];
		RB_PlayerVisibilityBuildExpandedModelViewMatrix( surf,
			RB_PlayerVisibilityOutlineScale( surf, R_CelOutlineWidthForSurface( surf ) ), modelViewMatrix );
		RB_PlayerVisibilitySetSurfaceSetup( surf, modelViewMatrix, false );
		GL_SelectTexture( 0 );
		globalImages->whiteImage->Bind();
		glColor4fv( color.ToFloatPtr() );
		glDisableClientState( GL_NORMAL_ARRAY );
	}

	GL_State( GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA | GLS_DEPTHFUNC_LESS );
	// Draw the far side of the shell: its depth sits behind the model, so the
	// interior is rejected by the depth test as well as by the stencil mask and
	// the visible band is exactly the part that pokes past the silhouette.
	GL_Cull( CT_BACK_SIDED );

	RB_DrawElementsWithCounters( surf->geo );
	return true;
}

static bool RB_CelHasOutlineWork( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		if ( R_CelOutlineSurfaceActive( drawSurfs[i] ) ) {
			return true;
		}
	}

	return false;
}

static void RB_STD_DrawCelOutlines( drawSurf_t **drawSurfs, int numDrawSurfs ) {
	if ( !backEnd.viewDef->viewEntitys || drawSurfs == NULL || numDrawSurfs <= 0 || !R_CelOutlineEnabled() ) {
		return;
	}

	// One scan up front, so a view with nothing to outline never touches GL
	// state and the disabled mode really is free.
	if ( !RB_CelHasOutlineWork( drawSurfs, numDrawSurfs ) ) {
		return;
	}

	RB_InitPlayerOutlineStage();
	const bool useGLSLOutline = glConfig.GLSLProgramAvailable && R_ValidateGLSLProgram( &rbPlayerOutlineStage );
	const bool maskSilhouette = glConfig.stencilBits > 0;

	RB_LogComment( "---------- RB_STD_DrawCelOutlines ----------\n" );

	glMatrixMode( GL_PROJECTION );
	glLoadMatrixf( backEnd.viewDef->projectionMatrix );
	glMatrixMode( GL_MODELVIEW );
	GL_SelectTexture( 0 );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glDisableClientState( GL_NORMAL_ARRAY );
	glEnable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );

	if ( maskSilhouette ) {
		// Reserve the mask bit over the whole view before any silhouette is
		// marked. glClear honours the scissor and the stencil write mask, so
		// only RB_PLAYER_OUTLINE_STENCIL_BIT inside the view is touched.
		RB_PlayerVisibilityApplyScissor( backEnd.viewDef->scissor );
		glEnable( GL_STENCIL_TEST );
		glStencilMask( RB_PLAYER_OUTLINE_STENCIL_BIT );
		glClearStencil( 0 );
		glClear( GL_STENCIL_BUFFER_BIT );
		glStencilFunc( GL_ALWAYS, RB_PLAYER_OUTLINE_STENCIL_BIT, RB_PLAYER_OUTLINE_STENCIL_BIT );
		glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );

		for ( int i = 0; i < numDrawSurfs; i++ ) {
			const drawSurf_t *surf = drawSurfs[i];
			if ( R_CelOutlineSurfaceActive( surf ) ) {
				RB_CelMaskOutlineSurface( surf );
			}
		}

		// Paint the shell only where the silhouette bit is clear, claiming the
		// bit as we go so overlapping models never blend their shells over each
		// other.
		glStencilFunc( GL_NOTEQUAL, RB_PLAYER_OUTLINE_STENCIL_BIT, RB_PLAYER_OUTLINE_STENCIL_BIT );
	}

	bool submitted = false;

	if ( useGLSLOutline ) {
		glUseProgramObjectARB( (GLhandleARB)rbPlayerOutlineStage.glslProgramObject );
	}
	for ( int i = 0; i < numDrawSurfs; i++ ) {
		const drawSurf_t *surf = drawSurfs[i];
		if ( R_CelOutlineSurfaceActive( surf ) && RB_CelDrawOutlineSurface( surf, useGLSLOutline ) ) {
			submitted = true;
		}
	}
	if ( useGLSLOutline ) {
		glUseProgramObjectARB( 0 );
	}

	if ( maskSilhouette ) {
		glDisable( GL_STENCIL_TEST );
		glStencilMask( 0xff );
		glClearStencil( RB_PlayerVisibilitySafeStencilClearValue() );
	}

	glDisableClientState( GL_NORMAL_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );
	glColor4f( 1.0f, 1.0f, 1.0f, 1.0f );
	GL_SelectTexture( 0 );
	globalImages->BindNull();
	glEnable( GL_STENCIL_TEST );
	glStencilFunc( GL_ALWAYS, 128, 255 );
	glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
	GL_Cull( CT_FRONT_SIDED );
	GL_ClearStateDelta();
	backEnd.currentSpace = NULL;
	RB_SetSurfaceWinding( backEnd.currentSpace );

	if ( submitted ) {
		backEnd.currentRenderCopied = false;
	}
}

//=========================================================================================

static bool rbARB2InteractionBypassFrameBreadcrumbsComplete = false;

static bool RB_ARB2InteractionBypassActive( void ) {
	return tr.backEndRenderer == BE_ARB2 && glConfig.disableARB2Interactions;
}

static void RB_RecordARB2InteractionBypassFramePhase( rendererStartupPhase_t phase ) {
	if ( !RB_ARB2InteractionBypassActive() ) {
		rbARB2InteractionBypassFrameBreadcrumbsComplete = false;
		return;
	}
	if ( rbARB2InteractionBypassFrameBreadcrumbsComplete ) {
		return;
	}

	R_RecordRendererStartupPhase( phase );
	if ( phase == RENDERER_STARTUP_PHASE_ARB2_INTERACTION_BYPASS_FRAME_TAIL ) {
		rbARB2InteractionBypassFrameBreadcrumbsComplete = true;
	}
}

/*
=============
RB_CopyPortalSkyBackdrop / RB_DrawPortalSkyBackdrop

A portal sky draws straight into the window and the root view then renders
into the scene target. The present used to discard every far-depth pixel of
the scene so the sky underneath showed through, which also discarded
everything that writes no depth in front of the sky: world GUIs, particles and
glass. Most visible in VR eye views, where more sky sits behind a GUI.
Instead the window's backdrop goes under the scene before the root draws, as
it does when the root renders straight into the window, and the present
copies the scene whole.

The portal-sky view itself takes the copy as it finishes: the root's
render-map subviews (a mirror, a remote camera) draw into the window's
lower-left corner after it and would otherwise land in the sky. A root that
finds no such copy takes one from the window as it starts, while the window is
still the bound target. The draw follows once the scene target and its scaled
viewport are current.
=============
*/
static bool RB_PortalSkyBackdropAllowed( void ) {
	// a linear scene would take the display-encoded window as linear colour
	return globalImages != NULL && backEnd.renderTexture == NULL && tr.tiledViewport[0] == 0
		&& !R_ModernGLExecutor_PBRLinearSceneActive();
}

static idImage *RB_CopyWindowToPortalSkyBackdrop( const idScreenRect &viewport ) {
	const int width = viewport.x2 - viewport.x1 + 1;
	const int height = viewport.y2 - viewport.y1 + 1;
	if ( width <= 0 || height <= 0 ) {
		return NULL;
	}

	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA8;
	opts.width = width;
	opts.height = height;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	idImage *backdrop = globalImages->ScratchImage( "_scenePortalSkyBackdrop", &opts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
	if ( backdrop == NULL || !backdrop->CopyFramebuffer(
			tr.viewportOffset[0] + viewport.x1, tr.viewportOffset[1] + viewport.y1, width, height ) ) {
		return NULL;
	}
	return backdrop;
}

static void RB_CapturePortalSkyBackdrop( const viewDef_t *viewDef ) {
	if ( !RB_IsPortalSkyView( viewDef ) || !RB_PortalSkyBackdropAllowed()
			|| tr.primaryView == NULL || !RB_ViewRequestsSceneRenderTarget( tr.primaryView ) ) {
		return;
	}
	rbPortalSkyBackdropImage = RB_CopyWindowToPortalSkyBackdrop( viewDef->viewport );
	if ( rbPortalSkyBackdropImage != NULL ) {
		rbPortalSkyBackdropFrame = backEnd.frameCount;
		rbPortalSkyBackdropViewport = viewDef->viewport;
	}
}

static idImage *RB_CopyPortalSkyBackdrop( const viewDef_t *viewDef ) {
	if ( viewDef == NULL || !RB_PortalSkyBackdropAllowed()
			|| !RB_ShouldPreserveSceneRenderTargetFarDepth( viewDef ) ) {
		return NULL;
	}
	if ( rbPortalSkyBackdropFrame == backEnd.frameCount && rbPortalSkyBackdropImage != NULL
			&& rbPortalSkyBackdropViewport.Equals( viewDef->viewport ) ) {
		// each eye draws its own portal sky, so a copy serves one root
		rbPortalSkyBackdropFrame = -1;
		return rbPortalSkyBackdropImage;
	}
	return RB_CopyWindowToPortalSkyBackdrop( viewDef->viewport );
}

static void RB_DrawPortalSkyBackdrop( idImage *backdrop ) {
	if ( backdrop == NULL || !RB_IsSceneRenderTexture( backEnd.renderTexture ) ) {
		return;
	}
	const idScreenRect &viewport = backEnd.viewDef->viewport;
	RB_VR_DrawImageRect( backdrop, viewport.x1, viewport.y1,
		viewport.x2 - viewport.x1 + 1, viewport.y2 - viewport.y1 + 1,
		0.0f, 0.0f, 1.0f, 1.0f );
	rbSceneRenderTargetBackdropImportedFrame = backEnd.frameCount;
	rbSceneRenderTargetBackdropImportedView = backEnd.viewDef;
}

/*
====================
Window-view multisampling

Where the window carries MSAA (r_glWindowMultisample 1, OpenGL ES), every 3D
view drawn straight to it is antialiased: GUI renderDef windows, and remote
cameras, mirrors and other capture-backed subviews before they are copied into
their textures. A single-sample window gives those views nothing, and an
r_multiSamples change would otherwise need a new window.

Such a view therefore draws into a window-sized multisampled target that
stands in for the window (R_SetDefaultRenderTarget, as a VR eye does), so the
back end keeps drawing "to the window" and none of its target logic changes.
The view's rectangle is first seeded with the window's pixels, because a 3D
view clears only depth and draws over what the GUI put there. Afterwards the
rectangle is resolved back into the window. Any refusal leaves the view
single-sample.

Views that already draw into a render texture (the game's scene target, the
renderer's own, a capture's) are not touched: they carry their own samples.
====================
*/
static idCVar r_glWindowViewMultisample( "r_glWindowViewMultisample", "1", CVAR_RENDERER | CVAR_INTEGER,
	"multisample 3D views drawn straight to a single-sample OpenGL window (GUI renderDef windows, remote cameras, mirrors) at r_multiSamples, as a multisampled window does; 2 = also print each such view",
	0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );

struct rbWindowViewState_t {
	bool	active;
	bool	captured;	// a subview: copied into a texture after it is drawn
	int		x, y, width, height;
	GLint	windowBuffer;
};

static bool RB_WindowView_Refuse( const char *reason ) {
	if ( !rbWindowViewWarned ) {
		rbWindowViewWarned = true;
		common->Warning( "OpenGL: window view multisampling unavailable (%s); drawing the view single-sample", reason );
	}
	return false;
}

static bool RB_WindowView_EnsureTarget( int width, int height, int samples ) {
	if ( rbWindowViewRenderTexture != NULL && rbWindowViewWidth == width
			&& rbWindowViewHeight == height && rbWindowViewSamples == samples ) {
		return true;
	}
	// a target this context refused is not built again for every view
	// (r_glWindowViewMultisample 2 still tries every view)
	if ( rbWindowViewRefusedGen == tr.glContextGeneration && rbWindowViewRefusedWidth == width
			&& rbWindowViewRefusedHeight == height && rbWindowViewRefusedSamples == samples
			&& r_glWindowViewMultisample.GetInteger() < 2 ) {
		return false;
	}
	// refused on this context until the targets below are complete
	rbWindowViewRefusedWidth = width;
	rbWindowViewRefusedHeight = height;
	rbWindowViewRefusedSamples = samples;
	rbWindowViewRefusedGen = tr.glContextGeneration;
	rbWindowViewWidth = 0;
	rbWindowViewHeight = 0;
	rbWindowViewSamples = 0;

	idImageOpts colorOpts;
	colorOpts.textureType = TT_2D;
	colorOpts.format = FMT_RGBA8;
	colorOpts.width = width;
	colorOpts.height = height;
	colorOpts.numLevels = 1;
	colorOpts.numMSAASamples = samples;
	colorOpts.isPersistant = true;
	rbWindowViewColorImage = globalImages->ScratchImage( "_glWindowViewColor", &colorOpts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );

	idImageOpts depthOpts;
	depthOpts.textureType = TT_2D;
	depthOpts.format = FMT_DEPTH_STENCIL;
	depthOpts.width = width;
	depthOpts.height = height;
	depthOpts.numLevels = 1;
	depthOpts.numMSAASamples = samples;
	depthOpts.isPersistant = true;
	rbWindowViewDepthImage = globalImages->ScratchImage( "_glWindowViewDepth", &depthOpts, TF_NEAREST, TR_CLAMP, TD_DEPTH );

	if ( rbWindowViewColorImage == NULL || rbWindowViewDepthImage == NULL ) {
		return RB_WindowView_Refuse( "allocation failed" );
	}
	if ( rbWindowViewColorImage->GetOpts().numMSAASamples <= 1 ) {
		return RB_WindowView_Refuse( "no multisampled colour target" );
	}
	if ( rbWindowViewRenderTexture != NULL ) {
		tr.DestroyRenderTexture( rbWindowViewRenderTexture );
		rbWindowViewRenderTexture = NULL;
	}
	rbWindowViewRenderTexture = tr.CreateRenderTexture( rbWindowViewColorImage, rbWindowViewDepthImage );
	rbWindowViewMirroredFramebuffer = 0;
	// a new target may reuse the old one's address
	rbWindowViewSeedRefusedTarget = NULL;
	if ( rbWindowViewRenderTexture == NULL || !rbWindowViewRenderTexture->EnsureDeviceHandle()
			|| rbWindowViewRenderTexture->IsKnownIncomplete() ) {
		return RB_WindowView_Refuse( "incomplete framebuffer" );
	}
	rbWindowViewRenderTexture->SetDebugLabel( "OpenGL window view (multisampled)" );

	// A subview is resolved through a single-sample target of the same format
	// (see RB_WindowView_End).
	idImageOpts resolveOpts;
	resolveOpts.textureType = TT_2D;
	resolveOpts.format = FMT_RGBA8;
	resolveOpts.width = width;
	resolveOpts.height = height;
	resolveOpts.numLevels = 1;
	resolveOpts.numMSAASamples = 0;
	resolveOpts.isPersistant = true;
	rbWindowViewResolveImage = globalImages->ScratchImage( "_glWindowViewResolve", &resolveOpts, TF_LINEAR, TR_CLAMP, TD_DEFAULT );
	if ( rbWindowViewResolveRenderTexture != NULL ) {
		tr.DestroyRenderTexture( rbWindowViewResolveRenderTexture );
		rbWindowViewResolveRenderTexture = NULL;
	}
	if ( rbWindowViewResolveImage != NULL ) {
		rbWindowViewResolveRenderTexture = tr.CreateRenderTexture( rbWindowViewResolveImage, NULL );
	}
	if ( rbWindowViewResolveRenderTexture == NULL || !rbWindowViewResolveRenderTexture->EnsureDeviceHandle()
			|| rbWindowViewResolveRenderTexture->IsKnownIncomplete() ) {
		return RB_WindowView_Refuse( "incomplete resolve framebuffer" );
	}
	rbWindowViewResolveRenderTexture->SetDebugLabel( "OpenGL window view resolve" );
	rbWindowViewWidth = width;
	rbWindowViewHeight = height;
	rbWindowViewSamples = samples;
	rbWindowViewRefusedGen = -1;
	return true;
}

static void RB_WindowView_PrintSamplePositions( const char *label, int samples, bool programmable );

/*
====================
RB_WindowView_MirrorSamplePositions

A window's rows are stored top-down, so its multisample pattern sits mirrored
relative to a framebuffer object's, and edge coverage differs by a few levels
on edge pixels. Where sample positions are programmable the stand-in takes the
window's pattern: its own, mirrored. The bound draw framebuffer must be the
stand-in. Without the extension the view keeps the object's pattern.
====================
*/
static void RB_WindowView_MirrorSamplePositions( unsigned int framebuffer, int samples ) {
	if ( rbWindowViewMirroredFramebuffer == framebuffer ) {
		return;
	}
	rbWindowViewMirroredFramebuffer = framebuffer;
	if ( !GLEW_ARB_sample_locations || glFramebufferSampleLocationsfvARB == NULL
			|| glGetMultisamplefv == NULL || glFramebufferParameteri == NULL
			|| samples <= 1 || samples > 16 ) {
		return;
	}
	if ( r_glWindowViewMultisample.GetInteger() == 2 ) {
		RB_WindowView_PrintSamplePositions( "the target's own", samples, false );
	}
	GLfloat positions[32];
	for ( int i = 0; i < samples; i++ ) {
		glGetMultisamplefv( GL_SAMPLE_POSITION, i, &positions[i * 2] );
		positions[i * 2 + 1] = 1.0f - positions[i * 2 + 1];
	}
	glFramebufferParameteri( GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_PROGRAMMABLE_SAMPLE_LOCATIONS_ARB, GL_TRUE );
	glFramebufferSampleLocationsfvARB( GL_DRAW_FRAMEBUFFER, 0, samples, positions );
	if ( glGetError() != GL_NO_ERROR ) {
		// leave the object's own pattern rather than a half-set one
		glFramebufferParameteri( GL_DRAW_FRAMEBUFFER, GL_FRAMEBUFFER_PROGRAMMABLE_SAMPLE_LOCATIONS_ARB, GL_FALSE );
		for ( int errGuard = 0; errGuard < 64 && glGetError() != GL_NO_ERROR; ++errGuard ) {
		}
	}
}

// r_glWindowViewMultisample 2: the sample positions of the bound draw framebuffer, once per label.
static void RB_WindowView_PrintSamplePositions( const char *label, int samples, bool programmable ) {
	if ( glGetMultisamplefv == NULL || samples <= 1 || samples > 16 ) {
		return;
	}
	idStr text;
	for ( int i = 0; i < samples; i++ ) {
		GLfloat position[2] = { 0.0f, 0.0f };
		glGetMultisamplefv( programmable ? GL_PROGRAMMABLE_SAMPLE_LOCATION_ARB : GL_SAMPLE_POSITION, i, position );
		text += va( " (%.4f %.4f)", position[0], position[1] );
	}
	common->Printf( "GL window view: %s sample positions:%s\n", label, text.c_str() );
}

static void RB_WindowView_Blit( const rbWindowViewState_t &state ) {
	// glBlitFramebuffer obeys the scissor, which a prior light may have left set
	const GLboolean scissorWasEnabled = glIsEnabled( GL_SCISSOR_TEST );
	if ( scissorWasEnabled ) {
		glDisable( GL_SCISSOR_TEST );
	}
	glBlitFramebuffer( state.x, state.y, state.x + state.width, state.y + state.height,
		state.x, state.y, state.x + state.width, state.y + state.height, GL_COLOR_BUFFER_BIT, GL_NEAREST );
	if ( scissorWasEnabled ) {
		glEnable( GL_SCISSOR_TEST );
	}
}

static void RB_WindowView_Begin( const viewDef_t *viewDef, rbWindowViewState_t &state ) {
	state.active = false;
	const int samples = r_multiSamples.GetInteger();
	// A window that carries MSAA needs nothing, a VR eye or virtual screen
	// standing in for the window keeps one sample, and a render texture
	// carries its own.
	if ( !r_glWindowViewMultisample.GetBool() || samples <= 1 || viewDef == NULL || viewDef->viewEntitys == NULL
			|| backEnd.renderTexture != NULL || R_DefaultFramebufferHandle() != 0
			|| R_WindowCarriesMultisampling() || R_DefaultFramebufferSamples() != 0
			|| glBlitFramebuffer == NULL || glBindFramebuffer == NULL ) {
		static int printedWindowSamples = 0;
		if ( r_glWindowViewMultisample.GetInteger() == 2 && backEnd.renderTexture == NULL
				&& R_DefaultFramebufferHandle() == 0 && R_DefaultFramebufferSamples() > 1
				&& printedWindowSamples != R_DefaultFramebufferSamples() ) {
			printedWindowSamples = R_DefaultFramebufferSamples();
			glBindFramebuffer( GL_FRAMEBUFFER, 0 );
			RB_WindowView_PrintSamplePositions( "the window's", printedWindowSamples, false );
			// that bind went around the state cache
			R_GLStateCache_InvalidateAll( "window view sample print" );
		}
		if ( r_glWindowViewMultisample.GetInteger() == 2 && viewDef != NULL && viewDef->viewEntitys != NULL ) {
			common->Printf( "GL window view: skipped %dx%d (samples %d, render texture %d, stand-in %d, window carries %d, window samples %d)\n",
				viewDef->viewport.x2 - viewDef->viewport.x1 + 1, viewDef->viewport.y2 - viewDef->viewport.y1 + 1, samples,
				backEnd.renderTexture != NULL ? 1 : 0, R_DefaultFramebufferHandle() != 0 ? 1 : 0,
				R_WindowCarriesMultisampling() ? 1 : 0, R_DefaultFramebufferSamples() );
		}
		return;
	}

	// the part of the view that lands in the window (a capture tile can hang over its edge)
	const int x0 = Max( 0, tr.viewportOffset[0] + viewDef->viewport.x1 );
	const int y0 = Max( 0, tr.viewportOffset[1] + viewDef->viewport.y1 );
	const int x1 = Min( glConfig.vidWidth, tr.viewportOffset[0] + viewDef->viewport.x2 + 1 );
	const int y1 = Min( glConfig.vidHeight, tr.viewportOffset[1] + viewDef->viewport.y2 + 1 );
	if ( x1 <= x0 || y1 <= y0 ) {
		return;
	}
	if ( !RB_WindowView_EnsureTarget( glConfig.vidWidth, glConfig.vidHeight, samples ) ) {
		return;
	}
	// a window that could not be copied into this target is not tried again
	// on this context (r_glWindowViewMultisample 2 still tries every view)
	if ( rbWindowViewSeedRefusedTarget == rbWindowViewRenderTexture
			&& rbWindowViewSeedRefusedGen == tr.glContextGeneration
			&& r_glWindowViewMultisample.GetInteger() < 2 ) {
		return;
	}

	state.x = x0;
	state.y = y0;
	state.width = x1 - x0;
	state.height = y1 - y0;
	static int rbWindowViewSeedVerifiedGen = -1;
	static const idRenderTexture *rbWindowViewSeedVerifiedTarget = NULL;
	const bool verifySeed = ( rbWindowViewSeedVerifiedGen != tr.glContextGeneration )
		|| ( rbWindowViewSeedVerifiedTarget != rbWindowViewRenderTexture )
		|| ( r_glWindowViewMultisample.GetInteger() >= 2 );
	if ( verifySeed ) {
		GL_CheckErrors();
	}
	glBindFramebuffer( GL_FRAMEBUFFER, 0 );
	state.windowBuffer = backEnd.glState.currentWindowDrawBuffer != 0
		? static_cast<GLint>( backEnd.glState.currentWindowDrawBuffer )
		: GL_BACK;
	glReadBuffer( state.windowBuffer );
	glBindFramebuffer( GL_DRAW_FRAMEBUFFER, rbWindowViewRenderTexture->GetDeviceHandle() );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	RB_WindowView_MirrorSamplePositions( rbWindowViewRenderTexture->GetDeviceHandle(), samples );
	RB_WindowView_Blit( state );
	const bool seeded = !verifySeed || ( glGetError() == GL_NO_ERROR );
	if ( seeded ) {
		rbWindowViewSeedVerifiedGen = tr.glContextGeneration;
		rbWindowViewSeedVerifiedTarget = rbWindowViewRenderTexture;
		R_SetDefaultRenderTarget( rbWindowViewRenderTexture );
	} else {
		rbWindowViewSeedRefusedTarget = rbWindowViewRenderTexture;
		rbWindowViewSeedRefusedGen = tr.glContextGeneration;
	}
	const bool standing = seeded && R_GetDefaultRenderTarget() == rbWindowViewRenderTexture;
	if ( !standing ) {
		R_SetDefaultRenderTarget( NULL );
	}
	// The seed bound framebuffers around the state cache, which would skip
	// BindNull's bind when it last recorded that framebuffer itself.
	R_GLStateCache_InvalidateAll( "window view seed" );
	idRenderTexture::BindNull();
	if ( standing ) {
		R_SetDefaultDrawAndReadBuffers();
	} else {
		glDrawBuffer( state.windowBuffer );
		glReadBuffer( state.windowBuffer );
		RB_WindowView_Refuse( "the window could not be copied into the target" );
		return;
	}
	state.active = true;
	state.captured = viewDef->isSubview;
	if ( r_glWindowViewMultisample.GetInteger() == 2 ) {
		common->Printf( "GL window view: %dx%d at %d,%d with %d samples (subview %d)\n",
			state.width, state.height, state.x, state.y, samples, viewDef->isSubview ? 1 : 0 );
	}
}

/*
====================
RB_WindowView_End

Resolves the view's rectangle back into the window, the way a multisampled
window's samples reached their reader:

- A subview is copied into a texture next (a remote camera, a mirror). That
  copy read a multisampled window with glCopyTexSubImage2D, a plain average of
  the samples. So the samples are averaged into a single-sample target of the
  same format first, as every other multisampled target here is resolved, and
  that is copied to the window.
- Any other view stays in the window (a GUI renderDef window) and was
  downsampled by the window system when the frame was read or presented. A
  blit straight from the multisampled target into the window is that same
  downsample, with whatever weighting the driver gives it (NVIDIA's
  gamma-correct antialiasing).
====================
*/
static void RB_WindowView_End( rbWindowViewState_t &state ) {
	if ( !state.active ) {
		return;
	}
	state.active = false;
	R_SetDefaultRenderTarget( NULL );
	if ( rbWindowViewRenderTexture != NULL && rbWindowViewResolveRenderTexture != NULL ) {
		glBindFramebuffer( GL_READ_FRAMEBUFFER, rbWindowViewRenderTexture->GetDeviceHandle() );
		glReadBuffer( GL_COLOR_ATTACHMENT0 );
		if ( state.captured ) {
			glBindFramebuffer( GL_DRAW_FRAMEBUFFER, rbWindowViewResolveRenderTexture->GetDeviceHandle() );
			glDrawBuffer( GL_COLOR_ATTACHMENT0 );
			RB_WindowView_Blit( state );
			glBindFramebuffer( GL_READ_FRAMEBUFFER, rbWindowViewResolveRenderTexture->GetDeviceHandle() );
			glReadBuffer( GL_COLOR_ATTACHMENT0 );
		}
		glBindFramebuffer( GL_DRAW_FRAMEBUFFER, 0 );
		glDrawBuffer( state.windowBuffer );
		RB_WindowView_Blit( state );
		// as in RB_WindowView_Begin, these binds went around the state cache
		R_GLStateCache_InvalidateAll( "window view resolve" );
	}
	idRenderTexture::BindNull();
	glDrawBuffer( state.windowBuffer );
	glReadBuffer( state.windowBuffer );
}

/*
=============
RB_STD_DrawView

=============
*/
bool RB_GLSLInteractionsOwnedByModernPath( void ) {
	return backEnd.viewDef != NULL
		&& R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_ARB2_INTERACTION, backEnd.viewDef );
}

void	RB_STD_DrawView( void ) {
	drawSurf_t	 **drawSurfs;
	int			numDrawSurfs;

	RB_LogComment( "---------- RB_STD_DrawView ----------\n" );

	backEnd.depthFunc = GLS_DEPTHFUNC_EQUAL;
	RB_GLPBR_BeginView();

	drawSurfs = (drawSurf_t **)&backEnd.viewDef->drawSurfs[0];
	numDrawSurfs = backEnd.viewDef->numDrawSurfs;
	rbLightGridInlineSubmittedThisView = false;
	rbLightGridDepthCompareAvailable = false;
	rbLightGridDepthCompareWidth = 0;
	rbLightGridDepthCompareHeight = 0;

	RB_MarkPortalSkyBackdropForSceneTarget( backEnd.viewDef );

	// Retained across views (RB_STD_DrawView is the single, non-recursive
	// RC_DRAW_VIEW handler) so its rect-restore list and hash keep their storage
	// instead of churning the heap every 3D view; RB_ClearSceneScaleState resets
	// the contents each view. Aliased so the name stays the same for all uses.
	static rbSceneScaleState_t g_sceneScaleState;
	rbSceneScaleState_t &sceneScaleState = g_sceneScaleState;
	RB_ClearSceneScaleState( sceneScaleState );
	const bool rootSceneRenderTargetRequested = RB_SceneRenderTargetRequested();
	const bool inlineSubviewSceneRenderTargetRequested = RB_InlineSubviewSceneRenderTargetRequested();
	int feedbackTargetWidth = 0;
	int feedbackTargetHeight = 0;
	int feedbackEffectivePercent = RB_SCREEN_FRACTION_NATIVE;
	const bool feedbackSceneTargetScalingRequested =
		RB_FeedbackSceneTargetScalingExtent( backEnd.viewDef,
			feedbackTargetWidth, feedbackTargetHeight,
			feedbackEffectivePercent );
	const viewDef_t *portalSkySceneTargetView = RB_PortalSkySceneTargetView( backEnd.viewDef );
	if ( portalSkySceneTargetView != NULL ) {
		RB_MarkSceneRenderTargetPreserveFarDepth( portalSkySceneTargetView );
	}
	const viewDef_t *sceneTargetView = inlineSubviewSceneRenderTargetRequested
		? backEnd.viewDef->superView
		: backEnd.viewDef;
	const bool sceneRenderTargetReady =
		( rootSceneRenderTargetRequested || inlineSubviewSceneRenderTargetRequested )
		&& RB_EnsureSceneRenderTexture( sceneTargetView );
	idImage *portalSkyBackdrop = sceneRenderTargetReady && rootSceneRenderTargetRequested
		? RB_CopyPortalSkyBackdrop( backEnd.viewDef ) : NULL;
	if ( sceneRenderTargetReady ) {
		backEnd.renderTexture = rbSceneRenderTexture;
		RB_BeginSceneScaling( sceneScaleState, sceneTargetView );
	} else if ( feedbackSceneTargetScalingRequested ) {
		// The game owns this scene/post target and will composite it to the
		// native backbuffer later. Map native view/scissor coordinates into the
		// latched target, but do not steal ownership or present it here.
		RB_BeginSceneScalingToExtent( sceneScaleState,
			feedbackTargetWidth, feedbackTargetHeight,
			feedbackEffectivePercent );
	}
	if ( rootSceneRenderTargetRequested && !sceneRenderTargetReady ) {
		// Temporal jitter is valid only when a later reconstruction pass owns the
		// image. If target allocation failed, draw the direct compatibility path
		// with the projection centered before any world work reaches the backbuffer.
		RB_RecenterDirectTemporalProjection( sceneScaleState, backEnd.viewDef );
	}

	// A 3D view left to draw straight to a single-sample window gets a
	// multisampled stand-in for it.
	rbWindowViewState_t windowView;
	windowView.active = false;
	if ( !sceneRenderTargetReady ) {
		RB_WindowView_Begin( backEnd.viewDef, windowView );
	} else if ( r_glWindowViewMultisample.GetInteger() == 2 && backEnd.viewDef->viewEntitys != NULL ) {
		common->Printf( "GL window view: %dx%d drawn in the renderer's scene target (%d samples, inline subview %d)\n",
			backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1, backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1,
			rbSceneRenderTextureSamples, inlineSubviewSceneRenderTargetRequested ? 1 : 0 );
	}

	// If we have a backend rendertexture, assign it here.
	if (backEnd.renderTexture)
	{
		backEnd.renderTexture->MakeCurrent();
	}
	if ( sceneRenderTargetReady ) {
		RB_BeginSceneRenderTargetFrame();
	}
	RB_DrawPortalSkyBackdrop( portalSkyBackdrop );

	// gfxInfo reports the MSAA this scene got: the color samples of the render
	// texture it drew into (the game's forward target, the renderer's own scene
	// target, or a VR frame's eye texture standing in for the window) or the
	// window's. Without multisample textures (Apple's GL 2.1 context) every
	// render texture is single-sample, so only a scene drawn straight into the
	// window framebuffer is multisampled. Captures keep the gameplay frame's
	// record: a levelshot, envshot or light-grid view bypasses the game's target.
	if ( RB_IsMainScenePostProcessView( backEnd.viewDef )
			&& !tr.takingScreenshot && tr.tiledViewport[0] == 0 ) {
		idRenderTexture *sceneTarget = backEnd.renderTexture != NULL
			? backEnd.renderTexture : R_GetDefaultRenderTarget();
		const idImage *sceneColor = sceneTarget != NULL && sceneTarget->GetNumColorImages() > 0
			? sceneTarget->GetColorImage( 0 ) : NULL;
		backEnd.mainSceneTargetContext = tr.glContextGeneration;
		backEnd.mainSceneTargetIsWindow = ( sceneTarget == NULL );
		backEnd.mainSceneTargetSamples = sceneColor != NULL ? Max( 0, sceneColor->GetOpts().numMSAASamples ) : 0;
	}
	// FPS-05: the count the main scene draws with, for the settings page; it
	// changes only when the record above does.
	if ( backEnd.mainSceneTargetContext == tr.glContextGeneration ) {
		extern void R_PublishMainSceneSamples( int samples );
		const int drawnSamples = backEnd.mainSceneTargetIsWindow ? R_DefaultFramebufferSamples()
			: backEnd.mainSceneTargetSamples;
		if ( drawnSamples >= 0 ) {
			R_PublishMainSceneSamples( drawnSamples );
		}
	}

	RB_DisplaySpecialEffects( backEnd.viewDef->viewEntitys, true );

	// clear the z buffer, set the projection matrix, etc
	RB_BeginDrawingView();
	const idRenderTexture *viewDepthTarget = backEnd.renderTexture;
	RB_CaptureSSAOWorldDepthImage( drawSurfs, numDrawSurfs );
	RB_CaptureCelWorldDepthImage( drawSurfs, numDrawSurfs );

	// decide how much overbrighting we are going to do
	RB_DetermineLightScale();

	// fill the depth buffer and clear color buffer to black except on
	// subviews
	if ( R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_DEPTH, backEnd.viewDef ) ) {
		R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_DEPTH );
	} else {
		RB_STD_FillDepthBuffer( drawSurfs, numDrawSurfs );
	}
	RB_PrepareSSAOIndirectField();
	RB_PrepareLightGridDepthTexture();
	RB_DisplaySpecialEffects( backEnd.viewDef->viewEntitys, false );

	// main light renderer
	RB_Volumetric_GL_BeginView( backEnd.viewDef );
	if ( R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_ARB2_INTERACTION, backEnd.viewDef ) ) {
		R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_ARB2_INTERACTION );
		RB_Volumetric_GL_DeclineView( "modern-interaction-owner" );
		if ( R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_SHADOW_MAP, backEnd.viewDef ) ) {
			R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_SHADOW_MAP );
		}
		if ( R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_STENCIL_SHADOW, backEnd.viewDef ) ) {
			R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_STENCIL_SHADOW );
		}
	} else {
		RB_ARB2_DrawInteractions();
	}

	// one-shot once a view has actually lit something, so a reporter log says
	// how many surfaces took the Apple GL 2.1 GLSL corridor instead of only
	// which fallback pair was armed
	RB_ReportAppleGL21RouteCounters();

	if ( RB_ARB2InteractionBypassActive() ) {
		RB_RecordARB2InteractionBypassFramePhase( RENDERER_STARTUP_PHASE_ARB2_INTERACTION_BYPASS_LIGHT_SCALE_SKIPPED );
	} else {
		RB_RecordARB2InteractionBypassFramePhase( RENDERER_STARTUP_PHASE_ARB2_INTERACTION_BYPASS_LIGHT_SCALE );

		// disable stencil shadow test
		glStencilFunc( GL_ALWAYS, 128, 255 );

		// uplight the entire screen to crutch up not having better blending range
		RB_STD_LightScale();
	}

	if ( r_portalsDistanceCull.GetBool() && backEnd.viewDef->viewEntitys && backEnd.viewDef->renderWorld != NULL ) {
		backEnd.viewDef->renderWorld->RenderPortalFades();
	}

	// GUI output created by R_RenderGuiSurf is sorted before the normal world
	// ambient ranges. Preflight and commit it here, after classic lighting but
	// before either ambient walk; failure leaves every tagged drawSurf for the
	// unchanged legacy filters below.
	if ( r_rendererSharedInWorldGui.GetBool() ) {
		(void)RB_DrawSharedInWorldGuiView( backEnd.viewDef );
	}

	// Decide complete ambient/material ownership once, before either authored
	// phase changes the framebuffer. A rejected view retains both untouched
	// classic walks; a committed view can no longer fall back between phases.
	const bool sharedWorldAmbientOwned =
		r_rendererSharedWorldAmbient.GetBool()
		&& RB_PrepareSharedWorldAmbientView( backEnd.viewDef );

	// Draw the non-light dependent base shading that retail Q4 submits before
	// fog: opaque, decal, and far-sort surfaces. Medium/close translucent
	// surfaces are held until after fog so additive BSE layers are not painted
	// over by fog volumes that only owned the opaque scene depth.
	const int processed = RB_STD_FindPostProcessStart( drawSurfs, numDrawSurfs );
	const bool ambientLegacySkipped = !sharedWorldAmbientOwned
		&& R_ModernGLExecutor_LegacyPassCanSkipForView(
			RENDER_PASS_AMBIENT, backEnd.viewDef );
	const bool preFogFeedback = ambientLegacySkipped && RB_HasLegacyFeedbackDrawSurfs( drawSurfs, processed, RB_DrawSurfIsPreFogMaterialPass );
	const bool postFogFeedback = ambientLegacySkipped && RB_HasLegacyFeedbackDrawSurfs( drawSurfs, processed, RB_DrawSurfIsPostFogMaterialPass );
	const bool classicOverlays = ambientLegacySkipped && R_ModernGLExecutor_ClassicOverlaysPending( backEnd.viewDef );
	const bool classicPreFogAmbient = ambientLegacySkipped && R_ModernGLExecutor_ClassicPreFogAmbientPending( backEnd.viewDef );
	const bool classicPostFogAmbient = ambientLegacySkipped && R_ModernGLExecutor_ClassicPostFogAmbientPending( backEnd.viewDef );
	if ( sharedWorldAmbientOwned ) {
		RB_DrawSharedWorldAmbientPhase(
			CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG );
	} else if ( ambientLegacySkipped ) {
		if ( preFogFeedback || postFogFeedback || classicOverlays || classicPreFogAmbient || classicPostFogAmbient ) {
			R_ModernGLExecutor_ComposeVisibleSceneForPost();
			backEnd.currentRenderCopied = false;
			backEnd.currentDepthCopied = false;
			if ( preFogFeedback || classicOverlays || classicPreFogAmbient ) {
				RB_STD_DrawShaderPasses( drawSurfs, processed,
					( classicOverlays || classicPreFogAmbient ) ? RB_DrawSurfNeedsPreFogLegacyDraw : RB_DrawSurfNeedsPreFogLegacyFeedback );
			}
		}
		R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_AMBIENT );
	} else if ( processed > 0 ) {
		// Keep authored post-process surfaces out of the ambient/material pass.
		// Some pre-post materials legitimately populate _currentRender; if the
		// full list is submitted here, SS_POST_PROCESS surfaces can consume that
		// stale pre-light-grid copy before the indirect overlay has been added.
		RB_STD_DrawShaderPasses( drawSurfs, processed, RB_DrawSurfIsPreFogMaterialPass );
	}

	// Modern visible color/depth must be handed back before legacy overlay
	// passes, otherwise the later composition overwrites those contributions.
	R_ModernGLExecutor_ComposeVisibleSceneForPost();

	// Add precomputed indirect diffuse from irradiance-volume atlases after
	// ambient/material shading. This matches the render graph and keeps the
	// baked contribution visible instead of letting later material passes bury
	// it.
	if ( R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_LIGHT_GRID, backEnd.viewDef ) ) {
		R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_LIGHT_GRID );
	} else {
		RB_STD_LightGridIndirect();
	}

	RB_RecordARB2InteractionBypassFramePhase( RENDERER_STARTUP_PHASE_ARB2_INTERACTION_BYPASS_AMBIENT_RESCUE );

	// Apply a configurable brightness floor after ambient/material passes.
	RB_STD_ForceAmbient();

	// Player readability overlays go on top of the finished shading. The light
	// grid overlay and the ambient floor both lift the whole frame, so running
	// this earlier washed the outline out by exactly the amount the player had
	// turned their brightness up.
	RB_STD_DrawPlayerVisibilityEffects( drawSurfs, processed );

	// Ink the cel silhouettes after every lighting contribution, so the ambient
	// floor and the indirect overlay cannot wash the outline back out.
	RB_STD_DrawCelOutlines( drawSurfs, processed );

	RB_RecordARB2InteractionBypassFramePhase( RENDERER_STARTUP_PHASE_ARB2_INTERACTION_BYPASS_FRAME_TAIL );

	// REN-09: the scattered light and the medium's attenuation over the
	// opaque scene, before fog, blend lights and translucent surfaces.
	RB_Volumetric_GL_Composite();

	// fog and blend lights
	const bool modernFogBlendOwned = R_ModernGLExecutor_LegacyPassCanSkipForView( RENDER_PASS_FOG_BLEND, backEnd.viewDef );
	const bool sharedFogBlendOwned = !modernFogBlendOwned && r_rendererSharedWorldFogBlend.GetBool()
		&& RB_ClassicFogBlend_PreflightView( backEnd.viewDef );
	if ( sharedFogBlendOwned ) {
		RB_ClassicFogBlend_DrawOwnedView( backEnd.viewDef );
		backEnd.currentRenderCopied = false;
		backEnd.currentDepthCopied = false;
	} else if ( modernFogBlendOwned ) {
		R_ModernGLExecutor_RecordLegacyPassSkipped( RENDER_PASS_FOG_BLEND );
	} else {
		RB_STD_FogAllLights();
		backEnd.currentRenderCopied = false;
		// Fog and blend lights write no depth, so a depth copy made before
		// them (the light grid's) still serves the surfaces drawn after.
		if ( !r_lightGridDepthOnDemand.GetBool() ) {
			backEnd.currentDepthCopied = false;
		}
	}

	// REN-09: the light scattered inside the fog volumes, over the fog.
	RB_Volumetric_GL_CompositeFog();

	if ( sharedWorldAmbientOwned ) {
		RB_DrawSharedWorldAmbientPhase(
			CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG );
	} else if ( ambientLegacySkipped ) {
		if ( postFogFeedback || classicPostFogAmbient ) {
			backEnd.currentRenderCopied = false;
			backEnd.currentDepthCopied = false;
			RB_STD_DrawShaderPasses( drawSurfs, processed,
				classicPostFogAmbient ? RB_DrawSurfNeedsPostFogLegacyDraw : RB_DrawSurfNeedsPostFogLegacyFeedback );
		}
	} else if ( processed > 0 ) {
		RB_STD_DrawShaderPasses( drawSurfs, processed, RB_DrawSurfIsPostFogMaterialPass );
	}

	RB_ForgetFinishedDepthCopy();
	RB_CaptureSceneRenderTargetPreserveDepthImage();

	// Apply SSAO before bloom and tonemapping so indirect shadowing modulates the lit scene.
	RB_STD_SSAO();

	// Depth of field before motion blur and bloom, as a camera would.
	RB_STD_DepthOfField();

	// Apply camera motion blur before bloom.
	RB_STD_MotionBlur();

	// Apply scene bloom before authored post-process overlays that sample _currentRender.
	RB_STD_Bloom();

	// World cel edges land after bloom so the ink stays crisp instead of being
	// smeared by the blur of whatever it borders.
	RB_STD_CelWorldOutline();
	RB_ForgetFinishedDepthCopy();

	// now draw any post-processing effects using _currentRender
	if ( processed < numDrawSurfs ) {
		const int authoredPostCount = numDrawSurfs - processed;
		const classicCinematicPostDomainView_t *sharedAuthoredPostView =
			r_rendererSharedCinematicPost.GetBool()
				? R_ClassicCinematicPostDomain_FindAuthoredPostView(
					backEnd.viewDef )
				: NULL;
		// One rejected dynamic member rolls back its complete special-view
		// transaction. Later members must execute through the mature classic
		// path without reporting that already-recorded rollback a second time.
		const bool sharedAuthoredPost = sharedAuthoredPostView != NULL
			&& sharedAuthoredPostView->backendOutcome[
				CLASSIC_CINEMATIC_POST_BACKEND_GL]
				== CLASSIC_CINEMATIC_POST_BACKEND_UNRECORDED;
		if ( !sharedAuthoredPost || !RB_DrawSharedAuthoredPostView(
				backEnd.viewDef, drawSurfs, processed, authoredPostCount ) ) {
			RB_STD_DrawShaderPasses( drawSurfs + processed, authoredPostCount );
		}
	}

// openQ4 BEGIN
	// Last thing that touches the world, so everything in it is seen through the water - but still
	// inside the 3D view, so the HUD, menus and debug tools stay dry.
	RB_STD_Underwater();
// openQ4 END

	RB_RenderDebugTools( drawSurfs, numDrawSurfs );

	// Restore frontend-native view and packet scissors before the temporal pass
	// builds normalized reactive regions. The source scene dimensions remain in
	// sceneScaleState and the render texture itself for spatial/temporal resolve.
	RB_RestoreSceneScaling( sceneScaleState );
	if ( rootSceneRenderTargetRequested && RB_IsSceneRenderTexture( backEnd.renderTexture ) ) {
		if ( !RB_PresentBackendTemporalScene() ) {
			RB_PresentSceneRenderTargetToBackBuffer( sceneScaleState );
		}
	}
	RB_RestoreDirectTemporalProjection( sceneScaleState, backEnd.viewDef );

	if ( inlineSubviewSceneRenderTargetRequested
		&& RB_IsSceneRenderTexture( backEnd.renderTexture ) ) {
		backEnd.renderTexture = NULL;
		idRenderTexture::BindNull();
	}

	// resolve a window view's rectangle back into the window
	RB_WindowView_End( windowView );

	RB_CapturePortalSkyBackdrop( backEnd.viewDef );
	if ( backEnd.viewDef->viewEntitys != NULL && viewDepthTarget != NULL ) {
		rbSceneTargetDepthViewTarget = viewDepthTarget;
		rbSceneTargetDepthView = backEnd.viewDef;
		rbSceneTargetDepthViewFrame = backEnd.frameCount;
	}

// jmarshall - stupid OpenGL
	GL_State(GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO);
// jmarshall end
}
