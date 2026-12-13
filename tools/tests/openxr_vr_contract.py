#!/usr/bin/env python3
"""Source contract for OpenXR virtual reality (docs/dev/archive/2026-10-18/plans/2026-10-02-openxr-vr.md).

Pins what keeps VR safe to ship without a headset in CI:
- the Khronos loader is pinned, built statically and only into the SDL3 client
  on Windows and Linux, and on Android into the Meta Quest flavor and the
  diagnostic emulator; dedicated servers and the test runtime never install it;
- the renderer and game ABIs grew append-only (render API 21, game API 50)
  and renderView_t's off-axis fields default to a symmetric view;
- on Vulkan (render API 32) the runtime creates the renderer's instance and
  device (XR_KHR_vulkan_enable2), the session binds that device, the renderer
  copies its own targets into the swapchain images and waits for its GPU work
  before the engine destroys a swapchain, and the test runtime speaks it too;
- an OpenGL renderer on EGL (native Wayland, render API 32) binds through
  XR_MNDX_egl_enable, which the test runtime speaks on Linux;
- on Android (AND-05, Meta Quest) the loader is upstream's JNI runtime-broker
  build, initialized with the app's Java handles; the GLES module presents
  through XR_KHR_opengl_es_enable with its program and texture caches told of
  the sRGB decode draw, and the test runtime speaks it for the emulator;
- optional runtime services: the refresh rate (XR_FB_display_refresh_rate,
  vr_refreshRate), CPU/GPU levels and thermal reports
  (XR_EXT_performance_settings, vr_performanceLevel) and, on Android, the
  frame thread (XR_KHR_android_thread_settings), all offered by the test
  runtime only on request;
- engines without OpenXR, and dedicated servers, run the null VR system;
- controller input enters through the gamepad key path, never synthesised OS
  input, and every action name the runtime shows is localised;
- both game modules draw the aim marker into each eye between its 3D pass and
  its fade;
- every view, a headset's eyes, a stereoscopic display's eyes and the window,
  hands the underwater state over before its 3D pass and washes the world it
  drew under the HUD;
- a stereo frame shares view-independent work between the eyes and keeps
  eye-dependent work per eye (VR-04): the second eye emits the first eye's
  world-GUI quads, a remote camera renders once per frame, and mirror,
  reflection, refraction and x-ray render maps render once per eye;
- the player's own body in the headset (vr_body) is a second render entity
  seen in the player's own view only, posed on every draw from the tracked
  head and hands by the shared solver (VRBody.h) in both game modules, with
  the view weapon's forearms swung to meet it; a gun held in the hand is not
  depth-hacked in front of the world;
- the user guide, developer plan, licence notice and runtime smoke exist.
"""
from __future__ import annotations

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "english", "spanish", "french", "italian", "polish", "russian", "german",
    "brazilian", "czech", "hungarian", "turkish", "ukrainian",
)
ACTION_STRINGS = [f"#str_{n}" for n in range(230100, 230120)] + ["#str_234133"]


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"{label}: missing {token!r}")


def require_order(text: str, tokens: tuple[str, ...], label: str) -> None:
    at = 0
    for token in tokens:
        found = text.find(token, at)
        if found < 0:
            raise AssertionError(f"{label}: missing {token!r}, or out of order")
        at = found + len(token)


def check_build() -> None:
    wrap = read("subprojects/openxr.wrap")
    require(wrap, "directory = OpenXR-SDK-release-1.1.65", "openxr.wrap pins the SDK release")
    if not re.search(r"source_hash = [0-9a-f]{64}", wrap):
        raise AssertionError("openxr.wrap must pin the tarball hash")
    loader = read("subprojects/packagefiles/openxr/meson.build")
    require(loader, "static_library('openxr_loader'", "the loader builds statically")
    require(loader, "dependency('jsoncpp')", "the loader shares the project's jsoncpp")
    require(loader, "install: false", "the loader is never installed beside the executable")

    options = read("meson_options.txt")
    require(options, "'openxr',\n  type: 'feature',", "meson_options.txt declares the openxr feature")

    meson = read("meson.build")
    require(meson, "openxr_android = host_system == 'android' and (get_option('android_headset') or host_cpu_family == 'x86_64')\n"
                   "build_openxr = build_engine and use_sdl3_backend and not openxr_option.disabled() \\\n"
                   "  and (host_system == 'windows' or host_system == 'linux' or openxr_android)",
            "OpenXR is limited to the SDL3 client on Windows and Linux and Android's Quest flavor and emulator")
    snapshot = meson.index("openq4_dedicated_sources = openq4_engine_sources")
    client_sources = meson.index("openq4_engine_sources += files('src/sys/openxr/OpenXRSystem.cpp', "
                                 "'src/sys/openxr/OpenXRRuntimeProbe.cpp')")
    if client_sources < snapshot:
        raise AssertionError("OpenXR sources must join the client after the dedicated-server snapshot")
    require(meson, "client_engine_cpp_args += ['-DOPENQ4_OPENXR=1']", "only the client defines OPENQ4_OPENXR")
    require(meson, "client_deps += openxr_loader_dep", "only the client links the loader")
    runtime = meson[meson.index("shared_module(\n    'openq4-xr-test-runtime'"):]
    require(runtime[:600], "install: false", "the OpenXR test runtime is a test fixture")
    require(meson, "test('openq4-vr-math-core', openq4_vr_math_core_test", "the VR math core has a native test")
    if "src/sys/openxr" in read("tools/build/meson_sources.py"):
        raise AssertionError("src/sys/openxr must stay outside the engine source globs")


def check_abi() -> None:
    api = read("src/renderer/RenderModuleAPI.h")
    require(api, "#define RENDER_API_VERSION\t\t\t42", "renderer module ABI version")
    require(api, "void			( *RendererDeviceEvent )( int event );	// renderDeviceEvent_t",
            "the device lifetime service retains its signature")
    services = api[api.index("typedef struct renderModuleServices_s {"):api.index("} renderModuleServices_t;")]
    slots = re.findall(r"\(\s*\*(\w+)\s*\)", services)
    # the device lifetime service precedes the frame timing services, and the
    # Vulkan VR services keep their appended order (followed by v42 screenshot services)
    if slots.index("RendererDeviceEvent") > slots.index("TakeFrameInputClocks"):
        raise AssertionError("frame timing services must append after the device lifetime service")
    vr_idx = slots.index("CreateVulkanInstanceForVR")
    if slots[vr_idx:vr_idx + 3] != ["CreateVulkanInstanceForVR", "GetVulkanPhysicalDeviceForVR", "CreateVulkanDeviceForVR"] \
            or slots[vr_idx + 3:] != ["ResolveInteractiveScreenshotTarget", "NotifyScreenshotSaved"]:
        raise AssertionError(f"renderModuleServices_t tail order changed: {slots[vr_idx:]}")

    render_system = read("src/renderer/RenderSystem.h")
    anchor = "virtual void ResetRetainedFontCache() = 0;"
    tail = render_system[render_system.index(anchor) + len(anchor):]
    slots = re.findall(r"virtual \w+\s+(\w+)\(", tail)
    # the VR slots follow the retained font slots in their original order;
    # later ABI versions only append after them
    if slots[:4] != ["GetVRGraphicsBinding", "SetVRFrame", "SetVRRenderTarget", "GetVRFrameResult"] \
            or slots[4:] != ["PresentScaledScene", "BeginGuiRoot", "BeginSavePreview", "PollSavePreview", "CancelSavePreview",
                             "ReloadGeneratedCacheImages", "UploadImageRegion",
                             "RequestVideoFrame", "PollVideoFrame", "ReleaseVideoFrame", "EndVideoCapture",
                             "SetViewDepthOfField"]:
        raise AssertionError(f"the VR slots must retain their order before scaled presentation, GUI roots, checkpoint previews, the pure image-cache reload, region uploads, video capture and the depth-of-field request, found {slots}")

    # game modules call through idVRSystem too: its slots only ever grow at the end
    vr_system = read("src/framework/VRSystem.h")
    interface = vr_system[vr_system.index("class idVRSystem {"):vr_system.index("extern idVRSystem *")]
    vr_slots = re.findall(r"virtual \w+\s+(\w+)\(", interface)
    if vr_slots != ["Init", "Shutdown", "RendererStarted", "RendererStopping", "BeginFrame", "EndFrame",
                    "IsPacing", "IsActive", "GetFrameState", "GetUsercmdInput", "DrawMenuPointer", "Vibrate", "ShiftTrackingOrigin", "TurnBody"]:
        raise AssertionError(f"idVRSystem's slots changed order: {vr_slots}")
    # game modules read the frame state by layout: new members go at the end
    frame = vr_system[vr_system.index("typedef struct vrFrameState_s {"):vr_system.index("} vrFrameState_t;")]
    members = re.findall(r"^\t(?:bool|int|float|idVec3|vrPose_t|vrEyeView_t)\s+(\w+)(?:\[\w+\])?;", frame, re.M)
    if members[:1] != ["frameNumber"] or members[-7:] != ["roomScale", "twoHanded", "body", "menuPointer", "menuPointerHit", "menuPointerEnd", "menuUp"]:
        raise AssertionError(f"vrFrameState_t grows at the end; the menu pointer and menu flag (VR-09) follow body, found {members[-8:]}")

    render_world = read("src/renderer/RenderWorld.h")
    for field in ("bool					asymmetricFov = false;", "float					fovTanLeft = 0.0f;",
                  "float					fovTanRight = 0.0f;", "float					fovTanUp = 0.0f;",
                  "float					fovTanDown = 0.0f;"):
        require(render_world, field, "renderView_t keeps existing views symmetric")

    game = read("src/game/Game.h")
    require(game, "const int GAME_API_VERSION\t\t= 67;", "game module ABI v67")
    import_block = game[game.index("struct gameImport_t {"):game.index("struct gameExport_t {")]
    # Append-only ABI: vrSystem (v50) keeps its slot; later members follow it.
    if not import_block.rstrip().rstrip("};").rstrip().endswith(
            "idVRSystem *				vrSystem;				// tracked head/controller poses (never NULL)\n"
            "	idUsercmdGen *				usercmdGen;				// late-look input sampling (draw pass only)\n"
            "	gameModuleMode_t			mode;					// campaign or network play (API 64)"):
        raise AssertionError("gameImport_t must keep vrSystem in place, followed only by usercmdGen (v54) and mode (v64)")
    require(read("src/game/Game_local.cpp"), "vrSystem\t\t\t\t\t= import->vrSystem;", "the game module binds the VR system")
    require(read("src/framework/Common.cpp"), "gameImport.vrSystem\t\t\t\t\t= ::vrSystem;", "the engine exports its VR system")


def check_vulkan() -> None:
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    require(openxr, '#define VR_VULKAN_ENABLE2_EXTENSION_NAME\t"XR_KHR_vulkan_enable2"',
            "the engine asks the runtime for XR_KHR_vulkan_enable2")
    require(openxr, "vulkanBinding.type = XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR;", "a Vulkan session binds the renderer's device")
    require(openxr, "if ( binding.vkDevice == NULL || binding.vkDevice != vulkanDevice || vulkanCreator != instance ) {",
            "only a device the runtime created is bound")
    require(openxr, '\tcmdSystem->BufferCommandText( CMD_EXEC_INSERT, "vid_restart\\n" );',
            "a device made before VR asked restarts the renderer once")
    # OpenXR destroys no swapchain while submitted commands still use its images
    require(openxr, "\tReleaseRendererImages();\n\tDestroySwapchain( screenSwapchain );",
            "a resized virtual screen waits for the renderer before its old swapchain goes")
    require(openxr, "\tReleaseRendererImages();\n\tDestroyActions();", "a closing session waits for the renderer")
    require(read("src/renderer/RenderSystem_vr.cpp"), "\t\tR_VR_BackendReleaseImages();",
            "the renderer honours the release request")

    device = read("src/renderer/Vulkan/VulkanDevice.cpp")
    require(device, "R_RendererModule_CreateVulkanInstanceForVR( (void *)vkGetInstanceProcAddr, &ici, &created, &result )",
            "the Vulkan instance is offered to the VR runtime")
    require(device, "R_RendererModule_CreateVulkanDeviceForVR( (void *)vkGetInstanceProcAddr, (void *)vkCtx.physicalDevice,",
            "the Vulkan device is offered to the VR runtime")
    require(device, "R_RendererModule_GetVulkanPhysicalDeviceForVR( (void *)vkCtx.instance, &physical )",
            "the renderer runs on the GPU the runtime names")

    present = read("src/renderer/Vulkan/vk_VRPresentation.cpp")
    for token in ("binding.kind = RENDER_VR_BINDING_VULKAN;", "vkCmdCopyImage( cmd, target.color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,",
                  "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,",
                  "output.premultipliedAlpha = index == 0;", "vkQueueWaitIdle( vkCtx.graphicsQueue );"):
        require(present, token, "the Vulkan backend presents to OpenXR")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    require(executor, "bool VK_Exec_SetDefaultOutput( const vkExecDefaultOutput_t *output ) {",
            "an eye or the virtual screen stands in for the Vulkan window")
    require(executor, "if ( target.premultipliedAlpha && !( blendBits & GLS_ALPHA_COVERAGE ) ) {",
            "the virtual screen blends like GL's premultiplied default target")

    runtime = read("tools/tests/openxr/OpenXRTestRuntime.cpp")
    for token in ("XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME,", "TR_EXT_ENTRY( xrCreateVulkanDeviceKHR, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME ),",
                  "#define VK_NO_PROTOTYPES"):
        require(runtime, token, "the test runtime speaks XR_KHR_vulkan_enable2 through the application's loader")
    require(read("tools/tests/openxr_vr_smoke.py"), 'parser.add_argument("--render-api", choices=("gl", "vulkan"), default="gl")',
            "the VR smoke runs on either renderer")


def check_egl() -> None:
    render_system = read("src/renderer/RenderSystem.h")
    kinds = render_system[render_system.index("RENDER_VR_BINDING_NONE = 0,"):render_system.index("} renderVRBindingKind_t;")]
    if not kinds.rstrip().split("\n")[-1].lstrip().startswith("RENDER_VR_BINDING_EGL"):
        raise AssertionError("renderVRBindingKind_t grows at the end; EGL is its newest kind")
    require(render_system, "void *\t\t\t\t\teglGetProcAddress;", "the binding carries EGL's loader")
    gl = read("src/renderer/OpenGL/gl_VRPresentation.cpp")
    require(gl, "binding.kind = RENDER_VR_BINDING_EGL;", "an OpenGL context on EGL reports an EGL binding")
    require(gl, "return R_VR_QueryEGLBinding( binding );", "a context with no GLX binding falls back to EGL")
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    require(openxr, '#define VR_EGL_ENABLE_EXTENSION_NAME\t\t"XR_MNDX_egl_enable"',
            "the engine asks the runtime for XR_MNDX_egl_enable")
    require(openxr, "eglBinding.type = XR_TYPE_GRAPHICS_BINDING_EGL_MNDX;", "an EGL context binds through XR_MNDX_egl_enable")
    require(openxr, "if ( binding.kind == RENDER_VR_BINDING_EGL && !haveEGL && !VR_GL_IS_ES ) {",
            "a runtime without XR_MNDX_egl_enable gets a clear warning, not a failed session")
    runtime = read("tools/tests/openxr/OpenXRTestRuntime.cpp")
    require(runtime, "\tTR_MNDX_EGL_ENABLE_EXTENSION_NAME,", "the test runtime offers XR_MNDX_egl_enable on Linux")
    require(runtime, 'bindingName = "opengl_egl";', "the test runtime reports an EGL session")


def check_android() -> None:
    loader = read("subprojects/packagefiles/openxr/meson.build")
    require(loader, "loader_args += ['-DXR_OS_ANDROID', '-DXR_USE_PLATFORM_ANDROID']",
            "the Android loader is upstream's: XR_OS_ANDROID with the platform defines")
    require(loader, "'src/loader/android_utilities.cpp',", "the Android loader asks the runtime broker")
    require(loader, "'src/external/jnipp/jnipp.cpp'", "the Android loader reaches Java through jnipp")
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    for token, label in (
            ("loaderInfo.type = XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR;", "the Android loader is initialized with the app's Java handles"),
            ("properties.type = XR_TYPE_LOADER_INIT_INFO_PROPERTIES_EXT;", "vr_runtimeJson reaches the Android loader as a property"),
            ("androidInfo.type = XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR;", "the Android instance names the Java VM and activity"),
            ("glesBinding.type = XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR;", "the GLES renderer binds through XR_KHR_opengl_es_enable"),
            ("images[i].type = VR_GL_IS_ES ? XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR : XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR;",
             "Android swapchains enumerate OpenGL ES images"),
            ("haveVulkan = !VR_GL_IS_ES;", "Android builds have no Vulkan renderer to bind"),
            ("haveEGLBinding = !VR_GL_IS_ES;", "Android's GLES context binds through the ES extension, not XR_MNDX_egl_enable")):
        require(openxr, token, label)
    require(read("src/sys/android/android_sdl3.cpp"), "activityRef = env->NewGlobalRef( local );",
            "the activity outlives the call that found it")
    gl = read("src/renderer/OpenGL/gl_VRPresentation.cpp")
    require(gl, "#elif defined( OPENQ4_RENDERER_GLES_MODULE ) && defined( __ANDROID__ )\n#define OPENQ4_VR_GL_PRESENTATION 1",
            "the GLES module presents to OpenXR on Android")
    require(gl, "idStr::Cmp( name, \"GL_EXT_sRGB_write_control\" ) == 0",
            "OpenGL ES turns sRGB writes off before copying gamma-encoded eyes")
    require(gl, "copied = encoding == GL_SRGB && RB_VR_DecodeCopy( source, width, height );",
            "without write control, sRGB images are written through a decoding draw")
    decode = gl[gl.index("static bool RB_VR_DecodeCopy("):]
    decode = decode[:decode.index("\n}\n")]
    for token in ("R_GLESD3_InvalidateProgramState();", "backEnd.glState.tmu[0].current2DMap = -1;",
                  "R_GLStateCache_InvalidateAll( \"VR sRGB decode\" );"):
        require(decode, token, "the decode draw tells the GLES caches what it changed")
    for path in ("src/renderer/GLES_D3/gles_d3_backend.cpp", "src/renderer/GLES_D3/gles_shaderpasses.cpp"):
        require(read(path), "(GLuint)R_DefaultFramebufferHandle()", "the GLES_D3 scene present honours a VR target")
    runtime = read("tools/tests/openxr/OpenXRTestRuntime.cpp")
    for token in ("TR_EXT_ENTRY( xrGetOpenGLESGraphicsRequirementsKHR, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME ),",
                  'bindingName = "opengl_es_android";', "LoadAndroidEnvironmentFile();"):
        require(runtime, token, "the test runtime speaks XR_KHR_opengl_es_enable on Android")
    meson = read("meson.build")
    require(meson, "openxr_test_runtime_prefix = host_system == 'android' ? 'lib' : ''",
            "Android loads the test runtime as a lib*.so")
    gradle = read("mobile/android/app/build.gradle")
    require(gradle, "throw new GradleException('Only the diagnostic x86_64 emulator APK may carry the OpenXR test runtime.')",
            "only the debuggable emulator APK may pack the test runtime")
    activity = read("mobile/android/app/src/main/java/com/darkmatter/openq4/OpenQ4Activity.java")
    require(activity, '"+set", "vr_enable", "1",', "a headset build starts in VR")


def check_runtime_services() -> None:
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    for token, label in (
            ('#define VR_REFRESH_RATE_EXTENSION_NAME\t\t\t"XR_FB_display_refresh_rate"', "the refresh rate extension"),
            ('#define VR_PERFORMANCE_SETTINGS_EXTENSION_NAME\t"XR_EXT_performance_settings"', "the performance settings extension"),
            ("VR_ChooseRefreshRate( vr_refreshRate.GetFloat(), rates, static_cast<int>( count ) )",
             "vr_refreshRate picks among the rates the headset offers"),
            ("VR_PerformanceSettingsLevel( vr_performanceLevel.GetInteger() )", "vr_performanceLevel maps to an OpenXR level"),
            ("case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB:", "the headset's rate change is followed"),
            ("case XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT:", "thermal reports are logged"),
            ("setAndroidThread( session, VR_ANDROID_THREAD_TYPE_RENDERER_MAIN, thread )", "a standalone headset learns the frame thread")):
        require(openxr, token, label)
    math = read("src/framework/VRMathCore.h")
    require(math, "inline float VR_ChooseRefreshRate(", "the refresh rate choice is testable without a headset")
    require(read("tools/tests/native/VRMathCoreTest.cpp"), "TestHeadsetServices();", "the VR math test covers the choices")
    runtime = read("tools/tests/openxr/OpenXRTestRuntime.cpp")
    for token in ("OPENQ4_XR_TEST_REFRESH_RATES", "OPENQ4_XR_TEST_PERF_SETTINGS",
                  "TR_EXT_ENTRY( xrRequestDisplayRefreshRateFB, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME ),",
                  "TR_EXT_ENTRY( xrPerfSettingsSetPerformanceLevelEXT, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME ),",
                  'command == "thermal"'):
        require(runtime, token, "the test runtime offers the services on request")
    require(runtime, "if ( std::strcmp( name, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME ) == 0 && !G().refreshRates.empty() ) {",
            "the refresh rate extension is offered only when a harness asks for it")


def check_play_space() -> None:
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    require(openxr, "const vrPlaySpaceChoice_t choice = VR_ChoosePlaySpace( vr_playSpace.GetInteger(), haveStage, haveFloor );",
            "the base space follows vr_playSpace and what the runtime offers")
    require(openxr, '#define VR_LOCAL_FLOOR_EXTENSION_NAME\t\t"XR_EXT_local_floor"', "standing play can use LOCAL_FLOOR")
    require(openxr, "recenterPose.position.y = VR_StandingReference( standingPlay, head.pose.position.y, vr_standingHeight.GetFloat(), learned );",
            "a recentre in standing play keeps the floor")
    require(openxr, "if ( vr_playSpace.IsModified() && !CreateBaseSpace() ) {", "a play-space change takes effect between frames")
    require(openxr, '"vr_calibrateHeight"', "the standing height can be measured again")
    require(read("src/framework/VRMathCore.h"), "inline vrPlaySpaceChoice_t VR_ChoosePlaySpace( int mode, bool haveStage, bool haveLocalFloor ) {",
            "the play-space choice is pure, natively tested math")
    require(read("tools/tests/openxr/OpenXRTestRuntime.cpp"), "OPENQ4_XR_TEST_SPACES", "the test runtime can withhold floor-level spaces")
    # the headset's own recentre: announced ahead of the frame it applies to
    require(openxr, "if ( spaceChangePending && time >= spaceChangeTime ) {",
            "the VR origin follows a runtime recentre from the frame the space moves, not from its announcement")
    require(openxr, "spaceChangeTime = spaceChangePending ? Max( spaceChangeTime, pending->changeTime ) : pending->changeTime;",
            "several announced moves recentre once, after the last")
    require(read("tools/tests/openxr/OpenXRTestRuntime.cpp"), 'command == "recenter"',
            "the test runtime can recentre its LOCAL spaces ahead of time")
    require(read("tools/tests/openxr_vr_playspace_smoke.py"), "the head while the runtime's recentre is still pending",
            "the play-space smoke holds the origin until the runtime's recentre applies")


def check_temporal() -> None:
    # VR-05: each eye keeps its own temporal history
    temporal = read("src/renderer/TemporalPresentation.cpp")
    require(temporal, "identity = TemporalHistoryCore_MixIdentity( identity, 0x56520000u | static_cast<unsigned int>( vrEye ) );",
            "an eye's view mixes its eye into its temporal identity")
    require(temporal, "R_TemporalPresentation_VREye() >= 0 && R_TemporalPresentation_TemporalAAWanted() );",
            "an eye requests temporal AA as asked; the virtual screen never does")
    require(read("src/renderer/RenderSystem_vr.cpp"),
            "cmd->temporalAA = R_TemporalPresentation_GetFrameState().temporalAARequested;",
            "a VR target command carries its target's temporal request to the backend")
    for backend in ("src/renderer/OpenGL/gl_VRPresentation.cpp", "src/renderer/Vulkan/vk_VRPresentation.cpp"):
        require(read(backend), "R_TemporalPresentation_SetVRTargetState( cmd->width, cmd->height, cmd->temporalAA );",
                f"{backend} restores the target's temporal state when the frame reaches it")
    require(read("src/renderer/draw_common.cpp"),
            "RB_SelectTemporalHistorySlot( command.viewDef != NULL ? command.viewDef->temporalHistorySlot : 0 );",
            "OpenGL resolves each eye from its own history images")
    vulkan = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    require(vulkan, "VK_TemporalPresentation_SelectDirectHistorySlot( viewDef->temporalHistorySlot );",
            "Vulkan's own temporal scene keeps a history per eye")
    require(vulkan, "const viewDef_t *rootView = VK_PostProcess_PortalSkyMainView( viewDef );",
            "a portal sky belongs to its own eye's main view")
    require(read("src/renderer/Vulkan/vk_PostProcess.cpp"),
            "VK_PostProcess_SelectTemporalMotionSlot( viewDef != NULL ? viewDef->temporalHistorySlot : 0 );",
            "Vulkan keeps motion-vector history per eye")
    game = read("src/game/PlayerView.cpp")
    require(game, "\t\tgameLocal.SelectTemporalHistorySlot( eye );\n\t\tSingleView( hud, &eyeView, RF_NO_GUI | RF_PRIMARY_VIEW );",
            "the single-player scene chain swaps in each eye's history")
    require(read("src/game/Game_render.cpp"), "gameRender.temporalHistorySlot * 2 + i,",
            "the game allocates history images per eye")
    require(read("tools/tests/openxr_vr_temporal_smoke.py"), "each eye should resolve from its own history",
            "the simulated-runtime smoke qualifies per-eye history")


def check_stereo_sharing() -> None:
    # VR-04: share what does not depend on the eye, keep what does
    gui = read("src/renderer/tr_guisurf.cpp")
    require(gui, "if ( R_VR_FrontEndEye() != 1 || !R_StereoGuiShareEligible() ) {",
            "only the second eye emits shared GUI quads")
    require(gui, "if ( R_VR_FrontEndEye() != 0 || !R_StereoGuiShareEligible() ) {",
            "only the first eye keeps GUI quads for sharing")
    require(gui, "tr.guiRecursionLevel == 1 && tr.viewDef != NULL && !tr.viewDef->isSubview",
            "subviews and nested GUIs never share")
    require(gui, "slot.frameCount == tr.frameCount && slot.time == tr.viewDef->renderView.time",
            "shared quads belong to this frame and GUI time only")
    require(gui, "if ( tr.viewCount == viewCountBeforeRedraw ) {",
            "a GUI that rendered a view of its own draws again for the second eye")
    require(read("src/renderer/RenderSystem_init.cpp"), "R_ShutdownStereoGuiShare();",
            "the shared GUI models are freed with the renderer")
    subview = read("src/renderer/tr_subview.cpp")
    if subview.count("stage->dynamicFrameCount == R_VR_EyeSubviewFrameKey()") != 4             or subview.count("stage->dynamicFrameCount = R_VR_EyeSubviewFrameKey();") != 4:
        raise AssertionError("mirror, reflection, refraction and x-ray render maps must render per eye")
    remote = subview.partition("static void R_RemoteRender(")[2].partition("void R_MirrorRender(")[0]
    require(remote, "if ( stage->dynamicFrameCount == tr.frameCount ) {",
            "a remote camera renders once per frame for both eyes")
    vr = read("src/renderer/RenderSystem_vr.cpp")
    require(vr, "return (int)( (unsigned int)tr.frameCount * 4u + eye );",
            "the eye subview key separates the frame's targets")
    require(read("src/renderer/TemporalPresentation.cpp"), "return R_VR_FrontEndEye();",
            "temporal presentation and stereo sharing agree on the eye")
    share = read("tools/tests/openxr_vr_stereo_share_smoke.py")
    require(share, 'assert 2 * stereo["shared"] == stereo["guis"]', "the share smoke requires every second eye's GUI shared")
    require(share, 'assert stereo["eye_subviews"] == 2 * flat["eye_subviews"]', "the share smoke requires a mirror per eye")


def check_engine() -> None:
    system = read("src/framework/VRSystem.cpp")
    require(system, "#if defined( OPENQ4_OPENXR )\nidVRSystem *vrSystem = VR_GetOpenXRSystem();",
            "OpenXR builds run the OpenXR system")
    require(system, "static idVRSystemNull vrSystemNull;\nidVRSystem *vrSystem = &vrSystemNull;",
            "other builds run the null system")
    require(system, 'idCVar vr_enable( "vr_enable", "0",', "VR is off by default")
    require(system, 'idCVar vr_aimLaser( "vr_aimLaser", "1",', "the aim dot is on by default")
    require(system, 'idCVar vr_comfortVignette( "vr_comfortVignette", "0.5",', "the comfort vignette is on by default")
    require(system, 'idCVar vr_vehicleStereo( "vr_vehicleStereo", "1",', "vehicles render in stereo by default")
    require(system, 'idCVar vr_pauseOnFocusLoss( "vr_pauseOnFocusLoss", "1",', "single player pauses when the headset loses focus")
    require(read("src/framework/Session.cpp"), "if ( !VR_ConsumeFocusLoss() || !vr_pauseOnFocusLoss.GetBool() ) {",
            "the session consumes every focus loss and pauses only when asked to")
    require(read("tools/tests/openxr_vr_smoke.py"), "losing input focus in gameplay did not pause single player",
            "the single-player smoke requires the pause")
    # single player vehicles: the eye sits on the turret's axis and the turret
    # follows the head; multiplayer has no vehicles and keeps them flat
    player = read("src/game/Player.cpp")
    require(player, '( IsInVehicle() && !cvarSystem->GetCVarBool( "vr_vehicleStereo" ) )',
            "single player vehicles render in stereo unless vr_vehicleStereo is off")
    require(player, "seat->GetVRSeat( origin );", "a vehicle seat puts the eye on its turret's axis")
    # an eye's off-axis culling planes are unit planes, so the radius test keeps boxes reaching into the eye
    require(read("src/renderer/tr_main.cpp"), "\t\tfor ( i = 0; i < 4; i++ ) {\n\t\t\ttr.viewDef->frustum[i].Normal().Normalize();",
            "the off-axis frustum's side planes are normalized")
    # a vehicle's turns carry the seat from boarding: scripts turn vehicles as they seat the player
    require(player, "// the seat follows the vehicle's turns from here, not from the first",
            "the seat's turn carry starts when the player boards")
    require(player, "\t\tFaceVRVehicleSeat( entered, seat, vrFrame );",
            "boarding faces the seat along the vehicle's eye")
    # a seat restored from a save faces the vehicle's eye again: its facing is
    # not saved, and the body yaw a load resets returns with the first VR usercmd
    require(player, "\tvrVehicleSeatPending = true;\n\tvrRoomScaleStepTime = -1;",
            "a restored seat waits to face the vehicle's eye")
    require(player, "if ( stereo && vrVehicleSeatPending && ( usercmd.buttons & BUTTON_VRAIM ) != 0 ) {\n\t\tFaceVRVehicleSeat( vehicle, position, frame );",
            "the restored seat faces the vehicle's eye once VR drives the usercmd")
    # room scale moves the tracking space a whole step at once; the eye drawn a
    # tic behind the body carries the rest of the step (one game module, both modes)
    for module in ("src/game/Player.cpp",):
        source = read(module)
        require(source, "\t\torigin += VRRoomScaleLag( fraction );\n\t}\n\tApplyPresentationLookToView( origin, axis );",
                f"{module}: the interpolated eye carries the room-scale step it has not covered")
        require(source, "vrSystem->ShiftTrackingOrigin(", f"{module}: room scale shifts the tracking space")
        require(source, "vrRoomScaleStepTime = gameLocal.time;", f"{module}: a taken step belongs to its tic's sample")
    require(read("src/game/PlayerView.cpp"),
            "player->VRRoomScaleStepping() ? idMath::Fabs( velocity * physics->GetGravityNormal() ) : velocity.Length()",
            "multiplayer's vignette leaves a room-scale step's speed out")
    # VR damage numbers project through the headset's HUD layer, not the last eye
    require(read("src/game/mp/HitFeedback.cpp"), "objectiveMarker::ProjectOnHud(",
            "damage numbers in the headset project through the HUD layer")
    # demos recorded in VR keep the eyes' 2D out and play the left eye
    require(read("src/renderer/GuiModel.cpp"), "tr.guiRecursionLevel != 0 || R_VR_FrontEndEye() >= 0 ) {",
            "a demo records no eye's 2D")
    require(read("src/renderer/RenderWorld.cpp"), "if ( session->writeDemo && !independent && R_VR_FrontEndEye() != 1 ) {",
            "a demo recorded in VR plays the left eye")
    # checkpoint previews in VR read the left eye, not the desktop mirror
    require(read("src/renderer/OpenGL/gl_VRPresentation.cpp"),
            "RB_QueueSavePreviewFromFramebuffer( tr.vrTargets[1]->GetDeviceHandle(), tr.vrFrame.eyeWidth, tr.vrFrame.eyeHeight );\n\t}\n\n\tRB_VR_DrawMirror();",
            "an OpenGL VR frame's preview is read from the left eye before the mirror")
    require(read("src/renderer/Vulkan/vk_VRPresentation.cpp"),
            "VK_QueueSavePreviewFromImage( cmd, left.color, left.format, left.width, left.height );",
            "a Vulkan VR frame's preview is copied from the left eye")
    # OpenGL submits no layer for an image the frame did not write, as Vulkan
    gl_present = read("src/renderer/OpenGL/gl_VRPresentation.cpp")
    require(gl_present, "\tif ( rb_vrTarget == -2 ) {\n\t\t// nothing reached the targets: submit no layers\n"
                        "\t\ttr.vrFrameResult.presented = false;\n"
                        "\t\ttr.vrFrameResult.eyeRendered[0] = tr.vrFrameResult.eyeRendered[1] = false;",
            "an OpenGL VR frame that reached no target submits no layers")
    require(gl_present, "if ( !rb_vrCleared[0] || !RB_VR_BlitToImage( tr.vrTargets[0], tr.vrFrame.screenImage, "
                        "tr.vrFrame.screenWidth, tr.vrFrame.screenHeight ) ) {\n\t\ttr.vrFrameResult.presented = false;",
            "an OpenGL virtual screen the frame did not draw or copy is not presented")
    # world GUIs, characters and usable things answer the weapon hand where it points
    # (one Player.cpp serves both modes: multiplayer keeps the eye, which the server can trace, as game_mp did)
    require(player, "start = GetEyePosition();\n\tif ( !gameLocal.isMultiplayer ) {\n\t\t// openQ4 VR: the weapon hand points at world GUIs",
            "the focus trace starts where the weapon hand aims in single player")
    require(player, "\t\tif ( !GetVRAimOrigin( start ) ) {\n\t\t\tGetVRHeadOrigin( start );\n\t\t}\n\t}\n\tend = start + viewAngles.ToForward() * 768.0f;",
            "the focus trace runs from the weapon hand along its aim, or from the tracked head that aims")
    require(read("src/game/vehicle/VehicleParts.cpp"), "vrDriver->GetVRVehicleAim( vrSeatAim, vrWorldAim )",
            "a turret driven in VR follows the head without dropping rotation")
    # (one GetVRView serves both modes: the multiplayer arm is game_mp's condition, the other game_sp's)
    require(read("src/game/Player.cpp"), "const bool flatView = gameLocal.isMultiplayer ?\n"
            "\t\t( gameLocal.GetCamera() != NULL || privateCameraView != NULL || spectating\n"
            "\t\t\t|| pm_thirdPerson.GetBool() || IsInVehicle() || vrPresentationCamera\n"
            "\t\t\t|| ( health <= 0 && ( pm_thirdPersonDeath.GetBool() || g_deathCamera.GetBool() ) ) ) :\n"
            "\t\t( gameLocal.inCinematic || gameLocal.GetCamera() != NULL || privateCameraView != NULL\n"
            "\t\t\t|| pm_thirdPerson.GetBool() || ( health <= 0 && pm_thirdPersonDeath.GetBool() )\n"
            "\t\t\t|| ( IsInVehicle() && !cvarSystem->GetCVarBool( \"vr_vehicleStereo\" ) ) );\n"
            "\tif ( flatView ) {\n\t\treturn false;",
            "multiplayer, which has no vehicles, keeps them and the Arena's authored shots on the floating screen")
    # the aim's pitch is the tracked hand's own on both ends of the wire
    require(read("src/framework/UsercmdGen.cpp"), "cmd.buttons |= BUTTON_VRAIM;", "a tracked aim marks its usercmds")
    for module in ("src/game/Player.cpp",):
        player = read(module)
        require(player, "if ( ( usercmd.buttons & BUTTON_VRAIM ) != 0 ) {\n\t\tdelta.pitch = 0.0f;",
                f"{module} keeps no pitch offset on a tracked aim")
        require(player, "if ( !vrAim && !centerView.IsDone( gameLocal.time ) ) {",
                f"{module} does not level a tracked aim when the view is centred")
    require(read("src/game/gamesys/WeaponWheel.inl"),
            '( trackedAim || !cvarSystem->GetCVarBool( "ui_retained" ) ) ) {',
            "turning the weapon hand steers the wheel under either interface")
    # the weapon-hand stick picks on an open wheel without moving the gun, and neither turns nor pages meanwhile
    require(read("src/game/gamesys/WeaponWheel.inl"), "if ( trackedAim && WeaponWheelVRStick( vrStick ) ) {",
            "a tracked hand's stick points the open wheel")
    require(read("src/sys/openxr/OpenXRSystem.cpp"),
            'const bool radialOpen = cvarSystem->GetCVarInteger( "ui_radialOwner" ) != 0;',
            "the engine hands the weapon-hand stick to an open radial instead of turning")
    # stock view models are built at about half life size: the hand-held one is drawn larger, its grip with it
    require(read("src/game/Weapon.cpp"), "return axis * owner->GetVRWeaponScale();",
            "the hand-held view model is drawn at vr_weaponScale")
    require(read("src/game/Player.cpp"), "barrel, grip * GetVRWeaponScale(), origin, axis );",
            "the scaled gun still meets the hand at its grip")
    for call in ("VRBody_FoldViewArm( arm, ( elbow - origin ) * toModel, vrArmJoints );",
                 "if ( owner->SolveVRViewArm( offHand, wristWorld, forwardWorld, upWorld, elbow ) ) {\n\t\t\tVRBody_FoldViewArm( arm, ( elbow - origin ) * toModel, vrArmJoints );\n\t\t}"):
        require(read("src/game/Weapon.cpp"), call, "each view arm's forearm and shoulder joints fold cleanly behind the wrist for the body's full arm")
    # the menu pointer is a controller: its motion and clicks keep controller prompts
    key_input = read("src/framework/KeyInput.cpp")
    require(key_input, "key_lastInputFamily = VR_HasInputFocus() ? KEY_INPUT_FAMILY_CONTROLLER : KEY_INPUT_FAMILY_DESKTOP;",
            "pointer motion under VR focus keeps controller prompts")
    require(key_input, "const bool vrPointer = Key_IsMouseKey( keynum ) && VR_HasInputFocus();",
            "pointer clicks under VR focus keep controller prompts")
    require(read("src/sys/sdl3/sdl3_backend.cpp"), "\tidKeyInput::PreliminaryJoystickEvent(127);\n\tif (RetainedUI_IsOpen()) {",
            "a retained menu's VR pointer marks the controller")
    # the HUD hangs below the line of sight by default, and an archived old default moves once
    require(read("src/framework/VRSystem.cpp"), 'idCVar vr_hudHeightOffset( "vr_hudHeightOffset", "-0.3",',
            "the HUD hangs below the line of sight")
    require(read("src/framework/VRSystem.cpp"), 'idCVar vr_hudWidth( "vr_hudWidth", "2.0",',
            "the floating VR HUD layer defaults to 2.0 metres wide")
    require(read("src/framework/VRSystem.cpp"), 'idCVar vr_weaponYaw( "vr_weaponYaw", "0",',
            "hand-aimed weapons expose an aim yaw offset alongside vr_weaponPitch")
    require(read("src/framework/Common.cpp"), "\tCommon_MigrateLegacyVRWeaponOffsets();\n\tCommon_MigrateLegacyVRHudHeight();\n\tCommon_MigrateLegacyVRHudWidth();\n",
            "an archived HUD height and width at the old defaults move once")
    require(read("src/framework/UsercmdGen.cpp"), "\tClearAngles();\n\t// openQ4 VR: the tracked aim starts again from the zeroed angles\n\tVR_UsercmdAnglesCleared();",
            "a new map takes the body's yaw again, so its start is not turned by the level before")
    # a seat's turret follows the head, so the HUD hangs on the line of sight
    require(read("src/sys/openxr/OpenXRSystem.cpp"),
            "( vr_aimMode.GetInteger() == VR_AIM_HAND && !vr_hudOnSight.GetBool() ) ? vr_hudHeightOffset.GetFloat() : 0.0f;",
            "the HUD hangs on the line of sight while the head aims a vehicle")
    # (multiplayer has no vehicle in stereo and clears it, as game_mp did)
    require(read("src/game/PlayerView.cpp"), 'cvarSystem->SetCVarBool( "vr_hudOnSight", !gameLocal.isMultiplayer && player->IsInVehicle() );',
            "a vehicle seat in stereo asks for the HUD on the line of sight")
    for module in ("src/game/PlayerView.cpp",):
        # (single player's scene chain keeps each eye's temporal history apart, VR-05; one
        # PlayerView serves both modes, and multiplayer's view does not read that history)
        slot_restore = "\t\tgameLocal.SelectTemporalHistorySlot( 0 );\n"
        require(read(module), "\t\tSingleView( hud, &eyeView, RF_NO_GUI | RF_PRIMARY_VIEW );\n" + slot_restore +
                              "\t\t// the flat wash that stands in for the underwater pass belongs in the eyes\n"
                              "\t\tLiquidWash();\n"
                              "\t\t// the wrists stand where the lens shows them, whatever a zoom magnifies\n"
                              "\t\tVRWrist_DrawEye( lensView );\n"
                              "\t\tVR_DrawComfortVignette( lensView, headForward, vignette, vignetteMaterial );\n\t\tif ( drawAimMarker ) {\n"
                              "\t\t\tVR_DrawAimMarker( eyeView, aimMarker, aimLaser, aimMaterial );\n\t\t}\n"
                              "\t\tif ( vrFrame.menuPointer ) {\n"
                              "\t\t\tVR_DrawPointerBeam( eyeView, pointerHand, pointerForward, pointerEnd, vrFrame.menuPointerHit, aimMaterial );\n"
                              "\t\t}\n\t\tScreenFade();",
                f"{module} washes, draws the wrist displays, vignettes and marks the aim (or a menu's pointer beam, VR-09) in each eye "
                "over its 3D pass, under its fade")
        require(read(module), "const bool drawAimMarker = !vrFrame.menuPointer && vrFrame.aimLaser != VR_AIM_LASER_OFF",
                "with a menu up the hand's beam takes the place of the gun's laser")
        require(read(module), "\tif ( !vrFrame.menuUp ) {\n\t\tVRWrist_SetGuiPass( wrists );\n\t\tSingleView( hud, view, RF_GUI_ONLY );\n"
                "\t\tVRWrist_SetGuiPass( false );\n\t}",
                "with a menu up the HUD stays out of the screen image the menu's panel shows; the GUI pass knows when the "
                "status is on the wrists (VR-09)")
        check_wrists(module)
        # the vignette is fixed to the lens: a weapon's zoom, which narrows the eye's frustum, must not push it out of view
        # centred where the head looks, the same direction in both eyes, so canted displays fuse it
        require(read(module), "\t\theadForward = headAxis[0];\n", f"{module} centres the vignette on the head's forward")
        require(read(module), "\t\tconst renderView_t lensView = eyeView;\n\t\tif ( zoomScale < 1.0f ) {",
                f"{module} keeps the eye as the lens shows it for the vignette")
        # the vignette follows artificial motion only, read from the engine's cvar
        require(read(module), 'cvarSystem->GetCVarFloat( "vr_comfortVignette" )',
                f"{module} reads the vignette setting without touching the frame state")
        # a zoom magnifies each eye by the weapon's own ratio; the dot alone marks it
        require(read(module), "const float zoomScale = player->VRZoomScale();",
                f"{module} magnifies the eyes for a weapon's zoom")
    # every view hands the underwater state over before its 3D pass, which latches it, and washes the
    # world it drew under the HUD: a headset's eyes, a stereoscopic display's eyes and the window
    view = read("src/game/PlayerView.cpp")
    render = view[view.index("void idPlayerView::RenderPlayerView( idUserInterface *hud, bool menuPaused ) {"):]
    render = render[:render.index("\n}\n")]
    require(render, "\t\tLiquidOverlay( eyeLiquidContents, false );\n\t\tVRView( hud, view, vrFrame, vrTrackingYaw );",
            "a headset's eyes draw after the underwater state is handed over")
    require_order(render[render.index("\tif ( g_skipViewEffects.GetBool() ) {"):],
                  ("LiquidOverlay( eyeLiquidContents, false );",
                   "if ( player->GetInfluenceMaterial() || player->GetInfluenceEntity() ) {",
                   "DrawPausedScene( hud, view, menuPaused );", "LiquidWash();", "DrawRetainedViewEffects();",
                   "SingleView( hud, view, RF_GUI_ONLY );", "ScreenFade();"),
                  "the window's view hands the underwater state to its 3D pass and washes the world under the "
                  "retained view effects and the HUD")
    stereo = view[view.index("bool idPlayerView::StereoView("):]
    require_order(stereo[:stereo.index("\n}\n")],
                  ("LiquidOverlay( eyeLiquidContents, false );", "for ( int eye = 0; eye < 2; eye++ ) {",
                   "SingleView( hud, &eyeView, RF_NO_GUI | RF_PRIMARY_VIEW );", "LiquidWash();",
                   "renderSystem->SetVRRenderTarget( -1 );"),
                  "a stereoscopic display hands the underwater state over before its eyes and washes each eye")

    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    for banned in ("SendInput", "keybd_event", "mouse_event", "XTest"):
        if banned in openxr:
            raise AssertionError(f"OpenXR input must not synthesise OS input ({banned})")
    require(openxr, "Sys_PostVRControllerKey( key, down );", "controller buttons take the gamepad key path")
    require(openxr, "createInfo.applicationInfo.apiVersion = XR_API_VERSION_1_0;", "the instance asks for OpenXR 1.0")
    require(openxr, "XR_KHR_OPENGL_ENABLE_EXTENSION_NAME", "the session binds OpenGL or Vulkan")
    require(openxr, '#define VR_FRAME_CONTROLLER_EXTENSION_NAME\t\t"XR_VALVE_frame_controller_interaction"',
            "Steam Frame controllers use their native OpenXR interaction profile")
    require(openxr, '"/interaction_profiles/valve/frame_controller_valve"',
            "Steam Frame controller bindings are suggested when supported")
    require(read("src/game/PlayerView.cpp"), 'cvarSystem->SetCVarBool( "vr_weaponPistolGrip", player->IsVRPistolGrip() );',
            "the game publishes whether the active weapon uses a two-handed pistol grip")
    require(read("src/game/PlayerView.cpp"), "VRWrist_PrepareBrackets( interactBrackets, zoomScale );",
            "world GUI interact brackets render in 3D stereo in VR")
    require(read("src/game/Player.cpp"), 'playerInfo.SetInt( "previous_weapon", previousWeapon );',
            "previousWeapon carries across single-player level transitions")
    for token in vrActionTokens():
        require(openxr, token, "OpenXR action names are localised")

    session = read("src/framework/Session.cpp")
    begin = session.index("\tvrSystem->BeginFrame();\n\trenderSystem->BeginFrame(")
    end = session.index("\tvrSystem->EndFrame();\n\n\tinsideUpdateScreen = false;")
    if not begin < end:
        raise AssertionError("an XR frame must bracket one UpdateScreen")
    require(read("src/renderer/RenderSystem_init.cpp"), "R_RendererModule_RendererDeviceEvent( RENDER_DEVICE_STOPPING );",
            "the session closes before the renderer destroys its context")
    require(session, "\tDraw();\n\tvrSystem->DrawMenuPointer();\n",
            "the menu pointer draws over every other 2D element of the frame")
    backend = read("src/sys/sdl3/sdl3_backend.cpp")
    require(backend, "#ifndef ID_DEDICATED\nvoid Sys_PostVRControllerKey(int key, bool down) {",
            "only the client posts VR controller keys")
    require(backend, "SDL3_QueueMouseButtonEvent(key, down, eventTime, false);",
            "pointer clicks reach menus like mouse buttons and never the usercmd poll")
    require(backend, "bool Sys_PostVRPointer(bool onScreen, float u, float v) {",
            "the menu pointer takes the mouse's route into menus")


def vrActionTokens() -> list[str]:
    return [f'"{key}"' for key in ACTION_STRINGS]


def check_audit_leads() -> None:
    """The leads the 17 November headset audit left open (VR-02)."""
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    # controllers with too few buttons: Index's left pad force, a touchpad pressed by region on Vive and WMR
    require(openxr, '{ VR_ACTION_SECONDARY, VR_HAND_LEFT, "input/trackpad/force" },', "Index: the left pad's force is the flashlight")
    vive = openxr[openxr.index("static const vrBinding_t vrViveBindings[] = {"):openxr.index("static const vrBinding_t vrMotionControllerBindings[] = {")]
    require(vive, 'VR_BOTH_HANDS( VR_ACTION_TRACKPAD_CLICK, "input/trackpad/click" ),', "Vive: the pad pressed by region")
    if "VR_ACTION_THUMBSTICK_CLICK" in vive:
        raise AssertionError("Vive: the pad's centre is the stick click through its regions, not as a whole")
    wmr = openxr[openxr.index("static const vrBinding_t vrMotionControllerBindings[] = {"):openxr.index("static const vrBinding_t vrSimpleBindings[] = {")]
    require(wmr, 'VR_BOTH_HANDS( VR_ACTION_TRACKPAD_CLICK, "input/trackpad/click" ),', "WMR: the pad pressed by region")
    require(openxr, "trackpadRegion[hand] = VR_TrackpadRegion( input.padX, input.padY, padIsStick ? 0.5f : 0.0f );",
            "a pad's region is taken as the press begins")
    # a compositor hitch costs a frame, not the session
    require(openxr, "for ( int attempt = 1; waited == XR_TIMEOUT_EXPIRED && attempt < VR_IMAGE_WAIT_ATTEMPTS; attempt++ ) {",
            "a swapchain wait that times out is made again")
    # optional calls never stop VR
    for call in ("xrApplyHapticFeedback", "xrGetCurrentInteractionProfile", "requestRefreshRate", "setPerformanceLevel"):
        require(openxr, f"CheckOptional( {call}(", f"{call} is optional")
    require(openxr, "void idVRSystemOpenXR::TurnBody( float yawDegrees ) {", "the engine turns the body for a multiplayer facing")
    for tree in ("game",):
        weapon = read(f"src/{tree}/Weapon.cpp")
        require(weapon, "gameLocal.TracePoint( owner, clearance, playerViewOrigin, muzzleOrigin, MASK_SHOT_RENDERMODEL, owner );",
                f"{tree}: a hand-held muzzle stays short of a wall")
        require(weapon, "\t\t\tif ( owner->IsVRHandAiming() ) {\n\t\t\t\tstart = playerViewOrigin;\n\t\t\t}\n",
                f"{tree}: a projectile's way is cleared from the hand")
    # single player clears a hand-held shot from the body's eye with the shot's own clip mask
    # (openxr_vr_wall_clearance_smoke.py proves it in game); multiplayer keeps the paths above
    weapon = read("src/game/Weapon.cpp")
    player = read("src/game/Player.cpp")
    require(player, "bool idPlayer::ClearVRShot( const idVec3 &eye, const idVec3 &hand, idVec3 &launch, int clipMask,",
            "one clearance for every hand-held single-player shot")
    require(player, "ClearVRShot( firstPersonViewOrigin, handOrigin, origin, MASK_SHOT_RENDERMODEL );",
            "the weapon hand is cleared from the body's eye, not the lifted tracking origin")
    require(weapon, "const bool vrHandShot = owner->IsVRHandAiming() && !gameLocal.isMultiplayer;",
            "the muzzle's single-player clearance leaves multiplayer alone")
    require(weapon, "vrShotCleared = owner->ClearVRShot( owner->firstPersonViewOrigin, playerViewOrigin, muzzleOrigin, GetVRShotClipMask( altAttack ) );",
            "the muzzle is cleared with the shot's own clip mask")
    require(weapon, "if ( owner->IsVRHandAiming() && !gameLocal.isMultiplayer ) {\n\t\t\t\t// single player: from the body's eye through the hand, with this",
            "a projectile's launch is cleared with its own box and clip mask in single player only")
    require(weapon, "return dict.GetNumKeyVals() > 0 ? idProjectile::GetClipMask( &dict ) : MASK_SHOT_RENDERMODEL;",
            "a projectile weapon's shot mask is its projectile's")
    require(weapon, "const int clipMask = idProjectile::GetClipMask( &proj->spawnArgs );",
            "the launch is cleared with the mask Launch gives the projectile")
    require(player, "const int shotMask = armed ? weapon->GetVRShotClipMask( zoomed ) : MASK_SHOT_RENDERMODEL;",
            "the aim marker stops where the weapon's own shot stops")
    require(read("src/game/Projectile.cpp"), "clipMask = GetClipMask( &spawnArgs );", "Spawn and the VR clearance share one clip mask")
    require(read("src/game/weapon/WeaponLightningGun.cpp"), "ClearVREffectOrigin( origin );", "the lightning beam leaves the near side of a wall")
    require(read("src/game/Player.cpp"), "VR_RoomScaleCatchUp( distance, freeRadius, 5.0f * frame.unitsPerMetre * MS2SEC( gameLocal.msec ) );",
            "room scale catches up at a sprint")
    mp = read("src/game/Player.cpp")
    require(mp, "vrSystem->TurnBody( handFromHead );", "a multiplayer client turns its head onto the server's facing")
    require(mp, "if ( !gameLocal.isClient && ( usercmd.buttons & BUTTON_VRAIM ) != 0 && GetVRHandFromHead( handFromHead ) ) {",
            "the listen server's own player turns its delta directly")
    # (one UpdateViewAngles serves both modes: single player asks its own headset alone, as game_sp did)
    require(mp, "const bool vrTrackedAim = gameLocal.isMultiplayer ? ( ( usercmd.buttons & BUTTON_VRAIM ) != 0 || vrHeadset ) : vrHeadset;",
            "the server knows a VR client by its usercmd in frozen views")
    require(mp, "\tif ( wheelHoldsView && !vrTrackedAim ) {\n\t\tUpdateDeltaViewAngles( viewAngles );",
            "a held view leaves a tracked aim's delta as it is in both modes")


def check_body() -> None:
    system = read("src/framework/VRSystem.cpp")
    require(system, 'idCVar vr_body( "vr_body", "2",', "the body is drawn, arms included, by default")
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    require(openxr, "frame.body = idMath::ClampInt( VR_BODY_OFF, VR_BODY_FULL, vr_body.GetInteger() );",
            "the frame carries the body setting to the game modules")
    require(openxr, "frame.twoHanded = twoHanded;", "the frame says when both hands hold the gun")
    require(read("src/framework/VRSystem.h"), '#include "VRBody.h"', "both game modules see the body solver")
    body = read("src/framework/VRBody.h")
    for function in ("float VRBody_PoseTrunk", "idVec3 VRBody_Elbow", "idVec3 VRBody_ArmElbow",
                     "void VRBody_PoseUpperArm", "void VRBody_PoseHand", "void VRBody_FoldHand",
                     "void VRBody_FoldArm", "void VRBody_AimViewArm", "void VRBody_FoldViewArm"):
        require(body, f"ID_INLINE {function}(", "the shared body solver")
    math = read("src/framework/VRMathCore.h")
    native = read("tools/tests/native/VRMathCoreTest.cpp")
    for function in ("VR_SolveTwoBone", "VR_BodyYawFollow", "VR_NeckFromHead", "VR_BodyScale", "VR_HeadingDegrees",
                     "VR_RoomScaleCatchUp", "VR_ModelYawFollow", "VR_TrackpadRegion"):
        require(math, f" {function}( ", "the body's geometry is free of any model")
        require(native, f"{function}( ", "the body's geometry is natively tested")
    for tree in ("game",):
        local = read(f"src/{tree}/Game_local.cpp")
        begin = local.index("\tplayer->BeginVRBody();\n")
        weapon = local.index("player->weaponViewModel->UpdatePresentationWeapon( player->CanShowWeaponViewmodel() );", begin)
        finish = local.index("\tplayer->FinishVRBody();\n", weapon)
        if not begin < weapon < finish:
            raise AssertionError(f"{tree}: the draw pass poses the trunk, then the view weapon's arms, then the body's")
        player = read(f"src/{tree}/Player.cpp")
        require(player, "\tbody.allowSurfaceInViewID = entityNumber + 1;\n", f"{tree}: the body is seen in the player's own view only")
        require(player, "\tbody.noShadow = true;\n", f"{tree}: the model everyone else sees casts the shadow")
        require(player, "|| health <= 0 || spectating || IsHidden() || renderEntity.hModel == NULL ) {\n\t\tFreeVRBody();",
                f"{tree}: no body for the dead, spectators or hidden drivers")
        require(player, "\t\tvrBodySeated = true;\n\t\tvrBodyMode = VR_BODY_TORSO;", f"{tree}: an exposed seat shows the seat's own pose")
        require(player, "for ( int hand = 0; hand < VR_NUM_HANDS && !vrBodySeated; hand++ ) {", f"{tree}: a seated body keeps its hands on the controls")
        require(player, "modelYaw = VR_ModelYawFollow( vrModelYaw, viewAngles.yaw, viewAngles.pitch );",
                f"{tree}: the model holds its heading while the gun points at the floor or the sky")
        require(player, "vrBodyAxis = VR_TrackingAxis( trackingYaw + vrBodyYaw );", f"{tree}: the torso's heading rides the tracking space")
        weapon_source = read(f"src/{tree}/Weapon.cpp")
        require(weapon_source, "const idJointMat *rvWeapon::PoseVRArms(", f"{tree}: the view weapon's arms meet the body")
        require(weapon_source, "renderEntity.weaponDepthHackInViewID = owner->IsVRHandAiming() ? 0 : owner->entityNumber + 1;",
                f"{tree}: a gun in the hand keeps its true place in depth")
        # a left-handed hold: the view model's arms mirrored across the barrel
        # plane by an entity of their own, the gun as modelled
        require(weapon_source, "\tif ( mirrored && !vrArmsMirrorable ) {\n\t\thideSurfaces |= vrArmSurfaces;\n\t\treturn NULL;",
                f"{tree}: a view model that cannot be mirrored leaves the body's own arms to the left hand")
        require(weapon_source, "VRBody_MirrorPlacement( origin, axis, vrHoldMuzzle, VRBody_BarrelNormal( vrHoldBarrel ), origin, axis );",
                f"{tree}: the left-handed arms are mirrored across the barrel plane")
        require(weapon_source, "mirroredArms.suppressSurfaceMask = presentationRenderEntity.suppressSurfaceMask | ~armSurfaces;",
                f"{tree}: the mirrored entity draws the arms alone")
        require(weapon_source, "presentationRenderEntity.suppressSurfaceMask |= armSurfaces;",
                f"{tree}: the gun drawn as modelled hides its own arms")
        require(weapon_source, "vrHoldGripLeft = VRBody_MirrorPoint( vrHoldGrip, vrHoldMuzzle, VRBody_BarrelNormal( vrHoldBarrel ) );",
                f"{tree}: the left hand grips the right grip's mirror image")
        require(weapon_source, "\t\tif ( mirrored ) {\n\t\t\t// Mirrored, the model's left hand supports with the right\n",
                f"{tree}: the mirrored support hand follows the right controller's mirror image")
        require(player, "weapon->GetVRHold( barrel, grip, frame.weaponHand == VR_HAND_LEFT );",
                f"{tree}: the gun sits in the left hand by the mirrored grip")
    body = read("src/framework/VRBody.h")
    require(body, "\tconst idVec3 shifted = origin + ( normal * ( 2.0f * ( point * normal ) ) ) * axis;\n\tmirroredAxis = reflect * axis;",
            "VRBody_MirrorPlacement may write over its own arguments")
    # reflected models wind the other way round in every backend
    require(read("src/renderer/tr_backend.cpp"),
            "R_GLStateCache().SetFrontFace( R_SpaceWindsReflected( space ) ? GL_CW : GL_CCW );",
            "GL legacy passes turn the front face for a reflected space")
    # the shared winding rule: a model matrix of negative determinant turns
    # (a surface GUI turns only for its mirrored host, 966d8ae6f)
    local = read("src/renderer/tr_local.h")
    require(local, "+ m[2] * ( m[4] * m[9] - m[5] * m[8] );\n\treturn determinant < 0.0f;",
            "a mirrored model matrix winds reflected")
    require(local, "\tif ( space->surfaceGuiSpace ) {\n\t\treturn space->surfaceGuiHostReflected;\n\t}\n"
            "\treturn R_ModelMatrixReflects( space->modelMatrix );",
            "every space but a surface GUI winds by its model matrix")
    render = read("src/renderer/tr_render.cpp")
    if render.count("\t\tRB_SetSurfaceWinding( drawSurf->space );\n\t\ttriFunc_( drawSurf );") != 3:
        raise AssertionError("the GL draw-surface loops set the winding before each surface draws")
    require(read("src/renderer/ModernGLExecutor.cpp"), "\tR_GLStateCache().SetFrontFace( GL_CCW );\n",
            "the modern GL executor keeps the default front face")
    require(read("src/renderer/Vulkan/vk_ExecutorHooks.h"), "class vkSurfaceWinding_t {", "Vulkan winds a reflected surface's draws")
    interactions = read("src/renderer/Vulkan/vk_Interactions.cpp")
    for needle in ("\tvkSurfaceWinding_t winding( interPass.cmd, surf, !preparing );",
                   "static void VK_T_BasicFog( const drawSurf_t *surf ) {\n\tconst srfTriangles_t *tri = surf->geo;\n\tvkSurfaceWinding_t winding( interPass.cmd, surf );",
                   "static void VK_T_BlendLight( const drawSurf_t *surf ) {\n\tconst srfTriangles_t *tri = surf->geo;\n\tvkSurfaceWinding_t winding( interPass.cmd, surf );"):
        require(interactions, needle, "Vulkan interactions, fog and blend lights wind reflected surfaces")
    executor = read("src/renderer/Vulkan/vk_GuiExecutor.cpp")
    if executor.count("vkSurfaceWinding_t winding( cmd, drawSurf );") != 2:
        raise AssertionError("Vulkan depth fill and shader passes wind reflected surfaces")


def check_strings() -> None:
    for language in LANGUAGES:
        table = read(f"content/baseoq4/pak0/strings/{language}_openq4.lang")
        for key in ACTION_STRINGS:
            if not re.search(rf'"{key}"\t"[^"]+"', table):
                raise AssertionError(f"{language}_openq4.lang lacks {key}")


def check_detection() -> None:
    """VR Mode and headset detection (VR-08): stage one loads no runtime, stage
    two asks only when the player allowed it, and the choice is made before
    the renderer is."""
    probe = read("src/sys/openxr/OpenXRRuntimeProbe.cpp") + read("src/sys/openxr/OpenXRRuntimeProbe.h")
    for call in ("xrCreateInstance", "xrGetSystem", "xrEnumerate", "LoadLibrary", "dlopen", "openxr/openxr.h"):
        if call in probe:
            raise AssertionError(f"stage one must read, never load: the probe names {call}")
    for source in ('getenv( "XR_RUNTIME_JSON" )', '"SOFTWARE\\\\Khronos\\\\OpenXR\\\\1"', '"ActiveRuntime"', "AvailableRuntimes",
                   '"XDG_CONFIG_HOME"', '"XDG_CONFIG_DIRS"', "RuntimeSource::AndroidHeadset"):
        require(probe, source, "stage one reads what the loader reads")
    system = read("src/framework/VRSystem.cpp")
    require(system, '"1 = on (plays in VR whenever a headset is there), 2 = automatic', "VR Mode is Off, On or Automatic")
    require(system, "0, 2, idCmdSystem::ArgCompletion_Integer<0,2> );", "vr_enable takes 0, 1 and 2")
    require(system, 'idCVar vr_offerAnswered( "vr_offerAnswered", "0", CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_BOOL,',
            "the one-time question is remembered")
    xr = read("src/sys/openxr/OpenXRSystem.cpp")
    start = xr[xr.index("void idVRSystemOpenXR::StartIfRequested( void ) {"):xr.index("bool idVRSystemOpenXR::SessionWanted( void ) const {")]
    if start.index("!InstanceWanted()") > start.index("if ( !CreateInstance() ) {"):
        raise AssertionError("StartIfRequested must check InstanceWanted before it creates an instance")
    wanted = xr[xr.index("bool idVRSystemOpenXR::InstanceWanted( void ) const {"):xr.index("void idVRSystemOpenXR::ProbeRuntime( void ) {")]
    require(wanted, "return detectRequested || mode == VR_MODE_ON", "VR Mode off asks no runtime unless vr_detect does")
    require(xr, "if ( !SessionWanted() || runtimeStopped ) {\n\t\treturn false;\n\t}",
            "the Vulkan renderer takes the runtime's device only when VR wants a session")
    boot = read("src/renderer/RendererModule.cpp")
    early = boot[boot.index("void R_RendererModule_BootEarly( void ) {"):]
    if not early.index('StartupVariable( "vr_enable"') < early.index("VR_BootDecide();") < early.index("R_RendererModule_Boot();"):
        raise AssertionError("VR Mode decides after vr_enable is read and before the renderer is chosen")
    require(boot, "requestedApi = RM_AutomaticApi(VR_WantsRenderer());", "the automatic renderer follows what VR wants")
    session = read("src/framework/Session_vr.cpp")
    require(session, 'MessageBox( MSG_YESNO, message.c_str(), strings->GetString( "#str_230120" ), false, OFFER_YES, OFFER_NO );',
            "the title asks in the session's message box")
    require(session, "vr_offerAnswered.SetBool( true );", "either answer is kept")
    require(read("src/framework/Session_menu.cpp"), "if ( !Session_VROfferAnswer( msgFireBack[ 0 ].c_str() ) ) {",
            "the question's answers apply in the session, not as menu commands")
    smoke = read("tools/tests/openxr_vr_detection_smoke.py")
    for case in ("no-runtime", "offer-no", "offer-yes", "auto-late", "auto-launch"):
        require(smoke, f'"{case}" in cases', "the detection smoke covers every case")
    require(smoke, "with VR Mode off the runtime was loaded", "the smoke proves stage one loads no runtime")
    runtime = read("tools/tests/openxr/OpenXRTestRuntime.cpp")
    require(runtime, '"OPENQ4_XR_TEST_HEADSET"', "the test runtime can have no headset, or one that connects later")
    require(runtime, "return XR_ERROR_FORM_FACTOR_UNAVAILABLE;", "a runtime without a headset answers as real ones do")


def check_wrists(view_module: str) -> None:
    """The status on the wrists (vr_hudMode 1, VR-09): two displays drawn in the eyes, and the stock HUD, the
    objective notices and the engine's old wrist band standing down."""
    view = read(view_module)
    require(view, "VRWrist_Prepare( wristStatus, vrFrame, eyeOrigin, trackingYaw, wrists && !vrFrame.menuUp, wrists && !vrFrame.menuUp );",
            "the wrists and the damage arcs stand down while a menu takes the hands")
    require(view, "if ( player->objectiveSystem && ( !VRWrist_HudOnWrists() || player->VRObjectivesInFront() ) ) {",
            "with the status on the wrists the objective notices go there; open objectives and a failure stay in front")
    player = read("src/game/Player.cpp")
    require(player, "\t\tif ( !VRWrist_HudOnWrists() ) {\n\t\t\tDrawHudWithStatusBar( _hud );\n\t\t}\n\t\tif ( !gameLocal.isMultiplayer ) {\n"
            "\t\t\tDrawWeaponWheel();", "the stock HUD is not drawn while the status is on the wrists; the weapon wheel still is")
    require(player, 'VRWrist_NotePickup( itemName, item->GetString( "inv_icon" ) );', "inventory pickups reach the off hand's display")
    require(player, 'VRWrist_NotePickup( common->GetLocalizedString( langToken ), item->spawnArgs.GetString( "inv_icon" ) );',
            "item pickups reach the off hand's display")
    require(player, "VRWrist_NoteObjective( info.title.c_str(), false );", "a new objective reaches the off hand's display")
    require(player, "VRWrist_NoteObjective( title, true );", "a completed objective reaches the off hand's display")
    require(player, 'status.strogg = hud != NULL && idStr::FindText( hud->Name(), "strogg", false ) >= 0;',
            "the Strogg HUD (hud_strogg, q4xhud_strogg) picks the Strogg colours")
    wrist = read("src/game/VRWristDisplay.cpp")
    for needle, why in (
            ("const int weaponHand = frame.weaponHand == VR_HAND_LEFT ? VR_HAND_LEFT : VR_HAND_RIGHT;", "left-handed play swaps the wrists"),
            ('declManager->FindMaterial( "gfx/guis/hud/icons/item_health" )', "the stock health icon"),
            ('declManager->FindMaterial( "gfx/guis/hud/icons/item_armor" )', "the stock armor icon"),
            ('declManager->FindMaterial( "gfx/guis/hud/icons/icon_infinity" )', "the stock infinity sign for the blaster and gauntlet"),
            ("uiManager->BuildHudText(", "text is shaped by the UI's localized font policy"),
            ("panel.alpha *= HOLDING_DIM;", "the off hand's display dims while it holds the foregrip"),
            ("VRWrist_NearFade( metres )", "a display near the eyes fades out"),
            ("VRWrist_ShouldDock(", "close wrist displays dock cleanly instead of overlapping"),
            ("VRWrist_StepDock(", "wrist display docking animates smoothly across frames"),
            ('declManager->FindMaterial( "_retainedSolid" )', "VR wrist displays use premultiplied analytic edge AA"),
            ("const palette_t &palette = status.strogg ? stroggPalette : marinePalette;", "the Strogg HUD's colours after the Stroggification")):
        require(wrist, needle, why)
    openxr = read("src/sys/openxr/OpenXRSystem.cpp")
    for gone in ("VR_WRIST_BAND", "XrCompositionLayerQuad wrist;", "VR_WristCentre"):
        if gone in openxr:
            raise AssertionError(f"the engine no longer crops the HUD onto a wrist layer ({gone})")
    cvars = read("src/framework/VRSystem.cpp")
    require(cvars, 'idCVar vr_hudMode( "vr_hudMode", "1",', "the wrists are the default in a headset")
    require(cvars, 'idCVar vr_wristWidth( "vr_wristWidth", "0.11",', "each wrist display is 11 cm wide")
    require(read("src/ui/UserInterfaceRetained.cpp"), '{"vr_hudMode",{0,0,1,true,{},{1,0}}}', "the Status Display row may set vr_hudMode")
    require(read("tools/ui/retained_game.py"), 'choice("game_vrhud", "#str_233560", "vr_hudMode", "#str_233561", (1, 0)),',
            "the Virtual Reality tab offers On Wrists or HUD")
    require(read("tools/ui/retained_vr.py"), 'choice("vrsetup_hud", "#str_233560", "vr_hudMode", "#str_233561", (1, 0)),',
            "VR SETUP offers On Wrists or HUD")
    for language in ("brazilian", "czech", "english", "french", "german", "hungarian", "italian", "polish", "russian", "spanish",
                     "turkish", "ukrainian"):
        table = read(f"content/baseoq4/pak0/strings/{language}_openq4.lang")
        for number in range(233560, 233568):
            require(table, f'"#str_{number}"', f"{language} has the wrist displays' strings")
    require(read("meson.build"), "files('tools/tests/native/VRWristCoreTest.cpp')", "the wrist decisions are natively tested")
    # the stereo heading's id counts the VR rows before it; a stale one fails the page's load
    heading = re.search(r'STEREO_HEADING = "([^"]+)"', read("tools/ui/retained_game.py")).group(1)
    # The Awakening's pages ship in its own pack, pak3 (629450316)
    for pack, page in (("pak0", "game"), ("pak3", "game_awakening")):
        text = read(f"content/baseoq4/{pack}/guis/menu/settings/{page}.rui")
        if re.search(r'"id"\s*:\s*"' + re.escape(heading) + r'"', text) is None:
            raise AssertionError(
                f"the {page} page holds the stereo heading the VR variant hides: missing '\"id\": \"{heading}\"'"
            )


def check_haptics() -> None:
    """Directional and event haptics (VR-02): headset-only, prediction-safe, never alone."""
    player = read("src/game/Player.cpp")
    for token, label in (
        ("void idPlayer::VREventPulse(", "the event pulses have one way in"),
        ('cvarSystem->GetCVarFloat( "vr_hapticEvents" )', "vr_hapticEvents scales the event pulses"),
        ("vrSystem == NULL || !vrSystem->IsActive() || gameLocal.GetLocalPlayer() != this || !gameLocal.isNewFrame",
         "event pulses stay in the local headset and never repeat for prediction"),
        ("float idPlayer::VRHitSide(", "a hit's side is placed by the tracked head"),
        ("scale[ VR_HAND_LEFT ] = 1.0f - 0.75f * side;", "a hit keeps the hand on its side whole and quiets the other"),
        ("VRVibrate( true, true, hitStrength, 90, side );", "hits pulse both hands with their side"),
        ('VREventPulse( true, true, 0.3f + 0.7f * fall, 80, "landing" );', "a fall jolts both hands beside its landing sound"),
        ("void idPlayer::VRBlastPulse( float scale ) const {", "an effect's shake pulses the hands"),
    ):
        require(player, token, label)
    require(read("src/game/Game_local.cpp"), "player->VRBlastPulse( scale );",
            "every BSE shake segment reaches the hands, in multiplayer too")
    require(read("src/game/anim/Anim_Blend.cpp"), 'player->VREventPulse( false, true, 0.45f, 25, "reload" );',
            "a reload animation's sounds tick the off hand")
    require(read("src/game/anim/Anim_Blend.cpp"), 'name.Icmpn( "reload", 6 ) == 0',
            "only reload animations tick")
    require(read("src/game/Weapon.cpp"), 'owner->VREventPulse( true, false, 0.4f, 35, "draw" );',
            "a drawn weapon pulses the weapon hand")
    require(read("src/framework/VRSystem.cpp"), 'idCVar vr_hapticEvents( "vr_hapticEvents", "1"',
            "vr_hapticEvents defaults on")
    require(read("src/game/gamesys/SysCmds.cpp"), '"testVRHaptics",', "the haptics smoke has its dev command")
    smoke = read("tools/tests/openxr_vr_haptics_smoke.py")
    for token in ('"q4xbase"', "hit_turned", "blast_far", "events_off", "landing_fall", "weapon_goobgun"):
        require(smoke, token, "the haptics smoke covers every kind in both campaigns")


def check_documents() -> None:
    for relative in ("docs/user/vr.md", "docs/dev/archive/2026-10-18/plans/2026-10-02-openxr-vr.md", "LICENSES/openxr-sdk.txt",
                     "tools/tests/openxr_vr_smoke.py", "tools/tests/openxr_vr_menu_smoke.py",
                     "tools/tests/openxr_vr_touch_smoke.py", "src/framework/VRTouchCore.h",
                     "tools/tests/openxr_vr_mp_smoke.py", "tools/tests/openxr_vr_detection_smoke.py",
                     "tools/tests/openxr_vr_haptics_smoke.py",
                     "tools/tests/openxr/OpenXRTestRuntime.cpp",
                     "tools/tests/native/VRMathCoreTest.cpp"):
        if not (ROOT / relative).is_file():
            raise AssertionError(f"missing {relative}")
    # fingertip presses: the hysteresis is natively tested, and single player only
    require(read("tools/tests/native/VRMathCoreTest.cpp"), "TestFingertipTouch();", "the fingertip's one-poke-one-click is natively tested")
    player = read("src/game/Player.cpp")
    require(player, "const bool touching = !gameLocal.isMultiplayer && FindVRTouch(", "fingertip focus stays out of multiplayer")
    guide = read("docs/user/vr.md")
    for cvar in ("vr_enable", "vr_aimMode", "vr_aimLaser", "vr_hapticStrength", "vr_turnMode", "vr_recenter",
                 "vr_restart", "vr_twoHanded", "vr_comfortVignette", "vr_physicalCrouch", "vr_vehicleStereo",
                 "vr_refreshRate", "vr_performanceLevel", "vr_body", "vr_detect", "vr_start", "vr_offer", "vr_setup",
                 "ui_retainedVRTextScale", "vr_hapticEvents"):
        require(guide, cvar, "the VR guide documents the settings players use")


def main() -> int:
    check_build()
    check_abi()
    check_vulkan()
    check_egl()
    check_android()
    check_runtime_services()
    check_play_space()
    check_temporal()
    check_stereo_sharing()
    check_engine()
    check_body()
    check_detection()
    check_haptics()
    check_audit_leads()
    check_strings()
    check_documents()
    print("openxr_vr_contract: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
