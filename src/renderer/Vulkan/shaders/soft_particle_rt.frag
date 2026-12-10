#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

// openQ4 Clean-Room 3D World-Space RT-Lit Translucent BSE Smoke/Dust Shader.
// Evaluates exact 3D world-space illumination at each alpha-blended smoke/dust
// particle fragment using:
//   1. Cascaded GPU spatial light grid (rtLightGrid) + id Tech 4 light projection/falloff
//   2. Mild Henyey-Greenstein forward-scattering phase (g = 0.25)
//   3. Hardware TLAS shadow visibility (rayQueryEXT) on the strongest shadowing lights
//   4. Overlapping ambient lights + 262k-entry world-space irradiance cache (rtIrradResolved)
// Preserves exact soft-particle depth fading (when fadeDistance > 0) and leaves
// additive emissive effects (fire, sparks, plasma) on the untouched soft_particle.frag path.

#define RT_SCENE_SET 7
#define RT_FRAGMENT_STAGE 1
#define RT_FRAG_GRID_CACHE 1
#include "framebuffer_coords.glsl"
#include "rt_common.glsl"

layout(set = 0, binding = 0) uniform sampler2D ParticleTexture;
layout(set = 1, binding = 0) uniform sampler2D SceneDepth;

layout(std140, set = 6, binding = 0) uniform RTLitParticleBlock {
    vec4 depthInfo;    // xy: depthProjection (P[10], P[14]), z: fade distance (<=0 off), w: linearTarget (>0.5)
    vec4 viewInfo;     // xy: viewport origin (GL window space), zw: 1 / depth texture size
    vec4 framebuffer;  // x: framebuffer height, y: lightStrength, z: shadowEnabled (>0.5), w: unused
    vec4 modelRow0;
    vec4 modelRow1;
    vec4 modelRow2;
} block;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec4 fragColor;
layout(location = 2) in vec3 vWorldPos;

layout(location = 0) out vec4 outColor;

const float COVERAGE_EPSILON = 0.00001;

float ViewSpaceZFromDepth(float depth) {
    float ndcDepth = depth * 2.0 - 1.0;
    float denom = ndcDepth + block.depthInfo.x;
    if (abs(denom) < 0.00001) {
        denom = (denom < 0.0) ? -0.00001 : 0.00001;
    }
    return (-block.depthInfo.y) / denom;
}

// Normalized Henyey-Greenstein phase (mean = 1.0 over sphere) for realistic backlit smoke glow
float SmokePhaseHG(float cosTheta, float g) {
    float g2 = g * g;
    float denom = max(1.0 + g2 - 2.0 * g * cosTheta, 0.05);
    return (1.0 - g2) / (denom * sqrt(denom));
}

void main() {
    vec4 particle = texture(ParticleTexture, fragTexCoord) * fragColor;
    float particleCoverage = max(particle.a, max(max(particle.r, particle.g), particle.b));
    if (particleCoverage <= COVERAGE_EPSILON) {
        discard;
    }

    // Soft-particle depth fade against prepass depth (identical to soft_particle.frag when enabled)
    float fade = 1.0;
    float fadeDist = block.depthInfo.z;
    if (fadeDist > 0.5) {
        vec2 fragCoordGL = vec2(gl_FragCoord.x, CanonicalWindowY(block.framebuffer.x));
        vec2 depthUv = (fragCoordGL - block.viewInfo.xy) * block.viewInfo.zw;
        if (depthUv.x >= 0.0 && depthUv.y >= 0.0 && depthUv.x <= 1.0 && depthUv.y <= 1.0) {
            float sceneDepth = texture(SceneDepth, depthUv).r;
            float rawDepthSeparation = sceneDepth - gl_FragCoord.z;
            if (sceneDepth < 0.99999 && rawDepthSeparation > 0.0) {
                float sceneViewDepth = abs(ViewSpaceZFromDepth(sceneDepth));
                float particleViewDepth = abs(ViewSpaceZFromDepth(gl_FragCoord.z));
                float separation = max(sceneViewDepth - particleViewDepth, 0.0);
                if (separation <= 0.0001 && rawDepthSeparation > 0.0) {
                    float depthToWorldScale = (2.0 * particleViewDepth * particleViewDepth)
                        / max(abs(block.depthInfo.y), 0.0001);
                    separation = rawDepthSeparation * max(depthToWorldScale, 1.0);
                }
                fade = smoothstep(0.0, max(fadeDist, 1.0), separation);
            }
        }
    }

    if (particle.a * fade <= COVERAGE_EPSILON) {
        discard;
    }

    // 3D World-Space RT Illumination at vWorldPos (zero screen-space background halo bleed!)
    vec3 toCam = rtParams.cameraOrigin.xyz - vWorldPos;
    float camDist = length(toCam);
    vec3 viewDir = (camDist > 1e-4) ? (toCam / camDist) : vec3(0.0, 0.0, 1.0);
    bool traceShadows = (block.framebuffer.z > 0.5);

    vec3 directLit = vec3(0.0);
    uint numDirect = RT_NumDirectLights();
    uint numTotal = RT_NumTotalLights();
    uint shadowRaysUsed = 0u;
    const uint MAX_SMOKE_SHADOW_RAYS = 4u;

    bool useGrid = ((rtParams.counts.w & RT_FLAG_LIGHT_GRID) != 0u);
    uint cellIdx = useGrid ? RT_LightGridCellIndex(vWorldPos) : 0xFFFFFFFFu;
    if (cellIdx != 0xFFFFFFFFu) {
        uint nCell = min(rtLightGrid.cells[cellIdx].header.x & 0xFFFFu, 8u);
        for (uint i = 0u; i < nCell; ++i) {
            uint li = rtLightGrid.cells[cellIdx].lightIdx[i];
            if (li >= numDirect) {
                continue;
            }
            RTLight L = rtLights.lights[li];
            uint lFlags = floatBitsToUint(L.colorFlags.w);
            vec3 lDir;
            float lDist;
            vec3 rad = RT_EvalIdTech4Light(L, vWorldPos, lDir, lDist);
            float radLum = RT_Luma(rad);
            if (radLum <= 1e-3) {
                continue;
            }
            float vis = 1.0;
            if (traceShadows && (lFlags & RT_LIGHT_NO_SHADOWS) == 0u && shadowRaysUsed < MAX_SMOKE_SHADOW_RAYS) {
                float tMax = ((lFlags & RT_LIGHT_PARALLEL) != 0u) ? RT_PARALLEL_SHADOW_TMAX : max(0.5, lDist - 0.8);
                tMax = RT_LightShadowTMax(L, vWorldPos, lDir, tMax);
                vis = RT_TraceShadowVisibilityFast(vWorldPos, lDir, 0.5, tMax, RT_SHADOW_MASK);
                shadowRaysUsed++;
            }
            if (vis > 0.0) {
                // cosTheta = dot(incomingLightDir, toViewer) = dot(-lDir, viewDir)
                // Forward scattering peaks when light is behind the smoke (lDir ~ -viewDir -> cosTheta ~ +1)
                float phase = clamp(SmokePhaseHG(dot(-lDir, viewDir), 0.25), 0.55, 1.75);
                directLit += rad * (vis * phase);
            }
        }
    } else if (numDirect > 0u) {
        uint cap = min(numDirect, 8u);
        for (uint li = 0u; li < cap; ++li) {
            RTLight L = rtLights.lights[li];
            uint lFlags = floatBitsToUint(L.colorFlags.w);
            vec3 lDir;
            float lDist;
            vec3 rad = RT_EvalIdTech4Light(L, vWorldPos, lDir, lDist);
            if (RT_Luma(rad) <= 1e-3) {
                continue;
            }
            float vis = 1.0;
            if (traceShadows && (lFlags & RT_LIGHT_NO_SHADOWS) == 0u && shadowRaysUsed < MAX_SMOKE_SHADOW_RAYS) {
                float tMax = ((lFlags & RT_LIGHT_PARALLEL) != 0u) ? RT_PARALLEL_SHADOW_TMAX : max(0.5, lDist - 0.8);
                tMax = RT_LightShadowTMax(L, vWorldPos, lDir, tMax);
                vis = RT_TraceShadowVisibilityFast(vWorldPos, lDir, 0.5, tMax, RT_SHADOW_MASK);
                shadowRaysUsed++;
            }
            if (vis > 0.0) {
                float phase = clamp(SmokePhaseHG(dot(-lDir, viewDir), 0.25), 0.55, 1.75);
                directLit += rad * (vis * phase);
            }
        }
    }

    // Overlapping map ambient lights
    vec3 ambientLit = vec3(0.0);
    for (uint ai = numDirect; ai < numTotal; ++ai) {
        RTLight L = rtLights.lights[ai];
        vec3 dummyDir;
        float dummyDist;
        vec3 rad = RT_EvalIdTech4Light(L, vWorldPos, dummyDir, dummyDist);
        ambientLit += rad * (0.45 * rtParams.calibration.z);
    }

    // World-space multi-bounce irradiance cache (active in Mode 2 & Mode 1 + r_rtGI 1)
    vec3 indirectLit = vec3(0.0);
    if ((rtParams.counts.w & RT_FLAG_IRRAD_CACHE) != 0u
            && (rtParams.counts.w & (RT_FLAG_PATHTRACE | RT_FLAG_HYBRID_GI)) != 0u) {
        vec3 c0 = vec3(0.0), c1 = vec3(0.0);
        bool h0 = RT_IrradCacheQuery(vWorldPos, viewDir, c0);
        bool h1 = RT_IrradCacheQuery(vWorldPos, vec3(0.0, 0.0, 1.0), c1);
        if (h0 && h1) {
            indirectLit = (c0 + c1) * (0.5 * rtParams.calibration.x * 1.4);
        } else if (h0) {
            indirectLit = c0 * (rtParams.calibration.x * 1.4);
        } else if (h1) {
            indirectLit = c1 * (rtParams.calibration.x * 1.4);
        }
    }

    // Rule-6 calibrated linear illumination modulation:
    // Preserves classic smoke readability while letting shadows darken and colored lights/flashes tint smoke.
    vec3 totalIrrad = RT_SanitizeColor(directLit + ambientLit + indirectLit);
    vec3 lightMod = clamp(vec3(0.16) + totalIrrad * 0.85, vec3(0.16), vec3(2.35));
    float strength = clamp(block.framebuffer.y, 0.0, 1.0);
    vec3 finalMod = mix(vec3(1.0), lightMod, strength);

    bool linearTarget = (block.depthInfo.w > 0.5);
    vec3 linParticle = RT_SRGBToLinear(max(particle.rgb, vec3(0.0)));
    vec3 litLin = RT_SanitizeColor(linParticle * finalMod);
    vec3 outRgb = linearTarget ? litLin : RT_LinearToSRGB(clamp(litLin, vec3(0.0), vec3(4.0)));

    outColor = vec4(outRgb, particle.a * fade);
}
