#!/usr/bin/env python3
"""Qualify remaining VK-05 internal HDR and complex view composition combinations.

Exercises on both OpenGL and Vulkan using original fixtures in the isolated save
directory (stock assets remain read-only; engine screenshots only):
- Authored GLSL and ARB SS_POST_PROCESS surfaces sampling _currentRender and
  _currentDepth over admitted linear PBR scenes (direct, SMAA + bloom +
  auto-exposure, 75% scaled scene extent, MSAA, and HDR-off PBR preview);
- Engine post combinations on admitted linear PBR views (Depth of Field, CRT,
  scaled TAA) and clean whole-view fallback on declined post combinations
  (SSAO, motion blur, cel world outline);
- Out-of-frame and mixed-axis tiled captures of admitted linear PBR views
  (256x256 in-frame and 1024x1024 taller-than-window envshot cubemaps, 640x1000
  narrow-tall and 1920x600 wide-short captures, and 1920x1200 partial-tile
  capture with bloom + SMAA + authored GLSL post);
- Complex view composition and whole-view fallback: remoteRenderMap security
  monitor at 100% and 75% scale, mirrorRenderMap subview, and opaque authored
  program-stage / classic modulate blend materials;
- Runtime exposure discontinuities (domain flips with saved exposure resumption,
  r_vkHDRPrepareFailure 1/2/3 resource failures, camera teleport > 256 units,
  90-degree snap turn, and FOV jump) and exact full-frame + PFM restoration.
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

import renderer_hdr_linear_capture as linear_cap
import renderer_pbr_laboratory as lab
import renderer_tiled_capture as tiled_cap
import renderer_vulkan_hdr_scene as hdr_scene

PREFIX = 'textures/openq4/vk05_hdr'
CUBE_FACES = ('px', 'nx', 'py', 'ny', 'pz', 'nz')

# Cases where both GL and Vulkan execute in the same numeric domain and must
# agree within two display levels per pixel / per tile.
PAIRED_CASES = (
    'baseline_linear',
    'authored_post_glsl_direct',
    'authored_post_glsl_smaa_bloom',
    'authored_post_arb_bloom',
    'authored_post_glsl_scaled_75',
    'authored_post_preview_hdr_off',
    'engine_post_dof',
    'engine_post_crt',
    'engine_post_taa_scaled_75',
    'capture_envshot_outofframe_1024',
    'capture_mixed_axis_tiled',
    'capture_tiled_authored_post_1920x1200',
    'subview_remote_100',
    'subview_remote_75',
    'subview_mirror_100',
    'declined_material_fallback',
    'restored_linear',
)

CASES = (
    'baseline_linear',
    'authored_post_glsl_direct',
    'authored_post_glsl_smaa_bloom',
    'authored_post_arb_bloom',
    'authored_post_glsl_scaled_75',
    'authored_post_preview_hdr_off',
    'engine_post_dof',
    'engine_post_crt',
    'engine_post_taa_scaled_75',
    'declined_ssao',
    'declined_motion_blur',
    'declined_cel_ink',
    'capture_envshot_outofframe_1024',
    'capture_mixed_axis_tiled',
    'capture_tiled_authored_post_1920x1200',
    'subview_remote_100',
    'subview_remote_75',
    'subview_mirror_100',
    'declined_material_fallback',
    'exposure_discontinuities_and_faults',
    'restored_linear',
)

# Authored GLSL SS_POST_PROCESS sampling _currentRender + _currentDepth through
# a chained helper function so render-target Y-flip and depth sampling are
# verified on top of the tone-mapped linear HDR scene.
POST_GLSL_VS = '''#version 120
varying vec2 UV;
void main() {
    gl_Position = ftransform();
    UV = gl_MultiTexCoord0.xy;
}
'''

POST_GLSL_FS = '''#version 120
uniform sampler2D CurrentRender;
uniform sampler2D CurrentDepth;
uniform vec2 ViewportOrigin;
uniform vec2 ViewportSize;
uniform vec2 RenderScale;
varying vec2 UV;
vec4 fetchInner(sampler2D s, vec2 p) {
    return texture2D(s, p);
}
vec4 fetchPost(sampler2D colTex, sampler2D depTex, vec2 p) {
    vec3 col = fetchInner(colTex, p).rgb;
    float d = fetchInner(depTex, p).r;
    float depthTint = clamp((1.0 - d) * 60.0, 0.0, 1.0);
    return vec4(col * 0.72 + vec3(depthTint * 0.35, 0.05, 0.12), 1.0);
}
void main() {
    vec2 screenUV = ((gl_FragCoord.xy - ViewportOrigin) / ViewportSize) * RenderScale;
    vec2 sampleUV = clamp(screenUV + vec2(0.012, -0.010) * RenderScale, vec2(0.0), RenderScale);
    vec4 base = fetchPost(CurrentRender, CurrentDepth, sampleUV);
    float frame = step(0.04, UV.x) * step(UV.x, 0.96) * step(0.04, UV.y) * step(UV.y, 0.96);
    gl_FragColor = vec4(mix(vec3(0.95, 0.75, 0.15), base.rgb, frame), 1.0);
}
'''

# Authored ARB SS_POST_PROCESS sampling _currentRender with warp + safe math.
POST_ARB_VFP = '''!!ARBvp1.0
OPTION ARB_position_invariant;
MOV result.texcoord[0], vertex.texcoord[0];
END

!!ARBfp1.0
OPTION ARB_precision_hint_fastest;
TEMP w, sc, c, safe;
TEX w, fragment.texcoord[0], texture[1], 2D;
MAD w.xy, w, 2.0, -1.0;
MUL sc, fragment.position, program.env[1];
MAD sc.xy, w, { 0.015, 0.015, 0.0, 0.0 }, sc;
MAX sc.xy, sc, { 0.0, 0.0, 0.0, 0.0 };
MIN sc.xy, sc, { 1.0, 1.0, 1.0, 1.0 };
MUL sc, sc, program.env[0];
TEX c, sc, texture[0], 2D;
RCP safe.x, { 4.0, 4.0, 4.0, 4.0 }.x;
RSQ safe.y, { 16.0, 16.0, 16.0, 16.0 }.x;
MAD_SAT result.color.rgb, c, 0.78, { 0.04, 0.11, 0.20, 0.0 };
MOV result.color.a, 1.0;
END
'''

# Opaque authored GLSL stage used to verify clean program-stage linear decline.
PROGRAM_STAGE_VS = '''#version 120
varying vec2 UV;
void main() {
    gl_Position = ftransform();
    UV = gl_MultiTexCoord0.xy;
}
'''

PROGRAM_STAGE_FS = '''#version 120
uniform sampler2D PatternMap;
varying vec2 UV;
void main() {
    vec3 c = texture2D(PatternMap, UV).rgb;
    gl_FragColor = vec4(c * vec3(0.3, 0.85, 0.95), 1.0);
}
'''


def build_materials() -> str:
    return f'''{PREFIX}/post_glsl_depth
{{
\tnoShadows
\ttranslucent
\tsort postProcess
\t{{
\t\tglslProgram tests/oq4_vk05_post_glsl.glsl
\t\tshaderParm ViewportOrigin currentRenderViewportOrigin
\t\tshaderParm ViewportSize currentRenderViewportSize
\t\tshaderParm RenderScale currentRenderTextureScale
\t\tshaderTexture CurrentRender linear clamp _currentRender
\t\tshaderTexture CurrentDepth nearest clamp _currentDepth
\t}}
}}
{PREFIX}/post_arb_warp
{{
\tnoShadows
\ttranslucent
\tsort postProcess
\t{{
\t\tprogram tests/oq4_vk05_post_arb.vfp
\t\tfragmentMap 0 linear clamp _currentRender
\t\tfragmentMap 1 linear noclamp {PREFIX}/warp_normal
\t}}
}}
{PREFIX}/remote_monitor
{{
\tnoShadows
\t{{
\t\tremoteRenderMap 256 256
\t\tmap textures/common/camera1.tga
\t\tscale 1, -1
\t}}
}}
{PREFIX}/mirror_quad
{{
\tnoShadows
\tdiscrete
\tsort subview
\t{{
\t\tmirrorRenderMap 256 256
\t\tblend blend
\t\tmap _scratch
\t\talpha 0.95
\t\ttranslate 0.5, 0.5
\t\tscale 0.5, 0.5
\t}}
}}
{PREFIX}/declined_program_opaque
{{
\tnoShadows
\t{{
\t\tglslProgram tests/oq4_vk05_program_opaque.glsl
\t\tshaderTexture PatternMap linear noclamp {PREFIX}/pattern
\t}}
}}
{PREFIX}/declined_modulate_blend
{{
\tnoShadows
\t{{
\t\tblend filter
\t\tmap {PREFIX}/pattern
\t}}
}}
'''


def ase_quad(material: str, half_w: float, half_h: float) -> str:
    verts = [
        (-half_w, 0.0, -half_h),
        (half_w, 0.0, -half_h),
        (half_w, 0.0, half_h),
        (-half_w, 0.0, half_h),
    ]
    tverts = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
    faces = [(0, 1, 2), (0, 2, 3)]
    v_lines = '\n'.join(f'\t\t\t*MESH_VERTEX {i}\t{x:.4f}\t{y:.4f}\t{z:.4f}' for i, (x, y, z) in enumerate(verts))
    f_lines = '\n'.join(
        f'\t\t\t*MESH_FACE {i}: A: {a} B: {b} C: {c} AB: 1 BC: 1 CA: 1 *MESH_SMOOTHING 1 *MESH_MTLID 0'
        for i, (a, b, c) in enumerate(faces)
    )
    tv_lines = '\n'.join(f'\t\t\t*MESH_TVERT {i}\t{u:.4f}\t{v:.4f}\t0.0000' for i, (u, v) in enumerate(tverts))
    tf_lines = '\n'.join(f'\t\t\t*MESH_TFACE {i}\t{a}\t{b}\t{c}' for i, (a, b, c) in enumerate(faces))
    fn_lines = '\n'.join(
        f'\t\t\t*MESH_FACENORMAL {i}\t0.0000\t-1.0000\t0.0000\n'
        + '\n'.join(f'\t\t\t\t*MESH_VERTEXNORMAL {idx}\t0.0000\t-1.0000\t0.0000' for idx in tri)
        for i, tri in enumerate(faces)
    )
    return f'''*3DSMAX_ASCIIEXPORT\t200
*MATERIAL_LIST {{
\t*MATERIAL_COUNT 1
\t*MATERIAL 0 {{
\t\t*MATERIAL_NAME "{material}"
\t\t*MAP_DIFFUSE {{
\t\t\t*BITMAP "q4base/{material}"
\t\t}}
\t}}
}}
*GEOMOBJECT {{
\t*NODE_NAME "vk05_quad"
\t*NODE_TM {{
\t\t*TM_ROW0 1.0 0.0 0.0
\t\t*TM_ROW1 0.0 1.0 0.0
\t\t*TM_ROW2 0.0 0.0 1.0
\t\t*TM_ROW3 0.0 0.0 0.0
\t}}
\t*MESH {{
\t\t*TIMEVALUE 0
\t\t*MESH_NUMVERTEX 4
\t\t*MESH_NUMFACES 2
\t\t*MESH_VERTEX_LIST {{
{v_lines}
\t\t}}
\t\t*MESH_FACE_LIST {{
{f_lines}
\t\t}}
\t\t*MESH_NUMTVERTEX 4
\t\t*MESH_TVERTLIST {{
{tv_lines}
\t\t}}
\t\t*MESH_NUMTVFACES 2
\t\t*MESH_TFACELIST {{
{tf_lines}
\t\t}}
\t\t*MESH_NORMALS {{
{fn_lines}
\t\t}}
\t}}
\t*MATERIAL_REF 0
}}
'''


def write_fixtures(baseoq4: Path) -> None:
    tex = baseoq4 / PREFIX
    tex.mkdir(parents=True, exist_ok=True)
    y, x = np.mgrid[0:64, 0:64]
    checker = (((x // 8) + (y // 8)) & 1).astype(np.float32)
    pat = np.zeros((64, 64, 4), dtype=np.uint8)
    pat[..., 0] = np.clip(40 + x * 3 + checker * 30, 0, 255).astype(np.uint8)
    pat[..., 1] = np.clip(45 + y * 3, 0, 255).astype(np.uint8)
    pat[..., 2] = np.clip(220 - (x + y) * 1.4, 0, 255).astype(np.uint8)
    pat[..., 3] = 255
    Image.fromarray(pat).save(tex / 'pattern.tga')

    ang_x = (x / 64.0) * 2.0 * np.pi
    ang_y = (y / 64.0) * 2.0 * np.pi
    warp = np.zeros((64, 64, 4), dtype=np.uint8)
    warp[..., 0] = np.clip((0.5 + 0.42 * np.sin(ang_x * 2.0)) * 255.0, 0, 255).astype(np.uint8)
    warp[..., 1] = np.clip((0.5 + 0.42 * np.cos(ang_y * 2.0)) * 255.0, 0, 255).astype(np.uint8)
    warp[..., 2] = 255
    warp[..., 3] = 255
    Image.fromarray(warp).save(tex / 'warp_normal.tga')

    glprogs = baseoq4 / 'glprogs'
    (glprogs / 'tests').mkdir(parents=True, exist_ok=True)
    (glprogs / 'tests/oq4_vk05_post_glsl.glslvp').write_text(POST_GLSL_VS, encoding='utf-8')
    (glprogs / 'tests/oq4_vk05_post_glsl.glslfp').write_text(POST_GLSL_FS, encoding='utf-8')
    (glprogs / 'tests/oq4_vk05_post_arb.vfp').write_text(POST_ARB_VFP, encoding='utf-8')
    (glprogs / 'tests/oq4_vk05_program_opaque.glslvp').write_text(PROGRAM_STAGE_VS, encoding='utf-8')
    (glprogs / 'tests/oq4_vk05_program_opaque.glslfp').write_text(PROGRAM_STAGE_FS, encoding='utf-8')

    models = baseoq4 / 'models/openq4/vk05_hdr'
    models.mkdir(parents=True, exist_ok=True)
    (models / 'post_quad.ase').write_text(ase_quad(f'{PREFIX}/post_glsl_depth', 95.0, 62.0), encoding='utf-8')
    (models / 'panel_quad.ase').write_text(ase_quad(f'{PREFIX}/remote_monitor', 85.0, 65.0), encoding='utf-8')

    mtr = baseoq4 / 'materials'
    mtr.mkdir(parents=True, exist_ok=True)
    (mtr / 'openq4_vk05_hdr.mtr').write_text(build_materials(), encoding='utf-8')


def remove_entities(names: list[str]) -> list[str]:
    script = '; '.join(f'${n}.hide(); ${n}.remove()' for n in names)
    return ['g_stopTime 0', f'script "{script}"', 'wait 15', 'g_stopTime 1']


def configure(manifest: dict, samples: int, backend: str) -> dict:
    # Shared base settings matching modern OpenGL and Vulkan linear HDR mode.
    defaults = dict(
        r_rendererModernVisible='1',
        r_rendererModernSubmit='1',
        r_rendererModernQuality='1',
        r_pbrMaterials='1',
        r_pbrLinearScene='1',
        r_pbrDebug='0',
        r_pbrIBL='0',
        r_rendererReflectionProbes='0',
        r_hdrToneMap='1',
        r_hdrSceneTarget='1',
        r_hdrExposure='1',
        r_hdrAutoExposure='0',
        r_hdrAutoExposureAsync='1',
        r_hdrMinExposure='1',
        r_hdrMaxExposure='1',
        r_hdrAdaptUpSpeed='16',
        r_hdrAdaptDownSpeed='16',
        r_bloom='0',
        r_bloomIntensity='0.5',
        r_bloomThreshold='0.2',
        r_bloomSoftKnee='0.3',
        r_bloomMipCount='3',
        r_bloomRadius='1.2',
        r_multiSamples=str(samples),
        r_postAA='0',
        g_renderFastNoPost='1',
        g_renderFastNoPostDirect='1',
        r_screenFraction='100',
        r_resolutionScaleMode='1',
        r_temporalAA='0',
        r_dof='0',
        r_dofAutoFocus='0',
        r_dofFocusDistance='240',
        r_dofAperture='1.4',
        r_dofMaxBlur='12',
        r_dofSamples='16',
        r_dofHighlightBoost='0',
        r_crt='0',
        r_crtAmount='0.85',
        r_crtScanlineStrength='0.55',
        r_crtMaskStrength='0.35',
        r_crtCurvature='0.02',
        r_crtChromatic='0.0',
        r_ssao='0',
        r_motionBlur='0',
        r_celShadingWorld='0',
        r_vkHDRPrepareFailure='0',
        r_shadows='1',
        r_useShadowMap='1',
        g_showHud='0',
        g_fov='90',
        com_fixedTic='1',
        g_stopTime='1',
    )
    lab.BASE.update(defaults)
    base_settings = dict(defaults)

    # Initial clean admitted linear PBR scene:
    # - Off-center overbright emissive sphere at (0, -700, 440) (400u from camera, upper half)
    # - Near lit PBR sphere at (165, -860, 340) (240u from camera, lower right, distinct depth)
    # - One point light illuminating the near PBR sphere.
    initial_setup = [
        'g_stopTime 0',
        *[f'script "${s["name"]}.hide()"' for s in manifest['stations']],
        *[f'script "${lt}.Off()"' for lt in ('key', 'blue_fill', 'warm_fill', 'lab_projector')],
        'script "$probe_warm.remove(); $probe_cool.remove()"',
        'wait 6',
        f'spawn func_static name vk05_emissive model "{lab.lab.MODEL}" '
        f'shader "{lab.lab.PREFIX}/extreme_emissive" origin "0 -700 440" angle 0 solid 0',
        f'spawn func_static name vk05_lit_pbr model "{lab.lab.MODEL}" '
        f'shader "{lab.lab.PREFIX}/data_scalar" origin "166 -860 340" angle 0 solid 0',
        'spawn light name vk05_key origin "240 -1040 460" light_radius "700 700 700" '
        '_color "1.0 0.92 0.82" noshadows 1',
        'wait 30',
        'g_stopTime 1',
    ]

    profile = {}
    post_quad_model = 'models/openq4/vk05_hdr/post_quad.ase'
    panel_quad_model = 'models/openq4/vk05_hdr/panel_quad.ase'
    sampling_pos = ' '.join(map(str, manifest['cameras']['sampling']))

    def hdr_probe(name: str, capture_linear: bool = True) -> list[str]:
        cmds = [
            f'echo "VK05_CASE_{name}_BEGIN"',
            'gfxInfo',
        ]
        if backend == 'vk':
            cmds.append('rendererVulkanHDRInfo')
        if capture_linear:
            cmds.append(f'screenshot linear "screenshots/vk05-{name}.pfm"')
        cmds.append(f'echo "VK05_CASE_{name}_END"')
        return cmds

    def add(name: str, overrides: dict | None = None, commands: list[str] | None = None,
            expect_linear: bool = True, expect_reason: str = 'complete',
            capture_linear: bool = True, expect_extent: tuple[int, int] = (1280, 800),
            reference: str | None = None) -> None:
        settings = {**base_settings, **(overrides or {})}
        cmds = list(commands or [])
        cmds += ['wait 20'] + hdr_probe(name, capture_linear=capture_linear)
        profile['vk05-hdr-' + name] = dict(
            name=name,
            settings=settings,
            commands=cmds,
            expectLinear=expect_linear,
            expectReason=expect_reason,
            captureLinear=capture_linear,
            expectExtent=list(expect_extent),
            reference='vk05-hdr-' + reference if reference else None,
        )

    # 1. Clean baseline admitted linear PBR view
    add('baseline_linear', commands=initial_setup)

    # 2. Authored GLSL SS_POST_PROCESS (_currentRender + _currentDepth chained helper), direct
    add(
        'authored_post_glsl_direct',
        commands=[
            'g_stopTime 0',
            f'spawn func_static name vk05_post_quad model "{post_quad_model}" '
            f'shader "{PREFIX}/post_glsl_depth" origin "-30 -910 380" angle 0 solid 0',
            'wait 20',
            'g_stopTime 1',
        ],
    )

    # 3. Authored GLSL SS_POST_PROCESS + SMAA 1x Ultra + bloom + bounded auto-exposure
    add(
        'authored_post_glsl_smaa_bloom',
        overrides=dict(
            r_postAA='3',
            g_renderFastNoPost='0',
            g_renderFastNoPostDirect='0',
            r_bloom='1',
            r_hdrAutoExposure='1',
            r_hdrMinExposure='0.75',
            r_hdrMaxExposure='0.75',
        ),
    )

    # 4. Authored ARB SS_POST_PROCESS (_currentRender warp) + bloom
    add(
        'authored_post_arb_bloom',
        overrides=dict(r_bloom='1'),
        commands=[
            *remove_entities(['vk05_post_quad']),
            'g_stopTime 0',
            f'spawn func_static name vk05_post_quad model "{post_quad_model}" '
            f'shader "{PREFIX}/post_arb_warp" origin "-30 -910 380" angle 0 solid 0',
            'wait 20',
            'g_stopTime 1',
        ],
    )

    # 5. Authored GLSL SS_POST_PROCESS at 75% scaled scene extent + bloom
    add(
        'authored_post_glsl_scaled_75',
        overrides=dict(r_bloom='1', r_screenFraction='75'),
        commands=[
            *remove_entities(['vk05_post_quad']),
            'g_stopTime 0',
            f'spawn func_static name vk05_post_quad model "{post_quad_model}" '
            f'shader "{PREFIX}/post_glsl_depth" origin "-30 -910 380" angle 0 solid 0',
            'wait 20',
            'g_stopTime 1',
        ],
        expect_extent=(960, 600),
    )

    # 6. HDR-off PBR preview + authored GLSL SS_POST_PROCESS + in-frame envshot
    add(
        'authored_post_preview_hdr_off',
        overrides=dict(r_hdrToneMap='0'),
        commands=[
            'wait 15',
            'echo "VK05_PREVIEW_ENVSHOT_BEGIN"',
            'envshot "vk05_preview256" 256 1',
            'echo "VK05_PREVIEW_ENVSHOT_END"',
            'wait 15',
        ],
        expect_linear=False,
        expect_reason='preview',
        capture_linear=True,
    )

    # 7. Engine post: Depth of Field on admitted linear PBR view + bloom
    add(
        'engine_post_dof',
        overrides=dict(r_dof='1', r_bloom='1'),
        commands=remove_entities(['vk05_post_quad']),
    )

    # 8. Engine post: CRT scanline + mask + curvature + chromatic aberration pass
    #    directly over baseline_linear so exact shader output can be verified
    #    independent of startup backEnd.frameCount phase.
    add(
        'engine_post_crt',
        overrides=dict(r_crt='1', r_bloom='0', r_crtChromatic='0.15'),
    )

    # 9. Engine post: TAA at 75% scaled extent + bloom on admitted linear PBR view
    add(
        'engine_post_taa_scaled_75',
        overrides=dict(r_temporalAA='1', r_screenFraction='75', r_bloom='1'),
        expect_extent=(960, 600),
    )

    # 10-12. Declined post-effect combinations: clean whole-view fallback on Vulkan
    add('declined_ssao', overrides=dict(r_ssao='1', r_ssaoRadius='24', r_ssaoIntensity='1.5'),
        expect_linear=False, expect_reason='post-combination')
    add('declined_motion_blur', overrides=dict(r_motionBlur='1'),
        expect_linear=False, expect_reason='post-combination')
    add('declined_cel_ink', overrides=dict(r_celShadingWorld='1'),
        expect_linear=False, expect_reason='post-combination')

    # 13. Out-of-frame larger-than-window envshot (1024x1024 > 800 window height)
    #     plus in-frame 256x256 envshot on admitted linear PBR view with bloom.
    add(
        'capture_envshot_outofframe_1024',
        overrides=dict(r_bloom='1'),
        commands=[
            'wait 15',
            'echo "VK05_ENVSHOT_BEGIN"',
            'envshot "vk05_cube256" 256 1',
            'envshot "vk05_cube1024" 1024 1',
            'echo "VK05_ENVSHOT_END"',
            'wait 15',
        ],
    )

    # 14. Mixed-axis tiled captures: narrow-tall (640x1000) and wide-short (1920x600)
    add(
        'capture_mixed_axis_tiled',
        overrides=dict(r_bloom='1'),
        commands=[
            'wait 15',
            'echo "VK05_MIXED_TILED_BEGIN"',
            'screenshot 640 1000',
            'screenshot 1920 600',
            'echo "VK05_MIXED_TILED_END"',
            'wait 15',
        ],
    )

    # 15. Partial-tile 1920x1200 capture with bloom + SMAA 1x Ultra + authored GLSL SS_POST_PROCESS
    add(
        'capture_tiled_authored_post_1920x1200',
        overrides=dict(r_bloom='1', r_postAA='3', g_renderFastNoPost='0', g_renderFastNoPostDirect='0'),
        commands=[
            'g_stopTime 0',
            f'spawn func_static name vk05_post_quad model "{post_quad_model}" '
            f'shader "{PREFIX}/post_glsl_depth" origin "-30 -910 380" angle 0 solid 0',
            'wait 20',
            'g_stopTime 1',
            'echo "VK05_POST_TILED_BEGIN"',
            'screenshot 1920 1200',
            'echo "VK05_POST_TILED_END"',
            'wait 15',
        ],
    )

    # 16. Complex view composition: remoteRenderMap security monitor at 100% scale
    add(
        'subview_remote_100',
        commands=[
            *remove_entities(['vk05_post_quad']),
            'g_stopTime 0',
            'spawn func_cameraview name vk05_cam origin "0 -950 440" angle 90 fov 70',
            f'spawn func_static name vk05_panel model "{panel_quad_model}" '
            f'shader "{PREFIX}/remote_monitor" origin "-135 -840 365" angle 0 solid 0 cameraTarget vk05_cam',
            'wait 25',
            'g_stopTime 1',
        ],
        expect_linear=False,
        expect_reason='ambient-stage',
    )

    # 17. Complex view composition: remoteRenderMap security monitor at 75% scale
    add(
        'subview_remote_75',
        overrides=dict(r_screenFraction='75'),
        expect_linear=False,
        expect_reason='ambient-stage',
        expect_extent=(960, 600),
    )

    # 18. Complex view composition: mirrorRenderMap subview at 100% scale
    add(
        'subview_mirror_100',
        commands=[
            *remove_entities(['vk05_panel', 'vk05_cam']),
            'g_stopTime 0',
            f'spawn func_static name vk05_panel model "{panel_quad_model}" '
            f'shader "{PREFIX}/mirror_quad" origin "-135 -840 365" angle 0 solid 0',
            'wait 25',
            'g_stopTime 1',
        ],
        expect_linear=False,
        expect_reason='transparency',
    )

    # 19. Material fallback: opaque authored program-stage + classic modulate blend
    add(
        'declined_material_fallback',
        commands=[
            *remove_entities(['vk05_panel']),
            'g_stopTime 0',
            f'spawn func_static name vk05_panel model "{panel_quad_model}" '
            f'shader "{PREFIX}/declined_program_opaque" origin "-135 -840 365" angle 0 solid 0',
            f'spawn func_static name vk05_modulate model "{panel_quad_model}" '
            f'shader "{PREFIX}/declined_modulate_blend" origin "-135 -830 250" angle 0 solid 0',
            'wait 25',
            'g_stopTime 1',
        ],
        expect_linear=False,
        expect_reason='program-stage',
    )

    # 20. Runtime exposure discontinuities (domain flips, prepare faults 1/2/3,
    #     camera teleport > 256u, 90-degree turn, FOV jump).
    info_cmd = 'rendererVulkanHDRInfo' if backend == 'vk' else 'gfxInfo'
    discontinuity_cmds = [
        *remove_entities(['vk05_panel', 'vk05_modulate']),
        'wait 25',
        'echo "VK05_DISC_BASE_BEGIN"', info_cmd, 'echo "VK05_DISC_BASE_END"',
    ]
    if backend == 'vk':
        discontinuity_cmds += [
            'set r_vkHDRPrepareFailure 1', 'wait 15',
            'echo "VK05_DISC_FAULT1_BEGIN"', 'rendererVulkanHDRInfo',
            'screenshot linear "screenshots/vk05-disc-fault1.pfm"',
            'echo "VK05_DISC_FAULT1_END"',
            'set r_vkHDRPrepareFailure 2', 'wait 15',
            'echo "VK05_DISC_FAULT2_BEGIN"', 'rendererVulkanHDRInfo', 'echo "VK05_DISC_FAULT2_END"',
            'set r_vkHDRPrepareFailure 3', 'wait 15',
            'echo "VK05_DISC_FAULT3_BEGIN"', 'rendererVulkanHDRInfo', 'echo "VK05_DISC_FAULT3_END"',
            'set r_vkHDRPrepareFailure 0', 'wait 20',
            'echo "VK05_DISC_RESUME_BEGIN"', 'rendererVulkanHDRInfo', 'echo "VK05_DISC_RESUME_END"',
        ]
    discontinuity_cmds += [
        # Camera teleport > 256 units (from y=-1100 to y=-760, delta=340)
        'setviewpos 0 -760 380 0 90 0', 'wait 20',
        'echo "VK05_DISC_TELEPORT_BEGIN"', info_cmd, 'echo "VK05_DISC_TELEPORT_END"',
        # Camera snap turn 90 degrees (yaw 90 -> 0, dot=0 < 0.7071)
        'setviewpos 0 -760 380 0 0 0', 'wait 20',
        'echo "VK05_DISC_TURN_BEGIN"', info_cmd, 'echo "VK05_DISC_TURN_END"',
        # FOV jump > 1 degree (90 -> 45)
        'set g_fov 45', 'wait 20',
        'echo "VK05_DISC_FOV_BEGIN"', info_cmd, 'echo "VK05_DISC_FOV_END"',
        # Restore camera & FOV
        'set g_fov 90',
        f'setviewpos {sampling_pos}',
        'wait 20',
    ]
    add(
        'exposure_discontinuities_and_faults',
        overrides=dict(
            r_bloom='1',
            r_hdrAutoExposure='1',
            r_hdrMinExposure='0.1',
            r_hdrMaxExposure='4.0',
            r_hdrAdaptUpSpeed='16',
            r_hdrAdaptDownSpeed='16',
        ),
        commands=discontinuity_cmds,
    )

    # 21. Exact full-frame and PFM restoration to baseline_linear
    add('restored_linear', reference='baseline_linear')

    return profile


def parse_fields(section: str, prefix: str) -> dict[str, str]:
    line = next((ln for ln in section.splitlines() if ln.startswith(prefix)), '')
    return dict(re.findall(r'(\w+)=([^\s]+)', line))


def extract_section(log: str, tag: str) -> str:
    begin = f'{tag}_BEGIN'
    end = f'{tag}_END'
    if begin not in log or end not in log:
        return ''
    return log.split(begin, 1)[1].split(end, 1)[0]


def written_shots(section: str) -> list[str]:
    clean = re.sub(r'\^[0-9]', '', section)
    return re.findall(r'^Wrote (\S+\.(?:tga|png|jpg))\s*$', clean, re.M)


def check_tiled_image(path: Path, expected_size: tuple[int, int]) -> tuple[dict, list[str]]:
    errors = []
    img = np.asarray(Image.open(path).convert('RGB'), dtype=np.int16)
    h, w = img.shape[:2]
    info = dict(path=str(path.name), size=[w, h], sha256=lab.digest(path))
    if (w, h) != expected_size:
        errors.append(f'{path.name}: expected {expected_size[0]}x{expected_size[1]}, got {w}x{h}')
        return info, errors
    parts = tiled_cap.tiles(img, w, h)
    info['tiles'] = sorted(parts)
    # Check non-zero content and that distinct full tiles aren't copies
    nonzero = int(np.count_nonzero(img.max(axis=2) > 4))
    info['nonzeroPixels'] = nonzero
    if nonzero < 1000:
        errors.append(f'{path.name}: nearly black capture ({nonzero} lit pixels)')
    full = {k: v for k, v in parts.items() if v.shape[:2] == (tiled_cap.WINDOW[1], tiled_cap.WINDOW[0])}
    keys = sorted(full)
    for i, a in enumerate(keys):
        for b in keys[i + 1:]:
            changed = int(np.count_nonzero(np.abs(full[a] - full[b]).max(axis=2) > 2))
            if changed < 500:
                errors.append(f'{path.name}: tiles {a} and {b} appear repeated ({changed} changed px)')
    return info, errors


def sample_bilinear_gl(img: np.ndarray, u: np.ndarray, v: np.ndarray) -> np.ndarray:
    """Bilinear sample of top-down image using GL UV (0,0 = bottom-left)."""
    h, w = img.shape[:2]
    x = np.clip(u * w - 0.5, 0.0, w - 1.0)
    y = np.clip((1.0 - v) * h - 0.5, 0.0, h - 1.0)
    x0 = np.floor(x).astype(np.int32)
    y0 = np.floor(y).astype(np.int32)
    x1 = np.minimum(x0 + 1, w - 1)
    y1 = np.minimum(y0 + 1, h - 1)
    fx = (x - x0)[..., None]
    fy = (y - y0)[..., None]
    c00 = img[y0, x0]
    c10 = img[y0, x1]
    c01 = img[y1, x0]
    c11 = img[y1, x1]
    return (c00 * (1.0 - fx) + c10 * fx) * (1.0 - fy) + (c01 * (1.0 - fx) + c11 * fx) * fy


def verify_crt_against_baseline(base_rgb: np.ndarray, crt_rgb: np.ndarray,
                                amount: float = 0.85, scanline: float = 0.55,
                                mask: float = 0.35, curvature: float = 0.02,
                                chroma: float = 0.15) -> dict:
    """Reproduce crt.fs / post_crt.frag on baseline_linear and solve frameCount."""
    h, w = base_rgb.shape[:2]
    src = base_rgb.astype(np.float32) / 255.0
    obs = crt_rgb.astype(np.float32)

    xs = np.arange(w, dtype=np.float32) + 0.5
    ys_gl = (h - 1 - np.arange(h, dtype=np.float32)) + 0.5
    base_u = (xs / w)[None, :]
    base_v = (ys_gl / h)[:, None]

    # WarpUV + ScreenMask (exact match to crt.fs / post_crt.frag)
    cx = base_u * 2.0 - 1.0
    cy = base_v * 2.0 - 1.0
    cx2 = cx * cx
    cy2 = cy * cy
    wx = cx * (1.0 + cy2 * (curvature * 1.6)) * (1.0 + cy2 * (curvature * 0.25))
    wy = cy * (1.0 + cx2 * (curvature * 1.6)) * (1.0 + cx2 * (curvature * 0.20))
    wu = wx * 0.5 + 0.5
    wv = wy * 0.5 + 0.5

    def smoothstep0(edge1: float, val: np.ndarray) -> np.ndarray:
        t = np.clip(val / edge1, 0.0, 1.0)
        return t * t * (3.0 - 2.0 * t)

    ex = np.minimum(wu, 1.0 - wu)
    ey = np.minimum(wv, 1.0 - wv)
    screen_mask = smoothstep0(0.018, ex) * smoothstep0(0.018, ey)

    inv_w = 1.0 / w
    inv_h = 1.0 / h
    beam = (
        sample_bilinear_gl(src, wu - 2.0 * inv_w, wv) * 0.08
        + sample_bilinear_gl(src, wu - inv_w, wv) * 0.22
        + sample_bilinear_gl(src, wu, wv) * 0.40
        + sample_bilinear_gl(src, wu + inv_w, wv) * 0.22
        + sample_bilinear_gl(src, wu + 2.0 * inv_w, wv) * 0.08
    )
    rx = wu - 0.5
    ry = wv - 0.5
    spread = 1.0 + np.sqrt(rx * rx + ry * ry) * 2.25
    du = chroma * inv_w * spread
    dv = chroma * inv_h * 0.35 * spread
    chroma_col = np.empty_like(beam)
    chroma_col[..., 0] = sample_bilinear_gl(src, wu + du, wv + dv)[..., 0]
    chroma_col[..., 1] = beam[..., 1]
    chroma_col[..., 2] = sample_bilinear_gl(src, wu - du, wv - dv)[..., 2]
    mix_f = min(max(chroma * 0.35, 0.0), 0.35)
    crt_base = beam * (1.0 - mix_f) + chroma_col * mix_f
    luma = crt_base[..., 0] * 0.2126 + crt_base[..., 1] * 0.7152 + crt_base[..., 2] * 0.0722

    # Phosphor triad + slot mask
    col_mod = np.floor(xs) % 3.0
    triad = np.empty((w, 3), dtype=np.float32)
    triad[col_mod < 0.5] = (1.18, 0.80, 0.80)
    triad[(col_mod >= 0.5) & (col_mod < 1.5)] = (0.80, 1.18, 0.80)
    triad[col_mod >= 1.5] = (0.80, 0.80, 1.18)
    slot = np.where((np.floor(ys_gl) % 2.0) < 0.5, 1.0, 0.94).astype(np.float32)
    phosphor = 1.0 + (triad[None, :, :] * slot[:, None, None] - 1.0) * mask
    edge = (wu * 2.0 - 1.0) ** 2 + (wv * 2.0 - 1.0) ** 2
    vignette = np.clip(1.0 - edge * 0.22, 0.0, 1.0)
    pre_clock = crt_base * phosphor * screen_mask[..., None]
    dark_floor = 0.22 + luma * 0.35

    # Solve integer frameCount on the bright rows around y=340..460, x=560..680
    roi = (slice(340, 460), slice(560, 680))
    y_roi = ys_gl[roi[0], None]
    best_frame = 0
    best_mae = 1e9
    for frame in range(0, 1200):
        t = frame / 60.0
        phase = y_roi * 3.14159265 + np.sin(t * 7.0) * 0.35
        wave = 0.5 + 0.5 * np.cos(phase)
        wave = wave * wave
        scan = 1.0 + (dark_floor[roi] + (1.0 - dark_floor[roi]) * wave - 1.0) * scanline
        shimmer = 0.985 + 0.015 * np.sin(y_roi * 0.35 + t * 11.0)
        vig_shim = 1.0 + (vignette[roi] * shimmer - 1.0) * 0.85
        pred = pre_clock[roi] * (scan * vig_shim)[..., None]
        final = src[roi] * (1.0 - amount) + pred * amount
        final = np.where(screen_mask[roi][..., None] > 0.0, np.clip(final, 0.0, 1.0), 0.0) * 255.0
        mae = float(np.abs(final - obs[roi]).mean())
        if mae < best_mae:
            best_mae = mae
            best_frame = frame

    # Evaluate full 1280x800 frame at solved frameCount
    t = best_frame / 60.0
    phase = ys_gl[:, None] * 3.14159265 + np.sin(t * 7.0) * 0.35
    wave = 0.5 + 0.5 * np.cos(phase)
    wave = wave * wave
    scan = 1.0 + (dark_floor + (1.0 - dark_floor) * wave - 1.0) * scanline
    shimmer = 0.985 + 0.015 * np.sin(ys_gl[:, None] * 0.35 + t * 11.0)
    vig_shim = 1.0 + (vignette * shimmer - 1.0) * 0.85
    pred = pre_clock * (scan * vig_shim)[..., None]
    final = src * (1.0 - amount) + pred * amount
    final = np.where(screen_mask[..., None] > 0.0, np.clip(final, 0.0, 1.0), 0.0) * 255.0
    diff = np.abs(np.rint(final) - obs).max(axis=2)
    return dict(
        solvedFrame=best_frame,
        maxDiff=int(diff.max()),
        over2Pixels=int(np.count_nonzero(diff > 2)),
        over3Pixels=int(np.count_nonzero(diff > 3)),
        meanAbsError=float(diff.mean()),
    )


def qualify(report: dict, profile: dict, backend: str, samples: int, output_dir: Path) -> dict:
    failures, checks, images, pfms = [], {}, {}, {}
    extra_files: dict[str, dict[str, str]] = {}
    if not report.get('complete') or not report.get('runtimeUnchanged'):
        failures.append('incomplete capture sequence or changed runtime')
    rows = {row['case']: row for row in report['results']}
    if set(rows) != set(profile):
        failures.append('captured case set differs from profile')
        return dict(status='fail', failures=failures, checks=checks, extraFiles=extra_files)

    baseoq4 = output_dir / 'batch/baseoq4'
    full_log = Path(next(iter(rows.values()))['log']).read_text(errors='replace')

    for full_name, spec in profile.items():
        name = spec['name']
        row = rows[full_name]
        if row['failures'] or row['diagnostics']:
            failures.append(f'{name}: failures={row["failures"]} diagnostics={row["diagnostics"]}')
            continue
        rgb = np.asarray(Image.open(row['screenshot']).convert('RGB'))
        images[name] = rgb
        section = extract_section(full_log, f'VK05_CASE_{name}')
        if not section:
            failures.append(f'{name}: missing case telemetry markers')
            continue

        pfm_path = baseoq4 / f'screenshots/vk05-{name}.pfm'
        entry: dict = {}

        if backend == 'vk':
            hdr = parse_fields(section, 'Vulkan HDR:')
            owner = parse_fields(section, 'Vulkan HDR scene ownership:')
            preview = parse_fields(section, 'Vulkan PBR preview:')
            entry['hdr'] = hdr
            entry['ownership'] = owner
            entry['preview'] = preview
            if spec['expectLinear']:
                if owner.get('committed') != '1' or owner.get('reason') != 'complete':
                    failures.append(f'{name}: Vulkan did not commit linear HDR ({owner})')
                if hdr.get('linearScene') != '1' or hdr.get('sceneFormat') != 'RGBA16F':
                    failures.append(f'{name}: Vulkan HDR state mismatch ({hdr})')
                exp_ext = f'{spec["expectExtent"][0]}x{spec["expectExtent"][1]}'
                if hdr.get('extent') != exp_ext:
                    failures.append(f'{name}: expected extent {exp_ext}, got {hdr.get("extent")}')
            elif spec['expectReason'] == 'preview':
                if preview.get('committed') != '1' or preview.get('reason') != 'complete':
                    failures.append(f'{name}: Vulkan PBR preview did not commit ({preview})')
                if owner.get('committed') != '0':
                    failures.append(f'{name}: linear HDR unexpectedly committed in preview ({owner})')
            else:
                if owner.get('committed') != '0' or owner.get('reason') != spec['expectReason']:
                    failures.append(
                        f'{name}: expected decline {spec["expectReason"]}, got {owner}'
                    )
        else:
            hdr_state = row.get('hdrState', {})
            entry['hdrState'] = hdr_state
            if spec['expectLinear'] and hdr_state.get('linear') != 1:
                failures.append(f'{name}: OpenGL reference did not own linear HDR ({hdr_state})')
            if spec['expectReason'] == 'preview' and hdr_state.get('linear') == 1:
                failures.append(f'{name}: OpenGL unexpectedly linear in HDR-off preview ({hdr_state})')

        # PFM linear capture contract
        expect_pfm = spec['expectLinear'] if backend == 'vk' else (
            spec['expectLinear'] and spec['name'] not in ('declined_ssao', 'declined_motion_blur', 'declined_cel_ink')
        )
        if spec['captureLinear']:
            if expect_pfm:
                if not pfm_path.is_file():
                    failures.append(f'{name}: expected linear PFM {pfm_path.name} missing')
                else:
                    pfm_rgb = linear_cap.read_pfm(pfm_path)
                    pfms[name] = pfm_rgb
                    ph, pw = pfm_rgb.shape[:2]
                    entry['pfm'] = dict(
                        extent=[pw, ph],
                        peak=float(pfm_rgb.max()),
                        sha256=lab.digest(pfm_path),
                    )
                    if [pw, ph] != spec['expectExtent']:
                        failures.append(f'{name}: PFM extent {pw}x{ph} != {spec["expectExtent"]}')
                    if float(pfm_rgb.max()) <= 1.05:
                        failures.append(f'{name}: PFM peak {pfm_rgb.max():.3f} lost overbright HDR radiance')
            elif backend == 'vk' or not spec['expectLinear']:
                if backend == 'vk':
                    rejected = (not pfm_path.exists()) and (
                        'screenshot linear: no completed modern HDR scene' in section
                    )
                    entry['pfmRejected'] = rejected
                    if not rejected:
                        failures.append(f'{name}: declined/preview view failed to reject linear PFM')

        # Off-center emissive orientation proof on baseline_linear
        if name == 'baseline_linear':
            bright = rgb.max(axis=2) > 200
            bright[:, :450] = False
            bright[:, 830:] = False
            ys, _ = np.nonzero(bright)
            cy = float(ys.mean()) if len(ys) else float('nan')
            entry['emissiveCentroidY'] = cy
            if not (250.0 <= cy <= 370.0):
                failures.append(f'baseline_linear: off-center emissive centroidY={cy:.1f} suggests orientation defect')

        # Authored post proof: visible change over baseline + unchanged linear PFM!
        if name == 'authored_post_glsl_direct' and 'baseline_linear' in images:
            diff_vs_base = np.abs(rgb.astype(np.int16) - images['baseline_linear'].astype(np.int16)).max(axis=2)
            changed = int(np.count_nonzero(diff_vs_base > 8))
            entry['changedVsBaseline'] = changed
            if changed < 20000:
                failures.append(f'authored_post_glsl_direct: post quad did not visibly modify frame ({changed} px)')
            if 'baseline_linear' in pfms and name in pfms:
                pfm_same = bool(np.array_equal(pfms['baseline_linear'], pfms[name]))
                entry['pfmUnchangedByPost'] = pfm_same
                if not pfm_same:
                    failures.append('authored_post_glsl_direct: post-process surface leaked into pre-tonemap linear PFM')

        if name == 'authored_post_arb_bloom' and 'baseline_linear' in images:
            diff = np.abs(rgb.astype(np.int16) - images['baseline_linear'].astype(np.int16)).max(axis=2)
            changed = int(np.count_nonzero(diff > 8))
            entry['changedVsBaseline'] = changed
            if changed < 20000:
                failures.append(f'authored_post_arb_bloom: ARB post quad did not visibly modify frame ({changed} px)')

        if name == 'engine_post_dof' and 'baseline_linear' in images:
            diff = np.abs(rgb.astype(np.int16) - images['baseline_linear'].astype(np.int16)).max(axis=2)
            changed = int(np.count_nonzero(diff > 4))
            entry['changedVsBaseline'] = changed
            if changed < 5000:
                failures.append(f'engine_post_dof: DOF did not visibly blur far emissive sphere ({changed} px)')

        if name == 'engine_post_crt' and 'baseline_linear' in images:
            diff = np.abs(rgb.astype(np.int16) - images['baseline_linear'].astype(np.int16)).max(axis=2)
            changed = int(np.count_nonzero(diff > 4))
            entry['changedVsBaseline'] = changed
            if changed < 20000:
                failures.append(f'engine_post_crt: CRT pass did not visibly modify frame ({changed} px)')
            crt_check = verify_crt_against_baseline(images['baseline_linear'], rgb)
            entry['crtShaderModel'] = crt_check
            if crt_check['over3Pixels'] > 0:
                failures.append(
                    f'engine_post_crt: CRT shader output disagreed with crt.fs model '
                    f'(max={crt_check["maxDiff"]}, over3={crt_check["over3Pixels"]})'
                )

        # HDR-off PBR preview in-frame 256x256 envshot
        if name == 'authored_post_preview_hdr_off':
            face_checks = {}
            extra_files[name] = {}
            for face in CUBE_FACES:
                rel = f'env/vk05_preview256_{face}.tga'
                p = baseoq4 / rel
                if not p.is_file():
                    failures.append(f'{name}: missing preview cubemap face {rel}')
                    continue
                im = np.asarray(Image.open(p).convert('RGB'))
                if im.shape[:2] != (256, 256):
                    failures.append(f'{name}: {rel} size {im.shape[1]}x{im.shape[0]} != 256x256')
                face_checks[f'vk05_preview256_{face}'] = dict(size=[im.shape[1], im.shape[0]], sha256=lab.digest(p))
                extra_files[name][f'vk05_preview256_{face}'] = rel
            entry['previewEnvshot'] = face_checks

        # Out-of-frame envshot (256x256 + 1024x1024)
        if name == 'capture_envshot_outofframe_1024':
            env_dir = baseoq4 / 'env'
            face_checks = {}
            extra_files[name] = {}
            for tag, sz in (('vk05_cube256', 256), ('vk05_cube1024', 1024)):
                for face in CUBE_FACES:
                    rel = f'env/{tag}_{face}.tga'
                    p = baseoq4 / rel
                    if not p.is_file():
                        failures.append(f'{name}: missing cubemap face {rel}')
                        continue
                    im = np.asarray(Image.open(p).convert('RGB'))
                    if im.shape[:2] != (sz, sz):
                        failures.append(f'{name}: {rel} size {im.shape[1]}x{im.shape[0]} != {sz}x{sz}')
                    face_checks[f'{tag}_{face}'] = dict(size=[im.shape[1], im.shape[0]], sha256=lab.digest(p))
                    extra_files[name][f'{tag}_{face}'] = rel
            # Verify 4x downsampled 1024x1024 matches 256x256 on non-bloomed faces
            # (+X, -Y, +Z), and that the +Y face preserves the bright emissive
            # sphere centroid in both resolutions (bloom radius scales with mip
            # resolution, so +Y halo size intentionally differs between 256 and 1024).
            for check_face in ('px', 'ny', 'pz'):
                p1024 = env_dir / f'vk05_cube1024_{check_face}.tga'
                p256 = env_dir / f'vk05_cube256_{check_face}.tga'
                if p1024.is_file() and p256.is_file():
                    a = np.asarray(Image.open(p1024).convert('RGB'), dtype=np.float32)
                    b = np.asarray(Image.open(p256).convert('RGB'), dtype=np.float32)
                    reduced = a.reshape(256, 4, 256, 4, 3).mean(axis=(1, 3))
                    corr = float(np.corrcoef(reduced.ravel(), b.ravel())[0, 1])
                    face_checks[f'{check_face}_4x_correlation'] = corr
                    if not np.isfinite(corr) or corr < 0.98:
                        failures.append(f'{name}: 1024x1024 {check_face} cube face disagreed with 256x256 (corr={corr:.4f})')
            py1024 = env_dir / 'vk05_cube1024_py.tga'
            py256 = env_dir / 'vk05_cube256_py.tga'
            if py1024.is_file() and py256.is_file():
                a = np.asarray(Image.open(py1024).convert('RGB'))
                b = np.asarray(Image.open(py256).convert('RGB'))
                ay, ax = np.nonzero(a.max(axis=2) > 200)
                by, bx = np.nonzero(b.max(axis=2) > 200)
                if len(ay) < 10000 or len(by) < 1000:
                    failures.append(f'{name}: +Y cube face missing bright emissive/bloom signal')
                else:
                    ac = (float(ax.mean()) / 4.0, float(ay.mean()) / 4.0)
                    bc = (float(bx.mean()), float(by.mean()))
                    cdist = float(np.hypot(ac[0] - bc[0], ac[1] - bc[1]))
                    face_checks['py_centroid_delta_256'] = cdist
                    if cdist > 6.0:
                        failures.append(f'{name}: +Y cube face centroid shifted by {cdist:.2f}px (1024={ac}, 256={bc})')
            entry['envshot'] = face_checks

        # Mixed-axis tiled captures (640x1000, 1920x600)
        if name == 'capture_mixed_axis_tiled':
            sec = extract_section(full_log, 'VK05_MIXED_TILED')
            shots = written_shots(sec)
            extra_files[name] = {}
            if len(shots) != 2:
                failures.append(f'{name}: expected 2 mixed-axis captures, found {shots}')
            else:
                mixed_info = {}
                for (w, h), rel in zip(((640, 1000), (1920, 600)), shots):
                    info, errs = check_tiled_image(baseoq4 / rel, (w, h))
                    mixed_info[f'{w}x{h}'] = info
                    extra_files[name][f'{w}x{h}'] = rel
                    failures.extend(f'{name}: {e}' for e in errs)
                entry['mixedTiled'] = mixed_info

        # Tiled 1920x1200 with bloom + SMAA + authored GLSL post
        if name == 'capture_tiled_authored_post_1920x1200':
            sec = extract_section(full_log, 'VK05_POST_TILED')
            shots = written_shots(sec)
            extra_files[name] = {}
            if len(shots) != 1:
                failures.append(f'{name}: expected 1 tiled post capture, found {shots}')
            else:
                info, errs = check_tiled_image(baseoq4 / shots[0], (1920, 1200))
                entry['postTiled'] = info
                extra_files[name]['1920x1200'] = shots[0]
                failures.extend(f'{name}: {e}' for e in errs)

        # Runtime exposure discontinuities & prepare faults (Vulkan contract)
        if name == 'exposure_discontinuities_and_faults' and backend == 'vk':
            tags = ('BASE', 'FAULT1', 'FAULT2', 'FAULT3', 'RESUME', 'TELEPORT', 'TURN', 'FOV')
            disc = {}
            gens = {}
            for t in tags:
                s = extract_section(full_log, f'VK05_DISC_{t}')
                h_fields = parse_fields(s, 'Vulkan HDR:')
                o_fields = parse_fields(s, 'Vulkan HDR scene ownership:')
                disc[t] = dict(hdr=h_fields, owner=o_fields)
                if 'generation' in h_fields:
                    gens[t] = int(h_fields['generation'])
            entry['discontinuities'] = disc
            expected_reasons = {
                'BASE': ('1', 'complete'),
                'FAULT1': ('0', 'exposure-resources'),
                'FAULT2': ('0', 'bloom-resources'),
                'FAULT3': ('0', 'output-resources'),
                'RESUME': ('1', 'complete'),
                'TELEPORT': ('1', 'complete'),
                'TURN': ('1', 'complete'),
                'FOV': ('1', 'complete'),
            }
            for t, (comm, rsn) in expected_reasons.items():
                own = disc[t]['owner']
                if own.get('committed') != comm or own.get('reason') != rsn:
                    failures.append(f'discontinuity/{t}: expected committed={comm} reason={rsn}, got {own}')
            fault1_pfm = baseoq4 / 'screenshots/vk05-disc-fault1.pfm'
            if fault1_pfm.exists():
                failures.append('discontinuity/FAULT1: linear PFM was not rejected during resource prepare fault')
            # Verify exposure generation incremented across domain flips AND each camera/FOV cut
            req_order = [
                ('BASE', 'FAULT1', 'enter fault domain'),
                ('FAULT3', 'RESUME', 'return to linear domain'),
                ('RESUME', 'TELEPORT', 'camera teleport > 256u'),
                ('TELEPORT', 'TURN', '90-deg camera snap turn'),
                ('TURN', 'FOV', 'FOV jump 90->45'),
            ]
            for a, b, label in req_order:
                if a not in gens or b not in gens or not (gens[b] > gens[a]):
                    failures.append(f'discontinuity/{label}: generation did not advance ({a}={gens.get(a)} -> {b}={gens.get(b)})')

        # Exact full-frame and PFM restoration
        if spec['reference']:
            ref_name = profile[spec['reference']]['name']
            if ref_name in images:
                diff = np.abs(rgb.astype(np.int16) - images[ref_name].astype(np.int16)).max(axis=2)
                max_d = int(diff.max())
                diff_px = int(np.count_nonzero(diff > 0))
                entry['restoration'] = dict(reference=ref_name, maxDiff=max_d, differingPixels=diff_px)
                if max_d != 0:
                    failures.append(f'{name}: full-frame restoration differed from {ref_name} (max={max_d}, px={diff_px})')
            if ref_name in pfms and name in pfms:
                pfm_eq = bool(np.array_equal(pfms[ref_name], pfms[name]))
                entry['pfmRestorationExact'] = pfm_eq
                if not pfm_eq:
                    failures.append(f'{name}: PFM linear restoration differed from {ref_name}')

        checks[name] = entry

    return dict(
        status='fail' if failures else 'pass',
        failures=failures,
        checks=checks,
        extraFiles=extra_files,
    )


def compare_reports(gl_path: Path, vk_path: Path, tolerance: int = 2) -> dict:
    gl = json.loads(gl_path.read_text(encoding='utf-8'))
    vk = json.loads(vk_path.read_text(encoding='utf-8'))
    failures, checks = [], {}
    for label, rep in (('gl', gl), ('vk', vk)):
        if rep.get('vk05Proof', {}).get('status') != 'pass':
            failures.append(f'{label}: independent VK-05 proof failed')
    for key in ('runtimeSHA256', 'compiledMapSHA256'):
        if gl.get(key) != vk.get(key):
            failures.append('different ' + key)

    gl_rows = {r['case'].removeprefix('vk05-hdr-'): r for r in gl['results']}
    vk_rows = {r['case'].removeprefix('vk05-hdr-'): r for r in vk['results']}
    gl_root = gl_path.resolve().parent / 'batch/baseoq4'
    vk_root = vk_path.resolve().parent / 'batch/baseoq4'
    gl_extra = gl.get('vk05Proof', {}).get('extraFiles', {})
    vk_extra = vk.get('vk05Proof', {}).get('extraFiles', {})

    for name in CASES:
        if name not in gl_rows or name not in vk_rows:
            failures.append(f'{name}: missing capture in one report')
            continue
        a = np.asarray(Image.open(gl_rows[name]['screenshot']).convert('RGB'), dtype=np.int16)
        b = np.asarray(Image.open(vk_rows[name]['screenshot']).convert('RGB'), dtype=np.int16)
        if a.shape != b.shape:
            failures.append(f'{name}: screenshot dimensions differ {a.shape} vs {b.shape}')
            continue
        diff = np.abs(a - b).max(axis=2)
        over = int(np.count_nonzero(diff > tolerance))
        max_err = int(diff.max())
        diff_px = int(np.count_nonzero(diff > 0))
        # engine_post_crt uses backEnd.frameCount for scanline/shimmer phase,
        # which differs between GL and VK launches; its full-frame shader
        # parity is verified per-backend against crt.fs on baseline_linear
        # plus strict pre-CRT linear HDR PFM comparison below.
        clock_shifted_crt = (name == 'engine_post_crt')
        entry: dict = dict(
            paired=name in PAIRED_CASES,
            maximumError=max_err,
            differingPixels=diff_px,
            overTolerancePixels=over,
        )
        if clock_shifted_crt:
            gl_crt = gl.get('vk05Proof', {}).get('checks', {}).get(name, {}).get('crtShaderModel', {})
            vk_crt = vk.get('vk05Proof', {}).get('checks', {}).get(name, {}).get('crtShaderModel', {})
            entry['crtShaderModel'] = dict(gl=gl_crt, vk=vk_crt)
            if not gl_crt or not vk_crt or gl_crt.get('over3Pixels', 1) > 0 or vk_crt.get('over3Pixels', 1) > 0:
                failures.append(f'{name}: CRT shader model parity failed (gl={gl_crt}, vk={vk_crt})')
        elif over and name in PAIRED_CASES:
            ys, xs = np.nonzero(diff > tolerance)
            entry['firstOver'] = [int(xs[0]), int(ys[0])]
            failures.append(f'{name}: {over} pixels exceed {tolerance} levels (max={max_err})')

        # Compare pre-tonemap linear HDR PFM captures when both backends wrote them.
        # TAA jitters the pre-resolve scene by Halton(backEnd.frameCount), so its
        # raw jittered PFM varies by subpixel phase across launches while its
        # TAA-resolved display frame above is strictly compared.
        gl_pfm = gl_root / f'screenshots/vk05-{name}.pfm'
        vk_pfm = vk_root / f'screenshots/vk05-{name}.pfm'
        if gl_pfm.is_file() and vk_pfm.is_file() and name in PAIRED_CASES:
            pa = linear_cap.read_pfm(gl_pfm)
            pb = linear_cap.read_pfm(vk_pfm)
            if pa.shape != pb.shape:
                failures.append(f'{name}/pfm: dimensions differ {pa.shape} vs {pb.shape}')
            elif name == 'engine_post_taa_scaled_75':
                entry['pfmComparison'] = dict(
                    jitteredPreResolve=True,
                    extent=[pa.shape[1], pa.shape[0]],
                    glPeak=float(pa.max()),
                    vkPeak=float(pb.max()),
                )
            else:
                pdiff = np.abs(pa - pb)
                ptol = np.maximum(2.0e-3, 3.0e-3 * np.maximum(np.abs(pa), np.abs(pb)))
                pover = int(np.count_nonzero(np.any(pdiff > ptol, axis=2)))
                entry['pfmComparison'] = dict(
                    maxAbs=float(pdiff.max()),
                    overTolerancePixels=pover,
                )
                if pover:
                    failures.append(f'{name}/pfm: {pover} linear HDR pixels exceed tolerance (maxAbs={pdiff.max():.5f})')

        # Compare auxiliary tiled/envshot captures for paired capture cases
        if name in gl_extra and name in vk_extra:
            sub = {}
            for key, rel_gl in gl_extra[name].items():
                rel_vk = vk_extra[name].get(key)
                if not rel_vk:
                    failures.append(f'{name}/{key}: missing VK auxiliary capture')
                    continue
                ia = np.asarray(Image.open(gl_root / rel_gl).convert('RGB'), dtype=np.int16)
                ib = np.asarray(Image.open(vk_root / rel_vk).convert('RGB'), dtype=np.int16)
                if ia.shape != ib.shape:
                    failures.append(f'{name}/{key}: dimensions differ {ia.shape} vs {ib.shape}')
                    continue
                d = np.abs(ia - ib).max(axis=2)
                ov = int(np.count_nonzero(d > tolerance))
                mx = int(d.max())
                sub[key] = dict(maximumError=mx, overTolerancePixels=ov)
                if ov:
                    failures.append(f'{name}/{key}: {ov} pixels exceed {tolerance} levels (max={mx})')
            entry['auxiliary'] = sub

        checks[name] = entry

    return dict(
        status='fail' if failures else 'pass',
        tolerance=tolerance,
        failures=failures,
        checks=checks,
        reports={str(p.resolve()): lab.digest(p) for p in (gl_path, vk_path)},
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--runtime-root', type=Path)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--basepath', type=Path)
    parser.add_argument('--backend', choices=('gl', 'vk'))
    parser.add_argument('--samples', type=int, default=0, choices=(0, 4))
    parser.add_argument('--device', default='0')
    parser.add_argument('--timeout', type=int, default=900)
    parser.add_argument('--compare', nargs=2, type=Path, metavar=('GL_REPORT', 'VK_REPORT'))
    args = parser.parse_args()
    args.output_dir = args.output_dir.resolve()

    if args.compare:
        result = compare_reports(*args.compare)
        args.output_dir.mkdir(parents=True, exist_ok=True)
        (args.output_dir / 'comparison.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        print(json.dumps(result, indent=2))
        return int(result['status'] != 'pass')

    if not all((args.runtime_root, args.basepath, args.backend)):
        parser.error('capture requires --runtime-root, --basepath and --backend')

    manifest = json.loads((args.runtime_root / 'pbr-lab.json').read_text(encoding='utf-8'))
    lab.BASE.update(r_vkDevice=args.device)
    profile = configure(manifest, args.samples, args.backend)

    # Stage original VK-05 fixtures inside write_capture_commands so lab.main()'s
    # batch-directory cleanup runs first, precache our custom materials in
    # autoexec.cfg, and mark intentionally declined legacy-fallback cases.
    orig_write = lab.write_capture_commands
    orig_startup = lab.startup_args
    orig_diagnostics = lab.diagnostic_lines

    def hooked_write_commands(path: Path, commands: list[str]):
        write_fixtures(args.output_dir / 'batch/baseoq4')
        return orig_write(path, commands)

    def hooked_startup_args(cvars, save):
        options = orig_startup(cvars, save)
        with (save / 'baseoq4/autoexec.cfg').open('a', encoding='utf-8') as config:
            for mat in (
                'post_glsl_depth', 'post_arb_warp', 'remote_monitor',
                'mirror_quad', 'declined_program_opaque', 'declined_modulate_blend',
            ):
                config.write(f'touch material {PREFIX}/{mat}\n')
        return options

    expected_fixture_warnings = {
        'WARNING: Loading non pre-cached entityDef decl func_cameraview',
    }

    def hooked_diagnostics(text):
        filtered = []
        for line in orig_diagnostics(text):
            plain = re.sub(r'\^[0-9]', '', line).strip()
            if plain in expected_fixture_warnings:
                continue
            if f'Loading non pre-cached material decl {PREFIX}/' in plain:
                continue
            filtered.append(line)
        return filtered

    lab.write_capture_commands = hooked_write_commands
    lab.startup_args = hooked_startup_args
    lab.diagnostic_lines = hooked_diagnostics

    for full_name, spec in profile.items():
        lab.CASES[full_name] = spec['settings']
        lab.CASE_CAMERAS[full_name] = 'sampling'
        lab.CASE_COMMANDS[full_name] = spec['commands']
        lab.CASE_CAPTURE_EXTENTS[full_name] = (1280, 800)
        if not spec['expectLinear'] and spec['expectReason'] != 'preview':
            lab.LEGACY_CASES.add(full_name)

    sys.argv = [
        __file__,
        '--runtime-root', str(args.runtime_root),
        '--output-dir', str(args.output_dir),
        '--basepath', str(args.basepath),
        '--backend', args.backend,
        '--camera', 'sampling',
        '--batch',
        '--cases', ','.join(profile),
        '--timeout', str(args.timeout),
    ]
    if args.backend == 'gl':
        sys.argv.append('--gl-debug')
    try:
        code = lab.main()
    finally:
        lab.write_capture_commands = orig_write
        lab.startup_args = orig_startup
        lab.diagnostic_lines = orig_diagnostics

    report_path = args.output_dir / 'report.json'
    report = json.loads(report_path.read_text(encoding='utf-8'))
    proof = qualify(report, profile, args.backend, args.samples, args.output_dir)
    report.update(
        outputDir=str(args.output_dir),
        samples=args.samples,
        vk05Profile=profile,
        vk05Proof=proof,
    )
    (args.output_dir / 'harness').mkdir(parents=True, exist_ok=True)
    shutil.copy2(Path(__file__), args.output_dir / 'harness' / Path(__file__).name)
    report['harnessSources'][Path(__file__).name] = lab.digest(Path(__file__))
    report_path.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(dict(status=proof['status'], failures=proof['failures'],
                          checks={k: {kk: vv for kk, vv in v.items() if kk != 'discontinuities'}
                                  for k, v in proof['checks'].items()}), indent=2), flush=True)
    return int(bool(code or proof['failures']))


if __name__ == '__main__':
    raise SystemExit(main())
