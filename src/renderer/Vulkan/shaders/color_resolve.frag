// Copyright (C) 2026 DarkMatter Productions
#version 450
layout(set = 0, binding = 0) uniform sampler2DMS sourceImage;
layout(location = 0) out vec4 outColor;
void main() {
    // Average stored UNORM8 samples in float and snap halfway ties downward
    // (matching OpenGL glBlitFramebuffer and NVIDIA ROP rounding) before the
    // final UNORM8 store. Leaving exact halfway ties (e.g. 2/4 samples of 255
    // = 127.5) to hardware float->UNORM8 conversion lets Intel (128) and NVIDIA
    // (127) disagree by 1 ULP, which flips SMAA's local-contrast adaptation
    // threshold along multisampled silhouette edges.
    ivec2 texel = ivec2(gl_FragCoord.xy);
    int count = textureSamples(sourceImage);
    vec4 sum = vec4(0.0);
    for (int sampleIndex = 0; sampleIndex < count; ++sampleIndex) {
        sum += texelFetch(sourceImage, texel, sampleIndex);
    }
    vec4 quantized = floor(sum * (255.0 / float(count)) + vec4(0.499));
    outColor = quantized * (1.0 / 255.0);
}
