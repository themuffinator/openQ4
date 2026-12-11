#version 450

// HDR display output (VK-08): the last pass of a frame presented on an HDR10
// or scRGB swapchain. The frame was composed exactly as for an SDR swapchain,
// HUD and menus included, so everything in it is display-referred SDR. This
// pass places SDR white at the paper-white level and gives the tone-mapped
// scene the range above it:
//
//   - Composition is the finished SDR frame, in image-memory rows.
//   - SceneReference is the main view as the tone map left it (bottom-up
//     rows, like every CopyRender image), black when no tone-mapped view was
//     drawn this frame. Where the composition still shows that pixel, the
//     part of it above the tone curve's knee is expanded towards the display
//     peak; where the HUD, a menu, a fade or an authored post effect changed
//     it, the pixel stays at its SDR level. A scene pixel at or below the
//     knee has a gain of exactly one, so midtones and shadows are the SDR
//     picture.
//
// The gain is one scalar per pixel, applied in linear light: an expanded
// highlight keeps the hue of its SDR rendition and never exceeds the peak.

layout(set = 0, binding = 0) uniform sampler2D Composition;
layout(set = 1, binding = 0) uniform sampler2D SceneReference;

layout(std140, set = 6, binding = 0) uniform HDROutputBlock {
    vec4 levels;    // x: paper white (nits), y: peak (nits), z: 1 = HDR10 (PQ, Rec. 2020), 0 = scRGB, w: 1 = piecewise sRGB decode
    vec4 mapping;   // x: r_brightness, y: r_gamma, z: 1 = the composition is not display-mapped yet, w: 1 = scene reference valid
    vec4 options;   // x: 0 = off, 1 = top calibration strip, 2 = full-screen calibration screen
} block;

layout(location = 0) in vec2 fragUV;    // image-memory coordinates, (0,0) top-left
layout(location = 0) out vec4 outColor;

const float KNEE_ENCODED = 0.5;         // where the stock tone curve leaves the identity
const float MATCH_TOLERANCE = 0.97;     // a pixel within 3% of the scene is the scene
const float MATCH_FLOOR = 4.0 / 255.0;  // dark channels compare by difference, not ratio

// RB_ApplyColorMappingsToBackBuffer / display_color_mapping.frag
vec3 DisplayMap(vec3 color) {
    color = clamp(color * block.mapping.x, 0.0, 1.0);
    return pow(color, vec3(1.0 / max(block.mapping.y, 0.001)));
}

// Display-referred SDR code values to linear light, 1.0 = SDR white.
vec3 DecodeSDR(vec3 color) {
    color = clamp(color, 0.0, 1.0);
    if (block.levels.w > 0.5) {
        return mix(color / 12.92, pow((color + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), color));
    }
    return pow(color, vec3(2.2));
}

// The shoulder above the knee, re-expanded so SDR white lands on the display
// peak: identity with slope one at the knee, range at SDR white.
float ExpandHighlight(float luminance, float range, float knee) {
    if (luminance <= knee || range <= 1.0) {
        return luminance;
    }
    float t = (luminance - knee) / (1.0 - knee);
    float extra = (range - knee) / (1.0 - knee) - 1.0;
    return knee + (luminance - knee) * (1.0 + extra * t * t);
}

vec3 EncodePQ(vec3 nits) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(m1));
    return pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
}

vec3 Rec709ToRec2020(vec3 color) {
    return vec3(
        dot(color, vec3(0.6274040, 0.3292820, 0.0433136)),
        dot(color, vec3(0.0690970, 0.9195400, 0.0113612)),
        dot(color, vec3(0.0163916, 0.0880132, 0.8955950)));
}

// Calibration: a strip along the top of the frame. Left, a patch at the peak
// setting inside a field at the largest signal the encoding carries: raise
// the peak until the patch disappears, and it is the display's own limit.
// Right, SDR white with a mid-grey patch, for the paper-white level.
bool CalibrationNits(vec2 uv, float paperWhite, float peak, out vec3 nits) {
    if (uv.y > 0.24) {
        return false;
    }
    vec2 cell = vec2(fract(uv.x * 2.0), uv.y / 0.24);
    bool inner = abs(cell.x - 0.5) < 0.22 && abs(cell.y - 0.5) < 0.28;
    if (cell.x < 0.012 || cell.x > 0.988 || cell.y > 0.96) {
        nits = vec3(0.0);
    } else if (uv.x < 0.5) {
        nits = vec3(inner ? peak : 10000.0);
    } else {
        nits = vec3(inner ? paperWhite * 0.2176 : paperWhite);
    }
    return true;
}

// Dedicated calibration screen (r_hdrOutputCalibration 2): writes exact
// linear-nit test patches into three framed viewports above the retained-UI
// control dock (uv.y >= 0.66), leaving all surrounding UI framing, captions
// and controls untouched at SDR paper-white levels.
bool CalibrationScreenNits(vec2 uv, float paperWhite, float peak, out vec3 nits) {
    // Left viewport: Peak brightness clip test (peak chamfered emblem on 10,000-nit field)
    if (uv.x >= 0.05 && uv.x <= 0.47 && uv.y >= 0.12 && uv.y <= 0.43) {
        vec2 cell = vec2((uv.x - 0.05) / 0.42, (uv.y - 0.12) / 0.31);
        if (cell.x < 0.015 || cell.x > 0.985 || cell.y < 0.02 || cell.y > 0.98) {
            nits = vec3(0.0);
        } else {
            vec2 d = abs(cell - vec2(0.5));
            bool emblem = d.x < 0.22 && d.y < 0.28 && (d.x + d.y) < 0.40;
            nits = vec3(emblem ? peak : 10000.0);
        }
        return true;
    }
    // Right viewport: Paper-white field, 18% mid-grey emblem, and near-black shadow steps
    if (uv.x >= 0.53 && uv.x <= 0.95 && uv.y >= 0.12 && uv.y <= 0.43) {
        vec2 cell = vec2((uv.x - 0.53) / 0.42, (uv.y - 0.12) / 0.31);
        if (cell.x < 0.015 || cell.x > 0.985 || cell.y < 0.02 || cell.y > 0.98) {
            nits = vec3(0.0);
        } else if (cell.y >= 0.76 && cell.y <= 0.94 && cell.x >= 0.08 && cell.x <= 0.92) {
            float sx = (cell.x - 0.08) / 0.84;
            if (sx >= 0.05 && sx <= 0.30) {
                nits = vec3(paperWhite * 0.005);
            } else if (sx >= 0.375 && sx <= 0.625) {
                nits = vec3(paperWhite * 0.015);
            } else if (sx >= 0.70 && sx <= 0.95) {
                nits = vec3(paperWhite * 0.04);
            } else {
                nits = vec3(0.0);
            }
        } else {
            vec2 d = abs(cell - vec2(0.5, 0.40));
            bool emblem = d.x < 0.20 && d.y < 0.24 && (d.x + d.y) < 0.36;
            nits = vec3(emblem ? paperWhite * 0.2176 : paperWhite);
        }
        return true;
    }
    // Mid-lower strip: linear highlight headroom ramp (0 -> peak with paperWhite tick)
    // and four constant-hue colour highlight ramps (Rec. 709 R, G, B and Quake 4 amber).
    if (uv.x >= 0.05 && uv.x <= 0.95 && uv.y >= 0.50 && uv.y <= 0.64) {
        vec2 cell = vec2((uv.x - 0.05) / 0.90, (uv.y - 0.50) / 0.14);
        if (cell.x < 0.006 || cell.x > 0.994 || cell.y < 0.04 || cell.y > 0.96
                || (cell.y > 0.47 && cell.y < 0.53)) {
            nits = vec3(0.0);
        } else if (cell.y <= 0.47) {
            float t = clamp((cell.x - 0.006) / 0.988, 0.0, 1.0);
            float marker = paperWhite / max(peak, 1.0);
            nits = abs(t - marker) < 0.004 ? vec3(0.0) : vec3(t * peak);
        } else {
            float sx = clamp((cell.x - 0.006) / 0.988, 0.0, 1.0) * 4.0;
            int band = min(int(floor(sx)), 3);
            float u = fract(sx);
            if (u < 0.02 || u > 0.98) {
                nits = vec3(0.0);
            } else {
                float level = mix(paperWhite * 0.25, peak, clamp((u - 0.02) / 0.96, 0.0, 1.0));
                vec3 hue = band == 0 ? vec3(1.0, 0.0, 0.0)
                    : band == 1 ? vec3(0.0, 1.0, 0.0)
                    : band == 2 ? vec3(0.0, 0.0, 1.0)
                    : vec3(1.0, 0.60, 0.0);
                nits = hue * level;
            }
        }
        return true;
    }
    return false;
}

void main() {
    float paperWhite = block.levels.x;
    float peak = max(block.levels.y, paperWhite);

    vec3 composition = texelFetch(Composition, ivec2(gl_FragCoord.xy), 0).rgb;
    if (block.mapping.z > 0.5) {
        composition = DisplayMap(composition);
    }
    vec3 linear = DecodeSDR(composition);

    if (block.mapping.w > 0.5 && block.options.x < 1.5) {
        // The match compares what is on screen, so the reference takes the
        // display mapping the composition has. The gain comes from the tone
        // curve's own output: r_brightness and r_gamma correct the picture,
        // they do not decide what counts as a highlight.
        vec3 toneMapped = clamp(texture(SceneReference, vec2(fragUV.x, 1.0 - fragUV.y)).rgb, 0.0, 1.0);
        vec3 scene = DisplayMap(toneMapped);
        vec3 low = min(composition, scene) + MATCH_FLOOR;
        vec3 high = max(composition, scene) + MATCH_FLOOR;
        vec3 ratio = low / high;
        float match = clamp(min(ratio.r, min(ratio.g, ratio.b)) / MATCH_TOLERANCE, 0.0, 1.0);
        float knee = DecodeSDR(vec3(KNEE_ENCODED)).r;
        float luminance = DecodeSDR(vec3(max(toneMapped.r, max(toneMapped.g, toneMapped.b)))).r;
        // one at and below the knee, exactly: no division by a near-black value
        if (luminance > knee) {
            linear *= pow(ExpandHighlight(luminance, peak / paperWhite, knee) / luminance, match);
        }
    }

    vec3 nits = min(linear * paperWhite, vec3(peak));
    vec3 pattern;
    if (block.options.x > 1.5) {
        if (CalibrationScreenNits(fragUV, paperWhite, peak, pattern)) {
            nits = pattern;
        }
    } else if (block.options.x > 0.5 && CalibrationNits(fragUV, paperWhite, peak, pattern)) {
        nits = pattern;
    }

    if (block.levels.z > 0.5) {
        outColor = vec4(EncodePQ(Rec709ToRec2020(nits)), 1.0);
    } else {
        outColor = vec4(nits / 80.0, 1.0);
    }
}
