#!/usr/bin/env python3
"""Regression checks for the SP loading-screen continue gate input on Linux/macOS."""

from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def read(relative_path: str) -> str:
    data = (ROOT / relative_path).read_bytes()
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return data.decode("cp1252")


def require(haystack: str, needle: str, context: str) -> None:
    if needle not in haystack:
        raise AssertionError(f"Missing {needle!r} in {context}")


def function_body(source: str, signature: str) -> str:
    start = source.find(signature)
    if start == -1:
        raise AssertionError(f"Missing function signature {signature!r}")

    depth = 0
    for index in range(start, len(source)):
        char = source[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start : index + 1]

    raise AssertionError(f"Could not find end of function {signature!r}")


def require_order(haystack: str, first: str, second: str, context: str) -> None:
    first_index = haystack.find(first)
    second_index = haystack.find(second)
    if first_index == -1 or second_index == -1:
        raise AssertionError(f"Missing ordered symbols {first!r} and/or {second!r} in {context}")
    if first_index >= second_index:
        raise AssertionError(f"Expected {first!r} before {second!r} in {context}")


def validate_posix_event_pump() -> None:
    """The continue gate spins on Sys_GenerateEvents; the POSIX implementation must
    actually pump SDL window events or no key/mouse input can ever dismiss the gate."""
    source = read("src/sys/posix/posix_main.cpp")
    generate = function_body(source, "void Sys_GenerateEvents( void ) {")

    require(generate, "Sys_SDL_PumpEvents();", "POSIX Sys_GenerateEvents SDL pump")
    require(generate, "IN_Frame();", "POSIX Sys_GenerateEvents input frame")
    require(generate, "Posix_ConsoleInput()", "POSIX Sys_GenerateEvents console polling")


def validate_session_gate() -> None:
    source = read("src/framework/Session.cpp")

    gate_start = source.find("bool waitingForContinue = true;")
    if gate_start == -1:
        raise AssertionError("Missing loading-continue gate in Session.cpp")
    gate_end = source.find("// capture the current screen", gate_start)
    if gate_end == -1:
        raise AssertionError("Could not find end of loading-continue gate cleanup in Session.cpp")
    gate = source[gate_start:gate_end]

    require(gate, "Sys_GenerateEvents();", "loading-continue gate event pump")
    require(gate, "eventLoop->GetEvent()", "loading-continue gate event drain")
    require(gate, "Session_IsLoadingContinueKey( ev.evValue )", "loading-continue gate key acceptance")
    require(gate, "Session_IsLoadingContinueChar( ev.evValue )", "loading-continue gate char acceptance")
    require_order(
        gate,
        "idKeyInput::ClearStates();",
        "Sys_ClearInputEvents();",
        "loading-continue gate clears gameplay input queues",
    )

    # The platform backends only queue mouse buttons while this flag is raised
    # (or while the mouse is captured / menu-routed), so the gate must bracket
    # its wait loop with it for clicks to work.
    require_order(
        gate,
        "openQ4_SetLoadingContinueInputActive( true );",
        "while ( waitingForContinue ) {",
        "loading-continue gate input-active begin",
    )
    require_order(
        gate,
        "while ( waitingForContinue ) {",
        "openQ4_SetLoadingContinueInputActive( false );",
        "loading-continue gate input-active end",
    )


def validate_sdl3_backend_input() -> None:
    source = read("src/sys/sdl3/sdl3_backend.cpp")
    pump = function_body(source, "bool Sys_SDL_PumpEvents(void) {")
    button_helper = function_body(source, "static void SDL3_QueueMouseButtonEvent(int key, bool down, int eventTime, bool pollState) {")

    # Unclaimed keyboard events still reach the legacy loading gate, carrying
    # the modifier/repeat metadata used by both UI implementations.
    require(pump, "if (!retained && key != K_PRINT_SCR", "SDL3 legacy keyboard fallback")
    require(pump, "Sys_QueEvent(eventTime, SE_KEY, key, down, static_cast<int>(metadata.size()), payload);", "SDL3 keyboard SE_KEY queueing")
    require(pump, "SDL_EVENT_TEXT_INPUT", "SDL3 text input handling")

    # Mouse buttons are normally dropped when the mouse is neither captured nor
    # routed to a menu; the loading-continue gate opts back in via the common flag.
    require(pump, "openQ4_AcceptingLoadingContinueInput()", "SDL3 loading-continue mouse acceptance")
    button_case = pump[pump.find("case SDL_EVENT_MOUSE_BUTTON_DOWN:") :]
    button_case = button_case[: button_case.find("case SDL_EVENT_MOUSE_WHEEL:")]
    require(button_case, "openQ4_AcceptingLoadingContinueInput()", "SDL3 mouse button gate acceptance")
    require(button_case, "SDL3_QueueMouseButtonEvent(key, down, eventTime, routedMouseInput);", "SDL3 mouse button helper queueing")
    require(button_helper, "Sys_QueEvent(eventTime, SE_KEY, key, down ? 1 : 0, 0, NULL);", "SDL3 mouse button SE_KEY queueing")
    require_order(
        button_helper,
        "if (pollState) {",
        "SDL3_QueueMouseInput(M_ACTION1",
        "SDL3 mouse poll queueing stays capture/menu-routed only",
    )
    clickthrough = function_body(source, "static void SDL3_UpdateLoadingContinueClickthrough(void) {")
    require(clickthrough, "openQ4_AcceptingLoadingContinueInput()", "SDL3 loading-continue focus clickthrough gate")
    require(clickthrough, 'SDL_SetHintWithPriority(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1", SDL_HINT_NORMAL)', "SDL3 loading-continue clickthrough enable")
    require(clickthrough, "SDL_ResetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH)", "SDL3 loading-continue clickthrough reset")
    require(pump, "SDL3_UpdateLoadingContinueClickthrough();", "SDL3 pump updates loading-continue clickthrough")


def validate_loading_continue_mouse_clicks_runtime() -> None:
    """Compile and execute production SDL3 + Session loading-continue mouse click logic."""
    compiler = next((found for name in ("clang++", "g++", "c++") if (found := shutil.which(name))), None)
    if compiler is None:
        raise RuntimeError("C++ compiler required")

    sdl3_source = read("src/sys/sdl3/sdl3_backend.cpp")
    session_source = read("src/framework/Session.cpp")
    pump = function_body(sdl3_source, "bool Sys_SDL_PumpEvents(void) {")
    button_case = pump[pump.find("case SDL_EVENT_MOUSE_BUTTON_DOWN:") : pump.find("case SDL_EVENT_MOUSE_WHEEL:")]

    extracted = "\n".join([
        function_body(sdl3_source, "static bool SDL3_IsLoadingOrInitScreen(void) {"),
        function_body(sdl3_source, "static bool SDL3_ShouldRouteMenuMouse(void) {"),
        function_body(sdl3_source, "static void SDL3_UpdateLoadingContinueClickthrough(void) {"),
        function_body(sdl3_source, "static int SDL3_MapMouseButton(Uint8 button) {"),
        function_body(sdl3_source, "static void SDL3_QueueMouseButtonEvent(int key, bool down, int eventTime, bool pollState) {"),
        function_body(session_source, "static bool Session_IsLoadingContinueKey( int key ) {"),
    ])

    harness = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using Uint8 = std::uint8_t;
using Uint32 = std::uint32_t;
constexpr Uint32 SDL_EVENT_MOUSE_BUTTON_DOWN = 1, SDL_EVENT_MOUSE_BUTTON_UP = 2;
constexpr Uint8 SDL_BUTTON_LEFT = 1, SDL_BUTTON_MIDDLE = 2, SDL_BUTTON_RIGHT = 3, SDL_BUTTON_X1 = 4, SDL_BUTTON_X2 = 5;
constexpr unsigned SDL_WINDOW_HIDDEN = 8;
constexpr int SDL_HINT_NORMAL = 1;
constexpr const char* SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH = "SDL_MOUSE_FOCUS_CLICKTHROUGH";
constexpr int SDL_SCANCODE_UNKNOWN = 0, SDLK_UNKNOWN = 0;

enum {
    K_MOUSE1 = 187, K_MOUSE2, K_MOUSE3, K_MOUSE4, K_MOUSE5, K_MOUSE6, K_MOUSE7, K_MOUSE8,
    K_COMMAND = 240, K_CAPSLOCK, K_SCROLL, K_POWER, K_PRINT_SCR, K_RIGHT_ALT, K_LAST_KEY = 256
};
enum { M_ACTION1 = 10 };
enum { SE_KEY = 1 };

struct CVar { bool value = true; bool GetBool() const { return value; } };
struct { CVar in_mouse; } win32;
struct SDL_Window { unsigned flags = 0; } window;
SDL_Window* s_sdlWindow = &window;
unsigned SDL_GetWindowFlags(SDL_Window* w) { return w->flags; }

struct Session { bool guiActive = false; bool IsGUIActive() const { return guiActive; } } sessionObj;
Session* session = &sessionObj;
struct Console { bool active = false; bool Active() const { return active; } } consoleObj;
Console* console = &consoleObj;

bool g_loadingOrInit = true;
bool Session_IsLoadingOrInitScreen() { return g_loadingOrInit; }
bool g_acceptingContinue = false;
bool openQ4_AcceptingLoadingContinueInput() { return g_acceptingContinue; }
bool g_captured = false;
bool SDL3_IsMouseCaptured() { return g_captured; }
bool g_retainedOpen = false;
bool RetainedUI_IsOpen() { return g_retainedOpen; }

static bool s_sdlLoadingContinueClickthrough = false;
static Uint32 s_sdlRoutedMouseButtonDownMask = 0;
static Uint32 s_sdlRoutedMouseButtonPollMask = 0;

std::string g_clickthroughHint = "default";
bool SDL_SetHintWithPriority(const char*, const char* val, int) { g_clickthroughHint = val; return true; }
bool SDL_ResetHint(const char*) { g_clickthroughHint = "default"; return true; }

struct KeyEv { int key; int down; };
struct PollEv { int action; int value; };
std::vector<KeyEv> g_keyEvents;
std::vector<PollEv> g_pollEvents;

struct idKeyInput { static void NotePointerSource(bool) {} };
void SDL3_NoteInterfaceMouse(int, float) {}
void SDL3_QueueRetainedPointer(float, float, int) {}
void SDL3_LogPressedKeyName(int, int, int) {}
bool SDL3_QueueRetainedKey(int, bool, bool, int, int) { return false; }
void Sys_QueEvent(int, int type, int value, int value2, int, void*) {
    if (type == SE_KEY) g_keyEvents.push_back({value, value2});
}
void SDL3_QueueMouseInput(int action, int value, int) {
    g_pollEvents.push_back({action, value});
}

struct SDL_MouseButtonEvent { int which = 1; Uint8 button = 0; bool down = false; float x = 100, y = 100; };
struct SDL_Event { Uint32 type = 0; SDL_MouseButtonEvent button; };
''' + extracted + "\nvoid DispatchMouseButton(const SDL_Event& event, int eventTime) {\n\tswitch (event.type) {\n" + button_case + "\n\t}\n}\n" + r'''
int main() {
    // 1. Loading screen before continue gate: grab disabled, menu routing disabled, clicks dropped.
    g_loadingOrInit = true; g_captured = false; g_acceptingContinue = false;
    SDL3_UpdateLoadingContinueClickthrough();
    assert(g_clickthroughHint == "default");
    assert(!SDL3_ShouldRouteMenuMouse());
    {
        SDL_Event ev; ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN; ev.button.button = SDL_BUTTON_LEFT; ev.button.down = true;
        DispatchMouseButton(ev, 100);
        assert(g_keyEvents.empty());
        assert(g_pollEvents.empty());
    }

    // 2. Loading continue gate ("press any key / click to continue"):
    //    grab stays disabled, menu routing stays disabled, click-through activates,
    //    and every mouse button press dismisses the gate without latching poll state.
    g_acceptingContinue = true;
    SDL3_UpdateLoadingContinueClickthrough();
    assert(g_clickthroughHint == "1");
    assert(!SDL3_ShouldRouteMenuMouse());

    const Uint8 buttons[] = { SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE, SDL_BUTTON_X1, SDL_BUTTON_X2, 6, 7, 8 };
    for (Uint8 btn : buttons) {
        g_keyEvents.clear(); g_pollEvents.clear();
        SDL_Event downEv; downEv.type = SDL_EVENT_MOUSE_BUTTON_DOWN; downEv.button.button = btn; downEv.button.down = true;
        DispatchMouseButton(downEv, 200);
        assert(g_keyEvents.size() == 1);
        assert(g_keyEvents[0].down == 1);
        assert(Session_IsLoadingContinueKey(g_keyEvents[0].key));
        assert(g_pollEvents.empty());

        // Gate closes immediately on press; releasing button afterwards must not latch M_ACTION.
        g_acceptingContinue = false;
        SDL3_UpdateLoadingContinueClickthrough();
        assert(g_clickthroughHint == "default");
        SDL_Event upEv; upEv.type = SDL_EVENT_MOUSE_BUTTON_UP; upEv.button.button = btn; upEv.button.down = false;
        DispatchMouseButton(upEv, 250);
        assert(g_keyEvents.size() == 2 && g_keyEvents[1].down == 0);
        assert(g_pollEvents.empty());

        g_acceptingContinue = true;
        SDL3_UpdateLoadingContinueClickthrough();
        assert(g_clickthroughHint == "1");
    }

    g_acceptingContinue = false;
    SDL3_UpdateLoadingContinueClickthrough();
    assert(g_clickthroughHint == "default");
    std::puts("loading_continue_input: runtime mouse-click continue gate and click-through passed all buttons");
    return 0;
}
'''

    (ROOT / ".tmp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="loading-continue-click-", dir=ROOT / ".tmp") as temp:
        src_path = Path(temp) / "continue_click.cpp"
        bin_path = Path(temp) / "continue_click.exe"
        src_path.write_text(harness, encoding="utf-8")
        subprocess.run([compiler, "-std=c++17", str(src_path), "-o", str(bin_path)], check=True)
        result = subprocess.run([str(bin_path)], capture_output=True, text=True, check=True)
        print(result.stdout.strip())


def validate_common_flag() -> None:
    header = read("src/framework/Common.h")
    source = read("src/framework/Common.cpp")

    require(header, "void				openQ4_SetLoadingContinueInputActive( bool active );", "Common.h gate flag setter")
    require(header, "bool				openQ4_AcceptingLoadingContinueInput( void );", "Common.h gate flag getter")
    require(source, "void openQ4_SetLoadingContinueInputActive( bool active ) {", "Common.cpp gate flag setter")
    require(source, "bool openQ4_AcceptingLoadingContinueInput( void ) {", "Common.cpp gate flag getter")


def validate_input_flush_hook() -> None:
    header = read("src/sys/sys_public.h")
    sdl3 = read("src/sys/sdl3/sdl3_backend.cpp")
    win32 = read("src/sys/win32/win_input.cpp")
    posix = read("src/sys/posix/posix_input.cpp")

    require(header, "void			Sys_ClearInputEvents( void );", "Sys_ClearInputEvents declaration")
    require(sdl3, "void Sys_ClearInputEvents(void) {", "SDL3 input flush hook")
    require(sdl3, "SDL3_ClearInputQueues();", "SDL3 input queue flush")
    require(win32, "void Sys_ClearInputEvents( void ) {", "Win32 input flush hook")
    require(win32, "IN_ClearBufferedDeviceData( win32.g_pKeyboard );", "Win32 keyboard buffer flush")
    require(win32, "IN_ClearBufferedDeviceData( win32.g_pMouse );", "Win32 mouse buffer flush")
    require(posix, "void Sys_ClearInputEvents( void ) {", "POSIX input flush hook")
    require(posix, "poll_keyboard_event_count = 0;", "POSIX keyboard poll flush")
    require(posix, "poll_mouse_event_count = 0;", "POSIX mouse poll flush")


def validate_platform_sources() -> None:
    """Linux and macOS SDL3 builds must link the POSIX Sys_GenerateEvents that pumps SDL."""
    source = read("tools/build/meson_sources.py")

    linux_block = source[source.find("SDL3_LINUX_SOURCES") : source.find("LINUX_X11_HELPER_SOURCES")]
    darwin_block = source[source.find("SDL3_DARWIN_SOURCES") : source.find("LINUX_PLATFORM_SOURCES")]

    require(linux_block, "sys/posix/posix_main.cpp", "Linux SDL3 platform sources")
    require(linux_block, "sys/linux/linux_sdl3.cpp", "Linux SDL3 platform sources")
    require(darwin_block, "sys/posix/posix_main.cpp", "macOS SDL3 platform sources")
    require(darwin_block, "sys/macos/macos_sdl3.cpp", "macOS SDL3 platform sources")


def validate_loading_screen_sounds() -> None:
    """The stock screens' load_screen_ready and load_screen_click are "play"
    menu commands that the gate never dispatches, and the retained screen has no
    scripts, so the session plays each one once per gate (menu-sounds.md)."""
    for gui in ("generic", "intro"):
        text = read(f"content/baseoq4/pak0/guis/loading/{gui}.gui")
        require_order(text, "onNamedEvent FinishedLoading", 'set "cmd" "play load_screen_ready"', f"stock {gui}.gui completion sound")
        require_order(text, "onAction", 'set "cmd" "play load_screen_click"', f"stock {gui}.gui press sound")

    source = read("src/framework/Session.cpp")
    for shader in ("load_screen_ready", "load_screen_click"):
        count = source.count(f'"{shader}"')
        if count != 1:
            raise AssertionError(f"Expected one session play of {shader}, found {count}")

    chooser = function_body(source, "static bool Session_LoadingScreenPlaysStockSounds(")
    require(chooser, "retained ||", "retained loading screen sounds")
    require(chooser, '"guis/loading/generic.gui"', "stock generic loading screen sounds")
    require(chooser, '"guis/loading/intro.gui"', "stock intro loading screen sounds")
    player = function_body(source, "static void Session_PlayLoadingScreenSound(")
    require(player, "soundSystem->GetPlayingSoundWorld()", "loading screen sounds play in the playing world")
    require(player, "PlayShaderDirectly( shader, 1 )", "loading screen sounds use the menu channel")

    change = function_body(source, "void idSessionLocal::ExecuteMapChange( bool noFadeWipe ) {")
    gate = change[change.find("if ( waitForSPContinue ) {") :]
    # The stinger plays in the unmuted menu world on a fresh sound clock, after
    # the prompt's event, and the held gate keeps mixing it.
    for first, second in (
        ('HandleNamedEvent( "FinishedLoading" )', "SetPlayingSoundWorld( menuSoundWorld );"),
        ("SetPlayingSoundWorld( menuSoundWorld );", "soundSystem->SetMute( false );"),
        ("soundSystem->SetMute( false );", "soundSystem->Render();"),
        ("soundSystem->Render();", 'Session_PlayLoadingScreenSound( "load_screen_ready"'),
        ('Session_PlayLoadingScreenSound( "load_screen_ready"', "bool waitingForContinue = true;"),
    ):
        require_order(gate, first, second, "loading screen completion sound")
    loop = gate[gate.find("bool waitingForContinue = true;") : gate.find("openQ4_SetLoadingContinueInputActive( false );")]
    require(loop, "soundSystem->Render();", "held loading gate mixes its sound")
    # The press plays once the game world has taken over and sound is back on.
    tail = change[change.find("SetPlayingSoundWorld( sw );") :]
    require_order(tail, "soundSystem->SetMute( false );", 'Session_PlayLoadingScreenSound( "load_screen_click"', "loading screen press sound")
    require_order(change, "loadingScreenContinued = loadingScreenSounds;", "SetPlayingSoundWorld( sw );", "loading screen press recorded at the gate")


def validate_ci_smoke() -> None:
    push = read(".github/workflows/push-verification.yml")
    commit = read(".github/workflows/commit-validation.yml")
    runner = read("tools/validation/openq4_validate.py")

    require(push, "python tools/tests/loading_continue_input.py", "push script-smoke regression check")
    require(commit, "python tools/tests/loading_continue_input.py", "commit script-smoke regression check")
    require(runner, "loading_continue_input.py", "validation Python tests")


def main() -> None:
    validate_posix_event_pump()
    validate_session_gate()
    validate_sdl3_backend_input()
    validate_loading_continue_mouse_clicks_runtime()
    validate_common_flag()
    validate_input_flush_hook()
    validate_platform_sources()
    validate_loading_screen_sounds()
    validate_ci_smoke()
    print("loading_continue_input: ok")


if __name__ == "__main__":
    main()
