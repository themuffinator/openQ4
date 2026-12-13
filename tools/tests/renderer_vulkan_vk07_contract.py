#!/usr/bin/env python3
"""VK-07 contract and native C++ unit tests for Vulkan diagnostics & captures.

Verifies:
1. Capability-limited line width and point size clamping (wideLines/largePoints
   and device limits lineWidthRange/pointSizeRange) in vk_DebugTools.cpp.
2. Depth-hack projection and viewport depth-range precedence
   (R_GetDepthHackProjectionMatrix + VK_UsesWeaponDepthRange) against OpenGL.
3. Exact cross-vendor UNORM8 halfway-tie rounding in color_resolve.frag and
   the Intel partial-rect vkCmdResolveImage MCS guard in VK_Exec_CopyRender.
4. Asynchronous stencil readback formatting (VK_DebugTools_PrintStencilReadback),
   labelled frame/view/target identity, bounded slots, failed-submit discard,
   and absence of synchronous GPU waits on the diagnostic readback path.
5. Bounded deferred-destroy queue retirement and memory telemetry.
"""

from __future__ import annotations

import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from filesystem_case_segments import function_body

ROOT = Path(__file__).resolve().parents[2]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def require(source: str, snippet: str, context: str) -> None:
    if snippet not in source:
        raise AssertionError(f"Missing {snippet!r} in {context}")


def reject(source: str, snippet: str, context: str) -> None:
    if snippet in source:
        raise AssertionError(f"Unexpected {snippet!r} in {context}")


def find_compiler() -> tuple[str, list[str]] | None:
    for name in ("cl", "clang++", "g++", "c++"):
        exe = shutil.which(name)
        if exe:
            if name == "cl":
                return ("msvc", [exe])
            return ("gnu", [exe])
    # Try locating MSVC via vswhere on Windows when invoked outside a DevCmd shell.
    # Same query as openq4_devcmd.cmd, so Build Tools and Preview installs count.
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / (
        "Microsoft Visual Studio/Installer/vswhere.exe"
    )
    if vswhere.is_file():
        res = subprocess.run(
            [str(vswhere), "-latest", "-prerelease", "-products", "*",
             "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
             "-property", "installationPath"],
            capture_output=True, text=True, check=False,
        )
        install = res.stdout.strip()
        if install:
            tools_root = Path(install) / "VC" / "Tools" / "MSVC"
            if tools_root.is_dir():
                versions = sorted(tools_root.iterdir(), reverse=True)
                for ver in versions:
                    cl = ver / "bin" / "Hostx64" / "x64" / "cl.exe"
                    if cl.is_file():
                        return ("msvc_vs", [str(cl), install])
    return None


def test_static_contracts() -> None:
    debug_cpp = read("src/renderer/Vulkan/vk_DebugTools.cpp")
    exec_cpp = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    hooks_h = read("src/renderer/Vulkan/vk_ExecutorHooks.h")
    inter_cpp = read("src/renderer/Vulkan/vk_Interactions.cpp")
    post_cpp = read("src/renderer/Vulkan/vk_PostProcess.cpp")
    scene_cpp = read("src/renderer/Vulkan/vk_SceneEffects.cpp")
    device_cpp = read("src/renderer/Vulkan/VulkanDevice.cpp")
    resolve_frag = read("src/renderer/Vulkan/shaders/color_resolve.frag")

    # 1. Capability-limited line/point sizes in vk_DebugTools.cpp.
    require(debug_cpp, "if ( vkCtx.wideLinesSupported )", "vk_DebugTools wideLines gate")
    require(debug_cpp, "vkCtx.deviceProperties.limits.lineWidthRange[ 0 ]", "vk_DebugTools lineWidthRange min")
    require(debug_cpp, "vkCtx.deviceProperties.limits.lineWidthRange[ 1 ]", "vk_DebugTools lineWidthRange max")
    require(debug_cpp, "vkCtx.largePointsSupported", "vk_DebugTools largePoints gate")
    require(debug_cpp, "vkCtx.deviceProperties.limits.pointSizeRange[ 0 ]", "vk_DebugTools pointSizeRange min")
    require(debug_cpp, "vkCtx.deviceProperties.limits.pointSizeRange[ 1 ]", "vk_DebugTools pointSizeRange max")

    # 2. Depth-hack viewport range precedence across every Vulkan 3D pass.
    require(hooks_h, "VK_UsesWeaponDepthRange", "vk_ExecutorHooks depth-hack helper")
    require(hooks_h, "space->weaponDepthHack && space->modelDepthHack == 0.0f", "vk_ExecutorHooks depth-hack precedence")
    for name, src in (
        ("vk_GuiExecutor.cpp", exec_cpp),
        ("vk_Interactions.cpp", inter_cpp),
        ("vk_PostProcess.cpp", post_cpp),
        ("vk_SceneEffects.cpp", scene_cpp),
    ):
        require(src, "VK_UsesWeaponDepthRange(", f"{name} depth-hack range helper")

    # 3. Cross-vendor deterministic UNORM8 halfway-tie rounding + Intel partial resolve & CopyRender guard.
    image_cpp = read("src/renderer/Vulkan/vk_Image.cpp")
    require(resolve_frag, "floor(sum * (255.0 / float(count)) + vec4(0.499))", "color_resolve.frag deterministic UNORM8 quantization")
    require(exec_cpp, "const bool partialResolveRect = x != 0 || y != 0 || width != sourceWidth || height != sourceHeight;", "VK_Exec_CopyRender partial rect detection")
    require(exec_cpp, "const bool avoidPartialDirectResolve = partialResolveRect && vkCtx.deviceProperties.vendorID == 0x8086u;", "VK_Exec_CopyRender Intel MCS guard")
    require(exec_cpp, "explicitCopyResolveDescriptor", "VK_Exec_CopyRender Intel RGBA8 shader color resolve")
    require(image_cpp, "const bool wantAttachmentView = ( format == VK_FORMAT_R8G8B8A8_UNORM );", "VK_Image_AcquireResolveScratch attachment view for RGBA8 shader resolve")
    require(exec_cpp, "low = ( numerator + samples / 2 - 1 ) / samples;", "VK_Exec_TestColorResolveCase exact halfway-tie check")

    # 4. Async stencil readback: labelled frame identity, bounded slots, discard on submit failure, no GPU wait.
    require(exec_cpp, "static const int VK_STENCIL_READBACKS_PER_SLOT = 4;", "bounded stencil readback slots")
    require(
        exec_cpp,
        'common->Printf( "Vulkan stencil readback: frame %d (%d frame%s ago), view %d%s, %dx%d %s\\n",',
        "labelled async stencil readback identity",
    )
    require(exec_cpp, "VK_Exec_DiscardStencilReadbacks( slot );", "stencil readback discard on failed submit")
    queue_body = function_body(exec_cpp, "bool VK_Exec_QueueStencilReadback( int mode, const char **failure )")
    reject(queue_body, "vkDeviceWaitIdle", "async stencil readback must not stall device")
    reject(queue_body, "vkQueueWaitIdle", "async stencil readback must not stall queue")
    reject(queue_body, "vkWaitForFences", "async stencil readback must not wait on current frame fence")

    # 5. Bounded deferred destroys + telemetry.
    require(device_cpp, "Vulkan deferred destroys: pending=%d overflow=%d peakSlot=%d flushed=%llu slotCapacity=%d", "deferred destroy telemetry")
    flush_body = function_body(device_cpp, "void VK_Device_FlushDeferredDestroys( int slot )")
    require(flush_body, "vkCtx.numDeferredDestroys[ slot ] = 0;", "fixed deferred queue reset")
    require(flush_body, "vkDeferredDestroyOverflow[ slot ].Clear();", "overflow deferred queue reset")

    # 6. r_showOverDraw parity across both 2D and 3D views (matching OpenGL RB_DrawView).
    draw2d_body = function_body(exec_cpp, "void VK_GuiExecutor_Draw2DView( const viewDef_t *viewDef )")
    draw3d_body = function_body(exec_cpp, "void VK_GuiExecutor_Draw3DView( const viewDef_t *viewDef )")
    require(draw2d_body, "RB_ShowOverdraw();", "VK_GuiExecutor_Draw2DView RB_ShowOverdraw parity")
    require(draw3d_body, "RB_ShowOverdraw();", "VK_GuiExecutor_Draw3DView RB_ShowOverdraw parity")


def test_color_resolve_math() -> None:
    """Verify color_resolve.frag float32 quantization matches downward halfway-tie across 1..16x MSAA."""
    import struct

    def f32(x: float) -> float:
        return struct.unpack("<f", struct.pack("<f", x))[0]

    for count in (1, 2, 4, 8, 16):
        scale = f32(f32(255.0) / f32(float(count)))
        inv255 = f32(1.0 / 255.0)
        for total in range(count * 255 + 1):
            q, r = divmod(total, count)
            s = f32(0.0)
            for idx in range(count):
                sample = q + (1 if idx < r else 0)
                s = f32(s + f32(float(sample) / 255.0))
            quantized = math.floor(f32(f32(s * scale) + f32(0.499)))
            out_val = f32(f32(float(quantized)) * inv255)
            # Both round-half-down and round-half-up UNORM8 hardware must land on the exact byte.
            hw_down = math.floor(f32(f32(out_val * f32(255.0)) + f32(0.4999)))
            hw_up = math.floor(f32(f32(out_val * f32(255.0)) + f32(0.5001)))
            expected = total if count == 1 else (total + (count // 2) - 1) // count
            assert quantized == expected and hw_down == expected and hw_up == expected, (
                f"count={count} total={total}: q={quantized} hw=({hw_down},{hw_up}) expected={expected}"
            )


def test_native_cpp_behaviors() -> None:
    """Compile and run the actual depth-hack, line/point clamping, and stencil print functions."""
    debug_cpp = read("src/renderer/Vulkan/vk_DebugTools.cpp")
    hooks_h = read("src/renderer/Vulkan/vk_ExecutorHooks.h")

    calc_fov_body = function_body(debug_cpp, "static float VK_Debug_CalcFovForAspect( float fovX, float width, float height )")
    depth_hack_body = function_body(debug_cpp, "void R_GetDepthHackProjectionMatrix( const viewDef_t *viewDef, bool weaponDepthHack, float modelDepthHack, float matrix[16] )")
    print_stencil_body = function_body(debug_cpp, "void VK_DebugTools_PrintStencilReadback( const byte *stencil, int width, int height, int mode )")
    uses_range_body = function_body(hooks_h, "static inline bool\tVK_UsesWeaponDepthRange( const viewEntity_t *space )")

    # Extract the exact wideLines and largePoints clamping expressions from VK_Debug_Draw.
    flush_body = function_body(debug_cpp, "static void VK_Debug_Draw( const idList<vkDebugVert_t> &verts, int topologyFlags, const float mvp[ 16 ] )")
    line_clamp_block = function_body(flush_body, "if ( topologyFlags & VK_EXTRA_PIPELINE_LINES )")
    point_clamp_match = re.search(
        r"push\.params\[\s*0\s*\]\s*=\s*vkCtx\.largePointsSupported[^;]+;",
        flush_body,
    )
    assert point_clamp_match, "Could not locate point clamping block in vk_DebugTools.cpp"

    cpp_source = f"""
#include <cassert>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using byte = unsigned char;
enum {{ VK_EXTRA_PIPELINE_LINES = 1, VK_STENCIL_READBACK_COUNT = 1, VK_STENCIL_READBACK_SCAN = 2 }};
template<typename T> T Max(T a, T b) {{ return a > b ? a : b; }}
constexpr float DEG2RAD(float d) {{ return d * 3.14159265358979323846f / 180.0f; }}
constexpr float RAD2DEG(float r) {{ return r * 180.0f / 3.14159265358979323846f; }}
struct idMath {{
    static constexpr float FLOAT_EPSILON = 1.192092896e-07f;
    static float ClampFloat(float lo, float hi, float v) {{ return v < lo ? lo : (v > hi ? hi : v); }}
    static float Tan(float x) {{ return std::tan(x); }}
    static float ATan(float x) {{ return std::atan(x); }}
}};
struct CVar {{
    float value = 0.0f;
    float GetFloat() const {{ return value; }}
    bool GetBool() const {{ return value != 0.0f; }}
}} cl_gunfov, cl_gunfov_adjust;

struct viewDef_t {{
    float projectionMatrix[16];
    struct {{ bool asymmetricFov; }} renderView;
    struct {{ int x1, y1, x2, y2; }} viewport;
}};
struct viewEntity_t {{
    bool weaponDepthHack;
    float modelDepthHack;
}};

static std::vector<std::string> g_logs;
struct Common {{
    void Printf(const char *fmt, ...) {{
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        g_logs.emplace_back(buf);
    }}
}} g_common;
Common *common = &g_common;

struct {{
    bool wideLinesSupported = false;
    bool largePointsSupported = false;
    struct {{
        struct {{
            float lineWidthRange[2] = {{ 1.0f, 1.0f }};
            float pointSizeRange[2] = {{ 1.0f, 1.0f }};
        }} limits;
    }} deviceProperties;
}} vkCtx;

static float g_lastLineWidth = -1.0f;
static void vkCmdSetLineWidth(void *, float w) {{ g_lastLineWidth = w; }}

{calc_fov_body}
{depth_hack_body}
{print_stencil_body}
{uses_range_body}

static void evalClamps(unsigned topologyFlags, float lineWidth, float pointSize, float &outPointSize) {{
    void *cmd = nullptr;
    struct {{ float lineWidth; float pointSize; }} s = {{ lineWidth, pointSize }};
    struct {{ float params[4]; }} push = {{}};
    g_lastLineWidth = -1.0f;
    {line_clamp_block}
    {point_clamp_match.group(0)}
    outPointSize = push.params[0];
}}

int main() {{
    // 1. Capability-limited line widths & point sizes
    float pt = 0.0f;
    vkCtx.wideLinesSupported = false;
    vkCtx.largePointsSupported = false;
    vkCtx.deviceProperties.limits.lineWidthRange[0] = 1.0f;
    vkCtx.deviceProperties.limits.lineWidthRange[1] = 10.0f;
    vkCtx.deviceProperties.limits.pointSizeRange[0] = 1.0f;
    vkCtx.deviceProperties.limits.pointSizeRange[1] = 64.0f;
    evalClamps(VK_EXTRA_PIPELINE_LINES, 5.0f, 12.0f, pt);
    assert(g_lastLineWidth == 1.0f);
    assert(pt == 1.0f);

    vkCtx.wideLinesSupported = true;
    vkCtx.largePointsSupported = true;
    vkCtx.deviceProperties.limits.lineWidthRange[0] = 1.0f;
    vkCtx.deviceProperties.limits.lineWidthRange[1] = 2.5f;
    vkCtx.deviceProperties.limits.pointSizeRange[0] = 1.0f;
    vkCtx.deviceProperties.limits.pointSizeRange[1] = 4.0f;
    evalClamps(VK_EXTRA_PIPELINE_LINES, 5.0f, 12.0f, pt);
    assert(std::fabs(g_lastLineWidth - 2.5f) < 1e-6f);
    assert(std::fabs(pt - 4.0f) < 1e-6f);
    evalClamps(VK_EXTRA_PIPELINE_LINES, 0.25f, 0.5f, pt);
    assert(std::fabs(g_lastLineWidth - 1.0f) < 1e-6f);
    assert(std::fabs(pt - 1.0f) < 1e-6f);
    evalClamps(VK_EXTRA_PIPELINE_LINES, 2.0f, 3.0f, pt);
    assert(std::fabs(g_lastLineWidth - 2.0f) < 1e-6f);
    assert(std::fabs(pt - 3.0f) < 1e-6f);

    // 2. Depth-hack projection and depth-range precedence vs OpenGL
    viewDef_t vd = {{}};
    vd.projectionMatrix[0] = 1.0f;
    vd.projectionMatrix[5] = 1.6f;
    vd.projectionMatrix[10] = -1.0f;
    vd.projectionMatrix[11] = -1.0f;
    vd.projectionMatrix[14] = -6.0f;
    vd.viewport = {{ 0, 0, 1279, 799 }};
    cl_gunfov.value = 65.0f;
    cl_gunfov_adjust.value = 0.0f;

    float m[16];
    viewEntity_t eNone = {{ false, 0.0f }};
    viewEntity_t eWeapon = {{ true, 0.0f }};
    viewEntity_t eModel = {{ false, 0.4f }};
    viewEntity_t eBoth = {{ true, 0.4f }};

    assert(!VK_UsesWeaponDepthRange(&eNone));
    assert(VK_UsesWeaponDepthRange(&eWeapon));
    assert(!VK_UsesWeaponDepthRange(&eModel));
    assert(!VK_UsesWeaponDepthRange(&eBoth)); // modelDepthHack overrides weaponDepthHack!

    R_GetDepthHackProjectionMatrix(&vd, true, 0.0f, m);
    assert(std::fabs(m[14] - (-1.5f)) < 1e-5f); // -6.0 * 0.25
    assert(std::fabs(m[0] - 1.0f) > 0.1f);      // cl_gunfov 65 applied

    R_GetDepthHackProjectionMatrix(&vd, true, 0.4f, m);
    assert(std::fabs(m[14] - (-6.4f)) < 1e-5f); // modelDepthHack takes precedence
    assert(std::fabs(m[0] - 1.0f) < 1e-6f);     // gunfov NOT applied

    // 3. Stencil readback count & histogram scan formatting
    const byte stencil[4] = {{ 0, 1, 2, 3 }};
    g_logs.clear();
    VK_DebugTools_PrintStencilReadback(stencil, 2, 2, VK_STENCIL_READBACK_COUNT);
    assert(g_logs.size() == 1 && g_logs[0] == "overdraw:   1.5\\n");

    g_logs.clear();
    VK_DebugTools_PrintStencilReadback(stencil, 2, 2, VK_STENCIL_READBACK_SCAN);
    assert(g_logs.size() == 5);
    assert(g_logs[0] == "stencil values:\\n");
    assert(g_logs[1] == "0: 1\\n");
    assert(g_logs[4] == "3: 1\\n");

    std::printf("vk07 native contract checks: ok\\n");
    return 0;
}}
"""
    compiler = find_compiler()
    if compiler is None:
        print("vk07 native C++ check: skipped (no C++ compiler found)")
        return

    with tempfile.TemporaryDirectory() as tmp:
        src_path = Path(tmp) / "vk07_test.cpp"
        exe_path = Path(tmp) / ("vk07_test.exe" if os.name == "nt" else "vk07_test")
        src_path.write_text(cpp_source, encoding="utf-8")
        kind, cmd = compiler
        if kind == "msvc":
            build = subprocess.run(
                [cmd[0], "/nologo", "/EHsc", "/std:c++17", str(src_path), f"/Fe:{exe_path}"],
                cwd=tmp, capture_output=True, text=True, check=False,
            )
        elif kind == "msvc_vs":
            # A script, not one cmd.exe /c argument: list2cmdline escapes the
            # argument's inner quotes as \", which cmd.exe takes literally.
            # The paths travel in the environment: cmd.exe decodes a script in
            # the console code page, which breaks a non-ASCII path written in it.
            devcmd = ROOT / "tools" / "build" / "openq4_devcmd.cmd"
            script = Path(tmp) / "build_vk07.cmd"
            script.write_text(
                "@echo off\n"
                'call "%OPENQ4_HARNESS_DEVCMD%" >nul\n'
                "if errorlevel 1 exit /b %errorlevel%\n"
                'cl /nologo /EHsc /std:c++17 "%OPENQ4_HARNESS_SOURCE%" /Fe:"%OPENQ4_HARNESS_EXE%"\n',
                encoding="ascii",
            )
            build = subprocess.run(
                [os.environ.get("ComSpec", "cmd.exe"), "/d", "/c", str(script)],
                cwd=tmp, capture_output=True, text=True, check=False,
                env={
                    **os.environ,
                    "OPENQ4_HARNESS_DEVCMD": str(devcmd),
                    "OPENQ4_HARNESS_SOURCE": str(src_path),
                    "OPENQ4_HARNESS_EXE": str(exe_path),
                },
            )
        else:
            build = subprocess.run(
                [cmd[0], "-std=c++17", "-O2", str(src_path), "-o", str(exe_path)],
                cwd=tmp, capture_output=True, text=True, check=False,
            )
        if build.returncode != 0:
            raise AssertionError(f"Failed compiling VK-07 native unit test:\n{build.stdout}\n{build.stderr}")
        run = subprocess.run([str(exe_path)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            raise AssertionError(f"VK-07 native unit test failed:\n{run.stdout}\n{run.stderr}")
        print(run.stdout.strip())


def main() -> int:
    test_static_contracts()
    test_color_resolve_math()
    test_native_cpp_behaviors()
    print("renderer_vulkan_vk07_contract: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
