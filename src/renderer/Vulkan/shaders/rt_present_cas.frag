#version 460

// openQ4 Clean-Room Zero-VRAM Post-TAAU 5-Tap RCAS Present Shader.
// Runs on the fullscreen RT presentation triangle so temporal TAAU history stays
// unsharpened (zero feedback ringing) while delivering crisp contrast-adaptive
// sharpening to the active target with zero extra intermediate VRAM.

layout(set = 0, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec4 fragColor;

layout(push_constant) uniform GuiPushConstants {
    mat4 mvp;
    vec4 stageColor;
    vec4 texMatrixS;
    vec4 texMatrixT;
    vec4 params; // y = sharpness (0..1), z = linearInput (>0.5)
} pc;

layout(location = 0) out vec4 outColor;

vec3 SafeColor(vec3 c) {
    return mix(clamp(c, vec3(0.0), vec3(65504.0)), vec3(0.0), isnan(c));
}

void main() {
    ivec2 sz = textureSize(texSampler, 0);
    ivec2 maxP = max(sz - ivec2(1), ivec2(0));
    ivec2 p = clamp(ivec2(floor(fragTexCoord * vec2(sz))), ivec2(0), maxP);

    vec4 c4 = texelFetch(texSampler, p, 0);
    vec3 c = SafeColor(c4.rgb);
    float sharp = clamp(pc.params.y, 0.0, 1.0);
    if (sharp <= 0.001 || sz.x <= 2 || sz.y <= 2) {
        outColor = vec4(c, c4.a) * fragColor;
        return;
    }

    vec3 n = SafeColor(texelFetch(texSampler, clamp(p + ivec2( 0, -1), ivec2(0), maxP), 0).rgb);
    vec3 s = SafeColor(texelFetch(texSampler, clamp(p + ivec2( 0,  1), ivec2(0), maxP), 0).rgb);
    vec3 w = SafeColor(texelFetch(texSampler, clamp(p + ivec2(-1,  0), ivec2(0), maxP), 0).rgb);
    vec3 e = SafeColor(texelFetch(texSampler, clamp(p + ivec2( 1,  0), ivec2(0), maxP), 0).rgb);

    vec3 nbMin = min(c, min(min(n, s), min(w, e)));
    vec3 nbMax = max(c, max(max(n, s), max(w, e)));
    vec3 blur = (n + s + w + e) * 0.25;
    vec3 highFreq = c - blur;

    bool linearInput = (pc.params.z > 0.5);
    vec3 span = linearInput
        ? max(sqrt(max(nbMax, vec3(0.0))) - sqrt(max(nbMin, vec3(0.0))), vec3(1e-4))
        : max(nbMax - nbMin, vec3(1e-4));
    vec3 adaptive = clamp(1.0 - span * 0.5, vec3(0.25), vec3(1.0));
    vec3 hiBound = linearInput ? (nbMax * 1.08) : (nbMax * 1.08 + 0.015);
    vec3 recon = clamp(c + highFreq * (sharp * 0.90) * adaptive, max(nbMin * 0.92, vec3(0.0)), hiBound);

    outColor = vec4(SafeColor(recon), c4.a) * fragColor;
}
