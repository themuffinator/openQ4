#version 450

// Shadowed volumetric lighting (REN-09): lays the scattering target over the
// opaque scene before fog and translucent surfaces, scene * transmittance +
// scattering (blend ONE, SRC_ALPHA). A depth-aware 3x3 filter of the target
// upsamples a half-resolution march and takes its dither out. The OpenGL twin
// is rbVolumetricCompositeSource in src/renderer/draw_volumetric.cpp.
//
// fragUV is OpenGL's texture coordinate of the scene (VK_Post_DrawSceneRect);
// the depth capture and the scattering target both store rows bottom-up.

layout(set = 0, binding = 0) uniform sampler2D uDepth;
layout(set = 1, binding = 0) uniform sampler2D uScatter;

layout(std140, set = 6, binding = 0) uniform VolumetricCompositeBlock {
    vec4 depthRow;      // invProj row 3 scaled so eyeZ = 1 / dot(depthRow, ndc4)
    vec4 rayScale;      // invProj (ip0, ip12, ip5, ip13) for Euclidean distance
    vec4 sceneInfo;     // scene width/height, target width/height
    vec4 params0;       // extinction, scattering, anisotropy, max distance
    vec4 params1;       // x: hasScatter (>0.5), y: totalLimit, z: debug/additive (>0.5), w: divisor
} comp;

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

float ViewZFromDepth(vec2 uv, float d) {
    if (d >= 0.99999) {
        return comp.params0.w;
    }
    float denom = dot(comp.depthRow, vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0));
    if (denom <= 1.0e-6) {
        return comp.params0.w;
    }
    return min(1.0 / denom, comp.params0.w);
}

float ViewZ(vec2 uv) {
    return ViewZFromDepth(uv, textureLod(uDepth, uv, 0.0).r);
}

void main() {
    vec2 pixel = fragUV * comp.sceneInfo.xy;
    vec2 sceneUV = clamp(fragUV, vec2(0.0), vec2(1.0));
    vec2 ndc = sceneUV * 2.0 - 1.0;
    vec2 rayXY = ndc * comp.rayScale.xz + comp.rayScale.yw;
    float rayLen = sqrt(dot(rayXY, rayXY) + 1.0);
    float centerDepth = textureLod(uDepth, sceneUV, 0.0).r;
    bool isSky = centerDepth >= 0.99999;
    float centerZ = ViewZFromDepth(sceneUV, centerDepth);
    float centerDist = min(centerZ * rayLen, comp.params0.w);

    vec3 scatter = vec3(0.0);
    if (comp.params1.x > 0.5) {
        float divisor = comp.params1.w;
        vec2 targetPos = pixel / divisor;
        float halfTexel = 0.5 / divisor;
        vec2 base = floor(targetPos + 0.5 - halfTexel);
        vec3 sum = vec3(0.0);
        float weightSum = 0.0;
        vec3 fallbackSum = vec3(0.0);
        float fallbackWeight = 0.0;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                vec2 texel = clamp(base + vec2(float(x), float(y)), vec2(0.0), comp.sceneInfo.zw - 1.0);
                vec3 sampleScatter = textureLod(uScatter, (texel + 0.5) / comp.sceneInfo.zw, 0.0).rgb;
                float sampleZ = ViewZ(clamp((texel * divisor + 0.5) / comp.sceneInfo.xy,
                    vec2(0.0), vec2(1.0)));
                vec2 offset = texel + halfTexel - targetPos;
                float spatial = exp(-0.5 * dot(offset, offset));
                float range = exp(-abs(sampleZ - centerZ) / (0.03 * centerZ + 2.0));
                float weight = spatial * range;
                sum += sampleScatter * weight;
                weightSum += weight;
                float fgScale = min(1.0, centerZ / max(sampleZ, 1.0));
                fallbackSum += sampleScatter * (spatial * fgScale);
                fallbackWeight += spatial;
            }
        }
        scatter = weightSum > 1.0e-3
            ? (sum / weightSum)
            : (fallbackSum / max(fallbackWeight, 1.0e-5));
        float totalLimit = comp.params1.y;
        if (totalLimit > 0.0) {
            scatter = totalLimit * (vec3(1.0) - exp(-scatter / totalLimit));
        }
    }

    // Preserve pre-authored skybox artwork (d >= 0.99999) from artificial
    // maxDistance dimming while still applying coupled optical-depth extinction
    // wherever foreground shafts cross the sky.
    float transmittance = isSky ? 1.0 : exp(-comp.params0.x * centerDist);
    if (comp.params1.z <= 0.5) {
        // Couple in-scattered optical depth into transmittance so the scene
        // retains similar lighting levels as without volumetrics.
        float scatterLuma = dot(scatter, vec3(0.2126, 0.7152, 0.0722));
        transmittance *= exp(-0.85 * scatterLuma);
    }
    outColor = vec4(scatter, comp.params1.z > 0.5 ? 0.0 : transmittance);
}
