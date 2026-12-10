#version 460
#extension GL_GOOGLE_include_directive : require

// openQ4 Vulkan RT G-Buffer — posed/skinned previous-position vertex stage (RT-08).
// Identical to rt_gbuffer.vert except vertex binding 1 (location 6) supplies each
// vertex's previous-frame model-space position (drawSurf->previousPositionCache),
// producing exact per-pixel motion vectors for animated characters and view weapons.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec3 inTangent0;
layout(location = 4) in vec3 inTangent1;
layout(location = 5) in vec2 inTexCoord;
layout(location = 6) in vec3 inPrevPosition;

layout(push_constant) uniform RTGBufferPush {
    mat4 mvp;
    vec4 a;
    vec4 b;
    vec4 c;
    vec4 d;
} pc;

layout(set = 6, binding = 0, std140) uniform RTGBufferBlock {
    vec4 modelRow0;
    vec4 modelRow1;
    vec4 modelRow2;
    vec4 diffuseMatrixS;
    vec4 diffuseMatrixT;
    vec4 bumpMatrixS;
    vec4 bumpMatrixT;
    vec4 specularColor;
    vec4 cameraOrigin;
    mat4 prevMvp;
    vec4 motionInfo;
    vec4 jitterNdc;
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
    vec4 prevPos = vec4(inPrevPosition, 1.0);
    vec4 st = vec4(inTexCoord, 0.0, 1.0);

    vDiffuseUV = vec2(dot(st, gb.diffuseMatrixS), dot(st, gb.diffuseMatrixT));
    vBumpUV = vec2(dot(st, gb.bumpMatrixS), dot(st, gb.bumpMatrixT));

    vWorldPos = vec3(dot(pos, gb.modelRow0), dot(pos, gb.modelRow1), dot(pos, gb.modelRow2));
    vec3 m0 = gb.modelRow0.xyz;
    vec3 m1 = gb.modelRow1.xyz;
    vec3 m2 = gb.modelRow2.xyz;
    vec3 c0 = cross(m1, m2);
    vec3 c1 = cross(m2, m0);
    vec3 c2 = cross(m0, m1);
    float mDet = dot(m0, c0);
    vec3 worldN = vec3(dot(inNormal, c0), dot(inNormal, c1), dot(inNormal, c2));
    vWorldNormal = (mDet < 0.0) ? -worldN : worldN;
    vWorldTangent0 = vec3(dot(inTangent0, m0), dot(inTangent0, m1), dot(inTangent0, m2));
    vWorldTangent1 = vec3(dot(inTangent1, m0), dot(inTangent1, m1), dot(inTangent1, m2));
    vVertexColor = vec4(inColor.rgb * pc.a.x + vec3(pc.a.y), inColor.r);

    vCurClip = pc.mvp * pos;
    vPrevClip = gb.prevMvp * prevPos;
    gl_Position = vCurClip;
    gl_Position.xy += gb.jitterNdc.xy * vCurClip.w;
}
