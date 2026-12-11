#!/usr/bin/env python3
"""Regression tests for Windows WGL pixel-format/context fixes and GDI Generic diagnostics.

Validates:
1. The pinned SDL3 package patch (`wgl-pixel-format-context.patch`) applies cleanly and
   executes the patched `WIN_GL_ChoosePixelFormat`, `WIN_GL_ChoosePixelFormatARB`, and
   `WIN_GL_CreateContext` bodies against counted Windows/WGL doubles.
2. The production `SDL3_ParseGLVersionString`, `SDL3_ContextMatchesCandidate`, and
   `R_IsMicrosoftGDIGenericOpenGL` functions reject mismatched/GDI Generic contexts
   correctly.
3. Startup diagnostics log GL_VENDOR/GL_RENDERER/GL_VERSION before extension gating and
   all 12 localized string tables provide `#str_234153`.
"""
from __future__ import annotations

import argparse
import configparser
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from sdl3_clipboard_status import body, provision_source

ROOT = Path(__file__).resolve().parents[2]
WRAP = ROOT / "subprojects/sdl3.wrap"
PATCH = ROOT / "subprojects/packagefiles/sdl3/wgl-pixel-format-context.patch"
WGL_FILE = "src/video/windows/SDL_windowsopengl.c"
LOCALES = (
    "english",
    "brazilian",
    "czech",
    "french",
    "german",
    "hungarian",
    "italian",
    "polish",
    "russian",
    "spanish",
    "turkish",
    "ukrainian",
)

WGL_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define WINAPI
#define APIENTRYP *
#define GL_TRUE 1
#define GL_FALSE 0
#define TRUE 1
#define FALSE 0

using BOOL = int;
using BYTE = unsigned char;
using DWORD = unsigned long;
using FLOAT = float;
using UINT = unsigned int;
using HWND = void *;
using HDC = void *;
using HGLRC = void *;
using PROC = void *;
using SDL_GLContext = void *;

#define WS_POPUP 0x80000000u
#define WS_DISABLED 0x08000000u
#define PFD_DOUBLEBUFFER 0x00000001u
#define PFD_STEREO 0x00000002u
#define PFD_DRAW_TO_WINDOW 0x00000004u
#define PFD_SUPPORT_OPENGL 0x00000020u
#define PFD_GENERIC_FORMAT 0x00000040u
#define PFD_GENERIC_ACCELERATED 0x00001000u
#define PFD_TYPE_RGBA 0
#define PFD_MAIN_PLANE 0

#define WGL_CONTEXT_MAJOR_VERSION_ARB 0x2091
#define WGL_CONTEXT_MINOR_VERSION_ARB 0x2092
#define WGL_CONTEXT_FLAGS_ARB 0x2094
#define WGL_CONTEXT_PROFILE_MASK_ARB 0x9126
#define WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB 0x00000002
#define WGL_CONTEXT_RELEASE_BEHAVIOR_ARB 0x2097
#define WGL_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB 0x0000
#define WGL_CONTEXT_RELEASE_BEHAVIOR_FLUSH_ARB 0x2098
#define WGL_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB 0x8256
#define WGL_NO_RESET_NOTIFICATION_ARB 0x8261
#define WGL_LOSE_CONTEXT_ON_RESET_ARB 0x8252
#define WGL_CONTEXT_OPENGL_NO_ERROR_ARB 0x31B3
#define WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB 0x20A9
#define SDL_GL_CONTEXT_PROFILE_ES 0x0004

struct PIXELFORMATDESCRIPTOR {
    unsigned short nSize;
    unsigned short nVersion;
    DWORD dwFlags;
    BYTE iPixelType;
    BYTE cColorBits;
    BYTE cRedBits;
    BYTE cRedShift;
    BYTE cGreenBits;
    BYTE cGreenShift;
    BYTE cBlueBits;
    BYTE cBlueShift;
    BYTE cAlphaBits;
    BYTE cAlphaShift;
    BYTE cAccumBits;
    BYTE cAccumRedBits;
    BYTE cAccumGreenBits;
    BYTE cAccumBlueBits;
    BYTE cAccumAlphaBits;
    BYTE cDepthBits;
    BYTE cStencilBits;
    BYTE cAuxBuffers;
    BYTE iLayerType;
    BYTE bReserved;
    DWORD dwLayerMask;
    DWORD dwVisibleMask;
    DWORD dwDamageMask;
};

typedef HGLRC(APIENTRYP PFNWGLCREATECONTEXTATTRIBSARBPROC)(HDC hDC, HGLRC hShareContext, const int *attribList);

struct SDL_WindowData {
    HDC hdc = reinterpret_cast<HDC>(0x1000);
};
struct SDL_Window {
    SDL_WindowData *internal = nullptr;
};

struct SDL_GLDriverData {
    bool HAS_WGL_ARB_pixel_format = false;
    bool HAS_WGL_ARB_framebuffer_sRGB = false;
    bool HAS_WGL_ARB_context_flush_control = false;
    bool HAS_WGL_ARB_create_context_robustness = false;
    bool HAS_WGL_ARB_create_context_no_error = false;
    PROC (*wglGetProcAddress)(const char *) = nullptr;
    HGLRC (*wglCreateContext)(HDC) = nullptr;
    BOOL (*wglDeleteContext)(HGLRC) = nullptr;
    BOOL (*wglMakeCurrent)(HDC, HGLRC) = nullptr;
    BOOL (*wglShareLists)(HGLRC, HGLRC) = nullptr;
    BOOL (*wglChoosePixelFormatARB)(HDC, const int *, const FLOAT *, UINT, int *, UINT *) = nullptr;
    BOOL (*wglGetPixelFormatAttribivARB)(HDC, int, int, UINT, const int *, int *) = nullptr;
};

struct SDL_VideoDevice {
    struct {
        int red_size = 8;
        int green_size = 8;
        int blue_size = 8;
        int alpha_size = 8;
        int buffer_size = 0;
        int accum_red_size = 0;
        int accum_green_size = 0;
        int accum_blue_size = 0;
        int accum_alpha_size = 0;
        int depth_size = 24;
        int stencil_size = 8;
        int double_buffer = 1;
        int stereo = 0;
        int accelerated = -1;
        int major_version = 2;
        int minor_version = 1;
        int profile_mask = 0;
        int flags = 0;
        int release_behavior = 1;
        int reset_notification = 0;
        int no_error = 0;
        int share_with_current_context = 0;
        int framebuffer_srgb_capable = 0;
        bool HAS_GL_ARB_color_buffer_float = false;
    } gl_config;
    SDL_GLDriverData *gl_data = nullptr;
};

static const char *SDL_Appname = "test";
static void *SDL_Instance = nullptr;
static std::string g_lastError;
static std::vector<PIXELFORMATDESCRIPTOR> g_formats;
static int g_createContextCalls = 0;
static int g_deleteContextCalls = 0;
static int g_makeCurrentNullCalls = 0;
static int g_createAttribsCalls = 0;
static int g_getPixelFormatAttribCalls = 0;
static int g_chooseArbResultPf = 0;
static UINT g_chooseArbMatching = 0;
static BOOL g_chooseArbReturn = TRUE;
static bool g_hasCreateContextAttribs = false;
static HGLRC g_nextContext = reinterpret_cast<HGLRC>(0x2000);

static bool SDL_SetError(const char *msg) { g_lastError = msg ? msg : ""; return false; }
static bool WIN_SetError(const char *msg) { g_lastError = msg ? msg : ""; return false; }
static bool SDL_GL_ExtensionSupported(const char *) { return false; }
static SDL_GLContext SDL_GL_GetCurrentContext() { return nullptr; }
static bool WIN_GL_UseEGL(SDL_VideoDevice *) { return false; }
static HWND CreateWindow(const char *, const char *, unsigned, int, int, int, int, void *, void *, void *, void *) {
    return reinterpret_cast<HWND>(0x3000);
}
static void WIN_PumpEventsForHWND(SDL_VideoDevice *, HWND) {}
static HDC GetDC(HWND) { return reinterpret_cast<HDC>(0x1000); }
static void ReleaseDC(HWND, HDC) {}
static void DestroyWindow(HWND) {}
static void WIN_GL_SetupPixelFormat(SDL_VideoDevice *, PIXELFORMATDESCRIPTOR *pfd) {
    std::memset(pfd, 0, sizeof(*pfd));
    pfd->nSize = sizeof(*pfd);
    pfd->nVersion = 1;
    pfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd->iLayerType = PFD_MAIN_PLANE;
    pfd->iPixelType = PFD_TYPE_RGBA;
}
static int ChoosePixelFormat(HDC, const PIXELFORMATDESCRIPTOR *) { return 1; }
static BOOL SetPixelFormat(HDC, int, const PIXELFORMATDESCRIPTOR *) { return TRUE; }
static int DescribePixelFormat(HDC, int index, UINT, PIXELFORMATDESCRIPTOR *out) {
    if (!out) {
        return static_cast<int>(g_formats.size());
    }
    if (index < 1 || index > static_cast<int>(g_formats.size())) {
        return 0;
    }
    *out = g_formats[static_cast<size_t>(index - 1)];
    return static_cast<int>(g_formats.size());
}

static BOOL fakeWglMakeCurrent(HDC, HGLRC ctx) {
    if (ctx == nullptr) {
        g_makeCurrentNullCalls++;
    }
    return TRUE;
}
static HGLRC fakeWglCreateContext(HDC) {
    g_createContextCalls++;
    g_nextContext = reinterpret_cast<HGLRC>(reinterpret_cast<uintptr_t>(g_nextContext) + 0x10);
    return g_nextContext;
}
static BOOL fakeWglDeleteContext(HGLRC) {
    g_deleteContextCalls++;
    return TRUE;
}
static BOOL fakeWglShareLists(HGLRC, HGLRC) { return TRUE; }
static HGLRC fakeWglCreateContextAttribsARB(HDC, HGLRC, const int *) {
    g_createAttribsCalls++;
    return reinterpret_cast<HGLRC>(0x9000);
}
static PROC fakeWglGetProcAddress(const char *name) {
    if (std::strcmp(name, "wglCreateContextAttribsARB") == 0 && g_hasCreateContextAttribs) {
        return reinterpret_cast<PROC>(&fakeWglCreateContextAttribsARB);
    }
    return nullptr;
}
static BOOL fakeWglChoosePixelFormatARB(HDC, const int *, const FLOAT *, UINT, int *outPf, UINT *outMatching) {
    *outPf = g_chooseArbResultPf;
    *outMatching = g_chooseArbMatching;
    return g_chooseArbReturn;
}
static BOOL fakeWglGetPixelFormatAttribivARB(HDC, int pf, int, UINT, const int *, int *outVal) {
    g_getPixelFormatAttribCalls++;
    assert(pf > 0);
    *outVal = 1;
    return TRUE;
}
static bool WIN_GL_MakeCurrent(SDL_VideoDevice *_this, SDL_Window *window, SDL_GLContext ctx) {
    return _this->gl_data->wglMakeCurrent(window->internal->hdc, ctx) != 0;
}
static bool WIN_GL_DestroyContext(SDL_VideoDevice *_this, SDL_GLContext ctx) {
    _this->gl_data->wglDeleteContext(ctx);
    return true;
}

// PRODUCTION_WGL_METHODS

static PIXELFORMATDESCRIPTOR makePfd(DWORD flags, BYTE color, BYTE alpha, BYTE depth, BYTE stencil) {
    PIXELFORMATDESCRIPTOR p{};
    p.nSize = sizeof(p);
    p.nVersion = 1;
    p.dwFlags = flags;
    p.iLayerType = PFD_MAIN_PLANE;
    p.iPixelType = PFD_TYPE_RGBA;
    p.cColorBits = color;
    p.cRedBits = 8;
    p.cGreenBits = 8;
    p.cBlueBits = 8;
    p.cAlphaBits = alpha;
    p.cDepthBits = depth;
    p.cStencilBits = stencil;
    return p;
}

int main() {
    SDL_GLDriverData glData{};
    glData.HAS_WGL_ARB_pixel_format = true;
    glData.HAS_WGL_ARB_framebuffer_sRGB = true;
    glData.wglGetProcAddress = fakeWglGetProcAddress;
    glData.wglCreateContext = fakeWglCreateContext;
    glData.wglDeleteContext = fakeWglDeleteContext;
    glData.wglMakeCurrent = fakeWglMakeCurrent;
    glData.wglShareLists = fakeWglShareLists;
    glData.wglChoosePixelFormatARB = fakeWglChoosePixelFormatARB;
    glData.wglGetPixelFormatAttribivARB = fakeWglGetPixelFormatAttribivARB;

    SDL_VideoDevice dev{};
    dev.gl_data = &glData;
    SDL_WindowData winData{};
    SDL_Window win{&winData};

    PIXELFORMATDESCRIPTOR target = makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 24, 8, 24, 8);

    // Case 1: Intel Iris Xe style table (PF 1 is single-buffered D=0 S=0, PF 5 is hardware D=24 S=8, PF 6 is GDI Generic with smaller color-bit distance).
    g_formats = {
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL, 32, 8, 0, 0),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 32, 8, 0, 0),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL, 32, 8, 24, 8),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL, 32, 8, 24, 8),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, 32, 8, 24, 8),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER | PFD_GENERIC_FORMAT, 24, 8, 24, 8),
    };
    dev.gl_config.accelerated = -1;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 5);
    dev.gl_config.accelerated = 1;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 5);
    dev.gl_config.accelerated = 0;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 6);

    // Case 2: Pure GDI Generic table (no hardware ICD formats at all).
    g_formats = {
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_GENERIC_FORMAT, 24, 8, 32, 8),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER | PFD_GENERIC_FORMAT, 24, 8, 16, 0),
        makePfd(PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER | PFD_GENERIC_FORMAT, 24, 8, 32, 8),
    };
    dev.gl_config.accelerated = -1;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 3);
    dev.gl_config.accelerated = 1;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 0);
    dev.gl_config.accelerated = 0;
    assert(WIN_GL_ChoosePixelFormat(&dev, winData.hdc, &target) == 3);

    // Case 3: WIN_GL_ChoosePixelFormatARB handles matching==0 without querying format 0.
    int iAttribs[] = {0};
    float fAttribs[] = {0.0f};
    g_chooseArbReturn = TRUE;
    g_chooseArbMatching = 0;
    g_chooseArbResultPf = 99;
    g_getPixelFormatAttribCalls = 0;
    assert(WIN_GL_ChoosePixelFormatARB(&dev, iAttribs, fAttribs) == 0);
    assert(g_getPixelFormatAttribCalls == 0);

    g_chooseArbReturn = TRUE;
    g_chooseArbMatching = 1;
    g_chooseArbResultPf = 5;
    assert(WIN_GL_ChoosePixelFormatARB(&dev, iAttribs, fAttribs) == 5);
    assert(g_getPixelFormatAttribCalls == 1);

    // Case 4: WIN_GL_CreateContext rejects explicit 4.6 compat when wglCreateContextAttribsARB is NULL and cleans up temp_context.
    g_hasCreateContextAttribs = false;
    g_createContextCalls = g_deleteContextCalls = g_makeCurrentNullCalls = g_createAttribsCalls = 0;
    dev.gl_config.major_version = 4;
    dev.gl_config.minor_version = 6;
    dev.gl_config.profile_mask = WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB;
    dev.gl_config.flags = 0;
    assert(WIN_GL_CreateContext(&dev, &win) == nullptr);
    assert(g_lastError == "GL 3.x is not supported");
    assert(g_createContextCalls == 1 && g_deleteContextCalls == 1 && g_makeCurrentNullCalls == 1);

    // Case 5: Unversioned legacy compatibility fallback still succeeds without wglCreateContextAttribsARB.
    dev.gl_config.major_version = 2;
    dev.gl_config.minor_version = 1;
    dev.gl_config.profile_mask = 0;
    dev.gl_config.flags = 0;
    assert(WIN_GL_CreateContext(&dev, &win) != nullptr);

    // Case 6: Hardware ICD with wglCreateContextAttribsARB succeeds for 4.6 compatibility.
    g_hasCreateContextAttribs = true;
    g_createAttribsCalls = 0;
    dev.gl_config.major_version = 4;
    dev.gl_config.minor_version = 6;
    dev.gl_config.profile_mask = WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB;
    assert(WIN_GL_CreateContext(&dev, &win) == reinterpret_cast<SDL_GLContext>(0x9000));
    assert(g_createAttribsCalls == 1);

    std::puts("SDL3 WGL patch behavioral checks passed");
    return 0;
}
"""

ENGINE_HARNESS = r"""
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>

struct idStr {
    static int Icmpn(const char *s1, const char *s2, int n) {
        for (int i = 0; i < n; ++i) {
            unsigned char a = static_cast<unsigned char>(s1[i]);
            unsigned char b = static_cast<unsigned char>(s2[i]);
            int diff = std::tolower(a) - std::tolower(b);
            if (diff != 0 || a == 0 || b == 0) return diff;
        }
        return 0;
    }
    static int FindText(const char *str, const char *text, bool casesensitive = true) {
        if (!str || !text) return -1;
        size_t len = std::strlen(text);
        if (len == 0) return 0;
        for (size_t i = 0; str[i] != '\0'; ++i) {
            size_t j = 0;
            for (; j < len && str[i + j] != '\0'; ++j) {
                char a = str[i + j], b = text[j];
                if (!casesensitive) {
                    a = static_cast<char>(std::tolower(static_cast<unsigned char>(a)));
                    b = static_cast<char>(std::tolower(static_cast<unsigned char>(b)));
                }
                if (a != b) break;
            }
            if (j == len) return static_cast<int>(i);
        }
        return -1;
    }
};

enum rendererContextProfile_t {
    RENDERER_CONTEXT_PROFILE_COMPATIBILITY,
    RENDERER_CONTEXT_PROFILE_CORE,
    RENDERER_CONTEXT_PROFILE_ES
};

struct rendererContextCandidate_t {
    int major;
    int minor;
    rendererContextProfile_t profile;
    bool explicitVersion;
};

// PRODUCTION_ENGINE_METHODS

int main() {
    int major = 0, minor = 0;
    bool isES = false;
    assert(SDL3_ParseGLVersionString("4.6.0 - Build 31.0.101.5590", major, minor, isES) && major == 4 && minor == 6 && !isES);
    assert(SDL3_ParseGLVersionString("1.1.0", major, minor, isES) && major == 1 && minor == 1 && !isES);
    assert(SDL3_ParseGLVersionString("OpenGL ES 3.2 ANGLE", major, minor, isES) && major == 3 && minor == 2 && isES);
    assert(!SDL3_ParseGLVersionString("", major, minor, isES));

    rendererContextCandidate_t compat46{4, 6, RENDERER_CONTEXT_PROFILE_COMPATIBILITY, true};
    rendererContextCandidate_t gles30{3, 0, RENDERER_CONTEXT_PROFILE_ES, true};
    rendererContextCandidate_t fallback{0, 0, RENDERER_CONTEXT_PROFILE_COMPATIBILITY, false};

    assert(!SDL3_ContextMatchesCandidate(compat46, "1.1.0", true));
    assert(!SDL3_ContextMatchesCandidate(compat46, "2.1.0", true));
    assert(!SDL3_ContextMatchesCandidate(compat46, "OpenGL ES 4.6", true));
    assert(!SDL3_ContextMatchesCandidate(compat46, nullptr, true));
    assert(SDL3_ContextMatchesCandidate(compat46, "4.6.0 - Build 31.0.101.5590", true));
    assert(SDL3_ContextMatchesCandidate(compat46, "4.6.0 NVIDIA 591.74", true));
    assert(SDL3_ContextMatchesCandidate(compat46, nullptr, false));

    assert(SDL3_ContextMatchesCandidate(gles30, "OpenGL ES 3.0", true));
    assert(SDL3_ContextMatchesCandidate(gles30, "OpenGL ES 3.2", true));
    assert(!SDL3_ContextMatchesCandidate(gles30, "OpenGL ES 2.0", true));
    assert(!SDL3_ContextMatchesCandidate(gles30, "4.6.0", true));

    assert(SDL3_ContextMatchesCandidate(fallback, "1.1.0", true));
    assert(SDL3_ContextMatchesCandidate(fallback, "2.1 Metal", true));
    assert(!SDL3_ContextMatchesCandidate(fallback, nullptr, true));

    assert(R_IsMicrosoftGDIGenericOpenGL("Microsoft Corporation", "GDI Generic"));
    assert(R_IsMicrosoftGDIGenericOpenGL("Microsoft", "GDI Generic"));
    assert(R_IsMicrosoftGDIGenericOpenGL("", "GDI Generic"));
    assert(!R_IsMicrosoftGDIGenericOpenGL("Intel", "Intel(R) Iris(R) Xe Graphics"));
    assert(!R_IsMicrosoftGDIGenericOpenGL("NVIDIA Corporation", "NVIDIA GeForce RTX 4060 Laptop GPU/PCIe/SSE2"));
    assert(!R_IsMicrosoftGDIGenericOpenGL("Microsoft Corporation", "D3D12 (Intel(R) Iris(R) Xe Graphics)"));
    assert(!R_IsMicrosoftGDIGenericOpenGL("Microsoft Corporation", nullptr));

    std::puts("Engine GL context validation and GDI Generic detection passed");
    return 0;
}
"""


def find_compiler() -> list[str]:
    for name in ("clang++", "g++", "c++"):
        found = shutil.which(name)
        if found:
            return [found, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter"]
    raise RuntimeError("A C++17 compiler (clang++/g++/c++) is required")


def validate_contracts() -> None:
    sdl_backend = (ROOT / "src/sys/sdl3/sdl3_backend.cpp").read_text(encoding="utf-8")
    apply_desc = body(sdl_backend, "static void SDL3_ApplyFramebufferDesc(")
    if "SDL_GL_ACCELERATED_VISUAL" not in apply_desc:
        raise AssertionError("SDL3_ApplyFramebufferDesc must request SDL_GL_ACCELERATED_VISUAL for Windows MSAA attempts")

    init_src = (ROOT / "src/renderer/RenderSystem_init.cpp").read_text(encoding="utf-8")
    create_ctx = body(init_src, "static bool R_CreateOpenGLContext(")
    for token in (
        'common->Printf( "GL_VENDOR: %s\\n", glConfig.vendor_string );',
        'common->Printf( "GL_RENDERER: %s\\n", glConfig.renderer_string );',
        'common->Printf( "GL_VERSION: %s\\n", glConfig.version_string );',
    ):
        if token not in create_ctx:
            raise AssertionError(f"R_CreateOpenGLContext missing early diagnostic log: {token}")

    err_fn = body(init_src, "static void R_ErrorForMissingRequiredOpenGLFeatures(")
    for token in ("R_IsMicrosoftGDIGenericOpenGL(", "#str_234153", "Active OpenGL context:"):
        if token not in err_fn:
            raise AssertionError(f"R_ErrorForMissingRequiredOpenGLFeatures missing {token!r}")

    entry_pattern = re.compile(r'^\s*"#str_234153"\s+"([^"]+)"', re.MULTILINE)
    for locale in LOCALES:
        lang_path = ROOT / "content/baseoq4/pak0/strings" / f"{locale}_openq4.lang"
        text = lang_path.read_text(encoding="utf-8")
        match = entry_pattern.search(text)
        if not match or not match.group(1).strip():
            raise AssertionError(f"{lang_path.name} is missing a non-empty #str_234153 entry")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdl-source", type=Path, help="Existing SDL source tree")
    args = parser.parse_args()

    validate_contracts()
    compiler = find_compiler()

    wrap = configparser.ConfigParser(interpolation=None)
    wrap.read(WRAP, encoding="utf-8")
    diff_files = [item.strip() for item in wrap["wrap-file"].get("diff_files", "").split(",") if item.strip()]
    if wrap["wrap-file"]["directory"] != "SDL3-3.4.18" or "sdl3/wgl-pixel-format-context.patch" not in diff_files:
        raise RuntimeError("subprojects/sdl3.wrap must register sdl3/wgl-pixel-format-context.patch")
    if b"\r" in PATCH.read_bytes():
        raise RuntimeError("wgl-pixel-format-context.patch must remain LF")

    temporary = ROOT / ".tmp"
    temporary.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="sdl3-wgl-context-", dir=temporary) as scratch_str:
        scratch = Path(scratch_str)
        env = dict(os.environ, TEMP=scratch_str, TMP=scratch_str, TMPDIR=scratch_str)
        source, _, _ = provision_source(args.sdl_source, dict(wrap["wrap-file"]), scratch, files=[WGL_FILE])

        staged = scratch / "sdl"
        target = staged / WGL_FILE
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text((source / WGL_FILE).read_text(encoding="utf-8"), encoding="utf-8", newline="\n")
        subprocess.run(["git", "init", "-q"], cwd=staged, env=env, check=True)
        if subprocess.run(["git", "apply", "--check", str(PATCH)], cwd=staged, env=env, capture_output=True).returncode != 0:
            subprocess.run(["git", "apply", "--reverse", "--check", str(PATCH)], cwd=staged, env=env, check=True)
            subprocess.run(["git", "apply", "--reverse", str(PATCH)], cwd=staged, env=env, check=True)
        subprocess.run(["git", "apply", "--check", str(PATCH)], cwd=staged, env=env, check=True)
        subprocess.run(["git", "apply", str(PATCH)], cwd=staged, env=env, check=True)

        wgl_source = target.read_text(encoding="utf-8")
        wgl_methods = "\n\n".join(
            body(wgl_source, signature)
            for signature in (
                "static int WIN_GL_ChoosePixelFormat(",
                "static int WIN_GL_ChoosePixelFormatARB(",
                "SDL_GLContext WIN_GL_CreateContext(",
            )
        )
        wgl_cpp = scratch / "wgl_test.cpp"
        wgl_exe = scratch / ("wgl_test.exe" if os.name == "nt" else "wgl_test")
        wgl_cpp.write_text(WGL_HARNESS.replace("// PRODUCTION_WGL_METHODS", wgl_methods), encoding="utf-8", newline="\n")
        subprocess.run([*compiler, str(wgl_cpp), "-o", str(wgl_exe)], cwd=scratch, env=env, check=True)
        subprocess.run([str(wgl_exe)], cwd=scratch, env=env, check=True)

        gl_ctx_src = (ROOT / "src/renderer/OpenGL/gl_ContextSDL3.cpp").read_text(encoding="utf-8")
        init_src = (ROOT / "src/renderer/RenderSystem_init.cpp").read_text(encoding="utf-8")
        engine_methods = "\n\n".join(
            (
                body(gl_ctx_src, "static bool SDL3_ParseGLVersionString("),
                body(gl_ctx_src, "static bool SDL3_ContextMatchesCandidate("),
                body(init_src, "static bool R_IsMicrosoftGDIGenericOpenGL("),
            )
        )
        engine_cpp = scratch / "engine_test.cpp"
        engine_exe = scratch / ("engine_test.exe" if os.name == "nt" else "engine_test")
        engine_cpp.write_text(ENGINE_HARNESS.replace("// PRODUCTION_ENGINE_METHODS", engine_methods), encoding="utf-8", newline="\n")
        subprocess.run([*compiler, str(engine_cpp), "-o", str(engine_exe)], cwd=scratch, env=env, check=True)
        subprocess.run([str(engine_exe)], cwd=scratch, env=env, check=True)

    print("SDL3 WGL context and GDI Generic diagnostics checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
