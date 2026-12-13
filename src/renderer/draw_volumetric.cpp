// Copyright (C) 2026 DarkMatter Productions
//
// Shadowed volumetric lighting (REN-09), OpenGL backend.
//
// RB_ARB2_DrawInteractions hands every interaction light to
// RB_Volumetric_GL_InjectLight right after its last opaque receiver pass,
// while a shadow-mapped light's map and state are still current. Shadow-mapped
// lights march immediately while their map is resident; unshadowed lights are
// queued and batched in a single FBO switch right before
// RB_Volumetric_GL_Composite so fill lights neither thrash FBOs nor evict
// shadow-mapped lights from r_volumetricMaxLights. RB_Volumetric_GL_Composite
// lays the target over the opaque scene before fog and translucent surfaces.
// Lights that reach into a fog volume march the overlap into the fog
// scattering target, which RB_Volumetric_GL_CompositeFog adds once the classic
// fog has drawn. See VolumetricLighting.h for the policy.

#include "tr_local.h"
#include "RendererCaps.h"
#include "VolumetricLighting.h"
#include "ModernGLShaderLibrary.h"

#include <cstring>

enum {
	RB_VOL_PROGRAM_UNSHADOWED,
	RB_VOL_PROGRAM_PROJECTED,
	RB_VOL_PROGRAM_POINT,
	RB_VOL_PROGRAM_COMPOSITE,
	RB_VOL_PROGRAM_COUNT
};

enum {
	RB_VOL_U_DEPTH,
	RB_VOL_U_PROJECTION,
	RB_VOL_U_FALLOFF,
	RB_VOL_U_SHADOW_MAP,
	RB_VOL_U_POINT_SHADOW_MAP,
	RB_VOL_U_SCATTER,
	RB_VOL_U_CLIP_TO_WORLD,
	RB_VOL_U_EYE,
	RB_VOL_U_VIEW_FORWARD,
	RB_VOL_U_DEPTH_ROW,
	RB_VOL_U_RAY_SCALE,
	RB_VOL_U_TARGET_INFO,
	RB_VOL_U_SCENE_INFO,
	RB_VOL_U_PARAMS0,
	RB_VOL_U_PARAMS1,
	RB_VOL_U_PARAMS2,
	RB_VOL_U_FOG_PROJ_S,
	RB_VOL_U_FOG_PROJ_T,
	RB_VOL_U_FOG_PROJ_Q,
	RB_VOL_U_FOG_FALLOFF_S,
	RB_VOL_U_FOG_PLANE,
	RB_VOL_U_FOG_EDGE_FADE,
	RB_VOL_U_FLAGS,
	RB_VOL_U_LIGHT_ORIGIN,
	RB_VOL_U_PROJECT_S,
	RB_VOL_U_PROJECT_T,
	RB_VOL_U_PROJECT_Q,
	RB_VOL_U_FALLOFF_S,
	RB_VOL_U_LIGHT_COLOR,
	RB_VOL_U_BOUNDS_MIN,
	RB_VOL_U_BOUNDS_MAX,
	RB_VOL_U_SHADOW_ROW0,
	RB_VOL_U_SHADOW_ROW1,
	RB_VOL_U_SHADOW_ROW2,
	RB_VOL_U_SHADOW_ROW3,
	RB_VOL_U_SHADOW_RECT,
	RB_VOL_U_SHADOW_SPLIT,
	RB_VOL_U_SHADOW_BIAS,
	RB_VOL_U_SHADOW_COUNT,
	RB_VOL_U_POINT_SHADOW,
	RB_VOL_UNIFORM_COUNT
};

static const char *const rbVolumetricUniformNames[RB_VOL_UNIFORM_COUNT] = {
	"uDepth", "uProjection", "uFalloff", "uShadowMap", "uPointShadowMap", "uScatter",
	"uClipToWorld", "uEye", "uViewForward", "uDepthRow", "uRayScale", "uTargetInfo", "uSceneInfo",
	"uParams0", "uParams1", "uParams2",
	"uFogProjS", "uFogProjT", "uFogProjQ", "uFogFalloffS", "uFogPlane", "uFogEdgeFade", "uFlags",
	"uLightOrigin", "uProjS", "uProjT", "uProjQ", "uFalloffS", "uLightColor", "uBoundsMin", "uBoundsMax",
	"uShadowRow0", "uShadowRow1", "uShadowRow2", "uShadowRow3", "uShadowAtlasRect", "uShadowSplit",
	"uShadowBias", "uShadowCascadeCount", "uPointShadow"
};

typedef struct rbVolumetricProgram_s {
	GLhandleARB	program;
	GLhandleARB	vertexShader;
	GLhandleARB	fragmentShader;
	int		generation;
	bool		failed;
	GLint		uniforms[RB_VOL_UNIFORM_COUNT];
} rbVolumetricProgram_t;

static rbVolumetricProgram_t	rbVolumetricPrograms[RB_VOL_PROGRAM_COUNT];
// One depth copy and scattering target per view size (VolumetricLighting.h).
static volumetricTargetPool_t	rbVolumetricPool;
static idImage *		rbVolumetricDepthImages[VOLUMETRIC_TARGET_SLOTS];
static idImage *		rbVolumetricScatterImages[VOLUMETRIC_TARGET_SLOTS];
static idRenderTexture *	rbVolumetricScatterTargets[VOLUMETRIC_TARGET_SLOTS];
// The light scattered in fog volumes, added after the classic fog pass;
// made when a view first needs it.
static idImage *		rbVolumetricFogImages[VOLUMETRIC_TARGET_SLOTS];
static idRenderTexture *	rbVolumetricFogTargets[VOLUMETRIC_TARGET_SLOTS];

// Unshadowed lights queued during RB_ARB2_DrawInteractions and flushed in one
// batch before RB_Volumetric_GL_Composite.
typedef struct rbVolumetricDeferredLight_s {
	volumetricLightRecord_t		record;
	volumetricLightOutcome_t	outcome;
	int				scissor[4];
	float				priority;
} rbVolumetricDeferredLight_t;

static const int RB_VOLUMETRIC_MAX_DEFERRED = 256;
static rbVolumetricDeferredLight_t	rbVolumetricDeferred[RB_VOLUMETRIC_MAX_DEFERRED];
static int				rbVolumetricDeferredOrder[RB_VOLUMETRIC_MAX_DEFERRED];

// The view being drawn.
typedef struct rbVolumetricView_s {
	const viewDef_t *	view;
	volumetricViewSettings_t settings;
	volumetricViewStats_t	stats;
	bool			began;
	bool			depthCopied;
	bool			targetCleared;
	bool			fogTargetCleared;	// a light scattered in a fog volume this view
	bool			fogPending;		// the fog target waits for RB_Volumetric_GL_CompositeFog
	int			fogCount;
	volumetricFogVolume_t	fog[VOLUMETRIC_MAX_FOG_VOLUMES];
	int			deferredCount;
	int			slot;			// this view's pair in the target pool
	int			sceneX;
	int			sceneY;
	int			sceneWidth;
	int			sceneHeight;
	int			targetWidth;
	int			targetHeight;
	int			budgetUsed;
	float			clipToWorld[16];
	float			eye[4];
	float			viewForward[4];
	float			depthRow[4];
	float			rayScale[4];
} rbVolumetricView_t;

static rbVolumetricView_t	rbVolumetricView;

// Covering NDC triangle vertex shader: avoids matrix stack pushes and quad
// diagonal seams.
static const char *rbVolumetricVertexSource =
	"#version 130\n"
	"void main() {\n"
	"	gl_Position = vec4( gl_Vertex.xy, 0.0, 1.0 );\n"
	"}\n";

// The march, one light stage per draw. Every step evaluates the stage's
// projection and falloff images and, by variant, the light's shadow map.
// Kept in step with src/renderer/Vulkan/shaders/volumetric_inject.glsl.
static const char *rbVolumetricInjectSource =
	"uniform sampler2D uDepth;\n"
	"uniform sampler2D uProjection;\n"
	"uniform sampler2D uFalloff;\n"
	"#if defined( VOL_SHADOW_PROJECTED )\n"
	"uniform sampler2D uShadowMap;\n"
	"uniform vec4 uShadowRow0[4];\n"
	"uniform vec4 uShadowRow1[4];\n"
	"uniform vec4 uShadowRow2[4];\n"
	"uniform vec4 uShadowRow3[4];\n"
	"uniform vec4 uShadowAtlasRect[4];\n"
	"uniform float uShadowSplit[4];\n"
	"uniform float uShadowBias[4];\n"
	"uniform float uShadowCascadeCount;\n"
	"#elif defined( VOL_SHADOW_POINT )\n"
	"uniform samplerCube uPointShadowMap;\n"
	"uniform vec4 uPointShadow;\n"	// far, bias, depth mode (1 raw red, 0 packed rg)
	"#endif\n"
	"uniform mat4 uClipToWorld;\n"
	"uniform vec4 uEye;\n"
	"uniform vec4 uViewForward;\n"
	"uniform vec4 uTargetInfo;\n"	// xy: 1 / scene size, z: divisor, w: 0
	"uniform vec4 uParams0;\n"	// extinction, scattering (or fog extinction), anisotropy, max distance
	"uniform vec4 uParams1;\n"	// steps, noise offset, debug, divisor
	"uniform vec4 uParams2;\n"	// light limit
	"uniform vec4 uFogProjS;\n"
	"uniform vec4 uFogProjT;\n"
	"uniform vec4 uFogProjQ;\n"
	"uniform vec4 uFogFalloffS;\n"
	"uniform vec4 uFogPlane;\n"
	"uniform vec4 uFogEdgeFade;\n"
	"uniform vec4 uFlags;\n"	// x: fogExtinction (>0 = fog pass), y: stageHasMatrix (>0.5)
	"uniform vec4 uLightOrigin;\n"	// xyz origin (or unit dir if parallel), w: 1 local / 0 parallel
	"uniform vec4 uProjS;\n"
	"uniform vec4 uProjT;\n"
	"uniform vec4 uProjQ;\n"
	"uniform vec4 uFalloffS;\n"
	"uniform vec4 uLightColor;\n"
	"uniform vec4 uBoundsMin;\n"
	"uniform vec4 uBoundsMax;\n"
	"float VolumeNoise( vec2 p ) {\n"
	"	return fract( 52.9829189 * fract( dot( p, vec2( 0.06711056, 0.00583715 ) ) ) );\n"
	"}\n"
	"void ClipHalfSpace( float a0, float da, inout float tNear, inout float tFar ) {\n"
	"	if ( abs( da ) < 1.0e-8 ) {\n"
	"		if ( a0 < 0.0 ) tFar = -1.0;\n"
	"		return;\n"
	"	}\n"
	"	float tHit = -a0 / da;\n"
	"	if ( da > 0.0 ) tNear = max( tNear, tHit );\n"
	"	else tFar = min( tFar, tHit );\n"
	"}\n"
	"float FogExitDistance( float fq, float fs, float ft, float ff, vec3 toLight, float maxDist ) {\n"
	"	float dq = dot( toLight, uFogProjQ.xyz );\n"
	"	float ds = dot( toLight, uFogProjS.xyz );\n"
	"	float dt_ = dot( toLight, uFogProjT.xyz );\n"
	"	float df = dot( toLight, uFogFalloffS.xyz );\n"
	"	float d = maxDist;\n"
	"	if ( ds < -1.0e-7 ) d = min( d, -fs / ds );\n"
	"	if ( dq - ds < -1.0e-7 ) d = min( d, -( fq - fs ) / ( dq - ds ) );\n"
	"	if ( dt_ < -1.0e-7 ) d = min( d, -ft / dt_ );\n"
	"	if ( dq - dt_ < -1.0e-7 ) d = min( d, -( fq - ft ) / ( dq - dt_ ) );\n"
	"	if ( df < -1.0e-7 ) d = min( d, -ff / df );\n"
	"	if ( df > 1.0e-7 ) d = min( d, ( 1.0 - ff ) / df );\n"
	"	return max( d, 0.0 );\n"
	"}\n"
	"float ShadowVisibility( vec3 p, float viewDepth ) {\n"
	"#if defined( VOL_SHADOW_PROJECTED )\n"
	"	int count = int( uShadowCascadeCount + 0.5 );\n"
	"	int first = 0;\n"
	"	if ( count > 1 ) {\n"
	"		for ( int s = 0; s < 3; s++ ) {\n"
	"			if ( s + 1 < count && viewDepth >= uShadowSplit[s] ) first = s + 1;\n"
	"		}\n"
	"	}\n"
	"	vec4 p4 = vec4( p, 1.0 );\n"
	"	for ( int c = 0; c < 4; c++ ) {\n"
	"		if ( c < first ) continue;\n"
	"		if ( c >= count ) break;\n"
	"		vec4 coord = vec4( dot( p4, uShadowRow0[c] ), dot( p4, uShadowRow1[c] ), dot( p4, uShadowRow2[c] ), dot( p4, uShadowRow3[c] ) );\n"
	"		if ( coord.w <= 1.0e-6 ) continue;\n"
	"		vec2 localUv = coord.xy / coord.w * 0.5 + 0.5;\n"
	"		float depth = coord.z;\n"
	"		if ( localUv.x <= 0.0 || localUv.y <= 0.0 || localUv.x >= 1.0 || localUv.y >= 1.0 || depth <= 0.0 || depth >= 1.0 ) continue;\n"
	"		vec2 atlasUv = mix( uShadowAtlasRect[c].xy, uShadowAtlasRect[c].zw, localUv );\n"
	"		float stored = textureLod( uShadowMap, atlasUv, 0.0 ).r;\n"
	"		return depth - uShadowBias[c] <= stored ? 1.0 : 0.0;\n"
	"	}\n"
	"	return 1.0;\n"
	"#elif defined( VOL_SHADOW_POINT )\n"
	"	vec3 v = p - uLightOrigin.xyz;\n"
	"	float depth = length( v ) / uPointShadow.x;\n"
	"	if ( depth <= 0.0 || depth >= 1.0 ) return 1.0;\n"
	"	vec4 encoded = textureLod( uPointShadowMap, v, 0.0 );\n"
	"	float stored = uPointShadow.z > 0.5 ? encoded.r : encoded.r + encoded.g * ( 1.0 / 255.0 );\n"
	"	return depth - uPointShadow.y <= stored ? 1.0 : 0.0;\n"
	"#else\n"
	"	return 1.0;\n"
	"#endif\n"
	"}\n"
	"void main() {\n"
	"	vec2 sceneUV = clamp( ( floor( gl_FragCoord.xy ) * uTargetInfo.z + 0.5 ) * uTargetInfo.xy, vec2( 0.0 ), vec2( 1.0 ) );\n"
	"	float sceneDepth = textureLod( uDepth, sceneUV, 0.0 ).r;\n"
	"	vec4 world = uClipToWorld * vec4( sceneUV * 2.0 - 1.0, sceneDepth * 2.0 - 1.0, 1.0 );\n"
	"	vec3 ray = world.xyz / world.w - uEye.xyz;\n"
	"	float sceneDistance = length( ray );\n"
	"	vec3 dir = ray / max( sceneDistance, 1.0e-4 );\n"
	"	if ( sceneDepth >= 0.99999 ) sceneDistance = uParams0.w;\n"
	"	float tEnd = min( sceneDistance, uParams0.w );\n"
	"	vec3 safeDir = dir + vec3( lessThan( abs( dir ), vec3( 1.0e-6 ) ) ) * 1.0e-6;\n"
	"	vec3 inv = 1.0 / safeDir;\n"
	"	vec3 t0 = ( uBoundsMin.xyz - uEye.xyz ) * inv;\n"
	"	vec3 t1 = ( uBoundsMax.xyz - uEye.xyz ) * inv;\n"
	"	vec3 tn = min( t0, t1 );\n"
	"	vec3 tf = max( t0, t1 );\n"
	"	float tNear = max( max( tn.x, tn.y ), max( tn.z, 0.0 ) );\n"
	"	float tFar = min( min( tf.x, tf.y ), min( tf.z, tEnd ) );\n"
	"	if ( tFar <= tNear ) discard;\n"
	"	vec4 eye4 = vec4( uEye.xyz, 1.0 );\n"
	"	float lq0 = dot( eye4, uProjQ );\n"
	"	float ldq = dot( dir, uProjQ.xyz );\n"
	"	float ls0 = dot( eye4, uProjS );\n"
	"	float lds = dot( dir, uProjS.xyz );\n"
	"	float lt0 = dot( eye4, uProjT );\n"
	"	float ldt = dot( dir, uProjT.xyz );\n"
	"	float lf0 = dot( eye4, uFalloffS );\n"
	"	float ldf = dot( dir, uFalloffS.xyz );\n"
	"	ClipHalfSpace( lq0 - 1.0e-5, ldq, tNear, tFar );\n"
	"	ClipHalfSpace( lf0, ldf, tNear, tFar );\n"
	"	ClipHalfSpace( 1.0 - lf0, -ldf, tNear, tFar );\n"
	"	bool stageHasMatrix = uFlags.y > 0.5;\n"
	"	if ( !stageHasMatrix ) {\n"
	"		ClipHalfSpace( ls0, lds, tNear, tFar );\n"
	"		ClipHalfSpace( lq0 - ls0, ldq - lds, tNear, tFar );\n"
	"		ClipHalfSpace( lt0, ldt, tNear, tFar );\n"
	"		ClipHalfSpace( lq0 - lt0, ldq - ldt, tNear, tFar );\n"
	"	}\n"
	"	if ( tFar <= tNear ) discard;\n"
	"	float fogExtinction = uFlags.x;\n"
	"	float tFogNear = 0.0;\n"
	"	float fq0 = 0.0, fdq = 0.0;\n"
	"	float fs0 = 0.0, fds = 0.0;\n"
	"	float ft0 = 0.0, fdt = 0.0;\n"
	"	float ff0 = 0.0, fdf = 0.0;\n"
	"	float fp0 = 0.0, fdp = 0.0;\n"
	"	if ( fogExtinction > 0.0 ) {\n"
	"		fq0 = dot( eye4, uFogProjQ );\n"
	"		fdq = dot( dir, uFogProjQ.xyz );\n"
	"		fs0 = dot( eye4, uFogProjS );\n"
	"		fds = dot( dir, uFogProjS.xyz );\n"
	"		ft0 = dot( eye4, uFogProjT );\n"
	"		fdt = dot( dir, uFogProjT.xyz );\n"
	"		ff0 = dot( eye4, uFogFalloffS );\n"
	"		fdf = dot( dir, uFogFalloffS.xyz );\n"
	"		fp0 = -dot( eye4, uFogPlane );\n"
	"		fdp = -dot( dir, uFogPlane.xyz );\n"
	"		float fNear = 0.0;\n"
	"		float fFar = tEnd;\n"
	"		ClipHalfSpace( fq0 - 1.0e-5, fdq, fNear, fFar );\n"
	"		ClipHalfSpace( fs0, fds, fNear, fFar );\n"
	"		ClipHalfSpace( fq0 - fs0, fdq - fds, fNear, fFar );\n"
	"		ClipHalfSpace( ft0, fdt, fNear, fFar );\n"
	"		ClipHalfSpace( fq0 - ft0, fdq - fdt, fNear, fFar );\n"
	"		ClipHalfSpace( ff0, fdf, fNear, fFar );\n"
	"		ClipHalfSpace( 1.0 - ff0, -fdf, fNear, fFar );\n"
	"		tFogNear = fNear;\n"
	"		tNear = max( tNear, fNear );\n"
	"		tFar = min( tFar, fFar );\n"
	"		if ( tFar <= tNear ) discard;\n"
	"	}\n"
	"	float steps = uParams1.x;\n"
	"	float dt = ( tFar - tNear ) / steps;\n"
	"	float jitter = fract( VolumeNoise( gl_FragCoord.xy ) + uParams1.y );\n"
	"	bool isLocal = uLightOrigin.w > 0.5;\n"
	"	float g = uParams0.z;\n"
	"	float g2 = g * g;\n"
	"	float parallelPhase = 0.25 * ( 1.0 - g2 ) / pow( max( 1.0 + g2 - 2.0 * g * dot( uLightOrigin.xyz, dir ), 1.0e-4 ), 1.5 );\n"
	"	float forward = dot( dir, uViewForward.xyz );\n"
	"	vec3 sum = vec3( 0.0 );\n"
	"	for ( int i = 0; i < 16; i++ ) {\n"
	"		if ( float( i ) >= steps ) break;\n"
	"		float t = tNear + ( float( i ) + jitter ) * dt;\n"
	"		float q = lq0 + t * ldq;\n"
	"		vec2 projUv = vec2( ls0 + t * lds, lt0 + t * ldt ) / q;\n"
	"		float fall = lf0 + t * ldf;\n"
	"		vec3 light = textureLod( uProjection, projUv, 0.0 ).rgb * textureLod( uFalloff, vec2( fall, 0.5 ), 0.0 ).rgb;\n"
	"		if ( light.r + light.g + light.b <= 0.0001 ) continue;\n"
	"		vec3 p = uEye.xyz + dir * t;\n"
	"		float visibility = ShadowVisibility( p, t * forward );\n"
	"		if ( visibility <= 0.0 ) continue;\n"
	"		vec3 toLight;\n"
	"		float lightDist;\n"
	"		float phase;\n"
	"		if ( isLocal ) {\n"
	"			vec3 toL = uLightOrigin.xyz - p;\n"
	"			float dist2 = dot( toL, toL );\n"
	"			float invDist = inversesqrt( max( dist2, 1.0e-6 ) );\n"
	"			toLight = toL * invDist;\n"
	"			lightDist = dist2 * invDist;\n"
	"			float c = dot( toLight, dir );\n"
	"			phase = 0.25 * ( 1.0 - g2 ) / pow( max( 1.0 + g2 - 2.0 * g * c, 1.0e-4 ), 1.5 );\n"
	"		} else {\n"
	"			toLight = uLightOrigin.xyz;\n"
	"			lightDist = 1.0e5;\n"
	"			phase = parallelPhase;\n"
	"		}\n"
	"		float weight = visibility * phase * exp( -uParams0.x * t );\n"
	"		if ( fogExtinction > 0.0 ) {\n"
	"			float fq = fq0 + t * fdq;\n"
	"			float fs = fs0 + t * fds;\n"
	"			float ft = ft0 + t * fdt;\n"
	"			float ff = ff0 + t * fdf;\n"
	"			float lightInFog = FogExitDistance( fq, fs, ft, ff, toLight, lightDist );\n"
	"			vec3 fuv = vec3( fs / fq, ft / fq, ff );\n"
	"			vec3 edge = min( fuv, vec3( 1.0 ) - fuv ) * uFogEdgeFade.xyz;\n"
	"			float sideFade = smoothstep( 0.0, 1.0, min( edge.x, min( edge.y, edge.z ) ) );\n"
	"			float topFade = smoothstep( 0.0, 1.0, ( fp0 + t * fdp ) * uFogEdgeFade.w );\n"
	"			float eyeInFog = max( t - tFogNear, 0.0 );\n"
	"			float lightTrans = 0.65 * exp( -fogExtinction * lightInFog ) + 0.35 * exp( -0.25 * fogExtinction * lightInFog );\n"
	"			weight *= exp( -fogExtinction * eyeInFog ) * lightTrans * min( sideFade, topFade );\n"
	"		} else {\n"
	"			weight *= smoothstep( 0.0, 48.0, t );\n"
	"		}\n"
	"		sum += light * weight;\n"
	"	}\n"
	"	vec3 amount = sum * ( dt * uParams0.y );\n"
	"	float limit = uParams2.x;\n"
	"	if ( limit > 0.0 ) amount = limit * ( vec3( 1.0 ) - exp( -amount / limit ) );\n"
	"	gl_FragColor = vec4( amount * uLightColor.rgb, 0.0 );\n"
	"}\n";

// The composite: a depth-aware 3x3 filter of the scattering target, which
// upsamples a half-resolution target and takes the march dither out, over
// the scene attenuated by the medium (blend ONE, SRC_ALPHA).
// Kept in step with src/renderer/Vulkan/shaders/volumetric_composite.frag.
static const char *rbVolumetricCompositeSource =
	"uniform sampler2D uDepth;\n"
	"uniform sampler2D uScatter;\n"
	"uniform vec4 uDepthRow;\n"
	"uniform vec4 uRayScale;\n"
	"uniform vec4 uSceneInfo;\n"	// scene width/height, target width/height
	"uniform vec4 uTargetInfo;\n"	// xy scene viewport origin in the bound target
	"uniform vec4 uParams0;\n"
	"uniform vec4 uParams1;\n"	// x: hasScatter, y: totalLimit, z: debug/additive, w: divisor
	"float ViewZFromDepth( vec2 uv, float d ) {\n"
	"	if ( d >= 0.99999 ) return uParams0.w;\n"
	"	float denom = dot( uDepthRow, vec4( uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0 ) );\n"
	"	if ( denom <= 1.0e-6 ) return uParams0.w;\n"
	"	return min( 1.0 / denom, uParams0.w );\n"
	"}\n"
	"float ViewZ( vec2 uv ) {\n"
	"	return ViewZFromDepth( uv, textureLod( uDepth, uv, 0.0 ).r );\n"
	"}\n"
	"void main() {\n"
	"	vec2 pixel = gl_FragCoord.xy - uTargetInfo.xy;\n"
	"	vec2 sceneUV = clamp( pixel / uSceneInfo.xy, vec2( 0.0 ), vec2( 1.0 ) );\n"
	"	vec2 ndc = sceneUV * 2.0 - 1.0;\n"
	"	vec2 rayXY = ndc * uRayScale.xz + uRayScale.yw;\n"
	"	float rayLen = sqrt( dot( rayXY, rayXY ) + 1.0 );\n"
	"	float centerDepth = textureLod( uDepth, sceneUV, 0.0 ).r;\n"
	"	bool isSky = centerDepth >= 0.99999;\n"
	"	float centerZ = ViewZFromDepth( sceneUV, centerDepth );\n"
	"	float centerDist = min( centerZ * rayLen, uParams0.w );\n"
	"	vec3 scatter = vec3( 0.0 );\n"
	"	if ( uParams1.x > 0.5 ) {\n"
	"		float divisor = uParams1.w;\n"
	"		vec2 targetPos = pixel / divisor;\n"
	"		float halfTexel = 0.5 / divisor;\n"
	"		vec2 base = floor( targetPos + 0.5 - halfTexel );\n"
	"		vec3 sum = vec3( 0.0 );\n"
	"		float weightSum = 0.0;\n"
	"		vec3 fallbackSum = vec3( 0.0 );\n"
	"		float fallbackWeight = 0.0;\n"
	"		for ( int y = -1; y <= 1; y++ ) {\n"
	"			for ( int x = -1; x <= 1; x++ ) {\n"
	"				vec2 texel = clamp( base + vec2( float( x ), float( y ) ), vec2( 0.0 ), uSceneInfo.zw - 1.0 );\n"
	"				vec3 sampleScatter = textureLod( uScatter, ( texel + 0.5 ) / uSceneInfo.zw, 0.0 ).rgb;\n"
	"				float sampleZ = ViewZ( clamp( ( texel * divisor + 0.5 ) / uSceneInfo.xy, vec2( 0.0 ), vec2( 1.0 ) ) );\n"
	"				vec2 offset = texel + halfTexel - targetPos;\n"
	"				float spatial = exp( -0.5 * dot( offset, offset ) );\n"
	"				float range = exp( -abs( sampleZ - centerZ ) / ( 0.03 * centerZ + 2.0 ) );\n"
	"				float weight = spatial * range;\n"
	"				sum += sampleScatter * weight;\n"
	"				weightSum += weight;\n"
	"				float fgScale = min( 1.0, centerZ / max( sampleZ, 1.0 ) );\n"
	"				fallbackSum += sampleScatter * ( spatial * fgScale );\n"
	"				fallbackWeight += spatial;\n"
	"			}\n"
	"		}\n"
	"		scatter = weightSum > 1.0e-3 ? ( sum / weightSum ) : ( fallbackSum / max( fallbackWeight, 1.0e-5 ) );\n"
	"		float totalLimit = uParams1.y;\n"
	"		if ( totalLimit > 0.0 ) scatter = totalLimit * ( vec3( 1.0 ) - exp( -scatter / totalLimit ) );\n"
	"	}\n"
	"	float transmittance = isSky ? 1.0 : exp( -uParams0.x * centerDist );\n"
	"	if ( uParams1.z <= 0.5 ) {\n"
	"		float scatterLuma = dot( scatter, vec3( 0.2126, 0.7152, 0.0722 ) );\n"
	"		transmittance *= exp( -0.85 * scatterLuma );\n"
	"	}\n"
	"	gl_FragColor = vec4( scatter, uParams1.z > 0.5 ? 0.0 : transmittance );\n"
	"}\n";

static void RB_Volumetric_PrintInfoLog( GLhandleARB object, const char *label, const char *name ) {
	GLint length = 0;
	glGetObjectParameterivARB( object, GL_OBJECT_INFO_LOG_LENGTH_ARB, &length );
	idStr log;
	if ( length > 1 ) {
		char *buffer = (char *)Mem_Alloc( length + 1 );
		glGetInfoLogARB( object, length, NULL, buffer );
		buffer[length] = '\0';
		log = buffer;
		Mem_Free( buffer );
	}
	common->Warning( "GLSL %s failed for %s: %s", label, name, log.c_str() );
}

static void RB_Volumetric_FreeProgram( rbVolumetricProgram_t &program ) {
	if ( program.program != 0 ) {
		if ( program.vertexShader != 0 ) {
			glDetachObjectARB( program.program, program.vertexShader );
		}
		if ( program.fragmentShader != 0 ) {
			glDetachObjectARB( program.program, program.fragmentShader );
		}
		glDeleteObjectARB( program.program );
	}
	if ( program.vertexShader != 0 ) {
		glDeleteObjectARB( program.vertexShader );
	}
	if ( program.fragmentShader != 0 ) {
		glDeleteObjectARB( program.fragmentShader );
	}
	memset( &program, 0, sizeof( program ) );
}

static const rbVolumetricProgram_t *RB_Volumetric_Program( int index ) {
	rbVolumetricProgram_t &program = rbVolumetricPrograms[index];
	if ( program.generation != tr.glContextGeneration ) {
		// A new context owns none of the old objects.
		memset( &program, 0, sizeof( program ) );
		program.generation = tr.glContextGeneration;
	}
	if ( program.program != 0 ) {
		return &program;
	}
	if ( program.failed ) {
		return NULL;
	}
	static const char *const names[RB_VOL_PROGRAM_COUNT] = {
		"builtin/volumetric_inject", "builtin/volumetric_inject_projected",
		"builtin/volumetric_inject_point", "builtin/volumetric_composite"
	};
	static const char *const defines[RB_VOL_PROGRAM_COUNT] = {
		"#version 130\n",
		"#version 130\n#define VOL_SHADOW_PROJECTED 1\n",
		"#version 130\n#define VOL_SHADOW_POINT 1\n",
		"#version 130\n"
	};
	const char *body = index == RB_VOL_PROGRAM_COMPOSITE ? rbVolumetricCompositeSource : rbVolumetricInjectSource;
	program.failed = true;
	program.program = glCreateProgramObjectARB();
	if ( program.program == 0 ) {
		RB_Volumetric_FreeProgram( program );
		program.generation = tr.glContextGeneration;
		program.failed = true;
		return NULL;
	}
	char binaryKey[65];
	binaryKey[0] = '\0';
	GLint status = GL_FALSE;
	if ( R_GLProgramBinaryCache_IsSupported() ) {
		R_GLProgramBinaryCache_BuildKey( names[index], rbVolumetricVertexSource, body, defines[index], binaryKey );
		if ( R_GLProgramBinaryCache_TryLoad(
				R_GLHandleToUInt( program.program ), binaryKey ) ) {
			status = GL_TRUE;
		}
	}
	if ( status == GL_FALSE ) {
		program.vertexShader = glCreateShaderObjectARB( GL_VERTEX_SHADER_ARB );
		program.fragmentShader = glCreateShaderObjectARB( GL_FRAGMENT_SHADER_ARB );
		if ( program.vertexShader == 0 || program.fragmentShader == 0 ) {
			RB_Volumetric_FreeProgram( program );
			program.generation = tr.glContextGeneration;
			program.failed = true;
			return NULL;
		}
		const GLcharARB *vertexSource = (const GLcharARB *)rbVolumetricVertexSource;
		const GLcharARB *fragmentSources[2] = { (const GLcharARB *)defines[index], (const GLcharARB *)body };
		glShaderSourceARB( program.vertexShader, 1, &vertexSource, NULL );
		glShaderSourceARB( program.fragmentShader, 2, fragmentSources, NULL );
		glCompileShaderARB( program.vertexShader );
		glCompileShaderARB( program.fragmentShader );
		glGetObjectParameterivARB( program.vertexShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
		if ( status == GL_FALSE ) {
			RB_Volumetric_PrintInfoLog( program.vertexShader, "vertex shader compile", names[index] );
		} else {
			glGetObjectParameterivARB( program.fragmentShader, GL_OBJECT_COMPILE_STATUS_ARB, &status );
			if ( status == GL_FALSE ) {
				RB_Volumetric_PrintInfoLog( program.fragmentShader, "fragment shader compile", names[index] );
			}
		}
		if ( status != GL_FALSE ) {
			glAttachObjectARB( program.program, program.vertexShader );
			glAttachObjectARB( program.program, program.fragmentShader );
			R_GLProgramBinaryCache_PrepareRetrievable(
				R_GLHandleToUInt( program.program ) );
			glLinkProgramARB( program.program );
			glGetObjectParameterivARB( program.program, GL_OBJECT_LINK_STATUS_ARB, &status );
			if ( status == GL_FALSE ) {
				RB_Volumetric_PrintInfoLog( program.program, "program link", names[index] );
			} else if ( binaryKey[0] != '\0' ) {
				R_GLProgramBinaryCache_Save(
					R_GLHandleToUInt( program.program ), binaryKey );
			}
		}
	}
	if ( status == GL_FALSE ) {
		RB_Volumetric_FreeProgram( program );
		program.generation = tr.glContextGeneration;
		program.failed = true;
		return NULL;
	}
	for ( int i = 0; i < RB_VOL_UNIFORM_COUNT; i++ ) {
		program.uniforms[i] = glGetUniformLocationARB( program.program, rbVolumetricUniformNames[i] );
	}
	// Bind fixed sampler texture-unit uniforms once at link time instead of
	// re-uploading them on every light and composite draw.
	glUseProgramObjectARB( program.program );
	if ( program.uniforms[RB_VOL_U_DEPTH] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_DEPTH], 0 );
	}
	if ( program.uniforms[RB_VOL_U_PROJECTION] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_PROJECTION], 1 );
	}
	if ( program.uniforms[RB_VOL_U_SCATTER] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_SCATTER], 1 );
	}
	if ( program.uniforms[RB_VOL_U_FALLOFF] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_FALLOFF], 2 );
	}
	if ( program.uniforms[RB_VOL_U_SHADOW_MAP] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_SHADOW_MAP], 3 );
	}
	if ( program.uniforms[RB_VOL_U_POINT_SHADOW_MAP] >= 0 ) {
		glUniform1iARB( program.uniforms[RB_VOL_U_POINT_SHADOW_MAP], 3 );
	}
	glUseProgramObjectARB( 0 );
	program.failed = false;
	common->Printf( "Loaded built-in GLSL program '%s'\n", names[index] );
	return &program;
}

static void RB_Volumetric_Uniform4( const rbVolumetricProgram_t *program, int uniform, const float *value, int count = 1 ) {
	if ( program->uniforms[uniform] >= 0 ) {
		glUniform4fvARB( program->uniforms[uniform], count, value );
	}
}

static void RB_Volumetric_Uniform1( const rbVolumetricProgram_t *program, int uniform, const float *value, int count = 1 ) {
	if ( program->uniforms[uniform] >= 0 ) {
		glUniform1fvARB( program->uniforms[uniform], count, value );
	}
}

/*
==================
RB_Volumetric_GL_BackendDecline

The OpenGL limits under which the leaf declines the view.
==================
*/
static const char *RB_Volumetric_GL_BackendDecline( const viewDef_t *view ) {
	if ( !glConfig.GLSLProgramAvailable || !glConfig.GLSL130Available ) {
		// Apple's GL 2.1 context and other GLSL 1.20 drivers.
		return "glsl130-unavailable";
	}
	if ( !glConfig.backendCaps.hasFixedFunctionCompatibility ) {
		return "core-profile-unsupported";
	}
	if ( glConfig.disableARB2Interactions
			|| ( RendererDriverQuirks_LastReport().flags & RENDERER_DRIVER_QUIRK_DISABLE_ARB2_INTERACTIONS ) != 0 ) {
		return "apple-gl21-corridor";
	}
	if ( r_skipPostProcess.GetBool() ) {
		return "post-process-skipped";
	}
	if ( view->viewport.x2 < view->viewport.x1 || view->viewport.y2 < view->viewport.y1 ) {
		return "empty-viewport";
	}
	return NULL;
}

void RB_Volumetric_GL_BeginView( const viewDef_t *view ) {
	rbVolumetricView_t &state = rbVolumetricView;
	memset( &state, 0, sizeof( state ) );
	state.view = view;
	R_Volumetric_BuildViewSettings( view, view != NULL ? RB_Volumetric_GL_BackendDecline( view ) : NULL, state.settings );
	R_Volumetric_BeginViewStats( state.stats, state.settings, view );
	state.began = true;
	if ( !state.settings.active ) {
		return;
	}
	// Where RB_BeginDrawingView put the view: a view drawn to the window
	// moves with a tiled capture's tile, one drawn to a render texture does not.
	state.sceneX = view->viewport.x1 + RB_TileOffsetX();
	state.sceneY = view->viewport.y1 + RB_TileOffsetY();
	state.sceneWidth = view->viewport.x2 - view->viewport.x1 + 1;
	state.sceneHeight = view->viewport.y2 - view->viewport.y1 + 1;
	R_Volumetric_TargetExtent( state.settings, state.sceneWidth, state.sceneHeight, state.targetWidth, state.targetHeight );
	state.slot = R_Volumetric_ChooseTargetSlot( rbVolumetricPool, state.sceneWidth, state.sceneHeight,
		state.settings.resolutionDivisor );

	if ( !R_Volumetric_ViewTransforms( view, state.clipToWorld, state.eye, state.viewForward,
			state.depthRow, state.rayScale ) ) {
		state.settings.active = false;
		state.settings.declineReason = "singular-projection";
		state.stats.declineReason = state.settings.declineReason;
		return;
	}
	state.fogCount = R_Volumetric_CollectFogVolumes( view, state.settings, state.fog, state.stats.fogVolumesDark );
	state.stats.fogVolumes = state.fogCount;
}

void RB_Volumetric_GL_DeclineView( const char *reason ) {
	rbVolumetricView_t &state = rbVolumetricView;
	if ( !state.began || !state.settings.active ) {
		return;
	}
	state.settings.active = false;
	state.settings.declineReason = reason;
	state.stats.declineReason = reason;
}

static bool RB_Volumetric_EnsureDepth( rbVolumetricView_t &state ) {
	if ( globalImages == NULL ) {
		return false;
	}
	if ( state.depthCopied ) {
		return rbVolumetricDepthImages[state.slot] != NULL;
	}
	idImage *&rbVolumetricDepthImage = rbVolumetricDepthImages[state.slot];
	idImageOpts depthOpts;
	depthOpts.textureType = TT_2D;
	depthOpts.format = FMT_DEPTH;
	depthOpts.width = state.sceneWidth;
	depthOpts.height = state.sceneHeight;
	depthOpts.numLevels = 1;
	depthOpts.numMSAASamples = 0;
	depthOpts.isPersistant = true;
	if ( rbVolumetricDepthImage == NULL || rbVolumetricDepthImage->GetUploadWidth() != state.sceneWidth
			|| rbVolumetricDepthImage->GetUploadHeight() != state.sceneHeight ) {
		R_Volumetric_NoteTargetAllocation();
	}
	char depthName[32];
	idStr::snPrintf( depthName, sizeof( depthName ), "_volumetricDepth%d", state.slot );
	rbVolumetricDepthImage = globalImages->ScratchImage( depthName, &depthOpts, TF_NEAREST, TR_CLAMP, TD_DEPTH );
	if ( rbVolumetricDepthImage == NULL ) {
		return false;
	}
	// Interactions draw at depth EQUAL without writing, so this copy of
	// the prepass serves every light and the composite. A multisampled
	// scene resolves to one sample.
	rbVolumetricDepthImage->CopyDepthbuffer( state.sceneX, state.sceneY, state.sceneWidth, state.sceneHeight );
	state.depthCopied = true;
	return true;
}

static bool RB_Volumetric_EnsureScatterTarget( rbVolumetricView_t &state ) {
	if ( globalImages == NULL ) {
		return false;
	}
	idImage *&rbVolumetricScatterImage = rbVolumetricScatterImages[state.slot];
	idRenderTexture *&rbVolumetricScatterTarget = rbVolumetricScatterTargets[state.slot];
	if ( rbVolumetricScatterImage != NULL && rbVolumetricScatterTarget != NULL
			&& rbVolumetricScatterImage->GetUploadWidth() == state.targetWidth
			&& rbVolumetricScatterImage->GetUploadHeight() == state.targetHeight ) {
		return true;
	}
	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = state.targetWidth;
	opts.height = state.targetHeight;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	R_Volumetric_NoteTargetAllocation();
	char scatterName[32];
	idStr::snPrintf( scatterName, sizeof( scatterName ), "_volumetricScatter%d", state.slot );
	rbVolumetricScatterImage = globalImages->ScratchImage( scatterName, &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( rbVolumetricScatterImage == NULL ) {
		return false;
	}
	if ( rbVolumetricScatterTarget == NULL ) {
		rbVolumetricScatterTarget = tr.CreateRenderTexture( rbVolumetricScatterImage, NULL );
	} else if ( rbVolumetricScatterTarget->GetWidth() != state.targetWidth
			|| rbVolumetricScatterTarget->GetHeight() != state.targetHeight ) {
		tr.ResizeRenderTexture( rbVolumetricScatterTarget, state.targetWidth, state.targetHeight );
	}
	return rbVolumetricScatterTarget != NULL;
}

// The fog scattering target of this view's slot, at the scattering target's size.
static bool RB_Volumetric_EnsureFogTarget( rbVolumetricView_t &state ) {
	if ( globalImages == NULL ) {
		return false;
	}
	idImage *&image = rbVolumetricFogImages[state.slot];
	idRenderTexture *&target = rbVolumetricFogTargets[state.slot];
	if ( image != NULL && target != NULL && image->GetUploadWidth() == state.targetWidth
			&& image->GetUploadHeight() == state.targetHeight ) {
		return true;
	}
	idImageOpts opts;
	opts.textureType = TT_2D;
	opts.format = FMT_RGBA16F;
	opts.width = state.targetWidth;
	opts.height = state.targetHeight;
	opts.numLevels = 1;
	opts.numMSAASamples = 0;
	opts.isPersistant = true;
	R_Volumetric_NoteTargetAllocation();
	char fogName[32];
	idStr::snPrintf( fogName, sizeof( fogName ), "_volumetricFog%d", state.slot );
	image = globalImages->ScratchImage( fogName, &opts, TF_NEAREST, TR_CLAMP, TD_DEFAULT );
	if ( image == NULL ) {
		return false;
	}
	if ( target == NULL ) {
		target = tr.CreateRenderTexture( image, NULL );
	} else if ( target->GetWidth() != state.targetWidth || target->GetHeight() != state.targetHeight ) {
		tr.ResizeRenderTexture( target, state.targetWidth, state.targetHeight );
	}
	return target != NULL;
}

// After a target failed to create, before any pass: the failure leaves the
// default framebuffer bound (idRenderTexture::FailFramebuffer), and no
// RB_Volumetric_EndPass will put the scene's render target back.
static void RB_Volumetric_RebindSceneTarget( idRenderTexture *sceneTarget ) {
	if ( sceneTarget != NULL ) {
		sceneTarget->MakeCurrent();
	}
}

static GLuint rbVolumetricRawDepthSampler = 0;
static int rbVolumetricRawDepthSamplerGen = -1;

// Saved scene state across a pass drawn inside the 3D view. Avoids synchronous
// glGetIntegerv / glIsEnabled / glGetFloatv queries by restoring from the view's
// known viewport, scissor and 3D render state.
typedef struct rbVolumetricSavedState_s {
	int		faceCulling;
	bool	stencilWasEnabled;
} rbVolumetricSavedState_t;

static void RB_Volumetric_BeginPass( rbVolumetricSavedState_t &saved ) {
	saved.faceCulling = backEnd.glState.faceCulling;
	saved.stencilWasEnabled = glIsEnabled( GL_STENCIL_TEST ) != GL_FALSE;

	glDisable( GL_VERTEX_PROGRAM_ARB );
	glDisable( GL_FRAGMENT_PROGRAM_ARB );
	GL_Cull( CT_TWO_SIDED );
	glDisable( GL_DEPTH_TEST );
	glDisable( GL_STENCIL_TEST );
#if defined( GL_DEPTH_BOUNDS_TEST_EXT )
	if ( glConfig.depthBoundsTestAvailable ) {
		glDisable( GL_DEPTH_BOUNDS_TEST_EXT );
	}
#endif
	glEnable( GL_SCISSOR_TEST );
}

static void RB_Volumetric_EndPass( const rbVolumetricView_t &state, const rbVolumetricSavedState_t &saved ) {
	glUseProgramObjectARB( 0 );
	if ( backEnd.renderTexture != NULL ) {
		backEnd.renderTexture->MakeCurrent();
	} else {
		idRenderTexture::BindNull();
		R_SetDefaultDrawAndReadBuffers();
	}
	glViewport( state.sceneX, state.sceneY, state.sceneWidth, state.sceneHeight );
	if ( state.view != NULL ) {
		glScissor( state.sceneX + state.view->scissor.x1,
			state.sceneY + state.view->scissor.y1,
			state.view->scissor.x2 - state.view->scissor.x1 + 1,
			state.view->scissor.y2 - state.view->scissor.y1 + 1 );
	}
	// The view keeps the scissor test on (RB_BeginDrawingView's box);
	// r_useScissor only gates the per-light and per-surface boxes.
	glEnable( GL_SCISSOR_TEST );
	glEnable( GL_DEPTH_TEST );
	if ( saved.stencilWasEnabled ) {
		glEnable( GL_STENCIL_TEST );
	} else {
		glDisable( GL_STENCIL_TEST );
	}
	// RB_Volumetric_BeginPass disabled face culling via GL_Cull( CT_TWO_SIDED ).
	// Keep faceCulling at CT_TWO_SIDED (never -1) so GL_Cull re-enables
	// GL_CULL_FACE when restoring CT_FRONT_SIDED or CT_BACK_SIDED.
	backEnd.glState.faceCulling = CT_TWO_SIDED;
	GL_Cull( ( saved.faceCulling >= CT_FRONT_SIDED && saved.faceCulling <= CT_TWO_SIDED )
		? saved.faceCulling : CT_FRONT_SIDED );
	backEnd.currentSpace = NULL;
	backEnd.currentScissor.Clear();
	backEnd.glState.currenttmu = -1;
	GL_ClearStateDelta();
	GL_SelectTexture( 0 );
}

static void RB_Volumetric_DrawCoveringTriangle( void ) {
	glBegin( GL_TRIANGLES );
	glVertex2f( -1.0f, -1.0f );
	glVertex2f(  3.0f, -1.0f );
	glVertex2f( -1.0f,  3.0f );
	glEnd();
}

static void RB_Volumetric_BindTexture( int unit, idImage *image ) {
	GL_SelectTexture( unit );
	if ( image != NULL ) {
		image->Bind();
	} else {
		globalImages->BindNull();
	}
}

static bool RB_Volumetric_BindAndClear( rbVolumetricView_t &state, idRenderTexture *target, bool &cleared ) {
	if ( target == NULL || !target->MakeCurrent() ) {
		return false;
	}
	backEnd.renderTexture = target;
	glViewport( 0, 0, state.targetWidth, state.targetHeight );
	if ( !cleared ) {
		glDisable( GL_SCISSOR_TEST );
		glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
		glClear( GL_COLOR_BUFFER_BIT );
		glEnable( GL_SCISSOR_TEST );
		cleared = true;
	}
	return true;
}

// A view scissor rectangle in the scattering target.
static void RB_Volumetric_TargetScissor( const rbVolumetricView_t &state, int x1, int y1, int x2, int y2 ) {
	const int divisor = state.settings.resolutionDivisor;
	const int tx1 = x1 / divisor;
	const int ty1 = y1 / divisor;
	const int tx2 = Min( state.targetWidth - 1, ( x2 + divisor - 1 ) / divisor );
	const int ty2 = Min( state.targetHeight - 1, ( y2 + divisor - 1 ) / divisor );
	glScissor( tx1, ty1, Max( 0, tx2 - tx1 + 1 ), Max( 0, ty2 - ty1 + 1 ) );
}

static void RB_Volumetric_UploadViewUniforms( const rbVolumetricView_t &state, const rbVolumetricProgram_t *program ) {
	if ( program->uniforms[RB_VOL_U_CLIP_TO_WORLD] >= 0 ) {
		glUniformMatrix4fvARB( program->uniforms[RB_VOL_U_CLIP_TO_WORLD], 1, GL_FALSE, state.clipToWorld );
	}
	const float targetInfo[4] = {
		1.0f / static_cast<float>( state.sceneWidth ),
		1.0f / static_cast<float>( state.sceneHeight ),
		static_cast<float>( state.settings.resolutionDivisor ),
		0.0f
	};
	float params0[4], params1[4];
	R_Volumetric_PackViewParams( state.settings, params0, params1 );
	RB_Volumetric_Uniform4( program, RB_VOL_U_EYE, state.eye );
	RB_Volumetric_Uniform4( program, RB_VOL_U_VIEW_FORWARD, state.viewForward );
	RB_Volumetric_Uniform4( program, RB_VOL_U_TARGET_INFO, targetInfo );
	RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS1, params1 );
}

static void RB_Volumetric_DrawStages( const rbVolumetricProgram_t *program, const volumetricLightRecord_t &record,
		const float colorScale[4], float fogExtinction, int &passCounter ) {
	for ( int i = 0; i < record.stageCount; i++ ) {
		const volumetricLightStage_t &stage = record.stages[i];
		const float color[4] = { stage.color[0] * colorScale[0], stage.color[1] * colorScale[1],
			stage.color[2] * colorScale[2], 1.0f };
		const float flags[4] = { fogExtinction, stage.hasMatrix ? 1.0f : 0.0f, 0.0f, 0.0f };
		RB_Volumetric_BindTexture( 1, stage.image );
		RB_Volumetric_Uniform4( program, RB_VOL_U_PROJECT_S, stage.projectS );
		RB_Volumetric_Uniform4( program, RB_VOL_U_PROJECT_T, stage.projectT );
		RB_Volumetric_Uniform4( program, RB_VOL_U_PROJECT_Q, stage.projectQ );
		RB_Volumetric_Uniform4( program, RB_VOL_U_FALLOFF_S, stage.falloff );
		RB_Volumetric_Uniform4( program, RB_VOL_U_LIGHT_COLOR, color );
		RB_Volumetric_Uniform4( program, RB_VOL_U_FLAGS, flags );
		RB_Volumetric_DrawCoveringTriangle();
		passCounter++;
	}
}

static void RB_Volumetric_UploadFogUniforms( const rbVolumetricProgram_t *program, const volumetricFogVolume_t &fog ) {
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_PROJ_S, fog.projectS );
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_PROJ_T, fog.projectT );
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_PROJ_Q, fog.projectQ );
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_FALLOFF_S, fog.falloff );
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_PLANE, fog.fogPlane );
	RB_Volumetric_Uniform4( program, RB_VOL_U_FOG_EDGE_FADE, fog.edgeFadeInv );
}

/*
==================
RB_Volumetric_GL_InjectLight

Called for every interaction light once its opaque receivers are drawn.
shadow is the map its receiver pass just sampled (NULL for none);
stencilShadowed says its shadows were stencil volumes; mapExpected that it
took the shadow-map path but has no map this view.
==================
*/
void RB_Volumetric_GL_InjectLight( const viewLight_t *vLight, const volumetricShadowParams_t *shadow,
		bool stencilShadowed, bool mapExpected ) {
	rbVolumetricView_t &state = rbVolumetricView;
	if ( !state.began || !state.settings.active || vLight == NULL || vLight->scissorRect.IsEmpty() ) {
		return;
	}
	volumetricLightRecord_t record;
	if ( !R_Volumetric_BuildLightRecord( vLight, backEnd.lightScale, backEnd.overBright, record ) ) {
		if ( vLight->lightShader != NULL && !vLight->lightShader->IsAmbientLight() ) {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE );
		}
		return;
	}
	volumetricShadowKind_t kind = shadow != NULL ? shadow->kind : VOLUMETRIC_SHADOW_NONE;
	// Defer unshadowed lights (and all lights under debug 2) so they batch in
	// one FBO switch before composite and never evict shadowed lights from the
	// r_volumetricMaxLights budget.
	const bool willDefer = ( kind == VOLUMETRIC_SHADOW_NONE ) || ( state.settings.debug == 2 );
	volumetricLightOutcome_t outcome = R_Volumetric_ClassifyLight( state.settings, state.view, record,
		kind, stencilShadowed, mapExpected, willDefer ? 0 : state.budgetUsed );
	if ( !R_Volumetric_OutcomeScatters( outcome ) ) {
		R_Volumetric_CountOutcome( state.stats, outcome );
		return;
	}
	if ( willDefer ) {
		if ( state.deferredCount < RB_VOLUMETRIC_MAX_DEFERRED ) {
			rbVolumetricDeferredLight_t &entry = rbVolumetricDeferred[state.deferredCount++];
			entry.record = record;
			entry.outcome = outcome;
			entry.scissor[0] = vLight->scissorRect.x1;
			entry.scissor[1] = vLight->scissorRect.y1;
			entry.scissor[2] = vLight->scissorRect.x2;
			entry.scissor[3] = vLight->scissorRect.y2;
			entry.priority = R_Volumetric_LightPriority( state.view, vLight, record,
				outcome == VOLUMETRIC_LIGHT_SHADOW_MAPPED ? VOLUMETRIC_SHADOW_PROJECTED : VOLUMETRIC_SHADOW_NONE );
		} else {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_BUDGET );
		}
		return;
	}

	const int lightScissor[4] = { vLight->scissorRect.x1, vLight->scissorRect.y1,
		vLight->scissorRect.x2, vLight->scissorRect.y2 };
	const bool wantHaze = state.settings.scattering > 0.0f && record.hazeScale > 0.0f;
	bool touchesFog = false;
	for ( int f = 0; f < state.fogCount; f++ ) {
		float bMin[4], bMax[4], cScale[4];
		int sc[4];
		if ( R_Volumetric_FogPass( state.settings, record, lightScissor, state.fog[f], bMin, bMax, sc, cScale ) ) {
			touchesFog = true;
			break;
		}
	}
	if ( !wantHaze && !touchesFog ) {
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE );
		return;
	}

	const int programIndex = kind == VOLUMETRIC_SHADOW_PROJECTED ? RB_VOL_PROGRAM_PROJECTED : RB_VOL_PROGRAM_POINT;
	const rbVolumetricProgram_t *program = RB_Volumetric_Program( programIndex );
	if ( program == NULL || shadow == NULL || shadow->image == NULL ) {
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		return;
	}
	idRenderTexture *sceneTarget = backEnd.renderTexture;
	if ( !RB_Volumetric_EnsureDepth( state ) ) {
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		return;
	}
	if ( wantHaze && !RB_Volumetric_EnsureScatterTarget( state ) ) {
		RB_Volumetric_RebindSceneTarget( sceneTarget );
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		return;
	}
	// Before the pass: allocating the target binds its image on the active
	// texture unit, which inside the pass holds the shadow map.
	const bool fogReady = touchesFog && RB_Volumetric_EnsureFogTarget( state );
	if ( !wantHaze && !fogReady ) {
		RB_Volumetric_RebindSceneTarget( sceneTarget );
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		return;
	}

	rbVolumetricSavedState_t saved;
	RB_Volumetric_BeginPass( saved );
	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );

	glUseProgramObjectARB( program->program );
	RB_Volumetric_UploadViewUniforms( state, program );
	RB_Volumetric_Uniform4( program, RB_VOL_U_LIGHT_ORIGIN, record.origin );

	RB_Volumetric_BindTexture( 0, rbVolumetricDepthImages[state.slot] );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	RB_Volumetric_BindTexture( 2, record.falloffImage );

	// The shadow map is sampled raw: compare mode off for the pass, then
	// restored as the receivers bound it, since the translucent receivers of
	// this light still read it.
	GLint savedCompare = GL_NONE;
	GLint savedMinFilter = GL_NEAREST;
	GLint savedMagFilter = GL_NEAREST;
	const GLenum shadowTarget = kind == VOLUMETRIC_SHADOW_POINT ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
	bool usedRawDepthSampler = false;
	RB_Volumetric_BindTexture( 3, shadow->image );
	if ( glGenSamplers != NULL && glSamplerParameteri != NULL && glBindSampler != NULL ) {
		if ( rbVolumetricRawDepthSampler == 0 || rbVolumetricRawDepthSamplerGen != tr.glContextGeneration ) {
			rbVolumetricRawDepthSampler = 0;
			glGenSamplers( 1, &rbVolumetricRawDepthSampler );
			if ( rbVolumetricRawDepthSampler != 0 ) {
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_COMPARE_MODE, GL_NONE );
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
				glSamplerParameteri( rbVolumetricRawDepthSampler, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
				rbVolumetricRawDepthSamplerGen = tr.glContextGeneration;
			}
		}
	}
	if ( rbVolumetricRawDepthSampler != 0 && rbVolumetricRawDepthSamplerGen == tr.glContextGeneration ) {
		glBindSampler( 3, rbVolumetricRawDepthSampler );
		usedRawDepthSampler = true;
	} else {
		glGetTexParameteriv( shadowTarget, GL_TEXTURE_COMPARE_MODE, &savedCompare );
		glGetTexParameteriv( shadowTarget, GL_TEXTURE_MIN_FILTER, &savedMinFilter );
		glGetTexParameteriv( shadowTarget, GL_TEXTURE_MAG_FILTER, &savedMagFilter );
		glTexParameteri( shadowTarget, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		glTexParameteri( shadowTarget, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		glTexParameteri( shadowTarget, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	}
	if ( kind == VOLUMETRIC_SHADOW_PROJECTED ) {
		float rows[4][VOLUMETRIC_MAX_CASCADES * 4];
		for ( int c = 0; c < VOLUMETRIC_MAX_CASCADES; c++ ) {
			for ( int r = 0; r < 4; r++ ) {
				memcpy( &rows[r][c * 4], shadow->rows[c][r], 4 * sizeof( float ) );
			}
		}
		RB_Volumetric_Uniform4( program, RB_VOL_U_SHADOW_ROW0, rows[0], VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform4( program, RB_VOL_U_SHADOW_ROW1, rows[1], VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform4( program, RB_VOL_U_SHADOW_ROW2, rows[2], VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform4( program, RB_VOL_U_SHADOW_ROW3, rows[3], VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform4( program, RB_VOL_U_SHADOW_RECT, shadow->atlasRects[0], VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform1( program, RB_VOL_U_SHADOW_SPLIT, shadow->splitDepths, VOLUMETRIC_MAX_CASCADES );
		RB_Volumetric_Uniform1( program, RB_VOL_U_SHADOW_BIAS, shadow->depthBias, VOLUMETRIC_MAX_CASCADES );
		const float count = static_cast<float>( shadow->cascadeCount );
		RB_Volumetric_Uniform1( program, RB_VOL_U_SHADOW_COUNT, &count );
	} else {
		const float point[4] = { shadow->pointFar, shadow->pointBias, shadow->pointDepthMode, 0.0f };
		RB_Volumetric_Uniform4( program, RB_VOL_U_POINT_SHADOW, point );
	}

	float params0[4], params1Unused[4], params2[4];
	R_Volumetric_PackViewParams( state.settings, params0, params1Unused );
	bool drewAny = false;
	if ( wantHaze && RB_Volumetric_BindAndClear( state, rbVolumetricScatterTargets[state.slot], state.targetCleared ) ) {
		RB_Volumetric_TargetScissor( state, lightScissor[0], lightScissor[1], lightScissor[2], lightScissor[3] );
		float hazeParams0[4];
		memcpy( hazeParams0, params0, sizeof( hazeParams0 ) );
		R_Volumetric_PackMediumParams( state.settings, record, NULL, hazeParams0, params2 );
		RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS0, hazeParams0 );
		RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS2, params2 );
		RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MIN, record.boundsMin );
		RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MAX, record.boundsMax );
		static const float oneScale[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		RB_Volumetric_DrawStages( program, record, oneScale, 0.0f, state.stats.passes );
		drewAny = true;
	}

	// The same light, stages and shadow map through each fog volume it
	// reaches, binding the fog FBO at most once for this light.
	if ( fogReady ) {
		bool boundFog = false;
		for ( int f = 0; f < state.fogCount; f++ ) {
			const volumetricFogVolume_t &fog = state.fog[f];
			float boundsMin[4], boundsMax[4], colorScale[4];
			int scissor[4];
			if ( !R_Volumetric_FogPass( state.settings, record, lightScissor, fog, boundsMin, boundsMax, scissor, colorScale ) ) {
				continue;
			}
			if ( !boundFog ) {
				if ( !RB_Volumetric_BindAndClear( state, rbVolumetricFogTargets[state.slot], state.fogTargetCleared ) ) {
					break;
				}
				boundFog = true;
			}
			RB_Volumetric_TargetScissor( state, scissor[0], scissor[1], scissor[2], scissor[3] );
			float fogParams0[4], fogParams2[4];
			memcpy( fogParams0, params0, sizeof( fogParams0 ) );
			R_Volumetric_PackMediumParams( state.settings, record, &fog, fogParams0, fogParams2 );
			RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS0, fogParams0 );
			RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS2, fogParams2 );
			RB_Volumetric_UploadFogUniforms( program, fog );
			RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MIN, boundsMin );
			RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MAX, boundsMax );
			RB_Volumetric_DrawStages( program, record, colorScale, fog.extinction, state.stats.fogPasses );
			drewAny = true;
		}
	}

	if ( usedRawDepthSampler ) {
		glBindSampler( 3, 0 );
	} else {
		RB_Volumetric_BindTexture( 3, shadow->image );
		glTexParameteri( shadowTarget, GL_TEXTURE_COMPARE_MODE, savedCompare );
		glTexParameteri( shadowTarget, GL_TEXTURE_MIN_FILTER, savedMinFilter );
		glTexParameteri( shadowTarget, GL_TEXTURE_MAG_FILTER, savedMagFilter );
	}
	for ( int unit = 3; unit >= 0; unit-- ) {
		RB_Volumetric_BindTexture( unit, NULL );
	}
	backEnd.renderTexture = sceneTarget;
	RB_Volumetric_EndPass( state, saved );

	if ( drewAny ) {
		state.budgetUsed++;
		R_Volumetric_CountScattered( state.stats, outcome, record );
	} else {
		R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
	}
}

// Opens the pass on first use, then sets the state a deferred batch draws
// with. It runs for every batch, before its target is bound and cleared: the
// clear needs the colour mask on, and allocating a target binds the new image
// on the active texture unit.
static void RB_Volumetric_BeginBatch( const rbVolumetricView_t &state, const rbVolumetricProgram_t *program,
		rbVolumetricSavedState_t &saved, bool &passOpen ) {
	if ( !passOpen ) {
		RB_Volumetric_BeginPass( saved );
		passOpen = true;
	}
	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
	glUseProgramObjectARB( program->program );
	RB_Volumetric_UploadViewUniforms( state, program );
	RB_Volumetric_BindTexture( 0, rbVolumetricDepthImages[state.slot] );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
}

// Whether a deferred light has a haze or fog pass to draw: the conditions
// batches 1 and 2 of RB_Volumetric_GL_FlushDeferred draw it under.
static bool RB_Volumetric_DeferredLightHasPass( const rbVolumetricView_t &state, const rbVolumetricDeferredLight_t &entry ) {
	if ( state.settings.scattering > 0.0f && entry.record.hazeScale > 0.0f ) {
		return true;
	}
	for ( int f = 0; f < state.fogCount; f++ ) {
		float boundsMin[4], boundsMax[4], colorScale[4];
		int scissor[4];
		if ( R_Volumetric_FogPass( state.settings, entry.record, entry.scissor, state.fog[f],
				boundsMin, boundsMax, scissor, colorScale ) ) {
			return true;
		}
	}
	return false;
}

/*
==================
RB_Volumetric_GL_FlushDeferred

Draws all queued unshadowed lights in one FBO pass into the scattering target
and (when fog volumes overlap) one pass into the fog target, ordered by
priority inside the remaining r_volumetricMaxLights budget.
==================
*/
static void RB_Volumetric_GL_FlushDeferred( rbVolumetricView_t &state ) {
	if ( state.deferredCount <= 0 ) {
		return;
	}
	const int total = state.deferredCount;
	state.deferredCount = 0;

	for ( int i = 0; i < total; i++ ) {
		rbVolumetricDeferredOrder[i] = i;
	}
	int admittedCount = total;
	const int remainingBudget = state.settings.maxLights > 0
		? Max( 0, state.settings.maxLights - state.budgetUsed ) : total;
	if ( state.settings.maxLights > 0 && total > remainingBudget ) {
		// Under debug 2 shadowed-outcome lights keep first claim in view order
		// to match debug 1; non-shadowed fill lights fill remaining slots by priority.
		for ( int i = 1; i < total; i++ ) {
			const int key = rbVolumetricDeferredOrder[i];
			const rbVolumetricDeferredLight_t &keyEntry = rbVolumetricDeferred[key];
			const bool keyShadowed = state.settings.debug == 2
				&& keyEntry.outcome == VOLUMETRIC_LIGHT_SHADOW_MAPPED;
			int j = i - 1;
			while ( j >= 0 ) {
				const rbVolumetricDeferredLight_t &cur = rbVolumetricDeferred[rbVolumetricDeferredOrder[j]];
				const bool curShadowed = state.settings.debug == 2
					&& cur.outcome == VOLUMETRIC_LIGHT_SHADOW_MAPPED;
				bool swap = false;
				if ( keyShadowed != curShadowed ) {
					swap = keyShadowed;
				} else if ( !keyShadowed && cur.priority < keyEntry.priority ) {
					swap = true;
				}
				if ( !swap ) {
					break;
				}
				rbVolumetricDeferredOrder[j + 1] = rbVolumetricDeferredOrder[j];
				j--;
			}
			rbVolumetricDeferredOrder[j + 1] = key;
		}
		admittedCount = remainingBudget;
		for ( int i = admittedCount; i < total; i++ ) {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_BUDGET );
		}
	}
	if ( admittedCount <= 0 ) {
		return;
	}

	const rbVolumetricProgram_t *program = RB_Volumetric_Program( RB_VOL_PROGRAM_UNSHADOWED );
	if ( program == NULL || !RB_Volumetric_EnsureDepth( state ) ) {
		for ( int i = 0; i < admittedCount; i++ ) {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		}
		return;
	}

	idRenderTexture *sceneTarget = backEnd.renderTexture;
	bool passOpen = false;
	rbVolumetricSavedState_t saved;
	float params0[4], params1Unused[4], params2[4];
	R_Volumetric_PackViewParams( state.settings, params0, params1Unused );
	bool drewLight[RB_VOLUMETRIC_MAX_DEFERRED];
	memset( drewLight, 0, sizeof( bool ) * admittedCount );
	bool scatterTargetFailed = false;
	bool fogTargetFailed = false;

	// Batch 1: ambient haze passes for all deferred lights in ONE FBO bind.
	if ( state.settings.scattering > 0.0f ) {
		bool boundScatter = false;
		for ( int idx = 0; idx < admittedCount; idx++ ) {
			const rbVolumetricDeferredLight_t &entry = rbVolumetricDeferred[rbVolumetricDeferredOrder[idx]];
			if ( entry.record.hazeScale <= 0.0f ) {
				continue;
			}
			if ( !boundScatter ) {
				if ( !RB_Volumetric_EnsureScatterTarget( state ) ) {
					scatterTargetFailed = true;
					break;
				}
				RB_Volumetric_BeginBatch( state, program, saved, passOpen );
				if ( !RB_Volumetric_BindAndClear( state, rbVolumetricScatterTargets[state.slot], state.targetCleared ) ) {
					scatterTargetFailed = true;
					break;
				}
				boundScatter = true;
			}
			RB_Volumetric_TargetScissor( state, entry.scissor[0], entry.scissor[1], entry.scissor[2], entry.scissor[3] );
			float hazeParams0[4];
			memcpy( hazeParams0, params0, sizeof( hazeParams0 ) );
			R_Volumetric_PackMediumParams( state.settings, entry.record, NULL, hazeParams0, params2 );
			RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS0, hazeParams0 );
			RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS2, params2 );
			RB_Volumetric_Uniform4( program, RB_VOL_U_LIGHT_ORIGIN, entry.record.origin );
			RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MIN, entry.record.boundsMin );
			RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MAX, entry.record.boundsMax );
			RB_Volumetric_BindTexture( 2, entry.record.falloffImage );
			static const float oneScale[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			RB_Volumetric_DrawStages( program, entry.record, oneScale, 0.0f, state.stats.passes );
			drewLight[idx] = true;
		}
	}

	// Batch 2: fog volume passes for all deferred lights in ONE FBO bind.
	if ( state.fogCount > 0 ) {
		bool boundFog = false;
		for ( int idx = 0; idx < admittedCount && !fogTargetFailed; idx++ ) {
			const rbVolumetricDeferredLight_t &entry = rbVolumetricDeferred[rbVolumetricDeferredOrder[idx]];
			for ( int f = 0; f < state.fogCount; f++ ) {
				const volumetricFogVolume_t &fog = state.fog[f];
				float boundsMin[4], boundsMax[4], colorScale[4];
				int scissor[4];
				if ( !R_Volumetric_FogPass( state.settings, entry.record, entry.scissor, fog,
						boundsMin, boundsMax, scissor, colorScale ) ) {
					continue;
				}
				if ( !boundFog ) {
					if ( !RB_Volumetric_EnsureFogTarget( state ) ) {
						fogTargetFailed = true;
						break;
					}
					RB_Volumetric_BeginBatch( state, program, saved, passOpen );
					if ( !RB_Volumetric_BindAndClear( state, rbVolumetricFogTargets[state.slot], state.fogTargetCleared ) ) {
						fogTargetFailed = true;
						break;
					}
					boundFog = true;
				}
				RB_Volumetric_TargetScissor( state, scissor[0], scissor[1], scissor[2], scissor[3] );
				float fogParams0[4], fogParams2[4];
				memcpy( fogParams0, params0, sizeof( fogParams0 ) );
				R_Volumetric_PackMediumParams( state.settings, entry.record, &fog, fogParams0, fogParams2 );
				RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS0, fogParams0 );
				RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS2, fogParams2 );
				RB_Volumetric_UploadFogUniforms( program, fog );
				RB_Volumetric_Uniform4( program, RB_VOL_U_LIGHT_ORIGIN, entry.record.origin );
				RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MIN, boundsMin );
				RB_Volumetric_Uniform4( program, RB_VOL_U_BOUNDS_MAX, boundsMax );
				RB_Volumetric_BindTexture( 2, entry.record.falloffImage );
				RB_Volumetric_DrawStages( program, entry.record, colorScale, fog.extinction, state.stats.fogPasses );
				drewLight[idx] = true;
			}
		}
	}

	if ( passOpen ) {
		for ( int unit = 2; unit >= 0; unit-- ) {
			RB_Volumetric_BindTexture( unit, NULL );
		}
		backEnd.renderTexture = sceneTarget;
		RB_Volumetric_EndPass( state, saved );
	} else if ( scatterTargetFailed || fogTargetFailed ) {
		// The first target to be made failed, before any pass opened.
		RB_Volumetric_RebindSceneTarget( sceneTarget );
	}

	for ( int idx = 0; idx < admittedCount; idx++ ) {
		const rbVolumetricDeferredLight_t &entry = rbVolumetricDeferred[rbVolumetricDeferredOrder[idx]];
		if ( drewLight[idx] ) {
			state.budgetUsed++;
			R_Volumetric_CountScattered( state.stats, entry.outcome, entry.record );
		} else if ( ( scatterTargetFailed || fogTargetFailed ) && RB_Volumetric_DeferredLightHasPass( state, entry ) ) {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_FAILED );
		} else {
			R_Volumetric_CountOutcome( state.stats, VOLUMETRIC_LIGHT_SKIPPED_NO_STAGE );
		}
	}
}

/*
==================
RB_Volumetric_DrawComposite

The depth-aware filter of one scattering target over the scene target that
is current. additive lays it on as it is (the fog scattering); otherwise the
scene is attenuated by the medium first, or replaced under r_volumetricDebug.
==================
*/
static void RB_Volumetric_DrawComposite( rbVolumetricView_t &state, const rbVolumetricProgram_t *program,
		idImage *scatterImage, bool hasScatter, bool additive ) {
	rbVolumetricSavedState_t saved;
	RB_Volumetric_BeginPass( saved );
	glViewport( state.sceneX, state.sceneY, state.sceneWidth, state.sceneHeight );
	glScissor( state.sceneX, state.sceneY, state.sceneWidth, state.sceneHeight );
	if ( additive ) {
		GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS );
	} else {
		GL_State( state.settings.debug != 0
			? ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS )
			: ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_SRC_ALPHA | GLS_DEPTHMASK | GLS_DEPTHFUNC_ALWAYS ) );
	}
	glUseProgramObjectARB( program->program );
	const float sceneInfo[4] = {
		static_cast<float>( state.sceneWidth ), static_cast<float>( state.sceneHeight ),
		static_cast<float>( state.targetWidth ), static_cast<float>( state.targetHeight )
	};
	const float targetInfo[4] = { static_cast<float>( state.sceneX ), static_cast<float>( state.sceneY ), 0.0f, 0.0f };
	float params0[4], params1Unused[4];
	R_Volumetric_PackViewParams( state.settings, params0, params1Unused );
	const float compositeLimit = state.settings.totalLimit > 0.0f
		? ( additive ? Max( state.settings.totalLimit, 1.0f ) : state.settings.totalLimit ) : 0.0f;
	const float params1[4] = {
		hasScatter ? 1.0f : 0.0f,
		compositeLimit,
		( additive || state.settings.debug != 0 ) ? 1.0f : 0.0f,
		static_cast<float>( state.settings.resolutionDivisor )
	};
	RB_Volumetric_Uniform4( program, RB_VOL_U_DEPTH_ROW, state.depthRow );
	RB_Volumetric_Uniform4( program, RB_VOL_U_RAY_SCALE, state.rayScale );
	RB_Volumetric_Uniform4( program, RB_VOL_U_SCENE_INFO, sceneInfo );
	RB_Volumetric_Uniform4( program, RB_VOL_U_TARGET_INFO, targetInfo );
	RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS0, params0 );
	RB_Volumetric_Uniform4( program, RB_VOL_U_PARAMS1, params1 );
	RB_Volumetric_BindTexture( 0, rbVolumetricDepthImages[state.slot] );
	glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
	RB_Volumetric_BindTexture( 1, hasScatter ? scatterImage : globalImages->blackImage );
	RB_Volumetric_DrawCoveringTriangle();
	RB_Volumetric_BindTexture( 1, NULL );
	RB_Volumetric_BindTexture( 0, NULL );
	RB_Volumetric_EndPass( state, saved );
	// The pass leaves blending to the next GL_State.
	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO );
}

/*
==================
RB_Volumetric_GL_Composite

After the opaque scene and its pre-fog material stages, before fog, blend
lights and translucent surfaces: scene * transmittance + scattering. Flushes
any deferred unshadowed lights first in one FBO pass. Publishes the view's
record unless light scattered in a fog volume: then
RB_Volumetric_GL_CompositeFog does, after the fog.
==================
*/
void RB_Volumetric_GL_Composite( void ) {
	rbVolumetricView_t &state = rbVolumetricView;
	if ( !state.began ) {
		return;
	}
	state.began = false;
	if ( !state.settings.active ) {
		if ( state.settings.requested ) {
			R_Volumetric_PublishViewStats( "OpenGL", state.stats );
		}
		return;
	}
	RB_Volumetric_GL_FlushDeferred( state );

	const rbVolumetricProgram_t *program = RB_Volumetric_Program( RB_VOL_PROGRAM_COMPOSITE );
	const bool hasScatter = state.stats.passes > 0 && state.targetCleared && rbVolumetricScatterImages[state.slot] != NULL;
	if ( program == NULL || !RB_Volumetric_EnsureDepth( state )
			|| ( !hasScatter && ( globalImages == NULL || globalImages->blackImage == NULL ) ) ) {
		state.stats.declineReason = "composite-unavailable";
		R_Volumetric_PublishViewStats( "OpenGL", state.stats );
		return;
	}
	RB_Volumetric_DrawComposite( state, program, rbVolumetricScatterImages[state.slot], hasScatter, false );
	backEnd.currentRenderCopied = false;

	state.stats.composited = true;
	state.stats.width = state.targetWidth;
	state.stats.height = state.targetHeight;
	if ( state.fogTargetCleared && state.stats.fogPasses > 0 ) {
		state.fogPending = true;
		return;
	}
	R_Volumetric_PublishViewStats( "OpenGL", state.stats );
}

/*
==================
RB_Volumetric_GL_CompositeFog

After fog and blend lights: adds the light scattered in the fog volumes. The
classic fog pass has laid the fog's own colour over the scene by then, and
the march already dimmed each step by the fog in front of it.
==================
*/
void RB_Volumetric_GL_CompositeFog( void ) {
	rbVolumetricView_t &state = rbVolumetricView;
	if ( !state.fogPending ) {
		return;
	}
	state.fogPending = false;
	const rbVolumetricProgram_t *program = RB_Volumetric_Program( RB_VOL_PROGRAM_COMPOSITE );
	if ( program != NULL && rbVolumetricFogImages[state.slot] != NULL && state.stats.fogPasses > 0 ) {
		RB_Volumetric_DrawComposite( state, program, rbVolumetricFogImages[state.slot], true, true );
		backEnd.currentRenderCopied = false;
		state.stats.fogComposited = true;
	}
	R_Volumetric_PublishViewStats( "OpenGL", state.stats );
}

void RB_Volumetric_GL_Shutdown( void ) {
	for ( int i = 0; i < RB_VOL_PROGRAM_COUNT; i++ ) {
		if ( glConfig.isInitialized && rbVolumetricPrograms[i].generation == tr.glContextGeneration ) {
			RB_Volumetric_FreeProgram( rbVolumetricPrograms[i] );
		} else {
			memset( &rbVolumetricPrograms[i], 0, sizeof( rbVolumetricPrograms[i] ) );
		}
	}
	// The images belong to the image manager.
	for ( int i = 0; i < VOLUMETRIC_TARGET_SLOTS; i++ ) {
		if ( rbVolumetricScatterTargets[i] != NULL ) {
			tr.DestroyRenderTexture( rbVolumetricScatterTargets[i] );
			rbVolumetricScatterTargets[i] = NULL;
		}
		if ( rbVolumetricFogTargets[i] != NULL ) {
			tr.DestroyRenderTexture( rbVolumetricFogTargets[i] );
			rbVolumetricFogTargets[i] = NULL;
		}
		rbVolumetricDepthImages[i] = NULL;
		rbVolumetricScatterImages[i] = NULL;
		rbVolumetricFogImages[i] = NULL;
	}
	if ( rbVolumetricRawDepthSampler != 0 ) {
		if ( glConfig.isInitialized && rbVolumetricRawDepthSamplerGen == tr.glContextGeneration && glDeleteSamplers != NULL ) {
			glDeleteSamplers( 1, &rbVolumetricRawDepthSampler );
		}
		rbVolumetricRawDepthSampler = 0;
		rbVolumetricRawDepthSamplerGen = -1;
	}
	memset( &rbVolumetricPool, 0, sizeof( rbVolumetricPool ) );
	memset( &rbVolumetricView, 0, sizeof( rbVolumetricView ) );
}
