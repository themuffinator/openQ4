#version 460
#extension GL_GOOGLE_include_directive : require

// openQ4 Vulkan RT G-Buffer — fragment stage (RT-03 / RT-04 / RT-08).
// Writes 5 attachments:
//   0: gAlbedoMetal   (RGBA16F) = (linearAlbedo.rgb, metallic)
//   1: gNormalRough   (RGBA16F) = (worldShadingNormal.xyz, roughness)
//   2: gEmissiveFlags (RGBA16F) = (linearEmissive.rgb, entityId)
//   3: gWorldPosFlags (RGBA32F) = (worldPos.xyz, matFlags)
//   4: gMotionGeoN    (RGBA16F) = (motionUV.xy, octEncode(trueGeoNormal).xy)

layout(set = 0, binding = 0) uniform sampler2D diffuseMap;
layout(set = 1, binding = 0) uniform sampler2D bumpMap;
layout(set = 2, binding = 0) uniform sampler2D specularMap;
layout(set = 3, binding = 0) uniform sampler2D emissiveMap;
layout(set = 4, binding = 0) uniform sampler2D blendDiffuseMap;
layout(set = 5, binding = 0) uniform sampler2D blendBumpMap;

layout(push_constant) uniform RTGBufferPush {
    mat4 mvp;
    vec4 a; // x = vertColorMod, y = vertColorAdd, z = alphaTestThreshold (<0 opaque), w = roughness
    vec4 b; // x = metallic, y = entityId (float), z = matFlags (float), w = ior
    vec4 c; // rgb = diffuseColor, w = emissiveEnabled (>0.5)
    vec4 d; // rgb = emissiveColor, w = ormPacked (>0.5)
} pc;

layout(set = 6, binding = 0, std140) uniform RTGBufferBlock {
    vec4 modelRow0;
    vec4 modelRow1;
    vec4 modelRow2;
    vec4 diffuseMatrixS;
    vec4 diffuseMatrixT;
    vec4 bumpMatrixS;
    vec4 bumpMatrixT;
    vec4 specularColor; // rgb = specularColor, w = normalFormat (0=RXGB, 1=XYZ, 2=RG)
    vec4 cameraOrigin;  // xyz = camera world origin for camera-facing normal orientation
    mat4 prevMvp;
    vec4 motionInfo;    // x = hasPrev (>0.5), y = isWeapon (>0.5), z = blendMode, w = layer1NormalFmt
    vec4 jitterNdc;     // xy = sub-pixel Halton NDC jitter (matching vertex stage),
                        // z = TAAU texture LOD bias used by every texture() below, w = 0
} gb;

layout(location = 0) in vec2 vDiffuseUV;
layout(location = 1) in vec2 vBumpUV;
layout(location = 2) in vec3 vWorldPos;
layout(location = 3) in vec3 vWorldNormal;
layout(location = 4) in vec3 vWorldTangent0;
layout(location = 5) in vec3 vWorldTangent1;
layout(location = 6) in vec4 vVertexColor;
layout(location = 7) in vec4 vCurClip;
layout(location = 8) in vec4 vPrevClip;

layout(location = 0) out vec4 outAlbedoMetal;
layout(location = 1) out vec4 outNormalRough;
layout(location = 2) out vec4 outEmissiveFlags;
layout(location = 3) out vec4 outGeoNormalPos;
layout(location = 4) out vec4 outMotionGeoN;

// rt_common.glsl flags needed in G-buffer shading
const uint RT_GBUF_MAT_PBR                     = 1u << 0u;
const uint RT_GBUF_MAT_GLASS                   = 1u << 3u;
const uint RT_GBUF_MAT_WATER                   = 1u << 4u;
const uint RT_GBUF_MAT_SKY                     = 1u << 5u;
const uint RT_GBUF_MAT_MIRROR                  = 1u << 14u;
const uint RT_GBUF_MAT_ALBEDO_LINEAR_TEX       = 1u << 15u;
const uint RT_GBUF_MAT_EMIS_LINEAR_TEX         = 1u << 16u;
const uint RT_GBUF_MAT_BLEND_ALBEDO_LINEAR_TEX = 1u << 17u;

vec3 SafeNorm(vec3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-10 ? v * inversesqrt(l2) : vec3(0.0, 0.0, 1.0);
}

vec2 OctEncode(vec3 n) {
    float invL1 = 1.0 / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    vec2 p = n.xy * invL1;
    if (n.z < 0.0) {
        vec2 s = vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
        p = (1.0 - abs(p.yx)) * s;
    }
    return p;
}

vec3 DecodeBumpSample(vec4 s, float fmt) {
    if (fmt > 1.5) {
        vec2 xy = s.rg * 2.0 - 1.0;
        return SafeNorm(vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy)))));
    }
    if (fmt > 0.5) {
        return SafeNorm(s.rgb * 2.0 - 1.0);
    }
    return SafeNorm(vec3(s.a, s.g, s.b) * 2.0 - 1.0);
}

void main() {
    float mipBias = gb.jitterNdc.z;
    vec4 diffTex = texture(diffuseMap, vDiffuseUV, mipBias);
    if (pc.a.z >= 0.0 && diffTex.a < pc.a.z) {
        discard;
    }

    uint matFlags = uint(max(pc.b.z, 0.0));
    // A sky writes the cleared "no surface" values (every RT pass reads a zero
    // normal as background) and keeps only its depth, which hides what lies
    // behind it as the raster depth fill does.
    if ((matFlags & RT_GBUF_MAT_SKY) != 0u) {
        outAlbedoMetal = vec4(0.0);
        outNormalRough = vec4(0.0);
        outEmissiveFlags = vec4(0.0);
        outGeoNormalPos = vec4(0.0);
        outMotionGeoN = vec4(0.0, 0.0, 2.0, 2.0);
        return;
    }

    // RT-12: Support 2-layer vertex-blended materials (stock SVC_MODULATE/INVERSE_MODULATE
    // and native PBR blendLayer) in a single G-buffer pass via sets 4 & 5.
    // Linearize Layer 0 and Layer 1 independently per their own FMT_SRGBA8 flags before mixing.
    float blendMode = gb.motionInfo.z;
    float layer0Weight = 1.0;
    vec3 diffLin = ((matFlags & RT_GBUF_MAT_ALBEDO_LINEAR_TEX) != 0u)
        ? max(diffTex.rgb, vec3(0.0))
        : pow(max(diffTex.rgb, vec3(0.0)), vec3(2.2));
    if (blendMode > 0.5) {
        float w = clamp(vVertexColor.a, 0.0, 1.0);
        layer0Weight = (blendMode > 1.5) ? (1.0 - w) : w;
        vec3 layer1Rgb = texture(blendDiffuseMap, vDiffuseUV, mipBias).rgb;
        vec3 layer1Lin = ((matFlags & RT_GBUF_MAT_BLEND_ALBEDO_LINEAR_TEX) != 0u)
            ? max(layer1Rgb, vec3(0.0))
            : pow(max(layer1Rgb, vec3(0.0)), vec3(2.2));
        diffLin = mix(layer1Lin, diffLin, layer0Weight);
    }
    vec3 tintLin = pow(max(pc.c.rgb * vVertexColor.rgb, vec3(0.0)), vec3(2.2));
    vec3 albedo = diffLin * tintLin;

    vec3 toCam = gb.cameraOrigin.xyz - vWorldPos;
    vec3 vtxGeoN = SafeNorm(vWorldNormal);
    bool flippedVtxN = false;
    // OpenQ4's negative-height viewport renders front-facing triangles with gl_FrontFacing == false;
    // orient geometric normal toward camera so both single-sided and two-sided surfaces face outward.
    if (dot(vtxGeoN, toCam) < 0.0) {
        vtxGeoN = -vtxGeoN;
        flippedVtxN = true;
    }

    // True flat triangle geometric plane normal via screen-space derivatives (RT-08).
    // Matches the TLAS triangle plane normal used by ray queries, preventing normal-map
    // self-intersection acne and smooth-normal concave-crease leaks. Guard against
    // degenerate sub-pixel / silhouette helper quads by verifying alignment with vtxGeoN.
    vec3 faceCross = cross(dFdx(vWorldPos), dFdy(vWorldPos));
    float faceLen2 = dot(faceCross, faceCross);
    vec3 trueGeoN = vtxGeoN;
    if (faceLen2 > 1e-12) {
        vec3 faceN = faceCross * inversesqrt(faceLen2);
        if (dot(faceN, toCam) < 0.0) {
            faceN = -faceN;
        }
        if (dot(faceN, vtxGeoN) > 0.25) {
            trueGeoN = faceN;
        }
    }

    vec3 shadingN = vtxGeoN;
    if (dot(vWorldTangent0, vWorldTangent0) > 1e-8 && dot(vWorldTangent1, vWorldTangent1) > 1e-8) {
        vec3 orthT = vWorldTangent0 - vtxGeoN * dot(vWorldTangent0, vtxGeoN);
        vec3 orthB = vWorldTangent1 - vtxGeoN * dot(vWorldTangent1, vtxGeoN);
        if (dot(orthT, orthT) > 1e-8 && dot(orthB, orthB) > 1e-8) {
            vec3 T = orthT * inversesqrt(dot(orthT, orthT));
            vec3 B = orthB * inversesqrt(dot(orthB, orthB));
            if (flippedVtxN) {
                B = -B;
            }
            vec3 localN = DecodeBumpSample(texture(bumpMap, vBumpUV, mipBias), gb.specularColor.w);
            if (blendMode > 0.5) {
                vec3 localN1 = DecodeBumpSample(texture(blendBumpMap, vBumpUV, mipBias), gb.motionInfo.w);
                localN = SafeNorm(mix(localN1, localN, layer0Weight));
            }
            shadingN = SafeNorm(T * localN.x + B * localN.y + vtxGeoN * localN.z);
            float ndg = dot(shadingN, trueGeoN);
            if (ndg < 0.05) {
                // Project onto the +0.05 geometric hemisphere plane (safe even if ndg ~ -1).
                shadingN = SafeNorm(shadingN - trueGeoN * (ndg - 0.05));
            }
        }
    }

    float roughness = clamp(pc.a.w, 0.045, 1.0);
    float metallic = clamp(pc.b.x, 0.0, 1.0);
    float pbrAO = 1.0;
    vec4 specSample = texture(specularMap, vDiffuseUV, mipBias);
    if (pc.d.w > 0.5) {
        pbrAO = clamp(specSample.r, 0.0, 1.0);
        roughness = clamp(specSample.g * roughness, 0.045, 1.0);
        metallic = clamp(specSample.b * metallic, 0.0, 1.0);
    } else if ((matFlags & (RT_GBUF_MAT_PBR | RT_GBUF_MAT_GLASS | RT_GBUF_MAT_WATER | RT_GBUF_MAT_MIRROR)) == 0u) {
        float specLum = dot(specSample.rgb * gb.specularColor.rgb, vec3(0.2126, 0.7152, 0.0722));
        roughness = clamp(roughness - specLum * 0.25, 0.12, 0.95);
    }

    vec3 emissive = vec3(0.0);
    if (pc.c.w > 0.5) {
        vec3 rawE = texture(emissiveMap, vDiffuseUV, mipBias).rgb;
        vec3 eTex = ((matFlags & RT_GBUF_MAT_EMIS_LINEAR_TEX) != 0u)
            ? max(rawE, vec3(0.0))
            : pow(max(rawE, vec3(0.0)), vec3(2.2));
        emissive = eTex * pc.d.rgb;
    }

    // Exact screen-space UV motion vector (top-down G-buffer: uv.y=0 at NDC y=+1).
    // Sentinel (1e4, 1e4) marks newly appearing dynamic entities with no prior transform.
    vec2 motionUV = vec2(1e4, 1e4);
    if (gb.motionInfo.x > 0.5 && vCurClip.w > 1e-5 && vPrevClip.w > 1e-5) {
        vec2 curNdc = vCurClip.xy / vCurClip.w;
        vec2 prevNdc = vPrevClip.xy / vPrevClip.w;
        vec2 curUV = vec2(curNdc.x * 0.5 + 0.5, 0.5 - curNdc.y * 0.5);
        vec2 prevUV = vec2(prevNdc.x * 0.5 + 0.5, 0.5 - prevNdc.y * 0.5);
        motionUV = curUV - prevUV;
    }

    outAlbedoMetal = vec4(albedo, metallic);
    outNormalRough = vec4(shadingN, roughness);
    // P1-3: Pack matBits4 (bits 0..3) + entityId16 (bits 4..19) + entityMode (bits 20..21)
    // as an exact 22-bit integer inside RGBA32F outGeoNormalPos.w (eliminates FP16 >2048 corruption!).
    uint packedEnt = uint(max(pc.b.y, 0.0) + 0.5);
    uint entMode = packedEnt & 3u;
    uint entId16 = (packedEnt >> 2u) & 0xFFFFu;
    uint matBits4 = (((matFlags & RT_GBUF_MAT_PBR)    != 0u) ? 1u : 0u)
                  | (((matFlags & RT_GBUF_MAT_GLASS)  != 0u) ? 2u : 0u)
                  | (((matFlags & RT_GBUF_MAT_WATER)  != 0u) ? 4u : 0u)
                  | (((matFlags & RT_GBUF_MAT_MIRROR) != 0u) ? 8u : 0u);
    uint packedMeta = matBits4 | (entId16 << 4u) | (entMode << 20u);
    outEmissiveFlags = vec4(emissive, pbrAO);
    // Exact floating-point world position (preserves view-weapon world coordinates cleanly!) + packedMeta
    outGeoNormalPos = vec4(vWorldPos, float(packedMeta));
    outMotionGeoN = vec4(motionUV, OctEncode(trueGeoN));
}
