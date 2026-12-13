#!/usr/bin/env python3
"""Phase 2 user storage UI & native folder picker contract verification.

Checks:
1. All 32 Phase 2 localized strings (#str_234200..#str_234231) exist across
   all 12 shipped language tables with consistent format placeholders.
2. Retained Game Options (.rui) screens include the Files & Storage section
   rows, storageModal overlay, folder browse/open actions, and cache cleaner.
3. Retained Load Game, Save Game, and Demos (.rui) screens include contextual
   Open Folder controls gated on *.canOpenFolder.
4. UserInterfaceRetained.cpp allowlists all new CVars, storage value verbs,
   and folder/storage session commands.
5. SDL3 native folder picker (SDL_ShowOpenFolderDialog) uses mutex-protected
   main-thread handoff, and UserStorage_ClearCache restricts deletion strictly
   to non-symlink files inside the <gamedir>/generated trees under fs_cachepath
   and fs_savepath (where 0.15.0 left its cache). Its walks build paths from
   engine OS paths with the narrow path constructor and catch std::exception.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LANGUAGES = (
    "brazilian", "czech", "english", "french", "german", "hungarian",
    "italian", "polish", "russian", "spanish", "turkish", "ukrainian",
)


def read_text(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def load_rui(rel: str) -> dict:
    raw = read_text(rel)
    cleaned = re.sub(r"^\s*//.*$", "", raw, flags=re.M)
    return json.loads(cleaned)


def walk_ids(node: dict, out: set[str]) -> None:
    ident = node.get("id")
    if isinstance(ident, str):
        out.add(ident)
    for child in node.get("children", ()):
        if isinstance(child, dict):
            walk_ids(child, out)


def check_localization() -> None:
    keys = [f"#str_{n}" for n in range(234200, 234232)]
    english_text = read_text("content/baseoq4/pak0/strings/english_openq4.lang")
    english_table = dict(re.findall(r'"(#str_\d+)"\s+"([^"]*)"', english_text))
    for lang in LANGUAGES:
        text = read_text(f"content/baseoq4/pak0/strings/{lang}_openq4.lang")
        found = dict(re.findall(r'"(#str_\d+)"\s+"([^"]*)"', text))
        missing = [k for k in keys if k not in found]
        assert not missing, f"{lang}_openq4.lang missing Phase 2 keys: {missing}"
        for k in ("#str_234224", "#str_234226"):
            expected_ph = re.findall(r"%[ds]", english_table[k])
            actual_ph = re.findall(r"%[ds]", found[k])
            assert actual_ph == expected_ph, f"{lang} {k} placeholders {actual_ph} != {expected_ph}"
        # Choice lists must keep exact semicolon arity
        for k, count in (("#str_234202", 2), ("#str_234211", 3), ("#str_234214", 3)):
            parts = found[k].split(";")
            assert len(parts) == count and all(p.strip() for p in parts), f"{lang} {k} expected {count} options: {found[k]!r}"


def check_retained_documents() -> None:
    game_docs = (
        "content/baseoq4/pak0/guis/menu/settings/game.rui",
        "content/baseoq4/pak3/guis/menu/settings/game_awakening.rui",
        "content/baseoq4/pak0/guis/menu/touch/game.rui",
        "content/baseoq4/pak3/guis/menu/touch/game_awakening.rui",
    )
    required_game_ids = {
        "game_screenshotnaming",
        "game_screenshotclipboard",
        "game_screenshotnotice",
        "game_screenshotsound",
        "game_storage",
        "storageModal",
        "storage_screenshotmode",
        "storage_screenshotbrowse",
        "storage_videomode",
        "storage_videobrowse",
        "storage_clearcache",
        "storage_openscreenshots",
        "storage_openvideos",
        "storage_opensaves",
        "storage_opendemos",
        "storage_openconfig",
        "storage_openlogs",
        "storage_opencrashes",
    }
    required_game_actions = {
        "storageScreenshotMode",
        "storageVideoMode",
        "storageBrowseScreenshots",
        "storageBrowseVideos",
        "storageClearCache",
        "storageOpenScreenshots",
        "storageOpenVideos",
        "storageOpenSaves",
        "storageOpenDemos",
        "storageOpenConfig",
        "storageOpenLogs",
        "storageOpenCrashes",
    }
    for rel in game_docs:
        doc = load_rui(rel)
        ids: set[str] = set()
        walk_ids(doc["root"], ids)
        missing_ids = required_game_ids - ids
        assert not missing_ids, f"{rel} missing storage controls: {sorted(missing_ids)}"
        missing_actions = required_game_actions - set(doc.get("actions", {}))
        assert not missing_actions, f"{rel} missing storage actions: {sorted(missing_actions)}"
        for key in ("storage.canOpenFolder", "storage.canBrowse", "storage.cacheSize", "storage.summary"):
            assert key in doc.get("state", {}), f"{rel} missing state key {key}"

    for rel in (
        "content/baseoq4/pak0/guis/menu/loadgame.rui",
        "content/baseoq4/pak0/guis/menu/loadgame_strogg.rui",
        "content/baseoq4/pak3/guis/menu/loadgame_awakening.rui",
    ):
        doc = load_rui(rel)
        ids = set()
        walk_ids(doc["root"], ids)
        assert "load_openfolder" in ids, f"{rel} missing load_openfolder"
        assert "load.canOpenFolder" in doc["state"], f"{rel} missing load.canOpenFolder"
        assert doc["actions"]["openFolder"]["arguments"]["command"] == "loadOpenFolder", rel

    for rel in (
        "content/baseoq4/pak0/guis/menu/savegame.rui",
        "content/baseoq4/pak0/guis/menu/savegame_strogg.rui",
        "content/baseoq4/pak3/guis/menu/savegame_awakening.rui",
    ):
        doc = load_rui(rel)
        ids = set()
        walk_ids(doc["root"], ids)
        assert "save_openfolder" in ids, f"{rel} missing save_openfolder"
        assert "save.canOpenFolder" in doc["state"], f"{rel} missing save.canOpenFolder"
        assert doc["actions"]["openFolder"]["arguments"]["command"] == "saveOpenFolder", rel

    demos = load_rui("content/baseoq4/pak0/guis/menu/demos.rui")
    demo_ids: set[str] = set()
    walk_ids(demos["root"], demo_ids)
    assert "demo_openfolder" in demo_ids, "demos.rui missing demo_openfolder"
    assert "demos.canOpenFolder" in demos["state"], "demos.rui missing demos.canOpenFolder"
    assert demos["actions"]["openFolder"]["arguments"]["command"] == "demosOpenFolder"


def check_adapter_and_platform() -> None:
    adapter = read_text("src/ui/UserInterfaceRetained.cpp")
    for token in (
        '"loadOpenFolder"', '"saveOpenFolder"', '"demosOpenFolder"',
        '"storageBrowseScreenshots"', '"storageBrowseVideos"', '"storageClearCache"',
        '"storageOpenScreenshots"', '"storageOpenVideos"', '"storageOpenSaves"',
        '"storageOpenDemos"', '"storageOpenConfig"', '"storageOpenLogs"', '"storageOpenCrashes"',
        '"storageScreenshotMode"', '"storageVideoMode"',
        '{"r_screenshotNaming"', '{"r_screenshotCopyClipboard"',
        '{"r_screenshotNotice"', '{"r_screenshotSound"',
    ):
        assert token in adapter, f"UserInterfaceRetained.cpp missing allowlist token {token}"

    sdl = read_text("src/sys/sdl3/sdl3_backend.cpp")
    for token in (
        "bool Sys_CanBrowseDirectory(",
        "bool Sys_BrowseDirectory(",
        "bool Sys_PollBrowseDirectoryResult(",
        "SDL_ShowOpenFolderDialog(",
        "std::lock_guard<std::mutex>",
        "openq4::folder_policy::IsSafeAbsoluteOSPath(",
    ):
        assert token in sdl, f"sdl3_backend.cpp missing {token}"

    for stub_path in (
        "src/sys/win32/win_main.cpp",
        "src/sys/linux/main.cpp",
        "src/sys/macos/macos_misc.mm",
        "src/sys/stub/sys_stub.cpp",
    ):
        text = read_text(stub_path)
        assert "Sys_BrowseDirectory" in text and "Sys_PollBrowseDirectoryResult" in text, f"{stub_path} missing fallback stub"

    storage = read_text("src/framework/UserStorage.cpp")
    for token in (
        "UserStorage_ClearCache(",
        "UserStorage_MeasureCacheBytes(",
        "std::filesystem::symlink_status(",
        "std::filesystem::is_symlink(",
        '"generated"',
        '"clearCache"',
    ):
        assert token in storage, f"UserStorage.cpp missing {token}"
    # Engine OS paths are ANSI code page text on Windows: u8path/u8string would
    # throw on them, and nothing in the frame loop catches std::exception.
    for token in ("u8path(", "u8string(", "std::u8string"):
        assert token not in storage, f"UserStorage.cpp must not decode OS paths as UTF-8 ({token})"
    assert storage.count("catch ( const std::exception & )") >= 2, "UserStorage.cpp cache walks must catch std::exception"
    for token in ('"fs_cachepath"', '"fs_savepath"'):
        assert token in storage, f"UserStorage.cpp cache roots missing {token}"

    session_menu = read_text("src/framework/Session_menu.cpp")
    for token in (
        "Session_PublishRetainedStorage(",
        "Session_HandleRetainedStorageRequest(",
        "Sys_PollBrowseDirectoryResult(",
        '"loadOpenFolder"',
        '"saveOpenFolder"',
        '"demosOpenFolder"',
    ):
        assert token in session_menu, f"Session_menu.cpp missing {token}"


def main() -> int:
    check_localization()
    check_retained_documents()
    check_adapter_and_platform()
    print("user_storage_phase2: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
