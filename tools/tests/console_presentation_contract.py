#!/usr/bin/env python3
"""Pin the pull-down console's retained presentation to its document.

The console (src/framework/Console.cpp) keeps its model and input and
publishes what shows into guis/console.rui, which tools/ui/retained_console.py
generates; the on-screen keyboard (guis/menu/keyboard.rui) types into it with
a row of console keys. tools/tests/native/ConsolePresentationTest.cpp runs the
rules in src/framework/ConsolePresentation.h. This contract keeps the three in
step:

  1. The slot counts and measures in ConsolePresentation.h are the
     generator's, and the console's own NUM_CON_TIMES and visible completion
     rows match the document's slots.
  2. Every state the console publishes and every node it reads back is one
     the document declares.
  3. The panel draws only behind con_retained and ui_retained, and the classic
     console stays the fallback.
  4. The keyboard's console row: its verbs are session verbs the adapter
     allows and the session hands to the console, and the panel's top the
     session reports is the keyboard document's.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "ui"))


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def document(relative: str) -> dict:
    text = read(relative)
    return json.loads(re.sub(r"^\s*//.*$", "", text, flags=re.M))


def function_body(text: str, head: str) -> str:
    match = re.search(re.escape(head) + r"[^;{}]*\{", text)
    require(match is not None, f"missing definition of {head!r}")
    depth = 0
    for index in range(match.end() - 1, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[match.start(): index + 1]
    raise AssertionError(f"unbalanced body for {head!r}")


def nodes(root: dict) -> set[str]:
    found, pending = set(), [root]
    while pending:
        node = pending.pop()
        found.add(node["id"])
        pending += node.get("children", [])
    return found


def main() -> int:
    import retained_console as panel
    import retained_keyboard as keyboard

    header = read("src/framework/ConsolePresentation.h")
    console = read("src/framework/Console.cpp")
    session = read("src/framework/Session_menu.cpp")
    adapter = read("src/ui/UserInterfaceRetained.cpp")
    osk = read("src/framework/OnScreenKeyboard.h")

    # 1. The figures.
    def constant(name: str) -> float:
        match = re.search(rf"constexpr (?:int|float) {name} = ([0-9.]+)f?;", header)
        require(match is not None, f"ConsolePresentation.h lacks {name}")
        return float(match.group(1))

    pairs = {"RETAINED_ROWS": panel.ROWS, "RETAINED_SEGMENTS": panel.SEGMENTS, "RETAINED_NOTIFY_ROWS": panel.NOTIFY_ROWS,
             "RETAINED_COMPLETION_ROWS": panel.COMPLETION_ROWS, "RETAINED_ROW_HEIGHT": panel.ROW_H,
             "RETAINED_COMPLETION_ROW_HEIGHT": panel.COMP_ROW_H, "RETAINED_COMPLETION_PAD": panel.COMP_PAD,
             "RETAINED_COMPLETION_FOOTER_HEIGHT": panel.COMP_FOOTER_H,
             "RETAINED_COMPLETION_DEFAULT_X": panel.COMP_DEFAULT_X,
             "RETAINED_RULER": panel.RULER}
    for name, value in pairs.items():
        require(constant(name) == float(value), f"{name} is {constant(name)} in C++ and {value} in retained_console.py")
    require(re.search(r"#define\s+NUM_CON_TIMES\s+(\d+)", console).group(1) == str(panel.NOTIFY_ROWS),
            "the panel's notify slots are the console's NUM_CON_TIMES")
    require(re.search(r"#define CON_COMPLETION_MAX_VISIBLE\s+(\d+)", console).group(1) == str(panel.COMPLETION_ROWS),
            "the completion card's rows are the console's visible completions")
    require(panel.ROWS * panel.ROW_H >= 720 - panel.HEADER_H - panel.FOOTER_H, "the rows fill a full-height console")

    # 2. What the console publishes and reads back is the document's.
    rui = document("content/baseoq4/pak0/guis/console.rui")
    declared = set(rui["state"])
    published = set()
    for call in re.finditer(r'Publish(?:String|Number|Bool)\( (va\( )?"([^"]+)"', console):
        name = call.group(2)
        if call.group(1):
            # va( "con.r%dsl", slot ): every slot of that pattern
            if name.startswith("%s"):
                continue
            pattern = re.escape(name).replace("%d", r"\d+")
            matches = [state for state in declared if re.fullmatch(pattern, state)]
            require(matches, f"Console.cpp publishes {name!r}, which matches no state of guis/console.rui")
        else:
            published.add(name)
    missing = published - declared
    require(not missing, f"Console.cpp publishes undeclared states {sorted(missing)}")
    for prefix in ("con.r", "con.n"):
        for slot in range(panel.ROWS if prefix == "con.r" else panel.NOTIFY_ROWS):
            for run in range(panel.SEGMENTS):
                require(f"{prefix}{slot}s{run}" in declared and f"{prefix}{slot}c{run}" in declared,
                        f"{prefix}{slot} has run {run}")
    ids = nodes(rui["root"])
    read_back = set(re.findall(r'rect\( "([a-z0-9-]+)"', function_body(console, "void idConsoleLocal::ReadRetainedLayout(")))
    read_back |= set(re.findall(r'RetainedCarets\( "([a-z0-9-]+)"', console))
    require({"con-ruler", "con-panel", "con-log", "con-row-0", "con-in-view", "con-keys", "con-measure", "con-in-measure"} <= read_back,
            f"the console reads the panel's boxes back: {sorted(read_back)}")
    require(read_back <= ids, f"Console.cpp reads nodes the document lacks: {sorted(read_back - ids)}")
    require({"con-in-ghost", "con-comp-footer", "con-comp-meta", "con-comp-count",
             "con-comp-row-0-hover", "con-comp-row-0-hit", "con-comp-row-0-tail"} <= ids,
            "guis/console.rui declares the modern autocomplete nodes")
    require(not rui.get("actions"), "the panel asks nothing of the session")

    # 3. The gate and the fallback.
    presentation = function_body(console, "bool idConsoleLocal::RetainedPresentation(")
    for needle in ('con_retained.GetBool()', 'cvarSystem->GetCVarBool( "ui_retained" )', "!com_editorActive",
                   "UI_RetainedViewFailed( retainedGui )", "retainedUnavailable = true"):
        require(needle in presentation, f"RetainedPresentation lacks {needle!r}")
    draw = function_body(console, "void\tidConsoleLocal::Draw(")
    require("if ( !RetainedPresentation() || !DrawRetained( open, forceFullScreen ) ) {" in draw and "DrawSolidConsole( displayFrac );" in draw,
            "Draw falls back to the classic console")
    require('"con_retained", "1"' in console, "con_retained defaults to the retained panel")
    for head in ("int idConsoleLocal::GetLogRowCount(", "void idConsoleLocal::GetConsoleRect(", "bool idConsoleLocal::GetLogPositionFromMouse(",
                 "bool idConsoleLocal::GetInputAreaRect(", "int idConsoleLocal::GetInputCursorFromMouse(",
                 "bool idConsoleLocal::GetScrollbarGeometry(", "bool idConsoleLocal::GetCompletionPopupGeometry(",
                 "bool idConsoleLocal::GetCompletionScrollbarGeometry(", "bool idConsoleLocal::GetCompletionSelectionFromMouse("):
        body = function_body(console, head)
        require("retainedDrawn" in body or "GetRetainedRect" in body, f"{head} follows the retained panel's layout")

    # Console pointer queries use the full 640x480 viewport without ui_aspectCorrection,
    # and log hit-testing shares row/slot rules with PublishRetained while clamping drags.
    for head in ("bool UI_RetainedNodeRect(", "bool UI_RetainedTextCarets("):
        body = function_body(adapter, head)
        require("CursorTransform transform(viewport, false);" in body,
                f"{head} maps viewport pixels into the console's un-aspect-corrected 640x480 pointer space")
    log_hit = function_body(console, "bool idConsoleLocal::GetLogPositionFromMouse(")
    for needle in ("oq4console::LogRowLine(", "oq4console::VisibleLogSlots(", "oq4console::LogSlotFromY("):
        require(needle in log_hit, f"GetLogPositionFromMouse lacks {needle!r}")
    publish = function_body(console, "void idConsoleLocal::PublishRetained(")
    for needle in ("oq4console::LogRowLine(", "oq4console::VisibleLogSlots("):
        require(needle in publish, f"PublishRetained lacks {needle!r}")
    mouse_move = function_body(console, "void idConsoleLocal::MouseMoveEvent(")
    require("GetLogPositionFromMouse( line, column, true )" in mouse_move,
            "MouseMoveEvent clamps active log drag selection to the log area")

    # 4. The keyboard's console row.
    kb = document("content/baseoq4/pak0/guis/menu/keyboard.rui")
    require(kb["state"].get("osk.console", {}).get("type") == "boolean", "the keyboard declares osk.console")
    verbs = {verb for _n, verb, *_rest in keyboard.CONSOLE_KEYS}
    commands = {action["arguments"]["command"] for action in kb["actions"].values() if action["operation"] == "session.menu"}
    require(verbs <= commands, f"the keyboard asks for its console verbs: {sorted(verbs - commands)}")
    allowed = set(re.findall(r'"([A-Za-z][A-Za-z0-9]*)"', function_body(adapter, "bool SessionMenuCommand(")))
    require(commands <= allowed, f"the adapter allows the keyboard's verbs: {sorted(commands - allowed)}")
    handler = function_body(session, "void idSessionLocal::HandleConsoleKeyboardRequest(")
    for verb in commands:
        require(f'"{verb}"' in handler, f"HandleConsoleKeyboardRequest handles {verb}")
    top = 720 - keyboard.CONSOLE_H - keyboard.MARGIN
    match = re.search(r"constexpr float OSK_CONSOLE_PANEL_TOP = (.+);", osk)
    require(match is not None, "OnScreenKeyboard.h gives the console's keyboard top")
    expression = match.group(1).replace("OSK_ROWS", str(keyboard.ROWS)).replace("f", "")
    require(abs(eval(expression) - top) < 0.01, f"OSK_CONSOLE_PANEL_TOP is {eval(expression)}, the keyboard document's {top}")
    update = function_body(session, "bool idSessionLocal::UpdateConsoleKeyboard(")
    for needle in ("UI_RetainedServeConsole( gui, true );", "openq4::Console_SetKeyboard( true, openq4::OSK_CONSOLE_PANEL_TOP );",
                   "Sys_HasScreenKeyboardSupport()", "VR_HasInputFocus()", "openq4::Console_KeyboardPreference()"):
        require(needle in update, f"UpdateConsoleKeyboard lacks {needle!r}")
    serve = function_body(adapter, "bool AcceptInput(")
    require("( console->Active() && !servesConsole )" in serve, "a view serving the console keeps its input while the console is down")
    require("OskNextConsoleLayer( oskLayer )" in handler, "typing into the console the layer key keeps to Latin and symbols")
    validator = read("tools/validation/openq4_validate.py")
    require('"console_presentation_contract.py"' in validator, "openq4_validate.py runs this contract")
    require("'tools/tests/native/ConsolePresentationTest.cpp'" in read("meson.build"), "meson.build builds the native rules test")
    print("console presentation contract: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
