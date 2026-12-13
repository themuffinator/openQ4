#!/usr/bin/env python3
"""Contract and compiled behavioral tests for international keyboard and scancode input.

Verifies the dhewm3-inspired input improvements across engine, SDL3, UI, and
non-SDL3 platform stubs:
- Layout-independent physical scancode slots (K_SC_* / SC_* config names) kept
  in exact 1-to-1 sync across KeyInput.h, KeyInput.cpp, and sdl3_backend.cpp.
- Non-colliding ISO extra keys (NONUSBACKSLASH, NONUSHASH), F16-F24, and
  non-ASCII/non-Latin layouts with localized SDL key labels. A character key
  whose layout character has no engine key keeps its US key, so the default
  binds work on any layout; it takes its K_SC_* slot only when another key of
  the layout already types that US key.
- Extended 5-byte graphical binding tokens (^ijHH / ^iJHH) alongside ^ikHH / ^iKHH.
- Universal Shift+Esc console toggle, K_SC_GRAVE console key, and in_ignoreConsoleKey.
- in_grabKeyboard (SDL_SetWindowKeyboardGrab), in_namePressed, and m_invertLook.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from filesystem_case_segments import function_body, require_order


ROOT = Path(__file__).resolve().parents[2]


def read(relative_path: str) -> str:
    path = ROOT / relative_path
    if not path.is_file():
        raise AssertionError(f"Required file not found: {path}")
    return path.read_text(encoding="utf-8", errors="replace")


def require(haystack: str, needle: str, context: str) -> None:
    if needle not in haystack:
        raise AssertionError(f"Missing {needle!r} in {context}")


def parse_scancode_enum(header: str) -> list[str]:
    match = re.search(
        r"K_FIRST_SCANCODE\s*=\s*256,(.*?)K_LAST_SCANCODE\s*=",
        header,
        re.S,
    )
    if match is None:
        raise AssertionError("Missing K_FIRST_SCANCODE..K_LAST_SCANCODE block in KeyInput.h")
    entries = re.findall(r"\b(K_SC_[A-Z0-9_]+)\b", match.group(1))
    if not entries:
        raise AssertionError("No K_SC_* entries found in KeyInput.h")
    if len(entries) != len(set(entries)):
        raise AssertionError("Duplicate K_SC_* entries in KeyInput.h")
    if 256 + len(entries) >= 512:
        raise AssertionError("K_SC_* range must stay below 512 for 5-byte ^ijHH/^iJHH escapes")
    return entries


def validate_scancode_table_sync() -> list[str]:
    header = read("src/framework/KeyInput.h")
    key_input = read("src/framework/KeyInput.cpp")
    sdl = read("src/sys/sdl3/sdl3_backend.cpp")

    enum_names = parse_scancode_enum(header)
    require(header, "K_NUM_SCANCODES = K_LAST_SCANCODE - K_FIRST_SCANCODE + 1", "KeyInput.h scancode count")
    require(header, "K_LAST_KEY = K_LAST_SCANCODE + 1", "KeyInput.h K_LAST_KEY")

    keyname_entries = re.findall(r'\{"(SC_[A-Z0-9_]+)",\s*(K_SC_[A-Z0-9_]+),\s*""\}', key_input)
    expected_keynames = [(name[2:], name) for name in enum_names]
    if keyname_entries != expected_keynames:
        raise AssertionError(
            f"KeyInput.cpp SC_* keynames ({len(keyname_entries)}) out of sync with KeyInput.h ({len(expected_keynames)})"
        )

    sdl_table_match = re.search(
        r"static const SDL_Scancode s_sdlExtendedScancodeMap\[\]\s*=\s*\{(.*?)\};",
        sdl,
        re.S,
    )
    if sdl_table_match is None:
        raise AssertionError("Missing s_sdlExtendedScancodeMap[] in sdl3_backend.cpp")
    sdl_entries = re.findall(r"\bSDL_SCANCODE_[A-Z0-9_]+\b", sdl_table_match.group(1))
    expected_sdl = ["SDL_SCANCODE_" + name[len("K_SC_") :] for name in enum_names]
    if sdl_entries != expected_sdl:
        raise AssertionError(
            f"sdl3_backend.cpp s_sdlExtendedScancodeMap ({len(sdl_entries)}) out of sync with KeyInput.h ({len(expected_sdl)})"
        )
    require(
        sdl,
        "static_assert(sizeof(s_sdlExtendedScancodeMap) / sizeof(s_sdlExtendedScancodeMap[0]) == K_NUM_SCANCODES",
        "sdl3_backend.cpp compile-time scancode table sync check",
    )
    return enum_names


def validate_engine_contracts() -> None:
    key_input = read("src/framework/KeyInput.cpp")
    console_h = read("src/framework/Console.h")
    console = read("src/framework/Console.cpp")
    session = read("src/framework/Session.cpp")
    session_menu = read("src/framework/Session_menu.cpp")
    edit_window = read("src/ui/EditWindow.cpp")
    usercmd = read("src/framework/UsercmdGen.cpp")
    device = read("src/ui/DeviceContext.cpp")
    retained_ui = read("src/ui/UserInterfaceRetained.cpp")
    retained_hud = read("src/ui/RetainedHud.cpp")
    bind_window = read("src/ui/BindWindow.cpp")
    sdl = read("src/sys/sdl3/sdl3_backend.cpp")
    sys_public = read("src/sys/sys_public.h")

    # KeyInput.cpp
    require(key_input, "static const int\tMAX_KEYS = K_LAST_KEY;", "KeyInput.cpp expanded MAX_KEYS")
    require(key_input, 'idCVar in_namePressed( "in_namePressed"', "KeyInput.cpp in_namePressed cvar")
    require(key_input, "Sys_GetLocalizedKeyName( keynum )", "KeyInput.cpp localized scancode display")
    require(key_input, '"^i%c%02x", emphasized ? \'J\' : \'j\'', "KeyInput.cpp extended binding icon token")
    for cvar in ('"m_invertLook"', '"in_grabKeyboard"', '"in_ignoreConsoleKey"'):
        require(key_input, cvar, "KeyInput.cpp Reset Keyboard and Mouse settings list")
    require(key_input, "if ( down && keynum > 0 && keynum < 128 )", "KeyInput.cpp legacy cheat buffer ASCII guard")
    # Three hex digits reach 0xfff; a key number past the last key is no key.
    string_to_key = function_body(key_input, "int idKeyInput::StringToKeyNum( const char *str )")
    require(string_to_key, "return ( value < MAX_KEYS ) ? value : -1;", "KeyInput.cpp hex key number range")
    bind_two = function_body(key_input, "void Key_BindUnBindTwo_f( const idCmdArgs &args )")
    require_order(bind_two, "if ( key <= 0 || key >= MAX_KEYS )", "idKeyInput::UnbindBinding( bind );",
                  "KeyInput.cpp bindunbindtwo rejects an invalid key before clearing binds")
    # bindunbindtwo reads a bare digit as a key number, so it offers no key names.
    bind_completion = function_body(key_input, "static void Key_ArgCompletion_Bind(")
    require(bind_completion, 'idStr::Icmp( args.Argv( 0 ), "bindunbindtwo" ) != 0',
            "KeyInput.cpp bindunbindtwo completes no key names for its key number")

    # sys_public.h and non-SDL3 platform stubs
    require(sys_public, "Sys_GetLocalizedKeyName( int keynum );", "sys_public.h declaration")
    for stub in (
        "src/sys/linux/dedicated.cpp",
        "src/sys/linux/input.cpp",
        "src/sys/win32/win_input.cpp",
        "src/sys/macos/macos_event.mm",
    ):
        require(read(stub), "Sys_GetLocalizedKeyName(", f"{stub} platform stub")

    # Console Shift+Esc, K_SC_GRAVE, and in_ignoreConsoleKey
    require(console_h, "Console_IgnoreConsoleKey( void );", "Console.h helper")
    require(console_h, "Console_IsConsoleKey( int key );", "Console.h helper")
    require(console, 'static idCVar in_ignoreConsoleKey( "in_ignoreConsoleKey", "0"', "Console.cpp cvar")
    require(console, "openq4::Console_IsConsoleKey( event->evValue )", "Console.cpp layout console key")
    require(console, "event->evValue == K_ESCAPE && Console_EventHasShift( event )", "Console.cpp Shift+Esc toggle")
    require(console, "OpenForInput( !shiftEscape && idKeyInput::IsDown( K_SHIFT ) );", "Console.cpp Shift+Esc full height")
    require(console, "key == K_SC_GRAVE", "Console.cpp non-ASCII grave key support")
    require(session, "!( event->evValue == K_ESCAPE && idKeyInput::IsDown( K_SHIFT ) )", "Session.cpp Shift+Esc bypass of pause menu")
    require(session_menu, "!openq4::Console_IgnoreConsoleKey()", "Session_menu.cpp chat console char gate")
    require(edit_window, "!openq4::Console_IgnoreConsoleKey()", "EditWindow.cpp edit console char gate")

    # m_invertLook in both MouseMove and late look (GetPresentationLookAngles)
    require(usercmd, 'idCVar idUsercmdGenLocal::m_invertLook( "m_invertLook", "0"', "UsercmdGen.cpp m_invertLook cvar")
    mouse_move = function_body(usercmd, "void idUsercmdGenLocal::MouseMove(")
    late_look = function_body(usercmd, "bool idUsercmdGenLocal::GetPresentationViewAngles(")
    for body, label in ((mouse_move, "MouseMove"), (late_look, "GetPresentationViewAngles")):
        require(body, "m_invertLook.GetInteger()", f"UsercmdGen.cpp {label}")
        require(body, "yawInvertSign", f"UsercmdGen.cpp {label} yaw inversion")
        require(body, "pitchInvertSign", f"UsercmdGen.cpp {label} pitch inversion")

    # Extended binding tokens across UI consumers
    require(device, "code[0] == 'j' || code[0] == 'J'", "DeviceContext.cpp extended key icon decode")
    require(device, "extended scancode binding escape decoded", "DeviceContext.cpp extended self-test")
    require(retained_ui, "p[2] == 'j' || p[2] == 'J'", "UserInterfaceRetained.cpp extended escape decode")
    require(retained_ui, 'key >= 256 ? "^ij%02x" : "^ik%02x"', "UserInterfaceRetained.cpp extended bind slot")
    require(retained_hud, 'text.Replace("^ij","\\x01j");', "RetainedHud.cpp preserve extended inline escape")
    require(retained_hud, 'text.Replace("^iJ","\\x01J");', "RetainedHud.cpp preserve extended prompt escape")
    require(bind_window, 'str.Find( "^ij" ) >= 0', "BindWindow.cpp extended row width fitting")

    # SDL3 scancode mapping, keyboard grab, localized names, and in_namePressed
    require(sdl, 'static idCVar in_grabKeyboard("in_grabKeyboard", "0"', "sdl3_backend.cpp in_grabKeyboard cvar")
    require(sdl, "SDL_SetWindowKeyboardGrab(s_sdlWindow, shouldGrabKeyboard)", "sdl3_backend.cpp keyboard grab call")
    require(sdl, "kbdGrab=%s", "sdl3_backend.cpp mouse capture diagnostics")
    require(sdl, "SDL3_LogPressedKeyName(", "sdl3_backend.cpp in_namePressed logger")
    require(sdl, "SDL_GetKeyName(keycode)", "sdl3_backend.cpp localized SDL key name")
    require(sdl, "SDL_WasInit(SDL_INIT_VIDEO) == 0", "sdl3_backend.cpp video-init guard")
    require(sdl, "scancode == SDL_SCANCODE_NONUSBACKSLASH", "sdl3_backend.cpp ISO non-US backslash disambiguation")
    require(sdl, "scancode == SDL_SCANCODE_NONUSHASH", "sdl3_backend.cpp ISO non-US hash disambiguation")
    # A layout character without an engine key keeps the US key at that position
    # (default binds on Cyrillic, German, AZERTY); K_SC_* only on a collision.
    map_scan = function_body(sdl, "static int SDL3_MapScancode(SDL_Scancode scancode)")
    require(map_scan, "!SDL3_LayoutTypesKey(physicalKey)", "sdl3_backend.cpp collision-aware US key fallback")
    require_order(
        map_scan,
        "SDL3_MapPhysicalScancode(scancode)",
        "SDL3_MapExtendedScancode(scancode)",
        "sdl3_backend.cpp SDL3_MapScancode US key before K_SC_* slot",
    )
    require(sdl, "!openq4::Console_IgnoreConsoleKey()", "sdl3_backend.cpp retained console key gating")

    destroy_win = function_body(sdl, "static void SDL3_DestroyGameWindow(void)")
    require(destroy_win, "SDL_SetWindowKeyboardGrab(s_sdlWindow, false)", "sdl3_backend.cpp release keyboard grab on window destroy")
    # A refused grab (native Wayland without the shortcuts inhibitor) is tried
    # once per capture, not every frame.
    keyboard_grab = function_body(sdl, "static void SDL3_UpdateKeyboardGrab(void)")
    require(keyboard_grab, "} else if (s_sdlKeyboardGrabFailed) {", "sdl3_backend.cpp failed keyboard grab latch")
    require(destroy_win, "s_sdlKeyboardGrabFailed = false;", "sdl3_backend.cpp keyboard grab latch reset on window destroy")


def run_compiled_behavior_tests() -> None:
    compiler = next((found for name in ("clang++", "g++", "c++") if (found := shutil.which(name))), None)
    if compiler is None:
        raise RuntimeError("C++ compiler required to run keyboard_international_contract behavioral checks")

    key_h = read("src/framework/KeyInput.h")
    key_enum = re.search(r"typedef enum \{\s*K_TAB.*?\}\s*keyNum_t;", key_h, re.S).group(0)
    sdl = read("src/sys/sdl3/sdl3_backend.cpp")
    retained_ui = read("src/ui/UserInterfaceRetained.cpp")

    sdl_map_table = re.search(
        r"static const SDL_Scancode s_sdlExtendedScancodeMap\[\]\s*=\s*\{.*?\};",
        sdl,
        re.S,
    ).group(0)
    map_ext = function_body(sdl, "static int SDL3_MapExtendedScancode(SDL_Scancode scancode)")
    map_phys = function_body(sdl, "static int SDL3_MapPhysicalScancode(SDL_Scancode scancode)")
    map_key = function_body(sdl, "static int SDL3_MapKeycode(SDL_Keycode keycode)")
    map_layout = function_body(sdl, "static int SDL3_MapLayoutKey(SDL_Scancode scancode, SDL_Keycode layoutKeycode)")
    layout_types = function_body(sdl, "static bool SDL3_LayoutTypesKey(int key)")
    map_scan = function_body(sdl, "static int SDL3_MapScancode(SDL_Scancode scancode)")
    queue_retained = function_body(sdl, "static bool SDL3_QueueRetainedKey(")
    key_escape_digit = function_body(retained_ui, "int KeyEscapeDigit(char c)")
    key_escape = function_body(retained_ui, "int KeyEscape(const char* p)")

    scancode_tokens = sorted(
        set(
            re.findall(
                r"\bSDL_SCANCODE_[A-Z0-9_]+\b",
                "\n".join((sdl_map_table, map_phys, map_layout, layout_types, map_scan)),
            )
        )
        - {"SDL_SCANCODE_UNKNOWN"}
    )
    scancode_enum = "enum SDL_Scancode {\n    SDL_SCANCODE_UNKNOWN = 0,\n" + "".join(
        f"    {tok},\n" for tok in scancode_tokens
    ) + "};\n"

    harness = f"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

{key_enum}

using Uint32 = unsigned int;
using SDL_Keymod = unsigned short;
constexpr SDL_Keymod SDL_KMOD_NONE = 0;
using SDL_Keycode = Uint32;
constexpr SDL_Keycode SDLK_UNKNOWN = 0;
constexpr SDL_Keycode SDLK_SCANCODE_MASK = 1u << 30;
constexpr SDL_Keycode SDLK_EXTENDED_MASK = 1u << 29;

{scancode_enum}

// Minimal SDLK_* definitions used by SDL3_MapKeycode.
constexpr SDL_Keycode SDLK_ESCAPE = 27, SDLK_RETURN = 13, SDLK_TAB = 9, SDLK_BACKSPACE = 8, SDLK_SPACE = 32;
constexpr SDL_Keycode SDLK_LCTRL = SDL_SCANCODE_LCTRL | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RCTRL = SDL_SCANCODE_RCTRL | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_LSHIFT = SDL_SCANCODE_LSHIFT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RSHIFT = SDL_SCANCODE_RSHIFT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_LALT = SDL_SCANCODE_LALT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RALT = SDL_SCANCODE_RALT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_LGUI = SDL_SCANCODE_LGUI | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RGUI = SDL_SCANCODE_RGUI | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_APPLICATION = SDL_SCANCODE_APPLICATION | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_MENU = SDL_SCANCODE_MENU | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_POWER = SDL_SCANCODE_POWER | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_CAPSLOCK = SDL_SCANCODE_CAPSLOCK | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_SCROLLLOCK = SDL_SCANCODE_SCROLLLOCK | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_PAUSE = SDL_SCANCODE_PAUSE | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_PRINTSCREEN = SDL_SCANCODE_PRINTSCREEN | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_UP = SDL_SCANCODE_UP | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_DOWN = SDL_SCANCODE_DOWN | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_LEFT = SDL_SCANCODE_LEFT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RIGHT = SDL_SCANCODE_RIGHT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_INSERT = SDL_SCANCODE_INSERT | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_DELETE = 127;
constexpr SDL_Keycode SDLK_HOME = SDL_SCANCODE_HOME | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_END = SDL_SCANCODE_END | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_PAGEUP = SDL_SCANCODE_PAGEUP | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_PAGEDOWN = SDL_SCANCODE_PAGEDOWN | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F1 = SDL_SCANCODE_F1 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F2 = SDL_SCANCODE_F2 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F3 = SDL_SCANCODE_F3 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F4 = SDL_SCANCODE_F4 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F5 = SDL_SCANCODE_F5 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F6 = SDL_SCANCODE_F6 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F7 = SDL_SCANCODE_F7 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F8 = SDL_SCANCODE_F8 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F9 = SDL_SCANCODE_F9 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F10 = SDL_SCANCODE_F10 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F11 = SDL_SCANCODE_F11 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F12 = SDL_SCANCODE_F12 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F13 = SDL_SCANCODE_F13 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F14 = SDL_SCANCODE_F14 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_F15 = SDL_SCANCODE_F15 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_NUMLOCKCLEAR = SDL_SCANCODE_NUMLOCKCLEAR | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_DIVIDE = SDL_SCANCODE_KP_DIVIDE | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_MULTIPLY = SDL_SCANCODE_KP_MULTIPLY | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_MINUS = SDL_SCANCODE_KP_MINUS | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_PLUS = SDL_SCANCODE_KP_PLUS | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_ENTER = SDL_SCANCODE_KP_ENTER | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_RETURN2 = SDL_SCANCODE_RETURN2 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_1 = SDL_SCANCODE_KP_1 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_2 = SDL_SCANCODE_KP_2 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_3 = SDL_SCANCODE_KP_3 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_4 = SDL_SCANCODE_KP_4 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_5 = SDL_SCANCODE_KP_5 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_6 = SDL_SCANCODE_KP_6 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_7 = SDL_SCANCODE_KP_7 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_8 = SDL_SCANCODE_KP_8 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_9 = SDL_SCANCODE_KP_9 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_0 = SDL_SCANCODE_KP_0 | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_PERIOD = SDL_SCANCODE_KP_PERIOD | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_COMMA = SDL_SCANCODE_KP_COMMA | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_EQUALS = SDL_SCANCODE_KP_EQUALS | SDLK_SCANCODE_MASK;
constexpr SDL_Keycode SDLK_KP_EQUALSAS400 = SDL_SCANCODE_KP_EQUALSAS400 | SDLK_SCANCODE_MASK;

static int s_rightAltKey = K_RIGHT_ALT;
static std::unordered_map<int, SDL_Keycode> g_layout;
static SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode sc, SDL_Keymod, bool) {{
    auto it = g_layout.find(static_cast<int>(sc));
    return it != g_layout.end() ? it->second : (static_cast<SDL_Keycode>(sc) | SDLK_SCANCODE_MASK);
}}

struct retainedUIInput_t {{
    enum kind_t {{ KEY }} kind;
    int key = 0, source = 0;
    bool down = false, repeated = false;
}};
static bool g_retainedOpen = true;
static bool RetainedUI_IsOpen() {{ return g_retainedOpen; }}
struct ConsoleStub {{ bool active = false; bool Active() const {{ return active; }} }} g_console, *console = &g_console;
static std::vector<retainedUIInput_t> g_queued;
static void RetainedUI_QueueInput(const retainedUIInput_t& ev, int) {{ g_queued.push_back(ev); }}
static unsigned char Sys_GetConsoleKey(bool shifted) {{ return shifted ? '~' : '`'; }}
struct idKeyInput {{
    static inline bool held[K_LAST_KEY] = {{}};
    static bool IsDown(int k) {{ return k >= 0 && k < K_LAST_KEY && held[k]; }}
}};
static bool s_retainedKeyOwners[K_LAST_KEY] = {{}};

{sdl_map_table}
{map_ext}
{map_phys}
{map_key}
{map_layout}
{layout_types}
{map_scan}
{queue_retained}
{key_escape_digit}
{key_escape}

int main() {{
    // 1. German QWERTZ: Ü/Ö/Ä keep their US keys ('[' ';' '\\''), so the stock
    //    bracket binds work; ß (MINUS) takes K_SC_MINUS because SLASH types '-'.
    g_layout.clear();
    g_layout[SDL_SCANCODE_Y] = 'z';
    g_layout[SDL_SCANCODE_Z] = 'y';
    g_layout[SDL_SCANCODE_SLASH] = '-';
    g_layout[SDL_SCANCODE_MINUS] = 0x00DF;        // ß
    g_layout[SDL_SCANCODE_EQUALS] = 0x00B4;       // ´ (dead key)
    g_layout[SDL_SCANCODE_LEFTBRACKET] = 0x00FC;  // ü
    g_layout[SDL_SCANCODE_RIGHTBRACKET] = '+';
    g_layout[SDL_SCANCODE_SEMICOLON] = 0x00F6;    // ö
    g_layout[SDL_SCANCODE_APOSTROPHE] = 0x00E4;   // ä
    g_layout[SDL_SCANCODE_NONUSHASH] = '#';
    g_layout[SDL_SCANCODE_NONUSBACKSLASH] = '<';
    g_layout[SDL_SCANCODE_GRAVE] = '^';
    assert(SDL3_MapScancode(SDL_SCANCODE_Y) == 'z');
    assert(SDL3_MapScancode(SDL_SCANCODE_Z) == 'y');
    assert(SDL3_MapScancode(SDL_SCANCODE_W) == 'w');
    assert(SDL3_MapScancode(SDL_SCANCODE_SLASH) == '-');
    assert(SDL3_MapScancode(SDL_SCANCODE_MINUS) == K_SC_MINUS);
    assert(SDL3_MapScancode(SDL_SCANCODE_EQUALS) == K_ACUTE_ACCENT);
    assert(SDL3_MapScancode(SDL_SCANCODE_LEFTBRACKET) == '[');
    assert(SDL3_MapScancode(SDL_SCANCODE_RIGHTBRACKET) == '+');
    assert(SDL3_MapScancode(SDL_SCANCODE_SEMICOLON) == ';');
    assert(SDL3_MapScancode(SDL_SCANCODE_APOSTROPHE) == '\\'');
    assert(SDL3_MapScancode(SDL_SCANCODE_NONUSHASH) == '#');
    assert(SDL3_MapScancode(SDL_SCANCODE_NONUSBACKSLASH) == '<');
    assert(SDL3_MapScancode(SDL_SCANCODE_GRAVE) == '^');

    // 2. UK ISO QWERTY: NONUSBACKSLASH ('\\') must not collide with BACKSLASH ('\\').
    g_layout.clear();
    g_layout[SDL_SCANCODE_BACKSLASH] = '\\\\';
    g_layout[SDL_SCANCODE_NONUSBACKSLASH] = '\\\\';
    g_layout[SDL_SCANCODE_NONUSHASH] = '#';
    assert(SDL3_MapScancode(SDL_SCANCODE_BACKSLASH) == '\\\\');
    assert(SDL3_MapScancode(SDL_SCANCODE_NONUSBACKSLASH) == K_SC_NONUSBACKSLASH);
    assert(SDL3_MapScancode(SDL_SCANCODE_NONUSHASH) == '#');

    // 3. Nordic: § on GRAVE keeps the US '`' key while no other key types '`',
    //    and takes K_SC_GRAVE once one does. Keys without a US character use K_SC_*.
    g_layout.clear();
    g_layout[SDL_SCANCODE_GRAVE] = 0x00A7;  // §
    assert(SDL3_MapScancode(SDL_SCANCODE_GRAVE) == '`');
    g_layout[SDL_SCANCODE_EQUALS] = '`';
    assert(SDL3_MapScancode(SDL_SCANCODE_GRAVE) == K_SC_GRAVE);
    assert(SDL3_MapScancode(SDL_SCANCODE_EQUALS) == '`');
    assert(SDL3_MapScancode(SDL_SCANCODE_F16) == K_SC_F16);
    assert(SDL3_MapScancode(SDL_SCANCODE_F24) == K_SC_F24);
    assert(SDL3_MapScancode(SDL_SCANCODE_INTERNATIONAL1) == K_SC_INTERNATIONAL1);

    // 3b. Russian / Ukrainian: Cyrillic letters and ё keep their US keys (W A S D,
    //     the bracket binds and Ctrl+letter shortcuts); ю (PERIOD) takes K_SC_PERIOD
    //     because SLASH types '.'.
    g_layout.clear();
    g_layout[SDL_SCANCODE_GRAVE] = 0x0451;         // ё
    g_layout[SDL_SCANCODE_W] = 0x0446;             // ц
    g_layout[SDL_SCANCODE_A] = 0x0444;             // ф
    g_layout[SDL_SCANCODE_S] = 0x044B;             // ы
    g_layout[SDL_SCANCODE_D] = 0x0432;             // в
    g_layout[SDL_SCANCODE_LEFTBRACKET] = 0x0445;   // х
    g_layout[SDL_SCANCODE_RIGHTBRACKET] = 0x044A;  // ъ
    g_layout[SDL_SCANCODE_1] = '1';
    g_layout[SDL_SCANCODE_PERIOD] = 0x044E;        // ю
    g_layout[SDL_SCANCODE_SLASH] = '.';
    assert(SDL3_MapScancode(SDL_SCANCODE_W) == 'w');
    assert(SDL3_MapScancode(SDL_SCANCODE_A) == 'a');
    assert(SDL3_MapScancode(SDL_SCANCODE_S) == 's');
    assert(SDL3_MapScancode(SDL_SCANCODE_D) == 'd');
    assert(SDL3_MapScancode(SDL_SCANCODE_LEFTBRACKET) == '[');
    assert(SDL3_MapScancode(SDL_SCANCODE_RIGHTBRACKET) == ']');
    assert(SDL3_MapScancode(SDL_SCANCODE_GRAVE) == '`');
    assert(SDL3_MapScancode(SDL_SCANCODE_1) == '1');
    assert(SDL3_MapScancode(SDL_SCANCODE_SLASH) == '.');
    assert(SDL3_MapScancode(SDL_SCANCODE_PERIOD) == K_SC_PERIOD);

    // 3c. Turkish Q: dotless ı (I) takes K_SC_I because APOSTROPHE types 'i'.
    g_layout.clear();
    g_layout[SDL_SCANCODE_I] = 0x0131;  // ı
    g_layout[SDL_SCANCODE_APOSTROPHE] = 'i';
    assert(SDL3_MapScancode(SDL_SCANCODE_I) == K_SC_I);
    assert(SDL3_MapScancode(SDL_SCANCODE_APOSTROPHE) == 'i');

    // 3d. French AZERTY and Czech number rows: letters without an engine key keep
    //     their digits; ASCII and Latin-1 slot characters keep their own keys.
    g_layout.clear();
    g_layout[SDL_SCANCODE_1] = '&';
    g_layout[SDL_SCANCODE_2] = 0x00E9;  // é
    g_layout[SDL_SCANCODE_6] = '-';
    g_layout[SDL_SCANCODE_7] = 0x00E8;  // è
    g_layout[SDL_SCANCODE_0] = 0x00E0;  // à
    g_layout[SDL_SCANCODE_MINUS] = ')';
    assert(SDL3_MapScancode(SDL_SCANCODE_1) == '&');
    assert(SDL3_MapScancode(SDL_SCANCODE_2) == '2');
    assert(SDL3_MapScancode(SDL_SCANCODE_6) == '-');
    assert(SDL3_MapScancode(SDL_SCANCODE_7) == K_GRAVE_E);
    assert(SDL3_MapScancode(SDL_SCANCODE_0) == K_GRAVE_A);
    assert(SDL3_MapScancode(SDL_SCANCODE_MINUS) == ')');
    g_layout.clear();
    g_layout[SDL_SCANCODE_1] = '+';
    g_layout[SDL_SCANCODE_2] = 0x011B;  // ě
    g_layout[SDL_SCANCODE_0] = 0x00E9;  // é
    assert(SDL3_MapScancode(SDL_SCANCODE_2) == '2');
    assert(SDL3_MapScancode(SDL_SCANCODE_0) == '0');

    // 4. Extended 5-byte ^ijHH / ^iJHH binding escapes alongside ^ikHH / ^iKHH.
    assert(KeyEscape("^ik20") == K_SPACE);
    assert(KeyEscape("^iKbb") == K_MOUSE1);
    assert(KeyEscape("^ij00") == K_SC_A);
    assert(KeyEscape("^iJ30") == K_SC_NONUSBACKSLASH);
    assert(KeyEscape("^ijff") == -1);
    assert(KeyEscape("^ikzz") == -1);

    // 5. Retained UI console reservation: K_SC_GRAVE and Shift+Esc bypass Retained UI;
    //    when allowConsoleKey=false (in_ignoreConsoleKey 1), grave reaches Retained UI while Shift+Esc still bypasses.
    g_queued.clear();
    assert(!SDL3_QueueRetainedKey(K_SC_GRAVE, true, false, 1000, 1, true, false));
    assert(!SDL3_QueueRetainedKey(K_ESCAPE, true, false, 1001, 2, true, true));
    assert(g_queued.empty());
    assert(SDL3_QueueRetainedKey(K_SC_GRAVE, true, false, 1002, 3, false, false));
    assert(g_queued.size() == 1 && g_queued[0].key == K_SC_GRAVE);
    assert(!SDL3_QueueRetainedKey(K_ESCAPE, true, false, 1003, 4, false, true));
    assert(g_queued.size() == 1);
    assert(SDL3_QueueRetainedKey(K_ESCAPE, true, false, 1004, 5, false, false));
    assert(g_queued.size() == 2 && g_queued[1].key == K_ESCAPE);

    std::puts("keyboard international contract: scancode layouts, ISO disambiguation, extended escapes, and Shift+Esc/ignoreConsoleKey routing passed");
    return 0;
}}
"""
    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="kbd-intl-", dir=ROOT / ".tmp") as tmp:
        src = Path(tmp) / "test.cpp"
        exe = Path(tmp) / ("test.exe" if os.name == "nt" else "test")
        src.write_text(harness, encoding="utf-8")
        subprocess.run([compiler, "-std=c++20", "-I", str(ROOT), str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


def main() -> None:
    validate_scancode_table_sync()
    validate_engine_contracts()
    run_compiled_behavior_tests()


if __name__ == "__main__":
    main()
