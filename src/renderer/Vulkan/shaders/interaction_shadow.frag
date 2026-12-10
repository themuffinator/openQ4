#version 450
#extension GL_GOOGLE_include_directive : require
#include "../../PBRMath.h"

// openQ4 Vulkan shadow-receiving interaction â€” fragment stage (Phase F2a).
//
// interaction.frag plus the projected shadow sample of the GL
// shadow_interaction.fs projected CSM contract: view-depth cascade selection
// and split-band blending over one contiguous per-light atlas block. Set 7
// exposes both a LEQUAL comparison sampler and an unfiltered raw-depth
// sampler, allowing the archived r_shadowMapDepthCompare preference and
// PCSS-lite blocker search without pipeline variants. Fixed/rotated Poisson
// modes use the stock 1/5/9/13 tap tiers; receiver-plane derivatives and the
// source-aware radius policy are supplied through the 512-byte shadow ABI.
// The shadow coordinate projects like the GL shader: xy/w for tile-local UV,
// z UNdivided as compare depth. Out-of-frustum receivers stay lit.

layout(set = 0, binding = 0) uniform sampler2D specularTableMap;
layout(set = 1, binding = 0) uniform sampler2D bumpMap;
layout(set = 2, binding = 0) uniform sampler2D lightFalloffMap;
layout(set = 3, binding = 0) uniform sampler2D lightProjectionMap;
layout(set = 4, binding = 0) uniform sampler2D diffuseMap;
layout(set = 5, binding = 0) uniform sampler2D specularMap;
layout(set = 7, binding = 0) uniform sampler2DShadow shadowCompareMap;
layout(set = 7, binding = 2) uniform sampler2D shadowRawMap;
// r_shadowMapTranslucentMoments: the moment atlas, one map per color channel
layout(set = 7, binding = 3) uniform sampler2D shadowMomentMapR;
layout(set = 7, binding = 4) uniform sampler2D shadowMomentMapG;
layout(set = 7, binding = 5) uniform sampler2D shadowMomentMapB;
layout(set = 7, binding = 6) uniform sampler2D shadowBlueNoiseMap;

layout(push_constant) uniform InteractionPushConstants {
    mat4 mvp;
    vec4 a;
    vec4 b;
    vec4 c;
    vec4 d;
} pc;

layout(set = 6, binding = 0, std140) uniform InteractionBlock {
    vec4 localLightOrigin;
    vec4 localViewOrigin;
    vec4 lightProjectionS;
    vec4 lightProjectionT;
    vec4 lightProjectionQ;
    vec4 lightFalloffS;
    vec4 bumpMatrixS;
    vec4 bumpMatrixT;
    vec4 diffuseMatrixS;
    vec4 diffuseMatrixT;
    vec4 specularMatrixS;
    vec4 specularMatrixT;
    vec4 diffuseColor;
    vec4 specularColor;
    vec4 flatDiffuseParams;
    // cel banding (RB_SetCelInteractionUniform): x enabled, y band count,
    // z hard specular, w softness; zero when the surface is not banded
    vec4 celParams;
} inter;

layout(set = 7, binding = 1, std140) uniform ShadowBlock {
    vec4 shadowRow0[4];
    vec4 shadowRow1[4];
    vec4 shadowRow2[4];
    vec4 shadowRow3[4];
    vec4 atlasRects[4];
    vec4 splitDepths;
    vec4 cascadeBiasScale;
    vec4 texelDepthStep; // stored depth per shadow texel of a slope-1 receiver
    vec4 normalOffsetWorld;
    vec4 viewDepthRow;
    vec4 biasParams;   // x: constant bias, y: normal bias, z: cascade blend, w: cascade count
    vec4 texelSize;    // x,y: 1 / atlas dimensions, z: r_shadowMapTexelBiasScale,
                       // w: index + 1 of the whole-light cascade (0 = none)
    vec4 filterParams; // x: radius, y: taps, z: mode, w: how a tap compares: 0 = the nearest raw
                       // depth, 1 = the hardware comparison sampler, 2 = raw depths, bilinear
    vec4 pcssParams;   // x: light radius, y: max radius, z: effective radius,
                       // w: receiver-plane bias (0 or 1) + sun penumbra tangent (ShadowSunTan)
    vec4 debugParams;  // x: debug mode, y: fallback reason (debug > 0) or shadow fade [0..1] (debug == 0), zw: PCSS ownership UV offset
    // Translucent moments live in a separate atlas whose blocks mirror the
    // depth-atlas blocks at a uniform scale: momentUV = depthUV * x + yz.
    vec4 momentAtlas;  // x: scale (<= 0: no moments for this light), yz: bias, w: 1 / moment atlas size
    vec4 momentParams; // x: density, y: min variance, z: bleed reduction, w: filter radius in texels
} shadow;

#include "shadow_moment_resolve.glsl"

layout(location = 0) in vec2 vBumpTexCoord;
layout(location = 1) in vec2 vDiffuseTexCoord;
layout(location = 2) in vec2 vSpecularTexCoord;
layout(location = 3) in vec4 vLightFalloffTexCoord;
layout(location = 4) in vec4 vLightProjectionTexCoord;
layout(location = 5) in vec3 vLightVector;
layout(location = 6) in vec3 vHalfAngleVector;
layout(location = 7) in vec3 vVertexColor;
layout(location = 8) in vec4 vShadowCoord0;
layout(location = 9) in vec4 vShadowCoord1;
layout(location = 10) in vec4 vShadowCoord2;
layout(location = 11) in vec4 vShadowCoord3;
layout(location = 12) in float vShadowLightCos;
layout(location = 13) in vec3 vViewVector;
layout(location = 14) in float vViewDepth;

// Pack the basis into unused components so the projected receiver remains
// within Vulkan's minimum 16 varying locations (0..15).
layout(location = 12, component = 1) in vec3 vPBRTangent0;
layout(location = 14, component = 1) in vec3 vPBRTangent1;
layout(location = 15) in vec3 vPBRNormal;

layout(location = 0) out vec4 outColor;

// shadowMapDebugMode_t (tr_local.h), matching glprogs/shadow_interaction.fs.
const float kShadowDebugAtlas = 1.0;
const float kShadowDebugCascadeIndex = 2.0;
const float kShadowDebugProjectedUV = 3.0;
const float kShadowDebugProjectedDepth = 4.0;
const float kShadowDebugProjectedW = 5.0;
const float kShadowDebugInvalidMask = 6.0;
const float kShadowDebugBiasHeatmap = 7.0;
const float kShadowDebugBiasOff = 8.0;
const float kShadowDebugPCFOff = 9.0;
const float kShadowDebugCasterOffsetOff = 10.0;
const float kShadowDebugReceiverPlaneBiasOff = 11.0;
const float kShadowDebugCompareDelta = 12.0;
const float kShadowDebugReceiverEligibility = 13.0;
const float kShadowDebugReceiverFallbackReason = 14.0;

bool ShadowDebugModeIs(float mode) {
    return abs(shadow.debugParams.x - mode) < 0.5;
}

// Modes that replace the lit output entirely, rather than only suppressing a
// term of the ordinary sample.
bool ShadowVisualDebugMode() {
    return (shadow.debugParams.x > 0.5
            && shadow.debugParams.x < kShadowDebugBiasOff - 0.5)
        || ShadowDebugModeIs(kShadowDebugCompareDelta)
        || ShadowDebugModeIs(kShadowDebugReceiverEligibility)
        || ShadowDebugModeIs(kShadowDebugReceiverFallbackReason);
}

bool ShadowReceiverDebugMode() {
    return ShadowDebugModeIs(kShadowDebugReceiverEligibility)
        || ShadowDebugModeIs(kShadowDebugReceiverFallbackReason);
}

// Computed in main before any divergent receiver control flow. Derivatives
// inside the cascade selector would be undefined for neighboring fragments
// that choose different cascades.
vec4 gShadowDepthGradients = vec4(0.0);

// Worst coordinate rejection seen while sampling this fragment: 1 = the w
// component was unusable, 2 = the projected coordinate was not finite. The
// invalid-mask view reads it after sampling.
float gShadowDebugState = 0.0;

// Cascade selection and split blend of the sample the lit output used, so the
// visualizations describe the pixel that was actually shaded.
int gShadowCascadeIndex = 0;
float gShadowCascadeBlend = 0.0;

vec3 SafeNormalize(vec3 value) {
    return value * inversesqrt(max(dot(value, value), 1.0e-8));
}

#include "enhanced_material.glsl"

vec3 ApplyFlatDiffuseSweep(vec3 diffuse, float localZ) {
    if (inter.flatDiffuseParams.x <= 0.0) {
        return diffuse;
    }
    float height = clamp((localZ - inter.flatDiffuseParams.y)
        * inter.flatDiffuseParams.z, 0.0, 1.0);
    float distanceToBand = abs(height - fract(inter.flatDiffuseParams.w));
    distanceToBand = min(distanceToBand, 1.0 - distanceToBand);
    float band = 1.0 - smoothstep(0.045, 0.16, distanceToBand);
    return mix(diffuse, vec3(1.0), inter.flatDiffuseParams.x * band);
}

#include "pbr_direct.glsl"

int ShadowCascadeCount() {
    return clamp(int(shadow.biasParams.w + 0.5), 1, 4);
}

float CascadeComponent(vec4 values, int cascadeIndex) {
    return values[clamp(cascadeIndex, 0, 3)];
}

vec4 ShadowCoordByIndex(int cascadeIndex) {
    if (cascadeIndex <= 0) {
        return vShadowCoord0;
    }
    if (cascadeIndex == 1) {
        return vShadowCoord1;
    }
    if (cascadeIndex == 2) {
        return vShadowCoord2;
    }
    return vShadowCoord3;
}

vec4 AtlasRectByIndex(int cascadeIndex) {
    if (cascadeIndex <= 0) {
        return shadow.atlasRects[0];
    }
    if (cascadeIndex == 1) {
        return shadow.atlasRects[1];
    }
    if (cascadeIndex == 2) {
        return shadow.atlasRects[2];
    }
    return shadow.atlasRects[3];
}

// Two of the four ring taps of the five-tap kernel; the others mirror them.
const vec2 kShadowFiveTapRingA = vec2(0.670820, 0.223607);
const vec2 kShadowFiveTapRingB = vec2(-0.223607, 0.670820);

// Exact Euclidean lengths of the unrotated Poisson / ring offsets. Because
// ShadowOffsetRotation is orthonormal, |rotation * v| == |v|, avoiding 20
// per-fragment sqrt instructions across PCSS blocker search and PCF.
const float kShadowLenFiveTapRing = 0.7071065;
const float kShadowLenP1 = 0.5206649;
const float kShadowLenP2 = 0.8433599;
const float kShadowLenP3 = 0.8326287;
const float kShadowLenP4 = 0.6531750;
const float kShadowLenP5 = 0.9818944;
const float kShadowLenP6 = 0.6742141;
const float kShadowLenP7 = 0.9263678;
const float kShadowLenP8 = 0.9121767;
const float kShadowLenP9 = 0.5115044;
const float kShadowLenP10 = 0.9867575;
const float kShadowLenP11 = 0.9866185;
const float kShadowLenP12 = 0.9918755;

float StableShadowHash(vec3 value) {
    return fract(sin(dot(value, vec3(12.9898, 78.233, 37.719)))
        * 43758.5453);
}

// The kernel turns by a hash of the texel within the tile, not within the
// image, so a soft shadow's grain is the same wherever its tile lives: one
// atlas block this view, another the next, or the cached map read in place.
// Keyed on the image texel, the grain changed each time the tile moved.
mat2 ShadowOffsetRotation(vec2 tileTexel, float depth) {
    if (shadow.filterParams.z < 0.5) {
        return mat2(1.0, 0.0, 0.0, 1.0);
    }
    float angle = StableShadowHash(vec3(
        floor(tileTexel),
        floor(depth * 1024.0))) * 6.2831853;
    float s = sin(angle);
    float c = cos(angle);
    return mat2(c, s, -s, c);
}

// Golden angle cos/sin: pi * (3 - sqrt(5)) radians for Vogel-disk PCF (REN-17).
const float kShadowGoldenCos = -0.73736888;
const float kShadowGoldenSin = 0.67549029;

float ShadowBlueNoiseAngle(float temporalPhase) {
    float noise = textureLod(shadowBlueNoiseMap, gl_FragCoord.xy * (1.0 / 64.0), 0.0).r;
    return fract(noise + temporalPhase) * 6.2831853;
}

float ShadowDepthGradient(int cascadeIndex) {
    return CascadeComponent(gShadowDepthGradients, cascadeIndex);
}

// Computes receiver bias and per-texel footprint bias once per cascade so PCSS
// and PCF share a single sqrt/div and cascade lookup instead of recomputing
// ShadowReceiverBias for every tap.
void ShadowBiases(int cascadeIndex, out float receiverBias, out float footprintBias) {
    if (ShadowDebugModeIs(kShadowDebugBiasOff)) {
        receiverBias = 0.0;
        footprintBias = 0.0;
        return;
    }
    float lightCos = clamp(vShadowLightCos, 0.20, 1.0);
    float sinTheta = sqrt(max(1.0 - lightCos * lightCos, 0.0));
    float slopeBias = min(sinTheta / lightCos, 4.0);
    float texelStep = CascadeComponent(shadow.texelDepthStep, cascadeIndex);
    float normalBias = ShadowDebugModeIs(kShadowDebugReceiverPlaneBiasOff)
        ? 0.0 : shadow.biasParams.y;
    float scalarBias = (shadow.biasParams.x + normalBias * sinTheta)
        * CascadeComponent(shadow.cascadeBiasScale, cascadeIndex);
    float texelBias = shadow.texelSize.z * texelStep * (1.0 + slopeBias);
    float receiverPlaneBias = 0.0;
    if (shadow.pcssParams.w > 0.5
            && !ShadowDebugModeIs(kShadowDebugReceiverPlaneBiasOff)) {
        receiverPlaneBias = ShadowDepthGradient(cascadeIndex)
            * max(shadow.pcssParams.z, 1.0);
    }
    receiverBias = max(max(scalarBias, 0.0),
        max(max(texelBias, receiverPlaneBias), 0.0));
    footprintBias = max(texelStep, 0.0) * slopeBias;
}

float ShadowReceiverBias(int cascadeIndex) {
    float receiverBias, footprintBias;
    ShadowBiases(cascadeIndex, receiverBias, footprintBias);
    return receiverBias;
}

// Fresh PCSS GLOBAL maps may store only local casters. The matching LOCAL
// block contains global casters. All reads are NEAREST, so minimum depth here
// is the exact union used by both blocker search and the later PCF comparisons.
float RawShadowDepthWithUnion(vec2 uv, bool hasUnion) {
    float depth = textureLod(shadowRawMap, uv, 0.0).r;
    if (hasUnion) {
        depth = min(depth, textureLod(shadowRawMap, uv + shadow.debugParams.zw, 0.0).r);
    }
    return depth;
}

float RawShadowDepth(vec2 uv) {
    return RawShadowDepthWithUnion(uv, any(notEqual(shadow.debugParams.zw, vec2(0.0))));
}

// One tap compared against the four texels around it and weighted as a
// bilinear lookup weights them: what the comparison sampler does, done here on
// raw depths. PCSS-lite needs raw depths for its blocker search, and under the
// ownership union a texel's depth is the nearer of two tiles, which no sampler
// can take before it compares. Compared against the nearest texel alone, as
// OpenGL 2.1 must, nine taps give a penumbra ten grey levels and no more.
float BilinearShadowCompare(vec2 uv, float compareDepth, vec2 atlasSize, bool hasUnion) {
    vec2 f = fract(uv * atlasSize - vec2(0.5));
    // textureGather: (0,1), (1,1), (1,0), (0,0) of the footprint
    vec4 depths = textureGather(shadowRawMap, uv, 0);
    if (hasUnion) {
        // tile-aligned, so both footprints hold the same four texels
        depths = min(depths, textureGather(shadowRawMap, uv + shadow.debugParams.zw, 0));
    }
    vec4 lit = step(vec4(compareDepth), depths);
    vec2 omf = vec2(1.0) - f;
    vec4 weights = vec4(omf.x * f.y, f.x * f.y, f.x * omf.y, omf.x * omf.y);
    return dot(lit, weights);
}

float SampleShadowCompareBiased(vec2 uv, float compareDepth, vec2 atlasSize, bool hasUnion) {
    if (shadow.filterParams.w > 1.5) {
        return BilinearShadowCompare(uv, compareDepth, atlasSize, hasUnion);
    }
    if (shadow.filterParams.w > 0.5) {
        return texture(shadowCompareMap, vec3(uv, compareDepth));
    }
    float storedDepth = RawShadowDepthWithUnion(uv, hasUnion);
    return compareDepth <= storedDepth ? 1.0 : 0.0;
}

float SampleShadowCompare(vec2 uv, float depth, int cascadeIndex,
        float tapBias) {
    float compareDepth = depth - ShadowReceiverBias(cascadeIndex) - tapBias;
    vec2 atlasSize = shadow.filterParams.w > 1.5
        ? vec2(textureSize(shadowRawMap, 0)) : vec2(0.0);
    return SampleShadowCompareBiased(uv, compareDepth, atlasSize,
        any(notEqual(shadow.debugParams.zw, vec2(0.0))));
}

// centreLit returns the centre tap's verdict when the search read it, and -1
// when it did not: the search's first probe is the texel the filter's centre
// tap compares, against the same biased depth, so the filter takes the answer
// instead of reading the map again (twice, under the ownership union). A
// search that finds no blocker has by that found the centre lit.
// The tangent of half a sun-like light's apparent diameter, 0 for every
// other light: what pcssParams.w holds beside the receiver-plane flag.
float ShadowSunTan() {
    return shadow.pcssParams.w - (shadow.pcssParams.w > 0.5 ? 1.0 : 0.0);
}

// A sun-like light's penumbra radius in shadow texels per unit of stored
// depth between blocker and receiver, for a receiver at light depth w = 1,
// as R_ShadowMapProjectedSunPenumbraScales computes it for OpenGL: a gap of
// g world units leaves a penumbra g * tan wide, stored depth changes by the
// depth row's length per world unit, and a texel spans
// 2 w / (tile texels * the coarser of S and T across the w axis) world units.
float SunPenumbraScale(int cascadeIndex, vec2 tileTexels) {
    float sunTan = ShadowSunTan();
    if (sunTan <= 0.0) {
        return 0.0;
    }
    int index = clamp(cascadeIndex, 0, 3);
    vec3 s = shadow.shadowRow0[index].xyz;
    vec3 t = shadow.shadowRow1[index].xyz;
    vec3 wAxis = shadow.shadowRow3[index].xyz;
    float wAxisSqr = dot(wAxis, wAxis);
    if (wAxisSqr > 0.0) {
        s -= wAxis * (dot(s, wAxis) / wAxisSqr);
        t -= wAxis * (dot(t, wAxis) / wAxisSqr);
    }
    float across = min(length(s) * tileTexels.x, length(t) * tileTexels.y);
    float depthRate = length(shadow.shadowRow2[index].xyz);
    if (!(across > 0.0) || !(depthRate > 0.0)) {
        return 0.0;
    }
    return sunTan * 0.5 * across / depthRate;
}

float ProjectedPCSSRadius(vec2 uv, float baseCompareDepth, float footprintBias,
        float receiverW, int cascadeIndex, vec2 tileTexels,
        vec2 clampMin, vec2 clampMax, vec2 texelStep, mat2 rotation,
        bool hasUnion, out float centreLit) {
    centreLit = -1.0;
    float baseRadius = ShadowDebugModeIs(kShadowDebugPCFOff)
        ? 0.0 : shadow.filterParams.x;
    // the comparison sampler (w = 1) has no raw depths to search
    if (ShadowDebugModeIs(kShadowDebugPCFOff)
            || abs(shadow.filterParams.z - 2.0) > 0.5
            || (shadow.filterParams.w > 0.5 && shadow.filterParams.w < 1.5)
            || shadow.pcssParams.x <= 0.0
            || shadow.pcssParams.y <= 0.0) {
        return baseRadius;
    }

    // A sun's penumbra can reach the maximum radius from a blocker that far
    // to the side, so its search looks that far.
    float sunPenumbra = SunPenumbraScale(cascadeIndex, tileTexels);
    float searchRadius = max(sunPenumbra > 0.0
        ? shadow.pcssParams.y : shadow.pcssParams.x, 0.5);
    vec2 searchTap = texelStep * searchRadius;
    // Without the footprint bias a tilted receiver finds itself as a blocker.
    float searchBias = footprintBias * searchRadius;
    float blockerDepth = 0.0;
    float blockerCount = 0.0;
    float d0 = RawShadowDepthWithUnion(uv, hasUnion);
    // A bilinear centre tap weighs the texels around this one too: the
    // filter takes it itself.
    if (shadow.filterParams.w < 0.5) {
        centreLit = baseCompareDepth <= d0 ? 1.0 : 0.0;
    }
    if (d0 < baseCompareDepth) {
        blockerDepth += d0;
        blockerCount += 1.0;
    }
    float d1 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2(-0.326212, -0.405805)) * searchTap, clampMin, clampMax), hasUnion);
    float d2 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2(-0.840144, -0.073580)) * searchTap, clampMin, clampMax), hasUnion);
    float d3 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2(-0.695914,  0.457137)) * searchTap, clampMin, clampMax), hasUnion);
    float d4 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2(-0.203345,  0.620716)) * searchTap, clampMin, clampMax), hasUnion);
    if (d1 < baseCompareDepth - kShadowLenP1 * searchBias) { blockerDepth += d1; blockerCount += 1.0; }
    if (d2 < baseCompareDepth - kShadowLenP2 * searchBias) { blockerDepth += d2; blockerCount += 1.0; }
    if (d3 < baseCompareDepth - kShadowLenP3 * searchBias) { blockerDepth += d3; blockerCount += 1.0; }
    if (d4 < baseCompareDepth - kShadowLenP4 * searchBias) { blockerDepth += d4; blockerCount += 1.0; }
    float d5 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2( 0.962340, -0.194983)) * searchTap, clampMin, clampMax), hasUnion);
    float d6 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2( 0.473434, -0.480026)) * searchTap, clampMin, clampMax), hasUnion);
    float d7 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2( 0.519456,  0.767022)) * searchTap, clampMin, clampMax), hasUnion);
    float d8 = RawShadowDepthWithUnion(clamp(uv + (rotation * vec2( 0.185461, -0.893124)) * searchTap, clampMin, clampMax), hasUnion);
    if (d5 < baseCompareDepth - kShadowLenP5 * searchBias) { blockerDepth += d5; blockerCount += 1.0; }
    if (d6 < baseCompareDepth - kShadowLenP6 * searchBias) { blockerDepth += d6; blockerCount += 1.0; }
    if (d7 < baseCompareDepth - kShadowLenP7 * searchBias) { blockerDepth += d7; blockerCount += 1.0; }
    if (d8 < baseCompareDepth - kShadowLenP8 * searchBias) { blockerDepth += d8; blockerCount += 1.0; }
    if (blockerCount <= 0.0) {
        return 0.0;
    }

    float averageBlocker = blockerDepth / blockerCount;
    float separation = max(baseCompareDepth - averageBlocker, 0.0);
    // A point source's penumbra grows with the gap over the blocker's
    // distance from it. A sun's rays are parallel: the gap times its
    // apparent size, in this cascade's texels at the receiver's depth.
    float penumbraRadius = sunPenumbra > 0.0
        ? separation * sunPenumbra / max(receiverW, 1.0e-4)
        : separation / max(averageBlocker, 1.0e-4) * shadow.pcssParams.x;
    float maxRadius = max(baseRadius, shadow.pcssParams.y);
    return clamp(max(baseRadius, penumbraRadius),
        baseRadius, maxRadius);
}

bool ProjectShadowCoord(vec4 shadowCoord, out vec2 localUv,
        out float depth) {
    float w = shadowCoord.w;
    // !(w > eps) also rejects NaN.
    if (!(w > 1.0e-5) || w > 65536.0) {
        gShadowDebugState = max(gShadowDebugState, 1.0);
        localUv = vec2(0.0);
        depth = 0.0;
        return false;
    }

    vec2 projectedXY = shadowCoord.xy / w;
    float projectedDepth = shadowCoord.z;
    vec3 projected = vec3(projectedXY, projectedDepth);
    if (any(isnan(projected)) || any(isinf(projected))
            || any(greaterThan(abs(projected), vec3(65536.0)))) {
        gShadowDebugState = max(gShadowDebugState, 2.0);
        localUv = vec2(0.0);
        depth = 0.0;
        return false;
    }
    localUv = projectedXY * 0.5 + 0.5;
    depth = projectedDepth;
    return true;
}

float SampleShadowCascade(vec4 shadowCoord, vec4 atlasRect,
        int cascadeIndex) {
    vec2 localUv;
    float depth;
    if (!ProjectShadowCoord(shadowCoord, localUv, depth)) {
        return 1.0;
    }
    if (localUv.x <= 0.0 || localUv.x >= 1.0
            || localUv.y <= 0.0 || localUv.y >= 1.0) {
        return 1.0;
    }
    if (depth <= 0.0 || depth >= 1.0) {
        return 1.0;
    }

    vec2 uv = mix(atlasRect.xy, atlasRect.zw, localUv);
    // The composed rect's v span is inverted (Vulkan y-down atlas rows).
    // Keep Poisson offsets in tile-local orientation while clamping with
    // component-wise rect bounds.
    vec2 rectMin = min(atlasRect.xy, atlasRect.zw);
    vec2 rectMax = max(atlasRect.xy, atlasRect.zw);
    vec2 texelStep = shadow.texelSize.xy
        * sign(atlasRect.zw - atlasRect.xy);
    float guardRadius = ShadowDebugModeIs(kShadowDebugPCFOff)
        ? 0.5 : max(0.5, shadow.pcssParams.z + 0.75);
    vec2 guardBand = abs(shadow.texelSize.xy) * guardRadius;
    vec2 clampMin = rectMin + guardBand;
    vec2 clampMax = rectMax - guardBand;
    clampMin = min(clampMin, clampMax);
    uv = clamp(uv, clampMin, clampMax);
    // Blocker search and PCF use the same stable kernel orientation. Compute
    // the hash/trigonometry once so PCSS has one bounded rotation per receiver.
    // localUv is the same bit for bit in every placement of the tile, and the
    // tile's edge in texels is exact, so the rotation is too. The clamp is
    // the guard band's, in texels.
    vec2 tileTexels = floor(abs(atlasRect.zw - atlasRect.xy)
        / max(abs(shadow.texelSize.xy), vec2(1.0e-6)) + vec2(0.5));
    vec2 tileTexel = clamp(localUv * tileTexels, vec2(guardRadius),
        max(tileTexels - vec2(guardRadius), vec2(guardRadius)));
    mat2 rotation = ShadowOffsetRotation(tileTexel, depth);

    float receiverBias, footprintBias;
    ShadowBiases(cascadeIndex, receiverBias, footprintBias);
    float baseCompareDepth = depth - receiverBias;
    bool hasUnion = any(notEqual(shadow.debugParams.zw, vec2(0.0)));
    vec2 atlasSize = shadow.filterParams.w > 1.5
        ? vec2(textureSize(shadowRawMap, 0)) : vec2(0.0);

    if (shadow.filterParams.z > 2.5) {
        float vogelRadius = ShadowDebugModeIs(kShadowDebugPCFOff)
            ? 0.0 : shadow.filterParams.x;
        if (vogelRadius <= 0.0 || shadow.filterParams.y <= 1.0) {
            return SampleShadowCompareBiased(uv, baseCompareDepth, atlasSize, hasUnion);
        }
        int sampleCount = clamp(int(floor(shadow.filterParams.y + 0.5)), 1, 13);
        float invCount = 1.0 / float(sampleCount);
        float phi = ShadowBlueNoiseAngle(shadow.pcssParams.x);
        vec2 dir = vec2(cos(phi), sin(phi));
        vec2 vogelTap = texelStep * vogelRadius;
        float vogelTapBias = footprintBias * vogelRadius;
        float vogelResult = 0.0;
        for (int i = 0; i < 13; i++) {
            if (i >= sampleCount) {
                break;
            }
            float r = sqrt((float(i) + 0.5) * invCount);
            vec2 offset = dir * r;
            vogelResult += SampleShadowCompareBiased(
                clamp(uv + offset * vogelTap, clampMin, clampMax),
                baseCompareDepth - r * vogelTapBias, atlasSize, hasUnion);
            dir = vec2(dir.x * kShadowGoldenCos - dir.y * kShadowGoldenSin,
                dir.x * kShadowGoldenSin + dir.y * kShadowGoldenCos);
        }
        return vogelResult * invCount;
    }

    float centreLit;
    float filterRadius = ProjectedPCSSRadius(uv, baseCompareDepth, footprintBias,
        shadowCoord.w, cascadeIndex, tileTexels,
        clampMin, clampMax, texelStep, rotation, hasUnion, centreLit);
    if (centreLit < 0.0) {
        centreLit = SampleShadowCompareBiased(uv, baseCompareDepth, atlasSize, hasUnion);
    }
    if (filterRadius <= 0.0) {
        return centreLit;
    }

    vec2 tap = texelStep * filterRadius;
    // Each tap's bias grows with its distance from the centre, filterRadius * |o|.
    float tapBias = footprintBias * filterRadius;
    float result = centreLit;
    if (shadow.filterParams.y <= 1.0) {
        return result;
    }
    // The first four taps of the nine- and thirteen-tap sets all lie to one
    // side of the centre. Alone they pull the shadow 0.4 radius sideways and
    // soften one side of its edge only, so the five-tap kernel uses a ring.
    if (shadow.filterParams.y <= 5.0) {
        vec2 o1 = rotation * kShadowFiveTapRingA;
        vec2 o2 = rotation * kShadowFiveTapRingB;
        float ringCompareDepth = baseCompareDepth - kShadowLenFiveTapRing * tapBias;
        result += SampleShadowCompareBiased(clamp(uv + o1 * tap, clampMin, clampMax), ringCompareDepth, atlasSize, hasUnion);
        result += SampleShadowCompareBiased(clamp(uv + o2 * tap, clampMin, clampMax), ringCompareDepth, atlasSize, hasUnion);
        result += SampleShadowCompareBiased(clamp(uv - o1 * tap, clampMin, clampMax), ringCompareDepth, atlasSize, hasUnion);
        result += SampleShadowCompareBiased(clamp(uv - o2 * tap, clampMin, clampMax), ringCompareDepth, atlasSize, hasUnion);
        return result * (1.0 / 5.0);
    }
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.326212, -0.405805)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP1 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.840144, -0.073580)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP2 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.695914,  0.457137)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP3 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.203345,  0.620716)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP4 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.962340, -0.194983)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP5 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.473434, -0.480026)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP6 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.519456,  0.767022)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP7 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.185461, -0.893124)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP8 * tapBias, atlasSize, hasUnion);
    if (shadow.filterParams.y <= 9.0) {
        return result * (1.0 / 9.0);
    }
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.507431,  0.064425)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP9 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2( 0.896420,  0.412458)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP10 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.321940, -0.932615)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP11 * tapBias, atlasSize, hasUnion);
    result += SampleShadowCompareBiased(clamp(uv + (rotation * vec2(-0.791559, -0.597705)) * tap, clampMin, clampMax),
        baseCompareDepth - kShadowLenP12 * tapBias, atlasSize, hasUnion);
    return result * (1.0 / 13.0);
}

int SelectShadowCascade(float viewDepth) {
    int interiorSplitCount = ShadowCascadeCount() - 1;
    if (interiorSplitCount <= 0 || viewDepth < shadow.splitDepths.x) {
        return 0;
    }
    if (interiorSplitCount <= 1 || viewDepth < shadow.splitDepths.y) {
        return 1;
    }
    if (interiorSplitCount <= 2 || viewDepth < shadow.splitDepths.z) {
        return 2;
    }
    return 3;
}

float ApplyShadowFade(float shadowFactor) {
    if (shadow.debugParams.x < 0.5 && shadow.debugParams.y > 0.0) {
        return mix(shadowFactor, 1.0, clamp(shadow.debugParams.y, 0.0, 1.0));
    }
    return shadowFactor;
}

vec3 ApplyTranslucentShadowFade(vec3 transmittance) {
    if (shadow.debugParams.x < 0.5 && shadow.debugParams.y > 0.0) {
        return mix(transmittance, vec3(1.0), clamp(shadow.debugParams.y, 0.0, 1.0));
    }
    return transmittance;
}

float SampleCascadeByIndex(int cascadeIndex) {
    return ApplyShadowFade(SampleShadowCascade(ShadowCoordByIndex(cascadeIndex),
        AtlasRectByIndex(cascadeIndex), cascadeIndex));
}

int WholeLightCascade() {
    return int(shadow.texelSize.w + 0.5) - 1;
}

// How far inside cascade index's crop the receiver sits, as a fraction of the
// crop and clear of the filter guard; zero or less outside it
// (GL shadow_interaction.fs CascadeHoldMargin).
float CascadeHoldMargin(int cascadeIndex) {
    vec4 coord = ShadowCoordByIndex(cascadeIndex);
    if (coord.w != coord.w || coord.w <= 1.0e-5 || coord.w > 65536.0
            || coord.z <= 0.0 || coord.z >= 1.0) {
        return -1.0;
    }
    vec2 localUv = coord.xy / coord.w * 0.5 + 0.5;
    vec4 rect = AtlasRectByIndex(cascadeIndex);
    float guardRadius = max(0.5, shadow.pcssParams.z + 0.75);
    vec2 guard = abs(shadow.texelSize.xy) * guardRadius
        / max(abs(rect.zw - rect.xy), vec2(1.0e-6));
    vec2 edge = min(localUv, vec2(1.0) - localUv) - guard;
    return min(edge.x, edge.y);
}

// Past the fitted reach the last fitted cascade still serves every receiver
// its crop holds, fading into the whole-light map over the crop's outer 5%.
const float kWholeLightFade = 0.05;

float WholeLightHeld(int wholeLight) {
    return clamp(CascadeHoldMargin(wholeLight - 1) / kWholeLightFade, 0.0, 1.0);
}

float SampleShadowFactor() {
    int cascadeIndex = SelectShadowCascade(vViewDepth);
    gShadowCascadeIndex = cascadeIndex;
    gShadowCascadeBlend = 0.0;
    int wholeLight = WholeLightCascade();
    if (wholeLight > 0 && cascadeIndex >= wholeLight) {
        float held = WholeLightHeld(wholeLight);
        if (held >= 1.0) {
            gShadowCascadeIndex = wholeLight - 1;
            return SampleCascadeByIndex(wholeLight - 1);
        }
        float whole = SampleCascadeByIndex(wholeLight);
        if (held <= 0.0) {
            return whole;
        }
        gShadowCascadeIndex = wholeLight - 1;
        gShadowCascadeBlend = 1.0 - held;
        return mix(whole, SampleCascadeByIndex(wholeLight - 1), held);
    }
    float shadowFactor = SampleCascadeByIndex(cascadeIndex);
    int lastInteriorIndex = ShadowCascadeCount() - 2;
    float cascadeBlend = shadow.biasParams.z;
    // Inside the reach a receiver never blends toward the whole-light map:
    // the fitted cascade it is in is finer.
    if (cascadeIndex > lastInteriorIndex || cascadeBlend <= 0.0
            || cascadeIndex + 1 == wholeLight) {
        return shadowFactor;
    }

    float previousSplit = cascadeIndex == 0 ? 0.0
        : CascadeComponent(shadow.splitDepths, cascadeIndex - 1);
    float currentSplit = CascadeComponent(shadow.splitDepths, cascadeIndex);
    float blendWidth = max(1.0,
        (currentSplit - previousSplit) * cascadeBlend);
    float blendStart = currentSplit - blendWidth;
    if (vViewDepth <= blendStart) {
        return shadowFactor;
    }

    float blend = clamp((vViewDepth - blendStart) / blendWidth, 0.0, 1.0);
    if (blend <= 0.02) {
        return shadowFactor;
    }
    gShadowCascadeBlend = blend;
    return mix(shadowFactor, SampleCascadeByIndex(cascadeIndex + 1),
        blend);
}

// GL SampleFilteredMoments: the center plus four half-offset taps, all
// clamped inside the tile.
vec4 SampleFilteredMoments(sampler2D momentMap, vec2 uv, vec2 clampMin,
        vec2 clampMax, vec2 tap) {
    vec4 moments = texture(momentMap, uv);
    if (tap.x <= 0.0) {
        return moments;
    }
    moments += texture(momentMap, clamp(uv + vec2(-0.5, -0.5) * tap, clampMin, clampMax));
    moments += texture(momentMap, clamp(uv + vec2(0.5, -0.5) * tap, clampMin, clampMax));
    moments += texture(momentMap, clamp(uv + vec2(-0.5, 0.5) * tap, clampMin, clampMax));
    moments += texture(momentMap, clamp(uv + vec2(0.5, 0.5) * tap, clampMin, clampMax));
    return moments * 0.2;
}

// GL SampleTranslucentShadowCascade. The tile-local lookup, guard band and
// filter footprint are formed in depth-atlas UV exactly as GL forms them in
// its moment target, then mapped into the moment atlas, where the clamp also
// keeps every bilinear footprint inside this light's moment tile.
vec3 SampleTranslucentShadowCascade(vec4 shadowCoord, vec4 atlasRect) {
    vec2 localUv;
    float depth;
    if (!ProjectShadowCoord(shadowCoord, localUv, depth)) {
        return vec3(1.0);
    }
    if (localUv.x <= 0.0 || localUv.x >= 1.0
            || localUv.y <= 0.0 || localUv.y >= 1.0) {
        return vec3(1.0);
    }
    if (depth <= 0.0 || depth >= 1.0) {
        return vec3(1.0);
    }

    vec2 uv = mix(atlasRect.xy, atlasRect.zw, localUv);
    vec2 rectMin = min(atlasRect.xy, atlasRect.zw);
    vec2 rectMax = max(atlasRect.xy, atlasRect.zw);
    float guardRadius = ShadowDebugModeIs(kShadowDebugPCFOff)
        ? 0.5 : max(0.5, shadow.pcssParams.z + 0.75);
    vec2 guardBand = abs(shadow.texelSize.xy) * guardRadius;
    vec2 clampMin = min(rectMin + guardBand, rectMax - guardBand);
    vec2 clampMax = rectMax - guardBand;
    uv = clamp(uv, clampMin, clampMax);

    float scale = shadow.momentAtlas.x;
    vec2 bias = shadow.momentAtlas.yz;
    vec2 halfTexel = vec2(0.5 * shadow.momentAtlas.w);
    vec2 momentMin = max(clampMin * scale + bias, rectMin * scale + bias + halfTexel);
    vec2 momentMax = min(clampMax * scale + bias, rectMax * scale + bias - halfTexel);
    momentMin = min(momentMin, momentMax);
    vec2 momentUv = clamp(uv * scale + bias, momentMin, momentMax);

    float filterRadius = ShadowDebugModeIs(kShadowDebugPCFOff)
        ? 0.0 : shadow.momentParams.w;
    vec2 tap = filterRadius > 0.0
        ? abs(shadow.texelSize.xy) * max(filterRadius, 0.5) * scale : vec2(0.0);
    return vec3(
        ResolveTranslucentShadowMoments(SampleFilteredMoments(shadowMomentMapR,
            momentUv, momentMin, momentMax, tap), depth, shadow.momentParams),
        ResolveTranslucentShadowMoments(SampleFilteredMoments(shadowMomentMapG,
            momentUv, momentMin, momentMax, tap), depth, shadow.momentParams),
        ResolveTranslucentShadowMoments(SampleFilteredMoments(shadowMomentMapB,
            momentUv, momentMin, momentMax, tap), depth, shadow.momentParams));
}

vec3 SampleTranslucentCascadeByIndex(int cascadeIndex) {
    return ApplyTranslucentShadowFade(SampleTranslucentShadowCascade(ShadowCoordByIndex(cascadeIndex),
        AtlasRectByIndex(cascadeIndex)));
}

// GL SampleTranslucentShadow: the opaque cascade selection and split-band
// blend, applied to the colored transmittance.
vec3 SampleTranslucentShadow() {
    if (shadow.momentAtlas.x <= 0.0) {
        return vec3(1.0);
    }
    int cascadeIndex = SelectShadowCascade(vViewDepth);
    int wholeLight = WholeLightCascade();
    if (wholeLight > 0 && cascadeIndex >= wholeLight) {
        float held = WholeLightHeld(wholeLight);
        if (held >= 1.0) {
            return SampleTranslucentCascadeByIndex(wholeLight - 1);
        }
        vec3 whole = SampleTranslucentCascadeByIndex(wholeLight);
        if (held <= 0.0) {
            return whole;
        }
        return mix(whole, SampleTranslucentCascadeByIndex(wholeLight - 1), held);
    }
    vec3 transmittance = SampleTranslucentCascadeByIndex(cascadeIndex);
    int lastInteriorIndex = ShadowCascadeCount() - 2;
    float cascadeBlend = shadow.biasParams.z;
    if (cascadeIndex > lastInteriorIndex || cascadeBlend <= 0.0
            || cascadeIndex + 1 == wholeLight) {
        return transmittance;
    }

    float previousSplit = cascadeIndex == 0 ? 0.0
        : CascadeComponent(shadow.splitDepths, cascadeIndex - 1);
    float currentSplit = CascadeComponent(shadow.splitDepths, cascadeIndex);
    float blendWidth = max(1.0,
        (currentSplit - previousSplit) * cascadeBlend);
    float blendStart = currentSplit - blendWidth;
    if (vViewDepth <= blendStart) {
        return transmittance;
    }
    float blend = clamp((vViewDepth - blendStart) / blendWidth, 0.0, 1.0);
    return mix(transmittance, SampleTranslucentCascadeByIndex(cascadeIndex + 1), blend);
}

vec4 CascadeDebugColor(int cascadeIndex) {
    if (cascadeIndex <= 0) {
        return vec4(1.0, 0.2, 0.2, 1.0);
    }
    if (cascadeIndex == 1) {
        return vec4(0.2, 1.0, 0.2, 1.0);
    }
    if (cascadeIndex == 2) {
        return vec4(0.2, 0.5, 1.0, 1.0);
    }
    return vec4(1.0, 0.85, 0.2, 1.0);
}

vec4 ShadowCoordWDebugOutput(vec4 shadowCoord) {
    if (isnan(shadowCoord.w)) {
        return vec4(1.0, 0.0, 1.0, 1.0);
    }
    float absW = abs(shadowCoord.w);
    float danger = 1.0 - clamp(absW / 0.25, 0.0, 1.0);
    float intensity = 0.3 + 0.7 * clamp(absW / 4.0, 0.0, 1.0);
    vec3 signColor = (shadowCoord.w < 0.0)
        ? vec3(1.0, 0.2, 0.2) : vec3(0.2, 0.6, 1.0);
    vec3 color = mix(signColor, vec3(1.0, 1.0, 0.0), danger);
    return vec4(color * intensity, 1.0);
}

vec4 ShadowCompareDeltaDebugOutput(int cascadeIndex) {
    vec2 localUv;
    float depth;
    if (!ProjectShadowCoord(ShadowCoordByIndex(cascadeIndex), localUv,
            depth)) {
        return vec4(1.0, 0.0, 1.0, 1.0);
    }
    if (localUv.x <= 0.0 || localUv.x >= 1.0
            || localUv.y <= 0.0 || localUv.y >= 1.0
            || depth <= 0.0 || depth >= 1.0) {
        return vec4(1.0, 1.0, 0.0, 1.0);
    }

    vec4 atlasRect = AtlasRectByIndex(cascadeIndex);
    vec2 atlasUv = mix(atlasRect.xy, atlasRect.zw, localUv);
    float storedDepth = RawShadowDepth(atlasUv);
    float delta = depth - ShadowReceiverBias(cascadeIndex) - storedDepth;
    float magnitude = clamp(abs(delta) * 64.0, 0.0, 1.0);
    vec3 litColor = vec3(0.1, 0.35, 1.0);
    vec3 shadowColor = vec3(1.0, 0.16, 0.08);
    vec3 nearColor = vec3(0.0, 1.0, 0.22);
    vec3 signColor = (delta > 0.0) ? shadowColor : litColor;
    return vec4(mix(nearColor, signColor, magnitude), 1.0);
}

// Vulkan admits shadow maps per light rather than per receiver surface, so a
// receiver that reached this shader is always eligible and the reason the CPU
// uploads is 0. The ladder is kept whole so the two backends read alike if a
// per-surface reason ever appears.
vec4 ShadowReceiverDebugOutput() {
    float reason = floor(shadow.debugParams.y + 0.5);
    if (ShadowDebugModeIs(kShadowDebugReceiverEligibility)) {
        if (reason < 0.5) {
            return vec4(0.0, 0.95, 0.18, 1.0);
        }
        if (reason < 1.5) {
            return vec4(0.0, 0.85, 1.0, 1.0);
        }
        return vec4(1.0, 0.18, 0.08, 1.0);
    }

    if (reason < 0.5) {
        return vec4(0.0, 0.85, 0.16, 1.0);
    }
    if (reason < 1.5) {
        return vec4(0.0, 0.82, 1.0, 1.0);
    }
    if (reason < 2.5) {
        return vec4(1.0, 0.08, 0.08, 1.0);
    }
    if (reason < 3.5) {
        return vec4(0.95, 0.12, 1.0, 1.0);
    }
    if (reason < 4.5) {
        return vec4(1.0, 0.86, 0.08, 1.0);
    }
    return vec4(1.0, 0.45, 0.0, 1.0);
}

vec4 ShadowDebugOutput() {
    if (ShadowReceiverDebugMode()) {
        return ShadowReceiverDebugOutput();
    }

    int cascadeIndex = gShadowCascadeIndex;
    vec2 localUv;
    float depth;
    bool validCoord = ProjectShadowCoord(ShadowCoordByIndex(cascadeIndex),
        localUv, depth);

    if (shadow.debugParams.x < kShadowDebugCascadeIndex + 0.5) {
        if (shadow.debugParams.x < kShadowDebugAtlas + 0.5) {
            if (!validCoord) {
                return vec4(1.0, 0.0, 1.0, 1.0);
            }
            vec4 atlasRect = AtlasRectByIndex(cascadeIndex);
            vec2 atlasUv = mix(atlasRect.xy, atlasRect.zw, localUv);
            return vec4(atlasUv, RawShadowDepth(atlasUv), 1.0);
        }
        vec4 cascadeColor = CascadeDebugColor(cascadeIndex);
        if (gShadowCascadeBlend > 0.0) {
            int nextCascadeIndex =
                (cascadeIndex + 1 < ShadowCascadeCount())
                    ? (cascadeIndex + 1) : (ShadowCascadeCount() - 1);
            cascadeColor.rgb = mix(cascadeColor.rgb,
                CascadeDebugColor(nextCascadeIndex).rgb,
                gShadowCascadeBlend);
        }
        return cascadeColor;
    }

    if (shadow.debugParams.x < kShadowDebugProjectedUV + 0.5) {
        if (!validCoord) {
            return vec4(1.0, 0.0, 1.0, 1.0);
        }
        return vec4(localUv, 1.0 - localUv.x, 1.0);
    }

    if (shadow.debugParams.x < kShadowDebugProjectedDepth + 0.5) {
        if (!validCoord) {
            return vec4(1.0, 0.0, 1.0, 1.0);
        }
        return vec4(vec3(depth), 1.0);
    }

    if (shadow.debugParams.x < kShadowDebugProjectedW + 0.5) {
        return ShadowCoordWDebugOutput(ShadowCoordByIndex(cascadeIndex));
    }

    if (ShadowDebugModeIs(kShadowDebugCompareDelta)) {
        return ShadowCompareDeltaDebugOutput(cascadeIndex);
    }

    if (shadow.debugParams.x > kShadowDebugInvalidMask + 0.5
            && shadow.debugParams.x < kShadowDebugBiasHeatmap + 0.5) {
        if (!validCoord) {
            return vec4(1.0, 0.0, 1.0, 1.0);
        }
        float bias = ShadowReceiverBias(cascadeIndex);
        float heat = clamp(bias * 400.0, 0.0, 1.0);
        return vec4(heat, 1.0 - abs(heat - 0.5) * 2.0, 1.0 - heat, 1.0);
    }

    vec3 invalidColor = vec3(0.0);
    if (gShadowDebugState > 1.5) {
        invalidColor = vec3(1.0, 0.0, 1.0);
    } else if (gShadowDebugState > 0.5) {
        invalidColor = vec3(1.0, 0.0, 0.0);
    } else if (!validCoord) {
        invalidColor = vec3(1.0, 0.0, 1.0);
    } else if (localUv.x <= 0.0 || localUv.x >= 1.0
            || localUv.y <= 0.0 || localUv.y >= 1.0
            || depth <= 0.0 || depth >= 1.0) {
        invalidColor = vec3(1.0, 1.0, 0.0);
    }
    return vec4(invalidColor, 1.0);
}

// ---------------------------------------------------------------------------
// Cel banding, from glprogs/material_interaction.fs and the shadow interaction
// programs. inter.celParams is ( bandsEnabled, bandCount, hardSpecular,
// softness ); R_CelQuantizeUnitValue is the CPU copy of the ladder.
// ---------------------------------------------------------------------------

float CelSteps() {
    return max(inter.celParams.y - 1.0, 1.0);
}

// Places a 0..1 value on the band ladder; softness widens every boundary into
// a smoothstep centred where the hard step would land.
float CelLadder(float value) {
    float steps = CelSteps();
    float scaled = value * steps;

    float softness = clamp(inter.celParams.w, 0.0, 1.0);
    if (softness <= 0.0) {
        return floor(scaled + 0.5) / steps;
    }

    float lower = floor(scaled);
    float halfWidth = softness * 0.5;
    float blend = smoothstep(0.5 - halfWidth, 0.5 + halfWidth, scaled - lower);

    return (lower + blend) / steps;
}

// Quantizes a light contribution without shifting its hue: the brightest
// channel picks the band. Black and overbright pass through untouched.
vec3 CelQuantizeLight(vec3 light) {
    if (inter.celParams.x <= 0.5) {
        return light;
    }

    float peak = max(max(light.r, light.g), light.b);
    if (peak <= 0.0 || peak >= 1.0) {
        return light;
    }

    return light * (CelLadder(peak) / peak);
}

// Collapses the specular falloff into flat plateaus on the same ladder.
float CelSpecularTerm(float term) {
    if (inter.celParams.x <= 0.5 || inter.celParams.z <= 0.5) {
        return term;
    }

    return CelLadder(clamp(term, 0.0, 1.0));
}

#ifdef VK_HDR_DOMAIN_MRT
layout(location = 1) out vec4 outPBRColor;
#define main HDRMaterialMain
#endif

void main() {
    PBRParallaxBegin(pc.d.x > 0.5);
    if (shadow.pcssParams.w > 0.5) {
        gShadowDepthGradients.x = abs(dFdx(vShadowCoord0.z)) + abs(dFdy(vShadowCoord0.z));
        if (shadow.biasParams.w > 1.5) {
            gShadowDepthGradients.y = abs(dFdx(vShadowCoord1.z)) + abs(dFdy(vShadowCoord1.z));
            if (shadow.biasParams.w > 2.5) {
                gShadowDepthGradients.z = abs(dFdx(vShadowCoord2.z)) + abs(dFdy(vShadowCoord2.z));
                if (shadow.biasParams.w > 3.5) {
                    gShadowDepthGradients.w = abs(dFdx(vShadowCoord3.z)) + abs(dFdy(vShadowCoord3.z));
                }
            }
        }
    }

    if (pc.d.x > 2.5) {
        // Emission is drawn once per surface in the ambient walk. An ordered
        // transparent draw still owes the frame its coverage, so it composites
        // black through the authored alpha instead of contributing nothing.
        outColor = vec4(0.0, 0.0, 0.0, PBRTransparentAlpha(vDiffuseTexCoord));
        return;
    }
    if (pc.d.x > 1.5) {
        outColor = vec4(0.0, 1.0, 0.0, PBRTransparentAlpha(vDiffuseTexCoord));
        return;
    }

    vec2 bumpTexCoord = vBumpTexCoord;
    vec2 diffuseTexCoord = vDiffuseTexCoord;
    vec2 specularTexCoord = vSpecularTexCoord;
    if (pc.d.x > 0.5) {
        vec3 localNormal = PBRDirectNormal(bumpTexCoord);
        // EvaluatePBRDirect builds its radiance from these two samples, so
        // where they are black the result is black whatever the shadow says:
        // outside the projected image and past the falloff the filter, most
        // of this shader's cost, has nothing to resolve.
        vec3 reach = textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb
            * textureProj(lightProjectionMap, vLightProjectionTexCoord).rgb;
        bool lit = max(reach.r, max(reach.g, reach.b)) > 0.0 || ShadowVisualDebugMode();
        float shadowFactor = 1.0;
        if (lit) {
            shadowFactor = SampleShadowFactor();
        }
        vec3 packed = EvaluatePBRDirect(localNormal,
            diffuseTexCoord, specularTexCoord, shadowFactor);
        // Sample first: the views describe the cascade the lit path chose.
        if (ShadowVisualDebugMode()) {
            outColor = ShadowDebugOutput();
            return;
        }
        // Direct radiance is linear in the light color, so the colored
        // translucent transmittance can filter the evaluated result.
        if (lit) {
            packed *= SampleTranslucentShadow();
        }
        outColor = vec4(packed, PBRTransparentAlpha(diffuseTexCoord));
        return;
    }

    // Classic additive interaction (ONE + ONE, zero alpha): keep implicit-LOD
    // RetailTexture calls in uniform control flow for maximum TMU throughput
    // and low register pressure across SampleShadowFactor, then skip
    // translucent shadow lookups, specular ALU, and HDR framebuffer blends
    // whenever the fragment receives zero light.
    bool debugView = ShadowVisualDebugMode();
    if (pc.c.z > 0.5) {
        vec2 offset = RetailParallaxOffset();
        bumpTexCoord += offset;
        diffuseTexCoord += offset;
        specularTexCoord += offset;
    }

    vec4 bumpSample = RetailTexture(bumpMap, bumpTexCoord, gPBRBumpDx, gPBRBumpDy);
    vec3 localNormal = EnhancedMaterialActive() ? EnhancedLocalNormal(bumpSample)
        : vec3(bumpSample.a, bumpSample.g, bumpSample.b) * 2.0 - 1.0;

    vec3 lightDir = (pc.a.z > 0.5) ? pc.b.xyz : SafeNormalize(vLightVector);
    float ndotl = max(dot(lightDir, localNormal), 0.0);

    vec3 light = vec3(ndotl)
        * textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb
        * textureProj(lightProjectionMap, vLightProjectionTexCoord).rgb;
    // A fragment the light does not reach (outside the projected image, past
    // the falloff, turned away) has no shadow to resolve, and the filter is
    // most of this shader's cost. The debug views still show every fragment.
    bool lit = max(light.r, max(light.g, light.b)) > 0.0;
    if (lit || debugView) {
        light *= SampleShadowFactor();
    }
    if (debugView) {
        outColor = ShadowDebugOutput();
        return;
    }
    lit = max(light.r, max(light.g, light.b)) > 0.0;
    if (lit) {
        light *= SampleTranslucentShadow();
        lit = max(light.r, max(light.g, light.b)) > 0.0;
    }

    vec3 diffuseSample = RetailTexture(diffuseMap, diffuseTexCoord, gPBRAlbedoDx, gPBRAlbedoDy).rgb;
    vec3 specularSample = RetailTexture(specularMap, specularTexCoord, gPBRDataDx, gPBRDataDy).rgb;
    if (!lit) {
        discard;
    }

    vec3 diffuse = diffuseSample * inter.diffuseColor.rgb;
    diffuse = ApplyFlatDiffuseSweep(diffuse, vLightFalloffTexCoord.z);

    vec3 halfAngle = SafeNormalize(vHalfAngleVector);
    float specularTerm;
    if (EnhancedMaterialActive()) {
        // shadow_interaction.fs InteractionSpecular: no legacy doubling.
        specularTerm = CelSpecularTerm(EnhancedSpecularTerm(halfAngle, SafeNormalize(vViewVector), localNormal, specularSample));
    } else {
        float specularDot = clamp(dot(halfAngle, localNormal), 0.0, 1.0);
        // The doubling is inside the term, as interaction.frag and the OpenGL
        // receivers have it: cel banding clamps and steps the same value
        // whether or not the light is shadow mapped.
        specularTerm = texture(specularTableMap, vec2(specularDot, 0.5)).r * 2.0;
        specularTerm = CelSpecularTerm(specularTerm);
    }
    vec3 specular = specularSample * inter.specularColor.rgb * specularTerm;

    light *= RetailParallaxShadow();
    light = CelQuantizeLight(light);
    outColor = vec4((diffuse + specular) * light * vVertexColor, 0.0);
}

#ifdef VK_HDR_DOMAIN_MRT
#undef main
void main() {
    HDRMaterialMain();
    // Both attachments use the same blend state. Preserve source alpha in
    // both outputs for coverage/blending; the primary stores scene alpha.
    bool nativePBR = pc.d.x > 0.5;
    outPBRColor = vec4(nativePBR ? outColor.rgb : vec3(0.0), outColor.a);
    if (nativePBR) outColor.rgb = vec3(0.0);
}
#endif
