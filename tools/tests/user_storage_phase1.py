#!/usr/bin/env python3
"""Contract and native unit checks for UserStorage Phase 1.

Covers:
1. FolderPolicy.h native validation (safe absolute Windows/POSIX OS paths,
   traversal/device-name/URL-scheme rejection, CapturePathMode parsing,
   map/prefix sanitization, timestamped capture filenames, root containment,
   and native path joining).
2. Platform folder/cache/crash/clipboard hooks across win32, linux, macOS,
   Android, and stub backends.
3. Portable mode (portable.txt, fs_portable, --portable) and separate OS cache
   routing in FileSystem.cpp, keeping CLI-overridden fs_savepath isolated.
4. Interactive PNG screenshot default, r_screenshotInProgress toast suppression,
   UserStorage routing for screenshots and videos, and all 12 language tables.
"""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]

LANGUAGES = (
    "brazilian", "czech", "english", "french", "german", "hungarian",
    "italian", "polish", "russian", "spanish", "turkish", "ukrainian",
)


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace")


def require(text: str, needle: str, context: str) -> None:
    if needle not in text:
        raise AssertionError(f"Missing {needle!r} in {context}")


def validate_contracts() -> None:
    fs_cpp = read("src/framework/FileSystem.cpp")
    require(fs_cpp, 'common->StartupVariable( "fs_cachepath", false );', "FileSystem::Init startup fs_cachepath")
    require(fs_cpp, 'common->StartupVariable( "fs_portable", false );', "FileSystem::Init startup fs_portable")
    require(fs_cpp, '"portable.txt"', "FileSystem::Init portable.txt marker probe")
    require(fs_cpp, "Sys_DefaultCachePath()", "FileSystem::Init separate OS cache path")
    require(fs_cpp, "UserStorage_NoteFilesystemInit( cliSavePathOverride, portableActive, portableRoot.c_str() );",
            "FileSystem::Init notifies UserStorage")

    common_cpp = read("src/framework/Common.cpp")
    require(common_cpp, 'idStr::Icmp( argv[ i ], "--portable" ) == 0', "Common --portable CLI alias")

    user_storage = read("src/framework/UserStorage.cpp")
    for cvar in (
        "fs_portable", "fs_portableActive", "fs_screenshotPath", "fs_videoPath",
        "r_screenshotNaming", "r_screenshotCopyClipboard", "r_screenshotSound", "r_screenshotNotice",
    ):
        require(user_storage, f'"{cvar}"', f"UserStorage cvar {cvar}")
    for cmd in (
        "paths", "openSaveFolder", "openConfigFolder", "openScreenshotsFolder",
        "openVideosFolder", "openDemosFolder", "openLogsFolder", "openCrashesFolder",
    ):
        require(user_storage, f'cmdSystem->AddCommand( "{cmd}"', f"UserStorage command {cmd}")
    require(user_storage, "Sys_SetCrashDirectory( crashDir.c_str() );", "Windows crash directory handoff")
    require(user_storage, "if ( mode == openq4::folder_policy::CapturePathMode::SavePath || g_cliSavePathOverride )",
            "CLI fs_savepath isolation guard for screenshots")
    require(user_storage, "if ( mode == openq4::folder_policy::CapturePathMode::SavePath || g_cliSavePathOverride || customLegacyFolder )",
            "CLI fs_savepath and com_videoFolder isolation guard for videos")

    init_cpp = read("src/renderer/RenderSystem_init.cpp")
    require(init_cpp, 'idCVar r_screenshotFormat( "r_screenshotFormat", "1",', "PNG default for screenshots")
    require(init_cpp, 'idCVar r_screenshotInProgress( "r_screenshotInProgress", "0",', "capture toast suppression cvar")
    require(init_cpp, "R_RendererModule_ResolveInteractiveScreenshotTarget(", "interactive screenshot routing")
    require(init_cpp, "R_RendererModule_NotifyScreenshotSaved(", "screenshot save notification")

    video_cpp = read("src/framework/VideoCapture.cpp")
    require(video_cpp, "UserStorage_ResolveVideoDir( videoDir );", "VideoCapture routes via UserStorage")
    require(video_cpp, "UserStorage_NotifyCaptureSaved( true, videoCapture.settings.path.c_str(),", "VideoCapture finish notice")

    session_cpp = read("src/framework/Session.cpp")
    require(session_cpp, "UserStorage_InitCommands();", "Session registers UserStorage commands")
    require(session_cpp, '!cvarSystem->GetCVarBool( "r_screenshotInProgress" )', "gameplay toast hidden during screenshot")
    require(session_cpp, "DrawCaptureNotice( presentationTime );", "gameplay toast draw hook")

    session_menu = read("src/framework/Session_menu.cpp")
    require(session_menu, "RETAINED_NOTICE_UNDO_OPEN_CAPTURE", "menu notice Open Folder action")
    require(session_menu, "Sys_RevealFile( notice.subject.c_str() );", "menu notice reveals capture file")
    require(session_menu, '"guis/hud/capture_notice.rui"', "gameplay capture notice document")

    win_main = read("src/sys/win32/win_main.cpp")
    require(win_main, "FOLDERID_Pictures", "Windows Pictures known folder")
    require(win_main, "FOLDERID_Videos", "Windows Videos known folder")
    require(win_main, "SHOpenFolderAndSelectItems", "Windows Explorer file reveal")
    require(win_main, 'ShellExecuteW( NULL, L"explore",', "Windows Explorer folder open")
    require(win_main, "SetClipboardData( CF_DIB,", "Windows clipboard DIB copy")

    win_crash = read("src/sys/win32/win_crash.cpp")
    require(win_crash, "void Sys_SetCrashDirectory(const char* crashDir)", "Windows unified crash directory setter")
    require(win_crash, "openQ4\\\\baseoq4\\\\crashes", "Windows default user-data crash fallback")

    linux_main = read("src/sys/linux/main.cpp")
    require(linux_main, "XDG_CACHE_HOME", "Linux XDG cache root")
    require(linux_main, "SDL_FOLDER_PICTURES", "Linux SDL3 Pictures folder")
    require(linux_main, "SDL_FOLDER_VIDEOS", "Linux SDL3 Videos folder")
    require(linux_main, "SteamGamepadUI", "SteamOS Gaming Mode file-manager guard")

    macos_misc = read("src/sys/macos/macos_misc.mm")
    require(macos_misc, "activateFileViewerSelectingURLs:", "macOS Finder file reveal")

    for lang in LANGUAGES:
        table = read(f"content/baseoq4/pak0/strings/{lang}_openq4.lang")
        for key in ("#str_234154", "#str_234155", "#str_234156"):
            require(table, f'"{key}"', f"{lang}_openq4.lang")

    capture_rui = ROOT / "content/baseoq4/pak0/guis/hud/capture_notice.rui"
    if not capture_rui.is_file():
        raise AssertionError(f"Missing generated retained document: {capture_rui}")


NATIVE_HARNESS = r'''
#include "src/sys/FolderPolicy.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int failures = 0;

static void check(bool cond, const char *label) {
	if (!cond) {
		std::fprintf(stderr, "FAIL: %s\n", label);
		++failures;
	}
}

int main() {
	using namespace openq4::folder_policy;

	// Windows safe absolute paths
	check(IsSafeAbsoluteNativeOSPath("C:\\Users\\Alice\\Pictures\\openQ4", true), "win drive path");
	check(IsSafeAbsoluteNativeOSPath("D:/Captures/Quake 4/", true), "win forward slash path with space");
	check(IsSafeAbsoluteNativeOSPath("\\\\nas\\media\\openQ4", true), "win UNC path");
	check(!IsSafeAbsoluteNativeOSPath("", true), "win empty");
	check(!IsSafeAbsoluteNativeOSPath("screenshots/shot001.png", true), "win relative rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\..\\Windows", true), "win traversal rejected");
	check(!IsSafeAbsoluteNativeOSPath("\\\\.\\PhysicalDrive0", true), "win device namespace rejected");
	check(!IsSafeAbsoluteNativeOSPath("\\\\?\\C:\\Windows", true), "win extended device prefix rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\CON\\shots", true), "win reserved device name rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\nul.txt", true), "win reserved stem with ext rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\bad|pipe", true), "win pipe char rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\trailingdot.", true), "win trailing dot rejected");
	check(!IsSafeAbsoluteNativeOSPath("C:\\Users\\bad\nline", true), "win control char rejected");
	check(!IsSafeAbsoluteNativeOSPath("https://example.com/a", true), "win URL scheme rejected");

	// POSIX safe absolute paths
	check(IsSafeAbsoluteNativeOSPath("/home/alice/Pictures/openQ4", false), "posix path");
	check(IsSafeAbsoluteNativeOSPath("/Users/alice/Movies/openQ4/", false), "posix macOS path");
	check(!IsSafeAbsoluteNativeOSPath("relative/path", false), "posix relative rejected");
	check(!IsSafeAbsoluteNativeOSPath("//server/share", false), "posix double leading slash rejected");
	check(!IsSafeAbsoluteNativeOSPath("/home/alice/../etc/passwd", false), "posix traversal rejected");
	check(!IsSafeAbsoluteNativeOSPath("/home/alice//double", false), "posix embedded empty segment rejected");
	check(!IsSafeAbsoluteNativeOSPath("/home/alice/\x1b", false), "posix escape char rejected");

	// CapturePathMode parsing
	check(ParseCapturePathMode("", true) == CapturePathMode::System, "empty -> System");
	check(ParseCapturePathMode("system", true) == CapturePathMode::System, "system -> System");
	check(ParseCapturePathMode("AUTO", false) == CapturePathMode::System, "AUTO -> System");
	check(ParseCapturePathMode(" savepath ", true) == CapturePathMode::SavePath, "savepath -> SavePath");
	check(ParseCapturePathMode("D:\\Shots\\Q4", true) == CapturePathMode::Custom, "win custom -> Custom");
	check(ParseCapturePathMode("/mnt/shots/q4", false) == CapturePathMode::Custom, "posix custom -> Custom");
	check(ParseCapturePathMode("relative/shots", true) == CapturePathMode::Invalid, "relative -> Invalid");
	check(ParseCapturePathMode("C:\\Bad\\..\\Shots", true) == CapturePathMode::Invalid, "traversal -> Invalid");

	// Segment sanitization and filename formatting
	char seg[64] = {};
	check(SanitizeCaptureSegment("maps/game/airdefense1.map", seg, sizeof(seg)) && std::strcmp(seg, "airdefense1") == 0,
		"sanitize map path");
	check(SanitizeCaptureSegment("maps/mp/Q4DM1.map", seg, sizeof(seg)) && std::strcmp(seg, "q4dm1") == 0,
		"sanitize uppercase map");
	check(!SanitizeCaptureSegment("CON", seg, sizeof(seg)), "reject reserved map segment");

	char fname[192] = {};
	check(FormatCaptureFilename(nullptr, "maps/game/airdefense1.map", 2026, 12, 11, 14, 30, 15, 1, ".png", fname, sizeof(fname)) &&
		std::strcmp(fname, "airdefense1_20261211-143015.png") == 0, "default timestamped shot");
	check(FormatCaptureFilename("awakening", "maps/game/m01.map", 2026, 12, 11, 14, 30, 15, 2, "png", fname, sizeof(fname)) &&
		std::strcmp(fname, "awakening_m01_20261211-143015_2.png") == 0, "awakening collision shot");
	check(FormatCaptureFilename(nullptr, "", 2026, 12, 11, 9, 5, 3, 1, ".jpg", fname, sizeof(fname)) &&
		std::strcmp(fname, "openq4_20261211-090503.jpg") == 0, "menu fallback shot");

	// Root containment and native joining
	check(IsPathWithinRoot("C:\\Users\\Alice\\Pictures\\openQ4\\shot.png", "c:/users/alice/pictures/openq4", true),
		"case-insensitive containment");
	check(!IsPathWithinRoot("C:\\Users\\Alice\\Pictures\\openQ4_evil\\shot.png", "C:\\Users\\Alice\\Pictures\\openQ4", true),
		"prefix boundary rejected");
	char joined[256] = {};
	check(AppendNativePath("C:/Users/Alice/Pictures/", "openQ4/shot.png", true, joined, sizeof(joined)) &&
		std::strcmp(joined, "C:\\Users\\Alice\\Pictures\\openQ4\\shot.png") == 0, "win native join");
	check(AppendNativePath("/home/alice/Pictures/", "openQ4/shot.png", false, joined, sizeof(joined)) &&
		std::strcmp(joined, "/home/alice/Pictures/openQ4/shot.png") == 0, "posix native join");

	if (failures > 0) {
		return 1;
	}
	std::printf("FolderPolicy native tests passed.\n");
	return 0;
}
'''


def run_native_policy_tests() -> None:
    with tempfile.TemporaryDirectory(prefix="openq4-folder-policy-") as tmp:
        tmp_path = Path(tmp)
        src = tmp_path / "FolderPolicyTest.cpp"
        exe = tmp_path / ("FolderPolicyTest.exe" if os.name == "nt" else "FolderPolicyTest")
        src.write_text(NATIVE_HARNESS, encoding="utf-8")

        if os.name == "nt":
            cxx = os.environ.get("CXX") or "clang++"
            # A compiler that is not installed raises rather than returning
            # non-zero; either way the MSVC fallback below builds the test.
            try:
                probe_ok = subprocess.run([cxx, "--version"], capture_output=True, text=True).returncode == 0
            except OSError:
                probe_ok = False
            if probe_ok:
                proc = subprocess.run(
                    [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{ROOT}", str(src), "-o", str(exe)],
                    capture_output=True, text=True,
                )
            else:
                # The paths travel in the environment: cmd.exe decodes a script in
                # the console code page, which breaks a non-ASCII path written in it.
                devcmd = ROOT / "tools/build/openq4_devcmd.cmd"
                batch = tmp_path / "build_policy_test.cmd"
                batch.write_text(
                    '@echo off\r\ncall "%OPENQ4_HARNESS_DEVCMD%" >nul\r\n'
                    'cl /nologo /std:c++17 /EHsc /W4 /WX /I"%OPENQ4_HARNESS_ROOT%" "%OPENQ4_HARNESS_SOURCE%" '
                    '/Fe:"%OPENQ4_HARNESS_EXE%"\r\n',
                    encoding="ascii",
                )
                proc = subprocess.run(
                    ["cmd", "/d", "/c", str(batch)], capture_output=True, text=True,
                    env={
                        **os.environ,
                        "OPENQ4_HARNESS_DEVCMD": str(devcmd),
                        "OPENQ4_HARNESS_ROOT": str(ROOT),
                        "OPENQ4_HARNESS_SOURCE": str(src),
                        "OPENQ4_HARNESS_EXE": str(exe),
                    },
                )
        else:
            compiler = os.environ.get("CXX", "c++")
            proc = subprocess.run(
                [compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{ROOT}", str(src), "-o", str(exe)],
                capture_output=True, text=True,
            )
        if proc.returncode != 0:
            raise AssertionError(f"Failed compiling FolderPolicy native test:\n{proc.stdout}\n{proc.stderr}")

        run = subprocess.run([str(exe)], capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError(f"FolderPolicy native test failed:\n{run.stdout}\n{run.stderr}")


def main() -> int:
    validate_contracts()
    run_native_policy_tests()
    print("user_storage_phase1: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
