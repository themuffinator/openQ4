#version 460
#extension GL_GOOGLE_include_directive : require

// openQ4 Vulkan RT G-Buffer — fragment stage (RT-03 / RT-04).
// Writes 4 RGBA16F attachments:
//   0: gAlbedoMetal    = (linearAlbedo.rgb, metallic)
//   1: gNormalRough    = (worldShadingNormal.xyz, roughness)
//   2: gEmissiveFlags  = (linearEmissive.rgb, packedFlagsAndEntity)
//   3: gGeoNormalDepth = (worldGeoNormal.xyz, linearDistFromCamera)

layout(set = 0, binding = 0) uniform sampler2D diffuseMap;
layout(set = 1, binding = 0) uniform sampler2D bumpMap;
layout(set = 2, binding = 0) uniform sampler2D specularMap;
layout(set = 3, binding = 0) uniform sampler2D emissiveMap;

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
} gb;

layout(location = 0) in vec2 vDiffuseUV;
layout(location = 1) in vec2 vBumpUV;
layout(location = 2) in vec3 vWorldPos;
layout(location = 3) in vec3 vWorldNormal;
layout(location = 4) in vec3 vWorldTangent0;
layout(location = 5) in vec3 vWorldTangent1;
layout(location = 6) in vec3 vVertexColor;

layout(location = 0) out vec4 outAlbedoMetal;
layout(location = 1) out vec4 outNormalRough;
layout(location = 2) out vec4 outEmissiveFlags;
layout(location = 3) out vec4 outGeoNormalPos;

// rt_common.glsl RT_MAT_SKY: a sky the raster draws over the composite.
const uint RT_GBUF_MAT_SKY = 1u << 5u;

vec3 SafeNorm(vec3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-10 ? v * inversesqrt(l2) : vec3(0.0, 0.0, 1.0);
}

void main() {
    vec4 diffTex = texture(diffuseMap, vDiffuseUV);
    if (pc.a.z >= 0.0 && diffTex.a < pc.a.z) {
        discard;
    }

    // A sky writes the cleared "no surface" values (every RT pass reads a zero
    // normal as background) and keeps only its depth, which hides what lies
    // behind it as the raster depth fill does.
    if ((uint(max(pc.b.z, 0.0)) & RT_GBUF_MAT_SKY) != 0u) {
        outAlbedoMetal = vec4(0.0);
        outNormalRough = vec4(0.0);
        outEmissiveFlags = vec4(0.0);
        outGeoNormalPos = vec4(0.0);
        return;
    }

    vec3 albedo = pow(max(diffTex.rgb * pc.c.rgb * vVertexColor, vec3(0.0)), vec3(2.2));

    vec3 geoN = SafeNorm(vWorldNormal);
    // OpenQ4's negative-height viewport renders front-facing triangles with gl_FrontFacing == false;
    // orient geometric normal toward camera so both single-sided and two-sided surfaces face outward.
    if (dot(geoN, gb.cameraOrigin.xyz - vWorldPos) < 0.0) {
        geoN = -geoN;
    }

    vec3 shadingN = geoN;
    if (dot(vWorldTangent0, vWorldTangent0) > 1e-8 && dot(vWorldTangent1, vWorldTangent1) > 1e-8) {
        vec3 orthT = vWorldTangent0 - geoN * dot(vWorldTangent0, geoN);
        vec3 orthB = vWorldTangent1 - geoN * dot(vWorldTangent1, geoN);
        if (dot(orthT, orthT) > 1e-8 && dot(orthB, orthB) > 1e-8) {
            vec3 T = orthT * inversesqrt(dot(orthT, orthT));
            vec3 B = orthB * inversesqrt(dot(orthB, orthB));
            vec4 bumpSample = texture(bumpMap, vBumpUV);
            vec3 localN;
            if (gb.specularColor.w > 1.5) {
                vec2 xy = bumpSample.rg * 2.0 - 1.0;
                localN = SafeNorm(vec3(xy, sqrt(max(0.0, 1.0 - dot(xy, xy)))));
            } else if (gb.specularColor.w > 0.5) {
                localN = SafeNorm(bumpSample.rgb * 2.0 - 1.0);
            } else {
                localN = SafeNorm(vec3(bumpSample.a, bumpSample.g, bumpSample.b) * 2.0 - 1.0);
            }
            shadingN = SafeNorm(T * localN.x + B * localN.y + geoN * localN.z);
            if (dot(shadingN, geoN) < 0.05) {
                shadingN = SafeNorm(mix(geoN, shadingN, 0.5));
            }
        }
    }

    float roughness = clamp(pc.a.w, 0.045, 1.0);
    float metallic = clamp(pc.b.x, 0.0, 1.0);
    vec4 specSample = texture(specularMap, vDiffuseUV);
    if (pc.d.w > 0.5) {
        roughness = clamp(specSample.g * roughness, 0.045, 1.0);
        metallic = clamp(specSample.b * metallic, 0.0, 1.0);
    } else {
        float specLum = dot(specSample.rgb * gb.specularColor.rgb, vec3(0.2126, 0.7152, 0.0722));
        roughness = clamp(roughness - specLum * 0.25, 0.12, 0.95);
    }

    vec3 emissive = vec3(0.0);
    if (pc.c.w > 0.5) {
        vec3 eTex = pow(max(texture(emissiveMap, vDiffuseUV).rgb, vec3(0.0)), vec3(2.2));
        emissive = eTex * pc.d.rgb;
    }

    outAlbedoMetal = vec4(albedo, metallic);
    outNormalRough = vec4(shadingN, roughness);
    // Pack surface entityId in alpha as integer-exact float up to 65535 (or negative for weapon)
    outEmissiveFlags = vec4(emissive, pc.b.y);
    // Exact floating-point world position (preserves view-weapon world coordinates cleanly!) + matFlags
    outGeoNormalPos = vec4(vWorldPos, pc.b.z);
}
