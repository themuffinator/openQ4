#!/usr/bin/env python3
"""Contract checks for mobile/apple/ visionOS shell, shell C bridges, XcodeGen spec, and Info plists."""

from __future__ import annotations

import json
import plistlib
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
APPLE_DIR = REPO_ROOT / "mobile" / "apple"
VISION_DIR = APPLE_DIR / "shell-visionos"

# A function an Objective-C (.m) shell file declares `extern`: one or more
# return-type tokens, then the name and its parameter list.
SHELL_EXTERN_DECL_RE = re.compile(r"^[ \t]*extern[ \t]+(?!\")(?:[\w*]+[ \t*]+)+(\w+)[ \t]*\(", re.MULTILINE)
# Opens an `extern "C" { ... }` block in C++.
CXX_EXTERN_C_BLOCK_RE = re.compile(r'extern[ \t]+"C"\s*\{')
CXX_BRACE_RE = re.compile(r"[{}]")
# Third-party C libraries the shell links declare their own C linkage.
SHELL_EXTERN_C_LIBRARY_PREFIXES = ("SDL_",)

UNEXPORTED_ALIGNED_NEW_SYMBOLS = [
    "__ZnwmSt11align_val_t",
    "__ZnamSt11align_val_t",
    "__ZdlPvSt11align_val_t",
    "__ZdaPvSt11align_val_t",
    "__ZnwmSt11align_val_tRKSt9nothrow_t",
    "__ZnamSt11align_val_tRKSt9nothrow_t",
    "__ZdlPvSt11align_val_tRKSt9nothrow_t",
    "__ZdaPvSt11align_val_tRKSt9nothrow_t",
    "__ZdlPvmSt11align_val_t",
    "__ZdaPvmSt11align_val_t",
]


def fail(msg: str) -> None:
    print(f"apple_visionos_contract FAIL: {msg}", file=sys.stderr)
    raise SystemExit(1)


def check_plists() -> None:
    ios_plist = APPLE_DIR / "Info.plist"
    vision_plist = APPLE_DIR / "Info-visionos.plist"
    for p in (ios_plist, vision_plist):
        if not p.is_file():
            fail(f"missing {p.relative_to(REPO_ROOT)}")

    ios_data = plistlib.loads(ios_plist.read_bytes())
    vision_data = plistlib.loads(vision_plist.read_bytes())

    for label, data in (("Info.plist", ios_data), ("Info-visionos.plist", vision_data)):
        for key in (
            "CFBundleIdentifier",
            "CFBundleShortVersionString",
            "CFBundleVersion",
            "UIFileSharingEnabled",
            "LSSupportsOpeningDocumentsInPlace",
            "GCSupportsControllerUserInteraction",
            "NSBluetoothAlwaysUsageDescription",
        ):
            if key not in data:
                fail(f"{label} missing required key '{key}'")
        url_types = data.get("CFBundleURLTypes") or []
        schemes = [s for entry in url_types for s in entry.get("CFBundleURLSchemes", [])]
        if "openq4" not in schemes:
            fail(f"{label} missing openq4:// CFBundleURLSchemes entry")

    # iOS-only keys.
    if not ios_data.get("CADisableMinimumFrameDurationOnPhone"):
        fail("Info.plist must set CADisableMinimumFrameDurationOnPhone=true for ProMotion")
    if not ios_data.get("LSRequiresIPhoneOS"):
        fail("Info.plist must set LSRequiresIPhoneOS=true")
    orientations = ios_data.get("UISupportedInterfaceOrientations", [])
    if set(orientations) != {
        "UIInterfaceOrientationLandscapeLeft",
        "UIInterfaceOrientationLandscapeRight",
    }:
        fail(f"Info.plist orientations must be landscape-only, got {orientations}")

    # visionOS-only keys & forbidden iOS keys.
    manifest = vision_data.get("UIApplicationSceneManifest") or {}
    if not manifest.get("UIApplicationSupportsMultipleScenes"):
        fail("Info-visionos.plist must declare UIApplicationSupportsMultipleScenes inside UIApplicationSceneManifest")
    for forbidden in (
        "UISupportedInterfaceOrientations",
        "CADisableMinimumFrameDurationOnPhone",
        "LSRequiresIPhoneOS",
        "UIRequiredDeviceCapabilities",
        "UIStatusBarHidden",
    ):
        if forbidden in vision_data:
            fail(f"Info-visionos.plist must NOT carry iOS-only key '{forbidden}'")


def check_project_yml() -> None:
    proj_path = APPLE_DIR / "project.yml"
    if not proj_path.is_file():
        fail("missing mobile/apple/project.yml")
    text = proj_path.read_text(encoding="utf-8")

    # Ensure both iOS and visionOS targets exist and carry load-bearing settings.
    for token in (
        "  openQ4:",
        "  openQ4-visionOS:",
        "PRODUCT_BUNDLE_IDENTIFIER: com.darkmatter.openq4",
        'DEVELOPMENT_TEAM: ""',
        "STRIP_INSTALLED_PRODUCT: NO",
        "COPY_PHASE_STRIP: NO",
        "OPENQ4_APPLE_MOBILE=1",
        "OPENQ4_RENDERER_MODULE_STATIC=1",
        "OPENQ4_SWIFT_MAIN=1",
        "OPENQ4_VISIONOS_3D=1",
        "OPENQ4_PUBLIC_BUILD=1",
        "game_arm64.dylib",
        "CompositorServices.framework",
        "ARKit.framework",
    ):
        if token not in text:
            fail(f"mobile/apple/project.yml missing required token: {token}")

    if "game-sp_arm64.dylib" in text or "game-mp_arm64.dylib" in text:
        fail("mobile/apple/project.yml must use unified CORE-07 game_arm64.dylib, not split SP/MP dylibs")

    for sym in UNEXPORTED_ALIGNED_NEW_SYMBOLS:
        flag = f"-Wl,-unexported_symbol,{sym}"
        if text.count(flag) < 2:
            fail(f"mobile/apple/project.yml must unexport {sym} in BOTH iOS and visionOS targets")

    # Split visionOS target block (under targets:, not schemes:) and ensure unavailable frameworks are excluded.
    targets_section = text.split("\ntargets:\n", 1)[1]
    ios_section, vision_section = targets_section.split("  openQ4-visionOS:", 1)
    for unavailable in ("OpenGLES.framework", "CoreMotion.framework", "MetricKit.framework"):
        if unavailable in vision_section:
            fail(f"openQ4-visionOS target must not link unavailable framework {unavailable}")

    # XcodeGen's base preset is gnu++14, which cannot compile the C++17 headers
    # the shell's Objective-C++ includes; both targets follow meson.build.
    cpp_std = re.search(r"'cpp_std=([^']+)'", (REPO_ROOT / "meson.build").read_text(encoding="utf-8"))
    if cpp_std is None:
        fail("meson.build default_options no longer name a cpp_std")
    cxx_standard = f'CLANG_CXX_LANGUAGE_STANDARD: "{cpp_std.group(1)}"'
    # Xcode signs only the nested code its own embed phases copy, so the staging
    # script signs the game module itself whenever the build is signed.
    sign_guard = 'if [ "${CODE_SIGNING_ALLOWED:-NO}" = "YES" ] && [ -n "${EXPANDED_CODE_SIGN_IDENTITY:-}" ]; then'
    sign_call = ('/usr/bin/codesign --force --sign "${EXPANDED_CODE_SIGN_IDENTITY}" --timestamp=none '
                 '"${TARGET_BUILD_DIR}/${FRAMEWORKS_FOLDER_PATH}/game_arm64.dylib"')
    for label, section in (("openQ4", ios_section), ("openQ4-visionOS", vision_section)):
        if cxx_standard not in section:
            fail(f"{label} target must set {cxx_standard}, matching meson.build's cpp_std")
        if sign_guard not in section or sign_call not in section:
            fail(f"{label} target must codesign the staged game_arm64.dylib when the build is signed")


def check_shell_c_bridges() -> None:
    """An Objective-C (.m) file gives every function it declares `extern` C
    linkage, so each one needs a C-linkage definition: an `extern "C"` function
    in engine or shell C++, a C function in another .m file, or a Swift
    @_cdecl. A plain C++ engine function exports only its mangled name, and the
    app then fails to link."""
    declared: dict[str, str] = {}
    for path in sorted(APPLE_DIR.rglob("*.m")):
        for match in SHELL_EXTERN_DECL_RE.finditer(path.read_text(encoding="utf-8")):
            name = match.group(1)
            if not name.startswith(SHELL_EXTERN_C_LIBRARY_PREFIXES):
                declared.setdefault(name, path.relative_to(REPO_ROOT).as_posix())
    if not declared:
        fail("found no extern function declarations in the mobile/apple Objective-C shell")

    objc_sources: list[str] = []
    swift_sources: list[str] = []
    cxx_files: list[tuple[bytes, bool]] = []  # (contents, is a header)
    for path in APPLE_DIR.rglob("*"):
        if path.suffix == ".m":
            objc_sources.append(path.read_text(encoding="utf-8"))
        elif path.suffix == ".swift":
            swift_sources.append(path.read_text(encoding="utf-8"))
        elif path.suffix in (".mm", ".h") and path.is_file():
            cxx_files.append((path.read_bytes(), path.suffix == ".h"))
    for path in (REPO_ROOT / "src").rglob("*"):
        if path.suffix in (".cpp", ".mm", ".h") and path.is_file():
            cxx_files.append((path.read_bytes(), path.suffix == ".h"))

    for name, where in sorted(declared.items()):
        if not has_c_linkage_definition(name, objc_sources, swift_sources, cxx_files):
            fail(f"{where} declares extern {name}() with C linkage, but no extern \"C\" function, Objective-C "
                 f"function or Swift @_cdecl defines it; wrap a C++ engine function in an extern \"C\" "
                 f"OpenQ4_Apple_* bridge in src/sys/macos/macos_sdl3_main.cpp")


def has_c_linkage_definition(
    name: str, objc_sources: list[str], swift_sources: list[str], cxx_files: list[tuple[bytes, bool]]
) -> bool:
    if any(f'@_cdecl("{name}")' in source for source in swift_sources):
        return True
    escaped = re.escape(name)
    signature = escaped + r"[ \t]*\([^;{}]*\)\s*"
    plain_definition = re.compile(
        r"^[ \t]*(?!static\b|extern\b|return\b)[A-Za-z_][\w \t*:]*\b" + signature + r"\{", re.MULTILINE)
    plain_declaration = re.compile(
        r"^[ \t]*(?!static\b|return\b)[A-Za-z_][\w \t*:]*\b" + signature + ";", re.MULTILINE)
    extern_c_definition = re.compile(r'extern[ \t]+"C"[^;{}]*?\b' + signature + r"\{")
    extern_c_declaration = re.compile(r'extern[ \t]+"C"[^;{}]*?\b' + signature + ";")
    if any(plain_definition.search(source) for source in objc_sources):
        return True

    # C++ gives a plain definition C linkage when it sits in an extern "C" { }
    # block or when an extern "C" declaration of the name is in scope.
    needle = name.encode()
    declared_c = False
    defined_plain = False
    for data, is_header in cxx_files:
        if needle not in data:
            continue
        text = data.decode("utf-8", errors="replace")
        if extern_c_definition.search(text):
            return True
        spans = extern_c_block_spans(text)
        if extern_c_declaration.search(text) or any(
                in_spans(spans, match.start()) for match in plain_declaration.finditer(text)):
            declared_c = True
        if not is_header:
            for definition in plain_definition.finditer(text):
                if in_spans(spans, definition.start()):
                    return True
                defined_plain = True
    return declared_c and defined_plain


def extern_c_block_spans(text: str) -> list[tuple[int, int]]:
    """Character spans of the extern "C" { } blocks in C++ text, by brace count."""
    spans: list[tuple[int, int]] = []
    for opener in CXX_EXTERN_C_BLOCK_RE.finditer(text):
        depth = 0
        end = len(text)
        for brace in CXX_BRACE_RE.finditer(text, opener.end() - 1):
            depth += 1 if brace.group() == "{" else -1
            if depth == 0:
                end = brace.start()
                break
        spans.append((opener.end(), end))
    return spans


def in_spans(spans: list[tuple[int, int]], position: int) -> bool:
    return any(start <= position < end for start, end in spans)


# A C hook the engine declares weak for the Apple shell to define.
ENGINE_WEAK_HOOK_RE = re.compile(
    r'extern[ \t]+"C"[ \t]+__attribute__[ \t]*\(\([ \t]*weak[ \t]*\)\)[ \t]+([\w \t*]+?)\b(OpenQ4_(?:Apple|Vision3D)_\w+)'
    r"[ \t]*\(([^;{}()]*)\)[ \t]*;")
# Type words a parameter without a name can end with.
C_TYPE_WORDS = frozenset(("void", "bool", "_Bool", "char", "short", "int", "long", "float", "double",
                          "signed", "unsigned", "const", "volatile"))


def c_type_tokens(text: str) -> tuple[str, ...]:
    return tuple(re.findall(r"\w+|\*", text))


def c_parameter_types(params: str) -> tuple[tuple[str, ...], ...]:
    """Each parameter's type tokens with its name dropped; () and (void) are equal."""
    if params.strip() in ("", "void"):
        return ()
    types = []
    for param in params.split(","):
        tokens = c_type_tokens(param)
        if len(tokens) > 1 and tokens[-1] != "*" and tokens[-1] not in C_TYPE_WORDS:
            tokens = tokens[:-1]
        types.append(tokens)
    return tuple(types)


def format_c_signature(name: str, signature: tuple[tuple[str, ...], tuple[tuple[str, ...], ...]]) -> str:
    def spell(tokens: tuple[str, ...]) -> str:
        return " ".join(tokens).replace(" *", "*")

    ret, params = signature
    return f"{spell(ret)} {name}({', '.join(spell(p) for p in params) or 'void'})"


def check_engine_hook_signatures() -> None:
    """Every weak OpenQ4_Apple_* or OpenQ4_Vision3D_* hook the engine declares
    (extern "C" __attribute__((weak))) is defined by the shell with the same
    return and parameter types. C linkage carries no types and the two sides never share a
    translation unit, so no compiler sees a mismatch: the hook then ignores the
    arguments the engine passes, or reads ones it never did."""
    hooks: dict[str, list[tuple[tuple[tuple[str, ...], tuple[tuple[str, ...], ...]], str]]] = {}
    for path in sorted((REPO_ROOT / "src").rglob("*")):
        if path.suffix not in (".cpp", ".mm", ".h") or not path.is_file():
            continue
        data = path.read_bytes()
        if (b"OpenQ4_Apple_" not in data and b"OpenQ4_Vision3D_" not in data) or b"weak" not in data:
            continue
        for match in ENGINE_WEAK_HOOK_RE.finditer(data.decode("utf-8", errors="replace")):
            signature = (c_type_tokens(match.group(1)), c_parameter_types(match.group(3)))
            hooks.setdefault(match.group(2), []).append((signature, path.relative_to(REPO_ROOT).as_posix()))
    if not hooks:
        fail("found no weak OpenQ4_Apple_* hooks declared in src/")

    shell_sources = [(path.relative_to(REPO_ROOT).as_posix(), path.read_text(encoding="utf-8"))
                     for path in sorted(APPLE_DIR.rglob("*")) if path.suffix in (".h", ".m", ".mm") and path.is_file()]
    for name, declarations in sorted(hooks.items()):
        engine_signature, engine_where = declarations[0]
        prototype_re = re.compile(
            r'^[ \t]*(?!return\b|else\b|static\b)(?:extern[ \t]+"C"[ \t]+)?((?:[\w*]+[ \t*]+)+?)' + re.escape(name)
            + r"[ \t]*\(([^;{}()]*)\)\s*[;{]", re.MULTILINE)
        shell_prototypes = [
            ((c_type_tokens(match.group(1)), c_parameter_types(match.group(2))), where)
            for where, text in shell_sources for match in prototype_re.finditer(text)]
        if not shell_prototypes:
            fail(f"{engine_where} declares the weak hook {name}(), but the mobile/apple shell never defines it")
        for signature, where in declarations[1:] + shell_prototypes:
            if signature != engine_signature:
                fail(f"{where} has {format_c_signature(name, signature)}, but {engine_where} declares the weak hook "
                     f"{format_c_signature(name, engine_signature)}; the two must match")


def check_url_commands_registered() -> None:
    """Every console command the openq4:// handler queues is registered; an
    unknown one only prints "Unknown command"."""
    url_src = (APPLE_DIR / "shell" / "openq4_apple_url.m").read_text(encoding="utf-8")
    queued = set(re.findall(r'URLQueueCommand\("(\w+)', url_src))
    queued.update(re.findall(r'snprintf\(cmd,\s*sizeof\(cmd\),\s*"(\w+)[ "]', url_src))
    if not queued:
        fail("found no console commands queued by mobile/apple/shell/openq4_apple_url.m")
    registered: set[str] = set()
    for path in (REPO_ROOT / "src").rglob("*.cpp"):
        data = path.read_bytes()
        if b"AddCommand" in data:
            registered.update(name.lower() for name in re.findall(
                r'AddCommand\(\s*"(\w+)"', data.decode("utf-8", errors="replace")))
    missing = sorted(name for name in queued if name.lower() not in registered)
    if missing:
        fail(f"mobile/apple/shell/openq4_apple_url.m queues {missing}, which no cmdSystem->AddCommand registers")

    # The Continue App Intent and openq4://continue reach the same command,
    # loadNewestGame, which Session.cpp registers.
    intents_src = (APPLE_DIR / "shell" / "openq4_intents.swift").read_text(encoding="utf-8")
    if 'OpenQ4_Apple_HandleURL("openq4://continue")' not in intents_src:
        fail("mobile/apple/shell/openq4_intents.swift: the Continue intent no longer opens openq4://continue")
    core_src = (REPO_ROOT / "src" / "sys" / "macos" / "AppleMobileCore.h").read_text(encoding="utf-8")
    if 'verb == "continue" && rawArg.empty()' not in core_src:
        fail("src/sys/macos/AppleMobileCore.h no longer parses openq4://continue")
    if not re.search(r'case OPENQ4_APPLE_LINK_CONTINUE:[^}]*?URLQueueCommand\("loadNewestGame"\);', url_src):
        fail("mobile/apple/shell/openq4_apple_url.m: openq4://continue no longer queues loadNewestGame")
    session_src = (REPO_ROOT / "src" / "framework" / "Session.cpp").read_text(encoding="utf-8", errors="replace")
    if 'cmdSystem->AddCommand( "loadNewestGame", LoadNewestGame_f,' not in session_src:
        fail("src/framework/Session.cpp no longer registers loadNewestGame")


def c_function_body(text: str, signature: str, where: str) -> str:
    """The text of a C function from its signature to its closing brace, by brace count."""
    start = text.find(signature)
    if start < 0:
        fail(f"{where} lost {signature}")
    depth = 0
    for brace in CXX_BRACE_RE.finditer(text, start + len(signature) - 1):
        depth += 1 if brace.group() == "{" else -1
        if depth == 0:
            return text[start:brace.start()]
    fail(f"{where} has no closing brace for {signature}")
    return ""


def check_shell_settings() -> None:
    """The settings sheet writes r_screenFraction, an integer percentage from 10
    to 200, and writes engine CVars only when the player changes them there. A
    fraction such as "0.85" reads as 0 and clamps to 10, and a write at launch
    would override the engine's archived values and its iOS defaults."""
    where = "mobile/apple/shell/openq4_apple_settings.m"
    text = (APPLE_DIR / "shell" / "openq4_apple_settings.m").read_text(encoding="utf-8")
    engine_setting = c_function_body(text, "static void ApplyEngineSetting(const char *key) {", where)
    for token in (
        "percent = fminf(fmaxf(percent, 10.0f), 200.0f);",
        'snprintf(buf, sizeof(buf), "%ld", lroundf(percent));',
        'OpenQ4_Apple_SetCvar("r_screenFraction", buf);',
    ):
        if token not in engine_setting:
            fail(f"{where} ApplyEngineSetting must write r_screenFraction as a clamped integer percentage: {token}")
    if re.search(r"%[\d.]*f", engine_setting):
        fail(f"{where} ApplyEngineSetting must not format an engine CVar as a fraction")
    launch = c_function_body(text, "void OpenQ4_Apple_SettingsApply(void) {", where)
    if "OpenQ4_Apple_SetCvar" in launch or "ApplyEngineSetting" in launch:
        fail(f"{where} OpenQ4_Apple_SettingsApply runs at every launch and must not write engine CVars")
    if "con_diagnosticCorner" in text:
        fail(f"{where} has no control for con_diagnosticCorner and must leave the engine's iOS default alone")


def check_visionos_sources() -> None:
    required_files = [
        "openq4_vision_app.swift",
        "openq4_host_view_controller.h",
        "openq4_host_view_controller.m",
        "openq4_immersive.h",
        "openq4_immersive.m",
        "openq4_vision_3d.h",
        "openq4_vision_3d.m",
        "openq4_vision_bridging.h",
    ]
    for rel in required_files:
        path = VISION_DIR / rel
        if not path.is_file():
            fail(f"missing mobile/apple/shell-visionos/{rel}")

    # Enforce source-layout.md filename rule (no OpenQ4* filenames).
    for path in APPLE_DIR.rglob("*"):
        if "OpenQ4" in path.name:
            fail(f"filename violates source-layout.md mixed-case rule (OpenQ4): {path.relative_to(REPO_ROOT)}")

    immersive_src = (VISION_DIR / "openq4_immersive.m").read_text(encoding="utf-8")
    for token in (
        "OpenQ4_VK_StereoPanelSnapshot",
        "render_target_array_index",
        "MTLPrimitiveTopologyClassTriangle",
        "cp_drawable_compute_projection",
        "cp_drawable_get_rasterization_rate_map",
        "generateMipmapsForTexture",
        "powf(1.0f - dim01, 2.2f)",
        "oq4-3d-fidelity.log",
    ):
        if token not in immersive_src:
            fail(f"openq4_immersive.m missing required compositor contract token: {token}")

    app_src = (VISION_DIR / "openq4_vision_app.swift").read_text(encoding="utf-8")
    for token in (
        "CompositorLayerConfiguration",
        ".foveationEnabled",
        ".dedicated",
        ".layered",
        ".immersionStyle(selection: .constant(.mixed), in: .mixed)",
        "setIntendedSpatialExperience",
        "OpenQ4_Apple_HandleURL",
    ):
        if token not in app_src:
            fail(f"openq4_vision_app.swift missing required SwiftUI/Compositor token: {token}")

    v3d_src = (VISION_DIR / "openq4_vision_3d.m").read_text(encoding="utf-8")
    for token in (
        "r_stereoExternalPanel 1",
        "r_stereoExternalPanel 0",
        "OpenQ4_Vision3D_HoldRendererTeardown",
        "OpenQ4_VK_StereoPanelInvalidate",
        "UIWindowSceneGeometryPreferencesVision",
    ):
        if token not in v3d_src:
            fail(f"openq4_vision_3d.m missing required lifecycle token: {token}")


def check_asset_catalogs() -> None:
    manifests = [
        APPLE_DIR / "Assets.xcassets" / "Contents.json",
        APPLE_DIR / "Assets.xcassets" / "AppIcon.appiconset" / "Contents.json",
        APPLE_DIR / "Assets-visionos.xcassets" / "Contents.json",
        APPLE_DIR / "Assets-visionos.xcassets" / "AppIcon.solidimagestack" / "Contents.json",
    ]
    for path in manifests:
        if not path.is_file():
            fail(f"missing asset catalog manifest: {path.relative_to(REPO_ROOT)}")
        try:
            json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            fail(f"invalid JSON in {path.relative_to(REPO_ROOT)}: {exc}")


def main() -> int:
    check_plists()
    check_project_yml()
    check_shell_c_bridges()
    check_engine_hook_signatures()
    check_url_commands_registered()
    check_shell_settings()
    check_visionos_sources()
    check_asset_catalogs()
    print("apple_visionos_contract: ok (plists, project.yml, shell C bridges, URL commands, shell settings, "
          "visionOS shell/compositor, asset catalogs)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
