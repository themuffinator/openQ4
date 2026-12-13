#!/usr/bin/env python3
"""Contract checks for the Apple mobile build: SDL3 patches, cross files, Meson wiring, build driver, and CI workflow."""

from __future__ import annotations

import configparser
import contextlib
import fnmatch
import io
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools" / "build"))

import apple_mobile_cross  # noqa: E402
from wrap_sources import wrap_source  # noqa: E402


EXPECTED_SDL_PATCHES = (
    "0001-ios-softkeyboard-backspace.patch",
    "0002-swiftui-scene-delegate-coexist.patch",
    "0003-visionos-window-geometry-from-the-scene.patch",
    "0004-mfi-rumble-restarts-a-stopped-haptics-engine.patch",
)

# Meson built-in options the build driver may pass with -D; anything else must
# be declared in meson_options.txt, or meson setup stops with an unknown option.
MESON_BUILTIN_OPTIONS = frozenset({
    "b_lto",
    "b_ndebug",
    "buildtype",
    "debug",
    "default_library",
    "optimization",
    "strip",
    "warning_level",
    "werror",
    "wrap_mode",
})


def read(relative_path: str) -> str:
    return (REPO_ROOT / relative_path).read_text(encoding="utf-8")


def wrap_directory(name: str) -> str:
    wrap = configparser.ConfigParser(interpolation=None)
    wrap.read(REPO_ROOT / "subprojects" / f"{name}.wrap", encoding="utf-8")
    return wrap["wrap-file"]["directory"]


def shell_commands(script: str) -> list[str]:
    """The script's lines with backslash continuations joined and comment lines dropped."""
    commands: list[str] = []
    pending = ""
    for line in script.splitlines():
        if line.endswith("\\"):
            pending += line[:-1] + " "
            continue
        command = pending + line
        pending = ""
        if command.strip() and not command.lstrip().startswith("#"):
            commands.append(command)
    return commands


def invocation_args(driver: str, script_name: str, runner: str) -> list[str]:
    """Arguments of the driver's single `runner .../script_name ...` call."""
    calls = [shlex.split(command) for command in shell_commands(driver) if script_name in command]
    assert len(calls) == 1, f"build_apple_mobile.sh should call {script_name} exactly once, found {len(calls)}"
    tokens = calls[0]
    assert len(tokens) >= 2 and tokens[0] == runner and tokens[1].endswith("/" + script_name), (
        f"build_apple_mobile.sh must run {script_name} as `{runner} .../{script_name}`, found {tokens[:2]}"
    )
    return tokens[2:]


def case_labels(script: str) -> set[str]:
    """Options accepted by a bash script's `while [[ $# -gt 0 ]]` parser."""
    loop = script[script.index("while [[ $# -gt 0 ]]; do"):]
    loop = loop[:loop.index("\ndone")]
    labels: set[str] = set()
    for match in re.finditer(r"^\s*([-\w|]+)\)\s*$", loop, re.MULTILINE):
        labels.update(match.group(1).split("|"))
    return labels


def meson_project_options() -> dict[str, tuple[str, list[str]]]:
    """meson_options.txt as name -> (type, combo choices)."""
    options: dict[str, tuple[str, list[str]]] = {}
    for match in re.finditer(r"option\(\s*'([^']+)',\s*type:\s*'([^']+)',(.*?)\n\)", read("meson_options.txt"), re.DOTALL):
        name, kind, rest = match.groups()
        choices = re.search(r"choices:\s*\[([^\]]*)\]", rest)
        options[name] = (kind, re.findall(r"'([^']*)'", choices.group(1)) if choices else [])
    assert options, "meson_options.txt declares no options"
    return options


def check_sdl_apple_patches() -> None:
    patch_dir = REPO_ROOT / "subprojects" / "packagefiles" / "sdl3" / "apple"
    sdl_root = wrap_source("sdl3")
    assert patch_dir.is_dir(), f"Missing SDL3 Apple patch directory: {patch_dir}"
    assert sdl_root.is_dir(), f"Missing vendored SDL3 source directory: {sdl_root}"

    actual = tuple(sorted(p.name for p in patch_dir.glob("*.patch")))
    assert actual == EXPECTED_SDL_PATCHES, f"Expected patches {EXPECTED_SDL_PATCHES}, found {actual}"

    # Check each patch on its own against the pristine wrap tree. Run from the
    # top of the work tree with --directory: from inside the SDL3 tree, git
    # apply resolves patch paths from the top level and silently skips every
    # path outside the current directory, which passes any patch.
    sdl_rel = sdl_root.relative_to(REPO_ROOT).as_posix()
    for name in EXPECTED_SDL_PATCHES:
        patch_path = patch_dir / name
        result = subprocess.run(
            ["git", "apply", "--check", "--verbose", f"--directory={sdl_rel}", str(patch_path)],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0 and "Skipped patch" not in result.stderr, (
            f"SDL3 Apple patch {name} failed --check against {sdl_root}:\n{result.stderr}"
        )

    # Also verify cumulative application in an isolated temp copy so overlapping files
    # (e.g. SDL_uikitviewcontroller.m in patches 0001 and 0003) combine cleanly.
    target_files = [
        "src/video/uikit/SDL_uikitviewcontroller.m",
        "src/video/uikit/SDL_uikitappdelegate.h",
        "src/video/uikit/SDL_uikitappdelegate.m",
        "src/video/uikit/SDL_uikitvideo.h",
        "src/video/uikit/SDL_uikitvideo.m",
        "src/video/uikit/SDL_uikitmodes.h",
        "src/video/uikit/SDL_uikitmodes.m",
        "src/video/uikit/SDL_uikitmetalview.m",
        "src/video/uikit/SDL_uikitwindow.m",
        "src/joystick/apple/SDL_mfijoystick.m",
    ]
    with tempfile.TemporaryDirectory(prefix="openq4-sdl-patch-check-") as tmp:
        tmp_root = pathlib.Path(tmp)
        # A repository of its own, so the copy is the top level even when the
        # temporary directory lies inside another work tree.
        subprocess.run(["git", "init", "-q"], cwd=tmp_root, check=True)
        for rel in target_files:
            dst = tmp_root / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(sdl_root / rel, dst)
        for name in EXPECTED_SDL_PATCHES:
            patch_path = patch_dir / name
            result = subprocess.run(
                ["git", "apply", "--verbose", str(patch_path)],
                cwd=tmp_root,
                capture_output=True,
                text=True,
            )
            assert result.returncode == 0 and "Skipped patch" not in result.stderr, (
                f"Cumulative SDL3 patch application failed at {name}:\n{result.stderr}"
            )

    # Verify patch 0004 keeps nil-queue safety checks in cleanup and setIntensity.
    rumble_patch = (patch_dir / "0004-mfi-rumble-restarts-a-stopped-haptics-engine.patch").read_text(encoding="utf-8")
    assert rumble_patch.count("if (_queue == nil)") >= 2, (
        "Patch 0004 must guard nil _queue in both cleanup and setIntensity"
    )


def check_cross_file_generator() -> None:
    expected_lanes = {
        "iphoneos-arm64": ("iphoneos", "16.0", "arm64-apple-ios16.0", False, False),
        "iphonesimulator-arm64": ("iphonesimulator", "16.0", "arm64-apple-ios16.0-simulator", True, False),
        "xros-arm64": ("xros", "2.5", "arm64-apple-xros2.5", False, True),
        "xrsimulator-arm64": ("xrsimulator", "2.5", "arm64-apple-xros2.5-simulator", True, True),
    }
    assert set(apple_mobile_cross.APPLE_MOBILE_LANES) == set(expected_lanes)

    for lane, (sdk, min_ver, triple, is_sim, is_vision) in expected_lanes.items():
        text = apple_mobile_cross.generate(
            lane_name=lane,
            sdk_root=f"/Applications/Xcode.app/SDKs/{sdk}.sdk",
            toolchain_bin=pathlib.Path("/Applications/Xcode.app/Toolchains/usr/bin"),
        )
        assert "system = 'darwin'" in text
        assert "cpu_family = 'aarch64'" in text
        assert "cpu = 'arm64'" in text
        assert f"apple_mobile_lane = '{lane}'" in text
        assert f"apple_sdk = '{sdk}'" in text
        assert f"apple_min_version = '{min_ver}'" in text
        assert f"apple_is_simulator = {'true' if is_sim else 'false'}" in text
        assert f"apple_is_visionos = {'true' if is_vision else 'false'}" in text
        assert triple in text
        assert "'-stdlib=libc++'" in text
        assert "'-fobjc-arc'" in text

    # Reject unknown lane and control characters cleanly.
    for bad_lane in ("", "macos-arm64", "tvos-arm64"):
        try:
            apple_mobile_cross.generate(bad_lane, sdk_root="/sdk", toolchain_bin=pathlib.Path("/bin"))
        except ValueError:
            pass
        else:
            raise AssertionError(f"Expected ValueError for unsupported lane '{bad_lane}'")

    try:
        apple_mobile_cross.meson_string("bad\nvalue")
    except ValueError:
        pass
    else:
        raise AssertionError("Expected ValueError for newline in meson_string")


def check_deps_script_and_meson() -> None:
    deps_script = read("tools/build/prepare_apple_mobile_deps.sh")
    for token in (
        'SDL3_VERSION="3.4.18"',
        'OPENAL_SOFT_VERSION="1.25.2"',
        'MOLTENVK_VERSION="v1.4.1"',
        'MOLTENVK_TAR_NAME="MoltenVK-all.tar"',
        "--fuzz=0",
        "iphoneos-arm64",
        "iphonesimulator-arm64",
        "xros-arm64",
        "xrsimulator-arm64",
        "--verify-only",
    ):
        assert token in deps_script, f"prepare_apple_mobile_deps.sh missing expected token: {token}"
    assert "privateapi.tar" not in deps_script or "forbidden" in deps_script.lower()

    # The SDL3 tree is the wrap source, provisioned before the copy so a fresh
    # checkout (every CI runner) builds the tree Meson would, diff_files included.
    sdl3_directory = wrap_directory("sdl3")
    sdl3_version = re.search(r'^SDL3_VERSION="([^"]+)"$', deps_script, re.MULTILINE)
    assert sdl3_version and f"SDL3-{sdl3_version.group(1)}" == sdl3_directory, (
        f"prepare_apple_mobile_deps.sh SDL3_VERSION must match subprojects/sdl3.wrap directory {sdl3_directory}"
    )
    provision = deps_script.find('from wrap_sources import wrap_source; wrap_source("sdl3")')
    assert 0 <= provision < deps_script.index('cp -R "${SDL3_SOURCE_DIR}"'), (
        "prepare_apple_mobile_deps.sh must provision the SDL3 wrap source before copying it"
    )
    # Default prefix is where build_apple_mobile.sh and mobile/apple/project.yml look.
    assert 'output_root="${PROJECT_ROOT}/.tmp/apple-deps/${lane}"' in deps_script, (
        "prepare_apple_mobile_deps.sh default --output-root must be <repo>/.tmp/apple-deps/<lane>"
    )
    # The mktemp work directory lives in <repo>/.tmp even when both roots are elsewhere.
    make_tmp = deps_script.find('mkdir -p "${PROJECT_ROOT}/.tmp"')
    assert 0 <= make_tmp < deps_script.index('mktemp -d "${PROJECT_ROOT}/.tmp/'), (
        "prepare_apple_mobile_deps.sh must create <repo>/.tmp before mktemp uses it"
    )
    # The statically linked MoltenVK archive is pinned and verified on every run.
    assert re.search(r'^MOLTENVK_TAR_SHA256="[0-9a-f]{64}"$', deps_script, re.MULTILINE), (
        "prepare_apple_mobile_deps.sh must pin MOLTENVK_TAR_SHA256 to a 64-character lowercase hex digest"
    )
    assert re.search(r'^\[\[ "\$\{actual_mvk_sha\}" == "\$\{MOLTENVK_TAR_SHA256\}" \]\] \|\|$', deps_script, re.MULTILINE), (
        "prepare_apple_mobile_deps.sh must verify the MoltenVK tar unconditionally"
    )

    meson_options = read("meson_options.txt")
    for opt in ("'static_renderer_vk'", "'apple_mobile_lane'", "'apple_deps_root'"):
        assert opt in meson_options, f"meson_options.txt missing option {opt}"

    meson_build = read("meson.build")
    for token in (
        "apple_mobile_lane = get_option('apple_mobile_lane')",
        "apple_deps_root = get_option('apple_deps_root').strip()",
        "OPENQ4_APPLE_MOBILE=1",
        "OPENQ4_SWIFT_MAIN=1",
        "OPENQ4_VISIONOS_3D=1",
        "OPENQ4_RENDERER_MODULE_STATIC",
    ):
        assert token in meson_build, f"meson.build missing expected Apple mobile wiring: {token}"

    # Meson rejects += on an unassigned name, and a later assignment would drop
    # the Apple defines, so the Objective-C++ list is assigned first.
    objcpp_assign = meson_build.find("engine_objcpp_args = shared_objcpp_args")
    objcpp_append = meson_build.find("engine_objcpp_args +=")
    assert 0 <= objcpp_assign < objcpp_append, (
        "meson.build must assign engine_objcpp_args before the Apple mobile block appends to it"
    )

    # Apple mobile lanes report host darwin; no dedicated-server branch may take them.
    assert "elif host_system == 'darwin' and not is_apple_mobile" in meson_build
    assert "elif host_system != 'android' and not is_apple_mobile" in meson_build, (
        "the generic dedicated-server branch must exclude Apple mobile lanes"
    )

    # GLEW comes from the bundled subproject, never a host pkg-config or CMake package.
    glew_selection = meson_build[meson_build.index("glew_dep = disabler()"):meson_build.index("stb_vorbis_dep = subproject(")]
    host_glew = re.search(r"(?<!declare_)dependency\(\s*'glew'", glew_selection)
    apple_glew = glew_selection.find("elif is_apple_mobile")
    assert host_glew and 0 <= apple_glew < host_glew.start(), (
        "meson.build must route Apple mobile GLEW before the host dependency('glew') lookup"
    )
    assert "subproject('glew'" in glew_selection[apple_glew:host_glew.start()]

    # Xcode force-loads libopenq4.a with the SDK's libz, so the archive carries
    # zlib-ng's zng_* code; zlib-ng installs its archive, which Meson does not fold in.
    zlib_link_whole = "apple_mobile_link_whole = client_link_whole + [subproject('zlib-ng').get_variable('zlib_ng')]"
    assert zlib_link_whole in meson_build, "meson.build must link zlib-ng whole into the Apple mobile libopenq4.a"
    archive = re.search(r"static_library\(\s*'openq4',(.*?)\n\s*\)", meson_build, re.DOTALL)
    assert archive and "link_whole: apple_mobile_link_whole," in archive.group(1), (
        "the Apple mobile static_library('openq4') must use apple_mobile_link_whole"
    )
    zlib_meson = (wrap_source("zlib-ng") / "meson.build").read_text(encoding="utf-8")
    assert re.search(r"^zlib_ng = library\(", zlib_meson, re.MULTILINE), (
        "subprojects/zlib-ng no longer defines the zlib_ng library target that meson.build bundles"
    )


def check_build_driver() -> None:
    driver = read("tools/build/build_apple_mobile.sh")

    lane_block = driver[driver.index('case "${LANE}" in'):]
    lane_block = lane_block[:lane_block.index("\nesac")]
    driver_lanes = set(re.findall(r"^\s*([a-z0-9-]+)\)\s*$", lane_block, re.MULTILINE))
    assert driver_lanes == set(apple_mobile_cross.APPLE_MOBILE_LANES), (
        f"build_apple_mobile.sh lanes {sorted(driver_lanes)} differ from apple_mobile_cross.py"
    )

    # Step 1: the prepare script is stored without the executable bit, so it
    # runs through bash, and only with options its parser accepts.
    prepare_args = invocation_args(driver, "prepare_apple_mobile_deps.sh", "bash")
    accepted = case_labels(read("tools/build/prepare_apple_mobile_deps.sh"))
    passed = [arg for arg in prepare_args if arg.startswith("-")]
    unknown = [arg for arg in passed if arg not in accepted]
    assert not unknown, f"build_apple_mobile.sh passes {unknown} to prepare_apple_mobile_deps.sh, which accepts {sorted(accepted)}"
    assert "--lane" in passed and "--output-root" in passed
    assert 'DEPS_ROOT="${REPO_ROOT}/.tmp/apple-deps/${LANE}"' in driver
    assert "/.tmp/apple-deps/$(OPENQ4_APPLE_LANE)/lib" in read("mobile/apple/project.yml"), (
        "mobile/apple/project.yml must search the prefix build_apple_mobile.sh prepares"
    )

    # Step 2: the cross-file call must satisfy the generator's own parser.
    cross_args = invocation_args(driver, "apple_mobile_cross.py", "python3")
    argv = [next(iter(sorted(driver_lanes))) if arg == "${LANE}" else arg for arg in cross_args]
    errors = io.StringIO()
    try:
        with contextlib.redirect_stderr(errors):
            apple_mobile_cross.build_parser().parse_args(argv)
    except SystemExit as exc:
        raise AssertionError(
            f"build_apple_mobile.sh calls apple_mobile_cross.py with arguments it rejects: {cross_args}\n{errors.getvalue()}"
        ) from exc

    # Step 3: every -D is a known option with a value of its type.
    options = meson_project_options()
    meson_args = driver[driver.index("MESON_ARGS=("):]
    meson_args = meson_args[len("MESON_ARGS=("):meson_args.index("\n)")]
    for token in shlex.split(meson_args, comments=True):
        if not token.startswith("-D"):
            continue
        name, separator, value = token[2:].partition("=")
        assert separator, f"build_apple_mobile.sh passes {token} without a value"
        if name in MESON_BUILTIN_OPTIONS:
            continue
        assert name in options, (
            f"build_apple_mobile.sh passes -D{name}, which meson_options.txt does not declare"
            " (a Meson built-in option belongs in MESON_BUILTIN_OPTIONS)"
        )
        kind, choices = options[name]
        if name == "apple_mobile_lane":
            assert driver_lanes <= set(choices), f"apple_mobile_lane choices {choices} miss a driver lane"
        if "${" in value:
            continue
        valid = {"boolean": ("true", "false"), "feature": ("enabled", "disabled", "auto"), "combo": tuple(choices)}.get(kind)
        assert valid is None or value in valid, f"build_apple_mobile.sh passes -D{name}={value}; {kind} option accepts {valid}"


def check_workflow() -> None:
    workflow = read(".github/workflows/apple-mobile-build.yml")
    contracts = workflow[workflow.index("\n  contracts:"):workflow.index("\n  build-apple-mobile:")]
    meson_install = contracts.find("pip install meson")
    assert 0 <= meson_install < contracts.index("tools/tests/apple_mobile_build_contract.py"), (
        "the contracts job must install Meson before the wrap-sourced contract checks"
    )

    # A pull request that changes a script the Xcode lanes run, or the pack
    # table their bundle check reads, starts the lanes.
    lane_scripts = set(re.findall(r'"\$\{REPO_ROOT\}/(tools/build/[\w.]+)"', read("tools/build/build_apple_mobile.sh")))
    assert "tools/build/verify_apple_bundle.py" in lane_scripts, (
        "build_apple_mobile.sh no longer runs its helpers as \"${REPO_ROOT}/tools/build/<script>\""
    )
    pull_request = workflow[workflow.index("\n  pull_request:\n"):workflow.index("\npermissions:")]
    trigger_paths = re.findall(r'^      - "([^"]+)"$', pull_request, re.MULTILINE)
    lane_inputs = lane_scripts | {"tools/build/build_apple_mobile.sh", "tools/build/content_packs.json"}
    missing = sorted(path for path in lane_inputs if not any(fnmatch.fnmatchcase(path, glob) for glob in trigger_paths))
    assert not missing, f"apple-mobile-build.yml pull_request paths miss Xcode lane inputs {missing}"

    build = workflow[workflow.index("\n  build-apple-mobile:"):]
    step = build[build.index("name: Build and verify unsigned Apple mobile bundle"):]
    next_step = step.find("\n      - name:")
    if next_step != -1:
        step = step[:next_step]
    script = step[step.index("run: |"):]
    assert "${{" not in script, "workflow inputs must reach the Apple build script through env, not its text"
    # macOS runs bash 3.2, which treats an empty "${array[@]}" as unbound under set -u.
    safe_extra = '${EXTRA_ARGS[@]+"${EXTRA_ARGS[@]}"}'
    assert safe_extra in script and '"${EXTRA_ARGS[@]}"' not in script.replace(safe_extra, ""), (
        "the Apple build step must expand EXTRA_ARGS in the bash 3.2-safe form"
    )


def main() -> int:
    check_sdl_apple_patches()
    check_cross_file_generator()
    check_deps_script_and_meson()
    check_build_driver()
    check_workflow()
    print("apple_mobile_build_contract: PASS (4 SDL3 patches, 4 cross lanes, deps script, Meson wiring, build driver, CI workflow)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
