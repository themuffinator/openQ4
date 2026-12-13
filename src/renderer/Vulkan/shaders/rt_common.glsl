// Copyright (C) 2026 DarkMatter Productions
// Shared Vulkan Ray Tracing (RT-02..RT-05) structures, descriptors, BRDF,
// exact id Tech 4 light evaluation, and alpha-tested ray-query helpers.

#ifndef RT_SCENE_SET
#define RT_SCENE_SET 0
#endif

// Instance visibility masks (must match vk_RayTracing.h)
const uint RT_MASK_OPAQUE_CASTER      = 0x01u;
const uint RT_MASK_NOSELF_CASTER      = 0x02u;
const uint RT_MASK_SHADOW_ONLY        = 0x04u;
const uint RT_MASK_SHADOW_ONLY_NOSELF = 0x08u;
const uint RT_MASK_PLAYER_BODY        = 0x10u;
const uint RT_MASK_VIEW_WEAPON        = 0x20u;
const uint RT_MASK_EMISSIVE           = 0x40u;
const uint RT_MASK_NO_SHADOW          = 0x80u;

const uint RT_SHADOW_MASK             = RT_MASK_OPAQUE_CASTER | RT_MASK_NOSELF_CASTER | RT_MASK_SHADOW_ONLY | RT_MASK_SHADOW_ONLY_NOSELF | RT_MASK_PLAYER_BODY;
const uint RT_SHADOW_MASK_SKIP_NOSELF = RT_MASK_OPAQUE_CASTER | RT_MASK_SHADOW_ONLY | RT_MASK_PLAYER_BODY;
const uint RT_AO_MASK                 = RT_MASK_OPAQUE_CASTER | RT_MASK_NOSELF_CASTER | RT_MASK_EMISSIVE;
const uint RT_SECONDARY_MASK          = 0xFFu & ~(RT_MASK_VIEW_WEAPON | RT_MASK_SHADOW_ONLY | RT_MASK_SHADOW_ONLY_NOSELF);
const uint RT_PRIMARY_MASK            = 0xFFu & ~(RT_MASK_PLAYER_BODY | RT_MASK_SHADOW_ONLY | RT_MASK_SHADOW_ONLY_NOSELF);

// Instance flags packed into RTInstanceDesc.geo.w bits 16..23
const uint RT_INST_DYNAMIC        = 1u << 0u;
const uint RT_INST_NO_SELF_SHADOW = 1u << 1u;
const uint RT_INST_TWO_SIDED      = 1u << 2u;
const uint RT_INST_TRANSLUCENT    = 1u << 3u;
const uint RT_INST_EMISSIVE       = 1u << 4u;
const uint RT_INST_WEAPON         = 1u << 5u;
const uint RT_INST_PLAYER_BODY    = 1u << 6u;
const uint RT_INST_ALPHA_TEST     = 1u << 7u;

// Material flags packed into uintBitsToFloat(RTMaterial.uvMatrixS.w)
const uint RT_MAT_PBR             = 1u << 0u;
const uint RT_MAT_NORMAL_XYZ      = 1u << 1u;
const uint RT_MAT_NORMAL_RG       = 1u << 2u;
const uint RT_MAT_GLASS           = 1u << 3u;
const uint RT_MAT_WATER           = 1u << 4u;
const uint RT_MAT_SKY             = 1u << 5u;
const uint RT_MAT_ALPHA_TEST      = 1u << 6u;
const uint RT_MAT_EMISSIVE        = 1u << 7u;
const uint RT_MAT_REFLECTIVE      = 1u << 8u;
const uint RT_MAT_TRANSLUCENT     = 1u << 9u;
const uint RT_MAT_ORM_PACKED      = 1u << 10u;
const uint RT_MAT_SHADOW_ONLY     = 1u << 11u;
const uint RT_MAT_SVC_MODULATE      = 1u << 12u;
const uint RT_MAT_SVC_INVERSE       = 1u << 13u;
const uint RT_MAT_MIRROR            = 1u << 14u;
const uint RT_MAT_ALBEDO_LINEAR_TEX = 1u << 15u;
const uint RT_MAT_EMIS_LINEAR_TEX   = 1u << 16u;

// Light flags packed into uintBitsToFloat(RTLight.colorFlags.w)
const uint RT_LIGHT_POINT         = 1u << 0u;
const uint RT_LIGHT_PARALLEL      = 1u << 1u;
const uint RT_LIGHT_AMBIENT       = 1u << 2u;
const uint RT_LIGHT_NO_SHADOWS    = 1u << 3u;
const uint RT_LIGHT_OFFSCREEN     = 1u << 4u;

const uint RT_TEX_INVALID         = 0xFFFFFFFFu;
const float RT_PI                 = 3.14159265359;
const float RT_INV_PI             = 0.31830988618;

struct RTVertex {
    vec4 posU;       // xyz = local position, w = st.x
    vec4 normV;      // xyz = local normal,   w = st.y
    vec4 tangentS;   // xyz = local tangent0, w = bitangent sign (+1/-1)
    vec4 prevPosCol; // xyz = prev local pos, w = packed RGBA8 color
};

struct RTInstanceDesc {
    uvec4 geo;       // x=vertOffset, y=indexOffset, z=materialIdx, w=(entityId&0xFFFF)|(flags<<16)
    vec4  modelRow0;
    vec4  modelRow1;
    vec4  modelRow2;
};

struct RTMaterial {
    uvec4 texIndices;    // x=diffuse/albedo, y=bump/normal, z=specular/ORM, w=emissive
    vec4  diffuseColor;  // rgb = diffuse tint, a = alphaTest threshold (<0 = opaque)
    vec4  specularColor; // rgb = specular tint, a = roughness (0.045..1.0)
    vec4  emissiveColor; // rgb = linear emissive radiance, a = metallic (0..1)
    vec4  uvMatrixS;     // xy = diffuseS.xy, z = diffuseS.w, w = uintBitsToFloat(matFlags)
    vec4  uvMatrixT;     // xy = diffuseT.xy, z = diffuseT.w, w = IOR
    vec4  bumpUvS;       // xy = bumpS.xy, z = bumpS.w, w = opacity
    vec4  bumpUvT;       // xy = bumpT.xy, z = bumpT.w, w = indirectEmissiveWeight
};

struct RTLight {
    vec4 originRadius; // xyz = globalLightOrigin, w = soft-shadow virtual radius
    vec4 colorFlags;   // rgb = evaluated light RGB * lightScale, w = uintBitsToFloat(lightFlags)
    vec4 boxRadius;    // xyz = authored lightRadius, w = uintBitsToFloat(falloffTexIdx)
    vec4 projTex;      // x = uintBitsToFloat(projTexIdx), y = maxRange, z = powerWeight, w = shadowBias
    vec4 lightProj0;   // S plane (raw bounds / grid / box-clip)
    vec4 lightProj1;   // T plane
    vec4 lightProj2;   // Q plane
    vec4 lightProj3;   // Falloff S plane
    vec4 projUvS;      // xy, z=offset, w=hasStageMatrix (>0.5)
    vec4 projUvT;      // xy, z=offset, w=reserved
};

struct RTEmissiveTri {
    vec4 v0Area;     // xyz = world v0, w = area
    vec4 v1Weight;   // xyz = world v1, w = uintBitsToFloat(primId)
    vec4 v2Cdf;      // xyz = world v2, w = prefix CDF (0..1)
    vec4 radiance;   // rgb = calibrated indirect radiance, w = uintBitsToFloat(instIdx)
};

// ReSTIR-DI reservoir (32 bytes = 2x vec4)
struct RTReservoir {
    vec4 sampleData; // x=uintBitsToFloat(lightOrTriIdx | (isEmissive<<31)), y=weightSum, z=M, w=W
    vec4 targetPos;  // xyz=sampled world light point, w=targetPdf
};

// Cascaded GPU spatial light grid cell (128 bytes = 32 uints, RT-09)
const uint RT_LIGHT_GRID_CASCADES = 3u;
const uint RT_LIGHT_GRID_DIM_X    = 16u;
const uint RT_LIGHT_GRID_DIM_Y    = 16u;
const uint RT_LIGHT_GRID_DIM_Z    = 8u;
const uint RT_LIGHT_GRID_MAX_LIGHTS = 16u;
const uint RT_LIGHT_GRID_MAX_EMISSIVES = 12u;
const float RT_LIGHT_GRID_SCALES[3] = float[3](1.0, 3.0, 9.0);

struct RTLightGridCell {
    uvec4 header; // x=numLights(<=16), y=numEmissives(<=12), z=totalOverlappingLights, w=reserved
    uint  lightIdx[16];
    uint  emissiveIdx[12];
};

// Camera-adaptive hashed world-space irradiance cache entry (32 bytes, RT-10)
const uint RT_IRRAD_CACHE_ENTRIES = 262144u;
const uint RT_IRRAD_CACHE_MASK    = RT_IRRAD_CACHE_ENTRIES - 1u;

struct RTIrradCacheCell {
    uvec4 meta;     // x=keyLo, y=keyHi, z=(lastFrameAge | (cooldown<<16)), w=sampleCount
    vec4  radiance; // rgb=resolved linear irradiance, a=variance/confidence
};

#ifndef RT_NO_RAY_QUERY
layout(set = RT_SCENE_SET, binding = 0) uniform accelerationStructureEXT rtTLAS;
#endif
layout(set = RT_SCENE_SET, binding = 1, std430) readonly buffer RTStaticVertsBuf { RTVertex verts[]; } rtStaticVerts;
layout(set = RT_SCENE_SET, binding = 2, std430) readonly buffer RTStaticIndicesBuf { uint indices[]; } rtStaticIndices;
layout(set = RT_SCENE_SET, binding = 3, std430) readonly buffer RTDynamicVertsBuf { RTVertex verts[]; } rtDynamicVerts;
layout(set = RT_SCENE_SET, binding = 4, std430) readonly buffer RTDynamicIndicesBuf { uint indices[]; } rtDynamicIndices;
layout(set = RT_SCENE_SET, binding = 5, std430) readonly buffer RTInstancesBuf { RTInstanceDesc instances[]; } rtInstances;
layout(set = RT_SCENE_SET, binding = 6, std430) readonly buffer RTMaterialsBuf { RTMaterial materials[]; } rtMaterials;
layout(set = RT_SCENE_SET, binding = 7, std430) readonly buffer RTLightsBuf { RTLight lights[]; } rtLights;
layout(set = RT_SCENE_SET, binding = 8, std430) readonly buffer RTEmissivesBuf { RTEmissiveTri tris[]; } rtEmissives;

layout(set = RT_SCENE_SET, binding = 9, std140) uniform RTFrameParams {
    mat4  viewProj;
    mat4  invViewProj;
    mat4  prevViewProj;
    mat4  viewMatrix;
    vec4  cameraOrigin;    // xyz = camera world origin, w = zNear
    vec4  cameraForward;   // xyz = forward, w = zFar
    vec4  cameraRight;     // xyz = right, w = tanHalfFovX
    vec4  cameraUp;        // xyz = up, w = tanHalfFovY
    uvec4 viewportInfo;    // x = rtW, y = rtH, z = frameIndex, w = accumFrame
    uvec4 counts;          // x = direct|(total<<16), y = numEmissiveTris, z = numInstances|(bindlessCap<<16), w = flags
    vec4  calibration;     // x = indirectGain, y = emissiveGain, z = ambientCarry, w = lightRadiusScale
    vec4  skyInfo;         // rgb = fallback sky color, w = hasSkyCube (>0.5)
    vec4  tuning;          // x = bounces, y = spp, z = debugMode, w = rngSeed
    vec4  vpRect;          // xy = viewport origin (px), zw = native viewport size (px)
    vec4  gridCenter;      // xyz = snapped cascade0 center, w = baseCellSize (RT-09)
    vec4  cacheInfo;       // x = voxelBaseSize, y = frameCount, z = giScale, w = rtScale (RT-10/11)
    vec4  jitterInfo;      // xy = curJitterPx, zw = prevJitterPx (trace-res pixels, top-down; 0 when TAAU off)
} rtParams;

#ifndef RT_NO_BINDLESS
layout(set = RT_SCENE_SET, binding = 10) uniform sampler2D rtBindlessTex[];
#endif
layout(set = RT_SCENE_SET, binding = 11) uniform samplerCube rtSkyCube;
layout(set = RT_SCENE_SET, binding = 13) uniform sampler2D rtBlueNoiseTex;

#if !defined(RT_FRAGMENT_STAGE) || defined(RT_FRAG_GRID_CACHE)
#ifdef RT_LIGHT_GRID_RW
layout(set = RT_SCENE_SET, binding = 14, std430) buffer RTLightGridBuf { RTLightGridCell cells[]; } rtLightGrid;
#else
layout(set = RT_SCENE_SET, binding = 14, std430) readonly buffer RTLightGridBuf { RTLightGridCell cells[]; } rtLightGrid;
#endif
#endif
#ifndef RT_FRAGMENT_STAGE
#ifdef RT_IRRAD_CACHE_RW
layout(set = RT_SCENE_SET, binding = 15, std430) coherent buffer RTIrradAccumBuf { uvec4 entries[]; } rtIrradAccum;
#else
layout(set = RT_SCENE_SET, binding = 15, std430) readonly buffer RTIrradAccumBuf { uvec4 entries[]; } rtIrradAccum;
#endif
#endif
#if !defined(RT_FRAGMENT_STAGE) || defined(RT_FRAG_GRID_CACHE)
#ifdef RT_IRRAD_CACHE_RW
layout(set = RT_SCENE_SET, binding = 16, std430) coherent buffer RTIrradResolvedBuf { RTIrradCacheCell entries[]; } rtIrradResolved;
#else
layout(set = RT_SCENE_SET, binding = 16, std430) readonly buffer RTIrradResolvedBuf { RTIrradCacheCell entries[]; } rtIrradResolved;
#endif
#endif

// Frame flags packed in rtParams.counts.w
const uint RT_FLAG_HYBRID         = 1u << 0u;
const uint RT_FLAG_PATHTRACE      = 1u << 1u;
const uint RT_FLAG_RESTIR         = 1u << 2u;
const uint RT_FLAG_DENOISE        = 1u << 3u;
const uint RT_FLAG_PRIMARY_RAYS   = 1u << 4u;
const uint RT_FLAG_REFERENCE_ACC  = 1u << 5u;
const uint RT_FLAG_LINEAR_TARGET  = 1u << 6u;
const uint RT_FLAG_LOWER_ORIGIN   = 1u << 7u;
const uint RT_FLAG_HAS_MOTION     = 1u << 8u;
const uint RT_FLAG_SHADOWS        = 1u << 9u;
const uint RT_FLAG_AO             = 1u << 10u;
const uint RT_FLAG_REFLECTIONS    = 1u << 11u;
const uint RT_FLAG_LIGHT_GRID     = 1u << 12u;
const uint RT_FLAG_IRRAD_CACHE    = 1u << 13u;
const uint RT_FLAG_SH1_DETAIL     = 1u << 14u;
const uint RT_FLAG_HYBRID_GI      = 1u << 15u;

// Light count helpers: low 16 bits = direct lights [0..numDirect-1],
// high 16 bits = total lights (direct + ambient [numDirect..numTotal-1]).
uint RT_NumDirectLights() {
    return rtParams.counts.x & 0xFFFFu;
}

uint RT_NumTotalLights() {
    return rtParams.counts.x >> 16u;
}

uint RT_NumInstances() {
    return rtParams.counts.z & 0xFFFFu;
}

uint RT_BindlessCapacity() {
    uint cap = rtParams.counts.z >> 16u;
    return (cap > 0u) ? cap : 4096u;
}

// ---------------------------------------------------------------------------
// Fast deterministic RNG & color/space conversions
// ---------------------------------------------------------------------------

uint RT_PCGHash(inout uint state) {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float RT_Rand(inout uint state) {
    return float(RT_PCGHash(state)) * (1.0 / 4294967296.0);
}

uint RT_InitRng(uvec2 pixel, uint frame, uint salt) {
    uint s = pixel.x * 1973u ^ pixel.y * 9277u ^ (frame * 26699u) ^ (salt * 104729u) ^ uint(rtParams.tuning.w);
    RT_PCGHash(s);
    return s;
}

// Cranley-Patterson-rotated Roberts R2 + 64x64 Void-and-Cluster Blue Noise (RT-08).
// Clean-room GPLv3: spatially blue-noise for SVGF wavelet cancellation, temporally
// golden-ratio / Roberts R2 low-discrepancy for O(1/N) convergence, 100% repeatable
// under r_rtDeterministic 1 (since frame advances deterministically from 0).
const vec2  RT_R2_ALPHA    = vec2(0.75487766624669276, 0.56984029099805327);
const vec2  RT_R2_ALPHA_HI = vec2(0.978920946453545,   0.065831928026196);
const float RT_PHI1        = 0.61803398874989485;
const float RT_PHI1_HI     = 0.467217919569309;

vec4 RT_FetchBlueNoise(uvec2 pix) {
    return texelFetch(rtBlueNoiseTex, ivec2(pix & 63u), 0);
}

vec2 RT_LDSample2D(uvec2 pix, uint frame, uint dimPair) {
    uvec2 tilePix = pix + uvec2(dimPair * 17u, dimPair * 31u);
    vec4 bn = texelFetch(rtBlueNoiseTex, ivec2(tilePix & 63u), 0);
    vec2 base = ((dimPair & 1u) == 0u) ? bn.xy : bn.zw;
    uint idx = (frame + dimPair * 131u) & 0xFFFFFFu;
    float lo = float(idx & 0xFFFu);
    float hi = float(idx >> 12u);
    vec2 r2 = fract(fract(RT_R2_ALPHA * lo) + fract(RT_R2_ALPHA_HI * hi) + vec2(0.5));
    return fract(base + r2);
}

float RT_LDSample1D(uvec2 pix, uint frame, uint dim) {
    uvec2 tilePix = pix + uvec2(dim * 23u, dim * 41u);
    vec4 bn = texelFetch(rtBlueNoiseTex, ivec2(tilePix & 63u), 0);
    float base = bn[dim & 3u];
    uint idx = (frame + dim * 97u) & 0xFFFFFFu;
    float lo = float(idx & 0xFFFu);
    float hi = float(idx >> 12u);
    return fract(base + fract(fract(RT_PHI1 * lo) + fract(RT_PHI1_HI * hi) + 0.5));
}

float RT_Luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 RT_SRGBToLinear(vec3 srgb) {
    vec3 c = max(srgb, vec3(0.0));
    return pow(c, vec3(2.2));
}

vec3 RT_LinearToSRGB(vec3 lin) {
    vec3 c = max(lin, vec3(0.0));
    return pow(c, vec3(1.0 / 2.2));
}

vec3 RT_SafeNormalize(vec3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-12 ? v * inversesqrt(l2) : vec3(0.0, 0.0, 1.0);
}

// P2-1: Per-channel NaN/Inf/negative sanitization to prevent SVGF/wavelet poisoning
vec3 RT_SanitizeColor(vec3 c) {
    bvec3 bad = bvec3(isnan(c.x) || isinf(c.x), isnan(c.y) || isinf(c.y), isnan(c.z) || isinf(c.z));
    return mix(clamp(c, vec3(0.0), vec3(65504.0)), vec3(0.0), bad);
}

vec4 RT_SanitizeVec4(vec4 v) {
    bvec4 bad = bvec4(isnan(v.x) || isinf(v.x), isnan(v.y) || isinf(v.y),
                      isnan(v.z) || isinf(v.z), isnan(v.w) || isinf(v.w));
    return mix(clamp(v, vec4(-65504.0), vec4(65504.0)), vec4(0.0), bad);
}

// Octahedral unit-vector encode/decode for compact geometric normal storage (RT-08)
vec2 RT_OctWrap(vec2 v) {
    vec2 s = vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
    return (1.0 - abs(v.yx)) * s;
}

vec2 RT_OctEncode(vec3 n) {
    float invL1 = 1.0 / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    vec2 p = n.xy * invL1;
    return (n.z < 0.0) ? RT_OctWrap(p) : p;
}

vec3 RT_OctDecode(vec2 e) {
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x >= 0.0) ? -t : t;
    n.y += (n.y >= 0.0) ? -t : t;
    return RT_SafeNormalize(n);
}

// Sentinel-safe geometric normal decode: octahedral encoding maps [-1, 1]^2,
// including horizontal Z-up floors (0,0,+1) -> (0,0). Cleared/sky texels carry
// sentinel (2.0, 2.0), so any value within [-1.5, 1.5]^2 is a valid geo normal.
vec3 RT_DecodeGeoN(vec2 octGeo, vec3 fallbackN) {
    return (abs(octGeo.x) <= 1.5 && abs(octGeo.y) <= 1.5)
        ? RT_OctDecode(octGeo)
        : fallbackN;
}

// Exact 22-bit surface metadata pack/unpack for RGBA32F gWorldPosFlags.w (< 24 exact FP32 bits).
// Eliminates FP16 (>2048) entityId corruption and saves gEmissiveFlags.a fetches in RT passes.
// Layout: bits 0..3 = matBits (PBR|GLASS|WATER|MIRROR), bits 4..19 = entityId16, bits 20..21 = entityMode
// (entityMode: 0=normal, 1=worldNoSelf, 2=entNoSelf, 3=weapon).
void RT_UnpackSurfaceMeta(float packedMetaF, out uint outMatFlags, out uint outExcludeEnt,
                          out uint outShadowMask, out uint outEntityMode) {
    uint p = uint(max(packedMetaF, 0.0) + 0.5);
    uint mb = p & 0xFu;
    outMatFlags = ((mb & 1u) != 0u ? RT_MAT_PBR : 0u)
                | ((mb & 2u) != 0u ? RT_MAT_GLASS : 0u)
                | ((mb & 4u) != 0u ? RT_MAT_WATER : 0u)
                | ((mb & 8u) != 0u ? RT_MAT_MIRROR : 0u);
    uint entId = (p >> 4u) & 0xFFFFu;
    outEntityMode = (p >> 20u) & 3u;
    // View-weapon instances carry only RT_MASK_VIEW_WEAPON, which no shadow mask includes, so
    // mode 3 needs no own-entity exclusion and keeps the single-query shadow path.
    outExcludeEnt = (outEntityMode == 2u && entId > 0u) ? entId : 0xFFFFu;
    outShadowMask = (outEntityMode == 3u)
        ? (RT_SHADOW_MASK_SKIP_NOSELF & ~RT_MASK_PLAYER_BODY)
        : ((outEntityMode == 1u || outEntityMode == 2u) ? RT_SHADOW_MASK_SKIP_NOSELF : RT_SHADOW_MASK);
}

// Adaptive geometric-normal + eye-pullback ray origin offset (RT-08).
// Pulling slightly toward V (guaranteed on the open side of concave corners) while
// offsetting along the true triangle geoN prevents both normal-map self-intersection
// acne and concave-crease light leaks across near and far ranges.
vec3 RT_OffsetRayOrigin(vec3 worldPos, vec3 geoN, vec3 V, float camDist, float baseNormalBias) {
    float distScale = clamp(camDist * 0.0004, 0.0, 1.25);
    float nEps = max(baseNormalBias, 0.18) + distScale;
    float vEps = 0.15 + distScale * 0.75;
    float nDotV = clamp(dot(geoN, V), 0.0, 1.0);
    return worldPos + geoN * (nEps * mix(0.55, 1.0, nDotV)) + V * vEps;
}

void RT_BuildOrthonormalBasis(vec3 n, out vec3 t, out vec3 b) {
    float s = (n.z >= 0.0) ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z);
    float bx = n.x * n.y * a;
    t = vec3(1.0 + s * n.x * n.x * a, s * bx, -s * n.x);
    b = vec3(bx, s + n.y * n.y * a, -n.y);
}

vec3 RT_SampleCosineHemisphere(vec3 n, vec2 u) {
    float r = sqrt(clamp(u.x, 0.0, 1.0));
    float phi = 2.0 * RT_PI * u.y;
    float x = r * cos(phi);
    float y = r * sin(phi);
    float z = sqrt(max(0.0, 1.0 - u.x));
    vec3 t, b;
    RT_BuildOrthonormalBasis(n, t, b);
    return RT_SafeNormalize(t * x + b * y + n * z);
}

// GGX VNDF importance sampling (Heitz 2018)
vec3 RT_SampleGGXVNDF(vec3 N, vec3 V, float roughness, vec2 u) {
    float alpha = clamp(roughness * roughness, 0.002, 1.0);
    vec3 T, B;
    RT_BuildOrthonormalBasis(N, T, B);
    vec3 Ve = vec3(dot(V, T), dot(V, B), max(dot(V, N), 0.001));
    vec3 Vh = RT_SafeNormalize(vec3(alpha * Ve.x, alpha * Ve.y, Ve.z));
    float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
    vec3 T1 = lensq > 1e-7 ? vec3(-Vh.y, Vh.x, 0.0) * inversesqrt(lensq) : vec3(1.0, 0.0, 0.0);
    vec3 T2 = cross(Vh, T1);
    float r = sqrt(clamp(u.x, 0.0, 0.9999));
    float phi = 2.0 * RT_PI * u.y;
    float t1 = r * cos(phi);
    float t2 = r * sin(phi);
    float s = 0.5 * (1.0 + Vh.z);
    t2 = (1.0 - s) * sqrt(max(0.0, 1.0 - t1 * t1)) + s * t2;
    vec3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0, 1.0 - t1 * t1 - t2 * t2)) * Vh;
    vec3 Ne = RT_SafeNormalize(vec3(alpha * Nh.x, alpha * Nh.y, max(0.0, Nh.z)));
    return RT_SafeNormalize(T * Ne.x + B * Ne.y + N * Ne.z);
}

// ---------------------------------------------------------------------------
// Bindless texture sampling & vertex/material fetch
// ---------------------------------------------------------------------------

#ifndef RT_NO_BINDLESS
vec4 RT_SampleBindless(uint texIdx, vec2 uv, float lod) {
    if (texIdx == RT_TEX_INVALID || texIdx >= RT_BindlessCapacity()) {
        return vec4(1.0);
    }
    return textureLod(rtBindlessTex[nonuniformEXT(texIdx)], uv, lod);
}
#endif

vec2 RT_ApplyUvMatrix(vec2 st, vec4 matS, vec4 matT) {
    return vec2(st.x * matS.x + st.y * matS.y + matS.z,
                st.x * matT.x + st.y * matT.y + matT.z);
}

vec3 RT_DecodeNormalSample(vec4 s, uint matFlags) {
    vec3 n;
    if ((matFlags & RT_MAT_NORMAL_XYZ) != 0u) {
        n = s.rgb * 2.0 - 1.0;
    } else if ((matFlags & RT_MAT_NORMAL_RG) != 0u) {
        vec2 xy = s.rg * 2.0 - 1.0;
        n = vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy))));
    } else {
        // Quake 4 RXGB / AGB swizzle
        n = vec3(s.a, s.g, s.b) * 2.0 - 1.0;
    }
    return RT_SafeNormalize(n);
}

vec3 RT_TransformPoint(RTInstanceDesc inst, vec3 p) {
    vec4 p4 = vec4(p, 1.0);
    return vec3(dot(inst.modelRow0, p4), dot(inst.modelRow1, p4), dot(inst.modelRow2, p4));
}

vec3 RT_TransformDir(RTInstanceDesc inst, vec3 d) {
    return vec3(dot(inst.modelRow0.xyz, d), dot(inst.modelRow1.xyz, d), dot(inst.modelRow2.xyz, d));
}

// Sign-preserving cofactor normal transform (exact M^-T for uniform, non-uniform, and mirrored scales)
vec3 RT_TransformNormal(RTInstanceDesc inst, vec3 n, out float outDet) {
    vec3 r0 = inst.modelRow0.xyz;
    vec3 r1 = inst.modelRow1.xyz;
    vec3 r2 = inst.modelRow2.xyz;
    vec3 c0 = cross(r1, r2);
    vec3 c1 = cross(r2, r0);
    vec3 c2 = cross(r0, r1);
    outDet = dot(r0, c0);
    vec3 wn = vec3(dot(c0, n), dot(c1, n), dot(c2, n));
    return (outDet < 0.0) ? -wn : wn;
}

struct RTHitInfo {
    vec3  worldPos;
    vec3  geoNormal;
    vec3  shadingNormal;
    vec3  albedo;
    vec3  emissive;
    float roughness;
    float metallic;
    float ior;
    float opacity;
    uint  matFlags;
    uint  entityId;
    uint  instFlags;
    bool  frontFace;
};

#ifndef RT_NO_BINDLESS
bool RT_AlphaTestPasses(uint instIdx, uint primId, vec2 bary) {
    if (instIdx >= RT_NumInstances()) {
        return true;
    }
    uvec4 geo = rtInstances.instances[instIdx].geo;
    uint matIdx = geo.z;
    float threshold = rtMaterials.materials[matIdx].diffuseColor.a;
    uint diffTex = rtMaterials.materials[matIdx].texIndices.x;
    if (threshold < 0.0 || diffTex == RT_TEX_INVALID) {
        return true;
    }
    bool isDyn = (((geo.w >> 16u) & 0xFFu) & RT_INST_DYNAMIC) != 0u;
    uint baseI = geo.y + primId * 3u;
    uint i0 = isDyn ? rtDynamicIndices.indices[baseI + 0u] : rtStaticIndices.indices[baseI + 0u];
    uint i1 = isDyn ? rtDynamicIndices.indices[baseI + 1u] : rtStaticIndices.indices[baseI + 1u];
    uint i2 = isDyn ? rtDynamicIndices.indices[baseI + 2u] : rtStaticIndices.indices[baseI + 2u];
    uint baseV = geo.x;
    float u0 = isDyn ? rtDynamicVerts.verts[baseV + i0].posU.w : rtStaticVerts.verts[baseV + i0].posU.w;
    float u1 = isDyn ? rtDynamicVerts.verts[baseV + i1].posU.w : rtStaticVerts.verts[baseV + i1].posU.w;
    float u2 = isDyn ? rtDynamicVerts.verts[baseV + i2].posU.w : rtStaticVerts.verts[baseV + i2].posU.w;
    float v0 = isDyn ? rtDynamicVerts.verts[baseV + i0].normV.w : rtStaticVerts.verts[baseV + i0].normV.w;
    float v1 = isDyn ? rtDynamicVerts.verts[baseV + i1].normV.w : rtStaticVerts.verts[baseV + i1].normV.w;
    float v2 = isDyn ? rtDynamicVerts.verts[baseV + i2].normV.w : rtStaticVerts.verts[baseV + i2].normV.w;
    float b0 = 1.0 - bary.x - bary.y;
    vec2 st = vec2(u0 * b0 + u1 * bary.x + u2 * bary.y,
                   v0 * b0 + v1 * bary.x + v2 * bary.y);
    vec2 uv = RT_ApplyUvMatrix(st, rtMaterials.materials[matIdx].uvMatrixS, rtMaterials.materials[matIdx].uvMatrixT);
    float alpha = RT_SampleBindless(diffTex, uv, 0.0).a;
    return alpha >= threshold;
}

// Distance-adaptive mip-filtered alpha coverage for smooth perforated grates & fences (RT-11)
float RT_AlphaTestCoverage(uint instIdx, uint primId, vec2 bary, float hitT) {
    if (instIdx >= RT_NumInstances()) {
        return 1.0;
    }
    uvec4 geo = rtInstances.instances[instIdx].geo;
    uint matIdx = geo.z;
    vec4 uvS = rtMaterials.materials[matIdx].uvMatrixS;
    uint flags = floatBitsToUint(uvS.w);
    uint diffTex = rtMaterials.materials[matIdx].texIndices.x;
    if ((flags & RT_MAT_ALPHA_TEST) == 0u || diffTex == RT_TEX_INVALID) {
        return 1.0;
    }
    float threshold = rtMaterials.materials[matIdx].diffuseColor.a;
    if (threshold <= 0.0) {
        return 1.0;
    }
    // Above 1.0 no texel passes (full burn-away dissolve), as in RT_AlphaTestPasses.
    if (threshold > 1.0) {
        return 0.0;
    }
    bool isDyn = (((geo.w >> 16u) & 0xFFu) & RT_INST_DYNAMIC) != 0u;
    uint baseI = geo.y + primId * 3u;
    uint i0 = isDyn ? rtDynamicIndices.indices[baseI + 0u] : rtStaticIndices.indices[baseI + 0u];
    uint i1 = isDyn ? rtDynamicIndices.indices[baseI + 1u] : rtStaticIndices.indices[baseI + 1u];
    uint i2 = isDyn ? rtDynamicIndices.indices[baseI + 2u] : rtStaticIndices.indices[baseI + 2u];
    uint baseV = geo.x;
    float u0 = isDyn ? rtDynamicVerts.verts[baseV + i0].posU.w : rtStaticVerts.verts[baseV + i0].posU.w;
    float u1 = isDyn ? rtDynamicVerts.verts[baseV + i1].posU.w : rtStaticVerts.verts[baseV + i1].posU.w;
    float u2 = isDyn ? rtDynamicVerts.verts[baseV + i2].posU.w : rtStaticVerts.verts[baseV + i2].posU.w;
    float v0 = isDyn ? rtDynamicVerts.verts[baseV + i0].normV.w : rtStaticVerts.verts[baseV + i0].normV.w;
    float v1 = isDyn ? rtDynamicVerts.verts[baseV + i1].normV.w : rtStaticVerts.verts[baseV + i1].normV.w;
    float v2 = isDyn ? rtDynamicVerts.verts[baseV + i2].normV.w : rtStaticVerts.verts[baseV + i2].normV.w;
    float b0 = 1.0 - bary.x - bary.y;
    vec2 st = vec2(u0 * b0 + u1 * bary.x + u2 * bary.y,
                   v0 * b0 + v1 * bary.x + v2 * bary.y);
    vec2 uv = RT_ApplyUvMatrix(st, uvS, rtMaterials.materials[matIdx].uvMatrixT);
    float lod = clamp(log2(max(hitT * 0.012, 1.0)), 0.0, 3.5);
    float alpha = RT_SampleBindless(diffTex, uv, lod).a;
    float band = clamp(0.06 + lod * 0.06, 0.06, 0.24);
    // Keep the band inside [0, 1] so alpha 1 stays solid and alpha 0 stays clear near either end.
    return smoothstep(max(threshold - band, 0.0), min(threshold + band, 1.0), alpha);
}

// Ultra-lean geometry-only hit evaluator for pre-shading irradiance-cache lookup:
// loads only 3 indices + 3 vertex positions + matFlags (zero UVs, normals, tangents, or textures!).
void RT_EvaluateHitGeoOnly(uint instIdx, uint primId, vec2 bary, vec3 rayDir,
                           out vec3 outWorldPos, out vec3 outGeoN, out uint outMatFlags) {
    RTInstanceDesc inst = rtInstances.instances[instIdx];
    outMatFlags = floatBitsToUint(rtMaterials.materials[inst.geo.z].uvMatrixS.w);
    uint instFlags = (inst.geo.w >> 16u) & 0xFFu;
    bool isDyn = (instFlags & RT_INST_DYNAMIC) != 0u;
    uint baseI = inst.geo.y + primId * 3u;
    uint i0 = isDyn ? rtDynamicIndices.indices[baseI + 0u] : rtStaticIndices.indices[baseI + 0u];
    uint i1 = isDyn ? rtDynamicIndices.indices[baseI + 1u] : rtStaticIndices.indices[baseI + 1u];
    uint i2 = isDyn ? rtDynamicIndices.indices[baseI + 2u] : rtStaticIndices.indices[baseI + 2u];
    uint baseV = inst.geo.x;
    vec3 p0 = isDyn ? rtDynamicVerts.verts[baseV + i0].posU.xyz : rtStaticVerts.verts[baseV + i0].posU.xyz;
    vec3 p1 = isDyn ? rtDynamicVerts.verts[baseV + i1].posU.xyz : rtStaticVerts.verts[baseV + i1].posU.xyz;
    vec3 p2 = isDyn ? rtDynamicVerts.verts[baseV + i2].posU.xyz : rtStaticVerts.verts[baseV + i2].posU.xyz;
    vec3 wP0 = RT_TransformPoint(inst, p0);
    vec3 e1 = RT_TransformPoint(inst, p1) - wP0;
    vec3 e2 = RT_TransformPoint(inst, p2) - wP0;
    outWorldPos = wP0 + e1 * bary.x + e2 * bary.y;
    float instDet = dot(inst.modelRow0.xyz, cross(inst.modelRow1.xyz, inst.modelRow2.xyz));
    vec3 geoN = RT_SafeNormalize(cross(e2, e1));
    if (instDet < 0.0) {
        geoN = -geoN;
    }
    if (dot(geoN, rayDir) > 0.0) {
        geoN = -geoN;
    }
    outGeoN = geoN;
}

RTHitInfo RT_EvaluateHit(uint instIdx, uint primId, vec2 bary, vec3 rayDir, float hitT, float mipLod) {
    RTHitInfo hit;
    RTInstanceDesc inst = rtInstances.instances[instIdx];
    RTMaterial mat = rtMaterials.materials[inst.geo.z];
    uint instFlags = (inst.geo.w >> 16u) & 0xFFu;
    bool isDyn = (instFlags & RT_INST_DYNAMIC) != 0u;

    uint baseI = inst.geo.y + primId * 3u;
    uint i0 = isDyn ? rtDynamicIndices.indices[baseI + 0u] : rtStaticIndices.indices[baseI + 0u];
    uint i1 = isDyn ? rtDynamicIndices.indices[baseI + 1u] : rtStaticIndices.indices[baseI + 1u];
    uint i2 = isDyn ? rtDynamicIndices.indices[baseI + 2u] : rtStaticIndices.indices[baseI + 2u];
    uint baseV = inst.geo.x;
    float b0 = 1.0 - bary.x - bary.y;

    // P3: Reuse transformed edges e1/e2 for worldPos (saves 1 transform) and cofactor matrix for instDet + worldN
    vec3 worldPos;
    vec3 geoN;
    bool frontFace;
    float instDet = dot(inst.modelRow0.xyz, cross(inst.modelRow1.xyz, inst.modelRow2.xyz));
    vec2 st;
    {
        vec4 v0PosU = isDyn ? rtDynamicVerts.verts[baseV + i0].posU : rtStaticVerts.verts[baseV + i0].posU;
        vec4 v1PosU = isDyn ? rtDynamicVerts.verts[baseV + i1].posU : rtStaticVerts.verts[baseV + i1].posU;
        vec4 v2PosU = isDyn ? rtDynamicVerts.verts[baseV + i2].posU : rtStaticVerts.verts[baseV + i2].posU;
        st.x = v0PosU.w * b0 + v1PosU.w * bary.x + v2PosU.w * bary.y;

        vec3 wP0 = RT_TransformPoint(inst, v0PosU.xyz);
        vec3 e1 = RT_TransformPoint(inst, v1PosU.xyz) - wP0;
        vec3 e2 = RT_TransformPoint(inst, v2PosU.xyz) - wP0;
        worldPos = wP0 + e1 * bary.x + e2 * bary.y;
        // Quake 4 triangles are CW (R_DeriveFacePlanes); outward normal is (p2 - p0) x (p1 - p0),
        // flipped when instDet < 0 (negatively scaled / mirrored entities).
        geoN = RT_SafeNormalize(cross(e2, e1));
        if (instDet < 0.0) {
            geoN = -geoN;
        }
        frontFace = (dot(geoN, rayDir) <= 0.0);
        if (!frontFace) {
            geoN = -geoN;
        }
    }

    vec3 worldN;
    bool flippedN = false;
    {
        vec4 v0NormV = isDyn ? rtDynamicVerts.verts[baseV + i0].normV : rtStaticVerts.verts[baseV + i0].normV;
        vec4 v1NormV = isDyn ? rtDynamicVerts.verts[baseV + i1].normV : rtStaticVerts.verts[baseV + i1].normV;
        vec4 v2NormV = isDyn ? rtDynamicVerts.verts[baseV + i2].normV : rtStaticVerts.verts[baseV + i2].normV;
        vec3 localNorm = RT_SafeNormalize(v0NormV.xyz * b0 + v1NormV.xyz * bary.x + v2NormV.xyz * bary.y);
        st.y = v0NormV.w * b0 + v1NormV.w * bary.x + v2NormV.w * bary.y;
        worldN = RT_SafeNormalize(RT_TransformNormal(inst, localNorm, instDet));
        if (dot(worldN, geoN) < 0.0) {
            worldN = -worldN;
            flippedN = true;
        }
    }

    vec2 diffUV = RT_ApplyUvMatrix(st, mat.uvMatrixS, mat.uvMatrixT);
    uint matFlags = floatBitsToUint(mat.uvMatrixS.w);
    vec3 shadingN = worldN;
    if (mat.texIndices.y != RT_TEX_INVALID && mipLod < 2.5) {
        vec4 v0TanS = isDyn ? rtDynamicVerts.verts[baseV + i0].tangentS : rtStaticVerts.verts[baseV + i0].tangentS;
        vec4 v1TanS = isDyn ? rtDynamicVerts.verts[baseV + i1].tangentS : rtStaticVerts.verts[baseV + i1].tangentS;
        vec4 v2TanS = isDyn ? rtDynamicVerts.verts[baseV + i2].tangentS : rtStaticVerts.verts[baseV + i2].tangentS;
        vec3 localTan = RT_SafeNormalize(v0TanS.xyz * b0 + v1TanS.xyz * bary.x + v2TanS.xyz * bary.y);
        float tanSign = (v0TanS.w >= 0.0) ? 1.0 : -1.0;
        if (instDet < 0.0) tanSign = -tanSign;
        if (flippedN) tanSign = -tanSign;
        vec3 rawTan = RT_TransformDir(inst, localTan);
        if (dot(rawTan, rawTan) > 1e-8) {
            vec3 orthT = rawTan - worldN * dot(rawTan, worldN);
            float orthLen2 = dot(orthT, orthT);
            if (orthLen2 > 1e-8) {
                vec3 worldT = orthT * inversesqrt(orthLen2);
                vec3 worldB = cross(worldN, worldT) * tanSign;
                vec2 bumpUV = RT_ApplyUvMatrix(st, mat.bumpUvS, mat.bumpUvT);
                vec4 bs = RT_SampleBindless(mat.texIndices.y, bumpUV, mipLod);
                vec3 tn = RT_DecodeNormalSample(bs, matFlags);
                shadingN = RT_SafeNormalize(worldT * tn.x + worldB * tn.y + worldN * tn.z);
                float ndg = dot(shadingN, geoN);
                if (ndg < 0.05) {
                    shadingN = RT_SafeNormalize(shadingN - geoN * (ndg - 0.05));
                }
            }
        }
    }

    vec3 diffRgb = (mat.texIndices.x != RT_TEX_INVALID)
        ? RT_SampleBindless(mat.texIndices.x, diffUV, mipLod).rgb
        : vec3(1.0);
    // P1-7: Honor vertexColor / inverseVertexColor modulation in TLAS bounces & primary rays
    vec3 vtxTint = vec3(1.0);
    if ((matFlags & (RT_MAT_SVC_MODULATE | RT_MAT_SVC_INVERSE)) != 0u) {
        float c0w = isDyn ? rtDynamicVerts.verts[baseV + i0].prevPosCol.w : rtStaticVerts.verts[baseV + i0].prevPosCol.w;
        float c1w = isDyn ? rtDynamicVerts.verts[baseV + i1].prevPosCol.w : rtStaticVerts.verts[baseV + i1].prevPosCol.w;
        float c2w = isDyn ? rtDynamicVerts.verts[baseV + i2].prevPosCol.w : rtStaticVerts.verts[baseV + i2].prevPosCol.w;
        vec3 vc0 = unpackUnorm4x8(floatBitsToUint(c0w)).rgb;
        vec3 vc1 = unpackUnorm4x8(floatBitsToUint(c1w)).rgb;
        vec3 vc2 = unpackUnorm4x8(floatBitsToUint(c2w)).rgb;
        vec3 vc = clamp(vc0 * b0 + vc1 * bary.x + vc2 * bary.y, vec3(0.0), vec3(1.0));
        vtxTint = ((matFlags & RT_MAT_SVC_INVERSE) != 0u) ? (vec3(1.0) - vc) : vc;
    }
    vec3 tintLin = RT_SRGBToLinear(mat.diffuseColor.rgb * vtxTint);
    vec3 diffLin = ((matFlags & RT_MAT_ALBEDO_LINEAR_TEX) != 0u) ? max(diffRgb, vec3(0.0)) : RT_SRGBToLinear(diffRgb);
    vec3 albedo = diffLin * tintLin;

    float roughness = clamp(mat.specularColor.a, 0.045, 1.0);
    float metallic = clamp(mat.emissiveColor.a, 0.0, 1.0);
    if (mat.texIndices.z != RT_TEX_INVALID) {
        vec4 specSample = RT_SampleBindless(mat.texIndices.z, diffUV, mipLod);
        if ((matFlags & RT_MAT_ORM_PACKED) != 0u) {
            roughness = clamp(specSample.g * roughness, 0.045, 1.0);
            metallic = clamp(specSample.b * metallic, 0.0, 1.0);
        } else if ((matFlags & (RT_MAT_PBR | RT_MAT_GLASS | RT_MAT_WATER | RT_MAT_MIRROR)) == 0u) {
            float specLum = RT_Luma(specSample.rgb * mat.specularColor.rgb);
            roughness = clamp(roughness - specLum * 0.25, 0.12, 0.95);
        }
    }

    vec3 emissive = vec3(0.0);
    if ((matFlags & RT_MAT_EMISSIVE) != 0u) {
        vec3 rawE = (mat.texIndices.w != RT_TEX_INVALID)
            ? RT_SampleBindless(mat.texIndices.w, diffUV, mipLod).rgb
            : vec3(1.0);
        vec3 eTex = ((matFlags & RT_MAT_EMIS_LINEAR_TEX) != 0u) ? max(rawE, vec3(0.0)) : RT_SRGBToLinear(rawE);
        emissive = eTex * mat.emissiveColor.rgb;
    }

    hit.worldPos = worldPos;
    hit.geoNormal = geoN;
    hit.shadingNormal = shadingN;
    hit.albedo = albedo;
    hit.emissive = emissive;
    hit.roughness = roughness;
    hit.metallic = metallic;
    hit.ior = mat.uvMatrixT.w > 0.5 ? mat.uvMatrixT.w : 1.0;
    hit.opacity = mat.bumpUvS.w;
    hit.matFlags = matFlags;
    hit.entityId = inst.geo.w & 0xFFFFu;
    hit.instFlags = instFlags;
    hit.frontFace = frontFace;
    return hit;
}
#endif // !RT_NO_BINDLESS

// ---------------------------------------------------------------------------
// Textured Emissive Triangle Radiance Sampling
// ---------------------------------------------------------------------------

vec3 RT_BarycentricsFromPoint(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 v0 = b - a;
    vec3 v1 = c - a;
    vec3 v2 = p - a;
    float d00 = dot(v0, v0);
    float d01 = dot(v0, v1);
    float d11 = dot(v1, v1);
    float d20 = dot(v2, v0);
    float d21 = dot(v2, v1);
    float denom = d00 * d11 - d01 * d01;
    if (abs(denom) < 1e-8) {
        return vec3(1.0 / 3.0);
    }
    float invDen = 1.0 / denom;
    float v = clamp((d11 * d20 - d01 * d21) * invDen, 0.0, 1.0);
    float w = clamp((d00 * d21 - d01 * d20) * invDen, 0.0, 1.0);
    float u = max(0.0, 1.0 - v - w);
    float sum = u + v + w;
    return sum > 1e-5 ? vec3(u, v, w) / sum : vec3(1.0 / 3.0);
}

#ifndef RT_NO_BINDLESS
vec3 RT_SampleEmissiveTriRadianceBary(RTEmissiveTri tri, vec3 bary) {
    vec3 rad = tri.radiance.rgb;
    uint instIdx = floatBitsToUint(tri.radiance.w);
    if (instIdx >= RT_NumInstances()) {
        return rad;
    }
    uvec4 geo = rtInstances.instances[instIdx].geo;
    uint matIdx = geo.z;
    uint emisTex = rtMaterials.materials[matIdx].texIndices.w;
    if (emisTex == RT_TEX_INVALID) {
        return rad;
    }
    uint primId = floatBitsToUint(tri.v1Weight.w);
    bool isDyn = (((geo.w >> 16u) & 0xFFu) & RT_INST_DYNAMIC) != 0u;
    uint baseI = geo.y + primId * 3u;
    uint i0 = isDyn ? rtDynamicIndices.indices[baseI + 0u] : rtStaticIndices.indices[baseI + 0u];
    uint i1 = isDyn ? rtDynamicIndices.indices[baseI + 1u] : rtStaticIndices.indices[baseI + 1u];
    uint i2 = isDyn ? rtDynamicIndices.indices[baseI + 2u] : rtStaticIndices.indices[baseI + 2u];
    uint baseV = geo.x;
    float u0 = isDyn ? rtDynamicVerts.verts[baseV + i0].posU.w : rtStaticVerts.verts[baseV + i0].posU.w;
    float u1 = isDyn ? rtDynamicVerts.verts[baseV + i1].posU.w : rtStaticVerts.verts[baseV + i1].posU.w;
    float u2 = isDyn ? rtDynamicVerts.verts[baseV + i2].posU.w : rtStaticVerts.verts[baseV + i2].posU.w;
    float v0 = isDyn ? rtDynamicVerts.verts[baseV + i0].normV.w : rtStaticVerts.verts[baseV + i0].normV.w;
    float v1 = isDyn ? rtDynamicVerts.verts[baseV + i1].normV.w : rtStaticVerts.verts[baseV + i1].normV.w;
    float v2 = isDyn ? rtDynamicVerts.verts[baseV + i2].normV.w : rtStaticVerts.verts[baseV + i2].normV.w;
    vec2 st = vec2(u0 * bary.x + u1 * bary.y + u2 * bary.z,
                   v0 * bary.x + v1 * bary.y + v2 * bary.z);
    vec4 uvS = rtMaterials.materials[matIdx].uvMatrixS;
    vec2 uv = RT_ApplyUvMatrix(st, uvS, rtMaterials.materials[matIdx].uvMatrixT);
    // Sample filtered mip LOD 3.0 to capture true emissive fixture color smoothly
    // (orange sconces, cyan consoles, red grids) without texel-level point-sample fireflies.
    uint eMatFlags = floatBitsToUint(uvS.w);
    vec3 rawTexCol = RT_SampleBindless(emisTex, uv, 3.0).rgb;
    vec3 texCol = ((eMatFlags & RT_MAT_EMIS_LINEAR_TEX) != 0u) ? max(rawTexCol, vec3(0.0)) : RT_SRGBToLinear(rawTexCol);
    return rad * texCol;
}

vec3 RT_SampleEmissiveTriRadianceAtPoint(RTEmissiveTri tri, vec3 sampleWorldPos) {
    vec3 bary = RT_BarycentricsFromPoint(sampleWorldPos, tri.v0Area.xyz, tri.v1Weight.xyz, tri.v2Cdf.xyz);
    return RT_SampleEmissiveTriRadianceBary(tri, bary);
}
#endif // !RT_NO_BINDLESS

// Camera-centered cascaded spatial light grid lookup (RT-09).
// Returns cell index in [0..6143] for the finest cascade containing worldPos,
// or 0xFFFFFFFFu if worldPos lies outside cascade 2.
uint RT_LightGridCellIndex(vec3 worldPos) {
    float baseCell = rtParams.gridCenter.w;
    if (baseCell <= 0.0) {
        return 0xFFFFFFFFu;
    }
    vec3 rel = worldPos - rtParams.gridCenter.xyz;
    const vec3 halfDims = vec3(
        float(RT_LIGHT_GRID_DIM_X) * 0.5,
        float(RT_LIGHT_GRID_DIM_Y) * 0.5,
        float(RT_LIGHT_GRID_DIM_Z) * 0.5);
    for (uint c = 0u; c < RT_LIGHT_GRID_CASCADES; ++c) {
        float cellSize = baseCell * RT_LIGHT_GRID_SCALES[c];
        vec3 coord = rel / cellSize + halfDims;
        if (all(greaterThanEqual(coord, vec3(0.0)))
                && coord.x < float(RT_LIGHT_GRID_DIM_X)
                && coord.y < float(RT_LIGHT_GRID_DIM_Y)
                && coord.z < float(RT_LIGHT_GRID_DIM_Z)) {
            uvec3 ic = uvec3(coord);
            return c * (RT_LIGHT_GRID_DIM_X * RT_LIGHT_GRID_DIM_Y * RT_LIGHT_GRID_DIM_Z)
                 + ic.z * (RT_LIGHT_GRID_DIM_X * RT_LIGHT_GRID_DIM_Y)
                 + ic.y * RT_LIGHT_GRID_DIM_X
                 + ic.x;
        }
    }
    return 0xFFFFFFFFu;
}

#if !defined(RT_FRAGMENT_STAGE) || defined(RT_FRAG_GRID_CACHE)
// ---------------------------------------------------------------------------
// Clean-room Camera-Adaptive Hashed World-Space Irradiance Cache (RT-10)
// ---------------------------------------------------------------------------
// P0-7: Fixed-point scale 256.0 with 256 per-frame deposit cap prevents uint32 wraparound
// and eliminates L2 atomic contention on heavily observed world voxels.
const float RT_IRRAD_FIX_SCALE = 256.0;
const uint  RT_IRRAD_KEY_LOCKED = 0x80000000u;
const uint  RT_IRRAD_MAX_DEPOSITS_PER_FRAME = 256u;

uint RT_QuantizeMajorNormal(vec3 n) {
    vec3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z) {
        return (n.x >= 0.0) ? 0u : 1u;
    } else if (a.y >= a.z) {
        return (n.y >= 0.0) ? 2u : 3u;
    }
    return (n.z >= 0.0) ? 4u : 5u;
}

void RT_IrradCacheKey(vec3 worldPos, vec3 normal, out uint outKeyLo, out uint outKeyHi, out uint outHash) {
    float baseSize = max(rtParams.cacheInfo.x, 8.0);
    float camDist = length(worldPos - rtParams.cameraOrigin.xyz);
    uint lod = clamp(uint(floor(log2(max(camDist / 160.0, 1.0)))), 0u, 5u);
    float voxelSize = baseSize * exp2(float(lod));
    ivec3 cell = ivec3(floor(worldPos / voxelSize));
    uint normFace = RT_QuantizeMajorNormal(normal);

    uint cx = uint(cell.x + 131072) & 0x3FFFFu; // 18 bits
    uint cy = uint(cell.y + 131072) & 0x3FFFFu; // 18 bits
    uint cz = uint(cell.z + 65536)  & 0x1FFFFu; // 17 bits
    outKeyLo = cx | ((cy & 0x3FFFu) << 18u);
    // Bit 0 is always 1 so keyHi==0 unambiguously denotes an empty slot; bit 31 reserved for lock sentinel.
    outKeyHi = 1u | ((cy >> 14u) << 1u) | (cz << 5u) | (lod << 22u) | (normFace << 25u);
    uint h1 = outKeyHi ^ 0x9E3779B9u;
    uint h0 = outKeyLo ^ RT_PCGHash(h1);
    outHash = RT_PCGHash(h0) & RT_IRRAD_CACHE_MASK;
}

bool RT_IrradCacheQuery(vec3 worldPos, vec3 normal, out vec3 outIrrad) {
    outIrrad = vec3(0.0);
    if ((rtParams.counts.w & RT_FLAG_IRRAD_CACHE) == 0u) {
        return false;
    }
    uint kLo, kHi, h;
    RT_IrradCacheKey(worldPos, normal, kLo, kHi, h);
    // Zero-atomic, zero-barrier query: entries with meta.w >= 8u are immutable during the
    // trace pass (only written by rt_irradiance_cache.comp between frames). Newly claimed
    // slots carry meta.y == RT_IRRAD_KEY_LOCKED (bit 31 set, never equals kHi) or meta.w == 0u < 8u.
    for (uint probe = 0u; probe < 4u; ++probe) {
        uint slot = (h + probe) & RT_IRRAD_CACHE_MASK;
        uvec4 meta = rtIrradResolved.entries[slot].meta;
        if (meta.y == kHi && meta.x == kLo) {
            if (meta.w >= 8u) {
                vec4 rad = rtIrradResolved.entries[slot].radiance;
                if (rad.a < 1.25) {
                    outIrrad = RT_SanitizeColor(rad.rgb);
                    return true;
                }
            }
            return false;
        }
    }
    return false;
}

#ifdef RT_IRRAD_CACHE_RW
void RT_IrradCacheDeposit(vec3 worldPos, vec3 normal, vec3 irrad, uvec2 pix, uint frameSalt) {
    if ((rtParams.counts.w & RT_FLAG_IRRAD_CACHE) == 0u) {
        return;
    }
    vec3 clamped = clamp(irrad, vec3(0.0), vec3(16.0));
    if (any(isnan(clamped)) || any(isinf(clamped))) {
        return;
    }
    uint kLo, kHi, h;
    RT_IrradCacheKey(worldPos, normal, kLo, kHi, h);
    uint curFrame = uint(rtParams.cacheInfo.y) & 0xFFFFu;

    // Two-pass 4-slot probe with plain loads first (zero read-modify-write atomics on warm voxels!).
    // Warm voxels (meta.w >= 16u) thin deposits to 1/8 pixels per frame while cold voxels (< 16u)
    // deposit at 100% rate for instant first-frame cache convergence.
    uint firstEmptySlot = 0xFFFFFFFFu;
    for (uint probe = 0u; probe < 4u; ++probe) {
        uint slot = (h + probe) & RT_IRRAD_CACHE_MASK;
        uvec4 meta = rtIrradResolved.entries[slot].meta;
        if (meta.y == RT_IRRAD_KEY_LOCKED) {
            return;
        }
        if (meta.y == kHi && meta.x == kLo) {
            if (meta.w >= 16u && (((pix.x ^ pix.y ^ frameSalt) & 7u) != 0u)) {
                return;
            }
            if (rtIrradAccum.entries[slot].w < RT_IRRAD_MAX_DEPOSITS_PER_FRAME) {
                uvec3 q = uvec3(clamped * RT_IRRAD_FIX_SCALE + 0.5);
                atomicAdd(rtIrradAccum.entries[slot].x, q.x);
                atomicAdd(rtIrradAccum.entries[slot].y, q.y);
                atomicAdd(rtIrradAccum.entries[slot].z, q.z);
                atomicAdd(rtIrradAccum.entries[slot].w, 1u);
            }
            return;
        } else if (meta.y == 0u && firstEmptySlot == 0xFFFFFFFFu) {
            firstEmptySlot = slot;
        }
    }
    if (firstEmptySlot != 0xFFFFFFFFu) {
        uint prev = atomicCompSwap(rtIrradResolved.entries[firstEmptySlot].meta.y, 0u, RT_IRRAD_KEY_LOCKED);
        if (prev == 0u) {
            rtIrradResolved.entries[firstEmptySlot].meta.x = kLo;
            rtIrradResolved.entries[firstEmptySlot].meta.z = curFrame;
            rtIrradResolved.entries[firstEmptySlot].meta.w = 0u;
            rtIrradResolved.entries[firstEmptySlot].radiance = vec4(0.0, 0.0, 0.0, 1.0);
            memoryBarrierBuffer();
            atomicExchange(rtIrradResolved.entries[firstEmptySlot].meta.y, kHi);
            uvec3 q = uvec3(clamped * RT_IRRAD_FIX_SCALE + 0.5);
            atomicAdd(rtIrradAccum.entries[firstEmptySlot].x, q.x);
            atomicAdd(rtIrradAccum.entries[firstEmptySlot].y, q.y);
            atomicAdd(rtIrradAccum.entries[firstEmptySlot].z, q.z);
            atomicAdd(rtIrradAccum.entries[firstEmptySlot].w, 1u);
        } else if (prev == kHi) {
            memoryBarrierBuffer();
            if (rtIrradResolved.entries[firstEmptySlot].meta.x == kLo
                    && rtIrradAccum.entries[firstEmptySlot].w < RT_IRRAD_MAX_DEPOSITS_PER_FRAME) {
                uvec3 q = uvec3(clamped * RT_IRRAD_FIX_SCALE + 0.5);
                atomicAdd(rtIrradAccum.entries[firstEmptySlot].x, q.x);
                atomicAdd(rtIrradAccum.entries[firstEmptySlot].y, q.y);
                atomicAdd(rtIrradAccum.entries[firstEmptySlot].z, q.z);
                atomicAdd(rtIrradAccum.entries[firstEmptySlot].w, 1u);
            }
        }
    }
}
#endif
#endif

// Clean-room Arvo (1995) Spherical-Triangle Solid-Angle Sampling (RT-09).
// Draws a point on triangle (v0, v1, v2) uniformly in projected solid angle from
// shading point `origin`, returning the sampled world point, barycentrics, and exact
// solid angle `outSolidAngle` (falling back seamlessly to area-uniform sampling when
// the triangle is tiny/distant or nearly edge-on).
bool RT_SampleSphericalTriangle(vec3 origin, vec3 v0, vec3 v1, vec3 v2, float triArea, vec2 u,
                                out vec3 outPoint, out vec3 outBary, out float outSolidAngle) {
    vec3 d0 = v0 - origin;
    vec3 d1 = v1 - origin;
    vec3 d2 = v2 - origin;
    float l0_2 = dot(d0, d0);
    float l1_2 = dot(d1, d1);
    float l2_2 = dot(d2, d2);
    float minDist2 = min(l0_2, min(l1_2, l2_2));

    vec3 edge1 = v1 - v0;
    vec3 edge2 = v2 - v0;
    vec3 triCross = cross(edge1, edge2);
    float triCrossLen2 = dot(triCross, triCross);
    vec3 triN = (triCrossLen2 > 1e-12) ? (triCross * inversesqrt(triCrossLen2)) : vec3(0.0, 0.0, 1.0);

    // Distant/tiny solid-angle triangles (< 0.005 sr) skip transcendental Arvo math directly to area-uniform sampling.
    bool useFallback = (minDist2 < 1e-6 || triCrossLen2 < 1e-12 || triArea < 0.005 * minDist2);
    if (!useFallback) {
        vec3 A = d0 * inversesqrt(l0_2);
        vec3 B = d1 * inversesqrt(l1_2);
        vec3 C = d2 * inversesqrt(l2_2);

        vec3 nAB = cross(A, B);
        vec3 nBC = cross(B, C);
        vec3 nCA = cross(C, A);
        float lAB = dot(nAB, nAB);
        float lBC = dot(nBC, nBC);
        float lCA = dot(nCA, nCA);
        if (lAB < 1e-10 || lBC < 1e-10 || lCA < 1e-10) {
            useFallback = true;
        } else {
            nAB *= inversesqrt(lAB);
            nBC *= inversesqrt(lBC);
            nCA *= inversesqrt(lCA);

            float alpha = acos(clamp(-dot(nCA, nAB), -1.0, 1.0));
            float beta  = acos(clamp(-dot(nAB, nBC), -1.0, 1.0));
            float gamma = acos(clamp(-dot(nBC, nCA), -1.0, 1.0));
            float omega = alpha + beta + gamma - RT_PI;

            if (omega <= 1e-4 || omega >= 2.0 * RT_PI) {
                useFallback = true;
            } else {
                float phi = u.x * omega - alpha;
                float s = sin(phi);
                float t = cos(phi);
                float cosAlpha = cos(alpha);
                float sinAlpha = max(sin(alpha), 1e-6);
                float cosC = clamp(dot(A, B), -1.0, 1.0);

                float uTerm = t - cosAlpha;
                float vTerm = s + sinAlpha * cosC;
                float denom = (vTerm * s + uTerm * t) * sinAlpha;
                float q = (abs(denom) > 1e-7)
                    ? clamp(((vTerm * t - uTerm * s) * cosAlpha - vTerm) / denom, -1.0, 1.0)
                    : 1.0;

                vec3 cOrtho = C - dot(C, A) * A;
                float cOrthoLen2 = dot(cOrtho, cOrtho);
                vec3 cHat = (cOrthoLen2 > 1e-10)
                    ? (q * A + sqrt(max(1.0 - q * q, 0.0)) * cOrtho * inversesqrt(cOrthoLen2))
                    : A;

                float z = 1.0 - u.y * (1.0 - clamp(dot(cHat, B), -1.0, 1.0));
                vec3 chOrtho = cHat - dot(cHat, B) * B;
                float chOrthoLen2 = dot(chOrtho, chOrtho);
                vec3 rayDir = (chOrthoLen2 > 1e-10)
                    ? (z * B + sqrt(max(1.0 - z * z, 0.0)) * chOrtho * inversesqrt(chOrthoLen2))
                    : B;
                rayDir = RT_SafeNormalize(rayDir);

                float planeDenom = dot(rayDir, triN);
                float hitT = (abs(planeDenom) > 1e-6) ? (dot(v0 - origin, triN) / planeDenom) : -1.0;
                if (hitT > 1e-3 && hitT < 1e6) {
                    vec3 pt = origin + rayDir * hitT;
                    vec3 bary = RT_BarycentricsFromPoint(pt, v0, v1, v2);
                    outBary = bary;
                    outPoint = v0 * bary.x + v1 * bary.y + v2 * bary.z;
                    outSolidAngle = omega;
                    return true;
                }
                useFallback = true;
            }
        }
    }

    // Area-uniform fallback for distant, tiny, or nearly grazing triangles
    float su = sqrt(clamp(u.x, 0.0, 1.0));
    outBary = vec3(1.0 - su, su * (1.0 - u.y), su * u.y);
    outPoint = v0 * outBary.x + v1 * outBary.y + v2 * outBary.z;
    vec3 toP = outPoint - origin;
    float dist2 = max(dot(toP, toP), 16.0);
    vec3 Ldir = toP * inversesqrt(dist2);
    float cosE = abs(dot(triN, -Ldir));
    outSolidAngle = clamp((triArea * cosE) / dist2, 0.0, 2.0 * RT_PI);
    return false;
}

// ---------------------------------------------------------------------------
// Hardware ray queries (VK_KHR_ray_query) with alpha-test & self-shadow rules
// ---------------------------------------------------------------------------

#if !defined(RT_NO_RAY_QUERY) && !defined(RT_NO_BINDLESS)
// Single-rayQueryEXT fast path for callers with excludeEntityId == 0xFFFFu (bounces, reflections, AO, volumetrics)
float RT_TraceShadowVisibilityFast(vec3 origin, vec3 dir, float tMin, float tMax, uint rayMask) {
    if (tMax <= tMin) {
        return 1.0;
    }
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, rtTLAS,
        gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
        rayMask, origin, tMin, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (RT_AlphaTestPasses(instIdx, primId, bary)) {
                rayQueryConfirmIntersectionEXT(rq);
                return 0.0;
            }
        }
    }
    return (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

float RT_TraceShadowVisibility(vec3 origin, vec3 dir, float tMin, float tMax, uint excludeEntityId, uint rayMask) {
    if (tMax <= tMin) {
        return 1.0;
    }
    rayQueryEXT rq;
    // Fast path (~98% of shadow rays): terminate on first hit using the single rq object!
    if (excludeEntityId == 0xFFFFu) {
        rayQueryInitializeEXT(rq, rtTLAS,
            gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
            rayMask, origin, tMin, dir, tMax);
        while (rayQueryProceedEXT(rq)) {
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
                uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
                vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
                if (RT_AlphaTestPasses(instIdx, primId, bary)) {
                    rayQueryConfirmIntersectionEXT(rq);
                    return 0.0;
                }
            }
        }
        return (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
    }

    vec3 curOrigin = origin;
    float curTMin = tMin;
    float curTMax = tMax;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (curTMax <= curTMin) {
            return 1.0;
        }
        rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoneEXT, rayMask, curOrigin, curTMin, dir, curTMax);
        while (rayQueryProceedEXT(rq)) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            if (instIdx < RT_NumInstances()) {
                uint hitEnt = rtInstances.instances[instIdx].geo.w & 0xFFFFu;
                if (hitEnt == excludeEntityId) {
                    continue;
                }
            }
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
                vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
                if (RT_AlphaTestPasses(instIdx, primId, bary)) {
                    rayQueryConfirmIntersectionEXT(rq);
                    rayQueryTerminateEXT(rq);
                    return 0.0;
                }
            }
        }
        if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            return 1.0;
        }
        uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        if (instIdx < RT_NumInstances()) {
            uint hitEnt = rtInstances.instances[instIdx].geo.w & 0xFFFFu;
            if (hitEnt == excludeEntityId) {
                float hitT = rayQueryGetIntersectionTEXT(rq, true);
                curOrigin = curOrigin + dir * (hitT + 0.25);
                curTMin = 0.01;
                curTMax = curTMax - hitT - 0.25;
                continue;
            }
        }
        return 0.0;
    }
    // Out of retries: trace the rest of the ray exactly in one pass. NoOpaque reports every
    // triangle as a candidate, so the receiver's own geometry is skipped instead of committed.
    if (curTMax <= curTMin) {
        return 1.0;
    }
    rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
        rayMask, curOrigin, curTMin, dir, curTMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            if (instIdx < RT_NumInstances() && (rtInstances.instances[instIdx].geo.w & 0xFFFFu) == excludeEntityId) {
                continue;
            }
            uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (RT_AlphaTestPasses(instIdx, primId, bary)) {
                rayQueryConfirmIntersectionEXT(rq);
                rayQueryTerminateEXT(rq);
                return 0.0;
            }
        }
    }
    return 1.0;
}

// Soft shadow visibility with closest-blocker distance (PCSS) and mip-filtered
// continuous transmittance across perforated alpha-tested grates/fences (RT-11).
// P3: Reuse a single rayQueryEXT object across the rare self-shadow retry path to eliminate
// dual-rayQueryEXT stack spill in Mode 1 fragment shading!
float RT_TraceShadowVisibilitySoft(vec3 origin, vec3 dir, float tMin, float tMax,
                                   uint excludeEntityId, uint rayMask, out float outBlockerT) {
    outBlockerT = tMax;
    if (tMax <= tMin) {
        return 1.0;
    }
    vec3 curOrigin = origin;
    float curTMin = tMin;
    float curTMax = tMax;
    float traveled = 0.0;
    float transmittance = 1.0;
    int maxSteps = (excludeEntityId == 0xFFFFu) ? 1 : 3;
    rayQueryEXT rq;

    for (int attempt = 0; attempt < maxSteps; ++attempt) {
        if (curTMax <= curTMin) {
            return clamp(transmittance, 0.0, 1.0);
        }
        float attemptTrans = 1.0;
        float attemptBlockerT = tMax;
        rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoneEXT, rayMask, curOrigin, curTMin, dir, curTMax);
        while (rayQueryProceedEXT(rq)) {
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
                if (excludeEntityId != 0xFFFFu && instIdx < RT_NumInstances()) {
                    uint hitEnt = rtInstances.instances[instIdx].geo.w & 0xFFFFu;
                    if (hitEnt == excludeEntityId) {
                        continue;
                    }
                }
                uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
                vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
                float candT = rayQueryGetIntersectionTEXT(rq, false);
                float totalT = traveled + candT;
                float cov = RT_AlphaTestCoverage(instIdx, primId, bary, totalT);
                if (cov > 0.01) {
                    attemptTrans *= (1.0 - cov);
                    if (cov > 0.35 && totalT < attemptBlockerT) {
                        attemptBlockerT = totalT;
                    }
                    if (transmittance * attemptTrans <= 0.02 && excludeEntityId == 0xFFFFu) {
                        outBlockerT = min(outBlockerT, attemptBlockerT);
                        rayQueryConfirmIntersectionEXT(rq);
                        rayQueryTerminateEXT(rq);
                        return 0.0;
                    }
                }
            }
        }
        if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            outBlockerT = min(outBlockerT, attemptBlockerT);
            return clamp(transmittance * attemptTrans, 0.0, 1.0);
        }
        float hitT = rayQueryGetIntersectionTEXT(rq, true);
        if (excludeEntityId != 0xFFFFu) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
            if (instIdx < RT_NumInstances()) {
                uint hitEnt = rtInstances.instances[instIdx].geo.w & 0xFFFFu;
                if (hitEnt == excludeEntityId) {
                    // Re-initialize the SAME rq object (zero second rayQueryEXT spill!) to accumulate
                    // grates strictly in front of the skipped self-hit.
                    if (attemptTrans < 0.99 && hitT > curTMin + 0.05) {
                        float preTrans = 1.0;
                        rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoneEXT, rayMask, curOrigin, curTMin, dir, hitT - 0.05);
                        while (rayQueryProceedEXT(rq)) {
                            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                                uint pInst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
                                if (pInst < RT_NumInstances() && (rtInstances.instances[pInst].geo.w & 0xFFFFu) == excludeEntityId) {
                                    continue;
                                }
                                float cT = rayQueryGetIntersectionTEXT(rq, false);
                                float cov = RT_AlphaTestCoverage(pInst,
                                    rayQueryGetIntersectionPrimitiveIndexEXT(rq, false),
                                    rayQueryGetIntersectionBarycentricsEXT(rq, false), traveled + cT);
                                if (cov > 0.01) {
                                    preTrans *= (1.0 - cov);
                                    if (cov > 0.35 && traveled + cT < outBlockerT) {
                                        outBlockerT = traveled + cT;
                                    }
                                }
                            }
                        }
                        transmittance *= preTrans;
                        if (transmittance <= 0.02) {
                            return 0.0;
                        }
                    }
                    float stepDist = hitT + 0.25;
                    curOrigin = curOrigin + dir * stepDist;
                    traveled += stepDist;
                    curTMin = 0.01;
                    curTMax = curTMax - stepDist;
                    continue;
                }
            }
        }
        outBlockerT = min(outBlockerT, min(attemptBlockerT, traveled + hitT));
        return 0.0;
    }
    // Out of retries: trace the rest of the ray exactly in one pass. NoOpaque reports every
    // triangle as a candidate, so the receiver's own geometry is skipped instead of committed;
    // fully covering candidates are confirmed so the closest blocker distance is still found.
    if (curTMax <= curTMin) {
        return clamp(transmittance, 0.0, 1.0);
    }
    rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoOpaqueEXT, rayMask, curOrigin, curTMin, dir, curTMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            if (instIdx < RT_NumInstances() && (rtInstances.instances[instIdx].geo.w & 0xFFFFu) == excludeEntityId) {
                continue;
            }
            float totalT = traveled + rayQueryGetIntersectionTEXT(rq, false);
            float cov = RT_AlphaTestCoverage(instIdx, rayQueryGetIntersectionPrimitiveIndexEXT(rq, false),
                rayQueryGetIntersectionBarycentricsEXT(rq, false), totalT);
            if (cov >= 1.0) {
                rayQueryConfirmIntersectionEXT(rq);
            } else if (cov > 0.01) {
                transmittance *= (1.0 - cov);
                if (cov > 0.35) {
                    outBlockerT = min(outBlockerT, totalT);
                }
                if (transmittance <= 0.02) {
                    rayQueryTerminateEXT(rq);
                    break;
                }
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        outBlockerT = min(outBlockerT, traveled + rayQueryGetIntersectionTEXT(rq, true));
        return 0.0;
    }
    return (transmittance <= 0.02) ? 0.0 : clamp(transmittance, 0.0, 1.0);
}

// Closest-hit blocker probe for PCSS penumbra sizing on the 98% excludeEntityId == 0xFFFFu path:
// omits TerminateOnFirstHitEXT so outBlockerT always reports the true closest occluder distance.
float RT_TraceShadowBlockerFast(vec3 origin, vec3 dir, float tMin, float tMax,
                                uint excludeEntityId, uint rayMask, out float outBlockerT) {
    outBlockerT = tMax;
    if (tMax <= tMin) {
        return 1.0;
    }
    if (excludeEntityId == 0xFFFFu) {
        float transmittance = 1.0;
        rayQueryEXT rq;
        rayQueryInitializeEXT(rq, rtTLAS,
            gl_RayFlagsSkipClosestHitShaderEXT,
            rayMask, origin, tMin, dir, tMax);
        while (rayQueryProceedEXT(rq)) {
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
                uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
                vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
                float candT = rayQueryGetIntersectionTEXT(rq, false);
                float cov = RT_AlphaTestCoverage(instIdx, primId, bary, candT);
                if (cov > 0.01) {
                    transmittance *= (1.0 - cov);
                    if (cov > 0.35 && candT < outBlockerT) {
                        outBlockerT = candT;
                    }
                    if (transmittance <= 0.02) {
                        rayQueryConfirmIntersectionEXT(rq);
                        return 0.0;
                    }
                }
            }
        }
        if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
            outBlockerT = min(outBlockerT, rayQueryGetIntersectionTEXT(rq, true));
            return 0.0;
        }
        return clamp(transmittance, 0.0, 1.0);
    }
    return RT_TraceShadowVisibilitySoft(origin, dir, tMin, tMax, excludeEntityId, rayMask, outBlockerT);
}

// P3: Hardware TerminateOnFirstHitEXT shadow query preserving mip-filtered grate transmittance.
// Used for hard shadows and PCSS penumbra taps that do not need closest blocker distance.
float RT_TraceShadowTransmittanceFast(vec3 origin, vec3 dir, float tMin, float tMax,
                                      uint excludeEntityId, uint rayMask) {
    if (tMax <= tMin) {
        return 1.0;
    }
    if (excludeEntityId == 0xFFFFu) {
        float transmittance = 1.0;
        rayQueryEXT rq;
        rayQueryInitializeEXT(rq, rtTLAS,
            gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT,
            rayMask, origin, tMin, dir, tMax);
        while (rayQueryProceedEXT(rq)) {
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
                uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
                vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
                float candT = rayQueryGetIntersectionTEXT(rq, false);
                float cov = RT_AlphaTestCoverage(instIdx, primId, bary, candT);
                if (cov > 0.01) {
                    transmittance *= (1.0 - cov);
                    if (transmittance <= 0.02) {
                        rayQueryConfirmIntersectionEXT(rq);
                        return 0.0;
                    }
                }
            }
        }
        if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
            return 0.0;
        }
        return clamp(transmittance, 0.0, 1.0);
    }
    float unusedBlocker;
    return RT_TraceShadowVisibilitySoft(origin, dir, tMin, tMax, excludeEntityId, rayMask, unusedBlocker);
}

bool RT_TraceClosestHit(vec3 origin, vec3 dir, float tMin, float tMax, uint rayMask,
                        out uint outInstIdx, out uint outPrimId, out vec2 outBary, out float outT) {
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, rtTLAS, gl_RayFlagsNoneEXT, rayMask, origin, tMin, dir, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint instIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint primId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (RT_AlphaTestPasses(instIdx, primId, bary)) {
                rayQueryConfirmIntersectionEXT(rq);
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
        outInstIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        outPrimId = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
        outBary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
        outT = rayQueryGetIntersectionTEXT(rq, true);
        return outInstIdx < RT_NumInstances();
    }
    outInstIdx = 0u;
    outPrimId = 0u;
    outBary = vec2(0.0);
    outT = tMax;
    return false;
}
#endif // !RT_NO_RAY_QUERY && !RT_NO_BINDLESS

// ---------------------------------------------------------------------------
// Exact id Tech 4 light evaluation & sky sampling
// ---------------------------------------------------------------------------

#ifndef RT_NO_BINDLESS
vec3 RT_EvalIdTech4Light(RTLight L, vec3 worldPos, out vec3 lightDir, out float lightDist) {
    uint flags = floatBitsToUint(L.colorFlags.w);
    if ((flags & RT_LIGHT_AMBIENT) != 0u) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 1.0;
        // Ambient light still obeys its authored bounding volume!
        // id Tech 4 lightProject[4]: [0]=S, [1]=T, [2]=Q, [3]=falloff S
        vec4 p4 = vec4(worldPos, 1.0);
        float q = dot(p4, L.lightProj2);
        if (q <= 1e-4) return vec3(0.0);
        float s = dot(p4, L.lightProj0) / q;
        float t = dot(p4, L.lightProj1) / q;
        float f = dot(p4, L.lightProj3);
        if (s < 0.0 || s > 1.0 || t < 0.0 || t > 1.0 || f < 0.0 || f > 1.0) return vec3(0.0);
        uint projTex = floatBitsToUint(L.projTex.x);
        uint fallTex = floatBitsToUint(L.boxRadius.w);
        vec3 texProd = vec3(1.0);
        if (projTex != RT_TEX_INVALID) {
            vec2 projUv = (L.projUvS.w > 0.5) ? RT_ApplyUvMatrix(vec2(s, t), L.projUvS, L.projUvT) : vec2(s, t);
            texProd = RT_SampleBindless(projTex, projUv, 0.0).rgb;
            if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
        }
        if (fallTex != RT_TEX_INVALID) {
            texProd *= RT_SampleBindless(fallTex, vec2(f, 0.5), 0.0).rgb;
            if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
        }
        return (L.colorFlags.rgb * rtParams.calibration.z) * RT_SRGBToLinear(texProd);
    }

    vec4 p4 = vec4(worldPos, 1.0);
    float q = dot(p4, L.lightProj2);
    if (q <= 1e-4) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 0.0;
        return vec3(0.0);
    }
    float s = dot(p4, L.lightProj0) / q;
    float t = dot(p4, L.lightProj1) / q;
    float f = dot(p4, L.lightProj3);
    if (s < 0.0 || s > 1.0 || t < 0.0 || t > 1.0 || f < 0.0 || f > 1.0) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 0.0;
        return vec3(0.0);
    }

    vec3 toLight = L.originRadius.xyz - worldPos;
    lightDist = length(toLight);
    if ((flags & RT_LIGHT_PARALLEL) != 0u) {
        lightDir = RT_SafeNormalize(L.originRadius.xyz);
        lightDist = max(L.projTex.y, 4096.0);
    } else {
        lightDir = lightDist > 1e-4 ? (toLight / lightDist) : vec3(0.0, 0.0, 1.0);
    }

    uint projTex = floatBitsToUint(L.projTex.x);
    uint fallTex = floatBitsToUint(L.boxRadius.w);
    vec3 texProd = vec3(1.0);
    if (projTex != RT_TEX_INVALID) {
        vec2 projUv = (L.projUvS.w > 0.5) ? RT_ApplyUvMatrix(vec2(s, t), L.projUvS, L.projUvT) : vec2(s, t);
        texProd = RT_SampleBindless(projTex, projUv, 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
    }
    if (fallTex != RT_TEX_INVALID) {
        texProd *= RT_SampleBindless(fallTex, vec2(f, 0.5), 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
    }
    return L.colorFlags.rgb * RT_SRGBToLinear(texProd);
}

// Lazy direct-light evaluation by SSBO index: loads only 32 B (originRadius + colorFlags)
// first to reject OFFSCREEN and back-facing lights BEFORE reading frustum planes, tests
// frustum bounds with zero divisions, and loads projUvS/T only when stage matrix is present.
vec3 RT_EvalIdTech4LightDirectByIdx(uint li, vec3 worldPos, vec3 N, bool skipOffscreen,
                                    out vec3 lightDir, out float lightDist, out uint outFlags) {
    vec4 colorFlags = rtLights.lights[li].colorFlags;
    uint flags = floatBitsToUint(colorFlags.w);
    outFlags = flags;
    if (skipOffscreen && (flags & RT_LIGHT_OFFSCREEN) != 0u) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 0.0;
        return vec3(0.0);
    }
    vec4 originRadius = rtLights.lights[li].originRadius;
    if ((flags & RT_LIGHT_PARALLEL) != 0u) {
        lightDir = RT_SafeNormalize(originRadius.xyz);
        lightDist = max(rtLights.lights[li].projTex.y, 4096.0);
    } else {
        vec3 toLight = originRadius.xyz - worldPos;
        float dist2 = dot(toLight, toLight);
        lightDist = sqrt(dist2);
        lightDir = (dist2 > 1e-8) ? (toLight * inversesqrt(dist2)) : vec3(0.0, 0.0, 1.0);
    }
    if (dot(N, lightDir) <= 1e-4) {
        return vec3(0.0);
    }

    vec4 p4 = vec4(worldPos, 1.0);
    float q = dot(p4, rtLights.lights[li].lightProj2);
    if (q <= 1e-4) {
        return vec3(0.0);
    }
    float f = dot(p4, rtLights.lights[li].lightProj3);
    if (f < 0.0 || f > 1.0) {
        return vec3(0.0);
    }
    float sNum = dot(p4, rtLights.lights[li].lightProj0);
    float tNum = dot(p4, rtLights.lights[li].lightProj1);
    if (sNum < 0.0 || sNum > q || tNum < 0.0 || tNum > q) {
        return vec3(0.0);
    }
    float invQ = 1.0 / q;
    float s = sNum * invQ;
    float t = tNum * invQ;

    uint projTex = floatBitsToUint(rtLights.lights[li].projTex.x);
    uint fallTex = floatBitsToUint(rtLights.lights[li].boxRadius.w);
    vec3 texProd = vec3(1.0);
    if (projTex != RT_TEX_INVALID) {
        vec4 uvS = rtLights.lights[li].projUvS;
        vec2 projUv = (uvS.w > 0.5) ? RT_ApplyUvMatrix(vec2(s, t), uvS, rtLights.lights[li].projUvT) : vec2(s, t);
        texProd = RT_SampleBindless(projTex, projUv, 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 0.003) return vec3(0.0);
    }
    if (fallTex != RT_TEX_INVALID) {
        texProd *= RT_SampleBindless(fallTex, vec2(f, 0.5), 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 0.003) return vec3(0.0);
    }
    return colorFlags.rgb * RT_SRGBToLinear(texProd);
}

// Fast direct-light evaluation (struct-value compatibility wrapper)
vec3 RT_EvalIdTech4LightDirect(RTLight L, vec3 worldPos, vec3 N, out vec3 lightDir, out float lightDist) {
    uint flags = floatBitsToUint(L.colorFlags.w);
    vec4 p4 = vec4(worldPos, 1.0);
    float q = dot(p4, L.lightProj2);
    if (q <= 1e-4) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 0.0;
        return vec3(0.0);
    }
    float s = dot(p4, L.lightProj0) / q;
    float t = dot(p4, L.lightProj1) / q;
    float f = dot(p4, L.lightProj3);
    if (s < 0.0 || s > 1.0 || t < 0.0 || t > 1.0 || f < 0.0 || f > 1.0) {
        lightDir = vec3(0.0, 0.0, 1.0);
        lightDist = 0.0;
        return vec3(0.0);
    }

    if ((flags & RT_LIGHT_PARALLEL) != 0u) {
        lightDir = RT_SafeNormalize(L.originRadius.xyz);
        lightDist = max(L.projTex.y, 4096.0);
    } else {
        vec3 toLight = L.originRadius.xyz - worldPos;
        lightDist = length(toLight);
        lightDir = lightDist > 1e-4 ? (toLight / lightDist) : vec3(0.0, 0.0, 1.0);
    }
    if (dot(N, lightDir) <= 1e-4) {
        return vec3(0.0);
    }

    uint projTex = floatBitsToUint(L.projTex.x);
    uint fallTex = floatBitsToUint(L.boxRadius.w);
    vec3 texProd = vec3(1.0);
    if (projTex != RT_TEX_INVALID) {
        vec2 projUv = (L.projUvS.w > 0.5) ? RT_ApplyUvMatrix(vec2(s, t), L.projUvS, L.projUvT) : vec2(s, t);
        texProd = RT_SampleBindless(projTex, projUv, 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
    }
    if (fallTex != RT_TEX_INVALID) {
        texProd *= RT_SampleBindless(fallTex, vec2(f, 0.5), 0.0).rgb;
        if (max(texProd.r, max(texProd.g, texProd.b)) <= 1e-4) return vec3(0.0);
    }
    return L.colorFlags.rgb * RT_SRGBToLinear(texProd);
}
#endif // !RT_NO_BINDLESS

// How far a shadow ray toward a point or parallel light may look for casters.
// Classic Quake 4 shadows such a light only from geometry inside the light's
// own box: stencil volumes are built from surfaces that interact with it and
// dmap clips prelight shadows to it. A sun (every parallel light, and a point
// light whose light_center puts its source outside its box) therefore lights
// its box without being blocked by the sky-box walls, ceilings or terrain
// between the box and its faraway source. Point and parallel lights map the
// box affinely (the q row is the constant 1), so s, t and the falloff run
// linearly along the ray and the exit is a slab test. A projected light's
// source is the apex of its convex frustum, so a ray from a lit point to it
// never leaves the frustum and keeps tMax.
float RT_LightVolumeShadowTMax(vec4 projS, vec4 projT, vec4 projF, vec3 origin, vec3 dir, float tMax) {
    vec4 p4 = vec4(origin, 1.0);
    vec3 v0 = vec3(dot(p4, projS), dot(p4, projT), dot(p4, projF));
    vec3 dv = vec3(dot(dir, projS.xyz), dot(dir, projT.xyz), dot(dir, projF.xyz));
    float tExit = tMax;
    for (int i = 0; i < 3; ++i) {
        if (abs(dv[i]) > 1e-9) {
            float bound = dv[i] > 0.0 ? 1.0 : 0.0;
            tExit = min(tExit, (bound - v0[i]) / dv[i]);
        }
    }
    // A receiver at the very edge of the box keeps a short ray; past its tMin
    // a trace finds nothing, which is classic's answer there too.
    return max(tExit, 0.3);
}

float RT_LightShadowTMax(RTLight L, vec3 origin, vec3 dir, float tMax) {
    uint flags = floatBitsToUint(L.colorFlags.w);
    if ((flags & (RT_LIGHT_POINT | RT_LIGHT_PARALLEL)) == 0u) {
        return tMax;
    }
    return RT_LightVolumeShadowTMax(L.lightProj0, L.lightProj1, L.lightProj3, origin, dir, tMax);
}

// Parallel lights have no source to stop at: the box exit ends the ray.
const float RT_PARALLEL_SHADOW_TMAX = 65536.0;

vec3 RT_SampleSky(vec3 dir) {
    if (rtParams.skyInfo.w > 0.5) {
        // Quake 4 skybox cubemap convention (Z-up -> cube lookup)
        return RT_SRGBToLinear(textureLod(rtSkyCube, dir, 0.0).rgb) * rtParams.skyInfo.rgb;
    }
    // Enclosed indoor / portal-sky maps without a sky cubemap: return zero so
    // dark rooms never leak artificial ambient sky light.
    return vec3(0.0);
}

// ---------------------------------------------------------------------------
// Calibrated PBR / GGX BRDF matching Quake 4 classic brightness
// ---------------------------------------------------------------------------

vec3 RT_FresnelSchlick(float cosTheta, vec3 F0) {
    float f = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
    return F0 + (1.0 - F0) * f;
}

// Directional albedo E of height-correlated Smith GGX (matches PBRMath.h PBRSpecularAlbedo)
float RT_PBRSpecularAlbedo(float NoV, float perceptualRoughness) {
    float r = clamp(perceptualRoughness, 0.045, 1.0);
    float u = sqrt(clamp(NoV, 0.1, 1.0));
    float c0 = 1.30429459 + u * (-0.93026197 + u * 0.659094632);
    float c1 = -4.92084694 + u * (15.8142557 + u * (-11.6078072));
    float c2 = 14.91817 + u * (-55.1149101 + u * 44.208828);
    float c3 = -15.5533714 + u * (63.1911125 + u * (-55.7175789));
    float c4 = 5.33295727 + u * (-24.152729 + u * 22.883503);
    return clamp(c0 + r * (c1 + r * (c2 + r * (c3 + r * c4))), 0.3, 1.0);
}

void RT_EvalBRDFSplitEx(vec3 N, vec3 V, vec3 L, vec3 albedo, float roughness, float metallic,
                        bool isPBR, out vec3 outDiffFactor, out vec3 outSpec) {
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-4);
    if (NdotL <= 0.0) {
        outDiffFactor = vec3(0.0);
        outSpec = vec3(0.0);
        return;
    }
    vec3 hSum = V + L;
    float hLen2 = dot(hSum, hSum);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = F0;
    vec3 spec = vec3(0.0);
    if (hLen2 > 1e-8) {
        vec3 H = hSum * inversesqrt(hLen2);
        float NdotH = max(dot(N, H), 0.0);
        float VdotH = max(dot(V, H), 0.0);

        F = RT_FresnelSchlick(VdotH, F0);
        float a = clamp(roughness * roughness, 0.002, 1.0);
        float a2 = a * a;
        float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
        float D = a2 / max(RT_PI * denom * denom, 1e-6);

        if (isPBR) {
            // Exact height-correlated Smith GGX visibility (matches PBRMath.h PBRVisibilitySmithGGX)
            float lambdaV = NdotL * sqrt(a2 + (1.0 - a2) * NdotV * NdotV);
            float lambdaL = NdotV * sqrt(a2 + (1.0 - a2) * NdotL * NdotL);
            float Vis = 0.5 / max(lambdaV + lambdaL, 1e-5);
            spec = (D * Vis) * F;
        } else {
            float k = (roughness + 1.0);
            k = (k * k) * 0.125;
            float G1V = NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
            float G1L = NdotL / max(NdotL * (1.0 - k) + k, 1e-5);
            spec = (D * (G1V * G1L) * F) / max(4.0 * NdotV * NdotL, 1e-4);
        }
    }
    vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
    if (isPBR) {
        // Native PBR matches openQ4's pbr_direct.glsl + PBRMath.h exactly
        float specE = RT_PBRSpecularAlbedo(NdotV, roughness);
        vec3 energyComp = vec3(1.0) + F0 * (1.0 / specE - 1.0);
        outDiffFactor = kD * NdotL;
        outSpec = spec * energyComp * (NdotL * RT_PI);
    } else {
        // Exact linear equivalent of Quake 4's sRGB-space NdotL shading: pow(NdotL, 2.2)
        // paired with pow(r_lightScale * lightColor, 2.2) in VK_RT_BuildLightRecord.
        float ndotlClassic = pow(NdotL, 2.2);
        outDiffFactor = kD * ndotlClassic;
        outSpec = spec * ndotlClassic * 0.85;
    }
}

void RT_EvalBRDFSplit(vec3 N, vec3 V, vec3 L, vec3 albedo, float roughness, float metallic,
                      out vec3 outDiffFactor, out vec3 outSpec) {
    RT_EvalBRDFSplitEx(N, V, L, albedo, roughness, metallic, false, outDiffFactor, outSpec);
}

// Scalar GGX specular lobe evaluator for full-resolution SH1 micro-normal reshading (RT-10)
float RT_EvalGGXScalar(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-4);
    if (NdotL <= 0.0) {
        return 0.0;
    }
    vec3 hSum = V + L;
    float hLen2 = dot(hSum, hSum);
    if (hLen2 <= 1e-8) {
        return 0.0;
    }
    vec3 H = hSum * inversesqrt(hLen2);
    float NdotH = max(dot(N, H), 0.0);
    float a = clamp(roughness * roughness, 0.008, 1.0);
    float a2 = a * a;
    float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
    float D = a2 / max(RT_PI * denom * denom, 1e-6);
    float k = (roughness + 1.0);
    k = (k * k) * 0.125;
    float G = (NdotV / max(NdotV * (1.0 - k) + k, 1e-5))
            * (NdotL / max(NdotL * (1.0 - k) + k, 1e-5));
    return (D * G) / max(4.0 * NdotV, 1e-4);
}

vec3 RT_WorldPosFromDepth(vec2 uv, float depth) {
    // Top-down image uv (uv.y=0 at top -> OpenGL NDC y=+1, uv.y=1 at bottom -> NDC y=-1)
    vec2 ndcXY = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float ndcZ = depth * 2.0 - 1.0;
    vec4 clip = vec4(ndcXY, ndcZ, 1.0);
    vec4 world = rtParams.invViewProj * clip;
    return world.xyz / max(abs(world.w), 1e-6) * (world.w < 0.0 ? -1.0 : 1.0);
}

