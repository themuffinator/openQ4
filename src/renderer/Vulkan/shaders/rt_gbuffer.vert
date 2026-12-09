#version 460
#extension GL_GOOGLE_include_directive : require

// openQ4 Vulkan RT G-Buffer — vertex stage (RT-03 Hybrid RTR / RT-04 Path Tracer / RT-08 Motion+GeoN).
// Rasterizes primary visibility for opaque/perforated surfaces into 5 attachments
// using the exact depth buffer, preserving decals, vertex deforms, coplanar
// polygon-offset surfaces, view-weapon depth hack, exact motion vectors, and true geoN.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec3 inTangent0;
layout(location = 4) in vec3 inTangent1;
layout(location = 5) in vec2 inTexCoord;

layout(push_constant) uniform RTGBufferPush {
    mat4 mvp;
    vec4 a; // x = vertColorMod, y = vertColorAdd, z = alphaTestThreshold (<0 opaque), w = roughness
    vec4 b; // x = metallic, y = entityId (float), z = packedMatFlags (float), w = ior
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
    vec4 cameraOrigin;  // xyz = camera world origin
    mat4 prevMvp;       // previous-frame OpenGL projection * prevView * prevModel (RT-08)
    vec4 motionInfo;    // x = hasPrev (>0.5), y = isWeapon (>0.5), zw = reserved
} gb;

layout(location = 0) out vec2 vDiffuseUV;
layout(location = 1) out vec2 vBumpUV;
layout(location = 2) out vec3 vWorldPos;
layout(location = 3) out vec3 vWorldNormal;
layout(location = 4) out vec3 vWorldTangent0;
layout(location = 5) out vec3 vWorldTangent1;
layout(location = 6) out vec4 vVertexColor; // rgb = modulated vertex color, w = raw inColor.r blend weight
layout(location = 7) out vec4 vCurClip;
layout(location = 8) out vec4 vPrevClip;

void main() {
    vec4 pos = vec4(inPosition, 1.0);
    vec4 st = vec4(inTexCoord, 0.0, 1.0);

    vDiffuseUV = vec2(dot(st, gb.diffuseMatrixS), dot(st, gb.diffuseMatrixT));
    vBumpUV = vec2(dot(st, gb.bumpMatrixS), dot(st, gb.bumpMatrixT));

    vWorldPos = vec3(dot(pos, gb.modelRow0), dot(pos, gb.modelRow1), dot(pos, gb.modelRow2));
    vWorldNormal = vec3(dot(inNormal, gb.modelRow0.xyz), dot(inNormal, gb.modelRow1.xyz), dot(inNormal, gb.modelRow2.xyz));
    vWorldTangent0 = vec3(dot(inTangent0, gb.modelRow0.xyz), dot(inTangent0, gb.modelRow1.xyz), dot(inTangent0, gb.modelRow2.xyz));
    vWorldTangent1 = vec3(dot(inTangent1, gb.modelRow0.xyz), dot(inTangent1, gb.modelRow1.xyz), dot(inTangent1, gb.modelRow2.xyz));
    vVertexColor = vec4(inColor.rgb * pc.a.x + vec3(pc.a.y), inColor.r);

    vCurClip = pc.mvp * pos;
    vPrevClip = gb.prevMvp * pos;
    gl_Position = vCurClip;
}
