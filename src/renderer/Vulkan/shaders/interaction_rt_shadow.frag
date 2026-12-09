#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

#define RT_SCENE_SET 7
#include "rt_common.glsl"
#include "../../PBRMath.h"

// openQ4 Vulkan RT-shadowed interaction — fragment stage (RT-03 Hybrid Shadows).
// Preserves 100% of Quake 4's classic & PBR interaction shading while replacing
// shadow maps/stencil volumes with hardware rayQueryEXT visibility rays that
// honor projection, falloff, shadow masks, noSelfShadow, view weapon exclusion,
// and alpha-tested perforated casters.

layout(set = 0, binding = 0) uniform sampler2D specularTableMap;
layout(set = 1, binding = 0) uniform sampler2D bumpMap;
layout(set = 2, binding = 0) uniform sampler2D lightFalloffMap;
layout(set = 3, binding = 0) uniform sampler2D lightProjectionMap;
layout(set = 4, binding = 0) uniform sampler2D diffuseMap;
layout(set = 5, binding = 0) uniform sampler2D specularMap;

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
    vec4 celParams;
} inter;

layout(set = 7, binding = 12, std140) uniform RTShadowDrawBlock {
    vec4  modelRow0;
    vec4  modelRow1;
    vec4  modelRow2;
    vec4  lightOriginRadius; // xyz = world light origin (or parallel dir), w = soft-shadow radius
    uvec4 shadowFlags;       // x = excludeEntityId (0xFFFF=none), y = rayMask, z = 1 parallel | 2 box clip, w = softTaps
    vec4  shadowBias;        // x = normalBias, y = minT, z = maxDist, w = debugMode
    vec4  lightProjS;        // the light's box (s, t, falloff in [0, 1]) when z & 2:
    vec4  lightProjT;        // casters outside it do not shadow, as in classic
    vec4  lightProjF;
} rtDraw;

layout(location = 0) in vec2 vBumpTexCoord;
layout(location = 1) in vec2 vDiffuseTexCoord;
layout(location = 2) in vec2 vSpecularTexCoord;
layout(location = 3) in vec4 vLightFalloffTexCoord;
layout(location = 4) in vec4 vLightProjectionTexCoord;
layout(location = 5) in vec3 vLightVector;
layout(location = 6) in vec3 vHalfAngleVector;
layout(location = 7) in vec3 vVertexColor;
layout(location = 8) in vec3 vViewVector;
layout(location = 9) in vec3 vWorldPos;
layout(location = 10) in vec3 vWorldGeoNormal;

layout(location = 12, component = 1) in vec3 vPBRTangent0;
layout(location = 14, component = 1) in vec3 vPBRTangent1;
layout(location = 15) in vec3 vPBRNormal;

layout(location = 0) out vec4 outColor;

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
#include "pbr_environment.glsl"
#include "pbr_debug.glsl"

float CelSteps() { return max(inter.celParams.y - 1.0, 1.0); }
float CelLadder(float value) {
    float steps = CelSteps();
    float scaled = value * steps;
    float softness = clamp(inter.celParams.w, 0.0, 1.0);
    if (softness <= 0.0) return floor(scaled + 0.5) / steps;
    float lower = floor(scaled);
    float halfWidth = softness * 0.5;
    float blend = smoothstep(0.5 - halfWidth, 0.5 + halfWidth, scaled - lower);
    return (lower + blend) / steps;
}
vec3 CelQuantizeLight(vec3 light) {
    if (inter.celParams.x <= 0.5) return light;
    float peak = max(max(light.r, light.g), light.b);
    if (peak <= 0.0 || peak >= 1.0) return light;
    return light * (CelLadder(peak) / peak);
}
float CelSpecularTerm(float term) {
    if (inter.celParams.x <= 0.5 || inter.celParams.z <= 0.5) return term;
    return CelLadder(clamp(term, 0.0, 1.0));
}

float EvaluateRTShadow() {
    vec3 geoN = SafeNormalize(vWorldGeoNormal);
    // OpenQ4 uses a negative-height Vulkan viewport with CW front winding
    // (gl_FrontFacing is false on front faces); orient geometric normal toward camera.
    if (dot(geoN, rtParams.cameraOrigin.xyz - vWorldPos) < 0.0) {
        geoN = -geoN;
    }
    vec3 origin = vWorldPos + geoN * rtDraw.shadowBias.x;
    uint excludeEnt = rtDraw.shadowFlags.x;
    uint rayMask = rtDraw.shadowFlags.y;
    bool parallel = (rtDraw.shadowFlags.z & 1u) != 0u;
    bool boxClip = (rtDraw.shadowFlags.z & 2u) != 0u;
    uint taps = max(1u, min(rtDraw.shadowFlags.w, 4u));
    float softRadius = rtDraw.lightOriginRadius.w * rtParams.calibration.w;

    vec3 baseToLight;
    float baseDist;
    if (parallel) {
        baseToLight = SafeNormalize(rtDraw.lightOriginRadius.xyz);
        baseDist = rtDraw.shadowBias.z;
    } else {
        vec3 delta = rtDraw.lightOriginRadius.xyz - origin;
        baseDist = length(delta);
        if (baseDist <= rtDraw.shadowBias.y + 0.1) {
            return 1.0;
        }
        baseToLight = delta / baseDist;
    }
    // Geometric backface early-reject: avoids tracing shadow rays when the surface
    // faces strongly away from the light (generous threshold preserves grazing normal maps).
    if (dot(geoN, baseToLight) <= -0.25) {
        return 0.0;
    }

    // Single RT_TraceShadowVisibility call site keeps SPIR-V/driver inlining
    // compact (avoiding dual-inlined ray-query register pressure and compile stalls).
    bool isSoft = (softRadius > 0.01 && taps > 1u);
    uint loopTaps = isSoft ? taps : 1u;
    vec3 lightT = vec3(0.0);
    vec3 lightB = vec3(0.0);
    float baseAngle = 0.0;
    if (isSoft) {
        RT_BuildOrthonormalBasis(baseToLight, lightT, lightB);
        uint rng = RT_InitRng(uvec2(gl_FragCoord.xy), rtParams.viewportInfo.z, excludeEnt + 17u);
        baseAngle = RT_Rand(rng) * 2.0 * RT_PI;
    }
    float sumVis = 0.0;
    for (uint i = 0u; i < loopTaps; ++i) {
        vec3 dir = baseToLight;
        float tMax = parallel ? baseDist : max(rtDraw.shadowBias.y, baseDist - 0.5);
        if (isSoft) {
            float r = sqrt((float(i) + 0.5) / float(loopTaps)) * softRadius;
            float theta = baseAngle + float(i) * 2.39996323;
            vec3 offset = (lightT * cos(theta) + lightB * sin(theta)) * r;
            if (parallel) {
                dir = SafeNormalize(baseToLight + offset * 0.002);
                tMax = baseDist;
            } else {
                vec3 sampleDelta = (rtDraw.lightOriginRadius.xyz + offset) - origin;
                float d = length(sampleDelta);
                dir = sampleDelta / max(d, 1e-4);
                tMax = max(rtDraw.shadowBias.y, d - 0.5);
            }
        }
        if (boxClip) {
            tMax = RT_LightVolumeShadowTMax(rtDraw.lightProjS, rtDraw.lightProjT, rtDraw.lightProjF, origin, dir, tMax);
        }
        sumVis += RT_TraceShadowVisibility(origin, dir, rtDraw.shadowBias.y, tMax, excludeEnt, rayMask);
    }
    return isSoft ? (sumVis / float(loopTaps)) : sumVis;
}

void main() {
    PBRParallaxBegin(pc.d.x > 0.5);
    if (pc.d.x > 4.5) {
        outColor = vec4(EvaluatePBRDebug(), PBRTransparentAlpha(vDiffuseTexCoord));
        return;
    }
    if (pc.d.x > 3.5) {
        outColor = vec4(EvaluatePBREnvironment(), PBRTransparentAlpha(vDiffuseTexCoord));
        return;
    }
    vec2 bumpTexCoord = vBumpTexCoord;
    vec2 diffuseTexCoord = vDiffuseTexCoord;
    vec2 specularTexCoord = vSpecularTexCoord;
    if (pc.d.x > 2.5) {
        outColor = vec4(0.0, 0.0, 0.0, PBRTransparentAlpha(diffuseTexCoord));
        return;
    }
    if (pc.d.x > 1.5) {
        outColor = vec4(0.0, 1.0, 0.0, PBRTransparentAlpha(diffuseTexCoord));
        return;
    }
    if (pc.c.z > 0.5) {
        vec2 offset = RetailParallaxOffset();
        bumpTexCoord += offset;
        diffuseTexCoord += offset;
        specularTexCoord += offset;
    }

    if (vLightProjectionTexCoord.w <= 0.0) {
        outColor = vec4(0.0, 0.0, 0.0, PBRTransparentAlpha(diffuseTexCoord));
        return;
    }
    vec3 falloffProj = textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb
                     * textureProj(lightProjectionMap, vLightProjectionTexCoord).rgb;
    if (max(falloffProj.r, max(falloffProj.g, falloffProj.b)) <= 1e-4) {
        outColor = vec4(0.0, 0.0, 0.0, PBRTransparentAlpha(diffuseTexCoord));
        return;
    }

    vec4 bumpSample = RetailTexture(bumpMap, bumpTexCoord, gPBRBumpDx, gPBRBumpDy);
    if (pc.d.x > 0.5) {
        vec3 localNormal = PBRDirectNormal(bumpTexCoord);
        float shadowFactor = EvaluateRTShadow();
        outColor = vec4(EvaluatePBRDirect(localNormal,
            diffuseTexCoord, specularTexCoord, shadowFactor),
            PBRTransparentAlpha(diffuseTexCoord));
        return;
    }
    vec3 localNormal = EnhancedMaterialActive() ? EnhancedLocalNormal(bumpSample)
        : vec3(bumpSample.a, bumpSample.g, bumpSample.b) * 2.0 - 1.0;

    vec3 lightDir = (pc.a.z > 0.5) ? pc.b.xyz : SafeNormalize(vLightVector);
    float ndotl = max(dot(lightDir, localNormal), 0.0);
    if (ndotl <= 1e-4) {
        outColor = vec4(0.0);
        return;
    }

    float shadowFactor = EvaluateRTShadow();
    if (rtDraw.shadowBias.w > 0.5 && rtDraw.shadowBias.w < 1.5) {
        outColor = vec4(vec3(shadowFactor) * falloffProj, 0.0);
        return;
    }

    vec3 light = vec3(ndotl) * falloffProj * shadowFactor;

    vec3 diffuse = RetailTexture(diffuseMap, diffuseTexCoord, gPBRAlbedoDx, gPBRAlbedoDy).rgb * inter.diffuseColor.rgb;
    diffuse = ApplyFlatDiffuseSweep(diffuse, vLightFalloffTexCoord.z);

    vec3 halfAngle = SafeNormalize(vHalfAngleVector);
    vec3 specularSample = RetailTexture(specularMap, specularTexCoord, gPBRDataDx, gPBRDataDy).rgb;
    float specularTerm;
    if (EnhancedMaterialActive()) {
        specularTerm = EnhancedSpecularTerm(halfAngle, SafeNormalize(vViewVector), localNormal, specularSample);
    } else {
        float specularDot = clamp(dot(halfAngle, localNormal), 0.0, 1.0);
        specularTerm = texture(specularTableMap, vec2(specularDot, 0.5)).r * 2.0;
    }
    specularTerm = CelSpecularTerm(specularTerm);
    vec3 specular = specularSample * inter.specularColor.rgb * specularTerm;

    light *= RetailParallaxShadow();
    light = CelQuantizeLight(light);
    outColor = vec4((diffuse + specular) * light * vVertexColor, 0.0);
}
