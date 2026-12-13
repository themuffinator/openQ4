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




#include "tr_local.h"
#include "VolumetricLighting.h"
#if !defined( OPENQ4_RENDERER_VK_MODULE ) && !defined( OPENQ4_RENDERER_GLES_MODULE )
#include "draw_pbr.h"
#endif
#include "OpenGL/FramebufferSamples.h"
#include "LevelShotDepth.h"
#include "RendererResourceSettings.h"
#include "../imagetools/DXT/DXTCodec.h"
#include "CelShading.h"
#include "RendererBootstrap.h"
#include "RendererModule.h"
#include "RenderModuleAPI.h"
#include "GLDebugScope.h"
#include "GLStateCache.h"
#include "RendererBenchmarks.h"
#include "RendererMetrics.h"
#include "RendererUpload.h"
#include "RendererContracts.h"
#include "RenderGraph.h"
#include "RenderGraphResources.h"
#include "MaterialResourceTable.h"
#include "PBRNativeContract.h"
#include "ClassicGuiDomain.h"
#include "ClassicCinematicPostDomain.h"
#include "ClassicSpecialFrameDomain.h"
#include "ClassicWorldAmbientDomain.h"
#include "ClassicInteractionDomain.h"
#include "ClassicFogBlendDomain.h"
#include "ClassicSubviewDomain.h"
#include "ClassicDeformDomain.h"
#include "GeometryResources.h"
#include "ScenePackets.h"
#include "ModernClusteredLighting.h"
#include "ModernGLExecutor.h"
#include "ModernGLDrawPlan.h"
#include "ModernGLShaderLibrary.h"
#include "ModernGLSubmitPlan.h"
#include "ModernLightImageAtlas.h"
#include "ModernShadowPlanner.h"
#include "../framework/RenderDoc.h"
#include "../framework/declEntityDef.h"
#if defined(__APPLE__)
#include <execinfo.h>
#include <TargetConditionals.h>
#endif

// Detect the Microsoft software OpenGL wrapper and guide the user toward
// installing proper vendor drivers.
#ifdef _WIN32
#include "../sys/win32/win_local.h"
#endif

// functions that are not called every frame

static bool r_recoverableRendererRestart = false;
static bool r_forceWindowRendererRestart = false;
static bool r_recoverableRendererRestore = false;
static const renderWindowRequest_t *r_recoverableWindowRequest = NULL;
// Only Init opens this gate. Device success closes it permanently until a full
// renderer Init, so a normal ShutdownOpenGL cannot masquerade as cold recovery.
static bool r_initialRendererDevicePending = false;

struct rendererRestartFailure_t {
	idStr reason;
	explicit rendererRestartFailure_t( const char *text ) : reason( text ) {}
};

bool R_IsRecoverableRendererRestart( void ) { return r_recoverableRendererRestart; }
bool R_ForceWindowForRendererRestart( void ) { return r_forceWindowRendererRestart; }
const renderWindowRequest_t *R_GetRecoverableWindowRequest( void ) { return r_recoverableWindowRequest; }
void R_RejectRecoverableRendererRestart( const char *reason ) {
	if ( r_recoverableRendererRestart ) throw rendererRestartFailure_t( reason );
}

static bool R_RendererRestartError( char *error, int errorSize, const char *reason ) {
	if ( error != NULL && errorSize > 0 ) idStr::Copynz( error, reason, errorSize );
	return false;
}

static bool R_InitRendererDevice( bool legacyPolicy, bool forceWindow, char *error, int errorSize );

static void R_ErrorForUnsupportedCompatibilityOpenGL( void ) {
	common->Error( "%s", common->GetLanguageDict()->GetString( "#str_41106" ) );
}

bool R_CheckExtension( const char *name );
extern idCVar r_inhibitFragmentProgram;

static idStr g_missingRequiredOpenGLFeatures;

static void R_ClearMissingRequiredOpenGLFeatures( void ) {
	g_missingRequiredOpenGLFeatures.Clear();
}

static void R_RecordMissingRequiredOpenGLFeature( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return;
	}

	if ( g_missingRequiredOpenGLFeatures.Length() > 0 ) {
		g_missingRequiredOpenGLFeatures += ", ";
	}
	g_missingRequiredOpenGLFeatures += name;
}

static bool R_CheckRequiredExtension( const char *name ) {
	const bool available = R_CheckExtension( const_cast<char *>( name ) );
	if ( !available ) {
		// These "required" features are the fixed-function and ARB-assembly
		// extensions the legacy ARB2 path is built on. A profile that removed
		// fixed-function cannot report them by definition, so their absence is
		// expected rather than fatal: such a context is served by the modern
		// programmable path, and RendererCaps_SupportsTier already refuses the
		// legacy tier for it. Applies to OpenGL ES at any version and to a
		// desktop core profile.
		if ( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES
			|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE ) {
			return false;
		}
		R_RecordMissingRequiredOpenGLFeature( name );
	}
	return available;
}

static bool R_IsMicrosoftGDIGenericOpenGL( const char *vendor, const char *renderer ) {
	if ( renderer == NULL || renderer[0] == '\0' ) {
		return false;
	}
	if ( idStr::FindText( renderer, "GDI Generic", false ) == -1 ) {
		return false;
	}
	return vendor == NULL || vendor[0] == '\0' || idStr::FindText( vendor, "Microsoft", false ) != -1;
}

static void R_ErrorForMissingRequiredOpenGLFeatures( void ) {
	common->Printf(
		"Active OpenGL context: GL_VENDOR='%s' GL_RENDERER='%s' GL_VERSION='%s'\n",
		glConfig.vendor_string != NULL ? glConfig.vendor_string : "unknown",
		glConfig.renderer_string != NULL ? glConfig.renderer_string : "unknown",
		glConfig.version_string != NULL ? glConfig.version_string : "unknown" );

	if ( g_missingRequiredOpenGLFeatures.Length() > 0 ) {
		common->Printf(
			"Missing required OpenGL features: %s\n",
			g_missingRequiredOpenGLFeatures.c_str() );
	}

	if ( RenderDoc_IsInjected() ) {
		common->Printf(
			"RenderDoc detected during OpenGL initialization.\n"
			"openQ4 currently requires OpenGL compatibility / ARB2-era features "
			"that are unavailable in the injected context.\n" );
		R_ErrorForUnsupportedCompatibilityOpenGL();
	}

	if ( R_IsMicrosoftGDIGenericOpenGL( glConfig.vendor_string, glConfig.renderer_string ) ) {
		common->Printf(
			"Microsoft GDI Generic software OpenGL (%s / %s / %s) was selected instead of a hardware GPU OpenGL driver.\n"
			"On Windows this usually means the active GPU's OpenGL driver failed to initialize (for example after a display driver reset/TDR), "
			"hybrid-GPU routing selected an unavailable GPU, or vendor OpenGL drivers are not installed.\n"
			"Check your Intel/NVIDIA/AMD graphics drivers and Windows Graphics Settings GPU preference for this executable, "
			"or launch with Vulkan (+set r_renderApi vulkan).\n",
			glConfig.vendor_string != NULL ? glConfig.vendor_string : "unknown",
			glConfig.renderer_string != NULL ? glConfig.renderer_string : "unknown",
			glConfig.version_string != NULL ? glConfig.version_string : "unknown" );
		common->Error( "%s", common->GetLanguageDict()->GetString( "#str_234153" ) );
	}

	common->Error( "%s", common->GetLanguageDict()->GetString( "#str_06780" ) );
}

static bool R_CheckGLSLProgramExtensions() {
	return R_CheckExtension( "GL_ARB_shader_objects" )
		&& R_CheckExtension( "GL_ARB_vertex_shader" )
		&& R_CheckExtension( "GL_ARB_fragment_shader" )
		&& R_CheckExtension( "GL_ARB_shading_language_100" );
}

static bool R_HasARBMultitextureEntryPoints() {
	return glActiveTextureARB != NULL
		&& glClientActiveTextureARB != NULL
		&& glMultiTexCoord2fARB != NULL;
}

static bool R_HasARBBufferObjectEntryPoints() {
	return glBindBufferARB != NULL
		&& glDeleteBuffersARB != NULL
		&& glGenBuffersARB != NULL
		&& glBufferDataARB != NULL;
}

static bool R_HasARBVertexBufferObjectEntryPoints() {
	return R_HasARBBufferObjectEntryPoints()
		&& glBufferSubDataARB != NULL;
}

static bool R_HasARBPixelBufferObjectEntryPoints() {
	return R_HasARBBufferObjectEntryPoints()
		&& glMapBufferARB != NULL
		&& glUnmapBufferARB != NULL;
}

static bool R_HasARBProgramEntryPoints() {
	return glBindProgramARB != NULL
		&& glProgramStringARB != NULL
		&& glProgramEnvParameter4fvARB != NULL
		&& glProgramLocalParameter4fvARB != NULL
		&& glVertexAttribPointerARB != NULL
		&& glEnableVertexAttribArrayARB != NULL
		&& glDisableVertexAttribArrayARB != NULL;
}

static bool R_HasGLSLProgramEntryPoints() {
	return glCreateShaderObjectARB != NULL
		&& glShaderSourceARB != NULL
		&& glCompileShaderARB != NULL
		&& glGetObjectParameterivARB != NULL
		&& glGetInfoLogARB != NULL
		&& glCreateProgramObjectARB != NULL
		&& glAttachObjectARB != NULL
		&& glDetachObjectARB != NULL
		&& glBindAttribLocationARB != NULL
		&& glLinkProgramARB != NULL
		&& glUseProgramObjectARB != NULL
		&& glGetUniformLocationARB != NULL
		&& glUniform1fARB != NULL
		&& glUniform1fvARB != NULL
		&& glUniform1iARB != NULL
		&& glUniform2fvARB != NULL
		&& glUniform3fvARB != NULL
		&& glUniform4fvARB != NULL
		&& glUniformMatrix4fvARB != NULL
		&& glVertexAttribPointerARB != NULL
		&& glEnableVertexAttribArrayARB != NULL
		&& glDisableVertexAttribArrayARB != NULL
		&& glDeleteObjectARB != NULL;
}

static bool R_CanUseGLSLPrograms() {
	if ( r_inhibitFragmentProgram.GetBool() ) {
		return false;
	}

	if ( cvarSystem->GetCVarInteger( "net_serverDedicated" ) != 0 ) {
		return false;
	}

	if ( !glConfig.ARBVertexProgramAvailable || !glConfig.ARBFragmentProgramAvailable ) {
		return false;
	}

	if ( !R_CheckGLSLProgramExtensions() ) {
		return false;
	}

	if ( !R_HasGLSLProgramEntryPoints() ) {
		common->Printf( "X..GLSL shader object entry points incomplete\n" );
		return false;
	}

	return true;
}

#ifdef OPENQ4_RENDERER_VK_MODULE
thread_local glconfig_t glConfig;
#else
glconfig_t	glConfig;
#endif

const char *r_rendererArgs[] = { "best", "arb2", "modern", "glesd3", "arb", "Cg", "exp", "nv10", "nv20", "r200", NULL };
const char *r_glTierArgs[] = { "auto", "legacy", "gl33", "gl41", "gl43", "gl45", "gl46", NULL };
const char *r_rendererBenchmarkPresetArgs[] = { "low", "baseline", "modern", "high-end", NULL };
const char *r_multiSamplesArgs[] = { "0", "2", "4", "8", "16", NULL };

idCVar r_inhibitFragmentProgram( "r_inhibitFragmentProgram", "0", CVAR_RENDERER | CVAR_BOOL, "ignore the fragment program extension" );
idCVar r_glDriver( "r_glDriver", "", CVAR_RENDERER, "\"opengl32\", etc." );
idCVar r_useLightPortalFlow( "r_useLightPortalFlow", "1", CVAR_RENDERER | CVAR_BOOL, "use a more precise area reference determination" );
// Where multisample textures are missing (Apple's OpenGL 2.1 context) the
// window is the only MSAA there is, so that platform keeps it by default.
#if defined( __APPLE__ )
#define R_GL_WINDOW_MULTISAMPLE_DEFAULT "1"
#else
#define R_GL_WINDOW_MULTISAMPLE_DEFAULT "0"
#endif
idCVar r_glWindowMultisample( "r_glWindowMultisample", R_GL_WINDOW_MULTISAMPLE_DEFAULT, CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
	"OpenGL: 0 = the window is single-sample and 3D views are multisampled in render targets, so r_multiSamples applies to the running renderer; 1 = the window itself is created with r_multiSamples samples, and an MSAA change needs a renderer restart. Read when the renderer starts; OpenGL ES always uses 1" );
// Latched when the device creates its window.
static bool r_windowCarriesMultisampling = false;
bool R_WindowCarriesMultisampling( void ) {
	return r_windowCarriesMultisampling;
}
int R_WindowMultiSamplesForNewDevice( void );

idCVar r_multiSamples( "r_multiSamples", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "MSAA sample count: 0 = off, 2/4/8/16 = supported quality steps", 0, 16, idCmdSystem::ArgCompletion_String<r_multiSamplesArgs> );
idCVar r_multiSamplesEffective( "r_multiSamplesEffective", "-1", CVAR_RENDERER | CVAR_ROM | CVAR_INTEGER,
	"samples the last main scene drew with (-1 before one has drawn); below r_multiSamples where the renderer clamps it" );

/*
====================
R_PublishMainSceneSamples / R_CountMSAAResolve

FPS-05: the sample count the main scene actually drew with, for the settings
page and gfxInfo, written only when it changes; and the copies out of a
multisampled target each frame (each one a full resolve), which gfxInfo
reports for the last complete frame.
====================
*/
void R_PublishMainSceneSamples( int samples ) {
	samples = samples > 1 ? samples : 0;
	if ( r_multiSamplesEffective.GetInteger() != samples ) {
		r_multiSamplesEffective.SetInteger( samples );
	}
}

static int rbMSAAResolveFrame = -1;
static int rbMSAAResolves[2] = { 0, 0 };		// this frame: colour, depth
static int rbMSAAResolvesLast[2] = { -1, -1 };	// the last complete frame

void R_CountMSAAResolve( bool depth ) {
	if ( rbMSAAResolveFrame != backEnd.frameCount ) {
		if ( rbMSAAResolveFrame == backEnd.frameCount - 1 ) {
			rbMSAAResolvesLast[0] = rbMSAAResolves[0];
			rbMSAAResolvesLast[1] = rbMSAAResolves[1];
		} else {
			// frames in between had none
			rbMSAAResolvesLast[0] = rbMSAAResolvesLast[1] = 0;
		}
		rbMSAAResolves[0] = rbMSAAResolves[1] = 0;
		rbMSAAResolveFrame = backEnd.frameCount;
	}
	rbMSAAResolves[depth ? 1 : 0]++;
}

static void R_MSAAResolvesLastFrame( int &color, int &depth ) {
	if ( rbMSAAResolveFrame < 0 || backEnd.frameCount - rbMSAAResolveFrame > 1 ) {
		color = depth = 0;	// none for over a frame
	} else if ( rbMSAAResolveFrame == backEnd.frameCount - 1 ) {
		color = rbMSAAResolves[0];
		depth = rbMSAAResolves[1];
	} else {
		color = rbMSAAResolvesLast[0];
		depth = rbMSAAResolvesLast[1];
	}
}
idCVar r_postAA( "r_postAA", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "post AA mode: 0 = off, 1 = SMAA 1x medium, 2 = SMAA 1x high, 3 = SMAA 1x ultra, 4 = SMAA 1x colour-edge prototype", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_postAAStatePoisonTest( "r_postAAStatePoisonTest", "0", CVAR_RENDERER | CVAR_BOOL, "intentionally dirty GL texture/client state before SMAA post-AA draws for validation" );
idCVar r_pbrMaterials( "r_pbrMaterials", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "draw explicitly PBR-authored materials as PBR; 0 keeps their classic stages. Stock materials are never PBR" );
// Parallax occlusion mapping (REN-11): authored PBR heightMap materials and,
// on Vulkan, the retail Parallaxbump guide. Off draws both exactly as before.
idCVar r_parallaxOcclusion( "r_parallaxOcclusion", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "ray-marched parallax occlusion mapping for PBR materials with a heightMap, and on Vulkan for the retail Parallaxbump guide; 0 draws heightMap materials flat and keeps the retail single-step offset" );
idCVar r_parallaxSamples( "r_parallaxSamples", "32", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "most height samples one parallax ray takes, at grazing angles; a quarter of it at normal incidence, falling with distance", 8, 64, idCmdSystem::ArgCompletion_Integer<8,64> );
idCVar r_parallaxDistance( "r_parallaxDistance", "1536", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "view distance at which parallax has faded back to the flat surface; it fades over the last quarter", 64.0f, 16384.0f );
idCVar r_parallaxShadows( "r_parallaxShadows", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "trace a self-shadow ray through the height field toward each light for parallax surfaces" );
idCVar r_vkPBRSpecularAA( "r_vkPBRSpecularAA", "1", CVAR_RENDERER | CVAR_BOOL, "filter native Vulkan PBR roughness by shading-normal variance; disable only for comparison" );
idCVar r_pbrGeneratedLegacyFallback( "r_pbrGeneratedLegacyFallback", "1", CVAR_RENDERER | CVAR_BOOL, "allow development-only classic fallback generation for PBR-only materials" );
idCVar r_pbrDebug( "r_pbrDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "PBR debug view: 0=off, 1=albedo, 2=normal, 3=metallic, 4=roughness, 5=AO, 6=emissive, 7=state marker (green=PBR, magenta=contract mismatch)", 0, 7, idCmdSystem::ArgCompletion_Integer<0,7> );
idCVar r_pbrIBL( "r_pbrIBL", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable environment reflections and diffuse from authored reflection probes for explicitly PBR-authored materials (with r_pbrAnalyticEnvironment, the laboratory studio environment)" );
idCVar r_pbrProbeAsyncPrefilter( "r_pbrProbeAsyncPrefilter", "1", CVAR_RENDERER | CVAR_BOOL, "filter newly resident reflection probes on a background thread; the probe set keeps its analytic fallback until the result publishes on a later frame (screenshots wait for it). 0 filters on the frame that needs the probe, a stall of tens of milliseconds" );
// `pbrProbeSettle`: the next few frames finish every background probe filter
// as a screenshot does, ending early once nothing is pending. Tests and
// benchmarks use it to measure the settled state without depending on thread
// timing; the request expires so it can never pin later frames to it.
static int r_pbrProbeSettleUntilFrame = -1;
static const int R_PBR_PROBE_SETTLE_FRAMES = 3;
void R_PBRProbes_RequestSettle( void ) { r_pbrProbeSettleUntilFrame = tr.frameCount + R_PBR_PROBE_SETTLE_FRAMES; }
bool R_PBRProbes_SettleRequested( void ) { return r_pbrProbeSettleUntilFrame >= tr.frameCount; }
void R_PBRProbes_SettleDone( void ) { r_pbrProbeSettleUntilFrame = -1; }
static void R_PBRProbeSettle_f( const idCmdArgs &args ) {
	( void )args;
	R_PBRProbes_RequestSettle();
}
idCVar r_pbrIBLIntensity( "r_pbrIBLIntensity", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "PBR environment intensity", 0.0f, 4.0f );
idCVar r_pbrAnalyticEnvironment( "r_pbrAnalyticEnvironment", "0", CVAR_RENDERER | CVAR_BOOL, "laboratory mode: light PBR surfaces with the analytic studio environment where no authored probe applies; 0 leaves environment lighting to authored probes, baked light grids and the map's ambient lights" );
idCVar r_pbrInferFromLegacyMaterials( "r_pbrInferFromLegacyMaterials", "0", CVAR_RENDERER | CVAR_BOOL, "research-only legacy material reinterpretation; never used for stock rendering by default" );
idCVar r_pbrLinearScene( "r_pbrLinearScene", "0", CVAR_RENDERER | CVAR_BOOL, "laboratory mode: accumulate PBR radiance in a separate linear scene, encoded once per pixel; with r_hdrToneMap the whole view, classic surfaces included, is presented through the PBR filmic curve. 0 composites each PBR draw into Quake 4's display-referred framebuffer like classic lighting" );
idCVar r_bloom( "r_bloom", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable bloom post-process" );
idCVar r_bloomThreshold( "r_bloomThreshold", "0.45", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "bloom bright-pass threshold in scene-referred units", 0.0f, 16.0f );
idCVar r_bloomSoftKnee( "r_bloomSoftKnee", "0.15", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "relative bloom soft-threshold knee", 0.0f, 1.0f );
idCVar r_bloomIntensity( "r_bloomIntensity", "0.8", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "bloom contribution scale", 0.0f, 4.0f );
idCVar r_bloomRadius( "r_bloomRadius", "1.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "bloom sample radius scale", 0.1f, 8.0f );
idCVar r_bloomMipCount( "r_bloomMipCount", "5", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "number of bloom pyramid levels", 1, 5, idCmdSystem::ArgCompletion_Integer<1,5> );
idCVar r_ssao( "r_ssao", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable screen-space ambient occlusion" );
idCVar r_ssaoRadius( "r_ssaoRadius", "36.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "SSAO sampling radius in view-space units", 4.0f, 256.0f );
idCVar r_ssaoBias( "r_ssaoBias", "2.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "SSAO horizon bias in view-space units", 0.0f, 32.0f );
idCVar r_ssaoIntensity( "r_ssaoIntensity", "1.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "SSAO darkening strength", 0.0f, 4.0f );
idCVar r_ssaoPower( "r_ssaoPower", "1.6", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "SSAO response curve", 0.1f, 4.0f );
idCVar r_ssaoMaxDistance( "r_ssaoMaxDistance", "220.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "fade SSAO out past this view-space distance", 16.0f, 4096.0f );
idCVar r_ssaoSamples( "r_ssaoSamples", "20", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "depth samples per pixel for every r_ssaoMethod (32 also selects full resolution when r_ssaoResolution is 0)", 4, 32, idCmdSystem::ArgCompletion_Integer<4,32> );
idCVar r_ssaoDebug( "r_ssaoDebug", "0", CVAR_RENDERER | CVAR_BOOL, "visualize SSAO only" );
idCVar r_ssaoResolution( "r_ssaoResolution", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"SSAO resolution: 0 automatic (full at the maximum r_ssaoSamples, half below), 1 full, 2 half; r_ssaoMethod 3 (the reference) is always full", 0, 2,
	idCmdSystem::ArgCompletion_Integer<0,2> );

/*
====================
R_SSAOHalfResolution

Automatic keeps the maximum sample count (Ultra's 32) at full resolution and
draws lower counts, such as Quality's 20, at half resolution: at native
1440p the full-resolution pass was the largest single GPU cost of the Quality
frame. The performance presets own r_ssaoSamples, so they select this too.
Both renderers read it (OpenGL since FPS-04).
====================
*/
bool R_SSAOHalfResolution() {
	if ( R_SSAOMethod() == SSAO_METHOD_REFERENCE ) {
		// The reference is the comparison every other result is measured against.
		return false;
	}
	switch ( r_ssaoResolution.GetInteger() ) {
		case 1: return false;
		case 2: return true;
		default: return r_ssaoSamples.GetInteger() < 32;
	}
}

/*
====================
R_SSAOMethod

The ambient occlusion kernel of the occlusion pass (REN-10, ssaoMethod_t).
0 is the SSAO obscurance estimate the presets ship with. 1 is horizon-based
ambient occlusion (HBAO): per screen direction, the rises of the horizon above
the tangent plane, weighted evenly over directions. 2 is ground-truth ambient
occlusion (GTAO): a horizon search per slice and the cosine-weighted visible
arc between the horizons, the visibility native PBR's multi-bounce and
specular occlusion expect. 3 is a brute-force reference, cosine-weighted rays
marched through the depth buffer at full resolution and unfiltered, many
times GTAO's cost, for comparisons only. All four share the occlusion target,
filter, resolve and native PBR field, so the application (classic factor,
indirect-only PBR occlusion), MSAA, dynamic resolution, subviews and both
backends are the same. The r_ssao* cvars keep their names: every method is
screen-space ambient occlusion.
====================
*/
idCVar r_ssaoMethod( "r_ssaoMethod", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
	"ambient occlusion method when r_ssao is on: 0 SSAO (obscurance), 1 HBAO (horizon-based), 2 GTAO (ground-truth), 3 brute-force reference (developer comparison, very slow)",
	SSAO_METHOD_SSAO, SSAO_METHOD_COUNT - 1, idCmdSystem::ArgCompletion_Integer<SSAO_METHOD_SSAO, SSAO_METHOD_COUNT - 1> );
idCVar r_ssaoMultiBounceAlbedo( "r_ssaoMultiBounceAlbedo", "0.3", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"GTAO: the grey albedo classic surfaces bounce the light their occluders trap with (native PBR uses its own albedo); 0 turns multi-bounce off", 0.0f, 1.0f );

int R_SSAOMethod() {
	return idMath::ClampInt( SSAO_METHOD_SSAO, SSAO_METHOD_COUNT - 1, r_ssaoMethod.GetInteger() );
}

bool R_SSAOFiltered() {
	return R_SSAOMethod() != SSAO_METHOD_REFERENCE;
}

/*
====================
R_SSAOMethodInfo

x the method, y the pattern turn: under temporal AA (a jittered view) HBAO
and GTAO turn their sixteen sample patterns by a quarter pattern per frame,
so the history accumulates four times the directions; without it the
patterns hold still and nothing crawls. z the classic multi-bounce albedo,
GTAO only (HBAO's even weighting is not the visibility the fit expects).
====================
*/
void R_SSAOMethodInfo( const viewDef_t *viewDef, float info[4] ) {
	const int method = R_SSAOMethod();
	const bool temporal = ( method == SSAO_METHOD_HBAO || method == SSAO_METHOD_GTAO )
		&& viewDef != NULL && viewDef->temporalJitterEnabled;
	info[0] = static_cast<float>( method );
	info[1] = temporal ? 0.25f * static_cast<float>( tr.frameCount & 3 ) : 0.0f;
	info[2] = method == SSAO_METHOD_GTAO ? idMath::ClampFloat( 0.0f, 1.0f, r_ssaoMultiBounceAlbedo.GetFloat() ) : 0.0f;
	info[3] = 0.0f;
}
idCVar r_motionBlur( "r_motionBlur", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable subtle camera motion blur post-process" );
idCVar r_motionBlurStrength( "r_motionBlurStrength", "0.45", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "motion blur strength multiplier", 0.0f, 2.0f );
idCVar r_motionBlurMaxPixels( "r_motionBlurMaxPixels", "10", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "maximum motion blur radius in pixels", 0.0f, 64.0f );
idCVar r_motionBlurSamples( "r_motionBlurSamples", "8", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "number of motion blur gather samples", 1, 16, idCmdSystem::ArgCompletion_Integer<1,16> );
idCVar r_motionBlurDebug( "r_motionBlurDebug", "0", CVAR_RENDERER | CVAR_BOOL, "visualize motion blur vectors instead of applying blur" );
idCVar r_motionBlurObjectVectors( "r_motionBlurObjectVectors", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "include exact object motion vectors (rigid entities, skinned models and the view weapon) when r_motionBlur is enabled" );
idCVar r_motionBlurShutterMsec( "r_motionBlurShutterMsec", "16.667", CVAR_RENDERER | CVAR_FLOAT, "motion blur length as the motion over this many milliseconds, independent of frame rate; 0 = the motion between two presented frames (original behaviour)", 0.0f, 100.0f );
idCVar r_forceSpecialEffects( "r_forceSpecialEffects", "0", CVAR_RENDERER | CVAR_INTEGER,
	"force legacy special-effect bitmask for debugging (1=blur, 2=AL, 3=both)", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_hdrSceneTarget( "r_hdrSceneTarget", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "render the main scene into an HDR scene target before post-processing" );
idCVar r_hdrToneMap( "r_hdrToneMap", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable filmic tone mapping and color correction pass" );
idCVar r_hdrExposure( "r_hdrExposure", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "manual exposure multiplier applied after auto exposure", 0.1f, 16.0f );
idCVar r_hdrWhitePoint( "r_hdrWhitePoint", "6.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "filmic white point used by tone mapping", 1.0f, 16.0f );
idCVar r_hdrLift( "r_hdrLift", "0.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process shadow lift applied when tone mapping is enabled", -0.25f, 0.25f );
idCVar r_hdrPostGamma( "r_hdrPostGamma", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process gamma curve applied when tone mapping is enabled", 0.5f, 2.5f );
idCVar r_hdrGain( "r_hdrGain", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process gain applied when tone mapping is enabled", 0.5f, 2.0f );
idCVar r_hdrVibrance( "r_hdrVibrance", "0.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process vibrance applied when tone mapping is enabled", -1.0f, 1.0f );
idCVar r_hdrSaturation( "r_hdrSaturation", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process saturation applied when tone mapping is enabled", 0.0f, 2.0f );
idCVar r_hdrContrast( "r_hdrContrast", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "post-process contrast applied when tone mapping is enabled", 0.1f, 3.0f );
idCVar r_hdrAutoExposure( "r_hdrAutoExposure", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "derive exposure from a log-average scene luminance pyramid" );
idCVar r_hdrAutoExposureAsync( "r_hdrAutoExposureAsync", "1", CVAR_RENDERER | CVAR_BOOL, "read the auto-exposure luminance sample back asynchronously with one frame of latency instead of stalling the GPU pipeline" );
idCVar r_hdrKeyValue( "r_hdrKeyValue", "0.18", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "middle-gray key value used by HDR auto exposure", 0.01f, 1.0f );
idCVar r_hdrMinExposure( "r_hdrMinExposure", "0.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "minimum auto-exposure multiplier", 0.01f, 16.0f );
idCVar r_hdrMaxExposure( "r_hdrMaxExposure", "8.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "maximum auto-exposure multiplier", 0.01f, 32.0f );
idCVar r_hdrAdaptUpSpeed( "r_hdrAdaptUpSpeed", "3.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "adaptation speed when exposure needs to brighten", 0.01f, 16.0f );
idCVar r_hdrAdaptDownSpeed( "r_hdrAdaptDownSpeed", "1.5", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "adaptation speed when exposure needs to darken", 0.01f, 16.0f );
idCVar r_hdrHighlightDesaturation( "r_hdrHighlightDesaturation", "0.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "desaturate tone-mapped highlights before the final clamp", 0.0f, 1.0f );
idCVar r_hdrGamutCompression( "r_hdrGamutCompression", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "compress saturated highlights before the final clamp", 0.0f, 4.0f );
idCVar r_hdrSRGBTextures( "r_hdrSRGBTextures", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "experimental strict sRGB texture decode path; disabled by default until the full renderer is linearized" );
idCVar r_hdrSRGB( "r_hdrSRGB", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "experimental final framebuffer sRGB conversion path; disabled by default until the full renderer is linearized" );
idCVar r_hdrDebugView( "r_hdrDebugView", "0", CVAR_RENDERER | CVAR_INTEGER, "HDR debug view: 0 = off, 1 = pre-tonemap heatmap, 2 = log-luminance grayscale", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
// HDR display output (VK-08). Vulkan only: OpenGL, GLES and VR present SDR.
idCVar r_hdrOutput( "r_hdrOutput", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "HDR display output on Vulkan: 0 = off (SDR), 1 = automatic, when the display is in HDR mode and the surface offers HDR10 or scRGB, 2 = whenever the surface offers an HDR colour space, whatever the display reports. The interface stays at paper white and tone-mapped highlights use the range above it (r_hdrToneMap)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_hdrOutputFormat( "r_hdrOutputFormat", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "HDR output encoding: 0 = automatic (HDR10, then scRGB), 1 = HDR10 (10-bit, ST 2084, Rec. 2020), 2 = scRGB (16-bit float, linear Rec. 709)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_hdrOutputPeak( "r_hdrOutputPeak", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "peak brightness of the HDR display in nits; 0 = what the display reports, or 1000 when it reports nothing", 0.0f, 10000.0f );
idCVar r_hdrOutputPaperWhite( "r_hdrOutputPaperWhite", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "brightness of SDR white (the interface and everything below the tone curve's shoulder) on an HDR display, in nits; 0 = the operating system's SDR content brightness, or 200 when it reports nothing", 0.0f, 1000.0f );
idCVar r_hdrOutputSDRCurve( "r_hdrOutputSDRCurve", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "how HDR output decodes the SDR composition: 0 = gamma 2.2, as an SDR monitor shows it, 1 = piecewise sRGB, as the Windows desktop shows SDR applications in HDR mode", 0, 1, idCmdSystem::ArgCompletion_Integer<0,1> );
idCVar r_hdrOutputCalibration( "r_hdrOutputCalibration", "0", CVAR_RENDERER | CVAR_INTEGER, "HDR calibration pattern: 0 = off, 1 = top reference strip over the frame (peak clip and paper white), 2 = dedicated full-screen calibration screen (peak clip, paper white, mid-grey/shadow detail, highlight & colour ramps above the bottom UI dock)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_crt( "r_crt", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable CRT monitor post-process" );
idCVar r_crtAmount( "r_crtAmount", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "overall blend amount for the CRT monitor post-process", 0.0f, 1.0f );
idCVar r_crtScanlineStrength( "r_crtScanlineStrength", "0.55", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "scanline intensity for the CRT monitor post-process", 0.0f, 1.0f );
idCVar r_crtMaskStrength( "r_crtMaskStrength", "0.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "phosphor mask intensity for the CRT monitor post-process", 0.0f, 1.0f );
idCVar r_crtCurvature( "r_crtCurvature", "0.01", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "screen curvature amount for the CRT monitor post-process", 0.0f, 0.25f );
idCVar r_crtChromatic( "r_crtChromatic", "0.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "optional channel convergence offset in pixel units for the CRT monitor post-process", 0.0f, 0.35f );

// openQ4 underwater view
idCVar r_underwater( "r_underwater", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable the underwater view post-process" );
idCVar r_underwaterWarp( "r_underwaterWarp", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "refraction strength of the underwater view, 0 disables the warp", 0.0f, 4.0f );
idCVar r_underwaterBlur( "r_underwaterBlur", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "soft focus strength of the underwater view, 0 keeps the image sharp", 0.0f, 4.0f );
idCVar r_underwaterEdgeSoften( "r_underwaterEdgeSoften", "0.8", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "how much the underwater view loses focus toward its edges - a soft focus mask, it never darkens the image", 0.0f, 2.0f );
idCVar r_underwaterCaustics( "r_underwaterCaustics", "0.06", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "strength of the moving light pattern in the underwater view", 0.0f, 0.5f );
idCVar r_underwaterBloom( "r_underwaterBloom", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "halo suspended particulate throws around lights underwater", 0.0f, 4.0f );
idCVar r_underwaterAberration( "r_underwaterAberration", "0.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "channel separation toward the edges of the underwater view", 0.0f, 4.0f );
idCVar r_underwaterParticles( "r_underwaterParticles", "0.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "marine snow drifting past the underwater view", 0.0f, 2.0f );
idCVar r_underwaterVisibility( "r_underwaterVisibility", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "scales how far you can see through a liquid before it fogs out", 0.01f, 8.0f );
idCVar r_celShading( "r_celShading", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "cel shade model entities: quantized lighting plus silhouette outlines on players, monsters, moveables and the view weapon" );
idCVar r_celShadingWorld( "r_celShadingWorld", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "extend cel shading to BSP world geometry, adding banded lighting and screen-space edge outlines" );
idCVar r_celShadingBands( "r_celShadingBands", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "quantize interaction lighting into cel bands; disable to keep smooth lighting and use outlines alone" );
idCVar r_celShadingSteps( "r_celShadingSteps", "4", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "number of cel lighting bands; higher values keep more intermediate tones", CEL_MIN_BANDS, CEL_MAX_BANDS, idCmdSystem::ArgCompletion_Integer<CEL_MIN_BANDS,CEL_MAX_BANDS> );
idCVar r_celShadingSoftness( "r_celShadingSoftness", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "soften cel band boundaries as a fraction of one band; 0 keeps the classic hard step, higher values trade a little of the step for a terminator that stops crawling across curved surfaces", CEL_MIN_BAND_SOFTNESS, CEL_MAX_BAND_SOFTNESS );
idCVar r_celShadingSpecular( "r_celShadingSpecular", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "collapse specular highlights into a hard-edged cel highlight instead of a smooth falloff" );
idCVar r_celViewWeapon( "r_celViewWeapon", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "allow cel shading and cel outlines on the first-person weapon and arms" );
idCVar r_celOutline( "r_celOutline", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "draw a silhouette outline shell around cel-shaded model entities" );
idCVar r_celOutlineWidth( "r_celOutlineWidth", "2.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "model cel outline width in pixels; the shell expansion is rescaled per surface so the line holds its thickness at any distance", CEL_MIN_OUTLINE_WIDTH, CEL_MAX_OUTLINE_WIDTH );
idCVar r_celOutlineAlpha( "r_celOutlineAlpha", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "opacity multiplier for model cel outlines", 0.0f, 1.0f );
idCVar r_celOutlineColor( "r_celOutlineColor", "0 0 0 255", CVAR_RENDERER | CVAR_ARCHIVE, "cel outline colour as \"r g b a\" with components in 0-255" );
idCVar r_celViewWeaponOutlineWidth( "r_celViewWeaponOutlineWidth", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "first-person weapon cel outline width in pixels", CEL_MIN_OUTLINE_WIDTH, CEL_MAX_OUTLINE_WIDTH );
idCVar r_celViewWeaponOutlineAlpha( "r_celViewWeaponOutlineAlpha", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "opacity multiplier for first-person weapon cel outlines", 0.0f, 1.0f );
idCVar r_celShadingWorldWidth( "r_celShadingWorldWidth", "2.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "screen-space radius in pixels used by world cel edge detection; larger values draw thicker outlines", CEL_MIN_WORLD_OUTLINE_WIDTH, CEL_MAX_WORLD_OUTLINE_WIDTH );
idCVar r_celShadingWorldAlpha( "r_celShadingWorldAlpha", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "opacity of world cel outline edges", 0.0f, 1.0f );
idCVar r_celShadingWorldDepthThreshold( "r_celShadingWorldDepthThreshold", "0.0015", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "world cel silhouette sensitivity as a fraction of view distance; lower values catch more subtle depth steps", 0.0001f, 0.02f );
idCVar r_celShadingWorldNormalThreshold( "r_celShadingWorldNormalThreshold", "0.4", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "world cel crease sensitivity for corners that share a depth; 0 disables interior crease lines", 0.0f, 1.0f );
idCVar r_celShadingWorldDebug( "r_celShadingWorldDebug", "0", CVAR_RENDERER | CVAR_BOOL, "draw the world cel edge mask over a flat background instead of compositing it" );
idCVar r_msaaResolveDepth( "r_msaaResolveDepth", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "resolve depth when blitting MSAA render targets" );
idCVar r_msaaAlphaToCoverage( "r_msaaAlphaToCoverage", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable alpha-to-coverage for perforated materials on MSAA render targets" );
idCVar r_mode( "r_mode", "-2", CVAR_ARCHIVE | CVAR_RENDERER | CVAR_INTEGER, "video mode number (-2 = desktop native, -1 = custom, 0+ = predefined)" );
idCVar r_displayRefresh( "r_displayRefresh", "0", CVAR_RENDERER | CVAR_INTEGER | CVAR_NOCHEAT | CVAR_ARCHIVE, "optional display refresh rate option for vid mode", 0.0f, 1000.0f );
idCVar r_fullscreen( "r_fullscreen", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "0 = windowed, 1 = full screen" );
// A launch setting: NOCHEAT, or the reset of cheat CVars when a server spawns
// or a client joins without cheats would show the window at its next restart.
idCVar r_hiddenWindow( "r_hiddenWindow", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_NOCHEAT, "create a hidden OpenGL window for batch renderer jobs" );
idCVar r_customWidth( "r_customWidth", "1920", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "custom screen width. set r_mode to -1 to activate" );
idCVar r_customHeight( "r_customHeight", "1080", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "custom screen height. set r_mode to -1 to activate" );
idCVar r_singleTriangle( "r_singleTriangle", "0", CVAR_RENDERER | CVAR_BOOL, "only draw a single triangle per primitive" );
idCVar r_checkBounds( "r_checkBounds", "0", CVAR_RENDERER | CVAR_BOOL, "compare all surface bounds with precalculated ones" );

idCVar r_useNV20MonoLights( "r_useNV20MonoLights", "1", CVAR_RENDERER | CVAR_INTEGER, "use pass optimization for mono lights" );
idCVar r_useConstantMaterials( "r_useConstantMaterials", "1", CVAR_RENDERER | CVAR_BOOL, "use pre-calculated material registers if possible" );
idCVar r_useTripleTextureARB( "r_useTripleTextureARB", "1", CVAR_RENDERER | CVAR_BOOL, "cards with 3+ texture units do a two pass instead of three pass" );
idCVar r_useSilRemap( "r_useSilRemap", "1", CVAR_RENDERER | CVAR_BOOL, "consider verts with the same XYZ, but different ST the same for shadows" );
idCVar r_useNodeCommonChildren( "r_useNodeCommonChildren", "1", CVAR_RENDERER | CVAR_BOOL, "stop pushing reference bounds early when possible" );
idCVar r_useShadowProjectedCull( "r_useShadowProjectedCull", "1", CVAR_RENDERER | CVAR_BOOL, "discard triangles outside light volume before shadowing" );
idCVar r_useShadowVertexProgram( "r_useShadowVertexProgram", "1", CVAR_RENDERER | CVAR_BOOL, "do the shadow projection in the vertex program on capable cards" );
idCVar r_useTrueTypeFonts( "r_useTrueTypeFonts", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "render GUI text from the shipped .ttf faces, rasterised at the display's own resolution, instead of scaling up the fixed 12/24/48 point bitmap atlases; ignored for languages the 256-glyph atlases cannot draw at all, such as Russian" );
idCVar r_ttfFontResolution( "r_ttfFontResolution", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "multiplier on the resolution the TrueType glyph atlases are rasterised at; raise for sharper text at the cost of atlas memory", 0.25f, 4.0f );
idCVar r_ttfFontDebug( "r_ttfFontDebug", "0", CVAR_RENDERER | CVAR_BOOL, "dump each TrueType glyph atlas to fs_savepath/ttfatlas and log its layout" );
idCVar r_useShadowMap( "r_useShadowMap", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use a simple shadow-map path for projected and point lights when supported" );
idCVar r_shadowMapCSM( "r_shadowMapCSM", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use projected-light cascaded shadow maps when shadow maps are enabled" );
idCVar r_shadowMapHashedAlpha( "r_shadowMapHashedAlpha", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use hashed alpha testing for perforated shadow-map casters when supported" );
idCVar r_shadowMapCharacterSelfShadow( "r_shadowMapCharacterSelfShadow", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "under shadow-mapped lights, animated characters shadow themselves, each other and props although their materials say noSelfShadow; 0 keeps the original rule" );
idCVar r_shadowMapTranslucentMoments( "r_shadowMapTranslucentMoments", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "accumulate experimental translucent shadow moments for blended casters" );
idCVar r_shadowMapTranslucentDensity( "r_shadowMapTranslucentDensity", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "density scale applied when resolving translucent shadow moments", 0.0f, 8.0f );
idCVar r_shadowMapTranslucentMinAlpha( "r_shadowMapTranslucentMinAlpha", "0.02", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "minimum per-stage alpha considered by translucent shadow moments", 0.0f, 1.0f );
idCVar r_shadowMapCustomGLSLReceiverWrapper( "r_shadowMapCustomGLSLReceiverWrapper", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "allow compatible custom GLSL lighting materials to use stock shadow-map receiver interactions" );
idCVar r_shadowMapReport( "r_shadowMapReport", "0", CVAR_RENDERER | CVAR_INTEGER, "shadow-map diagnostics: 0 = off, 1 = per-view summary, 2 = per-light joined planner/ARB2/modern decisions, 3 = verbose receiver-submit decisions", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_shadowMapReportInterval( "r_shadowMapReportInterval", "30", CVAR_RENDERER | CVAR_INTEGER, "frames between shadow-map diagnostic reports when r_shadowMapReport is enabled", 1, 3600 );
idCVar r_shadowMapModernStrict( "r_shadowMapModernStrict", "0", CVAR_RENDERER | CVAR_BOOL, "fail-visible modern shadow contract: lights whose descriptor promises shadows but cannot deliver renders black instead of silently unshadowed" );
idCVar r_shadowMapTranslucentReceivers( "r_shadowMapTranslucentReceivers", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "translucent surfaces sample the shadow map like opaque receivers (parity with r_stencilTranslucentShadows)" );
idCVar r_shadowMapSubviewPolicy( "r_shadowMapSubviewPolicy", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "shadow maps in mirror/remote subviews: 0 = render like main views, 1 = prefer cache then stencil, 2 = prefer stencil; required maps override when stencil cannot preserve the shadow", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_shadowMapPrelightCasters( "r_shadowMapPrelightCasters", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "what the static world casts into the shadow map of a light that has a prelight volume: 0 = each world surface whole (as before), 1 = the front caps of the prelight volume, the triangles stencil shadows are built from cut to the light, for a light whose source lies outside its own box (an off-centre point light, a parallel light), 2 = the front caps for every light with such a volume", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_shadowMapCullOffscreenLiveCasters( "r_shadowMapCullOffscreenLiveCasters", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "leave an animating or moving caster out of a light's shadow map while its shadow from that light cannot reach the view (cached static depth is never affected; suns and other distant sources keep every caster)" );
idCVar r_shadowMapConservativeCasters( "r_shadowMapConservativeCasters", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "submit shadow-map casters conservatively even when their receiver interaction scissor is not visible" );
idCVar r_shadowMapProjectedCSM( "r_shadowMapProjectedCSM", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "allow ordinary projected lights to use cascades when r_shadowMapCSM is enabled" );
idCVar r_shadowMapDepthCompare( "r_shadowMapDepthCompare", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use hardware comparison sampling for projected depth shadow maps when supported; PCSS-lite (r_shadowMapFilterMode 2) implies the manual path" );
idCVar r_shadowMapTexelBiasScale( "r_shadowMapTexelBiasScale", "0.45", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "texel-aware receiver bias scale for projected and point shadow maps", 0.0f, 8.0f );
idCVar r_shadowMapNormalOffsetScale( "r_shadowMapNormalOffsetScale", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "normal-offset shadow bias in shadow texels; reduces slope acne but excessive values can move contact edges (point-light use is bounded by r_shadowMapPointMaxWorldBias)", 0.0f, 8.0f );
idCVar r_shadowMapDistantNormalOffsetDepth( "r_shadowMapDistantNormalOffsetDepth", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "distant point lights (a source far outside its volume, such as outdoor sunlight) size each receiver's normal offset by the shadow texel at its distance from the source; 0 sizes it for the far end of the light volume" );
idCVar r_shadowMapCasterCulling( "r_shadowMapCasterCulling", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "shadow caster face culling: 0 = always two-sided, 1 = force material-oriented near faces, 2 = automatic (near faces for sealed hulls outside the light, the faces a stencil volume is built from for open geometry: those turned away from the light), 3 = the faces turned away from the light for every caster, 4 = the earlier automatic mode (near faces for sealed hulls, two-sided for everything else)", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_shadowMapReceiverPlaneBias( "r_shadowMapReceiverPlaneBias", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable the experimental derivative receiver-plane depth-bias approximation for projected shadow filters" );
idCVar r_shadowMapFilterTaps( "r_shadowMapFilterTaps", "9", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "projected-light PCF tap budget: 1, 5, 9, or 13", 1, 13, idCmdSystem::ArgCompletion_Integer<1,13> );
idCVar r_shadowMapPointFilterTaps( "r_shadowMapPointFilterTaps", "9", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "point-light PCF tap budget: 1, 5, 9, or 13", 1, 13, idCmdSystem::ArgCompletion_Integer<1,13> );
idCVar r_shadowMapFilterMode( "r_shadowMapFilterMode", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "projected-light shadow filter mode: 0 = fixed PCF, 1 = stable rotated Poisson, 2 = PCSS-lite when raw depth is available, 3 = blue-noise Vogel-disk PCF", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_shadowMapPointFilterMode( "r_shadowMapPointFilterMode", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "point-light shadow filter mode: 0 = fixed PCF, 1 = stable rotated Poisson, 2 = blue-noise Vogel-disk PCF", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_shadowMapDistantFilterScale( "r_shadowMapDistantFilterScale", "0.35", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "scale projected PCF and PCSS radii for parallel/global sky lights whose shadow texels cover more world space", 0.0f, 1.0f );
idCVar r_shadowMapPCSSLightRadius( "r_shadowMapPCSSLightRadius", "4.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "projected PCSS-lite blocker search radius in shadow texels", 0.0f, 16.0f );
idCVar r_shadowMapPCSSMaxRadius( "r_shadowMapPCSSMaxRadius", "8.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "projected PCSS-lite maximum filter radius in shadow texels", 0.0f, 16.0f );
// A sun's rays arrive parallel, so the penumbra it leaves is the gap between
// caster and receiver times its apparent size, wherever the pair sits in the
// light's box. The point-source rule the other projected lights use divides
// the gap by the blocker's depth instead, which for a parallel light is its
// height in the box and for a distant point light thousands of units, so
// sunlight hardly ever softened (R_ShadowMapProjectedSunPenumbraScales).
idCVar r_shadowMapSunAngle( "r_shadowMapSunAngle", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "apparent diameter, in degrees, of parallel and distant point lights for PCSS-lite: their shadows soften by the gap between caster and receiver times this angle (the Sun seen from Earth is 0.53); 0 = the point-source rule the other projected lights use", 0.0f, 10.0f );
idCVar r_shadowMapPointHighPrecision( "r_shadowMapPointHighPrecision", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "store point-light shadow depth in an fp16 color cubemap instead of packed RGBA8 depth. The packed path quantizes finer (1.5e-5 vs 4.9e-4 near the far envelope) at half the memory, and the default hardware-compare path samples the depth cubemap directly, so this only affects the manual fallback. OpenGL only: the Vulkan backend always stores native depth, which quantizes finer than either colour format" );
idCVar r_shadowMapPointLights( "r_shadowMapPointLights", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "shadow-map point lights when r_useShadowMap is enabled; disabled falls back to stencil shadows for point lights. Point lights are the dominant light class in Quake 4 content, so disabling this makes r_useShadowMap nearly a no-op" );
idCVar r_shadowMapPointSize( "r_shadowMapPointSize", "512", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "point-light cube face resolution; separate from r_shadowMapSize because a cube costs six faces of color+depth storage per cached light", 128, 2048, idCmdSystem::ArgCompletion_Integer<128,2048> );
idCVar r_shadowMapAtlasSize( "r_shadowMapAtlasSize", "4096", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "edge size of the shared projected-light shadow atlas; cached lights occupy r_shadowMapSize-sized cells inside it (CSM lights use a 2x2 cell block)", 2048, 16384, idCmdSystem::ArgCompletion_Integer<2048,16384> );
idCVar r_shadowMapPointDepthCompare( "r_shadowMapPointDepthCompare", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use hardware comparison sampling for point-light depth cubemaps when GLSL 1.30 support is available" );
idCVar r_shadowMapPointDepthOnly( "r_shadowMapPointDepthOnly", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "OpenGL: keep point-light shadow cubes as depth only while nothing samples their packed colour cube, which halves their memory. The colour cube returns by itself without hardware compare, under the modern renderers, the shared interaction stream or the debug overlay; 0 always keeps it" );
idCVar r_shadowMapStableAlphaHash( "r_shadowMapStableAlphaHash", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "seed shadow-map hashed alpha from stable world coordinates instead of screen-space fragments" );
idCVar r_shadowMapMaxUpdatesPerView( "r_shadowMapMaxUpdatesPerView", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "maximum shadow-map passes rendered per backend view, 0 = unlimited", 0, 1024, idCmdSystem::ArgCompletion_Integer<0,1024> );
idCVar r_shadowMapSkipStencilShadows( "r_shadowMapSkipStencilShadows", "1", CVAR_RENDERER | CVAR_BOOL, "skip stencil shadow volume generation and linking for lights that will render shadow maps; a light that fails a shadow-map pass restores its volumes on the next frame" );
idCVar r_shadowMapStaticCache( "r_shadowMapStaticCache", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "reuse resident shadow maps for static-only lights instead of rerendering every backend view" );
idCVar r_shadowMapStaticHysteresisFrames( "r_shadowMapStaticHysteresisFrames", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "frames to wait after dynamic casters disappear before static shadow-map reuse", 0, 120, idCmdSystem::ArgCompletion_Integer<0,120> );
idCVar r_shadowMapResidentFrames( "r_shadowMapResidentFrames", "120", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "how long a resident static shadow map may remain unused before its cache slot can be expired, in frames at 60 a second (120 = two seconds at any frame rate)", 1, 3600, idCmdSystem::ArgCompletion_Integer<1,3600> );
idCVar r_shadowMapProjectedCacheSize( "r_shadowMapProjectedCacheSize", "8", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "how many full-size (r_shadowMapSize) static projected-light shadow maps the cache keeps; a map cut down for a crowded view takes its share of one, and 0 turns the cache off. Bounds the cache's memory on Vulkan; OpenGL caches into the atlas, which is its bound", 0, 16, idCmdSystem::ArgCompletion_Integer<0,16> );
idCVar r_shadowMapPointCacheSize( "r_shadowMapPointCacheSize", "64", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "static point-light cubemap cache slots; a dense Quake 4 view lights forty point lights at once, and one without a slot re-renders its cube every frame. r_shadowMapPointCacheMegs bounds the memory the slots may take", 0, 96, idCmdSystem::ArgCompletion_Integer<0,96> );
idCVar r_shadowMapCacheMovingLights( "r_shadowMapCacheMovingLights", "0", CVAR_RENDERER | CVAR_BOOL, "send a moving light's shadow maps through the static cache like a still light's, for comparison: each view then publishes a map the next cannot use" );
idCVar r_shadowMapStencilFallbackViews( "r_shadowMapStencilFallbackViews", "240", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "views a light whose shadow map failed goes through without another failure before it stops building stencil volumes for its fallback again; 0 keeps building them for the rest of the level", 0, 100000 );
idCVar r_shadowMapPointCacheMegs( "r_shadowMapPointCacheMegs", "512", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "video memory the static point-light cubemap cache may fill, in MiB, for cubes up to 512 texels a side; larger cubes (r_shadowMapPointSize above 512) get three times it. Slots beyond it stay unused, except that the first twelve are always available. Vulkan allows the scratch cubes of a view (uncached and composed point lights) the same figure again", 64, 8192 );
idCVar r_shadowMapStaticCutouts( "r_shadowMapStaticCutouts", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "cache cutout (alpha-tested) shadow casters with the static shadow depth when their coverage cannot change: constant material registers, ordinary alpha images, no deform. 0 draws every cutout caster every view, over the cached depth" );
idCVar r_shadowMapPointCompose( "r_shadowMapPointCompose", "1", CVAR_RENDERER | CVAR_BOOL, "draw a point light's moving and cutout casters over a copy of its cached static cube instead of re-rendering all six faces every view; 0 restores the full re-render for comparison" );
idCVar r_shadowMapPointLayered( "r_shadowMapPointLayered", "1", CVAR_RENDERER | CVAR_BOOL, "draw the six faces of a point-light shadow cube into one layered target, the vertex shader choosing each face (OpenGL: ARB_shader_viewport_layer_array or AMD_vertex_shader_layer; Vulkan: VK_EXT_shader_viewport_index_layer), so a cube costs one render-target switch or rendering scope instead of six; 0 attaches each face in turn for comparison" );
idCVar r_shadowMapCacheCSM( "r_shadowMapCacheCSM", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "allow static-cache reuse for view-fitted CSM/global shadow-map passes" );
idCVar r_shadowMapAdaptiveResolution( "r_shadowMapAdaptiveResolution", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "adapt per-light shadow-map resolution tiers by world light radius and view coverage/distance with hysteresis; 0 restores uniform r_shadowMapSize / r_shadowMapPointSize" );
idCVar r_shadowMapAdaptiveMinSize( "r_shadowMapAdaptiveMinSize", "128", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "minimum power-of-two face/tile size for adaptive shadow-map resolution tiers (128..1024)", 128, 1024, idCmdSystem::ArgCompletion_Integer<128,1024> );
idCVar r_shadowMapAdaptiveHysteresisFrames( "r_shadowMapAdaptiveHysteresisFrames", "12", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "consecutive frames a light must stay across a tier threshold before its adaptive shadow resolution changes", 0, 240, idCmdSystem::ArgCompletion_Integer<0,240> );
idCVar r_shadowMapAutoBudget( "r_shadowMapAutoBudget", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable VRAM-aware shadow-cache auto-budgeting with 80%-90% dual-watermark occupancy hysteresis that smoothly downscales farthest cached cubes instead of evicting active lights" );
idCVar r_shadowMapAutoBudgetMegs( "r_shadowMapAutoBudgetMegs", "0", CVAR_RENDERER | CVAR_INTEGER, "optional explicit GPU memory ceiling in MiB for r_shadowMapAutoBudget (0 = live GPU budget minus 10% safety margin, honoring r_vkTextureMemoryLimit)", 0, 1048576 );
idCVar r_shadowMapDistanceFade( "r_shadowMapDistanceFade", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "optional smooth shadow distance fade-out scale strictly below the minimum shadowable screen footprint (0 = off, 0..1)", 0.0f, 1.0f );

// Vulkan ray tracing (RT-01..RT-11, docs/dev/vulkan-ray-tracing.md)
idCVar r_rayTracing( "r_rayTracing", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "Vulkan ray tracing mode: 0 = off (classic Vulkan), 1 = hybrid (RT shadows, AO, reflections), 2 = path traced", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_rtShadows( "r_rtShadows", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable ray-traced shadows in Hybrid RT mode (0 falls back to shadow maps/stencil)" );
idCVar r_rtAO( "r_rtAO", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable ray-traced ambient occlusion in Hybrid RT mode (0 falls back to SSAO)" );
idCVar r_rtReflections( "r_rtReflections", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable ray-traced reflections in Hybrid RT mode (0 falls back to classic env/probes)" );
idCVar r_rtGI( "r_rtGI", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable opt-in 1-bounce ray-traced diffuse GI in Hybrid RT mode using the world-space irradiance cache" );
idCVar r_rtBounces( "r_rtBounces", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "maximum indirect light bounces in Path Traced mode (1..6)", 1, 6, idCmdSystem::ArgCompletion_Integer<1,6> );
idCVar r_rtSamplesPerPixel( "r_rtSamplesPerPixel", "1", CVAR_RENDERER | CVAR_INTEGER, "path-traced samples per pixel per frame (1..16)", 1, 16, idCmdSystem::ArgCompletion_Integer<1,16> );
idCVar r_rtReSTIR( "r_rtReSTIR", "1", CVAR_RENDERER | CVAR_BOOL, "enable ReSTIR-DI spatiotemporal light importance sampling in Path Traced mode" );
idCVar r_rtLightGrid( "r_rtLightGrid", "1", CVAR_RENDERER | CVAR_BOOL, "enable GPU camera-centered cascaded spatial light grid for ReSTIR-DI, bounce NEE, and reflections" );
idCVar r_rtIrradianceCache( "r_rtIrradianceCache", "1", CVAR_RENDERER | CVAR_BOOL, "enable camera-adaptive hashed world-space irradiance cache for multi-bounce RT GI" );
idCVar r_rtSH1Detail( "r_rtSH1Detail", "1", CVAR_RENDERER | CVAR_BOOL, "enable SH1 directional SVGF denoising and full-resolution bump-ratio detail recovery" );
idCVar r_rtDenoise( "r_rtDenoise", "1", CVAR_RENDERER | CVAR_BOOL, "enable SVGF spatiotemporal variance-guided denoising for RT lighting and reflections" );
idCVar r_rtUpscale( "r_rtUpscale", "1", CVAR_RENDERER | CVAR_BOOL, "enable edge-directed spatial reconstruction and contrast-adaptive sharpening when scaling RT views" );
idCVar r_rtTAAU( "r_rtTAAU", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "Path Traced temporal anti-aliasing upscaling: 0 = spatial Lanczos-2 only, 1 = auto Halton-jittered TAAU when r_rtScale < 1.0, 2 = always TAAU (including Native AA at 1.0)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_rtLitParticles( "r_rtLitParticles", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "light alpha-blended translucent BSE smoke and dust particles using the RT spatial light grid, TLAS shadows, and world-space irradiance cache" );
idCVar r_rtScale( "r_rtScale", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "internal ray-tracing resolution scale (0.5..1.0); reconstructed to viewport size via joint-bilateral upscaler", 0.5f, 1.0f );
idCVar r_rtHalfResEffects( "r_rtHalfResEffects", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "trace Hybrid RTAO, reflections, and GI at half resolution with joint-bilateral upscaling" );
idCVar r_rtPrimaryRays( "r_rtPrimaryRays", "0", CVAR_RENDERER | CVAR_BOOL, "Path Traced primary visibility: 0 = rasterized G-buffer (exact decals/deforms/weapon hack), 1 = traced primary rays" );
idCVar r_rtReferenceAccumulate( "r_rtReferenceAccumulate", "0", CVAR_RENDERER | CVAR_BOOL, "converged multi-frame path-traced accumulation reference mode (disables spatial blur while camera is still)" );
idCVar r_rtLightRadius( "r_rtLightRadius", "1.0", CVAR_RENDERER | CVAR_FLOAT, "virtual emitter radius multiplier for soft RT shadows (0 = crisp point shadows)", 0.0f, 4.0f );
idCVar r_rtIndirectScale( "r_rtIndirectScale", "1.0", CVAR_RENDERER | CVAR_FLOAT, "multiplier on calibrated indirect bounce lighting in Path Traced mode", 0.0f, 3.0f );
idCVar r_rtEmissiveScale( "r_rtEmissiveScale", "1.0", CVAR_RENDERER | CVAR_FLOAT, "multiplier on calibrated emissive surface lighting in Path Traced mode", 0.0f, 3.0f );
idCVar r_rtSceneRadius( "r_rtSceneRadius", "2048.0", CVAR_RENDERER | CVAR_FLOAT, "beyond-view ray-tracing scene radius around the camera in world units", 256.0f, 8192.0f );
idCVar r_rtMaxPortalDepth( "r_rtMaxPortalDepth", "3", CVAR_RENDERER | CVAR_INTEGER, "maximum portal hops walked beyond the camera area for off-screen RT geometry", 0, 8, idCmdSystem::ArgCompletion_Integer<0,8> );
idCVar r_rtMemoryBudgetMB( "r_rtMemoryBudgetMB", "256", CVAR_RENDERER | CVAR_INTEGER, "device memory budget in MiB for RT acceleration structures and buffers", 32, 2048 );
idCVar r_rtDeterministic( "r_rtDeterministic", "0", CVAR_RENDERER | CVAR_BOOL, "use deterministic per-frame RNG seeds for reproducible RT captures and render demos" );
idCVar r_rtDebug( "r_rtDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "RT debug visualization: 0=off, 1=RT shadows, 2=RTAO, 3=RTR, 4=albedo, 5=normal, 6=roughness/metallic, 7=emissive, 8=direct, 9=indirect, 10=variance/history", 0, 10, idCmdSystem::ArgCompletion_Integer<0,10> );
idCVar r_rtForceFallback( "r_rtForceFallback", "0", CVAR_RENDERER | CVAR_BOOL, "fault-injection drill: force Vulkan ray tracing unavailable to verify clean raster fallback" );
idCVar r_rayTracingAvailable( "r_rayTracingAvailable", "0", CVAR_RENDERER | CVAR_ROM | CVAR_BOOL, "1 when the active Vulkan renderer supports hardware ray tracing" );
idCVar r_rayTracingStatus( "r_rayTracingStatus", "requires_vulkan", CVAR_RENDERER | CVAR_ROM, "ray-tracing availability status token (ready, requires_vulkan, no_rt_extensions, fallback_active)" );
idCVar r_shadowMapTranslucentFilterRadius( "r_shadowMapTranslucentFilterRadius", "-1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "translucent shadow moment filter radius in texels, -1 = inherit opaque shadow radius", -1.0f, 8.0f );
idCVar r_shadowMapTranslucentMinVariance( "r_shadowMapTranslucentMinVariance", "0.00001", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "minimum variance used when resolving translucent shadow moments", 0.000001f, 0.01f );
idCVar r_shadowMapTranslucentBleedReduction( "r_shadowMapTranslucentBleedReduction", "0.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "light-bleed reduction applied to translucent shadow moment resolve", 0.0f, 0.95f );
idCVar r_shadowMapGpuSyncTimings( "r_shadowMapGpuSyncTimings", "0", CVAR_RENDERER | CVAR_BOOL, "diagnostic-only: glFinish around shadow-map passes to report GPU-synchronized milliseconds" );
idCVar r_shadowMapGpuTimerQueries( "r_shadowMapGpuTimerQueries", "1", CVAR_RENDERER | CVAR_BOOL, "use non-blocking GL timer queries for shadow-map GPU diagnostics when available" );
idCVar r_heatHazeDepthReject( "r_heatHazeDepthReject", "-1", CVAR_RENDERER | CVAR_INTEGER, "keep heat haze from refracting the first-person weapon and other geometry in front of the haze: a refracted sample nearer than the haze reads the undistorted pixel instead. -1 = on from the Performance preset up, and on Minimum, Low Power and Low (com_machineSpec 0) only in a view that has copied the scene depth for something else, 0 = off, 1 = on", -1, 1 );
idCVar r_softParticles( "r_softParticles", "-1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "depth-fade eligible BSE particles against opaque scene depth: -1 = on from the Performance preset up, off on Minimum, Low Power and Low (com_machineSpec 0), 0 = off, 1 = on", -1, 1 );
/*
================
R_SoftParticlesEnabled

Soft particles sample the scene's depth, which costs a depth copy per view and a
heavier fragment shader over every particle: 0.5 ms of a frame on an Intel Iris
Xe at 1080p, and the copy itself (about 2 ms there) when nothing else in the
view needs it. The three bottom presets are for hardware that cannot spare
either, so the automatic setting follows the preset tier; the presets own
com_machineSpec.
================
*/
static bool R_BottomPresetTier( void ) {
	// the framework's cvar: its record outlives this module, so it is found once
	static idCVar *machineSpec = NULL;
	if ( machineSpec == NULL && cvarSystem != NULL ) {
		machineSpec = cvarSystem->Find( "com_machineSpec" );
	}
	// an unset tier (-1, before the first detection) is not a bottom one
	return machineSpec != NULL && machineSpec->GetInteger() == 0;
}

bool R_SoftParticlesEnabled( void ) {
	const int mode = r_softParticles.GetInteger();
	if ( mode >= 0 ) {
		return mode != 0;
	}
	return !R_BottomPresetTier();
}

/*
================
R_HeatHazeDepthRejectEnabled
R_HeatHazeDepthRejectCaptures

The heat-haze depth test reads a copy of the scene depth. With soft particles
off, the bottom presets' haze was the only reader left in the main view, and
the copy for it cost 1.8 to 2.0 ms of a frame on an Intel Iris Xe at 1080p.
The automatic setting therefore tests wherever a view has the copy, and makes
the copy for the haze alone only from the Performance preset up. Without it
the haze draws as retail: it can refract the weapon in front of it.
================
*/
bool R_HeatHazeDepthRejectEnabled( void ) {
	return r_heatHazeDepthReject.GetInteger() != 0;
}

bool R_HeatHazeDepthRejectCaptures( void ) {
	const int mode = r_heatHazeDepthReject.GetInteger();
	if ( mode >= 0 ) {
		return mode != 0;
	}
	return !R_BottomPresetTier();
}

idCVar r_softParticleFadeDistance( "r_softParticleFadeDistance", "64", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "world-unit distance over which r_softParticles fades particle intersections", 1.0f, 512.0f );
idCVar r_enhancedMaterials( "r_enhancedMaterials", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use enhanced GLSL interaction shading for existing materials when supported" );
idCVar r_enhancedMaterialNormalScale( "r_enhancedMaterialNormalScale", "1.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "tangent-space normal XY scale when enhanced material shading is enabled", 0.5f, 2.0f );
idCVar r_enhancedMaterialSpecularBoost( "r_enhancedMaterialSpecularBoost", "1.15", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "specular intensity scale when enhanced material shading is enabled", 0.0f, 4.0f );
idCVar r_enhancedMaterialFresnel( "r_enhancedMaterialFresnel", "0.65", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "grazing-angle fresnel contribution when enhanced material shading is enabled", 0.0f, 1.0f );
idCVar r_useShadowSurfaceScissor( "r_useShadowSurfaceScissor", "0", CVAR_RENDERER | CVAR_BOOL, "scissor shadows by the scissor rect of the interaction surfaces" );
idCVar r_useInteractionTable( "r_useInteractionTable", "1", CVAR_RENDERER | CVAR_BOOL, "create a full entityDefs * lightDefs table to make finding interactions faster" );
idCVar r_useTurboShadow( "r_useTurboShadow", "1", CVAR_RENDERER | CVAR_BOOL, "use the infinite projection with W technique for dynamic shadows" );
idCVar r_useTwoSidedStencil( "r_useTwoSidedStencil", "1", CVAR_RENDERER | CVAR_BOOL, "do stencil shadows in one pass with different ops on each side" );
idCVar r_stencilTranslucentShadows( "r_stencilTranslucentShadows", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "let translucent materials cast and receive stencil shadows (requires interaction rebuild when toggled)" );
idCVar r_useDeferredTangents( "r_useDeferredTangents", "1", CVAR_RENDERER | CVAR_BOOL, "defer tangents calculations after deform" );
idCVar r_useCachedDynamicModels( "r_useCachedDynamicModels", "1", CVAR_RENDERER | CVAR_BOOL, "cache snapshots of dynamic models" );
idCVar r_useRepeatedStateReuse( "r_useRepeatedStateReuse", "1", CVAR_RENDERER | CVAR_BOOL, "keep model-space dynamic snapshots across transform-only entity updates so repeated-state presentation frames skip CPU re-skinning" );
idCVar r_useNewSkinning( "r_useNewSkinning", "1", CVAR_RENDERER | CVAR_BOOL, "use retail-style SIMD MD5 skinning data" );
idCVar r_gpuSkinning( "r_gpuSkinning", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use exact four-weight GPU deformation for eligible animated surfaces" );
idCVar r_md5Subdivision( "r_md5Subdivision", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "shape-preserving Phong subdivision for animated MD5 characters: 0 = off, 1 = medium (4x tris), 2 = high (16x tris)", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_md5SubdivisionCreaseAngle( "r_md5SubdivisionCreaseAngle", "45", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "face dihedral angle threshold in degrees above which edges refine linearly as creases during MD5 mesh refinement", 5.0f, 180.0f );
idCVar r_md5SubdivisionStrength( "r_md5SubdivisionStrength", "0.55", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "Phong curvature strength for MD5 mesh refinement (values below 1 avoid bulging)", 0.0f, 1.0f );
idCVar r_md5SubdivisionScope( "r_md5SubdivisionScope", "0", CVAR_RENDERER | CVAR_INTEGER, "MD5 mesh refinement scope: 0 = animated characters, 1 = all eligible MD5 models", 0, 1, idCmdSystem::ArgCompletion_Integer<0,1> );
idCVar r_useFastSkinning( "r_useFastSkinning", "0", CVAR_RENDERER | CVAR_BOOL, "approximate MD5 tangent skinning with the dominant joint only" );
idCVar r_deriveBiTangents( "r_deriveBiTangents", "0", CVAR_RENDERER | CVAR_BOOL, "derive bitangents from skinned normals and tangents" );
idCVar r_forceConvertMD5R( "r_forceConvertMD5R", "0", CVAR_RENDERER | CVAR_BOOL, "prefer source md5/proc assets over any future prebuilt MD5R companions" );
idCVar r_convertMD5toMD5R( "r_convertMD5toMD5R", "0", CVAR_RENDERER | CVAR_BOOL, "convert loaded MD5 meshes to packed MD5R form when the build includes rvRenderModelMD5R support" );
idCVar r_convertStaticToMD5R( "r_convertStaticToMD5R", "0", CVAR_RENDERER | CVAR_BOOL, "convert loaded static render models to packed MD5R form when the build includes rvRenderModelMD5R support" );
idCVar r_convertProcToMD5R( "r_convertProcToMD5R", "0", CVAR_RENDERER | CVAR_BOOL, "convert loaded classic proc worlds to packed MD5R form when the build includes MD5R proc support" );
idCVar r_lod_animations_distance( "r_lod_animations_distance", "0", CVAR_RENDERER | CVAR_FLOAT, "distance threshold for MD5 animation-update LOD", 0.0f, 1000000.0f );
idCVar r_lod_animations_wait( "r_lod_animations_wait", "0.25", CVAR_RENDERER | CVAR_FLOAT, "time before a low-coverage MD5 surface is forced to refresh", 0.0f, 10.0f );
idCVar r_lod_animations_coverage( "r_lod_animations_coverage", "0.01", CVAR_RENDERER | CVAR_FLOAT, "screen-coverage threshold for MD5 animation-update LOD", 0.0f, 1.0f );
idCVar r_lod_entities( "r_lod_entities", "1", CVAR_RENDERER | CVAR_BOOL, "enable retail-style entity scissor LOD gating" );
idCVar r_lod_entities_percent( "r_lod_entities_percent", "0.01", CVAR_RENDERER | CVAR_FLOAT, "screen-coverage threshold for keeping entity ambient submissions active", 0.0f, 1.0f );
idCVar r_lod_shadows( "r_lod_shadows", "1", CVAR_RENDERER | CVAR_BOOL, "enable retail-style interaction shadow LOD gating" );
idCVar r_lod_shadows_percent( "r_lod_shadows_percent", "0.01", CVAR_RENDERER | CVAR_FLOAT, "screen-coverage threshold for keeping interaction shadows active", 0.0f, 1.0f );

idCVar r_useVertexBuffers( "r_useVertexBuffers", "1", CVAR_RENDERER | CVAR_INTEGER, "use ARB_vertex_buffer_object for vertexes", 0, 1, idCmdSystem::ArgCompletion_Integer<0,1>  );
// not archived: the VBO-unavailable force-off in idVertexCache::Init must not
// persist into configs. Default 0 (client-memory indexes) matches the measured
// fast path on real content: index VBOs add a per-draw element-buffer bind
// across thousands of distinct per-surface buffers (never elided) plus lazy
// alloc bursts while traversing, and mode 2 additionally re-uploads static
// buffers every frame for regenerated geometry (heavy pacing spikes on
// effect/character scenes). 1 (static geometry only) and 2 (everything) are
// retained for per-machine A/B benchmarking.
idCVar r_useIndexBuffers( "r_useIndexBuffers", "0", CVAR_RENDERER | CVAR_INTEGER, "use ARB_vertex_buffer_object for indexes: 0 = never, 1 = static geometry only, 2 = all geometry", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2>  );
idCVar r_useSmp( "r_useSmp", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use SMP rendering" );

idCVar r_useStateCaching( "r_useStateCaching", "1", CVAR_RENDERER | CVAR_BOOL, "avoid redundant state changes in GL_*() calls" );
idCVar r_useRedundantStateFiltering( "r_useRedundantStateFiltering", "1", CVAR_RENDERER | CVAR_BOOL, "skip redundant legacy-backend GL calls: repeated program env parameters, vertex attrib array toggles, and vertex/index buffer rebinds" );
idCVar r_useInfiniteFarZ( "r_useInfiniteFarZ", "1", CVAR_RENDERER | CVAR_BOOL, "use the no-far-clip-plane trick" );

// Quake 4 gameplay code assumes 3.0f as the normal baseline outside cinematics.
// Keeping the default too low significantly reduces distant depth precision and
// causes polygon-offset surfaces (decals/overlays) to z-fight at range.
idCVar r_znear( "r_znear", "3.0", CVAR_RENDERER | CVAR_FLOAT, "near Z clip plane distance", 0.001f, 200.0f );
idCVar cl_gunfov( "cl_gunfov", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT | CVAR_NOCHEAT, "first-person weapon FOV override (0 = follow current view FOV)", 0.0f, 179.0f );
idCVar cl_gunfov_adjust( "cl_gunfov_adjust", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT, "when cl_gunfov is set, keep weapon FOV aspect-correct across screen ratios" );

idCVar r_ignoreGLErrors( "r_ignoreGLErrors", "1", CVAR_RENDERER | CVAR_BOOL, "ignore GL errors" );
idCVar r_finish( "r_finish", "0", CVAR_RENDERER | CVAR_BOOL, "force a call to glFinish() every frame" );
idCVar r_swapInterval( "r_swapInterval", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "controls the platform swap interval / VSync state" );
idCVar r_disableVSyncDuringLevelLoad( "r_disableVSyncDuringLevelLoad", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "temporarily disable VSync for loading-screen presents during blocking level loads" );

static bool r_loadingScreenSwapIntervalBypass = false;
// openQ4 VR: the headset paces VR frames, so the desktop mirror never waits
// for the monitor's refresh
static bool r_vrSwapIntervalBypass = false;

static int R_GetEffectiveSwapIntervalForState( bool loadingScreenBypassActive ) {
	const int configuredInterval = r_swapInterval.GetInteger();
	if ( r_vrSwapIntervalBypass && configuredInterval != 0 ) {
		return 0;
	}
	if ( loadingScreenBypassActive && r_disableVSyncDuringLevelLoad.GetBool() && configuredInterval != 0 ) {
		return 0;
	}
	return configuredInterval;
}

void R_SetVRSwapIntervalBypass( bool active ) {
	const int oldInterval = R_GetEffectiveSwapIntervalForState( r_loadingScreenSwapIntervalBypass );
	r_vrSwapIntervalBypass = active;
	const int newInterval = R_GetEffectiveSwapIntervalForState( r_loadingScreenSwapIntervalBypass );
	if ( oldInterval != newInterval ) {
		r_swapInterval.SetModified();
	}
}

void R_SetLoadingScreenSwapIntervalBypass( bool active ) {
	const int oldInterval = R_GetEffectiveSwapIntervalForState( r_loadingScreenSwapIntervalBypass );
	r_loadingScreenSwapIntervalBypass = active;
	const int newInterval = R_GetEffectiveSwapIntervalForState( r_loadingScreenSwapIntervalBypass );
	if ( oldInterval != newInterval ) {
		r_swapInterval.SetModified();
	}
}

int R_GetEffectiveSwapInterval( void ) {
	return R_GetEffectiveSwapIntervalForState( r_loadingScreenSwapIntervalBypass );
}

bool R_LoadingScreenActive( void ) {
	return r_loadingScreenSwapIntervalBypass;
}

idCVar r_gamma( "r_gamma", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "changes gamma tables", 0.5f, 3.0f );
idCVar r_brightness( "r_brightness", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "changes gamma tables", 0.5f, 2.0f );

idCVar r_renderer( "r_renderer", "best", CVAR_RENDERER | CVAR_ARCHIVE, "hardware specific renderer path to use", r_rendererArgs, idCmdSystem::ArgCompletion_String<r_rendererArgs> );
idCVar r_actualRenderer( "r_actualRenderer", "UNINITIALIZED", CVAR_RENDERER | CVAR_ROM, "actual active renderer backend after request/fallback selection" );
idCVar r_glTier( "r_glTier", "auto", CVAR_RENDERER | CVAR_ARCHIVE, "OpenGL renderer tier: auto, legacy, gl33, gl41, gl43, gl45, gl46", r_glTierArgs, idCmdSystem::ArgCompletion_String<r_glTierArgs> );
idCVar r_glesContext( "r_glesContext", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "request an OpenGL ES 3.0 context instead of desktop GL; bring-up aid for the Android GLES backend, on desktop this needs an EGL/GLES translation layer (ANGLE)" );

/*
==================
R_WindowMultiSamplesForNewDevice

The samples a new window is asked for, and the latch for the device that owns
it. An OpenGL ES window always carries them: its targets may not be
multisampled textures. Desktop OpenGL carries them only where
r_glWindowMultisample says so.
==================
*/
int R_WindowMultiSamplesForNewDevice( void ) {
#if defined( __ANDROID__ )
	r_windowCarriesMultisampling = true;
#else
	r_windowCarriesMultisampling = r_glesContext.GetBool() || r_glWindowMultisample.GetBool();
#endif
	return r_windowCarriesMultisampling ? r_multiSamples.GetInteger() : 0;
}
idCVar r_glCoreProfileFirst( "r_glCoreProfileFirst", "0", CVAR_RENDERER | CVAR_BOOL, "with a forced r_glTier, try core-profile contexts before the compatibility fallback; needed to reach the modern path on drivers that cap compatibility below 3.3 (macOS caps it at 2.1), diagnostic only" );
idCVar r_vkValidation( "r_vkValidation", "0", CVAR_RENDERER | CVAR_BOOL, "enable Vulkan validation layers for the Vulkan renderer module and rendererVkProbe" );
idCVar r_vkSampleLocations( "r_vkSampleLocations", "1", CVAR_RENDERER | CVAR_BOOL, "use lower-left standard MSAA locations when supported; read at Vulkan initialization" );
idCVar r_vkStartupFailure( "r_vkStartupFailure", "0", CVAR_RENDERER | CVAR_INTEGER,
		"diagnostic Vulkan startup failure: 0 = off, 1 = window, 2 = surface, 3 = swapchain, 4 = renderer resources", 0, 4 );
idCVar r_vkStartupFailureDevice( "r_vkStartupFailureDevice", "-1", CVAR_RENDERER | CVAR_INTEGER,
		"diagnostic: limit a swapchain or renderer-resources r_vkStartupFailure to the admitted device with this index, -1 = any device", -1, 255 );
idCVar r_vkDevice( "r_vkDevice", "-1", CVAR_RENDERER | CVAR_INTEGER, "Vulkan physical-device index override, -1 = automatic selection (resumes on the next compatible device if one fails to start)", -1, 255 );
idCVar r_vkShadowFallbackTest( "r_vkShadowFallbackTest", "0", CVAR_RENDERER | CVAR_BOOL, "diagnostic: make Vulkan shadow maps and stencil ownership unavailable to exercise unshadowed receiver fallback" );
idCVar r_glDebugContext( "r_glDebugContext", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "request a debug OpenGL context when the platform backend supports it" );
idCVar r_glDebugOutput( "r_glDebugOutput", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "report OpenGL driver debug messages when a debug context is active" );
idCVar r_glDebugSynchronous( "r_glDebugSynchronous", "0", CVAR_RENDERER | CVAR_BOOL, "deliver OpenGL debug callbacks synchronously (diagnostic; may reduce performance)" );
idCVar r_rendererMetrics( "r_rendererMetrics", "0", CVAR_RENDERER | CVAR_INTEGER, "renderer metrics: 0 = off, 1 = periodic summary, 2 = per-frame/pass detail", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_rendererGpuTimers( "r_rendererGpuTimers", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "sample delayed whole-frame GPU timestamps on supported backends; OpenGL pass detail additionally requires r_rendererMetrics" );
idCVar r_rendererBenchmarkPreset( "r_rendererBenchmarkPreset", "baseline", CVAR_RENDERER | CVAR_ARCHIVE, "renderer benchmark budget preset: low, baseline, modern, high-end", r_rendererBenchmarkPresetArgs, idCmdSystem::ArgCompletion_String<r_rendererBenchmarkPresetArgs> );
idCVar r_rendererPerfThresholdP95( "r_rendererPerfThresholdP95", "0", CVAR_RENDERER | CVAR_INTEGER, "custom renderer benchmark P95 frame-time budget in milliseconds (0 = preset default)", 0, 1000, idCmdSystem::ArgCompletion_Integer<0,1000> );
idCVar r_rendererPerfThresholdP99( "r_rendererPerfThresholdP99", "0", CVAR_RENDERER | CVAR_INTEGER, "custom renderer benchmark P99 frame-time budget in milliseconds (0 = preset default)", 0, 1000, idCmdSystem::ArgCompletion_Integer<0,1000> );
idCVar r_rendererAdaptiveClusterGrid( "r_rendererAdaptiveClusterGrid", "0", CVAR_RENDERER | CVAR_BOOL, "use benchmark preset cluster-grid dimensions for the modern clustered-light experiment" );
idCVar r_rendererDynamicResolution( "r_rendererDynamicResolution", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "automatically scale the 3D scene from delayed GPU timing; disabled by default" );
idCVar r_rendererUploadMegs( "r_rendererUploadMegs", "16", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "dynamic renderer upload stream size in megabytes per frame buffer", 1, 128, idCmdSystem::ArgCompletion_Integer<1,128> );
idCVar r_rendererUploadFrameBuffers( "r_rendererUploadFrameBuffers", "4", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "dynamic renderer upload stream frame-buffer rotation depth", 3, 8, idCmdSystem::ArgCompletion_Integer<3,8> );
idCVar r_rendererUploadPersistent( "r_rendererUploadPersistent", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "allow persistent-mapped dynamic renderer uploads when supported" );
idCVar r_rendererUploadBufferPool( "r_rendererUploadBufferPool", "1", CVAR_RENDERER | CVAR_BOOL, "recycle static GL buffer names instead of gen/data/delete churn for per-frame regenerated geometry" );
idCVar r_rendererModernQuality( "r_rendererModernQuality", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "master permit for experimental Milestone-F PBR, probe, decal, volumetric, SSR, and SSGI domains; 0 rolls every domain back to classic ownership" );
idCVar r_rendererReflectionProbes( "r_rendererReflectionProbes", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable authored reflection probes for eligible modern PBR views; unsupported or incomplete probe sets use analytic/classic fallback" );
idCVar r_rendererClusteredDecals( "r_rendererClusteredDecals", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "transfer complete eligible decal subsets to bounded clustered forward rendering; incomplete views remain entirely classic" );
idCVar r_rendererModernExecutor( "r_rendererModernExecutor", "0", CVAR_RENDERER | CVAR_BOOL, "prepare the opt-in modern GL executor frame contract while legacy ARB2 still executes" );
idCVar r_rendererModernSubmit( "r_rendererModernSubmit", "0", CVAR_RENDERER | CVAR_BOOL, "execute opt-in modern GL draw submission before legacy ARB2 fallback; diagnostic until visible pass replacement lands" );
idCVar r_rendererGpuValidation( "r_rendererGpuValidation", "0", CVAR_RENDERER | CVAR_BOOL, "compare GL 4.3 GPU-driven compute results against CPU reference data on sampled frames" );
idCVar r_rendererGpuValidationReadbackDelay( "r_rendererGpuValidationReadbackDelay", "2", CVAR_RENDERER | CVAR_INTEGER, "frames to defer opt-in GL 4.3 GPU validation readbacks before polling without a sync wait", 1, 8, idCmdSystem::ArgCompletion_Integer<1,8> );
idCVar r_rendererBindless( "r_rendererBindless", "0", CVAR_RENDERER | CVAR_BOOL, "enable experimental GL 4.5 bindless texture diagnostics without changing visible output" );
idCVar r_rendererModernVisible( "r_rendererModernVisible", "0", CVAR_RENDERER | CVAR_BOOL, "execute the opt-in modern hybrid visible-frame composition when all required pass owners are modern-safe" );
idCVar r_rendererSharedGui( "r_rendererSharedGui", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute eligible fixed-function 2D GUI views from the backend-neutral ordered material-stage stream; any unsupported view uses the complete classic path" );
idCVar r_rendererSharedInWorldGui( "r_rendererSharedInWorldGui", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute eligible GUI geometry emitted onto 3D surfaces from a backend-neutral ordered material-stage stream; any unsupported view keeps every in-world GUI surface on the classic path" );
idCVar r_rendererSharedCinematicPost( "r_rendererSharedCinematicPost", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute eligible root cinematic playback and complete authored post-process ranges through a sealed shared transaction; post/video ranges nested in a shared special-view tree publish or roll back with its root; unsupported ranges use the complete classic path" );
idCVar r_rendererSharedSpecialFrame( "r_rendererSharedSpecialFrame", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute eligible render-demo playback and Raven special-effect controller frames through a sealed shared transaction; unsupported views and commands use the complete classic path" );
idCVar r_rendererSharedWorldAmbient( "r_rendererSharedWorldAmbient", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute every eligible classic world ambient/material surface in a complete 3D view from the backend-neutral ordered material-stage stream; any unsupported view uses the complete classic path" );
idCVar r_rendererSharedWorldInteraction( "r_rendererSharedWorldInteraction", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute every eligible unshadowed fixed-classic interaction light and receiver in a complete 3D view from a backend-neutral sealed stream; any unsupported view uses the complete classic path" );
idCVar r_rendererSharedWorldFogBlend( "r_rendererSharedWorldFogBlend", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute the complete classic fog/blend light phase in an eligible 3D view from a backend-neutral sealed stream; any unsupported view uses the complete classic path" );
idCVar r_rendererSharedSubview( "r_rendererSharedSubview", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "execute eligible direct mirror and capture-backed remote-camera, mirror, reflection, refraction, and x-ray subview transactions from backend-neutral sealed records; nested child trees commit atomically at their outermost special view, while 2D/cubemap color and depth captures retain exact type, aspect, and face; unsupported subviews use the complete classic path" );
idCVar r_rendererSharedDeform( "r_rendererSharedDeform", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "enable optional, default-off backend-neutral material-deform ownership; incomplete or unsupported work retains the complete classic path" );
idCVar r_rendererSharedFaultInject( "r_rendererSharedFaultInject", "0", CVAR_RENDERER | CVAR_INTEGER | CVAR_CHEAT, "qualification diagnostic: make the selected shared classic domains decline at their backend boundary with a named fallback, so the complete classic path runs (1 = subview, 2 = render-demo/Raven special frame, 4 = cinematic/authored post)", 0, 7, idCmdSystem::ArgCompletion_Integer<0,7> );
idCVar r_rendererModernLightingParity( "r_rendererModernLightingParity", "0", CVAR_RENDERER | CVAR_INTEGER, "diagnostic override forcing modern lighting-ownership parity contracts proven for bring-up capture: 1 = interaction, 2 = fog/blend, 4 = light grid, 8 = shadow receivers; 0 keeps every unproven domain on the ARB2 bridge", 0, 15, idCmdSystem::ArgCompletion_Integer<0,15> );
idCVar r_rendererModernClassicShapes( "r_rendererModernClassicShapes", "127", CVAR_RENDERER | CVAR_INTEGER, "rollback mask for shapes the classic-lighting corridor may own inside a modern visible frame: 1 = cutouts and baked-light receivers whose stage carries a texture matrix, vertex colour or stage expression, 2 = stencil-shadowed lights, 4 = lit materials with additive overlay stages (glows), which ARB2 draws over the composed frame, 8 = CPU-skinned and other front-end-deformed receivers, 16 = unlit classic ambient surfaces (decals, sky, glass, effects) handed to ARB2 in sort order, 32 = lit classic translucent receivers (translucentInteractions), 64 = shadow-mapped lights; clearing a bit hands frames with that shape back to the complete ARB2 path", 0, 127, idCmdSystem::ArgCompletion_Integer<0,127> );
idCVar r_rendererOwnershipCompose( "r_rendererOwnershipCompose", "0", CVAR_RENDERER | CVAR_BOOL, "let the aggregate modern executor and the shared classic world domains be requested together: the aggregate executor is asked first, and a view's pass goes to its shared domain or to ARB2 only when the aggregate did not compose the frame; 0 keeps the two ownership models mutually exclusive" );
idCVar r_rendererModernAutoPromote( "r_rendererModernAutoPromote", "0", CVAR_RENDERER | CVAR_BOOL, "allow r_glTier auto and r_renderer best to request the guarded modern visible path after promotion evidence and sign-off; off keeps ARB2 default" );
idCVar r_rendererPromotionEvidence( "r_rendererPromotionEvidence", "", CVAR_RENDERER, "Phase 8 validation evidence token required with r_rendererModernAutoPromote before automatic modern visible promotion" );
idCVar r_rendererShaderReload( "r_rendererShaderReload", "0", CVAR_RENDERER | CVAR_BOOL, "allow runtime reload of the internal modern GL shader library" );
idCVar r_rendererShaderAllTiers( "r_rendererShaderAllTiers", "0", CVAR_RENDERER | CVAR_BOOL, "build the internal modern GL shader library at every supported GLSL tier, not only the tier it draws with (shader validation; slower startup)" );
idCVar r_rendererModernVisibleDepth( "r_rendererModernVisibleDepth", "0", CVAR_RENDERER | CVAR_BOOL, "execute graph-backed modern depth and compatible shadow-depth passes while ARB2 remains the visible color path" );
idCVar r_rendererModernDepthDebug( "r_rendererModernDepthDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "modern depth debug overlay: 0 = off, 1 = scene depth, 2 = shadow-map depth", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_rendererModernOpaque( "r_rendererModernOpaque", "0", CVAR_RENDERER | CVAR_BOOL, "execute graph-backed modern opaque G-buffer passes while ARB2 remains the visible color path" );
idCVar r_rendererModernGBufferDebug( "r_rendererModernGBufferDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "modern G-buffer debug overlay: 0 = off, 1 = albedo, 2 = normal, 3 = material, 4 = emissive/light-grid", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_rendererModernDeferred( "r_rendererModernDeferred", "0", CVAR_RENDERER | CVAR_BOOL, "execute graph-backed modern deferred light resolve while ARB2 remains the visible color path" );
idCVar r_rendererModernDeferredDebug( "r_rendererModernDeferredDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "modern deferred resolve debug overlay: 0 = off, 1 = light contribution, 2 = cluster id, 3 = light count, 4 = fallback pressure", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_rendererForwardPlus( "r_rendererForwardPlus", "0", CVAR_RENDERER | CVAR_BOOL, "execute graph-backed modern clustered forward+ passes while ARB2 remains the visible color path" );
idCVar r_rendererClusterDebug( "r_rendererClusterDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "modern clustered light debug overlay: 0 = off, 1 = occupancy, 2 = light count, 3 = overflow", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_rendererOcclusion( "r_rendererOcclusion", "1", CVAR_RENDERER | CVAR_BOOL, "enable conservative modern visibility and occlusion culling for modern renderer passes; 0 disables the culling path instantly for debugging" );
idCVar r_rendererHiZ( "r_rendererHiZ", "1", CVAR_RENDERER | CVAR_BOOL, "allocate and build the modern scene Hi-Z depth pyramid when visibility culling has a depth producer" );
idCVar r_useSimpleInteraction( "r_useSimpleInteraction", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use Quake 4's simpler ARB interaction shader pair as an explicit compatibility fallback; may reduce material lighting quality" );
idCVar r_interactionColorMode( "r_interactionColorMode", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "interaction vertex-color mode: 0 = auto, 1 = packed env16.xy, 2 = vector env16/env17", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_appleARB2Interactions( "r_appleARB2Interactions", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "Apple GL 2.1 light-interaction handling: 0 = automatic stock GLSL interactions with simple ARB per-surface fallback, 1 = force simple ARB diagnostic, 2 = force full ARB diagnostic, 3 = emergency interaction bypass; requires vid_restart", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_shaderReport( "r_shaderReport", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "shader diagnostics: 0 = off, 1 = startup/vid_restart summary, 2 = also warn on invalid program use", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
// Deliberately not archived: this exists so the Apple GL 2.1 corridor can be
// reproduced from a Windows or Linux checkout without an Apple machine. On a
// darwin host the corridor is selected by the context shape and this cvar is
// not consulted.
idCVar r_forceAppleGL21InteractionCorridor( "r_forceAppleGL21InteractionCorridor", "0", CVAR_RENDERER | CVAR_BOOL, "non-Apple hosts only: treat a GL 2.1 compatibility context as the Apple GL 2.1 interaction corridor for reproduction; requires vid_restart" );

idCVar r_jitter( "r_jitter", "0", CVAR_RENDERER | CVAR_BOOL, "randomly subpixel jitter the projection matrix" );
idCVar r_levelshotSupersample( "r_levelshotSupersample", "1", CVAR_RENDERER | CVAR_FLOAT, "levelshot source scale: each 4:3 view is rendered this many times the tile height, then area-averaged down to the tile", 1.0f, 4.0f );

idCVar r_skipSuppress( "r_skipSuppress", "0", CVAR_RENDERER | CVAR_BOOL, "ignore the per-view suppressions" );
idCVar r_skipPostProcess( "r_skipPostProcess", "0", CVAR_RENDERER | CVAR_BOOL, "skip all post-process renderings" );
idCVar r_skipLightScale( "r_skipLightScale", "0", CVAR_RENDERER | CVAR_BOOL, "don't do any post-interaction light scaling, makes things dim on low-dynamic range cards" );
idCVar r_skipSky( "r_skipSky", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "skip sky rendering" );
idCVar r_skipInteractions( "r_skipInteractions", "0", CVAR_RENDERER | CVAR_BOOL, "skip all light/surface interaction drawing" );
idCVar r_skipDynamicTextures( "r_skipDynamicTextures", "0", CVAR_RENDERER | CVAR_BOOL, "don't dynamically create textures" );
idCVar r_skipCopyTexture( "r_skipCopyTexture", "0", CVAR_RENDERER | CVAR_BOOL, "do all rendering, but don't actually copyTexSubImage2D" );
idCVar r_skipBackEnd( "r_skipBackEnd", "0", CVAR_RENDERER | CVAR_BOOL, "don't draw anything" );
idCVar r_skipRender( "r_skipRender", "0", CVAR_RENDERER | CVAR_BOOL, "skip 3D rendering, but pass 2D" );
idCVar r_skipRenderContext( "r_skipRenderContext", "0", CVAR_RENDERER | CVAR_BOOL, "NULL the rendering context during backend 3D rendering" );
idCVar r_skipTranslucent( "r_skipTranslucent", "0", CVAR_RENDERER | CVAR_BOOL, "skip the translucent interaction rendering" );
idCVar r_skipAmbient( "r_skipAmbient", "0", CVAR_RENDERER | CVAR_BOOL, "bypasses all non-interaction drawing" );
idCVar r_skipNewAmbient( "r_skipNewAmbient", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "bypasses all vertex/fragment program ambient drawing" );
idCVar r_forceAmbient( "r_forceAmbient", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "force a single ambient light throughout the level if > 0 (intensity 0..1)", 0.0f, 1.0f );
idCVar r_useLightGrid( "r_useLightGrid", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use precomputed irradiance-volume atlases when present" );
idCVar r_lightGridIntensity( "r_lightGridIntensity", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "scales baked light-grid indirect diffuse contribution", 0.0f, 16.0f );
idCVar r_lightGridVisibilityFloor( "r_lightGridVisibilityFloor", "0.10", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "minimum baked light-grid probe visibility after visibility falloff", 0.0f, 1.0f );
idCVar r_lightGridIrradianceGamma( "r_lightGridIrradianceGamma", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "decodes baked LDR light-grid atlas samples before scene-referred blending", 0.25f, 4.0f );
idCVar r_lightGridMaxContribution( "r_lightGridMaxContribution", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "maximum per-channel baked light-grid contribution before bloom/HDR processing; 0 disables the cap", 0.0f, 16.0f );
idCVar r_lightGridReport( "r_lightGridReport", "0", CVAR_RENDERER | CVAR_INTEGER, "print light-grid receiver statistics every N frames while enabled", 0, 600 );
idCVar r_lightGridDebug( "r_lightGridDebug", "0", CVAR_RENDERER | CVAR_INTEGER, "debug baked light-grid indirect pass output: 0 normal, 1 receiver coverage, 2 irradiance, 3 coverage without depth, 4 albedo diagnostic, 5 final contribution, 6 manual depth accept, 7 sampled scene depth", 0, 7 );
idCVar r_lightGridDepthBiasFactor( "r_lightGridDepthBiasFactor", "0", CVAR_RENDERER | CVAR_FLOAT, "fallback polygon offset factor for depth-tested baked light-grid overlay receivers", -64.0f, 64.0f );
idCVar r_lightGridDepthBiasUnits( "r_lightGridDepthBiasUnits", "0", CVAR_RENDERER | CVAR_FLOAT, "fallback polygon offset units for depth-tested baked light-grid overlay receivers", -4096.0f, 4096.0f );
idCVar r_lightGridDepthTolerance( "r_lightGridDepthTolerance", "0.005", CVAR_RENDERER | CVAR_FLOAT, "normalized depth tolerance for clipping baked light-grid receivers against captured scene depth", 0.0f, 0.1f );
idCVar r_lightGridPortalBlend( "r_lightGridPortalBlend", "64", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "world-unit radius for blending indirect light grids across visible portal boundaries; 0 disables", 0.0f, 256.0f );
idCVar r_useBPTC( "r_useBPTC", "1", CVAR_RENDERER | CVAR_BOOL, "use BPTC (BC7 and BC6H) textures where the graphics support them; 0 treats the renderer as having none, so BC7 and BC6H files take the decode paths an OpenGL Mac takes. Takes effect on vid_restart" );
idCVar r_lightGridSoftwareDecode( "r_lightGridSoftwareDecode", "0", CVAR_RENDERER | CVAR_BOOL, "decode DXT- and BC6H-compressed light-grid pack atlases in software even where the GPU samples them; renderers without S3TC (DXT) or BPTC (BC6H) always do, so 1 tests that path" );
idCVar r_lightGridPreload( "r_lightGridPreload", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "preload every light-grid atlas while loading a map; 0 streams visible areas on demand, 1 avoids area-transition uploads at the cost of longer map loads and more VRAM" );
idCVar r_lightGridResidencyFrames( "r_lightGridResidencyFrames", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "frames to keep light-grid atlases resident after visible/neighbor use; 0 disables runtime purging", 0, 3600, idCmdSystem::ArgCompletion_Integer<0,3600> );
idCVar r_lightGridBakeWorkers( "r_lightGridBakeWorkers", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "worker threads for light-grid probe integration (-1 = disabled, 0 = auto, 1..8 = explicit)", -1, 8, idCmdSystem::ArgCompletion_Integer<-1,8> );
idCVar r_lightGridBakeAsyncReadback( "r_lightGridBakeAsyncReadback", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "use async pixel-pack-buffer readback for light-grid baking when supported" );
idCVar r_lightGridBakeMemoryMB( "r_lightGridBakeMemoryMB", "12", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "transient memory budget in MB for in-flight light-grid bake jobs (lower reduces RAM/pagefile use)", 4, 256, idCmdSystem::ArgCompletion_Integer<4,256> );
idCVar r_lightGridBakeReadbackSlots( "r_lightGridBakeReadbackSlots", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "async readback slots for light-grid baking (0 = auto, 1..16 = explicit; lower reduces driver/GPU memory use)", 0, 16, idCmdSystem::ArgCompletion_Integer<0,16> );
idCVar r_skipBlendLights( "r_skipBlendLights", "0", CVAR_RENDERER | CVAR_BOOL, "skip all blend lights" );
idCVar r_skipFogLights( "r_skipFogLights", "0", CVAR_RENDERER | CVAR_BOOL, "skip all fog lights" );
idCVar r_skipPlayerVisibilityEffects( "r_skipPlayerVisibilityEffects", "0", CVAR_RENDERER | CVAR_BOOL, "skip the multiplayer player brightskin / rimlight / outline overlays" );
idCVar r_playerRimlightPower( "r_playerRimlightPower", "2.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "multiplayer player rimlight falloff exponent; higher tightens the band to the silhouette, lower spreads it across the body", RB_PLAYER_RIMLIGHT_MIN_POWER, RB_PLAYER_RIMLIGHT_MAX_POWER );
idCVar r_playerRimlightFloor( "r_playerRimlightFloor", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "multiplayer player rimlight floor; lifts the whole body by this much of the rim strength so a player facing the camera is still tinted", RB_PLAYER_RIMLIGHT_MIN_FLOOR, RB_PLAYER_RIMLIGHT_MAX_FLOOR );
idCVar r_skipDeforms( "r_skipDeforms", "0", CVAR_RENDERER | CVAR_BOOL, "leave all deform materials in their original state" );
idCVar r_skipFrontEnd( "r_skipFrontEnd", "0", CVAR_RENDERER | CVAR_BOOL, "bypasses all front end work, but 2D gui rendering still draws" );
idCVar r_skipUpdates( "r_skipUpdates", "0", CVAR_RENDERER | CVAR_BOOL, "1 = don't accept any entity or light updates, making everything static" );
idCVar r_skipEntities( "r_skipEntities", "0", CVAR_RENDERER | CVAR_BOOL, "skip non-world render entities for renderer diagnostics" );
idCVar r_skipDecals( "r_skipDecals", "0", CVAR_RENDERER | CVAR_BOOL, "skip decal surfaces" );
idCVar r_skipOverlays( "r_skipOverlays", "0", CVAR_RENDERER | CVAR_BOOL, "skip overlay surfaces" );
idCVar r_skipSpecular( "r_skipSpecular", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_CHEAT | CVAR_ARCHIVE, "use black for specular1" );
idCVar r_skipBump( "r_skipBump", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE, "uses a flat surface instead of the bump map" );
idCVar r_skipDiffuse( "r_skipDiffuse", "0", CVAR_RENDERER | CVAR_BOOL, "use black for diffuse" );
idCVar r_skipROQ( "r_skipROQ", "0", CVAR_RENDERER | CVAR_BOOL, "skip ROQ decoding" );

idCVar r_ignore( "r_ignore", "0", CVAR_RENDERER, "used for random debugging without defining new vars" );
idCVar r_ignore2( "r_ignore2", "0", CVAR_RENDERER, "used for random debugging without defining new vars" );
idCVar r_usePreciseTriangleInteractions( "r_usePreciseTriangleInteractions", "0", CVAR_RENDERER | CVAR_BOOL, "1 = do winding clipping to determine if each ambiguous tri should be lit" );
idCVar r_useCulling( "r_useCulling", "2", CVAR_RENDERER | CVAR_INTEGER, "0 = none, 1 = sphere, 2 = sphere + box", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_useLightCulling( "r_useLightCulling", "3", CVAR_RENDERER | CVAR_INTEGER, "0 = none, 1 = box, 2 = exact clip of polyhedron faces, 3 = also areas", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_useLightScissors( "r_useLightScissors", "1", CVAR_RENDERER | CVAR_BOOL, "1 = use custom scissor rectangle for each light" );
idCVar r_useClippedLightScissors( "r_useClippedLightScissors", "1", CVAR_RENDERER | CVAR_INTEGER, "0 = full screen when near clipped, 1 = exact when near clipped, 2 = exact always", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_useEntityCulling( "r_useEntityCulling", "1", CVAR_RENDERER | CVAR_BOOL, "0 = none, 1 = box" );
idCVar r_useEntityScissors( "r_useEntityScissors", "1", CVAR_RENDERER | CVAR_BOOL, "1 = use custom scissor rectangle for each entity" );
idCVar r_useInteractionCulling( "r_useInteractionCulling", "1", CVAR_RENDERER | CVAR_BOOL, "1 = cull interactions" );
idCVar r_useInteractionScissors( "r_useInteractionScissors", "2", CVAR_RENDERER | CVAR_INTEGER, "1 = use a custom scissor rectangle for each shadow interaction, 2 = also crop using portal scissors", -2, 2, idCmdSystem::ArgCompletion_Integer<-2,2> );
idCVar r_limitBatchSize( "r_limitBatchSize", "0", CVAR_RENDERER | CVAR_INTEGER, "retail light-path batch-size cutoff in indexes (0 = disabled)" );
idCVar r_useShadowCulling( "r_useShadowCulling", "1", CVAR_RENDERER | CVAR_BOOL, "try to cull shadows from partially visible lights" );
idCVar r_useFrustumFarDistance( "r_useFrustumFarDistance", "0", CVAR_RENDERER | CVAR_FLOAT, "if != 0 force the view frustum far distance to this distance" );
idCVar r_logFile( "r_logFile", "0", CVAR_RENDERER | CVAR_INTEGER, "number of frames to emit GL logs" );
idCVar r_clear( "r_clear", "2", CVAR_RENDERER, "force screen clear every frame, 1 = purple, 2 = black, 'r g b' = custom" );
idCVar r_offsetFactor( "r_offsetfactor", "0", CVAR_RENDERER | CVAR_FLOAT, "polygon offset parameter" );
idCVar r_offsetUnits( "r_offsetunits", "-600", CVAR_RENDERER | CVAR_FLOAT, "polygon offset parameter" );
idCVar r_shadowPolygonOffset( "r_shadowPolygonOffset", "-1", CVAR_RENDERER | CVAR_FLOAT, "bias value added to depth test for stencil shadow drawing" );
idCVar r_shadowPolygonFactor( "r_shadowPolygonFactor", "0", CVAR_RENDERER | CVAR_FLOAT, "scale value for stencil shadow drawing" );
idCVar r_shadowMapSize( "r_shadowMapSize", "1024", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "square resolution for the simple projected-light shadow map", 128, 4096 );
idCVar r_shadowMapBias( "r_shadowMapBias", "0.00016", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "constant receiver depth bias for projected shadow maps", 0.0f, 0.05f );
idCVar r_shadowMapNormalBias( "r_shadowMapNormalBias", "0.00075", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "geometric normal bias added on sloped projected-light receivers", 0.0f, 0.05f );
idCVar r_shadowMapPointBias( "r_shadowMapPointBias", "0.00010", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "constant receiver depth bias for point-light shadow maps", 0.0f, 0.05f );
idCVar r_shadowMapPointNormalBias( "r_shadowMapPointNormalBias", "0.0010", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "geometric normal bias added on sloped point-light receivers", 0.0f, 0.05f );
idCVar r_shadowMapPointMaxWorldBias( "r_shadowMapPointMaxWorldBias", "4.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "maximum combined point-shadow receiver depth bias and normal offset at the padded far envelope, in world units; 0 disables the cap", 0.0f, 64.0f );
// Default projected filtering is PCSS-lite (r_shadowMapFilterMode 2), where this
// radius is the penumbra's minimum rather than a fixed PCF width.
idCVar r_shadowMapFilterRadius( "r_shadowMapFilterRadius", "2.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "projected-light PCF radius in texels for the simple shadow-map path", 0.0f, 8.0f );
idCVar r_shadowMapPointFilterRadius( "r_shadowMapPointFilterRadius", "1.0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "point-light PCF radius in texels for the simple shadow-map path", 0.0f, 8.0f );
idCVar r_shadowMapProjectionPad( "r_shadowMapProjectionPad", "0.15", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "normalized padding applied around projected-light shadow-map coverage", 0.0f, 1.0f );
idCVar r_shadowMapCascadeCount( "r_shadowMapCascadeCount", "4", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "number of projected-light cascades when r_shadowMapCSM is enabled", 1, 4, idCmdSystem::ArgCompletion_Integer<1,4> );
idCVar r_shadowMapCascadeDistance( "r_shadowMapCascadeDistance", "1536", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "camera-space distance covered by the cropped projected-light cascades", 64.0f, 8192.0f );
idCVar r_shadowMapCascadeLambda( "r_shadowMapCascadeLambda", "0.75", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "blend factor between uniform and logarithmic projected-light cascade splits", 0.0f, 1.0f );
idCVar r_shadowMapCascadeBlend( "r_shadowMapCascadeBlend", "0.15", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "fraction of each projected-light cascade range used to blend into the next cascade", 0.0f, 0.5f );
idCVar r_shadowMapDebugOverlay( "r_shadowMapDebugOverlay", "0", CVAR_RENDERER | CVAR_INTEGER,
	"shadow-map overlay: 0 = off, 1 = show the selected shadow map as a top-left mini-map with stats",
	0, 1, idCmdSystem::ArgCompletion_Integer<0, 1> );
idCVar r_shadowMapDebugMode( "r_shadowMapDebugMode", "0", CVAR_RENDERER | CVAR_INTEGER,
	"projected shadow-map debug mode: 0 = off, 1 = atlas UV/depth, 2 = cascade index, 3 = projected UV, 4 = projected depth, 5 = projected w, 6 = invalid mask, 7 = bias heatmap, 8 = bias off, 9 = PCF off, 10 = caster offset off, 11 = receiver-plane bias off, 12 = compare-depth delta, 13 = receiver eligibility, 14 = receiver fallback reason",
	0, SHADOWMAP_DEBUGMODE_COUNT - 1, idCmdSystem::ArgCompletion_Integer<0, SHADOWMAP_DEBUGMODE_COUNT - 1> );
idCVar r_shadowMapCascadeStableExtent( "r_shadowMapCascadeStableExtent", "2", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "how many of a cascaded light's nearest fitted cascades are sized by the bounding sphere of their view slice, so that their texel size does not change as the view turns: 0 = none (the tight light-space box, finer in some directions and resampled as the view turns), 2 = the two nearest, where the shifting shows most and costs least, 4 = all; needs r_shadowMapCascadeStabilize", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_shadowMapCascadeStabilize( "r_shadowMapCascadeStabilize", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "snap projected-light cascade bounds to texels to reduce shimmering" );
idCVar r_shadowMapCascadeFarCache( "r_shadowMapCascadeFarCache", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "OpenGL: keep the whole-light cascade's still scenery between frames and draw only moving casters over it; 0 redraws it with the other cascades every frame" );
idCVar r_shadowMapCascadeFarMap( "r_shadowMapCascadeFarMap", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "the last cascade holds the light's whole shadow map, so shadows continue past r_shadowMapCascadeDistance; 0 fits every cascade to the view and leaves receivers past the reach unshadowed" );
idCVar r_shadowMapPointFarScale( "r_shadowMapPointFarScale", "1.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "padding multiplier applied to point-light shadow-map range", 1.0f, 4.0f );
idCVar r_shadowMapPolygonFactor( "r_shadowMapPolygonFactor", "0.25", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "slope-scale depth bias used when rendering shadow-map casters", 0.0f, 16.0f );
idCVar r_shadowMapPolygonOffset( "r_shadowMapPolygonOffset", "0.5", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "constant depth bias used when rendering shadow-map casters", 0.0f, 64.0f );
static idCVar r_shadowMapContactQualityMigrated( "r_shadowMapContactQualityMigrated", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for legacy broad shadow filtering defaults" );
static idCVar r_shadowMapFilterDefaultsMigrated( "r_shadowMapFilterDefaultsMigrated", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the legacy fixed-PCF projected shadow filter defaults" );
static idCVar r_shadowMapPointCacheDefaultsMigrated( "r_shadowMapPointCacheDefaultsMigrated", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the legacy twelve-slot point shadow cache" );
static idCVar r_pbrMaterialsDefaultMigrated( "r_pbrMaterialsDefaultMigrated", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the PBR material default" );
static idCVar r_temporalAADefaultMigrated( "r_temporalAADefaultMigrated", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "one-time migration flag for the automatic temporal AA default" );
extern idCVar r_temporalAA;
idCVar r_frontBuffer( "r_frontBuffer", "0", CVAR_RENDERER | CVAR_BOOL, "draw to front buffer for debugging" );
idCVar r_skipSubviews( "r_skipSubviews", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = don't render any gui elements on surfaces" );
idCVar r_skipSubviewClip( "r_skipSubviewClip", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_CHEAT, "1 = draw mirror views without their clip plane (diagnostic)" );
idCVar r_skipParticles( "r_skipParticles", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = skip all particle systems", 0, 1, idCmdSystem::ArgCompletion_Integer<0,1> );
idCVar r_subviewOnly( "r_subviewOnly", "0", CVAR_RENDERER | CVAR_BOOL, "1 = don't render main view, allowing subviews to be debugged" );
idCVar r_shadows( "r_shadows", "1", CVAR_RENDERER | CVAR_BOOL  | CVAR_ARCHIVE, "enable shadows" );
idCVar r_testARBProgram( "r_testARBProgram", "0", CVAR_RENDERER | CVAR_BOOL, "experiment with vertex/fragment programs" );
idCVar r_testGamma( "r_testGamma", "0", CVAR_RENDERER | CVAR_FLOAT, "if > 0 draw a grid pattern to test gamma levels", 0, 195 );
idCVar r_testGammaBias( "r_testGammaBias", "0", CVAR_RENDERER | CVAR_FLOAT, "if > 0 draw a grid pattern to test gamma levels" );
idCVar r_testStepGamma( "r_testStepGamma", "0", CVAR_RENDERER | CVAR_FLOAT, "if > 0 draw a grid pattern to test gamma levels" );
idCVar r_lightScale( "r_lightScale", "2", CVAR_RENDERER | CVAR_FLOAT, "all light intensities are multiplied by this" );
idCVar r_lightDetailLevel( "r_lightDetailLevel", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "minimum light detail level to render; 0 keeps all authored lights active", 0.0f, 10.0f );
idCVar r_lightSourceRadius( "r_lightSourceRadius", "0", CVAR_RENDERER | CVAR_FLOAT, "for soft-shadow sampling" );
idCVar r_flareSize( "r_flareSize", "1", CVAR_RENDERER | CVAR_FLOAT, "scale the flare deforms from the material def" ); 

idCVar r_useExternalShadows( "r_useExternalShadows", "1", CVAR_RENDERER | CVAR_INTEGER, "1 = skip drawing caps when outside the light volume, 2 = force to no caps for testing", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_useOptimizedShadows( "r_useOptimizedShadows", "1", CVAR_RENDERER | CVAR_BOOL, "use the dmap generated static shadow volumes" );
idCVar r_useScissor( "r_useScissor", "1", CVAR_RENDERER | CVAR_BOOL, "scissor clip as portals and lights are processed" );
idCVar r_useCombinerDisplayLists( "r_useCombinerDisplayLists", "1", CVAR_RENDERER | CVAR_BOOL | CVAR_NOCHEAT, "put all nvidia register combiner programming in display lists" );
idCVar r_useDepthBoundsTest( "r_useDepthBoundsTest", "1", CVAR_RENDERER | CVAR_BOOL, "use depth bounds test to reduce shadow fill" );
idCVar r_interactionDepthBounds( "r_interactionDepthBounds", "1", CVAR_RENDERER | CVAR_BOOL, "use hardware depth bounds test on opaque light interactions (0 = off, for comparison)" );

idCVar r_screenFraction( "r_screenFraction", "100", CVAR_ARCHIVE | CVAR_RENDERER | CVAR_INTEGER, "main-scene resolution scale percentage; values above 100 enable offscreen supersampling", 10, 200 );
idCVar r_resolutionScaleMode( "r_resolutionScaleMode", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "screen-fraction mode below native resolution: 0 = legacy cropped world viewport with no upscale (fill-rate testing), 1 = bilinear upscale, 2 = high-quality upscale, 3 = nearest-neighbour upscale (sharp, no blur). On OpenGL ES 1 and 2 crop the world render and blit it back out bilinear and 3 does the same with a point filter. Every mode leaves the HUD and menus at native resolution; supersampling uses the scene-target resolve path", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_resolutionScaleSharpness( "r_resolutionScaleSharpness", "0.4", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT, "sharpening amount for high-quality resolution scaling", 0.0f, 1.5f );
idCVar r_demonstrateBug( "r_demonstrateBug", "0", CVAR_RENDERER | CVAR_BOOL, "used during development to show IHV's their problems" );
idCVar r_usePortals( "r_usePortals", "1", CVAR_RENDERER | CVAR_BOOL, " 1 = use portals to perform area culling, otherwise draw everything" );
// Retail defaults to 1: a portal farther than its authored fade range stops the view flood, so
// windows and doorways tagged with a fade (mcc_1's medical bay window, 200 units) turn opaque.
// The cull only saved 2005-era fill rate, so openQ4 keeps every portal open unless asked.
idCVar r_portalsDistanceCull( "r_portalsDistanceCull", "0", CVAR_RENDERER | CVAR_BOOL, "1 = stop drawing areas behind portals beyond their authored fade distance, as retail Quake 4 did" );
idCVar r_singleLight( "r_singleLight", "-1", CVAR_RENDERER | CVAR_INTEGER, "suppress all but one light" );
idCVar r_singleEntity( "r_singleEntity", "-1", CVAR_RENDERER | CVAR_INTEGER, "suppress all but one entity" );
idCVar r_skipEntity( "r_skipEntity", "", CVAR_RENDERER | CVAR_CHEAT, "suppress these entities and their shadows: listRenderEntityDefs indexes, space separated (capture plates)" );
idCVar r_onlyEntities( "r_onlyEntities", "", CVAR_RENDERER | CVAR_CHEAT, "draw only these entities: listRenderEntityDefs indexes, space separated (capture mattes)" );
idCVar r_singleSurface( "r_singleSurface", "-1", CVAR_RENDERER | CVAR_INTEGER, "suppress all but one surface on each entity" );
idCVar r_singleArea( "r_singleArea", "0", CVAR_RENDERER | CVAR_BOOL, "only draw the portal area the view is actually in" );
idCVar r_forceLoadImages( "r_forceLoadImages", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "draw all images to screen after registration" );
idCVar r_orderIndexes( "r_orderIndexes", "1", CVAR_RENDERER | CVAR_BOOL, "perform index reorganization to optimize vertex use" );
idCVar r_lightAllBackFaces( "r_lightAllBackFaces", "0", CVAR_RENDERER | CVAR_BOOL, "light all the back faces, even when they would be shadowed" );

// visual debugging info
idCVar r_showPortals( "r_showPortals", "0", CVAR_RENDERER | CVAR_BOOL, "draw portal outlines in color based on passed / not passed" );
idCVar r_showUnsmoothedTangents( "r_showUnsmoothedTangents", "0", CVAR_RENDERER | CVAR_BOOL, "if 1, put all nvidia register combiner programming in display lists" );
idCVar r_showSilhouette( "r_showSilhouette", "0", CVAR_RENDERER | CVAR_BOOL, "highlight edges that are casting shadow planes" );
idCVar r_reportSilhouetteEdgeWarnings( "r_reportSilhouetteEdgeWarnings", "0", CVAR_RENDERER | CVAR_BOOL, "print developer warnings for duplicate/tripled silhouette edges while building triangle surfaces" );
idCVar r_showVertexColor( "r_showVertexColor", "0", CVAR_RENDERER | CVAR_BOOL, "draws all triangles with the solid vertex color" );
idCVar r_showUpdates( "r_showUpdates", "0", CVAR_RENDERER | CVAR_BOOL, "report entity and light updates and ref counts" );
idCVar r_showDemo( "r_showDemo", "0", CVAR_RENDERER | CVAR_BOOL, "report reads and writes to the demo file" );
idCVar r_showDynamic( "r_showDynamic", "0", CVAR_RENDERER | CVAR_BOOL, "report stats on dynamic surface generation" );
idCVar r_showLightScale( "r_showLightScale", "0", CVAR_RENDERER | CVAR_BOOL, "report the scale factor applied to drawing for overbrights" );
idCVar r_showDefs( "r_showDefs", "0", CVAR_RENDERER | CVAR_BOOL, "report the number of modeDefs and lightDefs in view" );
idCVar r_showTrace( "r_showTrace", "0", CVAR_RENDERER | CVAR_INTEGER, "show the intersection of an eye trace with the world", idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_showIntensity( "r_showIntensity", "0", CVAR_RENDERER | CVAR_BOOL, "draw the screen colors based on intensity, red = 0, green = 128, blue = 255" );
idCVar r_showImages( "r_showImages", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = show all images instead of rendering, 2 = show in proportional size", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_showSmp( "r_showSmp", "0", CVAR_RENDERER | CVAR_BOOL, "show which end (front or back) is blocking" );
idCVar r_showLights( "r_showLights", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = just print volumes numbers, highlighting ones covering the view, 2 = also draw planes of each volume, 3 = also draw edges of each volume", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showViewLights( "r_showViewLights", "0", CVAR_RENDERER | CVAR_INTEGER, "view-origin light diagnostics: 0 = off, 1 = print affecting lights when the set changes, 2 = print affecting lights every interval, 3 = also include visible non-affecting lights", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showViewLightsInterval( "r_showViewLightsInterval", "10", CVAR_RENDERER | CVAR_INTEGER, "frames between repeated view-origin light reports when r_showViewLights is 2 or 3", 1, 3600 );
idCVar r_showViewLightsVisuals( "r_showViewLightsVisuals", "0", CVAR_RENDERER | CVAR_BOOL, "draw persistent origin/color/radius overlays for the lights most recently reported by r_showViewLights" );
idCVar r_showLightGrid( "r_showLightGrid", "0", CVAR_RENDERER | CVAR_INTEGER, "irradiance-volume debug: 0 = off, 1 = current area valid probes, 2 = all valid probes, 3 = include invalid probes", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showShadows( "r_showShadows", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = visualize the stencil shadow volumes, 2 = draw filled in", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showShadowCount( "r_showShadowCount", "0", CVAR_RENDERER | CVAR_INTEGER, "colors screen based on shadow volume depth complexity, >= 2 = print overdraw count based on stencil index values, 3 = only show turboshadows, 4 = only show static shadows", 0, 4, idCmdSystem::ArgCompletion_Integer<0,4> );
idCVar r_showLightScissors( "r_showLightScissors", "0", CVAR_RENDERER | CVAR_BOOL, "show light scissor rectangles" );
idCVar r_showEntityScissors( "r_showEntityScissors", "0", CVAR_RENDERER | CVAR_BOOL, "show entity scissor rectangles" );
idCVar r_showInteractionFrustums( "r_showInteractionFrustums", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = show a frustum for each interaction, 2 = also draw lines to light origin, 3 = also draw entity bbox", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showInteractionScissors( "r_showInteractionScissors", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = show screen rectangle which contains the interaction frustum, 2 = also draw construction lines", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_showLightCount( "r_showLightCount", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = colors surfaces based on light count, 2 = also count everything through walls, 3 = also print overdraw", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showViewEntitys( "r_showViewEntitys", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = displays the bounding boxes of all view models, 2 = print index numbers" );
idCVar r_showTris( "r_showTris", "0", CVAR_RENDERER | CVAR_INTEGER, "enables wireframe rendering of the world, 1 = only draw visible ones, 2 = draw all front facing, 3 = draw all", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showSurfaceInfo( "r_showSurfaceInfo", "0", CVAR_RENDERER | CVAR_BOOL, "show surface material name under crosshair" );
idCVar r_showNormals( "r_showNormals", "0", CVAR_RENDERER | CVAR_FLOAT, "draws wireframe normals" );
idCVar r_showMemory( "r_showMemory", "0", CVAR_RENDERER | CVAR_BOOL, "print frame memory utilization" );
idCVar r_showCull( "r_showCull", "0", CVAR_RENDERER | CVAR_BOOL, "report sphere and box culling stats" );
idCVar r_showInteractions( "r_showInteractions", "0", CVAR_RENDERER | CVAR_BOOL, "report interaction generation activity" );
idCVar r_showDepth( "r_showDepth", "0", CVAR_RENDERER | CVAR_BOOL, "display the contents of the depth buffer and the depth range" );
idCVar r_showSurfaces( "r_showSurfaces", "0", CVAR_RENDERER | CVAR_BOOL, "report surface/light/shadow counts" );
idCVar r_showViewBuildTimes( "r_showViewBuildTimes", "0", CVAR_RENDERER | CVAR_INTEGER, "print CPU timings for render-view construction: 1 = primary views, 2 = all views", 0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );
idCVar r_showViewBuildTimesInterval( "r_showViewBuildTimesInterval", "60", CVAR_RENDERER | CVAR_INTEGER, "frames between r_showViewBuildTimes reports", 1, 3600 );
idCVar r_showPrimitives( "r_showPrimitives", "0", CVAR_RENDERER | CVAR_INTEGER, "report drawsurf/index/vertex counts" );
idCVar r_showEdges( "r_showEdges", "0", CVAR_RENDERER | CVAR_BOOL, "draw the sil edges" );
idCVar r_showTexturePolarity( "r_showTexturePolarity", "0", CVAR_RENDERER | CVAR_BOOL, "shade triangles by texture area polarity" );
idCVar r_showTangentSpace( "r_showTangentSpace", "0", CVAR_RENDERER | CVAR_INTEGER, "shade triangles by tangent space, 1 = use 1st tangent vector, 2 = use 2nd tangent vector, 3 = use normal vector", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_showDominantTri( "r_showDominantTri", "0", CVAR_RENDERER | CVAR_BOOL, "draw lines from vertexes to center of dominant triangles" );
idCVar r_showAlloc( "r_showAlloc", "0", CVAR_RENDERER | CVAR_BOOL, "report alloc/free counts" );
idCVar r_showTextureVectors( "r_showTextureVectors", "0", CVAR_RENDERER | CVAR_FLOAT, " if > 0 draw each triangles texture (tangent) vectors" );
idCVar r_showOverDraw( "r_showOverDraw", "0", CVAR_RENDERER | CVAR_INTEGER, "1 = geometry overdraw, 2 = light interaction overdraw, 3 = geometry and light interaction overdraw", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );

idCVar r_lockSurfaces( "r_lockSurfaces", "0", CVAR_RENDERER | CVAR_BOOL, "allow moving the view point without changing the composition of the scene, including culling" );
idCVar r_useEntityCallbacks( "r_useEntityCallbacks", "1", CVAR_RENDERER | CVAR_BOOL, "if 0, issue the callback immediately at update time, rather than defering" );

idCVar r_showSkel( "r_showSkel", "0", CVAR_RENDERER | CVAR_INTEGER, "draw the skeleton when model animates, 1 = draw model with skeleton, 2 = draw skeleton only, 3 = draw joints only", 0, 3, idCmdSystem::ArgCompletion_Integer<0,3> );
idCVar r_jointNameScale( "r_jointNameScale", "0.02", CVAR_RENDERER | CVAR_FLOAT, "size of joint names when r_showskel is set to 1" );
idCVar r_jointNameOffset( "r_jointNameOffset", "0.5", CVAR_RENDERER | CVAR_FLOAT, "offset of joint names when r_showskel is set to 1" );

idCVar r_cgVertexProfile( "r_cgVertexProfile", "best", CVAR_RENDERER | CVAR_ARCHIVE, "arbvp1, vp20, vp30" );     
idCVar r_cgFragmentProfile( "r_cgFragmentProfile", "best", CVAR_RENDERER | CVAR_ARCHIVE, "arbfp1, fp30" );

idCVar r_debugLineDepthTest( "r_debugLineDepthTest", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "perform depth test on debug lines" );
idCVar r_debugLineWidth( "r_debugLineWidth", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL, "width of debug lines" );
idCVar r_debugArrowStep( "r_debugArrowStep", "120", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "step size of arrow cone line rotation in degrees", 0, 120 );
idCVar r_debugPolygonFilled( "r_debugPolygonFilled", "1", CVAR_RENDERER | CVAR_BOOL, "draw a filled polygon" );

idCVar r_materialOverride( "r_materialOverride", "", CVAR_RENDERER, "overrides all materials", idCmdSystem::ArgCompletion_Decl<DECL_MATERIAL> );

idCVar r_debugRenderToTexture( "r_debugRenderToTexture", "0", CVAR_RENDERER | CVAR_INTEGER, "" );

/*
=================
R_CheckExtension
=================
*/
bool R_CheckExtension( const char *name ) {
	if ( name == NULL || name[0] == '\0' ) {
		return false;
	}

	if ( !GLCapabilityProbe_HasExtension( name ) ) {
		common->Printf( "X..%s not found\n", name );
		return false;
	}

	common->Printf( "...using %s\n", name );
	return true;
}

static void R_RendererTierSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererTierSelect_RunSelfTest() ) {
		common->Warning( "Renderer tier selector self-test failed" );
	}
}

static void R_RendererTierContractSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererTierContract_RunSelfTest() ) {
		common->Warning( "Renderer tier contract self-test failed" );
	}
}

static void R_RendererContextLadderSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererContextLadder_RunSelfTest() ) {
		common->Warning( "Renderer context ladder self-test failed" );
	}
}

static void R_RendererCompatibilityGatesSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererCompatibilityGates_RunSelfTest() ) {
		common->Warning( "Renderer compatibility gates self-test failed" );
	}
}

static void R_RendererBenchmarkSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererBenchmark_RunSelfTest() ) {
		common->Warning( "Renderer benchmark self-test failed" );
	}
}

static void R_RendererDefaultPromotionSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererDefaultPromotion_RunSelfTest() ) {
		common->Warning( "Renderer default promotion self-test failed" );
	}
}

static void R_RendererDefaultSafetySelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererDefaultSafety_RunSelfTest() ) {
		common->Warning( "Renderer default safety self-test failed" );
	}
}

static void R_RendererBenchmarkCapture_f( const idCmdArgs &args ) {
	if ( args.Argc() > 2 ) {
		common->Printf( "usage: rendererBenchmarkCapture [\"relative CSV path\"]\n" );
		return;
	}
	RendererBenchmarks_PrintLatestCapture();
	RendererBenchmarks_PrintTimingMarker();
	if ( args.Argc() > 1 ) {
		RendererBenchmarks_WriteTimingTrace( args.Argv( 1 ) );
	}
}

static void R_RendererUploadSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererUpload_RunSelfTest() ) {
		common->Warning( "Renderer upload self-test failed" );
	}
}

static void R_RendererGpuTimerSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererGpuTimer_RunSelfTest() ) {
		common->Warning( "Renderer GPU timer self-test failed" );
	}
}

static void R_RendererScenePacketSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererScenePacket_RunSelfTest() ) {
		common->Warning( "Renderer scene-packet self-test failed" );
	}
}

static void R_RendererRenderGraphSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererRenderGraph_RunSelfTest() ) {
		common->Warning( "Renderer render-graph self-test failed" );
	}
}

static void R_RendererRenderGraphResourceSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererRenderGraphResource_RunSelfTest() ) {
		common->Warning( "Renderer render-graph resource self-test failed" );
	}
}

static void R_RendererRenderGraphResourceDump_f( const idCmdArgs &args ) {
	(void)args;
	R_RenderGraphResources_DumpLatest();
}

static void R_RendererMaterialResourceTableSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererMaterialResourceTable_RunSelfTest() ) {
		common->Warning( "Renderer material resource-table self-test failed" );
	}
}

static void R_RendererClassicGuiDomainSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicGuiDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicGuiDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicGuiDomain self-test failed" );
	}
}

static void R_RendererClassicCinematicPostDomainSelfTest_f(
		const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicCinematicPostDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicCinematicPostDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicCinematicPostDomain self-test failed" );
	}
}

static void R_RendererClassicSpecialFrameDomainSelfTest_f(
		const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicSpecialFrameDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicSpecialFrameDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicSpecialFrameDomain self-test failed" );
	}
}

static void R_RendererClassicWorldAmbientDomainSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicWorldAmbientDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicWorldAmbientDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicWorldAmbientDomain self-test failed" );
	}
}

static void R_RendererClassicInteractionDomainSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicInteractionDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicInteractionDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicInteractionDomain self-test failed" );
	}
}

static void R_RendererClassicFogBlendDomainSelfTest_f(
		const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicFogBlendDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicFogBlendDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicFogBlendDomain self-test failed" );
	}
}

static void R_RendererClassicSubviewDomainSelfTest_f(
		const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicSubviewDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicSubviewDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicSubviewDomain self-test failed" );
	}
}

static void R_RendererClassicDeformDomainSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( RendererClassicDeformDomain_RunSelfTest() ) {
		common->Printf( "RendererClassicDeformDomain self-test passed\n" );
	} else {
		common->Warning( "RendererClassicDeformDomain self-test failed" );
	}
}

static void R_RendererGpuSkinningSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( R_GpuSkinning_RunSelfTest() ) {
		common->Printf( "RendererGpuSkinning self-test passed\n" );
	} else {
		common->Warning( "RendererGpuSkinning self-test failed" );
	}
}

static void R_RendererContractsSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( RendererContracts_RunSelfTest() ) {
		common->Printf( "RendererContracts self-test passed\n" );
	} else {
		common->Warning( "RendererContracts self-test failed" );
	}
}

static void R_RendererPBRMaterialSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !R_PBRMaterialParserSelfTest() ) {
		common->Warning( "Renderer PBR material parser self-test failed" );
		return;
	}
	common->Printf( "RendererPBRMaterial self-test passed\n" );
}

static void R_RendererMaterialResourceTableDump_f( const idCmdArgs &args ) {
	(void)args;
	R_MaterialResourceTable_DumpLatest();
}

static void R_RendererGeometryResourceSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererGeometryResource_RunSelfTest() ) {
		common->Warning( "Renderer geometry resource self-test failed" );
	}
}

static void R_RendererGLStateCacheSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererGLStateCache_RunSelfTest() ) {
		common->Warning( "Renderer GL state-cache self-test failed" );
	}
}

static void R_RendererModernGLExecutorSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernGLExecutor_RunSelfTest() ) {
		common->Warning( "Renderer modern GL executor self-test failed" );
	}
}

static void R_RendererGpuDrivenSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererGpuDriven_RunSelfTest() ) {
		common->Warning( "Renderer GPU-driven self-test failed" );
	}
}

static void R_RendererVisiblePathSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererVisiblePath_RunSelfTest() ) {
		common->Warning( "Renderer visible modern depth-path self-test failed" );
	}
}

static void R_RendererGBufferSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererGBuffer_RunSelfTest() ) {
		common->Warning( "Renderer modern G-buffer self-test failed" );
	}
}

static void R_RendererPBRVisibleSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererPBRVisible_RunSelfTest() ) {
		common->Warning( "Renderer PBR visible-path self-test failed" );
	}
}

static void R_RendererClusterGridSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererClusterGrid_RunSelfTest() ) {
		common->Warning( "Renderer clustered light-grid self-test failed" );
	}
}

static void R_RendererLightImageAtlasSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererLightImageAtlas_RunSelfTest() ) {
		common->Warning( "Renderer light image atlas self-test failed" );
	}
}

static void R_RendererShadowPlannerSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererShadowPlanner_RunSelfTest() ) {
		common->Warning( "Renderer shadow-planner self-test failed" );
	}
}

static void R_RendererShadowProjectedDiagnosticSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererShadowProjectedDiagnostic_RunSelfTest() ) {
		common->Warning( "Renderer projected shadow diagnostic self-test failed" );
	}
}

static void R_RendererDeferredResolveSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererDeferredResolve_RunSelfTest() ) {
		common->Warning( "Renderer deferred light resolve self-test failed" );
	}
}

static void R_RendererForwardPlusSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererForwardPlus_RunSelfTest() ) {
		common->Warning( "Renderer clustered forward+ self-test failed" );
	}
}

static void R_RendererModernVisibleSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernVisible_RunSelfTest() ) {
		common->Warning( "Renderer modern visible-frame self-test failed" );
	}
}

static void R_RendererModernCompatibilitySelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernCompatibility_RunSelfTest() ) {
		common->Warning( "Renderer modern compatibility self-test failed" );
	}
}

static void R_RendererPassOwnershipSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererPassOwnership_RunSelfTest() ) {
		common->Warning( "Renderer pass ownership self-test failed" );
	}
}

static void R_RendererModernVisibilitySelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernVisibility_RunSelfTest() ) {
		common->Warning( "Renderer modern visibility self-test failed" );
	}
}

static void R_RendererLowOverheadSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererLowOverhead_RunSelfTest() ) {
		common->Warning( "Renderer GL45 low-overhead self-test failed" );
	}
}

static void R_RendererModernGLShaderLibrarySelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernGLShaderLibrary_RunSelfTest() ) {
		common->Warning( "Renderer modern GL shader-library self-test failed" );
	}
}

static void R_RendererShaderLibraryReload_f( const idCmdArgs &args ) {
	(void)args;
	if ( !R_ModernGLShaderLibrary_Reload() ) {
		common->Warning( "Renderer shader-library reload did not complete" );
	}
	// plans cache program handles/uniform locations from the previous library
	// generation; drop them so the next frame rebuilds against live programs
	R_ModernGLExecutor_InvalidatePlans();
}

static void R_RendererModernGLDrawPlanSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernGLDrawPlan_RunSelfTest() ) {
		common->Warning( "Renderer modern GL draw-plan self-test failed" );
	}
}

static void R_RendererModernGLSubmitPlanSelfTest_f( const idCmdArgs &args ) {
	(void)args;
	if ( !RendererModernGLSubmitPlan_RunSelfTest() ) {
		common->Warning( "Renderer modern GL submit-plan self-test failed" );
	}
}

/*
==================
R_PublishCompressionCapsToImageTools

imagetools is a static library, so every binary that links it (the engine, and
each renderer module) owns a private copy of the capability block that gates
precompressed-DDS selection. Any backend that fills glConfig must therefore
publish through here, and the engine must republish into its own copy once the
renderer reports its configuration - otherwise the un-published copies stay
zero-initialized and silently reject every DDS replacement, BC7 included.
==================
*/
void R_PublishCompressionCapsToImageTools( void ) {
	imageToolsCompressionCaps_t compressionCaps;
	compressionCaps.textureCompressionAvailable = glConfig.textureCompressionAvailable;
	compressionCaps.bptcTextureCompressionAvailable = glConfig.bptcTextureCompressionAvailable;
	compressionCaps.etc2TextureCompressionAvailable = glConfig.etc2TextureCompressionAvailable;
	ImageTools_SetCompressionCaps( compressionCaps );
}

/*
==================
R_CheckPortableExtensions

==================
*/
static bool R_InitOpenGLExtensionLoader( char *error, int errorSize ) {
	if ( !GLimp_EnsureActiveContext( "GLEW initialization" ) ) {
		return R_RendererRestartError( error, errorSize, "Unable to make OpenGL context current for GLEW initialization" );
	}
	common->Printf("Init Glew...\n");

	glewExperimental = GL_TRUE;
	const GLenum glewResult = glewInit();
	if ( glewResult != GLEW_OK ) {
		const GLubyte *glewError = glewGetErrorString( glewResult );
		return R_RendererRestartError( error, errorSize, va( "Failed to init GLEW: %s", glewError != NULL ? reinterpret_cast<const char *>( glewError ) : "unknown error" ) );
	}
	while ( glGetError() != GL_NO_ERROR ) {
	}
	return true;
}

static bool R_CheckPortableExtensions( bool legacyPolicy, char *error, int errorSize ) {
	R_RecordRendererStartupPhase( RENDERER_STARTUP_PHASE_R_CHECK_PORTABLE_EXTENSIONS );
	glConfig.glVersion = atof( glConfig.version_string );
	R_ClearMissingRequiredOpenGLFeatures();
	if ( !R_InitOpenGLExtensionLoader( error, errorSize ) ) return false;

	GLCapabilityProbe_Build( glConfig.backendCaps, glConfig.version_string, glConfig.extensions_string );
	glConfig.extensions_string = GLCapabilityProbe_ExtensionString();

	// The atof() above cannot read an "OpenGL ES <n>.<n> ..." version string
	// and leaves 0.0 behind. The probe parses both spellings, so adopt its
	// result now that it has run.
	glConfig.glVersion = glConfig.backendCaps.glVersion;

	// A profile with no fixed-function stage: desktop core, or OpenGL ES at any
	// version. Several checks below are written against compatibility-only
	// extension strings and enums, which such a profile cannot answer.
	const bool programmableOnlyProfile =
		glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES
		|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE;

	// GL_ARB_multitexture
	glConfig.multitextureAvailable = R_CheckRequiredExtension( "GL_ARB_multitexture" );
	if ( glConfig.multitextureAvailable && !R_HasARBMultitextureEntryPoints() ) {
		common->Printf( "X..GL_ARB_multitexture entry points incomplete\n" );
		R_RecordMissingRequiredOpenGLFeature( "GL_ARB_multitexture entry points" );
		glConfig.multitextureAvailable = false;
	}
	if ( glConfig.multitextureAvailable ) {
		//glGetIntegerv( GL_MAX_TEXTURE_UNITS_ARB, (GLint *)&glConfig.maxTextureUnits );
		//if ( glConfig.maxTextureUnits > MAX_MULTITEXTURE_UNITS ) {
		//	glConfig.maxTextureUnits = MAX_MULTITEXTURE_UNITS;
		//}
		glConfig.maxTextureUnits = 16; // jmarshall: OpenGL LIES
		if ( glConfig.maxTextureUnits < 2 ) {
			glConfig.multitextureAvailable = false;	// shouldn't ever happen
		}
		glGetIntegerv(GL_MAX_TEXTURE_COORDS_ARB, (GLint*)&glConfig.maxTextureCoords);
		glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS_ARB, (GLint*)&glConfig.maxTextureImageUnits);
	} else if ( programmableOnlyProfile ) {
		// GL_ARB_multitexture is compatibility-only, so the block above never
		// runs here and every limit would stay 0 -- which makes GL_SelectTexture
		// and idImage::Bind reject every unit and the frame comes out black.
		// GL_MAX_TEXTURE_IMAGE_UNITS is the core query and is what actually
		// bounds a fragment shader's samplers. GL_MAX_TEXTURE_UNITS and
		// GL_MAX_TEXTURE_COORDS describe fixed-function stages that do not
		// exist, so mirror the image-unit count rather than querying them.
		glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, (GLint *)&glConfig.maxTextureImageUnits );
		if ( glConfig.maxTextureImageUnits <= 0 ) {
			glConfig.maxTextureImageUnits = 16;		// the ES 3.0 / GL 3.3 floor
		}
		if ( glConfig.maxTextureImageUnits > MAX_MULTITEXTURE_UNITS ) {
			glConfig.maxTextureImageUnits = MAX_MULTITEXTURE_UNITS;
		}
		glConfig.maxTextureUnits = glConfig.maxTextureImageUnits;
		glConfig.maxTextureCoords = glConfig.maxTextureImageUnits;
		glConfig.multitextureAvailable = true;
	}

	glConfig.maxDrawBuffers = 1;
	glConfig.maxColorAttachments = 1;
	if ( GLEW_ARB_draw_buffers || glConfig.glVersion >= 2.0f ) {
		glGetIntegerv( GL_MAX_DRAW_BUFFERS_ARB, (GLint *)&glConfig.maxDrawBuffers );
	}
	if ( GLEW_EXT_framebuffer_object || GLEW_ARB_framebuffer_object || glConfig.glVersion >= 3.0f ) {
		glGetIntegerv( GL_MAX_COLOR_ATTACHMENTS_EXT, (GLint *)&glConfig.maxColorAttachments );
	}
	glConfig.textureSRGBAvailable =
		( GLEW_EXT_texture_sRGB || glConfig.glVersion >= 2.1f );
	glConfig.framebufferSRGBAvailable =
		( GLEW_EXT_framebuffer_sRGB || GLEW_ARB_framebuffer_sRGB || glConfig.glVersion >= 3.0f );

	// GL_ARB_texture_env_combine
	glConfig.textureEnvCombineAvailable = R_CheckRequiredExtension( "GL_ARB_texture_env_combine" );

	// GL_ARB_texture_cube_map (core in OpenGL 1.3+, Core profile, and OpenGL ES 2.0+)
	glConfig.cubeMapAvailable = programmableOnlyProfile || glConfig.glVersion >= 1.3f || R_CheckRequiredExtension( "GL_ARB_texture_cube_map" );
	if ( glConfig.cubeMapAvailable && glConfig.backendCaps.profile != RENDERER_CONTEXT_PROFILE_ES &&
			( GLEW_ARB_seamless_cube_map || glConfig.glVersion >= 3.2f ) ) {
		glEnable( GL_TEXTURE_CUBE_MAP_SEAMLESS );
		common->Printf( "...enabled GL_TEXTURE_CUBE_MAP_SEAMLESS\n" );
	}

	// GL_ARB_texture_env_dot3
	glConfig.envDot3Available = R_CheckRequiredExtension( "GL_ARB_texture_env_dot3" );

	// GL_ARB_texture_env_add
	glConfig.textureEnvAddAvailable = R_CheckExtension( "GL_ARB_texture_env_add" );

	// GL_ARB_texture_non_power_of_two (core in OpenGL 2.0+, Core profile, and OpenGL ES 2.0+)
	glConfig.textureNonPowerOfTwoAvailable = programmableOnlyProfile || glConfig.glVersion >= 2.0f || R_CheckExtension( "GL_ARB_texture_non_power_of_two" );

	// GL 1.3/GL_ARB_texture_compression + GL_S3_s3tc
	// DRI drivers may have GL_ARB_texture_compression but no GL_EXT_texture_compression_s3tc
	const bool textureCompressionAdvertised = glConfig.glVersion >= 1.3f || R_CheckExtension( "GL_ARB_texture_compression" );
	const bool textureCompressionEntryPointsAvailable = glCompressedTexImage2DARB != NULL && glCompressedTexSubImage2DARB != NULL;
	if ( textureCompressionAdvertised && !textureCompressionEntryPointsAvailable ) {
		common->Printf( "X..texture compression entry points incomplete\n" );
	}
	const bool textureCompressionAvailable = textureCompressionAdvertised && textureCompressionEntryPointsAvailable;
	// OpenGL ES never advertises GL_EXT_texture_compression_s3tc. ANGLE splits the
	// same formats across GL_EXT_texture_compression_dxt1 (which defines both the
	// RGB and RGBA DXT1 tokens) and GL_ANGLE_texture_compression_dxt5, and only
	// offers the sRGB variant under the s3tc name. The engine uploads exactly
	// GL_COMPRESSED_RGBA_S3TC_DXT1_EXT and GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, so
	// those two extensions cover everything FMT_DXT1/FMT_DXT5 need.
	//
	// Getting this wrong is not a quiet quality downgrade: a rejected DXT header
	// makes R_BinaryImageHeaderSupportedByRenderer fail, so every precompressed
	// image is regenerated from source art as FMT_RGB565 -- slowly, and lazily
	// enough that placeholders are visible until a level load completes.
	const bool s3tcSpelled = R_CheckExtension( "GL_EXT_texture_compression_s3tc" );
	const bool dxtSpelledSeparately =
		R_CheckExtension( "GL_EXT_texture_compression_dxt1" ) &&
		R_CheckExtension( "GL_ANGLE_texture_compression_dxt5" );
	if ( textureCompressionAvailable && ( s3tcSpelled || dxtSpelledSeparately ) ) {
		glConfig.textureCompressionAvailable = true;
	} else {
		glConfig.textureCompressionAvailable = false;
	}
	const bool bptcTextureCompressionAdvertised =
		glConfig.glVersion >= 4.2f || R_CheckExtension( "GL_ARB_texture_compression_bptc" ) || R_CheckExtension( "GL_EXT_texture_compression_bptc" );
	glConfig.bptcTextureCompressionAvailable =
		textureCompressionAvailable &&
		bptcTextureCompressionAdvertised &&
		r_useBPTC.GetBool();

	// ETC2 and EAC are core in OpenGL ES 3.0 -- no extension string to check,
	// and every device that can run this renderer has them. That is the whole
	// point: on the Adreno 650 class, which advertises no S3TC at all, this is
	// the only compressed format the driver will take, and without it every
	// texture lands at FMT_RGBA8.
	//
	// Deliberately NOT enabled for desktop GL. Core since 4.3 there too, but
	// desktop drivers commonly satisfy that by decompressing to RGBA in the
	// driver, which is slower than uncompressed and no smaller. Desktop has
	// S3TC and does not need this path.
	glConfig.etc2TextureCompressionAvailable =
		( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES ) &&
		glConfig.glVersion >= 3.0f &&
		textureCompressionEntryPointsAvailable;
	if ( glConfig.etc2TextureCompressionAvailable ) {
		common->Printf( "...using ETC2/EAC texture compression (core in ES 3.0)\n" );
	} else {
		common->Printf( "X..ETC2/EAC texture compression not used on this context\n" );
	}

	// push the compression capabilities into the shared imagetools library,
	// which gates precompressed-DDS selection without reading renderer globals
	R_PublishCompressionCapsToImageTools();

	// GL_EXT_texture_filter_anisotropic
	glConfig.anisotropicAvailable = R_CheckExtension( "GL_EXT_texture_filter_anisotropic" );
	if ( glConfig.anisotropicAvailable ) {
		glGetFloatv( GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &glConfig.maxTextureAnisotropy );
		common->Printf( "   maxTextureAnisotropy: %f\n", glConfig.maxTextureAnisotropy );
	} else {
		glConfig.maxTextureAnisotropy = 1;
	}

	// GL_EXT_texture_lod_bias
	// The actual extension is broken as specificed, storing the state in the texture unit instead
	// of the texture object.  The behavior in GL 1.4 is the behavior we use.
	if ( glConfig.glVersion >= 1.4 || R_CheckExtension( "GL_EXT_texture_lod" ) ) {
		common->Printf( "...using %s\n", "GL_1.4_texture_lod_bias" );
		glConfig.textureLODBiasAvailable = true;
	} else {
		common->Printf( "X..%s not found\n", "GL_1.4_texture_lod_bias" );
		glConfig.textureLODBiasAvailable = false;
	}

	// GL_EXT_shared_texture_palette
	glConfig.sharedTexturePaletteAvailable = R_CheckExtension( "GL_EXT_shared_texture_palette" );
	if ( glConfig.sharedTexturePaletteAvailable ) {
	//	glColorTableEXT = ( void ( APIENTRY * ) ( int, int, int, int, int, const void * ) ) GLimp_ExtensionPointer( "glColorTableEXT" );
	}

	// GL_EXT_texture3D (core in OpenGL 1.2+, Core profile, and OpenGL ES 3.0+)
	glConfig.texture3DAvailable =
		( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES && glConfig.glVersion >= 3.0f ) ||
		glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE ||
		glConfig.glVersion >= 1.2f ||
		R_CheckExtension( "GL_EXT_texture3D" );
	if ( glConfig.texture3DAvailable ) {
	//	glTexImage3D = 
	//		(void (APIENTRY *)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const GLvoid *) )
	//		GLimp_ExtensionPointer( "glTexImage3D" );
	}

	// EXT_stencil_wrap
	// This isn't very important, but some pathological case might cause a clamp error and give a shadow bug.
	// Nvidia also believes that future hardware may be able to run faster with this enabled to avoid the
	// serialization of clamping.
	// Promoted to core in OpenGL 2.0 and in OpenGL ES 2.0, so neither a core
	// nor an ES context advertises the extension string -- probing for it
	// there silently selects the saturating GL_INCR/GL_DECR, which clamps
	// nested shadow volumes and breaks the order-equivalence the two-sided
	// single-pass stencil path depends on.
	const bool stencilWrapIsCore =
		glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES
		|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE;
	if ( stencilWrapIsCore || R_CheckExtension( "GL_EXT_stencil_wrap" ) ) {
		tr.stencilIncr = GL_INCR_WRAP_EXT;
		tr.stencilDecr = GL_DECR_WRAP_EXT;
	} else {
		tr.stencilIncr = GL_INCR;
		tr.stencilDecr = GL_DECR;
	}

	// GL_NV_register_combiners
	glConfig.registerCombinersAvailable = R_CheckExtension( "GL_NV_register_combiners" );
	

	// GL_EXT_stencil_two_side
	glConfig.twoSidedStencilAvailable = R_CheckExtension( "GL_EXT_stencil_two_side" );
	if ( glConfig.twoSidedStencilAvailable ) {
		//glActiveStencilFaceEXT = (PFNGLACTIVESTENCILFACEEXTPROC)GLimp_ExtensionPointer( "glActiveStencilFaceEXT" );
	} else {
		glConfig.atiTwoSidedStencilAvailable = R_CheckExtension( "GL_ATI_separate_stencil" );
		//if ( glConfig.atiTwoSidedStencilAvailable ) {
		//	glStencilFuncSeparateATI  = (PFNGLSTENCILFUNCSEPARATEATIPROC)GLimp_ExtensionPointer( "glStencilFuncSeparateATI" );
		//	glStencilOpSeparateATI = (PFNGLSTENCILOPSEPARATEATIPROC)GLimp_ExtensionPointer( "glStencilOpSeparateATI" );
		//}
	}

	// GL_ATI_fragment_shader
	glConfig.atiFragmentShaderAvailable = R_CheckExtension( "GL_ATI_fragment_shader" );
	if (! glConfig.atiFragmentShaderAvailable ) {
		// only on OSX: ATI_fragment_shader is faked through ATI_text_fragment_shader (macos_glimp.cpp)
		glConfig.atiFragmentShaderAvailable = R_CheckExtension( "GL_ATI_text_fragment_shader" );
	}
	if ( glConfig.atiFragmentShaderAvailable ) {
		//glGenFragmentShadersATI = (PFNGLGENFRAGMENTSHADERSATIPROC)GLimp_ExtensionPointer( "glGenFragmentShadersATI" );
		//glBindFragmentShaderATI = (PFNGLBINDFRAGMENTSHADERATIPROC)GLimp_ExtensionPointer( "glBindFragmentShaderATI" );
		//glDeleteFragmentShaderATI = (PFNGLDELETEFRAGMENTSHADERATIPROC)GLimp_ExtensionPointer( "glDeleteFragmentShaderATI" );
		//glBeginFragmentShaderATI = (PFNGLBEGINFRAGMENTSHADERATIPROC)GLimp_ExtensionPointer( "glBeginFragmentShaderATI" );
		//glEndFragmentShaderATI = (PFNGLENDFRAGMENTSHADERATIPROC)GLimp_ExtensionPointer( "glEndFragmentShaderATI" );
		//glPassTexCoordATI = (PFNGLPASSTEXCOORDATIPROC)GLimp_ExtensionPointer( "glPassTexCoordATI" );
		//glSampleMapATI = (PFNGLSAMPLEMAPATIPROC)GLimp_ExtensionPointer( "glSampleMapATI" );
		//glColorFragmentOp1ATI = (PFNGLCOLORFRAGMENTOP1ATIPROC)GLimp_ExtensionPointer( "glColorFragmentOp1ATI" );
		//glColorFragmentOp2ATI = (PFNGLCOLORFRAGMENTOP2ATIPROC)GLimp_ExtensionPointer( "glColorFragmentOp2ATI" );
		//glColorFragmentOp3ATI = (PFNGLCOLORFRAGMENTOP3ATIPROC)GLimp_ExtensionPointer( "glColorFragmentOp3ATI" );
		//glAlphaFragmentOp1ATI = (PFNGLALPHAFRAGMENTOP1ATIPROC)GLimp_ExtensionPointer( "glAlphaFragmentOp1ATI" );
		//glAlphaFragmentOp2ATI = (PFNGLALPHAFRAGMENTOP2ATIPROC)GLimp_ExtensionPointer( "glAlphaFragmentOp2ATI" );
		//glAlphaFragmentOp3ATI = (PFNGLALPHAFRAGMENTOP3ATIPROC)GLimp_ExtensionPointer( "glAlphaFragmentOp3ATI" );
		//glSetFragmentShaderConstantATI = (PFNGLSETFRAGMENTSHADERCONSTANTATIPROC)GLimp_ExtensionPointer( "glSetFragmentShaderConstantATI" );
	}

	// ARB_vertex_buffer_object
	glConfig.ARBVertexBufferObjectAvailable = R_CheckExtension( "GL_ARB_vertex_buffer_object" );
	if ( !glConfig.ARBVertexBufferObjectAvailable && programmableOnlyProfile ) {
		// Buffer objects are core since GL 1.5 and ES 2.0, so the extension
		// string is absent on these profiles and the probe above finds nothing.
		// Believing it drops the engine onto the virtual-memory vertex cache
		// ("Vertex cache is SLOW"), which leaves every ambientCache->vbo at 0.
		// Every scene surface then fails the modern geometry path with
		// MISSING_VERTEX_BUFFER: measured on game/mcc_1, 654 of ~662 draws.
		glConfig.ARBVertexBufferObjectAvailable = true;
	}
	if ( glConfig.ARBVertexBufferObjectAvailable && !R_HasARBVertexBufferObjectEntryPoints() ) {
		common->Printf( "X..GL_ARB_vertex_buffer_object entry points incomplete; using virtual-memory vertex cache\n" );
		glConfig.ARBVertexBufferObjectAvailable = false;
	}
	const bool pixelBufferObjectAdvertised = ( GLEW_ARB_pixel_buffer_object || GLEW_EXT_pixel_buffer_object || GLEW_VERSION_2_1 ) != 0;
	glConfig.pixelBufferObjectAvailable = pixelBufferObjectAdvertised && R_HasARBPixelBufferObjectEntryPoints();
	if ( pixelBufferObjectAdvertised && !glConfig.pixelBufferObjectAvailable ) {
		common->Printf( "X..pixel buffer object entry points incomplete; async readbacks disabled\n" );
	}

	// ARB_vertex_program
	glConfig.ARBVertexProgramAvailable = R_CheckRequiredExtension( "GL_ARB_vertex_program" );
	if ( glConfig.ARBVertexProgramAvailable && !R_HasARBProgramEntryPoints() ) {
		common->Printf( "X..GL_ARB_vertex_program entry points incomplete\n" );
		R_RecordMissingRequiredOpenGLFeature( "GL_ARB_vertex_program entry points" );
		glConfig.ARBVertexProgramAvailable = false;
	}

	// ARB_fragment_program
	if ( r_inhibitFragmentProgram.GetBool() ) {
		glConfig.ARBFragmentProgramAvailable = false;
	} else {
		glConfig.ARBFragmentProgramAvailable = R_CheckRequiredExtension( "GL_ARB_fragment_program" );
		if ( glConfig.ARBFragmentProgramAvailable && !R_HasARBProgramEntryPoints() ) {
			common->Printf( "X..GL_ARB_fragment_program entry points incomplete\n" );
			R_RecordMissingRequiredOpenGLFeature( "GL_ARB_fragment_program entry points" );
			glConfig.ARBFragmentProgramAvailable = false;
		}
	}

	// GL_ARB shader objects / GLSL
	glConfig.GLSLProgramAvailable = R_CanUseGLSLPrograms();
	glConfig.GLSL130Available = false;
	if ( glConfig.GLSLProgramAvailable ) {
		// Apple GL 2.1 compatibility contexts stop at GLSL 1.20, which cannot
		// compile the #version 130 post shaders (SMAA); record the ceiling so
		// those paths can gate and report instead of failing at compile time.
		const char *glslVersionString = (const char *)glGetString( GL_SHADING_LANGUAGE_VERSION );
		const bool glslES = glslVersionString != NULL && idStr::Icmpn( glslVersionString, "OpenGL ES GLSL ES ", 18 ) == 0;
		const char *numericVersion = glslES ? glslVersionString + 18 : glslVersionString;
		int glslMajor = 0;
		int glslMinor = 0;
		if ( numericVersion != NULL && sscanf( numericVersion, "%d.%d", &glslMajor, &glslMinor ) == 2 ) {
			// GLES 3.x runs the translated post shaders; ES 1.00 cannot. Its
			// standard text prefix must not make a modern mobile GPU look legacy.
			glConfig.GLSL130Available = glslES ? glslMajor >= 3 : ( glslMajor > 1 ) || ( glslMajor == 1 && glslMinor >= 30 );
		}
		common->Printf( "...using GL_ARB shader objects + GLSL (version %s)\n", glslVersionString != NULL ? glslVersionString : "unknown" );
	} else if ( r_inhibitFragmentProgram.GetBool() ) {
		common->Printf( "X..GLSL shader objects disabled by r_inhibitFragmentProgram\n" );
	} else if ( cvarSystem->GetCVarInteger( "net_serverDedicated" ) != 0 ) {
		common->Printf( "X..GLSL shader objects disabled on dedicated server\n" );
	} else {
		common->Printf( "X..GLSL shader objects not found\n" );
	}

	// check for minimum set
	//
	// This minimum is the legacy ARB2 path's, expressed as compatibility-only
	// extension strings. A profile without fixed-function cannot report them,
	// so the check is meaningless there and would fail a context the modern
	// path is perfectly able to drive -- see R_CheckRequiredExtension.
	if ( !programmableOnlyProfile
		&& ( !glConfig.multitextureAvailable || !glConfig.textureEnvCombineAvailable || !glConfig.cubeMapAvailable
		|| !glConfig.envDot3Available ) ) {
			if ( legacyPolicy ) R_ErrorForMissingRequiredOpenGLFeatures();
			return R_RendererRestartError( error, errorSize, "Required OpenGL compatibility features are unavailable" );
	}

 	// GL_EXT_depth_bounds_test
 	glConfig.depthBoundsTestAvailable = R_CheckExtension( "EXT_depth_bounds_test" );

	glConfig.backendCaps.maxTextureSize = glConfig.maxTextureSize;
	glConfig.backendCaps.maxTextureUnits = glConfig.maxTextureUnits;
	glConfig.backendCaps.maxTextureCoords = glConfig.maxTextureCoords;
	glConfig.backendCaps.maxTextureImageUnits = glConfig.maxTextureImageUnits;
	glConfig.backendCaps.maxDrawBuffers = glConfig.maxDrawBuffers;
	glConfig.backendCaps.maxColorAttachments = glConfig.maxColorAttachments;
	glConfig.backendCaps.hasARBVertexProgram = glConfig.ARBVertexProgramAvailable;
	glConfig.backendCaps.hasARBFragmentProgram = glConfig.ARBFragmentProgramAvailable;
	if ( !programmableOnlyProfile ) {
		// These mirror the compatibility-only extension strings back into the
		// caps. On a core or ES profile those strings are absent for features
		// that are core, so copying them here would undo what the capability
		// probe already worked out from the version -- and a 4.1 core context
		// would report VBO:0 GLSL:0 and drop to NullRenderer.
		glConfig.backendCaps.hasVBO = glConfig.ARBVertexBufferObjectAvailable;
		glConfig.backendCaps.hasPBO = glConfig.pixelBufferObjectAvailable;
		glConfig.backendCaps.hasGLSL = glConfig.GLSLProgramAvailable;
	}
	glConfig.backendCaps.hasSRGBTextures = glConfig.textureSRGBAvailable;
	glConfig.backendCaps.hasFramebufferSRGB = glConfig.framebufferSRGBAvailable;
	glConfig.backendCaps.hasMRT = glConfig.maxDrawBuffers >= 4 && glConfig.maxColorAttachments >= 4;

	const rendererDriverInfo_t driverInfo = {
		glConfig.vendor_string,
		glConfig.renderer_string,
		glConfig.version_string,
		glConfig.backendCaps.glMajor,
		glConfig.backendCaps.glMinor,
		glConfig.backendCaps.profile,
		glConfig.backendCaps.hasFixedFunctionCompatibility
	};
	RendererDriverQuirks_Apply( glConfig.backendCaps, driverInfo );
	if ( glConfig.ARBVertexBufferObjectAvailable && !glConfig.backendCaps.hasVBO ) {
		common->Printf( "X..GL_ARB_vertex_buffer_object disabled by renderer driver quirk; using virtual-memory vertex cache\n" );
		glConfig.ARBVertexBufferObjectAvailable = false;
	}
	RendererBootstrap_BeginOpenGL( glConfig.backendCaps, r_glTier.GetString() );
	glConfig.rendererTier = RendererBootstrap_GetState().selectedTier;
	glConfig.renderFeatures = RendererBootstrap_GetState().features;

	const rendererTierPreference_t requestedTier = RendererTierPreference_FromString( r_glTier.GetString() );
	const rendererTier_t forcedTier = RendererTierPreference_ToForcedTier( requestedTier );
	if ( forcedTier != RENDERER_TIER_NULL && forcedTier != glConfig.rendererTier ) {
		common->Warning(
			"r_glTier \"%s\" is not fully supported by this context; selected %s instead",
			r_glTier.GetString(),
			RendererTier_Name( glConfig.rendererTier ) );
	}

	return true;
}


/*
====================
R_GetModeInfo

r_mode is normally a small non-negative integer that
looks resolutions up in a table. If it is set to -2,
the native desktop resolution is used. If it is set to -1,
the values from r_customWidth, and r_customHeight
will be used instead.
====================
*/
typedef struct vidmode_s {
	int         mode;
	int         width, height;
} vidmode_t;

// Keep this list in the same resolution order as mainMenuVidModes in
// Session_menu.cpp. Mode IDs 0..10 preserve the previously shipped openQ4
// meanings; newer presets are appended by ID while the table stays ordered for
// readable diagnostics.
vidmode_t r_vidModes[] = {
	{ 11, 640, 480 },
	{ 12, 720, 480 },
	{ 13, 720, 576 },
	{ 14, 800, 480 },
	{ 15, 800, 600 },
	{ 16, 854, 480 },
	{ 17, 960, 540 },
	{ 18, 960, 600 },
	{ 19, 1024, 576 },
	{ 20, 1024, 600 },
	{ 21, 1024, 768 },
	{ 22, 1152, 648 },
	{ 23, 1152, 720 },
	{ 24, 1152, 768 },
	{ 25, 1152, 864 },
	{ 0, 1280, 720 },
	{ 26, 1280, 768 },
	{ 27, 1280, 800 },
	{ 28, 1280, 854 },
	{ 29, 1280, 960 },
	{ 30, 1280, 1024 },
	{ 31, 1360, 768 },
	{ 1, 1366, 768 },
	{ 32, 1400, 900 },
	{ 33, 1400, 1050 },
	{ 34, 1440, 900 },
	{ 35, 1440, 960 },
	{ 36, 1536, 864 },
	{ 2, 1600, 900 },
	{ 37, 1600, 1200 },
	{ 38, 1680, 1050 },
	{ 3, 1920, 1080 },
	{ 4, 1920, 1200 },
	{ 39, 1920, 1280 },
	{ 40, 2048, 1080 },
	{ 41, 2048, 1152 },
	{ 42, 2048, 1536 },
	{ 43, 2160, 1440 },
	{ 44, 2240, 1260 },
	{ 45, 2240, 1400 },
	{ 46, 2256, 1504 },
	{ 47, 2304, 1440 },
	{ 48, 2400, 1350 },
	{ 49, 2400, 1600 },
	{ 50, 2520, 1680 },
	{ 5, 2560, 1080 },
	{ 6, 2560, 1440 },
	{ 51, 2560, 1600 },
	{ 52, 2560, 1664 },
	{ 53, 2736, 1824 },
	{ 54, 2880, 1620 },
	{ 55, 2880, 1800 },
	{ 56, 2880, 1864 },
	{ 57, 2880, 1920 },
	{ 58, 3000, 2000 },
	{ 59, 3024, 1964 },
	{ 60, 3200, 1800 },
	{ 61, 3200, 2000 },
	{ 62, 3240, 2160 },
	{ 7, 3440, 1440 },
	{ 63, 3456, 2160 },
	{ 64, 3456, 2234 },
	{ 65, 3840, 1080 },
	{ 66, 3840, 1200 },
	{ 67, 3840, 1600 },
	{ 8, 3840, 2160 },
	{ 68, 3840, 2400 },
	{ 69, 3840, 2560 },
	{ 70, 4096, 2160 },
	{ 9, 5120, 1440 },
	{ 71, 5120, 2160 },
	{ 10, 5120, 2880 },
	{ 72, 6016, 3384 },
	{ 73, 7680, 2160 },
	{ 74, 7680, 4320 }
};
static int	s_numVidModes = ( sizeof( r_vidModes ) / sizeof( r_vidModes[0] ) );

static const vidmode_t *R_FindVidModeByMode( int mode ) {
	for ( int i = 0; i < s_numVidModes; ++i ) {
		if ( r_vidModes[i].mode == mode ) {
			return &r_vidModes[i];
		}
	}
	return NULL;
}

static const vidmode_t *R_DefaultVidMode( void ) {
	const vidmode_t *mode = R_FindVidModeByMode( 0 );
	return mode != NULL ? mode : &r_vidModes[0];
}

static int R_ModeGreatestCommonDivisor( int a, int b ) {
	a = idMath::Abs( a );
	b = idMath::Abs( b );
	while ( b != 0 ) {
		const int remainder = a % b;
		a = b;
		b = remainder;
	}
	return a > 0 ? a : 1;
}

static idStr R_ModeAspectRatioLabel( int width, int height ) {
	if ( width <= 0 || height <= 0 ) {
		return "";
	}

	typedef struct commonAspectRatio_s {
		int width;
		int height;
	} commonAspectRatio_t;
	static const commonAspectRatio_t commonAspectRatios[] = {
		{ 5, 4 },
		{ 4, 3 },
		{ 3, 2 },
		{ 5, 3 },
		{ 16, 10 },
		{ 16, 9 },
		{ 21, 9 },
		{ 32, 10 },
		{ 32, 9 }
	};

	const float displayAspect = static_cast<float>( width ) / static_cast<float>( height );
	int bestIndex = -1;
	float bestDelta = idMath::INFINITY;
	for ( int i = 0; i < static_cast<int>( sizeof( commonAspectRatios ) / sizeof( commonAspectRatios[0] ) ); ++i ) {
		const float targetAspect = static_cast<float>( commonAspectRatios[i].width ) / static_cast<float>( commonAspectRatios[i].height );
		const float delta = idMath::Fabs( displayAspect - targetAspect );
		if ( delta < bestDelta ) {
			bestDelta = delta;
			bestIndex = i;
		}
	}

	if ( bestIndex >= 0 ) {
		const float targetAspect = static_cast<float>( commonAspectRatios[bestIndex].width ) / static_cast<float>( commonAspectRatios[bestIndex].height );
		if ( bestDelta <= targetAspect * 0.04f ) {
			return va( "%d:%d", commonAspectRatios[bestIndex].width, commonAspectRatios[bestIndex].height );
		}
	}

	const int gcd = R_ModeGreatestCommonDivisor( width, height );
	const int reducedWidth = width / gcd;
	const int reducedHeight = height / gcd;
	if ( reducedWidth <= 64 && reducedHeight <= 64 ) {
		return va( "%d:%d", reducedWidth, reducedHeight );
	}

	return "";
}

#if defined( MACOS_X )
bool R_GetModeInfo( int *width, int *height, int mode ) {
#else
static bool R_GetModeInfo( int *width, int *height, int mode ) {
#endif
	const vidmode_t	*vm;
	const int originalMode = mode;

	if ( mode < -2 ) {
		common->Printf( "^3R_GetModeInfo: r_mode %d is invalid, using custom mode (-1)\n", mode );
		mode = -1;
	}
	if ( mode >= 0 && R_FindVidModeByMode( mode ) == NULL ) {
		const vidmode_t *defaultMode = R_DefaultVidMode();
		common->Printf( "^3R_GetModeInfo: r_mode %d out of range, using mode 0 (%dx%d)\n",
			mode, defaultMode->width, defaultMode->height );
		mode = 0;
	}

	if ( mode != originalMode && r_mode.GetInteger() == originalMode ) {
		r_mode.SetInteger( mode );
		r_mode.ClearModified();
	}

	if ( mode == -2 ) {
		int desktopWidth = 0;
		int desktopHeight = 0;

		if ( !Sys_GetDesktopResolution( &desktopWidth, &desktopHeight ) ) {
			desktopWidth = idMath::ClampInt( 320, 16384, r_customWidth.GetInteger() );
			desktopHeight = idMath::ClampInt( 240, 16384, r_customHeight.GetInteger() );
			common->Printf( "^3R_GetModeInfo: unable to query desktop resolution, using %dx%d\n", desktopWidth, desktopHeight );
		}

		if ( width ) {
			*width = desktopWidth;
		}
		if ( height ) {
			*height = desktopHeight;
		}
		return true;
	}

	if ( mode == -1 ) {
		const int clampedWidth = idMath::ClampInt( 320, 16384, r_customWidth.GetInteger() );
		const int clampedHeight = idMath::ClampInt( 240, 16384, r_customHeight.GetInteger() );

		if ( r_customWidth.GetInteger() != clampedWidth ) {
			r_customWidth.SetInteger( clampedWidth );
			r_customWidth.ClearModified();
		}
		if ( r_customHeight.GetInteger() != clampedHeight ) {
			r_customHeight.SetInteger( clampedHeight );
			r_customHeight.ClearModified();
		}

		*width = clampedWidth;
		*height = clampedHeight;
		return true;
	}

	vm = R_FindVidModeByMode( mode );
	if ( vm == NULL ) {
		vm = R_DefaultVidMode();
	}

	if ( width ) {
		*width  = vm->width;
	}
	if ( height ) {
		*height = vm->height;
	}

    return true;
}

static void R_GetWindowedModeInfo( int *width, int *height ) {
	const int clampedWidth = idMath::ClampInt( 320, 16384, r_windowWidth.GetInteger() );
	const int clampedHeight = idMath::ClampInt( 240, 16384, r_windowHeight.GetInteger() );

	if ( r_windowWidth.GetInteger() != clampedWidth ) {
		r_windowWidth.SetInteger( clampedWidth );
		r_windowWidth.ClearModified();
	}
	if ( r_windowHeight.GetInteger() != clampedHeight ) {
		r_windowHeight.SetInteger( clampedHeight );
		r_windowHeight.ClearModified();
	}

	if ( width ) {
		*width = clampedWidth;
	}
	if ( height ) {
		*height = clampedHeight;
	}
}

/*
====================
R_GetInitialWindowSize

Non-static wrapper over the mode/windowed sizing statics so alternative
backends (the Vulkan module) derive the initial window size exactly like
the GL bring-up does.
====================
*/
bool R_GetInitialWindowSize( bool fullScreen, int *width, int *height ) {
	if ( R_IsRecoverableRendererRestart() ) {
		int requestedWidth = 0, requestedHeight = 0;
		if ( r_recoverableWindowRequest != NULL ) {
			requestedWidth = r_recoverableWindowRequest->parms.width; requestedHeight = r_recoverableWindowRequest->parms.height;
		} else if ( !fullScreen || R_ForceWindowForRendererRestart() || r_hiddenWindow.GetBool() ) {
			requestedWidth = r_windowWidth.GetInteger(); requestedHeight = r_windowHeight.GetInteger();
		} else if ( r_mode.GetInteger() == -2 ) {
			if ( !Sys_GetDesktopResolution( &requestedWidth, &requestedHeight ) ) return false;
		} else if ( r_mode.GetInteger() == -1 ) {
			requestedWidth = r_customWidth.GetInteger(); requestedHeight = r_customHeight.GetInteger();
		} else {
			const vidmode_t *mode = R_FindVidModeByMode( r_mode.GetInteger() );
			if ( mode == NULL ) return false;
			requestedWidth = mode->width; requestedHeight = mode->height;
		}
		if ( requestedWidth < 320 || requestedWidth > 16384 || requestedHeight < 240 || requestedHeight > 16384 ) return false;
		if ( width != NULL ) *width = requestedWidth;
		if ( height != NULL ) *height = requestedHeight;
		return true;
	}
	if ( fullScreen ) {
		return R_GetModeInfo( width, height, r_mode.GetInteger() );
	}
	R_GetWindowedModeInfo( width, height );
	return true;
}

static int R_NormalizeMultiSamplesValue( const int samples ) {
	if ( samples <= 1 ) {
		return 0;
	}
	if ( samples <= 2 ) {
		return 2;
	}
	if ( samples <= 4 ) {
		return 4;
	}
	if ( samples <= 8 ) {
		return 8;
	}
	return 16;
}

static void R_NormalizeDisplayCvars( void ) {
	const int originalMode = r_mode.GetInteger();
	int normalizedMode = originalMode;

	if ( normalizedMode < -2 ) {
		common->Printf( "^3R_GetModeInfo: r_mode %d is invalid, using custom mode (-1)\n", normalizedMode );
		normalizedMode = -1;
	} else if ( normalizedMode >= 0 && R_FindVidModeByMode( normalizedMode ) == NULL ) {
		const vidmode_t *defaultMode = R_DefaultVidMode();
		common->Printf( "^3R_GetModeInfo: r_mode %d out of range, using mode 0 (%dx%d)\n",
			normalizedMode, defaultMode->width, defaultMode->height );
		normalizedMode = 0;
	}

	if ( normalizedMode != originalMode ) {
		r_mode.SetInteger( normalizedMode );
		r_mode.ClearModified();
	}

	const int clampedWindowWidth = idMath::ClampInt( 320, 16384, r_windowWidth.GetInteger() );
	const int clampedWindowHeight = idMath::ClampInt( 240, 16384, r_windowHeight.GetInteger() );
	if ( r_windowWidth.GetInteger() != clampedWindowWidth ) {
		r_windowWidth.SetInteger( clampedWindowWidth );
		r_windowWidth.ClearModified();
	}
	if ( r_windowHeight.GetInteger() != clampedWindowHeight ) {
		r_windowHeight.SetInteger( clampedWindowHeight );
		r_windowHeight.ClearModified();
	}

	const int clampedCustomWidth = idMath::ClampInt( 320, 16384, r_customWidth.GetInteger() );
	const int clampedCustomHeight = idMath::ClampInt( 240, 16384, r_customHeight.GetInteger() );
	if ( r_customWidth.GetInteger() != clampedCustomWidth ) {
		r_customWidth.SetInteger( clampedCustomWidth );
		r_customWidth.ClearModified();
	}
	if ( r_customHeight.GetInteger() != clampedCustomHeight ) {
		r_customHeight.SetInteger( clampedCustomHeight );
		r_customHeight.ClearModified();
	}

	const int originalMultiSamples = r_multiSamples.GetInteger();
	const int normalizedMultiSamples = R_NormalizeMultiSamplesValue( originalMultiSamples );
	if ( originalMultiSamples != normalizedMultiSamples ) {
		common->Printf( "^3r_multiSamples %d is not a supported MSAA step; using %d^0\n", originalMultiSamples, normalizedMultiSamples );
		r_multiSamples.SetInteger( normalizedMultiSamples );
		r_multiSamples.ClearModified();
	}
}


/*
==================
R_InitOpenGL

This function is responsible for initializing a valid OpenGL subsystem
for rendering.  This is done by calling the system specific GLimp_Init,
which gives us a working OGL subsystem, then setting all necessary openGL
state, including images, vertex programs, and display lists.

Changes to the vertex cache size or smp state require a vid_restart.

If glConfig.isInitialized is false, no rendering can take place, but
all renderSystem functions will still operate properly, notably the material
and model information functions.
==================
*/
static bool R_CreateOpenGLContext( bool legacyPolicy, bool forceWindow, char *error, int errorSize ) {
	glimpParms_t	parms;
	int				i;

	common->Printf( "----- R_InitOpenGL -----\n" );
	R_RecordRendererStartupPhase( RENDERER_STARTUP_PHASE_R_INIT_OPENGL );
	RB_ResetARB2InteractionHandoffBreadcrumb();
	RB_ResetAppleGL21RouteCounters();

	if ( glConfig.isInitialized ) {
		return R_RendererRestartError( error, errorSize, "R_InitOpenGL called while active" );
	}

	// every context creation starts a new handle generation; GL object handles
	// stamped with an older generation belong to a destroyed context and must
	// not be deleted (the names may alias live objects in this context)
	tr.glContextGeneration++;

	// in case we had an error while doing a tiled rendering
	tr.viewportOffset[0] = 0;
	tr.viewportOffset[1] = 0;

	if ( legacyPolicy ) R_NormalizeDisplayCvars();

	// select the rendering API path (r_renderApi) before any window or
	// context work; a failed non-GL selection falls back closed onto GL here
	if ( legacyPolicy ) R_RendererModule_Boot();

	//
	// initialize OS specific portions of the renderSystem
	//
	for ( i = 0 ; i < ( legacyPolicy ? 2 : 1 ) ; i++ ) {
		// set the parameters we are trying
		parms.hiddenWindow = r_hiddenWindow.GetBool();
		parms.fullScreen = !forceWindow && !parms.hiddenWindow && r_fullscreen.GetBool();
		if ( !R_GetInitialWindowSize( parms.fullScreen, &parms.width, &parms.height ) )
			return R_RendererRestartError( error, errorSize, "Requested display dimensions are unavailable" );
		engineWindowState.vidWidth = parms.width;
		engineWindowState.vidHeight = parms.height;
		glConfig.vidWidth = parms.width;
		glConfig.vidHeight = parms.height;
		parms.borderless = !parms.hiddenWindow && !parms.fullScreen && r_borderless.GetBool();
		parms.displayHz = r_displayRefresh.GetInteger();
		parms.multiSamples = R_WindowMultiSamplesForNewDevice();
		parms.stereo = false;
		if ( !legacyPolicy && r_recoverableWindowRequest != NULL ) {
			const renderWindowParms_t &requested = r_recoverableWindowRequest->parms;
			parms.width = requested.width; parms.height = requested.height;
			parms.fullScreen = requested.fullScreen; parms.borderless = requested.borderless;
			parms.hiddenWindow = requested.hiddenWindow; parms.displayHz = requested.displayHz;
			parms.multiSamples = requested.multiSamples; parms.stereo = requested.stereo;
		}

		if ( GLimp_Init( parms ) ) {
			// it worked
			break;
		}

		if ( !legacyPolicy || i == 1 ) {
			return R_RendererRestartError( error, errorSize, "Unable to initialize OpenGL" );
		}

		// if we failed, set everything back to "safe mode"
		// and try again
		r_mode.SetInteger( 0 );
		r_fullscreen.SetInteger( 1 );
		r_borderless.SetInteger( 0 );
		r_displayRefresh.SetInteger( 0 );
		r_multiSamples.SetInteger( 0 );
	}

	// input and sound systems need to be tied to the new window
	Sys_InitInput();
	//soundSystem->Init();

	if ( !GLimp_EnsureActiveContext( "OpenGL startup string query" ) ) {
		return R_RendererRestartError( error, errorSize, "Unable to make OpenGL context current after window creation" );
	}

	// get our config strings
	glConfig.vendor_string = (const char *)glGetString(GL_VENDOR);
	glConfig.renderer_string = (const char *)glGetString(GL_RENDERER);
	glConfig.version_string = (const char *)glGetString(GL_VERSION);
	glConfig.extensions_string = (const char *)glGetString(GL_EXTENSIONS);
	if ( glConfig.version_string == NULL ) {
		return R_RendererRestartError( error, errorSize, "OpenGL context did not report GL_VERSION after window creation; context may not be current" );
	}
	if ( glConfig.vendor_string == NULL ) {
		glConfig.vendor_string = "unknown";
	}
	if ( glConfig.renderer_string == NULL ) {
		glConfig.renderer_string = "unknown";
	}
	if ( glConfig.extensions_string == NULL ) {
		glConfig.extensions_string = "";
	}
	common->Printf( "GL_VENDOR: %s\n", glConfig.vendor_string );
	common->Printf( "GL_RENDERER: %s\n", glConfig.renderer_string );
	common->Printf( "GL_VERSION: %s\n", glConfig.version_string );
	return true;
}

static bool R_InitOpenGLInternal( bool legacyPolicy, bool forceWindow, char *error, int errorSize ) {
	if ( !R_CreateOpenGLContext( legacyPolicy, forceWindow, error, errorSize ) ) return false;
	GLint temp;

	// Query the actual framebuffer bit depths from the active context.
	// Some platform backends don't populate these fields directly.
	GLint redBits = 0;
	GLint greenBits = 0;
	GLint blueBits = 0;
	GLint alphaBits = 0;
	GLint depthBits = 0;
	GLint stencilBits = 0;
	glGetIntegerv( GL_RED_BITS, &redBits );
	glGetIntegerv( GL_GREEN_BITS, &greenBits );
	glGetIntegerv( GL_BLUE_BITS, &blueBits );
	glGetIntegerv( GL_ALPHA_BITS, &alphaBits );
	glGetIntegerv( GL_DEPTH_BITS, &depthBits );
	glGetIntegerv( GL_STENCIL_BITS, &stencilBits );

	if ( redBits < 0 ) {
		redBits = 0;
	}
	if ( greenBits < 0 ) {
		greenBits = 0;
	}
	if ( blueBits < 0 ) {
		blueBits = 0;
	}
	if ( alphaBits < 0 ) {
		alphaBits = 0;
	}
	if ( depthBits < 0 ) {
		depthBits = 0;
	}
	if ( stencilBits < 0 ) {
		stencilBits = 0;
	}

	glConfig.alphaBits = ( alphaBits > 0 ) ? alphaBits : 8;

	const int queriedColorBits = redBits + greenBits + blueBits + alphaBits;
	glConfig.colorBits = ( queriedColorBits > 0 ) ? queriedColorBits : 32;
	glConfig.depthBits = ( depthBits > 0 ) ? depthBits : 24;
	glConfig.stencilBits = ( stencilBits > 0 ) ? stencilBits : 8;

	// OpenGL driver constants
	glGetIntegerv( GL_MAX_TEXTURE_SIZE, &temp );
	glConfig.maxTextureSize = temp;

	// stubbed or broken drivers may have reported 0...
	if ( glConfig.maxTextureSize <= 0 ) {
		glConfig.maxTextureSize = 256;
	}

	// recheck all the extensions (FIXME: this might be dangerous)
	if ( legacyPolicy ) glConfig.isInitialized = true;
	if ( !R_CheckPortableExtensions( legacyPolicy, error, errorSize ) ) return false;
	// Query only the active context. OS adapter enumeration can describe a
	// different GPU on a hybrid laptop; shared/free memory is not dedicated VRAM.
	glConfig.gpuClass = RendererClassifyGLDevice( glConfig.renderer_string );
	glConfig.dedicatedVideoMemoryMB = 0;
	if ( glConfig.gpuClass == RendererGpuClass::Discrete &&
			R_CheckExtension( "GL_NVX_gpu_memory_info" ) ) {
		GLint dedicatedKB = 0;
		glGetIntegerv( 0x9047 /* GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX */, &dedicatedKB );
		if ( dedicatedKB > 0 && dedicatedKB / 1024 <= 256 * 1024 )
			glConfig.dedicatedVideoMemoryMB = dedicatedKB / 1024;
	}
	glConfig.isInitialized = true;
	R_GLDebugOutput_Init();

	// parse our vertex and fragment programs, possibly disably support for
	// one of the paths if there was an error
	R_ARB2_Init();
#ifdef OPENQ4_RENDERER_GLES_MODULE
	if ( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES ) {
		// gles_d3 is the back end on ES, and it does not use the modern
		// executor. The executor's shader library is desktop GLSL -- every
		// program in it fails to compile as GLSL ES -- so bringing it up here
		// only prints forty lines of compile errors for a path that will not
		// run. Skip it.
		//
		// The GL state cache still has to come up: tr_backend drives it every
		// frame whichever back end drew the view.
		R_GLStateCache_Init( glConfig.backendCaps );
	} else
#endif
	{
		R_ModernGLExecutor_Init( glConfig.backendCaps, glConfig.renderFeatures );
	}
	RendererBootstrap_SetModernExecutorAvailable( R_ModernGLExecutor_Stats().available );
	RendererBootstrap_FinalizeLegacyBridge( glConfig.allowARB2Path );
	glConfig.rendererTier = RendererBootstrap_GetState().selectedTier;
	glConfig.renderFeatures = RendererBootstrap_GetState().features;
	// The ARB2 bridge is a hard requirement on a compatibility context: the
	// modern executor only *owns* the passes it has claimed and the legacy path
	// renders the rest, so losing ARB2 there means losing most of the frame.
	// Two independent escapes from that requirement:
	//   - a programmable-only profile (core or ES) has no ARB2 by construction;
	//     erroring out would make such a context unusable no matter how capable
	//     it is, and letting it through is what exposes the modern path's
	//     standalone coverage
	//   - once the modern visible path is promoted it can own the frame without
	//     the compatibility bridge (upstream); while no parity contract is
	//     proven the promotion state is false, keeping this exactly as strict
	//     as before
	const bool programmableOnlyProfile =
		glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES
		|| glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_CORE;
	if ( !glConfig.allowARB2Path && !programmableOnlyProfile
			&& !RendererBootstrap_ShouldAutoPromoteModernVisible() ) {
		if ( legacyPolicy ) R_ErrorForMissingRequiredOpenGLFeatures();
		return R_RendererRestartError( error, errorSize, "Required OpenGL rendering backend is unavailable" );
	}
	if ( !glConfig.allowARB2Path && programmableOnlyProfile ) {
		common->Printf(
			"Renderer: no ARB2 bridge on a %s profile; the modern executor renders standalone "
			"and any pass it does not own will be missing\n",
			RendererContextProfile_Name( glConfig.backendCaps.profile ) );
	}
	R_RenderGraphResources_Init( glConfig.backendCaps, glConfig.renderFeatures );
	R_MaterialResourceTable_Init( glConfig.backendCaps, glConfig.renderFeatures );

	R_ReloadARBPrograms_f( idCmdArgs() );
	R_GLDebugOutput_FlushMessages();

	R_RendererUpload_Init( glConfig.backendCaps );

	// A single-sample window leaves MSAA to multisample textures. A context
	// without them (an old driver, a 2.1 context) then draws without MSAA, and
	// the player needs to know which setting brings it back.
	if ( !r_windowCarriesMultisampling && r_multiSamples.GetInteger() > 1 && glTexImage2DMultisample == NULL ) {
		common->Printf( "^3r_multiSamples %d has no effect: this OpenGL context has no multisample textures and its window is single-sample. Set r_glWindowMultisample 1 and restart the renderer to multisample the window instead^0\n",
			r_multiSamples.GetInteger() );
	}
	R_GpuSkinning_ContractInit( glConfig.backendCaps );

	// allocate the vertex array range or vertex objects
	R_RecordRendererStartupPhase( RENDERER_STARTUP_PHASE_VERTEX_CACHE_INIT );
	vertexCache.Init();

	// select which renderSystem we are going to use
	r_renderer.SetModified();
	R_RecordRendererStartupPhase( RENDERER_STARTUP_PHASE_SET_BACK_END_RENDERER );
	tr.SetBackEndRenderer();

	// allocate the frame data, which may be more if smp is enabled
	R_InitFrameData();

	// Reset our gamma
	R_SetColorMappings();
	r_rayTracingAvailable.SetBool( false );
	r_rayTracingStatus.SetString( "requires_vulkan" );
	R_RecordRendererStartupPhase( RENDERER_STARTUP_PHASE_READY );

#ifdef _WIN32
	static bool glCheck = false;
	if ( legacyPolicy && !glCheck ) {
		glCheck = true;
		if ( idStr::FindText( glConfig.vendor_string, "Microsoft", false ) != -1 && idStr::FindText( glConfig.renderer_string, "OpenGL-D3D", false ) != -1 ) {
			if ( cvarSystem->GetCVarBool( "r_fullscreen" ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_NOW, "vid_restart partial windowed\n" );
				Sys_GrabMouseCursor( false );
			}
			int ret = MessageBox( NULL, "Please install OpenGL drivers from your graphics hardware vendor to run " GAME_NAME ".\nYour OpenGL functionality is limited.",
				"Insufficient OpenGL capabilities", MB_OKCANCEL | MB_ICONWARNING | MB_TASKMODAL );
			if ( ret == IDCANCEL ) {
				cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
				cmdSystem->ExecuteCommandBuffer();
			}
			if ( cvarSystem->GetCVarBool( "r_fullscreen" ) ) {
				cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "vid_restart\n" );
			}
		}
	}
#endif
	return true;
}

void R_InitOpenGL( void ) {
	char error[1024];
	if ( !R_InitOpenGLInternal( true, false, error, sizeof( error ) ) ) common->FatalError( "%s", error );
}

/*
==================
GL_CheckErrors
==================
*/
void GL_CheckErrors( void ) {
    int		err;
    char	s[64];
	int		i;

	R_GLDebugOutput_FlushMessages();

	// check for up to 10 errors pending
	for ( i = 0 ; i < 10 ; i++ ) {
		err = glGetError();
		if ( err == GL_NO_ERROR ) {
			return;
		}
		R_ImagePolicyObserveError( "OpenGL resource error", err );
		switch( err ) {
			case GL_INVALID_ENUM:
				strcpy( s, "GL_INVALID_ENUM" );
				break;
			case GL_INVALID_VALUE:
				strcpy( s, "GL_INVALID_VALUE" );
				break;
			case GL_INVALID_OPERATION:
				strcpy( s, "GL_INVALID_OPERATION" );
				break;
			case GL_STACK_OVERFLOW:
				strcpy( s, "GL_STACK_OVERFLOW" );
				break;
			case GL_STACK_UNDERFLOW:
				strcpy( s, "GL_STACK_UNDERFLOW" );
				break;
			case GL_OUT_OF_MEMORY:
				strcpy( s, "GL_OUT_OF_MEMORY" );
				break;
			default:
				idStr::snPrintf( s, sizeof(s), "%i", err);
				break;
		}

		if ( !r_ignoreGLErrors.GetBool() ) {
			common->Printf( "GL_CheckErrors: %s\n", s );
#if defined(__APPLE__)
			void *frames[8];
			const int frameCount = backtrace( frames, 8 );
			char **symbols = backtrace_symbols( frames, frameCount );
			if ( symbols != NULL ) {
				for ( int frame = 0; frame < frameCount; ++frame ) {
					common->Printf( "  %s\n", symbols[frame] );
				}
				free( symbols );
			}
#endif
		}
	}
}

/*
=====================
R_ReloadSurface_f

Reload the material displayed by r_showSurfaceInfo
=====================
*/
static void R_ReloadSurface_f( const idCmdArgs &args ) {
	modelTrace_t mt;
	idVec3 start, end;

	if ( !tr.primaryView || !tr.primaryWorld ) {
		common->Printf( "No primary view.\n" );
		return;
	}

	// start far enough away that we don't hit the player model
	start = tr.primaryView->renderView.vieworg + tr.primaryView->renderView.viewaxis[0] * 16;
	end = start + tr.primaryView->renderView.viewaxis[0] * 1000.0f;
	if ( !tr.primaryWorld->Trace( mt, start, end, 0.0f, false ) ) {
		return;
	}

	common->Printf( "Reloading %s\n", mt.material->GetName() );

	// reload the decl
	mt.material->base->Reload();

	// reload any images used by the decl
	mt.material->ReloadImages( false );
}



/*
==============
R_ListModes_f
==============
*/
static void R_ListModes_f( const idCmdArgs &args ) {
	int i;

	(void)args;

	common->Printf( "\n" );
	for ( i = 0; i < s_numVidModes; i++ ) {
		const idStr aspect = R_ModeAspectRatioLabel( r_vidModes[i].width, r_vidModes[i].height );
		if ( aspect.Length() > 0 ) {
			common->Printf( "Mode %2d: %dx%d (%s)\n", r_vidModes[i].mode, r_vidModes[i].width, r_vidModes[i].height, aspect.c_str() );
		} else {
			common->Printf( "Mode %2d: %dx%d\n", r_vidModes[i].mode, r_vidModes[i].width, r_vidModes[i].height );
		}
	}
	common->Printf( "Mode -2: native desktop resolution\n" );
	common->Printf( "Mode -1: custom fullscreen using r_customWidth / r_customHeight\n" );
	common->Printf( "Windowed sizing uses r_windowWidth / r_windowHeight when r_fullscreen is 0\n" );
	common->Printf( "r_mode/r_custom* only affect fullscreen when r_fullscreenDesktop is 0 (exclusive mode)\n" );
	common->Printf( "On SDL3 backends, use listDisplayModes to inspect native monitor modes.\n" );
	common->Printf( "\n" );
}



/*
=============
R_TestImage_f

Display the given image centered on the screen.
testimage <number>
testimage <filename>
=============
*/
void R_TestImage_f( const idCmdArgs &args ) {
	int imageNum;

	if ( tr.testVideo ) {
		delete tr.testVideo;
		tr.testVideo = NULL;
	}
	tr.testImage = NULL;

	if ( args.Argc() != 2 ) {
		return;
	}

	if ( idStr::IsNumeric( args.Argv(1) ) ) {
		imageNum = atoi( args.Argv(1) );
		if ( imageNum >= 0 && imageNum < globalImages->images.Num() ) {
			tr.testImage = globalImages->images[imageNum];
		}
	} else {
		tr.testImage = globalImages->ImageFromFile( args.Argv( 1 ), TF_DEFAULT, TR_REPEAT, TD_DEFAULT );
	}
}

/*
=============
R_TestVideo_f

Plays the cinematic file in a testImage
=============
*/
void R_TestVideo_f( const idCmdArgs &args ) {
	if ( tr.testVideo ) {
		delete tr.testVideo;
		tr.testVideo = NULL;
	}
	tr.testImage = NULL;

	if ( args.Argc() < 2 ) {
		return;
	}

	tr.testImage = globalImages->ImageFromFile( "_scratch", TF_DEFAULT, TR_REPEAT, TD_DEFAULT );
	tr.testVideo = idCinematic::Alloc();
	tr.testVideo->InitFromFile( args.Argv( 1 ), true );

	cinData_t	cin;
	cin = tr.testVideo->ImageForTime( 0 );
	if ( !cin.image ) {
		delete tr.testVideo;
		tr.testVideo = NULL;
		tr.testImage = NULL;
		return;
	}

	common->Printf( "%i x %i images\n", cin.imageWidth, cin.imageHeight );

	int	len = tr.testVideo->AnimationLength();
	common->Printf( "%5.1f seconds of video\n", len * 0.001 );

	tr.testVideoStartTime = tr.primaryRenderView.time * 0.001;

	// try to play the matching wav file
	idStr	wavString = args.Argv( ( args.Argc() == 2 ) ? 1 : 2 );
	wavString.StripFileExtension();
	wavString = wavString + ".wav";
	session->sw->PlayShaderDirectly( wavString.c_str() );
}

static int R_QsortSurfaceAreas( const void *a, const void *b ) {
	const idMaterial	*ea, *eb;
	int	ac, bc;

	ea = *(idMaterial **)a;
	if ( !ea->EverReferenced() ) {
		ac = 0;
	} else {
		ac = ea->GetSurfaceArea();
	}
	eb = *(idMaterial **)b;
	if ( !eb->EverReferenced() ) {
		bc = 0;
	} else {
		bc = eb->GetSurfaceArea();
	}

	if ( ac < bc ) {
		return -1;
	}
	if ( ac > bc ) {
		return 1;
	}

	return idStr::Icmp( ea->GetName(), eb->GetName() );
}


/*
===================
R_ReportSurfaceAreas_f

Prints a list of the materials sorted by surface area
===================
*/
void R_ReportSurfaceAreas_f( const idCmdArgs &args ) {
	int		i, count;
	idList<idMaterial *> list;

	count = declManager->GetNumDecls( DECL_MATERIAL );
	list.SetNum( count );

	for ( i = 0 ; i < count ; i++ ) {
		list[i] = (idMaterial *)declManager->DeclByIndex( DECL_MATERIAL, i, false );
	}

	qsort( list.Ptr(), count, sizeof( list[0] ), R_QsortSurfaceAreas );

	// skip over ones with 0 area
	for ( i = 0 ; i < count ; i++ ) {
		if ( list[i]->GetSurfaceArea() > 0 ) {
			break;
		}
	}

	for ( ; i < count ; i++ ) {
		// report size in "editor blocks"
		int	blocks = list[i]->GetSurfaceArea() / 4096.0;
		common->Printf( "%7i %s\n", blocks, list[i]->GetName() );
	}
}

/*
===================
R_ReportImageDuplication_f

Checks for images with the same hash value and does a better comparison
===================
*/
void R_ReportImageDuplication_f( const idCmdArgs &args ) {
	
}

/* 
============================================================================== 
 
						THROUGHPUT BENCHMARKING
 
============================================================================== 
*/ 

/*
================
R_RenderingFPS
================
*/
typedef struct renderingFPSResult_s {
	float	fps;
	float	averageMsec;
	int		frameCount;
	int		p50Msec;
	int		p95Msec;
	int		p99Msec;
	int		maxMsec;
} renderingFPSResult_t;

static void R_SortBenchmarkFrameTimes( int *values, int count ) {
	for ( int i = 1; i < count; ++i ) {
		const int key = values[i];
		int j = i - 1;
		while ( j >= 0 && values[j] > key ) {
			values[j + 1] = values[j];
			j--;
		}
		values[j + 1] = key;
	}
}

static int R_BenchmarkPercentileIndex( int count, int percentile ) {
	if ( count <= 0 ) {
		return 0;
	}
	const int rank = ( count * percentile + 99 ) / 100;
	return idMath::ClampInt( 0, count - 1, rank - 1 );
}

// Each benchmark sample must include its GPU work. glFinish is an inert stub
// in the Vulkan module, so that backend waits for its submitted frames.
static void R_BenchmarkFinish( void ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
	extern void VK_Device_WaitIdleForTiming( void );
	VK_Device_WaitIdleForTiming();
#else
	glFinish();
#endif
}

static renderingFPSResult_t R_RenderingFPS( const renderView_t *renderView ) {
	renderingFPSResult_t result;
	memset( &result, 0, sizeof( result ) );
	R_BenchmarkFinish();

	int		start = Sys_Milliseconds();
	static const int SAMPLE_MSEC = 1000;
	static const int MAX_FRAME_SAMPLES = 512;
	int		frameTimes[MAX_FRAME_SAMPLES];
	int		frameSampleCount = 0;
	int		end;
	int		count = 0;

	while( 1 ) {
		// render
		const int frameStart = Sys_Milliseconds();
		renderSystem->BeginFrame( glConfig.vidWidth, glConfig.vidHeight );
		tr.primaryWorld->RenderScene( renderView );
		renderSystem->EndFrame( NULL, NULL );
		R_BenchmarkFinish();
		const int frameEnd = Sys_Milliseconds();
		if ( frameSampleCount < MAX_FRAME_SAMPLES ) {
			frameTimes[frameSampleCount++] = Max( 0, frameEnd - frameStart );
		}
		count++;
		end = frameEnd;
		if ( end - start > SAMPLE_MSEC ) {
			break;
		}
	}

	result.frameCount = count;
	result.fps = count * 1000.0f / Max( 1, end - start );
	result.averageMsec = 1000.0f / Max( 0.001f, result.fps );
	if ( frameSampleCount > 0 ) {
		R_SortBenchmarkFrameTimes( frameTimes, frameSampleCount );
		result.p50Msec = frameTimes[R_BenchmarkPercentileIndex( frameSampleCount, 50 )];
		result.p95Msec = frameTimes[R_BenchmarkPercentileIndex( frameSampleCount, 95 )];
		result.p99Msec = frameTimes[R_BenchmarkPercentileIndex( frameSampleCount, 99 )];
		result.maxMsec = frameTimes[frameSampleCount - 1];
	}

	return result;
}

/*
================
R_Benchmark_f
================
*/
void R_Benchmark_f( const idCmdArgs &args ) {
	renderingFPSResult_t result;
	renderView_t	view;

	if ( !tr.primaryView ) {
		common->Printf( "No primaryView for benchmarking\n" );
		return;
	}
	view = tr.primaryRenderView;

	for ( int size = 100 ; size >= 10 ; size -= 10 ) {
		r_screenFraction.SetInteger( size );
		result = R_RenderingFPS( &view );
		int	kpix = glConfig.vidWidth * glConfig.vidHeight * ( size * 0.01 ) * ( size * 0.01 ) * 0.001;
		common->Printf(
			"kpix: %4i  avg:%5.1fms p50:%3ims p95:%3ims p99:%3ims max:%3ims fps:%5.1f frames:%i\n",
			kpix,
			result.averageMsec,
			result.p50Msec,
			result.p95Msec,
			result.p99Msec,
			result.maxMsec,
			result.fps,
			result.frameCount );
	}

	// enable r_singleTriangle 1 while r_screenFraction is still at 10
	r_singleTriangle.SetBool( 1 );
	result = R_RenderingFPS( &view );
	common->Printf(
		"single tri  avg:%5.1fms p50:%3ims p95:%3ims p99:%3ims max:%3ims fps:%5.1f frames:%i\n",
		result.averageMsec,
		result.p50Msec,
		result.p95Msec,
		result.p99Msec,
		result.maxMsec,
		result.fps,
		result.frameCount );
	r_singleTriangle.SetBool( 0 );
	r_screenFraction.SetInteger( 100 );

	// enable r_skipRenderContext 1
	r_skipRenderContext.SetBool( true );
	result = R_RenderingFPS( &view );
	common->Printf(
		"no context  avg:%5.1fms p50:%3ims p95:%3ims p99:%3ims max:%3ims fps:%5.1f frames:%i\n",
		result.averageMsec,
		result.p50Msec,
		result.p95Msec,
		result.p99Msec,
		result.maxMsec,
		result.fps,
		result.frameCount );
	r_skipRenderContext.SetBool( false );
}


/* 
============================================================================== 
 
						SCREEN SHOTS 
 
============================================================================== 
*/ 

/*
====================
R_ReadTiledPixels

Allows the rendering of an image larger than the actual window by
tiling it into window-sized chunks and rendering each chunk separately

If ref isn't specified, the full session UpdateScreen will be done.
====================
*/
/*
====================
r_screenshotKeepScissor

A screenshot is a RE-RENDER, not a copy of the frame on screen, and the
capture below turns the scissor off before producing it. Any defect that
depends on scissor state is therefore structurally invisible in a screenshot:
the image comes back correct while the display is wrong.

A capture therefore cannot be trusted to reproduce a scissor-dependent fault.

Note this was NOT the cause of the black surfaces reported during the gles_d3
bring-up, though it was suspected at the time. Those captures came back
correct for a different reason in the same family: the readback below reads
GL_RGBA and packs down to RGB, discarding alpha, and the fault was in the
alpha channel (see RB_ForceOpaquePresentAlpha, tr_backend.cpp). Two
independent ways for a screenshot to disagree with the display, which is why
this one is worth having even though it did not find that bug.

Set this to keep the scissor exactly as the frame loop had it. Default 0, the
historical behaviour, because leaving it on makes tiled (larger-than-screen)
captures responsible for their own scissor rects, which they are not.
====================
*/
idCVar r_screenshotKeepScissor( "r_screenshotKeepScissor", "0", CVAR_RENDERER | CVAR_BOOL,
		"screenshots re-render with the scissor left as the frame loop set it, so scissor-dependent faults are visible in a capture" );

#ifdef OPENQ4_RENDERER_VK_MODULE
bool VK_GLStubs_ConsumeReadPixelsFailure( void );
bool VK_Device_DrawableSize( int &width, int &height );
#endif

/*
====================
r_screenshotFormat

The file format of automatically named screenshots. Defaults to PNG (1) so
interactive shots open cleanly in every OS viewer and messenger; explicit names
choose by extension: "screenshot shots/view.tga" writes TGA, ".png" writes PNG
and ".jpg"/".jpeg" writes JPEG.
====================
*/
// openQ4: the screenshot command puts the console away, as the stock one does;
// this keeps it in the shot, for captures of the console itself.
idCVar r_screenshotConsole( "r_screenshotConsole", "0", CVAR_RENDERER | CVAR_BOOL,
	"1 keeps the console in a screenshot command's capture instead of putting it away first" );
idCVar r_screenshotFormat( "r_screenshotFormat", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
		"file format of automatically named screenshots: 0 = TGA, 1 = PNG (compressed by image_pngCompressionLevel), 2 = JPG (quality set by r_screenshotJpgQuality)", 0, 2 );
idCVar r_screenshotJpgQuality( "r_screenshotJpgQuality", "90", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER,
		"JPEG quality for JPEG screenshots (1 = smallest, 100 = highest quality; default 90)", 1, 100 );
idCVar r_screenshotInProgress( "r_screenshotInProgress", "0", CVAR_RENDERER | CVAR_ROM | CVAR_BOOL,
		"1 while TakeScreenshot is capturing the frame, so transient capture notices stay out of the shot" );

static const char *R_ScreenshotExtension() {
	switch ( r_screenshotFormat.GetInteger() ) {
	case 1:
		return ".png";
	case 2:
		return ".jpg";
	default:
		return ".tga";
	}
}

// TakeScreenshot's verdict and interactive capture context for R_ScreenShot_f.
static bool r_screenshotCaptureFailed = false;
static bool r_screenshotExplicitOSPath = false;
static bool r_screenshotNotifyOnSuccess = false;
static idStr r_screenshotNotifyOSPath;
static idStr r_screenshotNotifyDisplayName;
static idStr r_screenshotActualWrittenPath;

/*
False when any tile could not be read or the window changed size during the
capture. The buffer is then zero-filled where nothing was read, never left
holding whatever the allocator returned, and callers must not save it as a
capture of the frame.
*/
bool R_ReadTiledPixels( int width, int height, byte *buffer, renderView_t *ref = NULL ) {
	if ( width <= 0 || height <= 0 || buffer == NULL || glConfig.vidWidth <= 0 || glConfig.vidHeight <= 0 ) {
		return false;
	}

	const int oldWidth = glConfig.vidWidth;
	const int oldHeight = glConfig.vidHeight;
	const bool oldUseScissor = r_useScissor.GetBool();
	const bool overrideScissor = !r_screenshotKeepScissor.GetBool() && ( width > oldWidth || height > oldHeight );
	const size_t rgbTempBytes = static_cast<size_t>( oldWidth + 3 ) * static_cast<size_t>( oldHeight ) * 3u;
	const size_t rgbaTempBytes = static_cast<size_t>( oldWidth + 3 ) * static_cast<size_t>( oldHeight ) * 4u;

	struct ScopedTiledCapture {
		byte *temp;
		byte *rgbaTemp;
		int oldWidth;
		int oldHeight;
		bool oldUseScissor;
		bool overrideScissor;
		bool oldSuppressDesktopStereo;
		bool restoreWindowSize;

		~ScopedTiledCapture() {
			tr.tiledCaptureScissorSuppressed = false;
			if ( overrideScissor ) {
				r_useScissor.SetBool( oldUseScissor );
			}
			tr.suppressDesktopStereo = oldSuppressDesktopStereo;
			tr.viewportOffset[0] = 0;
			tr.viewportOffset[1] = 0;
			tr.tiledViewport[0] = 0;
			tr.tiledViewport[1] = 0;
			tr.tiledWindow[0] = 0;
			tr.tiledWindow[1] = 0;
			if ( temp != NULL ) {
				R_StaticFree( temp );
			}
			if ( rgbaTemp != NULL ) {
				R_StaticFree( rgbaTemp );
			}
			if ( restoreWindowSize ) {
				glConfig.vidWidth = oldWidth;
				glConfig.vidHeight = oldHeight;
			}
			if ( tr.tiledUIViewportSaved ) {
				glConfig.uiViewportX = tr.tiledUIViewport[0];
				glConfig.uiViewportY = tr.tiledUIViewport[1];
				glConfig.uiViewportWidth = tr.tiledUIViewport[2];
				glConfig.uiViewportHeight = tr.tiledUIViewport[3];
				tr.tiledUIViewportSaved = false;
			}
		}
	};

	// include extra space for OpenGL padding to word boundaries
	byte	*temp = (byte *)R_StaticAlloc( rgbTempBytes );
	memset( temp, 0, rgbTempBytes );
	bool	captured = true;
#ifdef OPENQ4_RENDERER_VK_MODULE
	(void)VK_GLStubs_ConsumeReadPixelsFailure();
#endif

	// OpenGL ES guarantees exactly one glReadPixels format for the default
	// framebuffer -- GL_RGBA/GL_UNSIGNED_BYTE -- plus an implementation-defined
	// pair reported by GL_IMPLEMENTATION_COLOR_READ_FORMAT. ANGLE reports RGBA
	// and rejects the GL_RGB read this function used to issue, which failed with
	// GL_INVALID_OPERATION and left the destination untouched: every ES
	// screenshot came out uniformly black while the frame on screen was fine.
	// RGBA is equally valid on desktop GL, so read RGBA everywhere and pack down
	// rather than branching per backend.
	byte	*rgbaTemp = (byte *)R_StaticAlloc( rgbaTempBytes );
	memset( rgbaTemp, 0, rgbaTempBytes );

	ScopedTiledCapture guard = {
		temp, rgbaTemp, oldWidth, oldHeight, oldUseScissor, overrideScissor,
		tr.suppressDesktopStereo, true
	};

	tr.tiledViewport[0] = width;
	tr.tiledViewport[1] = height;
	// The window's size for BeginFrame (tiledWindow), which every tile after
	// the first would otherwise take from glConfig, by then the capture's.
	tr.tiledWindow[0] = oldWidth;
	tr.tiledWindow[1] = oldHeight;

	// Only tiled captures need to disregard unadjusted light scissors. A
	// window-sized screenshot must preserve the frame's rendering semantics;
	// disabling scissors can extend clamped projectors beyond their viewport
	// bounds and make the capture disagree with the displayed/linear frame.
	if ( overrideScissor ) {
		tr.tiledCaptureScissorSuppressed = oldUseScissor;
		r_useScissor.SetBool( false );
	}

	for ( int xo = 0 ; xo < width ; xo += oldWidth ) {
		for ( int yo = 0 ; yo < height ; yo += oldHeight ) {
			tr.viewportOffset[0] = -xo;
			tr.viewportOffset[1] = -yo;

			if ( ref ) {
				const bool prevSuppressStereo = tr.suppressDesktopStereo;
				tr.suppressDesktopStereo = true;
				tr.BeginFrame( oldWidth, oldHeight );
				tr.suppressDesktopStereo = prevSuppressStereo;
				if ( tr.portalSkyCaptureViewCallback != NULL && tr.primaryWorld != NULL ) {
					renderView_t portalSkyView = *ref;
					if ( tr.portalSkyCaptureViewCallback( ref, &portalSkyView ) ) {
						tr.primaryWorld->RenderScene( &portalSkyView, RF_DEFER_COMMAND_SUBMIT | RF_PORTAL_SKY );
					}
				}
				tr.primaryWorld->RenderScene( ref );

				// Match CaptureRenderToFile's direct back-buffer readback path instead of
				// swapping and reading GL_FRONT. Front-buffer tiled captures are fragile in
				// windowed/composited environments and can produce partially black strips.
				tr.guiModel->EmitFullScreen();
				tr.guiModel->Clear();

				if ( frameData->cmdHead->commandId != RC_NOP || frameData->cmdHead->next != NULL ) {
					if ( !r_skipBackEnd.GetBool() ) {
						RB_ExecuteBackEndCommands( frameData->cmdHead );
					}
					R_ClearCommandChain();
				}

				glReadBuffer( GL_BACK );
			} else {
				session->UpdateScreen();
				// RB_SwapBuffers leaves the fully post-processed frame in the back
				// buffer while takingScreenshot is set. Reading it before presentation
				// avoids relying on post-swap front-buffer preservation, which EGL
				// window surfaces (including native Wayland) do not guarantee.
				glReadBuffer( r_frontBuffer.GetBool() ? GL_FRONT : GL_BACK );
			}

			int w = oldWidth;
			if ( xo + w > width ) {
				w = width - xo;
			}
			int h = oldHeight;
			if ( yo + h > height ) {
				h = height - yo;
			}

			// The frame was produced by commands that may still be queued. A
			// desktop driver generally resolves that implicitly, but ANGLE's
			// Metal backend hands back an empty default framebuffer unless the
			// work is forced to complete first -- which is why ES screenshots
			// came out uniformly black while the frame on screen was correct.
			glReadPixels( 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgbaTemp );
#ifdef OPENQ4_RENDERER_VK_MODULE
			if ( VK_GLStubs_ConsumeReadPixelsFailure() ) {
				captured = false;
				memset( rgbaTemp, 0, rgbaTempBytes );
			}
#endif

			const int rgbaRow = ( w * 4 + 3 ) & ~3;
			const int rgbRow = ( w * 3 + 3 ) & ~3;
			for ( int y = 0; y < h; y++ ) {
				const byte *src = rgbaTemp + static_cast<size_t>( y ) * static_cast<size_t>( rgbaRow );
				byte *dst = temp + static_cast<size_t>( y ) * static_cast<size_t>( rgbRow );
				for ( int x = 0; x < w; x++ ) {
					dst[x * 3 + 0] = src[x * 4 + 0];
					dst[x * 3 + 1] = src[x * 4 + 1];
					dst[x * 3 + 2] = src[x * 4 + 2];
				}
			}

			int	row = ( w * 3 + 3 ) & ~3;		// OpenGL pads to dword boundaries

			for ( int y = 0 ; y < h ; y++ ) {
				memcpy( buffer + ( static_cast<size_t>( yo + y ) * static_cast<size_t>( width ) + static_cast<size_t>( xo ) ) * 3u,
					temp + static_cast<size_t>( y ) * static_cast<size_t>( row ), static_cast<size_t>( w ) * 3u );
			}
		}
	}

#ifdef OPENQ4_RENDERER_VK_MODULE
	// Vulkan publishes each new drawable size from its swapchain. A resize
	// during the capture leaves the tiles sized for the old window: keep the
	// new size rather than restoring a stale one, and fail the capture.
	int drawableWidth = 0;
	int drawableHeight = 0;
	if ( VK_Device_DrawableSize( drawableWidth, drawableHeight )
			&& ( drawableWidth != oldWidth || drawableHeight != oldHeight ) ) {
		common->Warning( "screenshot: the window changed from %dx%d to %dx%d during the capture",
				oldWidth, oldHeight, drawableWidth, drawableHeight );
		guard.restoreWindowSize = false;
		glConfig.vidWidth = drawableWidth;
		glConfig.vidHeight = drawableHeight;
		return false;
	}
#endif
	(void)guard;
	return captured;
}


/*
================== 
TakeScreenshot

Move to tr_imagefiles.c...

Will automatically tile render large screen shots if necessary
Downsample is the number of steps to mipmap the image before saving it
If ref == NULL, session->updateScreen will be used
================== 
*/  
void idRenderSystemLocal::TakeScreenshot( int width, int height, const char *fileName, int blends, renderView_t *ref ) {
	if ( fileName == NULL || fileName[0] == '\0' ) {
		return;
	}
	// cap each axis so the worst-case pix*2*3 blend accumulation buffer can't overflow int
	if ( width < 1 || height < 1 || width > 16384 || height > 16384 ) {
		common->Printf( "TakeScreenshot: bad dimensions %i x %i\n", width, height );
		return;
	}
	// unsigned short accumulates up to 257 * 255 == 65535 without wrapping
	if ( blends > 257 ) {
		blends = 257;
	}

	// the backend reads takingScreenshot live; finish the frame it is drawing
	R_RenderThread_Sync( "screenshot" );

	struct ScopedScreenshotState {
		bool &takingFlag;
		bool prevTaking;
		bool prevJitter;
		bool changedJitter;
		byte *buffer;
		unsigned short *shortBuffer;

		~ScopedScreenshotState() {
			if ( shortBuffer != NULL ) {
				R_StaticFree( shortBuffer );
			}
			if ( buffer != NULL ) {
				R_StaticFree( buffer );
			}
			if ( changedJitter ) {
				r_jitter.SetBool( prevJitter );
			}
			takingFlag = prevTaking;
			r_screenshotInProgress.SetBool( prevTaking );
		}
	};

	ScopedScreenshotState guard = {
		takingScreenshot, takingScreenshot, r_jitter.GetBool(), false, NULL, NULL
	};
	takingScreenshot = true;
	r_screenshotInProgress.SetBool( true );
	r_screenshotCaptureFailed = false;

	const size_t pix = static_cast<size_t>( width ) * static_cast<size_t>( height );
	const size_t rgbBytes = pix * 3u;

	byte *buffer = (byte *)R_StaticAlloc( rgbBytes + 18u );
	guard.buffer = buffer;
	memset( buffer, 0, 18 );

	bool captured = true;
	if ( blends <= 1 ) {
		captured = R_ReadTiledPixels( width, height, buffer + 18, ref );
	} else {
		unsigned short *shortBuffer = (unsigned short *)R_StaticAlloc( pix * 2u * 3u );
		guard.shortBuffer = shortBuffer;
		memset( shortBuffer, 0, pix * 2u * 3u );

		// enable anti-aliasing jitter
		guard.changedJitter = true;
		r_jitter.SetBool( true );

		for ( int i = 0 ; i < blends ; i++ ) {
			captured = R_ReadTiledPixels( width, height, buffer + 18, ref ) && captured;

			for ( size_t j = 0 ; j < rgbBytes ; j++ ) {
				shortBuffer[j] = static_cast<unsigned short>( shortBuffer[j] + buffer[18 + j] );
			}
		}

		// divide back to bytes
		for ( size_t i = 0 ; i < rgbBytes ; i++ ) {
			buffer[18 + i] = static_cast<byte>( shortBuffer[i] / blends );
		}

		R_StaticFree( shortBuffer );
		guard.shortBuffer = NULL;
		r_jitter.SetBool( guard.prevJitter );
		guard.changedJitter = false;
	}

	if ( !captured ) {
		// Never write the buffer as a capture of the frame: it is partly or
		// wholly unread.
		common->Warning( "TakeScreenshot: the capture failed; %s was not written", fileName );
		r_screenshotCaptureFailed = true;
		return;
	}

	const char *targetBasePath = r_screenshotExplicitOSPath ? "fs_explicit" : ( strstr( fileName, "viewnote" ) ? "fs_cdpath" : "fs_savepath" );
	const bool wantClipboard = r_screenshotNotifyOnSuccess && cvarSystem->GetCVarBool( "r_screenshotCopyClipboard" );
	byte *clipboardPng = NULL;
	size_t clipboardPngSize = 0;
	idList<byte> clipboardRgbBackup;

	auto notifyInteractive = [&]( const byte *rgbPixels ) {
		if ( !r_screenshotNotifyOnSuccess ) {
			return;
		}
		if ( wantClipboard && clipboardPng == NULL && rgbPixels != NULL ) {
			R_EncodePNGBytes( rgbPixels, width, height, 3, true, &clipboardPng, &clipboardPngSize );
		}
		R_RendererModule_NotifyScreenshotSaved(
			r_screenshotNotifyOSPath.c_str(),
			r_screenshotNotifyDisplayName.c_str(),
			wantClipboard ? rgbPixels : NULL,
			width,
			height,
			clipboardPng,
			clipboardPngSize <= 0x7FFFFFFFu ? static_cast<int>( clipboardPngSize ) : 0 );
		if ( clipboardPng != NULL ) {
			R_FreePNGBytes( clipboardPng );
			clipboardPng = NULL;
			clipboardPngSize = 0;
		}
	};

	auto tryFallbackSavePath = [&]( const char *extMode ) -> bool {
		if ( !r_screenshotExplicitOSPath || r_screenshotNotifyDisplayName.IsEmpty() ) {
			return false;
		}
		const idStr fallback = va( "screenshots/%s", r_screenshotNotifyDisplayName.c_str() );
		bool ok = false;
		if ( idStr::Icmp( extMode, "png" ) == 0 ) {
			ok = R_WritePNG( fallback.c_str(), buffer + 18, width, height, 3, true, "fs_savepath" );
		} else if ( idStr::Icmp( extMode, "jpg" ) == 0 ) {
			ok = R_WriteJPG( fallback.c_str(), buffer + 18, width, height, 3, r_screenshotJpgQuality.GetInteger(), true, "fs_savepath" );
		} else {
			const size_t tgaBytesFallback = 18u + rgbBytes;
			ok = fileSystem->WriteFile( fallback.c_str(), buffer, static_cast<int>( tgaBytesFallback ), "fs_savepath" ) == static_cast<int>( tgaBytesFallback );
		}
		if ( ok ) {
			common->Warning( "TakeScreenshot: could not write %s; saved to savepath (%s) instead", fileName, fallback.c_str() );
			r_screenshotActualWrittenPath = fallback;
			r_screenshotNotifyOSPath = fileSystem->RelativePathToOSPath( fallback.c_str(), "fs_savepath" );
		}
		return ok;
	};

	idStr outName( fileName );
	if ( outName.CheckExtension( ".png" ) ) {
		// RGB rows come bottom-up from glReadPixels
		if ( !R_WritePNG( fileName, buffer + 18, width, height, 3, true, targetBasePath ) ) {
			if ( !tryFallbackSavePath( "png" ) ) {
				r_screenshotCaptureFailed = true;
				common->Warning( "TakeScreenshot: could not write %s", fileName );
				return;
			}
		}
		notifyInteractive( buffer + 18 );
		return;
	}
	if ( outName.CheckExtension( ".jpg" ) || outName.CheckExtension( ".jpeg" ) ) {
		// RGB rows come bottom-up from glReadPixels
		if ( !R_WriteJPG( fileName, buffer + 18, width, height, 3, r_screenshotJpgQuality.GetInteger(), true, targetBasePath ) ) {
			if ( !tryFallbackSavePath( "jpg" ) ) {
				r_screenshotCaptureFailed = true;
				common->Warning( "TakeScreenshot: could not write %s", fileName );
				return;
			}
		}
		notifyInteractive( buffer + 18 );
		return;
	}

	// Preserve RGB order for clipboard before TGA swaps RGB -> BGR in-place.
	if ( wantClipboard && rgbBytes > 0 ) {
		clipboardRgbBackup.SetNum( static_cast<int>( rgbBytes ) );
		memcpy( clipboardRgbBackup.Ptr(), buffer + 18, rgbBytes );
	}

	// fill in the header (this is vertically flipped, which glReadPixels emits)
	buffer[2] = 2;		// uncompressed type
	buffer[12] = width & 255;
	buffer[13] = width >> 8;
	buffer[14] = height & 255;
	buffer[15] = height >> 8;
	buffer[16] = 24;	// pixel size

	// swap rgb to bgr
	const size_t tgaBytes = 18u + rgbBytes;
	for ( size_t i = 18u ; i < tgaBytes ; i += 3u ) {
		const byte temp = buffer[i];
		buffer[i] = buffer[i + 2];
		buffer[i + 2] = temp;
	}

	// _D3XP adds viewnote screenie save to cdpath
	bool tgaWritten = false;
	if ( r_screenshotExplicitOSPath ) {
		idFile *explicitFile = fileSystem->OpenExplicitFileWrite( fileName );
		if ( explicitFile != NULL ) {
			const int written = explicitFile->Write( buffer, static_cast<int>( tgaBytes ) );
			fileSystem->CloseFile( explicitFile );
			tgaWritten = ( written == static_cast<int>( tgaBytes ) );
		}
	} else {
		const int written = fileSystem->WriteFile( fileName, buffer, static_cast<int>( tgaBytes ),
			strstr( fileName, "viewnote" ) ? "fs_cdpath" : "fs_savepath" );
		tgaWritten = ( written == static_cast<int>( tgaBytes ) );
	}
	if ( !tgaWritten && !tryFallbackSavePath( "tga" ) ) {
		r_screenshotCaptureFailed = true;
		common->Warning( "TakeScreenshot: could not write %s", fileName );
		return;
	}
	notifyInteractive( clipboardRgbBackup.Num() > 0 ? clipboardRgbBackup.Ptr() : NULL );
}


/* 
================== 
R_ScreenshotFilename

Returns a filename with digits appended
if we have saved a previous screenshot, don't scan
from the beginning, because recording demo avis can involve
thousands of shots
================== 
*/  
void R_ScreenshotFilename( int &lastNumber, const char *base, idStr &fileName, const char *extension = ".tga" ) {
	int	a,b,c,d, e;

	bool restrict = cvarSystem->GetCVarBool( "fs_restrict" );
	cvarSystem->SetCVarBool( "fs_restrict", false );

	lastNumber++;
	if ( lastNumber > 99999 ) {
		lastNumber = 99999;
	}
	for ( ; lastNumber < 99999 ; lastNumber++ ) {
		int	frac = lastNumber;

		a = frac / 10000;
		frac -= a*10000;
		b = frac / 1000;
		frac -= b*1000;
		c = frac / 100;
		frac -= c*100;
		d = frac / 10;
		frac -= d*10;
		e = frac;

		char suffix[16];
		idStr::snPrintf( suffix, sizeof( suffix ), "%i%i%i%i%i%s", a, b, c, d, e, extension );
		fileName = base;
		fileName += suffix;
		if ( lastNumber == 99999 ) {
			break;
		}
		int len = fileSystem->ReadFile( fileName, NULL, NULL );
		if ( len <= 0 ) {
			break;
		}
		// check again...
	}
	cvarSystem->SetCVarBool( "fs_restrict", restrict );
}

static ID_INLINE void R_WriteLittleUInt32( byte *buffer, int offset, uint32 value ) {
	buffer[ offset + 0 ] = value & 0xFF;
	buffer[ offset + 1 ] = ( value >> 8 ) & 0xFF;
	buffer[ offset + 2 ] = ( value >> 16 ) & 0xFF;
	buffer[ offset + 3 ] = ( value >> 24 ) & 0xFF;
}

static void R_WriteDDS( const char *fileName, const byte *rgba, int width, int height ) {
	if ( fileName == NULL || rgba == NULL || width <= 0 || height <= 0 ) {
		return;
	}

	bool hasAlpha = false;
	for ( int i = 0; i < width * height; i++ ) {
		if ( rgba[ i * 4 + 3 ] != 255 ) {
			hasAlpha = true;
			break;
		}
	}

	const bool useDXT5 = hasAlpha;
	const int paddedWidth = ( width + 3 ) & ~3;
	const int paddedHeight = ( height + 3 ) & ~3;
	const int blockSize = useDXT5 ? 16 : 8;
	const int blockCount = Max( 1, ( width + 3 ) >> 2 ) * Max( 1, ( height + 3 ) >> 2 );
	const int compressedSize = blockCount * blockSize;

	idTempArray<byte> paddedPixels( paddedWidth * paddedHeight * 4 );
	for ( int y = 0; y < paddedHeight; y++ ) {
		const int srcY = idMath::ClampInt( 0, height - 1, y );
		for ( int x = 0; x < paddedWidth; x++ ) {
			const int srcX = idMath::ClampInt( 0, width - 1, x );
			const byte *srcPixel = rgba + ( srcY * width + srcX ) * 4;
			byte *dstPixel = paddedPixels.Ptr() + ( y * paddedWidth + x ) * 4;
			dstPixel[ 0 ] = srcPixel[ 0 ];
			dstPixel[ 1 ] = srcPixel[ 1 ];
			dstPixel[ 2 ] = srcPixel[ 2 ];
			dstPixel[ 3 ] = srcPixel[ 3 ];
		}
	}

	idTempArray<byte> compressedPixels( compressedSize );
	idDxtEncoder encoder;
	if ( useDXT5 ) {
		encoder.CompressImageDXT5Fast( paddedPixels.Ptr(), compressedPixels.Ptr(), paddedWidth, paddedHeight );
	} else {
		encoder.CompressImageDXT1Fast( paddedPixels.Ptr(), compressedPixels.Ptr(), paddedWidth, paddedHeight );
	}

	idTempArray<byte> fileBuffer( 128 + compressedSize );
	memset( fileBuffer.Ptr(), 0, 128 + compressedSize );

	fileBuffer[ 0 ] = 'D';
	fileBuffer[ 1 ] = 'D';
	fileBuffer[ 2 ] = 'S';
	fileBuffer[ 3 ] = ' ';
	R_WriteLittleUInt32( fileBuffer.Ptr(), 4, 124 );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 8, 0x00000001 | 0x00000002 | 0x00000004 | 0x00001000 | 0x00080000 );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 12, height );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 16, width );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 20, compressedSize );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 76, 32 );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 80, 0x00000004 );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 84,
		( (uint32)'D' ) | ( (uint32)'X' << 8 ) | ( (uint32)'T' << 16 ) | ( (uint32)( useDXT5 ? '5' : '1' ) << 24 ) );
	R_WriteLittleUInt32( fileBuffer.Ptr(), 108, 0x00001000 );

	memcpy( fileBuffer.Ptr() + 128, compressedPixels.Ptr(), compressedSize );
	fileSystem->WriteFile( fileName, fileBuffer.Ptr(), 128 + compressedSize );
}

static void R_CaptureTiledPixelsRGBA( int width, int height, int blends, renderView_t *ref, byte *rgbaOut ) {
	const int pixelCount = width * height;
	byte *rgbBuffer = (byte *)R_StaticAlloc( pixelCount * 3 );

	if ( blends <= 1 ) {
		R_ReadTiledPixels( width, height, rgbBuffer, ref );
	} else {
		unsigned short *accumBuffer = (unsigned short *)R_StaticAlloc( pixelCount * 3 * sizeof( unsigned short ) );
		memset( accumBuffer, 0, pixelCount * 3 * sizeof( unsigned short ) );

		r_jitter.SetBool( true );
		for ( int i = 0; i < blends; i++ ) {
			R_ReadTiledPixels( width, height, rgbBuffer, ref );
			for ( int j = 0; j < pixelCount * 3; j++ ) {
				accumBuffer[ j ] += rgbBuffer[ j ];
			}
		}
		r_jitter.SetBool( false );

		for ( int i = 0; i < pixelCount * 3; i++ ) {
			rgbBuffer[ i ] = accumBuffer[ i ] / blends;
		}

		R_StaticFree( accumBuffer );
	}

	for ( int y = 0; y < height; y++ ) {
		const byte *srcRow = rgbBuffer + ( ( height - 1 - y ) * width ) * 3;
		byte *dstRow = rgbaOut + y * width * 4;
		for ( int x = 0; x < width; x++ ) {
			dstRow[ x * 4 + 0 ] = srcRow[ x * 3 + 0 ];
			dstRow[ x * 4 + 1 ] = srcRow[ x * 3 + 1 ];
			dstRow[ x * 4 + 2 ] = srcRow[ x * 3 + 2 ];
			dstRow[ x * 4 + 3 ] = 255;
		}
	}

	R_StaticFree( rgbBuffer );
}

/*
==================
R_DownsampleLevelShotAreaRGBA

Box-filters src into dst, weighting partially covered source texels by their overlap.
R_ResampleTexture only filters correctly down to half size, so a supersampled capture
reduced further than that would alias.
==================
*/
static void R_DownsampleLevelShotAreaRGBA( const byte *src, int srcWidth, int srcHeight, byte *dst, int dstWidth, int dstHeight ) {
	const float scaleX = static_cast<float>( srcWidth ) / static_cast<float>( dstWidth );
	const float scaleY = static_cast<float>( srcHeight ) / static_cast<float>( dstHeight );
	idTempArray<float> columns( dstWidth * srcHeight * 4 );

	for ( int y = 0; y < srcHeight; y++ ) {
		const byte *srcRow = src + y * srcWidth * 4;
		float *dstRow = columns.Ptr() + y * dstWidth * 4;
		for ( int x = 0; x < dstWidth; x++ ) {
			const float x0 = x * scaleX;
			const float x1 = x0 + scaleX;
			float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			for ( int sx = idMath::Ftoi( idMath::Floor( x0 ) ); sx < x1 && sx < srcWidth; sx++ ) {
				const float weight = Min( x1, static_cast<float>( sx + 1 ) ) - Max( x0, static_cast<float>( sx ) );
				if ( weight <= 0.0f ) {
					continue;
				}
				for ( int c = 0; c < 4; c++ ) {
					sum[c] += srcRow[ sx * 4 + c ] * weight;
				}
			}
			for ( int c = 0; c < 4; c++ ) {
				dstRow[ x * 4 + c ] = sum[c] / scaleX;
			}
		}
	}

	for ( int y = 0; y < dstHeight; y++ ) {
		const float y0 = y * scaleY;
		const float y1 = y0 + scaleY;
		for ( int x = 0; x < dstWidth; x++ ) {
			float sum[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			for ( int sy = idMath::Ftoi( idMath::Floor( y0 ) ); sy < y1 && sy < srcHeight; sy++ ) {
				const float weight = Min( y1, static_cast<float>( sy + 1 ) ) - Max( y0, static_cast<float>( sy ) );
				if ( weight <= 0.0f ) {
					continue;
				}
				const float *column = columns.Ptr() + ( sy * dstWidth + x ) * 4;
				for ( int c = 0; c < 4; c++ ) {
					sum[c] += column[c] * weight;
				}
			}
			byte *dstPixel = dst + ( y * dstWidth + x ) * 4;
			for ( int c = 0; c < 4; c++ ) {
				dstPixel[c] = static_cast<byte>( idMath::ClampInt( 0, 255, idMath::Ftoi( sum[c] / scaleY + 0.5f ) ) );
			}
		}
	}
}

static bool R_ResampleLevelShotTileRGBA( const byte *src, int srcWidth, int srcHeight, int tileSize, byte *dst ) {
	if ( srcHeight > tileSize && srcWidth >= tileSize ) {
		R_DownsampleLevelShotAreaRGBA( src, srcWidth, srcHeight, dst, tileSize, tileSize );
		return true;
	}

	byte *resampled = R_ResampleTexture( src, srcWidth, srcHeight, tileSize, tileSize );
	if ( resampled == NULL ) {
		return false;
	}

	memcpy( dst, resampled, tileSize * tileSize * 4 );
	R_StaticFree( resampled );
	return true;
}

// Pixels rendered around every region and then discarded, so screen-space
// passes such as SSAO see real neighbours where regions meet.
static const int LEVELSHOT_REGION_GUARD = 64;

/*
==================
R_CaptureLevelShotTileRGBA

Renders one 4:3 levelshot view, off-axis by the given shift in half-view units.
A view larger than the window is split into regions that each fit it; every
region is rendered as its own sub-frustum of the view and copied back pixel for
pixel. R_ReadTiledPixels' viewport-offset tiling cannot be used for that: the
scene render target and its post passes only ever see the first tile.
==================
*/
static void R_CaptureLevelShotTileRGBA( int width, int height, int blends, const renderView_t &sourceView,
	float projectionShiftX, float projectionShiftY, byte *rgbaOut ) {
	const bool previousDisableLevelshotEntityCulling = tr.disableLevelshotEntityCulling;
	tr_levelshotProjectionShiftActive = true;
	tr.disableLevelshotEntityCulling = true;
	// what a region's view-fitted passes (shadow cascades) fit instead of the region
	tr_levelshotTileShiftX = projectionShiftX;
	tr_levelshotTileShiftY = projectionShiftY;

	const int guard = LEVELSHOT_REGION_GUARD;
	if ( width <= glConfig.vidWidth && height <= glConfig.vidHeight ) {
		tr_levelshotProjectionShiftX = projectionShiftX;
		tr_levelshotProjectionShiftY = projectionShiftY;
		renderView_t captureView = sourceView;
		R_CaptureTiledPixelsRGBA( width, height, blends, &captureView, rgbaOut );
	} else {
		const int maxRegionWidth = Max( 16, glConfig.vidWidth - 2 * guard );
		const int maxRegionHeight = Max( 16, glConfig.vidHeight - 2 * guard );
		const int columns = ( width + maxRegionWidth - 1 ) / maxRegionWidth;
		const int rows = ( height + maxRegionHeight - 1 ) / maxRegionHeight;
		const float tanX = idMath::Tan( DEG2RAD( sourceView.fov_x * 0.5f ) );
		const float tanY = idMath::Tan( DEG2RAD( sourceView.fov_y * 0.5f ) );

		for ( int row = 0; row < rows; row++ ) {
			// rows run top-down, like the RGBA the capture returns
			const int y0 = row * height / rows;
			const int y1 = ( row + 1 ) * height / rows;
			for ( int column = 0; column < columns; column++ ) {
				const int x0 = column * width / columns;
				const int x1 = ( column + 1 ) * width / columns;
				const int regionX = x0 - guard;
				const int regionY = y0 - guard;
				const int regionWidth = x1 - x0 + 2 * guard;
				const int regionHeight = y1 - y0 + 2 * guard;

				// Region extents in units of the whole view's half-extents, up positive.
				const float left = projectionShiftX - 1.0f + 2.0f * regionX / width;
				const float right = projectionShiftX - 1.0f + 2.0f * ( regionX + regionWidth ) / width;
				const float top = projectionShiftY + 1.0f - 2.0f * regionY / height;
				const float bottom = projectionShiftY + 1.0f - 2.0f * ( regionY + regionHeight ) / height;
				const float halfX = 0.5f * ( right - left );
				const float halfY = 0.5f * ( top - bottom );

				renderView_t regionView = sourceView;
				regionView.fov_x = RAD2DEG( 2.0f * idMath::ATan( halfX * tanX ) );
				regionView.fov_y = RAD2DEG( 2.0f * idMath::ATan( halfY * tanY ) );
				tr_levelshotProjectionShiftX = 0.5f * ( left + right ) / halfX;
				tr_levelshotProjectionShiftY = 0.5f * ( top + bottom ) / halfY;
				tr_levelshotRegionScaleX = halfX;
				tr_levelshotRegionScaleY = halfY;

				idTempArray<byte> region( regionWidth * regionHeight * 4 );
				R_CaptureTiledPixelsRGBA( regionWidth, regionHeight, blends, &regionView, region.Ptr() );
				for ( int y = y0; y < y1; y++ ) {
					memcpy( rgbaOut + ( y * width + x0 ) * 4,
						region.Ptr() + ( ( y - regionY ) * regionWidth + guard ) * 4, ( x1 - x0 ) * 4 );
				}
			}
		}
	}

	tr.disableLevelshotEntityCulling = previousDisableLevelshotEntityCulling;
	tr_levelshotProjectionShiftActive = false;
	tr_levelshotProjectionShiftX = 0.0f;
	tr_levelshotProjectionShiftY = 0.0f;
	tr_levelshotRegionScaleX = 1.0f;
	tr_levelshotRegionScaleY = 1.0f;
	tr_levelshotTileShiftX = 0.0f;
	tr_levelshotTileShiftY = 0.0f;
}

/*
==================
R_LevelShotApplyCamera

Points a copy of the player view at an explicit camera. The view keeps its viewID, time
and shader parms, so the player's own body and view weapon stay suppressed and animated
materials match the frame the command ran on.
==================
*/
static void R_LevelShotApplyCamera( renderView_t &view, const idVec3 &origin, const idAngles &angles, float fovX, float aspect ) {
	view.vieworg = origin;
	view.viewaxis = angles.ToMat3();
	view.fov_x = fovX;
	view.fov_y = RAD2DEG( 2.0f * idMath::ATan( idMath::Tan( DEG2RAD( fovX * 0.5f ) ) / aspect ) );
}

static bool R_ParseLevelShotCamera( const idCmdArgs &args, int firstArg, idVec3 &origin, idAngles &angles, float &fovX ) {
	float values[7];
	const int count = Min( 7, args.Argc() - firstArg );
	if ( count < 6 ) {
		return false;
	}

	values[6] = 90.0f;
	for ( int i = 0; i < count; i++ ) {
		const char *token = args.Argv( firstArg + i );
		char *end = NULL;
		values[i] = static_cast<float>( strtod( token, &end ) );
		// FLOAT_IS_NAN matches an all-ones exponent, so it rejects infinities too.
		if ( end == token || *end != '\0' || FLOAT_IS_NAN( values[i] ) ) {
			return false;
		}
	}
	if ( values[6] <= 1.0f || values[6] >= 179.0f ) {
		return false;
	}

	origin.Set( values[0], values[1], values[2] );
	angles.Set( values[3], values[4], values[5] );
	fovX = values[6];
	return true;
}

static void R_LevelShotNormalizeFovToAspect( const renderView_t &sourceView, float currentAspect, float targetAspect, float &fovX, float &fovY ) {
	const float aspectEpsilon = 0.0001f;

	fovX = sourceView.fov_x;
	fovY = sourceView.fov_y;

	if ( currentAspect > targetAspect + aspectEpsilon ) {
		fovX = RAD2DEG( 2.0f * idMath::ATan( idMath::Tan( DEG2RAD( sourceView.fov_y * 0.5f ) ) * targetAspect ) );
	} else if ( currentAspect + aspectEpsilon < targetAspect ) {
		fovY = RAD2DEG( 2.0f * idMath::ATan( idMath::Tan( DEG2RAD( sourceView.fov_x * 0.5f ) ) / targetAspect ) );
	}
}

static void R_NormalizeLevelShotMapDeclPath( const char *mapPath, idStr &normalizedPath ) {
	normalizedPath = ( mapPath != NULL ) ? mapPath : "";
	normalizedPath.BackSlashesToSlashes();
	normalizedPath.Strip( ' ' );
	normalizedPath.Strip( '\t' );
	normalizedPath.StripTrailingWhitespace();
	normalizedPath.StripQuotes();
	normalizedPath.StripFileExtension();

	if ( !idStr::Icmpn( normalizedPath.c_str(), "maps/", 5 ) ) {
		normalizedPath = normalizedPath.c_str() + 5;
	}
}

static void R_NormalizeLevelShotEntityFilterToken( const char *entityFilter, idStr &normalizedFilter ) {
	normalizedFilter = ( entityFilter != NULL ) ? entityFilter : "";
	normalizedFilter.Strip( ' ' );
	normalizedFilter.Strip( '\t' );
	normalizedFilter.StripTrailingWhitespace();
	normalizedFilter.StripQuotes();
}

static bool R_IsLevelShotMapFilterWhitespace( const char ch ) {
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static void R_NormalizeLevelShotMapPathAndEntityFilter( const char *mapPath, const char *entityFilter, idStr &normalizedMapPath, idStr &normalizedEntityFilter ) {
	idStr mapToken = ( mapPath != NULL ) ? mapPath : "";
	mapToken.BackSlashesToSlashes();
	mapToken.Strip( ' ' );
	mapToken.Strip( '\t' );
	mapToken.StripTrailingWhitespace();
	mapToken.StripQuotes();

	R_NormalizeLevelShotEntityFilterToken( entityFilter, normalizedEntityFilter );

	int split = -1;
	for ( int i = mapToken.Length() - 1; i >= 0; --i ) {
		if ( R_IsLevelShotMapFilterWhitespace( mapToken[ i ] ) ) {
			split = i;
			break;
		}
	}

	if ( split > 0 ) {
		idStr mapPart = mapToken.Left( split );
		idStr filterPart = mapToken.Right( mapToken.Length() - split - 1 );
		idStr normalizedFilterPart;
		mapPart.Strip( ' ' );
		mapPart.Strip( '\t' );
		mapPart.StripTrailingWhitespace();
		mapPart.StripQuotes();
		R_NormalizeLevelShotEntityFilterToken( filterPart.c_str(), normalizedFilterPart );

		if ( mapPart.Length() > 0 && normalizedFilterPart.Length() > 0 ) {
			mapToken = mapPart;
			if ( normalizedEntityFilter.Length() == 0 ) {
				normalizedEntityFilter = normalizedFilterPart;
			}
		}
	}

	R_NormalizeLevelShotMapDeclPath( mapToken.c_str(), normalizedMapPath );
}

static bool R_GetLevelShotMapDeclForNormalizedPath( const idStr &normalizedPath, idDict &outMapDecl ) {
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	const idDecl *mapDecl = declManager->FindType( DECL_MAPDEF, normalizedPath.c_str(), false );
	const idDeclEntityDef *mapDef = static_cast<const idDeclEntityDef *>( mapDecl );
	if ( mapDef != NULL ) {
		outMapDecl = mapDef->dict;
		outMapDecl.Set( "path", mapDef->GetName() );
		return true;
	}

	const int numMaps = fileSystem->GetNumMaps();
	for ( int i = 0; i < numMaps; ++i ) {
		const idDict *candidate = fileSystem->GetMapDecl( i );
		if ( candidate == NULL ) {
			continue;
		}

		idStr candidatePath;
		R_NormalizeLevelShotMapDeclPath( candidate->GetString( "path" ), candidatePath );
		if ( candidatePath.IsEmpty() ) {
			continue;
		}

		if ( !fileSystem->FilenameCompare( normalizedPath.c_str(), candidatePath.c_str() ) ) {
			outMapDecl = *candidate;
			return true;
		}
	}

	return false;
}

static bool R_GetLevelShotMapDecl( const char *mapPath, const char *entityFilter, idDict &outMapDecl ) {
	outMapDecl.Clear();

	idStr normalizedPath;
	idStr normalizedEntityFilter;
	R_NormalizeLevelShotMapPathAndEntityFilter( mapPath, entityFilter, normalizedPath, normalizedEntityFilter );
	if ( normalizedPath.IsEmpty() ) {
		return false;
	}

	if ( normalizedEntityFilter.Length() > 0 ) {
		idStr filteredPath = normalizedPath;
		filteredPath += "_";
		filteredPath += normalizedEntityFilter;
		filteredPath.Strip( ' ' );
		filteredPath.Strip( '\t' );
		filteredPath.StripTrailingWhitespace();
		filteredPath.StripQuotes();
		filteredPath.BackSlashesToSlashes();
		filteredPath.Replace( " ", "_" );
		if ( R_GetLevelShotMapDeclForNormalizedPath( filteredPath, outMapDecl ) ) {
			return true;
		}
	}

	if ( R_GetLevelShotMapDeclForNormalizedPath( normalizedPath, outMapDecl ) ) {
		return true;
	}

	if ( normalizedEntityFilter.Length() == 0 ) {
		idStr firstSegmentPath = normalizedPath;
		firstSegmentPath += "_first";
		if ( R_GetLevelShotMapDeclForNormalizedPath( firstSegmentPath, outMapDecl ) ) {
			return true;
		}
	}

	return false;
}

static bool R_GetDefaultLevelShotBaseName( idStr &baseName ) {
	idStr mapPath;

	if ( tr.primaryWorld != NULL && tr.primaryWorld->mapName.Length() > 0 && tr.primaryWorld->mapName != "<FREED>" ) {
		mapPath = tr.primaryWorld->mapName;
	} else {
		mapPath = cvarSystem->GetCVarString( "si_map" );
	}

	if ( mapPath.Length() <= 0 ) {
		return false;
	}

	idDict mapDeclDict;
	const char *entityFilter = cvarSystem->GetCVarString( "si_entityFilter" );
	if ( R_GetLevelShotMapDecl( mapPath.c_str(), entityFilter, mapDeclDict ) ) {
		const char *loadImage = mapDeclDict.GetString( "loadimage", "" );
		if ( loadImage[0] != '\0' ) {
			// Match the mapDef loadscreen name, including split-map variants such as _first/_second.
			baseName = loadImage;
			baseName.BackSlashesToSlashes();
			baseName.StripFileExtension();
			return true;
		}
	}

	idStr mapName = mapPath;
	mapName.StripPath();
	mapName.StripFileExtension();
	if ( mapName.Length() <= 0 ) {
		return false;
	}

	baseName = va( "gfx/guis/loadscreens/%s", mapName.c_str() );
	return true;
}

static void R_NormalizeLevelShotBaseName( idStr &baseName ) {
	if ( baseName.Length() <= 0 ) {
		if ( R_GetDefaultLevelShotBaseName( baseName ) ) {
			return;
		}

		static int lastLevelshotNumber = 0;
		R_ScreenshotFilename( lastLevelshotNumber, "screenshots/levelshot", baseName );
		baseName.StripFileExtension();
		return;
	}

	if ( baseName.Find( "/", false ) < 0 && baseName.Find( ":", false ) < 0 ) {
		baseName = va( "gfx/guis/loadscreens/%s", baseName.c_str() );
	}
}

static void R_WriteLevelShotTile( const idStr &baseName, const char *suffix, const byte *rgba, int tileSize ) {
	idStr tgaName = baseName;
	tgaName += suffix;
	tgaName += ".tga";
	R_WriteTGA( tgaName.c_str(), rgba, tileSize, tileSize );

	idStr ddsName = baseName;
	ddsName += suffix;
	ddsName += ".dds";
	R_WriteDDS( ddsName.c_str(), rgba, tileSize, tileSize );
}

static void R_WriteLevelShotPose( const idStr &baseName, const renderView_t &view ) {
	idStr txtName = baseName;
	float pose[6];
	idAngles angles;

	txtName.SetFileExtension( ".txt" );
	idFile *poseFile = fileSystem->OpenFileWrite( txtName );
	if ( poseFile == NULL ) {
		return;
	}

	angles = view.viewaxis.ToAngles();
	pose[0] = view.vieworg.x;
	pose[1] = view.vieworg.y;
	pose[2] = view.vieworg.z;
	pose[3] = angles.pitch;
	pose[4] = angles.yaw;
	pose[5] = angles.roll;
	poseFile->WriteFloatString( "%.6f %.6f %.6f %.6f %.6f %.6f\n", pose[0], pose[1], pose[2], pose[3], pose[4], pose[5] );
	fileSystem->CloseFile( poseFile );
}

void R_LevelShot_f( const idCmdArgs &args ) {
	idStr baseName;
	int size = 512;
	idVec3 cameraOrigin;
	idAngles cameraAngles;
	float cameraFovX = 90.0f;
	const bool explicitCamera = args.Argc() >= 8;

	if ( args.Argc() > 9 || ( args.Argc() > 2 && !explicitCamera ) ) {
		common->Printf( "usage: levelshot\n       levelshot <size>\n       levelshot <size> <x> <y> <z> <pitch> <yaw> <roll> [fovX]\n" );
		return;
	}
	if ( args.Argc() >= 2 ) {
		size = atoi( args.Argv( 1 ) );
	}
	if ( explicitCamera && !R_ParseLevelShotCamera( args, 2, cameraOrigin, cameraAngles, cameraFovX ) ) {
		common->Printf( "levelshot: the camera needs six finite numbers and an optional fovX between 1 and 179\n" );
		return;
	}

	R_NormalizeLevelShotBaseName( baseName );
	if ( size < 1 ) {
		size = 1;
	}
	const int blends = 1;

	if ( !tr.primaryView || !tr.primaryWorld ) {
		common->Printf( "No primary view.\n" );
		return;
	}

	const int rawTileHeight = Max( size, idMath::Ftoi( size * r_levelshotSupersample.GetFloat() + 0.5f ) );
	const float tileAspect = static_cast<float>( SCREEN_WIDTH ) / static_cast<float>( SCREEN_HEIGHT );
	const int rawTileWidth = Max( 1, idMath::Ftoi( rawTileHeight * tileAspect + 0.5f ) );

	renderView_t baseRef = tr.primaryView->renderView;
	if ( explicitCamera ) {
		R_LevelShotApplyCamera( baseRef, cameraOrigin, cameraAngles, cameraFovX, tileAspect );
	} else {
		float currentAspect = tileAspect;
		if ( glConfig.vidWidth > 0 && glConfig.vidHeight > 0 ) {
			currentAspect = static_cast<float>( glConfig.vidWidth ) / static_cast<float>( glConfig.vidHeight );
		}
		R_LevelShotNormalizeFovToAspect( tr.primaryView->renderView, currentAspect, tileAspect, baseRef.fov_x, baseRef.fov_y );
	}
	baseRef.x = 0;
	baseRef.y = 0;
	baseRef.width = SCREEN_WIDTH;
	baseRef.height = SCREEN_HEIGHT;

	idTempArray<byte> centerRawTile( rawTileWidth * rawTileHeight * 4 );
	idTempArray<byte> leftRawTile( rawTileWidth * rawTileHeight * 4 );
	idTempArray<byte> rightRawTile( rawTileWidth * rawTileHeight * 4 );
	idTempArray<byte> topRawTile( rawTileWidth * rawTileHeight * 4 );
	idTempArray<byte> bottomRawTile( rawTileWidth * rawTileHeight * 4 );
	idTempArray<byte> centerTile( size * size * 4 );
	idTempArray<byte> leftTile( size * size * 4 );
	idTempArray<byte> rightTile( size * size * 4 );
	idTempArray<byte> topTile( size * size * 4 );
	idTempArray<byte> bottomTile( size * size * 4 );

	console->Close();

	const bool previousSuppressLevelshotViewModels = tr.suppressLevelshotViewModels;
	tr.suppressLevelshotViewModels = true;

	// Capture each tile directly as an off-axis 4:3 view. This avoids depending on
	// oversized stitched strips, which are fragile on some drivers/window systems.
	R_CaptureLevelShotTileRGBA( rawTileWidth, rawTileHeight, blends, baseRef, 0.0f, 0.0f, centerRawTile.Ptr() );
	R_CaptureLevelShotTileRGBA( rawTileWidth, rawTileHeight, blends, baseRef, -2.0f, 0.0f, leftRawTile.Ptr() );
	R_CaptureLevelShotTileRGBA( rawTileWidth, rawTileHeight, blends, baseRef, 2.0f, 0.0f, rightRawTile.Ptr() );
	R_CaptureLevelShotTileRGBA( rawTileWidth, rawTileHeight, blends, baseRef, 0.0f, 2.0f, topRawTile.Ptr() );
	R_CaptureLevelShotTileRGBA( rawTileWidth, rawTileHeight, blends, baseRef, 0.0f, -2.0f, bottomRawTile.Ptr() );

	tr.suppressLevelshotViewModels = previousSuppressLevelshotViewModels;

	if ( !R_ResampleLevelShotTileRGBA( leftRawTile.Ptr(), rawTileWidth, rawTileHeight, size, leftTile.Ptr() ) ||
		!R_ResampleLevelShotTileRGBA( centerRawTile.Ptr(), rawTileWidth, rawTileHeight, size, centerTile.Ptr() ) ||
		!R_ResampleLevelShotTileRGBA( rightRawTile.Ptr(), rawTileWidth, rawTileHeight, size, rightTile.Ptr() ) ||
		!R_ResampleLevelShotTileRGBA( topRawTile.Ptr(), rawTileWidth, rawTileHeight, size, topTile.Ptr() ) ||
		!R_ResampleLevelShotTileRGBA( bottomRawTile.Ptr(), rawTileWidth, rawTileHeight, size, bottomTile.Ptr() ) ) {
		tr.suppressLevelshotViewModels = previousSuppressLevelshotViewModels;
		common->Warning( "levelshot: failed to resample one or more tiles" );
		return;
	}

	R_WriteLevelShotTile( baseName, "", centerTile.Ptr(), size );
	R_WriteLevelShotTile( baseName, "_left", leftTile.Ptr(), size );
	R_WriteLevelShotTile( baseName, "_right", rightTile.Ptr(), size );
	R_WriteLevelShotTile( baseName, "_top", topTile.Ptr(), size );
	R_WriteLevelShotTile( baseName, "_bottom", bottomTile.Ptr(), size );
	R_WriteLevelShotPose( baseName, baseRef );

	common->Printf( "Wrote %s(.tga/.dds) and _left/_right/_top/_bottom tiles from %dx%d 4:3 source captures\n",
		baseName.c_str(), rawTileWidth, rawTileHeight );
}

static bool R_RenderLevelShotProbe( const idCmdArgs &probe ) {
	const char *outputName = probe.Argv( 0 );
	const int width = atoi( probe.Argv( 1 ) );
	const int height = atoi( probe.Argv( 2 ) );
	const bool currentView = idStr::Icmp( probe.Argv( 3 ), "current" ) == 0;
	const int cameraArgs = currentView ? 4 : 10;
	const bool wantDepth = probe.Argc() == cameraArgs + 1 && idStr::Icmp( probe.Argv( cameraArgs ), "depth" ) == 0;

	if ( outputName[0] == '\0' || ( probe.Argc() != cameraArgs && !wantDepth ) ) {
		common->Warning( "levelshotProbe: malformed probe '%s'", probe.Args() );
		return false;
	}
	if ( width < 16 || height < 16 || width > 8192 || height > 8192 ) {
		common->Warning( "levelshotProbe: bad probe size %dx%d for '%s'", width, height, outputName );
		return false;
	}

	const float aspect = static_cast<float>( width ) / static_cast<float>( height );
	renderView_t ref = tr.primaryView->renderView;
	if ( currentView ) {
		float windowAspect = aspect;
		if ( glConfig.vidWidth > 0 && glConfig.vidHeight > 0 ) {
			windowAspect = static_cast<float>( glConfig.vidWidth ) / static_cast<float>( glConfig.vidHeight );
		}
		R_LevelShotNormalizeFovToAspect( tr.primaryView->renderView, windowAspect, aspect, ref.fov_x, ref.fov_y );
	} else {
		idVec3 origin;
		idAngles angles;
		float fovX;
		if ( !R_ParseLevelShotCamera( probe, 3, origin, angles, fovX ) ) {
			common->Warning( "levelshotProbe: bad camera for '%s'", outputName );
			return false;
		}
		R_LevelShotApplyCamera( ref, origin, angles, fovX, aspect );
	}
	ref.x = 0;
	ref.y = 0;
	ref.width = SCREEN_WIDTH;
	ref.height = SCREEN_HEIGHT;

	// Depth comes from one backend pass, so the probe must fit the window untiled.
	const bool canReadDepth = width <= glConfig.vidWidth && height <= glConfig.vidHeight;
	if ( wantDepth && !canReadDepth ) {
		common->Warning( "levelshotProbe: '%s' is larger than the %dx%d window; skipping its depth", outputName, glConfig.vidWidth, glConfig.vidHeight );
	}
	idTempArray<float> depth( ( wantDepth && canReadDepth ) ? width * height : 1 );
	if ( wantDepth && canReadDepth ) {
		tr_levelshotDepthCapture.linearDepth = depth.Ptr();
		tr_levelshotDepthCapture.width = width;
		tr_levelshotDepthCapture.height = height;
		tr_levelshotDepthCapture.captured = false;
	}

	idTempArray<byte> rgba( width * height * 4 );
	R_CaptureTiledPixelsRGBA( width, height, 1, &ref, rgba.Ptr() );

	const bool depthCaptured = tr_levelshotDepthCapture.linearDepth != NULL && tr_levelshotDepthCapture.captured;
	tr_levelshotDepthCapture.linearDepth = NULL;
	tr_levelshotDepthCapture.captured = false;

	R_WriteTGA( va( "%s.tga", outputName ), rgba.Ptr(), width, height );
	if ( depthCaptured ) {
		fileSystem->WriteFile( va( "%s.depth", outputName ), depth.Ptr(), width * height * sizeof( float ) );
	} else if ( wantDepth && canReadDepth ) {
		common->Warning( "levelshotProbe: no depth was captured for '%s'", outputName );
	}

	const idAngles viewAngles = ref.viewaxis.ToAngles();
	idStr pose = va( "%.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %d %d %d %d\n",
		ref.vieworg.x, ref.vieworg.y, ref.vieworg.z, viewAngles.pitch, viewAngles.yaw, viewAngles.roll,
		ref.fov_x, ref.fov_y, width, height, ref.time, depthCaptured ? 1 : 0 );
	fileSystem->WriteFile( va( "%s.pose", outputName ), pose.c_str(), pose.Length() );
	return true;
}

/*
==================
R_LevelShotProbe_f

levelshotProbe <requestFile>

Renders camera probes for tools that search for a levelshot pose, without moving the
player or touching game state. Each line of the request file (relative to fs_savepath) is

	<output> <width> <height> <x> <y> <z> <pitch> <yaw> <roll> <fovX> [depth]
	<output> <width> <height> current [depth]

"current" renders the view the game last drew (a cinematic camera, say) with its fov fitted
to the probe's aspect. Every probe writes <output>.tga and <output>.pose ("x y z pitch yaw
roll fovX fovY width height time depthWritten"); "depth" adds <output>.depth, float32
distances along the view axis, top row first, -1 where nothing was drawn. A line that
starts with "levelshot" runs that command, so a driver can stage a scene and then take the
five-tile capture exactly once. All lines in a request share one frame's time; a first line
"after <time>" holds the whole request until the view's time (the .pose time) reaches it.
The request file is deleted once every line is handled, which is the completion signal for
a driver that polls this command.
==================
*/
static void R_LevelShotProbe_f( const idCmdArgs &args ) {
	if ( args.Argc() != 2 ) {
		common->Printf( "usage: levelshotProbe <requestFile>\n" );
		return;
	}

	const idStr requestName = args.Argv( 1 );
	// Open the OS path directly: a pure server hides loose savepath files from the search paths.
	idFile *requestFile = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( requestName.c_str(), "fs_savepath" ) );
	if ( requestFile == NULL ) {
		return;
	}
	if ( !tr.primaryView || !tr.primaryWorld ) {
		// Leave the request queued until the world is drawing.
		fileSystem->CloseFile( requestFile );
		return;
	}

	idStr request;
	const int length = requestFile->Length();
	if ( length > 0 ) {
		idTempArray<char> text( length + 1 );
		const int read = requestFile->Read( text.Ptr(), length );
		text[ Max( 0, read ) ] = '\0';
		request = text.Ptr();
	}
	fileSystem->CloseFile( requestFile );

	// A request that opens with "after <time>" stays queued until the primary view's clock
	// reaches that time, so a capture lands on a chosen game time (a spinning pickup at a
	// given angle, say) without the requester having to race the frame loop.
	idCmdArgs gate;
	const int gateEnd = request.Find( '\n' );
	gate.TokenizeString( request.Left( gateEnd < 0 ? request.Length() : gateEnd ).c_str(), false );
	const bool gated = gate.Argc() == 2 && !idStr::Icmp( gate.Argv( 0 ), "after" );
	if ( gated && tr.primaryView->renderView.time < atoi( gate.Argv( 1 ) ) ) {
		return;
	}

	console->Close();
	const bool previousSuppressLevelshotViewModels = tr.suppressLevelshotViewModels;
	tr.suppressLevelshotViewModels = true;

	int rendered = 0;
	int rejected = 0;
	int lineStart = gated ? ( gateEnd < 0 ? request.Length() : gateEnd + 1 ) : 0;
	while ( lineStart < request.Length() ) {
		int lineEnd = request.Find( '\n', lineStart );
		if ( lineEnd < 0 ) {
			lineEnd = request.Length();
		}
		const idStr line = request.Mid( lineStart, lineEnd - lineStart );
		lineStart = lineEnd + 1;

		idCmdArgs probe;
		probe.TokenizeString( line.c_str(), false );
		if ( probe.Argc() == 0 ) {
			continue;
		}
		if ( !idStr::Icmp( probe.Argv( 0 ), "levelshot" ) ) {
			// A queued five-tile capture, taken once a staged scene is in place.
			R_LevelShot_f( probe );
			rendered++;
			continue;
		}
		if ( probe.Argc() < 4 || !R_RenderLevelShotProbe( probe ) ) {
			rejected++;
			continue;
		}
		rendered++;
	}

	tr.suppressLevelshotViewModels = previousSuppressLevelshotViewModels;
	fileSystem->RemoveFile( requestName.c_str() );
	common->Printf( "levelshotProbe: rendered %d probe(s) from %s, rejected %d\n", rendered, requestName.c_str(), rejected );
}

/*
================== 
R_BlendedScreenShot

screenshot
screenshot [filename]
screenshot [width] [height]
screenshot [width] [height] [samples]
screenshot image <imageName> screenshots/<name>.tga|.png|.jpg
==================

Automatically named shots use r_screenshotFormat; an explicit filename picks
the format by its extension (.png writes PNG, .jpg/.jpeg writes JPEG, anything
else TGA).
*/ 
#define	MAX_BLENDS	256	// to keep the accumulation in shorts
void R_ScreenShot_f( const idCmdArgs &args ) {
	static int lastNumber = 0;
	idStr checkname;
	if ( args.Argc() >= 2 && !idStr::Icmp( args.Argv( 1 ), "image" ) ) {
		if ( args.Argc() != 4 ) {
			common->Printf( "usage: screenshot image <imageName> screenshots/<name>.tga|.png|.jpg\n" );
			return;
		}
		idStr path( args.Argv( 3 ) );
		if ( path.Icmpn( "screenshots/", 12 ) != 0 || path.Find( ".." ) >= 0
				|| path.Find( ':' ) >= 0 || path.Find( '\\' ) >= 0
				|| ( !path.CheckExtension( ".tga" ) && !path.CheckExtension( ".png" )
					&& !path.CheckExtension( ".jpg" ) && !path.CheckExtension( ".jpeg" ) ) ) {
			common->Printf( "screenshot image: use screenshots/<name>.tga, .png or .jpg\n" );
			return;
		}
		idImage *image = globalImages->GetImage( args.Argv( 2 ) );
		if ( image == NULL || image->IsDefaulted() ) {
			common->Printf( "screenshot image: image '%s' is unavailable\n", args.Argv( 2 ) );
			return;
		}
		idList<byte> pixels;
		if ( !image->ReadPixelsRGBA8( pixels ) ) {
			common->Printf( "screenshot image: readback requires a loaded single-sample RGBA8 or RGBA16F 2D image up to 8192x8192\n" );
			return;
		}
		const int width = image->GetUploadWidth(), height = image->GetUploadHeight();
		if ( pixels.Num() != width * height * 4
				|| !R_WriteImageFile( path.c_str(), pixels.Ptr(), width, height, true ) ) {
			common->Printf( "screenshot image: write failed\n" );
			return;
		}
		common->Printf( "Wrote %s (image %s, %dx%d RGBA8)\n", path.c_str(), image->GetName(), width, height );
		return;
	}
	if ( args.Argc() >= 2 && !idStr::Icmp( args.Argv( 1 ), "linear" ) ) {
		if ( args.Argc() != 3 ) {
			common->Printf( "usage: screenshot linear screenshots/<name>.pfm\n" );
		} else {
			R_ModernGLExecutor_LinearScreenshot( args.Argv( 2 ) );
		}
		return;
	}

	int width = glConfig.vidWidth;
	int height = glConfig.vidHeight;
	int	blends = 0;
	bool interactiveTarget = false;

	switch ( args.Argc() ) {
	case 1:
		width = glConfig.vidWidth;
		height = glConfig.vidHeight;
		blends = 1;
		interactiveTarget = true;
		break;
	case 2:
		width = glConfig.vidWidth;
		height = glConfig.vidHeight;
		blends = 1;
		checkname = args.Argv( 1 );
		break;
	case 3:
		width = atoi( args.Argv( 1 ) );
		height = atoi( args.Argv( 2 ) );
		blends = 1;
		interactiveTarget = true;
		break;
	case 4:
		if ( !idStr::IsNumeric( args.Argv( 1 ) ) ) {
			// openQ4 MP-22: screenshot <filename> <width> <height>, as a demo's thumbnail is taken
			checkname = args.Argv( 1 );
			width = atoi( args.Argv( 2 ) );
			height = atoi( args.Argv( 3 ) );
			blends = 1;
			break;
		}
		width = atoi( args.Argv( 1 ) );
		height = atoi( args.Argv( 2 ) );
		blends = atoi( args.Argv( 3 ) );
		if ( blends < 1 ) {
			blends = 1;
		}
		if ( blends > MAX_BLENDS ) {
			blends = MAX_BLENDS;
		}
		interactiveTarget = true;
		break;
	default:
		common->Printf( "usage: screenshot\n       screenshot <filename>\n       screenshot <width> <height>\n       screenshot <width> <height> <blends>\n       screenshot <filename> <width> <height>\n" );
		return;
	}

	if ( width < 1 || height < 1 || width > 16384 || height > 16384 ) {
		common->Printf( "screenshot: bad dimensions %i x %i\n", width, height );
		return;
	}

	struct ScopedInteractiveContext {
		~ScopedInteractiveContext() {
			r_screenshotExplicitOSPath = false;
			r_screenshotNotifyOnSuccess = false;
			r_screenshotNotifyOSPath.Clear();
			r_screenshotNotifyDisplayName.Clear();
			r_screenshotActualWrittenPath.Clear();
		}
	} interactiveScope;

	if ( interactiveTarget ) {
		char targetPath[4096] = "";
		char osPath[4096] = "";
		char displayName[256] = "";
		bool isOSPath = false;
		if ( R_RendererModule_ResolveInteractiveScreenshotTarget(
				R_ScreenshotExtension(),
				targetPath, static_cast<int>( sizeof( targetPath ) ),
				osPath, static_cast<int>( sizeof( osPath ) ),
				displayName, static_cast<int>( sizeof( displayName ) ),
				&isOSPath ) && targetPath[0] != '\0' ) {
			checkname = targetPath;
			r_screenshotExplicitOSPath = isOSPath;
			r_screenshotNotifyOnSuccess = true;
			r_screenshotNotifyOSPath = osPath;
			r_screenshotNotifyDisplayName = displayName;
		} else {
			R_ScreenshotFilename( lastNumber, "screenshots/shot", checkname, R_ScreenshotExtension() );
		}
	}
	r_screenshotActualWrittenPath = checkname;

	// put the console away
	if ( !r_screenshotConsole.GetBool() ) {
		console->Close();
	}

	tr.TakeScreenshot( width, height, checkname, blends, NULL );
	if ( r_screenshotCaptureFailed ) {
		return;
	}

	common->Printf( "Wrote %s\n", r_screenshotActualWrittenPath.c_str() );
}

/*
===============
R_StencilShot
Save out a screenshot showing the stencil buffer expanded by 16x range
===============
*/
void R_StencilShot( void ) {
	byte		*buffer;
	int			i, c;

	int	width = tr.GetScreenWidth();
	int	height = tr.GetScreenHeight();

	int	pix = width * height;

	c = pix * 3 + 18;
	buffer = (byte *)Mem_Alloc(c);
	memset (buffer, 0, 18);

	byte *byteBuffer = (byte *)Mem_Alloc(pix);

	glReadPixels( 0, 0, width, height, GL_STENCIL_INDEX , GL_UNSIGNED_BYTE, byteBuffer ); 

	for ( i = 0 ; i < pix ; i++ ) {
		buffer[18+i*3] =
		buffer[18+i*3+1] =
			//		buffer[18+i*3+2] = ( byteBuffer[i] & 15 ) * 16;
		buffer[18+i*3+2] = byteBuffer[i];
	}

	// fill in the header (this is vertically flipped, which glReadPixels emits)
	buffer[2] = 2;		// uncompressed type
	buffer[12] = width & 255;
	buffer[13] = width >> 8;
	buffer[14] = height & 255;
	buffer[15] = height >> 8;
	buffer[16] = 24;	// pixel size

	fileSystem->WriteFile( "screenshots/stencilShot.tga", buffer, c, "fs_savepath" );

	Mem_Free( buffer );
	Mem_Free( byteBuffer );	
}

/*
==================
R_SetNativeCubeAxes

View axes of the six faces of a native cube map (_px, _nx, _py, _ny, _pz,
_nz), each in the orientation cubeMap loads it.
==================
*/
static void R_SetNativeCubeAxes( idMat3 axis[6] ) {
	memset( axis, 0, sizeof( idMat3 ) * 6 );
	axis[0][0][0] = 1;
	axis[0][1][2] = 1;
	axis[0][2][1] = 1;

	axis[1][0][0] = -1;
	axis[1][1][2] = -1;
	axis[1][2][1] = 1;

	axis[2][0][1] = 1;
	axis[2][1][0] = -1;
	axis[2][2][2] = -1;

	axis[3][0][1] = -1;
	axis[3][1][0] = -1;
	axis[3][2][2] = 1;

	axis[4][0][2] = 1;
	axis[4][1][0] = -1;
	axis[4][2][1] = 1;

	axis[5][0][2] = -1;
	axis[5][1][0] = 1;
	axis[5][2][1] = 1;
}

/*
==================
R_EnvShot_f

envshot <basename>

Saves out env/<basename>_ft.tga, etc
==================
*/
void R_EnvShot_f( const idCmdArgs &args ) {
	idStr		fullname;
	const char	*baseName;
	int			i;
	idMat3		axis[6];
	renderView_t	ref;
	viewDef_t	primary;
	int			blends;
	const char	*extensions[6] =  { "_px.tga", "_nx.tga", "_py.tga", "_ny.tga", 
		"_pz.tga", "_nz.tga" };
	int			size;

	if ( args.Argc() != 2 && args.Argc() != 3 && args.Argc() != 4 ) {
		common->Printf( "USAGE: envshot <basename> [size] [blends]\n" );
		return;
	}
	baseName = args.Argv( 1 );

	blends = 1;
	if ( args.Argc() == 4 ) {
		size = atoi( args.Argv( 2 ) );
		blends = atoi( args.Argv( 3 ) );
	} else if ( args.Argc() == 3 ) {
		size = atoi( args.Argv( 2 ) );
		blends = 1;
	} else {
		size = 256;
		blends = 1;
	}

	if ( size < 1 || size > 16384 ) {
		common->Printf( "envshot: bad size %i\n", size );
		return;
	}

	// same clamp as R_ScreenShot_f: keeps the short accumulator in
	// idRenderSystemLocal::TakeScreenshot from overflowing
	if ( blends < 1 ) {
		blends = 1;
	} else if ( blends > MAX_BLENDS ) {
		blends = MAX_BLENDS;
	}

	if ( !tr.primaryView ) {
		common->Printf( "No primary view.\n" );
		return;
	}

	primary = *tr.primaryView;

	R_SetNativeCubeAxes( axis );

	for ( i = 0 ; i < 6 ; i++ ) {
		ref = primary.renderView;
		ref.x = ref.y = 0;
		ref.fov_x = ref.fov_y = 90;
		// View rectangles are virtual-screen units: the full screen is the
		// whole size x size capture. Window pixels drew a larger view and
		// kept only its corner unless the window was 640x480.
		ref.width = SCREEN_WIDTH;
		ref.height = SCREEN_HEIGHT;
		ref.viewaxis = axis[i];
		fullname = "env/";
		fullname += baseName;
		fullname += extensions[i];
		tr.TakeScreenshot( size, size, fullname, blends, &ref );
		if ( r_screenshotCaptureFailed ) {
			common->Warning( "envshot: capture failed for %s; cubemap is incomplete", fullname.c_str() );
			return;
		}
	}

	common->Printf( "Wrote %s, etc\n", fullname.c_str() );
}

/*
==================
R_SavedFileLoads

True when a load of relativePath reads the copy in the save path. openQ4
searches the save path last, so a copy in the game or install tree wins.
==================
*/
static bool R_SavedFileLoads( const char *relativePath ) {
	idFile *saved = fileSystem->OpenExplicitFileRead( fileSystem->RelativePathToOSPath( relativePath, "fs_savepath" ) );
	if ( saved == NULL ) {
		return false;
	}
	void *loaded = NULL;
	const int length = fileSystem->ReadFile( relativePath, &loaded );
	bool same = length >= 0 && length == saved->Length();
	if ( same && length > 0 ) {
		idTempArray<byte> bytes( length );
		same = saved->Read( bytes.Ptr(), length ) == length && memcmp( bytes.Ptr(), loaded, length ) == 0;
	}
	fileSystem->CloseFile( saved );
	if ( loaded != NULL ) {
		fileSystem->FreeFile( loaded );
	}
	return same;
}

/*
==================
R_BakeReflectionProbes_f

bakeReflectionProbes [size] [blends]

Captures each authored reflection probe of the current map from its light
origin, in the light's own axes, and writes the six faces its cubeMap loads
(<cubeMap>_px.tga .. _nz.tga) under the save path. Each image then reloads,
so the probes reflect the capture at once. The capture is the scene alone:
display filters, view weapons, subviews and existing probe reflections are
left out, so baking again from the same scene writes the same faces.
==================
*/
static void R_BakeReflectionProbes_f( const idCmdArgs &args ) {
	static const char *suffixes[6] = { "_px.tga", "_nx.tga", "_py.tga", "_ny.tga", "_pz.tga", "_nz.tga" };
	if ( args.Argc() > 3 ) {
		common->Printf( "usage: bakeReflectionProbes [size] [blends]\n" );
		return;
	}
	const int size = args.Argc() > 1 ? atoi( args.Argv( 1 ) ) : MODERN_SPECULAR_PROBE_ATLAS_FACE_SIZE;
	if ( size < 16 || size > MODERN_SPECULAR_PROBE_ATLAS_FACE_SIZE || ( size & ( size - 1 ) ) != 0 ) {
		common->Printf( "bakeReflectionProbes: size must be a power of two from 16 to %i\n",
			MODERN_SPECULAR_PROBE_ATLAS_FACE_SIZE );
		return;
	}
	const int blends = idMath::ClampInt( 1, MAX_BLENDS, args.Argc() > 2 ? atoi( args.Argv( 2 ) ) : 1 );
	if ( tr.primaryWorld == NULL || tr.primaryView == NULL ) {
		common->Printf( "bakeReflectionProbes: no map is being rendered\n" );
		return;
	}

	idList<const idRenderLightLocal *> probes;
	const idRenderWorldLocal *world = tr.primaryWorld;
	for ( int i = 0; i < world->lightDefs.Num(); ++i ) {
		const idRenderLightLocal *light = world->lightDefs[i];
		if ( light != NULL && light->lightShader != NULL && light->lightShader->HasSpecularProbe() ) {
			probes.Append( light );
		}
	}
	if ( probes.Num() == 0 ) {
		common->Printf( "bakeReflectionProbes: the map has no reflection probe lights\n" );
		return;
	}

	struct captureSetting_t {
		idCVar *		cvar;
		const char *	value;
		idStr			saved;
	};
	captureSetting_t settings[] = {
		{ &r_skipPostProcess, "1" }, { &r_skipGlowOverlay, "1" }, { &r_skipSubviews, "1" },
		{ &r_rendererReflectionProbes, "0" }, { &r_hdrToneMap, "0" }, { &r_hdrAutoExposure, "0" },
		{ &r_hdrExposure, "1" }, { &r_bloom, "0" }, { &r_motionBlur, "0" }, { &r_crt, "0" },
		{ &r_gamma, "1" }, { &r_brightness, "1" },
	};
	for ( int i = 0; i < (int)( sizeof( settings ) / sizeof( settings[0] ) ); ++i ) {
		settings[i].saved = settings[i].cvar->GetString();
		settings[i].cvar->SetString( settings[i].value );
	}
	const bool oldSuppressViewModels = tr.suppressLevelshotViewModels;
	tr.suppressLevelshotViewModels = true;

	// Copy the view before capturing: each capture starts frames that reuse
	// the memory tr.primaryView points into.
	const renderView_t primary = tr.primaryView->renderView;
	idMat3 faceAxes[6];
	R_SetNativeCubeAxes( faceAxes );
	int baked = 0;
	for ( int i = 0; i < probes.Num(); ++i ) {
		const idRenderLightLocal *light = probes[i];
		const specularProbeMaterialInfo_t &info = light->lightShader->GetSpecularProbeInfo();
		const char *material = light->lightShader->GetName();
		if ( info.cubeImage == NULL || info.cubeConvention != SPECULAR_PROBE_CUBE_NATIVE ) {
			common->Printf( "bakeReflectionProbes: skipped %s: only a cubeMap probe can be baked\n", material );
			continue;
		}
		if ( !light->parms.pointLight ) {
			common->Printf( "bakeReflectionProbes: skipped %s: a probe is a point light\n", material );
			continue;
		}
		// A probe owns its cube image: probe lights sharing one would
		// overwrite each other's capture, so none of them is baked.
		int users = 0;
		for ( int j = 0; j < probes.Num(); ++j ) {
			if ( probes[j]->lightShader->GetSpecularProbeInfo().cubeImage == info.cubeImage ) {
				++users;
			}
		}
		if ( users > 1 ) {
			common->Printf( "bakeReflectionProbes: skipped %s: %i probe lights share its cube map\n", material, users );
			continue;
		}
		renderView_t ref = primary;
		ref.x = ref.y = 0;
		ref.fov_x = ref.fov_y = 90;
		ref.width = SCREEN_WIDTH;
		ref.height = SCREEN_HEIGHT;
		ref.vieworg = light->globalLightOrigin;
		bool captured = true;
		for ( int face = 0; face < 6; ++face ) {
			ref.viewaxis = faceAxes[face] * light->parms.axis;
			tr.TakeScreenshot( size, size, va( "%s%s", info.cubeImage->GetName(), suffixes[face] ), blends, &ref );
			// A capture runs its frame inline but never reaches EndFrame:
			// release what the face allocated as EndFrame does, without
			// presenting (as the light-grid bake's LightGrid_FinishCapture).
			R_ToggleSmpFrame();
			vertexCache.EndFrame();
			R_RendererUpload_EndFrame();
			if ( r_screenshotCaptureFailed ) {
				captured = false;
				break;
			}
		}
		if ( !captured ) {
			common->Warning( "bakeReflectionProbes: %s capture is incomplete; probe was not reloaded", material );
			continue;
		}
		const idStr firstFace = va( "%s%s", info.cubeImage->GetName(), suffixes[0] );
		if ( !R_SavedFileLoads( firstFace ) ) {
			common->Warning( "bakeReflectionProbes: %s does not load from the bake at %s: another copy loads first, or the save path is not writable",
				firstFace.c_str(), fileSystem->RelativePathToOSPath( firstFace, "fs_savepath" ) );
		}
		info.cubeImage->Reload( true );
		common->Printf( "bakeReflectionProbes: %s at (%.1f %.1f %.1f) -> %s_*.tga\n", material,
			light->globalLightOrigin.x, light->globalLightOrigin.y, light->globalLightOrigin.z,
			info.cubeImage->GetName() );
		++baked;
	}

	tr.suppressLevelshotViewModels = oldSuppressViewModels;
	for ( int i = 0; i < (int)( sizeof( settings ) / sizeof( settings[0] ) ); ++i ) {
		settings[i].cvar->SetString( settings[i].saved );
	}
	common->Printf( "bakeReflectionProbes: baked %i of %i probes at %ix%i\n", baked, probes.Num(), size, size );
}

//============================================================================

static idMat3		cubeAxis[6];


/*
==================
R_SampleCubeMap
==================
*/
void R_SampleCubeMap( const idVec3 &dir, int size, byte *buffers[6], byte result[4] ) {
	float	adir[3];
	int		axis, x, y;

	adir[0] = fabs(dir[0]);
	adir[1] = fabs(dir[1]);
	adir[2] = fabs(dir[2]);

	if ( dir[0] >= adir[1] && dir[0] >= adir[2] ) {
		axis = 0;
	} else if ( -dir[0] >= adir[1] && -dir[0] >= adir[2] ) {
		axis = 1;
	} else if ( dir[1] >= adir[0] && dir[1] >= adir[2] ) {
		axis = 2;
	} else if ( -dir[1] >= adir[0] && -dir[1] >= adir[2] ) {
		axis = 3;
	} else if ( dir[2] >= adir[1] && dir[2] >= adir[2] ) {
		axis = 4;
	} else {
		axis = 5;
	}

	float	fx = (dir * cubeAxis[axis][1]) / (dir * cubeAxis[axis][0]);
	float	fy = (dir * cubeAxis[axis][2]) / (dir * cubeAxis[axis][0]);

	fx = -fx;
	fy = -fy;
	x = size * 0.5 * (fx + 1);
	y = size * 0.5 * (fy + 1);
	if ( x < 0 ) {
		x = 0;
	} else if ( x >= size ) {
		x = size-1;
	}
	if ( y < 0 ) {
		y = 0;
	} else if ( y >= size ) {
		y = size-1;
	}

	result[0] = buffers[axis][(y*size+x)*4+0];
	result[1] = buffers[axis][(y*size+x)*4+1];
	result[2] = buffers[axis][(y*size+x)*4+2];
	result[3] = buffers[axis][(y*size+x)*4+3];
}

/* 
================== 
R_MakeAmbientMap_f

R_MakeAmbientMap_f <basename> [size]

Saves out env/<basename>_amb_ft.tga, etc
================== 
*/  
void R_MakeAmbientMap_f( const idCmdArgs &args ) {
	idStr fullname;
	const char	*baseName;
	int			i;
	renderView_t	ref;
	viewDef_t	primary;
	int			downSample;
	const char	*extensions[6] =  { "_px.tga", "_nx.tga", "_py.tga", "_ny.tga", 
		"_pz.tga", "_nz.tga" };
	int			outSize;
	byte		*buffers[6];
	int			width, height;
	int			faceSize = 0;

	if ( args.Argc() != 2 && args.Argc() != 3 ) {
		common->Printf( "USAGE: ambientshot <basename> [size]\n" );
		return;
	}
	baseName = args.Argv( 1 );

	downSample = 0;
	if ( args.Argc() == 3 ) {
		outSize = atoi( args.Argv( 2 ) );
	} else {
		outSize = 32;
	}
	// minimum of 2 because the texel direction divides by outSize-1
	if ( outSize < 2 ) {
		outSize = 2;
	} else if ( outSize > 256 ) {
		outSize = 256;
	}

	memset( &cubeAxis, 0, sizeof( cubeAxis ) );
	cubeAxis[0][0][0] = 1;
	cubeAxis[0][1][2] = 1;
	cubeAxis[0][2][1] = 1;

	cubeAxis[1][0][0] = -1;
	cubeAxis[1][1][2] = -1;
	cubeAxis[1][2][1] = 1;

	cubeAxis[2][0][1] = 1;
	cubeAxis[2][1][0] = -1;
	cubeAxis[2][2][2] = -1;

	cubeAxis[3][0][1] = -1;
	cubeAxis[3][1][0] = -1;
	cubeAxis[3][2][2] = 1;

	cubeAxis[4][0][2] = 1;
	cubeAxis[4][1][0] = -1;
	cubeAxis[4][2][1] = 1;

	cubeAxis[5][0][2] = -1;
	cubeAxis[5][1][0] = 1;
	cubeAxis[5][2][1] = 1;

	// read all of the images
	for ( i = 0 ; i < 6 ; i++ ) {
		fullname = "env/";
		fullname += baseName;
		fullname += extensions[i];
		common->Printf( "loading %s\n", fullname.c_str() );
		session->UpdateScreen();
		R_LoadImage( fullname, &buffers[i], &width, &height, NULL, true );
		if ( !buffers[i] ) {
			common->Printf( "failed.\n" );
			for ( i-- ; i >= 0 ; i-- ) {
				Mem_Free( buffers[i] );
			}
			return;
		}
		if ( i == 0 ) {
			faceSize = width;
		}
		// R_SampleCubeMap indexes all six faces with a single square size
		if ( width != height || width != faceSize ) {
			common->Printf( "%s is %ix%i, expected %ix%i.\n", fullname.c_str(), width, height, faceSize, faceSize );
			for ( ; i >= 0 ; i-- ) {
				Mem_Free( buffers[i] );
			}
			return;
		}
	}

	// resample with hemispherical blending
	int	samples = 1000;

	if ( outSize > idMath::INT_MAX / outSize || outSize * outSize > idMath::INT_MAX / 4 ) {
		common->Warning( "ambientshot: output size is too large %d", outSize );
		for ( i = 0 ; i < 6 ; i++ ) {
			Mem_Free( buffers[i] );
		}
		return;
	}
	byte	*outBuffer = (byte *)Mem_Alloc( outSize * outSize * 4 );

	for ( int map = 0 ; map < 2 ; map++ ) {
		for ( i = 0 ; i < 6 ; i++ ) {
			for ( int x = 0 ; x < outSize ; x++ ) {
				for ( int y = 0 ; y < outSize ; y++ ) {
					idVec3	dir;
					float	total[3];

					dir = cubeAxis[i][0] + -( -1 + 2.0*x/(outSize-1) ) * cubeAxis[i][1] + -( -1 + 2.0*y/(outSize-1) ) * cubeAxis[i][2];
					dir.Normalize();
					total[0] = total[1] = total[2] = 0;
	//samples = 1;
					float	limit = map ? 0.95 : 0.25;		// small for specular, almost hemisphere for ambient

					for ( int s = 0 ; s < samples ; s++ ) {
						// pick a random direction vector that is inside the unit sphere but not behind dir,
						// which is a robust way to evenly sample a hemisphere
						idVec3	test;
						while( 1 ) {
							for ( int j = 0 ; j < 3 ; j++ ) {
								test[j] = -1 + 2 * (rand()&0x7fff)/(float)0x7fff;
							}
							if ( test.Length() > 1.0 ) {
								continue;
							}
							test.Normalize();
							if ( test * dir > limit ) {	// don't do a complete hemisphere
								break;
							}
						}
						byte	result[4];
	//test = dir;
						R_SampleCubeMap( test, width, buffers, result );
						total[0] += result[0];
						total[1] += result[1];
						total[2] += result[2];
					}
					outBuffer[(y*outSize+x)*4+0] = total[0] / samples;
					outBuffer[(y*outSize+x)*4+1] = total[1] / samples;
					outBuffer[(y*outSize+x)*4+2] = total[2] / samples;
					outBuffer[(y*outSize+x)*4+3] = 255;
				}
			}

			if ( map == 0 ) {
				fullname = "env/";
				fullname += baseName;
				fullname += "_amb";
				fullname += extensions[i];
			} else {
				fullname = "env/";
				fullname += baseName;
				fullname += "_spec";
				fullname += extensions[i];
			}
			common->Printf( "writing %s\n", fullname.c_str() );
			session->UpdateScreen();
			R_WriteTGA( fullname, outBuffer, outSize, outSize );
		}
	}

	Mem_Free( outBuffer );

	for ( i = 0 ; i < 6 ; i++ ) {
		if ( buffers[i] ) {
			Mem_Free( buffers[i] );
		}
	}
}

//============================================================================


/*
===============
R_SetColorMappings
===============
*/
void R_SetColorMappings( void ) {
	int		i, j;
	float	g, b;
	int		inf;

	b = r_brightness.GetFloat();
	g = r_gamma.GetFloat();

	for ( i = 0; i < 256; i++ ) {
		j = i * b;
		if (j > 255) {
			j = 255;
		}

		if ( g == 1 ) {
			inf = (j<<8) | j;
		} else {
			inf = 0xffff * pow ( j/255.0f, 1.0f / g ) + 0.5f;
		}
		if (inf < 0) {
			inf = 0;
		}
		if (inf > 0xffff) {
			inf = 0xffff;
		}

		tr.gammaTable[i] = inf;
	}

	GLimp_SetGamma( tr.gammaTable, tr.gammaTable, tr.gammaTable );
}

static const char *R_GfxInfoPostAAName( const int postAA ) {
	switch ( postAA ) {
		case 0:
			return "Off";
		case 1:
			return "SMAA1xMedium";
		case 2:
			return "SMAA1xHigh";
		case 3:
			return "SMAA1xUltra";
		case 4:
			return "SMAA1xColorPrototype";
		default:
			return "Unknown";
	}
}

static int R_GfxInfoGLMaxSamples( bool &available ) {
	available = false;
	int maxSamples = 0;

#ifdef GL_MAX_SAMPLES
	// GL_MAX_SAMPLES comes with framebuffer multisampling, not with multisample
	// textures. Ask the context: under glewExperimental GLEW's flags only say
	// the entry points resolved.
	if ( glConfig.isInitialized && ( glConfig.backendCaps.glVersion >= 3.0f
			|| GLCapabilityProbe_HasExtension( "GL_ARB_framebuffer_object" )
			|| GLCapabilityProbe_HasExtension( "GL_EXT_framebuffer_multisample" ) ) ) {
		glGetIntegerv( GL_MAX_SAMPLES, &maxSamples );
		available = maxSamples > 0;
	}
#endif

	return maxSamples;
}

#ifndef OPENQ4_RENDERER_VK_MODULE
/*
================
R_GfxInfoObservedMSAA

The samples of the target the last main scene view drew into, as
RB_STD_DrawView recorded them. Returns false until a main scene has drawn in
this context, for example during startup self-tests.
================
*/
static bool R_GfxInfoObservedMSAA( const int requestedMSAA, const int glMaxSamples,
		const bool maxSamplesAvailable, const bool textureMSAAAvailable,
		int &effectiveMSAA, const char *&msaaReason ) {
	if ( backEnd.mainSceneTargetContext != tr.glContextGeneration ) {
		return false;
	}

	if ( backEnd.mainSceneTargetIsWindow ) {
		// The window carries the samples SDL reported.
		const int windowSamples = R_DefaultFramebufferSamples();
		effectiveMSAA = windowSamples > 1 ? windowSamples : 0;
		msaaReason = effectiveMSAA > 1 ? "default-framebuffer"
			: requestedMSAA > 1 ? "default-framebuffer-single-sample" : "off";
		return true;
	}

	const int targetSamples = backEnd.mainSceneTargetSamples;
	if ( targetSamples > 1 ) {
		effectiveMSAA = targetSamples;
		if ( targetSamples == requestedMSAA ) {
			msaaReason = "active";
		} else if ( maxSamplesAvailable && targetSamples == glMaxSamples && requestedMSAA > glMaxSamples ) {
			// image allocation clamps a multisample texture to the limit
			msaaReason = "gl-max-clamp";
		} else {
			// A target keeps the count it was created with: the game rebuilds
			// its targets on the first scene after an r_multiSamples change,
			// and a refused count retries lower.
			msaaReason = "scene-target";
		}
	} else {
		effectiveMSAA = 0;
		if ( requestedMSAA <= 1 ) {
			msaaReason = "off";
		} else if ( !textureMSAAAvailable ) {
			// every render texture is single-sample here, the forward target too
			msaaReason = "texture-msaa-unavailable";
		} else {
			msaaReason = "scene-target-single-sample";
		}
	}
	return true;
}
#endif

static void R_GfxInfoPrintAAState( void ) {
	bool maxSamplesAvailable = false;
	const int glMaxSamples = R_GfxInfoGLMaxSamples( maxSamplesAvailable );
	const int requestedMSAA = Max( 0, r_multiSamples.GetInteger() );
	const int screenFraction = idMath::ClampInt( 10, 200, r_screenFraction.GetInteger() );
	const bool supersamplingActive = screenFraction > 100;
	// A rejected modern transaction leaves the native renderer in charge,
	// including its multisample target and post AA. Report the frame that was
	// actually presented, not the requested owner or its discarded sidecar.
#ifndef OPENQ4_RENDERER_VK_MODULE
	const bool modernVisiblePost = R_ModernGLExecutor_ModernVisibleRequestedForPost()
		&& R_ModernGLExecutor_Stats().modernVisibleExecuted;
	// The test idImage::AllocImage makes before it allocates a multisample
	// texture. GLEW cannot answer it: macOS resolves the GL 3.2 entry points
	// for its GL 2.1 legacy context, which has no multisample textures.
	const bool textureMSAAAvailable = glTexImage2DMultisample != NULL
		&& ( glConfig.backendCaps.glVersion >= 3.2f
			|| GLCapabilityProbe_HasExtension( "GL_ARB_texture_multisample" ) );
#endif

	int effectiveMSAA = 0;
	const char *msaaReason = "off";
	// Once a main scene has drawn in this context, report the samples of the
	// target it drew into. Before that (startup self-tests) predict them.
	bool mainSceneObserved = false;
#ifndef OPENQ4_RENDERER_VK_MODULE
	mainSceneObserved = !modernVisiblePost && R_GfxInfoObservedMSAA( requestedMSAA,
		glMaxSamples, maxSamplesAvailable, textureMSAAAvailable, effectiveMSAA, msaaReason );
#endif
	if ( !mainSceneObserved && requestedMSAA > 1 ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
		extern int VK_PostProcess_SceneSamples( void );
		effectiveMSAA = VK_PostProcess_SceneSamples();
		// The Vulkan renderer draws at most 8 samples (VK_Image_SelectSampleCount),
		// fewer where the device offers fewer for the scene's formats.
		msaaReason = effectiveMSAA <= 1 ? "vulkan-scene-single-sample"
			: effectiveMSAA < requestedMSAA ? "vulkan-clamp" : "vulkan-scene";
#else
		if ( modernVisiblePost ) {
			const modernGLExecutorStats_t &modern = R_ModernGLExecutor_Stats();
			effectiveMSAA = modern.modernVisibleExecuted && modern.sceneMSAAColorResolves > 0
				&& modern.sceneMSAADepthResolves > 0 ? modern.sceneMSAASamples : 0;
			msaaReason = effectiveMSAA > 1 ? "modern-forward-resolve" : "modern-scene-single-sample";
		} else if ( supersamplingActive ) {
			msaaReason = "supersampling";
		} else if ( !textureMSAAAvailable ) {
			// Every render texture is single-sample here, including the game's
			// forward target, so a scene gets MSAA only by drawing straight into
			// the window: the route with every post effect off. None has yet.
			msaaReason = "texture-msaa-unavailable";
		} else {
			effectiveMSAA = requestedMSAA;
			msaaReason = "active";
			if ( maxSamplesAvailable && effectiveMSAA > glMaxSamples ) {
				effectiveMSAA = glMaxSamples;
				msaaReason = "gl-max-clamp";
			}
			if ( effectiveMSAA <= 1 ) {
				effectiveMSAA = 0;
				msaaReason = "gl-max-disabled";
			}
		}
#endif
	}

	const int postAA = idMath::ClampInt( 0, 4, r_postAA.GetInteger() );
	const char *postAAName = R_GfxInfoPostAAName( postAA );
	bool postAAEffective = postAA > 0;
	const char *postAAReason = postAAName;
	if ( postAA == 0 ) {
		postAAReason = "off";
	} else if ( r_skipPostProcess.GetBool() ) {
		postAAEffective = false;
		postAAReason = "r_skipPostProcess";
#ifndef OPENQ4_RENDERER_VK_MODULE
	// Vulkan embeds its native SMAA programs and has no OpenGL GLSL context.
	} else if ( !glConfig.GLSLProgramAvailable ) {
		postAAEffective = false;
		postAAReason = "glsl-unavailable";
	} else if ( !glConfig.GLSL130Available ) {
		// SMAA shaders require #version 130; Apple GL 2.1 stops at GLSL 1.20.
		postAAEffective = false;
		postAAReason = "glsl-130-unavailable";
#endif
	}

	char glMaxSamplesText[32];
	if ( maxSamplesAvailable ) {
		idStr::snPrintf( glMaxSamplesText, sizeof( glMaxSamplesText ), "%d", glMaxSamples );
	} else {
		idStr::snPrintf( glMaxSamplesText, sizeof( glMaxSamplesText ), "unavailable" );
	}

	char supersamplingText[32];
	if ( supersamplingActive ) {
		idStr::snPrintf( supersamplingText, sizeof( supersamplingText ), "%d%%", screenFraction );
	} else {
		idStr::snPrintf( supersamplingText, sizeof( supersamplingText ), "off" );
	}

	common->Printf(
		"Renderer AA: MSAA requested=%d effective=%d reason=%s GL_MAX_SAMPLES=%s alphaToCoverage=%d PostAA=%d(%s) postAAEffective=%d postAAReason=%s screenFraction=%d%% supersampling=%s resolutionScaleMode=%d\n",
		requestedMSAA,
		effectiveMSAA,
		msaaReason,
		glMaxSamplesText,
		r_msaaAlphaToCoverage.GetBool() ? 1 : 0,
		postAA,
		postAAName,
		postAAEffective ? 1 : 0,
		postAAReason,
		screenFraction,
		supersamplingText,
		r_resolutionScaleMode.GetInteger() );
	// Each copy out of a multisampled target resolves every sample of the
	// copied rectangle (FPS-05). A frame with post-processing resolves the
	// scene for bloom/tone map, SSAO depth and presentation.
	int colorResolves = 0, depthResolves = 0;
	R_MSAAResolvesLastFrame( colorResolves, depthResolves );
	common->Printf( "Renderer AA: MSAA resolves last frame: color=%d depth=%d (scene samples %d)\n",
		colorResolves, depthResolves, effectiveMSAA );
}


/*
================
GfxInfo_f
================
*/
void GfxInfo_f( const idCmdArgs &args ) {
	R_RenderThread_Sync( "gfxInfo" );
	// Driver-owned strings may have died with a failed recoverable context.
	if ( !glConfig.isInitialized ) {
		common->Printf( "gfxInfo: graphics device is unavailable\n" );
		return;
	}
	const char *fsstrings[] =
	{
		"windowed",
		"fullscreen"
	};
	const char *modeString = fsstrings[r_fullscreen.GetBool()];
	if ( !r_fullscreen.GetBool() && r_borderless.GetBool() ) {
		modeString = "borderless";
	}
	const char *fullscreenPolicy = r_fullscreenDesktop.GetBool() ? "desktop" : "exclusive";

	common->Printf( "\nGL_VENDOR: %s\n", glConfig.vendor_string );
	common->Printf( "GL_RENDERER: %s\n", glConfig.renderer_string );
	common->Printf( "GL_VERSION: %s\n", glConfig.version_string );
	common->Printf( "GL_EXTENSIONS: %s\n", glConfig.extensions_string );
	if ( glConfig.wgl_extensions_string ) {
		common->Printf( "WGL_EXTENSIONS: %s\n", glConfig.wgl_extensions_string );
	}
	common->Printf( "GL_MAX_TEXTURE_SIZE: %d\n", glConfig.maxTextureSize );
	common->Printf( "GL_MAX_TEXTURE_UNITS_ARB: %d\n", glConfig.maxTextureUnits );
	common->Printf( "GL_MAX_TEXTURE_COORDS_ARB: %d\n", glConfig.maxTextureCoords );
	common->Printf( "GL_MAX_TEXTURE_IMAGE_UNITS_ARB: %d\n", glConfig.maxTextureImageUnits );
	common->Printf( "GL_MAX_DRAW_BUFFERS_ARB: %d\n", glConfig.maxDrawBuffers );
	common->Printf( "GL_MAX_COLOR_ATTACHMENTS_EXT: %d\n", glConfig.maxColorAttachments );
	common->Printf( "\nPIXELFORMAT: color(%d-bits) Z(%d-bit) stencil(%d-bits)\n", glConfig.colorBits, glConfig.depthBits, glConfig.stencilBits );
	common->Printf( "MODE: %d, %d x %d %s", r_mode.GetInteger(), glConfig.vidWidth, glConfig.vidHeight, modeString );
	if ( r_fullscreen.GetBool() ) {
		common->Printf( " policy=%s", fullscreenPolicy );
	}
	common->Printf( " hz:" );

	if ( glConfig.displayFrequency ) {
		common->Printf( "%d\n", glConfig.displayFrequency );
	} else {
		common->Printf( "N/A\n" );
	}
	common->Printf( "CPU: %s\n", Sys_GetProcessorString() );

	const char *active[2] = { "", " (ACTIVE)" };

	common->Printf( "Requested renderer path: %s\n", r_renderer.GetString() );
	common->Printf( "Active renderer path: %s\n", r_actualRenderer.GetString() );
	common->Printf( "Requested GL tier: %s\n", r_glTier.GetString() );
	common->Printf( "Selected renderer tier: %s\n", RendererTier_Name( glConfig.rendererTier ) );
	common->Printf( "GL context profile: %s", RendererContextProfile_Name( glConfig.backendCaps.profile ) );
	if ( glConfig.contextRequest.label[0] != '\0' ) {
		common->Printf( " (%s)", glConfig.contextRequest.label );
	}
	common->Printf( "\n" );
	common->Printf(
		"GL context request: %s %d.%d explicit=%d requestedDebug=%d actualDebug=%d forwardCompatible=%d\n",
		RendererContextProfile_Name( glConfig.contextRequest.profile ),
		glConfig.contextRequest.major,
		glConfig.contextRequest.minor,
		glConfig.contextRequest.explicitVersion ? 1 : 0,
		glConfig.contextRequest.debugContext ? 1 : 0,
		glConfig.backendCaps.debugContext ? 1 : 0,
		glConfig.backendCaps.forwardCompatibleContext ? 1 : 0 );
	common->Printf(
		"GL debug output: supported=%d requested=%d callback=%d synchronous=%d\n",
		R_GLDebugOutput_Available() ? 1 : 0,
		r_glDebugOutput.GetBool() ? 1 : 0,
		R_GLDebugOutput_Registered() ? 1 : 0,
		R_GLDebugOutput_Registered() && r_glDebugSynchronous.GetBool() ? 1 : 0 );
	R_GfxInfoPrintAAState();
	common->Printf(
		"Renderer features: modern=%d gl41=%d gpuDriven=%d lowOverhead=%d persistentUploads=%d DSA=%d multiBind=%d bindless=%d bindlessExperiment=%d renderGraph=%d scenePackets=%d legacyBridge=%d\n",
		glConfig.renderFeatures.modernBaseline ? 1 : 0,
		glConfig.renderFeatures.modernGL41 ? 1 : 0,
		glConfig.renderFeatures.gpuDriven ? 1 : 0,
		glConfig.renderFeatures.lowOverhead ? 1 : 0,
		glConfig.renderFeatures.persistentMappedUploads ? 1 : 0,
		glConfig.renderFeatures.directStateAccess ? 1 : 0,
		glConfig.renderFeatures.multiBind ? 1 : 0,
		glConfig.renderFeatures.bindlessTextures ? 1 : 0,
		r_rendererBindless.GetBool() ? 1 : 0,
		glConfig.renderFeatures.renderGraph ? 1 : 0,
		glConfig.renderFeatures.scenePackets ? 1 : 0,
		glConfig.renderFeatures.legacyARB2Bridge ? 1 : 0 );
	common->Printf(
		"Texture compression: S3TC/DXT=%d BC7/BPTC=%d\n",
		glConfig.textureCompressionAvailable ? 1 : 0,
		glConfig.bptcTextureCompressionAvailable ? 1 : 0 );
	{
		char capsSummary[512];
		RendererCaps_FormatSummary( glConfig.backendCaps, capsSummary, sizeof( capsSummary ) );
		common->Printf( "Renderer caps: %s\n", capsSummary );
	}
	RendererModule_PrintGfxInfo();
	R_GpuSkinning_PrintGfxInfo();
	R_Md5Refinement_PrintGfxInfo();
	RendererCompatibilityGates_PrintGfxInfo();
	RendererTierContract_PrintGfxInfo();
	RendererBootstrap_PrintGfxInfo();
	RendererBenchmarks_PrintGfxInfo();
	renderGpuFrameTiming_t gpuFrameTiming;
	R_RendererMetrics_GetGpuFrameTiming( gpuFrameTiming );
	const char *gpuTimingBackend = "none";
	if ( gpuFrameTiming.backend == RENDER_GPU_TIMING_BACKEND_OPENGL ) {
		gpuTimingBackend = "opengl";
	} else if ( gpuFrameTiming.backend == RENDER_GPU_TIMING_BACKEND_VULKAN ) {
		gpuTimingBackend = "vulkan";
	}
	common->Printf(
		"Renderer GPU timers: %s, cvar=%d, glPassTimerQuery=%d\n",
		R_RendererMetrics_GpuTimersAvailable() ? "available" : "unavailable",
		r_rendererGpuTimers.GetBool() ? 1 : 0,
		glConfig.backendCaps.hasTimerQuery ? 1 : 0 );
	common->Printf(
		"Renderer whole-frame GPU timing: backend=%s supported=%d valid=%d frame=%d generation=%u elapsed=%lluus latency=%u resolved=%llu unavailable=%llu dropped=%llu resets=%llu nonblocking=1\n",
		gpuTimingBackend,
		gpuFrameTiming.supported ? 1 : 0,
		gpuFrameTiming.valid ? 1 : 0,
		gpuFrameTiming.frameNumber,
		gpuFrameTiming.generation,
		gpuFrameTiming.elapsedMicroseconds,
		gpuFrameTiming.latencyFrames,
		gpuFrameTiming.resolvedSamples,
		gpuFrameTiming.unavailableSamples,
		gpuFrameTiming.droppedSamples,
		gpuFrameTiming.resetCount );
	common->Printf(
		"Renderer scene packets: legacy bridge V2, maxScenes=%d, maxPasses=%d, maxDrawPackets=%d, maxMaterialRecords=%d, maxGeometryRecords=%d, maxInstanceRecords=%d\n",
		SCENE_PACKET_MAX_SCENES,
		SCENE_PACKET_MAX_PASSES,
		SCENE_PACKET_MAX_DRAWS,
		SCENE_PACKET_MAX_MATERIAL_RECORDS,
		SCENE_PACKET_MAX_GEOMETRY_RECORDS,
		SCENE_PACKET_MAX_INSTANCE_RECORDS );
	{
		const classicDeformDomainStats_t &deform =
			R_ClassicDeformDomain_Stats();
		common->Printf(
			"Renderer shared material deform: requested=%d frameToken=%llu records=%d none=%d notApplicable=%d completed=%d empty=%d skipped=%d failed=%d unsupported=%d invalid=%d hash=%016llx\n",
			r_rendererSharedDeform.GetBool() ? 1 : 0,
			static_cast<unsigned long long>( deform.frameToken ),
			deform.records,
			deform.none,
			deform.notApplicable,
			deform.completed,
			deform.empty,
			deform.skipped,
			deform.failed,
			deform.unsupported,
			deform.invalid,
			static_cast<unsigned long long>( deform.hash ) );
	}
	R_GeometryResources_PrintGfxInfo();
	common->Printf(
		"Renderer graph: resource-backed packet graph, maxPasses=%d, maxResources=%d, maxResourceAccesses=%d\n",
		RENDER_GRAPH_MAX_PASSES,
		RENDER_GRAPH_MAX_RESOURCES,
		RENDER_GRAPH_MAX_RESOURCE_ACCESSES );
	R_RenderGraphResources_PrintGfxInfo();
	R_MaterialResourceTable_PrintGfxInfo();
	R_Parallax_PrintInfo();
#if !defined( OPENQ4_RENDERER_VK_MODULE ) && !defined( OPENQ4_RENDERER_GLES_MODULE )
	RB_GLPBR_PrintInfo();
#endif
	{
		const classicGuiDomainStats_t &guiDomain = R_ClassicGuiDomain_Stats();
		common->Printf(
			"Renderer shared classic GUI: rootRequested=%d inWorldRequested=%d prepared=%d valid=%d views=%d(root=%d world=%d) ready=%d fallback=%d surfaces=%d/%d noop=%d deform=%d/%d/%d passes=%d draw=%d inactive=%d activeNoop=%d hash=%016llx status=%s GL=%d/%d VK=%d/%d\n",
			r_rendererSharedGui.GetBool() ? 1 : 0,
			r_rendererSharedInWorldGui.GetBool() ? 1 : 0,
			guiDomain.prepared ? 1 : 0,
			guiDomain.frameValid ? 1 : 0,
			guiDomain.guiViews,
			guiDomain.rootViews,
			guiDomain.inWorldViews,
			guiDomain.readyViews,
			guiDomain.fallbackViews,
			guiDomain.drawableSurfaces,
			guiDomain.sourceSurfaces,
			guiDomain.noopSurfaces,
			guiDomain.materialDeformSurfaces,
			guiDomain.completedDeformSurfaces,
			guiDomain.emptyDeformSurfaces,
			guiDomain.evaluatedPasses,
			guiDomain.drawablePasses,
			guiDomain.inactivePasses,
			guiDomain.activeNoopPasses,
			static_cast<unsigned long long>( guiDomain.hash ),
			guiDomain.status,
			guiDomain.backend[CLASSIC_GUI_DOMAIN_BACKEND_GL].ownedViews,
			guiDomain.backend[CLASSIC_GUI_DOMAIN_BACKEND_GL].fallbackViews,
			guiDomain.backend[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN].ownedViews,
			guiDomain.backend[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN].fallbackViews );
		// Name each view's outcome, as the world domains do, so a fallback
		// is attributable without a debugger.
		for ( int viewIndex = 0; viewIndex < R_ClassicGuiDomain_NumViews();
				++viewIndex ) {
			const classicGuiDomainView_t *view =
				R_ClassicGuiDomain_ViewByIndex( viewIndex );
			if ( view == NULL ) {
				continue;
			}
			common->Printf(
				"Renderer shared classic GUI view[%d]: scene=%d scope=%s ready=%d failure=%s detail=%d guiPass=%s surface=%d stage=%d surfaces=%d/%d passes=%d GL=%d/%s/%d/%d+%d VK=%d/%s/%d/%d+%d\n",
				viewIndex,
				view->scenePacketIndex,
				view->scope == CLASSIC_GUI_DOMAIN_SCOPE_IN_WORLD ? "world" : "root",
				view->ready ? 1 : 0,
				ClassicGuiDomainFailure_Name( view->failure ),
				view->failureDetail,
				MaterialResourceGuiPassFailure_Name( view->guiPassFailure ),
				view->failureSourceSurfaceIndex,
				view->failureSourceStageIndex,
				view->drawableSurfaceCount,
				view->sourceSurfaceCount,
				view->drawablePassCount,
				view->backendOutcome[CLASSIC_GUI_DOMAIN_BACKEND_GL],
				ClassicGuiDomainFailure_Name(
					view->backendFailure[CLASSIC_GUI_DOMAIN_BACKEND_GL] ),
				view->backendFailureDetail[CLASSIC_GUI_DOMAIN_BACKEND_GL],
				view->backendDrawnPasses[CLASSIC_GUI_DOMAIN_BACKEND_GL],
				view->backendNoopPasses[CLASSIC_GUI_DOMAIN_BACKEND_GL],
				view->backendOutcome[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN],
				ClassicGuiDomainFailure_Name(
					view->backendFailure[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN] ),
				view->backendFailureDetail[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN],
				view->backendDrawnPasses[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN],
				view->backendNoopPasses[CLASSIC_GUI_DOMAIN_BACKEND_VULKAN] );
		}
	}
	{
		const classicCinematicPostDomainStats_t &cinematicPost =
			R_ClassicCinematicPostDomain_Stats();
		common->Printf(
			"Renderer shared cinematic/post: requested=%d prepared=%d valid=%d overflow=%d scenes=%d views=%d(root=%d post=%d nested=%d/%d nestedCinematic=%d) ready=%d fallback=%d cinematicStages=%d currentRender=%d currentDepth=%d hash=%016llx status=%s GL=%d/%d/%d/%d VK=%d/%d/%d/%d\n",
			r_rendererSharedCinematicPost.GetBool() ? 1 : 0,
			cinematicPost.prepared ? 1 : 0,
			cinematicPost.frameValid ? 1 : 0,
			cinematicPost.overflow ? 1 : 0,
			cinematicPost.sourceScenes,
			cinematicPost.views,
			cinematicPost.rootCinematicViews,
			cinematicPost.authoredPostViews,
			cinematicPost.nestedSpecialViews,
			cinematicPost.nestedSpecialTransactions,
			cinematicPost.nestedCinematicStages,
			cinematicPost.readyViews,
			cinematicPost.fallbackViews,
			cinematicPost.cinematicStages,
			cinematicPost.currentRenderStages,
			cinematicPost.currentDepthStages,
			static_cast<unsigned long long>( cinematicPost.hash ),
			cinematicPost.status,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_GL].ownedViews,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_GL].fallbackViews,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_GL].coverageMismatches,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_GL].duplicateReports,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN].ownedViews,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN].fallbackViews,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN].coverageMismatches,
			cinematicPost.backend[CLASSIC_CINEMATIC_POST_BACKEND_VULKAN].duplicateReports );
	}
	{
		const classicSpecialFrameDomainStats_t &specialFrame =
			R_ClassicSpecialFrameDomain_Stats();
		common->Printf(
			"Renderer shared special frame: requested=%d prepared=%d valid=%d overflow=%d scenes=%d views=%d(demo=%d raven=%d) ready=%d fallback=%d effectsMask=0x%x hash=%016llx status=%s GL=%d/%d VK=%d/%d\n",
			r_rendererSharedSpecialFrame.GetBool() ? 1 : 0,
			specialFrame.prepared ? 1 : 0,
			specialFrame.frameValid ? 1 : 0,
			specialFrame.overflow ? 1 : 0,
			specialFrame.sourceScenes,
			specialFrame.views,
			specialFrame.renderDemoViews,
			specialFrame.ravenEffectsViews,
			specialFrame.readyViews,
			specialFrame.fallbackViews,
			specialFrame.specialEffectsMask,
			static_cast<unsigned long long>( specialFrame.hash ),
			specialFrame.status,
			specialFrame.backend[CLASSIC_SPECIAL_FRAME_BACKEND_GL].ownedViews,
			specialFrame.backend[CLASSIC_SPECIAL_FRAME_BACKEND_GL].fallbackViews,
			specialFrame.backend[CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN].ownedViews,
			specialFrame.backend[CLASSIC_SPECIAL_FRAME_BACKEND_VULKAN].fallbackViews );
	}
	{
		const classicWorldAmbientDomainStats_t &worldAmbient =
			R_ClassicWorldAmbientDomain_Stats();
		common->Printf(
			"Renderer shared world ambient: requested=%d prepared=%d valid=%d views=%d ready=%d fallback=%d surfaces=%d/%d noop=%d deform=%d/%d/%d passes=%d draw=%d pre=%d post=%d inactive=%d activeNoop=%d hash=%016llx status=%s GL=%d/%d VK=%d/%d\n",
			r_rendererSharedWorldAmbient.GetBool() ? 1 : 0,
			worldAmbient.prepared ? 1 : 0,
			worldAmbient.frameValid ? 1 : 0,
			worldAmbient.worldViews,
			worldAmbient.readyViews,
			worldAmbient.fallbackViews,
			worldAmbient.drawableSurfaces,
			worldAmbient.sourceSurfaces,
			worldAmbient.noopSurfaces,
			worldAmbient.materialDeformSurfaces,
			worldAmbient.completedDeformSurfaces,
			worldAmbient.emptyDeformSurfaces,
			worldAmbient.evaluatedPasses,
			worldAmbient.drawablePasses,
			worldAmbient.phaseDrawablePasses[CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG],
			worldAmbient.phaseDrawablePasses[CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG],
			worldAmbient.inactivePasses,
			worldAmbient.activeNoopPasses,
			static_cast<unsigned long long>( worldAmbient.hash ),
			worldAmbient.status,
			worldAmbient.backend[CLASSIC_WORLD_AMBIENT_BACKEND_GL].ownedViews,
			worldAmbient.backend[CLASSIC_WORLD_AMBIENT_BACKEND_GL].fallbackViews,
			worldAmbient.backend[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN].ownedViews,
			worldAmbient.backend[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN].fallbackViews );
		for ( int viewIndex = 0;
				viewIndex < R_ClassicWorldAmbientDomain_NumViews(); ++viewIndex ) {
			const classicWorldAmbientDomainView_t *view =
				R_ClassicWorldAmbientDomain_ViewByIndex( viewIndex );
			if ( view == NULL ) {
				continue;
			}
			const char *sourceClass = "none";
			if ( view->failure
					== CLASSIC_WORLD_AMBIENT_FAILURE_SOURCE_SURFACE_FALLBACK
					&& view->failureDetail >= 0
					&& view->failureDetail
						< CLASSIC_WORLD_AMBIENT_SOURCE_SURFACE_COUNT ) {
				sourceClass = ClassicWorldAmbientDomainSourceSurface_Name(
					static_cast<classicWorldAmbientDomainSourceSurface_t>(
						view->failureDetail ) );
			}
			common->Printf(
				"Renderer shared world ambient view[%d]: scene=%d ready=%d failure=%s detail=%d sourceClass=%s surface=%d stage=%d worldPass=%s eval=%d hash=%016llx GL=%d/%s/%d/%d+%d/%d VK=%d/%s/%d/%d+%d/%d\n",
				viewIndex,
				view->scenePacketIndex,
				view->ready ? 1 : 0,
				ClassicWorldAmbientDomainFailure_Name( view->failure ),
				view->failureDetail,
				sourceClass,
				view->failureSourceSurfaceIndex,
				view->failureSourceStageIndex,
				MaterialResourceWorldPassFailure_Name(
					view->worldPassFailure ),
				view->evaluationStatus,
				static_cast<unsigned long long>( view->hash ),
				view->backendOutcome[CLASSIC_WORLD_AMBIENT_BACKEND_GL],
				ClassicWorldAmbientDomainFailure_Name(
					view->backendFailure[CLASSIC_WORLD_AMBIENT_BACKEND_GL] ),
				view->backendFailureDetail[CLASSIC_WORLD_AMBIENT_BACKEND_GL],
				view->backendDrawnPasses[CLASSIC_WORLD_AMBIENT_BACKEND_GL]
					[CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG],
				view->backendDrawnPasses[CLASSIC_WORLD_AMBIENT_BACKEND_GL]
					[CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG],
				view->backendNoopPasses[CLASSIC_WORLD_AMBIENT_BACKEND_GL],
				view->backendOutcome[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN],
				ClassicWorldAmbientDomainFailure_Name(
					view->backendFailure[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN] ),
				view->backendFailureDetail[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN],
				view->backendDrawnPasses[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN]
					[CLASSIC_WORLD_AMBIENT_PHASE_PRE_FOG],
				view->backendDrawnPasses[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN]
					[CLASSIC_WORLD_AMBIENT_PHASE_POST_FOG],
				view->backendNoopPasses[CLASSIC_WORLD_AMBIENT_BACKEND_VULKAN] );
		}
	}
	{
		const classicInteractionDomainStats_t &interaction =
			R_ClassicInteractionDomain_Stats();
		common->Printf(
			"Renderer shared interaction: requested=%d prepared=%d valid=%d views=%d ready=%d fallback=%d lights=%d surfaces=%d primitives=%d draw=%d noop=%d shadow=%d/%d/%d+%d volumes=%d+%d maps=%d+%d modes=%d+%d csm=%d stages=%d/%d+%d/%d receivers=%d/%d/%d deform=%d/%d/%d hash=%016llx status=%s GL=%d/%d/%d VK=%d/%d/%d\n",
			r_rendererSharedWorldInteraction.GetBool() ? 1 : 0,
			interaction.prepared ? 1 : 0,
			interaction.frameValid ? 1 : 0,
			interaction.interactionViews,
			interaction.readyViews,
			interaction.fallbackViews,
			interaction.lights,
			interaction.surfaces,
			interaction.primitives,
			interaction.drawablePrimitives,
			interaction.noopPrimitives,
			interaction.shadowLights,
			interaction.shadowCasters,
			interaction.drawableShadowCasters,
			interaction.noopShadowCasters,
			interaction.logicalVolumeDraws,
			interaction.preloadVolumeDraws,
			interaction.shadowMapPasses,
			interaction.hybridShadowPasses,
			interaction.projectedShadowMapPasses,
			interaction.pointShadowMapPasses,
			interaction.csmShadowMapPasses,
			interaction.activeLightStages,
			interaction.inactiveLightStages,
			interaction.activeSurfaceStages,
			interaction.inactiveSurfaceStages,
			interaction.receiverSurfaces[CLASSIC_INTERACTION_RECEIVER_LOCAL],
			interaction.receiverSurfaces[CLASSIC_INTERACTION_RECEIVER_GLOBAL],
			interaction.receiverSurfaces[CLASSIC_INTERACTION_RECEIVER_TRANSLUCENT],
			interaction.materialDeformReceivers,
			interaction.completedDeformCasters,
			interaction.emptyDeformCasters,
			static_cast<unsigned long long>( interaction.hash ),
			interaction.status,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_GL].ownedViews,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_GL].fallbackViews,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_GL].coverageMismatches,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_VULKAN].ownedViews,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_VULKAN].fallbackViews,
			interaction.backend[CLASSIC_INTERACTION_BACKEND_VULKAN].coverageMismatches );
		for ( int viewIndex = 0;
				viewIndex < R_ClassicInteractionDomain_NumViews(); ++viewIndex ) {
			const classicInteractionDomainView_t *view =
				R_ClassicInteractionDomain_ViewByIndex( viewIndex );
			if ( view == NULL ) {
				continue;
			}
			common->Printf(
				"Renderer shared interaction view[%d]: scene=%d pass=%d shadowPass=%d/%d mode=%s ready=%d failure=%s detail=%d drawPacket=%d light=%d receiver=%d stage=%d lights=%d surfaces=%d primitives=%d/%d noop=%d shadow=%d/%d/%d+%d volumes=%d+%d maps=%d+%d modes=%d+%d csm=%d hash=%016llx GL=%d/%s/%d/%d+%d/%d+%d+%d+%d/%d+%d VK=%d/%s/%d/%d+%d/%d+%d+%d+%d/%d+%d\n",
				viewIndex,
				view->scenePacketIndex,
				view->interactionPassPacketIndex,
				view->stencilShadowPassPacketIndex,
				view->shadowMapPassPacketIndex,
				ClassicInteractionDomainShadowMode_Name( view->shadowMode ),
				view->ready ? 1 : 0,
				ClassicInteractionDomainFailure_Name( view->failure ),
				view->failureDetail,
				view->failureDrawPacketIndex,
				view->failureLightOrdinal,
				view->failureReceiverOrdinal,
				view->failureStageIndex,
				view->lightCount,
				view->surfaceCount,
				view->primitiveCount,
				view->drawablePrimitiveCount,
				view->noopPrimitiveCount,
				view->shadowLightCount,
				view->shadowCasterCount,
				view->drawableShadowCasterCount,
				view->noopShadowCasterCount,
				view->logicalVolumeDrawCount,
				view->preloadVolumeDrawCount,
				view->shadowMapPassCount,
				view->hybridShadowPassCount,
				view->projectedShadowMapPassCount,
				view->pointShadowMapPassCount,
				view->csmShadowMapPassCount,
				static_cast<unsigned long long>( view->hash ),
				view->backendOutcome[CLASSIC_INTERACTION_BACKEND_GL],
				ClassicInteractionDomainFailure_Name(
					view->backendFailure[CLASSIC_INTERACTION_BACKEND_GL] ),
				view->backendFailureDetail[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendDrawnPrimitives[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendNoopPrimitives[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendShadowCasters[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendNoopShadowCasters[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendLogicalVolumeDraws[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendPreloadVolumeDraws[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendShadowMapPasses[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendHybridPasses[CLASSIC_INTERACTION_BACKEND_GL],
				view->backendOutcome[CLASSIC_INTERACTION_BACKEND_VULKAN],
				ClassicInteractionDomainFailure_Name(
					view->backendFailure[CLASSIC_INTERACTION_BACKEND_VULKAN] ),
				view->backendFailureDetail[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendDrawnPrimitives[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendNoopPrimitives[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendShadowCasters[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendNoopShadowCasters[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendLogicalVolumeDraws[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendPreloadVolumeDraws[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendShadowMapPasses[CLASSIC_INTERACTION_BACKEND_VULKAN],
				view->backendHybridPasses[CLASSIC_INTERACTION_BACKEND_VULKAN] );
			for ( int lightIndex = 0; lightIndex < view->lightCount;
					++lightIndex ) {
				const classicInteractionDomainLight_t *light =
					R_ClassicInteractionDomain_ViewLight( *view, lightIndex );
				if ( light == NULL ) {
					continue;
				}
				for ( int receiverIndex = CLASSIC_INTERACTION_RECEIVER_LOCAL;
						receiverIndex <= CLASSIC_INTERACTION_RECEIVER_GLOBAL;
						++receiverIndex ) {
					const classicInteractionDomainReceiver_t receiver =
						static_cast<classicInteractionDomainReceiver_t>(
							receiverIndex );
					const classicInteractionDomainShadowMapPass_t *mapPass =
						R_ClassicInteractionDomain_LightShadowMapPass(
							*light, receiver );
					if ( mapPass == NULL ) {
						continue;
					}
					common->Printf(
						"Renderer shared interaction map view[%d] light=%d receiver=%s mode=%s class=%s cascades=%d alias=%d plan=%016llx generation=%u casters=%d+%d features=%d+%d+%d+%d hash=%016llx\n",
						viewIndex, lightIndex,
						ClassicInteractionDomainReceiver_Name( receiver ),
						ClassicInteractionDomainShadowMode_Name(
							mapPass->mode ),
						R_ShadowMapLightClassName( mapPass->lightClass ),
						mapPass->lightClass == SHADOWMAP_LIGHT_POINT
							? 6 : mapPass->projected.state.cascadeCount,
						mapPass->resourceAlias ? 1 : 0,
						static_cast<unsigned long long>(
							mapPass->resourcePlanId ),
						mapPass->resourceGeneration,
						mapPass->mappedCasterCount,
						mapPass->supplementCasterCount,
						mapPass->hasStaticCasters ? 1 : 0,
						mapPass->hasDynamicCasters ? 1 : 0,
						mapPass->hasAlphaCasters ? 1 : 0,
						mapPass->hasTranslucentCasters ? 1 : 0,
						static_cast<unsigned long long>( mapPass->hash ) );
				}
			}
		}
	}
	{
		const classicFogBlendDomainStats_t &fogBlend =
			R_ClassicFogBlendDomain_Stats();
		common->Printf(
			"classicFogBlendDomain requested=%d prepared=%d frameValid=%d overflow=%d status=%s views=%d ready=%d fallback=%d lights=%d fog=%d blend=%d noopLights=%d surfaces=%d global=%d local=%d deformReceivers=%d stages=%d active=%d inactive=%d noopStages=%d primitives=%d fogReceivers=%d fogCaps=%d blendDraws=%d noop=%d textures=%d hash=%016llx\n",
			r_rendererSharedWorldFogBlend.GetBool() ? 1 : 0,
			fogBlend.prepared ? 1 : 0,
			fogBlend.frameValid ? 1 : 0,
			fogBlend.overflow ? 1 : 0,
			fogBlend.status,
			fogBlend.fogBlendViews,
			fogBlend.readyViews,
			fogBlend.fallbackViews,
			fogBlend.lights,
			fogBlend.fogLights,
			fogBlend.blendLights,
			fogBlend.noopLights,
			fogBlend.surfaces,
			fogBlend.receiverSurfaces[
				CLASSIC_FOG_BLEND_RECEIVER_GLOBAL ],
			fogBlend.receiverSurfaces[
				CLASSIC_FOG_BLEND_RECEIVER_LOCAL ],
			fogBlend.materialDeformReceivers,
			fogBlend.lightStages,
			fogBlend.activeLightStages,
			fogBlend.inactiveLightStages,
			fogBlend.noopLightStages,
			fogBlend.primitives,
			fogBlend.fogReceiverPrimitives,
			fogBlend.fogFrustumPrimitives,
			fogBlend.blendPrimitives,
			fogBlend.noopPrimitives,
			fogBlend.textures,
			static_cast<unsigned long long>( fogBlend.hash ) );
		for ( int backendIndex = 0;
				backendIndex < CLASSIC_FOG_BLEND_BACKEND_COUNT;
				++backendIndex ) {
			const classicFogBlendDomainBackend_t backend =
				static_cast<classicFogBlendDomainBackend_t>( backendIndex );
			const classicFogBlendDomainBackendCoverage_t &coverage =
				fogBlend.backend[ backendIndex ];
			common->Printf(
				"classicFogBlendDomain backend=%s ownedViews=%d fallbackViews=%d ownedFogReceivers=%d ownedFogCaps=%d ownedBlend=%d ownedNoops=%d ownedNoopStages=%d ownedNoopLights=%d mismatches=%d duplicate=%d untracked=%d\n",
				ClassicFogBlendDomainBackend_Name( backend ),
				coverage.ownedViews,
				coverage.fallbackViews,
				coverage.ownedFogReceiverPrimitives,
				coverage.ownedFogFrustumPrimitives,
				coverage.ownedBlendPrimitives,
				coverage.ownedNoopPrimitives,
				coverage.ownedNoopLightStages,
				coverage.ownedNoopLights,
				coverage.coverageMismatches,
				coverage.duplicateReports,
				coverage.untrackedFallbacks );
		}
		for ( int viewIndex = 0;
				viewIndex < R_ClassicFogBlendDomain_NumViews(); ++viewIndex ) {
			const classicFogBlendDomainView_t *view =
				R_ClassicFogBlendDomain_ViewByIndex( viewIndex );
			if ( view == NULL ) {
				continue;
			}
			common->Printf(
				"classicFogBlendDomain view[%d] scene=%d pass=%d ready=%d failure=%s detail=%d drawPacket=%d light=%d receiver=%d stage=%d lights=%d/%d+%d surfaces=%d stages=%d/%d+%d primitives=%d drawable=%d fogReceivers=%d fogCaps=%d blendDraws=%d noop=%d noopStages=%d noopLights=%d hash=%016llx GL=%d/%s/%d Vulkan=%d/%s/%d\n",
				viewIndex,
				view->scenePacketIndex,
				view->fogBlendPassPacketIndex,
				view->ready ? 1 : 0,
				ClassicFogBlendDomainFailure_Name( view->failure ),
				view->failureDetail,
				view->failureDrawPacketIndex,
				view->failureLightOrdinal,
				view->failureReceiverOrdinal,
				view->failureStageIndex,
				view->lightCount,
				view->fogLightCount,
				view->blendLightCount,
				view->surfaceCount,
				view->lightStageCount,
				view->activeLightStageCount,
				view->inactiveLightStageCount,
				view->primitiveCount,
				view->drawablePrimitiveCount,
				view->fogReceiverPrimitiveCount,
				view->fogFrustumPrimitiveCount,
				view->blendPrimitiveCount,
				view->noopPrimitiveCount,
				view->noopLightStageCount,
				view->noopLightCount,
				static_cast<unsigned long long>( view->hash ),
				view->backendOutcome[ CLASSIC_FOG_BLEND_BACKEND_GL ],
				ClassicFogBlendDomainFailure_Name(
					view->backendFailure[ CLASSIC_FOG_BLEND_BACKEND_GL ] ),
				view->backendFailureDetail[ CLASSIC_FOG_BLEND_BACKEND_GL ],
				view->backendOutcome[ CLASSIC_FOG_BLEND_BACKEND_VULKAN ],
				ClassicFogBlendDomainFailure_Name(
					view->backendFailure[
						CLASSIC_FOG_BLEND_BACKEND_VULKAN ] ),
				view->backendFailureDetail[
					CLASSIC_FOG_BLEND_BACKEND_VULKAN ] );
		}
	}
	{
		const classicSubviewDomainStats_t &subview =
			R_ClassicSubviewDomain_Stats();
		common->Printf(
			"classicSubviewDomain requested=%d prepared=%d frameValid=%d overflow=%d status=%s scenes=%d subviews=%d captures=%d ready=%d fallback=%d nested=%d nestedTransactions=%d maxNestingDepth=%d directMirror=%d remote=%d mirror=%d reflection=%d refraction=%d xray=%d colorCubemap=%d depth2D=%d depthCubemap=%d hash=%016llx\n",
			r_rendererSharedSubview.GetBool() ? 1 : 0,
			subview.prepared ? 1 : 0,
			subview.frameValid ? 1 : 0,
			subview.overflow ? 1 : 0,
			subview.status,
			subview.sourceScenes,
			subview.subviewScenes,
			subview.capturePackets,
			subview.readyViews,
			subview.fallbackViews,
			subview.nestedViews,
			subview.nestedTransactions,
			subview.maxNestingDepth,
			subview.directMirrorViews,
			subview.remoteCameraViews,
			subview.mirrorViews,
			subview.reflectionViews,
			subview.refractionViews,
			subview.xrayViews,
			subview.colorCubemapCaptures,
			subview.depth2DCaptures,
			subview.depthCubemapCaptures,
			static_cast<unsigned long long>( subview.hash ) );
		for ( int backendIndex = 0;
				backendIndex < CLASSIC_SUBVIEW_DOMAIN_BACKEND_COUNT;
				++backendIndex ) {
			const classicSubviewDomainBackend_t backend =
				static_cast<classicSubviewDomainBackend_t>( backendIndex );
			const classicSubviewDomainBackendCoverage_t &coverage =
				subview.backend[ backendIndex ];
			common->Printf(
				"classicSubviewDomain backend=%s ownedViews=%d fallbackViews=%d nestedOwned=%d nestedTransactions=%d nestedFallback=%d nestedFallbackTransactions=%d directMirror=%d remote=%d mirror=%d reflection=%d refraction=%d xray=%d colorCubemap=%d depth2D=%d depthCubemap=%d mismatches=%d duplicate=%d untracked=%d\n",
				ClassicSubviewDomainBackend_Name( backend ),
				coverage.ownedViews,
				coverage.fallbackViews,
				coverage.ownedNestedViews,
				coverage.ownedNestedTransactions,
				coverage.fallbackNestedViews,
				coverage.fallbackNestedTransactions,
				coverage.ownedDirectMirrorViews,
				coverage.ownedRemoteCameraViews,
				coverage.ownedMirrorViews,
				coverage.ownedReflectionViews,
				coverage.ownedRefractionViews,
				coverage.ownedXrayViews,
				coverage.ownedColorCubemapCaptures,
				coverage.ownedDepth2DCaptures,
				coverage.ownedDepthCubemapCaptures,
				coverage.coverageMismatches,
				coverage.duplicateReports,
				coverage.untrackedFallbacks );
		}
		for ( int viewIndex = 0;
				viewIndex < R_ClassicSubviewDomain_NumViews(); ++viewIndex ) {
			const classicSubviewDomainView_t *view =
				R_ClassicSubviewDomain_ViewByIndex( viewIndex );
			if ( view == NULL ) {
				continue;
			}
			common->Printf(
				"classicSubviewDomain view[%d] scene=%d parent=%d parentView=%d root=%d depth=%d subtree=%d capture=%d kind=%s captureType=%s ready=%d failure=%s detail=%d captureImage=%s rect=%d,%d %dx%d cube=%d depth=%d hash=%016llx GL=%d/%s/%d Vulkan=%d/%s/%d\n",
				viewIndex,
				view->scenePacketIndex,
				view->parentScenePacketIndex,
				view->parentViewIndex,
				view->rootViewIndex,
				view->nestingDepth,
				view->subtreeViewCount,
				view->capturePacketIndex,
				ClassicSubviewDomainKind_Name( view->kind ),
				ClassicSubviewDomainCaptureType_Name( view->captureType ),
				view->ready ? 1 : 0,
				ClassicSubviewDomainFailure_Name( view->failure ),
				view->failureDetail,
				view->captureImage != NULL ? view->captureImage->GetName() : "<none>",
				view->captureX,
				view->captureY,
				view->captureWidth,
				view->captureHeight,
				view->captureCubeFace,
				view->captureCopyDepth ? 1 : 0,
				static_cast<unsigned long long>( view->hash ),
				view->backendOutcome[ CLASSIC_SUBVIEW_DOMAIN_BACKEND_GL ],
				ClassicSubviewDomainFailure_Name(
					view->backendFailure[ CLASSIC_SUBVIEW_DOMAIN_BACKEND_GL ] ),
				view->backendFailureDetail[ CLASSIC_SUBVIEW_DOMAIN_BACKEND_GL ],
				view->backendOutcome[ CLASSIC_SUBVIEW_DOMAIN_BACKEND_VULKAN ],
				ClassicSubviewDomainFailure_Name(
					view->backendFailure[
						CLASSIC_SUBVIEW_DOMAIN_BACKEND_VULKAN ] ),
				view->backendFailureDetail[
					CLASSIC_SUBVIEW_DOMAIN_BACKEND_VULKAN ] );
		}
	}
	common->Printf(
		"Modern quality: master=%d pbr=%d probes=%d clusteredDecals=%d froxel=%d ssr=%d ssgi=%d (master=0 is complete Milestone-F rollback)\n"
		"PBR materials: parser=1 modernLighting=1 effective=%d generatedLegacyFallback=%d inferLegacy=%d debug=%d\n",
		r_rendererModernQuality.GetBool() ? 1 : 0,
		r_pbrMaterials.GetBool() ? 1 : 0,
		r_rendererReflectionProbes.GetBool() ? 1 : 0,
		r_rendererClusteredDecals.GetBool() ? 1 : 0,
		r_rendererFroxelVolumetrics.GetBool() ? 1 : 0,
		r_rendererSSR.GetBool() ? 1 : 0,
		r_rendererSSGI.GetBool() ? 1 : 0,
		( r_rendererModernQuality.GetBool() && r_pbrMaterials.GetBool() ) ? 1 : 0,
		r_pbrGeneratedLegacyFallback.GetBool() ? 1 : 0,
		r_pbrInferFromLegacyMaterials.GetBool() ? 1 : 0,
		r_pbrDebug.GetInteger() );
	R_Volumetric_PrintStatus();
	R_ModernGLExecutor_PrintGfxInfo();
#ifndef OPENQ4_RENDERER_VK_MODULE
	RB_HDRPrintGfxInfo();
	// HDR display output is the Vulkan renderer's (VK-08); say so here rather
	// than leave a request silently without effect.
	common->Printf( "HDR output: requested=%d active=0 encoding=SDR reason=this renderer presents SDR (HDR display output needs r_renderApi vulkan)\n",
		r_hdrOutput.GetInteger() );
#endif
	R_ModernClusteredLighting_PrintGfxInfo();
	R_ModernShadowPlanner_PrintGfxInfo();
	{
		const rendererUploadStats_t &uploadStats = R_RendererUpload_Stats();
		common->Printf(
			"Renderer upload manager: frameStream=%s, staticAllocator=%d, buffers=%d index=%d, ring=%dKB, persistent=%d, mapRangeFallback=%d, staticLive=%d/%dKB, fences=%d/%d submitFailures=%d waits=%d timeouts=%d fallbacks=%d waitFailures=%d, legacyBridge=%d\n",
			uploadStats.dynamicFrameBridge ? "enabled" : "disabled",
			uploadStats.staticBufferAllocator ? 1 : 0,
			uploadStats.ringBufferCount,
			uploadStats.frameBufferIndex,
			uploadStats.ringSizeBytes / 1024,
			uploadStats.persistentMapped ? 1 : 0,
			uploadStats.mapRangeFallback ? 1 : 0,
			uploadStats.staticBuffersLive,
			uploadStats.staticBytesLive / 1024,
			uploadStats.frameFencesSubmitted,
			uploadStats.frameFencesRetired,
			uploadStats.frameFenceSubmissionFailures,
			uploadStats.frameFenceWaits,
			uploadStats.frameFenceTimeouts,
			uploadStats.frameFenceFallbacks,
			uploadStats.frameFenceWaitFailures,
			uploadStats.legacyBridge ? 1 : 0 );
	}

	if ( glConfig.allowARB2Path ) {
		common->Printf( "ARB2 path ENABLED%s\n", active[tr.backEndRenderer == BE_ARB2] );
	} else {
		common->Printf( "ARB2 path disabled\n" );
	}

	if ( glConfig.preferNV20Path && !glConfig.allowNV20Path ) {
		common->Printf( "Legacy NV20 compatibility preference detected, but no NV20 backend is available in this build\n" );
	}
	if ( glConfig.preferSimpleLighting ) {
		common->Printf( "Simple lighting compatibility mode preferred for this renderer\n" );
	}
	const bool appleGL21AutomaticInteractions =
		( RendererDriverQuirks_LastReport().flags & RENDERER_DRIVER_QUIRK_DISABLE_ARB2_INTERACTIONS ) != 0 &&
		r_appleARB2Interactions.GetInteger() == 0 && !glConfig.disableARB2Interactions;
	if ( appleGL21AutomaticInteractions ) {
		common->Printf( "Apple GL 2.1 automatic stock GLSL interactions active with simple ARB per-surface fallback\n" );
	}
	if ( glConfig.preferSimpleInteraction ) {
		common->Printf( appleGL21AutomaticInteractions
			? "Simple ARB interaction per-surface fallback armed for this renderer\n"
			: "Simple ARB interaction compatibility mode preferred for this renderer\n" );
	}
	if ( glConfig.disableARB2Interactions ) {
		common->Printf( "ARB2 light interaction compatibility bypass active for this renderer\n" );
	}

	//=============================

	common->Printf( "-------\n" );

	if ( r_finish.GetBool() ) {
		common->Printf( "Forcing glFinish\n" );
	} else {
		common->Printf( "glFinish not forced\n" );
	}

#ifdef _WIN32	
// WGL_EXT_swap_interval
typedef BOOL (WINAPI * PFNWGLSWAPINTERVALEXTPROC) (int interval);
extern	PFNWGLSWAPINTERVALEXTPROC wglSwapIntervalEXT;

	if ( r_swapInterval.GetInteger() && wglSwapIntervalEXT ) {
		common->Printf( "Forcing swapInterval %i\n", r_swapInterval.GetInteger() );
	} else {
		common->Printf( "swapInterval not forced\n" );
	}
#endif
	
	// the shadow pass gates on the core GL 2.0 glStencilOpSeparate entry point
	// plus wrap stencil ops, not on the legacy vendor extension strings
	bool tss = glStencilOpSeparate != NULL && tr.stencilIncr == GL_INCR_WRAP_EXT;

	if ( !r_useTwoSidedStencil.GetBool() && tss ) {
		common->Printf( "Two sided stencil available but disabled\n" );
	} else if ( !tss ) {
		common->Printf( "Two sided stencil not available\n" );
	} else if ( tss ) {
		common->Printf( "Using two sided stencil\n" );
	}

	if ( vertexCache.IsFast() ) {
		common->Printf( "Vertex cache is fast\n" );
	} else {
		common->Printf( "Vertex cache is SLOW\n" );
	}
}

/*
=================
R_VidRestart_f
=================
*/
static void R_ClearActiveRenderTextures( void ) {
	backEnd.renderTexture = NULL;
	backEnd.feedbackRenderTexture = NULL;
	tr.activeRenderTexture = NULL;
}

static void R_ShutdownRenderTargetsBeforeImagePurge( void ) {
	// an OpenXR session shares this context's images; it closes first
	if ( glConfig.isInitialized ) {
		R_RendererModule_RendererDeviceEvent( RENDER_DEVICE_STOPPING );
	}
	R_ClearActiveRenderTextures();
	if ( glConfig.isInitialized ) {
		idRenderTexture::BindNull();
	}

	// Render textures keep pointers to idImage objects. Destroy/reset every
	// GL render-target owner before image purge or full renderer teardown can
	// invalidate those images.
	tr.ShutdownSpecialEffects();
	RB_ShutdownScenePostProcess();
	RB_ShutdownShadowMapResources();
	R_VR_DestroyTargets();
	tr.ProcessPendingRenderTextureDeletes();
	R_ClearActiveRenderTextures();
}

static void R_ShutdownDeviceForRestart( void ) {
	R_RenderThread_Shutdown();
	// The save preview and the video capture ring hold buffer names and
	// fences of this device. Kept across the restart, they named whatever
	// the new device gave the same numbers to (a vertex buffer, usually):
	// the next captured frame was read into it, and a size change
	// reallocated it. Release them while the device that made them is
	// current, as ShutdownOpenGL does; a recording asks for its ring again
	// with its next frame.
	tr.CancelSavePreview();
	tr.EndVideoCapture();
	R_ShutdownRenderTargetsBeforeImagePurge();

	// Input is tied to the native window/context lifecycle.
	Sys_ShutdownInput();

	// Release cached faces and metrics, but retain atlas pixels for the image
	// generators used during context restoration. The UI refresh then rebuilds
	// the fonts at the new viewport scale and codepage.
	R_DoneFreeType( true );

	// Force image/object handles to rebuild against the new context.
	globalImages->PurgeAllImages();
	R_ShutdownFrameData();
	R_RendererMetrics_ShutdownGpuTimers();
	R_ClassicGuiDomain_ResetFrame();
	R_ClassicCinematicPostDomain_ResetFrame();
	R_ClassicSpecialFrameDomain_ResetFrame();
	R_ClassicWorldAmbientDomain_ResetFrame();
	R_ClassicInteractionDomain_ResetFrame();
	R_ClassicFogBlendDomain_ResetFrame();
	R_ClassicSubviewDomain_ResetFrame();
	R_MaterialResourceTable_Shutdown();
	R_RenderGraphResources_Shutdown();
	R_ModernGLExecutor_Shutdown();
	R_GpuSkinning_ContractShutdown();
	R_RendererUpload_Shutdown();
	RendererBootstrap_Shutdown();
	R_PurgeFramebufferCopyFBOs();
	R_GLDebugOutput_Shutdown();
	GLimp_Shutdown();
	glConfig.isInitialized = false;
	R_ClearActiveRenderTextures();
}

static void R_PerformFullVidRestart( bool forceWindow ) {
#if defined( __APPLE__ ) && TARGET_OS_IPHONE
	// vid_restart runs on the engine thread. UIKit windows and SDL video must
	// stay on the main thread, so keep the window and rebuild only the device,
	// as a game-module swap does.
	{
		struct PreserveWindowScope {
			PreserveWindowScope() { GLimp_PreserveWindowOnShutdown( true ); }
			~PreserveWindowScope() { GLimp_PreserveWindowOnShutdown( false ); }
		} preserveWindow;
		R_ShutdownDeviceForRestart();
	}
#else
	R_ShutdownDeviceForRestart();
#endif

	const bool latchedFullscreen = cvarSystem->GetCVarBool( "r_fullscreen" );
	if ( forceWindow ) {
		cvarSystem->SetCVarBool( "r_fullscreen", false );
	}

	// Use the same backend-aware device startup as initial initialization.
	// The low-level GL initializer cannot recreate a Vulkan device.
	tr.InitOpenGL();
	cvarSystem->SetCVarBool( "r_fullscreen", latchedFullscreen );
	R_ClearActiveRenderTextures();

	R_InitFreeType();
	R_RefreshConsoleFontAtlas();
}

static bool R_TryFullVidRestartInternal( const renderWindowRequest_t *request, bool forceWindow, char *error, int errorSize ) {
	R_RenderThread_Sync( "display restart" );
	if ( error != NULL && errorSize > 0 ) error[0] = '\0';
	if ( r_recoverableRendererRestart ) return R_RendererRestartError( error, errorSize, "A renderer restart is already in progress" );
	if ( globalImages == NULL || renderModelManager == NULL || ( !glConfig.isInitialized && !r_recoverableRendererRestore ) )
		return R_RendererRestartError( error, errorSize, "A recoverable restart requires a running renderer or a failed restart to restore" );
	if ( glConfig.isInitialized && ( frameData == NULL || frameData->cmdHead == NULL ||
		frameData->cmdHead->commandId != RC_NOP || frameData->cmdHead->next != NULL ) )
		return R_RendererRestartError( error, errorSize, "Renderer commands must be submitted before restarting" );
	struct Scope {
		Scope( const renderWindowRequest_t *request, bool forceWindow ) {
			r_recoverableRendererRestart = true; r_forceWindowRendererRestart = forceWindow; r_recoverableWindowRequest = request;
		}
		~Scope() { r_recoverableRendererRestart = false; r_forceWindowRendererRestart = false; r_recoverableWindowRequest = NULL; }
	} scope( request, forceWindow );
	int width = 0, height = 0;
	if ( !R_GetInitialWindowSize( r_fullscreen.GetBool(), &width, &height ) )
		return R_RendererRestartError( error, errorSize, "Requested display dimensions are invalid or unavailable" );
	const int samples = request != NULL ? request->parms.multiSamples : r_multiSamples.GetInteger();
	const int refresh = request != NULL ? request->parms.displayHz : r_displayRefresh.GetInteger();
	if ( samples != R_NormalizeMultiSamplesValue( samples ) || refresh < 0 || refresh > 1000 )
		return R_RendererRestartError( error, errorSize, "Requested display samples or refresh rate are invalid" );
	if ( request != NULL && ( request->displayIndex < -1 || request->swapInterval < -1 || request->swapInterval > 1 ||
		request->parms.stereo || ( request->parms.hiddenWindow && ( request->parms.fullScreen || request->parms.borderless ) ) ||
		( request->parms.fullScreen && request->parms.borderless ) ) )
		return R_RendererRestartError( error, errorSize, "Requested display policy is invalid" );

	// Once teardown starts, failure deliberately leaves no renderable context.
	// The caller owns the saved display/CVar state and chooses the restore; this
	// route never substitutes a mode or invokes startup's fatal-error policy.
	renderDisplayPresentation_t before = {};
	R_GetDisplayPresentation( &before );
	r_recoverableRendererRestore = true;
	try {
		R_RendererMetrics_ResetGpuFrameTiming( "recoverable vid_restart" );
		Sys_GrabMouseCursor( false );
		renderModelManager->FreeModelVertexCaches();
		R_FreeDerivedData();
		if ( frameData != NULL ) { R_ToggleSmpFrame(); R_ToggleSmpFrame(); }
		vertexCache.PurgeAll();
		R_ClearRetainedSnapshotStreams();
		if ( !R_ImagePolicyBeforeTeardown( error, errorSize ) ) R_RejectRecoverableRendererRestart( error );
		R_ShutdownDeviceForRestart();
		tr.viewDef = NULL; tr.primaryView = NULL; backEnd.viewDef = NULL;
		R_ImagePolicyBeginDeviceReload();
		if ( R_InitRendererDevice( false, forceWindow, error, errorSize ) ) {
			if ( !R_ImagePolicyAfterDeviceReload( error, errorSize ) ) R_RejectRecoverableRendererRestart( error );
			R_ClearActiveRenderTextures();
			R_InitFreeType();
			R_RefreshConsoleFontAtlas();
#ifndef OPENQ4_RENDERER_VK_MODULE
			if ( !GLimp_EnsureActiveContext( "recoverable renderer resource reload" ) || glGetError() != GL_NO_ERROR )
				R_RejectRecoverableRendererRestart( "OpenGL context or font resource reload failed" );
#endif
			tr.viewCount++;
			R_RegenerateWorld_f( idCmdArgs() );
			if ( R_ImagePolicyActive() && session != NULL ) session->SetPlayingSoundWorld();
			if ( !R_ImagePolicyFinish( error, errorSize ) ) R_RejectRecoverableRendererRestart( error );
			// Publish only after every renderer/font/world dependency is ready.
			tr.videoRestartCount = tr.videoRestartCount < 0x7fffffff ? tr.videoRestartCount + 1 : 1;
			if ( !R_ImagePolicyActive() && session != NULL ) session->SetPlayingSoundWorld();
			r_recoverableRendererRestore = false;
			return true;
		}
	} catch ( const rendererRestartFailure_t &failure ) {
		R_RendererRestartError( error, errorSize, failure.reason.c_str() );
	}
	// Expected device/program refusal reaches here without Common::Error or
	// Session shutdown. Global allocation exhaustion/corruption is not caught.
	R_ShutdownDeviceForRestart();
	tr.viewDef = NULL; tr.primaryView = NULL; backEnd.viewDef = NULL;
	renderDisplayPresentation_t failed = {};
	R_GetDisplayPresentation( &failed );
	if ( failed.failureSequence == before.failureSequence ) R_DisplayPresentationFailed( RDP_INIT_FAILED );
	return false;
}

bool R_TryFullVidRestart( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( R_ImagePolicyActive() ) { R_ImagePolicyObserveError( "Reentrant display restart during image policy work" ); return R_RendererRestartError( error, errorSize, "Image policy restart is active" ); }
	if ( request == NULL ) return R_RendererRestartError( error, errorSize, "A display request is required" );
	const renderWindowRequest_t immutable = *request;
	return R_TryFullVidRestartInternal( &immutable, false, error, errorSize );
}

bool R_TryFullVidRestartForImagePolicy( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( !R_ImagePolicyActive() || !R_ImagePolicyOperationAllowed() || !request ) return R_RendererRestartError( error, errorSize, "No active image policy request" );
	return R_TryFullVidRestartInternal( request, false, error, errorSize );
}

bool R_TryInitializeDisplay( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( R_ImagePolicyActive() ) { R_ImagePolicyObserveError( "Reentrant initial display during image policy work" ); return R_RendererRestartError( error, errorSize, "Image policy restart is active" ); }
	if ( error != NULL && errorSize > 0 ) error[0] = '\0';
	if ( request == NULL ) return R_RendererRestartError( error, errorSize, "A display request is required" );
	if ( r_recoverableRendererRestart ) return R_RendererRestartError( error, errorSize, "A renderer device operation is already in progress" );
	if ( !r_initialRendererDevicePending || globalImages == NULL || renderModelManager == NULL ||
		glConfig.isInitialized || r_recoverableRendererRestore || frameData != NULL ||
		tr.worlds.Num() != 0 || tr.primaryWorld != NULL || tr.viewDef != NULL || tr.primaryView != NULL || backEnd.viewDef != NULL )
		return R_RendererRestartError( error, errorSize, "Strict initial display requires an initialized renderer before its first device or world" );
	const renderWindowRequest_t immutable = *request;
	struct Scope {
		explicit Scope( const renderWindowRequest_t *request ) {
			r_recoverableRendererRestart = true; r_forceWindowRendererRestart = false; r_recoverableWindowRequest = request;
		}
		~Scope() { r_recoverableRendererRestart = false; r_forceWindowRendererRestart = false; r_recoverableWindowRequest = NULL; }
	} scope( &immutable );
	int width = 0, height = 0;
	if ( !R_GetInitialWindowSize( immutable.parms.fullScreen, &width, &height ) )
		return R_RendererRestartError( error, errorSize, "Requested display dimensions are invalid or unavailable" );
	if ( immutable.parms.multiSamples != R_NormalizeMultiSamplesValue( immutable.parms.multiSamples ) ||
		immutable.parms.displayHz < 0 || immutable.parms.displayHz > 1000 )
		return R_RendererRestartError( error, errorSize, "Requested display samples or refresh rate are invalid" );
	if ( immutable.displayIndex < -1 || immutable.swapInterval < -1 || immutable.swapInterval > 1 ||
		immutable.parms.stereo || ( immutable.parms.hiddenWindow && ( immutable.parms.fullScreen || immutable.parms.borderless ) ) ||
		( immutable.parms.fullScreen && immutable.parms.borderless ) )
		return R_RendererRestartError( error, errorSize, "Requested display policy is invalid" );

	renderDisplayPresentation_t before = {};
	R_GetDisplayPresentation( &before );
	try {
		// This is initial resource creation, not a restart. Init already built the
		// CPU-side images/models; no world, session sound or UI font atlas exists.
		// The shared device helper publishes no successful presentation here.
		if ( R_InitRendererDevice( false, false, error, errorSize ) ) return true;
	} catch ( const rendererRestartFailure_t &failure ) {
		R_RendererRestartError( error, errorSize, failure.reason.c_str() );
	}
	R_ShutdownDeviceForRestart();
	tr.viewDef = NULL; tr.primaryView = NULL; backEnd.viewDef = NULL;
	renderDisplayPresentation_t failed = {};
	R_GetDisplayPresentation( &failed );
	if ( failed.failureSequence == before.failureSequence ) R_DisplayPresentationFailed( RDP_INIT_FAILED );
	return false;
}

static GLenum R_ClearPendingGLErrors( void ) {
	GLenum err = GL_NO_ERROR;
	GLenum lastErr = GL_NO_ERROR;
	while ( ( err = glGetError() ) != GL_NO_ERROR ) {
		lastErr = err;
	}
	return lastErr;
}

/*
=================
R_TryDisplayTransition

Applies a strict display request to the running device. The window changes
mode, size, display, borders or swap interval in place: OpenGL keeps its
context and Vulkan rebuilds its swapchain. Every image, buffer and font atlas
and the world's derived data stay, which is what a full restart spends its
time rebuilding, and videoRestartCount stays where it was.

The request is refused before anything changes when it needs a new device: a
window's sample count is fixed when its context is created. A failure once the
window has started to change leaves the device running; the caller restores
the display it captured, or restarts the device on the request.
=================
*/
bool R_TryDisplayTransition( const renderWindowRequest_t *request, char *error, int errorSize ) {
	if ( R_ImagePolicyActive() ) { R_ImagePolicyObserveError( "Reentrant display transition during image policy work" ); return R_RendererRestartError( error, errorSize, "Image policy restart is active" ); }
	if ( error != NULL && errorSize > 0 ) error[0] = '\0';
	if ( request == NULL ) return R_RendererRestartError( error, errorSize, "A display request is required" );
	R_RenderThread_Sync( "display transition" );
	if ( r_recoverableRendererRestart ) return R_RendererRestartError( error, errorSize, "A renderer device operation is already in progress" );
	if ( !glConfig.isInitialized || r_recoverableRendererRestore || frameData == NULL || frameData->cmdHead == NULL ||
		frameData->cmdHead->commandId != RC_NOP || frameData->cmdHead->next != NULL )
		return R_RendererRestartError( error, errorSize, "A display transition requires a running renderer with its commands submitted" );
	const renderWindowRequest_t immutable = *request;
	if ( immutable.parms.multiSamples != R_NormalizeMultiSamplesValue( immutable.parms.multiSamples ) ||
		immutable.parms.displayHz < 0 || immutable.parms.displayHz > 1000 )
		return R_RendererRestartError( error, errorSize, "Requested display samples or refresh rate are invalid" );
	if ( immutable.displayIndex < -1 || immutable.swapInterval < -1 || immutable.swapInterval > 1 ||
		immutable.parms.stereo || ( immutable.parms.hiddenWindow && ( immutable.parms.fullScreen || immutable.parms.borderless ) ) ||
		( immutable.parms.fullScreen && immutable.parms.borderless ) )
		return R_RendererRestartError( error, errorSize, "Requested display policy is invalid" );
	renderDisplayPresentation_t before = {};
	R_GetDisplayPresentation( &before );
	if ( !before.available || !( before.parametersValid & RDP_PARAMETER_SAMPLES ) || before.samples != immutable.parms.multiSamples )
		return R_RendererRestartError( error, errorSize, "The requested window samples need a new device" );

	struct Scope {
		explicit Scope( const renderWindowRequest_t *request ) {
			r_recoverableRendererRestart = true; r_forceWindowRendererRestart = false; r_recoverableWindowRequest = request;
		}
		~Scope() { r_recoverableRendererRestart = false; r_forceWindowRendererRestart = false; r_recoverableWindowRequest = NULL; }
	} scope( &immutable );
	glimpParms_t parms;
	parms.width = immutable.parms.width;
	parms.height = immutable.parms.height;
	parms.fullScreen = immutable.parms.fullScreen;
	parms.borderless = immutable.parms.borderless;
	parms.hiddenWindow = immutable.parms.hiddenWindow;
	parms.displayHz = immutable.parms.displayHz;
	parms.multiSamples = immutable.parms.multiSamples;
	parms.stereo = false;
	bool applied = false;
	try {
		// Inside the scope both back ends apply the strict request and its swap
		// interval, and report a new presentation generation.
		applied = GLimp_SetScreenParms( parms );
	} catch ( const rendererRestartFailure_t &failure ) {
		return R_RendererRestartError( error, errorSize, failure.reason.c_str() );
	}
	if ( !applied ) return R_RendererRestartError( error, errorSize, "The running device could not take the requested display" );
	(void)R_ClearPendingGLErrors();
	// The context survived, but the UI viewport may have changed. Re-rasterise
	// the fixed-cell sheet at the new display scale.
	//
	// videoRestartCount does not advance: it tells its readers that every GPU
	// resource was lost, and none was. The retained interface answers it by
	// shutting down and reloading every document, which held the first frame
	// after a transition for seconds (and for over half a minute on a busy
	// machine). Whatever depends on the output size already follows the size
	// itself, as it does when the window is resized by hand; the caller
	// re-rasterises the classic GUI fonts, which are sized for the display.
	R_RefreshConsoleFontAtlas();
	return true;
}

void R_VidRestart_f( const idCmdArgs &args ) {
	R_RenderThread_Sync( "vid_restart" );
	int	err;

	// if OpenGL isn't started, do nothing
	if ( !glConfig.isInitialized ) {
		return;
	}
	R_RendererMetrics_ResetGpuFrameTiming( "vid_restart" );

	bool full = true;
	bool forceWindow = false;
	for ( int i = 1 ; i < args.Argc() ; i++ ) {
		if ( idStr::Icmp( args.Argv( i ), "partial" ) == 0 ) {
			full = false;
			continue;
		}
		if ( idStr::Icmp( args.Argv( i ), "windowed" ) == 0 ) {
			forceWindow = true;
			continue;
		}
	}

	R_NormalizeDisplayCvars();

	// this could take a while, so give them the cursor back ASAP
	Sys_GrabMouseCursor( false );

	// dump ambient caches
	renderModelManager->FreeModelVertexCaches();

	// free any current world interaction surfaces and vertex caches
	R_FreeDerivedData();

	// make sure the defered frees are actually freed
	R_ToggleSmpFrame();
	R_ToggleSmpFrame();

	// free the vertex caches so they will be regenerated again
	vertexCache.PurgeAll();
	// the overlap snapshot's retained versions were keyed by those caches
	R_ClearRetainedSnapshotStreams();

	if ( full ) {
		R_PerformFullVidRestart( forceWindow );
	} else {
		glimpParms_t	parms;
		parms.hiddenWindow = r_hiddenWindow.GetBool();
		parms.fullScreen = ( forceWindow || parms.hiddenWindow ) ? false : r_fullscreen.GetBool();
		if ( parms.fullScreen ) {
			R_GetModeInfo( &parms.width, &parms.height, r_mode.GetInteger() );
		} else {
			R_GetWindowedModeInfo( &parms.width, &parms.height );
		}
		parms.borderless = !parms.hiddenWindow && !parms.fullScreen && r_borderless.GetBool();
		parms.displayHz = r_displayRefresh.GetInteger();
		// the window keeps the samples its device gave it
		parms.multiSamples = r_windowCarriesMultisampling ? r_multiSamples.GetInteger() : 0;
		parms.stereo = false;
		if ( !GLimp_SetScreenParms( parms ) ) {
			common->Printf( "^3vid_restart partial failed, retrying full restart\n" );
			R_PerformFullVidRestart( forceWindow );
		} else {
			(void)R_ClearPendingGLErrors();
			// The context survived, but a mode change can alter the UI viewport.
			// Re-rasterise the fixed-cell sheet at the new display scale; cached
			// GUI fonts refresh lazily from videoRestartCount below.
			R_RefreshConsoleFontAtlas();
		}
	}

	// Mark a renderer restart generation so higher-level systems can rebuild
	// restart-sensitive resources (for example custom game render targets).
	if ( tr.videoRestartCount < 0x7fffffff ) {
		tr.videoRestartCount++;
	} else {
		tr.videoRestartCount = 1;
	}


	// make sure the regeneration doesn't use anything no longer valid
	tr.viewCount++;
	tr.viewDef = NULL;

	// regenerate all necessary interactions
	R_RegenerateWorld_f( idCmdArgs() );

	// check for problems
	GLimp_ActivateContext();
	err = glGetError();
	if ( err != GL_NO_ERROR ) {
		common->Printf( "glGetError() = 0x%x\n", err );
	}

	if ( session != NULL ) {
		session->SetPlayingSoundWorld();
	}

	// start sound playing again
	soundSystem->SetMute( false );
}


/*
=================
R_InitMaterials
=================
*/
void R_InitMaterials( void ) {
	tr.defaultMaterial = declManager->FindMaterial( "_default", false );
	if ( !tr.defaultMaterial ) {
		common->Printf( "Renderer default material: using generated internal fallback for missing _default material decl\n" );
		tr.defaultMaterial = declManager->FindMaterial( "_default" );
	}
	if ( !tr.defaultMaterial ) {
		common->FatalError( "_default material fallback not available" );
	}
	declManager->FindMaterial( "_default", false );

	// needed by R_DeriveLightData
	declManager->FindMaterial( "lights/defaultPointLight" );
	declManager->FindMaterial( "lights/defaultProjectedLight" );
	declManager->FindMaterial( "gfx/lights/flashlight" );

	// Session wipes are used during map transitions after the level-load
	// precache window has closed.
	declManager->FindMaterial( "gfx/wipes/fade" );
	declManager->FindMaterial( "gfx/wipes/fade_blend" );
}


/*
=================
R_SizeUp_f

Keybinding command
=================
*/
static void R_SizeUp_f( const idCmdArgs &args ) {
	if ( r_screenFraction.GetInteger() + 10 > 200 ) {
		r_screenFraction.SetInteger( 200 );
	} else {
		r_screenFraction.SetInteger( r_screenFraction.GetInteger() + 10 );
	}
}


/*
=================
R_SizeDown_f

Keybinding command
=================
*/
static void R_SizeDown_f( const idCmdArgs &args ) {
	if ( r_screenFraction.GetInteger() - 10 < 10 ) {
		r_screenFraction.SetInteger( 10 );
	} else {
		r_screenFraction.SetInteger( r_screenFraction.GetInteger() - 10 );
	}
}


/*
===============
TouchGui_f

  this is called from the main thread
===============
*/
void R_TouchGui_f( const idCmdArgs &args ) {
	const char	*gui = args.Argv( 1 );

	if ( !gui[0] ) {
		common->Printf( "USAGE: touchGui <guiName>\n" );
		return;
	}

	common->Printf( "touchGui %s\n", gui );
	session->UpdateScreen();
	uiManager->Touch( gui );
}

/*
=================
R_InitCvars
=================
*/
void R_InitCvars( void ) {
	// update latched cvars here
}

/*
==================
R_MigrateLegacyShadowMapContactQuality

Renderer cvars are registered by Init before the archived config and autoexec
files run. Perform value-based migrations at device startup after those files
and the initial StartupVariable pass, or an existing profile would be marked
migrated while the compiled defaults were still visible. Common's later
AddStartupCommands replay intentionally leaves explicit command-line +set
values authoritative over the migrated archive.
==================
*/
static void R_MigrateLegacyShadowMapContactQuality( void ) {
	if ( !r_shadowMapContactQualityMigrated.GetBool() ) {
		// Preserve customized profiles. Only replace the complete legacy tuple,
		// whose wide filters and caster slope offset blurred contact shadows and
		// amplified the old far-shell detachment.
		const bool legacyShadowQualityDefaults =
			idMath::Fabs( r_shadowMapFilterRadius.GetFloat() - 2.0f ) < 0.0001f &&
			idMath::Fabs( r_shadowMapPointFilterRadius.GetFloat() - 2.5f ) < 0.0001f &&
			r_shadowMapFilterTaps.GetInteger() == 13 &&
			r_shadowMapPointFilterTaps.GetInteger() == 13 &&
			idMath::Fabs( r_shadowMapPolygonFactor.GetFloat() - 0.75f ) < 0.0001f;
		if ( legacyShadowQualityDefaults ) {
			common->Printf( "Migrating legacy shadow-map defaults: restoring contact detail and balanced filtering\n" );
			r_shadowMapFilterRadius.SetFloat( 0.75f );
			r_shadowMapPointFilterRadius.SetFloat( 1.0f );
			r_shadowMapFilterTaps.SetInteger( 9 );
			r_shadowMapPointFilterTaps.SetInteger( 9 );
			r_shadowMapPolygonFactor.SetFloat( 0.25f );
		}
		r_shadowMapContactQualityMigrated.SetBool( true );
	}
}

/*
==================
R_MigrateLegacyShadowMapPointCacheSize

The point cache held twelve cubes, a third of the point lights one dense stock
view shows; every light past the twelfth re-rendered six faces each frame. An
archived profile keeps that twelve, so move exactly the old default once; any
other count is a player's choice and is kept.
==================
*/
static void R_MigrateLegacyShadowMapPointCacheSize( void ) {
	if ( r_shadowMapPointCacheDefaultsMigrated.GetBool() ) {
		return;
	}
	if ( r_shadowMapPointCacheSize.GetInteger() == 12 ) {
		common->Printf( "Migrating the legacy point shadow cache: 64 slots within r_shadowMapPointCacheMegs\n" );
		r_shadowMapPointCacheSize.SetInteger( 64 );
	}
	r_shadowMapPointCacheDefaultsMigrated.SetBool( true );
}

/*
==================
R_MigrateLegacyShadowMapFilterDefaults

Projected shadow maps now default to PCSS-lite with a 2 texel minimum radius.
Every archived profile carries the filter cvars, so one still holding the old
fixed-PCF pair (radius 0.75, mode 0) would never see the new defaults. Move
that exact pair once; any other combination is a player's choice and is kept.
Runs after the contact-quality migration, which can itself leave the old pair.
==================
*/
static void R_MigrateLegacyShadowMapFilterDefaults( void ) {
	// the other shadow default that moved; it keeps its own one-time flag
	R_MigrateLegacyShadowMapPointCacheSize();
	if ( r_shadowMapFilterDefaultsMigrated.GetBool() ) {
		return;
	}
	if ( idMath::Fabs( r_shadowMapFilterRadius.GetFloat() - 0.75f ) < 0.0001f &&
		r_shadowMapFilterMode.GetInteger() == 0 ) {
		common->Printf( "Migrating legacy projected shadow filtering: PCSS-lite with a 2 texel minimum radius\n" );
		r_shadowMapFilterRadius.SetFloat( 2.0f );
		r_shadowMapFilterMode.SetInteger( 2 );
	}
	r_shadowMapFilterDefaultsMigrated.SetBool( true );
}

/*
==================
R_MigrateLegacyPBRMaterialsDefault

PBR materials now default on: they change only content that ships
PBR-authored materials, never stock surfaces. Every archived profile carries
r_pbrMaterials, so one saved under the old default (0) would never see the
new one. Turn it on once; a later 0 is a player's choice and is kept.
==================
*/
static void R_MigrateLegacyPBRMaterialsDefault( void ) {
	if ( r_pbrMaterialsDefaultMigrated.GetBool() ) {
		return;
	}
	if ( !r_pbrMaterials.GetBool() ) {
		common->Printf( "Migrating the legacy PBR material default: PBR-authored materials on\n" );
		r_pbrMaterials.SetBool( true );
	}
	r_pbrMaterialsDefaultMigrated.SetBool( true );
}

/*
==================
R_MigrateLegacyTemporalAADefault

Temporal AA now defaults to automatic (r_temporalAA 2): it upscales only
when the 3D scene renders below native resolution, where it replaces a
bilinear stretch, and stays off at native resolution. A profile saved under
the old default (0) would never see that, so move it once; a later 0 is a
player's choice and is kept.
==================
*/
static void R_MigrateLegacyTemporalAADefault( void ) {
	if ( r_temporalAADefaultMigrated.GetBool() ) {
		return;
	}
	if ( r_temporalAA.GetInteger() == 0 ) {
		common->Printf( "Migrating the legacy temporal AA default: temporal upscaling below native resolution\n" );
		r_temporalAA.SetInteger( 2 );
	}
	r_temporalAADefaultMigrated.SetBool( true );
}

/*
=================
R_InitCommands
=================
*/
void R_InitCommands( void ) {
	cmdSystem->AddCommand( "lightGridPackTest", R_LightGridPackTest_f, CMD_FL_RENDERER, "loads every map's .lightgridpack (or the named maps') as a map load does and reports whether each is accepted with all its chunks" );
	cmdSystem->AddCommand( "lightGridPackLoose", R_LightGridPackLoose_f, CMD_FL_RENDERER, "packs a map's existing loose .lightgrid and save-path atlases into a .lightgridpack without baking" );
	cmdSystem->AddCommand( "sizeUp", R_SizeUp_f, CMD_FL_RENDERER, "makes the rendered view larger" );
	cmdSystem->AddCommand( "sizeDown", R_SizeDown_f, CMD_FL_RENDERER, "makes the rendered view smaller" );
	cmdSystem->AddCommand( "reloadGuis", R_ReloadGuis_f, CMD_FL_RENDERER, "reloads guis" );
	cmdSystem->AddCommand( "listGuis", R_ListGuis_f, CMD_FL_RENDERER, "lists guis" );
	cmdSystem->AddCommand( "touchGui", R_TouchGui_f, CMD_FL_RENDERER, "touches a gui" );
	cmdSystem->AddCommand( "guiTraceProbe", R_GuiTraceProbe_f, CMD_FL_RENDERER, "diagnostic: GuiTrace every in-world gui surface and report hits" );
	cmdSystem->AddCommand( "screenshot", R_ScreenShot_f, CMD_FL_RENDERER, "takes a screenshot" );
	cmdSystem->AddCommand( "levelshot", R_LevelShot_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "captures a 5-tile levelshot set" );
	cmdSystem->AddCommand( "levelshotProbe", R_LevelShotProbe_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "renders the camera probes queued in a request file, for levelshot pose tools" );
	cmdSystem->AddCommand( "envshot", R_EnvShot_f, CMD_FL_RENDERER, "takes an environment shot" );
	cmdSystem->AddCommand( "bakeReflectionProbes", R_BakeReflectionProbes_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "captures each reflection probe light's cube map from the current map and reloads it: [size 16-256] [blends]" );
	cmdSystem->AddCommand( "makeAmbientMap", R_MakeAmbientMap_f, CMD_FL_RENDERER|CMD_FL_CHEAT, "makes an ambient map" );
	cmdSystem->AddCommand( "benchmark", R_Benchmark_f, CMD_FL_RENDERER, "benchmark" );
	cmdSystem->AddCommand( "gfxInfo", GfxInfo_f, CMD_FL_RENDERER, "show graphics info" );
	cmdSystem->AddCommand( "rendererTierSelfTest", R_RendererTierSelfTest_f, CMD_FL_RENDERER, "run renderer tier-selection self tests" );
	cmdSystem->AddCommand( "rendererTierContractSelfTest", R_RendererTierContractSelfTest_f, CMD_FL_RENDERER, "run renderer tier workload-contract self tests" );
	cmdSystem->AddCommand( "rendererContextLadderSelfTest", R_RendererContextLadderSelfTest_f, CMD_FL_RENDERER, "run renderer context ladder self tests" );
	cmdSystem->AddCommand( "rendererCompatibilityGatesSelfTest", R_RendererCompatibilityGatesSelfTest_f, CMD_FL_RENDERER, "run renderer driver-quirk and fallback-gate self tests" );
	cmdSystem->AddCommand( "rendererBenchmarkSelfTest", R_RendererBenchmarkSelfTest_f, CMD_FL_RENDERER, "run renderer benchmark capture and percentile self tests" );
	cmdSystem->AddCommand( "rendererDefaultPromotionSelfTest", R_RendererDefaultPromotionSelfTest_f, CMD_FL_RENDERER, "run renderer default-promotion gate self tests" );
	cmdSystem->AddCommand( "rendererDefaultSafetySelfTest", R_RendererDefaultSafetySelfTest_f, CMD_FL_RENDERER, "run renderer conservative-default safety self tests" );
	cmdSystem->AddCommand( "rendererBenchmarkCapture", R_RendererBenchmarkCapture_f, CMD_FL_RENDERER, "print renderer benchmark summary; optional relative CSV path writes retained frame timings" );
	cmdSystem->AddCommand( "rendererUploadSelfTest", R_RendererUploadSelfTest_f, CMD_FL_RENDERER, "run renderer upload stream self tests" );
	cmdSystem->AddCommand( "rendererGpuSkinningSelfTest", R_RendererGpuSkinningSelfTest_f, CMD_FL_RENDERER, "run renderer GPU skinning contract self tests" );
	cmdSystem->AddCommand( "rendererMd5RefinementStatus", R_Md5Refinement_Status_f, CMD_FL_RENDERER, "report shape-preserving MD5 character mesh refinement status and loaded model counts" );
	cmdSystem->AddCommand( "rendererContractsSelfTest", R_RendererContractsSelfTest_f, CMD_FL_RENDERER, "run renderer layout and buffer contract self tests" );
#ifdef OPENQ4_RENDERER_VK_MODULE
	extern void R_RendererVulkanRenderTargetsSelfTest_f( const idCmdArgs &args );
	extern void R_RendererVulkanHDRInfo_f( const idCmdArgs &args );
	extern void R_RendererVulkanHDRSelfTest_f( const idCmdArgs &args );
	extern void R_RendererVulkanHDROutputCapture_f( const idCmdArgs &args );
	extern void R_RendererVulkanTemporalMotionSelfTest_f( const idCmdArgs &args );
	extern void R_RendererVulkanMemoryInfo_f( const idCmdArgs &args );
	extern void R_RendererVulkanPresentTiming_f( const idCmdArgs &args );
	extern void R_RendererVulkanRTInfo_f( const idCmdArgs &args );
	extern void R_RTResetAccumulation_f( const idCmdArgs &args );
	cmdSystem->AddCommand( "rendererPresentTiming", R_RendererVulkanPresentTiming_f,
			CMD_FL_RENDERER, "when frames reached the display since the last 'rendererPresentTiming reset' (r_vkPresentTiming 1, VK_KHR_present_wait)" );
	cmdSystem->AddCommand( "rendererVulkanTemporalMotionSelfTest", R_RendererVulkanTemporalMotionSelfTest_f,
			CMD_FL_RENDERER, "test Vulkan rigid temporal motion and history rejection on the active GPU" );
	cmdSystem->AddCommand( "rendererVulkanMemoryInfo", R_RendererVulkanMemoryInfo_f,
			CMD_FL_RENDERER, "report Vulkan memory heap usage, budget and live allocations" );
	cmdSystem->AddCommand( "rendererVulkanRTInfo", R_RendererVulkanRTInfo_f,
			CMD_FL_RENDERER, "report Vulkan hardware ray tracing availability, mode, BLAS/TLAS counts, memory, and calibration" );
	cmdSystem->AddCommand( "rtResetAccumulation", R_RTResetAccumulation_f,
			CMD_FL_RENDERER, "reset Vulkan ray tracing temporal history and converged reference accumulation" );
	cmdSystem->AddCommand( "rendererVulkanHDRSelfTest", R_RendererVulkanHDRSelfTest_f,
			CMD_FL_RENDERER, "test Vulkan floating-point scenes and exposure on the active GPU" );
	cmdSystem->AddCommand( "rendererVulkanHDRInfo", R_RendererVulkanHDRInfo_f,
			CMD_FL_RENDERER, "report Vulkan HDR luminance, exposure and display output state" );
	cmdSystem->AddCommand( "rendererVulkanHDROutputCapture", R_RendererVulkanHDROutputCapture_f,
			CMD_FL_RENDERER, "write the next presented HDR image, decoded to linear Rec. 709 nits, to screenshots/<name>.pfm" );
	cmdSystem->AddCommand( "rendererVulkanRenderTargetsSelfTest", R_RendererVulkanRenderTargetsSelfTest_f,
			CMD_FL_RENDERER, "validate Vulkan cubemap render targets and color/depth captures on the active device" );
#endif
	cmdSystem->AddCommand( "rendererGpuTimerSelfTest", R_RendererGpuTimerSelfTest_f, CMD_FL_RENDERER, "run renderer GPU timer query self tests" );
	cmdSystem->AddCommand( "rendererTemporalPresentationStatus", R_TemporalPresentation_PrintStatus_f, CMD_FL_RENDERER, "report dynamic-resolution and temporal-history state" );
	R_Volumetric_RegisterCommands();
	cmdSystem->AddCommand( "pbrProbeSettle", R_PBRProbeSettle_f, CMD_FL_RENDERER, "finish background reflection-probe filtering on the next frames, as a screenshot does" );
	cmdSystem->AddCommand( "rendererMotionBlurStatus", R_TemporalPresentation_PrintMotionBlurStatus_f, CMD_FL_RENDERER, "report motion blur requested/effective settings and history decisions; \"reset\" clears the counters" );
	cmdSystem->AddCommand( "rendererScenePacketSelfTest", R_RendererScenePacketSelfTest_f, CMD_FL_RENDERER, "run renderer front-end scene-packet self tests" );
	cmdSystem->AddCommand( "rendererRenderGraphSelfTest", R_RendererRenderGraphSelfTest_f, CMD_FL_RENDERER, "run renderer resource-graph self tests" );
	cmdSystem->AddCommand( "rendererRenderGraphResourceSelfTest", R_RendererRenderGraphResourceSelfTest_f, CMD_FL_RENDERER, "run renderer graph resource owner self tests" );
	cmdSystem->AddCommand( "rendererRenderGraphResourceDump", R_RendererRenderGraphResourceDump_f, CMD_FL_RENDERER, "dump the latest renderer graph resource handles" );
	cmdSystem->AddCommand( "rendererMaterialResourceTableSelfTest", R_RendererMaterialResourceTableSelfTest_f, CMD_FL_RENDERER, "run renderer material resource-table self tests" );
	cmdSystem->AddCommand( "rendererClassicGuiDomainSelfTest", R_RendererClassicGuiDomainSelfTest_f, CMD_FL_RENDERER, "run backend-neutral classic GUI whole-view contract self tests" );
	cmdSystem->AddCommand( "rendererClassicCinematicPostDomainSelfTest", R_RendererClassicCinematicPostDomainSelfTest_f, CMD_FL_RENDERER, "run sealed classic cinematic and authored post transaction self tests" );
	cmdSystem->AddCommand( "rendererClassicSpecialFrameDomainSelfTest", R_RendererClassicSpecialFrameDomainSelfTest_f, CMD_FL_RENDERER, "run sealed render-demo and Raven special-frame transaction self tests" );
	cmdSystem->AddCommand( "rendererClassicWorldAmbientDomainSelfTest", R_RendererClassicWorldAmbientDomainSelfTest_f, CMD_FL_RENDERER, "run backend-neutral classic world ambient whole-view contract self tests" );
	cmdSystem->AddCommand( "rendererClassicInteractionDomainSelfTest", R_RendererClassicInteractionDomainSelfTest_f, CMD_FL_RENDERER, "run backend-neutral classic interaction whole-view contract self tests" );
	cmdSystem->AddCommand( "rendererClassicFogBlendDomainSelfTest", R_RendererClassicFogBlendDomainSelfTest_f, CMD_FL_RENDERER, "run backend-neutral classic fog/blend whole-view contract self tests" );
	cmdSystem->AddCommand( "rendererClassicSubviewDomainSelfTest", R_RendererClassicSubviewDomainSelfTest_f, CMD_FL_RENDERER, "run backend-neutral capture-backed classic subview transaction self tests" );
	cmdSystem->AddCommand( "rendererClassicDeformDomainSelfTest", R_RendererClassicDeformDomainSelfTest_f, CMD_FL_RENDERER, "run sealed classic material-deform contract self tests" );
	cmdSystem->AddCommand( "rendererPBRMaterialSelfTest", R_RendererPBRMaterialSelfTest_f, CMD_FL_RENDERER, "run PBR material parser and classic fallback self tests" );
	cmdSystem->AddCommand( "rendererMaterialResourceTableDump", R_RendererMaterialResourceTableDump_f, CMD_FL_RENDERER, "dump the latest renderer material resource table" );
	cmdSystem->AddCommand( "rendererGeometryResourceSelfTest", R_RendererGeometryResourceSelfTest_f, CMD_FL_RENDERER, "run renderer geometry and instance packet self tests" );
	cmdSystem->AddCommand( "rendererGLStateCacheSelfTest", R_RendererGLStateCacheSelfTest_f, CMD_FL_RENDERER, "run renderer GL state-cache self tests" );
	cmdSystem->AddCommand( "rendererModernGLExecutorSelfTest", R_RendererModernGLExecutorSelfTest_f, CMD_FL_RENDERER, "run renderer modern GL executor self tests" );
	cmdSystem->AddCommand( "rendererGpuDrivenSelfTest", R_RendererGpuDrivenSelfTest_f, CMD_FL_RENDERER, "run renderer GL43 GPU-driven compute and indirect self tests" );
	cmdSystem->AddCommand( "rendererVisiblePathSelfTest", R_RendererVisiblePathSelfTest_f, CMD_FL_RENDERER, "run renderer visible modern depth-path self tests" );
	cmdSystem->AddCommand( "rendererGBufferSelfTest", R_RendererGBufferSelfTest_f, CMD_FL_RENDERER, "run renderer modern opaque G-buffer self tests" );
	cmdSystem->AddCommand( "rendererPBRVisibleSelfTest", R_RendererPBRVisibleSelfTest_f, CMD_FL_RENDERER, "run guarded modern PBR G-buffer/deferred/forward self tests" );
	cmdSystem->AddCommand( "rendererClusterGridSelfTest", R_RendererClusterGridSelfTest_f, CMD_FL_RENDERER, "run renderer clustered light-grid self tests" );
	cmdSystem->AddCommand( "rendererLightImageAtlasSelfTest", R_RendererLightImageAtlasSelfTest_f, CMD_FL_RENDERER, "run renderer modern light falloff/projection atlas self tests" );
	cmdSystem->AddCommand( "rendererShadowPlannerSelfTest", R_RendererShadowPlannerSelfTest_f, CMD_FL_RENDERER, "run renderer modern shadow-planner self tests" );
	cmdSystem->AddCommand( "rendererShadowProjectedDiagnosticSelfTest", R_RendererShadowProjectedDiagnosticSelfTest_f, CMD_FL_RENDERER, "run renderer projected shadow diagnostic scene self tests" );
	cmdSystem->AddCommand( "rendererDeferredResolveSelfTest", R_RendererDeferredResolveSelfTest_f, CMD_FL_RENDERER, "run renderer deferred light resolve self tests" );
	cmdSystem->AddCommand( "rendererForwardPlusSelfTest", R_RendererForwardPlusSelfTest_f, CMD_FL_RENDERER, "run renderer clustered forward+ self tests" );
	cmdSystem->AddCommand( "rendererModernVisibleSelfTest", R_RendererModernVisibleSelfTest_f, CMD_FL_RENDERER, "run renderer modern visible-frame composition self tests" );
	cmdSystem->AddCommand( "rendererModernCompatibilitySelfTest", R_RendererModernCompatibilitySelfTest_f, CMD_FL_RENDERER, "run renderer modern compatibility owner self tests" );
	cmdSystem->AddCommand( "rendererPassOwnershipSelfTest", R_RendererPassOwnershipSelfTest_f, CMD_FL_RENDERER, "run renderer modern/legacy pass ownership self tests" );
	cmdSystem->AddCommand( "rendererModernVisibilitySelfTest", R_RendererModernVisibilitySelfTest_f, CMD_FL_RENDERER, "run renderer modern visibility and occlusion self tests" );
	cmdSystem->AddCommand( "rendererLowOverheadSelfTest", R_RendererLowOverheadSelfTest_f, CMD_FL_RENDERER, "run renderer GL45 low-overhead self tests" );
	cmdSystem->AddCommand( "rendererShaderLibrarySelfTest", R_RendererModernGLShaderLibrarySelfTest_f, CMD_FL_RENDERER, "run renderer modern GL shader-library self tests" );
	cmdSystem->AddCommand( "rendererModernGLShaderLibrarySelfTest", R_RendererModernGLShaderLibrarySelfTest_f, CMD_FL_RENDERER, "run renderer modern GL shader-library self tests" );
	cmdSystem->AddCommand( "rendererShaderLibraryReload", R_RendererShaderLibraryReload_f, CMD_FL_RENDERER, "reload the internal modern GL shader library when r_rendererShaderReload is enabled" );
	cmdSystem->AddCommand( "rendererModernGLDrawPlanSelfTest", R_RendererModernGLDrawPlanSelfTest_f, CMD_FL_RENDERER, "run renderer modern GL draw-plan self tests" );
	cmdSystem->AddCommand( "rendererModernGLSubmitPlanSelfTest", R_RendererModernGLSubmitPlanSelfTest_f, CMD_FL_RENDERER, "run renderer modern GL submit-plan self tests" );
	cmdSystem->AddCommand( "modulateLights", R_ModulateLights_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "modifies shader parms on all lights" );
	cmdSystem->AddCommand( "testImage", R_TestImage_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "displays the given image centered on screen", idCmdSystem::ArgCompletion_ImageName );
	cmdSystem->AddCommand( "testVideo", R_TestVideo_f, CMD_FL_RENDERER | CMD_FL_CHEAT, "displays the given cinematic", idCmdSystem::ArgCompletion_VideoName );
	cmdSystem->AddCommand( "reportSurfaceAreas", R_ReportSurfaceAreas_f, CMD_FL_RENDERER, "lists all used materials sorted by surface area" );
	cmdSystem->AddCommand( "reportImageDuplication", R_ReportImageDuplication_f, CMD_FL_RENDERER, "checks all referenced images for duplications" );
	cmdSystem->AddCommand( "reportShaderPrograms", R_ReportShaderPrograms_f, CMD_FL_RENDERER, "shows ARB plus material/shadow GLSL shader program status" );
	cmdSystem->AddCommand( "reloadARBprograms", R_ReloadARBPrograms_f, CMD_FL_RENDERER, "reloads ARB and authored GLSL material programs" );
	cmdSystem->AddCommand( "reloadGLSLprograms", R_ReloadGLSLPrograms_f, CMD_FL_RENDERER, "reloads authored GLSL material programs" );
	cmdSystem->AddCommand( "listGLSLPrograms", R_ListGLSLPrograms_f, CMD_FL_RENDERER, "lists the GLSL programs material stages share, and the uniform writes made and skipped" );
	cmdSystem->AddCommand( "regenerateWorld", R_RegenerateWorld_f, CMD_FL_RENDERER, "regenerates all interactions" );
	cmdSystem->AddCommand( "showInteractionMemory", R_ShowInteractionMemory_f, CMD_FL_RENDERER, "shows memory used by interactions" );
	cmdSystem->AddCommand( "showTriSurfMemory", R_ShowTriSurfMemory_f, CMD_FL_RENDERER, "shows memory used by triangle surfaces" );
	cmdSystem->AddCommand( "vid_restart", R_VidRestart_f, CMD_FL_RENDERER, "restarts renderSystem" );
	cmdSystem->AddCommand( "listRenderEntityDefs", R_ListRenderEntityDefs_f, CMD_FL_RENDERER, "lists the entity defs" );
	cmdSystem->AddCommand( "listRenderLightDefs", R_ListRenderLightDefs_f, CMD_FL_RENDERER, "lists the light defs" );
	cmdSystem->AddCommand( "listModes", R_ListModes_f, CMD_FL_RENDERER, "lists all video modes" );
	cmdSystem->AddCommand( "reloadSurface", R_ReloadSurface_f, CMD_FL_RENDERER, "reloads the decl and images for selected surface" );
}

/*
===============
idRenderSystemLocal::Clear
===============
*/
void idRenderSystemLocal::Clear( void ) {
	registered = false;
	frameCount = 0;
	depthOfFieldRequest = renderViewDepthOfField_t();
	depthOfFieldRequestFrame = -1;
	viewCount = 0;
	areaRefCount = 0;
	videoRestartCount = 0;
	glContextGeneration = 0;
	staticAllocCount = 0;
	frameShaderTime = 0.0f;
	frameShaderTimeMsec = 0;
	postProcessTexelSize.Set( 1.0f, 1.0f, 1.0f, 1.0f );
	postProcessSourceColorSpace.Set( 0.0f, 2.2f, 0.0f, 0.0f );
	postProcessSMAAQuality.Set( 0.0f, 0.10f, 8.0f, 2.0f );
	deltaTime = 0.0f;
	lastRenderTimeMsec = 0;
	viewportOffset[0] = 0;
	viewportOffset[1] = 0;
	tiledViewport[0] = 0;
	tiledViewport[1] = 0;
	tiledWindow[0] = 0;
	tiledWindow[1] = 0;
	tiledUIViewport[0] = tiledUIViewport[1] = tiledUIViewport[2] = tiledUIViewport[3] = 0;
	tiledUIViewportSaved = false;
	tiledCaptureScissorSuppressed = false;
	suppressDesktopStereo = false;
	backEndRenderer = BE_BAD;
	backEndRendererHasVertexPrograms = false;
	backEndRendererMaxLight = 1.0f;
	ambientLightVector.Zero();
	sortOffset = 0;
	worlds.Clear();
	primaryWorld = NULL;
	memset( &primaryRenderView, 0, sizeof( primaryRenderView ) );
	primaryView = NULL;
	ResetSpecialEffects();
	specialBlurDepthImage = NULL;
	specialBlurDepthStencilImage = NULL;
	specialBlurImage = NULL;
	specialBlurDepthRenderTexture = NULL;
	specialBlurRenderTexture = NULL;
	specialALDepthImage = NULL;
	specialALDepthStencilImage = NULL;
	specialALDepthRenderTexture = NULL;
	specialALLightImage = NULL;
	defaultMaterial = NULL;
	testImage = NULL;
	ambientCubeImage = NULL;
	viewDef = NULL;
	memset( &pc, 0, sizeof( pc ) );
	memset( &renderThreadFrameCounters, 0, sizeof( renderThreadFrameCounters ) );
	renderThreadFrameCountersValid = false;
	frameLookSampleClock = frameFlashPressClock = frameSwapClock = 0.0;
	memset( &lockSurfacesCmd, 0, sizeof( lockSurfacesCmd ) );
	memset( &identitySpace, 0, sizeof( identitySpace ) );
	logFile = NULL;
	stencilIncr = 0;
	stencilDecr = 0;
	memset( renderCrops, 0, sizeof( renderCrops ) );
	currentRenderCrop = 0;
	resolutionScaleCropActive = false;
	resolutionScaleWidth = 0;
	resolutionScaleHeight = 0;
	resolutionScaleSuppressed = false;
	guiRecursionLevel = 0;
	guiModel = NULL;
	demoGuiModel = NULL;
	demoFrameGuiModel = NULL;
	demoLastGuiModel = NULL;
	demoLastGuiModelValid = false;
	pendingRenderTextureDeletes.Clear();
	useUIViewportFor2D = true;
	activeRenderTexture = NULL;
	portalSkyCaptureViewCallback = NULL;
	suppressLevelshotViewModels = false;
	disableLevelshotEntityCulling = false;
	memset( &vrFrame, 0, sizeof( vrFrame ) );
	memset( &vrFrameResult, 0, sizeof( vrFrameResult ) );
	vrFrameBegun = false;
	vrFrontEndTarget = -1;
	vrWindowWidth = 0;
	vrWindowHeight = 0;
	memset( vrSavedUIViewport, 0, sizeof( vrSavedUIViewport ) );
	memset( vrTargets, 0, sizeof( vrTargets ) );
	desktopStereoLayout = STEREO3D_OFF;
	desktopStereoSwapEyes = false;
	memset( gammaTable, 0, sizeof( gammaTable ) );
	takingScreenshot = false;
}

/*
===============
idRenderSystemLocal::Init
===============
*/
void idRenderSystemLocal::Init( void ) {
	if ( !R_ImagePolicyBindRendererThread() ) return;
	r_initialRendererDevicePending = false;

	common->Printf( "------- Initializing renderSystem --------\n" );
	R_RendererMetrics_ResetGpuFrameTiming( "renderer init" );

	// route imagetools static-allocation counters into tr.pc before any
	// image or model loading can call R_StaticAlloc
	R_InstallImageToolsHooks();

	// bind the shared render-geometry library to live renderer behavior
	// before any model loading can allocate triangle surfaces
	R_InstallRenderGeoHooks();

	// clear all our internal state
	viewCount = 1;		// so cleared structures never match viewCount
	areaRefCount = 1;	// likewise for the area reference stamp
	// we used to memset tr, but now that it is a class, we can't, so
	// there may be other state we need to reset

	ambientLightVector[0] = 0.5f;
	ambientLightVector[1] = 0.5f - 0.385f;
	ambientLightVector[2] = 0.8925f;
	ambientLightVector[3] = 1.0f;
	deltaTime = 0.0f;
	lastRenderTimeMsec = 0;

	memset( &backEnd, 0, sizeof( backEnd ) );

	R_InitCvars();

	R_InitCommands();
	R_RenderThread_Init();

	guiModel = new idGuiModel;
	guiModel->Clear();

	demoGuiModel = new idGuiModel;
	demoGuiModel->Clear();

	demoFrameGuiModel = new idGuiModel;
	demoFrameGuiModel->Clear();
	demoLastGuiModel = new idGuiModel;
	demoLastGuiModel->Clear();
	demoLastGuiModelValid = false;

	R_InitTriSurfData();

	globalImages->Init();

	idCinematic::InitCinematic( );

	// build brightness translation tables
	R_SetColorMappings();

	R_InitMaterials();

	renderModelManager->Init();

	// set the identity space
	identitySpace.modelMatrix[0*4+0] = 1.0f;
	identitySpace.modelMatrix[1*4+1] = 1.0f;
	identitySpace.modelMatrix[2*4+2] = 1.0f;

	// determine which back end we will use
	// ??? this is invalid here as there is not enough information to set it up correctly
	SetBackEndRenderer();

	common->Printf( "renderSystem initialized.\n" );
	common->Printf( "--------------------------------------\n" );
	r_initialRendererDevicePending = true;
}

/*
===============
idRenderSystemLocal::Shutdown
===============
*/
void idRenderSystemLocal::Shutdown( void ) {
	renderImageOwnerShutdown_t imageOwnerShutdown;
	if ( !imageOwnerShutdown.Allowed() ) return;
	r_initialRendererDevicePending = false;
	common->Printf( "idRenderSystem::Shutdown()\n" );
	R_RenderThread_Shutdown();
	R_RendererMetrics_ResetGpuFrameTiming( "renderer shutdown" );

	R_DoneFreeType( );

	if ( glConfig.isInitialized ) {
		R_ShutdownRenderTargetsBeforeImagePurge();
		globalImages->PurgeAllImages();
	}

	renderModelManager->Shutdown();

	idCinematic::ShutdownCinematic( );

	globalImages->Shutdown();

	// close the r_logFile
	if ( logFile ) {
		fprintf( logFile, "*** CLOSING LOG ***\n" );
		fclose( logFile );
		logFile = 0;
	}

	// free frame memory
	R_ShutdownFrameData();

	// idVertexCache::Shutdown() is a no-op until Init() has linked its list
	// sentinels, so this is safe on the dedicated renderer (which never creates
	// a context) and on an early-startup teardown. Do not re-add a
	// glConfig.isInitialized guard here: ShutdownOpenGL() clears that flag
	// without touching the cache, so a guarded call would leak every buffer
	// after a vid_restart teardown.
	vertexCache.Shutdown();

	R_ShutdownTriSurfData();

	RB_ShutdownDebugTools();

	ProcessPendingRenderTextureDeletes();

	delete guiModel;
	R_ShutdownStereoGuiShare();
	delete demoGuiModel;
	delete demoFrameGuiModel;
	demoFrameGuiModel = NULL;
	delete demoLastGuiModel;
	demoLastGuiModel = NULL;
	demoLayerGuiModels.DeleteContents( true );

	ShutdownSpecialEffects();
	Clear();

	ShutdownOpenGL();
	(void)imageOwnerShutdown.Complete();
}

/*
========================
idRenderSystemLocal::BeginLevelLoad
========================
*/
void idRenderSystemLocal::BeginLevelLoad( void ) {
	R_RendererMetrics_ResetGpuFrameTiming( "begin level load" );
#ifdef OPENQ4_RENDERER_VK_MODULE
	// keep what the last map compiled even if this session never exits cleanly
	extern void VK_Device_PersistPipelineCache( const char *reason );
	extern void VK_RayTracing_OnWorldChanged( void );
	VK_Device_PersistPipelineCache( "since the last save" );
	VK_RayTracing_OnWorldChanged();
#endif
	// SetUnderwaterView is the only writer of this state, and it is driven by the game
	// each frame. A map change started while the player was submerged would otherwise
	// leave the effect live across the whole loading screen and into the first frames
	// of the new map, costing a full-screen copy per loading-screen present.
	underwaterAmount = 0.0f;
	underwaterTint.Zero();
	depthOfFieldRequest = renderViewDepthOfField_t();
	depthOfFieldRequestFrame = -1;

	// The caller runs declManager->BeginLevelLoad() immediately before this, and
	// that purge can reach the generated glyph atlas materials. Put them back
	// before the loading screen draws its first frame of text.
	R_TTFRestoreAtlasMaterials();

	renderModelManager->BeginLevelLoad();
	globalImages->BeginLevelLoad();
}

/*
========================
idRenderSystemLocal::EndLevelLoad
========================
*/
void idRenderSystemLocal::EndLevelLoad( void ) {
	// Count each phase immediately before it runs so assets discovered by earlier
	// phases (for example images referenced during model loads) are included.
	const int pendingModelLoads = renderModelManager->CountPendingLevelLoads();
	session->BeginLoadingAssetQueue( pendingModelLoads );
	renderModelManager->EndLevelLoad();
	session->EndLoadingAssetQueue();

	const int pendingImageLoads = globalImages->CountPendingLevelLoads();
	session->BeginLoadingAssetQueue( pendingImageLoads );
	globalImages->EndLevelLoad();
	session->EndLoadingAssetQueue();

	R_PrecacheLevelMaterialPrograms();

	if ( r_forceLoadImages.GetBool() ) {
		RB_ShowImages();
	}

	// Loading-screen work belongs to the old timing epoch. Start gameplay with
	// an empty delayed ring so budget capture cannot mix the two workloads.
	R_RendererMetrics_ResetGpuFrameTiming( "end level load" );
}

/*
========================
idRenderSystemLocal::InitOpenGL
========================
*/
static bool R_InitRendererDevice( bool legacyPolicy, bool forceWindow, char *error, int errorSize ) {
	if ( !R_ImagePolicyBindRendererThread() ) {
		return R_RendererRestartError( error, errorSize, "Renderer initialization requires its available owner thread" );
	}
	// if the device isn't started, start it now
	if ( !glConfig.isInitialized ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
		// Vulkan backend seam (Phase C): device + swapchain bring-up through
		// the window services; no GL ladder, caps probe, or program loads
		extern bool VK_InitRenderDevice( void );
		if ( !VK_InitRenderDevice() ) {
			if ( legacyPolicy ) {
				// Initial startup uses the recoverable PrepareStartupDevice export
				// before reaching this call. A failure here belongs to a later
				// renderer restart, whose module is still on the call stack; preserve
				// the next-launch recovery path for that runtime failure.
				const bool nextLaunchUsesGL = R_RendererModule_ResetApiAfterDeviceFailure();
				common->FatalError( "Vulkan renderer device initialization failed; %s",
						nextLaunchUsesGL ? "r_renderApi has been reset to gl, so the next launch uses OpenGL"
								: "launch with +set r_renderApi gl to use OpenGL" );
			}
			return R_RendererRestartError( error, errorSize, "Vulkan renderer device initialization failed" );
		}
		// The Vulkan module does not run the OpenGL tier/bootstrap tail that
		// normally initializes shared scene resources.  The classic-GUI domain
		// only needs the backend-neutral scene-packet/material contract, so make
		// that one conservative feature explicit without advertising any GL
		// modern-visible capability.
		renderFeatureSet_t vkSharedFeatures = glConfig.renderFeatures;
		vkSharedFeatures.scenePackets = true;
		R_MaterialResourceTable_Init( glConfig.backendCaps, vkSharedFeatures );
		R_GpuSkinning_ContractInit( glConfig.backendCaps );
		// mirror the R_InitOpenGL tail the seam skips: the front-end needs
		// the vertex cache, a resolved back end, frame data, and gamma
		// tables before the first BeginFrame
		vertexCache.Init();
		r_renderer.SetModified();
		tr.SetBackEndRenderer();
		R_InitFrameData();
		R_SetColorMappings();
		// images loaded before the device existed stayed TEXTURE_NOT_LOADED,
		// exactly like the GL half without a context; create them now
		globalImages->ReloadImages( true );
#else
		int	err;

		if ( legacyPolicy ) R_InitOpenGL();
		else if ( !R_InitOpenGLInternal( false, forceWindow, error, errorSize ) ) return false;

		globalImages->ReloadImages(true);

		err = glGetError();
		if ( err != GL_NO_ERROR ) {
			if ( !legacyPolicy ) return R_RendererRestartError( error, errorSize, "OpenGL image resource reload failed" );
			common->Printf( "glGetError() = 0x%x\n", err );
		}
#endif
		// Every image the device holds was just built under the image settings
		// in effect, and one loaded later reads them then. A change made
		// before this start is therefore applied: swallow its modified state so
		// the next frame's check does not reload every image a second time.
		globalImages->PrimeCvars();
	}
	r_initialRendererDevicePending = false;
	if ( glConfig.isInitialized ) {
		R_RendererModule_RendererDeviceEvent( RENDER_DEVICE_READY );
	}
	return true;
}

void idRenderSystemLocal::InitOpenGL( void ) {
	R_MigrateLegacyShadowMapContactQuality();
	R_MigrateLegacyShadowMapFilterDefaults();
	R_MigrateLegacyPBRMaterialsDefault();
	R_MigrateLegacyTemporalAADefault();
	char error[1024];
	if ( !R_InitRendererDevice( true, false, error, sizeof( error ) ) ) common->FatalError( "%s", error );
	r_recoverableRendererRestore = false;
	// On the first device start, build the console sheet for the active
	// language now rather than at the first font registration. The startup
	// splash draws from it before the UI registers a font, and the retail
	// sheet is Windows-1252 art, so Cyrillic, Czech or Turkish splash text
	// would otherwise draw as the wrong letters. Restarts reach this through
	// tr.InitOpenGL() too, but refresh the sheet themselves afterwards.
	static bool startupConsoleSheetBuilt = false;
	if ( !startupConsoleSheetBuilt && glConfig.isInitialized ) {
		startupConsoleSheetBuilt = true;
		R_InitFreeType();
		R_RefreshConsoleFontAtlas();
	}
}

/*
========================
idRenderSystemLocal::ShutdownOpenGL
========================
*/
void idRenderSystemLocal::ShutdownOpenGL( void ) {
	R_RenderThread_Shutdown();
	CancelSavePreview();
	EndVideoCapture();
	r_recoverableRendererRestore = false;
	if ( !glConfig.isInitialized ) {
		R_ClearActiveRenderTextures();
		useUIViewportFor2D = true;
		return;
	}

	R_ShutdownRenderTargetsBeforeImagePurge();
	if ( globalImages != NULL ) {
		globalImages->PurgeAllImages();
	}

	// free the context and close the window
	R_ShutdownFrameData();
	// the views lived in the frame memory just freed
	tr.viewDef = NULL; tr.primaryView = NULL; backEnd.viewDef = NULL;
	R_GpuSkinning_ContractShutdown();
	R_ClassicGuiDomain_ResetFrame();
	R_ClassicCinematicPostDomain_ResetFrame();
	R_ClassicSpecialFrameDomain_ResetFrame();
	R_ClassicWorldAmbientDomain_ResetFrame();
	R_ClassicInteractionDomain_ResetFrame();
	R_ClassicFogBlendDomain_ResetFrame();
	R_ClassicSubviewDomain_ResetFrame();
#ifdef OPENQ4_RENDERER_VK_MODULE
	// Vulkan backend seam (Phase C): the GL executor/upload/graph/debug
	// subsystems never initialized; device + window teardown is GLimp_Shutdown
	R_MaterialResourceTable_Shutdown();
	GLimp_Shutdown();
#else
	R_RendererMetrics_ShutdownGpuTimers();
	R_MaterialResourceTable_Shutdown();
	R_RenderGraphResources_Shutdown();
	R_ModernGLExecutor_Shutdown();
	R_RendererUpload_Shutdown();
	RendererBootstrap_Shutdown();
	R_PurgeFramebufferCopyFBOs();
	R_GLDebugOutput_Shutdown();
	GLimp_Shutdown();
#endif
	R_RendererModule_Shutdown();
	glConfig.isInitialized = false;
	R_ClearActiveRenderTextures();
	useUIViewportFor2D = true;
}

/*
========================
idRenderSystemLocal::IsOpenGLRunning
========================
*/
bool idRenderSystemLocal::IsOpenGLRunning( void ) const {
	if ( !glConfig.isInitialized ) {
		return false;
	}
	return true;
}

/*
========================
idRenderSystemLocal::IsFullScreen
========================
*/
bool idRenderSystemLocal::IsFullScreen( void ) const {
	return glConfig.isFullscreen;
}

/*
========================
idRenderSystemLocal::GetScreenWidth
========================
*/
int idRenderSystemLocal::GetScreenWidth( void ) const {
	return glConfig.vidWidth;
}

/*
========================
idRenderSystemLocal::GetScreenHeight
========================
*/
int idRenderSystemLocal::GetScreenHeight( void ) const {
	return glConfig.vidHeight;
}

/*
========================
idRenderSystemLocal::GetVideoRestartCount
========================
*/
int idRenderSystemLocal::GetVideoRestartCount( void ) const {
	return videoRestartCount;
}

/*
========================
idRenderSystemLocal::GetCardCaps
========================
*/
void idRenderSystemLocal::GetCardCaps( bool &oldCard, bool &nv10or20 ) {
	oldCard = false;
	nv10or20 = false;
}
