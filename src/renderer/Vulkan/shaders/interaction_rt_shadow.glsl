// Copyright (C) 2026 DarkMatter Productions
// openQ4 Vulkan RT-shadowed interaction — shared fragment implementation (RT-03 Hybrid Shadows).
// Preserves 100% of Quake 4's classic & PBR (single-layer and 2-layer blend, LDR and linear HDR MRT)
// interaction shading while replacing shadow maps/stencil volumes with hardware rayQueryEXT visibility
// rays honoring projection, falloff, shadow masks, noSelfShadow, view weapon exclusion, and grates.

#define RT_SCENE_SET 7
#define RT_FRAGMENT_STAGE 1
#include "rt_common.glsl"
#include "../../PBRMath.h"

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

#ifdef VK_HDR_DOMAIN_MRT
layout(location = 1) out vec4 outPBRColor;
#define main HDRMaterialMain
#endif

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

float TraceFastBlockerTap(vec3 origin, vec3 baseToLight, float baseDist,
                          vec3 lightT, vec3 lightB, vec2 diskOffset,
                          bool parallel, bool boxClip, uint excludeEnt, uint rayMask,
                          out float outBlockerT) {
    vec3 dir = baseToLight;
    float tMax = parallel ? baseDist : max(rtDraw.shadowBias.y, baseDist - 0.5);
    if (dot(diskOffset, diskOffset) > 1e-6) {
        vec3 offset = lightT * diskOffset.x + lightB * diskOffset.y;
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
    return RT_TraceShadowBlockerFast(origin, dir, rtDraw.shadowBias.y, tMax, excludeEnt, rayMask, outBlockerT);
}

// P3: Hardware TerminateOnFirstHitEXT shadow query for hard shadows & penumbra taps
float TraceFastShadowTap(vec3 origin, vec3 baseToLight, float baseDist,
                         vec3 lightT, vec3 lightB, vec2 diskOffset,
                         bool parallel, bool boxClip, uint excludeEnt, uint rayMask) {
    vec3 dir = baseToLight;
    float tMax = parallel ? baseDist : max(rtDraw.shadowBias.y, baseDist - 0.5);
    if (dot(diskOffset, diskOffset) > 1e-6) {
        vec3 offset = lightT * diskOffset.x + lightB * diskOffset.y;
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
    return RT_TraceShadowTransmittanceFast(origin, dir, rtDraw.shadowBias.y, tMax, excludeEnt, rayMask);
}

float EvaluateRTShadow(vec3 faceCross) {
    vec3 toCam = rtParams.cameraOrigin.xyz - vWorldPos;
    float camDist = length(toCam);
    vec3 V = camDist > 1e-4 ? (toCam / camDist) : vec3(0.0, 0.0, 1.0);
    vec3 geoN = SafeNormalize(vWorldGeoNormal);
    if (dot(geoN, V) < 0.0) {
        geoN = -geoN;
    }
    // P2-6: Derive true flat triangle normal from uniformly computed faceCross & adaptive
    // eye-pullback bias matching rt_gbuffer.frag so curved meshes never suffer shadow acne.
    vec3 trueGeoN = geoN;
    float faceLen2 = dot(faceCross, faceCross);
    if (faceLen2 > 1e-12) {
        vec3 faceN = faceCross * inversesqrt(faceLen2);
        if (dot(faceN, V) < 0.0) {
            faceN = -faceN;
        }
        if (dot(faceN, geoN) > 0.25) {
            trueGeoN = faceN;
        }
    }
    vec3 origin = RT_OffsetRayOrigin(vWorldPos, trueGeoN, V, camDist, rtDraw.shadowBias.x);
    uint excludeEnt = rtDraw.shadowFlags.x;
    uint rayMask = rtDraw.shadowFlags.y;
    bool parallel = (rtDraw.shadowFlags.z & 1u) != 0u;
    bool boxClip = (rtDraw.shadowFlags.z & 2u) != 0u;
    uint taps = max(1u, min(rtDraw.shadowFlags.w, 8u));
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
    if (dot(trueGeoN, baseToLight) <= -0.25) {
        return 0.0;
    }

    // Hard shadow fast path (or angular light radius < 0.23 deg -> sub-pixel penumbra)
    if (softRadius <= 0.01 || taps <= 1u || (!parallel && softRadius < baseDist * 0.004)) {
        return TraceFastShadowTap(origin, baseToLight, baseDist, vec3(0.0), vec3(0.0), vec2(0.0),
            parallel, boxClip, excludeEnt, rayMask);
    }

    vec3 lightT, lightB;
    RT_BuildOrthonormalBasis(baseToLight, lightT, lightB);
    vec4 bn = RT_FetchBlueNoise(uvec2(gl_FragCoord.xy));
    float baseAngle = bn.x * (2.0 * RT_PI);

    // Closest-hit blocker probe on center + rim0; short-circuit rim1 whenever center and
    // rim0 already disagree (guaranteed penumbra -> saves 1 full ray on 50% of penumbra pixels).
    float bCenter = baseDist, bRim0 = baseDist, bRim1 = baseDist;
    float vCenter = TraceFastBlockerTap(origin, baseToLight, baseDist, lightT, lightB, vec2(0.0),
        parallel, boxClip, excludeEnt, rayMask, bCenter);
    vec2 rimDir = vec2(cos(baseAngle), sin(baseAngle)) * (softRadius * 0.72);
    float vRim0;
    if (vCenter <= 0.01) {
        vRim0 = TraceFastShadowTap(origin, baseToLight, baseDist, lightT, lightB, rimDir,
            parallel, boxClip, excludeEnt, rayMask);
    } else {
        vRim0 = TraceFastBlockerTap(origin, baseToLight, baseDist, lightT, lightB, rimDir,
            parallel, boxClip, excludeEnt, rayMask, bRim0);
    }
    bool needRim1 = ((vCenter >= 0.99) == (vRim0 >= 0.99));
    float vRim1 = 0.0;
    if (needRim1) {
        if (vCenter <= 0.01) {
            vRim1 = TraceFastShadowTap(origin, baseToLight, baseDist, lightT, lightB, -rimDir,
                parallel, boxClip, excludeEnt, rayMask);
        } else {
            vRim1 = TraceFastBlockerTap(origin, baseToLight, baseDist, lightT, lightB, -rimDir,
                parallel, boxClip, excludeEnt, rayMask, bRim1);
        }
        if (vCenter >= 0.99 && vRim0 >= 0.99 && vRim1 >= 0.99) {
            return 1.0;
        }
        if (vCenter <= 0.01 && vRim0 <= 0.01 && vRim1 <= 0.01) {
            return 0.0;
        }
    }

    float minBlocker = baseDist;
    if (vCenter < 0.99) minBlocker = min(minBlocker, bCenter);
    if (vRim0 < 0.99)   minBlocker = min(minBlocker, bRim0);
    if (needRim1 && vRim1 < 0.99) minBlocker = min(minBlocker, bRim1);
    float pcssScale = parallel
        ? clamp(minBlocker * 0.008, 0.18, 1.0)
        : clamp((minBlocker / max(baseDist - minBlocker, 1.0)) * 1.35, 0.16, 1.0);
    float penumbraR = softRadius * pcssScale;

    float rimWeight = smoothstep(0.45, 0.85, pcssScale);
    float sumVis = vCenter + (vRim0 + (needRim1 ? vRim1 : 0.0)) * rimWeight;
    float sumW = 1.0 + (needRim1 ? 2.0 : 1.0) * rimWeight;

    const uint PENUMBRA_TAPS = 4u;
    float radJit = bn.y * 0.45;
    for (uint i = 0u; i < PENUMBRA_TAPS; ++i) {
        float r = sqrt((float(i) + 0.35 + radJit) / float(PENUMBRA_TAPS)) * penumbraR;
        float theta = baseAngle + (float(i) + 0.5) * 2.39996323;
        vec2 off = vec2(cos(theta), sin(theta)) * r;
        sumVis += TraceFastShadowTap(origin, baseToLight, baseDist, lightT, lightB, off,
            parallel, boxClip, excludeEnt, rayMask);
        sumW += 1.0;
    }
    return sumVis / sumW;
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

    // Compute quad derivatives strictly in uniform control flow BEFORE any per-fragment
    // early exit or discard (Vulkan/GLSL 460 spec requirement for dFdx/dFdy & texture()).
    vec3 faceCross = cross(dFdx(vWorldPos), dFdy(vWorldPos));
    bool inLightFrustum = (vLightProjectionTexCoord.w > 0.0);
    vec4 safeProjCoord = vec4(vLightProjectionTexCoord.xy, vLightProjectionTexCoord.z, max(vLightProjectionTexCoord.w, 1.0e-5));
    vec3 falloffProj = textureProj(lightFalloffMap, vLightFalloffTexCoord).rgb
                     * textureProj(lightProjectionMap, safeProjCoord).rgb;
    if (!inLightFrustum) {
        falloffProj = vec3(0.0);
    }
    float projPeak = max(falloffProj.r, max(falloffProj.g, falloffProj.b));
    float lightGain = max(max(inter.diffuseColor.r, max(inter.diffuseColor.g, inter.diffuseColor.b)),
                          max(inter.specularColor.r, max(inter.specularColor.g, inter.specularColor.b)));
    float scaledProjPeak = projPeak * max(lightGain, 1.0);
    bool litProj = inLightFrustum && (scaledProjPeak > 0.003);

    if (pc.d.x > 0.5) {
        vec3 localNormal = PBRDirectNormal(bumpTexCoord);
        vec3 objectNormal = SafeNormalize(
            SafeNormalize(vPBRTangent0) * localNormal.x
            + SafeNormalize(vPBRTangent1) * localNormal.y
            + SafeNormalize(vPBRNormal) * localNormal.z);
        float pbrNdotL = (pc.a.z > 0.5) ? 1.0 : max(dot(objectNormal, SafeNormalize(vLightVector)), 0.0);
        bool pbrLit = litProj && pbrNdotL > 1e-4
            && (rtDraw.shadowBias.w > 0.5 || pbrNdotL * scaledProjPeak > 0.0015);
        float shadowFactor = pbrLit ? EvaluateRTShadow(faceCross) : 0.0;
        if (rtDraw.shadowBias.w > 0.5 && rtDraw.shadowBias.w < 1.5) {
            outColor = vec4(PBRDisplayOutput(vec3(shadowFactor) * falloffProj),
                PBRTransparentAlpha(diffuseTexCoord));
            return;
        }
        // Keep EvaluatePBRDirect and PBRTransparentAlpha in uniform control flow for specular-AA dFdx/dFdy
        vec3 pbrCol = EvaluatePBRDirect(localNormal, diffuseTexCoord, specularTexCoord, shadowFactor);
        float pbrAlpha = PBRTransparentAlpha(diffuseTexCoord);
        outColor = vec4(pbrLit ? pbrCol : vec3(0.0), pbrAlpha);
        return;
    }

    vec4 bumpSample = RetailTexture(bumpMap, bumpTexCoord, gPBRBumpDx, gPBRBumpDy);
    vec2 diffDx = gRetailParallaxRay ? gPBRAlbedoDx : dFdx(diffuseTexCoord);
    vec2 diffDy = gRetailParallaxRay ? gPBRAlbedoDy : dFdy(diffuseTexCoord);
    vec2 specDx = gRetailParallaxRay ? gPBRDataDx : dFdx(specularTexCoord);
    vec2 specDy = gRetailParallaxRay ? gPBRDataDy : dFdy(specularTexCoord);

    if (!litProj) {
        discard;
    }
    vec3 localNormal = EnhancedMaterialActive() ? EnhancedLocalNormal(bumpSample)
        : vec3(bumpSample.a, bumpSample.g, bumpSample.b) * 2.0 - 1.0;

    vec3 lightDir = (pc.a.z > 0.5) ? pc.b.xyz : SafeNormalize(vLightVector);
    float ndotl = max(dot(lightDir, localNormal), 0.0);
    if (ndotl <= 1e-4 || (rtDraw.shadowBias.w <= 0.5 && ndotl * scaledProjPeak <= 0.0015)) {
        discard;
    }

    float shadowFactor = EvaluateRTShadow(faceCross);
    if (rtDraw.shadowBias.w > 0.5 && rtDraw.shadowBias.w < 1.5) {
        outColor = vec4(vec3(shadowFactor) * falloffProj, 0.0);
        return;
    }
    if (shadowFactor <= 0.0) {
        discard;
    }

    vec3 light = vec3(ndotl) * falloffProj * shadowFactor;

    vec3 diffuse = textureGrad(diffuseMap, diffuseTexCoord, diffDx, diffDy).rgb * inter.diffuseColor.rgb;
    diffuse = ApplyFlatDiffuseSweep(diffuse, vLightFalloffTexCoord.z);

    vec3 halfAngle = SafeNormalize(vHalfAngleVector);
    vec3 specularSample = textureGrad(specularMap, specularTexCoord, specDx, specDy).rgb;
    float specularTerm;
    if (EnhancedMaterialActive()) {
        specularTerm = EnhancedSpecularTerm(halfAngle, SafeNormalize(vViewVector), localNormal, specularSample);
    } else {
        float specularDot = clamp(dot(halfAngle, localNormal), 0.0, 1.0);
        specularTerm = textureLod(specularTableMap, vec2(specularDot, 0.5), 0.0).r * 2.0;
    }
    specularTerm = CelSpecularTerm(specularTerm);
    vec3 specular = specularSample * inter.specularColor.rgb * specularTerm;

    light *= RetailParallaxShadow();
    light = CelQuantizeLight(light);
    outColor = vec4((diffuse + specular) * light * vVertexColor, 0.0);
}

#ifdef VK_HDR_DOMAIN_MRT
#undef main
void main() {
    HDRMaterialMain();
    bool nativePBR = pc.d.x > 0.5;
    outPBRColor = vec4(nativePBR ? outColor.rgb : vec3(0.0), outColor.a);
    if (nativePBR) outColor.rgb = vec3(0.0);
}
#endif
