"""The pull-down console's retained presentation (guis/console.rui).

The console keeps its own model and input (src/framework/Console.cpp): the
scrollback, the edit line, history, completion and selection. This document
only presents them. Each frame the console is down it publishes what shows
(the rows of the log in view, the edit line, the completion list) as state,
and it reads the laid-out boxes back (UI_RetainedNodeRect) and the carets of
the text it published (UI_RetainedTextCarets), so a click lands on the column
this document drew there whatever the view's size or scale.

The panel drops from the view's head: a card's black body over the game,
Profont for the log and the edit line, the card's rail along its foot with the
45-degree cut at the leading corner (ui-visual-design.md section 6, panel
anatomy). Rows are coloured as the console's colour escapes ask, up to
SEGMENTS runs a row, each run's colour packed 0xRRGGBB in one number. The
scrollbar, the completion card and a count of the lines below a scrolled-back
view sit over the log; the keyboard key at the edit line's trailing end shows
or hides the on-screen keyboard (guis/menu/keyboard.rui), which docks at the
view's foot with a row of console keys.

The console's notify lines (con_noPrint 0) use the same rows' construction at
the view's head while the console is up."""
from __future__ import annotations

from build_retained_screens import (ORANGE, RAIL_CARD, VALUE, Document, absolute, colour, font, group, keyword, label,
                                    length, number, path, rgb, solid, stroke, typeface, vector)
from retained_saves import PLACEHOLDER

# The figures src/framework/ConsolePresentation.h holds too
# (tools/tests/console_presentation_contract.py keeps them equal).
ROWS = 44                 # log rows: a full-height console at 720 dp
SEGMENTS = 4              # coloured runs a row draws; the rest take the last run's colour
NOTIFY_ROWS = 4           # the console's NUM_CON_TIMES
COMPLETION_ROWS = 8       # the console's CON_COMPLETION_MAX_VISIBLE
ROW_H = 16.0              # dp: a log row (Profont 13 / 16, the tabular detail of section 5)
LOG_FONT = 13.0
INPUT_FONT = 14.0
HEADER_H = 30.0           # dp: the title band
FIELD_H = 32.0            # dp: the edit line's field
FIELD_GAP = 8.0           # dp: under and over it
FOOTER_H = FIELD_H + 2 * FIELD_GAP
SIDE = 20.0               # dp: the content's inset from the safe area's sides
SCROLL_W = 10.0           # dp: the scrollbar's lane at the log's trailing side
COMP_ROW_H = 20.0         # dp: a completion row
COMP_PAD = 4.0            # dp: the completion card's inset over and under its rows
COMP_FOOTER_H = 22.0      # dp: the completion card's metadata footer bar
COMP_DEFAULT_X = SIDE + 22.0  # dp: default left anchor aligned to edit text start
CUT = 12.0                # dp: the panel's 45-degree cut at its leading foot
RULER = 100.0             # dp: the ruler's side, how the console converts its units to dp

TITLE = "#str_233604"     # CONSOLE

BODY = [0.0, 0.0, 0.0, 0.90]
RAIL = rgb(RAIL_CARD, 0.85)
RIM = rgb("#626934", 0.30)
TEXT_TITLE = [1, 1, 1, 0.5]
TEXT_TERTIARY = rgb("#8C947A")
INSET = rgb("#090C08", 0.92)
SELECTION = rgb("#FF9C00", 0.41)
CLEAR = [0, 0, 0, 0]


def S(name: str) -> dict:
    return {"state": name}


def op(name: str, *args) -> dict:
    return {"op": name, "args": list(args)}


def shown(condition) -> dict:
    return op("select", condition, "block", "none")


def packed_colour(state: str, alpha: float) -> list:
    """A colour binding's four components from a 0xRRGGBB number."""
    value = S(state)
    red = op("floor", op("/", value, 65536))
    green = op("-", op("floor", op("/", value, 256)), op("*", red, 256))
    blue = op("-", value, op("*", op("floor", op("/", value, 256)), 256))
    return [op("/", red, 255), op("/", green, 255), op("/", blue, 255), alpha]


def declare(doc: Document, name: str, kind: str, initial) -> str:
    doc.state[name] = {"type": kind, "initial": initial}
    return name


def bound_text(doc: Document, ident: str, state: str, props: dict) -> dict:
    node = label(ident, PLACEHOLDER, props)
    doc.bind(f"{ident}.text", ident, "text", S(state))
    return node


def segments(doc: Document, prefix: str, state: str, size: float, line: float) -> list:
    """A row's coloured runs, set flush in a row: `<state>s<j>` the text,
    `<state>c<j>` its colour."""
    runs = []
    for j in range(SEGMENTS):
        ident = f"{prefix}-s{j}"
        declare(doc, f"{state}s{j}", "string", "")
        declare(doc, f"{state}c{j}", "number", 0xD9D4C3)
        run = bound_text(doc, ident, f"{state}s{j}", {**typeface("profont", size, line, [1, 1, 1, 0.9]),
                                                      "white-space": keyword("pre"), "display": keyword("block"),
                                                      "flex-shrink": number(0), "pointer-events": keyword("none")})
        doc.bind(f"{ident}.color", ident, "color", packed_colour(f"{state}c{j}", 0.92))
        runs.append(run)
    return runs


def flex_row(ident: str, children: list, props: dict) -> dict:
    return group(ident, {"display": keyword("flex"), "flex-direction": keyword("row"), "align-items": keyword("flex-start"),
                         **props}, children)


def log_rows(doc: Document) -> dict:
    """The log: ROWS rows from the foot up, row 0 the newest in view. The rows
    ride con.scroll dp below their places, the smoothed scrollback's fraction
    of a row; a row's selection is a band con.r<i>sl dp in, con.r<i>sw wide."""
    declare(doc, "con.scroll", "number", 0)
    rows = []
    for i in range(ROWS):
        ident, state = f"con-row-{i}", f"con.r{i}"
        declare(doc, f"{state}sl", "number", 0)
        declare(doc, f"{state}sw", "number", 0)
        band = group(f"{ident}-sel", {**absolute(left=0, top=1, width=0, height=ROW_H - 2), "display": keyword("none"),
                                      "background-color": colour(SELECTION), "pointer-events": keyword("none")})
        doc.bind(f"{ident}-sel.left", f"{ident}-sel", "left", S(f"{state}sl"))
        doc.bind(f"{ident}-sel.width", f"{ident}-sel", "width", S(f"{state}sw"))
        doc.bind(f"{ident}-sel.display", f"{ident}-sel", "display", shown(op(">", S(f"{state}sw"), 0)))
        text = flex_row(f"{ident}-text", segments(doc, ident, state, LOG_FONT, ROW_H),
                        {**absolute(left=0, top=0, height=ROW_H), "width": length(100, "%"), "pointer-events": keyword("none")})
        rows.append(group(ident, {**absolute(left=0, bottom=i * ROW_H, height=ROW_H), "width": length(100, "%"),
                                  "pointer-events": keyword("none")}, [band, text]))
    stack = group("con-rows", {**absolute(left=0, bottom=0, height=ROWS * ROW_H), "width": length(100, "%"),
                               "pointer-events": keyword("none")}, rows)
    doc.bind("con-rows.bottom", "con-rows", "bottom", op("-", 0, S("con.scroll")))
    # The log's own font, for the carets the console measures a row's text with.
    measure = label("con-measure", PLACEHOLDER, {**absolute(left=0, top=0, width=1, height=ROW_H),
                                                 **typeface("profont", LOG_FONT, ROW_H, CLEAR), "opacity": number(0),
                                                 "white-space": keyword("pre"), "pointer-events": keyword("none")})
    return group("con-log", {**absolute(left=SIDE, right=SIDE + SCROLL_W, top=HEADER_H + 4, bottom=FOOTER_H + 2),
                             "overflow": keyword("hidden"), "pointer-events": keyword("none")}, [stack, measure])


def scrollbar(doc: Document, ident: str, prefix: str, props: dict) -> dict:
    """A scrollbar over a list the console scrolls: the thumb `<prefix>top` %
    down the track and `<prefix>size` % of it; `<prefix>hover` (0..1) grows it."""
    for key, initial in (("top", 0), ("size", 100), ("hover", 0)):
        declare(doc, f"{prefix}{key}", "number", initial)
    declare(doc, f"{prefix}shown", "boolean", False)
    hover = S(f"{prefix}hover")
    track = group(f"{ident}-track", {**absolute(right=0, top=0, width=2), "height": length(100, "%"),
                                     "background-color": colour([1, 1, 1, 0.08]), "pointer-events": keyword("none")})
    doc.bind(f"{ident}-track.width", f"{ident}-track", "width", op("+", 2, op("*", hover, 3)))
    thumb = group(f"{ident}-thumb", {**absolute(right=0, width=2), "top": length(0, "%"), "height": length(100, "%"),
                                     "background-color": colour(RAIL), "opacity": number(0.65), "pointer-events": keyword("none")})
    doc.bind(f"{ident}-thumb.top", f"{ident}-thumb", "top", S(f"{prefix}top"))
    doc.bind(f"{ident}-thumb.height", f"{ident}-thumb", "height", S(f"{prefix}size"))
    doc.bind(f"{ident}-thumb.width", f"{ident}-thumb", "width", op("+", 2, op("*", hover, 3)))
    doc.bind(f"{ident}-thumb.opacity", f"{ident}-thumb", "opacity", op("+", 0.65, op("*", hover, 0.3)))
    node = group(ident, {**props, "display": keyword("none"), "pointer-events": keyword("none")}, [track, thumb])
    doc.bind(f"{ident}.display", ident, "display", shown(S(f"{prefix}shown")))
    return node


def below_chip(doc: Document) -> dict:
    """The count of lines under a scrolled-back view, at the log's trailing foot."""
    declare(doc, "con.below", "number", 0)
    chevron = vector("con-below-arrow", {**absolute(left=8, top=7, width=8, height=6), "pointer-events": keyword("none")},
                     [path("chevron", [(0, 0), (4, 5), (8, 0)], closed=False, stroke=stroke(solid(rgb(VALUE, 0.9)), 1.5, minimum=1))])
    count = label("con-below-count", PLACEHOLDER, {**absolute(left=22, top=0, height=20), **typeface("lowpixel", 13, 20, rgb(VALUE, 0.9)),
                                                   "white-space": keyword("pre"), "pointer-events": keyword("none")})
    doc.bind("con-below-count.text", "con-below-count", "text", op("numberText", S("con.below")))
    chip = group("con-below", {**absolute(right=SIDE + SCROLL_W + 6, bottom=FOOTER_H + 8, width=64, height=20),
                               "background-color": colour([0, 0, 0, 0.85]), "border-width": length(1),
                               "border-color": colour(rgb(RAIL_CARD, 0.6)), "display": keyword("none"),
                               "pointer-events": keyword("none")}, [chevron, count])
    doc.bind("con-below.display", "con-below", "display", shown(op(">", S("con.below"), 0)))
    return chip


def edit_line(doc: Document) -> dict:
    """The edit line: the field's trough, the orange prompt, the visible slice
    of the line as the text before the selection, the selection and the text
    after it, the caret at whichever end holds it, and the keyboard key."""
    for name in ("con.inBefore", "con.inSel", "con.inAfter", "con.inGhost"):
        declare(doc, name, "string", "")
    for name, initial in (("con.caretStart", False), ("con.caretEnd", True), ("con.caretOn", True), ("con.overstrike", False),
                          ("con.focusInput", True), ("con.keys", False), ("con.keysHot", False)):
        declare(doc, name, "boolean", initial)
    entry = {**typeface("profont", INPUT_FONT, FIELD_H, [1, 1, 1, 0.95]), "white-space": keyword("pre"), "display": keyword("block"),
             "flex-shrink": number(0), "pointer-events": keyword("none")}
    before = bound_text(doc, "con-in-before", "con.inBefore", entry)
    selected = bound_text(doc, "con-in-sel", "con.inSel", {**entry, "background-color": colour(SELECTION)})
    after = bound_text(doc, "con-in-after", "con.inAfter", entry)
    ghost = bound_text(doc, "con-in-ghost", "con.inGhost", {**entry, "color": colour([1, 1, 1, 0.36])})
    advance = 1514 / 2048 * INPUT_FONT
    carets = []
    for ident, state in (("con-caret-a", "con.caretStart"), ("con-caret-b", "con.caretEnd")):
        bar = group(f"{ident}-bar", {**absolute(left=0, top=(FIELD_H - 18) / 2, width=2, height=18),
                                     "background-color": colour(rgb(ORANGE)), "pointer-events": keyword("none")})
        overstrike = S("con.overstrike")
        doc.bind(f"{ident}-bar.width", f"{ident}-bar", "width", op("select", overstrike, round(advance, 3), 2))
        doc.bind(f"{ident}-bar.height", f"{ident}-bar", "height", op("select", overstrike, 2, 18))
        doc.bind(f"{ident}-bar.top", f"{ident}-bar", "top", op("select", overstrike, (FIELD_H + 18) / 2 - 2, (FIELD_H - 18) / 2))
        at = group(ident, {"position": keyword("relative"), "display": keyword("none"), "width": length(0), "height": length(FIELD_H),
                           "flex-shrink": number(0), "pointer-events": keyword("none")}, [bar])
        doc.bind(f"{ident}.display", ident, "display", shown(op("&&", S(state), S("con.caretOn"))))
        carets.append(at)
    line = flex_row("con-in-line", [before, carets[0], selected, carets[1], after, ghost],
                    {**absolute(left=0, top=0, height=FIELD_H), "width": length(4000), "pointer-events": keyword("none")})
    measure = label("con-in-measure", PLACEHOLDER, {**absolute(left=0, top=0, width=1, height=FIELD_H),
                                                    **typeface("profont", INPUT_FONT, FIELD_H, CLEAR), "opacity": number(0),
                                                    "white-space": keyword("pre"), "pointer-events": keyword("none")})
    view = group("con-in-view", {**absolute(left=30, right=44, top=0, height=FIELD_H), "overflow": keyword("hidden"),
                                 "pointer-events": keyword("none")}, [line, measure])
    focus = S("con.focusInput")
    trough = vector("con-field-trough", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                         "pointer-events": keyword("none")}, [
        path("fill", [(0, 0), ({"fraction": 1, "dp": -6}, 0), ({"fraction": 1}, 6), ({"fraction": 1}, {"fraction": 1}),
                      (6, {"fraction": 1}), (0, {"fraction": 1, "dp": -6})], fill=solid(INSET))])
    frame = vector("con-field-frame", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                       "opacity": number(0.8), "pointer-events": keyword("none")}, [
        path("frame", [(0.5, 0.5), ({"fraction": 1, "dp": -6}, 0.5), ({"fraction": 1, "dp": -0.5}, 6),
                       ({"fraction": 1, "dp": -0.5}, {"fraction": 1, "dp": -0.5}), (6, {"fraction": 1, "dp": -0.5}),
                       (0.5, {"fraction": 1, "dp": -6})], stroke=stroke(solid(rgb(ORANGE)), 1, minimum=1))])
    doc.bind("con-field-frame.opacity", "con-field-frame", "opacity", op("select", focus, 0.8, 0.25))
    prompt = vector("con-prompt", {**absolute(left=11, top=(FIELD_H - 12) / 2, width=8, height=12), "pointer-events": keyword("none")},
                    [path("chevron", [(1, 1), (7, 6), (1, 11)], closed=False, stroke=stroke(solid(rgb(ORANGE)), 2, minimum=1))])
    keys = keyboard_key(doc)
    return group("con-field", {**absolute(left=SIDE, right=SIDE, bottom=FIELD_GAP, height=FIELD_H), "pointer-events": keyword("none")},
                 [trough, frame, prompt, view, keys])


def keyboard_key(doc: Document) -> dict:
    """A keyboard at the field's trailing end: it shows or hides the on-screen
    keyboard, lit while it shows, brighter under the pointer."""
    lit = S("con.keys")
    tint = [1, 1, 1, 1]
    parts = [path("body", [(1, 3), (19, 3), (19, 14), (1, 14)], stroke=stroke(solid(tint), 1.5, minimum=1))]
    for row, (y, count) in enumerate(((6, 5), (9, 5))):
        for column in range(count):
            x = 3.5 + column * 3.2
            parts.append(path(f"k{row}{column}", [(x, y), (x + 1.6, y), (x + 1.6, y + 1.4), (x, y + 1.4)], fill=solid(tint)))
    parts.append(path("space", [(6, 12), (14, 12)], closed=False, stroke=stroke(solid(tint), 1.2, minimum=1)))
    glyph = vector("con-keys-glyph", {**absolute(left=6, top=7, width=20, height=17), "opacity": number(0.55),
                                      "pointer-events": keyword("none")}, parts)
    doc.bind("con-keys-glyph.opacity", "con-keys-glyph", "opacity",
             op("select", lit, 1, op("select", S("con.keysHot"), 0.85, 0.5)))
    band = group("con-keys-lit", {**absolute(left=4, top=FIELD_H - 5, width=24, height=2), "background-color": colour(rgb(ORANGE)),
                                  "display": keyword("none"), "pointer-events": keyword("none")})
    doc.bind("con-keys-lit.display", "con-keys-lit", "display", shown(lit))
    return group("con-keys", {**absolute(right=4, top=0, width=32, height=FIELD_H), "pointer-events": keyword("none")}, [glyph, band])


def completion(doc: Document) -> dict:
    """The completion card over the edit line: COMPLETION_ROWS rows of a match
    (with its matched substring highlighted) and, for a CVar, its value (orange
    where it differs from its default); hover and selection bands; and a
    metadata footer showing type/range/description and match position."""
    for name, initial in (("con.compX", COMP_DEFAULT_X), ("con.compW", 240), ("con.compH", 0),
                          ("con.compSel", -1), ("con.compHover", -1)):
        declare(doc, name, "number", initial)
    for name, initial in (("con.comp", False), ("con.compFooter", False)):
        declare(doc, name, "boolean", initial)
    for name in ("con.compMeta", "con.compCount"):
        declare(doc, name, "string", "")
    run_base = {**typeface("profont", LOG_FONT, COMP_ROW_H, [1, 1, 1, 0.9]),
                "white-space": keyword("pre"), "display": keyword("block"),
                "flex-shrink": number(0), "pointer-events": keyword("none")}
    hit_style = {**run_base, "color": colour(rgb("#FFB536"))}
    rows = []
    for i in range(COMPLETION_ROWS):
        ident, state = f"con-comp-row-{i}", f"con.cm{i}"
        for suffix in ("n", "h", "t", "v"):
            declare(doc, f"{state}{suffix}", "string", "")
        declare(doc, f"{state}m", "boolean", False)
        hover = group(f"{ident}-hover", {**absolute(left=0, top=0, height=COMP_ROW_H), "width": length(100, "%"),
                                         "background-color": colour([1, 1, 1, 0.08]), "display": keyword("none"),
                                         "pointer-events": keyword("none")})
        doc.bind(f"{ident}-hover.display", f"{ident}-hover", "display",
                 shown(op("&&", op("==", S("con.compHover"), i), op("!=", S("con.compSel"), i))))
        band = group(f"{ident}-sel", {**absolute(left=0, top=0, height=COMP_ROW_H), "width": length(100, "%"),
                                      "background-color": colour(SELECTION), "display": keyword("none"), "pointer-events": keyword("none")})
        doc.bind(f"{ident}-sel.display", f"{ident}-sel", "display", shown(op("==", S("con.compSel"), i)))
        name = bound_text(doc, f"{ident}-name", f"{state}n", run_base)
        hit = bound_text(doc, f"{ident}-hit", f"{state}h", hit_style)
        tail = bound_text(doc, f"{ident}-tail", f"{state}t", run_base)
        label_row = flex_row(f"{ident}-label", [name, hit, tail],
                             {**absolute(left=10, top=0, height=COMP_ROW_H), "pointer-events": keyword("none")})
        value = bound_text(doc, f"{ident}-value", f"{state}v", {**absolute(right=14, top=0, height=COMP_ROW_H),
                                                                **typeface("profont", LOG_FONT, COMP_ROW_H, rgb(VALUE, 0.8)),
                                                                "white-space": keyword("pre"), "text-align": keyword("right"),
                                                                "pointer-events": keyword("none")})
        modified = S(f"{state}m")
        doc.bind(f"{ident}-value.color", f"{ident}-value", "color",
                 [op("select", modified, c, v) for c, v in zip(rgb(ORANGE), rgb(VALUE, 0.8))])
        rows.append(group(ident, {**absolute(left=0, top=COMP_PAD + i * COMP_ROW_H, height=COMP_ROW_H), "width": length(100, "%"),
                                  "pointer-events": keyword("none")}, [hover, band, label_row, value]))
    # A card's black body inside its rail, opaque: it stands over the log's
    # text. The card's height follows the console's list, so the body is a box
    # rather than vector art of one size.
    backing = group("con-comp-backing", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                         "background-color": colour([0, 0, 0, 1]), "border-width": length(1),
                                         "border-color": colour(RAIL), "box-sizing": keyword("border-box"),
                                         "pointer-events": keyword("none")})
    marker = vector("con-comp-marker", {**absolute(right=0, top=0, width=8, height=8), "pointer-events": keyword("none")},
                    [path("marker", [(0, 0), (8, 0), (8, 8)], fill=solid(rgb(ORANGE, 0.9)))])
    bar = scrollbar(doc, "con-comp-scroll", "con.cs", {**absolute(right=4, top=COMP_PAD + 2, bottom=COMP_PAD + 2, width=5)})
    doc.bind("con-comp-scroll.bottom", "con-comp-scroll", "bottom",
             op("select", S("con.compFooter"), COMP_FOOTER_H + COMP_PAD + 2, COMP_PAD + 2))
    footer_rule = group("con-comp-footer-rule", {**absolute(left=1, right=1, top=0, height=1),
                                                 "background-color": colour([1, 1, 1, 0.10]), "pointer-events": keyword("none")})
    footer_meta = bound_text(doc, "con-comp-meta", "con.compMeta",
                             {**absolute(left=10, right=74, top=1, height=COMP_FOOTER_H - 1),
                              **typeface("profont", 11.5, COMP_FOOTER_H - 1, rgb("#B8BEA6", 0.92)),
                              "white-space": keyword("pre"), "overflow": keyword("hidden"),
                              "pointer-events": keyword("none")})
    footer_count = bound_text(doc, "con-comp-count", "con.compCount",
                              {**absolute(right=10, top=1, height=COMP_FOOTER_H - 1),
                               **typeface("lowpixel", 11.5, COMP_FOOTER_H - 1, rgb(VALUE, 0.82)),
                               "white-space": keyword("pre"), "text-align": keyword("right"),
                               "pointer-events": keyword("none")})
    footer = group("con-comp-footer", {**absolute(left=1, right=1, bottom=1, height=COMP_FOOTER_H),
                                       "background-color": colour(rgb("#090C08", 0.96)), "display": keyword("none"),
                                       "pointer-events": keyword("none")}, [footer_rule, footer_meta, footer_count])
    doc.bind("con-comp-footer.display", "con-comp-footer", "display", shown(S("con.compFooter")))
    card = group("con-comp", {**absolute(left=COMP_DEFAULT_X, bottom=FOOTER_H - FIELD_GAP + 4, width=240, height=0), "display": keyword("none"),
                              "overflow": keyword("hidden"), "pointer-events": keyword("none")}, [backing, marker, *rows, bar, footer])
    doc.bind("con-comp.left", "con-comp", "left", S("con.compX"))
    doc.bind("con-comp.width", "con-comp", "width", S("con.compW"))
    doc.bind("con-comp.height", "con-comp", "height", S("con.compH"))
    doc.bind("con-comp.display", "con-comp", "display", shown(S("con.comp")))
    return card


def panel(doc: Document) -> dict:
    """The dropped panel: con.panelH dp tall, con.top dp above its rest (0 when
    fully down, the whole height when away)."""
    declare(doc, "con.panelH", "number", 360)
    declare(doc, "con.top", "number", 0)
    declare(doc, "con.version", "string", "")
    far = 1400.0
    # The body reaches past the safe area to the view's sides and head; its
    # foot is the card's: the cut at the leading corner, the rail along it.
    body = [(-far, -far), ({"fraction": 1, "dp": far}, -far), ({"fraction": 1, "dp": far}, {"fraction": 1}),
            (CUT, {"fraction": 1}), (0, {"fraction": 1, "dp": -CUT}), (-far, {"fraction": 1, "dp": -CUT})]
    rail = [({"fraction": 1, "dp": far}, {"fraction": 1, "dp": -0.5}), (CUT, {"fraction": 1, "dp": -0.5}),
            (0, {"fraction": 1, "dp": -CUT}), (-far, {"fraction": 1, "dp": -CUT})]
    rim = [({"fraction": 1, "dp": far}, {"fraction": 1}), (CUT, {"fraction": 1}), (CUT + 18, {"fraction": 1, "dp": 18}),
           ({"fraction": 1, "dp": far}, {"fraction": 1, "dp": 18})]
    backing = vector("con-backing", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                                     "pointer-events": keyword("none")}, [
        path("glow", rim, fill={"type": "linear", "from": [0, {"fraction": 1}], "to": [0, {"fraction": 1, "dp": 18}],
                                "stops": [{"at": 0, "color": colour(RIM)}, {"at": 1, "color": colour(rgb("#626934", 0))}]}),
        path("fill", body, fill={"type": "linear", "from": [0, 0], "to": [0, {"fraction": 1}],
                                 "stops": [{"at": 0, "color": colour([0, 0, 0, 0.94])}, {"at": 1, "color": colour(BODY)}]}),
        path("rail", rail, closed=False, stroke=stroke(solid(RAIL), 1, minimum=1))])
    title = label("con-title", TITLE, {**absolute(left=SIDE, top=6, height=20), **typeface("marine", 16, 20, TEXT_TITLE),
                                       "white-space": keyword("pre"), "pointer-events": keyword("none")})
    marker = vector("con-title-marker", {**absolute(left=SIDE - 12, top=10, width=7, height=7), "pointer-events": keyword("none")},
                    [path("marker", [(0, 0), (7, 0), (7, 7)], fill=solid(rgb(ORANGE, 0.9)))])
    version = bound_text(doc, "con-version", "con.version", {**absolute(right=SIDE, top=7, height=20),
                                                             **typeface("lowpixel", 13, 20, TEXT_TERTIARY), "text-align": keyword("right"),
                                                             "white-space": keyword("pre"), "pointer-events": keyword("none")})
    rule = group("con-rule", {**absolute(left=SIDE, right=SIDE, top=HEADER_H, height=1), "background-color": colour([1, 1, 1, 0.07]),
                              "pointer-events": keyword("none")})
    bar = scrollbar(doc, "con-scroll", "con.ls", {**absolute(right=SIDE, top=HEADER_H + 6, bottom=FOOTER_H + 4, width=SCROLL_W)})
    node = group("con-panel", {**absolute(left=0, top=0, height=360), "width": length(100, "%"), "pointer-events": keyword("none")},
                 [backing, marker, title, version, rule, log_rows(doc), bar, below_chip(doc), edit_line(doc), completion(doc)])
    doc.bind("con-panel.height", "con-panel", "height", S("con.panelH"))
    doc.bind("con-panel.top", "con-panel", "top", S("con.top"))
    doc.bind("con-panel.display", "con-panel", "display", shown(S("con.open")))
    node["properties"]["display"] = keyword("none")
    return node


def notify(doc: Document) -> dict:
    """The recent lines at the view's head while the console is up (con_noPrint 0)."""
    rows = []
    for i in range(NOTIFY_ROWS):
        ident, state = f"con-note-{i}", f"con.n{i}"
        declare(doc, f"{state}on", "boolean", False)
        row = flex_row(ident, segments(doc, ident, state, LOG_FONT, 18), {"position": keyword("relative"), "display": keyword("none"),
                       "height": length(18), "padding-left": length(6), "padding-right": length(6),
                       "background-color": colour([0, 0, 0, 0.55]), "margin-bottom": length(2), "pointer-events": keyword("none")})
        doc.bind(f"{ident}.display", ident, "display", op("select", S(f"{state}on"), "flex", "none"))
        rows.append(row)
    return group("con-notify", {**absolute(left=SIDE - 6, top=10), "display": keyword("flex"), "flex-direction": keyword("column"),
                                "align-items": keyword("flex-start"), "pointer-events": keyword("none")}, rows)


def console_document() -> dict:
    doc = Document("openq4.console")
    declare(doc, "con.open", "boolean", False)
    ruler = group("con-ruler", {**absolute(left=0, top=0, width=RULER, height=RULER), "pointer-events": keyword("none")})
    root = group("screen", {**absolute(left=0, top=0), "width": length(100, "%"), "height": length(100, "%"),
                            "font-family": font("profont"), "font-size": length(LOG_FONT), "color": colour([1, 1, 1, 0.9]),
                            "pointer-events": keyword("none")}, [ruler, notify(doc), panel(doc)])
    return doc.build(root)
