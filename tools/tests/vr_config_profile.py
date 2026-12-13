#!/usr/bin/env python3
"""Contract and compiled native C++20 unit tests for Phase 3 VR vs. flatscreen
sparse configuration profile separation (openQ4_vr.cfg).

Verifies:
  1. Every PerformancePresetTarget() CVar is covered by kVRScopedCVars.
  2. Shared identity/language/storage/network/vr_* CVars are NEVER VR-scoped.
  3. JOY1..JOY32 key filtering accepts only joystick keys and rejects desktop keys.
  4. ParseVRConfigText strictly accepts VR-scoped set/seta and JOY* bind/unbind,
     applies last-occurrence-wins semantics, and rejects arbitrary commands and
     non-VR-scoped CVars (zero command injection or shared-config hijack).
  5. PeekSettingFromConfigText resolves openQ4_vr.cfg overrides before
     openQ4Config.cfg during early renderer boot.
  6. Engine wiring, UI builders, adapter allowlists, and all 12 localized
     language tables (#str_234240..#str_234252) match the Phase 3 contract.
"""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
LANGS = (
    "brazilian", "czech", "english", "french", "german", "hungarian",
    "italian", "polish", "russian", "spanish", "turkish", "ukrainian",
)


def read_text(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


NATIVE_TEST_CPP = r'''
#include "src/framework/VRConfigProfilePolicy.h"
#include "src/framework/PerformancePreset.h"
#include <cstdio>
#include <cstdlib>
#include <string>

static int g_failures = 0;

static void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

int main() {
    using namespace openq4::vr_profile;

    // 1. Every PerformancePreset target MUST be VR-scoped so picking a VR preset
    //    never clobbers flatscreen graphics settings.
    const auto& presetTargets = openq4::PerformancePresetTargets();
    for (const char* name : presetTargets) {
        if (!IsVRScopedCVar(name)) {
            std::fprintf(stderr, "FAIL: PerformancePreset target missing from kVRScopedCVars: %s\n", name);
            ++g_failures;
        }
    }

    // 2. Key VR-scoped renderer, audio, and comfort settings MUST be included.
    for (const char* expected : {
        "r_renderApi", "r_renderDevice", "r_renderer", "r_rayTracing",
        "r_ssao", "r_ssaoMethod", "r_bloom", "r_hdrToneMap", "r_hdrOutput",
        "r_temporalAA", "r_multiSamples", "r_crt", "r_stereo3D",
        "s_deviceName", "s_openALHRTF",
        "g_screenShake", "ui_cinematicShake", "g_viewKick", "g_weaponMuzzleKick",
        "ui_autoSwitch", "ui_autoReload", "in_toggleCrouch", "in_alwaysRun",
        "g_crosshairCustom", "ui_hudLayout", "ui_hudScale", "ui_hudOpacity"
    }) {
        Expect(IsVRScopedCVar(expected), expected);
    }

    // 3. Shared settings and vr_* CVars MUST NEVER be VR-scoped.
    for (const char* shared : {
        "vr_enable", "vr_separateConfig", "vr_offerAnswered", "vr_setupDone",
        "vr_aimMode", "vr_turnMode", "vr_hrtf", "vr_hudMode",
        "sys_lang", "ui_name", "ui_clan", "ui_subtitles", "ui_retained",
        "fs_savepath", "fs_screenshotPath", "fs_videoPath",
        "r_screenshotFormat", "r_screenshotNaming", "com_videoFormat",
        "net_clientMaxRate", "si_pure", "si_gameType", "g_mpDefaultModel"
    }) {
        if (IsVRScopedCVar(shared)) {
            std::fprintf(stderr, "FAIL: shared CVar must not be VR-scoped: %s\n", shared);
            ++g_failures;
        }
    }

    // 4. First-time VR comfort defaults must all be VR-scoped.
    for (const auto& def : kFirstTimeVRDefaults) {
        Expect(IsVRScopedCVar(def.name), "first-time VR default must be VR-scoped");
    }

    // 5. JOY1..JOY32 key scoping.
    Expect(IsVRScopedKeyName("JOY1"), "JOY1 accepted");
    Expect(IsVRScopedKeyName("joy32"), "joy32 case-insensitive accepted");
    Expect(IsVRScopedKeyName("Joy15"), "Joy15 accepted");
    Expect(!IsVRScopedKeyName("JOY0"), "JOY0 rejected");
    Expect(!IsVRScopedKeyName("JOY01"), "JOY01 leading zero rejected");
    Expect(!IsVRScopedKeyName("JOY33"), "JOY33 rejected");
    Expect(!IsVRScopedKeyName("MOUSE1"), "MOUSE1 rejected");
    Expect(!IsVRScopedKeyName("w"), "keyboard w rejected");
    Expect(!IsVRScopedKeyName("ESCAPE"), "ESCAPE rejected");

    // 6. Safe openQ4_vr.cfg parser: accepts VR-scoped seta/set + JOY* bind/unbind,
    //    applies last-wins semantics, rejects non-scoped CVars and arbitrary commands.
    const char* sample =
        "// comment header\n"
        "seta r_bloom \"0\"\n"
        "seta r_bloom \"1\" // trailing comment\n"
        "set g_screenShake 0\n"
        "seta s_deviceName \"OpenAL Soft on Valve Index\"\n"
        "seta ui_name \"HijackAttempt\"\n"
        "seta vr_enable \"0\"\n"
        "seta sys_lang \"german\"\n"
        "bind \"JOY1\" \"_attack\"\n"
        "bind \"JOY2\" \"_jump\"\n"
        "unbind \"JOY2\"\n"
        "bind \"w\" \"quit\"\n"
        "unbindall\n"
        "exec evil.cfg\n"
        "quit\n"
        "seta r_crt \"unterminated\n";

    const ParsedVRConfig parsed = ParseVRConfigText(sample);
    Expect(parsed.cvars.size() == 3, "only 3 valid VR-scoped CVars parsed");
    Expect(parsed.joyBinds.size() == 2, "2 JOY binds parsed (JOY1 bind, JOY2 unbind)");
    Expect(parsed.rejectedLines == 8, "8 disallowed/malformed lines rejected");

    bool sawBloom = false, sawShake = false, sawAudio = false;
    for (const auto& cv : parsed.cvars) {
        if (EqualIgnoreCase(cv.name, "r_bloom")) { sawBloom = (cv.value == "1"); }
        if (EqualIgnoreCase(cv.name, "g_screenShake")) { sawShake = (cv.value == "0"); }
        if (EqualIgnoreCase(cv.name, "s_deviceName")) { sawAudio = (cv.value == "OpenAL Soft on Valve Index"); }
    }
    Expect(sawBloom && sawShake && sawAudio, "parsed VR CVars have expected last-wins values");

    bool sawJoy1 = false, sawJoy2Unbound = false;
    for (const auto& jb : parsed.joyBinds) {
        if (jb.joyNumber == 1) { sawJoy1 = (jb.binding == "_attack"); }
        if (jb.joyNumber == 2) { sawJoy2Unbound = jb.binding.empty(); }
    }
    Expect(sawJoy1 && sawJoy2Unbound, "JOY1 bound and JOY2 explicitly unbound");

    // 7. Early renderer peek helper.
    std::string peeked;
    const char* vrCfg = "seta r_renderApi \"vulkan\"\nseta r_renderApi \"gl\"\nseta r_renderDevice \"gpu-1\"\n";
    Expect(PeekSettingFromConfigText(vrCfg, "r_renderApi", peeked) && peeked == "gl", "peek last r_renderApi");
    Expect(PeekSettingFromConfigText(vrCfg, "r_renderDevice", peeked) && peeked == "gpu-1", "peek r_renderDevice");
    Expect(!PeekSettingFromConfigText(vrCfg, "r_missing", peeked), "peek missing returns false");

    // 8. Value sanitization removes quotes and line breaks.
    Expect(SanitizeConfigQuotedValue("abc\"def\r\nghi") == "abcdefghi", "quotes and newlines stripped");

    if (g_failures == 0) {
        std::printf("vr_config_profile native test: PASS\n");
    }
    return g_failures == 0 ? 0 : 1;
}
'''


def compile_and_run_native_policy_test() -> None:
    with tempfile.TemporaryDirectory(prefix="openq4_vr_profile_test_") as tmp:
        tmp_path = Path(tmp)
        src = tmp_path / "vr_profile_test.cpp"
        src.write_text(NATIVE_TEST_CPP, encoding="utf-8")
        exe = tmp_path / ("vr_profile_test.exe" if os.name == "nt" else "vr_profile_test")
        preset_cpp = str(ROOT / "src/framework/PerformancePreset.cpp")

        cl = shutil.which("cl")
        cxx = shutil.which("clang++") or shutil.which("g++")
        if os.name == "nt" and cl:
            cmd = [cl, "/nologo", "/std:c++20", "/EHsc", "/W3", f"/I{ROOT}", str(src), preset_cpp, f"/Fe:{exe}"]
        elif cxx:
            cmd = [cxx, "-std=c++20", "-Wall", "-Wextra", f"-I{ROOT}", str(src), preset_cpp, "-o", str(exe)]
        else:
            raise RuntimeError("No C++20 compiler found (cl, clang++, or g++)")

        build = subprocess.run(cmd, cwd=tmp, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(f"Native compile failed:\n{build.stdout}\n{build.stderr}")

        run = subprocess.run([str(exe)], cwd=tmp, capture_output=True, text=True)
        if run.returncode != 0:
            raise AssertionError(f"Native policy test failed:\n{run.stdout}\n{run.stderr}")


def check_contracts() -> None:
    profile_cpp = read_text("src/framework/VRConfigProfile.cpp")
    for token in ("kJoyKeyNums", "K_JOY27", "K_JOY28", "K_JOY32", "FindVRScopedJoyIndex", "VRConfigProfile_GetRevision"):
        assert token in profile_cpp, f"VRConfigProfile.cpp missing {token}"
    assert "K_JOY1 +" not in profile_cpp, "VRConfigProfile.cpp must not assume K_JOY1..K_JOY32 are contiguous (K_GRAVE_A = 224 sits between K_JOY27 and K_JOY28)"

    # IsActive() means "presented this frame": a restart, a headset taken off
    # or a recovery flipped the profile twice, and a leave inside a settings
    # transaction lost its write. The profile follows the running session
    # with a hold and waits for settings transactions.
    sync_start = profile_cpp.index("void VRConfigProfile_SyncActiveState( void ) {")
    sync = profile_cpp[sync_start : profile_cpp.index("\n}\n", sync_start)]
    for token in ("vrSystem->IsPacing()", "VR_WantsRenderer()", "kVRProfileHoldMsec", "UI_SettingsBlocksConfigWrite()"):
        assert token in sync, f"VRConfigProfile_SyncActiveState missing {token}"
    assert "vrSystem->IsActive()" not in sync, "VRConfigProfile_SyncActiveState must not follow per-frame IsActive()"
    # InitGame runs again for reloadEngine and module swaps after replaying the
    # desktop config; a profile still marked active skipped the entry and then
    # wrote desktop values into openQ4_vr.cfg.
    init_start = profile_cpp.index("void VRConfigProfile_InitFromStartup( bool vrActiveAtBoot ) {")
    init = profile_cpp[init_start : profile_cpp.index("\n}\n", init_start)]
    reset = init.find("g_vrProfileActive = false;")
    assert 0 <= reset < init.index("CaptureDesktopBaseline();") < init.index("EnterVRProfile( true );"), \
        "VRConfigProfile_InitFromStartup must drop a stale active profile before it captures the baseline"

    # Engine wiring checks
    common = read_text("src/framework/Common.cpp")
    for token in (
        '#include "VRConfigProfile.h"',
        "VRConfigProfile_InitCommands();",
        "VRConfigProfile_InitFromStartup(",
        "VRConfigProfile_FlushBeforeShutdown();",
        "VRConfigProfile_IsActive()",
        "VRConfigProfile_WriteOverlay(",
        "CVar_WriteFlaggedVariablesFiltered(",
        "WriteBindingsFiltered(",
        "Common_WriteVRConfigOverlayOnly(",
        "Common_RemoveVRConfigOverlayFile(",
    ):
        assert token in common, f"Common.cpp missing {token}"
    # no headset session has started at Init, so IsActive() made the boot entry dead
    assert "VRConfigProfile_InitFromStartup( !SafeMode() && VR_WantsRenderer() );" in common, \
        "Common.cpp must enter the VR profile at boot from the boot decision"

    rm = read_text("src/renderer/RendererModule.cpp")
    for token in (
        "VR_CONFIG_FILE",
        '"vr_separateConfig"',
        "VR_BootDecide()",
        "VRConfigProfile_SetRendererRestarting( true );",
        "VRConfigProfile_SetRendererRestarting( false );",
        "VRConfigProfile_SyncActiveState();",
    ):
        assert token in rm, f"RendererModule.cpp missing {token}"

    session_vr = read_text("src/framework/Session_vr.cpp")
    for token in ("VRConfigProfile_SyncActiveState();", '"vrProfileCopyDesktop"', '"vrProfileReset"'):
        assert token in session_vr, f"Session_vr.cpp missing {token}"

    adapter = read_text("src/ui/UserInterfaceRetained.cpp")
    for token in ('"vrProfileCopyDesktop"', '"vrProfileReset"', '{"vr_separateConfig",{1}}'):
        assert token in adapter, f"UserInterfaceRetained.cpp missing {token}"

    session_menu = read_text("src/framework/Session_menu.cpp")
    for token in ('"vrProfile.active"', '"vrProfile.statusLabel"', '"vrProfile.summary"'):
        assert token in session_menu, f"Session_menu.cpp missing {token}"

    # Retained UI builders
    retained_game = read_text("tools/ui/retained_game.py")
    for token in ("game_vrseparateconfig", "game_vrprofile", "vr_profile_modal"):
        assert token in retained_game, f"retained_game.py missing {token}"

    retained_vr = read_text("tools/ui/retained_vr.py")
    for token in ('VR_PROFILE_MODAL = "vrProfileModal"', "def vr_profile_modal(", "vrprofile_copy", "vrprofile_reset"):
        assert token in retained_vr, f"retained_vr.py missing {token}"

    retained_rows = read_text("tools/ui/retained_settings_rows.py")
    for token in ("vr-profile-badge", "vrProfile.active", "#str_234247"):
        assert token in retained_rows, f"retained_settings_rows.py missing {token}"

    # All 12 language tables contain #str_234240..#str_234252
    for lang in LANGS:
        table = read_text(f"content/baseoq4/pak0/strings/{lang}_openq4.lang")
        for sid in range(234240, 234253):
            assert f'"#str_{sid}"' in table, f"{lang}_openq4.lang missing #str_{sid}"


def main() -> int:
    check_contracts()
    compile_and_run_native_policy_test()
    print("vr_config_profile: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
