#version 460
#extension GL_GOOGLE_include_directive : require
#include "pbr_vertex.glsl"

// openQ4 Vulkan RT-shadowed interaction — vertex stage (RT-03 Hybrid Shadows).
// Identical shading varyings to interaction.vert, plus world-space position
// and geometric normal for exact hardware rayQueryEXT shadow rays in fragment.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec3 inTangent0;
layout(location = 4) in vec3 inTangent1;
layout(location = 5) in vec2 inTexCoord;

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

layout(location = 0) out vec2 vBumpTexCoord;
layout(location = 1) out vec2 vDiffuseTexCoord;
layout(location = 2) out vec2 vSpecularTexCoord;
layout(location = 3) out vec4 vLightFalloffTexCoord;
layout(location = 4) out vec4 vLightProjectionTexCoord;
layout(location = 5) out vec3 vLightVector;
layout(location = 6) out vec3 vHalfAngleVector;
layout(location = 7) out vec3 vVertexColor;
layout(location = 8) out vec3 vViewVector;
layout(location = 9) out vec3 vWorldPos;
layout(location = 10) out vec3 vWorldGeoNormal;

layout(location = 12, component = 1) out vec3 vPBRTangent0;
layout(location = 14, component = 1) out vec3 vPBRTangent1;
layout(location = 15) out vec3 vPBRNormal;

vec3 TangentSpaceVector(vec3 objectVector) {
    return vec3(
        dot(inTangent0, objectVector),
        dot(inTangent1, objectVector),
        dot(inNormal, objectVector));
}

void main() {
    vec4 position = vec4(inPosition, 1.0);
    vec4 texCoord = vec4(inTexCoord, 0.0, 1.0);

    vec3 toLight = inter.localLightOrigin.xyz - position.xyz;
    vec3 toView = inter.localViewOrigin.xyz - position.xyz;

    vLightVector = pc.d.x > 0.5 ? toLight : TangentSpaceVector(toLight);
    vHalfAngleVector = TangentSpaceVector(normalize(toLight) + normalize(toView));
    vViewVector = pc.d.x > 0.5 ? toView : TangentSpaceVector(toView);
    vPBRTangent0 = inTangent0;
    vPBRTangent1 = inTangent1;
    vPBRNormal = inNormal;
    if (pc.d.x > 0.5) {
        PBRVertexFrame(inNormal, inTangent0, inTangent1, vPBRNormal, vPBRTangent0, vPBRTangent1);
    }

    vBumpTexCoord = vec2(dot(texCoord, inter.bumpMatrixS), dot(texCoord, inter.bumpMatrixT));
    vDiffuseTexCoord = vec2(dot(texCoord, inter.diffuseMatrixS), dot(texCoord, inter.diffuseMatrixT));
    vSpecularTexCoord = vec2(dot(texCoord, inter.specularMatrixS), dot(texCoord, inter.specularMatrixT));

    vLightFalloffTexCoord = vec4(dot(position, inter.lightFalloffS), 0.5, position.z, 1.0);
    vLightProjectionTexCoord = vec4(
        dot(position, inter.lightProjectionS),
        dot(position, inter.lightProjectionT),
        0.0,
        dot(position, inter.lightProjectionQ));

    vVertexColor = inColor.rgb * pc.a.x + vec3(pc.a.y);

    vWorldPos = vec3(
        dot(position, rtDraw.modelRow0),
        dot(position, rtDraw.modelRow1),
        dot(position, rtDraw.modelRow2));
    vec3 m0 = rtDraw.modelRow0.xyz;
    vec3 m1 = rtDraw.modelRow1.xyz;
    vec3 m2 = rtDraw.modelRow2.xyz;
    vec3 c0 = cross(m1, m2);
    vec3 c1 = cross(m2, m0);
    vec3 c2 = cross(m0, m1);
    float mDet = dot(m0, c0);
    vec3 worldN = vec3(dot(inNormal, c0), dot(inNormal, c1), dot(inNormal, c2));
    if (mDet < 0.0) {
        worldN = -worldN;
    }
    float wnLen2 = dot(worldN, worldN);
    vWorldGeoNormal = (wnLen2 > 1e-8) ? (worldN * inversesqrt(wnLen2)) : vec3(0.0, 0.0, 1.0);

    gl_Position = pc.mvp * position;
}
