#!/usr/bin/env python3
"""VK-08 contract and native C++ unit tests for Vulkan HDR display output.

Verifies without requiring a physical HDR monitor:
1. Static source contracts across VulkanDevice, VulkanGpuFrameTiming,
   vk_PostProcess, vk_GuiExecutor, hdr_output.frag, RenderSystem_init,
   UserInterfaceRetained, retained_system.py, system.rui / touch/system.rui,
   and all 12 openQ4 language tables.
2. Compiled native C++ unit tests extracting and executing the real production
   implementations of:
   - VK_Device_SelectHDROutput
   - VK_Device_HDROutputChanged
   - VK_Device_HDROutputLevels
   - VK_Device_UpdateHDRMetadata
   covering HDR10 / scRGB / SDR negotiation, live OS HDR toggles and monitor
   moves, in-place SDR-off display-state refresh without redundant swapchain
   recreation, VR SDR pinning, missing VK_EXT_swapchain_colorspace fallback,
   driver-refusal retry on request change, hidden-window stand-in, and
   VK_EXT_hdr_metadata ST 2086 primaries + live peak & paper-white updates.
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from filesystem_case_segments import function_body

ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "brazilian", "czech", "english", "french", "german", "hungarian",
    "italian", "polish", "russian", "spanish", "turkish", "ukrainian",
)


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


def require(source: str, snippet: str, context: str) -> None:
    if snippet not in source:
        raise AssertionError(f"Missing {snippet!r} in {context}")


def find_compiler() -> tuple[str, list[str]] | None:
    for name in ("cl", "clang++", "g++", "c++"):
        exe = shutil.which(name)
        if exe:
            return ("msvc", [exe]) if name == "cl" else ("gnu", [exe])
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
                for ver in sorted(tools_root.iterdir(), reverse=True):
                    cl = ver / "bin" / "Hostx64" / "x64" / "cl.exe"
                    if cl.is_file():
                        return ("msvc_vs", [str(cl), install])
    return None


def test_static_contracts() -> None:
    dev_h = read("src/renderer/Vulkan/VulkanDevice.h")
    dev_cpp = read("src/renderer/Vulkan/VulkanDevice.cpp")
    timing_h = read("src/renderer/Vulkan/VulkanGpuFrameTiming.h")
    timing_cpp = read("src/renderer/Vulkan/VulkanGpuFrameTiming.cpp")
    post_cpp = read("src/renderer/Vulkan/vk_PostProcess.cpp")
    exec_cpp = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    frag = read("src/renderer/Vulkan/shaders/hdr_output.frag")
    init_cpp = read("src/renderer/RenderSystem_init.cpp")
    ui_cpp = read("src/ui/UserInterfaceRetained.cpp")
    sdl_cpp = read("src/sys/sdl3/sdl3_backend.cpp")

    # 1. Extensions, metadata tracking, and SDR-off change guard.
    require(dev_h, "float\t\t\t\thdrMetadataPaperWhiteNits;", "VulkanDevice.h metadata paperWhite tracking")
    require(dev_cpp, "VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME", "VulkanDevice.cpp colorspace extension")
    require(dev_cpp, "VK_EXT_HDR_METADATA_EXTENSION_NAME", "VulkanDevice.cpp hdr_metadata extension")
    require(dev_cpp, "vkSetHdrMetadataEXT", "VulkanDevice.cpp vkSetHdrMetadataEXT loader/call")
    require(dev_cpp, "vkCtx.hdrMetadataPaperWhiteNits = paperWhite;", "VulkanDevice.cpp paperWhite metadata latch")
    require(dev_cpp, "vkCtx.hdrRequest == 0 && !vkCtx.hdrOutput", "VulkanDevice.cpp SDR-off in-place display update")

    # 2. GPU phase timers for FPS-01 cost pricing.
    require(timing_h, "VK_GPU_PHASE_HDR_OUTPUT_REF,", "VulkanGpuFrameTiming.h hdrOutputRef enum")
    require(timing_h, "VK_GPU_PHASE_HDR_OUTPUT,", "VulkanGpuFrameTiming.h hdrOutput enum")
    require(timing_cpp, '"hdrOutputRef", "hdrOutput"', "VulkanGpuFrameTiming.cpp phase names")
    require(post_cpp, "vkGpuPhaseScope timing( VK_Exec_ActiveCmd(), VK_GPU_PHASE_HDR_OUTPUT_REF );",
            "vk_PostProcess.cpp hdrOutputRef timing")
    require(exec_cpp, "vkGpuPhaseScope hdrPhase( cmd, VK_GPU_PHASE_HDR_OUTPUT );",
            "vk_GuiExecutor.cpp hdrOutput timing")
    require(exec_cpp, "family == VK_GLSL_PROGRAM_FAMILY_SMAA_BLEND",
            "vk_GuiExecutor.cpp post-SMAA-blend HDR scene reference refresh")
    require(exec_cpp, "VK_Exec_CopyRender( vkHDROut.sceneReference, 0, 0, viewportWidth, viewportHeight, 0, false );",
            "vk_GuiExecutor.cpp SMAA HDR reference copy")

    # 3. Calibration modes 0/1/2 + SDL3 display HDR query + OpenGL/GLES SDR reporting.
    require(init_cpp, 'r_hdrOutputCalibration( "r_hdrOutputCalibration", "0", CVAR_RENDERER | CVAR_INTEGER',
            "RenderSystem_init.cpp integer r_hdrOutputCalibration")
    require(init_cpp, "reason=this renderer presents SDR (HDR display output needs r_renderApi vulkan)",
            "RenderSystem_init.cpp OpenGL/GLES SDR fallback status")
    require(sdl_cpp, "SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN", "sdl3_backend.cpp SDL3 window HDR state query")
    require(sdl_cpp, "SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT", "sdl3_backend.cpp SDL3 SDR white level query")
    require(sdl_cpp, "SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT", "sdl3_backend.cpp SDL3 HDR headroom query")
    require(exec_cpp, "idMath::ClampInt( 0, 2, r_hdrOutputCalibration.GetInteger() )",
            "vk_GuiExecutor.cpp 0..2 calibration mode uniform")
    require(frag, "CalibrationScreenNits(fragUV, paperWhite, peak, pattern)",
            "hdr_output.frag dedicated calibration screen")
    require(frag, "if (block.mapping.w > 0.5 && block.options.x < 1.5)",
            "hdr_output.frag suppresses highlight expansion over calibration UI dock")

    # 4. Retained UI adapter allow-list, menu-close cleanup, generated .rui modals, and all 12 languages.
    require(ui_cpp, '{"r_hdrOutputSDRCurve",{0,0,1,true,{},{0,1}}}', "UserInterfaceRetained.cpp SDR curve allow-list")
    require(ui_cpp, '{"r_hdrOutputCalibration",{0,0,2,true,{},{0,1,2}}}', "UserInterfaceRetained.cpp calibration 0..2 allow-list")
    require(ui_cpp, 'cvarSystem->GetCVarInteger("r_hdrOutputCalibration") != 0', "UserInterfaceRetained.cpp deactivate reset")
    for rui_path in (
        "content/baseoq4/pak0/guis/menu/settings/system.rui",
        "content/baseoq4/pak0/guis/menu/touch/system.rui",
        "content/baseoq4/pak3/guis/menu/settings/system_awakening.rui",
        "content/baseoq4/pak3/guis/menu/touch/system_awakening.rui",
    ):
        raw = read(rui_path)
        doc = json.loads(raw[raw.index("{"):])
        for action in ("open.hdrCalibration", "close.hdrCalibration", "set.r_hdrOutputSDRCurve",
                       "reset.r_hdrOutputPeak", "reset.r_hdrOutputPaperWhite", "reset.r_hdrOutputSDRCurve"):
            assert action in doc["actions"], f"{rui_path}: missing action {action}"
        for event in ("hdrCalibrationOpen", "hdrCalibrationClose", "hdrCalibrationReset"):
            assert event in doc["events"], f"{rui_path}: missing event {event}"
        ids = set()
        def walk(node):
            ids.add(node["id"])
            for child in node.get("children", ()):
                walk(child)
        walk(doc["root"])
        for nid in ("hdrCalibration-panel", "hdr_calibration_peak", "hdr_calibration_paper",
                    "hdr_calibration_sdr_curve", "hdr_calibration_defaults", "hdr_calibration_done"):
            assert nid in ids, f"{rui_path}: missing node {nid}"

    for lang in LANGUAGES:
        lang_text = read(f"content/baseoq4/pak0/strings/{lang}_openq4.lang")
        for sid in range(234157, 234167):
            require(lang_text, f'"#str_{sid}"', f"{lang}_openq4.lang")


def extract_function(source: str, signature: str) -> str:
    return function_body(source, signature)


def test_native_cpp_swapchain_and_metadata() -> None:
    dev_cpp = read("src/renderer/Vulkan/VulkanDevice.cpp")
    select_fn = extract_function(dev_cpp, "static bool VK_Device_SelectHDROutput( VkSurfaceFormatKHR &present, bool offscreenFrames )")
    changed_fn = extract_function(dev_cpp, "bool VK_Device_HDROutputChanged( void )")
    levels_fn = extract_function(dev_cpp, "void VK_Device_HDROutputLevels( float &paperWhiteNits, float &peakNits )")
    meta_fn = extract_function(dev_cpp, "void VK_Device_UpdateHDRMetadata( void )")

    cpp_source = f"""
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef NULL
#define NULL nullptr
#endif

typedef uint32_t VkFlags;
typedef void *VkDevice;
typedef void *VkPhysicalDevice;
typedef void *VkSurfaceKHR;
typedef void *VkSwapchainKHR;
#define VK_NULL_HANDLE nullptr

enum VkResult {{ VK_SUCCESS = 0, VK_INCOMPLETE = 5, VK_ERROR_UNKNOWN = -13 }};
enum VkFormat {{
    VK_FORMAT_UNDEFINED = 0,
    VK_FORMAT_B8G8R8A8_UNORM = 44,
    VK_FORMAT_A2R10G10B10_UNORM_PACK32 = 58,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64,
    VK_FORMAT_R16G16B16A16_SFLOAT = 97
}};
enum VkColorSpaceKHR {{
    VK_COLOR_SPACE_SRGB_NONLINEAR_KHR = 0,
    VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT = 1000104002,
    VK_COLOR_SPACE_HDR10_ST2084_EXT = 1000104008
}};
enum VkStructureType {{ VK_STRUCTURE_TYPE_HDR_METADATA_EXT = 1000105000 }};

struct VkSurfaceFormatKHR {{ VkFormat format; VkColorSpaceKHR colorSpace; }};
struct VkXYColorEXT {{ float x; float y; }};
struct VkHdrMetadataEXT {{
    VkStructureType sType;
    const void *pNext;
    VkXYColorEXT displayPrimaryRed;
    VkXYColorEXT displayPrimaryGreen;
    VkXYColorEXT displayPrimaryBlue;
    VkXYColorEXT whitePoint;
    float maxLuminance;
    float minLuminance;
    float maxContentLightLevel;
    float maxFrameAverageLightLevel;
}};

struct renderDisplayHDRState_t {{
    bool valid = false;
    bool hdrEnabled = false;
    float sdrWhiteLevel = 1.0f;
    float hdrHeadroom = 1.0f;
    unsigned int generation = 0;
}};

template <typename T>
struct idList {{
    std::vector<T> data;
    void SetNum( int n ) {{ data.resize( static_cast<size_t>( n ) ); }}
    T *Ptr() {{ return data.data(); }}
    T &operator[]( int i ) {{ return data[ static_cast<size_t>( i ) ]; }}
    const T &operator[]( int i ) const {{ return data[ static_cast<size_t>( i ) ]; }}
}};

struct idMath {{
    static float Fabs( float f ) {{ return std::fabs( f ); }}
    static float ClampFloat( float minV, float maxV, float v ) {{
        return v < minV ? minV : ( v > maxV ? maxV : v );
    }}
}};

struct FakeCVar {{
    int i = 0;
    float f = 0.0f;
    int GetInteger() const {{ return i; }}
    float GetFloat() const {{ return f; }}
}};

static FakeCVar r_hdrOutput, r_hdrOutputFormat, r_hdrOutputPeak, r_hdrOutputPaperWhite;
static constexpr float VK_HDR_DEFAULT_PAPER_WHITE_NITS = 200.0f;
static constexpr float VK_HDR_DEFAULT_PEAK_NITS = 1000.0f;

struct vkContext_t {{
    bool initialized = true;
    bool instanceFromVR = false;
    bool deviceFromVR = false;
    bool swapchainColorspace = true;
    bool hdrMetadata = true;
    bool hdrOutput = false;
    bool hdrStandIn = false;
    VkDevice device = reinterpret_cast<VkDevice>( 1 );
    VkPhysicalDevice physicalDevice = reinterpret_cast<VkPhysicalDevice>( 2 );
    VkSurfaceKHR surface = reinterpret_cast<VkSurfaceKHR>( 3 );
    VkSwapchainKHR swapchain = reinterpret_cast<VkSwapchainKHR>( 4 );
    VkFormat presentFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkColorSpaceKHR presentColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    int hdrRequest = 0;
    int hdrFormatRequest = 0;
    unsigned int hdrDisplayGeneration = 0;
    bool hdrSurfaceHDR10 = false, hdrSurfaceScRGB = false;
    bool hdrDisplayOn = false;
    float hdrDisplayWhiteNits = 0.0f;
    float hdrDisplayPeakNits = 0.0f;
    float hdrMetadataPeakNits = 0.0f;
    float hdrMetadataPaperWhiteNits = 0.0f;
    const char *hdrReason = NULL;
}} vkCtx;

static const char *vkHDRRefused = NULL;
static renderDisplayHDRState_t g_display;
static bool g_displayQueryOk = true;
static std::vector<VkSurfaceFormatKHR> g_surfaceFormats;
static int g_metaCalls = 0;
static VkHdrMetadataEXT g_lastMeta;

static bool VK_Device_QueryDisplayHDR( renderDisplayHDRState_t &out ) {{
    out = g_display;
    return g_displayQueryOk && g_display.valid;
}}

static VkResult vkGetPhysicalDeviceSurfaceFormatsKHR( VkPhysicalDevice, VkSurfaceKHR, uint32_t *count, VkSurfaceFormatKHR *out ) {{
    if ( out == NULL ) {{
        *count = static_cast<uint32_t>( g_surfaceFormats.size() );
        return VK_SUCCESS;
    }}
    uint32_t n = *count < g_surfaceFormats.size() ? *count : static_cast<uint32_t>( g_surfaceFormats.size() );
    for ( uint32_t i = 0; i < n; ++i ) out[ i ] = g_surfaceFormats[ i ];
    *count = n;
    return VK_SUCCESS;
}}

static void MockSetHdrMetadata( VkDevice, uint32_t count, const VkSwapchainKHR *, const VkHdrMetadataEXT *meta ) {{
    assert( count == 1 && meta != NULL );
    g_lastMeta = *meta;
    ++g_metaCalls;
}}
static void ( *vkSetHdrMetadataEXT )( VkDevice, uint32_t, const VkSwapchainKHR *, const VkHdrMetadataEXT * ) = MockSetHdrMetadata;

{select_fn}
{changed_fn}
{levels_fn}
{meta_fn}

static bool Near( float a, float b, float eps = 1e-4f ) {{ return std::fabs( a - b ) <= eps; }}

int main() {{
    g_surfaceFormats = {{
        {{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }},
        {{ VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT }},
        {{ VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT }},
    }};
    g_display = {{ true, false, 1.0f, 1.0f, 1 }};

    // 1. Off (r_hdrOutput 0): stays SDR and does NOT recreate swapchain when display HDR toggles.
    VkSurfaceFormatKHR present = {{}};
    r_hdrOutput.i = 0; r_hdrOutputFormat.i = 0;
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "off (r_hdrOutput 0)" );
    assert( vkCtx.hdrSurfaceHDR10 && vkCtx.hdrSurfaceScRGB );
    g_display = {{ true, true, 2.5f, 5.0f, 2 }};
    assert( !VK_Device_HDROutputChanged() );
    assert( vkCtx.hdrDisplayGeneration == 2 && vkCtx.hdrDisplayOn );
    assert( Near( vkCtx.hdrDisplayWhiteNits, 200.0f ) && Near( vkCtx.hdrDisplayPeakNits, 1000.0f ) );

    // 2. Automatic (r_hdrOutput 1) while display is SDR -> SDR; then OS enables HDR -> Changed() triggers -> HDR10.
    g_display = {{ true, false, 1.0f, 1.0f, 3 }};
    r_hdrOutput.i = 1;
    assert( VK_Device_HDROutputChanged() );
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "the display is not in HDR mode" );
    g_display = {{ true, true, 3.0f, 4.0f, 4 }};
    assert( VK_Device_HDROutputChanged() );
    assert( VK_Device_SelectHDROutput( present, false ) );
    assert( present.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 );
    assert( present.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT );
    assert( std::string( vkCtx.hdrReason ) == "active" );
    assert( Near( vkCtx.hdrDisplayWhiteNits, 240.0f ) && Near( vkCtx.hdrDisplayPeakNits, 960.0f ) );

    // 3. Explicit scRGB (r_hdrOutputFormat 2) and auto-fallback when surface only exposes scRGB.
    r_hdrOutputFormat.i = 2;
    assert( VK_Device_HDROutputChanged() );
    assert( VK_Device_SelectHDROutput( present, false ) );
    assert( present.format == VK_FORMAT_R16G16B16A16_SFLOAT );
    assert( present.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT );

    g_surfaceFormats = {{
        {{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }},
        {{ VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT }},
    }};
    r_hdrOutputFormat.i = 0;
    assert( VK_Device_SelectHDROutput( present, false ) );
    assert( present.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT );
    r_hdrOutputFormat.i = 1;
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "the surface does not offer the requested encoding (r_hdrOutputFormat)" );

    // 4. A2R10G10B10 HDR10 acceptance.
    g_surfaceFormats = {{ {{ VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT }} }};
    r_hdrOutputFormat.i = 1;
    assert( VK_Device_SelectHDROutput( present, false ) );
    assert( present.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 );

    // 5. Missing VK_EXT_swapchain_colorspace -> SDR visible, stand-in allowed hidden with r_hdrOutput 2.
    vkCtx.swapchainColorspace = false;
    r_hdrOutput.i = 2; r_hdrOutputFormat.i = 0;
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "no VK_EXT_swapchain_colorspace" );
    g_surfaceFormats = {{ {{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR }} }};
    assert( VK_Device_SelectHDROutput( present, true ) );
    assert( vkCtx.hdrStandIn && present.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT );
    vkCtx.swapchainColorspace = true;

    // 6. VR always stays SDR even when r_hdrOutput == 2 and HDR surface exists.
    g_surfaceFormats = {{ {{ VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT }} }};
    vkCtx.instanceFromVR = true;
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "VR presents SDR" );
    vkCtx.instanceFromVR = false;

    // 7. Driver refusal pins SDR until request changes, then retries cleanly.
    vkHDRRefused = "the driver refused the HDR swapchain";
    assert( !VK_Device_SelectHDROutput( present, false ) );
    assert( std::string( vkCtx.hdrReason ) == "the driver refused the HDR swapchain" );
    r_hdrOutputFormat.i = 1;
    assert( VK_Device_SelectHDROutput( present, false ) );
    assert( vkHDRRefused == NULL );

    // 8. Level clamping and VK_EXT_hdr_metadata ST 2086 primaries + paperWhite live update.
    float pw = 0.0f, pk = 0.0f;
    r_hdrOutputPaperWhite.f = 0.0f; r_hdrOutputPeak.f = 0.0f;
    VK_Device_HDROutputLevels( pw, pk );
    assert( Near( pw, 240.0f ) && Near( pk, 960.0f ) );
    r_hdrOutputPaperWhite.f = 500.0f; r_hdrOutputPeak.f = 300.0f;
    VK_Device_HDROutputLevels( pw, pk );
    assert( Near( pw, 500.0f ) && Near( pk, 500.0f ) ); // peak clamped >= paperWhite
    r_hdrOutputPaperWhite.f = 200.0f; r_hdrOutputPeak.f = 1000.0f;

    vkCtx.hdrOutput = true;
    vkCtx.hdrStandIn = false;
    vkCtx.presentColorSpace = VK_COLOR_SPACE_HDR10_ST2084_EXT;
    vkCtx.hdrMetadataPeakNits = 0.0f;
    vkCtx.hdrMetadataPaperWhiteNits = 0.0f;
    g_metaCalls = 0;

    // Initial HDR10 send: Rec. 2020 primaries + D65.
    VK_Device_UpdateHDRMetadata();
    assert( g_metaCalls == 1 );
    assert( Near( g_lastMeta.displayPrimaryRed.x, 0.708f ) && Near( g_lastMeta.displayPrimaryGreen.y, 0.797f ) );
    assert( Near( g_lastMeta.whitePoint.x, 0.3127f ) && Near( g_lastMeta.whitePoint.y, 0.3290f ) );
    assert( Near( g_lastMeta.maxLuminance, 1000.0f ) && Near( g_lastMeta.maxContentLightLevel, 1000.0f ) );
    assert( Near( g_lastMeta.maxFrameAverageLightLevel, 200.0f ) );

    // Unchanged levels: no duplicate vkSetHdrMetadataEXT call.
    VK_Device_UpdateHDRMetadata();
    assert( g_metaCalls == 1 );

    // Regression: changing ONLY r_hdrOutputPaperWhite must re-send metadata!
    r_hdrOutputPaperWhite.f = 300.0f;
    VK_Device_UpdateHDRMetadata();
    assert( g_metaCalls == 2 );
    assert( Near( g_lastMeta.maxFrameAverageLightLevel, 300.0f ) );
    assert( Near( g_lastMeta.maxLuminance, 1000.0f ) );

    // Changing peak re-sends metadata; scRGB uses Rec. 709 primaries.
    vkCtx.presentColorSpace = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
    r_hdrOutputPeak.f = 1500.0f;
    VK_Device_UpdateHDRMetadata();
    assert( g_metaCalls == 3 );
    assert( Near( g_lastMeta.displayPrimaryRed.x, 0.640f ) && Near( g_lastMeta.displayPrimaryGreen.y, 0.600f ) );
    assert( Near( g_lastMeta.maxLuminance, 1500.0f ) && Near( g_lastMeta.maxFrameAverageLightLevel, 300.0f ) );

    // Stand-in skips vkSetHdrMetadataEXT.
    vkCtx.hdrStandIn = true;
    r_hdrOutputPeak.f = 2000.0f;
    VK_Device_UpdateHDRMetadata();
    assert( g_metaCalls == 3 );

    std::printf( "vk08 native swapchain & metadata contract checks: ok\\n" );
    return 0;
}}
"""
    compiler = find_compiler()
    if compiler is None:
        print("vk08 native C++ check: skipped (no C++ compiler found)")
        return

    with tempfile.TemporaryDirectory() as tmp:
        src_path = Path(tmp) / "vk08_test.cpp"
        exe_path = Path(tmp) / ("vk08_test.exe" if os.name == "nt" else "vk08_test")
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
            script = Path(tmp) / "build_vk08.cmd"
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
            raise AssertionError(f"Failed compiling VK-08 native unit test:\n{build.stdout}\n{build.stderr}")
        run = subprocess.run([str(exe_path)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            raise AssertionError(f"VK-08 native unit test failed:\n{run.stdout}\n{run.stderr}")
        print(run.stdout.strip())


def main() -> int:
    test_static_contracts()
    test_native_cpp_swapchain_and_metadata()
    print("renderer_vulkan_vk08_contract: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
