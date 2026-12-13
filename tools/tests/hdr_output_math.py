#!/usr/bin/env python3
"""Pin the math of the Vulkan HDR output pass (VK-08) to its sources.

src/renderer/Vulkan/shaders/hdr_output.frag places the SDR composition at the
paper-white level, expands the tone-mapped scene's shoulder towards the display
peak and encodes HDR10 or scRGB. This test ports that math, checks the
properties the output contract rests on, reads the constants out of the
shader and the executor, and holds the ported shader code to its pinned
text, so a change to either is a change to this file too.
It needs no GPU; tools/tests/renderer_hdr_output.py measures the pass itself.
"""
from __future__ import annotations

import difflib
import math
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
SHADER = (ROOT / "src/renderer/Vulkan/shaders/hdr_output.frag").read_text(encoding="utf-8")
TONE_MAP = (ROOT / "src/renderer/Vulkan/shaders/post_bloom_composite.frag").read_text(encoding="utf-8")
EXECUTOR = (ROOT / "src/renderer/Vulkan/vk_GuiExecutor.cpp").read_text(encoding="utf-8", errors="replace")
DEVICE = (ROOT / "src/renderer/Vulkan/VulkanDevice.cpp").read_text(encoding="utf-8", errors="replace")


def constant(name: str) -> float:
    match = re.search(r"const float %s = ([^;]+);" % re.escape(name), SHADER)
    assert match, name
    return float(eval(match[1], {"__builtins__": {}}))


def code_lines(text: str) -> list[str]:
    """GLSL as its code lines: comments, indentation and blank lines dropped."""
    lines = (line.split("//", 1)[0].strip() for line in text.splitlines())
    return [line for line in lines if line]


def shader_function(signature: str) -> list[str]:
    """The code lines of the hdr_output.frag function whose first line is `signature`."""
    lines = code_lines(SHADER)
    assert signature in lines, f"hdr_output.frag has no {signature}"
    start = lines.index(signature)
    depth = 0
    for end in range(start, len(lines)):
        depth += lines[end].count("{") - lines[end].count("}")
        if depth == 0:
            return lines[start:end + 1]
    raise AssertionError(f"hdr_output.frag never closes {signature}")


KNEE_ENCODED = constant("KNEE_ENCODED")
MATCH_TOLERANCE = constant("MATCH_TOLERANCE")
MATCH_FLOOR = constant("MATCH_FLOOR")
M1, M2, C1, C2, C3 = (constant(name) for name in ("m1", "m2", "c1", "c2", "c3"))

# Each *_GLSL text is the hdr_output.frag code the port after it mirrors,
# comments aside: a whole function, held to it by
# test_ports_are_the_shader_functions, or for match() and present() the run of
# main() they follow, held by test_present_follows_main.
DECODE_SDR_GLSL = """
vec3 DecodeSDR(vec3 color) {
    color = clamp(color, 0.0, 1.0);
    if (block.levels.w > 0.5) {
        return mix(color / 12.92, pow((color + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), color));
    }
    return pow(color, vec3(2.2));
}
"""


def decode_sdr(code: float, srgb: bool = False) -> float:
    code = min(max(code, 0.0), 1.0)
    if srgb:
        return code / 12.92 if code < 0.04045 else ((code + 0.055) / 1.055) ** 2.4
    return code ** 2.2


EXPAND_HIGHLIGHT_GLSL = """
float ExpandHighlight(float luminance, float range, float knee) {
    if (luminance <= knee || range <= 1.0) {
        return luminance;
    }
    float t = (luminance - knee) / (1.0 - knee);
    float extra = (range - knee) / (1.0 - knee) - 1.0;
    return knee + (luminance - knee) * (1.0 + extra * t * t);
}
"""


def expand_highlight(luminance: float, display_range: float, knee: float) -> float:
    if luminance <= knee or display_range <= 1.0:
        return luminance
    t = (luminance - knee) / (1.0 - knee)
    extra = (display_range - knee) / (1.0 - knee) - 1.0
    return knee + (luminance - knee) * (1.0 + extra * t * t)


ENCODE_PQ_GLSL = """
vec3 EncodePQ(vec3 nits) {
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(m1));
    return pow((c1 + c2 * y) / (1.0 + c3 * y), vec3(m2));
}
"""


def encode_pq(nits: float) -> float:
    y = min(max(nits / 10000.0, 0.0), 1.0) ** M1
    return ((C1 + C2 * y) / (1.0 + C3 * y)) ** M2


def decode_pq(code: float) -> float:
    p = min(max(code, 0.0), 1.0) ** (1.0 / M2)
    return 10000.0 * (max(p - C1, 0.0) / (C2 - C3 * p)) ** (1.0 / M1)


# At neutral r_brightness and r_gamma DisplayMap is the identity, so the scene
# reference is the tone-mapped pixel itself.
GAIN_PATH_GLSL = """
    vec3 linear = DecodeSDR(composition);
    if (block.mapping.w > 0.5 && block.options.x < 1.5) {
        vec3 toneMapped = clamp(texture(SceneReference, vec2(fragUV.x, 1.0 - fragUV.y)).rgb, 0.0, 1.0);
        vec3 scene = DisplayMap(toneMapped);
        vec3 low = min(composition, scene) + MATCH_FLOOR;
        vec3 high = max(composition, scene) + MATCH_FLOOR;
        vec3 ratio = low / high;
        float match = clamp(min(ratio.r, min(ratio.g, ratio.b)) / MATCH_TOLERANCE, 0.0, 1.0);
        float knee = DecodeSDR(vec3(KNEE_ENCODED)).r;
        float luminance = DecodeSDR(vec3(max(toneMapped.r, max(toneMapped.g, toneMapped.b)))).r;
        if (luminance > knee) {
            linear *= pow(ExpandHighlight(luminance, peak / paperWhite, knee) / luminance, match);
        }
    }
    vec3 nits = min(linear * paperWhite, vec3(peak));
"""


def match(composition, scene) -> float:
    ratios = [(min(c, s) + MATCH_FLOOR) / (max(c, s) + MATCH_FLOOR) for c, s in zip(composition, scene)]
    return min(max(min(ratios) / MATCH_TOLERANCE, 0.0), 1.0)


def present(composition, scene, paper_white: float, peak: float):
    """One pixel through the pass, neutral r_brightness and r_gamma: nits per channel."""
    linear = [decode_sdr(c) for c in composition]
    if scene is not None:
        knee = decode_sdr(KNEE_ENCODED)
        luminance = decode_sdr(max(scene))
        if luminance > knee:
            gain = expand_highlight(luminance, peak / paper_white, knee) / luminance
            linear = [value * gain ** match(composition, scene) for value in linear]
    return [min(value * paper_white, peak) for value in linear]


def matrix(text: str, pattern: str):
    rows = re.findall(pattern, text)
    assert len(rows) == 3, (pattern, rows)
    return [[float(value) for value in row] for row in rows]


def test_ports_are_the_shader_functions():
    # The ports run here, not the shader: a change to a ported function must
    # change its port and its pinned text with it.
    for glsl in (DECODE_SDR_GLSL, EXPAND_HIGHLIGHT_GLSL, ENCODE_PQ_GLSL, CALIBRATION_SCREEN_GLSL):
        pinned = code_lines(glsl)
        shader = shader_function(pinned[0])
        assert shader == pinned, "\n".join(
            [f"hdr_output.frag changed {pinned[0]!r}: update its Python port and pinned text"]
            + list(difflib.unified_diff(pinned, shader, "pinned", "hdr_output.frag", lineterm="")))


def test_present_follows_main():
    # match() and present() port this run of main(): a change to it must
    # change them and GAIN_PATH_GLSL with it.
    pinned = code_lines(GAIN_PATH_GLSL)
    shader = shader_function("void main() {")
    assert any(shader[i:i + len(pinned)] == pinned for i in range(len(shader))), "\n".join(
        ["hdr_output.frag changed the gain path in main(): update match(), present() and GAIN_PATH_GLSL"]
        + list(difflib.unified_diff(pinned, shader, "pinned", "hdr_output.frag main()", lineterm="")))


def test_knee_is_the_stock_tone_curve_knee():
    # The pass expands what the stock curve compressed: both knees are one value.
    assert re.search(r"float shoulderStart = 0\.5;", TONE_MAP)
    assert KNEE_ENCODED == 0.5


def test_expansion_is_identity_below_the_knee_and_reaches_the_range():
    for srgb in (False, True):
        knee = decode_sdr(KNEE_ENCODED, srgb)
        for display_range in (1.0, 1.5, 2.0, 5.0, 20.0, 50.0):
            for step in range(0, 1001):
                luminance = knee * step / 1000.0
                assert expand_highlight(luminance, display_range, knee) == luminance
            assert math.isclose(expand_highlight(1.0, display_range, knee), max(display_range, 1.0), rel_tol=1e-12)
            # joins the identity with slope one, then only grows
            epsilon = 1e-6
            slope = (expand_highlight(knee + epsilon, display_range, knee) - knee) / epsilon
            assert math.isclose(slope, 1.0, abs_tol=1e-4), slope
            previous = knee
            for step in range(1, 2001):
                luminance = knee + (1.0 - knee) * step / 2000.0
                value = expand_highlight(luminance, display_range, knee)
                assert value >= previous and value >= luminance - 1e-12
                assert value <= max(display_range, 1.0) + 1e-9
                previous = value


def test_pq_is_st2084():
    assert (M1, M2, C1, C2, C3) == (2610 / 16384, 2523 / 4096 * 128, 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32)
    assert math.isclose(encode_pq(10000.0), 1.0, abs_tol=1e-12) and encode_pq(0.0) < 1e-6
    # published code values: 100 nits is 0.5081, 1000 nits 0.7518
    assert math.isclose(encode_pq(100.0), 0.5081, abs_tol=2e-4)
    assert math.isclose(encode_pq(1000.0), 0.7518, abs_tol=2e-4)
    for nits in (0.01, 1.0, 80.0, 203.0, 1000.0, 4000.0, 10000.0):
        assert math.isclose(decode_pq(encode_pq(nits)), nits, rel_tol=1e-9)
    # the executor's capture decodes with the same constants
    for value in ("0.1593017578125", "78.84375", "0.8359375", "18.8515625", "18.6875"):
        assert value in SHADER and value in EXECUTOR, value


def test_gamut_matrices_keep_white_and_invert():
    forward = matrix(SHADER, r"dot\(color, vec3\(([\d.]+), ([\d.]+), ([\d.]+)\)\)")
    for row in forward:
        assert math.isclose(sum(row), 1.0, abs_tol=2e-5), row
    # BT.2087 Rec. 709 to Rec. 2020
    reference = [[0.6274, 0.3293, 0.0433], [0.0691, 0.9195, 0.0114], [0.0164, 0.0880, 0.8956]]
    for row, expected in zip(forward, reference):
        for value, target in zip(row, expected):
            assert math.isclose(value, target, abs_tol=1e-4)
    # the capture's way back, in the executor: "a * red - b * green + c * blue"
    inverse = matrix(EXECUTOR.replace("- ", "-").replace("+ ", "+"),
                     r"nits\[ \d \] = (-?[\d.]+)f \* red ([+-][\d.]+)f \* green ([+-][\d.]+)f \* blue;")
    for i in range(3):
        for j in range(3):
            product = sum(inverse[i][k] * forward[k][j] for k in range(3))
            assert math.isclose(product, 1.0 if i == j else 0.0, abs_tol=2e-5), (i, j, product)


def test_sdr_white_lands_on_paper_white_in_both_encodings():
    for paper_white in (80.0, 200.0, 480.0):
        nits = present((1.0, 1.0, 1.0), None, paper_white, 1000.0)
        assert all(math.isclose(value, paper_white, rel_tol=1e-12) for value in nits)
        # scRGB: 1.0 is 80 nits
        assert "outColor = vec4(nits / 80.0, 1.0);" in SHADER
        # HDR10: a 10-bit code within one step of the level
        code = round(encode_pq(paper_white) * 1023) / 1023
        assert abs(decode_pq(code) - paper_white) / paper_white < 0.01


def test_interface_never_gains_light():
    paper_white, peak = 200.0, 1000.0
    highlight = (1.0, 0.98, 0.9)
    # the untouched scene highlight reaches the peak
    assert math.isclose(max(present(highlight, highlight, paper_white, peak)), peak, rel_tol=1e-9)
    # an opaque interface pixel over it stays at its own SDR level, whatever its colour
    for interface in ((0.0, 0.0, 0.0), (0.2, 0.2, 0.2), (0.9, 0.1, 0.1), (0.1, 0.6, 0.1), (0.5, 0.5, 0.5)):
        shown = present(interface, highlight, paper_white, peak)
        own = [decode_sdr(c) * paper_white for c in interface]
        gain = max(s / max(o, 1e-9) for s, o in zip(shown, own))
        # what remains is the part of the gain a pixel that close to the scene keeps
        assert gain <= (peak / paper_white) ** match(interface, highlight) + 1e-9
        assert max(shown) <= paper_white * 1.6, (interface, shown)
    # a fade to black scales the highlight down with the picture: never a jump
    previous = peak
    for step in range(1, 101):
        fade = 1.0 - step / 100.0
        value = max(present(tuple(c * fade for c in highlight), highlight, paper_white, peak))
        assert value <= previous + 1e-9
        previous = value
    assert previous == 0.0
    # with no tone-mapped scene behind the frame, nothing exceeds paper white
    for code in range(0, 256):
        assert max(present((code / 255.0,) * 3, None, paper_white, peak)) <= paper_white + 1e-9


def test_midtones_are_the_sdr_picture():
    paper_white, peak = 200.0, 1000.0
    for code in range(0, int(KNEE_ENCODED * 255) + 1):
        pixel = (code / 255.0, code / 510.0, 0.0)
        assert present(pixel, pixel, paper_white, peak) == [decode_sdr(c) * paper_white for c in pixel]
    # a peak equal to paper white leaves no range: the frame is the SDR frame
    for code in range(0, 256):
        pixel = (code / 255.0,) * 3
        assert present(pixel, pixel, paper_white, paper_white) == [decode_sdr(c) * paper_white for c in pixel]


def test_block_layout_and_levels_follow_the_sources():
    # std140: three vec4 in the order the executor fills them
    assert re.search(r"vec4 levels;.*\n\s*vec4 mapping;.*\n\s*vec4 options;", SHADER)
    assert re.search(r"float\tlevels\[ 4 \];\s*float\tmapping\[ 4 \];\s*float\toptions\[ 4 \];", EXECUTOR)
    # the device's defaults when the display reports nothing
    assert "VK_HDR_DEFAULT_PAPER_WHITE_NITS = 200.0f" in DEVICE and "VK_HDR_DEFAULT_PEAK_NITS = 1000.0f" in DEVICE
    # the peak is never below paper white
    assert "peakNits = idMath::ClampFloat( paperWhiteNits, 10000.0f, peakNits );" in DEVICE
    # the calibration strip: the largest signal, the peak setting, paper white and mid grey
    assert "nits = vec3(inner ? peak : 10000.0);" in SHADER
    assert "nits = vec3(inner ? paperWhite * 0.2176 : paperWhite);" in SHADER
    assert math.isclose(decode_sdr(0.5), 0.2176, abs_tol=1e-4)
    # dedicated calibration screen suppresses scene highlight expansion over the UI dock
    assert "if (block.mapping.w > 0.5 && block.options.x < 1.5)" in SHADER
    assert "CalibrationScreenNits(fragUV, paperWhite, peak, pattern)" in SHADER
    # metadata tracks both peak and paperWhite; SDR-off display changes refresh in place
    assert "hdrMetadataPaperWhiteNits" in DEVICE
    assert "vkCtx.hdrRequest == 0 && !vkCtx.hdrOutput" in DEVICE


CALIBRATION_SCREEN_GLSL = """
bool CalibrationScreenNits(vec2 uv, float paperWhite, float peak, out vec3 nits) {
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
"""


def calibration_screen_nits(u: float, v: float, paper_white: float, peak: float):
    """Exact Python port of CalibrationScreenNits (CALIBRATION_SCREEN_GLSL)."""
    if 0.05 <= u <= 0.47 and 0.12 <= v <= 0.43:
        cx, cy = (u - 0.05) / 0.42, (v - 0.12) / 0.31
        if cx < 0.015 or cx > 0.985 or cy < 0.02 or cy > 0.98:
            return (0.0, 0.0, 0.0)
        dx, dy = abs(cx - 0.5), abs(cy - 0.5)
        emblem = dx < 0.22 and dy < 0.28 and (dx + dy) < 0.40
        val = peak if emblem else 10000.0
        return (val, val, val)
    if 0.53 <= u <= 0.95 and 0.12 <= v <= 0.43:
        cx, cy = (u - 0.53) / 0.42, (v - 0.12) / 0.31
        if cx < 0.015 or cx > 0.985 or cy < 0.02 or cy > 0.98:
            return (0.0, 0.0, 0.0)
        if 0.76 <= cy <= 0.94 and 0.08 <= cx <= 0.92:
            sx = (cx - 0.08) / 0.84
            if 0.05 <= sx <= 0.30:
                val = paper_white * 0.005
            elif 0.375 <= sx <= 0.625:
                val = paper_white * 0.015
            elif 0.70 <= sx <= 0.95:
                val = paper_white * 0.04
            else:
                val = 0.0
            return (val, val, val)
        dx, dy = abs(cx - 0.5), abs(cy - 0.40)
        emblem = dx < 0.20 and dy < 0.24 and (dx + dy) < 0.36
        val = paper_white * 0.2176 if emblem else paper_white
        return (val, val, val)
    if 0.05 <= u <= 0.95 and 0.50 <= v <= 0.64:
        cx, cy = (u - 0.05) / 0.90, (v - 0.50) / 0.14
        if cx < 0.006 or cx > 0.994 or cy < 0.04 or cy > 0.96 or (0.47 < cy < 0.53):
            return (0.0, 0.0, 0.0)
        if cy <= 0.47:
            t = min(max((cx - 0.006) / 0.988, 0.0), 1.0)
            marker = paper_white / max(peak, 1.0)
            val = 0.0 if abs(t - marker) < 0.004 else t * peak
            return (val, val, val)
        sx = min(max((cx - 0.006) / 0.988, 0.0), 1.0) * 4.0
        band = min(int(math.floor(sx)), 3)
        lu = sx - math.floor(sx)
        if lu < 0.02 or lu > 0.98:
            return (0.0, 0.0, 0.0)
        level = paper_white * 0.25 + (peak - paper_white * 0.25) * min(max((lu - 0.02) / 0.96, 0.0), 1.0)
        hue = [(1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0), (1.0, 0.60, 0.0)][band]
        return tuple(c * level for c in hue)
    return None


def test_piecewise_srgb_decode_curve():
    assert decode_sdr(0.0, True) == 0.0 and decode_sdr(1.0, True) == 1.0
    # continuous at the sRGB piecewise boundary 0.04045 and steeper near black than gamma 2.2
    below = decode_sdr(0.04044, True)
    above = decode_sdr(0.04046, True)
    assert math.isclose(below, above, abs_tol=1e-5)
    assert decode_sdr(0.02, True) > decode_sdr(0.02, False)
    # 50% SDR code sits near 0.2140 under piecewise sRGB vs 0.2176 under gamma 2.2
    assert math.isclose(decode_sdr(0.5, True), 0.21404, abs_tol=1e-4)
    assert math.isclose(decode_sdr(0.5, False), 0.21764, abs_tol=1e-4)


def test_calibration_screen_levels_and_hue_preservation():
    paper, peak = 200.0, 1000.0
    # Peak clip viewport: center emblem = peak, corner field = 10,000
    assert calibration_screen_nits(0.26, 0.275, paper, peak) == (peak, peak, peak)
    assert calibration_screen_nits(0.10, 0.16, paper, peak) == (10000.0, 10000.0, 10000.0)
    # Paper white viewport: outer = paper, center emblem = 0.2176 * paper, three shadow steps
    assert calibration_screen_nits(0.58, 0.16, paper, peak) == (paper, paper, paper)
    assert calibration_screen_nits(0.74, 0.244, paper, peak) == (paper * 0.2176,) * 3
    assert calibration_screen_nits(0.62, 0.38, paper, peak) == (paper * 0.005,) * 3
    assert calibration_screen_nits(0.74, 0.38, paper, peak) == (paper * 0.015,) * 3
    assert calibration_screen_nits(0.86, 0.38, paper, peak) == (paper * 0.04,) * 3
    # Linear ramp monotonically grows from 0 to peak (outside paperWhite marker)
    marker_x = 0.05 + 0.90 * (0.006 + 0.988 * (paper / peak))
    assert calibration_screen_nits(marker_x, 0.53, paper, peak) == (0.0, 0.0, 0.0)
    assert calibration_screen_nits(0.93, 0.53, paper, peak)[0] > 0.95 * peak
    # Quake 4 amber ramp preserves exact G/R = 0.60 hue from 0.25*paper to peak
    for frac in (0.15, 0.50, 0.90):
        u = 0.05 + 0.90 * (0.006 + 0.988 * (0.75 + 0.25 * (0.02 + 0.96 * frac)))
        r, g, b = calibration_screen_nits(u, 0.60, paper, peak)
        assert r > 0.0 and b == 0.0 and math.isclose(g / r, 0.60, rel_tol=1e-6)
    # Retained UI caption bands and bottom dock (v >= 0.66) are never overwritten by the shader
    for uv in ((0.50, 0.04), (0.25, 0.09), (0.50, 0.47), (0.50, 0.72), (0.85, 0.92)):
        assert calibration_screen_nits(uv[0], uv[1], paper, peak) is None


def main() -> None:
    tests = [value for name, value in sorted(globals().items()) if name.startswith("test_")]
    for test in tests:
        test()
    print(f"hdr_output_math: {len(tests)} tests passed")


if __name__ == "__main__":
    main()
