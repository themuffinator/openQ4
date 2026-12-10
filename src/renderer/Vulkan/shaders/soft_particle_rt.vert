#version 460

// openQ4 Vulkan RT-Lit Translucent BSE Smoke/Particle Vertex Shader.
// Preserves exact gui.vert texture-matrix & vertex-color semantics while exporting
// the particle vertex's 3D world position for spatial light-grid, TLAS shadow, and
// world-space irradiance-cache evaluation in soft_particle_rt.frag.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec2 inTexCoord;

layout(push_constant) uniform GuiPushConstants {
    mat4 mvp;
    vec4 stageColor;
    vec4 texMatrixS;
    vec4 texMatrixT;
    vec4 params;
} pc;

layout(std140, set = 6, binding = 0) uniform RTLitParticleBlock {
    vec4 depthInfo;    // xy: depthProjection (P[10], P[14]), z: fade distance (<=0 off), w: linearTarget (>0.5)
    vec4 viewInfo;     // xy: viewport origin (GL window space), zw: 1 / depth texture size
    vec4 framebuffer;  // x: framebuffer height, y: lightStrength, z: shadowEnabled (>0.5), w: unused
    vec4 modelRow0;
    vec4 modelRow1;
    vec4 modelRow2;
} block;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec4 fragColor;
layout(location = 2) out vec3 vWorldPos;

void main() {
    vec4 pos = vec4(inPosition, 1.0);
    gl_Position = pc.mvp * pos;

    vec2 st = inTexCoord;
    if (pc.params.w > 0.5) {
        vec4 stv = vec4(inTexCoord, 0.0, 1.0);
        st = vec2(dot(stv, pc.texMatrixS), dot(stv, pc.texMatrixT));
    }
    fragTexCoord = st;

    vec4 vertexColor = inColor;
    if (pc.params.x < 0.5 || pc.params.x > 2.5) {
        vertexColor = vec4(1.0);
    } else if (pc.params.x > 1.5) {
        vertexColor = vec4(vec3(1.0) - inColor.rgb, inColor.a);
    }
    fragColor = vertexColor * pc.stageColor;

    vWorldPos = vec3(
        dot(pos, block.modelRow0),
        dot(pos, block.modelRow1),
        dot(pos, block.modelRow2));
}
