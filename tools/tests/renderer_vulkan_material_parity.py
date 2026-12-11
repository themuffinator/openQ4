#!/usr/bin/env python3
"""Compare expanded VK-04 authored material/lighting parity combinations on OpenGL and Vulkan.

Covers the remaining authored material parity combinations beyond the four core
VK-04 laboratories:
- translucent customLighting receivers under stencil shadows (r_stencilTranslucentShadows 0 vs 1)
  and under mapped-shadow requests (r_shadowMapTranslucentReceivers 0 vs 1);
- mixed classic diffuse/bump/ambient + authored customLighting stages on one material;
- MC_PERFORATED alphaTest exact threshold (alphaTest 0: GL_GREATER discards <= 0, plus
  intermediate alpha exercising 4x MSAA hardware alphaToCoverage) on authored GLSL and
  translated ARB stages;
- DECAL_MACRO polygonOffset decals using authored GLSL and translated ARB;
- authored GLSL texgen normal (TG_DIFFUSE_CUBE) and texgen skybox (TG_SKYBOX_CUBE);
- real SS_POST_PROCESS authored GLSL sampling _currentRender and _currentDepth
  through chained helper-function sampler2D parameters + built-in inverse matrices;
- real SS_POST_PROCESS translated ARB sampling _currentRender + safe RCP/RSQ/LG2;
- offscreen remoteRenderMap subview sampled through an authored GLSL helper;
- authored GLSL + translated ARB under tone-mapped HDR post-processing;
- VFS override of a canonical stock ARB program (bumpyEnvironment.vfp) plus a
  same-basename non-canonical mod ARB path (tests/heatHaze.vfp);
- animated/deformed MD5 skeletal model with authored GLSL ambient + customLighting
  (CPU and GPU skinning);
- shader reload and partial video restart exact recovery.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import sys

import numpy as np
from PIL import Image

import renderer_pbr_laboratory as lab
from renderer_vulkan_material_programs import tga

PREFIX = 'textures/openq4/vk04_parity'
CASES = (
    'clear',
    'translucent_stencil_noshadow',
    'translucent_stencil_shadow',
    'translucent_mapped_noshadow',
    'translucent_mapped_shadow',
    'mixed_classic_custom',
    'perforated_glsl_exact',
    'perforated_arb_cutout',
    'decal_glsl',
    'decal_arb',
    'texgen_diffuse_cube',
    'texgen_skybox',
    'post_glsl_helper_depth',
    'post_arb_currentrender',
    'subview_remote_helper',
    'hdr_authored_glsl',
    'mod_vfs_arb_override',
    'animated_md5_cpu',
    'animated_md5_gpu',
    'shader_reload',
    'partial_restart',
)

LIT_VS = '''#version 120
uniform vec4 LightOrigin, ProjectS, ProjectT, ProjectQ, FalloffS;
varying vec4 LightCoord;
varying vec3 ToLight, Normal;
varying vec2 UV;
void main() {
    vec4 p = gl_Vertex;
    gl_Position = ftransform();
    UV = gl_MultiTexCoord0.xy;
    LightCoord = vec4(dot(ProjectS, p), dot(ProjectT, p), dot(ProjectQ, p), dot(FalloffS, p));
    ToLight = LightOrigin.xyz - p.xyz;
    Normal = gl_Normal;
}
'''

LIT_FS = '''#version 120
uniform sampler2D DiffuseMap, ProjectionImage, FalloffImage;
uniform vec4 DiffuseColor;
varying vec4 LightCoord;
varying vec3 ToLight, Normal;
varying vec2 UV;
void main() {
    vec3 n = normalize(Normal);
    vec3 l = normalize(ToLight);
    float ndl = 0.25 + 0.75 * max(dot(n, l), 0.0);
    vec3 proj = texture2D(ProjectionImage, LightCoord.xy / LightCoord.z).rgb;
    vec3 fall = texture2D(FalloffImage, vec2(LightCoord.w, 0.5)).rgb;
    vec3 c = texture2D(DiffuseMap, UV).rgb * DiffuseColor.rgb * ndl * proj * fall;
    gl_FragColor = vec4(c, 0.65);
}
'''

CUTOUT_VS = '''#version 120
varying vec2 UV;
void main() {
    gl_Position = ftransform();
    UV = gl_MultiTexCoord0.xy;
    gl_FrontColor = gl_Color;
}
'''

CUTOUT_FS = '''#version 120
uniform sampler2D MaskMap;
uniform vec4 Tint;
varying vec2 UV;
void main() {
    vec4 s = texture2D(MaskMap, UV);
    gl_FragColor = vec4(s.rgb * Tint.rgb, s.a);
}
'''

DECAL_GLSL_VS = '''#version 120
varying vec2 UV;
void main() {
    gl_Position = ftransform();
    UV = gl_MultiTexCoord0.xy;
    gl_FrontColor = gl_Color;
}
'''

DECAL_GLSL_FS = '''#version 120
uniform sampler2D DecalMap;
varying vec2 UV;
void main() {
    vec4 s = texture2D(DecalMap, UV);
    gl_FragColor = vec4(s.rgb * gl_Color.rgb, s.a * 0.85);
}
'''

TEXGEN_CUBE_VS = '''#version 120
varying vec3 CubeDir;
void main() {
    gl_Position = ftransform();
    CubeDir = (gl_TextureMatrix[0] * gl_MultiTexCoord0).xyz;
}
'''

TEXGEN_CUBE_FS = '''#version 120
uniform samplerCube CubeMap;
varying vec3 CubeDir;
void main() {
    gl_FragColor = vec4(textureCube(CubeMap, normalize(CubeDir)).rgb, 1.0);
}
'''

# Exercises chained helper-function sampler2D Y-flip propagation (outer -> inner),
# _currentRender + _currentDepth sampling, and built-in inverse/transpose matrices.
POST_HELPER_VS = '''#version 120
varying vec2 UV;
varying vec4 InvCheck;
void main() {
    gl_Position = ftransform();
    vec4 invIdentity = gl_ModelViewMatrix * gl_ModelViewMatrixInverse * vec4(1.0, 0.0, 0.0, 1.0);
    vec4 texIdentity = gl_TextureMatrix[0] * gl_TextureMatrixInverse[0] * gl_MultiTexCoord0;
    UV = texIdentity.xy;
    InvCheck = invIdentity;
}
'''

POST_HELPER_FS = '''#version 120
uniform sampler2D CurrentRender;
uniform sampler2D CurrentDepth;
uniform vec2 ViewportOrigin;
uniform vec2 ViewportSize;
uniform vec2 RenderScale;
varying vec2 UV;
varying vec4 InvCheck;
vec4 innerSample(sampler2D s, vec2 p);
vec4 innerSample(sampler2D s, vec2 p) {
    return texture2D(s, p);
}
vec4 outerSample(sampler2D colorTex, sampler2D depthTex, vec2 p) {
    vec3 col = innerSample(colorTex, p).rgb;
    float d = innerSample(depthTex, p).r;
    float depthVis = clamp((1.0 - d) * 80.0, 0.0, 1.0);
    return vec4(col * 0.70 + vec3(depthVis * 0.45, 0.06, 0.14), 1.0);
}
void main() {
    vec2 screenUV = ((gl_FragCoord.xy - ViewportOrigin.xy) / ViewportSize.xy) * RenderScale.xy;
    vec2 warpedUV = clamp(screenUV + vec2(0.03 * sin(UV.y * 6.283185), 0.0), vec2(0.005), vec2(0.995));
    vec4 sampled = outerSample(CurrentRender, CurrentDepth, warpedUV);
    gl_FragColor = vec4(sampled.rgb * clamp(InvCheck.x, 0.5, 1.5), 1.0);
}
'''

# Helper-function sampling of a remoteRenderMap offscreen capture target.
REMOTE_HELPER_VS = '''#version 120
varying vec2 UV;
void main() {
    gl_Position = ftransform();
    UV = (gl_TextureMatrix[0] * gl_MultiTexCoord0).xy;
}
'''

REMOTE_HELPER_FS = '''#version 120
uniform sampler2D RemoteImage;
varying vec2 UV;
vec4 readRemote(sampler2D tex, vec2 p) {
    return texture2D(tex, p);
}
void main() {
    vec4 c = readRemote(RemoteImage, UV);
    gl_FragColor = vec4(c.rgb * vec3(1.0, 0.9, 1.0) + vec3(0.04, 0.0, 0.06), 1.0);
}
'''

ARB_CUTOUT = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
END

!!ARBfp1.0
TEMP c;
TEX c, fragment.texcoord[0], texture[0], 2D;
MUL result.color.rgb, c, { 0.35, 0.95, 0.55, 1.0 };
MOV result.color.a, c.a;
END
'''

ARB_DECAL = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
MOV result.color, vertex.color;
END

!!ARBfp1.0
TEMP c;
TEX c, fragment.texcoord[0], texture[0], 2D;
MUL result.color.rgb, c, fragment.color;
MUL result.color.a, c.a, 0.85;
END
'''

# Real SS_POST_PROCESS ARB program sampling _currentRender + safe RCP/RSQ/LG2.
ARB_POST_CURRENTRENDER = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
END

!!ARBfp1.0
TEMP sc, n, c, safe;
MUL sc, fragment.position, program.env[1];
TEX n, fragment.texcoord[0], texture[1], 2D;
MAD n, n, 2.0, -1.0;
MAD_SAT sc, n, { 0.025, 0.025, 0.0, 0.0 }, sc;
MUL sc, sc, program.env[0];
TEX c, sc, texture[0], 2D;
RCP safe.x, { 4.0, 4.0, 4.0, 4.0 }.x;
RSQ safe.y, { 16.0, 16.0, 16.0, 16.0 }.x;
LG2 safe.z, { 2.0, 2.0, 2.0, 2.0 }.x;
MAD_SAT result.color.rgb, c, 0.75, { 0.05, 0.12, 0.22, 0.0 };
MOV result.color.a, 1.0;
END
'''

# VFS override replacing canonical stock bumpyEnvironment.vfp with an original mod shader.
ARB_MOD_BUMPY_OVERRIDE = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
END

!!ARBfp1.0
TEMP c;
TEX c, fragment.texcoord[0], texture[0], 2D;
MAD_SAT result.color.rgb, c, { 0.95, 0.25, 0.85, 1.0 }, { 0.12, 0.04, 0.10, 0.0 };
MOV result.color.a, 1.0;
END
'''

# Same-basename non-canonical mod ARB path (tests/heatHaze.vfp): must translate, never hijack native heatHaze.
ARB_MOD_HEATHAZE_SUBDIR = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
END

!!ARBfp1.0
TEMP c;
TEX c, fragment.texcoord[0], texture[0], 2D;
MAD_SAT result.color.rgb, c.bgra, { 0.90, 0.85, 0.20, 1.0 }, { 0.08, 0.10, 0.02, 0.0 };
MOV result.color.a, 1.0;
END
'''


def build_materials() -> str:
    lit_stage = f'''\t{{
\t\tcustomLighting
\t\tglslProgram tests/oq4_parity_lit.glsl
\t\tcolor 0.9, 0.65, 0.3, 1
\t\tshaderParm LightOrigin localLightOrigin
\t\tshaderParm ProjectS lightProjectS
\t\tshaderParm ProjectT lightProjectT
\t\tshaderParm ProjectQ lightProjectQ
\t\tshaderParm FalloffS lightFalloffS
\t\tshaderParm DiffuseColor diffuseColor
\t\tshaderTexture DiffuseMap nearest noclamp {PREFIX}/pattern
\t\tshaderTexture FalloffImage linear clamp lightFalloffImage
\t\tshaderTexture ProjectionImage linear clamp lightImage
\t}}'''
    return f'''{PREFIX}/translucent_lit
{{
\ttranslucent
\tnoShadows
{lit_stage}
}}
{PREFIX}/mixed_classic_custom
{{
\tforceOpaque
\tnoShadows
\tbumpmap _flat
\tdiffusemap {PREFIX}/pattern
\t{{
\t\tblend add
\t\tmap {PREFIX}/pattern
\t\trgb 0.18
\t}}
{lit_stage}
}}
{PREFIX}/perforated_glsl_exact
{{
\tnoShadows
\t{{
\t\tglslProgram tests/oq4_parity_cutout.glsl
\t\tshaderParm Tint 0.95, 0.45, 0.2, 1
\t\tshaderTexture MaskMap nearest clamp {PREFIX}/alpha_zero_band
\t\talphaTest 0
\t}}
}}
{PREFIX}/perforated_arb_cutout
{{
\tnoShadows
\t{{
\t\tprogram tests/oq4_parity_arb_cutout.vfp
\t\tfragmentMap 0 nearest clamp {PREFIX}/alpha_checker
\t\talphaTest 0.5
\t}}
}}
{PREFIX}/decal_glsl
{{
\tDECAL_MACRO
\tnoShadows
\t{{
\t\tblend blend
\t\tvertexColor
\t\tglslProgram tests/oq4_parity_decal.glsl
\t\tshaderTexture DecalMap linear clamp {PREFIX}/decal_ring
\t}}
}}
{PREFIX}/decal_arb
{{
\tDECAL_MACRO
\tnoShadows
\t{{
\t\tblend blend
\t\tvertexColor
\t\tprogram tests/oq4_parity_arb_decal.vfp
\t\tfragmentMap 0 linear clamp {PREFIX}/decal_ring
\t}}
}}
{PREFIX}/texgen_diffuse_cube
{{
\tnoShadows
\t{{
\t\ttexgen normal
\t\tglslProgram tests/oq4_parity_cube.glsl
\t\tshaderTexture CubeMap linear clamp cubeMap {PREFIX}/facecube
\t}}
}}
{PREFIX}/texgen_skybox
{{
\tnoShadows
\t{{
\t\ttexgen skybox
\t\tglslProgram tests/oq4_parity_cube.glsl
\t\tshaderTexture CubeMap linear clamp cubeMap {PREFIX}/facecube
\t}}
}}
{PREFIX}/post_glsl_helper_depth
{{
\tnoShadows
\ttranslucent
\tsort postProcess
\t{{
\t\tglslProgram tests/oq4_parity_post_helper.glsl
\t\tshaderParm ViewportOrigin currentRenderViewportOrigin
\t\tshaderParm ViewportSize currentRenderViewportSize
\t\tshaderParm RenderScale currentRenderTextureScale
\t\tshaderTexture CurrentRender linear clamp _currentRender
\t\tshaderTexture CurrentDepth nearest clamp _currentDepth
\t}}
}}
{PREFIX}/post_arb_currentrender
{{
\tnoShadows
\ttranslucent
\tsort postProcess
\t{{
\t\tprogram tests/oq4_parity_arb_post.vfp
\t\tfragmentMap 0 linear clamp _currentRender
\t\tfragmentMap 1 linear noclamp {PREFIX}/warp_normal
\t}}
}}
{PREFIX}/remote_helper
{{
\tnoShadows
\t{{
\t\tremoteRenderMap 256 256
\t\tmap textures/common/camera1.tga
\t\tscale 1, -1
\t\tmaskColor
\t\tmaskAlpha
\t}}
\t{{
\t\tglslProgram tests/oq4_parity_remote_helper.glsl
\t\tscale 1, -1
\t\tshaderTexture RemoteImage textures/common/camera1.tga
\t}}
}}
{PREFIX}/emissive_authored
{{
\tnoShadows
\t{{
\t\tglslProgram tests/oq4_parity_cutout.glsl
\t\tshaderParm Tint 0.25, 0.9, 1.0, 1
\t\tshaderTexture MaskMap linear noclamp {PREFIX}/pattern
\t}}
}}
{PREFIX}/mod_vfs_bumpy_override
{{
\tnoShadows
\t{{
\t\tprogram bumpyEnvironment.vfp
\t\tfragmentMap 0 linear noclamp {PREFIX}/pattern
\t}}
}}
{PREFIX}/mod_vfs_heathaze_subdir
{{
\tnoShadows
\t{{
\t\tprogram tests/heatHaze.vfp
\t\tfragmentMap 0 linear noclamp {PREFIX}/pattern
\t}}
}}
{PREFIX}/animated_authored_lit
{{
\tforceOpaque
\tnoShadows
\t{{
\t\tglslProgram tests/oq4_parity_cutout.glsl
\t\tshaderParm Tint 0.12, 0.35, 0.45, 1
\t\tshaderTexture MaskMap linear noclamp {PREFIX}/pattern
\t}}
{lit_stage}
}}
'''


def write_fixture(save: Path) -> dict[str, str]:
    files: dict[str, bytes] = {
        'glprogs/tests/oq4_parity_lit.glslvp': LIT_VS.encode(),
        'glprogs/tests/oq4_parity_lit.glslfp': LIT_FS.encode(),
        'glprogs/tests/oq4_parity_cutout.glslvp': CUTOUT_VS.encode(),
        'glprogs/tests/oq4_parity_cutout.glslfp': CUTOUT_FS.encode(),
        'glprogs/tests/oq4_parity_decal.glslvp': DECAL_GLSL_VS.encode(),
        'glprogs/tests/oq4_parity_decal.glslfp': DECAL_GLSL_FS.encode(),
        'glprogs/tests/oq4_parity_cube.glslvp': TEXGEN_CUBE_VS.encode(),
        'glprogs/tests/oq4_parity_cube.glslfp': TEXGEN_CUBE_FS.encode(),
        'glprogs/tests/oq4_parity_post_helper.glslvp': POST_HELPER_VS.encode(),
        'glprogs/tests/oq4_parity_post_helper.glslfp': POST_HELPER_FS.encode(),
        'glprogs/tests/oq4_parity_remote_helper.glslvp': REMOTE_HELPER_VS.encode(),
        'glprogs/tests/oq4_parity_remote_helper.glslfp': REMOTE_HELPER_FS.encode(),
        'glprogs/tests/oq4_parity_arb_cutout.vfp': ARB_CUTOUT.encode(),
        'glprogs/tests/oq4_parity_arb_decal.vfp': ARB_DECAL.encode(),
        'glprogs/tests/oq4_parity_arb_post.vfp': ARB_POST_CURRENTRENDER.encode(),
        'glprogs/bumpyEnvironment.vfp': ARB_MOD_BUMPY_OVERRIDE.encode(),
        'glprogs/tests/heatHaze.vfp': ARB_MOD_HEATHAZE_SUBDIR.encode(),
        'materials/openq4_vk04_parity_test.mtr': build_materials().encode(),
        'skins/openq4_vk04_parity.skin': (
            f'skin openq4_vk04_parity/authored_glsl\n{{\n'
            f'{lab.lab.PREFIX}/metal_3 {PREFIX}/animated_authored_lit\n}}\n'
        ).encode(),
    }

    # 32x32 pattern texture
    pat = []
    for y in range(32):
        for x in range(32):
            r, g, b = 48 + 5 * x, 48 + 5 * y, 64 + 144 * ((x // 8 + y // 8) % 2)
            pat += [b, g, r, 255]
    files[f'{PREFIX}/pattern.tga'] = tga(32, 32, bytes(pat))

    # Front-visible checker with exact alpha=0 holes (proves GL_GREATER discards <= 0)
    # plus intermediate alpha=128 tiles (exercises hardware MSAA alphaToCoverage at 4x).
    zband = []
    for y in range(32):
        for x in range(32):
            bx, by = (x // 4) % 2, (y // 4) % 2
            if (bx + by) % 2 == 0:
                a = 0
            elif by == 0:
                a = 128
            else:
                a = 255
            zband += [40 + 4 * y, 160, 220, a]
    files[f'{PREFIX}/alpha_zero_band.tga'] = tga(32, 32, bytes(zband))

    # Alpha checker for ARB alphaTest 0.5
    chk = []
    for y in range(32):
        for x in range(32):
            a = 255 if ((x // 8 + y // 8) % 2) == 0 else 48
            chk += [180, 220, 80, a]
    files[f'{PREFIX}/alpha_checker.tga'] = tga(32, 32, bytes(chk))

    # Radial ring decal texture
    ring = []
    for y in range(32):
        for x in range(32):
            dx, dy = (x - 15.5) / 15.5, (y - 15.5) / 15.5
            r2 = dx * dx + dy * dy
            a = 240 if 0.12 <= r2 <= 0.72 else 0
            ring += [240 if r2 < 0.38 else 40, 200, 60 if r2 < 0.38 else 240, a]
    files[f'{PREFIX}/decal_ring.tga'] = tga(32, 32, bytes(ring))

    # Smooth normal/warp texture for ARB post _currentRender distortion
    warp = []
    for y in range(32):
        for x in range(32):
            nx = int(128 + 96 * np.sin(2.0 * np.pi * x / 32.0))
            ny = int(128 + 96 * np.cos(2.0 * np.pi * y / 32.0))
            warp += [255, ny, nx, 255]
    files[f'{PREFIX}/warp_normal.tga'] = tga(32, 32, bytes(warp))

    # 6-face colored cubemap for TG_DIFFUSE_CUBE and TG_SKYBOX_CUBE
    face_colors = {
        'px': (235, 64, 64),
        'nx': (64, 235, 235),
        'py': (64, 235, 64),
        'ny': (235, 64, 235),
        'pz': (64, 96, 235),
        'nz': (235, 220, 64),
    }
    for suffix, (r, g, b) in face_colors.items():
        face = []
        for y in range(16):
            for x in range(16):
                scale = 0.75 + 0.25 * (((x // 4 + y // 4) % 2) == 0)
                face += [int(b * scale), int(g * scale), int(r * scale), 255]
        files[f'{PREFIX}/facecube_{suffix}.tga'] = tga(16, 16, bytes(face))

    hashes = {}
    for name, data in files.items():
        target = save / 'baseoq4' / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        hashes[name] = lab.digest(target)
    return hashes


def load_rgb(path: Path) -> np.ndarray:
    return np.asarray(Image.open(path).convert('RGB'), dtype=np.int16)


def prove(report: dict) -> dict:
    failures, checks, images = [], {}, {}
    rows = {row['case'].removeprefix('vk04-parity-'): row for row in report['results']}
    if not report.get('complete') or not report.get('runtimeUnchanged') or set(rows) != set(CASES):
        failures.append('incomplete or changed capture set/runtime')
    if not report.get('authoredSourcesUnchanged'):
        failures.append('source fixtures changed during capture')
    backend = report['results'][0]['backend'] if report.get('results') else ''
    log_text = ''
    for name, row in rows.items():
        failures += [f'{name}: {error}' for error in row['failures']]
        valid = True
        for kind in ('screenshot', 'log'):
            path = Path(row.get(kind, ''))
            if not path.is_file() or lab.digest(path) != row['sha256'].get(kind):
                failures.append(f'{name}: missing or changed {kind}')
                valid = False
        if valid:
            images[name] = load_rgb(Path(row['screenshot']))
            if not log_text:
                log_text = Path(row['log']).read_text(encoding='utf-8', errors='replace')

    if backend == 'vk' and log_text:
        clean_log = re.sub(r'\^[0-9]', '', log_text)
        for marker, desc in (
            ("Vulkan: ARB source selection 'bumpyEnvironment.vfp': authored source", 'stock ARB VFS override detection'),
            ("Vulkan: translated authored ARB 'bumpyEnvironment.vfp'", 'stock ARB VFS override translation'),
            ("Vulkan: translated authored ARB 'tests/heatHaze.vfp'", 'same-basename subdir ARB translation'),
        ):
            if marker not in clean_log:
                failures.append(f'missing Vulkan log evidence for {desc}: {marker}')

    if set(images) == set(CASES):
        def changed(a: str, b: str) -> int:
            return int(np.count_nonzero(np.abs(images[a] - images[b]).max(axis=2) > 2))

        for name in CASES:
            if name == 'clear':
                continue
            count = changed(name, 'clear')
            checks[name] = dict(changedFromClear=count)
            if count < 500:
                failures.append(f'{name}: lacks visible response vs clear ({count} px)')

        # Translucent customLighting shadow gating: both stencil and mapped-request modes
        # must visibly shadow the translucent authored receiver.
        stencil_shadow_delta = changed('translucent_stencil_shadow', 'translucent_stencil_noshadow')
        checks['translucent_stencil_shadow']['changedVsNoShadow'] = stencil_shadow_delta
        if stencil_shadow_delta < 300:
            failures.append(f'translucent_stencil_shadow: r_stencilTranslucentShadows 1 had no visible effect ({stencil_shadow_delta} px)')

        mapped_shadow_delta = changed('translucent_mapped_shadow', 'translucent_mapped_noshadow')
        checks['translucent_mapped_shadow']['changedVsNoShadow'] = mapped_shadow_delta
        if mapped_shadow_delta < 300:
            failures.append(f'translucent_mapped_shadow: r_shadowMapTranslucentReceivers 1 had no visible effect ({mapped_shadow_delta} px)')

        # Exact alphaTest 0 cutout: verify front-visible sphere has BOTH bright orange (alpha>0)
        # AND discarded dark holes (alpha==0) inside its silhouette.
        cut_img = images['perforated_glsl_exact']
        orange_px = int(np.count_nonzero((cut_img[..., 0] > 150) & (cut_img[..., 1] < 120) & (cut_img[..., 2] < 80)))
        dark_hole_px = int(np.count_nonzero((cut_img[..., 0] < 10) & (cut_img[..., 1] < 10) & (cut_img[..., 2] < 10)))
        checks['perforated_glsl_exact'].update(orangePixels=orange_px, discardedDarkPixels=dark_hole_px)
        if orange_px < 1000 or dark_hole_px < 1000:
            failures.append(f'perforated_glsl_exact: expected both orange ({orange_px}) and discarded dark ({dark_hole_px}) checker pixels')

        # Post-process GLSL helper sampling _currentRender + _currentDepth: verify non-flat
        # multi-channel variation across the post quad (warped scene color + depth silhouette).
        post_img = images['post_glsl_helper_depth']
        post_mask = np.abs(post_img - images['clear']).max(axis=2) > 2
        post_std = float(post_img[post_mask].std()) if np.any(post_mask) else 0.0
        post_red = int(np.count_nonzero((post_img[..., 0] > 80) & post_mask))
        checks['post_glsl_helper_depth'].update(activeStd=round(post_std, 2), depthRedPixels=post_red)
        if post_std < 15.0 or post_red < 1000:
            failures.append(f'post_glsl_helper_depth: post quad lacks real _currentRender/_currentDepth variation (std={post_std:.2f}, red={post_red})')

        # Offscreen remoteRenderMap subview sampled through authored GLSL helper:
        # verify the remote monitor on the left genuinely displays the captured cyan/blue sphere.
        rem_img = images['subview_remote_helper']
        rem_screen_bright = int(np.count_nonzero(
            (rem_img[:, :360, 1] > 80) | (rem_img[:, :360, 2] > 100)
        ))
        checks['subview_remote_helper']['capturedScreenPixels'] = rem_screen_bright
        if rem_screen_bright < 500:
            failures.append(f'subview_remote_helper: remote monitor shows no captured target sphere ({rem_screen_bright} px)')

        # Animated MD5 CPU vs GPU skinning must match closely within each backend
        skin_delta = np.abs(images['animated_md5_cpu'] - images['animated_md5_gpu']).max(axis=2)
        checks['animated_md5_gpu']['maxDiffVsCpu'] = int(skin_delta.max())
        checks['animated_md5_gpu']['over2VsCpu'] = int(np.count_nonzero(skin_delta > 2))
        if int(skin_delta.max()) > 2:
            failures.append(f'animated_md5_gpu: differs from CPU skinning by {int(skin_delta.max())} levels')

        # Exact recovery on reload & partial restart (matches animated_md5_gpu, the case before reload)
        for rec in ('shader_reload', 'partial_restart'):
            diff = np.abs(images[rec] - images['animated_md5_gpu']).max(axis=2)
            checks[rec]['maxDiffVsPreReload'] = int(diff.max())
            if np.any(diff):
                failures.append(f'{rec}: did not recover animated_md5_gpu exactly (max {int(diff.max())})')

    return dict(status='fail' if failures else 'pass', failures=failures, checks=checks)


def compare(left: Path, right: Path, max_tolerance: int = 2) -> dict:
    reports = [json.loads(p.read_text(encoding='utf-8')) for p in (left, right)]
    failures, checks = [], {}
    for backend, report in zip(('gl', 'vk'), reports):
        if report.get('parityProof', {}).get('status') != 'pass':
            failures.append(f'{backend}: independent parity proof failed')
        if any(row['backend'] != backend for row in report['results']):
            failures.append('comparison requires OpenGL then Vulkan')
    for field in ('runtimeSHA256', 'compiledMapSHA256', 'authoredSources'):
        if reports[0].get(field) != reports[1].get(field):
            failures.append(f'{field}: comparison inputs differ')
    for a, b in zip(reports[0]['results'], reports[1]['results']):
        if a['case'] != b['case']:
            failures.append('case ordering mismatch')
            continue
        delta = np.abs(load_rgb(Path(a['screenshot'])) - load_rgb(Path(b['screenshot']))).max(axis=2)
        over = int(np.count_nonzero(delta > max_tolerance))
        checks[a['case']] = dict(
            maximumError=int(delta.max()),
            differingPixels=int(np.count_nonzero(delta)),
            overTolerancePixels=over,
        )
        if over:
            failures.append(f'{a["case"]}: {over} pixels exceed {max_tolerance} levels (max={int(delta.max())})')
    return dict(status='fail' if failures else 'pass', failures=failures, checks=checks,
                inputs=dict(gl=str(left), vk=str(right)), tolerance=max_tolerance)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runtime-root', type=Path)
    parser.add_argument('--basepath', type=Path)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--backend', choices=('gl', 'vk'))
    parser.add_argument('--samples', type=int, default=0)
    parser.add_argument('--device', type=int, default=-1)
    parser.add_argument('--timeout', type=int, default=900)
    parser.add_argument('--compare', nargs=2, type=Path, metavar=('GL_REPORT', 'VK_REPORT'))
    args = parser.parse_args()
    source_hash = lab.digest(Path(__file__))

    if args.compare:
        result = compare(*args.compare)
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / 'comparison.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(result, indent=2))
        return int(result['status'] != 'pass')

    if not args.runtime_root or not args.basepath or not args.backend:
        parser.error('--runtime-root, --basepath and --backend are required outside --compare')
    if args.device >= 0:
        lab.BASE['r_vkDevice'] = str(args.device)
    lab.BASE.setdefault('com_performancePreset', 'enhanced')
    lab.BASE.setdefault('image_anisotropy', '1')
    lab.BASE.setdefault('r_stencilTranslucentShadows', '0')
    lab.BASE.setdefault('r_shadowMapTranslucentReceivers', '1')
    lab.BASE.setdefault('r_shadowMapSkipStencilShadows', '1')
    lab.BASE.setdefault('r_shadowMapPointLights', '1')
    lab.BASE.setdefault('r_shadowMapCustomGLSLReceiverWrapper', '0')

    manifest = json.loads((args.runtime_root / 'pbr-lab.json').read_text(encoding='utf-8'))
    profile = {}
    spawned: list[str] = []

    def clear_spawned(cmds: list[str]) -> None:
        for ent in spawned:
            cmds.append(f'script "${ent}.remove()"')
        if spawned:
            cmds.append('wait 5')
            spawned.clear()

    for suffix in CASES:
        name = 'vk04-parity-' + suffix
        use_post_target = suffix.startswith(('post_', 'subview_', 'hdr_'))
        settings = dict(
            r_pbrMaterials='0', r_pbrIBL='0', r_rendererReflectionProbes='0', r_useLightGrid='0',
            r_rendererModernVisible='1', g_showPlayerShadow='0',
            r_hdrToneMap='1' if suffix == 'hdr_authored_glsl' else '0',
            image_anisotropy='1', r_lightScale='0.4', r_shadows='0', r_useShadowMap='0',
            r_stencilTranslucentShadows='0', r_shadowMapTranslucentReceivers='1',
            r_multiSamples=str(args.samples), r_msaaAlphaToCoverage='1',
            r_gpuSkinning='1' if suffix in ('animated_md5_gpu', 'shader_reload', 'partial_restart') else '0',
            g_renderFastNoPost='0' if use_post_target else '1',
            g_renderFastNoPostDirect='0' if use_post_target else '1',
        )
        commands = ['g_stopTime 0']
        if not profile:
            commands += [f'script "${s["name"]}.hide()"' for s in manifest['stations']]
            commands += [f'script "${light}.Off()"' for light in ('key', 'blue_fill', 'warm_fill', 'lab_projector')]

        if suffix in ('shader_reload', 'partial_restart'):
            settings['r_shadows'] = '1'
            settings['r_useShadowMap'] = '1'
            commands += ['reloadGLSLprograms', 'reloadARBprograms'] if suffix == 'shader_reload' else ['vid_restart partial']
        else:
            clear_spawned(commands)
            commands += ['script "$key.Off()"']
            if suffix in (
                'translucent_stencil_noshadow', 'translucent_stencil_shadow',
                'translucent_mapped_noshadow', 'translucent_mapped_shadow',
            ):
                mapped = suffix.startswith('translucent_mapped')
                shadowed = suffix.endswith('_shadow')
                settings['r_shadows'] = '1'
                settings['r_useShadowMap'] = '1' if mapped else '0'
                settings['r_shadowMapTranslucentReceivers'] = '1' if (mapped and shadowed) else '0'
                settings['r_stencilTranslucentShadows'] = '1' if (not mapped and shadowed) else '0'
                commands += [
                    f'spawn func_static name parity_bg model "{lab.lab.MODEL}" shader "{lab.lab.PREFIX}/classic_floor" origin "100 240 120" angle 0 solid 0',
                    f'spawn func_static name parity_occ model "{lab.lab.MODEL}" shader "{lab.lab.PREFIX}/classic_floor" origin "60 -30 350" angle 0 solid 0',
                    f'spawn func_static name parity_rcv model "{lab.lab.VERTEX_COLOR_MODEL}" shader "{PREFIX}/translucent_lit" origin "100 160 120" angle 0 solid 0',
                    'script "$key.On()"',
                ]
                spawned += ['parity_bg', 'parity_occ', 'parity_rcv']
            elif suffix == 'mixed_classic_custom':
                settings['r_shadows'] = '1'
                settings['r_useShadowMap'] = '1'
                commands += [
                    f'spawn func_static name parity_mix model "{lab.lab.VERTEX_COLOR_MODEL}" shader "{PREFIX}/mixed_classic_custom" origin "100 160 120" angle 0 solid 0',
                    'script "$key.On()"',
                ]
                spawned += ['parity_mix']
            elif suffix in ('perforated_glsl_exact', 'perforated_arb_cutout'):
                commands += [
                    f'spawn func_static name parity_bg model "{lab.lab.MODEL}" shader "{lab.lab.PREFIX}/classic_diffuse" origin "100 260 120" angle 0 solid 0',
                    f'spawn func_static name parity_cut model "{lab.lab.MODEL}" shader "{PREFIX}/{suffix}" origin "100 120 120" angle 0 solid 0',
                    'script "$key.On()"',
                ]
                spawned += ['parity_bg', 'parity_cut']
            elif suffix in ('decal_glsl', 'decal_arb'):
                commands += [
                    f'spawn func_static name parity_wall model "{lab.lab.BACKFACE_MODEL}" shader "{lab.lab.PREFIX}/classic_diffuse" origin "100 160 120" angle 0 solid 0',
                    f'spawn func_static name parity_decal model "{lab.lab.BACKFACE_MODEL}" shader "{PREFIX}/{suffix}" origin "100 160 120" angle 0 solid 0',
                    'script "$key.On()"',
                ]
                spawned += ['parity_wall', 'parity_decal']
            elif suffix in ('texgen_diffuse_cube', 'texgen_skybox'):
                commands += [
                    f'spawn func_static name parity_cube model "{lab.lab.MODEL}" shader "{PREFIX}/{suffix}" origin "100 160 120" angle 25 solid 0',
                ]
                spawned += ['parity_cube']
            elif suffix in ('post_glsl_helper_depth', 'post_arb_currentrender'):
                commands += [
                    f'spawn func_static name parity_bg model "{lab.lab.MODEL}" shader "{PREFIX}/emissive_authored" origin "100 180 120" angle 0 solid 0',
                    f'spawn func_static name parity_post model "{lab.lab.BACKFACE_MODEL}" shader "{PREFIX}/{suffix}" origin "100 80 120" angle 0 solid 0',
                ]
                spawned += ['parity_bg', 'parity_post']
            elif suffix == 'subview_remote_helper':
                commands += [
                    f'spawn func_static name parity_target model "{lab.lab.MODEL}" shader "{PREFIX}/emissive_authored" origin "100 220 120" angle 0 solid 0',
                    'spawn func_cameraview name parity_cam origin "100 40 120" angle 90',
                    f'spawn func_static name parity_screen model "{lab.lab.BACKFACE_MODEL}" shader "{PREFIX}/remote_helper" origin "20 120 120" angle 0 solid 0 cameraTarget parity_cam',
                ]
                spawned += ['parity_target', 'parity_cam', 'parity_screen']
            elif suffix == 'hdr_authored_glsl':
                commands += [
                    f'spawn func_static name parity_hdr_glsl model "{lab.lab.MODEL}" shader "{PREFIX}/emissive_authored" origin "40 160 120" angle 0 solid 0',
                    f'spawn func_static name parity_hdr_arb model "{lab.lab.MODEL}" shader "{PREFIX}/mod_vfs_heathaze_subdir" origin "160 160 120" angle 0 solid 0',
                ]
                spawned += ['parity_hdr_glsl', 'parity_hdr_arb']
            elif suffix == 'mod_vfs_arb_override':
                commands += [
                    f'spawn func_static name parity_vfs_stock model "{lab.lab.MODEL}" shader "{PREFIX}/mod_vfs_bumpy_override" origin "40 160 120" angle 0 solid 0',
                    f'spawn func_static name parity_vfs_sub model "{lab.lab.MODEL}" shader "{PREFIX}/mod_vfs_heathaze_subdir" origin "160 160 120" angle 0 solid 0',
                ]
                spawned += ['parity_vfs_stock', 'parity_vfs_sub']
            elif suffix in ('animated_md5_cpu', 'animated_md5_gpu'):
                settings['r_shadows'] = '1'
                settings['r_useShadowMap'] = '1'
                commands += [
                    f'spawn func_animate name parity_md5 model "{lab.lab.SKINNING_MODEL}" anim idle origin "100 160 120" angle 0 solid 0 skin openq4_vk04_parity/authored_glsl',
                    'script "$key.On()"',
                    'wait 15',
                    'script "$parity_md5.setJointAngle(1,1,\'45 0 0\')"',
                ]
                spawned += ['parity_md5']

        commands += ['wait 40', 'g_stopTime 1']
        lab.CASES[name], lab.CASE_COMMANDS[name] = settings, commands
        lab.LEGACY_CASES.add(name)
        profile[name] = dict(settings={**lab.BASE, **settings}, commands=commands)

    write, startup = lab.write_capture_commands, lab.startup_args
    source_hashes: dict[str, str] = {}

    def write_commands(path, commands):
        source_hashes.update(write_fixture(args.output_dir / 'batch'))
        return write(path, commands)

    def startup_args(cvars, save):
        options = startup(cvars, save)
        with (save / 'baseoq4/autoexec.cfg').open('a', encoding='utf-8') as config:
            for mat in (
                'translucent_lit', 'mixed_classic_custom', 'perforated_glsl_exact',
                'perforated_arb_cutout', 'decal_glsl', 'decal_arb',
                'texgen_diffuse_cube', 'texgen_skybox', 'post_glsl_helper_depth',
                'post_arb_currentrender', 'remote_helper', 'emissive_authored',
                'mod_vfs_bumpy_override', 'mod_vfs_heathaze_subdir', 'animated_authored_lit',
            ):
                config.write(f'touch material {PREFIX}/{mat}\n')
        return options

    diagnostics = lab.diagnostic_lines
    expected_fixture_warnings = {
        'WARNING: Loading non pre-cached entityDef decl func_cameraview',
        'WARNING: Loading non pre-cached skin decl openq4_vk04_parity/authored_glsl',
    }

    def fixture_diagnostics(text):
        filtered = []
        for line in diagnostics(text):
            plain = re.sub(r'\^[0-9]', '', line).strip()
            if plain in expected_fixture_warnings:
                continue
            if f'Loading non pre-cached material decl {PREFIX}/' in plain:
                continue
            filtered.append(line)
        return filtered

    lab.diagnostic_lines = fixture_diagnostics

    lab.write_capture_commands, lab.startup_args = write_commands, startup_args
    sys.argv = [
        __file__, '--runtime-root', str(args.runtime_root), '--output-dir', str(args.output_dir),
        '--basepath', str(args.basepath), '--backend', args.backend, '--cases', ','.join(profile),
        '--batch', '--camera', 'coverage', '--timeout', str(args.timeout),
    ]
    if args.backend == 'gl':
        sys.argv += ['--gl-debug']
    code = lab.main()
    path = args.output_dir / 'report.json'
    report = json.loads(path.read_text(encoding='utf-8'))
    assert lab.digest(Path(__file__)) == source_hash, 'harness changed during capture'
    shutil.copy2(__file__, args.output_dir / 'harness' / Path(__file__).name)
    report['harnessSources'][Path(__file__).name] = source_hash
    report.update(parityProfile=profile, authoredSources=source_hashes)
    report['authoredSourcesUnchanged'] = all(
        lab.digest(args.output_dir / 'batch/baseoq4' / name) == value
        for name, value in source_hashes.items()
    )
    report['parityProof'] = prove(report)
    path.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report['parityProof'], indent=2))
    return int(code or report['parityProof']['status'] != 'pass')


if __name__ == '__main__':
    raise SystemExit(main())
